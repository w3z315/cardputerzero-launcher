// Framebuffer (RGB565 /dev/fb0, or a plain file in the simulator) and the evdev keyboard, plus
// the mapping from key codes to typed characters.
#define _GNU_SOURCE
#include "ui.h"
#include <dirent.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

int fb_fd = -1, fb_w = SCR_W, fb_h = SCR_H;
int fb_line;
static size_t fb_len;
uint8_t *fb_mem;

int fb_open(void)
{
    const char *sim = getenv("LAUNCHER_FB");
    if (sim && *sim) {   // simulator: a plain file holding one RGB565 frame
        fb_fd = open(sim, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        if (fb_fd < 0 || ftruncate(fb_fd, SCR_W * SCR_H * 2) < 0) return -1;
        fb_line = SCR_W * 2;
        fb_len = SCR_W * SCR_H * 2;
    } else {
        fb_fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
        if (fb_fd < 0) return -1;
        struct fb_var_screeninfo v;
        struct fb_fix_screeninfo f;
        if (ioctl(fb_fd, FBIOGET_VSCREENINFO, &v) || ioctl(fb_fd, FBIOGET_FSCREENINFO, &f) || v.bits_per_pixel != 16) {
            close(fb_fd); fb_fd = -1; return -1;
        }
        fb_line = f.line_length;
        fb_w = v.xres < SCR_W ? (int)v.xres : SCR_W;
        fb_h = v.yres < SCR_H ? (int)v.yres : SCR_H;
        fb_len = f.smem_len;
    }
    fb_mem = mmap(NULL, fb_len, PROT_READ | PROT_WRITE, MAP_SHARED, fb_fd, 0);
    if (fb_mem == MAP_FAILED) { fb_mem = NULL; close(fb_fd); fb_fd = -1; return -1; }
    return 0;
}

void fb_close(void)
{
    if (fb_mem) munmap(fb_mem, fb_len);
    if (fb_fd >= 0) close(fb_fd);
    fb_mem = NULL; fb_fd = -1;
}

void fb_present(void)
{
    if (!fb_mem) return;
    for (int y = 0; y < fb_h; y++) memcpy(fb_mem + (size_t)y * fb_line, g_back[y], (size_t)fb_w * 2);
}

// Power the panel's backlight really off (bl_power 4) and back on. Backlight 0 alone leaves the
// panel faintly lit on the CardputerZero.
void fb_blank(int off)
{
    if (fb_fd >= 0 && !getenv("LAUNCHER_FB")) ioctl(fb_fd, FBIOBLANK, off ? FB_BLANK_POWERDOWN : FB_BLANK_UNBLANK);
}

void fb_black(void)
{
    if (!fb_mem) return;
    for (int y = 0; y < fb_h; y++) memset(fb_mem + (size_t)y * fb_line, 0, (size_t)fb_w * 2);
}

int kbd_fd = -1;
static int kbd_keep = -1;

int kbd_open(int grab)
{
    const char *p = getenv("LAUNCHER_KBD");
    char path[300] = "";
    if (p && *p) snprintf(path, sizeof path, "%s", p);
    else if (!access("/dev/input/by-path/platform-3f804000.i2c-event", R_OK))
        snprintf(path, sizeof path, "/dev/input/by-path/platform-3f804000.i2c-event");
    else {
        DIR *d = opendir("/sys/class/input");
        struct dirent *e;
        while (d && (e = readdir(d))) {
            if (strncmp(e->d_name, "event", 5)) continue;
            char np[300], name[128] = "";
            snprintf(np, sizeof np, "/sys/class/input/%s/device/name", e->d_name);
            FILE *f = fopen(np, "r");
            if (f) { if (!fgets(name, sizeof name, f)) name[0] = 0; fclose(f); }
            if (strstr(name, "tca8418")) { snprintf(path, sizeof path, "/dev/input/%s", e->d_name); break; }
        }
        if (d) closedir(d);
    }
    if (!path[0]) return -1;
    kbd_fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (kbd_fd < 0) return -1;
    struct stat st;
    if (!fstat(kbd_fd, &st) && S_ISFIFO(st.st_mode))   // simulator FIFO: keep a writer so poll() never sees EOF
        kbd_keep = open(path, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    else if (grab)
        ioctl(kbd_fd, EVIOCGRAB, 1);
    return 0;
}

void kbd_close(void)
{
    if (kbd_fd >= 0) close(kbd_fd);
    if (kbd_keep >= 0) close(kbd_keep);
    kbd_fd = kbd_keep = -1;
}

int g_shift;   // a shift key is held

const char *key_char(int code)
{
    static const struct { int code; const char *s; } map[] = {
        {KEY_A, "a"}, {KEY_B, "b"}, {KEY_C, "c"}, {KEY_D, "d"}, {KEY_E, "e"}, {KEY_F, "f"}, {KEY_G, "g"},
        {KEY_H, "h"}, {KEY_I, "i"}, {KEY_J, "j"}, {KEY_K, "k"}, {KEY_L, "l"}, {KEY_M, "m"}, {KEY_N, "n"},
        {KEY_O, "o"}, {KEY_P, "p"}, {KEY_Q, "q"}, {KEY_R, "r"}, {KEY_S, "s"}, {KEY_T, "t"}, {KEY_U, "u"},
        {KEY_V, "v"}, {KEY_W, "w"}, {KEY_X, "x"}, {KEY_Y, "y"}, {KEY_Z, "z"}, {KEY_1, "1"}, {KEY_2, "2"},
        {KEY_3, "3"}, {KEY_4, "4"}, {KEY_5, "5"}, {KEY_6, "6"}, {KEY_7, "7"}, {KEY_8, "8"}, {KEY_9, "9"},
        {KEY_0, "0"}, {KEY_SPACE, " "},
        // punctuation arrives as M5's sym-layer placeholder codes (sym layer of the keyboard driver)
        {91, "."}, {71, "-"}, {70, "_"}, {51, "&"}, {72, "+"}, {92, "/"}, {90, ","}, {80, ":"}, {81, "'"},
        {KEY_MINUS, "-"}, {KEY_EQUAL, "="}, {KEY_LEFTBRACE, "["}, {KEY_RIGHTBRACE, "]"},
        {KEY_SEMICOLON, ";"}, {KEY_APOSTROPHE, "'"}, {KEY_GRAVE, "`"}, {KEY_BACKSLASH, "\\"},
        {KEY_DOT, "."}, {KEY_SLASH, "/"},
    };
    for (size_t i = 0; i < sizeof map / sizeof *map; i++) if (map[i].code == code) return map[i].s;
    return NULL;
}

// Full text-field character mapping (passwords, SSID, Bluetooth name): handles letters, digits,
// standard punctuation with Shift, and M5's TCA8418 sym-layer placeholder codes.
int key_char_shift(int code, int shift)
{
    // M5 CardputerZero sym-layer placeholder codes (preserve existing hardware mappings first)
    static const struct { int code; char ch, sh; } sym[] = {
        {91, '.', '>'}, {71, '-', '_'}, {70, '_', '_'}, {51, '&', '<'}, {72, '+', '+'},
        {92, '/', '?'}, {90, ',', '<'}, {80, ':', ';'}, {81, '\'', '"'},
        // additional TCA8418 sym codes used for punctuation on the CardputerZero keyboard
        {73, '=', '+'}, {74, '[', '{'}, {75, ']', '}'}, {76, '\\', '|'}, {77, '`', '~'},
        {78, '!', '!'}, {79, '@', '@'}, {82, '#', '#'}, {83, '$', '$'},
        {93, '%', '%'}, {94, '^', '^'}, {95, '*', '*'}, {96, '(', '('}, {97, ')', ')'},
        {98, '?', '?'}, {99, '~', '~'},
    };
    for (size_t i = 0; i < sizeof sym / sizeof *sym; i++)
        if (sym[i].code == code) return shift ? sym[i].sh : sym[i].ch;

    // Standard Linux evdev keys with full US Shift layer
    static const struct { int code; char ch, sh; } std[] = {
        {KEY_1, '1', '!'}, {KEY_2, '2', '@'}, {KEY_3, '3', '#'}, {KEY_4, '4', '$'}, {KEY_5, '5', '%'},
        {KEY_6, '6', '^'}, {KEY_7, '7', '&'}, {KEY_8, '8', '*'}, {KEY_9, '9', '('}, {KEY_0, '0', ')'},
        {KEY_MINUS, '-', '_'}, {KEY_EQUAL, '=', '+'}, {KEY_LEFTBRACE, '[', '{'}, {KEY_RIGHTBRACE, ']', '}'},
        {KEY_SEMICOLON, ';', ':'}, {KEY_APOSTROPHE, '\'', '"'}, {KEY_GRAVE, '`', '~'}, {KEY_BACKSLASH, '\\', '|'},
        {KEY_DOT, '.', '>'}, {KEY_SLASH, '/', '?'}, {KEY_SPACE, ' ', ' '},
    };
    for (size_t i = 0; i < sizeof std / sizeof *std; i++)
        if (std[i].code == code) return shift ? std[i].sh : std[i].ch;

    const char *c = key_char(code);
    if (!c) return 0;
    char ch = c[0];
    if (shift && ch >= 'a' && ch <= 'z') ch = (char)(ch - 32);
    return (unsigned char)ch;
}

int digit_pos(int code)   // KEY_1..KEY_0 → 0..9
{
    return code >= KEY_1 && code <= KEY_0 ? code - KEY_1 : -1;
}
