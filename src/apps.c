// App list from APPLaunch .desktop files plus APPLaunch's own programs, categories, search and
// ~/.config/cardputerzero-launcher/config.json.
#include "launcher.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

const char *const CAT_DEFAULTS[CAT_BUILTIN] = {"Radio", "Tools", "Games", "System"};
char g_cat_names[CAT_MAX][24] = {"Radio", "Tools", "Games", "System"};
unsigned char g_cat_vis[CAT_MAX];
int g_cat_n = CAT_BUILTIN;
// Where each built-in category belongs after tabs are renamed, moved or deleted.
static int cat_target[CAT_BUILTIN] = {CAT_RADIO, CAT_TOOL, CAT_GAME, CAT_SYS};
app_t *g_apps;
int g_napps;
cfg_t g_cfg = {.batt_off = -1, .bt_named_only = -1, .dark_time = -1, .dim_time = -1, .brightness = -1, .fill_favorites = 1, .off_time = -1, .sounds = -1};
const char *g_root = "/usr/share/APPLaunch";

const char *cat_name(int c) { return c >= 0 && c < g_cat_n ? g_cat_names[c] : ""; }

int cat_find(const char *name)
{
    if (!name || !name[0]) return -1;
    for (int i = 0; i < g_cat_n; i++) if (!strcasecmp(g_cat_names[i], name)) return i;
    return -1;
}

static int cat_name_clean(const char *in, char *out, size_t cap)
{
    if (!in) return -1;
    while (*in == ' ' || *in == '\t') in++;
    size_t n = 0;
    for (; *in && n + 1 < cap; in++) {
        if ((unsigned char)*in < 0x20) continue;
        out[n++] = *in;
    }
    while (n && (out[n - 1] == ' ' || out[n - 1] == '\t')) n--;
    out[n] = 0;
    if (!n || !strcasecmp(out, "All") || !strcmp(out, "★")) return -1;
    return 0;
}

int cat_add(const char *name)
{
    if (g_cat_n >= CAT_MAX) return -1;
    char clean[24];
    if (cat_name_clean(name, clean, sizeof clean) || cat_find(clean) >= 0) return -1;
    int idx = g_cat_n++;
    snprintf(g_cat_names[idx], sizeof g_cat_names[idx], "%s", clean);
    g_cat_vis[idx] = CAT_VIS_AUTO;
    return idx;
}

int cat_rename(int idx, const char *name)
{
    if (idx < 0 || idx >= g_cat_n) return -1;
    char clean[24];
    if (cat_name_clean(name, clean, sizeof clean)) return -1;
    int ex = cat_find(clean);
    if (ex >= 0 && ex != idx) return -1;
    snprintf(g_cat_names[idx], sizeof g_cat_names[idx], "%s", clean);
    return 0;
}

void cat_move(int idx, int dir)
{
    int to = idx + dir;
    if (idx < 0 || idx >= g_cat_n || to < 0 || to >= g_cat_n || to == idx) return;
    char tn[24];
    memcpy(tn, g_cat_names[idx], sizeof tn);
    memcpy(g_cat_names[idx], g_cat_names[to], sizeof tn);
    memcpy(g_cat_names[to], tn, sizeof tn);
    unsigned char tv = g_cat_vis[idx];
    g_cat_vis[idx] = g_cat_vis[to];
    g_cat_vis[to] = tv;
    for (int i = 0; i < CAT_BUILTIN; i++) {
        if (cat_target[i] == idx) cat_target[i] = to;
        else if (cat_target[i] == to) cat_target[i] = idx;
    }
    for (int i = 0; i < g_napps; i++) {
        if (g_apps[i].cat == idx) g_apps[i].cat = to;
        else if (g_apps[i].cat == to) g_apps[i].cat = idx;
        if (g_apps[i].cat_default == idx) g_apps[i].cat_default = to;
        else if (g_apps[i].cat_default == to) g_apps[i].cat_default = idx;
    }
}

int cat_delete(int idx)
{
    if (g_cat_n <= 1 || idx < 0 || idx >= g_cat_n) return -1;
    int fallback = idx == 0 ? 1 : 0;
    for (int i = 0; i < g_cat_n; i++) if (i != idx && !strcasecmp(g_cat_names[i], "Tools")) { fallback = i; break; }
    for (int i = 0; i < g_napps; i++) {
        if (g_apps[i].cat == idx) g_apps[i].cat = fallback;
        if (g_apps[i].cat_default == idx) g_apps[i].cat_default = fallback;
    }
    for (int i = idx; i + 1 < g_cat_n; i++) {
        memcpy(g_cat_names[i], g_cat_names[i + 1], sizeof g_cat_names[0]);
        g_cat_vis[i] = g_cat_vis[i + 1];
    }
    for (int i = 0; i < CAT_BUILTIN; i++) {
        if (cat_target[i] == idx) cat_target[i] = fallback;
        if (cat_target[i] > idx) cat_target[i]--;
    }
    g_cat_n--;
    g_cat_names[g_cat_n][0] = 0;
    g_cat_vis[g_cat_n] = CAT_VIS_AUTO;
    for (int i = 0; i < g_napps; i++) {
        if (g_apps[i].cat > idx) g_apps[i].cat--;
        if (g_apps[i].cat_default > idx) g_apps[i].cat_default--;
    }
    return 0;
}

static void cats_init_defaults(void)
{
    g_cat_n = CAT_BUILTIN;
    for (int i = 0; i < CAT_BUILTIN; i++) {
        cat_target[i] = i;
        snprintf(g_cat_names[i], sizeof g_cat_names[i], "%s", CAT_DEFAULTS[i]);
        g_cat_vis[i] = CAT_VIS_AUTO;
    }
    for (int i = CAT_BUILTIN; i < CAT_MAX; i++) {
        g_cat_names[i][0] = 0;
        g_cat_vis[i] = CAT_VIS_AUTO;
    }
}

// Built-in mapping by .desktop file name, used when Categories= says nothing we know.
// Unknown apps go to "Tools": most store apps are tools, and "System" stays for the system.
static int cat_by_id(const char *id)
{
    static const char *const radio[] = {"meshterm", "spectrumzero", "flint", NULL};
    static const char *const game[] = {"piano", "music", NULL};
    if (!strncmp(id, "cap-", 4) || !strncmp(id, "ir-", 3)) return CAT_RADIO;
    for (int i = 0; radio[i]; i++) if (!strcmp(id, radio[i])) return CAT_RADIO;
    for (int i = 0; game[i]; i++) if (!strcmp(id, game[i])) return CAT_GAME;
    return CAT_TOOL;
}

// Apps that only work with a cap on the EXT header. Whether the cap is fitted cannot be read
// reliably without driving its radio, so the launcher only says what the app needs.
static const char *cap_by_id(const char *id)
{
    if (!strncmp(id, "cap-cc1101", 10)) return "CC1101-Cap";
    return NULL;
}

