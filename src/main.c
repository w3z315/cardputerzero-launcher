// The launcher: grid launcher with favourites, categories and search for the CardputerZero.
// Draws straight into /dev/fb0 (RGB565, 320x170) and reads the built-in keyboard via evdev.
// Runs as an APPLaunch app or, with --standalone, as the launcher itself (cardputerzero-launcher.service).
#define _GNU_SOURCE
#include "ui.h"
#include "settings.h"
#include <errno.h>
#include <math.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define VERSION "0.7.1"
#define TAB_HOLD_MS 3000   // TAB held this long locks (or turns the display off when lock is "off")
#define TAB_HINT_MS 500
#define LOCK_SHOW_MS 15000 // the visible lock screen goes dark after this long without keys
#define CRIT_MS 30000      // empty battery: countdown before the power off

const char launcher_version[] = VERSION;
int opt_standalone, opt_grab;

// LAUNCHER_CLOCK_SCALE=N (tests only): the idle timers run N times faster
long long now_ms(void)
{
    static double scale = -1;
    if (scale < 0) { const char *e = getenv("LAUNCHER_CLOCK_SCALE"); scale = e && atof(e) > 0 ? atof(e) : 1; }
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)((ts.tv_sec * 1000LL + ts.tv_nsec / 1000000) * scale);
}

static screen_t stack[16] = {{S_GRID, 0, 0, 0}};
static int depth = 1;
screen_t *screen_top(void) { return &stack[depth - 1]; }
int screen_id(void) { return stack[depth - 1].id; }
int screen_under(void) { return depth > 1 ? stack[depth - 2].id : -1; }
void screen_push(int id) { if (depth < (int)(sizeof stack / sizeof *stack)) stack[depth++] = (screen_t){id, 0, 0, 0}; }
void screen_pop(void) { if (depth > 1) depth--; }
void screen_reset(void) { depth = 1; }

volatile sig_atomic_t g_quit;
int kbd_missing;
static double g_tab_frac = -1;   // TAB hold progress 0..1 while shown, -1 otherwise

// State for test scripts and automation: $XDG_RUNTIME_DIR/cardputerzero-launcher.status, one line
// "key=value …", rewritten when it changes. app= names a running app (keys would go to it).
void write_status(const char *app)
{
    static const char *const MODE[] = {"grid", "search", "menu", "help", "uninst", "settings", "quick"};
    static char last[256];
    char st[256], page[40] = "-";
    if (screen_id() == S_SETTINGS) {
        snprintf(page, sizeof page, "%s", PAGE_TITLE[st_page]);
        for (char *c = page; *c; c++) if (*c == ' ') *c = '_';
    }
    snprintf(st, sizeof st, "app=%s mode=%s page=%s locked=%d screen=%s dialog=%d crit=%d\n", app && *app ? app : "-",
             MODE[screen_id()], page, g_locked, screen_off ? "off" : dimmed ? "dimmed" : "on", st_confirm || ti_purpose, crit_active);
    if (!strcmp(st, last)) return;
    snprintf(last, sizeof last, "%s", st);
    const char *d = getenv("XDG_RUNTIME_DIR");
    char p[300], t[310];
    snprintf(p, sizeof p, "%s/cardputerzero-launcher.status", d && *d ? d : "/tmp");
    snprintf(t, sizeof t, "%s.tmp", p);
    FILE *f = fopen(t, "w");
    if (!f) return;
    fputs(st, f);
    if (!fclose(f)) rename(t, p);
}

