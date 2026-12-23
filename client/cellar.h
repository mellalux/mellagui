/* cellar.h - the world of Tom's Cellar: a SECTOR map and the cat who walks in it. No window, no picture.
 *
 * A sector is a simple polygon on the floor plan (x east, y south, metres) with its own floor and ceiling height (z up),
 * light and textures. Its edges are walls; an edge that two sectors share (the same two points) is a PORTAL: it is seen
 * and walked through, with a step up or a lintel where the heights differ. Walls may run at any angle and a sector need
 * not be convex, but it may not have a hole (cut a room round a pillar into several). A corner of one sector that lies on
 * an edge of another must be a point of both, or that edge is a wall (build/cellar-test finds such mistakes).
 */
#ifndef MELLAGUI_CELLAR_H
#define MELLAGUI_CELLAR_H

#include <stdbool.h>

#define CL_EDGES 16             /* corners of one sector */
#define CL_SECTORS 64

#define CL_RADIUS 0.28f         /* the cat: as wide as 2 x this, this tall, the eyes this high above the floor */
#define CL_HEIGHT 0.9f
#define CL_EYE 0.75f
#define CL_STEP 0.4f            /* the highest step walked up */
#define CL_PITCH_MAX 0.6f       /* radians up or down */

enum cl_tex { CL_TEX_BRICK, CL_TEX_STONE, CL_TEX_DIRT, CL_TEX_PLANK, CL_TEX_BEAM, CL_TEX_COAL, CL_TEX_METAL, CL_TEX_RACK, CL_TEX_N };

struct cl_sector {
	float floor, ceil, light;       /* light 0 .. 1 */
	int wall, floor_tex, ceil_tex;  /* CL_TEX_*; `wall` also covers the step and the lintel that lead INTO this sector */
	int n;                          /* corners */
	float x[CL_EDGES], y[CL_EDGES];
	int next[CL_EDGES];             /* the sector beyond the edge from corner i to corner i+1, -1: a wall */
	float turn;                     /* +1 or -1: which side of an edge is outside (from the order of the corners) */
};

struct cl_map {
	int n;
	struct cl_sector s[CL_SECTORS];
	float start_x, start_y, start_yaw;
};

struct cl_player {
	float x, y, z;                  /* z: the paws */
	float vz;
	float yaw, pitch;               /* yaw 0 looks east, positive turns right (south) */
	float bob;                      /* the phase of the gait, radians */
	float bob_k;                    /* 0 standing .. 1 walking */
	int sector;
	bool on_ground;
};

struct cl_input {
	float fwd, strafe;              /* -1 .. 1; strafe positive = to the right */
	bool jump, run;
};

const struct cl_map *cl_map_cellar(void);                       /* the built-in level */
int cl_sector_at(const struct cl_map *m, float x, float y);     /* -1: outside every sector (inside the rock) */
void cl_player_start(const struct cl_map *m, struct cl_player *p);
void cl_player_look(struct cl_player *p, float dyaw, float dpitch);
void cl_player_step(const struct cl_map *m, struct cl_player *p, const struct cl_input *in, float dt);
float cl_player_eye(const struct cl_player *p);                 /* the height of the eyes, with the sway of the gait */

#endif
