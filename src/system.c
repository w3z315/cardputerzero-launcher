// Settings → System: updates of the preinstalled apps, date and time, the 5 V outputs, restart and
// power off. What needs root goes through sudo with the password typed into a dialog (never stored);
// the rest uses what polkit and the gpio group already allow the logged-in user.
#define _GNU_SOURCE
#include "settings.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

// Test hooks: LAUNCHER_FAKEBIN replaces /usr/bin for systemctl, timedatectl and curl;
// LAUNCHER_SYSROOT is put in front of /sys, /var and /usr/libexec paths.
static const char *sys_bin(const char *name, char *buf, size_t cap)
{
    const char *d = getenv("LAUNCHER_FAKEBIN");
    snprintf(buf, cap, "%s/%s", d && *d ? d : "/usr/bin", name);
    return buf;
}
const char *sys_path(const char *p, char *buf, size_t cap)
{
    const char *r = getenv("LAUNCHER_SYSROOT");
    snprintf(buf, cap, "%s%s", r && *r ? r : "", p);
    return buf;
}
int sys_run(const char *bin, const char *const args[], char *out, size_t cap, int timeout_ms)
{
    char path[300], *argv[16];
    int n = 0;
    argv[n++] = (char *)sys_bin(bin, path, sizeof path);
    for (int i = 0; args[i] && n < 15; i++) argv[n++] = (char *)args[i];
    argv[n] = NULL;
    return run_cmd(argv, NULL, out, cap, timeout_ms);
}

// ---- Debian version order (dpkg's verrevcmp), for "is the release newer than what is installed" ----
static int ver_order(int c)
{
    if (isdigit(c)) return 0;
    if (isalpha(c)) return c;
    if (c == '~') return -1;
    return c ? c + 256 : 0;
}
static int ver_part_cmp(const char *a, const char *b)
{
    while (*a || *b) {
        int first_diff = 0;
        while ((*a && !isdigit((unsigned char)*a)) || (*b && !isdigit((unsigned char)*b))) {
            int ac = ver_order((unsigned char)*a), bc = ver_order((unsigned char)*b);
            if (ac != bc) return ac - bc;
            a++; b++;
        }
        while (*a == '0') a++;
        while (*b == '0') b++;
        while (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
            if (!first_diff) first_diff = *a - *b;
            a++; b++;
        }
        if (isdigit((unsigned char)*a)) return 1;
        if (isdigit((unsigned char)*b)) return -1;
        if (first_diff) return first_diff;
    }
    return 0;
}
static int ver_cmp(const char *a, const char *b)
{
    long ea = 0, eb = 0;
    const char *ca = strchr(a, ':'), *cb = strchr(b, ':');
    if (ca) { ea = atol(a); a = ca + 1; }
    if (cb) { eb = atol(b); b = cb + 1; }
    if (ea != eb) return ea < eb ? -1 : 1;
    char ua[96], ub[96];
    snprintf(ua, sizeof ua, "%s", a);
    snprintf(ub, sizeof ub, "%s", b);
    char *ra = strrchr(ua, '-'), *rb = strrchr(ub, '-');
    if (ra) *ra++ = 0;
    if (rb) *rb++ = 0;
    int r = ver_part_cmp(ua, ub);
    return r ? r : ver_part_cmp(ra ? ra : "", rb ? rb : "");
}

// ---- updates: the same allowlist and release check as /usr/libexec/applaunch-apps-updater ----
upd_t upd[24];
int upd_n, upd_loaded, upd_checked, upd_newer, lch_state;
static int upd_failed;
char upd_when[16], al_version[48], lch_avail[48];

