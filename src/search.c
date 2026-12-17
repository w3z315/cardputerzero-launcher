// Search: typing filters apps (and settings), OK starts the hit, TAB opens its app menu; also used
// to pick an app for an empty favourite slot.
#define _GNU_SOURCE
#include "ui.h"
#include "settings.h"
#include <string.h>

char query[32];
int hits[512], nhits, hit_sel, pick_slot = -1;   // pick_slot: search fills this favourite slot
static int hit_top;

void draw_search(long long now)
{
    gfx_rrect(4, 20, 312, 20, 6, C_TILE);
    gfx_rrect_stroke(4, 20, 312, 20, 6, 1, C_ACCENT);
    char cnt[32] = "";
    if (query[0] && nhits) snprintf(cnt, sizeof cnt, nhits == 1 ? "1 hit" : "%d hits", nhits);
    int cw = cnt[0] ? gfx_text_w(F_SMALL, cnt) : 0;
    int room = 310 - 11 - cw - 8;   // keep the text inside the field and clear of the count
    int x = 11;
    if (query[0]) {
        const char *s = query;
        while (*s && gfx_text_w(F_INPUT, s) > room - 8) s++;   // show the end of a long query
        if (s != query) x += gfx_text(F_INPUT, x, 35, "…", C_MUTED);
        x += gfx_text(F_INPUT, x, 35, s, C_TEXT);
    } else {
        char ph[64];
        if (pick_slot >= 0) snprintf(ph, sizeof ph, "Find app for slot %d …", (pick_slot + 1) % 10);
        else snprintf(ph, sizeof ph, "App, category, command …");
        gfx_text_fit(F_INPUT, x + 4, 35, ph, room, C_MUTED);
    }
    if ((now / 530) % 2 == 0) gfx_rect(x + 1, 24, 1, 13, C_ACCENT);
    if (cnt[0]) gfx_text(F_SMALL, 310 - cw, 34, cnt, C_MUTED);
    if (!nhits) {
        if (g_napps == 0) center_note("No apps found", "in /usr/share/APPLaunch/applications");
        else if (query[0]) {
            char m[80];
            snprintf(m, sizeof m, "Nothing found for “%s”", query);
            center_note(m, "⌫ deletes · ESC back");
        }
        return;
    }
    for (int r = 0; r < 3 && hit_top + r < nhits; r++) {
        int i = hit_top + r, y = 42 + r * 33, a = hits[i];
        if (i == hit_sel) {
            gfx_rrect(4, y, 312, 32, 7, C_SEL_BG);
            gfx_rrect_stroke(4, y, 312, 32, 7, 2, C_ACCENT);
        }
        if (a <= -1000) { draw_setting_hit(-1000 - a, y); continue; }   // a setting
        app_t *ap = &g_apps[a];
        draw_app_icon(ap, a, 10, y + 4, 25);
        int slot = fav_slot(a), sw = 0;
        if (slot >= 0) {
            char s[8];
            snprintf(s, sizeof s, "★%d", (slot + 1) % 10);
            sw = gfx_text_w(F_DIGIT, s) + 6;
            gfx_text(F_DIGIT, 309 - sw + 6, y + 14, s, C_ACCENT);
        }
        draw_name_line(42, y + 14, ap->name, 264 - sw, C_TEXT, query);
        char sub[240];
        snprintf(sub, sizeof sub, "%s%s%s%s%s · %s", cat_name(ap->cat), app_hidden(ap) ? " · hidden" : "",
                 ap->terminal ? " · terminal, APPLaunch only" : "", ap->needs_cap ? " · needs " : "", ap->needs_cap ? ap->needs_cap : "",
                 ap->comment[0] ? ap->comment : ap->id);
        gfx_text_fit(F_SMALL, 42, y + 28, sub, 266, C_MUTED);
    }
    if (nhits > hit_top + 3) {
        char m[32];
        snprintf(m, sizeof m, "↓ %d more", nhits - hit_top - 3);
        gfx_text(F_SMALL, 308 - gfx_text_w(F_SMALL, m), 151, m, C_MUTED);
    }
}

