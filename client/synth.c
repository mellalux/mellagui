/* synth.c - see synth.h. */
#include "synth.h"
#include "sf2.h"
#include "../src/lang.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TAB 4096
#define PARTIALS 10
#define ATTACK_S 0.004
#define TWO_PI 6.283185307179586

static float g_sin[TAB + 1];

struct voice {
    bool on, held, pedal;               /* sounding; the key is down; the key is up but the pedal keeps it */
    int note, inst, prog;
    int pan;                            /* -100 .. 100, from synth_pan */
    uint32_t age;
    float vel;
    float env, rel;                     /* attack level 0 .. 1; release level 1 .. 0 */
    float t;                            /* seconds since the start */
    int n;                              /* partials in use */
    float ph[PARTIALS], inc[PARTIALS], amp[PARTIALS], mul[PARTIALS];    /* mul: the partial's decay per frame */
    float index, index_mul;             /* electric piano: the FM depth and its decay */
    struct sf2_region r;                /* a recorded sound: where it is in it, its envelope and filter */
    double at;
    int stage;                          /* 0 delay, 1 attack, 2 hold, 3 decay */
    float level, low, lp, amp_l, amp_r;
    float attack_step, decay_mul, release_mul;
    float wait;                         /* frames left of the delay or the hold */
    bool oneshot;                       /* a drum: letting the key go changes nothing */
    bool back;                          /* a note of the automatic backing: only synth_back_off lets it go */
    float tone_hz, tone_end, sweep;     /* a made drum: a tone that falls from one pitch towards another ... */
    float tone_amp, tone_mul, noise_amp, noise_mul, prev, prev2;     /* ... and noise with the low part taken off */
    int bright, bursts;                 /* how much of it is taken off (0 .. 2); a clap's extra starts */
    bool metal;                         /* cymbals: six square waves that are not in tune */
    float ic1, ic2;                     /* SYNTH_LAB: its filter (ph[0], ph[1] the two oscillators, level and stage the envelope) */
};

struct comb { float buf[1900]; int len, pos; float low; };
struct allpass { float buf[600]; int len, pos; };

struct synth {
    struct voice v[SYNTH_VOICES];
    int inst;
    uint32_t age;
    int next_pan;
    bool sustain, reverb, tag;          /* tag: the notes started now are the backing's */
    float bend, mod, volume;
    float lfo;                          /* phase of vibrato and the organ's rotor, 0 .. 1 */
    struct comb comb[2][4];
    struct allpass ap[2][2];
    const struct sf2 *font;
    int program;
    uint32_t noise;
    struct synth_patch patch;
    float lab_lfo, lab_detune, lab_g, lab_k, lab_att, lab_dec, lab_rel;
    float echo[SYNTH_RATE];
    int echo_pos, echo_len;
};

static inline float sine(float ph)      /* ph in turns, >= 0 */
{
    float x = (ph - (float)(int)ph) * TAB;
    int i = (int)x;
    return g_sin[i] + (g_sin[i + 1] - g_sin[i]) * (x - (float)i);
}

static float decay_per_frame(double seconds)    /* to 1/e in `seconds` */
{
    return (float)exp(-1.0 / (seconds * SYNTH_RATE));
}

double synth_lab_seconds(int what, int value)
{
    double x = value / 100.0;
    if (what == LAB_ECHO_TIME)
        return 0.03 + 0.9 * x;
    return (what == LAB_ATTACK ? 0.002 : 0.01) + (what == LAB_ATTACK ? 2.0 : 3.0) * x * x;
}

