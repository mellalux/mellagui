/* writer.c - see writer.h. */
#include <string.h>
#include "writer.h"
#include "score.h"

#include <stdio.h>

#include "theme.h"
#include "wlsbar.h"
#include "wltext.h"
#include "../src/lang.h"

/* Where the controls are. y: the design row of a tool (38 + 25 * its row, as the rows were when they all showed); TOP (the transport row, always there) or
 * FOOT (Close). The rows scroll: g_scroll of them are above the card's body, g_vis show. */
#define TOP (-1)
#define FOOT (-2)
#define HID (-3)
static const struct { int x, y, w; const char *label; } box[WR_COUNT] = {
    /* the transport (begin, back, PLAY, REC, on, end, SNAP) is in the main window, under the display: not on the card */
    [WR_BEGIN] = { 0, HID, 0, "" }, [WR_BACK] = { 0, HID, 0, "" }, [WR_PLAY] = { 0, HID, 0, "" }, [WR_REC] = { 0, HID, 0, "" },
    [WR_ON] = { 0, HID, 0, "" }, [WR_END] = { 0, HID, 0, "" }, [WR_SNAP] = { 0, HID, 0, "" },
    [WR_HERE] = { 0, HID, 0, "" }, [WR_STOP] = { 0, HID, 0, "" },
    [WR_LEN1] = { 84, 38, 52, "1" }, [WR_LEN2] = { 140, 38, 52, "1/2" }, [WR_LEN4] = { 196, 38, 52, "1/4" }, [WR_LEN8] = { 252, 38, 52, "1/8" },
    [WR_LEN16] = { 308, 38, 52, "1/16" }, [WR_DOT] = { 368, 38, 52, N_("DOT") }, [WR_TRIP] = { 424, 38, 56, N_("TRIPLET") }, [WR_REST] = { 484, 38, 60, N_("REST") },
    [WR_NATURAL] = { 84, 63, 80, N_("NATURAL") }, [WR_SHARP] = { 168, 63, 80, N_("SHARP") }, [WR_FLAT] = { 252, 63, 80, N_("FLAT") }, [WR_HAND] = { 368, 63, 112, "" }, [WR_VOICE] = { 484, 63, 60, "" },
    [WR_DELETE] = { 84, 138, 80, N_("DELETE") }, [WR_UNDO] = { 168, 138, 80, N_("UNDO") }, [WR_REDO] = { 252, 138, 80, N_("REDO") },
    [WR_COPY] = { 84, 163, 80, N_("COPY") }, [WR_CUT] = { 168, 163, 80, N_("CUT") }, [WR_PASTE] = { 252, 163, 80, N_("PASTE") }, [WR_ALL] = { 336, 163, 80, N_("ALL") },
    [WR_UP] = { 84, 188, 80, N_("SEMI UP") }, [WR_DOWN] = { 168, 188, 80, N_("SEMI DOWN") }, [WR_OCTUP] = { 252, 188, 80, N_("OCT UP") }, [WR_OCTDOWN] = { 336, 188, 80, N_("OCT DOWN") },
    [WR_KEYFLAT] = { 84, 213, 44, "-" }, [WR_KEYNAME] = { 132, 213, 232, "" }, [WR_KEYSHARP] = { 368, 213, 44, "+" },
    [WR_PP] = { 84, 238, 56, "pp" }, [WR_P] = { 144, 238, 56, "p" }, [WR_MP] = { 204, 238, 56, "mp" }, [WR_MF] = { 264, 238, 56, "mf" },
    [WR_F] = { 324, 238, 56, "f" }, [WR_FF] = { 384, 238, 56, "ff" },
    [WR_STACC] = { 84, 263, 96, N_("STACCATO") }, [WR_ACCENT] = { 184, 263, 80, N_("ACCENT") }, [WR_ZOOMOUT] = { 350, 263, 44, "-" }, [WR_ZOOMIN] = { 456, 263, 44, "+" },
    [WR_METER] = { 84, 288, 80, "" }, [WR_SLOWER] = { 252, 288, 44, "-" }, [WR_FASTER] = { 388, 288, 44, "+" },
    [WR_INSBAR] = { 84, 313, 80, N_("ADD BAR") }, [WR_DELBAR] = { 168, 313, 80, N_("CUT BAR") }, [WR_REPSTART] = { 252, 313, 44, "|:" }, [WR_REPEND] = { 300, 313, 44, ":|" },
    [WR_VOLTA1] = { 348, 313, 44, "1." }, [WR_VOLTA2] = { 396, 313, 44, "2." }, [WR_CLEARBAR] = { 444, 313, 100, N_("CLEAR SIGNS") },
    [WR_SEGNO] = { 84, 338, 72, N_("SEGNO") }, [WR_CODA] = { 160, 338, 60, N_("CODA") }, [WR_TOCODA] = { 224, 338, 84, N_("TO CODA") }, [WR_FINE] = { 312, 338, 60, N_("FINE") },
    [WR_DC] = { 376, 338, 52, N_("D.C.") }, [WR_DS] = { 432, 338, 52, N_("D.S.") },
    [WR_RIT] = { 84, 363, 80, N_("RIT.") }, [WR_ACCEL] = { 168, 363, 80, N_("ACCEL.") },
    [WR_FERMATA] = { 84, 388, 88, N_("FERMATA") }, [WR_TRILL] = { 176, 388, 60, N_("TRILL") }, [WR_MORDENT] = { 240, 388, 88, N_("MORDENT") }, [WR_GRACE] = { 332, 388, 72, N_("GRACE") }, [WR_TURN] = { 408, 388, 64, N_("TURN") },
    [WR_IMORDENT] = { 84, 413, 100, N_("INV. MORDENT") }, [WR_ITURN] = { 188, 413, 88, N_("INV. TURN") }, [WR_TREM] = { 280, 413, 84, N_("TREMOLO") }, [WR_ARPEGGIO] = { 368, 413, 96, N_("ARPEGGIO") }, [WR_GLISS] = { 468, 413, 76, N_("GLISS.") },
    [WR_SLUR] = { 84, 438, 72, N_("SLUR") }, [WR_CRESC] = { 160, 438, 80, N_("CRESC. <") }, [WR_DIM] = { 244, 438, 80, N_("DIM. >") },
    [WR_CROOT] = { 84, 488, 76, "" }, [WR_CQUAL] = { 164, 488, 88, "" }, [WR_CINV] = { 256, 488, 76, "" }, [WR_CADD] = { 336, 488, 100, N_("ADD CHORD") }, [WR_CTYPED] = { 440, 488, 104, N_("FROM TEXT") },
    [WR_APAT] = { 84, 513, 150, "" }, [WR_ABASS] = { 238, 513, 150, "" }, [WR_AFILL] = { 392, 513, 152, N_("FILL FROM CHORDS") },
    [WR_DSTYLE] = { 84, 538, 190, "" }, [WR_DFILL] = { 278, 538, 150, N_("FILL DRUMS") },
    [WR_TRDOWN] = { 84, 463, 100, N_("ALL SEMI -") }, [WR_TRUP] = { 188, 463, 100, N_("ALL SEMI +") }, [WR_TROCTDOWN] = { 292, 463, 100, N_("ALL OCT -") }, [WR_TROCTUP] = { 396, 463, 100, N_("ALL OCT +") },
    [WR_NEW] = { 84, 563, 112, N_("NEW") }, [WR_FROM] = { 200, 563, 196, N_("EDIT CURRENT SONG") },
    [WR_TEXT] = { 84, 588, 220, "" }, [WR_LYRICS] = { 308, 588, 72, N_("LYRICS") }, [WR_CHORDS] = { 384, 588, 72, N_("CHORDS") }, [WR_NOTEXT] = { 460, 588, 84, N_("NO TEXT") },
    [WR_NAME] = { 84, 613, 312, "" }, [WR_SAVE] = { 400, 613, 70, N_("SAVE") }, [WR_XML] = { 474, 613, 70, "XML" },
    [WR_PART] = { 84, 88, 84, "" }, [WR_SOUNDPREV] = { 172, 88, 44, "<" }, [WR_SOUND] = { 220, 88, 264, "" }, [WR_SOUNDNEXT] = { 488, 88, 44, ">" },
    [WR_VOLM] = { 84, 113, 36, "-" }, [WR_VOL] = { 124, 113, 84, "" }, [WR_VOLP] = { 212, 113, 36, "+" },
    [WR_PANL] = { 260, 113, 36, "<" }, [WR_PAN] = { 300, 113, 84, "" }, [WR_PANR] = { 388, 113, 36, ">" }, [WR_PCH] = { 436, 113, 108, N_("SOUND CHANGE") },
    [WR_CLOSE] = { 0, FOOT, 88, N_("Close") },
};
#define ROW_H 22
#define BODY_Y 38                       /* where the first row is, in the card */
#define ROW_PITCH 25
#define FOOT_H 38

