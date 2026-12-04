// The app menu (TAB on an app: favourite slot, category, hide, info, sort order) and the uninstall
// dialog it opens.
#define _GNU_SOURCE
#include "ui.h"
#include <string.h>

enum { MI_SLOT, MI_UNFAV, MI_CAT, MI_HIDE, MI_INFO, MI_UNINST, MI_SORT };
int menu_sugg_slot = -1;   // menu opened on a suggested ★ slot
int menu_from_search;
static int menu_items[7], menu_n, menu_app = -1, menu_sel, menu_pick, menu_info;

// Wrap s into at most maxlines lines of maxw px, breaking after '/', '-' or ' ' where possible;
// the last line ends with "…" when text is left over. Returns the next baseline.
static int draw_wrapped(const font_t *f, int x, int base, const char *s, int maxw, int lh, int maxlines, uint32_t c)
{
    char line[160];
    for (int ln = 0; *s && ln < maxlines; ln++) {
        int n = 0, brk = 0;
        while (s[n] && n < 150) {
            int m = n + 1;
            while (s[m] && ((unsigned char)s[m] & 0xC0) == 0x80) m++;
            snprintf(line, sizeof line, "%.*s", m, s);
            if (gfx_text_w(f, line) > maxw) break;
            n = m;
            if (s[n - 1] == '/' || s[n - 1] == '-' || s[n - 1] == ' ') brk = n;
        }
        if (!n) break;
        if (ln == maxlines - 1 && s[n]) {   // last line and more to come: cut with "…"
            gfx_text_fit(f, x, base, s, maxw, c);
            return base + lh;
        }
        if (s[n] && brk > n / 2) n = brk;
        snprintf(line, sizeof line, "%.*s", n, s);
        gfx_text(f, x, base, line, c);
        s += n;
        base += lh;
    }
    return base;
}

static void build_menu(void)
{
    menu_n = 0;
    menu_items[menu_n++] = MI_SLOT;
    if (fav_slot(menu_app) >= 0) menu_items[menu_n++] = MI_UNFAV;   // only offered when it applies
    menu_items[menu_n++] = MI_CAT;
    menu_items[menu_n++] = MI_HIDE;
    menu_items[menu_n++] = MI_INFO;
    menu_items[menu_n++] = MI_SORT;
    menu_items[menu_n++] = MI_UNINST;
    if (menu_sel >= menu_n) menu_sel = menu_n - 1;
}

