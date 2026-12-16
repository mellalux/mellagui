/*
 * mailwatch.c - new mail (mailwatch.h).
 */
#include "mailwatch.h"
#include "deskcard.h"
#include "mailoauth.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define BACKLOG 100                     /* after a long while away only the newest are looked at */
#define RETRY_LOST 30000                /* a line that died */
#define RETRY_LOGIN 600000              /* a login that failed: not tried again and again at a provider that locks accounts */
#define CARD_ROWS 12

struct box {
    struct mw_acct a;
    struct imap im;
    bool open, was_ready, pending;      /* pending: a look is on its way */
    bool waiting;                       /* IDLE is out: the server rings */
    bool ring, noidle;                  /* it rang; the server will not IDLE after all */
    char fu_id[200], fu_subj[160];      /* the message whose answer is being looked for */
    int unseen;                         /* for the desktop card: how many are unread and the newest of them */
    int nlist;
    struct { uint32_t uid; char from[80], subject[160]; } list[CARD_ROWS];
    uint32_t validity, next;            /* the first uid not seen yet (0: not known) */
    int64_t at;                         /* when to look / to connect again */
};

static struct box g_box[MW_ACCOUNTS];
static int g_n;
static long g_every = 60000;
static volatile sig_atomic_t g_stop;
static bool g_tell = true, g_card;      /* the notifications are wanted; the desktop card is there */

static void on_term(int s) { (void)s; g_stop = 1; }

static int64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* ---- what has been seen, kept between sessions: "validity next user@host:port" ---- */

static bool state_path(char *out, size_t n)
{
    const char *x = getenv("XDG_STATE_HOME"), *h = getenv("HOME");
    int k = x && x[0] == '/' ? snprintf(out, n, "%s/mellagui/mail-watch", x) : h && h[0] == '/' ? snprintf(out, n, "%s/.local/state/mellagui/mail-watch", h) : -1;
    return k > 0 && (size_t)k < n;
}

static void key_of(const struct mw_acct *a, char *out, size_t n) { snprintf(out, n, "%s@%s:%d", a->user, a->host, a->port); }

static void state_load(struct box *b)
{
    char path[PATH_MAX], key[500], line[600];
    key_of(&b->a, key, sizeof(key));
    FILE *f = state_path(path, sizeof(path)) ? fopen(path, "re") : NULL;
    while (f && fgets(line, sizeof(line), f)) {
        unsigned v, nx;
        int at = 0;
        line[strcspn(line, "\n")] = 0;
        if (sscanf(line, "%u %u %n", &v, &nx, &at) == 2 && at && !strcmp(line + at, key)) {
            b->validity = v;
            b->next = nx;
        }
    }
    if (f)
        fclose(f);
}