void upd_load(void)   // the updater's APPS='pkg|repo|prefix …' list, installed packages only
{
    char p[300], line[256];
    upd_n = 0; upd_loaded = 1; upd_checked = 0;
    if (pkg_version("applaunch", al_version, sizeof al_version)) al_version[0] = 0;
    FILE *f = fopen(sys_path("/usr/libexec/applaunch-apps-updater", p, sizeof p), "r");
    if (!f) return;
    int in = 0;
    while (fgets(line, sizeof line, f) && upd_n < 24) {
        char *s = line;
        if (!in) { if (strncmp(s, "APPS='", 6)) continue; in = 1; s += 6; }
        int last = strchr(s, '\'') != NULL;
        s[strcspn(s, "'\n")] = 0;
        upd_t *u = &upd[upd_n];
        if (sscanf(s, "%63[^|]|%47[^|]|%63[^|]", u->pkg, u->repo, u->prefix) == 3 && pkg_name_ok(u->pkg) &&
            !pkg_version(u->pkg, u->have, sizeof u->have)) {
            u->state = 0; u->avail[0] = 0;
            upd_n++;
        }
        if (last) break;
    }
    fclose(f);
}

void upd_check(void)
{
    static char out[65536];
    char url[200], msg[64];
    upd_newer = upd_failed = 0;
    for (int i = 0; i < upd_n; i++) {
        upd_t *u = &upd[i];
        snprintf(msg, sizeof msg, "Checking for updates %d/%d …", i + 1, upd_n);
        st_busy(msg);
        for (const char *c = u->repo; *c; c++) if (!isalnum((unsigned char)*c) && *c != '-' && *c != '_') { u->state = -1; break; }
        if (u->state == -1) { upd_failed++; continue; }
        snprintf(url, sizeof url, "https://api.github.com/repos/CardputerZero/%s/releases/latest", u->repo);
        const char *a[] = {"-fsSL", "--max-time", "12", "--connect-timeout", "5", "-H", "Accept: application/vnd.github+json",
                           "-H", "User-Agent: cardputerzero-launcher", url, NULL};
        u->state = -1;
        if (sys_run("curl", a, out, sizeof out, 15000) == 0) {
            // asset "<prefix><version>_m5stack1_arm64.deb", as the updater picks it
            static const char suffix[] = "_m5stack1_arm64.deb";
            for (char *p = strstr(out, u->prefix); p; p = strstr(p + 1, u->prefix)) {
                char *e = strchr(p, '"');
                size_t pl = strlen(u->prefix), sl = sizeof suffix - 1;
                if (!e || p[-1] != '"' || (size_t)(e - p) <= pl + sl || strncmp(e - sl, suffix, sl)) continue;
                snprintf(u->avail, sizeof u->avail, "%.*s", (int)(e - sl - p - pl), p + pl);
                u->state = ver_cmp(u->avail, u->have) > 0 ? 2 : 1;
                break;
            }
        }
        if (u->state == 2) upd_newer++;
        if (u->state == -1) upd_failed++;
    }
    // Also check latest release of cardputerzero-launcher itself (read-only notice).
    lch_state = -1;
    lch_avail[0] = 0;
    st_busy("Checking launcher …");
    const char *la[] = {"-fsSL", "--max-time", "12", "--connect-timeout", "5", "-H", "Accept: application/vnd.github+json",
                        "-H", "User-Agent: cardputerzero-launcher",
                        "https://api.github.com/repos/w3z315/cardputerzero-launcher/releases/latest", NULL};
    if (sys_run("curl", la, out, sizeof out, 15000) == 0) {
        char *p = strstr(out, "\"tag_name\"");
        if (p) {
            p = strchr(p + 10, '"');
            if (p) {
                p++;
                if (*p == 'v' || *p == 'V') p++;
                char *e = strchr(p, '"');
                if (e && e > p && (size_t)(e - p) < sizeof lch_avail) {
                    snprintf(lch_avail, sizeof lch_avail, "%.*s", (int)(e - p), p);
                    lch_state = ver_cmp(lch_avail, launcher_version) > 0 ? 2 : 1;
                }
            }
        }
    }
    upd_checked = 1;
    time_t t = time(NULL);
    strftime(upd_when, sizeof upd_when, "%H:%M", localtime(&t));
}

static const char *upd_name(const char *pkg)   // the short name (repo) for a package
{
    for (int i = 0; i < upd_n; i++) if (!strcmp(upd[i].pkg, pkg)) return upd[i].repo;
    return pkg;
}