// Categories= (own category names or freedesktop ones); -1 when nothing matches.
static int cat_from_field(const char *cats)
{
    char buf[128];
    snprintf(buf, sizeof buf, "%s", cats);
    for (char *t = strtok(buf, ";"); t; t = strtok(NULL, ";")) {
        for (int c = 0; c < CAT_BUILTIN; c++) if (!strcasecmp(t, CAT_DEFAULTS[c])) return c;
        if (!strcasecmp(t, "Game") || !strcasecmp(t, "Games")) return CAT_GAME;
        if (!strcasecmp(t, "HamRadio") || !strcasecmp(t, "Radio") || !strcasecmp(t, "Network")) return CAT_RADIO;
        if (!strcasecmp(t, "Utility") || !strcasecmp(t, "Development") || !strcasecmp(t, "Office") ||
            !strcasecmp(t, "Graphics") || !strcasecmp(t, "AudioVideo") || !strcasecmp(t, "Audio"))
            return CAT_TOOL;
        if (!strcasecmp(t, "System") || !strcasecmp(t, "Settings")) return CAT_SYS;
    }
    return -1;
}

static void trim(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0;
    size_t i = 0;
    while (s[i] == ' ' || s[i] == '\t') i++;
    if (i) memmove(s, s + i, n - i + 1);
}

static int parse_desktop(const char *path, app_t *a)
{
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[1024];
    int in = 0, hidden = 0, type_ok = 1;
    while (fgets(line, sizeof line, f)) {
        trim(line);
        if (!line[0] || line[0] == '#' || line[0] == ';') continue;
        if (line[0] == '[') { in = !strcmp(line, "[Desktop Entry]"); continue; }
        if (!in) continue;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char *k = line, *v = eq + 1;
        trim(k); trim(v);
        if (!strcmp(k, "Name")) snprintf(a->name, sizeof a->name, "%s", v);
        else if (!strcmp(k, "Exec")) snprintf(a->exec, sizeof a->exec, "%s", v);
        else if (!strcmp(k, "Icon")) snprintf(a->icon, sizeof a->icon, "%s", v);
        else if (!strcmp(k, "Comment")) snprintf(a->comment, sizeof a->comment, "%s", v);
        else if (!strcmp(k, "Categories")) snprintf(a->cats, sizeof a->cats, "%s", v);
        else if (!strcmp(k, "Terminal")) a->terminal = !strcmp(v, "true") || !strcmp(v, "True") || !strcmp(v, "1");
        else if (!strcmp(k, "Sysplause")) a->sysplause = !strcmp(v, "true") || !strcmp(v, "True") || !strcmp(v, "1");
        else if (!strcmp(k, "Hidden") || !strcmp(k, "NoDisplay")) hidden |= !strcmp(v, "true") || !strcmp(v, "1");
        else if (!strcmp(k, "Type")) type_ok = !strcmp(v, "Application");
    }
    fclose(f);
    // Same acceptance rules as APPLaunch's desktop_entry.cpp.
    return (hidden || !type_ok || !a->name[0] || !a->exec[0]) ? -1 : 0;
}

// ---- folding for search and sorting: case, umlauts (the keyboard has none) ----
// mode 0: ä→a ö→o ü→u ß→ss; mode 1: ä→ae ö→oe ü→ue ß→ss. Lower case ASCII result.
void fold(const char *s, char *out, size_t cap, int mode)
{
    size_t n = 0;
    while (*s && n + 3 < cap) {
        unsigned char c = (unsigned char)*s;
        if (c == 0xC3 && s[1]) {
            unsigned char d = (unsigned char)s[1];
            const char *r = NULL;
            switch (d) {
            case 0xA4: case 0x84: r = mode ? "ae" : "a"; break;
            case 0xB6: case 0x96: r = mode ? "oe" : "o"; break;
            case 0xBC: case 0x9C: r = mode ? "ue" : "u"; break;
            case 0x9F: r = "ss"; break;
            case 0xA9: case 0x89: case 0xA8: case 0x88: r = "e"; break;
            case 0xA1: case 0xA0: r = "a"; break;
            }
            if (r) { while (*r) out[n++] = *r++; s += 2; continue; }
        }
        out[n++] = (char)tolower(c);
        s++;
    }
    out[n] = 0;
}

// A–Z with umlauts in their place (Ä with A, ß as ss), case-insensitive.
int app_cmp_name(const void *x, const void *y)
{
    char a[96], b[96];
    fold(g_apps[*(const int *)x].name, a, sizeof a, 0);
    fold(g_apps[*(const int *)y].name, b, sizeof b, 0);
    int c = strcmp(a, b);
    return c ? c : strcmp(g_apps[*(const int *)x].name, g_apps[*(const int *)y].name);
}

int app_is_new(const app_t *a)
{
    return !a->builtin && a->count == 0 && a->last_used == 0 && a->mtime > 0 &&
           (long long)time(NULL) - a->mtime / 1000000000LL < 3 * 86400;
}

static app_t *new_app(int *cap)
{
    if (g_napps == *cap) {
        *cap = *cap ? *cap * 2 : 32;
        g_apps = realloc(g_apps, sizeof(app_t) * *cap);
    }
    app_t *a = &g_apps[g_napps];
    memset(a, 0, sizeof *a);
    return a;
}

// APPLaunch's settings key for a desktop app: "app_desktop_<file, non-alnum as _>_<fnv1a32 of file>"
// (desktop_app_loader.cpp in CardputerZero/launcher).
static void desktop_key(const char *file, char *out, size_t cap)
{
    uint32_t h = 2166136261u;
    size_t n = snprintf(out, cap, "app_desktop_");
    for (const unsigned char *c = (const unsigned char *)file; *c; c++) {
        if (n + 1 < cap) out[n++] = isalnum(*c) ? (char)*c : '_';
        h ^= *c;
        h *= 16777619u;
    }
    snprintf(out + n, cap - n, "_%08x", h);
}

// Programs that APPLaunch ships as its own entries (builtin_app_registry.cpp) rather than .desktop files.
static const struct builtin {
    const char *id, *name, *bin, *icon, *comment, *alkey;
    int hidden_default;
} BUILTINS[] = {
    {"launcher-settings", "Settings", "", "share/images/setting_100.png",
     "Display, lock, sound, look, apps, info", "", 0},
    {"applaunch-settings", "Old launcher", "M5CardputerZero-APPLaunch", "share/images/launcher_brand_logo.png",
     "APPLaunch and its settings · hold ESC 1.5 s to return", "", 1},   // hidden: Settings cover it now
    {"applaunch-store", "Store", "M5CardputerZero-AppStore", "share/images/store_100.png",
     "App Store", "app_Store", 0},
    {"applaunch-calculator", "Calculator", "M5CardputerZero-Calculator", "share/images/math_100.png",
     "Calculator", "app_Math", 0},
    {"applaunch-wizard", "Setup wizard", "LaunchWizard", "share/images/launcher_brand_logo.png",
     "LaunchWizard · first-boot setup", "", 1},
};