void synth_set_patch(struct synth *s, const struct synth_patch *patch)
{
    s->patch = *patch;
    uint8_t *p = s->patch.p;
    for (int i = 0; i < LAB_PARAMS; i++) {
        int max = i == LAB_WAVE1 || i == LAB_WAVE2 ? LAB_WAVES - 1 : i == LAB_LFO_TO ? 1 : 100;
        if (p[i] > max)
            p[i] = (uint8_t)max;
    }
    double d = (p[LAB_DETUNE] - 50) / 50.0;                     /* fine near the middle, an octave at the ends */
    s->lab_detune = (float)pow(2.0, d * fabs(d));
    s->lab_k = 2.0f - 1.9f * (float)p[LAB_RESO] / 100.0f;
    s->lab_att = (float)(1.0 / (synth_lab_seconds(LAB_ATTACK, p[LAB_ATTACK]) * SYNTH_RATE));
    s->lab_dec = decay_per_frame(synth_lab_seconds(LAB_DECAY, p[LAB_DECAY]) / 4);
    s->lab_rel = decay_per_frame(synth_lab_seconds(LAB_RELEASE, p[LAB_RELEASE]) / 5);
    s->echo_len = (int)(synth_lab_seconds(LAB_ECHO_TIME, p[LAB_ECHO_TIME]) * SYNTH_RATE);
}

/* the step at a jump of a saw or square is rounded off, or high notes whistle with tones that are not theirs */
static float blep(float t, float dt)
{
    if (t < dt) {
        t /= dt;
        return t + t - t * t - 1.0f;
    }
    if (t > 1.0f - dt) {
        t = (t - 1.0f) / dt;
        return t * t + t + t + 1.0f;
    }
    return 0;
}

static float wave(struct synth *s, int kind, float ph, float dt)
{
    switch (kind) {
    case LAB_SAW: return 2.0f * ph - 1.0f - blep(ph, dt);
    case LAB_SQUARE: {
        float half = ph + 0.5f >= 1.0f ? ph - 0.5f : ph + 0.5f;
        return (ph < 0.5f ? 1.0f : -1.0f) + blep(ph, dt) - blep(half, dt);
    }
    case LAB_TRIANGLE: return ph < 0.5f ? 4.0f * ph - 1.0f : 3.0f - 4.0f * ph;
    case LAB_NOISE:
        s->noise ^= s->noise << 13;
        s->noise ^= s->noise >> 17;
        s->noise ^= s->noise << 5;
        return (float)(int32_t)s->noise * (1.0f / 2147483648.0f);
    default: return sine(ph);
    }
}

static float lab_frame(struct synth *s, struct voice *v, float pitch)
{
    const uint8_t *p = s->patch.p;
    if (!v->held && !v->pedal) {
        v->level *= s->lab_rel;
        if (v->level < 0.001f)
            v->on = false;
    } else if (v->stage == 0) {
        v->level += s->lab_att;
        if (v->level >= 1.0f)
            v->level = 1.0f, v->stage = 1;
    } else {
        float to = p[LAB_SUSTAIN] / 100.0f;
        v->level = to + (v->level - to) * s->lab_dec;
    }
    float mix = p[LAB_MIX] / 100.0f, out = 0;
    for (int k = 0; k < 2; k++) {
        float dt = v->inc[0] * pitch * (k ? s->lab_detune : 1.0f);
        dt = dt > 0.45f ? 0.45f : dt;
        out += wave(s, p[k ? LAB_WAVE2 : LAB_WAVE1], v->ph[k], dt) * (k ? mix : 1.0f - mix);
        v->ph[k] += dt;
        v->ph[k] -= (float)(int)v->ph[k];
    }
    float a1 = 1.0f / (1.0f + s->lab_g * (s->lab_g + s->lab_k)), a2 = s->lab_g * a1, a3 = s->lab_g * a2;
    float v3 = out - v->ic2, v1 = a1 * v->ic1 + a2 * v3, v2 = v->ic2 + a2 * v->ic1 + a3 * v3;
    v->ic1 = 2.0f * v1 - v->ic1 + 1e-18f;
    v->ic2 = 2.0f * v2 - v->ic2 + 1e-18f;
    return v2 * v->level;
}