void draw_menu(void)
{
    gfx_dim(0, HEAD_H, SCR_W, SCR_H - HEAD_H - HINT_H, 100);
    int px = 116, py = 20, pw = 200, ph = 132;
    gfx_rrect(px, py, pw, ph, 8, C_HEAD);
    gfx_rrect_stroke(px, py, pw, ph, 8, 1, g_has_wall ? C_EDGE : C_LINE);
    app_t *a = &g_apps[menu_app];
    draw_app_icon(a, menu_app, px + 6, py + 5, 25);
    draw_name_line(px + 37, py + 15, a->name, pw - 43, C_TEXT, NULL);
    char fn[96];
    if (a->builtin) snprintf(fn, sizeof fn, "Part of APPLaunch");
    else snprintf(fn, sizeof fn, "%s.desktop", a->id);
    gfx_text_fit(F_SMALL, px + 37, py + 28, fn, pw - 43, C_MUTED);
    gfx_rect(px + 6, py + 33, pw - 12, 1, C_LINE);

    if (menu_info) {
        int y = py + 46;
        gfx_text(F_BOLD, px + 8, y, "Exec", C_ACCENT);
        y = draw_wrapped(F_SMALL, px + 8, y + 13, a->exec, pw - 16, 12, 2, C_TEXT) + 2;
        gfx_text(F_BOLD, px + 8, y, "Icon", C_ACCENT);
        y = draw_wrapped(F_SMALL, px + 8, y + 13, a->icon[0] ? a->icon : "–", pw - 16, 12, 2, C_TEXT) + 2;
        char t[96];
        snprintf(t, sizeof t, "Terminal: %s · Launches: %d", a->terminal ? "yes" : "no", a->count);
        if (y <= py + ph - 4) gfx_text_fit(F_SMALL, px + 8, y, t, pw - 16, C_MUTED);
        return;
    }
    int fav = fav_slot(menu_app);
    for (int i = 0; i < menu_n; i++) {
        int rh = menu_n > 6 ? 14 : menu_n > 5 ? 16 : 19;
        int y = py + 36 + i * rh, item = menu_items[i];
        int sel = i == menu_sel;
        if (sel) {
            gfx_rrect(px + 4, y, pw - 8, rh - 1, 5, C_SEL_BG);
            gfx_rrect_stroke(px + 4, y, pw - 8, rh - 1, 5, 1.5f, C_ACCENT);
        }
        uint32_t c = C_TEXT;
        int tb = rh == 19 ? 13 : rh == 16 ? 12 : 11;
        char txt[64], right[24] = "";
        switch (item) {
        case MI_SLOT:
            if (menu_sugg_slot >= 0 && !menu_pick) { snprintf(txt, sizeof txt, "Pin as favourite"); break; }
            if (menu_pick) { snprintf(txt, sizeof txt, "Press 1–0 …"); c = C_ACCENT; }
            else snprintf(txt, sizeof txt, "Put on slot");
            if (fav >= 0 && !menu_pick) snprintf(right, sizeof right, "★%d", (fav + 1) % 10);
            break;
        case MI_UNFAV: snprintf(txt, sizeof txt, "Remove from favourites"); break;
        case MI_CAT:
            snprintf(txt, sizeof txt, "Category");
            snprintf(right, sizeof right, "‹ %s ›", CAT_NAMES[a->cat]);
            break;
        case MI_HIDE: snprintf(txt, sizeof txt, app_hidden(a) ? "Unhide" : "Hide"); break;
        case MI_INFO: snprintf(txt, sizeof txt, "Info"); break;
        case MI_SORT:
            snprintf(txt, sizeof txt, "Sort order");
            snprintf(right, sizeof right, "‹ %s ›", SORT_LABEL[sort_mode()]);
            break;
        case MI_UNINST:
            snprintf(txt, sizeof txt, "Uninstall …");
            if (a->pkg_state < 0) c = C_MUTED;
            break;
        }
        int rw = right[0] ? gfx_text_w(F_TEXT, right) + 6 : 0;
        gfx_text_fit(F_TEXT, px + 10, y + tb, txt, pw - 20 - rw, c);
        if (right[0]) gfx_text(F_TEXT, px + pw - 10 - rw + 6, y + tb, right,
                               item == MI_CAT || item == MI_SORT ? (sel ? C_ACCENT : C_TEXT) : C_ACCENT);
    }
}

void menu_hints(void)
{
    if (menu_info) draw_hints("ESC", "back", NULL, NULL, NULL, NULL, NULL);
    else if (menu_pick) draw_hints("1–0", "Pick a slot", "ESC", "cancel", NULL, NULL, NULL);
    else if (menu_items[menu_sel] == MI_UNINST && g_apps[menu_app].pkg_state < 0) {
        gfx_rect(0, SCR_H - HINT_H, SCR_W, HINT_H, C_HEAD);
        char m[96];
        snprintf(m, sizeof m, "Not possible: %s", g_apps[menu_app].pkg_why);
        if (now_ms() < toast_until) draw_hints(NULL, NULL, NULL, NULL, NULL, NULL, NULL);
        else gfx_text_fit(F_SMALL, 6, SCR_H - 4, m, SCR_W - 12, C_MUTED);
    }
    else if (menu_items[menu_sel] == MI_CAT || menu_items[menu_sel] == MI_SORT) draw_hints("Z/C", "change", "F/X", "select", "ESC", "back", NULL);
    else draw_hints("F/X", "select", "OK", "run", "ESC", "back", NULL);
}

// Offered only for apps that come from their own Debian package: not for the launcher, APPLaunch,
// APPLaunch's own programs or files that no package owns. dpkg -r (no purge, no autoremove).
enum { U_CONFIRM, U_PASSWORD, U_RUNNING };
static int un_stage, un_sel, un_app = -1, un_tries;
static long long un_opened;
static pkg_info_t un_pi;
static char un_pw[64], un_err[96];

