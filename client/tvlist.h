#ifndef MELLAGUI_TVLIST_H
#define MELLAGUI_TVLIST_H

/*
 * The channels of mellagui-tv: where they come from and how they are kept (no window, no stream: --selftest checks all of it).
 *
 *  - Estonia: built in (ERR's own streams: ETV, ETV2, ETV+ and the ERR radios).
 *  - World TV: the iptv-org project's list of TV channels that are free to watch (https://github.com/iptv-org/iptv: an M3U playlist of public streams,
 *    grouped by country), fetched once and kept in the cache for a week.
 *  - World radio: the community database radio-browser.info (https://www.radio-browser.info), asked through its JSON API: the most liked stations, or
 *    a search by name, by tag (genre) and by country at once.
 *  - Favourites: what the user starred, in $XDG_CONFIG_HOME/mellagui/tv.conf.
 *
 * Fetching is done by curl in a child (tvfetch_*), never waited for: the window polls it.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

enum tv_kind { TV_TV, TV_RADIO };

struct tv_channel {
    char *name, *url;
    char *group;                    /* the country (iptv-org) or "Country · tags" (radio-browser), "" = none */
    char *logo;                     /* URL of its logo, "" = none */
    char *ua, *ref;                 /* the HTTP User-Agent and Referer the stream wants ("" = any) */
    char *note;                     /* "MP3 128k", "1080p" ... */
    char *id;                       /* the M3U's tvg-id ("Nelonen.fi@SD"): what a programme guide knows it by; "" = none */
    int kind;                       /* enum tv_kind */
    int votes;                      /* radio-browser's votes (for the order), 0 otherwise */
    char *folder;                   /* a favourite's group, "" = none (the user's own; `group` above is what the list said) */
};

#define TV_GROUP 48                 /* bytes of a favourites' group name */

struct tv_list {
    struct tv_channel *v;
    int n, cap;
};

void tvlist_free(struct tv_list *l);
/* Copies the strings (NULL = ""). Returns the new entry, NULL when out of memory. */
struct tv_channel *tvlist_add(struct tv_list *l, int kind, const char *name, const char *url, const char *group, const char *logo, const char *note);
void tvlist_copy_one(struct tv_list *l, const struct tv_channel *c);
int tvlist_find_url(const struct tv_list *l, const char *url);       /* index or -1 */
void tvlist_remove(struct tv_list *l, int i);

/* The favourites' groups. A grouped list is in the order it is shown: each group's channels together, the groups in the order they first come,
 * the channels of no group last. */
void tvlist_set_folder(struct tv_channel *c, const char *folder);    /* (cut to TV_GROUP, "" = none) */
int tvlist_groups(const struct tv_list *l, char out[][TV_GROUP], int max);          /* the names, in order */
void tvlist_group_sort(struct tv_list *l);                                          /* brings the list into that order */
void tvlist_group_rename(struct tv_list *l, const char *from, const char *to);      /* to "" = the group is taken away; to another's = joined */
void tvlist_group_move(struct tv_list *l, const char *name, int d);                 /* the group one place up (-1) or down (+1) */

/* The built-in Estonian channels. */
void tvlist_estonia(struct tv_list *l);

/* An M3U playlist (#EXTINF lines with tvg-logo= and group-title=, #EXTVLCOPT:http-user-agent= / http-referrer=). Entries are added with `kind`.
 * Returns how many. */
int tvlist_parse_m3u(struct tv_list *l, const char *text, int kind);
/* radio-browser.info's answer (a JSON array of stations). Returns how many (stations without an address or seen already are skipped). */
int tvlist_parse_radiobrowser(struct tv_list *l, const char *json);
/* Sorts the radio stations by votes, most first (stable). */
void tvlist_sort_votes(struct tv_list *l);

/* Does the channel match the search: every word of `query` is found in its name, group or note, case and accents ignored ("eesti" finds "Eesti",
 * "cafe" finds "Café"). An empty query matches everything. */
bool tvlist_match(const struct tv_channel *c, const char *query);

/* An HLS master playlist: the address of its variant with the highest bandwidth (best) or the lowest, made absolute against `base`. False when it is no
 * master playlist (it is a media playlist already) or the sound comes in a separate rendition (then the master itself has to be played). */
bool tvlist_hls_variant(const char *master, const char *base, bool best, char *out, size_t n);

/* A master whose sound is a rendition of its own (#EXT-X-MEDIA TYPE=AUDIO with a URI, like ERR's live.err.ee): a playlist of two lines written
 * into `out` with absolute addresses - the best (or lightest) picture and its group's sound in `lang` (else the DEFAULT one, else the first) -
 * so that ffmpeg opens these two and nothing else. False when the master is not like that (then tvlist_hls_variant). */
bool tvlist_hls_cut(const char *master, const char *base, bool best, const char *lang, char *out, size_t n);
/* The same with the sound chosen by its place k among the picture's sounds (tvlist_hls_sounds; k out of range = as lang NULL). */
bool tvlist_hls_cut_k(const char *master, const char *base, bool best, int k, char *out, size_t n);
/* The sounds of the picture tvlist_hls_cut would take (its AUDIO group), in the master's order: language, name, DEFAULT. */
struct tv_sound {
    char lang[16], name[64];
    bool def;
};
int tvlist_hls_sounds(const char *master, bool best, struct tv_sound *out, int max);
/* Of those, the one a language asks for (the default, else the first, when none has it or lang is NULL / ""). */
int tvlist_sound_pick(const struct tv_sound *v, int n, const char *lang);

