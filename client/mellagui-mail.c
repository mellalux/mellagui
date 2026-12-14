/*
 * mellagui-mail - a mail client for IMAP: the folders of an account, the messages of a folder, a message to read, its attachments to save, and the
 * everyday things done to a message (read / unread, a star, a move to the trash, delete). The talking is client/imap.c, the reading of a message
 * client/mailmsg.c; this file is the window. (Writing and sending mail is not here yet.)
 *
 *   mellagui-mail [--size WxH]
 *   mellagui-mail --selftest            the checks of mailmsg.c and imap.c
 *
 * The account is in $XDG_CONFIG_HOME/mellagui/mail.conf (KEY=VALUE: host, port, security = ssl | starttls | plain, user, pass-cmd). The password is never
 * written there: it is asked at every start, or - with `pass-cmd=` - got from a command whose first output line it is (`pass show mail/me`, `secret-tool
 * lookup ...`), the way mutt and isync do it. Keys: Up / Down the message, Ctrl+Up / Down the folder, PageUp / PageDown / Space the text, Delete, U read /
 * unread, S star, F5 look for new mail, F1 help, Ctrl+Q.
 * $MELLAGUI_MAIL_DUMP=FILE writes the state after every paint (tests).
 */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "font.h"
#include "imap.h"
#include "mailauto.h"
#include "smtp.h"
#include "wlarea.h"
#include "htmlview.h"
#include "mailhtml.h"
#include "wlpicker.h"
#include "keymap.h"
#include "mailmsg.h"
#include "metrics.h"
#include "protocol.h"
#include "theme.h"
#include "uikit.h"
#include "util.h"
#include "wlc.h"
#include "wlcard.h"
#include "wlclip.h"
#include "wlhelp.h"
#include "wlrail.h"
#include "wlsbar.h"
#include "wltext.h"
#include "wlwin.h"

#define STAT_H 28
#define PAD 8
#define ROW_H 54
#define FROW_H 30
#define HEAD_H 38
#define PAGE_MSGS 100
#define NOOP_MS 30000
#define MAX_ATT 12                      /* the files of one message that is written */
#define ATT_BYTES (20u << 20)           /* ... and their bytes together (most providers take 25 MB of base64) */
#define MAX_RCPT 50
#define SIG_MAX 1000
#define MAX_SHOW (32u << 20)            /* a message bigger than this is not fetched to be shown */

enum { B_REFRESH, B_NEW, B_REPLY, B_FORWARD, B_DELETE, B_READ, B_STAR, B_ACCOUNT, B_HELP, B_COUNT };
enum prompt { P_NONE, P_ACCOUNT, P_HELP, P_CONFIRM, P_COMPOSE, P_ADD };
enum phase { PH_NEW, PH_PASSCMD, PH_CONNECTING, PH_ONLINE, PH_FAILED };

struct box { int x, y, w, h; };

#define MAXACC 8

struct conf {
    char acct[80], id[40];              /* the name in the list of accounts; the part of the password file's name (empty: the first account's "mail-password") */
    char host[220], user[200], pass_cmd[300];
    int port;
    enum imap_security sec;
    char smtp_host[220];                /* "smtp=host[:port]"; empty = made from the IMAP server's name */
    char smtp_user[200];                /* "smtp-user="; empty = the IMAP user name (the password is the same one) */
    int smtp_port;
    int smtp_sec;                       /* -1 = not said: SSL/TLS (STARTTLS for an IMAP server that has no SSL, none for "plain") */
    char name[120], address[200];       /* "name=" (the From: name) and "address=" (empty: the user name, when it is an address) */
    int save_sent;                      /* -1 = not said: yes, except where the server keeps sent mail itself (gmail) */
    char sig[SIG_MAX + 1];              /* "signature=" (\n and \\ escaped): goes under a new message, a reply and a forward */
};

struct wline { int off, len; };

struct catt { char name[200], type[64]; uint8_t *data; size_t len; };

struct app {
    struct wlwin win;
    struct wlclip clip;
    struct imap im;
    struct conf cf;                     /* the account in use (a copy of accts[cur]; conf_save() copies it back) */
    struct conf accts[MAXACC];
    char accts_pass[MAXACC][256];       /* the passwords of this session (memory only, wiped at the end): going back to an account does not ask again */
    int nacct, acur;                    /* how many accounts; the one in use */
    int fw, lw;                         /* the widths of the folders and the messages (0 = by the window's size): dragged by the gaps between the three parts */
    char last[80];                      /* the account used last (opened at the start) */
    bool amenu, f_new, f_rm_ask;        /* the list of accounts is open; the card makes a new account; "Remove" was asked once */
    int amenu_hover;
    char f_name[80];
    char conf_path[PATH_MAX];
    enum phase phase;
    enum prompt prompt;
    char fail[300];
    unsigned gen;                       /* grows with every choice of a folder: an answer of an earlier one is thrown away */
    int64_t last_noop, last_counts;
    bool did_ready;
    /* the password command */
    pid_t pc_pid;
    int pc_fd;
    char pc_buf[400];
    size_t pc_len;
    /* the folders and the messages */
    struct imap_folder *fo;
    int nfo, fsel, ftop;
    struct imap_msg *ms;
    int nms, msel, mtop;
    long exists;                        /* the number of messages the server says the folder has */
    long lo_seq;                        /* the lowest message number (of the folder) that is in `ms` */
    bool loading;                       /* a fetch of headers is under way */
    /* the message being read */
    struct mm_msg cur;
    bool have_cur, loading_body;
    uint32_t cur_uid;
    char cur_note[160];                 /* "Loading...", "Too big", an error */
    struct wline *wl;
    int nwl, wl_w, wl_cap;
    int btop;                           /* the text's scroll, pixels */
    struct box attbox[24];
    int attpart[24];                    /* the part each chip is */
    int natt;
    struct mailhtml mh;                 /* the letter's page, when it has HTML */
    bool as_text;                       /* "Text" was chosen for this letter */
    struct box hbody, hbtn, pbtn;       /* where the page is; "Text" / "HTML", "Load pictures" */
    char link_hover[600];
    /* the pointer and the bars */
    double px, py;
    bool has_pointer;
    int hover, rail_hover;
    struct wlrail_anim ran;
    int fsb_grab, lsb_grab, bsb_grab;
    /* the cards */
    char f_host[220], f_user[200], f_pass[256];
    int f_sec, f_focus, f_hover, f_down;
    int f_tab;                          /* the card's page: 0 incoming, 1 outgoing */
    char f_shost[220], f_suser[200], f_fname[120], f_addr[200], f_err[160];
    struct mailauto au;                 /* the servers being looked for (the card's server field was empty) */
    bool f_gmail;                       /* the simple card's choice: Gmail, or any other */
    int f_ssec, f_sent;                 /* outgoing security, "keep a copy in Sent": -1 = not chosen (the usual one is shown) */
    bool f_remember;                    /* the card's "Remember the password" */
    char pend_pass[256];                /* a password to keep once the login has worked */
    bool pend_save, pass_file;          /* ... and whether the password file exists */
    struct wlhelp help;
    int help_hover, help_down;
    int ask_hover, ask_down;
    char msg[240];
    int64_t msg_ms;
    /* writing */
    char c_to[2000], c_cc[2000], c_subj[300], c_irt[300], c_refs[1000], c_err[400], c_title[40];
    struct catt c_att[MAX_ATT];
    int c_natt;
    uint32_t c_draft;                   /* the draft being edited (its UID in Drafts): it goes away when this is sent or saved again */
    bool saving;                        /* the draft is on its way to the server */
    bool c_pick;                        /* the card shows the folder list to choose files */
    struct wlpicker pk;
    char pick_path[PATH_MAX];
    struct box editbox;                 /* "Edit draft" in the reading part */
    struct wlarea f_sig;                /* the account card's third page */
    struct wlarea c_body;
    int c_focus, c_hover, c_down, c_grab;
    int split_grab, split_hover, split_x0, split_w0;     /* the gap being dragged (0 folders | list, 1 list | reading), -1 none */
    bool c_dirty, c_esc, sending;
    struct smtp sm;
    char *out_msg;
    size_t out_len;
};

static const char *g_dump;

static int64_t now_ms(void) { return wlrail_now(); }

static void say(struct app *a, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(a->msg, sizeof(a->msg), fmt, ap);
    va_end(ap);
    a->msg_ms = now_ms();
    a->win.redraw = true;
}

static bool in_box(struct box b, double x, double y) { return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h; }

/* ================================================================ the account ================================================================ */

static void conf_path(struct app *a)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    if (x && *x)
        snprintf(a->conf_path, sizeof(a->conf_path), "%s/mellagui/mail.conf", x);
    else
        snprintf(a->conf_path, sizeof(a->conf_path), "%s/.config/mellagui/mail.conf", h ? h : "");
}

static void conf_defaults(struct conf *c)
{
    memset(c, 0, sizeof(*c));
    c->sec = IMAP_SSL;
    c->smtp_sec = c->save_sent = -1;
}

/* The file: global keys (folders-width, list-width, last) and one section "[name]" for every account; keys before the first section belong to an account of the
 * older, one-account file (no id: its password file is plain "mail-password"). */
static void conf_read(struct app *a)
{
    a->nacct = 0;
    a->acur = 0;
    conf_defaults(&a->cf);
    FILE *f = fopen(a->conf_path, "r");
    if (!f)
        return;
    char l[2600];
    struct conf *c = NULL;
    while (fgets(l, sizeof(l), f)) {
        l[strcspn(l, "\r\n")] = 0;
        if (l[0] == '[' && l[strlen(l) - 1] == ']') {
            c = NULL;
            if (a->nacct < MAXACC) {
                c = &a->accts[a->nacct++];
                conf_defaults(c);
                l[strlen(l) - 1] = 0;
                snprintf(c->acct, sizeof(c->acct), "%.79s", l + 1);
            }
            continue;
        }
        char *eq = strchr(l, '=');
        if (!eq || l[0] == '#')
            continue;
        *eq++ = 0;
        if (!strcmp(l, "folders-width")) {
            a->fw = atoi(eq);
            continue;
        }
        if (!strcmp(l, "list-width")) {
            a->lw = atoi(eq);
            continue;
        }
        if (!strcmp(l, "last")) {
            snprintf(a->last, sizeof(a->last), "%s", eq);
            continue;
        }
        if (!c && a->nacct == 0) {                              /* the older file */
            c = &a->accts[a->nacct++];
            conf_defaults(c);
        }
        if (!c)
            continue;
        if (!strcmp(l, "host"))
            snprintf(c->host, sizeof(c->host), "%s", eq);
        else if (!strcmp(l, "id"))
            snprintf(c->id, sizeof(c->id), "%s", eq);
        else if (!strcmp(l, "user"))
            snprintf(c->user, sizeof(c->user), "%s", eq);
        else if (!strcmp(l, "pass-cmd"))
            snprintf(c->pass_cmd, sizeof(c->pass_cmd), "%s", eq);
        else if (!strcmp(l, "port"))
            c->port = atoi(eq);
        else if (!strcmp(l, "smtp"))
            snprintf(c->smtp_host, sizeof(c->smtp_host), "%s", eq);
        else if (!strcmp(l, "smtp-user"))
            snprintf(c->smtp_user, sizeof(c->smtp_user), "%.199s", eq);
        else if (!strcmp(l, "smtp-port"))
            c->smtp_port = atoi(eq);
        else if (!strcmp(l, "smtp-security"))
            c->smtp_sec = !strcmp(eq, "starttls") ? IMAP_STARTTLS : !strcmp(eq, "plain") ? IMAP_PLAIN : IMAP_SSL;
        else if (!strcmp(l, "name"))
            snprintf(c->name, sizeof(c->name), "%s", eq);
        else if (!strcmp(l, "address"))
            snprintf(c->address, sizeof(c->address), "%s", eq);
        else if (!strcmp(l, "signature")) {
            size_t o = 0;
            for (const char *p = eq; *p && o < SIG_MAX; p++) {
                if (*p == '\\' && p[1])
                    c->sig[o++] = *++p == 'n' ? '\n' : *p;
                else
                    c->sig[o++] = *p;
            }
            c->sig[o] = 0;
        }
        else if (!strcmp(l, "save-sent"))
            c->save_sent = atoi(eq) ? 1 : 0;
        else if (!strcmp(l, "security"))
            c->sec = !strcmp(eq, "starttls") ? IMAP_STARTTLS : !strcmp(eq, "plain") ? IMAP_PLAIN : IMAP_SSL;
    }
    fclose(f);
    for (int i = 0; i < a->nacct; i++) {                        /* every account has a name that is its own */
        struct conf *k = &a->accts[i];
        if (!k->acct[0])
            snprintf(k->acct, sizeof(k->acct), "%s", k->user[0] ? k->user : k->host[0] ? k->host : "Mail");
        for (int j = 0; j < i; j++)
            if (!strcmp(a->accts[j].acct, k->acct)) {
                size_t n = strlen(k->acct);
                snprintf(k->acct + (n > 70 ? 70 : n), sizeof(k->acct) - (n > 70 ? 70 : n), " %d", i + 1);
                break;
            }
        if (a->last[0] && !strcmp(a->last, k->acct))
            a->acur = i;
    }
    if (a->nacct)
        a->cf = a->accts[a->acur];
}
static bool conf_save(struct app *a)
{
    if (a->nacct && a->acur < a->nacct)
        a->accts[a->acur] = a->cf;
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", a->conf_path);
    char *sl = strrchr(dir, '/');
    if (sl) {
        *sl = 0;
        mkdir(dir, 0700);
    }
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%.*s.new", PATH_MAX - 8, a->conf_path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    FILE *f = fd >= 0 ? fdopen(fd, "w") : NULL;
    if (!f) {
        if (fd >= 0)
            close(fd);
        return false;
    }
    static const char *const SEC[] = { "ssl", "starttls", "plain" };
    if (a->fw)
        fprintf(f, "folders-width=%d\n", a->fw);
    if (a->lw)
        fprintf(f, "list-width=%d\n", a->lw);
    if (a->nacct)
        fprintf(f, "last=%s\n", a->accts[a->acur].acct);
    for (int i = 0; i < a->nacct; i++) {
        const struct conf *c = &a->accts[i];
        fprintf(f, "\n[%s]\n", c->acct);
        if (c->id[0])
            fprintf(f, "id=%s\n", c->id);
        fprintf(f, "host=%s\nport=%d\nsecurity=%s\nuser=%s\n", c->host, c->port, SEC[c->sec], c->user);
        if (c->pass_cmd[0])
            fprintf(f, "pass-cmd=%s\n", c->pass_cmd);
        if (c->smtp_host[0])
            fprintf(f, "smtp=%s\n", c->smtp_host);
        if (c->smtp_user[0])
            fprintf(f, "smtp-user=%s\n", c->smtp_user);
        if (c->smtp_port)
            fprintf(f, "smtp-port=%d\n", c->smtp_port);
        if (c->smtp_sec >= 0)
            fprintf(f, "smtp-security=%s\n", SEC[c->smtp_sec]);
        if (c->name[0])
            fprintf(f, "name=%s\n", c->name);
        if (c->address[0])
            fprintf(f, "address=%s\n", c->address);
        if (c->save_sent >= 0)
            fprintf(f, "save-sent=%d\n", c->save_sent);
        if (c->sig[0]) {
            fputs("signature=", f);
            for (const char *p = c->sig; *p; p++) {
                if (*p == '\n')
                    fputs("\\n", f);
                else if (*p == '\\')
                    fputs("\\\\", f);
                else
                    fputc(*p, f);
            }
            fputc('\n', f);
        }
    }
    bool ok = fclose(f) == 0;
    return ok && rename(tmp, a->conf_path) == 0;
}
/* ---- the password file ----
 * mail-password beside mail.conf, 0600, the first line. Plain text, kept only by its permissions (the way cctv.conf keeps its passwords): `pass-cmd` is the
 * safer way. A file that others can read, or that is not the user's own, is not used. */
static void pass_path(const struct app *a, char *out, size_t n)
{
    snprintf(out, n, "%s", a->conf_path);
    char *sl = strrchr(out, '/');
    snprintf(sl ? sl + 1 : out, n - (size_t)(sl ? sl + 1 - out : 0), a->cf.id[0] ? "mail-password.%s" : "mail-password", a->cf.id);
}

static bool pass_load(struct app *a, char *out, size_t n)
{
    char path[PATH_MAX];
    pass_path(a, path, sizeof(path));
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return false;
    struct stat st;
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == getuid() && !(st.st_mode & 077);
    if (!ok) {
        snprintf(a->fail, sizeof(a->fail), "mail-password must be yours and not readable by others (chmod 600 it)");
        close(fd);
        return false;
    }
    char b[300];
    ssize_t r = read(fd, b, sizeof(b) - 1);
    close(fd);
    if (r <= 0) {
        explicit_bzero(b, sizeof(b));
        return false;
    }
    b[r] = 0;
    b[strcspn(b, "\r\n")] = 0;
    snprintf(out, n, "%.*s", (int)(n - 1), b);
    explicit_bzero(b, sizeof(b));
    return out[0] != 0;
}

static bool pass_save(struct app *a, const char *pw)
{
    char path[PATH_MAX], tmp[PATH_MAX];
    pass_path(a, path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%.*s.new", PATH_MAX - 8, path);
    unlink(tmp);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        return false;
    size_t l = strlen(pw);
    bool ok = write(fd, pw, l) == (ssize_t)l && write(fd, "\n", 1) == 1;
    ok = close(fd) == 0 && ok && rename(tmp, path) == 0;
    if (!ok)
        unlink(tmp);
    return ok;
}

static void pass_forget(struct app *a)
{
    char path[PATH_MAX];
    pass_path(a, path, sizeof(path));
    unlink(path);
    a->pass_file = false;
}

/* ================================================================ the list of folders and of messages ================================================================ */

struct ctx {
    struct app *a;
    unsigned gen;
    uint32_t uid;
    int aux;
};

static struct ctx *mkctx(struct app *a, uint32_t uid, int aux)
{
    struct ctx *c = calloc(1, sizeof(*c));
    if (c) {
        c->a = a;
        c->gen = a->gen;
        c->uid = uid;
        c->aux = aux;
    }
    return c;
}

static int folder_rank(const struct imap_folder *f)
{
    if (f->attr & IMAP_F_INBOX)
        return 0;
    if (f->attr & IMAP_F_DRAFTS)
        return 1;
    if (f->attr & IMAP_F_SENT)
        return 2;
    if (f->attr & IMAP_F_ARCHIVE)
        return 3;
    if (f->attr & IMAP_F_JUNK)
        return 4;
    if (f->attr & IMAP_F_TRASH)
        return 5;
    return 10;
}

static int folder_cmp(const void *x, const void *y)
{
    const struct imap_folder *p = x, *q = y;
    int d = folder_rank(p) - folder_rank(q);
    return d ? d : strcasecmp(p->name, q->name);
}

static int folder_depth(const struct imap_folder *f)
{
    int d = 0;
    if (f->delim)
        for (const char *s = f->name; *s; s++)
            if (*s == f->delim)
                d++;
    return d;
}

static const char *folder_leaf(const struct imap_folder *f)
{
    const char *s = f->delim ? strrchr(f->name, f->delim) : NULL;
    return s ? s + 1 : f->name;
}

static void clear_messages(struct app *a)
{
    for (int i = 0; i < a->nms; i++)
        imap_msg_free(&a->ms[i]);
    free(a->ms);
    a->ms = NULL;
    a->nms = 0;
    a->msel = -1;
    a->mtop = 0;
}

static void clear_current(struct app *a)
{
    mh_close(&a->mh);
    a->link_hover[0] = 0;
    if (a->have_cur)
        mm_free(&a->cur);
    a->have_cur = false;
    a->loading_body = false;
    a->cur_uid = 0;
    a->cur_note[0] = 0;
    a->nwl = 0;
    a->wl_w = 0;
    a->btop = 0;
    a->natt = 0;
}

static int cmp_uid_desc(const void *x, const void *y)
{
    const struct imap_msg *p = x, *q = y;
    return p->uid < q->uid ? 1 : p->uid > q->uid ? -1 : 0;
}

static int find_uid(const struct app *a, uint32_t uid)
{
    for (int i = 0; i < a->nms; i++)
        if (a->ms[i].uid == uid)
            return i;
    return -1;
}

/* The messages of a FETCH answer join the list (newest first). */
static void add_messages(struct app *a, const struct imap_reply *r)
{
    uint32_t keep = a->msel >= 0 && a->msel < a->nms ? a->ms[a->msel].uid : 0;
    for (int i = 0; i < r->n; i++) {
        struct imap_msg m;
        if (!imap_msg_from(r->line[i], &m))
            continue;
        int at = find_uid(a, m.uid);
        if (at >= 0) {                                          /* already there: its flags may be news */
            a->ms[at].flags = m.flags;
            imap_msg_free(&m);
            continue;
        }
        struct imap_msg *nm = realloc(a->ms, sizeof(*nm) * (size_t)(a->nms + 1));
        if (!nm) {
            imap_msg_free(&m);
            continue;
        }
        a->ms = nm;
        a->ms[a->nms++] = m;
    }
    qsort(a->ms, (size_t)a->nms, sizeof(*a->ms), cmp_uid_desc);
    if (keep) {
        a->msel = find_uid(a, keep);
    }
}

static void on_headers(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud);

static void fetch_range(struct app *a, long lo, long hi)
{
    if (lo < 1)
        lo = 1;
    if (hi < lo)
        return;
    a->loading = true;
    void *c = mkctx(a, 0, (int)(lo > INT_MAX ? INT_MAX : lo));
    imap_cmd(&a->im, on_headers, c, "FETCH %ld:%ld (UID FLAGS INTERNALDATE RFC822.SIZE BODY.PEEK[HEADER.FIELDS (FROM TO SUBJECT DATE MESSAGE-ID)])", lo, hi);
}

static void on_headers(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    struct ctx *c = ud;
    struct app *a = c->a;
    if (c->gen == a->gen) {
        a->loading = false;
        if (ok) {
            add_messages(a, r);
            if (c->aux > 0 && (a->lo_seq == 0 || c->aux < a->lo_seq))
                a->lo_seq = c->aux;
            if (a->msel < 0 && a->nms)
                a->msel = -1;
        } else {
            say(a, "Could not read the list: %s", text);
        }
        a->win.redraw = true;
    }
    free(c);
}

static void on_select(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    struct ctx *c = ud;
    struct app *a = c->a;
    if (c->gen == a->gen) {
        if (!ok) {
            say(a, "Could not open the folder: %s", text);
        } else {
            a->exists = imap_reply_exists(r);
            if (a->exists < 0)
                a->exists = 0;
            a->lo_seq = 0;
            if (a->exists > 0)
                fetch_range(a, a->exists - PAGE_MSGS + 1, a->exists);
        }
        a->win.redraw = true;
    }
    free(c);
}

static void select_folder(struct app *a, int i)
{
    if (i < 0 || i >= a->nfo || (a->fo[i].attr & IMAP_F_NOSELECT) || a->phase != PH_ONLINE)
        return;
    a->gen++;
    a->fsel = i;
    clear_messages(a);
    clear_current(a);
    a->exists = 0;
    a->lo_seq = 0;
    a->loading = true;
    char q[400];
    if (!imap_quote(a->fo[i].path, q, sizeof(q)))
        return;
    imap_cmd(&a->im, on_select, mkctx(a, 0, 0), "SELECT %s", q);
    a->win.redraw = true;
}

static void on_status(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)text;
    struct ctx *c = ud;
    struct app *a = c->a;
    if (ok)
        for (int i = 0; i < r->n; i++) {
            char path[300];
            int m, u;
            if (!imap_status_from(r->line[i], path, sizeof(path), &m, &u))
                continue;
            for (int k = 0; k < a->nfo; k++)
                if (!strcmp(a->fo[k].path, path)) {
                    a->fo[k].messages = m;
                    a->fo[k].unseen = u;
                }
        }
    a->win.redraw = true;
    free(c);
}