static int g_scroll, g_vis = WRITER_ROWS;

void writer_scroll(int scroll, int vis)
{
    g_vis = vis < 1 ? 1 : vis > WRITER_ROWS ? WRITER_ROWS : vis;
    g_scroll = scroll < 0 ? 0 : scroll > WRITER_ROWS - g_vis ? WRITER_ROWS - g_vis : scroll;
}

static int g_cap = WRITER_SHOWN;

void writer_cap(int rows) { g_cap = rows < 3 ? 3 : rows > WRITER_ROWS ? WRITER_ROWS : rows; }

int writer_vis(int avail)
{
    int v = (avail - BODY_Y - FOOT_H) / ROW_PITCH;
    return v < 3 ? 3 : v > g_cap ? g_cap : v;
}

int writer_row_pitch(void) { return ROW_PITCH; }

bool writer_grip_at(const struct wlcard *c, int x, int y) { return x >= c->x + 8 && x < c->x + c->w - 8 && y >= c->y + c->h - 8 && y < c->y + c->h; }

int writer_card_h(int vis) { return BODY_Y + vis * ROW_PITCH + FOOT_H; }

static int g_pick, g_pick_n, g_pick_cur, g_pick_top, g_pick_cap, g_pick_cols, g_pick_rows;   /* g_pick_top: the first line of choices shown */
static bool pick_box(const struct wlcard *c, int i, int *x, int *y, int *w);

struct wlsbar writer_bar(const struct wlcard *c)
{
    if (g_pick) {                                               /* the sound chooser's choices scroll a line at a time */
        int bx, by, bw;
        pick_box(c, -2, &bx, &by, &bw);                         /* (sets the layout) */
        int lines = (g_pick_n + g_pick_cols - 1) / g_pick_cols;
        return (struct wlsbar){ c->x + c->w - wlsbar_w() - 4, c->y + BODY_Y + ROW_PITCH, wlsbar_w(), g_pick_rows * ROW_PITCH - 3, lines, g_pick_rows, g_pick_top };
    }
    return (struct wlsbar){ c->x + c->w - wlsbar_w() - 4, c->y + BODY_Y, wlsbar_w(), g_vis * ROW_PITCH - 3, WRITER_ROWS, g_vis, g_scroll };
}