static uint64_t s_apps_sig;

static uint64_t apps_dir_sig(void)
{
    char dir[512];
    snprintf(dir, sizeof dir, "%s/applications", g_root);
    struct stat dst;
    uint64_t h = 14695981039346656037ULL;
    if (!stat(dir, &dst)) h = (h ^ (uint64_t)dst.st_mtim.tv_sec ^ ((uint64_t)dst.st_mtim.tv_nsec << 1)) * 1099511628211ULL;
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        size_t n = strlen(e->d_name);
        if (n <= 8 || strcmp(e->d_name + n - 8, ".desktop")) continue;
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(path, &st)) continue;
        uint64_t fh = 2166136261u;
        for (const unsigned char *p = (const unsigned char *)e->d_name; *p; p++) fh = (fh ^ *p) * 16777619u;
        // XOR combine so directory entry order does not affect the signature
        h ^= fh ^ ((uint64_t)st.st_mtim.tv_sec * 2654435761ULL) ^ (uint64_t)st.st_size;
    }
    if (d) closedir(d);
    return h;
}

void apps_load(void)
{
    int cap = 0;
    s_apps_sig = apps_dir_sig();
    char dir[512];
    snprintf(dir, sizeof dir, "%s/applications", g_root);
    DIR *d = opendir(dir);
    if (!d) fprintf(stderr, "cardputerzero-launcher: %s: %s\n", dir, strerror(errno));
    struct dirent *e;
    while (d && (e = readdir(d))) {
        size_t n = strlen(e->d_name);
        if (n <= 8 || strcmp(e->d_name + n - 8, ".desktop")) continue;
        if (!strcmp(e->d_name, "cardputerzero-launcher.desktop")) continue;   // not ourselves
        app_t *a = new_app(&cap);
        snprintf(a->id, sizeof a->id, "%.*s", (int)(n - 8), e->d_name);
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        if (parse_desktop(path, a)) continue;
        struct stat st;
        if (!stat(path, &st)) a->mtime = (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
        int c = cat_from_field(a->cats);
        a->cat_default = a->cat = cat_target[c >= 0 ? c : cat_by_id(a->id)];
        a->needs_cap = cap_by_id(a->id);
        desktop_key(e->d_name, a->alkey, sizeof a->alkey);
        g_napps++;
    }
    if (d) closedir(d);
    for (size_t i = 0; i < sizeof BUILTINS / sizeof *BUILTINS; i++) {
        const struct builtin *b = &BUILTINS[i];
        char bin[400];
        snprintf(bin, sizeof bin, "%s/bin/%s", g_root, b->bin);
        if (b->bin[0] && access(bin, X_OK)) continue;
        app_t *a = new_app(&cap);
        snprintf(a->id, sizeof a->id, "%s", b->id);
        snprintf(a->name, sizeof a->name, "%s", b->name);
        // like APPLaunch.service: run from /usr/share/APPLaunch
        snprintf(a->exec, sizeof a->exec, "cd '%s' && exec '%s'", g_root, bin);
        snprintf(a->icon, sizeof a->icon, "%s", b->icon);
        snprintf(a->comment, sizeof a->comment, "%s", b->comment);
        snprintf(a->alkey, sizeof a->alkey, "%s", b->alkey);
        a->builtin = b->bin[0] ? 1 : 2;   // 2: inside the launcher
        a->hidden_default = b->hidden_default;
        a->cat_default = a->cat = cat_target[CAT_SYS];
        a->mtime = (long long)i;   // APPLaunch lists its own programs first
        g_napps++;
    }
    // Stable order by name; the views sort again where needed.
    for (int i = 1; i < g_napps; i++)
        for (int j = i; j > 0; j--) {
            int x = j - 1, y = j;
            if (app_cmp_name(&x, &y) <= 0) break;
            app_t t = g_apps[j]; g_apps[j] = g_apps[j - 1]; g_apps[j - 1] = t;
        }
}

int apps_reload_if_changed(void)
{
    uint64_t sig = apps_dir_sig();
    if (sig == s_apps_sig) return 0;
    app_t *old = g_apps;
    int old_n = g_napps;
    g_apps = NULL;
    g_napps = 0;
    apps_load();
    applaunch_settings_load();
    for (int i = 0; i < old_n; i++) {
        int ni = app_find(old[i].id);
        if (ni >= 0) {
            app_t *a = &g_apps[ni];
            a->count = old[i].count;
            a->last_used = old[i].last_used;
            a->hidden = old[i].hidden;
            a->shown = old[i].shown;
            if (old[i].cat != old[i].cat_default) a->cat = old[i].cat;
        }
        free(old[i].ic36.px);
        free(old[i].ic32.px);
        free(old[i].ic25.px);
        free(old[i].ic24.px);
    }
    free(old);
    return 1;
}

int app_find(const char *id)
{
    if (!id || !id[0]) return -1;
    for (int i = 0; i < g_napps; i++) if (!strcmp(g_apps[i].id, id)) return i;
    return -1;
}

static int file_ok(const char *p) { struct stat st; return !stat(p, &st) && S_ISREG(st.st_mode); }

// Icon= is relative to /usr/share/APPLaunch; some packages write only the file name.
void app_icons(app_t *a)
{
    if (a->ic_state) return;
    a->ic_state = -1;
    if (!a->icon[0]) return;
    char p[768];
    const char *base = strrchr(a->icon, '/');
    base = base ? base + 1 : a->icon;
    if (a->icon[0] == '/') snprintf(p, sizeof p, "%s", a->icon);
    else snprintf(p, sizeof p, "%s/%s", g_root, a->icon);
    if (!file_ok(p)) snprintf(p, sizeof p, "%s/share/images/%s", g_root, base);
    if (!file_ok(p)) return;
    if (icon_load(p, 36, &a->ic36)) return;
    if (icon_load(p, 32, &a->ic32)) { free(a->ic36.px); a->ic36.px = NULL; return; }
    if (icon_load(p, 25, &a->ic25)) { free(a->ic36.px); free(a->ic32.px); a->ic36.px = a->ic32.px = NULL; return; }
    if (icon_load(p, 24, &a->ic24)) { free(a->ic36.px); free(a->ic32.px); free(a->ic25.px); a->ic36.px = a->ic32.px = a->ic25.px = NULL; return; }
    a->ic_state = 1;
}

// ---- search ----
// The query is lower-case ASCII (the keyboard has no umlauts); "grosse" and "groesse" both find "Größe".
static int f_find(const char *hay, const char *q)   // position of q in the folded hay, or -1
{
    char a[256], b[256];
    fold(hay, a, sizeof a, 0);
    char *p = strstr(a, q);
    if (p) return (int)(p - a);
    fold(hay, b, sizeof b, 1);
    p = strstr(b, q);
    return p ? (int)(p - b) : -1;
}

static int rank(const app_t *a, const char *q)
{
    int p = f_find(a->name, q);
    if (p == 0) return 0;                                       // name prefix
    if (p > 0) {
        char f[96];
        fold(a->name, f, sizeof f, 0);
        for (const char *s = f; *s; s++)                        // start of a later word
            if (!isalnum((unsigned char)s[0]) && !strncmp(s + 1, q, strlen(q))) return 1;
        return 2;                                               // inside the name
    }
    if (f_find(a->comment, q) >= 0) return 3;
    if (f_find(a->id, q) >= 0) return 4;
    if (f_find(cat_name(a->cat), q) >= 0) return 5;
    return -1;
}

static struct { char q[24], id[64]; } s_picks[PICKS_MAX];
static int s_npicks;

void pick_remember(const char *query, const char *id)
{
    char q[64];
    fold(query, q, sizeof q, 0);
    if (!q[0] || strlen(q) >= sizeof s_picks[0].q) return;
    for (int i = 0; i < s_npicks; i++)   // drop an older answer for the same query
        if (!strcmp(s_picks[i].q, q)) { memmove(&s_picks[i], &s_picks[i + 1], sizeof s_picks[0] * (size_t)(s_npicks - i - 1)); s_npicks--; i--; }
    if (s_npicks == PICKS_MAX) { memmove(&s_picks[0], &s_picks[1], sizeof s_picks[0] * (PICKS_MAX - 1)); s_npicks--; }
    snprintf(s_picks[s_npicks].q, sizeof s_picks[0].q, "%s", q);
    snprintf(s_picks[s_npicks].id, sizeof s_picks[0].id, "%s", id);
    s_npicks++;
}

// Within a match class: the app picked for exactly this query before, then most used, most recent, name.
static int s_rank[512];
static int hit_cmp(const void *x, const void *y)
{
    int i = *(const int *)x, j = *(const int *)y;
    if (s_rank[i] != s_rank[j]) return s_rank[i] - s_rank[j];
    if (g_apps[i].count != g_apps[j].count) return g_apps[j].count - g_apps[i].count;
    if (g_apps[i].last_used != g_apps[j].last_used) return g_apps[j].last_used > g_apps[i].last_used ? 1 : -1;
    return app_cmp_name(x, y);
}

int search(const char *query, int *out, int max)
{
    char q[64];
    fold(query, q, sizeof q, 0);
    int idx[512], n = 0;
    for (int i = 0; i < g_napps && i < 512; i++) {
        s_rank[i] = q[0] ? rank(&g_apps[i], q) : (app_hidden(&g_apps[i]) ? -1 : 0);
        if (s_rank[i] >= 0) idx[n++] = i;
    }
    for (int k = 0; q[0] && k < s_npicks; k++)   // the app picked for this query goes first
        if (!strcmp(s_picks[k].q, q)) { int a = app_find(s_picks[k].id); if (a >= 0 && a < 512 && s_rank[a] >= 0) s_rank[a] = -1; }
    qsort(idx, n, sizeof *idx, hit_cmp);
    for (int i = 0; i < n && i < max; i++) out[i] = idx[i];
    return n;
}

// ---- small JSON reader (objects, arrays, strings, numbers, true/false/null) ----
// Any syntax error sets err; the caller then keeps the file and falls back to defaults.
typedef struct { const char *p; int err; } js_t;
static void ws(js_t *j) { while (*j->p && isspace((unsigned char)*j->p)) j->p++; }
static int js_str(js_t *j, char *out, size_t cap)
{
    ws(j);
    if (*j->p != '"') { j->err = 1; return -1; }
    j->p++;
    size_t n = 0;
    while (*j->p && *j->p != '"') {
        char c = *j->p++;
        if (c == '\\') {
            if (!*j->p) break;
            c = *j->p++;
            if (c == 'n') c = '\n';
            else if (c == 't') c = '\t';
            else if (c == 'u') {   // keep the 4 hex digits from running past the end
                for (int k = 0; k < 4; k++) { if (!isxdigit((unsigned char)*j->p)) { j->err = 1; return -1; } j->p++; }
                c = '?';
            }
        }
        if (n + 1 < cap) out[n++] = c;
    }
    if (*j->p != '"') { j->err = 1; return -1; }
    j->p++;
    out[n] = 0;
    return 0;
}
static void js_value(js_t *j);
static void js_skip(js_t *j) { js_value(j); }
static void js_value(js_t *j)
{
    ws(j);
    char tmp[512];
    if (*j->p == '"') { js_str(j, tmp, sizeof tmp); return; }
    if (*j->p == '{' || *j->p == '[') {
        char close = *j->p == '{' ? '}' : ']';
        int obj = close == '}';
        j->p++;
        ws(j);
        if (*j->p == close) { j->p++; return; }
        for (;;) {
            if (obj) {
                if (js_str(j, tmp, sizeof tmp)) return;
                ws(j);
                if (*j->p != ':') { j->err = 1; return; }
                j->p++;
            }
            js_value(j);
            if (j->err) return;
            ws(j);
            if (*j->p == ',') { j->p++; ws(j); continue; }
            if (*j->p == close) { j->p++; return; }
            j->err = 1;
            return;
        }
    }
    if (!strncmp(j->p, "true", 4)) { j->p += 4; return; }
    if (!strncmp(j->p, "false", 5)) { j->p += 5; return; }
    if (!strncmp(j->p, "null", 4)) { j->p += 4; return; }
    char *end;
    strtod(j->p, &end);
    if (end == j->p) { j->err = 1; return; }
    j->p = end;
}
static int js_int(js_t *j, int *out)
{
    ws(j);
    char *end;
    long v = strtol(j->p, &end, 10);
    if (end == j->p) { js_skip(j); return -1; }
    j->p = end;
    if (*j->p == '.') js_skip(j);
    *out = (int)v;
    return 0;
}
// Iterate "key": value pairs of an object; fn reads the value (or leaves it, then it is skipped).
static void js_obj(js_t *j, void (*fn)(js_t *, const char *, void *), void *ctx)
{
    ws(j);
    if (*j->p != '{') { j->err = 1; return; }
    j->p++;
    ws(j);
    if (*j->p == '}') { j->p++; return; }
    for (;;) {
        char key[96];
        if (js_str(j, key, sizeof key)) return;
        ws(j);
        if (*j->p != ':') { j->err = 1; return; }
        j->p++;
        ws(j);
        const char *before = j->p;
        fn(j, key, ctx);
        if (j->err) return;
        if (j->p == before) js_skip(j);
        if (j->err) return;
        ws(j);
        if (*j->p == ',') { j->p++; ws(j); continue; }
        if (*j->p == '}') { j->p++; return; }
        j->err = 1;
        return;
    }
}
// Iterate the strings of an array; anything that is not a string is skipped.
static void js_str_array(js_t *j, void (*fn)(const char *, int, void *), void *ctx)
{
    ws(j);
    if (*j->p != '[') { js_skip(j); return; }
    j->p++;
    ws(j);
    if (*j->p == ']') { j->p++; return; }
    for (int i = 0;; i++) {
        ws(j);
        char v[96] = "";
        if (*j->p == '"') js_str(j, v, sizeof v); else js_skip(j);
        if (j->err) return;
        fn(v, i, ctx);
        ws(j);
        if (*j->p == ',') { j->p++; continue; }
        if (*j->p == ']') { j->p++; return; }
        j->err = 1;
        return;
    }
}

static int s_had_favs;   // the file had a "favorites" list (else: the default slots)
static char (*s_hidden)[64];   // hidden apps that are not installed right now: kept in the file
static int s_nhidden;
// Deferred resolution for custom tabs so JSON key order ("tabs" vs "categories") never matters
static int s_had_tabs;
static char s_tabs_in[CAT_MAX][24];
static char s_targets[CAT_BUILTIN][24];
static int s_tabs_in_n;
static char s_tabs_vis_in[2][CAT_MAX][24];   // [0]: always, [1]: hidden
static int s_tabs_vis_n[2];
static struct { int app; char cat[24]; } s_cat_ov[512];
static int s_cat_ov_n;

static void on_tab_name(const char *v, int i, void *ctx)
{
    (void)i; (void)ctx;
    char clean[24];
    if (s_tabs_in_n >= CAT_MAX || cat_name_clean(v, clean, sizeof clean)) return;
    for (int k = 0; k < s_tabs_in_n; k++) if (!strcasecmp(s_tabs_in[k], clean)) return;
    snprintf(s_tabs_in[s_tabs_in_n++], sizeof s_tabs_in[0], "%s", clean);
}
static void on_target(const char *v, int i, void *ctx)
{
    (void)ctx;
    if (i < CAT_BUILTIN) snprintf(s_targets[i], sizeof s_targets[i], "%s", v);
}
static void on_tab_vis(const char *v, int i, void *ctx)
{
    (void)i;
    int kind = *(int *)ctx;
    if (s_tabs_vis_n[kind] < CAT_MAX && v[0]) snprintf(s_tabs_vis_in[kind][s_tabs_vis_n[kind]++], 24, "%s", v);
}
static void on_cat(js_t *j, const char *key, void *ctx)
{
    (void)ctx;
    char v[24];
    if (js_str(j, v, sizeof v)) return;
    int a = app_find(key);
    if (a < 0 || s_cat_ov_n >= 512) return;
    s_cat_ov[s_cat_ov_n].app = a;
    snprintf(s_cat_ov[s_cat_ov_n].cat, sizeof s_cat_ov[0].cat, "%s", v);
    s_cat_ov_n++;
}
static void on_count(js_t *j, const char *key, void *ctx)
{
    (void)ctx;
    int v;
    if (js_int(j, &v)) return;
    int a = app_find(key);
    if (a >= 0) g_apps[a].count = v;
}
static void on_used(js_t *j, const char *key, void *ctx)
{
    (void)ctx;
    ws(j);
    char *end;
    long long v = strtoll(j->p, &end, 10);
    if (end == j->p) { js_skip(j); return; }
    j->p = end;
    int a = app_find(key);
    if (a >= 0) g_apps[a].last_used = v;
}
static void on_pick(js_t *j, const char *key, void *ctx)
{
    (void)ctx;
    char v[64];
    if (*j->p != '"' || js_str(j, v, sizeof v)) return;
    if (s_npicks < PICKS_MAX && strlen(key) < sizeof s_picks[0].q) {
        snprintf(s_picks[s_npicks].q, sizeof s_picks[0].q, "%s", key);
        snprintf(s_picks[s_npicks].id, sizeof s_picks[0].id, "%s", v);
        s_npicks++;
    }
}
static void on_fav(const char *v, int i, void *ctx) { (void)ctx; if (i < FAV_SLOTS) snprintf(g_cfg.fav[i], 64, "%s", v); }
static void on_hidden(const char *v, int i, void *ctx)
{
    (void)i; (void)ctx;
    if (!v[0]) return;
    int a = app_find(v);
    if (a >= 0) { g_apps[a].hidden = 1; return; }
    s_hidden = realloc(s_hidden, sizeof *s_hidden * (s_nhidden + 1));
    snprintf(s_hidden[s_nhidden++], 64, "%s", v);
}
static void on_shown(const char *v, int i, void *ctx)
{
    (void)i; (void)ctx;
    int a = app_find(v);
    if (a >= 0) g_apps[a].shown = 1;
}
static void on_top(js_t *j, const char *key, void *ctx)
{
    (void)ctx;
    if (!strcmp(key, "favorites")) { memset(g_cfg.fav, 0, sizeof g_cfg.fav); js_str_array(j, on_fav, NULL); s_had_favs = 1; }
    else if (!strcmp(key, "hidden")) js_str_array(j, on_hidden, NULL);
    else if (!strcmp(key, "shown")) js_str_array(j, on_shown, NULL);
    else if (!strcmp(key, "categories")) js_obj(j, on_cat, NULL);
    else if (!strcmp(key, "counts")) js_obj(j, on_count, NULL);
    else if (!strcmp(key, "used")) js_obj(j, on_used, NULL);
    else if (!strcmp(key, "picks")) js_obj(j, on_pick, NULL);
    else if (!strcmp(key, "sort")) { if (*j->p == '"') js_str(j, g_cfg.sort, sizeof g_cfg.sort); }
    else if (!strcmp(key, "fill_favorites")) {
        if (!strncmp(j->p, "true", 4)) { g_cfg.fill_favorites = 1; j->p += 4; }
        else if (!strncmp(j->p, "false", 5)) { g_cfg.fill_favorites = 0; j->p += 5; }
    }
    else if (!strcmp(key, "last")) { if (*j->p == '"') js_str(j, g_cfg.last, sizeof g_cfg.last); }
    else if (!strcmp(key, "wallpaper")) { if (*j->p == '"') js_str(j, g_cfg.wallpaper, sizeof g_cfg.wallpaper); }
    else if (!strcmp(key, "accent")) { if (*j->p == '"') js_str(j, g_cfg.accent, sizeof g_cfg.accent); }
    else if (!strcmp(key, "dark_time")) js_int(j, &g_cfg.dark_time);
    else if (!strcmp(key, "dim_time")) js_int(j, &g_cfg.dim_time);
    else if (!strcmp(key, "backlight_off")) { if (*j->p == '"') js_str(j, g_cfg.backlight_off, sizeof g_cfg.backlight_off); }
    else if (!strcmp(key, "off_time")) js_int(j, &g_cfg.off_time);
    else if (!strcmp(key, "batt_off")) js_int(j, &g_cfg.batt_off);
    else if (!strcmp(key, "bt_named_only")) {
        if (!strncmp(j->p, "true", 4)) { g_cfg.bt_named_only = 1; j->p += 4; }
        else if (!strncmp(j->p, "false", 5)) { g_cfg.bt_named_only = 0; j->p += 5; }
        else js_skip(j);
    }
    else if (!strcmp(key, "sounds")) {
        if (!strncmp(j->p, "true", 4)) { g_cfg.sounds = 1; j->p += 4; }
        else if (!strncmp(j->p, "false", 5)) { g_cfg.sounds = 0; j->p += 5; }
    }
    else if (!strcmp(key, "lockpic")) { if (*j->p == '"') js_str(j, g_cfg.lockpic, sizeof g_cfg.lockpic); }
    else if (!strcmp(key, "lock")) { if (*j->p == '"') js_str(j, g_cfg.lock, sizeof g_cfg.lock); }
    else if (!strcmp(key, "brightness")) js_int(j, &g_cfg.brightness);
    else if (!strcmp(key, "grid_cols")) js_int(j, &g_cfg.grid_cols);
    else if (!strcmp(key, "grid_rows")) js_int(j, &g_cfg.grid_rows);
    else if (!strcmp(key, "tile_style")) { if (*j->p == '"') js_str(j, g_cfg.tile_style, sizeof g_cfg.tile_style); }
    else if (!strcmp(key, "tile_labels")) { if (*j->p == '"') js_str(j, g_cfg.tile_labels, sizeof g_cfg.tile_labels); }
    else if (!strcmp(key, "tile_digits")) { if (*j->p == '"') js_str(j, g_cfg.tile_digits, sizeof g_cfg.tile_digits); }
    else if (!strcmp(key, "start_tab")) { if (*j->p == '"') js_str(j, g_cfg.start_tab, sizeof g_cfg.start_tab); }
    else if (!strcmp(key, "last_tab")) js_int(j, &g_cfg.last_tab);
    else if (!strcmp(key, "wall_dim")) js_int(j, &g_cfg.wall_dim);
    else if (!strcmp(key, "tabs")) { s_had_tabs = 1; s_tabs_in_n = 0; js_str_array(j, on_tab_name, NULL); }
    else if (!strcmp(key, "tab_defaults")) js_str_array(j, on_target, NULL);
    else if (!strcmp(key, "tabs_always")) { int k = 0; s_tabs_vis_n[0] = 0; js_str_array(j, on_tab_vis, &k); }
    else if (!strcmp(key, "tabs_hidden")) { int k = 1; s_tabs_vis_n[1] = 0; js_str_array(j, on_tab_vis, &k); }
}

static void cfg_path(char *out, size_t cap)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    if (x && *x) snprintf(out, cap, "%s/cardputerzero-launcher/config.json", x);
    else snprintf(out, cap, "%s/.config/cardputerzero-launcher/config.json", h ? h : "/tmp");
}