static void ask_counts(struct app *a)
{
    a->last_counts = now_ms();
    for (int i = 0; i < a->nfo; i++) {
        char q[400];
        if ((a->fo[i].attr & IMAP_F_NOSELECT) || !imap_quote(a->fo[i].path, q, sizeof(q)))
            continue;
        imap_cmd(&a->im, on_status, mkctx(a, 0, 0), "STATUS %s (MESSAGES UNSEEN)", q);
    }
}

static void on_list(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    struct ctx *c = ud;
    struct app *a = c->a;
    free(c);
    if (!ok) {
        say(a, "Could not read the folders: %s", text);
        return;
    }
    struct imap_folder *fo = calloc((size_t)r->n + 1, sizeof(*fo));
    int n = 0;
    for (int i = 0; fo && i < r->n; i++)
        if (imap_folder_from(r->line[i], &fo[n]))
            n++;
    if (!n) {
        free(fo);
        return;
    }
    qsort(fo, (size_t)n, sizeof(*fo), folder_cmp);
    free(a->fo);
    a->fo = fo;
    a->nfo = n;
    ask_counts(a);
    int first = 0;
    for (int i = 0; i < n; i++)
        if (!(fo[i].attr & IMAP_F_NOSELECT)) {
            first = i;
            break;
        }
    select_folder(a, first);
}

/* ================================================================ one message ================================================================ */

static void wrap_body(struct app *a, int width)
{
    a->nwl = 0;
    a->wl_w = width;
    if (!a->have_cur || !a->cur.text)
        return;
    const char *t = a->cur.text;
    size_t n = strlen(t), p = 0;
    while (p <= n) {
        size_t e = p;
        while (e < n && t[e] != '\n')
            e++;
        size_t q = p;
        do {                                                    /* one paragraph line, broken to the width */
            size_t rest = e - q;
            int fit = 0;
            if (rest) {
                char tmp[1024];
                size_t take = rest < sizeof(tmp) - 1 ? rest : sizeof(tmp) - 1;
                while (take && ((unsigned char)t[q + take] & 0xc0) == 0x80 && q + take < e)
                    take--;
                memcpy(tmp, t + q, take);
                tmp[take] = 0;
                fit = lm_font_fit(tmp, width);
                if (fit <= 0)
                    fit = 1;
                if ((size_t)fit < rest) {                       /* back to the last blank, when there is one */
                    int b = fit;
                    while (b > 0 && t[q + (size_t)b - 1] != ' ')
                        b--;
                    if (b > 0)
                        fit = b;
                }
            }
            if (a->nwl == a->wl_cap) {
                int nc = a->wl_cap ? a->wl_cap * 2 : 256;
                struct wline *nw = realloc(a->wl, sizeof(*nw) * (size_t)nc);
                if (!nw)
                    return;
                a->wl = nw;
                a->wl_cap = nc;
            }
            int len = fit;
            while (len > 0 && t[q + (size_t)len - 1] == ' ')
                len--;
            a->wl[a->nwl++] = (struct wline){ (int)q, len };
            q += (size_t)fit;
            while (q < e && t[q] == ' ' && fit != (int)rest)
                q++;
            if (a->nwl > 200000)
                return;
        } while (q < e);
        p = e + 1;
    }
}

static void on_body(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    struct ctx *c = ud;
    struct app *a = c->a;
    if (c->gen == a->gen && c->uid == a->cur_uid) {
        a->loading_body = false;
        bool got = false;
        for (int i = 0; ok && i < r->n && !got; i++) {
            uint32_t uid;
            const char *d;
            size_t l;
            if (imap_body_from(r->line[i], &uid, &d, &l)) {
                mm_parse(d, l, &a->cur);
                a->have_cur = true;
                mh_open(&a->mh, &a->cur);
                a->as_text = false;
                a->cur_note[0] = 0;
                a->nwl = 0;
                a->wl_w = 0;
                got = true;
            }
        }
        if (!got)
            snprintf(a->cur_note, sizeof(a->cur_note), "%s", ok ? "The message is not there any more" : text);
        a->win.redraw = true;
    }
    free(c);
}

static void on_store(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)r;
    struct ctx *c = ud;
    if (!ok)
        say(c->a, "The change was refused: %s", text);
    free(c);
}

static void set_flag(struct app *a, int i, unsigned flag, bool on)
{
    if (i < 0 || i >= a->nms)
        return;
    struct imap_msg *m = &a->ms[i];
    static const struct { unsigned f; const char *n; } NAME[] = { { IMAP_SEEN, "\\Seen" }, { IMAP_FLAGGED, "\\Flagged" }, { IMAP_DELETED, "\\Deleted" } };
    const char *nm = "\\Seen";
    for (size_t k = 0; k < sizeof(NAME) / sizeof(NAME[0]); k++)
        if (NAME[k].f == flag)
            nm = NAME[k].n;
    bool had = (m->flags & flag) != 0;
    if (had == on)
        return;
    if (on)
        m->flags |= flag;
    else
        m->flags &= ~flag;
    if (flag == IMAP_SEEN && a->fsel >= 0 && a->fsel < a->nfo && a->fo[a->fsel].unseen >= 0)
        a->fo[a->fsel].unseen = LM_MAX(0, a->fo[a->fsel].unseen + (on ? -1 : 1));
    imap_cmd(&a->im, on_store, mkctx(a, m->uid, 0), "UID STORE %u %sFLAGS.SILENT (%s)", m->uid, on ? "+" : "-", nm);
    a->win.redraw = true;
}

static void open_message(struct app *a, int i)
{
    if (i < 0 || i >= a->nms)
        return;
    a->msel = i;
    struct imap_msg *m = &a->ms[i];
    if (m->uid == a->cur_uid && (a->have_cur || a->loading_body))
        return;
    clear_current(a);
    a->cur_uid = m->uid;
    if (m->size > MAX_SHOW) {
        snprintf(a->cur_note, sizeof(a->cur_note), "This message is %u MB: too big to show here", m->size >> 20);
    } else {
        a->loading_body = true;
        imap_cmd(&a->im, on_body, mkctx(a, m->uid, 0), "UID FETCH %u (UID BODY.PEEK[])", m->uid);
    }
    set_flag(a, i, IMAP_SEEN, true);
    a->win.redraw = true;
}

static void choose_next(struct app *a, int d)
{
    if (!a->nms)
        return;
    int i = a->msel < 0 ? (d > 0 ? 0 : a->nms - 1) : LM_CLAMP(a->msel + d, 0, a->nms - 1);
    open_message(a, i);
    int vis = LM_MAX(1, (a->win.bh - STAT_H - HEAD_H - 2 * PAD - 30) / ROW_H);
    if (i < a->mtop)
        a->mtop = i;
    else if (i >= a->mtop + vis)
        a->mtop = i - vis + 1;
}

/* The trash of this account, -1 when there is none. */
static int trash_folder(const struct app *a)
{
    for (int i = 0; i < a->nfo; i++)
        if (a->fo[i].attr & IMAP_F_TRASH)
            return i;
    for (int i = 0; i < a->nfo; i++)
        if (!strcasecmp(a->fo[i].name, "Trash") || !strcasecmp(a->fo[i].name, "Deleted Items") || !strcasecmp(a->fo[i].name, "Bin"))
            return i;
    return -1;
}

static void forget_message(struct app *a, int i)
{
    uint32_t uid = a->ms[i].uid;
    bool unseen = !(a->ms[i].flags & IMAP_SEEN);
    imap_msg_free(&a->ms[i]);
    memmove(&a->ms[i], &a->ms[i + 1], sizeof(*a->ms) * (size_t)(a->nms - i - 1));
    a->nms--;
    if (a->exists > 0)
        a->exists--;
    if (a->fsel >= 0 && a->fsel < a->nfo) {
        if (a->fo[a->fsel].messages > 0)
            a->fo[a->fsel].messages--;
        if (unseen && a->fo[a->fsel].unseen > 0)
            a->fo[a->fsel].unseen--;
    }
    if (a->cur_uid == uid)
        clear_current(a);
    if (a->nms) {
        a->msel = -1;
        open_message(a, LM_MIN(i, a->nms - 1));
    } else {
        a->msel = -1;
    }
}

static void expunge_one(struct app *a, uint32_t uid)
{
    imap_cmd(&a->im, on_store, mkctx(a, uid, 0), "UID STORE %u +FLAGS.SILENT (\\Deleted)", uid);
    if (imap_has(&a->im, "UIDPLUS"))
        imap_cmd(&a->im, on_store, mkctx(a, uid, 0), "UID EXPUNGE %u", uid);
    else
        imap_cmd(&a->im, on_store, mkctx(a, uid, 0), "EXPUNGE");
}

static void delete_message(struct app *a, bool for_ever)
{
    if (a->msel < 0 || a->msel >= a->nms)
        return;
    uint32_t uid = a->ms[a->msel].uid;
    int tr = trash_folder(a);
    if (!for_ever && tr >= 0 && tr != a->fsel) {
        char q[400];
        if (!imap_quote(a->fo[tr].path, q, sizeof(q)))
            return;
        if (imap_has(&a->im, "MOVE")) {
            imap_cmd(&a->im, on_store, mkctx(a, uid, 0), "UID MOVE %u %s", uid, q);
        } else {
            imap_cmd(&a->im, on_store, mkctx(a, uid, 0), "UID COPY %u %s", uid, q);
            expunge_one(a, uid);
        }
        if (a->fo[tr].messages >= 0)
            a->fo[tr].messages++;
        say(a, "Moved to %s", a->fo[tr].name);
    } else if (!for_ever) {
        a->prompt = P_CONFIRM;                                  /* nowhere to move it to, or it is in the trash: for ever, after asking */
        a->win.redraw = true;
        return;
    } else {
        expunge_one(a, uid);
        say(a, "Deleted");
    }
    forget_message(a, a->msel);
    a->win.redraw = true;
}

static void on_noop(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)text;
    struct ctx *c = ud;
    struct app *a = c->a;
    if (ok && c->gen == a->gen) {
        long ex = imap_reply_exists(r);
        if (ex > a->exists && a->exists >= 0) {                 /* new mail: just the new ones */
            long from = a->exists + 1;
            a->exists = ex;
            fetch_range(a, from, ex);
            if (c->aux)
                say(a, "%ld new message%s", ex - from + 1, ex - from ? "s" : "");
        } else if (ex >= 0 && ex < a->exists) {                 /* some are gone (another program deleted them): read the folder again */
            select_folder(a, a->fsel);
        }
    }
    free(c);
}

static void look_for_mail(struct app *a, bool by_hand)
{
    if (a->phase != PH_ONLINE)
        return;
    a->last_noop = now_ms();
    imap_cmd(&a->im, on_noop, mkctx(a, 0, by_hand ? 0 : 1), "NOOP");
    if (by_hand || now_ms() - a->last_counts > 120000)
        ask_counts(a);
}

/* ================================================================ connecting ================================================================ */

static void start_connect(struct app *a)
{
    if (a->phase == PH_CONNECTING || a->phase == PH_ONLINE)
        imap_close(&a->im);
    a->gen++;
    a->did_ready = false;
    if (!imap_open(&a->im, a->cf.host, a->cf.port, a->cf.sec, a->cf.user, a->f_pass)) {
        snprintf(a->fail, sizeof(a->fail), "%s", a->im.err);
        imap_close(&a->im);
        a->phase = PH_FAILED;
    } else {
        a->phase = PH_CONNECTING;
        a->fail[0] = 0;
    }
    snprintf(a->accts_pass[a->acur], sizeof(a->accts_pass[a->acur]), "%s", a->f_pass);
    explicit_bzero(a->f_pass, sizeof(a->f_pass));
    a->win.redraw = true;
}

static void reset_account_data(struct app *a)
{
    clear_messages(a);
    clear_current(a);
    free(a->fo);
    a->fo = NULL;
    a->nfo = 0;
    a->fsel = -1;
    a->exists = 0;
}

static void passcmd_start(struct app *a)
{
    int fd[2];
    if (pipe(fd) < 0)
        return;
    pid_t p = fork();
    if (p < 0) {
        close(fd[0]);
        close(fd[1]);
        return;
    }
    if (p == 0) {
        dup2(fd[1], 1);
        for (int k = 3; k < 256; k++)
            close(k);
        execl("/bin/sh", "sh", "-c", a->cf.pass_cmd, (char *)NULL);
        _exit(127);
    }
    close(fd[1]);
    fcntl(fd[0], F_SETFL, fcntl(fd[0], F_GETFL) | O_NONBLOCK);
    a->pc_pid = p;
    a->pc_fd = fd[0];
    a->pc_len = 0;
    a->phase = PH_PASSCMD;
}

static bool sent_default(const char *host) { return !strcasestr(host, "gmail") && !strcasestr(host, "googlemail"); }

/* SMTP: the server's name made from the IMAP one ("imap.example.com" -> "smtp.example.com") when nothing is said. */
static void smtp_target(const struct conf *cf, char *host, size_t hn, int *port, enum imap_security *sec)
{
    snprintf(host, hn, "%s", cf->smtp_host);
    int p = cf->smtp_port;
    char *colon = strrchr(host, ':');
    if (colon && colon[1] >= '0' && colon[1] <= '9') {
        p = atoi(colon + 1);
        *colon = 0;
    }
    if (!host[0]) {
        if (!strncasecmp(cf->host, "imap.", 5))
            snprintf(host, hn, "smtp.%s", cf->host + 5);
        else if (!strncasecmp(cf->host, "imap-", 5) || !strncasecmp(cf->host, "mail.", 5))
            snprintf(host, hn, "%s", cf->host);
        else
            snprintf(host, hn, "%s", cf->host);
    }
    *sec = cf->smtp_sec >= 0 ? (enum imap_security)cf->smtp_sec : cf->sec == IMAP_PLAIN ? IMAP_PLAIN : IMAP_SSL;
    *port = p ? p : *sec == IMAP_SSL ? 465 : *sec == IMAP_STARTTLS ? 587 : 25;
}

static void open_account_card(struct app *a, bool for_edit)
{
    snprintf(a->f_name, sizeof(a->f_name), "%s", a->cf.acct);
    snprintf(a->f_host, sizeof(a->f_host), "%s", a->cf.host);
    if (a->cf.host[0] && a->cf.port && !((a->cf.sec == IMAP_SSL && a->cf.port == 993) || (a->cf.sec != IMAP_SSL && a->cf.port == 143)))
        snprintf(a->f_host + strlen(a->f_host), sizeof(a->f_host) - strlen(a->f_host), ":%d", a->cf.port);
    snprintf(a->f_user, sizeof(a->f_user), "%s", a->cf.user);
    a->f_pass[0] = 0;
    a->f_sec = (int)a->cf.sec;
    a->f_remember = a->pass_file;
    a->f_new = a->nacct == 0;
    a->f_rm_ask = false;
    a->f_focus = a->cf.host[0] && !for_edit ? 1 : 0;
    a->f_tab = 0;
    a->f_err[0] = 0;
    snprintf(a->f_shost, sizeof(a->f_shost), "%s", a->cf.smtp_host);
    if (a->cf.smtp_host[0] && a->cf.smtp_port && !strchr(a->cf.smtp_host, ':'))
        snprintf(a->f_shost + strlen(a->f_shost), sizeof(a->f_shost) - strlen(a->f_shost), ":%d", a->cf.smtp_port);
    snprintf(a->f_suser, sizeof(a->f_suser), "%s", a->cf.smtp_user);
    snprintf(a->f_fname, sizeof(a->f_fname), "%s", a->cf.name);
    snprintf(a->f_addr, sizeof(a->f_addr), "%s", a->cf.address);
    a->f_ssec = a->cf.smtp_sec;
    a->f_sent = a->cf.save_sent;
    wlarea_set(&a->f_sig, a->cf.sig);
    a->f_sig.cur = 0;
    a->prompt = P_ACCOUNT;
    wltext_end(a->f_user);
    wltext_end(a->f_host);
    mailauto_cancel(&a->au);
    a->win.redraw = true;
}

/* The card for one more account: empty, the name first. */
static void new_account_card(struct app *a)
{
    if (a->nacct >= MAXACC) {
        say(a, "There are %d accounts already", MAXACC);
        return;
    }
    open_account_card(a, true);
    a->f_name[0] = a->f_host[0] = a->f_user[0] = 0;
    a->f_shost[0] = a->f_suser[0] = a->f_fname[0] = a->f_addr[0] = 0;
    a->f_ssec = a->f_sent = -1;
    a->f_sec = 0;
    a->f_remember = false;
    a->f_new = true;
    wlarea_set(&a->f_sig, "");
    a->f_focus = 0;                     /* (the address) */
    a->f_gmail = false;
    a->prompt = P_ADD;                  /* the simple card; "By hand" or a failed looking goes to the whole one */
}

/* An unused name for an account ("Work", "Work 2" ...), and the part of its password file's name. */
static void unique_name(const struct app *a, char *name, size_t n, int skip)
{
    char base[80];
    snprintf(base, sizeof(base), "%s", name);
    for (int k = 2;; k++) {
        bool used = false;
        for (int i = 0; i < a->nacct; i++)
            if (i != skip && !strcmp(a->accts[i].acct, name))
                used = true;
        if (!used)
            return;
        snprintf(name, n, "%.60s %d", base, k);
    }
}

static void make_id(const struct app *a, struct conf *c)
{
    char id[40];
    size_t o = 0;
    for (const char *p = c->acct; *p && o < 24; p++)
        id[o++] = isalnum((unsigned char)*p) || *p == '-' || *p == '_' ? *p : '_';
    id[o] = 0;
    if (!o)
        strcpy(id, "acct");
    char t[40];
    snprintf(t, sizeof(t), "%s", id);
    for (int k = 2;; k++) {
        bool used = false;
        for (int i = 0; i < a->nacct; i++)
            if (!strcmp(a->accts[i].id, t))
                used = true;
        if (!used)
            break;
        snprintf(t, sizeof(t), "%.24s-%d", id, k);
    }
    snprintf(c->id, sizeof(c->id), "%s", t);
}

static void begin_account(struct app *a);

static void account_connect(struct app *a)
{
    char host[220];
    snprintf(host, sizeof(host), "%s", a->f_host);
    int port = 0;
    char *colon = strrchr(host, ':');
    if (colon && colon[1] >= '0' && colon[1] <= '9') {
        port = atoi(colon + 1);
        *colon = 0;
    }
    if (!a->f_user[0] || strpbrk(host, " \t/\"'") || strpbrk(a->f_name, "[]\r\n")) {
        a->f_tab = 0;
        snprintf(a->f_err, sizeof(a->f_err), "%s", strpbrk(a->f_name, "[]") ? "The account name cannot hold [ or ]" : !a->f_user[0] ? "Type your e-mail address" : "That is not a server name");
        return;
    }
    if (!host[0]) {                                             /* no server named: look for it */
        a->f_tab = 0;
        if (a->au.pid)
            return;
        if (!a->f_pass[0]) {
            a->f_focus = 1;
            snprintf(a->f_err, sizeof(a->f_err), "Type the password");
        } else if (mailauto_start(&a->au, a->f_user)) {
            snprintf(a->f_err, sizeof(a->f_err), "Looking for the servers...");
        } else {
            a->f_focus = 2;
            snprintf(a->f_err, sizeof(a->f_err), "Type the server (it is found only from a whole e-mail address)");
        }
        return;
    }
    mailauto_cancel(&a->au);
    if (strpbrk(a->f_shost, " \t/\"'") || (a->f_addr[0] && (!strchr(a->f_addr, '@') || strpbrk(a->f_addr, " \t<>,")))) {
        a->f_tab = 1;
        a->f_focus = strpbrk(a->f_shost, " \t/\"'") ? 0 : 3;
        snprintf(a->f_err, sizeof(a->f_err), "%s", a->f_focus == 0 ? "That is not a server name" : "That is not an e-mail address");
        return;
    }
    bool changed = a->f_new || strcmp(host, a->cf.host) || strcmp(a->f_user, a->cf.user) || a->f_sec != (int)a->cf.sec;
    if (!a->f_pass[0]) {                                        /* nothing typed: the session's or the remembered one, when the account is the same */
        if (changed) {
            a->f_tab = 0;
            a->f_focus = 1;
            snprintf(a->f_err, sizeof(a->f_err), "Type the password");
            return;
        }
        if (a->accts_pass[a->acur][0]) {
            snprintf(a->f_pass, sizeof(a->f_pass), "%s", a->accts_pass[a->acur]);
        } else if (!(a->pass_file && pass_load(a, a->f_pass, sizeof(a->f_pass))) && !a->cf.pass_cmd[0]) {
            a->f_tab = 0;                                       /* (with pass-cmd the command is run again below) */
            a->f_focus = 1;
            snprintf(a->f_err, sizeof(a->f_err), "Type the password");
            return;
        }
    }
    if (a->f_new) {                                             /* a new account: the one in use is put away first */
        if (a->nacct >= MAXACC)
            return;
        if (a->nacct)
            a->accts[a->acur] = a->cf;
        if (a->phase == PH_CONNECTING || a->phase == PH_ONLINE)
            imap_close(&a->im);
        a->amenu = false;
        reset_account_data(a);
        conf_defaults(&a->cf);
        a->acur = a->nacct++;
        a->pass_file = false;
        a->cf.id[0] = 0;
        a->cf.acct[0] = 0;
    }
    char nm[80];
    snprintf(nm, sizeof(nm), "%.79s", a->f_name[0] ? a->f_name : a->f_user);
    unique_name(a, nm, sizeof(nm), a->acur);
    snprintf(a->cf.acct, sizeof(a->cf.acct), "%s", nm);
    if (a->f_new && a->acur > 0)                                 /* (the first account of an older file keeps the plain file name) */
        make_id(a, &a->cf);
    snprintf(a->cf.host, sizeof(a->cf.host), "%s", host);
    snprintf(a->cf.user, sizeof(a->cf.user), "%s", a->f_user);
    a->cf.sec = (enum imap_security)a->f_sec;
    a->cf.port = port ? port : a->cf.sec == IMAP_SSL ? 993 : 143;
    if (a->f_shost[0] || a->cf.smtp_host[0])                    /* (the card holds "host:port"; a lone smtp-port= written by hand stays) */
        a->cf.smtp_port = 0;
    snprintf(a->cf.smtp_host, sizeof(a->cf.smtp_host), "%s", a->f_shost);
    snprintf(a->cf.smtp_user, sizeof(a->cf.smtp_user), "%s", a->f_suser);
    snprintf(a->cf.name, sizeof(a->cf.name), "%s", a->f_fname);
    snprintf(a->cf.address, sizeof(a->cf.address), "%s", a->f_addr);
    a->cf.smtp_sec = a->f_ssec;
    a->cf.save_sent = a->f_sent;
    snprintf(a->cf.sig, sizeof(a->cf.sig), "%.*s", SIG_MAX, wlarea_text(&a->f_sig));
    if (changed)
        a->cf.pass_cmd[0] = 0;
    if (a->f_remember) {                                        /* kept when the login has worked (a wrong one is not kept) */
        snprintf(a->pend_pass, sizeof(a->pend_pass), "%s", a->f_pass);
        a->pend_save = true;
    } else {
        pass_forget(a);
        a->pend_save = false;
    }
    snprintf(a->last, sizeof(a->last), "%s", a->cf.acct);
    if (!conf_save(a))
        say(a, "The account could not be saved");
    a->prompt = P_NONE;
    reset_account_data(a);
    if (a->f_pass[0]) {
        start_connect(a);
    } else {                                                    /* only pass-cmd can say */
        if (a->phase == PH_CONNECTING || a->phase == PH_ONLINE)
            imap_close(&a->im);
        a->phase = PH_NEW;
        a->gen++;
        passcmd_start(a);
    }
}