static void uninstall_check(app_t *a)
{
    if (a->pkg_state) return;
    a->pkg_state = -1;
    if (a->builtin) { snprintf(a->pkg_why, sizeof a->pkg_why, "Part of APPLaunch"); return; }
    char path[512];
    snprintf(path, sizeof path, "%s/applications/%s.desktop", g_root, a->id);
    if (pkg_of_file(path, a->pkg, sizeof a->pkg)) { snprintf(a->pkg_why, sizeof a->pkg_why, "not part of any package"); return; }
    if (!strcmp(a->pkg, "cardputerzero-launcher")) { snprintf(a->pkg_why, sizeof a->pkg_why, "the launcher itself"); return; }
    if (!strcmp(a->pkg, "applaunch")) { snprintf(a->pkg_why, sizeof a->pkg_why, "part of APPLaunch"); return; }
    pkg_info_t pi;
    if (pkg_info(a->pkg, &pi)) { snprintf(a->pkg_why, sizeof a->pkg_why, "Cannot read package %s", a->pkg); return; }
    if (pi.essential) { snprintf(a->pkg_why, sizeof a->pkg_why, "System package %s", a->pkg); return; }
    a->pkg_state = 1;
}

void draw_uninst(void)
{
    gfx_dim(0, HEAD_H, SCR_W, SCR_H - HEAD_H - HINT_H, 90);
    int px = 20, py = 22, pw = 280, ph = 128;
    gfx_rrect(px, py, pw, ph, 8, C_HEAD);
    gfx_rrect_stroke(px, py, pw, ph, 8, 1.5f, C_BATT_LO);
    app_t *a = &g_apps[un_app];
    draw_app_icon(a, un_app, px + 10, py + 9, 25);
    gfx_text_fit(F_BOLD, px + 44, py + 20, "Uninstall?", pw - 54, C_TEXT);
    gfx_text_fit(F_SMALL, px + 44, py + 33, a->name, pw - 54, C_TEXT);
    char l[160];
    if (un_pi.size_kb >= 1024) snprintf(l, sizeof l, "Package %s %s · %.1f MB", un_pi.name, un_pi.version, un_pi.size_kb / 1024.0);
    else snprintf(l, sizeof l, "Package %s %s · %ld KB", un_pi.name, un_pi.version, un_pi.size_kb);
    gfx_text_fit(F_SMALL, px + 10, py + 52, l, pw - 20, C_MUTED);
    gfx_text_fit(F_SMALL, px + 10, py + 66, "Will be removed from the device.", pw - 20, C_TEXT);
    // the package may bring more than this one app
    char also[160] = "";
    for (int i = 0; i < un_pi.ndesktops; i++) {
        if (!strcmp(un_pi.desktops[i], a->id)) continue;
        int o = app_find(un_pi.desktops[i]);
        size_t n = strlen(also);
        snprintf(also + n, sizeof also - n, "%s%s", n ? ", " : "Also removes: ", o >= 0 ? g_apps[o].name : un_pi.desktops[i]);
    }
    if (also[0]) gfx_text_fit(F_SMALL, px + 10, py + 80, also, pw - 20, C_ACCENT);
    int by = py + ph - 30;
    if (un_stage == U_CONFIRM) {
        const char *lab[2] = {"Cancel", "Uninstall"};
        for (int i = 0; i < 2; i++) {
            int bx = px + 10 + i * 134, bw = 126;
            int sel = un_sel == i;
            gfx_rrect(bx, by, bw, 22, 6, sel ? (i ? C_BATT_LO : C_SEL_BG) : C_PILL);
            if (sel) gfx_rrect_stroke(bx, by, bw, 22, 6, 2, i ? 0xFFFFFF : C_ACCENT);
            gfx_text(F_BOLD, bx + (bw - gfx_text_w(F_BOLD, lab[i])) / 2, by + 15, lab[i], 0xFFFFFF);
        }
    } else if (un_stage == U_PASSWORD) {
        gfx_rrect(px + 10, by, pw - 20, 22, 6, C_TILE);
        gfx_rrect_stroke(px + 10, by, pw - 20, 22, 6, 1, C_ACCENT);
        char dots[64] = "";
        size_t n = strlen(un_pw);
        for (size_t i = 0; i < n && i < 20; i++) strcat(dots, "•");
        if (!n) gfx_text_fit(F_SMALL, px + 18, by + 15, un_err[0] ? un_err : "sudo password (as in AppStore)", pw - 36, un_err[0] ? C_BATT_LO : C_MUTED);
        else gfx_text(F_TEXT, px + 18, by + 16, dots, C_TEXT);
    } else {
        const char *w = "removing …";
        gfx_text(F_BOLD, px + (pw - gfx_text_w(F_BOLD, w)) / 2, by + 15, w, C_ACCENT);
    }
}

