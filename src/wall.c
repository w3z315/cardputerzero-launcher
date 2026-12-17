// Launcher background: the lock-screen picture, scaled to the screen width, softened and darkened
// once at start, plus an accent colour taken from its most vivid part.
#include "launcher.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

uint32_t g_accent = 0xFFB02E, g_sel_bg = 0x3C2C0A;
int g_has_wall, g_has_lockpic;
static uint16_t s_wall[SCR_H][SCR_W];
static uint16_t s_lock[SCR_H - 20][SCR_W];   // lock screen: the picture as it is, below a 20 px bar
static uint8_t s_wall_blur[SCR_H][SCR_W][3]; // cached blurred wallpaper for instant dim changes
static float s_wall_base_f;
static uint32_t s_auto_accent = 0xFFB02E;
static char s_wall_loaded_key[256];
static int s_wall_dim_cur;

void lock_blit(void) { if (g_has_lockpic) memcpy(&g_back[20][0], s_lock, sizeof s_lock); }

void wall_blit(void) { memcpy(g_back, s_wall, sizeof s_wall); }

static int file_ok(const char *p) { struct stat st; return p && !stat(p, &st) && S_ISREG(st.st_mode); }

// APPLaunch (newer than 0.6.111) reads {"lockscreen_wallpaper": "<path>"} from ~/.config/APPLaunch/config.json.
static void lockscreen_path(char *out, size_t cap)
{
    const char *home = getenv("HOME");
    char p[512];
    snprintf(p, sizeof p, "%s/.config/APPLaunch/config.json", home ? home : "/root");
    FILE *f = fopen(p, "r");
    if (f) {
        char buf[4096];
        size_t n = fread(buf, 1, sizeof buf - 1, f);
        fclose(f);
        buf[n] = 0;
        char *k = strstr(buf, "\"lockscreen_wallpaper\"");
        char *q1 = k ? strchr(k + 22, '"') : NULL, *q2 = q1 ? strchr(q1 + 1, '"') : NULL;
        if (q1 && q2 && q2 - q1 - 1 < (long)cap) {
            snprintf(out, cap, "%.*s", (int)(q2 - q1 - 1), q1 + 1);
            if (out[0] == '~' && home) { char t[512]; snprintf(t, sizeof t, "%s%s", home, out + 1); snprintf(out, cap, "%s", t); }
            if (file_ok(out)) return;
        }
    }
    snprintf(out, cap, "%s/share/images/lockscreen.png", g_root);
}

static uint32_t mix(uint32_t a, uint32_t b, float t)
{
    int r = (int)(((a >> 16) & 255) * (1 - t) + ((b >> 16) & 255) * t);
    int g = (int)(((a >> 8) & 255) * (1 - t) + ((b >> 8) & 255) * t);
    int bl = (int)((a & 255) * (1 - t) + (b & 255) * t);
    return (uint32_t)(r << 16 | g << 8 | bl);
}

static void set_accent(uint32_t c)
{
    g_accent = c;
    g_sel_bg = mix(C_BG, c, 0.22f);
}

void wall_set_accent(const char *accent)
{
    if (accent && accent[0] == '#' && strlen(accent) == 7)
        set_accent((uint32_t)strtoul(accent + 1, NULL, 16));
    else if (!g_has_wall) {
        g_accent = 0xFFB02E;
        g_sel_bg = 0x3C2C0A;
    } else set_accent(s_auto_accent);
}

static void wall_render_dim(int dim)
{
    static const float MULT[3] = {1.0f, 0.68f, 0.38f};
    if (dim < 0 || dim > 2) dim = 0;
    s_wall_dim_cur = dim;
    if (!g_has_wall) return;
    float f = s_wall_base_f * MULT[dim];
    for (int y = 0; y < SCR_H; y++)
        for (int x = 0; x < SCR_W; x++) {
            const uint8_t *d = s_wall_blur[y][x];
            int r = (int)(d[0] * f), g = (int)(d[1] * f), b = (int)(d[2] * f);
            s_wall[y][x] = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
        }
}

void wall_set_dim(int dim)
{
    if (dim < 0 || dim > 2) dim = 0;
    s_wall_dim_cur = dim;
    if (g_has_wall) wall_render_dim(dim);
}