// /var/lib/applaunch-updater/apps-status as text; returns 1 while a run is going on
int upd_status(char *txt, size_t cap)
{
    char p[300], s[512];
    read_line(sys_path("/var/lib/applaunch-updater/apps-status", p, sizeof p), s, sizeof s);
    txt[0] = 0;
    if (!s[0]) return 0;
    int i = 0, n = 0;
    char pkg[64] = "";
    if (!strcmp(s, "starting")) { snprintf(txt, cap, "starting …"); return 1; }
    if (sscanf(s, "checking:%d:%d:%63[^:]", &i, &n, pkg) >= 2) { snprintf(txt, cap, "checking %d/%d …", i, n); return 1; }
    if (sscanf(s, "downloading:%d:%d:%63[^:]", &i, &n, pkg) == 3) { snprintf(txt, cap, "downloading %s …", upd_name(pkg)); return 1; }
    if (sscanf(s, "installing:%d:%d:%63[^:]", &i, &n, pkg) == 3) { snprintf(txt, cap, "installing %s …", upd_name(pkg)); return 1; }
    if (!strncmp(s, "succeeded:", 10)) {
        const char *up = strstr(s, "updated="), *fa = strstr(s, "failed=");
        int nu = 0, nf = 0;
        for (const char *c = up ? up + 8 : ""; *c && *c != '|'; c++) if (*c == ':') nu++;
        for (const char *c = fa ? fa + 7 : ""; *c; c++) if (*c == ':') nf++;
        if (nf) snprintf(txt, cap, "done · %d new, %d failed", nu, nf);
        else snprintf(txt, cap, nu ? "done · %d updated" : "done · nothing to do", nu);
        return 0;
    }
    if (!strncmp(s, "failed:", 7)) { snprintf(txt, cap, "failed (%.40s)", s + 7); return 0; }
    if (!strcmp(s, "cancelled")) { snprintf(txt, cap, "cancelled"); return 0; }
    snprintf(txt, cap, "%.60s", s);
    return 0;
}

// ---- read without rights: date/time settings, 5 V outputs ----
sysinfo_t sy;

static int led_get(const char *name)
{
    char p[300], q[160], v[16];
    snprintf(q, sizeof q, "/sys/class/leds/%s/brightness", name);
    read_line(sys_path(q, p, sizeof p), v, sizeof v);
    return v[0] ? atoi(v) > 0 : -1;
}
int led_set(const char *name, int on)   // the nodes are root:gpio 0664 on the device
{
    char p[300], q[160];
    snprintf(q, sizeof q, "/sys/class/leds/%s/brightness", name);
    FILE *f = fopen(sys_path(q, p, sizeof p), "w");
    if (!f) return -1;
    fprintf(f, "%d\n", on ? 1 : 0);
    return fclose(f) ? -1 : 0;
}

void sys_fetch(sysinfo_t *dst)
{
    char out[512];
    sysinfo_t r = {0};
    const char *a1[] = {"is-active", "adbd.service", NULL}, *a2[] = {"is-enabled", "adbd.service", NULL};
    sys_run("systemctl", a1, out, sizeof out, 5000);
    r.adb_active = !strncmp(out, "active", 6);
    sys_run("systemctl", a2, out, sizeof out, 5000);
    r.adb_enabled = !strncmp(out, "enabled", 7);
    const char *a[] = {"show", "-p", "NTP", "-p", "NTPSynchronized", "-p", "Timezone", NULL};
    r.ntp = r.ntp_sync = -1;
    if (sys_run("timedatectl", a, out, sizeof out, 5000) == 0) {
        char *sp = NULL;
        for (char *l = strtok_r(out, "\n", &sp); l; l = strtok_r(NULL, "\n", &sp)) {
            if (!strncmp(l, "NTP=", 4)) r.ntp = !strcmp(l + 4, "yes");
            else if (!strncmp(l, "NTPSynchronized=", 16)) r.ntp_sync = !strcmp(l + 16, "yes");
            else if (!strncmp(l, "Timezone=", 9)) snprintf(r.tz, sizeof r.tz, "%s", l + 9);
        }
    }
    r.ext5v = led_get("ext_5v_out");
    r.grove5v = led_get("grove_5v_out");
    r.ok = 1;
    *dst = r;
}

void sys_refresh(void)
{
    sys_fetch(&sy);
    hdr_status_refresh();
}

