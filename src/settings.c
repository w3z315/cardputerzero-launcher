// The launcher's own settings. One list per page: group headers, values that
// Z/C change directly, entries that open sub-pages, actions with confirmation, read-only info.
// Shared values (dark_time, brightness, volume, visibility) are read from APPLaunch's config but
// The launcher only ever writes its own ~/.config/cardputerzero-launcher/config.json.
#define _GNU_SOURCE
#include "settings.h"
#include <dirent.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <pwd.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void st_run(int id);

const char *const PAGE_TITLE[P_N] = {"Settings", "Display & lock", "Sound", "Look", "Apps",
                                            "Favourites", "Tabs & categories", "Edit category", "Assign apps",
                                            "Visibility", "Categories", "Info", "Network", "Wi-Fi networks",
                                            "Saved networks", "System", "Updates", "Set the time", "Time zone", "ADB", "Bluetooth",
                                            "New devices", "Licences"};
srow_t st_rows[600];   // Visibility and Categories list every app
int st_n, st_page, st_sel;
static int st_top;
int st_confirm = 0, st_preview;   // confirm: row id waiting for "Yes"
static int st_confirm_sel, st_confirm_arg;
static char st_confirm_buf[160];
int ti_purpose, ti_show;
char ti_buf[64], ti_ssid[64];
int g_no_preload;
static int st_edit_cat;
static netinfo_t nw_info;
static int nw_eth = -1;
static char nw_eth_str[64] = "–";
static long long nw_info_ts, bt_ts, sy_ts, st_sound_ts, st_pics_ts;
static unsigned nw_gen, sy_gen, st_sound_gen;
static int st_vol = -1, st_muted;
static long long st_confirm_opened;
static char st_pics[24][256];
static int st_npics;
static audio_sink_t st_sinks[8];
static int st_nsinks;

// ---- background settings preloader (warms Sound, Look, System, Network while user is on P_MAIN) ----
static pthread_mutex_t pl_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t pl_cv = PTHREAD_COND_INITIALIZER;
static pthread_t pl_thr;
static int pl_started, pl_running, pl_quit, pl_stage;   // stage: 1 sound, 2 pics, 3 system, 4 net

static int scan_pictures_into(char out[24][256])
{
    int np = 0;
    const char *home = getenv("HOME");
    char dir[300];
    snprintf(dir, sizeof dir, "%s/Pictures/Sperrbilder", home ? home : "/tmp");
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d)) && np < 24) {
        size_t n = strlen(e->d_name);
        if (n > 4 && !strcasecmp(e->d_name + n - 4, ".png")) {
            char full[600];
            int len = snprintf(full, sizeof full, "%s/%s", dir, e->d_name);
            if (len > 0 && (size_t)len < 256) memcpy(out[np++], full, (size_t)len + 1);
        }
    }
    if (d) closedir(d);
    for (int i = 1; i < np; i++)
        for (int j = i; j > 0 && strcmp(out[j - 1], out[j]) > 0; j--) {
            char t[256]; memcpy(t, out[j], 256); memcpy(out[j], out[j - 1], 256); memcpy(out[j - 1], t, 256);
        }
    return np;
}

static void *preload_worker(void *arg)
{
    (void)arg;
    // 1. Sound (wpctl)
    pthread_mutex_lock(&pl_mu);
    long long now = now_ms();
    int do_snd = !pl_quit && (!st_sound_ts || now - st_sound_ts > 8000);
    unsigned sg = st_sound_gen;
    if (do_snd) pl_stage = 1;
    pthread_mutex_unlock(&pl_mu);
    if (do_snd) {
        int lm = 0, lv = vol_get(&lm);
        audio_sink_t ls[8];
        int lns = vol_sinks(ls, 8);
        pthread_mutex_lock(&pl_mu);
        if (st_sound_gen == sg) {
            st_vol = lv; st_muted = lm;
            st_nsinks = lns;
            if (lns > 0) memcpy(st_sinks, ls, sizeof ls[0] * (size_t)lns);
            st_sound_ts = now_ms();
        }
        pl_stage = 0;
        pthread_cond_broadcast(&pl_cv);
        pthread_mutex_unlock(&pl_mu);
    }
    // 2. Pictures (filesystem)
    pthread_mutex_lock(&pl_mu);
    now = now_ms();
    int do_pics = !pl_quit && (!st_pics_ts || now - st_pics_ts > 10000);
    if (do_pics) pl_stage = 2;
    pthread_mutex_unlock(&pl_mu);
    if (do_pics) {
        char lp[24][256];
        int lnp = scan_pictures_into(lp);
        pthread_mutex_lock(&pl_mu);
        st_npics = lnp;
        if (lnp > 0) memcpy(st_pics, lp, sizeof lp[0] * (size_t)lnp);
        st_pics_ts = now_ms();
        pl_stage = 0;
        pthread_cond_broadcast(&pl_cv);
        pthread_mutex_unlock(&pl_mu);
    }
    // 3. System (systemctl + timedatectl + sysfs)
    pthread_mutex_lock(&pl_mu);
    now = now_ms();
    int do_sys = !pl_quit && (!sy_ts || now - sy_ts > 15000);
    unsigned syg = sy_gen;
    if (do_sys) pl_stage = 3;
    pthread_mutex_unlock(&pl_mu);
    if (do_sys) {
        sysinfo_t lsy;
        sys_fetch(&lsy);
        pthread_mutex_lock(&pl_mu);
        if (sy_gen == syg) { sy = lsy; sy_ts = now_ms(); }
        pl_stage = 0;
        pthread_cond_broadcast(&pl_cv);
        pthread_mutex_unlock(&pl_mu);
    }
    // 4. Network (nmcli)
    pthread_mutex_lock(&pl_mu);
    now = now_ms();
    int do_net = !pl_quit && (!nw_info_ts || now - nw_info_ts > 8000);
    unsigned nwg = nw_gen;
    if (do_net) pl_stage = 4;
    pthread_mutex_unlock(&pl_mu);
    if (do_net) {
        netinfo_t lni;
        char leth_s[64];
        nm_info(&lni);
        int leth = nm_eth_state(leth_s, sizeof leth_s);
        pthread_mutex_lock(&pl_mu);
        if (nw_gen == nwg) {
            nw_info = lni;
            nw_eth = leth;
            snprintf(nw_eth_str, sizeof nw_eth_str, "%s", leth_s);
            nw_info_ts = now_ms();
        }
        pl_stage = 0;
        pthread_cond_broadcast(&pl_cv);
        pthread_mutex_unlock(&pl_mu);
    }
    pthread_mutex_lock(&pl_mu);
    pl_running = 0;
    pl_stage = 0;
    pthread_cond_broadcast(&pl_cv);
    pthread_mutex_unlock(&pl_mu);
    return NULL;
}

static void settings_preload_start(void)
{
    if (g_no_preload) return;
    pthread_mutex_lock(&pl_mu);
    if (pl_running) { pthread_mutex_unlock(&pl_mu); return; }
    long long now = now_ms();
    int need = (!st_sound_ts || now - st_sound_ts > 8000) || (!st_pics_ts || now - st_pics_ts > 10000) ||
               (!sy_ts || now - sy_ts > 15000) || (!nw_info_ts || now - nw_info_ts > 8000);
    if (!need) { pthread_mutex_unlock(&pl_mu); return; }
    int join_old = pl_started;
    if (join_old) pl_started = 0;
    pthread_mutex_unlock(&pl_mu);
    if (join_old) pthread_join(pl_thr, NULL);
    pthread_mutex_lock(&pl_mu);
    pl_quit = 0;
    pl_running = 1;
    if (pthread_create(&pl_thr, NULL, preload_worker, NULL) == 0) pl_started = 1;
    else pl_running = 0;
    pthread_mutex_unlock(&pl_mu);
}

int settings_preloading(void)
{
    pthread_mutex_lock(&pl_mu);
    int r = pl_running;
    pthread_mutex_unlock(&pl_mu);
    return r;
}

void settings_preload_shutdown(void)
{
    pthread_mutex_lock(&pl_mu);
    pl_quit = 1;
    int started = pl_started;
    pl_started = 0;
    pthread_mutex_unlock(&pl_mu);
    if (started) pthread_join(pl_thr, NULL);
}

void st_invalidate_controls(void)
{
    pthread_mutex_lock(&pl_mu);
    nw_gen++; sy_gen++;
    nw_info_ts = sy_ts = bt_ts = 0;
    pthread_mutex_unlock(&pl_mu);
}

void st_cache_sound(int vol, int muted)
{
    pthread_mutex_lock(&pl_mu);
    st_sound_gen++;
    st_vol = vol;
    st_muted = muted;
    if (st_sound_ts) st_sound_ts = now_ms();   // keep sinks valid if already fetched
    pthread_mutex_unlock(&pl_mu);
}

static void st_ensure_sound(int force)
{
    pthread_mutex_lock(&pl_mu);
    if (!force && st_sound_ts && now_ms() - st_sound_ts <= 8000) { pthread_mutex_unlock(&pl_mu); return; }
    if (!force && pl_running && pl_stage == 1) {
        pthread_mutex_unlock(&pl_mu);
        st_loading(P_SOUND, "Loading audio …");
        pthread_mutex_lock(&pl_mu);
        while (pl_running && pl_stage == 1) pthread_cond_wait(&pl_cv, &pl_mu);
        if (st_sound_ts && now_ms() - st_sound_ts <= 8000) { pthread_mutex_unlock(&pl_mu); return; }
    }
    pthread_mutex_unlock(&pl_mu);
    if (!force) st_loading(P_SOUND, "Loading audio …");
    int lm = 0, lv = vol_get(&lm);
    audio_sink_t ls[8];
    int lns = vol_sinks(ls, 8);
    pthread_mutex_lock(&pl_mu);
    st_sound_gen++;
    st_vol = lv; st_muted = lm;
    st_nsinks = lns;
    if (lns > 0) memcpy(st_sinks, ls, sizeof ls[0] * (size_t)lns);
    st_sound_ts = now_ms();
    pthread_mutex_unlock(&pl_mu);
    if (lv >= 0) g_audio_muted = lm;
}

static void st_ensure_pics(void)
{
    pthread_mutex_lock(&pl_mu);
    if (st_pics_ts && now_ms() - st_pics_ts <= 10000) { pthread_mutex_unlock(&pl_mu); return; }
    while (pl_running && pl_stage == 2) pthread_cond_wait(&pl_cv, &pl_mu);
    if (st_pics_ts && now_ms() - st_pics_ts <= 10000) { pthread_mutex_unlock(&pl_mu); return; }
    pthread_mutex_unlock(&pl_mu);
    char lp[24][256];
    int lnp = scan_pictures_into(lp);
    pthread_mutex_lock(&pl_mu);
    st_npics = lnp;
    if (lnp > 0) memcpy(st_pics, lp, sizeof lp[0] * (size_t)lnp);
    st_pics_ts = now_ms();
    pthread_mutex_unlock(&pl_mu);
}

static void st_ensure_sys(int force)
{
    pthread_mutex_lock(&pl_mu);
    if (!force && sy_ts && now_ms() - sy_ts <= 15000) { pthread_mutex_unlock(&pl_mu); return; }
    if (!force && pl_running && pl_stage == 3) {
        pthread_mutex_unlock(&pl_mu);
        st_loading(P_SYSTEM, "Loading system …");
        pthread_mutex_lock(&pl_mu);
        while (pl_running && pl_stage == 3) pthread_cond_wait(&pl_cv, &pl_mu);
        if (sy_ts && now_ms() - sy_ts <= 15000) { pthread_mutex_unlock(&pl_mu); hdr_status_refresh(); return; }
    }
    pthread_mutex_unlock(&pl_mu);
    if (!force) st_loading(P_SYSTEM, "Loading system …");
    sysinfo_t lsy;
    sys_fetch(&lsy);
    pthread_mutex_lock(&pl_mu);
    sy_gen++;
    sy = lsy;
    sy_ts = now_ms();
    pthread_mutex_unlock(&pl_mu);
    hdr_status_refresh();
}

static void st_ensure_net(int force)
{
    pthread_mutex_lock(&pl_mu);
    int net_fresh = !force && nw_info_ts && now_ms() - nw_info_ts <= 8000;
    int bt_fresh = !force && bt_ts && now_ms() - bt_ts <= 5000;
    if (net_fresh && bt_fresh) { pthread_mutex_unlock(&pl_mu); return; }
    int wait_net = !force && !net_fresh && pl_running && pl_stage == 4;
    pthread_mutex_unlock(&pl_mu);
    if (!force && (!net_fresh || !bt_fresh)) st_loading(P_NET, "Loading network …");
    if (wait_net) {
        pthread_mutex_lock(&pl_mu);
        while (pl_running && pl_stage == 4) pthread_cond_wait(&pl_cv, &pl_mu);
        net_fresh = nw_info_ts && now_ms() - nw_info_ts <= 8000;
        pthread_mutex_unlock(&pl_mu);
    }
    if (!net_fresh) {
        netinfo_t lni;
        char leth_s[64];
        nm_info(&lni);
        int leth = nm_eth_state(leth_s, sizeof leth_s);
        pthread_mutex_lock(&pl_mu);
        nw_gen++;
        nw_info = lni;
        nw_eth = leth;
        snprintf(nw_eth_str, sizeof nw_eth_str, "%s", leth_s);
        nw_info_ts = now_ms();
        pthread_mutex_unlock(&pl_mu);
    }
    if (!bt_fresh) { bt_refresh(); bt_ts = now_ms(); }
}

