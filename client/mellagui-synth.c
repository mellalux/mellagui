/* mellagui-synth - a keyboard instrument: three sounds (synth.c), played with the computer's keys, the pointer and MIDI keyboards (midi.c).
 *
 *   mellagui-synth [--size WxH] [--song N] [--mode listen|wait|play] [FILE.mid] | --selftest
 *
 * Songs (song.c: built-in ones and MIDI files) are learnt with lesson.c: their notes fall onto the keys.
 *
 * The sound is made in a thread of its own and written to pw-cat (else paplay, else aplay; $MELLAGUI_SYNTH_PLAYER names another program that reads raw
 * S16_LE stereo 48000 Hz on its input, "none" = silence) through a pipe kept as small as the system allows, so that a key is heard at once. The same
 * thread reads the MIDI keyboards: every /dev/snd/midiC*D*, looked for once a second, so one can be plugged in while the program runs
 * ($MELLAGUI_SYNTH_MIDI names one file or FIFO instead: the tests). $MELLAGUI_SYNTH_DUMP: the window's state as text.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "accomp.h"
#include "cliutil.h"
#include "font.h"
#include "keymap.h"
#include "lesson.h"
#include "metrics.h"
#include "midi.h"
#include "pathcomp.h"
#include "protocol.h"
#include "sf2.h"
#include "song.h"
#include "synth.h"
#include "theme.h"
#include "util.h"
#include "wlc.h"
#include "wlcard.h"
#include "wlhelp.h"
#include "wlpicker.h"
#include "staffview.h"
#include "soundlab.h"
#include "gmnames.h"
#include "writer.h"
#include "wlsbar.h"
#include "wltext.h"
#include "wlwin.h"
#include "../src/lang.h"

#define NOTE_LO 36                  /* the keys shown: C2 .. C7, a keyboard of 61 */
#define NOTE_HI 96
#define BASE_MIN 36                 /* the lowest note of the computer's bottom row */
#define BASE_MAX 72
#define BLOCK 256
#define MIDI_MAX 4
#define VELOCITY_KEYS 90
#define BAR_MIN 198                 /* the instrument's panel is at least as tall as the display */
#define CAT_BUTTONS 18             /* (the first eighteen have their numbers among the buttons; the variations' is B_VAR, after the others) */
#define CATS 19                    /* the sound groups: sixteen of General MIDI, the drum kits, the program's own */
#define CAT_DRUMS 16
#define CAT_OWN 17
#define CAT_VAR 18                 /* all the variations of the font, in one list */
#define MAXV 128                   /* voices of one group (the drum kits are the most) */
#define ROWS 8                     /* lines of the display's list, in two columns */
#define NO_VOICE (-100)
#define VOICE_LAB (-5)              /* the sound being made */
#define VOICE_USER (-6)             /* -6 .. -9: the saved ones */
#define LOOK_MS 4000               /* how much of the song is in the falling notes' picture */
#define STAT_H 26

enum { SRC_KEYS = 1, SRC_MOUSE = 2, SRC_MIDI = 4, SRC_SONG = 8 };
enum { B_REVERB, B_DOWN, B_UP, B_KNOB, B_PREV, B_NEXT,
       B_SONG, B_LISTEN, B_WAIT, B_PLAY, B_START, B_RESTART, B_HANDS, B_TEMPO, B_LOOP, B_CLICK, B_STAFF, B_LAB, B_WRITE, B_HELP, B_WORDS,
       B_CAT, B_ROW = B_CAT + CAT_BUTTONS, B_COUNT = B_ROW + ROWS, B_BAND = B_COUNT, B_VAR, B_ACC, B_STYLE, B_ACV, B_ABV, B_ALL };      /* (B_BAND after the rows: the others keep their numbers) */
enum { VIEW_VOICES, VIEW_SONGS };
enum { G_MASTER, G_OCTAVE, G_SOUNDS, G_MODE, G_HAND, G_VOICE, G_SONG, G_TEMPO, G_VIEW, G_LABF, G_SHOW, G_HELP, G_ACC, G_COUNT };
struct place { bool set; int anchor, dx, y; };     /* a dragged frame: x from the left edge (anchor 0), the middle (1) or the right edge (2) */

/* the computer's keys (evdev codes: places, not letters) as semitones above the base */
static const struct { uint16_t code; int8_t semi; char cap; } g_keys[] = {
    { 44, 0, 'Z' }, { 31, 1, 'S' }, { 45, 2, 'X' }, { 32, 3, 'D' }, { 46, 4, 'C' }, { 47, 5, 'V' }, { 34, 6, 'G' }, { 48, 7, 'B' }, { 35, 8, 'H' },
    { 49, 9, 'N' }, { 36, 10, 'J' }, { 50, 11, 'M' },
    { 16, 12, 'Q' }, { 3, 13, '2' }, { 17, 14, 'W' }, { 4, 15, '3' }, { 18, 16, 'E' }, { 19, 17, 'R' }, { 6, 18, '5' }, { 20, 19, 'T' }, { 7, 20, '6' },
    { 21, 21, 'Y' }, { 8, 22, '7' }, { 22, 23, 'U' }, { 23, 24, 'I' }, { 10, 25, '9' }, { 24, 26, 'O' }, { 11, 27, '0' }, { 25, 28, 'P' },
};
#define N_KEYS ((int)(sizeof(g_keys) / sizeof(g_keys[0])))

struct rect { int x, y, w, h; };

struct midi_dev { int fd; char path[256], name[48]; struct midi_parser parser; };

struct app {
    struct wlwin win;
    pthread_t audio;
    pthread_mutex_t lock;           /* synth, down[], sustain flags, midi_name, sound_err */
    struct synth *synth;
    struct sf2 *font;               /* NULL: none found */
    int program;
    struct place place[G_COUNT];
    int want_h;                     /* the panel's height as pulled by its lower edge; 0 = as the frames need */
    bool edge_down;
    int edge_dy;
    int drag;                       /* the frame being carried, -1 none */
    int drag_dx, drag_dy;           /* where it was taken hold of */
    bool click_on;                  /* the metronome */
    bool words, words_place;        /* the card of the words of the song being played */
    bool staff;                     /* the notes on a staff, not falling */
    bool lab;                       /* the Sound Lab card is open */
    struct synth_patch patch, user[SOUNDLAB_SLOTS];
    bool used[SOUNDLAB_SLOTS];
    int lab_slot;                   /* the own sound in use, -1 none */
    int lab_drag;
    int16_t scope[SOUNDLAB_SCOPE];  /* (the audio thread writes it, with the lock held) */
    char lab_msg[64];
    bool writing;                   /* notes are being written: the staff takes them, the tools float */
    struct score score;             /* (with the lock held: keys of a MIDI keyboard come on the audio thread) */
    int w_len, w_dot, w_acc, w_hand;            /* the tools */
    int w_drop;                                 /* 1 + the part square the pointer is over while a note or a selection is carried (0: none) */
    int w_pk_note;                              /* the note of the sound chooser's preview that sounds (0: none) */
    bool w_editing;                             /* the pitch being pulled is that of a note that was there: it is put back with what it had */
    struct score_note w_edit;
    int32_t w_edit_cursor;
    int w_chroot, w_chqual, w_chinv, w_pat, w_bass, w_drum;      /* the chord to write (root, kind, inversion) and the backing (pattern, bass line) */
    char w_chlab[6][24];
    bool acc_on, acc_have, acc_run, acc_dirty, acc_held;      /* the backing that plays by itself: switched on, a chord is known, going, the bar to be made again, a chord key is down */
    int acc_style, acc_cprog, acc_bprog, acc_pick;           /* the sounds of its chords and bass (SoundFont programs); 1 / 2: the list is choosing one of them */
    struct chord acc_chord;
    struct score acc_sc;                                      /* the bar of the style over the chord (parts 0 chords, 1 bass, 2 drums) */
    double acc_pos, acc_abs, acc_idle;                        /* ticks into the bar, ticks since it started, ms since the last chord key went up */
    struct { int note; double at; } acc_off[96];
    int acc_noff, acc_emitted;                                /* (how many notes it has started: for the tests) */
    bool w_pick_all;                            /* the sound chosen goes to all the parts */
    int w_nlist, w_list_prog[128];               /* what the chooser's second step lists when it is not a group of eight: the drum kits or the variations */
    char w_list_name[128][24], w_here_name[32];
    const char *w_list_lbl[128];
    int w_pick, w_pick_group;                   /* the sound chooser of the writer card: 0 off, 1 groups, 2 the sounds of a group */
    int64_t w_hover_ms;                         /* when the pointer came onto the card's button: the tooltip waits */
    bool w_moved;                               /* the writer card was dragged: it keeps where it was put */
    bool band;                                  /* a song with several sounds is heard as its file has them (with a SoundFont) */
    int cur_prog;                               /* the program the song note being pressed has, -1: the chosen sound */
    int t_hover;                                /* the transport button under the pointer (a WR_* id, or WR_NONE) */
    int w_rows, w_rgrab;                        /* the first row of tools the card shows; the grab of its scroll bar (+1) */
    int32_t w_anchor_keep;                          /* the start of the selection when a press on the staff came (-1: none) */
    bool w_move;                                    /* the selected notes are being carried: where from, how far (ticks, semitones), the pointer at the start */
    int32_t mv_from, mv_to, mv_dt;
    int mv_semis, mv_note0;
    double mv_at0;
    struct score_clip mv_clip;
    int w_vis, w_size_y, w_size_vis;                /* the rows of the writer card shown (the user pulls its lower edge); where a pull started */
    bool w_size;
    int w_last_h;
    int w_scroll, w_grab, w_hover, w_mode, w_zoom, w_stretch;      /* w_zoom: an index of zoom_levels; w_stretch: 1 + the note whose end is being pulled */      /* w_mode: the lesson's mode before */
    int32_t w_seen;                             /* the cursor last scrolled to */
    bool helping;                               /* the help card is open */
    struct wlhelp hlp;
    bool w_chord, w_naming, w_playing, w_place, w_line;    /* w_line: the cursor's line is being dragged */
    bool w_pitch;                               /* a note is held down with the pointer: it sounds, and up or down changes it */
    struct score_note w_ghost;                  /* (tick, note and hand of it; flat as written) */
    bool w_selecting;                           /* a selection is being dragged */
    int32_t w_anchor;                           /* where the selection began, -1 none; it runs to the cursor */
    struct score_clip w_clip;
    int w_confirm;                              /* the button that wants a second press */
    char w_name[64], w_saved[64], w_msg[80], w_text[160];
    bool w_texting;                             /* the words / chords field is being typed in */
    int heads;                      /* (the last picture's, for the dump) */
    int bpm;                        /* its speed without a running song */
    double free_ms;                 /* (the audio thread's: since its last free beat) */
    int free_beat;
    int clicks;                     /* beats sounded, and the last one, for the lamp */
    int64_t click_ms;
    int rec, rec_beat, rec_snap;    /* recording what is played: 0 no, 1 the count-in, 2 recording; the beats clicked; the grid (an index of rec_grids) */
    int64_t rec_t0, rec_on[128];    /* when it began (the audio thread's clock is the milliseconds) and when each key went down (0: up) */
    int32_t rec_from, rec_last;     /* the tick it began at, and where the last note written ends */
    uint8_t rec_vel[128];
    bool click_first;
    bool tempo_focus;               /* - and + change the tempo; else what the display lists (voices or songs) */
    int seek_grab;                  /* the song position bar under the notes: where its thumb is held (-1 = it is not) */
    int v_top;                      /* the voice list: its first line when it has more than four */
    int song_top, song_grab;        /* the song list: its first line, where the scroll bar's thumb is held (-1 = it is not) */
    int view, cat;                  /* what the display lists: the voices of group `cat`, or the songs */
    int last[CATS];                 /* the voice last chosen in each group */
    bool knob_down;
    double knob_y;
    int knob_from;
    uint8_t down[128];              /* SRC_* bits: who holds the note */
    bool space, pedal;              /* the space bar, a MIDI pedal */
    char midi_name[48], sound_err[64];
    int wake[2];                    /* the audio thread tells the window to repaint */
    bool quit;
    int inst, volume, base;
    bool reverb;
    int key_note[N_KEYS];           /* the note a computer key started, -1 = it is up (the base may move under it) */
    int mouse_note;
    bool mouse_down;
    double px, py;
    int hover;
    struct song song;               /* the lesson's (under the lock, as `lesson` is) */
    struct lesson lesson;
    int song_no;                    /* the built-in one, after them the folder's files; -1 another file or none */
    char **files;                   /* the MIDI files of the songs folder, by name */
    int nfiles;
    char song_file[NAME_MAX + 1];   /* the folder's file being learned, "" none */
    char note_msg[96];              /* why a file did not open */
    bool card;                      /* the Open card */
    int c_down;
    struct wlpicker pk;
    char pbuf[PATH_MAX], perr[96];
    bool inside_win;
};

static const char *g_dump;

/* ---- notes (call with the lock) ---- */

static bool drumming(const struct app *a)
{
    return a->inst == SYNTH_DRUMS || (a->inst == SYNTH_SAMPLED && a->program >= 128 && a->program < 256);
}

/* the chosen length in ticks */
static const double zoom_levels[5] = { 0.5, 0.7, 1.0, 1.4, 2.0 };

static int write_len(const struct app *a)
{
    int len = (4 * SCORE_PPQ) >> a->w_len;
    return a->score.art & SCORE_TRIPLET ? len * 2 / 3 : a->w_dot ? len + len / 2 : len;
}

/* the steps a click or the blue line snaps to: the length itself up to a quarter (a triplet's own third) */
static int write_grid(int len)
{
    int grid = len % 12 ? len : len < SCORE_PPQ ? (len / 12) * 12 : SCORE_PPQ;
    return grid < 8 ? 8 : grid;
}

static const int rec_grids[6] = { 48, 24, 12, 16, 32, 8 };
static const char *const rec_grid_names[6] = { "1/4", "1/8", "1/16", "1/8T", "1/4T", "1/16T" };

/* the hand a note is written in: the one chosen (AUTO: the one the pitch asks for) */
/* is the blue line on a change of the current part's sound */
static bool sound_change_at(const struct score *s)
{
    for (int i = 0; i < s->npch; i++)
        if (s->pch[i].part == s->part && s->pch[i].tick == s->cursor)
            return true;
    return false;
}

static int pen_hand(const struct app *a, int automatic)
{
    return a->w_hand == 1 ? HAND_RIGHT : a->w_hand == 2 ? HAND_LEFT : a->w_hand == 3 ? HAND_PEDAL : automatic;
}

/* a recording keeps the tempo and the bar of the place it starts at */
static int rec_bpm(const struct app *a) { return score_bpm_at(&a->score, a->rec_from); }
static int rec_bar(const struct app *a) { return score_bar_len(&a->score, a->rec_from); }

/* the ms a recording's notes are measured from: the end of its count-in */
static int64_t rec_zero(const struct app *a)
{
    return a->rec_t0 + (int64_t)(rec_bar(a) * 60000.0 / (rec_bpm(a) * SCORE_PPQ));
}

/* a key let go (or the recording over) while recording: its note goes on the staff, rounded to the grid (the lock is held) */
static void rec_note(struct app *a, int note, int64_t now)
{
    int64_t on = a->rec_on[note];
    a->rec_on[note] = 0;
    if (!on || a->rec != 2)
        return;
    double mpt = 60000.0 / (rec_bpm(a) * SCORE_PPQ);
    int grid = rec_grids[a->rec_snap];
    int32_t qs = (int32_t)((on - rec_zero(a)) / mpt / grid + 0.5) * grid, qe = (int32_t)((now - rec_zero(a)) / mpt / grid + 0.5) * grid;
    qs = qs < 0 ? 0 : qs;
    int len = qe - qs < grid ? grid : qe - qs;
    int keep_vel = a->score.vel, keep_art = a->score.art;
    a->score.vel = a->rec_vel[note] ? a->rec_vel[note] : SCORE_MF;
    a->score.art = (qs % 12 || len % 12) ? SCORE_TRIPLET : 0;
    int hand = pen_hand(a, note < 60 ? HAND_LEFT : HAND_RIGHT);
    if (score_add(&a->score, a->rec_from + qs, len, note, hand, a->score.key < 0 && a->w_acc >= 0) && a->rec_from + qs + len > a->rec_last)
        a->rec_last = a->rec_from + qs + len;
    a->score.vel = keep_vel;
    a->score.art = keep_art;
}

/* the metronome is a bar of clicks, then recording, until it is stopped (the lock is held) */
static void rec_stop(struct app *a)
{
    if (!a->rec)
        return;
    int64_t now = lm_mono_ms();
    for (int n = 0; n < 128; n++)
        rec_note(a, n, now);
    if (a->rec == 2 && a->rec_last > a->rec_from)
        a->score.cursor = a->rec_last;
    a->rec = 0;
}

/* a key played while writing (the lock is held) */
static void write_key(struct app *a, int note)
{
    if (!a->w_chord)
        score_snapshot(&a->score);
    a->w_anchor = -1;
    int hand = pen_hand(a, note < 60 ? HAND_LEFT : HAND_RIGHT);
    bool grace = a->score.art & SCORE_GRACE;                /* a grace note takes no time: the blue line stays */
    if (score_add(&a->score, a->score.cursor, grace ? 12 : write_len(a), note, hand, a->w_acc < 0 || (a->w_acc == 0 && a->score.key < 0)) && !grace)
        a->w_chord = true;
}

/* a chord written at the blue line, the length chosen, in the middle octave; the blue line goes on (the lock is held) */
static bool write_chord(struct app *a, const struct chord *c)
{
    int notes[4], n = accomp_notes(c, 60, a->w_chinv, notes), len = write_len(a);
    score_snapshot(&a->score);
    a->w_anchor = -1;
    bool any = false;
    for (int i = 0; i < n; i++)
        any = score_add(&a->score, a->score.cursor, len, notes[i], pen_hand(a, notes[i] < 60 ? HAND_LEFT : HAND_RIGHT), a->w_acc < 0 || (a->w_acc == 0 && a->score.key < 0)) || any;
    if (any)
        a->score.cursor += len;
    else
        score_undo(&a->score);
    return any;
}

static void drum_hit(struct app *a, int note, int velocity, int kit_prog);

/* ---- the backing that plays by itself (outside the writer): the keys under the split are a chord, not notes ---- */


static int acc_split(const struct app *a) { return a->midi_name[0] ? 60 : a->base + 12; }
static bool acc_zone(const struct app *a, int note) { return a->acc_on && !a->writing && !a->lesson.running && note < acc_split(a); }

static void acc_silence(struct app *a)
{
    for (int i = 0; i < a->acc_noff; i++)
        synth_back_off(a->synth, a->acc_off[i].note);
    a->acc_noff = 0;
}

static void acc_stop(struct app *a)
{
    acc_silence(a);
    a->acc_run = false;
    a->acc_pos = a->acc_abs = a->acc_idle = 0;
}

/* the chord the keys of the zone hold (the lock is held) */
static void acc_update(struct app *a)
{
    int notes[8], n = 0;
    for (int k = 0; k < 128 && n < 8; k++)
        if ((a->down[k] & ~SRC_SONG) && k < acc_split(a))
            notes[n++] = k;
    a->acc_held = n > 0;
    struct chord c;
    if (n && accomp_detect(notes, n, &c) && (!a->acc_have || memcmp(&c, &a->acc_chord, sizeof(c)))) {
        a->acc_chord = c;
        a->acc_have = true;
        a->acc_dirty = true;
    }
    if (n && a->acc_have && !a->acc_run) {
        a->acc_run = true;
        a->acc_pos = a->acc_abs = a->acc_idle = 0;
        a->acc_dirty = true;
    }
}

static void acc_emit(struct app *a, const struct score_note *n, double off_at)
{
    a->acc_emitted++;
    if (n->part == 2) {
        drum_hit(a, n->note, n->vel, SCORE_DRUMS);
        return;
    }
    if (!a->font || a->acc_noff >= 96)
        return;
    synth_back_on(a->synth, n->note, n->vel, n->part == 0 ? a->acc_cprog : a->acc_bprog);
    a->acc_off[a->acc_noff].note = n->note;
    a->acc_off[a->acc_noff++].at = off_at;
}

/* the events of the bar from tick `from` up to `to`, which began at `abs` ticks of the clock */
static void acc_events(struct app *a, double from, double to, double abs)
{
    for (int i = 0; i < a->acc_sc.count; i++) {
        const struct score_note *n = &a->acc_sc.n[i];
        if (n->tick >= from && n->tick < to)
            acc_emit(a, n, abs + (n->tick - from) + n->len);
    }
}

/* one block of time (ms) of the backing (the lock is held) */
static void acc_tick(struct app *a, double ms)
{
    if (!a->acc_on || a->writing) {
        if (a->acc_run)
            acc_stop(a);
        return;
    }
    if (!a->acc_run)
        return;
    int len = accomp_style_beats(a->acc_style) * SCORE_PPQ;
    a->acc_idle = a->acc_held ? 0 : a->acc_idle + ms;
    if (a->acc_idle >= len * 60000.0 / (a->bpm * SCORE_PPQ)) {          /* a whole bar without a chord key: it stops */
        acc_stop(a);
        return;
    }
    if (a->acc_dirty) {                                                 /* a new chord or style: the notes of the old one are let go, the new one's sounding ones start now */
        a->acc_dirty = false;
        acc_silence(a);
        if (a->acc_pos >= len)
            a->acc_pos = fmod(a->acc_pos, len);
        score_clear(&a->acc_sc);
        accomp_bar(&a->acc_sc, a->acc_style, &a->acc_chord, -1);
        for (int i = 0; i < a->acc_sc.count; i++) {
            const struct score_note *n = &a->acc_sc.n[i];
            if (n->part != 2 && n->tick < a->acc_pos && n->tick + n->len > a->acc_pos)
                acc_emit(a, n, a->acc_abs + (n->tick + n->len - a->acc_pos));
        }
    }
    double dt = ms * a->bpm * SCORE_PPQ / 60000.0, old = a->acc_pos, now = old + dt;
    synth_pan(a->synth, 0);
    if (now >= len) {
        acc_events(a, old, len, a->acc_abs);
        a->acc_abs += len - a->acc_pos;
        now -= len;
        a->acc_pos = 0;
        old = 0;
        a->acc_dirty = false;
        score_clear(&a->acc_sc);
        accomp_bar(&a->acc_sc, a->acc_style, &a->acc_chord, -1);
        acc_events(a, 0, now, a->acc_abs);
        a->acc_abs += now;
    } else {
        acc_events(a, old, now, a->acc_abs);
        a->acc_abs += dt;
    }
    a->acc_pos = now;
    for (int i = 0; i < a->acc_noff;) {                                 /* the notes that have run out */
        if (a->acc_off[i].at <= a->acc_abs) {
            synth_back_off(a->synth, a->acc_off[i].note);
            a->acc_off[i] = a->acc_off[--a->acc_noff];
        } else
            i++;
    }
}

static void press(struct app *a, int note, int velocity, int src)
{
    if (note < 0 || note > 127)
        return;
    a->down[note] |= (uint8_t)src;
    if (src != SRC_SONG && acc_zone(a, note)) {                 /* a chord key: the backing follows it, the key itself is not heard */
        acc_update(a);
        return;
    }
    bool stand_in = src == SRC_SONG && drumming(a);          /* a tune is not played on drums */
    int wp = a->writing ? score_prog_at(&a->score, a->score.part, a->score.cursor) : SCORE_SAME;      /* the sound the written part has at the blue line */
    int cp = src == SRC_SONG ? a->cur_prog : (wp < 128 || SCORE_IS_VARIATION(wp)) && a->font && sf2_preset_name(a->font, wp) ? wp : -1;
    if (src != SRC_SONG && a->writing)
        synth_pan(a->synth, a->score.pan[a->score.part]);
    if (src != SRC_SONG && a->writing && SCORE_IS_DRUMS(wp))
        drum_hit(a, note, velocity, wp);                        /* a drum part: the keys are drums */
    else if (cp >= 0)
        synth_note_on_program(a->synth, note, velocity, cp);
    else if (stand_in) {
        synth_set_instrument(a->synth, SYNTH_EPIANO);
        synth_note_on(a->synth, note, velocity);
    } else
        synth_note_on(a->synth, note, velocity);
    if (stand_in && cp < 0)
        synth_set_instrument(a->synth, a->inst);
    if (src != SRC_SONG && a->writing)
        synth_pan(a->synth, 0);
    if (src != SRC_SONG && a->writing && a->rec) {
        if (a->rec == 2 && !a->rec_on[note]) {
            a->rec_on[note] = lm_mono_ms();
            a->rec_vel[note] = (uint8_t)(velocity > 0 ? velocity : SCORE_MF);
        }
    } else if (src != SRC_SONG && a->writing)
        write_key(a, note);
    else if (src != SRC_SONG)
        lesson_press(&a->lesson, note);
}

static void release(struct app *a, int note, int src)
{
    if (note < 0 || note > 127 || !(a->down[note] & src))
        return;
    a->down[note] &= (uint8_t)~src;
    if (src != SRC_SONG && a->acc_on && note < acc_split(a))
        acc_update(a);
    if (a->rec == 2 && src != SRC_SONG && !a->down[note])
        rec_note(a, note, lm_mono_ms());
    if (!a->down[note])
        synth_note_off(a->synth, note);
    if (a->w_chord && src != SRC_SONG) {            /* the last key up: the chord is written, on */
        for (int n = 0; n < 128; n++)
            if (a->down[n] & ~SRC_SONG)
                return;
        a->w_chord = false;
        a->score.cursor += write_len(a);
    }
}

static void release_source(struct app *a, int src)
{
    for (int n = 0; n < 128; n++)
        release(a, n, src);
}

static void pedals(struct app *a) { synth_sustain(a->synth, a->space || a->pedal); }

static void midi_apply(struct app *a, const struct midi_event *e)
{
    switch (e->kind) {
    case MIDI_NOTE_ON:
        if (e->channel == 9)                        /* a drum pad: drums, whatever is chosen */
            synth_drum(a->synth, e->a, e->b);
        else
            press(a, e->a, e->b, SRC_MIDI);
        break;
    case MIDI_NOTE_OFF: release(a, e->a, SRC_MIDI); break;
    case MIDI_SUSTAIN: a->pedal = e->a != 0; pedals(a); break;
    case MIDI_MOD: synth_mod(a->synth, e->a); break;
    case MIDI_BEND: synth_bend(a->synth, e->a); break;
    case MIDI_ALL_OFF: release_source(a, SRC_MIDI); break;
    default: break;
    }
}

/* what the chooser lists: kind 0 the drum kits (the program's own first, then those of the font), 1 the variations of the font (score.prog values) */
static void list_fill(struct app *a, int kind)
{
    static int ids[1024];
    int n = a->font ? sf2_preset_ids(a->font, ids, 1024) : 0;
    a->w_nlist = 0;
    if (kind == 0) {
        snprintf(a->w_list_name[0], sizeof(a->w_list_name[0]), tr("Built-in kit"));
        a->w_list_prog[a->w_nlist++] = SCORE_DRUMS;
    }
    for (int i = 0; i < n && a->w_nlist < 128; i++) {
        bool ok = kind == 0 ? ids[i] >= SCORE_KIT && ids[i] < 256 : SCORE_IS_VARIATION(ids[i]);
        const char *nm = ok ? sf2_preset_name(a->font, ids[i]) : NULL;
        if (!nm)
            continue;
        snprintf(a->w_list_name[a->w_nlist], sizeof(a->w_list_name[0]), "%.23s", nm);
        a->w_list_prog[a->w_nlist++] = ids[i];
    }
    for (int i = 0; i < a->w_nlist; i++)
        a->w_list_lbl[i] = a->w_list_name[i];
}

/* a drum hit of a kit of the font, or of the program's own kit */
static void drum_hit(struct app *a, int note, int velocity, int kit_prog)
{
    if (kit_prog >= SCORE_KIT && kit_prog < 256 && a->font && sf2_preset_name(a->font, kit_prog))
        synth_note_on_program(a->synth, note, velocity, kit_prog);
    else
        synth_drum(a->synth, note, velocity);
}

/* the song's own notes (lesson.c calls this with the lock held) */
static void song_out(void *data, int note, int velocity, int prog, int pan)
{
    struct app *a = data;
    bool band = a->band && a->lesson.song && a->lesson.song->multi;
    if (SONG_IS_DRUM(prog)) {                                   /* the file's drums: with its own sounds only (a kit of the font when the file names one) */
        if (band && velocity)
            drum_hit(a, note, velocity, prog);
        return;
    }
    a->cur_prog = band && prog != SONG_OWN && a->font && sf2_preset_name(a->font, prog) ? prog : -1;
    synth_pan(a->synth, band ? pan : 0);                        /* the part's place between the speakers (a note that sounds keeps it) */
    if (velocity)
        press(data, note, velocity, SRC_SONG);
    else
        release(data, note, SRC_SONG);
    synth_pan(a->synth, 0);
    a->cur_prog = -1;
}

/* one beat of the metronome (with the lock held): a wood block, the window is told for its lamp */
static void click(void *data, bool first)
{
    struct app *a = data;
    synth_drum(a->synth, first ? 76 : 77, first ? 115 : 85);
    a->clicks++;
    a->click_ms = lm_mono_ms();
    a->click_first = first;
    if (write(a->wake[1], "", 1) < 0) {
    }
}

/* ---- the audio thread ---- */

static void midi_drop(struct app *a, struct midi_dev *d)
{
    close(d->fd);
    d->fd = -1;
    pthread_mutex_lock(&a->lock);
    release_source(a, SRC_MIDI);            /* its keys would sound for ever */
    a->pedal = false;
    pedals(a);
    synth_bend(a->synth, 0);
    synth_mod(a->synth, 0);
    pthread_mutex_unlock(&a->lock);
}

static void midi_open(struct midi_dev *dev, const char *path, const char *name)
{
    int slot = -1;
    for (int i = 0; i < MIDI_MAX; i++) {
        if (dev[i].fd >= 0 && !strcmp(dev[i].path, path))
            return;
        if (dev[i].fd < 0 && slot < 0)
            slot = i;
    }
    if (slot < 0)
        return;
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return;
    memset(&dev[slot], 0, sizeof(dev[slot]));
    dev[slot].fd = fd;
    snprintf(dev[slot].path, sizeof(dev[slot].path), "%s", path);
    snprintf(dev[slot].name, sizeof(dev[slot].name), "%s", name);
}

static void midi_scan(struct app *a, struct midi_dev *dev)
{
    const char *one = getenv("MELLAGUI_SYNTH_MIDI");
    for (int i = 0; i < MIDI_MAX; i++)
        if (dev[i].fd >= 0 && access(dev[i].path, F_OK) != 0)
            midi_drop(a, &dev[i]);
    if (one && *one) {
        midi_open(dev, one, tr("test input"));
        return;
    }
    DIR *d = opendir("/dev/snd");
    if (!d)
        return;
    struct dirent *de;
    while ((de = readdir(d))) {
        int card, num;
        if (sscanf(de->d_name, "midiC%dD%d", &card, &num) != 2)
            continue;
        char path[256], idf[64], name[48];
        snprintf(name, sizeof(name), "%s", tr("MIDI keyboard"));
        snprintf(path, sizeof(path), "/dev/snd/midiC%dD%d", card, num);
        snprintf(idf, sizeof(idf), "/proc/asound/card%d/id", card);
        FILE *f = fopen(idf, "r");
        if (f) {
            if (fgets(name, sizeof(name), f))
                name[strcspn(name, "\n")] = 0;
            fclose(f);
        }
        midi_open(dev, path, name);
    }
    closedir(d);
}

/* true when something the window shows has changed */
static bool midi_read(struct app *a, struct midi_dev *dev)
{
    bool changed = false;
    for (int i = 0; i < MIDI_MAX; i++) {
        if (dev[i].fd < 0)
            continue;
        uint8_t buf[256];
        ssize_t n;
        while ((n = read(dev[i].fd, buf, sizeof(buf))) > 0) {
            pthread_mutex_lock(&a->lock);
            for (ssize_t k = 0; k < n; k++) {
                struct midi_event e;
                if (midi_feed(&dev[i].parser, buf[k], &e)) {
                    midi_apply(a, &e);
                    changed = true;
                }
            }
            pthread_mutex_unlock(&a->lock);
        }
        if (n < 0 && errno != EAGAIN && errno != EINTR) {      /* unplugged (0 is a FIFO without a writer) */
            midi_drop(a, &dev[i]);
            changed = true;
        }
    }
    return changed;
}

static const char *const g_players[][10] = {
    { "pw-cat", "--playback", "--raw", "--format=s16", "--rate=48000", "--channels=2", "--latency=20ms", "-", NULL },
    { "paplay", "--raw", "--format=s16le", "--rate=48000", "--channels=2", "--latency-msec=30", NULL },
    { "aplay", "-q", "-t", "raw", "-f", "S16_LE", "-r", "48000", "-c", "2" },
};
#define N_PLAYERS 3

/* Starts player `i` (-1 = the one of the environment) and returns the pipe into it, -1 when it is not there. */
static int player_start(int i, pid_t *pid)
{
    const char *forced = getenv("MELLAGUI_SYNTH_PLAYER");
    const char *prog = i < 0 ? forced : g_players[i][0];
    if (!prog || !*prog || !cli_in_path(prog))
        return -1;
    int p[2];
    if (pipe2(p, O_CLOEXEC) < 0)
        return -1;
    fcntl(p[1], F_SETPIPE_SZ, 4096);                /* about 20 ms: what waits in the pipe is delay */
    pid_t parent = getpid();
    *pid = fork();
    if (*pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (getppid() != parent)
            _exit(1);
        int nul = open("/dev/null", O_RDWR);
        dup2(p[0], 0);
        dup2(nul, 1);
        dup2(nul, 2);
        if (i < 0) {
            execlp(prog, prog, (char *)NULL);
        } else {
            char *av[11] = { 0 };
            for (int k = 0; k < 10 && g_players[i][k]; k++)
                av[k] = (char *)g_players[i][k];
            execvp(av[0], av);
        }
        _exit(127);
    }
    close(p[0]);
    if (*pid < 0) {
        close(p[1]);
        return -1;
    }
    return p[1];
}

static void *audio_main(void *arg)
{
    struct app *a = arg;
    struct midi_dev dev[MIDI_MAX];
    for (int i = 0; i < MIDI_MAX; i++)
        dev[i].fd = -1;
    const char *forced = getenv("MELLAGUI_SYNTH_PLAYER");
    bool silent = forced && !strcmp(forced, "none");
    int next = forced && *forced ? -1 : 0, out = -1;
    pid_t pid = -1;
    int64_t scanned = 0, t0 = lm_mono_ms(), sent = 0;
    char shown[48] = "";
    while (!__atomic_load_n(&a->quit, __ATOMIC_RELAXED)) {
        int64_t now = lm_mono_ms();
        bool changed = false;
        if (!scanned || now - scanned >= 1000) {
            scanned = now;
            midi_scan(a, dev);
        }
        changed |= midi_read(a, dev);
        const char *name = "";
        for (int i = MIDI_MAX - 1; i >= 0; i--)
            if (dev[i].fd >= 0)
                name = dev[i].name;
        if (strcmp(name, shown)) {
            snprintf(shown, sizeof(shown), "%s", name);
            pthread_mutex_lock(&a->lock);
            snprintf(a->midi_name, sizeof(a->midi_name), "%s", shown);
            pthread_mutex_unlock(&a->lock);
            changed = true;
        }
        while (out < 0 && !silent && next < N_PLAYERS)
            out = player_start(next++, &pid);
        if (out < 0 && !silent) {
            pthread_mutex_lock(&a->lock);
            if (!a->sound_err[0]) {
                snprintf(a->sound_err, sizeof(a->sound_err), tr("No sound: pw-cat, paplay or aplay is needed"));
                changed = true;
            }
            pthread_mutex_unlock(&a->lock);
        }
        if (changed && write(a->wake[1], "", 1) < 0) {
        }
        int16_t pcm[BLOCK * 2];
        pthread_mutex_lock(&a->lock);
        bool was = a->lesson.running;
        a->lesson.lo = a->midi_name[0] ? NOTE_LO : a->base;            /* what can be pressed: the keyboard shown, or the computer's keys */
        a->lesson.hi = a->midi_name[0] ? NOTE_HI : a->base + 28;
        lesson_advance(&a->lesson, BLOCK * 1000.0 / SYNTH_RATE);        /* the sound is the song's clock */
        if (a->rec) {                                                   /* the count-in and the clicks of a recording */
            int64_t el = lm_mono_ms() - a->rec_t0;
            double beat_ms = 60000.0 / rec_bpm(a);
            while (a->rec_beat * beat_ms <= el) {
                click(a, (a->rec_beat * SCORE_PPQ) % rec_bar(a) == 0);
                a->rec_beat++;
            }
            if (a->rec == 1 && lm_mono_ms() >= rec_zero(a))
                a->rec = 2;
        } else if (a->click_on && !a->lesson.running) {                 /* by itself: four to the bar */
            a->free_ms += BLOCK * 1000.0 / SYNTH_RATE;
            if (a->free_ms >= 60000.0 / a->bpm) {
                a->free_ms -= 60000.0 / a->bpm;
                if (a->free_ms > 100)
                    a->free_ms = 0;
                click(a, a->free_beat++ % 4 == 0);
            }
        }
        acc_tick(a, BLOCK * 1000.0 / SYNTH_RATE);
        if (was && !a->lesson.running && write(a->wake[1], "", 1) < 0) {
        }
        synth_render(a->synth, pcm, BLOCK);
        if (a->lab) {                                   /* the latest of the left side, for the card's picture */
            int keep = SOUNDLAB_SCOPE > BLOCK ? SOUNDLAB_SCOPE - BLOCK : 0, take = SOUNDLAB_SCOPE - keep;
            memmove(a->scope, a->scope + take, (size_t)keep * sizeof(a->scope[0]));
            for (int i = 0; i < take; i++)
                a->scope[keep + i] = pcm[2 * (BLOCK - take + i)];
        }
        pthread_mutex_unlock(&a->lock);
        if (out >= 0 && write(out, pcm, sizeof(pcm)) != (ssize_t)sizeof(pcm)) {     /* it ended: the next one */
            close(out);
            out = -1;
            kill(pid, SIGKILL);
            waitpid(pid, NULL, 0);
        }
        sent += BLOCK;
        /* never far ahead of the clock (a player that swallows everything at once, or none at all); behind it, start counting anew */
        int64_t ahead = sent * 1000 / SYNTH_RATE - (lm_mono_ms() - t0);
        if (ahead > (out >= 0 ? 60 : 5))
            usleep((useconds_t)(ahead - (out >= 0 ? 60 : 5)) * 1000);
        else if (ahead < -200) {
            t0 = lm_mono_ms();
            sent = 0;
        }
    }
    if (out >= 0) {
        close(out);
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
    }
    for (int i = 0; i < MIDI_MAX; i++)
        if (dev[i].fd >= 0)
            close(dev[i].fd);
    return NULL;
}