/* The looking has ended: the card is filled in and, when the answer can be trusted, used at once. */
static void detect_poll(struct app *a)
{
    if (!a->au.pid)
        return;
    if (a->prompt != P_ACCOUNT && a->prompt != P_ADD) {
        mailauto_cancel(&a->au);
        return;
    }
    struct mail_found f;
    int r = mailauto_poll(&a->au, &f);
    if (r == MAILAUTO_RUNNING)
        return;
    a->win.redraw = true;
    if (r != MAILAUTO_FOUND) {
        a->prompt = P_ACCOUNT;                                  /* by hand, with what was typed */
        a->f_tab = 0;
        a->f_focus = 2;
        snprintf(a->f_err, sizeof(a->f_err), "The servers were not found: type the incoming server");
        return;
    }
    snprintf(a->f_host, sizeof(a->f_host), "%.200s:%d", f.imap_host, f.imap_port);
    a->f_sec = (int)f.imap_sec;
    if (f.smtp_host[0] && !a->f_shost[0]) {
        snprintf(a->f_shost, sizeof(a->f_shost), "%.200s:%d", f.smtp_host, f.smtp_port);
        a->f_ssec = (int)f.smtp_sec;
    }
    char *at = strrchr(a->f_user, '@');
    if (at) {
        if (!a->f_addr[0])
            snprintf(a->f_addr, sizeof(a->f_addr), "%.199s", a->f_user);
        if (!a->f_name[0])
            snprintf(a->f_name, sizeof(a->f_name), "%.79s", a->f_user);
        if (f.user_local)
            *at = 0;
    }
    if (strstr(f.imap_host, "gmail.com")) {                     /* (Google shows its app passwords in groups) */
        size_t o = 0;
        for (size_t i = 0; a->f_pass[i]; i++)
            if (a->f_pass[i] != ' ')
                a->f_pass[o++] = a->f_pass[i];
        a->f_pass[o] = 0;
    }
    a->f_err[0] = 0;
    wltext_end(a->f_user);
    if (f.trusted) {
        account_connect(a);
        return;
    }
    a->prompt = P_ACCOUNT;                                      /* (show what was found before the password goes there) */
    a->f_tab = 0;
    snprintf(a->f_err, sizeof(a->f_err), "Found %.90s - press Connect if that is your server", f.imap_host);
}

/* Going to another account: the connection of this one ends, the other's password is the remembered one of the session, its file, its command, or asked. */
static void switch_account(struct app *a, int i)
{
    if (i < 0 || i >= a->nacct || a->sending)
        return;
    if (i == a->acur && (a->phase == PH_CONNECTING || a->phase == PH_ONLINE))
        return;
    a->accts[a->acur] = a->cf;
    if (a->phase == PH_CONNECTING || a->phase == PH_ONLINE)
        imap_close(&a->im);
    if (a->phase == PH_PASSCMD && a->pc_pid > 0) {
        kill(a->pc_pid, SIGTERM);
        waitpid(a->pc_pid, NULL, 0);
        close(a->pc_fd);
        a->pc_pid = 0;
        a->pc_fd = -1;
        explicit_bzero(a->pc_buf, sizeof(a->pc_buf));
    }
    a->loading = a->loading_body = false;
    reset_account_data(a);
    a->acur = i;
    a->cf = a->accts[i];
    a->gen++;
    snprintf(a->last, sizeof(a->last), "%s", a->cf.acct);
    conf_save(a);
    begin_account(a);
}

static void account_remove(struct app *a)
{
    if (!a->nacct)
        return;
    pass_forget(a);
    explicit_bzero(a->accts_pass[a->acur], sizeof(a->accts_pass[a->acur]));
    if (a->phase == PH_CONNECTING || a->phase == PH_ONLINE)
        imap_close(&a->im);
    a->loading = a->loading_body = false;
    reset_account_data(a);
    for (int i = a->acur; i + 1 < a->nacct; i++) {
        a->accts[i] = a->accts[i + 1];
        memcpy(a->accts_pass[i], a->accts_pass[i + 1], sizeof(a->accts_pass[i]));
    }
    explicit_bzero(a->accts_pass[a->nacct - 1], sizeof(a->accts_pass[0]));
    a->nacct--;
    a->gen++;
    a->prompt = P_NONE;
    if (a->acur >= a->nacct)
        a->acur = a->nacct ? a->nacct - 1 : 0;
    if (a->nacct)
        a->cf = a->accts[a->acur];
    else
        conf_defaults(&a->cf);
    a->last[0] = 0;
    if (a->nacct)
        snprintf(a->last, sizeof(a->last), "%s", a->cf.acct);
    conf_save(a);
    begin_account(a);
}

/* What the account in use does at its start: ask nothing when it can be done without (the session's password, the command, the file), else the card. */
static void begin_account(struct app *a)
{
    a->fail[0] = 0;
    a->pend_save = false;
    explicit_bzero(a->pend_pass, sizeof(a->pend_pass));
    a->prompt = P_NONE;
    a->amenu = false;
    char path[PATH_MAX];
    pass_path(a, path, sizeof(path));
    a->pass_file = a->cf.host[0] && access(path, F_OK) == 0;
    if (!a->cf.host[0]) {                                       /* no account yet */
        a->phase = PH_NEW;
        if (a->nacct)
            open_account_card(a, true);
        else
            new_account_card(a);
    } else if (a->accts_pass[a->acur][0]) {
        snprintf(a->f_pass, sizeof(a->f_pass), "%s", a->accts_pass[a->acur]);
        start_connect(a);
    } else if (a->cf.pass_cmd[0]) {
        passcmd_start(a);
    } else if (a->pass_file && pass_load(a, a->f_pass, sizeof(a->f_pass))) {
        start_connect(a);
    } else {
        a->phase = PH_NEW;
        open_account_card(a, false);
        if (a->pass_file && a->fail[0]) {                       /* the file is there but not usable (its permissions) */
            say(a, "%s", a->fail);
            a->fail[0] = 0;
        }
    }
}

/* ================================================================ drawing ================================================================ */

struct lay {
    int fx, fw, lx, lw, rx, rw, y0, y1;
};

static void layout(const struct app *a, struct lay *L)
{
    int bw = a->win.bw, bh = a->win.bh;
    L->y0 = PAD;
    L->y1 = bh - STAT_H - PAD;
    L->fx = WLRAIL_W + PAD;
    int fw = a->fw ? a->fw : bw >= 1000 ? 200 : bw >= 800 ? 160 : 130;
    int lw = a->lw ? a->lw : bw >= 1000 ? 370 : bw >= 800 ? 300 : 250;
    fw = LM_MAX(100, LM_MIN(fw, 420));
    lw = LM_MAX(200, LM_MIN(lw, 800));
    int room = bw - WLRAIL_W - 4 * PAD - 200;                   /* the reading part keeps 200 */
    if (fw + lw > room) {
        lw = LM_MAX(200, room - fw);
        if (fw + lw > room)
            fw = LM_MAX(100, room - lw);
    }
    L->fw = fw;
    L->lx = L->fx + L->fw + PAD;
    L->lw = lw;
    L->rx = L->lx + L->lw + PAD;
    L->rw = bw - L->rx - PAD;
    if (L->rw < 200)
        L->rw = 200;
}

/* The gap between two parts the pointer is on (0, 1), -1 none: a bit wider than the gap, so it is easy to take. */
static int split_at(const struct lay *L, double x, double y)
{
    if (y < L->y0 || y >= L->y1)
        return -1;
    if (x >= L->fx + L->fw - 2 && x < L->lx + 2)
        return 0;
    if (x >= L->lx + L->lw - 2 && x < L->rx + 2)
        return 1;
    return -1;
}

static void sbar_list(const struct app *a, const struct lay *L, struct wlsbar *s)
{
    int vis = LM_MAX(1, (L->y1 - L->y0 - HEAD_H - 4) / ROW_H);
    *s = (struct wlsbar){ L->lx + L->lw - wlsbar_w(), L->y0 + HEAD_H, wlsbar_w(), L->y1 - L->y0 - HEAD_H, a->nms + (a->lo_seq > 1 ? 1 : 0), vis, a->mtop };
}

static void sbar_fold(const struct app *a, const struct lay *L, struct wlsbar *s)
{
    int vis = LM_MAX(1, (L->y1 - L->y0 - HEAD_H) / FROW_H);
    *s = (struct wlsbar){ L->fx + L->fw - wlsbar_w(), L->y0 + HEAD_H, wlsbar_w(), L->y1 - L->y0 - HEAD_H, a->nfo, vis, a->ftop };
}

static int body_top(const struct app *a, const struct lay *L);

static bool page_shown(const struct app *a);

static void sbar_body(const struct app *a, const struct lay *L, struct wlsbar *s)
{
    if (page_shown(a)) {
        int top = body_top(a, L);
        *s = (struct wlsbar){ L->rx + L->rw - wlsbar_w() - 6, top, wlsbar_w(), L->y1 - top - 8, mh_height(&a->mh), L->y1 - top - 8, a->btop };
        return;
    }
    int top = body_top(a, L);
    *s = (struct wlsbar){ L->rx + L->rw - wlsbar_w(), top, wlsbar_w(), L->y1 - top, a->nwl * (LM_FONT_H + 4), L->y1 - top, a->btop };
}

static void format_date(time_t t, char *out, size_t n)
{
    if (!t) {
        out[0] = 0;
        return;
    }
    time_t now = time(NULL);
    struct tm a, b;
    localtime_r(&t, &a);
    localtime_r(&now, &b);
    if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday)
        strftime(out, n, "%H:%M", &a);
    else if (a.tm_year == b.tm_year)
        strftime(out, n, "%d %b", &a);
    else
        strftime(out, n, "%d %b %Y", &a);
}

static void paint_panel(struct wlwin *w, int x, int y, int bw, int bh)
{
    wlwin_round_fill(w, x, y, bw, bh, 10, lm_mix_rgb(lm_theme.background, lm_theme.card, 0.6));
}

/* The list of accounts under the folders' header: a row for each, then "Add account...". */
static struct box amenu_box(const struct app *a, const struct lay *L)
{
    int w = LM_MAX(L->fw, 240);
    w = LM_MIN(w, a->win.bw - L->fx - PAD);
    return (struct box){ L->fx, L->y0 + HEAD_H - 4, w, 8 + (a->nacct + 1) * FROW_H };
}

static int amenu_at(const struct app *a, const struct lay *L, double x, double y)
{
    struct box b = amenu_box(a, L);
    if (!in_box(b, x, y))
        return -1;
    int i = ((int)y - b.y - 4) / FROW_H;
    return i >= 0 && i <= a->nacct ? i : -1;
}

static void paint_amenu(struct app *a, const struct lay *L)
{
    struct wlwin *w = &a->win;
    struct box b = amenu_box(a, L);
    wlwin_round_fill(w, b.x - 1, b.y - 1, b.w + 2, b.h + 2, 10, lm_mix_rgb(lm_theme.background, lm_theme.text_dim, 0.5));
    wlwin_round_fill(w, b.x, b.y, b.w, b.h, 9, lm_theme.bar);
    for (int i = 0; i <= a->nacct; i++) {
        int y = b.y + 4 + i * FROW_H;
        bool add = i == a->nacct;
        if (a->amenu_hover == i)
            wlwin_round_fill(w, b.x + 4, y + 1, b.w - 8, FROW_H - 2, 8, lm_theme.button_hover);
        if (!add && i == a->acur)
            wlwin_round_fill(w, b.x + 12, y + FROW_H / 2 - 3, 7, 7, 3, lm_theme.accent);
        wlwin_text(w, b.x + 28, y + (FROW_H - LM_FONT_H) / 2, add ? "Add account..." : a->accts[i].acct, 1, add ? lm_theme.accent : lm_theme.bar_text_bright, b.w - 40);
    }
}

static void paint_folders(struct app *a, const struct lay *L)
{
    struct wlwin *w = &a->win;
    paint_panel(w, L->fx, L->y0, L->fw, L->y1 - L->y0);
    wlwin_text_bold(w, L->fx + 12, L->y0 + (HEAD_H - LM_FONT_H) / 2, a->cf.acct[0] ? a->cf.acct : "Mail", 1, lm_theme.text_bright, L->fw - 40);
    int ax = L->fx + L->fw - 18, ay = L->y0 + HEAD_H / 2;                                   /* a small arrow: the name opens the list of accounts */
    wlrail_line(w, ax - 4, ay - 2, ax, ay + 2, 2, a->amenu ? lm_theme.accent : lm_theme.text_dim);
    wlrail_line(w, ax + 4, ay - 2, ax, ay + 2, 2, a->amenu ? lm_theme.accent : lm_theme.text_dim);
    struct wlsbar sb;
    sbar_fold(a, L, &sb);
    int rw = L->fw - (wlsbar_on(&sb) ? wlsbar_w() : 0) - 8;
    for (int k = 0, i = a->ftop; i < a->nfo && k < sb.vis + 1; i++, k++) {
        int y = L->y0 + HEAD_H + k * FROW_H;
        if (y + FROW_H > L->y1)
            break;
        const struct imap_folder *f = &a->fo[i];
        bool dim = f->attr & IMAP_F_NOSELECT;
        if (i == a->fsel)
            wlwin_round_fill(w, L->fx + 4, y + 1, rw, FROW_H - 2, 8, lm_mix_rgb(lm_theme.background, lm_theme.accent, 0.3));
        else if (i == a->hover && !dim)
            wlwin_round_fill(w, L->fx + 4, y + 1, rw, FROW_H - 2, 8, lm_theme.button_hover);
        int ind = LM_MIN(folder_depth(f), 4) * 12;
        char cnt[16] = "";
        int cw = 0;
        if (f->unseen > 0) {
            snprintf(cnt, sizeof(cnt), "%d", f->unseen);
            cw = lm_font_text_width(cnt) + 14;
            wlwin_round_fill(w, L->fx + 4 + rw - cw - 6, y + (FROW_H - LM_FONT_H - 6) / 2, cw, LM_FONT_H + 6, (LM_FONT_H + 6) / 2, lm_theme.accent);
            wlwin_text(w, L->fx + 4 + rw - cw - 6 + 7, y + (FROW_H - LM_FONT_H) / 2, cnt, 1, lm_theme.on_colour, 0);
        }
        wlwin_text(w, L->fx + 14 + ind, y + (FROW_H - LM_FONT_H) / 2, folder_leaf(f), 1,
                   dim ? lm_theme.text_dim : f->unseen > 0 ? lm_theme.text_bright : lm_theme.text, rw - 20 - ind - (cw ? cw + 8 : 0));
    }
    wlsbar_paint(w, &sb, a->fsb_grab >= 0);
}

static uint32_t flag_colour(void) { return lm_theme.warn; }

static void paint_list(struct app *a, const struct lay *L)
{
    struct wlwin *w = &a->win;
    paint_panel(w, L->lx, L->y0, L->lw, L->y1 - L->y0);
    char head[300];
    const char *fname = a->fsel >= 0 && a->fsel < a->nfo ? folder_leaf(&a->fo[a->fsel]) : "Messages";
    snprintf(head, sizeof(head), "%s", fname);
    wlwin_text_bold(w, L->lx + 14, L->y0 + (HEAD_H - LM_FONT_H) / 2, head, 1, lm_theme.text_bright, L->lw - 120);
    if (a->exists > 0) {
        char c[40];
        snprintf(c, sizeof(c), "%ld", a->exists);
        wlwin_text(w, L->lx + L->lw - 14 - lm_font_text_width(c), L->y0 + (HEAD_H - LM_FONT_H) / 2, c, 1, lm_theme.text_dim, 0);
    }
    struct wlsbar sb;
    sbar_list(a, L, &sb);
    int rw = L->lw - (wlsbar_on(&sb) ? wlsbar_w() : 0) - 8;
    if (!a->nms) {
        const char *t = a->loading ? "Loading..." : a->phase == PH_ONLINE ? "No messages" : "";
        wlwin_text(w, L->lx + 16, L->y0 + HEAD_H + 12, t, 1, lm_theme.text_dim, L->lw - 32);
    }
    for (int k = 0, i = a->mtop; i <= a->nms && k < sb.vis + 1; i++, k++) {
        int y = L->y0 + HEAD_H + k * ROW_H;
        if (y + ROW_H > L->y1)
            break;
        if (i == a->nms) {                                      /* the end: older ones may be on the server */
            if (a->lo_seq > 1) {
                bool hot = a->hover == 10000 + i;
                wlwin_round_fill(w, L->lx + 12, y + 8, rw - 8, 32, 16, hot ? lm_theme.button_hover : lm_theme.button);
                const char *t = a->loading ? "Loading..." : "Load older messages";
                wlwin_text(w, L->lx + 12 + (rw - 8 - lm_font_text_width(t)) / 2, y + 8 + (32 - LM_FONT_H) / 2, t, 1, lm_theme.text, 0);
            }
            break;
        }
        const struct imap_msg *m = &a->ms[i];
        bool unread = !(m->flags & IMAP_SEEN);
        if (i == a->msel)
            wlwin_round_fill(w, L->lx + 4, y + 1, rw, ROW_H - 2, 9, lm_mix_rgb(lm_theme.background, lm_theme.accent, 0.28));
        else if (a->hover == 10000 + i)
            wlwin_round_fill(w, L->lx + 4, y + 1, rw, ROW_H - 2, 9, lm_theme.button_hover);
        if (unread)
            wlwin_round_fill(w, L->lx + 11, y + 11, 8, 8, 4, lm_theme.accent);
        char date[40];
        format_date(m->date, date, sizeof(date));
        int dw = lm_font_text_width(date);
        int tx = L->lx + 26;
        const char *who = a->fsel >= 0 && a->fsel < a->nfo && (a->fo[a->fsel].attr & (IMAP_F_SENT | IMAP_F_DRAFTS)) ? m->to : m->from;
        if (m->flags & IMAP_FLAGGED) {
            wlwin_text(w, L->lx + 4 + rw - dw - 22, y + 6, "*", 1, flag_colour(), 0);
        }
        wlwin_text(w, L->lx + 4 + rw - dw - 8, y + 6, date, 1, lm_theme.text_dim, 0);
        if (unread)
            wlwin_text_bold(w, tx, y + 6, who[0] ? who : "(no sender)", 1, lm_theme.text_bright, rw - 40 - dw - 30);
        else
            wlwin_text(w, tx, y + 6, who[0] ? who : "(no sender)", 1, lm_theme.text, rw - 40 - dw - 30);
        wlwin_text(w, tx, y + 6 + LM_FONT_H + 5, m->subject[0] ? m->subject : "(no subject)", 1, unread ? lm_theme.text_bright : lm_theme.text_dim, rw - 36);
    }
    wlsbar_paint(w, &sb, a->lsb_grab >= 0);
}

static int head_height(const struct app *a)
{
    return 6 + 26 + 3 * (LM_FONT_H + 4) + 14 + (a->have_cur && a->mh.doc ? 34 : 0);     /* (a row of buttons for a page) */
}

static bool page_shown(const struct app *a) { return a->have_cur && a->mh.doc && !a->as_text; }

static bool chip_shown(const struct app *a, int i) { return !(page_shown(a) && a->cur.part[i].embedded); }

static int body_top(const struct app *a, const struct lay *L)
{
    int t = L->y0 + head_height(a), n = 0;
    for (int i = 0; a->have_cur && i < a->cur.npart && n < 24; i++)
        n += chip_shown(a, i);
    if (n)
        t += 34 * (1 + (n - 1) / 3);
    return t;
}

static void paint_attach_chip(struct wlwin *w, struct box b, const struct mm_part *p, bool hot)
{
    wlwin_drop(w, b.x, b.y, b.w, b.h, lm_button_radius(b.h / 2), hot ? lm_mix_rgb(lm_theme.button, 0xffffff, 0.18) : lm_theme.button);
    char t[260];
    if (p->len >= 1 << 20)
        snprintf(t, sizeof(t), "%s  %.1f MB", p->name[0] ? p->name : p->type, (double)p->len / (1 << 20));
    else
        snprintf(t, sizeof(t), "%s  %.0f kB", p->name[0] ? p->name : p->type, (double)p->len / 1024.0 + 0.5);
    wlwin_text(w, b.x + 12, b.y + (b.h - LM_FONT_H) / 2, t, 1, lm_theme.text, b.w - 24);
}

static int drafts_folder(const struct app *a);
static void paint_pill(struct wlwin *w, struct box b, const char *label, bool on, bool hot);