static void default_favorites(void)
{
    static const char *const want[10] = {"files", "music", "camera_app", "recorder", "compass",
                                         "ir-remote", "piano", "keyboard-guide"};
    int used[512] = {0}, n = 0;
    memset(g_cfg.fav, 0, sizeof g_cfg.fav);
    for (int i = 0; i < 10; i++) {
        int a = want[i] ? app_find(want[i]) : -1;
        if (a >= 0) { snprintf(g_cfg.fav[n++], 64, "%s", g_apps[a].id); used[a] = 1; }
    }
    for (int a = 0; a < g_napps && a < 512 && n < FAV_SLOTS; a++)   // fill the rest alphabetically
        if (!used[a] && !g_apps[a].builtin) snprintf(g_cfg.fav[n++], 64, "%s", g_apps[a].id);
}

static void reset_cfg_state(void)
{
    cats_init_defaults();
    for (int i = 0; i < g_napps; i++) {
        int c = cat_from_field(g_apps[i].cats);
        g_apps[i].cat_default = g_apps[i].builtin ? CAT_SYS : (c >= 0 ? c : cat_by_id(g_apps[i].id));
        g_apps[i].hidden = 0; g_apps[i].shown = 0; g_apps[i].count = 0; g_apps[i].last_used = 0; g_apps[i].cat = g_apps[i].cat_default;
    }
    s_nhidden = 0;
    s_npicks = 0;
    memset(&g_cfg, 0, sizeof g_cfg);
    g_cfg.dark_time = g_cfg.brightness = g_cfg.dim_time = g_cfg.off_time = g_cfg.sounds = g_cfg.bt_named_only = g_cfg.batt_off = -1;
    g_cfg.fill_favorites = 1;
}

