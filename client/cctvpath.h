#ifndef MELLAGUI_CCTVPATH_H
#define MELLAGUI_CCTVPATH_H

/*
 * The path in a camera's picture that people take between the door and the way out, and who goes along it, which way. The cameras raise their alarms
 * without a direction and late (somebody coming in is at the door by then), so this computer watches the picture itself, all the time.
 *
 * A path is two sides, each a line from its DOOR end to its EXIT end: {door1 x, y, exit1 x, y, door2 x, y, exit2 x, y} in thousandths of the picture.
 *
 * The detector (struct cctv_walk) is given grey pictures of CCTV_PATH_W x CCTV_PATH_H one after another; the first second of them only makes the scene
 * (each picture moves it a few grey levels at most, so that snow or somebody passing by then does not stay in it), and the scene follows slow changes.
 * A pixel counts when it has differed from the scene in three new pictures in a row (a picture given twice is not a new one): snow and rain falling
 * past the camera's lamp are long bright streaks all over the picture, but somewhere else in the next one. What counts is grouped into shapes, each
 * followed from picture to picture; the place a shape stands on (the middle of its
 * lowest part) is what counts, and it is told of once at most, when it is on the path or next to it. The two ways are not alike:
 * ARRIVING has to be told at once, before the door is reached: a shape first seen at the exit end (not just anywhere far off: chairs stand there) that
 * has moved CCTV_MOVED of the picture's height towards the door. LEAVING is only so when somebody gets away (people step out of the door and go back in):
 * a shape that has been in the door's half and gets near the exit end.
 * A shape that touches the left or right side of the picture tells nothing (its lowest visible part may be a shoulder), and one whose top sinks while its
 * foot rises has lost its legs from sight, it does not walk away.
 *
 * The follower (struct cctv_follow) is a thread with a connection of its own to the camera's SMALL stream; ffmpeg decodes it for as long as it runs.
 * A refused login ends it: nothing more is tried.
 */

#include <stdbool.h>
#include <stdint.h>

#include "cctvrec.h"

#define CCTV_PATH_W 320
#define CCTV_PATH_H 240
#define CCTV_PATH_N 8                   /* numbers of a path */
#define CCTV_MOVED 0.065

enum { CCTV_LEAVING, CCTV_ARRIVING, CCTV_WAYS };

/* A further bit of cctv_walk_picture: something as big as a person has come into view and moves (once for each such thing). It comes before the ways are
 * known: time to look at faces. */
#define CCTV_SOMEBODY (1u << CCTV_WAYS)
#define CCTV_SOMEBODY_CELLS 100
#define CCTV_SOMEBODY_MOVED 0.12

struct cctv_walk;

struct cctv_walk *cctv_walk_new(const int path[CCTV_PATH_N]);
/* The next picture: bit 1 << CCTV_LEAVING and / or 1 << CCTV_ARRIVING when something is now known to go that way, else 0. */
unsigned cctv_walk_picture(struct cctv_walk *c, const uint8_t *grey);
void cctv_walk_free(struct cctv_walk *c);

struct cctv_follow;

/* Everything given is copied. NULL when the thread cannot be started. */
struct cctv_follow *cctv_follow_start(const struct cctv_target *target, const int path[CCTV_PATH_N], const char *ffmpeg);
/* What was seen since the last call, as bits like cctv_walk_picture. */
unsigned cctv_follow_take(struct cctv_follow *f);
void cctv_follow_free(struct cctv_follow *f);

/* Try the detector on a video file: prints "12.3 leaving" lines (verbose: also where the shapes are). 0, or 1 when the file cannot be read. */
int cctv_path_test(const char *file, const int path[CCTV_PATH_N], const char *ffmpeg, bool verbose);

/* "155,948,481,422,455,1000,604,450" -> path; false when it is no such thing or too small to have a direction. */
bool cctv_path_parse(const char *text, int path[CCTV_PATH_N]);

#endif
