#ifndef MELLAGUI_IMAP_H
#define MELLAGUI_IMAP_H

/*
 * IMAP4rev1 (RFC 3501) for mellagui-mail, written here and nothing else: no library. One connection, one command in flight at a time, the loop never waits.
 *
 * The line: `security` says how the bytes travel.
 *   IMAP_SSL       OpenSSH's cousin, `openssl s_client -quiet -connect HOST:PORT -verify_return_error -verify_hostname HOST` as a child (the certificate IS
 *                  checked: a server whose certificate does not fit its name is refused with the reason); its standard input and output are the connection.
 *   IMAP_STARTTLS  the same with `-starttls imap`.
 *   IMAP_PLAIN     a TCP socket without any encryption (a server on this computer or this network; the tests). The password goes in the clear: the program
 *                  says so before it does it. A host name is looked up with getaddrinfo, so it should be an address or a name that is in /etc/hosts.
 * $MELLAGUI_IMAP_OPENSSL names another program than openssl (the tests).
 *
 * Use: imap_open(), then once per loop turn (and when imap_fd() is readable) imap_pump(); it returns true when something changed. imap_cmd() queues a
 * command (the tag and the line end are added); `done` is called from imap_pump with the untagged lines the server sent meanwhile and the tagged answer.
 * A command that was queued before the login finished waits for it; when the connection dies every waiting command is answered with ok = false.
 * The login itself (CAPABILITY, then AUTHENTICATE PLAIN or LOGIN, then CAPABILITY again) is done by the engine: c->state tells how far it is.
 *
 * The parts that read the server's words are here too: imap_parse() makes a tree of a response (atoms, strings and literals, lists), imap_folder_from /
 * imap_msg_from / imap_status_from / imap_body_from read the lines a program needs, imap_quote and imap_folder_arg write the arguments back.
 * Owner: imap.c. Passwords are kept only until the login is answered (explicit_bzero).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>

enum imap_security { IMAP_SSL, IMAP_STARTTLS, IMAP_PLAIN };
enum imap_state { IMAP_OFF, IMAP_LOGIN, IMAP_READY, IMAP_DEAD };

enum { IMAP_SEEN = 1, IMAP_ANSWERED = 2, IMAP_FLAGGED = 4, IMAP_DELETED = 8, IMAP_DRAFT = 16, IMAP_FORWARDED = 32 };
enum { IMAP_F_NOSELECT = 1, IMAP_F_INBOX = 2, IMAP_F_SENT = 4, IMAP_F_TRASH = 8, IMAP_F_DRAFTS = 16, IMAP_F_JUNK = 32, IMAP_F_ARCHIVE = 64, IMAP_F_FLAGGED = 128 };

/* ---- the tree of a response ---- */

enum imap_nt { IN_ATOM, IN_STR, IN_LIST };

struct imap_node {
    enum imap_nt t;
    char *s;                            /* IN_ATOM / IN_STR: the text (NUL terminated; a literal may hold NULs: see len) */
    size_t len;
    struct imap_node *kid;              /* IN_LIST: the first item */
    struct imap_node *next;
};

/* The tokens of one response (up to its line end, literals included). `*used` = the bytes read. A list node whose kids are the top-level tokens; NULL when
 * there is nothing. Never reads past n. */
struct imap_node *imap_parse(const char *p, size_t n, size_t *used);
void imap_node_free(struct imap_node *n);
bool imap_is(const struct imap_node *n, const char *atom);                  /* an atom equal to it without regard to case */
const struct imap_node *imap_key(const struct imap_node *list, const char *key);   /* in a list (a FETCH's items): the item after the atom `key` ("UID"; "BODY[" matches by prefix) */
uint32_t imap_u32(const struct imap_node *n);                               /* 0 for anything that is not a number */

/* ---- one connection ---- */

struct imap_reply {
    struct imap_node **line;            /* the untagged responses of the command, in order: each a LIST node of tokens ("*" included) */
    int n, cap;
};

struct imap;
typedef void (*imap_done_fn)(struct imap *c, bool ok, const char *text, const struct imap_reply *r, void *ud);

struct imap_cmd;

