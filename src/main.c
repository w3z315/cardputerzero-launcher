// The launcher: grid launcher with favourites, categories and search for the CardputerZero.
// Draws straight into /dev/fb0 (RGB565, 320x170) and reads the built-in keyboard via evdev.
// Runs as an APPLaunch app or, with --standalone, as the launcher itself (cardputerzero-launcher.service).
#define _GNU_SOURCE
#include "launcher.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define VERSION "0.5.1"
#define HEAD_H 18
#define HINT_H 16
#define ESC_HOLD_MS 1500
#define TAB_HOLD_MS 3000   // TAB held this long locks (or turns the display off when lock is "off")
#define TAB_HINT_MS 500
#define LOCK_SHOW_MS 15000 // the visible lock screen goes dark after this long without keys

static int opt_standalone, opt_grab;

// LAUNCHER_CLOCK_SCALE=N (tests only): the idle timers run N times faster
static long long now_ms(void)
{
    static double scale = -1;
    if (scale < 0) { const char *e = getenv("LAUNCHER_CLOCK_SCALE"); scale = e && atof(e) > 0 ? atof(e) : 1; }
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)((ts.tv_sec * 1000LL + ts.tv_nsec / 1000000) * scale);
}

// ---------------------------------------------------------------- framebuffer + keyboard
static int fb_fd = -1, fb_line, fb_w = SCR_W, fb_h = SCR_H;
static size_t fb_len;
static uint8_t *fb_mem;

