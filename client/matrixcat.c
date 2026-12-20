/* matrixcat: Tom, the cat on the floor of the Matrix room. See matrixcat.h. */
#pragma GCC optimize("O3", "fast-math")
#include "matrixcat.h"
#include "cliutil.h"

#include <math.h>
#include <string.h>

#define CELL 0.032f                     /* one letter of the fur, in the cat's own metres */
#define SHELL 0.018f                    /* how far the loose letters of the fluffy edge reach beyond the surface */
#define SEG_S 6.0f                      /* the head's script: one action every 6 seconds (a little late, a little different) */
#define WALK_SPEED 0.28f                /* metres a second */
#define RUN_SPEED 1.00f                 /* ... and when he runs */
#define LEAP_T 0.95f                    /* a leap in the middle of a run: how long it lasts, s ... */
#define LEAP_H 0.30f                    /* ... and how high it goes, metres */
#define JUMP_H 0.38f                    /* how high a hop goes, metres */
#define STRIDE 0.30f                    /* one gait cycle moves the body this far (the cat's own metres) */

enum { P_BODY, P_BELLY, P_PAW, P_TAIL, P_SKULL, P_MUZZLE, P_EAR, P_NOSE };

static float frand(uint32_t a) { return (float)(cli_hash32(a) & 0xffffu) / 65535.0f; }
static float sat(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }
static float sstep(float a, float b, float v) { float t = sat((v - a) / (b - a)); return t * t * (3.0f - 2.0f * t); }
static float mixf(float a, float b, float t) { return a + (b - a) * t; }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static void rot_y(float a, float m[9]) { float c = cosf(a), s = sinf(a); float r[9] = { c, 0, s, 0, 1, 0, -s, 0, c }; memcpy(m, r, sizeof(r)); }
static void rot_x(float a, float m[9]) { float c = cosf(a), s = sinf(a); float r[9] = { 1, 0, 0, 0, c, -s, 0, s, c }; memcpy(m, r, sizeof(r)); }
static void rot_z(float a, float m[9]) { float c = cosf(a), s = sinf(a); float r[9] = { c, -s, 0, s, c, 0, 0, 0, 1 }; memcpy(m, r, sizeof(r)); }