void cat_reset_defaults(void)
{
    cats_init_defaults();
    for (int i = 0; i < g_napps; i++) {
        int c = cat_from_field(g_apps[i].cats);
        g_apps[i].cat_default = g_apps[i].builtin ? CAT_SYS : (c >= 0 ? c : cat_by_id(g_apps[i].id));
        g_apps[i].cat = g_apps[i].cat_default;
    }
    cfg_save();
}

static void apply_parsed_tabs(void)
{
    if (s_had_tabs && s_tabs_in_n > 0) {
        g_cat_n = s_tabs_in_n;
        for (int i = 0; i < g_cat_n; i++) {
            memcpy(g_cat_names[i], s_tabs_in[i], sizeof g_cat_names[i]);
            g_cat_names[i][sizeof g_cat_names[i] - 1] = 0;
            g_cat_vis[i] = CAT_VIS_AUTO;
        }
        for (int i = g_cat_n; i < CAT_MAX; i++) { g_cat_names[i][0] = 0; g_cat_vis[i] = CAT_VIS_AUTO; }
    }
    for (int i = 0; i < CAT_BUILTIN; i++) {
        int c = cat_find(s_targets[i]);
        if (c < 0) c = cat_find(CAT_DEFAULTS[i]);
        cat_target[i] = c >= 0 ? c : i < g_cat_n ? i : 0;
    }
    for (int i = 0; i < g_napps; i++) {
        app_t *a = &g_apps[i];
        int c = cat_from_field(a->cats);
        a->cat_default = a->cat = cat_target[a->builtin ? CAT_SYS : c >= 0 ? c : cat_by_id(a->id)];
    }
    for (int i = 0; i < s_tabs_vis_n[0]; i++) { int c = cat_find(s_tabs_vis_in[0][i]); if (c >= 0) g_cat_vis[c] = CAT_VIS_ALWAYS; }
    for (int i = 0; i < s_tabs_vis_n[1]; i++) { int c = cat_find(s_tabs_vis_in[1][i]); if (c >= 0) g_cat_vis[c] = CAT_VIS_HIDDEN; }
    for (int i = 0; i < s_cat_ov_n; i++) {
        int c = cat_find(s_cat_ov[i].cat);
        if (c >= 0 && s_cat_ov[i].app >= 0 && s_cat_ov[i].app < g_napps) g_apps[s_cat_ov[i].app].cat = c;
    }
    // Clamp numeric customization values safely
    if (g_cfg.grid_cols && (g_cfg.grid_cols < 2 || g_cfg.grid_cols > 6)) g_cfg.grid_cols = 0;
    if (g_cfg.grid_rows && (g_cfg.grid_rows < 1 || g_cfg.grid_rows > 3)) g_cfg.grid_rows = 0;
    if (g_cfg.wall_dim < 0 || g_cfg.wall_dim > 2) g_cfg.wall_dim = 0;
}