/* ---- settings ---- */

static bool conf_path(char *out, size_t n, bool make)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    char dir[512];
    if (x && *x)
        snprintf(dir, sizeof(dir), "%s/mellagui", x);
    else if (h && *h)
        snprintf(dir, sizeof(dir), "%s/.config/mellagui", h);
    else
        return false;
    if (make)
        mkdir(dir, 0700);
    snprintf(out, n, "%s/synth.conf", dir);
    return true;
}

/* "sound N = v v ...": the working sound (-1) or a saved one */
static bool conf_patch(struct app *a, const char *line)
{
    int which, used = 0, v;
    if (sscanf(line, "sound %d =%n", &which, &used) != 1 || !used || which < -1 || which >= SOUNDLAB_SLOTS)
        return false;
    struct synth_patch p;
    const char *at = line + used;
    for (int k = 0; k < LAB_PARAMS; k++) {
        int n = 0;
        if (sscanf(at, "%d%n", &v, &n) != 1 || v < 0 || v > 100)
            return false;
        p.p[k] = (uint8_t)v;
        at += n;
    }
    if (which < 0)
        a->patch = p;
    else
        a->user[which] = p, a->used[which] = true;
    return true;
}

static void conf_load(struct app *a)
{
    char path[600], line[64];
    FILE *f = conf_path(path, sizeof(path), false) ? fopen(path, "r") : NULL;
    if (!f)
        return;
    while (fgets(line, sizeof(line), f)) {
        int v;
        int g, an, dx, y;
        if (sscanf(line, "group %d = %d %d %d", &g, &an, &dx, &y) == 4) {
            if (g >= 0 && g < G_COUNT && an >= 0 && an <= 2 && abs(dx) < 10000 && y >= 0 && y < 10000)
                a->place[g] = (struct place){ true, an, dx, y };
        } else if (conf_patch(a, line)) {
        } else if (sscanf(line, "slot = %d", &v) == 1) {
            a->lab_slot = v >= 0 && v < SOUNDLAB_SLOTS ? v : -1;
        } else if (sscanf(line, "writer_rows = %d", &v) == 1)
            a->w_vis = v >= 3 && v <= WRITER_ROWS ? v : WRITER_SHOWN;
        else if (sscanf(line, "staff = %d", &v) == 1)
            a->staff = v != 0;
        else if (sscanf(line, "bpm = %d", &v) == 1)
            a->bpm = LM_CLAMP(v, 40, 240);
        else if (sscanf(line, "panel = %d", &v) == 1)
            a->want_h = LM_CLAMP(v, 0, 10000);
        else if (sscanf(line, "instrument = %d", &v) == 1)
            a->inst = LM_CLAMP(v, 0, SYNTH_LAB);
        else if (sscanf(line, "acc_chord = %d", &v) == 1)
            a->acc_cprog = LM_CLAMP(v, 0, 0xFFEF);
        else if (sscanf(line, "acc_bass = %d", &v) == 1)
            a->acc_bprog = LM_CLAMP(v, 0, 0xFFEF);
        else if (sscanf(line, "acc_style = %d", &v) == 1)
            a->acc_style = LM_CLAMP(v, 0, ST_COUNT - 1);
        else if (sscanf(line, "program = %d", &v) == 1)
            a->program = LM_CLAMP(v, 0, 0xFFEF);
        else if (sscanf(line, "volume = %d", &v) == 1)
            a->volume = LM_CLAMP(v, 0, 100);
        else if (sscanf(line, "reverb = %d", &v) == 1)
            a->reverb = v != 0;
        else if (sscanf(line, "band = %d", &v) == 1)
            a->band = v != 0;
        else if (sscanf(line, "base = %d", &v) == 1)
            a->base = LM_CLAMP(v / 12 * 12, BASE_MIN, BASE_MAX);
    }
    fclose(f);
}

static void conf_save(const struct app *a)
{
    char path[600];
    FILE *f = conf_path(path, sizeof(path), true) ? fopen(path, "w") : NULL;
    if (!f)
        return;
    fprintf(f, "instrument = %d\nprogram = %d\nvolume = %d\nreverb = %d\nbase = %d\nband = %d\n", a->inst, a->program, a->volume, a->reverb, a->base, a->band);
    fprintf(f, "acc_chord = %d\nacc_bass = %d\nacc_style = %d\n", a->acc_cprog, a->acc_bprog, a->acc_style);
    fprintf(f, "bpm = %d\nstaff = %d\nslot = %d\nwriter_rows = %d\n", a->bpm, a->staff, a->lab_slot, a->w_vis ? a->w_vis : WRITER_SHOWN);
    for (int i = -1; i < SOUNDLAB_SLOTS; i++) {             /* the working sound and the saved ones */
        if (i >= 0 && !a->used[i])
            continue;
        const struct synth_patch *p = i < 0 ? &a->patch : &a->user[i];
        fprintf(f, "sound %d =", i);
        for (int k = 0; k < LAB_PARAMS; k++)
            fprintf(f, " %d", p->p[k]);
        fprintf(f, "\n");
    }
    if (a->want_h)
        fprintf(f, "panel = %d\n", a->want_h);
    for (int g = 0; g < G_COUNT; g++)
        if (a->place[g].set)
            fprintf(f, "group %d = %d %d %d\n", g, a->place[g].anchor, a->place[g].dx, a->place[g].y);
    fclose(f);
}

/* $MELLAGUI_SYNTH_SF2 ("none" = no font), else the first .sf2 of ~/.local/share/soundfonts, else the system's usual ones */
static struct sf2 *find_font(void)
{
    const char *e = getenv("MELLAGUI_SYNTH_SF2"), *h = getenv("HOME");
    if (e && *e)
        return strcmp(e, "none") ? sf2_open(e) : NULL;
    char dir[512], path[1024];
    snprintf(dir, sizeof(dir), "%s/.local/share/soundfonts", h ? h : "");
    DIR *d = opendir(dir);
    struct sf2 *f = NULL;
    struct dirent *de;
    while (d && !f && (de = readdir(d))) {
        const char *dot = strrchr(de->d_name, '.');
        if (!dot || strcasecmp(dot, ".sf2"))
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
        f = sf2_open(path);
    }
    if (d)
        closedir(d);
    static const char *const usual[] = { "/usr/share/sounds/sf2/FluidR3_GM.sf2", "/usr/share/soundfonts/FluidR3_GM.sf2",
                                         "/usr/share/sounds/sf2/default-GM.sf2", "/usr/share/soundfonts/default.sf2", "/usr/share/sounds/sf2/TimGM6mb.sf2" };
    for (size_t i = 0; !f && i < sizeof(usual) / sizeof(usual[0]); i++)
        f = sf2_open(usual[i]);
    return f;
}

/* A voice: 0 .. 127 a program of the font, 128 .. 253 its drum kits, 256 .. 16511 a variation (the sound ids of sf2.h), -1 .. -3 the program's own sounds, -4 its own kit. */
static int cat_voices(const struct app *a, int cat, int *id)
{
    int n = 0;
    if (cat == CAT_OWN) {
        for (int i = 0; i < SYNTH_INSTRUMENTS; i++)
            id[n++] = -1 - i;
        id[n++] = VOICE_LAB;
        for (int i = 0; i < SOUNDLAB_SLOTS; i++)
            if (a->used[i])
                id[n++] = VOICE_USER - i;
    } else if (cat == CAT_VAR) {
        static int ids[1024];
        int m = a->font ? sf2_preset_ids(a->font, ids, 1024) : 0;
        for (int i = 0; i < m && n < MAXV; i++)
            if (ids[i] >= 256)
                id[n++] = ids[i];
    } else if (cat == CAT_DRUMS) {
        id[n++] = -4;
        for (int p = 128; p < 256 && n < MAXV && a->font; p++)
            if (sf2_preset_name(a->font, p))
                id[n++] = p;
    } else {
        for (int p = cat * 8; p < cat * 8 + 8 && a->font; p++)
            if (sf2_preset_name(a->font, p))
                id[n++] = p;
        static int ids[1024];                               /* the variations of the font that belong to the group (by the program they vary) */
        int m = a->font ? sf2_preset_ids(a->font, ids, 1024) : 0;
        for (int i = 0; i < m && n < MAXV; i++)
            if (ids[i] >= 256 && (ids[i] & 127) / 8 == cat)
                id[n++] = ids[i];
    }
    return n;
}

/* the lines of the display's list: songs go along the rows (two in a line), voices down the columns (the first column is full first) */
static int list_rows(const struct app *a, int count) { return a->view == VIEW_SONGS || count > 8 ? (count + 1) / 2 : 4; }
static bool voice_bar_needed(const struct app *a)           /* the voice list has more than its four lines */
{
    int id[MAXV];
    return a->view != VIEW_SONGS && list_rows(a, cat_voices(a, a->cat, id)) > 4;
}
static bool list_has_bar(const struct app *a) { return a->view == VIEW_SONGS || voice_bar_needed(a); }

static int cur_voice(const struct app *a)
{
    return a->inst == SYNTH_SAMPLED ? a->program : a->inst == SYNTH_DRUMS ? -4 : a->inst == SYNTH_LAB ? (a->lab_slot >= 0 ? VOICE_USER - a->lab_slot : VOICE_LAB) : -1 - a->inst;
}

static int voice_cat(int id) { return id == -4 || (id >= 128 && id < 256) ? CAT_DRUMS : id < 0 ? CAT_OWN : id >= 256 ? (id & 127) / 8 : id / 8; }

static const char *voice_name(const struct app *a, int id)
{
    if (id == -4)
        return tr("Synth Drum Kit");
    static const char *const own[SOUNDLAB_SLOTS] = { N_("My sound 1"), N_("My sound 2"), N_("My sound 3"), N_("My sound 4") };
    if (id == VOICE_LAB)
        return tr("Sound Lab");
    if (id <= VOICE_USER)
        return own[VOICE_USER - id];
    if (id < 0)
        return synth_inst_name(-1 - id);
    const char *n = sf2_preset_name(a->font, id);
    return n ? n : "?";
}

/* ---- the picture ---- */

static bool is_black(int note)
{
    int s = note % 12;
    return s == 1 || s == 3 || s == 6 || s == 8 || s == 10;
}

static int whites_below(int note)       /* white keys from NOTE_LO up to (not with) note */
{
    int n = 0;
    for (int k = NOTE_LO; k < note; k++)
        n += !is_black(k);
    return n;
}

static int panel_h(const struct app *a);
static void paint_write(struct app *a, int top, int bottom);
static void paint_writer(struct app *a);
static void writer_rect(struct app *a, struct wlcard *c);
static void lab_rect(struct app *a, struct wlcard *c);
static void paint_lab(struct app *a);
static void paint_words(struct app *a);
static bool words_pointer(struct app *a, uint32_t op, const union lm_arg *args);
static int words_collect(const struct song *s, int *idx, int max);

static struct rect part_drop(const struct app *a, int i);
static struct rect key_rect(const struct app *a, int note)
{
    const int whites = whites_below(NOTE_HI + 1);
    int avail = a->win.bw - 24;
    int ww = avail / whites > 8 ? avail / whites : 8;
    int left = (a->win.bw - ww * whites) / 2;
    int h = (a->win.bh - panel_h(a) - STAT_H) * 2 / 5;              /* the rest above is the falling notes' */
    h = h > ww * 6 ? ww * 6 : h < 90 ? 90 : h;
    int top = a->win.bh - STAT_H - h;
    if (!is_black(note))
        return (struct rect){ left + whites_below(note) * ww, top, ww, h };
    int bw = ww * 2 / 3;
    return (struct rect){ left + whites_below(note) * ww - bw / 2, top, bw, h * 5 / 8 };
}

/* the panel: the knob and its neighbours at the left, the display in the middle, the sound groups at the right, the lesson's buttons below */
/* in the middle of the panel, between MASTER and SOUND GROUPS; a window too narrow for that has it in the middle of the room between them */
static struct rect lcd_rect(const struct app *a)
{
    int bw = a->win.bw, w = bw - 2 * 364;
    w = w > 520 ? 520 : w;
    int x = (bw - w) / 2;
    if (w < 380) {
        w = bw - 160 - 356 - 16;
        w = w > 520 ? 520 : w;
        x = 160 + (bw - 160 - 356 - w) / 2;
    }
    return (struct rect){ x, 12, w, 168 };
}

/* The transport under the display, always there. While the note writer is open it has all seven: to the beginning, a step back, PLAY, REC, a step on, to the end, the grid
 * of a recording. Otherwise three: restart the song, start / pause it, and REC (opens the writer). The pictures are drawn, not letters. */
static const struct { int id, w; } trans_btn[] = { { WR_BEGIN, 44 }, { WR_BACK, 44 }, { WR_PLAY, 52 }, { WR_REC, 44 }, { WR_ON, 44 }, { WR_END, 44 }, { WR_SNAP, 84 } };
#define TRANS_N 7

/* the buttons there are now: indexes into trans_btn */
static int trans_list(const struct app *a, int *k)
{
    static const int lesson[] = { 0, 2, 3 };
    int n = 0;
    for (int i = 0; i < TRANS_N; i++)
        if (a->writing || i == lesson[0] || i == lesson[1] || i == lesson[2])
            k[n++] = i;
    return n;
}

static int trans_find(const struct app *a, int id)
{
    int k[TRANS_N], n = trans_list(a, k);
    for (int i = 0; i < n; i++)
        if (trans_btn[k[i]].id == id)
            return i;
    return -1;
}

static struct rect trans_rect(const struct app *a, int pos)
{
    struct rect l = lcd_rect(a);
    int k[TRANS_N], n = trans_list(a, k), total = (n - 1) * 4;
    for (int i = 0; i < n; i++)
        total += trans_btn[k[i]].w;
    int x = l.x + (l.w - total) / 2;
    for (int i = 0; i < pos; i++)
        x += trans_btn[k[i]].w + 4;
    return (struct rect){ x, l.y + l.h + 6, trans_btn[k[pos]].w, 22 };
}

static int trans_at(const struct app *a, double x, double y)
{
    int k[TRANS_N], n = trans_list(a, k);
    for (int i = 0; i < n; i++) {
        struct rect r = trans_rect(a, i);
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h)
            return trans_btn[k[i]].id;
    }
    return WR_NONE;
}

static const char *trans_tip(const struct app *a, int id)
{
    if (a->writing)
        return writer_tip(id);
    return id == WR_BEGIN ? tr("Start the song again (Backspace)") : id == WR_PLAY ? tr("Start or pause the song (Enter)") : id == WR_REC ? tr("Open the note writer, to record what you play") : NULL;
}

static bool inside(struct rect r, double x, double y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

/* the frames of the panel: what belongs together. group_default() is where they are at first; a dragged one has a place of its own (struct place). */
#define LOW_Y 208                   /* the lower row of frames: under the display only - and + */
#define GRID 8

/* room stays for the keys and a piece of the falling notes */
static int panel_max(const struct app *a)
{
    int h = a->win.bh - STAT_H - 90 - 40;
    return h > BAR_MIN ? h : BAR_MIN;
}

/* The lower row: wide enough, everything has its own place (the voice keys under the middle of the display); a narrower window lets the frames
 * flow from the left and wrap to another row. */
static struct rect lower_default(const struct app *a, int g)
{
    static const int order[] = { G_MODE, G_HAND, G_VIEW, G_LABF, G_VOICE, G_SONG, G_TEMPO, G_SHOW, G_HELP, G_ACC };
    static const int width[G_COUNT] = { [G_ACC] = 284, [G_MODE] = 186, [G_HAND] = 80, [G_VIEW] = 80, [G_LABF] = 140, [G_SHOW] = 76, [G_HELP] = 76, [G_VOICE] = 140, [G_SONG] = 302, [G_TEMPO] = 176 };
    struct rect l = lcd_rect(a);
    int bw = a->win.bw, voice = l.x + l.w / 2 - 70;
    if (voice >= 520 && voice + 140 <= bw - 492) {
        switch (g) {
        case G_MODE: return (struct rect){ 8, LOW_Y + 8, 186, 68 };
        case G_HAND: return (struct rect){ 200, LOW_Y + 8, 80, 68 };
        case G_VIEW: return (struct rect){ 288, LOW_Y + 8, 80, 68 };
        case G_LABF: return (struct rect){ 376, LOW_Y + 8, 140, 68 };
        case G_SHOW: return (struct rect){ 164, 8, 76, 68 };         /* beside the master knob: there is room to the left of the display */
        case G_HELP: return (struct rect){ 246, 8, 76, 68 };
        case G_ACC: return voice >= 820 ? (struct rect){ 524, LOW_Y + 8, 284, 68 } : (struct rect){ 8, LOW_Y + 84, 284, 68 };
        case G_VOICE: return (struct rect){ voice, LOW_Y + 8, 140, 68 };
        case G_SONG: return (struct rect){ bw - 488, LOW_Y + 8, 302, 68 };
        default: return (struct rect){ bw - 184, LOW_Y + 8, 176, 68 };
        }
    }
    int x = 8, y = LOW_Y + 8;
    for (size_t i = 0; i < sizeof(order) / sizeof(order[0]); i++) {
        if (x > 8 && x + width[order[i]] > bw - 8)
            x = 8, y += 76;
        if (order[i] == g)
            return (struct rect){ x, y, width[g], 68 };
        x += width[order[i]] + 8;
    }
    return (struct rect){ 8, LOW_Y + 8, 100, 68 };
}

static struct rect group_default(const struct app *a, int g)
{
    int bw = a->win.bw;
    switch (g) {
    case G_MASTER: return (struct rect){ 8, 8, 144, 138 };
    case G_OCTAVE: return (struct rect){ 8, 152, 144, 42 };
    case G_SOUNDS: return (struct rect){ bw - 352, 8, 344, 188 };
    default: return lower_default(a, g);
    }
}

static bool overlap(struct rect p, struct rect q) { return p.x < q.x + q.w && q.x < p.x + p.w && p.y < q.y + q.h && q.y < p.y + p.h; }

/* the display with its bezel: nothing lies on it */
static struct rect lcd_keep(const struct app *a)
{
    struct rect l = lcd_rect(a);
    return (struct rect){ l.x - 8, l.y - 6, l.w + 16, l.h + 12 };
}

/* where the places `pl` put every frame; false when one is outside the panel or two lie on each other (a narrower window can do that) */
static bool layout_of(const struct app *a, const struct place *pl, struct rect *r)
{
    int bw = a->win.bw;
    bool ok = true;
    for (int g = 0; g < G_COUNT; g++) {
        r[g] = group_default(a, g);
        if (pl[g].set) {
            r[g].x = bw * pl[g].anchor / 2 + pl[g].dx;
            r[g].y = pl[g].y;
        }
        ok = ok && r[g].x >= 0 && r[g].x + r[g].w <= bw && r[g].y >= 8 && r[g].y + r[g].h <= panel_max(a) - 6 && !overlap(r[g], lcd_keep(a));
        for (int o = 0; o < g; o++)
            ok = ok && !overlap(r[g], r[o]);
    }
    return ok;
}

/* The places as they are shown: a dragged frame that no longer fits (another window width, a display that moved) goes back to where it
 * was at first, the others stay. `r` gets the frames. */
static void settle(const struct app *a, struct place *out, struct rect *r)
{
    memcpy(out, a->place, sizeof(a->place));
    while (!layout_of(a, out, r)) {
        struct rect lcd = lcd_keep(a);
        bool bad[G_COUNT] = { false }, any = false;
        for (int g = 0; g < G_COUNT; g++) {
            bad[g] = r[g].x < 0 || r[g].x + r[g].w > a->win.bw || r[g].y < 8 || r[g].y + r[g].h > panel_max(a) - 6 || overlap(r[g], lcd);
            for (int o = 0; o < G_COUNT; o++)
                bad[g] = bad[g] || (o != g && overlap(r[g], r[o]));
        }
        for (int g = 0; g < G_COUNT; g++)
            if (bad[g] && out[g].set)
                out[g].set = false, any = true;
        if (!any)
            return;                                     /* the first layout itself has no room: a window too small */
    }
}

static struct rect group_rect(const struct app *a, int g)
{
    struct rect r[G_COUNT];
    struct place shown[G_COUNT];
    settle(a, shown, r);
    return r[g];
}

/* the place that puts a frame `width` wide at (x, y), on the grid; it stays by the edge (or the middle) it is nearest to */
static struct place place_at(const struct app *a, int x, int y, int width)
{
    int bw = a->win.bw, mid = x + width / 2, anchor = mid < bw / 3 ? 0 : mid > bw * 2 / 3 ? 2 : 1;
    int dx = x - bw * anchor / 2;
    dx = (dx >= 0 ? dx + GRID / 2 : dx - GRID / 2) / GRID * GRID;
    return (struct place){ true, anchor, dx, (y + GRID / 2) / GRID * GRID };
}

/* Frame `g` let go at (x, y): the places afterwards in np and true when they are good. On one other frame the two change places. */
static bool drop(const struct app *a, int g, int x, int y, struct place *np)
{
    struct rect now[G_COUNT];
    struct place shown[G_COUNT];
    settle(a, shown, now);
    memcpy(np, shown, sizeof(shown));
    np[g] = place_at(a, x, y, now[g].w);
    struct rect r[G_COUNT];
    if (layout_of(a, np, r))
        return true;
    int hit = -1, hits = 0;
    for (int k = 0; k < G_COUNT; k++)
        if (k != g && overlap(r[g], now[k]))
            hit = k, hits++;
    if (hits != 1)
        return false;
    memcpy(np, shown, sizeof(shown));
    np[g] = place_at(a, now[hit].x, now[hit].y, now[g].w);
    np[hit] = place_at(a, now[g].x, now[g].y, now[hit].w);
    return layout_of(a, np, r);
}

/* As tall as was asked for, and never shorter than the lowest frame needs (the one being carried counts where it would land). */
static int panel_h(const struct app *a)
{
    struct rect r[G_COUNT];
    struct place np[G_COUNT];
    if (a->drag >= 0 && drop(a, a->drag, (int)a->px - a->drag_dx, (int)a->py - a->drag_dy, np))
        layout_of(a, np, r);
    else
        settle(a, np, r);
    int h = a->want_h > BAR_MIN ? a->want_h : BAR_MIN;
    for (int g = 0; g < G_COUNT; g++)
        h = r[g].y + r[g].h + 10 > h ? r[g].y + r[g].h + 10 : h;
    return LM_CLAMP(h, BAR_MIN, panel_max(a));
}

/* the frame under the pointer (its name stands a little above it), -1 none */
static int group_at(const struct app *a, double x, double y)
{
    for (int g = 0; g < G_COUNT; g++) {
        struct rect r = group_rect(a, g);
        r.y -= 6, r.h += 6;
        if (inside((struct rect){ r.x, r.y, r.w, r.h }, x, y))
            return g;
    }
    return -1;
}

static struct rect button_rect(const struct app *a, int i)
{
    struct rect l = lcd_rect(a);
    if (i == B_VAR) {
        struct rect f = group_rect(a, G_SOUNDS);
        return (struct rect){ f.x + 8, f.y + 18 + 3 * 41, 51, 36 };
    }
    if (i == B_BAND) {
        struct rect f = group_rect(a, G_SONG);
        return (struct rect){ f.x + 230, f.y + 16, 64, 40 };
    }
    if (i >= B_ACC && i <= B_ABV) {
        struct rect f = group_rect(a, G_ACC);
        static const int dx[4] = { 8, 68, 144, 212 }, dw[4] = { 56, 72, 64, 64 };
        return (struct rect){ f.x + dx[i - B_ACC], f.y + 16, dw[i - B_ACC], 40 };
    }
    if (i >= B_ROW) {
        int k = i - B_ROW, cw = (l.w - 28 - (list_has_bar(a) ? wlsbar_w() : 0)) / 2;
        return (struct rect){ l.x + 14 + (k / 4) * cw, l.y + 58 + (k % 4) * 22, cw, 21 };
    }
    int g = i >= B_CAT ? G_SOUNDS : i == B_KNOB || i == B_REVERB ? G_MASTER : i == B_DOWN || i == B_UP ? G_OCTAVE : i == B_PREV || i == B_NEXT ? G_VOICE :
            i >= B_LISTEN && i <= B_PLAY ? G_MODE : i == B_HANDS ? G_HAND : i == B_TEMPO || i == B_CLICK ? G_TEMPO : i == B_STAFF ? G_VIEW : i == B_LAB || i == B_WRITE ? G_LABF : i == B_WORDS ? G_SHOW : i == B_HELP ? G_HELP : G_SONG;
    struct rect f = group_rect(a, g);
    switch (i) {                                    /* inside its frame */
    case B_KNOB: return (struct rect){ f.x + 38, f.y + 12, 68, 68 };
    case B_REVERB: return (struct rect){ f.x + 32, f.y + 102, 80, 32 };
    case B_DOWN: return (struct rect){ f.x + 8, f.y + 7, 62, 30 };
    case B_UP: return (struct rect){ f.x + 74, f.y + 7, 62, 30 };
    case B_PREV: return (struct rect){ f.x + 8, f.y + 16, 60, 40 };
    case B_NEXT: return (struct rect){ f.x + 72, f.y + 16, 60, 40 };
    case B_LISTEN: case B_WAIT: case B_PLAY: return (struct rect){ f.x + 8 + (i - B_LISTEN) * 58, f.y + 16, 54, 40 };
    case B_HANDS: return (struct rect){ f.x + 8, f.y + 16, 64, 40 };
    case B_SONG: return (struct rect){ f.x + 8, f.y + 16, 60, 40 };
    case B_START: return (struct rect){ -100, -100, 0, 0 };         /* (the transport under the display starts and pauses) */
    case B_RESTART: return (struct rect){ f.x + 72, f.y + 16, 72, 40 };
    case B_LOOP: return (struct rect){ f.x + 148, f.y + 16, 78, 40 };
    case B_TEMPO: return (struct rect){ f.x + 8, f.y + 16, 72, 40 };
    case B_CLICK: return (struct rect){ f.x + 84, f.y + 16, 84, 40 };
    case B_STAFF: return (struct rect){ f.x + 8, f.y + 16, 64, 40 };
    case B_LAB: case B_WORDS: case B_HELP: return (struct rect){ f.x + 8, f.y + 16, 60, 40 };
    case B_WRITE: return (struct rect){ f.x + 72, f.y + 16, 60, 40 };
    default: break;
    }
    int k = i - B_CAT;
    return (struct rect){ f.x + 8 + (k % 6) * 55, f.y + 18 + (k / 6) * 41, 51, 36 };
}


static int key_at(const struct app *a, double x, double y)
{
    for (int black = 1; black >= 0; black--)        /* the black keys lie on the white ones */
        for (int n = NOTE_LO; n <= NOTE_HI; n++)
            if (is_black(n) == (black != 0) && inside(key_rect(a, n), x, y))
                return n;
    return -1;
}

static void label(struct wlwin *w, struct rect r, const char *s, uint32_t ink)
{
    s = tr(s);
    wlwin_text(w, r.x + (r.w - lm_font_text_width(s)) / 2, r.y + (r.h - LM_FONT_H) / 2, s, 1, ink, r.w);
}

/* ---- the Open card (a MIDI file) ---- */

static bool want_midi(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot && (!strcasecmp(dot, ".mid") || !strcasecmp(dot, ".midi") || !strcasecmp(dot, ".kar"));     /* (.kar: a karaoke file is a MIDI file) */
}

static void card_base(char *out, size_t n)
{
    const char *h = getenv("HOME");
    struct stat st;
    snprintf(out, n, "%s/Music", h ? h : "");
    if (stat(out, &st) < 0 || !S_ISDIR(st.st_mode))
        snprintf(out, n, "%s", h && *h ? h : "/");
}

static void card_rect(struct app *a, struct wlcard *c)
{
    c->w = 460;
    c->h = 130 + wlpicker_fit(a->win.bh, 170) * WLPICKER_ROW_H + 8;
    wlcard_center(&a->win, c);
}

static void paint_card(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    card_rect(a, &c);
    char base[PATH_MAX];
    card_base(base, sizeof(base));
    int rows = wlpicker_fit(w->bh, 170);
    wlcard_frame(w, &c, c.w, c.h, tr("Open a MIDI file"), lm_theme.accent, lm_theme.card, lm_theme.text_bright);
    wlwin_round_fill(w, c.x + WLCARD_PAD, c.y + 42, c.w - 2 * WLCARD_PAD, 26, 8, lm_theme.field);
    wltext_paint(w, c.x + WLCARD_PAD + 8, c.y + 47, c.w - 2 * WLCARD_PAD - 16, a->pbuf, true, lm_theme.text_soft, lm_theme.button_hover, lm_theme.accent);
    if (rows)
        wlpicker_paint(w, &a->pk, base, a->pbuf, c.x + WLCARD_PAD, c.y + 76, c.w - 2 * WLCARD_PAD, rows, a->px, a->py, a->inside_win);
    if (a->perr[0])
        wlwin_text(w, c.x + WLCARD_PAD, c.y + c.h - WLCARD_PAD - WLCARD_BTN_H - 4, a->perr, 1, lm_theme.error, c.w - 2 * WLCARD_PAD - 220);
    static const char *const labels[2] = { N_("Cancel"), N_("Open") };
    const uint32_t cols[2] = { lm_theme.btn_grey, lm_theme.btn_blue };
    wlcard_buttons(w, &c, labels, 2, cols, wlcard_button_at(&c, 2, (int)a->px, (int)a->py), a->c_down, lm_theme.text_bright);
}

/* ---- songs ---- */

/* `s` becomes the lesson's song (it is taken over); the computer's keys move to where the right hand is */
static void use_song(struct app *a, struct song *s, int no)
{
    a->song_file[0] = 0;
    pthread_mutex_lock(&a->lock);
    lesson_load(&a->lesson, NULL);
    release_source(a, SRC_SONG);
    song_free(&a->song);
    a->song_no = no;
    a->note_msg[0] = 0;
    if (s) {
        a->song = *s;
        memset(s, 0, sizeof(*s));
        /* the computer's keys: from the lowest C of the song, or, when the right hand then does not reach, from the right hand's */
        int lo = 127, rlo = 127, rhi = 0;
        for (int i = 0; i < a->song.n; i++) {
            if (SONG_IS_DRUM(a->song.notes[i].prog))
                continue;
            int n = a->song.notes[i].note;
            lo = n < lo ? n : lo;
            if (a->song.notes[i].hand == HAND_RIGHT) {
                rlo = n < rlo ? n : rlo;
                rhi = n > rhi ? n : rhi;
            }
        }
        a->base = LM_CLAMP(lo / 12 * 12, BASE_MIN, BASE_MAX);
        if (rlo < 127 && (rhi > a->base + 28 || rlo < a->base))
            a->base = LM_CLAMP(rlo / 12 * 12, BASE_MIN, BASE_MAX);
        a->lesson.hands = a->midi_name[0] ? HANDS_BOTH : HANDS_RIGHT;     /* two hands want a real keyboard */
        if (rlo < 127 && (rhi > a->base + 28 || rlo < a->base) && !a->midi_name[0])
            snprintf(a->note_msg, sizeof(a->note_msg), tr("The program plays the notes that are outside the computer keys"));
        lesson_load(&a->lesson, &a->song);
    }
    pthread_mutex_unlock(&a->lock);
    a->win.redraw = true;
}

static void load_builtin(struct app *a, int i)
{
    struct song s;
    if (song_builtin(i, &s))
        use_song(a, &s, i);
}

static bool load_file(struct app *a, const char *path)
{
    struct song s;
    char err[96];
    if (!song_midi_load(path, &s, err, sizeof(err))) {
        snprintf(a->perr, sizeof(a->perr), "%s", err);
        snprintf(a->note_msg, sizeof(a->note_msg), "%s", err);
        return false;
    }
    use_song(a, &s, -1);
    return true;
}

/* $MELLAGUI_SYNTH_SONGS, else ~/Music/Synth: one's own MIDI files, listed after the built-in songs */
static bool songs_dir(char *path, size_t n)
{
    const char *env = getenv("MELLAGUI_SYNTH_SONGS"), *home = getenv("HOME");
    if (env && *env)
        return (size_t)snprintf(path, n, "%s", env) < n;
    return home && *home && (size_t)snprintf(path, n, "%s/Music/Synth", home) < n;
}

static int by_name(const void *x, const void *y) { return strcasecmp(*(char *const *)x, *(char *const *)y); }

#define SONG_FILES 500

static void scan_songs(struct app *a)
{
    for (int i = 0; i < a->nfiles; i++)
        free(a->files[i]);
    a->nfiles = 0;
    char dir[PATH_MAX];
    DIR *d = songs_dir(dir, sizeof(dir)) ? opendir(dir) : NULL;
    if (d && !a->files)
        a->files = calloc(SONG_FILES, sizeof(*a->files));
    for (struct dirent *e; d && a->files && a->nfiles < SONG_FILES && (e = readdir(d));)
        if (e->d_name[0] != '.' && want_midi(e->d_name) && (a->files[a->nfiles] = strdup(e->d_name)))
            a->nfiles++;
    if (d)
        closedir(d);
    if (a->nfiles)
        qsort(a->files, (size_t)a->nfiles, sizeof(*a->files), by_name);
    if (a->song_file[0]) {                          /* the one being learned may have another number now */
        a->song_no = -1;
        for (int i = 0; i < a->nfiles; i++)
            if (!strcmp(a->files[i], a->song_file))
                a->song_no = song_builtins() + i;
    }
}

/* song k of the list: the built-in ones, then the folder's */
static void load_listed(struct app *a, int k)
{
    if (k < song_builtins()) {
        load_builtin(a, k);
        return;
    }
    int i = k - song_builtins();
    char dir[PATH_MAX], path[PATH_MAX + NAME_MAX + 2];
    if (i >= a->nfiles || !songs_dir(dir, sizeof(dir)))
        return;
    snprintf(path, sizeof(path), "%s/%s", dir, a->files[i]);
    if (load_file(a, path)) {
        a->song_no = k;
        snprintf(a->song_file, sizeof(a->song_file), "%s", a->files[i]);
    }
}

static void card_accept(struct app *a)
{
    char base[PATH_MAX], path[PATH_MAX];
    card_base(base, sizeof(base));
    lm_resolve_path(base, a->pbuf, path, sizeof(path));
    struct stat st;
    a->win.redraw = true;
    if (!a->pbuf[0] || stat(path, &st) < 0 || !S_ISREG(st.st_mode))
        snprintf(a->perr, sizeof(a->perr), tr("Pick a file"));
    else if (load_file(a, path))
        a->card = false;
}

static void card_open(struct app *a)
{
    a->card = true;
    a->pbuf[0] = a->perr[0] = 0;
    a->c_down = -1;
    wlpicker_reset(&a->pk);
    wltext_end(a->pbuf);
    a->win.redraw = true;
}

static void card_key(struct app *a, uint32_t ks)
{
    char base[PATH_MAX];
    card_base(base, sizeof(base));
    int rows = wlpicker_fit(a->win.bh, 170);
    bool enter = ks == LM_KS_Return || ks == LM_KS_KP_Enter;
    if (ks == LM_KS_Escape) {
        a->card = false;
    } else if (rows && (wlpicker_arrow(&a->pk, ks) || ks == LM_KS_Page_Up || ks == LM_KS_Page_Down || (enter && a->pk.sel >= 0))) {
        if (wlpicker_key(&a->pk, base, a->pbuf, sizeof(a->pbuf), rows, ks) == WLPICKER_OPEN)
            card_accept(a);
    } else if (enter) {
        card_accept(a);
    } else if (wltext_edit(NULL, a->pbuf, sizeof(a->pbuf), ks, a->win.mods)) {
        a->perr[0] = 0;
        wlpicker_typed(&a->pk);
    }
    a->win.redraw = true;
}

static void card_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    card_rect(a, &c);
    char base[PATH_MAX];
    card_base(base, sizeof(base));
    int rows = wlpicker_fit(a->win.bh, 170), fx = c.x + WLCARD_PAD, fw = c.w - 2 * WLCARD_PAD, ly = c.y + 76;
    a->win.redraw = true;
    if (op == LM_WL_POINTER_EVT_MOTION) {
        if (!wlcard_drag_motion(&a->win, &c, a->px, a->py) && rows)
            wlpicker_motion(&a->pk, base, a->pbuf, ly, rows, a->py);
        return;
    }
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (rows && args[1].u == 0)
            wlpicker_wheel(&a->pk, args[2].f > 0 ? 1 : -1);
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON)
        return;
    int k = wlcard_button_at(&c, 2, (int)a->px, (int)a->py);
    if (args[3].u != 1) {
        wlcard_drag_release(&a->win);
        wlpicker_release(&a->pk);
        int was = a->c_down;
        a->c_down = -1;
        if (was >= 0 && was == k) {
            if (k == 0)
                a->card = false;
            else
                card_accept(a);
        }
        return;
    }
    if (args[2].u != 0x110)
        return;
    if (k >= 0)
        a->c_down = k;
    else if (wlcard_drag_press(&a->win, &c, a->px, a->py))
        return;
    else if (!wlcard_has(&c, (int)a->px, (int)a->py))
        a->card = false;
    else if (rows && wlpicker_press(&a->pk, base, a->pbuf, sizeof(a->pbuf), fx, ly, fw, rows, a->px, a->py, args[1].u,
                                    (uint32_t)lm_metrics.double_click_ms) == WLPICKER_OPEN)
        card_accept(a);
}

