/* cctvperson.h - the card of mellagui-cctv that adds a person, or more pictures of one, without a terminal: a name, and a video or a picture chosen from
 * a list (wlpicker.h). The faces are cut out by `mellagui-cctv --learn` in a process of its own (cctvpeople.h), so the window goes on meanwhile. */
#ifndef MELLAGUI_CCTVPERSON_H
#define MELLAGUI_CCTVPERSON_H

#include <limits.h>
#include <stdio.h>
#include <sys/types.h>

#include "cctvpeople.h"
#include "wlcard.h"
#include "wlclip.h"
#include "wlpicker.h"
#include "wlwin.h"

struct cctv_person_card {
    bool open;
    bool known;                         /* the name is given: more pictures of this one */
    char name[64];                      /* (the field) */
    char file[PATH_MAX];                /* the other field: the path */
    int focus;                          /* 0 the name, 1 the file */
    struct wlpicker pick;
    struct wlcard card;
    char conf[PATH_MAX], people[PATH_MAX], home[PATH_MAX], start[PATH_MAX];
    pid_t pid;                          /* the process that cuts the faces, 0 = none */
    int fd;
    char out[8192];
    size_t len;
    bool made;                          /* the person's folder was not there before */
    bool done;                          /* what was asked is done: msg says how it went */
    char learning[CCTV_PERSON_NAME];    /* whom the process learns */
    int added;
    char msg[200];
    bool bad;                           /* msg says what is wrong */
    int hot, down;                      /* the card's buttons */
};

/* `name` NULL = a new person. `conf` = the list of cameras, `folder` = where the list of files begins (the recordings). */
void cctvperson_open(struct cctv_person_card *c, const char *conf, const char *name, const char *folder);
void cctvperson_close(struct cctv_person_card *c);      /* also stops a process that runs */

/* A process runs: cctvperson_tick() has to be asked. true = paint again. */
bool cctvperson_busy(const struct cctv_person_card *c);
bool cctvperson_tick(struct cctv_person_card *c);

/* The events; the card closes itself (c->open turns false). */
void cctvperson_paint(struct cctv_person_card *c, struct wlwin *w, double px, double py);
void cctvperson_key(struct cctv_person_card *c, struct wlwin *w, struct wlclip *clip, uint32_t ks);
void cctvperson_pointer(struct cctv_person_card *c, struct wlwin *w, uint32_t op, const union lm_arg *args, double px, double py);
void cctvperson_dump(struct cctv_person_card *c, struct wlwin *w, FILE *out);

#endif
