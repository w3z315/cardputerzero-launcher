// Quick controls overlay (D in the grid): fast 2x4 panel for Wi-Fi, Bluetooth, Flight mode,
// 5 V EXT/Grove ports, Mute, Lock and Power (restart / power off).
#define _GNU_SOURCE
#include "ui.h"
#include "settings.h"
#include <stdlib.h>
#include <string.h>

enum {
    Q_WIFI, Q_BT, Q_FLIGHT, Q_EXT5V,
    Q_GROVE5V, Q_SOUND, Q_LOCK, Q_POWER,
    Q_N
};

static int q_sel;
static int q_confirm;          // 0 = none, 1 = yes/no (q_confirm_item), 2 = power (cancel/restart/off)
static int q_confirm_item, q_confirm_sel;
static long long q_confirm_opened;
static netinfo_t q_net;
static int q_ext5v, q_grove5v;
static int q_vol = -1, q_muted;
static int q_flight_prev_wifi, q_flight_prev_bt;

static void q_refresh(void)
{
    nm_info(&q_net);
    bt_refresh();
    q_vol = vol_get(&q_muted);
    if (q_vol >= 0) g_audio_muted = q_muted;
    char p[300], v[16];
    read_line(sys_path("/sys/class/leds/ext_5v_out/brightness", p, sizeof p), v, sizeof v);
    q_ext5v = v[0] ? atoi(v) > 0 : -1;
    read_line(sys_path("/sys/class/leds/grove_5v_out/brightness", p, sizeof p), v, sizeof v);
    q_grove5v = v[0] ? atoi(v) > 0 : -1;
    st_invalidate_controls();
    hdr_status_refresh();
}

static int q_flight_active(void)
{
    return !q_net.wifi_on && (!bta.ok || !bta.powered);
}

void open_quick(void)
{
    q_sel = 0;
    q_confirm = 0;
    q_refresh();
    screen_reset();   // quick controls sit right on the grid
    screen_push(S_QUICK);
}

static void q_tile_info(int i, const char **title, char *sub, size_t cap, int *active)
{
    *active = 0;
    switch (i) {
    case Q_WIFI:
        *title = "Wi-Fi";
        *active = q_net.wifi_on;
        if (!q_net.wifi_on) snprintf(sub, cap, "off");
        else if (q_net.conn[0]) snprintf(sub, cap, "%s", q_net.conn);
        else snprintf(sub, cap, "on");
        break;
    case Q_BT:
        *title = "Bluetooth";
        if (!bta.ok) { snprintf(sub, cap, "n/a"); break; }
        *active = bta.powered;
        if (!bta.powered) snprintf(sub, cap, "off");
        else if (hdr_bt > 0) snprintf(sub, cap, "%d conn.", hdr_bt);
        else snprintf(sub, cap, "on");
        break;
    case Q_FLIGHT:
        *title = "Flight";
        *active = q_flight_active();
        snprintf(sub, cap, *active ? "on" : "off");
        break;
    case Q_EXT5V:
        *title = "5 V EXT";
        *active = q_ext5v == 1;
        snprintf(sub, cap, q_ext5v < 0 ? "–" : q_ext5v ? "on" : "off");
        break;
    case Q_GROVE5V:
        *title = "5 V Grove";
        *active = q_grove5v == 1;
        snprintf(sub, cap, q_grove5v < 0 ? "–" : q_grove5v ? "on" : "off");
        break;
    case Q_SOUND:
        *title = "Sound";
        *active = q_vol >= 0 && !q_muted;
        if (q_vol < 0) snprintf(sub, cap, "–");
        else if (q_muted) snprintf(sub, cap, "muted");
        else snprintf(sub, cap, "%d %%", q_vol);
        break;
    case Q_LOCK:
        *title = "Lock";
        snprintf(sub, cap, !strcmp(g_cfg.lock, "off") ? "display off" : "lock now");
        break;
    case Q_POWER:
        *title = "Power";
        snprintf(sub, cap, "restart / off");
        break;
    default:
        *title = "";
        sub[0] = 0;
        break;
    }
}