/* The subtitle renditions of a master (#EXT-X-MEDIA TYPE=SUBTITLES): language ("et", "ru", "und" ... "" when not said), name, absolute URI. */
struct tv_subtrack {
    char lang[16], name[64], uri[1024];
};
int tvlist_hls_subs(const char *master, const char *base, struct tv_subtrack *out, int max);
/* ERR's channels moved from sb.err.ee to live.err.ee (the stream with subtitles): an old address of ETV, ETV2 or ETV+ is written anew
 * in place (favourites, the last one played, reminders). True when it was one. */
bool tvlist_err_new_url(char *url, size_t n);
/* The other way: ERR's live.err.ee address of a channel -> its sb.err.ee one (that stream shows ERR's "no web rights" picture while a
 * programme without them is on, when live.err.ee refuses its segments). False when it is not one. */
bool tvlist_err_old_url(const char *url, char *out, size_t n);
/* `uri` made absolute against the playlist `base` it was in. */
void tvlist_absolute(const char *base, const char *uri, char *out, size_t n);
/* "et" / "est" / "et-EE" are one language. */
bool tvlist_same_lang(const char *a, const char *b);
/* An attribute of an #EXT-X-... line (quoted or not) into out; false when it is not there. */
bool tvlist_hls_attr(const char *line, const char *key, char *out, size_t n);

/* `s` written for a URL query (%XX for everything but letters, digits and -_.~). */
void tvlist_urlencode(const char *s, char *out, size_t n);

/* ---- tv.conf: the favourites and the settings ---- */

struct tv_conf {
    int volume;                     /* 0 .. 150 */
    bool high;                      /* the best quality of an HLS stream (else the lowest) */
    char last[1024];                /* the address played last */
    bool resume;                    /* it was playing when the window closed (not stopped): it plays again when the window opens */
    int tab;                        /* the list shown last */
    char subs[8];                   /* the subtitles' language ("et", "ru", "en"; "" = none) */
    bool show_broken;               /* channels that did not play: shown dimmed in the world lists (else hidden there) */
    struct { char lang[8], url[1024]; } sound[64];       /* the sound chosen for a channel ("sound = LANG<TAB>URL"; "#N" = the stream's N-th, no language told) */
    int nsound;
    int panel;                      /* the channel list's width, 0 = the usual */
    bool panel_hidden;              /* ... and whether it is hidden */
    char closed[32][TV_GROUP];      /* the favourites' groups shown closed ("" = the ones of no group) */
    int nclosed;
};

void tvconf_path(char *out, size_t n, const char *file);           /* $XDG_CONFIG_HOME/mellagui/FILE */
void tvcache_path(char *out, size_t n, const char *file);          /* $XDG_CACHE_HOME/mellagui/tv/FILE (the folders are made) */
/* fav: the favourites ("fav = " lines); now: the channel played last, whole ("now = ", the same fields; NULL / empty = none) */
bool tvconf_load(struct tv_conf *c, struct tv_list *fav, struct tv_list *now);
bool tvconf_save(const struct tv_conf *c, const struct tv_list *fav, const struct tv_list *now);
/* The sound chosen for a channel ("" = its own default) / chosen now ("" forgets it; the oldest goes when all 64 are taken). */
const char *tvconf_sound(const struct tv_conf *c, const char *url);
void tvconf_set_sound(struct tv_conf *c, const char *url, const char *lang);

/* ---- channels that did not play ---- */

/* A channel that failed without playing at all (after its tries) is remembered by its address for TVBROKEN_DAYS; one that plays is forgotten.
 * Kept in $XDG_CACHE_HOME/mellagui/tv/broken: "<fnv64 of the address in hex>\t<times>\t<last Unix time>\t<name>" a line. */
#define TVBROKEN_DAYS 14
struct tv_broken_one {
    uint64_t key;
    int times;
    int64_t last;
};
struct tv_broken {
    struct tv_broken_one *v;
    int n, cap;
};
void tvbroken_free(struct tv_broken *b);
bool tvbroken_load(struct tv_broken *b, const char *path);         /* path NULL = the cache's */
bool tvbroken_save(const struct tv_broken *b, const char *path);
/* It failed (now = Unix time); true when it was not remembered yet. */
bool tvbroken_failed(struct tv_broken *b, const char *url, int64_t now);
/* It played: forgotten. True when it was remembered. */
bool tvbroken_played(struct tv_broken *b, const char *url);
/* Remembered and not older than TVBROKEN_DAYS: when (Unix time), else 0. */
int64_t tvbroken_when(const struct tv_broken *b, const char *url, int64_t now);
/* How many are remembered and not too old. */
int tvbroken_count(const struct tv_broken *b, int64_t now);

/* ---- fetching ---- */

struct tvfetch {
    pid_t pid;                      /* 0 = not running */
    bool icy;                       /* tvfetch_icy_start: a stream that never ends, cut after a few seconds */
    char out[4096], tmp[4200];
};

/* Starts `curl URL` into `out` (through a temporary file beside it: `out` is whole or not touched). False when curl cannot be started. */
bool tvfetch_start(struct tvfetch *f, const char *url, const char *out, int max_seconds);
/* 0 while it runs, 1 when `out` was written, -1 when it failed. Never waits. */
int tvfetch_poll(struct tvfetch *f);
void tvfetch_cancel(struct tvfetch *f);
/* What an Icecast / Shoutcast radio plays now: the first seconds of the stream with "Icy-MetaData: 1" go to `out` and its headers to `out`.hdr. */
bool tvfetch_icy_start(struct tvfetch *f, const char *url, const char *out);
/* From those two files: the StreamTitle of the first metadata block that has one (a Latin-1 title is made UTF-8). False when there is none. */
bool tvlist_icy_title(const char *headers_path, const char *body_path, char *title, size_t n);
/* Reads a whole file (NUL terminated); NULL when it cannot. */
char *tvlist_read_file(const char *path, size_t max, size_t *len);

#endif
