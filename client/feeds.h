/*
 * feeds - the news feeds (RSS 2.0, RSS 1.0 / RDF, Atom) that mellagui-mail shows beside the mail folders.
 *
 * The list is $XDG_CONFIG_HOME/mellagui/feeds ("address<TAB>title<TAB>group" per line), what was read $XDG_DATA_HOME/mellagui/feeds.read, the last answer of each feed
 * $XDG_CACHE_HOME/mellagui/feeds/ (shown at once). A feed is fetched with curl ($MELLAGUI_MAIL_CURL names another program): http / https only, no cookies,
 * a size and a time limit, and the window never waits. The item's words are HTML for htmlview (no scripts run there; pictures are fetched only on request).
 * Owner: feeds.c.
 */
#ifndef MELLAGUI_FEEDS_H
#define MELLAGUI_FEEDS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>

#define FD_MAX_FEEDS 50
#define FD_MAX_ITEMS 200

struct fd_item {
    char *title, *link, *author, *html;         /* UTF-8, never NULL ("" = none) */
    time_t date;                                /* 0 = not said */
    uint64_t id;                                /* of the feed's address and the item's guid / link / title */
};

struct fd_feed {
    char url[1000], title[200];
    char group[160];                            /* the folder it is in ("" = none); a folder in a folder is "Outer/Inner" */
    int fresh;                                  /* items the last fetch brought that were not there and are not read (the window tells of them and sets it to 0) */
    struct fd_item *it;
    int n;
    pid_t pid;                                  /* the curl under way (0 = none) */
    int fd;
    char *buf;
    size_t len, cap;
    bool failed;                                /* the last fetch gave nothing that could be read */
};

struct feeds {
    struct fd_feed *f;
    int n;
    uint64_t *read;                             /* the ids of what was read, oldest first */
    int nread, readcap;
};

void feeds_load(struct feeds *F);               /* the list, what was read, and what was kept of each */
void feeds_free(struct feeds *F);
int feeds_add(struct feeds *F, const char *url);        /* its place (also when it was there), -1 = not an address / full; saved */
void feeds_remove(struct feeds *F, int i);
void feeds_set_group(struct feeds *F, int i, const char *group);        /* saved */
int feeds_import_opml(struct feeds *F, const char *path, int *added);   /* the feeds of an OPML file (its folders are the groups): how many outlines had an address, -1 = not read; saved */
char *feeds_export_opml(const struct feeds *F, size_t *len);        /* the list as OPML (groups are outlines); malloc'd */
void feeds_refresh(struct feeds *F, int i);
void feeds_refresh_all(struct feeds *F);
bool feeds_busy(const struct feeds *F);
bool feeds_poll(struct feeds *F);               /* true when a feed changed (or failed) */
bool feeds_is_read(const struct feeds *F, uint64_t id);
void feeds_set_read(struct feeds *F, uint64_t id, bool read);   /* saved */
int feeds_unread(const struct feeds *F, int i);
/* A document into the feed's items (replaces them); false = not a feed (the items stay). */
bool feeds_parse(struct fd_feed *f, const char *data, size_t len);
int feeds_selftest(void);

#endif