void render(long long now)
{
    write_status(NULL);
    int s = screen_id();
    if (crit_active) { render_crit(now); fb_present(); return; }
    if (s == S_SETTINGS && st_preview == I_LOCKPIC) { render_lock(); fb_present(); return; }
    if (g_locked) {
        render_lock();
        if (now < osd_until) draw_osd();
        fb_present();
        return;
    }
    if (g_has_wall) wall_blit(); else gfx_clear(C_BG);
    draw_header();
    if (s == S_HELP) {
        draw_help();
        help_hints();
    } else if (s == S_SETTINGS) {
        draw_settings();
        settings_hints();
    } else if (s == S_SEARCH || (s == S_MENU && screen_under() == S_SEARCH)) {
        draw_search(now);
        if (s == S_SEARCH) search_hints();
    } else if (s != S_UNINST) {
        draw_grid();
        if (s == S_GRID) grid_hints();
    }
    if (s == S_UNINST) {   // over the grid, also when the menu came from the search
        draw_grid();
        draw_uninst();
        uninst_hints();
    }
    if (s == S_MENU) {
        draw_menu();
        menu_hints();
    }
    if (s == S_QUICK) {
        draw_quick();
        quick_hints();
    }
    if (g_tab_frac >= 0) {   // TAB is being held: say what it will do, and how far
        const char *what = !strcmp(g_cfg.lock, "off") ? "Hold TAB: display off" : "Hold TAB to lock";
        gfx_rect(0, SCR_H - HINT_H, SCR_W, HINT_H, C_HEAD);
        gfx_rect(0, SCR_H - HINT_H, (int)(SCR_W * (g_tab_frac > 1 ? 1 : g_tab_frac)), HINT_H, C_SEL_BG);
        gfx_rect(0, SCR_H - 2, (int)(SCR_W * (g_tab_frac > 1 ? 1 : g_tab_frac)), 2, C_ACCENT);
        gfx_text(F_SMALL, 8, SCR_H - 4, what, C_TEXT);
    }
    if (now < big_note_until && !g_locked) {
        int w = gfx_text_w(F_TITLE, big_note) + 32;
        gfx_rrect((SCR_W - w) / 2, 66, w, 34, 10, C_HEAD);
        gfx_rrect_stroke((SCR_W - w) / 2, 66, w, 34, 10, 2, C_ACCENT);
        gfx_text_center(F_TITLE, SCR_W / 2, 88, big_note, C_TEXT);
    }
    if (now < osd_until && !g_locked) draw_osd();
    if (getenv("LAUNCHER_DUMP_VIEW")) {   // test aid: tab and the ids shown on this page
        FILE *df = fopen(getenv("LAUNCHER_DUMP_VIEW"), "w");
        if (df) {
            fprintf(df, "%s %s", tab_label(tab), SORT_KEY[sort_mode()]);
            int pp = grid_per_page();
            for (int pos = 0; pos < pp; pos++) { int a = view_at(pos); if (a >= 0) fprintf(df, " %s", g_apps[a].id); }
            fputc('\n', df);
            fclose(df);
        }
    }
    if (kbd_missing) {   // without keys nothing works: say so instead of looking frozen
        gfx_rrect(20, 60, 280, 50, 8, C_BATT_LO);
        gfx_text(F_BOLD, 32, 80, "Keyboard not found", 0xFFFFFF);
        gfx_text_fit(F_SMALL, 32, 98, "Still looking (tca8418, /dev/input)", 256, 0xFFFFFF);
    }
    fb_present();
}

static void on_signal(int s) { (void)s; g_quit = 1; }

void device_key(int code)   // brightness, volume, screenshot: in the launcher's foreground & lock screen
{
    char m[160];
    int muted = 0, v;
    switch (code) {
    case KEY_BRIGHTNESSUP: case KEY_BRIGHTNESSDOWN: {
        int b = bl_read();
        if (b < 0) { show_toast("Brightness not available"); return; }
        b = (b + 5) / 10 * 10 + (code == KEY_BRIGHTNESSUP ? 10 : -10);
        if (b < 10) b = 10;
        if (b > 100) b = 100;
        bl_write(b);
        g_cfg.brightness = b;
        user_bl = b;
        cfg_save();
        osd_show("Brightness", b, 0);
        snprintf(m, sizeof m, "Brightness %d %%", b);
        show_toast(m);
        return;
    }
    case KEY_VOLUMEUP: case KEY_VOLUMEDOWN:
        v = vol_change(code == KEY_VOLUMEUP ? 10 : -10, &muted);
        if (v < 0) show_toast("Volume not available (wpctl)");
        else {
            g_audio_muted = muted;
            st_cache_sound(v, muted);
            osd_show("Volume", v, muted);
            snprintf(m, sizeof m, "Volume %d %%", v);
            show_toast(m);
        }
        return;
    case KEY_MUTE:
        v = vol_toggle_mute(&muted);
        if (v < 0) show_toast("Audio not available (wpctl)");
        else {
            g_audio_muted = muted;
            st_cache_sound(v, muted);
            osd_show("Sound", v, muted);
            if (muted) snprintf(m, sizeof m, "Muted"); else snprintf(m, sizeof m, "Unmuted · %d %%", v);
            show_toast(m);
        }
        return;
    case KEY_SYSRQ: case KEY_PRINT: {
        char path[256];
        if (screenshot_save(&g_back[0][0], path, sizeof path)) show_toast("Screenshot failed");
        else {
            const char *b = strrchr(path, '/');
            snprintf(m, sizeof m, "Screenshot: %.120s", b ? b + 1 : path);
            show_toast(m);
        }
        return;
    }
    }
}

