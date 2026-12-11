#ifndef MELLAGUI_TVPLAY_H
#define MELLAGUI_TVPLAY_H

/*
 * One live stream for mellagui-tv (a TV channel's HLS, a radio's Icecast, any file or URL ffmpeg opens): ONE ffmpeg reads it and writes the pictures
 * to one pipe (raw XRGB8888, `w` x `h`, the picture fitted in with black bars: every picture has the same size whatever the stream does) and the sound
 * to another (s16le, 48 kHz stereo). The sound goes through this program to the player of ffaudio.h (pw-cat / paplay / aplay), so that the volume
 * can change at once and the level can be shown; the pictures wait in a short queue for as long as the sound takes from ffmpeg to the loudspeaker,
 * so that lips and words meet.
 *
 * The sound is the clock: while the player's pipe is full nothing more is taken from ffmpeg, ffmpeg waits and the pictures come no faster than the
 * sound is played. ffmpeg also reads at the stream's own pace (-re), which is the clock when there is no sound (a stream without a sound track,
 * a machine without a player).
 *
 * A path ending in .m3u8 is a playlist of this program's own (a channel's master cut down to one picture and one sound): ffmpeg may follow its
 * http(s) addresses.
 *
 * A stream without a sound track, or (for a TV channel) without a picture, is started again without the missing part. Nothing here blocks: the
 * program polls the descriptors of tvplay_poll() and calls tvplay_pump() when any of them is ready (or its timeout ran out).
 */

#include <poll.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct tvplay;

struct tvplay_req {
    const char *url;                /* http(s) URL or a path */
    const char *user_agent;         /* NULL = ffmpeg's own; http only */
    const char *referer;            /* NULL = none; http only */
    bool video;                     /* false: the sound only (a radio) */
    int w, h;                       /* the size of the pictures that come out (even, >= 64 x 36) */
    int player;                     /* number of the sound player (ffaudio_players()), -1 = no sound */
    int volume;                     /* 0 .. 150 per cent */
    int audio;                      /* which of the stream's own sounds (ffmpeg's 0:a:N; 0 = the first) */
    double seek;                    /* > 0: start this many seconds into it (a file: ffmpeg's -ss before -i) */
    bool drain;                     /* at its end, the sound already given to the player is heard out before TVP_ENDED (a song: no last
                                     * tenths of a second cut off); without it the player is stopped at once (a live stream) */
};

enum tvplay_state { TVP_CONNECTING, TVP_PLAYING, TVP_ENDED, TVP_FAILED };

struct tvplay_info {
    char vcodec[24], acodec[24];    /* "h264 (High)", "aac (LC)" ... ("" = not yet known / none) */
    int src_w, src_h;               /* the stream's own size */
    double fps;
    int rate;                       /* the sound's rate, Hz */
    char icy_name[96], icy_genre[64], icy_desc[128];      /* what an Icecast / Shoutcast server says about itself */
    char title[200];                /* StreamTitle (the song) or the stream's own title, as it was when it was opened */
    bool has_video, has_audio;      /* the parts that are played */
    double start;                   /* the stream's own time of its first sound / picture ("start:" of ffmpeg's Duration line), seconds; 0 = not told */
    int forbidden;                  /* how many times ffmpeg was refused (HTTP 403) - ERR's live.err.ee refuses a programme without web rights */
    bool offline;                   /* ffmpeg said this computer is not on the net (no name resolution, no route): the stream is not to blame */
    int naudio;                     /* the stream's own sounds, as ffmpeg listed them ("Stream #0:2[0x102](rus): Audio: ..."), at most 8 */
    char alang[8][8];               /* ... their languages ("rus", "" = not told) */
};

/* Starts ffmpeg (and the player). NULL with a message in err when it cannot be started (no ffmpeg ...). */
struct tvplay *tvplay_open(const struct tvplay_req *req, char *err, size_t errsz);
void tvplay_close(struct tvplay *p);                       /* kills and reaps everything; NULL is fine */

