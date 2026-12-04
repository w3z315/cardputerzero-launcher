// Settings → System (included into settings.inc): date and time, the 5 V outputs, restart and power
// off. What needs root goes through sudo with the password typed into a dialog (never stored);
// the rest uses what polkit and the gpio group already allow the logged-in user.
#include <ctype.h>
#include <sys/stat.h>

// Test hooks: LAUNCHER_FAKEBIN replaces /usr/bin for systemctl and timedatectl;
// LAUNCHER_SYSROOT is put in front of /sys paths.
static const char *sys_bin(const char *name, char *buf, size_t cap)
{
    const char *d = getenv("LAUNCHER_FAKEBIN");
    snprintf(buf, cap, "%s/%s", d && *d ? d : "/usr/bin", name);
    return buf;
}
static const char *sys_path(const char *p, char *buf, size_t cap)
{
    const char *r = getenv("LAUNCHER_SYSROOT");
    snprintf(buf, cap, "%s%s", r && *r ? r : "", p);
    return buf;
}
static int sys_run(const char *bin, const char *const args[], char *out, size_t cap, int timeout_ms)
{
    char path[300], *argv[16];
    int n = 0;
    argv[n++] = (char *)sys_bin(bin, path, sizeof path);
    for (int i = 0; args[i] && n < 15; i++) argv[n++] = (char *)args[i];
    argv[n] = NULL;
    return run_cmd(argv, NULL, out, cap, timeout_ms);
}

// ---- read without rights: date/time settings, 5 V outputs ----
static struct { int ok, ntp, ntp_sync, ext5v, grove5v; char tz[48]; } sy;

static int led_get(const char *name)
{
    char p[300], q[160], v[16];
    snprintf(q, sizeof q, "/sys/class/leds/%s/brightness", name);
    read_line(sys_path(q, p, sizeof p), v, sizeof v);
    return v[0] ? atoi(v) > 0 : -1;
}
static int led_set(const char *name, int on)   // the nodes are root:gpio 0664 on the device
{
    char p[300], q[160];
    snprintf(q, sizeof q, "/sys/class/leds/%s/brightness", name);
    FILE *f = fopen(sys_path(q, p, sizeof p), "w");
    if (!f) return -1;
    fprintf(f, "%d\n", on ? 1 : 0);
    return fclose(f) ? -1 : 0;
}

static void sys_refresh(void)
{
    char out[512];
    const char *a[] = {"show", "-p", "NTP", "-p", "NTPSynchronized", "-p", "Timezone", NULL};
    sy.ntp = sy.ntp_sync = -1;
    sy.tz[0] = 0;
    if (sys_run("timedatectl", a, out, sizeof out, 5000) == 0)
        for (char *l = strtok(out, "\n"); l; l = strtok(NULL, "\n")) {
            if (!strncmp(l, "NTP=", 4)) sy.ntp = !strcmp(l + 4, "yes");
            else if (!strncmp(l, "NTPSynchronized=", 16)) sy.ntp_sync = !strcmp(l + 16, "yes");
            else if (!strncmp(l, "Timezone=", 9)) snprintf(sy.tz, sizeof sy.tz, "%s", l + 9);
        }
    sy.ext5v = led_get("ext_5v_out");
    sy.grove5v = led_get("grove_5v_out");
    sy.ok = 1;
}

// ---- root actions: sudo, the password is asked only when there are no cached credentials ----
enum { SU_NONE, SU_NTP_ON, SU_NTP_OFF, SU_SETTIME };
static int su_pending;
static struct tm st_tm;   // the time being set on P_TIME
static const char *const SU_WHAT[] = {"", "Network time on", "Network time off", "Set the time"};
static int st_back(void);

static void su_exec(const char *pw)
{
    char out[4096], tdc[300], ts[32];
    const char *cmd[6] = {NULL};
    sys_bin("timedatectl", tdc, sizeof tdc);
    switch (su_pending) {
    case SU_NTP_ON: case SU_NTP_OFF: cmd[0] = tdc; cmd[1] = "set-ntp"; cmd[2] = su_pending == SU_NTP_ON ? "true" : "false"; break;
    case SU_SETTIME:   // timedated also writes the RTC
        strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:00", &st_tm);
        cmd[0] = tdc; cmd[1] = "set-time"; cmd[2] = ts; break;
    default: return;
    }
    st_busy(pw ? "Checking password …" : "One moment …");
    int rc = sudo_cmd(cmd, pw, out, sizeof out, 30000);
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
        if (su_pending == SU_SETTIME) { show_toast("Time set"); su_pending = SU_NONE; sys_refresh(); st_back(); return; }
        show_toast(SU_WHAT[su_pending]);
    } else {
        char *last = NULL;
        for (char *l = strtok(out, "\n"); l; l = strtok(NULL, "\n")) if (*l) last = l;
        char m[120];
        snprintf(m, sizeof m, "%s failed%s%.60s", SU_WHAT[su_pending], last ? ": " : "", last ? last : "");
        show_toast(rc < 0 ? "Timed out" : m);
    }
    su_pending = SU_NONE;
    sys_refresh();
    build_settings();
}

static void su_start(int what)
{
    su_pending = what;
    su_exec(NULL);
}

static void fmt_now(char *out, size_t cap)
{
    static const char *const WD[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    snprintf(out, cap, "%s %d-%02d-%02d %02d:%02d", WD[tm.tm_wday], tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min);
}
