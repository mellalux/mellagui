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
 * the lift, the enemies and what was picked up are changed in that copy.
 */
#ifndef MELLAGUI_CELLAR_H
#define MELLAGUI_CELLAR_H

#include <stdint.h>
#include <stdbool.h>

#define CL_EDGES 48             /* corners of one sector */
#define CL_SECTORS 4096
#define CL_ITEMS 160
#define CL_FOES 160
#define CL_DECOS 256            /* trees, bushes and the small things on the furniture */
#define CL_SHOTS 96
#define CL_BURSTS 4

#define CL_SITES 6              /* the buildings to be cleared: the foes' groups 1 .. CL_SITES */
enum cl_skill { CL_KITTEN, CL_CAT, CL_TIGER, CL_SKILLS };     /* how hard: what bites, how many there are */

#define CL_HEALTH 100           /* the cat's, at the start */
#define CL_CORKS_MAX 300
#define CL_BOTTLES_MAX 12
#define CL_CORKS_START 20

#define CL_RADIUS 0.28f         /* the cat: as wide as 2 x this, this tall, the eyes this high above the floor */
#define CL_HEIGHT 0.9f
#define CL_EYE 0.75f
#define CL_STEP 0.4f            /* the highest step walked up */
#define CL_SILL 0.5f            /* a window: under the cat's eye, and lower than the cat is tall, so that it looks out and does not get out */
#define CL_PANE 1.5f
#define CL_WATER_HARM 10        /* what of the cat's life every second in the water takes */
#define CL_LEAF_THICK 0.1f      /* the leaf of a swinging door */
/* (0.85: the lower windows of level files made before) */
#define cl_is_window(h) (((h) > CL_PANE - 0.01f && (h) < CL_PANE + 0.01f) || ((h) > 0.84f && (h) < 0.86f))
#define CL_PITCH_MAX 0.6f       /* radians up or down */

enum cl_tex { CL_TEX_BRICK, CL_TEX_STONE, CL_TEX_DIRT, CL_TEX_PLANK, CL_TEX_BEAM, CL_TEX_COAL, CL_TEX_METAL, CL_TEX_RACK,
              CL_TEX_DOOR, CL_TEX_DOOR_BRASS, CL_TEX_DOOR_RED,
              CL_TEX_GRASS, CL_TEX_COBBLE, CL_TEX_PLASTER, CL_TEX_LOGS, CL_TEX_FENCE,
              CL_TEX_BLANKET, CL_TEX_COVER, CL_TEX_LINEN, CL_TEX_BOOKS, CL_TEX_CABINET,
              CL_TEX_WATER, CL_TEX_OPEN, CL_TEX_ROOF,
              CL_TEX_SILL, CL_TEX_RUG, CL_TEX_OVEN, CL_TEX_SKY,
              CL_TEX_WHITE, CL_TEX_BARREL, CL_TEX_HOB, CL_TEX_COOKER, CL_TEX_GRAVEL, CL_TEX_SAND, CL_TEX_N };  /* (new ones at the end: level files keep the numbers) */

enum cl_kind { CL_PLAIN, CL_DOOR, CL_LIFT, CL_EXIT, CL_WINDOW };   /* EXIT: whoever steps in has won. WINDOW: in a design only, a map's sector is PLAIN */
enum cl_key { CL_KEY_NONE, CL_KEY_BRASS, CL_KEY_RED };
enum cl_move { CL_AT_LOW, CL_RISING, CL_AT_HIGH, CL_FALLING };  /* a closed door is AT_LOW */

/* what lies about */
enum cl_item_kind { CL_IT_KEY, CL_IT_FISH, CL_IT_MILK, CL_IT_CORKS, CL_IT_BOTTLES, CL_IT_LASER, CL_IT_FIZZ, CL_IT_AUTO, CL_IT_MINI, CL_IT_N };

struct cl_item {
	float x, y;
	int kind;                       /* CL_IT_* */
	int key;                        /* CL_IT_KEY: CL_KEY_* */
	bool taken;
	float z;                        /* about the height of the floor it lies on (only matters where there are storeys) */
};