struct synth *synth_new(void)
{
    for (int i = 0; i <= TAB; i++)
        g_sin[i] = (float)sin(TWO_PI * i / TAB);
    struct synth *s = calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    s->volume = 0.8f;
    s->noise = 0x9e3779b9u;
    s->reverb = true;
    synth_set_patch(s, &(struct synth_patch){ { LAB_SAW, LAB_SQUARE, 30, 53, 65, 25, 2, 40, 70, 30, 40, 0, 0, 30, 0 } });
    static const int combs[4] = { 1557, 1617, 1491, 1422 }, alls[2] = { 556, 441 };
    for (int c = 0; c < 2; c++) {
        for (int i = 0; i < 4; i++)
            s->comb[c][i].len = combs[i] + c * 23;      /* the two sides differ a little: width */
        for (int i = 0; i < 2; i++)
            s->ap[c][i].len = alls[i] + c * 23;
    }
    return s;
}

void synth_free(struct synth *s) { free(s); }

const char *synth_inst_name(int inst)
{
    static const char *const names[SYNTH_INSTRUMENTS] = { "E-Piano", N_("Piano"), N_("Organ") };
    return inst >= 0 && inst < SYNTH_INSTRUMENTS ? names[inst] : "";
}

void synth_set_font(struct synth *s, const struct sf2 *font) { s->font = font; }
void synth_set_program(struct synth *s, int program) { s->program = program; }
void synth_pan(struct synth *s, int pan) { s->next_pan = pan < -100 ? -100 : pan > 100 ? 100 : pan; }

void synth_set_instrument(struct synth *s, int inst)
{
    if (inst >= 0 && inst <= SYNTH_LAB)
        s->inst = inst;
}

static struct voice *voice_for(struct synth *s, int note)
{
    struct voice *best = NULL;
    for (int i = 0; i < SYNTH_VOICES; i++)          /* the same note again takes its own voice */
        if (s->v[i].on && s->v[i].note == note && s->v[i].inst == s->inst)
            return &s->v[i];
    for (int i = 0; i < SYNTH_VOICES; i++)
        if (!s->v[i].on)
            return &s->v[i];
    for (int i = 0; i < SYNTH_VOICES; i++) {        /* all busy: the oldest released one, else the oldest */
        struct voice *v = &s->v[i];
        if (!best || (best->held && !v->held) || (best->held == v->held && v->age < best->age))
            best = v;
    }
    return best;
}

static void partial(struct voice *v, double hz, double amp, double decay_s)
{
    if (v->n >= PARTIALS || hz >= SYNTH_RATE * 0.45)
        return;
    v->inc[v->n] = (float)(hz / SYNTH_RATE);
    v->amp[v->n] = (float)amp;
    v->mul[v->n] = decay_s > 0 ? decay_per_frame(decay_s) : 1.0f;
    v->n++;
}

/* -100 dB in `seconds` */
static float fall(float seconds)
{
    return (float)pow(10.0, -5.0 / (seconds * SYNTH_RATE));
}

static void sampled_on(struct synth *s, int note, int velocity, int program)
{
    struct sf2_region r[SF2_LAYERS];
    int n = sf2_regions(s->font, program, note, velocity, r, SF2_LAYERS);
    for (int i = 0; i < SYNTH_VOICES; i++)          /* the same key again: what still sounds of it is let go */
        if (s->v[i].on && s->v[i].note == note && s->v[i].inst == SYNTH_SAMPLED && s->v[i].prog == program && s->v[i].back == s->tag)
            s->v[i].held = s->v[i].pedal = false;
    float vel = (float)velocity / 127.0f;
    for (int k = 0; k < n; k++) {
        struct voice *v = voice_for(s, -1);
        memset(v, 0, sizeof(*v));
    v->pan = s->next_pan;
        v->on = v->held = true;
        v->note = note;
        v->inst = SYNTH_SAMPLED;
        v->prog = program;
        v->age = ++s->age;
        v->vel = vel;
        v->rel = 1.0f;
        v->r = r[k];
        v->back = s->tag;
        v->oneshot = (program >> 7) == 1;                          /* (a drum bank) */
        if (v->oneshot)
            v->r.loop = 0;
        v->wait = r[k].delay * SYNTH_RATE;
        v->attack_step = 1.0f / (r[k].attack * SYNTH_RATE);
        v->decay_mul = fall(r[k].decay);
        v->release_mul = fall(r[k].release < 0.08f ? 0.08f : r[k].release);
        float cut = r[k].cutoff * (0.25f + 0.75f * vel);    /* a soft touch is also a dull one */
        v->lp = cut >= SYNTH_RATE * 0.4f ? 1.0f : (float)(1.0 - exp(-TWO_PI * cut / SYNTH_RATE));
        float amp = r[k].gain * (0.08f + 0.92f * vel * vel) * 3.0f / 32768.0f;
        v->amp_l = amp * (1.0f - r[k].pan);
        v->amp_r = amp * (1.0f + r[k].pan);
    }
}

