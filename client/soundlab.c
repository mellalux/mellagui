/* soundlab.c - see soundlab.h. */
#include "soundlab.h"

#include <stdio.h>

#include "theme.h"
#include "../src/lang.h"

const struct synth_patch soundlab_presets[SOUNDLAB_PRESETS] = {
    /*  wave1, wave2, mix, detune, cut, reso, a, d, s, r, lfo rate, depth, to, echo time, fb */
    { { LAB_SAW, LAB_SQUARE, 45, 0, 38, 35, 0, 30, 45, 12, 40, 0, 0, 30, 0 } },                 /* bass: the second an octave down */
    { { LAB_SQUARE, LAB_SAW, 40, 57, 72, 30, 3, 35, 70, 22, 62, 14, 0, 38, 35 } },              /* lead */
    { { LAB_SAW, LAB_SAW, 50, 59, 48, 15, 55, 60, 80, 65, 18, 35, 1, 55, 30 } },                /* pad */
    { { LAB_SINE, LAB_SINE, 45, 100, 100, 0, 1, 10, 100, 8, 68, 8, 0, 30, 0 } },                /* organ: and the octave above */
};

static const char *const preset_names[SOUNDLAB_PRESETS] = { N_("BASS"), N_("LEAD"), N_("PAD"), N_("ORGAN") };
static const char *const wave_names[LAB_WAVES] = { N_("SINE"), N_("SAW"), N_("SQR"), N_("TRI"), N_("NOISE") };

struct box { int x, y, w, h; };

static bool in(struct box b, int x, int y) { return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h; }

static struct box top_box(const struct wlcard *c, int k)        /* presets 0..3, slots 4..7, SAVE 8 */
{
    return (struct box){ c->x + 16 + k * 68 + (k >= 4 ? 6 : 0) + (k >= 8 ? 6 : 0), c->y + 40, 64, 26 };
}

static struct box wave_box(const struct wlcard *c, int osc, int k)
{
    return (struct box){ c->x + 68 + k * 49, c->y + 192 + osc * 34, 46, 26 };
}

/* the sliders: which column, which row */
static const struct { int param, col, y; const char *name; } sliders[] = {
    { LAB_MIX, 0, 266, N_("MIX") }, { LAB_DETUNE, 0, 292, N_("DETUNE") }, { LAB_CUTOFF, 0, 334, N_("CUTOFF") }, { LAB_RESO, 0, 360, N_("RESO") },
    { LAB_LFO_RATE, 1, 306, N_("LFO RATE") }, { LAB_LFO_DEPTH, 1, 332, N_("LFO DEPTH") }, { LAB_ECHO_TIME, 1, 392, N_("ECHO TIME") }, { LAB_ECHO_FB, 1, 418, N_("REPEATS") },
};
#define SLIDERS ((int)(sizeof(sliders) / sizeof(sliders[0])))

static struct box slider_box(const struct wlcard *c, int i)     /* the track */
{
    return (struct box){ c->x + (sliders[i].col ? 414 : 92), c->y + sliders[i].y, 178, 18 };
}

static struct box lfo_to_box(const struct wlcard *c) { return (struct box){ c->x + 414, c->y + 356, 120, 26 }; }
static struct box env_box(const struct wlcard *c) { return (struct box){ c->x + 330, c->y + 192, 294, 100 }; }
static struct box close_box(const struct wlcard *c) { return (struct box){ c->x + c->w - 16 - 88, c->y + c->h - 40, 88, 28 }; }

/* the envelope's three points: end of the attack, end of the decay (its height the sustain), end of the release */
static void env_points(const struct wlcard *c, const struct synth_patch *p, int x[3], int y[3])
{
    struct box e = env_box(c);
    int part = (e.w - 24) / 4;                                  /* attack, decay, the held part, release */
    x[0] = e.x + 8 + p->p[LAB_ATTACK] * part / 100;
    x[1] = x[0] + 4 + p->p[LAB_DECAY] * part / 100;
    x[2] = x[1] + part + 4 + p->p[LAB_RELEASE] * part / 100;
    y[0] = e.y + 8;
    y[1] = e.y + e.h - 8 - p->p[LAB_SUSTAIN] * (e.h - 16) / 100;
    y[2] = e.y + e.h - 8;
}

static void label(struct wlwin *w, int x, int y, const char *s, uint32_t ink)
{
    wlwin_text_sized(w, x, y, tr(s), 0.8, false, ink, 340);
}

