/*
 * mellagui-tom: Tom, the cat of the Matrix room, lives on the desktop: he sits, walks, runs, hops, washes, stretches and sleeps.
 *
 * He is a small see-through window (app id "mellagui.tom") that the compositor keeps on the floor - the bottom edge of the first screen (above a
 * dock that does not hide) - and paints him over the windows, the panel and the dock (src/wm_pet.c). Only the cat himself takes
 * the pointer (the input region follows his picture): a left press on him picks him up by the scruff - the compositor carries the window and sends
 * `held`, he hangs and swings (G_HELD), and falls when let go. Everything else goes to what is under him. The setting `tom` starts and ends the program. Where he is is his own business: the width of the floor comes from the
 * read-only setting `tom-span`, the dock that is out from `tom-dock`, and he tells the compositor where to put the window (along the floor and above
 * it) with mellagui_menu_v1's `place`. A dock that comes out under him throws him into the air and he lands on it; when it goes, he drops.
 *
 * He climbs onto the windows too: mellagui_menu_v1's `ledges` says which window tops are free, he leaps onto one, lives there for a while, rides
 * along when the window moves, leaps down again - and falls when the window goes (closed, minimized, covered, another workspace).
 *
 * And he minds the pointer (`pointer`, brain_pointer / brain_mind): sitting or lying he watches it, one that darts about near him he may chase and
 * jump at (T_CHASE), one that goes back and forth over him strokes him (purr, hearts; client/meow.c's sounds, with the `sound` setting on), and when
 * it has not moved for minutes he goes to sleep.
 *
 * The picture is client/matrixcat.c's cat, seen from a camera a little above him; the alpha comes from asking for every ray twice, over black and
 * over white. What he does is a small simulation of its own (`brain_step`).
 *
 *   mellagui-tom [--seed N]
 *   mellagui-tom --selftest                  checks of the behaviour and of the picture
 *   mellagui-tom --shot FILE.ppm POSE        a picture over a grey checkerboard: sit | walk | run | lie | hop | left | behind | loose |
 *                                            loose-left | low | wash | stretch | sleep
 *   mellagui-tom --bench                     how long a frame takes
 */
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "theme.h"
#include "wlwin.h"
#include "audiocap.h"
#include "matrixcat.h"
#include "meow.h"
#include "tombeat.h"
#include "tombowl.h"
#include "tomtree.h"
#include "tomsnow.h"
#include "tomumbrella.h"
#include "wlwin.h"
#include "../src/font.h"
#include "../src/protocol.h"
#include "../src/util.h"
#include "../src/wlc.h"
#include "cliutil.h"
#include "../src/lang.h"

#define TOM_W 240                       /* the window, logical pixels */
#define TOM_H 184
#define FLOOR_ROW (TOM_H - 20)          /* the row of the floor under him */
#define PPM 140.0f                      /* pixels a metre at his distance */
#define CAM_D 6.0f                      /* the camera: this far in front of him ... */
#define CAM_H 0.9f                      /* ... and this high, so the floor under him is seen (the shadow) */
#define PI_F 3.14159265f
#define WALK_MS 0.42f                   /* metres a second */
#define RUN_MS 1.15f
#define TURN_RS 2.4f                    /* radians a second when he turns round */
#define GRAVITY 1500.0f                 /* pixels a second a second */
#define TOSS_OVER 46.0f                 /* a toss carries him this far above where he lands */
#define PAWS_UP 14.0f                   /* his paws are this far above the window's bottom edge */
#define LEDGE_MAX 24
#define LEDGE_IN 40.0f                  /* on a window top his middle stays this far from the ends of the free stretch */
#define NONE (-1000.0f)                 /* nothing under him */
#define STROKE_RUN 6.0f                 /* a stroke: the pointer went this far one way before it turned ... */
#define STROKE_FAR 170.0f               /* ... or this far over him in all */
#define GRIP_X 180.0f                   /* climbing and facing right, his paws are at this column of his window (facing left: TOM_W - GRIP_X) */
#define PAWS_HIGH 138.0f                /* ... and the upper ones this high above its bottom */
#define CLIMB_REACH 320.0f              /* a window whose bottom is further above him than this cannot be got hold of */
#define SPRING_BACK 92.0f               /* he springs at a side from this far off it */
#define BATTERY_LOW 15                  /* per cent */
#define MUSIC_HEARD 5                   /* looks in a row (every 2 s) with sound playing before he takes it for music: a click or a meow is not */
#define LOUD 60.0f                      /* a level (RMS of 32767) that is something to hear */
#define NOD_BEATS 1.75f                 /* beats a second he moves to when the beat of what plays is not known */
#define DANCE_BEATS 8.0f                /* beats of one way of dancing before he changes to another */
#define BREAK_CHANCE 0.4f               /* ... and how often the next phrase is break dancing on the floor: a spin, and a freeze on its last two beats */
#define FRIGHT_AGAIN 20.0f              /* seconds before he starts at a notification again */
#define BEG_AGAIN 300.0f                /* ... and before he asks about an empty battery again (stroked: twice that) */
#define CLIMB_SPEED 78.0f               /* pixels a second up a side */
#define CLIMB_TURN 0.16f                /* climbing, seen from the side, a little of his front towards the viewer */
#define HELD_YAW (PI_F + 1.20f)         /* held up, he is seen a little from the side: the pinched scruff shows */
#define TAIL_YAW 0.80f                  /* held by the tail, he is seen from the side, his belly a little towards the viewer */
#define SULK_S 45.0f                    /* after being held by the tail he bears a grudge this long (and up to half as long again) */

/* ---- what he does ------------------------------------------------------------------------------------------------------------ */

/* on his feet (or sitting) on something; startled by the ground coming up; about to drop; flying; landing */
enum { G_STAND, G_STARTLE, G_SLIP, G_FLY, G_LAND, G_HELD, G_CLIMB, G_BALL };
enum { WX_DRY = 0, WX_RAIN, WX_SNOW };

enum { T_SIT, T_RISE, T_TURN, T_GO, T_ROUND, T_SETTLE, T_LIE_DOWN, T_LIE, T_GET_UP, T_HOP, T_WASH, T_BOW, T_LEAP, T_CHASE, T_CLIMB, T_DESCEND, T_FRIGHT, T_BEG, T_DANCE, T_STALK, T_SPOT, T_BALL, T_BAT, T_EAT, T_STATES };
static const char *const state_name[T_STATES] = { "sit", "rise", "turn", "go", "round", "settle", "lie-down", "lie", "get-up", "hop", "wash", "stretch", "leap", "chase", "climb", "descend", "fright", "beg", "dance", "stalk", "spot", "ball", "bat", "eat" };

/* a free stretch of a window's top (menu.h `ledges`): the window's id, its left edge, the stretch, the top's height above the screen's bottom, the
 * right edge, the bottom's height, and which sides are free to climb (1 left, 2 right) */
struct ledge { int id; float wx, x0, x1, top, wr, bot; int sides; };

/* a mouse of the hunt (menu.h `crowd`): its window's left edge from its footing's left edge (the floor's, or the window's it stands on), its height above
 * that footing, which footing, the window's width, and how fast it goes along it (pixels a second, from the news) */
struct prey { float x, y, w; int on; float speed, seen_x, seen_t; };
#define PREY_MAX 8
#define STALK_PXS 42.0f                 /* the hunting walk, pixels a second (he is not noticed by a mouse until he is near) */
#define LUNGE_FROM 190.0f               /* he lunges from this far (middle to middle) */

struct brain {
	uint32_t rng;
	int state;
	float time;                     /* seconds in this state */
	float wait;                     /* how long a sit / a lie lasts */
	float x, target;                /* left edge of the window, pixels from the left end of the floor */
	float span;                     /* the width of the floor, pixels */
	float yaw, goal;                /* the way he faces; where a turn ends */
	float stand, lie, walk, run, air, crouch, tuck, stretch, dist;
	int hops;
	bool greeted;                   /* the first thing he does has been decided */
	float z, vz;                    /* how high above the screen's bottom the window is, pixels, and how fast that grows */
	float dock_x0, dock_x1, dock_top;       /* the dock that is out: its ends along the floor and the height of its icons' tops (0 = none) */
	float swap, swap_to, loose, loose_to, low, low_to;      /* the tail: which side, wrapped or loose, up or low */
	float wash, bow, sleep;         /* struct mcat_state's, moving towards what the state wants */
	float hang, swing, swing_v;     /* held by the scruff: struct mcat_state's, the swing a damped spring */
	float swing_z, swing_zv;        /* ... by the tail he swings towards the viewer and away too */
	float carried_z;                /* how high he was carried a moment ago */
	float climb, climb_step, pull;  /* climbing a window's side: struct mcat_state's, and how far over the top he has pulled himself (0..1) */
	float reach, spring_z, grab, slide;     /* the jump at the side: struct mcat_state's, from where to where it goes; the slip after catching hold */
	float skid, skid_in;            /* going up a wet side: seconds he still slides back down; until he loses his grip again (0 = not picked yet) */
	int climb_way;                  /* the side meant or being climbed: 1 the window's left one, -1 its right one; 0 none */
	float on_top;                   /* the height of his window's top as last seen */
	float pull_x, pull_z;           /* where the pull over the top began */
	float carried_x, carried_v;     /* ... where he was carried a moment ago and how fast the pointer takes him */
	/* the pointer, as `pointer` told it: from the left end of the floor and above it */
	bool seen, over, chasing;       /* it has been told; it is on him; he is getting up to chase it */
	float mx, my, moved, speed, still;      /* ... how far it went since the last tick, how fast it is, for how long it has not moved */
	float stroke_dir[2], stroke_run[2];     /* strokes: the way it goes across and up / down, how far that way */
	float stroke_far, stroke_idle;  /* how far it went on him in all; for how long not on him */
	int strokes;                    /* turns of the way while on him */
	float petted, purr;             /* seconds he still counts as being stroked; the pose */
	float interest, bored, pounce;  /* how long the pointer has teased him; until he may chase again; the time of a pounce (0 = none) */
	float gaze, gaze_yaw, gaze_pitch;
	float flick_in;                 /* seconds until the sitting tail may move to the other side */
	bool bow_first, goes, dozes;    /* a stretch before anything else; a walk is meant; this lie is a sleep */
	int mode;                       /* G_*: standing on something or on the way */
	float mode_time;
	struct ledge ledge[LEDGE_MAX];
	int nledge;
	int on;                         /* the window he stands on, 0 = the floor (or the dock) */
	float on_wx;                    /* that window's left edge as last seen */
	int aim, aim_next;              /* where a leap goes (a window's id, 0 the floor), -1 none; the one being got ready */
	float aim_x, vx;                /* ... where there (from the window's left edge, or along the floor) and how fast he flies towards it */
	float fright_wait, bristle;     /* until a notification may startle him again; struct mcat_state's */
	bool music, hungry;             /* sound is playing; a battery is nearly empty (the program finds out) */
	bool beat;                      /* ... and it has a steady beat that is heard: only then he dances */
	float nod, nod_beat;            /* struct mcat_state's (the beat's clock runs while there is music) */
	float tempo, beat_at;           /* what the program hears: beats a second (0 = not known) and how far into a beat it is (-1 = nothing new) */
	float dance, move, move_to;     /* struct mcat_state's; the way of dancing it is going to */
	float dance_in, dance_for;      /* until he gets up to dance; how long this dance is */
	float brk, brk_to;              /* break dancing: how far down on the floor he is (0 up dancing, 1 down), where it is going */
	int brk_kind;                   /* ... 0 a backspin (on his back), 1 a headspin (on his head) */
	float spin, spin_v, frz;        /* ... how far he has spun round (radians) and how fast; the freeze at the end of a phrase */
	float spin_dir;                 /* ... which way a backspin goes round this phrase (1 or -1; 0 = 1) */
	bool begging;                   /* going to ask for a battery, or asking */
	float beg_in, sign;             /* until he may ask again; how much of the empty battery over his head shows */
	int meows;                      /* counts up when he has something to say */
	bool down;                      /* the side he goes to is for climbing down */
	float twist;                    /* pushed off a side: the way he turns in the air, 0 none */
	bool eager;                     /* leaps at every chance (the tests: $MELLAGUI_TOM_CLIMB) */
	float beg_off;                  /* where he asks for a battery, from the middle of the floor (several cats do not sit in one another) */
	/* the mouse hunt */
	struct prey prey[PREY_MAX];     /* the mice there are, as `crowd` last said */
	int nprey;
	float prey_t;                   /* the clock of the news (seconds) */
	bool stalking;                  /* he is going to / is hunting a mouse (as `chasing` for the pointer) */
	float stalk_gap, stalk_see;     /* until he hunts again; how long he has seen one he could hunt */
	float lunge_from, lunge_to;     /* the lunge: from where to where (his left edge) */
	float lunge_wait;               /* how long he crouches before the lunge */
	bool catch_ask, catch_asked;    /* the program is to say `catch` (set when he lands); said for this lunge */
	int catches;                    /* mice he has caught (the tests) */
	int growls, squeaks;            /* count up when a lunge begins (the growl) / a mouse is caught (its last squeak); the program plays them */
	/* held by the tail - which no cat likes */
	bool by_tail;                   /* the hold is by the tail, not by the scruff */
	float tail, fight, hiss;        /* struct mcat_state's */
	float fight_to, fight_left;     /* the struggle comes in bursts: how hard this one is, and how long it has to go (a rest between) */
	float held_yaw, twist_a;        /* the way he hangs, and how far he has twisted round from it */
	float hiss_wait;                /* until he may hiss or yowl again */
	int hisses, yowls;              /* count up when he hisses / yowls; the program plays them */
	float sulk;                     /* seconds he still bears a grudge: no purring, no games, the hand that comes to stroke him is hissed at */
	int mood, lap;                  /* menu.h `mood`: LM_PET_MOOD_*, and the footing on the user's work he is to lie on */
	float ball_x, ball_z;           /* menu.h `ball`: its middle and how high its underside is; ball_x < 0 none */
	bool ball_go, ball_up, spotting;        /* on his way under the ball; in the air up to it; getting up to chase its light */
	float hang_for;                 /* how long he hangs from it */
	float spot_x, spot_for, spot_t, spot_from, spot_a;      /* the light he chases: where (his middle's coordinates), for how long, the phase of a pounce, from where, how much of it shows */
	int spot_hue;
	float eat;                      /* 0..1: his head is down in the bowl */
	float food_x;                   /* the middle of the food bowl along the floor while there is food in it; 0 none */
	bool food_go, food_left;        /* on his way to it; he eats from its right side, facing left */
	int tree_room;                  /* the setting tom-tree */
	float tree_x, box_x;            /* the Christmas tree's trunk and the opened present, along the floor; 0 none */
	bool tree_go, box_go, boxed;    /* on his way to swipe at it; on his way into the box; in the box */
	int bats, swipe;                /* baubles he has knocked off; which swipe of this go he is at */
	bool vacuum;                    /* the robot vacuum is out: he wants to be as high up as he can */
	int wx;                         /* the weather outside: WX_* */
	int wx_strength;                /* how hard it rains or snows, 1 .. 3 */
	bool wx_sleet;                  /* WX_RAIN with snow in it */
	float wx_on, snow;              /* how far the umbrella is up; how much snow has settled on him */
	float crumble, crumbled;        /* the snow on his head is coming down (1..0 left of it); how much of it there was */
	float fill;                     /* how full of rain the umbrella is, held upside down; 1 = it runs over */
	float spill, spill_t, land_t;   /* let go with water in it: how much came down with him; seconds since; seconds since he landed, < 0 still falling */
	float two;                      /* how far he is up on his hind legs, walking with the umbrella */
	bool two_go, was_go;            /* this walk is one on two legs; he was walking a moment ago */
	float shake, shake_in;          /* he is shaking the snow off (0..1 left of it); until he does */
	bool mail;                      /* he has a letter in his mouth: he walks it across the screen and back, and does little else */
	bool flee;                      /* let go after the tail: he runs off once he is down */
	bool snubbed;                   /* a stroke while he sulks: he hisses and walks off (brain_mind) */
};

static float rnd(struct brain *b)
{
	b->rng ^= b->rng << 13;
	b->rng ^= b->rng >> 17;
	b->rng ^= b->rng << 5;
	return (float)(b->rng >> 8) / 16777216.0f;
}

static float room_of(const struct brain *b) { return b->span > TOM_W ? b->span - TOM_W : 0.0f; }

static void enter(struct brain *b, int state)
{
	if (state != T_CHASE && state != T_RISE)
		b->chasing = false;
	if (state != T_STALK && state != T_RISE)
		b->stalking = false;
	if (state == T_CHASE)
		b->wait = 0.4f;                 /* (the first pounce may come soon) */
	b->state = state;
	b->time = 0.0f;
}

static void brain_init(struct brain *b, uint32_t seed, float span)
{
	memset(b, 0, sizeof(*b));
	b->rng = seed * 2654435761u + 1u;
	if (!b->rng)
		b->rng = 1;
	b->span = span;
	b->x = room_of(b) * (0.55f + 0.35f * rnd(b));
	b->yaw = PI_F + 0.4f;
	b->wait = 2.0f;                 /* (the first sit is short: soon after he comes, he is seen to move) */
	b->swap = b->swap_to = rnd(b) < 0.5f ? 0.0f : 1.0f;
	b->flick_in = 6.0f + 10.0f * rnd(b);
	b->aim = b->aim_next = -1;
	b->beat_at = -1.0f;
	b->dance_in = 1.0f;
	b->ball_x = -1.0f;              /* (no disco ball until one is told of) */
	enter(b, T_SIT);
}

/* What the floor holds under him: the dock that is out, or nothing but the floor. */
static float floor_under(const struct brain *b)
{
	float mid = b->x + TOM_W * 0.5f;
	if (b->dock_top <= PAWS_UP || mid < b->dock_x0 || mid > b->dock_x1)
		return 0.0f;
	return b->dock_top - PAWS_UP;
}

/* The stretch of window `id` under his middle (`anywhere`: any stretch of it), NULL when there is none. */
static const struct ledge *ledge_of(const struct brain *b, int id, bool anywhere)
{
	float mid = b->x + TOM_W * 0.5f;
	for (int i = 0; i < b->nledge; i++)
		if (b->ledge[i].id == id && (anywhere || (mid >= b->ledge[i].x0 + 10.0f && mid <= b->ledge[i].x1 - 10.0f)))
			return &b->ledge[i];
	return NULL;
}

/* The window's height when he stands where he stands now; NONE when his window is not under him any more. */
static float support(const struct brain *b)
{
	if (b->on <= 0)
		return floor_under(b);
	const struct ledge *l = ledge_of(b, b->on, false);
	return l ? l->top - PAWS_UP : NONE;
}

/* The highest thing under him that is not above `z`: where a fall ends. */
static float below(const struct brain *b, float z, int *on)
{
	float mid = b->x + TOM_W * 0.5f, best = floor_under(b);
	*on = 0;
	if (best > z + 0.5f)
		best = 0.0f;
	for (int i = 0; i < b->nledge; i++) {
		const struct ledge *l = &b->ledge[i];
		float h = l->top - PAWS_UP;
		if (mid >= l->x0 + 10.0f && mid <= l->x1 - 10.0f && h <= z + 0.5f && h > best) {
			best = h;
			*on = l->id;
		}
	}
	return best;
}

/* The window tops changed. He goes with the one he is on (the compositor has already carried the picture). */
static void brain_ledges(struct brain *b, const struct ledge *list, int n)
{
	b->nledge = LM_MIN(n, LEDGE_MAX);
	if (b->nledge > 0)
		memcpy(b->ledge, list, (size_t)b->nledge * sizeof(list[0]));
	if (b->on <= 0)
		return;
	const struct ledge *l = ledge_of(b, b->on, true);
	if (!l)
		return;                 /* gone: he finds out by himself */
	float d = l->wx - b->on_wx, up = l->top - b->on_top;
	b->x += d;
	b->target += d;
	b->pull_x += d;
	b->on_wx = l->wx;
	b->on_top = l->top;
	if (b->mode == G_CLIMB) {
		b->z += up;             /* (on its side: as far below its top as before) */
		b->pull_z += up;
	} else {
		b->z = l->top - PAWS_UP;        /* (up and down with it, also when he is about to lose his footing) */
	}
}

/* the heading that goes to the right is pi / 2, to the left 3 pi / 2; pi faces the viewer, so every turn goes past the face */
static float heading_of(const struct brain *b, float to) { return to > b->x ? PI_F * 0.5f + 0.12f : PI_F * 1.5f - 0.12f; }
static float heading_to(const struct brain *b) { return heading_of(b, b->target); }

/* Where he can walk without leaving what he stands on (x of the window's left edge). */
static void walk_range(const struct brain *b, float *lo, float *hi)
{
	const struct ledge *l = b->on > 0 ? ledge_of(b, b->on, false) : NULL;
	*lo = 0.0f;
	*hi = room_of(b);
	if (b->on > 0) {
		*lo = l ? l->x0 + LEDGE_IN - TOM_W * 0.5f : b->x;
		*hi = l ? l->x1 - LEDGE_IN - TOM_W * 0.5f : b->x;
		if (*hi < *lo)
			*lo = *hi = b->x;
	}
}

/* Where the leap being aimed lands now: false when its window has gone. */
static bool aim_where(const struct brain *b, int aim, float *x, float *z)
{
	if (aim > 0) {
		const struct ledge *l = NULL;
		float mid_off = b->aim_x + TOM_W * 0.5f;
		for (int i = 0; i < b->nledge; i++)             /* the stretch of that window the spot is on */
			if (b->ledge[i].id == aim && b->ledge[i].wx + mid_off >= b->ledge[i].x0 && b->ledge[i].wx + mid_off <= b->ledge[i].x1)
				l = &b->ledge[i];
		if (!l)
			return false;
		*x = l->wx + b->aim_x;
		*z = l->top - PAWS_UP;
		return true;
	}
	struct brain there = *b;
	there.x = b->aim_x;
	*x = b->aim_x;
	*z = floor_under(&there);
	return true;
}

/* Get ready to leap onto window `id` (0 the floor) with his left edge going to `to`: walk closer first when it is far. */
static void leap_to(struct brain *b, int id, float to)
{
	const struct ledge *l = NULL;
	for (int i = 0; i < b->nledge; i++)
		if (b->ledge[i].id == id && to + TOM_W * 0.5f >= b->ledge[i].x0 && to + TOM_W * 0.5f <= b->ledge[i].x1)
			l = &b->ledge[i];
	if (id > 0 && !l)
		return;
	b->aim_next = id;
	b->aim_x = id > 0 ? to - l->wx : to;
	b->climb_way = 0;
	b->down = false;
	b->goes = false;
	if (fabsf(to - b->x) > 260.0f) {
		float lo, hi, from = to + (to > b->x ? -180.0f : 180.0f);
		walk_range(b, &lo, &hi);
		from = from < lo ? lo : from > hi ? hi : from;
		if (fabsf(from - b->x) > 30.0f) {
			b->target = from;
			b->run = rnd(b) < 0.25f ? 1.0f : 0.0f;
			b->goes = true;
		}
	}
	enter(b, T_RISE);
}

/* The window of `id` as listed (its first stretch), NULL when it is not there. */
static const struct ledge *window_of(const struct brain *b, int id)
{
	for (int i = 0; i < b->nledge; i++)
		if (b->ledge[i].id == id)
			return &b->ledge[i];
	return NULL;
}

/* The bit of `ledge.sides` that says side `way` can be climbed (menu.h `ledges`: 1 the left one, 2 the right one). */
static int side_bit(int way) { return way > 0 ? 1 : 2; }
/* Which way he faces climbing side `way`: 1 right, -1 left (he faces the window). */
static float face_of(int way) { return way > 0 ? 1.0f : -1.0f; }

/* Where his window is when he holds on to side `way` of that one. */
static float grip_x(const struct ledge *l, int way)
{
	return way > 0 ? l->wx - GRIP_X : l->wr - ((float)TOM_W - GRIP_X);
}

/* Can he get up side `way` of this stretch from what he stands on now? */
static bool can_climb(const struct brain *b, const struct ledge *l, int way)
{
	if (!(l->sides & side_bit(way)) || l->x1 - l->x0 < 2.0f * LEDGE_IN)
		return false;
	if (way > 0 ? l->x0 > l->wx + 2.0f : l->x1 < l->wr - 2.0f)
		return false;           /* (the top is covered at that end: nowhere to come over) */
	if (l->bot - b->z > CLIMB_REACH || l->top - PAWS_UP < b->z + 40.0f)
		return false;
	float at = grip_x(l, way), lo, hi;
	walk_range(b, &lo, &hi);
	if (b->on <= 0) {
		lo = -80.0f;            /* (on the floor he may stand half past the screen's end, as far as his window shows him) */
		hi = room_of(b) + 80.0f;
	}
	return at >= lo - 50.0f && at <= hi + 50.0f;
}

/* Get ready to climb: walk to the foot of side `way` of window `id`. */
static void climb_to(struct brain *b, int id, int way)
{
	const struct ledge *l = window_of(b, id);
	for (int i = 0; l && i < b->nledge; i++)        /* the stretch that reaches that end */
		if (b->ledge[i].id == id && can_climb(b, &b->ledge[i], way))
			l = &b->ledge[i];
	if (!l || !can_climb(b, l, way))
		return;
	b->aim_next = id;
	b->climb_way = way;
	b->down = false;
	float lo, hi, from = grip_x(l, way) - face_of(way) * SPRING_BACK;     /* a little way off: he springs at it */
	walk_range(b, &lo, &hi);
	if (b->on <= 0) {
		lo = -80.0f;
		hi = room_of(b) + 80.0f;
	}
	b->target = from < lo ? lo : from > hi ? hi : from;
	b->goes = fabsf(b->target - b->x) > 3.0f;
	b->run = fabsf(b->target - b->x) > 220.0f || (b->goes && rnd(b) < 0.2f) ? 1.0f : 0.0f;        /* a long way, he runs */
	enter(b, T_RISE);
}

/* Where his middle is on the top when he has come over side `way` (or is about to go down it). */
static float edge_mid(const struct ledge *l, int way)
{
	float mid = way == 1 ? l->wx + 56.0f : l->wr - 56.0f;
	return mid < l->x0 + LEDGE_IN ? l->x0 + LEDGE_IN : mid > l->x1 - LEDGE_IN ? l->x1 - LEDGE_IN : mid;
}

/* Can he back down side `way` of this stretch of the window he is on? Only when it is high enough to be worth it. */
static bool can_descend(const struct brain *b, const struct ledge *l, int way)
{
	if (b->on != l->id || !(l->sides & side_bit(way)) || l->x1 - l->x0 < 2.0f * LEDGE_IN)
		return false;
	if (way > 0 ? l->x0 > l->wx + 2.0f : l->x1 < l->wr - 2.0f)
		return false;
	float at = grip_x(l, way);
	return l->top - PAWS_UP > 150.0f && at >= -80.0f && at <= room_of(b) + 80.0f;
}

/* Get ready to climb down: walk to that end of the window. */
static bool descend_by(struct brain *b, int way)
{
	const struct ledge *l = b->on > 0 ? ledge_of(b, b->on, false) : NULL;
	if (!l || !can_descend(b, l, way))
		return false;
	float mid = edge_mid(l, way);
	b->aim_next = b->on;
	b->climb_way = way;
	b->down = true;
	b->target = mid - TOM_W * 0.5f;
	b->goes = fabsf(b->target - b->x) > 3.0f;
	b->run = 0.0f;
	enter(b, T_RISE);
	return true;
}

/* Down to the floor: from high up mostly by a side (tail first, and a hop off at the bottom), else a leap past an end of the window. */
static void go_down(struct brain *b)
{
	int way = rnd(b) < 0.5f ? 1 : -1;
	if ((b->eager || rnd(b) < 0.75f) && (descend_by(b, way) || descend_by(b, -way)))
		return;
	const struct ledge *l = ledge_of(b, b->on, true);
	float mid = b->x + TOM_W * 0.5f;
	if (l)
		mid = rnd(b) < 0.5f ? l->x0 - 90.0f : l->x1 + 90.0f;
	float to = mid - TOM_W * 0.5f, room = room_of(b);
	leap_to(b, 0, to < 0.0f ? 0.0f : to > room ? room : to);
}

/* Off to another place, if there is one: up a window's side, across to one about as high or lower, or down. (A cat climbs up and jumps down.) */
static bool maybe_leap(struct brain *b)
{
	if (b->on <= 0 && (b->nledge == 0 || (!b->eager && rnd(b) >= 0.30f)))
		return false;
	if (b->on > 0 && !b->eager && rnd(b) >= 0.28f)
		return false;
	struct { int i, way; } go[LEDGE_MAX * 2];
	int n = 0;
	for (int i = 0; i < b->nledge; i++) {
		const struct ledge *l = &b->ledge[i];
		if (l->id == b->on || l->x1 - l->x0 < 2.0f * LEDGE_IN)
			continue;
		if (l->top - PAWS_UP > b->z + 60.0f) {          /* higher: only by its sides */
			static const int ways[2] = { -1, 1 };
			for (int k = 0; k < 2; k++)
				if (can_climb(b, l, ways[k])) {
					int way = ways[k];
					go[n].i = i;
					go[n++].way = way;
				}
		} else if (fabsf((l->x0 + l->x1) * 0.5f - (b->x + TOM_W * 0.5f)) < 700.0f) {
			go[n].i = i;
			go[n++].way = 0;
		}
	}
	if (b->on > 0 && (n == 0 || rnd(b) < 0.5f)) {
		go_down(b);
		return true;
	}
	if (n == 0)
		return false;
	int pick = (int)(rnd(b) * (float)n) % n;
	const struct ledge *l = &b->ledge[go[pick].i];
	if (go[pick].way) {
		climb_to(b, l->id, go[pick].way);
	} else {
		float mid = l->x0 + LEDGE_IN + rnd(b) * (l->x1 - l->x0 - 2.0f * LEDGE_IN);
		leap_to(b, l->id, mid - TOM_W * 0.5f);
	}
	return true;
}

/* The mouse he hunts: on his own footing and not far above or below, the nearest. NULL none. `d` = from his middle to its middle along the footing. */
static const struct prey *prey_near(const struct brain *b, float *d)
{
	const struct prey *best = NULL;
	float own = b->x - (b->on > 0 ? b->on_wx : 0.0f) + TOM_W * 0.5f, own_y = b->on > 0 ? b->z - b->on_top : b->z;
	for (int i = 0; i < b->nprey; i++) {
		const struct prey *p = &b->prey[i];
		if (p->on != b->on || fabsf(p->y - own_y) > 70.0f)
			continue;
		float dd = p->x + p->w * 0.5f - own;
		if (!best || fabsf(dd) < fabsf(*d)) {
			best = p;
			*d = dd;
		}
	}
	return best;
}

/* A mouse is about but not on his footing: the way to it - down to the floor, or a leap / climb to its window. false: none to go for. */
static bool prey_route(struct brain *b)
{
	float d = 0.0f;
	if (b->nprey == 0 || prey_near(b, &d) || (!b->eager && rnd(b) >= 0.75f))
		return false;
	const struct prey *best = NULL;
	for (int i = 0; i < b->nprey; i++)
		if (b->prey[i].on != b->on && (!best || fabsf(b->prey[i].x - b->x) < fabsf(best->x - b->x)))
			best = &b->prey[i];
	if (!best)
		return false;
	if (best->on == 0) {
		if (b->on > 0) {
			go_down(b);
			return true;
		}
		return false;
	}
	const struct ledge *l = NULL;
	for (int i = 0; i < b->nledge; i++)
		if (b->ledge[i].id == best->on)
			l = &b->ledge[i];
	if (!l || l->x1 - l->x0 < 2.0f * LEDGE_IN)
		return false;
	if (l->top - PAWS_UP > b->z + 60.0f) {                  /* higher: by its side */
		for (int way = -1; way <= 1; way += 2)
			if (can_climb(b, l, way)) {
				climb_to(b, l->id, way);
				return true;
			}
		return false;
	}
	float mid = best->x + best->w * 0.5f + l->wx;
	mid = LM_CLAMP(mid, l->x0 + LEDGE_IN, l->x1 - LEDGE_IN);
	leap_to(b, l->id, mid - TOM_W * 0.5f);
	return true;
}

static float toward(float v, float goal, float step);

/* The pointer is there and moved (or came onto him, or left). Strokes are counted here: back and forth over him. */
static void brain_pointer(struct brain *b, float x, float y, bool over)
{
	float dx = b->seen ? x - b->mx : 0.0f, dy = b->seen ? y - b->my : 0.0f, d = sqrtf(dx * dx + dy * dy);
	b->seen = true;
	b->mx = x;
	b->my = y;
	b->over = over;
	if (d <= 0.0f)
		return;
	b->still = 0.0f;
	b->moved += d;
	if (!over)
		return;                 /* (a stroke may leave him for a moment: only time forgets, brain_mind) */
	b->stroke_idle = 0.0f;
	b->stroke_far += d;
	const float way[2] = { dx, dy };
	for (int k = 0; k < 2; k++) {
		if (fabsf(way[k]) < 0.5f || fabsf(way[k]) < fabsf(way[1 - k]))
			continue;       /* only the way the hand mostly goes: the bow of a pass across is no turn */
		float dir = way[k] > 0.0f ? 1.0f : -1.0f;
		if (dir == b->stroke_dir[k]) {
			b->stroke_run[k] += fabsf(way[k]);
		} else {
			if (b->stroke_run[k] >= STROKE_RUN)
				b->strokes++;
			b->stroke_dir[k] = dir;
			b->stroke_run[k] = fabsf(way[k]);
		}
	}
	/* there and back, or a good way over him (one pass across is not it), or anything more while he already purrs */
	if (b->strokes >= 1 || b->stroke_far >= STROKE_FAR || b->petted > 0.0f) {
		if (b->sulk > 0.0f)
			b->snubbed = true;      /* (not now: he has not forgotten the tail) */
		else
			b->petted = 3.0f;
	}
}

