#include "askclaude.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include "json.h"
#include "srvai.h"                      /* the curl settings: the same as the server program's (and aiconf.h) */

#define OUT_MAX (1u << 20)

struct askclaude {
    pid_t pid;                              /* 0 once reaped */
    int fd;                                 /* curl's output (and its complaints), -1 once closed */
    char body[PATH_MAX];
    char *out;
    size_t n, cap;
};

void askclaude_model(char *out, size_t n)
{
    const char *env = getenv("MELLAGUI_AI_MODEL");
    if (env && *env)
        snprintf(out, n, "%s", env);
    else if (!aiconf_get("model", out, n) || !*out)
        snprintf(out, n, "%s", SRV_AI_DEFAULT_MODEL);
}

bool askclaude_takes_fallbacks(const char *model)        /* the models the service re-asks elsewhere when one declines */
{
    return !strcmp(model, "claude-sonnet-5-5") || !strcmp(model, "claude-opus-5-5");
}

static int body_file(const char *text, char *path, size_t n)
{
    const char *dir = getenv("XDG_RUNTIME_DIR");
    snprintf(path, n, "%s/mellagui-ask-XXXXXX", dir && *dir ? dir : "/tmp");
    int fd = mkstemp(path);                  /* (0600) */
    if (fd < 0)
        return -1;
    size_t len = strlen(text);
    ssize_t k = write(fd, text, len);
    close(fd);
    if (k != (ssize_t)len) {
        unlink(path);
        return -1;
    }
    return 0;
}

struct askclaude *askclaude_start(const char *body, const char *model, int max_seconds, char *err, size_t en)
{
    char key[256];
    if (!aiconf_enabled() || !aiconf_key_read(key, sizeof(key))) {
        snprintf(err, en, "%s", "Switch the assistant on and give a key in Settings > Assistant.");
        return NULL;
    }
    const char *url = getenv("MELLAGUI_AI_URL"), *curl = getenv("MELLAGUI_CURL");
    struct askclaude *c = calloc(1, sizeof(*c));
    char *cfg = NULL;
    int in[2] = { -1, -1 }, out[2] = { -1, -1 };
    snprintf(err, en, "%s", "Cannot ask Claude.");
    if (!c || !body || body_file(body, c->body, sizeof(c->body)) < 0)
        goto fail;
    c->fd = -1;
    cfg = srv_ai_config(c->body, key, url && *url ? url : SRV_AI_DEFAULT_URL);
    if (!cfg || pipe2(in, O_CLOEXEC) < 0 || pipe2(out, O_CLOEXEC) < 0)
        goto fail;
    pid_t parent = getpid();
    c->pid = fork();
    if (c->pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (getppid() != parent)
            _exit(1);
        dup2(in[0], 0);
        dup2(out[1], 1);
        dup2(out[1], 2);
        const char *prog = curl && *curl ? curl : "curl";
        execlp(prog, prog, "-q", "-K", "-", (char *)NULL);
        static const char no[] = "curl could not be started (is it installed?)\n";
        if (write(1, no, sizeof(no) - 1) < 0) {}
        _exit(127);
    }
    if (c->pid < 0) {
        c->pid = 0;
        goto fail;
    }
    close(in[0]);
    close(out[1]);
    /* the settings are far smaller than a pipe holds; a later line of curl's settings wins over an earlier one */
    char more[200];
    snprintf(more, sizeof(more), "max-time = %d\n%s", max_seconds,
             askclaude_takes_fallbacks(model) ? "header = \"anthropic-beta: server-side-fallback-2026-07-01\"\n" : "");
    if (write(in[1], cfg, strlen(cfg)) < 0 || write(in[1], more, strlen(more)) < 0) {}
    close(in[1]);
    fcntl(out[0], F_SETFL, O_NONBLOCK);
    c->fd = out[0];
    memset(key, 0, sizeof(key));
    memset(cfg, 0, strlen(cfg));
    free(cfg);
    err[0] = 0;
    return c;
fail:
    for (int i = 0; i < 2; i++) {
        if (in[i] >= 0)
            close(in[i]);
        if (out[i] >= 0)
            close(out[i]);
    }
    memset(key, 0, sizeof(key));
    if (cfg)
        memset(cfg, 0, strlen(cfg));
    free(cfg);
    if (c && c->body[0])
        unlink(c->body);
    free(c);
    return NULL;
}

bool askclaude_poll(struct askclaude *c, const char **text)
{
    while (c->fd >= 0) {
        if (c->n + 4096 > c->cap) {
            size_t cap = c->cap * 2 + 16384;
            char *s = cap <= OUT_MAX ? realloc(c->out, cap) : NULL;
            if (!s) {
                close(c->fd);               /* far too long: what there is will not parse, the caller says so */
                c->fd = -1;
                break;
            }
            c->out = s;
            c->cap = cap;
        }
        ssize_t k = read(c->fd, c->out + c->n, c->cap - c->n - 1);
        if (k > 0) {
            c->n += (size_t)k;
        } else if (k < 0 && errno == EINTR) {
            continue;
        } else if (k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return false;
        } else {
            close(c->fd);
            c->fd = -1;
        }
    }
    if (c->pid > 0) {
        int status;
        if (waitpid(c->pid, &status, WNOHANG) == 0)
            return false;                   /* (the output is closed, the process is not quite gone) */
        c->pid = 0;
    }
    if (c->out)
        c->out[c->n] = 0;
    *text = c->out ? c->out : "";
    return true;
}

