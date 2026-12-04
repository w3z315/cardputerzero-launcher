// Drawing shared by the screens: the header with tabs, clock and battery, the hint bar and its
// toast, app icons, centred notes and one-line names.
#define _GNU_SOURCE
#include "ui.h"
#include <string.h>

static char toast[160];
char big_note[48];          // large centred note, e.g. the new sort order
long long big_note_until;
long long toast_until;

void show_toast(const char *msg)
{
    snprintf(toast, sizeof toast, "%s", msg);
    toast_until = now_ms() + 2200;
}

void pill(int x, int y, int w, int h, uint32_t c) { gfx_rrect(x, y, w, h, h / 2.f, c); }

void draw_header(void)
{
    gfx_rect(0, 0, SCR_W, HEAD_H, C_HEAD);
    // right: clock + battery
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
        rx -= 6;
    }
    // left: "Q ‹  ★ · Alle · …  › E". Try the roomiest variant that fits next to clock and battery.
    // gap: space either side of the "·" separator; gap < 0: no separator, -gap px of space instead
    struct { const font_t *f; int gap, arrows, pills, shorten; } v[] = {
        {F_SMALL, 5, 1, 1, 0}, {F_TAB, 5, 1, 1, 0}, {F_TAB, 4, 0, 1, 0}, {F_TAB, -7, 0, 1, 0},
        {F_TAB, -6, 0, 1, 1}, {F_TAB, 3, 0, 0, 1}};
    int pick = 5;
    const char *labels[TAB_N];
    for (int k = 0; k < 6; k++) {
        const font_t *f = v[k].f;
        int w = 3;
        if (v[k].pills) w += gfx_text_w(F_TAB, "Q") + 6 + 6 + gfx_text_w(F_TAB, "E") + 6 + 6;
        else w += gfx_text_w(F_TAB, "Q") + 4 + gfx_text_w(F_TAB, "E") + 4;
        if (v[k].arrows) w += (gfx_text_w(f, "‹") + 3) * 2;
        int first = 1;
        for (int i2 = 0; i2 < TAB_N; i2++) {
            if (!tab_shown(i2)) continue;
            const char *l = v[k].shorten && i2 == 3 ? "Tools" : TAB_LABEL[i2];
            w += gfx_text_w(f, l) + (first ? 0 : v[k].gap < 0 ? -v[k].gap : v[k].gap * 2 + gfx_text_w(f, "·"));
            first = 0;
        }
        if (w <= rx - 2) { pick = k; break; }
    }
    const font_t *f = v[pick].f;
    int gap = v[pick].gap, x = 3;
    for (int i2 = 0; i2 < TAB_N; i2++) labels[i2] = v[pick].shorten && i2 == 3 ? "Tools" : TAB_LABEL[i2];
    if (v[pick].pills) {   // key pill in the hint-bar style, vertically centred like the tab pills
        int kw = gfx_text_w(F_TAB, "Q");
        gfx_rrect(x, 2, kw + 6, 14, 3, C_PILL);
        gfx_text(F_TAB, x + 3, 13, "Q", C_TEXT);
        x += kw + 6 + 6;
    } else { gfx_text(F_TAB, x, 13, "Q", C_MUTED); x += gfx_text_w(F_TAB, "Q") + 4; }
    if (v[pick].arrows) { gfx_text(f, x, 13, "‹", C_MUTED); x += gfx_text_w(f, "‹") + 3; }
    int first = 1;
    for (int i2 = 0; i2 < TAB_N; i2++) {
        if (!tab_shown(i2)) continue;
        if (!first) {
            if (gap < 0) x += -gap;
            else { x += gap; gfx_text(f, x, 13, "·", C_MUTED); x += gfx_text_w(f, "·") + gap; }
        }
        first = 0;
        int w = gfx_text_w(f, labels[i2]);
        if (i2 == tab) {
            pill(x - 3, 2, w + 6, 14, C_ACCENT);
            gfx_text(f, x, 13, labels[i2], C_ONACC);
        } else {
            gfx_text(f, x, 13, labels[i2], C_TEXT);
        }
        x += w;
    }
    x += 6;
    if (v[pick].arrows) { gfx_text(f, x, 13, "›", C_MUTED); x += gfx_text_w(f, "›") + 3; }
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
    if (a->ic_state == 1) gfx_icon(size >= 36 ? &a->ic36 : size >= 32 ? &a->ic32 : &a->ic25, x, y);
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