/* the row of a tool on the card as it is scrolled (-1: above, WRITER_ROWS: below) */
static int row_y(const struct wlcard *c, int row) { return c->y + BODY_Y + (row - g_scroll) * ROW_PITCH; }

/* where a control is drawn; false when it is not on the card now (scrolled away, or never shown) */
static bool box_at(const struct wlcard *c, int i, int *x, int *y, bool strict)
{
    if (!box[i].label || (box[i].y == HID))
        return false;
    *x = c->x + box[i].x;
    if (box[i].y == TOP) {
        *y = c->y + 38;
    } else if (box[i].y == FOOT) {
        *x = c->x + c->w - 104;
        *y = c->y + c->h - 30;
    } else {
        int row = (box[i].y - 38) / ROW_PITCH;
        *y = row_y(c, row);
        if (strict && (row < g_scroll || row >= g_scroll + g_vis))
            return false;
    }
    return true;
}

static const char *const *g_pick_labels;
static const char *g_pick_title;

void writer_pick(int mode, const char *title, const char *const *labels, int n, int cur)
{
    n = n > 128 ? 128 : n;
    if (mode != g_pick || n != g_pick_n || labels != g_pick_labels || title != g_pick_title)
        g_pick_top = 0;                                         /* (a new list starts at its first line) */
    g_pick = mode, g_pick_title = title, g_pick_labels = labels, g_pick_n = n, g_pick_cur = cur;
}

int writer_pick_top(void) { return g_pick_top; }

void writer_pick_scroll(int top)
{
    int lines = g_pick_cols > 0 ? (g_pick_n + g_pick_cols - 1) / g_pick_cols : 1, max = lines - g_pick_rows;
    g_pick_top = top < 0 ? 0 : top > max ? (max > 0 ? max : 0) : top;
}

void writer_pick_page(int step) { writer_pick_scroll(g_pick_top + step * (g_pick_rows > 0 ? g_pick_rows : 1)); }

/* where choice `i` of the sound chooser is (i = -1: the BACK button); false when it does not fit the card */
static bool g_pick_all;                                         /* the choice goes to all the parts */

void writer_pick_all(bool on) { g_pick_all = on; }

static bool pick_box(const struct wlcard *c, int i, int *x, int *y, int *w)
{
    if (i == -4) {                                              /* ALL PARTS, left of the page buttons */
        *x = c->x + c->w - 16 - 90 - 4 - 60 - 4 - 4 - 110, *y = c->y + BODY_Y, *w = 110;
        return true;
    }
    if (i == -1) {
        *x = c->x + c->w - 16 - 90, *y = c->y + BODY_Y, *w = 90;
        return true;
    }
    int cols = g_pick == 1 ? 6 : g_pick_n > 8 ? 4 : g_vis >= 5 ? 2 : 4;
    int rows = 0;                                               /* the rows that fit under the title */
    while (c->y + BODY_Y + (1 + rows) * ROW_PITCH + ROW_H <= c->y + c->h - FOOT_H + 6)
        rows++;
    rows = rows < 1 ? 1 : rows;
    bool bar = (g_pick_n + cols - 1) / cols > rows;             /* more lines than fit: a scroll bar on the right takes some room */
    int cw = (c->w - 32 - (bar ? wlsbar_w() + 4 : 0) - (cols - 1) * 4) / cols;
    g_pick_cap = rows * cols, g_pick_cols = cols, g_pick_rows = rows;
    if (g_pick_top > 0 && !bar)
        g_pick_top = 0;
    if (i == -2 || i == -3) {                                   /* the page buttons, left of BACK */
        *w = 30;
        *x = c->x + c->w - 16 - 90 - 4 - 30 * (i == -2 ? 1 : 2) - 4 * (i == -2 ? 0 : 1);
        *y = c->y + BODY_Y;
        return g_pick_n > g_pick_cap;
    }
    int j = i - g_pick_top * cols;
    if (j < 0 || j >= g_pick_cap)
        return false;
    *x = c->x + 16 + (j % cols) * (cw + 4);
    *y = c->y + BODY_Y + (1 + j / cols) * ROW_PITCH;
    *w = cw;
    return *y + ROW_H <= c->y + c->h - FOOT_H + 6;
}