void picks_clear(void) { s_npicks = 0; }


int cfg_load(void)
{
    char path[512];
    cfg_path(path, sizeof path);
    FILE *f = fopen(path, "r");
    if (!f) {   // first start: defaults, written once
        g_cfg.first_run = 1;
        default_favorites();
        cfg_save();
        return CFG_FIRST;
    }
    static char buf[65536];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    int too_big = !feof(f);
    fclose(f);
    buf[n] = 0;
    s_had_favs = 0;
    s_had_tabs = 0;
    memset(s_targets, 0, sizeof s_targets);
    s_tabs_in_n = 0;
    s_tabs_vis_n[0] = s_tabs_vis_n[1] = 0;
    s_cat_ov_n = 0;
    cats_init_defaults();
    js_t j = {buf, 0};
    js_obj(&j, on_top, NULL);
    ws(&j);
    if (j.err || *j.p || too_big) {
        // Never overwrite a damaged file: keep it next to the new one and start from defaults.
        char bad[600];
        snprintf(bad, sizeof bad, "%s.bad-%ld", path, (long)time(NULL));
        if (rename(path, bad)) fprintf(stderr, "cardputerzero-launcher: cannot keep %s: %s\n", path, strerror(errno));
        else fprintf(stderr, "cardputerzero-launcher: damaged %s kept as %s\n", path, bad);
        reset_cfg_state();
        default_favorites();
        cfg_save();
        return CFG_BROKEN;
    }
    apply_parsed_tabs();
    if (!s_had_favs) { default_favorites(); cfg_save(); }   // a hand-written file without slots
    return CFG_OK;
}

