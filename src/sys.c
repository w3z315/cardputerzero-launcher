// Device controls that APPLaunch handles globally: backlight, volume (PipeWire via wpctl) and screenshots.
#include "launcher.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/i2c.h>
#include <linux/i2c-dev.h>

// ---- backlight: /sys/class/backlight/backlight (0..100 on the CardputerZero, group video) ----
static const char *bl_path(void)
{
    const char *p = getenv("LAUNCHER_BACKLIGHT");
    return p && *p ? p : "/sys/class/backlight/backlight/brightness";
}

int bl_read(void)
{
    FILE *f = fopen(bl_path(), "r");
    if (!f) return -1;
    int v = -1;
    if (fscanf(f, "%d", &v) != 1) v = -1;
    fclose(f);
    return v;
}

int bl_write(int v)
{
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    FILE *f = fopen(bl_path(), "w");
    if (!f) return -1;
    fprintf(f, "%d\n", v);
    return fclose(f) == 0 ? 0 : -1;
}

// ---- volume & sinks via wpctl (PipeWire), percent 0..100 ----
static const char *wpctl_bin(void)
{
    const char *p = getenv("LAUNCHER_WPCTL");
    return p && *p ? p : "/usr/bin/wpctl";
}

static int wp_run(const char *const args[], char *out, size_t cap)
{
    char *argv[12];
    int n = 0;
    argv[n++] = (char *)wpctl_bin();
    for (int i = 0; args[i] && n < 11; i++) argv[n++] = (char *)args[i];
    argv[n] = NULL;
    return run_cmd(argv, NULL, out, cap, 3000);
}

int vol_get(int *muted)
{
    char out[256];
    const char *a[] = {"get-volume", "@DEFAULT_AUDIO_SINK@", NULL};
    if (wp_run(a, out, sizeof out) != 0) return -1;
    float v;
    if (sscanf(out, "Volume: %f", &v) != 1) return -1;
    if (muted) *muted = strstr(out, "MUTED") != NULL;
    return (int)(v * 100 + 0.5f);
}

int vol_change(int delta, int *muted)
{
    char out[128], step[16];
    const char *unmute[] = {"set-mute", "@DEFAULT_AUDIO_SINK@", "0", NULL};
    wp_run(unmute, out, sizeof out);
    snprintf(step, sizeof step, "%d%%%c", abs(delta), delta >= 0 ? '+' : '-');
    const char *a[] = {"set-volume", "-l", "1.0", "@DEFAULT_AUDIO_SINK@", step, NULL};
    if (wp_run(a, out, sizeof out) != 0) return -1;
    return vol_get(muted);
}

int vol_toggle_mute(int *muted)
{
    char out[128];
    const char *a[] = {"set-mute", "@DEFAULT_AUDIO_SINK@", "toggle", NULL};
    if (wp_run(a, out, sizeof out) != 0) return -1;
    return vol_get(muted);
}

int vol_set(int pct)
{
    char out[128], val[16];
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    snprintf(val, sizeof val, "%d%%", pct);
    const char *a[] = {"set-volume", "-l", "1.0", "@DEFAULT_AUDIO_SINK@", val, NULL};
    if (wp_run(a, out, sizeof out) != 0) return -1;
    return vol_get(NULL);
}