/* one frame of a recorded voice into *l and *r */
static void sampled_frame(struct voice *v, float pitch, float *l, float *r)
{
    bool released = !v->held && !v->pedal && !v->oneshot;
    if (released) {
        v->rel *= v->release_mul;
    } else if (v->stage == 0) {
        if ((v->wait -= 1.0f) <= 0)
            v->stage = 1;
        return;
    }
    if (v->stage <= 1) {
        v->level += v->attack_step;
        if (v->level >= 1.0f) {
            v->level = 1.0f;
            v->stage = 2;
            v->wait = v->r.hold * SYNTH_RATE;
        }
    } else if (v->stage == 2) {
        if ((v->wait -= 1.0f) <= 0)
            v->stage = 3;
    } else if (v->level > v->r.sustain) {
        v->level *= v->decay_mul;
    }
    bool loop = v->r.loop == 1 || (v->r.loop == 3 && !released);
    uint32_t i = (uint32_t)v->at, j = i + 1;
    if (loop && j >= v->r.loop_end)
        j = v->r.loop_start;
    if (j >= v->r.length)
        j = i;
    float frac = (float)(v->at - i);
    float x = v->r.data[i] + (v->r.data[j] - v->r.data[i]) * frac;
    v->low += (x - v->low) * v->lp;
    x = v->low * v->level * v->rel;
    *l += x * v->amp_l;
    *r += x * v->amp_r;
    v->at += v->r.step / SYNTH_RATE * pitch;
    if (loop && v->at >= v->r.loop_end)
        v->at = v->r.loop_start + fmod(v->at - v->r.loop_start, v->r.loop_end - v->r.loop_start);
    else if (v->at >= v->r.length)
        v->on = false;
    if (v->rel < 0.001f || (v->stage == 3 && v->level < 0.001f))
        v->on = false;
}

