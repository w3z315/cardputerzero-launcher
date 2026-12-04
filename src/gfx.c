// Software drawing into an RGB565 back buffer: anti-aliased rounded rects, baked fonts, icons.
#include "launcher.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define STBI_ONLY_PNG
#define STBI_NO_STDIO_WRITE
#define STB_IMAGE_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#include "../vendor/stb_image.h"
#pragma GCC diagnostic pop

#include "font_data.h"
const font_t *F_SMALL = &f_small, *F_COND = &f_cond, *F_TAB = &f_tab, *F_DIGIT = &f_digit, *F_TEXT = &f_text, *F_BOLD = &f_bold,
             *F_TITLE = &f_title, *F_INPUT = &f_input, *F_S9 = &f_s9,
             *F_COND10 = &f_cond10, *F_COND9 = &f_cond9, *F_BIG = &f_big;

uint16_t g_back[SCR_H][SCR_W];

static inline uint16_t rgb565(uint32_t c)
{
    return (uint16_t)(((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x001F));
}

// Blend colour c over pixel p with alpha a (0..255).
static inline void blend(uint16_t *p, uint32_t c, int a)
{
    if (a <= 0) return;
    if (a >= 255) { *p = rgb565(c); return; }
    int r0 = (*p >> 11) << 3, g0 = ((*p >> 5) & 63) << 2, b0 = (*p & 31) << 3;
    int r1 = (c >> 16) & 255, g1 = (c >> 8) & 255, b1 = c & 255;
    int r = r0 + (r1 - r0) * a / 255, g = g0 + (g1 - g0) * a / 255, b = b0 + (b1 - b0) * a / 255;
    *p = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

void gfx_clear(uint32_t c)
{
    uint16_t v = rgb565(c);
    for (int i = 0; i < SCR_W * SCR_H; i++) (&g_back[0][0])[i] = v;
}

void gfx_rect(int x, int y, int w, int h, uint32_t c) { gfx_rect_a(x, y, w, h, c, 255); }

void gfx_rect_a(int x, int y, int w, int h, uint32_t c, int alpha)
{
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > SCR_W) x1 = SCR_W;
    if (y1 > SCR_H) y1 = SCR_H;
    for (int j = y; j < y1; j++)
        for (int i = x; i < x1; i++) blend(&g_back[j][i], c, alpha);
}

// Signed distance from pixel centre to a rounded rect (negative inside).
static float rr_dist(float px, float py, float x, float y, float w, float h, float r)
{
    float cx = x + w / 2, cy = y + h / 2;
    float qx = fabsf(px - cx) - (w / 2 - r), qy = fabsf(py - cy) - (h / 2 - r);
    float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
    float in = qx > qy ? qx : qy;
    return sqrtf(ox * ox + oy * oy) + (in < 0 ? in : 0) - r;
}

static void rr_shape(int x, int y, int w, int h, float r, float t, uint32_t c, int dashed, int alpha)
{
    for (int j = y; j < y + h; j++) {
        if (j < 0 || j >= SCR_H) continue;
        for (int i = x; i < x + w; i++) {
            if (i < 0 || i >= SCR_W) continue;
            float d = rr_dist(i + 0.5f, j + 0.5f, x, y, w, h, r);
            float cov = 0.5f - d;                       // outer edge
            if (t > 0) {                                // ring: subtract inner shape
                float din = -d - t;
                float inner = 0.5f - din;
                if (inner < cov) cov = inner;
                if (dashed && (((i + j) >> 1) & 1)) continue;
            }
            if (cov <= 0) continue;
            blend(&g_back[j][i], c, (cov >= 1 ? 255 : (int)(cov * 255)) * alpha / 255);
        }
    }
}

void gfx_rrect(int x, int y, int w, int h, float r, uint32_t c) { rr_shape(x, y, w, h, r, 0, c, 0, 255); }
void gfx_rrect_a(int x, int y, int w, int h, float r, uint32_t c, int alpha) { rr_shape(x, y, w, h, r, 0, c, 0, alpha); }
void gfx_rrect_stroke(int x, int y, int w, int h, float r, float t, uint32_t c) { rr_shape(x, y, w, h, r, t, c, 0, 255); }
void gfx_rrect_stroke_a(int x, int y, int w, int h, float r, float t, uint32_t c, int alpha) { rr_shape(x, y, w, h, r, t, c, 0, alpha); }
void gfx_dashed_rrect(int x, int y, int w, int h, uint32_t c) { rr_shape(x, y, w, h, 6, 1, c, 1, 255); }

void gfx_dim(int x, int y, int w, int h, int keep)
{
    for (int j = y; j < y + h && j < SCR_H; j++)
        for (int i = x; i < x + w && i < SCR_W; i++) {
            uint16_t p = g_back[j][i];
            int r = (p >> 11) * keep >> 8, g = ((p >> 5) & 63) * keep >> 8, b = (p & 31) * keep >> 8;
            g_back[j][i] = (uint16_t)((r << 11) | (g << 5) | b);
        }
}

// ---- text ----
static uint32_t utf8_next(const char **s)
{
    const unsigned char *p = (const unsigned char *)*s;
    uint32_t c = *p++;
    if (c >= 0xF0 && p[0] && p[1] && p[2]) { c = ((c & 7) << 18) | ((p[0] & 63) << 12) | ((p[1] & 63) << 6) | (p[2] & 63); p += 3; }
    else if (c >= 0xE0 && p[0] && p[1]) { c = ((c & 15) << 12) | ((p[0] & 63) << 6) | (p[1] & 63); p += 2; }
    else if (c >= 0xC0 && p[0]) { c = ((c & 31) << 6) | (p[0] & 63); p += 1; }
    *s = (const char *)p;
    return c;
}

static const glyph_t *glyph(const font_t *f, uint32_t cp)
{
    int lo = 0, hi = f->n - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (f->g[m].cp == cp) return &f->g[m];
        if (f->g[m].cp < cp) lo = m + 1; else hi = m - 1;
    }
    return cp == '?' ? NULL : glyph(f, '?');
}