static void paint_reading(struct app *a, const struct lay *L)
{
    struct wlwin *w = &a->win;
    paint_panel(w, L->rx, L->y0, L->rw, L->y1 - L->y0);
    a->natt = 0;
    a->editbox = a->hbtn = a->pbtn = a->hbody = (struct box){ 0, 0, 0, 0 };
    if (a->phase == PH_FAILED || (a->phase != PH_ONLINE && a->prompt == P_NONE)) {
        const char *t = a->phase == PH_FAILED ? (a->nfo ? "The connection was lost" : "Could not connect") : a->phase == PH_NEW ? "No mail account yet" : "Connecting...";
        wlwin_text_bold(w, L->rx + 24, L->y0 + 30, t, 1, lm_theme.text_bright, L->rw - 48);
        if (a->phase == PH_FAILED)
        {
            wlwin_text(w, L->rx + 24, L->y0 + 30 + LM_FONT_H + 10, a->fail, 1, lm_theme.text_dim, L->rw - 48);
            const char *note = mailauto_note(a->cf.host);
            if (note)
                wlwin_text(w, L->rx + 24, L->y0 + 30 + 2 * (LM_FONT_H + 10), note, 1, lm_theme.warn, L->rw - 48);
        }
        else if (a->phase == PH_NEW)
            wlwin_text(w, L->rx + 24, L->y0 + 30 + LM_FONT_H + 10, "Press the person button to add one.", 1, lm_theme.text_dim, L->rw - 48);
        return;
    }
    if (a->cur_uid == 0 || a->msel < 0) {
        const char *t = a->nms ? "Choose a message to read it" : "";
        wlwin_text(w, L->rx + 24, L->y0 + 30, t, 1, lm_theme.text_dim, L->rw - 48);
        return;
    }
    const struct imap_msg *m = &a->ms[a->msel];
    int x = L->rx + 20, cw = L->rw - 40 - wlsbar_w();
    int y = L->y0 + 12;
    int sw = cw;
    if (a->have_cur && a->fsel == drafts_folder(a)) {
        a->editbox = (struct box){ x + cw - 110, y - 2, 110, 28 };
        paint_pill(w, a->editbox, "Edit draft", false, a->hover == 30000);
        sw -= 120;
    }
    wlwin_text_sized(w, x, y, m->subject[0] ? m->subject : "(no subject)", 1.3, true, lm_theme.text_bright, sw);
    y += 26 + 4;
    char name[200] = "", addr[256] = "";
    if (a->have_cur)
        mm_address(a->cur.from, name, sizeof(name), addr, sizeof(addr));
    else {
        snprintf(name, sizeof(name), "%s", m->from);
        snprintf(addr, sizeof(addr), "%s", m->from_addr);
    }
    char line[600];
    snprintf(line, sizeof(line), name[0] ? "%s  <%s>" : "%s%s", name[0] ? name : addr, name[0] ? addr : "");
    wlwin_text_bold(w, x, y, line, 1, lm_theme.text, cw);
    y += LM_FONT_H + 4;
    if (a->have_cur && a->cur.to) {
        char *to = mm_decode_words(a->cur.to);
        snprintf(line, sizeof(line), "To: %s", to ? to : a->cur.to);
        free(to);
        wlwin_text(w, x, y, line, 1, lm_theme.text_dim, cw);
    }
    y += LM_FONT_H + 4;
    if (m->date) {
        struct tm tm;
        localtime_r(&m->date, &tm);
        strftime(line, sizeof(line), "%a %d %b %Y, %H:%M", &tm);
        wlwin_text(w, x, y, line, 1, lm_theme.text_dim, cw);
    }
    y += LM_FONT_H + 10;
    if (a->have_cur && a->mh.doc) {                             /* a row of its own: the page or plain text, its pictures */
        a->hbtn = (struct box){ x, y - 2, 68, 26 };
        paint_pill(w, a->hbtn, a->as_text ? "HTML" : "Text", false, a->hover == 30001);
        if (!a->as_text && mh_has_remote(&a->mh)) {
            a->pbtn = (struct box){ a->hbtn.x + a->hbtn.w + 8, y - 2, 128, 26 };
            paint_pill(w, a->pbtn, "Load pictures", false, a->hover == 30002);
        }
        y += 34;
    }
    if (a->have_cur) {
        for (int i = 0, k = 0; i < a->cur.npart && k < 24; i++) {
            if (!chip_shown(a, i))
                continue;
            int chw = (cw - 16) / 3;
            struct box b = { x + (k % 3) * (chw + 8), y + (k / 3) * 34, chw, 28 };
            a->attbox[k] = b;
            a->attpart[k] = i;
            paint_attach_chip(w, b, &a->cur.part[i], a->hover == 20000 + k);
            a->natt = ++k;
        }
    }
    int top = body_top(a, L);
    wlwin_fill(w, L->rx + 14, top - 6, L->rw - 28, 1, lm_mix_rgb(lm_theme.background, lm_theme.text_dim, 0.4));
    if (a->loading_body || a->cur_note[0] || !a->have_cur) {
        wlwin_text(w, x, top + 8, a->cur_note[0] ? a->cur_note : "Loading...", 1, lm_theme.text_dim, cw);
        return;
    }
    if (page_shown(a)) {
        a->hbody = (struct box){ L->rx + 8, top, L->rw - 16 - wlsbar_w() - 4, L->y1 - top - 8 };
        mh_layout(&a->mh, a->hbody.w, wlwin_scale(w));
        a->btop = LM_MAX(0, LM_MIN(a->btop, mh_height(&a->mh) - a->hbody.h));
        mh_paint(&a->mh, w, a->hbody.x, a->hbody.y, a->hbody.w, a->hbody.h, a->btop);
        struct wlsbar ps;
        sbar_body(a, L, &ps);
        wlsbar_paint(w, &ps, a->bsb_grab >= 0);
        return;
    }
    if (a->wl_w != cw)
        wrap_body(a, cw);
    int lh = LM_FONT_H + 4, vis_h = L->y1 - top;
    int first = a->btop / lh;
    for (int i = first; i < a->nwl; i++) {
        int yy = top + i * lh - a->btop;
        if (yy + lh > L->y1)
            break;
        if (a->wl[i].len > 0) {
            char tmp[1100];
            int n = LM_MIN(a->wl[i].len, (int)sizeof(tmp) - 1);
            memcpy(tmp, a->cur.text + a->wl[i].off, (size_t)n);
            tmp[n] = 0;
            wlwin_text(w, x, yy + 2, tmp, 1, lm_theme.text_soft, cw + 4);
        }
    }
    if (a->cur.html_only)
        wlwin_text(w, L->rx + L->rw - 16 - lm_font_text_width("HTML as text"), L->y1 - LM_FONT_H - 6, "HTML as text", 1, lm_theme.text_dim, 0);
    struct wlsbar sb;
    sbar_body(a, L, &sb);
    sb.vis = vis_h;
    wlsbar_paint(w, &sb, a->bsb_grab >= 0);
}

static void stat_line(struct app *a)
{
    struct wlwin *w = &a->win;
    int y = w->bh - STAT_H;
    wlwin_fill(w, 0, y, w->bw, STAT_H, lm_theme.bar);
    char line[700];
    if (a->link_hover[0]) {                                     /* where a click would go: a letter may show one address and lead to another */
        wlwin_text(w, 12, y + (STAT_H - LM_FONT_H) / 2, a->link_hover, 1, lm_theme.bar_text_bright, w->bw - 24);
        return;
    }
    if (a->phase == PH_ONLINE)
        snprintf(line, sizeof(line), "%.150s@%.200s   %s%s", a->cf.user, a->cf.host, a->cf.sec == IMAP_PLAIN ? "Not encrypted!" : "Encrypted",
                 imap_busy(&a->im) ? "   Working..." : "");
    else if (a->phase == PH_CONNECTING || a->phase == PH_PASSCMD)
        snprintf(line, sizeof(line), "Connecting to %s...", a->cf.host);
    else if (a->phase == PH_FAILED)
        snprintf(line, sizeof(line), "Not connected: %s", a->fail);
    else
        snprintf(line, sizeof(line), "No account");
    wlwin_text(w, WLRAIL_W + 12, y + (STAT_H - LM_FONT_H) / 2, line, 1, a->phase == PH_FAILED || a->cf.sec == IMAP_PLAIN ? lm_theme.warn : lm_theme.text_soft,
               w->bw - WLRAIL_W - 24);
}

/* ---- the rail's pictures ---- */

static void ic_refresh(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 7, cy - 7, 14, 14, 7, c);
    wlwin_round_fill(w, cx - 5, cy - 5, 10, 10, 5, bg);
    wlwin_fill(w, cx + 1, cy - 8, 8, 7, bg);
    for (int i = 0; i < 4; i++)
        wlwin_fill(w, cx + 1 + i, cy - 9 + i, 1, 9 - 2 * i, c);
}

static void ic_trash(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_fill(w, cx - 8, cy - 6, 16, 2, c);
    wlwin_fill(w, cx - 3, cy - 8, 6, 2, c);
    wlwin_round_fill(w, cx - 6, cy - 4, 12, 12, 2, c);
    wlwin_fill(w, cx - 3, cy - 2, 2, 8, bg);
    wlwin_fill(w, cx + 1, cy - 2, 2, 8, bg);
}

static void ic_envelope(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 9, cy - 6, 18, 13, 2, c);
    wlrail_line(w, cx - 8, cy - 5, cx, cy + 1, 1, bg);
    wlrail_line(w, cx + 8, cy - 5, cx, cy + 1, 1, bg);
}

static void ic_star(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    static const int PX[10][2] = { { 0, -8 }, { 2, -3 }, { 8, -3 }, { 3, 1 }, { 5, 8 }, { 0, 4 }, { -5, 8 }, { -3, 1 }, { -8, -3 }, { -2, -3 } };
    for (int i = 0; i < 10; i++)
        wlrail_line(w, cx + PX[i][0], cy + PX[i][1], cx + PX[(i + 1) % 10][0], cy + PX[(i + 1) % 10][1], 2, c);
    wlwin_fill(w, cx - 2, cy - 2, 5, 5, c);
}

static void ic_pencil(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlrail_line(w, cx - 6, cy + 6, cx + 6, cy - 6, 3, c);
    wlrail_line(w, cx - 7, cy + 7, cx - 5, cy + 5, 1, c);
    wlwin_fill(w, cx - 8, cy + 6, 5, 2, c);
}

static void ic_reply(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlrail_line(w, cx - 7, cy - 1, cx - 1, cy - 7, 2, c);
    wlrail_line(w, cx - 7, cy - 1, cx - 1, cy + 5, 2, c);
    wlrail_line(w, cx - 6, cy - 1, cx + 5, cy - 1, 2, c);
    wlrail_line(w, cx + 5, cy - 1, cx + 7, cy + 6, 2, c);
}

static void ic_forward(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlrail_line(w, cx + 7, cy - 1, cx + 1, cy - 7, 2, c);
    wlrail_line(w, cx + 7, cy - 1, cx + 1, cy + 5, 2, c);
    wlrail_line(w, cx + 6, cy - 1, cx - 5, cy - 1, 2, c);
    wlrail_line(w, cx - 5, cy - 1, cx - 7, cy + 6, 2, c);
}

static void ic_person(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_round_fill(w, cx - 4, cy - 8, 9, 9, 4, c);
    wlwin_round_fill(w, cx - 8, cy + 2, 17, 8, 4, c);
}

static void rails(const struct app *a, struct wlrail *L)
{
    static const char *const tips[B_COUNT] = { "Look for new mail  F5", "New message  Ctrl+N", "Reply  R   (all: Shift+R)", "Forward  F", "Delete  Del", "Read / unread  U", "Star  S", "Account", "Help  F1" };
    static void (*const icons[B_COUNT])(struct wlwin *, int, int, uint32_t, uint32_t) = { ic_refresh, ic_pencil, ic_reply, ic_forward, ic_trash, ic_envelope, ic_star, ic_person, NULL };
    const uint32_t base[B_COUNT] = { lm_theme.btn_blue, lm_theme.btn_green, lm_theme.btn_sky, lm_theme.btn_olive, lm_theme.btn_red, lm_theme.btn_teal, lm_theme.btn_amber,
                                     lm_theme.btn_purple, lm_theme.btn_rose };
    const uint32_t lite[B_COUNT] = { lm_theme.btn_blue_lit, lm_theme.btn_green_lit, lm_theme.btn_sky_lit, lm_theme.btn_olive_lit, lm_theme.btn_red_lit, lm_theme.btn_teal_lit,
                                     lm_theme.btn_amber_lit, lm_theme.btn_purple_lit, lm_theme.btn_rose_lit };
    memset(L, 0, sizeof(*L));
    L->y1 = a->win.bh > 0 ? a->win.bh - STAT_H : 400;
    L->n = B_COUNT;
    bool have = a->msel >= 0 && a->msel < a->nms && a->phase == PH_ONLINE;
    for (int i = 0; i < B_COUNT; i++)
        L->it[i] = (struct wlrail_item){ .tip = tips[i], .icon = icons[i], .text = i == B_HELP ? "?" : NULL, .base = base[i], .lite = lite[i], .show = true,
                                         .idle = ((i == B_REPLY || i == B_FORWARD || i == B_DELETE || i == B_READ || i == B_STAR) && !have) || (i == B_NEW && a->phase != PH_ONLINE), .lit = i == B_STAR && have && (a->ms[a->msel].flags & IMAP_FLAGGED),
                                         .gap = i == B_NEW || i == B_DELETE || i == B_ACCOUNT, .bottom = i == B_ACCOUNT || i == B_HELP };
}

/* ---- the cards ---- */

