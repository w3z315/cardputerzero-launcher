// Self-checks run without a display: --layout-check measures every tile, --hint-check renders every
// screen state and compares the hint bar with the keys that work there.
#define _GNU_SOURCE
#include "ui.h"
#include "settings.h"
#include <string.h>

// --layout-check: for every tile of every tab and page, measure where icon and name ink actually
// sit and report anything more than half a pixel off the tile's centre line.
int layout_check(void)
{
    int issues = 0, tiles = 0;
    grid_geom_t g;
    grid_geom(&g);
    for (int t = 0; t < tab_n(); t++) {
        if (!tab_shown(t)) continue;
        tab = t;
        build_view();
        for (int pg = 0; pg < pages(); pg++) {
            tab_page[t] = pg;
            for (int pos = 0; pos < g.per_page; pos++) {
                int a = view_at(pos);
                if (a < 0) continue;
                app_t *ap = &g_apps[a];
                int x0 = g.ox + (pos % g.cols) * (g.tile_w + g.gap_x);
                double cx = x0 + g.tile_w / 2.0;
                tiles++;
                app_icons(ap);
                if (ap->ic_state == 1) {
                    int l, r;
                    const icon_t *ic = g.icon_sz >= 36 ? &ap->ic36 : g.icon_sz >= 32 ? &ap->ic32 : &ap->ic24;
                    icon_ink(ic, &l, &r);
                    double c = x0 + (g.tile_w - g.icon_sz) / 2 + (l + r) / 2.0;
                    if (c - cx > 0.5 || cx - c > 0.5) { printf("%-9s %-18s Icon   %+.1f px\n", tab_label(t), ap->name, c - cx); issues++; }
                }
                name_fit_t nf = fit_name(ap->name, g.text_w, g.max_lines);
                const char *ln[2] = {nf.l1, nf.l2};
                for (int k = 0; k < nf.lines; k++) {
                    int l, r;
                    gfx_text_ink(nf.f, ln[k], &l, &r);
                    if (r - l > g.text_w) { printf("%-9s %-18s line %d too wide (%d px)\n", tab_label(t), ap->name, k + 1, r - l); issues++; continue; }
                    int x = (int)cx - (l + r + 1) / 2;
                    double c = x + (l + r) / 2.0;
                    if (c - cx > 0.5 || cx - c > 0.5) { printf("%-9s %-18s line %d %+.1f px\n", tab_label(t), ap->name, k + 1, c - cx); issues++; }
                    if (x + l < x0 + 3 || x + r > x0 + g.tile_w - 3) { printf("%-9s %-18s line %d under 3 px margin\n", tab_label(t), ap->name, k + 1); issues++; }
                }
                printf("  %-9s S%d %d %-18s %s%s%s%s\n", tab_label(t), pg + 1, (pos + 1) % 10, ap->name,
                       nf.f == F_COND10 ? "[condensed] " : "", nf.l1, nf.lines == 2 ? " / " : "", nf.lines == 2 ? nf.l2 : "");
            }
        }
    }
    printf("%d tiles checked, %d deviations\n", tiles, issues);
    return issues ? 1 : 0;
}

// --hint-check: render every screen state and check that the keys that work there are in the hint
// bar and that the bar does not run out of room.
static int hint_need(const char *screen, const char *const *keys)
{
    int bad = 0;
    for (int i = 0; keys[i]; i++) {
        char k[24];
        snprintf(k, sizeof k, "%s|", keys[i]);
        if (!strstr(g_hint_keys, k)) { printf("MISSING %-27s key %s (bar: %s)\n", screen, keys[i], g_hint_keys); bad++; }
    }
    if (g_hint_over) { printf("TOO WIDE %-26s (bar: %s)\n", screen, g_hint_keys); bad++; }
    if (!bad) printf("ok     %-28s %s\n", screen, g_hint_keys);
    return bad;
}

int hint_check(void)
{
    int bad = 0;
    char name[64];
    toast_until = 0;
    g_no_preload = 1;
    static const char *const grid_app[] = {"Space", "TAB", "Q/E", "S", "P", NULL};
    static const char *const grid_sugg[] = {"OK", "TAB", "Q/E", "S", "P", NULL};
    static const char *const grid_empty[] = {"OK", "Space", "Q/E", "S", "P", NULL};
    for (int so = 0; so < 3; so++)
    for (int t = 0; t < tab_n(); t++) {
        snprintf(g_cfg.sort, sizeof g_cfg.sort, "%s", SORT_KEY[so]);
        if (!tab_shown(t)) continue;
        tab = t;
        build_view();
        int pp = grid_per_page();
        for (int pg = 0; pg < pages(); pg++)
            for (int pos = 0; pos < pp; pos++) {
                tab_page[t] = pg; tab_sel[t] = pos;
                int a = view_at(pos);
                if (a == V_BEYOND) continue;
                screen_reset();
                render(now_ms());
                snprintf(name, sizeof name, "grid %s %s p%d slot %d", tab_label(t), SORT_KEY[so], pg + 1, (pos + 1) % 10);
                int sugg = t == TAB_FAV && view_sugg[pg * pp + pos];
                bad += hint_need(name, a >= 0 ? (sugg ? grid_sugg : grid_app) : grid_empty);
            }
    }
    static const char *const search_k[] = {"fn+F/X", "OK", "TAB", NULL};
    screen_reset(); screen_push(S_SEARCH); pick_slot = -1; snprintf(query, sizeof query, "lo"); run_search(); render(now_ms());
    bad += hint_need("search with hits", search_k);
    static const char *const search_none[] = {"⌫", "ESC", NULL};
    snprintf(query, sizeof query, "zzzzz"); run_search(); render(now_ms());
    bad += hint_need("search without hits", search_none);
    static const char *const menu_k[] = {"F/X", "OK", "ESC", NULL};
    tab = TAB_ALL; build_view(); screen_reset(); open_menu(view[0]); render(now_ms());
    bad += hint_need("App menu", menu_k);
    static const char *const help_k[] = {"Z/C", "ESC", NULL};
    screen_push(S_HELP); for (help_page = 0; help_page < HELP_PAGES; help_page++) {
        render(now_ms());
        snprintf(name, sizeof name, "help page %d", help_page + 1);
        bad += hint_need(name, help_k);
    }
    static const char *const quick_k[] = {"F/X/Z/C", "OK", "1–8", "ESC", NULL};
    open_quick(); render(now_ms());
    bad += hint_need("Quick controls", quick_k);
    static const char *const st_val[] = {"F/X", "Z/C", "ESC", NULL};
    static const char *const st_pg[] = {"F/X", "OK", "ESC", NULL};
    for (int pg = 0; pg < P_N; pg++) {
        open_settings(P_MAIN);
        if (pg != P_MAIN) st_go(pg);
        for (st_sel = 0; st_sel < st_n; st_sel++) {
            srow_t *r = &st_rows[st_sel];
            if (r->type == SR_HEAD || r->type == SR_INFO || r->type == SR_TEXT) continue;
            render(now_ms());
            snprintf(name, sizeof name, "settings %s: %s", PAGE_TITLE[pg], r->label);
            bad += hint_need(name, r->type == SR_VALUE ? st_val : st_pg);
        }
    }
    printf("%d problems\n", bad);
    return bad ? 1 : 0;
}