void search_hints(void)
{
    if (!nhits) draw_hints("⌫", "delete", "ESC", pick_slot >= 0 ? "cancel" : "back", NULL, NULL, NULL);
    else if (pick_slot >= 0) {
        char k[16];
        snprintf(k, sizeof k, "to %d", (pick_slot + 1) % 10);
        draw_hints("fn+F/X", "select", "OK", k, "ESC", "cancel", NULL);
    } else if (hits[hit_sel] <= -1000) draw_hints("fn+F/X", "select", "OK", "open", "ESC", "back", NULL);
    else draw_hints("fn+F/X", "select", "OK", "Start", "TAB", "Menu", NULL);
}

void run_search(void)
{
    nhits = search(query, hits, 512);
    add_setting_hits();
    hit_sel = 0; hit_top = 0;
}

void search_keep(int app)   // re-run the search, staying on the same app if it is still there
{
    nhits = search(query, hits, 512);
    add_setting_hits();
    hit_sel = 0;
    for (int i = 0; i < nhits; i++) if (hits[i] == app) hit_sel = i;
    if (hit_top > hit_sel) hit_top = hit_sel;
    if (hit_sel >= hit_top + 3) hit_top = hit_sel - 2;
    if (hit_top > 0 && hit_top + 3 > nhits) hit_top = nhits > 3 ? nhits - 3 : 0;
}

// The search always sits right on the grid: opened from Settings → Favourites, it replaces the
// settings, and leaving it returns to the grid.
void open_search(int slot)
{
    screen_reset();
    screen_push(S_SEARCH);
    pick_slot = slot;
    query[0] = 0;
    run_search();
}

void key_search(int code, int repeat)
{
    switch (code) {
    case KEY_ESC: screen_pop(); pick_slot = -1; return;
    case KEY_UP: if (hit_sel > 0) hit_sel--; break;
    case KEY_DOWN: if (hit_sel + 1 < nhits) hit_sel++; break;
    case KEY_PAGEUP: hit_sel = hit_sel >= 3 ? hit_sel - 3 : 0; break;
    case KEY_PAGEDOWN: hit_sel = hit_sel + 3 < nhits ? hit_sel + 3 : nhits > 0 ? nhits - 1 : 0; break;
    case KEY_ENTER: case KEY_KPENTER: case KEY_OK:
        if (!nhits) return;
        if (hits[hit_sel] <= -1000) { int k = -1000 - hits[hit_sel]; open_setting_hit(k); return; }
        if (pick_slot >= 0) {   // filling an empty favourite slot
            int a = hits[hit_sel];
            assign_slot(a, pick_slot);
            screen_pop();
            tab = TAB_FAV;
            build_view();
            tab_page[tab] = pick_slot / grid_per_page();
            tab_sel[tab] = pick_slot % grid_per_page();
            pick_slot = -1;
        } else {   // afterwards the grid shows the app that was started
            int a = hits[hit_sel];
            if (query[0]) pick_remember(query, g_apps[a].id);
            screen_pop();
            select_app(a);
            launch(a);
        }
        return;
    case KEY_TAB: if (nhits && hits[hit_sel] >= 0) open_menu(hits[hit_sel]); return;
    case KEY_BACKSPACE: {
        size_t n = strlen(query);
        if (n) { query[n - 1] = 0; run_search(); }
        else if (!repeat) { screen_pop(); pick_slot = -1; }   // leave only on a fresh press
        return;
    }
    default: {
        const char *c = key_char(code);
        if (c && strlen(query) + 1 < sizeof query) {
            if (c[0] == ' ' && !query[0]) return;
            strcat(query, c);
            run_search();
        }
    }
    }
    if (hit_sel < hit_top) hit_top = hit_sel;
    if (hit_sel >= hit_top + 3) hit_top = hit_sel - 2;
}