static void state_save(void)
{
    char path[PATH_MAX], tmp[PATH_MAX + 16];
    if (!state_path(path, sizeof(path)))
        return;
    for (char *p = path + 1; *p; p++)
        if (*p == '/') {
            *p = 0;
            mkdir(path, 0700);
            *p = '/';
        }
    snprintf(tmp, sizeof(tmp), "%s.%d~", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    FILE *f = fd < 0 ? NULL : fdopen(fd, "w");
    if (!f) {
        if (fd >= 0)
            close(fd);
        return;
    }
    for (int i = 0; i < g_n; i++)
        if (g_box[i].next) {
            char key[500];
            key_of(&g_box[i].a, key, sizeof(key));
            fprintf(f, "%u %u %s\n", g_box[i].validity, g_box[i].next, key);
        }
    if (fclose(f) != 0 || rename(tmp, path) != 0)
        unlink(tmp);
}

/* ---- the card ---- */

/* The program beside this one (MellaGUI's own, so the compositor takes its card), else the one on the PATH. */
static void beside(const char *name, char *out, size_t n)
{
    char self[PATH_MAX];
    ssize_t l = readlink("/proc/self/exe", self, sizeof(self) - 1);
    snprintf(out, n, "%s", name);
    if (l <= 0)
        return;
    self[l] = 0;
    char *sl = strrchr(self, '/');
    if (!sl)
        return;
    *sl = 0;
    snprintf(out, n, "%s/%s", self, name);
    if (access(out, X_OK) != 0)
        snprintf(out, n, "%s", name);
}

static void notify(const char *title, const char *body, int acct, uint32_t uid, uint32_t color)
{
    char action[40];
    snprintf(action, sizeof(action), "mail/%d/%u", acct, uid);
    if (color)                                                  /* (the account's colour mark goes with it: "mail/ACCOUNT/UID/RRGGBB") */
        snprintf(action + strlen(action), sizeof(action) - strlen(action), "/%06x", color & 0xffffff);
    char prog[PATH_MAX + 32];
    const char *other = getenv("MELLAGUI_MAIL_NOTIFY");
    if (other && *other)
        snprintf(prog, sizeof(prog), "%s", other);
    else
        beside("mellagui-notify", prog, sizeof(prog));
    pid_t pid = fork();
    if (pid == 0) {                                             /* (not waited for: a slow compositor must not stall the watching) */
        if (fork() == 0) {
            setenv("MELLAGUI_NOTIFY_FROM", "Mail", 1);
            execlp(prog, prog, "-t", "12000", "-a", action, title, body, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
}

/* Is the card of the mail on the desktop (or does a test say so)? */
static bool card_there(void)
{
    const char *e = getenv("MELLAGUI_MAIL_CARD");
    return (e && !strcmp(e, "1")) || deskcard_pid("mail") != 0;
}

/* What the card reads ($XDG_RUNTIME_DIR/mellagui-mail-card): "c INDEX RRGGBB" (the account's colour mark, when it has one), "a INDEX UNSEEN NAME", then its "m INDEX UID<TAB>FROM<TAB>SUBJECT" lines, newest first. */
static void card_write(void)
{
    const char *dir = getenv("XDG_RUNTIME_DIR");
    char path[PATH_MAX], tmp[PATH_MAX + 8];
    if (!dir || !*dir)
        return;
    snprintf(path, sizeof(path), "%s/mellagui-mail-card", dir);
    snprintf(tmp, sizeof(tmp), "%s~", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    FILE *f = fd < 0 ? NULL : fdopen(fd, "w");
    if (!f) {
        if (fd >= 0)
            close(fd);
        return;
    }
    for (int i = 0; i < g_n; i++) {
        const struct box *b = &g_box[i];
        if (b->a.color)                                         /* (a line of its own: a reader that does not know it passes it by) */
            fprintf(f, "c %d %06x\n", b->a.index, b->a.color & 0xffffff);
        fprintf(f, "a %d %d %s\n", b->a.index, b->unseen, b->a.name);
        for (int k = 0; k < b->nlist; k++)
            fprintf(f, "m %d %u\t%s\t%s\n", b->a.index, b->list[k].uid, b->list[k].from, b->list[k].subject);
    }
    if (fclose(f) != 0 || rename(tmp, path) != 0)
        unlink(tmp);
}

/* One line of text for the file: no tabs, no line breaks, cut between letters. */
static void plain(char *out, size_t n, const char *s)
{
    size_t k = 0;
    for (; s && *s && k + 1 < n; s++)
        out[k++] = (unsigned char)*s < 0x20 ? ' ' : *s;
    if (s && *s) {
        while (k && ((unsigned char)out[k - 1] & 0xc0) == 0x80)
            k--;
        if (k && ((unsigned char)out[k - 1] & 0xc0) == 0xc0)
            k--;
    }
    out[k] = 0;
}

/* ---- one account ---- */

static void look(struct box *b);
static void settle(struct box *b);
static void notify(const char *title, const char *body, int acct, uint32_t uid, uint32_t color);

static void on_rung(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)text;
    (void)r;
    struct box *b = ud;
    b->waiting = false;
    b->noidle = !ok;
    if (ok && b->next) {
        b->ring = false;
        look(b);
        b->at = now_ms() + g_every;
    }
}

/* A server that can IDLE is asked to: it tells of new mail the moment it comes. It is ended now and then, which also finds a dead line. */
static void rest(struct box *b)
{
    if (b->noidle || !imap_has(&b->im, "IDLE") || !imap_idle(&b->im, on_rung, b))
        return;
    b->waiting = true;
    b->at = now_ms() + g_every * 5;
}

/* "* 7 EXISTS" while nothing else is asked. */
static void on_unsol(struct imap *im, const struct imap_node *line, void *ud)
{
    (void)im;
    for (const struct imap_node *k = line->kid; k; k = k->next)
        if (imap_is(k, "EXISTS") || (g_card && (imap_is(k, "EXPUNGE") || imap_is(k, "FETCH"))))     /* (read elsewhere: the card follows) */
            ((struct box *)ud)->ring = true;
}

static void on_unread_rows(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)text;
    struct box *b = ud;
    b->pending = false;
    b->nlist = 0;
    for (int i = ok ? r->n - 1 : -1; i >= 0 && b->nlist < CARD_ROWS; i--) {      /* (the answer is oldest first) */
        struct imap_msg m;
        memset(&m, 0, sizeof(m));
        if (!imap_msg_from(r->line[i], &m))
            continue;
        b->list[b->nlist].uid = m.uid;
        plain(b->list[b->nlist].from, sizeof(b->list[0].from), m.from && *m.from ? m.from : m.from_addr);
        plain(b->list[b->nlist].subject, sizeof(b->list[0].subject), m.subject && *m.subject ? m.subject : "(no subject)");
        b->nlist++;
        imap_msg_free(&m);
    }
    card_write();
    rest(b);
}

static void on_unread(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)text;
    struct box *b = ud;
    uint32_t last[CARD_ROWS];
    int n = 0;
    for (int i = 0; ok && i < r->n; i++)
        for (const struct imap_node *k = r->line[i]->kid; k; k = k->next) {
            uint32_t u = imap_u32(k);
            if (u)
                last[n++ % CARD_ROWS] = u;                      /* (ascending: the last ones are the newest) */
        }
    b->unseen = n;
    b->nlist = 0;
    if (!n) {
        b->pending = false;
        card_write();
        rest(b);
        return;
    }
    char set[CARD_ROWS * 11 + 1];
    size_t at = 0;
    for (int i = 0; i < n && i < CARD_ROWS; i++)
        at += (size_t)snprintf(set + at, sizeof(set) - at, "%s%u", i ? "," : "", last[i]);
    imap_cmd(&b->im, on_unread_rows, b, "UID FETCH %s (UID FLAGS INTERNALDATE RFC822.SIZE BODY.PEEK[HEADER.FIELDS (FROM SUBJECT DATE)])", set);
}

/* ---- "remind me if there is no answer": the file mail-followups (mellagui-mail writes a line when such a message is sent) ----
 * "due-time<TAB>account<TAB>Message-ID<TAB>subject" per line. When one is due the INBOX is asked for a letter that answers it (In-Reply-To or References);
 * if there is none, a notice tells of it. The line goes either way. */
#define FU_MAX 64
struct fu {
    long due;
    char key[300], id[200], subj[160];
};

static bool fu_path(char *out, size_t n)
{
    const char *x = getenv("XDG_DATA_HOME"), *h = getenv("HOME");
    int k = x && x[0] == '/' ? snprintf(out, n, "%s/mellagui/mail-followups", x) : h && h[0] == '/' ? snprintf(out, n, "%s/.local/share/mellagui/mail-followups", h) : -1;
    return k > 0 && (size_t)k < n;
}

static int fu_read(struct fu *v)
{
    char path[PATH_MAX], line[800];
    FILE *f = fu_path(path, sizeof(path)) ? fopen(path, "re") : NULL;
    int n = 0;
    while (f && n < FU_MAX && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\n")] = 0;
        char *t1 = strchr(line, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : NULL, *t3 = t2 ? strchr(t2 + 1, '\t') : NULL;
        if (!t3)
            continue;
        *t1 = *t2 = *t3 = 0;
        v[n].due = atol(line);
        snprintf(v[n].key, sizeof(v[n].key), "%s", t1 + 1);
        snprintf(v[n].id, sizeof(v[n].id), "%s", t2 + 1);
        snprintf(v[n].subj, sizeof(v[n].subj), "%s", t3 + 1);
        n++;
    }
    if (f)
        fclose(f);
    return n;
}

static void fu_drop(const char *key, const char *id)
{
    struct fu v[FU_MAX];
    int n = fu_read(v);
    char path[PATH_MAX], tmp[PATH_MAX + 16];
    if (!fu_path(path, sizeof(path)))
        return;
    snprintf(tmp, sizeof(tmp), "%s.%d~", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    FILE *f = fd < 0 ? NULL : fdopen(fd, "w");
    if (!f) {
        if (fd >= 0)
            close(fd);
        return;
    }
    for (int i = 0; i < n; i++)
        if (strcmp(v[i].key, key) || strcmp(v[i].id, id))
            fprintf(f, "%ld\t%s\t%s\t%s\n", v[i].due, v[i].key, v[i].id, v[i].subj);
    if (fclose(f) != 0 || rename(tmp, path) != 0)
        unlink(tmp);
}

static void on_followup(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)text;
    struct box *b = ud;
    b->pending = false;
    int n = 0;
    for (int i = 0; ok && i < r->n; i++)
        for (const struct imap_node *k = r->line[i]->kid; k; k = k->next)
            n += imap_u32(k) != 0;
    char key[500];
    key_of(&b->a, key, sizeof(key));
    if (ok && !n && g_tell) {
        char title[260];
        snprintf(title, sizeof(title), "%sNo answer yet", g_n > 1 ? b->a.name : "");
        if (g_n > 1)
            snprintf(title, sizeof(title), "%.80s: No answer yet", b->a.name);
        notify(title, b->fu_subj[0] ? b->fu_subj : "(no subject)", b->a.index, 0, b->a.color);
    }
    if (ok)
        fu_drop(key, b->fu_id);
    settle(b);
}

/* A message that was to be answered by now is looked for; true = the question is out (settle goes on when it is answered). */
static bool fu_start(struct box *b)
{
    struct fu v[FU_MAX];
    int n = fu_read(v);
    char key[500];
    key_of(&b->a, key, sizeof(key));
    for (int i = 0; i < n; i++) {
        if (v[i].due > (long)time(NULL) || strcmp(v[i].key, key))
            continue;
        if (strpbrk(v[i].id, "\"\\\r\n") || !v[i].id[0]) {         /* (an id that cannot be put in a search is dropped) */
            fu_drop(key, v[i].id);
            continue;
        }
        snprintf(b->fu_id, sizeof(b->fu_id), "%s", v[i].id);
        snprintf(b->fu_subj, sizeof(b->fu_subj), "%s", v[i].subj);
        b->pending = true;
        imap_cmd(&b->im, on_followup, b, "UID SEARCH OR HEADER IN-REPLY-TO \"%s\" HEADER REFERENCES \"%s\"", v[i].id, v[i].id);
        return true;
    }
    return false;
}

/* What a look ends with: the card's list when there is a card, then waiting. */
static void settle(struct box *b)
{
    if (fu_start(b))
        return;
    if (!g_card) {
        rest(b);
        return;
    }
    b->pending = true;
    imap_cmd(&b->im, on_unread, b, "UID SEARCH UNSEEN");
}

static void on_looked(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)text;
    struct box *b = ud;
    b->pending = false;
    if (!b->next)
        return;
    settle(b);
    if (!ok)                                                    /* (some servers refuse a range in an empty box: nothing is new there) */
        return;
    int n = 0;
    uint32_t top = b->next, newest = 0;
    char who[120] = "", what[200] = "", list[240] = "";
    for (int i = 0; i < r->n; i++) {
        struct imap_msg m;
        memset(&m, 0, sizeof(m));
        if (!imap_msg_from(r->line[i], &m))
            continue;
        if (m.uid >= b->next) {                                 /* ("n:*" answers with the last one even when it is older) */
            if (m.uid >= top)
                top = m.uid + 1;
            if (!(m.flags & (IMAP_SEEN | IMAP_DELETED))) {
                n++;
                if (m.uid > newest)
                    newest = m.uid;
                snprintf(who, sizeof(who), "%.119s", m.from && *m.from ? m.from : m.from_addr ? m.from_addr : "?");
                snprintf(what, sizeof(what), "%.199s", m.subject && *m.subject ? m.subject : "(no subject)");
                size_t l = strlen(list);
                if (l + 8 < sizeof(list))
                    snprintf(list + l, sizeof(list) - l, "%s%.40s: %.60s", l ? "; " : "", who, what);
            }
        }
        imap_msg_free(&m);
    }
    if (top == b->next)
        return;
    b->next = top;
    state_save();                                               /* (first: a crash must not tell it again) */
    if (!n || !g_tell)
        return;
    char title[220];
    const char *at = g_n > 1 ? b->a.name : "";
    if (n == 1)
        snprintf(title, sizeof(title), "%s%s%.100s", at, *at ? ": " : "New mail from ", who);
    else
        snprintf(title, sizeof(title), "%s%s%d new messages", at, *at ? ": " : "", n);
    notify(title, n == 1 ? what : list, b->a.index, newest, b->a.color);
}

static void look(struct box *b)
{
    b->pending = true;
    imap_cmd(&b->im, NULL, NULL, "NOOP");
    imap_cmd(&b->im, on_looked, b, "UID FETCH %u:* (UID FLAGS INTERNALDATE RFC822.SIZE BODY.PEEK[HEADER.FIELDS (FROM TO SUBJECT DATE MESSAGE-ID)])", b->next);
}

static void on_last(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)text;
    struct box *b = ud;
    b->pending = false;
    b->next = 1;
    for (int i = 0; ok && i < r->n; i++) {                      /* "* n FETCH (UID u)" */
        const struct imap_node *k = r->line[i]->kid;
        while (k && k->t != IN_LIST)
            k = k->next;
        uint32_t u = k ? imap_u32(imap_key(k, "UID")) : 0;
        if (u >= b->next)
            b->next = u + 1;
    }
    state_save();
    settle(b);
}

static void on_examined(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)text;
    struct box *b = ud;
    if (!ok) {
        b->pending = false;
        return;
    }
    b->was_ready = true;
    long v = imap_reply_code(r, "UIDVALIDITY"), next = imap_reply_code(r, "UIDNEXT");
    if (v < 0)
        v = 0;
    if (b->next && b->validity == (uint32_t)v) {                /* what came while nobody looked is new too */
        if (next > 0 && (uint32_t)next > b->next + BACKLOG)
            b->next = (uint32_t)next - BACKLOG;
        look(b);
        return;
    }
    b->validity = (uint32_t)v;                                  /* the first time: what is there already is not news */
    if (next > 0) {
        b->next = (uint32_t)next;
        b->pending = false;
        state_save();
        settle(b);
    } else {
        imap_cmd(&b->im, on_last, b, "UID FETCH * (UID)");
    }
}