static void mat_mul(const float a[9], const float b[9], float out[9])
{
    float r[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            r[i * 3 + j] = a[i * 3] * b[j] + a[i * 3 + 1] * b[3 + j] + a[i * 3 + 2] * b[6 + j];
    memcpy(out, r, sizeof(r));
}

/* The body's turn (mcat.tc, ts, tp, then rc, rs): a point / a direction of the body's frame as it is after the turn, and back. */
static void tilt_pt(const struct mcat *c, const float b[3], float o[3])
{
    float y = b[1] - c->tp[1], z = b[2] - c->tp[2];
    float x = b[0] - c->tp[0], up = c->tc * y - c->ts * z;
    o[0] = c->tp[0] + c->rc * x - c->rs * up;
    o[1] = c->tp[1] + c->rs * x + c->rc * up;
    o[2] = c->tp[2] + c->ts * y + c->tc * z;
}

static void untilt(const struct mcat *c, float p[3], float d[3])
{
    float x = p[0] - c->tp[0], up = p[1] - c->tp[1], dx = d[0], du = d[1];
    p[0] = c->tp[0] + c->rc * x + c->rs * up;
    float y = -c->rs * x + c->rc * up, z = p[2] - c->tp[2], dy = -c->rs * dx + c->rc * du, dz = d[2];
    d[0] = c->rc * dx + c->rs * du;
    p[1] = c->tp[1] + c->tc * y + c->ts * z;
    p[2] = c->tp[2] - c->ts * y + c->tc * z;
    d[1] = c->tc * dy + c->ts * dz;
    d[2] = -c->ts * dy + c->tc * dz;
}

/* A point of the body's frame in the world. */
static void b2w(const struct mcat *c, const float b[3], float w[3])
{
    float t[3];
    tilt_pt(c, b, t);
    w[0] = c->pos[0] + c->scale * (t[0] * c->cy + t[2] * c->sy);
    w[1] = c->pos[1] + c->scale * t[1];
    w[2] = c->pos[2] + c->scale * (-t[0] * c->sy + t[2] * c->cy);
}

/* ... and a direction. */
static void b2w_dir(const struct mcat *c, const float b[3], float w[3])
{
    float up = c->tc * b[1] - c->ts * b[2], z = c->ts * b[1] + c->tc * b[2];
    float x = c->rc * b[0] - c->rs * up, y = c->rs * b[0] + c->rc * up;
    w[0] = x * c->cy + z * c->sy;
    w[1] = y;
    w[2] = -x * c->sy + z * c->cy;
}

/* The knee of a leg from hip to paw: two bones of 0.13, in the y-z plane, bending to +y (`up`) or -y. */
static void knee_of(const float hip[3], const float paw[3], bool up, float knee[3])
{
    float ey = paw[1] - hip[1], ez = paw[2] - hip[2], len = sqrtf(ey * ey + ez * ez), half = fminf(0.5f * len, 0.13f), bend = sqrtf(0.13f * 0.13f - half * half);
    float ny = -ez / fmaxf(len, 1e-4f), nz = ey / fmaxf(len, 1e-4f);
    if ((ny > 0.0f) != up) {
        ny = -ny;
        nz = -nz;
    }
    knee[0] = 0.5f * (hip[0] + paw[0]) + 0.02f;
    knee[1] = 0.5f * (hip[1] + paw[1]) + bend * ny;
    knee[2] = 0.5f * (hip[2] + paw[2]) + bend * nz;
}

static void add(struct mcat *c, int frame, int part, float cx, float cy, float cz, float rx, float ry, float rz)
{
    if (c->n >= MCAT_PRIMS)
        return;
    struct mcat_prim *p = &c->prim[c->n++];
    p->c[0] = cx; p->c[1] = cy; p->c[2] = cz;
    p->r[0] = rx; p->r[1] = ry; p->r[2] = rz;
    p->ir[0] = 1.0f / rx; p->ir[1] = 1.0f / ry; p->ir[2] = 1.0f / rz;
    p->irs[0] = 1.0f / (rx + SHELL); p->irs[1] = 1.0f / (ry + SHELL); p->irs[2] = 1.0f / (rz + SHELL);
    float rmin = fminf(rx, fminf(ry, rz));
    p->shell2 = (1.0f + SHELL / rmin) * (1.0f + SHELL / rmin);
    p->frame = (uint8_t)frame;
    p->part = (uint8_t)part;
}

/* ---- the body: every part in two poses (sitting, lying down), blended by `lie` -------------------------------------------------------------- */

/* The trunk in three poses: sitting, lying down, standing (walking). The legs have their own tables below. */
struct pdef {
    uint8_t part;
    bool mirror;                        /* also its mirror image (x -> -x) */
    float s[6], l[6], t[6];             /* centre and radii: sitting / lying / standing */
};

static const struct pdef body_defs[] = {
    { P_BODY, false, { 0.0f, 0.14f, -0.07f, 0.170f, 0.140f, 0.170f }, { 0.0f, 0.11f, -0.12f, 0.190f, 0.110f, 0.180f }, { 0.0f, 0.29f, -0.13f, 0.115f, 0.115f, 0.130f } },       /* haunch */
    { P_BODY, true, { 0.12f, 0.16f, -0.03f, 0.070f, 0.120f, 0.120f }, { 0.14f, 0.08f, -0.06f, 0.070f, 0.075f, 0.130f }, { 0.095f, 0.26f, -0.14f, 0.065f, 0.115f, 0.110f } }, /* thighs */
    { P_BODY, false, { 0.0f, 0.29f, 0.00f, 0.100f, 0.200f, 0.100f }, { 0.0f, 0.13f, 0.07f, 0.115f, 0.110f, 0.200f }, { 0.0f, 0.30f, 0.04f, 0.100f, 0.105f, 0.190f } },       /* torso (breathes) */
    { P_BELLY, false, { 0.0f, 0.21f, 0.075f, 0.090f, 0.130f, 0.075f }, { 0.0f, 0.11f, 0.18f, 0.100f, 0.100f, 0.090f }, { 0.0f, 0.27f, 0.17f, 0.095f, 0.115f, 0.090f } },     /* chest */
    { P_BODY, false, { 0.0f, 0.375f, 0.08f, 0.150f, 0.080f, 0.110f }, { 0.0f, 0.23f, 0.21f, 0.140f, 0.085f, 0.100f }, { 0.0f, 0.33f, 0.215f, 0.125f, 0.085f, 0.090f } },     /* the ruff */
};

/* A leg: hip, knee and paw in each pose (sitting / lying / standing), the radii of the tube (hip, knee, ankle) and of the paw's ellipsoid in each pose.
 * `rear` = a hind leg: its knee bends forwards, a front leg's elbow bends back. */
struct legdef {
    bool rear;
    float hip[3][3], knee[3][3], paw[3][3], tr[3], pr[3][3];
};

static const struct legdef k_front = { false,
    { { 0.050f, 0.250f, 0.085f }, { 0.060f, 0.120f, 0.200f }, { 0.070f, 0.275f, 0.185f } },
    { { 0.047f, 0.135f, 0.110f }, { 0.055f, 0.055f, 0.285f }, { 0.070f, 0.150f, 0.160f } },
    { { 0.047f, 0.026f, 0.165f }, { 0.050f, 0.030f, 0.345f }, { 0.070f, 0.026f, 0.195f } },
    { 0.038f, 0.030f, 0.026f },
    { { 0.036f, 0.024f, 0.052f }, { 0.038f, 0.028f, 0.050f }, { 0.036f, 0.024f, 0.048f } } };
static const struct legdef k_hind = { true,
    { { 0.115f, 0.150f, -0.055f }, { 0.140f, 0.100f, -0.080f }, { 0.090f, 0.270f, -0.130f } },
    { { 0.140f, 0.065f, 0.085f }, { 0.160f, 0.050f, 0.020f }, { 0.100f, 0.160f, -0.080f } },
    { { 0.115f, 0.030f, 0.080f }, { 0.140f, 0.030f, 0.040f }, { 0.090f, 0.026f, -0.115f } },
    { 0.060f, 0.040f, 0.028f },
    { { 0.042f, 0.030f, 0.100f }, { 0.040f, 0.030f, 0.100f }, { 0.038f, 0.026f, 0.058f } } };

/* Held by the scruff (struct mcat_state `hang`): where the neck is, where the swing turns, the dangling legs (hip, knee, paw) and the tail. */
static const float k_hang_neck[3] = { 0.0f, 0.580f, 0.120f };
#define HANG_TOP 0.640f
static const float k_hang_front[3][3] = { { 0.095f, 0.465f, 0.215f }, { 0.112f, 0.375f, 0.322f }, { 0.078f, 0.285f, 0.352f } };
static const float k_hang_hind[3][3] = { { 0.100f, 0.250f, 0.205f }, { 0.150f, 0.180f, 0.300f }, { 0.118f, 0.055f, 0.272f } };
static const float k_hang_tail[8][3] = {
    { 0.0f, 0.230f, 0.080f }, { 0.0f, 0.150f, 0.060f }, { 0.0f, 0.085f, 0.080f }, { 0.0f, 0.045f, 0.140f },
    { 0.010f, 0.030f, 0.215f }, { 0.030f, 0.035f, 0.285f }, { 0.050f, 0.060f, 0.335f }, { 0.065f, 0.105f, 0.355f } };

/* Climbing (`climb`): the legs (hip, knee, paw) against a wall in front of him, and the tail. */
static const float k_climb_front[3][3] = { { 0.085f, 0.500f, 0.170f }, { 0.100f, 0.515f, 0.285f }, { 0.075f, 0.645f, 0.335f } };
static const float k_climb_hind[3][3] = { { 0.095f, 0.190f, 0.150f }, { 0.135f, 0.215f, 0.300f }, { 0.100f, 0.085f, 0.330f } };
/* ... falling (`splay`): all four legs down and apart, the hind ones the wider so that they show from the front. */
static const float k_splay_front[3][3] = { { 0.085f, 0.260f, 0.160f }, { 0.140f, 0.150f, 0.185f }, { 0.185f, 0.030f, 0.210f } };
static const float k_splay_hind[3][3] = { { 0.110f, 0.270f, -0.130f }, { 0.255f, 0.180f, -0.110f }, { 0.345f, 0.040f, -0.095f } };
/* ... and flying at it paws first (`reach`). */
static const float k_reach_front[3][3] = { { 0.075f, 0.470f, 0.190f }, { 0.078f, 0.510f, 0.325f }, { 0.062f, 0.555f, 0.455f } };
static const float k_reach_hind[3][3] = { { 0.090f, 0.220f, 0.060f }, { 0.105f, 0.115f, -0.020f }, { 0.095f, 0.060f, -0.135f } };
/* ... in a leap (`leap`): where the paws are while pushing off, at the top, coming down and landing (the knees follow). The fore paws start folded under
 * the chest, reach forwards, then down, and meet the floor first. */
static const float k_leap_front[4][3] = { { 0.065f, 0.150f, 0.270f }, { 0.062f, 0.172f, 0.410f }, { 0.062f, 0.085f, 0.368f }, { 0.066f, 0.026f, 0.300f } };
static const float k_leap_hind[4][3] = { { 0.090f, 0.040f, -0.220f }, { 0.095f, 0.150f, -0.315f }, { 0.095f, 0.150f, -0.220f }, { 0.095f, 0.095f, -0.165f } };
static const float k_leap_at[4] = { 0.0f, 0.40f, 0.75f, 1.0f };
/* ... dancing: the neck over the hips, and the tail behind. */
static const float k_dance_neck[3] = { 0.0f, 0.548f, 0.100f };
static const float k_dance_tail[8][3] = {                        /* (the root is inside the haunch: upright, its back is at z 0.045) */
    { 0.00f, 0.230f, 0.090f }, { 0.05f, 0.145f, -0.015f }, { 0.14f, 0.105f, -0.125f }, { 0.25f, 0.120f, -0.170f },
    { 0.31f, 0.180f, -0.165f }, { 0.34f, 0.260f, -0.150f }, { 0.33f, 0.340f, -0.140f }, { 0.29f, 0.390f, -0.135f } };
/* ... in a fright (`bristle`). */
static const float k_bristle_tail[8][3] = {
    { 0.0f, 0.330f, -0.250f }, { 0.0f, 0.395f, -0.300f }, { 0.0f, 0.465f, -0.330f }, { 0.0f, 0.530f, -0.340f },
    { 0.0f, 0.585f, -0.335f }, { 0.0f, 0.630f, -0.320f }, { 0.0f, 0.655f, -0.295f }, { 0.0f, 0.665f, -0.265f } };
/* ... held by the tail (`tail`, before the body is turned head down: -z is up then, +y the way his back faces): the tail straight back from the rump to
 * the hand at point TAIL_GRIP, its end hanging over the hand. */
#define TAIL_GRIP 3
static const float k_tail_tail[8][3] = {
    { 0.0f, 0.300f, -0.250f }, { 0.0f, 0.301f, -0.300f }, { 0.0f, 0.302f, -0.350f }, { 0.0f, 0.303f, -0.400f },
    { 0.0f, 0.342f, -0.433f }, { 0.0f, 0.395f, -0.431f }, { 0.0f, 0.433f, -0.397f }, { 0.0f, 0.449f, -0.343f } };
static const float k_climb_tail[8][3] = {
    { 0.0f, 0.190f, 0.040f }, { 0.0f, 0.135f, -0.015f }, { 0.0f, 0.090f, -0.070f }, { 0.0f, 0.058f, -0.130f },
    { 0.0f, 0.045f, -0.190f }, { 0.0f, 0.050f, -0.245f }, { 0.0f, 0.075f, -0.290f }, { 0.0f, 0.115f, -0.310f } };

/* ---- Tom's day: a timeline of what he does ------------------------------------------------------------------------------------------- */

/* The day is made of CYCLES of CYCLE_LEN seconds. The first one is a script (sit, walk, hop twice, lie down); every other is made of random EPISODES (a stroll, a run,
 * hops, a long lie, a long walk) that start where the one before ended, picked by a hash of the cycle's number, so everything is deterministic from the time. He
 * moves over the floor of an AREA (in_area: 8 x 10 m of the room, which reaches 12 m back from the window) and never turns on the spot: a path leaves a place in the direction he faces
 * there and arrives in the direction he faces at the other one, so the turning is the path's, while he walks. */

enum { K_SIT, K_STAND, K_WALK, K_SITDOWN, K_LIE, K_RUN, K_JUMP };
struct pt { float x, z, yaw; };                                        /* a place on the floor and the way he faces there */
struct seg { int kind; struct pt a, b; float dur; int path; };         /* a = where it starts, b = where it ends (the same but for a walk / run), path = index into g_ptab */

#define CYCLE_LEN 360.0f
#define MAX_SEG 128
#define MAX_PATH 48
#define AREA_Z0 MCAT_AREA_Z0                /* the area, 8 x 10 m: z from here (the camera never goes further back than z = -4, so he is seldom behind it) ... */
#define AREA_Z1 MCAT_AREA_Z1                   /* ... to here (the far wall with the window is at 6) ... */
#define AREA_X MCAT_AREA_X                     /* ... and |x| up to this (the side walls are at 4, a cat is not a point) */

static const struct pt k_home = { 1.20f, 4.70f, 3.167f }, k_there = { -1.20f, 4.75f, 3.163f };      /* the first cycle's two places (facing the camera: where the paths need the least turning) */

static bool in_area(float x, float z)
{
    return z >= AREA_Z0 && z <= AREA_Z1 && fabsf(x) <= AREA_X;
}

/* The path between two places: a smooth curve that leaves the first in the direction he faces there and arrives in the direction he faces at the second (a
 * Hermite curve). u 0..1 along it. */
static void bez_point(const struct pt *a, const struct pt *b, float u, float *x, float *z, float *dx, float *dz)
{
    float ex = b->x - a->x, ez = b->z - a->z, chord = sqrtf(ex * ex + ez * ez);
    float turn = fabsf(fmodf(b->yaw - a->yaw + 9.4247780f, 6.2831853f) - 3.1415927f);        /* how far he turns on the way (the handles are those of a circular arc) */
    float m = chord / cosf(fminf(turn, 2.8f) * 0.25f);
    float t0x = sinf(a->yaw) * m, t0z = cosf(a->yaw) * m, t1x = sinf(b->yaw) * m, t1z = cosf(b->yaw) * m;
    float u2 = u * u, u3 = u2 * u;
    float h00 = 2.0f * u3 - 3.0f * u2 + 1.0f, h10 = u3 - 2.0f * u2 + u, h01 = -2.0f * u3 + 3.0f * u2, h11 = u3 - u2;
    float d00 = 6.0f * u2 - 6.0f * u, d10 = 3.0f * u2 - 4.0f * u + 1.0f, d01 = -6.0f * u2 + 6.0f * u, d11 = 3.0f * u2 - 2.0f * u;
    *x = h00 * a->x + h10 * t0x + h01 * b->x + h11 * t1x;
    *z = h00 * a->z + h10 * t0z + h01 * b->z + h11 * t1z;
    *dx = d00 * a->x + d10 * t0x + d01 * b->x + d11 * t1x;
    *dz = d00 * a->z + d10 * t0z + d01 * b->z + d11 * t1z;
}

/* How he goes along a path: the speed is cut where the path turns so that the body never turns faster than a rate (a turn is slow and smooth, the paws step
 * slower), and eased at both ends. A table by samples along the curve: the arc length, the time, the speed and the curve's parameter. */
#define PT_N 96
#define TURN_RATE 0.42f                 /* radians a second, at most (walking) */
struct pathtab { float arc, dur, s[PT_N + 1], t[PT_N + 1], v[PT_N + 1], u[PT_N + 1]; bool ok; };      /* ok: it stays (nearly) in the area and has no cusp */

static struct seg g_seg[MAX_SEG];
static int g_nseg;
static struct pathtab g_ptab[MAX_PATH];
static int g_npath;
static float g_acc;                     /* the time of the cycle being built so far */
static int g_built = -1;                /* the cycle in g_seg */
static struct pt g_end;                 /* where it ended */
static uint32_t g_seed;                 /* 0 = the first cycle is the script (tests, --at); else every day is its own, from this seed */
#define MAX_CYCLES 4096                 /* where each cycle ended (a cycle starts where the one before ended): asking for an earlier cycle again needs no rebuild from 0 */
static struct pt g_ends[MAX_CYCLES];
static int g_known = -1;                /* g_ends[0 .. g_known] are valid */

void mcat_set_seed(uint32_t seed)
{
    if (seed != g_seed) {
        g_seed = seed;
        g_built = -1;
        g_known = -1;
    }
}

static void path_build(struct pathtab *pt, const struct pt *a, const struct pt *b, int run)
{
    float psi[PT_N + 1], x, z, dx, dz, px = 0, pz = 0;
    float vmax = run ? RUN_SPEED : WALK_SPEED, rate = run ? 0.85f : TURN_RATE, vmin = run ? 0.06f : 0.04f;
    pt->ok = true;
    for (int i = 0; i <= PT_N; i++) {
        pt->u[i] = (float)i / (float)PT_N;
        bez_point(a, b, pt->u[i], &x, &z, &dx, &dz);
        psi[i] = atan2f(dx, dz);
        if (z < AREA_Z0 - 0.15f || z > AREA_Z1 + 0.35f || fabsf(x) > AREA_X + 0.2f)
            pt->ok = false;
        if (i && fabsf(fmodf(psi[i] - psi[i - 1] + 9.4247780f, 6.2831853f) - 3.1415927f) > 0.3f)
            pt->ok = false;
        pt->s[i] = i ? pt->s[i - 1] + sqrtf((x - px) * (x - px) + (z - pz) * (z - pz)) : 0.0f;
        px = x;
        pz = z;
    }
    pt->arc = pt->s[PT_N];
    for (int i = 0; i <= PT_N; i++) {
        int i0 = i > 1 ? i - 2 : 0, i1 = i < PT_N - 1 ? i + 2 : PT_N;               /* the turn rate over a few samples */
        float d = psi[i1] - psi[i0];
        d = fmodf(d + 3.0f * 3.14159265f, 2.0f * 3.14159265f) - 3.14159265f;
        float kappa = fabsf(d) / fmaxf(pt->s[i1] - pt->s[i0], 1e-4f);
        if (kappa > 6.0f)                                               /* (a turn tighter than about 17 cm: he would spin on the spot) */
            pt->ok = false;
        float v = clampf(rate / fmaxf(kappa, 1e-3f), vmin, vmax), f = pt->s[i] / fmaxf(pt->arc, 1e-4f);
        v *= 0.3f + 0.7f * sstep(0.0f, 0.12f, f) * sstep(0.0f, 0.12f, 1.0f - f);       /* slow at the ends */
        pt->v[i] = fmaxf(v, 0.04f);
    }
    pt->t[0] = 0.0f;
    for (int i = 1; i <= PT_N; i++)
        pt->t[i] = pt->t[i - 1] + (pt->s[i] - pt->s[i - 1]) / (0.5f * (pt->v[i - 1] + pt->v[i]));
    pt->dur = pt->t[PT_N];
    if (pt->dur > (run ? 16.0f : 48.0f))                                 /* (a path that takes too long is a bad one: it winds) */
        pt->ok = false;
}

/* Where he is `tau` seconds into a walk: the arc walked, the curve's parameter and the speed. */
static void path_at(const struct pathtab *pt, float tau, float *arc, float *u, float *speed)
{
    int i = 0;
    while (i < PT_N - 1 && pt->t[i + 1] <= tau)
        i++;
    float span = pt->t[i + 1] - pt->t[i], f = span > 1e-6f ? sat((tau - pt->t[i]) / span) : 0.0f;
    *arc = mixf(pt->s[i], pt->s[i + 1], f);
    *u = mixf(pt->u[i], pt->u[i + 1], f);
    *speed = mixf(pt->v[i], pt->v[i + 1], f);
}

static void put(int kind, struct pt a, struct pt b, float dur, int path)
{
    if (g_nseg < MAX_SEG) {
        g_seg[g_nseg++] = (struct seg){ kind, a, b, dur, path };
        g_acc += dur;
    }
}

/* A place to go to from P: the best of a few random ones within `maxturn` radians of the way he faces, inside the area, `dmin`..`dmax` metres away, a little
 * preferring the middle of the area and the ones that need less turning. He arrives turned twice as far as the place lies from his heading (an arc: a path that leaves in the direction he faces and
 * arrives so needs no turn on the spot; with a big `maxturn` it is a U-turn, for when a wall is ahead). */
static bool pick_target(struct pt P, float dmin, float dmax, float maxturn, uint32_t h, struct pt *Q)
{
    float best = -1e9f;
    bool ok = false;
    for (int i = 0; i < 96; i++) {
        uint32_t k = h * 977u + (uint32_t)i * 131u;
        float dl = (frand(k + 1u) - 0.5f) * 2.0f * maxturn, d = mixf(dmin, dmax, frand(k + 2u)), ang = P.yaw + dl;
        float x = P.x + d * sinf(ang), z = P.z + d * cosf(ang);
        if (!in_area(x, z))
            continue;
        float yaw_in = P.yaw + 2.0f * dl;
        if (!in_area(x + 1.0f * sinf(yaw_in), z + 1.0f * cosf(yaw_in)))        /* never end up facing a wall: he could not go on without turning on the spot */
            continue;
        float score = frand(k + 3u) - 0.30f * hypotf(x * 0.5f, (z - 2.5f) * 0.5f) - 0.25f * fabsf(dl);     /* (a little for the middle: the whole floor is his) */
        if (score > best) {
            best = score;
            *Q = (struct pt){ x, z, fmodf(P.yaw + 2.0f * dl + (frand(k + 4u) - 0.5f) * 0.4f + 9.4247780f, 6.2831853f) - 3.1415927f };
            ok = true;
        }
    }
    return ok;
}

/* One episode of the day, from where he sits (`cur`) to where he sits at its end. `remaining` = the time left of the cycle (a long one is not started when it would not fit). */
static void episode(uint32_t h, float remaining, struct pt *cur)
{
    struct pt P = *cur, Q = P;
    int r = (int)(h % 100u), kind = r < 30 ? 0 : r < 50 ? 1 : r < 70 ? 2 : r < 85 ? 3 : 4;      /* stroll, run, hops, a lie, a long walk */
    float sit = 6.0f + 16.0f * frand(h + 7u);
    if (remaining < 100.0f && kind == 3)
        kind = 2;
    if (remaining < 60.0f && (kind == 1 || kind == 4))
        kind = 0;
    int idx = -1;
    if (kind == 0 || kind == 1 || kind == 4) {
        for (int att = 0; att < 8 && idx < 0; att++) {                  /* try some places until the path to one is a good one */
            uint32_t ha = h + (uint32_t)att * 7919u;
            int want_run = kind == 1 && att < 4;
            for (int mode = 0; mode < 3 && idx < 0; mode++) {           /* what was asked for, then a shorter way, then a wide turn (a wall is ahead) */
                int run = want_run && mode == 0;
                bool ok;
                if (mode == 0)
                    ok = pick_target(P, run ? 1.6f : kind == 4 && att < 4 ? 2.6f : 0.9f, run ? 6.0f : kind == 4 && att < 4 ? 7.0f : 2.2f, run ? 1.3f : 0.8f, ha, &Q);
                else if (mode == 1)
                    ok = pick_target(P, 0.9f, 2.2f, 0.8f, ha + 5u, &Q);
                else
                    ok = pick_target(P, 0.5f, 1.8f, att < 4 ? 1.1f : 1.35f, ha + 9u, &Q);
                if (!ok || g_npath >= MAX_PATH)
                    continue;
                if (hypotf(Q.x - P.x, Q.z - P.z) < 1.5f)                 /* (too short a way for a run) */
                    run = 0;
                path_build(&g_ptab[g_npath], &P, &Q, run);
                if (g_ptab[g_npath].ok) {
                    idx = g_npath++;
                    kind = run ? 1 : 0;
                }
            }
        }
        if (idx < 0)
            kind = 2;
    }
    if (kind == 3) {                                                    /* lies down for a while */
        put(K_SIT, P, P, 3.0f, -1);
        put(K_LIE, P, P, 32.0f + 38.0f * frand(h + 2u), -1);
        put(K_SIT, P, P, 4.0f + 8.0f * frand(h + 3u), -1);
    } else if (kind == 2) {                                             /* stands up and hops on the spot, once to three times */
        put(K_STAND, P, P, 2.5f, -1);
        for (int i = 0, n = 1 + (int)(cli_hash32(h + 11u) % 3u); i < n; i++)
            put(K_JUMP, P, P, 1.6f, -1);
        put(K_SITDOWN, P, P, 3.0f, -1);
        put(K_SIT, P, P, sit, -1);
    } else {                                                            /* walks (kind 0, 4) or runs (1) to Q and sits there */
        int run = kind == 1;
        put(K_STAND, P, P, run ? 3.0f : 4.0f, -1);
        put(run ? K_RUN : K_WALK, P, Q, g_ptab[idx].dur, idx);
        put(K_SITDOWN, Q, Q, run ? 3.0f : 4.0f, -1);
        put(K_SIT, Q, Q, sit, -1);
        *cur = Q;
    }
}

/* Builds cycle `c` (it starts where the one before ended, `g_end`). */
static void build_cycle(int c)
{
    g_nseg = 0;
    g_npath = 0;
    g_acc = 0.0f;
    struct pt cur = g_end;
    if (c == 0 && g_seed != 0) {                                        /* a day of its own: he starts somewhere in the area, sitting, and gets up after a while */
        uint32_t h = cli_hash32(g_seed * 2246822519u + 5u);
        cur = k_home;
        for (uint32_t k = 0; k < 40; k++) {                             /* (facing into the area, with room to walk: not a wall) */
            float z = -4.3f + 9.0f * frand(h + k * 11u + 1u), lim = 3.5f, x = (frand(h + k * 11u + 2u) * 2.0f - 1.0f) * lim;
            float yaw = frand(h + k * 11u + 3u) * 6.2831853f - 3.1415927f;
            if (in_area(x + 1.0f * sinf(yaw), z + 1.0f * cosf(yaw))) {
                cur = (struct pt){ x, z, yaw };
                break;
            }
        }
        put(K_SIT, cur, cur, 4.0f + 14.0f * frand(h + 4u), -1);
    } else if (c == 0) {                                                /* the script: sit, walk to the other place, hop twice, lie down for a minute */
        cur = k_home;
        path_build(&g_ptab[g_npath], &k_home, &k_there, 0);
        put(K_SIT, k_home, k_home, 55.0f, -1);
        put(K_STAND, k_home, k_home, 4.0f, -1);
        put(K_WALK, k_home, k_there, g_ptab[g_npath].dur, g_npath);
        g_npath++;
        cur = k_there;
        put(K_SITDOWN, cur, cur, 4.0f, -1);
        put(K_SIT, cur, cur, 18.0f, -1);
        put(K_STAND, cur, cur, 2.5f, -1);
        put(K_JUMP, cur, cur, 1.6f, -1);
        put(K_JUMP, cur, cur, 1.6f, -1);
        put(K_SITDOWN, cur, cur, 3.0f, -1);
        put(K_SIT, cur, cur, 8.0f, -1);
        put(K_LIE, cur, cur, 60.0f, -1);
        put(K_SIT, cur, cur, 10.0f, -1);
    }
    for (int ep = 0; ep < 200; ep++) {
        float remaining = CYCLE_LEN - g_acc;
        if (remaining < 30.0f || g_nseg > MAX_SEG - 8)
            break;
        int n0 = g_nseg, p0 = g_npath;
        float a0 = g_acc;
        struct pt c0 = cur;
        episode(cli_hash32((uint32_t)c * 2654435761u + (uint32_t)ep * 40503u + 99u + g_seed * 0x9e3779b9u), remaining, &cur);
        if (g_acc > CYCLE_LEN) {                                        /* does not fit: undo it, and a short one at the end instead */
            g_nseg = n0; g_npath = p0; g_acc = a0; cur = c0;
            break;
        }
    }
    if (g_acc < CYCLE_LEN)
        put(K_SIT, cur, cur, CYCLE_LEN - g_acc, -1);
    g_end = cur;
    g_built = c;
    if (c < MAX_CYCLES) {
        g_ends[c] = cur;
        if (c == g_known + 1)
            g_known = c;
    }
}

static void ensure_cycle(int c)
{
    if (c == g_built)
        return;
    if (c < MAX_CYCLES && c <= g_known + 1) {                           /* the start of this cycle is known: build just it (the turtle asks for a time a little ahead of the cat's) */
        g_end = c == 0 ? k_home : g_ends[c - 1];
        build_cycle(c);
        return;
    }
    if (c < g_built || g_built < 0) {
        g_end = k_home;
        g_built = -1;
        g_known = -1;
    }
    for (int k = g_built + 1; k <= c; k++)
        build_cycle(k);
}

float mcat_cycle(void)
{
    return CYCLE_LEN;
}

static struct mcat_state state_at(float t)
{
    int c = (int)floorf(t / CYCLE_LEN);
    if (c < 0)
        c = 0;
    ensure_cycle(c);
    float f = t - (float)c * CYCLE_LEN, acc = 0.0f;
    if (f < 0.0f)
        f = 0.0f;
    int i = 0;
    while (i < g_nseg - 1 && f >= acc + g_seg[i].dur) {
        acc += g_seg[i].dur;
        i++;
    }
    const struct seg *sg = &g_seg[i];
    float tau = f - acc, u = sat(tau / sg->dur);
    struct mcat_state st = { .x = sg->b.x, .z = sg->b.z, .yaw = sg->b.yaw };
    float x, z, dx, dz;
    switch (sg->kind) {
    case K_SIT:
        st.x = sg->a.x; st.z = sg->a.z; st.yaw = sg->a.yaw;
        break;
    case K_LIE:
        st.x = sg->a.x; st.z = sg->a.z; st.yaw = sg->a.yaw;
        st.lie = sstep(0.0f, 6.0f, tau) * (1.0f - sstep(sg->dur - 6.0f, sg->dur, tau));
        break;
    case K_STAND:                                                       /* up, where he is, facing where he faced (the path begins that way) */
        st.x = sg->a.x; st.z = sg->a.z; st.yaw = sg->a.yaw;
        st.stand = sstep(0.0f, 0.8f, u);
        break;
    case K_WALK: case K_RUN: {
        float arc, uu, speed;
        int run = sg->kind == K_RUN;
        path_at(&g_ptab[sg->path], tau, &arc, &uu, &speed);
        bez_point(&sg->a, &sg->b, uu, &x, &z, &dx, &dz);
        st.x = x; st.z = z; st.yaw = atan2f(dx, dz);
        st.stand = 1.0f;
        st.dist = arc;
        st.walk = sat(speed / 0.06f);
        st.run = run ? 1.0f : 0.0f;
        if (run) {                                                      /* in the middle of a run he leaps: up and over, legs stretched out fore and aft */
            float s = sat((tau - 0.45f * sg->dur) / LEAP_T);
            if (s > 0.0f && s < 1.0f) {
                float k = sinf(3.14159265f * s);
                st.air = LEAP_H * 4.0f * s * (1.0f - s);
                st.stretch = k;
                st.walk *= 1.0f - 0.8f * k;                             /* (the paws stop their gait in the air) */
            }
        }
        break;
    }
    case K_JUMP: {                                                      /* a hop on the spot: crouch, spring, fly, land (a crouch again) */
        st.x = sg->a.x; st.z = sg->a.z; st.yaw = sg->a.yaw;
        st.stand = 1.0f;
        float s = sat((u - 0.30f) / 0.50f);
        st.crouch = sstep(0.0f, 0.28f, u) * (1.0f - sstep(0.28f, 0.34f, u)) + 0.8f * sinf(3.14159265f * sat((u - 0.78f) / 0.22f));
        if (u > 0.30f && u < 0.80f) {
            st.air = JUMP_H * 4.0f * s * (1.0f - s);
            st.tuck = sinf(3.14159265f * s);
            st.stretch = fabsf(cosf(3.14159265f * s));
        }
        break;
    }
    case K_SITDOWN:                                                     /* down where he arrived (the path ended facing that way) */
        st.stand = 1.0f - sstep(0.2f, 1.0f, u);
        break;
    }
    return st;
}

/* ---- the head's script ---------------------------------------------------------------------------------------------------- */

struct hang { float yaw, pitch, roll; };

/* Where the head points in segment k: 0 and 1 ahead (a little off), 2 left, 3 right, 4..6 at the camera (`cam_yaw` / `cam_pitch` = the way to it, from the neck), 7 down. */
static struct hang target(uint32_t k, float cam_yaw, float cam_pitch)
{
    uint32_t h = cli_hash32(k * 2654435761u + 11u);
    float mag = 0.55f + 0.5f * (float)((h >> 8) % 100) / 100.0f, side = (h & 0x10000u) ? 1.0f : -1.0f;
    struct hang a = { 0, 0, 0 };
    switch (h % 8) {
    case 2: a.yaw = mag; a.pitch = 0.04f; break;
    case 3: a.yaw = -mag; a.pitch = 0.04f; break;
    case 4: case 5: case 6:
        a.yaw = clampf(cam_yaw, -1.25f, 1.25f);
        a.pitch = clampf(cam_pitch, -0.5f, 0.6f);
        a.roll = 0.09f * side;                                           /* (the head tilts, curious) */
        break;
    case 7: a.pitch = 0.5f; a.yaw = 0.15f * side; break;
    default: a.yaw = 0.12f * side * (0.4f + 0.6f * (float)((h >> 4) & 7) / 7.0f); break;
    }
    return a;
}

static struct hang head_at(float t, float cam_yaw, float cam_pitch)
{
    int k = (int)floorf(t / SEG_S);
    float ts = (float)k * SEG_S + frand((uint32_t)k * 7u + 3u) * 1.6f, dur = 0.7f + frand((uint32_t)k * 5u + 1u) * 0.6f;
    float s = sstep(0.0f, 1.0f, (t - ts) / dur);
    struct hang cur = target((uint32_t)k, cam_yaw, cam_pitch), prev = k > 0 ? target((uint32_t)k - 1, cam_yaw, cam_pitch) : (struct hang){ 0, 0, 0 };
    return (struct hang){ mixf(prev.yaw, cur.yaw, s), mixf(prev.pitch, cur.pitch, s), mixf(prev.roll, cur.roll, s) };
}

void mcat_state(float t, struct mcat_state *out)
{
    *out = state_at(t);
}

/* An ear's flick: 0 most of the time, a quick 0..1..0 every few seconds. */
static float ear_flick(float t, float period, float phase)
{
    float f = fmodf(t + phase, period);
    return f < 0.28f ? sinf(3.14159265f * f / 0.28f) : 0.0f;
}

/* ---- the pose --------------------------------------------------------------------------------------------------------------- */

void mcat_pose(struct mcat *c, float t, const float cam[3], const uint8_t *const *glyph, int nglyph, const float ldir[3], const float lcol[3], float lstr)
{
    struct mcat_state st = state_at(t);
    mcat_pose_state(c, t, &st, cam, glyph, nglyph, ldir, lcol, lstr);
}

void mcat_pose_state(struct mcat *c, float t, const struct mcat_state *stp, const float cam[3], const uint8_t *const *glyph, int nglyph, const float ldir[3], const float lcol[3], float lstr)
{
    c->enabled = true;
    c->att_k = 0.018f;
    c->t = t;
    c->pos[0] = 0.55f; c->pos[1] = 0.0f; c->pos[2] = 4.85f;
    c->yaw = 3.14159265f + 0.35f;                                        /* sits facing the room, a little towards the left */
    c->scale = 1.25f;
    c->cy = cosf(c->yaw);
    c->sy = sinf(c->yaw);
    struct mcat_state st = *stp;
    float run = st.run, stride = STRIDE * (1.0f + 0.78f * run);                          /* a run has longer strides */
    float flight = 0.05f * run * st.walk * fmaxf(0.0f, sinf(6.2831853f * 2.0f * (st.dist / (stride * c->scale)) + 1.0f));   /* (a trot leaves the ground twice a stride) */
    c->air = st.air + flight;
    c->pos[0] = st.x; c->pos[1] = c->air; c->pos[2] = st.z;
    c->yaw = st.yaw;
    c->cy = cosf(c->yaw);
    c->sy = sinf(c->yaw);
    c->lie = st.lie;
    c->stand = st.stand;
    c->walk = st.walk;
    float lie = c->lie, stand = c->stand, phase = st.dist / (stride * c->scale);         /* the gait goes by the distance walked, so the paws do not slide */
    c->tc = c->rc = 1.0f;
    c->ts = c->rs = 0.0f;
    c->tp[0] = c->tp[1] = c->tp[2] = 0.0f;
    /* held by the tail: how much, how hard he fights, and how far he curls up towards the hand (in bursts) */
    float tailh = sat(st.tail), fight = sat(st.fight) * tailh, curl = fight * (0.55f + 0.45f * sinf(t * 3.7f));
    bool crown = st.crown > 0.5f && tailh > 0.0f;                        /* on his head instead (break dancing) */
    float onback = crown ? 0.0f : sat(st.back), kick = sat(st.kick) * onback, frz = crown ? sat(st.freeze) : 0.0f;
    float bob = (0.011f + 0.012f * run) * sinf(6.2831853f * 2.0f * phase) * st.walk * stand - 0.075f * st.crouch;      /* the body rises and falls twice a stride (and sinks to spring) */
    c->neck[0] = 0.0f;
    c->neck[1] = mixf(mixf(0.40f, 0.20f, lie), 0.355f + bob, stand);
    c->neck[2] = mixf(mixf(0.04f, 0.215f, lie), 0.255f, stand);
    float bow = st.bow * stand, nap = st.sleep * lie, wash = fabsf(st.wash) * (1.0f - stand) * (1.0f - lie), washm = st.wash < 0.0f ? -1.0f : 1.0f;
    float lick = sinf(t * 15.0f) * wash;
    float eat = sat(st.eat) * stand, munch = sinf(t * 8.0f) * eat;
    c->neck[1] += -0.175f * eat + 0.008f * munch;
    c->neck[2] += 0.060f * eat;
    c->neck[1] += -0.135f * bow - 0.065f * nap - 0.020f * wash;
    c->neck[2] += 0.030f * bow + 0.020f * nap + 0.045f * wash;
    /* held by the scruff: the neck is high up; (ox, oz) per metre below the scruff is the swing, to the viewer's right, in the body's frame */
    float hang = sat(st.hang), sox = st.swing * c->cy * hang, soz = st.swing * c->sy * hang;
    float stroll = sat(st.stroll);
    if (stroll > 0.0f) {                                                 /* (walking upright is the dancing pose, with a step for a beat) */
        st.dance = fmaxf(st.dance, stroll);
        st.nod_beat = mixf(st.nod_beat, st.dist / 0.13f, stroll);
        st.dance_move *= 1.0f - stroll;
    }
    float climb = sat(st.climb), dance = sat(st.dance), upright = fmaxf(fmaxf(hang, climb), dance);      /* climbing and dancing, the body is upright too */
    float cstep = 6.2831853f * st.climb_step;
    const float *up_neck = dance > fmaxf(hang, climb) ? k_dance_neck : k_hang_neck;
    /* dancing: `side` swings from one beat to the next, `dip` is down on every beat */
    float db = 3.14159265f * st.nod_beat, side = sinf(db), dip = side * side;
    float move = st.dance_move - 4.0f * floorf(st.dance_move / 4.0f), mw[4];
    for (int i = 0; i < 4; i++) {
        float d = fabsf(move - (float)i);
        mw[i] = fmaxf(1.0f - fminf(d, 4.0f - d), 0.0f);
    }
    for (int k = 0; k < 3; k++)
        c->neck[k] = mixf(c->neck[k], up_neck[k], upright);
    c->neck[0] += dance * 0.030f * side * (1.0f - 0.8f * stroll);
    c->neck[1] -= dance * 0.032f * dip * (1.0f - 0.7f * stroll);
    c->neck[1] -= 0.085f * curl;                                         /* (by the tail: the front curls up, towards the belly) */
    c->neck[2] -= 0.050f * curl;
    c->neck[1] -= 0.170f * onback;                                       /* (on his back: the head is lifted off the floor, the chin to his chest - not lying on the nape) */
    c->neck[2] -= 0.040f * onback;
    c->glyph = glyph;
    c->nglyph = nglyph;
    memcpy(c->ldir, ldir, sizeof(c->ldir));
    memcpy(c->lcol, lcol, sizeof(c->lcol));
    c->lstr = lstr;
    c->sh_w = 0.23f; c->sh_l = 0.28f; c->sh_h = mixf(0.55f, 0.28f, c->lie) * c->scale + c->air;

    float wx = cam[0] - c->pos[0], wy = cam[1] - c->pos[1], wz = cam[2] - c->pos[2], inv = 1.0f / c->scale;       /* the camera as the body sees it */
    float bx = (wx * c->cy - wz * c->sy) * inv, by = wy * inv, bz = (wx * c->sy + wz * c->cy) * inv;
    float vx = bx - c->neck[0], vy = by - (c->neck[1] + 0.10f), vz = bz - c->neck[2];
    float cam_yaw = atan2f(vx, vz), cam_pitch = -atan2f(vy, sqrtf(vx * vx + vz * vz));

    struct hang h = head_at(t, cam_yaw, cam_pitch);
    h.yaw += 0.03f * sinf(t * 0.7f);                                     /* it is never quite still */
    h.pitch += 0.02f * sinf(t * 0.9f + 1.0f) + 0.10f * lie - 0.25f * st.tuck + 0.10f * st.crouch + 0.025f * sinf(6.2831853f * 2.0f * phase) * st.walk * stand;   /* (lying, the head rests lower; walking, it bobs) */
    if (nap > 0.0f) {                                                    /* asleep: the head down and to a side, still */
        h.yaw = mixf(h.yaw, 0.35f, nap);
        h.pitch = mixf(h.pitch, 0.42f, nap);
        h.roll = mixf(h.roll, 0.22f, nap);
    }
    if (wash > 0.0f) {                                                   /* washing: the head down to the paw, nodding with the licks */
        h.yaw = mixf(h.yaw, 0.22f * washm, wash);
        h.pitch = mixf(h.pitch, 0.48f, wash) + 0.09f * lick;
        h.roll = mixf(h.roll, -0.20f * washm, wash);
    }
    if (eat > 0.0f) {                                                    /* eating: the nose down in it */
        h.yaw = mixf(h.yaw, 0.0f, eat);
        h.pitch = mixf(h.pitch, 1.02f, eat) + 0.07f * munch;
        h.roll = mixf(h.roll, 0.0f, eat);
    }
    h.pitch -= 0.22f * bow;                                              /* (stretching, he looks ahead) */
    h.pitch += 0.16f * hang;                                             /* (held up, the chin goes down) */
    h.pitch = mixf(h.pitch, -0.42f + 0.05f * sinf(cstep), climb);        /* climbing, he looks where he is going */
    h.yaw = mixf(h.yaw, 0.35f * h.yaw, climb);
    float gaze = sat(st.gaze), purr = sat(st.purr);
    h.yaw = mixf(h.yaw, st.gaze_yaw, gaze);
    h.pitch = mixf(h.pitch, st.gaze_pitch, gaze);
    if (purr > 0.0f) {                                                   /* stroked: chin up, the head rolling into the hand */
        h.pitch = mixf(h.pitch, h.pitch - 0.16f, purr);
        h.roll = mixf(h.roll, 0.26f * sinf(t * 2.3f), purr);
        h.yaw += 0.14f * sinf(t * 2.3f) * purr;
    }
    if (dance > 0.0f) {                                                  /* dancing: his face to the front, the head with the beat */
        h.yaw = mixf(h.yaw, 0.22f * side * (mw[0] + mw[3]) + 0.35f * side * mw[1], dance);
        h.pitch = mixf(h.pitch, 0.05f + 0.20f * dip - 0.12f * mw[1], dance);
        h.roll = mixf(h.roll, (0.24f * side - 0.20f * side * mw[2]) * (1.0f - stroll), dance);
        h.yaw *= 1.0f - stroll;
        h.pitch = mixf(h.pitch, 0.04f, stroll);
    }
    if (crown) {                                                         /* on his head: the crown down to the floor, the face out */
        h.pitch = mixf(h.pitch, 1.45f, tailh);
        h.yaw = mixf(h.yaw, 0.0f, tailh);
        h.roll = mixf(h.roll, 0.0f, tailh);
    } else if (tailh > 0.0f) {                                           /* by the tail: the head bent up and round, looking for the hand, thrashing */
        h.pitch = mixf(h.pitch, 1.20f + 0.60f * curl, tailh);
        h.yaw = mixf(h.yaw, 0.50f * sinf(t * 2.6f) * fight + 0.18f * sinf(t * 0.9f), tailh);
        h.roll = mixf(h.roll, 0.35f * sinf(t * 3.1f + 0.7f) * fight, tailh);
    }
    if (onback > 0.0f) {                                                 /* on his back: the chin tucked in */
        h.pitch = mixf(h.pitch, 0.55f, onback);
        h.yaw = mixf(h.yaw, 0.0f, onback);
    }
    float nod = sat(st.nod), beat = 3.14159265f * st.nod_beat;
    if (nod > 0.0f) {                                                    /* to the music: a dip on every beat, swaying from one to the other */
        float dip = sinf(beat) * sinf(beat);
        h.pitch += nod * (0.26f * dip - 0.07f);
        h.roll += nod * 0.19f * sinf(beat);
        h.yaw += nod * 0.12f * sinf(beat);
        c->neck[0] += nod * 0.014f * sinf(beat);
        c->neck[1] -= nod * 0.014f * dip;
    }
    c->head_yaw = h.yaw;
    c->head_pitch = h.pitch;
    float ry[9], rx[9], rz[9];
    rot_y(h.yaw, ry);
    rot_x(h.pitch, rx);
    rot_z(h.roll, rz);
    mat_mul(ry, rx, c->rh);
    mat_mul(c->rh, rz, c->rh);

    float tb = fmodf(t + 1.3f, 4.6f);                                    /* a blink every few seconds */
    c->eye_open = tb < 0.18f ? 1.0f - 0.92f * sinf(3.14159265f * tb / 0.18f) : 1.0f;
    c->eye_open = mixf(c->eye_open, 0.08f, fmaxf(nap, 0.75f * wash));
    c->eye_open = mixf(c->eye_open, 0.06f, purr);                        /* (stroked, they shut) */
    c->eye_open = mixf(c->eye_open, 0.55f * c->eye_open, hang);          /* ... and he puts up with it, eyes half shut */
    c->eye_open = mixf(c->eye_open, 0.25f, dance * mw[1]);              /* (carried away) */
    float bristle = sat(st.bristle) * stand;
    c->eye_open = mixf(c->eye_open, 1.0f, bristle);                      /* (a fright: wide open) */
    c->eye_open = mixf(c->eye_open, 1.0f, tailh);                        /* (by the tail: wide open, and angry) */
    c->mouth = sat(st.hiss);

    /* the body */
    c->n = 0;
    float br = 1.0f + mixf(0.016f * sinf(t * 6.2831853f / 3.4f), 0.030f * sinf(t * 6.2831853f / 4.8f), nap);     /* breathing (deeper and slower asleep) */
    br += 0.007f * sinf(t * 41.0f) * purr;                               /* (the purr is felt) */
    for (size_t i = 0; i < sizeof(body_defs) / sizeof(body_defs[0]); i++) {
        const struct pdef *d = &body_defs[i];
        float v[6];
        for (int k = 0; k < 6; k++)
            v[k] = mixf(mixf(d->s[k], d->l[k], lie), d->t[k], stand);
        v[1] += bob;
        float fore = sat((v[2] + 0.13f) / 0.34f);                        /* how far to the front this part is */
        v[1] += bow * (0.025f * (1.0f - fore) - 0.135f * fore);
        v[1] -= 0.065f * eat * fore;
        float middle = (v[2] - 0.01f) / 0.23f;                           /* (a fright: the back goes up in an arch) */
        v[1] += bristle * 0.095f * fmaxf(1.0f - middle * middle, 0.0f);
        v[3] *= i == 4 ? 1.24f : 1.14f;                                          /* a stout, long-haired cat: the trunk is wider (the ruff most) ... */
        v[4] *= i == 4 ? 1.12f : 1.07f;
        v[5] *= 1.07f;
        if (i == 2) {
            v[3] *= br;
            v[5] *= br;
        }
        if (upright > 0.0f) {                                            /* the trunk of the standing cat turned upright round the neck */
            float slim = hang >= climb ? 1.0f : 0.0f;                    /* (hanging, gravity pulls him long and thin) */
            float up = up_neck[1] + mixf(dance > climb ? 0.76f : 0.92f, 0.82f, slim) * (v[2] - 0.255f), out = up_neck[2] - (v[1] - 0.355f), rx = v[3], ry = v[4], rz = v[5];
            v[1] = mixf(v[1], up, upright);
            v[2] = mixf(v[2], out, upright);
            float lean = dance > fmaxf(hang, climb) ? 0.86f : 1.0f;            /* (up and dancing he draws himself up, slimmer) */
            v[3] = mixf(rx, rx * mixf(0.94f, d->mirror ? 0.80f : 0.84f, slim) * lean, upright);
            v[4] = mixf(ry, rz * 0.88f, upright);
            v[5] = mixf(rz, ry * mixf(0.88f, 0.78f, slim), upright);
        }
        if (curl > 0.0f) {                                               /* by the tail: the front half curls up */
            float fore = sat((v[2] + 0.13f) / 0.34f);
            v[1] -= 0.090f * curl * fore * fore;
            v[2] -= 0.050f * curl * fore * fore;
        }
        float ox = sox * (HANG_TOP - v[1]), oz = soz * (HANG_TOP - v[1]);
        if (dance > 0.0f) {                                              /* the hips one way, the shoulders the other; down on the beat */
            ox += dance * side * (0.065f - 0.20f * sat((v[1] - 0.16f) / 0.40f) * 0.42f) * (1.0f - 0.8f * stroll);
            v[1] -= dance * 0.030f * dip * (1.0f - 0.7f * stroll);
        }
        add(c, 0, d->part, v[0] + ox, v[1], v[2] + oz, v[3], v[4], v[5]);
        if (d->mirror)
            add(c, 0, d->part, -v[0] + ox, v[1], v[2] + oz, v[3], v[4], v[5]);
    }
    if (eat > 0.15f)                                                     /* eating, the head is far down and in front of the chest: the neck between them */
        for (int k = 0; k < 3; k++) {
            float f = (float)(k + 1) / 3.0f, r = mixf(0.098f, 0.080f, f) * mixf(0.55f, 1.0f, eat);
            add(c, 0, P_BODY, 0.0f, mixf(0.300f + bob - 0.065f * eat, c->neck[1] + 0.035f, f), mixf(0.175f, c->neck[2] + 0.030f, f), r * 1.05f, r, r);
        }
    if (hang > 0.5f)                                                     /* the pinch of loose skin he hangs by */
        add(c, 0, P_BODY, 0.0f, HANG_TOP - 0.018f, k_hang_neck[2] - 0.072f, 0.044f, 0.066f, 0.046f);
    /* the legs: each a tube hip - knee - ankle, with a paw and two toes; standing, the paws follow the gait (diagonal pairs together) and the knee is
     * found from the hip and the paw (two equal bones, bending back for a front leg and forward for a hind one) */
    for (int leg = 0; leg < 4; leg++) {
        const struct legdef *d = leg < 2 ? &k_front : &k_hind;
        float m = (leg & 1) ? -1.0f : 1.0f, hip[3], knee[3], paw[3], pr[3];
        float u = fmodf(phase + ((leg == 1 || leg == 2) ? 0.5f : 0.0f), 1.0f), dz = 0.0f, dy = 0.0f, amp = (0.09f + 0.07f * run) * st.walk;
        if (u < 0.6f) {                                                  /* stance: the paw goes back as fast as the body goes forward */
            dz = amp * (1.0f - 2.0f * u / 0.6f);
        } else {                                                         /* swing: up and forward */
            float v = (u - 0.6f) / 0.4f;
            dz = amp * (-1.0f + 2.0f * sstep(0.0f, 1.0f, v));
            dy = (0.05f + 0.04f * run) * st.walk * sinf(3.14159265f * v);
        }
        for (int k = 0; k < 3; k++) {
            hip[k] = mixf(mixf(d->hip[0][k], d->hip[1][k], lie), d->hip[2][k], stand);
            paw[k] = mixf(mixf(d->paw[0][k], d->paw[1][k], lie), d->paw[2][k], stand);
            pr[k] = mixf(mixf(d->pr[0][k], d->pr[1][k], lie), d->pr[2][k], stand);
        }
        hip[1] += bob * stand + (d->rear ? 0.025f : -0.130f) * bow + (d->rear ? 0.0f : -0.060f) * eat;
        dz += (d->rear ? -0.09f : 0.11f) * st.stretch;                    /* a hop: the legs reach out while he rises and lands ... */
        dy += 0.085f * st.tuck;                                          /* ... and are tucked at the top */
        float sh[3] = { d->hip[2][0], d->hip[2][1] + bob, d->hip[2][2] }, sp[3] = { d->paw[2][0], d->paw[2][1] + dy, d->paw[2][2] + dz };       /* the standing leg */
        paw[1] = mixf(mixf(d->paw[0][1], d->paw[1][1], lie), sp[1], stand);
        paw[2] = mixf(mixf(d->paw[0][2], d->paw[1][2], lie), sp[2], stand);
        {                                                                /* the knee of the standing leg: two bones of 0.13 */
            float ey = sp[1] - sh[1], ez = sp[2] - sh[2], len = sqrtf(ey * ey + ez * ez), half = fminf(0.5f * len, 0.13f), bend = sqrtf(0.13f * 0.13f - half * half);
            float ny = -ez / fmaxf(len, 1e-4f), nz = ey / fmaxf(len, 1e-4f);
            if ((d->rear ? nz : -nz) < 0.0f) {
                ny = -ny;
                nz = -nz;
            }
            float ks[3] = { 0.5f * (sh[0] + sp[0]), 0.5f * (sh[1] + sp[1]) + bend * ny, 0.5f * (sh[2] + sp[2]) + bend * nz };
            for (int k = 0; k < 3; k++)
                knee[k] = mixf(mixf(d->knee[0][k], d->knee[1][k], lie), ks[k], stand);
        }
        if (!d->rear && bow > 0.0f) {                                    /* a stretch: the fore legs lie out in front of him */
            paw[2] += 0.150f * bow;
            knee[1] = mixf(knee[1], 0.050f, bow);
            knee[2] = mixf(knee[2], 0.245f, bow);
        }
        if (!d->rear && wash > 0.0f && m == washm) {                     /* a fore paw lifted to the mouth, in front of the ruff */
            knee[0] = mixf(knee[0], 0.095f, wash);
            knee[1] = mixf(knee[1], 0.215f, wash);
            knee[2] = mixf(knee[2], 0.235f, wash);
            paw[0] = mixf(paw[0], 0.040f, wash);
            paw[1] = mixf(paw[1], 0.318f + 0.018f * lick, wash);
            paw[2] = mixf(paw[2], 0.272f, wash);
        }
        float toe_y = paw[1] - 0.004f, toe_z = paw[2] + 0.88f * pr[2];
        if (hang > 0.0f) {                                               /* held up: the legs dangle, the paws pointing down */
            const float (*hl)[3] = d->rear ? k_hang_hind : k_hang_front;
            float sway = 0.012f * sinf(t * 3.1f + 1.7f * (float)leg);
            for (int k = 0; k < 3; k++) {
                hip[k] = mixf(hip[k], hl[0][k], hang);
                knee[k] = mixf(knee[k], hl[1][k] + (k == 2 ? 0.5f * sway : 0.0f), hang);
                paw[k] = mixf(paw[k], hl[2][k] + (k == 2 ? sway : 0.0f), hang);
            }
            float len = pr[2], thick = pr[1];
            pr[1] = mixf(thick, 0.85f * len, hang);
            pr[2] = mixf(len, 1.1f * thick, hang);
            toe_y = mixf(paw[1] - 0.004f, paw[1] - 0.75f * pr[1], hang);
            toe_z = mixf(paw[2] + 0.88f * len, paw[2] + 0.012f, hang);
        }
        if (climb > 0.0f) {                                              /* climbing: reach and grip, the diagonal pairs by turns */
            const float (*cl)[3] = d->rear ? k_climb_hind : k_climb_front;
            float a = cstep + ((leg == 1 || leg == 2) ? 3.14159265f : 0.0f);
            float rise = 0.072f * sinf(a), off = 0.045f * fmaxf(cosf(a), 0.0f);     /* (on the way up the paw comes off the wall) */
            for (int k = 0; k < 3; k++) {
                hip[k] = mixf(hip[k], cl[0][k], climb);
                knee[k] = mixf(knee[k], cl[1][k] + (k == 1 ? 0.5f * rise : k == 2 ? -0.4f * off : 0.0f), climb);
                paw[k] = mixf(paw[k], cl[2][k] + (k == 1 ? rise : k == 2 ? -off : 0.0f), climb);
            }
            float len = pr[2], thick = pr[1];                            /* the paw flat against it, toes up */
            pr[1] = mixf(thick, 0.8f * len, climb);
            pr[2] = mixf(len, 1.0f * thick, climb);
            toe_y = mixf(toe_y, paw[1] + 0.8f * pr[1], climb);
            toe_z = mixf(toe_z, paw[2] + 0.006f, climb);
        }
        if (st.splay > 0.0f) {                                           /* falling: spread-eagled */
            const float (*sl)[3] = d->rear ? k_splay_hind : k_splay_front;
            for (int k = 0; k < 3; k++) {
                hip[k] = mixf(hip[k], sl[0][k], st.splay);
                knee[k] = mixf(knee[k], sl[1][k], st.splay);
                paw[k] = mixf(paw[k], sl[2][k], st.splay);
            }
            toe_y = mixf(toe_y, paw[1] - 0.004f, st.splay);
            toe_z = mixf(toe_z, paw[2] + 0.88f * pr[2], st.splay);
        }
        if (dance > 0.0f) {                                              /* on the hind legs, the fore ones are arms */
            float h3[3], k3[3], p3[3];
            if (d->rear) {                                               /* the feet tap by turns, the knees give on the beat */
                float tap = fmaxf(m * side, 0.0f) * (1.0f - mw[2] * 0.5f);
                h3[0] = 0.090f + m * 0.055f * side; h3[1] = 0.245f - 0.030f * dip; h3[2] = 0.075f;
                k3[0] = 0.150f + 0.032f * dip + m * 0.030f * side; k3[1] = 0.135f + 0.025f * tap; k3[2] = 0.175f + 0.025f * dip;
                p3[0] = 0.140f + 0.040f * mw[1] * dip; p3[1] = 0.030f + 0.065f * tap * dip; p3[2] = 0.135f + 0.070f * mw[2] * tap;
            } else {
                float pump = m * side;                                   /* opposite for the two */
                float wave = sinf(2.0f * db);
                /* 0: paws pumping by turns; 1: both up, waving; 2: one up and out, one down, by turns; 3: rolling round each other */
                float px[4] = { 0.115f, 0.215f + m * 0.075f * side, 0.205f + 0.050f * pump, 0.060f + m * 0.040f * cosf(db * 2.0f) };
                float py[4] = { 0.445f + 0.130f * pump, 0.665f + 0.030f * wave, 0.505f + 0.190f * pump, 0.440f + m * 0.080f * sinf(db * 2.0f) };
                float pz[4] = { 0.290f, 0.170f, 0.185f, 0.300f + m * 0.045f * cosf(db * 2.0f) };
                p3[0] = p3[1] = p3[2] = 0.0f;
                for (int i = 0; i < 4; i++) {
                    p3[0] += mw[i] * px[i];
                    p3[1] += mw[i] * py[i];
                    p3[2] += mw[i] * pz[i];
                }
                h3[0] = 0.095f + m * 0.015f * -side; h3[1] = 0.455f - 0.030f * dip; h3[2] = 0.155f;
                k3[0] = 0.5f * (h3[0] + p3[0]) + 0.065f; k3[1] = 0.5f * (h3[1] + p3[1]) - 0.050f; k3[2] = 0.5f * (h3[2] + p3[2]) + 0.025f;
            }
            if (stroll > 0.0f) {
                float s3[3][3];
                if (d->rear) {                                           /* one foot forward and off the floor while the other carries him */
                    float a = db + (m < 0.0f ? 3.14159265f : 0.0f), fz = 0.085f * sinf(a), lift = 0.055f * fmaxf(cosf(a), 0.0f);
                    float q[3][3] = { { 0.085f, 0.245f, 0.075f }, { 0.110f, 0.135f + 0.5f * lift, 0.160f + 0.6f * fz }, { 0.095f, 0.030f + lift, 0.115f + fz } };
                    memcpy(s3, q, sizeof(q));
                } else if (m > 0.0f) {                                   /* this paw holds */
                    float q[3][3] = { { 0.095f, 0.455f, 0.155f }, { 0.150f, 0.400f, 0.235f }, { 0.070f, 0.470f, 0.300f } };
                    memcpy(s3, q, sizeof(q));
                } else {                                                 /* and this one swings */
                    float sw = 0.075f * sinf(db);
                    float q[3][3] = { { 0.095f, 0.455f, 0.155f }, { 0.165f, 0.365f, 0.175f + 0.5f * sw }, { 0.150f, 0.285f + 0.3f * fabsf(sw), 0.215f + sw } };
                    memcpy(s3, q, sizeof(q));
                }
                for (int k = 0; k < 3; k++) {
                    h3[k] = mixf(h3[k], s3[0][k], stroll);
                    k3[k] = mixf(k3[k], s3[1][k], stroll);
                    p3[k] = mixf(p3[k], s3[2][k], stroll);
                }
            }
            for (int k = 0; k < 3; k++) {
                hip[k] = mixf(hip[k], h3[k], dance);
                knee[k] = mixf(knee[k], k3[k], dance);
                paw[k] = mixf(paw[k], p3[k], dance);
            }
            if (!d->rear) {                                              /* the pads to the front, the toes up */
                float len = pr[2], thick = pr[1];
                pr[1] = mixf(thick, 0.8f * len, dance);
                pr[2] = mixf(len, 1.0f * thick, dance);
                toe_y = mixf(toe_y, paw[1] + 0.8f * pr[1], dance);
                toe_z = mixf(toe_z, paw[2] + 0.008f, dance);
            } else {
                toe_y = mixf(toe_y, paw[1] - 0.004f, dance);
                toe_z = mixf(toe_z, paw[2] + 0.88f * pr[2], dance);
            }
        }
        float reach = sat(st.reach);
        if (reach > 0.0f) {                                              /* paws first: the fore legs stretched out ahead, the hind ones left behind */
            const float (*rl)[3] = d->rear ? k_reach_hind : k_reach_front;
            for (int k = 0; k < 3; k++) {
                hip[k] = mixf(hip[k], rl[0][k], reach);
                knee[k] = mixf(knee[k], rl[1][k], reach);
                paw[k] = mixf(paw[k], rl[2][k], reach);
            }
            toe_y = mixf(toe_y, paw[1] + 0.006f, reach);
            toe_z = mixf(toe_z, paw[2] + 0.88f * pr[2], reach);
        }
        float leap = sat(st.leap);
        if (leap > 0.0f) {
            const float (*lp)[3] = d->rear ? k_leap_hind : k_leap_front;
            float at = sat(st.leap_at), p3[3], k3[3];
            int i = at < k_leap_at[1] ? 0 : at < k_leap_at[2] ? 1 : 2;
            float f = (at - k_leap_at[i]) / (k_leap_at[i + 1] - k_leap_at[i]);
            for (int k = 0; k < 3; k++)
                p3[k] = mixf(lp[i][k], lp[i + 1][k], f);
            knee_of(hip, p3, !d->rear, k3);
            for (int k = 0; k < 3; k++) {
                knee[k] = mixf(knee[k], k3[k], leap);
                paw[k] = mixf(paw[k], p3[k], leap);
            }
            toe_y = mixf(toe_y, paw[1] - 0.004f, leap);
            toe_z = mixf(toe_z, paw[2] + 0.88f * pr[2], leap);
        }
        if (tailh > 0.0f) {                                              /* by the tail: the legs hang down past the head - or claw and kick at the air */
            float ph = t * 13.0f + (float)leg * 1.9f, h3[3], p3[3], k3[3], act[3], limp[3];
            for (int k = 0; k < 3; k++)
                h3[k] = d->hip[2][k];
            h3[1] -= 0.04f * curl * (d->rear ? 0.0f : 1.0f);
            h3[2] -= 0.03f * curl * (d->rear ? 0.0f : 1.0f);
            if (crown) {                                                 /* on his head: the fore paws down beside it, the hind legs up and apart (a V) */
                float lp[3];
                if (d->rear) {
                    lp[0] = 0.200f; lp[1] = -0.030f; lp[2] = -0.130f;
                    if (m < 0.0f) {                                      /* the freeze: this one bent, its paw to the other knee */
                        lp[0] = mixf(lp[0], 0.030f, frz); lp[1] = mixf(lp[1], -0.150f, frz); lp[2] = mixf(lp[2], 0.020f, frz);
                    }
                } else {
                    lp[0] = 0.070f; lp[1] = -0.060f; lp[2] = 0.245f;
                }
                memcpy(limp, lp, sizeof(lp));
                memcpy(act, lp, sizeof(lp));
            } else if (d->rear) {
                float lp[3] = { 0.095f, -0.110f, 0.165f }, ap[3] = { 0.165f + 0.035f * sinf(0.5f * ph), -0.130f + 0.060f * sinf(ph), 0.030f + 0.095f * cosf(ph) };
                memcpy(limp, lp, sizeof(lp));
                memcpy(act, ap, sizeof(ap));
            } else {
                float lp[3] = { 0.085f, -0.070f, 0.200f }, ap[3] = { 0.150f + 0.045f * sinf(0.5f * ph), -0.130f - 0.070f * sinf(ph), 0.110f + 0.075f * cosf(ph) };
                memcpy(limp, lp, sizeof(lp));
                memcpy(act, ap, sizeof(ap));
            }
            float sway = 0.015f * sinf(t * 2.3f + 1.3f * (float)leg), len2 = 0.0f;
            for (int k = 0; k < 3; k++) {
                p3[k] = mixf(limp[k], act[k], fight) + (k == 1 ? sway : 0.0f);
                len2 += p3[k] * p3[k];
            }
            if (len2 > 0.25f * 0.25f)                                    /* (two bones of 0.13 reach no further) */
                for (int k = 0; k < 3; k++)
                    p3[k] *= 0.25f / sqrtf(len2);
            for (int k = 0; k < 3; k++)
                p3[k] += h3[k];
            knee_of(h3, p3, !d->rear, k3);
            for (int k = 0; k < 3; k++) {
                hip[k] = mixf(hip[k], h3[k], tailh);
                knee[k] = mixf(knee[k], k3[k], tailh);
                paw[k] = mixf(paw[k], p3[k], tailh);
            }
            toe_y = mixf(toe_y, paw[1] - 0.004f - 0.4f * pr[1] * fight, tailh);     /* (the toes spread: the claws are out) */
            toe_z = mixf(toe_z, paw[2] + 0.88f * pr[2], tailh);
        }
        if (onback > 0.0f) {                                             /* on his back, the back the one point on the floor: all four paws spread out and up in the air, waving a little */
            float ph = t * 5.0f + (float)leg * 1.7f, h3[3], p3[3], k3[3];
            for (int k = 0; k < 3; k++)
                h3[k] = d->hip[2][k];
            p3[0] = h3[0] + 0.150f + 0.030f * kick * sinf(0.5f * ph);        /* (out to the side ...) */
            p3[1] = h3[1] - 0.140f + 0.025f * kick * sinf(ph);               /* (... up ...) */
            p3[2] = h3[2] + (d->rear ? -0.095f : 0.095f) + 0.030f * kick * cosf(ph);     /* (... and the front ones forward, the hind ones back) */
            knee_of(h3, p3, !d->rear, k3);
            for (int k = 0; k < 3; k++) {
                hip[k] = mixf(hip[k], h3[k], onback);
                knee[k] = mixf(knee[k], k3[k], onback);
                paw[k] = mixf(paw[k], p3[k], onback);
            }
            toe_y = mixf(toe_y, paw[1] - 0.004f, onback);
            toe_z = mixf(toe_z, paw[2] + 0.88f * pr[2], onback);
        }
        struct mcat_tube *tb = &c->tube[1 + leg];
        tb->n = 3;
        tb->part = P_BODY;
        float pts[3][4] = { { m * hip[0], hip[1], hip[2], d->tr[0] * 1.12f }, { m * knee[0], knee[1], knee[2], d->tr[1] * 1.12f }, { m * paw[0], paw[1] + 0.012f, paw[2], d->tr[2] * 1.12f } };       /* ... and so are the legs */
        for (int i = 0; i < 3; i++) {
            float below = HANG_TOP - pts[i][1];
            pts[i][0] += sox * below;
            pts[i][2] += soz * below;
        }
        memcpy(tb->p, pts, sizeof(pts));
        float ox = sox * (HANG_TOP - paw[1]), oz = soz * (HANG_TOP - paw[1]);
        add(c, 0, P_PAW, m * paw[0] + ox, paw[1], paw[2] + oz, pr[0] * 1.08f, pr[1] * 1.06f, pr[2]);
        for (int k = -1; k <= 1; k += 2)                                 /* two toes at the front of the paw */
            add(c, 0, P_PAW, m * paw[0] + (float)k * 0.014f + ox, toe_y, toe_z + oz, 0.014f, 0.014f, 0.016f);
    }
    /* the tail: sitting it curls round the paws and its tip swishes; walking it stands up and sways */
    {
        float sw = 0.045f * sinf(t * 1.3f), sz = 0.03f * sinf(t * 0.9f + 1.0f), sw2 = 0.05f * sinf(t * 2.1f);
        static const float tl[8][5] = {                                  /* x, y, z, radius, how much the swish moves it */
            { 0.13f, 0.070f, -0.21f, 0.058f, 0.0f }, { 0.20f, 0.065f, -0.18f, 0.060f, 0.0f }, { 0.26f, 0.060f, -0.12f, 0.060f, 0.0f },
            { 0.30f, 0.055f, -0.05f, 0.057f, 0.0f }, { 0.315f, 0.050f, 0.03f, 0.052f, 0.2f }, { 0.30f, 0.047f, 0.10f, 0.046f, 0.5f },
            { 0.27f, 0.044f, 0.16f, 0.040f, 0.8f }, { 0.23f, 0.040f, 0.21f, 0.033f, 1.0f } };
        static const float ts[8][5] = {
            { 0.0f, 0.30f, -0.25f, 0.052f, 0.0f }, { 0.0f, 0.37f, -0.32f, 0.054f, 0.1f }, { 0.0f, 0.47f, -0.37f, 0.052f, 0.25f },
            { 0.0f, 0.57f, -0.38f, 0.048f, 0.45f }, { 0.0f, 0.65f, -0.36f, 0.044f, 0.65f }, { 0.0f, 0.71f, -0.32f, 0.040f, 0.8f },
            { 0.0f, 0.74f, -0.27f, 0.035f, 0.9f }, { 0.0f, 0.745f, -0.22f, 0.030f, 1.0f } };
        static const float tout[8][3] = {                                /* sitting, lying loose to the side with the tip up */
            { 0.13f, 0.070f, -0.21f }, { 0.22f, 0.065f, -0.23f }, { 0.31f, 0.058f, -0.23f }, { 0.39f, 0.052f, -0.20f },
            { 0.46f, 0.048f, -0.15f }, { 0.51f, 0.050f, -0.08f }, { 0.53f, 0.075f, -0.02f }, { 0.52f, 0.125f, 0.01f } };
        static const float tback[8][3] = {                               /* ... and straight out behind (where it goes from one side to the other) */
            { 0.0f, 0.080f, -0.23f }, { 0.0f, 0.065f, -0.30f }, { 0.01f, 0.058f, -0.36f }, { 0.02f, 0.052f, -0.42f },
            { 0.04f, 0.048f, -0.47f }, { 0.06f, 0.047f, -0.52f }, { 0.09f, 0.050f, -0.56f }, { 0.13f, 0.070f, -0.58f } };
        static const float tlow[8][3] = {                                /* standing, carried low with the tip turned up */
            { 0.0f, 0.300f, -0.25f }, { 0.0f, 0.285f, -0.32f }, { 0.0f, 0.245f, -0.38f }, { 0.0f, 0.200f, -0.43f },
            { 0.0f, 0.170f, -0.49f }, { 0.0f, 0.165f, -0.54f }, { 0.0f, 0.190f, -0.58f }, { 0.0f, 0.235f, -0.60f } };
        float over = sat(st.swap) * 2.0f, loose = sat(st.loose), low = sat(st.low);
        /* lying, the tail is anywhere: every 14 s a new random pose (the side, how far it curls, which way it first goes, how high the tip is), slid into over 2.5 s */
        float lieP[8][4];
        if (lie > 0.001f) {
            float ph = fmodf(t, 14.0f), blend = sstep(11.5f, 14.0f, ph);
            uint32_t k0 = (uint32_t)floorf(t / 14.0f);
            for (int i = 0; i < 8; i++)
                lieP[i][0] = lieP[i][1] = lieP[i][2] = lieP[i][3] = 0.0f;
            for (int e = 0; e < 2; e++) {
                uint32_t h = cli_hash32((k0 + (uint32_t)e) * 2654435761u + 4242u);
                float side = (h & 1u) ? 1.0f : -1.0f, curl = 0.5f + 2.8f * frand(h + 1u), outw = 0.25f + 0.7f * frand(h + 2u), lift = 0.05f * frand(h + 3u);
                float wgt = e ? blend : 1.0f - blend, psi = 3.14159265f - side * outw, px = side * 0.09f, pz = -0.24f;
                static const float rad[8] = { 0.060f, 0.062f, 0.062f, 0.059f, 0.054f, 0.048f, 0.042f, 0.034f };
                for (int i = 0; i < 8; i++) {
                    float f = (float)i / 7.0f;
                    lieP[i][0] += wgt * px;
                    lieP[i][1] += wgt * (0.065f - 0.002f * (float)i + lift * f * f);
                    lieP[i][2] += wgt * pz;
                    lieP[i][3] += wgt * rad[i];
                    px += 0.088f * sinf(psi);
                    pz += 0.088f * cosf(psi);
                    psi -= side * curl / 7.0f;
                }
            }
            for (int i = 0; i < 8; i++)
                lieP[i][0] += 0.012f * (float)i / 7.0f * sinf(t * 1.1f + (float)i);             /* (the tip twitches a little) */
        }
        struct mcat_tube *tb = &c->tube[0];
        tb->n = 8;
        tb->part = P_TAIL;
        for (int i = 0; i < 8; i++) {
            float sx = tl[i][0] + tl[i][4] * sw, sy = tl[i][1], sz2 = tl[i][2] + 0.7f * tl[i][4] * sz, sr = tl[i][3];
            sx = mixf(sx, tout[i][0] + tl[i][4] * sw, loose);
            sy = mixf(sy, tout[i][1] + (i >= 6 ? 0.8f * sw : 0.0f), loose);
            sz2 = mixf(sz2, tout[i][2] + 0.7f * tl[i][4] * sz, loose);
            if (over > 0.0f) {                                           /* round the other side, by way of straight behind */
                float k = over <= 1.0f ? over : 2.0f - over;             /* 0 on a side .. 1 straight behind */
                sx = mixf(over <= 1.0f ? sx : -sx, tback[i][0], k);
                sy = mixf(sy, tback[i][1], k);
                sz2 = mixf(sz2, tback[i][2], k);
            }
            if (lie > 0.001f) {
                sx = mixf(sx, lieP[i][0], lie); sy = mixf(sy, lieP[i][1], lie); sz2 = mixf(sz2, lieP[i][2], lie); sr = mixf(sr, lieP[i][3], lie);
            }
            tb->p[i][0] = mixf(sx, ts[i][0] + ts[i][4] * sw2, stand);
            tb->p[i][1] = mixf(sy, mixf(ts[i][1], tlow[i][1], low) + bob, stand);
            tb->p[i][2] = mixf(sz2, mixf(ts[i][2], tlow[i][2], low), stand);
            tb->p[i][3] = mixf(sr, ts[i][3], stand) * 1.12f;                    /* (a bushy tail) */
            if (hang > 0.0f) {                                           /* held up: the tail hangs, its end curled forward */
                for (int k = 0; k < 3; k++)
                    tb->p[i][k] = mixf(tb->p[i][k], k_hang_tail[i][k] + (k == 0 ? 0.35f * tl[i][4] * sw2 : 0.0f), hang);
                float below = HANG_TOP - tb->p[i][1];
                tb->p[i][0] += sox * below;
                tb->p[i][2] += soz * below;
            }
            if (dance > 0.0f) {                                          /* dancing: out to a side and up, whipping from one beat to the next */
                float f = (float)i / 7.0f;
                for (int k = 0; k < 3; k++)
                    tb->p[i][k] = mixf(tb->p[i][k], k_dance_tail[i][k] + (k == 0 ? 0.17f * f * sinf(db - 1.6f * f) + 0.065f * (1.0f - f) * side : 0.0f), dance);
            }
            if (bristle > 0.0f) {                                        /* a fright: straight up and twice as thick */
                for (int k = 0; k < 3; k++)
                    tb->p[i][k] = mixf(tb->p[i][k], k_bristle_tail[i][k], bristle);
                tb->p[i][3] *= 1.0f + 0.55f * bristle;
            }
            if (climb > 0.0f)                                            /* climbing: it hangs behind him and sways against his steps */
                for (int k = 0; k < 3; k++)
                    tb->p[i][k] = mixf(tb->p[i][k], k_climb_tail[i][k] + (k == 0 ? tl[i][4] * (sw2 + 0.04f * sinf(cstep)) : 0.0f), climb);
            if (onback > 0.0f) {                                         /* on his back: the tail up in the air behind (not under him: the body's up is world down here), the tip swaying */
                float f = (float)i / 7.0f;
                float ob[3] = { 0.050f * f * sinf(t * 3.0f - 2.0f * f) + 0.04f * f, 0.30f - 0.060f * (float)i, -0.25f - 0.055f * (float)i };
                for (int k = 0; k < 3; k++)
                    tb->p[i][k] = mixf(tb->p[i][k], ob[k], onback);
            }
            if (tailh > 0.0f) {                                          /* by the tail: straight to the hand, the end beyond it lashing; bushed out in a fight */
                float lash = i > TAIL_GRIP ? 0.035f * (float)(i - TAIL_GRIP) * sinf(t * 9.0f + (float)i) * (0.3f + fight) : 0.0f;
                for (int k = 0; k < 3; k++)
                    tb->p[i][k] = mixf(tb->p[i][k], k_tail_tail[i][k] + (k == 0 ? lash : 0.0f), tailh);
                tb->p[i][3] *= 1.0f + 0.40f * fight;
            }
        }
    }
    for (int k = 0; k < MCAT_TUBES; k++) {                               /* the segments and the box of every tube */
        struct mcat_tube *tb = &c->tube[k];
        for (int i = 0; i + 1 < tb->n; i++) {
            float ex = tb->p[i + 1][0] - tb->p[i][0], ey = tb->p[i + 1][1] - tb->p[i][1], ez = tb->p[i + 1][2] - tb->p[i][2];
            tb->seg[i][0] = ex; tb->seg[i][1] = ey; tb->seg[i][2] = ez;
            tb->seg[i][3] = 1.0f / fmaxf(ex * ex + ey * ey + ez * ez, 1e-8f);
        }
        for (int a = 0; a < 3; a++) {
            tb->lo[a] = 1e9f;
            tb->hi[a] = -1e9f;
            for (int i = 0; i < tb->n; i++) {
                tb->lo[a] = fminf(tb->lo[a], tb->p[i][a] - tb->p[i][3] - SHELL - 0.012f);
                tb->hi[a] = fmaxf(tb->hi[a], tb->p[i][a] + tb->p[i][3] + SHELL + 0.012f);
            }
        }
    }
    /* the head (its own frame, origin at the neck) */
    add(c, 1, P_SKULL, 0.0f, 0.095f, 0.035f, 0.108f, 0.092f, 0.095f);
    add(c, 1, P_MUZZLE, 0.0f, 0.045f, 0.115f, 0.05f, 0.036f, 0.034f);
    add(c, 1, P_NOSE, 0.0f, 0.064f, 0.146f, 0.015f, 0.011f, 0.010f);
    for (int s = -1; s <= 1; s += 2) {
        float fl = fmaxf(ear_flick(t, s < 0 ? 3.9f : 5.3f, s < 0 ? 0.5f : 2.1f), fmaxf(fmaxf(0.9f * hang, bristle), tailh));          /* the ears flick now and then, on their own (and lie back when he is held up) */
        add(c, 1, P_BODY, 0.070f * (float)s, 0.05f, 0.065f, 0.056f, 0.052f, 0.056f);                                   /* cheeks */
        add(c, 1, P_EAR, 0.068f * (float)s, 0.176f - 0.006f * fl, 0.0f, 0.042f, 0.040f, 0.020f);                      /* ears: a wide base ... */
        add(c, 1, P_EAR, (0.076f + 0.016f * fl) * (float)s, 0.212f - 0.010f * fl, -0.012f * fl, 0.024f, 0.034f, 0.014f);   /* ... and a point */
    }

    if (c->mouth > 0.05f)                                                /* the mouth open: the lower jaw drops */
        add(c, 1, P_MUZZLE, 0.0f, 0.026f - 0.030f * c->mouth, 0.098f, 0.032f, 0.015f, 0.027f);

    /* held by the tail: everything turns head down about the hand */
    if (tailh > 0.0f) {
        float a = tailh * (1.5707963f + st.tail_tilt);
        c->tc = cosf(a);
        c->ts = sinf(a);
        c->rc = cosf(tailh * st.tail_roll);
        c->rs = sinf(tailh * st.tail_roll);
        memcpy(c->tp, c->tube[0].p[TAIL_GRIP], sizeof(c->tp));
        if (crown)                                                       /* (turned about the crown of his head) */
            for (int k = 0; k < 3; k++)
                c->tp[k] = c->neck[k] + c->rh[3 * k + 1] * 0.190f + c->rh[3 * k + 2] * 0.020f;
    } else if (onback > 0.0f) {                                          /* over onto his back, about the middle of it */
        float a = onback * 3.14159265f;
        c->tc = cosf(a);
        c->ts = sinf(a);
        c->tp[0] = 0.0f; c->tp[1] = 0.30f; c->tp[2] = -0.02f;
    }
    b2w(c, tailh > 0.0f || onback > 0.0f ? c->tp : c->tube[0].p[TAIL_GRIP], c->grip);

    /* where the eyes are and how straight the head looks at the camera */
    const float ex = 0.046f, ey = 0.106f, ez = 0.118f;
    for (int e = 0; e < 2; e++) {
        float hx = e ? ex : -ex, hy = ey, hz = ez;
        float b[3] = { c->neck[0] + c->rh[0] * hx + c->rh[1] * hy + c->rh[2] * hz, c->neck[1] + c->rh[3] * hx + c->rh[4] * hy + c->rh[5] * hz,
                       c->neck[2] + c->rh[6] * hx + c->rh[7] * hy + c->rh[8] * hz };
        b2w(c, b, c->eye[e]);
    }
    float hc[3] = { 0.0f, 0.095f, 0.035f };
    float hb[3] = { c->neck[0] + c->rh[0] * hc[0] + c->rh[1] * hc[1] + c->rh[2] * hc[2], c->neck[1] + c->rh[3] * hc[0] + c->rh[4] * hc[1] + c->rh[5] * hc[2],
                    c->neck[2] + c->rh[6] * hc[0] + c->rh[7] * hc[1] + c->rh[8] * hc[2] };
    float hw[3], fw[3];
    b2w(c, hb, hw);
    float fb[3] = { c->rh[2], c->rh[5], c->rh[8] };                                       /* the head's forward in the body, then in the world */
    b2w_dir(c, fb, fw);
    float dx = cam[0] - hw[0], dy = cam[1] - hw[1], dz = cam[2] - hw[2], dl = sqrtf(dx * dx + dy * dy + dz * dz);
    c->look = dl > 1e-3f ? (fw[0] * dx + fw[1] * dy + fw[2] * dz) / dl : 0.0f;
    c->glow = sstep(0.90f, 0.985f, c->look) * (0.88f + 0.12f * sinf(t * 4.1f)) * (1.0f - fmaxf(fmaxf(nap, wash), purr));

    c->centre[0] = c->pos[0];
    c->centre[1] = c->pos[1] + 0.36f * c->scale;
    c->centre[2] = c->pos[2] + 0.04f * c->scale * lie;
    c->radius = 0.72f * c->scale;                                          /* (the eyes' glow reaches 0.12 m beyond the head) */

    /* a box round all of him and a sphere round the body's parts (the body's frame before the turn), for the rays to leave him out quickly */
    static const float lo0[3] = { -0.45f, 0.0f, -0.50f }, hi0[3] = { 0.45f, 0.80f, 0.50f };       /* (upright he always fits this one) */
    float bc[3] = { 0.0f, 0.20f, 0.05f + 0.10f * lie }, br2 = 0.2209f;
    memcpy(c->blo, lo0, sizeof(lo0));
    memcpy(c->bhi, hi0, sizeof(hi0));
    if (tailh > 0.0f || onback > 0.0f) {
        float hm[3] = { c->neck[0] + c->rh[1] * 0.10f + c->rh[2] * 0.04f, c->neck[1] + c->rh[4] * 0.10f + c->rh[5] * 0.04f, c->neck[2] + c->rh[7] * 0.10f + c->rh[8] * 0.04f };
        for (int k = 0; k < 3; k++) {
            c->blo[k] = hm[k] - 0.30f;
            c->bhi[k] = hm[k] + 0.30f;
        }
        for (int i = 0; i < c->n; i++) {
            const struct mcat_prim *q = &c->prim[i];
            if (q->frame)
                continue;
            float r = fmaxf(q->r[0], fmaxf(q->r[1], q->r[2])) + SHELL, d2 = 0.0f;
            for (int k = 0; k < 3; k++) {
                c->blo[k] = fminf(c->blo[k], q->c[k] - r);
                c->bhi[k] = fmaxf(c->bhi[k], q->c[k] + r);
                d2 += (q->c[k] - bc[k]) * (q->c[k] - bc[k]);
            }
            float reach = sqrtf(d2) + r;
            br2 = fmaxf(br2, reach * reach);
        }
        for (int k = 0; k < MCAT_TUBES; k++)
            for (int a = 0; a < 3; a++) {
                c->blo[a] = fminf(c->blo[a], c->tube[k].lo[a]);
                c->bhi[a] = fmaxf(c->bhi[a], c->tube[k].hi[a]);
            }
        float mid[3], far2 = 0.0f;                                         /* the sphere round all of him, in the world */
        for (int k = 0; k < 3; k++)
            mid[k] = 0.5f * (c->blo[k] + c->bhi[k]);
        for (int k = 0; k < 3; k++)
            far2 += (c->bhi[k] - mid[k]) * (c->bhi[k] - mid[k]);
        b2w(c, mid, c->centre);
        c->radius = c->scale * sqrtf(far2) + 0.12f * c->scale;
    }
    memcpy(c->bsph, bc, sizeof(bc));
    c->bsph[3] = br2;
}

/* ---- the ray ----------------------------------------------------------------------------------------------------------------- */

/* The colour of a point of the fur: the fur's letters, the light, the eyes, the mouth. `frame` / `part` say which part it is on, q is the point in the frame of that
 * part, n the surface normal there (in that frame), bt the distance from the camera. */
static void shade_hit(const struct mcat *c, const float o[3], const float dn[3], float inv_f, int frame, int part, float bt, const float q[3], const float n[3], float rgb[3])
{
    float nb[3] = { n[0], n[1], n[2] };
    if (frame) {
        nb[0] = c->rh[0] * n[0] + c->rh[1] * n[1] + c->rh[2] * n[2];
        nb[1] = c->rh[3] * n[0] + c->rh[4] * n[1] + c->rh[5] * n[2];
        nb[2] = c->rh[6] * n[0] + c->rh[7] * n[1] + c->rh[8] * n[2];
    }
    float nw[3];
    b2w_dir(c, nb, nw);
    float ndv = sat(-(nw[0] * dn[0] + nw[1] * dn[1] + nw[2] * dn[2]));
    float wy_hit = o[1] + bt * dn[1];

    /* the letters of the fur: the cell of the 3D grid, the face of it that the surface turns to, a glyph that changes now and then */
    int ci[3] = { (int)floorf(q[0] / CELL), (int)floorf(q[1] / CELL), (int)floorf(q[2] / CELL) };
    uint32_t hc = cli_hash32((uint32_t)ci[0] * 73856093u ^ (uint32_t)ci[1] * 19349663u ^ (uint32_t)ci[2] * 83492791u ^ (uint32_t)frame * 0x9e3779b9u);
    int epoch = (int)floorf(c->t * 1.3f + (float)((hc >> 12) & 255) / 256.0f * 4.0f);
    uint32_t hg = cli_hash32(hc + (uint32_t)epoch * 2246822519u);
    int ax = fabsf(n[0]) >= fabsf(n[1]) && fabsf(n[0]) >= fabsf(n[2]) ? 0 : fabsf(n[1]) >= fabsf(n[2]) ? 1 : 2;
    int au = ax == 0 ? 1 : 0, av = ax == 2 ? 1 : 2;
    float fu = q[au] / CELL - floorf(q[au] / CELL), fv = q[av] / CELL - floorf(q[av] / CELL);
    const uint8_t *g = c->nglyph > 0 && c->glyph ? c->glyph[hg % (uint32_t)c->nglyph] : NULL;
    int gx = (int)(fu * 9.0f), gy = (int)(fv * 16.0f);
    float bit = (g && gx < 8 && gy < 16 && ((g[gy] >> gx) & 1)) ? 1.0f : 0.0f;
    float foot = bt * inv_f, gp = CELL * c->scale / 16.0f;
    float mix = sat((foot / gp - 0.9f) * 0.6f) * 0.6f;               /* far: part of it stays the letter's own shape, so it still reads as text */
    float cov = 0.28f + 0.72f * (bit * (1.0f - mix) + 0.3f * mix);
    float cellb = 0.62f + 0.38f * frand(hc >> 3);
    float sparkle = ((hg >> 8) & 31) == 0 ? 1.0f : 0.0f;               /* now and then a letter of the rain lights up in the fur */

    float att = 1.0f / (1.0f + c->att_k * bt * bt);
    float L = 0.30f + 0.62f * ndv;                                   /* the room's own glow, from the front */
    float key = c->lstr > 0.0f ? sat(nw[0] * c->ldir[0] + nw[1] * c->ldir[1] + nw[2] * c->ldir[2]) * c->lstr : 0.0f;
    L += 0.55f * key;
    L *= 0.55f + 0.45f * sat(wy_hit / 0.15f);                         /* darker down by the floor */
    float rim = powf(1.0f - ndv, 3.0f);

    float part_gain = (part == P_BELLY || part == P_MUZZLE || part == P_PAW) ? 1.18f : 1.0f;
    if (part == P_EAR && n[2] > 0.45f)
        part_gain = 0.45f;                                            /* the inside of an ear is dark */
    float lum = 2.25f * att * L * cellb * cov * part_gain;
    float fur[3] = { 255.0f * (0.99f * lum + 0.30f * rim), 255.0f * (0.86f * lum + 0.26f * rim), 255.0f * (0.44f * lum + 0.08f * rim) };       /* cream-yellow */
    for (int i = 0; i < 3; i++)
        fur[i] += c->lcol[i] * 0.18f * key * att * cov;
    fur[0] += 70.0f * sparkle * bit * att; fur[1] += 255.0f * sparkle * bit * att; fur[2] += 110.0f * sparkle * bit * att;      /* (a letter of the rain, bright green) */

    if (part == P_NOSE) {
        fur[0] = 255.0f * sat(0.80f * L * att + 0.1f); fur[1] = 150.0f * sat(L * att); fur[2] = 150.0f * sat(L * att);
    } else if (part == P_MUZZLE && c->mouth > 0.05f && q[2] > 0.080f && q[1] < 0.032f && fabsf(q[0]) < 0.030f) {      /* the mouth open: dark inside, two fangs */
        float top = 0.032f, bot = 0.026f - 0.030f * c->mouth + 0.010f, mid = 0.5f * (top + bot), half = 0.5f * (top - bot);
        float u = (q[1] - mid) / fmaxf(half, 1e-3f), wide = 0.030f * sqrtf(fmaxf(1.0f - u * u, 0.0f));
        if (q[1] > bot && fabsf(q[0]) < wide) {
            bool fang = fabsf(fabsf(q[0]) - 0.015f) < 0.0045f * (q[1] - (top - 0.016f * c->mouth)) / (0.016f * c->mouth) && q[1] > top - 0.016f * c->mouth;
            float k = sat(0.35f + 0.6f * L * att);
            if (fang) {
                fur[0] = 250.0f * k; fur[1] = 245.0f * k; fur[2] = 235.0f * k;
            } else {
                fur[0] = 95.0f * k; fur[1] = 22.0f * k; fur[2] = 30.0f * k;
            }
        }
    } else if (part == P_MUZZLE && q[2] > 0.105f) {                   /* the mouth: a line down from the nose that parts into two small arcs */
        float ax_ = fabsf(q[0]), line = 0.0f, tw = 0.0034f;
        if (ax_ < tw && q[1] > 0.040f && q[1] < 0.058f)
            line = 1.0f;
        float arc = 0.041f - 0.55f * ax_ - 0.0f;
        if (ax_ < 0.026f && fabsf(q[1] - arc) < tw)
            line = 1.0f;
        float shade = 1.0f - 0.78f * line;
        fur[0] *= shade; fur[1] *= shade; fur[2] *= shade;
    } else if (part == P_SKULL) {
        for (int e = 0; e < 2; e++) {                                 /* the eyes: dark with a slit, or glowing */
            float dx = (q[0] - (e ? 0.046f : -0.046f)) / 0.025f, dy = (q[1] - 0.106f) / (0.018f * c->eye_open);
            float r2 = dx * dx + dy * dy;
            if (r2 < 1.4f && q[2] > 0.06f) {
                float edge = 1.0f - sstep(0.75f, 1.1f, r2);
                float gl = c->glow;
                float slit = mixf(0.30f, 0.13f, gl);
                float er = mixf(130.0f, 205.0f, gl), eg = mixf(135.0f, 255.0f, gl), eb = mixf(20.0f, 120.0f, gl);
                float k = fabsf(dx) < slit ? mixf(0.05f, 0.30f, gl) : 1.0f;
                float br = k * (0.55f + 0.7f * gl);
                fur[0] = mixf(fur[0], er * br, edge);
                fur[1] = mixf(fur[1], eg * br, edge);
                fur[2] = mixf(fur[2], eb * br, edge);
            }
        }
    }
    rgb[0] = fur[0]; rgb[1] = fur[1]; rgb[2] = fur[2];
}

/* A loose letter of the fluffy edge: the point q is on the shell (within SHELL of the surface), in `frame`; paints only the strokes of the letter. */
static bool fuzz_letter(const struct mcat *c, float bt, float inv_f, int frame, const float q[3], const float dn[3], float rgb[3])
{
    int ci[3] = { (int)floorf(q[0] / CELL), (int)floorf(q[1] / CELL), (int)floorf(q[2] / CELL) };
    uint32_t hc = cli_hash32((uint32_t)ci[0] * 73856093u ^ (uint32_t)ci[1] * 19349663u ^ (uint32_t)ci[2] * 83492791u ^ (uint32_t)frame * 0x9e3779b9u ^ 0x5bd1e995u);
    if ((hc >> 5) % 8 >= 4)                                          /* about half of the cells carry a letter */
        return false;
    int epoch = (int)floorf(c->t * 1.1f + (float)((hc >> 12) & 255) / 256.0f * 4.0f);
    uint32_t hg = cli_hash32(hc + (uint32_t)epoch * 2246822519u);
    const uint8_t *g = c->nglyph > 0 && c->glyph ? c->glyph[hg % (uint32_t)c->nglyph] : NULL;
    int ax = fabsf(dn[0]) >= fabsf(dn[1]) && fabsf(dn[0]) >= fabsf(dn[2]) ? 0 : fabsf(dn[1]) >= fabsf(dn[2]) ? 1 : 2;   /* (the letter faces the way we look) */
    int au = ax == 0 ? 1 : 0, av = ax == 2 ? 1 : 2;
    float fu = q[au] / CELL - floorf(q[au] / CELL), fv = q[av] / CELL - floorf(q[av] / CELL);
    int gx = (int)(fu * 9.0f), gy = (int)(fv * 16.0f);
    if (!(g && gx < 8 && gy < 16 && ((g[gy] >> gx) & 1)))
        return false;
    float att = 1.0f / (1.0f + c->att_k * bt * bt), k = 0.80f * att * (0.55f + 0.45f * frand(hc >> 3));
    (void)inv_f;
    rgb[0] = mixf(rgb[0], 255.0f * 0.97f * (0.45f + k), 0.75f);
    rgb[1] = mixf(rgb[1], 255.0f * 0.85f * (0.45f + k), 0.75f);
    rgb[2] = mixf(rgb[2], 255.0f * 0.45f * (0.45f + k), 0.75f);
    return true;
}

/* The distance from p (body frame) to the surface of a tube of changing radius through its points. */
static float tube_sdf(const struct mcat_tube *tb, const float p[3])
{
    float best = 1e9f;
    for (int i = 0; i + 1 < tb->n; i++) {
        const float *a = tb->p[i], *b = tb->p[i + 1], *e = tb->seg[i];
        float px = p[0] - a[0], py = p[1] - a[1], pz = p[2] - a[2];
        float h = sat((px * e[0] + py * e[1] + pz * e[2]) * e[3]);
        float dx = px - h * e[0], dy = py - h * e[1], dz = pz - h * e[2];
        float d = sqrtf(dx * dx + dy * dy + dz * dz) - (a[3] + (b[3] - a[3]) * h);
        if (d < best)
            best = d;
    }
    return best;
}

/* Whiskers: three a side, from the muzzle (head frame; segment start and the way it goes). */
static const float k_whisker[6][6] = {
    { -0.030f, 0.048f, 0.128f, -0.115f, 0.032f, 0.045f }, { -0.030f, 0.044f, 0.128f, -0.125f, -0.004f, 0.030f }, { -0.030f, 0.040f, 0.126f, -0.105f, -0.040f, 0.020f },
    { 0.030f, 0.048f, 0.128f, 0.115f, 0.032f, 0.045f }, { 0.030f, 0.044f, 0.128f, 0.125f, -0.004f, 0.030f }, { 0.030f, 0.040f, 0.126f, 0.105f, -0.040f, 0.020f },
};

/* The whiskers along the ray (head frame: oh + t dh, t in metres): the nearest one with its coverage, if it is in front of `limit`. */
static float whiskers(const float oh[3], const float dh[3], float limit, float inv_f, float inv_s, float *at)
{
    float best = 0.0f, a = dh[0] * dh[0] + dh[1] * dh[1] + dh[2] * dh[2];
    for (int i = 0; i < 6; i++) {
        const float *w = k_whisker[i];
        float e[3] = { w[3], w[4], w[5] }, w0[3] = { oh[0] - w[0], oh[1] - w[1], oh[2] - w[2] };
        float b = dh[0] * e[0] + dh[1] * e[1] + dh[2] * e[2], cc = e[0] * e[0] + e[1] * e[1] + e[2] * e[2];
        float d = dh[0] * w0[0] + dh[1] * w0[1] + dh[2] * w0[2], ee = e[0] * w0[0] + e[1] * w0[1] + e[2] * w0[2];
        float den = a * cc - b * b;
        if (den < 1e-12f)
            continue;
        float s = sat((a * ee - b * d) / den), t = (b * s - d) / a;
        if (t <= 0.05f || t >= limit)
            continue;
        float px = w0[0] + t * dh[0] - s * e[0], py = w0[1] + t * dh[1] - s * e[1], pz = w0[2] + t * dh[2] - s * e[2];
        float dist = sqrtf(px * px + py * py + pz * pz);
        float pix = t * inv_f * inv_s, rad = fmaxf(0.0016f, 0.55f * pix);         /* (a pixel in the cat's own units) */
        float cov = (1.0f - sstep(rad * 0.6f, rad * 1.5f, dist)) * clampf(0.0016f / (0.55f * pix), 0.4f, 1.0f);
        if (cov > best) {
            best = cov;
            *at = t;
        }
    }
    return best;
}

_Static_assert(MCAT_PRIMS <= 64, "a bit of struct mcat_cull for every part");

/* Can a ray of the bundle come within `r` of p (world)? */
static bool in_bundle(const float o[3], const float axis[3], float spread, const float p[3], float r)
{
    float w[3] = { p[0] - o[0], p[1] - o[1], p[2] - o[2] };
    float along = w[0] * axis[0] + w[1] * axis[1] + w[2] * axis[2];
    float reach = r + spread * (fmaxf(along, 0.0f) + r) * 1.02f;
    return along > -r && w[0] * w[0] + w[1] * w[1] + w[2] * w[2] - along * along <= reach * reach;
}

void mcat_cull(const struct mcat *c, const float o[3], const float axis[3], float spread, struct mcat_cull *out)
{
    out->prims = 0;
    out->tubes = 0;
    float S = c->scale;
    for (int i = 0; i < c->n; i++) {
        const struct mcat_prim *p = &c->prim[i];
        float b[3] = { p->c[0], p->c[1], p->c[2] };
        if (p->frame)
            for (int k = 0; k < 3; k++)
                b[k] = c->neck[k] + c->rh[3 * k] * p->c[0] + c->rh[3 * k + 1] * p->c[1] + c->rh[3 * k + 2] * p->c[2];
        float w[3];
        b2w(c, b, w);
        if (in_bundle(o, axis, spread, w, S * (fmaxf(p->r[0], fmaxf(p->r[1], p->r[2])) + SHELL) + 0.002f))
            out->prims |= (uint64_t)1 << i;
    }
    for (int k = 0; k < MCAT_TUBES; k++) {                              /* the ball round the tube's box */
        const struct mcat_tube *tb = &c->tube[k];
        float m[3], h[3];
        for (int i = 0; i < 3; i++) {
            m[i] = 0.5f * (tb->lo[i] + tb->hi[i]);
            h[i] = 0.5f * (tb->hi[i] - tb->lo[i]);
        }
        float w[3];
        b2w(c, m, w);
        if (in_bundle(o, axis, spread, w, S * sqrtf(h[0] * h[0] + h[1] * h[1] + h[2] * h[2]) + 0.002f))
            out->tubes |= 1u << k;
    }
}

bool mcat_shade(const struct mcat *c, const float o[3], const float dn[3], float tmax, float inv_f, float rgb[3])
{
    return mcat_shade_in(c, NULL, o, dn, tmax, inv_f, rgb, NULL);
}

bool mcat_shade_in(const struct mcat *c, const struct mcat_cull *cull, const float o[3], const float dn[3], float tmax, float inv_f, float rgb[3], float *through)
{
    return mcat_shade_part(c, cull, o, dn, tmax, inv_f, rgb, through, NULL);
}

bool mcat_shade_part(const struct mcat *c, const struct mcat_cull *cull, const float o[3], const float dn[3], float tmax, float inv_f, float rgb[3], float *through, bool *tail)
{
    float left = 1.0f;                                                  /* how much of what rgb held still shows */
    if (tail)
        *tail = false;
    if (through)
        *through = 1.0f;
    if (!c->enabled)
        return false;
    bool touched = false;
    float wx = c->centre[0] - o[0], wy = c->centre[1] - o[1], wz = c->centre[2] - o[2];
    float tp = wx * dn[0] + wy * dn[1] + wz * dn[2];
    float near2 = wx * wx + wy * wy + wz * wz - tp * tp;
    if (tp >= 0.0f && near2 <= c->radius * c->radius) {                    /* near the cat at all? */
        float inv = 1.0f / c->scale;                                        /* the ray in the body's frame (and the head's) */
        float px = o[0] - c->pos[0], py = o[1] - c->pos[1], pz = o[2] - c->pos[2];
        float ob[3] = { (px * c->cy - pz * c->sy) * inv, py * inv, (px * c->sy + pz * c->cy) * inv };
        float db[3] = { (dn[0] * c->cy - dn[2] * c->sy) * inv, dn[1] * inv, (dn[0] * c->sy + dn[2] * c->cy) * inv };
        if (c->ts != 0.0f || c->rs != 0.0f)                                 /* (the body is turned: so is the ray, the other way) */
            untilt(c, ob, db);
        const float *lo = c->blo, *hi = c->bhi;                             /* a box round the whole cat, in the body's frame */
        float t0 = 0.0f, t1 = tmax;
        for (int i = 0; i < 3 && t0 < t1; i++) {
            if (fabsf(db[i]) < 1e-9f) {
                if (ob[i] < lo[i] || ob[i] > hi[i])
                    t1 = -1.0f;
            } else {
                float a = (lo[i] - ob[i]) / db[i], b = (hi[i] - ob[i]) / db[i];
                t0 = fmaxf(t0, fminf(a, b));
                t1 = fminf(t1, fmaxf(a, b));
            }
        }
        if (t0 < t1) {
            float oh[3], dh[3];
            for (int i = 0; i < 3; i++) {
                oh[i] = c->rh[i] * (ob[0] - c->neck[0]) + c->rh[3 + i] * (ob[1] - c->neck[1]) + c->rh[6 + i] * (ob[2] - c->neck[2]);
                dh[i] = c->rh[i] * db[0] + c->rh[3 + i] * db[1] + c->rh[6 + i] * db[2];
            }
            /* the head's parts only when the ray goes near the head (a sphere of 0.28 round its middle: the whiskers reach out) */
            float hx = -oh[0], hy = 0.10f - oh[1], hz = 0.04f - oh[2], dd2 = dh[0] * dh[0] + dh[1] * dh[1] + dh[2] * dh[2];
            float hp = (hx * dh[0] + hy * dh[1] + hz * dh[2]) / dd2;
            bool head = hx * hx + hy * hy + hz * hz - hp * hp * dd2 <= 0.0784f;
            /* ... and the body's parts only when it goes near the body (a sphere of 0.42; the tail has its own test below) */
            float kx = c->bsph[0] - ob[0], ky = c->bsph[1] - ob[1], kz = c->bsph[2] - ob[2], bd2_ = db[0] * db[0] + db[1] * db[1] + db[2] * db[2];
            float kp = (kx * db[0] + ky * db[1] + kz * db[2]) / bd2_;
            bool body = kx * kx + ky * ky + kz * kz - kp * kp * bd2_ <= c->bsph[3];
            int best = -1, shell = -1;
            float bt = tmax, st = tmax;
            for (int i = 0; i < c->n; i++) {
                const struct mcat_prim *p = &c->prim[i];
                if (cull && !(cull->prims >> i & 1))
                    continue;
                if (p->frame ? !head : !body)
                    continue;
                const float *oo = p->frame ? oh : ob, *dd = p->frame ? dh : db;
                float ox = (oo[0] - p->c[0]) * p->ir[0], oy = (oo[1] - p->c[1]) * p->ir[1], oz = (oo[2] - p->c[2]) * p->ir[2];
                float ddx = dd[0] * p->ir[0], ddy = dd[1] * p->ir[1], ddz = dd[2] * p->ir[2];
                float a = ddx * ddx + ddy * ddy + ddz * ddz, b = ox * ddx + oy * ddy + oz * ddz, cc = ox * ox + oy * oy + oz * oz - 1.0f;
                float disc = b * b - a * cc;
                if (disc > 0.0f) {
                    float t = (-b - sqrtf(disc)) / a;
                    if (t > 1e-3f && t < bt) {
                        bt = t;
                        best = i;
                    }
                }
                if (p->part == P_EAR || p->part == P_NOSE || (cc + 1.0f) - b * b / a > p->shell2)
                    continue;                                                   /* (no shell, or the ray passes too far from it) */
                /* the shell of loose letters round it (only needed where the surface itself is missed) */
                ox = (oo[0] - p->c[0]) * p->irs[0]; oy = (oo[1] - p->c[1]) * p->irs[1]; oz = (oo[2] - p->c[2]) * p->irs[2];
                ddx = dd[0] * p->irs[0]; ddy = dd[1] * p->irs[1]; ddz = dd[2] * p->irs[2];
                a = ddx * ddx + ddy * ddy + ddz * ddz; b = ox * ddx + oy * ddy + oz * ddz; cc = ox * ox + oy * oy + oz * oz - 1.0f;
                disc = b * b - a * cc;
                if (disc > 0.0f) {
                    float t = (-b - sqrtf(disc)) / a;
                    if (t > 1e-3f && t < st) {
                        st = t;
                        shell = i;
                    }
                }
            }
            /* the tail and the legs: sphere tracing through each tube, over the stretch where the ray is inside the box round it */
            float tube_t = 1e9f, tail_near = 1e9f, tail_near_t = 0.0f;
            int tube_hit = -1;
            for (int k = 0; k < MCAT_TUBES; k++) {
                const struct mcat_tube *tb = &c->tube[k];
                if (cull && !(cull->tubes >> k & 1))
                    continue;
                float ts = 0.0f, te = bt;
                for (int i = 0; i < 3 && ts < te; i++) {
                    if (fabsf(db[i]) < 1e-9f) {
                        if (ob[i] < tb->lo[i] || ob[i] > tb->hi[i])
                            te = -1.0f;
                    } else {
                        float a = (tb->lo[i] - ob[i]) / db[i], b = (tb->hi[i] - ob[i]) / db[i];
                        ts = fmaxf(ts, fminf(a, b));
                        te = fminf(te, fmaxf(a, b));
                    }
                }
                float tt = ts;
                for (int step = 0; step < 20 && tt < te; step++) {
                    float pt[3] = { ob[0] + tt * db[0], ob[1] + tt * db[1], ob[2] + tt * db[2] };
                    float d = tube_sdf(tb, pt);
                    if (d < tail_near) {
                        tail_near = d;
                        tail_near_t = tt;
                    }
                    if (d < 0.0015f) {
                        if (tt < tube_t) {
                            tube_t = tt;
                            tube_hit = k;
                        }
                        break;
                    }
                    tt += d * c->scale * 0.95f;                          /* (the ray's parameter is in metres of the world, the distance in the cat's own) */
                }
            }
            bool surface = false;
            if (tube_hit >= 0 && tube_t < bt) {
                const struct mcat_tube *tb = &c->tube[tube_hit];
                float pt[3] = { ob[0] + tube_t * db[0], ob[1] + tube_t * db[1], ob[2] + tube_t * db[2] }, e = 0.004f, g[3];
                for (int k = 0; k < 3; k++) {
                    float pp[3] = { pt[0], pt[1], pt[2] }, pm[3] = { pt[0], pt[1], pt[2] };
                    pp[k] += e;
                    pm[k] -= e;
                    g[k] = tube_sdf(tb, pp) - tube_sdf(tb, pm);
                }
                float gl = sqrtf(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]);
                if (gl > 1e-9f) {
                    g[0] /= gl; g[1] /= gl; g[2] /= gl;
                    shade_hit(c, o, dn, inv_f, 0, tb->part, tube_t, pt, g, rgb);
                    if (tail)
                        *tail = tube_hit == 0;
                    left = 0.0f;
                    touched = surface = true;
                    bt = tube_t;
                    best = -2;
                }
            }
            if (best >= 0) {
                const struct mcat_prim *p = &c->prim[best];
                const float *oo = p->frame ? oh : ob, *dd = p->frame ? dh : db;
                float q[3] = { oo[0] + bt * dd[0], oo[1] + bt * dd[1], oo[2] + bt * dd[2] };
                float n[3] = { (q[0] - p->c[0]) * p->ir[0] * p->ir[0], (q[1] - p->c[1]) * p->ir[1] * p->ir[1], (q[2] - p->c[2]) * p->ir[2] * p->ir[2] };
                float nl = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                n[0] /= nl; n[1] /= nl; n[2] /= nl;
                shade_hit(c, o, dn, inv_f, p->frame, p->part, bt, q, n, rgb);
                left = 0.0f;
                touched = surface = true;
            }
            /* the fluffy edge: loose letters on the shell where the surface was missed (or lies behind the shell) */
            if (shell >= 0 && st < bt - 0.004f && st < tmax) {
                const struct mcat_prim *p = &c->prim[shell];
                const float *oo = p->frame ? oh : ob, *dd = p->frame ? dh : db;
                float q[3] = { oo[0] + st * dd[0], oo[1] + st * dd[1], oo[2] + st * dd[2] };
                if (fuzz_letter(c, st, inv_f, p->frame, q, dn, rgb)) {
                    left *= 0.25f;
                    touched = true;
                }
            } else if (!surface && tail_near < SHELL && tail_near_t < tmax) {
                float q[3] = { ob[0] + tail_near_t * db[0], ob[1] + tail_near_t * db[1], ob[2] + tail_near_t * db[2] };
                if (fuzz_letter(c, tail_near_t, inv_f, 0, q, dn, rgb)) {
                    left *= 0.25f;
                    touched = true;
                }
            }
            if (head) {                                                 /* the whiskers, in front of whatever is behind them */
                float wt = 0.0f, cov = whiskers(oh, dh, surface ? bt : tmax, inv_f, inv, &wt);
                if (cov > 0.02f) {
                    float att = 1.0f / (1.0f + c->att_k * wt * wt), k = cov * 0.9f;
                    rgb[0] = mixf(rgb[0], 250.0f * (0.35f + 0.65f * att), k);
                    rgb[1] = mixf(rgb[1], 240.0f * (0.35f + 0.65f * att), k);
                    rgb[2] = mixf(rgb[2], 190.0f * (0.35f + 0.65f * att), k);
                    left *= 1.0f - k;
                    touched = true;
                }
            }
        }
    }

    if (c->glow > 0.02f && tp >= 0.0f && near2 <= c->radius * c->radius) {      /* the glow round the eyes (in front of what lies behind them) */
        float hr = 0.032f * c->scale;
        for (int e = 0; e < 2; e++) {
            float ex = c->eye[e][0] - o[0], ey = c->eye[e][1] - o[1], ez = c->eye[e][2] - o[2];
            float te = ex * dn[0] + ey * dn[1] + ez * dn[2];
            if (te <= 0.05f || te > tmax + 0.05f)
                continue;
            float pd2 = ex * ex + ey * ey + ez * ez - te * te;
            if (pd2 > 9.0f * hr * hr)
                continue;
            float k = c->glow * c->eye_open * expf(-pd2 / (hr * hr));
            if (k < 0.01f)
                continue;
            touched = true;
            rgb[0] += 170.0f * k; rgb[1] += 255.0f * k; rgb[2] += 110.0f * k;
        }
    }
    if (through)
        *through = left;
    return touched;
}