int is_device_key(int code)
{
    return code == KEY_BRIGHTNESSUP || code == KEY_BRIGHTNESSDOWN || code == KEY_VOLUMEUP || code == KEY_VOLUMEDOWN ||
           code == KEY_MUTE || code == KEY_SYSRQ || code == KEY_PRINT;
}

static void handle_key(int code, int repeat)
{
    if (is_device_key(code)) { device_key(code); return; }
    int s = screen_id();
    if (code == KEY_HELP && s == S_UNINST) return;
    if (code == KEY_HELP) {
        if (s == S_HELP) { screen_pop(); return; }
        help_page = s == S_SEARCH || s == S_MENU ? 1 : s == S_QUICK ? 2 : 0;
        screen_push(S_HELP);
        return;
    }
    switch (s) {
    case S_GRID: key_grid(code); break;
    case S_SEARCH: key_search(code, repeat); break;
    case S_MENU: key_menu(code); break;
    case S_UNINST: key_uninst(code, repeat); break;
    case S_SETTINGS: key_settings(code, repeat); break;
    case S_HELP: key_help(code); break;
    case S_QUICK: key_quick(code, repeat); break;
    }
}

static int repeatable(int code)
{
    int s = screen_id();
    switch (code) {
    case KEY_BACKSPACE: return s == S_SEARCH || s == S_UNINST || (s == S_SETTINGS && ti_purpose);
    case KEY_UP: case KEY_DOWN: case KEY_LEFT: case KEY_RIGHT:
    case KEY_BRIGHTNESSUP: case KEY_BRIGHTNESSDOWN: case KEY_VOLUMEUP: case KEY_VOLUMEDOWN: return 1;
    case KEY_F: case KEY_X: case KEY_Z: case KEY_C: return s != S_SEARCH && !(s == S_SETTINGS && ti_purpose);
    case KEY_PAGEUP: case KEY_PAGEDOWN: return 1;
    default: return s == S_SEARCH && key_char(code) != NULL;
    }
}

static long long earlier(long long a, long long b) { return a < b ? a : b; }

