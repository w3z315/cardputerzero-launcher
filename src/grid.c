// The home screen: tabs (★, All, categories), their app lists and sort orders, the tile grid and
// its keys, and putting apps on favourite slots.
#define _GNU_SOURCE
#include "ui.h"
#include "settings.h"
#include <stdlib.h>
#include <string.h>

int tab = TAB_FAV;
int tab_page[TAB_MAX], tab_sel[TAB_MAX];
int view[512], nview;
unsigned char view_sugg[512];   // ★ tab: slot shows a suggestion, not a saved favourite
static int clear_armed = -1;            // favourite slot whose missing app is cleared by a second OK
static long long clear_until;

int tab_n(void) { return 2 + g_cat_n; }
const char *tab_label(int t)
{
    if (t == TAB_FAV) return "★";
    if (t == TAB_ALL) return "All";
    return cat_name(t - 2);
}

int grid_cols(void) { return g_cfg.grid_cols >= 2 && g_cfg.grid_cols <= 6 ? g_cfg.grid_cols : 5; }
int grid_rows(void) { return g_cfg.grid_rows >= 1 && g_cfg.grid_rows <= 3 ? g_cfg.grid_rows : 2; }
int grid_per_page(void) { return grid_cols() * grid_rows(); }

int tile_style_mode(void)
{
    if (!strcmp(g_cfg.tile_style, "solid")) return 1;
    if (!strcmp(g_cfg.tile_style, "outline")) return 2;
    if (!strcmp(g_cfg.tile_style, "minimal")) return 3;
    return 0;   // "glass" (default)
}
int tile_labels_mode(void) { return !strcmp(g_cfg.tile_labels, "selected") ? 1 : 0; }
int tile_digits_mode(void)
{
    if (!strcmp(g_cfg.tile_digits, "fav")) return 1;
    if (!strcmp(g_cfg.tile_digits, "off")) return 2;
    return 0;   // "always" (default)
}
int start_tab_mode(void)
{
    if (!strcmp(g_cfg.start_tab, "all")) return 1;
    if (!strcmp(g_cfg.start_tab, "last")) return 2;
    return 0;   // "fav" (default)
}

void grid_apply_start_tab(void)
{
    int sm = start_tab_mode();
    if (sm == 1) tab = TAB_ALL;
    else if (sm == 2 && g_cfg.last_tab >= 0 && g_cfg.last_tab < tab_n() && tab_shown(g_cfg.last_tab))
        tab = g_cfg.last_tab;
    else tab = TAB_FAV;
    build_view();
}

// Pixel geometry for every (cols 2..6) x (rows 1..3) layout; 5x2 matches the original layout pixel for pixel.
void grid_geom(grid_geom_t *g)
{
    g->cols = grid_cols();
    g->rows = grid_rows();
    g->per_page = g->cols * g->rows;
    switch (g->cols) {
    case 2:  g->tile_w = 154; g->gap_x = 4; g->ox = 4; break;
    case 3:  g->tile_w = 100; g->gap_x = 6; g->ox = 4; break;
    case 4:  g->tile_w = 74;  g->gap_x = 4; g->ox = 6; break;
    case 6:  g->tile_w = 50;  g->gap_x = 2; g->ox = 5; break;
    default: g->tile_w = 60;  g->gap_x = 3; g->ox = 4; break;   // 5 cols (default)
    }
    switch (g->rows) {
    case 1:
        g->tile_h = 128; g->gap_y = 0; g->oy = HEAD_H + 3;
        g->icon_sz = 36; g->icon_y = 26; g->max_lines = 2;
        break;
    case 3:
        g->tile_h = 42;  g->gap_y = 2; g->oy = HEAD_H + 2;
        g->icon_sz = 24; g->icon_y = 3;  g->max_lines = 1;
        break;
    default:   // 2 rows (default)
        g->tile_h = 64;  g->gap_y = 3; g->oy = HEAD_H + 2;
        g->icon_sz = 32; g->icon_y = 5;  g->max_lines = 2;
        break;
    }
    g->text_w = g->tile_w - 6;   // 3 px padding each side
}

static int tab_count(int t)
{
    if (t == TAB_FAV) return FAV_SLOTS;
    int n = 0;
    for (int i = 0; i < g_napps; i++)
        if (!app_hidden(&g_apps[i]) && (t == TAB_ALL || g_apps[i].cat == t - 2)) n++;
    return n;
}
int tab_shown(int t)
{
    if (t == TAB_FAV || t == TAB_ALL) return 1;
    int c = t - 2;
    if (c < 0 || c >= g_cat_n) return 0;
    if (g_cat_vis[c] == CAT_VIS_HIDDEN) return 0;
    if (g_cat_vis[c] == CAT_VIS_ALWAYS) return 1;
    return tab_count(t) > 0;   // auto: hide empty categories
}