// Weighted hue histogram over vivid pixels; the strongest bin's mean colour, pushed to full brightness.
static void accent_from(const float *rgb, int n)
{
    double sum[12][4] = {{0}};
    for (int i = 0; i < n; i++) {
        float r = rgb[i * 3] / 255, g = rgb[i * 3 + 1] / 255, b = rgb[i * 3 + 2] / 255;
        float mx = fmaxf(r, fmaxf(g, b)), mn = fminf(r, fminf(g, b)), d = mx - mn;
        if (mx < 0.35f || d / mx < 0.35f) continue;
        float h;
        if (mx == r) h = fmodf((g - b) / d + 6, 6);
        else if (mx == g) h = (b - r) / d + 2;
        else h = (r - g) / d + 4;
        int bin = (int)(h * 2) % 12;
        float w = (d / mx) * mx * mx;
        sum[bin][0] += r * w; sum[bin][1] += g * w; sum[bin][2] += b * w; sum[bin][3] += w;
    }
    int best = -1;
    for (int k = 0; k < 12; k++) if (sum[k][3] > 0 && (best < 0 || sum[k][3] > sum[best][3])) best = k;
    // Amber is the default anyway: when the picture also has a clear second colour, that one
    // ties the launcher to the picture better (neon city: pink windows next to amber ones).
    if (best >= 1 && best <= 3) {
        int alt = -1;
        for (int k = 0; k < 12; k++)
            if ((k < 1 || k > 3) && sum[k][3] > 0 && (alt < 0 || sum[k][3] > sum[alt][3])) alt = k;
        if (alt >= 0 && sum[alt][3] >= sum[best][3] * 0.25) best = alt;
    }
    if (best < 0 || sum[best][3] < n * 0.0005) { s_auto_accent = 0xFFB02E; set_accent(s_auto_accent); return; }
    float r = sum[best][0] / sum[best][3], g = sum[best][1] / sum[best][3], b = sum[best][2] / sum[best][3];
    float mx = fmaxf(r, fmaxf(g, b)), mn = fminf(r, fminf(g, b));
    float s = (mx - mn) / mx;
    float hue = best * 30 + 15;
    if (hue >= 20 && hue <= 50) { s_auto_accent = 0xFFB02E; set_accent(s_auto_accent); return; }   // warm orange/yellow: the default amber
    float ts = s < 0.62f ? 0.62f : s > 0.82f ? 0.82f : s;          // vivid but not neon-harsh
    float k[3] = {r, g, b};
    uint32_t c = 0;
    for (int i = 0; i < 3; i++) {
        float v = (k[i] - mn) / (mx - mn);                            // 0..1 within the colour
        float o = 1 - ts * (1 - v);                                   // brightness 1, saturation ts
        c = c << 8 | (uint32_t)(o * 255 + 0.5f);
    }
    s_auto_accent = c;
    set_accent(c);
}

// The picture scaled to the screen width and centred in 170 rows (crop when taller, background
// colour when shorter), as floats. NULL when it cannot be read.
static float *load_fit(const char *setting)
{
    char path[512];
    if (!setting || !setting[0] || !strcmp(setting, "auto")) lockscreen_path(path, sizeof path);
    else snprintf(path, sizeof path, "%s", setting);
    int w, h;
    uint8_t *src = file_ok(path) ? img_load_rgba(path, &w, &h) : NULL;
    if (!src) { fprintf(stderr, "cardputerzero-launcher: picture not readable (%s)\n", path); return NULL; }
    float scale = (float)w / SCR_W;
    int dh = (int)(h / scale + 0.5f), oy = (SCR_H - dh) / 2;
    float *img = malloc(sizeof(float) * SCR_W * SCR_H * 3);
    if (!img) { img_free(src); return NULL; }
    for (int y = 0; y < SCR_H; y++)
        for (int x = 0; x < SCR_W; x++) {
            float *d = img + (y * SCR_W + x) * 3;
            int yy = y - oy;
            if (yy < 0 || yy >= dh) { d[0] = (C_BG >> 16) & 255; d[1] = (C_BG >> 8) & 255; d[2] = C_BG & 255; continue; }
            float sx0 = x * scale, sx1 = (x + 1) * scale, sy0 = yy * scale, sy1 = (yy + 1) * scale;
            float acc[3] = {0}, area = 0;
            for (int sy = (int)sy0; sy < (int)ceilf(sy1) && sy < h; sy++) {
                float wy = fminf(sy + 1, sy1) - fmaxf(sy, sy0);
                for (int sx = (int)sx0; sx < (int)ceilf(sx1) && sx < w; sx++) {
                    float wgt = (fminf(sx + 1, sx1) - fmaxf(sx, sx0)) * wy;
                    const uint8_t *p = src + ((size_t)sy * w + sx) * 4;
                    float a = p[3] / 255.f;   // transparent parts show the background colour
                    for (int k = 0; k < 3; k++) {
                        float bgk = (C_BG >> (16 - 8 * k)) & 255;
                        acc[k] += (p[k] * a + bgk * (1 - a)) * wgt;
                    }
                    area += wgt;
                }
            }
            for (int k = 0; k < 3; k++) d[k] = area > 0 ? acc[k] / area : 0;
        }
    img_free(src);
    return img;
}