// ---------------------------------------------------------------- main
int main(int argc, char **argv)
{
    int opt_layout = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--grab")) opt_grab = 1;
        else if (!strcmp(argv[i], "--standalone")) opt_standalone = 1;
        else if (!strcmp(argv[i], "--version")) { puts("cardputerzero-launcher " VERSION); return 0; }
        else if (!strcmp(argv[i], "--layout-check")) opt_layout = 1;
        else if (!strcmp(argv[i], "--hint-check")) opt_layout = 2;
        else { fprintf(stderr, "usage: cardputerzero-launcher [--standalone] [--grab] [--version]\n"); return 2; }
    }
    const char *root = getenv("LAUNCHER_ROOT");
    if (root && *root) g_root = root;
    struct sigaction sa = {0};
    sa.sa_handler = on_signal;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    apps_load();
    applaunch_settings_load();
    int cfg = cfg_load();
    wall_load(g_cfg.wallpaper, g_cfg.accent);
    wall_set_dim(g_cfg.wall_dim);
    lock_load(g_cfg.lockpic);
    grid_apply_start_tab();
    if (opt_layout == 1) return layout_check();
    if (opt_layout == 2) return hint_check();
    read_battery();
    if (cfg == CFG_BROKEN) show_toast("Settings damaged · defaults loaded");
    int dt = g_cfg.dark_time >= 0 ? g_cfg.dark_time : g_al_dark_time >= 0 ? g_al_dark_time : 60;
    dark_ms = dt * 1000LL;
    dim_ms = (g_cfg.dim_time >= 0 ? g_cfg.dim_time : 20) * 1000LL;
    if (opt_standalone) {   // what APPLaunch does at start (init_lvgl_saved_settings)
        int b = g_cfg.brightness > 0 ? g_cfg.brightness : g_al_brightness;
        if (b > 0) bl_write(b);
        if (g_al_volume >= 0) vol_set(g_al_volume);
    }
    if (fb_open()) { perror("cardputerzero-launcher: framebuffer"); return 1; }
    fb_blank(0);   // a previous run may have ended while the display was off
    if (bl_read() <= 1) bl_write(user_brightness());   // also after ending while dark (level 1 / PWM 0 %)
    if (kbd_open(opt_grab)) { kbd_missing = 1; fprintf(stderr, "cardputerzero-launcher: keyboard not found\n"); }

    int dirty = 1, last_min = -1, swallow = -1, tab_held = 0;
    long long tab_down = 0, kbd_retry = 0, hdr_next = 0;
    last_input = now_ms();
    while (!g_quit) {
        long long now = now_ms();
        // read every turn: Settings → Display & lock changes it while the launcher runs
        const char *lk = g_cfg.lock[0] ? g_cfg.lock : "auto";
        int lock_auto = !strcmp(lk, "auto"), lock_off = !strcmp(lk, "off");
        if (!settings_preloading()) reap_children();
        struct timespec wall;
        clock_gettime(CLOCK_REALTIME, &wall);
        struct tm *tm = localtime(&wall.tv_sec);
        int min = tm->tm_min;
        long long clock_next = now + (60 - tm->tm_sec) * 1000 - wall.tv_nsec / 1000000;
        if (min != last_min) { last_min = min; dirty = 1; }
        if (now >= batt_next) { int p = batt_pct, c = batt_chg; read_battery(); dirty |= p != batt_pct || c != batt_chg; }
        {   // self-check: a lock screen that stays lit longer than intended is logged once
            static int lit_logged;
            if (g_locked && !screen_off && !dimmed && !crit_active && now > lock_vis_until + 3000) {
                if (!lit_logged) { lit_logged = 1; LOGS("CHECK: lock screen still lit %lld ms after its time", now - lock_vis_until); }
            } else lit_logged = 0;
        }
        if (!crit_active && batt_critical()) {   // empty battery: wake up and count down
            crit_active = 1; crit_until = now + CRIT_MS; last_input = now;
            LOGS("battery %d %% on battery: power off in %d s unless a key is pressed", batt_pct, CRIT_MS / 1000);
            if (screen_off) { screen_off = 0; render(now); screen_off = 1; }
            display_on();
            dirty = 1;
        }
        if (crit_active) {
            if (!batt_dis || batt_pct > batt_off_pct()) { crit_active = 0; LOGS("battery: charging or above the threshold, no power off"); dirty = 1; }
            else if (now >= crit_until) {
                crit_active = 0;
                LOGS("battery %d %%: powering off", batt_pct);
                if (batt_poweroff()) { crit_cancel_pct = batt_pct; show_toast("Cannot power off – please charge"); }
                dirty = 1;
            } else {
                static long long sec;
                if (now / 1000 != sec) { sec = now / 1000; dirty = 1; }
                if (batt_next > now + 5000) batt_next = now + 5000;   // notice the charger quickly
            }
        }
        static int toast_shown, osd_shown;
        if (toast_shown && now >= toast_until) { toast_shown = 0; dirty = 1; }
        if (now < toast_until && !toast_shown) { toast_shown = 1; dirty = 1; }
        if (osd_shown && now >= osd_until) { osd_shown = 0; dirty = 1; }
        if (now < osd_until && !osd_shown) { osd_shown = 1; dirty = 1; }
        if (big_note_until && now >= big_note_until) { big_note_until = 0; dirty = 1; }
        if (!screen_off && !g_locked && now >= hdr_next) {
            hdr_next = now + 5000;
            int w = hdr_wifi, b = hdr_bt, p5 = hdr_5v, ad = hdr_adb;
            hdr_status_refresh();
            if (w != hdr_wifi || b != hdr_bt || p5 != hdr_5v || ad != hdr_adb) dirty = 1;
        }
        static long long blink;
        if (screen_id() == S_SEARCH && now / 530 != blink) { blink = now / 530; dirty = 1; }
        if (kbd_missing && now >= kbd_retry) {
            kbd_retry = now + 2000;
            if (!kbd_open(opt_grab)) { kbd_missing = 0; dirty = 1; }
        }
        // idle: dim after dark_time, then lock (auto) or go dark after dim_time;
        // the visible lock screen goes dark after 15 s
        if (!crit_active && !screen_off && !dimmed && !g_locked && dark_ms > 0 && now - last_input >= dark_ms) display_dim();
        if (dimmed && now - dim_since >= dim_ms) {
            if (lock_auto) { lock_now(); dirty = 1; } else display_off();
        }
        if (g_locked && !screen_off && !dimmed && !crit_active && now >= lock_vis_until) { lock_armed = 0; display_off(); }
        // TAB held: hint with progress from 0.5 s, lock (or display off) at 3 s
        if (tab_down && !tab_held) {
            long long h = now - tab_down;
            double f = h < TAB_HINT_MS ? -1 : (double)h / TAB_HOLD_MS;
            if (f != g_tab_frac) { g_tab_frac = f; dirty = 1; }
            if (h >= TAB_HOLD_MS) {
                tab_held = 1; g_tab_frac = -1;
                if (lock_off) display_off(); else lock_now();
                dirty = 1;
            }
        }
        // At boot the logo service may still own the display; it hands over when it is stopped.
        // Redraw twice a second for the first 30 s so the picture shows as soon as it is free.
        static long long started, next_paint;
        if (!started) started = now;
        if (opt_standalone && now - started < 30000 && now >= next_paint) { next_paint = now + 500; dirty = 1; }
        if (!screen_off && settings_tick()) dirty = 1;
        if (dirty && !screen_off) { render(now); dirty = 0; }

        // Input and D-Bus wake poll directly. Only schedule work that can affect the
        // current display, keeping the battery and keyboard checks alive in the dark.
        long long next = batt_next;
        if (kbd_missing) next = earlier(next, kbd_retry);
        if (tab_down && !tab_held) next = earlier(next, now + 50);
        if (!screen_off && opt_standalone && now - started < 30000) next = earlier(next, next_paint);
        if (crit_active) {
            next = earlier(next, crit_until);
            next = earlier(next, now + 1000 - now % 1000);
        } else if (!screen_off) {
            next = earlier(next, clock_next);
            if (now < osd_until) next = earlier(next, osd_until);
            if (g_locked) next = earlier(next, lock_vis_until);
            else {
                next = earlier(next, hdr_next);
                if (dimmed) next = earlier(next, dim_since + dim_ms);
                else if (dark_ms > 0) next = earlier(next, last_input + dark_ms);
                if (now < toast_until) next = earlier(next, toast_until);
                if (now < big_note_until) next = earlier(next, big_note_until);
                if (screen_id() == S_SEARCH) next = earlier(next, now + 530 - now % 530);
                // settings_tick polls the updater and the Bluetooth device list.
                if (screen_id() == S_SETTINGS && (st_page == P_SYSTEM || st_page == P_UPDATES ||
                    st_page == P_BT || st_page == P_BTSCAN)) next = earlier(next, now + 1000);
            }
        }
        struct pollfd pfds[2] = {{kbd_fd, POLLIN, 0}, {-1, 0, 0}};
        static double cs = -1;
        if (cs < 0) { const char *e = getenv("LAUNCHER_CLOCK_SCALE"); cs = e && atof(e) > 0 ? atof(e) : 1; }
        pfds[1].fd = bt_fd(&pfds[1].events);   // Bluetooth (D-Bus), once a Bluetooth page was opened
        if (g_quit) break;
        long long left = next - now_ms();
        int r = poll(pfds, 2, left <= 0 ? 0 : (int)ceil(left / cs));
        if (bt_process()) dirty = 1;
        struct pollfd pfd = pfds[0];
        if (r > 0 && !(pfd.revents & (POLLIN | POLLERR | POLLHUP | POLLNVAL))) continue;
        if (r < 0 && errno != EINTR) usleep(100000);
        if (r <= 0) continue;
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) { kbd_close(); kbd_missing = 1; dirty = 1; continue; }
        struct input_event ev;
        while (kbd_fd >= 0 && read(kbd_fd, &ev, sizeof ev) == (ssize_t)sizeof ev) {
            if (ev.type != EV_KEY) continue;
            last_input = now_ms();
            if (crit_active) {   // any key cancels the power-off for this level
                if (ev.value == 1) {
                    crit_active = 0; crit_cancel_pct = batt_pct; swallow = ev.code; dirty = 1;
                    LOGS("battery: power off cancelled by a key at %d %%", batt_pct);
                    show_toast("Power off cancelled – please charge");
                }
                continue;
            }
            if (ev.code == KEY_LEFTSHIFT || ev.code == KEY_RIGHTSHIFT) { g_shift = ev.value != 0; if (!screen_off) continue; }
            if (ev.code == KEY_TAB && ev.value == 0 && tab_held) { tab_down = 0; tab_held = 0; continue; }
            if (dimmed && !screen_off) {   // dimmed: any key only brightens again
                if (ev.value == 1) { display_on(); swallow = ev.code; dirty = 1; }
                continue;
            }
            if (screen_off) {   // wake only; the key itself does nothing else
                if (ev.value == 1) {
                    if (g_locked) { lock_armed = 0; lock_vis_until = now_ms() + lock_off_ms(); }
                    else { hdr_status_refresh(); hdr_next = now_ms() + 5000; }
                    screen_off = 0;          // let render() draw while the panel is still dark …
                    render(now_ms());
                    screen_off = 1;
                    display_on();            // … then switch the light on
                    swallow = ev.code;
                    dirty = 0;
                }
                if (ev.code == KEY_TAB && ev.value == 0) { tab_down = 0; tab_held = 0; }
                continue;
            }
            if (ev.code == swallow) { if (ev.value == 0) swallow = -1; continue; }
            if (g_locked) {   // only TAB, then ENTER; ESC darkens; device keys (volume/brightness) work
                if (is_device_key(ev.code) && (ev.value == 1 || (ev.value == 2 && repeatable(ev.code)))) {
                    lock_vis_until = now_ms() + lock_off_ms();
                    device_key(ev.code);
                    dirty = 1;
                    continue;
                }
                if (ev.value != 1) continue;
                lock_vis_until = now_ms() + lock_off_ms();
                if (ev.code == KEY_TAB) lock_armed = 1;
                else if (lock_armed && (ev.code == KEY_ENTER || ev.code == KEY_KPENTER || ev.code == KEY_OK)) {
                    g_locked = 0; lock_armed = 0;
                    LOGS("unlocked");
                    swallow = ev.code;   // its release and repeats must not reach the grid
                    play_sound("unlock.mp3");
                    last_input = now_ms();
                } else if (ev.code == KEY_ESC) { lock_armed = 0; display_off(); }
                else lock_armed = 0;
                dirty = 1;
                continue;
            }
            // TAB: a short press acts on release, holding it locks
            if (ev.code == KEY_TAB && (screen_id() == S_GRID || screen_id() == S_SEARCH)) {
                if (ev.value == 1) { tab_down = now_ms(); tab_held = 0; }
                else if (ev.value == 0) {
                    if (tab_down && !tab_held && now_ms() - tab_down < TAB_HINT_MS) handle_key(KEY_TAB, 0);
                    tab_down = 0; tab_held = 0; g_tab_frac = -1;
                    dirty = 1;
                }
                continue;
            }
            if (ev.value == 0) continue;
            if (ev.value == 2 && !repeatable(ev.code)) continue;   // autorepeat only for moving and deleting
            handle_key(ev.code, ev.value == 2);
            dirty = 1;
            if (g_quit) break;
        }
    }
    if (start_tab_mode() == 2) cfg_save();   // persist remembered last tab on clean exit
    settings_preload_shutdown();
    display_on();
    kbd_close();
    fb_close();
    return 0;
}