void synth_drum(struct synth *s, int note, int velocity)
{
    if (note < 0 || note > 127 || velocity <= 0)
        return;
    if (note == 42 || note == 44)                   /* closing the hi-hat stops the open one */
        for (int i = 0; i < SYNTH_VOICES; i++)
            if (s->v[i].on && s->v[i].inst == SYNTH_DRUMS && s->v[i].note == 46)
                s->v[i].on = false;
    struct voice *v = voice_for(s, -1);
    memset(v, 0, sizeof(*v));
    v->pan = s->next_pan;
    v->on = true;
    v->inst = SYNTH_DRUMS;
    v->note = note;
    v->age = ++s->age;
    v->vel = (float)(velocity > 127 ? 127 : velocity) / 127.0f;
    float tone = 0, to = 0, sweep = 1, ta = 0, td = 0.1f, na = 0, nd = 0.1f;    /* seconds: the time to 1/e */
    switch (note) {
    case 35: case 36: tone = 160; to = 46; sweep = 0.035f; ta = 1.6f; td = 0.16f; na = 0.12f; nd = 0.004f; break;     /* bass drum */
    case 37: tone = 1700; to = 1700; ta = 0.6f; td = 0.012f; na = 0.3f; nd = 0.006f; v->bright = 1; break;           /* side stick */
    case 38: case 40: tone = note == 38 ? 190 : 230; to = tone * 0.8f; sweep = 0.03f; ta = 0.6f; td = 0.06f; na = 0.9f; nd = 0.09f; v->bright = 1; break;
    case 39: na = 1.0f; nd = 0.008f; v->bright = 1; v->bursts = 3; break;                                            /* clap */
    case 42: case 44: na = 0.55f; nd = note == 42 ? 0.025f : 0.018f; v->bright = 2; break;                           /* hi-hat */
    case 46: na = 0.45f; nd = 0.18f; v->bright = 2; break;
    case 49: case 52: case 55: case 57: na = 0.4f; nd = 0.65f; ta = 0.25f; td = 0.5f; tone = 420; v->bright = 2; v->metal = true; break;   /* crash */
    case 51: case 53: case 59: na = 0.07f; nd = 0.25f; ta = 0.3f; td = 0.45f; tone = note == 53 ? 760 : 540; v->bright = 2; v->metal = true; break;  /* ride */
    case 76: case 77: tone = note == 76 ? 1750 : 1150; to = tone; ta = note == 76 ? 1.3f : 0.9f; td = 0.012f; break;   /* wood blocks: the metronome */
    case 56: tone = 560; to = 560; ta = 0.5f; td = 0.08f; v->metal = true; break;                                    /* cowbell */
    case 54: case 69: case 70: na = 0.4f; nd = 0.07f; v->bright = 2; break;                                          /* tambourine, shakers */
    default:                                        /* toms and whatever else: higher up the keys, higher the drum */
        tone = note >= 41 && note <= 50 ? 80.0f + (float)(note - 41) * 17.0f : 200.0f + (float)(note % 24) * 25.0f;
        to = tone * 0.65f; sweep = 0.08f; ta = 1.0f; td = 0.14f; na = 0.1f; nd = 0.02f;
        break;
    }
    v->tone_hz = tone;
    v->tone_end = to > 0 ? to : tone;
    v->sweep = decay_per_frame(sweep);
    v->tone_amp = ta;
    v->tone_mul = decay_per_frame(td);
    v->noise_amp = na;
    v->noise_mul = decay_per_frame(nd);
}

static float drum_frame(struct synth *s, struct voice *v)
{
    static const float metal[6] = { 1.0f, 1.342f, 1.618f, 1.945f, 2.336f, 2.712f };
    float out = 0;
    if (v->tone_amp > 0.0005f) {
        if (v->metal) {
            float m = 0;
            for (int k = 0; k < 6; k++) {
                m += v->ph[k] < 0.5f ? 1.0f : -1.0f;
                v->ph[k] += v->tone_hz * metal[k] / SYNTH_RATE;
                v->ph[k] -= (float)(int)v->ph[k];
            }
            out = m * v->tone_amp * (1.0f / 6.0f);
        } else {
            out = sine(v->ph[0]) * v->tone_amp;
            v->ph[0] += v->tone_hz / SYNTH_RATE;
            v->ph[0] -= (float)(int)v->ph[0];
            v->tone_hz = v->tone_end + (v->tone_hz - v->tone_end) * v->sweep;
        }
        v->tone_amp *= v->tone_mul;
    }
    s->noise ^= s->noise << 13;
    s->noise ^= s->noise >> 17;
    s->noise ^= s->noise << 5;
    float n = (float)(int32_t)s->noise * (1.0f / 2147483648.0f);
    float d1 = (n - v->prev) * 0.7f, d2 = (d1 - v->prev2) * 0.7f;
    float hiss = v->bright == 0 ? n : v->bright == 1 ? d1 : d2;
    v->prev = n;
    v->prev2 = d1;
    out += hiss * v->noise_amp;
    v->noise_amp *= v->noise_mul;
    v->t += 1.0f / SYNTH_RATE;
    if (v->bursts && v->t >= 0.011f) {              /* many hands, not quite together */
        v->t = 0;
        v->noise_amp = 1.0f;
        if (--v->bursts == 0)
            v->noise_mul = decay_per_frame(0.09);
    }
    if (v->tone_amp < 0.001f && v->noise_amp < 0.001f && !v->bursts)
        v->on = false;
    return out;
}

