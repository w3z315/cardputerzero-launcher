// Drawing shared by the screens: the header with tabs, clock and battery, the hint bar and its
// toast, app icons, centred notes and one-line names.
#define _GNU_SOURCE
#include "ui.h"
#include "settings.h"
#include <stdlib.h>
#include <string.h>

static char toast[160];
char big_note[48];          // large centred note, e.g. the new sort order
long long big_note_until;
long long toast_until;
long long osd_until;
static char osd_title[32];
static int osd_pct, osd_muted;

int g_audio_muted, hdr_wifi, hdr_bt, hdr_5v, hdr_adb;

// Cheap, non-blocking status read from sysfs + cached settings state for header indicators.
void hdr_status_refresh(void)
{
    char p[300], v[32];
    int e5 = 0, g5 = 0;
    read_line(sys_path("/sys/class/leds/ext_5v_out/brightness", p, sizeof p), v, sizeof v);
    if (v[0]) e5 = atoi(v) > 0;
    read_line(sys_path("/sys/class/leds/grove_5v_out/brightness", p, sizeof p), v, sizeof v);
    if (v[0]) g5 = atoi(v) > 0;
    hdr_5v = e5 || g5;

    read_line(sys_path("/sys/class/net/wlan0/operstate", p, sizeof p), v, sizeof v);
    hdr_wifi = !strcmp(v, "up");

    if (sy.ok) hdr_adb = sy.adb_active;
    if (bta.ok) {
        int nc = 0;
        if (bta.powered) for (int i = 0; i < btd_n; i++) nc += btd[i].connected;
        hdr_bt = nc;
    }
}

void show_toast(const char *msg)
{
    snprintf(toast, sizeof toast, "%s", msg);
    toast_until = now_ms() + 2200;
}

void osd_show(const char *title, int pct, int muted)
{
    snprintf(osd_title, sizeof osd_title, "%s", title ? title : "");
    osd_pct = pct < 0 ? -1 : pct > 100 ? 100 : pct;
    osd_muted = muted;
    osd_until = now_ms() + 1400;
}

void draw_osd(void)
{
    int pw = 180, ph = osd_pct >= 0 ? 44 : 30;
    int px = (SCR_W - pw) / 2, py = (SCR_H - ph) / 2;
    gfx_rrect(px, py, pw, ph, 8, C_HEAD);
    gfx_rrect_stroke(px, py, pw, ph, 8, 1.5f, osd_muted ? C_MUTED : C_ACCENT);
    gfx_text(F_BOLD, px + 10, py + 19, osd_title, C_TEXT);
    if (osd_pct >= 0) {
        char val[24];
        if (osd_muted) snprintf(val, sizeof val, "muted");
        else snprintf(val, sizeof val, "%d %%", osd_pct);
        int vw = gfx_text_w(F_DIGIT, val);
        gfx_text(F_DIGIT, px + pw - 10 - vw, py + 19, val, osd_muted ? C_MUTED : C_ACCENT);
        int bx = px + 10, by = py + 28, bw = pw - 20, bh = 7;
        gfx_rrect(bx, by, bw, bh, 3, C_PILL);
        int fw = bw * osd_pct / 100;
        if (fw > 0) gfx_rrect(bx, by, fw < 6 ? 6 : fw, bh, 3, osd_muted ? C_MUTED : C_ACCENT);
    }
}

void pill(int x, int y, int w, int h, uint32_t c) { gfx_rrect(x, y, w, h, h / 2.f, c); }

static int hdr_tabs_width(const font_t *f, int gap, int arrows, int pills, int shorten, const int *vis, int lo, int hi)
{
    int w = 3;
    if (pills) w += gfx_text_w(F_TAB, "Q") + 6 + 6 + gfx_text_w(F_TAB, "E") + 6 + 6;
    else w += gfx_text_w(F_TAB, "Q") + 4 + gfx_text_w(F_TAB, "E") + 4;
    if (arrows) w += (gfx_text_w(f, "‹") + 3) * 2;
    for (int k = lo; k <= hi; k++) {
        const char *l = tab_label(vis[k]);
        (void)shorten;
        w += gfx_text_w(f, l) + (k == lo ? 0 : gap < 0 ? -gap : gap * 2 + gfx_text_w(f, "·"));
    }
    return w;
}

