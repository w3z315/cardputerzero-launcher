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
}