/* The cat's weapons: its own claws, the popgun it starts with, the two found in the cellar. */
enum cl_weapon { CL_W_CLAWS, CL_W_POPGUN, CL_W_LASER, CL_W_FIZZ, CL_W_AUTO, CL_W_MINI, CL_W_N };

/* The enemies, all wound up with a key: a mouse, a big rat, and a tin mouse that throws nuts from afar. They stand until they see the cat (or are
 * hit), then they come. */
enum cl_foe_type { CL_F_MOUSE, CL_F_RAT, CL_F_THROWER, CL_F_GHOST, CL_F_N };
enum cl_foe_state { CL_M_IDLE, CL_M_CHASE, CL_M_BITE, CL_M_THROW, CL_M_BROKEN };

struct cl_foe_kind {
	float r, h, step;               /* as wide as 2 x r, this tall */
	float speed;
	int hp, bite;
};
extern const struct cl_foe_kind cl_foe_kinds[CL_F_N];

struct cl_foe {
	float x, y, z;
	float yaw;
	int type;                       /* CL_F_* */
	int sector;
	int group;                      /* the building it has to be cleared out of (1 ..), or 0 */
	int state;                      /* CL_M_* */
	float drain;                    /* a ghost that touches the cat: seconds not yet taken from its life */
	int hp;
	float timer;                    /* BITE, THROW: seconds since it reared up; CHASE: seconds it has not seen the cat */
	float rest;                     /* seconds until it may rear up again */
	float hurt;                     /* seconds the flash of a hit is still shown */
	float walk;                     /* metres walked: its wheels and its key turn with this */
	bool struck;                    /* BITE, THROW: it has already been tried */
};

/* what flies */
enum cl_shot_kind { CL_SHOT_CORK, CL_SHOT_FIZZ, CL_SHOT_NUT };

struct cl_shot {
	float x, y, z, vx, vy, vz;
	int sector;
	int kind;                       /* CL_SHOT_*: a nut hurts the cat, the others the enemies */
	float age;
	bool live;
	bool pal;                       /* a helper's: it does no harm to the helpers */
};

/* where a champagne cork went off, for the picture */
struct cl_burst {
	float x, y, z, age;
	bool live;
};

#define CL_OVER 40              /* sectors one over another behind one edge: a window on each of 25 floors, and what is over and under them */

struct cl_sector {
	float floor, ceil, light;       /* light 0 .. 1 */
	int wall, floor_tex, ceil_tex;  /* CL_TEX_*; `wall` also covers the step and the lintel that lead INTO this sector */
	int skin;                       /* furniture: CL_TEX_* + 1 of its sides (`wall` is then what stands behind it), else 0 */
	float slope, eave_y;            /* a roof: the floor is `floor` along y = eave_y and rises `slope` metres per metre of y */
	float slope_x, eave_x;          /* (a turned house's roof rises along x too) */
	int n;                          /* corners */
	float x[CL_EDGES], y[CL_EDGES];
	int16_t next[CL_EDGES][CL_OVER];    /* the sectors beyond the edge from corner i to corner i+1 (one over another: storeys), ended by -1; none: a wall */
	float turn;                     /* +1 or -1: which side of an edge is outside (from the order of the corners) */
	float bx0, by0, bx1, by1;       /* the box round its corners: the quick "not here" */
	int kind;                       /* CL_PLAIN ... */
	int key;                        /* a door: the key it needs */
	float low, high;                /* a door: the ceiling closed and open; a lift: the floor down and up */
	float stop, target;             /* a lift that stops on the floors between: their spacing (0: it only goes down and up) and where it is going */
	int dir;                        /* and +1 or -1, the way the next ride takes it */
	float cab;                      /* and the height of its cabin: the ceiling goes with the floor */
	int lift;                       /* a lift's door: the sector of the cabin */
	int how;                        /* a door: CL_DOOR_HINGE, _SLIDE or _RISE */
	int swing;                      /* a hinged one: the edge its leaf hangs on; it always opens to that side (outdoors) */
	int move;                       /* CL_AT_LOW ... */
	float timer;                    /* seconds: how long an open door or a raised lift has been left, or the cat has waited on the lift */
	bool ridden;                    /* a lift: the cat has not stepped off since it last moved */
};

