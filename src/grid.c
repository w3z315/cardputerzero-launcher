// The home screen: tabs (★, All, categories), their app lists and sort orders, the tile grid and
// its keys, and putting apps on favourite slots.
#define _GNU_SOURCE
#include "ui.h"
#include "settings.h"
#include <stdlib.h>
#include <string.h>

const char *const TAB_LABEL[TAB_N] = {"★", "All", "Radio", "Tools", "Games", "System"};
int tab = TAB_FAV;
int tab_page[TAB_N], tab_sel[TAB_N];
int view[512], nview;
unsigned char view_sugg[512];   // ★ tab: slot shows a suggestion, not a saved favourite
static int clear_armed = -1;            // favourite slot whose missing app is cleared by a second OK
static long long clear_until;

static int tab_count(int t)
{
    if (t == TAB_FAV) return FAV_SLOTS;
    int n = 0;
    for (int i = 0; i < g_napps; i++)
        if (!app_hidden(&g_apps[i]) && (t == TAB_ALL || g_apps[i].cat == t - 2)) n++;
    return n;
}
int tab_shown(int t) { return t == TAB_FAV || t == TAB_ALL || tab_count(t) > 0; }   // empty categories hide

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
    if (!tab_shown(tab)) tab = TAB_ALL;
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
    int pages = nview ? (nview + 9) / 10 : 1;
    if (tab_page[tab] >= pages) tab_page[tab] = pages - 1;
    int on_page = nview - tab_page[tab] * 10;
    if (on_page > 10) on_page = 10;
    if (tab != TAB_FAV && tab_sel[tab] >= on_page) tab_sel[tab] = on_page > 0 ? on_page - 1 : 0;
}

int pages(void) { return nview ? (nview + 9) / 10 : 1; }
int view_at(int pos) { int i = tab_page[tab] * 10 + pos; return i < nview ? view[i] : V_BEYOND; }
static int selected_app(void) { int a = view_at(tab_sel[tab]); return a >= 0 ? a : -1; }
static int on_page_count(void) { int n = nview - tab_page[tab] * 10; return n > 10 ? 10 : n < 0 ? 0 : n; }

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

name_fit_t fit_name(const char *s)
{
    const font_t *fonts[2] = {F_TAB, F_COND10};
    name_fit_t r = {0};
    for (int i = 0; i < 2; i++) {
        const font_t *f = fonts[i];
        if (ink_w(f, s) <= TILE_TEXT_W) { r.f = f; r.lines = 1; snprintf(r.l1, 64, "%s", s); return r; }
        if (split_name(f, s, TILE_TEXT_W, r.l1, r.l2)) { r.f = f; r.lines = 2; return r; }
    }
    r.f = F_COND10; r.lines = 1; snprintf(r.l1, 64, "%s", s);   // drawn with "…"
    return r;
}

// Where the parts of a tile go; also used by --layout-check.
static void tile_text_lines(const name_fit_t *nf, int y, int *b1, int *b2)
{
    if (nf->lines == 1) { *b1 = y + 53; *b2 = 0; }     // centred in the text zone y+39..y+62
    else { *b1 = y + 48; *b2 = y + 59; }
}

static void tile_base(int x, int y, int sel)
{
    if (sel) {
        gfx_rrect_a(x, y, TILE_W, TILE_H, 7, C_SEL_BG, g_has_wall ? 240 : 255);
        gfx_rrect_stroke(x, y, TILE_W, TILE_H, 7, 2, C_ACCENT);
    } else if (g_has_wall) {
        gfx_rrect_a(x, y, TILE_W, TILE_H, 7, C_TILE, 170);
        gfx_rrect_stroke(x, y, TILE_W, TILE_H, 7, 1, C_EDGE);
    } else {
        gfx_rrect(x, y, TILE_W, TILE_H, 7, C_TILE);
    }
}