static int draw_glyph(const font_t *f, const glyph_t *g, int x, int base, uint32_t c)
{
    const uint8_t *b = f->bits + g->off;
    for (int j = 0; j < g->h; j++) {
        int yy = base + g->y0 + j;
        if (yy < 0 || yy >= SCR_H) continue;
        for (int i = 0; i < g->w; i++) {
            int xx = x + g->x0 + i;
            if (xx < 0 || xx >= SCR_W) continue;
            blend(&g_back[yy][xx], c, b[j * g->w + i]);
        }
    }
    return g->adv;
}

int gfx_text(const font_t *f, int x, int base, const char *s, uint32_t c)
{
    int x0 = x;
    while (*s) {
        const glyph_t *g = glyph(f, utf8_next(&s));
        if (g) x += draw_glyph(f, g, x, base, c);
    }
    return x - x0;
}

int gfx_text_w(const font_t *f, const char *s)
{
    int w = 0;
    while (*s) {
        const glyph_t *g = glyph(f, utf8_next(&s));
        if (g) w += g->adv;
    }
    return w;
}

int gfx_text_fit(const font_t *f, int x, int base, const char *s, int maxw, uint32_t c)
{
    if (gfx_text_w(f, s) <= maxw) return gfx_text(f, x, base, s, c);
    int ell = gfx_text_w(f, "…"), w = 0, x0 = x;
    while (*s) {
        const char *next = s;
        const glyph_t *g = glyph(f, utf8_next(&next));
        if (!g) { s = next; continue; }
        if (w + g->adv + ell > maxw) break;
        x += draw_glyph(f, g, x, base, c);
        w += g->adv;
        s = next;
    }
    if (*s && w > 0 && s[-1] == ' ') x -= glyph(f, ' ')->adv;  // no space before the ellipsis
    x += gfx_text(f, x, base, "…", c);
    return x - x0;
}

// ---- icons ----
// Area-average downscale of straight RGBA into premultiplied RGBA (size x size, aspect kept).
uint8_t *img_load_rgba(const char *path, int *w, int *h)
{
    int n;
    return stbi_load(path, w, h, &n, 4);
}

void img_free(uint8_t *p) { stbi_image_free(p); }

