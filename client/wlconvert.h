/*
 * wlconvert.h - .ai and other printed files turned into what our programs read, by poppler's tools and ghostscript as children.
 * Used by mellagui-draw (PDF -> SVG) and mellagui-pdf (the PostScript of an old .ai -> PDF).
 *
 * The child is waited for here (a window stands still meanwhile), at most `seconds`; then it is killed.
 */
#ifndef MELLAGUI_WLCONVERT_H
#define MELLAGUI_WLCONVERT_H

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* Runs argv and returns what it wrote on stdout (malloc'd, a 0 after it, at most `max` bytes). NULL: it failed, took too long or said too much. */
static inline char *wlconvert_run(char *const argv[], size_t max, int seconds, size_t *len)
{
    int p[2];
    *len = 0;
    if (pipe(p))
        return NULL;
    fcntl(p[0], F_SETFD, FD_CLOEXEC);
    pid_t pid = fork();
    if (pid < 0) {
        close(p[0]);
        close(p[1]);
        return NULL;
    }
    if (pid == 0) {
        signal(SIGPIPE, SIG_DFL);
        dup2(p[1], 1);
        close(p[1]);
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) {
            dup2(nul, 0);
            dup2(nul, 2);
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    close(p[1]);
    char *buf = NULL;
    size_t cap = 0, n = 0;
    bool ok = false;
    struct timespec t0, t;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        clock_gettime(CLOCK_MONOTONIC, &t);
        long left = seconds * 1000L - ((t.tv_sec - t0.tv_sec) * 1000 + (t.tv_nsec - t0.tv_nsec) / 1000000);
        struct pollfd pf = { .fd = p[0], .events = POLLIN };
        if (left <= 0 || (poll(&pf, 1, (int)left) < 0 && errno != EINTR))
            break;
        if (!pf.revents)
            continue;
        if (n + 65537 > cap) {
            char *b = n < max ? realloc(buf, cap = cap ? cap * 2 : 1 << 18) : NULL;
            if (!b)
                break;
            buf = b;
        }
        ssize_t k = read(p[0], buf + n, cap - n - 1);
        if (k == 0) {
            ok = true;
            break;
        }
        if (k < 0 && errno != EINTR)
            break;
        n += k > 0 ? (size_t)k : 0;
    }
    close(p[0]);
    if (!ok)
        kill(pid, SIGKILL);
    int st = 0;
    pid_t w;
    while ((w = waitpid(pid, &st, 0)) < 0 && errno == EINTR)
        ;
    if (w == pid && (!WIFEXITED(st) || WEXITSTATUS(st)))
        ok = false;
    if (!ok || !buf || n > max) {
        free(buf);
        return NULL;
    }
    buf[n] = 0;
    *len = n;
    return buf;
}

/* The PostScript file `in` (an absolute path) as a PDF in the user's runtime folder; its name in out[]. The caller removes it. */
static inline bool wlconvert_ps(const char *in, char *out, size_t outsz)
{
    const char *run = getenv("XDG_RUNTIME_DIR");
    if (in[0] != '/' || (size_t)snprintf(out, outsz, "%s/mellagui-ps.XXXXXX", run && *run && !strchr(run, '%') ? run : "/tmp") >= outsz)
        return false;
    int fd = mkstemp(out);
    if (fd < 0)
        return false;
    close(fd);
    char o[4200];
    snprintf(o, sizeof(o), "-sOutputFile=%s", out);
    char *argv[] = { "gs", "-q", "-dSAFER", "-dBATCH", "-dNOPAUSE", "-dEPSCrop", "-sDEVICE=pdfwrite", "-sstdout=%stderr", o, (char *)in, NULL };
    size_t len = 0;
    char *said = wlconvert_run(argv, 1 << 20, 30, &len);
    free(said);
    char head[5] = "";
    FILE *f = said ? fopen(out, "rb") : NULL;
    bool ok = f && fread(head, 1, 5, f) == 5 && !memcmp(head, "%PDF-", 5);
    if (f)
        fclose(f);
    if (!ok)
        unlink(out);
    return ok;
}

#endif