static void card_rect(const struct app *a, struct wlcard *c, int w, int h)
{
    c->w = LM_MIN(w, a->win.bw - 16);
    c->h = LM_MIN(h, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static void paint_field(struct wlwin *w, struct box b, const char *text, bool focus, bool secret)
{
    wlwin_round_fill(w, b.x, b.y, b.w, b.h, 6, focus ? lm_theme.accent : lm_mix_rgb(lm_theme.background, lm_theme.text_dim, 0.4));
    wlwin_round_fill(w, b.x + 1, b.y + 1, b.w - 2, b.h - 2, 5, lm_theme.field);
    if (secret)
        wltext_paint_secret(w, b.x + 8, b.y + (b.h - LM_FONT_H) / 2, b.w - 16, text, focus, lm_theme.text_bright, lm_theme.button_hover, lm_theme.accent);
    else
        wltext_paint(w, b.x + 8, b.y + (b.h - LM_FONT_H) / 2, b.w - 16, text, focus, lm_theme.text_bright, lm_theme.button_hover, lm_theme.accent);
}

/* The distance of the four fields: tighter on a low window, so that the box and the buttons under them never meet. */
static int acct_pitch(const struct wlcard *c) { return LM_MAX(48, LM_MIN((c->h - 210) / 4, 62)); }

static struct box acct_field(const struct wlcard *c, int k) { return (struct box){ c->x + WLCARD_PAD, c->y + 66 + k * acct_pitch(c), c->w - 2 * WLCARD_PAD, 30 }; }

static struct box acct_sec(const struct wlcard *c, int k)
{
    int bw = (c->w - 2 * WLCARD_PAD - 16) / 3;
    return (struct box){ c->x + WLCARD_PAD + k * (bw + 8), c->y + 66 + 4 * acct_pitch(c) + 4, bw, 28 };
}

static struct box acct_check(const struct wlcard *c) { return (struct box){ c->x + WLCARD_PAD, c->y + 66 + 4 * acct_pitch(c) + 70, c->w - 2 * WLCARD_PAD, 22 }; }

/* The two pages of the card, "Incoming" and "Outgoing": pills at the right of the title strip. */
static struct box acct_tab(const struct wlcard *c, int k) { return (struct box){ c->x + c->w - WLCARD_PAD - 282 + k * 96, c->y + 6, 90, 26 }; }

/* The third page: the box of the signature. */
static struct box acct_sigbox(const struct wlcard *c)
{
    int y = c->y + 66, b = acct_check(c).y + 22;
    return (struct box){ c->x + WLCARD_PAD, y, c->w - 2 * WLCARD_PAD, b - y - LM_FONT_H - 8 };
}

static char *acct_buf(struct app *a, int k, size_t *max)
{
    char *b[2][4] = { { a->f_user, a->f_pass, a->f_host, a->f_name }, { a->f_shost, a->f_suser, a->f_fname, a->f_addr } };
    const size_t n[2][4] = { { sizeof(a->f_user), sizeof(a->f_pass), sizeof(a->f_host), sizeof(a->f_name) },
                             { sizeof(a->f_shost), sizeof(a->f_suser), sizeof(a->f_fname), sizeof(a->f_addr) } };
    if (max)
        *max = n[a->f_tab][k];
    return b[a->f_tab][k];
}

/* What sending will use with what the card holds now. */
static void card_target(const struct app *a, char *host, size_t hn, int *port, enum imap_security *sec)
{
    struct conf t;
    conf_defaults(&t);
    snprintf(t.host, sizeof(t.host), "%s", a->f_host);
    char *colon = strrchr(t.host, ':');
    if (colon)
        *colon = 0;
    t.sec = (enum imap_security)a->f_sec;
    snprintf(t.smtp_host, sizeof(t.smtp_host), "%s", a->f_shost);
    t.smtp_sec = a->f_ssec;
    smtp_target(&t, host, hn, port, sec);
}

/* The buttons of the card: Cancel, Connect; with an account that exists, Remove first (asked twice). The action of button k: 0 remove, 1 cancel, 2 connect. */
static int acct_nbtn(const struct app *a) { return !a->f_new && a->nacct > 0 ? 3 : 2; }
static int acct_action(const struct app *a, int k) { return acct_nbtn(a) == 3 ? k : k + 1; }

static void paint_pill(struct wlwin *w, struct box b, const char *label, bool on, bool hot)
{
    wlcard_drop(w, b.x, b.y, b.w, b.h, on ? lm_theme.accent : lm_theme.button, hot && !on, false, label, on ? lm_theme.on_colour : lm_theme.text);
}

/* The password the card's empty field stands for: what an unchanged account already has. NULL when there is none. */
static const char *kept_password(const struct app *a)
{
    if (a->f_new || !a->nacct)
        return NULL;
    char host[220];
    snprintf(host, sizeof(host), "%s", a->f_host);
    char *colon = strrchr(host, ':');
    if (colon && colon[1] >= '0' && colon[1] <= '9')
        *colon = 0;
    if (strcmp(host, a->cf.host) || strcmp(a->f_user, a->cf.user) || a->f_sec != (int)a->cf.sec)
        return NULL;                                            /* (another server or user: it has to be typed) */
    return a->pass_file ? "Password (saved; type to change it)" : a->cf.pass_cmd[0] ? "Password (from pass-cmd; type to change it)"
         : a->accts_pass[a->acur][0] ? "Password (in use until you quit; type to change it)" : NULL;
}

static void paint_account(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    card_rect(a, &c, 520, 500);
    wlcard_frame(w, &c, c.w, c.h, a->f_new ? "New mail account" : "Mail account", lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    paint_pill(w, acct_tab(&c, 0), "Incoming", a->f_tab == 0, a->f_hover == 20);
    paint_pill(w, acct_tab(&c, 1), "Outgoing", a->f_tab == 1, a->f_hover == 21);
    paint_pill(w, acct_tab(&c, 2), "Signature", a->f_tab == 2, a->f_hover == 22);
    if (a->f_tab == 2) {
        struct box b = acct_sigbox(&c);
        wlwin_text(w, b.x, b.y - LM_FONT_H - 2, "Signature", 1, lm_theme.text_dim, b.w);
        wlwin_round_fill(w, b.x, b.y, b.w, b.h, 6, lm_theme.accent);
        wlwin_round_fill(w, b.x + 1, b.y + 1, b.w - 2, b.h - 2, 5, lm_theme.field);
        wlarea_paint(&a->f_sig, w, b.x + 8, b.y + 6, b.w - 16, b.h - 12, true, lm_theme.text_bright, lm_theme.accent);
        wlwin_text(w, b.x, b.y + b.h + 6, a->f_err[0] ? a->f_err : "Put under new messages, replies and forwards.", 1, a->f_err[0] ? lm_theme.warn : lm_theme.text_dim, b.w);
        const char *sl[3] = { a->f_rm_ask ? "Sure?" : "Remove", "Cancel", "Connect" };
        uint32_t sc[3] = { lm_theme.btn_red, lm_theme.btn_grey, lm_theme.btn_green };
        int sn = acct_nbtn(a);
        wlcard_buttons(w, &c, sl + (3 - sn), sn, sc + (3 - sn), a->f_hover >= 0 && a->f_hover < 10 ? a->f_hover : -1, a->f_down, lm_theme.on_colour);
        return;
    }
    char host[220], lab0[300];
    int port;
    enum imap_security eff;
    card_target(a, host, sizeof(host), &port, &eff);
    if (a->f_shost[0])
        snprintf(lab0, sizeof(lab0), "Outgoing server (SMTP): name or name:port");
    else
        snprintf(lab0, sizeof(lab0), "Outgoing server (empty: %.200s:%d)", host[0] ? host : "smtp...", port);
    const char *labels[2][4] = { { "E-mail address (or user name)", "Password", "Server (empty: found from the address)", "Account name (empty: the address)" },
                                 { lab0, "User name (empty: the same as incoming)", "Your name (the sender)", "E-mail address (empty: the user name)" } };
    for (int k = 0; k < 4; k++) {
        struct box b = acct_field(&c, k);
        bool secret = a->f_tab == 0 && k == 1;
        const char *kept = secret && !a->f_pass[0] ? kept_password(a) : NULL;
        wlwin_text(w, b.x, b.y - LM_FONT_H - 2, kept ? kept : labels[a->f_tab][k], 1, lm_theme.text_dim, b.w);
        paint_field(w, b, acct_buf(a, k, NULL), a->f_focus == k, secret);
        for (int d = 0; kept && d < 8; d++)                    /* dots in grey: there is one, it is not shown */
            wlwin_round_fill(w, b.x + 16 + d * 11, b.y + b.h / 2 - 3, 6, 6, 3, lm_theme.text_dim);
    }
    static const char *const sec[3] = { "SSL/TLS", "STARTTLS", "None" };
    int cur = a->f_tab == 0 ? a->f_sec : (int)eff;
    for (int k = 0; k < 3; k++)
        paint_pill(w, acct_sec(&c, k), sec[k], cur == k, a->f_hover == 10 + k);
    int ny = c.y + 66 + 4 * acct_pitch(&c) + 40;
    const char *note = a->f_tab == 0 ? mailauto_note(a->f_host[0] ? a->f_host : a->f_user) : NULL;
    if (a->f_err[0])
        wlwin_text(w, c.x + WLCARD_PAD, ny, a->f_err, 1, a->au.pid ? lm_theme.text : lm_theme.warn, c.w - 32);
    else if (note)
        wlwin_text(w, c.x + WLCARD_PAD, ny, note, 1, lm_theme.warn, c.w - 32);
    else if (cur == 2)
        wlwin_text(w, c.x + WLCARD_PAD, ny, "Not encrypted: the password travels in the clear.", 1, lm_theme.warn, c.w - 32);
    else
        wlwin_text(w, c.x + WLCARD_PAD, ny, a->f_tab == 0 ? "The server's certificate is checked." : "Certificate checked. The password is the incoming one.", 1,
                   lm_theme.text_dim, c.w - 32);
    bool on = a->f_tab == 0 ? a->f_remember : a->f_sent >= 0 ? a->f_sent : sent_default(a->f_host);
    struct box cb = acct_check(&c);
    wlwin_round_fill(w, cb.x, cb.y, 20, 20, 5, a->f_focus == 4 ? lm_theme.accent : lm_mix_rgb(lm_theme.background, lm_theme.text_dim, 0.5));
    wlwin_round_fill(w, cb.x + 1, cb.y + 1, 18, 18, 4, on ? lm_theme.accent : lm_theme.field);
    if (on) {
        wlrail_line(w, cb.x + 5, cb.y + 10, cb.x + 8, cb.y + 14, 2, lm_theme.on_colour);
        wlrail_line(w, cb.x + 8, cb.y + 14, cb.x + 15, cb.y + 5, 2, lm_theme.on_colour);
    }
    wlwin_text(w, cb.x + 30, cb.y + 2, a->f_tab == 0 ? "Remember the password (kept in a file only you can read)" : "Keep a copy of sent mail in the Sent folder", 1,
               lm_theme.text, c.w - 80);
    const char *bl[3] = { a->f_rm_ask ? "Sure?" : "Remove", "Cancel", "Connect" };
    uint32_t cols[3] = { lm_theme.btn_red, lm_theme.btn_grey, lm_theme.btn_green };
    int nb = acct_nbtn(a);
    wlcard_buttons(w, &c, bl + (3 - nb), nb, cols + (3 - nb), a->f_hover >= 0 && a->f_hover < 10 ? a->f_hover : -1, a->f_down, lm_theme.on_colour);
}
/* ---- the simple card for a new account: Gmail or other, the address and the password ---- */

#define ADD_W 480
#define ADD_H 384

static struct box add_prov(const struct wlcard *c, int k)
{
    int bw = (c->w - 2 * WLCARD_PAD - 12) / 2;
    return (struct box){ c->x + WLCARD_PAD + k * (bw + 12), c->y + 44, bw, 32 };
}

static struct box add_field(const struct wlcard *c, int k) { return (struct box){ c->x + WLCARD_PAD, c->y + 106 + k * 58, c->w - 2 * WLCARD_PAD, 30 }; }

static struct box add_check(const struct wlcard *c) { return (struct box){ c->x + WLCARD_PAD, c->y + 276, c->w - 2 * WLCARD_PAD, 22 }; }

static void paint_check(struct wlwin *w, struct box cb, bool on, bool focus, const char *label, int maxw)
{
    wlwin_round_fill(w, cb.x, cb.y, 20, 20, 5, focus ? lm_theme.accent : lm_mix_rgb(lm_theme.background, lm_theme.text_dim, 0.5));
    wlwin_round_fill(w, cb.x + 1, cb.y + 1, 18, 18, 4, on ? lm_theme.accent : lm_theme.field);
    if (on) {
        wlrail_line(w, cb.x + 5, cb.y + 10, cb.x + 8, cb.y + 14, 2, lm_theme.on_colour);
        wlrail_line(w, cb.x + 8, cb.y + 14, cb.x + 15, cb.y + 5, 2, lm_theme.on_colour);
    }
    wlwin_text(w, cb.x + 30, cb.y + 2, label, 1, lm_theme.text, maxw);
}

static void paint_add(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    card_rect(a, &c, ADD_W, ADD_H);
    wlcard_frame(w, &c, c.w, c.h, "Add account", lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    paint_pill(w, add_prov(&c, 0), "Gmail", a->f_gmail, a->f_hover == 20);
    paint_pill(w, add_prov(&c, 1), "Other", !a->f_gmail, a->f_hover == 21);
    const char *labels[2] = { a->f_gmail ? "Gmail address" : "E-mail address", a->f_gmail ? "App password (16 letters)" : "Password" };
    for (int k = 0; k < 2; k++) {
        struct box b = add_field(&c, k);
        wlwin_text(w, b.x, b.y - LM_FONT_H - 3, labels[k], 1, lm_theme.text_dim, b.w);
        paint_field(w, b, k ? a->f_pass : a->f_user, a->f_focus == k, k == 1);
    }
    int ny = c.y + 208, tw = c.w - 2 * WLCARD_PAD;
    const char *note = mailauto_note(a->f_gmail ? "gmail.com" : a->f_user);
    if (a->f_err[0]) {
        wlwin_text(w, c.x + WLCARD_PAD, ny, a->f_err, 1, a->au.pid ? lm_theme.text : lm_theme.warn, tw);
    } else if (a->f_gmail) {
        wlwin_text(w, c.x + WLCARD_PAD, ny, "Not your usual password. Turn on 2-Step Verification, then", 1, lm_theme.text, tw);
        wlwin_text(w, c.x + WLCARD_PAD, ny + LM_FONT_H + 3, "make one at myaccount.google.com/apppasswords", 1, lm_theme.warn, tw);
    } else {
        wlwin_text(w, c.x + WLCARD_PAD, ny, "The servers are found from your address.", 1, lm_theme.text_dim, tw);
        if (note)
            wlwin_text(w, c.x + WLCARD_PAD, ny + LM_FONT_H + 3, note, 1, lm_theme.warn, tw);
    }
    paint_check(w, add_check(&c), a->f_remember, a->f_focus == 2, "Remember the password", c.w - 80);
    const char *bl[3] = { "By hand", "Cancel", "Add" };
    uint32_t cols[3] = { lm_theme.btn_blue, lm_theme.btn_grey, lm_theme.btn_green };
    wlcard_buttons(w, &c, bl, 3, cols, a->f_hover >= 0 && a->f_hover < 10 ? a->f_hover : -1, a->f_down, lm_theme.on_colour);
}

static void paint_confirm(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    card_rect(a, &c, 440, 190);
    wlcard_frame(w, &c, c.w, c.h, "Delete for ever?", lm_theme.btn_red, lm_theme.background, lm_theme.text_bright);
    const char *s = a->msel >= 0 && a->msel < a->nms ? a->ms[a->msel].subject : "";
    wlwin_text(w, c.x + WLCARD_PAD, c.y + 56, "This message will be removed from the server:", 1, lm_theme.text, c.w - 32);
    wlwin_text_bold(w, c.x + WLCARD_PAD, c.y + 56 + LM_FONT_H + 8, s[0] ? s : "(no subject)", 1, lm_theme.text_bright, c.w - 32);
    const char *bl[2] = { "Cancel", "Delete" };
    uint32_t cols[2] = { lm_theme.btn_grey, lm_theme.btn_red };
    wlcard_buttons(w, &c, bl, 2, cols, a->ask_hover, a->ask_down, lm_theme.on_colour);
}

static const char *const HP_MAIL[] = {
    "# Mail",
    "This reads the mail of one IMAP account: the folders at the left, the messages of the chosen folder in the middle, the message at the right.",
    "- Choose a message and it opens; the dot before it goes away.",
    "- The envelope button marks it unread again, the star keeps it in sight, the bin moves it to the trash (a message that is in the trash, or an account with no trash, asks before it is deleted for ever).",
    "- A paperclip row of buttons above the text holds the attachments: a click saves one in the Downloads folder.",
    "- A letter in HTML is shown as a page. Text (H) shows it as plain text. Pictures on the net are fetched only when you press Load pictures (I): a letter that loads them by itself tells its sender that you read it.",
    "- The bar at the bottom shows where a link goes before you click it; web links open in the browser, mail addresses in the writing window.",
    "- In the writing window Attach (Ctrl+O) opens the folder list: click a file and Attach, or mark several with Ctrl / Shift click. The x on a file takes it off. 20 MB together at most. A forwarded message takes the files of the original with it.",
    "- Save draft (Ctrl+S) keeps the message in the Drafts folder on the server. Open a draft there and press Edit draft (or Enter): when it is sent or saved again, the old one goes.",
    "- A signature is written on the Signature page of the account card; it is put under every new message, reply and forward.",
    "",
    "- The pencil button (Ctrl+N) writes a new message. R replies to the one you are reading (Shift+R to everyone on it), F forwards it. The window that opens holds To, Cc, Subject and the text; Ctrl+Enter sends. Several addresses are separated by commas.",
    "- A sent message is also kept in the Sent folder, where the server does not do that itself.",
};
static const char *const HP_KEYS[] = {
    "# Keys",
    "|Up Down|The previous / next message",
    "|Ctrl+Up Down|The previous / next folder",
    "|PageUp PageDown Space|Scroll the text",
    "|U|Read / unread",
    "|S|Star",
    "|Delete|Move to the trash",
    "|H  I|HTML page or plain text; load the pictures from the net",
    "|Ctrl+N|A new message",
    "|R  Shift+R  F|Reply, reply to all, forward",
    "|Ctrl+Enter|Send (in the writing window); Tab moves between its fields",
    "|Ctrl+S  Ctrl+O|Save a draft, attach files (in the writing window)",
    "|Enter|Edit the draft that is shown (in Drafts)",
    "|Ctrl+1 ... Ctrl+9|The account with that number",
    "|F5|Look for new mail (it is done every half a minute anyway)",
    "|F1|This help",
    "|Ctrl+Q|Quit",
};
static const char *const HP_ACCOUNT[] = {
    "# Accounts",
    "Up to 8 accounts. The name above the folders opens the list: choose another one (its folders are read then), or \"Add account...\". The person button edits the one in use; its Remove button (asked twice) takes it off this computer, the mail stays on the server.",
    "\"Add account...\" asks only for Gmail or other, your address and password: the servers are looked for by themselves (only the domain is asked about). If they are not found, or with \"By hand\", the whole card opens.",
    "- Gmail: turn on 2-Step Verification in your Google account, make an app password at myaccount.google.com/apppasswords and use it here. iCloud and Yahoo want one too. Outlook / Hotmail do not work yet (OAuth2).",
    "An account has a name of your choice, the server, your user name and the password. Port 993 with SSL/TLS is what most providers want; STARTTLS is port 143.",
    "- The certificate of the server is checked. A server that fails it is refused, and the reason is shown.",
    "- The password is asked for again at every start unless you let it be remembered: the box under the fields keeps it in ~/.config/mellagui/mail-password, a file only you can read (and only after the login has worked). Safer: put a line `pass-cmd=COMMAND` in ~/.config/mellagui/mail.conf; the first line the command prints is the password (`pass show mail`, `secret-tool lookup service mail`).",
    "- Sending uses the same user name and password. The sending server is made from the receiving one (imap.example.com -> smtp.example.com, port 465 with SSL/TLS). All of this can be changed on the Outgoing page of the account card (PageUp / PageDown or the pills at its top): the server and port, the security, another user name, your name, your address (when the user name is not one) and whether a copy is kept in Sent.",
    "- Providers that want an app password (Gmail, iCloud) need one made on their side.",
};
static const struct wlhelp_page HELP[] = {
    { "Mail", HP_MAIL, WLHELP_N(HP_MAIL) },
    { "Keys", HP_KEYS, WLHELP_N(HP_KEYS) },
    { "Account", HP_ACCOUNT, WLHELP_N(HP_ACCOUNT) },
};

static void help_rect(const struct app *a, struct wlcard *c) { card_rect(a, c, 820, 540); }

static void paint_help(struct app *a)
{
    struct wlcard c;
    help_rect(a, &c);
    wlcard_frame(&a->win, &c, c.w, c.h, "Mail - help", lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    wlhelp_paint(&a->help, &a->win, &c, a->px, a->py, a->has_pointer);
    const char *label[1] = { "Close" };
    uint32_t colour[1] = { lm_theme.btn_blue };
    wlcard_buttons(&a->win, &c, label, 1, colour, a->help_hover, a->help_down, lm_theme.on_colour);
}

/* ================================================================ writing ================================================================ */

struct cgeo {
    struct wlcard c;
    struct box f[3], body, text;        /* To, Cc, Subject; the box of the text, and where its lines go */
    int vis, att_y, att_w, status_y;    /* the attached files: rows of four under the text */
};

static void compose_geo(const struct app *a, struct cgeo *g)
{
    card_rect(a, &g->c, 780, 600);
    const struct wlcard *c = &g->c;
    int fx = c->x + WLCARD_PAD + 64, fw = c->w - 2 * WLCARD_PAD - 64;
    int y = c->y + WLCARD_TITLE_H + 14;
    for (int k = 0; k < 3; k++)
        g->f[k] = (struct box){ fx, y + k * 38, fw, 30 };
    int rows = (a->c_natt + 3) / 4;
    int by = y + 3 * 38 + 2, bb = c->y + c->h - WLCARD_PAD - WLCARD_BTN_H - 34 - rows * 30;
    g->body = (struct box){ c->x + WLCARD_PAD, by, c->w - 2 * WLCARD_PAD, bb - by };
    g->text = (struct box){ g->body.x + 8, g->body.y + 6, g->body.w - 16 - wlsbar_w(), g->body.h - 12 };
    g->vis = g->text.h / (LM_FONT_H + 4);
    g->att_y = bb + 4;
    g->att_w = (g->body.w - 3 * 8) / 4;
    g->status_y = bb + rows * 30 + 8;
}

static struct box catt_box(const struct cgeo *g, int i) { return (struct box){ g->body.x + (i % 4) * (g->att_w + 8), g->att_y + (i / 4) * 30, g->att_w, 26 }; }

static void compose_free(struct app *a)
{
    wlarea_free(&a->c_body);
    for (int i = 0; i < a->c_natt; i++)
        free(a->c_att[i].data);
    a->c_natt = 0;
    a->c_pick = false;
    a->c_draft = 0;
    a->saving = false;
}

static size_t compose_bytes(const struct app *a)
{
    size_t n = 0;
    for (int i = 0; i < a->c_natt; i++)
        n += a->c_att[i].len;
    return n;
}

/* One more file for the message; `data` is taken (freed here when there is no room). */
static bool compose_add(struct app *a, const char *name, const char *type, uint8_t *data, size_t len)
{
    if (a->c_natt >= MAX_ATT || compose_bytes(a) + len > ATT_BYTES) {
        if (a->c_natt >= MAX_ATT)
            snprintf(a->c_err, sizeof(a->c_err), "No more than %d files go with one message", MAX_ATT);
        else
            snprintf(a->c_err, sizeof(a->c_err), "Too big: the files of one message can be %u MB together", ATT_BYTES >> 20);
        free(data);
        return false;
    }
    struct catt *t = &a->c_att[a->c_natt++];
    snprintf(t->name, sizeof(t->name), "%s", name[0] ? name : "attachment");
    snprintf(t->type, sizeof(t->type), "%s", type);
    t->data = data;
    t->len = len;
    return true;
}

static bool compose_attach_file(struct app *a, const char *path)
{
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        snprintf(a->c_err, sizeof(a->c_err), "Could not attach %.300s", path);
        if (fd >= 0)
            close(fd);
        return false;
    }
    if ((uint64_t)st.st_size > ATT_BYTES) {
        snprintf(a->c_err, sizeof(a->c_err), "Too big: the files of one message can be %u MB together", ATT_BYTES >> 20);
        close(fd);
        return false;
    }
    size_t cap = (size_t)st.st_size, len = 0;
    uint8_t *d = malloc(cap + 1);
    while (d && len < cap) {
        ssize_t r = read(fd, d + len, cap - len);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            break;
        len += (size_t)r;
    }
    close(fd);
    if (!d || len != cap) {
        snprintf(a->c_err, sizeof(a->c_err), "Could not read %.300s", path);
        free(d);
        return false;
    }
    const char *sl = strrchr(path, '/');
    const char *name = sl ? sl + 1 : path;
    if (!compose_add(a, name, mm_type_for(name), d, len))
        return false;
    a->c_dirty = true;
    return true;
}

/* ---- the folder list for choosing files ---- */

struct pgeo {
    struct wlcard c;
    struct box field;
    int ly, rows;
};

static void pick_geo(const struct app *a, struct pgeo *g)
{
    g->rows = LM_MAX(3, wlpicker_fit(a->win.bh, 170));
    card_rect(a, &g->c, 620, 170 + g->rows * WLPICKER_ROW_H);
    g->field = (struct box){ g->c.x + WLCARD_PAD, g->c.y + WLCARD_TITLE_H + 14, g->c.w - 2 * WLCARD_PAD, 30 };
    g->ly = g->field.y + 40;
}

static const char *pick_base(void)
{
    const char *h = getenv("HOME");
    return h && *h ? h : "/";
}

static void pick_open(struct app *a)
{
    if (a->sending || a->saving)
        return;
    if (!a->pick_path[0])
        snprintf(a->pick_path, sizeof(a->pick_path), "~/");
    else {                                                              /* the folder used last time */
        char *sl = strrchr(a->pick_path, '/');
        if (sl)
            sl[1] = 0;
    }
    wltext_end(a->pick_path);
    wlpicker_reset(&a->pk);
    a->c_pick = true;
    a->c_hover = a->c_down = -1;
    a->c_err[0] = 0;
}

/* "Attach": the marked files, else the one the field names (a folder is entered). */
static void pick_take(struct app *a)
{
    int marked = wlpicker_marked(&a->pk);
    a->c_err[0] = 0;
    if (marked) {
        char path[PATH_MAX];
        for (int k = 0; k < marked && wlpicker_marked_path(&a->pk, k, path, sizeof(path)); k++)
            if (!compose_attach_file(a, path))
                break;
        a->c_pick = false;
        return;
    }
    char full[PATH_MAX];
    lm_resolve_path(pick_base(), a->pick_path, full, sizeof(full));
    struct stat st;
    if (stat(full, &st) != 0)
        return;                                                         /* (half a name: the list shows what it can be) */
    if (S_ISDIR(st.st_mode)) {
        size_t n = strlen(a->pick_path);
        if (n && a->pick_path[n - 1] != '/' && n + 2 < sizeof(a->pick_path))
            strcpy(a->pick_path + n, "/");
        wltext_end(a->pick_path);
        wlpicker_typed(&a->pk);
        return;
    }
    compose_attach_file(a, full);
    a->c_pick = false;
}

static const char *my_address(const struct app *a)
{
    if (a->cf.address[0])
        return a->cf.address;
    return strchr(a->cf.user, '@') ? a->cf.user : "";
}

static char *c_buf(struct app *a, int k) { return k == 0 ? a->c_to : k == 1 ? a->c_cc : a->c_subj; }
static size_t c_max(int k) { return k == 0 || k == 1 ? 400 : 300; }

/* mode: 0 new, 1 reply, 2 reply to all, 3 forward, 4 the draft that is shown. */
static void compose_open(struct app *a, int mode)
{
    if (a->phase != PH_ONLINE || a->sending || a->saving)
        return;
    if (mode && !(a->have_cur && a->msel >= 0 && a->msel < a->nms && a->cur_uid == a->ms[a->msel].uid)) {
        say(a, "Open a message first");
        return;
    }
    compose_free(a);
    wlarea_init(&a->c_body);
    a->c_to[0] = a->c_cc[0] = a->c_subj[0] = a->c_irt[0] = a->c_refs[0] = a->c_err[0] = 0;
    a->c_dirty = a->c_esc = false;
    a->c_hover = a->c_down = a->c_grab = -1;
    snprintf(a->c_title, sizeof(a->c_title), "%s", mode == 0 ? "New message" : mode == 1 ? "Reply" : mode == 2 ? "Reply to all" : mode == 3 ? "Forward" : "Draft");
    const struct mm_msg *m = &a->cur;
    char sig[SIG_MAX + 8] = "";                                 /* "-- " on a line of its own marks where the signature starts */
    if (a->cf.sig[0])
        snprintf(sig, sizeof(sig), "\n\n-- \n%s", a->cf.sig);
    if (mode == 0) {
        wlarea_set(&a->c_body, sig);
        a->c_body.cur = 0;
        a->c_focus = 0;
    } else if (mode == 4) {
        char *to = mm_edit_addresses(m->to), *cc = mm_edit_addresses(m->cc);
        bool whole = !m->html && (!to || strlen(to) < sizeof(a->c_to)) && (!cc || strlen(cc) < sizeof(a->c_cc));
        snprintf(a->c_to, sizeof(a->c_to), "%s", to ? to : "");
        snprintf(a->c_cc, sizeof(a->c_cc), "%s", cc ? cc : "");
        free(to);
        free(cc);
        snprintf(a->c_subj, sizeof(a->c_subj), "%s", m->subject ? m->subject : "");
        snprintf(a->c_irt, sizeof(a->c_irt), "%s", m->irt ? m->irt : "");
        snprintf(a->c_refs, sizeof(a->c_refs), "%s", m->refs ? m->refs : "");
        wlarea_set(&a->c_body, m->text);
        a->c_body.cur = 0;
        for (int i = 0; i < m->npart; i++) {
            uint8_t *d = malloc(m->part[i].len + 1);
            if (d)
                memcpy(d, m->part[i].data, m->part[i].len);
            if (!d || !compose_add(a, m->part[i].name, m->part[i].type, d, m->part[i].len))
                whole = false;
        }
        a->c_draft = whole ? a->cur_uid : 0;                    /* what cannot be carried whole is not thrown away */
        if (!whole)
            snprintf(a->c_err, sizeof(a->c_err), "Not all of this draft can be edited here (formatting or files): the original stays in Drafts.");
        a->c_focus = a->c_to[0] ? 3 : 0;
    } else {
        char name[200] = "", addr[256] = "", fn[200] = "", fa[256] = "";
        mm_address(m->from, fn, sizeof(fn), fa, sizeof(fa));
        mm_address(m->reply_to && *m->reply_to ? m->reply_to : m->from, name, sizeof(name), addr, sizeof(addr));
        char *subj = mm_prefix_subject(m->subject, mode == 3 ? "Fwd" : "Re"), *body = NULL;
        if (subj)
            snprintf(a->c_subj, sizeof(a->c_subj), "%s", subj);
        free(subj);
        if (m->msgid) {
            snprintf(a->c_irt, sizeof(a->c_irt), "%s", m->msgid);
            snprintf(a->c_refs, sizeof(a->c_refs), "%s", m->msgid);
        }
        if (mode == 3) {
            char d[100] = "", *to = m->to ? mm_decode_words(m->to) : NULL;
            if (m->date)
                format_date(m->date, d, sizeof(d));
            size_t n = strlen(m->text) + (to ? strlen(to) : 0) + strlen(m->from ? m->from : "") + strlen(m->subject ? m->subject : "") + 200;
            body = malloc(n);
            if (body)
                snprintf(body, n, "\n\n---------- Forwarded message ----------\nFrom: %s\nDate: %s\nSubject: %s\nTo: %s\n\n%s", fn[0] ? fn : fa, d, m->subject ? m->subject : "",
                         to ? to : "", m->text);
            free(to);
            a->c_irt[0] = a->c_refs[0] = 0;
            for (int i = 0; i < m->npart; i++) {                /* the files go along */
                if (m->part[i].embedded)
                    continue;
                uint8_t *d = malloc(m->part[i].len + 1);
                if (d) {
                    memcpy(d, m->part[i].data, m->part[i].len);
                    compose_add(a, m->part[i].name, m->part[i].type, d, m->part[i].len);
                }
            }
        } else {
            if (mode == 1) {
                snprintf(a->c_to, sizeof(a->c_to), name[0] ? "%s <%s>" : "%s%s", name[0] ? name : addr, name[0] ? addr : "");
            } else {
                char ad[16][256];
                int n = mm_reply_all(m, my_address(a), ad, 16);
                size_t tl = 0;
                for (int i = 0; i < n; i++) {
                    char *dst = i == 0 ? a->c_to : a->c_cc;
                    size_t cap = sizeof(a->c_to), cur = i == 0 ? 0 : tl;
                    if (cur + strlen(ad[i]) + 3 >= cap)
                        break;
                    snprintf(dst + cur, cap - cur, "%s%.255s", i > 1 ? ", " : "", ad[i]);
                    if (i)
                        tl = strlen(a->c_cc);
                }
            }
            body = mm_quote_reply(fn[0] ? fn : fa, m->date, m->text);
        }
        size_t n = strlen(sig) + (body ? strlen(body) : 0) + 1;
        char *all = malloc(n);
        if (all)
            snprintf(all, n, "%s%s", sig, body ? body : "");
        wlarea_set(&a->c_body, all ? all : "");
        free(all);
        free(body);
        a->c_body.cur = 0;
        a->c_focus = mode == 3 ? 0 : 3;
    }
    wltext_end(a->c_to);
    wltext_end(a->c_cc);
    wltext_end(a->c_subj);
    a->prompt = P_COMPOSE;
    a->win.redraw = true;
}

static int sent_folder(const struct app *a)
{
    for (int i = 0; i < a->nfo; i++)
        if (a->fo[i].attr & IMAP_F_SENT)
            return i;
    for (int i = 0; i < a->nfo; i++)
        if (!strcasecmp(a->fo[i].name, "Sent") || !strcasecmp(a->fo[i].name, "Sent Items") || !strcasecmp(a->fo[i].name, "Sent Mail") ||
            !strcasecmp(a->fo[i].name, "Sent Messages"))
            return i;
    return -1;
}

static void on_append(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)r;
    struct ctx *c = ud;
    if (!ok)
        say(c->a, "Sent, but a copy could not be kept: %s", text);
    free(c);
}

/* The message as the card holds it. */
static char *compose_message(struct app *a, const char *me, size_t *len)
{
    struct mm_att att[MAX_ATT];
    for (int i = 0; i < a->c_natt; i++)
        att[i] = (struct mm_att){ a->c_att[i].name, a->c_att[i].type, a->c_att[i].data, a->c_att[i].len };
    struct mm_out o = { .from_name = a->cf.name, .from_addr = me, .to = a->c_to, .cc = a->c_cc, .subject = a->c_subj, .body = wlarea_text(&a->c_body),
                        .in_reply_to = a->c_irt[0] ? a->c_irt : NULL, .references = a->c_refs[0] ? a->c_refs : a->c_irt[0] ? a->c_irt : NULL,
                        .att = att, .natt = a->c_natt };
    return mm_build(&o, len);
}

static int drafts_folder(const struct app *a)
{
    for (int i = 0; i < a->nfo; i++)
        if (a->fo[i].attr & IMAP_F_DRAFTS)
            return i;
    for (int i = 0; i < a->nfo; i++)
        if (!strcasecmp(a->fo[i].name, "Drafts") || !strcasecmp(a->fo[i].name, "Draft"))
            return i;
    return -1;
}

/* The draft that was edited has been sent or saved anew: the old one goes. (The card is modal, so the folder shown is still Drafts.) */
static void drop_old_draft(struct app *a)
{
    uint32_t uid = a->c_draft;
    a->c_draft = 0;
    if (!uid || a->phase != PH_ONLINE || a->fsel < 0 || a->fsel != drafts_folder(a))
        return;
    int i = find_uid(a, uid);
    expunge_one(a, uid);
    if (i >= 0)
        forget_message(a, i);
}

static void on_draft_saved(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)r;
    struct ctx *c = ud;
    struct app *a = c->a;
    free(c);
    if (!a->saving || a->prompt != P_COMPOSE)
        return;
    a->saving = false;
    a->win.redraw = true;
    if (!ok) {
        snprintf(a->c_err, sizeof(a->c_err), "The draft was not saved: %.300s", text);
        return;
    }
    drop_old_draft(a);
    compose_free(a);
    a->prompt = P_NONE;
    say(a, "Saved in Drafts");
    look_for_mail(a, true);
}

static void compose_save_draft(struct app *a)
{
    if (a->sending || a->saving)
        return;
    int df = drafts_folder(a);
    const char *me = my_address(a);
    char fa[600];
    if (a->phase != PH_ONLINE) {
        snprintf(a->c_err, sizeof(a->c_err), "Not connected: the draft cannot be saved");
        return;
    }
    if (df < 0 || !imap_folder_arg(a->fo[df].name, fa, sizeof(fa))) {
        snprintf(a->c_err, sizeof(a->c_err), "This account has no Drafts folder");
        return;
    }
    if (!me[0]) {
        snprintf(a->c_err, sizeof(a->c_err), "Say who you are: the account card, Outgoing, E-mail address");
        return;
    }
    size_t len = 0;
    char *msg = compose_message(a, me, &len);
    if (!msg || !imap_cmd_cont(&a->im, on_draft_saved, mkctx(a, 0, df), msg, "APPEND %s (\\Draft \\Seen) {%zu}", fa, len)) {
        snprintf(a->c_err, sizeof(a->c_err), "The draft could not be saved");
    } else {
        a->saving = true;
        a->c_err[0] = 0;
    }
    free(msg);
    a->win.redraw = true;
}

static void compose_send(struct app *a)
{
    if (a->sending || a->saving || a->phase != PH_ONLINE)
        return;
    const char *me = my_address(a);
    if (!me[0]) {
        snprintf(a->c_err, sizeof(a->c_err), "Say who you are: the account card, Outgoing, E-mail address");
        return;
    }
    static char to[MAX_RCPT + 1][256], cc[MAX_RCPT + 1][256];
    int nt = mm_addresses(a->c_to, to, MAX_RCPT + 1), nc = mm_addresses(a->c_cc, cc, MAX_RCPT + 1);
    if (nt + nc > MAX_RCPT) {
        snprintf(a->c_err, sizeof(a->c_err), "No more than %d receivers at once", MAX_RCPT);
        return;
    }
    if (nt + nc == 0) {
        snprintf(a->c_err, sizeof(a->c_err), "Type who the message is for");
        a->c_focus = 0;
        return;
    }
    const char *rcpt[MAX_RCPT];
    int n = 0;
    for (int i = 0; i < nt; i++)
        rcpt[n++] = to[i];
    for (int i = 0; i < nc; i++)
        rcpt[n++] = cc[i];
    size_t len = 0;
    char *msg = compose_message(a, me, &len);
    if (!msg) {
        snprintf(a->c_err, sizeof(a->c_err), "The message could not be made");
        return;
    }
    char host[220];
    int port;
    enum imap_security sec;
    smtp_target(&a->cf, host, sizeof(host), &port, &sec);
    if (!smtp_start(&a->sm, host, port, sec, a->cf.smtp_user[0] ? a->cf.smtp_user : a->cf.user, a->accts_pass[a->acur], me, rcpt, n, msg, len)) {
        snprintf(a->c_err, sizeof(a->c_err), "%s", a->sm.err[0] ? a->sm.err : "Sending could not be started");
        smtp_close(&a->sm);
        free(msg);
        return;
    }
    free(a->out_msg);
    a->out_msg = msg;
    a->out_len = len;
    a->sending = true;
    a->c_err[0] = 0;
    a->win.redraw = true;
}

static void compose_finish(struct app *a)
{
    smtp_close(&a->sm);
    a->sending = false;
    a->prompt = P_NONE;
    bool keep = a->cf.save_sent >= 0 ? a->cf.save_sent : sent_default(a->cf.host);
    int sf = keep ? sent_folder(a) : -1;
    char fa[600];
    if (sf >= 0 && a->phase == PH_ONLINE && imap_folder_arg(a->fo[sf].name, fa, sizeof(fa)) && a->out_msg)
        imap_cmd_cont(&a->im, on_append, mkctx(a, 0, sf), a->out_msg, "APPEND %s (\\Seen) {%zu}", fa, a->out_len);
    drop_old_draft(a);
    say(a, "Message sent");
    free(a->out_msg);
    a->out_msg = NULL;
    compose_free(a);
}

static void compose_poll(struct app *a)
{
    if (!a->sending)
        return;
    if (smtp_pump(&a->sm))
        a->win.redraw = true;
    if (a->sm.state == SMTP_DONE) {
        compose_finish(a);
    } else if (a->sm.state == SMTP_FAILED) {
        snprintf(a->c_err, sizeof(a->c_err), "%s", a->sm.err);
        smtp_close(&a->sm);
        a->sending = false;
        free(a->out_msg);
        a->out_msg = NULL;
        a->win.redraw = true;
    }
}

/* Cancel / Escape: a message that was typed into asks once more (any other key forgets it). */
static void compose_cancel(struct app *a)
{
    if (a->saving)
        return;                                                 /* (the server's answer closes the card, or says why not) */
    if (a->sending) {
        smtp_close(&a->sm);
        a->sending = false;
        free(a->out_msg);
        a->out_msg = NULL;
        say(a, "Sending was stopped");
    } else if (a->c_dirty && !a->c_esc) {
        a->c_esc = true;
        snprintf(a->c_err, sizeof(a->c_err), "Not sent. \"Save draft\" keeps it; Cancel again throws the changes away.");
        return;
    }
    a->prompt = P_NONE;
    compose_free(a);
}

static void paint_picker(struct app *a)
{
    struct wlwin *w = &a->win;
    struct pgeo g;
    pick_geo(a, &g);
    wlcard_frame(w, &g.c, g.c.w, g.c.h, "Attach files", lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    paint_field(w, g.field, a->pick_path, true, false);
    wlpicker_paint(w, &a->pk, pick_base(), a->pick_path, g.field.x, g.ly, g.field.w, g.rows, a->px, a->py, a->has_pointer);
    const char *bl[2] = { "Back", "Attach" };
    uint32_t cols[2] = { lm_theme.btn_grey, lm_theme.btn_green };
    wlcard_buttons(w, &g.c, bl, 2, cols, a->c_hover, a->c_down, lm_theme.on_colour);
}

static void paint_compose(struct app *a)
{
    struct wlwin *w = &a->win;
    if (a->c_pick)
        return paint_picker(a);
    struct cgeo g;
    compose_geo(a, &g);
    wlcard_frame(w, &g.c, g.c.w, g.c.h, a->c_title, lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    static const char *const lab[3] = { "To", "Cc", "Subject" };
    for (int k = 0; k < 3; k++) {
        wlwin_text(w, g.c.x + WLCARD_PAD, g.f[k].y + (g.f[k].h - LM_FONT_H) / 2, lab[k], 1, lm_theme.text_dim, 60);
        paint_field(w, g.f[k], c_buf(a, k), a->c_focus == k && !a->sending, false);
    }
    bool bf = a->c_focus == 3 && !a->sending;
    wlwin_round_fill(w, g.body.x, g.body.y, g.body.w, g.body.h, 6, bf ? lm_theme.accent : lm_mix_rgb(lm_theme.background, lm_theme.text_dim, 0.4));
    wlwin_round_fill(w, g.body.x + 1, g.body.y + 1, g.body.w - 2, g.body.h - 2, 5, lm_theme.field);
    wlarea_paint(&a->c_body, w, g.text.x, g.text.y, g.text.w, g.text.h, bf, lm_theme.text_bright, lm_theme.accent);
    struct wlsbar sb = { g.body.x + g.body.w - wlsbar_w() - 3, g.body.y + 3, wlsbar_w(), g.body.h - 6, wlarea_lines(&a->c_body, g.text.w), g.vis, a->c_body.top };
    wlsbar_paint(w, &sb, a->c_grab >= 0);
    for (int i = 0; i < a->c_natt; i++) {                      /* the files: a click on the x takes one off */
        struct box b = catt_box(&g, i);
        bool over = a->has_pointer && in_box(b, a->px, a->py) && a->px >= b.x + b.w - 26;
        wlwin_drop(w, b.x, b.y, b.w, b.h, lm_button_radius(b.h / 2), lm_theme.button);
        char t[32];                                             /* the size keeps its place: a long name is what gets cut */
        if (a->c_att[i].len >= 1 << 20)
            snprintf(t, sizeof(t), "%.1f MB", (double)a->c_att[i].len / (1 << 20));
        else
            snprintf(t, sizeof(t), "%.0f kB", (double)a->c_att[i].len / 1024.0 + 0.5);
        int sw = lm_font_text_width(t);
        wlwin_text(w, b.x + 10, b.y + (b.h - LM_FONT_H) / 2, a->c_att[i].name, 1, lm_theme.text, b.w - 44 - sw);
        wlwin_text(w, b.x + b.w - 28 - sw, b.y + (b.h - LM_FONT_H) / 2, t, 1, lm_theme.text_dim, 0);
        int cx = b.x + b.w - 15, cy = b.y + b.h / 2;
        uint32_t xc = over ? lm_theme.warn : lm_theme.text_dim;
        wlrail_line(w, cx - 4, cy - 4, cx + 4, cy + 4, 2, xc);
        wlrail_line(w, cx - 4, cy + 4, cx + 4, cy - 4, 2, xc);
    }
    if (a->sending)
        wlwin_text(w, g.c.x + WLCARD_PAD, g.status_y, "Sending...", 1, lm_theme.text_dim, g.c.w - 2 * WLCARD_PAD);
    else if (a->saving)
        wlwin_text(w, g.c.x + WLCARD_PAD, g.status_y, "Saving the draft...", 1, lm_theme.text_dim, g.c.w - 2 * WLCARD_PAD);
    else if (a->c_err[0])
        wlwin_text(w, g.c.x + WLCARD_PAD, g.status_y, a->c_err, 1, lm_theme.warn, g.c.w - 2 * WLCARD_PAD);
    else
        wlwin_text(w, g.c.x + WLCARD_PAD, g.status_y, "Ctrl+Enter sends, Ctrl+S saves a draft, Ctrl+O attaches.", 1, lm_theme.text_dim, g.c.w - 2 * WLCARD_PAD);
    const char *bl[4] = { "Attach", "Save draft", a->sending ? "Stop" : "Cancel", "Send" };
    uint32_t cols[4] = { lm_theme.btn_blue, lm_theme.btn_blue, lm_theme.btn_grey, a->sending ? lm_mix_rgb(lm_theme.btn_green, lm_theme.background, 0.6) : lm_theme.btn_green };
    wlcard_buttons(w, &g.c, bl, 4, cols, a->c_hover, a->c_down, lm_theme.on_colour);
}

static const char *kept_password(const struct app *a);

static void write_dump(struct app *a, const struct lay *L)
{
    if (!g_dump)
        return;
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%.*s.new", PATH_MAX - 8, g_dump);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    static const char *const PH[] = { "new", "passcmd", "connecting", "online", "failed" };
    static const char *const PN[] = { "none", "account", "help", "confirm", "compose", "add" };
    fprintf(f, "state pwfile=%d phase=%s prompt=%s folder=%d nfolders=%d nmsgs=%d sel=%d exists=%ld lo=%ld loading=%d body=%d note=%s\n", a->pass_file, PH[a->phase], PN[a->prompt], a->fsel, a->nfo,
            a->nms, a->msel, a->exists, a->lo_seq, a->loading, a->loading_body, a->cur_note[0] ? "yes" : "no");
    fprintf(f, "fail %s\n", a->fail);
    fprintf(f, "layout %d %d %d %d %d %d %d %d\n", L->fx, L->fw, L->lx, L->lw, L->rx, L->rw, L->y0, L->y1);
    for (int i = a->ftop; i < a->nfo; i++) {
        int y = L->y0 + HEAD_H + (i - a->ftop) * FROW_H;
        if (y + FROW_H > L->y1)
            break;
        fprintf(f, "folder %d %d %d %d %d unseen=%d msgs=%d attr=%u name=%s\n", i, L->fx, y, L->fw, FROW_H, a->fo[i].unseen, a->fo[i].messages, a->fo[i].attr, a->fo[i].name);
    }
    for (int i = a->mtop; i < a->nms; i++) {
        int y = L->y0 + HEAD_H + (i - a->mtop) * ROW_H;
        if (y + ROW_H > L->y1)
            break;
        fprintf(f, "msg %d %d %d %d %d uid=%u flags=%u from=%s subject=%s\n", i, L->lx, y, L->lw, ROW_H, a->ms[i].uid, a->ms[i].flags, a->ms[i].from, a->ms[i].subject);
    }
    if (a->editbox.w)
        fprintf(f, "edit %d %d %d %d\n", a->editbox.x, a->editbox.y, a->editbox.w, a->editbox.h);
    if (a->have_cur) {
        fprintf(f, "cur uid=%u parts=%d html=%d lines=%d\n", a->cur_uid, a->cur.npart, a->cur.html_only, a->nwl);
        for (int k = 0; k < a->natt; k++) {
            const struct mm_part *p = &a->cur.part[a->attpart[k]];
            fprintf(f, "att %d %d %d %d %d name=%s type=%s len=%zu\n", k, a->attbox[k].x, a->attbox[k].y, a->attbox[k].w, a->attbox[k].h, p->name, p->type, p->len);
        }
        fprintf(f, "html view=%d pics=%d busy=%d height=%d scroll=%d\n", page_shown(a), mh_has_remote(&a->mh), mh_busy(&a->mh), mh_height(&a->mh), a->btop);
        if (a->hbtn.w)
            fprintf(f, "hbtn %d %d %d %d\n", a->hbtn.x, a->hbtn.y, a->hbtn.w, a->hbtn.h);
        if (a->pbtn.w)
            fprintf(f, "ibtn %d %d %d %d\n", a->pbtn.x, a->pbtn.y, a->pbtn.w, a->pbtn.h);
        if (page_shown(a)) {
            fprintf(f, "hbody %d %d %d %d\n", a->hbody.x, a->hbody.y, a->hbody.w, a->hbody.h);
            mh_dump(&a->mh, f);
        }
        if (a->link_hover[0])
            fprintf(f, "hover %s\n", a->link_hover);
        for (int i = 0; i < a->nwl && i < 60; i++)
            fprintf(f, "text %.*s\n", a->wl[i].len, a->cur.text + a->wl[i].off);
    }
    struct wlrail R;
    rails(a, &R);
    int ry[B_COUNT];
    wlrail_layout(&R, ry);
    fprintf(f, "rail_account %d %d\n", WLRAIL_W / 2, ry[B_ACCOUNT] + 14);
    if (a->msg[0])
        fprintf(f, "msg-line %s\n", a->msg);
    fprintf(f, "accounts cur=%d n=%d menu=%d new=%d\n", a->acur, a->nacct, a->amenu, a->f_new);
    fprintf(f, "head %d %d %d %d\n", L->fx, L->y0, L->fw, HEAD_H);
    for (int i = 0; i < a->nacct; i++)
        fprintf(f, "acct %d %d %d %d %d name=%s id=%s\n", i, amenu_box(a, L).x, amenu_box(a, L).y + 4 + i * FROW_H, amenu_box(a, L).w, FROW_H, a->accts[i].acct, a->accts[i].id);
    if (a->prompt == P_ACCOUNT) {
        struct wlcard c;
        card_rect(a, &c, 520, 500);
        struct box n = acct_sec(&c, 2);
        fprintf(f, "sigtab %d %d\n", acct_tab(&c, 2).x + acct_tab(&c, 2).w / 2, acct_tab(&c, 2).y + acct_tab(&c, 2).h / 2);
        fputs("sig ", f);
        for (const char *t = wlarea_text(&a->f_sig); *t; t++)
            fputs(*t == '\n' ? "\\n" : (char[]){ *t, 0 }, f);
        fputc('\n', f);
        fprintf(f, "nosec %d %d\n", n.x + n.w / 2, n.y + n.h / 2);
        fprintf(f, "outtab %d %d\n", acct_tab(&c, 1).x + acct_tab(&c, 1).w / 2, acct_tab(&c, 1).y + acct_tab(&c, 1).h / 2);
        fprintf(f, "card tab=%d err=%d looking=%d kept=%d\n", a->f_tab, a->f_err[0] != 0, a->au.pid != 0, !a->f_pass[0] && kept_password(a) != NULL);
        for (int i = 0; i < acct_nbtn(a); i++) {
            int x, y, bw, bh;
            wlcard_button_rect(&c, i, acct_nbtn(a), &x, &y, &bw, &bh);
            fprintf(f, "abtn %d %d %d %d %d\n", i, x, y, bw, bh);
        }
    }
    if (a->prompt == P_ADD) {
        struct wlcard c;
        card_rect(a, &c, ADD_W, ADD_H);
        fprintf(f, "card tab=0 err=%d looking=%d gmail=%d\n", a->f_err[0] != 0, a->au.pid != 0, a->f_gmail);
        fprintf(f, "gmail %d %d\n", add_prov(&c, 0).x + add_prov(&c, 0).w / 2, add_prov(&c, 0).y + add_prov(&c, 0).h / 2);
        for (int i = 0; i < 3; i++) {
            int x, y, bw, bh;
            wlcard_button_rect(&c, i, 3, &x, &y, &bw, &bh);
            fprintf(f, "abtn %d %d %d %d %d\n", i, x, y, bw, bh);
        }
    }
    if (a->prompt == P_COMPOSE) {
        struct cgeo g;
        compose_geo(a, &g);
        fprintf(f, "compose focus=%d sending=%d dirty=%d lines=%d\n", a->c_focus, a->sending, a->c_dirty, wlarea_lines(&a->c_body, g.text.w));
        fprintf(f, "cto %s\ncc %s\ncsubj %s\ncerr %s\n", a->c_to, a->c_cc, a->c_subj, a->c_err);
        for (int i = 0; i < 4 && !a->c_pick; i++) {
            int x, y, bw, bh;
            wlcard_button_rect(&g.c, i, 4, &x, &y, &bw, &bh);
            fprintf(f, "cbtn %d %d %d %d %d\n", i, x, y, bw, bh);
        }
        for (int i = 0; i < a->c_natt; i++) {
            struct box b = catt_box(&g, i);
            fprintf(f, "catt %d %d %d %d %d len=%zu name=%s\n", i, b.x, b.y, b.w, b.h, a->c_att[i].len, a->c_att[i].name);
        }
        if (a->c_pick) {
            struct pgeo p;
            pick_geo(a, &p);
            fprintf(f, "cpick %s\n", a->pick_path);
            wlpicker_dump(f, &a->pk, pick_base(), a->pick_path, p.field.x, p.ly, p.field.w, p.rows, 0);
            for (int i = 0; i < 2; i++) {
                int x, y, bw, bh;
                wlcard_button_rect(&p.c, i, 2, &x, &y, &bw, &bh);
                fprintf(f, "abtn2 %d %d %d %d %d\n", i, x, y, bw, bh);
            }
        }
        const char *t = wlarea_text(&a->c_body);
        fputs("cbody ", f);
        for (; *t; t++)
            fputs(*t == '\n' ? "\\n" : *t == '\\' ? "\\\\" : (char[]){ *t, 0 }, f);
        fputc('\n', f);
    }
    fclose(f);
    rename(tmp, g_dump);
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    wlwin_fill(w, 0, 0, w->bw, w->bh, lm_theme.background);
    struct lay L;
    layout(a, &L);
    paint_folders(a, &L);
    paint_list(a, &L);
    paint_reading(a, &L);
    if (a->split_hover >= 0 || a->split_grab >= 0) {            /* the gap that can be dragged */
        int k = a->split_grab >= 0 ? a->split_grab : a->split_hover;
        int gx = (k == 0 ? L.fx + L.fw : L.lx + L.lw) + PAD / 2 - 1;
        wlwin_fill(w, gx, L.y0 + 6, 2, L.y1 - L.y0 - 12, a->split_grab >= 0 ? lm_theme.accent : lm_mix_rgb(lm_theme.background, lm_theme.accent, 0.5));
    }
    if (a->amenu)
        paint_amenu(a, &L);
    if (a->msg[0] && now_ms() - a->msg_ms < 4000) {
        int tw = lm_font_text_width(a->msg) + 28, x = WLRAIL_W + (w->bw - WLRAIL_W - tw) / 2, y = w->bh - STAT_H - LM_FONT_H - 26;
        wlwin_round_fill(w, x, y, tw, LM_FONT_H + 12, (LM_FONT_H + 12) / 2, lm_theme.bar_deep);
        wlwin_text(w, x + 14, y + 6, a->msg, 1, lm_theme.bar_text_bright, 0);
    }
    stat_line(a);
    struct wlrail R;
    rails(a, &R);
    wlrail_paint(w, &R, &a->ran, a->rail_hover, now_ms(), lm_theme.bar, lm_theme.bar, lm_theme.accent, lm_theme.text);
    if (a->prompt == P_ACCOUNT)
        paint_account(a);
    else if (a->prompt == P_HELP)
        paint_help(a);
    else if (a->prompt == P_CONFIRM)
        paint_confirm(a);
    else if (a->prompt == P_COMPOSE)
        paint_compose(a);
    else if (a->prompt == P_ADD)
        paint_add(a);
    write_dump(a, &L);
}

/* ================================================================ input ================================================================ */

static void save_attachment(struct app *a, int i)
{
    if (!a->have_cur || i < 0 || i >= a->cur.npart)
        return;
    const struct mm_part *p = &a->cur.part[i];
    const char *home = getenv("HOME");
    char dir[PATH_MAX], name[220];
    const char *dl = getenv("XDG_DOWNLOAD_DIR");
    if (dl && *dl)
        snprintf(dir, sizeof(dir), "%s", dl);
    else
        snprintf(dir, sizeof(dir), "%s/Downloads", home ? home : ".");
    mkdir(dir, 0755);
    snprintf(name, sizeof(name), "%s", p->name[0] ? p->name : "attachment");
    for (char *s = name; *s; s++)
        if (*s == '/' || *s == '\\' || (unsigned char)*s < 0x20)
            *s = '_';
    char *base = name;
    while (*base == '.')
        base++;
    if (!*base)
        base = (char *)"attachment";
    char path[PATH_MAX];
    int fd = -1;
    for (int k = 0; k < 100 && fd < 0; k++) {                   /* never over a file that is there */
        if (k == 0)
            snprintf(path, sizeof(path), "%.1500s/%.220s", dir, base);
        else {
            const char *dot = strrchr(base, '.');
            snprintf(path, sizeof(path), "%.1500s/%.*s (%d)%.20s", dir, (int)LM_MIN(dot ? dot - base : (long)strlen(base), 180), base, k, dot ? dot : "");
        }
        fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (fd < 0 && errno != EEXIST)
            break;
    }
    if (fd < 0) {
        say(a, "Could not save: %s", strerror(errno));
        return;
    }
    size_t off = 0;
    while (off < p->len) {
        ssize_t n = write(fd, p->data + off, p->len - off);
        if (n <= 0)
            break;
        off += (size_t)n;
    }
    close(fd);
    if (off == p->len)
        say(a, "Saved %s", path);
    else
        say(a, "Could not save the whole file");
}

static void passcmd_start(struct app *a);

static void compose_open(struct app *a, int mode);

/* A link of the page: a web address opens in the browser, an e-mail address in the writing card. */
static void open_link(struct app *a, const char *url)
{
    if (!strncasecmp(url, "mailto:", 7)) {
        char to[400];
        snprintf(to, sizeof(to), "%.*s", (int)strcspn(url + 7, "?"), url + 7);
        compose_open(a, 0);
        if (a->prompt == P_COMPOSE) {
            snprintf(a->c_to, sizeof(a->c_to), "%s", to);
            wltext_end(a->c_to);
            a->c_focus = 2;
        }
        return;
    }
    if (strncasecmp(url, "http://", 7) && strncasecmp(url, "https://", 8))
        return;
    pid_t pid = fork();                                         /* (twice: the browser is not this program's child) */
    if (pid == 0) {
        if (fork() == 0) {
            const char *prog = getenv("MELLAGUI_XDG_OPEN");
            if (!prog || !*prog)
                prog = "xdg-open";
            setsid();
            execlp(prog, prog, url, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
    say(a, "Opened %.180s", url);
}

/* The link under the pointer, NULL when there is none. */
static const char *link_under(const struct app *a)
{
    if (!page_shown(a) || !a->hbody.w || !in_box(a->hbody, a->px, a->py))
        return NULL;
    return mh_link(&a->mh, (int)a->px - a->hbody.x, (int)a->py - a->hbody.y + a->btop);
}

static void toggle_page(struct app *a)
{
    if (a->have_cur && a->mh.doc) {
        a->as_text = !a->as_text;
        a->btop = 0;
        a->link_hover[0] = 0;
        a->win.redraw = true;
    }
}

static void press_button(struct app *a, int b)
{
    switch (b) {
    case B_REFRESH:
        if (a->phase == PH_FAILED && a->cf.host[0] && a->cf.pass_cmd[0]) {
            passcmd_start(a);                                   /* the password comes from its command again */
        } else if (a->phase == PH_FAILED && a->cf.host[0] && a->pass_file && pass_load(a, a->f_pass, sizeof(a->f_pass))) {
            start_connect(a);
        } else if (a->phase == PH_FAILED || a->phase == PH_NEW) {
            if (a->nacct)
                open_account_card(a, !a->cf.host[0]);
            else
                new_account_card(a);
        } else {
            look_for_mail(a, true);
        }
        break;
    case B_NEW:
        compose_open(a, 0);
        break;
    case B_REPLY:
        compose_open(a, (a->win.mods & LM_MOD_SHIFT) ? 2 : 1);
        break;
    case B_FORWARD:
        compose_open(a, 3);
        break;
    case B_DELETE:
        delete_message(a, false);
        break;
    case B_READ:
        if (a->msel >= 0 && a->msel < a->nms)
            set_flag(a, a->msel, IMAP_SEEN, !(a->ms[a->msel].flags & IMAP_SEEN));
        break;
    case B_STAR:
        if (a->msel >= 0 && a->msel < a->nms)
            set_flag(a, a->msel, IMAP_FLAGGED, !(a->ms[a->msel].flags & IMAP_FLAGGED));
        break;
    case B_ACCOUNT:
        if (a->nacct)
            open_account_card(a, true);
        else
            new_account_card(a);
        break;
    case B_HELP:
        wlhelp_open(&a->help);
        a->prompt = P_HELP;
        break;
    }
    a->win.redraw = true;
}

static int folder_at(const struct app *a, const struct lay *L, double x, double y)
{
    if (x < L->fx || x >= L->fx + L->fw || y < L->y0 + HEAD_H || y >= L->y1)
        return -1;
    int i = a->ftop + ((int)y - L->y0 - HEAD_H) / FROW_H;
    return i >= 0 && i < a->nfo ? i : -1;
}

/* A row of the message list (index into ms; a->nms = the "Load older" row), -1 none. */
static int msg_at(const struct app *a, const struct lay *L, double x, double y)
{
    if (x < L->lx || x >= L->lx + L->lw - 2 || y < L->y0 + HEAD_H || y >= L->y1)
        return -1;
    int i = a->mtop + ((int)y - L->y0 - HEAD_H) / ROW_H;
    if (i == a->nms && a->lo_seq > 1)
        return i;
    return i >= 0 && i < a->nms ? i : -1;
}

static void load_older(struct app *a)
{
    if (a->loading || a->lo_seq <= 1)
        return;
    fetch_range(a, a->lo_seq - PAGE_MSGS, a->lo_seq - 1);
}

static bool sbar_event(struct app *a, struct wlsbar *sb, int *top, int *grab, uint32_t op, const union lm_arg *args)
{
    if (op == LM_WL_POINTER_EVT_MOTION && *grab >= 0) {
        *top = wlsbar_drag(sb, a->py, *grab);
        a->win.redraw = true;
        return true;
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1)
        *grab = -1;
    if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u == 1 && args[2].u == 272) {
        int t = 0, r = wlsbar_press(sb, a->px, a->py, &t, grab);
        if (r) {
            if (r == 2) {
                *top = t;
                *grab = -1;
            }
            a->win.redraw = true;
            return true;
        }
    }
    return false;
}

static void card_pointer(struct app *a, struct wlcard *c, int nbtn, int *hover, int *down, uint32_t op, const union lm_arg *args, int *k_out, bool *clicked)
{
    (void)args;
    int k = wlcard_button_at(c, nbtn, (int)a->px, (int)a->py);
    *k_out = k;
    *clicked = false;
    if (op != LM_WL_POINTER_EVT_BUTTON) {
        if (!wlcard_drag_motion(&a->win, c, a->px, a->py))
            *hover = k;
        return;
    }
    if (args[2].u != 272)
        return;
    if (args[3].u == 1) {
        if (k >= 0)
            *down = k;
        return;
    }
    wlcard_drag_release(&a->win);
    *clicked = *down >= 0 && *down == k;
}

static void account_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    card_rect(a, &c, 520, 500);
    a->win.redraw = true;
    if (op == LM_WL_POINTER_EVT_AXIS && a->f_tab == 2) {
        struct box b = acct_sigbox(&c);
        if (args[1].u == 0)
            wlarea_wheel(&a->f_sig, lm_fixed_to_double(args[2].f) > 0 ? 3 : -3, b.w - 16, (b.h - 12) / (LM_FONT_H + 4));
        return;
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && args[3].u == 1) {
        a->f_err[0] = 0;
        for (int t = 0; t < 3; t++)
            if (in_box(acct_tab(&c, t), a->px, a->py)) {
                a->f_tab = t;
                a->f_focus = 0;
                if (t < 2)
                    wltext_end(acct_buf(a, a->f_focus, NULL));
                return;
            }
        if (a->f_tab == 2) {
            struct box b = acct_sigbox(&c);
            if (in_box(b, a->px, a->py)) {
                wlarea_click(&a->f_sig, (int)(a->px - b.x - 8), (int)(a->py - b.y - 6), b.w - 16);
                return;
            }
        }
        for (int f = 0; f < 4 && a->f_tab < 2; f++) {
            struct box b = acct_field(&c, f);
            if (in_box(b, a->px, a->py)) {
                a->f_focus = f;
                a->f_rm_ask = false;
                if (a->f_tab == 0 && f == 1)
                    wltext_click_secret(a->f_pass, (int)(a->px - b.x - 8), false);
                else
                    wltext_click(acct_buf(a, f, NULL), (int)(a->px - b.x - 8), false);
                return;
            }
        }
        for (int s = 0; s < 3 && a->f_tab < 2; s++)
            if (in_box(acct_sec(&c, s), a->px, a->py)) {
                if (a->f_tab == 0)
                    a->f_sec = s;
                else
                    a->f_ssec = s;
                return;
            }
        if (a->f_tab < 2 && in_box(acct_check(&c), a->px, a->py)) {
            if (a->f_tab == 0)
                a->f_remember = !a->f_remember;
            else
                a->f_sent = !(a->f_sent >= 0 ? a->f_sent : sent_default(a->f_host));
            a->f_focus = 4;
            return;
        }
        if (wlcard_button_at(&c, acct_nbtn(a), (int)a->px, (int)a->py) < 0 && wlcard_drag_press(&a->win, &c, a->px, a->py))
            return;
    }
    int k;
    bool clicked;
    int hv = a->f_hover;
    card_pointer(a, &c, acct_nbtn(a), &hv, &a->f_down, op, args, &k, &clicked);
    if (op != LM_WL_POINTER_EVT_BUTTON) {
        a->f_hover = k >= 0 ? k : -1;
        for (int s = 0; s < 3; s++)
            if (in_box(acct_sec(&c, s), a->px, a->py))
                a->f_hover = 10 + s;
        for (int t = 0; t < 3; t++)
            if (in_box(acct_tab(&c, t), a->px, a->py))
                a->f_hover = 20 + t;
    }
    if (clicked) {
        int act = acct_action(a, k);
        if (act == 2) {
            account_connect(a);
        } else if (act == 0) {
            if (a->f_rm_ask)
                account_remove(a);
            else
                a->f_rm_ask = true;
        } else {
            a->prompt = P_NONE;
        }
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1)
        a->f_down = -1;
}

/* "Add": the address must be a whole one (a Gmail name gets its ending), then the servers are looked for. */
static void add_go(struct app *a)
{
    if (a->au.pid)
        return;
    if (a->f_gmail && a->f_user[0] && !strchr(a->f_user, '@') && strlen(a->f_user) + 11 < sizeof(a->f_user))
        strcat(a->f_user, "@gmail.com");
    const char *at = strchr(a->f_user, '@');
    if (!at || at == a->f_user || !strchr(at, '.')) {
        a->f_focus = 0;
        snprintf(a->f_err, sizeof(a->f_err), "Type your whole e-mail address");
        return;
    }
    wltext_end(a->f_user);
    a->f_host[0] = 0;                                           /* (this card always looks) */
    account_connect(a);
}

static void add_by_hand(struct app *a)
{
    mailauto_cancel(&a->au);
    a->f_err[0] = 0;
    a->f_tab = 0;
    a->f_focus = a->f_user[0] ? 2 : 0;
    a->prompt = P_ACCOUNT;
}

static void add_provider(struct app *a, bool gmail)
{
    mailauto_cancel(&a->au);
    a->f_gmail = gmail;
    a->f_err[0] = 0;
    a->f_focus = 0;
}

static void add_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    card_rect(a, &c, ADD_W, ADD_H);
    a->win.redraw = true;
    if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && args[3].u == 1) {
        for (int k = 0; k < 2; k++)
            if (in_box(add_prov(&c, k), a->px, a->py)) {
                add_provider(a, k == 0);
                return;
            }
        for (int k = 0; k < 2; k++) {
            struct box b = add_field(&c, k);
            if (in_box(b, a->px, a->py)) {
                a->f_focus = k;
                if (k)
                    wltext_click_secret(a->f_pass, (int)(a->px - b.x - 8), false);
                else
                    wltext_click(a->f_user, (int)(a->px - b.x - 8), false);
                return;
            }
        }
        if (in_box(add_check(&c), a->px, a->py)) {
            a->f_remember = !a->f_remember;
            a->f_focus = 2;
            return;
        }
        if (wlcard_button_at(&c, 3, (int)a->px, (int)a->py) < 0 && wlcard_drag_press(&a->win, &c, a->px, a->py))
            return;
    }
    int k;
    bool clicked;
    int hv = a->f_hover;
    card_pointer(a, &c, 3, &hv, &a->f_down, op, args, &k, &clicked);
    if (op != LM_WL_POINTER_EVT_BUTTON) {
        a->f_hover = k >= 0 ? k : -1;
        for (int p = 0; p < 2; p++)
            if (in_box(add_prov(&c, p), a->px, a->py))
                a->f_hover = 20 + p;
    }
    if (clicked) {
        if (k == 2) {
            add_go(a);
        } else if (k == 0) {
            add_by_hand(a);
        } else {
            mailauto_cancel(&a->au);
            a->prompt = P_NONE;
        }
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1)
        a->f_down = -1;
}

static void add_key(struct app *a, uint32_t ks)
{
    if (ks == LM_KS_Escape) {
        mailauto_cancel(&a->au);
        a->prompt = P_NONE;
        return;
    }
    if (a->au.pid)
        return;                                                 /* (the looking: only Escape) */
    a->f_err[0] = 0;
    if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
        add_go(a);
    else if (ks == LM_KS_Page_Up || ks == LM_KS_Page_Down)
        add_provider(a, !a->f_gmail);
    else if (ks == LM_KS_Tab || ks == LM_KS_Down)
        a->f_focus = (a->f_focus + 1) % 3;
    else if (ks == LM_KS_Up)
        a->f_focus = (a->f_focus + 2) % 3;
    else if (a->f_focus == 2) {
        if (ks == ' ')
            a->f_remember = !a->f_remember;
    } else if (a->f_focus == 0) {
        wltext_edit(&a->clip, a->f_user, sizeof(a->f_user), ks, a->win.mods);
    } else {
        wltext_edit(&a->clip, a->f_pass, sizeof(a->f_pass), ks, a->win.mods);
    }
}

static void simple_card_pointer(struct app *a, uint32_t op, const union lm_arg *args, int w, int h, int nbtn, int *hover, int *down, void (*act)(struct app *, int))
{
    struct wlcard c;
    card_rect(a, &c, w, h);
    a->win.redraw = true;
    if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && args[3].u == 1 && wlcard_button_at(&c, nbtn, (int)a->px, (int)a->py) < 0 &&
        wlcard_drag_press(&a->win, &c, a->px, a->py))
        return;
    int k;
    bool clicked;
    card_pointer(a, &c, nbtn, hover, down, op, args, &k, &clicked);
    if (clicked)
        act(a, k);
    if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1)
        *down = -1;
}

static void confirm_act(struct app *a, int k)
{
    a->prompt = P_NONE;
    if (k == 1)
        delete_message(a, true);
}

static void picker_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct pgeo g;
    pick_geo(a, &g);
    a->win.redraw = true;
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u == 0)
            wlpicker_wheel(&a->pk, lm_fixed_to_double(args[2].f) > 0 ? 1 : -1);
        return;
    }
    if (op == LM_WL_POINTER_EVT_MOTION) {
        if (wlcard_drag_motion(&a->win, &g.c, a->px, a->py))
            return;
        wlpicker_motion(&a->pk, pick_base(), a->pick_path, g.ly, g.rows, a->py);
        a->c_hover = wlcard_button_at(&g.c, 2, (int)a->px, (int)a->py);
        return;
    }
    if (args[2].u != 272)
        return;
    int k = wlcard_button_at(&g.c, 2, (int)a->px, (int)a->py);
    if (args[3].u != 1) {
        wlpicker_release(&a->pk);
        wlcard_drag_release(&a->win);
        int was = a->c_down;
        a->c_down = -1;
        if (was >= 0 && was == k) {
            if (k == 0)
                a->c_pick = false;
            else
                pick_take(a);
        }
        return;
    }
    if (k >= 0) {
        a->c_down = k;
    } else if (in_box(g.field, a->px, a->py)) {
        wltext_click(a->pick_path, (int)(a->px - g.field.x - 8), false);
    } else if ((a->win.mods & (LM_MOD_CTRL | LM_MOD_SHIFT)) && wlpicker_inside(g.field.x, g.ly, g.field.w, g.rows, a->px, a->py)) {
        wlpicker_mark_click(&a->pk, pick_base(), a->pick_path, g.field.x, g.ly, g.field.w, g.rows, a->px, a->py, (a->win.mods & LM_MOD_SHIFT) != 0);
    } else if (wlpicker_press(&a->pk, pick_base(), a->pick_path, sizeof(a->pick_path), g.field.x, g.ly, g.field.w, g.rows, a->px, a->py, args[1].u,
                              (uint32_t)lm_metrics.double_click_ms) == WLPICKER_OPEN) {
        pick_take(a);
    } else {
        wlcard_drag_press(&a->win, &g.c, a->px, a->py);
    }
}