static void st_ensure_bt(int page, int force)
{
    if (!force && bt_ts && now_ms() - bt_ts <= 5000) return;
    if (!force) st_loading(page, "Loading Bluetooth …");
    bt_refresh();
    bt_ts = now_ms();
}
static const char *const TIMEZONES[] = {
    "Etc/UTC", "Europe/Berlin", "Europe/Vienna", "Europe/Zurich", "Europe/London",
    "Europe/Paris", "Europe/Amsterdam", "America/New_York", "America/Chicago",
    "America/Denver", "America/Los_Angeles", "Asia/Tokyo", "Asia/Shanghai",
    "Asia/Singapore", "Australia/Sydney"
};
#define NTIMEZONES ((int)(sizeof TIMEZONES / sizeof *TIMEZONES))

static void st_add(int type, int id, int arg, const char *label, const char *value)
{
    if (st_n >= (int)(sizeof st_rows / sizeof *st_rows)) return;
    srow_t *r = &st_rows[st_n++];
    r->type = type; r->id = id; r->arg = arg;
    snprintf(r->label, sizeof r->label, "%s", label);
    snprintf(r->value, sizeof r->value, "%s", value ? value : "");
}

static void st_para(const char *txt)   // a paragraph as text rows, wrapped to the list width
{
    char line[300] = "", word[96];
    const char *p = txt;
    while (*p) {
        size_t n = strcspn(p, " ");
        snprintf(word, sizeof word, "%.*s", (int)(n < sizeof word ? n : sizeof word - 1), p);
        char t[300];
        snprintf(t, sizeof t, "%s%s%s", line, line[0] ? " " : "", word);
        if (line[0] && gfx_text_w(F_SMALL, t) > 296) { st_add(SR_TEXT, I_NONE, 0, line, NULL); snprintf(line, sizeof line, "%s", word); }
        else snprintf(line, sizeof line, "%s", t);
        p += n;
        while (*p == ' ') p++;
    }
    if (line[0]) st_add(SR_TEXT, I_NONE, 0, line, NULL);
}

static const char *pic_label(const char *v, char *buf, size_t cap)
{
    if (!v[0] || !strcmp(v, "auto")) return "as lock screen";
    if (!strcmp(v, "none")) return "none";
    const char *b = strrchr(v, '/');
    snprintf(buf, cap, "%s", b ? b + 1 : v);
    char *dot = strrchr(buf, '.');
    if (dot) *dot = 0;
    return buf;
}

static const struct { const char *name; const char *hex; } ACCENTS[] = {
    {"from picture", ""}, {"Amber", "#FFB02E"}, {"Pink", "#FF5ABE"}, {"Cyan", "#3CDCFF"},
    {"Magenta", "#FF3CC8"}, {"Green", "#5AE68C"}, {"Violet", "#A07CFF"},
    {"Blue", "#5CA4FF"}, {"Red", "#FF5C6C"}, {"Ice", "#E6EEF8"}};
#define NACCENTS ((int)(sizeof ACCENTS / sizeof *ACCENTS))
static int accent_idx(void)
{
    for (int i = 1; i < NACCENTS; i++) if (!strcasecmp(g_cfg.accent, ACCENTS[i].hex)) return i;
    return 0;
}

static void fmt_secs(int s, char *out, size_t cap)
{
    if (s <= 0) snprintf(out, cap, "never");
    else if (s < 60) snprintf(out, cap, "%d s", s);
    else snprintf(out, cap, "%d min", s / 60);
}

static char bt_sel_path[96];   // device the open confirmation is about
static int bt_sel(void) { for (int i = 0; i < btd_n; i++) if (!strcmp(btd[i].path, bt_sel_path)) return i; return -1; }

static void category_count(int cat, char *out, size_t cap)
{
    int visible = 0, hidden = 0;
    for (int i = 0; i < g_napps; i++) {
        if (g_apps[i].cat != cat) continue;
        if (app_hidden(&g_apps[i])) hidden++;
        else visible++;
    }
    if (hidden) snprintf(out, cap, "%d visible, %d hidden", visible, hidden);
    else snprintf(out, cap, "%d app%s", visible, visible == 1 ? "" : "s");
}

