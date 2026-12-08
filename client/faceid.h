/* faceid.h - faces in a picture and whose they are, with two networks run by nn.c:
 *   face_detection_yunet_2023mar.onnx     where the faces are and five points of each (OpenCV Zoo, MIT licence, (c) Shiqi Yu)
 *   face_recognition_sface_2021dec.onnx   128 numbers that describe a face (OpenCV Zoo, Apache 2.0 licence)
 * The files are NOT part of the program: they lie in $MELLAGUI_FACE_MODELS, else ~/.local/share/mellagui/models/. Pictures are RGB, three bytes a point. */
#ifndef MELLAGUI_FACEID_H
#define MELLAGUI_FACEID_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FACEID_PRINT 128
#define FACEID_SAME 0.363f              /* two prints at least this alike are taken for one person (the model makers' number) */

struct faceid;

struct faceid_face {
    float x, y, w, h, score;            /* in the picture's own points */
    float pt[5][2];                     /* the eyes (the one left in the picture first), the nose, the corners of the mouth */
};

const char *faceid_dir(char *buf, size_t cap);
bool faceid_installed(void);          /* both model files can be read */
struct faceid *faceid_open(const char *dir, char *err, size_t cap);
void faceid_close(struct faceid *f);

/* The faces, the biggest first, at most max; -1 = the network failed. */
int faceid_find(struct faceid *f, const uint8_t *rgb, int w, int h, struct faceid_face *out, int max);

/* What describes this face (of length 1). false when the networks failed. */
bool faceid_print(struct faceid *f, const uint8_t *rgb, int w, int h, const struct faceid_face *face, float print[FACEID_PRINT]);

float faceid_alike(const float a[FACEID_PRINT], const float b[FACEID_PRINT]);       /* -1 .. 1 */

/* The pictures of a picture file, or two a second of a video, made by ffmpeg, none wider than 1296. */
struct faceid_pictures;
struct faceid_pictures *faceid_pictures_open(const char *file, const char *ffmpeg);
uint8_t *faceid_pictures_next(struct faceid_pictures *p, int *w, int *h);       /* RGB, the caller frees; NULL at the end */
void faceid_pictures_close(struct faceid_pictures *p);

/* mellagui-cctv --face-test: the faces of a picture or a video (two pictures a second) printed, with how long it took and, when `like` names a
 * picture, how alike each is to the biggest face of that one. */
int faceid_test(const char *file, const char *like, const char *ffmpeg);

#endif