static void picker_key(struct app *a, uint32_t ks)
{
    struct pgeo g;
    pick_geo(a, &g);
    if (ks == LM_KS_Escape) {
        a->c_pick = false;
        return;
    }
    if ((a->win.mods & LM_MOD_SHIFT) && wlpicker_extend(&a->pk, pick_base(), a->pick_path, g.rows, ks) != WLPICKER_NOTHING)
        return;
    int r = wlpicker_key(&a->pk, pick_base(), a->pick_path, sizeof(a->pick_path), g.rows, ks);
    if (r == WLPICKER_OPEN || (r == WLPICKER_NOTHING && (ks == LM_KS_Return || ks == LM_KS_KP_Enter))) {
        pick_take(a);
    } else if (r == WLPICKER_NOTHING) {
        wltext_edit(&a->clip, a->pick_path, sizeof(a->pick_path), ks, a->win.mods);
        if (ks != LM_KS_Left && ks != LM_KS_Right && ks != LM_KS_Home && ks != LM_KS_End)
            wlpicker_typed(&a->pk);
    }
}

static void compose_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    if (a->c_pick)
        return picker_pointer(a, op, args);
    struct cgeo g;
    compose_geo(a, &g);
    a->win.redraw = true;
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u == 0)
            wlarea_wheel(&a->c_body, lm_fixed_to_double(args[2].f) > 0 ? 3 : -3, g.text.w, g.vis);
        return;
    }
    struct wlsbar sb = { g.body.x + g.body.w - wlsbar_w() - 3, g.body.y + 3, wlsbar_w(), g.body.h - 6, wlarea_lines(&a->c_body, g.text.w), g.vis, a->c_body.top };
    if (sbar_event(a, &sb, &a->c_body.top, &a->c_grab, op, args))
        return;
    bool press = op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && args[3].u == 1;
    if (press && !a->sending && !a->saving) {
        for (int i = 0; i < a->c_natt; i++) {
            struct box b = catt_box(&g, i);
            if (in_box(b, a->px, a->py) && a->px >= b.x + b.w - 26) {
                free(a->c_att[i].data);
                memmove(&a->c_att[i], &a->c_att[i + 1], sizeof(a->c_att[0]) * (size_t)(a->c_natt - i - 1));
                a->c_natt--;
                a->c_dirty = true;
                return;
            }
        }
        for (int k = 0; k < 3; k++)
            if (in_box(g.f[k], a->px, a->py)) {
                a->c_focus = k;
                wltext_click(c_buf(a, k), (int)(a->px - g.f[k].x - 8), false);
                return;
            }
        if (in_box(g.body, a->px, a->py)) {
            a->c_focus = 3;
            wlarea_click(&a->c_body, (int)(a->px - g.text.x), (int)(a->py - g.text.y), g.text.w);
            return;
        }
    }
    if (press && wlcard_button_at(&g.c, 4, (int)a->px, (int)a->py) < 0 && wlcard_drag_press(&a->win, &g.c, a->px, a->py))
        return;
    int k;
    bool clicked;
    int hv = a->c_hover;
    card_pointer(a, &g.c, 4, &hv, &a->c_down, op, args, &k, &clicked);
    if (op != LM_WL_POINTER_EVT_BUTTON)
        a->c_hover = k;
    if (clicked) {
        if (k == 0)
            pick_open(a);
        else if (k == 1)
            compose_save_draft(a);
        else if (k == 2)
            compose_cancel(a);
        else
            compose_send(a);
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1)
        a->c_down = -1;
}

