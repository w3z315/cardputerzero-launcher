// Starting apps: the starting frame, running Exec in its own process group, ESC held to end it,
// and the toast about how it ended.
#define _GNU_SOURCE
#include "ui.h"
#include "settings.h"
#include <errno.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#define ESC_HOLD_MS 1500

static int group_alive(pid_t pg) { return kill(-pg, 0) == 0 || errno == EPERM; }

// Thin bar across the top of the app's picture while ESC is held, filling up to the 1.5 s mark.
// The pixels underneath are put back when ESC is released early.
static uint16_t s_under[4][SCR_W];
static int s_bar_drawn;

// Compact top-strip OSD while an app runs (brightness, volume, mute, screenshot).
#define APP_OSD_H 16
static uint16_t s_osd_under[APP_OSD_H][SCR_W];
static int s_osd_drawn;
static long long s_osd_until;

static void app_osd_clear(void)
{
    if (!s_osd_drawn || fb_open()) return;
    for (int y = 0; y < APP_OSD_H; y++) memcpy(fb_mem + (size_t)y * fb_line, s_osd_under[y], SCR_W * 2);
    s_osd_drawn = 0;
    s_osd_until = 0;
    fb_close();
}

static void app_osd_show(const char *label, int pct, int muted)
{
    if (s_bar_drawn || fb_open()) return;
    if (!s_osd_drawn)
        for (int y = 0; y < APP_OSD_H; y++) memcpy(s_osd_under[y], fb_mem + (size_t)y * fb_line, SCR_W * 2);
    gfx_rect(0, 0, SCR_W, APP_OSD_H, C_HEAD);
    gfx_rect(0, APP_OSD_H - 1, SCR_W, 1, muted ? C_MUTED : C_ACCENT);
    int tx = 6 + gfx_text(F_SMALL, 6, 12, label, C_TEXT) + 8;
    if (pct >= 0) {
        char v[16];
        if (muted) snprintf(v, sizeof v, "muted");
        else snprintf(v, sizeof v, "%d %%", pct);
        int vw = gfx_text_w(F_TAB, v);
        int rx = SCR_W - 6 - vw;
        gfx_text(F_TAB, rx, 12, v, muted ? C_MUTED : C_ACCENT);
        int bw = rx - tx - 8;
        if (bw > 24) {
            gfx_rrect(tx, 5, bw, 6, 3, C_PILL);
            int fw = bw * (pct > 100 ? 100 : pct) / 100;
            if (fw > 0) gfx_rrect(tx, 5, fw < 5 ? 5 : fw, 6, 3, muted ? C_MUTED : C_ACCENT);
        }
    }
    for (int y = 0; y < APP_OSD_H; y++) memcpy(fb_mem + (size_t)y * fb_line, g_back[y], SCR_W * 2);
    s_osd_drawn = 1;
    s_osd_until = now_ms() + 1300;
    fb_close();
}

static void esc_bar(double frac)
{
    app_osd_clear();
    if (fb_open()) return;
    if (!s_bar_drawn)
        for (int y = 0; y < 4; y++) memcpy(s_under[y], fb_mem + (size_t)y * fb_line, SCR_W * 2);
    uint16_t acc = (uint16_t)(((C_ACCENT >> 8) & 0xF800) | ((C_ACCENT >> 5) & 0x07E0) | ((C_ACCENT >> 3) & 0x1F));
    int w = (int)(SCR_W * (frac > 1 ? 1 : frac));
    for (int y = 0; y < 4; y++) {
        uint16_t *row = (uint16_t *)(fb_mem + (size_t)y * fb_line);
        for (int x = 0; x < SCR_W; x++) row[x] = x < w ? acc : 0;
    }
    s_bar_drawn = 1;
    fb_close();
}

static void esc_bar_clear(void)
{
    if (!s_bar_drawn || fb_open()) return;
    for (int y = 0; y < 4; y++) memcpy(fb_mem + (size_t)y * fb_line, s_under[y], SCR_W * 2);
    s_bar_drawn = 0;
    fb_close();
}