static void pill(struct wlwin *w, struct box b, const char *s, bool on)
{
    wlwin_round_fill(w, b.x, b.y, b.w, b.h, 6, on ? lm_theme.btn_blue : lm_theme.field);
    s = tr(s);
    int tw = wlwin_text_sized_w(w, s, 0.8, false);
    wlwin_text_sized(w, b.x + (b.w - tw) / 2, b.y + b.h / 2 - 7, s, 0.8, false, on ? lm_theme.text_bright : lm_theme.text_soft, b.w);
}

static void line(struct wlwin *w, int x0, int y0, int x1, int y1, uint32_t c)
{
    int dx = x1 - x0, dy = y1 - y0, n = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy) ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy);
    for (int i = 0; i <= n; i++)
        wlwin_fill(w, x0 + (n ? dx * i / n : 0), y0 + (n ? dy * i / n : 0), 2, 2, c);
}

void soundlab_paint(struct wlwin *w, const struct wlcard *c, const struct synth_patch *p, const bool used[SOUNDLAB_SLOTS], int slot,
                    const int16_t scope[SOUNDLAB_SCOPE], const char *msg)
{
    uint32_t ink = lm_theme.text_soft, dim = lm_theme.text_dim;
    for (int k = 0; k < SOUNDLAB_PRESETS; k++)
        pill(w, top_box(c, k), preset_names[k], false);
    for (int k = 0; k < SOUNDLAB_SLOTS; k++) {
        char s[16];
        snprintf(s, sizeof(s), used[k] ? "USER %d" : "( %d )", k + 1);
        pill(w, top_box(c, 4 + k), s, slot == k);
    }
    pill(w, top_box(c, 8), N_("SAVE"), false);
    /* the wave: from a place where it rises through zero, so that it stands still */
    struct box sc = { c->x + 16, c->y + 76, c->w - 32, 92 };
    wlwin_round_fill(w, sc.x, sc.y, sc.w, sc.h, 6, 0x0d1710u);
    wlwin_fill(w, sc.x + 4, sc.y + sc.h / 2, sc.w - 8, 1, 0x1f3a28u);
    int from = 0, peak = 2000;
    for (int i = 1; i < SOUNDLAB_SCOPE / 2; i++)
        if (scope[i - 1] < 0 && scope[i] >= 0) {
            from = i;
            break;
        }
    for (int i = 0; i < SOUNDLAB_SCOPE; i++)
        peak = scope[i] > peak ? scope[i] : -scope[i] > peak ? -scope[i] : peak;
    for (int x = 0, last = 0; x < sc.w - 8; x++) {
        int y = sc.y + sc.h / 2 - scope[from + x * (SOUNDLAB_SCOPE / 2) / (sc.w - 8)] * (sc.h / 2 - 6) / peak;
        if (x)
            line(w, sc.x + 3 + x, last, sc.x + 4 + x, y, 0x5fe08au);
        last = y;
    }
    label(w, c->x + 16, c->y + 176, tr("OSCILLATORS"), dim);
    for (int osc = 0; osc < 2; osc++) {
        label(w, c->x + 16, c->y + 198 + osc * 34, osc ? tr("OSC 2") : tr("OSC 1"), ink);
        for (int k = 0; k < LAB_WAVES; k++)
            pill(w, wave_box(c, osc, k), wave_names[k], p->p[osc ? LAB_WAVE2 : LAB_WAVE1] == k);
    }
    label(w, c->x + 16, c->y + 318, tr("FILTER"), dim);
    label(w, c->x + 330, c->y + 176, tr("ENVELOPE  (pull the points)"), dim);
    for (int i = 0; i < SLIDERS; i++) {
        struct box b = slider_box(c, i);
        label(w, b.x - (sliders[i].col ? 84 : 76), b.y + 2, sliders[i].name, ink);
        int at = b.x + p->p[sliders[i].param] * (b.w - 12) / 100;
        wlwin_round_fill(w, b.x, b.y + 7, b.w, 4, 2, lm_theme.field);
        wlwin_round_fill(w, b.x, b.y + 7, at - b.x + 6, 4, 2, lm_theme.accent);
        wlwin_round_fill(w, at, b.y + 2, 12, 14, 6, lm_theme.text_bright);
    }
    label(w, c->x + 330, c->y + 362, tr("LFO TO"), ink);
    pill(w, lfo_to_box(c), p->p[LAB_LFO_TO] ? N_("FILTER") : N_("PITCH"), false);
    struct box e = env_box(c);
    wlwin_round_fill(w, e.x, e.y, e.w, e.h, 6, lm_theme.field);
    int x[3], y[3], part = (e.w - 24) / 4;
    env_points(c, p, x, y);
    line(w, e.x + 8, y[2], x[0], y[0], lm_theme.accent);
    line(w, x[0], y[0], x[1], y[1], lm_theme.accent);
    line(w, x[1], y[1], x[1] + part, y[1], lm_theme.accent);
    line(w, x[1] + part, y[1], x[2], y[2], lm_theme.accent);
    for (int k = 0; k < 3; k++)
        wlwin_round_fill(w, x[k] - 5, y[k] - 5, 11, 11, 5, lm_theme.text_bright);
    if (msg && msg[0])
        wlwin_text(w, c->x + 16, c->y + c->h - 34, msg, 1, lm_theme.error, c->w - 130);
    else
        label(w, c->x + 16, c->y + c->h - 30, tr("Play the keys while you turn the sound. Esc closes."), dim);
    struct box cl = close_box(c);
    wlcard_drop(w, cl.x, cl.y, cl.w, cl.h, lm_theme.btn_grey, false, false, tr("Close"), lm_theme.text_bright);
}