static const char *q_confirm_msg(int item)
{
    switch (item) {
    case Q_WIFI: return q_net.wifi_on ? "Turn Wi-Fi off?\nSSH over Wi-Fi will drop." : "Turn Wi-Fi on?";
    case Q_BT: return bta.powered ? "Turn Bluetooth off?" : "Turn Bluetooth on?";
    case Q_FLIGHT: return q_flight_active() ? "Turn flight mode off?\nRe-enables Wi-Fi / Bluetooth." : "Turn flight mode on?\nTurns Wi-Fi and Bluetooth off.";
    case Q_EXT5V: return q_ext5v ? "Turn 5 V on EXT off?" : "Turn 5 V on EXT on?\nFeeds the external header.";
    case Q_GROVE5V: return q_grove5v ? "Turn 5 V on Grove off?" : "Turn 5 V on Grove on?\nFeeds the Grove port.";
    default: return "";
    }
}

static void q_exec(int item)
{
    char out[256];
    switch (item) {
    case Q_WIFI: {
        const char *a[] = {"radio", "wifi", q_net.wifi_on ? "off" : "on", NULL};
        if (nm_run(a, out, sizeof out, 8000)) show_toast("Wi-Fi switch failed");
        else show_toast(q_net.wifi_on ? "Wi-Fi off" : "Wi-Fi on");
        q_refresh();
        break;
    }
    case Q_BT:
        if (!bta.ok) { show_toast("Bluetooth not available"); break; }
        if (!bt_set("Powered", !bta.powered)) show_toast(bta.powered ? "Bluetooth off" : "Bluetooth on");
        q_refresh();
        break;
    case Q_FLIGHT:
        if (q_flight_active()) {
            if (q_flight_prev_wifi || !q_flight_prev_bt) {
                const char *a[] = {"radio", "wifi", "on", NULL};
                nm_run(a, out, sizeof out, 8000);
            }
            if (q_flight_prev_bt && bta.ok) bt_set("Powered", 1);
            show_toast("Flight mode off");
        } else {
            q_flight_prev_wifi = q_net.wifi_on;
            q_flight_prev_bt = bta.ok && bta.powered;
            if (q_net.wifi_on) {
                const char *a[] = {"radio", "wifi", "off", NULL};
                nm_run(a, out, sizeof out, 8000);
            }
            if (bta.ok && bta.powered) bt_set("Powered", 0);
            show_toast("Flight mode on");
        }
        q_refresh();
        break;
    case Q_EXT5V:
        if (q_ext5v < 0) { show_toast("Not available"); break; }
        if (led_set("ext_5v_out", !q_ext5v)) show_toast("Cannot switch 5 V EXT");
        else show_toast(q_ext5v ? "5 V EXT off" : "5 V EXT on");
        q_refresh();
        break;
    case Q_GROVE5V:
        if (q_grove5v < 0) { show_toast("Not available"); break; }
        if (led_set("grove_5v_out", !q_grove5v)) show_toast("Cannot switch 5 V Grove");
        else show_toast(q_grove5v ? "5 V Grove off" : "5 V Grove on");
        q_refresh();
        break;
    case Q_SOUND: {
        int muted = 0, v = vol_toggle_mute(&muted);
        if (v < 0) show_toast("Audio not available (wpctl)");
        else {
            g_audio_muted = muted;
            q_vol = v; q_muted = muted;
            st_cache_sound(v, muted);
            osd_show("Sound", v, muted);
        }
        break;
    }
    case Q_LOCK:
        screen_reset();
        if (!strcmp(g_cfg.lock, "off")) display_off();
        else lock_now();
        break;
    }
}