void build_settings(void)
{
    char v[96], b[64];
    st_n = 0;
    switch (st_page) {
    case P_MAIN:
        st_add(SR_PAGE, I_PAGE, P_DISPLAY, "Display & lock", "Brightness, lock");
        st_add(SR_PAGE, I_PAGE, P_SOUND, "Sound", "Volume");
        st_add(SR_PAGE, I_PAGE, P_NET, "Network", "Wi-Fi, Ethernet, Bluetooth");
        st_add(SR_PAGE, I_PAGE, P_LOOK, "Look", "Grid, theme, colour");
        st_add(SR_PAGE, I_PAGE, P_APPS, "Apps", "Favourites, tabs, categories");
        st_add(SR_PAGE, I_PAGE, P_INFO, "Info", "Battery, storage");
        st_add(SR_PAGE, I_PAGE, P_SYSTEM, "System", "Updates, time, restart");
        st_add(SR_HEAD, I_NONE, 0, "More", NULL);
        st_add(SR_ACTION, I_HELP, 0, "Key help", "fn+H");
        st_add(SR_ACTION, I_OLD, 0, "Open old launcher", "ESC 1.5 s returns");
        st_add(SR_PAGE, I_PAGE, P_LICENSES, "Licences", "");
        break;
    case P_LICENSES:
        snprintf(v, sizeof v, "CardputerZero Launcher %s", launcher_version);
        st_add(SR_HEAD, I_NONE, 0, v, NULL);
        st_para("MIT licence, © 2026 w3z315 and contributors.");
        st_add(SR_HEAD, I_NONE, 0, "DejaVu Sans font", NULL);
        st_para("The glyphs are rendered from DejaVu Sans. Bitstream Vera licence (© 2003 Bitstream, Inc.); the DejaVu changes are in the public domain; Arev glyphs © 2006 Tavmjong Bah.");
        st_add(SR_HEAD, I_NONE, 0, "stb_image", NULL);
        st_para("PNG loading: stb_image by Sean Barrett and contributors, public domain or MIT.");
        st_add(SR_HEAD, I_NONE, 0, "libsystemd", NULL);
        st_para("Loaded at run time for Bluetooth, not included: LGPL-2.1 or later.");
        st_add(SR_HEAD, I_NONE, 0, "Full texts", NULL);
        st_para("/usr/share/doc/cardputerzero-launcher/. Icons and pictures of other apps belong to their owners.");
        break;
    case P_DISPLAY: {
        int bl = user_brightness();
        snprintf(v, sizeof v, "%d %%", bl);
        st_add(SR_HEAD, I_NONE, 0, "Display", NULL);
        st_add(SR_VALUE, I_BRIGHT, 0, "Brightness", v);
        st_add(SR_HEAD, I_NONE, 0, "When idle", NULL);
        fmt_secs(g_cfg.dark_time >= 0 ? g_cfg.dark_time : g_al_dark_time >= 0 ? g_al_dark_time : 60, b, sizeof b);
        snprintf(v, sizeof v, "%s%s", b, g_cfg.dark_time < 0 ? " (APPLaunch)" : "");
        st_add(SR_VALUE, I_DARK, 0, "Dim after", v);
        fmt_secs(g_cfg.dim_time >= 0 ? g_cfg.dim_time : 20, v, sizeof v);
        st_add(SR_VALUE, I_DIMT, 0, "Then lock/off after", v);
        const char *lk = g_cfg.lock[0] ? g_cfg.lock : "auto";
        st_add(SR_VALUE, I_LOCKMODE, 0, "Lock", !strcmp(lk, "auto") ? "automatic" : !strcmp(lk, "manual") ? "hold TAB only" : "never");
        fmt_secs(lock_off_ms() / 1000, v, sizeof v);
        st_add(SR_VALUE, I_OFFT, 0, "Lock screen off after", v);
        st_add(SR_VALUE, I_BLOFF, 0, "Display off", strcmp(g_cfg.backlight_off, "min") ? "fully dark" : "faint");
        st_add(SR_HEAD, I_NONE, 0, "Now", NULL);
        st_add(SR_ACTION, I_LOCKNOW, 0, "Lock now", "TAB 3 s");
        break;
    }
    case P_NET: {
        st_add(SR_HEAD, I_NONE, 0, "Wi-Fi", NULL);
        st_add(SR_VALUE, I_WIFI_ON, 0, "Wi-Fi", nw_info.wifi_on ? "on" : "off");
        st_add(SR_INFO, I_NONE, 0, "Connected to", nw_info.conn[0] ? nw_info.conn : "–");
        if (nw_info.ip[0]) st_add(SR_INFO, I_NONE, 0, "IP address", nw_info.ip);
        if (nw_info.gw[0]) st_add(SR_INFO, I_NONE, 0, "Gateway", nw_info.gw);
        if (nw_info.dns[0]) st_add(SR_INFO, I_NONE, 0, "DNS", nw_info.dns);
        st_add(SR_PAGE, I_PAGE, P_WIFI, "Scan networks", "connect");
        st_add(SR_PAGE, I_PAGE, P_SAVED, "Saved networks", "forget");
        st_add(SR_ACTION, I_HIDDEN_JOIN, 0, "Hidden network …", "enter SSID");
        if (nw_info.conn[0]) st_add(SR_ACTION, I_DISCONNECT, 0, "Disconnect …", nw_info.conn);
        st_add(SR_HEAD, I_NONE, 0, "Ethernet", NULL);
        st_add(SR_ACTION, I_ETH, nw_eth, nw_eth == 1 ? "Disconnect Ethernet …" : "Connect Ethernet", nw_eth_str);
        st_add(SR_HEAD, I_NONE, 0, "Bluetooth", NULL);
        if (!bta.ok) snprintf(v, sizeof v, "not available");
        else {
            int nc = 0;
            for (int i = 0; i < btd_n; i++) nc += btd[i].connected;
            if (!bta.powered) snprintf(v, sizeof v, "off");
            else if (nc) snprintf(v, sizeof v, "on · %d connected", nc);
            else snprintf(v, sizeof v, "on");
        }
        st_add(SR_PAGE, I_PAGE, P_BT, "Bluetooth", v);
        break;
    }
    case P_BT: {
        if (!bta.ok) {
            st_add(SR_INFO, I_NONE, 0, "Bluetooth", bta.blocked ? "blocked by rfkill" : "no adapter / BlueZ missing");
            break;
        }
        st_add(SR_VALUE, I_BT_POWER, 0, "Bluetooth", bta.blocked ? "blocked (rfkill)" : bta.powered ? "on" : "off");
        st_add(SR_ACTION, I_BT_NAME, 0, "Device name", bta.alias);
        if (!bta.powered) break;
        st_add(SR_VALUE, I_BT_DISC, 0, "Visible to others", bta.discoverable ? "on" : "off");
        st_add(SR_HEAD, I_NONE, 0, "Paired devices", NULL);
        int np = 0;
        for (int i = 0; i < btd_n; i++) {
            if (!btd[i].paired) continue;
            np++;
            const char *st = !strcmp(btd[i].path, bt_busy_path) ? "…" : btd[i].connected ? "connected" : "not connected";
            st_add(SR_ACTION, I_BT_DEV, i, btd[i].alias, st);
        }
        if (!np) st_add(SR_INFO, I_NONE, 0, "No paired devices", "");
        st_add(SR_HEAD, I_NONE, 0, "New devices", NULL);
        st_add(SR_ACTION, I_BT_SCAN, 0, "Search for devices …", "");
        st_add(SR_VALUE, I_BT_NAMED, 0, "Only devices with a name", bt_named_only() ? "on" : "off");
        st_add(SR_HEAD, I_NONE, 0, "Trouble", NULL);
        st_add(SR_ACTION, I_BT_RESET, 0, "Restart Bluetooth …", "off and on again");
        break;
    }
    case P_BTSCAN: {
        st_add(SR_ACTION, I_BT_RESCAN, 0, bta.discovering ? "Searching …" : "Search again", bta.discovering ? "OK stops" : "");
        int n = 0;
        for (int i = 0; i < btd_n; i++) {
            if (btd[i].paired || (bt_named_only() && !btd[i].has_name)) continue;
            n++;
            if (!strcmp(btd[i].path, bt_busy_path)) snprintf(v, sizeof v, "pairing …");
            else if (btd[i].rssi > -999) snprintf(v, sizeof v, "%d dBm · pair", btd[i].rssi);
            else snprintf(v, sizeof v, "pair");
            st_add(SR_ACTION, I_BT_PAIR, i, btd[i].alias, v);
        }
        if (!n) st_add(SR_INFO, I_NONE, 0, bta.discovering ? "Nothing found yet" : "Nothing found", "");
        break;
    }
    case P_WIFI:
        st_add(SR_ACTION, I_RESCAN, 0, "Scan again", nw_n ? "" : "no networks found");
        for (int i = 0; i < nw_n; i++) {
            wifi_t *w = &nw_list[i];
            if (w->inuse) snprintf(v, sizeof v, "✓ connected · %d %%", w->signal);
            else snprintf(v, sizeof v, "%d %% · %s%s", w->signal, w->sec, w->saved ? " · saved" : "");
            st_add(SR_ACTION, I_WIFI_NET, i, w->ssid, v);
        }
        break;
    case P_SAVED:
        if (!nw_nsaved) st_add(SR_INFO, I_NONE, 0, "No saved Wi-Fi networks", "");
        for (int i = 0; i < nw_nsaved; i++) st_add(SR_ACTION, I_SAVED, i, nw_saved[i].ssid, "forget …");
        break;
    case P_SOUND: {
        if (st_vol < 0) snprintf(v, sizeof v, "not available");
        else snprintf(v, sizeof v, "%d %%%s", st_vol, st_muted ? " (off)" : "");
        st_add(SR_VALUE, I_VOL, 0, "Volume", v);
        st_add(SR_VALUE, I_MUTE, 0, "Sound", st_vol < 0 ? "–" : st_muted ? "off" : "on");
        if (st_nsinks > 0) {
            const char *cur = st_sinks[0].name;
            for (int i = 0; i < st_nsinks; i++) if (st_sinks[i].active) { cur = st_sinks[i].name; break; }
            st_add(SR_VALUE, I_SINK, 0, "Output", cur);
        }
        st_add(SR_VALUE, I_SOUNDS, 0, "Lock and unlock sound", sounds_on() ? "on" : "off");
        break;
    }
    case P_LOOK: {
        static const char *const TSTYLE_L[4] = {"glass", "solid", "outline", "minimal"};
        static const char *const TDIG_L[3] = {"always", "★ only", "off"};
        static const char *const STAB_L[3] = {"★", "All", "last used"};
        static const char *const WDIM_L[3] = {"normal", "dark", "darker"};
        st_add(SR_HEAD, I_NONE, 0, "Grid", NULL);
        snprintf(v, sizeof v, "%d%s", grid_cols(), grid_cols() == 5 ? " (default)" : "");
        st_add(SR_VALUE, I_COLS, 0, "Columns", v);
        snprintf(v, sizeof v, "%d%s", grid_rows(), grid_rows() == 2 ? " (default)" : "");
        st_add(SR_VALUE, I_ROWS, 0, "Rows", v);
        st_add(SR_VALUE, I_TSTYLE, 0, "Tile style", TSTYLE_L[tile_style_mode()]);
        st_add(SR_VALUE, I_TLABELS, 0, "Tile labels", tile_labels_mode() ? "selected only" : "always");
        st_add(SR_VALUE, I_TDIGITS, 0, "Key numbers", TDIG_L[tile_digits_mode()]);
        st_add(SR_VALUE, I_SORT, 0, "Sort order", sort_mode() == 0 ? "A–Z" : sort_mode() == 1 ? "most used" : "recently used");
        st_add(SR_VALUE, I_FILL, 0, "Fill empty ★ slots", g_cfg.fill_favorites ? "on" : "off");
        st_add(SR_VALUE, I_STARTTAB, 0, "Start tab", STAB_L[start_tab_mode()]);
        st_add(SR_HEAD, I_NONE, 0, "Theme", NULL);
        st_add(SR_VALUE, I_WALL, 0, "Background", pic_label(g_cfg.wallpaper, b, sizeof b));
        st_add(SR_VALUE, I_WALLDIM, 0, "Background dim", WDIM_L[g_cfg.wall_dim >= 0 && g_cfg.wall_dim <= 2 ? g_cfg.wall_dim : 0]);
        st_add(SR_VALUE, I_LOCKPIC, 0, "Lock screen", !g_cfg.lockpic[0] || !strcmp(g_cfg.lockpic, "auto") ? "default" : pic_label(g_cfg.lockpic, b, sizeof b));
        st_add(SR_VALUE, I_ACCENT, 0, "Accent colour", ACCENTS[accent_idx()].name);
        st_add(SR_HEAD, I_NONE, 0, "Reset", NULL);
        st_add(SR_ACTION, I_RESET_LOOK, 0, "Reset look to defaults …", "");
        break;
    }
    case P_APPS:
        st_add(SR_PAGE, I_PAGE, P_FAVS, "Arrange favourites", "10 slots");
        snprintf(v, sizeof v, "%d categories", g_cat_n);
        st_add(SR_PAGE, I_PAGE, P_TABS, "Tabs & categories", v);
        st_add(SR_PAGE, I_PAGE, P_HIDDEN, "Visibility", "hide and unhide");
        st_add(SR_PAGE, I_PAGE, P_CATS, "Categories", "per app");
        st_add(SR_HEAD, I_NONE, 0, "Reset", NULL);
        st_add(SR_ACTION, I_RESET_PICKS, 0, "Clear learned search", "");
        st_add(SR_ACTION, I_RESET_COUNTS, 0, "Clear usage counters", "");
        break;
    case P_TABS:
        if (g_cat_n < CAT_MAX) st_add(SR_ACTION, I_TAB_ADD, 0, "+ Add category …", "");
        st_add(SR_HEAD, I_NONE, 0, "Categories", NULL);
        for (int c = 0; c < g_cat_n; c++) {
            category_count(c, b, sizeof b);
            const char *vs = g_cat_vis[c] == CAT_VIS_HIDDEN ? "hidden · " : g_cat_vis[c] == CAT_VIS_ALWAYS ? "pinned · " : "";
            snprintf(v, sizeof v, "%s%s", vs, b);
            st_add(SR_PAGE, I_TAB_OPEN, c, g_cat_names[c], v);
        }
        st_add(SR_HEAD, I_NONE, 0, "Reset", NULL);
        st_add(SR_ACTION, I_TAB_RESET, 0, "Reset default tabs …", "");
        break;
    case P_TAB_EDIT: {
        if (st_edit_cat < 0 || st_edit_cat >= g_cat_n) st_edit_cat = 0;
        st_add(SR_ACTION, I_TAB_RENAME, st_edit_cat, "Rename …", g_cat_names[st_edit_cat]);
        static const char *const VIS_L[3] = {"auto", "always", "hidden"};
        st_add(SR_VALUE, I_TAB_VIS, st_edit_cat, "Show in header", VIS_L[g_cat_vis[st_edit_cat] % 3]);
        snprintf(v, sizeof v, "%d of %d", st_edit_cat + 1, g_cat_n);
        st_add(SR_VALUE, I_TAB_POS, st_edit_cat, "Tab position", v);
        category_count(st_edit_cat, v, sizeof v);
        st_add(SR_PAGE, I_PAGE, P_TAB_APPS, "Assign apps", v);
        if (g_cat_n > 1) st_add(SR_ACTION, I_TAB_DEL, st_edit_cat, "Delete category …", "");
        break;
    }
    case P_TAB_APPS:
        if (st_edit_cat < 0 || st_edit_cat >= g_cat_n) st_edit_cat = 0;
        for (int i = 0; i < g_napps; i++) {
            int in = g_apps[i].cat == st_edit_cat;
            snprintf(v, sizeof v, "%s%s", app_hidden(&g_apps[i]) ? "hidden · " : "",
                     in ? "✓ in tab" : cat_name(g_apps[i].cat));
            st_add(SR_VALUE, I_TAB_APP, i, g_apps[i].name, v);
        }
        break;
    case P_FAVS:
        for (int i = 0; i < FAV_SLOTS; i++) {
            int a = app_find(g_cfg.fav[i]);
            char l[16];
            snprintf(l, sizeof l, "Slot %d", (i + 1) % 10);
            st_add(SR_VALUE, I_FAVSLOT, i, l, a >= 0 ? g_apps[a].name : g_cfg.fav[i][0] ? "missing" : "empty");
        }
        break;
    case P_HIDDEN:
        for (int i = 0; i < g_napps; i++)
            st_add(SR_VALUE, I_HIDE, i, g_apps[i].name, app_hidden(&g_apps[i]) ? "hidden" : "visible");
        break;
    case P_CATS:
        for (int i = 0; i < g_napps; i++) st_add(SR_VALUE, I_CAT, i, g_apps[i].name, cat_name(g_apps[i].cat));
        break;
    case P_SYSTEM: {
        if (!sy.ok) sys_refresh();
        char ust[96];
        int run = upd_status(ust, sizeof ust);
        st_add(SR_HEAD, I_NONE, 0, "Software", NULL);
        if (run) snprintf(v, sizeof v, "%s", ust);
        else if (upd_checked) snprintf(v, sizeof v, upd_newer ? "%d available" : "up to date", upd_newer);
        else snprintf(v, sizeof v, "check");
        st_add(SR_PAGE, I_PAGE, P_UPDATES, "Updates", v);
        st_add(SR_HEAD, I_NONE, 0, "Date & time", NULL);
        fmt_now(v, sizeof v);
        st_add(SR_INFO, I_NONE, 0, "Now", v);
        st_add(SR_PAGE, I_PAGE, P_TZ, "Time zone", sy.tz[0] ? sy.tz : "–");
        st_add(SR_VALUE, I_NTP, 0, "Network time (NTP)", sy.ntp < 0 ? "–" : !sy.ntp ? "off" : sy.ntp_sync == 1 ? "on · synced" : "on");
        if (sy.ntp == 0) st_add(SR_PAGE, I_PAGE, P_TIME, "Set the time", "");
        else st_add(SR_INFO, I_NONE, 0, "Set the time", "network time off first");
        st_add(SR_HEAD, I_NONE, 0, "Ports", NULL);
        st_add(SR_VALUE, I_EXT5V, 0, "5 V on the EXT port", sy.ext5v < 0 ? "–" : sy.ext5v ? "on" : "off");
        st_add(SR_VALUE, I_GROVE5V, 0, "5 V on the Grove port", sy.grove5v < 0 ? "–" : sy.grove5v ? "on" : "off");
        st_add(SR_HEAD, I_NONE, 0, "Developer", NULL);
        st_add(SR_VALUE, I_ADB, 0, "ADB over USB", sy.adb_active ? "on" : sy.adb_enabled ? "on · after a restart" : "off");
        st_add(SR_PAGE, I_PAGE, P_ADBINFO, "What is ADB?", "risk");
        st_add(SR_HEAD, I_NONE, 0, "Battery", NULL);
        if (batt_off_pct() > 0) snprintf(v, sizeof v, "at %d %%", batt_off_pct()); else snprintf(v, sizeof v, "never");
        st_add(SR_VALUE, I_BATTOFF, 0, "Power off when empty", v);
        st_add(SR_HEAD, I_NONE, 0, "Device", NULL);
        st_add(SR_ACTION, I_REBOOT, 0, "Restart …", "");
        st_add(SR_ACTION, I_POWEROFF, 0, "Power off …", "");
        break;
    }
    case P_UPDATES: {   // the stock updater's allowlist; APPLaunch itself updates only from APPLaunch
        if (!upd_loaded) upd_load();
        char ust[96];
        int run = upd_status(ust, sizeof ust);
        if (ust[0]) st_add(SR_INFO, I_NONE, 0, run ? "Updating" : "Last run", ust);
        if (upd_checked) snprintf(v, sizeof v, "checked %s", upd_when); else v[0] = 0;
        st_add(SR_ACTION, I_UPD_CHECK, 0, "Check for updates", v);
        if (upd_newer && !run) { snprintf(b, sizeof b, "Update now (%d) …", upd_newer); st_add(SR_ACTION, I_UPD_RUN, 0, b, ""); }
        st_add(SR_HEAD, I_NONE, 0, "Preinstalled apps", NULL);
        if (!upd_n) st_add(SR_INFO, I_NONE, 0, "None found", "updater missing?");
        for (int i = 0; i < upd_n; i++) {
            upd_t *u = &upd[i];
            if (u->state == 2) snprintf(v, sizeof v, "%s → %s", u->have, u->avail);
            else if (u->state == 1) snprintf(v, sizeof v, "%s · up to date", u->have);
            else if (u->state == -1) snprintf(v, sizeof v, "%s · check failed", u->have);
            else snprintf(v, sizeof v, "%s", u->have);
            st_add(SR_INFO, I_NONE, 0, u->repo, v);
        }
        st_add(SR_HEAD, I_NONE, 0, "Launcher", NULL);
        snprintf(b, sizeof b, "Launcher %s", launcher_version);
        if (lch_state == 2) snprintf(v, sizeof v, "→ %s available", lch_avail);
        else if (lch_state == 1) snprintf(v, sizeof v, "up to date");
        else if (lch_state == -1 && upd_checked) snprintf(v, sizeof v, "check failed");
        else snprintf(v, sizeof v, "cardputerzero-launcher");
        st_add(SR_INFO, I_NONE, 0, b, v);
        snprintf(b, sizeof b, "APPLaunch %s", al_version[0] ? al_version : "–");
        st_add(SR_INFO, I_NONE, 0, b, "only from APPLaunch");
        break;
    }
    case P_TIME: {
        static const char *const L[5] = {"Year", "Month", "Day", "Hour", "Minute"};
        int val[5] = {st_tm.tm_year + 1900, st_tm.tm_mon + 1, st_tm.tm_mday, st_tm.tm_hour, st_tm.tm_min};
        for (int i = 0; i < 5; i++) { snprintf(v, sizeof v, i ? "%02d" : "%d", val[i]); st_add(SR_VALUE, I_TSET, i, L[i], v); }
        strftime(v, sizeof v, "%Y-%m-%d %H:%M", &st_tm);
        st_add(SR_ACTION, I_TAPPLY, 0, "Apply …", v);
        break;
    }
    case P_TZ: {
        for (int i = 0; i < NTIMEZONES; i++) {
            int cur = !strcmp(sy.tz, TIMEZONES[i]);
            st_add(SR_ACTION, I_TZ, i, TIMEZONES[i], cur ? "✓ current" : "");
        }
        break;
    }
    case P_ADBINFO: {
        st_para("ADB (Android Debug Bridge) gives a computer on the USB-C2 port a root shell on the CardputerZero. It is meant for development.");
        st_para("ADB is only reachable while the USB switch is set to Slave. In Host mode (USB-A, Ethernet, caps) it is not.");
        struct stat ks;
        char kp[300];
        if (!stat(sys_path("/adb_keys", kp, sizeof kp), &ks))   // root-only file, but its size is visible
            st_para(ks.st_size == 0 ? "The list of allowed computers (/adb_keys) is empty. Whether an unknown computer then gets in without approval has not been checked."
                                    : "/adb_keys lists allowed computers.");
        st_para("Recommendation: keep ADB off and turn it on only when you need it.");
        break;
    }
    case P_INFO: {
        struct utsname u;
        uname(&u);
        st_add(SR_HEAD, I_NONE, 0, "Device", NULL);
        read_line("/proc/device-tree/model", v, sizeof v);
        st_add(SR_INFO, I_NONE, 0, "Model", v[0] ? v : "–");
        st_add(SR_INFO, I_NONE, 0, "Kernel", u.release);
        st_add(SR_INFO, I_NONE, 0, "Launcher", launcher_version);
        char t[64];
        read_line("/sys/class/thermal/thermal_zone0/temp", t, sizeof t);
        snprintf(v, sizeof v, "%.1f °C", atoi(t) / 1000.0);
        st_add(SR_INFO, I_NONE, 0, "CPU temperature", t[0] ? v : "–");
        double up = 0;
        FILE *f = fopen("/proc/uptime", "r");
        if (f) { if (fscanf(f, "%lf", &up) != 1) up = 0; fclose(f); }
        snprintf(v, sizeof v, "%d h %02d min", (int)up / 3600, ((int)up / 60) % 60);
        st_add(SR_INFO, I_NONE, 0, "Uptime", v);
        st_add(SR_HEAD, I_NONE, 0, "Battery", NULL);
        read_battery();
        snprintf(v, sizeof v, "%d %%%s", batt_pct, batt_chg ? " · charging" : "");
        st_add(SR_INFO, I_NONE, 0, "Charge", batt_pct >= 0 ? v : "–");
        const char *bs = !strncmp(batt_status, "Discharging", 11) ? "on battery" : !strncmp(batt_status, "Charging", 8) ? "charging"
                       : !strncmp(batt_status, "Full", 4) ? "full, on USB" : !strncmp(batt_status, "Not charging", 12) ? "on USB, not charging" : batt_status;
        st_add(SR_INFO, I_NONE, 0, "State", bs[0] ? bs : "–");
        if (batt_ua) snprintf(v, sizeof v, "%+ld mA", batt_ua / 1000); else snprintf(v, sizeof v, "–");   // 0 on USB
        st_add(SR_INFO, I_NONE, 0, "Current", v);
        if (batt_ua && batt_uv) snprintf(v, sizeof v, "%.2f W", fabs(batt_ua / 1e6 * batt_uv / 1e6)); else snprintf(v, sizeof v, "–");
        st_add(SR_INFO, I_NONE, 0, "Power", v);
        char psdir[300];
        DIR *d = opendir(sys_path("/sys/class/power_supply", psdir, sizeof psdir));
        struct dirent *e;
        while (d && (e = readdir(d))) {
            if (e->d_name[0] == '.') continue;
            char p[600], x[32];
            snprintf(p, sizeof p, "%s/%s/type", psdir, e->d_name);
            read_line(p, x, sizeof x);
            if (x[0] && strncmp(x, "Battery", 7)) continue;
            snprintf(p, sizeof p, "%s/%s/time_to_empty_now", psdir, e->d_name);
            read_line(p, x, sizeof x);
            long tte = x[0] ? atol(x) : 0;
            snprintf(p, sizeof p, "%s/%s/charge_now", psdir, e->d_name);
            read_line(p, x, sizeof x);
            long cnow = x[0] ? atol(x) : 0;
            snprintf(p, sizeof p, "%s/%s/charge_full", psdir, e->d_name);
            read_line(p, x, sizeof x);
            long cfull = x[0] ? atol(x) : 0;
            int mins = 0;
            if (batt_dis && tte > 60 && tte < 360000) mins = (int)(tte / 60);
            else if (batt_dis && batt_ua < -10000 && cnow > 0) mins = (int)((double)cnow / (-batt_ua) * 60.0 + 0.5);
            else if (batt_chg && batt_ua > 10000 && cfull > cnow) mins = (int)((double)(cfull - cnow) / batt_ua * 60.0 + 0.5);
            if (mins > 0 && mins < 6000) {
                snprintf(v, sizeof v, "~%d h %02d min %s", mins / 60, mins % 60, batt_chg ? "to full" : "left");
                st_add(SR_INFO, I_NONE, 0, "Estimated", v);
            }
            snprintf(p, sizeof p, "%s/%s/voltage_now", psdir, e->d_name);
            read_line(p, x, sizeof x);
            if (x[0]) { snprintf(v, sizeof v, "%.2f V", atol(x) / 1e6); st_add(SR_INFO, I_NONE, 0, "Voltage", v); }
            snprintf(p, sizeof p, "%s/%s/temp", psdir, e->d_name);
            read_line(p, x, sizeof x);
            if (x[0]) { snprintf(v, sizeof v, "%.1f °C", atoi(x) / 10.0); st_add(SR_INFO, I_NONE, 0, "Temperature", v); }
            snprintf(p, sizeof p, "%s/%s/cycle_count", psdir, e->d_name);
            read_line(p, x, sizeof x);
            if (x[0]) st_add(SR_INFO, I_NONE, 0, "Charge cycles", x);
            break;
        }
        if (d) closedir(d);
        st_add(SR_HEAD, I_NONE, 0, "Storage", NULL);
        long tot = 0, avail = 0;
        if ((f = fopen("/proc/meminfo", "r"))) {
            char l[128];
            while (fgets(l, sizeof l, f)) { sscanf(l, "MemTotal: %ld", &tot); sscanf(l, "MemAvailable: %ld", &avail); }
            fclose(f);
        }
        snprintf(v, sizeof v, "%ld of %ld MB free", avail / 1024, tot / 1024);
        st_add(SR_INFO, I_NONE, 0, "Memory", v);
        struct statvfs sv;
        if (!statvfs("/", &sv)) {
            snprintf(v, sizeof v, "%.1f of %.1f GB free", sv.f_bavail * (double)sv.f_frsize / 1e9, sv.f_blocks * (double)sv.f_frsize / 1e9);
            st_add(SR_INFO, I_NONE, 0, "SD card", v);
        }
        long rss = 0;
        if ((f = fopen("/proc/self/status", "r"))) {
            char l[128];
            while (fgets(l, sizeof l, f)) sscanf(l, "VmRSS: %ld", &rss);
            fclose(f);
        }
        snprintf(v, sizeof v, "%.1f MB", rss / 1024.0);
        st_add(SR_INFO, I_NONE, 0, "Launcher uses", v);
        st_add(SR_HEAD, I_NONE, 0, "Network", NULL);
        struct ifaddrs *ifa, *it;
        int any = 0;
        if (!getifaddrs(&ifa)) {
            for (it = ifa; it; it = it->ifa_next) {
                if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET || !strcmp(it->ifa_name, "lo")) continue;
                char ip[INET_ADDRSTRLEN];
                inet_ntop(AF_INET, &((struct sockaddr_in *)it->ifa_addr)->sin_addr, ip, sizeof ip);
                st_add(SR_INFO, I_NONE, 0, it->ifa_name, ip);
                any = 1;
            }
            freeifaddrs(ifa);
        }
        if (!any) st_add(SR_INFO, I_NONE, 0, "IP address", "not connected");
        gethostname(v, sizeof v);
        st_add(SR_INFO, I_NONE, 0, "Name", v);
        struct passwd *pwe = getpwuid(getuid());
        st_add(SR_INFO, I_NONE, 0, "User", pwe ? pwe->pw_name : "–");
        break;
    }
    }
    if (st_sel >= st_n) st_sel = st_n - 1;
    while (st_sel > 0 && st_rows[st_sel].type == SR_HEAD) st_sel--;
    if (st_rows[st_sel].type == SR_HEAD) st_sel++;
}

