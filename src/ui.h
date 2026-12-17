// The launcher's screens: state and functions shared between main.c and the screen units
// (fb.c, display.c, draw.c, grid.c, search.c, menu.c, help.c, launch.c, checks.c). launcher.h
// holds what the lower layers (gfx, apps, wall, sys, pkg) offer; settings.h the settings units.
#pragma once
#include "launcher.h"
#include <linux/input.h>
#include <signal.h>
#include <stdio.h>
#include <time.h>

#define HEAD_H 18
#define HINT_H 16

// one line per event on stderr (the journal when run as a service), with the time
#define LOGS(...) do { time_t lt_ = time(NULL); char ts_[16]; strftime(ts_, sizeof ts_, "%H:%M:%S", localtime(&lt_)); \
    fprintf(stderr, "launcher %s: ", ts_); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } while (0)

// ---- main.c: options, the screen stack, render and status ----
extern const char launcher_version[];
extern int opt_standalone, opt_grab;
// The grid is always at the bottom; every other screen is pushed on top of the one it was opened
// from, and leaving it (ESC, or the screen's own way out) pops exactly that one. Settings pages are
// entries of their own and keep the selection to come back to. The order matches the mode= names
// in the status file.
enum { S_GRID, S_SEARCH, S_MENU, S_HELP, S_UNINST, S_SETTINGS, S_QUICK };
typedef struct { int id, page, sel, row; } screen_t;   // page, sel, row (id of the selected row): settings
screen_t *screen_top(void);
int screen_id(void);      // the screen on top
int screen_under(void);   // the screen below it, -1 for none
void screen_push(int id);
void screen_pop(void);    // the grid itself is never popped
void screen_reset(void);  // back to the grid alone
extern volatile sig_atomic_t g_quit;
extern int kbd_missing;
long long now_ms(void);
void render(long long now);
void write_status(const char *app);
int is_device_key(int code);
void device_key(int code);

// ---- fb.c: framebuffer, keyboard, key mapping ----
extern int fb_line;
extern uint8_t *fb_mem;
extern int kbd_fd, g_shift;
int fb_open(void);
void fb_close(void);
void fb_present(void);
void fb_blank(int off);
void fb_black(void);
int kbd_open(int grab);
void kbd_close(void);
const char *key_char(int code);
int key_char_shift(int code, int shift);   // full text-field input (Shift + M5 Sym layer), 0 if none
int digit_pos(int code);   // KEY_1..KEY_0 → 0..9

// ---- display.c: battery, dimming and display off, lock screen, empty-battery countdown ----
extern int batt_pct, batt_chg, batt_dis;
extern long batt_ua, batt_uv;
extern char batt_status[24];
extern long long batt_next;
extern int crit_active, crit_cancel_pct;
extern long long crit_until;
extern int screen_off, dimmed, user_bl;
extern long long last_input, dark_ms, dim_ms, dim_since;
extern int g_locked, lock_armed;
extern long long lock_vis_until;
void read_line(const char *path, char *out, size_t cap);
void read_battery(void);
int batt_off_pct(void);
int batt_critical(void);
int user_brightness(void);
void display_dim(void);
void display_off(void);
void display_on(void);
int lock_off_ms(void);
int sounds_on(void);
void play_sound(const char *file);
void reap_children(void);
void lock_now(void);
void render_lock(void);
void render_crit(long long now);

// ---- draw.c: header, hint bar, toast, OSD, shared drawing ----
extern char big_note[48];
extern long long big_note_until, toast_until, osd_until;
extern char g_hint_keys[96];
extern int g_hint_over;
extern int g_audio_muted, hdr_wifi, hdr_bt, hdr_5v, hdr_adb;
void hdr_status_refresh(void);
void show_toast(const char *msg);
void osd_show(const char *title, int pct, int muted);
void draw_osd(void);
void pill(int x, int y, int w, int h, uint32_t c);
void draw_header(void);
void draw_hints4(const char *const *kt, int n, const char *right);
void draw_hints(const char *k1, const char *t1, const char *k2, const char *t2, const char *k3, const char *t3,
                const char *right);
void draw_app_icon(app_t *a, int idx, int x, int y, int size);
void center_note(const char *l1, const char *l2);
void draw_name_line(int x, int base, const char *s, int maxw, uint32_t c, const char *hl);

// ---- grid.c: tabs, the tile grid, favourites ----
#define TAB_MAX (2 + CAT_MAX)
enum { TAB_FAV, TAB_ALL };
#define V_BEYOND (-2)   // view_at(): past the end of this tab
#define V_EMPTY  (-1)   // empty favourite slot
#define V_MISSING (-3)  // favourite slot naming an app that is not installed
extern int tab, tab_page[TAB_MAX], tab_sel[TAB_MAX];
extern int view[512], nview;
extern unsigned char view_sugg[512];   // ★ tab: slot shows a suggestion, not a saved favourite
extern const char *const SORT_LABEL[3], *const SORT_KEY[3];
// Tile layout, see grid.c (defaults: 5 cols x 2 rows = 60x64 tiles)
#define TILE_W 60
#define TILE_H 64
#define TILE_TEXT_W 54   // 3 px padding each side
#define TILE_ICON 32
#define TILE_ICON_Y 5
typedef struct {
    int cols, rows, per_page;
    int ox, oy, tile_w, tile_h, gap_x, gap_y;
    int text_w, icon_sz, icon_y, max_lines;
} grid_geom_t;
typedef struct { const font_t *f; int lines; char l1[64], l2[64]; } name_fit_t;
int tab_n(void);
const char *tab_label(int t);
int tab_shown(int t);
int grid_cols(void);
int grid_rows(void);
int grid_per_page(void);
void grid_geom(grid_geom_t *g);
int tile_style_mode(void);
int tile_labels_mode(void);
int tile_digits_mode(void);
int start_tab_mode(void);
void grid_apply_start_tab(void);
int sort_mode(void);
void build_view(void);
int pages(void);
int view_at(int pos);
int fav_slot(int app);
name_fit_t fit_name(const char *s, int maxw, int max_lines);
void draw_grid(void);
void grid_hints(void);
void key_grid(int code);
void select_app(int a);
void assign_slot(int app, int p);

// ---- search.c ----
extern char query[32];
extern int hits[512], nhits, hit_sel, pick_slot;   // pick_slot: search fills this favourite slot
void run_search(void);
void search_keep(int app);
void open_search(int slot);
void draw_search(long long now);
void search_hints(void);
void key_search(int code, int repeat);

// ---- menu.c: app menu and uninstall ----
extern int menu_sugg_slot;
void open_menu(int app);
void draw_menu(void);
void menu_hints(void);
void key_menu(int code);
void draw_uninst(void);
void uninst_hints(void);
void key_uninst(int code, int repeat);

// ---- help.c ----
#define HELP_PAGES 3
extern int help_page;
void draw_help(void);
void help_hints(void);
void key_help(int code);

// ---- quick.c: device quick controls overlay ----
void open_quick(void);
void draw_quick(void);
void quick_hints(void);
void key_quick(int code, int repeat);

// ---- launch.c ----
void launch(int idx);

// ---- checks.c: --layout-check and --hint-check ----
int layout_check(void);
int hint_check(void);