/* ---- the password ---- */

/* The remembered file, only if it is the user's own and nobody else's to read; else the first line of pass-cmd. */
/* The kept refresh token (a file that is the user's own and nobody else's to read) makes a new access token, the password of that login; a refresh token that came
 * back in the answer is kept in its place. */
static bool oauth_password(const struct mw_acct *a, char *out, size_t n)
{
    out[0] = 0;
    char rt[OAUTH_TOK] = "", acc[OAUTH_TOK] = "", nrt[OAUTH_TOK] = "";
    int fd = open(a->oauth_path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return false;
    struct stat st;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == getuid() && !(st.st_mode & 077)) {
        ssize_t r = read(fd, rt, sizeof(rt) - 1);
        rt[r > 0 ? r : 0] = 0;
    }
    close(fd);
    rt[strcspn(rt, "\r\n")] = 0;
    bool refused = false, ok = rt[0] && oauth_sync_token(a->google, a->client, a->tenant, a->secret, rt, acc, sizeof(acc), nrt, sizeof(nrt), &refused);
    if (ok) {
        snprintf(out, n, OAUTH_PFX "%s", acc);
        if (nrt[0] && strcmp(nrt, rt)) {
            char tmp[PATH_MAX + 8];
            snprintf(tmp, sizeof(tmp), "%.*s.new", PATH_MAX - 8, a->oauth_path);
            unlink(tmp);
            int w = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
            if (w >= 0) {
                bool good = write(w, nrt, strlen(nrt)) == (ssize_t)strlen(nrt) && write(w, "\n", 1) == 1;
                good = close(w) == 0 && good && rename(tmp, a->oauth_path) == 0;
                if (!good)
                    unlink(tmp);
            }
        }
    }
    explicit_bzero(rt, sizeof(rt));
    explicit_bzero(acc, sizeof(acc));
    explicit_bzero(nrt, sizeof(nrt));
    return ok;
}

