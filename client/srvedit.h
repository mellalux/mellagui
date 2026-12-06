/*
 * srvedit.h - mellagui-server's changes to settings files before they are applied, and the SSH form's text.
 *
 * A DRAFT is a copy of a settings file in a private folder ($XDG_RUNTIME_DIR/mellagui-server-XXXXXX). The editor (or the SSH form) changes the
 * copy; srv_drafts_poll() sees it, and the window shows the difference. Nothing here writes a settings file: the root helper does, when asked.
 *
 *   srv_draft_open(ds, path, text, n, existed)   the draft of `path`: a new one holding `text`, or the one there is (refreshed to `text` when it
 *                                                has no change of its own); NULL: no room, or no folder could be made
 *   srv_draft_set(ds, d, text, n)                puts other text into the copy (the form)
 *   srv_draft_applied(d, text, n)                the settings file holds `text` now (the copy may have moved on meanwhile)
 *   srv_draft_discard(ds, d)                     the copy goes back to what the file holds
 *   srv_draft_drop(ds, d)                        forgotten, the copy removed
 *   srv_drafts_end(ds)                           all of them, and the folder
 */
#ifndef LM_SRVEDIT_H
#define LM_SRVEDIT_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#define SRV_MAX_DRAFTS 16

struct srv_draft {
    bool used, changed;
    char path[256];                     /* the settings file */
    char copy[PATH_MAX];                /* the draft's file */
    char base[65];                      /* the SHA-256 of what the settings file held ("-" there was none) */
    char *orig, *now;                   /* what it held, and what the copy holds */
    size_t norig, nnow;
    struct timespec mtime;
    long long size;
    char err[2000];                     /* why the last try to apply it failed ("" none) */
};

struct srv_drafts {
    char dir[PATH_MAX - 320];
    int serial;
    struct srv_draft d[SRV_MAX_DRAFTS];
};

struct srv_draft *srv_draft_find(struct srv_drafts *ds, const char *path);
struct srv_draft *srv_draft_open(struct srv_drafts *ds, const char *path, const char *text, size_t n, bool existed);
bool srv_draft_set(struct srv_draft *d, const char *text, size_t n);
bool srv_drafts_poll(struct srv_drafts *ds);            /* true: a copy was changed since the last look */
int srv_drafts_changed(const struct srv_drafts *ds);
void srv_draft_applied(struct srv_draft *d, const char *text, size_t n);
void srv_draft_discard(struct srv_draft *d);
void srv_draft_drop(struct srv_draft *d);
void srv_drafts_end(struct srv_drafts *ds);

/* ---- the SSH form ---- */
#define SRV_SSH_PORTS 8                 /* ports of one sshd that are kept (the rest is counted, not kept) */
struct srv_ssh {
    int port, nports;                   /* the first port, and how many there are */
    int ports[SRV_SSH_PORTS];           /* all of them, in the order sshd -T says (nports may be larger than what is kept) */
    int password;                       /* 0 no, 1 yes */
    int root;                           /* 0 no, 1 with a key only, 2 yes, 3 only forced commands */
};
/* What `sshd -T` says; false when it is not that. */
bool srv_ssh_parse(const char *text, struct srv_ssh *s);
/* The ports of the form's field ("22, 22222": numbers 1..65535 split by commas or blanks, each once): how many (0 = none, -1 = not a list of ports). */
int srv_ports_parse(const char *text, int *ports, int max);
void srv_ports_text(const int *ports, int n, char *out, size_t cap);
/* The ports of the Port lines of a file's text (outside Match blocks): how many were found (at most `max` are stored). */
int srv_ssh_ports_in(const char *text, int *ports, int max);
/* The drop-in file: `old` (what it holds, may be empty) with these settings in it. nports 0 / password -1 / root -1 leave that line as it is; with ports the
 * file gets ONE Port line for each (the first Port line outside a Match block is replaced by all of them, the other Port lines of the file go);
 * nports -1 takes all the Port lines out.
 * malloc'd, NUL terminated. */
char *srv_ssh_dropin(const char *old, size_t n, const int *ports, int nports, int password, int root, size_t *len);

#endif