static int fb_open(void)
{
    const char *sim = getenv("LAUNCHER_FB");
    if (sim && *sim) {   // simulator: a plain file holding one RGB565 frame
        fb_fd = open(sim, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        if (fb_fd < 0 || ftruncate(fb_fd, SCR_W * SCR_H * 2) < 0) return -1;
        fb_line = SCR_W * 2;
        fb_len = SCR_W * SCR_H * 2;
    } else {
        fb_fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
        if (fb_fd < 0) return -1;
        struct fb_var_screeninfo v;
        struct fb_fix_screeninfo f;
        if (ioctl(fb_fd, FBIOGET_VSCREENINFO, &v) || ioctl(fb_fd, FBIOGET_FSCREENINFO, &f) || v.bits_per_pixel != 16) {
            close(fb_fd); fb_fd = -1; return -1;
        }
        fb_line = f.line_length;
        fb_w = v.xres < SCR_W ? (int)v.xres : SCR_W;
        fb_h = v.yres < SCR_H ? (int)v.yres : SCR_H;
        fb_len = f.smem_len;
    }
    fb_mem = mmap(NULL, fb_len, PROT_READ | PROT_WRITE, MAP_SHARED, fb_fd, 0);
    if (fb_mem == MAP_FAILED) { fb_mem = NULL; close(fb_fd); fb_fd = -1; return -1; }
    return 0;
}

static void fb_close(void)
{
    if (fb_mem) munmap(fb_mem, fb_len);
    if (fb_fd >= 0) close(fb_fd);
    fb_mem = NULL; fb_fd = -1;
}

static void fb_present(void)
{
    if (!fb_mem) return;
    for (int y = 0; y < fb_h; y++) memcpy(fb_mem + (size_t)y * fb_line, g_back[y], (size_t)fb_w * 2);
}

// Power the panel's backlight really off (bl_power 4) and back on. Backlight 0 alone leaves the
// panel faintly lit on the CardputerZero.
static void fb_blank(int off)
{
    if (fb_fd >= 0 && !getenv("LAUNCHER_FB")) ioctl(fb_fd, FBIOBLANK, off ? FB_BLANK_POWERDOWN : FB_BLANK_UNBLANK);
}

static void fb_black(void)
{
    if (!fb_mem) return;
    for (int y = 0; y < fb_h; y++) memset(fb_mem + (size_t)y * fb_line, 0, (size_t)fb_w * 2);
}

static int kbd_fd = -1, kbd_keep = -1;

static int kbd_open(int grab)
{
    const char *p = getenv("LAUNCHER_KBD");
    char path[300] = "";
    if (p && *p) snprintf(path, sizeof path, "%s", p);
    else if (!access("/dev/input/by-path/platform-3f804000.i2c-event", R_OK))
        snprintf(path, sizeof path, "/dev/input/by-path/platform-3f804000.i2c-event");
    else {
        DIR *d = opendir("/sys/class/input");
        struct dirent *e;
        while (d && (e = readdir(d))) {
            if (strncmp(e->d_name, "event", 5)) continue;
            char np[300], name[128] = "";
            snprintf(np, sizeof np, "/sys/class/input/%s/device/name", e->d_name);
            FILE *f = fopen(np, "r");
            if (f) { if (!fgets(name, sizeof name, f)) name[0] = 0; fclose(f); }
            if (strstr(name, "tca8418")) { snprintf(path, sizeof path, "/dev/input/%s", e->d_name); break; }
        }
        if (d) closedir(d);
    }
    if (!path[0]) return -1;
    kbd_fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (kbd_fd < 0) return -1;
    struct stat st;
    if (!fstat(kbd_fd, &st) && S_ISFIFO(st.st_mode))   // simulator FIFO: keep a writer so poll() never sees EOF
        kbd_keep = open(path, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    else if (grab)
        ioctl(kbd_fd, EVIOCGRAB, 1);
    return 0;
}

static void kbd_close(void)
{
    if (kbd_fd >= 0) close(kbd_fd);
    if (kbd_keep >= 0) close(kbd_keep);
    kbd_fd = kbd_keep = -1;
}

// ---------------------------------------------------------------- state
enum { M_GRID, M_SEARCH, M_MENU, M_HELP, M_UNINST, M_SETTINGS };
enum { TAB_FAV, TAB_ALL, TAB_N = 2 + CAT_N };
static const char *const TAB_LABEL[TAB_N] = {"★", "All", "Radio", "Tools", "Games", "System"};
#define V_BEYOND (-2)   // view_at(): past the end of this tab
#define V_EMPTY  (-1)   // empty favourite slot
#define V_MISSING (-3)  // favourite slot naming an app that is not installed

static int mode = M_GRID, tab = TAB_FAV, help_return = M_GRID, help_page;
static int tab_page[TAB_N], tab_sel[TAB_N];
static int view[512], nview;
static unsigned char view_sugg[512];   // ★ tab: slot shows a suggestion, not a saved favourite

static char query[32];
static int hits[512], nhits, hit_sel, hit_top, pick_slot = -1;   // pick_slot: search fills this favourite slot

enum { MI_SLOT, MI_UNFAV, MI_CAT, MI_HIDE, MI_INFO, MI_UNINST, MI_SORT };
static int menu_sugg_slot = -1;   // menu opened on a suggested ★ slot
static int menu_items[7], menu_n, menu_app = -1, menu_sel, menu_from_search, menu_pick, menu_info;

static char toast[160];
static char big_note[48];          // large centred note, e.g. the new sort order
static long long big_note_until;
static long long toast_until;
static volatile sig_atomic_t g_quit;
static int kbd_missing;
static int clear_armed = -1;            // favourite slot whose missing app is cleared by a second OK
static long long clear_until;

static void show_toast(const char *msg)
{
    snprintf(toast, sizeof toast, "%s", msg);
    toast_until = now_ms() + 2200;
}


static int tab_count(int t)
{
    if (t == TAB_FAV) return FAV_SLOTS;
    int n = 0;
    for (int i = 0; i < g_napps; i++)
        if (!app_hidden(&g_apps[i]) && (t == TAB_ALL || g_apps[i].cat == t - 2)) n++;
    return n;
}
static int tab_shown(int t) { return t == TAB_FAV || t == TAB_ALL || tab_count(t) > 0; }   // empty categories hide

static int fav_slot(int app);
static const char *const SORT_LABEL[3] = {"A–Z", "frequent", "recent"};
static const char *const SORT_KEY[3] = {"az", "frequent", "recent"};
static int sort_mode(void)
{
    for (int i = 0; i < 3; i++) if (!strcmp(g_cfg.sort, SORT_KEY[i])) return i;
    if (!strcmp(g_cfg.sort, "haeufig") || !strcmp(g_cfg.sort, "häufig")) return 1;   // configs from the German build
    if (!strcmp(g_cfg.sort, "zuletzt")) return 2;
    return 0;
}
static int s_sort_all;
// A–Z; in "All" newly installed, never started apps come first
static int cmp_az(const void *x, const void *y)
{
    if (s_sort_all) {
        int na = app_is_new(&g_apps[*(const int *)x]), nb = app_is_new(&g_apps[*(const int *)y]);
        if (na != nb) return nb - na;
    }
    return app_cmp_name(x, y);
}
// most recently started first; apps never started follow by install time, newest first, so the
// order differs from A–Z even before there is much usage
static int cmp_recent(const void *x, const void *y)
{
    const app_t *a = &g_apps[*(const int *)x], *b = &g_apps[*(const int *)y];
    if (a->last_used != b->last_used) return b->last_used > a->last_used ? 1 : -1;
    if (a->mtime != b->mtime) return b->mtime > a->mtime ? 1 : -1;
    return app_cmp_name(x, y);
}
// most used first; ties: most recently started, then name
static int cmp_usage(const void *x, const void *y)
{
    const app_t *a = &g_apps[*(const int *)x], *b = &g_apps[*(const int *)y];
    if (a->count != b->count) return b->count - a->count;
    if (a->last_used != b->last_used) return b->last_used > a->last_used ? 1 : -1;
    return app_cmp_name(x, y);
}

static void build_view(void)
{
    if (!tab_shown(tab)) tab = TAB_ALL;
    nview = 0;
    if (tab == TAB_FAV) {
        for (int i = 0; i < FAV_SLOTS; i++) {
            int a = app_find(g_cfg.fav[i]);
            view_sugg[nview] = 0;
            view[nview++] = a >= 0 ? a : g_cfg.fav[i][0] ? V_MISSING : V_EMPTY;
        }
        // Empty slots show the most used apps that are not favourites yet. Saved favourites keep their
        // digit; suggestions are not written to the config and change as usage changes.
        if (g_cfg.fill_favorites) {
            int cand[512], nc = 0;
            for (int i = 0; i < g_napps && nc < 512; i++)
                if (!app_hidden(&g_apps[i]) && fav_slot(i) < 0) cand[nc++] = i;
            qsort(cand, nc, sizeof *cand, cmp_usage);
            for (int i = 0, k = 0; i < FAV_SLOTS && k < nc; i++)
                if (view[i] == V_EMPTY) { view[i] = cand[k++]; view_sugg[i] = 1; }
        }
    } else {
        for (int i = 0; i < g_napps; i++)
            if (!app_hidden(&g_apps[i]) && (tab == TAB_ALL || g_apps[i].cat == tab - 2)) view[nview++] = i;
        int so = sort_mode();
        s_sort_all = tab == TAB_ALL;
        qsort(view, nview, sizeof *view, so == 1 ? cmp_usage : so == 2 ? cmp_recent : cmp_az);
    }
    int pages = nview ? (nview + 9) / 10 : 1;
    if (tab_page[tab] >= pages) tab_page[tab] = pages - 1;
    int on_page = nview - tab_page[tab] * 10;
    if (on_page > 10) on_page = 10;
    if (tab != TAB_FAV && tab_sel[tab] >= on_page) tab_sel[tab] = on_page > 0 ? on_page - 1 : 0;
}

static int pages(void) { return nview ? (nview + 9) / 10 : 1; }
static int view_at(int pos) { int i = tab_page[tab] * 10 + pos; return i < nview ? view[i] : V_BEYOND; }
static int selected_app(void) { int a = view_at(tab_sel[tab]); return a >= 0 ? a : -1; }
static int on_page_count(void) { int n = nview - tab_page[tab] * 10; return n > 10 ? 10 : n < 0 ? 0 : n; }

static int fav_slot(int app)
{
    for (int i = 0; i < FAV_SLOTS; i++) if (!strcmp(g_cfg.fav[i], g_apps[app].id)) return i;
    return -1;
}

// ---------------------------------------------------------------- status (battery, clock, display)
static int batt_pct = -1, batt_chg, batt_warned, batt_dis;   // batt_dis: status "Discharging" (on battery)
static long batt_ua, batt_uv;   // current (µA, negative while discharging, 0 = unknown) and voltage (µV)
static char batt_status[24];
static long long batt_next;

// one line per event on stderr (the journal when run as a service), with the time
#define LOGS(...) do { time_t lt_ = time(NULL); char ts_[16]; strftime(ts_, sizeof ts_, "%H:%M:%S", localtime(&lt_)); \
    fprintf(stderr, "launcher %s: ", ts_); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } while (0)

static void read_line_s(const char *path, char *out, size_t cap)
{
    out[0] = 0;
    FILE *f = fopen(path, "r");
    if (!f) return;
    if (!fgets(out, (int)cap, f)) out[0] = 0;
    fclose(f);
    out[strcspn(out, "\n")] = 0;
}

// LAUNCHER_SIM_BATTERY=N: N % on battery; otherwise the first power supply of type Battery
// (BQ27220 on the CardputerZero), under LAUNCHER_SYSROOT if set. LAUNCHER_BATT_MS: read interval.
static void read_battery(void)
{
    const char *iv = getenv("LAUNCHER_BATT_MS");
    batt_next = now_ms() + (iv && atoi(iv) > 0 ? atoi(iv) : 30000);
    const char *sim = getenv("LAUNCHER_SIM_BATTERY");
    if (sim) { batt_pct = atoi(sim); batt_chg = 0; batt_dis = 1; batt_ua = 0; batt_uv = 0; snprintf(batt_status, sizeof batt_status, "Discharging"); }
    else {
        const char *root = getenv("LAUNCHER_SYSROOT");
        char dir[300];
        snprintf(dir, sizeof dir, "%s/sys/class/power_supply", root && *root ? root : "");
        batt_pct = -1; batt_dis = 0; batt_ua = 0; batt_uv = 0; batt_status[0] = 0;
        DIR *d = opendir(dir);
        struct dirent *e;
        while (d && (e = readdir(d))) {
            if (e->d_name[0] == '.') continue;
            char p[600], buf[32];
            snprintf(p, sizeof p, "%s/%s/type", dir, e->d_name);
            read_line_s(p, buf, sizeof buf);
            if (strncmp(buf, "Battery", 7)) continue;
            snprintf(p, sizeof p, "%s/%s/capacity", dir, e->d_name);
            read_line_s(p, buf, sizeof buf);
            batt_pct = buf[0] ? atoi(buf) : -1;
            snprintf(p, sizeof p, "%s/%s/status", dir, e->d_name);
            read_line_s(p, batt_status, sizeof batt_status);
            batt_chg = !strncmp(batt_status, "Charging", 8) || !strncmp(batt_status, "Full", 4);
            batt_dis = !strncmp(batt_status, "Discharging", 11);   // on USB and full it says "Not charging"
            snprintf(p, sizeof p, "%s/%s/current_now", dir, e->d_name);
            read_line_s(p, buf, sizeof buf);
            batt_ua = atol(buf);
            snprintf(p, sizeof p, "%s/%s/voltage_now", dir, e->d_name);
            read_line_s(p, buf, sizeof buf);
            batt_uv = atol(buf);
            break;
        }
        if (d) closedir(d);
    }
    if (batt_pct >= 0 && batt_pct <= 5 && !batt_chg && !batt_warned) {
        char m[64];
        snprintf(m, sizeof m, "Battery %d %% – charge soon", batt_pct);
        show_toast(m);
        batt_warned = 1;
    }
    if (batt_chg || batt_pct > 10) batt_warned = 0;
}

// Empty battery: at or below the threshold and on battery, a 30 s countdown, then power off. Any key
// cancels it until the level drops further (or recovers above the threshold / the charger is in).
#define CRIT_MS 30000
static int crit_active, crit_cancel_pct = -1;
static long long crit_until;
static int batt_off_pct(void) { return g_cfg.batt_off < 0 ? 3 : g_cfg.batt_off; }   // 3 % as APPLaunch
static int batt_critical(void)   // 1 when the countdown should run
{
    int thr = batt_off_pct();
    if (!batt_dis || batt_pct < 0 || thr <= 0 || batt_pct > thr) { crit_cancel_pct = -1; return 0; }
    return crit_cancel_pct < 0 || batt_pct < crit_cancel_pct;
}

// Display off after dark_time without keys, or TAB held; any key wakes it (and is not acted on).
// Idle: after dark_time the display dims, after dim_time more it locks (lock "auto") or goes off,
// and a visible lock screen goes off after 15 s. "Off" also paints the framebuffer black, so the
// screen is dark even if the panel keeps some light at backlight 0.
static int screen_off, dimmed, user_bl = -1;
static long long last_input, dark_ms, dim_ms, dim_since;

static int user_brightness(void)
{
    if (user_bl > 0) return user_bl;
    int b = g_cfg.brightness > 0 ? g_cfg.brightness : g_al_brightness > 0 ? g_al_brightness : bl_read();
    return b > 0 ? b : 70;
}

static void fb_black(void);

static void write_status(const char *app);
static void display_dim(void)
{
    if (dimmed || screen_off) return;
    LOGS("display dimmed (no key for dark_time)");
    int b = bl_read();
    if (b > 0) user_bl = b;
    int d = user_brightness() * 15 / 100;
    bl_write(d < 3 ? 3 : d);
    dimmed = 1;
    dim_since = now_ms();
    write_status(NULL);
}

static void display_off(void)
{
    if (screen_off) return;
    LOGS("display off");
    if (!dimmed) { int b = bl_read(); if (b > 0) user_bl = b; }
    // black first, and give the panel's deferred update time to copy it to the display memory
    // before the pipe stops; otherwise the last picture stays in the panel
    // M5's pwm-backlight driver stops the PWM at level 0 and a stopped PWM leaves the LED at full
    // brightness (FBIOBLANK / bl_power 4 do the same). Level 1 keeps the PWM running at 1 % duty:
    // the darkest state reachable without a driver change. The black frame hides the picture.
    fb_black();
    usleep(150000);   // let the deferred update copy it to the panel
    bl_write(1);      // the driver keeps the PWM running at level 1 …
    if (strcmp(g_cfg.backlight_off, "min")) {   // … then the expander's PWM to 0 % duty: really dark
        usleep(20000);
        if (bl_pwm_dark()) fprintf(stderr, "cardputerzero-launcher: PWM 0 %% not possible, backlight at level 1\n");
    }
    screen_off = 1;
    dimmed = 0;
    write_status(NULL);
}

static void display_on(void)   // full brightness again, from dimmed or off
{
    if (!screen_off && !dimmed) return;
    LOGS("display on (from %s)", screen_off ? "off" : "dimmed");
    if (screen_off) fb_blank(0);
    int b = user_brightness();
    bl_write(b);   // the driver rewrites both PWM registers
    if (!bl_pwm_matches(b)) { bl_write(b > 10 ? b - 1 : b + 1); bl_write(b); }   // once more if it did not stick
    screen_off = 0;
    dimmed = 0;
}

// ---------------------------------------------------------------- drawing
static void pill(int x, int y, int w, int h, uint32_t c) { gfx_rrect(x, y, w, h, h / 2.f, c); }

static void draw_header(void)
{
    gfx_rect(0, 0, SCR_W, HEAD_H, C_HEAD);
    // right: clock + battery
    int rx = SCR_W - 3;
    if (batt_pct >= 0) {
        char b[16];
        snprintf(b, sizeof b, "%s%d", batt_chg ? "⚡" : "", batt_pct);
        int w = gfx_text_w(F_TAB, b);
        rx -= w + 8;
        pill(rx, 2, w + 8, 14, batt_pct <= 15 && !batt_chg ? C_BATT_LO : C_BATT);
        gfx_text(F_TAB, rx + 4, 13, b, 0xFFFFFF);
        rx -= 5;
    }
    time_t t = time(NULL);
    struct tm *tm = localtime(&t);
    if (tm->tm_year + 1900 >= 2024) {   // no clock until the time is set
        char clk[8];
        strftime(clk, sizeof clk, "%H:%M", tm);
        int w = gfx_text_w(F_DIGIT, clk);
        rx -= w;
        gfx_text(F_DIGIT, rx, 13, clk, C_TEXT);
        rx -= 6;
    }
    // left: "Q ‹  ★ · Alle · …  › E". Try the roomiest variant that fits next to clock and battery.
    // gap: space either side of the "·" separator; gap < 0: no separator, -gap px of space instead
    struct { const font_t *f; int gap, arrows, pills, shorten; } v[] = {
        {F_SMALL, 5, 1, 1, 0}, {F_TAB, 5, 1, 1, 0}, {F_TAB, 4, 0, 1, 0}, {F_TAB, -7, 0, 1, 0},
        {F_TAB, -6, 0, 1, 1}, {F_TAB, 3, 0, 0, 1}};
    int pick = 5;
    const char *labels[TAB_N];
    for (int k = 0; k < 6; k++) {
        const font_t *f = v[k].f;
        int w = 3;
        if (v[k].pills) w += gfx_text_w(F_TAB, "Q") + 6 + 6 + gfx_text_w(F_TAB, "E") + 6 + 6;
        else w += gfx_text_w(F_TAB, "Q") + 4 + gfx_text_w(F_TAB, "E") + 4;
        if (v[k].arrows) w += (gfx_text_w(f, "‹") + 3) * 2;
        int first = 1;
        for (int i2 = 0; i2 < TAB_N; i2++) {
            if (!tab_shown(i2)) continue;
            const char *l = v[k].shorten && i2 == 3 ? "Tools" : TAB_LABEL[i2];
            w += gfx_text_w(f, l) + (first ? 0 : v[k].gap < 0 ? -v[k].gap : v[k].gap * 2 + gfx_text_w(f, "·"));
            first = 0;
        }
        if (w <= rx - 2) { pick = k; break; }
    }
    const font_t *f = v[pick].f;
    int gap = v[pick].gap, x = 3;
    for (int i2 = 0; i2 < TAB_N; i2++) labels[i2] = v[pick].shorten && i2 == 3 ? "Tools" : TAB_LABEL[i2];
    if (v[pick].pills) {   // key pill in the hint-bar style, vertically centred like the tab pills
        int kw = gfx_text_w(F_TAB, "Q");
        gfx_rrect(x, 2, kw + 6, 14, 3, C_PILL);
        gfx_text(F_TAB, x + 3, 13, "Q", C_TEXT);
        x += kw + 6 + 6;
    } else { gfx_text(F_TAB, x, 13, "Q", C_MUTED); x += gfx_text_w(F_TAB, "Q") + 4; }
    if (v[pick].arrows) { gfx_text(f, x, 13, "‹", C_MUTED); x += gfx_text_w(f, "‹") + 3; }
    int first = 1;
    for (int i2 = 0; i2 < TAB_N; i2++) {
        if (!tab_shown(i2)) continue;
        if (!first) {
            if (gap < 0) x += -gap;
            else { x += gap; gfx_text(f, x, 13, "·", C_MUTED); x += gfx_text_w(f, "·") + gap; }
        }
        first = 0;
        int w = gfx_text_w(f, labels[i2]);
        if (i2 == tab) {
            pill(x - 3, 2, w + 6, 14, C_ACCENT);
            gfx_text(f, x, 13, labels[i2], C_ONACC);
        } else {
            gfx_text(f, x, 13, labels[i2], C_TEXT);
        }
        x += w;
    }
    x += 6;
    if (v[pick].arrows) { gfx_text(f, x, 13, "›", C_MUTED); x += gfx_text_w(f, "›") + 3; }
    if (v[pick].pills) {
        int kw = gfx_text_w(F_TAB, "E");
        gfx_rrect(x, 2, kw + 6, 14, 3, C_PILL);
        gfx_text(F_TAB, x + 3, 13, "E", C_TEXT);
    } else gfx_text(F_TAB, x + 1, 13, "E", C_MUTED);
}

// Hint bar: up to three key pills with a muted word each. A toast takes the bar over while it shows.
// Hint bar: key pills with a muted word each (up to four) and an optional muted note on the right.
// The spacing tightens when the bar is full. g_hint_keys / g_hint_over record what was drawn, for
// the --hint-check test. A toast takes the bar over while it shows.
static char g_hint_keys[96];
static int g_hint_over;

static void draw_hints4(const char *const *kt, int n, const char *right)
{
    gfx_rect(0, SCR_H - HINT_H, SCR_W, HINT_H, C_HEAD);
    int base = SCR_H - 4;
    g_hint_keys[0] = 0;
    g_hint_over = 0;
    for (int i = 0; i < n; i++) if (kt[2 * i]) {
        size_t l = strlen(g_hint_keys);
        snprintf(g_hint_keys + l, sizeof g_hint_keys - l, "%s|", kt[2 * i]);
    }
    if (now_ms() < toast_until) {
        gfx_rect(0, SCR_H - HINT_H, 3, HINT_H, C_ACCENT);
        gfx_text_fit(F_SMALL, 8, base, toast, SCR_W - 12, C_TEXT);
        return;
    }
    int rw = right ? gfx_text_w(F_SMALL, right) + 8 : 0;
    int pad = 4, gap = 9;
    for (int attempt = 0; attempt < 3; attempt++) {   // full spacing, then tighter
        int w = 4;
        for (int i = 0; i < n; i++) if (kt[2 * i])
            w += gfx_text_w(F_SMALL, kt[2 * i]) + 2 * pad + 3 + gfx_text_w(F_SMALL, kt[2 * i + 1]) + gap;
        if (w - gap <= SCR_W - 4 - rw) break;
        pad = attempt == 0 ? 3 : 2;
        gap = attempt == 0 ? 6 : 4;
    }
    int x = 4;
    for (int i = 0; i < n; i++) {
        const char *k = kt[2 * i], *t = kt[2 * i + 1];
        if (!k) continue;
        int kw = gfx_text_w(F_SMALL, k);
        gfx_rrect(x, SCR_H - 15, kw + 2 * pad, 14, 3, C_PILL);
        gfx_text(F_SMALL, x + pad, base, k, C_TEXT);
        x += kw + 2 * pad + 3;
        x += gfx_text(F_SMALL, x, base, t, C_MUTED) + gap;
    }
    if (x - gap > SCR_W - 4 - rw) g_hint_over = 1;
    if (right) gfx_text(F_SMALL, SCR_W - 4 - gfx_text_w(F_SMALL, right), base, right, C_MUTED);
}

static void draw_hints(const char *k1, const char *t1, const char *k2, const char *t2, const char *k3, const char *t3,
                       const char *right)
{
    const char *kt[6] = {k1, t1, k2, t2, k3, t3};
    draw_hints4(kt, 3, right);
}

static void draw_app_icon(app_t *a, int idx, int x, int y, int size)
{
    app_icons(a);
    if (a->ic_state == 1) gfx_icon(size >= 36 ? &a->ic36 : size >= 32 ? &a->ic32 : &a->ic25, x, y);
    else gfx_initials(a->name, x, y, size, (uint32_t)idx * 2654435761u >> 7);
}

// Tile layout, the same for every tile: digit in the top-left corner, a 32 px icon centred at a
// fixed top edge, below it a text zone for up to two lines. All tiles use one type size (DejaVu 10);
// a name that does not fit even on two lines uses the condensed cut of the same size. A single
// word that is too long is hyphenated ("Fleder-/maus") rather than set smaller.
#define TILE_W 60
#define TILE_H 64
#define TILE_TEXT_W 54   // 3 px padding each side
#define TILE_ICON 32
#define TILE_ICON_Y 5
typedef struct { const font_t *f; int lines; char l1[64], l2[64]; } name_fit_t;

static int vowel(char c) { return c && strchr("aeiouyAEIOUY", c) != NULL; }
static int ink_w(const font_t *f, const char *s) { int l, r; gfx_text_ink(f, s, &l, &r); return r - l; }

static int split_name(const font_t *f, const char *s, int maxw, char *l1, char *l2)
{
    int best = -1, best_w = 1 << 30, n = (int)strlen(s), hyph = 0;
    for (int pass = 0; pass < 2 && best < 0; pass++) {   // pass 0: at spaces/hyphens; pass 1: hyphenate a word
        for (int i = 2; i < n - 2; i++) {
            char a[64], b[64];
            if (pass == 0) {
                if (s[i] == ' ') { snprintf(a, sizeof a, "%.*s", i, s); snprintf(b, sizeof b, "%s", s + i + 1); }
                else if (s[i] == '-') { snprintf(a, sizeof a, "%.*s", i + 1, s); snprintf(b, sizeof b, "%s", s + i + 1); }
                else continue;
            } else {
                if (((unsigned char)s[i] & 0xC0) == 0x80 || s[i] == ' ' || s[i - 1] == ' ') continue;
                if (i < 3 || n - i < 3) continue;   // keep at least 3 letters on each line
                // rough syllable rule: break before a consonant that starts a syllable
                if (!vowel(s[i + 1]) || vowel(s[i])) continue;
                snprintf(a, sizeof a, "%.*s-", i, s);
                snprintf(b, sizeof b, "%s", s + i);
            }
            int w = ink_w(f, a) > ink_w(f, b) ? ink_w(f, a) : ink_w(f, b);
            if (w <= maxw && w < best_w) { best_w = w; best = i; hyph = pass; snprintf(l1, 64, "%s", a); snprintf(l2, 64, "%s", b); }
        }
    }
    (void)hyph;
    return best >= 0;
}

static name_fit_t fit_name(const char *s)
{
    const font_t *fonts[2] = {F_TAB, F_COND10};
    name_fit_t r = {0};
    for (int i = 0; i < 2; i++) {
        const font_t *f = fonts[i];
        if (ink_w(f, s) <= TILE_TEXT_W) { r.f = f; r.lines = 1; snprintf(r.l1, 64, "%s", s); return r; }
        if (split_name(f, s, TILE_TEXT_W, r.l1, r.l2)) { r.f = f; r.lines = 2; return r; }
    }
    r.f = F_COND10; r.lines = 1; snprintf(r.l1, 64, "%s", s);   // drawn with "…"
    return r;
}

// Where the parts of a tile go; also used by --layout-check.
static void tile_text_lines(const name_fit_t *nf, int y, int *b1, int *b2)
{
    if (nf->lines == 1) { *b1 = y + 53; *b2 = 0; }     // centred in the text zone y+39..y+62
    else { *b1 = y + 48; *b2 = y + 59; }
}

static void tile_base(int x, int y, int sel)
{
    if (sel) {
        gfx_rrect_a(x, y, TILE_W, TILE_H, 7, C_SEL_BG, g_has_wall ? 240 : 255);
        gfx_rrect_stroke(x, y, TILE_W, TILE_H, 7, 2, C_ACCENT);
    } else if (g_has_wall) {
        gfx_rrect_a(x, y, TILE_W, TILE_H, 7, C_TILE, 170);
        gfx_rrect_stroke(x, y, TILE_W, TILE_H, 7, 1, C_EDGE);
    } else {
        gfx_rrect(x, y, TILE_W, TILE_H, 7, C_TILE);
    }
}

static void draw_tile(int pos, int x, int y)
{
    int a = view_at(pos), sel = mode == M_GRID && pos == tab_sel[tab];
    char digit[2] = {(char)('0' + (pos + 1) % 10), 0};
    int cx = x + TILE_W / 2;
    if (a == V_BEYOND) return;
    if (a == V_EMPTY || a == V_MISSING) {   // empty slot, or the app it names is gone
        if (g_has_wall) gfx_rrect_a(x, y, TILE_W, TILE_H, 7, C_BG, 170);
        if (sel) gfx_rrect_stroke(x, y, TILE_W, TILE_H, 7, 2, C_ACCENT);
        else gfx_dashed_rrect(x, y, TILE_W, TILE_H, C_LINE);
        gfx_text(F_DIGIT, x + 4, y + 12, digit, sel ? C_ACCENT : C_MUTED);
        gfx_text_center(F_TAB, cx, y + 36, a == V_EMPTY ? "empty" : "missing", C_MUTED);
        if (a == V_MISSING) {
            const char *id = g_cfg.fav[tab_page[tab] * 10 + pos];
            if (ink_w(F_COND9, id) <= TILE_TEXT_W) gfx_text_center(F_COND9, cx, y + 52, id, C_MUTED);
            else gfx_text_fit(F_COND9, x + 3, y + 52, id, TILE_TEXT_W, C_MUTED);
        }
        return;
    }
    app_t *ap = &g_apps[a];
    tile_base(x, y, sel);
    draw_app_icon(ap, a, x + (TILE_W - TILE_ICON) / 2, y + TILE_ICON_Y, TILE_ICON);
    name_fit_t nf = fit_name(ap->name);
    uint32_t tc = sel ? 0xFFFFFF : C_TEXT;
    int b1, b2;
    tile_text_lines(&nf, y, &b1, &b2);
    if (ink_w(nf.f, nf.l1) > TILE_TEXT_W) gfx_text_fit(nf.f, x + 3, b1, nf.l1, TILE_TEXT_W, tc);
    else gfx_text_center(nf.f, cx, b1, nf.l1, tc);
    if (nf.lines == 2) gfx_text_center(nf.f, cx, b2, nf.l2, tc);
    if (ap->terminal) {   // needs a terminal, which only APPLaunch has: dimmed, with a ">_" mark
        gfx_dim(x + (TILE_W - TILE_ICON) / 2, y + TILE_ICON_Y, TILE_ICON, TILE_ICON, 110);
        gfx_text(F_COND9, x + TILE_W - 14, y + 11, ">_", C_MUTED);
    } else if (app_is_new(ap)) {   // newly installed, never started: small accent dot top right
        gfx_rrect(x + TILE_W - 10, y + 5, 6, 6, 3, C_ACCENT);
    }
    int sugg = tab == TAB_FAV && view_sugg[tab_page[tab] * 10 + pos];
    uint32_t dc = tab != TAB_FAV ? (sel ? C_ACCENT : C_MUTED) : sugg ? (sel ? C_TEXT : C_MUTED) : C_ACCENT;
    gfx_text(F_DIGIT, x + 4, y + 12, digit, dc);
}

static void center_note(const char *l1, const char *l2)
{
    int y = 84;
    gfx_text_fit(F_TEXT, (SCR_W - (gfx_text_w(F_TEXT, l1) < 300 ? gfx_text_w(F_TEXT, l1) : 300)) / 2, y, l1, 300, C_MUTED);
    if (l2) gfx_text_fit(F_SMALL, (SCR_W - (gfx_text_w(F_SMALL, l2) < 300 ? gfx_text_w(F_SMALL, l2) : 300)) / 2, y + 16, l2, 300, C_MUTED);
}

static void draw_grid(void)
{
    if (g_napps == 0) { center_note("No apps found", "in /usr/share/APPLaunch/applications"); return; }
    if (tab != TAB_FAV && nview == 0) {
        char m[64];
        snprintf(m, sizeof m, "No apps in %s", TAB_LABEL[tab]);
        center_note(m, "TAB on an app → change category");
        return;
    }
    for (int pos = 0; pos < 10; pos++) draw_tile(pos, 4 + (pos % 5) * 63, HEAD_H + 2 + (pos / 5) * 67);
    int np = pages();
    if (np > 1) {   // page bar in the 2 px below the tiles: one segment per page, the current one lit
        int gap = 3, w = (312 - gap * (np - 1)) / np;
        for (int i = 0; i < np; i++)
            gfx_rect(4 + i * (w + gap), HEAD_H + 2 + 131 + 1, w, 2, i == tab_page[tab] ? C_ACCENT : C_LINE);
    }
}

// Name with the matched part in accent colour (match on the folded name, so "o" also marks "ö").
static void draw_highlighted(const font_t *f, int x, int base, const char *s, const char *q, int maxw, uint32_t c)
{
    if (!q) q = "";
    size_t n = strlen(q);
    const char *m = NULL;
    for (const char *p = s; n && *p; p++) if (!strncasecmp(p, q, n)) { m = p; break; }
    if (!m || gfx_text_w(f, s) > maxw) { gfx_text_fit(f, x, base, s, maxw, c); return; }
    char buf[96];
    snprintf(buf, sizeof buf, "%.*s", (int)(m - s), s);
    x += gfx_text(f, x, base, buf, c);
    snprintf(buf, sizeof buf, "%.*s", (int)n, m);
    x += gfx_text(f, x, base, buf, C_ACCENT);
    gfx_text(f, x, base, m + n, c);
}

// One-line names in lists: bold 12, then bold 11, then cut with "…".
static void draw_name_line(int x, int base, const char *s, int maxw, uint32_t c, const char *hl)
{
    const font_t *f = gfx_text_w(F_BOLD, s) <= maxw ? F_BOLD : F_DIGIT;
    draw_highlighted(f, x, base, s, hl, maxw, c);
}

static void draw_setting_hit(int k, int y);
static void draw_search(long long now)
{
    gfx_rrect(4, 20, 312, 20, 6, C_TILE);
    gfx_rrect_stroke(4, 20, 312, 20, 6, 1, C_ACCENT);
    char cnt[32] = "";
    if (query[0] && nhits) snprintf(cnt, sizeof cnt, nhits == 1 ? "1 hit" : "%d hits", nhits);
    int cw = cnt[0] ? gfx_text_w(F_SMALL, cnt) : 0;
    int room = 310 - 11 - cw - 8;   // keep the text inside the field and clear of the count
    int x = 11;
    if (query[0]) {
        const char *s = query;
        while (*s && gfx_text_w(F_INPUT, s) > room - 8) s++;   // show the end of a long query
        if (s != query) x += gfx_text(F_INPUT, x, 35, "…", C_MUTED);
        x += gfx_text(F_INPUT, x, 35, s, C_TEXT);
    } else {
        char ph[64];
        if (pick_slot >= 0) snprintf(ph, sizeof ph, "Find app for slot %d …", (pick_slot + 1) % 10);
        else snprintf(ph, sizeof ph, "App, category, command …");
        gfx_text_fit(F_INPUT, x + 4, 35, ph, room, C_MUTED);
    }
    if ((now / 530) % 2 == 0) gfx_rect(x + 1, 24, 1, 13, C_ACCENT);
    if (cnt[0]) gfx_text(F_SMALL, 310 - cw, 34, cnt, C_MUTED);
    if (!nhits) {
        if (g_napps == 0) center_note("No apps found", "in /usr/share/APPLaunch/applications");
        else if (query[0]) {
            char m[80];
            snprintf(m, sizeof m, "Nothing found for “%s”", query);
            center_note(m, "⌫ deletes · ESC back");
        }
        return;
    }
    for (int r = 0; r < 3 && hit_top + r < nhits; r++) {
        int i = hit_top + r, y = 42 + r * 33, a = hits[i];
        if (i == hit_sel) {
            gfx_rrect(4, y, 312, 32, 7, C_SEL_BG);
            gfx_rrect_stroke(4, y, 312, 32, 7, 2, C_ACCENT);
        }
        if (a <= -1000) { draw_setting_hit(-1000 - a, y); continue; }   // a setting
        app_t *ap = &g_apps[a];
        draw_app_icon(ap, a, 10, y + 4, 25);
        int slot = fav_slot(a), sw = 0;
        if (slot >= 0) {
            char s[8];
            snprintf(s, sizeof s, "★%d", (slot + 1) % 10);
            sw = gfx_text_w(F_DIGIT, s) + 6;
            gfx_text(F_DIGIT, 309 - sw + 6, y + 14, s, C_ACCENT);
        }
        draw_name_line(42, y + 14, ap->name, 264 - sw, C_TEXT, query);
        char sub[240];
        snprintf(sub, sizeof sub, "%s%s%s%s%s · %s", CAT_NAMES[ap->cat], app_hidden(ap) ? " · hidden" : "",
                 ap->terminal ? " · terminal, APPLaunch only" : "", ap->needs_cap ? " · needs " : "", ap->needs_cap ? ap->needs_cap : "",
                 ap->comment[0] ? ap->comment : ap->id);
        gfx_text_fit(F_SMALL, 42, y + 28, sub, 266, C_MUTED);
    }
    if (nhits > hit_top + 3) {
        char m[32];
        snprintf(m, sizeof m, "↓ %d more", nhits - hit_top - 3);
        gfx_text(F_SMALL, 308 - gfx_text_w(F_SMALL, m), 151, m, C_MUTED);
    }
}

// Wrap s into at most maxlines lines of maxw px, breaking after '/', '-' or ' ' where possible;
// the last line ends with "…" when text is left over. Returns the next baseline.
static int draw_wrapped(const font_t *f, int x, int base, const char *s, int maxw, int lh, int maxlines, uint32_t c)
{
    char line[160];
    for (int ln = 0; *s && ln < maxlines; ln++) {
        int n = 0, brk = 0;
        while (s[n] && n < 150) {
            int m = n + 1;
            while (s[m] && ((unsigned char)s[m] & 0xC0) == 0x80) m++;
            snprintf(line, sizeof line, "%.*s", m, s);
            if (gfx_text_w(f, line) > maxw) break;
            n = m;
            if (s[n - 1] == '/' || s[n - 1] == '-' || s[n - 1] == ' ') brk = n;
        }
        if (!n) break;
        if (ln == maxlines - 1 && s[n]) {   // last line and more to come: cut with "…"
            gfx_text_fit(f, x, base, s, maxw, c);
            return base + lh;
        }
        if (s[n] && brk > n / 2) n = brk;
        snprintf(line, sizeof line, "%.*s", n, s);
        gfx_text(f, x, base, line, c);
        s += n;
        base += lh;
    }
    return base;
}

static void build_menu(void)
{
    menu_n = 0;
    menu_items[menu_n++] = MI_SLOT;
    if (fav_slot(menu_app) >= 0) menu_items[menu_n++] = MI_UNFAV;   // only offered when it applies
    menu_items[menu_n++] = MI_CAT;
    menu_items[menu_n++] = MI_HIDE;
    menu_items[menu_n++] = MI_INFO;
    menu_items[menu_n++] = MI_SORT;
    menu_items[menu_n++] = MI_UNINST;
    if (menu_sel >= menu_n) menu_sel = menu_n - 1;
}

static void draw_menu(void)
{
    gfx_dim(0, HEAD_H, SCR_W, SCR_H - HEAD_H - HINT_H, 100);
    int px = 116, py = 20, pw = 200, ph = 132;
    gfx_rrect(px, py, pw, ph, 8, C_HEAD);
    gfx_rrect_stroke(px, py, pw, ph, 8, 1, g_has_wall ? C_EDGE : C_LINE);
    app_t *a = &g_apps[menu_app];
    draw_app_icon(a, menu_app, px + 6, py + 5, 25);
    draw_name_line(px + 37, py + 15, a->name, pw - 43, C_TEXT, NULL);
    char fn[96];
    if (a->builtin) snprintf(fn, sizeof fn, "Part of APPLaunch");
    else snprintf(fn, sizeof fn, "%s.desktop", a->id);
    gfx_text_fit(F_SMALL, px + 37, py + 28, fn, pw - 43, C_MUTED);
    gfx_rect(px + 6, py + 33, pw - 12, 1, C_LINE);

    if (menu_info) {
        int y = py + 46;
        gfx_text(F_BOLD, px + 8, y, "Exec", C_ACCENT);
        y = draw_wrapped(F_SMALL, px + 8, y + 13, a->exec, pw - 16, 12, 2, C_TEXT) + 2;
        gfx_text(F_BOLD, px + 8, y, "Icon", C_ACCENT);
        y = draw_wrapped(F_SMALL, px + 8, y + 13, a->icon[0] ? a->icon : "–", pw - 16, 12, 2, C_TEXT) + 2;
        char t[96];
        snprintf(t, sizeof t, "Terminal: %s · Launches: %d", a->terminal ? "yes" : "no", a->count);
        if (y <= py + ph - 4) gfx_text_fit(F_SMALL, px + 8, y, t, pw - 16, C_MUTED);
        return;
    }
    int fav = fav_slot(menu_app);
    for (int i = 0; i < menu_n; i++) {
        int rh = menu_n > 6 ? 14 : menu_n > 5 ? 16 : 19;
        int y = py + 36 + i * rh, item = menu_items[i];
        int sel = i == menu_sel;
        if (sel) {
            gfx_rrect(px + 4, y, pw - 8, rh - 1, 5, C_SEL_BG);
            gfx_rrect_stroke(px + 4, y, pw - 8, rh - 1, 5, 1.5f, C_ACCENT);
        }
        uint32_t c = C_TEXT;
        int tb = rh == 19 ? 13 : rh == 16 ? 12 : 11;
        char txt[64], right[24] = "";
        switch (item) {
        case MI_SLOT:
            if (menu_sugg_slot >= 0 && !menu_pick) { snprintf(txt, sizeof txt, "Pin as favourite"); break; }
            if (menu_pick) { snprintf(txt, sizeof txt, "Press 1–0 …"); c = C_ACCENT; }
            else snprintf(txt, sizeof txt, "Put on slot");
            if (fav >= 0 && !menu_pick) snprintf(right, sizeof right, "★%d", (fav + 1) % 10);
            break;
        case MI_UNFAV: snprintf(txt, sizeof txt, "Remove from favourites"); break;
        case MI_CAT:
            snprintf(txt, sizeof txt, "Category");
            snprintf(right, sizeof right, "‹ %s ›", CAT_NAMES[a->cat]);
            break;
        case MI_HIDE: snprintf(txt, sizeof txt, app_hidden(a) ? "Unhide" : "Hide"); break;
        case MI_INFO: snprintf(txt, sizeof txt, "Info"); break;
        case MI_SORT:
            snprintf(txt, sizeof txt, "Sort order");
            snprintf(right, sizeof right, "‹ %s ›", SORT_LABEL[sort_mode()]);
            break;
        case MI_UNINST:
            snprintf(txt, sizeof txt, "Uninstall …");
            if (a->pkg_state < 0) c = C_MUTED;
            break;
        }
        int rw = right[0] ? gfx_text_w(F_TEXT, right) + 6 : 0;
        gfx_text_fit(F_TEXT, px + 10, y + tb, txt, pw - 20 - rw, c);
        if (right[0]) gfx_text(F_TEXT, px + pw - 10 - rw + 6, y + tb, right,
                               item == MI_CAT || item == MI_SORT ? (sel ? C_ACCENT : C_TEXT) : C_ACCENT);
    }
}

#define HELP_PAGES 3
static void draw_help(void)
{
    static const char *const title[HELP_PAGES] = {"In the grid", "In search and app menu", "Device"};
    static const char *const rows[HELP_PAGES][8][2] = {
        {{"F/X/Z/C", "Move selection (or arrows)"}, {"1–0", "Start tile on this page"},
         {"OK", "Start · empty slot: assign"}, {"Space", "Open search"}, {"Q/E · S · P", "Tab · sort · settings"},
         {"TAB", "App menu"}, {"ESC", "Go to ★, slot 1"}, {"⌫", "Select last started app"}},
        {{"type", "Filter results"}, {"fn+F/X", "Choose hit"}, {"fn+L/M", "Jump three hits"},
         {"OK", "Start hit"}, {"TAB", "App menu for the hit"}, {"⌫", "Delete character"},
         {"ESC", "back"}, {"1–0", "Menu: slot after “Put on slot”"}},
        {{"fn+U/I", "Brightness − / +"}, {"fn+A", "Mute / unmute"}, {"fn+S/D", "Volume down / up"},
         {"fn+J", "Screenshot (~/Pictures/Screenshots)"}, {"TAB 3 s", "Lock · TAB, ENTER unlocks"},
         {"ESC 1.5 s", "End the running app"}, {NULL, NULL}, {"fn+H", "This help"}}};
    if (g_has_wall) gfx_rect_a(0, HEAD_H, SCR_W, SCR_H - HEAD_H - HINT_H, C_BG, 200);
    gfx_text(F_BOLD, 8, 33, title[help_page], C_ACCENT);
    for (int i = 0, row = 0; i < 8; i++) {
        const char *k = rows[help_page][i][0], *t = rows[help_page][i][1];
        if (help_page == 2 && i == 6) {   // only under APPLaunch: holding on reaches the old launcher
            if (opt_standalone) continue;
            k = "ESC 3 s";
            t = "Back to the old launcher";
        }
        int y = 38 + row++ * 14;
        int kw = gfx_text_w(F_SMALL, k);
        gfx_rrect(8, y, kw + 8, 13, 3, C_PILL);
        gfx_text(F_SMALL, 12, y + 10, k, C_TEXT);
        gfx_text_fit(F_TEXT, 86, y + 10, t, 228, C_TEXT);
    }
}

// ---------------------------------------------------------------- uninstall
// Offered only for apps that come from their own Debian package: not for the launcher, APPLaunch,
// APPLaunch's own programs or files that no package owns. dpkg -r (no purge, no autoremove).
enum { U_CONFIRM, U_PASSWORD, U_RUNNING };
static int un_stage, un_sel, un_app = -1, un_tries, g_shift;
static long long un_opened;
static pkg_info_t un_pi;
static char un_pw[64], un_err[96];

static void uninstall_check(app_t *a)
{
    if (a->pkg_state) return;
    a->pkg_state = -1;
    if (a->builtin) { snprintf(a->pkg_why, sizeof a->pkg_why, "Part of APPLaunch"); return; }
    char path[512];
    snprintf(path, sizeof path, "%s/applications/%s.desktop", g_root, a->id);
    if (pkg_of_file(path, a->pkg, sizeof a->pkg)) { snprintf(a->pkg_why, sizeof a->pkg_why, "not part of any package"); return; }
    if (!strcmp(a->pkg, "cardputerzero-launcher")) { snprintf(a->pkg_why, sizeof a->pkg_why, "the launcher itself"); return; }
    if (!strcmp(a->pkg, "applaunch")) { snprintf(a->pkg_why, sizeof a->pkg_why, "part of APPLaunch"); return; }
    pkg_info_t pi;
    if (pkg_info(a->pkg, &pi)) { snprintf(a->pkg_why, sizeof a->pkg_why, "Cannot read package %s", a->pkg); return; }
    if (pi.essential) { snprintf(a->pkg_why, sizeof a->pkg_why, "System package %s", a->pkg); return; }
    a->pkg_state = 1;
}

static void draw_uninst(void)
{
    gfx_dim(0, HEAD_H, SCR_W, SCR_H - HEAD_H - HINT_H, 90);
    int px = 20, py = 22, pw = 280, ph = 128;
    gfx_rrect(px, py, pw, ph, 8, C_HEAD);
    gfx_rrect_stroke(px, py, pw, ph, 8, 1.5f, C_BATT_LO);
    app_t *a = &g_apps[un_app];
    draw_app_icon(a, un_app, px + 10, py + 9, 25);
    gfx_text_fit(F_BOLD, px + 44, py + 20, "Uninstall?", pw - 54, C_TEXT);
    gfx_text_fit(F_SMALL, px + 44, py + 33, a->name, pw - 54, C_TEXT);
    char l[160];
    if (un_pi.size_kb >= 1024) snprintf(l, sizeof l, "Package %s %s · %.1f MB", un_pi.name, un_pi.version, un_pi.size_kb / 1024.0);
    else snprintf(l, sizeof l, "Package %s %s · %ld KB", un_pi.name, un_pi.version, un_pi.size_kb);
    gfx_text_fit(F_SMALL, px + 10, py + 52, l, pw - 20, C_MUTED);
    gfx_text_fit(F_SMALL, px + 10, py + 66, "Will be removed from the device.", pw - 20, C_TEXT);
    // the package may bring more than this one app
    char also[160] = "";
    for (int i = 0; i < un_pi.ndesktops; i++) {
        if (!strcmp(un_pi.desktops[i], a->id)) continue;
        int o = app_find(un_pi.desktops[i]);
        size_t n = strlen(also);
        snprintf(also + n, sizeof also - n, "%s%s", n ? ", " : "Also removes: ", o >= 0 ? g_apps[o].name : un_pi.desktops[i]);
    }
    if (also[0]) gfx_text_fit(F_SMALL, px + 10, py + 80, also, pw - 20, C_ACCENT);
    int by = py + ph - 30;
    if (un_stage == U_CONFIRM) {
        const char *lab[2] = {"Cancel", "Uninstall"};
        for (int i = 0; i < 2; i++) {
            int bx = px + 10 + i * 134, bw = 126;
            int sel = un_sel == i;
            gfx_rrect(bx, by, bw, 22, 6, sel ? (i ? C_BATT_LO : C_SEL_BG) : C_PILL);
            if (sel) gfx_rrect_stroke(bx, by, bw, 22, 6, 2, i ? 0xFFFFFF : C_ACCENT);
            gfx_text(F_BOLD, bx + (bw - gfx_text_w(F_BOLD, lab[i])) / 2, by + 15, lab[i], 0xFFFFFF);
        }
    } else if (un_stage == U_PASSWORD) {
        gfx_rrect(px + 10, by, pw - 20, 22, 6, C_TILE);
        gfx_rrect_stroke(px + 10, by, pw - 20, 22, 6, 1, C_ACCENT);
        char dots[64] = "";
        size_t n = strlen(un_pw);
        for (size_t i = 0; i < n && i < 20; i++) strcat(dots, "•");
        if (!n) gfx_text_fit(F_SMALL, px + 18, by + 15, un_err[0] ? un_err : "sudo password (as in AppStore)", pw - 36, un_err[0] ? C_BATT_LO : C_MUTED);
        else gfx_text(F_TEXT, px + 18, by + 16, dots, C_TEXT);
    } else {
        const char *w = "removing …";
        gfx_text(F_BOLD, px + (pw - gfx_text_w(F_BOLD, w)) / 2, by + 15, w, C_ACCENT);
    }
}

// ---------------------------------------------------------------- lock screen
// Like APPLaunch: TAB held locks; dark_time without keys locks (lock "auto"); a key wakes the lock
// screen, TAB then ENTER unlock. Other keys do nothing (and never start an app).
static int g_locked, lock_armed;
static long long lock_vis_until;
static double g_tab_frac = -1;   // TAB hold progress 0..1 while shown, -1 otherwise

static int lock_off_ms(void);
static int sounds_on(void);
static void play_sound(const char *file)   // fire and forget, like APPLaunch's lock sounds
{
    if (!sounds_on()) return;
    char path[300];
    snprintf(path, sizeof path, "%s/share/audio/%s", g_root, file);
    if (access(path, R_OK)) return;
    pid_t pid = fork();
    if (pid == 0) {
        int fd = open("/dev/null", O_RDWR);
        if (fd >= 0) { dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); }
        execl("/usr/bin/pw-play", "pw-play", path, (char *)NULL);
        _exit(127);
    }
}