static void put_str(FILE *f, const char *s)
{
    fputc('"', f);
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') fputc('\\', f);
        if ((unsigned char)*s >= 0x20) fputc(*s, f);
    }
    fputc('"', f);
}

void cfg_save(void)
{
    char path[512], tmp[520];
    cfg_path(path, sizeof path);
    char *slash = strrchr(path, '/');
    *slash = 0;
    char parent[512];
    snprintf(parent, sizeof parent, "%s", path);
    char *ps = strrchr(parent, '/');
    if (ps) { *ps = 0; mkdir(parent, 0755); }
    mkdir(path, 0755);
    *slash = '/';
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "{\n  \"version\": 1,\n  \"favorites\": [");
    for (int i = 0; i < FAV_SLOTS; i++) {
        if (i) fputs(", ", f);
        if (g_cfg.fav[i][0]) put_str(f, g_cfg.fav[i]); else fputs("null", f);
    }
    fprintf(f, "],\n  \"categories\": {");
    int first = 1;
    for (int i = 0; i < g_napps; i++)
        if (g_apps[i].cat != g_apps[i].cat_default) {
            fputs(first ? "\n    " : ",\n    ", f); first = 0;
            put_str(f, g_apps[i].id); fputs(": ", f); put_str(f, cat_name(g_apps[i].cat));
        }
    fprintf(f, "%s},\n  \"hidden\": [", first ? "" : "\n  ");
    first = 1;
    for (int i = 0; i < g_napps; i++)
        if (g_apps[i].hidden) { if (!first) fputs(", ", f); first = 0; put_str(f, g_apps[i].id); }
    for (int i = 0; i < s_nhidden; i++) { if (!first) fputs(", ", f); first = 0; put_str(f, s_hidden[i]); }
    fprintf(f, "],\n  \"shown\": [");
    first = 1;
    for (int i = 0; i < g_napps; i++)
        if (g_apps[i].shown && (g_apps[i].al_hidden || g_apps[i].hidden_default)) { if (!first) fputs(", ", f); first = 0; put_str(f, g_apps[i].id); }
    fprintf(f, "],\n  \"last\": ");
    put_str(f, g_cfg.last);
    fprintf(f, ",\n  \"wallpaper\": ");
    put_str(f, g_cfg.wallpaper[0] ? g_cfg.wallpaper : "auto");
    if (g_cfg.accent[0]) { fprintf(f, ",\n  \"accent\": "); put_str(f, g_cfg.accent); }
    fprintf(f, ",\n  \"fill_favorites\": %s", g_cfg.fill_favorites ? "true" : "false");
    fprintf(f, ",\n  \"sort\": ");
    put_str(f, g_cfg.sort[0] ? g_cfg.sort : "az");
    fprintf(f, ",\n  \"picks\": {");
    for (int i = 0; i < s_npicks; i++) {
        fputs(i ? ",\n    " : "\n    ", f);
        put_str(f, s_picks[i].q); fputs(": ", f); put_str(f, s_picks[i].id);
    }
    fprintf(f, "%s}", s_npicks ? "\n  " : "");
    fprintf(f, ",\n  \"lock\": ");
    put_str(f, g_cfg.lock[0] ? g_cfg.lock : "auto");
    if (g_cfg.dark_time >= 0) fprintf(f, ",\n  \"dark_time\": %d", g_cfg.dark_time);
    if (g_cfg.dim_time >= 0) fprintf(f, ",\n  \"dim_time\": %d", g_cfg.dim_time);
    if (g_cfg.backlight_off[0]) { fprintf(f, ",\n  \"backlight_off\": "); put_str(f, g_cfg.backlight_off); }
    if (g_cfg.off_time >= 0) fprintf(f, ",\n  \"off_time\": %d", g_cfg.off_time);
    if (g_cfg.batt_off >= 0) fprintf(f, ",\n  \"batt_off\": %d", g_cfg.batt_off);
    if (g_cfg.bt_named_only >= 0) fprintf(f, ",\n  \"bt_named_only\": %s", g_cfg.bt_named_only ? "true" : "false");
    if (g_cfg.sounds >= 0) fprintf(f, ",\n  \"sounds\": %s", g_cfg.sounds ? "true" : "false");
    if (g_cfg.lockpic[0]) { fprintf(f, ",\n  \"lockpic\": "); put_str(f, g_cfg.lockpic); }
    if (g_cfg.brightness >= 0) fprintf(f, ",\n  \"brightness\": %d", g_cfg.brightness);
    if (g_cfg.grid_cols) fprintf(f, ",\n  \"grid_cols\": %d", g_cfg.grid_cols);
    if (g_cfg.grid_rows) fprintf(f, ",\n  \"grid_rows\": %d", g_cfg.grid_rows);
    if (g_cfg.tile_style[0]) { fprintf(f, ",\n  \"tile_style\": "); put_str(f, g_cfg.tile_style); }
    if (g_cfg.tile_labels[0]) { fprintf(f, ",\n  \"tile_labels\": "); put_str(f, g_cfg.tile_labels); }
    if (g_cfg.tile_digits[0]) { fprintf(f, ",\n  \"tile_digits\": "); put_str(f, g_cfg.tile_digits); }
    if (g_cfg.start_tab[0]) { fprintf(f, ",\n  \"start_tab\": "); put_str(f, g_cfg.start_tab); }
    if (g_cfg.last_tab > 0) fprintf(f, ",\n  \"last_tab\": %d", g_cfg.last_tab);
    if (g_cfg.wall_dim > 0) fprintf(f, ",\n  \"wall_dim\": %d", g_cfg.wall_dim);
    // Write custom tabs whenever modified from defaults
    int tabs_custom = g_cat_n != CAT_BUILTIN;
    for (int i = 0; !tabs_custom && i < CAT_BUILTIN; i++)
        if (strcmp(g_cat_names[i], CAT_DEFAULTS[i])) tabs_custom = 1;
    if (tabs_custom) {
        fprintf(f, ",\n  \"tabs\": [");
        for (int i = 0; i < g_cat_n; i++) { if (i) fputs(", ", f); put_str(f, g_cat_names[i]); }
        fputc(']', f);
    }
    for (int i = 0; i < CAT_BUILTIN; i++) {
        if (cat_target[i] == cat_find(CAT_DEFAULTS[i])) continue;
        fprintf(f, ",\n  \"tab_defaults\": [");
        for (int k = 0; k < CAT_BUILTIN; k++) { if (k) fputs(", ", f); put_str(f, cat_name(cat_target[k])); }
        fputc(']', f);
        break;
    }
    int has_always = 0, has_hidden = 0;
    for (int i = 0; i < g_cat_n; i++) { if (g_cat_vis[i] == CAT_VIS_ALWAYS) has_always = 1; if (g_cat_vis[i] == CAT_VIS_HIDDEN) has_hidden = 1; }
    if (has_always) {
        fprintf(f, ",\n  \"tabs_always\": [");
        int k = 0;
        for (int i = 0; i < g_cat_n; i++) if (g_cat_vis[i] == CAT_VIS_ALWAYS) { if (k++) fputs(", ", f); put_str(f, g_cat_names[i]); }
        fputc(']', f);
    }
    if (has_hidden) {
        fprintf(f, ",\n  \"tabs_hidden\": [");
        int k = 0;
        for (int i = 0; i < g_cat_n; i++) if (g_cat_vis[i] == CAT_VIS_HIDDEN) { if (k++) fputs(", ", f); put_str(f, g_cat_names[i]); }
        fputc(']', f);
    }
    fprintf(f, ",\n  \"counts\": {");
    first = 1;
    for (int i = 0; i < g_napps; i++)
        if (g_apps[i].count) {
            fputs(first ? "\n    " : ",\n    ", f); first = 0;
            put_str(f, g_apps[i].id); fprintf(f, ": %d", g_apps[i].count);
        }
    fprintf(f, "%s},\n  \"used\": {", first ? "" : "\n  ");
    first = 1;
    for (int i = 0; i < g_napps; i++)
        if (g_apps[i].last_used) {
            fputs(first ? "\n    " : ",\n    ", f); first = 0;
            put_str(f, g_apps[i].id); fprintf(f, ": %lld", g_apps[i].last_used);
        }
    fprintf(f, "%s}\n}\n", first ? "" : "\n  ");
    // only replace the old file with a complete new one (full SD card, power loss while writing)
    int ok = !ferror(f) && fflush(f) == 0 && fsync(fileno(f)) == 0;
    if (fclose(f) == 0 && ok) rename(tmp, path);
    else { unlink(tmp); fprintf(stderr, "launcher: config not saved (%s)\n", strerror(errno)); }
}