static void q_trigger(int item)
{
    if (item == Q_SOUND || item == Q_LOCK) { q_exec(item); return; }
    if (item == Q_POWER) {
        q_confirm = 2;
        q_confirm_sel = 0;   // Cancel
        q_confirm_opened = now_ms();
        return;
    }
    if (item == Q_BT && !bta.ok) { show_toast("Bluetooth not available"); return; }
    if ((item == Q_EXT5V && q_ext5v < 0) || (item == Q_GROVE5V && q_grove5v < 0)) { show_toast("Not available"); return; }
    if (item == Q_WIFI && !q_net.wifi_on) { q_exec(Q_WIFI); return; }   // turning Wi-Fi on is safe
    q_confirm = 1;
    q_confirm_item = item;
    q_confirm_sel = 0;   // Cancel
    q_confirm_opened = now_ms();
}

void draw_quick(void)
{
    gfx_dim(0, HEAD_H, SCR_W, SCR_H - HEAD_H - HINT_H, 90);
    int px = 10, py = 22, pw = 300, ph = 128;
    gfx_rrect(px, py, pw, ph, 8, C_HEAD);
    gfx_rrect_stroke(px, py, pw, ph, 8, 1, g_has_wall ? C_EDGE : C_LINE);
    gfx_text(F_BOLD, px + 10, py + 16, "Quick controls", C_ACCENT);
    const char *rh = "1–8 or OK";
    gfx_text(F_TAB, px + pw - 10 - gfx_text_w(F_TAB, rh), py + 15, rh, C_MUTED);

    for (int i = 0; i < Q_N; i++) {
        int col = i % 4, row = i / 4;
        int tx = px + 8 + col * 72, ty = py + 24 + row * 48, tw = 68, th = 44;
        int sel = !q_confirm && i == q_sel;
        const char *title = "";
        char sub[64] = "";
        int active = 0;
        q_tile_info(i, &title, sub, sizeof sub, &active);
        gfx_rrect(tx, ty, tw, th, 6, sel ? C_SEL_BG : C_TILE);
        gfx_rrect_stroke(tx, ty, tw, th, 6, sel ? 2.f : 1.f, sel ? C_ACCENT : active ? C_EDGE : C_LINE);
        char d[2] = {(char)('1' + i), 0};
        gfx_text(F_DIGIT, tx + 4, ty + 12, d, sel ? C_ACCENT : C_MUTED);
        if (active) gfx_rrect(tx + tw - 10, ty + 5, 5, 5, 2.5f, C_ACCENT);
        gfx_text_center(F_TAB, tx + tw / 2, ty + 24, title, sel ? 0xFFFFFF : C_TEXT);
        const font_t *sf = gfx_text_w(F_TAB, sub) <= tw - 6 ? F_TAB : F_COND10;
        if (gfx_text_w(sf, sub) <= tw - 6)
            gfx_text_center(sf, tx + tw / 2, ty + 37, sub, active ? C_ACCENT : C_MUTED);
        else
            gfx_text_fit(sf, tx + 3, ty + 37, sub, tw - 6, active ? C_ACCENT : C_MUTED);
    }

    if (q_confirm == 1) {
        gfx_dim(px, py, pw, ph, 100);
        gfx_rrect(24, 50, 272, 74, 8, C_HEAD);
        gfx_rrect_stroke(24, 50, 272, 74, 8, 1.5f, C_ACCENT);
        const char *ct = q_confirm_msg(q_confirm_item), *nl = strchr(ct, '\n');
        char l1[96];
        snprintf(l1, sizeof l1, "%.*s", nl ? (int)(nl - ct) : (int)strlen(ct), ct);
        gfx_text_fit(F_BOLD, 34, nl ? 66 : 72, l1, 252, C_TEXT);
        if (nl) gfx_text_fit(F_SMALL, 34, 82, nl + 1, 252, C_MUTED);
        const char *lab[2] = {"Cancel", "Yes"};
        for (int i = 0; i < 2; i++) {
            int bx = 34 + i * 128, bw = 120, sel = q_confirm_sel == i;
            gfx_rrect(bx, 93, bw, 22, 6, sel ? C_SEL_BG : C_PILL);
            if (sel) gfx_rrect_stroke(bx, 93, bw, 22, 6, 2, C_ACCENT);
            gfx_text_center(F_BOLD, bx + bw / 2, 108, lab[i], 0xFFFFFF);
        }
    } else if (q_confirm == 2) {
        gfx_dim(px, py, pw, ph, 100);
        gfx_rrect(20, 50, 280, 74, 8, C_HEAD);
        gfx_rrect_stroke(20, 50, 280, 74, 8, 1.5f, C_BATT_LO);
        gfx_text(F_BOLD, 32, 68, "Power", C_TEXT);
        gfx_text(F_SMALL, 32, 82, "Restart or power off the CardputerZero?", C_MUTED);
        const char *lab[3] = {"Cancel", "Restart", "Power off"};
        for (int i = 0; i < 3; i++) {
            int bx = 28 + i * 90, bw = 84, sel = q_confirm_sel == i;
            uint32_t bg = sel ? (i == 2 ? C_BATT_LO : C_SEL_BG) : C_PILL;
            gfx_rrect(bx, 93, bw, 22, 6, bg);
            if (sel) gfx_rrect_stroke(bx, 93, bw, 22, 6, 2, i == 2 ? 0xFFFFFF : C_ACCENT);
            gfx_text_center(F_TAB, bx + bw / 2, 108, lab[i], 0xFFFFFF);
        }
    }
}