/* He wants the pointer: up (if he is down) and after it. */
static void chase_begin(struct brain *b)
{
	b->hops = 0;
	b->goes = b->bow_first = b->dozes = false;
	b->aim_next = -1;
	b->interest = b->pounce = 0.0f;
	b->chasing = true;
	enter(b, b->stand >= 1.0f ? T_CHASE : T_RISE);
}

static void chase_end(struct brain *b)
{
	b->chasing = false;
	b->walk = b->run = b->pounce = 0.0f;
	b->bored = b->eager ? 3.0f : 18.0f;
	b->goes = false;
	enter(b, T_SETTLE);
}

/* A mouse on his footing: up (if he is down) and after it. */
static void stalk_begin(struct brain *b)
{
	b->hops = 0;
	b->goes = b->bow_first = b->dozes = false;
	b->aim_next = -1;
	b->interest = b->pounce = 0.0f;
	b->stalking = true;
	b->catch_asked = false;
	enter(b, b->stand >= 1.0f ? T_STALK : T_RISE);
}

static void stalk_end(struct brain *b, float gap)
{
	b->stalking = false;
	b->walk = b->run = b->pounce = 0.0f;
	b->stalk_gap = gap;
	b->goes = false;
	enter(b, T_SETTLE);
}

/* The compositor says the lunge got a mouse: he is pleased with himself. */
static void brain_caught(struct brain *b)
{
	b->catches++;
	b->squeaks++;
	b->pounce = b->walk = b->run = 0.0f;
	b->stalking = false;
	b->stalk_gap = b->eager ? 2.0f : 12.0f;
	b->petted = 3.5f;
	if (b->mode == G_STAND)
		enter(b, T_SETTLE);
}

/* What the pointer does to him, whatever he is doing: being stroked, watching it, getting interested. */
static void brain_mind(struct brain *b, float dt)
{
	bool grounded = b->mode == G_STAND;
	b->still += dt;
	b->speed += (b->moved / dt - b->speed) * LM_MIN(dt * 6.0f, 1.0f);
	b->moved = 0.0f;
	b->bored = LM_MAX(b->bored - dt, 0.0f);
	if ((b->stroke_idle += dt) > 1.2f) {
		b->strokes = 0;
		b->stroke_far = 0.0f;
		memset(b->stroke_run, 0, sizeof(b->stroke_run));
		memset(b->stroke_dir, 0, sizeof(b->stroke_dir));
	}
	b->petted = grounded ? LM_MAX(b->petted - dt, 0.0f) : 0.0f;
	b->sulk = LM_MAX(b->sulk - dt, 0.0f);
	b->hiss_wait = LM_MAX(b->hiss_wait - dt, 0.0f);
	if (b->sulk > 0.0f)
		b->low_to = 1.0f;       /* (the tail low, sulking) */
	if (b->snubbed) {               /* stroked while he sulks: a hiss, and off he goes, away from the hand */
		b->snubbed = false;
		b->strokes = 0;
		b->stroke_far = 0.0f;
		if (grounded && b->hiss_wait <= 0.0f && b->state != T_LEAP && b->state != T_CLIMB && b->state != T_DESCEND) {
			b->hisses++;
			b->hiss = 1.0f;
			b->hiss_wait = 3.0f;
			b->sulk = LM_MAX(b->sulk, 15.0f);
			float lo, hi;
			walk_range(b, &lo, &hi);
			float away = b->mx > b->x + TOM_W * 0.5f ? -1.0f : 1.0f, to = b->x + away * (220.0f + 160.0f * rnd(b));
			b->target = to < lo ? lo : to > hi ? hi : to;
			if (fabsf(b->target - b->x) > 40.0f) {
				b->hops = 0;
				b->goes = true;
				b->bow_first = b->dozes = b->chasing = b->stalking = false;
				b->aim_next = -1;
				b->run = 0.0f;
				b->wash = b->bow = b->sleep = 0.0f;
				enter(b, T_RISE);
			}
		}
	}
	b->purr = toward(b->purr, b->petted > 0.0f ? 1.0f : 0.0f, dt * 3.0f);
	if (b->petted > 0.0f && b->begging) {           /* a stroke will do for now */
		b->begging = false;
		b->beg_in = 2.0f * BEG_AGAIN;
	}
	if (b->petted > 0.0f && b->state != T_FRIGHT) { /* stroked, he stays where he is */
		b->bored = LM_MAX(b->bored, 6.0f);
		b->interest = 0.0f;
		if (b->state == T_SIT || b->state == T_LIE) {
			b->time = LM_MIN(b->time, b->state == T_LIE && b->dozes ? 6.0f : 1.0f);
		} else if (b->state != T_SETTLE && b->state != T_LIE_DOWN && b->state != T_GET_UP && b->state != T_LEAP && b->state != T_CLIMB) {
			b->hops = 0;
			b->goes = b->bow_first = b->chasing = false;
			b->aim_next = -1;
			b->walk = b->run = b->pounce = 0.0f;
			enter(b, b->stand > 0.0f ? T_SETTLE : T_SIT);
		}
	}
	float head_x = b->x + TOM_W * 0.5f, head_y = b->z + (b->lie > 0.5f ? 55.0f : 95.0f);
	float dx = b->mx - head_x, dy = b->my - head_y;
	/* the head follows the pointer when he sits or lies awake and it is about */
	bool watching = grounded && b->seen && b->still < 3.0f && b->petted <= 0.0f && fabsf(dx) < 520.0f && fabsf(dy) < 420.0f
			&& (b->state == T_SIT || (b->state == T_LIE && !b->dozes) || (b->state == T_CHASE && b->walk <= 0.0f));
	b->gaze = toward(b->gaze, watching ? 1.0f : 0.0f, dt * (watching ? 3.0f : 5.0f));
	if (watching) {
		float turn = atan2f(dx / PPM, -0.9f) - b->yaw;
		while (turn > PI_F)
			turn -= 2.0f * PI_F;
		while (turn < -PI_F)
			turn += 2.0f * PI_F;
		float yaw = turn < -1.1f ? -1.1f : turn > 1.1f ? 1.1f : turn;
		float pitch = -atan2f(dy / PPM, hypotf(dx / PPM, 0.9f));
		pitch = pitch < -0.6f ? -0.6f : pitch > 0.5f ? 0.5f : pitch;
		float k = LM_MIN(dt * 7.0f, 1.0f);
		b->gaze_yaw += (yaw - b->gaze_yaw) * k;
		b->gaze_pitch += (pitch - b->gaze_pitch) * k;
	}
	/* a mouse in sight on his own footing is something to hunt; one about makes him get up sooner */
	b->stalk_gap = LM_MAX(b->stalk_gap - dt, 0.0f);
	if (b->nprey && b->state == T_SIT && b->wait > b->time + 2.5f && b->petted <= 0.0f)
		b->wait = b->time + 2.5f;
	float prey_d = 0.0f;
	bool prey_in = b->nprey && prey_near(b, &prey_d);
	bool close = prey_in && fabsf(prey_d) < 260.0f;         /* (a mouse right beside him is not waited out: only a short pause after a miss) */
	bool sees = grounded && prey_in && !b->mail && !b->mood && !b->vacuum && !b->begging && b->petted <= 0.0f && b->stalk_gap <= (close ? 2.0f : 0.0f) && fabsf(prey_d) < 6000.0f
		    && (b->state == T_SIT || b->state == T_GO || b->state == T_SETTLE || b->state == T_ROUND || b->state == T_WASH || (b->state == T_LIE && !b->dozes));
	b->stalk_see = sees ? b->stalk_see + dt : 0.0f;
	if (b->stalk_see > (b->eager ? 0.2f : close ? 0.4f : 1.2f)) {
		b->stalk_see = 0.0f;
		if (b->state == T_LIE) {
			b->wait = b->time;              /* (lying, he first gets up: he sees a mouse and lies no longer) */
		} else {
			stalk_begin(b);
			return;
		}
	}
	/* a pointer that darts about near him is something to catch */
	bool teased = grounded && !b->mail && !b->mood && !b->vacuum && !b->begging && b->sulk <= 0.0f && b->seen && !b->over && b->bored <= 0.0f && b->petted <= 0.0f && b->speed > 160.0f && fabsf(dx) < 430.0f && dy > -160.0f && dy < 300.0f
		      && (b->state == T_SIT || b->state == T_GO || b->state == T_SETTLE || (b->state == T_LIE && !b->dozes));
	b->interest = teased ? b->interest + dt : LM_MAX(b->interest - 0.5f * dt, 0.0f);
	if (b->interest > (b->eager ? 0.25f : 0.9f)) {
		b->interest = 0.0f;
		if (b->state == T_LIE) {
			b->bored = 8.0f;                /* (lying, he only watches) */
		} else if (b->eager || rnd(b) < 0.55f) {
			chase_begin(b);
		} else {
			b->bored = 9.0f;                /* not this time */
		}
	}
}

static void decide(struct brain *b)
{
	float r = rnd(b), lo, hi;
	bool first = !b->greeted;
	if (first)
		r = 0.3f;               /* soon after he comes he walks somewhere */
	b->greeted = true;
	b->hops = 0;
	b->aim_next = -1;
	b->goes = b->bow_first = b->dozes = b->down = false;
	if (b->mail) {                  /* with a letter: to the far end of what he is on, and he sits there with it a while */
		walk_range(b, &lo, &hi);
		b->target = b->x - lo > hi - b->x ? lo : hi;
		b->run = b->low_to = 0.0f;
		b->climb_way = 0;
		b->wait = 6.0f;
		if (fabsf(b->target - b->x) > 40.0f) {
			b->goes = true;
			enter(b, T_RISE);
		} else {
			b->time = 0.0f;
		}
		return;
	}
	if (b->mood == LM_PET_MOOD_WATCH) {     /* a camera saw something: to the nearest end, and there he sits and looks out */
		if (b->on > 0) {
			go_down(b);
			return;
		}
		walk_range(b, &lo, &hi);
		b->target = b->x - lo < hi - b->x ? lo : hi;
		b->low_to = 0.0f;
		b->climb_way = 0;
		b->wait = 4.0f;
		if (fabsf(b->target - b->x) > 40.0f) {
			b->run = 1.0f;
			b->goes = true;
			enter(b, T_RISE);
		} else {
			b->time = 0.0f;
		}
		return;
	}
	if (b->mood == LM_PET_MOOD_LAP && b->lap) {     /* the user has worked for long enough */
		const struct ledge *l = window_of(b, b->lap);
		if (b->on == b->lap) {
			b->dozes = true;
			b->wait = 1e9f;
			enter(b, T_LIE_DOWN);
			return;
		}
		if (l) {
			leap_to(b, b->lap, (l->x0 + l->x1 - (float)TOM_W) * 0.5f);
			return;
		}
	}
	if (b->vacuum && !b->mood) {            /* that thing is on the floor: up, as high as there is a way, and there he sits it out */
		int best = 0, best_way = 0;
		float top = b->z + PAWS_UP + 30.0f;
		for (int i = 0; i < b->nledge; i++) {
			const struct ledge *l = &b->ledge[i];
			if (l->id == b->on || (l->id & LM_PET_LAP) || l->x1 - l->x0 < 2.0f * LEDGE_IN || l->top <= top)
				continue;
			int way = can_climb(b, l, -1) ? -1 : can_climb(b, l, 1) ? 1 : 0;
			if (!way && l->top - PAWS_UP > b->z + 60.0f)
				continue;
			best = l->id;
			best_way = way;
			top = l->top;
		}
		if (best && best_way) {
			climb_to(b, best, best_way);
			b->run = 1.0f;
			return;
		}
		if (best) {
			const struct ledge *l = window_of(b, best);
			leap_to(b, best, (l->x0 + l->x1 - (float)TOM_W) * 0.5f);
			return;
		}
		b->wait = 3.0f;
		b->time = 0.0f;
		if (b->on <= 0) {               /* nothing to get up on: into the far end, at least */
			walk_range(b, &lo, &hi);
			b->target = b->x - lo < hi - b->x ? lo : hi;
			if (fabsf(b->target - b->x) > 40.0f) {
				b->low_to = 0.0f;
				b->climb_way = 0;
				b->run = 1.0f;
				b->goes = true;
				enter(b, T_RISE);
			}
		}
		return;
	}
	if (b->food_x > 0.0f && !b->mood && !b->vacuum && b->sulk <= 0.0f) {        /* there is food */
		if (b->on > 0) {
			go_down(b);
			return;
		}
		walk_range(b, &lo, &hi);
		float at = b->food_x - 88.0f - TOM_W * 0.5f, right = b->food_x + 88.0f - TOM_W * 0.5f;
		/* from the side he comes from; from the other where that one has no room (its left may be half past the screen's end) */
		b->food_left = at < -80.0f || (right <= hi && b->x > b->food_x - TOM_W * 0.5f);
		if (b->food_left)
			at = right;
		b->target = LM_CLAMP(at, -80.0f, hi);
		b->food_go = b->goes = true;
		b->run = fabsf(b->target - b->x) > 120.0f ? 1.0f : 0.0f;
		b->low_to = 0.0f;
		b->climb_way = 0;
		b->aim_next = -1;
		enter(b, T_RISE);
		return;
	}
	if (b->tree_x > 0.0f && b->on <= 0 && !first && !b->mood && b->sulk <= 0.0f) {      /* it is that time of the year */
		const char *force = getenv("MELLAGUI_TOM_TREE");
		float what = force ? 0.0f : rnd(b);
		bool box = b->box_x > 0.0f && what < 0.30f, bat = b->box_x <= 0.0f ? what < 0.13f : what < 0.40f && !box;
		if (box || bat) {
			walk_range(b, &lo, &hi);
			b->target = LM_CLAMP((box ? b->box_x : b->tree_x - 100.0f) - TOM_W * 0.5f, lo, hi);
			b->box_go = box;
			b->tree_go = bat;
			b->goes = true;
			b->run = fabsf(b->target - b->x) > 260.0f ? 1.0f : 0.0f;
			b->low_to = 0.0f;
			b->climb_way = 0;
			b->aim_next = -1;
			enter(b, T_RISE);
			return;
		}
	}
	if (b->ball_x >= 0.0f && b->on <= 0 && !first && !b->mood && b->sulk <= 0.0f) {      /* the disco ball is up */
		const char *force = getenv("MELLAGUI_TOM_BALL");
		float what = force ? (!strcmp(force, "hang") ? 0.0f : 0.3f) : rnd(b);
		if (what < 0.14f && b->ball_z - PAWS_HIGH > b->z + 80.0f) {
			b->ball_go = b->goes = true;
			b->target = LM_CLAMP(b->ball_x - GRIP_X, -80.0f, room_of(b) + 80.0f);
			b->run = fabsf(b->target - b->x) > 220.0f ? 1.0f : 0.0f;
			b->low_to = 0.0f;
			enter(b, T_RISE);
			return;
		}
		if (what < 0.42f) {
			b->spotting = true;
			b->spot_for = 9.0f + 6.0f * rnd(b);
			b->spot_t = 0.0f;
			b->spot_x = b->x + TOM_W * 0.5f + (rnd(b) < 0.5f ? -88.0f : 88.0f);
			enter(b, T_RISE);
			return;
		}
	}
	if (b->seen && b->still > 240.0f && !b->music) {             /* nobody has touched the mouse for a while: a long sleep */
		b->dozes = true;
		b->wait = 120.0f + 180.0f * rnd(b);
		enter(b, T_LIE_DOWN);
		return;
	}
	if (!first && prey_route(b))
		return;
	if ((!first || b->eager) && maybe_leap(b))
		return;
	walk_range(b, &lo, &hi);
	float room = hi - lo;
	if (r < 0.52f && room >= 40.0f) {
		float reach = r < 0.12f ? 900.0f : 500.0f, to = b->x;
		for (int i = 0; i < 8 && fabsf(to - b->x) < LM_MIN(120.0f, room * 0.3f); i++) {
			to = b->x - lo + (rnd(b) * 2.0f - 1.0f) * reach;
			if (to < 0.0f)
				to = -to;
			if (to > room)
				to = 2.0f * room - to;
			to = lo + (to < 0.0f ? 0.0f : to > room ? room : to);
		}
		b->target = to;
		b->run = r < 0.12f ? 1.0f : 0.0f;
		b->goes = true;
		b->low_to = rnd(b) < 0.3f ? 1.0f : 0.0f;        /* now and then the tail is carried low */
		enter(b, T_RISE);
	} else if (r < 0.60f) {
		b->hops = 1 + (int)(rnd(b) * 2.0f);
		enter(b, T_RISE);       /* (a cat hops from his feet, not sitting) */
	} else if (r < 0.76f) {
		b->wash = 0.0f;
		b->goal = rnd(b) < 0.5f ? -1.0f : 1.0f;         /* which paw */
		b->wait = 4.0f + 6.0f * rnd(b);
		enter(b, T_WASH);
	} else if (r < 0.83f) {
		b->bow_first = true;
		enter(b, T_RISE);
	} else {
		b->dozes = !b->music && rnd(b) < 0.65f;
		b->wait = b->dozes ? 45.0f + 75.0f * rnd(b) : 20.0f + 30.0f * rnd(b);
		enter(b, T_LIE_DOWN);
	}
}

static float toward(float v, float goal, float step)
{
	return v < goal ? LM_MIN(v + step, goal) : LM_MAX(v - step, goal);
}

/* what moves on its own whatever he does: the tail to where it is wanted, and the poses that come and go */
static void brain_poses(struct brain *b, float dt)
{
	b->spot_a = toward(b->spot_a, b->state == T_SPOT && b->mode == G_STAND && b->time < b->spot_for ? 1.0f : 0.0f, dt * 2.5f);
	if (b->mode != G_CLIMB && b->mode != G_BALL && !(b->mode == G_FLY && (b->climb_way || b->ball_up)))
		b->climb = toward(b->climb, 0.0f, dt * 5.0f);
	if (!(b->mode == G_FLY && (b->climb_way || b->ball_up)))
		b->reach = toward(b->reach, 0.0f, dt * 8.0f);
	if (b->mode != G_HELD) {        /* let go: he rights himself in the air */
		b->hang = toward(b->hang, 0.0f, dt * 5.0f);
		b->swing = toward(b->swing, 0.0f, dt * 2.5f);
		b->swing_z = toward(b->swing_z, 0.0f, dt * 2.5f);
		b->tail = toward(b->tail, 0.0f, dt * 5.0f);
		b->fight = toward(b->fight, 0.0f, dt * 4.0f);
		b->twist_a = toward(b->twist_a, 0.0f, dt * 3.0f);
	}
	b->hiss = toward(b->hiss, 0.0f, dt * (b->mode == G_HELD ? 0.0f : 1.6f));
	bool grounded = b->mode == G_STAND;
	bool nods = grounded && b->music && b->petted <= 0.0f && (b->state == T_SIT || (b->state == T_LIE && !b->dozes));
	b->nod = toward(b->nod, nods ? 1.0f : 0.0f, dt * (nods ? 1.2f : 3.0f));
	bool dancing = grounded && b->state == T_DANCE && b->beat && b->time < b->dance_for;
	b->dance = toward(b->dance, dancing ? 1.0f : 0.0f, dt * (grounded ? 2.2f : 6.0f));
	if (b->nod > 0.0f || b->dance > 0.0f) {         /* the clock he moves by: at the tempo heard, drawn onto the beats heard */
		float was = b->nod_beat;
		b->nod_beat += (b->tempo > 0.0f ? b->tempo : NOD_BEATS) * dt;
		if (b->beat_at >= 0.0f) {               /* (a dip is at the half of a count) */
			float off = b->beat_at + 0.5f - b->nod_beat;
			off -= floorf(off + 0.5f);
			b->nod_beat = LM_MAX(b->nod_beat + 0.4f * off, 0.0f);
		}
		if (b->dance > 0.0f && floorf(was / DANCE_BEATS) < floorf(b->nod_beat / DANCE_BEATS)) {
			if (b->brk_to > 0.0f) {                         /* up again after a phrase on the floor */
				b->brk_to = 0.0f;
			} else if (dancing && b->dance > 0.9f && rnd(b) < BREAK_CHANCE) {      /* down to the floor for a phrase */
				b->brk_to = 1.0f;
				b->brk_kind = rnd(b) < 0.5f ? 0 : 1;
				b->spin_v = 0.0f;
				b->spin_dir = rnd(b) < 0.5f ? -1.0f : 1.0f;
			} else {
				b->move_to += 1.0f + floorf(rnd(b) * 3.0f);     /* something else */
			}
		}
		if (b->brk_to > 0.0f && b->brk > 0.8f) {         /* down: spinning, and on the last two beats of the phrase a freeze */
			bool freeze = fmodf(b->nod_beat, DANCE_BEATS) >= DANCE_BEATS - 2.0f;
			float want = 10.0f;                             /* a headspin: round and round */
			if (!b->brk_kind) {                             /* a backspin: slower, and pushed again on every beat (the legs swing it), slowing between the pushes */
				float f = b->nod_beat - floorf(b->nod_beat), k = 1.0f - f;
				want = (b->spin_dir < 0.0f ? -1.0f : 1.0f) * (1.6f + 2.6f * k * k);
			}
			b->spin_v = toward(b->spin_v, freeze ? 0.0f : want, dt * (freeze ? 30.0f : b->brk_kind ? 9.0f : 14.0f));
			b->frz = toward(b->frz, freeze ? 1.0f : 0.0f, dt * 8.0f);
		}
		b->nod_beat = fmodf(b->nod_beat, 64.0f);
	} else {
		b->nod_beat = 0.0f;
	}
	b->beat_at = -1.0f;
	if (!dancing)
		b->brk_to = 0.0f;
	if (b->brk_to <= 0.0f) {                                /* getting up: the spin stops facing the way he was */
		float home = 2.0f * PI_F * roundf(b->spin / (2.0f * PI_F));
		b->spin_v = toward(b->spin_v, 0.0f, dt * 30.0f);
		b->spin = toward(b->spin, home, dt * 6.0f);
		b->frz = toward(b->frz, 0.0f, dt * 6.0f);
		if (b->spin == home)
			b->spin = 0.0f;
	}
	b->spin = fmodf(b->spin + b->spin_v * dt, 64.0f * PI_F);
	b->brk = toward(b->brk, b->brk_to, dt * (dancing ? 2.5f : 6.0f));
	b->move = toward(b->move, b->move_to, dt * 2.5f);
	if (b->move == b->move_to && b->move_to >= 4.0f)
		b->move = b->move_to = fmodf(b->move_to, 4.0f);
	bool scared = (b->state == T_FRIGHT && b->time < 1.6f && b->mode != G_HELD) || (b->mood == LM_PET_MOOD_WATCH && b->mode == G_STAND && b->state == T_SIT);
	b->bristle = toward(b->bristle, scared ? 1.0f : 0.0f, dt * (scared ? 9.0f : 2.5f));
	b->sign = toward(b->sign, b->state == T_BEG && b->time < 11.0f && grounded ? 1.0f : 0.0f, dt * 3.0f);
	b->fright_wait = LM_MAX(b->fright_wait - dt, 0.0f);
	if (b->state == T_FRIGHT)
		b->sleep = b->wash = b->bow = 0.0f;
	float washing = grounded && b->state == T_WASH && b->time < b->wait ? 1.0f : 0.0f;
	float bowing = grounded && b->state == T_BOW && b->time < 2.2f ? 1.0f : 0.0f;
	float asleep = grounded && b->state == T_LIE && b->dozes && b->time > 4.0f && b->time < b->wait - 3.0f ? 1.0f : 0.0f;
	b->wash = toward(b->wash, washing * (b->goal < 0.0f ? -1.0f : 1.0f), dt * (grounded ? 2.0f : 6.0f));
	b->bow = toward(b->bow, bowing, dt * (grounded ? 1.4f : 6.0f));
	b->sleep = toward(b->sleep, asleep, dt * (grounded ? 0.5f : 6.0f));
	b->swap = toward(b->swap, b->swap_to, dt * 0.9f);
	b->loose = toward(b->loose, b->loose_to, dt * 0.8f);
	b->low = toward(b->low, b->low_to, dt * 1.2f);
	if (grounded && b->state == T_SIT && (b->flick_in -= dt) <= 0.0f) {     /* sitting, the tail goes to the other side now and then */
		float r = rnd(b);
		if (r < 0.6f)
			b->swap_to = 1.0f - b->swap_to;
		else
			b->loose_to = 1.0f - b->loose_to;
		b->flick_in = 5.0f + 12.0f * rnd(b);
	}
}

static bool turn_to(struct brain *b, float goal, float dt)
{
	float d = goal - b->yaw, step = TURN_RS * dt;
	if (fabsf(d) <= step) {
		b->yaw = goal;
		return true;
	}
	b->yaw += d > 0 ? step : -step;
	return false;
}

static void go_mode(struct brain *b, int mode)
{
	b->mode = mode;
	b->mode_time = 0.0f;
}

/* Down on something: window `on` (0 the floor or the dock) at height `z`. */
static void land(struct brain *b, int on, float z)
{
	b->z = z;
	b->vz = 0.0f;
	b->on = on;
	if (on > 0) {
		const struct ledge *l = ledge_of(b, on, true);
		b->on_wx = l ? l->wx : b->x;
		b->on_top = l ? l->top : z + PAWS_UP;
	} else {
		float room = room_of(b);
		b->x = b->x < 0.0f ? 0.0f : b->x > room ? room : b->x;
	}
	go_mode(b, G_LAND);
}

/* He has hit window `id`'s side with his claws out: they slide a moment, then he goes up it. */
static void climb_hold(struct brain *b, int id)
{
	const struct ledge *l = window_of(b, id);
	b->on = id;
	b->on_wx = l->wx;
	b->on_top = l->top;
	b->x = grip_x(l, b->climb_way);
	b->vz = b->pull = b->reach = 0.0f;
	b->climb = 1.0f;
	b->slide = 0.3f;
	b->skid = b->skid_in = 0.0f;
	b->aim = b->aim_next = -1;
	go_mode(b, G_CLIMB);
}

/* His hold is gone (the window moved too high, was covered, closed): he falls. */
static void climb_fall(struct brain *b)
{
	b->on = 0;
	b->aim = b->aim_next = -1;
	b->climb_way = 0;
	b->vz = b->pull = 0.0f;
	go_mode(b, G_FLY);
}

/* Between hanging under the top edge (p = 0) and standing on the top (p = 1): up first, then in over it. Climbing down goes the other way. */
static void over_edge(struct brain *b, const struct ledge *l, float p)
{
	float rise = p < 0.7f ? sinf(PI_F * 0.5f * p / 0.7f) : 1.0f;
	float in = p < 0.25f ? 0.0f : (p - 0.25f) / 0.75f;
	in = in * in * (3.0f - 2.0f * in);
	float mid = edge_mid(l, b->climb_way);
	b->z = b->pull_z + (l->top - PAWS_UP - b->pull_z) * rise;
	b->x = b->pull_x + (mid - TOM_W * 0.5f - b->pull_x) * in;
	b->climb = p < 0.35f ? 1.0f : LM_MAX(1.0f - (p - 0.35f) / 0.45f, 0.0f);
	b->crouch = p > 0.35f ? sinf(PI_F * (p - 0.35f) / 0.65f) : 0.0f;        /* (scrambling, low over the edge) */
}

/* Up the side, and at the top over the edge. */
static void brain_climbing(struct brain *b, float dt)
{
	const struct ledge *l = window_of(b, b->on);
	b->stand = 1.0f;
	b->lie = b->walk = b->run = 0.0f;
	if (!l || l->x1 <= l->x0 || (b->pull <= 0.0f && !(l->sides & side_bit(b->climb_way)))) {
		climb_fall(b);
		return;
	}
	float over = l->top - PAWS_HIGH;        /* here his upper paws reach the top */
	if (b->down) {                          /* backing down: over the edge, down tail first, and a push off */
		if (b->pull > 0.0f) {
			b->pull = LM_MAX(b->pull - dt / 1.3f, 0.0f);
			if (b->pull > 0.0f) {
				over_edge(b, l, b->pull);
				b->climb_step -= dt * (b->pull < 0.7f ? 1.4f : 0.0f);
				return;
			}
		}
		float beat = sinf(2.0f * PI_F * b->climb_step * 2.0f), down = CLIMB_SPEED * (0.45f + 1.1f * LM_MAX(-beat, 0.0f)) * dt;
		b->climb = 1.0f;
		b->x = grip_x(l, b->climb_way);
		b->climb_step -= CLIMB_SPEED * dt / 62.0f;
		b->z -= down;
		float floor_z = floor_under(b), stop = LM_MAX(floor_z + 62.0f, l->bot - 100.0f);
		if (b->z <= stop) {             /* near enough (or the window ends): off, twisting round in the air */
			float room = room_of(b), to = b->x - face_of(b->climb_way) * 75.0f;
			b->aim_x = to < 0.0f ? 0.0f : to > room ? room : to;
			b->aim = 0;
			b->vz = 140.0f;
			float fall = (b->vz + sqrtf(b->vz * b->vz + 2.0f * GRAVITY * LM_MAX(b->z - floor_z, 0.0f))) / GRAVITY;
			b->vx = fabsf(b->aim_x - b->x) / fall * 1.05f;
			b->twist = face_of(b->climb_way) > 0 ? PI_F * 1.5f - 0.12f : PI_F * 0.5f + 0.12f;
			b->climb_way = 0;
			b->down = false;
			b->on = 0;
			enter(b, T_LEAP);       /* (as after any leap: round to the viewer and down) */
			go_mode(b, G_FLY);
		}
		return;
	}
	if (b->slide > 0.0f) {                  /* caught: the claws drag a little, the body gives */
		b->slide -= dt;
		b->x = grip_x(l, b->climb_way);
		b->z -= 55.0f * dt * LM_MAX(b->slide / 0.3f, 0.0f);
		b->crouch = LM_MAX(b->slide / 0.3f, 0.0f);
		return;
	}
	if (b->pull <= 0.0f && b->wx == WX_RAIN) {     /* wet: now and then his claws do not hold, and down he goes a bit, scrabbling */
		if (b->skid > 0.0f) {
			b->skid -= dt;
			b->x = grip_x(l, b->climb_way);
			b->z = LM_MAX(b->z - 150.0f * dt, LM_MIN(b->z, floor_under(b) + 62.0f));
			b->climb_step += 2.6f * dt;             /* (the paws go, to no use) */
			b->crouch = 0.6f;
			if (b->skid <= 0.0f) {
				b->skid = b->crouch = 0.0f;
				b->slide = 0.3f;                /* caught again */
			}
			return;
		}
		if (b->skid_in <= 0.0f)
			b->skid_in = 0.8f + 2.2f * rnd(b);
		b->skid_in -= dt;
		if (b->skid_in <= 0.0f) {
			b->skid_in = 0.0f;
			b->skid = 0.18f + 0.3f * rnd(b);
			return;
		}
	}
	if (b->pull <= 0.0f) {
		float beat = sinf(2.0f * PI_F * b->climb_step * 2.0f), up = CLIMB_SPEED * (0.35f + 1.3f * LM_MAX(beat, 0.0f)) * dt;  /* a heave, a hold */
		b->climb = toward(b->climb, 1.0f, dt * 6.0f);
		b->x = grip_x(l, b->climb_way);
		b->climb_step += CLIMB_SPEED * dt / 62.0f;
		b->z = LM_MIN(b->z + up, LM_MAX(over, b->z));
		if (b->z >= over - 0.5f) {
			b->pull = 0.001f;
			b->pull_x = b->x;
			b->pull_z = b->z;
		}
		return;
	}
	/* over the edge: first up, then in over the top, and he is on his feet again */
	b->pull = LM_MIN(b->pull + dt / 1.1f, 1.0f);
	over_edge(b, l, b->pull);
	b->climb_step += dt * (b->pull < 0.7f ? 1.6f : 0.0f);
	if (b->pull >= 1.0f) {
		b->climb_way = 0;
		b->pull = 0.0f;
		land(b, b->on, l->top - PAWS_UP);
	}
}