static void help_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    help_rect(a, &c);
    a->win.redraw = true;
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u == 0)
            wlhelp_scroll(&a->help, &c, lm_fixed_to_double(args[2].f) > 0 ? WLHELP_LH * 3 : -WLHELP_LH * 3);
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON) {
        if (wlcard_drag_motion(&a->win, &c, a->px, a->py))
            return;
        wlhelp_motion(&a->help, &c, a->px, a->py);
        a->help_hover = wlcard_button_at(&c, 1, (int)a->px, (int)a->py);
        return;
    }
    if (args[2].u != 272)
        return;
    int k = wlcard_button_at(&c, 1, (int)a->px, (int)a->py);
    if (args[3].u == 1) {
        if (k >= 0)
            a->help_down = k;
        else if (!wlcard_drag_press(&a->win, &c, a->px, a->py) && !wlhelp_press(&a->help, &c, a->px, a->py) && !wlcard_has(&c, (int)a->px, (int)a->py))
            a->prompt = P_NONE;
        return;
    }
    wlcard_drag_release(&a->win);
    if (a->help_down < 0)
        wlhelp_release(&a->help, &c, a->px, a->py);
    else if (a->help_down == k)
        a->prompt = P_NONE;
    a->help.grab = -1;
    a->help_down = -1;
}

