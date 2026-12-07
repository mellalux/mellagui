#ifndef MELLAGUI_CCTVALARM_H
#define MELLAGUI_CCTVALARM_H

/*
 * Watching the cameras for alarms. What is wanted of each camera is a line "NAME [notify] [record] [sound=S] [scene=ID] [after=ID]" of a small file; the WATCHER is a process without a
 * window (mellagui-cctv --watch) that lives while some camera wants something, one for a session. It keeps a session with every such camera, asks to be
 * told its alarms, shows a card ($MELLAGUI_CCTV_NOTIFY, else mellagui-notify) and records the movement into the folder of the recordings: from the
 * alarm until CCTV_AFTER_MS ($MELLAGUI_CCTV_AFTER_MS) after the last one, a file at most CCTV_LONGEST_MS long. A lost connection is made again; a camera
 * that refuses the login is left alone until its line in the list of cameras is changed or the watcher is started anew. The list is read again when its
 * file changes: a camera whose address and login stay keeps its connection (or its refusal).
 *
 * When something moves it can also play a sound on the camera's loudspeaker (cctvsounds.h, by name, spaces written %20; at most one in
 * CCTV_SOUND_EVERY_MS) and run a scene of the smart home (`mellagui-smart --scene ID --notify`, $MELLAGUI_SMART_BIN): `scene` when a movement begins after
 * quiet, `after` when there has been none for CCTV_QUIET_MS ($MELLAGUI_CCTV_QUIET_MS) - also when the watcher ends in between.
 */

#include <stdbool.h>

#include "cctvrec.h"

#define CCTV_AFTER_MS 30000
#define CCTV_LONGEST_MS 300000
#define CCTV_NOTIFY_EVERY_MS 60000      /* at most one card a minute for a camera and a kind of alarm */

#define CCTV_SOUND_EVERY_MS 60000
#define CCTV_QUIET_MS 120000
#define CCTV_SCENES_MAX 10

struct cctv_want {
    bool notify, record;
    char sound[40];                     /* "" = none */
    char scene[40], after[40];          /* smart home scenes (their ids), "" = none */
};

/* Is anything at all wanted? */
static inline bool cctv_wanted(const struct cctv_want *w)
{
    return w->notify || w->record || w->sound[0] || w->scene[0] || w->after[0];
}

struct cctv_scene {
    char id[40], name[48];
};

/* The scenes the smart home program knows (`--scenes`: it reads its own file, nothing goes to the cloud); their number, at most `max`. */
int cctv_scenes_list(struct cctv_scene *out, int max);

/* want[i] = what the file says about the camera called name[i] (nothing when it is not there). */
void cctv_wants_load(const char *path, const char *const *name, struct cctv_want *want, int n);
/* Writes the file (0600). False when that fails. */
bool cctv_wants_save(const char *path, const char *const *name, const struct cctv_want *want, int n);

/* The watcher: returns when nothing is wanted, the Wayland session is gone or it is told to end (SIGTERM / SIGINT). 0, or 1 when another one watches
 * already or it cannot begin. */
int cctv_watch(const char *conf_path, const char *wants_path, const char *dir, const char *ffmpeg);

#endif
