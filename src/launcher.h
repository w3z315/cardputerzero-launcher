// The launcher: app launcher for the M5Stack CardputerZero (320x170 RGB565 framebuffer, evdev keys).
#pragma once
#include <stdint.h>
#include <stddef.h>

#define SCR_W 320
#define SCR_H 170

// ---- colours (0xRRGGBB) ----
#define C_HEAD    0x161A28
#define C_BG      0x0A0C14
#define C_TILE    0x1A1F30
// accent and selection fill follow the wallpaper (see wall.c); defaults #FFB02E / #3C2C0A
extern uint32_t g_accent, g_sel_bg;
#define C_ACCENT  g_accent
#define C_SEL_BG  g_sel_bg
#define C_TEXT    0xEBEEF5
#define C_MUTED   0x8C94A8
#define C_LINE    0x5C6688   // >= 3:1 against C_BG and C_HEAD (empty slots, menu frame)
#define C_EDGE    0x7C86AA   // tile and panel edges over the wallpaper, >= 3:1 against it
#define C_PILL    0x262C42
#define C_BATT    0x6A4FD6
#define C_BATT_LO 0xC8364A
#define C_ONACC   0x1A1205

// ---- fonts (pre-rendered, see tools/gen_font.py) ----
typedef struct { uint16_t cp; int8_t adv, x0, y0; uint8_t w, h; uint32_t off; } glyph_t;
typedef struct { int n, ascent, descent; const glyph_t *g; const uint8_t *bits; } font_t;
extern const font_t *F_SMALL, *F_COND, *F_TAB, *F_DIGIT, *F_TEXT, *F_BOLD, *F_TITLE, *F_INPUT, *F_S9, *F_COND10, *F_COND9, *F_BIG;

// ---- icons: premultiplied RGBA, square ----
typedef struct { int size; uint8_t *px; } icon_t;

// ---- gfx.c ----
extern uint16_t g_back[SCR_H][SCR_W];
void gfx_clear(uint32_t c);
void gfx_rect(int x, int y, int w, int h, uint32_t c);
void gfx_rect_a(int x, int y, int w, int h, uint32_t c, int alpha);
void gfx_rrect(int x, int y, int w, int h, float r, uint32_t c);
void gfx_rrect_a(int x, int y, int w, int h, float r, uint32_t c, int alpha);
void gfx_rrect_stroke_a(int x, int y, int w, int h, float r, float t, uint32_t c, int alpha);
void gfx_rrect_stroke(int x, int y, int w, int h, float r, float t, uint32_t c);
void gfx_dashed_rrect(int x, int y, int w, int h, uint32_t c);
void gfx_dim(int x, int y, int w, int h, int keep256);
int gfx_text(const font_t *f, int x, int base, const char *s, uint32_t c);
int gfx_text_w(const font_t *f, const char *s);
// Draw s into at most maxw pixels, cutting with "…" when needed. Returns width drawn.
int gfx_text_fit(const font_t *f, int x, int base, const char *s, int maxw, uint32_t c);
void gfx_icon(const icon_t *ic, int x, int y);
void gfx_text_ink(const font_t *f, const char *s, int *left, int *right);
void gfx_text_center(const font_t *f, int cx, int base, const char *s, uint32_t c);
void icon_ink(const icon_t *ic, int *left, int *right);
int icon_load(const char *path, int size, icon_t *out);  // 0 on success
uint8_t *img_load_rgba(const char *path, int *w, int *h);
void img_free(uint8_t *p);
void gfx_initials(const char *name, int x, int y, int size, uint32_t seed);

// ---- apps.c ----
#define CAT_MAX 8
enum { CAT_RADIO, CAT_TOOL, CAT_GAME, CAT_SYS, CAT_BUILTIN = 4 };
enum { CAT_VIS_AUTO, CAT_VIS_ALWAYS, CAT_VIS_HIDDEN };
extern const char *const CAT_DEFAULTS[CAT_BUILTIN];
extern char g_cat_names[CAT_MAX][24];
extern unsigned char g_cat_vis[CAT_MAX];
extern int g_cat_n;
#define FAV_SLOTS 10

typedef struct {
    char id[64];          // file name without .desktop
    char name[64];
    char exec[512];
    char icon[256];       // as written in the .desktop file
    char comment[160];
    char cats[128];       // raw Categories=
    int terminal, sysplause;
    int cat_default, cat; // effective category (override applied)
    int hidden, count;    // hidden: set in the launcher
    long long last_used;  // epoch seconds of the last start from the launcher
    int al_hidden, shown; // al_hidden: switched off in APPLaunch settings; shown: the launcher overrides that
    int builtin, hidden_default;
    char alkey[80];       // APPLaunch settings key
    const char *needs_cap; // "CC1101-Cap" or NULL
    char pkg[64];          // owning Debian package, looked up when the menu opens
    int pkg_state;         // 0 not looked up, 1 can be removed, -1 not offered (pkg_why says why)
    char pkg_why[96];
    long long mtime;      // .desktop write time = APPLaunch's order for installed apps
    icon_t ic36, ic32, ic25, ic24;
    int ic_state;         // 0 not tried, 1 loaded, -1 failed
} app_t;