static void draw_hdr_badge(int *rx, int min_x, const char *txt, uint32_t bg, uint32_t fg)
{
    int w = gfx_text_w(F_COND10, txt) + 6;
    if (*rx - w < min_x) return;
    *rx -= w;
    pill(*rx, 2, w, 14, bg);
    gfx_text(F_COND10, *rx + 3, 13, txt, fg);
    *rx -= 3;
}

void draw_header(void)
{
    gfx_rect(0, 0, SCR_W, HEAD_H, C_HEAD);
    int vis[TAB_MAX], nvis = 0, cur = 0;
    for (int i2 = 0; i2 < tab_n(); i2++) {
        if (!tab_shown(i2)) continue;
        if (i2 == tab) cur = nvis;
        vis[nvis++] = i2;
    }
    if (!nvis) { vis[0] = TAB_FAV; nvis = 1; cur = 0; }
    // Reserve at least what the most compact tab variant needs (capped when many custom tabs exist).
    int all_min = hdr_tabs_width(F_COND10, -4, 0, 0, 1, vis, 0, nvis - 1) + 6;
    int min_x = all_min > 190 ? 190 : all_min;
    // right: battery + clock + compact status indicators (highest priority first)
    int rx = SCR_W - 3;
    if (batt_pct >= 0) {
        char b[16];
        snprintf(b, sizeof b, "%s%d", batt_chg ? "⚡" : "", batt_pct);
        int w = gfx_text_w(F_TAB, b);
        rx -= w + 8;
        pill(rx, 2, w + 8, 14, batt_pct <= 15 && !batt_chg ? C_BATT_LO : C_BATT);
        gfx_text(F_TAB, rx + 4, 13, b, 0xFFFFFF);
        rx -= 5;
    }
    time_t t = time(NULL);
    struct tm *tm = localtime(&t);
    if (tm->tm_year + 1900 >= 2024) {   // no clock until the time is set
        char clk[8];
        strftime(clk, sizeof clk, "%H:%M", tm);
        int w = gfx_text_w(F_DIGIT, clk);
        rx -= w;
        gfx_text(F_DIGIT, rx, 13, clk, C_TEXT);
        rx -= 5;
    }
    if (hdr_adb) draw_hdr_badge(&rx, min_x, "ADB", C_BATT_LO, 0xFFFFFF);
    if (hdr_5v) draw_hdr_badge(&rx, min_x, "5V", C_ACCENT, C_ONACC);
    if (g_audio_muted) draw_hdr_badge(&rx, min_x, "✕", C_PILL, C_MUTED);
    if (hdr_bt > 0) draw_hdr_badge(&rx, min_x, "BT", C_PILL, C_ACCENT);
    if (hdr_wifi && rx - 10 >= min_x) {   // 3 compact signal bars
        rx -= 8;
        gfx_rect(rx, 11, 2, 3, C_TEXT);
        gfx_rect(rx + 3, 9, 2, 5, C_TEXT);
        gfx_rect(rx + 6, 6, 2, 8, C_TEXT);
        rx -= 4;
    }
    rx -= 1;
    // left: "Q ‹  ★ · All · …  › E". Try the roomiest variant that fits all tabs; if custom tabs
    // exceed the bar width, slide a window around the active tab with ‹/› indicators.
    struct { const font_t *f; int gap, arrows, pills, shorten; } v[] = {
        {F_SMALL, 5, 1, 1, 0}, {F_TAB, 5, 1, 1, 0}, {F_TAB, 4, 0, 1, 0}, {F_TAB, -7, 0, 1, 0},
        {F_TAB, -6, 0, 1, 1}, {F_TAB, 3, 0, 0, 1}, {F_COND10, -4, 0, 0, 1}};
    int pick = -1, lo = 0, hi = nvis - 1, show_l = 0, show_r = 0;
    for (int k = 0; k < 7; k++) {
        if (hdr_tabs_width(v[k].f, v[k].gap, v[k].arrows, v[k].pills, v[k].shorten, vis, 0, nvis - 1) <= rx - 2) {
            pick = k;
            show_l = show_r = v[k].arrows;
            break;
        }
    }
    if (pick < 0) {
        pick = 6;
        lo = hi = cur;
        for (;;) {
            int grew = 0;
            if (hi + 1 < nvis && hdr_tabs_width(F_COND10, -5, 1, 0, 1, vis, lo, hi + 1) <= rx - 2) { hi++; grew = 1; }
            if (lo > 0 && hdr_tabs_width(F_COND10, -5, 1, 0, 1, vis, lo - 1, hi) <= rx - 2) { lo--; grew = 1; }
            if (!grew) break;
        }
        show_l = lo > 0;
        show_r = hi + 1 < nvis;
    }
    const font_t *f = v[pick].f;
    int gap = v[pick].gap, x = 3;
    if (v[pick].pills) {   // key pill in the hint-bar style, vertically centred like the tab pills
        int kw = gfx_text_w(F_TAB, "Q");
        gfx_rrect(x, 2, kw + 6, 14, 3, C_PILL);
        gfx_text(F_TAB, x + 3, 13, "Q", C_TEXT);
        x += kw + 6 + 6;
    } else { gfx_text(F_TAB, x, 13, "Q", C_MUTED); x += gfx_text_w(F_TAB, "Q") + 4; }
    if (show_l) { gfx_text(f, x, 13, "‹", C_MUTED); x += gfx_text_w(f, "‹") + 3; }
    for (int k = lo; k <= hi; k++) {
        if (k > lo) {
            if (gap < 0) x += -gap;
            else { x += gap; gfx_text(f, x, 13, "·", C_MUTED); x += gfx_text_w(f, "·") + gap; }
        }
        const char *lbl = tab_label(vis[k]);
        int w = gfx_text_w(f, lbl);
        if (vis[k] == tab) {
            pill(x - 3, 2, w + 6, 14, C_ACCENT);
            gfx_text(f, x, 13, lbl, C_ONACC);
        } else {
            gfx_text(f, x, 13, lbl, C_TEXT);
        }
        x += w;
    }
    x += 6;
    if (show_r) { gfx_text(f, x, 13, "›", C_MUTED); x += gfx_text_w(f, "›") + 3; }
    if (v[pick].pills) {
        int kw = gfx_text_w(F_TAB, "E");
        gfx_rrect(x, 2, kw + 6, 14, 3, C_PILL);
        gfx_text(F_TAB, x + 3, 13, "E", C_TEXT);
    } else gfx_text(F_TAB, x + 1, 13, "E", C_MUTED);
}

