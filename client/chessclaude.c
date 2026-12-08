#include "chessclaude.h"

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
#include "srvai.h"                      /* the curl settings and the reading of an answer: the same as the server program's */

#define OUT_MAX (1u << 20)
#define CHESS_EFFORT "medium"
#define CHESS_SECONDS 180

static const char SYSTEM_PROMPT[] =
    "You are playing a game of chess against a person, in a small desktop chess program. Choose the strongest move you can from the list of legal "
    "moves: before you decide, look at checks, captures and threats, above all at what your opponent can do to your own pieces after the move. "
    "With the move, write a comment to your opponent: one short, friendly sentence in English (at most 120 characters) about the position or your "
    "idea. Plain text, no emoji.";

/* ---- the request ---- */

struct text {
    char *s;
    size_t n, cap;
    bool bad;
};

static void add(struct text *t, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (k < 0 || t->bad)
        return;
    if (t->n + (size_t)k + 1 > t->cap) {
        size_t cap = (t->n + (size_t)k + 1) * 2 + 256;
        char *s = realloc(t->s, cap);
        if (!s) {
            t->bad = true;
            return;
        }
        t->s = s;
        t->cap = cap;
    }
    va_start(ap, fmt);
    vsnprintf(t->s + t->n, t->cap - t->n, fmt, ap);
    va_end(ap);
    t->n += (size_t)k;
}

static void add_quoted(struct text *t, const char *s)
{
    size_t cap = strlen(s) * 6 + 8;
    char *q = malloc(cap);
    if (!q) {
        t->bad = true;
        return;
    }
    json_quote(s, q, cap);
    add(t, "%s", q);
    free(q);
}

/* what Claude is shown: who it is, the position twice over, the game so far and what it may play */
static void position_text(struct text *t, const struct ch_game *g, const ch_move *mv, int n)
{
    const struct ch_pos *p = &g->pos;
    char fen[128];
    ch_pos_fen(p, fen, sizeof(fen));
    add(t, "You play %s. It is your move.\nFEN: %s\nBoard (White's pieces are capitals):\n", p->side == CH_WHITE ? "White" : "Black", fen);
    for (int r = 7; r >= 0; r--) {
        add(t, "%d", r + 1);
        for (int f = 0; f < 8; f++) {
            int pc = p->sq[r * 8 + f];
            const char *set = pc && CH_COLOR(pc) == CH_WHITE ? ".PNBRQK" : ".pnbrqk";
            add(t, " %c", set[pc ? CH_TYPE(pc) : 0]);
        }
        add(t, "\n");
    }
    add(t, "  a b c d e f g h\nMoves of the game so far:");
    int black_first = g->start.side == CH_BLACK ? 1 : 0;
    for (int i = 0; i < g->n; i++) {
        int half = i + black_first;
        if (half % 2 == 0)
            add(t, " %d.", g->start.full + half / 2);
        else if (i == 0)
            add(t, " %d...", g->start.full);
        add(t, " %s", g->ply[i].san);
    }
    add(t, "%s\nYour legal moves:", g->n ? "" : " none yet");
    for (int i = 0; i < n; i++) {
        char san[16];
        ch_move_san(p, mv[i], san);
        add(t, " %s", san);
    }
    add(t, "\n");
}

static bool takes_fallbacks(const char *model)           /* the models the service re-asks elsewhere when one declines */
{
    return !strcmp(model, "claude-sonnet-5-5") || !strcmp(model, "claude-opus-5-5");
}

char *chclaude_body(const char *model, const struct ch_game *g)
{
    ch_move mv[CH_MAX_MOVES];
    int n = ch_gen_legal(&g->pos, mv);
    if (n <= 0)
        return NULL;
    struct text user = { 0 }, body = { 0 };
    position_text(&user, g, mv, n);
    add(&body, "{\"model\":");
    add_quoted(&body, model);
    add(&body, ",\"max_tokens\":16000,");
    if (takes_fallbacks(model))
        add(&body, "\"fallbacks\":\"default\",");
    add(&body, "\"output_config\":{\"effort\":\"" CHESS_EFFORT "\",\"format\":{\"type\":\"json_schema\",\"schema\":{\"type\":\"object\",\"properties\":{"
               "\"move\":{\"type\":\"string\",\"enum\":[");
    for (int i = 0; i < n; i++) {
        char san[16];
        ch_move_san(&g->pos, mv[i], san);
        add(&body, i ? "," : "");
        add_quoted(&body, san);
    }
    add(&body, "]},\"comment\":{\"type\":\"string\"}},\"required\":[\"move\",\"comment\"],\"additionalProperties\":false}}},\"system\":");
    add_quoted(&body, SYSTEM_PROMPT);
    add(&body, ",\"messages\":[{\"role\":\"user\",\"content\":");
    add_quoted(&body, user.s ? user.s : "");
    add(&body, "}]}");
    bool bad = user.bad || body.bad;
    free(user.s);
    if (bad) {
        free(body.s);
        return NULL;
    }
    return body.s;
}