void bt_agent_show(void)   // BlueZ asks (or stopped asking): show or close the dialog
{
    if (ag.kind == BA_NONE) {
        if (ti_purpose == TI_BTPIN) ti_purpose = TI_NONE;
        if (st_confirm == I_BT_AGENT) st_confirm = 0;
        if (screen_id() == S_SETTINGS) build_settings();
        return;
    }
    if (g_locked) { bt_agent_answer(0, NULL); return; }   // nobody pairs through the lock screen
    last_input = now_ms();
    if (screen_off || dimmed) display_on();
    if (screen_id() != S_SETTINGS) { open_settings(P_MAIN); st_go(P_NET); st_go(P_BT); }
    explicit_bzero(ti_buf, sizeof ti_buf);
    ti_purpose = TI_NONE; st_confirm = 0; st_preview = 0;
    if (ag.kind == BA_PIN || ag.kind == BA_PASSKEY) { ti_purpose = TI_BTPIN; ti_show = 1; }
    else { st_confirm = I_BT_AGENT; st_confirm_sel = 0; st_confirm_opened = now_ms(); }
}

// Called every loop turn: keeps the clock and a running update current on the System pages,
// and the device list on the Bluetooth pages.
int settings_tick(void)
{
    if (screen_id() == S_SETTINGS && !ti_purpose && !st_confirm && (st_page == P_BT || st_page == P_BTSCAN)) {
        static long long next;
        long long now = now_ms();
        if (now < next) return 0;
        next = now + 1500;
        bt_refresh();
        bt_ts = now;
        build_settings();
        return 1;
    }
    if (screen_id() != S_SETTINGS || ti_purpose || st_confirm || (st_page != P_SYSTEM && st_page != P_UPDATES)) return 0;
    static int last_min = -1, was_running;
    static long long last_mt;
    int rebuild = 0;
    time_t t = time(NULL);
    int m = localtime(&t)->tm_min;
    if (st_page == P_SYSTEM && m != last_min) { last_min = m; rebuild = 1; }
    char p[300];
    struct stat stt;
    if (!stat(sys_path("/var/lib/applaunch-updater/apps-status", p, sizeof p), &stt)) {
        long long mt = stt.st_mtim.tv_sec * 1000000000LL + stt.st_mtim.tv_nsec;
        if (mt != last_mt) {
            last_mt = mt; rebuild = 1;
            char ust[96];
            int run = upd_status(ust, sizeof ust);
            if (was_running && !run) {
                if (upd_loaded) upd_load();   // versions changed
                if (apps_reload_if_changed()) build_view();
            }
            was_running = run;
        }
    }
    if (rebuild) build_settings();
    return rebuild;
}