void uninst_hints(void)
{
    if (un_stage == U_CONFIRM) draw_hints("Z/C", "select", "OK", "confirm", "ESC", "cancel", NULL);
    else if (un_stage == U_PASSWORD) draw_hints("OK", "next", "⌫", "delete", "ESC", "cancel", NULL);
    else draw_hints(NULL, NULL, NULL, NULL, NULL, NULL, NULL);
}

void open_menu(int app, int from_search)
{
    if (app < 0) return;
    menu_app = app; menu_sel = 0; menu_pick = menu_info = 0; menu_from_search = from_search; menu_sugg_slot = -1;
    app_t *a = &g_apps[app];   // quick checks now; dpkg-query (slow on the Pi Zero) only on demand
    if (!a->pkg_state && a->builtin) { a->pkg_state = -1; snprintf(a->pkg_why, sizeof a->pkg_why, a->builtin == 2 ? "Part of this launcher" : "Part of APPLaunch"); }
    build_menu();
    mode = M_MENU;
}

static void close_menu(void)
{
    mode = menu_from_search ? M_SEARCH : M_GRID;
    menu_pick = menu_info = 0;
    build_view();
}

void key_menu(int code)
{
    app_t *a = &g_apps[menu_app];
    if (menu_info) { if (code == KEY_ESC || code == KEY_ENTER || code == KEY_TAB || code == KEY_OK) menu_info = 0; return; }
    if (menu_pick) {   // digits only count here, after "Put on slot"
        int p = digit_pos(code);
        if (p >= 0) { assign_slot(menu_app, p); close_menu(); }
        else if (code == KEY_ESC) menu_pick = 0;
        return;
    }
    int item = menu_items[menu_sel];
    switch (code) {
    case KEY_ESC: case KEY_TAB: close_menu(); break;
    case KEY_F: case KEY_UP: menu_sel = (menu_sel + menu_n - 1) % menu_n; break;
    case KEY_X: case KEY_DOWN: menu_sel = (menu_sel + 1) % menu_n; break;
    case KEY_Z: case KEY_LEFT: case KEY_C: case KEY_RIGHT: {
        int d = code == KEY_C || code == KEY_RIGHT ? 1 : -1;
        if (item == MI_CAT) cfg_set_cat(a, a->cat + d);
        if (item == MI_SORT) { snprintf(g_cfg.sort, sizeof g_cfg.sort, "%s", SORT_KEY[(sort_mode() + 3 + d) % 3]); cfg_save(); }
        break;
    }
    case KEY_ENTER: case KEY_KPENTER: case KEY_OK:
        switch (item) {
        case MI_SLOT:
            if (menu_sugg_slot >= 0) { assign_slot(menu_app, menu_sugg_slot); close_menu(); }
            else menu_pick = 1;
            break;
        case MI_UNFAV: {
            int s = fav_slot(menu_app);
            if (s >= 0) { g_cfg.fav[s][0] = 0; cfg_save(); show_toast("Removed from favourites"); }
            close_menu();
            break;
        }
        case MI_CAT: cfg_set_cat(a, a->cat + 1); break;
        case MI_SORT: snprintf(g_cfg.sort, sizeof g_cfg.sort, "%s", SORT_KEY[(sort_mode() + 1) % 3]); cfg_save(); break;
        case MI_HIDE: {
            app_toggle_hidden(a);
            show_toast(app_hidden(a) ? "Hidden · search still finds it" : "Visible again");
            int app = menu_app;
            close_menu();
            if (mode == M_SEARCH) search_keep(app);
            break;
        }
        case MI_INFO: menu_info = 1; break;
        case MI_UNINST:
            if (!a->pkg_state) {   // looking up the package takes a moment on the device
                show_toast("Checking package …");
                render(now_ms());
                toast_until = 0;
                uninstall_check(a);
            }
            if (a->pkg_state < 0) {
                char m[140];
                snprintf(m, sizeof m, "Cannot uninstall: %s", a->pkg_why);
                show_toast(m);
            } else if (!pkg_info(a->pkg, &un_pi)) {
                un_app = menu_app; un_stage = U_CONFIRM; un_sel = 0; un_tries = 0;   // default: cancel
                un_pw[0] = un_err[0] = 0;
                un_opened = now_ms();
                mode = M_UNINST;
            } else show_toast("Cannot read package information");
            break;
        }
        break;
    }
}