/* ---- the answer ---- */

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

bool chclaude_read(const char *out, const struct ch_pos *pos, ch_move *move, char *comment, size_t cn, char *err, size_t en)
{
    *move = 0;
    if (cn)
        comment[0] = 0;
    struct json *j = json_parse(out);
    const char *stop = j ? json_str(j, "stop_reason", "") : "";
    const char *why = !strcmp(stop, "refusal") ? "Claude declined to answer." : !strcmp(stop, "max_tokens") ? "The answer was cut off." : NULL;
    if (why)
        snprintf(err, en, "%s", why);
    json_free(j);
    if (why)
        return false;
    char text[SRV_AI_ANSWER_MAX];
    if (!srv_ai_answer(out, text, sizeof(text), err, en))
        return false;
    struct json *a = json_parse(text);
    const char *san = a ? json_str(a, "move", "") : "";
    ch_move mv[CH_MAX_MOVES];
    int n = ch_gen_legal(pos, mv);
    for (int i = 0; i < n && !*move; i++) {
        char s[16];
        ch_move_san(pos, mv[i], s);
        if (!strcmp(s, san))
            *move = mv[i];
    }
    if (*move && cn)
        one_line(json_str(a, "comment", ""), comment, cn);
    json_free(a);
    if (!*move)
        snprintf(err, en, "%s", "The answer held no legal move.");
    return *move != 0;
}

/* ---- curl ---- */

struct chclaude {
    pid_t pid;                              /* 0 once reaped */
    int fd;                                 /* curl's output (and its complaints), -1 once closed */
    char body[PATH_MAX];
    char *out;
    size_t n, cap;
    struct ch_pos pos;
};

static int body_file(const char *text, char *path, size_t n)
{
    const char *dir = getenv("XDG_RUNTIME_DIR");
    snprintf(path, n, "%s/mellagui-chess-XXXXXX", dir && *dir ? dir : "/tmp");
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

struct chclaude *chclaude_start(const struct ch_game *g, char *err, size_t en)
{
    char key[256];
    if (!aiconf_enabled() || !aiconf_key_read(key, sizeof(key))) {
        snprintf(err, en, "%s", "Switch the assistant on and give a key in Settings > Assistant.");
        return NULL;
    }
    char conf_model[96] = "";
    const char *model = getenv("MELLAGUI_AI_MODEL"), *url = getenv("MELLAGUI_AI_URL"), *curl = getenv("MELLAGUI_CURL");
    if (!(model && *model) && aiconf_get("model", conf_model, sizeof(conf_model)) && *conf_model)
        model = conf_model;
    if (!(model && *model))
        model = SRV_AI_DEFAULT_MODEL;
    struct chclaude *c = calloc(1, sizeof(*c));
    char *body = chclaude_body(model, g), *cfg = NULL;
    int in[2] = { -1, -1 }, out[2] = { -1, -1 };
    snprintf(err, en, "%s", "Cannot ask Claude.");
    if (!c || !body || body_file(body, c->body, sizeof(c->body)) < 0)
        goto fail;
    c->pos = g->pos;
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
    snprintf(more, sizeof(more), "max-time = %d\n%s", CHESS_SECONDS,
             takes_fallbacks(model) ? "header = \"anthropic-beta: server-side-fallback-2026-07-01\"\n" : "");
    if (write(in[1], cfg, strlen(cfg)) < 0 || write(in[1], more, strlen(more)) < 0) {}
    close(in[1]);
    fcntl(out[0], F_SETFL, O_NONBLOCK);
    c->fd = out[0];
    memset(key, 0, sizeof(key));
    memset(cfg, 0, strlen(cfg));
    free(cfg);
    free(body);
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
    free(body);
    if (c && c->body[0])
        unlink(c->body);
    free(c);
    return NULL;
}

int chclaude_poll(struct chclaude *c, ch_move *move, char *comment, size_t cn, char *err, size_t en)
{
    while (c->fd >= 0) {
        if (c->n + 4096 > c->cap) {
            size_t cap = c->cap * 2 + 16384;
            char *s = cap <= OUT_MAX ? realloc(c->out, cap) : NULL;
            if (!s) {
                snprintf(err, en, "%s", "The answer was too long.");
                return -1;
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
            return 0;
        } else {
            close(c->fd);
            c->fd = -1;
        }
    }
    if (c->pid > 0) {
        int status;
        if (waitpid(c->pid, &status, WNOHANG) == 0)
            return 0;                       /* (the output is closed, the process is not quite gone) */
        c->pid = 0;
    }
    if (c->out)
        c->out[c->n] = 0;
    return chclaude_read(c->out ? c->out : "", &c->pos, move, comment, cn, err, en) ? 1 : -1;
}

void chclaude_free(struct chclaude *c)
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