enum cl_deco_kind { CL_DECO_PINE, CL_DECO_TREE, CL_DECO_BUSH, CL_DECO_CANDLE, CL_DECO_JUG, CL_DECO_POT, CL_DECO_LAMP, CL_DECO_FIRE, CL_DECO_N };
struct cl_deco {
	float x, y, z;                  /* a tree's trunk stops whoever walks; a bush does not */
	int kind;
};

/* a helper: a cat of the computer's that keeps by Tom and fights the enemies that have seen him. A shot of Tom's that hits one, his claws
 * or his champagne sends it running off, and it is gone until the helpers are called again (the next level). Its body is a rat's for
 * size (o.type), so that it goes wherever one does. */
#define CL_PALS 2
struct cl_pal {
	struct cl_foe o;                /* where it is, which way it looks, the metres walked */
	float rest;                     /* seconds until it may strike or shoot again */
	float lost;                     /* seconds Tom has been out of its sight */
	float clock;                    /* seconds, for what it does by itself */
	float flee;                     /* > 0: hit by Tom and running off, for this much longer */
	bool gone;                      /* run off: no longer there */
	bool told;                      /* CL_EV_PAL_* has been given */
	int step;                       /* how it looks: 0 standing, 1 and 2 a paw up */
	int head;                       /* 0 ahead, 1 turned to the left of the picture, 2 to the right */
	bool blink;                     /* its eyes are shut */
	float gait, stride;             /* the picture's walk: where in a stride (turns), and how much of one (0 standing .. 1), */
	float turn;                     /* and its head on the way to `head`: -1 .. 1 */
	float face;                     /* the way the picture of it faces, on the way to o.yaw */
};

#define CL_HINGES 128           /* the most swinging doors a level has */
#define CL_NAME 32
/* a building to be cleared: its name, and where the plan shows it. The foes of its group are the ones in it. */
struct cl_site {
	char name[CL_NAME];
	float x, y;
};
struct cl_map {
	int hinge[CL_HINGES], hinges;   /* the sectors of the swinging doors */
	int skill;
	int pals;
	struct cl_pal pal[CL_PALS];
	int decos;
	struct cl_deco deco[CL_DECOS];
	int sites;
	struct cl_site site[CL_SITES];
	int n;
	struct cl_sector s[CL_SECTORS];
	float start_x, start_y, start_yaw;
	float start_z;                  /* (the floor the cat starts on) */
	int items;
	struct cl_item item[CL_ITEMS];
	int foes;
	struct cl_foe foe[CL_FOES];
	struct cl_shot shot[CL_SHOTS];
	struct cl_burst burst[CL_BURSTS];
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
	float wet;                      /* seconds in the water not yet taken from its life */
	int weapon;                     /* CL_W_*, in the paws */
	unsigned owned;                 /* bit CL_W_* */
	int corks, bottles;
	float charge;                   /* the laser's battery, 0 .. CL_CHARGE_MAX: it fills by itself */
};
#define CL_CHARGE_MAX 100.0f
#define CL_CHARGE_SHOT 5.0f     /* a shot of the laser takes this much */
#define CL_CHARGE_RATE 8.0f     /* and this much comes back in a second */

struct cl_input {
	float fwd, strafe;              /* -1 .. 1; strafe positive = to the right */
	bool jump, run;
};

/* an enemy of a level as it is laid out; `from`: the easiest skill that has it */
struct cl_foe_at {
	float x, y;
	int type, from;
	float z;
	int group;                      /* 0 none, else the building (1 ..) that is not clean while it lives */
};

/* A level made of rooms (plain polygons) that touch (the editor's, cellaredit.h): a room, a door, a lift or the way out. */
#define CL_ROOM_CORNERS 12