static void keys_up(struct app *a);
static void mouse_to(struct app *a, int note);

/* ---- the help: pages of text (wlhelp.h); a new feature of the synth needs its line here ---- */

static const char *const HP_WELCOME[] = {
    "# Synth",
    N_("A keyboard instrument that teaches songs. Play it with the computer's keys, the pointer or a MIDI keyboard; choose a sound; learn a song "
    "while its notes fall onto the keys; look at the notes on a staff; make a sound of your own in the Sound Lab; or write a piece of music "
    "yourself and save it as a MIDI file."),
    "",
    "# What the window holds",
    N_("- At the top the panel: the volume knob, the green display with the sounds or the songs, the buttons that choose what you play and how you learn."),
    N_("- In the middle the falling notes of a song, or the staff when STAFF is on, or the staff you write on when WRITE is on."),
    N_("- At the bottom the keyboard, C2 to C7, with the letters of the computer's keys on it, and a line of hints."),
    "",
    "# Where to begin",
    N_("- Press keys on the keyboard (Z, X, C ... and Q, W, E ...) or click the piano keys: you hear the sound at once."),
    N_("- Press SONG, choose a song with - and + (or click it in the list), press START: the notes fall and you play them."),
    N_("- Press WRITE and put your own notes on the staff."),
    "",
    N_("Use the list at the left to read the other pages, or Left / Right. F1 opens this help and closes it again."),
};

static const char *const HP_PLAY[] = {
    "# Playing",
    "# The computer's keys",
    N_("Two rows of keys work like a piano keyboard. The letters are printed on the piano keys of the window, so you can see which key plays which note."),
    N_("|Z X C V B N M|The white keys of the lower octave (C D E F G A B)."),
    N_("|S D G H J|The black keys between them."),
    N_("|Q W E R T Y U I O P|The white keys of the upper octave, going on up to the next E."),
    N_("|2 3 5 6 7 9 0|The black keys between those."),
    N_("|Left / Right|The whole computer keyboard one octave down or up (the OCTAVE buttons do the same)."),
    N_("|Space|The sustain pedal: held notes go on sounding until you let go of it."),
    "",
    "# The pointer",
    N_("Click a piano key to play it. The lower on the key you press, the harder the note is struck. Keep the button down and move sideways to glide over the keys."),
    "",
    "# A MIDI keyboard",
    N_("Plug it in at any time: the program looks for MIDI keyboards once a second and the bottom line says MIDI: and its name. Keys, how hard you play, the sustain "
    "pedal, the modulation wheel and the pitch bend wheel all work. The drum channel (10) always plays drums."),
    "",
    "# Hearing nothing?",
    N_("The sound goes out through pw-cat (or paplay, or aplay), whichever the computer has. Look at the volume knob first, then at the computer's own volume."),
};

static const char *const HP_PANEL[] = {
    "# The panel",
    N_("The panel is made of frames with buttons, like the panel of an instrument."),
    "",
    "# MASTER",
    N_("- The knob is the volume: drag it up to make the sound louder, down to make it softer, or turn the mouse wheel over it."),
    N_("- REVERB puts a little room around the sound. It is on when its lamp is lit."),
    N_("- OCTAVE < > moves the computer's keys one octave down or up."),
    "",
    "# The display",
    N_("The green display shows the sound you are playing, the other sounds of its group, or the list of songs. The - and + buttons under it choose "
    "what is being chosen now: the sound, a song after SONG, or the tempo after TEMPO. Up and Down on the computer do the same."),
    "",
    "# MODE, HAND, the song buttons, TEMPO",
    N_("They are for learning songs and have a page of their own (Learning a song). STAFF shows the notes on a staff, STUDIO holds the Sound Lab and the "
    "note writer. WORDS has a frame for the words of the song as it plays, and HELP one for this help."),
    "",
    "# The words",
    N_("WORDS opens a card that floats over the window: the line being sung is large and the words already sung are lit, the next lines follow below it. It works for songs from MIDI files that have words: lyric events (the ones the note writer saves) and karaoke files (.kar and .mid with a @KMIDI KARAOKE FILE mark or a track called Words; / and \\ start a new line). Drag the card by its title; Esc or Close puts it away. A song without words says so. The card cannot be open together with the writer or the Sound Lab."),
    "",
    "# Moving the frames",
    N_("- Take a frame by its edge, beside the buttons, and drag it. It moves by 8 pixels at a time. Let it go on another frame and the two change places."),
    N_("- Pull the lower edge of the panel to make it taller or shorter; it also grows by itself when a frame is carried down."),
    N_("- The right button on the panel puts everything back as it was at first."),
    N_("- A window too narrow for the layout shows the first layout. Your layout is kept."),
};

static const char *const HP_SOUNDS[] = {
    "# Sounds",
    N_("The buttons at the right of the panel are the sound groups: the sixteen families of General MIDI (piano, chromatic percussion, organ, guitar, bass, "
    "strings and so on), DRUMS and SYNTH. Press a group and its sounds are shown on the display; click one. Press the group again for the next sound."),
    "",
    "# The program's own sounds (SYNTH)",
    N_("- E-Piano, Piano and Organ are made by the program itself. They need nothing else."),
    N_("- Sound Lab and My sound 1 to 4 are the sounds you make yourself (see the Sound Lab page)."),
    "",
    "# SoundFont: all the other sounds",
    N_("With a SoundFont file (.sf2) every sound and every drum kit of the font is there, with the names the font gives them. The program looks for one in "
    "this order: the file named in the variable MELLAGUI_SYNTH_SF2 (none turns it off), ~/.local/share/soundfonts/*.sf2, and then FluidR3_GM, default or "
    "TimGM6mb under /usr/share. No font comes with the program. Without one only the program's own sounds are there."),
    "",
    "# Drums",
    N_("Choose DRUMS and the computer's keys move to C2, where the drum kit sits. The bottom line then tells you the keys:"),
    N_("|Z|Kick drum."),
    N_("|X|Snare drum."),
    "|D|Clap.",
    N_("|G|Closed hi-hat (it stops an open one)."),
    N_("|J|Open hi-hat."),
    N_("|2|Crash cymbal."),
    N_("|3|Ride cymbal."),
    N_("While drums are chosen a song's own notes are played by the E-Piano, and a MIDI keyboard's drum pads (channel 10) always play the drum kit."),
};

static const char *const HP_LEARN[] = {
    "# Learning a song",
    N_("Press SONG, choose a song and press START. The notes fall onto the keys: when a note reaches its key, that is the moment to play it."),
    "",
    "# MODE",
    N_("|LISTEN|The program plays the song for you while you watch the notes and the keys."),
    N_("|WAIT|The song stands still until you press the right keys. Nothing is missed, you learn at your own pace. The metronome stops while it waits."),
    N_("|PLAY|The song goes on at its own speed. A key pressed within a quarter of a second of its note counts as right; the display counts RIGHT, MISSED and WRONG notes and says DONE! at the end."),
    "",
    "# HAND",
    N_("BOTH, RIGHT or LEFT chooses the hand you want to play. The other hand is played for you. Without a MIDI keyboard RIGHT is chosen, because the "
    "computer's keys reach only a few octaves."),
    "",
    "# The buttons",
    N_("|The play button|The triangle under the display starts the song and stops it where it is (Enter); the bar and triangle beside it start the song again (Backspace). The red disc opens the note writer."),
    N_("|RESTART|Back to the beginning (Backspace)."),
    N_("|TEMPO|Then - and + change the speed, from 30 to 150 percent of the song's own. Slow a hard place down and bring it up again."),
    N_("|BAND|A MIDI file may have many sounds (piano, bass, strings, drums). With a SoundFont, BAND lets the song play as its file has it: every part in its own sound and the drums too. The lamp is on when the file has more than one sound. Off, everything the program plays uses the sound you chose. A file with one sound always uses yours."),
    N_("|AUTO|The backing plays by itself. Press AUTO, then hold a chord with your left hand: the keys of the lowest octave (with the computer's keys the bottom row Z S X D C ...; with a MIDI keyboard the keys under middle C) are not notes but the chord. One key is a major chord; two keys a third apart a minor or major one (C and E flat: C minor); three or four keys any chord, also turned over (E G C is C major). The drums, the bass and the chords then play on in time with the tempo (the TEMPO button); STYLE picks rock, disco, waltz, bossa, shuffle or ballad. Let the keys go and it goes on for one more bar, then stops. The bass and the chords need a SoundFont. It is off while you write notes or learn a song."),
    N_("|LOOP|The first click marks A where the song is, the second marks B and plays A to B over and over, the third switches it off."),
    "",
    "# Notes outside your keys",
    N_("A song may have notes higher or lower than your keys reach. The program plays those for you, so the song always sounds whole."),
};

static const char *const HP_SONGS[] = {
    "# Songs and MIDI files",
    "# The list",
    N_("SONG shows the songs on the display. Click one, or choose it with - and + (the list has a scroll bar). First come the songs that are built in: pieces "
    "that are in the public domain, and four practice pieces the program has of its own. After them come your own MIDI files, and last two lines: "
    "Open a MIDI file... and No song (free play)."),
    "",
    "# Your own MIDI files",
    N_("- Put .mid and .kar (karaoke) files in the folder ~/Music/Synth. They are listed after the built-in songs. The folder is read when the program starts and when the list opens."),
    N_("- Open a MIDI file... opens a card where you can find a file anywhere. The same works from the command line: mellagui-synth FILE.mid (or FILE.kar)."),
    N_("- Standard MIDI files of type 0 and 1 are read. A file with two tracks that have notes is taken as two hands (one for each hand), otherwise "
    "the notes are divided at middle C. The drum channel is left out."),
    N_("- A piece you write here and save also ends up in this folder (see Writing notes)."),
    "",
    "# Good to know",
    N_("- The program carries no copyrighted songs. Take any song you want to learn as a MIDI file and put it in the folder."),
    N_("- The beats and bars of a file are taken from its own tempo and time signature; the bar lines in the falling notes show them."),
};

static const char *const HP_STAFF[] = {
    "# The staff",
    N_("STAFF (or F2) swaps the falling notes for notes on a staff, like printed music. The staff has both clefs and the time signature, and the notes "
    "move left past a blue line: when a note reaches the line, that is the moment to play it."),
    "",
    "# What you see",
    N_("- The right hand is blue, the left hand green."),
    N_("- A note's look (whole, half, quarter, eighth...) comes from the beats of the song."),
    N_("- Bar lines are drawn where the bars of the song begin."),
    N_("- When no song is chosen, the keys you hold are shown left of the line, so you can see where the notes you play sit on the staff."),
    "",
    "# Good to know",
    N_("This view is for reading along; the staff you can change and write on is the one WRITE opens. STAFF stays on or off as you left it."),
};

static const char *const HP_CLICK[] = {
    "# Metronome and tempo",
    N_("METRONOME (or Tab) makes a click on every beat; its lamp blinks along."),
    "",
    "# Without a song",
    N_("Four clicks to the bar at the speed of the BPM number on the TEMPO button. Press TEMPO and then change the number with - and +, from 40 to 240."),
    "",
    "# With a song",
    N_("The click follows the song's own beats and bars and a bar is counted in before the music starts. In WAIT mode the clicks stop while the song waits "
    "for you and go on when you play the right keys."),
    "",
    "# Good to know",
    N_("The metronome is never on when the program starts, even if you left it on."),
};

static const char *const HP_LAB[] = {
    "# Sound Lab",
    N_("Make a sound of your own. Open it with LAB (in the STUDIO frame) or with the Sound Lab line of the SYNTH group. The card floats over the window: "
    "the piano keys and the window stay in use, so you can play while you turn the knobs. Esc closes it."),
    "",
    "# The parts of the sound",
    N_("|OSCILLATORS|Two tone makers. Each is a SINE, SAW, SQR (square), TRI (triangle) or NOISE. MIX sets how much of each, DETUNE how far apart they sound."),
    N_("|FILTER|A low-pass filter: CUTOFF is the point above which the sound is cut away (low = dark, high = bright), RESO makes that point ring."),
    N_("|Envelope|ADSR: Attack (how fast the sound comes), Decay, Sustain (the level it stays at while the key is held) and Release (how long it fades after "
    "you let go). It is drawn on the card, and you can pull its points."),
    N_("|LFO|A slow wobble. RATE is the speed, DEPTH how much, and LFO TO chooses what it moves: PITCH (vibrato) or FILTER (wah)."),
    N_("|ECHO|ECHO TIME is the gap between the repeats, REPEATS how many of them come."),
    N_("|Scope|A little picture of the sound's wave, so that you can see what you did."),
    "",
    "# Presets and your own places",
    N_("BASS, LEAD, PAD and ORGAN are good places to start. SAVE puts your sound in one of four places of your own. They appear in the SYNTH group as My "
    "sound 1 to 4 and are kept when you close the program."),
};

static const char *const HP_WRITE[] = {
    "# Writing notes",
    N_("WRITE (in the STUDIO frame) turns the staff into a sheet you write on. A card with the tools floats over the window; the piano keys stay in use."),
    "",
    "# Putting notes in",
    N_("- Press computer keys or the keys of a MIDI keyboard. Keys pressed together make a chord. Each note is put where the blue line stands, and the line moves on by the length of the note."),
    N_("- Or click on the staff: the note sounds. Keep the button down and move up or down to find another note; each one you pass is heard. The note is written when you let go."),
    N_("- The left button on a note takes it up: pull it up or down for another pitch (each one is heard) and sideways to move it in time (a sixteenth at a time), and let go; a click that moves nothing selects the note (and what starts with it), then DELETE, SEMI UP, SLUR and the rest work on it, and PART gives it to the next part; pulling a note over to the other staff gives it the other hand; while a note (a new one too) or a selection is held eight squares show at the right edge of the staff, and letting go on one gives it to that part (and changes nothing else); with Ctrl pull its end for another length; with notes selected a pull on one of them carries them all. The right button on a note takes it away."),
    "",
    "# The tools",
    N_("|PART and its sound|A piece can have up to eight parts, each with a sound of its own and a colour (the first keeps the colours of the hands). PART n picks the part the next notes are written in; with notes selected they move to it. The arrows beside the sound's name choose its sound: the keyboard's own, or one of the 128 of General MIDI. A part with a sound is heard with it when BAND is on and a SoundFont is there, and the MIDI file keeps it (one channel for each part, with its program), so the sounds and colours come back when the file is opened. An opened file also brings back each channel's volume and pan, its changes of sound (as sound changes), the changes of meter and tempo at bar lines (a tempo that moves inside a bar is rounded to the bar), the pedal track and the drums."),
    N_("|VOICE|Up to four parts in one hand: write the upper one as VOICE 1 (stems up), then press VOICE - the blue line goes back to the start of the bar - and write VOICE 2 (stems down); VOICE 3 and 4 are one more of each (a head that meets another one is moved aside; the third and fourth have rests of their own, drawn above and below the first two). With notes selected VOICE moves them to the next voice. A MIDI file does not keep the voices."),
    N_("|REC and SNAP|REC records what you play on the computer keys, the mouse keyboard or a MIDI keyboard: a bar of clicks at the tempo of the METER row (set it first), then every note goes on the staff from the blue line, in time. SNAP is the grid the starts and ends are rounded to (1/4, 1/8, 1/16 or 1/8 triplets); choose a coarse one if you play loosely. PLAY (it reads STOP) or REC ends it and one UNDO takes the whole take back."),
    N_("|TEXT|Words and chord names. Type them in the TEXT field: LYRICS puts the words under the notes of the right hand from the blue line, one to each place a note starts (a dash at the end of a word is a syllable that goes on, _ skips a note); CHORDS puts the names over the bars, one to a bar (C Am F G7). NO TEXT takes away those of the selection, or all. They are kept in the saved MIDI file (lyric events, and chords as text events starting with chord:) and in the XML, but moving, cutting or pasting notes does not move them."),
    N_("|LENGTH|1, 1/2, 1/4, 1/8, 1/16 and DOT (a dot makes the note half as long again). TRIPLET makes the next notes triplet notes: three of them take the time of two, and a 3 is drawn over them. Long notes that cross a bar line are shown as tied notes."),
    N_("|REST|Leaves a gap as long as the chosen length. Gaps are drawn as rests."),
    N_("|PITCH|NATURAL, SHARP or FLAT for the next note you click on the staff."),
    N_("|HAND|AUTO puts notes below middle C in the left hand and the others in the right; or choose RIGHT, LEFT or PEDAL STAFF: a third staff (a bass clef) under the others, for an organ pedal. It shows while it is chosen and when the piece has notes in it; a song plays it as the left hand and the STAFF view of the lesson shows it as a third staff, MIDI keeps it as a third track and MusicXML as a third staff."),
    N_("|JUMPS|SEGNO and CODA stand at the start of the bar of the blue line; FINE, D.C., D.S. and TO CODA at its end. After D.C. (back to the start) or D.S. (back to the segno) the piece is played once more without the repeats, to FINE, or to TO CODA and on from the CODA. Press again to take a sign away."),
    N_("|TEMPO|RIT. and ACCEL. slow down or speed up from the bar of the blue line over two bars, or, with notes selected, over the bars of the selection from its first bar on (the tempo at the end is a quarter lower, or a third higher: change it with - and + at that bar). The tempo glides, bar by bar, in playing and in MIDI files."),
    N_("|SYMBOLS|FERMATA (a hold sign, the note sounds half as long again), TRILL (alternates with the note above), MORDENT (the note, the one below, the note), TURN (the note above, the note, the one below, the note), and on the MORE row INV. MORDENT (the note, the one above, the note), INV. TURN (the note below, the note, the one above, the note), TREMOLO (the note struck again and again) ARPEGGIO (the notes of a chord struck one after the other, lowest first) and GLISS. (a quick run to the next note of the part, with a line between the heads); a note has one of the trill / mordent / turn / tremolo kinds, an arpeggio goes with any) and GRACE (a small note before the beat that takes no time: the blue line does not move) work like STACCATO: for the notes written next and for the selected ones."),
    N_("|SPANS|Select notes of one hand (Shift+drag), then SLUR draws a curve over them, CRESC. a hairpin that opens (they get louder) and DIM. one that closes. Press again on the same notes to take it away; with nothing selected it takes away those at the blue line."),
    N_("|Part sounds|A part can be a DRUM KIT (the DRUM KIT button of the sound chooser, or the sound arrows before the keyboard sound; with a SoundFont the chooser lists the program's own kit and the font's kits: Standard, Room, Power, Electronic, TR-808, Jazz, Brush, Orchestra; a kit sounds as you point at it): its keys are drums, the notes are drawn with crosses, MIDI keeps them on channel 10 (a change of kit in the middle too, the program's own kit as bank 127) and an opened MIDI file brings its drums in as such a part). VARIATIONS are the font's other banks (Detuned EP, Church Organ 2 ...). ALL PARTS in the chooser gives the sound you pick to every part that has notes."),
    N_("|MIX|VOLUME - / + set how loud the part is next to the others (the notes are struck so much softer; MIDI files get it as the channel volume); PAN < / > move it between the left and the right speaker (heard with the BAND button on and a part of its own sound; MIDI files get it as the channel's pan). Press the name to go back to full volume or the centre."),
    N_("|Choosing a sound|Press the name of the part's sound: the card shows the 16 General MIDI groups (and KEYBOARD, the sound chosen on the keyboard, and DRUM KIT); press a group to see its eight sounds, then a sound. BACK or Esc goes a step back. The arrows at its sides still step through the sounds one by one."),
    N_("|SOUND CHANGE|Puts a change of the part's sound at the blue line: from there on (to the next change) the part sounds as another instrument; its name is written under the staff. While the line stands on a change the sound arrows change that one. Press the button again to take it away. All of these can be undone. A MIDI file you open does not bring volume, pan or its mid-piece sound changes back (it makes a part for each sound)."),
    N_("|The card|The lower edge of this card has a grip: pull it to show more rows, or fewer. A tip over a button is wrapped to fit the card."),
    N_("|EDIT|DELETE takes away the last notes before the blue line (or the selection), UNDO and REDO go back and forth, < and > move the line."),
    N_("|METER|4/4, 3/4, 2/4, 6/8 or 3/8, and the tempo with - and +: from the bar of the blue line on. Put the blue line in another bar and the signature or the tempo changes there (shown in orange on the staff); notes stay where they are and are tied over the new bar lines. In the first bar it is the whole piece."),
    N_("|BARS|ADD BAR puts an empty bar at the blue line and moves all after it on; CUT BAR takes the bar out. |: marks where a repeated part starts and :| where it ends (the end of the bar of the blue line); 1. and 2. are the first and second ending (the first is played once, the repeat skips it). Press a sign again to take it away; CLEAR SIGNS takes away all signs and changes at this bar. PLAY, the lesson and MIDI files play the piece with its repeats; MusicXML keeps the signs."),
    N_("|TRANSPOSE|ALL SEMI -/+ and ALL OCT -/+ move the whole piece, nothing needs to be selected."),
    N_("|Carrying|Shift+drag selects notes. Take one of the selected notes with the mouse and drag: all of them move, in time by a sixteenth and in pitch by the lines you go up or down; the shaded stretch shows where they land. UNDO puts them back. Ctrl+drag on a note pulls its end (over bar lines too)."),
    "",
    "# What the staff shows",
    N_("Bars are numbered, eighths and sixteenths of a beat are joined by a beam, a note across a bar line is tied, and empty places are rests. A sign (sharp, flat or natural) holds to the end of the bar, as in printed music, so only a change of it is written."),
};

static const char *const HP_EDIT[] = {
    "# Editing, key and dynamics",
    "# The blue line",
    N_("Drag the blue line (by its round knobs, or in the strip above the staff) to put it where the next note goes. Left and Right move it too."),
    "",
    "# Selecting",
    N_("Hold Shift and drag over the staff, or press Shift with Left / Right. ALL selects everything. Esc takes the selection away."),
    N_("|COPY / CUT / PASTE|Paste puts the notes at the blue line and replaces what was there (Ctrl+C, Ctrl+X, Ctrl+V, Ctrl+A)."),
    N_("|MOVE|SEMI UP and SEMI DOWN move the selection by a half step, OCT UP and OCT DOWN by an octave (Up / Down, and Ctrl with them for the octave). With nothing selected "
    "they move the notes you wrote last. A move that would leave the keyboard is not made."),
    "",
    "# Pulling a note longer or shorter",
    N_("Hold Ctrl and drag a note's head to the right or left: its end follows the pointer, a sixteenth at a time (a triplet note an eighth of a quarter). UNDO brings the old length back."),
    "",
    "# MARKS and ZOOM",
    N_("|STACCATO|A short, detached note: a dot is drawn by it and it sounds half as long."),
    N_("|ACCENT|A stressed note: a > is drawn by it and it is struck harder."),
    N_("Press one and the notes you write next get it; with notes selected they change at once. ZOOM - and + make the staff narrower or wider (Ctrl and the wheel do the same)."),
    "",
    "# KEY",
    N_("The key signature: - adds a flat, + adds a sharp (up to seven), the name in the middle (for example D major / B minor) sets C major again. The signs "
    "are drawn at the start of the staff and the notes you write follow the key: in D major the F line gives F sharp. While a key is set NATURAL says IN KEY; "
    "press it again for a real natural sign. A sign is not remembered inside a bar."),
    "",
    "# DYNAMICS",
    N_("pp, p, mp, mf, f and ff say how hard notes are struck. Press one and the notes you write next get it; with notes selected they change at once. A mark "
    "is drawn between the staves wherever the level changes, and the piece is played and saved with it."),
};

static const char *const HP_SAVE[] = {
    "# The transport row",
    N_("Under the display there are always buttons with pictures; with the note writer open they are all seven: |< takes the blue line to the beginning (Home), < and > move it a step back and on (Left, Right), >| takes it to the end of the piece (End). PLAY plays from the blue line and then reads STOP (Enter does the same), REC records, SNAP is the grid of a recording. The rows of the writer card scroll: use the bar at the right of the card or the mouse wheel."),
    "",
    "# Listening and saving",
    N_("|NEW|Empties the staff. Press it twice: the first press only asks. UNDO brings the piece back."),
    N_("|EDIT CURRENT SONG|Takes the song chosen on the panel to the staff, to be changed. Its notes are rounded to sixteenths."),
    N_("|NAME and SAVE|Type a name and press SAVE (Ctrl+S): the piece is kept as a MIDI file in ~/Music/Synth, with a track for each hand, and it is in the song list at once."),
    N_("|XML|Writes the piece as MusicXML (a .musicxml file in the same folder), which notation programs such as MuseScore open. Staccato, accents, triplets, ties, the key signature, the dynamics and the tempo go with it."),
    "",
    "# The draft",
    N_("What is on the staff is kept for you when you close the card or the program and is there again the next time. You do not need to save to keep it."),
    "",
    "# Not there yet",
    N_("- A MIDI file has no repeat signs or jumps: it is saved as it is played; and an opened MIDI file brings back its meter and tempo changes at bar lines (one inside a bar is rounded to the bar). Slurs, hairpins, fermatas and the other signs are in MusicXML; MIDI keeps what they sound like (a trill is quick notes), not the signs. A drum part is exported to MusicXML as ordinary notes. The pedal staff comes back from MIDI (the track called Pedal)."),
    N_("- A MIDI file knows nothing of spelling, triplets or marks. When one is opened its key signature and strengths are read and the flats follow the key, but a staccato shows as a short note and a triplet as sixteenths. A triplet can be written in any length (and recorded as 1/4T, 1/8T or 1/16T)."),
    N_("- Nothing is printed: use XML and a notation program for that."),
};

static const char *const HP_KEYS[] = {
    "# All the keys",
    N_("|F1|This help."),
    N_("|F2|STAFF on and off."),
    N_("|Tab|Metronome on and off."),
    N_("|Enter|Start / pause the song (while writing: play from the blue line, or stop)."),
    N_("|Backspace|Restart the song (while writing: delete)."),
    N_("|Left / Right|The octave of the computer's keys (while writing: the blue line)."),
    N_("|Up / Down|The next sound, song or tempo, whichever the - and + choose."),
    N_("|Space|Sustain pedal."),
    N_("|Esc|Closes a card; while writing it closes the writer."),
    N_("|Ctrl+Q|Quit."),
    "",
    "# While writing",
    N_("|Ctrl+Z|Undo."),
    N_("|Ctrl+Shift+Z / Ctrl+Y|Redo."),
    N_("|Ctrl+C / X / V / A|Copy, cut, paste, select all."),
    N_("|Ctrl+S|Save."),
    N_("|Shift+Left / Right|Select."),
    N_("|Up / Down|A half step up or down (with Ctrl: an octave)."),
    N_("|Delete|Takes away the last notes."),
    "",
    "# Files and settings",
    N_("|~/.config/mellagui/synth.conf|Volume, sound, layout of the panel, your own sounds."),
    N_("|~/Music/Synth|Your MIDI files."),
    N_("|MELLAGUI_SYNTH_PLAYER|The program that plays the sound (none = silence)."),
};

static const struct wlhelp_page HELP[] = {
    { N_("Synth"), HP_WELCOME, WLHELP_N(HP_WELCOME) },
    { N_("Playing"), HP_PLAY, WLHELP_N(HP_PLAY) },
    { N_("The panel"), HP_PANEL, WLHELP_N(HP_PANEL) },
    { N_("Sounds"), HP_SOUNDS, WLHELP_N(HP_SOUNDS) },
    { N_("Learning a song"), HP_LEARN, WLHELP_N(HP_LEARN) },
    { N_("Songs and files"), HP_SONGS, WLHELP_N(HP_SONGS) },
    { N_("The staff"), HP_STAFF, WLHELP_N(HP_STAFF) },
    { N_("Metronome"), HP_CLICK, WLHELP_N(HP_CLICK) },
    { N_("Sound Lab"), HP_LAB, WLHELP_N(HP_LAB) },
    { N_("Writing notes"), HP_WRITE, WLHELP_N(HP_WRITE) },
    { N_("Editing"), HP_EDIT, WLHELP_N(HP_EDIT) },
    { N_("Saving"), HP_SAVE, WLHELP_N(HP_SAVE) },
    { N_("All the keys"), HP_KEYS, WLHELP_N(HP_KEYS) },
};