int mcat_spheres(const struct mcat *c, float out[][4], int max)
{
    int n = 0;
    if (!c->enabled)
        return 0;
    float S = c->scale;
    for (int i = 0; i < c->n && n < max; i++) {
        const struct mcat_prim *p = &c->prim[i];
        if (p->frame)
            continue;
        b2w(c, p->c, out[n]);
        out[n][3] = S * (fmaxf(p->r[0], fmaxf(p->r[1], p->r[2])) + SHELL) + 0.004f;
        n++;
    }
    for (int k = 0; k < MCAT_TUBES; k++)                                     /* the tail and the legs */
        for (int i = 0; i < c->tube[k].n && n < max; i++) {
            const float *q = c->tube[k].p[i];
            b2w(c, q, out[n]);
            out[n][3] = S * (q[3] + SHELL) + 0.004f;
            n++;
        }
    if (n < max) {                                                           /* the head: its parts, the whiskers and the glow, in one */
        float hc[3] = { 0.0f, 0.10f, 0.06f };
        float b[3] = { c->neck[0] + c->rh[0] * hc[0] + c->rh[1] * hc[1] + c->rh[2] * hc[2], c->neck[1] + c->rh[3] * hc[0] + c->rh[4] * hc[1] + c->rh[5] * hc[2],
                       c->neck[2] + c->rh[6] * hc[0] + c->rh[7] * hc[1] + c->rh[8] * hc[2] };
        b2w(c, b, out[n]);
        out[n][3] = S * 0.235f + 0.06f;
        n++;
    }
    return n;
}