static void draw_tile(int pos, int x, int y)
{
    int a = view_at(pos), sel = screen_id() == S_GRID && pos == tab_sel[tab];
    char digit[2] = {(char)('0' + (pos + 1) % 10), 0};
    int cx = x + TILE_W / 2;
    if (a == V_BEYOND) return;
    if (a == V_EMPTY || a == V_MISSING) {   // empty slot, or the app it names is gone
        if (g_has_wall) gfx_rrect_a(x, y, TILE_W, TILE_H, 7, C_BG, 170);
        if (sel) gfx_rrect_stroke(x, y, TILE_W, TILE_H, 7, 2, C_ACCENT);
        else gfx_dashed_rrect(x, y, TILE_W, TILE_H, C_LINE);
        gfx_text(F_DIGIT, x + 4, y + 12, digit, sel ? C_ACCENT : C_MUTED);
        gfx_text_center(F_TAB, cx, y + 36, a == V_EMPTY ? "empty" : "missing", C_MUTED);
        if (a == V_MISSING) {
            const char *id = g_cfg.fav[tab_page[tab] * 10 + pos];
            if (ink_w(F_COND9, id) <= TILE_TEXT_W) gfx_text_center(F_COND9, cx, y + 52, id, C_MUTED);
            else gfx_text_fit(F_COND9, x + 3, y + 52, id, TILE_TEXT_W, C_MUTED);
        }
        return;
    }
    app_t *ap = &g_apps[a];
    tile_base(x, y, sel);
    draw_app_icon(ap, a, x + (TILE_W - TILE_ICON) / 2, y + TILE_ICON_Y, TILE_ICON);
    name_fit_t nf = fit_name(ap->name);
    uint32_t tc = sel ? 0xFFFFFF : C_TEXT;
    int b1, b2;
    tile_text_lines(&nf, y, &b1, &b2);
    if (ink_w(nf.f, nf.l1) > TILE_TEXT_W) gfx_text_fit(nf.f, x + 3, b1, nf.l1, TILE_TEXT_W, tc);
    else gfx_text_center(nf.f, cx, b1, nf.l1, tc);
    if (nf.lines == 2) gfx_text_center(nf.f, cx, b2, nf.l2, tc);
    if (ap->terminal) {   // needs a terminal, which only APPLaunch has: dimmed, with a ">_" mark
        gfx_dim(x + (TILE_W - TILE_ICON) / 2, y + TILE_ICON_Y, TILE_ICON, TILE_ICON, 110);
        gfx_text(F_COND9, x + TILE_W - 14, y + 11, ">_", C_MUTED);
    } else if (app_is_new(ap)) {   // newly installed, never started: small accent dot top right
        gfx_rrect(x + TILE_W - 10, y + 5, 6, 6, 3, C_ACCENT);
    }
    int sugg = tab == TAB_FAV && view_sugg[tab_page[tab] * 10 + pos];
    uint32_t dc = tab != TAB_FAV ? (sel ? C_ACCENT : C_MUTED) : sugg ? (sel ? C_TEXT : C_MUTED) : C_ACCENT;
    gfx_text(F_DIGIT, x + 4, y + 12, digit, dc);
}

void draw_grid(void)
{
    if (g_napps == 0) { center_note("No apps found", "in /usr/share/APPLaunch/applications"); return; }
    if (tab != TAB_FAV && nview == 0) {
        char m[64];
        snprintf(m, sizeof m, "No apps in %s", TAB_LABEL[tab]);
        center_note(m, "TAB on an app → change category");
        return;
    }
    for (int pos = 0; pos < 10; pos++) draw_tile(pos, 4 + (pos % 5) * 63, HEAD_H + 2 + (pos / 5) * 67);
    int np = pages();
    if (np > 1) {   // page bar in the 2 px below the tiles: one segment per page, the current one lit
        int gap = 3, w = (312 - gap * (np - 1)) / np;
        for (int i = 0; i < np; i++)
            gfx_rect(4 + i * (w + gap), HEAD_H + 2 + 131 + 1, w, 2, i == tab_page[tab] ? C_ACCENT : C_LINE);
    }
}

void grid_hints(void)
{
    int a = view_at(tab_sel[tab]);
    const char *sk = tab == TAB_FAV ? "Sort." : SORT_LABEL[sort_mode()];   // S works in every tab
    const char *pgr = NULL;   // the page shows as the bar under the tiles
    if (g_napps == 0) draw_hints("fn+H", "Help", NULL, NULL, NULL, NULL, NULL);
    else if (a >= 0 && tab == TAB_FAV && view_sugg[tab_page[tab] * 10 + tab_sel[tab]]) {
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
    int *sel = &tab_sel[tab], *page = &tab_page[tab];
    int col = *sel % 5, row = *sel / 5;
    if (dy) { row += dy; if (row < 0 || row > 1) return; }
    if (dx) {
        col += dx;
        if (col > 4) { if (*page + 1 >= pages()) return; (*page)++; col = 0; }
        else if (col < 0) { if (*page == 0) return; (*page)--; col = 4; }
    }
    int pos = row * 5 + col;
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
    int keep = tab;
    for (int k = 0; k < 3; k++) {
        if (target[k] < 0 || !tab_shown(target[k])) continue;
        tab = target[k];
        build_view();
        for (int i = 0; i < nview; i++)
            if (view[i] == a) { tab_page[tab] = i / 10; tab_sel[tab] = i % 10; return; }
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
    for (int k = 0; k < TAB_N; k++) {
        tab = (tab + dir + TAB_N) % TAB_N;
        if (tab_shown(tab)) break;
    }
    build_view();
}

void key_grid(int code)
{
    int p = digit_pos(code);
    if (p >= 0) {
        int a = view_at(p);
        if (a >= 0) { tab_sel[tab] = p; launch(a); }
        else if (a == V_EMPTY) {
            tab_sel[tab] = p;
            char m[64];
            snprintf(m, sizeof m, "Slot %d is empty · OK assigns it", (p + 1) % 10);
            show_toast(m);
        } else if (a == V_MISSING) { tab_sel[tab] = p; slot_missing(tab_page[tab] * 10 + p); }
        else {
            int n = on_page_count();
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
        else if (a == V_EMPTY) open_search(tab_page[tab] * 10 + tab_sel[tab]);
        else if (a == V_MISSING) slot_missing(tab_page[tab] * 10 + tab_sel[tab]);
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
        int sl = tab_page[tab] * 10 + tab_sel[tab];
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