const char *const SORT_LABEL[3] = {"A–Z", "frequent", "recent"};
const char *const SORT_KEY[3] = {"az", "frequent", "recent"};
int sort_mode(void)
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

void build_view(void)
{
    if (tab < 0 || tab >= tab_n() || !tab_shown(tab)) tab = TAB_ALL;
    g_cfg.last_tab = tab;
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
    int pp = grid_per_page();
    int np = nview ? (nview + pp - 1) / pp : 1;
    if (tab_page[tab] >= np) tab_page[tab] = np - 1;
    int on_page = nview - tab_page[tab] * pp;
    if (on_page > pp) on_page = pp;
    if (tab_sel[tab] >= on_page) tab_sel[tab] = on_page > 0 ? on_page - 1 : 0;
}

int pages(void) { int pp = grid_per_page(); return nview ? (nview + pp - 1) / pp : 1; }
int view_at(int pos)
{
    int pp = grid_per_page();
    if (pos < 0 || pos >= pp) return V_BEYOND;
    int i = tab_page[tab] * pp + pos;
    return i < nview ? view[i] : V_BEYOND;
}
static int selected_app(void) { int a = view_at(tab_sel[tab]); return a >= 0 ? a : -1; }
static int on_page_count(void) { int pp = grid_per_page(), n = nview - tab_page[tab] * pp; return n > pp ? pp : n < 0 ? 0 : n; }

int fav_slot(int app)
{
    for (int i = 0; i < FAV_SLOTS; i++) if (!strcmp(g_cfg.fav[i], g_apps[app].id)) return i;
    return -1;
}

// Tile layout, the same for every tile: digit in the top-left corner, a 32 px icon centred at a
// fixed top edge, below it a text zone for up to two lines. All tiles use one type size (DejaVu 10);
// a name that does not fit even on two lines uses the condensed cut of the same size. A single
// word that is too long is hyphenated ("Fleder-/maus") rather than set smaller.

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

name_fit_t fit_name(const char *s, int maxw, int max_lines)
{
    const font_t *fonts[2] = {F_TAB, F_COND10};
    name_fit_t r = {0};
    for (int i = 0; i < 2; i++) {
        const font_t *f = fonts[i];
        if (ink_w(f, s) <= maxw) { r.f = f; r.lines = 1; snprintf(r.l1, 64, "%s", s); return r; }
        if (max_lines >= 2 && split_name(f, s, maxw, r.l1, r.l2)) { r.f = f; r.lines = 2; return r; }
    }
    // Measure and centre the same ellipsised label that the layout check sees.
    r.f = F_COND10; r.lines = 1;
    size_t n = strlen(s);
    do {
        if (n) n--;
        while (n && (((unsigned char)s[n] & 0xC0) == 0x80 || s[n - 1] == ' ')) n--;
        if (n + sizeof "…" > sizeof r.l1) continue;
        snprintf(r.l1, sizeof r.l1, "%.*s…", (int)n, s);
        if (ink_w(r.f, r.l1) <= maxw) break;
    } while (n);
    return r;
}

// Where the text baselines go for each row count.
static void tile_text_lines(const grid_geom_t *g, const name_fit_t *nf, int y, int *b1, int *b2)
{
    if (g->rows == 1) {
        if (nf->lines == 1) { *b1 = y + 84; *b2 = 0; }
        else { *b1 = y + 78; *b2 = y + 92; }
    } else if (g->rows == 3) {
        *b1 = y + 38; *b2 = 0;
    } else {
        if (nf->lines == 1) { *b1 = y + 53; *b2 = 0; }     // centred in the text zone y+39..y+62
        else { *b1 = y + 48; *b2 = y + 59; }
    }
}

static void tile_base(int x, int y, int w, int h, int sel)
{
    float r = h < 50 ? 5.f : 7.f;
    int st = tile_style_mode();
    if (sel) {
        int a = st == 1 ? 255 : st == 2 ? 150 : st == 3 ? 190 : (g_has_wall ? 240 : 255);
        gfx_rrect_a(x, y, w, h, r, C_SEL_BG, a);
        gfx_rrect_stroke(x, y, w, h, r, 2, C_ACCENT);
    } else if (st == 3) {   // minimal: floating icon + text, no box on unselected tiles
        return;
    } else if (st == 2) {   // outline: transparent fill + crisp border
        if (g_has_wall) gfx_rrect_a(x, y, w, h, r, C_BG, 90);
        gfx_rrect_stroke(x, y, w, h, r, 1, g_has_wall ? C_EDGE : C_LINE);
    } else if (st == 1) {   // solid: opaque tile even over wallpaper
        gfx_rrect(x, y, w, h, r, C_TILE);
        if (g_has_wall) gfx_rrect_stroke(x, y, w, h, r, 1, C_EDGE);
    } else if (g_has_wall) {   // glass (default)
        gfx_rrect_a(x, y, w, h, r, C_TILE, 170);
        gfx_rrect_stroke(x, y, w, h, r, 1, C_EDGE);
    } else {
        gfx_rrect(x, y, w, h, r, C_TILE);
    }
}