static void pick_paint(struct wlwin *w, const struct wlcard *c, int hover)
{
    char title[96];
    snprintf(title, sizeof(title), g_pick == 1 ? "%s" : tr("Sound: %s"), g_pick_title ? g_pick_title : "");
    wlwin_text_sized(w, c->x + 16, c->y + BODY_Y + 5, title, 0.9, true, lm_theme.text_soft, c->w - 310);
    int x, y, bw;
    pick_box(c, -1, &x, &y, &bw);
    wlwin_round_fill(w, x, y, bw, ROW_H, 6, hover == WR_PKBACK ? lm_theme.button_hover : lm_theme.field);
    const char *back = g_pick == 1 ? N_("CANCEL") : N_("BACK");
    wlwin_text_sized(w, x + (bw - wlwin_text_sized_w(w, back, 0.8, false)) / 2, y + ROW_H / 2 - 7, back, 0.8, false, lm_theme.text_soft, bw);
    pick_box(c, -4, &x, &y, &bw);                               /* ALL PARTS: the choice is given to every part of the piece */
    wlwin_round_fill(w, x, y, bw, ROW_H, 6, g_pick_all ? lm_theme.btn_blue : hover == WR_PKALL ? lm_theme.button_hover : lm_theme.field);
    wlwin_text_sized(w, x + (bw - wlwin_text_sized_w(w, tr("ALL PARTS"), 0.8, false)) / 2, y + ROW_H / 2 - 7, tr("ALL PARTS"), 0.8, false, g_pick_all ? 0xffffffu : lm_theme.text_soft, bw);
    for (int k = -3; k <= -2; k++)                              /* pages: < and > */
        if (pick_box(c, k, &x, &y, &bw)) {
            int id = k == -2 ? WR_PKNEXT : WR_PKPREV;
            wlwin_round_fill(w, x, y, bw, ROW_H, 6, hover == id ? lm_theme.button_hover : lm_theme.field);
            wlwin_text_sized(w, x + (bw - wlwin_text_sized_w(w, k == -2 ? ">" : "<", 0.8, false)) / 2, y + ROW_H / 2 - 7, k == -2 ? ">" : "<", 0.8, false, lm_theme.text_soft, bw);
        }
    for (int i = 0; i < g_pick_n; i++) {
        if (!pick_box(c, i, &x, &y, &bw))
            continue;
        bool on = i == g_pick_cur;
        wlwin_round_fill(w, x, y, bw, ROW_H, 6, on ? lm_theme.btn_blue : hover == WR_PK0 + i ? lm_theme.button_hover : lm_theme.field);
        const char *s = tr(g_pick_labels[i]);
        int tw = wlwin_text_sized_w(w, s, 0.8, false);
        wlwin_text_sized(w, x + (tw < bw - 8 ? (bw - tw) / 2 : 4), y + ROW_H / 2 - 7, s, 0.8, false, on ? lm_theme.text_bright : lm_theme.text_soft, bw - 6);
    }
    struct wlsbar sb = writer_bar(c);
    if (wlsbar_on(&sb))
        wlsbar_paint(w, &sb, false);
}

int writer_at(const struct wlcard *c, int x, int y)
{
    if (g_pick) {
        int bx, by, bw;
        pick_box(c, -1, &bx, &by, &bw);
        if (x >= bx && x < bx + bw && y >= by && y < by + ROW_H)
            return WR_PKBACK;
        if (pick_box(c, -4, &bx, &by, &bw) && x >= bx && x < bx + bw && y >= by && y < by + ROW_H)
            return WR_PKALL;
        for (int k = -3; k <= -2; k++)
            if (pick_box(c, k, &bx, &by, &bw) && x >= bx && x < bx + bw && y >= by && y < by + ROW_H)
                return k == -2 ? WR_PKNEXT : WR_PKPREV;
        for (int i = 0; i < g_pick_n; i++)
            if (pick_box(c, i, &bx, &by, &bw) && x >= bx && x < bx + bw && y >= by && y < by + ROW_H)
                return WR_PK0 + i;
        if (box_at(c, WR_CLOSE, &bx, &by, true) && x >= bx && x < bx + box[WR_CLOSE].w && y >= by && y < by + ROW_H)
            return WR_CLOSE;
        return WR_NONE;
    }
    for (int i = 0; i < WR_COUNT; i++) {
        int bx, by;
        if (box_at(c, i, &bx, &by, true) && x >= bx && x < bx + box[i].w && y >= by && y < by + ROW_H)
            return i;
    }
    return WR_NONE;
}

void writer_place(const struct wlcard *c, int id, int *x, int *y)
{
    int bx = 0, by = 0;
    if (id >= WR_PK0 && id <= WR_PKALL) {
        int bw = 0;
        pick_box(c, id == WR_PKBACK ? -1 : id == WR_PKNEXT ? -2 : id == WR_PKPREV ? -3 : id == WR_PKALL ? -4 : id - WR_PK0, &bx, &by, &bw);
        *x = bx + bw / 2;
        *y = by + 11;
        return;
    }
    box_at(c, id, &bx, &by, false);
    *x = bx + box[id].w / 2;
    *y = by + 11;
}

void writer_text_box(const struct wlcard *c, int *x, int *y, int *w)
{
    int bx = 0, by = 0;
    box_at(c, WR_TEXT, &bx, &by, false);
    *x = bx + 8;
    *y = by + 5;
    *w = box[WR_TEXT].w - 16;
}

void writer_name_box(const struct wlcard *c, int *x, int *y, int *w)
{
    int bx = 0, by = 0;
    box_at(c, WR_NAME, &bx, &by, false);
    *x = bx + 8;
    *y = by + 5;
    *w = box[WR_NAME].w - 16;
}