/* how a door opens. A room keeps it in `top` (nothing else of a door's); CL_DOOR_AUTO: by where it is and whether it is locked. */
enum cl_door { CL_DOOR_AUTO, CL_DOOR_HINGE, CL_DOOR_SLIDE, CL_DOOR_RISE, CL_DOOR_N };

struct cl_room {
	int n;                          /* corners, 3 or more; in order round the room, the walls not crossing */
	float x[CL_ROOM_CORNERS], y[CL_ROOM_CORNERS];   /* metres, all above 0 */
	float floor, height;            /* the ceiling is `height` over the floor (a lift: over its top) */
	float top;                      /* a lift: how high it goes */
	float light;
	int style;                      /* CL_ST_*: the textures */
	int kind, key;                  /* CL_PLAIN ...; a door: CL_KEY_* */
	/* with textures of its own (`look` in the file): built as it is, whatever its style and kind would give. `key` is then what the engine
	 * takes: a lift's stop spacing or a roof's low edge in centimetres too. */
	bool raw;
	float slope_x, slope_y, mid_x, mid_y;   /* (raw: a floor drawn as a slope, `floor` high at (mid_x, mid_y); the cat walks it level) */
	int wall, floor_tex, ceil_tex;  /* CL_TEX_*; `wall` >> 8: furniture's sides */
};

enum cl_style { CL_ST_BRICK, CL_ST_STONE, CL_ST_RACKS, CL_ST_COAL, CL_ST_METAL, CL_ST_EARTH, CL_ST_GARDEN, CL_ST_PATH, CL_ST_HOUSE, CL_ST_LOGS, CL_ST_DECK, CL_ST_WATER, CL_ST_LAND, CL_ST_ROAD, CL_ST_FENCE, CL_ST_WALL,
                CL_ST_COBBLE_ROAD, CL_ST_GRAVEL_ROAD, CL_ST_SAND_ROAD, CL_ST_STONE_ROAD, CL_ST_BRICK_ROAD, CL_ST_PLANK_ROAD, CL_ST_N };
/* a path, of whatever it is laid (plain CL_ST_ROAD is earth) */
#define CL_IS_ROAD(s) ((s) == CL_ST_ROAD || ((s) >= CL_ST_COBBLE_ROAD && (s) <= CL_ST_PLANK_ROAD))
#define CL_WALL_Z 2.6f             /* a wall out of doors */
#define CL_FENCE_Z 0.7f            /* a fence's height: more than a step, less than the eyes */
#define CL_WATER_Z (-0.25f)        /* a river's or a lake's surface under the land's */
#define CL_STOREY 3.0f          /* from one floor of a house to the next */
#define CL_SKY_H 84.0f          /* the top of the outdoors: over a house of 25 floors and its roof */
#define CL_SKY_MIN 80.0f        /* a room that reaches this high has the sky for its ceiling */

/* a piece of furniture against a wall: from a to b along it, the wall at `wall`, the room lying to CL_DIR_* of it */
enum cl_piece_kind { CL_P_BED, CL_P_TABLE, CL_P_TABLE_JUG, CL_P_SOFA, CL_P_CABINET, CL_P_BOOKS, CL_P_STOVE, CL_P_CRATES,
	CL_P_CHAIR, CL_P_LAMP, CL_P_BARREL, CL_P_FIRE, CL_P_BATH, CL_P_TOILET, CL_P_KITCHEN, CL_P_N };
enum cl_dir { CL_DIR_SOUTH, CL_DIR_NORTH, CL_DIR_EAST, CL_DIR_WEST };      /* (south: the wall is north of the room) */
struct cl_piece_at {
	int kind, dir;
	float a, b, wall, z;
};
#define CE_PIECES 512
#define CE_DECOS 256            /* trees and bushes of a level of one's own */
#define CE_ROOFS 32
struct cl_roof_at {                                     /* a house's pitched roof: its outline, and the height of its walls' tops */
	float x0, y0, x1, y1, eave;
};