// Parse PipeWire sinks from `wpctl status` ("Audio" → "Sinks:" section).
int vol_sinks(audio_sink_t *out, int max)
{
    char buf[8192];
    const char *a[] = {"status", NULL};
    if (max <= 0 || wp_run(a, buf, sizeof buf) != 0) return 0;
    int in_audio = 0, in_sinks = 0, n = 0;
    char *sp = NULL;
    for (char *l = strtok_r(buf, "\n", &sp); l && n < max; l = strtok_r(NULL, "\n", &sp)) {
        if (!strncmp(l, "Audio", 5)) { in_audio = 1; in_sinks = 0; continue; }
        if (!strncmp(l, "Video", 5) || !strncmp(l, "Settings", 8)) { in_audio = 0; in_sinks = 0; continue; }
        if (!in_audio) continue;
        if (strstr(l, "Sinks:")) { in_sinks = 1; continue; }
        if (in_sinks && (strstr(l, "Sources:") || strstr(l, "Filters:") || strstr(l, "Streams:") || strstr(l, "Devices:"))) {
            in_sinks = 0;
            continue;
        }
        if (!in_sinks) continue;
        // Skip box-drawing UTF-8 bytes and spaces; look for optional '*' then "<id>. <name>"
        const char *p = l;
        int active = 0;
        while (*p && (*p < '0' || *p > '9')) {
            if (*p == '*') active = 1;
            p++;
        }
        if (!*p) continue;
        char *end = NULL;
        long id = strtol(p, &end, 10);
        if (!end || *end != '.' || id <= 0) continue;
        const char *name = end + 1;
        while (*name == ' ' || *name == '\t') name++;
        if (!*name) continue;
        char clean[64];
        snprintf(clean, sizeof clean, "%s", name);
        char *vol = strstr(clean, "[vol:");
        if (vol) *vol = 0;
        size_t len = strlen(clean);
        while (len && (clean[len - 1] == ' ' || clean[len - 1] == '\t' || clean[len - 1] == '\r')) clean[--len] = 0;
        if (!clean[0]) continue;
        out[n].id = (int)id;
        snprintf(out[n].name, sizeof out[n].name, "%s", clean);
        out[n].active = active;
        n++;
    }
    return n;
}

int vol_set_sink(int id)
{
    char out[128], num[16];
    snprintf(num, sizeof num, "%d", id);
    const char *a[] = {"set-default", num, NULL};
    return wp_run(a, out, sizeof out) == 0 ? 0 : -1;
}

// ---- PNG writer (stored deflate, no compression library needed) ----
static uint32_t crc_tab[256];
static uint32_t crc(uint32_t c, const uint8_t *b, size_t n)
{
    if (!crc_tab[1])
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t k = i;
            for (int j = 0; j < 8; j++) k = k & 1 ? 0xEDB88320u ^ (k >> 1) : k >> 1;
            crc_tab[i] = k;
        }
    c = ~c;
    while (n--) c = crc_tab[(c ^ *b++) & 255] ^ (c >> 8);
    return ~c;
}
static void be32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static int chunk(FILE *f, const char *type, const uint8_t *data, uint32_t n)
{
    uint8_t h[8];
    be32(h, n);
    memcpy(h + 4, type, 4);
    uint32_t c = crc(0, h + 4, 4);
    c = crc(c, data, n);
    uint8_t t[4];
    be32(t, c);
    return fwrite(h, 1, 8, f) == 8 && (n == 0 || fwrite(data, 1, n, f) == n) && fwrite(t, 1, 4, f) == 4 ? 0 : -1;
}

int png_save_rgb565(const char *path, const uint16_t *px, int w, int h)
{
    size_t raw_n = (size_t)h * (1 + w * 3);
    uint8_t *raw = malloc(raw_n);
    if (!raw) return -1;
    for (int y = 0; y < h; y++) {
        uint8_t *r = raw + (size_t)y * (1 + w * 3);
        *r++ = 0;
        for (int x = 0; x < w; x++) {
            uint16_t v = px[y * w + x];
            int R = (v >> 11) & 31, G = (v >> 5) & 63, B = v & 31;
            *r++ = (uint8_t)(R << 3 | R >> 2);
            *r++ = (uint8_t)(G << 2 | G >> 4);
            *r++ = (uint8_t)(B << 3 | B >> 2);
        }
    }
    size_t blocks = (raw_n + 65534) / 65535;
    size_t z_n = 2 + raw_n + blocks * 5 + 4;
    uint8_t *z = malloc(z_n), *o = z;
    if (!z) { free(raw); return -1; }
    *o++ = 0x78; *o++ = 0x01;
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < raw_n; i++) { a = (a + raw[i]) % 65521; b = (b + a) % 65521; }
    for (size_t off = 0; off < raw_n; off += 65535) {
        size_t n = raw_n - off < 65535 ? raw_n - off : 65535;
        *o++ = off + n >= raw_n ? 1 : 0;
        *o++ = n & 255; *o++ = n >> 8; *o++ = ~n & 255; *o++ = (~n >> 8) & 255;
        memcpy(o, raw + off, n);
        o += n;
    }
    be32(o, b << 16 | a);
    o += 4;
    free(raw);
    FILE *f = fopen(path, "wb");
    if (!f) { free(z); return -1; }
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
    uint8_t ihdr[13];
    be32(ihdr, w); be32(ihdr + 4, h);
    ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = ihdr[11] = ihdr[12] = 0;
    int ok = fwrite(sig, 1, 8, f) == 8 && !chunk(f, "IHDR", ihdr, 13) && !chunk(f, "IDAT", z, (uint32_t)(o - z)) &&
             !chunk(f, "IEND", NULL, 0);
    free(z);
    return fclose(f) == 0 && ok ? 0 : -1;
}