static bool password(const struct mw_acct *a, char *out, size_t n)
{
    out[0] = 0;
    if (a->oauth)
        return oauth_password(a, out, n);
    int fd = open(a->pass_path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd >= 0) {
        struct stat st;
        if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == getuid() && !(st.st_mode & 077)) {
            ssize_t r = read(fd, out, n - 1);
            out[r > 0 ? r : 0] = 0;
        }
        close(fd);
    } else if (a->pass_cmd[0]) {
        int p[2];
        if (pipe(p) < 0)
            return false;
        pid_t pid = fork();
        if (pid == 0) {
            dup2(p[1], 1);
            close(p[0]);
            close(p[1]);
            alarm(60);                                          /* (a command that waits for an answer nobody gives) */
            execl("/bin/sh", "sh", "-c", a->pass_cmd, (char *)NULL);
            _exit(127);
        }
        close(p[1]);
        size_t got = 0;
        for (ssize_t r; pid > 0 && got < n - 1 && (r = read(p[0], out + got, n - 1 - got)) > 0;)
            got += (size_t)r;
        out[got] = 0;
        close(p[0]);
        if (pid > 0)
            waitpid(pid, NULL, 0);
    }
    out[strcspn(out, "\r\n")] = 0;
    return out[0] != 0;
}