void open_settings(int page)
{
    screen_reset();   // the settings sit right on the grid
    screen_push(S_SETTINGS);
    screen_top()->page = page;
    st_page = page; st_sel = 0; st_top = 0; st_confirm = 0; st_preview = 0;
    build_settings();
    if (page == P_MAIN) settings_preload_start();
}

void st_go(int page)
{
    if (page == P_SOUND) st_ensure_sound(0);
    else if (page == P_LOOK) st_ensure_pics();
    else if (page == P_NET) st_ensure_net(0);
    else if (page == P_BT || page == P_BTSCAN) st_ensure_bt(page, 0);
    else if (page == P_WIFI) { st_loading(P_WIFI, "Scanning Wi-Fi …"); nm_scan(1); }
    else if (page == P_SAVED) { st_loading(P_SAVED, "Loading saved networks …"); nm_load_saved(); }
    else if (page == P_SYSTEM) st_ensure_sys(0);
    else if (page == P_UPDATES && !upd_loaded) { st_loading(P_UPDATES, "Loading updates …"); upd_load(); }
    else if (page == P_TIME) { time_t t = time(NULL); localtime_r(&t, &st_tm); st_tm.tm_sec = 0; }
    screen_t *s = screen_top();   // where to come back to
    s->sel = st_sel; s->row = st_rows[st_sel].id * 1000 + st_rows[st_sel].arg;
    screen_push(S_SETTINGS);
    screen_top()->page = page;
    st_page = page; st_sel = 0; st_top = 0;
    build_settings();
}

int st_back(void)   // 0 when leaving the settings
{
    if (screen_id() != S_SETTINGS || screen_under() != S_SETTINGS) return 0;
    if (st_page == P_BTSCAN && bta.discovering) bt_simple(bta.path, "org.bluez.Adapter1", "StopDiscovery", NULL, NULL);
    screen_pop();
    screen_t *s = screen_top();
    st_page = s->page; st_sel = s->sel; st_top = 0;
    build_settings();
    // the list may have changed meanwhile (Bluetooth devices): find the same row again
    for (int i = 0; i < st_n; i++)
        if (st_rows[i].type != SR_HEAD && st_rows[i].id * 1000 + st_rows[i].arg == s->row) { st_sel = i; break; }
    if (st_sel >= 7) st_top = st_sel - 6;
    return 1;
}

// cycle through a list of ints
static int step_in(const int *opts, int n, int cur, int dir)
{
    int i = 0;
    while (i < n && opts[i] != cur) i++;
    if (i == n) i = 0;
    i += dir;
    if (i < 0) i = 0;
    if (i >= n) i = n - 1;
    return opts[i];
}

static void st_change(srow_t *r, int dir)
{
    switch (r->id) {
    case I_BRIGHT: {
        int b = user_brightness() + dir * 10;
        if (b < 10) b = 10;
        if (b > 100) b = 100;
        bl_write(b);
        g_cfg.brightness = user_bl = b;
        break;
    }
    case I_DARK: {
        static const int o[] = {15, 30, 60, 120, 300, 600, 0};
        int cur = g_cfg.dark_time >= 0 ? g_cfg.dark_time : g_al_dark_time >= 0 ? g_al_dark_time : 60;
        g_cfg.dark_time = step_in(o, 7, cur, dir);
        dark_ms = g_cfg.dark_time * 1000LL;
        break;
    }
    case I_DIMT: {
        static const int o[] = {5, 10, 20, 30, 60, 120};
        g_cfg.dim_time = step_in(o, 6, g_cfg.dim_time >= 0 ? g_cfg.dim_time : 20, dir);
        dim_ms = g_cfg.dim_time * 1000LL;
        break;
    }
    case I_LOCKMODE: {
        static const char *const k[3] = {"auto", "manual", "off"};
        int i = 0;
        while (i < 3 && strcmp(g_cfg.lock[0] ? g_cfg.lock : "auto", k[i])) i++;
        i = (i + 3 + dir) % 3;
        snprintf(g_cfg.lock, sizeof g_cfg.lock, "%s", k[i]);
        break;
    }
    case I_OFFT: {
        static const int o[] = {5, 10, 15, 30, 60};
        g_cfg.off_time = step_in(o, 5, lock_off_ms() / 1000, dir);
        break;
    }
    case I_VOL: {
        int muted = 0;
        int v = vol_change(dir * 10, &muted);
        if (v < 0) show_toast("Volume not available (wpctl)");
        else {
            g_audio_muted = muted;
            st_cache_sound(v, muted);
            if (sounds_on()) play_sound("select.mp3");   // hear the new level right away
        }
        build_settings();
        return;
    }
    case I_MUTE: {
        int muted = 0;
        int v = vol_toggle_mute(&muted);
        if (v >= 0) { g_audio_muted = muted; st_cache_sound(v, muted); }
        build_settings();
        return;
    }
    case I_SINK: {
        if (st_nsinks < 2) { show_toast("Only one audio output"); return; }
        int cur = 0;
        for (int i = 0; i < st_nsinks; i++) if (st_sinks[i].active) { cur = i; break; }
        int nxt = (cur + st_nsinks + dir) % st_nsinks;
        if (vol_set_sink(st_sinks[nxt].id)) show_toast("Cannot switch audio output");
        else {
            char m[96];
            snprintf(m, sizeof m, "Output: %.60s", st_sinks[nxt].name);
            show_toast(m);
            for (int i = 0; i < st_nsinks; i++) st_sinks[i].active = (i == nxt);
            st_sound_ts = now_ms();
        }
        build_settings();
        return;
    }
    case I_SOUNDS: g_cfg.sounds = !sounds_on(); break;
    case I_WIFI_ON:
        if (nw_info.wifi_on) { st_confirm = I_WIFI_ON; st_confirm_sel = 0; st_confirm_opened = now_ms(); return; }
        st_run(I_WIFI_ON);
        return;
    case I_BT_POWER: case I_BT_DISC:   // radio: ask first, both ways
        st_confirm = r->id; st_confirm_sel = 0; st_confirm_opened = now_ms();
        return;
    case I_BT_NAMED: g_cfg.bt_named_only = !bt_named_only(); break;
    case I_BATTOFF: { static const int o[] = {0, 2, 3, 5, 8, 10}; g_cfg.batt_off = step_in(o, 6, batt_off_pct(), dir); break; }
    case I_NTP: case I_EXT5V: case I_GROVE5V: case I_ADB:   // ask first, both ways
        if ((r->id == I_EXT5V && sy.ext5v < 0) || (r->id == I_GROVE5V && sy.grove5v < 0) || (r->id == I_NTP && sy.ntp < 0)) {
            show_toast("Not available"); return;
        }
        st_confirm = r->id; st_confirm_sel = 0; st_confirm_opened = now_ms();
        return;
    case I_TSET: {
        struct tm t = st_tm;
        switch (r->arg) {
        case 0: t.tm_year += dir; if (t.tm_year < 124) t.tm_year = 124; if (t.tm_year > 199) t.tm_year = 199; break;
        case 1: t.tm_mon = (t.tm_mon + 12 + dir) % 12; break;
        case 2: t.tm_mday += dir; break;
        case 3: t.tm_hour = (t.tm_hour + 24 + dir) % 24; break;
        case 4: t.tm_min = (t.tm_min + 60 + dir) % 60; break;
        }
        if (r->arg == 2) {   // days wrap within the month
            static const int ml[12] = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
            int y = t.tm_year + 1900, n = ml[t.tm_mon] - (t.tm_mon == 1 && !(y % 4 == 0 && (y % 100 || y % 400 == 0)));
            if (t.tm_mday < 1) t.tm_mday = n;
            if (t.tm_mday > n) t.tm_mday = 1;
        }
        t.tm_isdst = -1;
        time_t tt = mktime(&t);   // normalises 31 February and the like
        localtime_r(&tt, &st_tm);
        build_settings();
        return;
    }
    case I_BLOFF: snprintf(g_cfg.backlight_off, sizeof g_cfg.backlight_off, "%s", strcmp(g_cfg.backlight_off, "min") ? "min" : "pwm0"); break;
    case I_WALL: case I_LOCKPIC: {
        // options: auto (APPLaunch's lock screen picture), the pictures in ~/Pictures/Sperrbilder, none
        char *cur = r->id == I_WALL ? g_cfg.wallpaper : g_cfg.lockpic;
        int n = st_npics + (r->id == I_WALL ? 2 : 1), i = 0;
        if (cur[0] && strcmp(cur, "auto")) {
            if (!strcmp(cur, "none")) i = n - 1;
            else for (int k = 0; k < st_npics; k++) if (!strcmp(cur, st_pics[k])) i = k + 1;
        }
        i = (i + n + dir) % n;
        if (i == 0) snprintf(cur, 256, "auto");
        else if (r->id == I_WALL && i == n - 1) snprintf(cur, 256, "none");
        else snprintf(cur, 256, "%s", st_pics[i - 1]);
        if (r->id == I_WALL) wall_load(g_cfg.wallpaper, g_cfg.accent);   // live: the background shows behind
        else lock_load(g_cfg.lockpic);
        break;
    }
    case I_ACCENT: {
        int i = (accent_idx() + NACCENTS + dir) % NACCENTS;
        snprintf(g_cfg.accent, sizeof g_cfg.accent, "%s", ACCENTS[i].hex);
        wall_set_accent(g_cfg.accent);   // instant: uses cached auto accent, no PNG reload
        break;
    }
    case I_WALLDIM: {
        int d = (g_cfg.wall_dim + 3 + dir) % 3;
        g_cfg.wall_dim = d;
        wall_set_dim(d);
        break;
    }
    case I_COLS: {
        static const int o[] = {2, 3, 4, 5, 6};
        int c = step_in(o, 5, grid_cols(), dir);
        g_cfg.grid_cols = c == 5 ? 0 : c;
        break;
    }
    case I_ROWS: {
        static const int o[] = {1, 2, 3};
        int rw = step_in(o, 3, grid_rows(), dir);
        g_cfg.grid_rows = rw == 2 ? 0 : rw;
        break;
    }
    case I_TSTYLE: {
        static const char *const k[4] = {"glass", "solid", "outline", "minimal"};
        int i = (tile_style_mode() + 4 + dir) % 4;
        snprintf(g_cfg.tile_style, sizeof g_cfg.tile_style, "%s", i == 0 ? "" : k[i]);
        break;
    }
    case I_TLABELS: {
        int i = (tile_labels_mode() + 2 + dir) % 2;
        snprintf(g_cfg.tile_labels, sizeof g_cfg.tile_labels, "%s", i ? "selected" : "");
        break;
    }
    case I_TDIGITS: {
        static const char *const k[3] = {"", "fav", "off"};
        int i = (tile_digits_mode() + 3 + dir) % 3;
        snprintf(g_cfg.tile_digits, sizeof g_cfg.tile_digits, "%s", k[i]);
        break;
    }
    case I_STARTTAB: {
        static const char *const k[3] = {"", "all", "last"};
        int i = (start_tab_mode() + 3 + dir) % 3;
        snprintf(g_cfg.start_tab, sizeof g_cfg.start_tab, "%s", k[i]);
        break;
    }
    case I_SORT: snprintf(g_cfg.sort, sizeof g_cfg.sort, "%s", SORT_KEY[(sort_mode() + 3 + dir) % 3]); break;
    case I_FILL: g_cfg.fill_favorites = !g_cfg.fill_favorites; break;
    case I_FAVSLOT: {   // move the app one slot left/right (swap)
        int to = r->arg + dir;
        if (to < 0 || to >= FAV_SLOTS) return;
        char t[64];
        memcpy(t, g_cfg.fav[to], 64); memcpy(g_cfg.fav[to], g_cfg.fav[r->arg], 64); memcpy(g_cfg.fav[r->arg], t, 64);
        st_sel += dir;
        break;
    }
    case I_HIDE: app_toggle_hidden(&g_apps[r->arg]); break;
    case I_CAT: cfg_set_cat(&g_apps[r->arg], g_apps[r->arg].cat + dir); break;
    case I_TAB_VIS:
        if (r->arg >= 0 && r->arg < g_cat_n) g_cat_vis[r->arg] = (unsigned char)((g_cat_vis[r->arg] + 3 + dir) % 3);
        break;
    case I_TAB_POS: {
        int to = st_edit_cat + dir;
        if (to < 0 || to >= g_cat_n) return;
        if (tab == st_edit_cat + 2) tab = to + 2;
        else if (tab == to + 2) tab = st_edit_cat + 2;
        cat_move(st_edit_cat, dir);
        st_edit_cat = to;
        break;
    }
    case I_TAB_APP: {
        app_t *a = &g_apps[r->arg];
        if (a->cat == st_edit_cat) {
            int fb = a->cat_default != st_edit_cat && a->cat_default >= 0 && a->cat_default < g_cat_n ? a->cat_default
                   : (st_edit_cat + 1) % g_cat_n;
            a->cat = fb;
        } else {
            a->cat = st_edit_cat;
        }
        break;
    }
    default: return;
    }
    build_view();
    cfg_save();
    build_settings();
}