bool soundlab_drag(const struct wlcard *c, int x, int y, struct synth_patch *p, int drag)
{
    struct synth_patch was = *p;
    if (drag >= 0 && drag < SLIDERS) {
        struct box b = slider_box(c, drag);
        p->p[sliders[drag].param] = (uint8_t)LM_CLAMP((x - b.x - 6) * 100 / (b.w - 12), 0, 100);
    } else if (drag >= SLIDERS && drag < SLIDERS + 3) {
        struct box e = env_box(c);
        int part = (e.w - 24) / 4, px[3], py[3], k = drag - SLIDERS;
        env_points(c, p, px, py);
        if (k == 0)
            p->p[LAB_ATTACK] = (uint8_t)LM_CLAMP((x - e.x - 8) * 100 / part, 0, 100);
        if (k == 1) {
            p->p[LAB_DECAY] = (uint8_t)LM_CLAMP((x - px[0] - 4) * 100 / part, 0, 100);
            p->p[LAB_SUSTAIN] = (uint8_t)LM_CLAMP((e.y + e.h - 8 - y) * 100 / (e.h - 16), 0, 100);
        }
        if (k == 2)
            p->p[LAB_RELEASE] = (uint8_t)LM_CLAMP((x - px[1] - part - 4) * 100 / part, 0, 100);
    }
    for (int i = 0; i < LAB_PARAMS; i++)
        if (was.p[i] != p->p[i])
            return true;
    return false;
}

int soundlab_press(const struct wlcard *c, int x, int y, struct synth_patch *p, int *drag, int *arg)
{
    *drag = -1;
    *arg = 0;
    for (int k = 0; k < 9; k++)
        if (in(top_box(c, k), x, y)) {
            *arg = k < 4 ? k : k - 4;
            return k < 4 ? LABACT_PRESET : k < 8 ? LABACT_SLOT : LABACT_SAVE;
        }
    for (int osc = 0; osc < 2; osc++)
        for (int k = 0; k < LAB_WAVES; k++)
            if (in(wave_box(c, osc, k), x, y)) {
                p->p[osc ? LAB_WAVE2 : LAB_WAVE1] = (uint8_t)k;
                return LABACT_CHANGED;
            }
    if (in(lfo_to_box(c), x, y)) {
        p->p[LAB_LFO_TO] = !p->p[LAB_LFO_TO];
        return LABACT_CHANGED;
    }
    if (in(close_box(c), x, y))
        return LABACT_CLOSE;
    for (int i = 0; i < SLIDERS; i++)
        if (in(slider_box(c, i), x, y)) {
            *drag = i;
            return soundlab_drag(c, x, y, p, i) ? LABACT_CHANGED : LABACT_NONE;
        }
    int px[3], py[3], best = -1, far = 14 * 14;
    env_points(c, p, px, py);
    for (int k = 0; k < 3; k++) {
        int d = (x - px[k]) * (x - px[k]) + (y - py[k]) * (y - py[k]);
        if (d < far)
            far = d, best = k;
    }
    if (best >= 0)
        *drag = SLIDERS + best;
    return LABACT_NONE;
}

void soundlab_at(const struct wlcard *c, int what, int k, int *x, int *y)
{
    struct box b = what == 0 ? top_box(c, k) : what == 1 ? top_box(c, 4 + k) : what == 2 ? top_box(c, 8) : what == 3 ? close_box(c) :
                   wave_box(c, 0, k);
    if (what == 5)
        for (int i = 0; i < SLIDERS; i++)
            if (sliders[i].param == k)
                b = slider_box(c, i);
    *x = b.x + b.w / 2;
    *y = b.y + b.h / 2;
}