static void pill(struct wlwin *w, const struct wlcard *c, int i, const char *s, bool on, bool hot)
{
    int x, y, bw = box[i].w, h = ROW_H;
    if (!box_at(c, i, &x, &y, true))
        return;
    wlwin_round_fill(w, x, y, bw, h, 6, on ? lm_theme.btn_blue : hot ? lm_theme.button_hover : lm_theme.field);
    uint32_t ink = on ? lm_theme.text_bright : lm_theme.text_soft;
    if (s[0] && !s[1] && (s[0] == '<' || s[0] == '>' || s[0] == '-' || s[0] == '+')) {      /* drawn, not typed */
        int cx = x + bw / 2, cy = y + h / 2;
        if (s[0] == '<' || s[0] == '>')
            for (int k = 0; k < 10; k++) {
                int half = k * 6 / 9;
                wlwin_fill(w, s[0] == '<' ? cx - 5 + k : cx + 4 - k, cy - half, 1, 2 * half + 1, ink);
            }
        else {
            wlwin_round_fill(w, cx - 6, cy - 1, 12, 2, 1, ink);
            if (s[0] == '+')
                wlwin_round_fill(w, cx - 1, cy - 6, 2, 12, 1, ink);
        }
        return;
    }
    if ((s[0] == '|' && s[1] == '<') || (s[0] == '>' && s[1] == '|')) {                       /* to the beginning, to the end */
        int cx = x + bw / 2, cy = y + h / 2, dir = s[0] == '|' ? -1 : 1;
        wlwin_fill(w, dir < 0 ? cx - 7 : cx + 6, cy - 6, 2, 13, ink);
        for (int k = 0; k < 10; k++) {
            int half = k * 6 / 9;
            wlwin_fill(w, dir < 0 ? cx - 4 + k : cx + 4 - k, cy - half, 1, 2 * half + 1, ink);
        }
        return;
    }
    s = tr(s);
    int tw = wlwin_text_sized_w(w, s, 0.8, false);
    wlwin_text_sized(w, x + (bw - tw) / 2, y + h / 2 - 7, s, 0.8, false, ink, bw);
}