void st_busy(const char *what)   // show what is happening while a command runs
{
    if (!fb_mem) return;
    render(now_ms());
    gfx_rrect(60, 64, 200, 40, 10, C_HEAD);
    gfx_rrect_stroke(60, 64, 200, 40, 10, 1.5f, C_ACCENT);
    gfx_text_center(F_BOLD, 160, 89, what, C_TEXT);
    fb_present();
}

void st_loading(int page, const char *what)   // instant target-page loading screen before uncached fetch
{
    if (!fb_mem) return;
    if (g_has_wall) wall_blit(); else gfx_clear(C_BG);
    draw_header();
    if (g_has_wall) gfx_rect_a(0, HEAD_H, SCR_W, SCR_H - HEAD_H - HINT_H, C_BG, 200);
    char title[96];
    snprintf(title, sizeof title, "Settings › %s", page >= 0 && page < P_N ? PAGE_TITLE[page] : "");
    gfx_text_fit(F_BOLD, 8, 33, title, 300, C_ACCENT);
    gfx_rrect(56, 68, 208, 36, 9, C_HEAD);
    gfx_rrect_stroke(56, 68, 208, 36, 9, 1.5f, C_ACCENT);
    gfx_text_center(F_BOLD, 160, 91, what, C_TEXT);
    draw_hints(NULL, NULL, NULL, NULL, NULL, NULL, "Loading …");
    fb_present();
}

static void wifi_connect(const char *ssid_in, const char *pw, int hidden)
{
    char msg[160], ssid[64];
    snprintf(ssid, sizeof ssid, "%s", ssid_in);   // may point at ti_ssid, which is reused below
    st_busy("Connecting …");
    int rc = nm_connect(ssid, pw, hidden, msg, sizeof msg);
    show_toast(msg);
    if (rc == 2) {   // (wrong) password needed: ask (again)
        ti_purpose = hidden ? TI_HPW : TI_PW;
        snprintf(ti_ssid, sizeof ti_ssid, "%s", ssid);
        ti_buf[0] = 0; ti_show = 0;
    }
    st_ensure_net(1);
    nm_scan(0);
    build_settings();
}

static void st_run(int id)   // actions after confirmation (or without one)
{
    char out[1024];
    switch (id) {
    case I_WIFI_ON: {
        const char *a[] = {"radio", "wifi", nw_info.wifi_on ? "off" : "on", NULL};
        if (nm_run(a, out, sizeof out, 10000)) show_toast("Wi-Fi switch denied (polkit?)");
        st_ensure_net(1); build_settings(); break;
    }
    case I_DISCONNECT: {
        const char *a[] = {"dev", "disconnect", "wlan0", NULL};
        st_busy("Disconnecting …");
        show_toast(nm_run(a, out, sizeof out, 15000) ? "Disconnect failed" : "Wi-Fi disconnected");
        st_ensure_net(1); build_settings(); break;
    }
    case I_SAVED: {
        const char *a[] = {"con", "delete", "uuid", nw_saved[st_confirm_arg].uuid, NULL};
        show_toast(nm_run(a, out, sizeof out, 10000) ? "Forget failed" : "Network forgotten");
        nm_load_saved();
        build_settings(); break;
    }
    case I_ETH: {
        const char *a[] = {"--wait", "10", "dev", "disconnect", "eth0", NULL};
        st_busy("Disconnecting …");
        show_toast(nm_run(a, out, sizeof out, 15000) ? "Ethernet: error" : "Ethernet disconnected");
        st_ensure_net(1); build_settings(); break;
    }
    case I_LOCKNOW: lock_now(); break;
    case I_EXT5V: case I_GROVE5V: {
        int on = id == I_EXT5V ? sy.ext5v : sy.grove5v;
        if (led_set(id == I_EXT5V ? "ext_5v_out" : "grove_5v_out", !on)) show_toast("Not allowed (gpio group?)");
        else show_toast(id == I_EXT5V ? (on ? "EXT 5 V off" : "EXT 5 V on") : (on ? "Grove 5 V off" : "Grove 5 V on"));
        st_ensure_sys(1); build_settings(); break;
    }
    case I_NTP: su_start(sy.ntp ? SU_NTP_OFF : SU_NTP_ON); sy_ts = now_ms(); break;
    case I_BT_POWER:
        if (!bta.powered && bta.blocked == 1) {   // soft block: lift it first, as APPLaunch does
            const char *ra[] = {"unblock", "bluetooth", NULL};
            if (getenv("LAUNCHER_FAKEBIN")) sys_run("rfkill", ra, out, sizeof out, 5000);
            else { char *av[] = {"/usr/sbin/rfkill", "unblock", "bluetooth", NULL}; run_cmd(av, NULL, out, sizeof out, 5000); }
        }
        if (bta.blocked == 2) { show_toast("Bluetooth blocked by a switch"); break; }
        if (!bt_set("Powered", !bta.powered)) show_toast(bta.powered ? "Bluetooth off" : "Bluetooth on");
        st_ensure_bt(st_page, 1); build_settings(); break;
    case I_BT_DISC:
        if (!bta.discoverable) bt_agent_register();   // phones may pair right away
        if (!bt_set("Discoverable", !bta.discoverable)) show_toast(bta.discoverable ? "Not visible" : "Visible to others");
        st_ensure_bt(st_page, 1); build_settings(); break;
    case I_BT_RESET:
        st_busy("Restarting Bluetooth …");
        bt_set("Powered", 0); usleep(800000); bt_set("Powered", 1);
        show_toast("Bluetooth restarted");
        st_ensure_bt(st_page, 1); build_settings(); break;
    case I_BT_DEV: {
        int i = bt_sel();
        if (i < 0) break;
        if (btd[i].connected) {
            if (!bt_simple(btd[i].path, "org.bluez.Device1", "Disconnect", NULL, NULL)) show_toast("Disconnected");
        } else if (!bt_async(btd[i].path, "Connect", "Connect", 35000000ULL)) show_toast("Connecting …");
        st_ensure_bt(st_page, 1); build_settings(); break;
    }
    case I_BT_REMOVE: {
        int i = bt_sel();
        if (i < 0) break;
        if (!bt_simple(bta.path, "org.bluez.Adapter1", "RemoveDevice", "o", btd[i].path)) show_toast("Device removed");
        st_ensure_bt(st_page, 1); build_settings(); break;
    }
    case I_BT_SCAN:
        if (!bt_simple(bta.path, "org.bluez.Adapter1", "StartDiscovery", NULL, NULL)) st_go(P_BTSCAN);
        break;
    case I_BT_PAIR: {
        int i = bt_sel();
        if (i < 0) break;
        if (bt_agent_register()) { show_toast("Pairing agent not available"); break; }
        if (!bt_async(btd[i].path, "Pair", "Pair", 90000000ULL)) show_toast("Pairing …");
        build_settings(); break;
    }
    case I_BT_AGENT: bt_agent_answer(1, NULL); break;
    case I_ADB: su_start(sy.adb_active || sy.adb_enabled ? SU_ADB_OFF : SU_ADB_ON); sy_ts = now_ms(); break;
    case I_TAPPLY: su_start(SU_SETTIME); sy_ts = now_ms(); break;
    case I_TZ:
        if (st_confirm_arg >= 0 && st_confirm_arg < NTIMEZONES) {
            snprintf(st_tz_pick, sizeof st_tz_pick, "%s", TIMEZONES[st_confirm_arg]);
            su_start(SU_SETTZ);
            sy_ts = now_ms();
        }
        break;
    case I_UPD_CHECK: upd_check(); build_settings(); break;
    case I_UPD_RUN: {   // polkit lets members of "sudo" start this unit without a password
        const char *a[] = {"start", "--no-block", "applaunch-apps-updater.service", NULL};
        if (sys_run("systemctl", a, out, sizeof out, 20000)) show_toast("Not allowed to start the updater");
        else show_toast("Updating in the background");
        upd_checked = 0; upd_newer = 0;
        build_settings(); break;
    }
    case I_REBOOT: case I_POWEROFF: {   // logind allows this to the active local session
        const char *a[] = {id == I_REBOOT ? "reboot" : "poweroff", NULL};
        st_busy(id == I_REBOOT ? "Restarting …" : "Powering off …");
        if (sys_run("systemctl", a, out, sizeof out, 20000)) show_toast(id == I_REBOOT ? "Restart not allowed" : "Power off not allowed");
        break;
    }
    case I_HELP: help_page = 0; screen_push(S_HELP); break;
    case I_OLD: { int a = app_find("applaunch-settings"); if (a >= 0) launch(a); else show_toast("Old launcher not found"); break; }
    case I_RESET_PICKS: picks_clear(); cfg_save(); show_toast("Learned search cleared"); break;
    case I_RESET_COUNTS:
        for (int i = 0; i < g_napps; i++) { g_apps[i].count = 0; g_apps[i].last_used = 0; }
        cfg_save(); build_view(); show_toast("Usage counters cleared"); break;
    case I_RESET_LOOK:
        g_cfg.grid_cols = 0; g_cfg.grid_rows = 0;
        g_cfg.tile_style[0] = 0; g_cfg.tile_labels[0] = 0; g_cfg.tile_digits[0] = 0;
        g_cfg.start_tab[0] = 0; g_cfg.wall_dim = 0;
        g_cfg.accent[0] = 0; snprintf(g_cfg.wallpaper, sizeof g_cfg.wallpaper, "auto");
        snprintf(g_cfg.lockpic, sizeof g_cfg.lockpic, "auto");
        g_cfg.fill_favorites = 1; snprintf(g_cfg.sort, sizeof g_cfg.sort, "az");
        wall_load(g_cfg.wallpaper, g_cfg.accent);
        wall_set_dim(0);
        lock_load(g_cfg.lockpic);
        cfg_save(); build_view(); build_settings();
        show_toast("Look reset to defaults");
        break;
    case I_TAB_DEL:
        if (!cat_delete(st_edit_cat)) {
            if (tab == st_edit_cat + 2) tab = TAB_ALL;
            else if (tab > st_edit_cat + 2) tab--;
            build_view(); cfg_save();
            show_toast("Category deleted");
            st_back();
        }
        break;
    case I_TAB_RESET:
        g_cfg.last_tab = tab = TAB_FAV;
        cat_reset_defaults();
        build_view(); build_settings();
        show_toast("Default tabs restored");
        break;
    }
}

static const char *confirm_text(int id)
{
    switch (id) {
    case I_WIFI_ON: return "Turn Wi-Fi off?\nConnections (SSH too) drop.";
    case I_DISCONNECT: snprintf(st_confirm_buf, sizeof st_confirm_buf, "Disconnect Wi-Fi?\n%s", nw_info.conn); return st_confirm_buf;
    case I_SAVED: snprintf(st_confirm_buf, sizeof st_confirm_buf, "Forget network?\n%s", nw_saved[st_confirm_arg].ssid); return st_confirm_buf;
    case I_ETH: return "Disconnect Ethernet?";
    case I_RESET_PICKS: return "Clear learned search?";
    case I_RESET_COUNTS: return "Clear usage counters?\n“Recently used” restarts too.";
    case I_RESET_LOOK: return "Reset look to defaults?\n5 × 2 grid, glass tiles, default theme.";
    case I_TAB_DEL: snprintf(st_confirm_buf, sizeof st_confirm_buf, "Delete “%s”?\nApps move to another category.", cat_name(st_edit_cat)); return st_confirm_buf;
    case I_TAB_RESET: return "Reset tabs to defaults?\nRestores Radio, Tools, Games, System.";
    case I_NTP: return sy.ntp ? "Turn network time off?\nThen set it by hand · sudo password" : "Turn network time on?\nNeeds the sudo password.";
    case I_EXT5V: return sy.ext5v ? "Turn off 5 V on the EXT port?\nA connected cap loses power." : "Turn on 5 V on the EXT port?\nOnly with a matching cap or device.";
    case I_GROVE5V: return sy.grove5v ? "Turn off 5 V on the Grove port?\nA Grove device loses power." : "Turn on 5 V on the Grove port?\nOnly with a matching Grove device.";
    case I_UPD_RUN: snprintf(st_confirm_buf, sizeof st_confirm_buf, "Update %d app%s?\nRuns in the background, takes minutes.", upd_newer, upd_newer == 1 ? "" : "s"); return st_confirm_buf;
    case I_BT_POWER: return bta.powered ? "Turn Bluetooth off?\nConnected devices disconnect." : "Turn Bluetooth on?";
    case I_BT_DISC: return bta.discoverable ? "Make it invisible?" : "Make it visible to others?\nOther devices can find it.";
    case I_BT_RESET: return "Restart Bluetooth?\nConnected devices drop briefly.";
    case I_BT_SCAN: return "Search for devices?\nThe CardputerZero transmits.";
    case I_BT_DEV: case I_BT_REMOVE: case I_BT_PAIR: {
        int i = bt_sel();
        const char *n = i >= 0 ? btd[i].alias : "device";
        if (id == I_BT_REMOVE) snprintf(st_confirm_buf, sizeof st_confirm_buf, "Remove %s?\nPair again to use it.", n);
        else if (id == I_BT_PAIR) snprintf(st_confirm_buf, sizeof st_confirm_buf, "Pair with %s?", n);
        else snprintf(st_confirm_buf, sizeof st_confirm_buf, i >= 0 && btd[i].connected ? "Disconnect %s?" : "Connect to %s?", n);
        return st_confirm_buf;
    }
    case I_BT_AGENT:
        if (ag.kind == BA_CONFIRM) snprintf(st_confirm_buf, sizeof st_confirm_buf, "Confirm code %06u?\n%s · same code there?", ag.passkey, ag.dev);
        else if (ag.kind == BA_AUTH) snprintf(st_confirm_buf, sizeof st_confirm_buf, "Let %s pair?\nThe device asks to pair.", ag.dev);
        else snprintf(st_confirm_buf, sizeof st_confirm_buf, "Allow a service for %s?", ag.dev);
        return st_confirm_buf;
    case I_ADB: return sy.adb_active || sy.adb_enabled ? "Turn ADB off?\nNeeds the sudo password." : "Turn ADB on?\nRoot shell over USB-C2 · sudo password";
    case I_REBOOT: return "Restart?\nRunning apps are closed.";
    case I_POWEROFF: return "Power off?\nRunning apps are closed.";
    case I_TAPPLY: strftime(st_confirm_buf, sizeof st_confirm_buf, "Set the time to %Y-%m-%d %H:%M?\nNeeds the sudo password.", &st_tm); return st_confirm_buf;
    case I_TZ:
        snprintf(st_confirm_buf, sizeof st_confirm_buf, "Set time zone to %s?\nNeeds the sudo password.",
                 st_confirm_arg >= 0 && st_confirm_arg < NTIMEZONES ? TIMEZONES[st_confirm_arg] : "");
        return st_confirm_buf;
    }
    return "";
}