void synth_note_on_program(struct synth *s, int note, int velocity, int program)
{
    if (note < 0 || note > 127 || velocity <= 0 || !s->font || program < 0 || program >= 0xFFF0)
        return;
    sampled_on(s, note, velocity > 127 ? 127 : velocity, program);
}

void synth_note_on(struct synth *s, int note, int velocity)
{
    if (note < 0 || note > 127)
        return;
    if (velocity <= 0) {
        synth_note_off(s, note);
        return;
    }
    if (s->inst == SYNTH_SAMPLED) {
        sampled_on(s, note, velocity > 127 ? 127 : velocity, s->program);
        return;
    }
    if (s->inst == SYNTH_DRUMS) {
        synth_drum(s, note, velocity);
        return;
    }
    struct voice *v = voice_for(s, note);
    memset(v, 0, sizeof(*v));
    v->pan = s->next_pan;
    v->on = v->held = true;
    v->note = note;
    v->inst = s->inst;
    v->age = ++s->age;
    v->vel = (float)(velocity > 127 ? 127 : velocity) / 127.0f;
    v->rel = 1.0f;
    double hz = 440.0 * pow(2.0, (note - 69) / 12.0);
    double ring = pow(2.0, (60 - note) / 24.0);     /* low strings ring longer */
    double hard = v->vel;
    switch (v->inst) {
    case SYNTH_EPIANO:
        partial(v, hz, 1.0, 2.6 * ring);            /* carrier */
        partial(v, hz, 0.0, 0);                     /* modulator (phase only) */
        partial(v, hz * 14.0, 0.08 * hard, 0.08);   /* the tine's click */
        v->index = (float)(0.08 + 0.30 * hard * hard);
        v->index_mul = decay_per_frame(0.9 * ring);
        break;
    case SYNTH_PIANO: {
        const double stiff = 0.0004;
        for (int k = 1; k <= PARTIALS / 2 + 2; k++) {
            double f = hz * k * sqrt(1.0 + stiff * k * k);
            double a = pow(1.0 / k, 2.1 - 1.2 * hard);
            partial(v, f, a * 0.55, 2.2 * ring / (1.0 + 0.45 * (k - 1)));
            if (k <= 2)
                partial(v, f * 1.0009, a * 0.35, 4.5 * ring / k);   /* a second string, a hair sharp: beating and a long tail */
        }
        break;
    }
    case SYNTH_ORGAN: {
        static const double ratio[] = { 0.5, 1.0, 1.5, 2.0, 3.0, 4.0, 6.0, 8.0 };
        static const double level[] = { 0.55, 0.9, 0.35, 0.55, 0.22, 0.30, 0.10, 0.14 };
        for (int k = 0; k < 8; k++)
            partial(v, hz * ratio[k], level[k] * 0.4, 0);
        v->vel = 0.75f;                             /* an organ does not care how hard */
        break;
    }
    case SYNTH_LAB:
        v->inc[0] = (float)(hz / SYNTH_RATE);
        break;
    default: break;
    }
}

void synth_note_off(struct synth *s, int note)
{
    for (int i = 0; i < SYNTH_VOICES; i++) {
        struct voice *v = &s->v[i];
        if (v->on && v->held && v->note == note && !v->back) {
            v->held = false;
            v->pedal = s->sustain;
        }
    }
}

void synth_back_on(struct synth *s, int note, int velocity, int program)
{
    s->tag = true;
    synth_note_on_program(s, note, velocity, program);
    s->tag = false;
}

void synth_back_off(struct synth *s, int note)
{
    for (int i = 0; i < SYNTH_VOICES; i++)
        if (s->v[i].on && s->v[i].held && s->v[i].back && s->v[i].note == note)
            s->v[i].held = false;               /* (the pedal is the player's) */
}

