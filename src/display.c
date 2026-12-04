// Battery, the idle display (dim, off, on), the lock screen and the empty-battery countdown screen.
#define _GNU_SOURCE
#include "ui.h"
#include <dirent.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

int batt_pct = -1, batt_chg, batt_dis;   // batt_dis: status "Discharging" (on battery)
static int batt_warned;
long batt_ua, batt_uv;   // current (µA, negative while discharging, 0 = unknown) and voltage (µV)
char batt_status[24];
long long batt_next;

void read_line(const char *path, char *out, size_t cap)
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
void read_battery(void)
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
            read_line(p, buf, sizeof buf);
            if (strncmp(buf, "Battery", 7)) continue;
            snprintf(p, sizeof p, "%s/%s/capacity", dir, e->d_name);
            read_line(p, buf, sizeof buf);
            batt_pct = buf[0] ? atoi(buf) : -1;
            snprintf(p, sizeof p, "%s/%s/status", dir, e->d_name);
            read_line(p, batt_status, sizeof batt_status);
            batt_chg = !strncmp(batt_status, "Charging", 8) || !strncmp(batt_status, "Full", 4);
            batt_dis = !strncmp(batt_status, "Discharging", 11);   // on USB and full it says "Not charging"
            snprintf(p, sizeof p, "%s/%s/current_now", dir, e->d_name);
            read_line(p, buf, sizeof buf);
            batt_ua = atol(buf);
            snprintf(p, sizeof p, "%s/%s/voltage_now", dir, e->d_name);
            read_line(p, buf, sizeof buf);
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
int crit_active, crit_cancel_pct = -1;
long long crit_until;
int batt_off_pct(void) { return g_cfg.batt_off < 0 ? 3 : g_cfg.batt_off; }   // 3 % as APPLaunch
int batt_critical(void)   // 1 when the countdown should run
{
    int thr = batt_off_pct();
    if (!batt_dis || batt_pct < 0 || thr <= 0 || batt_pct > thr) { crit_cancel_pct = -1; return 0; }
    return crit_cancel_pct < 0 || batt_pct < crit_cancel_pct;
}

// Display off after dark_time without keys, or TAB held; any key wakes it (and is not acted on).
// Idle: after dark_time the display dims, after dim_time more it locks (lock "auto") or goes off,
// and a visible lock screen goes off after 15 s. "Off" also paints the framebuffer black, so the
// screen is dark even if the panel keeps some light at backlight 0.
int screen_off, dimmed, user_bl = -1;
long long last_input, dark_ms, dim_ms, dim_since;

int user_brightness(void)
{
    if (user_bl > 0) return user_bl;
    int b = g_cfg.brightness > 0 ? g_cfg.brightness : g_al_brightness > 0 ? g_al_brightness : bl_read();
    return b > 0 ? b : 70;
}

void display_dim(void)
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

void display_off(void)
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

void display_on(void)   // full brightness again, from dimmed or off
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

// Like APPLaunch: TAB held locks; dark_time without keys locks (lock "auto"); a key wakes the lock
// screen, TAB then ENTER unlock. Other keys do nothing (and never start an app).
int g_locked, lock_armed;
long long lock_vis_until;

int lock_off_ms(void) { return (g_cfg.off_time > 0 ? g_cfg.off_time : 15) * 1000; }
int sounds_on(void) { return g_cfg.sounds != 0; }
void play_sound(const char *file)   // fire and forget, like APPLaunch's lock sounds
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

void reap_children(void) { while (waitpid(-1, NULL, WNOHANG) > 0) {} }

void lock_now(void)
{
    LOGS("locked, lock screen lit for %d s", lock_off_ms() / 1000);
    g_locked = 1;
    lock_armed = 0;
    screen_reset();   // menus, search and dialogs close
    pick_slot = -1;
    play_sound("lock.mp3");
    display_on();   // from dimmed: back to the normal brightness for the lock picture
    lock_vis_until = now_ms() + lock_off_ms();
}

void render_lock(void)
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

void render_crit(long long now)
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