void key_settings(int code, int repeat)
{
    if (st_preview) { st_preview = 0; return; }   // any key closes the picture preview
    if (ti_purpose) {   // text entry
        size_t n = strlen(ti_buf);
        if (code == KEY_ESC) {
            if (ti_purpose == TI_BTPIN) bt_agent_answer(0, NULL);
            explicit_bzero(ti_buf, sizeof ti_buf); ti_purpose = TI_NONE; su_pending = SU_NONE; return;
        }
        if (code == KEY_TAB) { ti_show = !ti_show; return; }
        if (code == KEY_BACKSPACE) { if (n) ti_buf[n - 1] = 0; return; }
        if (code == KEY_ENTER || code == KEY_KPENTER || code == KEY_OK) {
            if (repeat) return;
            int p = ti_purpose;
            ti_purpose = TI_NONE;
            if (p == TI_HSSID) {
                if (!n) return;
                snprintf(ti_ssid, sizeof ti_ssid, "%s", ti_buf);
                explicit_bzero(ti_buf, sizeof ti_buf);
                ti_purpose = TI_HPW; ti_show = 0;   // next: its password (empty = open network)
                return;
            }
            char pw[64];
            snprintf(pw, sizeof pw, "%s", ti_buf);
            explicit_bzero(ti_buf, sizeof ti_buf);
            if (p == TI_BTNAME) {
                if (n && bta.ok && !bt_set_alias(pw)) { st_ensure_bt(st_page, 1); build_settings(); }
                return;
            }
            if (p == TI_CAT_ADD) {
                int idx = cat_add(pw);
                if (idx < 0) show_toast("Name empty, duplicate or limit reached");
                else {
                    cfg_save();
                    st_edit_cat = idx;
                    build_settings();
                    st_go(P_TAB_EDIT);
                    show_toast("Category added · assign apps");
                }
                return;
            }
            if (p == TI_CAT_RENAME) {
                if (cat_rename(st_edit_cat, pw)) show_toast("Name empty or already used");
                else { cfg_save(); build_view(); build_settings(); show_toast("Category renamed"); }
                return;
            }
            if (p == TI_BTPIN) { bt_agent_answer(1, pw); explicit_bzero(pw, sizeof pw); return; }
            if (p == TI_SUDO) {
                if (pw[0]) su_exec(pw); else ti_purpose = TI_SUDO;
                explicit_bzero(pw, sizeof pw);
                return;
            }
            wifi_connect(ti_ssid, pw[0] ? pw : NULL, p == TI_HPW);
            explicit_bzero(pw, sizeof pw);
            return;
        }
        int ch = key_char_shift(code, g_shift);
        size_t maxn = (ti_purpose == TI_CAT_ADD || ti_purpose == TI_CAT_RENAME) ? 16 : sizeof ti_buf - 1;
        if (ch && n < maxn && (ch != ' ' || ti_purpose == TI_HSSID || n)) {
            ti_buf[n] = (char)ch; ti_buf[n + 1] = 0;
        }
        return;
    }
    if (st_confirm) {
        if (code == KEY_ESC) { if (st_confirm == I_BT_AGENT) bt_agent_answer(0, NULL); st_confirm = 0; }
        else if (code == KEY_Z || code == KEY_LEFT) st_confirm_sel = 0;
        else if (code == KEY_C || code == KEY_RIGHT) st_confirm_sel = 1;
        else if ((code == KEY_ENTER || code == KEY_KPENTER || code == KEY_OK) && !repeat && now_ms() - st_confirm_opened > 400) {
            int id = st_confirm;
            st_confirm = 0;
            if (st_confirm_sel) st_run(id);
            else if (id == I_BT_AGENT) bt_agent_answer(0, NULL);
        }
        return;
    }
    srow_t *r = &st_rows[st_sel];
    switch (code) {
    case KEY_ESC: if (!st_back()) { screen_pop(); build_view(); } return;
    case KEY_F: case KEY_UP:
        for (int i = st_sel - 1; i >= 0; i--) if (st_rows[i].type != SR_HEAD) { st_sel = i; break; }
        break;
    case KEY_X: case KEY_DOWN:
        for (int i = st_sel + 1; i < st_n; i++) if (st_rows[i].type != SR_HEAD) { st_sel = i; break; }
        break;
    case KEY_PAGEUP: for (int k = 0; k < 6; k++) key_settings(KEY_UP, 0); return;
    case KEY_PAGEDOWN: for (int k = 0; k < 6; k++) key_settings(KEY_DOWN, 0); return;
    case KEY_Z: case KEY_LEFT: if (r->type == SR_VALUE) st_change(r, -1); break;
    case KEY_C: case KEY_RIGHT: if (r->type == SR_VALUE) st_change(r, 1); break;
    case KEY_BACKSPACE:
        if (r->id == I_BT_DEV && !repeat) {
            snprintf(bt_sel_path, sizeof bt_sel_path, "%s", btd[r->arg].path);
            st_confirm = I_BT_REMOVE; st_confirm_sel = 0; st_confirm_opened = now_ms();
            break;
        }
        if (r->id == I_FAVSLOT && !repeat) { g_cfg.fav[r->arg][0] = 0; cfg_save(); build_view(); build_settings(); }
        break;
    case KEY_ENTER: case KEY_KPENTER: case KEY_OK:
        if (repeat) break;
        if (r->id == I_TAB_OPEN) { st_edit_cat = r->arg; st_go(P_TAB_EDIT); }
        else if (r->type == SR_PAGE) st_go(r->arg);
        else if (r->id == I_TAB_ADD) { ti_purpose = TI_CAT_ADD; ti_buf[0] = 0; ti_show = 1; }
        else if (r->id == I_TAB_RENAME) { ti_purpose = TI_CAT_RENAME; snprintf(ti_buf, sizeof ti_buf, "%s", cat_name(st_edit_cat)); ti_show = 1; }
        else if (r->id == I_WIFI_NET) {
            wifi_t *w = &nw_list[r->arg];
            if (w->inuse) show_toast("Already connected");
            else if (w->saved || !strcmp(w->sec, "open")) wifi_connect(w->ssid, NULL, 0);
            else { ti_purpose = TI_PW; snprintf(ti_ssid, sizeof ti_ssid, "%s", w->ssid); ti_buf[0] = 0; ti_show = 0; }
        } else if (r->id == I_RESCAN) { st_busy("Scanning Wi-Fi …"); nm_scan(1); build_settings(); }
        else if (r->id == I_HIDDEN_JOIN) { ti_purpose = TI_HSSID; ti_buf[0] = 0; ti_show = 1; }
        else if (r->id == I_BT_NAME) { ti_purpose = TI_BTNAME; snprintf(ti_buf, sizeof ti_buf, "%s", bta.alias); ti_show = 1; }
        else if (r->id == I_BT_RESCAN) {
            bt_simple(bta.path, "org.bluez.Adapter1", bta.discovering ? "StopDiscovery" : "StartDiscovery", NULL, NULL);
            st_ensure_bt(st_page, 1); build_settings();
        }
        else if (r->id == I_ETH && r->arg != 1) {
            char out[512];
            const char *a[] = {"--wait", "10", "dev", "connect", "eth0", NULL};
            st_busy("Connecting …");
            show_toast(nm_run(a, out, sizeof out, 15000) ? "Ethernet: no cable or error" : "Ethernet connected");
            st_ensure_net(1); build_settings();
        }
        else if (r->type == SR_ACTION) {
            if (r->id == I_BT_DEV || r->id == I_BT_PAIR) snprintf(bt_sel_path, sizeof bt_sel_path, "%s", btd[r->arg].path);
            if (confirm_text(r->id)[0]) { st_confirm = r->id; st_confirm_arg = r->arg; st_confirm_sel = 0; st_confirm_opened = now_ms(); }
            else st_run(r->id);
        } else if (r->id == I_FAVSLOT) open_search(r->arg);   // pick an app for this slot
        else if (r->id == I_WALL || r->id == I_LOCKPIC) st_preview = r->id;
        else if (r->id == I_WALLDIM) st_preview = I_WALL;
        else if (r->id == I_COLS || r->id == I_ROWS || r->id == I_TSTYLE || r->id == I_TLABELS || r->id == I_TDIGITS || r->id == I_ACCENT)
            st_preview = I_GRID_PREVIEW;
        else if (r->type == SR_VALUE) st_change(r, 1);
        break;
    }
    // keep the selection in view (7 rows)
    if (st_sel < st_top) st_top = st_sel;
    if (st_sel >= st_top + 7) st_top = st_sel - 6;
    if (st_top > 0 && st_rows[st_top - 1].type == SR_HEAD && st_sel - (st_top - 1) < 7) st_top--;
}