typedef struct {
    char fav[FAV_SLOTS][64];
    char last[64];
    char wallpaper[256];   // "auto" (default), "none" or a path
    char accent[16];       // "#RRGGBB" or empty = from the wallpaper
    char lockpic[256];     // lock screen picture: "auto" (APPLaunch's lockscreen.png) or a path
    int off_time;          // seconds the lock screen stays lit, -1 = 15
    int sounds;            // lock/unlock sounds, -1 = on
    char backlight_off[8]; // "pwm0" (default): PWM at 0 %, "min": level 1 only
    char lock[16];         // "auto" (lock after dark_time), "manual" (TAB only) or "off"
    char sort[16];         // "az" (default), "haeufig", "zuletzt": order in Alle and the categories
    int fill_favorites;    // fill empty favourite slots with the most used apps (shown only, not saved)
    int dim_time;          // seconds dimmed before locking / going dark, -1 = 20
    int dark_time;         // seconds until the display goes off, 0 = never, -1 = from APPLaunch
    int brightness;        // last brightness set in the launcher, -1 = from APPLaunch
    int batt_off;          // power off at or below this battery %, 0 = never, -1 = 3
    int bt_named_only;     // Bluetooth scan lists only devices with a name, -1 = yes
    int grid_cols;         // 2..6, 0 = default (5)
    int grid_rows;         // 1..3, 0 = default (2)
    char tile_style[16];   // "glass" (default), "solid", "outline", "minimal"
    char tile_labels[16];  // "always" (default), "selected"
    char tile_digits[16];  // "always" (default), "fav", "off"
    char start_tab[16];    // "fav" (default), "all", "last"
    int last_tab;          // remembered tab index when start_tab == "last"
    int wall_dim;          // 0 = normal (default), 1 = dark, 2 = darker
    int first_run;
} cfg_t;

extern app_t *g_apps;
extern int g_napps;
extern cfg_t g_cfg;
extern const char *g_root;    // /usr/share/APPLaunch or $LAUNCHER_ROOT

void apps_load(void);
int apps_reload_if_changed(void);
int app_find(const char *id);
void app_icons(app_t *a);
enum { CFG_OK, CFG_FIRST, CFG_BROKEN };
int cfg_load(void);
void fold(const char *s, char *out, size_t cap, int mode);
extern int g_al_dark_time, g_al_brightness, g_al_volume;
void applaunch_settings_load(void);   // call before cfg_load
void cfg_save(void);
void cfg_set_cat(app_t *a, int cat);   // records override when it differs from default
const char *cat_name(int c);
int cat_find(const char *name);
int cat_add(const char *name);
int cat_rename(int idx, const char *name);
void cat_move(int idx, int dir);
int cat_delete(int idx);
void cat_reset_defaults(void);
int search(const char *q, int *out, int max);   // returns hit count (out gets indexes)
int app_cmp_name(const void *a, const void *b);
static inline int app_hidden(const app_t *a) { return a->hidden || ((a->al_hidden || a->hidden_default) && !a->shown); }
void app_toggle_hidden(app_t *a);

// ---- wall.c: launcher background derived from the lock-screen picture ----
extern int g_has_wall;
void wall_load(const char *setting, const char *accent);   // setting: "auto", "none" or a path
void wall_set_accent(const char *accent);                  // instant accent change without reloading PNG
void wall_set_dim(int dim);                                // 0 = normal, 1 = dark, 2 = darker
void wall_blit(void);
void lock_blit(void);
void lock_load(const char *setting);                        // "auto" (lockscreen.png) or a path                                        // the lock picture, unchanged, at y 20..169
extern int g_has_lockpic;                                        // copy the prepared background into g_back

// ---- sys.c: backlight, volume, screenshots ----
int bl_read(void);                 // percent, -1 when unavailable
int bl_write(int pct);
int bl_pwm_read(int *l, int *h);
int bl_pwm_dark(void);           // backlight PWM running at 0 %: really dark (0 = done)
int bl_pwm_matches(int pct);
typedef struct { int id; char name[64]; int active; } audio_sink_t;
int vol_change(int delta, int *muted);   // returns the new volume in percent or -1
int vol_toggle_mute(int *muted);
int vol_set(int pct);
int vol_get(int *muted);
int vol_sinks(audio_sink_t *out, int max);
int vol_set_sink(int id);
int png_save_rgb565(const char *path, const uint16_t *px, int w, int h);
int screenshot_save(const uint16_t *px, char *out, size_t cap);

// ---- pkg.c: Debian packages (uninstall) ----
typedef struct { char name[64], version[64]; long size_kb; int essential; char desktops[8][64]; int ndesktops; } pkg_info_t;
int pkg_name_ok(const char *s);
int run_cmd(char *const argv[], const char *input, char *out, size_t cap, int timeout_ms);
int run_cmd_ex(char *const argv[], const char *input, char *out, size_t cap, int timeout_ms, int keep_running);   // execv, no shell
int pkg_of_file(const char *path, char *pkg, size_t cap);
int pkg_info(const char *pkg, pkg_info_t *pi);
int pkg_remove(const char *pkg, const char *password, char *msg, size_t cap);
enum { SUDO_NEED_PW = 1000, SUDO_BAD_PW = 1001 };
int pkg_version(const char *pkg, char *out, size_t cap);
int sudo_cmd(const char *const cmd[], const char *password, char *out, size_t cap, int timeout_ms);
void app_forget(const char *id);   // drop an uninstalled app from the list and the config

// learning search: which app was started for a query (most recent last, at most PICKS_MAX)
#define PICKS_MAX 32
void pick_remember(const char *query, const char *id);
void picks_clear(void);
int app_is_new(const app_t *a);   // installed less than 3 days ago and never started