static void drop(struct box *b)
{
    if (b->open)
        imap_close(&b->im);
    b->open = b->was_ready = b->pending = b->waiting = b->ring = b->noidle = false;
}

static void connect_box(struct box *b)
{
    char pw[OAUTH_TOK + 64];
    b->at = now_ms() + RETRY_LOGIN;
    if (!password(&b->a, pw, sizeof(pw)))
        return;
    b->open = imap_open(&b->im, b->a.host, b->a.port, b->a.sec, b->a.user, pw);
    explicit_bzero(pw, sizeof(pw));
    if (!b->open)
        return;
    b->pending = true;
    b->at = now_ms() + g_every;
    b->im.unsol = on_unsol;
    b->im.unsol_ud = b;
    imap_cmd(&b->im, on_examined, b, "EXAMINE INBOX");
}

/* ---- the whole ---- */

static bool session_alive(void)
{
    const char *dir = getenv("XDG_RUNTIME_DIR"), *name = getenv("WAYLAND_DISPLAY");
    char path[PATH_MAX];
    if (!name || !*name)
        return false;
    if (name[0] == '/')
        snprintf(path, sizeof(path), "%s", name);
    else
        snprintf(path, sizeof(path), "%s/%s", dir ? dir : "", name);
    return access(path, F_OK) == 0;
}