void synth_sustain(struct synth *s, bool down)
{
    s->sustain = down;
    if (!down)
        for (int i = 0; i < SYNTH_VOICES; i++)
            s->v[i].pedal = false;
}

void synth_bend(struct synth *s, int value) { s->bend = (float)value / 8192.0f * 2.0f; }
void synth_mod(struct synth *s, int value) { s->mod = (float)value / 127.0f; }
void synth_volume(struct synth *s, int percent) { s->volume = (float)(percent < 0 ? 0 : percent > 100 ? 100 : percent) / 100.0f; }
void synth_reverb(struct synth *s, bool on) { s->reverb = on; }

void synth_all_off(struct synth *s)
{
    s->sustain = false;
    s->bend = 0;
    for (int i = 0; i < SYNTH_VOICES; i++)
        s->v[i].held = s->v[i].pedal = false;
}

int synth_sounding(const struct synth *s)
{
    int n = 0;
    for (int i = 0; i < SYNTH_VOICES; i++)
        n += s->v[i].on;
    return n;
}

static float voice_frame(struct voice *v, float pitch)
{
    float out = 0;
    if (v->inst == SYNTH_EPIANO) {
        float m = sine(v->ph[1]) * v->index;
        out = sine(v->ph[0] + m + 1.0f) * v->amp[0];
        if (v->n > 2) {
            out += sine(v->ph[2]) * v->amp[2];
            v->amp[2] *= v->mul[2];
        }
        v->amp[0] *= v->mul[0];
        v->index *= v->index_mul;
    } else {
        for (int k = 0; k < v->n; k++) {
            out += sine(v->ph[k]) * v->amp[k];
            v->amp[k] *= v->mul[k];
        }
    }
    for (int k = 0; k < v->n; k++) {
        v->ph[k] += v->inc[k] * pitch;
        if (v->ph[k] >= 1.0f)
            v->ph[k] -= (float)(int)v->ph[k];
    }
    return out;
}

static float reverb_side(struct synth *s, int c, float in)
{
    float out = 0;
    for (int i = 0; i < 4; i++) {
        struct comb *k = &s->comb[c][i];
        float y = k->buf[k->pos];
        k->low += (y - k->low) * 0.6f;                  /* the tail loses its treble */
        k->buf[k->pos] = in + k->low * 0.80f + 1e-18f;
        k->pos = (k->pos + 1) % k->len;
        out += y;
    }
    for (int i = 0; i < 2; i++) {
        struct allpass *a = &s->ap[c][i];
        float y = a->buf[a->pos];
        a->buf[a->pos] = out + y * 0.5f;
        a->pos = (a->pos + 1) % a->len;
        out = y - out;
    }
    return out;
}