/* The descriptors to wait on (at most TVPLAY_NPOLL) and how long to wait at most (ms, -1 = for ever) from `now_ms`. */
#define TVPLAY_NPOLL 5
int tvplay_poll(struct tvplay *p, struct pollfd *pf, int64_t now_ms, int *timeout);
/* Moves whatever is ready: pictures into the queue, sound to the player, ffmpeg's messages into the info. Returns true when something that is
 * shown changed (the state, the info, a picture became due, the level). */
bool tvplay_pump(struct tvplay *p, int64_t now_ms);

enum tvplay_state tvplay_state(const struct tvplay *p);
/* What went wrong (TVP_FAILED), or why it ended: ffmpeg's own words when it said something, else a sentence of ours. */
const char *tvplay_error(const struct tvplay *p);
const struct tvplay_info *tvplay_info(const struct tvplay *p);
/* The picture to show now (w * h XRGB), NULL before the first. `*serial` grows with every new picture. */
const uint32_t *tvplay_frame(const struct tvplay *p, unsigned *serial);
void tvplay_size(const struct tvplay *p, int *w, int *h);
/* 0 .. 150 per cent: takes effect within a few tenths of a second (what is already in the player's buffer keeps the old one). */
void tvplay_set_volume(struct tvplay *p, int volume);
/* The sound's level of the last ~50 ms, 0 .. 1, left and right (the peak). */
void tvplay_level(const struct tvplay *p, float *l, float *r);
/* How long the sound takes from ffmpeg to the loudspeaker now (the pictures wait that long), ms. */
int tvplay_delay_ms(const struct tvplay *p);
/* The stream's own time (its timestamps, seconds) of what is heard and seen now: info.start + the sound that left the loudspeaker (or, without
 * sound, the pictures shown at the stream's rate). 0 = not known yet. Subtitles are matched to it (tvsubs.h). */
double tvplay_position(const struct tvplay *p);
/* Seconds of sound that have come out of the loudspeaker since tvplay_open (what went to the player less what it still holds); with
 * req.seek added, where in a file the listener is. */
double tvplay_heard(const struct tvplay *p);
/* Gapless: the sound of `url` follows in the same player when this one's ends (only without pictures and with req.drain). Its ffmpeg starts now
 * and waits on its full pipe, so nothing is lost when it takes over. NULL takes it back - false when it has already begun (its first sound is
 * on its way to the loudspeaker), or when it cannot be (pictures, no drain, the end, ffmpeg gone). A second call replaces the first. When the
 * next file gives no sound at all, this one ends as before (TVP_ENDED). */
bool tvplay_append(struct tvplay *p, const char *url);
/* How many appended files have begun to be heard (0 = still the first); start = tvplay_heard() where the one heard now began. */
int tvplay_segment(const struct tvplay *p, double *start);
bool tvplay_next_pending(const struct tvplay *p);               /* an appended file waits or has begun but is not heard yet */
/* Pictures shown and sound played so far (seconds of it), for the tests and the status line. */
unsigned tvplay_frames(const struct tvplay *p);
double tvplay_audio_seconds(const struct tvplay *p);

/* ---- the parts that need no stream (tvplay_selftest uses them) ---- */

/* Reads one line of ffmpeg's messages into `info`. Returns 1 when it told about the stream, 2 when it was an error worth showing (copied to `err`),
 * 3 when the output with the picture had no stream to take (out#0), 4 when the output with the sound had none, 0 otherwise. `out_video` says
 * whether output 0 is the picture (when there is no picture output the sound is out#0). */
int tvplay_parse_line(const char *line, bool out_video, struct tvplay_info *info, char *err, size_t errsz);
/* Scales s16 stereo samples by volume / 100 (clipping) and returns their peaks (0 .. 1). */
void tvplay_scale(int16_t *s, size_t frames, int volume, float *peak_l, float *peak_r);

#endif