/* The user takes him by the scruff (or by the tail): whatever he was doing is over, and he hangs. */
static void brain_pick(struct brain *b, bool tail)
{
	float facing = sinf(b->yaw) >= 0.0f ? 1.0f : -1.0f;     /* (he was going right / left) */
	go_mode(b, G_HELD);
	enter(b, T_SETTLE);
	b->ball_go = b->ball_up = b->spotting = b->tree_go = b->box_go = b->boxed = b->food_go = false;
	b->petted = b->purr = b->gaze = b->interest = b->pounce = 0.0f;
	b->climb = b->pull = b->reach = b->slide = b->twist = b->bristle = b->nod = b->sign = b->dance = 0.0f;
	b->climb_way = 0;
	b->down = b->begging = false;
	b->bored = 8.0f;
	b->on = 0;
	b->aim = b->aim_next = -1;
	b->hops = 0;
	b->goes = b->bow_first = b->dozes = false;
	b->stand = b->hang = 1.0f;
	b->lie = b->walk = b->run = b->wash = b->bow = b->sleep = b->vz = 0.0f;
	b->brk = b->brk_to = b->spin = b->spin_v = b->frz = 0.0f;
	b->yaw = HELD_YAW;
	b->carried_x = b->x;
	b->carried_v = b->swing = b->swing_v = b->swing_z = b->swing_zv = 0.0f;
	b->carried_z = b->z;
	b->by_tail = tail;
	b->flee = false;
	if (tail) {                     /* by the tail: head down, and he will not have it */
		b->hang = 0.0f;
		b->held_yaw = b->yaw = facing > 0.0f ? PI_F * 0.5f - TAIL_YAW : PI_F * 1.5f + TAIL_YAW;
		b->twist_a = 0.0f;
		b->fight = 0.6f;
		b->fight_to = 1.0f;
		b->fight_left = 1.2f + 0.8f * rnd(b);
		b->hiss = 1.0f;
		b->hiss_wait = 1.0f;
		b->yowls++;             /* (the program plays it as he is taken) */
	}
}

static void brain_carry(struct brain *b, float x, float z, bool tail)
{
	if (b->mode != G_HELD) {
		b->x = x;
		brain_pick(b, tail);
	}
	b->x = x;
	b->z = z;
}

/* Let go: he falls from where he is - onto a window that is under him (also one a little over his paws: put down on it), else to the floor. */
static void brain_drop(struct brain *b)
{
	if (b->mode != G_HELD)
		return;
	int on;
	float h = below(b, b->z + 30.0f, &on);
	b->aim = -1;
	b->vz = 0.0f;
	go_mode(b, G_FLY);
	if (b->by_tail) {               /* he will remember that, and keep away for a while */
		b->flee = true;
		b->sulk = SULK_S * (1.0f + 0.5f * rnd(b));
		b->hisses++;
		b->hiss = 1.0f;
		b->hiss_wait = 2.0f;
		b->by_tail = false;
	}
	if (h >= b->z)
		land(b, on, h);
}

/*
 * What he stands on: a window that moves or goes, the dock that comes out or hides, and the flights. True while that takes all of him (what he was
 * doing waits).
 */
static bool brain_ground(struct brain *b, float dt)
{
	float under = support(b);
	bool walking = b->state == T_GO;
	b->mode_time += dt;
	switch (b->mode) {
	case G_HELD: {                  /* the compositor carries him; here he only hangs and swings */
		float v = (b->x - b->carried_x) / LM_MAX(dt, 0.001f);
		b->carried_x = b->x;
		b->carried_v += (v - b->carried_v) * LM_MIN(dt * 9.0f, 1.0f);
		float to = -b->carried_v * 0.0007f;                     /* (what is below the hand trails behind it) */
		to = to < -0.45f ? -0.45f : to > 0.45f ? 0.45f : to;
		b->swing_v += (70.0f * (to - b->swing) - 4.0f * b->swing_v) * dt;
		if (b->by_tail) {       /* he thrashes: the struggle swings him, comes in bursts, with a hiss or a yowl at the start of one */
			b->tail = toward(b->tail, 1.0f, dt * 7.0f);
			/* and round: in and out of the screen too, a quarter of a beat off; up and down movements of the hand set that going */
			float vz = LM_CLAMP((b->z - b->carried_z) / LM_MAX(dt, 0.001f), -900.0f, 900.0f);
			b->carried_z = b->z;
			b->swing_v += 4.0f * sinf(b->mode_time * 3.1f) * dt;
			b->swing_zv += (-70.0f * b->swing_z - 3.0f * b->swing_zv + 0.012f * vz + 7.0f * cosf(b->mode_time * 3.1f)
					+ 80.0f * b->fight * cosf(b->mode_time * 4.6f) * sinf(b->mode_time * 1.3f)) * dt;
			b->swing_z = LM_CLAMP(b->swing_z + b->swing_zv * dt, -0.45f, 0.45f);
			b->swing_v += 9.0f * b->fight * sinf(b->mode_time * 5.3f) * sinf(b->mode_time * 1.7f + 0.4f) * dt * 10.0f;
			if ((b->fight_left -= dt) <= 0.0f) {
				bool burst = b->fight_to < 0.5f;
				b->fight_to = burst ? 0.8f + 0.2f * rnd(b) : 0.08f + 0.15f * rnd(b);
				b->fight_left = burst ? 1.0f + 1.5f * rnd(b) : 0.6f + 1.0f * rnd(b);
				if (burst && b->hiss_wait <= 0.0f) {
					if (rnd(b) < 0.55f)
						b->hisses++;
					else
						b->yowls++;
					b->hiss = 1.0f;
					b->hiss_wait = 1.2f;
				}
			}
			b->fight = toward(b->fight, b->fight_to, dt * 6.0f);
			b->hiss_wait = LM_MAX(b->hiss_wait - dt, 0.0f);
			b->hiss = toward(b->hiss, b->hiss_wait > 0.5f ? 1.0f : 0.15f * b->fight, dt * 5.0f);
			b->twist_a = 0.40f * b->fight * sinf(b->mode_time * 2.1f) + 0.12f * sinf(b->mode_time * 0.7f);
			b->yaw = b->held_yaw + b->twist_a;
		}
		b->swing += b->swing_v * dt;
		b->swing = b->swing < -0.55f ? -0.55f : b->swing > 0.55f ? 0.55f : b->swing;
		b->stand = 1.0f;
		b->lie = b->walk = 0.0f;
		return true;
	}
	case G_CLIMB:
		brain_climbing(b, dt);
		return true;
	case G_BALL: {                  /* hanging on to the ball's underside: he swings, and kicks now and then, until his paws give up */
		float s = b->mode_time;
		if (b->ball_x < 0.0f || s >= b->hang_for) {
			b->vz = 0.0f;
			b->aim = -1;
			b->on = 0;
			enter(b, T_SETTLE);
			go_mode(b, G_FLY);
			return true;
		}
		b->stand = 1.0f;
		b->lie = b->walk = 0.0f;
		b->climb = toward(b->climb, 1.0f, dt * 6.0f);
		b->reach = toward(b->reach, 0.0f, dt * 6.0f);
		b->x = b->ball_x - GRIP_X + 16.0f * sinf(s * 2.6f) * expf(-s * 0.22f);
		b->z = b->ball_z - PAWS_HIGH + 6.0f - 5.0f * fabsf(sinf(s * 2.6f)) * expf(-s * 0.22f);
		b->climb_step += dt * (0.3f + 2.2f * LM_MAX(sinf(s * 1.3f), 0.0f));
		return true;
	}
	case G_STAND:
		if (b->on > 0) {
			if (under == NONE) {
				go_mode(b, G_SLIP);
				return true;
			}
			b->z = under;           /* (it goes up and down with the window) */
			return false;
		}
		if (under > b->z + 0.5f)
			go_mode(b, G_STARTLE);
		else if (under < b->z - 0.5f)
			go_mode(b, G_SLIP);
		else
			return false;
		return true;
	case G_STARTLE:                 /* up on his feet first (a cat does not jump sitting), then thrown */
		b->lie = LM_MAX(b->lie - dt * 5.0f, 0.0f);
		b->stand = LM_MIN(b->stand + dt * 4.0f, 1.0f);
		b->walk = 0.0f;
		if (under <= b->z + 0.5f) {
			go_mode(b, G_LAND);
		} else if (b->stand >= 1.0f && b->lie <= 0.0f && (walking || b->mode_time >= 0.3f)) {
			b->crouch = 0.0f;
			b->vz = sqrtf(2.0f * GRAVITY * (under - b->z + TOSS_OVER));
			b->aim = -1;
			go_mode(b, G_FLY);
		} else {
			b->crouch = LM_MIN(b->mode_time * 3.0f, 0.6f);
		}
		return true;
	case G_SLIP: {                  /* what he stood on is going: he stays a moment, then drops */
		bool window = b->on > 0;
		b->lie = LM_MAX(b->lie - dt * 5.0f, 0.0f);
		b->stand = LM_MIN(b->stand + dt * (window ? 8.0f : 4.0f), 1.0f);
		b->walk = 0.0f;
		if (window ? under != NONE : under >= b->z - 0.5f) {
			go_mode(b, G_LAND);
		} else if (b->stand >= 1.0f && b->lie <= 0.0f && (walking || b->mode_time >= (window ? 0.2f : 0.9f))) {
			b->vz = 0.0f;
			b->aim = -1;
			if (window)
				b->aim_next = -1;       /* (stepping off the dock on the way to a window, he still means to go there) */
			b->on = 0;
			go_mode(b, G_FLY);
		}
		return true;
	}
	case G_FLY: {
		float was = b->z, tx = 0.0f, tz = 0.0f;
		b->stand = 1.0f;
		b->lie = b->walk = 0.0f;
		b->vz -= GRAVITY * dt;
		b->z += b->vz * dt;
		if (b->ball_up) {                       /* up at the ball, paws first */
			b->tuck = b->stretch = 0.0f;
			b->reach = toward(b->reach, 1.0f, dt * 9.0f);
			b->climb = toward(b->climb, 0.8f, dt * 3.0f);
			if (b->ball_x < 0.0f) {
				b->ball_up = false;
			} else if (b->vz <= 0.0f || b->z >= b->ball_z - PAWS_HIGH + 2.0f) {
				b->ball_up = false;
				b->hang_for = 5.0f + 4.0f * rnd(b);
				go_mode(b, G_BALL);
			}
			return true;
		}
		b->tuck = LM_MAX(1.0f - fabsf(b->vz) / 400.0f, 0.0f);
		b->stretch = 1.0f - b->tuck;
		if (b->aim > 0 && b->climb_way) {                       /* the spring at a side: up and forward, the fore paws first */
			const struct ledge *l = window_of(b, b->aim);
			b->tuck = b->stretch = 0.0f;
			if (l && l->sides & side_bit(b->climb_way)) {
				float done = (b->z - b->spring_z) / LM_MAX(b->grab - b->spring_z, 1.0f);
				done = done < 0.0f ? 0.0f : done > 1.0f ? 1.0f : done;
				b->reach = toward(b->reach, done < 0.75f ? 1.0f : 0.2f, dt * 11.0f);
				b->climb = toward(b->climb, 0.25f + 0.75f * done * done, dt * 6.0f);    /* the body comes upright as he goes */
				float want = grip_x(l, b->climb_way), step = LM_MIN(b->vx * dt, fabsf(want - b->x));
				b->x += want > b->x ? step : -step;
				if (b->vz <= 0.0f || b->z >= b->grab) {
					climb_hold(b, b->aim);
				}
				return true;
			}
			b->aim = -1;
			b->climb_way = 0;
		}
		if (b->aim >= 0 && !aim_where(b, b->aim, &tx, &tz))
			b->aim = -1;            /* what he leapt for has gone: he falls */
		if (b->twist != 0.0f)
			turn_to(b, b->twist, 3.5f * dt);
		if (b->aim >= 0) {
			float step = LM_MIN(b->vx * dt, fabsf(tx - b->x));
			b->x += tx > b->x ? step : -step;
			if (b->vz <= 0.0f && b->z <= tz) {
				int to = b->aim;
				b->x = tx;
				b->aim = -1;
				land(b, to, tz);
			}
			return true;
		}
		if (walking) {          /* a leap onto or off the dock carries on forward */
			float step = LM_MIN((b->run > 0.5f ? RUN_MS : WALK_MS) * PPM * dt, fabsf(b->target - b->x));
			b->x += b->target > b->x ? step : -step;
		}
		if (b->vz <= 0.0f) {
			int on;
			float h = below(b, was, &on);
			if (b->z <= h)
				land(b, on, h);
		}
		return true;
	}
	default:                        /* G_LAND */
		b->walk = 0.0f;
		b->crouch = LM_MAX(1.0f - b->mode_time / 0.25f, 0.0f);
		if (b->on > 0 && under != NONE)
			b->z = under;
		if (b->mode_time >= 0.25f) {
			go_mode(b, G_STAND);
			b->twist = 0.0f;
			if (b->flee) {          /* down after the tail: he runs off, as far as he can */
				float lo, hi;
				b->flee = false;
				walk_range(b, &lo, &hi);
				b->target = b->x - lo > hi - b->x ? lo : hi;
				if (fabsf(b->target - b->x) > 40.0f) {
					b->hops = 0;
					b->aim_next = -1;
					b->goes = true;
					b->bow_first = b->dozes = false;
					b->run = 1.0f;
					enter(b, T_RISE);
					return true;
				}
			}
			if (b->state == T_LEAP || b->state == T_CLIMB) {        /* there: turn to the viewer and sit down */
				b->goes = false;
				b->goal = PI_F + (rnd(b) < 0.5f ? -1.0f : 1.0f) * (0.2f + 0.4f * rnd(b));
				enter(b, T_ROUND);
			} else if (b->state != T_TURN && b->state != T_GO && b->state != T_ROUND) {     /* he was not going anywhere: down again */
				b->hops = 0;
				b->aim_next = -1;
				b->goes = b->bow_first = b->dozes = false;
				enter(b, T_SETTLE);
			}
		}
		return true;
	}
}

static void brain_umbrella(struct brain *b, float dt)
{
	bool lively = (b->mode != G_STAND && b->mode != G_LAND) || b->eat > 0.1f ||          /* no cap of snow stays on a head that does this */
	              b->state == T_EAT || b->state == T_CLIMB || b->state == T_DESCEND || b->state == T_LEAP || b->state == T_CHASE || b->state == T_HOP ||
	              b->state == T_BAT || b->state == T_DANCE || b->state == T_FRIGHT || b->state == T_WASH;
	b->crumble = LM_MAX(b->crumble - dt / 1.4f, 0.0f);
	if (lively) {
		if (b->snow > 0.12f && b->crumble <= 0.0f) {
			b->crumble = 1.0f;
			b->crumbled = b->snow;
		}
		b->snow = 0.0f;
	}
	bool umbrella = (b->wx == WX_RAIN) && !b->mail && !b->mood &&
	                ((b->mode == G_HELD && b->by_tail) ||
	                 ((b->mode == G_STAND || b->mode == G_LAND) &&
	                  (b->state == T_SIT || b->state == T_GO || b->state == T_TURN || b->state == T_RISE || b->state == T_SETTLE || b->state == T_ROUND)));
	b->wx_on = toward(b->wx_on, umbrella ? 1.0f : 0.0f, dt * 3.0f);
	if (b->mode == G_HELD)
		b->spill = 0.0f;
	else if (b->spill <= 0.0f && b->fill > 0.15f) {
		b->spill = b->fill;
		b->fill = b->spill_t = 0.0f;
		b->land_t = -1.0f;
	}
	if (b->spill > 0.0f) {
		b->spill_t += dt;
		if (b->land_t < 0.0f && b->mode != G_FLY)
			b->land_t = 0.0f;
		if (b->land_t >= 0.0f && (b->land_t += dt) > 3.5f)
			b->spill = 0.0f;
	}
	if (umbrella && b->mode == G_HELD && b->wx_on > 0.9f)
		b->fill = LM_MIN(b->fill + dt / 14.0f, 1.0f);
	else
		b->fill = toward(b->fill, 0.0f, dt * 3.0f);
	bool going = b->mode == G_STAND && b->state == T_GO;
	if (going && !b->was_go)        /* (in the rain now and then a walk is taken like a gentleman) */
		b->two_go = b->wx == WX_RAIN && rnd(b) < 0.35f;
	b->was_go = going;
	b->two = toward(b->two, going && b->two_go && umbrella && b->run < 0.1f ? 1.0f : 0.0f, dt * 3.0f);
	if (b->mode != G_STAND)
		b->two = 0.0f;
}

static void brain_tick(struct brain *b, float dt)
{
	b->air = b->crouch = b->tuck = b->stretch = 0.0f;
	brain_poses(b, dt);
	brain_mind(b, dt);
	brain_umbrella(b, dt);
	if (brain_ground(b, dt))
		return;
	b->time += dt;
	b->beg_in = LM_MAX(b->beg_in - dt, 0.0f);
	if (!b->hungry) {
		b->begging = false;
		if (b->state == T_BEG)
			enter(b, T_SIT);
	} else if (!b->begging && b->beg_in <= 0.0f && b->petted <= 0.0f) {      /* a battery is nearly empty: go and tell */
		if (b->state == T_LIE) {
			b->dozes = false;
			b->wait = LM_MIN(b->wait, b->time);             /* (up first) */
		} else if (b->state == T_SIT && b->on > 0) {
			go_down(b);
		} else if (b->state == T_SIT) {
			float to = LM_CLAMP(room_of(b) * 0.5f + b->beg_off, 0.0f, room_of(b));
			b->begging = true;
			b->hops = 0;
			b->bow_first = b->down = false;
			b->aim_next = -1;
			b->target = to;
			b->goes = fabsf(to - b->x) > 20.0f;
			b->run = fabsf(to - b->x) > 400.0f ? 1.0f : 0.0f;
			enter(b, T_RISE);
		}
	}
	if (b->mood == LM_PET_MOOD_WATCH && b->state == T_SIT && b->mode == G_STAND) {
		float lo, hi;                   /* not there yet: no sitting about */
		walk_range(b, &lo, &hi);
		if (b->on > 0 || LM_MIN(b->x - lo, hi - b->x) > 45.0f)
			b->wait = LM_MIN(b->wait, b->time + 0.3f);
	}
	if (b->lap && b->on != b->lap && window_of(b, b->lap) && b->state == T_SIT)
		b->wait = LM_MIN(b->wait, b->time + 0.3f);
	if (b->state == T_LIE && (b->lap ? b->on != b->lap : (b->on & LM_PET_LAP) != 0))
		b->wait = LM_MIN(b->wait, b->time);
	if (b->mood == LM_PET_MOOD_WATCH && b->state == T_SIT) {
		bool right = b->x > room_of(b) * 0.5f;
		turn_to(b, right ? PI_F * 0.5f + 0.55f : PI_F * 1.5f - 0.55f, 0.8f * dt);
		b->gaze_yaw = right ? -0.55f : 0.55f;
		b->gaze_pitch = -0.12f;
		b->gaze = toward(b->gaze, 1.0f, dt * 9.0f);
	}
	if (b->food_x > 0.0f && !b->food_go && !b->mood && !b->vacuum && b->sulk <= 0.0f && b->mode == G_STAND &&
	    (b->state == T_SIT || b->state == T_LIE || b->state == T_WASH)) {         /* food: whatever he was at can wait */
		if (b->state == T_WASH)
			enter(b, T_SETTLE);
		b->dozes = false;
		b->wait = LM_MIN(b->wait, b->time + (b->state == T_LIE ? 0.0f : 0.3f));
	}
	if (b->state != T_EAT || b->mode != G_STAND)
		b->eat = toward(b->eat, 0.0f, dt * 4.0f);
	if (b->boxed && (b->mode != G_STAND || (b->state != T_LIE_DOWN && b->state != T_LIE) || b->box_x <= 0.0f))
		b->boxed = false;
	if (b->vacuum && !b->mood) {
		if (b->state == T_LIE)
			b->wait = LM_MIN(b->wait, b->time);
		else if (b->state == T_WASH)
			enter(b, T_SETTLE);
		if (b->mode == G_STAND && b->state == T_SIT) {
			b->bristle = LM_MAX(b->bristle, toward(b->bristle, 0.85f, dt * 6.0f));
			b->gaze_yaw = 0.35f * sinf(b->mode_time * 0.9f);        /* (where is it now) */
			b->gaze_pitch = 0.45f;
			b->gaze = toward(b->gaze, 1.0f, dt * 9.0f);
			b->mode_time += dt;
		}
	}
	if (b->shake > 0.0f) {
		b->shake = LM_MAX(b->shake - dt / 1.1f, 0.0f);
		b->snow *= expf(-dt * 4.0f);
	} else if (b->wx == WX_SNOW) {
		b->snow = LM_MIN(b->snow + dt / 35.0f, 1.0f);
		b->shake_in -= dt;
		if (b->shake_in <= 0.0f && b->snow > 0.5f && b->mode == G_STAND && (b->state == T_SIT || b->state == T_GO)) {
			b->shake = 1.0f;
			b->shake_in = 50.0f + 40.0f * rnd(b);
		}
	} else {
		b->snow = toward(b->snow, 0.0f, dt * 0.2f);
	}
	b->dance_in = b->beat ? LM_MAX(b->dance_in - dt, 0.0f) : 1.0f;        /* (a new tune: he is up soon) */
	if (b->beat && b->dance_in <= 0.0f && b->petted <= 0.0f && !b->mail && !b->mood && !b->vacuum && !b->begging && !(b->hungry && b->beg_in <= 0.0f)) {
		if (b->state == T_LIE && !b->dozes) {
			b->wait = LM_MIN(b->wait, b->time);             /* (up first) */
		} else if (b->state == T_SIT) {
			b->dance_for = 18.0f + 22.0f * rnd(b);
			b->move = b->move_to = floorf(rnd(b) * 4.0f);
			enter(b, T_DANCE);
		}
	}
	switch (b->state) {
	case T_DANCE: {                 /* up on his hind legs; he turns from side to side, and at times all the way round */
		bool on = b->beat && b->time < b->dance_for && !(b->hungry && b->beg_in <= 0.0f);
		b->stand = LM_MIN(b->stand + dt * 4.0f, 1.0f);
		b->walk = b->lie = 0.0f;
		float swing = PI_F + 0.45f * sinf(PI_F * b->nod_beat / 4.0f);
		float in_way = fmodf(b->nod_beat, 4.0f * DANCE_BEATS);
		if (on && in_way >= 3.0f * DANCE_BEATS && in_way < 3.0f * DANCE_BEATS + 4.0f)
			swing = PI_F + 2.0f * PI_F * (in_way - 3.0f * DANCE_BEATS) / 4.0f;      /* a turn, in four beats */
		float d = swing - b->yaw;
		d -= 2.0f * PI_F * floorf(d / (2.0f * PI_F) + 0.5f);
		float step = on ? 7.0f * dt : 0.0f;
		b->yaw += d < -step ? -step : d > step ? step : d;
		b->yaw -= 2.0f * PI_F * floorf(b->yaw / (2.0f * PI_F));      /* (turns round do not add up) */
		if (b->dance >= 1.0f && on) {
			float beat = sinf(PI_F * b->nod_beat);
			b->air = 0.035f * (1.0f - beat * beat) * (b->move >= 1.0f && b->move <= 1.5f ? 1.0f : 0.0f);   /* (arms up: a little jump between the beats) */
		}
		if (!on) {
			b->dance_for = LM_MIN(b->dance_for, b->time);
			if (b->dance <= 0.0f && turn_to(b, PI_F + 0.3f, 2.0f * dt)) {
				b->dance_in = 12.0f + 25.0f * rnd(b);
				b->yaw = PI_F + 0.3f;
				enter(b, T_SETTLE);
			}
		}
		break;
	}
	case T_SIT:
		b->stand = b->walk = b->lie = 0.0f;
		if (b->time >= b->wait)
			decide(b);
		break;
	case T_RISE:
		b->stand = LM_MIN(b->time / 0.9f, 1.0f);
		if (b->time >= 0.9f)
			enter(b, b->spotting ? T_SPOT : b->stalking ? T_STALK : b->chasing ? T_CHASE : b->bow_first ? T_BOW : b->hops > 0 ? T_HOP : b->goes ? T_TURN : b->aim_next < 0 ? T_SETTLE : b->down ? T_DESCEND : b->climb_way ? T_CLIMB : T_LEAP);
		break;
	case T_BOW:                     /* down in front, hold, up again */
		b->stand = 1.0f;
		b->walk = 0.0f;
		if (b->time >= 3.0f) {
			b->bow_first = false;
			enter(b, b->goes ? T_TURN : T_SETTLE);
		}
		break;
	case T_WASH:
		b->stand = b->walk = b->lie = 0.0f;
		if (b->time >= b->wait + 0.6f) {
			b->wait = 3.0f + 8.0f * rnd(b);
			enter(b, T_SIT);
		}
		break;
	case T_TURN:
		b->walk = 0.5f;
		b->dist += 0.15f * dt;
		if (turn_to(b, heading_to(b), dt))
			enter(b, T_GO);
		break;
	case T_GO: {
		float left = fabsf(b->target - b->x), pace = (b->run > 0.5f ? RUN_MS : WALK_MS) * PPM;
		float k = LM_MIN(b->time / 0.5f + 0.25f, 1.0f) * LM_MIN(left / 40.0f + 0.25f, 1.0f);      /* eased at both ends */
		float step = pace * k * dt;
		b->walk = LM_MIN(k * 1.3f, 1.0f);
		b->dist += LM_MIN(step, left) / PPM;
		if (left <= step && b->food_go) {
			b->x = b->target;
			b->walk = b->run = 0.0f;
			b->goes = b->food_go = false;
			enter(b, b->food_x > 0.0f ? T_EAT : T_SETTLE);
		} else if (left <= step && (b->tree_go || b->box_go)) {
			b->x = b->target;
			b->walk = b->run = 0.0f;
			b->goes = false;
			if (b->box_go) {
				b->boxed = b->dozes = true;
				b->wait = 50.0f;
				enter(b, T_LIE_DOWN);
			} else {
				b->swipe = 0;
				enter(b, T_BAT);
			}
			b->tree_go = b->box_go = false;
		} else if (left <= step && b->ball_go) {               /* under the ball */
			b->x = b->target;
			b->walk = b->run = 0.0f;
			b->goes = b->ball_go = false;
			enter(b, b->ball_x >= 0.0f ? T_BALL : T_SETTLE);
		} else if (left <= step && b->aim_next >= 0) {          /* where he leaps from */
			b->x = b->target;
			b->walk = b->run = 0.0f;
			b->goes = false;
			enter(b, b->down ? T_DESCEND : b->climb_way ? T_CLIMB : T_LEAP);
		} else if (left <= step) {
			b->x = b->target;
			b->walk = b->run = 0.0f;
			b->goal = b->begging ? PI_F : PI_F + (rnd(b) < 0.5f ? -1.0f : 1.0f) * (0.2f + 0.4f * rnd(b));
			b->goes = false;
			b->swap = b->swap_to = rnd(b) < 0.5f ? 0.0f : 1.0f;     /* (unseen while he stands: the tail comes down on either side) */
			b->loose = b->loose_to = rnd(b) < 0.3f ? 1.0f : 0.0f;
			enter(b, T_ROUND);
		} else {
			b->x += b->target > b->x ? step : -step;
		}
		break;
	}
	case T_BALL: {                  /* under it: a long look up, gathering himself, and up */
		b->stand = 1.0f;
		b->walk = 0.0f;
		if (b->ball_x < 0.0f) {
			enter(b, T_SETTLE);
			break;
		}
		if (!turn_to(b, PI_F * 0.5f + CLIMB_TURN, 1.8f * dt)) {
			b->walk = 0.5f;
			b->time = 0.0f;
			break;
		}
		b->gaze_yaw = 0.0f;
		b->gaze_pitch = -0.55f;
		b->gaze = toward(b->gaze, b->time < 0.9f ? 1.0f : 0.0f, dt * 9.0f);
		b->crouch = LM_CLAMP((b->time - 0.8f) / 0.5f, 0.0f, 1.0f);
		if (b->time >= 1.45f) {
			b->vz = sqrtf(2.0f * GRAVITY * LM_MAX(b->ball_z - PAWS_HIGH + 16.0f - b->z, 40.0f));
			b->aim = b->aim_next = -1;
			b->crouch = b->gaze = 0.0f;
			b->ball_up = true;
			go_mode(b, G_FLY);
		}
		break;
	}
	case T_EAT: {                   /* head down in the bowl, munching, until it is empty */
		b->stand = 1.0f;
		b->walk = 0.0f;
		if (b->food_x <= 0.0f || b->vacuum || b->mood) {
			enter(b, T_SETTLE);
			break;
		}
		if (!turn_to(b, b->food_left ? PI_F * 1.5f - 0.12f : PI_F * 0.5f + 0.12f, 2.0f * dt)) {
			b->walk = 0.5f;
			b->time = 0.0f;
			break;
		}
		b->eat = toward(b->eat, fmodf(b->time, 5.0f) < 4.2f ? 1.0f : 0.45f, dt * 2.5f);      /* (now and then he comes up to chew) */
		break;
	}
	case T_BAT: {                   /* at the tree: three hops at the lowest branches, and with each a bauble comes off */
		b->stand = 1.0f;
		b->walk = 0.0f;
		if (b->tree_x <= 0.0f || b->time >= 5.6f) {
			b->air = b->tuck = b->stretch = b->crouch = 0.0f;
			enter(b, T_SETTLE);
			break;
		}
		if (b->swipe == 0 && !turn_to(b, PI_F * 0.5f + 0.12f, 2.0f * dt)) {
			b->walk = 0.5f;
			b->time = 0.0f;
			break;
		}
		float u = fmodf(b->time, 1.8f);
		int lap = (int)(b->time / 1.8f);
		b->air = b->tuck = b->stretch = 0.0f;
		if (u < 0.7f) {
			b->crouch = 0.7f * sinf(PI_F * 0.5f * LM_MIN(u / 0.45f, 1.0f));
		} else if (u < 1.3f) {
			float k = (u - 0.7f) / 0.6f;
			b->crouch = 0.0f;
			b->air = 0.20f * 4.0f * k * (1.0f - k);
			b->stretch = sinf(PI_F * k);
			if (k >= 0.5f && b->swipe == lap && lap < 3) {
				b->swipe++;
				b->bats++;
			}
		} else {
			b->crouch = 0.4f * (1.0f - (u - 1.3f) / 0.5f);
		}
		break;
	}
	case T_SPOT: {                  /* a patch of the ball's light on the floor: he faces it, gathers, pounces - and it is somewhere else */
		b->stand = 1.0f;
		b->walk = 0.0f;
		b->spotting = false;
		float mid = b->x + TOM_W * 0.5f;
		if (b->time >= b->spot_for && b->spot_t <= 0.0f) {
			enter(b, T_SETTLE);
			break;
		}
		if (b->spot_t <= 0.0f && !turn_to(b, heading_of(b, b->spot_x - TOM_W * 0.5f), 2.2f * dt)) {
			b->walk = 0.5f;
			b->dist += 0.15f * dt;
			break;
		}
		if (b->spot_t <= 0.0f)
			b->spot_from = b->x;
		b->spot_t += dt;
		float u = b->spot_t;
		if (u < 0.75f) {
			b->crouch = 0.65f * sinf(PI_F * 0.5f * LM_MIN(u / 0.45f, 1.0f));
		} else if (u < 1.25f) {
			float k = (u - 0.75f) / 0.5f, lo, hi;
			walk_range(b, &lo, &hi);
			float to = LM_CLAMP(b->spot_x - TOM_W * 0.5f + (b->spot_x > mid ? -28.0f : 28.0f), lo, hi);
			b->x = b->spot_from + (to - b->spot_from) * k * k * (3.0f - 2.0f * k);
			b->air = 0.14f * 4.0f * k * (1.0f - k);
			b->tuck = sinf(PI_F * k);
			b->stretch = 1.0f - b->tuck;
		} else {
			b->crouch = LM_MAX(1.0f - (u - 1.25f) / 0.3f, 0.0f);
			if (u >= 1.55f) {
				float room = room_of(b) + TOM_W, far_ = 70.0f + 30.0f * rnd(b), side = rnd(b) < 0.5f ? -1.0f : 1.0f;
				if (mid + side * far_ < 40.0f || mid + side * far_ > room - 40.0f)
					side = -side;
				b->spot_x = mid + side * far_;
				b->spot_hue++;
				b->spot_t = 0.0f;
			}
		}
		break;
	}
	case T_CLIMB: {                 /* at the foot of it: face it, and up - from his feet when it comes down to him, else with a jump */
		const struct ledge *l = b->aim_next > 0 ? window_of(b, b->aim_next) : NULL;
		b->stand = 1.0f;
		b->walk = 0.0f;
		if (!l || !b->climb_way || !(l->sides & side_bit(b->climb_way)) || fabsf(grip_x(l, b->climb_way) - b->x) > SPRING_BACK + 60.0f) {
			b->aim_next = -1;
			b->climb_way = 0;
			enter(b, T_SETTLE);
			break;
		}
		if (!turn_to(b, face_of(b->climb_way) > 0 ? PI_F * 0.5f + CLIMB_TURN : PI_F * 1.5f - CLIMB_TURN, 1.6f * dt)) {
			b->walk = 0.5f;
			b->time = 0.0f;
			break;
		}
		b->crouch = LM_MIN(b->time / 0.4f, 1.0f);                /* gathers himself ... */
		if (b->time >= 0.55f) {                                  /* ... and springs at it */
			float grab = LM_MAX(l->bot - 100.0f, b->z + 78.0f);        /* from there his upper paws are on it */
			grab = LM_MIN(grab, LM_MAX(l->top - PAWS_HIGH, b->z + 24.0f));
			b->spring_z = b->z;
			b->grab = grab;
			b->vz = sqrtf(2.0f * GRAVITY * (grab - b->z + 8.0f));
			b->vx = fabsf(grip_x(l, b->climb_way) - b->x) / (b->vz / GRAVITY) * 1.15f;
			b->aim = b->aim_next;
			b->aim_next = -1;
			b->on = 0;
			b->crouch = 0.0f;
			go_mode(b, G_FLY);
		}
		break;
	}
	case T_DESCEND: {               /* at the end of the window: turn his back to the edge, and over it backwards */
		const struct ledge *l = window_of(b, b->on);
		b->stand = 1.0f;
		b->walk = 0.0f;
		if (!l || !b->down || !(l->sides & side_bit(b->climb_way))) {
			b->aim_next = -1;
			b->climb_way = 0;
			b->down = false;
			enter(b, T_SETTLE);
			break;
		}
		if (!turn_to(b, face_of(b->climb_way) > 0 ? PI_F * 0.5f + CLIMB_TURN : PI_F * 1.5f - CLIMB_TURN, 1.4f * dt)) {
			b->walk = 0.5f;
			b->time = 0.0f;
			break;
		}
		b->crouch = LM_MIN(b->time / 0.4f, 1.0f);
		if (b->time >= 0.5f) {
			b->aim_next = -1;
			b->on_wx = l->wx;
			b->on_top = l->top;
			b->pull = 1.0f;
			b->pull_x = grip_x(l, b->climb_way);
			b->pull_z = l->top - PAWS_HIGH;
			b->slide = 0.0f;
			go_mode(b, G_CLIMB);
		}
		break;
	}
	case T_FRIGHT: {                /* up with a start, bristling, and a long look at what it was */
		float s = b->time;
		b->walk = 0.0f;
		b->lie = LM_MAX(b->lie - dt * 7.0f, 0.0f);
		b->stand = LM_MIN(b->stand + dt * 8.0f, 1.0f);
		if (s > 0.1f && s < 0.55f) {
			float u = (s - 0.1f) / 0.45f;
			b->air = 0.12f * 4.0f * u * (1.0f - u);
			b->tuck = 0.2f * sinf(PI_F * u);
		}
		if (s > 0.35f) {                        /* where the cards come up: high on the right */
			float dx = b->span - 120.0f - (b->x + TOM_W * 0.5f), turn = atan2f(dx / PPM, -0.9f) - b->yaw;
			while (turn > PI_F)
				turn -= 2.0f * PI_F;
			while (turn < -PI_F)
				turn += 2.0f * PI_F;
			b->gaze_yaw = turn < -1.1f ? -1.1f : turn > 1.1f ? 1.1f : turn;
			b->gaze_pitch = -0.45f;
			b->gaze = toward(b->gaze, s < 1.9f ? 1.0f : 0.0f, dt * 12.0f);
		}
		if (s >= 2.2f && b->lie <= 0.0f)
			enter(b, T_SETTLE);
		break;
	}
	case T_BEG:                     /* sitting up at the viewer, an empty battery over his head, saying so */
		b->stand = b->walk = b->lie = 0.0f;
		turn_to(b, PI_F, 0.5f * dt);
		b->gaze_yaw = 0.0f;
		b->gaze_pitch = -0.22f;
		b->gaze = toward(b->gaze, 1.0f, dt * 9.0f);
		if ((b->time >= 0.6f && b->time - dt < 0.6f) || (b->time >= 4.5f && b->time - dt < 4.5f) || (b->time >= 8.5f && b->time - dt < 8.5f))
			b->meows++;
		if (b->time >= 12.0f) {
			b->begging = false;
			b->beg_in = BEG_AGAIN;
			b->wait = 4.0f + 8.0f * rnd(b);
			enter(b, T_SIT);
		}
		break;
	case T_LEAP: {                  /* face it, gather himself, and go */
		float tx, tz;
		b->stand = 1.0f;
		b->walk = 0.0f;
		if (b->aim_next < 0 || !aim_where(b, b->aim_next, &tx, &tz)) {
			b->aim_next = -1;
			enter(b, T_SETTLE);
			break;
		}
		if (!turn_to(b, heading_of(b, tx), dt)) {
			b->walk = 0.5f;
			b->time = 0.0f;
			break;
		}
		b->crouch = LM_MIN(b->time / 0.35f, 1.0f);
		if (b->time >= 0.45f) {
			float apex = LM_MAX(b->z, tz) + TOSS_OVER, up = apex - b->z, down = apex - tz;
			float flight = sqrtf(2.0f * up / GRAVITY) + sqrtf(2.0f * down / GRAVITY);
			b->vz = sqrtf(2.0f * GRAVITY * up);
			b->vx = fabsf(tx - b->x) / flight * 1.05f;
			b->aim = b->aim_next;
			b->aim_next = -1;
			b->on = 0;
			b->crouch = 0.0f;
			go_mode(b, G_FLY);
		}
		break;
	}
	case T_CHASE: {                 /* after the pointer, along what he stands on; under it he gathers himself and jumps at it */
		float lo, hi, mid = b->x + TOM_W * 0.5f, up = b->my - b->z;
		b->stand = 1.0f;
		b->lie = 0.0f;
		walk_range(b, &lo, &hi);
		float to = b->mx - TOM_W * 0.5f;
		to = to < lo ? lo : to > hi ? hi : to;
		float left = fabsf(to - b->x);
		if (b->pounce > 0.0f) {                         /* crouch, up at it, land */
			float s = b->pounce += dt;
			b->walk = 0.0f;
			if (s < 0.35f) {
				b->crouch = sinf(PI_F * 0.5f * s / 0.35f);
			} else if (s < 0.9f) {
				float u = (s - 0.35f) / 0.55f;
				b->air = 0.17f * 4.0f * u * (1.0f - u);
				b->tuck = 0.3f * sinf(PI_F * u);
				b->stretch = 1.0f - b->tuck;
			} else if (s < 1.15f) {
				b->crouch = LM_MAX(1.0f - (s - 0.9f) / 0.25f, 0.0f);
			} else {
				b->pounce = 0.0f;
				b->wait = b->time + 1.0f + 1.5f * rnd(b);        /* not again at once */
			}
			break;
		}
		if (b->time > (b->eager ? 8.0f : 12.0f) || b->still > 2.5f || fabsf(b->mx - mid) > 700.0f || up > 480.0f || up < -250.0f) {
			chase_end(b);
			break;
		}
		if (left > (b->walk > 0.0f ? 14.0f : 45.0f)) {
			b->target = to;
			if (!turn_to(b, heading_to(b), 2.2f * dt)) {
				b->walk = 0.5f;
				b->dist += 0.2f * dt;
				break;
			}
			b->run = left > 130.0f ? 1.0f : 0.0f;
			float step = LM_MIN((b->run > 0.5f ? RUN_MS : WALK_MS * 1.3f) * PPM * dt, left);
			b->x += to > b->x ? step : -step;
			b->walk = 1.0f;
			b->dist += step / PPM;
		} else {
			b->walk = b->run = 0.0f;
			if (fabsf(b->mx - mid) < 90.0f && up > 40.0f && up < 280.0f && b->time >= b->wait) {
				b->pounce = dt;
			} else {
				b->crouch = 0.45f;              /* waiting for it, low */
			}
		}
		break;
	}
	case T_STALK: {                 /* creeps up on a mouse of his own footing, crouches, lunges; a mouse that bolts is run after for a while */
		float d = 0.0f, lo, hi;
		const struct prey *p = prey_near(b, &d);
		b->stand = 1.0f;
		b->lie = 0.0f;
		if (b->pounce > 0.0f) {                         /* crouch, lunge, land, and ask whether he got it */
			float s = b->pounce += dt;
			b->walk = 0.0f;
			if (s < 0.35f) {
				b->crouch = sinf(PI_F * 0.5f * s / 0.35f);
			} else if (s < 0.9f) {
				float u = (s - 0.35f) / 0.55f;
				b->air = 0.17f * 4.0f * u * (1.0f - u);
				b->tuck = 0.3f * sinf(PI_F * u);
				b->stretch = 1.0f - b->tuck;
				b->x = b->lunge_from + (b->lunge_to - b->lunge_from) * u;
			} else if (s < 1.25f) {
				b->crouch = LM_MAX(1.0f - (s - 0.9f) / 0.35f, 0.0f);
				if (!b->catch_asked) {
					b->catch_asked = true;
					b->catch_ask = true;
				}
			} else {
				stalk_end(b, 3.0f + 2.0f * rnd(b));     /* (nothing: it is gone, he looks away) */
			}
			break;
		}
		if (!p || b->time > 25.0f || b->mode != G_STAND) {
			stalk_end(b, 5.0f);
			break;
		}
		walk_range(b, &lo, &hi);
		float rel_mid = b->x - (b->on > 0 ? b->on_wx : 0.0f) + TOM_W * 0.5f;
		float to = b->x + (p->x + p->w * 0.5f - rel_mid) - 0.0f;       /* (his left edge when the middles are one) */
		to = to < lo ? lo : to > hi ? hi : to;
		b->target = to;
		float dist = fabsf(d);
		bool bolted = p->speed > 220.0f;                 /* (a dart is 150: a mouse that bolts is 310) */
		if (bolted && b->time > 2.0f && dist > 260.0f) {         /* lost it */
			stalk_end(b, 4.0f);
			break;
		}
		if (!turn_to(b, heading_to(b), 2.4f * dt)) {
			b->walk = 0.5f;
			b->dist += 0.15f * dt;
			break;
		}
		if (dist > (bolted ? 190.0f : LUNGE_FROM) && fabsf(to - b->x) > 4.0f) {
			bool far_ = dist > 470.0f || bolted;               /* (a running cat is seen from 420 px: he runs only while he is further off than that) */
			float pace = far_ ? RUN_MS * PPM * 0.9f : STALK_PXS;
			float step = LM_MIN(pace * dt, fabsf(to - b->x));
			b->run = far_ ? 1.0f : 0.0f;
			b->walk = 1.0f;
			b->crouch = far_ ? 0.0f : 0.4f;
			b->x += to > b->x ? step : -step;
			b->dist += step / PPM;
			b->lunge_wait = 0.0f;
		} else {                                        /* near: he waits a moment, low, then lunges */
			b->walk = b->run = 0.0f;
			b->crouch = 0.55f;
			b->lunge_wait += dt;
			if (b->lunge_wait >= (bolted ? 0.0f : 0.4f)) {
				b->lunge_from = b->x;
				b->lunge_to = to + (to > b->x ? 25.0f : -25.0f);
				b->lunge_to = LM_CLAMP(b->lunge_to, lo, hi);
				b->catch_asked = false;
				b->growls++;
				b->pounce = dt;
			}
		}
		break;
	}
	case T_ROUND:
		b->walk = 0.5f;
		b->dist += 0.15f * dt;
		if (turn_to(b, b->goal, dt))
			enter(b, T_SETTLE);
		break;
	case T_SETTLE:
		b->walk = 0.0f;
		b->stand = LM_MAX(1.0f - b->time / 0.9f, 0.0f);
		if (b->time >= 0.9f) {
			b->wait = b->mail ? 6.0f : 5.0f + 15.0f * rnd(b);
			enter(b, b->begging ? T_BEG : T_SIT);
		}
		break;
	case T_LIE_DOWN:
		b->lie = LM_MIN(b->time / 3.0f, 1.0f);
		if (b->time >= 3.0f)
			enter(b, T_LIE);
		break;
	case T_LIE:
		b->lie = 1.0f;
		if (b->time >= b->wait)
			enter(b, T_GET_UP);
		break;
	case T_GET_UP:
		b->lie = LM_MAX(1.0f - b->time / 3.0f, 0.0f);
		if (b->time >= 3.0f) {
			if (rnd(b) < (b->dozes ? 0.8f : 0.3f)) {        /* up from a sleep a cat stretches */
				b->dozes = false;
				b->bow_first = true;
				enter(b, T_RISE);
			} else {
				b->wait = 3.0f + 8.0f * rnd(b);
				enter(b, T_SIT);
			}
		}
		break;
	case T_HOP: {                   /* crouch 0.3 s, in the air 0.55 s, land 0.25 s */
		float s = b->time;
		b->stand = 1.0f;
		if (s < 0.3f) {
			b->crouch = sinf(PI_F * 0.5f * s / 0.3f);
		} else if (s < 0.85f) {
			float u = (s - 0.3f) / 0.55f;
			b->air = 0.16f * 4.0f * u * (1.0f - u);         /* (low enough to stay in the window) */
			b->tuck = sinf(PI_F * u);
			b->stretch = 1.0f - b->tuck;
		} else {
			b->crouch = LM_MAX(1.0f - (s - 0.85f) / 0.25f, 0.0f);
		}
		if (s >= 1.1f) {
			if (--b->hops > 0)
				b->time = 0.0f;
			else
				enter(b, T_SETTLE);
		}
		break;
	}
	}
}