static void reap_children(void) { while (waitpid(-1, NULL, WNOHANG) > 0) {} }

static void lock_now(void)
{
    LOGS("locked, lock screen lit for %d s", lock_off_ms() / 1000);
    g_locked = 1;
    lock_armed = 0;
    mode = M_GRID;   // menus, search and dialogs close
    pick_slot = -1;
    play_sound("lock.mp3");
    display_on();   // from dimmed: back to the normal brightness for the lock picture
    lock_vis_until = now_ms() + lock_off_ms();
}

static void render_lock(void)
{
    gfx_clear(0x000000);
    lock_blit();
    gfx_rect(0, 0, SCR_W, 20, 0x000000);
    // right: battery + small clock, as in the header
    int rx = SCR_W - 3;
    if (batt_pct >= 0) {
        char b[16];
        snprintf(b, sizeof b, "%s%d", batt_chg ? "⚡" : "", batt_pct);
        int w = gfx_text_w(F_TAB, b);
        rx -= w + 8;
        pill(rx, 3, w + 8, 14, batt_pct <= 15 && !batt_chg ? C_BATT_LO : C_BATT);
        gfx_text(F_TAB, rx + 4, 14, b, 0xFFFFFF);
    }
    const char *hint = lock_armed ? "ENTER unlocks" : "TAB, then ENTER";
    gfx_text(F_BOLD, 6, 15, hint, C_ACCENT);
    // big clock bottom right, on a soft shadow so it reads on any picture
    time_t t = time(NULL);
    struct tm *tm = localtime(&t);
    if (tm->tm_year + 1900 >= 2024) {
        char clk[8];
        strftime(clk, sizeof clk, "%H:%M", tm);
        int w = gfx_text_w(F_BIG, clk), x = SCR_W - w - 12, base = SCR_H - 12;
        gfx_rrect_a(x - 8, base - 40, w + 16, 48, 10, 0x000000, 120);
        gfx_text(F_BIG, x, base, clk, 0xFFFFFF);
    }
}

