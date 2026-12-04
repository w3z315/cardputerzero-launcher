// Network settings: Wi-Fi and Ethernet via nmcli as the desktop user. polkit lets the
// cardputerzero-launcher.service user session (local, active) scan, connect and change system profiles; nothing
// here needs root. Wi-Fi passwords never appear on a command line: they go through a 0600
// passwd-file in $XDG_RUNTIME_DIR that is deleted right after nmcli ran.
#define _GNU_SOURCE
#include "settings.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *nmcli(void) { const char *p = getenv("LAUNCHER_NMCLI"); return p && *p ? p : "/usr/bin/nmcli"; }

wifi_t nw_list[32], nw_saved[16];
int nw_n, nw_nsaved;

// split one nmcli -t line into fields (handles the "\:" escape)
static int nm_fields(char *line, char **f, int max)
{
    int n = 0;
    char *w = line, *start = line;
    for (char *r = line;; r++) {
        if (*r == '\\' && r[1]) { *w++ = *++r; continue; }
        if (*r == ':' || !*r || *r == '\n') {
            int end = !*r || *r == '\n';
            *w++ = 0;
            if (n < max) f[n++] = start;
            start = w;
            if (end) break;
            continue;
        }
        *w++ = *r;
    }
    return n;
}

int nm_run(const char *const *args, char *out, size_t cap, int timeout_ms)
{
    char *argv[16];
    int n = 0;
    argv[n++] = (char *)nmcli();
    for (int i = 0; args[i] && n < 15; i++) argv[n++] = (char *)args[i];
    argv[n] = NULL;
    return run_cmd(argv, NULL, out, cap, timeout_ms);
}

void nm_load_saved(void)
{
    char out[4096];
    const char *a[] = {"-t", "-f", "NAME,UUID,TYPE", "con", "show", NULL};
    nw_nsaved = 0;
    if (nm_run(a, out, sizeof out, 8000)) return;
    char *sp = NULL;
    for (char *l = strtok_r(out, "\n", &sp); l && nw_nsaved < 16; l = strtok_r(NULL, "\n", &sp)) {
        char *f[4];
        if (nm_fields(l, f, 4) < 3 || strcmp(f[2], "802-11-wireless")) continue;
        snprintf(nw_saved[nw_nsaved].ssid, 64, "%s", f[0]);
        snprintf(nw_saved[nw_nsaved].uuid, 40, "%s", f[1]);
        nw_nsaved++;
    }
}

void nm_scan(int rescan)
{
    char out[8192];
    if (rescan) { const char *r[] = {"dev", "wifi", "rescan", NULL}; nm_run(r, out, sizeof out, 10000); }
    const char *a[] = {"-t", "-f", "IN-USE,SSID,SIGNAL,SECURITY", "dev", "wifi", "list", NULL};
    nw_n = 0;
    nm_load_saved();
    if (nm_run(a, out, sizeof out, 10000)) return;
    char *sp = NULL;
    for (char *l = strtok_r(out, "\n", &sp); l && nw_n < 32; l = strtok_r(NULL, "\n", &sp)) {
        char *f[5];
        if (nm_fields(l, f, 5) < 4 || !f[1][0]) continue;
        int dup = -1;
        for (int i = 0; i < nw_n; i++) if (!strcmp(nw_list[i].ssid, f[1])) dup = i;
        int sig = atoi(f[2]);
        if (dup >= 0) {   // one row per network: the strongest access point
            if (sig > nw_list[dup].signal) nw_list[dup].signal = sig;
            if (f[0][0] == '*') nw_list[dup].inuse = 1;
            continue;
        }
        wifi_t *w = &nw_list[nw_n++];
        memset(w, 0, sizeof *w);
        snprintf(w->ssid, 64, "%s", f[1]);
        snprintf(w->sec, 32, "%s", f[3][0] ? f[3] : "open");
        w->signal = sig;
        w->inuse = f[0][0] == '*';
        for (int i = 0; i < nw_nsaved; i++) if (!strcmp(nw_saved[i].ssid, w->ssid)) w->saved = 1;
    }
}