void cfg_set_cat(app_t *a, int cat) { a->cat = (cat + g_cat_n) % g_cat_n; cfg_save(); }

// ---- APPLaunch settings (read only): ~/.config/cardputerzero/config.json ----
// Settings > Apps stores 0 under each app's key for apps switched off. The launcher never writes it.
int g_al_dark_time = -1, g_al_brightness = -1, g_al_volume = -1;

static void on_al(js_t *j, const char *key, void *ctx)
{
    (void)ctx;
    int v;
    if (!strcmp(key, "dark_time")) { js_int(j, &g_al_dark_time); return; }
    if (!strcmp(key, "brightness")) { js_int(j, &g_al_brightness); return; }
    if (!strcmp(key, "volume")) { js_int(j, &g_al_volume); return; }
    if (strncmp(key, "app_", 4)) return;
    ws(j);
    if (*j->p == '-' || isdigit((unsigned char)*j->p)) {
        if (js_int(j, &v) || v != 0) return;
        for (int i = 0; i < g_napps; i++)
            if (g_apps[i].alkey[0] && !strcmp(g_apps[i].alkey, key)) g_apps[i].al_hidden = 1;
    }
}

void applaunch_settings_load(void)
{
    const char *h = getenv("HOME");
    char path[512];
    snprintf(path, sizeof path, "%s/.config/cardputerzero/config.json", h ? h : "/tmp");
    FILE *f = fopen(path, "r");
    if (!f) return;
    static char buf[65536];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    js_t j = {buf, 0};
    js_obj(&j, on_al, NULL);
}

void app_toggle_hidden(app_t *a)
{
    if (app_hidden(a)) { a->hidden = 0; if (a->al_hidden || a->hidden_default) a->shown = 1; }
    else { a->hidden = 1; a->shown = 0; }
    cfg_save();
}

// After an uninstall: free the slot, clear the config entries, take the app out of the list.
void app_forget(const char *id)
{
    for (int i = 0; i < FAV_SLOTS; i++) if (!strcmp(g_cfg.fav[i], id)) g_cfg.fav[i][0] = 0;
    if (!strcmp(g_cfg.last, id)) g_cfg.last[0] = 0;
    for (int i = 0; i < s_nhidden; i++)
        if (!strcmp(s_hidden[i], id)) { memmove(s_hidden[i], s_hidden[i + 1], (size_t)(s_nhidden - i - 1) * 64); s_nhidden--; i--; }
    int a = app_find(id);
    if (a >= 0) {
        free(g_apps[a].ic36.px); free(g_apps[a].ic32.px); free(g_apps[a].ic25.px); free(g_apps[a].ic24.px);
        memmove(&g_apps[a], &g_apps[a + 1], sizeof(app_t) * (size_t)(g_napps - a - 1));
        g_napps--;
    }
    cfg_save();   // categories, counts, hidden and shown are only written for installed apps
}
