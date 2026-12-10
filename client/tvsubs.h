/*
 * tvsubs.h - mellagui-tv's subtitles: the WebVTT renditions of an HLS channel (#EXT-X-MEDIA TYPE=SUBTITLES; ERR's live.err.ee has Estonian
 * and Russian ones), fetched beside the picture with curl (tvfetch: never waits), cut into cues and matched to what is shown now.
 *
 * ffmpeg could read them itself, but its HLS reader takes every segment of every rendition one after another: with three of them ERR's
 * picture no longer came in time (19 pictures a second of 25). Here each followed rendition has one curl of its own.
 *
 * The time: a WebVTT segment says where its cues are in two ways - its #EXT-X-PROGRAM-DATE-TIME (the wall clock, from the playlist) and its
 * X-TIMESTAMP-MAP (MPEGTS: the 90 kHz clock of the picture's timestamps, wrapping at 2^33). tvplay_position() is in the picture's own time:
 * for ERR that is the wall clock itself (its fMP4 timestamps are Unix time), for an MPEG-TS stream it is the 90 kHz clock. tvsubs_at() takes the
 * first when the position is within a day of now, else the second.
 *
 * Fetching: the playlist once, then (when the segment's address holds its number, as ERR's does: ...=8000-935898236.webvtt) the next segment
 * is asked for by its number when its time has come - ERR's subtitle playlists hold two hours (300 KB), so they are read again only every
 * 30 s; otherwise the playlist every target duration. A cue that goes on over several segments comes in pieces: pieces of the same text that
 * touch are one cue. Renditions of the same text (ERR's "est" and "und") give one cue.
 */
#ifndef MELLAGUI_TVSUBS_H
#define MELLAGUI_TVSUBS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TVSUBS_TRACKS 4

struct tv_cue {
    double t0, t1;                  /* wall clock (Unix seconds); t1 <= 0: not known (the playlist had no date) */
    double m0, m1;                  /* the 90 kHz clock in seconds (0 .. 2^33 / 90000); m1 < 0: not known (no X-TIMESTAMP-MAP) */
    int line;                       /* "line:88%" -> 88; -1 not said */
    int track;                      /* the rendition it came from (the first of those that sent the same text) */
    char text[400];                 /* lines between them '\n', tags taken away */
};

struct tvsubs;

/* dir: where the fetched files go (NULL = $XDG_CACHE_HOME/mellagui/tv/subs). */
struct tvsubs *tvsubs_new(const char *dir);
void tvsubs_free(struct tvsubs *s);
/* Follows these renditions (their playlists' absolute addresses), the first the one preferred; n = 0 stops. The cues so far are forgotten.
 * Shown are the cues of the first rendition that had any within a few seconds (ERR's "est" has the made subtitles, its "und" the spoken
 * words written live: the second shows when the first is silent). A cue of only dashes and dots is left out. */
void tvsubs_follow(struct tvsubs *s, const char *const *uris, int n);
/* Starts and reaps the fetches; true when the cues changed. pos: what is shown now (tvplay_position, 0 = not known yet), wall = time(NULL):
 * the segments read are those from a little before it on (when it is on the wall clock; else the playlist's last ones). */
bool tvsubs_poll(struct tvsubs *s, int64_t now_ms, double pos, double wall);
/* How soon it wants tvsubs_poll again (ms), -1 = not at all. */
int tvsubs_timeout(const struct tvsubs *s, int64_t now_ms);
/* The cues on at `pos` (tvplay_position), wall = time(NULL); at most max, top to bottom, the same text once. */
int tvsubs_at(const struct tvsubs *s, double pos, double wall, const struct tv_cue **out, int max);
/* For the dump: renditions followed, cues kept, segments read. */
void tvsubs_stats(const struct tvsubs *s, int *tracks, int *cues, int *segments);

/* ---- the parts without fetching (the selftest's) ---- */

struct tvsubs_seg {
    long long seq;
    double pdt, dur;                /* pdt 0 = not known */
    char uri[1024];                 /* absolute */
};
/* `max` segments of a media playlist, oldest first: from the one that goes on after `from` (a wall clock time; 0 = the last ones);
 * *target = #EXT-X-TARGETDURATION. Returns how many. */
int tvsubs_parse_playlist(const char *text, const char *base, struct tvsubs_seg *segs, int max, double *target, double from);
/* "2026-12-10T15:38:30.729333Z" / "...+02:00" -> Unix seconds; 0 when it is not one. */
double tvsubs_pdt(const char *s);
/* The cues of one WebVTT segment that starts at `pdt` (0 = not known). Returns how many (at most max). */
int tvsubs_parse_vtt(const char *text, double pdt, struct tv_cue *out, int max);
/* The address of segment `seq` from that of segment `known` (its number in it, the last place it is): false when it is not there. */
bool tvsubs_guess_uri(const char *uri, long long known, long long seq, char *out, size_t n);
/* Adds a cue to a list, joining it to a piece of the same text it touches; returns the new count. */
int tvsubs_merge(struct tv_cue *v, int n, int cap, const struct tv_cue *c);

#endif
