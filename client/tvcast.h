#ifndef MELLAGUI_TVCAST_H
#define MELLAGUI_TVCAST_H

/*
 * A channel of mellagui-tv played on a TV of the home network that has Google Cast built in (Android TV boxes, Chromecasts). Only the address is
 * sent: the device fetches the stream itself and plays it in Google's Default Media Receiver. Nothing here waits (but tvcast_close, a second at
 * most): the program polls tvcast_fd() and calls tvcast_pump() on every turn of its loop.
 *
 * The line is `openssl s_client -quiet -connect IP:PORT` as a child (a Cast device's certificate is self-signed: it is not checked), on it the
 * CASTV2 messages: four bytes of length and a small protobuf with a JSON payload. $MELLAGUI_TV_CAST_OPENSSL = another program to run in openssl's
 * place, with the same arguments (the tests: a relay to a fake device without TLS).
 */

#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

struct tvcast_dev {
    char ip[16];                        /* IPv4, dotted */
    int port;
    char name[96];                      /* the device's own name ("Bedroom TV"), else its address */
};

#define TVCAST_DEVS 8

/* ---- looking for the devices: a child tries port 8009 of every address of the computer's private /24 and asks those that answer for their name
 * (http://IP:8008/setup/eureka_info). $MELLAGUI_TV_CAST_DEVICES = a file of "ip<TAB>port<TAB>name" lines that is read instead. */
struct tvcast_find {
    pid_t pid;                          /* 0 = no search runs */
    int fd;
    int len;
    char buf[2048];
};

bool tvcast_find_start(struct tvcast_find *f);
/* 0: still looking (or none started); 1: done, dev[0 .. *n) are the devices, by name */
int tvcast_find_poll(struct tvcast_find *f, struct tvcast_dev *dev, int max, int *n);
void tvcast_find_cancel(struct tvcast_find *f);

/* ---- one device ---- */
enum tvcast_state {
    TVC_IDLE,                           /* nothing of ours plays there */
    TVC_CONNECTING,                     /* reaching it, the receiver starting */
    TVC_BUFFERING,
    TVC_PLAYING,
    TVC_PAUSED,                         /* (paused with the TV's own remote) */
    TVC_ENDED,                          /* stopped on the TV, or something else took it */
    TVC_FAILED,                         /* tvcast_error says why */
};

struct tvcast;

struct tvcast *tvcast_open(const struct tvcast_dev *dev, int64_t now);      /* connects at once (the volume is known before anything plays) */
void tvcast_close(struct tvcast *c);                                        /* what we started there is stopped first */
const struct tvcast_dev *tvcast_device(const struct tvcast *c);

/* Plays `url` there (instead of what we played before: the receiver stays). `fmp4`: the HLS segments are fMP4, not MPEG-TS. */
void tvcast_load(struct tvcast *c, const char *url, const char *content_type, const char *title, bool fmp4, int64_t now);
void tvcast_stop(struct tvcast *c, int64_t now);
/* a picture the TV shows with what the next tvcast_load plays (a station's logo): an http(s) address it fetches itself; NULL, "" or anything else = none */
void tvcast_set_image(struct tvcast *c, const char *url);
/* the Content-Type a stream is announced with; `note` is the list's word about it ("AAC 128k") */
const char *tvcast_content_type(const char *url, bool radio, const char *note);

enum tvcast_state tvcast_state(const struct tvcast *c);
const char *tvcast_error(const struct tvcast *c);

/* the device's own volume, 0 .. 100 (-1: not known yet) */
int tvcast_volume(const struct tvcast *c);
bool tvcast_muted(const struct tvcast *c);
void tvcast_set_volume(struct tvcast *c, int percent);
void tvcast_set_muted(struct tvcast *c, bool muted);

/* For the loop: fills *p (false: nothing to poll) and lowers *timeout to the next thing to do; tvcast_pump does it, true = something shown changed. */
bool tvcast_poll(const struct tvcast *c, struct pollfd *p, int64_t now, int *timeout);
bool tvcast_pump(struct tvcast *c, int64_t now);

#endif