static void app_device_key(int code)
{
    int muted = 0, v;
    switch (code) {
    case KEY_BRIGHTNESSUP: case KEY_BRIGHTNESSDOWN: {
        int b = bl_read();
        if (b < 0) { app_osd_show("Brightness unavailable", -1, 1); return; }
        b = (b + 5) / 10 * 10 + (code == KEY_BRIGHTNESSUP ? 10 : -10);
        if (b < 10) b = 10;
        if (b > 100) b = 100;
        bl_write(b);
        g_cfg.brightness = b;
        user_bl = b;
        cfg_save();
        app_osd_show("Brightness", b, 0);
        return;
    }
    case KEY_VOLUMEUP: case KEY_VOLUMEDOWN:
        v = vol_change(code == KEY_VOLUMEUP ? 10 : -10, &muted);
        if (v < 0) app_osd_show("Volume unavailable", -1, 1);
        else { g_audio_muted = muted; app_osd_show("Volume", v, muted); }
        return;
    case KEY_MUTE:
        v = vol_toggle_mute(&muted);
        if (v < 0) app_osd_show("Audio unavailable", -1, 1);
        else { g_audio_muted = muted; app_osd_show("Sound", v, muted); }
        return;
    case KEY_SYSRQ: case KEY_PRINT: {
        static uint16_t shot[SCR_H * SCR_W];
        app_osd_clear();
        if (fb_open()) { app_osd_show("Screenshot failed", -1, 1); return; }
        for (int y = 0; y < SCR_H; y++) memcpy(&shot[y * SCR_W], fb_mem + (size_t)y * fb_line, SCR_W * 2);
        fb_close();
        char path[256];
        if (screenshot_save(shot, path, sizeof path)) app_osd_show("Screenshot failed", -1, 1);
        else app_osd_show("Screenshot saved", -1, 0);
        return;
    }
    }
}