static void uninst_close(void)
{
    explicit_bzero(un_pw, sizeof un_pw);
    mode = M_MENU;
}

static void uninst_run(const char *pw)
{
    un_stage = U_RUNNING;
    render(now_ms());
    char msg[96];
    int rc = pkg_remove(un_pi.name, pw, msg, sizeof msg);
    explicit_bzero(un_pw, sizeof un_pw);
    if (rc == 1 || rc == 2) {   // sudo wants the password (again)
        if (rc == 2 && ++un_tries >= 3) { show_toast("Wrong password 3 times · cancelled"); mode = M_MENU; return; }
        un_stage = U_PASSWORD;
        if (rc == 2) snprintf(un_err, sizeof un_err, "Wrong password, try again"); else un_err[0] = 0;
        return;
    }
    char name[64], m[160];
    snprintf(name, sizeof name, "%s", g_apps[un_app].name);
    if (rc == 0) {
        app_forget(g_apps[un_app].id);
        for (int i = 0; i < un_pi.ndesktops; i++) if (app_find(un_pi.desktops[i]) >= 0) app_forget(un_pi.desktops[i]);
        snprintf(m, sizeof m, "%s uninstalled", name);
        menu_app = -1;
        mode = menu_from_search ? M_SEARCH : M_GRID;
        build_view();
        if (mode == M_SEARCH) run_search();
    } else {
        snprintf(m, sizeof m, "Not uninstalled: %s", msg);
        mode = M_MENU;
    }
    show_toast(m);
}

void key_uninst(int code, int repeat)
{
    if (un_stage == U_RUNNING) return;
    if (code == KEY_ESC) { uninst_close(); return; }
    if (un_stage == U_CONFIRM) {
        switch (code) {
        case KEY_Z: case KEY_LEFT: case KEY_F: case KEY_UP: un_sel = 0; break;
        case KEY_C: case KEY_RIGHT: case KEY_X: case KEY_DOWN: un_sel = 1; break;
        case KEY_ENTER: case KEY_KPENTER: case KEY_OK:
            // a fresh press, not the key that opened the dialog still being held
            if (repeat || now_ms() - un_opened < 400) return;
            if (un_sel == 1) uninst_run(NULL); else uninst_close();
            break;
        }
        return;
    }
    // password entry
    if (code == KEY_ENTER || code == KEY_KPENTER || code == KEY_OK) { if (!repeat && un_pw[0]) uninst_run(un_pw); return; }
    if (code == KEY_BACKSPACE) { size_t n = strlen(un_pw); if (n) un_pw[n - 1] = 0; return; }
    const char *c = key_char(code);
    if (c && strlen(un_pw) + 1 < sizeof un_pw) {
        char ch = c[0];
        if (g_shift && ch >= 'a' && ch <= 'z') ch = (char)(ch - 32);
        size_t n = strlen(un_pw);
        un_pw[n] = ch; un_pw[n + 1] = 0;
        un_err[0] = 0;
    }
}