#define CE_ROUNDS 64            /* rounded corners of a design */
struct cl_round_at { float x, y; int storey; float radius; };
#define CE_STROKES 32           /* rivers, lakes and paths drawn by hand */
#define CE_POINTS 64
struct cl_stroke {
	int style;                      /* CL_ST_WATER or CL_ST_ROAD */
	int lake;                       /* the points are its shore, all inside is filled; else a line `width` wide */
	float width;
	int n;
	float x[CE_POINTS], y[CE_POINTS];
};

#define CE_BRIDGES 32
struct cl_bridge_at {                   /* a bridge from (x0, y0) to (x1, y1), `width` metres wide, laid with a path's material (CL_IS_ROAD) */
	float x0, y0, x1, y1, width;
	int style;
};

#define CE_TURNS 16
struct cl_turn_at {             /* a house that stands turned: the middle of it and by how much (radians). The design keeps it straight */
	float x, y, angle;
};

struct cl_design {
	int turns;
	struct cl_turn_at turn[CE_TURNS];
	int bridges;
	struct cl_bridge_at bridge[CE_BRIDGES];
	char name[CL_NAME];             /* "" none */
	int rooms;
	struct cl_room room[CL_SECTORS];
	int items;
	struct cl_item item[CL_ITEMS];
	int foes;
	struct cl_foe_at foe[CL_FOES];
	int decos;
	struct cl_deco deco[CE_DECOS];
	int roofs;
	struct cl_roof_at roof[CE_ROOFS];
	int rounds;
	struct cl_round_at round[CE_ROUNDS];
	int strokes;
	struct cl_stroke stroke[CE_STROKES];
	int pieces;
	struct cl_piece_at piece[CE_PIECES];
	int sites;                      /* with any: the level is won when all are clean, and it needs no way out */
	struct cl_site site[CL_SITES];
	float start_x, start_y, start_yaw, start_z;
};

void cl_map_design(struct cl_map *m, const struct cl_design *d, int skill);

/* Start on m with what the cat carries from `from` (health, at least half; weapons, ammunition; no keys). NULL: as a new game. */
void cl_player_enter(const struct cl_map *m, struct cl_player *p, const struct cl_player *from);
/* Sectors may lie over each other. The one (x, y) is in for feet at height z: of those there, the highest floor that is not more than a step above z,
 * or else the lowest one. -1: rock. cl_sector_at is the first one in the list, for maps and places with one storey. */
int cl_sector_z(const struct cl_map *m, float x, float y, float z);
int cl_sector_at(const struct cl_map *m, float x, float y);     /* -1: outside every sector (inside the rock) */
void cl_player_start(const struct cl_map *m, struct cl_player *p);
void cl_player_look(struct cl_player *p, float dyaw, float dpitch);
void cl_player_step(const struct cl_map *m, struct cl_player *p, const struct cl_input *in, float dt);

/* what cl_world_step() saw happen (bits) */
#define CL_EV_BRASS 1u          /* a key was picked up */
#define CL_EV_RED 2u
#define CL_EV_WON 4u            /* the cat got out */
#define CL_EV_BITTEN 8u         /* something bit the cat or hit it */
#define CL_EV_DOWN 16u          /* and that was the last of its health */
#define CL_EV_BROKE 32u         /* an enemy fell to pieces */
#define CL_EV_FISH 64u        /* picked up */
#define CL_EV_MILK 128u
#define CL_EV_CORKS 256u
#define CL_EV_BOTTLES 512u
#define CL_EV_LASER 1024u
#define CL_EV_FIZZ 2048u
#define CL_EV_BURST 4096u       /* a champagne cork went off */
#define CL_EV_AUTO 1048576u     /* the automatic was found */
#define CL_EV_MINI 2097152u     /* the minigun was found */
#define CL_EV_WOKE 8192u        /* an enemy has noticed the cat */
#define CL_EV_THREW 16384u      /* a nut was thrown */
#define CL_EV_PAL_0 4194304u    /* Tom hit a helper, and it runs: the grey one */
#define CL_EV_PAL_1 8388608u    /* the black one */

/* The doors, the lift, what lies about, the enemies and what flies: call after cl_player_step with the same dt. */
unsigned cl_world_step(struct cl_map *m, struct cl_player *p, float dt);