static void help_rect(const struct app *a, struct wlcard *c)
{
    c->w = LM_MIN(900, a->win.bw - 16);
    c->h = LM_MIN(580, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static struct rect help_pill(const struct app *a)
{
    int w = lm_font_text_width(tr("? Help (F1)")) + 16;
    return (struct rect){ a->win.bw - 12 - w, a->win.bh - STAT_H + 2, w, LM_FONT_H + 6 };
}

static void help_open(struct app *a)
{
    a->helping = true;
    a->c_down = -1;
    wlhelp_open(&a->hlp);
    keys_up(a);                                     /* keys held now would never be let go: the help takes the keyboard */
    mouse_to(a, -1);
    a->win.redraw = true;
}

static void paint_help(struct app *a)
{
    struct wlcard c;
    help_rect(a, &c);
    wlcard_frame(&a->win, &c, c.w, c.h, tr("Synth - help"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    wlhelp_paint(&a->hlp, &a->win, &c, a->px, a->py, a->inside_win);
    const char *label[1] = { N_("Close") };
    uint32_t colour[1] = { lm_theme.btn_blue };
    wlcard_buttons(&a->win, &c, label, 1, colour, wlcard_button_at(&c, 1, (int)a->px, (int)a->py), a->c_down, lm_theme.text_bright);
}

static void help_key(struct app *a, uint32_t code)
{
    struct wlcard c;
    help_rect(a, &c);
    a->win.redraw = true;
    if (code == 1 || code == 59 || code == 28)                          /* Esc, F1, Enter */
        a->helping = false;
    else if (code == 105 || code == 106)
        wlhelp_nav(&a->hlp, &c, code == 105 ? WLHELP_LEFT : WLHELP_RIGHT, 0);
    else if (code == 103 || code == 108)
        wlhelp_nav(&a->hlp, &c, code == 103 ? WLHELP_UP : WLHELP_DOWN, 0);
    else if (code == 104 || code == 109)
        wlhelp_nav(&a->hlp, &c, code == 104 ? WLHELP_PGUP : WLHELP_PGDN, 0);
    else if (code == 102 || code == 107)
        wlhelp_nav(&a->hlp, &c, code == 102 ? WLHELP_HOME : WLHELP_END, 0);
    else if (code >= 2 && code <= 11)                                   /* 1 .. 9, 0 */
        wlhelp_nav(&a->hlp, &c, WLHELP_PAGE, code - 2);
}

static void help_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    help_rect(a, &c);
    a->win.redraw = true;
    int k = wlcard_button_at(&c, 1, (int)a->px, (int)a->py);
    if (op == LM_WL_POINTER_EVT_MOTION) {
        if (!wlcard_drag_motion(&a->win, &c, a->px, a->py))
            wlhelp_motion(&a->hlp, &c, a->px, a->py);
        return;
    }
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u == 0 && args[2].f != 0)
            wlhelp_scroll(&a->hlp, &c, args[2].f > 0 ? WLHELP_LH * 3 : -WLHELP_LH * 3);
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON || args[2].u != 0x110)
        return;
    if (args[3].u != 1) {
        wlcard_drag_release(&a->win);
        if (a->c_down < 0)
            wlhelp_release(&a->hlp, &c, a->px, a->py);
        a->hlp.grab = -1;
        int was = a->c_down;
        a->c_down = -1;
        if (was >= 0 && was == k)
            a->helping = false;
        return;
    }
    if (k >= 0)
        a->c_down = k;
    else if (wlcard_drag_press(&a->win, &c, a->px, a->py))
        return;
    else if (wlhelp_press(&a->hlp, &c, a->px, a->py))
        return;
    else if (!wlcard_has(&c, (int)a->px, (int)a->py))
        a->helping = false;
}

/* ---- the falling notes (with the lock) ---- */

/* the selected stretch of ticks; false (from = to = 0) when there is none */
static bool selection(const struct app *a, int32_t *from, int32_t *to)
{
    int32_t x = a->w_anchor, y = a->score.cursor;
    *from = x < 0 ? 0 : x < y ? x : y;
    *to = x < 0 ? 0 : x < y ? y : x;
    return *to > *from;
}

static struct wlsbar write_bar(struct app *a, int top, int bottom)
{
    int total, view;
    staff_write_extent(&a->win, top, bottom - wlsbar_w(), &a->score, &total, &view);
    int max = total - view > 0 ? total - view : 0;
    a->w_scroll = LM_CLAMP(a->w_scroll, 0, max);
    return (struct wlsbar){ 0, bottom - wlsbar_w(), a->win.bw, wlsbar_w(), total, view, a->w_scroll };
}

static void paint_write(struct app *a, int top, int bottom)
{
    struct wlwin *w = &a->win;
    const struct lesson *l = &a->lesson;
    bool pedal = a->w_hand == 3;                    /* the third staff shows when it is chosen, or when a piece has notes for it */
    for (int i = 0; i < a->score.count && !pedal; i++)
        pedal = a->score.n[i].hand == HAND_PEDAL;
    staff_write_pedal(pedal);
    char sounds[SCORE_PCH][24];                     /* the names of the sound changes, for the staff */
    for (int i = 0; i < a->score.npch; i++) {
        int pr = a->score.pch[i].prog;
        const char *fn = SCORE_IS_VARIATION(pr) && a->font ? sf2_preset_name(a->font, pr) : NULL;
        snprintf(sounds[i], sizeof(sounds[i]), "%s", pr < 128 ? tr(gm_names[pr]) : SCORE_IS_DRUMS(pr) ? tr("Drum kit") : fn ? fn : tr("Keyboard"));
    }
    staff_write_sounds(a->score.npch ? (const char (*)[24])sounds : NULL);
    int32_t playing = a->w_playing && l->running ? score_play_tick(&a->score, l->pos) : -1;
    if (a->rec == 2)                                /* what is recorded now */
        playing = a->rec_from + (int32_t)((lm_mono_ms() - rec_zero(a)) * rec_bpm(a) * SCORE_PPQ / 60000.0);
    if (a->w_playing && !l->running)
        a->w_playing = false;
    int32_t look = playing >= 0 ? playing : a->score.cursor;
    if (look != a->w_seen) {                        /* bring the cursor, or what is heard, into sight */
        a->w_seen = look;
        int total, view, x = staff_write_x(w, top, bottom - wlsbar_w(), a->w_scroll, look), edge = staff_write_x(w, top, bottom - wlsbar_w(), 0, 0);
        staff_write_extent(w, top, bottom - wlsbar_w(), &a->score, &total, &view);
        if (x < edge || x > edge + view * 4 / 5)
            a->w_scroll += x - edge - view / 3;
    }
    struct wlsbar bar = write_bar(a, top, bottom);
    int32_t from, to;
    selection(a, &from, &to);
    if (a->w_move) {                                /* a carried selection shows where it will land */
        from = a->mv_from + a->mv_dt;
        to = a->mv_to + a->mv_dt;
    }
    staff_write_paint(w, top, bottom - wlsbar_w(), &a->score, a->w_scroll, playing, from, to, a->w_pitch ? &a->w_ghost : NULL);
    if (a->w_move || a->w_pitch)                       /* the part squares: let go on one and the note goes to that part */
        for (int i = 0; i < SCORE_PARTS; i++) {
            struct rect r = part_drop(a, i);
            uint32_t c = i ? song_colour(i, 0) : 0x2f6fe0u;
            char num[2] = { (char)('1' + i), 0 };
            wlwin_round_fill(w, r.x - 2, r.y - 2, r.w + 4, r.h + 4, 7, a->w_drop == i + 1 ? 0xffffffu : lm_theme.background);
            wlwin_round_fill(w, r.x, r.y, r.w, r.h, 6, c);
            wlwin_text(w, r.x + (r.w - lm_font_text_width(num)) / 2, r.y + (r.h - LM_FONT_H) / 2, num, 1, 0xffffffu, r.w);
        }
    wlwin_fill(w, 0, bar.y, w->bw, bar.h, lm_theme.background);
    wlsbar_h_paint(w, &bar, a->w_grab >= 0);
}

/* the bar under the notes of a song: where it is, and a pull seeks */
static struct wlsbar seek_bar(const struct app *a)
{
    int bottom = key_rect(a, NOTE_LO).y, view = LOOK_MS, len = a->lesson.song ? a->lesson.song->length : 0;
    double pos = a->lesson.pos < 0 ? 0 : a->lesson.pos > len ? len : a->lesson.pos;
    return (struct wlsbar){ 0, bottom - wlsbar_w(), a->win.bw, wlsbar_w(), len + view / 2, view, (int)pos };
}

static void paint_fall_body(struct app *a, uint8_t *due);

static void paint_fall(struct app *a, uint8_t *due)
{
    paint_fall_body(a, due);
    if (!a->writing && a->lesson.song) {
        struct wlsbar bar = seek_bar(a);
        if (wlsbar_on(&bar)) {
            wlwin_fill(&a->win, bar.x, bar.y, bar.w, bar.h, lm_theme.background);
            wlsbar_h_paint(&a->win, &bar, a->seek_grab >= 0);
        }
    }
}

static void paint_fall_body(struct app *a, uint8_t *due)
{
    struct wlwin *w = &a->win;
    int top = panel_h(a), bottom = key_rect(a, NOTE_LO).y;
    wlwin_fill(w, 0, top, w->bw, bottom - top, 0x10131au);
    for (int n = NOTE_LO; n <= NOTE_HI; n += 12)                    /* a faint line at every C */
        wlwin_fill(w, key_rect(a, n).x, top, 1, bottom - top, 0x252a36u);
    const struct lesson *l = &a->lesson;
    if (l->song)
        for (int i = 0; i < l->song->n; i++)                        /* what has to be pressed now */
            if (l->state[i] == NOTE_PENDING && lesson_yours(l, i) && l->song->notes[i].start <= l->pos + 30)
                due[l->song->notes[i].note] = (uint8_t)(1 + l->song->notes[i].hand);
    if (a->writing) {
        paint_write(a, top, bottom);
        return;
    }
    if (a->staff) {
        a->heads = staff_paint(w, top, bottom, l, a->down);
        return;
    }
    if (!l->song) {
        const char *s = tr("Choose a song to learn, or just play");
        wlwin_text(w, (w->bw - lm_font_text_width(s)) / 2, (top + bottom) / 2 - 8, s, 1, lm_theme.text_dim, w->bw);
        return;
    }
    double per_ms = (double)(bottom - top) / LOOK_MS;
    for (int i = 0; i < l->song->nbeats; i++) {                     /* bar lines, to count by */
        const struct song_beat *b = &l->song->beats[i];
        int y = bottom - (int)((b->ms - l->pos) * per_ms);
        if (b->first && y > top && y < bottom)
            wlwin_fill(w, 0, y, w->bw, 1, 0x2c3342u);
        if (y <= top)
            break;
    }
    for (int black = 0; black < 2; black++)
        for (int i = 0; i < l->song->n; i++) {
            const struct song_note *n = &l->song->notes[i];
            if (SONG_IS_DRUM(n->prog) || n->note < NOTE_LO || n->note > NOTE_HI || is_black(n->note) != (black != 0))
                continue;
            if (n->start > l->pos + LOOK_MS)
                break;
            if (n->start + n->dur < l->pos)
                continue;
            struct rect k = key_rect(a, n->note);
            int y1 = bottom - (int)((n->start - l->pos) * per_ms), y0 = bottom - (int)((n->start + n->dur - l->pos) * per_ms);
            y1 = y1 > bottom ? bottom : y1;
            y0 = y0 < top ? top : y0;
            if (y1 - y0 < 4)
                continue;
            uint32_t c = l->state[i] == NOTE_HIT ? lm_theme.btn_amber_lit : l->state[i] == NOTE_MISSED ? lm_theme.btn_red_lit :
                         l->song->multi && n->col > 0 ? lm_mix_rgb(song_colour(n->col, n->hand == HAND_LEFT), 0xffffff, 0.2) : n->hand == HAND_LEFT ? lm_mix_rgb(lm_theme.btn_green_lit, 0x000000, 0.45) : lm_theme.btn_blue_lit;
            wlwin_round_fill(w, k.x + 1, y0, k.w - 2, y1 - y0 - 1, 4, c);
            if (k.w >= 18 && y1 - y0 >= 18) {
                const char *name = song_note_name(n->note);
                char short_name[4];
                snprintf(short_name, sizeof(short_name), "%.*s", name[1] == '#' ? 2 : 1, name);
                wlwin_text(w, k.x + (k.w - lm_font_text_width(short_name)) / 2, y1 - 18, short_name, 1, 0x101318u, k.w);
            }
        }
    if (l->loop_b >= 0) {
        int y = bottom - (int)((l->loop_b - l->pos) * per_ms);
        if (y >= top && y < bottom)
            wlwin_fill(w, 0, y, w->bw, 2, lm_theme.btn_amber);
    }
}

static void text_in(struct wlwin *w, int x, int y, const char *s, double size, uint32_t ink, int max)
{
    wlwin_text_sized(w, x, y, tr(s), size, false, ink, max);
}

static void small_mid(struct wlwin *w, int cx, int y, const char *s, uint32_t ink)
{
    text_in(w, cx - wlwin_text_sized_w(w, tr(s), 0.75, false) / 2, y, s, 0.75, ink, 200);
}

/* the panel's signs, drawn: a bar, a cross, a pointing triangle */
static void icon(struct wlwin *w, int cx, int cy, char what)
{
    const uint32_t ink = 0xf4f5f7u;
    if (what == '-' || what == '+')
        wlwin_round_fill(w, cx - 10, cy - 2, 20, 4, 2, ink);
    if (what == '+')
        wlwin_round_fill(w, cx - 2, cy - 10, 4, 20, 2, ink);
    if (what == '<' || what == '>')
        for (int x = 0; x < 14; x++) {          /* from the point to the base */
            int half = x * 10 / 13;
            wlwin_fill(w, what == '<' ? cx - 7 + x : cx + 6 - x, cy - half, 1, 2 * half + 1, ink);
        }
}

/* a key cap of the panel, with a lamp when `led` is 0 or 1 */
static void cap(struct wlwin *w, struct rect r, const char *s, bool hot, int led)
{
    wlwin_round_fill(w, r.x, r.y + 2, r.w, r.h, 5, 0x0a0b0du);
    wlwin_round_fill(w, r.x, r.y, r.w, r.h - 1, 5, hot ? 0x5b616cu : 0x474c56u);
    wlwin_fill(w, r.x + 4, r.y + 1, r.w - 8, 1, 0x7b828eu);
    if (led >= 0)
        wlwin_round_fill(w, r.x + r.w / 2 - 7, r.y + 4, 14, 4, 2, led ? 0xff6a3du : 0x2a1a17u);
    if (s[0] && !s[1] && strchr("-+<>", s[0])) {
        icon(w, r.x + r.w / 2, r.y + r.h / 2 - 1, s[0]);
    } else {
        small_mid(w, r.x + r.w / 2, r.y + (led >= 0 ? r.h - 21 : (r.h - 14) / 2), s, 0xe8eaeeu);
    }
}

/* the case's colour at the height y */
static uint32_t case_colour(int y)
{
    int c = 58 - (y < 0 ? 0 : y > 290 ? 290 : y) * 30 / 290;
    return (uint32_t)((c << 16) | ((c + 2) << 8) | (c + 8));
}

/* a thin outline with round corners and its name in the upper edge */
static void frame(struct wlwin *w, struct rect r, const char *name)
{
    const uint32_t line = 0x737a86u;
    wlwin_fill(w, r.x + 6, r.y, r.w - 12, 1, line);
    wlwin_fill(w, r.x + 6, r.y + r.h - 1, r.w - 12, 1, line);
    wlwin_fill(w, r.x, r.y + 6, 1, r.h - 12, line);
    wlwin_fill(w, r.x + r.w - 1, r.y + 6, 1, r.h - 12, line);
    static const int8_t arc[][2] = { { 0, 5 }, { 0, 4 }, { 1, 3 }, { 1, 2 }, { 2, 1 }, { 3, 1 }, { 4, 0 }, { 5, 0 } };
    for (size_t i = 0; i < sizeof(arc) / sizeof(arc[0]); i++) {
        int dx = arc[i][0], dy = arc[i][1];
        wlwin_fill(w, r.x + dx, r.y + dy, 1, 1, line);
        wlwin_fill(w, r.x + r.w - 1 - dx, r.y + dy, 1, 1, line);
        wlwin_fill(w, r.x + dx, r.y + r.h - 1 - dy, 1, 1, line);
        wlwin_fill(w, r.x + r.w - 1 - dx, r.y + r.h - 1 - dy, 1, 1, line);
    }
    int tw = name ? wlwin_text_sized_w(w, tr(name), 0.7, false) : 0;
    if (tw) {
        int x = r.x + (r.w - tw) / 2;
        for (int y = r.y - 6; y < r.y + 7; y++)
            wlwin_fill(w, x - 5, y, tw + 10, 1, case_colour(y));
        text_in(w, x, r.y - 6, name, 0.7, 0xc9ced7u, tw + 4);
    }
}

static void paint_knob(struct wlwin *w, const struct app *a, bool hot)
{
    struct rect r = button_rect(a, B_KNOB);
    int cx = r.x + r.w / 2, cy = r.y + r.h / 2;
    for (int i = 0; i <= 10; i++) {                             /* the scale: 270 degrees */
        double t = (135 + 27.0 * i) * 3.14159265 / 180;
        wlwin_round_fill(w, cx + (int)lround(cos(t) * 40) - 2, cy + (int)lround(sin(t) * 40) - 2, 4, 4, 2, i * 10 <= a->volume ? 0xff9a3du : 0x565b64u);
    }
    wlwin_round_fill(w, r.x + 4, r.y + 7, 60, 60, 30, 0x08090bu);
    wlwin_round_fill(w, r.x + 4, r.y + 4, 60, 60, 30, hot ? 0x70767fu : 0x5c626bu);
    wlwin_round_fill(w, r.x + 10, r.y + 10, 48, 48, 24, 0x2b2f36u);
    double t = (135 + 2.7 * a->volume) * 3.14159265 / 180;
    for (int d = 8; d <= 22; d += 2)
        wlwin_round_fill(w, cx + (int)lround(cos(t) * d) - 2, cy + (int)lround(sin(t) * d) - 2, 4, 4, 2, 0xf4f5f7u);
    char s[24];
    snprintf(s, sizeof(s), tr("VOLUME %d"), a->volume);
    small_mid(w, cx, r.y + r.h + 6, s, 0xb9bec7u);
}

#define LCD_BG 0x9fc6a4u
#define LCD_INK 0x14281au
#define LCD_DIM 0x4c6a52u

#define SONG_LINES 4
static int songs_listed(const struct app *a) { return song_builtins() + a->nfiles + 2; }      /* the songs, "Open", "No song" */

static int list_count(const struct app *a)                  /* the lines of the list the display shows: songs or the voices of the group */
{
    int id[MAXV];
    return a->view == VIEW_SONGS ? songs_listed(a) : cat_voices(a, a->cat, id);
}

static struct wlsbar song_bar(const struct app *a)
{
    struct rect l = lcd_rect(a);
    return (struct wlsbar){ l.x + l.w - wlsbar_w() - 6, l.y + 58, wlsbar_w(), SONG_LINES * 22 - 1, list_rows(a, list_count(a)), SONG_LINES, a->view == VIEW_SONGS ? a->song_top : a->v_top };
}

/* what the display's place k (two columns of four) shows in the song list, -1 nothing */
static int song_at(const struct app *a, int k)
{
    int item = (a->song_top + k % 4) * 2 + k / 4;
    return item < songs_listed(a) ? item : -1;
}

static void song_scroll(struct app *a, int top)             /* (the song list, or the voice list) */
{
    int max = list_rows(a, list_count(a)) - SONG_LINES;
    top = LM_CLAMP(top, 0, max > 0 ? max : 0);
    if (a->view == VIEW_SONGS)
        a->song_top = top;
    else
        a->v_top = top;
    a->win.redraw = true;
}

static int voice_at(const struct app *a, int k, const int *id, int n)       /* what place k of the display shows: an index in id, -1 nothing */
{
    (void)id;
    int h = list_rows(a, n), item = (k / 4) * h + a->v_top + k % 4;
    return a->v_top + k % 4 < h && item < n ? item : -1;
}

static void voice_show(struct app *a)                       /* the sounding voice is in sight in its list */
{
    int id[MAXV], n = cat_voices(a, a->cat, id), at = -1;
    for (int i = 0; i < n; i++)
        if (id[i] == cur_voice(a))
            at = i;
    int top = a->v_top;
    int line = at >= 0 ? at % list_rows(a, n) : 0;
    if (at >= 0 && line < top)
        top = line;
    if (at >= 0 && line >= top + SONG_LINES)
        top = line - SONG_LINES + 1;
    int max = list_rows(a, n) - SONG_LINES;
    a->v_top = LM_CLAMP(top, 0, max > 0 ? max : 0);
}

static void paint_lcd(struct wlwin *w, const struct app *a, const struct lesson *l)
{
    struct rect r = lcd_rect(a);
    wlwin_round_fill(w, r.x - 8, r.y - 6, r.w + 16, r.h + 12, 10, 0x08090bu);
    wlwin_round_fill(w, r.x, r.y, r.w, r.h, 5, LCD_BG);
    wlwin_fill(w, r.x + 4, r.y + 2, r.w - 8, 2, 0xb6d8b9u);
    char s[160];
    int voice = cur_voice(a);
    if (voice >= 0)
        snprintf(s, sizeof(s), "%03d  %s", (voice & 127) + 1, voice_name(a, voice));
    else
        snprintf(s, sizeof(s), "%s", voice_name(a, voice));
    if (a->tempo_focus)
    {
        if (l->song)
            snprintf(s, sizeof(s), "TEMPO  %d %%", l->tempo);
        else
            snprintf(s, sizeof(s), tr("TEMPO  %d BPM"), a->bpm);
    }
    text_in(w, r.x + 14, r.y + 8, s, 1.45, LCD_INK, r.w - 120);
    snprintf(s, sizeof(s), "C%d%s", a->base / 12 - 1, a->reverb ? "  REV" : "");
    text_in(w, r.x + r.w - 14 - wlwin_text_sized_w(w, s, 0.8, false), r.y + 12, s, 0.8, LCD_INK, 100);
    static const char *const group[CATS] = { N_("PIANO"), N_("CHROMATIC PERCUSSION"), N_("ORGAN"), N_("GUITAR"), N_("BASS"), N_("STRINGS"), N_("ENSEMBLE"), N_("BRASS"), N_("REED"), N_("PIPE"),
                                             N_("SYNTH LEAD"), N_("SYNTH PAD"), N_("SYNTH EFFECTS"), N_("ETHNIC"), N_("PERCUSSIVE"), N_("SOUND EFFECTS"), N_("DRUM KITS"), N_("OWN SYNTH"), N_("VARIATIONS") };
    bool songs = a->view == VIEW_SONGS;
    text_in(w, r.x + 14, r.y + 40, songs ? N_("SELECT A SONG") : group[a->cat], 0.75, LCD_DIM, r.w - 28);
    wlwin_fill(w, r.x + 10, r.y + 55, r.w - 20, 1, LCD_DIM);
    int id[MAXV], n = songs ? ROWS : cat_voices(a, a->cat, id), vn = n;
    for (int k = 0; k < ROWS && (songs || n > 0); k++) {
        struct rect row = button_rect(a, B_ROW + k);
        int item = songs ? song_at(a, k) : voice_at(a, k, id, vn);
        if (item < 0)
            continue;
        char stem[NAME_MAX + 1] = "";
        int own = songs ? item - song_builtins() : -1;          /* the folder's files, without .mid */
        if (own >= 0 && own < a->nfiles) {
            snprintf(stem, sizeof(stem), "%s", a->files[own]);
            char *dot = strrchr(stem, '.');
            if (dot)
                *dot = 0;
        }
        const char *name = !songs ? voice_name(a, id[item]) : item < song_builtins() ? song_builtin_name(item) : stem[0] ? stem :
                           item == songs_listed(a) - 2 ? tr("Open a MIDI file...") : tr("No song (free play)");
        bool on = songs ? item == a->song_no : id[item] == voice;
        if (on || a->hover == B_ROW + k)
            wlwin_fill(w, row.x, row.y, row.w - 6, row.h, on ? LCD_INK : 0x86b08cu);
        text_in(w, row.x + 6, row.y + 2, name, 0.85, on ? LCD_BG : LCD_INK, row.w - 16);
    }
    if (list_has_bar(a)) {
        struct wlsbar bar = song_bar(a);
        wlwin_round_fill(w, bar.x, bar.y, bar.w, bar.h, bar.w / 2, 0x86b08cu);
        wlsbar_paint(w, &bar, a->song_grab >= 0);
    }
    if (!n)
        text_in(w, r.x + 14, r.y + 66, tr("No SoundFont. Install fluid-soundfont-gm."), 0.85, LCD_INK, r.w - 28);
    wlwin_fill(w, r.x + 10, r.y + r.h - 22, r.w - 20, 1, LCD_DIM);
    static const char *const modes[3] = { N_("LISTEN"), N_("WAIT"), N_("PLAY") };
    if (!l->song)
        snprintf(s, sizeof(s), tr("FREE PLAY"));
    else if (l->mode != LESSON_LISTEN && (l->done || l->hits || l->misses || l->wrong))
        snprintf(s, sizeof(s), tr("%sRIGHT %d  MISSED %d  WRONG %d"), l->done ? N_("DONE!  ") : "", l->hits, l->misses, l->wrong);
    else
        snprintf(s, sizeof(s), "%s   %s   %d%%", a->song.title, modes[l->mode], l->tempo);
    text_in(w, r.x + 14, r.y + r.h - 18, s, 0.75, LCD_INK, r.w - 28);
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    uint8_t down[128];
    char midi[48], err[64];
    bool sustain;
    uint8_t due[128] = { 0 };
    pthread_mutex_lock(&a->lock);
    memcpy(down, a->down, sizeof(down));
    memcpy(midi, a->midi_name, sizeof(midi));
    memcpy(err, a->sound_err, sizeof(err));
    sustain = a->space || a->pedal;
    wlwin_fill(w, 0, 0, w->bw, w->bh, lm_theme.background);
    paint_fall(a, due);
    struct lesson l = a->lesson;                /* a copy of the numbers; only they are used below */
    pthread_mutex_unlock(&a->lock);

    const int bar = panel_h(a);
    for (int y = 0; y < bar; y += 2) {        /* the case: graphite, lighter at the top */
        wlwin_fill(w, 0, y, w->bw, 2, case_colour(y));
    }
    wlwin_fill(w, 0, 0, w->bw, 2, 0x8b919cu);
    wlwin_fill(w, 0, bar - 4, w->bw, 4, 0x8e1f2bu);             /* the felt, with a grip to pull it by */
    wlwin_round_fill(w, w->bw / 2 - 24, bar - 4, 48, 4, 2, a->edge_down ? 0xffc0a0u : 0xd9707au);

    const char *group_names[G_COUNT] = { N_("MASTER"), N_("OCTAVE"), N_("SOUND GROUPS"), N_("MODE"), N_("HAND"), a->tempo_focus ? N_("TEMPO") : a->view == VIEW_SONGS ? N_("SONG") : N_("VOICE"),
                                         N_("LESSON"), N_("TEMPO"), N_("NOTES"), N_("STUDIO"), N_("WORDS"), N_("HELP"), N_("BACKING") };
    for (int g = 0; g < G_COUNT; g++)
        frame(w, group_rect(a, g), group_names[g]);
    if (a->drag >= 0) {                                 /* the grid, and where the carried one would land */
        for (int y = GRID; y < bar - 4; y += 2 * GRID)
            for (int x = GRID; x < w->bw; x += 2 * GRID)
                wlwin_fill(w, x, y, 1, 1, 0x6d7480u);
        struct rect r = group_rect(a, a->drag);
        int x = (int)a->px - a->drag_dx, y = (int)a->py - a->drag_dy;
        struct place np[G_COUNT];
        bool ok = drop(a, a->drag, x, y, np);
        struct rect to[G_COUNT];
        if (ok)
            layout_of(a, np, to);
        struct rect g = ok ? to[a->drag] : (struct rect){ x, y, r.w, r.h };
        uint32_t c = ok ? 0x5fd27au : 0xe0605au;
        wlwin_fill(w, g.x, g.y, g.w, 2, c);
        wlwin_fill(w, g.x, g.y + g.h - 2, g.w, 2, c);
        wlwin_fill(w, g.x, g.y, 2, g.h, c);
        wlwin_fill(w, g.x + g.w - 2, g.y, 2, g.h, c);
    }
    paint_knob(w, a, a->hover == B_KNOB || a->knob_down);
    cap(w, button_rect(a, B_REVERB), N_("REVERB"), a->hover == B_REVERB, a->reverb);
    cap(w, button_rect(a, B_DOWN), "<", a->hover == B_DOWN, -1);
    cap(w, button_rect(a, B_UP), ">", a->hover == B_UP, -1);
    paint_lcd(w, a, &l);

    static const char *const cats[CATS] = { N_("PIANO"), N_("CHROM"), N_("ORGAN"), N_("GUITAR"), N_("BASS"), N_("STRING"), N_("ENSEM"), N_("BRASS"), N_("REED"), N_("PIPE"), N_("LEAD"), N_("PAD"),
                                            N_("FX"), N_("ETHNIC"), N_("PERC"), N_("SFX"), N_("DRUMS"), N_("SYNTH"), N_("VARI.") };
    int sounding_cat = voice_cat(cur_voice(a));
    for (int i = 0; i < CATS; i++) {
        int bi = i < CAT_BUTTONS ? B_CAT + i : B_VAR;
        cap(w, button_rect(a, bi), cats[i], a->hover == bi, i == sounding_cat || (i == CAT_VAR && a->cat == CAT_VAR && cur_voice(a) >= 256));
    }

    static const char *const hand_names[3] = { N_("BOTH"), N_("RIGHT"), N_("LEFT") };
    char tempo_label[16];
    if (l.song)
        snprintf(tempo_label, sizeof(tempo_label), "%d%%", l.tempo);
    else
        snprintf(tempo_label, sizeof(tempo_label), "%d BPM", a->bpm);
    const char *names[B_CAT - B_PREV] = { "-", "+", N_("SONG"), N_("LISTEN"), N_("WAIT"), N_("PLAY"), l.running ? N_("PAUSE") : N_("START"), N_("RESTART"), hand_names[l.hands], tempo_label,
                                          l.loop_a < 0 ? N_("LOOP") : l.loop_b < 0 ? N_("LOOP A") : N_("LOOP A-B"), N_("METRONOME"), N_("STAFF"), N_("LAB"), N_("WRITE"), N_("HELP"), N_("WORDS") };
    {
        struct rect r = button_rect(a, B_BAND);
        cap(w, r, N_("BAND"), a->hover == B_BAND, a->band && l.song && l.song->multi);
    }
    cap(w, button_rect(a, B_ACC), N_("AUTO"), a->hover == B_ACC, a->acc_on);
    cap(w, button_rect(a, B_STYLE), accomp_style_names[a->acc_style], a->hover == B_STYLE, -1);
    cap(w, button_rect(a, B_ACV), N_("CHORD"), a->hover == B_ACV, a->acc_pick == 1);
    cap(w, button_rect(a, B_ABV), N_("BASS"), a->hover == B_ABV, a->acc_pick == 2);
    for (int i = B_PREV; i < B_CAT; i++) {
        if (i == B_START)
            continue;
        int led = i >= B_LISTEN && i <= B_PLAY ? i == B_LISTEN + l.mode : -1;
        if (i == B_STAFF)
            led = a->staff;
        if (i == B_LAB)
            led = a->lab;
        if (i == B_WRITE)
            led = a->writing;
        if (i == B_HELP)
            led = a->helping;
        if (i == B_WORDS)
            led = a->words;
        if (i == B_CLICK)                           /* the lamp blinks with the beat */
            led = a->click_on && lm_mono_ms() - a->click_ms < (a->click_first ? 160 : 90);
        bool on = (i == B_TEMPO && a->tempo_focus) || (i == B_START && l.running) || (i == B_LOOP && l.loop_a >= 0) || (i == B_CLICK && a->click_on) || (i == B_SONG && a->view == VIEW_SONGS);
        struct rect r = button_rect(a, i);
        cap(w, r, names[i - B_PREV], a->hover == i || on, led);
    }
    {
        int ks[TRANS_N], n = trans_list(a, ks);
        for (int i = 0; i < n; i++) {
            int id = trans_btn[ks[i]].id;
            struct rect r = trans_rect(a, i);
            bool playing = a->writing ? a->w_playing : l.running;
            char snap[24];
            snprintf(snap, sizeof(snap), tr("SNAP %s"), rec_grid_names[a->rec_snap]);
            cap(w, r, id == WR_SNAP ? snap : "", a->t_hover == id || (id == WR_REC && a->rec) || (id == WR_PLAY && playing), -1);
            int cx = r.x + r.w / 2, cy = r.y + r.h / 2 - 1;
            const uint32_t ink = 0xf4f5f7u;
            if (id == WR_BEGIN || id == WR_END) {   /* a bar and a triangle */
                int dir = id == WR_BEGIN ? -1 : 1;
                wlwin_fill(w, dir < 0 ? cx - 7 : cx + 6, cy - 6, 2, 13, ink);
                for (int x = 0; x < 10; x++) {
                    int half = x * 6 / 9;
                    wlwin_fill(w, dir < 0 ? cx - 4 + x : cx + 4 - x, cy - half, 1, 2 * half + 1, ink);
                }
            } else if (id == WR_BACK || id == WR_ON) {
                int dir = id == WR_BACK ? -1 : 1;           /* a step: two small chevrons, << or >> */
                for (int k = 0; k < 2; k++) {
                    int x0 = cx + dir * (k * 6 - 4) - dir * 2;
                    for (int i = 0; i < 5; i++) {
                        int px = x0 + dir * i - (dir < 0 ? 1 : 0);
                        wlwin_fill(w, px, cy - 4 + i, 2, 2, ink);
                        wlwin_fill(w, px, cy + 3 - i, 2, 2, ink);
                    }
                }
            } else if (id == WR_PLAY && playing) {  /* stop: a square */
                wlwin_round_fill(w, cx - 6, cy - 6, 12, 12, 2, ink);
            } else if (id == WR_PLAY) {             /* play: a triangle that points on */
                for (int x = 0; x < 12; x++) {
                    int half = (12 - x) * 7 / 12;
                    wlwin_fill(w, cx - 5 + x, cy - half, 1, 2 * half + 1, ink);
                }
            } else if (id == WR_REC) {              /* a red disc, brighter when it records */
                wlwin_round_fill(w, cx - 6, cy - 6, 13, 13, 6, a->rec ? 0xff4a3du : 0xc23a30u);
            }
        }
        const char *t = a->t_hover != WR_NONE && lm_mono_ms() - a->w_hover_ms >= 600 ? trans_tip(a, a->t_hover) : NULL;
        if (t && *t) {                              /* the tooltip, under the button */
            struct rect r = trans_rect(a, trans_find(a, a->t_hover));
            int tw = lm_font_text_width(t) + 12, x = r.x + r.w / 2 - tw / 2;
            x = x < 4 ? 4 : x + tw > w->bw - 4 ? w->bw - 4 - tw : x;
            wlwin_round_fill(w, x, r.y + r.h + 4, tw, 22, 4, 0x20242bu);
            wlwin_text(w, x + 6, r.y + r.h + 4 + (22 - LM_FONT_H) / 2, t, 1, 0xf2f0eau, tw);
        }
    }
    char s[128];
    for (int black = 0; black < 2; black++)
        for (int n = NOTE_LO; n <= NOTE_HI; n++) {
            if (is_black(n) != (black != 0))
                continue;
            struct rect r = key_rect(a, n);
            uint32_t c = down[n] ? lm_theme.accent : black ? 0x1c1f24u : 0xf2f0eau;
            wlwin_fill(w, r.x, r.y, r.w, r.h, 0x0c0d10u);
            wlwin_fill(w, r.x + 1, r.y, r.w - 2, r.h - 1, c);
            if (due[n] && !down[n])                 /* press me */
                wlwin_round_fill(w, r.x + 2, r.y + 2, r.w - 4, 10, 4, due[n] == 1 + HAND_LEFT ? lm_theme.btn_green_lit : lm_theme.btn_blue_lit);
            for (int k = 0; k < N_KEYS; k++)
                if (a->base + g_keys[k].semi == n) {
                    char cp[2] = { g_keys[k].cap, 0 };
                    label(w, (struct rect){ r.x, r.y + r.h - (black ? 22 : 40), r.w, 18 }, cp, black || down[n] ? 0xffffffu : 0x505660u);
                }
            if (!black && n % 12 == 0) {
                snprintf(s, sizeof(s), "C%d", n / 12 - 1);
                label(w, (struct rect){ r.x, r.y + r.h - 20, r.w, 18 }, s, down[n] ? 0xffffffu : 0x8a909au);
            }
        }

    int y = w->bh - STAT_H + 4;
    if (err[0])
        snprintf(s, sizeof(s), "%s", err);
    else if (a->note_msg[0])
        snprintf(s, sizeof(s), "%s", a->note_msg);
    else if (a->acc_pick)
        snprintf(s, sizeof(s), tr("Choose the sound of the %s: a group, then a sound in the list"), a->acc_pick == 1 ? "chords" : "bass");
    else if (a->hover == B_ACV || a->hover == B_ABV)
        snprintf(s, sizeof(s), tr("%s: %s (press to change)"), a->hover == B_ACV ? tr("Chord sound") : tr("Bass sound"), voice_name(a, a->hover == B_ACV ? a->acc_cprog : a->acc_bprog));
    else if (midi[0])
        snprintf(s, sizeof(s), "MIDI: %s", midi);
    else
        snprintf(s, sizeof(s), tr("No MIDI keyboard"));
    wlwin_text(w, 12, y, s, 1, lm_theme.text, w->bw / 2 - 16);
    struct rect hp = help_pill(a);
    bool hot = a->inside_win && inside(hp, a->px, a->py);
    wlwin_round_fill(w, hp.x, hp.y, hp.w, hp.h, 6, hot || a->helping ? lm_theme.button_hover : lm_theme.field);
    wlwin_text(w, hp.x + 8, y, tr("? Help (F1)"), 1, lm_theme.text_soft, hp.w);
    const char *hint = drumming(a) ? tr("Z kick   X snare   D clap   G hi-hat   J open hat   2 crash   3 ride") : sustain ? tr("Sustain") :
                       l.song ? tr("Enter: start / pause   Backspace: restart   Space: sustain") : tr("Space: sustain   Left / Right: octave   Up / Down: sound");
    wlwin_text(w, hp.x - 12 - lm_font_text_width(hint), y, hint, 1, sustain ? lm_theme.accent : lm_theme.text, w->bw / 2);

    FILE *f = g_dump ? fopen(g_dump, "w") : NULL;
    if (f) {
        fprintf(f, "state instrument=%d volume=%d reverb=%d base=%d sustain=%d midi=%d\n", a->inst, a->volume, a->reverb, a->base, sustain, midi[0] != 0);
        fprintf(f, "panel %d\n", bar);
        fprintf(f, "lcd view=%d cat=%d voice=%d tempo_focus=%d\n", a->view, a->cat, cur_voice(a), a->tempo_focus);
        fprintf(f, "staff on=%d heads=%d\n", a->staff, a->staff ? a->heads : 0);
        {
            const struct song *ws = a->lesson.song;
            int idx[SONG_MAX_TEXTS], nw = ws ? words_collect(ws, idx, SONG_MAX_TEXTS) : 0;
            fprintf(f, "words open=%d n=%d\n", a->words, nw);
        }
        fprintf(f, "helpcard open=%d pill %d %d\n", a->helping, help_pill(a).x + help_pill(a).w / 2, help_pill(a).y + help_pill(a).h / 2);
        if (a->helping) {
            struct wlcard hc;
            help_rect(a, &hc);
            wlhelp_dump(&a->hlp, f, &hc);
        }
        fprintf(f, "lab open=%d slot=%d used=%d%d%d%d cutoff=%d wave=%d\n", a->lab, a->lab_slot, a->used[0], a->used[1], a->used[2], a->used[3],
                a->patch.p[LAB_CUTOFF], a->patch.p[LAB_WAVE1]);
        if (a->lab) {
            struct wlcard c;
            lab_rect(a, &c);
            static const struct { const char *name; int what, k; } at[] = { { "bass", 0, 0 }, { "save", 2, 0 }, { "close", 3, 0 }, { "sine", 4, 0 },
                                                                            { "user1", 1, 0 }, { "cutoff", 5, LAB_CUTOFF } };
            for (int i = 0; i < (int)(sizeof(at) / sizeof(at[0])); i++) {
                int x, y;
                soundlab_at(&c, at[i].what, at[i].k, &x, &y);
                fprintf(f, "%s %d %d\n", at[i].name, x, y);
            }
        }
        if (a->writing) {
            struct wlcard cc;
            writer_rect(a, &cc);
            fprintf(f, "wcard %d %d %d %d\n", cc.x, cc.y, cc.w, cc.h);
        }
        fprintf(f, "write on=%d notes=%d cursor=%d len=%d meter=%d key=%d vel=%d art=%d voice=%d part=%d prog=%d rec=%d snap=%d texts=%d zoom=%d bars=%d bpm=%d chg=%d marks=%d end=%d hand=%d vol=%d pan=%d pch=%d n0=%d t0=%d h0=%d p0=%d sel=%d name=%s\n", a->writing, a->score.count, a->score.cursor, a->w_len, score_meter_at(&a->score, a->score.cursor), a->score.key, a->score.vel, a->score.art, a->score.voice, a->score.part, a->score.prog[a->score.part], a->rec, rec_grids[a->rec_snap], a->score.ntext, (int)(zoom_levels[a->w_zoom] * 100 + 0.5), score_bar_index(&a->score, a->score.cursor) + 1, score_bpm_at(&a->score, a->score.cursor), a->score.nchg, a->score.nmark, score_end(&a->score), a->w_hand, a->score.vol[a->score.part], a->score.pan[a->score.part], a->score.npch,
                a->score.count ? a->score.n[0].note : -1, a->score.count ? a->score.n[0].tick : -1, a->score.count ? a->score.n[0].hand : -1, a->score.count ? a->score.n[0].part : -1, a->w_anchor >= 0 && a->w_anchor != a->score.cursor, a->w_name);
        if (a->writing) {
            struct wlcard c;
            writer_rect(a, &c);
            static const struct { const char *name; int id; } at[] = { { "wname", WR_NAME }, { "wsave", WR_SAVE }, { "wrest", WR_REST }, { "wundo", WR_UNDO },
                                                                       { "wlen8", WR_LEN8 }, { "wlen4", WR_LEN4 }, { "wlen2", WR_LEN2 }, { "wclose", WR_CLOSE },
                                                                       { "wredo", WR_REDO },
                                                                       { "wup", WR_UP }, { "wpart", WR_PART }, { "wsound", WR_SOUND }, { "wsoundnext", WR_SOUNDNEXT }, { "wbegin", WR_BEGIN }, { "wend", WR_END }, { "wplay", WR_PLAY }, { "wback", WR_BACK }, { "wforward", WR_ON }, { "wtext", WR_TEXT }, { "wlyrics", WR_LYRICS }, { "wchords", WR_CHORDS }, { "wnotext", WR_NOTEXT }, { "wrec", WR_REC }, { "wsnap", WR_SNAP }, { "wvoice", WR_VOICE }, { "wtrip", WR_TRIP }, { "wstacc", WR_STACC }, { "waccent", WR_ACCENT }, { "wzoomin", WR_ZOOMIN }, { "wzoomout", WR_ZOOMOUT }, { "wxml", WR_XML }, { "wkeysharp", WR_KEYSHARP }, { "wkeyflat", WR_KEYFLAT }, { "wnatural", WR_NATURAL }, { "wmf", WR_MF }, { "wff", WR_FF }, { "wpp", WR_PP }, { "wcopy", WR_COPY }, { "wpaste", WR_PASTE }, { "wall", WR_ALL },
                                                                       { "whand", WR_HAND }, { "wlen1", WR_LEN1 }, { "wlen16", WR_LEN16 }, { "wdot", WR_DOT }, { "wsharp", WR_SHARP }, { "wflat", WR_FLAT }, { "wdelete", WR_DELETE }, { "wcut", WR_CUT }, { "wp", WR_P }, { "wmp", WR_MP }, { "wf", WR_F }, { "wdown", WR_DOWN }, { "woctup", WR_OCTUP }, { "woctdown", WR_OCTDOWN }, { "wnew", WR_NEW }, { "wfrom", WR_FROM }, { "wkeyname", WR_KEYNAME }, { "wsoundnext2", WR_SOUNDNEXT }, { "wvolm", WR_VOLM }, { "wvolp", WR_VOLP }, { "wvol", WR_VOL }, { "wpanl", WR_PANL }, { "wpanr", WR_PANR }, { "wpan", WR_PAN }, { "wpch", WR_PCH }, { "wsoundprev", WR_SOUNDPREV }, { "wfermata", WR_FERMATA }, { "wtrill", WR_TRILL }, { "wmordent", WR_MORDENT }, { "wgrace", WR_GRACE }, { "wturn", WR_TURN }, { "wcroot", WR_CROOT }, { "wcqual", WR_CQUAL }, { "wcinv", WR_CINV }, { "wcadd", WR_CADD }, { "wctyped", WR_CTYPED }, { "wapat", WR_APAT }, { "wabass", WR_ABASS }, { "wafill", WR_AFILL }, { "wdstyle", WR_DSTYLE }, { "wdfill", WR_DFILL }, { "wimord", WR_IMORDENT }, { "witurn", WR_ITURN }, { "wtrem", WR_TREM }, { "warp", WR_ARPEGGIO }, { "wgliss", WR_GLISS }, { "wslur", WR_SLUR }, { "wcresc", WR_CRESC }, { "wdim", WR_DIM }, { "wsegno", WR_SEGNO }, { "wcoda", WR_CODA }, { "wtocoda", WR_TOCODA }, { "wfine", WR_FINE }, { "wdc", WR_DC }, { "wds", WR_DS }, { "writ", WR_RIT }, { "waccel", WR_ACCEL }, { "wmeter", WR_METER }, { "wslower", WR_SLOWER }, { "wfaster", WR_FASTER }, { "winsbar", WR_INSBAR }, { "wdelbar", WR_DELBAR }, { "wrepstart", WR_REPSTART }, { "wrepend", WR_REPEND }, { "wvolta1", WR_VOLTA1 }, { "wvolta2", WR_VOLTA2 }, { "wclearbar", WR_CLEARBAR }, { "wtrdown", WR_TRDOWN }, { "wtrup", WR_TRUP }, { "wtroctdown", WR_TROCTDOWN }, { "wtroctup", WR_TROCTUP } };
            {
                struct wlsbar wb = writer_bar(&c);
                fprintf(f, "wbar %d %d %d %d rows=%d\n", wb.x + wb.w / 2, wb.y, wb.w, wb.h, a->w_pick ? writer_pick_top() : a->w_rows);
            }
            for (int i = 0; i < (int)(sizeof(at) / sizeof(at[0])); i++) {
                int x, y;
                writer_place(&c, at[i].id, &x, &y);
                if (trans_find(a, at[i].id) >= 0) {
                    struct rect r = trans_rect(a, trans_find(a, at[i].id));
                    x = r.x + r.w / 2, y = r.y + r.h / 2;
                }
                fprintf(f, "%s %d %d\n", at[i].name, x, y);
            }
            for (int i = 0; i < SCORE_PARTS; i++) {          /* the part squares (they show only while a note is carried) */
                struct rect r = part_drop(a, i);
                fprintf(f, "wdrop%d %d %d\n", i, r.x + r.w / 2, r.y + r.h / 2);
            }
            if (a->w_pick) {                                /* the sound chooser's choices */
                for (int i = 0; i <= 128; i++) {
                    int x, y;
                    writer_place(&c, i == 128 ? WR_PKBACK : WR_PK0 + i, &x, &y);
                    if (i == 128)
                        fprintf(f, "wpkback %d %d\n", x, y);
                    else
                        fprintf(f, "wpk%d %d %d\n", i, x, y);
                }
                int ax, ay;
                writer_place(&c, WR_PKALL, &ax, &ay);
                fprintf(f, "wpkall %d %d all=%d\n", ax, ay, a->w_pick_all);
            }
            int total, view, top = panel_h(a), bottom = key_rect(a, NOTE_LO).y - wlsbar_w();
            staff_write_extent(&a->win, top, bottom, &a->score, &total, &view);
            fprintf(f, "wline %d %d\n", staff_write_line(&a->win, top, bottom - wlsbar_w(), a->w_scroll, a->score.cursor), (top + bottom) / 2);
            fprintf(f, "wstaff %d %d\n", staff_write_x(&a->win, top, bottom, a->w_scroll, 0), (top + bottom) / 2);
        }
        fprintf(f, "metro on=%d bpm=%d clicks=%d\n", a->click_on, a->bpm, a->clicks);
        fprintf(f, "acc on=%d style=%d have=%d run=%d root=%d quality=%d bass=%d split=%d notes=%d emitted=%d\n", a->acc_on, a->acc_style, a->acc_have, a->acc_run, a->acc_chord.root, a->acc_chord.quality,
                a->acc_chord.bass, acc_split(a), a->acc_sc.count, a->acc_emitted);
        fprintf(f, "accsound chord=%d bass=%d pick=%d\n", a->acc_cprog, a->acc_bprog, a->acc_pick);
        fprintf(f, "down");
        for (int n = 0; n < 128; n++)
            if (down[n])
                fprintf(f, " %d", n);
        fprintf(f, "\n");
        fprintf(f, "lesson song=%d mode=%d hands=%d tempo=%d running=%d done=%d hits=%d misses=%d wrong=%d\n", a->song_no, l.mode, l.hands, l.tempo,
                l.running, l.done, l.hits, l.misses, l.wrong);
        fprintf(f, "due");
        for (int n = 0; n < 128; n++)
            if (due[n])
                fprintf(f, " %d", n);
        fprintf(f, "\n");
        for (int i = 0; i < B_ALL; i++) {
            struct rect r = button_rect(a, i);
            fprintf(f, "button %d %d %d\n", i, r.x + r.w / 2, r.y + r.h / 2);
        }
        if (list_has_bar(a)) {
            struct wlsbar bar = song_bar(a);
            fprintf(f, "sbar %d %d %d %d top=%d\n", bar.x, bar.y, bar.w, bar.h, a->view == VIEW_SONGS ? a->song_top : a->v_top);
        }
        for (int g = 0; g < G_COUNT; g++) {
            struct rect r = group_rect(a, g);
            fprintf(f, "group %d %d %d %d %d\n", g, r.x, r.y, r.w, r.h);
        }
        for (int n = NOTE_LO; n <= NOTE_HI; n++) {
            struct rect r = key_rect(a, n);
            fprintf(f, "key %d %d %d\n", n, r.x + r.w / 2, r.y + r.h - 6);
        }
        fclose(f);
    }
    if (a->helping)
        paint_help(a);
    else if (a->card)
        paint_card(a);
    else if (a->lab)
        paint_lab(a);
    else if (a->writing)
        paint_writer(a);
    else if (a->words)
        paint_words(a);
}

/* ---- input ---- */

static void set_volume(struct app *a, int v)
{
    pthread_mutex_lock(&a->lock);
    a->volume = LM_CLAMP(v, 0, 100);
    synth_volume(a->synth, a->volume);
    pthread_mutex_unlock(&a->lock);
    a->win.redraw = true;
}

static void select_voice(struct app *a, int id)
{
    bool was_drums = drumming(a);
    pthread_mutex_lock(&a->lock);
    if (id >= 0) {
        a->program = id;
        a->inst = SYNTH_SAMPLED;
        synth_set_program(a->synth, id);
    } else if (id <= VOICE_LAB) {
        a->inst = SYNTH_LAB;
        a->lab_slot = id == VOICE_LAB ? -1 : VOICE_USER - id;
        if (a->lab_slot >= 0)
            a->patch = a->user[a->lab_slot];
        synth_set_patch(a->synth, &a->patch);
    } else {
        a->inst = id == -4 ? SYNTH_DRUMS : -1 - id;
    }
    synth_set_instrument(a->synth, a->inst);
    if (drumming(a) && !was_drums)
        a->base = BASE_MIN;                         /* the kit is at C2 */
    pthread_mutex_unlock(&a->lock);
    if (!(a->cat == CAT_VAR && id >= 256))                  /* (chosen from the list of all the variations: it stays) */
        a->cat = voice_cat(id);
    a->last[a->cat] = id;
    voice_show(a);
    a->view = VIEW_VOICES;
    conf_save(a);
    a->win.redraw = true;
}

/* - and +: through every voice there is, group after group */
static void step_voice(struct app *a, int by)
{
    int all[CATS * MAXV], n = 0, cur = 0;
    for (int c = 0; c < CAT_VAR; c++)                       /* (the list of the variations has the same ones again) */
        n += cat_voices(a, c, all + n);
    for (int i = 0; i < n; i++)
        if (all[i] == cur_voice(a))
            cur = i;
    select_voice(a, all[(cur + by + n) % n]);
}

static void song_shown(struct app *a)
{
    if (a->song_no >= 0)
        song_scroll(a, a->song_no / 2 - 1);             /* the chosen one is in sight */
}

/* - and + : what is being chosen */
static void step(struct app *a, int by)
{
    if (a->tempo_focus) {
        pthread_mutex_lock(&a->lock);
        if (a->lesson.song)
            a->lesson.tempo = LM_CLAMP(a->lesson.tempo + by * 10, 30, 150);
        else
            a->bpm = LM_CLAMP(a->bpm + by * 4, 40, 240);
        pthread_mutex_unlock(&a->lock);
        conf_save(a);
    } else if (a->view == VIEW_SONGS) {
        int n = song_builtins() + a->nfiles, at = a->song_no < 0 ? (by > 0 ? -1 : 0) : a->song_no;
        load_listed(a, (at + by + n) % n);
        song_shown(a);
    } else {
        step_voice(a, by);
    }
}

static void lab_open(struct app *a)
{
    a->words = false;
    a->lab = true;
    a->lab_drag = -1;
    a->lab_msg[0] = 0;
    a->win.redraw = true;
}

static void lab_rect(struct app *a, struct wlcard *c)
{
    c->w = SOUNDLAB_W > a->win.bw - 16 ? a->win.bw - 16 : SOUNDLAB_W;
    c->h = SOUNDLAB_H > a->win.bh - 16 ? a->win.bh - 16 : SOUNDLAB_H;
    wlcard_center(&a->win, c);
}

/* the working patch to the sound */
static void lab_apply(struct app *a)
{
    pthread_mutex_lock(&a->lock);
    synth_set_patch(a->synth, &a->patch);
    pthread_mutex_unlock(&a->lock);
}

static void lab_save(struct app *a)
{
    int k = a->lab_slot;
    for (int i = 0; k < 0 && i < SOUNDLAB_SLOTS; i++)
        if (!a->used[i])
            k = i;
    if (k < 0) {
        snprintf(a->lab_msg, sizeof(a->lab_msg), tr("All four are taken: choose one first"));
        return;
    }
    a->user[k] = a->patch;
    a->used[k] = true;
    a->lab_slot = k;
    a->last[a->cat] = VOICE_USER - k;
    conf_save(a);
}

/* true: the event was the card's */
static bool lab_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    lab_rect(a, &c);
    if (op == LM_WL_POINTER_EVT_MOTION) {
        if (a->lab_drag >= 0) {
            if (soundlab_drag(&c, (int)a->px, (int)a->py, &a->patch, a->lab_drag))
                lab_apply(a);
            a->win.redraw = true;
            return true;
        }
        return wlcard_drag_motion(&a->win, &c, a->px, a->py) || wlcard_over(&a->win, &c, (int)a->px, (int)a->py);
    }
    bool over = wlcard_over(&a->win, &c, (int)a->px, (int)a->py);
    if (op != LM_WL_POINTER_EVT_BUTTON)
        return over;
    if (args[3].u != 1) {
        if (a->lab_drag >= 0)
            conf_save(a);
        a->lab_drag = -1;
        wlcard_drag_release(&a->win);
        return over;
    }
    if (!over)
        return false;                                   /* the window behind stays in use */
    if (args[2].u != 0x110)
        return true;
    a->win.redraw = true;
    a->lab_msg[0] = 0;
    int arg, act = soundlab_press(&c, (int)a->px, (int)a->py, &a->patch, &a->lab_drag, &arg);
    switch (act) {
    case LABACT_CHANGED:
        lab_apply(a);
        conf_save(a);
        break;
    case LABACT_PRESET:
        a->patch = soundlab_presets[arg];
        select_voice(a, VOICE_LAB);
        break;
    case LABACT_SLOT:
        if (a->used[arg])
            select_voice(a, VOICE_USER - arg);
        else
            snprintf(a->lab_msg, sizeof(a->lab_msg), tr("An empty place: SAVE fills it"));
        break;
    case LABACT_SAVE: lab_save(a); break;
    case LABACT_CLOSE: a->lab = false; break;
    default:
        if (a->lab_drag < 0)
            wlcard_drag_press(&a->win, &c, a->px, a->py);
        break;
    }
    return true;
}