/* Tom's shadow on the floor: right under him, and a longer one that falls away from the key light (the window), as long as his height asks. */
float mcat_floor_shade(const struct mcat *c, float x, float z)
{
    if (!c->enabled)
        return 1.0f;
    float dx = x - c->pos[0], dz = z - c->pos[2];
    float reach = (c->sh_l * c->scale * 2.2f + 0.9f);
    if (dx * dx + dz * dz > reach * reach)
        return 1.0f;
    float inv = 1.0f / c->scale, lx = (dx * c->cy - dz * c->sy) * inv, lz = (dx * c->sy + dz * c->cy) * inv;
    float v = 1.0f, w = c->sh_w, l = c->sh_l;
    float a1 = lx * lx / (w * w) + (lz + 0.02f) * (lz + 0.02f) / (l * l);                                 /* right under it */
    if (a1 < 6.0f)
        v *= 1.0f - 0.88f * expf(-a1);
    float a2 = (lx * lx / (w * w) + lz * lz / (l * l)) * 0.27f;                                          /* round it */
    if (a2 < 6.0f)
        v *= 1.0f - 0.45f * expf(-a2);
    if (c->lstr > 0.05f && c->ldir[1] > 0.2f) {                                                         /* cast by the key light: an ellipse along its direction */
        float k = fminf(c->sh_h / c->ldir[1], 1.1f);                                                    /* (how far the top of him is thrown) */
        float ux = -c->ldir[0], uz = -c->ldir[2], ul2 = ux * ux + uz * uz;
        if (ul2 > 1e-6f) {
            float il = 1.0f / sqrtf(ul2), sx = x - (c->pos[0] + ux * k * 0.5f), sz = z - (c->pos[2] + uz * k * 0.5f);
            ux *= il; uz *= il;
            float al = sx * ux + sz * uz, ac = -sx * uz + sz * ux, ax = k * 0.5f, ww = 0.9f * w * c->scale;
            float a3 = al * al / (ax * ax + 0.02f) + ac * ac / (ww * ww);
            if (a3 < 6.0f)
                v *= 1.0f - 0.82f * expf(-a3) * sat(c->lstr);
        }
    }
    v = 1.0f - (1.0f - v) / (1.0f + 3.0f * c->air);                                                       /* (in the air the shadow is fainter) */
    return v < 0.0f ? 0.0f : v;
}

void mcat_mouth(const struct mcat *c, float at[3], float fwd[3])
{
    const float h[3] = { 0.0f, 0.028f, 0.136f };      /* between the teeth: just inside the front of the muzzle */
    float b[3], f[3];
    for (int k = 0; k < 3; k++) {
        b[k] = c->neck[k] + c->rh[3 * k] * h[0] + c->rh[3 * k + 1] * h[1] + c->rh[3 * k + 2] * h[2];
        f[k] = c->rh[3 * k + 2];
    }
    b2w(c, b, at);
    b2w_dir(c, f, fwd);
}
