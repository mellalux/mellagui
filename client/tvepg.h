/*
 * tvepg.h - the programme guide (EPG) of mellagui-tv's channels.
 *
 * Two sources:
 *  - ERR (ETV, ETV2, ETV+): ERR's own schedule API, today's programmes with their descriptions (a small JSON a channel, kept 3 hours); ERR's
 *    radios (Vikerraadio, Raadio 2, Klassikaraadio, Raadio 4, Raadio Tallinn) from its radio schedule API, a day (00-24) at a time.
 *  - the world: the XMLTV guides of epgshare01.online, one gzip file a country ("epg_ripper_DE1.xml.gz"; which ones there are is read from the
 *    folder's index, kept a week). A channel of the iptv-org list is found in its country's guide by its tvg-id ("3sat.de@SD" -> "3sat.de"),
 *    by that id without dots and case, or by its name. Such a file is megabytes: it is unpacked and read in a child process that writes only
 *    the programmes of the hours around now as a small text file (kept 12 hours), which the window then reads.
 *
 * Nothing waits: tvepg_get answers from what is in memory or on disk and (with `fetch`) starts fetching; tvepg_poll moves the fetches on.
 * Files: $XDG_CACHE_HOME/mellagui/tv/epg/. $MELLAGUI_TV_EPG_ERR, $MELLAGUI_TV_EPG_ERR_RADIO (a pattern with one %s, the channel) and
 * $MELLAGUI_TV_EPG_XMLTV replace the addresses (tests).
 */
#ifndef MELLAGUI_TVEPG_H
#define MELLAGUI_TVEPG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "tvlist.h"

struct tv_prog {
    int64_t start, stop;            /* Unix time, seconds */
    char *title, *desc;             /* desc "" = none */
};

struct tv_sched {
    struct tv_prog *v;              /* sorted by start */
    int n, cap;
};

enum tvepg_state {
    TVEPG_NONE,                     /* no guide knows this channel */
    TVEPG_LOADING,                  /* being fetched or read */
    TVEPG_READY,
    TVEPG_FAILED,                   /* it could not be fetched (asked again later) */
};

struct tvepg;

struct tvepg *tvepg_new(void);
void tvepg_free(struct tvepg *e);
/* The guide of a channel: its programmes when the state is TVEPG_READY (else NULL). `fetch`: a guide not in memory or on disk, or an old one,
 * is fetched (without it only what is there already is used: the rows of a long list never start downloads). */
const struct tv_sched *tvepg_get(struct tvepg *e, const struct tv_channel *c, int64_t now_s, bool fetch, enum tvepg_state *state);
/* Moves the fetches on; true when a guide arrived or failed (paint again). Never waits. */
bool tvepg_poll(struct tvepg *e, int64_t now_s);
bool tvepg_busy(const struct tvepg *e);
unsigned tvepg_gen(const struct tvepg *e);

/* The programme on the air at `now` (index into s->v), or -1. */
int tvepg_now(const struct tv_sched *s, int64_t now_s);

/* ---- the parts, for the self test ---- */

void tvepg_sched_free(struct tv_sched *s);
/* ERR's answer ({"data":[{"startTime":..,"endTime":..,"programName":..,"lead":..}, ...]}). False when it is not one. */
bool tvepg_parse_err(const char *json, struct tv_sched *out);
/* "20261210042500 +0200" -> Unix time; -1 when it is not one. */
int64_t tvepg_xmltv_time(const char *s);
/* An XMLTV document -> the compact text the window reads: "C\tid\tname" a channel, "P\tid\tstart\tstop\ttitle\tdesc" a programme of [from, to).
 * Returns the number of programmes written, -1 when it is no XMLTV. */
long tvepg_xmltv_compact(const char *xml, size_t len, FILE *out, int64_t from, int64_t to);
/* A gzip file's content (one member, at most `max` bytes unpacked; NUL terminated). NULL when it is not one. */
char *tvepg_gunzip(const uint8_t *gz, size_t len, size_t max, size_t *outlen);
/* The guide files of a country (lower case "de") in the index page of the XMLTV folder: their names written into names[] (at most n), the count. */
int tvepg_index_files(const char *html, const char *cc, char names[][48], int n);
/* The channel's ERR schedule name ("etv", "etv2", "etvpluss") or NULL. */
const char *tvepg_err_name(const struct tv_channel *c);
/* An ERR radio's schedule name ("vikerraadio", "raadio2", "klassikaraadio", "raadio4", "raadiotallinn": by its icecast.err.ee address) or NULL. */
const char *tvepg_err_radio_name(const struct tv_channel *c);
/* "Nelonen.fi@SD" -> "fi"; false when the id has no country. */
bool tvepg_country(const char *id, char cc[3]);
/* Lower case letters and digits only ("3sat.de" -> "3satde"); the result is cut at n. */
void tvepg_norm(const char *s, char *out, size_t n);

#endif