// Lock screen picture: as it is (not softened or darkened), the middle 150 rows below the 20 px bar.
void lock_load(const char *setting)
{
    float *img = load_fit(setting);
    g_has_lockpic = 0;
    if (!img) return;
    for (int y = 0; y < SCR_H - 20; y++) {
        int sy = y + 10;
        for (int x2 = 0; x2 < SCR_W; x2++) {
            const float *d = img + (sy * SCR_W + x2) * 3;
            int r = (int)d[0], g = (int)d[1], b = (int)d[2];
            s_lock[y][x2] = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
        }
    }
    g_has_lockpic = 1;
    free(img);
}

void wall_load(const char *setting, const char *accent)
{
    const char *key = setting && setting[0] ? setting : "auto";
    if (!strcmp(key, "none")) {
        g_has_wall = 0;
        s_wall_loaded_key[0] = 0;
        s_auto_accent = 0xFFB02E;
        wall_set_accent(accent);
        return;
    }
    if (g_has_wall && !strcmp(s_wall_loaded_key, key)) {
        wall_set_accent(accent);
        return;
    }
    g_has_wall = 0;
    s_wall_loaded_key[0] = 0;
    float *img = load_fit(setting);
    if (!img) { s_auto_accent = 0xFFB02E; wall_set_accent(accent); return; }

    accent_from(img, SCR_W * SCR_H);
    if (accent && accent[0] == '#' && strlen(accent) == 7) set_accent((uint32_t)strtoul(accent + 1, NULL, 16));

    // soften (3x3 box, radius 1) and darken; darken further when bright parts would hurt legibility
    float *out = malloc(sizeof(float) * SCR_W * SCR_H * 3);
    if (!out) { free(img); wall_set_accent(accent); return; }
    for (int y = 0; y < SCR_H; y++)
        for (int x = 0; x < SCR_W; x++) {
            float s[3] = {0};
            int n = 0;
            for (int j = -1; j <= 1; j++)
                for (int i = -1; i <= 1; i++) {
                    int xx = x + i, yy = y + j;
                    if (xx < 0 || yy < 0 || xx >= SCR_W || yy >= SCR_H) continue;
                    for (int k = 0; k < 3; k++) s[k] += img[(yy * SCR_W + xx) * 3 + k];
                    n++;
                }
            float *d = out + (y * SCR_W + x) * 3;
            for (int k = 0; k < 3; k++) {
                d[k] = s[k] / n;
                s_wall_blur[y][x][k] = (uint8_t)(d[k] + 0.5f);
            }
        }
    free(img);
    // Legibility guardrail: muted text (#8C94A8) needs 4.5:1, so no background pixel may exceed a
    // relative luminance of 0.027. Find the largest factor (at most 0.45) that keeps every pixel below.
    static float lin[1024];   // sRGB → linear, sampled once
    static int lin_ready;
    if (!lin_ready) {
        for (int i = 0; i < 1024; i++) {
            float c = i / 1023.f;
            lin[i] = c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
        }
        lin_ready = 1;
    }
    float lo = 0, hi = 0.45f;
    for (int it = 0; it < 12; it++) {
        float f = (lo + hi) / 2, worst = 0, s = f / 255 * 1023;
        for (int i = 0; i < SCR_W * SCR_H; i++) {
            const float *d = out + i * 3;
            float l = 0.2126f * lin[(int)(d[0] * s + 0.5f)] + 0.7152f * lin[(int)(d[1] * s + 0.5f)] +
                      0.0722f * lin[(int)(d[2] * s + 0.5f)];
            if (l > worst) worst = l;
        }
        if (worst <= 0.026f) lo = f; else hi = f;
    }
    s_wall_base_f = lo;
    free(out);
    g_has_wall = 1;
    snprintf(s_wall_loaded_key, sizeof s_wall_loaded_key, "%s", key);
    wall_render_dim(s_wall_dim_cur);
    const char *dump = getenv("LAUNCHER_DUMP_WALL");   // test aid: the prepared background as raw RGB565
    if (dump) { FILE *df = fopen(dump, "wb"); if (df) { fwrite(s_wall, 1, sizeof s_wall, df); fclose(df); } }
}