void nm_info(netinfo_t *ni)
{
    char out[2048];
    memset(ni, 0, sizeof *ni);
    const char *r[] = {"-t", "radio", "wifi", NULL};
    if (!nm_run(r, out, sizeof out, 5000)) ni->wifi_on = !strncmp(out, "enabled", 7);
    const char *a[] = {"-t", "-f", "GENERAL.STATE,GENERAL.CONNECTION,IP4.ADDRESS,IP4.GATEWAY,IP4.DNS", "dev", "show", "wlan0", NULL};
    if (nm_run(a, out, sizeof out, 5000)) return;
    char *sp = NULL;
    for (char *l = strtok_r(out, "\n", &sp); l; l = strtok_r(NULL, "\n", &sp)) {
        char *v = strchr(l, ':');
        if (!v) continue;
        *v++ = 0;
        if (!strcmp(l, "GENERAL.CONNECTION")) snprintf(ni->conn, sizeof ni->conn, "%s", v);
        else if (!strcmp(l, "GENERAL.STATE")) { char *p = strchr(v, '('); snprintf(ni->state, sizeof ni->state, "%s", p ? p + 1 : v); char *q = strchr(ni->state, ')'); if (q) *q = 0; }
        else if (!strncmp(l, "IP4.ADDRESS", 11) && !ni->ip[0]) snprintf(ni->ip, sizeof ni->ip, "%s", v);
        else if (!strcmp(l, "IP4.GATEWAY")) snprintf(ni->gw, sizeof ni->gw, "%s", v);
        else if (!strncmp(l, "IP4.DNS", 7) && !ni->dns[0]) snprintf(ni->dns, sizeof ni->dns, "%s", v);
    }
}

int nm_eth_state(char *out, size_t cap)
{
    char buf[512];
    const char *a[] = {"-t", "-f", "DEVICE,STATE", "dev", "status", NULL};
    snprintf(out, cap, "–");
    if (nm_run(a, buf, sizeof buf, 5000)) return -1;
    char *sp = NULL;
    for (char *l = strtok_r(buf, "\n", &sp); l; l = strtok_r(NULL, "\n", &sp)) {
        char *f[3];
        if (nm_fields(l, f, 3) >= 2 && !strcmp(f[0], "eth0")) {
            snprintf(out, cap, "%s", !strcmp(f[1], "unavailable") ? "no cable" : !strcmp(f[1], "connected") ? "connected" : f[1]);
            return !strcmp(f[1], "connected");
        }
    }
    return -1;
}

// connect: saved profile → "con up", else with the password from a passwd-file
int nm_connect(const char *ssid, const char *pw, int hidden, char *msg, size_t cap)
{
    char out[2048];
    int rc;
    int saved = 0;
    for (int i = 0; i < nw_nsaved; i++) if (!strcmp(nw_saved[i].ssid, ssid)) saved = 1;
    if (saved && !pw) {
        const char *a[] = {"--wait", "20", "con", "up", "id", ssid, NULL};
        rc = nm_run(a, out, sizeof out, 30000);
    } else {
        char file[200] = "";
        if (pw) {
            const char *rt = getenv("XDG_RUNTIME_DIR");
            snprintf(file, sizeof file, "%s/cardputerzero-launcher-wifi-XXXXXX", rt && *rt ? rt : "/tmp");
            int fd = mkstemp(file);   // 0600
            if (fd < 0) { snprintf(msg, cap, "Cannot create password file"); return -1; }
            char line[160];
            int n = snprintf(line, sizeof line, "802-11-wireless-security.psk:%s\n", pw);
            ssize_t w = write(fd, line, (size_t)n);
            explicit_bzero(line, sizeof line);
            close(fd);
            if (w != n) { unlink(file); snprintf(msg, cap, "Cannot write password file"); return -1; }
        }
        const char *a[12];
        int k = 0;
        a[k++] = "--wait"; a[k++] = "20"; a[k++] = "dev"; a[k++] = "wifi"; a[k++] = "connect"; a[k++] = ssid;
        if (pw) { a[k++] = "passwd-file"; a[k++] = file; }
        if (hidden) { a[k++] = "hidden"; a[k++] = "yes"; }
        a[k] = NULL;
        rc = nm_run(a, out, sizeof out, 30000);
        if (file[0]) unlink(file);
    }
    if (!rc) { snprintf(msg, cap, "Connected to %s", ssid); return 0; }
    char *last = NULL, *sp = NULL;
    for (char *l = strtok_r(out, "\n", &sp); l; l = strtok_r(NULL, "\n", &sp)) if (*l) last = l;
    if (last && (strstr(last, "Secrets were required") || strstr(last, "password"))) { snprintf(msg, cap, "Password wrong or required"); return 2; }
    snprintf(msg, cap, "Not connected: %s", last ? last : "nmcli reported an error");
    return -1;
}