void quick_hints(void)
{
    if (q_confirm) {
        draw_hints("Z/C", "select", "OK", "confirm", "ESC", "cancel", NULL);
        return;
    }
    const char *kt[] = {"F/X/Z/C", "select", "OK", "toggle", "1–8", "run", "ESC", "back"};
    draw_hints4(kt, 4, NULL);
}

void key_quick(int code, int repeat)
{
    if (q_confirm) {
        int nopt = q_confirm == 2 ? 3 : 2;
        if (code == KEY_ESC) { q_confirm = 0; return; }
        if (code == KEY_Z || code == KEY_LEFT) { if (q_confirm_sel > 0) q_confirm_sel--; return; }
        if (code == KEY_C || code == KEY_RIGHT) { if (q_confirm_sel + 1 < nopt) q_confirm_sel++; return; }
        if ((code == KEY_ENTER || code == KEY_KPENTER || code == KEY_OK) && !repeat && now_ms() - q_confirm_opened > 400) {
            int kind = q_confirm, sel = q_confirm_sel, item = q_confirm_item;
            q_confirm = 0;
            if (kind == 1 && sel == 1) q_exec(item);
            else if (kind == 2 && sel > 0) {
                char out[256];
                const char *a[] = {sel == 1 ? "reboot" : "poweroff", NULL};
                st_busy(sel == 1 ? "Restarting …" : "Powering off …");
                if (sys_run("systemctl", a, out, sizeof out, 20000))
                    show_toast(sel == 1 ? "Restart failed" : "Power off failed");
            }
        }
        return;
    }
    int p = digit_pos(code);
    if (p >= 0 && p < Q_N) { q_sel = p; q_trigger(p); return; }
    switch (code) {
    case KEY_ESC: case KEY_D: screen_pop(); break;
    case KEY_Z: case KEY_LEFT: q_sel = (q_sel + Q_N - 1) % Q_N; break;
    case KEY_C: case KEY_RIGHT: q_sel = (q_sel + 1) % Q_N; break;
    case KEY_F: case KEY_UP: q_sel = (q_sel + 4) % Q_N; break;
    case KEY_X: case KEY_DOWN: q_sel = (q_sel + 4) % Q_N; break;
    case KEY_ENTER: case KEY_KPENTER: case KEY_OK: if (!repeat) q_trigger(q_sel); break;
    }
}
