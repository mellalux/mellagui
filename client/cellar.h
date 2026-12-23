/* cellar.h - the world of Tom's Cellar: a SECTOR map and the cat who walks in it. No window, no picture.
 *
 * A sector is a simple polygon on the floor plan (x east, y south, metres) with its own floor and ceiling height (z up),
 * light and textures. Its edges are walls; an edge that two sectors share (the same two points) is a PORTAL: it is seen
 * and walked through, with a step up or a lintel where the heights differ. Walls may run at any angle and a sector need
 * not be convex, but it may not have a hole (cut a room round a pillar into several). A corner of one sector that lies on
 * an edge of another must be a point of both, or that edge is a wall (build/cellar-test finds such mistakes).
 *
 * A DOOR is a sector whose ceiling lies on its floor until it is opened; a LIFT is one whose floor moves between two
 * heights. The map that cl_map_cellar() returns is the level as it starts: a game keeps a COPY of it, and the doors,
 * the lift and the keys taken are changed in that copy.
 */
#ifndef MELLAGUI_CELLAR_H
#define MELLAGUI_CELLAR_H

#include <stdbool.h>

#define CL_EDGES 16             /* corners of one sector */
#define CL_SECTORS 64
#define CL_ITEMS 8
#define CL_MICE 16
#define CL_CORKS 8

#define CL_HEALTH 100           /* the cat's, at the start */
#define CL_RELOAD 0.45f         /* seconds between two corks */
#define CL_BITE 8               /* what one bite of a mouse takes */
#define CL_MOUSE_HP 3           /* corks that break a mouse */
#define CL_MOUSE_R 0.22f        /* a mouse: as wide as 2 x this, this tall */
#define CL_MOUSE_H 0.45f

#define CL_RADIUS 0.28f         /* the cat: as wide as 2 x this, this tall, the eyes this high above the floor */
#define CL_HEIGHT 0.9f
#define CL_EYE 0.75f
#define CL_STEP 0.4f            /* the highest step walked up */
#define CL_PITCH_MAX 0.6f       /* radians up or down */

enum cl_tex { CL_TEX_BRICK, CL_TEX_STONE, CL_TEX_DIRT, CL_TEX_PLANK, CL_TEX_BEAM, CL_TEX_COAL, CL_TEX_METAL, CL_TEX_RACK,
              CL_TEX_DOOR, CL_TEX_DOOR_BRASS, CL_TEX_DOOR_RED, CL_TEX_N };

enum cl_kind { CL_PLAIN, CL_DOOR, CL_LIFT, CL_EXIT };         /* EXIT: whoever steps in has won */
enum cl_key { CL_KEY_NONE, CL_KEY_BRASS, CL_KEY_RED };
enum cl_move { CL_AT_LOW, CL_RISING, CL_AT_HIGH, CL_FALLING };  /* a closed door is AT_LOW */

struct cl_item {
	float x, y;
	int key;                        /* CL_KEY_* */
	bool taken;
};

/* a wind-up mouse: it stands until it sees the cat (or a cork hits it), then it comes and bites */
enum cl_foe { CL_M_IDLE, CL_M_CHASE, CL_M_BITE, CL_M_BROKEN };

struct cl_mouse {
	float x, y, z;
	float yaw;
	int sector;
	int state;                      /* CL_M_* */
	int hp;
	float timer;                    /* BITE: seconds since it reared up; CHASE: seconds it has not seen the cat */
	float rest;                     /* seconds until it may rear up again */
	float hurt;                     /* seconds the flash of a hit is still shown */
	float walk;                     /* metres walked: its wheels and its key turn with this */
	bool bitten;                    /* BITE: this bite has already been tried */
};

struct cl_cork {
	float x, y, z, vx, vy, vz;
	int sector;
	float age;
	bool live;
};

struct cl_sector {
	float floor, ceil, light;       /* light 0 .. 1 */
	int wall, floor_tex, ceil_tex;  /* CL_TEX_*; `wall` also covers the step and the lintel that lead INTO this sector */
	int n;                          /* corners */
	float x[CL_EDGES], y[CL_EDGES];
	int next[CL_EDGES];             /* the sector beyond the edge from corner i to corner i+1, -1: a wall */
	float turn;                     /* +1 or -1: which side of an edge is outside (from the order of the corners) */
	int kind;                       /* CL_PLAIN ... */
	int key;                        /* a door: the key it needs */
	float low, high;                /* a door: the ceiling closed and open; a lift: the floor down and up */
	int move;                       /* CL_AT_LOW ... */
	float timer;                    /* seconds: how long an open door or a raised lift has been left, or the cat has waited on the lift */
	bool ridden;                    /* a lift: the cat has not stepped off since it last moved */
};

struct cl_map {
	int n;
	struct cl_sector s[CL_SECTORS];
	float start_x, start_y, start_yaw;
	int items;
	struct cl_item item[CL_ITEMS];
	int mice;
	struct cl_mouse mouse[CL_MICE];
	struct cl_cork cork[CL_CORKS];
};

struct cl_player {
	float x, y, z;                  /* z: the paws */
	float vz;
	float yaw, pitch;               /* yaw 0 looks east, positive turns right (south) */
	float bob;                      /* the phase of the gait, radians */
	float bob_k;                    /* 0 standing .. 1 walking */
	int sector;
	bool on_ground;
	unsigned keys;                  /* bit CL_KEY_* */
	bool won;
	int health;                     /* 0: down */
	float reload;                   /* seconds until the gun takes the next cork */
	float hurt;                     /* seconds the red of a bite is still shown */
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

/* what cl_world_step() saw happen (bits) */
#define CL_EV_BRASS 1u          /* a key was picked up */
#define CL_EV_RED 2u
#define CL_EV_WON 4u            /* the cat got out */

#define CL_EV_BITTEN 8u         /* a mouse bit the cat */
#define CL_EV_DOWN 16u          /* and that was the last of its health */
#define CL_EV_BROKE 32u         /* a mouse fell to pieces */

/* The doors, the lift, the keys on the floor, the mice and the corks: call after cl_player_step with the same dt. */
unsigned cl_world_step(struct cl_map *m, struct cl_player *p, float dt);

enum cl_use { CL_USE_NOTHING, CL_USE_DOOR, CL_USE_LIFT, CL_USE_NEEDS_BRASS, CL_USE_NEEDS_RED };
int cl_use(struct cl_map *m, const struct cl_player *p);        /* the paw on the door or the lift in front */

/* The popgun. False while it is still loading. A mouse near the middle of the view is aimed at, up or down, as in the games of the time. */
bool cl_fire(struct cl_map *m, struct cl_player *p);
/* Is the straight line from a (in sector `at`) to b free of walls, floors, ceilings and closed doors? */
bool cl_sees(const struct cl_map *m, int at, float ax, float ay, float az, float bx, float by, float bz);
int cl_mice_left(const struct cl_map *m);

float cl_player_eye(const struct cl_player *p);                 /* the height of the eyes, with the sway of the gait */

#endif
