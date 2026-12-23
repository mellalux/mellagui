#ifndef MELLAGUI_CCTVALARM_H
#define MELLAGUI_CCTVALARM_H

/*
 * Watching the cameras for alarms. What is wanted of each camera is a line "NAME [notify] [record] [sound=S] [scene=ID] [after=ID] [lamp]" of a small file; the WATCHER is a process without a
 * window (mellagui-cctv --watch) that lives while some camera wants something, one for a session. It keeps a session with every such camera, asks to be
 * told its alarms, shows a card ($MELLAGUI_CCTV_NOTIFY, else mellagui-notify) and records the movement into the folder of the recordings: from the
 * alarm until CCTV_AFTER_MS ($MELLAGUI_CCTV_AFTER_MS) after the last one, a file at most CCTV_LONGEST_MS long. A lost connection is made again; a camera
 * that refuses the login is left alone until its line in the list of cameras is changed or the watcher is started anew. The list is read again when its
 * file changes: a camera whose address and login stay keeps its connection (or its refusal).
 *
 * When something moves it can also play a sound on the camera's loudspeaker (cctvsounds.h, by name, spaces written %20; at most one in
 * CCTV_SOUND_EVERY_MS) and run a scene of the smart home (`mellagui-smart --scene ID --notify`, $MELLAGUI_SMART_BIN): `scene` when a movement begins after
 * quiet, `after` when there has been none for CCTV_QUIET_MS ($MELLAGUI_CCTV_QUIET_MS) - also when the watcher ends in between.
 *
 * With `lamp` the camera's own lamp is on (cctvlamp.h) when the camera reports a PERSON at night (sunset to sunrise) and until CCTV_QUIET_MS after the
 * last such report; then it is as it was before. A card says that it was switched on, or that it could
 * not be.
 *
 * With `mail=ADDRESS` a mail with a picture is sent (`mellagui-mail --alert`, $MELLAGUI_CCTV_MAIL_BIN) when the camera reports a PERSON or somebody comes along
 * the path. It waits CCTV_MAIL_WAIT_MS ($MELLAGUI_CCTV_MAIL_WAIT_MS) and is not sent when in that time somebody known was named, or somebody only LEFT along
 * the path; at most one in CCTV_MAIL_EVERY_MS. A card says when it could not be sent.
 *
 * A SECOND mail follows with a series of CCTV_SERIES pictures when the person goes: they left along the path, or the camera has reported no person for CCTV_GONE_MS
 * ($MELLAGUI_CCTV_GONE_MS). The pictures are cut out of the watcher's recording, which for that is made (and kept) even without `record`, and goes on meanwhile.
 *
 * A camera with `mail=` that cannot be reached for CCTV_LOST_MS is told of by a mail with the last picture taken of it (one is kept in XDG_RUNTIME_DIR, taken anew
 * every CCTV_LAST_MS), and by another one when it is back.
 *
 * SOMEBODY IS HOME while the file `cctv-home` is beside the list of cameras (cctv_home_set; `mellagui-cctv --home` / `--away`, the Alarms page, the card's menu):
 * then no mail is sent and arriving's and a stranger's sound are not played (a known person's greeting and leaving's sound are). Without the file: away.
 *
 * A camera can have a PATH (cctvpath.h), kept as `path=X1,Y1,...,X4,Y4`, with actions of its own for each way along it: `leave` / `arrive` (a card),
 * `leave-sound=S` / `arrive-sound=S` and `leave-scene=ID` / `arrive-scene=ID`. While one of them is wanted the watcher watches the camera's small stream
 * all the time (it does not wait for the camera's alarms); the same way is acted on at most once in CCTV_WAY_EVERY_MS.
 *
 * When people are known by their faces (cctvpeople.h), somebody coming along the path is named by a helper process (cctvwho.h) that is started as soon as
 * something of a person's size moves, often before the way is known. Somebody KNOWN gets only their own sound (no card), at once when the name is there, the
 * path not waited for (not within a minute of somebody leaving; once in CCTV_GREET_EVERY_MS). Arriving's card and sound wait for a face at most
 * CCTV_FACE_WAIT_MS; then they go as for no face, and a face found later that nobody known has still gets what is wanted of a STRANGER (`stranger` a card,
 * `stranger-sound=S`). Arriving's scene is run at once, whoever it is. */