void askclaude_free(struct askclaude *c)
{
    if (!c)
        return;
    if (c->pid > 0) {
        kill(c->pid, SIGKILL);
        while (waitpid(c->pid, NULL, 0) < 0 && errno == EINTR)
            ;
    }
    if (c->fd >= 0)
        close(c->fd);
    unlink(c->body);
    free(c->out);
    free(c);
}

/* ---- a move of a board game ---- */

static void add(char *out, size_t n, size_t *k, const char *fmt, ...)
{
    if (*k >= n)
        return;
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(out + *k, n - *k, fmt, ap);
    va_end(ap);
    *k += r > 0 ? (size_t)r : 0;
}

bool askclaude_move_body(const char *model, const char *system, const char *user, const char *const *moves, int n, char *out, size_t size)
{
    if (n <= 0)
        return false;
    size_t ulen = strlen(user) * 2 + 16, slen = strlen(system) * 2 + 16, k = 0;
    char *quser = malloc(ulen), *qsys = malloc(slen), qmodel[128], qmove[160];
    bool ok = quser && qsys;
    if (ok) {
        json_quote(user, quser, ulen);
        json_quote(system, qsys, slen);
        json_quote(model, qmodel, sizeof(qmodel));
        add(out, size, &k, "{\"model\":%s,\"max_tokens\":16000,%s", qmodel, askclaude_takes_fallbacks(model) ? "\"fallbacks\":\"default\"," : "");
        add(out, size, &k, "\"output_config\":{\"effort\":\"medium\",\"format\":{\"type\":\"json_schema\",\"schema\":{\"type\":\"object\",\"properties\":{"
                           "\"move\":{\"type\":\"string\",\"enum\":[");
        for (int i = 0; i < n; i++) {
            json_quote(moves[i], qmove, sizeof(qmove));
            add(out, size, &k, "%s%s", i ? "," : "", qmove);
        }
        add(out, size, &k, "]},\"comment\":{\"type\":\"string\"}},\"required\":[\"move\",\"comment\"],\"additionalProperties\":false}}},"
                           "\"system\":%s,\"messages\":[{\"role\":\"user\",\"content\":%s}]}", qsys, quser);
    }
    free(quser);
    free(qsys);
    return ok && k < size;
}

/* one line of text to show: no control characters, cut between two characters */
static void one_line(const char *in, char *out, size_t n)
{
    size_t k = 0;
    for (; *in && k + 1 < n; in++) {
        unsigned char c = (unsigned char)*in;
        if (c < 32 || c == 127)
            c = ' ';
        if (c == ' ' && (k == 0 || out[k - 1] == ' '))
            continue;
        out[k++] = (char)c;
    }
    if (*in) {
        while (k > 0 && ((unsigned char)out[k - 1] & 0xC0) == 0x80)
            k--;
        if (k > 0 && ((unsigned char)out[k - 1] & 0x80))
            k--;
    }
    out[k] = 0;
}

int askclaude_move_read(const char *out, const char *const *moves, int n, char *comment, size_t cn, char *err, size_t en)
{
    comment[0] = 0;
    struct json *j = json_parse(out);
    const char *stop = j ? json_str(j, "stop_reason", "") : "";
    const char *why = !strcmp(stop, "refusal") ? "Claude declined to answer." : !strcmp(stop, "max_tokens") ? "The answer was cut off." : NULL;
    if (why)
        snprintf(err, en, "%s", why);
    json_free(j);
    if (why)
        return -1;
    char text[SRV_AI_ANSWER_MAX];
    if (!srv_ai_answer(out, text, sizeof(text), err, en))
        return -1;
    struct json *a = json_parse(text);
    const char *move = a ? json_str(a, "move", "") : "";
    int found = -1;
    for (int i = 0; i < n && found < 0; i++)
        if (!strcmp(move, moves[i]))
            found = i;
    if (found >= 0)
        one_line(json_str(a, "comment", ""), comment, cn);
    else
        snprintf(err, en, "%s", "The answer held no legal move.");
    json_free(a);
    return found;
}

int askclaude_wrap(const char *text, int width, int (*measure)(const char *), char lines[][ASKCLAUDE_COMMENT + 1], int max)
{
    int n = 0;
    char line[ASKCLAUDE_COMMENT + 1] = "";
    while (*text && n < max) {
        size_t wl = strcspn(text, " ");
        char try[2 * ASKCLAUDE_COMMENT + 2];
        snprintf(try, sizeof(try), "%s%s%.*s", line, line[0] ? " " : "", (int)wl, text);
        if (line[0] && measure(try) > width) {
            memcpy(lines[n++], line, sizeof(line));
            line[0] = 0;
            continue;                                        /* the word again, on the next line (a word wider than a line is left to be cut) */
        }
        snprintf(line, sizeof(line), "%.*s", ASKCLAUDE_COMMENT, try);
        text += wl;
        while (*text == ' ')
            text++;
    }
    if (line[0] && n < max)
        memcpy(lines[n++], line, sizeof(line));
    return n;
}