#define CL_KEY_LIFT 9           /* a door with this key is a lift's: it opens when the cabin stands behind it */
#define CL_KEY_CLEAR 10         /* a door with the key CL_KEY_CLEAR + g opens when no enemy of the group g is left */

enum cl_use { CL_USE_NOTHING, CL_USE_DOOR, CL_USE_LIFT, CL_USE_NEEDS_BRASS, CL_USE_NEEDS_RED, CL_USE_NEEDS_CLEAR };
int cl_left(const struct cl_map *m, int group);                  /* enemies of a group still going (0: of any group) */
/* The level's buildings to be cleared, 0 .. m->sites - 1 (bit i of a mask): their names, where they are on the plan, which have nobody left,
 * and taking the enemies of those out of a world just loaded (a game gone on with). The world is won when all are clean. */
const char *cl_site_name(const struct cl_map *m, int site);
void cl_site_at(const struct cl_map *m, int site, float *x, float *y);
unsigned cl_sites_clean(const struct cl_map *m);
void cl_clear_sites(struct cl_map *m, unsigned mask);
int cl_use(struct cl_map *m, const struct cl_player *p);        /* the paw on the door or the lift in front */
/* A lift with stops, while the cat stands on it: its floors are numbered as the house's (1 the ground floor, 0 the cellar). False: not on one. */
bool cl_lift_floors(const struct cl_map *m, const struct cl_player *p, int *lowest, int *highest, int *now);
bool cl_lift_to(struct cl_map *m, const struct cl_player *p, int floor);        /* its button: true when it sets off */

/* The weapon in the paws. False while it is still loading or has nothing to shoot. An enemy near the middle of the view is aimed at, up or down,
 * as in the games of the time. */
bool cl_fire(struct cl_map *m, struct cl_player *p);
void cl_pals(struct cl_map *m, const struct cl_player *p, int n);     /* n helpers (0 .. CL_PALS) beside the cat; a level is loaded with none */
/* Take a weapon the cat owns into its paws. */
bool cl_select(struct cl_player *p, int weapon);
/* The next (step 1) or the one before (-1) that the cat owns and can shoot with. */
void cl_cycle(struct cl_player *p, int step);
bool cl_loaded(const struct cl_player *p, int weapon);    /* is there anything to shoot it with? */
/* Is the straight line from a (in sector `at`) to b free of walls, floors, ceilings and closed doors? */
/* The whole straight face of sector `s` that lies along the line of an edge from (ax, ay) to (bx, by) (an edge is cut where others have
 * corners, so one face may be several edges): *x, *y its end on a's side, *ex, *ey to the other end. */
void cl_face(const struct cl_sector *s, float ax, float ay, float bx, float by, float *x, float *y, float *ex, float *ey);
/* A swinging door shut, on the face it opens from (s->swing): from its hinge (x, y) along (ex, ey). The hinges are on the left as seen
 * from the side the leaf opens to, the outdoors. */
bool cl_hung(const struct cl_sector *s, float *x, float *y, float *ex, float *ey);
/* The leaf of swinging door `s` while it is not shut: from its hinge (x, y) to its free edge (x + ex, y + ey), between s->floor and s->high.
 * It is solid: bodies, corks and sight stop at it. False: no leaf stands free. */
bool cl_leaf(const struct cl_sector *s, float *x, float *y, float *ex, float *ey);
bool cl_sees(const struct cl_map *m, int at, float ax, float ay, float az, float bx, float by, float bz);
int cl_foes_left(const struct cl_map *m);

/* The camera of the third person view: behind the cat and a little over its eyes, pulled in where a wall, a door, a step or a low ceiling is
 * in the way. Returns how far behind it got (metres; under CL_CHASE_NEAR there is no room to see the cat). */
#define CL_CHASE 2.1f
#define CL_CHASE_NEAR 0.7f
float cl_chase(const struct cl_map *m, const struct cl_player *p, float *x, float *y, float *z, int *sector);

float cl_player_eye(const struct cl_player *p);                 /* the height of the eyes, with the sway of the gait */

#endif