#include <stdbool.h>

#include "cctvpath.h"
#include "cctvrec.h"

#define CCTV_AFTER_MS 30000
#define CCTV_LONGEST_MS 300000
#define CCTV_NOTIFY_EVERY_MS 60000      /* at most one card a minute for a camera and a kind of alarm */

#define CCTV_SOUND_EVERY_MS 60000
#define CCTV_QUIET_MS 120000
#define CCTV_SCENES_MAX 10
#define CCTV_WAY_EVERY_MS 20000
#define CCTV_MAIL_WAIT_MS 25000         /* a mail waits this long for the faces to say it is somebody known */
#define CCTV_MAIL_EVERY_MS 300000       /* at most one mail in five minutes for a camera */
#define CCTV_GONE_MS 60000              /* so long without a report of a person: they have gone */
#define CCTV_GONE_GIVE_UP_MS 900000     /* somebody who stays this long gets no second mail */
#define CCTV_FACE_WAIT_MS 3000          /* arriving waits this long for a face ($MELLAGUI_CCTV_FACE_WAIT_MS) */
#define CCTV_GREET_EVERY_MS 300000      /* a known person is greeted at most this often */
#define CCTV_LOST_MS 120000             /* so long without the camera: a mail ($MELLAGUI_CCTV_LOST_MS) */
#define CCTV_LAST_MS 600000             /* how often the picture that goes with that mail is taken anew */
#define CCTV_SERIES 8                   /* pictures of the second mail */

#define CCTV_STRANGER CCTV_WAYS         /* in side[]: a face that nobody known has (it has no scene) */
#define CCTV_SIDES (CCTV_WAYS + 1)

struct cctv_side {                      /* what is done when somebody goes one way along the path */
    bool notify;
    char sound[40], scene[40];          /* "" = none */
};

struct cctv_want {
    bool has_path;
    int path[CCTV_PATH_N];              /* thousandths of the picture */
    struct cctv_side side[CCTV_SIDES];  /* CCTV_LEAVING, CCTV_ARRIVING, CCTV_STRANGER */
    bool notify, record;
    bool lamp;                          /* the camera's lamp for a person at night */
    char sound[40];                     /* "" = none */
    char mail[128];                     /* where a mail with a picture goes, "" = none */
    char scene[40], after[40];          /* smart home scenes (their ids), "" = none */
};

static inline bool cctv_side_wanted(const struct cctv_side *s)
{
    return s->notify || s->sound[0] || s->scene[0];
}

/* Is there a path that something is done about? */
static inline bool cctv_path_wanted(const struct cctv_want *w)
{
    return w->has_path && (cctv_side_wanted(&w->side[CCTV_LEAVING]) || cctv_side_wanted(&w->side[CCTV_ARRIVING]) || cctv_side_wanted(&w->side[CCTV_STRANGER]));
}

/* Is anything at all wanted? */
static inline bool cctv_wanted(const struct cctv_want *w)
{
    return w->notify || w->record || w->lamp || w->mail[0] || w->sound[0] || w->scene[0] || w->after[0] || cctv_path_wanted(w);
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

/* Is somebody home (conf: the list of cameras)? And saying so. */
bool cctv_home(const char *conf);
bool cctv_home_set(const char *conf, bool home);

/* The watcher: returns when nothing is wanted, the Wayland session is gone or it is told to end (SIGTERM / SIGINT). 0, or 1 when another one watches
 * already or it cannot begin. */
int cctv_watch(const char *conf_path, const char *wants_path, const char *dir, const char *ffmpeg);

#endif