static void launch(int idx);
static void open_search(int slot);
#include "settings.inc"

// State for test scripts and automation: $XDG_RUNTIME_DIR/cardputerzero-launcher.status, one line
// "key=value …", rewritten when it changes. app= names a running app (keys would go to it).
static void write_status(const char *app)
{
    static const char *const MODE[] = {"grid", "search", "menu", "help", "uninst", "settings"};
    static char last[256];
    char st[256], page[40] = "-";
    if (mode == M_SETTINGS) {
        snprintf(page, sizeof page, "%s", PAGE_TITLE[st_page]);
        for (char *c = page; *c; c++) if (*c == ' ') *c = '_';
    }
    snprintf(st, sizeof st, "app=%s mode=%s page=%s locked=%d screen=%s dialog=%d crit=%d\n", app && *app ? app : "-",
             MODE[mode], page, g_locked, screen_off ? "off" : dimmed ? "dimmed" : "on", st_confirm || ti_purpose, crit_active);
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

static void render_crit(long long now)
{
    gfx_clear(0x140608);
    char t[64];
    snprintf(t, sizeof t, "Battery empty · %d %%", batt_pct);
    gfx_text_center(F_TITLE, SCR_W / 2, 40, t, 0xFF6A5A);
    long long left = (crit_until - now + 999) / 1000;
    if (left < 0) left = 0;
    snprintf(t, sizeof t, "%lld", left);
    gfx_text_center(F_BIG, SCR_W / 2, 104, t, 0xFFFFFF);
    gfx_text_center(F_TEXT, SCR_W / 2, 128, "seconds until power off", C_TEXT);
    gfx_rrect(60, 140, 200, 22, 8, C_HEAD);
    gfx_rrect_stroke(60, 140, 200, 22, 8, 1.5f, C_ACCENT);
    gfx_text_center(F_BOLD, SCR_W / 2, 156, "Any key cancels", C_ACCENT);
}

static void render(long long now)
{
    write_status(NULL);
    if (crit_active) { render_crit(now); fb_present(); return; }
    if (mode == M_SETTINGS && st_preview == I_LOCKPIC) { render_lock(); fb_present(); return; }
    if (g_locked) { render_lock(); fb_present(); return; }
    if (g_has_wall) wall_blit(); else gfx_clear(C_BG);
    draw_header();
    char pg[32] = "";
    if (mode == M_HELP) {
        draw_help();
        char r[32];
        snprintf(r, sizeof r, "%d/%d · %s", help_page + 1, HELP_PAGES, VERSION);
        draw_hints("Z/C", "page", "ESC", "back", NULL, NULL, r);
    } else if (mode == M_SETTINGS) {
        draw_settings();
        settings_hints();
    } else if (mode == M_SEARCH || (mode == M_MENU && menu_from_search)) {
        draw_search(now);
        if (mode == M_SEARCH) {
            if (!nhits) draw_hints("⌫", "delete", "ESC", pick_slot >= 0 ? "cancel" : "back", NULL, NULL, NULL);
            else if (pick_slot >= 0) {
                char k[16];
                snprintf(k, sizeof k, "to %d", (pick_slot + 1) % 10);
                draw_hints("fn+F/X", "select", "OK", k, "ESC", "cancel", NULL);
            } else if (hits[hit_sel] <= -1000) draw_hints("fn+F/X", "select", "OK", "open", "ESC", "back", NULL);
            else draw_hints("fn+F/X", "select", "OK", "Start", "TAB", "Menu", NULL);
        }
    } else if (mode != M_UNINST) {
        draw_grid();
        if (pages() > 1) snprintf(pg, sizeof pg, "%d/%d", tab_page[tab] + 1, pages());
        if (mode == M_GRID) {
            int a = view_at(tab_sel[tab]);
            const char *sk = tab == TAB_FAV ? "Sort." : SORT_LABEL[sort_mode()];   // S works in every tab
            const char *pgr = NULL;   // the page shows as the bar under the tiles
            if (g_napps == 0) draw_hints("fn+H", "Help", NULL, NULL, NULL, NULL, NULL);
            else if (a >= 0 && tab == TAB_FAV && view_sugg[tab_page[tab] * 10 + tab_sel[tab]]) {
                const char *kt[] = {"OK", "Start", "TAB", "pin", "Q/E", "Tab", "S", sk, "P", "Setup"};
                draw_hints4(kt, 5, NULL);
            } else if (a >= 0) {
                const char *kt[] = {"Space", "Search", "TAB", "Menu", "Q/E", "Tab", "S", sk, "P", "Setup"};
                draw_hints4(kt, 5, pgr);
            } else if (a == V_EMPTY) {
                const char *kt[] = {"OK", "assign", "Space", "Search", "Q/E", "Tab", "S", sk, "P", "Setup"};
                draw_hints4(kt, 5, pgr);
            } else if (a == V_MISSING) {
                const char *kt[] = {"OK", "clear", "Space", "Search", "Q/E", "Tab", "S", sk, "P", "Setup"};
                draw_hints4(kt, 5, NULL);
            } else {
                const char *kt[] = {"Space", "Search", "ESC", "★", "Q/E", "Tab", "S", sk, "P", "Setup"};
                draw_hints4(kt, 5, NULL);
            }
        }
    }
    if (mode == M_UNINST) {
        draw_grid();
        draw_uninst();
        if (un_stage == U_CONFIRM) draw_hints("Z/C", "select", "OK", "confirm", "ESC", "cancel", NULL);
        else if (un_stage == U_PASSWORD) draw_hints("OK", "next", "⌫", "delete", "ESC", "cancel", NULL);
        else draw_hints(NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    }
    if (mode == M_MENU) {
        draw_menu();
        if (menu_info) draw_hints("ESC", "back", NULL, NULL, NULL, NULL, NULL);
        else if (menu_pick) draw_hints("1–0", "Pick a slot", "ESC", "cancel", NULL, NULL, NULL);
        else if (menu_items[menu_sel] == MI_UNINST && g_apps[menu_app].pkg_state < 0) {
            gfx_rect(0, SCR_H - HINT_H, SCR_W, HINT_H, C_HEAD);
            char m[96];
            snprintf(m, sizeof m, "Not possible: %s", g_apps[menu_app].pkg_why);
            if (now_ms() < toast_until) draw_hints(NULL, NULL, NULL, NULL, NULL, NULL, NULL);
            else gfx_text_fit(F_SMALL, 6, SCR_H - 4, m, SCR_W - 12, C_MUTED);
        }
        else if (menu_items[menu_sel] == MI_CAT || menu_items[menu_sel] == MI_SORT) draw_hints("Z/C", "change", "F/X", "select", "ESC", "back", NULL);
        else draw_hints("F/X", "select", "OK", "run", "ESC", "back", NULL);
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
    if (getenv("LAUNCHER_DUMP_VIEW")) {   // test aid: tab and the ids shown on this page
        FILE *df = fopen(getenv("LAUNCHER_DUMP_VIEW"), "w");
        if (df) {
            fprintf(df, "%s %s", TAB_LABEL[tab], SORT_KEY[sort_mode()]);
            for (int pos = 0; pos < 10; pos++) { int a = view_at(pos); if (a >= 0) fprintf(df, " %s", g_apps[a].id); }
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

// ---------------------------------------------------------------- launching
static void on_signal(int s) { (void)s; g_quit = 1; }

static int group_alive(pid_t pg) { return kill(-pg, 0) == 0 || errno == EPERM; }

// Thin bar across the top of the app's picture while ESC is held, filling up to the 1.5 s mark.
// The pixels underneath are put back when ESC is released early.
static uint16_t s_under[4][SCR_W];
static int s_bar_drawn;

static void esc_bar(double frac)
{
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

// Runs Exec like APPLaunch (/bin/sh -c, own process group) and blocks until the whole group is gone.
// While the child runs the framebuffer belongs to it; the keyboard is only watched for ESC (no grab).
// ESC held 1.5 s ends the app. A SIGTERM to us (APPLaunch after 3 s ESC, or systemd) ends the app too.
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
    for (;;) {
        int st;
        pid_t r;
        while ((r = waitpid(-1, &st, WNOHANG)) > 0)
            if (r == pid) { status = st; leader_done = 1; }
        if (leader_done && !group_alive(pid)) break;
        struct input_event ev;
        while (kbd_fd >= 0 && read(kbd_fd, &ev, sizeof ev) == (ssize_t)sizeof ev)
            if (ev.type == EV_KEY && ev.code == KEY_ESC) {
                if (ev.value == 1) { esc_since = now_ms(); esc_down = 1; }
                else if (ev.value == 0) { esc_since = 0; esc_down = 0; if (!esc_term) esc_bar_clear(); }
            }
        long long t = now_ms();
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

static void launch(int idx)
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
}

// ---------------------------------------------------------------- input
static const char *key_char(int code)
{
    static const struct { int code; const char *s; } map[] = {
        {KEY_A, "a"}, {KEY_B, "b"}, {KEY_C, "c"}, {KEY_D, "d"}, {KEY_E, "e"}, {KEY_F, "f"}, {KEY_G, "g"},
        {KEY_H, "h"}, {KEY_I, "i"}, {KEY_J, "j"}, {KEY_K, "k"}, {KEY_L, "l"}, {KEY_M, "m"}, {KEY_N, "n"},
        {KEY_O, "o"}, {KEY_P, "p"}, {KEY_Q, "q"}, {KEY_R, "r"}, {KEY_S, "s"}, {KEY_T, "t"}, {KEY_U, "u"},
        {KEY_V, "v"}, {KEY_W, "w"}, {KEY_X, "x"}, {KEY_Y, "y"}, {KEY_Z, "z"}, {KEY_1, "1"}, {KEY_2, "2"},
        {KEY_3, "3"}, {KEY_4, "4"}, {KEY_5, "5"}, {KEY_6, "6"}, {KEY_7, "7"}, {KEY_8, "8"}, {KEY_9, "9"},
        {KEY_0, "0"}, {KEY_SPACE, " "},
        // punctuation arrives as M5's sym-layer placeholder codes (sym layer of the keyboard driver)
        {91, "."}, {71, "-"}, {70, "_"}, {51, "&"}, {72, "+"}, {92, "/"}, {90, ","}, {80, ":"}, {81, "'"},
        {KEY_MINUS, "-"}, {KEY_DOT, "."}, {KEY_SLASH, "/"},
    };
    for (size_t i = 0; i < sizeof map / sizeof *map; i++) if (map[i].code == code) return map[i].s;
    return NULL;
}

static int digit_pos(int code)   // KEY_1..KEY_0 → 0..9
{
    return code >= KEY_1 && code <= KEY_0 ? code - KEY_1 : -1;
}

static void open_menu(int app, int from_search)
{
    if (app < 0) return;
    menu_app = app; menu_sel = 0; menu_pick = menu_info = 0; menu_from_search = from_search; menu_sugg_slot = -1;
    app_t *a = &g_apps[app];   // quick checks now; dpkg-query (slow on the Pi Zero) only on demand
    if (!a->pkg_state && a->builtin) { a->pkg_state = -1; snprintf(a->pkg_why, sizeof a->pkg_why, a->builtin == 2 ? "Part of this launcher" : "Part of APPLaunch"); }
    build_menu();
    mode = M_MENU;
}

static void close_menu(void)
{
    mode = menu_from_search ? M_SEARCH : M_GRID;
    menu_pick = menu_info = 0;
    build_view();
}

static void add_setting_hits(void)
{
    char q[64], l[96];
    fold(query, q, sizeof q, 0);
    if (!q[0] || pick_slot >= 0) return;
    for (int k = 0; k < NST_SEARCH && nhits < 512; k++) {
        fold(ST_SEARCH[k].label, l, sizeof l, 0);
        if (strstr(l, q)) hits[nhits++] = -1000 - k;
    }
}

static void run_search(void)
{
    nhits = search(query, hits, 512);
    add_setting_hits();
    hit_sel = 0; hit_top = 0;
}

static void search_keep(int app)   // re-run the search, staying on the same app if it is still there
{
    nhits = search(query, hits, 512);
    add_setting_hits();
    hit_sel = 0;
    for (int i = 0; i < nhits; i++) if (hits[i] == app) hit_sel = i;
    if (hit_top > hit_sel) hit_top = hit_sel;
    if (hit_sel >= hit_top + 3) hit_top = hit_sel - 2;
    if (hit_top > 0 && hit_top + 3 > nhits) hit_top = nhits > 3 ? nhits - 3 : 0;
}

static void open_search(int slot)
{
    mode = M_SEARCH;
    pick_slot = slot;
    query[0] = 0;
    run_search();
}

static void grid_move(int dx, int dy)
{
    int *sel = &tab_sel[tab], *page = &tab_page[tab];
    int col = *sel % 5, row = *sel / 5;
    if (dy) { row += dy; if (row < 0 || row > 1) return; }
    if (dx) {
        col += dx;
        if (col > 4) { if (*page + 1 >= pages()) return; (*page)++; col = 0; }
        else if (col < 0) { if (*page == 0) return; (*page)--; col = 4; }
    }
    int pos = row * 5 + col;
    if (view_at(pos) == V_BEYOND) {   // past the last app: clamp to the last tile of this page
        int last = on_page_count() - 1;
        if (last < 0 || dy) return;
        pos = last;
    }
    *sel = pos;
}

static void select_app(int a)
{
    int target[3] = {tab, fav_slot(a) >= 0 ? TAB_FAV : -1, TAB_ALL};
    int keep = tab;
    for (int k = 0; k < 3; k++) {
        if (target[k] < 0 || !tab_shown(target[k])) continue;
        tab = target[k];
        build_view();
        for (int i = 0; i < nview; i++)
            if (view[i] == a) { tab_page[tab] = i / 10; tab_sel[tab] = i % 10; return; }
    }
    tab = keep;   // not visible anywhere: stay where we are
    build_view();
}

// Put app on favourite slot p. If it already had a slot, the two swap; otherwise the displaced
// app moves to the first free slot, or leaves the favourites when none is free. The toast says which.
static void assign_slot(int app, int p)
{
    app_t *a = &g_apps[app];
    int old = fav_slot(app);
    char m[160], displaced[64];
    snprintf(displaced, sizeof displaced, "%s", g_cfg.fav[p]);
    int di = app_find(displaced);
    const char *dname = di >= 0 ? g_apps[di].name : displaced;
    if (old == p) { snprintf(m, sizeof m, "%s is already on %d", a->name, (p + 1) % 10); show_toast(m); return; }
    snprintf(g_cfg.fav[p], 64, "%s", a->id);
    if (old >= 0) {
        snprintf(g_cfg.fav[old], 64, "%s", displaced);
        if (displaced[0]) snprintf(m, sizeof m, "%s to %d · %s to %d", a->name, (p + 1) % 10, dname, (old + 1) % 10);
        else snprintf(m, sizeof m, "%s on %d", a->name, (p + 1) % 10);
    } else if (displaced[0]) {
        int free_slot = -1;
        for (int i = 0; i < FAV_SLOTS && free_slot < 0; i++) if (!g_cfg.fav[i][0]) free_slot = i;
        if (free_slot >= 0) {
            snprintf(g_cfg.fav[free_slot], 64, "%s", displaced);
            snprintf(m, sizeof m, "%s on %d · %s moves to %d", a->name, (p + 1) % 10, dname, (free_slot + 1) % 10);
        } else snprintf(m, sizeof m, "%s on %d · %s no longer favourite", a->name, (p + 1) % 10, dname);
    } else snprintf(m, sizeof m, "%s on %d", a->name, (p + 1) % 10);
    cfg_save();
    show_toast(m);
}

static void slot_missing(int slot)   // OK on a slot whose app is gone: second OK clears it
{
    long long t = now_ms();
    if (clear_armed == slot && t < clear_until) {
        g_cfg.fav[slot][0] = 0;
        cfg_save();
        clear_armed = -1;
        build_view();
        show_toast("Slot cleared");
        return;
    }
    char m[120];
    snprintf(m, sizeof m, "“%s” not installed · OK clears slot", g_cfg.fav[slot]);
    show_toast(m);
    clear_armed = slot;
    clear_until = t + 4000;
}

static void switch_tab(int dir)
{
    for (int k = 0; k < TAB_N; k++) {
        tab = (tab + dir + TAB_N) % TAB_N;
        if (tab_shown(tab)) break;
    }
    build_view();
}

static void key_grid(int code)
{
    int p = digit_pos(code);
    if (p >= 0) {
        int a = view_at(p);
        if (a >= 0) { tab_sel[tab] = p; launch(a); }
        else if (a == V_EMPTY) {
            tab_sel[tab] = p;
            char m[64];
            snprintf(m, sizeof m, "Slot %d is empty · OK assigns it", (p + 1) % 10);
            show_toast(m);
        } else if (a == V_MISSING) { tab_sel[tab] = p; slot_missing(tab_page[tab] * 10 + p); }
        else {
            int n = on_page_count();
            char m[64];
            if (n <= 0) snprintf(m, sizeof m, "No apps here");
            else if (n == 1) snprintf(m, sizeof m, "Only slot 1 is used");
            else snprintf(m, sizeof m, "Only 1–%d are used", n % 10 == 0 ? 0 : n);
            show_toast(m);
        }
        return;
    }
    switch (code) {
    case KEY_F: case KEY_UP: grid_move(0, -1); break;
    case KEY_X: case KEY_DOWN: grid_move(0, 1); break;
    case KEY_Z: case KEY_LEFT: grid_move(-1, 0); break;
    case KEY_C: case KEY_RIGHT: grid_move(1, 0); break;
    case KEY_PAGEDOWN: if (tab_page[tab] + 1 < pages()) { tab_page[tab]++; build_view(); } break;
    case KEY_PAGEUP: if (tab_page[tab] > 0) { tab_page[tab]--; build_view(); } break;
    case KEY_ENTER: case KEY_KPENTER: case KEY_OK: {
        int a = view_at(tab_sel[tab]);
        if (a >= 0) launch(a);
        else if (a == V_EMPTY) open_search(tab_page[tab] * 10 + tab_sel[tab]);
        else if (a == V_MISSING) slot_missing(tab_page[tab] * 10 + tab_sel[tab]);
        break;
    }
    case KEY_SPACE: open_search(-1); break;
    case KEY_P: open_settings(P_MAIN); break;
    case KEY_S: {   // sort order of Alle and the categories; ★ keeps its slots, so S there opens Alle
        snprintf(g_cfg.sort, sizeof g_cfg.sort, "%s", SORT_KEY[(sort_mode() + 1) % 3]);
        cfg_save();
        if (tab == TAB_FAV) tab = TAB_ALL;
        build_view();
        tab_page[tab] = 0;   // show the new order from its start
        tab_sel[tab] = 0;
        int used = 0;
        for (int i = 0; i < g_napps; i++) if (g_apps[i].count) used++;
        static const char *const what[3] = {"A–Z", "most used", "recently used"};
        static const char *const rest[3] = {"", " · else A–Z", " · else newest first"};
        snprintf(big_note, sizeof big_note, "%s", what[sort_mode()]);
        big_note_until = now_ms() + 1300;
        char m[96];
        snprintf(m, sizeof m, "Sort: %s%s", SORT_LABEL[sort_mode()], sort_mode() && used < 5 ? rest[sort_mode()] : "");
        show_toast(m);
        break;
    }
    case KEY_Q: switch_tab(-1); break;
    case KEY_E: switch_tab(1); break;
    case KEY_TAB: {
        int sl = tab_page[tab] * 10 + tab_sel[tab];
        open_menu(selected_app(), 0);
        if (mode == M_MENU && tab == TAB_FAV && sl < nview && view_sugg[sl]) menu_sugg_slot = sl;
        break;
    }
    case KEY_ESC:   // to ★; in ★ to slot 1
        if (tab == TAB_FAV) { tab_page[tab] = 0; tab_sel[tab] = 0; }
        else { tab = TAB_FAV; build_view(); }
        break;
    case KEY_BACKSPACE: {
        int a = app_find(g_cfg.last);
        char m[120];
        if (!g_cfg.last[0]) show_toast("No app started yet");
        else if (a < 0) { snprintf(m, sizeof m, "Last started “%s” is gone", g_cfg.last); show_toast(m); }
        else if (app_hidden(&g_apps[a]) && fav_slot(a) < 0) {
            snprintf(m, sizeof m, "Last: %s is hidden · use search", g_apps[a].name);
            show_toast(m);
        } else select_app(a);
        break;
    }
    }
}

static void key_search(int code, int repeat)
{
    switch (code) {
    case KEY_ESC: mode = M_GRID; pick_slot = -1; return;
    case KEY_UP: if (hit_sel > 0) hit_sel--; break;
    case KEY_DOWN: if (hit_sel + 1 < nhits) hit_sel++; break;
    case KEY_PAGEUP: hit_sel = hit_sel >= 3 ? hit_sel - 3 : 0; break;
    case KEY_PAGEDOWN: hit_sel = hit_sel + 3 < nhits ? hit_sel + 3 : nhits > 0 ? nhits - 1 : 0; break;
    case KEY_ENTER: case KEY_KPENTER: case KEY_OK:
        if (!nhits) return;
        if (hits[hit_sel] <= -1000) { int k = -1000 - hits[hit_sel]; open_setting_hit(k); return; }
        if (pick_slot >= 0) {   // filling an empty favourite slot
            int a = hits[hit_sel];
            assign_slot(a, pick_slot);
            mode = M_GRID;
            tab = TAB_FAV;
            build_view();
            tab_page[tab] = pick_slot / 10;
            tab_sel[tab] = pick_slot % 10;
            pick_slot = -1;
        } else {   // afterwards the grid shows the app that was started
            int a = hits[hit_sel];
            if (query[0]) pick_remember(query, g_apps[a].id);
            mode = M_GRID;
            select_app(a);
            launch(a);
        }
        return;
    case KEY_TAB: if (nhits && hits[hit_sel] >= 0) open_menu(hits[hit_sel], 1); return;
    case KEY_BACKSPACE: {
        size_t n = strlen(query);
        if (n) { query[n - 1] = 0; run_search(); }
        else if (!repeat) { mode = M_GRID; pick_slot = -1; }   // leave only on a fresh press
        return;
    }
    default: {
        const char *c = key_char(code);
        if (c && strlen(query) + 1 < sizeof query) {
            if (c[0] == ' ' && !query[0]) return;
            strcat(query, c);
            run_search();
        }
    }
    }
    if (hit_sel < hit_top) hit_top = hit_sel;
    if (hit_sel >= hit_top + 3) hit_top = hit_sel - 2;
}

static void key_menu(int code)
{
    app_t *a = &g_apps[menu_app];
    if (menu_info) { if (code == KEY_ESC || code == KEY_ENTER || code == KEY_TAB || code == KEY_OK) menu_info = 0; return; }
    if (menu_pick) {   // digits only count here, after "Put on slot"
        int p = digit_pos(code);
        if (p >= 0) { assign_slot(menu_app, p); close_menu(); }
        else if (code == KEY_ESC) menu_pick = 0;
        return;
    }
    int item = menu_items[menu_sel];
    switch (code) {
    case KEY_ESC: case KEY_TAB: close_menu(); break;
    case KEY_F: case KEY_UP: menu_sel = (menu_sel + menu_n - 1) % menu_n; break;
    case KEY_X: case KEY_DOWN: menu_sel = (menu_sel + 1) % menu_n; break;
    case KEY_Z: case KEY_LEFT: case KEY_C: case KEY_RIGHT: {
        int d = code == KEY_C || code == KEY_RIGHT ? 1 : -1;
        if (item == MI_CAT) cfg_set_cat(a, a->cat + d);
        if (item == MI_SORT) { snprintf(g_cfg.sort, sizeof g_cfg.sort, "%s", SORT_KEY[(sort_mode() + 3 + d) % 3]); cfg_save(); }
        break;
    }
    case KEY_ENTER: case KEY_KPENTER: case KEY_OK:
        switch (item) {
        case MI_SLOT:
            if (menu_sugg_slot >= 0) { assign_slot(menu_app, menu_sugg_slot); close_menu(); }
            else menu_pick = 1;
            break;
        case MI_UNFAV: {
            int s = fav_slot(menu_app);
            if (s >= 0) { g_cfg.fav[s][0] = 0; cfg_save(); show_toast("Removed from favourites"); }
            close_menu();
            break;
        }
        case MI_CAT: cfg_set_cat(a, a->cat + 1); break;
        case MI_SORT: snprintf(g_cfg.sort, sizeof g_cfg.sort, "%s", SORT_KEY[(sort_mode() + 1) % 3]); cfg_save(); break;
        case MI_HIDE: {
            app_toggle_hidden(a);
            show_toast(app_hidden(a) ? "Hidden · search still finds it" : "Visible again");
            int app = menu_app;
            close_menu();
            if (mode == M_SEARCH) search_keep(app);
            break;
        }
        case MI_INFO: menu_info = 1; break;
        case MI_UNINST:
            if (!a->pkg_state) {   // looking up the package takes a moment on the device
                show_toast("Checking package …");
                render(now_ms());
                toast_until = 0;
                uninstall_check(a);
            }
            if (a->pkg_state < 0) {
                char m[140];
                snprintf(m, sizeof m, "Cannot uninstall: %s", a->pkg_why);
                show_toast(m);
            } else if (!pkg_info(a->pkg, &un_pi)) {
                un_app = menu_app; un_stage = U_CONFIRM; un_sel = 0; un_tries = 0;   // default: cancel
                un_pw[0] = un_err[0] = 0;
                un_opened = now_ms();
                mode = M_UNINST;
            } else show_toast("Cannot read package information");
            break;
        }
        break;
    }
}

static void uninst_close(void)
{
    explicit_bzero(un_pw, sizeof un_pw);
    mode = M_MENU;
}

static void uninst_run(const char *pw)
{
    un_stage = U_RUNNING;
    render(now_ms());
    char msg[96];
    int rc = pkg_remove(un_pi.name, pw, msg, sizeof msg);
    explicit_bzero(un_pw, sizeof un_pw);
    if (rc == 1 || rc == 2) {   // sudo wants the password (again)
        if (rc == 2 && ++un_tries >= 3) { show_toast("Wrong password 3 times · cancelled"); mode = M_MENU; return; }
        un_stage = U_PASSWORD;
        if (rc == 2) snprintf(un_err, sizeof un_err, "Wrong password, try again"); else un_err[0] = 0;
        return;
    }
    char name[64], m[160];
    snprintf(name, sizeof name, "%s", g_apps[un_app].name);
    if (rc == 0) {
        app_forget(g_apps[un_app].id);
        for (int i = 0; i < un_pi.ndesktops; i++) if (app_find(un_pi.desktops[i]) >= 0) app_forget(un_pi.desktops[i]);
        snprintf(m, sizeof m, "%s uninstalled", name);
        menu_app = -1;
        mode = menu_from_search ? M_SEARCH : M_GRID;
        build_view();
        if (mode == M_SEARCH) run_search();
    } else {
        snprintf(m, sizeof m, "Not uninstalled: %s", msg);
        mode = M_MENU;
    }
    show_toast(m);
}

static void key_uninst(int code, int repeat)
{
    if (un_stage == U_RUNNING) return;
    if (code == KEY_ESC) { uninst_close(); return; }
    if (un_stage == U_CONFIRM) {
        switch (code) {
        case KEY_Z: case KEY_LEFT: case KEY_F: case KEY_UP: un_sel = 0; break;
        case KEY_C: case KEY_RIGHT: case KEY_X: case KEY_DOWN: un_sel = 1; break;
        case KEY_ENTER: case KEY_KPENTER: case KEY_OK:
            // a fresh press, not the key that opened the dialog still being held
            if (repeat || now_ms() - un_opened < 400) return;
            if (un_sel == 1) uninst_run(NULL); else uninst_close();
            break;
        }
        return;
    }
    // password entry
    if (code == KEY_ENTER || code == KEY_KPENTER || code == KEY_OK) { if (!repeat && un_pw[0]) uninst_run(un_pw); return; }
    if (code == KEY_BACKSPACE) { size_t n = strlen(un_pw); if (n) un_pw[n - 1] = 0; return; }
    const char *c = key_char(code);
    if (c && strlen(un_pw) + 1 < sizeof un_pw) {
        char ch = c[0];
        if (g_shift && ch >= 'a' && ch <= 'z') ch = (char)(ch - 32);
        size_t n = strlen(un_pw);
        un_pw[n] = ch; un_pw[n + 1] = 0;
        un_err[0] = 0;
    }
}

static void device_key(int code)   // brightness, volume, screenshot: in the launcher's foreground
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
        snprintf(m, sizeof m, "Brightness %d %%", b);
        show_toast(m);
        return;
    }
    case KEY_VOLUMEUP: case KEY_VOLUMEDOWN:
        v = vol_change(code == KEY_VOLUMEUP ? 10 : -10, &muted);
        if (v < 0) show_toast("Volume not available (wpctl)");
        else { snprintf(m, sizeof m, "Volume %d %%", v); show_toast(m); }
        return;
    case KEY_MUTE:
        v = vol_toggle_mute(&muted);
        if (v < 0) show_toast("Audio not available (wpctl)");
        else { if (muted) snprintf(m, sizeof m, "Muted"); else snprintf(m, sizeof m, "Unmuted · %d %%", v); show_toast(m); }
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

static int is_device_key(int code)
{
    return code == KEY_BRIGHTNESSUP || code == KEY_BRIGHTNESSDOWN || code == KEY_VOLUMEUP || code == KEY_VOLUMEDOWN ||
           code == KEY_MUTE || code == KEY_SYSRQ || code == KEY_PRINT;
}

static void handle_key(int code, int repeat)
{
    if (is_device_key(code)) { device_key(code); return; }
    if (code == KEY_HELP && mode == M_UNINST) return;
    if (code == KEY_HELP) {
        if (mode == M_HELP) { mode = help_return; return; }
        help_return = mode;
        help_page = mode == M_SEARCH || mode == M_MENU ? 1 : 0;
        mode = M_HELP;
        return;
    }
    switch (mode) {
    case M_GRID: key_grid(code); break;
    case M_SEARCH: key_search(code, repeat); break;
    case M_MENU: key_menu(code); break;
    case M_UNINST: key_uninst(code, repeat); break;
    case M_SETTINGS: key_settings(code, repeat); break;
    case M_HELP:
        if (code == KEY_C || code == KEY_RIGHT || code == KEY_X || code == KEY_DOWN) { if (help_page + 1 < HELP_PAGES) help_page++; }
        else if (code == KEY_Z || code == KEY_LEFT || code == KEY_F || code == KEY_UP) { if (help_page > 0) help_page--; }
        else if (code == KEY_ESC || code == KEY_ENTER || code == KEY_OK) mode = help_return;
        break;
    }
}

static int repeatable(int code)
{
    switch (code) {
    case KEY_BACKSPACE: return mode == M_SEARCH || mode == M_UNINST;   // in the grid it jumps; holding it must not repeat
    case KEY_UP: case KEY_DOWN: case KEY_LEFT: case KEY_RIGHT:
    case KEY_BRIGHTNESSUP: case KEY_BRIGHTNESSDOWN: case KEY_VOLUMEUP: case KEY_VOLUMEDOWN: return 1;
    case KEY_F: case KEY_X: case KEY_Z: case KEY_C: return mode != M_SEARCH;
    case KEY_PAGEUP: case KEY_PAGEDOWN: return 1;
    default: return mode == M_SEARCH && key_char(code) != NULL;
    }
}

// --layout-check: for every tile of every tab and page, measure where icon and name ink actually
// sit and report anything more than half a pixel off the tile's centre line.
static int layout_check(void)
{
    int issues = 0, tiles = 0;
    for (int t = 0; t < TAB_N; t++) {
        if (!tab_shown(t)) continue;
        tab = t;
        build_view();
        for (int pg = 0; pg < pages(); pg++) {
            tab_page[t] = pg;
            for (int pos = 0; pos < 10; pos++) {
                int a = view_at(pos);
                if (a < 0) continue;
                app_t *ap = &g_apps[a];
                int x0 = 4 + (pos % 5) * 63;
                double cx = x0 + TILE_W / 2.0;
                tiles++;
                app_icons(ap);
                if (ap->ic_state == 1) {
                    int l, r;
                    icon_ink(&ap->ic32, &l, &r);
                    double c = x0 + (TILE_W - TILE_ICON) / 2 + (l + r) / 2.0;
                    if (c - cx > 0.5 || cx - c > 0.5) { printf("%-9s %-18s Icon   %+.1f px\n", TAB_LABEL[t], ap->name, c - cx); issues++; }
                }
                name_fit_t nf = fit_name(ap->name);
                const char *ln[2] = {nf.l1, nf.l2};
                for (int k = 0; k < nf.lines; k++) {
                    int l, r;
                    gfx_text_ink(nf.f, ln[k], &l, &r);
                    if (r - l > TILE_TEXT_W) { printf("%-9s %-18s line %d too wide (%d px)\n", TAB_LABEL[t], ap->name, k + 1, r - l); issues++; continue; }
                    int x = (int)cx - (l + r + 1) / 2;
                    double c = x + (l + r) / 2.0;
                    if (c - cx > 0.5 || cx - c > 0.5) { printf("%-9s %-18s line %d %+.1f px\n", TAB_LABEL[t], ap->name, k + 1, c - cx); issues++; }
                    if (x + l < x0 + 3 || x + r > x0 + TILE_W - 3) { printf("%-9s %-18s line %d under 3 px margin\n", TAB_LABEL[t], ap->name, k + 1); issues++; }
                }
                printf("  %-9s S%d %d %-18s %s%s%s%s\n", TAB_LABEL[t], pg + 1, (pos + 1) % 10, ap->name,
                       nf.f == F_COND10 ? "[condensed] " : "", nf.l1, nf.lines == 2 ? " / " : "", nf.lines == 2 ? nf.l2 : "");
            }
        }
    }
    printf("%d tiles checked, %d deviations\n", tiles, issues);
    return issues ? 1 : 0;
}

// --hint-check: render every screen state and check that the keys that work there are in the hint
// bar and that the bar does not run out of room.
static int hint_need(const char *screen, const char *const *keys)
{
    int bad = 0;
    for (int i = 0; keys[i]; i++) {
        char k[24];
        snprintf(k, sizeof k, "%s|", keys[i]);
        if (!strstr(g_hint_keys, k)) { printf("MISSING %-27s key %s (bar: %s)\n", screen, keys[i], g_hint_keys); bad++; }
    }
    if (g_hint_over) { printf("TOO WIDE %-26s (bar: %s)\n", screen, g_hint_keys); bad++; }
    if (!bad) printf("ok     %-28s %s\n", screen, g_hint_keys);
    return bad;
}

static int hint_check(void)
{
    int bad = 0;
    char name[64];
    toast_until = 0;
    static const char *const grid_app[] = {"Space", "TAB", "Q/E", "S", "P", NULL};
    static const char *const grid_sugg[] = {"OK", "TAB", "Q/E", "S", "P", NULL};
    static const char *const grid_empty[] = {"OK", "Space", "Q/E", "S", "P", NULL};
    for (int so = 0; so < 3; so++)
    for (int t = 0; t < TAB_N; t++) {
        snprintf(g_cfg.sort, sizeof g_cfg.sort, "%s", SORT_KEY[so]);
        if (!tab_shown(t)) continue;
        tab = t;
        build_view();
        for (int pg = 0; pg < pages(); pg++)
            for (int pos = 0; pos < 10; pos++) {
                tab_page[t] = pg; tab_sel[t] = pos;
                int a = view_at(pos);
                if (a == V_BEYOND) continue;
                mode = M_GRID;
                render(now_ms());
                snprintf(name, sizeof name, "grid %s %s p%d slot %d", TAB_LABEL[t], SORT_KEY[so], pg + 1, (pos + 1) % 10);
                int sugg = t == TAB_FAV && view_sugg[pg * 10 + pos];
                bad += hint_need(name, a >= 0 ? (sugg ? grid_sugg : grid_app) : grid_empty);
            }
    }
    static const char *const search_k[] = {"fn+F/X", "OK", "TAB", NULL};
    mode = M_SEARCH; pick_slot = -1; snprintf(query, sizeof query, "lo"); run_search(); render(now_ms());
    bad += hint_need("search with hits", search_k);
    static const char *const search_none[] = {"⌫", "ESC", NULL};
    snprintf(query, sizeof query, "zzzzz"); run_search(); render(now_ms());
    bad += hint_need("search without hits", search_none);
    static const char *const menu_k[] = {"F/X", "OK", "ESC", NULL};
    tab = TAB_ALL; build_view(); mode = M_GRID; open_menu(view[0], 0); render(now_ms());
    bad += hint_need("App menu", menu_k);
    static const char *const help_k[] = {"Z/C", "ESC", NULL};
    mode = M_HELP; for (help_page = 0; help_page < HELP_PAGES; help_page++) {
        render(now_ms());
        snprintf(name, sizeof name, "help page %d", help_page + 1);
        bad += hint_need(name, help_k);
    }
    static const char *const st_val[] = {"F/X", "Z/C", "ESC", NULL};
    static const char *const st_pg[] = {"F/X", "OK", "ESC", NULL};
    for (int pg = 0; pg < P_N; pg++) {
        open_settings(P_MAIN);
        if (pg != P_MAIN) st_go(pg);
        for (st_sel = 0; st_sel < st_n; st_sel++) {
            srow_t *r = &st_rows[st_sel];
            if (r->type == SR_HEAD || r->type == SR_INFO || r->type == SR_TEXT) continue;
            render(now_ms());
            snprintf(name, sizeof name, "settings %s: %s", PAGE_TITLE[pg], r->label);
            bad += hint_need(name, r->type == SR_VALUE ? st_val : st_pg);
        }
    }
    printf("%d problems\n", bad);
    return bad ? 1 : 0;
}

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
    lock_load(g_cfg.lockpic);
    build_view();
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
    long long tab_down = 0, kbd_retry = 0;
    last_input = now_ms();
    while (!g_quit) {
        long long now = now_ms();
        // read every turn: Settings → Display & lock changes it while the launcher runs
        const char *lk = g_cfg.lock[0] ? g_cfg.lock : "auto";
        int lock_auto = !strcmp(lk, "auto"), lock_off = !strcmp(lk, "off");
        reap_children();
        time_t t = time(NULL);
        int min = localtime(&t)->tm_min;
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
        static int toast_shown;
        if (toast_shown && now >= toast_until) { toast_shown = 0; dirty = 1; }
        if (now < toast_until && !toast_shown) { toast_shown = 1; dirty = 1; }
        static long long blink;
        if (mode == M_SEARCH && now / 530 != blink) { blink = now / 530; dirty = 1; }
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

        int timeout = 1000 - (int)(now % 1000);
        if (mode == M_SEARCH) timeout = 530 - (int)(now % 530);
        if (now < toast_until && toast_until - now < timeout) timeout = (int)(toast_until - now) + 5;
        if (tab_down && !tab_held) timeout = 50;
        if (opt_standalone && now - started < 30000 && timeout > 500) timeout = 500;
        if (!screen_off && !dimmed && !g_locked && dark_ms > 0) {
            long long left = dark_ms - (now - last_input);
            if (left < timeout) timeout = left > 0 ? (int)left : 0;
        }
        if (dimmed) {
            long long left = dim_ms - (now - dim_since);
            if (left < timeout) timeout = left > 0 ? (int)left : 0;
        }
        if (g_locked && !screen_off) {
            long long left = lock_vis_until - now;
            if (left < timeout) timeout = left > 0 ? (int)left : 0;
        }
        struct pollfd pfds[2] = {{kbd_fd, POLLIN, 0}, {-1, 0, 0}};
        static double cs = -1;
        if (cs < 0) { const char *e = getenv("LAUNCHER_CLOCK_SCALE"); cs = e && atof(e) > 0 ? atof(e) : 1; }
        pfds[1].fd = bt_fd(&pfds[1].events);   // Bluetooth (D-Bus), once a Bluetooth page was opened
        int r = poll(pfds, 2, (int)(timeout / cs));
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
            if (g_locked) {   // only TAB, then ENTER; ESC darkens; anything else steps back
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
            if (ev.code == KEY_TAB && (mode == M_GRID || mode == M_SEARCH)) {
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
    display_on();
    kbd_close();
    fb_close();
    return 0;
}