/* A letter for him to bring (or, `on` false, it is out of his mouth). Whatever he idles at, he leaves it and goes. */
static void brain_mail(struct brain *b, bool on)
{
	b->mail = on;
	if (!on)
		return;
	b->dozes = false;
	if (b->state == T_SIT || b->state == T_LIE || b->state == T_WASH)
		b->wait = LM_MIN(b->wait, b->time + 0.3f);
}

/* menu.h `mood`: something for him to go and do, or (kind 0) no longer. */
static void brain_mood(struct brain *b, int kind, int id)
{
	b->mood = kind;
	b->lap = kind == LM_PET_MOOD_LAP ? id : 0;
	if (kind == LM_PET_MOOD_NONE)
		return;
	b->dozes = b->ball_go = b->spotting = b->begging = b->tree_go = b->box_go = b->boxed = b->food_go = false;
	if (b->state == T_SIT || b->state == T_WASH || (b->state == T_LIE && b->on != b->lap))
		b->wait = LM_MIN(b->wait, b->time + 0.3f);
}

/* A notification came up: he starts at it, unless he is in the middle of something that cannot be dropped, or has just done so. */
static void brain_notice(struct brain *b)
{
	bool free_ = b->state == T_SIT || b->state == T_SETTLE || b->state == T_LIE || b->state == T_LIE_DOWN || b->state == T_GET_UP || b->state == T_WASH
		     || b->state == T_GO || b->state == T_TURN || b->state == T_ROUND || b->state == T_BOW || b->state == T_BEG || b->state == T_DANCE;
	if (b->mode != G_STAND || !free_ || b->mail || b->mood || b->vacuum || b->fright_wait > 0.0f)      /* (his own letter's card does not frighten him) */
		return;
	b->fright_wait = FRIGHT_AGAIN;
	b->hops = 0;
	b->goes = b->bow_first = b->dozes = b->begging = b->down = false;
	b->aim_next = -1;
	b->climb_way = 0;
	b->walk = b->run = b->interest = b->pounce = b->petted = 0.0f;
	enter(b, T_FRIGHT);
}

static void brain_step(struct brain *b, float dt)
{
	if (dt > 0.4f)                  /* (more than the longest picture: asleep, 330 ms) */
		dt = 0.4f;
	while (dt > 1e-5f) {
		float d = LM_MIN(dt, 1.0f / 60.0f);
		brain_tick(b, d);
		dt -= d;
	}
}

/* a floor that became narrower (another screen, another resolution) takes him back in */
static void brain_span(struct brain *b, float span)
{
	b->span = span;
	if (b->on > 0)
		return;
	if (b->x > room_of(b))
		b->x = room_of(b);
	if (b->target > room_of(b))
		b->target = room_of(b);
}

/* How long a picture lasts, ms: smooth while he goes somewhere, seldom while he only breathes and blinks (a frame costs 15 .. 25 ms of one core). */
static int frame_ms(const struct brain *b)
{
	if (b->mode != G_STAND || b->state == T_FRIGHT)
		return 33;
	if (b->state == T_CHASE || b->state == T_STALK)
		return 45;
	if (b->purr > 0.0f)
		return 50;
	if (b->gaze > 0.0f && b->still < 0.5f)
		return 70;
	if (b->state == T_SIT && (b->swap != b->swap_to || b->loose != b->loose_to))
		return 50;              /* (the tail is on its way) */
	if (b->nod > 0.0f)
		return 80;
	switch (b->state) {
	case T_GO: case T_HOP: return 45;
	case T_SIT: return 200;
	case T_WASH: case T_BOW: case T_LEAP: case T_CLIMB: case T_DESCEND: return 50;
	case T_BEG: return 70;
	case T_SPOT: case T_BAT: case T_EAT: return 40;
	case T_BALL: return 45;
	case T_DANCE: return 50;
	case T_LIE: return b->sleep >= 1.0f ? 330 : 170;
	default: return 65;
	}
}

/* ... and sitting, his pictures come closer together for a blink: it is over in 180 ms (matrixcat.c) and would fall between two of them. `t` is pose()'s. */
static int pace_ms(const struct brain *b, float t)
{
	int ms = frame_ms(b);
	if (b->state != T_SIT || ms <= 125)
		return ms;
	float tb = fmodf(t + 1.3f, 4.6f);
	return tb < 0.18f ? 60 : LM_MIN(ms, (int)((4.6f - tb) * 1000.0f) + 45);
}

/* ---- the picture -------------------------------------------------------------------------------------------------------------- */

static const uint8_t *g_glyph[MCAT_GLYPHS];

/* the letters of the fur: the same spread over the rain's alphabet as in the block world */
static void fur_alphabet(void)
{
	uint32_t set[160];
	int n = 0;
	for (uint32_t c = '0'; c <= '9'; c++)
		set[n++] = c;
	for (uint32_t c = 'A'; c <= 'Z'; c++)
		set[n++] = c;
	for (const char *q = ":.=*+-<>|\"'~^?!#$%&@"; *q; q++)
		set[n++] = (uint32_t)(unsigned char)*q;
	for (uint32_t c = 0xc0; c <= 0xff && n < 150; c++)
		if (c != 0xd7 && c != 0xf7)
			set[n++] = c;
	for (uint32_t c = 0x2550; c <= 0x256c && n < 158; c += 3)
		set[n++] = c;
	for (int i = 0; i < MCAT_GLYPHS; i++)
		g_glyph[i] = lm_font_glyph(set[(i * 7) % n]);
}

static float g_shadow = 1.0f;           /* 0 while he flies: there is no floor right under him */
static void ray_of(float px, float py, float d[3]);

static void pose(struct mcat *c, const struct brain *b, float t)
{
	g_shadow = b->mode == G_FLY || b->mode == G_HELD || b->mode == G_CLIMB || b->mode == G_BALL ? 0.0f : 1.0f;
	static const float cam[3] = { 0.0f, CAM_H, -CAM_D }, lcol[3] = { 255.0f, 232.0f, 190.0f };
	static const float ldir[3] = { -0.40f, 0.70f, -0.59f };
	struct mcat_state st = { .x = 0.0f, .z = 0.0f, .yaw = b->yaw, .stand = b->stand, .lie = b->lie, .walk = b->walk, .dist = b->dist,
				 .run = b->run * b->walk, .air = b->air, .crouch = b->crouch, .tuck = b->tuck, .stretch = b->stretch,
				 .swap = b->swap, .loose = b->loose, .low = b->low, .wash = b->wash, .bow = b->bow, .eat = b->eat, .sleep = b->sleep, .hang = b->hang, .swing = b->swing, .climb = b->climb, .climb_step = b->climb_step, .reach = b->reach,
				 .stroll = b->two * b->two * (3.0f - 2.0f * b->two), .bristle = b->bristle, .nod = b->nod, .nod_beat = b->nod_beat, .dance = b->dance, .dance_move = b->move,
				 .gaze = b->gaze, .gaze_yaw = b->gaze_yaw, .gaze_pitch = b->gaze_pitch, .purr = b->purr,
				 .tail = b->tail, .tail_tilt = -b->swing * sinf(b->yaw), .tail_roll = b->swing_z * sinf(b->yaw), .fight = b->fight, .hiss = b->hiss };
	if (b->brk > 0.0f && b->tail <= 0.0f) {         /* break dancing: down on his head or his back, spinning round */
		st.dance = b->dance * (1.0f - b->brk);
		st.yaw = b->yaw + b->spin;
		if (b->brk_kind) {
			st.tail = b->brk;
			st.crown = 1.0f;
			st.freeze = b->frz;
		} else {
			st.back = b->brk;
			st.kick = 1.0f - b->frz;
		}
		mcat_pose_state(c, t, &st, cam, g_glyph, MCAT_GLYPHS, ldir, lcol, 0.8f);
		float to_y = b->brk_kind ? 0.01f : 0.23f;       /* the crown on the floor / the back on it, under where he stood */
		st.x -= b->brk * c->grip[0];
		st.z -= b->brk * c->grip[2];
		st.air += b->brk * (to_y - c->grip[1]);
	}
	mcat_pose_state(c, t, &st, cam, g_glyph, MCAT_GLYPHS, ldir, lcol, 0.8f);
	if (b->tail > 0.0f) {           /* by the tail: the hand (LM_PET_TAIL_X, _Y of the window) is where the compositor keeps the pointer - he hangs from there */
		float d[3];
		ray_of((float)LM_PET_TAIL_X, (float)LM_PET_TAIL_Y, d);
		float k = (c->grip[2] + CAM_D) / d[2];
		st.x += k * d[0] - c->grip[0];
		st.air += CAM_H + k * d[1] - c->grip[1];
		mcat_pose_state(c, t, &st, cam, g_glyph, MCAT_GLYPHS, ldir, lcol, 0.8f);
	}
	c->att_k = 0.016f;
}

/* The soft shadow on the floor at (x, z): an ellipse along the way he faces, fainter while he is off the floor. 0 .. 1. */
static float floor_shadow(const struct mcat *c, float x, float z)
{
	static float yaw = -100.0f, s, co;
	if (c->yaw != yaw) {            /* (asked for every pixel) */
		yaw = c->yaw;
		s = sinf(yaw);
		co = cosf(yaw);
	}
	float along = x * s + z * co, across = x * co - z * s;
	float half_l = 0.40f + 0.12f * c->stand, half_w = 0.27f;
	float d = along * along / (half_l * half_l) + across * across / (half_w * half_w);
	if (d >= 1.6f)
		return 0.0f;
	float k = 1.0f - d / 1.6f;
	return g_shadow * 0.55f * k * k * (1.6f - 0.6f * k) * LM_MAX(1.0f - 3.0f * c->air, 0.2f);
}

/* The ray of window pixel (px, py): from the camera, unit direction `d`. */
static void ray_of(float px, float py, float d[3])
{
	const float f = PPM * CAM_D, cy = (float)FLOOR_ROW - PPM * CAM_H;
	d[0] = (px - (float)TOM_W * 0.5f) / f;
	d[1] = (cy - py) / f;
	d[2] = 1.0f;
	float len = sqrtf(d[0] * d[0] + d[1] * d[1] + 1.0f);
	d[0] /= len;
	d[1] /= len;
	d[2] /= len;
}

static float shadow_along(const struct mcat *c, const float d[3])
{
	if (d[1] >= -1e-4f)
		return 0.0f;
	float t = -CAM_H / d[1];
	return floor_shadow(c, t * d[0], -CAM_D + t * d[2]);
}

/* Is the cat on this ray at all? `rgb` gets its colour as seen over black. */
static bool hit_black(const struct mcat *c, const struct mcat_cull *cull, const float d[3], float rgb[3], float *through, bool *tail)
{
	static const float o[3] = { 0.0f, CAM_H, -CAM_D };
	rgb[0] = rgb[1] = rgb[2] = 0.0f;
	return mcat_shade_part(c, cull, o, d, 100.0f, 1.0f / (PPM * CAM_D), rgb, through, tail);
}

/* One ray in full: premultiplied colour and alpha, 0 .. 255. */
static void sample(const struct mcat *c, const struct mcat_cull *cull, float px, float py, float out[4])
{
	float d[3], black[3], through;
	ray_of(px, py, d);
	float shadow = shadow_along(c, d);
	if (!hit_black(c, cull, d, black, &through, NULL)) {
		out[0] = out[1] = out[2] = 0.0f;
		out[3] = 255.0f * shadow;
		return;
	}
	float a = 1.0f - (through < 0.0f ? 0.0f : through > 1.0f ? 1.0f : through);
	for (int i = 0; i < 3; i++) {
		out[i] = black[i] < 0.0f ? 0.0f : black[i] > 255.0f ? 255.0f : black[i];
		a = LM_MAX(a, out[i] / 255.0f);                 /* (the eyes' glow adds light: premultiplied colour may not exceed alpha) */
	}
	out[3] = 255.0f * (a + (1.0f - a) * shadow);
}

static uint32_t pack(const float v[4])
{
	uint32_t a = (uint32_t)(v[3] + 0.5f), r = (uint32_t)(v[0] + 0.5f), g = (uint32_t)(v[1] + 0.5f), b = (uint32_t)(v[2] + 0.5f);
	a = LM_MIN(a, 255u);
	return a << 24 | LM_MIN(r, a) << 16 | LM_MIN(g, a) << 8 | LM_MIN(b, a);
}

#define TILE 8
#define EDGE_REACH 1                    /* pixels round a miss that are looked at closely */
#define TAIL_BAND (TOM_H / LM_PET_TAIL_MAX + 1)

static uint8_t g_tail[TOM_H][TOM_W];    /* the pixels where it is his tail that is seen (render) */

/* Where the tail is (menu.h `tail`): in every band of rows the biggest stretch of tail pixels (a gap of more than 6 columns parts two), as
 * "x,y,w,h;..." - a stretch of fewer than 6 pixels in all is left out. `w` x `h` = the picture, `ww` x `wh` = the surface. */
static void tail_rects(int w, int h, int ww, int wh, char *out, size_t cap)
{
	size_t len = 0;
	out[0] = 0;
	if (w > TOM_W)
		w = TOM_W;
	if (h > TOM_H)
		h = TOM_H;
	for (int y0 = 0; y0 < h; y0 += TAIL_BAND) {
		int y1 = LM_MIN(y0 + TAIL_BAND, h), best = 0, bx0 = 0, bx1 = 0, run = 0, rx0 = -1, rx1 = -1, gap = 0;
		for (int x = 0; x <= w; x++) {
			int n = 0;
			for (int y = y0; x < w && y < y1; y++)
				n += g_tail[y][x];
			if (n) {
				if (rx0 < 0)
					rx0 = x;
				rx1 = x;
				run += n;
				gap = 0;
			} else if (rx0 >= 0 && (++gap > 6 || x == w)) {
				if (run > best) {
					best = run;
					bx0 = rx0;
					bx1 = rx1;
				}
				rx0 = -1;
				run = gap = 0;
			}
		}
		if (best < 6)
			continue;
		int ry0 = y1, ry1 = y0;
		for (int y = y0; y < y1; y++)
			for (int x = bx0; x <= bx1; x++)
				if (g_tail[y][x]) {
					ry0 = LM_MIN(ry0, y);
					ry1 = LM_MAX(ry1, y);
				}
		int n = snprintf(out + len, cap - len, "%s%d,%d,%d,%d", len ? ";" : "", bx0 * ww / w, ry0 * wh / h, LM_MAX((bx1 + 1 - bx0) * ww / w, 1), LM_MAX((ry1 + 1 - ry0) * wh / h, 1));
		if (n < 0 || (size_t)n >= cap - len)
			break;
		len += (size_t)n;
	}
}

/*
 * The whole window as premultiplied ARGB, `w` x `h` = TOM_W x TOM_H. Only the tiles his bounding spheres cover are traced, and a tile's rays look only
 * at the parts that can be behind it (mcat_cull): one ray a pixel first, and
 * then 2 x 2 rays with their alpha only along the silhouette (the fluffy shell and the whiskers are there); inside he is solid.
 */
static void render(const struct mcat *c, uint32_t *dst, int w, int h, int stride)
{
	enum { TW = (TOM_W + TILE - 1) / TILE, TH = (TOM_H + TILE - 1) / TILE };
	static bool tile[TH][TW];
	static struct mcat_cull cull[TH][TW];
	static uint8_t hit[TOM_H][TOM_W];
	const float f = PPM * CAM_D, cy = (float)FLOOR_ROW - PPM * CAM_H;
	float sph[MCAT_PRIMS + 16][4];
	int n = mcat_spheres(c, sph, MCAT_PRIMS + 16);
	if (w > TOM_W)
		w = TOM_W;
	if (h > TOM_H)
		h = TOM_H;
	memset(tile, 0, sizeof(tile));
	memset(hit, 0, sizeof(hit));
	memset(g_tail, 0, sizeof(g_tail));
	for (int i = 0; i < n; i++) {
		float z = LM_MAX(sph[i][2] + CAM_D, 0.5f);
		float sx = (float)TOM_W * 0.5f + f * sph[i][0] / z, sy = cy - f * (sph[i][1] - CAM_H) / z;
		float r = f * sph[i][3] / LM_MAX(z - sph[i][3], 0.5f) + 3.0f;
		for (int ty = 0; ty < TH; ty++)
			for (int tx = 0; tx < TW; tx++) {
				float dx = sx - LM_MIN(LM_MAX(sx, (float)(tx * TILE)), (float)(tx * TILE + TILE));
				float dy = sy - LM_MIN(LM_MAX(sy, (float)(ty * TILE)), (float)(ty * TILE + TILE));
				if (dx * dx + dy * dy <= r * r)
					tile[ty][tx] = true;
			}
	}
	for (int ty = 0; ty < TH; ty++)
		for (int tx = 0; tx < TW; tx++) {
			if (!tile[ty][tx])
				continue;
			static const float o[3] = { 0.0f, CAM_H, -CAM_D };
			float axis[3], corner[3], spread = 0.0f;
			ray_of((float)(tx * TILE) + 0.5f * TILE, (float)(ty * TILE) + 0.5f * TILE, axis);
			for (int k = 0; k < 4; k++) {           /* the angle to the tile's corners */
				ray_of((float)((tx + (k & 1)) * TILE), (float)((ty + (k >> 1)) * TILE), corner);
				float dot = LM_MIN(axis[0] * corner[0] + axis[1] * corner[1] + axis[2] * corner[2], 1.0f);
				spread = LM_MAX(spread, sqrtf(1.0f - dot * dot) / dot);
			}
			mcat_cull(c, o, axis, spread, &cull[ty][tx]);
		}
	for (int y = 0; y < h; y++) {
		uint32_t *row = dst + (size_t)y * (size_t)stride;
		for (int x = 0; x < w; x++) {
			float d[3], rgb[3];
			ray_of((float)x + 0.5f, (float)y + 0.5f, d);
			const struct mcat_cull *near_ = &cull[y / TILE][x / TILE];
			bool tl = false;
			if (tile[y / TILE][x / TILE] && hit_black(c, near_, d, rgb, NULL, &tl)) {
				float v[4] = { LM_MIN(rgb[0], 255.0f), LM_MIN(rgb[1], 255.0f), LM_MIN(rgb[2], 255.0f), 255.0f };
				hit[y][x] = 1;
				g_tail[y][x] = tl;
				if (v[0] < 60.0f && v[1] < 60.0f && v[2] < 60.0f)       /* dark: his pupil, or only the glow beside an eye, which is see-through */
					sample(c, near_, (float)x + 0.5f, (float)y + 0.5f, v);
				row[x] = pack(v);
			} else {
				float v[4] = { 0.0f, 0.0f, 0.0f, 255.0f * shadow_along(c, d) };
				row[x] = pack(v);
			}
		}
	}
	for (int y = 0; y < h; y++) {
		uint32_t *row = dst + (size_t)y * (size_t)stride;
		for (int x = 0; x < w; x++) {
			if (!tile[y / TILE][x / TILE])
				continue;
			bool in = false, out = false;
			for (int dy = -EDGE_REACH; dy <= EDGE_REACH; dy++)
				for (int dx = -EDGE_REACH; dx <= EDGE_REACH; dx++) {
					int qx = x + dx, qy = y + dy;
					bool q = qx >= 0 && qy >= 0 && qx < w && qy < h && hit[qy][qx];
					in = in || q;
					out = out || !q;
				}
			if (!in || !out)
				continue;
			float sum[4] = { 0, 0, 0, 0 };
			for (int s = 0; s < 4; s += 3) {        /* two samples, corner to corner: four looked the same and cost a fifth of the picture more */
				float one[4];
				sample(c, &cull[y / TILE][x / TILE], (float)x + ((s & 1) ? 0.75f : 0.25f), (float)y + ((s & 2) ? 0.75f : 0.25f), one);
				for (int j = 0; j < 4; j++)
					sum[j] += one[j] * 0.5f;
			}
			row[x] = pack(sum);
		}
	}
}

/* ---- what the computer is up to ------------------------------------------------------------------------------------------------- */

static bool first_line(const char *dir, const char *file, char *out, size_t n)
{
	char path[600];
	snprintf(path, sizeof(path), "%s/%s", dir, file);
	FILE *f = fopen(path, "r");
	if (!f)
		return false;
	bool ok = fgets(out, (int)n, f) != NULL;
	fclose(f);
	if (ok)
		out[strcspn(out, "\n")] = 0;
	return ok;
}

