// Key help (fn+H): three pages, opened from the grid, search, app menu and settings.
#define _GNU_SOURCE
#include "ui.h"

int help_return = M_GRID, help_page;

void draw_help(void)
{
    static const char *const title[HELP_PAGES] = {"In the grid", "In search and app menu", "Device"};
    static const char *const rows[HELP_PAGES][8][2] = {
        {{"F/X/Z/C", "Move selection (or arrows)"}, {"1–0", "Start tile on this page"},
         {"OK", "Start · empty slot: assign"}, {"Space", "Open search"}, {"Q/E · S · P", "Tab · sort · settings"},
         {"D · TAB", "Quick controls · app menu"}, {"ESC", "Go to ★, slot 1"}, {"⌫", "Select last started app"}},
        {{"type", "Filter results"}, {"fn+F/X", "Choose hit"}, {"fn+L/M", "Jump three hits"},
         {"OK", "Start hit"}, {"TAB", "App menu for the hit"}, {"⌫", "Delete character"},
         {"ESC", "back"}, {"1–0", "Menu: slot after “Put on slot”"}},
        {{"fn+U/I", "Brightness − / +"}, {"fn+A", "Mute / unmute"}, {"fn+S/D", "Volume down / up"},
         {"fn+J", "Screenshot (~/Pictures/Screenshots)"}, {"TAB 3 s", "Lock · TAB, ENTER unlocks"},
         {"ESC 1.5 s", "End the running app"}, {NULL, NULL}, {"fn+H", "This help"}}};
    if (g_has_wall) gfx_rect_a(0, HEAD_H, SCR_W, SCR_H - HEAD_H - HINT_H, C_BG, 200);
    gfx_text(F_BOLD, 8, 33, title[help_page], C_ACCENT);
    for (int i = 0, row = 0; i < 8; i++) {
        const char *k = rows[help_page][i][0], *t = rows[help_page][i][1];
        if (help_page == 2 && i == 6) {   // only under APPLaunch: holding on reaches the old launcher
            if (opt_standalone) continue;
            k = "ESC 3 s";
            t = "Back to the old launcher";
        }
        int y = 38 + row++ * 14;
        int kw = gfx_text_w(F_SMALL, k);
        gfx_rrect(8, y, kw + 8, 13, 3, C_PILL);
        gfx_text(F_SMALL, 12, y + 10, k, C_TEXT);
        gfx_text_fit(F_TEXT, 86, y + 10, t, 228, C_TEXT);
    }
}

void help_hints(void)
{
    char r[32];
    snprintf(r, sizeof r, "%d/%d · %s", help_page + 1, HELP_PAGES, launcher_version);
    draw_hints("Z/C", "page", "ESC", "back", NULL, NULL, r);
}

void key_help(int code)
{
    if (code == KEY_C || code == KEY_RIGHT || code == KEY_X || code == KEY_DOWN) { if (help_page + 1 < HELP_PAGES) help_page++; }
    else if (code == KEY_Z || code == KEY_LEFT || code == KEY_F || code == KEY_UP) { if (help_page > 0) help_page--; }
    else if (code == KEY_ESC || code == KEY_ENTER || code == KEY_OK) mode = help_return;
}