static void draw_tile(const grid_geom_t *g, int pos, int x, int y)
{
    int a = view_at(pos), sel = (screen_id() == S_GRID || screen_id() == S_SETTINGS) && pos == tab_sel[tab];
    int idx = tab_page[tab] * g->per_page + pos;
    int dm = tile_digits_mode();
    int show_digit = tab == TAB_FAV ? (idx < FAV_SLOTS && dm != 2) : (pos < 10 && dm == 0);
    int dval = tab == TAB_FAV ? (idx + 1) % 10 : (pos + 1) % 10;
    char digit[2] = {(char)('0' + dval), 0};
    int cx = x + g->tile_w / 2;
    float r = g->tile_h < 50 ? 5.f : 7.f;
    if (a == V_BEYOND) return;
    if (a == V_EMPTY || a == V_MISSING) {   // empty slot, or the app it names is gone
        if (g_has_wall) gfx_rrect_a(x, y, g->tile_w, g->tile_h, r, C_BG, 170);
        if (sel) gfx_rrect_stroke(x, y, g->tile_w, g->tile_h, r, 2, C_ACCENT);
        else gfx_dashed_rrect(x, y, g->tile_w, g->tile_h, C_LINE);
        if (show_digit) gfx_text(F_DIGIT, x + 4, y + 12, digit, sel ? C_ACCENT : C_MUTED);
        int cy = g->rows == 2 ? y + 36 : y + g->tile_h / 2 + 4;
        gfx_text_center(F_TAB, cx, cy, a == V_EMPTY ? "empty" : "missing", C_MUTED);
        if (a == V_MISSING && g->tile_h >= 50) {
            const char *id = g_cfg.fav[idx];
            int my = g->rows == 2 ? y + 52 : cy + 16;
            if (ink_w(F_COND9, id) <= g->text_w) gfx_text_center(F_COND9, cx, my, id, C_MUTED);
            else gfx_text_fit(F_COND9, x + 3, my, id, g->text_w, C_MUTED);
        }
        return;
    }
    app_t *ap = &g_apps[a];
    tile_base(x, y, g->tile_w, g->tile_h, sel);
    int show_lbl = tile_labels_mode() == 0 || sel;
    int isz = show_lbl ? g->icon_sz : (g->rows == 1 ? 36 : g->tile_w < 56 ? 24 : 32);
    int iy = show_lbl ? y + g->icon_y : y + (g->tile_h - isz) / 2;
    int ix = x + (g->tile_w - isz) / 2;
    draw_app_icon(ap, a, ix, iy, isz);
    if (show_lbl) {
        name_fit_t nf = fit_name(ap->name, g->text_w, g->max_lines);
        uint32_t tc = sel ? 0xFFFFFF : C_TEXT;
        int b1, b2;
        tile_text_lines(g, &nf, y, &b1, &b2);
        gfx_text_center(nf.f, cx, b1, nf.l1, tc);
        if (nf.lines == 2) gfx_text_center(nf.f, cx, b2, nf.l2, tc);
        if (g->rows == 1 && g->tile_w >= 100 && ap->comment[0]) {
            if (ink_w(F_COND10, ap->comment) <= g->text_w) gfx_text_center(F_COND10, cx, y + 112, ap->comment, C_MUTED);
            else gfx_text_fit(F_COND10, x + 3, y + 112, ap->comment, g->text_w, C_MUTED);
        }
    }
    if (ap->terminal) {   // needs a terminal, which only APPLaunch has: dimmed, with a ">_" mark
        gfx_dim(ix, iy, isz, isz, 110);
        gfx_text(F_COND9, x + g->tile_w - 14, y + 11, ">_", C_MUTED);
    } else if (app_is_new(ap)) {   // newly installed, never started: small accent dot top right
        gfx_rrect(x + g->tile_w - 10, y + 5, 6, 6, 3, C_ACCENT);
    }
    if (show_digit) {
        int sugg = tab == TAB_FAV && idx < nview && view_sugg[idx];
        uint32_t dc = tab != TAB_FAV ? (sel ? C_ACCENT : C_MUTED) : sugg ? (sel ? C_TEXT : C_MUTED) : C_ACCENT;
        gfx_text(F_DIGIT, x + (g->tile_w < 54 ? 3 : 4), y + (g->tile_h < 50 ? 11 : 12), digit, dc);
    }
}