static void paint_lab(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    lab_rect(a, &c);
    int16_t scope[SOUNDLAB_SCOPE];
    pthread_mutex_lock(&a->lock);
    memcpy(scope, a->scope, sizeof(scope));
    pthread_mutex_unlock(&a->lock);
    w->card_float = true;
    wlcard_frame_at(w, &c, c.x, c.y, c.w, c.h, tr("Sound Lab"), lm_theme.accent, lm_theme.card, lm_theme.text_bright, false);
    w->card_float = false;
    soundlab_paint(w, &c, &a->patch, a->used, a->lab_slot, scope, a->lab_msg);
}

/* ---- writing notes ---- */

static void writer_rect(struct app *a, struct wlcard *c)
{
    c->w = WRITER_W > a->win.bw - 16 ? a->win.bw - 16 : WRITER_W;
    struct rect trr = trans_rect(a, 0);
    writer_cap(a->w_vis ? a->w_vis : WRITER_SHOWN);
    int vis = writer_vis(a->win.bh - (trr.y + trr.h + 8) - 8);        /* the rows that fit under the transport (or as many as the user pulled it to); the rest scroll */
    c->h = writer_card_h(vis);
    if (a->w_moved && a->w_last_h && a->w_last_h != c->h)           /* a card that was moved grows from its top edge */
        a->win.card_dy += (c->h - a->w_last_h) / 2;
    a->w_last_h = c->h;
    a->w_rows = a->w_rows < 0 ? 0 : a->w_rows > WRITER_ROWS - vis ? WRITER_ROWS - vis : a->w_rows;
    writer_scroll(a->w_rows, vis);
    {                                               /* the sound chooser, when it is open */
        static const char *const groups[19] = { N_("PIANO"), N_("CHROMATIC"), N_("ORGAN"), N_("GUITAR"), N_("BASS"), N_("STRINGS"), N_("ENSEMBLE"), N_("BRASS"), N_("REED"), N_("PIPE"), N_("SYNTH LEAD"), N_("SYNTH PAD"),
                                                N_("SYNTH FX"), N_("ETHNIC"), N_("PERCUSSIVE"), N_("SOUND FX"), N_("KEYBOARD"), N_("DRUM KIT"), N_("VARIATIONS") };
        int now = score_prog_at(&a->score, a->score.part, a->score.cursor);
        writer_pick_all(a->w_pick_all);
        if (a->w_pick == 1)
            writer_pick(1, tr("Choose a sound for the part"), groups, 19, now < 128 ? now / 8 : SCORE_IS_DRUMS(now) ? 17 : SCORE_IS_VARIATION(now) ? 18 : 16);
        else if (a->w_pick == 2 && a->w_pick_group >= 16) {
            int cur = -1;
            for (int i = 0; i < a->w_nlist; i++)
                cur = a->w_list_prog[i] == now ? i : cur;
            writer_pick(2, a->w_pick_group == 16 ? tr("DRUM KIT") : N_("VARIATIONS"), a->w_list_lbl, a->w_nlist, cur);
        } else if (a->w_pick == 2)
            writer_pick(2, groups[a->w_pick_group], &gm_names[a->w_pick_group * 8], 8, now >= a->w_pick_group * 8 && now < a->w_pick_group * 8 + 8 ? now - a->w_pick_group * 8 : -1);
        else
            writer_pick(0, NULL, NULL, 0, -1);
    }
    if (!a->w_moved) {                              /* not dragged: it stays under the transport, whatever the window does */
        a->win.card_dx = 0;
        a->win.card_dy = trr.y + trr.h + 8 - (a->win.bh - c->h) / 2;
    }
    wlcard_center(&a->win, c);
}

static void paint_writer(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    if (a->w_place) {                               /* at first at the top, so the staff below stays clear (set while painting: */
        a->w_place = false;                         /* wlwin forgets an offset before a card's first picture) */
        w->card_dx = 0;
        a->w_moved = false;
    }
    writer_rect(a, &c);
    pthread_mutex_lock(&a->lock);
    const struct score_meter m = score_meters[score_meter_at(&a->score, a->score.cursor)];
    int here = score_prog_at(&a->score, a->score.part, a->score.cursor);       /* the sound the line is on */
    if ((SCORE_IS_DRUMS(here) && here != SCORE_DRUMS) || SCORE_IS_VARIATION(here)) {
        const char *kn = a->font ? sf2_preset_name(a->font, here) : NULL;
        snprintf(a->w_here_name, sizeof(a->w_here_name), SCORE_IS_VARIATION(here) ? "%.28s" : tr("KIT: %.20s"), kn ? kn : "?");
    }
    struct writer_view v = { a->w_len, a->w_dot, a->w_acc, a->w_hand, m.num, m.den, score_bpm_at(&a->score, a->score.cursor), a->score.count,
                             score_bar_index(&a->score, a->score.cursor) + 1, a->score.key, a->score.vel, a->score.art, (int)(zoom_levels[a->w_zoom] * 100 + 0.5), a->score.voice, a->rec, a->score.part, here < 128 ? tr(gm_names[here]) : here == SCORE_DRUMS ? tr("DRUM KIT") : SCORE_IS_DRUMS(here) || SCORE_IS_VARIATION(here) ? a->w_here_name : tr("KEYBOARD SOUND"), song_colour(a->score.part, a->w_hand == 2), rec_grid_names[a->rec_snap], a->w_text, a->w_texting, a->w_playing, a->w_naming, a->w_name, a->w_msg, a->score.vol[a->score.part], a->score.pan[a->score.part], sound_change_at(&a->score), NULL, NULL, NULL, NULL, NULL, NULL };
    snprintf(a->w_chlab[0], sizeof(a->w_chlab[0]), tr("ROOT: %s"), accomp_root_name(a->w_chroot));
    snprintf(a->w_chlab[1], sizeof(a->w_chlab[1]), "%s", tr(accomp_quality_names[a->w_chqual]));
    snprintf(a->w_chlab[2], sizeof(a->w_chlab[2]), tr("INVERSION %d"), a->w_chinv);
    snprintf(a->w_chlab[3], sizeof(a->w_chlab[3]), tr("PATTERN: %s"), tr(accomp_pattern_names[a->w_pat]));
    snprintf(a->w_chlab[4], sizeof(a->w_chlab[4]), tr("BASS: %s"), tr(accomp_bass_names[a->w_bass]));
    snprintf(a->w_chlab[5], sizeof(a->w_chlab[5]), tr("DRUMS: %s"), tr(accomp_drum_names[a->w_drum]));
    v.c_drum = a->w_chlab[5];
    v.c_root = a->w_chlab[0], v.c_qual = a->w_chlab[1], v.c_inv = a->w_chlab[2], v.c_pat = a->w_chlab[3], v.c_bass = a->w_chlab[4];
    char recmsg[64];
    if (a->rec) {
        int left = (rec_bar(a) + SCORE_PPQ - 1) / SCORE_PPQ - a->rec_beat;
        if (a->rec == 1)
            snprintf(recmsg, sizeof(recmsg), tr("Count-in: %d - then play"), left > 0 ? left : 1);
        else
            snprintf(recmsg, sizeof(recmsg), tr("Recording: play. REC or STOP ends it"));
        v.msg = recmsg;
    }
    pthread_mutex_unlock(&a->lock);
    w->card_float = true;
    wlcard_frame_at(w, &c, c.x, c.y, c.w, c.h, tr("Write notes"), lm_theme.accent, lm_theme.card, lm_theme.text_bright, false);
    w->card_float = false;
    writer_paint(w, &c, &v, a->w_hover, a->w_hover >= 0 && lm_mono_ms() - a->w_hover_ms >= 600);
}

static bool draft_path(char *path, size_t n)
{
    if (!conf_path(path, n, true))
        return false;
    char *slash = strrchr(path, '/');
    if (!slash || (size_t)(slash - path) + 18 > n)
        return false;
    strcpy(slash, "/synth-draft.mid");
    return true;
}

static void write_open(struct app *a)
{
    a->writing = true;
    a->lab = a->words = false;
    staff_write_zoom(zoom_levels[a->w_zoom]);
    a->w_grab = -1;
    a->w_line = a->w_selecting = false;
    a->w_anchor = -1;
    a->w_hover = a->t_hover = WR_NONE;
    a->w_msg[0] = 0;
    a->w_naming = a->w_playing = a->w_chord = false;
    a->w_confirm = 0;
    a->w_seen = -1;
    pthread_mutex_lock(&a->lock);
    a->w_mode = a->lesson.mode;
    a->lesson.running = false;
    release_source(a, SRC_SONG);
    char path[600], err[96];
    struct song s;
    if (!a->score.count && draft_path(path, sizeof(path)) && song_midi_load(path, &s, err, sizeof(err))) {     /* where one was */
        score_from_song(&a->score, &s);
        a->score.cursor = score_end(&a->score);
        song_free(&s);
    }
    pthread_mutex_unlock(&a->lock);
    a->w_place = true;
    a->win.redraw = true;
}

static void write_stop(struct app *a)
{
    pthread_mutex_lock(&a->lock);
    rec_stop(a);
    a->lesson.running = false;
    release_source(a, SRC_SONG);
    pthread_mutex_unlock(&a->lock);
    a->w_playing = false;
}

static void write_close(struct app *a)
{
    a->w_pick = 0;
    write_stop(a);
    char path[600];
    pthread_mutex_lock(&a->lock);
    if (draft_path(path, sizeof(path))) {
        if (a->score.count)
            score_save(&a->score, path);
        else
            unlink(path);
    }
    a->writing = a->w_chord = false;
    a->lesson.mode = a->w_mode;
    lesson_restart(&a->lesson);
    pthread_mutex_unlock(&a->lock);
    a->win.redraw = true;
}

/* hear it: the piece becomes the lesson's song, listened to from tick `from` */
static void write_play(struct app *a, int32_t from)
{
    struct song s;
    write_stop(a);
    pthread_mutex_lock(&a->lock);
    bool ok = score_to_song(&a->score, a->w_name[0] ? a->w_name : tr("My piece"), &s);
    double at = score_play_ms(&a->score, from);
    pthread_mutex_unlock(&a->lock);
    if (!ok) {
        snprintf(a->w_msg, sizeof(a->w_msg), tr("Nothing to play yet"));
        return;
    }
    int base = a->base;
    use_song(a, &s, -1);
    a->base = base;                                 /* the keys stay where one writes */
    pthread_mutex_lock(&a->lock);
    struct lesson *l = &a->lesson;
    l->mode = LESSON_LISTEN;
    l->hands = HANDS_BOTH;
    l->loop_a = at > 0 ? (int32_t)at : -1;
    lesson_restart(l);
    l->loop_a = -1;
    l->pos = at - 100;
    lesson_toggle(l);
    a->w_playing = true;
    pthread_mutex_unlock(&a->lock);
}

static void write_save(struct app *a, bool xml)
{
    char name[64], dir[PATH_MAX], path[PATH_MAX + 80];
    snprintf(name, sizeof(name), "%s", a->w_name);
    for (char *p = name; *p; p++)
        if (*p == '/')
            *p = '-';
    if (!name[0] || name[0] == '.') {
        a->w_naming = true;
        snprintf(a->w_msg, sizeof(a->w_msg), tr("Give the piece a name"));
        return;
    }
    if (!songs_dir(dir, sizeof(dir)))
        return;
    for (char *p = dir + 1; *p; p++)                /* ~/Music/Synth may not be there yet */
        if (*p == '/') {
            *p = 0;
            mkdir(dir, 0755);
            *p = '/';
        }
    mkdir(dir, 0755);
    snprintf(path, sizeof(path), "%s/%s.%s", dir, name, xml ? "musicxml" : "mid");
    if ((xml || strcmp(name, a->w_saved)) && !access(path, F_OK) && a->w_confirm != (xml ? WR_XML : WR_SAVE)) {
        a->w_confirm = xml ? WR_XML : WR_SAVE;
        snprintf(a->w_msg, sizeof(a->w_msg), tr("A file of that name is there: SAVE again replaces it"));
        return;
    }
    pthread_mutex_lock(&a->lock);
    bool ok = xml ? score_save_xml(&a->score, name, path) : score_save(&a->score, path);
    pthread_mutex_unlock(&a->lock);
    if (ok && !xml) {
        snprintf(a->w_saved, sizeof(a->w_saved), "%s", name);
        scan_songs(a);
    }
    snprintf(a->w_msg, sizeof(a->w_msg), ok ? xml ? tr("Exported to the songs folder as MusicXML") : tr("Saved: it is in the SONG list") : tr("Could not save"));
}

static void write_tool(struct app *a, int id)
{
    a->win.redraw = true;
    if (id != a->w_confirm)
        a->w_confirm = 0;
    a->w_msg[0] = 0;
    a->w_naming = id == WR_NAME;
    a->w_texting = id == WR_TEXT;
    switch (id) {
    case WR_PLAY:
        if (a->w_playing)
            write_stop(a);
        else
            write_play(a, a->score.cursor);
        return;
    case WR_HERE: write_play(a, a->score.cursor); return;
    case WR_STOP: write_stop(a); return;
    case WR_SNAP:
        a->rec_snap = (a->rec_snap + 1) % 6;
        return;
    case WR_REC:
        if (a->rec) {
            write_stop(a);
            return;
        }
        write_stop(a);
        pthread_mutex_lock(&a->lock);
        score_snapshot(&a->score);
        a->w_chord = false;
        a->w_anchor = -1;
        a->rec_from = a->score.cursor / 12 * 12;
        a->rec_last = a->rec_from;
        a->rec_beat = 0;
        memset(a->rec_on, 0, sizeof(a->rec_on));
        a->rec_t0 = lm_mono_ms();
        a->rec = 1;
        pthread_mutex_unlock(&a->lock);
        return;
    case WR_SAVE: write_save(a, false); return;
    case WR_CLOSE: write_close(a); return;
    case WR_NAME: wltext_end(a->w_name); return;
    case WR_TEXT: wltext_end(a->w_text); return;
    default: break;
    }
    write_stop(a);
    pthread_mutex_lock(&a->lock);
    struct score *s = &a->score;
    int32_t from, to;
    bool sel = selection(a, &from, &to);
    if (id == WR_DELETE || id == WR_UNDO || id == WR_REDO || id == WR_REST || id == WR_NEW || id == WR_FROM || id == WR_BACK || id == WR_ON ||
        id == WR_METER)
        a->w_anchor = -1;
    switch (id) {
    case WR_UP: case WR_DOWN: case WR_OCTUP: case WR_OCTDOWN: {
        int semis = id == WR_UP ? 1 : id == WR_DOWN ? -1 : id == WR_OCTUP ? 12 : -12;
        int32_t mf = from, mt = to;
        if (!sel) {                                         /* nothing selected: what was written last */
            int32_t last = -1;
            for (int i = 0; i < s->count; i++)
                if (s->n[i].tick < s->cursor)
                    last = s->n[i].tick;
            mf = last, mt = last + 1;
        }
        if (mf < 0) {
            snprintf(a->w_msg, sizeof(a->w_msg), tr("Nothing to move: select notes, or write one first"));
            break;
        }
        score_snapshot(s);
        int moved = score_move(s, mf, mt, semis);
        if (moved < 0) {
            score_undo(s);
            a->score.redos = 0;
            snprintf(a->w_msg, sizeof(a->w_msg), tr("That would leave the keyboard"));
        } else if (!moved) {
            score_undo(s);
            snprintf(a->w_msg, sizeof(a->w_msg), tr("Nothing there to move"));
        }
        break;
    }
    case WR_COPY: case WR_CUT:
        if (!sel || !score_copy(s, from, to, &a->w_clip)) {
            snprintf(a->w_msg, sizeof(a->w_msg), tr("Select notes first: Shift+drag on the staff"));
        } else if (id == WR_CUT) {
            score_snapshot(s);
            score_erase(s, from, to);
            s->cursor = from;
            a->w_anchor = -1;
        } else {
            snprintf(a->w_msg, sizeof(a->w_msg), tr("Copied %d notes: PASTE puts them at the blue line"), a->w_clip.count);
            s->cursor = to;                                 /* ready to repeat them after themselves */
            a->w_anchor = -1;
        }
        break;
    case WR_PASTE:
        if (!a->w_clip.count) {
            snprintf(a->w_msg, sizeof(a->w_msg), tr("Nothing copied yet"));
        } else {
            score_snapshot(s);
            score_paste(s, s->cursor, &a->w_clip);
            s->cursor += a->w_clip.span;
            a->w_anchor = -1;
        }
        break;
    case WR_ALL:
        a->w_anchor = 0;
        s->cursor = score_end(s);
        break;
    case WR_LEN1: case WR_LEN2: case WR_LEN4: case WR_LEN8: case WR_LEN16: a->w_len = id - WR_LEN1; break;
    case WR_DOT:
        a->w_dot = !a->w_dot;
        if (a->w_dot)
            s->art &= ~SCORE_TRIPLET;
        break;
    case WR_TRIP:
        s->art ^= SCORE_TRIPLET;
        if (s->art & SCORE_TRIPLET)
            a->w_dot = 0;
        break;
    case WR_STACC: case WR_ACCENT: {
        int flag = id == WR_STACC ? SCORE_STACCATO : SCORE_ACCENT;
        s->art ^= flag;                                     /* for the notes written next, and the selected ones */
        if (sel) {
            score_snapshot(s);
            score_set_art(s, from, to, flag, s->art & flag);
        }
        break;
    }
    case WR_FERMATA: case WR_TRILL: case WR_MORDENT: case WR_GRACE: case WR_TURN: case WR_IMORDENT: case WR_ITURN: case WR_TREM: case WR_ARPEGGIO: case WR_GLISS: {
        int flag = id == WR_FERMATA ? SCORE_FERMATA : id == WR_TRILL ? SCORE_TRILL : id == WR_MORDENT ? SCORE_MORDENT : id == WR_TURN ? SCORE_TURN : id == WR_IMORDENT ? SCORE_IMORDENT :
                   id == WR_ITURN ? SCORE_ITURN : id == WR_TREM ? SCORE_TREM : id == WR_ARPEGGIO ? SCORE_ARPEGGIO : id == WR_GLISS ? SCORE_GLISS : SCORE_GRACE;
        s->art ^= flag;                                     /* for the notes written next, and the selected ones (a note has a trill or a mordent, not both) */
        const int shakes = SCORE_TRILL | SCORE_MORDENT | SCORE_TURN | SCORE_IMORDENT | SCORE_ITURN | SCORE_TREM | SCORE_GLISS;     /* one of these to a note (an arpeggio goes with any) */
        int clash = flag & shakes ? shakes & ~flag : 0;
        if (s->art & flag)
            s->art &= ~clash;
        if (sel) {
            score_snapshot(s);
            score_set_art(s, from, to, flag, s->art & flag);
            if (s->art & flag && clash)
                score_set_art(s, from, to, clash, false);
        }
        break;
    }
    case WR_SLUR: case WR_CRESC: case WR_DIM: {
        int kind = id == WR_SLUR ? SPAN_SLUR : id == WR_CRESC ? SPAN_CRESC : SPAN_DIM;
        if (sel) {
            int32_t first = -1, last = -1;
            int hand = a->w_hand == 3 ? HAND_PEDAL : a->w_hand == 2 ? HAND_LEFT : a->w_hand == 1 ? HAND_RIGHT : -1;
            for (int i = 0; i < s->count; i++)
                if (s->n[i].tick >= from && s->n[i].tick < to && !(s->n[i].art & SCORE_GRACE) && (hand < 0 || s->n[i].hand == hand)) {
                    first = first < 0 ? s->n[i].tick : first;
                    last = s->n[i].tick;
                    hand = hand < 0 ? s->n[i].hand : hand;
                }
            score_snapshot(s);
            if (first < 0 || last <= first || !score_span_toggle(s, first, last, kind, hand)) {
                score_undo(s);
                snprintf(a->w_msg, sizeof(a->w_msg), first < 0 || last <= first ? tr("Select at least two notes of a hand first (Shift+drag)") : tr("Too many curves and hairpins"));
            }
        } else {                                            /* nothing selected: those at the blue line go */
            score_snapshot(s);
            if (!score_span_clear(s, s->cursor, s->cursor)) {
                score_undo(s);
                snprintf(a->w_msg, sizeof(a->w_msg), tr("Select the notes first (Shift+drag): this makes the curve or hairpin over them"));
            }
        }
        break;
    }
    case WR_ZOOMOUT: case WR_ZOOMIN: {
        int z = a->w_zoom + (id == WR_ZOOMIN ? 1 : -1);
        z = z < 0 ? 0 : z > 4 ? 4 : z;
        a->w_scroll = (int)(a->w_scroll * zoom_levels[z] / zoom_levels[a->w_zoom]);
        a->w_zoom = z;
        staff_write_zoom(zoom_levels[z]);
        break;
    }
    case WR_XML: write_save(a, true); return;
    case WR_NATURAL: a->w_acc = a->score.key && a->w_acc == 0 ? 2 : 0; break;    /* with a key: the key's own signs, or a natural sign */
    case WR_KEYFLAT: case WR_KEYSHARP: case WR_KEYNAME:
        score_snapshot(s);
        s->key = id == WR_KEYNAME ? 0 : s->key + (id == WR_KEYSHARP ? 1 : -1);
        s->key = s->key < -7 ? -7 : s->key > 7 ? 7 : s->key;
        break;
    case WR_PP: case WR_P: case WR_MP: case WR_MF: case WR_F: case WR_FF: {
        static const int level[6] = { SCORE_PP, SCORE_P, SCORE_MP, SCORE_MF, SCORE_F, SCORE_FF };
        s->vel = level[id - WR_PP];                         /* the notes written from now on, and the selected ones */
        if (sel) {
            score_snapshot(s);
            score_set_vel(s, from, to, s->vel);
        }
        break;
    }
    case WR_SHARP: a->w_acc = 1; break;
    case WR_FLAT: a->w_acc = -1; break;
    case WR_HAND: a->w_hand = (a->w_hand + 1) % 4; break;
    case WR_LYRICS: case WR_CHORDS: {
        score_snapshot(s);
        int n = id == WR_LYRICS ? score_lyrics(s, s->cursor, a->w_text) : score_chords(s, s->cursor, a->w_text);
        if (!a->w_text[0])
            snprintf(a->w_msg, sizeof(a->w_msg), tr("Type the words or chords in the TEXT field first"));
        else
            snprintf(a->w_msg, sizeof(a->w_msg), n ? id == WR_LYRICS ? tr("%d words under the notes") : tr("%d chords over the bars") : tr("No notes from the blue line on for the words"), n);
        break;
    }
    case WR_CROOT: a->w_chroot = (a->w_chroot + 1) % 12; break;
    case WR_CQUAL: a->w_chqual = (a->w_chqual + 1) % CH_QUALITIES; break;
    case WR_CINV: a->w_chinv = (a->w_chinv + 1) % 3; break;
    case WR_APAT: a->w_pat = (a->w_pat + 1) % PAT_COUNT; break;
    case WR_DSTYLE: a->w_drum = (a->w_drum + 1) % DR_COUNT; break;
    case WR_DFILL: {
        score_snapshot(s);
        int part = -1;
        for (int i = 0; i < SCORE_PARTS && part < 0; i++)
            if (i != s->part && SCORE_IS_DRUMS(s->prog[i]))
                part = i;
        if (part < 0) {
            part = (s->part + 2) % SCORE_PARTS;
            score_prog_set_at(s, part, 0, SCORE_DRUMS);
        }
        int n = accomp_drums(s, sel ? from : 0, sel ? to : 0, a->w_drum, part);
        if (!n) {
            score_undo(s);
            snprintf(a->w_msg, sizeof(a->w_msg), tr("No bars to play drums in: write some notes first"));
        } else {
            snprintf(a->w_msg, sizeof(a->w_msg), tr("%s drums for %d bars in part %d"), accomp_drum_names[a->w_drum], n, part + 1);
        }
        break;
    }
    case WR_ABASS: a->w_bass = (a->w_bass + 1) % BASS_COUNT; break;
    case WR_CADD: case WR_CTYPED: {
        struct chord c = { a->w_chroot, a->w_chqual, -1 };
        char word[24] = "";
        if (id == WR_CTYPED) {
            sscanf(a->w_text, "%23s", word);
            if (!accomp_parse(word, &c)) {
                snprintf(a->w_msg, sizeof(a->w_msg), word[0] ? tr("\"%s\" is not a chord name (C, Am, F#m7, Bbmaj7, Dsus4, G/B ...)") : tr("Type a chord name in the TEXT field first"), word);
                break;
            }
            a->w_chroot = c.root;                           /* (the buttons show what was written) */
            a->w_chqual = c.quality;
        }
        if (!write_chord(a, &c))
            snprintf(a->w_msg, sizeof(a->w_msg), tr("No room for the chord here"));
        break;
    }
    case WR_AFILL: {
        score_snapshot(s);
        int chords_part = s->part, bass_part = (s->part + 1) % SCORE_PARTS;
        if (a->w_bass != BASS_OFF && s->prog[bass_part] == SCORE_SAME)        /* a bass sound for the bass part when it has none */
            score_prog_set_at(s, bass_part, 0, 33);
        int n = accomp_fill(s, sel ? from : 0, sel ? to : 0, a->w_pat, a->w_bass, chords_part, bass_part);
        if (!n) {
            score_undo(s);
            snprintf(a->w_msg, sizeof(a->w_msg), tr("No chord names: type them in TEXT, press CHORDS, then this"));
        } else {
            snprintf(a->w_msg, sizeof(a->w_msg), a->w_bass != BASS_OFF ? tr("Backing of %d chords in part %d, the bass in part %d") : tr("Backing of %d chords in part %d"), n, chords_part + 1, bass_part + 1);
        }
        break;
    }
    case WR_NOTEXT:
        score_snapshot(s);
        snprintf(a->w_msg, sizeof(a->w_msg), tr("%d words and chords taken away"), score_clear_text(s, sel ? from : 0, sel ? to : 0));
        break;
    case WR_VOICE:
        {
            int was = s->voice;
            s->voice = (s->voice + 1) % 4;
            if (sel) {                                      /* the selected notes change voice */
                score_snapshot(s);
                score_set_voice(s, from, to, s->voice);
            } else if (s->voice && !(was && s->cursor == score_bar_start(s, s->cursor))) {      /* another voice is written over the first: back to the start of the bar */
                s->cursor = s->cursor > 0 ? score_bar_start(s, s->cursor - 1) : 0;
            }
        }
        break;
    case WR_PART:
        s->part = (s->part + 1) % SCORE_PARTS;
        if (sel) {                                          /* the selected notes go to the part */
            score_snapshot(s);
            score_set_part(s, from, to, s->part);
        }
        break;
    case WR_SOUNDPREV: case WR_SOUNDNEXT: {                 /* the part's sound (or that of the change the blue line is on): the keyboard's, then the 128 of General MIDI */
        int now = score_prog_at(s, s->part, s->cursor);
        int seq[2 + 128 + 2 * 128], total = 0;                   /* the keyboard's, the 128 of General MIDI, the drum kits (the program's own, then the font's), the variations */
        seq[total++] = SCORE_SAME;
        for (int q = 0; q < 128; q++)
            seq[total++] = q;
        for (int kind = 0; kind < 2; kind++) {
            list_fill(a, kind);
            for (int q = 0; q < a->w_nlist; q++)
                seq[total++] = a->w_list_prog[q];
        }
        int idx = 0;
        for (int q = 0; q < total; q++)
            idx = seq[q] == now ? q : idx;
        idx = (idx + (id == WR_SOUNDNEXT ? 1 : total - 1)) % total;
        score_snapshot(s);
        score_prog_set_at(s, s->part, sound_change_at(s) ? s->cursor : 0, seq[idx]);
        break;
    }
    case WR_SOUND:                                          /* the chooser: a group, then a sound */
        a->w_pick = 1;
        break;
    case WR_PKBACK:
        a->w_pick = a->w_pick == 2 ? 1 : 0;
        break;
    case WR_PKALL:
        a->w_pick_all = !a->w_pick_all;
        break;
    case WR_PKPREV: case WR_PKNEXT:
        writer_pick_page(id == WR_PKNEXT ? 1 : -1);
        break;
    case WR_PK0 ... WR_PK0 + 127: {
        int i = id - WR_PK0, prog = -1;
        if (a->w_pick == 1 && i < 16) {
            a->w_pick_group = i;
            a->w_pick = 2;
        } else if (a->w_pick == 1 && i == 16) {
            prog = SCORE_SAME;
        } else if (a->w_pick == 1 && i == 17) {             /* the drum kits: a list when the font has some, else the program's own */
            list_fill(a, 0);
            if (a->w_nlist > 1) {
                a->w_pick_group = 16;
                a->w_pick = 2;
            } else {
                prog = SCORE_DRUMS;
            }
        } else if (a->w_pick == 1 && i == 18) {             /* the variations of the font, when it has any */
            list_fill(a, 1);
            if (a->w_nlist > 0) {
                a->w_pick_group = 18;
                a->w_pick = 2;
            } else {
                snprintf(a->w_msg, sizeof(a->w_msg), tr("This SoundFont has no variations"));
            }
        } else if (a->w_pick == 2 && a->w_pick_group >= 16) {
            prog = i < a->w_nlist ? a->w_list_prog[i] : -1;
        } else if (a->w_pick == 2 && i < 8) {
            prog = a->w_pick_group * 8 + i;
        }
        if (prog >= 0) {
            score_snapshot(s);
            bool used[SCORE_PARTS] = { false };                 /* ALL PARTS: every part that has notes (and the chosen one) */
            used[s->part % SCORE_PARTS] = true;
            for (int q = 0; a->w_pick_all && q < s->count; q++)
                used[s->n[q].part % SCORE_PARTS] = true;
            for (int q = 0; q < SCORE_PARTS; q++)
                if (used[q])
                    score_prog_set_at(s, q, sound_change_at(s) ? s->cursor : 0, prog);
            a->w_pick = 0;
            a->w_pick_all = false;
        }
        break;
    }
    case WR_VOLM: case WR_VOLP:
        score_snapshot(s);
        s->vol[s->part] = (uint8_t)LM_CLAMP(s->vol[s->part] + (id == WR_VOLP ? 10 : -10), 0, 100);
        break;
    case WR_VOL:
        score_snapshot(s);
        s->vol[s->part] = 100;
        break;
    case WR_PANL: case WR_PANR:
        score_snapshot(s);
        s->pan[s->part] = (int8_t)LM_CLAMP(s->pan[s->part] + (id == WR_PANR ? 25 : -25), -100, 100);
        break;
    case WR_PAN:
        score_snapshot(s);
        s->pan[s->part] = 0;
        break;
    case WR_PCH:
        if (sound_change_at(s)) {
            score_snapshot(s);
            score_prog_clear_at(s, s->part, s->cursor);
        } else if (s->cursor <= 0) {
            snprintf(a->w_msg, sizeof(a->w_msg), tr("A sound change needs a place after the start: move the blue line"));
        } else {
            score_snapshot(s);
            if (!score_prog_set_at(s, s->part, s->cursor, score_prog_at(s, s->part, s->cursor)))
                snprintf(a->w_msg, sizeof(a->w_msg), tr("No room for more sound changes"));
        }
        break;
    case WR_REST: score_snapshot(s); s->cursor += write_len(a); break;
    case WR_DELETE:
        score_snapshot(s);
        if (sel) {
            score_erase(s, from, to);
            s->cursor = from;
        } else {
            score_delete_back(s);
        }
        break;
    case WR_UNDO:
        if (!score_undo(s))
            snprintf(a->w_msg, sizeof(a->w_msg), tr("Nothing to undo"));
        break;
    case WR_REDO:
        if (!score_redo(s))
            snprintf(a->w_msg, sizeof(a->w_msg), tr("Nothing to redo"));
        break;
    case WR_BEGIN: s->cursor = 0; a->w_scroll = 0; break;
    case WR_END: s->cursor = (score_end(s) + 11) / 12 * 12; break;
    case WR_BACK: s->cursor = s->cursor > write_len(a) ? s->cursor - write_len(a) : 0; break;
    case WR_ON: s->cursor += write_len(a); break;
    case WR_METER:                                          /* from the bar of the blue line on (the first bar: the whole piece, until a change) */
        score_snapshot(s);
        if (!score_set_meter_at(s, s->cursor, (score_meter_at(s, s->cursor) + 1) % SCORE_METERS))
            snprintf(a->w_msg, sizeof(a->w_msg), tr("Too many changes in the piece"));
        break;
    case WR_SLOWER: case WR_FASTER:
        score_snapshot(s);
        if (!score_set_bpm_at(s, s->cursor, score_bpm_at(s, s->cursor) + (id == WR_FASTER ? 4 : -4)))
            snprintf(a->w_msg, sizeof(a->w_msg), tr("Too many changes in the piece"));
        break;
    case WR_INSBAR:
        score_snapshot(s);
        score_insert_bar(s, s->cursor);
        break;
    case WR_DELBAR:
        score_snapshot(s);
        if (!score_delete_bar(s, s->cursor)) {
            score_undo(s);
            snprintf(a->w_msg, sizeof(a->w_msg), tr("Nothing to cut"));
        }
        break;
    case WR_REPSTART: case WR_REPEND: case WR_VOLTA1: case WR_VOLTA2:
        score_snapshot(s);
        if (!score_mark_toggle(s, s->cursor, id == WR_REPSTART ? MARK_START : id == WR_REPEND ? MARK_END : id == WR_VOLTA1 ? MARK_VOLTA1 : MARK_VOLTA2)) {
            score_undo(s);
            snprintf(a->w_msg, sizeof(a->w_msg), tr("Too many signs in the piece"));
        }
        break;
    case WR_SEGNO: case WR_CODA: case WR_TOCODA: case WR_FINE: case WR_DC: case WR_DS:
        score_snapshot(s);
        if (!score_mark_toggle(s, s->cursor, id == WR_SEGNO ? MARK_SEGNO : id == WR_CODA ? MARK_CODA : id == WR_TOCODA ? MARK_TOCODA : id == WR_FINE ? MARK_FINE : id == WR_DC ? MARK_DC : MARK_DS)) {
            score_undo(s);
            snprintf(a->w_msg, sizeof(a->w_msg), tr("Too many signs in the piece"));
        }
        break;
    case WR_RIT: case WR_ACCEL:
        score_snapshot(s);
        int bars = 2;
        int32_t at = s->cursor;
        if (sel) {                                          /* a selection: the glide takes the bars it covers */
            at = from;
            bars = score_bar_index(s, to - 1) - score_bar_index(s, from) + 1;
            bars = bars < 1 ? 1 : bars > 32 ? 32 : bars;
        }
        if (!score_ramp(s, at, bars, id == WR_RIT ? 75 : 133)) {
            score_undo(s);
            snprintf(a->w_msg, sizeof(a->w_msg), tr("Too many changes in the piece"));
        }
        break;
    case WR_CLEARBAR:
        score_snapshot(s);
        if (!score_clear_bar(s, s->cursor)) {
            score_undo(s);
            snprintf(a->w_msg, sizeof(a->w_msg), tr("No signs at this bar"));
        }
        break;
    case WR_TRDOWN: case WR_TRUP: case WR_TROCTDOWN: case WR_TROCTUP: {
        int semis = id == WR_TRUP ? 1 : id == WR_TRDOWN ? -1 : id == WR_TROCTUP ? 12 : -12;
        score_snapshot(s);
        int moved = score_move(s, 0, 0x7fffffff, semis);
        if (moved <= 0) {
            score_undo(s);
            snprintf(a->w_msg, sizeof(a->w_msg), moved < 0 ? tr("That would leave the keyboard") : tr("Nothing to move"));
        }
        break;
    }
    case WR_NEW:
        if (s->count && a->w_confirm != WR_NEW) {
            a->w_confirm = WR_NEW;
            snprintf(a->w_msg, sizeof(a->w_msg), tr("NEW again empties the staff (UNDO brings it back)"));
        } else {
            score_snapshot(s);
            score_clear(s);
            a->w_name[0] = a->w_saved[0] = 0;
            a->w_confirm = 0;
        }
        break;
    case WR_FROM: {
        const struct song *song = a->lesson.song;
        if (!song) {
            snprintf(a->w_msg, sizeof(a->w_msg), tr("Choose a song first (SONG)"));
        } else if (s->count && a->w_confirm != WR_FROM) {
            a->w_confirm = WR_FROM;
            snprintf(a->w_msg, sizeof(a->w_msg), tr("Press again to replace what is on the staff"));
        } else {
            score_snapshot(s);
            score_from_song(s, song);
            s->cursor = 0;
            a->w_confirm = 0;
            if (!a->w_name[0])
                snprintf(a->w_name, sizeof(a->w_name), "%.50s (mine)", song->title);
        }
        break;
    }
    default: break;
    }
    pthread_mutex_unlock(&a->lock);
}