void draw_settings(void)
{
    if (st_preview == I_LOCKPIC) { render_lock(); return; }
    if (st_preview == I_GRID_PREVIEW) {
        if (g_has_wall) wall_blit(); else gfx_clear(C_BG);
        draw_header();
        draw_grid();
        return;
    }
    if (st_preview == I_WALL) {   // the background alone, as the grid sits on it
        if (g_has_wall) wall_blit(); else gfx_clear(C_BG);
        draw_header();
        gfx_rrect(80, 70, 160, 28, 8, C_HEAD);
        gfx_text_center(F_TEXT, 160, 89, "Background preview", C_TEXT);
        return;
    }
    if (g_has_wall) gfx_rect_a(0, HEAD_H, SCR_W, SCR_H - HEAD_H - HINT_H, C_BG, 200);
    char title[96];
    if (st_page == P_MAIN) snprintf(title, sizeof title, "Settings");
    else if (st_page == P_FAVS) snprintf(title, sizeof title, "Settings › Favourites  (⌫ clears)");
    else if (st_page == P_TAB_EDIT) snprintf(title, sizeof title, "Settings › %s", cat_name(st_edit_cat));
    else if (st_page == P_TAB_APPS) snprintf(title, sizeof title, "Settings › Apps in %s", cat_name(st_edit_cat));
    else snprintf(title, sizeof title, "Settings › %s", PAGE_TITLE[st_page]);
    gfx_text_fit(F_BOLD, 8, 33, title, 300, C_ACCENT);
    for (int i = st_top, row = 0; i < st_n && row < 7; i++, row++) {
        srow_t *r = &st_rows[i];
        int y = 38 + row * 16;
        if (r->type == SR_HEAD) {
            gfx_text(F_SMALL, 8, y + 12, r->label, C_MUTED);
            gfx_rect(8 + gfx_text_w(F_SMALL, r->label) + 6, y + 8, SCR_W - 16 - gfx_text_w(F_SMALL, r->label) - 6, 1, C_LINE);
            continue;
        }
        int sel = i == st_sel;
        if (sel) {
            gfx_rrect(4, y, SCR_W - 8, 15, 5, C_SEL_BG);
            gfx_rrect_stroke(4, y, SCR_W - 8, 15, 5, 1.5f, C_ACCENT);
        }
        if (r->type == SR_TEXT) { gfx_text_fit(F_SMALL, 12, y + 11, r->label, 300, C_TEXT); continue; }
        char val[110];
        uint32_t vc = r->type == SR_INFO ? C_TEXT : C_MUTED;
        if (r->type == SR_PAGE) snprintf(val, sizeof val, "%s ›", r->value);
        else if (r->type == SR_VALUE && sel) { snprintf(val, sizeof val, "‹ %s ›", r->value); vc = C_ACCENT; }
        else snprintf(val, sizeof val, "%s", r->value);
        int vw = gfx_text_w(F_SMALL, val);
        if (vw > 170) vw = 170;
        gfx_text_fit(F_TEXT, 12, y + 12, r->label, SCR_W - 34 - vw, C_TEXT);
        gfx_text_fit(F_SMALL, SCR_W - 12 - vw, y + 11, val, 170, vc);
    }
    if (st_top > 0) gfx_text(F_SMALL, SCR_W - 14, 33, "↑", C_MUTED);
    if (st_top + 7 < st_n) gfx_text(F_SMALL, SCR_W - 24, 33, "↓", C_MUTED);
    if (ti_purpose) {
        gfx_dim(0, HEAD_H, SCR_W, SCR_H - HEAD_H - HINT_H, 90);
        gfx_rrect(14, 44, 292, 82, 8, C_HEAD);
        gfx_rrect_stroke(14, 44, 292, 82, 8, 1.5f, C_ACCENT);
        char t[120];
        if (ti_purpose == TI_HSSID) snprintf(t, sizeof t, "Name of the hidden network");
        else if (ti_purpose == TI_SUDO) snprintf(t, sizeof t, "sudo password · %s", ti_ssid);
        else if (ti_purpose == TI_BTNAME) snprintf(t, sizeof t, "Bluetooth name of this device");
        else if (ti_purpose == TI_CAT_ADD) snprintf(t, sizeof t, "New category / tab name");
        else if (ti_purpose == TI_CAT_RENAME) snprintf(t, sizeof t, "Rename category “%s”", cat_name(st_edit_cat));
        else if (ti_purpose == TI_BTPIN) snprintf(t, sizeof t, "%s for %s", ag.kind == BA_PASSKEY ? "Code (digits)" : "PIN", ag.dev);
        else snprintf(t, sizeof t, "Password for %s", ti_ssid);
        gfx_text_fit(F_BOLD, 24, 64, t, 272, C_TEXT);
        gfx_rrect(24, 74, 272, 22, 6, C_TILE);
        gfx_rrect_stroke(24, 74, 272, 22, 6, 1, C_ACCENT);
        char shown[200] = "";
        size_t n = strlen(ti_buf);
        if (ti_show) snprintf(shown, sizeof shown, "%s", ti_buf);
        else for (size_t i = 0; i < n && i < 40; i++) strcat(shown, "•");
        int w = gfx_text(F_INPUT, 30, 90, shown, C_TEXT);
        gfx_rect(31 + w, 78, 1, 14, C_ACCENT);
        gfx_text_fit(F_SMALL, 24, 114,
                     ti_purpose == TI_HPW ? "leave empty for an open network"
                     : ti_purpose == TI_SUDO ? "not stored · TAB shows it"
                     : ti_purpose == TI_BTNAME ? "other devices see this name"
                     : (ti_purpose == TI_CAT_ADD || ti_purpose == TI_CAT_RENAME) ? "up to 16 characters · appears in the tab bar"
                     : ti_purpose == TI_BTPIN ? "usually shown on the other device · ESC rejects"
                     : ti_show ? "visible" : "hidden · TAB shows it", 272, C_MUTED);
    }
    if (st_confirm) {
        gfx_dim(0, HEAD_H, SCR_W, SCR_H - HEAD_H - HINT_H, 90);
        gfx_rrect(20, 50, 280, 76, 8, C_HEAD);
        gfx_rrect_stroke(20, 50, 280, 76, 8, 1.5f, C_ACCENT);
        const char *ct = confirm_text(st_confirm), *nl = strchr(ct, '\n');
        char l1[96];
        snprintf(l1, sizeof l1, "%.*s", nl ? (int)(nl - ct) : (int)strlen(ct), ct);
        gfx_text_fit(F_BOLD, 32, nl ? 66 : 72, l1, 256, C_TEXT);
        if (nl) gfx_text_fit(F_SMALL, 32, 82, nl + 1, 256, C_MUTED);
        const char *lab[2] = {"Cancel", "Yes"};
        for (int i = 0; i < 2; i++) {
            int bx = 32 + i * 132, bw = 124, sel = st_confirm_sel == i;
            gfx_rrect(bx, 94, bw, 22, 6, sel ? C_SEL_BG : C_PILL);
            if (sel) gfx_rrect_stroke(bx, 94, bw, 22, 6, 2, C_ACCENT);
            gfx_text_center(F_BOLD, bx + bw / 2, 109, lab[i], 0xFFFFFF);
        }
    }
}

void settings_hints(void)
{
    if (st_preview) { draw_hints("key", "back", NULL, NULL, NULL, NULL, NULL); return; }
    if (st_confirm) { draw_hints("Z/C", "select", "OK", "confirm", "ESC", "cancel", NULL); return; }
    if (ti_purpose) {
        const char *kt[] = {"OK", "next", "TAB", ti_show ? "hide" : "show", "⌫", "delete", "ESC", "cancel"};
        draw_hints4(kt, 4, NULL);
        return;
    }
    srow_t *r = &st_rows[st_sel];
    if (r->id == I_BT_DEV) {
        const char *kt[] = {"F/X", "select", "OK", btd[r->arg].connected ? "disconnect" : "connect", "⌫", "remove", "ESC", "back"};
        draw_hints4(kt, 4, NULL);
    } else if (r->id == I_FAVSLOT) {
        const char *kt[] = {"F/X", "select", "Z/C", "move", "OK", "pick app", "ESC", "back"};
        draw_hints4(kt, 4, NULL);
    } else if (r->id == I_WALL || r->id == I_LOCKPIC || r->id == I_WALLDIM || r->id == I_ACCENT ||
               r->id == I_COLS || r->id == I_ROWS || r->id == I_TSTYLE || r->id == I_TLABELS || r->id == I_TDIGITS) {
        const char *kt[] = {"F/X", "select", "Z/C", "change", "OK", "preview", "ESC", "back"};
        draw_hints4(kt, 4, NULL);
    } else if (r->id == I_TAB_APP) {
        const char *kt[] = {"F/X", "select", "Z/C", "toggle", "OK", "toggle", "ESC", "back"};
        draw_hints4(kt, 4, NULL);
    } else if (r->type == SR_VALUE) {
        const char *kt[] = {"F/X", "select", "Z/C", "change", "ESC", "back"};
        draw_hints4(kt, 3, NULL);
    } else if (r->type == SR_PAGE) draw_hints("F/X", "select", "OK", "open", "ESC", "back", NULL);
    else if (r->type == SR_ACTION) draw_hints("F/X", "select", "OK", "run", "ESC", "back", NULL);
    else draw_hints("F/X", "select", "ESC", "back", NULL, NULL, NULL);
}

// Settings found by the search: label → page and row
static const struct { const char *label; int page, id; } ST_SEARCH[] = {
    {"Quick controls", -1, I_NONE}, {"Flight mode", -1, I_NONE},
    {"Brightness", P_DISPLAY, I_BRIGHT}, {"Dim", P_DISPLAY, I_DARK}, {"Lock", P_DISPLAY, I_LOCKMODE},
    {"Lock screen off after", P_DISPLAY, I_OFFT}, {"Display off", P_DISPLAY, I_BLOFF}, {"Lock now", P_DISPLAY, I_LOCKNOW}, {"Volume", P_SOUND, I_VOL},
    {"Sound", P_SOUND, I_MUTE}, {"Audio output", P_SOUND, I_SINK}, {"Lock sound", P_SOUND, I_SOUNDS}, {"Background", P_LOOK, I_WALL},
    {"Background dim", P_LOOK, I_WALLDIM}, {"Lock screen", P_LOOK, I_LOCKPIC}, {"Accent colour", P_LOOK, I_ACCENT},
    {"Grid columns", P_LOOK, I_COLS}, {"Grid rows", P_LOOK, I_ROWS}, {"Tile style", P_LOOK, I_TSTYLE},
    {"Tile labels", P_LOOK, I_TLABELS}, {"Key numbers", P_LOOK, I_TDIGITS}, {"Start tab", P_LOOK, I_STARTTAB},
    {"Sort order", P_LOOK, I_SORT}, {"Fill empty ★ slots", P_LOOK, I_FILL}, {"Arrange favourites", P_FAVS, I_FAVSLOT},
    {"Tabs & categories", P_TABS, I_TAB_ADD}, {"Custom tabs", P_TABS, I_TAB_ADD},
    {"Visibility", P_HIDDEN, I_HIDE}, {"Categories", P_CATS, I_CAT}, {"Clear learned search", P_APPS, I_RESET_PICKS},
    {"Clear usage counters", P_APPS, I_RESET_COUNTS}, {"Info", P_INFO, I_NONE}, {"Battery", P_INFO, I_NONE},
    {"Storage", P_INFO, I_NONE}, {"IP address", P_INFO, I_NONE}, {"Key help", P_MAIN, I_HELP}, {"Licences", P_LICENSES, I_NONE},
    {"Old launcher", P_MAIN, I_OLD}, {"Wi-Fi", P_NET, I_WIFI_ON}, {"Network", P_NET, I_NONE},
    {"Scan Wi-Fi networks", P_WIFI, I_RESCAN}, {"Saved networks", P_SAVED, I_NONE}, {"Ethernet", P_NET, I_ETH},
    {"System", P_SYSTEM, I_NONE}, {"Updates", P_UPDATES, I_UPD_CHECK}, {"Date and time", P_SYSTEM, I_NTP}, {"Time zone", P_TZ, I_NONE}, {"Network time (NTP)", P_SYSTEM, I_NTP},
    {"5 V on the EXT port", P_SYSTEM, I_EXT5V}, {"5 V on the Grove port", P_SYSTEM, I_GROVE5V},
    {"ADB over USB", P_SYSTEM, I_ADB}, {"Bluetooth", P_BT, I_BT_POWER}, {"Pair Bluetooth devices", P_BT, I_BT_SCAN}, {"Bluetooth name", P_BT, I_BT_NAME}, {"Power off when empty", P_SYSTEM, I_BATTOFF}, {"Restart", P_SYSTEM, I_REBOOT}, {"Power off", P_SYSTEM, I_POWEROFF}};
#define NST_SEARCH ((int)(sizeof ST_SEARCH / sizeof *ST_SEARCH))

void add_setting_hits(void)
{
    char q[64], l[96];
    fold(query, q, sizeof q, 0);
    if (!q[0] || pick_slot >= 0) return;
    for (int k = 0; k < NST_SEARCH && nhits < 512; k++) {
        fold(ST_SEARCH[k].label, l, sizeof l, 0);
        if (strstr(l, q)) hits[nhits++] = -1000 - k;
    }
}

void open_setting_hit(int k)
{
    int page = ST_SEARCH[k].page;
    if (page < 0) { open_quick(); return; }
    open_settings(P_MAIN);
    if (page != P_MAIN) {
        int parent = page == P_FAVS || page == P_TABS || page == P_HIDDEN || page == P_CATS ? P_APPS : page == P_WIFI || page == P_SAVED || page == P_BT ? P_NET
                   : page == P_TIME || page == P_TZ || page == P_UPDATES || page == P_ADBINFO ? P_SYSTEM : P_MAIN;
        if (parent != P_MAIN) { st_go(parent); }
        st_go(page);
    }
    for (int i = 0; i < st_n; i++) if (st_rows[i].id == ST_SEARCH[k].id && st_rows[i].type != SR_HEAD) { st_sel = i; break; }
    if (st_sel >= 7) st_top = st_sel - 6;
}

void draw_setting_hit(int k, int y)
{
    int sa = app_find("launcher-settings");
    if (sa >= 0) draw_app_icon(&g_apps[sa], sa, 10, y + 4, 25);
    draw_name_line(42, y + 14, ST_SEARCH[k].label, 264, C_TEXT, query);
    char sub[96];
    if (ST_SEARCH[k].page < 0) snprintf(sub, sizeof sub, "Quick controls · D in grid");
    else snprintf(sub, sizeof sub, "Setting · %s", PAGE_TITLE[ST_SEARCH[k].page]);
    gfx_text_fit(F_SMALL, 42, y + 28, sub, 266, C_MUTED);
}