// Runs Exec like APPLaunch (/bin/sh -c, own process group) and blocks until the whole group is gone.
// While the child runs the framebuffer belongs to it; the keyboard is watched (no grab) for ESC and
// global device keys (brightness, volume, mute, screenshot). A SIGTERM to us ends the app too.
static int run_app(app_t *a, int *esc_still_down)
{
    fb_close();
    kbd_close();
    prctl(PR_SET_CHILD_SUBREAPER, 1);
    pid_t pid = fork();
    if (pid < 0) { fb_open(); kbd_open(opt_grab); return -1; }
    if (pid == 0) {
        setpgid(0, 0);
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        signal(SIGTERM, SIG_DFL); signal(SIGINT, SIG_DFL); signal(SIGHUP, SIG_DFL); signal(SIGPIPE, SIG_DFL);
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        execl("/bin/sh", "sh", "-c", a->exec, (char *)NULL);
        _exit(127);
    }
    setpgid(pid, pid);
    kbd_open(0);
    int status = 0, leader_done = 0, esc_down = 0, hint_checked = 0;
    long long t0 = now_ms(), term_at = 0, esc_since = 0, esc_term = 0, batt_kill = 0;
    s_bar_drawn = 0;
    s_osd_drawn = 0;
    s_osd_until = 0;
    for (;;) {
        int st;
        pid_t r;
        // The settings worker must collect its own command exit statuses.
        pid_t target = settings_preloading() ? -pid : -1;
        while ((r = waitpid(target, &st, WNOHANG)) > 0)
            if (r == pid) { status = st; leader_done = 1; }
        if (leader_done && !group_alive(pid)) break;
        struct input_event ev;
        while (kbd_fd >= 0 && read(kbd_fd, &ev, sizeof ev) == (ssize_t)sizeof ev) {
            if (ev.type != EV_KEY) continue;
            if (ev.code == KEY_ESC) {
                if (ev.value == 1) { esc_since = now_ms(); esc_down = 1; }
                else if (ev.value == 0) { esc_since = 0; esc_down = 0; if (!esc_term) esc_bar_clear(); }
            } else if (is_device_key(ev.code)) {
                int rep_ok = ev.code == KEY_BRIGHTNESSUP || ev.code == KEY_BRIGHTNESSDOWN ||
                             ev.code == KEY_VOLUMEUP || ev.code == KEY_VOLUMEDOWN;
                if (ev.value == 1 || (ev.value == 2 && rep_ok)) app_device_key(ev.code);
            }
        }
        long long t = now_ms();
        if (s_osd_drawn && t >= s_osd_until) app_osd_clear();
        if (esc_since && !esc_term && t - esc_since >= 300) esc_bar((double)(t - esc_since) / ESC_HOLD_MS);
        if (esc_since && !esc_term && t - esc_since >= ESC_HOLD_MS) { esc_term = t; killpg(pid, SIGTERM); kill(pid, SIGTERM); }
        if (esc_term && t - esc_term >= 1000) { killpg(pid, SIGKILL); kill(pid, SIGKILL); }
        // empty battery while the app runs: end it, the countdown follows in the launcher
        if (t >= batt_next) {
            read_battery();
            if (!batt_kill && !esc_term && batt_critical()) {
                batt_kill = t;
                LOGS("battery %d %% while %s runs: ending the app for the power-off countdown", batt_pct, a->id);
                killpg(pid, SIGTERM); kill(pid, SIGTERM);
            }
        }
        if (batt_kill && t - batt_kill >= 2000) { killpg(pid, SIGKILL); kill(pid, SIGKILL); }
        // After 4 s, if the app has not drawn anything, say how to get out of it.
        if (!hint_checked && t - t0 >= 4000) {
            hint_checked = 1;
            if (!fb_open()) {
                int same = 1;
                for (int y = 0; y < SCR_H && same; y += 7)
                    if (memcmp(fb_mem + (size_t)y * fb_line, g_back[y], SCR_W * 2)) same = 0;
                if (same) {
                    const char *h = "Stuck? Hold ESC 1.5 s to end the app";
                    int w = gfx_text_w(F_SMALL, h) + 16;
                    gfx_rrect((SCR_W - w) / 2, 134, w, 18, 9, C_HEAD);
                    gfx_rrect_stroke((SCR_W - w) / 2, 134, w, 18, 9, 1, C_ACCENT);
                    gfx_text(F_SMALL, (SCR_W - w) / 2 + 8, 147, h, C_TEXT);
                    fb_present();
                }
                fb_close();
            }
        }
        if (g_quit) {
            if (!term_at) { term_at = t; killpg(pid, SIGTERM); kill(pid, SIGTERM); }
            else if (t - term_at > 2000) { killpg(pid, SIGKILL); kill(pid, SIGKILL); }
            if (t - term_at > 2600) break;
        }
        usleep(50000);
    }
    kbd_close();
    *esc_still_down = esc_term && esc_down;
    return esc_term ? -2 : WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

void launch(int idx)
{
    if (idx < 0) return;
    app_t *a = &g_apps[idx];
    if (a->builtin == 2) {   // the launcher's own settings
        a->count++; a->last_used = (long long)time(NULL); cfg_save();
        open_settings(P_MAIN);
        return;
    }
    if (a->terminal) { show_toast("Terminal app: starts only in APPLaunch"); return; }
    a->count++;
    a->last_used = (long long)time(NULL);
    snprintf(g_cfg.last, sizeof g_cfg.last, "%s", a->id);
    cfg_save();
    // starting frame: the app's icon and name over the dimmed launcher, then the app takes over
    render(now_ms());
    gfx_dim(0, 0, SCR_W, SCR_H, 70);
    gfx_rrect(110, 46, 100, 82, 10, C_HEAD);
    gfx_rrect_stroke(110, 46, 100, 82, 10, 1, C_ACCENT);
    draw_app_icon(a, idx, 142, 54, 36);
    int w = gfx_text_w(F_BOLD, a->name);
    gfx_text_fit(F_BOLD, w > 92 ? 114 : 160 - w / 2, 103, a->name, 92, C_TEXT);
    char sub[48];
    if (a->needs_cap) snprintf(sub, sizeof sub, "needs %s", a->needs_cap);
    else snprintf(sub, sizeof sub, "starting …");
    gfx_text(F_SMALL, 160 - gfx_text_w(F_SMALL, sub) / 2, 119, sub, a->needs_cap ? C_ACCENT : C_MUTED);
    fb_present();
    long long t0 = now_ms();
    int esc_down = 0;
    write_status(a->id);
    int rc = run_app(a, &esc_down);
    write_status(NULL);
    if (g_quit) return;
    if (fb_open()) { fprintf(stderr, "cardputerzero-launcher: framebuffer lost\n"); g_quit = 1; return; }
    if (esc_down) {
        // The app is gone but ESC is still held. Wait for the release so that holding on does not
        // run into APPLaunch's 3 s limit by accident (or start anything here).
        gfx_clear(C_BG);
        char m[96];
        snprintf(m, sizeof m, "%s closed", a->name);
        gfx_text(F_BOLD, (SCR_W - gfx_text_w(F_BOLD, m)) / 2, 78, m, C_TEXT);
        const char *l2 = "Release ESC";
        gfx_text(F_TEXT, (SCR_W - gfx_text_w(F_TEXT, l2)) / 2, 98, l2, C_ACCENT);
        fb_present();
        kbd_open(0);
        long long until = now_ms() + 10000;
        while (!g_quit && now_ms() < until) {
            struct input_event ev;
            int released = 0;
            while (kbd_fd >= 0 && read(kbd_fd, &ev, sizeof ev) == (ssize_t)sizeof ev)
                if (ev.type == EV_KEY && ev.code == KEY_ESC && ev.value == 0) released = 1;
            if (released) break;
            usleep(30000);
        }
        kbd_close();
    }
    if (kbd_open(opt_grab)) kbd_missing = 1;
    last_input = now_ms();
    if (rc == -2) { char m[96]; snprintf(m, sizeof m, "%s ended (ESC held)", a->name); show_toast(m); }
    else if (rc == 127) show_toast("Start failed: program not found");
    else if (rc != 0 && now_ms() - t0 < 1500) {
        char m[120];
        if (a->needs_cap) snprintf(m, sizeof m, "%s exited (code %d) · %s attached?", a->name, rc, a->needs_cap);
        else snprintf(m, sizeof m, "%s exited with code %d", a->name, rc);
        show_toast(m);
    }
    if (apps_reload_if_changed()) build_view();
    hdr_status_refresh();
}