/* the held note changes to `pitch`: the old one stops, the new one sounds (the lock is held) */
static void pitch_to(struct app *a, int pitch)
{
    if (a->w_ghost.note == pitch || pitch < 21 || pitch > 108)
        return;
    if (a->w_ghost.note) {
        a->down[a->w_ghost.note] &= (uint8_t)~SRC_MOUSE;
        synth_note_off(a->synth, a->w_ghost.note);
    }
    a->w_ghost.note = (uint8_t)pitch;
    a->down[pitch] |= SRC_MOUSE;
    synth_note_on(a->synth, pitch, a->score.vel);
    a->win.redraw = true;
}

/* a line of the staff, with what the key signature and the chosen sign make of it; the note is heard */
static void write_pitch(struct app *a, int natural)
{
    int alt = a->w_acc == 2 ? 0 : a->w_acc ? a->w_acc : staff_key_alt(a->score.key, staff_step(natural, NULL) % 7);
    a->w_ghost.flat = alt < 0;
    pitch_to(a, natural + alt);
}

/* the button is let go: the note is written where it is */
static void pitch_end(struct app *a)
{
    pthread_mutex_lock(&a->lock);
    if (a->w_ghost.note) {
        a->down[a->w_ghost.note] &= (uint8_t)~SRC_MOUSE;
        if (!a->down[a->w_ghost.note])
            synth_note_off(a->synth, a->w_ghost.note);
        if (a->w_drop)                                      /* let go on a part square: the note is where it was taken (or written), only its part is the square's */
            a->w_ghost = a->w_edit;
        if (!a->w_editing)
            score_snapshot(&a->score);
        int keep_part = a->score.part;
        if (!a->w_editing && a->w_drop)
            a->score.part = a->w_drop - 1;
        bool added = score_add(&a->score, a->w_ghost.tick, a->w_ghost.len, a->w_ghost.note, a->w_ghost.hand, a->w_ghost.flat);
        a->score.part = keep_part;
        if (added) {
            a->score.cursor = a->w_ghost.tick + a->w_ghost.len;
            for (int i = 0; a->w_editing && i < a->score.count; i++) {      /* what the note had: strength, signs, voice, part */
                struct score_note *n = &a->score.n[i];
                if (n->tick == a->w_ghost.tick && n->note == a->w_ghost.note && n->hand == a->w_ghost.hand) {
                    n->vel = a->w_edit.vel, n->art = a->w_edit.art, n->voice = a->w_edit.voice, n->part = (uint8_t)(a->w_drop ? a->w_drop - 1 : a->w_edit.part);
                    break;
                }
            }
            if (a->w_editing) {
                a->score.cursor = a->w_edit_cursor;
                if (!a->w_drop && a->w_ghost.tick == a->w_edit.tick && a->w_ghost.note == a->w_edit.note) {      /* a click that moved nothing: the note is selected */
                    a->w_anchor = a->w_edit.tick;
                    a->score.cursor = a->w_edit.tick + a->w_edit.len;
                }
            }
        }
        a->w_seen = a->score.cursor;
    }
    a->w_editing = false;
    a->w_drop = 0;
    a->w_pitch = false;
    pthread_mutex_unlock(&a->lock);
    a->win.redraw = true;
}

/* a press on the staff: writes a note there, or takes away the one that is (the right button only takes away) */
/* the squares at the right edge of the staff that a carried note can be let go on: the part of the note is that of the square */
static struct rect part_drop(const struct app *a, int i)
{
    return (struct rect){ a->win.bw - 40, panel_h(a) + 12 + i * 30, 32, 26 };
}

static int part_drop_at(const struct app *a, int x, int y)
{
    for (int i = 0; i < SCORE_PARTS; i++) {
        struct rect r = part_drop(a, i);
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h)
            return i + 1;
    }
    return 0;
}

/* the note whose head is at this place of the staff (an index), or -1 */
static int write_head_at(const struct app *a, double at, int note, int hand)
{
    const struct score *s = &a->score;
    for (int i = 0; i < s->count; i++)
        if (s->n[i].hand == hand && s->n[i].tick >= at - 9 && s->n[i].tick <= at + 9 &&
            staff_step(s->n[i].note, NULL) + (s->n[i].flat ? 1 : 0) == staff_step(note, NULL))
            return i;
    return -1;
}

static void write_click(struct app *a, int top, int bottom, bool remove_only)
{
    double at;
    int note, hand;
    if (!staff_write_hit(&a->win, top, bottom, a->w_scroll, (int)a->px, (int)a->py, &at, &note, &hand))
        return;
    write_stop(a);
    a->w_naming = a->w_texting = false;
    a->w_msg[0] = 0;
    pthread_mutex_lock(&a->lock);
    struct score *s = &a->score;
    a->w_anchor_keep = -1;
    {
        int32_t f, t;
        if (selection(a, &f, &t)) {
            a->w_anchor_keep = f;
            a->mv_from = f;
            a->mv_to = t;
        }
    }
    a->w_anchor = -1;
    int gone = write_head_at(a, at, note, hand);
    if (gone >= 0 && !remove_only && (a->win.mods & LM_MOD_CTRL)) {  /* Ctrl on a head: its end is pulled */
        score_snapshot(s);
        a->w_stretch = gone + 1;
    } else if (gone >= 0 && !remove_only && a->w_anchor_keep >= 0 && s->n[gone].tick >= a->mv_from && s->n[gone].tick < a->mv_to &&
               score_copy(s, a->mv_from, a->mv_to, &a->mv_clip)) {     /* a head of the selection: all of the selection is carried */
        a->w_move = true;
        a->mv_dt = 0;
        a->mv_semis = 0;
        a->mv_at0 = at;
        a->mv_note0 = note;
        a->w_anchor = a->w_anchor_keep;
        s->cursor = a->mv_to;
        a->mv_clip.span = a->mv_to - a->mv_from;
    } else if (gone >= 0 && remove_only) {                  /* the right button takes the note away */
        score_snapshot(s);
        s->cursor = s->n[gone].tick;
        score_remove(s, gone);
    } else if (gone >= 0) {                                 /* the left button takes the note up: pulled up or down it gets another pitch, let go it is put back */
        score_snapshot(s);
        a->w_edit = s->n[gone];
        a->w_edit_cursor = s->cursor;
        a->w_editing = true;
        a->mv_at0 = at;
        score_remove(s, gone);
        a->w_pitch = true;
        a->w_ghost = a->w_edit;
        a->w_ghost.note = 0;
        write_pitch(a, note);
    } else if (!remove_only) {
        int len = write_len(a), grid = write_grid(len);
        int32_t tick = (int32_t)((at < 0 ? 0 : at) + 5) / grid * grid;
        a->w_pitch = true;                                  /* it is written when the button is let go */
        a->w_ghost = (struct score_note){ tick, (int16_t)len, 0, (uint8_t)pen_hand(a, hand), 0, 0, 0, 0, (uint8_t)a->score.part };
        write_pitch(a, note);
        a->w_edit = a->w_ghost;                              /* (where it goes if it is let go on a part square) */
    }
    pthread_mutex_unlock(&a->lock);
}

/* the cursor's line to where the pointer is, on a grid of the chosen length (a quarter at most) */
static void write_drag_line(struct app *a, int top, int bottom)
{
    int len = write_len(a), grid = write_grid(len);
    if (a->px > a->win.bw - 40)                             /* at an edge the staff moves along */
        a->w_scroll += 24;
    else if (a->px < staff_write_x(&a->win, top, bottom, a->w_scroll, 0) + a->w_scroll + 24)
        a->w_scroll -= 24;
    write_bar(a, top, bottom + wlsbar_w());                 /* (keeps the scroll in its range) */
    double at = staff_write_at_line(&a->win, top, bottom, a->w_scroll, (int)a->px);
    pthread_mutex_lock(&a->lock);
    a->score.cursor = (int32_t)((at < 0 ? 0 : at) + grid / 2) / grid * grid;
    a->w_seen = a->score.cursor;                            /* (no jumping under the pointer) */
    pthread_mutex_unlock(&a->lock);
    a->win.redraw = true;
}

/* the button is let go over carried notes: they are put down where they are */
static void move_end(struct app *a)
{
    pthread_mutex_lock(&a->lock);
    struct score *s = &a->score;
    bool fits = true;
    if (a->w_drop) {                                        /* let go on a part square: the notes stay where they were and go to that part */
        a->mv_dt = 0;
        a->mv_semis = 0;
        for (int i = 0; i < a->mv_clip.count; i++)
            a->mv_clip.n[i].part = (uint8_t)(a->w_drop - 1);
    }
    for (int i = 0; i < a->mv_clip.count; i++) {
        int note = a->mv_clip.n[i].note + a->mv_semis;
        fits = fits && note >= 21 && note <= 108;
    }
    if (!fits) {
        snprintf(a->w_msg, sizeof(a->w_msg), tr("That would leave the keyboard"));
    } else if (a->mv_dt || a->mv_semis || a->w_drop) {
        score_snapshot(s);
        score_erase(s, a->mv_from, a->mv_to);
        for (int i = 0; i < a->mv_clip.count; i++)
            a->mv_clip.n[i].note = (uint8_t)(a->mv_clip.n[i].note + a->mv_semis);
        score_paste(s, a->mv_from + a->mv_dt, &a->mv_clip);
        a->w_anchor = a->mv_from + a->mv_dt;
        s->cursor = a->mv_to + a->mv_dt;
        a->w_seen = -1;
        snprintf(a->w_msg, sizeof(a->w_msg), tr("Moved %d notes (UNDO puts them back)"), a->mv_clip.count);
    }
    free(a->mv_clip.n);
    a->mv_clip = (struct score_clip){ 0 };
    a->w_move = false;
    a->w_drop = 0;
    pthread_mutex_unlock(&a->lock);
    a->win.redraw = true;
}

/* true: the event was the writer's (its card or the staff) */
static bool head_here(struct app *a, int top, int bottom)
{
    double at;
    int note, hand;
    return staff_write_hit(&a->win, top, bottom, a->w_scroll, (int)a->px, (int)a->py, &at, &note, &hand) && write_head_at(a, at, note, hand) >= 0;
}

static bool write_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    writer_rect(a, &c);
    int top = panel_h(a), bottom = key_rect(a, NOTE_LO).y;
    bool over = wlcard_over(&a->win, &c, (int)a->px, (int)a->py);
    bool staff = !over && a->py >= top && a->py < bottom;
    if (op == LM_WL_POINTER_EVT_MOTION) {
        if (a->w_stretch) {                                 /* the end of a note follows the pointer, a step at a time */
            double at;
            int note, hand;
            int i = a->w_stretch - 1;
            if (i < a->score.count && staff_write_hit(&a->win, top, bottom - wlsbar_w(), a->w_scroll, (int)a->px, (int)a->py, &at, &note, &hand)) {
                int grid = a->score.n[i].art & SCORE_TRIPLET ? 8 : 12, len = (int)((at - a->score.n[i].tick) / grid + 0.5) * grid;
                pthread_mutex_lock(&a->lock);
                a->score.n[i].len = (int16_t)(len < grid ? grid : len > 30000 ? 30000 : len);
                pthread_mutex_unlock(&a->lock);
            }
            a->win.redraw = true;
            return true;
        }
        if (a->w_size) {
            int vis = a->w_size_vis + ((int)a->py - a->w_size_y) / writer_row_pitch();
            vis = vis < 3 ? 3 : vis > WRITER_ROWS ? WRITER_ROWS : vis;
            if (vis != a->w_vis) {
                a->w_vis = vis;
                a->win.redraw = true;
            }
            return true;
        }
        if (a->w_move || a->w_pitch) {
            int drop = part_drop_at(a, (int)a->px, (int)a->py);
            if (drop != a->w_drop) {
                a->w_drop = drop;
                a->win.redraw = true;
            }
            if (drop)
                return true;                                /* (over a part square the note stays as it was) */
        }
        if (a->w_move) {                                    /* the carried notes: a step of a sixteenth in time, a line or space up or down */
            double at;
            int note, hand;
            if (staff_write_hit(&a->win, top, bottom - wlsbar_w(), a->w_scroll, (int)a->px, (int)a->py, &at, &note, &hand)) {
                int32_t dt = (int32_t)((at - a->mv_at0) / 12 + (at >= a->mv_at0 ? 0.5 : -0.5)) * 12;
                a->mv_dt = a->mv_from + dt < 0 ? -a->mv_from : dt;
                a->mv_semis = note - a->mv_note0;
                snprintf(a->w_msg, sizeof(a->w_msg), tr("Carrying %d notes: %+d ticks, %+d semitones"), a->mv_clip.count, (int)a->mv_dt, a->mv_semis);
            }
            a->win.redraw = true;
            return true;
        }
        if (a->w_rgrab) {                                   /* the card's scroll bar is held */
            struct wlsbar bar = writer_bar(&c);
            int top = wlsbar_drag(&bar, a->py, a->w_rgrab - 1);
            if (a->w_pick)
                writer_pick_scroll(top);                    /* (the sound chooser has the bar now) */
            else
                a->w_rows = top;
            a->win.redraw = true;
            return true;
        }
        if (a->w_pitch) {                                   /* up and down: other notes, each one heard */
            double at;
            int note, hand;
            if (staff_write_hit(&a->win, top, bottom - wlsbar_w(), a->w_scroll, (int)a->px, (int)a->py, &at, &note, &hand)) {
                pthread_mutex_lock(&a->lock);
                if (!a->w_editing)
                    a->w_ghost.hand = (uint8_t)pen_hand(a, hand);
                else {
                    a->w_ghost.hand = (uint8_t)hand;        /* pulled over to the other staff: the other hand;
                                                           a note taken up also goes along in time, a sixteenth at a time */
                    int32_t dt = (int32_t)((at - a->mv_at0) / 12 + (at >= a->mv_at0 ? 0.5 : -0.5)) * 12;
                    a->w_ghost.tick = a->w_edit.tick + dt < 0 ? 0 : a->w_edit.tick + dt;
                }
                write_pitch(a, note);
                pthread_mutex_unlock(&a->lock);
            }
            a->win.redraw = true;
            return true;
        }
        if (a->w_line || a->w_selecting) {
            write_drag_line(a, top, bottom - wlsbar_w());
            return true;
        }
        if (a->w_grab >= 0) {
            struct wlsbar bar = write_bar(a, top, bottom);
            a->w_scroll = wlsbar_h_drag(&bar, a->px, a->w_grab);
            a->win.redraw = true;
            return true;
        }
        int hover = over ? writer_at(&c, (int)a->px, (int)a->py) : WR_NONE, th = over ? WR_NONE : trans_at(a, a->px, a->py);
        if (hover != a->w_hover || th != a->t_hover) {
            pthread_mutex_lock(&a->lock);                   /* the sound chooser: a sound under the pointer is heard */
            if (a->w_pk_note) {
                synth_note_off(a->synth, a->w_pk_note);
                a->w_pk_note = 0;
            }
            int pk = hover - WR_PK0;
            if (a->w_pick == 2 && a->w_pick_group == 16 && pk >= 0 && pk < a->w_nlist) {        /* a kit: a snare */
                drum_hit(a, 38, 90, a->w_list_prog[pk]);
                a->w_pk_note = 38;
            } else if (a->w_pick == 2 && a->w_pick_group == 18 && pk >= 0 && pk < a->w_nlist) {
                synth_note_on_program(a->synth, 60, 80, a->w_list_prog[pk]);
                a->w_pk_note = 60;
            } else if (a->w_pick == 2 && a->w_pick_group < 16 && pk >= 0 && pk < 8 && a->font && sf2_preset_name(a->font, a->w_pick_group * 8 + pk)) {
                synth_note_on_program(a->synth, 60, 80, a->w_pick_group * 8 + pk);
                a->w_pk_note = 60;
            }
            pthread_mutex_unlock(&a->lock);
            a->w_hover = hover, a->t_hover = th;
            a->w_hover_ms = lm_mono_ms(), a->win.redraw = true;
        }
        if (wlcard_drag_motion(&a->win, &c, a->px, a->py)) {
            a->w_moved = true;
            return true;
        }
        return over;
    }
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (staff && args[2].f != 0 && (a->win.mods & LM_MOD_CTRL)) {      /* Ctrl + wheel: zoom */
            write_tool(a, args[2].f > 0 ? WR_ZOOMOUT : WR_ZOOMIN);
        } else if (staff && args[2].f != 0) {
            a->w_scroll += args[2].f > 0 ? 80 : -80;
            a->win.redraw = true;
        } else if (over && args[2].f != 0) {                /* the card's rows */
            if (a->w_pick)
                writer_pick_scroll(writer_pick_top() + (args[2].f > 0 ? 1 : -1));
            else
                a->w_rows += args[2].f > 0 ? 1 : -1;
            a->win.redraw = true;
        }
        return staff || over;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON)
        return false;
    if (args[3].u != 1) {
        bool held = a->w_pitch;
        if (a->w_pitch)
            pitch_end(a);
        if (a->w_move)
            move_end(a);
        if (a->w_size) {
            a->w_size = false;
            conf_save(a);
            held = true;
        }
        held = held || a->w_line || a->w_selecting || a->w_grab >= 0 || a->w_stretch || a->w_rgrab;
        a->w_rgrab = 0;
        a->w_grab = -1;
        a->w_stretch = 0;
        a->w_line = a->w_selecting = false;
        wlcard_drag_release(&a->win);
        return over || staff || held;
    }
    if (over) {
        if (args[2].u != 0x110)
            return true;
        struct wlsbar bar = writer_bar(&c);
        int top = a->w_pick ? writer_pick_top() : a->w_rows, grab = 0, hit = wlsbar_on(&bar) ? wlsbar_press(&bar, a->px, a->py, &top, &grab) : 0;
        if (hit) {
            if (a->w_pick)
                writer_pick_scroll(top);
            else
                a->w_rows = top;
            a->w_rgrab = hit == 1 ? grab + 1 : 0;
            a->win.redraw = true;
            return true;
        }
        if (writer_grip_at(&c, (int)a->px, (int)a->py)) {          /* the lower edge: taller or shorter, a row at a time */
            a->w_size = true;
            a->w_size_y = (int)a->py;
            a->w_size_vis = a->w_vis ? a->w_vis : WRITER_SHOWN;
            return true;
        }
        int id = writer_at(&c, (int)a->px, (int)a->py);
        if (id != WR_NONE)
            write_tool(a, id);
        else
            wlcard_drag_press(&a->win, &c, a->px, a->py);
        return true;
    }
    int tid = trans_at(a, a->px, a->py);
    if (tid != WR_NONE && args[2].u == 0x110) {            /* the transport under the display */
        write_tool(a, tid);
        return true;
    }
    if (!staff)
        return false;                                       /* the panel and the keys stay in use */
    a->win.redraw = true;
    struct wlsbar bar = write_bar(a, top, bottom);
    if (args[2].u == 0x110 && wlsbar_h_has(&bar, a->px, a->py)) {
        int t = a->w_scroll, grab = 0, hit = wlsbar_h_press(&bar, a->px, a->py, &t, &grab);
        a->w_grab = hit == 1 ? grab : -1;
        a->w_scroll = t;
    } else if (args[2].u == 0x110 && (a->win.mods & LM_MOD_SHIFT)) {
        write_stop(a);                                              /* a selection begins here */
        a->w_naming = a->w_texting = false;
        write_drag_line(a, top, bottom - wlsbar_w());
        a->w_anchor = a->score.cursor;
        a->w_selecting = true;
    } else if (args[2].u == 0x110 && ((a->py < top + (bottom - top) / 9 && !head_here(a, top, bottom - wlsbar_w())) ||      /* the strip above the staff (unless a note is there), or the line itself */
               abs((int)a->px - staff_write_line(&a->win, top, bottom - wlsbar_w(), a->w_scroll, a->score.cursor)) <= 8)) {
        write_stop(a);
        a->w_anchor = -1;
        a->w_line = true;
        a->w_naming = a->w_texting = false;
        write_drag_line(a, top, bottom - wlsbar_w());
    } else if (args[2].u == 0x110 || args[2].u == 0x111) {
        write_click(a, top, bottom - wlsbar_w(), args[2].u == 0x111);
    }
    return true;
}

/* true: the key was the writer's */
static bool write_keyboard(struct app *a, uint32_t code, bool down)
{
    if (a->w_texting) {
        if (down && (code == 1 || code == 28))
            a->w_texting = false;
        else if (down)
            wltext_edit(NULL, a->w_text, sizeof(a->w_text), lm_keymap_keysym(code, a->win.mods), a->win.mods);
        a->win.redraw = true;
        return down;
    }
    if (a->w_naming) {
        if (down && (code == 1 || code == 28))
            a->w_naming = a->w_texting = false;
        else if (down)
            wltext_edit(NULL, a->w_name, sizeof(a->w_name), lm_keymap_keysym(code, a->win.mods), a->win.mods);
        a->win.redraw = true;
        return down;                                        /* a key let go still lets its note go */
    }
    if ((code == 105 || code == 106) && (a->win.mods & LM_MOD_SHIFT)) {       /* Shift + arrows select */
        if (down) {
            pthread_mutex_lock(&a->lock);
            int len = write_len(a);
            if (a->w_anchor < 0)
                a->w_anchor = a->score.cursor;
            a->score.cursor = code == 106 ? a->score.cursor + len : a->score.cursor > len ? a->score.cursor - len : 0;
            pthread_mutex_unlock(&a->lock);
            a->win.redraw = true;
        }
        return true;
    }
    if (code == 1 && a->w_pick) {                           /* Esc: the sound chooser goes back */
        if (down) {
            a->w_pick = a->w_pick == 2 ? 1 : 0;
            a->win.redraw = true;
        }
        return true;
    }
    if (code == 1 && a->w_anchor >= 0) {                    /* Esc: first the selection goes */
        if (down)
            a->w_anchor = -1, a->win.redraw = true;
        return down;
    }
    if (a->win.mods & LM_MOD_CTRL) {
        int id = code == 46 ? WR_COPY : code == 45 ? WR_CUT : code == 47 ? WR_PASTE : code == 30 ? WR_ALL : WR_NONE;
        if (id != WR_NONE) {
            if (down)
                write_tool(a, id);
            return true;
        }
    }
    if (code == 103 || code == 108) {                       /* Up / Down: a semitone, with Ctrl an octave */
        if (down)
            write_tool(a, code == 103 ? ((a->win.mods & LM_MOD_CTRL) ? WR_OCTUP : WR_UP) : ((a->win.mods & LM_MOD_CTRL) ? WR_OCTDOWN : WR_DOWN));
        return true;
    }
    int id = code == 105 ? WR_BACK : code == 106 ? WR_ON : code == 102 ? WR_BEGIN : code == 107 ? WR_END : code == 14 || code == 111 ? WR_DELETE : code == 28 ? (a->w_playing ? WR_STOP : WR_HERE) :
             code == 1 ? WR_CLOSE : (a->win.mods & LM_MOD_CTRL) && code == 44 ? (a->win.mods & LM_MOD_SHIFT ? WR_REDO : WR_UNDO) : (a->win.mods & LM_MOD_CTRL) && code == 21 ? WR_REDO : (a->win.mods & LM_MOD_CTRL) && code == 31 ? WR_SAVE : WR_NONE;
    if (id == WR_NONE)
        return false;
    if (down)
        write_tool(a, id);
    return true;
}

/* ---- the Words card: the words of the song, the sung ones lit ---- */

#define WORDS_W 900
#define WORDS_H 400

static void words_rect(struct app *a, struct wlcard *c)
{
    c->w = WORDS_W > a->win.bw - 16 ? a->win.bw - 16 : WORDS_W;
    c->h = WORDS_H > a->win.bh - 16 ? a->win.bh - 16 : WORDS_H;
    if (a->words_place) {                           /* at first at the top, over the falling notes, not the keys (set while painting) */
        a->words_place = false;
        a->win.card_dx = 0;
        a->win.card_dy = -(a->win.bh - c->h) / 2 + panel_h(a) + 8;
    }
    wlcard_center(&a->win, c);
}

/* the lyrics of a song: their places in song->texts */
static int words_collect(const struct song *s, int *idx, int max)
{
    int n = 0;
    for (int i = 0; s && i < s->ntexts && n < max; i++)
        if (s->texts[i].kind == SCORE_LYRIC)
            idx[n++] = i;
    return n;
}

/* where lines start (the index into idx): at a mark of the file, after a long pause, or when the line would not fit */
static int words_lines(const struct song *s, const int *idx, int n, int maxw, int *start, int max)
{
    int lines = 0, space = lm_font_text_width(" ");
    int32_t prev = 0;
    double acc = 0;
    for (int k = 0; k < n && lines < max; k++) {
        const struct song_text *t = &s->texts[idx[k]];
        int w = lm_font_text_width(t->s);
        if (k == 0 || (t->flags & SONG_TEXT_BREAK) || t->ms - prev > 2500 || acc + w > maxw) {
            start[lines++] = k;
            acc = 0;
        }
        acc += w + (t->flags & SONG_TEXT_JOIN ? 0 : space);
        prev = t->ms;
    }
    return lines;
}

/* one line of words, in the middle of the card; the sung ones (up to `cur`) are lit */
static void words_draw_line(struct app *a, const struct wlcard *c, int y, const struct song *s, const int *idx, int k0, int k1, int cur, double scale, bool fit,
                            uint32_t ink, uint32_t lit)
{
    int space = lm_font_text_width(" "), total = 0;
    for (int k = k0; k < k1; k++)
        total += lm_font_text_width(s->texts[idx[k]].s) + (s->texts[idx[k]].flags & SONG_TEXT_JOIN ? 0 : space);
    if (fit && total * scale > c->w - 50)
        scale = (c->w - 50.0) / total;
    int x = c->x + (c->w - (int)(total * scale)) / 2;
    for (int k = k0; k < k1; k++) {
        const struct song_text *t = &s->texts[idx[k]];
        wlwin_text_sized(&a->win, x, y, t->s, scale, false, k <= cur ? lit : ink, c->w);
        x += (int)((lm_font_text_width(t->s) + (t->flags & SONG_TEXT_JOIN ? 0 : space)) * scale);
    }
}

static void paint_words(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    words_rect(a, &c);
    w->card_float = true;
    wlcard_frame_at(w, &c, c.x, c.y, c.w, c.h, tr("Words"), lm_theme.accent, lm_theme.card, lm_theme.text_bright, false);
    w->card_float = false;
    pthread_mutex_lock(&a->lock);
    const struct song *s = a->lesson.song;
    double pos = a->lesson.pos;
    pthread_mutex_unlock(&a->lock);
    int idx[SONG_MAX_TEXTS], start[SONG_MAX_TEXTS], n = s ? words_collect(s, idx, SONG_MAX_TEXTS) : 0;
    if (!n) {
        const char *msg = s ? tr("This song has no words") : tr("Choose a song: its words show here as it plays");
        wlwin_text_sized(w, c.x + (c.w - (int)(lm_font_text_width(msg) * 1.5)) / 2, c.y + c.h / 2 - 12, msg, 1.5, false, lm_theme.text_dim, c.w);
    } else {
        int lines = words_lines(s, idx, n, (int)((c.w - 60) / 1.5), start, SONG_MAX_TEXTS), cur = -1;
        for (int k = 0; k < n; k++)
            if (s->texts[idx[k]].ms <= pos + 60)
                cur = k;
        int line = 0;
        for (int l = 0; l < lines; l++)
            if (start[l] <= (cur < 0 ? 0 : cur))
                line = l;
        static const int rows[4][3] = { { -1, 50, 150 }, { 0, 100, 300 }, { 1, 200, 150 }, { 2, 250, 150 } };      /* line offset, y, size percent */
        for (int r = 0; r < 4; r++) {
            int l = line + rows[r][0];
            if (l < 0 || l >= lines)
                continue;
            int k1 = l + 1 < lines ? start[l + 1] : n;
            words_draw_line(a, &c, c.y + rows[r][1], s, idx, start[l], k1, rows[r][0] == 0 ? cur : rows[r][0] < 0 ? n : -1, rows[r][2] / 100.0, rows[r][0] == 0,
                            rows[r][0] == 0 ? lm_theme.text_bright : lm_theme.text_dim, lm_theme.accent);
        }
    }
    wlwin_round_fill(w, c.x + c.w - 104, c.y + c.h - 34, 88, 22, 6, lm_theme.field);
    wlwin_text(w, c.x + c.w - 104 + (88 - lm_font_text_width(tr("Close"))) / 2, c.y + c.h - 34 + (22 - LM_FONT_H) / 2, tr("Close"), 1, lm_theme.text_soft, 88);
}

static bool words_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    words_rect(a, &c);
    bool over = wlcard_over(&a->win, &c, (int)a->px, (int)a->py);
    if (op == LM_WL_POINTER_EVT_MOTION)
        return wlcard_drag_motion(&a->win, &c, a->px, a->py) || over;
    if (op == LM_WL_POINTER_EVT_AXIS)
        return over;
    if (op != LM_WL_POINTER_EVT_BUTTON)
        return false;
    if (args[3].u != 1) {
        wlcard_drag_release(&a->win);
        return over;
    }
    if (!over)
        return false;
    if (args[2].u == 0x110) {
        if (a->px >= c.x + c.w - 104 && a->px < c.x + c.w - 16 && a->py >= c.y + c.h - 34 && a->py < c.y + c.h - 12) {
            a->words = false;
            a->win.redraw = true;
        } else {
            wlcard_drag_press(&a->win, &c, a->px, a->py);
        }
    }
    return true;
}