const char *writer_tip(int id)
{
    static const char *const tips[WR_COUNT] = {
        [WR_LEN1] = N_("Whole note (4 beats)"), [WR_LEN2] = N_("Half note"), [WR_LEN4] = N_("Quarter note"), [WR_LEN8] = N_("Eighth note"), [WR_LEN16] = N_("Sixteenth note"),
        [WR_DOT] = N_("Dotted: half as long again"), [WR_TRIP] = N_("Triplet: three notes in the time of two"), [WR_REST] = N_("Write a rest instead of a note"),
        [WR_NATURAL] = N_("No sign (follows the key); press again for an explicit natural"), [WR_SHARP] = N_("The next notes are sharp"), [WR_FLAT] = N_("The next notes are flat"),
        [WR_HAND] = N_("Which hand writes: by the pitch, right or left"),
        [WR_VOICE] = N_("Voice 1 (stems up) or 2 (stems down) of the hand: for two parts in one hand"),
        [WR_DELETE] = N_("Delete the selected notes"), [WR_UNDO] = N_("Undo (Ctrl+Z)"), [WR_REDO] = N_("Redo (Ctrl+Y)"), [WR_BACK] = N_("The blue line one step back (Left)"), [WR_ON] = N_("The blue line one step on (Right)"),
        [WR_COPY] = N_("Copy the selection (Ctrl+C)"), [WR_CUT] = N_("Cut the selection (Ctrl+X)"), [WR_PASTE] = N_("Paste at the cursor (Ctrl+V)"), [WR_ALL] = N_("Select every note (Ctrl+A)"),
        [WR_UP] = N_("Selected notes a semitone up (Up)"), [WR_DOWN] = N_("Selected notes a semitone down (Down)"), [WR_OCTUP] = N_("Selected notes an octave up (Ctrl+Up)"), [WR_OCTDOWN] = N_("Selected notes an octave down (Ctrl+Down)"),
        [WR_KEYFLAT] = N_("Key signature: one more flat"), [WR_KEYNAME] = N_("The key signature"), [WR_KEYSHARP] = N_("Key signature: one more sharp"),
        [WR_PP] = N_("Very soft"), [WR_P] = N_("Soft"), [WR_MP] = N_("Medium soft"), [WR_MF] = N_("Medium loud"), [WR_F] = N_("Loud"), [WR_FF] = N_("Very loud"),
        [WR_STACC] = N_("Staccato: short and detached"), [WR_ACCENT] = N_("Accent: stressed, struck harder"), [WR_ZOOMOUT] = N_("Narrower staff (Ctrl + wheel)"), [WR_ZOOMIN] = N_("Wider staff (Ctrl + wheel)"),
        [WR_METER] = N_("Time signature from the bar of the blue line on: press to change"), [WR_SLOWER] = N_("Slower from the bar of the blue line on"), [WR_FASTER] = N_("Faster from the bar of the blue line on"),
        [WR_INSBAR] = N_("Add an empty bar at the blue line: everything after it moves on"), [WR_DELBAR] = N_("Cut out the bar of the blue line: what is after it moves back"),
        [WR_REPSTART] = N_("Repeat sign: the repeated part starts at this bar"), [WR_REPEND] = N_("Repeat sign: the part is played again from the start sign, at the end of this bar"),
        [WR_VOLTA1] = N_("First ending: played the first time only (the repeat sign closes it)"), [WR_VOLTA2] = N_("Second ending: played after the repeat"),
        [WR_FERMATA] = N_("Fermata: a hold sign over the note, it sounds half as long again (for the notes written next, and the selected ones)"),
        [WR_TRILL] = N_("Trill: the note alternates with the one above (plays quick notes)"), [WR_MORDENT] = N_("Mordent: the note, the one below, and the note again"),
        [WR_PKALL] = N_("Give the sound you choose to all the parts of the piece, not only to the one that is chosen"),
        [WR_TURN] = N_("Turn: the note above, the note, the one below and the note again (plays quick notes)"),
        [WR_IMORDENT] = N_("Inverted mordent: the note, the one above, and the note again"), [WR_ITURN] = N_("Inverted turn: the note below, the note, the one above and the note again (plays quick notes)"),
        [WR_TREM] = N_("Tremolo: the note struck again and again, thirty-seconds (three slashes over it)"),
        [WR_GLISS] = N_("Glissando: from the note a quick run, a semitone at a time, to the next note of the part and hand (a line between the two heads)"),
        [WR_ARPEGGIO] = N_("Arpeggio: the notes of a chord with it are struck one after the other, the lowest first (a wavy line)"),
        [WR_GRACE] = N_("Grace note: a small note before the beat that takes no time of its own (the blue line does not move on)"),
        [WR_SLUR] = N_("Slur: a curve over the selected notes (again over the same notes: away; nothing selected: takes away the one at the blue line)"),
        [WR_CRESC] = N_("Crescendo: a hairpin over the selected notes, they get louder"), [WR_DIM] = N_("Diminuendo: a hairpin over the selected notes, they get softer"),
        [WR_SEGNO] = N_("The sign D.S. goes back to, at the start of this bar"), [WR_CODA] = N_("The coda: where the piece goes on after D.C. or D.S. and TO CODA, at the start of this bar"),
        [WR_TOCODA] = N_("At the end of this bar, the second time through (after D.C. / D.S.), jump to the coda"), [WR_FINE] = N_("The end of the piece after D.C. / D.S., at the end of this bar"),
        [WR_DC] = N_("Da capo: at the end of this bar go back to the start, once"), [WR_DS] = N_("Dal segno: at the end of this bar go back to the segno, once"),
        [WR_RIT] = N_("Slow down from this bar over two bars (the tempo at the end is a quarter lower: change it with - and +)"), [WR_ACCEL] = N_("Speed up from this bar over two bars (a third faster at the end)"),
        [WR_CLEARBAR] = N_("Take away the repeat signs and the changes of time signature and tempo at this bar"),
        [WR_TRDOWN] = N_("The whole piece a semitone down"), [WR_TRUP] = N_("The whole piece a semitone up"), [WR_TROCTDOWN] = N_("The whole piece an octave down"), [WR_TROCTUP] = N_("The whole piece an octave up"),
        [WR_REC] = N_("Record what you play: a bar of clicks, then the notes go on the staff at the blue line"),
        [WR_SNAP] = N_("The grid a recording is rounded to: 1/4, 1/8, 1/16 or 1/8 triplets (1/8T)"),
        [WR_PLAY] = N_("Play from the blue line (Enter); again: stop"), [WR_BEGIN] = N_("The blue line to the beginning (Home)"), [WR_END] = N_("The blue line to the end of the piece (End)"),
        [WR_CROOT] = N_("The root of the chord to write: press for the next note (C, C#, D ...)"), [WR_CQUAL] = N_("The kind of the chord: major, minor, 7, maj7, min7, dim, aug, sus2, sus4"),
        [WR_CINV] = N_("Which inversion: 0 the root lowest, 1 and 2 turn the lowest notes up an octave"),
        [WR_CADD] = N_("Write the chord at the blue line (the length chosen above, the middle octave): the blue line goes on"),
        [WR_CTYPED] = N_("Write the chord named first in the TEXT field (C, Am, F#m7, Bbmaj7, Dsus4, G/B ...)"),
        [WR_APAT] = N_("The pattern of the left hand: block, beats, Alberti, arpeggio, oom-pah (press for the next)"),
        [WR_ABASS] = N_("The bass line: none, the root, root and fifth, octaves, walking (it goes in the next part, a bass sound when that has none)"),
        [WR_AFILL] = N_("Make the backing of the chord names over the bars (the TEXT field and CHORDS) in this part, and the bass in the next one; selected bars only when there is a selection"),
        [WR_DSTYLE] = N_("The drum pattern: rock, disco, waltz, bossa nova, shuffle, ballad (press for the next)"),
        [WR_DFILL] = N_("Write the drum pattern over all the bars of the piece (or the selected bars): in the part that has a drum kit, or in the third part from this one, which gets the drum kit"),
        [WR_NEW] = N_("Start an empty piece"), [WR_FROM] = N_("Take the song being learned for editing"),
        [WR_TEXT] = N_("Type words (a space between them; a dash for a syllable that goes on; _ skips a note) or chord names (one to a bar)"),
        [WR_LYRICS] = N_("The words go under the notes, one to each place a note starts, from the blue line"),
        [WR_CHORDS] = N_("The chord names go over the bars, one to a bar, from the bar of the blue line"),
        [WR_NOTEXT] = N_("Take away the words and chords of the selection (all of them if nothing is selected)"),
        [WR_PART] = N_("The part the notes are written in: each part has its own sound and colour (press for the next). With notes selected they move to it"), [WR_SOUNDPREV] = N_("The previous sound for this part"), [WR_SOUNDNEXT] = N_("The next sound for this part"),
        [WR_VOLM] = N_("The part's volume down"), [WR_VOLP] = N_("The part's volume up"), [WR_VOL] = N_("How loud this part is next to the others (press for full)"),
        [WR_PANL] = N_("Move the part to the left speaker"), [WR_PANR] = N_("Move the part to the right speaker"), [WR_PAN] = N_("Where the part is between the speakers (press for the centre)"),
        [WR_PCH] = N_("Change the sound of this part from the blue line on (it goes on until the next change); press again to take the change away. While the line is on a change, the sound arrows change it"), [WR_SOUND] = N_("The sound of this part: the one chosen on the keyboard, or one of General MIDI (needs a SoundFont to be heard)"),
        [WR_NAME] = N_("The piece's name"), [WR_SAVE] = N_("Save as a MIDI file (Ctrl+S)"), [WR_XML] = N_("Export as MusicXML for notation programs"), [WR_CLOSE] = N_("Close this card"),
    };
    return id >= 0 && id < WR_COUNT ? tips[id] : NULL;
}