// Hint bar: up to three key pills with a muted word each. A toast takes the bar over while it shows.
// Hint bar: key pills with a muted word each (up to four) and an optional muted note on the right.
// The spacing tightens when the bar is full. g_hint_keys / g_hint_over record what was drawn, for
// the --hint-check test. A toast takes the bar over while it shows.
char g_hint_keys[96];
int g_hint_over;

void draw_hints4(const char *const *kt, int n, const char *right)
{
    gfx_rect(0, SCR_H - HINT_H, SCR_W, HINT_H, C_HEAD);
    int base = SCR_H - 4;
    g_hint_keys[0] = 0;
    g_hint_over = 0;
    for (int i = 0; i < n; i++) if (kt[2 * i]) {
        size_t l = strlen(g_hint_keys);
        snprintf(g_hint_keys + l, sizeof g_hint_keys - l, "%s|", kt[2 * i]);
    }
    if (now_ms() < toast_until) {
        gfx_rect(0, SCR_H - HINT_H, 3, HINT_H, C_ACCENT);
        gfx_text_fit(F_SMALL, 8, base, toast, SCR_W - 12, C_TEXT);
        return;
    }
    int rw = right ? gfx_text_w(F_SMALL, right) + 8 : 0;
    int pad = 4, gap = 9;
    for (int attempt = 0; attempt < 3; attempt++) {   // full spacing, then tighter
        int w = 4;
        for (int i = 0; i < n; i++) if (kt[2 * i])
            w += gfx_text_w(F_SMALL, kt[2 * i]) + 2 * pad + 3 + gfx_text_w(F_SMALL, kt[2 * i + 1]) + gap;
        if (w - gap <= SCR_W - 4 - rw) break;
        pad = attempt == 0 ? 3 : 2;
        gap = attempt == 0 ? 6 : 4;
    }
    int x = 4;
    for (int i = 0; i < n; i++) {
        const char *k = kt[2 * i], *t = kt[2 * i + 1];
        if (!k) continue;
        int kw = gfx_text_w(F_SMALL, k);
        gfx_rrect(x, SCR_H - 15, kw + 2 * pad, 14, 3, C_PILL);
        gfx_text(F_SMALL, x + pad, base, k, C_TEXT);
        x += kw + 2 * pad + 3;
        x += gfx_text(F_SMALL, x, base, t, C_MUTED) + gap;
    }
    if (x - gap > SCR_W - 4 - rw) g_hint_over = 1;
    if (right) gfx_text(F_SMALL, SCR_W - 4 - gfx_text_w(F_SMALL, right), base, right, C_MUTED);
}