static void command(struct app *a, int b)
{
    a->note_msg[0] = 0;
    a->win.redraw = true;
    if (b >= B_ROW && b < B_COUNT) {
        int k = b - B_ROW, id[MAXV];
        a->tempo_focus = false;
        if (a->view == VIEW_SONGS) {
            k = song_at(a, k);
            if (k < 0)
                return;
            if (k < songs_listed(a) - 2)
                load_listed(a, k);
            else if (k == songs_listed(a) - 2)
                card_open(a);
            else
                use_song(a, NULL, -1);
            if (k >= songs_listed(a) - 2)           /* the list stays open after a song is chosen; "Open a MIDI file" and "No song" go back to the sounds */
                a->view = VIEW_VOICES;
        } else {
            int vn = cat_voices(a, a->cat, id), vi = voice_at(a, k, id, vn);
            if (vi >= 0 && a->acc_pick) {                        /* the list chooses the sound of the chords or of the bass */
                if (id[vi] < 0 || (id[vi] >= 128 && id[vi] < 256) || !a->font)
                    snprintf(a->note_msg, sizeof(a->note_msg), "%s", a->font ? tr("Chords and bass play the SoundFont's sounds, not drum kits") : tr("Chords and bass need a SoundFont"));
                else {
                    pthread_mutex_lock(&a->lock);
                    *(a->acc_pick == 1 ? &a->acc_cprog : &a->acc_bprog) = id[vi];
                    a->acc_dirty = true;
                    pthread_mutex_unlock(&a->lock);
                    a->acc_pick = 0;
                    conf_save(a);
                }
            } else if (vi >= 0) {
                select_voice(a, id[vi]);
                if (id[vi] == VOICE_LAB)
                    lab_open(a);
            }
        }
        return;
    }
    if ((b >= B_CAT && b < B_ROW) || b == B_VAR) {   /* a group: its voice of last time, and pressed again the next one */
        int c = b == B_VAR ? CAT_VAR : b - B_CAT, id[MAXV], n = cat_voices(a, c, id), at = -1;
        a->view = VIEW_VOICES;
        a->tempo_focus = false;
        a->cat = c;
        a->v_top = 0;
        if (a->acc_pick)                            /* choosing for the backing: only the list changes */
            return;
        for (int i = 0; i < n; i++)
            if (id[i] == cur_voice(a))
                at = i;
        if (!n)
            return;
        int pick = at >= 0 ? id[(at + 1) % n] : id[0];
        for (int i = 0; i < n && at < 0; i++)
            if (id[i] == a->last[c])
                pick = id[i];
        select_voice(a, pick);
        return;
    }
    if (b == B_HELP) {
        help_open(a);
        return;
    }
    if (b == B_WORDS) {
        if (a->words) {
            a->words = false;
        } else {
            if (a->writing)
                write_close(a);
            a->lab = false;
            a->words = a->words_place = true;
        }
        return;
    }
    if (b == B_WRITE) {
        if (a->writing)
            write_close(a);
        else
            write_open(a);
        return;
    }
    if (b == B_LAB) {
        if (a->writing)
            write_close(a);
        if (a->lab) {
            a->lab = false;
        } else {
            if (a->inst != SYNTH_LAB)
                select_voice(a, VOICE_LAB);
            lab_open(a);
        }
        return;
    }
    if (b == B_STAFF) {
        a->staff = !a->staff;
        conf_save(a);
        return;
    }
    if (b == B_PREV || b == B_NEXT) {
        step(a, b == B_NEXT ? 1 : -1);
        return;
    }
    if (b == B_SONG) {
        a->view = a->view == VIEW_SONGS && !a->tempo_focus ? VIEW_VOICES : VIEW_SONGS;
        a->tempo_focus = false;
        if (a->view == VIEW_SONGS) {
            scan_songs(a);
            song_shown(a);
        }
        return;
    }
    if (b == B_TEMPO) {
        a->tempo_focus = !a->tempo_focus;
        return;
    }
    pthread_mutex_lock(&a->lock);
    struct lesson *l = &a->lesson;
    switch (b) {
    case B_CLICK:
        a->click_on = !a->click_on;
        a->free_ms = 60000.0 / a->bpm;                  /* the first one at once */
        a->free_beat = 0;
        lesson_metronome(l, a->click_on ? click : NULL);
        break;
    case B_LISTEN: case B_WAIT: case B_PLAY: l->mode = b - B_LISTEN; lesson_restart(l); release_source(a, SRC_SONG); break;
    case B_START: lesson_toggle(l); break;
    case B_BAND: a->band = !a->band; release_source(a, SRC_SONG); break;
    case B_ACC:
        a->acc_on = !a->acc_on;
        if (!a->acc_on)
            acc_stop(a);
        else
            acc_update(a);
        break;
    case B_ACV: case B_ABV:
        a->acc_pick = a->acc_pick == b - B_ACV + 1 ? 0 : b - B_ACV + 1;
        a->view = VIEW_VOICES;
        break;
    case B_STYLE:
        a->acc_style = (a->acc_style + 1) % ST_COUNT;
        a->acc_dirty = true;
        break;
    case B_RESTART: lesson_restart(l); break;
    case B_HANDS: l->hands = (l->hands + 1) % 3; lesson_restart(l); break;
    case B_LOOP: lesson_loop(l); break;
    case B_REVERB: a->reverb = !a->reverb; synth_reverb(a->synth, a->reverb); break;
    case B_DOWN: case B_UP: a->base = LM_CLAMP(a->base + (b == B_UP ? 12 : -12), BASE_MIN, BASE_MAX); break;
    default: break;
    }
    pthread_mutex_unlock(&a->lock);
    conf_save(a);
}

/* the pointer holds `note` (-1 none); how low on the key it was struck is how hard */
static void mouse_to(struct app *a, int note)
{
    if (note == a->mouse_note)
        return;
    pthread_mutex_lock(&a->lock);
    release(a, a->mouse_note, SRC_MOUSE);
    a->mouse_note = note;
    if (note >= 0) {
        struct rect r = key_rect(a, note);
        press(a, note, 45 + (int)(75 * (a->py - r.y) / (r.h > 0 ? r.h : 1)), SRC_MOUSE);
    }
    pthread_mutex_unlock(&a->lock);
    a->win.redraw = true;
}

static void pointer_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    a->inside_win = op != LM_WL_POINTER_EVT_LEAVE;
    if (op == LM_WL_POINTER_EVT_ENTER || op == LM_WL_POINTER_EVT_MOTION) {
        int i = op == LM_WL_POINTER_EVT_ENTER ? 2 : 1;
        a->px = lm_fixed_to_double(args[i].f);
        a->py = lm_fixed_to_double(args[i + 1].f);
        if (a->edge_down) {
            a->want_h = LM_CLAMP((int)a->py + a->edge_dy, BAR_MIN, panel_max(a));
            w->redraw = true;
            return;
        }
        if (a->drag >= 0) {
            w->redraw = true;
            return;
        }
        if (a->seek_grab >= 0) {
            struct wlsbar bar = seek_bar(a);
            pthread_mutex_lock(&a->lock);
            lesson_seek(&a->lesson, wlsbar_h_drag(&bar, a->px, a->seek_grab));
            pthread_mutex_unlock(&a->lock);
            w->redraw = true;
            return;
        }
        if (a->song_grab >= 0) {
            struct wlsbar bar = song_bar(a);
            song_scroll(a, wlsbar_drag(&bar, a->py, a->song_grab));
            return;
        }
        if (a->knob_down) {                         /* up is louder */
            set_volume(a, a->knob_from + (int)((a->knob_y - a->py) * 0.8));
            return;
        }
        if (a->mouse_down) {
            mouse_to(a, key_at(a, a->px, a->py));       /* a glissando */
            return;
        }
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 0x110 && !args[3].u && a->mouse_down && (a->writing || a->lab || a->helping || a->words)) {
        a->mouse_down = false;                      /* a press that opened a card: its release lands on the card, and must still end the press */
        mouse_to(a, -1);
    }
    if (a->helping) {
        help_pointer(a, op, args);
        return;
    }
    if (a->card) {
        card_pointer(a, op, args);
        return;
    }
    if (a->lab && op != LM_WL_POINTER_EVT_LEAVE && lab_pointer(a, op, args))
        return;
    if (a->writing && op != LM_WL_POINTER_EVT_LEAVE && write_pointer(a, op, args))
        return;
    if (a->words && op != LM_WL_POINTER_EVT_LEAVE && words_pointer(a, op, args))
        return;
    if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 0x110 && !args[3].u && a->seek_grab >= 0) {
        a->seek_grab = -1;
        w->redraw = true;
        return;
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 0x110 && args[3].u && !a->writing && a->lesson.song) {
        struct wlsbar bar = seek_bar(a);
        if (wlsbar_on(&bar) && wlsbar_h_has(&bar, a->px, a->py)) {
            int top = bar.top, grab = 0, hit = wlsbar_h_press(&bar, a->px, a->py, &top, &grab);
            if (hit) {
                a->seek_grab = hit == 1 ? grab : -1;
                pthread_mutex_lock(&a->lock);
                lesson_seek(&a->lesson, top);
                pthread_mutex_unlock(&a->lock);
                w->redraw = true;
                return;
            }
        }
    }
    int hover = -1;
    for (int i = 0; i < B_ALL && op != LM_WL_POINTER_EVT_LEAVE; i++)
        if (inside(button_rect(a, i), a->px, a->py))
            hover = i;
    if (hover != a->hover) {
        a->hover = hover;
        w->redraw = true;
    }
    {
        int th = op == LM_WL_POINTER_EVT_LEAVE ? WR_NONE : trans_at(a, a->px, a->py);
        if (th != a->t_hover) {
            a->t_hover = th;
            a->w_hover_ms = lm_mono_ms();
            w->redraw = true;
        }
    }
    if (list_has_bar(a)) {
        struct wlsbar bar = song_bar(a);
        if (op == LM_WL_POINTER_EVT_AXIS && args[1].u == 0 && args[2].f != 0 && inside(lcd_rect(a), a->px, a->py)) {
            song_scroll(a, (a->view == VIEW_SONGS ? a->song_top : a->v_top) + (args[2].f > 0 ? 1 : -1));
            return;
        }
        if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 0x110 && args[3].u && wlsbar_has(&bar, a->px, a->py)) {
            int top = a->view == VIEW_SONGS ? a->song_top : a->v_top, grab = 0, hit = wlsbar_press(&bar, a->px, a->py, &top, &grab);
            a->song_grab = hit == 1 ? grab : -1;
            song_scroll(a, top);
            return;
        }
    }
    if (op == LM_WL_POINTER_EVT_AXIS && args[1].u == 0 && args[2].f != 0 && hover == B_KNOB) {
        set_volume(a, a->volume + (args[2].f > 0 ? -5 : 5));
        conf_save(a);
        return;
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 0x111 && args[3].u && a->py < panel_h(a) && hover < 0) {    /* right button: as at first */
        memset(a->place, 0, sizeof(a->place));
        a->want_h = 0;
        conf_save(a);
        w->redraw = true;
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON || args[2].u != 0x110)       /* the left button */
        return;
    if (args[3].u && inside(help_pill(a), a->px, a->py)) {
        help_open(a);
        return;
    }
    a->mouse_down = args[3].u != 0;
    if (!a->mouse_down) {
        if (a->edge_down) {
            a->edge_down = false;
            conf_save(a);
            w->redraw = true;
        }
        if (a->drag >= 0) {
            struct place np[G_COUNT];
            struct rect r = group_rect(a, a->drag);
            int x = (int)a->px - a->drag_dx, y = (int)a->py - a->drag_dy;
            if ((x != r.x || y != r.y) && drop(a, a->drag, x, y, np)) {
                memcpy(a->place, np, sizeof(a->place));
                conf_save(a);
            }
            a->drag = -1;
            w->redraw = true;
        }
        if (a->knob_down)
            conf_save(a);
        a->knob_down = false;
        a->song_grab = -1;
        mouse_to(a, -1);
    } else if (hover == B_KNOB) {
        a->knob_down = true;
        a->knob_y = a->py;
        a->knob_from = a->volume;
    } else if (hover < 0 && a->py >= panel_h(a) - 6 && a->py < panel_h(a) + 4) {      /* the lower edge: pull it */
        a->edge_down = true;
        a->edge_dy = panel_h(a) - (int)a->py;
        w->redraw = true;
    } else if (hover < 0 && a->py < panel_h(a) && group_at(a, a->px, a->py) >= 0) {       /* a frame, beside its buttons: carry it */
        a->drag = group_at(a, a->px, a->py);
        struct rect r = group_rect(a, a->drag);
        a->drag_dx = (int)a->px - r.x;
        a->drag_dy = (int)a->py - r.y;
        w->redraw = true;
    } else if (trans_at(a, a->px, a->py) != WR_NONE) {          /* the transport under the display, with no writer: the song */
        int id = trans_at(a, a->px, a->py);
        command(a, id == WR_BEGIN ? B_RESTART : id == WR_PLAY ? B_START : B_WRITE);
    } else if (hover >= 0)
        command(a, hover);
    else
        mouse_to(a, key_at(a, a->px, a->py));
}

static void keys_up(struct app *a)
{
    pthread_mutex_lock(&a->lock);
    release_source(a, SRC_KEYS);
    a->space = false;
    pedals(a);
    pthread_mutex_unlock(&a->lock);
    for (int k = 0; k < N_KEYS; k++)
        a->key_note[k] = -1;
    a->win.redraw = true;
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op == LM_WL_KEYBOARD_EVT_LEAVE) {           /* the releases would never come */
        keys_up(a);
        return;
    }
    if (op != LM_WL_KEYBOARD_EVT_KEY)
        return;
    uint32_t code = args[2].u;
    bool down = args[3].u != 0;
    if (a->helping) {                               /* the help takes the keyboard */
        if (down && (w->mods & LM_MOD_CTRL) && code == 16)
            w->running = false;
        else if (down)
            help_key(a, code);
        return;
    }
    if (down && code == 59) {                       /* F1 */
        help_open(a);
        return;
    }
    if (w->mods & LM_MOD_CTRL) {
        if (down && code == 16)                     /* Ctrl+Q */
            w->running = false;
        if (a->writing && !a->card && write_keyboard(a, code, down))
            return;
        if (down)
            return;
    }
    if (a->card && down) {
        uint32_t ks = lm_keymap_keysym(code, w->mods);
        card_key(a, ks);
        return;
    }
    if (a->writing && write_keyboard(a, code, down))
        return;
    if (a->words && down && code == 1) {            /* Esc */
        a->words = false;
        w->redraw = true;
        return;
    }
    if (a->lab && down && code == 1) {              /* Esc */
        a->lab = false;
        w->redraw = true;
        return;
    }
    for (int k = 0; k < N_KEYS; k++)
        if (g_keys[k].code == code) {
            pthread_mutex_lock(&a->lock);
            if (down) {
                a->key_note[k] = a->base + g_keys[k].semi;
                press(a, a->key_note[k], VELOCITY_KEYS, SRC_KEYS);
            } else {
                release(a, a->key_note[k], SRC_KEYS);
                a->key_note[k] = -1;
            }
            pthread_mutex_unlock(&a->lock);
            w->redraw = true;
            return;
        }
    if (code == 57) {                               /* Space */
        pthread_mutex_lock(&a->lock);
        a->space = down;
        pedals(a);
        pthread_mutex_unlock(&a->lock);
        w->redraw = true;
        return;
    }
    if (!down)
        return;
    if (code == 15) {                               /* Tab */
        command(a, B_CLICK);
        return;
    }
    if (code == 60) {                               /* F2 */
        command(a, B_STAFF);
        return;
    }
    if (code == 28 || code == 14) {                 /* Enter, Backspace */
        command(a, code == 28 ? B_START : B_RESTART);
        return;
    }
    if (code == 105 || code == 106)                 /* Left, Right */
        command(a, code == 105 ? B_DOWN : B_UP);
    else if (code == 103 || code == 108)            /* Up, Down */
        command(a, code == 108 ? B_NEXT : B_PREV);
}

/* ---- the selftest: the engine and the MIDI reader, no window and no sound ---- */

static int peak(struct synth *s, int ms)
{
    int16_t buf[480 * 2];
    int p = 0;
    for (int t = 0; t < ms; t += 10) {
        synth_render(s, buf, 480);
        for (int i = 0; i < 960; i++)
            if (abs(buf[i]) > p)
                p = abs(buf[i]);
    }
    return p;
}

static int g_sounding;

static uint8_t *put_chunk(uint8_t *p, const char *id, const void *data, uint32_t n)
{
    memcpy(p, id, 4);
    memcpy(p + 4, &n, 4);                           /* (the tests run on little endian, as SoundFonts are) */
    memcpy(p + 8, data, n);
    return p + 8 + n + (n & 1);
}

/* preset 0 -> instrument 0 -> a looped sine of 100 frames at 44100 Hz, root key 69 */
static size_t tiny_font(uint8_t *out)
{
    int16_t smpl[146] = { 0 };
    for (int i = 0; i < 100; i++)
        smpl[i] = (int16_t)(12000 * sin(6.283185307 * i / 100));
    uint8_t phdr[76] = { 'T', 'i', 'n', 'y' }, inst[44] = { 0 }, shdr[92] = { 0 };
    phdr[38 + 24] = 1;                              /* the closing record: one zone before it */
    inst[22 + 20] = 1;
    static const uint16_t pbag[4] = { 0, 0, 1, 0 }, pgen[4] = { 41, 0, 0, 0 }, ibag[4] = { 0, 0, 2, 0 }, igen[6] = { 54, 1, 53, 0, 0, 0 };
    uint32_t num[4] = { 0, 100, 0, 100 }, rate = 44100;
    memcpy(shdr + 20, num, sizeof(num));
    memcpy(shdr + 36, &rate, 4);
    shdr[40] = 69;
    uint8_t *p = out + 12;
    p = put_chunk(p, "smpl", smpl, sizeof(smpl));
    p = put_chunk(p, "phdr", phdr, sizeof(phdr));
    p = put_chunk(p, "pbag", pbag, sizeof(pbag));
    p = put_chunk(p, "pgen", pgen, sizeof(pgen));
    p = put_chunk(p, "inst", inst, sizeof(inst));
    p = put_chunk(p, "ibag", ibag, sizeof(ibag));
    p = put_chunk(p, "igen", igen, sizeof(igen));
    p = put_chunk(p, "shdr", shdr, sizeof(shdr));
    uint32_t size = (uint32_t)(p - out - 8);
    memcpy(out, N_("RIFF"), 4);
    memcpy(out + 4, &size, 4);
    memcpy(out + 8, "sfbk", 4);
    return (size_t)(p - out);
}
static void selftest_out(void *data, int note, int velocity, int prog, int pan)
{
    (void)data;
    (void)pan;
    (void)prog;
    (void)note;
    g_sounding += velocity ? 1 : -1;
}

static int g_ticks, g_firsts;
static void selftest_tick(void *data, bool first)
{
    (void)data;
    g_ticks++;
    g_firsts += first;
}