void draw_grid(void)
{
    if (g_napps == 0) { center_note("No apps found", "in /usr/share/APPLaunch/applications"); return; }
    if (tab != TAB_FAV && nview == 0) {
        char m[64];
        snprintf(m, sizeof m, "No apps in %s", tab_label(tab));
        center_note(m, "TAB on an app → change category");
        return;
    }
    grid_geom_t g;
    grid_geom(&g);
    for (int pos = 0; pos < g.per_page; pos++) {
        int col = pos % g.cols, row = pos / g.cols;
        draw_tile(&g, pos, g.ox + col * (g.tile_w + g.gap_x), g.oy + row * (g.tile_h + g.gap_y));
    }
    int np = pages();
    if (np > 1) {   // page bar in the 2 px below the tiles: one segment per page, the current one lit
        int gap = np <= 78 ? 3 : 0;
        int w = (312 - gap * (np - 1)) / np;
        for (int i = 0; i < np; i++)
            gfx_rect(4 + i * (w + gap), HEAD_H + 2 + 131 + 1, w, 2, i == tab_page[tab] ? C_ACCENT : C_LINE);
    }
}

void grid_hints(void)
{
    int a = view_at(tab_sel[tab]);
    const char *sk = tab == TAB_FAV ? "Sort." : SORT_LABEL[sort_mode()];   // S works in every tab
    const char *pgr = NULL;   // the page shows as the bar under the tiles
    int pp = grid_per_page();
    if (g_napps == 0) draw_hints("fn+H", "Help", NULL, NULL, NULL, NULL, NULL);
    else if (a >= 0 && tab == TAB_FAV && view_sugg[tab_page[tab] * pp + tab_sel[tab]]) {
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

static void grid_move(int dx, int dy)
{
    int cols = grid_cols(), rows = grid_rows();
    int *sel = &tab_sel[tab], *page = &tab_page[tab];
    int col = *sel % cols, row = *sel / cols;
    if (dy) { row += dy; if (row < 0 || row >= rows) return; }
    if (dx) {
        col += dx;
        if (col >= cols) { if (*page + 1 >= pages()) return; (*page)++; col = 0; }
        else if (col < 0) { if (*page == 0) return; (*page)--; col = cols - 1; }
    }
    int pos = row * cols + col;
    if (view_at(pos) == V_BEYOND) {   // past the last app: clamp to the last tile of this page
        int last = on_page_count() - 1;
        if (last < 0 || dy) return;
        pos = last;
    }
    *sel = pos;
}

void select_app(int a)
{
    int target[3] = {tab, fav_slot(a) >= 0 ? TAB_FAV : -1, TAB_ALL};
    int keep = tab, pp = grid_per_page();
    for (int k = 0; k < 3; k++) {
        if (target[k] < 0 || !tab_shown(target[k])) continue;
        tab = target[k];
        build_view();
        for (int i = 0; i < nview; i++)
            if (view[i] == a) { tab_page[tab] = i / pp; tab_sel[tab] = i % pp; return; }
    }
    tab = keep;   // not visible anywhere: stay where we are
    build_view();
}

// Put app on favourite slot p. If it already had a slot, the two swap; otherwise the displaced
// app moves to the first free slot, or leaves the favourites when none is free. The toast says which.
void assign_slot(int app, int p)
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
    int tn = tab_n();
    for (int k = 0; k < tn; k++) {
        tab = (tab + dir + tn) % tn;
        if (tab_shown(tab)) break;
    }
    build_view();
}

void key_grid(int code)
{
    int pp = grid_per_page();
    int p = digit_pos(code);
    if (p >= 0) {
        int a, pos = p, slot = tab_page[tab] * pp + p;
        if (tab == TAB_FAV) {
            tab_page[tab] = p / pp;
            pos = p % pp;
            slot = p;
            a = p < nview ? view[p] : V_BEYOND;
        } else {
            a = view_at(p);
        }
        if (a >= 0) { tab_sel[tab] = pos; launch(a); }
        else if (a == V_EMPTY) {
            tab_sel[tab] = pos;
            char m[64];
            snprintf(m, sizeof m, "Slot %d is empty · OK assigns it", (p + 1) % 10);
            show_toast(m);
        } else if (a == V_MISSING) { tab_sel[tab] = pos; slot_missing(slot); }
        else {
            int n = on_page_count();
            if (n > 10) n = 10;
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
        else if (a == V_EMPTY) open_search(tab_page[tab] * pp + tab_sel[tab]);
        else if (a == V_MISSING) slot_missing(tab_page[tab] * pp + tab_sel[tab]);
        break;
    }
    case KEY_SPACE: open_search(-1); break;
    case KEY_D: open_quick(); break;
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
        int sl = tab_page[tab] * pp + tab_sel[tab];
        open_menu(selected_app());
        if (screen_id() == S_MENU && tab == TAB_FAV && sl < nview && view_sugg[sl]) menu_sugg_slot = sl;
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