void draw_hints(const char *k1, const char *t1, const char *k2, const char *t2, const char *k3, const char *t3,
                       const char *right)
{
    const char *kt[6] = {k1, t1, k2, t2, k3, t3};
    draw_hints4(kt, 3, right);
}

void draw_app_icon(app_t *a, int idx, int x, int y, int size)
{
    app_icons(a);
    if (a->ic_state == 1) gfx_icon(size >= 36 ? &a->ic36 : size >= 32 ? &a->ic32 : size >= 25 ? &a->ic25 : &a->ic24, x, y);
    else gfx_initials(a->name, x, y, size, (uint32_t)idx * 2654435761u >> 7);
}

void center_note(const char *l1, const char *l2)
{
    int y = 84;
    gfx_text_fit(F_TEXT, (SCR_W - (gfx_text_w(F_TEXT, l1) < 300 ? gfx_text_w(F_TEXT, l1) : 300)) / 2, y, l1, 300, C_MUTED);
    if (l2) gfx_text_fit(F_SMALL, (SCR_W - (gfx_text_w(F_SMALL, l2) < 300 ? gfx_text_w(F_SMALL, l2) : 300)) / 2, y + 16, l2, 300, C_MUTED);
}

// Name with the matched part in accent colour (match on the folded name, so "o" also marks "ö").
static void draw_highlighted(const font_t *f, int x, int base, const char *s, const char *q, int maxw, uint32_t c)
{
    if (!q) q = "";
    size_t n = strlen(q);
    const char *m = NULL;
    for (const char *p = s; n && *p; p++) if (!strncasecmp(p, q, n)) { m = p; break; }
    if (!m || gfx_text_w(f, s) > maxw) { gfx_text_fit(f, x, base, s, maxw, c); return; }
    char buf[96];
    snprintf(buf, sizeof buf, "%.*s", (int)(m - s), s);
    x += gfx_text(f, x, base, buf, c);
    snprintf(buf, sizeof buf, "%.*s", (int)n, m);
    x += gfx_text(f, x, base, buf, C_ACCENT);
    gfx_text(f, x, base, m + n, c);
}

// One-line names in lists: bold 12, then bold 11, then cut with "…".
void draw_name_line(int x, int base, const char *s, int maxw, uint32_t c, const char *hl)
{
    const font_t *f = gfx_text_w(F_BOLD, s) <= maxw ? F_BOLD : F_DIGIT;
    draw_highlighted(f, x, base, s, hl, maxw, c);
}
