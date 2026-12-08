/* cctvpeople.h - the people mellagui-cctv knows by their faces (faceid.h). A person is a folder of pictures with their name, beside cctv.conf:
 * cctv-people/NAME/ ($MELLAGUI_CCTV_PEOPLE). Any picture put there counts (its biggest face); the program's own are small cuts of the face. */
#ifndef MELLAGUI_CCTVPEOPLE_H
#define MELLAGUI_CCTVPEOPLE_H

#include <stdbool.h>
#include <stddef.h>

#include "faceid.h"

#define CCTV_PEOPLE_MAX 16
#define CCTV_PERSON_PICTURES 32         /* of a person, no more are read */
#define CCTV_PERSON_NAME 40
#define CCTV_NAMED 0.40f                /* a face is a person's when at least this alike to one of their pictures */
#define CCTV_AHEAD 0.08f                /* ... and this much more than to anybody else's */
#define CCTV_VOTES 3                    /* faces that must say the same before the name is told */

struct cctv_people {
    int n;
    struct {
        char name[CCTV_PERSON_NAME];
        int pictures;                   /* the ones a face was found in */
        float print[CCTV_PERSON_PICTURES][FACEID_PRINT];
    } who[CCTV_PEOPLE_MAX];
};

/* What the faces of one coming are said to be. */
struct cctv_tally {
    int faces, votes[CCTV_PEOPLE_MAX];
};

const char *cctv_people_dir(char *buf, size_t cap, const char *conf);
bool cctv_person_name_ok(const char *name);
struct cctv_people *cctv_people_load(struct faceid *f, const char *dir, const char *ffmpeg);     /* the caller frees; NULL = no memory */

/* The person this face is, or -1. */
int cctv_people_who(const struct cctv_people *p, const float print[FACEID_PRINT]);
void cctv_tally_add(struct cctv_tally *t, const struct cctv_people *p, const float print[FACEID_PRINT]);
int cctv_tally_who(const struct cctv_tally *t, const struct cctv_people *p);      /* -1 = nobody is sure enough */

/* For the window (no networks needed): the folders and how many pictures each has; the sound a person is greeted with (NAME/sound). */
int cctv_people_names(const char *dir, char (*name)[CCTV_PERSON_NAME], int *pictures, int max);
void cctv_person_sound(const char *dir, const char *name, char *out, size_t cap);
bool cctv_person_set_sound(const char *dir, const char *name, const char *sound);

/* --learn, --who, --people */
int cctv_people_learn(const char *dir, const char *name, int nfile, char **file, const char *ffmpeg);
int cctv_people_tell(const char *dir, const char *file, const char *ffmpeg);
int cctv_people_print(const char *dir, const char *ffmpeg);

#endif