/* The one lock of the session: -1 = another watcher holds it. */
static int lock_session(void)
{
    const char *dir = getenv("XDG_RUNTIME_DIR");
    char path[PATH_MAX];
    if (!dir || !*dir)
        return -1;
    snprintf(path, sizeof(path), "%s/mellagui-mail-watch.lock", dir);
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0 || flock(fd, LOCK_EX | LOCK_NB) != 0) {
        if (fd >= 0)
            close(fd);
        return -1;
    }
    char pid[32];
    int l = snprintf(pid, sizeof(pid), "%ld\n", (long)getpid());
    if (ftruncate(fd, 0) != 0 || write(fd, pid, (size_t)l) != l) {}
    return fd;
}

/* The accounts anew; false = there is nothing to watch. The connections are kept when no account and no password has changed: the window saves mail.conf for
 * the width of a column too, and that is no reason to log in again. */
static bool reload(mw_load_fn load)
{
    static struct mw_acct v[MW_ACCOUNTS], had[MW_ACCOUNTS];
    static uint64_t had_pass;
    static int had_n = -1;
    bool on = false;
    memset(v, 0, sizeof(v));
    int n = load(v, MW_ACCOUNTS, &on);
    uint64_t pass = 1;
    struct stat st;
    for (int i = 0; i < n; i++)
        if (stat(v[i].pass_path, &st) == 0)
            pass = pass * 31 + (uint64_t)st.st_mtim.tv_sec * 1000000000u + (uint64_t)st.st_mtim.tv_nsec;
    g_tell = on;
    on |= g_card;                                               /* (the card wants the looking, told or not) */
    if (on && n == had_n && pass == had_pass && !memcmp(v, had, sizeof(v)))
        return g_n > 0;
    memcpy(had, v, sizeof(had));
    had_n = n;
    had_pass = pass;
    for (int i = 0; i < g_n; i++)
        drop(&g_box[i]);
    g_n = 0;
    if (!on)
        return false;
    for (int i = 0; i < n; i++) {
        if (!v[i].host[0] || !v[i].user[0] || (v[i].oauth ? access(v[i].oauth_path, F_OK) != 0 : access(v[i].pass_path, F_OK) != 0 && !v[i].pass_cmd[0]))
            continue;
        struct box *b = &g_box[g_n++];
        memset(b, 0, sizeof(*b));
        b->a = v[i];
        state_load(b);
    }
    return g_n > 0;
}

