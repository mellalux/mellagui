/* writer.h - the tools of writing notes, a floating card: it draws them and says which was pressed. */
#ifndef MELLAGUI_WRITER_H
#define MELLAGUI_WRITER_H

#include <stdbool.h>

#include "wlcard.h"
#include "wlsbar.h"

#define WRITER_W 580
#define WRITER_SHOWN 6                  /* the most rows the card shows at once: the staff stays in sight, the bar scrolls the rest */
#define WRITER_ROWS 24                  /* the rows of tools: the card shows as many as the window has room for, and scrolls the rest */

enum { WR_NONE = -1,
       WR_LEN1, WR_LEN2, WR_LEN4, WR_LEN8, WR_LEN16, WR_DOT, WR_NATURAL, WR_SHARP, WR_FLAT, WR_REST, WR_HAND, WR_DELETE, WR_UNDO, WR_REDO, WR_BACK, WR_ON,
       WR_COPY, WR_CUT, WR_PASTE, WR_ALL,
       WR_UP, WR_DOWN, WR_OCTUP, WR_OCTDOWN,
       WR_KEYFLAT, WR_KEYNAME, WR_KEYSHARP, WR_PP, WR_P, WR_MP, WR_MF, WR_F, WR_FF,
       WR_TRIP, WR_STACC, WR_ACCENT, WR_ZOOMOUT, WR_ZOOMIN, WR_XML, WR_VOICE, WR_REC, WR_SNAP, WR_TEXT, WR_LYRICS, WR_CHORDS, WR_NOTEXT, WR_BEGIN, WR_END, WR_PART, WR_SOUNDPREV, WR_SOUND, WR_SOUNDNEXT, WR_VOLM, WR_VOL, WR_VOLP, WR_PANL, WR_PAN, WR_PANR, WR_PCH,
       WR_INSBAR, WR_DELBAR, WR_REPSTART, WR_REPEND, WR_VOLTA1, WR_VOLTA2, WR_CLEARBAR, WR_TRDOWN, WR_TRUP, WR_TROCTDOWN, WR_TROCTUP,
       WR_FERMATA, WR_TRILL, WR_MORDENT, WR_GRACE, WR_TURN, WR_IMORDENT, WR_ITURN, WR_TREM, WR_ARPEGGIO, WR_GLISS, WR_SLUR, WR_CRESC, WR_DIM,
       WR_SEGNO, WR_CODA, WR_TOCODA, WR_FINE, WR_DC, WR_DS, WR_RIT, WR_ACCEL,
       WR_CROOT, WR_CQUAL, WR_CINV, WR_CADD, WR_CTYPED, WR_APAT, WR_ABASS, WR_AFILL, WR_DSTYLE, WR_DFILL,
       WR_METER, WR_SLOWER, WR_FASTER, WR_PLAY, WR_HERE, WR_STOP, WR_NEW, WR_FROM, WR_SAVE, WR_NAME, WR_CLOSE,
       WR_PK0, WR_PKBACK = WR_PK0 + 128, WR_PKPREV, WR_PKNEXT, WR_PKALL, WR_COUNT };   /* (the sound chooser: up to 128 choices, a way back, and pages when they do not fit) */

struct writer_view {                    /* what the card shows */
    int len, dot, accidental, hand, meter_num, meter_den, bpm, notes, bar;    /* the time signature, tempo and number of the bar at the blue line */
    int key, vel;                       /* the key signature (sharps +, flats -) and how hard new notes are struck */
    int art, zoom, voice;               /* SCORE_* flags of the notes written now, the staff's zoom in percent, the voice (0 / 1) they are in */
    int rec;                            /* 0: not recording, 1: the count-in, 2: recording */
    int part;                           /* the part the notes are written in now (0 ..), its sound's name and colour */
    const char *sound;
    uint32_t part_colour;
    const char *snap;                   /* the grid a recording is rounded to */
    const char *text;                   /* the field of words and chords, and whether it is being typed in */
    bool texting;
    bool playing, naming;
    const char *name, *msg;
    int vol, pan;                       /* the part's loudness (per cent) and place (-100 .. 100) */
    bool change;                        /* the blue line is on a change of the part's sound */
    const char *c_root, *c_qual, *c_inv, *c_pat, *c_bass, *c_drum;      /* the chord and backing buttons' words */
};

void writer_paint(struct wlwin *w, const struct wlcard *c, const struct writer_view *v, int hover, bool tip);   /* tip: the hovered button's tooltip is shown */
const char *writer_tip(int id);                    /* what a button does, one line (NULL: none) */
int writer_at(const struct wlcard *c, int x, int y);                /* WR_* or WR_NONE */
void writer_place(const struct wlcard *c, int id, int *x, int *y);  /* a control's middle, for tests */
void writer_text_box(const struct wlcard *c, int *x, int *y, int *w);
/* The sound chooser: instead of the rows the card shows `n` choices (mode 1: sound groups, six to a line; mode 2: the sounds of a group, two to a line) under a title and a BACK
 * button; `cur` is the one lit. Mode 0 = the rows. Set before painting or finding a control, like writer_scroll. */
void writer_pick(int mode, const char *title, const char *const *labels, int n, int cur);
void writer_pick_all(bool on);                                      /* the chooser's ALL PARTS switch as it is shown */
void writer_pick_page(int step);
int writer_pick_top(void);                                          /* the chooser's first line of choices shown, and a new one (for its scroll bar: `writer_bar` is the chooser's while it is open) */
void writer_pick_scroll(int top);                                    /* the chooser's next (+1) or previous (-1) page of choices */
void writer_scroll(int scroll, int vis);                            /* the first row shown and how many show: set before painting or finding a control */
void writer_cap(int rows);                                          /* the most rows shown at once (WRITER_SHOWN at first; the tests show all) */
int writer_vis(int avail);                                          /* how many rows fit in a card of at most `avail` pixels */
int writer_card_h(int vis);
int writer_row_pitch(void);                                         /* how tall a row is: the card grows by this when pulled one row taller */
bool writer_grip_at(const struct wlcard *c, int x, int y);          /* the grip on the lower edge that makes the card taller or shorter */
struct wlsbar writer_bar(const struct wlcard *c);                   /* the scroll bar, in rows */
void writer_name_box(const struct wlcard *c, int *x, int *y, int *w);

#endif
