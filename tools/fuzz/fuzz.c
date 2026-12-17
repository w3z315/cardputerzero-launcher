// Mutation fuzzer for the file parsers in apps.c: config.json (cfg_load, cfg_save) and .desktop
// files (apps_load), plus the search. Built with AddressSanitizer and UndefinedBehaviorSanitizer by
// `make fuzz`; no fuzzing library needed. Each round writes a mutated seed into a temporary HOME
// and app root, loads it, saves the config and loads it again: a file the launcher wrote itself must
// always read back without being treated as broken.
//
//   build/fuzz/fuzz SEED_DIR ROUNDS [RANDOM_SEED]
#include "../../src/launcher.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int icon_load(const char *path, int size, icon_t *out) { (void)path; (void)size; (void)out; return -1; }

#define MAXSEED 32
#define MAXLEN 8192   // keeps nesting shallow enough for the recursive parser (see the S8 issue)
static char *seeds[2][MAXSEED];   // 0: config, 1: desktop
static size_t seedlen[2][MAXSEED];
static int nseeds[2];
static unsigned long long rng = 88172645463325252ULL;
static unsigned rnd(unsigned n) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return n ? (unsigned)(rng % n) : 0; }

static const char *const DICT[] = {"{", "}", "[", "]", "\"", ",", ":", "null", "true", "false", "-1", "1e999",
    "\\u00", "\\", "\"favorites\"", "\"hidden\"", "\"categories\"", "\"counts\"", "\"picks\"", "\"sort\"",
    "\"lock\"", "\"wallpaper\"", "\"version\"", "\"grid_cols\"", "\"grid_rows\"", "\"tile_style\"",
    "\"tile_labels\"", "\"tile_digits\"", "\"start_tab\"", "\"wall_dim\"", "\"tabs\"", "\"tabs_always\"",
    "\"tabs_hidden\"", "\n", "=", "[Desktop Entry]", "Name=", "Exec=", "Icon=",
    "Categories=", "Terminal=true", "NoDisplay=true", ";", "\xc3\xa4", "\xff", "\0"};

static size_t mutate(char *buf, size_t n)
{
    int ops = 1 + rnd(6);
    for (int k = 0; k < ops; k++) {
        unsigned op = rnd(5);
        if (op == 0 && n) buf[rnd(n)] = (char)rnd(256);                         // flip a byte
        else if (op == 1 && n) { size_t at = rnd(n), len = 1 + rnd(16);        // delete
            if (at + len > n) len = n - at;
            memmove(buf + at, buf + at + len, n - at - len); n -= len; }
        else if (op == 2) { const char *w = DICT[rnd(sizeof DICT / sizeof *DICT)];   // insert a token
            size_t wl = strlen(w) ? strlen(w) : 1, at = rnd(n + 1);
            if (n + wl < MAXLEN) { memmove(buf + at + wl, buf + at, n - at); memcpy(buf + at, w, wl); n += wl; } }
        else if (op == 3 && n) n = rnd(n);                                       // truncate
        else if (op == 4 && n > 4) { size_t a = rnd(n), b = rnd(n), len = 1 + rnd(32);   // copy a span
            if (a + len > n) len = n - a;
            char span[32];
            memcpy(span, buf + a, len);
            if (n + len < MAXLEN) { memmove(buf + b + len, buf + b, n - b); memcpy(buf + b, span, len); n += len; } }
    }
    return n;
}

static void write_file(const char *path, const char *buf, size_t n)
{
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(2); }
    fwrite(buf, 1, n, f);
    fclose(f);
}

static void load_seeds(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) { perror(dir); exit(2); }
    struct dirent *e;
    while ((e = readdir(d))) {
        int kind = strstr(e->d_name, ".json") ? 0 : strstr(e->d_name, ".desktop") ? 1 : -1;
        if (kind < 0 || nseeds[kind] >= MAXSEED) continue;
        char p[1024];
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        FILE *f = fopen(p, "rb");
        if (!f) continue;
        char *b = malloc(MAXLEN);
        size_t n = fread(b, 1, MAXLEN - 1, f);
        fclose(f);
        seeds[kind][nseeds[kind]] = b;
        seedlen[kind][nseeds[kind]++] = n;
    }
    closedir(d);
    if (!nseeds[0] || !nseeds[1]) { fprintf(stderr, "fuzz: need .json and .desktop seeds in %s\n", dir); exit(2); }
}

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "usage: %s SEED_DIR ROUNDS [RANDOM_SEED]\n", argv[0]); return 2; }
    load_seeds(argv[1]);
    long rounds = atol(argv[2]);
    if (argc > 3) rng ^= strtoull(argv[3], NULL, 10) * 2654435761ULL;
    char tmp[] = "/tmp/launcher-fuzz-XXXXXX";
    if (!mkdtemp(tmp)) { perror("mkdtemp"); return 2; }
    char home[256], cfgdir[300], cfg[400], root[256], apps[300];
    snprintf(home, sizeof home, "%s/home", tmp);
    snprintf(cfgdir, sizeof cfgdir, "%s/.config/cardputerzero-launcher", home);
    snprintf(cfg, sizeof cfg, "%s/config.json", cfgdir);
    snprintf(root, sizeof root, "%s/root", tmp);
    snprintf(apps, sizeof apps, "%s/applications", root);
    mkdir(home, 0755); mkdir(root, 0755); mkdir(apps, 0755);
    char p[700];
    snprintf(p, sizeof p, "%s/.config", home); mkdir(p, 0755); mkdir(cfgdir, 0755);
    setenv("HOME", home, 1);
    g_root = root;
    static char buf[MAXLEN + 64];
    for (long r = 0; r < rounds; r++) {
        // a few .desktop files: one mutated, the others plain seeds
        for (int i = 0; i < 3; i++) {
            int s = rnd(nseeds[1]);
            size_t n = seedlen[1][s];
            memcpy(buf, seeds[1][s], n);
            if (i == 0) n = mutate(buf, n);
            snprintf(p, sizeof p, "%s/app%d.desktop", apps, i);
            write_file(p, buf, n);
        }
        int s = rnd(nseeds[0]);
        size_t n = seedlen[0][s];
        memcpy(buf, seeds[0][s], n);
        n = mutate(buf, n);
        write_file(cfg, buf, n);
        free(g_apps); g_apps = NULL; g_napps = 0;   // apps_load is meant to run once per process
        apps_load();
        cfg_load();
        int hits[64];
        search("a", hits, 64);
        search("\xc3\xa4x", hits, 64);
        cfg_save();
        if (cfg_load() != CFG_OK) {   // what we wrote ourselves must read back cleanly
            fprintf(stderr, "fuzz: round %ld: the launcher's own config did not read back\n", r);
            return 1;
        }
        // drop the kept broken copies
        DIR *d = opendir(cfgdir);
        struct dirent *e;
        while (d && (e = readdir(d))) if (strstr(e->d_name, ".bad-")) { snprintf(p, sizeof p, "%s/%s", cfgdir, e->d_name); unlink(p); }
        if (d) closedir(d);
    }
    printf("fuzz: %ld rounds, no crash, every saved config read back\n", rounds);
    return 0;
}