// Icons come in many sizes, some with wide transparent margins. Cut the margin away (bounding box
// of alpha > 16), then fit the rest into the square, centred; the scaled size keeps the square's
// parity so the icon sits exactly in the middle.
int icon_load(const char *path, int size, icon_t *out)
{
    int W, H, n;
    uint8_t *src = stbi_load(path, &W, &H, &n, 4);
    if (!src) return -1;
    int bx0 = W, by0 = H, bx1 = -1, by1 = -1;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            if (src[((size_t)y * W + x) * 4 + 3] > 16) {
                if (x < bx0) bx0 = x;
                if (x > bx1) bx1 = x;
                if (y < by0) by0 = y;
                if (y > by1) by1 = y;
            }
    if (bx1 < 0) { bx0 = by0 = 0; bx1 = W - 1; by1 = H - 1; }
    int w = bx1 - bx0 + 1, h = by1 - by0 + 1;
    out->size = size;
    out->px = calloc((size_t)size * size, 4);
    if (!out->px) { stbi_image_free(src); return -1; }
    float scale = (float)(w > h ? w : h) / size;
    int dw = (int)(w / scale + 0.5f), dh = (int)(h / scale + 0.5f);
    if ((size - dw) & 1) dw += dw < size ? 1 : -1;
    if ((size - dh) & 1) dh += dh < size ? 1 : -1;
    float sxs = (float)w / dw, sys = (float)h / dh;
    int ox = (size - dw) / 2, oy = (size - dh) / 2;
    for (int y = 0; y < dh; y++) {
        float sy0 = y * sys, sy1 = (y + 1) * sys;
        for (int x = 0; x < dw; x++) {
            float sx0 = x * sxs, sx1 = (x + 1) * sxs;
            float acc[4] = {0}, area = 0;
            for (int sy = (int)sy0; sy < (int)ceilf(sy1) && sy < h; sy++) {
                float wy = fminf(sy + 1, sy1) - fmaxf(sy, sy0);
                for (int sx = (int)sx0; sx < (int)ceilf(sx1) && sx < w; sx++) {
                    float wx = fminf(sx + 1, sx1) - fmaxf(sx, sx0), wgt = wx * wy;
                    const uint8_t *p = src + ((size_t)(sy + by0) * W + sx + bx0) * 4;
                    float a = p[3] / 255.f;
                    acc[0] += p[0] * a * wgt; acc[1] += p[1] * a * wgt; acc[2] += p[2] * a * wgt;
                    acc[3] += p[3] * wgt; area += wgt;
                }
            }
            uint8_t *d = out->px + ((size_t)(y + oy) * size + x + ox) * 4;
            for (int k = 0; k < 4; k++) d[k] = (uint8_t)fminf(255, acc[k] / area + 0.5f);
        }
    }
    stbi_image_free(src);
    return 0;
}

// Horizontal ink extent of s (first to last lit glyph column), relative to the pen origin.
void gfx_text_ink(const font_t *f, const char *s, int *left, int *right)
{
    int x = 0, l = 1 << 20, r = -(1 << 20);
    while (*s) {
        const glyph_t *g = glyph(f, utf8_next(&s));
        if (!g) continue;
        if (g->w) { if (x + g->x0 < l) l = x + g->x0; if (x + g->x0 + g->w > r) r = x + g->x0 + g->w; }
        x += g->adv;
    }
    if (r < l) l = r = 0;
    *left = l; *right = r;
}

// Draw s so that its ink is centred on cx (whole pixels).
void gfx_text_center(const font_t *f, int cx, int base, const char *s, uint32_t c)
{
    int l, r;
    gfx_text_ink(f, s, &l, &r);
    gfx_text(f, cx - (l + r + 1) / 2, base, s, c);
}

// Horizontal extent of the icon's visible pixels (alpha > 16), relative to its left edge.
void icon_ink(const icon_t *ic, int *left, int *right)
{
    int l = ic->size, r = -1;
    for (int j = 0; j < ic->size; j++)
        for (int i = 0; i < ic->size; i++)
            if (ic->px[((size_t)j * ic->size + i) * 4 + 3] > 16) { if (i < l) l = i; if (i > r) r = i; }
    *left = l; *right = r + 1;
}

void gfx_icon(const icon_t *ic, int x, int y)
{
    for (int j = 0; j < ic->size; j++) {
        int yy = y + j;
        if (yy < 0 || yy >= SCR_H) continue;
        for (int i = 0; i < ic->size; i++) {
            int xx = x + i;
            if (xx < 0 || xx >= SCR_W) continue;
            const uint8_t *s = ic->px + ((size_t)j * ic->size + i) * 4;
            if (!s[3]) continue;
            uint16_t *p = &g_back[yy][xx];
            int ia = 255 - s[3];
            int r = ((*p >> 11) << 3) * ia / 255 + s[0], g = (((*p >> 5) & 63) << 2) * ia / 255 + s[1],
                b = ((*p & 31) << 3) * ia / 255 + s[2];
            if (r > 255) r = 255;
            if (g > 255) g = 255;
            if (b > 255) b = 255;
            *p = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
        }
    }
}

// Fallback when an app has no usable icon: coloured rounded square with up to two initials.
void gfx_initials(const char *name, int x, int y, int size, uint32_t seed)
{
    static const uint32_t pal[] = {0x3B6FD9, 0x2E9E6B, 0xB4543A, 0x8A4FC9, 0x2F8FA6, 0x4F7A3B};
    gfx_rrect(x, y, size, size, size / 4.f, pal[seed % 6]);
    char ini[8] = {0};
    int n = 0;
    for (const char *p = name; *p && n < 2; p++)
        if ((p == name || p[-1] == ' ') && ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9')))
            ini[n++] = (*p >= 'a' && *p <= 'z') ? *p - 32 : *p;
    const font_t *f = size >= 30 ? F_TITLE : F_BOLD;
    int w = gfx_text_w(f, ini);
    int cap = -glyph(f, 'A')->y0;
    gfx_text(f, x + (size - w) / 2, y + (size + cap) / 2, ini, 0xFFFFFF);
}
