/*
 * photofaces.h - the faces of mellagui-photos' pictures: a thread of its own goes through the pictures it is given (faceid.h: YuNet finds them,
 * SFace describes them), keeps what it found in $XDG_CACHE_HOME/mellagui/photos/faces.tsv (a line a picture, also for a picture without faces, so
 * that it is not looked at again) and a small cut of every face as a JPEG beside it (faces/HASH-N.jpg). A picture it decodes anyway also becomes
 * its square for the grid (photothumb.h), so the pictures it went through scroll in at once.
 *
 * Grouping the faces into people (pf_group) and the names (people.tsv in the config folder: a name and what that person's faces look like on average)
 * are for the window's thread. The people mellagui-cctv knows (cctvpeople.h: the folders of cctv-people/) name the groups that look like them.
 */
#ifndef LM_PHOTOFACES_H
#define LM_PHOTOFACES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "faceid.h"

#define PF_MAX 12                       /* faces of one picture, the biggest */
#define PF_SAME 0.42f                   /* a face joins a group when it is this alike to the group's average (faceid's own 0.363 joins too many) */
#define PF_CROP 128                     /* the cut of a face, square */

struct pf_face {
    float x, y, w, h;                   /* 0..1 of the picture, the way it is shown */
    float score;
    float print[FACEID_PRINT];
};

struct pf_result {                      /* what the thread found in one picture */
    char *path;
    int64_t mtime, size;
    int n;                              /* -1: the picture could not be read */
    struct pf_face f[PF_MAX];
};

bool pf_installed(void);                /* the two models are there */
/* The pictures to look at, in this order (the list replaces the one before; the one being looked at is finished). */
void pf_want(char *const *paths, const int64_t *mtime, const int64_t *size, int n);
int pf_left(void);                      /* pictures still to look at (with the one being looked at) */
bool pf_failed(char *msg, size_t cap);  /* the networks could not be opened */
/* What was found since the last call (a malloc'd array, *n of them); free each with pf_result_free. */
struct pf_result *pf_take(int *n);
void pf_result_free(struct pf_result *r);
/* The people of the cameras, once the thread has read them (NULL before; it does not change afterwards). */
const struct cctv_people *pf_camera_people(void);

/* The store (any thread): every result kept, one call a picture. */
typedef void (*pf_each)(void *ctx, const struct pf_result *r);
void pf_load(pf_each fn, void *ctx);
void pf_crop_path(const char *path, int64_t mtime, int64_t size, int i, char *out, size_t n);

/* base64 of a print (for people.tsv); out needs 700 bytes. */
void pf_print_enc(const float print[FACEID_PRINT], char *out);
bool pf_print_dec(const char *s, float print[FACEID_PRINT]);

/* Grouping: faces (their prints, n of them) into groups; group[i] = the group of face i, groups numbered from 0 by size (the biggest first).
 * Returns how many groups. */
int pf_group(const float (*print)[FACEID_PRINT], const float *score, int n, int *group);

#endif