static void pointer_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op == LM_WL_POINTER_EVT_ENTER) {
        a->px = lm_fixed_to_double(args[2].f);
        a->py = lm_fixed_to_double(args[3].f);
        a->has_pointer = true;
        w->redraw = true;
        return;
    }
    if (op == LM_WL_POINTER_EVT_LEAVE) {
        a->rail_hover = a->hover = a->split_hover = -1;
        a->has_pointer = false;
        wlrail_release(&a->ran);
        w->redraw = true;
        return;
    }
    if (op == LM_WL_POINTER_EVT_MOTION) {
        a->px = lm_fixed_to_double(args[1].f);
        a->py = lm_fixed_to_double(args[2].f);
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1)
        wlrail_release(&a->ran);
    if (a->prompt == P_HELP)
        return help_pointer(a, op, args);
    if (a->prompt == P_ACCOUNT)
        return account_pointer(a, op, args);
    if (a->prompt == P_COMPOSE)
        return compose_pointer(a, op, args);
    if (a->prompt == P_ADD)
        return add_pointer(a, op, args);
    if (a->prompt == P_CONFIRM)
        return simple_card_pointer(a, op, args, 440, 190, 2, &a->ask_hover, &a->ask_down, confirm_act);
    struct lay L;
    layout(a, &L);
    if (a->amenu) {                                             /* the list of accounts: a choice, or any other click closes it */
        if (op == LM_WL_POINTER_EVT_MOTION) {
            int h = amenu_at(a, &L, a->px, a->py);
            if (h != a->amenu_hover) {
                a->amenu_hover = h;
                w->redraw = true;
            }
            return;
        }
        if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u == 1 && args[2].u == 272) {
            int i = amenu_at(a, &L, a->px, a->py);
            bool on_head = a->px >= L.fx && a->px < L.fx + L.fw && a->py >= L.y0 && a->py < L.y0 + HEAD_H;
            a->amenu = false;
            w->redraw = true;
            if (i >= 0 && i < a->nacct)
                switch_account(a, i);
            else if (i == a->nacct)
                new_account_card(a);
            else if (!on_head)
                goto pass_on;                                   /* (a click elsewhere also does what it would have done) */
            return;
        }
        if (op == LM_WL_POINTER_EVT_AXIS)
            return;
    }
pass_on:
    if (a->split_grab >= 0) {                                   /* dragging a gap */
        if (op == LM_WL_POINTER_EVT_MOTION) {
            int nw = a->split_w0 + (int)(a->px - a->split_x0);
            if (a->split_grab == 0)
                a->fw = LM_MAX(100, LM_MIN(nw, 420));
            else
                a->lw = LM_MAX(200, LM_MIN(nw, 800));
            w->redraw = true;
        } else if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1) {
            a->split_grab = -1;
            conf_save(a);
            w->redraw = true;
        }
        return;
    }
    if (op == LM_WL_POINTER_EVT_MOTION) {
        int sh = split_at(&L, a->px, a->py);
        if (sh != a->split_hover) {
            a->split_hover = sh;
            w->redraw = true;
        }
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && args[3].u == 1 && a->lsb_grab < 0 && a->fsb_grab < 0 && a->bsb_grab < 0) {
        int sh = split_at(&L, a->px, a->py);
        struct wlsbar t;
        sbar_list(a, &L, &t);
        bool on_bar = in_box((struct box){ t.x, t.y, t.w, t.h }, a->px, a->py);
        sbar_fold(a, &L, &t);
        on_bar = on_bar || in_box((struct box){ t.x, t.y, t.w, t.h }, a->px, a->py);
        if (sh >= 0 && !on_bar) {
            a->split_grab = sh;
            a->split_x0 = (int)a->px;
            a->split_w0 = sh == 0 ? L.fw : L.lw;
            return;
        }
    }
    struct wlsbar sb;
    sbar_list(a, &L, &sb);
    if (sbar_event(a, &sb, &a->mtop, &a->lsb_grab, op, args))
        return;
    sbar_fold(a, &L, &sb);
    if (sbar_event(a, &sb, &a->ftop, &a->fsb_grab, op, args))
        return;
    sbar_body(a, &L, &sb);
    if (sbar_event(a, &sb, &a->btop, &a->bsb_grab, op, args))
        return;
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u != 0)
            return;
        int d = lm_fixed_to_double(args[2].f) > 0 ? 1 : -1;
        if (a->px >= L.rx)
            a->btop = LM_MAX(0, a->btop + d * 3 * (LM_FONT_H + 4));
        else if (a->px >= L.lx)
            a->mtop = LM_MAX(0, a->mtop + d * 2);
        else if (a->px >= L.fx)
            a->ftop = LM_MAX(0, a->ftop + d);
        w->redraw = true;
        return;
    }
    struct wlrail R;
    rails(a, &R);
    if (op == LM_WL_POINTER_EVT_MOTION) {
        a->rail_hover = wlrail_at(&R, a->px, a->py);
        int h = -1, f = folder_at(a, &L, a->px, a->py), m = msg_at(a, &L, a->px, a->py);
        if (f >= 0)
            h = f;
        else if (m >= 0)
            h = 10000 + m;
        else
            for (int i = 0; i < a->natt; i++)
                if (in_box(a->attbox[i], a->px, a->py))
                    h = 20000 + i;
        if (a->editbox.w && in_box(a->editbox, a->px, a->py))
            h = 30000;
        if (a->hbtn.w && in_box(a->hbtn, a->px, a->py))
            h = 30001;
        if (a->pbtn.w && in_box(a->pbtn, a->px, a->py))
            h = 30002;
        const char *url = link_under(a);
        snprintf(a->link_hover, sizeof(a->link_hover), "%s", url ? url : "");
        a->hover = h;
        w->redraw = true;
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON || args[2].u != 272 || args[3].u != 1)
        return;
    int bi = wlrail_at(&R, a->px, a->py);
    if (bi >= 0) {
        wlrail_press(&a->ran, bi, now_ms());
        press_button(a, bi);
        return;
    }
    if (a->px >= L.fx && a->px < L.fx + L.fw && a->py >= L.y0 && a->py < L.y0 + HEAD_H) {      /* the header: the list of accounts */
        a->amenu = true;
        a->amenu_hover = -1;
        w->redraw = true;
        return;
    }
    int f = folder_at(a, &L, a->px, a->py);
    if (f >= 0) {
        select_folder(a, f);
        return;
    }
    int m = msg_at(a, &L, a->px, a->py);
    if (m == a->nms && a->lo_seq > 1) {
        load_older(a);
        return;
    }
    if (m >= 0) {
        open_message(a, m);
        return;
    }
    for (int i = 0; i < a->natt; i++)
        if (in_box(a->attbox[i], a->px, a->py))
            save_attachment(a, a->attpart[i]);
    if (a->editbox.w && in_box(a->editbox, a->px, a->py))
        compose_open(a, 4);
    else if (a->hbtn.w && in_box(a->hbtn, a->px, a->py))
        toggle_page(a);
    else if (a->pbtn.w && in_box(a->pbtn, a->px, a->py))
        mh_load(&a->mh);
    else if (link_under(a))
        open_link(a, link_under(a));
}

static void account_key(struct app *a, uint32_t ks)
{
    a->f_rm_ask = false;
    if (a->au.pid && ks != LM_KS_Escape)
        return;                                                 /* (the looking: only Escape) */
    a->f_err[0] = 0;
    bool paging = ks == LM_KS_Page_Up || ks == LM_KS_Page_Down || ((ks == LM_KS_Tab || ks == 0xfe20) && (a->win.mods & LM_MOD_CTRL));
    if (a->f_tab == 2 && ks != LM_KS_Escape && !paging) {           /* the signature takes everything else, Enter too */
        struct wlcard c;
        card_rect(a, &c, 520, 500);
        struct box b = acct_sigbox(&c);
        a->f_sig.max = SIG_MAX;
        wlarea_key(&a->f_sig, &a->clip, ks, a->win.mods, b.w - 16, (b.h - 12) / (LM_FONT_H + 4));
        return;
    }
    if (ks == LM_KS_Escape)
        a->prompt = P_NONE;
    else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
        account_connect(a);
    else if (ks == LM_KS_Page_Up || ks == LM_KS_Page_Down || ((ks == LM_KS_Tab || ks == 0xfe20) && (a->win.mods & LM_MOD_CTRL))) {
        a->f_tab = (a->f_tab + (ks == LM_KS_Page_Up || ks == 0xfe20 || (a->win.mods & LM_MOD_SHIFT) ? 2 : 1)) % 3;
        a->f_focus = 0;
        if (a->f_tab < 2)
            wltext_end(acct_buf(a, a->f_focus, NULL));
    } else if (ks == LM_KS_Tab || ks == LM_KS_Down)
        a->f_focus = (a->f_focus + 1) % 5;
    else if (ks == LM_KS_Up)
        a->f_focus = (a->f_focus + 4) % 5;
    else if (a->f_focus == 4) {
        if (ks == ' ') {
            if (a->f_tab == 0)
                a->f_remember = !a->f_remember;
            else
                a->f_sent = !(a->f_sent >= 0 ? a->f_sent : sent_default(a->f_host));
        }
    } else {
        size_t max;
        char *b = acct_buf(a, a->f_focus, &max);
        wltext_edit(&a->clip, b, max, ks, a->win.mods);
    }
}static void compose_key(struct app *a, uint32_t ks)
{
    bool ctrl = (a->win.mods & LM_MOD_CTRL) != 0, shift = (a->win.mods & LM_MOD_SHIFT) != 0;
    if (a->c_pick)
        return picker_key(a, ks);
    struct cgeo g;
    compose_geo(a, &g);
    if (ks == LM_KS_Escape) {
        compose_cancel(a);
        return;
    }
    if (a->sending || a->saving)
        return;
    a->c_esc = false;
    if (a->c_err[0])
        a->c_err[0] = 0;
    if (ctrl && (ks == LM_KS_Return || ks == LM_KS_KP_Enter)) {
        compose_send(a);
        return;
    }
    if (ctrl && (ks == 's' || ks == 'S')) {
        compose_save_draft(a);
        return;
    }
    if (ctrl && (ks == 'o' || ks == 'O')) {
        pick_open(a);
        return;
    }
    if (ks == LM_KS_Tab || ks == 0xfe20) {                      /* (Shift+Tab is ISO_Left_Tab on some maps) */
        a->c_focus = (a->c_focus + (shift || ks == 0xfe20 ? 3 : 1)) % 4;
        return;
    }
    if (a->c_focus == 3) {
        if (wlarea_key(&a->c_body, &a->clip, ks, a->win.mods, g.text.w, g.vis) && ks != LM_KS_Left && ks != LM_KS_Right && ks != LM_KS_Up && ks != LM_KS_Down)
            a->c_dirty = true;
        return;
    }
    if (ks == LM_KS_Return || ks == LM_KS_KP_Enter || ks == LM_KS_Down) {
        a->c_focus++;
        return;
    }
    if (ks == LM_KS_Up) {
        if (a->c_focus > 0)
            a->c_focus--;
        return;
    }
    if (wltext_edit(&a->clip, c_buf(a, a->c_focus), c_max(a->c_focus), ks, a->win.mods) && ks != LM_KS_Left && ks != LM_KS_Right && ks != LM_KS_Home && ks != LM_KS_End)
        a->c_dirty = true;
}

/* Closing the window with a message that was typed into and is nowhere yet asks first, once. */
static bool may_close(struct wlwin *w)
{
    struct app *a = w->data;
    if (a->prompt != P_COMPOSE || (!a->c_dirty && !a->sending) || a->c_esc)
        return true;
    a->c_pick = false;
    a->c_esc = true;
    snprintf(a->c_err, sizeof(a->c_err), "Not sent. \"Save draft\" keeps it; close again to quit anyway.");
    w->redraw = true;
    return false;
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op != LM_WL_KEYBOARD_EVT_KEY || args[3].u == 0)
        return;
    uint32_t ks = lm_keymap_keysym(args[2].u, w->mods);
    char txt[8];
    int tl = lm_keysym_to_utf8(ks, txt);
    txt[tl > 0 ? tl : 0] = 0;
    char c = tl == 1 ? (char)(txt[0] >= 'A' && txt[0] <= 'Z' ? txt[0] + 32 : txt[0]) : 0;
    w->redraw = true;
    bool ctrl = (w->mods & LM_MOD_CTRL) != 0;
    if (ctrl && c == 'q') {
        if (may_close(w))
            w->running = false;
        return;
    }
    if (a->prompt == P_HELP) {
        struct wlcard hc;
        help_rect(a, &hc);
        if (ks == LM_KS_Escape || ks == LM_KS_F1 || ks == LM_KS_Return)
            a->prompt = P_NONE;
        else if (ks == LM_KS_Left || ks == LM_KS_Right)
            wlhelp_nav(&a->help, &hc, ks == LM_KS_Left ? WLHELP_LEFT : WLHELP_RIGHT, 0);
        else if (ks == LM_KS_Up || ks == LM_KS_Down)
            wlhelp_nav(&a->help, &hc, ks == LM_KS_Up ? WLHELP_UP : WLHELP_DOWN, 0);
        else if (ks == LM_KS_Page_Up || ks == LM_KS_Page_Down)
            wlhelp_nav(&a->help, &hc, ks == LM_KS_Page_Up ? WLHELP_PGUP : WLHELP_PGDN, 0);
        return;
    }
    if (a->prompt == P_ACCOUNT)
        return account_key(a, ks);
    if (a->prompt == P_COMPOSE)
        return compose_key(a, ks);
    if (a->prompt == P_ADD)
        return add_key(a, ks);
    if (a->prompt == P_CONFIRM) {
        if (ks == LM_KS_Escape)
            a->prompt = P_NONE;
        else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
            confirm_act(a, 1);
        return;
    }
    struct lay L;
    layout(a, &L);
    int page = L.y1 - body_top(a, &L);
    if (ks == LM_KS_Escape && a->amenu) {
        a->amenu = false;
        return;
    }
    if (ctrl && c >= '1' && c <= '9') {
        switch_account(a, c - '1');
        return;
    }
    if ((ks == LM_KS_Return || ks == LM_KS_KP_Enter) && a->editbox.w)
        compose_open(a, 4);
    else if (ks == LM_KS_Delete)
        delete_message(a, false);
    else if (ks == LM_KS_F1)
        press_button(a, B_HELP);
    else if (ks == LM_KS_F1 + 4)
        press_button(a, B_REFRESH);
    else if (ctrl && (ks == LM_KS_Up || ks == LM_KS_Down)) {
        int i = a->fsel + (ks == LM_KS_Up ? -1 : 1);
        while (i >= 0 && i < a->nfo && (a->fo[i].attr & IMAP_F_NOSELECT))
            i += ks == LM_KS_Up ? -1 : 1;
        select_folder(a, i);
    } else if (ks == LM_KS_Up || ks == LM_KS_Down)
        choose_next(a, ks == LM_KS_Up ? -1 : 1);
    else if (ks == LM_KS_Page_Down || ks == ' ')
        a->btop = LM_MAX(0, a->btop + page - 2 * (LM_FONT_H + 4));
    else if (ks == LM_KS_Page_Up)
        a->btop = LM_MAX(0, a->btop - page + 2 * (LM_FONT_H + 4));
    else if (ctrl && c == 'n')
        press_button(a, B_NEW);
    else if (!ctrl && c == 'r')
        press_button(a, B_REPLY);
    else if (!ctrl && c == 'f')
        press_button(a, B_FORWARD);
    else if (!ctrl && c == 'u')
        press_button(a, B_READ);
    else if (!ctrl && c == 's')
        press_button(a, B_STAR);
    else if (!ctrl && c == 'h')
        toggle_page(a);
    else if (!ctrl && c == 'i' && page_shown(a))
        mh_load(&a->mh);
}

static void global_event(struct wlwin *w, uint32_t name, const char *iface, uint32_t ver)
{
    struct app *a = w->data;
    wlclip_global(&a->clip, w, name, iface, ver);
}

/* ================================================================ main ================================================================ */

static int selftest(void)
{
    int bad = mm_selftest() + imap_selftest() + smtp_selftest() + mailauto_selftest() + hv_selftest();
    printf("mellagui-mail selftest %s\n", bad ? "FAILED" : "ok");
    return bad ? 1 : 0;
}

/* The password command's answer: the first line of what it printed. */
static void passcmd_poll(struct app *a)
{
    if (a->phase != PH_PASSCMD)
        return;
    for (;;) {
        if (a->pc_len >= sizeof(a->pc_buf) - 1)
            break;
        ssize_t r = read(a->pc_fd, a->pc_buf + a->pc_len, sizeof(a->pc_buf) - 1 - a->pc_len);
        if (r > 0) {
            a->pc_len += (size_t)r;
            continue;
        }
        if (r < 0 && (errno == EAGAIN || errno == EINTR))
            return;
        break;
    }
    close(a->pc_fd);
    int st;
    waitpid(a->pc_pid, &st, 0);
    a->pc_pid = 0;
    a->pc_buf[a->pc_len] = 0;
    a->pc_buf[strcspn(a->pc_buf, "\r\n")] = 0;
    if (!a->pc_buf[0]) {
        say(a, "The password command gave nothing");
        a->phase = PH_NEW;
        open_account_card(a, false);
    } else {
        snprintf(a->f_pass, sizeof(a->f_pass), "%.255s", a->pc_buf);
        start_connect(a);
    }
    explicit_bzero(a->pc_buf, sizeof(a->pc_buf));
}

static void watch_connection(struct app *a)
{
    if (a->phase != PH_CONNECTING && a->phase != PH_ONLINE)
        return;
    if (imap_pump(&a->im))
        a->win.redraw = true;
    if (a->im.state == IMAP_DEAD) {
        snprintf(a->fail, sizeof(a->fail), "%s", a->im.err[0] ? a->im.err : "The connection was lost");
        if (!a->did_ready)
            explicit_bzero(a->accts_pass[a->acur], sizeof(a->accts_pass[a->acur]));       /* (a refused one is not tried again) */
        imap_close(&a->im);
        a->phase = PH_FAILED;
        a->loading = a->loading_body = false;
        a->win.redraw = true;
        return;
    }
    if (a->im.state == IMAP_READY && !a->did_ready) {
        a->did_ready = true;
        a->phase = PH_ONLINE;
        if (a->pend_save) {
            if (pass_save(a, a->pend_pass))
                a->pass_file = true;
            else
                say(a, "The password could not be kept");
            a->pend_save = false;
        }
        explicit_bzero(a->pend_pass, sizeof(a->pend_pass));
        a->last_noop = now_ms();
        imap_cmd(&a->im, on_list, mkctx(a, 0, 0), "LIST \"\" \"*\"");
        a->win.redraw = true;
    }
    if (a->phase == PH_ONLINE && !imap_busy(&a->im) && now_ms() - a->last_noop > NOOP_MS)
        look_for_mail(a, false);
}

int main(int argc, char **argv)
{
    wlwin_hidpi();
    lm_theme_load_env();
    signal(SIGPIPE, SIG_IGN);
    int win_w = 1180, win_h = 720;
    for (int i = 1; i < argc; i++) {
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(argv[i], "--selftest"))
            return selftest();
        if (!strcmp(argv[i], "--size") && v && sscanf(v, "%dx%d", &win_w, &win_h) == 2 && win_w >= 500 && win_h >= 300) {
            i++;
        } else {
            fprintf(stderr, "usage: mellagui-mail [--size WxH] | --selftest\n");
            return 2;
        }
    }
    g_dump = getenv("MELLAGUI_MAIL_DUMP");
    signal(SIGCHLD, SIG_DFL);
    static struct app a;
    a.hover = a.rail_hover = -1;
    a.fsb_grab = a.lsb_grab = a.bsb_grab = -1;
    a.msel = a.fsel = -1;
    a.f_hover = a.f_down = a.help_hover = a.help_down = a.ask_hover = a.ask_down = -1;
    a.pc_fd = -1;
    a.amenu_hover = -1;
    a.c_grab = a.c_hover = a.c_down = a.split_grab = a.split_hover = -1;
    conf_path(&a);
    conf_read(&a);
    wlrail_init(&a.ran);
    wlhelp_init(&a.help, HELP, WLHELP_N(HELP));
    wlpicker_init(&a.pk, NULL);
    a.pk.multi = true;
    wlarea_init(&a.f_sig);
    a.f_sig.max = SIG_MAX;
    static const struct wlwin_ops ops = { .paint = paint, .pointer = pointer_event, .keyboard = keyboard_event, .global = global_event, .close = may_close };
    if (wlwin_connect(&a.win, "mellagui-mail", &ops, &a) < 0)
        return 1;
    if (wlwin_open(&a.win, "Mail", "mellagui.mail", win_w, win_h, 760, 420) < 0)
        return 1;
    wlclip_attach(&a.clip, &a.win);
    begin_account(&a);
    while (a.win.running) {
        passcmd_poll(&a);
        watch_connection(&a);
        compose_poll(&a);
        detect_poll(&a);
        if (mh_poll(&a.mh))
            a.win.redraw = true;
        if (a.msg[0] && now_ms() - a.msg_ms >= 4000 && now_ms() - a.msg_ms < 4300)
            a.win.redraw = true;
        struct wlrail R;
        rails(&a, &R);
        int timeout = wlrail_loop(&a.win, &a.ran, &R, a.rail_hover, -1);
        int want = a.phase == PH_PASSCMD || (a.phase == PH_CONNECTING || a.phase == PH_ONLINE) ? (imap_busy(&a.im) ? 50 : 1000) : 1000;
        if (a.msg[0] && now_ms() - a.msg_ms < 4300)
            want = LM_MIN(want, 300);
        if (a.phase == PH_PASSCMD || a.sending || a.au.pid || mh_busy(&a.mh))
            want = 50;
        if (timeout < 0 || timeout > want)
            timeout = want;
        if ((a.sending && a.sm.wlen) || a.im.wlen)              /* a big message goes out: the pipe is filled again soon */
            timeout = 2;
        int fd = a.sending ? smtp_fd(&a.sm) : a.phase == PH_CONNECTING || a.phase == PH_ONLINE ? imap_fd(&a.im) : -1;
        if (!wlwin_step_fd(&a.win, timeout, fd))
            break;
    }
    mailauto_cancel(&a.au);
    if (a.sending)
        smtp_close(&a.sm);
    mh_close(&a.mh);
    compose_free(&a);
    wlarea_free(&a.f_sig);
    wlpicker_free(&a.pk);
    free(a.out_msg);
    explicit_bzero(a.accts_pass, sizeof(a.accts_pass));
    if (a.phase == PH_CONNECTING || a.phase == PH_ONLINE)
        imap_close(&a.im);
    reset_account_data(&a);
    wlwin_destroy(&a.win);
    return 0;
}