static int selftest(void)
{
    {                                               /* marks, triplets, MusicXML, and a MIDI file's key signature */
        struct score s;
        if (!score_init(&s))
            return 1;
        s.art = SCORE_STACCATO;
        score_add(&s, 0, 48, 60, 0, false);
        s.art = SCORE_ACCENT | SCORE_TRIPLET;
        score_add(&s, 48, 16, 61, 0, true);
        s.art = 0;
        s.key = -2;
        struct song song;
        bool ok = score_to_song(&s, "t", &song);
        ok = ok && song.notes[0].dur < 400 && song.notes[1].vel == SCORE_MF + 25 && score_set_art(&s, 0, 96, SCORE_ACCENT, true) == 2 && (s.n[0].art & SCORE_ACCENT);
        if (ok)
            song_free(&song);
        char xml[] = "/tmp/synth-selftest-XXXXXX";
        int fd = mkstemp(xml);
        ok = ok && fd >= 0 && score_save_xml(&s, "A & B", xml);
        if (fd >= 0)
            close(fd);
        char text[4096] = { 0 };
        FILE *f = fopen(xml, "r");
        if (f) {
            size_t got = fread(text, 1, sizeof(text) - 1, f);
            text[got] = 0;
            fclose(f);
        }
        unlink(xml);
        ok = ok && strstr(text, "<fifths>-2</fifths>") && strstr(text, "<staccato/>") && strstr(text, "<time-modification>") && strstr(text, "A &amp; B") &&
             strstr(text, "<alter>-1</alter>") && strstr(text, "<score-partwise");
        static const uint8_t mid[] = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96, 'M', 'T', 'r', 'k', 0, 0, 0, 20, 0, 0xff, 0x59, 2, 0xfe, 0,
                                       0, 0x90, 70, 90, 0x60, 0x80, 70, 0, 0, 0xff, 0x2f, 0 };
        struct song loaded;
        char err[64];
        struct score s2;
        ok = ok && score_init(&s2) && song_midi_parse(mid, sizeof(mid), &loaded, err, sizeof(err)) && loaded.key == -2 && score_from_song(&s2, &loaded) &&
             s2.key == -2 && s2.count == 1 && s2.n[0].flat && s2.n[0].vel == 90;
        score_free(&s);
        if (!ok) {
            printf("marks, triplets or MusicXML wrong\n");
            return 1;
        }
    }
    {                                               /* words and chords: placed on the notes, undone, written into the XML */
        struct score s;
        if (!score_init(&s))
            return 1;
        score_add(&s, 0, 48, 72, HAND_RIGHT, false);
        score_add(&s, 0, 48, 48, HAND_LEFT, false);
        score_add(&s, 48, 48, 74, HAND_RIGHT, false);
        score_add(&s, 96, 48, 76, HAND_RIGHT, false);
        score_snapshot(&s);
        bool ok = score_lyrics(&s, 0, "Hel- lo _ x") == 3 && s.ntext == 2 && !strcmp(s.t[0].s, "Hel-") && s.t[1].tick == 48 && score_chords(&s, 100, "C Am") == 2 && s.ntext == 4;
        ok = ok && s.t[1].kind == SCORE_CHORD && s.t[1].tick == 0 && s.t[3].tick == 192 && score_clear_text(&s, 0, 60) == 3 && s.ntext == 1 && score_undo(&s) && s.ntext == 0;
        score_lyrics(&s, 0, "Hel- lo");
        char xml[] = "/tmp/synth-selftest-XXXXXX";
        int fd = mkstemp(xml);
        ok = ok && fd >= 0 && score_save_xml(&s, "T", xml);
        if (fd >= 0)
            close(fd);
        char text[8192] = { 0 };
        FILE *f = fopen(xml, "r");
        if (f) {
            size_t got = fread(text, 1, sizeof(text) - 1, f);
            text[got] = 0;
            fclose(f);
        }
        unlink(xml);
        ok = ok && strstr(text, "<syllabic>begin</syllabic><text>Hel</text>") && strstr(text, "<syllabic>end</syllabic><text>lo</text>");
        score_chords(&s, 0, "C Am");
        char mid[] = "/tmp/synth-selftest-XXXXXX";                  /* and the same through a MIDI file */
        int md = mkstemp(mid);
        struct song back;
        char err[64];
        struct score s3;
        ok = ok && md >= 0 && score_save(&s, mid) && song_midi_load(mid, &back, err, sizeof(err)) && score_init(&s3) && score_from_song(&s3, &back);
        if (md >= 0)
            close(md);
        unlink(mid);
        ok = ok && s3.ntext == 4 && s3.t[0].kind == SCORE_LYRIC && !strcmp(s3.t[0].s, "Hel-") && s3.t[1].kind == SCORE_CHORD && !strcmp(s3.t[1].s, "C") &&
             s3.t[3].kind == SCORE_CHORD && s3.t[3].tick == 192 && !strcmp(s3.t[3].s, "Am");
        score_free(&s3);
        song_free(&back);
        score_free(&s);
        if (!ok) {
            printf("words and chords wrong\n");
            return 1;
        }
    }
    {                                               /* sections (time signature and tempo inside a piece), repeats, bars added and cut */
        struct score s;
        score_init(&s);
        bool ok = true;
        for (int b = 0; b < 4; b++)                                 /* four bars of 4/4: a note a bar */
            ok = ok && score_add(&s, b * 192, 48, 60 + b, HAND_RIGHT, false);
        ok = ok && score_set_meter_at(&s, 192 * 2 + 5, 1) && s.nchg == 1 && s.chg[0].tick == 384 && score_bar_len(&s, 400) == 144 && score_bar_index(&s, 384 + 144) == 3;
        ok = ok && score_bar_tick(&s, 3) == 384 + 144 && score_bar_start(&s, 384 + 150) == 384 + 144 && score_meter_at(&s, 100) == 0 && score_meter_at(&s, 400) == 1;
        ok = ok && score_set_bpm_at(&s, 384, 200) && s.nchg == 1 && score_bpm_at(&s, 383) == 100 && score_bpm_at(&s, 384) == 200;
        double ms = score_ms(&s, 384 + 48);                         /* 384 ticks at 100 bpm, 48 at 200 */
        ok = ok && ms > 384 * 60000.0 / 4800 + 48 * 60000.0 / 9600 - 1 && ms < 384 * 60000.0 / 4800 + 48 * 60000.0 / 9600 + 1;
        ok = ok && score_set_meter_at(&s, 384, 0) && score_set_bpm_at(&s, 384, 100) && s.nchg == 0;   /* back to what it was: no change is kept */
        ok = ok && score_mark_toggle(&s, 0, MARK_START) && score_mark_toggle(&s, 192, MARK_END) && s.nmark == 2 && s.mark[1].tick == 384;
        struct score_run r[SCORE_RUNS];
        int n = score_runs(&s, r, SCORE_RUNS);                      /* bars 1-2 twice, then 3-4 */
        ok = ok && n == 2 && r[0].from == 0 && r[0].to == 384 && r[1].from == 0 && r[1].to == 768;          /* (runs that follow each other are one) */
        struct song song;
        ok = ok && score_to_song(&s, "T", &song) && song.n == 6 && song.nbeats == 24 && song.notes[2].note == 60 && song.notes[4].note == 62;
        song_free(&song);
        ok = ok && score_mark_toggle(&s, 192, MARK_END) && score_mark_toggle(&s, 0, MARK_START) && s.nmark == 0 && score_mark_toggle(&s, 0, MARK_START) && score_mark_toggle(&s, 192, MARK_VOLTA1) &&
             score_mark_toggle(&s, 192, MARK_END) && score_mark_toggle(&s, 384, MARK_VOLTA2);         /* bar 1 |: bar 2 (1st ending) :| bar 3 (2nd ending) */
        n = score_runs(&s, r, SCORE_RUNS);
        ok = ok && n >= 3 && r[0].to == 384 && r[1].from == 0 && r[1].to == 192 && r[2].from == 384;
        ok = ok && fabs(score_play_ms(&s, 384) - score_ms(&s, 384) - score_ms(&s, 192)) < 2 && score_play_tick(&s, score_ms(&s, 384) + score_ms(&s, 96)) == 96;
        s.nmark = 0;
        ok = ok && score_insert_bar(&s, 200) && s.n[2].tick == 576 && s.n[1].tick == 384 && score_delete_bar(&s, 200) && s.n[1].tick == 192 && s.n[2].tick == 384 && s.count == 4;
        ok = ok && score_delete_bar(&s, 0) && s.count == 3 && s.n[0].tick == 0 && s.n[0].note == 61;
        ok = ok && score_move(&s, 0, 0x7fffffff, 12) == 3 && s.n[0].note == 73;
        score_clear(&s);                                            /* D.C. al Fine, D.S. al Coda, a glide of the tempo */
        for (int b = 0; b < 6; b++)
            ok = ok && score_add(&s, b * 192, 48, 60 + b, HAND_RIGHT, false);
        ok = ok && score_mark_toggle(&s, 1 * 192, MARK_FINE) && score_mark_toggle(&s, 5 * 192, MARK_DC) && score_mark_toggle(&s, 0, MARK_SEGNO);
        n = score_runs(&s, r, SCORE_RUNS);                          /* bars 1-6, then 1-2 up to Fine */
        ok = ok && n == 2 && r[0].from == 0 && r[0].to == 6 * 192 && r[1].from == 0 && r[1].to == 2 * 192;
        s.nmark = 0;
        ok = ok && score_mark_toggle(&s, 2 * 192, MARK_TOCODA) && score_mark_toggle(&s, 3 * 192, MARK_DS) && score_mark_toggle(&s, 2 * 192, MARK_SEGNO) && score_mark_toggle(&s, 4 * 192, MARK_CODA);
        n = score_runs(&s, r, SCORE_RUNS);                          /* bars 1-4, D.S. back to the segno: bar 3, "to coda" at its end: bars 5-6 */
        ok = ok && n == 3 && r[0].from == 0 && r[0].to == 4 * 192 && r[1].from == 2 * 192 && r[1].to == 3 * 192 && r[2].from == 4 * 192 && r[2].to == 6 * 192;
        s.nmark = 0;
        double plain = score_ms(&s, 384);
        ok = ok && score_ramp(&s, 0, 2, 50) && s.ramp == 1 && score_bpm_at(&s, 384) == 50 && score_ramp_at(&s, 10) == -1 && score_bpm_at(&s, 192) == 75;
        ok = ok && score_ms(&s, 384) > plain * 1.3 && score_ms(&s, 384) < plain * 1.5 && abs(score_play_tick(&s, score_ms(&s, 300)) - 300) < 8;
        ok = ok && score_clear_bar(&s, 0) >= 1 && s.ramp == 0;
        score_clear(&s);
        score_clear(&s);                                            /* a trill, a mordent, a grace note, a fermata, a hairpin and a slur */
        s.art = SCORE_TRILL;
        ok = ok && score_add(&s, 0, 96, 60, HAND_RIGHT, false);
        s.art = 0;
        ok = ok && score_to_song(&s, "T", &song) && song.n == 16 && song.notes[0].note == 60 && song.notes[1].note == 62 && song.notes[15].note == 60;
        song_free(&song);
        score_clear(&s);
        s.art = SCORE_MORDENT;
        ok = ok && score_add(&s, 0, 48, 60, HAND_RIGHT, false);
        s.art = 0;
        ok = ok && score_to_song(&s, "T", &song) && song.n == 4 && song.notes[1].note == 59 && song.notes[3].note == 60 && song.notes[3].dur > 300;
        song_free(&song);
        score_clear(&s);
        s.art = SCORE_TURN;                                 /* a turn: above, the note, below, the note (which holds) */
        ok = ok && score_add(&s, 0, 48, 60, HAND_RIGHT, false);
        s.art = 0;
        ok = ok && score_to_song(&s, "T", &song) && song.n == 4 && song.notes[0].note == 62 && song.notes[1].note == 60 && song.notes[2].note == 59 && song.notes[3].note == 60 && song.notes[3].dur > 300;
        song_free(&song);
        score_clear(&s);
        s.art = SCORE_IMORDENT;                             /* an inverted mordent: the note, the one above, the note */
        ok = ok && score_add(&s, 0, 48, 60, HAND_RIGHT, false);
        s.art = 0;
        ok = ok && score_to_song(&s, "T", &song) && song.n == 4 && song.notes[1].note == 62 && song.notes[3].note == 60;
        song_free(&song);
        score_clear(&s);
        s.art = SCORE_ITURN;                                /* an inverted turn: below, the note, above, the note */
        ok = ok && score_add(&s, 0, 48, 60, HAND_RIGHT, false);
        s.art = 0;
        ok = ok && score_to_song(&s, "T", &song) && song.n == 4 && song.notes[0].note == 59 && song.notes[2].note == 62;
        song_free(&song);
        score_clear(&s);
        s.art = SCORE_TREM;                                 /* a tremolo: the note again and again (48 ticks of thirty-seconds: eight strikes) */
        ok = ok && score_add(&s, 0, 48, 60, HAND_RIGHT, false);
        s.art = 0;
        ok = ok && score_to_song(&s, "T", &song) && song.n == 8 && song.notes[7].note == 60;
        song_free(&song);
        score_clear(&s);
        s.art = SCORE_GLISS;                                /* a glissando from 60 to 64: the note, then 61 62 63 run in */
        ok = ok && score_add(&s, 0, 48, 60, HAND_RIGHT, false);
        s.art = 0;
        ok = ok && score_add(&s, 48, 48, 64, HAND_RIGHT, false);
        ok = ok && score_to_song(&s, "T", &song) && song.n == 5 && song.notes[0].note == 60 && song.notes[1].note == 61 && song.notes[3].note == 63 && song.notes[4].note == 64;
        song_free(&song);
        score_clear(&s);
        s.art = SCORE_ARPEGGIO;                             /* a chord with it: the lowest first, the others a little later */
        ok = ok && score_add(&s, 0, 48, 64, HAND_RIGHT, false) && score_add(&s, 0, 48, 60, HAND_RIGHT, false) && score_add(&s, 0, 48, 67, HAND_RIGHT, false);
        s.art = 0;
        ok = ok && score_to_song(&s, "T", &song) && song.n == 3;
        if (ok) {
            int t60 = -1, t64 = -1, t67 = -1;
            for (int i = 0; i < song.n; i++)
                *(song.notes[i].note == 60 ? &t60 : song.notes[i].note == 64 ? &t64 : &t67) = song.notes[i].start;
            ok = t60 == 0 && t64 > t60 && t67 > t64;
        }
        song_free(&song);
        score_clear(&s);
        s.art = SCORE_FERMATA;
        ok = ok && score_add(&s, 0, 48, 60, HAND_RIGHT, false);
        s.art = 0;
        ok = ok && score_add(&s, 96, 48, 64, HAND_RIGHT, false);
        s.art = SCORE_GRACE;
        ok = ok && score_add(&s, 96, 12, 62, HAND_RIGHT, false);
        s.art = 0;
        ok = ok && score_to_song(&s, "T", &song) && song.n == 3 && abs(song.notes[0].dur - 900) < 5 && song.notes[1].note == 62 && song.notes[1].start < song.notes[2].start && song.notes[2].note == 64;
        song_free(&song);
        score_clear(&s);
        for (int b = 0; b < 5; b++)
            ok = ok && score_add(&s, b * 48, 48, 60, HAND_RIGHT, false);
        ok = ok && score_span_toggle(&s, 0, 192, SPAN_CRESC, HAND_RIGHT) && score_span_toggle(&s, 0, 192, SPAN_SLUR, HAND_RIGHT) && s.nspan == 2;
        ok = ok && score_to_song(&s, "T", &song) && song.notes[4].vel > song.notes[0].vel + 20;
        song_free(&song);
        ok = ok && score_span_toggle(&s, 0, 192, SPAN_SLUR, HAND_RIGHT) && s.nspan == 1 && score_span_clear(&s, 50, 60) == 1 && s.nspan == 0;
        score_clear(&s);
        score_clear(&s);                                            /* a drum part: heard as drums, kept on channel 10 of a MIDI file, and back */
        ok = ok && score_add(&s, 0, 48, 72, HAND_RIGHT, false);
        s.part = 1;
        s.prog[1] = SCORE_DRUMS;
        ok = ok && score_add(&s, 0, 24, 36, HAND_RIGHT, false) && score_add(&s, 24, 24, 38, HAND_RIGHT, false);
        ok = ok && score_to_song(&s, "T", &song) && song.multi && song.n == 3 && song.notes[1].prog == SONG_DRUMS;
        song_free(&song);
        {
            struct score s3;
            char dpath[96], err[64];
            snprintf(dpath, sizeof(dpath), "%s/drums.mid", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
            ok = ok && score_init(&s3) && score_save(&s, dpath) && song_midi_load(dpath, &song, err, sizeof(err)) && score_from_song(&s3, &song);
            ok = ok && s3.count == 3 && s3.prog[1] == SCORE_DRUMS;
            int drums = 0;
            for (int i = 0; ok && i < s3.count; i++)
                drums += s3.n[i].part == 1 && (s3.n[i].note == 36 || s3.n[i].note == 38);
            ok = ok && drums == 2;
            song_free(&song);
            score_free(&s3);
            remove(dpath);
        }
        s.part = 0;
        score_clear(&s);
        score_clear(&s);                                            /* a part's volume and place, a change of its sound in the middle, and undo of them */
        ok = ok && score_add(&s, 0, 48, 60, HAND_RIGHT, false) && score_add(&s, 96, 48, 62, HAND_RIGHT, false);
        s.prog[0] = 0;
        ok = ok && score_prog_set_at(&s, 0, 96, 40) && score_prog_at(&s, 0, 95) == 0 && score_prog_at(&s, 0, 96) == 40 && score_prog_at(&s, 0, 5000) == 40 && score_prog_at(&s, 1, 5000) == SCORE_SAME;
        s.vol[0] = 50;
        s.pan[0] = -50;
        ok = ok && score_to_song(&s, "T", &song) && song.n == 2 && song.notes[0].prog == 0 && song.notes[1].prog == 40 && song.notes[0].pan == -50 && song.multi &&
             song.notes[0].vel > 0 && song.notes[0].vel * 2 >= s.n[0].vel - 1 && song.notes[0].vel * 2 <= s.n[0].vel + 1;
        song_free(&song);
        {
            char mp[96];
            snprintf(mp, sizeof(mp), "%s/mix.mid", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
            char err[64];
            ok = ok && score_save(&s, mp) && song_midi_load(mp, &song, err, sizeof(err)) && song.n == 2 && song.notes[0].prog == 0 && song.notes[1].prog == 40;
            if (ok)
                song_free(&song);
            remove(mp);
        }
        score_snapshot(&s);
        s.vol[0] = 10;
        ok = ok && score_prog_clear_at(&s, 0, 96) && s.npch == 0;
        ok = ok && score_undo(&s) && s.vol[0] == 50 && s.npch == 1 && score_prog_at(&s, 0, 96) == 40;
        ok = ok && score_insert_bar(&s, 0) && s.pch[0].tick == 96 + score_bar_len(&s, 0) && score_delete_bar(&s, 0) && s.pch[0].tick == 96;
        score_clear(&s);
        score_clear(&s);                                            /* a third staff, for the pedal */
        ok = ok && score_add(&s, 0, 48, 72, HAND_RIGHT, false) && score_add(&s, 0, 48, 36, HAND_PEDAL, false);
        ok = ok && score_to_song(&s, "T", &song) && song.n == 2 && song.notes[song.notes[0].note == 36 ? 0 : 1].hand == HAND_LEFT;
        song_free(&song);
        {
            char xp[96];
            snprintf(xp, sizeof(xp), "%s/pedal.xml", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
            ok = ok && score_save_xml(&s, "T", xp);
            FILE *xf = fopen(xp, "r");
            char buf[4096] = "";
            size_t got = xf ? fread(buf, 1, sizeof(buf) - 1, xf) : 0;
            buf[got] = 0;
            ok = ok && strstr(buf, "<staves>3</staves>") && strstr(buf, "<staff>3</staff>");
            if (xf)
                fclose(xf);
            remove(xp);
        }
        score_clear(&s);
        char path[64];
        snprintf(path, sizeof(path), "%s/sections.mid", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
        score_clear(&s);
        ok = ok && score_add(&s, 0, 96, 60, HAND_RIGHT, false) && score_add(&s, 192, 96, 64, HAND_RIGHT, false) && score_set_bpm_at(&s, 192, 200) && score_set_meter_at(&s, 192, 3) &&
             score_mark_toggle(&s, 0, MARK_START) && score_mark_toggle(&s, 0, MARK_END);
        struct song back;
        char err[64];
        ok = ok && score_save(&s, path) && song_midi_load(path, &back, err, sizeof(err));
        ok = ok && back.n == 3 && back.notes[1].start == 0 + (int32_t)score_ms(&s, 192) && back.notes[1].note == 60 && back.notes[2].note == 64;
        if (ok)
            song_free(&back);
        remove(path);
        score_free(&s);
        if (!ok) {
            printf("sections and repeats wrong\n");
            return 1;
        }
    }
    {                                               /* a karaoke file: the text events are the words, / and \\ start lines, spaces end words */
        uint8_t b[256] = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96, 'M', 'T', 'r', 'k', 0, 0, 0, 0 };
        size_t n = 22;
        static const char *const texts[] = { "@KMIDI KARAOKE FILE", NULL, "\\Hel", "lo ", NULL, "/wor", "ld" };
        for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); i++) {
            if (!texts[i]) {                                        /* a note on, or off */
                static const uint8_t on[] = { 0, 0x90, 60, 100 }, off[] = { 96, 0x80, 60, 0 };
                memcpy(b + n, i == 1 ? on : off, 4);
                n += 4;
                continue;
            }
            b[n++] = 0, b[n++] = 0xff, b[n++] = 1, b[n++] = (uint8_t)strlen(texts[i]);
            memcpy(b + n, texts[i], strlen(texts[i]));
            n += strlen(texts[i]);
        }
        memcpy(b + n, "\0\xff\x2f\0", 4);
        n += 4;
        b[21] = (uint8_t)(n - 22);
        struct song k;
        char err[64];
        bool ok = song_midi_parse(b, n, &k, err, sizeof(err)) && k.ntexts == 4 && !strcmp(k.texts[0].s, "Hel") && (k.texts[0].flags & SONG_TEXT_BREAK) &&
                  (k.texts[0].flags & SONG_TEXT_JOIN) && !strcmp(k.texts[1].s, "lo") && !(k.texts[1].flags & SONG_TEXT_JOIN) && (k.texts[2].flags & SONG_TEXT_BREAK) &&
                  !strcmp(k.texts[3].s, "ld");
        if (ok)
            song_free(&k);
        if (!ok) {
            printf("karaoke words wrong\n");
            return 1;
        }
    }
    {                                               /* parts with sounds of their own: played, saved in channels, read back as parts */
        struct score s, s2;
        struct song song, back;
        char err[96], mid[] = "/tmp/synth-parts-XXXXXX";
        int md = mkstemp(mid);
        bool ok = md >= 0 && score_init(&s) && score_init(&s2);
        if (ok) {
            score_add(&s, 0, 48, 72, HAND_RIGHT, false);
            s.part = 1;
            s.prog[1] = 73;
            score_add(&s, 0, 48, 48, HAND_LEFT, false);
            ok = score_to_song(&s, "p", &song) && song.multi && song.notes[0].prog == SONG_OWN && song.notes[1].prog == 73 && song.notes[1].col == 1;
            song_free(&song);
            ok = ok && score_save(&s, mid) && song_midi_load(mid, &back, err, sizeof(err)) && back.multi && score_from_song(&s2, &back) && s2.count == 2 &&
                 s2.n[0].part != s2.n[1].part && s2.prog[s2.n[0].note == 48 ? s2.n[0].part : s2.n[1].part] == 73;
            song_free(&back);
        }
        if (md >= 0) {
            close(md);
            unlink(mid);
        }
        score_free(&s);
        score_free(&s2);
        if (!ok) {
            printf("parts wrong\n");
            return 1;
        }
    }
    {                                               /* a MIDI file written from a score comes back with its volumes, places, sound changes, meter and tempo changes, pedal and drums */
        struct score s, s2;
        struct song back;
        char err[96], mid[] = "/tmp/synth-back-XXXXXX";
        int md = mkstemp(mid);
        bool ok = md >= 0 && score_init(&s) && score_init(&s2);
        if (ok) {
            score_add(&s, 0, 96, 72, HAND_RIGHT, false);
            s.part = 1;
            s.prog[1] = 73;
            s.vol[1] = 80;
            s.pan[1] = -50;
            score_add(&s, 0, 96, 48, HAND_LEFT, false);
            score_add(&s, 384, 96, 50, HAND_LEFT, false);
            score_prog_set_at(&s, 1, 384, 19);
            score_add(&s, 192, 96, 36, HAND_PEDAL, false);
            s.part = 3;
            s.prog[3] = SCORE_DRUMS;
            score_add(&s, 192, 48, 38, HAND_RIGHT, false);
            s.part = 0;
            score_add(&s, 192, 96, 74, HAND_RIGHT, false);
            score_add(&s, 384, 96, 76, HAND_RIGHT, false);
            score_add(&s, 528, 96, 77, HAND_RIGHT, false);
            ok = score_set_bpm_at(&s, 192, 140) && score_set_meter_at(&s, 384, 1);
            ok = ok && score_save(&s, mid) && song_midi_load(mid, &back, err, sizeof(err)) && score_from_song(&s2, &back);
            int pt = -1, drum = -1, pedal = 0;
            for (int i = 0; ok && i < s2.count; i++) {
                pt = s2.n[i].note == 48 ? s2.n[i].part : pt;
                drum = s2.n[i].note == 38 ? s2.n[i].part : drum;
                pedal += s2.n[i].hand == HAND_PEDAL && s2.n[i].note == 36;
            }
            ok = ok && pt >= 0 && drum >= 0 && s2.prog[pt] == 73 && s2.vol[pt] == 80 && s2.pan[pt] == -50 && s2.prog[drum] == SCORE_DRUMS && pedal == 1 &&
                 s2.npch == 1 && s2.pch[0].part == pt && s2.pch[0].prog == 19 && s2.pch[0].tick == 384 &&
                 score_meter_at(&s2, 384) == 1 && score_meter_at(&s2, 0) == 0 && score_bpm_at(&s2, 0) == 100 && score_bpm_at(&s2, 192) == 140;
            if (!ok)
                printf("midi back: pt=%d drum=%d pedal=%d vol=%d pan=%d npch=%d meter=%d bpm=%d/%d count=%d\n", pt, drum, pedal, pt >= 0 ? s2.vol[pt] : -1,
                       pt >= 0 ? s2.pan[pt] : -1, s2.npch, score_meter_at(&s2, 384), score_bpm_at(&s2, 0), score_bpm_at(&s2, 192), s2.count);
            song_free(&back);
        }
        if (md >= 0) {
            close(md);
            unlink(mid);
        }
        score_free(&s);
        score_free(&s2);
        if (!ok) {
            printf("midi back wrong\n");
            return 1;
        }
    }
    {                                               /* a drum kit of the font (program 8 of the drum bank, Room): in the song, in the MIDI file (program 8 on channel 10) and back */
        struct score s, s2;
        struct song song, back;
        char err[96], mid[] = "/tmp/synth-kit-XXXXXX";
        int md = mkstemp(mid);
        bool ok = md >= 0 && score_init(&s) && score_init(&s2);
        if (ok) {
            s.prog[1] = SCORE_KIT + 8;
            score_add(&s, 0, 96, 72, HAND_RIGHT, false);
            s.part = 1;
            score_add(&s, 0, 48, 38, HAND_RIGHT, false);
            score_add(&s, 384, 48, 38, HAND_RIGHT, false);
            score_add(&s, 768, 48, 38, HAND_RIGHT, false);
            ok = score_prog_set_at(&s, 1, 384, SCORE_KIT + 25) && score_prog_set_at(&s, 1, 768, SCORE_DRUMS);     /* the kit changes in the middle: TR-808, then the own kit again */
            ok = ok && score_to_song(&s, "k", &song) && song.multi && song.n == 4;
            for (int i = 0, seen = 0; ok && i < song.n; i++)          /* (the three strikes of the drum part, in time: Room, TR-808, the own kit) */
                if (song.notes[i].note == 38)
                    ok = song.notes[i].prog == (seen++ == 0 ? 128 + 8 : seen == 2 ? 128 + 25 : SONG_DRUMS);
            song_free(&song);
            ok = ok && score_save(&s, mid) && song_midi_load(mid, &back, err, sizeof(err)) && score_from_song(&s2, &back);
            int drum = -1;
            for (int i = 0; ok && i < s2.count; i++)
                drum = s2.n[i].note == 38 ? s2.n[i].part : drum;
            ok = ok && drum >= 0 && s2.prog[drum] == SCORE_KIT + 8 && s2.npch == 2 && s2.pch[0].part == drum && s2.pch[0].prog == SCORE_KIT + 25 && s2.pch[0].tick == 384 && s2.pch[1].prog == SCORE_DRUMS && s2.pch[1].tick == 768;
            song_free(&back);
        }
        if (md >= 0) {
            close(md);
            unlink(mid);
        }
        score_free(&s);
        score_free(&s2);
        if (!ok) {
            printf("drum kit wrong\n");
            return 1;
        }
    }
    {                                               /* chords from names, and a backing from the chord names over the bars */
        struct chord c;
        int notes[4];
        bool ok = accomp_parse("C", &c) && c.root == 0 && c.quality == CH_MAJOR && c.bass < 0 && accomp_parse("F#m7", &c) && c.root == 6 && c.quality == CH_MIN7 &&
                  accomp_parse("Bbmaj7", &c) && c.root == 10 && c.quality == CH_MAJ7 && accomp_parse("Dsus4", &c) && c.quality == CH_SUS4 && accomp_parse("G/B", &c) && c.root == 7 && c.bass == 11 &&
                  accomp_parse("Am", &c) && c.quality == CH_MINOR && !accomp_parse("H", &c) && !accomp_parse("Cx", &c) && !accomp_parse("C/", &c) && !accomp_parse("", &c);
        accomp_parse("C", &c);
        ok = ok && accomp_notes(&c, 60, 0, notes) == 3 && notes[0] == 60 && notes[1] == 64 && notes[2] == 67 && accomp_notes(&c, 60, 1, notes) == 3 && notes[0] == 64 && notes[2] == 72;
        struct score s;
        ok = ok && score_init(&s);
        if (ok) {
            score_add(&s, 0, 192, 72, HAND_RIGHT, false);
            score_add(&s, 192, 192, 74, HAND_RIGHT, false);
            ok = score_chords(&s, 0, "C G") == 2 && accomp_fill(&s, 0, 0, PAT_BLOCK, BASS_ROOT, 1, 2) == 2;
            int in1 = 0, in2 = 0, low = -1, low2 = -1;
            for (int i = 0; i < s.count; i++) {
                in1 += s.n[i].part == 1;
                in2 += s.n[i].part == 2;
                low = s.n[i].part == 2 && s.n[i].tick == 0 ? s.n[i].note : low;
                low2 = s.n[i].part == 2 && s.n[i].tick == 192 ? s.n[i].note : low2;
            }
            ok = ok && in1 == 6 && in2 == 2 && low == 36 && low2 == 43;
            score_clear(&s);
            score_add(&s, 0, 192, 72, HAND_RIGHT, false);
            score_add(&s, 192, 192, 74, HAND_RIGHT, false);
            score_chords(&s, 0, "C G");
            ok = ok && accomp_fill(&s, 0, 0, PAT_OOMPAH, BASS_WALKING, 1, 2) == 2;
            int approach = -1, bass = 0, pah = 0;
            for (int i = 0; i < s.count; i++) {
                approach = s.n[i].part == 2 && s.n[i].tick == 144 ? s.n[i].note : approach;
                bass += s.n[i].part == 2;
                pah += s.n[i].part == 1 && s.n[i].tick == 48;
            }
            ok = ok && approach == 42 && bass == 8 && pah == 2;       /* the way into G: a semitone under its root; and the chord on the second beat (two notes above the root) */
            ok = ok && accomp_drums(&s, 0, 0, DR_ROCK, 3) == 2;
            int kick = 0, snare = 0, hat = 0;
            for (int i = 0; i < s.count; i++)
                if (s.n[i].part == 3)
                    kick += s.n[i].note == 36, snare += s.n[i].note == 38, hat += s.n[i].note == 42;
            ok = ok && kick == 6 && snare == 4 && hat == 16;               /* two bars of rock: kick on 1, 3 and the and of 3; snare on 2 and 4; eight hats */
            score_clear(&s);
            ok = ok && accomp_fill(&s, 0, 0, PAT_BLOCK, BASS_ROOT, 1, 2) == 0 && accomp_drums(&s, 0, 0, DR_ROCK, 3) == 0;     /* no chord names, no bars: nothing */
        }
        score_free(&s);
        if (!ok) {
            printf("chords and backing wrong\n");
            return 1;
        }
    }
    {                                               /* the chord that held keys mean, and a bar of a style over it */
        struct chord c;
        static const struct { int n, notes[4]; int root, quality, bass; } cases[] = {
            { 1, { 60 }, 0, CH_MAJOR, -1 }, { 2, { 60, 63 }, 0, CH_MINOR, -1 }, { 2, { 62, 66 }, 2, CH_MAJOR, -1 }, { 2, { 57, 67 }, -1, -1, -1 }, { 3, { 60, 64, 67 }, 0, CH_MAJOR, -1 },
            { 3, { 64, 67, 72 }, 0, CH_MAJOR, 4 }, { 3, { 57, 60, 64 }, 9, CH_MINOR, -1 }, { 4, { 60, 64, 67, 70 }, 0, CH_7, -1 }, { 4, { 60, 63, 67, 70 }, 0, CH_MIN7, -1 },
            { 3, { 60, 65, 67 }, 0, CH_SUS4, -1 }, { 3, { 60, 63, 66 }, 0, CH_DIM, -1 }, { 2, { 60, 62 }, -1, -1, -1 },
        };
        bool ok = true;
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            bool got = accomp_detect(cases[i].notes, cases[i].n, &c);
            if (cases[i].root < 0)
                ok = ok && !got;
            else
                ok = ok && got && c.root == cases[i].root && c.quality == cases[i].quality && c.bass == cases[i].bass;
            if (!ok) {
                printf("chord case %zu wrong\n", i);
                return 1;
            }
        }
        struct score s;
        ok = score_init(&s);
        accomp_parse("Am", &c);
        if (ok)
            accomp_bar(&s, ST_WALTZ, &c, -1);
        int bass = 0, chordn = 0, kick = 0, last = 0;
        for (int i = 0; ok && i < s.count; i++) {
            bass += s.n[i].part == 1;
            chordn += s.n[i].part == 0;
            kick += s.n[i].part == 2 && s.n[i].note == 36;
            last = s.n[i].tick + s.n[i].len > last ? s.n[i].tick + s.n[i].len : last;
        }
        ok = ok && bass == 1 && chordn == 6 && kick == 1 && last <= 3 * SCORE_PPQ && accomp_style_beats(ST_WALTZ) == 3;      /* oom-pah-pah: the bass once, the chord on beats 2 and 3 */
        score_free(&s);
        if (!ok) {
            printf("backing bar wrong\n");
            return 1;
        }
    }
    {                                               /* the last kits (programs 126 and 127) and a bank above 127 (200: controller 0 = 72, controller 32 = 1): through the song, a MIDI file and back */
        struct score s, s2;
        struct song song, back;
        char err[96], mid[] = "/tmp/synth-bank-XXXXXX";
        int md = mkstemp(mid), var = (200 + 1) * 128 + 5;
        bool ok = md >= 0 && score_init(&s) && score_init(&s2) && SCORE_IS_VARIATION(var) && !SCORE_IS_VARIATION(SCORE_DRUMS) && !SCORE_IS_VARIATION(SCORE_SAME);
        if (ok) {
            s.prog[1] = SCORE_KIT + 127;
            s.prog[2] = (uint16_t)var;
            score_add(&s, 0, 96, 72, HAND_RIGHT, false);
            s.part = 1;
            score_add(&s, 0, 48, 38, HAND_RIGHT, false);
            s.part = 2;
            score_add(&s, 0, 48, 60, HAND_RIGHT, false);
            ok = score_to_song(&s, "b", &song) && song.n == 3;
            for (int i = 0; ok && i < song.n; i++)
                ok = song.notes[i].note != 38 || (SONG_IS_DRUM(song.notes[i].prog) && song.notes[i].prog == 128 + 127);
            for (int i = 0; ok && i < song.n; i++)
                ok = song.notes[i].note != 60 || (!SONG_IS_DRUM(song.notes[i].prog) && song.notes[i].prog == var);
            song_free(&song);
            ok = ok && score_save(&s, mid) && song_midi_load(mid, &back, err, sizeof(err)) && score_from_song(&s2, &back);
            int drum = -1, bank = -1;
            for (int i = 0; ok && i < s2.count; i++) {
                drum = s2.n[i].note == 38 ? s2.n[i].part : drum;
                bank = s2.n[i].note == 60 ? s2.n[i].part : bank;
            }
            ok = ok && drum >= 0 && bank >= 0 && s2.prog[drum] == SCORE_KIT + 127 && s2.prog[bank] == var;
            song_free(&back);
        }
        if (md >= 0) {
            close(md);
            unlink(mid);
        }
        score_free(&s);
        score_free(&s2);
        if (!ok) {
            printf("kit 127 / bank 200 wrong\n");
            return 1;
        }
    }
    {                                               /* two voices in one hand: the same pitch at the same tick twice, moved between voices, in the XML */
        struct score s;
        if (!score_init(&s))
            return 1;
        score_add(&s, 0, 96, 72, HAND_RIGHT, false);
        s.voice = 1;
        score_add(&s, 0, 48, 72, HAND_RIGHT, false);
        score_add(&s, 48, 48, 64, HAND_RIGHT, false);
        bool ok = s.count == 3 && score_set_voice(&s, 48, 96, 0) == 1 && s.n[2].voice == 0 && score_set_voice(&s, 48, 96, 1) == 1;
        char xml[] = "/tmp/synth-selftest-XXXXXX";
        int fd = mkstemp(xml);
        ok = ok && fd >= 0 && score_save_xml(&s, "V", xml);
        if (fd >= 0)
            close(fd);
        char text[8192] = { 0 };
        FILE *f = fopen(xml, "r");
        if (f) {
            size_t got = fread(text, 1, sizeof(text) - 1, f);
            text[got] = 0;
            fclose(f);
        }
        unlink(xml);
        ok = ok && strstr(text, "<voice>1</voice>") && strstr(text, "<voice>3</voice>") && strstr(text, "<backup>");
        score_free(&s);
        if (!ok) {
            printf("two voices wrong\n");
            return 1;
        }
    }
    {                                               /* every page of the help lays out inside its room, at three widths */
        static struct wlhelp h;
        wlhelp_init(&h, HELP, WLHELP_N(HELP));
        const int widths[3] = { 300, 520, 700 };
        for (int pg = 0; pg < h.npages; pg++)
            for (int k = 0; k < 3; k++) {
                h.page = pg;
                h.lpage = h.lw = -1;
                wlhelp_layout(&h, widths[k]);
                bool ok = h.nl > 0 && h.h > 0 && h.nl < WLHELP_MAX;
                for (int i = 0; ok && i < h.nl; i++) {
                    if (h.L[i].kind == WLHELP_DOT)
                        continue;
                    char buf[512];
                    snprintf(buf, sizeof(buf), "%.*s", h.L[i].len, h.L[i].p);
                    for (const char *c = buf; *c; c++)
                        ok = ok && (unsigned char)*c >= ' ';
                    ok = ok && h.L[i].x + wlhelp_text_w(buf, h.L[i].kind) <= widths[k];
                }
                if (!ok) {
                    printf("help page %d (%s) does not lay out at %d\n", pg, HELP[pg].title, widths[k]);
                    return 1;
                }
            }
    }
    {                                               /* the key signature and how hard notes are struck */
        char name[48];
        struct score s;
        if (!score_init(&s))
            return 1;
        s.vel = SCORE_F;
        score_add(&s, 0, 48, 60, 0, false);
        s.vel = SCORE_PP;
        score_add(&s, 48, 48, 62, 0, false);
        struct song song;
        bool ok = score_set_vel(&s, 48, 96, SCORE_FF) == 1 && s.n[0].vel == SCORE_F && s.n[1].vel == SCORE_FF && score_dynamic(100) == 4 &&
                  score_dynamic(30) == 0 && score_to_song(&s, "t", &song) && song.notes[0].vel == SCORE_F && song.notes[1].vel == SCORE_FF;
        if (ok)
            song_free(&song);
        score_free(&s);
        ok = ok && staff_key_alt(2, 3) == 1 && staff_key_alt(2, 0) == 1 && staff_key_alt(2, 4) == 0 && staff_key_alt(-2, 6) == -1 &&
             staff_key_alt(-2, 2) == -1 && staff_key_alt(-2, 5) == 0 && staff_key_alt(0, 3) == 0 && staff_key_alt(7, 6) == 1 &&
             !strcmp(score_key_name(2, name, sizeof(name)), "D major / B minor") && !strcmp(score_key_name(-3, name, sizeof(name)), "Eb major / C minor");
        if (!ok) {
            printf("key or dynamics wrong\n");
            return 1;
        }
    }
    {                                               /* moving notes */
        struct score s;
        if (!score_init(&s))
            return 1;
        score_add(&s, 0, 48, 60, 0, false);
        score_add(&s, 48, 48, 107, 0, false);
        bool ok = score_move(&s, 0, 48, 12) == 1 && s.n[0].note == 72 && score_move(&s, 0, 96, 12) == -1 && s.n[0].note == 72 && s.n[1].note == 107;
        score_free(&s);
        if (!ok) {
            printf("moving notes wrong\n");
            return 1;
        }
    }
    {                                               /* copy, paste, redo */
        struct score s;
        struct score_clip c = { 0 };
        if (!score_init(&s))
            return 1;
        score_add(&s, 0, 48, 60, 0, false);
        score_add(&s, 48, 48, 62, 0, false);
        int n = score_copy(&s, 0, 96, &c);
        score_snapshot(&s);
        score_paste(&s, 96, &c);
        bool ok = n == 2 && s.count == 4 && s.n[3].tick == 144 && s.n[3].note == 62 && score_undo(&s) && s.count == 2 && score_redo(&s) && s.count == 4;
        score_free(&s);
        free(c.n);
        if (!ok) {
            printf("copy and paste wrong\n");
            return 1;
        }
    }
    {
        int sharp;
        if (staff_step(60, &sharp) != 28 || sharp || staff_step(64, NULL) != 30 || staff_step(43, NULL) != 18 || staff_step(61, &sharp) != 28 || !sharp) {
            printf("staff places wrong\n");
            return 1;
        }
    }
    int bad = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "selftest: line %d: %s\n", __LINE__, #c); bad++; } } while (0)
    for (int i = 0; i < SOUNDLAB_PRESETS; i++) {   /* every ready sound of the lab sounds and, let go, ends */
        struct synth *s = synth_new();
        int16_t buf[960];
        synth_reverb(s, false);
        synth_set_patch(s, &soundlab_presets[i]);
        synth_set_instrument(s, SYNTH_LAB);
        synth_note_on(s, 60, 100);
        long loud = 0;
        for (int k = 0; k < 100; k++) {
            synth_render(s, buf, 480);
            for (int j = 0; j < 960; j++)
                loud += buf[j] > 500 || buf[j] < -500;
        }
        CHECK(loud > 100);
        synth_note_off(s, 60);
        for (int k = 0; k < 800; k++)
            synth_render(s, buf, 480);
        CHECK(synth_sounding(s) == 0);
        synth_free(s);
    }
    for (int note = 35; note <= 81; note++) {      /* every drum sounds and ends by itself */
        struct synth *s = synth_new();
        synth_reverb(s, false);
        synth_set_instrument(s, SYNTH_DRUMS);
        synth_note_on(s, note, 110);
        CHECK(peak(s, 100) > 500);
        peak(s, 6000);
        CHECK(synth_sounding(s) == 0);
        synth_free(s);
    }
    for (int i = 0; i < SYNTH_INSTRUMENTS; i++) {
        struct synth *s = synth_new();
        synth_reverb(s, false);
        synth_set_instrument(s, i);
        CHECK(peak(s, 50) == 0);
        synth_note_on(s, 69, 100);
        CHECK(peak(s, 100) > 1000);
        synth_note_off(s, 69);
        peak(s, 1000);
        CHECK(synth_sounding(s) == 0 && peak(s, 20) == 0);
        synth_sustain(s, true);
        synth_note_on(s, 60, 100);
        synth_note_off(s, 60);
        peak(s, 200);
        CHECK(synth_sounding(s) == 1);
        synth_sustain(s, false);
        peak(s, 1000);
        CHECK(synth_sounding(s) == 0);
        for (int n = 0; n < 128; n++)               /* more keys than voices */
            synth_note_on(s, n, 127);
        CHECK(synth_sounding(s) == SYNTH_VOICES && peak(s, 100) <= 32000);
        synth_free(s);
    }
    static const uint8_t bytes[] = { 0x90, 60, 100, 62, 0xf8, 90, 60, 0, 0xf0, 1, 2, 0xf7, 5, 5, 0xb0, 64, 127, 0xe0, 0, 64, 0x80, 62, 0 };
    static const struct midi_event want[] = { { MIDI_NOTE_ON, 60, 100, 0 }, { MIDI_NOTE_ON, 62, 90, 0 }, { MIDI_NOTE_OFF, 60, 0, 0 },
                                              { MIDI_SUSTAIN, 1, 0, 0 }, { MIDI_BEND, 0, 0, 0 }, { MIDI_NOTE_OFF, 62, 0, 0 } };
    struct midi_parser p = { 0 };
    int got = 0;
    for (size_t i = 0; i < sizeof(bytes); i++) {
        struct midi_event e;
        if (midi_feed(&p, bytes[i], &e)) {
            CHECK(got < 6 && e.kind == want[got].kind && e.a == want[got].a && e.b == want[got].b);
            got++;
        }
    }
    CHECK(got == 6);
    static uint8_t font[2048];
    size_t fn = tiny_font(font);
    struct sf2 *f = sf2_parse(font, fn);
    CHECK(f != NULL);
    if (f) {
        struct sf2_region r[SF2_LAYERS];
        CHECK(sf2_regions(f, 0, 69, 100, r, SF2_LAYERS) == 1 && r[0].length == 100 && r[0].loop == 1 && r[0].step == 44100);
        CHECK(sf2_regions(f, 1, 69, 100, r, SF2_LAYERS) == 0);
        struct synth *s = synth_new();
        synth_reverb(s, false);
        synth_set_font(s, f);
        synth_set_instrument(s, SYNTH_SAMPLED);
        synth_note_on(s, 69, 100);
        CHECK(peak(s, 100) > 1000);
        CHECK(peak(s, 500) > 1000);                 /* the loop goes on */
        synth_note_off(s, 69);
        peak(s, 500);
        CHECK(synth_sounding(s) == 0);
        synth_free(s);
        sf2_close(f);
    }
    for (size_t cut = 0; cut < fn; cut += 2) {      /* cut short anywhere: no harm */
        struct sf2 *g = sf2_parse(font, cut);
        struct sf2_region r[SF2_LAYERS];
        if (g)
            (void)sf2_regions(g, 0, 60, 100, r, SF2_LAYERS);
        sf2_close(g);
    }
    for (int i = 0; i < song_builtins(); i++) {
        struct song s;
        CHECK(song_builtin(i, &s));
        CHECK(s.n > 20);
        for (int k = 0; k < s.n; k++) {
            CHECK(i >= 4 || s.notes[k].hand == HAND_LEFT || (s.notes[k].note >= 55 && s.notes[k].note <= 76));      /* (the written ones; the whole pieces go further) */
            CHECK(!k || s.notes[k].start >= s.notes[k - 1].start);
        }
        struct lesson l;                            /* every key pressed when asked: the whole song, nothing wrong */
        lesson_init(&l, selftest_out, NULL);
        CHECK(lesson_load(&l, &s));
        l.hands = HANDS_RIGHT;
        lesson_toggle(&l);
        for (int step = 0; step < 100000 && l.running; step++) {
            lesson_advance(&l, 10);
            for (int k = 0; k < s.n; k++)
                if (l.state[k] == NOTE_PENDING && lesson_yours(&l, k) && s.notes[k].start <= l.pos)
                    lesson_press(&l, s.notes[k].note);
        }
        CHECK(l.done && l.hits > 0 && l.wrong == 0 && l.misses == 0 && g_sounding == 0);
        CHECK(s.nbeats > 16);
        for (int k = 1; k < s.nbeats; k++)
            CHECK(s.beats[k].ms > s.beats[k - 1].ms);
        lesson_metronome(&l, selftest_tick);        /* counted in: a bar of clicks and no note yet */
        lesson_restart(&l);
        CHECK(l.pos <= -1000);
        lesson_toggle(&l);
        g_ticks = g_firsts = 0;
        for (int step = 0; step < 2000 && l.pos < -20; step++)
            lesson_advance(&l, 10);
        CHECK(g_ticks >= 2 && g_firsts >= 1);
        lesson_metronome(&l, NULL);
        lesson_restart(&l);
        l.mode = LESSON_PLAY;                       /* nothing pressed: everything missed */
        lesson_restart(&l);
        lesson_toggle(&l);
        for (int step = 0; step < 100000 && l.running; step++)
            lesson_advance(&l, 10);
        CHECK(l.done && l.hits == 0 && l.misses > 0 && g_sounding == 0);
        lesson_seek(&l, s.length / 2);                /* a pull of the position bar: the first half is over, the rest waits */
        CHECK(!l.done && l.pos == s.length / 2 && l.state[0] == NOTE_DONE && l.state[s.n - 1] == NOTE_PENDING);
        lesson_seek(&l, -50);
        CHECK(l.pos == 0 && l.state[0] == NOTE_PENDING);
        lesson_free(&l);
        song_free(&s);
    }
    /* format 1: a tempo track, a high track and a low one */
    static const uint8_t smf[] = { 'M','T','h','d', 0,0,0,6, 0,1, 0,3, 0,96,
        'M','T','r','k', 0,0,0,11, 0,0xff,0x51,3,0x0f,0x42,0x40, 0,0xff,0x2f,0,
        'M','T','r','k', 0,0,0,11, 96,0x90,72,100, 96,72,0, 0,0xff,0x2f,0,
        'M','T','r','k', 0,0,0,12, 96,0x91,48,90, 96,0x81,48,0, 0,0xff,0x2f,0 };
    struct song m;
    char err[96];
    CHECK(song_midi_parse(smf, sizeof(smf), &m, err, sizeof(err)));
    CHECK(m.n == 2 && m.notes[0].note == 48 && m.notes[0].hand == HAND_LEFT && m.notes[1].hand == HAND_RIGHT);
    CHECK(m.n == 2 && m.notes[0].start == 0 && m.notes[0].dur == 1000);
    song_free(&m);
    {                                               /* two sounds (a program change) and a drum: the file is multi, the drum is not a note to play */
        static const uint8_t two[] = { 'M','T','h','d', 0,0,0,6, 0,0, 0,1, 0,96,
            'M','T','r','k', 0,0,0,30, 0,0xc0,40, 0,0x90,60,90, 96,0x80,60,0, 0,0xc1,19, 0,0x91,64,90, 96,0x81,64,0, 0,0x99,36,100, 96,0x89,36,0 };
        struct song t2;
        CHECK(song_midi_parse(two, sizeof(two), &t2, err, sizeof(err)));
        CHECK(t2.multi && t2.n == 3 && t2.notes[0].prog != t2.notes[1].prog);
        int drums = 0;
        for (int k = 0; k < t2.n; k++)
            drums += t2.notes[k].prog == SONG_DRUMS;
        CHECK(drums == 1);
        song_free(&t2);
    }
    for (size_t cut = 0; cut < sizeof(smf); cut++)          /* cut short anywhere: no harm */
        if (song_midi_parse(smf, cut, &m, err, sizeof(err)))
            song_free(&m);
    {                                               /* a saved place under the display must not stop the others from being carried */
        static struct app t;
        t.win.bw = 1920, t.win.bh = 1000, t.drag = -1;
        t.place[G_MODE] = (struct place){ true, 0, 160, 88 };
        t.place[G_VOICE] = (struct place){ true, 1, 176, 80 };
        struct place np[G_COUNT];
        CHECK(group_rect(&t, G_MODE).x == 160 && group_rect(&t, G_VOICE).x == group_default(&t, G_VOICE).x);
        CHECK(drop(&t, G_HAND, 400, 8, np) && np[G_MODE].set && !np[G_VOICE].set);
    }
    if (!bad)
        printf("mellagui-synth selftest ok\n");
    return bad != 0;
}

int main(int argc, char **argv)
{
    wlwin_hidpi();
    lm_theme_load_env();
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_DFL);
    int win_w = 1180, win_h = 800, song = -1, mode = -1;
    const char *file = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--selftest"))
            return selftest();
        if (!strcmp(argv[i], "--size") && i + 1 < argc && sscanf(argv[i + 1], "%dx%d", &win_w, &win_h) == 2) {
            i++;
        } else if (!strcmp(argv[i], "--song") && i + 1 < argc) {
            song = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--mode") && i + 1 < argc) {
            const char *v = argv[++i];
            mode = !strcmp(v, "listen") ? LESSON_LISTEN : !strcmp(v, "play") ? LESSON_PLAY : LESSON_WAIT;
        } else if (argv[i][0] != '-' && !file) {
            file = argv[i];
        } else {
            fprintf(stderr, "usage: mellagui-synth [--size WxH] [--song N] [--mode listen|wait|play] [FILE.mid] | --selftest\n");
            return 2;
        }
    }
    g_dump = getenv("MELLAGUI_SYNTH_DUMP");
    static struct app a;
    a.volume = 80;
    a.bpm = 100;
    a.acc_bprog = 33;
    a.lab_slot = -1;
    a.w_len = 2;                                    /* quarters */
    a.lab_drag = -1;
    a.patch = soundlab_presets[1];
    a.reverb = true;
    a.base = 48;
    a.hover = a.mouse_note = -1;
    for (int k = 0; k < N_KEYS; k++)
        a.key_note[k] = -1;
    conf_load(&a);
    a.synth = synth_new();
    if (!a.synth || pipe2(a.wake, O_CLOEXEC | O_NONBLOCK) < 0)
        return 1;
    a.font = find_font();
    if (a.inst == SYNTH_SAMPLED && !(a.font && sf2_preset_name(a.font, a.program)))
        a.inst = SYNTH_EPIANO;
    synth_set_font(a.synth, a.font);
    synth_set_program(a.synth, a.program);
    synth_set_patch(a.synth, &a.patch);
    synth_set_instrument(a.synth, a.inst);
    for (int c = 0; c < CATS; c++)
        a.last[c] = NO_VOICE;
    a.cat = voice_cat(cur_voice(&a));
    synth_volume(a.synth, a.volume);
    synth_reverb(a.synth, a.reverb);
    pthread_mutex_init(&a.lock, NULL);
    lesson_init(&a.lesson, song_out, &a);
    if (!score_init(&a.acc_sc))
        return 1;
    if (!score_init(&a.score))
        return 1;
    wlpicker_init(&a.pk, want_midi);
    a.song_no = -1;
    a.song_grab = -1;
    a.seek_grab = -1;
    a.drag = -1;
    wlhelp_init(&a.hlp, HELP, WLHELP_N(HELP));
    a.w_zoom = 2;
    a.t_hover = WR_NONE;
    a.band = true;
    if (getenv("MELLAGUI_SYNTH_WRITER_ROWS"))
        writer_cap(atoi(getenv("MELLAGUI_SYNTH_WRITER_ROWS")));
    a.c_down = -1;
    scan_songs(&a);
    static const struct wlwin_ops ops = { .paint = paint, .pointer = pointer_event, .keyboard = keyboard_event };
    if (wlwin_connect(&a.win, "mellagui-synth", &ops, &a) < 0)
        return 1;
    if (wlwin_open(&a.win, N_("Synth"), "mellagui.synth", win_w, win_h, 920, 590) < 0)
        return 1;
    if (mode >= 0)
        a.lesson.mode = mode;
    if (file)
        load_file(&a, file);
    else if (song >= 0)
        load_builtin(&a, song);
    if (pthread_create(&a.audio, NULL, audio_main, &a) != 0)
        return 1;
    while (a.win.running) {
        pthread_mutex_lock(&a.lock);
        bool moving = a.lesson.running || a.rec;
        pthread_mutex_unlock(&a.lock);
        bool tipping = (a.writing && a.w_hover >= 0) || a.t_hover >= 0;
        int64_t tip_in = tipping ? 600 - (lm_mono_ms() - a.w_hover_ms) : -1;
        if (tipping && tip_in <= 0 && tip_in > -100)    /* the tooltip is due: one more picture (-1 with no tooltip is not "due": that painted the window again and again) */
            a.win.redraw = true;
        if (!wlwin_step_fd(&a.win, moving ? 16 : a.lab ? 40 : tip_in > 0 ? (int)tip_in : -1, a.wake[0]))
            break;
        if (moving || a.lab)                        /* the wave of the Sound Lab lives */
            a.win.redraw = true;
        char drain[64];
        while (read(a.wake[0], drain, sizeof(drain)) > 0)
            a.win.redraw = true;
    }
    __atomic_store_n(&a.quit, true, __ATOMIC_RELAXED);
    pthread_join(a.audio, NULL);
    if (a.writing)
        write_close(&a);                            /* the draft is kept */
    conf_save(&a);
    lesson_free(&a.lesson);
    song_free(&a.song);
    wlpicker_free(&a.pk);
    synth_free(a.synth);
    sf2_close(a.font);
    wlwin_destroy(&a.win);
    return 0;
}
