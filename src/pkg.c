// Debian package lookups and removal for "Deinstallieren …". Nothing goes through a shell: every
// command runs via execv with a fixed argument array, and package names are checked first.
#define _GNU_SOURCE   // pipe2
#include "launcher.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

// Test hooks for the simulator: replacement programs for dpkg-query and sudo.
static const char *dpkg_query(void) { const char *p = getenv("LAUNCHER_DPKG_QUERY"); return p && *p ? p : "/usr/bin/dpkg-query"; }
static const char *sudo_bin(void) { const char *p = getenv("LAUNCHER_SUDO"); return p && *p ? p : "/usr/bin/sudo"; }

int pkg_name_ok(const char *s)   // Debian policy: [a-z0-9][a-z0-9.+-]+
{
    size_t n = strlen(s);
    if (n < 2 || n > 100 || !(islower((unsigned char)s[0]) || isdigit((unsigned char)s[0]))) return 0;
    for (size_t i = 0; i < n; i++)
        if (!(islower((unsigned char)s[i]) || isdigit((unsigned char)s[i]) || s[i] == '.' || s[i] == '+' || s[i] == '-'))
            return 0;
    return 1;
}

// Run argv, optionally feeding `input` on stdin; collect stdout+stderr into out. Returns the exit
// code, or -1 on failure / timeout. On timeout the child is killed, unless keep_running is set:
// then it is left alone (the main loop reaps it) - for dpkg, which must not be stopped half way.
int run_cmd_ex(char *const argv[], const char *input, char *out, size_t cap, int timeout_ms, int keep_running)
{
    int in[2], o[2];
    if (pipe2(in, O_CLOEXEC)) return -1;
    if (pipe2(o, O_CLOEXEC)) { close(in[0]); close(in[1]); return -1; }
    // After fork another thread may hold libc locks. Prepare the environment before forking.
    size_t count = 0;
    while (environ[count]) count++;
    char *env[count + 3];
    size_t nenv = 0;
    for (size_t i = 0; i < count; i++)
        if (strncmp(environ[i], "LC_ALL=", 7) && strncmp(environ[i], "DEBIAN_FRONTEND=", 16))
            env[nenv++] = environ[i];
    env[nenv++] = "LC_ALL=C";
    env[nenv++] = "DEBIAN_FRONTEND=noninteractive";
    env[nenv] = NULL;
    pid_t pid = fork();
    if (pid < 0) { close(in[0]); close(in[1]); close(o[0]); close(o[1]); return -1; }
    if (pid == 0) {   // dup2 clears close-on-exec on 0, 1 and 2; everything else closes at exec
        dup2(in[0], 0); dup2(o[1], 1); dup2(o[1], 2);
        execve(argv[0], argv, env);
        _exit(127);
    }
    close(in[0]); close(o[1]);
    if (input) { ssize_t w = write(in[1], input, strlen(input)); (void)w; }
    close(in[1]);
    fcntl(o[0], F_SETFL, O_NONBLOCK);
    size_t n = 0;
    if (cap) out[0] = 0;
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    int status = 0, done = 0;
    for (;;) {
        char buf[512];
        ssize_t r;
        int eof = 0;
        while ((r = read(o[0], buf, sizeof buf)) > 0)
            for (ssize_t i = 0; i < r; i++) if (n + 1 < cap) { out[n++] = buf[i]; out[n] = 0; }
        if (r == 0) eof = 1;
        if (done) break;
        if (waitpid(pid, &status, WNOHANG) == pid) { done = 1; continue; }   // one more read for the rest
        struct timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        long long elapsed = (t.tv_sec - t0.tv_sec) * 1000LL + (t.tv_nsec - t0.tv_nsec) / 1000000LL;
        if (elapsed > timeout_ms) {
            if (!keep_running) { kill(pid, SIGKILL); waitpid(pid, &status, 0); }
            close(o[0]);
            return -1;
        }
        int rem = (int)(timeout_ms - elapsed);
        if (eof) {
            usleep(2000);   // stdout/stderr closed, child is exiting right now
        } else {
            struct pollfd pfd = {o[0], POLLIN, 0};
            poll(&pfd, 1, rem > 50 ? 50 : rem);
        }
    }
    close(o[0]);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

int run_cmd(char *const argv[], const char *input, char *out, size_t cap, int timeout_ms)
{
    return run_cmd_ex(argv, input, out, cap, timeout_ms, 0);
}

// Which package installed this file? 0 and pkg on success.
int pkg_of_file(const char *path, char *pkg, size_t cap)
{
    char out[1024];
    char *argv[] = {(char *)dpkg_query(), "-S", (char *)path, NULL};
    if (run_cmd(argv, NULL, out, sizeof out, 15000) != 0) return -1;
    char *colon = strchr(out, ':');   // "package: /path" (or "pkg:arch: /path")
    if (!colon) return -1;
    *colon = 0;
    if (!pkg_name_ok(out) || strchr(out, ',')) return -1;   // diversions list several packages
    snprintf(pkg, cap, "%s", out);
    return 0;
}

// Version, installed size (KiB) and the other .desktop files of the package.
int pkg_info(const char *pkg, pkg_info_t *pi)
{
    memset(pi, 0, sizeof *pi);
    snprintf(pi->name, sizeof pi->name, "%s", pkg);
    char out[4096];
    char *a1[] = {(char *)dpkg_query(), "-W", "-f=${Version}\t${Installed-Size}\t${Priority}\t${Essential}\n", (char *)pkg, NULL};
    if (run_cmd(a1, NULL, out, sizeof out, 15000) != 0) return -1;
    char prio[32] = "", ess[16] = "";
    if (sscanf(out, "%63[^\t]\t%ld\t%31[^\t]\t%15[^\n]", pi->version, &pi->size_kb, prio, ess) < 2) return -1;
    pi->essential = !strcmp(ess, "yes") || !strcmp(prio, "required");
    char *a2[] = {(char *)dpkg_query(), "-L", (char *)pkg, NULL};
    if (run_cmd(a2, NULL, out, sizeof out, 15000) != 0) return 0;
    char *sp = NULL;
    for (char *l = strtok_r(out, "\n", &sp); l; l = strtok_r(NULL, "\n", &sp)) {
        const char *b = strrchr(l, '/');
        size_t n = strlen(l);
        if (b && n > 8 && !strcmp(l + n - 8, ".desktop") && strstr(l, "/applications/") && pi->ndesktops < 8)
            snprintf(pi->desktops[pi->ndesktops++], sizeof pi->desktops[0], "%.*s", (int)(strlen(b + 1) - 8), b + 1);
    }
    return 0;
}

// dpkg -r (not purge, no autoremove) through sudo. password NULL: only try without asking.
// Returns 0 on success, 1 when sudo wants a password, 2 for a wrong password, -1 on other errors;
// msg gets a short reason.
int pkg_remove(const char *pkg, const char *password, char *msg, size_t cap)
{
    if (!pkg_name_ok(pkg)) { snprintf(msg, cap, "invalid package name"); return -1; }
    char out[4096];
    int rc;
    if (!password) {
        char *argv[] = {(char *)sudo_bin(), "-n", "--", "/usr/bin/dpkg", "-r", (char *)pkg, NULL};
        rc = run_cmd_ex(argv, NULL, out, sizeof out, 600000, 1);   // dpkg must not be killed half way
        if (rc != 0 && (strstr(out, "password is required") || strstr(out, "a terminal is required"))) {
            snprintf(msg, cap, "Password required");
            return 1;
        }
    } else {
        char in[160];
        snprintf(in, sizeof in, "%s\n", password);
        char *argv[] = {(char *)sudo_bin(), "-S", "-p", "", "--", "/usr/bin/dpkg", "-r", (char *)pkg, NULL};
        rc = run_cmd_ex(argv, in, out, sizeof out, 600000, 1);
        explicit_bzero(in, sizeof in);
        if (rc != 0 && (strstr(out, "incorrect password") || strstr(out, "Sorry, try again") ||
                        strstr(out, "no password was provided"))) {
            snprintf(msg, cap, "Wrong password");
            return 2;
        }
    }
    if (rc == 0) { snprintf(msg, cap, "removed"); return 0; }
    // last non-empty line of the output as the reason
    char *last = NULL, *sp = NULL;
    for (char *l = strtok_r(out, "\n", &sp); l; l = strtok_r(NULL, "\n", &sp)) if (*l) last = l;
    snprintf(msg, cap, "%s", rc < 0 ? "still running in the background" : last ? last : "dpkg reported an error");
    return -1;
}

// Run cmd (absolute path and arguments) as root through sudo. password NULL: only try without asking
// (cached credentials). Returns the command's exit code, SUDO_NEED_PW, SUDO_BAD_PW or -1 (timeout or
// sudo itself failed). out gets the combined output. The password reaches sudo on stdin only.
int sudo_cmd(const char *const cmd[], const char *password, char *out, size_t cap, int timeout_ms)
{
    char *argv[24];
    int n = 0;
    argv[n++] = (char *)sudo_bin();
    if (password) { argv[n++] = "-S"; argv[n++] = "-p"; argv[n++] = ""; }
    else argv[n++] = "-n";
    argv[n++] = "--";
    for (int i = 0; cmd[i] && n < 23; i++) argv[n++] = (char *)cmd[i];
    argv[n] = NULL;
    char in[160] = "";
    if (password) snprintf(in, sizeof in, "%s\n", password);
    int rc = run_cmd(argv, password ? in : NULL, out, cap, timeout_ms);
    explicit_bzero(in, sizeof in);
    if (rc != 0 && !password && (strstr(out, "password is required") || strstr(out, "a terminal is required"))) return SUDO_NEED_PW;
    if (rc != 0 && password && (strstr(out, "incorrect password") || strstr(out, "Sorry, try again") ||
                                strstr(out, "no password was provided"))) return SUDO_BAD_PW;
    return rc;
}

// Installed version of pkg, 0 on success.
int pkg_version(const char *pkg, char *out, size_t cap)
{
    char buf[256];
    char *argv[] = {(char *)dpkg_query(), "-W", "-f=${Version}", (char *)pkg, NULL};
    if (!pkg_name_ok(pkg) || run_cmd(argv, NULL, buf, sizeof buf, 15000) != 0 || !buf[0]) return -1;
    buf[strcspn(buf, "\n")] = 0;
    snprintf(out, cap, "%s", buf);
    return 0;
}