/* Is some sound card playing? (card* / pcm*p / sub* / status of /proc/asound, or $MELLAGUI_ASOUND_DIR: "state: RUNNING") */
static bool sound_playing(const char *root)
{
	DIR *cards = opendir(root);
	if (!cards)
		return false;
	bool playing = false;
	struct dirent *c, *p, *s;
	while (!playing && (c = readdir(cards))) {
		if (strncmp(c->d_name, "card", 4) || !isdigit((unsigned char)c->d_name[4]))
			continue;
		char card[300];
		snprintf(card, sizeof(card), "%s/%s", root, c->d_name);
		DIR *pcms = opendir(card);
		while (pcms && !playing && (p = readdir(pcms))) {
			size_t n = strlen(p->d_name);
			if (strncmp(p->d_name, "pcm", 3) || p->d_name[n - 1] != 'p')
				continue;
			char pcm[400];
			snprintf(pcm, sizeof(pcm), "%s/%.32s", card, p->d_name);
			DIR *subs = opendir(pcm);
			while (subs && !playing && (s = readdir(subs))) {
				if (strncmp(s->d_name, "sub", 3))
					continue;
				char sub_dir[500], line[64];
				snprintf(sub_dir, sizeof(sub_dir), "%s/%.32s", pcm, s->d_name);
				playing = first_line(sub_dir, "status", line, sizeof(line)) && !strcmp(line, "state: RUNNING");
			}
			if (subs)
				closedir(subs);
		}
		if (pcms)
			closedir(pcms);
	}
	closedir(cards);
	return playing;
}

