/*
 * matrixcat: Tom, the cat that lives on the floor of the Matrix screensaver's room (client/mellagui-matrix.c).
 *
 * A cream-yellow British longhair, in the room's own material: built of ellipsoids (haunch and thighs, torso, chest, ruff, slim front legs with paws and toes,
 * hind feet, head with cheeks, muzzle, nose and ears) and a tube for the tail; a ray meets them analytically (the tail by sphere tracing). The fur is letters - a
 * cell of the cat's own 3D grid shows one glyph of the room's alphabet, seen on the face of the cell the surface turns to, and the glyphs keep changing - and
 * round the edge a thin shell of loose letters makes it fluffy. Whiskers, a mouth, ears that flick, a bushy tail with a swishing tip. Nothing here draws a
 * picture: `mcat_pose` computes where everything is at a time, `mcat_shade` answers for one ray, `mcat_floor_shade` for the shadow on the floor.
 *
 * Tom sits, stands up and WALKS to another place in the room (a gait with four legs; `stand` / `lie` blend the poses), hops on the spot, sits there, lies down for a while, gets up and RUNS back (a faster gait with a flight phase), hops, runs again (`mcat_cycle`). The head turns now and then (a script from the time alone: look
 * ahead, left, right, down, or AT THE CAMERA - that target follows the drifting camera). The eyes are dark with a slit pupil, and glow (an eyeshine with a halo
 * round them) in proportion to how straight the head really points at the camera (`mcat.glow`), so the glow is a property of where the head is, not of the
 * script.
 *
 * World: x to the right, y up, z into the room, as in the screensaver. Everything is deterministic from the time (tests).
 */
#ifndef LM_MATRIXCAT_H
#define LM_MATRIXCAT_H

#include <stdbool.h>
#include <stdint.h>

#define MCAT_GLYPHS 64                  /* the glyphs the fur picks from */

/* The area Tom roams (metres, in the room's frame; the turtle's clamp is a little smaller): a block world puts a yard of this size on the ground. */
#define MCAT_AREA_Z0 (-4.65f)
#define MCAT_AREA_Z1 5.35f
#define MCAT_AREA_X 3.7f
#define MCAT_PRIMS 48

struct mcat_prim {
    float c[3], r[3];                   /* centre and radii in the frame of the part */
    float ir[3];                        /* 1 / r */
    float irs[3];                       /* 1 / (r + the thickness of the fluffy shell) */
    float shell2;                       /* (1 + shell / smallest radius)^2: a ray whose closest approach (in units of r) is farther cannot touch the shell */
    uint8_t frame;                      /* 0 the body's, 1 the head's */
    uint8_t part;
};

#define MCAT_TUBES 5                    /* 0 the tail, 1..4 the legs (front left, front right, hind left, hind right) */

/* A tube of changing radius through up to 8 points (x, y, z, radius; body frame): the tail and the legs, which a ray finds by sphere tracing. */
struct mcat_tube {
    int n;
    float p[8][4];
    float seg[7][4];                    /* the vector from point i to i + 1 and 1 / its length squared */
    float lo[3], hi[3];                 /* a box round it, with the fluffy shell */
    uint8_t part;
};

