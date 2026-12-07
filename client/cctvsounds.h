#ifndef MELLAGUI_CCTVSOUNDS_H
#define MELLAGUI_CCTVSOUNDS_H

/*
 * The sounds that can be played on a camera's loudspeaker (cctvtalk.c sends them): a few made in code (no sound files: a cat's meow, "kiss-kiss", a bell,
 * a whistle, a siren) and the user's own - every sound file of one folder, decoded by ffmpeg. All of them come out as mono 16 bit samples at 8000 a second,
 * the camera's rate; a file is cut off after CCTV_SOUND_MAX_S.
 */

#include <stddef.h>
#include <stdint.h>

#define CCTV_SOUND_RATE 8000
#define CCTV_SOUND_MAX_S 60
#define CCTV_SOUNDS_MAX 14              /* the built-in ones and the folder's together */

enum { CCTV_SOUND_MEOW, CCTV_SOUND_KISS, CCTV_SOUND_BELL, CCTV_SOUND_WHISTLE, CCTV_SOUND_SIREN, CCTV_SOUND_BUILTIN, CCTV_SOUND_FILE = CCTV_SOUND_BUILTIN };

struct cctv_sound {
    int kind;                           /* CCTV_SOUND_* */
    char name[40];                      /* for its button */
    char path[512];                     /* of a CCTV_SOUND_FILE */
};

/* The user's folder of sounds: cctv-sounds/ beside the list of cameras, or $MELLAGUI_CCTV_SOUNDS. */
void cctv_sounds_dir(const char *conf_path, char *out, size_t cap);

/* The built-in sounds, then the sound files of `dir` (NULL or not there: none) by name; at most `max` (never more than CCTV_SOUNDS_MAX). The number. */
int cctv_sounds_list(const char *dir, struct cctv_sound *out, int max);

/* The samples (to be freed), *n of them. A file needs `ffmpeg` (its path); `wake_fd` (-1 = none) becoming readable gives up. NULL with `err` filled. */
int16_t *cctv_sound_load(const struct cctv_sound *s, const char *ffmpeg, int wake_fd, size_t *n, char *err, size_t errsz);

#endif
