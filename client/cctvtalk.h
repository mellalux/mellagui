#ifndef MELLAGUI_CCTVTALK_H
#define MELLAGUI_CCTVTALK_H

/*
 * Talking to a network camera: the computer's microphone goes to the camera's loudspeaker (DVRIP "OPTalk", dvrip.h dv_talk_*). A thread with a session of
 * its own does it all - the microphone (audiocap.c, `parec`), the login, the sound turned into 8000 samples a second A-law and sent as it arrives -
 * so the window never waits. Free it to stop: the microphone is closed, the camera told to stop and the connection ended.
 *
 * The microphone is open only while this exists. It ends by itself after CCTV_TALK_MAX_MS (a microphone nobody remembers is not left open), when the
 * camera goes away or refuses; `msg` then says why. A refused login is not repeated (cameras lock accounts).
 */

#include <stdbool.h>

#include "cctvrec.h"
#include "cctvsounds.h"

#define CCTV_TALK_MAX_MS (5 * 60 * 1000)

enum { CCTV_TALK_STARTING, CCTV_TALK_ON, CCTV_TALK_ENDED };

struct cctv_talk_state {
    int state;                          /* CCTV_TALK_* */
    int level;                          /* the loudness of the last moments, 0..100 */
    bool failed;                        /* ENDED because something went wrong (msg says what) */
    char msg[160];
};

struct cctv_talk;

struct cctv_talk *cctv_talk_start(const struct cctv_target *target);
/* The same, with a sound in place of the microphone (cctvsounds.h; a file is decoded by `ffmpeg` in the thread): it ends by itself when the sound has been
 * played. `level` is the loudness of what is being sent. */
struct cctv_talk *cctv_talk_play(const struct cctv_target *target, const struct cctv_sound *sound, const char *ffmpeg);
void cctv_talk_state(struct cctv_talk *t, struct cctv_talk_state *out);
/* Ends it, waits for the thread and frees it. */
void cctv_talk_free(struct cctv_talk *t);

#endif