void writer_paint(struct wlwin *w, const struct wlcard *c, const struct writer_view *v, int hover, bool tip)
{
    wlwin_round_fill(w, c->x + c->w / 2 - 24, c->y + c->h - 6, 48, 3, 1, lm_theme.text_dim);          /* the grip of the lower edge */
    if (g_pick) {                                               /* the sound chooser in place of the rows */
        pick_paint(w, c, hover);
        int fx, fy;
        if (box_at(c, WR_CLOSE, &fx, &fy, true))
            pill(w, c, WR_CLOSE, box[WR_CLOSE].label, false, hover == WR_CLOSE);
        wlwin_text_sized(w, c->x + 16, c->y + c->h - 26, tr("Choose a group, then a sound. Esc goes back."), 0.8, false, lm_theme.text_dim, 430);
        return;
    }
    static const char *const rows[WRITER_ROWS] = { N_("LENGTH"), N_("PITCH"), N_("PART"), N_("MIX"), N_("EDIT"), N_("SELECT"), N_("MOVE"), N_("KEY"), N_("DYNAMICS"), N_("MARKS"), N_("METER"), N_("BARS"), N_("JUMPS"), N_("TEMPO"), N_("SYMBOLS"), N_("MORE"), N_("SPANS"), N_("TRANSPOSE"), N_("CHORD"), N_("BACKING"), N_("DRUMS"), N_("PIECE"), N_("TEXT"), N_("NAME") };
    for (int i = g_scroll; i < g_scroll + g_vis; i++)
        wlwin_text_sized(w, c->x + 16, row_y(c, i) + 5, tr(rows[i]), 0.8, false, lm_theme.text_dim, 70);
    static const char *const hands[4] = { N_("HAND: AUTO"), N_("HAND: RIGHT"), N_("HAND: LEFT"), N_("PEDAL STAFF") };
    char meter[12], s[64], snap[24], partname[16], voicename[12], volname[16], panname[16];
    snprintf(volname, sizeof(volname), tr("VOLUME %d"), v->vol);
    if (v->pan)
        snprintf(panname, sizeof(panname), tr("PAN %c%d"), v->pan < 0 ? 'L' : 'R', v->pan < 0 ? -v->pan : v->pan);
    else
        snprintf(panname, sizeof(panname), tr("PAN CENTRE"));
    snprintf(voicename, sizeof(voicename), tr("VOICE %d"), (v->voice & 3) + 1);
    snprintf(partname, sizeof(partname), tr("PART %d"), (v->part & 7) + 1);
    snprintf(snap, sizeof(snap), tr("SNAP %s"), v->snap ? v->snap : "");
    snprintf(meter, sizeof(meter), "%d/%d", v->meter_num, v->meter_den);
    for (int i = 0; i < WR_COUNT; i++) {
        if (i == WR_NAME || i == WR_TEXT)
            continue;
        char key[96], keyname[48], sig[24];
        if (i == WR_KEYNAME) {
            int n = v->key < 0 ? -v->key : v->key;
            if (n)
                snprintf(sig, sizeof(sig), v->key > 0 ? trn("%d sharp", "%d sharps", n) : trn("%d flat", "%d flats", n), n);
            snprintf(key, sizeof(key), "%s  %s", score_key_name(v->key, keyname, sizeof(keyname)), n ? sig : tr("no signs"));
        }
        const char *label = i == WR_DSTYLE ? v->c_drum : i == WR_CROOT ? v->c_root : i == WR_CQUAL ? v->c_qual : i == WR_CINV ? v->c_inv : i == WR_APAT ? v->c_pat : i == WR_ABASS ? v->c_bass : i == WR_HAND ? hands[v->hand] : i == WR_VOICE ? voicename : i == WR_PART ? partname : i == WR_SOUND ? v->sound : i == WR_VOL ? volname : i == WR_PAN ? panname : i == WR_SNAP ? snap : i == WR_PLAY && v->playing ? N_("STOP") : i == WR_METER ? meter : i == WR_KEYNAME ? key :
                            i == WR_NATURAL && v->accidental == 0 && v->key ? tr("IN KEY") : box[i].label;
        bool on = (i >= WR_LEN1 && i <= WR_LEN16 && i - WR_LEN1 == v->len) || (i == WR_DOT && v->dot) || (i == WR_VOICE && v->voice) || (i == WR_REC && v->rec) || (i == WR_NATURAL && (v->accidental == 0 || v->accidental == 2)) ||
                  (i >= WR_PP && i <= WR_FF && score_dynamic(v->vel) == i - WR_PP) ||
                  (i == WR_TRIP && (v->art & SCORE_TRIPLET)) || (i == WR_STACC && (v->art & SCORE_STACCATO)) || (i == WR_ACCENT && (v->art & SCORE_ACCENT)) ||
                  (i == WR_SHARP && v->accidental == 1) || (i == WR_FLAT && v->accidental < 0) || (i == WR_PLAY && v->playing) || (i == WR_PCH && v->change);
        pill(w, c, i, label, on, hover == i);
        if (i == WR_PART) {                                     /* the part's colour */
            int bx, by;
            if (box_at(c, i, &bx, &by, true))
                wlwin_round_fill(w, bx + 8, by + 6, 10, 10, 5, v->part_colour);
        }
    }
    int mrow = (box[WR_METER].y - 38) / ROW_PITCH, zrow = (box[WR_ZOOMIN].y - 38) / ROW_PITCH;
    if (mrow >= g_scroll && mrow < g_scroll + g_vis) {
        snprintf(s, sizeof(s), tr("%d BPM"), v->bpm);
        wlwin_text(w, c->x + 312, row_y(c, mrow) + 4, s, 1, lm_theme.text_soft, 74);
        snprintf(s, sizeof(s), tr("bar %d, %d notes"), v->bar, v->notes);
        wlwin_text_sized(w, c->x + 440, row_y(c, mrow) + 5, s, 0.8, false, lm_theme.text_dim, 110);
    }
    if (zrow >= g_scroll && zrow < g_scroll + g_vis) {
        snprintf(s, sizeof(s), "%d%%", v->zoom);
        wlwin_text_sized(w, c->x + 400, row_y(c, zrow) + 5, s, 0.8, false, lm_theme.text_soft, 50);
        wlwin_text_sized(w, c->x + 296, row_y(c, zrow) + 5, tr("ZOOM"), 0.8, false, lm_theme.text_dim, 50);
    }
    int x, y, bw, trow = (box[WR_TEXT].y - 38) / ROW_PITCH, nrow = (box[WR_NAME].y - 38) / ROW_PITCH;
    writer_text_box(c, &x, &y, &bw);
    if (trow >= g_scroll && trow < g_scroll + g_vis) {
        wlwin_round_fill(w, x - 8, y - 5, bw + 16, ROW_H, 6, v->texting ? lm_theme.button_hover : lm_theme.field);
        wltext_paint(w, x, y, bw, v->text, v->texting, lm_theme.text_soft, lm_theme.button_hover, lm_theme.accent);
        if (!v->text[0] && !v->texting)
            wlwin_text_sized(w, x, y + 1, tr("words or chords..."), 0.85, false, lm_theme.text_dim, bw);
    }
    writer_name_box(c, &x, &y, &bw);
    if (nrow >= g_scroll && nrow < g_scroll + g_vis) {
        wlwin_round_fill(w, x - 8, y - 5, bw + 16, ROW_H, 6, v->naming ? lm_theme.button_hover : lm_theme.field);
        wltext_paint(w, x, y, bw, v->name, v->naming, lm_theme.text_soft, lm_theme.button_hover, lm_theme.accent);
    }
    struct wlsbar bar = writer_bar(c);
    if (wlsbar_on(&bar))
        wlsbar_paint(w, &bar, false);
    wlwin_text_sized(w, c->x + 16, c->y + c->h - 26, v->msg[0] ? v->msg : tr("Click a note: select. Pull: pitch and time. Ctrl+pull: length. Right click: remove."), 0.8, false,
                     v->msg[0] ? lm_theme.error : lm_theme.text_dim, 430);
    const char *t = tip && hover >= 0 ? writer_tip(hover) : NULL;
    if (t && *t) {                                              /* the tooltip, under the button (over it near the bottom) */
        int bx = 0, by = 0;
        box_at(c, hover, &bx, &by, false);
        int maxw = c->w - 28, nl = 0, tw = 0;                   /* a long tip goes on to more lines, all of them inside the card */
        char line[8][160];
        for (const char *q = t; *q && nl < 8;) {
            int n = 0, last = -1;
            line[nl][0] = 0;
            while (q[n] && n < 150) {
                if (q[n] == ' ')
                    last = n;
                char keep = line[nl][0];
                (void)keep;
                memcpy(line[nl], q, (size_t)n + 1);
                line[nl][n + 1] = 0;
                if (lm_font_text_width(line[nl]) > maxw && last > 0) {
                    n = last;
                    break;
                }
                n++;
            }
            memcpy(line[nl], q, (size_t)n);
            line[nl][n] = 0;
            int lw = lm_font_text_width(line[nl]);
            tw = lw > tw ? lw : tw;
            nl++;
            q += n;
            while (*q == ' ')
                q++;
        }
        int th = nl * (LM_FONT_H + 3) + 8, x = bx, y = by + ROW_H + 3;
        tw += 12;
        x = x + tw > c->x + c->w - 6 ? c->x + c->w - 6 - tw : x;
        x = x < c->x + 6 ? c->x + 6 : x;
        y = y + th > c->y + c->h - 4 ? by - th - 3 : y;
        y = y < c->y + 4 ? c->y + 4 : y;
        wlwin_round_fill(w, x, y, tw, th, 4, 0x20242bu);
        for (int i = 0; i < nl; i++)
            wlwin_text(w, x + 6, y + 4 + i * (LM_FONT_H + 3), line[i], 1, 0xf2f0eau, tw);
    }
}