struct mcat {
    bool enabled;
    float t;                            /* the time of this pose, seconds */
    float pos[3], yaw, scale;           /* where it sits (on the floor), which way the body faces, its size */
    float cy, sy;                       /* cos / sin of the body's yaw */
    float lie;                          /* 0 sitting .. 1 lying down */
    float air;                          /* metres off the floor (a hop, the flight of a run); pos[1] is the same */
    float rh[9];                        /* head rotation (head frame -> body frame), row major */
    float neck[3];                      /* the head's pivot, body frame */
    float head_yaw, head_pitch;         /* relative to the body (radians), for the tests */
    struct mcat_prim prim[MCAT_PRIMS];
    int n;
    struct mcat_tube tube[MCAT_TUBES];  /* the tail and the four legs */
    float stand;                        /* 0 sitting / lying .. 1 standing (walking) */
    float walk;                         /* 0..1: how much of a walk's stride the legs make (0 = standing still) */
    float eye[2][3];                    /* the eyes in the world */
    float eye_open;                     /* 1 open .. 0.08 blinking */
    float look;                         /* cosine of the angle between where the head points and the direction to the camera */
    float glow;                         /* 0..1: how much the eyes glow */
    float centre[3], radius;            /* a sphere round everything, including the glow */
    const uint8_t *const *glyph;        /* MCAT_GLYPHS glyph bitmaps (16 rows of 8 pixels) */
    int nglyph;
    float ldir[3], lcol[3], lstr;       /* the room's key light: direction towards it, colour, strength (0 = none) */
    float att_k;                        /* how fast the room's glow fades with the distance: 1 / (1 + att_k d^2); 0.018 in the room (set by mcat_pose), a world in the open makes it smaller after the pose */
    float sh_w, sh_l, sh_h;             /* the shadow: half width and half length in the body's units, the height in metres */
    /* the body turned about its own x axis (held by the tail: head down) through the point `tp` (body frame); tc = 1, ts = 0 upright. Everything of
     * the body's frame - the parts, the tubes, the head - is turned with it, after the pose and before the yaw */
    float tc, ts, tp[3];
    float rc, rs;               /* ... and a roll about the body's length through tp (`tail_roll`) */
    float grip[3];                      /* held by the tail: the point the hand holds (world); break dancing: the crown of his head / the middle of his back */
    float mouth;                        /* 0..1: the mouth open (a hiss) */
    float blo[3], bhi[3], bsph[4];      /* a box round everything and a sphere round the body's parts (centre, radius squared), body frame before the turn */
};

/* Where Tom is and what he does at a time (his day, see mcat_cycle): the same for every model of him. */
struct mcat_state {
    float x, z, yaw, stand, lie, walk, dist, run, air, crouch, tuck, stretch;  /* run 0|1 while he runs, air = height of a hop (m), crouch / tuck / stretch 0..1 shape a hop */
    /* more ways to be (the desktop's Tom; all 0 = as in the room and the block world): */
    float swap;                 /* the sitting tail: 0 round his one side, 0.5 straight out behind, 1 round the other */
    float loose;                /* 0..1: the sitting tail lies out to the side, its tip up, instead of round the paws */
    float low;                  /* 0..1: the standing tail is carried low instead of up */
    float wash;                 /* -1..1: licking a front paw (the sign says which), sitting */
    float bow;                  /* 0..1: a long stretch - the front down, the rear up (standing) */
    float eat;                  /* 0..1: eating off the floor - standing where he is, the front a little down, the head down in front of his paws, munching */
    float sleep;                /* 0..1: lying with the head down and the eyes shut */
    float hang;                 /* 0..1: held up by the scruff of the neck - the body upright, the legs and the tail dangling (with stand = 1) */
    float gaze, gaze_yaw, gaze_pitch;   /* 0..1: how much the head looks that way instead (radians from the body's heading, down positive) */
    float purr;                 /* 0..1: being stroked - the eyes shut, the head leaning into the hand, a tremble */
    float climb;                /* 0..1: climbing something upright in front of him - the body against it, the paws reaching and gripping (with stand = 1) */
    float splay;                /* 0..1: falling spread-eagled - all four legs down and apart (with stand = 1) */
    float climb_step;           /* ... how many strides of that he has climbed (the paws go by it) */
    float reach;                /* 0..1: flying at something paws first - the fore legs out ahead and up, the hind legs trailing */
    float leap, leap_at;        /* 0..1: in the middle of a long leap (with stand = 1); leap_at 0 = pushing off .. 1 = landing on the fore paws */
    float bristle;              /* 0..1: a fright - the back arched, the tail straight up and thick, the ears back (with stand = 1) */
    float nod, nod_beat;        /* 0..1: the head moving to music, and how many beats have gone by */
    float dance;                /* 0..1: up on his hind legs, dancing (with stand = 1); the beats are nod_beat's: down on every half (0.5, 1.5, ...) */
    float stroll;               /* 0..1: walking on his hind legs (with stand = 1), the steps by `dist`; one fore paw up in front of him, holding something */
    float dance_move;           /* ... which of four ways, 0..3; between two numbers on the way from one to the next */
    float swing;                /* ... swinging: how far a point sticks out to the viewer's right, per metre below the scruff */
    float tail;                 /* 0..1: held up BY THE TAIL - turned head down about the hand (mcat.grip), the tail straight up to it (with stand = 1) */
    float tail_tilt;            /* ... radians he is turned beyond hanging straight down (a swing; + = the head goes the way his back is) */
    float tail_roll;            /* ... radians he swings towards the viewer or away (across `tail_tilt`) */
    float fight;                /* ... 0..1: how hard he struggles - the paws claw and kick, he curls up towards the hand, the tail bushes out */
    float hiss;                 /* 0..1: the mouth wide open, the fangs showing (a hiss or a yowl) */
    /* break dancing (the desktop's Tom): */
    float crown;                /* 0|1 with `tail`: not held by the tail but standing on the crown of his head (a headspin) - mcat.grip is the crown */
    float back;                 /* 0..1: rolled over onto his back (a backspin) - mcat.grip is the middle of his back */
    float kick;                 /* ... 0..1: the legs bicycle in the air */
    float freeze;               /* 0..1: on his head, still, one hind leg bent to the other knee (a freeze) */
};
void mcat_state(float t, struct mcat_state *out);
/* The length of Tom's whole day in seconds (he sits, stands up, walks to another place, sits, lies down, gets up, walks back ...): the pose repeats every cycle. */
float mcat_cycle(void);
/* Where his mouth is (world, metres: what he would hold there hangs from this point) and the way his head points (unit, world). */
void mcat_mouth(const struct mcat *c, float at[3], float fwd[3]);