struct imap {
    enum imap_state state;
    char err[300];                      /* why it is IMAP_DEAD (or the last login refusal), in words */
    char caps[1024];                    /* the capabilities, upper case, each between blanks: " IMAP4REV1 IDLE MOVE " */
    int rfd, wfd, efd;                  /* what the server's words come from, go to, and the child's complaints (-1: none) */
    pid_t pid;
    char *rbuf, *wbuf;
    size_t rlen, rcap, rstart, scan, lit_left, wlen, wcap, woff;       /* (woff: what of wbuf has gone) */
    struct imap_cmd *head, *tail, *infl;
    unsigned tagno;
    char *user, *pass;
    enum imap_security sec;
    char ebuf[2048];                    /* what the child said on its standard error */
    size_t elen;
    bool connecting;                    /* a TCP connect (IMAP_PLAIN) is not finished yet */
    int64_t open_ms;
    int64_t last_io_ms;                 /* the last time anything came from the server (a program that wants a NOOP every few minutes asks) */
    void (*unsol)(struct imap *c, const struct imap_node *line, void *ud);     /* an untagged line with no command waiting (a * 5 EXISTS) */
    void *unsol_ud;
    bool idling;                        /* the server has said "+" to IDLE: it may be told DONE */
};

/* Connects (no waiting: false and c->err with a reason only when the program cannot even be started). The password is copied. */
bool imap_open(struct imap *c, const char *host, int port, enum imap_security sec, const char *user, const char *pass);
void imap_close(struct imap *c);                                            /* LOGOUT is not waited for: the child / the socket goes */
int imap_fd(const struct imap *c);                                          /* to poll for reading */
bool imap_pump(struct imap *c);                                             /* read, write, parse, call the `done`s: true when anything happened */
/* IDLE (imap_has(c, "IDLE")): the server tells of changes by itself, to `unsol`, until imap_idle_done(); `done` runs when it has answered that. No other
 * command goes out meanwhile, and a silent line is not taken for dead - the program ends the IDLE now and then to find out. */
bool imap_idle(struct imap *c, imap_done_fn done, void *ud);
void imap_idle_done(struct imap *c);
bool imap_busy(const struct imap *c);                                       /* a command is in flight or waits, or bytes wait to be written */
bool imap_has(const struct imap *c, const char *cap);                       /* "MOVE", "IDLE", "UIDPLUS" ... */
/* Queue `fmt` as a command. The line must not contain CR / LF (false: refused). `done` may be NULL. */
bool imap_cmd(struct imap *c, imap_done_fn done, void *ud, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
/* Queue a command that has to answer "+" with `cont` first (AUTHENTICATE). */
bool imap_cmd_cont(struct imap *c, imap_done_fn done, void *ud, const char *cont, const char *fmt, ...) __attribute__((format(printf, 5, 6)));
void imap_reply_free(struct imap_reply *r);

/* ---- writing arguments ---- */

/* "text" with \ and " escaped; false when it holds CR / LF / NUL or does not fit. */
bool imap_quote(const char *s, char *out, size_t cap);
/* A folder name (UTF-8) as an argument: modified UTF-7, then quoted. */
bool imap_folder_arg(const char *utf8, char *out, size_t cap);

/* ---- reading what the server says ---- */

struct imap_folder {
    char path[300];                     /* as the server writes it (modified UTF-7): what SELECT takes */
    char name[300];                     /* UTF-8, the whole path */
    char delim;                         /* 0 = none */
    unsigned attr;                      /* IMAP_F_* */
    int messages, unseen;               /* -1 = not known yet */
};

struct imap_msg {
    uint32_t uid;
    unsigned flags;                     /* IMAP_SEEN ... */
    uint32_t size;
    time_t date;                        /* the Date header, else the date the server got it */
    char *subject, *from, *from_addr, *to, *msgid;      /* UTF-8, malloc'd ("" never NULL after imap_msg_from) */
    char *ref;                          /* References and In-Reply-To, as they are: which letters this one answers */
};

bool imap_folder_from(const struct imap_node *line, struct imap_folder *f);           /* a `* LIST (\HasNoChildren) "/" "INBOX"` line */
bool imap_msg_from(const struct imap_node *line, struct imap_msg *m);                 /* a `* 12 FETCH (UID .. FLAGS .. BODY[HEADER.FIELDS ..] ..)` line */
void imap_msg_free(struct imap_msg *m);
bool imap_status_from(const struct imap_node *line, char *path, size_t pn, int *messages, int *unseen);   /* a `* STATUS "x" (MESSAGES 3 UNSEEN 1)` line */
/* The text of a `* n FETCH (UID u BODY[] {n} ...)` line: the pointer is inside the node (valid until the reply is freed). */
bool imap_body_from(const struct imap_node *line, uint32_t *uid, const char **data, size_t *len);
unsigned imap_flags_from(const struct imap_node *list);                              /* a (\Seen \Flagged) list */
/* In a reply: the number after `* N EXISTS` (-1 when there is none), and the value of a response code such as UIDVALIDITY / UIDNEXT / UNSEEN in `* OK [UIDNEXT 4392]`. */
long imap_reply_exists(const struct imap_reply *r);
long imap_reply_code(const struct imap_reply *r, const char *code);

int imap_selftest(void);

#endif