/* Is some battery nearly empty and not charging - the computer's, or a mouse's or a keyboard's? (/sys/class/power_supply or $MELLAGUI_POWER_ROOT) */
static bool battery_empty(const char *root)
{
	DIR *d = opendir(root);
	if (!d)
		return false;
	bool empty = false;
	struct dirent *e;
	while (!empty && (e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		char dir[400], v[64];
		snprintf(dir, sizeof(dir), "%s/%.64s", root, e->d_name);
		if (!first_line(dir, "type", v, sizeof(v)) || strcasecmp(v, "Battery"))
			continue;
		if (first_line(dir, "present", v, sizeof(v)) && !strcmp(v, "0"))
			continue;
		if (first_line(dir, "status", v, sizeof(v)) && (!strcasecmp(v, "Charging") || !strcasecmp(v, "Full")))
			continue;
		if (first_line(dir, "capacity", v, sizeof(v)))
			empty = atoi(v) <= BATTERY_LOW;
		else if (first_line(dir, "capacity_level", v, sizeof(v)))         /* (a mouse may tell only a level) */
			empty = !strcasecmp(v, "Low") || !strcasecmp(v, "Critical");
	}
	closedir(d);
	return empty;
}

/* ---- the window ---------------------------------------------------------------------------------------------------------------- */

struct app {
	struct wlwin win;
	uint32_t settings;
	struct brain brain;
	struct mcat cat;
	uint32_t seed;
	bool born;                      /* the width of the floor is known */
	bool screen_off, hidden;        /* the monitors sleep; he is not shown (settings screen-off, tom-hidden): either way he rests */
	float span;
	float dock_x0, dock_x1, dock_top;       /* the setting tom-dock */
	int placed, placed_z, placed_on;        /* what the compositor was told last */
	bool sound, was_held;                   /* the "sound feedback" setting; so that a lift meows once */
	double purred;                          /* when the last purr was started */
	double sensed, sense_every;             /* when sound and batteries were looked at last, and how often */
	int heard;                              /* looks in a row with sound playing */
	bool card_plays;                        /* ... at the last look */
	struct audiocap *cap;                   /* listening to what the computer plays, while it plays */
	struct tombeat beat;
	double cap_loud, cap_quiet, cap_not_before, beat_told;  /* since when there is something to hear (0 = not), and since when not; no new listening before; the beat said last */
	unsigned notes;                         /* the setting tom-notes as last seen */
	bool noted, startle;                    /* it has been seen; it grew */
	int meows, growls, squeaks;             /* brain.meows, .growls and .squeaks answered */
	int hisses, yowls;                      /* ... and .hisses, .yowls */
	int input[20][4], ninput;               /* where the pointer finds him: the input region sent last */
	char tail[400];                         /* where his tail is (`tail`), as sent last */
	bool grip_tail;                         /* `grip`: the hold that begins is by the tail */
	int seal;                               /* the colour of the seal on the letter he carries */
	int env[4];                             /* where its envelope is, as sent last */
	int ball_x, ball_z;                     /* `ball` as it came (-1: none) */
	struct ledge ledge[LEDGE_MAX];          /* mellagui_menu_v1 `ledges`, as it came */
	int nledge;
	bool ledges_new;
	double t0, last, world_at, box_at, bowl_at;
	int bats;                               /* brain.bats answered */
	int tree_room;                          /* the setting tom-tree + 1 (0: not told) */
};

/* ---- listening ----------------------------------------------------------------------------------------------------------------- */

/* Is one of the sound server's outputs playing? A Bluetooth speaker is no card in /proc/asound: only the server knows of it. */
static bool sink_playing(void)
{
	const char *prog = getenv("MELLAGUI_PACTL");
	char cmd[PATH_MAX + 64], line[512];
	if (setenv("MELLAGUI_TOM_PACTL_RUN", prog && *prog ? prog : "pactl", 1))
		return false;
	snprintf(cmd, sizeof(cmd), "timeout 1 \"$MELLAGUI_TOM_PACTL_RUN\" list short sinks 2>/dev/null");
	FILE *f = popen(cmd, "re");
	if (!f)
		return false;
	bool playing = false;
	while (fgets(line, sizeof(line), f))
		playing = playing || strstr(line, "\tRUNNING") != NULL;
	pclose(f);
	return playing;
}

static void listen_stop(struct app *a, double again_in, double now)
{
	audiocap_stop(a->cap);
	a->cap = NULL;
	a->cap_loud = a->cap_quiet = 0.0;
	a->cap_not_before = now + again_in;
}

/*
 * Is it music, and what is its beat? While a sound card plays he listens to what the computer itself puts out (the output's monitor, not a microphone;
 * $MELLAGUI_TOM_SOUND = another source, "none" = not at all). Listening may keep the card running, so the end of the music is told by the silence heard,
 * not by the card. Where nothing can be listened to, a card that has played for a while will have to do - for nodding; without a beat heard
 * he does not dance.
 */
static void listen(struct app *a, double now, bool card_plays)
{
	const char *src = getenv("MELLAGUI_TOM_SOUND");
	if (!src || !*src)
		src = "pulse:@DEFAULT_MONITOR@";
	bool can = strcmp(src, "none") && audiocap_available();
	if (!a->cap && can && card_plays && a->heard >= 2 && now >= a->cap_not_before) {
		char err[160];
		tombeat_reset(&a->beat);
		a->cap = audiocap_start(src, NULL, err, sizeof(err));
		a->cap_quiet = now;
		if (!a->cap)
			a->cap_not_before = now + 60.0;
	}
	if (!a->cap) {
		a->brain.music = !can && a->heard >= MUSIC_HEARD;
		a->brain.beat = false;
		a->brain.tempo = 0.0f;
		return;
	}
	static int16_t pcm[2 * 4096];
	size_t n, got = 0;
	while ((n = audiocap_read(a->cap, pcm, 4096)) > 0 && got < 8 * AUDIOCAP_RATE) {
		tombeat_feed(&a->beat, pcm, n);
		got += n;
	}
	if (a->beat.level >= LOUD) {
		a->cap_quiet = 0.0;
		if (a->cap_loud == 0.0)
			a->cap_loud = now;
	} else if (a->cap_quiet == 0.0) {
		a->cap_quiet = now;
	}
	double patience = 20.0 * a->sense_every;                /* 2 s at the normal pace */
	a->brain.music = a->cap_loud != 0.0 && now - a->cap_loud >= 2.0 * a->sense_every && (a->cap_quiet == 0.0 || now - a->cap_quiet < patience);
	if (a->cap_quiet != 0.0 && now - a->cap_quiet >= patience) {
		a->brain.music = a->brain.beat = false;
		a->brain.tempo = 0.0f;
		listen_stop(a, 5.0 * a->sense_every, now);      /* (a silent stream someone holds open: not over and over) */
		return;
	}
	if (got && now - a->beat_told >= 0.5) {
		float bpm, phase, sure = tombeat_get(&a->beat, &bpm, &phase);
		a->beat_told = now;
		float held;
		if (tombeat_steady(&a->beat, &held)) {          /* (not heard for a moment: on at the same tempo) */
			a->brain.tempo = held / 60.0f;
			a->brain.beat_at = a->beat.missed ? -1.0f : phase;
		} else {
			a->brain.tempo = sure > 0.15f ? bpm / 60.0f : 0.0f;
			a->brain.beat_at = sure > 0.15f ? phase : -1.0f;
		}
	}
	float unused;
	a->brain.beat = a->brain.music && tombeat_steady(&a->beat, &unused);
}

static void settings_event(struct wlc *c, uint32_t id, uint32_t op, const union lm_arg *args, void *data)
{
	(void)c;
	(void)id;
	struct app *a = data;
	if (op != LM_MELLAGUI_SETTINGS_V1_EVT_VALUE)
		return;
	if (!strcmp(args[0].s, "tom-notes")) {
		unsigned n = (unsigned)strtoul(args[1].s, NULL, 10);
		a->startle = a->startle || (a->noted && n != a->notes);
		a->notes = n;
		a->noted = true;
	}
	if (!strcmp(args[0].s, "sound"))
		a->sound = !strcmp(args[1].s, "1");
	if (!strcmp(args[0].s, "screen-off"))
		a->screen_off = !strcmp(args[1].s, "1");
	else if (!strcmp(args[0].s, "tom-hidden"))
		a->hidden = !strcmp(args[1].s, "1");
	else if (!strcmp(args[0].s, "tom-tree"))
		a->tree_room = atoi(args[1].s) + 1;
	else if (!strcmp(args[0].s, "tom-span"))
		a->span = (float)atoi(args[1].s);
	else if (!strcmp(args[0].s, "tom-dock") && sscanf(args[1].s, "%f,%f,%f", &a->dock_x0, &a->dock_x1, &a->dock_top) != 3)
		a->dock_x0 = a->dock_x1 = a->dock_top = 0.0f;
}

/* "id,wx,x0,x1,top;..." (menu.h) */
static int ledges_parse(const char *list, struct ledge *out)
{
	int n = 0, id, sides, used;
	float wx, x0, x1, top, wr, bot;
	while (n < LEDGE_MAX && sscanf(list, "%d,%f,%f,%f,%f,%f,%f,%d;%n", &id, &wx, &x0, &x1, &top, &wr, &bot, &sides, &used) == 8) {
		if (id > 0 && x1 >= x0)         /* (x0 = x1: where his window is, with no footing on it) */
			out[n++] = (struct ledge){ id, wx, x0, x1, top, wr, bot, sides };
		list += used;
	}
	return n;
}

static void on_ledges(struct wlwin *w, const char *list)
{
	struct app *a = w->data;
	a->nledge = ledges_parse(list, a->ledge);
	a->ledges_new = true;
}

static void on_global(struct wlwin *w, uint32_t name, const char *iface, uint32_t ver)
{
	(void)ver;
	struct app *a = w->data;
	if (!strcmp(iface, "mellagui_settings_v1"))
		a->settings = wlc_bind(w->c, w->registry, name, &lm_mellagui_settings_v1_interface, 1, settings_event, a);
}

/* Where the pointer finds him: for every band of the picture (a tenth of its height) the stretch where he is solid. `ww` x `wh` = the surface. */
static int input_of(const uint32_t *px, int pw, int ph, int ww, int wh, int r[20][4])
{
	int n = 0, band = (ph + 19) / 20;
	for (int y0 = 0; y0 < ph && n < 20; y0 += band) {
		int x0 = pw, x1 = -1;
		for (int y = y0; y < ph && y < y0 + band; y += 2)
			for (int x = 0; x < pw; x++)
				if ((px[(size_t)y * pw + x] >> 24) > 200) {     /* (not his shadow) */
					x0 = LM_MIN(x0, x);
					x1 = LM_MAX(x1, x);
				}
		if (x1 < 0)
			continue;
		r[n][0] = x0 * ww / pw;
		r[n][1] = y0 * wh / ph;
		r[n][2] = (x1 + 1 - x0) * ww / pw;
		r[n][3] = LM_MIN(band, ph - y0) * wh / ph;
		n++;
	}
	return n;
}

/* An empty battery over his head, `k` 0..1 = how much of it there is: what he is asking about. Like the hearts, never solid enough to be part of him. */
static void battery_sign(uint32_t *dst, int w, int h, float t, float k)
{
	int cx = w / 2, cy = 30 + (int)(1.5f * sinf(t * 3.0f));
	for (int y = cy - 11; y <= cy + 11; y++)
		for (int x = cx - 20; x <= cx + 20; x++) {
			if (x < 0 || y < 0 || x >= w || y >= h)
				continue;
			int dx = x - cx, dy = y - cy;
			bool body = dx >= -16 && dx <= 12 && dy >= -8 && dy <= 8;
			bool rim = body && (dx < -14 || dx > 10 || dy < -6 || dy > 6);
			bool nub = dx > 12 && dx <= 16 && dy >= -4 && dy <= 4;
			bool fill = dx >= -12 && dx <= -7 && dy >= -4 && dy <= 4;       /* what is left in it */
			if (!body && !nub)
				continue;
			const float rimc[3] = { 245.0f, 245.0f, 245.0f }, low[3] = { 235.0f, 60.0f, 50.0f }, back[3] = { 40.0f, 40.0f, 48.0f };
			const float *col = rim || nub ? rimc : fill ? low : back;
			float a = k * 0.78f;
			uint32_t d = dst[(size_t)y * w + x], da = d >> 24;
			uint32_t out = (uint32_t)(255.0f * a + (float)da * (1.0f - a) + 0.5f) << 24;
			for (int n = 0; n < 3; n++) {
				int shift = 16 - 8 * n;
				out |= (uint32_t)LM_MIN(col[n] * a + (float)((d >> shift) & 255u) * (1.0f - a) + 0.5f, 255.0f) << shift;
			}
			dst[(size_t)y * w + x] = out;
		}
}

/* Little hearts that rise from over his head while he purrs, `k` 0..1 = how much of them there is. Never solid enough to be part of him (input_of). */
static void hearts(uint32_t *dst, int w, int h, float t, float k, float head_y)
{
	for (int i = 0; i < 3; i++) {
		float u = fmodf(t * 0.55f + (float)i / 3.0f, 1.0f);
		float cx = (float)w * (0.5f + 0.12f * (float)(i - 1)) + 6.0f * sinf(6.2831853f * (u + 0.3f * (float)i));
		float cy = head_y * (float)h / (float)TOM_H - u * 34.0f * (float)h / (float)TOM_H;
		float r = (4.5f + 2.0f * u) * (float)h / (float)TOM_H, a = 0.78f * k * sinf(3.14159265f * u);
		for (int y = (int)(cy - 1.4f * r); y <= (int)(cy + 1.4f * r); y++)
			for (int x = (int)(cx - 1.4f * r); x <= (int)(cx + 1.4f * r); x++) {
				if (x < 0 || y < 0 || x >= w || y >= h)
					continue;
				float px = ((float)x - cx) / r, py = (cy - (float)y) / r;
				float q = px * px + py * py - 1.0f;
				if (q * q * q - px * px * py * py * py > 0.0f)  /* outside the heart curve */
					continue;
				uint32_t d = dst[(size_t)y * w + x], out = 0;
				const float col[4] = { 120.0f, 90.0f, 255.0f, 255.0f };  /* b g r a */
				for (int n = 0; n < 4; n++) {
					float v = (float)((d >> (8 * n)) & 255u) * (1.0f - a) + col[n] * a;
					out |= (uint32_t)(v + 0.5f) << (8 * n);
				}
				dst[(size_t)y * w + x] = out;
			}
	}
}

/*
 * The envelope in his mouth: a sheet in the world, bitten by its top edge, hanging from there a little askew (and swinging as he walks), turned with his
 * head but never quite edge-on. Every sample asks the cat whether he is in front of the paper, so the muzzle and the whiskers lie over it.
 * `r` = where it is in the TOM_W x TOM_H window (x, y, w, h). None when his head is turned away.
 */
#define ENV_W 0.215f                    /* metres */
#define ENV_H 0.132f
static void envelope(const struct mcat *c, const struct brain *b, uint32_t *dst, int w, int h, int seal, int r[4])
{
	static const float o[3] = { 0.0f, CAM_H, -CAM_D };
	float at[3], fwd[3];
	r[0] = r[1] = r[2] = r[3] = 0;
	mcat_mouth(c, at, fwd);
	if (fwd[2] > 0.55f)             /* (the camera is towards -z) */
		return;
	float fl = hypotf(fwd[0], fwd[2]), fx = fl > 1e-3f ? fwd[0] / fl : 0.0f, fz = fl > 1e-3f ? fwd[2] / fl : -1.0f;
	float turn = LM_CLAMP(0.58f * atan2f(fx, -fz), -0.72f, 0.72f);
	float U[3] = { cosf(turn), 0.0f, sinf(turn) }, D[3] = { 0.22f * fx, -1.0f, 0.22f * fz };        /* across the paper, and down it */
	float dot = D[0] * U[0] + D[2] * U[2], len;
	D[0] -= dot * U[0];
	D[2] -= dot * U[2];
	len = sqrtf(D[0] * D[0] + D[1] * D[1] + D[2] * D[2]);
	float tilt = 0.17f + 0.10f * b->walk * sinf(b->dist * 16.0f), ct = cosf(tilt), stl = sinf(tilt);
	for (int k = 0; k < 3; k++) {
		float u0 = U[k], d0 = D[k] / len;
		U[k] = ct * u0 + stl * d0;
		D[k] = ct * d0 - stl * u0;
	}
	float N[3] = { U[1] * D[2] - U[2] * D[1], U[2] * D[0] - U[0] * D[2], U[0] * D[1] - U[1] * D[0] };
	const float bite_u = 0.42f, bite_v = 0.13f;
	float corner[3];                /* the paper's top left corner */
	for (int k = 0; k < 3; k++)
		corner[k] = at[k] - bite_u * ENV_W * U[k] - bite_v * ENV_H * D[k];
	float x0 = TOM_W, y0 = TOM_H, x1 = 0, y1 = 0;
	for (int i = 0; i < 4; i++) {
		float q[3];
		for (int k = 0; k < 3; k++)
			q[k] = corner[k] + (i & 1) * ENV_W * U[k] + (i >> 1) * ENV_H * D[k];
		float f = PPM * CAM_D / (q[2] + CAM_D), px = (float)TOM_W * 0.5f + f * q[0], py = (float)FLOOR_ROW - PPM * CAM_H - f * (q[1] - CAM_H);
		x0 = LM_MIN(x0, px); x1 = LM_MAX(x1, px);
		y0 = LM_MIN(y0, py); y1 = LM_MAX(y1, py);
	}
	x0 = LM_MAX(floorf(x0), 0.0f); y0 = LM_MAX(floorf(y0), 0.0f);
	x1 = LM_MIN(ceilf(x1), (float)TOM_W); y1 = LM_MIN(ceilf(y1), (float)TOM_H);
	if (x1 <= x0 || y1 <= y0)
		return;
	r[0] = (int)x0; r[1] = (int)y0; r[2] = (int)(x1 - x0); r[3] = (int)(y1 - y0);
	struct mcat_cull head = { 0 };  /* only his head can be in front of it: it hangs before his chest, however far the ruff sticks out */
	for (int i = 0; i < c->n; i++)
		if (c->prim[i].frame)
			head.prims |= (__typeof__(head.prims))1 << i;
	float lit = 0.74f + 0.26f * fabsf(-0.40f * N[0] + 0.70f * N[1] - 0.59f * N[2]);
	float nplane = (corner[0] - o[0]) * N[0] + (corner[1] - o[1]) * N[1] + (corner[2] - o[2]) * N[2];
	float sx = (float)w / TOM_W, sy = (float)h / TOM_H;
	for (int py = (int)(y0 * sy); py < (int)(y1 * sy) && py < h; py++)
		for (int px = (int)(x0 * sx); px < (int)(x1 * sx) && px < w; px++) {
			float sum[3] = { 0, 0, 0 }, cover = 0.0f;
			for (int s = 0; s < 4; s++) {
				float d[3];
				ray_of(((float)px + ((s & 1) ? 0.75f : 0.25f)) / sx, ((float)py + ((s & 2) ? 0.75f : 0.25f)) / sy, d);
				float dn = d[0] * N[0] + d[1] * N[1] + d[2] * N[2];
				if (fabsf(dn) < 1e-6f)
					continue;
				float t = nplane / dn, p[3], u = 0.0f, v = 0.0f;
				for (int k = 0; k < 3; k++) {
					p[k] = o[k] + t * d[k] - corner[k];
					u += p[k] * U[k] / ENV_W;
					v += p[k] * D[k] / ENV_H;
				}
				if (u < 0.0f || u >= 1.0f || v < 0.0f || v >= 1.0f)
					continue;
				float fur[3] = { 0, 0, 0 }, through = 1.0f;
				mcat_shade_part(c, &head, o, d, t, 1.0f / (PPM * CAM_D), fur, &through, NULL);
				through = LM_CLAMP(through, 0.0f, 1.0f);
				if (through <= 0.0f)
					continue;       /* (he is in front of it here: what is painted already stays) */
				float flap = 0.60f * (1.0f - fabsf(2.0f * u - 1.0f)), col[3] = { 246.0f, 240.0f, 224.0f };
				float k = lit * (0.90f + 0.10f * sinf(PI_F * u));                        /* a slight curl across */
				if (v < flap)
					k *= 0.92f;
				k *= 1.0f - 0.22f * expf(-fabsf(v - flap) * 38.0f) * (v >= flap);        /* the flap's shadow */
				float low = v > 0.62f ? fabsf(fabsf(u - 0.5f) - 0.5f * (1.0f - (v - 0.62f) / 0.75f)) : 1.0f;
				if (low < 0.008f)
					k *= 0.90f;                                                      /* the folds from the lower corners */
				float bu = (u - bite_u) * ENV_W, bv = (v - bite_v) * ENV_H, bd = sqrtf(bu * bu + bv * bv);
				k *= 1.0f - 0.50f * expf(-bd / 0.038f);                                  /* the shade under his chin, and the crease of the bite */
				float edge = LM_MIN(LM_MIN(u, 1.0f - u) * ENV_W, LM_MIN(v, 1.0f - v) * ENV_H);
				if (edge < 0.004f)
					k *= 0.78f;
				float wu = (u - 0.5f) * ENV_W, wv = (v - 0.58f) * ENV_H, wd = sqrtf(wu * wu + wv * wv);
				if (wd < 0.021f) {
					col[0] = (float)(seal >> 16 & 255); col[1] = (float)(seal >> 8 & 255); col[2] = (float)(seal & 255);
					k *= 1.08f - 0.30f * wd / 0.021f - 8.0f * (wu + wv);             /* wax: a dome, lit from the upper left */
				}
				for (int j = 0; j < 3; j++)
					sum[j] += 0.25f * (fur[j] + through * LM_CLAMP(col[j] * k, 0.0f, 255.0f));
				cover += 0.25f;
			}
			if (cover <= 0.0f)
				continue;
			uint32_t was = dst[(size_t)py * w + px], out = (uint32_t)(255.0f * cover + (float)(was >> 24) * (1.0f - cover) + 0.5f) << 24;
			for (int j = 0; j < 3; j++) {
				int shift = 16 - 8 * j;
				out |= (uint32_t)LM_MIN(sum[j] + (float)(was >> shift & 255u) * (1.0f - cover) + 0.5f, 255.0f) << shift;
			}
			dst[(size_t)py * w + px] = out;
		}
}

/* He has got to where he watches from: an end of the screen. */
static bool at_watch(const struct brain *b)
{
	float lo, hi;
	walk_range(b, &lo, &hi);
	return b->mood == LM_PET_MOOD_WATCH && b->mode == G_STAND && b->state == T_SIT && b->on <= 0 && LM_MIN(b->x - lo, hi - b->x) <= 45.0f;
}

/* The camera over his head while he watches: solid, so a click finds it. `r` = where it is in the TOM_W x TOM_H window. */
static void camera_sign(uint32_t *dst, int w, int h, float t, int r[4])
{
	const float cx = TOM_W * 0.5f, cy = 25.0f + 1.5f * sinf(t * 3.0f);
	r[0] = (int)cx - 21;
	r[1] = (int)cy - 17;
	r[2] = 43;
	r[3] = 33;
	float sx = (float)w / TOM_W, sy = (float)h / TOM_H;
	for (int py = 0; py < (int)(48.0f * sy) && py < h; py++)
		for (int px = 0; px < w; px++) {
			float x = ((float)px + 0.5f) / sx - cx, y = ((float)py + 0.5f) / sy - cy;
			bool body = fabsf(x) < 19.0f && y > -10.0f && y < 14.0f && !(fabsf(x) > 16.0f && (y < -7.0f || y > 11.0f));
			bool hump = fabsf(x) < 9.0f && y > -15.0f && y <= -10.0f;
			if (!body && !hump)
				continue;
			float d = sqrtf(x * x + (y - 2.0f) * (y - 2.0f));
			uint32_t col = 0x2e3440;
			if (body && (fabsf(x) > 17.5f || y > 12.5f || (y < -8.5f && fabsf(x) > 9.0f)))
				col = 0xe8e8ec;
			if (d < 10.0f)
				col = d > 8.0f ? 0xe8e8ec : d > 5.0f ? 0x16324f : (x < -1.0f && y < 1.0f ? 0x9fd4ff : 0x2a6db0);
			float rx = x - 13.5f, ry = y + 5.0f;
			if (rx * rx + ry * ry < 7.0f)
				col = fmodf(t, 1.0f) < 0.6f ? 0xff3b30 : 0x6e1c19;
			dst[(size_t)py * w + px] = 0xff000000u | col;
		}
}

/* Patches of the disco ball's light on the floor round him, under him where he is; never solid enough to be part of him (input_of). */
static void light_spots(uint32_t *dst, int w, int h, const struct brain *b, float t)
{
	static const uint32_t hue[5] = { 0xff5fd2, 0x55e6ff, 0xffe14d, 0x8dff6a, 0xb58cff };
	float sx = (float)w / TOM_W, sy = (float)h / TOM_H;
	for (int i = 0; i < 3; i++) {
		float x = b->spot_x - b->x, r = 26.0f, a = 0.95f * b->spot_a;
		if (i) {                /* two fainter ones that drift about */
			x = TOM_W * 0.5f + 95.0f * sinf(t * (0.7f + 0.3f * (float)i) + 2.1f * (float)i);
			r = 16.0f;
			a *= 0.6f;
		}
		uint32_t col = hue[(b->spot_hue + i) % 5];
		float cy = (float)FLOOR_ROW + 1.0f;
		for (int py = (int)((cy - r * 0.42f) * sy); py <= (int)((cy + r * 0.42f) * sy) && py < h; py++)
			for (int px = (int)((x - r) * sx); px <= (int)((x + r) * sx) && px < w; px++) {
				if (px < 0 || py < 0)
					continue;
				float dx = (((float)px + 0.5f) / sx - x) / r, dy = (((float)py + 0.5f) / sy - cy) / (r * 0.42f), q = dx * dx + dy * dy;
				if (q >= 1.0f)
					continue;
				uint32_t was = dst[(size_t)py * w + px];
				if ((was >> 24) > 200)
					continue;               /* (he is in front of it) */
				float k = a * (1.0f - q);
				uint32_t out = (uint32_t)LM_MIN(255.0f * k + (float)(was >> 24) * (1.0f - k), 199.0f) << 24;
				for (int j = 0; j < 3; j++) {
					int shift = 16 - 8 * j;
					out |= (uint32_t)LM_MIN((float)(col >> shift & 255u) * k + (float)(was >> shift & 255u) * (1.0f - k), 199.0f) << shift;
				}
				dst[(size_t)py * w + px] = out;
			}
	}
}

/* ---- the weather on him: an umbrella in the rain, snow on his head ------------------------------------------------------------- */

static void blend(uint32_t *px, uint32_t rgb, float k)
{
	uint32_t was = *px, out = (uint32_t)LM_MIN(255.0f * k + (float)(was >> 24) * (1.0f - k) + 0.5f, 255.0f) << 24;
	for (int j = 0; j < 3; j++) {
		int shift = 16 - 8 * j;
		out |= (uint32_t)LM_MIN((float)(rgb >> shift & 255u) * k + (float)(was >> shift & 255u) * (1.0f - k) + 0.5f, 255.0f) << shift;
	}
	*px = out;
}

/* a drop of water, `len` long along (dx, dy) behind its head; logical pixels */
static void water_drop(uint32_t *dst, int w, int h, float x, float y, float r, float dx, float dy, float len, float a)
{
	float sx = (float)w / TOM_W, sy = (float)h / TOM_H, ex = x + dx * len, ey = y + dy * len;
	int x0 = (int)((LM_MIN(x, ex) - r) * sx), x1 = (int)((LM_MAX(x, ex) + r) * sx), y0 = (int)((LM_MIN(y, ey) - r) * sy), y1 = (int)((LM_MAX(y, ey) + r) * sy);
	for (int py = LM_MAX(y0, 0); py <= y1 && py < h; py++)
		for (int px = LM_MAX(x0, 0); px <= x1 && px < w; px++) {
			float ax = ((float)px + 0.5f) / sx - x, ay = ((float)py + 0.5f) / sy - y;
			float k = len > 0.0f ? LM_CLAMP((ax * dx + ay * dy) / len, 0.0f, 1.0f) : 0.0f;
			float qx = ax - dx * len * k, qy = ay - dy * len * k, rr = r * (1.0f - 0.65f * k), q = (qx * qx + qy * qy) / (rr * rr);
			if (q < 1.0f)
				blend(&dst[(size_t)py * w + px], q < 0.2f ? 0xd6efff : 0x4f9be6, a * LM_MIN((1.0f - q) * 2.5f, 1.0f));
		}
}

static float scatter(int i, int salt)
{
	float v = sinf((float)i * 12.9898f + (float)salt * 78.233f) * 43758.547f;
	return v - floorf(v);
}

/* What was in the umbrella when he was let go: it comes down with him, bursts where he lands, and then he drips. */
static void spill_on(const struct brain *b, uint32_t *dst, int w, int h)
{
	float much = b->spill, t = b->spill_t, mid = TOM_W * 0.5f, floor_y = FLOOR_ROW;
	if (b->land_t < 0.0f) {
		float in = LM_MIN(t / 0.12f, 1.0f);
		for (int i = 0; i < 9; i++)             /* the bulk of it, above and around him */
			water_drop(dst, w, h, 45.0f + 150.0f * scatter(i, 1) + 5.0f * sinf(t * 7.0f + (float)i), 25.0f + 75.0f * scatter(i, 2) + 6.0f * sinf(t * 9.0f + 2.0f * (float)i),
				   (9.0f + 12.0f * scatter(i, 3)) * sqrtf(much) * in, 0.0f, -1.0f, 14.0f, 0.55f);
		for (int i = 0; i < (int)(70.0f * much); i++) {         /* and drops torn off it, left behind as he falls */
			float ph = fmodf(t * (1.4f + scatter(i, 4)) + scatter(i, 5), 1.0f);
			water_drop(dst, w, h, 15.0f + 210.0f * scatter(i, 6), 165.0f - 170.0f * ph, 1.6f + 2.6f * scatter(i, 7), 0.0f, -1.0f, 6.0f + 14.0f * ph, 0.85f * in * (1.0f - ph));
		}
		return;
	}
	float s = b->land_t;
	if (s < 1.4f) {
		float rx = (30.0f + 85.0f * (1.0f - expf(-5.0f * s))) * sqrtf(much), ry = 5.0f + 7.0f * much, fade = 1.0f - s / 1.4f;
		float sx = (float)w / TOM_W, sy = (float)h / TOM_H;
		for (int py = (int)((floor_y - ry) * sy); py < h; py++)
			for (int px = 0; px < w; px++) {
				float x = (((float)px + 0.5f) / sx - mid) / rx, y = (((float)py + 0.5f) / sy - floor_y - 3.0f) / ry, q = x * x + y * y;
				if (py >= 0 && q < 1.0f)
					blend(&dst[(size_t)py * w + px], q > 0.72f ? 0xd6efff : 0x4f9be6, 0.68f * fade * LM_MIN((1.0f - q) * 6.0f, 1.0f));
			}
		for (int i = 0; i < (int)(55.0f * much); i++) {         /* the splash */
			float vx = (scatter(i, 8) * 2.0f - 1.0f) * 210.0f, vy = -(110.0f + 260.0f * scatter(i, 9)), g = 800.0f;
			float x = mid + vx * s, y = floor_y + vy * s + 0.5f * g * s * s, v = sqrtf(vx * vx + (vy + g * s) * (vy + g * s));
			if (y > floor_y + 6.0f)
				continue;
			water_drop(dst, w, h, x, y, 1.8f + 3.2f * scatter(i, 10), -vx / v, -(vy + g * s) / v, 5.0f + v * 0.025f, 0.9f * fade);
		}
	}
	float dry = LM_CLAMP(1.0f - s / 3.5f, 0.0f, 1.0f);
	for (int i = 0; i < (int)(16.0f * much); i++) {                 /* he drips */
		float ph = fmodf(s * (1.0f + 0.7f * scatter(i, 11)) + scatter(i, 12), 1.0f), from = 85.0f + 55.0f * scatter(i, 13);
		water_drop(dst, w, h, 70.0f + 100.0f * scatter(i, 14), from + (floor_y - from) * ph * ph, 2.3f, 0.0f, -1.0f, 3.0f + 9.0f * ph, 0.85f * dry);
	}
}

/* the umbrella's stick, where he is not */
static void stick(uint32_t *dst, int w, int h, float x0, float y0, float x1, float y1, float alpha)
{
	float sx = (float)w / TOM_W, sy = (float)h / TOM_H, vx = x1 - x0, vy = y1 - y0, len2 = LM_MAX(vx * vx + vy * vy, 1.0f);
	for (int py = LM_MAX((int)((LM_MIN(y0, y1) - 2.0f) * sy), 0); py <= (int)((LM_MAX(y0, y1) + 2.0f) * sy) && py < h; py++)
		for (int px = LM_MAX((int)((LM_MIN(x0, x1) - 2.0f) * sx), 0); px <= (int)((LM_MAX(x0, x1) + 2.0f) * sx) && px < w; px++) {
			float ax = ((float)px + 0.5f) / sx - x0, ay = ((float)py + 0.5f) / sy - y0, k = LM_CLAMP((ax * vx + ay * vy) / len2, 0.0f, 1.0f);
			float cov = LM_CLAMP((1.5f - hypotf(ax - k * vx, ay - k * vy)) * sx + 0.5f, 0.0f, 1.0f);
			uint32_t *p = &dst[(size_t)py * w + px];
			if (cov > 0.0f && (*p >> 24) < 120)
				blend(p, 0x6b5138, alpha * cov);
		}
}

static void weather_on(const struct mcat *c, const struct brain *b, uint32_t *dst, int w, int h, float t)
{
	if (b->spill > 0.0f)
		spill_on(b, dst, w, h);
	static float cap_x, cap_y;              /* where the cap was last: it comes down from there */
	if (b->crumble > 0.0f) {
		float s = (1.0f - b->crumble) * 1.4f, sx = (float)w / TOM_W, sy = (float)h / TOM_H;
		for (int i = 0; i < 11; i++) {
			float x = cap_x + (scatter(i, 21) * 2.0f - 1.0f) * (14.0f + 55.0f * s), y = cap_y - 25.0f * scatter(i, 22) * s + 420.0f * s * s;
			float r = (2.2f + 4.0f * scatter(i, 23)) * sqrtf(b->crumbled), ry = r * 0.8f;
			if (y > FLOOR_ROW) {                    /* on the ground it lies flat and goes */
				y = FLOOR_ROW;
				ry = r * 0.45f;
			}
			float a = LM_MIN(b->crumble * 2.5f, 1.0f);
			for (int py = LM_MAX((int)((y - ry) * sy), 0); py <= (int)((y + ry) * sy) && py < h; py++)
				for (int px = LM_MAX((int)((x - r) * sx), 0); px <= (int)((x + r) * sx) && px < w; px++) {
					float u = (((float)px + 0.5f) / sx - x) / r, v = (((float)py + 0.5f) / sy - y) / ry, q = u * u + v * v;
					if (q < 1.0f)
						blend(&dst[(size_t)py * w + px], v > 0.25f ? 0xd5e2f4 : 0xf8fbff, a * LM_MIN((1.0f - q) * 3.5f, 1.0f));
				}
		}
	}
	if (b->wx_on < 0.01f && b->snow < 0.03f && b->shake <= 0.0f)
		return;
	float at[3], fwd[3];
	mcat_mouth(c, at, fwd);
	float f = PPM * CAM_D / (at[2] + CAM_D), mx = (float)TOM_W * 0.5f + f * at[0], my = (float)FLOOR_ROW - PPM * CAM_H - f * (at[1] - CAM_H);
	float side = LM_CLAMP(fwd[0] * 1.6f, -1.0f, 1.0f);
	float hx = mx - 15.0f * side, hy = my - 30.0f;          /* the top of his head */
	float sx = (float)w / TOM_W, sy = (float)h / TOM_H;
	if (b->wx_on >= 0.01f && b->tail > 0.5f) {
		/* by the tail: he holds it over his head as ever - and his head is down, so the umbrella is under it. There is no room for that below him: he is
		 * drawn smaller, towards the hand. */
		float up = b->wx_on * b->wx_on * (3.0f - 2.0f * b->wx_on), s = 1.0f - 0.24f * up;
		float hand_x = (float)LM_PET_TAIL_X * sx, hand_y = (float)LM_PET_TAIL_Y * sy;
		static uint32_t *was;
		static size_t room;
		if ((size_t)w * h > room) {
			free(was);
			room = (size_t)w * h;
			was = malloc(room * 4);
			if (!was) {
				room = 0;
				return;
			}
		}
		memcpy(was, dst, (size_t)w * h * 4);
		for (int py = 0; py < h; py++)
			for (int px = 0; px < w; px++) {
				float fx = hand_x + ((float)px + 0.5f - hand_x) / s - 0.5f, fy = hand_y + ((float)py + 0.5f - hand_y) / s - 0.5f;
				int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
				float u = fx - (float)x0, v = fy - (float)y0, sum[4] = { 0 };
				for (int k = 0; k < 4; k++) {
					int x = x0 + (k & 1), y = y0 + (k >> 1);
					if (x < 0 || x >= w || y < 0 || y >= h)
						continue;
					float wt = (k & 1 ? u : 1.0f - u) * (k >> 1 ? v : 1.0f - v);
					uint32_t q = was[(size_t)y * w + x];
					for (int c4 = 0; c4 < 4; c4++)
						sum[c4] += wt * (float)(q >> (8 * c4) & 255u);
				}
				uint32_t o = 0;
				for (int c4 = 0; c4 < 4; c4++)
					o |= (uint32_t)LM_MIN(sum[c4] + 0.5f, 255.0f) << (8 * c4);
				dst[(size_t)py * w + px] = o;
			}
		float tx = (float)LM_PET_TAIL_X, ty = (float)LM_PET_TAIL_Y;
		float hdx = tx + (mx - tx) * s, sway = 22.0f * b->swing + 2.0f * b->fight * sinf(t * 9.0f);
		float R = 20.0f + 36.0f * up, H = 12.0f + 22.0f * up;
		float cx = LM_CLAMP(hdx + sway, R + 1.0f, TOM_W - R - 1.0f), rim = TOM_H - H - 14.0f + 1.2f * sinf(t * 2.2f);
		float way = sinf(b->yaw) < 0.0f ? 1.0f : -1.0f;
		float gx = tx + way * 43.0f * s, gy = ty + 87.0f * s;                  /* where the paw has it */
		/* it rocks every way, and the water in it after it, a little late */
		struct umbrella um = { .cx = cx, .cy = rim, .r = R, .h = H, .alpha = b->wx_on, .bowl = true, .fill = b->fill, .t = t,
				       .tilt_x = 0.55f * b->swing + 0.07f * sinf(t * 2.3f), .tilt_z = 0.60f * b->swing_z + 0.09f * cosf(t * 2.3f),
				       .slosh_x = -0.20f * b->swing + 0.02f * b->swing_v + (0.04f + 0.05f * b->fight) * sinf(t * 4.1f),
				       .slosh_z = -0.20f * b->swing_z + 0.02f * b->swing_zv + (0.04f + 0.05f * b->fight) * cosf(t * 3.4f) };
		float ax, ay, ux, uy;
		umbrella_apex(&um, &ax, &ay, &ux, &uy);
		stick(dst, w, h, gx, gy, ax + 5.0f * ux, ay + 5.0f * uy, b->wx_on);
		umbrella_draw(dst, w, h, TOM_W, &um);
		for (int i = 0; i < 16; i++) {                  /* and the rain falls on him */
			float x = fmodf((float)i * 53.0f + 7.0f, (float)TOM_W), y = fmodf(t * (210.0f + 9.0f * (float)(i % 5)) + (float)i * 71.0f, (float)FLOOR_ROW);
			for (int k = 0; k < 11; k++) {
				int px = (int)((x - 0.18f * (float)k) * sx), py = (int)((y + (float)k) * sy);
				if (px >= 0 && px < w && py >= 0 && py < h && (dst[(size_t)py * w + px] >> 24) < 40)
					blend(&dst[(size_t)py * w + px], 0x9cc8ee, 0.55f * b->wx_on * (float)k / 11.0f);
			}
		}
	} else if (b->wx_on >= 0.01f) {
		float up = b->wx_on * b->wx_on * (3.0f - 2.0f * b->wx_on);
		float R = 20.0f + 42.0f * up, H = 12.0f + 19.0f * up;
		float cx = LM_CLAMP(hx - 22.0f * side, R + 1.0f, TOM_W - R - 1.0f), rim = LM_MAX(hy - 12.0f, H + 4.0f) + 1.2f * sinf(t * 2.2f);
		/* it sways as he steps, round and round a little */
		float pace = b->walk > 0.1f ? b->dist * 2.0f * PI_F / 0.26f : t * 1.3f;
		struct umbrella um = { .cx = cx, .cy = rim, .r = R, .h = H, .alpha = b->wx_on, .t = t,
				       .tilt_x = -0.10f * side + 0.09f * sinf(pace), .tilt_z = 0.10f * cosf(pace * 0.5f + t * 0.4f) };
		float ax, ay, ux, uy;
		umbrella_apex(&um, &ax, &ay, &ux, &uy);
		stick(dst, w, h, ax - ux * (H + 58.0f), ay - uy * (H + 58.0f), ax + ux * 5.0f, ay + uy * 5.0f, b->wx_on);      /* (behind him) */
		umbrella_draw(dst, w, h, TOM_W, &um);
		for (int i = 0; i < 16; i++) {                  /* rain: it falls beside the umbrella, not under it */
			float x = fmodf((float)i * 53.0f + 7.0f, (float)TOM_W), y = fmodf(t * (210.0f + 9.0f * (float)(i % 5)) + (float)i * 71.0f, (float)FLOOR_ROW);
			if (fabsf(x - cx) < R + 2.0f && y > rim - H)
				continue;
			for (int k = 0; k < 11; k++) {
				int px = (int)((x - 0.18f * (float)k) * sx), py = (int)((y + (float)k) * sy);
				if (px >= 0 && px < w && py >= 0 && py < h && (dst[(size_t)py * w + px] >> 24) < 40)
					blend(&dst[(size_t)py * w + px], 0x9cc8ee, 0.55f * b->wx_on * (float)k / 11.0f);
			}
		}
	}
	if (b->snow >= 0.03f && b->mode != G_HELD) {
		float rx = 9.0f + 10.0f * b->snow, ry = 3.0f + 7.0f * b->snow, cy = hy + 3.0f;
		cap_x = hx;
		cap_y = cy;
		for (int py = (int)((cy - ry) * sy); py <= (int)((cy + ry) * sy) && py < h; py++)
			for (int px = (int)((hx - rx) * sx); px <= (int)((hx + rx) * sx) && px < w; px++) {
				if (px < 0 || py < 0)
					continue;
				float x = (((float)px + 0.5f) / sx - hx) / rx, y = (((float)py + 0.5f) / sy - cy) / ry;
				float edge = 1.0f - x * x - y * y - 0.12f * sinf(x * 9.0f) * (y > 0.0f);
				if (edge <= 0.0f || y > 0.55f)
					continue;
				float lit = 0.80f + 0.20f * LM_CLAMP(0.5f - 0.5f * x - 0.8f * y, 0.0f, 1.0f);
				uint32_t o = (uint32_t)(246.0f * lit) << 16 | (uint32_t)(249.0f * lit) << 8 | (uint32_t)(255.0f * LM_MIN(lit + 0.04f, 1.0f));
				blend(&dst[(size_t)py * w + px], o, LM_MIN(edge * 5.0f, 1.0f));
			}
	}
	int flakes = b->shake > 0.0f ? 26 : 0;          /* (the snow that falls is not his: tomsnow.c, over the whole screen) */
	for (int i = 0; i < flakes; i++) {
		float size = 1.8f + 1.2f * scatter(i, 16), a = b->shake;       /* it flies off him */
		float s = 1.0f - b->shake, ang = (float)i * 2.39996f, v = 55.0f + 8.0f * (float)(i % 6);
		float x = hx + cosf(ang) * v * s, y = hy + 20.0f + sinf(ang) * v * s + 120.0f * s * s;
		float fx = x * sx, fy = y * sy, r = size * sx;
		for (int py = (int)(fy - r); py <= (int)(fy + r); py++)
			for (int px = (int)(fx - r); px <= (int)(fx + r); px++) {
				float q = (((float)px + 0.5f - fx) * ((float)px + 0.5f - fx) + ((float)py + 0.5f - fy) * ((float)py + 0.5f - fy)) / (r * r);
				if (px >= 0 && px < w && py >= 0 && py < h && q < 1.0f)         /* soft, with a bluish edge: seen on a light wallpaper too */
					blend(&dst[(size_t)py * w + px], q > 0.6f ? 0xc9dcf2 : 0xf9fbff, LM_MIN(a, 0.92f) * LM_MIN((1.0f - q) * 3.0f, 1.0f));
			}
	}
}

/* The weather as mellagui-weather or its card last wrote it (weather/now.txt); older than three hours it is nobody's weather. */
static int weather_read(int *strength, bool *sleet)
{
	const char *force = getenv("MELLAGUI_TOM_WEATHER");     /* "rain", "snow", "none"; "rain,3" says how hard too */
	char icon[32] = "";
	*strength = 2;
	*sleet = false;
	if (force) {
		snprintf(icon, sizeof(icon), "%s", force);
		const char *comma = strchr(force, ',');
		if (comma)
			*strength = LM_CLAMP(atoi(comma + 1), 1, 3);
	} else {
		char path[PATH_MAX], line[160];
		const char *cache = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
		if (cache && *cache)
			snprintf(path, sizeof(path), "%s/mellagui/weather/now.txt", cache);
		else
			snprintf(path, sizeof(path), "%s/.cache/mellagui/weather/now.txt", home ? home : "");
		FILE *fp = fopen(path, "re");
		if (!fp)
			return WX_DRY;
		long long when = 0;
		while (fgets(line, sizeof(line), fp)) {
			sscanf(line, "time=%lld", &when);
			sscanf(line, "icon=%31s", icon);
			if (sscanf(line, "strength=%d", strength) == 1)
				*strength = LM_CLAMP(*strength, 1, 3);
		}
		fclose(fp);
		if ((long long)time(NULL) - when > 3 * 3600)
			return WX_DRY;
	}
	if (strstr(icon, "snow") || strstr(icon, "blizzard"))
		return WX_SNOW;
	*sleet = strstr(icon, "sleet") != NULL;
	if (strstr(icon, "rain") || strstr(icon, "shower") || strstr(icon, "thunder") || strstr(icon, "sleet") || strstr(icon, "drizzle") || strstr(icon, "hail"))
		return WX_RAIN;
	return WX_DRY;
}

/* Is the robot vacuum out? mellagui-smart is asked in the background and answers into a file that all the cats read; whoever finds it old asks again. */
static bool vacuum_read(void)
{
	char path[PATH_MAX], prog[PATH_MAX + 32], conf[PATH_MAX];
	const char *run_dir = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY"), *own = getenv("MELLAGUI_SMART_BIN");
	if (!run_dir || !disp || strchr(disp, '/'))
		return false;
	if (own && *own) {
		snprintf(prog, sizeof(prog), "%s", own);
	} else {
		const char *cfg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
		if (cfg && *cfg)
			snprintf(conf, sizeof(conf), "%s/mellagui/smart.conf", cfg);
		else
			snprintf(conf, sizeof(conf), "%s/.config/mellagui/smart.conf", home ? home : "");
		if (access(conf, R_OK))
			return false;           /* (no smart home: nothing to ask) */
		ssize_t n = readlink("/proc/self/exe", prog, PATH_MAX - 1);
		char *slash = n > 0 ? (prog[n] = 0, strrchr(prog, '/')) : NULL;
		strcpy(slash ? slash + 1 : prog, "mellagui-smart");
	}
	snprintf(path, sizeof(path), "%s/mellagui-tom-vacuum.%s", run_dir, disp);
	const char *every = getenv("MELLAGUI_TOM_VACUUM_S");
	int period = every && atoi(every) > 0 ? atoi(every) : 40;
	struct stat st;
	time_t now = time(NULL);
	bool have = stat(path, &st) == 0;
	if (!have || now - st.st_mtime >= period) {
		int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
		if (fd >= 0) {
			futimens(fd, NULL);     /* (the others see that it is being asked) */
			close(fd);
		}
		pid_t pid = fork();
		if (pid == 0) {
			if (fork() == 0) {
				signal(SIGCHLD, SIG_DFL);
				execl("/bin/sh", "sh", "-c", "out=$(\"$1\" --vacuum 2>/dev/null) && printf '%s\n' \"$out\" > \"$2.new\" && mv -f \"$2.new\" \"$2\"", "sh", prog, path, (char *)NULL);
				_exit(127);
			}
			_exit(0);
		}
		if (pid > 0)
			waitpid(pid, NULL, 0);
	}
	char word[16] = "";
	FILE *fp = fopen(path, "re");
	if (fp) {
		if (fscanf(fp, "%15s", word) != 1)
			word[0] = 0;
		fclose(fp);
	}
	static bool was;
	if (word[0])                    /* (empty while the first answer is on its way) */
		was = !strcmp(word, "running");
	return was;
}

/* ---- the Christmas tree (tomtree.h) ---------------------------------------------------------------------------------------------- */

/* Keeps the tree's program going while it is the time for it, and learns where it and the opened present are. */
static void tree_tend(struct brain *b)
{
	b->tree_x = b->box_x = 0.0f;
	char path[PATH_MAX];
	if (!tree_season() || !tree_path(path, sizeof(path), "alive"))
		return;
	int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
	if (fd < 0)
		return;
	futimens(fd, NULL);
	close(fd);
	float z = b->dock_top;
	int left = tree_left(b->span, b->dock_x1, b->tree_room, &z);
	b->tree_x = (float)(left + TREE_MID);
	if (tree_path(path, sizeof(path), "gift")) {
		char word[16] = "";
		FILE *f = fopen(path, "re");
		if (f) {
			if (fscanf(f, "%15s", word) != 1)
				word[0] = 0;
			fclose(f);
		}
		struct stat st;
		bool taken = !b->boxed && !b->box_go && tree_path(path, sizeof(path), "box") && !stat(path, &st) && time(NULL) - st.st_mtime <= 3;    /* (another cat is in it) */
		if (!strcmp(word, "open") && !taken)
			b->box_x = (float)(left + TREE_BOX) + 30.0f;
	}
	if (!tree_path(path, sizeof(path), "lock"))
		return;
	fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (fd < 0)
		return;
	bool none = !flock(fd, LOCK_EX | LOCK_NB);
	close(fd);
	if (!none)
		return;
	pid_t pid = fork();
	if (pid == 0) {
		if (fork() == 0) {
			execl("/proc/self/exe", "mellagui-tom", "--tree", (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (pid > 0)
		waitpid(pid, NULL, 0);
}

static void touch_path(const char *path)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
	if (fd >= 0) {
		futimens(fd, NULL);
		close(fd);
	}
}

/* Keeps the food bowl's program going (tombowl.h) where there is a smart home at all, and learns whether there is food in it. */
static void bowl_tend(struct brain *b)
{
	b->food_x = 0.0f;
	char path[PATH_MAX];
	const char *own = getenv("MELLAGUI_SMART_BIN"), *cfg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (!own || !*own) {
		if (cfg && *cfg)
			snprintf(path, sizeof(path), "%s/mellagui/smart.conf", cfg);
		else
			snprintf(path, sizeof(path), "%s/.config/mellagui/smart.conf", home ? home : "");
		if (access(path, R_OK))
			return;
	}
	if (!bowl_path(path, sizeof(path), "alive"))
		return;
	touch_path(path);
	if (bowl_path(path, sizeof(path), "food")) {
		int at = 0;
		FILE *f = fopen(path, "re");
		if (f) {
			if (fscanf(f, "%d", &at) != 1)
				at = 0;
			fclose(f);
		}
		b->food_x = (float)at;
	}
	if (!bowl_path(path, sizeof(path), "lock"))
		return;
	int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (fd < 0)
		return;
	bool none = !flock(fd, LOCK_EX | LOCK_NB);
	close(fd);
	if (!none)
		return;
	pid_t pid = fork();
	if (pid == 0) {
		if (fork() == 0) {
			execl("/proc/self/exe", "mellagui-tom", "--bowl", (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (pid > 0)
		waitpid(pid, NULL, 0);
}

static void tree_touch(const char *kind)
{
	char path[PATH_MAX];
	if (!tree_path(path, sizeof(path), kind))
		return;
	FILE *f = fopen(path, "we");
	if (f) {
		fputs("tom\n", f);
		fclose(f);
	}
}

/* He is in the box: its front, over the lower part of him. */
static void box_front(uint32_t *dst, int w, int h)
{
	float sx = (float)w / TOM_W, sy = (float)h / TOM_H;
	const float cx = TOM_W * 0.5f, top = FLOOR_ROW - 34.0f, bot = FLOOR_ROW + 5.0f;
	for (int py = (int)(top * sy); py < (int)(bot * sy) && py < h; py++)
		for (int px = (int)((cx - 76.0f) * sx); px < (int)((cx + 76.0f) * sx) && px < w; px++) {
			if (px < 0 || py < 0)
				continue;
			float x = ((float)px + 0.5f) / sx - cx, y = ((float)py + 0.5f) / sy - top;
			bool ribbon = fabsf(x) < 7.0f;
			float k = y < 4.0f ? 1.22f : 1.04f - 0.0022f * (x + 76.0f);
			uint32_t c = ribbon ? 0xf2c230 : 0xc8322b, out = 0xff000000u;
			for (int s = 0; s <= 16; s += 8)
				out |= (uint32_t)LM_MIN((float)(c >> s & 255u) * k, 255.0f) << s;
			dst[(size_t)py * w + px] = out;
		}
}

static void on_mood(struct wlwin *w, int kind, int id)
{
	struct app *a = w->data;
	brain_mood(&a->brain, kind, id);
	a->ledges_new = true;
}

static void on_ball(struct wlwin *w, int x, int z)
{
	struct app *a = w->data;
	a->ball_x = x;
	a->ball_z = z;
}

static void on_mail(struct wlwin *w, int rgb)
{
	struct app *a = w->data;
	a->seal = rgb < 0 ? 0 : rgb;
	brain_mail(&a->brain, rgb >= 0);
	a->ledges_new = true;           /* (news: draw at once) */
}

static void on_pointer(struct wlwin *w, int x, int y, bool over)
{
	struct app *a = w->data;
	if (a->born)
		brain_pointer(&a->brain, (float)x, (float)y, over);
}

/* New Year's night (client/mellagui-newyear.c): while its sofa is on the screen, its middle's x in $XDG_RUNTIME_DIR/mellagui-newyear.sofa; else -1. */
static int sofa_read(void)
{
	const char *run = getenv("XDG_RUNTIME_DIR");
	char path[PATH_MAX];
	int pid = 0, x = -1;
	snprintf(path, sizeof(path), "%s/mellagui-newyear.sofa", run ? run : "/tmp");
	FILE *f = fopen(path, "r");
	if (!f)
		return -1;
	if (fscanf(f, "%d %d", &pid, &x) != 2 || pid <= 0 || kill(pid, 0) != 0)          /* (a left-over file of a program that is gone) */
		x = -1;
	fclose(f);
	return x;
}

/* He goes under that sofa and lies there as long as it stands. Only ever nudges him when he is idle, so what he is in the middle of ends first. */
static void brain_sofa(struct brain *b, int mid)
{
	b->dance_in = 1.0f;
	b->ball_x = -1.0f;              /* (the sofa's window is a disco ball to the compositor: he is not to jump at it) */
	if (b->mode != G_STAND || (b->state != T_SIT && b->state != T_WASH && b->state != T_LIE))
		return;
	if (b->on > 0) {
		if (b->state == T_SIT)
			go_down(b);
		return;
	}
	float to = LM_MIN(LM_MAX((float)mid - TOM_W * 0.5f, 0.0f), room_of(b));
	bool there = fabsf(to - b->x) < 4.0f;
	if (b->state == T_LIE) {
		b->wait = there ? b->time + 100.0f : 0.0f;
	} else if (there) {
		b->wait = 1e9f;
		b->dozes = false;
		enter(b, T_LIE_DOWN);
	} else {
		b->target = to;
		b->run = fabsf(to - b->x) > 500.0f ? 1.0f : 0.0f;
		b->goes = true;
		enter(b, T_RISE);
	}
}

static void paint(struct wlwin *w)
{
	struct app *a = w->data;
	if (!a->born)
		return;
	pose(&a->cat, &a->brain, (float)(a->last - a->t0) + (float)(a->seed % 97));
	render(&a->cat, w->pixels, w->pw, w->ph, w->pw);
	if (a->brain.purr > 0.05f)
		hearts(w->pixels, w->pw, w->ph, (float)(a->last - a->t0), a->brain.purr, a->brain.lie > 0.5f ? 95.0f : a->brain.stand > 0.5f ? 70.0f : 55.0f);
	if (a->brain.sign > 0.02f)
		battery_sign(w->pixels, w->pw, w->ph, (float)(a->last - a->t0), a->brain.sign);
	int env[4] = { 0 };
	if (a->brain.mail)
		envelope(&a->cat, &a->brain, w->pixels, w->pw, w->ph, a->seal, env);
	else if (at_watch(&a->brain))
		camera_sign(w->pixels, w->pw, w->ph, (float)(a->last - a->t0), env);
	if (a->brain.boxed)
		box_front(w->pixels, w->pw, w->ph);
	weather_on(&a->cat, &a->brain, w->pixels, w->pw, w->ph, (float)(a->last - a->t0));
	if (a->brain.spot_a > 0.02f)
		light_spots(w->pixels, w->pw, w->ph, &a->brain, (float)(a->last - a->t0));
	if (memcmp(env, a->env, sizeof(env))) {
		memcpy(a->env, env, sizeof(env));
		wlwin_envelope_self(w, env[0], env[1], env[2], env[3]);
	}
	int r[20][4], n = input_of(w->pixels, w->pw, w->ph, TOM_W, TOM_H, r);
	if (n != a->ninput || memcmp(r, a->input, (size_t)n * sizeof(r[0]))) {
		memcpy(a->input, r, (size_t)n * sizeof(r[0]));
		a->ninput = n;
		wlwin_input_rects(w, (const int (*)[4])r, n);
	}
	char tl[sizeof(a->tail)];
	tail_rects(w->pw, w->ph, TOM_W, TOM_H, tl, sizeof(tl));
	if (strcmp(tl, a->tail)) {
		memcpy(a->tail, tl, sizeof(tl));
		wlwin_tail_self(w, tl);
	}
}

/* "x,y,on,w;..." (menu.h `crowd`): the mice. A mouse that is the same one as before (the nearest one on the same footing) gets its speed from how far it went. */
static void prey_set(struct brain *b, const char *list, float now)
{
	struct prey old[PREY_MAX];
	int nold = b->nprey, x, y, on, w, used;
	memcpy(old, b->prey, sizeof(old));
	b->nprey = 0;
	while (b->nprey < PREY_MAX && sscanf(list, "%d,%d,%d,%d;%n", &x, &y, &on, &w, &used) == 4) {
		struct prey p = { (float)x, (float)y, (float)w, on, 0.0f, (float)x, now };
		int best = -1;
		float bd = 140.0f;
		for (int i = 0; i < nold; i++)
			if (old[i].on == on && fabsf(old[i].x - p.x) < bd) {
				bd = fabsf(old[i].x - p.x);
				best = i;
			}
		if (best >= 0) {
			float dt = now - old[best].seen_t;
			float v = dt > 0.02f ? fabsf(p.x - old[best].x) / dt : old[best].speed;
			p.speed = old[best].speed + (v - old[best].speed) * 0.6f;
		}
		b->prey[b->nprey++] = p;
		list += used;
	}
	b->prey_t = now;
}

static void on_crowd(struct wlwin *w, const char *list)
{
	struct app *a = w->data;
	prey_set(&a->brain, list, (float)(cli_now_s() - a->t0));
}

static void on_caught(struct wlwin *w, int count)
{
	struct app *a = w->data;
	(void)count;
	if (a->born)
		brain_caught(&a->brain);
	a->ledges_new = true;
}

static void on_grip(struct wlwin *w, int how)
{
	struct app *a = w->data;
	if (how == 3) {                         /* "Food bowl" of his menu */
		char path[PATH_MAX];
		FILE *f = bowl_path(path, sizeof(path), "show") ? fopen(path, "we") : NULL;
		if (f) {
			fputs("tom\n", f);
			fclose(f);
		}
		return;
	}
	a->grip_tail = how == 1;
}

static void on_held(struct wlwin *w, bool on, int x, int y)
{
	struct app *a = w->data;
	if (!a->born)
		return;
	if (on) {
		if (a->brain.mode != G_HELD && a->sound && !a->grip_tail)
			lm_meow_play(a->brain.rng);             /* "hey!" (by the tail it is a yowl: the brain's) */
		brain_carry(&a->brain, (float)x, (float)y, a->grip_tail);
	} else if (a->brain.mode == G_HELD) {
		a->brain.x = (float)x;
		a->brain.z = (float)y;
		brain_drop(&a->brain);
		a->placed = a->placed_z = a->placed_on = -2;    /* (say again where he is) */
	}
	a->ledges_new = true;           /* (news: draw at once) */
}

/* what the tests look at ($MELLAGUI_TOM_DUMP): a line about where he is and what he does */
static void dump(const struct app *a)
{
	const char *path = getenv("MELLAGUI_TOM_DUMP");
	if (!path || !*path)
		return;
	FILE *f = fopen(path, "w");
	if (!f)
		return;
	fprintf(f, "state=%s x=%d z=%d on=%d span=%d ledges=%d resting=%d held=%d purr=%d music=%d hungry=%d bpm=%d beat=%d mice=%d catches=%d lunges=%d by_tail=%d hisses=%d yowls=%d sulk=%d mail=%d env=%d,%d,%d,%d mood=%d lap=%d hang=%d vacuum=%d weather=%d bats=%d boxed=%d tail=%s\n", state_name[a->brain.state], a->placed, a->placed_z, a->placed_on, (int)a->span, a->nledge,
		a->screen_off || a->hidden ? 1 : 0, a->brain.mode == G_HELD ? 1 : 0, a->brain.purr > 0.5f ? 1 : 0, a->brain.music ? 1 : 0, a->brain.hungry ? 1 : 0, (int)lrintf(a->brain.tempo * 60.0f), a->brain.beat ? 1 : 0, a->brain.nprey, a->brain.catches, a->brain.growls,
		a->brain.mode == G_HELD && a->brain.by_tail ? 1 : 0, a->brain.hisses, a->brain.yowls, a->brain.sulk > 0.0f ? 1 : 0, a->brain.mail ? 1 : 0, a->env[0], a->env[1], a->env[2], a->env[3], a->brain.mood, a->brain.lap, a->brain.mode == G_BALL ? 1 : 0, a->brain.vacuum ? 1 : 0, a->brain.wx, a->brain.bats, a->brain.boxed ? 1 : 0, a->tail[0] ? a->tail : "-");
	fclose(f);
}

static int app_pace(const struct app *a)
{
	return pace_ms(&a->brain, (float)(cli_now_s() - a->t0) + (float)(a->seed % 97));
}

static volatile sig_atomic_t g_end;      /* told to go: out of the loop, so that the listener (a program of its own) is ended too */

static void on_end(int sig)
{
	(void)sig;
	g_end = 1;
}

static int run(uint32_t seed)
{
	static struct app a;
	static const struct wlwin_ops ops = { .global = on_global, .paint = paint, .ledges = on_ledges, .held = on_held, .grip = on_grip, .pet_pointer = on_pointer, .crowd = on_crowd, .caught = on_caught, .mail = on_mail, .mood = on_mood, .ball = on_ball };
	a.ball_x = -1;
	a.seed = seed;
	a.placed = a.placed_z = a.placed_on = -2;
	wlwin_argb();
	if (wlwin_connect(&a.win, "mellagui-tom", &ops, &a) < 0)
		return 1;
	if (!a.settings) {
		fprintf(stderr, "mellagui-tom: the compositor offers no mellagui_settings_v1 (or not to this program)\n");
		return 1;
	}
	wlc_roundtrip(a.win.c);                 /* the settings' first values: tom-span */
	if (wlwin_open(&a.win, N_("Tom da Cat"), "mellagui.tom", TOM_W, TOM_H, TOM_W, TOM_H) < 0)
		return 1;
	wlwin_input_through(&a.win);            /* a click on him goes to what is under him */
	a.t0 = a.last = cli_now_s();
	const char *every = getenv("MELLAGUI_TOM_SENSE_MS");     /* (the tests: look more often) */
	a.sense_every = every && atoi(every) > 0 ? atoi(every) * 0.001 : 2.0;
	int state = -1;
	struct sigaction sa = { .sa_handler = on_end };
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	while (!g_end && wlwin_step(&a.win, a.screen_off || a.hidden ? 1000 : a.born ? app_pace(&a) : 50)) {
		double now = cli_now_s();
		float dt = (float)(now - a.last);
		if (!a.born) {
			if (a.span < 1.0f)
				continue;
			brain_init(&a.brain, a.seed, a.span);
			a.brain.dock_x0 = a.dock_x0;
			a.brain.dock_x1 = a.dock_x1;
			a.brain.dock_top = a.dock_top;
			a.brain.ball_x = -1.0f;
			a.brain.z = floor_under(&a.brain);      /* (he comes where the floor is, without a jump) */
			a.brain.eager = getenv("MELLAGUI_TOM_CLIMB") != NULL;
			a.brain.wait = 0.5f + 3.5f * rnd(&a.brain);     /* (cats started together do not get up together) */
			a.brain.beg_off = (rnd(&a.brain) - 0.5f) * 500.0f;
			a.ledges_new = true;
			a.born = true;
			a.win.redraw = true;
		}
		bool news = a.ledges_new;
		if (news) {                     /* the windows moved: at once */
			brain_ledges(&a.brain, a.ledge, a.nledge);
			a.ledges_new = false;
		}
		bool rests = a.screen_off || a.hidden;
		if (dt < (float)app_pace(&a) * 0.0009f && !rests && !news)
			continue;               /* (events woke us early) */
		a.last = now;
		if (rests) {
			a.startle = false;      /* (what came while he was not seen is old news) */
			if (a.cap)
				listen_stop(&a, 0.0, now);
			dump(&a);
			continue;
		}
		if (a.span != a.brain.span)
			brain_span(&a.brain, a.span);
		a.brain.dock_x0 = a.dock_x0;
		a.brain.dock_x1 = a.dock_x1;
		a.brain.dock_top = a.dock_top;
		a.brain.ball_x = (float)a.ball_x;
		a.brain.ball_z = (float)a.ball_z;
		a.brain.tree_room = a.tree_room - 1;
		if (now >= a.world_at) {                        /* outside, and in the house */
			a.world_at = now + 3.0;
			a.brain.wx = weather_read(&a.brain.wx_strength, &a.brain.wx_sleet);
			bool vac = !a.hidden && !a.screen_off && vacuum_read();
			if (vac && !a.brain.vacuum)
				a.brain.wait = LM_MIN(a.brain.wait, a.brain.time + 0.3f);
			a.brain.vacuum = vac;
			if (!a.hidden && !a.screen_off)
				tree_tend(&a.brain);
			if (!a.hidden && !a.screen_off)
				snow_tend(a.brain.wx == WX_SNOW || a.brain.wx_sleet ? a.brain.wx_strength : 0, a.brain.wx == WX_RAIN ? a.brain.wx_strength : 0);
		}
		if (now >= a.bowl_at) {
			a.bowl_at = now + 1.0;
			if (!a.hidden && !a.screen_off)
				bowl_tend(&a.brain);
			char eat[PATH_MAX];
			if (a.brain.state == T_EAT && bowl_path(eat, sizeof(eat), "eat"))
				touch_path(eat);
		}
		if (a.brain.bats != a.bats) {
			a.bats = a.brain.bats;
			tree_touch("bat");
		}
		if (a.brain.boxed && now >= a.box_at) {
			a.box_at = now + 1.0;
			tree_touch("box");
		}
		if (now - a.sensed >= a.sense_every) {          /* the computer: is there music, is a battery giving out */
			a.sensed = now;
			const char *snd = getenv("MELLAGUI_ASOUND_DIR"), *pow_ = getenv("MELLAGUI_POWER_ROOT");
			a.card_plays = a.brain.purr <= 0.0f && (sound_playing(snd && *snd ? snd : "/proc/asound") || sink_playing());
			a.heard = a.card_plays ? LM_MIN(a.heard + 1, MUSIC_HEARD) : 0;
			a.brain.hungry = battery_empty(pow_ && *pow_ ? pow_ : "/sys/class/power_supply");
		}
		listen(&a, now, a.card_plays);
		if (a.startle) {
			a.startle = false;
			brain_notice(&a.brain);
		}
		for (int i = 0; i < a.brain.nprey; i++)                 /* (no news = the mouse is still) */
			if ((float)(now - a.t0) - a.brain.prey_t > 0.35f)
				a.brain.prey[i].speed *= 0.5f;
		int sofa = sofa_read();
		if (sofa >= 0)
			brain_sofa(&a.brain, sofa);
		brain_step(&a.brain, dt);
		if (a.brain.catch_ask) {                                /* he landed from a lunge: did he get one? */
			a.brain.catch_ask = false;
			wlwin_catch_self(&a.win);
		}
		if (a.brain.growls != a.growls) {
			a.growls = a.brain.growls;
			if (a.sound)
				lm_growl_play(a.brain.rng);
		}
		if (a.brain.squeaks != a.squeaks) {
			a.squeaks = a.brain.squeaks;
			if (a.sound)
				lm_squeak_play(a.brain.rng);
		}
		if (a.brain.meows != a.meows) {
			a.meows = a.brain.meows;
			if (a.sound)
				lm_meow_play(a.brain.rng);
		}
		if (a.brain.yowls != a.yowls) {                         /* (a yowl and a hiss at once: the yowl) */
			a.yowls = a.brain.yowls;
			a.hisses = a.brain.hisses;
			if (a.sound)
				lm_yowl_play(a.brain.rng);
		} else if (a.brain.hisses != a.hisses) {
			a.hisses = a.brain.hisses;
			if (a.sound)
				lm_hiss_play(a.brain.rng);
		}
		if (a.brain.purr > 0.5f && a.sound && cli_now_s() - a.purred > 1.45) {
			a.purred = cli_now_s();
			lm_purr_play(a.brain.rng);
		}
		int on = a.brain.on, x, z;
		if (a.brain.mode == G_BALL || (a.brain.mode == G_FLY && a.brain.ball_up))
			on = LM_PET_HANG;       /* (no footing; the compositor paints him over the ball) */
		if (on > 0 && on != LM_PET_HANG) {                   /* from the window's corner: he goes where it goes */
			x = (int)lrintf(a.brain.x - a.brain.on_wx);
			z = (int)lrintf(a.brain.z - a.brain.on_top);
		} else {
			x = (int)lrintf(a.brain.x);
			z = (int)lrintf(a.brain.z);
		}
		bool moved = x != a.placed || z != a.placed_z || on != a.placed_on;
		if (moved) {
			a.placed = x;
			a.placed_z = z;
			if (on != a.placed_on)
				wlwin_perch_self(&a.win, on);
			a.placed_on = on;
			wlwin_place_self(&a.win, x, z);
		}
		int now_state = a.brain.state * 16 + (int)lrintf(a.brain.tempo * 60.0f) * 1024 + (a.brain.beat ? 512 : 0) + (a.brain.music ? 8 : 0) + (a.brain.hungry ? 4 : 0) + (a.brain.purr > 0.5f ? 2 : 0) + (a.brain.mode == G_HELD ? 1 : 0) + a.brain.nprey * 65536 + a.brain.catches * 1048576 + (a.brain.sulk > 0.0f ? 1 << 26 : 0) + (a.brain.mail ? 1 << 25 : 0) + (a.env[2] ? 1 << 24 : 0) + (a.brain.mode == G_BALL ? 1 << 23 : 0) + (a.brain.vacuum ? 1 << 20 : 0) + (a.brain.boxed ? 1 << 17 : 0) + a.brain.wx * (1 << 18) + a.brain.mood * (1 << 21) + (a.brain.hisses + a.brain.yowls) * (1 << 27);     /* what the dump says besides the place */
		if (moved || state != now_state)
			dump(&a);
		state = now_state;
		a.win.redraw = true;
	}
	audiocap_stop(a.cap);
	wlwin_destroy(&a.win);
	return 0;
}

/* ---- looking at him without a window ------------------------------------------------------------------------------------------- */

static bool pose_named(struct brain *b, const char *name)
{
	brain_init(b, 1, 1920.0f);
	b->swap = b->swap_to = 0.0f;
	b->ball_x = -1.0f;
	if (!strcmp(name, "watch")) {
		b->mood = LM_PET_MOOD_WATCH;
		b->yaw = PI_F * 0.5f + 0.55f;
		b->gaze = 1.0f;
		b->gaze_yaw = -0.55f;
		b->bristle = 0.6f;
		return true;
	}
	if (!strcmp(name, "spot")) {
		b->yaw = PI_F * 0.5f + 0.12f;
		b->stand = 1.0f;
		b->crouch = 0.65f;
		b->spot_a = 1.0f;
		b->spot_x = TOM_W - 35.0f;
		return true;
	}
	if (!strcmp(name, "ball")) {
		b->mode = G_BALL;
		b->yaw = PI_F * 0.5f + CLIMB_TURN;
		b->stand = b->climb = 1.0f;
		b->climb_step = 0.3f;
		return true;
	}
	if (!strcmp(name, "sit"))
		return true;
	if (!strcmp(name, "left")) {
		b->swap = 1.0f;
		return true;
	}
	if (!strcmp(name, "behind")) {
		b->yaw = PI_F * 0.5f + 0.5f;
		b->swap = 0.5f;
		return true;
	}
	if (!strcmp(name, "loose") || !strcmp(name, "loose-left")) {
		b->loose = 1.0f;
		b->swap = name[5] ? 1.0f : 0.0f;
		return true;
	}
	if (!strcmp(name, "low")) {
		b->yaw = PI_F * 1.5f - 0.12f;
		b->stand = b->walk = b->low = 1.0f;
		b->dist = 0.2f;
		return true;
	}
	if (!strncmp(name, "eat", 3)) {                /* eat | eat-half | eat-left */
		b->yaw = strstr(name, "left") ? PI_F * 1.5f : PI_F * 0.5f;
		b->stand = 1.0f;
		b->eat = strstr(name, "half") ? 0.45f : 1.0f;
		return true;
	}
	if (!strcmp(name, "wash")) {
		b->yaw = PI_F - 0.7f;
		b->wash = 1.0f;
		return true;
	}
	if (!strcmp(name, "wash-side")) {
		b->yaw = PI_F * 0.5f + 0.35f;
		b->wash = -1.0f;
		return true;
	}
	if (!strncmp(name, "break", 5)) {              /* break-back | break-head | break-freeze | break-drop */
		b->yaw = PI_F + 0.3f;
		b->stand = b->dance = 1.0f;
		b->nod_beat = 1.0f;
		b->brk = strstr(name, "drop") ? 0.5f : 1.0f;
		b->brk_kind = strstr(name, "back") ? 0 : 1;
		b->frz = strstr(name, "freeze") ? 1.0f : 0.0f;
		b->spin = 0.6f;
		return true;
	}
	if (!strncmp(name, "spill", 5)) {              /* spill-fall | spill-splash | spill-drip */
		b->wx = WX_RAIN;
		b->yaw = PI_F * 0.5f;
		b->stand = 1.0f;
		b->spill = 1.0f;
		b->spill_t = 0.5f;
		b->land_t = -1.0f;
		if (strstr(name, "fall")) {
			b->mode = G_FLY;
			b->reach = 1.0f;
		} else {
			b->land_t = strstr(name, "drip") ? 1.9f : 0.22f;
		}
		return true;
	}
	if (!strncmp(name, "rain", 4)) {               /* rain-walk | rain-two | rain-tail | rain-tail-left */
		b->wx = WX_RAIN;
		b->wx_on = 1.0f;
		if (strstr(name, "tail")) {
			b->yaw = strstr(name, "left") ? PI_F * 1.5f : PI_F * 0.5f;
			b->x = 500.0f;
			brain_pick(b, true);
			b->mode = G_HELD;
			b->tail = 1.0f;
			b->fight = 0.1f;
			b->hiss = 0.0f;
			b->fill = strstr(name, "half") ? 0.55f : strstr(name, "full") ? 1.0f : 0.0f;
			if (strstr(name, "swing"))                      /* (rain-tail-full-swing) */
				b->swing = b->swing_z = 0.32f;
		} else {
			b->yaw = PI_F * 0.5f;
			b->stand = b->walk = 1.0f;
			b->dist = 0.07f;
			b->two = strstr(name, "two") ? 1.0f : 0.0f;
		}
		return true;
	}
	if (!strncmp(name, "tail", 4)) {               /* tail | tail-fight | tail-hiss | tail-swing | tail-left */
		b->yaw = PI_F * 0.5f;
		if (strstr(name, "left"))
			b->yaw = PI_F * 1.5f;
		b->x = 500.0f;
		brain_pick(b, true);
		b->mode = G_HELD;
		b->tail = 1.0f;
		b->fight = strstr(name, "fight") ? 1.0f : 0.1f;
		b->hiss = strstr(name, "hiss") || strstr(name, "fight") ? 1.0f : 0.0f;
		b->swing = strstr(name, "swing") ? 0.35f : 0.0f;
		return true;
	}
	if (!strcmp(name, "sulk")) {
		b->stand = b->low = 1.0f;
		b->yaw = PI_F * 0.5f + 0.4f;
		b->hiss = 1.0f;
		return true;
	}
	if (!strcmp(name, "held") || !strcmp(name, "held-swing")) {
		b->yaw = HELD_YAW;
		b->stand = b->hang = 1.0f;
		b->mode = G_HELD;
		b->swing = name[4] ? 0.35f : 0.0f;
		return true;
	}
	if (!strcmp(name, "purr")) {
		b->purr = 1.0f;
		return true;
	}
	if (!strcmp(name, "watch")) {
		b->gaze = 1.0f;
		b->gaze_yaw = -1.0f;
		b->gaze_pitch = -0.35f;
		return true;
	}
	if (!strcmp(name, "climb") || !strcmp(name, "climb-2") || !strcmp(name, "climb-right")) {
		b->yaw = name[5] && name[6] == 'r' ? PI_F * 1.5f - CLIMB_TURN : PI_F * 0.5f + CLIMB_TURN;
		b->stand = b->climb = 1.0f;
		b->climb_step = name[5] && name[6] == '2' ? 0.75f : 0.25f;
		b->mode = G_CLIMB;
		return true;
	}
	if (!strncmp(name, "dance", 5)) {
		b->yaw = PI_F;
		b->stand = b->dance = 1.0f;
		b->move = name[5] ? (float)(name[6] - '1') : 0.0f;
		b->nod_beat = b->move == 3.0f ? 0.3f : 0.5f;
		return true;
	}
	if (!strcmp(name, "fright")) {
		b->yaw = PI_F * 0.5f + 0.35f;
		b->stand = b->bristle = 1.0f;
		return true;
	}
	if (!strcmp(name, "nod")) {
		b->nod = 1.0f;
		b->nod_beat = 0.5f;
		return true;
	}
	if (!strcmp(name, "beg")) {
		b->yaw = PI_F;
		b->gaze = b->sign = 1.0f;
		b->gaze_pitch = -0.22f;
		return true;
	}
	if (!strcmp(name, "reach")) {
		b->yaw = PI_F * 0.5f + CLIMB_TURN;
		b->stand = b->reach = 1.0f;
		b->climb = 0.4f;
		b->mode = G_FLY;
		return true;
	}
	if (!strcmp(name, "stretch")) {
		b->yaw = PI_F * 0.5f + 0.3f;
		b->stand = b->bow = 1.0f;
		return true;
	}
	if (!strcmp(name, "sleep")) {
		b->lie = b->sleep = 1.0f;
		return true;
	}
	if (!strcmp(name, "walk") || !strcmp(name, "run")) {
		b->yaw = PI_F * 0.5f + 0.12f;
		b->stand = b->walk = 1.0f;
		b->run = name[0] == 'r' ? 1.0f : 0.0f;
		b->dist = 0.11f;
		return true;
	}
	if (!strcmp(name, "lie")) {
		b->lie = 1.0f;
		return true;
	}
	if (!strcmp(name, "hop")) {
		b->yaw = PI_F * 1.5f - 0.5f;
		b->stand = 1.0f;
		b->air = 0.16f;
		b->tuck = 1.0f;
		return true;
	}
	return false;
}

static int shot(const char *path, const char *name)
{
	struct brain b;
	struct mcat c;
	static uint32_t px[TOM_W * TOM_H];
	if (!pose_named(&b, name)) {
		fprintf(stderr, "mellagui-tom: no pose '%s'\n", name);
		return 1;
	}
	const char *at = getenv("MELLAGUI_TOM_SHOT_T");             /* (another moment of the same pose: the legs of a struggle, the swish of the tail) */
	pose(&c, &b, at && *at ? (float)atof(at) : 3.0f);
	render(&c, px, TOM_W, TOM_H, TOM_W);
	weather_on(&c, &b, px, TOM_W, TOM_H, 3.0f);
	if (b.purr > 0.0f)
		hearts(px, TOM_W, TOM_H, 3.0f, b.purr, 55.0f);
	if (b.sign > 0.0f)
		battery_sign(px, TOM_W, TOM_H, 3.0f, b.sign);
	if (getenv("MELLAGUI_TOM_SHOT_MAIL")) {                     /* (with a letter in his mouth) */
		int r[4];
		envelope(&c, &b, px, TOM_W, TOM_H, 0xd0453a, r);
	}
	FILE *f = fopen(path, "wb");
	if (!f) {
		perror(path);
		return 1;
	}
	fprintf(f, "P6\n%d %d\n255\n", TOM_W, TOM_H);
	for (int y = 0; y < TOM_H; y++)
		for (int x = 0; x < TOM_W; x++) {
			uint32_t p = px[y * TOM_W + x], a = p >> 24, under = ((x / 12 + y / 12) & 1) ? 90 : 60;
			for (int shift = 16; shift >= 0; shift -= 8) {
				uint32_t v = ((p >> shift) & 255) + under * (255 - a) / 255;
				fputc(v > 255 ? 255 : (int)v, f);
			}
		}
	fclose(f);
	return 0;
}

static int bench(void)
{
	struct brain b;
	struct mcat c;
	static uint32_t px[TOM_W * TOM_H];
	static const char *const names[] = { "sit", "walk", "lie", "dance" };
	for (int i = 0; i < 4; i++) {
		pose_named(&b, names[i]);
		double t = cli_now_s();
		for (int k = 0; k < 40; k++) {
			pose(&c, &b, (float)k * 0.1f);
			render(&c, px, TOM_W, TOM_H, TOM_W);
		}
		printf("%-5s %.2f ms a frame\n", names[i], (cli_now_s() - t) * 1000.0 / 40.0);
	}
	return 0;
}

static int selftest(void)
{
	int bad = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "selftest: line %d: %s\n", __LINE__, #c); bad++; } } while (0)
	/* two hours of his life at two floors: he stays on the floor, does everything, and never jumps from one place to another */
	for (int run_i = 0; run_i < 2; run_i++) {
		struct brain b;
		float span = run_i ? 500.0f : 2560.0f, was;
		unsigned seen = 0;
		bool ran = false;
		brain_init(&b, 7u + (uint32_t)run_i, span);
		was = b.x;
		for (int i = 0; i < 2 * 3600 * 30 && !bad; i++) {
			brain_step(&b, 1.0f / 30.0f);
			seen |= 1u << b.state;
			ran = ran || (b.state == T_GO && b.run > 0.5f);
			CHECK(b.x >= 0.0f && b.x <= span - TOM_W);
			CHECK(fabsf(b.x - was) <= RUN_MS * PPM / 30.0f + 0.5f);
			CHECK(b.yaw > 1.0f && b.yaw < 5.3f);
			CHECK(fabsf(b.wash) <= 1.0f && b.bow >= 0.0f && b.bow <= 1.0f && b.sleep >= 0.0f && b.sleep <= 1.0f);
			CHECK(b.swap >= 0.0f && b.swap <= 1.0f && b.loose >= 0.0f && b.loose <= 1.0f && b.low >= 0.0f && b.low <= 1.0f);
			CHECK((b.air <= 0.0f && b.state != T_HOP) || b.stand == 1.0f);       /* never a hop while sitting or lying */
			CHECK(b.stand >= 0.0f && b.stand <= 1.0f && b.lie >= 0.0f && b.lie <= 1.0f && !(b.stand > 0.0f && b.lie > 0.0f));
			was = b.x;
		}
		CHECK(seen == (((1u << T_STATES) - 1u) & ~(1u << T_LEAP | 1u << T_CHASE | 1u << T_CLIMB | 1u << T_DESCEND | 1u << T_FRIGHT | 1u << T_BEG | 1u << T_DANCE | 1u << T_STALK | 1u << T_SPOT | 1u << T_BALL | 1u << T_BAT | 1u << T_EAT)));   /* (no windows and no pointer here) */
		CHECK(ran);
		brain_span(&b, 300.0f);
		CHECK(b.x <= 60.0f && b.target <= 60.0f);
	}
	/* a floor narrower than the window: he stays where he is */
	struct brain narrow;
	brain_init(&narrow, 3, 100.0f);
	for (int i = 0; i < 20000; i++)
		brain_step(&narrow, 0.1f);
	CHECK(narrow.x == 0.0f);
	/* the dock: it comes out under him and throws him onto it, it goes and he drops; one beside him leaves him alone */
	for (int from = 0; from < 3; from++) {
		struct brain b;
		float high = 0.0f;
		brain_init(&b, 11, 2000.0f);
		b.x = 800.0f;
		b.wait = 1000.0f;
		if (from) {                             /* lying, or just sitting */
			b.state = from == 1 ? T_LIE : T_SIT;
			b.lie = from == 1 ? 1.0f : 0.0f;
		}
		b.dock_x0 = 1400.0f;
		b.dock_x1 = 1800.0f;
		b.dock_top = 69.0f;
		for (int i = 0; i < 60; i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.z == 0.0f && b.mode == G_STAND);
		b.dock_x0 = 700.0f;
		b.dock_x1 = 1300.0f;
		for (int i = 0; i < 120; i++) {
			brain_step(&b, 1.0f / 30.0f);
			high = LM_MAX(high, b.z);
			CHECK(b.mode != G_FLY || (b.stand == 1.0f && b.lie == 0.0f));
		}
		CHECK(high > 69.0f - PAWS_UP + TOSS_OVER * 0.8f);
		CHECK(b.z == 69.0f - PAWS_UP && b.mode == G_STAND && b.state == T_SIT);
		b.dock_top = 0.0f;
		for (int i = 0; i < 20; i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.z == 69.0f - PAWS_UP);          /* (a moment before he drops) */
		for (int i = 0; i < 120; i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.z == 0.0f && b.mode == G_STAND && b.state == T_SIT);
	}
	{       /* walking about with a dock that is always there: up onto it and down again */
		struct brain b;
		bool on = false, off = false;
		brain_init(&b, 5, 2000.0f);
		b.dock_x0 = 700.0f;
		b.dock_x1 = 1300.0f;
		b.dock_top = 69.0f;
		for (int i = 0; i < 3600 * 30 && !bad; i++) {
			brain_step(&b, 1.0f / 30.0f);
			CHECK(b.z >= 0.0f && b.z <= 69.0f + TOSS_OVER);
			CHECK(b.x >= 0.0f && b.x <= 2000.0f - TOM_W);
			on = on || (b.mode == G_STAND && b.z > 0.0f);
			off = off || (on && b.mode == G_STAND && b.z == 0.0f);
		}
		CHECK(on && off);
	}
	{       /* a wet window: up its side he slides back now and then, and gets to the top all the same */
		struct brain b;
		struct ledge l = { 5, 600.0f, 600.0f, 1100.0f, 500.0f, 1100.0f, 80.0f, 3 };
		brain_init(&b, 9, 2000.0f);
		b.x = 100.0f;
		b.wait = 1000.0f;
		b.wx = WX_RAIN;
		brain_ledges(&b, &l, 1);
		climb_to(&b, 5, 1);
		int slid = 0;
		float was_z = 0.0f;
		for (int i = 0; i < 90 * 30 && !(b.on == 5 && b.mode == G_STAND); i++) {
			brain_step(&b, 1.0f / 30.0f);
			if (b.mode == G_CLIMB && b.pull <= 0.0f) {
				slid += b.z < was_z - 3.0f;
				was_z = b.z;
			}
			b.wait = 1000.0f;
		}
		CHECK(slid > 3 && b.on == 5 && b.mode == G_STAND && b.z == 500.0f - PAWS_UP);
	}
	{       /* a window: a leap up onto it, a ride, and a fall when it goes */
		struct brain b;
		struct ledge l = { 5, 600.0f, 600.0f, 1100.0f, 400.0f, 1100.0f, 80.0f, 3 };
		brain_init(&b, 9, 2000.0f);
		b.x = 100.0f;
		b.wait = 1000.0f;
		brain_ledges(&b, &l, 1);
		climb_to(&b, 5, 1);                     /* up its left side */
		bool gripped = false, pulled = false, sprang = false;
		float was_z = 0.0f;
		for (int i = 0; i < 30 * 30 && !(b.on == 5 && b.mode == G_STAND && b.state == T_SIT); i++) {
			brain_step(&b, 1.0f / 30.0f);
			sprang = sprang || (b.mode == G_FLY && b.reach > 0.7f && b.climb < 1.0f && b.x < 600.0f - GRIP_X);       /* paws first, from off the side */
			if (b.mode == G_CLIMB && b.pull <= 0.0f && b.slide <= 0.0f) {
				CHECK(b.climb > 0.0f && b.z >= was_z && fabsf(b.x - (600.0f - GRIP_X)) < 1.0f && b.yaw < PI_F * 0.5f + 0.4f);
				was_z = b.z;
				gripped = true;
			}
			pulled = pulled || b.pull > 0.5f;
			b.wait = 1000.0f;
		}
		CHECK(sprang && gripped && pulled && b.climb == 0.0f && b.reach == 0.0f);
		CHECK(b.on == 5 && b.z == 400.0f - PAWS_UP && fabsf(b.x + 120.0f - 656.0f) < 1.0f);
		l.wx += 50.0f;
		l.x0 += 50.0f;
		l.x1 += 50.0f;
		l.wr += 50.0f;
		l.top += 30.0f;
		brain_ledges(&b, &l, 1);
		brain_step(&b, 1.0f / 30.0f);
		CHECK(fabsf(b.x + 120.0f - 706.0f) < 1.0f && b.z == 430.0f - PAWS_UP && b.on == 5 && b.mode == G_STAND);
		brain_ledges(&b, NULL, 0);              /* closed */
		for (int i = 0; i < 90; i++) {
			brain_step(&b, 1.0f / 30.0f);
			CHECK(b.mode != G_FLY || b.stand == 1.0f);
		}
		CHECK(b.on == 0 && b.z == 0.0f && b.mode == G_STAND);
		/* a window taken too high: he is carried with it a moment and falls from there, not from where it was */
		l = (struct ledge){ 7, 300.0f, 300.0f, 800.0f, 400.0f, 800.0f, 100.0f, 3 };
		brain_ledges(&b, &l, 1);
		b.x = 400.0f;
		land(&b, 7, 400.0f - PAWS_UP);
		l = (struct ledge){ 7, 900.0f, 0.0f, 0.0f, 1000.0f, 1400.0f, 700.0f, 0 };
		brain_ledges(&b, &l, 1);
		CHECK(fabsf(b.x - 1000.0f) < 1.0f && b.z == 1000.0f - PAWS_UP);
		for (int i = 0; i < 90 && b.mode != G_FLY; i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.mode == G_FLY && b.on == 0 && b.z > 950.0f && fabsf(b.x - 1000.0f) < 1.0f);
		for (int i = 0; i < 150; i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.on == 0 && b.z == 0.0f && b.mode == G_STAND);
		/* a window that goes while he is on the way to it: he comes down on the floor */
		l = (struct ledge){ 6, 900.0f, 900.0f, 1400.0f, 500.0f, 1400.0f, 250.0f, 3 };    /* (its bottom is above him: a jump to catch hold) */
		brain_ledges(&b, &l, 1);
		b.x = 800.0f;
		climb_to(&b, 6, 1);
		for (int i = 0; i < 300 && b.mode != G_FLY; i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.mode == G_FLY);
		brain_step(&b, 0.2f);
		brain_ledges(&b, NULL, 0);
		for (int i = 0; i < 150; i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.on == 0 && b.z == 0.0f && b.mode == G_STAND);
		/* the window goes while he is on its side: he falls from there; a side too high up or covered is not tried */
		l.bot = 60.0f;
		brain_ledges(&b, &l, 1);
		b.x = 700.0f;
		climb_to(&b, 6, 1);
		for (int i = 0; i < 600 && !(b.mode == G_CLIMB && b.z > 150.0f); i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.mode == G_CLIMB && b.on == 6);
		brain_ledges(&b, NULL, 0);
		brain_step(&b, 1.0f / 30.0f);
		CHECK(b.mode == G_FLY && b.on == 0);
		for (int i = 0; i < 150; i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.z == 0.0f && b.mode == G_STAND && b.climb == 0.0f);
		l.bot = 400.0f;
		brain_ledges(&b, &l, 1);
		CHECK(!can_climb(&b, &b.ledge[0], 1) && !can_climb(&b, &b.ledge[0], -1));
		l.bot = 60.0f;
		l.sides = 2;
		brain_ledges(&b, &l, 1);
		CHECK(!can_climb(&b, &b.ledge[0], 1) && can_climb(&b, &b.ledge[0], -1));
	}
	{       /* the growl: about a second, low, rough (loud enough, not clipping) and another one for another seed */
		static int16_t a[LM_MEOW_MAX], b[LM_MEOW_MAX];
		size_t na = lm_growl_render(a, LM_MEOW_MAX, 1), nb = lm_growl_render(b, LM_MEOW_MAX, 2);
		CHECK(na > LM_MEOW_RATE * 7 / 10 && na < LM_MEOW_RATE * 12 / 10 && nb > LM_MEOW_RATE / 2);
		int peak = 0, cross = 0;
		for (size_t i = 0; i < na; i++) {
			peak = LM_MAX(peak, abs(a[i]));
			cross += i && (a[i] < 0) != (a[i - 1] < 0);
		}
		CHECK(peak > 5000 && peak < 12000);
		float hz = (float)cross * 0.5f * LM_MEOW_RATE / (float)na;
		CHECK(hz > 150.0f && hz < 2500.0f);                     /* (a low sound: nothing like the squeak) */
		CHECK(abs(a[0]) < 300 && abs(a[na - 1]) < 300 && memcmp(a, b, 2 * LM_MIN(na, nb)));
	}
	{       /* the mouse hunt: a mouse on his floor is crept up on, he lunges, asks, and is pleased when told he got it; one that bolts is let go */
		struct brain b;
		brain_init(&b, 5, 1920.0f);
		b.x = 300.0f;
		b.eager = true;
		prey_set(&b, "1000,0,0,96;", 0.0f);                     /* a mouse 580 px to his right (middles: 1048 and 420) */
		CHECK(b.nprey == 1);
		float d = 0.0f;
		CHECK(prey_near(&b, &d) && fabsf(d - 628.0f) < 1.0f);
		bool stalked = false, lunged = false, asked = false;
		for (int i = 0; i < 60 * 40 && !asked; i++) {
			brain_step(&b, 1.0f / 60.0f);
			stalked = stalked || b.state == T_STALK;
			lunged = lunged || (b.state == T_STALK && b.pounce > 0.4f);
			asked = asked || b.catch_ask;
			CHECK(b.stand >= 0.0f && b.stand <= 1.0f && !(b.stand > 0.0f && b.lie > 0.0f));
		}
		CHECK(stalked && lunged && asked);
		CHECK(fabsf((b.x + TOM_W * 0.5f) - 1048.0f) < 120.0f);  /* he is where the mouse was */
		b.catch_ask = false;
		brain_caught(&b);
		CHECK(b.growls == 1 && b.squeaks == 1);                 /* (a growl at the lunge, the mouse's last squeak at the catch) */
		CHECK(b.catches == 1 && b.petted > 3.0f && !b.stalking && b.stalk_gap > 1.0f);
		for (int i = 0; i < 60 * 3; i++)
			brain_step(&b, 1.0f / 60.0f);
		CHECK(b.state != T_STALK);                              /* (he does not hunt a mouse again at once) */
		/* a mouse far off (a wide screen) is hunted too, by a cat that is not in a hurry, and a cat that lies awake gets up for it */
		int far_hunts = 0, got_up = 0;
		for (uint32_t seed = 21; seed < 25; seed++) {
			brain_init(&b, seed, 3000.0f);
			b.x = 200.0f;
			prey_set(&b, "2400,0,0,96;", 0.0f);
			for (int i = 0; i < 60 * 150 && b.state != T_STALK; i++)
				brain_step(&b, 1.0f / 60.0f);
			far_hunts += b.state == T_STALK;
			brain_init(&b, seed, 3000.0f);
			b.x = 200.0f;
			enter(&b, T_LIE);
			b.dozes = false;
			b.wait = b.time + 600.0f;
			prey_set(&b, "1500,0,0,96;", 0.0f);
			for (int i = 0; i < 60 * 12 && b.state == T_LIE; i++)
				brain_step(&b, 1.0f / 60.0f);
			got_up += b.state != T_LIE;
		}
		CHECK(far_hunts == 4 && got_up == 4);
		int near_hunts = 0;                                     /* a mouse right beside him is not waited out: the pause after a miss is 3-5 s, near one he hunts after 2 */
		for (uint32_t seed = 31; seed < 35; seed++) {
			brain_init(&b, seed, 1920.0f);
			b.x = 600.0f;
			b.stalk_gap = 5.0f;
			prey_set(&b, "790,0,0,96;", 0.0f);
			int i = 0;
			for (; i < 60 * 30 && b.state != T_STALK; i++)
				brain_step(&b, 1.0f / 60.0f);
			near_hunts += b.state == T_STALK && i < 60 * 5;
		}
		CHECK(near_hunts == 4);
		/* a mouse of another footing is not hunted: he goes for its window instead */
		struct ledge l = { 9, 900.0f, 900.0f, 1500.0f, 250.0f, 1500.0f, 100.0f, 3 };
		brain_init(&b, 6, 1920.0f);
		b.eager = true;
		b.x = 500.0f;
		brain_ledges(&b, &l, 1);
		prey_set(&b, "200,0,9,96;", 0.0f);
		CHECK(!prey_near(&b, &d));
		bool went = false;
		for (int i = 0; i < 60 * 60 && !went; i++) {
			brain_step(&b, 1.0f / 60.0f);
			went = b.on == 9;
		}
		CHECK(went);
		/* a mouse that bolts: he runs after it a little and gives up */
		brain_init(&b, 7, 1920.0f);
		b.eager = true;
		b.x = 300.0f;
		float mx = 900.0f;
		bool gave_up = false;
		for (int i = 0; i < 60 * 30 && !gave_up; i++) {
			char list[64];
			mx = LM_MIN(mx + 310.0f / 60.0f, 1800.0f);
			if (i % 7 == 0) {
				snprintf(list, sizeof(list), "%d,0,0,96;", (int)mx);
				prey_set(&b, list, (float)i / 60.0f);
			}
			brain_step(&b, 1.0f / 60.0f);
			gave_up = i > 120 && b.state != T_STALK && b.state != T_RISE && b.stalk_gap > 0.0f;
		}
		CHECK(gave_up);
	}
	{       /* taken by the scruff: he hangs, swings behind the hand, and lands where he is let go */
		struct brain b;
		struct ledge l = { 4, 700.0f, 700.0f, 1200.0f, 400.0f, 1200.0f, 100.0f, 3 };
		brain_init(&b, 3, 2000.0f);
		brain_ledges(&b, &l, 1);
		brain_carry(&b, 100.0f, 500.0f, false);
		CHECK(b.mode == G_HELD && b.hang == 1.0f && b.stand == 1.0f);
		float most = 0.0f;
		for (int i = 0; i < 30; i++) {
			brain_carry(&b, 100.0f + 20.0f * (float)i, 500.0f, false);
			brain_step(&b, 1.0f / 30.0f);
			most = LM_MIN(most, b.swing);
			CHECK(b.mode == G_HELD && b.z == 500.0f);
		}
		CHECK(most < -0.2f);                    /* to the right: his feet trail to the left */
		brain_carry(&b, 800.0f, 470.0f, false);        /* over the window, and let go */
		brain_drop(&b);
		for (int i = 0; i < 120; i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.on == 4 && b.z == 400.0f - PAWS_UP && b.mode == G_STAND && b.hang == 0.0f && b.swing == 0.0f);
		brain_carry(&b, 100.0f, 600.0f, false);        /* off it again, and let go over nothing */
		brain_drop(&b);
		CHECK(b.mode == G_FLY);
		for (int i = 0; i < 150; i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.on == 0 && b.z == 0.0f && b.mode == G_STAND);
	}
	{       /* break dancing: some phrases of a dance are down on the floor - a backspin or a headspin, and a freeze on the last two beats */
		struct brain b;
		brain_init(&b, 17, 2000.0f);
		b.mode = G_STAND;
		b.music = b.beat = true;
		b.tempo = 2.0f;
		b.dance_for = 1000.0f;
		b.stand = 1.0f;
		enter(&b, T_DANCE);
		bool kinds[2] = { false, false }, froze = false, spun = false, up_again = false;
		for (int i = 0; i < 30 * 240; i++) {
			b.beat = true;
			brain_step(&b, 1.0f / 30.0f);
			CHECK(b.state == T_DANCE);
			if (b.brk >= 1.0f) {
				kinds[b.brk_kind] = true;
				spun = spun || fabsf(b.spin_v) > (b.brk_kind ? 7.0f : 3.0f);
				froze = froze || (b.frz >= 1.0f && b.spin_v == 0.0f && fmodf(b.nod_beat, DANCE_BEATS) >= DANCE_BEATS - 2.0f);
			}
			up_again = up_again || (kinds[0] && b.brk == 0.0f && b.dance >= 1.0f);
		}
		CHECK(kinds[0] && kinds[1] && spun && froze && up_again);
		b.dance_for = 0.0f;                     /* the music stops: up, the spin undone */
		for (int i = 0; i < 30 * 6; i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.brk == 0.0f && b.spin == 0.0f && b.frz == 0.0f);
		struct mcat c;                          /* down on his head the crown is on the floor under where he stood */
		pose_named(&b, "break-head");
		pose(&c, &b, 3.0f);
		CHECK(fabsf(c.grip[0]) < 0.003f && fabsf(c.grip[1] - 0.01f) < 0.003f && fabsf(c.grip[2]) < 0.003f);
		{       /* on his back nothing but the back is under him: the head is lifted (not on the nape), and the tail, the legs and the paws are above the floor */
			struct brain bb;
			brain_init(&bb, 1, 2000.0f);
			pose_named(&bb, "break-back");
			struct mcat cc;
			pose(&cc, &bb, 3.0f);
			float sp[64][4], low = 9.0f;
			int n = mcat_spheres(&cc, sp, 64);
			for (int i = 0; i < n; i++)
				if (sp[i][3] < 0.2f)            /* (the small ones: the parts of the tail and the legs; the big ones hold the body and the head with its whiskers' reach) */
					low = fminf(low, sp[i][1] - sp[i][3]);
			CHECK(low > 0.02f);
			CHECK(cc.eye[0][1] > 0.25f && cc.eye[1][1] > 0.25f);
		}
	}
	{       /* in the rain: by the tail he keeps hold of the umbrella; some walks are on two legs, and none when it is dry */
		struct brain b;
		brain_init(&b, 5, 2000.0f);
		b.wx = WX_RAIN;
		for (int i = 0; i < 60; i++) {
			brain_carry(&b, 900.0f, 300.0f, true);
			brain_step(&b, 1.0f / 30.0f);
		}
		CHECK(b.wx_on == 1.0f && b.two == 0.0f);
		CHECK(b.fill > 0.02f && b.fill < 0.2f);         /* it has begun to fill */
		for (int i = 0; i < 30 * 16; i++) {
			brain_carry(&b, 900.0f, 300.0f, true);
			brain_step(&b, 1.0f / 30.0f);
		}
		CHECK(b.fill == 1.0f);
		brain_drop(&b);
		brain_step(&b, 1.0f / 30.0f);
		CHECK(b.fill == 0.0f && b.spill == 1.0f);       /* it comes down with him */
		bool landed = false;
		for (int i = 0; i < 30 * 15; i++) {
			brain_step(&b, 1.0f / 30.0f);
			landed = landed || (b.spill > 0.0f && b.land_t > 0.0f);
		}
		CHECK(landed && b.spill == 0.0f);
		for (int wet = 0; wet < 2; wet++) {
			int walks = 0, upright = 0;
			brain_init(&b, 5, 2000.0f);
			for (int i = 0; i < 30 * 60 * 60 * 2; i++) {
				bool was = b.was_go;
				b.wx = wet ? WX_RAIN : 0;
				brain_step(&b, 1.0f / 30.0f);
				if (b.was_go && !was) {
					walks++;
					upright += b.two_go;
				}
			}
			CHECK(walks > 10 && (wet ? upright > 0 && upright < walks : upright == 0));
		}
	}
	{       /* the cap of snow stays while he sits, and comes down when he eats, climbs or goes for a mouse */
		static const int does[] = { T_EAT, T_CLIMB, T_LEAP, T_CHASE };
		for (size_t i = 0; i < sizeof(does) / sizeof(does[0]); i++) {
			struct brain b;
			brain_init(&b, 5, 2000.0f);
			b.wx = WX_SNOW;
			b.snow = 0.8f;
			b.state = T_SIT;
			brain_umbrella(&b, 1.0f / 30.0f);
			CHECK(b.snow == 0.8f && b.crumble == 0.0f);
			b.state = does[i];
			brain_umbrella(&b, 1.0f / 30.0f);
			CHECK(b.snow == 0.0f && b.crumble == 1.0f && b.crumbled == 0.8f);
			for (int k = 0; k < 60; k++)
				brain_umbrella(&b, 1.0f / 30.0f);
			CHECK(b.crumble == 0.0f);
		}
	}
	for (int side = 0; side < 2; side++) {  /* he eats from the side he comes from, facing the bowl */
		struct brain b;
		brain_init(&b, 9, 2000.0f);
		b.x = side ? 1500.0f : 150.0f;
		b.food_x = 900.0f;
		for (int i = 0; i < 30 * 180 && b.state != T_EAT; i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.state == T_EAT && b.food_left == (side == 1));
		for (int i = 0; i < 30 * 4; i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.state == T_EAT && (sinf(b.yaw) < 0.0f) == (side == 1) && b.eat > 0.3f);
		CHECK(fabsf(b.x + TOM_W * 0.5f - (900.0f + (side ? 88.0f : -88.0f))) < 2.0f);
	}
	{       /* taken by the tail: head down, a yowl, he thrashes in bursts with hisses; let go he runs off and will not be stroked for a while */
		struct brain b;
		brain_init(&b, 5, 2000.0f);
		b.yaw = PI_F * 0.5f + 0.12f;            /* (going right) */
		brain_carry(&b, 900.0f, 300.0f, true);
		CHECK(b.mode == G_HELD && b.by_tail && b.hang == 0.0f && b.yowls == 1 && b.hiss == 1.0f);
		CHECK(fabsf(b.yaw - (PI_F * 0.5f - TAIL_YAW)) < 0.01f);
		float most = 0.0f, least = 1.0f, far = 0.0f;
		int said = 0;
		for (int i = 0; i < 300; i++) {         /* 10 s held still */
			brain_carry(&b, 900.0f, 300.0f, true);
			brain_step(&b, 1.0f / 30.0f);
			most = LM_MAX(most, b.fight);
			if (i > 30)
				least = LM_MIN(least, b.fight);
			far = LM_MAX(far, fabsf(b.swing));
			CHECK(b.mode == G_HELD && b.hang == 0.0f);
		}
		said = b.hisses + b.yowls;
		CHECK(b.tail == 1.0f && most > 0.75f && least < 0.3f);     /* bursts and rests */
		CHECK(far > 0.05f);                     /* the struggle swings him though the hand is still */
		CHECK(said >= 4 && b.hisses >= 1 && b.yowls >= 2);
		{
			struct mcat c;                  /* the hand: where the compositor keeps the pointer */
			pose(&c, &b, 7.0f);
			float d[3];
			ray_of((float)LM_PET_TAIL_X, (float)LM_PET_TAIL_Y, d);
			float k = (c.grip[2] + CAM_D) / d[2];
			CHECK(fabsf(k * d[0] - c.grip[0]) < 0.002f && fabsf(CAM_H + k * d[1] - c.grip[1]) < 0.002f);
		}
		brain_drop(&b);
		CHECK(b.mode == G_FLY && !b.by_tail && b.flee && b.sulk >= SULK_S && b.hisses + b.yowls == said + 1);
		bool ran = false;
		for (int i = 0; i < 240; i++) {
			brain_step(&b, 1.0f / 30.0f);
			ran = ran || (b.state == T_GO && b.run == 1.0f && b.target < b.x);    /* (from the right half: to the left end) */
		}
		CHECK(ran && b.tail == 0.0f && b.fight == 0.0f && b.low_to == 1.0f);
		for (int i = 0; i < 600 && b.state == T_GO; i++)
			brain_step(&b, 1.0f / 30.0f);
		int hissed = b.hisses;
		for (int i = 0; i < 90; i++) {          /* a stroke now: no purr, a hiss, and he goes */
			brain_pointer(&b, b.x + 120.0f + 30.0f * sinf((float)i * 0.6f), b.z + 60.0f, true);
			brain_step(&b, 1.0f / 30.0f);
			CHECK(b.purr == 0.0f);
		}
		CHECK(b.hisses == hissed + 1 || (b.state == T_LEAP || b.state == T_CLIMB || b.state == T_DESCEND));
		for (int i = 0; i < 30 * 120; i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.sulk == 0.0f);                  /* (forgotten in the end) */
	}
	{       /* the tail is found in the picture: sitting, walking; and none of it is said where there is none */
		static const char *const names[] = { "sit", "walk", "tail" };
		for (int n = 0; n < 3; n++) {
			struct brain b;
			struct mcat c;
			static uint32_t px[TOM_W * TOM_H];
			char list[400];
			pose_named(&b, names[n]);
			pose(&c, &b, 3.0f);
			render(&c, px, TOM_W, TOM_H, TOM_W);
			tail_rects(TOM_W, TOM_H, TOM_W, TOM_H, list, sizeof(list));
			int x, y, w, h, used, rects = 0, area = 0;
			const char *p = list;
			while (sscanf(p, "%d,%d,%d,%d%n", &x, &y, &w, &h, &used) == 4) {
				rects++;
				area += w * h;
				CHECK(x >= 0 && y >= 0 && x + w <= TOM_W && y + h <= TOM_H);
				p += used;
				if (*p == ';')
					p++;
			}
			CHECK(rects >= 2 && rects <= LM_PET_TAIL_MAX && area > 300 && area < TOM_W * TOM_H / 4);
			if (n == 2)                     /* hanging, the tail goes up to the hand */
				CHECK(strstr(list, ",") && list[0] && y >= 0);
		}
		memset(g_tail, 0, sizeof(g_tail));
		char none[64];
		tail_rects(TOM_W, TOM_H, TOM_W, TOM_H, none, sizeof(none));
		CHECK(none[0] == 0);
	}
	{       /* the sounds of an angry cat: a hiss is noise high up, a yowl is long and voiced */
		static int16_t pcm[LM_MEOW_MAX];
		size_t n = lm_hiss_render(pcm, LM_MEOW_MAX, 7);
		CHECK(n > LM_MEOW_RATE / 2 && n < LM_MEOW_RATE);
		int peak = 0, cross = 0;
		for (size_t i = 1; i < n; i++) {
			peak = LM_MAX(peak, abs(pcm[i]));
			cross += (pcm[i] >= 0) != (pcm[i - 1] >= 0);
		}
		CHECK(peak > 5000 && cross > (int)n / 6);       /* (above ~3.5 kHz on the average) */
		n = lm_yowl_render(pcm, LM_MEOW_MAX, 7);
		CHECK(n >= LM_MEOW_RATE && n <= LM_MEOW_MAX);
		peak = cross = 0;
		for (size_t i = 1; i < n; i++) {
			peak = LM_MAX(peak, abs(pcm[i]));
			cross += (pcm[i] >= 0) != (pcm[i - 1] >= 0);
		}
		CHECK(peak > 5000 && cross < (int)n / 12);      /* (a voice: far fewer crossings than the hiss) */
	}
	{       /* stroked: back and forth over him; he stops, sits and purrs, and gets over it afterwards */
		struct brain b;
		brain_init(&b, 21, 2000.0f);
		b.wait = 0.1f;
		for (int i = 0; i < 600 && b.state != T_GO; i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.state == T_GO);
		for (int i = 0; i < 90; i++) {
			brain_pointer(&b, b.x + 120.0f + 30.0f * sinf((float)i * 0.6f), b.z + 60.0f, true);
			brain_step(&b, 1.0f / 30.0f);
		}
		CHECK(b.purr == 1.0f && b.state == T_SIT && b.walk == 0.0f);
		for (int i = 0; i < 150; i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.purr == 0.0f && b.petted == 0.0f);
		for (int i = 0; i < 90; i++)
			brain_step(&b, 1.0f / 30.0f);
		for (int i = 0; i < 12; i++) {          /* up and down is a stroke, too, also a small one */
			brain_pointer(&b, b.x + 120.0f, b.z + 60.0f + (i % 4 < 2 ? 8.0f : 0.0f), true);
			brain_step(&b, 1.0f / 30.0f);
		}
		CHECK(b.petted > 0.0f);
		for (int i = 0; i < 150; i++)
			brain_step(&b, 1.0f / 30.0f);
		for (int i = 0; i < 30; i++) {          /* strokes that go off him and back count together */
			float at = i < 10 ? (float)i * 8.0f : i < 20 ? 80.0f : 80.0f - (float)(i - 20) * 8.0f;
			brain_pointer(&b, b.x + 80.0f + at, b.z + 60.0f, i < 10 || i >= 20);
			brain_step(&b, 1.0f / 30.0f);
		}
		CHECK(b.petted > 0.0f);
		for (int i = 0; i < 150; i++)
			brain_step(&b, 1.0f / 30.0f);
		brain_pointer(&b, b.x + 58.0f, b.z + 50.0f, false);
		for (int i = 0; i < 60; i++) {          /* just passing over him once is not a stroke, also in a bow */
			brain_pointer(&b, b.x + 60.0f + 2.0f * (float)i, b.z + 50.0f + 12.0f * sinf((float)i * 0.05f), true);
			brain_step(&b, 1.0f / 30.0f);
		}
		CHECK(b.petted == 0.0f);
	}
	{       /* watched and chased: a pointer that darts about near him */
		struct brain b;
		brain_init(&b, 4, 2000.0f);
		b.x = 500.0f;
		b.wait = 1000.0f;
		b.eager = true;
		brain_pointer(&b, 900.0f, 80.0f, false);
		brain_pointer(&b, 901.0f, 80.0f, false);
		for (int i = 0; i < 30; i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.gaze == 1.0f && b.gaze_yaw < -0.5f && b.state == T_SIT);        /* it is to his right, slow: only watched */
		bool chased = false, jumped = false;
		for (int i = 0; i < 600 && !jumped; i++) {
			float away = i < 60 ? 40.0f * sinf((float)i * 0.9f) : 0.5f * sinf((float)i);
			brain_pointer(&b, 900.0f + away, 120.0f, false);
			brain_step(&b, 1.0f / 30.0f);
			chased = chased || b.state == T_CHASE;
			jumped = jumped || (b.state == T_CHASE && b.air > 0.05f);
		}
		CHECK(chased && jumped && fabsf(b.x + 120.0f - 900.0f) < 90.0f);
		for (int i = 0; i < 300; i++)           /* it stops: he gives up and sits */
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.state == T_SIT && b.stand == 0.0f && !b.chasing);
		b.still = 300.0f;                       /* left alone for long: he goes to sleep */
		b.wait = 0.0f;
		brain_step(&b, 1.0f / 30.0f);
		CHECK(b.state == T_LIE_DOWN && b.dozes);
	}
	{       /* on the way to a window across the dock (up onto it and off it again), he still gets there and climbs */
		struct brain b;
		struct ledge l = { 8, 1200.0f, 1200.0f, 1700.0f, 500.0f, 1700.0f, 120.0f, 3 };
		brain_init(&b, 17, 2000.0f);
		b.x = 100.0f;
		b.wait = 1000.0f;
		b.dock_x0 = 500.0f;
		b.dock_x1 = 800.0f;
		b.dock_top = 69.0f;
		brain_ledges(&b, &l, 1);
		climb_to(&b, 8, 1);
		for (int i = 0; i < 30 * 40 && !(b.on == 8 && b.mode == G_STAND); i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.on == 8 && b.mode == G_STAND && b.z == 500.0f - PAWS_UP);
	}
	{       /* from high up he backs down the side and hops off; from low down he leaps; the window going mid-way drops him */
		struct brain b;
		struct ledge l = { 5, 600.0f, 600.0f, 1100.0f, 420.0f, 1100.0f, 60.0f, 3 };
		brain_init(&b, 23, 2000.0f);
		b.wait = 1000.0f;
		brain_ledges(&b, &l, 1);
		b.x = 750.0f;
		land(&b, 5, 420.0f - PAWS_UP);
		for (int i = 0; i < 30; i++)
			brain_step(&b, 1.0f / 30.0f);
		b.mode = G_STAND;
		b.state = T_SIT;
		b.wait = 1000.0f;
		CHECK(descend_by(&b, 1));
		bool over = false, backed = false, off = false;
		float was_z = b.z;
		for (int i = 0; i < 30 * 40 && !(b.on == 0 && b.mode == G_STAND && b.state == T_SIT); i++) {
			brain_step(&b, 1.0f / 30.0f);
			if (b.mode == G_CLIMB) {
				CHECK(b.z <= was_z + 0.01f && b.on == 5);
				was_z = b.z;
				over = over || b.pull > 0.3f;
				backed = backed || (b.pull <= 0.0f && b.climb == 1.0f && b.yaw < PI_F * 0.5f + 0.4f && fabsf(b.x - (600.0f - GRIP_X)) < 1.0f);
			}
			off = off || (b.mode == G_FLY && b.on == 0 && b.yaw > PI_F);    /* (twisting round, away from the window) */
			b.wait = 1000.0f;
		}
		CHECK(over && backed && off && b.on == 0 && b.z == 0.0f && b.climb == 0.0f && b.twist == 0.0f);
		b.x = 750.0f;
		land(&b, 5, 420.0f - PAWS_UP);
		for (int i = 0; i < 30; i++)
			brain_step(&b, 1.0f / 30.0f);
		b.mode = G_STAND;
		b.state = T_SIT;
		b.wait = 1000.0f;
		CHECK(descend_by(&b, -1));
		for (int i = 0; i < 900 && !(b.mode == G_CLIMB && b.pull <= 0.0f && b.z < 220.0f); i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.mode == G_CLIMB);
		brain_ledges(&b, NULL, 0);
		for (int i = 0; i < 150; i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.on == 0 && b.z == 0.0f && b.mode == G_STAND);
		l.top = 120.0f;                         /* low: not worth climbing */
		brain_ledges(&b, &l, 1);
		land(&b, 5, 120.0f - PAWS_UP);
		CHECK(!can_descend(&b, &b.ledge[0], 1) && !can_descend(&b, &b.ledge[0], -1));
	}
	{       /* a beat gets him up on his hind legs: at the tempo heard, drawn onto the beats, in more than one way; it ends with the music */
		struct brain b;
		brain_init(&b, 31, 2000.0f);
		b.wait = 1000.0f;
		b.music = true;                         /* sound without a beat: he only nods */
		for (int i = 0; i < 30 * 15; i++) {
			brain_step(&b, 1.0f / 30.0f);
			CHECK(b.state != T_DANCE && b.dance == 0.0f);
		}
		CHECK(b.nod == 1.0f);
		b.beat = true;
		b.tempo = 2.0f;
		float up = 0.0f, lo = 10.0f, hi = -10.0f;
		unsigned ways = 0;
		for (int i = 0; i < 30 * 15; i++) {
			brain_step(&b, 1.0f / 30.0f);
			if (b.state == T_DANCE) {
				up = LM_MAX(up, b.dance);
				lo = LM_MIN(lo, b.yaw);
				hi = LM_MAX(hi, b.yaw);
				if (b.move == floorf(b.move))
					ways |= 1u << ((int)b.move % 4);
				CHECK(b.dance < 1.0f || (b.stand == 1.0f && frame_ms(&b) == 50));
			}
		}
		CHECK(b.state == T_DANCE && up == 1.0f && hi - lo > 0.6f && (ways & (ways - 1u)));
		for (int k = 0; k < 12; k++) {          /* a beat heard twice a second: the clock's half counts come to it */
			b.beat_at = 0.0f;
			brain_step(&b, 1.0f / 60.0f);
			for (int i = 0; i < 29; i++)
				brain_step(&b, 1.0f / 60.0f);
		}
		float off = b.nod_beat - 0.5f - 1.0f / 30.0f * 0.0f;
		off -= floorf(off + 0.5f);
		CHECK(fabsf(off) < 0.12f);
		b.beat = false;                         /* the beat is gone, the sound goes on: down again */
		for (int i = 0; i < 30 * 5; i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.state == T_SIT && b.dance == 0.0f && b.stand == 0.0f);
	}
	{       /* a notification starts him, music moves his head, an empty battery brings him to the middle to say so */
		struct brain b;
		brain_init(&b, 29, 2000.0f);
		b.x = 100.0f;
		b.wait = 1000.0f;
		b.state = T_LIE;
		b.lie = 1.0f;
		b.dozes = true;
		b.sleep = 1.0f;
		brain_notice(&b);
		float high = 0.0f, bristle = 0.0f;
		for (int i = 0; i < 30 * 6; i++) {
			brain_step(&b, 1.0f / 30.0f);
			high = LM_MAX(high, b.air);
			bristle = LM_MAX(bristle, b.bristle);
		}
		CHECK(high > 0.08f && bristle == 1.0f && b.sleep == 0.0f && b.state == T_SIT && b.bristle == 0.0f);
		brain_notice(&b);
		CHECK(b.state == T_SIT);                /* (not twice in a row) */
		b.music = true;
		b.wait = 1000.0f;
		float lo = 100.0f, hi = 0.0f;
		for (int i = 0; i < 30 * 3; i++) {
			brain_step(&b, 1.0f / 30.0f);
			lo = LM_MIN(lo, b.nod_beat);
			hi = LM_MAX(hi, b.nod_beat);
		}
		CHECK(b.nod == 1.0f && hi - lo > 1.0f && frame_ms(&b) == 80);
		b.music = false;
		for (int i = 0; i < 30; i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.nod == 0.0f);
		b.hungry = true;
		b.state = T_SIT;
		b.time = 0.0f;
		b.wait = 1000.0f;
		int meows = b.meows;
		bool asked = false;
		for (int i = 0; i < 30 * 40; i++) {
			brain_step(&b, 1.0f / 30.0f);
			if (b.state == T_BEG && b.sign == 1.0f) {
				CHECK(fabsf(b.x - room_of(&b) * 0.5f) < 1.0f);
				asked = true;
			}
			if (b.state == T_SIT)
				b.wait = 1000.0f;
		}
		CHECK(asked && b.meows == meows + 3 && !b.begging && b.beg_in > 200.0f && b.sign == 0.0f);
		b.beg_in = 0.0f;
		for (int i = 0; i < 30 * 20 && b.state != T_BEG; i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.state == T_BEG);
		b.hungry = false;                       /* put on the charger */
		for (int i = 0; i < 30; i++)
			brain_step(&b, 1.0f / 30.0f);
		CHECK(b.state == T_SIT && !b.begging && b.sign == 0.0f);
	}
	{       /* the beat of clicks at 128 a minute is found, and where in it the end is; a steady tone has none */
		static struct tombeat t;
		static int16_t pcm[2 * 441];
		float period = 60.0f / 128.0f * 44100.0f, bpm, phase;
		long n = 0;
		tombeat_reset(&t);
		for (int k = 0; k < 800; k++) {
			for (int i = 0; i < 441; i++, n++) {
				float since = fmodf((float)n, period) / 44100.0f;
				pcm[2 * i] = pcm[2 * i + 1] = (int16_t)(9000.0f * expf(-since * 30.0f) * sinf(2.0f * PI_F * 60.0f * since));
			}
			tombeat_feed(&t, pcm, 441);
		}
		CHECK(tombeat_get(&t, &bpm, &phase) > 0.4f && fabsf(bpm - 128.0f) < 2.0f && t.level > LOUD);
		float held;
		CHECK(tombeat_steady(&t, &held) && fabsf(held - 128.0f) < 2.0f);
		float off = phase - fmodf((float)n, period) / period;
		CHECK(fabsf(off - floorf(off + 0.5f)) < 0.1f);
		tombeat_reset(&t);
		n = 0;
		for (int k = 0; k < 800; k++) {
			for (int i = 0; i < 441; i++, n++)
				pcm[2 * i] = pcm[2 * i + 1] = (int16_t)(9000.0f * sinf(2.0f * PI_F * 441.0f * (float)(n % 100) / 44100.0f));
			tombeat_feed(&t, pcm, 441);
		}
		CHECK(tombeat_get(&t, &bpm, &phase) == 0.0f && !tombeat_steady(&t, &bpm));
	}
	{       /* hours among three windows: he goes up, across and down, and never stands on air */
		struct brain b;
		struct ledge l[3] = { { 1, 300.0f, 300.0f, 700.0f, 300.0f, 700.0f, 40.0f, 3 }, { 2, 800.0f, 800.0f, 1300.0f, 550.0f, 1300.0f, 200.0f, 3 },
				      { 3, 1500.0f, 1500.0f, 1640.0f, 200.0f, 1640.0f, 20.0f, 3 } };
		bool seen[4] = { false, false, false, false };
		int downs = 0, before = 0;
		brain_init(&b, 13, 2000.0f);
		brain_ledges(&b, l, 3);
		for (int i = 0; i < 4 * 3600 * 30 && !bad; i++) {
			brain_step(&b, 1.0f / 30.0f);
			CHECK(b.x > -220.0f && b.x < 2000.0f && b.z >= 0.0f && b.z <= 550.0f + TOSS_OVER);
			if (b.mode == G_STAND) {
				CHECK(b.on >= 0 && b.on <= 3);
				CHECK(fabsf(b.z - support(&b)) < 0.5f);
				seen[b.on] = true;
				downs += before > 0 && b.on == 0;
				before = b.on;
			}
		}
		CHECK(seen[0] && seen[1] && seen[2] && seen[3] && downs > 3);
	}
	/* the picture: see-through corners, a solid middle, colour never above alpha, nothing cut off at the top and the sides */
	static const char *const names[] = { "sit", "walk", "run", "lie", "hop", "left", "behind", "loose", "loose-left", "low", "wash", "wash-side", "stretch", "sleep", "held", "held-swing", "purr", "watch", "climb", "climb-2", "climb-right", "reach", "fright", "nod", "beg", "dance", "dance-2", "dance-3", "dance-4" };
	static uint32_t px[TOM_W * TOM_H];
	for (int n = 0; n < (int)(sizeof(names) / sizeof(names[0])); n++) {
		struct brain b;
		struct mcat c;
		pose_named(&b, names[n]);
		pose(&c, &b, 3.0f);
		render(&c, px, TOM_W, TOM_H, TOM_W);
		int solid = 0, edge = 0, over = 0;
		for (int y = 0; y < TOM_H; y++)
			for (int x = 0; x < TOM_W; x++) {
				uint32_t p = px[y * TOM_W + x], a = p >> 24;
				solid += a == 255;
				over += ((p >> 16) & 255) > a || ((p >> 8) & 255) > a || (p & 255) > a;
				if (y == 0 || x == 0 || x == TOM_W - 1)
					edge += a > 128;
			}
		CHECK(solid > 2000);
		CHECK(solid < TOM_W * TOM_H / 2);
		CHECK(over == 0);
		CHECK(edge == 0);
		CHECK(px[0] == 0);
	}
#undef CHECK
	printf("selftest: %s\n", bad ? "FAILED" : "ok");
	return bad ? 1 : 0;
}

int main(int argc, char **argv)
{
	lm_theme_load_env();                    /* the look and the language of the config */
	uint32_t seed = (uint32_t)time(NULL) ^ (uint32_t)getpid() << 12;
	seed = (seed ^ seed >> 16) * 0x85ebca6bu;       /* (two started in the same second: nothing alike) */
	seed = (seed ^ seed >> 13) * 0xc2b2ae35u;
	seed ^= seed >> 16;
	fur_alphabet();
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--selftest"))
			return selftest();
		if (!strcmp(argv[i], "--rain") && i + 2 < argc)
			return rain_shot(argv[i + 1], (float)atof(argv[i + 2]), i + 3 < argc ? atoi(argv[i + 3]) : 2);
		if (!strcmp(argv[i], "--snow"))
			return i + 2 < argc ? snow_shot(argv[i + 1], (float)atof(argv[i + 2])) : snow_main();
		if (!strcmp(argv[i], "--bowl"))
			return bowl_main();
		if (!strcmp(argv[i], "--tree"))
			return tree_main();
		if (!strcmp(argv[i], "--bench"))
			return bench();
		if (!strcmp(argv[i], "--shot") && i + 2 < argc)
			return shot(argv[i + 1], argv[i + 2]);
		if (!strcmp(argv[i], "--seed") && i + 1 < argc) {
			seed = (uint32_t)strtoul(argv[++i], NULL, 10);
			continue;
		}
		fprintf(stderr, "usage: mellagui-tom [--seed N] | --selftest | --shot FILE.ppm POSE | --bench\n");
		return 1;
	}
	signal(SIGPIPE, SIG_IGN);
	return run(seed);
}