/* Which day Tom lives: 0 = the same every time (the first cycle is a script: tests, --at), any other number = a day of its own (every cycle random). */
void mcat_set_seed(uint32_t seed);

/* Poses the cat for time `t` (seconds) with the camera at `cam`. */
void mcat_pose(struct mcat *c, float t, const float cam[3], const uint8_t *const *glyph, int nglyph, const float ldir[3], const float lcol[3], float lstr);
/* The same from a state of the caller's own (a game that moves him itself): where he is (x, z in the frame the camera is in, the floor at y = 0), the way he faces, how far
 * he stands up / lies, the stride (`walk` 0..1 and `dist` = the distance walked so far, which the paws go by), a run, a hop (`air` metres off the floor, `crouch` / `tuck` /
 * `stretch` 0..1 shape it). `t` still drives what has no state: the head's script, the blinks, the breathing, the tail. */
void mcat_pose_state(struct mcat *c, float t, const struct mcat_state *st, const float cam[3], const uint8_t *const *glyph, int nglyph, const float ldir[3], const float lcol[3], float lstr);

/* The cat along the ray from `o` in the unit direction `dn`, if it is nearer than `tmax` (metres): replaces rgb (0..255 per channel) with its colour and returns true;
 * the eyes' halo is added to rgb as well when it is in front of whatever is behind. `inv_f` = metres a pixel covers at a distance of one metre. */
bool mcat_shade(const struct mcat *c, const float o[3], const float dn[3], float tmax, float inv_f, float rgb[3]);

/* Which of him a narrow bundle of rays can meet: a bit for every part and every tube. */
struct mcat_cull { uint64_t prims; uint32_t tubes; };

/* The parts that rays from `o` within `spread` (the tangent of the half angle) of the unit direction `axis` can meet. */
void mcat_cull(const struct mcat *c, const float o[3], const float axis[3], float spread, struct mcat_cull *out);

/* mcat_shade for a ray of such a bundle (`cull` NULL: everything is looked at), which also tells how much of what rgb held before still shows
 * (`through`, 1 = all of it; NULL: not wanted). The picture is the same, it only takes less work. */
bool mcat_shade_in(const struct mcat *c, const struct mcat_cull *cull, const float o[3], const float dn[3], float tmax, float inv_f, float rgb[3], float *through);

/* mcat_shade_in that also says whether the surface the ray meets is the tail (`tail` NULL: not wanted). */
bool mcat_shade_part(const struct mcat *c, const struct mcat_cull *cull, const float o[3], const float dn[3], float tmax, float inv_f, float rgb[3], float *through, bool *tail);

/* Bounding spheres (x, y, z, radius; world, metres) that together hold everything the cat can show - its parts, the tail, the head with whiskers and the eyes' glow - for
 * a coarse screen mask: returns how many (at most `max`). */
int mcat_spheres(const struct mcat *c, float out[][4], int max);

/* How much of the floor's light is left at (x, z): the cat's shadow (it falls away from the key light), 1 = none. */
float mcat_floor_shade(const struct mcat *c, float x, float z);

#endif