int mw_run(mw_load_fn load, const char *conf_path)
{
    int lock = lock_session();
    if (lock < 0)
        return 0;
    signal(SIGTERM, on_term);
    signal(SIGINT, on_term);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_DFL);
    const char *ms = getenv("MELLAGUI_MAIL_WATCH_MS");
    if (ms && atol(ms) >= 100)
        g_every = atol(ms);
    g_card = card_there();
    bool any = reload(load);
    struct stat cs;
    int64_t changed = stat(conf_path, &cs) == 0 ? (int64_t)cs.st_mtim.tv_sec * 1000000000 + cs.st_mtim.tv_nsec : 0;
    while (any && !g_stop && session_alive()) {
        int64_t now_changed = stat(conf_path, &cs) == 0 ? (int64_t)cs.st_mtim.tv_sec * 1000000000 + cs.st_mtim.tv_nsec : 0;
        if (now_changed != changed) {                           /* (a password file is made right before or after its account is saved) */
            changed = now_changed;
            any = reload(load);
            continue;
        }
        bool card = card_there();
        if (card != g_card) {                                   /* put on the desktop: everybody looks now; taken off: is there still a reason to run? */
            g_card = card;
            if (!card && !g_tell)
                any = reload(load);
            for (int i = 0; card && i < g_n; i++) {
                g_box[i].ring = true;
                if (!g_box[i].waiting)
                    g_box[i].at = 0;
            }
            continue;
        }
        struct pollfd p[MW_ACCOUNTS];
        int np = 0, wait = 1000;
        for (int i = 0; i < g_n; i++) {
            struct box *b = &g_box[i];
            if (b->open && b->im.state == IMAP_DEAD) {
                bool was = b->was_ready;
                drop(b);
                b->at = now_ms() + (was ? RETRY_LOST : RETRY_LOGIN);
            }
            if (b->waiting) {                                   /* IDLE: ended when it rings, or for the look round */
                if (b->im.idling && (b->ring || now_ms() >= b->at))
                    imap_idle_done(&b->im);
            } else if (now_ms() >= b->at) {
                if (!b->open)
                    connect_box(b);
                else if (!b->pending && b->was_ready && b->next) {
                    look(b);
                    b->at = now_ms() + g_every;
                }
            }
            if (b->open) {
                imap_pump(&b->im);
                if (imap_busy(&b->im) && !b->im.idling)
                    wait = 100;
                if (b->im.idling && b->ring)
                    wait = 0;
                int fd = imap_fd(&b->im);
                if (fd >= 0)
                    p[np++] = (struct pollfd){ fd, POLLIN, 0 };
            }
        }
        if (g_every < wait)
            wait = (int)g_every;
        poll(p, (nfds_t)np, wait);
    }
    for (int i = 0; i < g_n; i++)
        drop(&g_box[i]);
    close(lock);
    return 0;
}

void mw_spawn(void)
{
    char self[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
    if (n <= 0)
        return;
    self[n] = 0;
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        if (fork() != 0)                                        /* (the grandchild is nobody's child: no zombie for the window) */
            _exit(0);
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) {
            dup2(nul, 0);
            dup2(nul, 1);
        }
        for (int fd = 3; fd < 256; fd++)                        /* (the window's socket and pipes are not its) */
            close(fd);
        execl(self, self, "--watch", (char *)NULL);
        _exit(127);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
}