// ---- root actions: sudo, the password is asked only when there are no cached credentials ----
int su_pending;
struct tm st_tm;   // the time being set on P_TIME
char st_tz_pick[48];   // the time zone being set on P_TZ
static const char *const SU_WHAT[] = {"", "Network time on", "Network time off", "Set the time", "Set time zone", "ADB on", "ADB off"};

void su_exec(const char *pw)
{
    char out[4096], tdc[300], ts[32];
    const char *cmd[6] = {NULL};
    sys_bin("timedatectl", tdc, sizeof tdc);
    switch (su_pending) {
    case SU_NTP_ON: case SU_NTP_OFF: cmd[0] = tdc; cmd[1] = "set-ntp"; cmd[2] = su_pending == SU_NTP_ON ? "true" : "false"; break;
    case SU_SETTIME:   // timedated also writes the RTC
        strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:00", &st_tm);
        cmd[0] = tdc; cmd[1] = "set-time"; cmd[2] = ts; break;
    case SU_SETTZ:
        cmd[0] = tdc; cmd[1] = "set-timezone"; cmd[2] = st_tz_pick; break;
    case SU_ADB_ON: case SU_ADB_OFF:   // APPLaunch's helper: gadget, drop-in, service, config.txt
        cmd[0] = "/usr/share/APPLaunch/adb/cardputer-adb"; cmd[1] = "set"; cmd[2] = su_pending == SU_ADB_ON ? "1" : "0"; break;
    default: return;
    }
    int adb = su_pending == SU_ADB_ON || su_pending == SU_ADB_OFF;
    st_busy(adb ? "Switching ADB …" : pw ? "Checking password …" : "One moment …");
    int rc = sudo_cmd(cmd, pw, out, sizeof out, adb ? 300000 : 30000);
    if (rc == SUDO_NEED_PW && !pw) {   // ask; the dialog says what it is for
        ti_purpose = TI_SUDO; ti_buf[0] = 0; ti_show = 0;
        snprintf(ti_ssid, sizeof ti_ssid, "%s", SU_WHAT[su_pending]);
        return;
    }
    if (rc == SUDO_BAD_PW) {
        show_toast("Wrong password");
        ti_purpose = TI_SUDO; ti_buf[0] = 0; ti_show = 0;
        return;
    }
    if (rc == 0) {
        if (adb && strstr(out, "reboot")) show_toast(su_pending == SU_ADB_ON ? "ADB on · after a restart" : "ADB off · USB hub after a restart");
        else if (su_pending == SU_SETTIME) { show_toast("Time set"); su_pending = SU_NONE; sys_refresh(); st_back(); return; }
        else if (su_pending == SU_SETTZ) { show_toast("Time zone set"); su_pending = SU_NONE; sys_refresh(); st_back(); return; }
        else show_toast(SU_WHAT[su_pending]);
    } else if (adb && rc == 11) show_toast("ADB: no computer paired");
    else {
        char *last = NULL, *sp = NULL;
        for (char *l = strtok_r(out, "\n", &sp); l; l = strtok_r(NULL, "\n", &sp)) if (*l) last = l;
        char m[120];
        snprintf(m, sizeof m, "%s failed%s%.60s", SU_WHAT[su_pending], last ? ": " : "", last ? last : "");
        show_toast(rc < 0 ? "Timed out" : m);
    }
    su_pending = SU_NONE;
    sys_refresh();
    build_settings();
}

void su_start(int what)
{
    su_pending = what;
    su_exec(NULL);
}

// power off for an empty battery (main loop): logind via systemctl, no root
int batt_poweroff(void)
{
    char out[256];
    const char *a[] = {"poweroff", NULL};
    gfx_clear(0x000000);
    gfx_text_center(F_BOLD, SCR_W / 2, 90, "Powering off …", C_TEXT);
    fb_present();
    return sys_run("systemctl", a, out, sizeof out, 20000) ? -1 : 0;
}

void fmt_now(char *out, size_t cap)
{
    static const char *const WD[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    snprintf(out, cap, "%s %d-%02d-%02d %02d:%02d", WD[tm.tm_wday], tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min);
}