void synth_render(struct synth *s, int16_t *out, size_t frames)
{
    const float up = (float)(1.0 / (ATTACK_S * SYNTH_RATE));
    const float rel_piano = decay_per_frame(0.09), rel_organ = decay_per_frame(0.015);
    float bend = powf(2.0f, s->bend / 12.0f);
    for (size_t f = 0; f < frames; f++) {
        s->lfo += 6.2f / SYNTH_RATE;
        if (s->lfo >= 1.0f)
            s->lfo -= 1.0f;
        float wob = sine(s->lfo);
        float pitch = bend * (1.0f + wob * s->mod * 0.012f);
        float left = 0, right = 0, lab = 0, lab_pitch = bend * (1.0f + wob * s->mod * 0.012f);
        {
            const uint8_t *p = s->patch.p;
            s->lab_lfo += (0.2f + 14.0f * p[LAB_LFO_RATE] * p[LAB_LFO_RATE] / 10000.0f) / SYNTH_RATE;
            if (s->lab_lfo >= 1.0f)
                s->lab_lfo -= 1.0f;
            float swing = sine(s->lab_lfo) * p[LAB_LFO_DEPTH] / 100.0f;
            if (!p[LAB_LFO_TO])
                lab_pitch *= 1.0f + swing * 0.06f;
            if (!(f & 15)) {                            /* the filter's corner: 60 Hz .. 16 kHz */
                double cut = p[LAB_CUTOFF] / 100.0 + (p[LAB_LFO_TO] ? swing * 0.3 : 0);
                double hz = 60.0 * pow(2.0, 8.06 * (cut < 0 ? 0 : cut > 1 ? 1 : cut));
                s->lab_g = (float)tan(TWO_PI / 2 * hz / SYNTH_RATE);
            }
        }
        for (int i = 0; i < SYNTH_VOICES; i++) {
            struct voice *v = &s->v[i];
            if (!v->on)
                continue;
            float l0 = left, r0 = right;                /* what this voice adds is moved by its pan */
#define PAN_FIX do { if (v->pan) { float g = (float)v->pan * 0.01f; left = l0 + (left - l0) * (g > 0 ? 1.0f - g : 1.0f); right = r0 + (right - r0) * (g < 0 ? 1.0f + g : 1.0f); } } while (0)
            if (v->inst == SYNTH_DRUMS) {
                float d = drum_frame(s, v) * (0.2f + 0.8f * v->vel * v->vel);
                left += d;
                right += d;
                PAN_FIX;
                continue;
            }
            if (v->inst == SYNTH_SAMPLED) {
                sampled_frame(v, pitch, &left, &right);
                PAN_FIX;
                continue;
            }
            if (v->inst == SYNTH_LAB) {
                lab += lab_frame(s, v, lab_pitch) * (0.25f + 0.75f * v->vel * v->vel);
                continue;
            }
            if (v->env < 1.0f)
                v->env = v->env + up > 1.0f ? 1.0f : v->env + up;
            if (!v->held && !v->pedal)
                v->rel *= v->inst == SYNTH_ORGAN ? rel_organ : rel_piano;
            float x = voice_frame(v, v->inst == SYNTH_ORGAN ? pitch * (1.0f + wob * 0.0025f) : pitch);
            x *= v->env * v->rel * (0.25f + 0.75f * v->vel * v->vel);
            float pan = (float)(v->note - 60) / 120.0f;  /* low notes a little to the left, as at the piano */
            pan = pan < -0.3f ? -0.3f : pan > 0.3f ? 0.3f : pan;
            left += x * (1.0f - pan);
            right += x * (1.0f + pan);
            PAN_FIX;
            v->t += 1.0f / SYNTH_RATE;
            float loud = 0;
            for (int k = 0; k < v->n; k++)
                loud += v->amp[k];
            if (v->rel < 0.001f || (v->t > 0.1f && loud < 0.002f))
                v->on = false;
        }
        {                                               /* the lab's own echo */
            int from = s->echo_pos - s->echo_len;
            float back = s->echo[from < 0 ? from + SYNTH_RATE : from];
            float fb = s->patch.p[LAB_ECHO_FB] / 100.0f * 0.85f;
            s->echo[s->echo_pos] = lab + back * fb + 1e-18f;
            s->echo_pos = (s->echo_pos + 1) % SYNTH_RATE;
            lab = (lab + (s->patch.p[LAB_ECHO_FB] ? back * 0.6f : 0)) * 0.8f;
            left += lab;
            right += lab;
        }
        left *= 0.28f;
        right *= 0.28f;
        if (s->reverb) {
            float send = (left + right) * 0.5f * 0.12f;
            float wl = reverb_side(s, 0, send), wr = reverb_side(s, 1, send);
            left += wl * 0.35f;
            right += wr * 0.35f;
        }
        left *= s->volume;
        right *= s->volume;
        left = left / (1.0f + 0.25f * fabsf(left));      /* many keys at once are pressed down softly, not clipped */
        right = right / (1.0f + 0.25f * fabsf(right));
        left = left > 1.0f ? 1.0f : left < -1.0f ? -1.0f : left;
        right = right > 1.0f ? 1.0f : right < -1.0f ? -1.0f : right;
        out[2 * f] = (int16_t)(left * 32000.0f);
        out[2 * f + 1] = (int16_t)(right * 32000.0f);
    }
}