// ~/Pictures/Screenshots/cardputerzero-launcher-YYYYmmdd-HHMMSS.png like APPLaunch's fn+J. Returns 0 and the path.
int screenshot_save(const uint16_t *px, char *out, size_t cap)
{
    const char *home = getenv("HOME");
    char dir[400];
    snprintf(dir, sizeof dir, "%s/Pictures", home ? home : "/tmp");
    mkdir(dir, 0755);
    snprintf(dir, sizeof dir, "%s/Pictures/Screenshots", home ? home : "/tmp");
    if (mkdir(dir, 0755) && errno != EEXIST) return -1;
    time_t t = time(NULL);
    char stamp[32];
    strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", localtime(&t));
    snprintf(out, cap, "%s/cardputerzero-launcher-%s.png", dir, stamp);
    return png_save_rgb565(out, px, SCR_W, SCR_H);
}

// ---- backlight really dark: M5IOE1 PWM4 (pwm-3, the backlight) running at 0 % duty ----
// Registers from M5's m5ioe1.c (m5stack-linux-dtoverlays): PWM4_L 0x21, PWM4_H 0x22 (bit 7 enable,
// bit 6 polarity, bits 3..0 duty high), 12-bit duty 0..4095. The driver keeps no register cache, so
// its next brightness write (on wake) simply overwrites what we set here. Only these two registers
// are written; each access is a single I2C transaction.
#define IOE_BUS "/dev/i2c-1"
#define IOE_ADDR 0x4f
#define IOE_PWM4_L 0x21
#define IOE_PWM4_H 0x22

static int ioe_xfer(int fd, unsigned char reg, int write, unsigned char *val)
{
    unsigned char buf[2] = {reg, write ? *val : 0};
    struct i2c_msg msgs[2] = {
        {.addr = IOE_ADDR, .flags = 0, .len = (unsigned short)(write ? 2 : 1), .buf = buf},
        {.addr = IOE_ADDR, .flags = I2C_M_RD, .len = 1, .buf = val},
    };
    struct i2c_rdwr_ioctl_data d = {.msgs = msgs, .nmsgs = write ? 1 : 2};
    return ioctl(fd, I2C_RDWR, &d) < 0 ? -1 : 0;
}

int bl_pwm_read(int *l, int *h)
{
    int fd = open(IOE_BUS, O_RDWR | O_CLOEXEC);
    if (fd < 0) return -1;
    unsigned char a = 0, b = 0;
    int ok = !ioe_xfer(fd, IOE_PWM4_L, 0, &a) && !ioe_xfer(fd, IOE_PWM4_H, 0, &b);
    close(fd);
    if (!ok) return -1;
    *l = a; *h = b;
    return 0;
}

// PWM on, duty 0. Returns 0 when the read-back shows exactly that.
int bl_pwm_dark(void)
{
    if (getenv("LAUNCHER_FB") || access(IOE_BUS, W_OK)) return -1;   // not on the device / no rights
    int fd = open(IOE_BUS, O_RDWR | O_CLOEXEC);
    if (fd < 0) return -1;
    unsigned char lo = 0x00, hi = 0x80;
    int ok = !ioe_xfer(fd, IOE_PWM4_L, 1, &lo) && !ioe_xfer(fd, IOE_PWM4_H, 1, &hi);
    close(fd);
    int l, h;
    if (!ok || bl_pwm_read(&l, &h) || l != 0x00 || h != 0x80) return -1;
    return 0;
}

// After a sysfs brightness write: does the PWM show the duty the driver should have set?
int bl_pwm_matches(int pct)
{
    if (getenv("LAUNCHER_FB")) return 1;
    int l, h;
    if (bl_pwm_read(&l, &h)) return 1;   // cannot tell: assume the driver did its job
    int duty = (pct * 500 * 4095 + 25000) / 50000;   // brightness-levels 0..50000 ns in steps of 500, period 50000
    int got = (h & 0x0F) << 8 | l;
    return (h & 0x80) && (got - duty <= 2 && duty - got <= 2);
}
