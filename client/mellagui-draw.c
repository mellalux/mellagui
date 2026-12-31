/*
 * mellagui-draw - a vector graphics program: rectangles, ellipses, polygons and stars, straight and Bezier lines, freehand, text; select, move,
 * resize, turn, edit the nodes; fill and stroke; groups, order, undo; SVG files and PNG export. The drawing itself is client/vecdoc.c.
 *
 * mellagui-draw [--size WxH] [file.svg] | --selftest
 * $MELLAGUI_DRAW_DUMP=FILE writes the state after every paint for the tests.
 */
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "font.h"
#include "keymap.h"
#include "metrics.h"
#include "png.h"
#include "protocol.h"
#include "theme.h"
#include "uikit.h"
#include "util.h"
#include "vecbool.h"
#include "vecdoc.h"
#include "vectext.h"
#include "wlcard.h"
#include "wlclip.h"
#include "wlpicker.h"
#include "wlconvert.h"
#include "wlhelp.h"
#include "wlrail.h"
#include "wlsbar.h"
#include "wltext.h"
#include "wlwin.h"
#include "../src/lang.h"

#define BAR_H 60
#define SIDE WLRAIL_W
#define UNDO_MAX 200
#define ZOOM_MIN 0.05
#define ZOOM_MAX 64.0
#define BTN_LEFT 272
#define BTN_RIGHT 273
#define BTN_MIDDLE 274
#define SW_W 22
#define FILE_MAX (96 * 1024 * 1024)        /* (pictures are inside) */
#define FONT_ROWS 10
#define FONT_ROW_H 22

enum tool { T_SELECT, T_NODES, T_PEN, T_PENCIL, T_LINE, T_RECT, T_ELLIPSE, T_POLY, T_TEXT, T_GRAD, T_HAND, T_PICK, T_N };
enum { A_NEW, A_OPEN, A_SAVE, A_SAVEAS, A_EXPORT, A_UNDO, A_REDO, A_LAYERS, A_HELP, A_PLACE, A_RULERS, A_SMART, A_N };
enum prompt { P_NONE, P_NEW, P_OPEN, P_SAVEAS, P_EXPORT, P_OVERWRITE, P_COLOR, P_DISCARD, P_HELP, P_FONT, P_LAYER, P_PLACE };
enum drag { D_NONE, D_PAN, D_MOVE, D_SCALE, D_ROTATE, D_BAND, D_NODE, D_HANDLE, D_SHAPE, D_PENCIL, D_PEN, D_GLINE, D_GHANDLE, D_STOP, D_LBAR, D_GUIDE, D_CORNER };
enum pending { AF_NONE, AF_NEW, AF_OPEN, AF_QUIT };
enum { OP_FILL_NONE, OP_STROKE_NONE, OP_FILL_HEX, OP_STROKE_HEX, OP_THIN, OP_THICK, OP_LESS, OP_MORE, OP_ROUND, OP_SNAP, OP_FIT, OP_DASH, OP_N };
/* the layers panel's buttons */
enum { LB_NEW, LB_DELETE, LB_RENAME, LB_UP, LB_DOWN, LB_MERGE, LB_MOVE, LB_N };
#define LAYER_W 232
#define LAYER_H 26
/* the strip over the picture for text */
enum { TB_FONT, TB_SMALLER, TB_SIZE, TB_BIGGER, TB_BOLD, TB_ITALIC, TB_ALIGN, TB_N };
/* the strip over the picture for gradients */
enum { GB_FLAT, GB_LINEAR, GB_RADIAL, GB_RAMP, GB_ADD, GB_LESS, GB_REVERSE, GB_TARGET, GB_N };
/* the strip under the picture for lining the selection up */
enum { AL_LEFT, AL_CENTRE, AL_RIGHT, AL_TOP, AL_MIDDLE, AL_BOTTOM, AL_ACROSS, AL_DOWN, AL_PAGE, AL_UNION, AL_SUBTRACT, AL_INTERSECT, AL_EXCLUDE, AL_N };

static const uint32_t PALETTE[] = {
    0x000000, 0x555555, 0x999999, 0xcccccc, 0xffffff, 0xe03131, 0xf76707, 0xfab005, 0x74b816, 0x2f9e44,
    0x0ca678, 0x1098ad, 0x1c7ed6, 0x4263eb, 0x7048e8, 0xae3ec9, 0xd6336c, 0x8b5a2b, 0xffd8a8, 0xa5d8ff,
};
#define NPAL ((int)(sizeof(PALETTE) / sizeof(PALETTE[0])))

/* ---- the help --------------------------------------------------------------------------------------------------------------- */

static const char *const HP_WELCOME[] = {
    N_("Draw makes vector drawings: everything you draw stays a shape that can be moved, resized and reshaped at any time, and stays sharp at any size."),
    N_("Drawings are saved as SVG files, and can be exported as PNG pictures."),
    "# The window",
    N_("|Left rail|The tools"),
    N_("|Right rail|New, open, save, export, undo, redo, layers, help"),
    N_("|Bottom bar|Colours, line width, opacity, the kind of line, the grid and the zoom"),
    "# Looking around",
    N_("|Wheel|Zoom in and out around the pointer"),
    N_("|Middle button, Space|Drag to move the view (also the Hand tool, H)"),
    N_("|0  1|Fit the page; show it at 100 %"),
    N_("|+  -|Zoom in and out"),
    N_("|#|Snap to the grid (the Grid button)"),
};
static const char *const HP_SHAPES[] = {
    N_("Choose a tool and drag on the page."),
    N_("|R|Rectangle. Shift: a square; Ctrl: from the middle"),
    N_("|E|Ellipse. Shift: a circle; Ctrl: from the middle"),
    N_("|L|Line. Shift: steps of 45 degrees"),
    N_("|G|Polygon or star, dragged from the middle. Shift: a point straight up"),
    N_("|[  ]|Fewer or more corners"),
    N_("|*|Star or polygon"),
    N_("|B|Pencil: draw freely, the line is smoothed. End where you began to close it."),
    "# The pen (P)",
    N_("- Click for a corner, or drag to pull out a curve."),
    N_("- Click the first point to close the shape."),
    N_("- Enter or a double click ends an open line."),
    N_("- Backspace takes the last point back, Esc gives the shape up."),
};
static const char *const HP_SELECT[] = {
    "# The Select tool (V)",
    N_("- Click an object to select it; Shift adds or takes away."),
    N_("- Drag from an empty place to select everything inside the frame."),
    N_("- Drag an object to move it (Shift: straight across or down)."),
    N_("- Drag a square handle to resize (Shift: keep the proportions, Ctrl: from the middle)."),
    N_("- Drag the round handle above to turn (Shift: steps of 15 degrees)."),
    N_("|Ctrl+[  Ctrl+]|A quarter turn left, right"),
    N_("|Ctrl+Shift+F  J|Mirror across, down"),
    N_("A rectangle has a Corners slider: how round its corners are. It stays until its nodes are edited."),
    N_("|I|The pipette: click an object to give its look to the selection and to new shapes. On a picture it takes a colour (Shift: the stroke)."),
    N_("|Arrows|Move by one pixel (Shift: ten)"),
    N_("|Ctrl+A|Select everything"),
    N_("|Ctrl+C  X  V|Copy, cut, paste"),
    N_("|Ctrl+D|Double"),
    N_("|Delete|Remove"),
    N_("|Esc|Drop the selection"),
    N_("|Right click|A menu for the object under the pointer"),
};
static const char *const HP_NODES[] = {
    N_("Every shape is made of nodes joined by straight or curved pieces. The node tool (A) changes them."),
    N_("- Drag a node to move it."),
    N_("- Drag the round handles to bend the curve. Ctrl moves one handle on its own."),
    N_("- Double click a node to make it a corner, or smooth again."),
    N_("- Double click the outline of a selected object to add a node."),
    N_("- Delete removes the chosen node."),
    N_("A text must first be made into a path: Ctrl+Shift+P."),
};
static const char *const HP_TEXT[] = {
    N_("With the Text tool (T) click a place and type. Click a text to change it (a double click with the Select tool does the same)."),
    N_("|Enter|A new line"),
    N_("|Esc|Done"),
    N_("|Ctrl+V|Paste"),
    N_("The strip over the page sets the font, the size, bold, italic and the alignment. It also works on a selected text."),
    N_("|Ctrl+Shift+P|Turn a text into a path: its nodes can then be moved, its letters no longer typed."),
};
static const char *const HP_COLOURS[] = {
    "# Colours",
    N_("- Left click a colour to fill, right click to stroke (the outline)."),
    N_("- The x beside Fill removes the fill; a right click on Stroke removes the stroke."),
    N_("- Click Fill or Stroke (or press F or S) to type a colour: #rrggbb, or #rrggbbaa to see through."),
    N_("|X|Swap fill and stroke"),
    "# The line",
    N_("- - and + change the width, and the opacity of the whole object."),
    N_("- Round or Sharp: the ends and corners of the line."),
    N_("- The line button goes through Solid, Dashed, Dotted and Dash-dot."),
    N_("With nothing selected, these set what you draw next."),
};
static const char *const HP_GRADIENTS[] = {
    N_("The Gradient tool (D) paints a run of colours."),
    N_("- Drag over an object: a linear gradient runs along the drag; a radial one from where you began outwards."),
    N_("- Hold Shift while dragging the line for steps of 45 degrees."),
    N_("- Drag the handles to change it."),
    "# The strip over the page",
    N_("|Flat  Linear  Radial|The kind of fill"),
    N_("|The colour ramp|Click to add a colour, drag one to move it. Then choose its colour in the palette."),
    N_("|+  -|Add or remove a colour"),
    N_("|Reverse|Turn the colours round"),
    N_("|Fill / Stroke|Which of the two gets the gradient"),
    N_("A flat colour chosen with another tool takes the gradient away."),
};
static const char *const HP_ARRANGE[] = {
    "# Order and groups",
    N_("|PgUp  PgDn|One step up or down (within the layer)"),
    N_("|Home  End|To the front, to the back"),
    N_("|Ctrl+G  Ctrl+U|Group, ungroup"),
    "# Lining up",
    N_("With something selected, the strip below the page lines up edges and centres, and spaces three or more evenly. One object, or the Page button, goes by the page."),
    N_("|Ctrl+Shift+L C R|Left edges, centres, right edges"),
    N_("|Ctrl+Shift+T M B|Tops, middles, bottoms"),
    N_("|Ctrl+Shift+H V|Space out across, down"),
    "# Joining and cutting (two or more shapes)",
    N_("|Ctrl+Shift+U|Join into one"),
    N_("|Ctrl+Shift+D|Cut the upper ones out of the lowest"),
    N_("|Ctrl+Shift+I|Keep what they share"),
    N_("|Ctrl+Shift+X|Cut out what they share"),
};
static const char *const HP_HELPERS[] = {
    "# Pictures",
    N_("|Ctrl+I|Place a PNG or JPEG picture. It moves, resizes and turns like a shape, and is saved inside the drawing: trace it, then lock or hide its layer."),
    "# Rulers and guides",
    N_("|Ctrl+R|Show or hide them"),
    N_("- Drag from the top or the left ruler to make a guide."),
    N_("- With the Select tool drag a guide, from empty paper, to move it; drop it on its ruler to remove it."),
    "# Catching",
    N_("|N|On or off (the magnet button)"),
    N_("What you draw or move catches on the edges and middles of other objects, on guides and on the page. A pink line shows where."),
};
static const char *const HP_LAYERS[] = {
    N_("Y, or the layers button, shows the layers. The top of the list is on top of the drawing."),
    N_("- Click a name to draw on that layer. Selecting an object chooses its layer."),
    N_("- The eye hides a layer; the lock keeps it from being changed."),
    N_("- A double click on a name, or Rename, names it."),
    N_("|New  Delete|A layer above the chosen one; remove it with its objects"),
    N_("|Up  Down|Move the layer"),
    N_("|Merge|Put it together with the layer below"),
    N_("|Move selection here|Bring the selected objects to this layer"),
    N_("Hidden layers are not in the exported picture."),
};
static const char *const HP_FILES[] = {
    N_("|Ctrl+N|A new drawing: its size in pixels"),
    N_("|Ctrl+O|Open an SVG or SVGZ file, or import an AI or PDF one"),
    N_("|Ctrl+S|Save (Shift: under a new name). A name ending in .svgz is compressed."),
    N_("|Ctrl+E|Export a PNG picture"),
    N_("|Ctrl+Z  Ctrl+Y|Undo, redo"),
    N_("|Ctrl+Q|Close the window"),
    N_("In Files, Edit (F4) on an SVG or AI file opens it here."),
    N_("AI and PDF: the first page comes in as shapes, text as outlines. They are never written over: Save makes an SVG."),
    N_("A file from another program may hold things Draw cannot keep (pictures, patterns, filters). Then Save asks for a new name, so the original is not lost."),
};

static const struct wlhelp_page HELP[] = {
    { N_("Welcome"), HP_WELCOME, WLHELP_N(HP_WELCOME) },        { N_("Drawing shapes"), HP_SHAPES, WLHELP_N(HP_SHAPES) },   { N_("Selecting"), HP_SELECT, WLHELP_N(HP_SELECT) },
    { N_("Nodes and curves"), HP_NODES, WLHELP_N(HP_NODES) }, { N_("Text"), HP_TEXT, WLHELP_N(HP_TEXT) },               { N_("Colours and lines"), HP_COLOURS, WLHELP_N(HP_COLOURS) },
    { N_("Gradients"), HP_GRADIENTS, WLHELP_N(HP_GRADIENTS) },    { N_("Arranging"), HP_ARRANGE, WLHELP_N(HP_ARRANGE) },       { N_("Pictures, guides"), HP_HELPERS, WLHELP_N(HP_HELPERS) },
    { N_("Layers"), HP_LAYERS, WLHELP_N(HP_LAYERS) },
    { N_("Files"), HP_FILES, WLHELP_N(HP_FILES) },
};
#define HELP_PAGES ((int)(sizeof(HELP) / sizeof(HELP[0])))

struct app;
static void changing(struct app *a);

/* The buttons that turn and mirror, beside the lining up strip. */
enum { TR_LEFT, TR_RIGHT, TR_ACROSS, TR_DOWN, TR_N };

#define RULER 18
#define CORNER_NEW_MAX 100.0                /* the slider's end when no rectangle is selected */

struct app {
    struct wlwin win;
    struct vd_doc *doc;
    struct vd_doc *undo[UNDO_MAX], *redo[UNDO_MAX];
    int nundo, nredo;
    unsigned long change, saved_change;     /* the drawing is unsaved while they differ */
    char path[PATH_MAX];                    /* "" = never saved */
    int lost;                               /* things of the opened file that were not read: Save asks for a new name */
    bool imported;                          /* opened from a .ai / .pdf: it is never written over, Save asks for a name */

    enum tool tool;
    uint32_t fill, stroke;                  /* the style of new objects */
    double width, opacity;
    bool round, snap, star;
    int sides;

    double zoom, panx, pany;                /* logical pixels in the window of page (0, 0) */
    bool fitted;

    double px, py;
    uint32_t serial;
    enum drag drag;
    double sx, sy, lx, ly;                  /* where the drag began and was last, window pixels */
    bool moved, pushed;
    struct vd_doc *before;                  /* the drawing when the drag began */
    struct vd_box sbox;                     /* the selection's box then */
    int handle;                             /* D_SCALE: 0..7; D_HANDLE: 0 in, 1 out */
    int no, ns, nn;                         /* the node held: object, sub-path, node (the node tool; -1 = none) */
    uint32_t click_ms;
    double click_x, click_y;
    struct vd_pt *ink;                      /* the pencil's points, page pixels */
    int nink, capink;
    struct vd_obj *shape;                   /* the shape being dragged out */
    struct vd_obj *pen;                     /* the Bezier line being placed */
    struct vd_obj *clip[64];
    int nclip;
    struct wlclip wclip;

    bool typing, typing_new, pushed_text;   /* letters go into a text (typing_new: the object is not there before the first one) */
    int edit;                               /* its object, -1 while there is none */
    size_t caret;
    struct vd_pt at;                        /* where a new text begins */
    char family[64];                        /* what new texts are set in */
    double tsize;
    bool tbold, titalic;
    int talign;
    uint32_t tfill;
    bool to_page;                           /* line up with the page, not with the selection */
    int ftop, fgrab;
    bool gstroke;                           /* the gradient tool works on the stroke */
    int dash;                               /* the kind of line of new objects (DASHES) */
    int gtype, stop;                        /* what a drag on a flat object makes; the stop held in the ramp */                        /* the font card: the first family shown, the scroll bar's hold (-1: none) */
    bool space;
    struct wlhelp help;
    bool layers;                            /* the panel is open */
    bool rulers, smart;                     /* rulers and guides shown; points catch on other objects */
    double corner;                          /* the corner radius of new rectangles */
    double snapx, snapy;                    /* the page lines last caught on (NAN: none) */
    int guide;                              /* the guide being dragged */
    int ltop, lgrab, rename;                /* its first row (0 = the top layer), the scroll bar's hold, the layer being renamed */
    int lclicked;                           /* the layer whose name was pressed last (a double click renames) */
    uint32_t lclick_ms;

    uint32_t *canvas;
    size_t canvas_n;

    struct wlrail_anim an[2];
    int hover[2];

    enum prompt prompt;
    enum pending after;
    bool quit_after;
    char field[PATH_MAX], field2[32];       /* the path or the colour; P_NEW: width and height */
    int fsel;                               /* which of the two fields is typed into */
    bool color_stroke;
    struct wlpicker pk;
    int pc_hover, pc_down;

    char msg[256];
};

static const char *g_dump;

/* ---- small things ----------------------------------------------------------------------------------------------------------- */

static __attribute__((format(printf, 2, 3))) void say(struct app *a, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(a->msg, sizeof(a->msg), fmt, ap);
    va_end(ap);
    a->win.redraw = true;
}

static bool unsaved(const struct app *a) { return a->change != a->saved_change; }

static int canvas_w(const struct app *a) { return LM_MAX(a->win.bw - 2 * SIDE, 1); }
static int canvas_h(const struct app *a) { return LM_MAX(a->win.bh - BAR_H, 1); }
static bool on_canvas(const struct app *a, double x, double y) { return x >= SIDE && x < SIDE + canvas_w(a) && y >= 0 && y < canvas_h(a); }

static double wx(const struct app *a, double x) { return a->panx + x * a->zoom; }
static double wy(const struct app *a, double y) { return a->pany + y * a->zoom; }
static double dx_(const struct app *a, double x) { return (x - a->panx) / a->zoom; }
static double dy_(const struct app *a, double y) { return (y - a->pany) / a->zoom; }

static double grid_step(const struct app *a)
{
    for (double g = 1; ; g *= g == 1 || g == 10 || g == 100 ? 5 : 2)
        if (g * a->zoom >= 9 || g >= 500)
            return g;
}

/* The nearest line to catch on across (vertical: a page x) among the page, the guides and the objects that are not selected; tol in page pixels. */
static bool catch_line(const struct app *a, bool vertical, double v, double tol, double *at, double *off)
{
    double best = tol, size = vertical ? a->doc->w : a->doc->h;
    bool hit = false;
#define TRY(line) do { double l_ = (line), d_ = fabs(l_ - v); if (d_ <= best) { best = d_; *at = l_; *off = l_ - v; hit = true; } } while (0)
    TRY(0);
    TRY(size / 2);
    TRY(size);
    for (int i = 0; a->rulers && i < a->doc->nguide; i++)
        if (a->doc->guide[i].vertical == vertical && !(a->drag == D_GUIDE && i == a->guide))
            TRY(a->doc->guide[i].at);
    for (int i = 0; i < a->doc->n; i++) {
        const struct vd_obj *o = a->doc->obj[i];
        struct vd_box b;
        if (o->sel || !vd_usable(a->doc, o) || !vd_bounds(o, &b))
            continue;
        double lo = vertical ? b.x0 : b.y0, hi = vertical ? b.x1 : b.y1;
        TRY(lo);
        TRY((lo + hi) / 2);
        TRY(hi);
    }
#undef TRY
    return hit;
}

static struct vd_pt page_point(struct app *a, double x, double y)
{
    struct vd_pt p = { dx_(a, x), dy_(a, y) }, q = p;
    if (a->snap) {
        double g = grid_step(a);
        q.x = round(p.x / g) * g;
        q.y = round(p.y / g) * g;
    }
    double at, off;
    if (a->smart && catch_line(a, true, p.x, 6 / a->zoom, &at, &off))
        q.x = a->snapx = at;
    if (a->smart && catch_line(a, false, p.y, 6 / a->zoom, &at, &off))
        q.y = a->snapy = at;
    return q;
}

/* A move of the selection by dx: the nearest of its left, middle and right edge (or top ...) catches. */
static void catch_move(struct app *a, bool vertical, double lo, double hi, double *d)
{
    double best = 6 / a->zoom + 1e-9, add = 0, line = 0;
    bool hit = false;
    for (int k = 0; k < 3; k++) {
        double at, off, v = (k == 0 ? lo : k == 1 ? (lo + hi) / 2 : hi) + *d;
        if (catch_line(a, vertical, v, best, &at, &off)) {
            best = fabs(off);
            add = off;
            line = at;
            hit = true;
        }
    }
    if (hit) {
        *d += add;
        *(vertical ? &a->snapx : &a->snapy) = line;
    }
}

static void fit(struct app *a)
{
    double cw = canvas_w(a), ch = canvas_h(a), k = fmin((cw - 40) / a->doc->w, (ch - 40) / a->doc->h);
    a->zoom = LM_CLAMP(k, ZOOM_MIN, ZOOM_MAX);
    a->panx = SIDE + (cw - a->doc->w * a->zoom) / 2;
    a->pany = (ch - a->doc->h * a->zoom) / 2;
}

static void zoom_at(struct app *a, double factor, double x, double y)
{
    double z = LM_CLAMP(a->zoom * factor, ZOOM_MIN, ZOOM_MAX), dx = dx_(a, x), dy = dy_(a, y);
    a->zoom = z;
    a->panx = x - dx * z;
    a->pany = y - dy * z;
    a->win.redraw = true;
}

/* ---- the selection ---------------------------------------------------------------------------------------------------------- */

static int nselected(const struct app *a)
{
    int n = 0;
    for (int i = 0; i < a->doc->n; i++)
        n += a->doc->obj[i]->sel;
    return n;
}

static void select_none(struct app *a)
{
    for (int i = 0; i < a->doc->n; i++)
        a->doc->obj[i]->sel = false;
    a->no = -1;
}

/* An object and its group. */
static void select_obj(struct app *a, int i, bool on)
{
    int g = a->doc->obj[i]->group;
    if (on && !vd_usable(a->doc, a->doc->obj[i]))
        return;
    if (on)
        a->doc->active = a->doc->obj[i]->layer;
    a->doc->obj[i]->sel = on;
    for (int k = 0; g && k < a->doc->n; k++)
        if (a->doc->obj[k]->group == g)
            a->doc->obj[k]->sel = on;
}

static bool sel_box(const struct app *a, struct vd_box *b)
{
    bool any = false;
    for (int i = 0; i < a->doc->n; i++) {
        struct vd_box o;
        if (!a->doc->obj[i]->sel || !vd_bounds(a->doc->obj[i], &o))
            continue;
        if (!any)
            *b = o;
        b->x0 = fmin(b->x0, o.x0);
        b->y0 = fmin(b->y0, o.y0);
        b->x1 = fmax(b->x1, o.x1);
        b->y1 = fmax(b->y1, o.y1);
        any = true;
    }
    return any;
}

static int object_at(const struct app *a, double x, double y)
{
    double px = dx_(a, x), py = dy_(a, y);
    for (int i = a->doc->n - 1; i >= 0; i--)
        if (vd_usable(a->doc, a->doc->obj[i]) && vd_hit(a->doc->obj[i], px, py, 4 / a->zoom))
            return i;
    return -1;
}

/* ---- undo ------------------------------------------------------------------------------------------------------------------- */

static void clear_stack(struct vd_doc **s, int *n)
{
    for (int i = 0; i < *n; i++)
        vd_doc_free(s[i]);
    *n = 0;
}

static void push(struct vd_doc **s, int *n, struct vd_doc *d)
{
    if (!d)
        return;
    if (*n == UNDO_MAX) {
        vd_doc_free(s[0]);
        memmove(s, s + 1, (UNDO_MAX - 1) * sizeof(*s));
        (*n)--;
    }
    s[(*n)++] = d;
}

/* Call BEFORE the drawing is changed. */
static void remember(struct app *a)
{
    push(a->undo, &a->nundo, vd_doc_copy(a->doc));
    clear_stack(a->redo, &a->nredo);
    a->change++;
}

static void step_history(struct app *a, bool redo)
{
    struct vd_doc **from = redo ? a->redo : a->undo, **to = redo ? a->undo : a->redo;
    int *nf = redo ? &a->nredo : &a->nundo, *nt = redo ? &a->nundo : &a->nredo;
    if (!*nf) {
        say(a, redo ? tr("Nothing to redo") : tr("Nothing to undo"));
        return;
    }
    push(to, nt, a->doc);
    a->doc = from[--*nf];
    a->change++;
    a->no = -1;
    say(a, redo ? tr("Redone") : tr("Undone"));
}

/* ---- text ------------------------------------------------------------------------------------------------------------------- */

/* The text whose settings the strip shows and changes: the one typed into, else the topmost selected one. */
static const struct vd_text *shown_text(const struct app *a)
{
    if (a->typing)
        return a->edit >= 0 ? a->doc->obj[a->edit]->text : NULL;
    for (int i = a->doc->n - 1; i >= 0; i--)
        if (a->doc->obj[i]->sel && a->doc->obj[i]->text)
            return a->doc->obj[i]->text;
    return NULL;
}

static bool text_strip(const struct app *a) { return a->tool == T_TEXT || (a->tool == T_SELECT && shown_text(a)); }

/* Ends the typing: a text with nothing to see goes. */
static void text_finish(struct app *a)
{
    if (!a->typing)
        return;
    a->typing = false;
    a->win.redraw = true;
    if (a->edit < 0 || a->edit >= a->doc->n)
        return;
    if (!a->doc->obj[a->edit]->nsub) {
        vd_remove(a->doc, a->edit);
        if (a->typing_new && a->pushed_text && a->nundo) {          /* it never was: nothing to undo */
            vd_doc_free(a->undo[--a->nundo]);
            a->change--;
        }
    }
    a->edit = -1;
}

static void text_begin(struct app *a, int i, double x, double y)
{
    text_finish(a);
    select_none(a);
    a->tool = T_TEXT;
    a->typing = true;
    a->pushed_text = false;
    a->typing_new = i < 0;
    a->edit = i;
    if (i >= 0) {
        a->doc->obj[i]->sel = true;
        a->caret = vt_index_at(a->doc->obj[i]->text, dx_(a, x), dy_(a, y));
    } else {
        a->at = page_point(a, x, y);
        a->caret = 0;
    }
    say(a, tr("Type; Enter: new line, Esc: done"));
}

/* Puts `n` bytes in at the caret (n = 0: only takes `del` bytes after it away). */
/* May something new go to the active layer? Says why not. */
static bool can_draw(struct app *a)
{
    const struct vd_layer *l = &a->doc->layer[a->doc->active];
    if (l->hidden || l->locked)
        say(a, tr("The layer \"%s\" is %s"), l->name, l->hidden ? tr("hidden") : tr("locked"));
    return !l->hidden && !l->locked;
}

static void text_change(struct app *a, const char *in_, size_t n, size_t del)
{
    struct vd_obj *o = a->edit >= 0 ? a->doc->obj[a->edit] : NULL;
    size_t len = o ? strlen(o->text->s) : 0;
    if (len - del + n >= VD_TEXT_MAX) {
        say(a, tr("The text is full"));
        return;
    }
    if (!o && !n)
        return;
    if (!a->pushed_text) {
        remember(a);
        a->pushed_text = true;
    } else {
        a->change++;
    }
    if (!o) {
        o = vd_obj_new();
        struct vd_text *t = o ? calloc(1, sizeof(*t)) : NULL;
        if (!t) {
            vd_obj_free(o);
            return;
        }
        o->text = t;
        snprintf(t->family, sizeof(t->family), "%s", a->family);
        t->size = a->tsize;
        t->bold = a->tbold;
        t->italic = a->titalic;
        t->align = a->talign;
        t->m = (struct vd_mat){ 1, 0, 0, 1, a->at.x, a->at.y };
        o->fill = a->tfill;
        o->stroke = 0;
        o->width = a->width;
        o->opacity = a->opacity;
        o->sel = true;
        o->layer = a->doc->active;
        if (!vd_add(a->doc, o))
            return;
        for (a->edit = a->doc->n - 1; a->edit && a->doc->obj[a->edit] != o; a->edit--)
            ;
    }
    char *s = o->text->s;
    memmove(s + a->caret + n, s + a->caret + del, len - a->caret - del + 1);
    memcpy(s + a->caret, in_, n);
    a->caret += n;
    if (!vt_build(o))
        say(a, tr("No font to draw the letters with"));
    a->win.redraw = true;
}

static size_t before_char(const char *s, size_t i)
{
    while (i && (s[--i] & 0xc0) == 0x80)
        ;
    return i;
}

static size_t after_char(const char *s, size_t i)
{
    if (s[i])
        i++;
    while ((s[i] & 0xc0) == 0x80)
        i++;
    return i;
}

/* A key while typing. */
static void text_key(struct app *a, uint32_t ks)
{
    const struct vd_text *t = a->edit >= 0 ? a->doc->obj[a->edit]->text : NULL;
    const char *s = t ? t->s : "";
    size_t c = a->caret;
    char txt[8];
    a->win.redraw = true;
    if (ks == LM_KS_Escape) {
        text_finish(a);
    } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
        text_change(a, "\n", 1, 0);
    } else if (ks == LM_KS_BackSpace) {
        if (c) {
            a->caret = before_char(s, c);
            text_change(a, "", 0, c - a->caret);
        }
    } else if (ks == LM_KS_Delete) {
        if (s[c])
            text_change(a, "", 0, after_char(s, c) - c);
    } else if (ks == LM_KS_Left) {
        a->caret = before_char(s, c);
    } else if (ks == LM_KS_Right) {
        a->caret = after_char(s, c);
    } else if (ks == LM_KS_Home) {
        while (a->caret && s[a->caret - 1] != '\n')
            a->caret--;
    } else if (ks == LM_KS_End) {
        while (s[a->caret] && s[a->caret] != '\n')
            a->caret++;
    } else if ((ks == LM_KS_Up || ks == LM_KS_Down) && t) {
        struct vd_pt top, bot;
        if (vt_caret(t, c, &top, &bot)) {
            double step = (ks == LM_KS_Up ? -1.2 : 1.2) * t->size;          /* a line, turned as the text is */
            a->caret = vt_index_at(t, (top.x + bot.x) / 2 + t->m.c * step, (top.y + bot.y) / 2 + t->m.d * step);
        }
    } else {
        int l = lm_keysym_to_utf8(ks, txt);
        if (l > 0 && (unsigned char)txt[0] >= 32 && txt[0] != 127)
            text_change(a, txt, (size_t)l, 0);
    }
}

static void text_paste(struct app *a)
{
    size_t n = 0;
    char *t = wltext_paste_text(&a->wclip, &n);                 /* one line, as a field takes it */
    if (t && n)
        text_change(a, t, strlen(t), 0);
    free(t);
}

enum { TS_FAMILY, TS_SIZE, TS_BOLD, TS_ITALIC, TS_ALIGN };

/* A setting of the strip: for new texts, the one typed into and the selected ones. */
static void set_text(struct app *a, int what, const char *family, double v)
{
    switch (what) {
    case TS_FAMILY: snprintf(a->family, sizeof(a->family), "%s", family); break;
    case TS_SIZE: a->tsize = v; break;
    case TS_BOLD: a->tbold = v != 0; break;
    case TS_ITALIC: a->titalic = v != 0; break;
    default: a->talign = (int)v; break;
    }
    bool kept = false;
    for (int i = 0; i < a->doc->n; i++) {
        struct vd_obj *o = a->doc->obj[i];
        if (!o->sel || !o->text)
            continue;
        if (!kept) {
            if (a->typing && a->pushed_text) {
                a->change++;
            } else {
                remember(a);
                a->pushed_text = a->typing;
            }
            kept = true;
        }
        struct vd_text *t = o->text;
        switch (what) {
        case TS_FAMILY: snprintf(t->family, sizeof(t->family), "%s", family); break;
        case TS_SIZE: t->size = v; break;
        case TS_BOLD: t->bold = v != 0; break;
        case TS_ITALIC: t->italic = v != 0; break;
        default: t->align = (int)v; break;
        }
        vt_build(o);
    }
    a->win.redraw = true;
}

/* Text becomes a plain path: its nodes can be moved, its letters no longer typed. */
static void to_path(struct app *a)
{
    text_finish(a);
    bool kept = false;
    for (int i = 0; i < a->doc->n; i++) {
        struct vd_obj *o = a->doc->obj[i];
        if (!o->sel || !o->text)
            continue;
        if (!kept)
            remember(a);
        kept = true;
        o = a->doc->obj[i];
        free(o->text);
        o->text = NULL;
    }
    say(a, kept ? tr("The text is a path now") : tr("Select a text first"));
}

static double size_step(double v, int dir)
{
    static const double s_[] = { 8, 10, 12, 14, 16, 20, 24, 28, 32, 40, 48, 64, 80, 96, 128, 192, 256, 384, 512 };
    int n = (int)(sizeof(s_) / sizeof(s_[0]));
    if (dir > 0) {
        for (int i = 0; i < n; i++)
            if (s_[i] > v + 1e-6)
                return s_[i];
        return s_[n - 1];
    }
    for (int i = n - 1; i >= 0; i--)
        if (s_[i] < v - 1e-6)
            return s_[i];
    return s_[0];
}

/* ---- changing the objects --------------------------------------------------------------------------------------------------- */

static void delete_selected(struct app *a)
{
    if (!nselected(a))
        return;
    remember(a);
    for (int i = a->doc->n - 1; i >= 0; i--)
        if (a->doc->obj[i]->sel)
            vd_remove(a->doc, i);
    a->no = -1;
    a->win.redraw = true;
}

static void copy_selected(struct app *a)
{
    if (!nselected(a))
        return;
    for (int i = 0; i < a->nclip; i++)
        vd_obj_free(a->clip[i]);
    a->nclip = 0;
    for (int i = 0; i < a->doc->n && a->nclip < 64; i++)
        if (a->doc->obj[i]->sel && (a->clip[a->nclip] = vd_obj_copy(a->doc->obj[i])))
            a->nclip++;
    say(a, trn("%d object copied", "%d objects copied", a->nclip), a->nclip);
}

static void paste(struct app *a)
{
    if (!a->nclip || !can_draw(a))
        return;
    remember(a);
    select_none(a);
    double off = 10;
    int old[64], fresh[64], ng = 0;
    for (int i = 0; i < a->nclip; i++) {
        struct vd_obj *o = vd_obj_copy(a->clip[i]);
        if (!o)
            continue;
        vd_transform(o, (struct vd_mat){ 1, 0, 0, 1, off, off });
        vd_transform(a->clip[i], (struct vd_mat){ 1, 0, 0, 1, off, off });         /* the next paste goes further */
        if (o->group) {                                                             /* a copy of a group is a group of its own */
            int k = 0;
            while (k < ng && old[k] != o->group)
                k++;
            if (k == ng) {
                old[ng] = o->group;
                fresh[ng++] = a->doc->next_group++;
            }
            o->group = fresh[k];
        }
        o->sel = true;
        o->layer = a->doc->active;
        vd_add(a->doc, o);
    }
    a->win.redraw = true;
}

/* how: 2 to the top, 1 one up, -1 one down, -2 to the bottom */
static void reorder(struct app *a, int how)
{
    if (!nselected(a))
        return;
    remember(a);
    struct vd_obj **o = a->doc->obj;
    int n = a->doc->n;
    if (how == 1) {
        for (int i = n - 2; i >= 0; i--)
            if (o[i]->sel && !o[i + 1]->sel) {
                struct vd_obj *t = o[i]; o[i] = o[i + 1]; o[i + 1] = t;
            }
    } else if (how == -1) {
        for (int i = 1; i < n; i++)
            if (o[i]->sel && !o[i - 1]->sel) {
                struct vd_obj *t = o[i]; o[i] = o[i - 1]; o[i - 1] = t;
            }
    } else {
        struct vd_obj **tmp = malloc((size_t)n * sizeof(*tmp));
        int k = 0;
        for (int pass = 0; tmp && pass < 2; pass++)
            for (int i = 0; i < n; i++)
                if (o[i]->sel == ((pass == 1) == (how > 0)))
                    tmp[k++] = o[i];
        if (tmp)
            memcpy(o, tmp, (size_t)n * sizeof(*o));
        free(tmp);
    }
    vd_sort(a->doc);                                        /* (the order is within a layer) */
    a->no = -1;
    a->win.redraw = true;
}

/* The members of a group lie together in the order (so that the file can say <g>). */
static void group(struct app *a, bool on)
{
    if (nselected(a) < (on ? 2 : 1))
        return;
    remember(a);
    int g = on ? a->doc->next_group++ : 0, top = -1;
    for (int i = 0; i < a->doc->n; i++)
        if (a->doc->obj[i]->sel) {
            a->doc->obj[i]->group = g;
            top = i;
        }
    if (on) {
        struct vd_obj **tmp = malloc((size_t)a->doc->n * sizeof(*tmp));
        if (tmp) {
            int k = 0;
            for (int i = 0; i <= top; i++)
                if (!a->doc->obj[i]->sel)
                    tmp[k++] = a->doc->obj[i];
            for (int i = 0; i <= top; i++)
                if (a->doc->obj[i]->sel)
                    tmp[k++] = a->doc->obj[i];
            memcpy(a->doc->obj, tmp, (size_t)k * sizeof(*tmp));
            free(tmp);
        }
        int layer = a->doc->obj[top]->layer;                /* a group lies in one layer: the topmost member's */
        for (int i = 0; i < a->doc->n; i++)
            if (a->doc->obj[i]->sel)
                a->doc->obj[i]->layer = layer;
        vd_sort(a->doc);
    }
    say(a, on ? tr("Grouped") : tr("Ungrouped"));
}

static void nudge(struct app *a, double dx, double dy)
{
    if (!nselected(a))
        return;
    remember(a);
    for (int i = 0; i < a->doc->n; i++)
        if (a->doc->obj[i]->sel)
            vd_transform(a->doc->obj[i], (struct vd_mat){ 1, 0, 0, 1, dx, dy });
    a->win.redraw = true;
}

/* ---- lining up -------------------------------------------------------------------------------------------------------------- */

/* What moves as one: a selected object, or a group. */
struct unit {
    int group, first;                   /* first = an object of it */
    struct vd_box b;
    double dx, dy;
};

static int units(const struct app *a, struct unit *u)
{
    int n = 0;
    for (int i = 0; i < a->doc->n; i++) {
        const struct vd_obj *o = a->doc->obj[i];
        struct vd_box b;
        if (!o->sel || !vd_bounds(o, &b))
            continue;
        int k = 0;
        while (k < n && !(o->group && u[k].group == o->group))
            k++;
        if (k == n) {
            u[n++] = (struct unit){ .group = o->group, .first = i, .b = b };
            continue;
        }
        u[k].b.x0 = fmin(u[k].b.x0, b.x0);
        u[k].b.y0 = fmin(u[k].b.y0, b.y0);
        u[k].b.x1 = fmax(u[k].b.x1, b.x1);
        u[k].b.y1 = fmax(u[k].b.y1, b.y1);
    }
    return n;
}

static bool g_down;                     /* what by_place sorts on */

static int by_place(const void *x, const void *y)
{
    const struct unit *p = x, *q = y;
    double d = g_down ? p->b.y0 + p->b.y1 - q->b.y0 - q->b.y1 : p->b.x0 + p->b.x1 - q->b.x0 - q->b.x1;
    return d < 0 ? -1 : d > 0 ? 1 : p->first - q->first;
}

static void line_up(struct app *a, int how)
{
    struct unit *u = a->doc->n ? malloc((size_t)a->doc->n * sizeof(*u)) : NULL;
    int n = u ? units(a, u) : 0;
    bool spread = how == AL_ACROSS || how == AL_DOWN;
    if (!n || (spread && n < 3)) {
        say(a, spread ? tr("Select three or more to space them out") : tr("Select something first"));
        free(u);
        return;
    }
    struct vd_box to = { 0, 0, a->doc->w, a->doc->h };
    if (spread) {
        g_down = how == AL_DOWN;
        qsort(u, (size_t)n, sizeof(*u), by_place);
        double used = 0;
        for (int i = 0; i < n; i++)
            used += g_down ? u[i].b.y1 - u[i].b.y0 : u[i].b.x1 - u[i].b.x0;
        double from = g_down ? u[0].b.y0 : u[0].b.x0, end = g_down ? u[n - 1].b.y1 : u[n - 1].b.x1;
        if (a->to_page) {
            from = 0;
            end = g_down ? a->doc->h : a->doc->w;
        }
        double gap = (end - from - used) / (n - 1), at = from;               /* equal gaps; below nothing: equal overlaps */
        for (int i = 0; i < n; i++) {
            *(g_down ? &u[i].dy : &u[i].dx) = at - (g_down ? u[i].b.y0 : u[i].b.x0);
            at += (g_down ? u[i].b.y1 - u[i].b.y0 : u[i].b.x1 - u[i].b.x0) + gap;
        }
    } else {
        if (n > 1 && !a->to_page)                                            /* one alone goes by the page */
            sel_box(a, &to);
        for (int i = 0; i < n; i++) {
            const struct vd_box *b = &u[i].b;
            if (how == AL_LEFT)
                u[i].dx = to.x0 - b->x0;
            else if (how == AL_CENTRE)
                u[i].dx = (to.x0 + to.x1 - b->x0 - b->x1) / 2;
            else if (how == AL_RIGHT)
                u[i].dx = to.x1 - b->x1;
            else if (how == AL_TOP)
                u[i].dy = to.y0 - b->y0;
            else if (how == AL_MIDDLE)
                u[i].dy = (to.y0 + to.y1 - b->y0 - b->y1) / 2;
            else
                u[i].dy = to.y1 - b->y1;
        }
    }
    bool moves = false;
    for (int i = 0; i < n; i++)
        moves = moves || fabs(u[i].dx) > 1e-6 || fabs(u[i].dy) > 1e-6;
    if (moves) {
        remember(a);
        for (int i = 0; i < n; i++)
            for (int k = 0; k < a->doc->n; k++) {
                struct vd_obj *o = a->doc->obj[k];
                if (o->sel && (k == u[i].first || (u[i].group && o->group == u[i].group)))
                    vd_transform(o, (struct vd_mat){ 1, 0, 0, 1, u[i].dx, u[i].dy });
            }
    }
    free(u);
    a->win.redraw = true;
}

/* ---- gradients -------------------------------------------------------------------------------------------------------------- */

/* The gradient the tool works on: the fill's or the stroke's. */
static struct vd_grad *gradof(const struct app *a, struct vd_obj *o) { return a->gstroke ? &o->sgrad : &o->grad; }

/* The topmost selected object with such a gradient, -1 none. */
static int graded(const struct app *a)
{
    for (int i = a->doc->n - 1; i >= 0; i--)
        if (a->doc->obj[i]->sel && gradof(a, a->doc->obj[i])->type)
            return i;
    return -1;
}

/* A gradient across the object's box, from its flat colour to white. */
static void grad_start(const struct app *a, struct vd_obj *o, int type)
{
    struct vd_grad *g = gradof(a, o);
    struct vd_box b;
    if (!vd_bounds(o, &b))
        return;
    double w = fmax(b.x1 - b.x0, 1), h = fmax(b.y1 - b.y0, 1), cx = (b.x0 + b.x1) / 2, cy = (b.y0 + b.y1) / 2;
    if (!g->type) {
        uint32_t own = a->gstroke ? o->stroke : o->fill, other = a->gstroke ? o->fill : o->stroke;
        uint32_t c = own >> 24 ? own : other >> 24 ? other : 0xff1c7ed6u;
        g->n = 2;
        g->stop[0].at = 0;
        g->stop[0].c = c;
        g->stop[1].at = 1;
        g->stop[1].c = (c & 0xffffff) == 0xffffff ? 0xff000000u : 0xffffffffu;
    }
    g->type = type;
    g->m = type == VD_RADIAL ? (struct vd_mat){ w / 2, 0, 0, h / 2, cx, cy } : (struct vd_mat){ w, 0, 0, w, b.x0, cy };
}

static void grad_kind(struct app *a, int type)
{
    if (type)
        a->gtype = type;
    if (!nselected(a)) {
        say(a, tr("Select something first"));
        return;
    }
    remember(a);
    for (int i = 0; i < a->doc->n; i++) {
        struct vd_obj *o = a->doc->obj[i];
        if (!o->sel || gradof(a, o)->type == type)
            continue;
        if (type) {
            grad_start(a, o, type);
        } else {
            *(a->gstroke ? &o->stroke : &o->fill) = vd_grad_colour(gradof(a, o), 0);
            gradof(a, o)->type = VD_FLAT;
        }
    }
    a->stop = 0;
    a->win.redraw = true;
}

/* The stops of `g` for every selected object that has a gradient. */
static void grad_share(struct app *a, const struct vd_grad *g)
{
    struct vd_grad from = *g;
    for (int i = 0; i < a->doc->n; i++) {
        struct vd_obj *o = a->doc->obj[i];
        if (!o->sel || !gradof(a, o)->type)
            continue;
        gradof(a, o)->n = from.n;
        memcpy(gradof(a, o)->stop, from.stop, sizeof(from.stop));
    }
    a->win.redraw = true;
}

static void stop_add(struct app *a, double at)
{
    int i = graded(a);
    if (i < 0)
        return;
    struct vd_grad g = gradof(a, a->doc->obj[i])[0];
    if (g.n >= VD_STOPS) {
        say(a, tr("No room for more colours"));
        return;
    }
    int k = 0;
    while (k < g.n && g.stop[k].at <= at)
        k++;
    uint32_t c = vd_grad_colour(&g, at);
    memmove(g.stop + k + 1, g.stop + k, (size_t)(g.n - k) * sizeof(g.stop[0]));
    g.stop[k].at = at;
    g.stop[k].c = c;
    g.n++;
    remember(a);
    grad_share(a, &g);
    a->stop = k;
}

/* "+": in the middle of the widest gap beside the stop held. */
static void stop_more(struct app *a)
{
    int i = graded(a);
    if (i < 0)
        return;
    const struct vd_grad *g = &gradof(a, a->doc->obj[i])[0];
    int k = LM_CLAMP(a->stop, 0, g->n - 1);
    double right = (k + 1 < g->n ? g->stop[k + 1].at : 1) - g->stop[k].at, left = g->stop[k].at - (k ? g->stop[k - 1].at : 0);
    stop_add(a, right >= left ? g->stop[k].at + right / 2 : g->stop[k].at - left / 2);
}

static void stop_less(struct app *a)
{
    int i = graded(a);
    if (i < 0 || gradof(a, a->doc->obj[i])[0].n <= 2) {
        say(a, tr("A gradient has two colours at least"));
        return;
    }
    struct vd_grad g = gradof(a, a->doc->obj[i])[0];
    int k = LM_CLAMP(a->stop, 0, g.n - 1);
    memmove(g.stop + k, g.stop + k + 1, (size_t)(g.n - k - 1) * sizeof(g.stop[0]));
    g.n--;
    remember(a);
    grad_share(a, &g);
    a->stop = LM_MIN(k, g.n - 1);
}

static void grad_reverse(struct app *a)
{
    int i = graded(a);
    if (i < 0)
        return;
    struct vd_grad g = gradof(a, a->doc->obj[i])[0];
    for (int k = 0; k < g.n; k++) {
        g.stop[k].at = 1 - gradof(a, a->doc->obj[i])[0].stop[g.n - 1 - k].at;
        g.stop[k].c = gradof(a, a->doc->obj[i])[0].stop[g.n - 1 - k].c;
    }
    remember(a);
    grad_share(a, &g);
    a->stop = g.n - 1 - LM_CLAMP(a->stop, 0, g.n - 1);
}

/* The handles of the shown gradient, window pixels: 0 the start or middle, 1 the end; a radial one has 2, its other radius. */
static int grad_handles(const struct app *a, double *x, double *y)
{
    int i = graded(a);
    if (a->tool != T_GRAD || i < 0)
        return 0;
    const struct vd_mat *m = &gradof(a, a->doc->obj[i])[0].m;
    x[0] = wx(a, m->e);
    y[0] = wy(a, m->f);
    x[1] = wx(a, m->e + m->a);
    y[1] = wy(a, m->f + m->b);
    if (gradof(a, a->doc->obj[i])[0].type != VD_RADIAL)
        return 2;
    x[2] = wx(a, m->e + m->c);
    y[2] = wy(a, m->f + m->d);
    return 3;
}

/* ---- joining and cutting ---------------------------------------------------------------------------------------------------- */

/* The selected shapes become one, in the place and the style of the lowest. */
static void combine(struct app *a, int op)
{
    const struct vd_obj **in_ = a->doc->n ? malloc((size_t)a->doc->n * sizeof(*in_)) : NULL;
    int n = 0, bottom = -1;
    for (int i = 0; i < a->doc->n && in_; i++)
        if (a->doc->obj[i]->sel) {
            if (bottom < 0)
                bottom = i;
            in_[n++] = a->doc->obj[i];
        }
    const char *why = tr("Select two shapes or more");
    struct vd_obj *o = n > 1 ? vb_combine(in_, n, op, &why) : NULL;
    free(in_);
    if (!o) {
        say(a, "%s", why);
        return;
    }
    remember(a);
    o->sel = true;
    o->group = 0;
    for (int i = a->doc->n - 1; i > bottom; i--)
        if (a->doc->obj[i]->sel)
            vd_remove(a->doc, i);
    vd_obj_free(a->doc->obj[bottom]);
    a->doc->obj[bottom] = o;
    a->no = -1;
    static const char *const done[] = { N_("Joined"), N_("The upper ones are cut out"), N_("What they share is left"), N_("What they share is cut out") };
    say(a, "%s", done[op]);
}

/* ---- style ------------------------------------------------------------------------------------------------------------------ */

enum { ST_FILL, ST_STROKE, ST_WIDTH, ST_OPACITY, ST_ROUND, ST_DASH };

/* The kinds of line, lengths in line widths. */
static const struct { const char *name; int n; double d[4]; } DASHES[] = { { N_("Solid"), 0, { 0 } }, { N_("Dashed"), 2, { 4, 3 } },
                                                                          { N_("Dotted"), 2, { 0, 2 } }, { N_("Dash-dot"), 4, { 5, 3, 0, 3 } } };
#define NDASHES 4

/* Which of them a pattern is; -1: another one (from a file). A flat ended dot is one width long. */
static int dash_kind(const double *d, int n)
{
    for (int k = 0; k < NDASHES; k++) {
        if (DASHES[k].n != n)
            continue;
        int i = 0;
        while (i < n && (fabs(d[i] - DASHES[k].d[i]) < 0.02 || (DASHES[k].d[i] == 0 && fabs(d[i] - 1) < 0.02)))
            i++;
        if (i == n)
            return k;
    }
    return -1;
}

static void dash_set(struct vd_obj *o, int kind)
{
    o->ndash = DASHES[kind].n;
    memcpy(o->dash, DASHES[kind].d, sizeof(DASHES[kind].d));
    o->dash_off = 0;
}

/* The kind of line shown on the bar: of the topmost selected object, else of what is drawn next. */
static int shown_dash(const struct app *a)
{
    for (int i = a->doc->n - 1; i >= 0; i--)
        if (a->doc->obj[i]->sel)
            return dash_kind(a->doc->obj[i]->dash, a->doc->obj[i]->ndash);
    return a->dash;
}

static void set_style(struct app *a, int what, uint32_t colour, double v)
{
    switch (what) {
    case ST_FILL:
        if (a->tool == T_GRAD && graded(a) >= 0) {          /* the colour of the stop held */
            struct vd_grad g = gradof(a, a->doc->obj[graded(a)])[0];
            g.stop[LM_CLAMP(a->stop, 0, g.n - 1)].c = colour;
            remember(a);
            grad_share(a, &g);
            return;
        }
        if (a->tool == T_TEXT)
            a->tfill = colour;
        else
            a->fill = colour;
        break;
    case ST_STROKE: a->stroke = colour; break;
    case ST_WIDTH: a->width = v; break;
    case ST_OPACITY: a->opacity = v; break;
    case ST_DASH: a->dash = (int)v; break;
    default: a->round = v != 0; break;
    }
    if (nselected(a)) {
        if (a->typing && a->pushed_text) {
            a->change++;
        } else {
            remember(a);
            a->pushed_text = a->typing;
        }
        for (int i = 0; i < a->doc->n; i++) {
            struct vd_obj *o = a->doc->obj[i];
            if (!o->sel)
                continue;
            if (o->img && what != ST_OPACITY)
                continue;                                   /* a picture has no paint of its own */
            if (what == ST_FILL) {
                o->fill = colour;
                o->grad.type = VD_FLAT;                     /* a flat colour takes the gradient's place */
            }
            else if (what == ST_STROKE) {
                o->stroke = colour;
                o->sgrad.type = VD_FLAT;
            } else if (what == ST_DASH)
                dash_set(o, (int)v);
            else if (what == ST_WIDTH)
                o->width = v;
            else if (what == ST_OPACITY)
                o->opacity = v;
            else
                o->round = v != 0;
        }
    }
    a->win.redraw = true;
}

/* The style the bar shows: the topmost selected object's, else the one new objects get. */
static void shown_style(const struct app *a, uint32_t *fill, uint32_t *stroke, double *width, double *opacity, bool *round_)
{
    *fill = a->fill;
    *stroke = a->stroke;
    *width = a->width;
    *opacity = a->opacity;
    *round_ = a->round;
    if (a->tool == T_TEXT) {
        *fill = a->tfill;
        *stroke = 0;
    }
    for (int i = a->doc->n - 1; i >= 0; i--) {
        const struct vd_obj *o = a->doc->obj[i];
        if (!o->sel)
            continue;
        *fill = o->fill;
        *stroke = o->stroke;
        *width = o->width;
        *opacity = o->opacity;
        *round_ = o->round;
        break;
    }
}

static double width_step(double w, int dir)
{
    static const double s[] = { 0.5, 1, 2, 3, 4, 6, 8, 10, 14, 18, 24, 32, 48, 64, 96, 128 };
    int n = (int)(sizeof(s) / sizeof(s[0]));
    if (dir > 0) {
        for (int i = 0; i < n; i++)
            if (s[i] > w + 1e-6)
                return s[i];
        return s[n - 1];
    }
    for (int i = n - 1; i >= 0; i--)
        if (s[i] < w - 1e-6)
            return s[i];
    return s[0];
}

/* ---- finishing new objects -------------------------------------------------------------------------------------------------- */

static void style_new(const struct app *a, struct vd_obj *o, bool line)
{
    o->fill = line ? 0 : a->fill;
    o->stroke = a->stroke;
    if (line && !(o->stroke >> 24))
        o->stroke = 0xff000000u;                    /* a line without a stroke could not be seen */
    o->width = a->width;
    o->opacity = a->opacity;
    dash_set(o, a->dash);
    if (line)
        o->round = a->round;
    else
        o->round = a->round && o->round;
    if (o->rr.on && o->rr.r > 0)
        o->round = true;
}

static void take(struct app *a, struct vd_obj *o)
{
    if (!o)
        return;
    if (!can_draw(a)) {                                     /* (locked while the shape was being made) */
        vd_obj_free(o);
        return;
    }
    remember(a);
    select_none(a);
    o->sel = true;
    o->layer = a->doc->active;
    if (!vd_add(a->doc, o))
        say(a, tr("The drawing is full"));
    a->win.redraw = true;
}

static void pen_finish(struct app *a, bool closed)
{
    struct vd_obj *o = a->pen;
    text_finish(a);                                 /* (whatever is half made ends here) */
    if (!o)
        return;
    a->pen = NULL;
    a->win.redraw = true;
    if (o->sub[0].n < 2) {
        vd_obj_free(o);
        return;
    }
    o->sub[0].closed = closed && o->sub[0].n > 2;
    style_new(a, o, !o->sub[0].closed);
    take(a, o);
}

static void set_tool(struct app *a, enum tool t)
{
    pen_finish(a, false);
    a->tool = t;
    a->no = -1;
    static const char *const hints[T_N] = {
        N_("Click selects (Shift adds), drag moves"), N_("Drag nodes; double click adds or changes one"), N_("Click corners, drag curves; Enter ends"),
        N_("Draw by dragging"), N_("Drag a line (Shift: 45 degrees)"), N_("Shift: square, Ctrl: from the middle"), N_("Shift: circle, Ctrl: from the middle"),
        "[ ] corners, * star", N_("Click a place or a text, then type"), N_("Drag over an object for a gradient"), N_("Drag to move the view"),
        N_("Click an object: its look. Picture: a colour (Shift: stroke)") };
    say(a, "%s", hints[t]);
}

/* ---- files ------------------------------------------------------------------------------------------------------------------ */

static const char *base_name(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

static void title(struct app *a)
{
    char t[300];
    snprintf(t, sizeof(t), tr("%.200s - Draw"), a->path[0] ? base_name(a->path) : tr("Untitled"));
    if (!a->win.toplevel)
        return;
    wlwin_set_title(&a->win, t);
}

static void start_over(struct app *a, struct vd_doc *d)
{
    clear_stack(a->undo, &a->nundo);
    clear_stack(a->redo, &a->nredo);
    vd_doc_free(a->doc);
    a->doc = d;
    a->change = a->saved_change = 0;
    a->no = -1;
    a->lost = 0;
    a->imported = false;
    a->fitted = false;
    a->win.redraw = true;
}

/* The first page of a PDF (so also of an .ai) as SVG; a PostScript one goes through a PDF first. NULL: *why says in words. */
static char *as_svg(const char *path, bool ps, size_t *len, int *pages, const char **why)
{
    char pdf[PATH_MAX] = "";
    *pages = 1;
    *why = tr("it could not be converted");
    if (ps) {
        if (!wlconvert_ps(path, pdf, sizeof(pdf))) {
            *why = tr("ghostscript could not convert it");
            return NULL;
        }
        path = pdf;
    }
    size_t n = 0;
    char *info[] = { "pdfinfo", (char *)path, NULL };
    char *said = wlconvert_run(info, 1 << 20, 15, &n);
    const char *at = said ? strstr(said, "Pages:") : NULL;
    if (at)
        *pages = atoi(at + 6);
    free(said);
    char *argv[] = { "pdftocairo", "-svg", "-f", "1", "-l", "1", (char *)path, "-", NULL };
    char *svg = wlconvert_run(argv, FILE_MAX, 60, len);
    if (!svg)
        *why = tr("it could not be converted (locked, damaged, too big, or poppler-utils is missing)");
    if (pdf[0])
        unlink(pdf);
    return svg;
}

static bool load(struct app *a, const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        say(a, "%.150s: %s", base_name(path), strerror(errno));
        return false;
    }
    struct stat st;
    char *buf = NULL;
    size_t len = 0;
    if (fstat(fileno(f), &st) == 0 && S_ISREG(st.st_mode) && st.st_size < FILE_MAX && (buf = malloc((size_t)st.st_size + 1))) {
        len = fread(buf, 1, (size_t)st.st_size, f);
        buf[len] = 0;
    }
    fclose(f);
    if (!buf) {
        say(a, tr("%.150s: cannot be read (or is too big)"), base_name(path));
        return false;
    }
    bool ps = len > 4 && !memcmp(buf, "%!PS", 4), printed = ps || (len > 5 && !memcmp(buf, "%PDF-", 5));
    int pages = 1;
    if (printed) {
        const char *why = "";
        free(buf);
        if (!(buf = as_svg(path, ps, &len, &pages, &why))) {
            say(a, "%.150s: %s", base_name(path), why);
            return false;
        }
    }
    char err[128] = "";
    int skipped = 0;
    struct vd_doc *d = vd_svg_read(buf, len, &skipped, err, sizeof(err));
    free(buf);
    if (d && printed)
        d->bg = 0xffffffffu;                            /* paper */
    if (!d) {
        say(a, "%.150s: %s", base_name(path), err);
        return false;
    }
    start_over(a, d);
    a->lost = skipped;
    a->imported = printed;
    snprintf(a->path, sizeof(a->path), "%s", path);
    title(a);
    if (printed) {
        char more[80] = "", gone[80] = "";
        if (pages > 1)
            snprintf(more, sizeof(more), tr(" (page 1 of %d)"), pages);
        if (skipped)
            snprintf(gone, sizeof(gone), trn(", %d thing not kept", ", %d things not kept", skipped), skipped);
        say(a, tr("Imported %.150s%s%s: Save makes an SVG"), base_name(path), more, gone);
    } else if (skipped)
        say(a, trn("%d thing of the file (text, gradients, images ...) not kept: Save asks for a new name", "%d things of the file (text, gradients, images ...) not kept: Save asks for a new name", skipped), skipped);
    else
        say(a, tr("Opened %.200s"), base_name(path));
    return true;
}

static bool write_file(struct app *a, const char *path, const void *data, size_t len)
{
    char tmp[PATH_MAX];
    if ((size_t)snprintf(tmp, sizeof(tmp), "%s.draw-new", path) >= sizeof(tmp)) {
        say(a, tr("The path is too long"));
        return false;
    }
    FILE *f = fopen(tmp, "wb");
    bool ok = f && fwrite(data, 1, len, f) == len;
    if (f && fclose(f) != 0)
        ok = false;
    if (ok && rename(tmp, path) != 0)
        ok = false;
    if (!ok) {
        say(a, "%.150s: %s", base_name(path), strerror(errno));
        if (f)
            unlink(tmp);
    }
    return ok;
}

static bool save(struct app *a, const char *path)
{
    size_t len = 0;
    char *s = vd_svg_write(a->doc, &len);
    size_t l = strlen(path);
    if (s && l > 5 && !strcasecmp(path + l - 5, ".svgz")) {
        char *z = vd_gzip(s, len, &len);
        free(s);
        s = z;
        if (!z)
            say(a, tr("Out of memory"));
    }
    bool ok = s && write_file(a, path, s, len);
    free(s);
    if (ok) {
        if (path != a->path)
            snprintf(a->path, sizeof(a->path), "%s", path);
        a->saved_change = a->change;
        a->lost = 0;
        a->imported = false;
        title(a);
        say(a, tr("Saved %.200s"), base_name(path));
    }
    return ok;
}

static bool export_png(struct app *a, const char *path)
{
    int w = a->doc->w, h = a->doc->h;
    if ((long long)w * h > 40000000) {
        say(a, tr("The page is too big for a picture"));
        return false;
    }
    uint32_t *px = malloc((size_t)w * (size_t)h * 4);
    if (!px) {
        say(a, tr("Out of memory"));
        return false;
    }
    uint32_t bg = 0xffffffffu;
    for (size_t i = 0; i < (size_t)w * (size_t)h; i++)
        px[i] = bg;
    if (a->doc->bg >> 24) {
        struct vd_obj *page = vd_rect(0, 0, w, h, 0);
        if (page) {
            page->fill = a->doc->bg;
            page->stroke = 0;
            vd_render_obj(page, px, w, h, w, 1, 0, 0);
            vd_obj_free(page);
        }
    }
    vd_render(a->doc, px, w, h, w, 1, 0, 0);
    for (size_t i = 0; i < (size_t)w * (size_t)h; i++)
        px[i] &= 0xffffff;
    size_t len = 0;
    uint8_t *png = lm_png_encode_xrgb(px, w, h, (size_t)w * 4, &len);
    free(px);
    bool ok = png && write_file(a, path, png, len);
    free(png);
    if (ok)
        say(a, tr("Exported %.200s (%d x %d)"), base_name(path), w, h);
    return ok;
}

/* What the field says, as a path (~ and relative names in the folder of the drawing), with `ext` added when it has none. */
/* A picture file into the drawing: in the middle of what is in view, made smaller to fit the page. */
static bool place(struct app *a, const char *path)
{
    FILE *f = fopen(path, "rb");
    struct stat st;
    uint8_t *buf = NULL;
    size_t len = 0;
    if (f && fstat(fileno(f), &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= 24 << 20 && (buf = malloc((size_t)st.st_size)))
        len = fread(buf, 1, (size_t)st.st_size, f);
    if (f)
        fclose(f);
    if (!buf) {
        say(a, tr("%.150s: cannot be read (or is over 24 MB)"), base_name(path));
        return false;
    }
    const char *why = "";
    struct vd_image *im = vd_image_new(buf, len, &why);
    free(buf);
    if (!im) {
        say(a, "%.150s: %s", base_name(path), why);
        return false;
    }
    if (!can_draw(a)) {
        vd_image_unref(im);
        return true;
    }
    double k = fmin(1.0, fmin(a->doc->w * 0.9 / im->w, a->doc->h * 0.9 / im->h)), w = im->w * k, h = im->h * k;
    double cx = LM_CLAMP(dx_(a, SIDE + canvas_w(a) / 2.0), w / 2, a->doc->w - w / 2), cy = LM_CLAMP(dy_(a, canvas_h(a) / 2.0), h / 2, a->doc->h - h / 2);
    int iw = im->w, ih = im->h;
    struct vd_obj *o = vd_image_obj(im, floor(cx - w / 2 + 0.5), floor(cy - h / 2 + 0.5), w, h);
    if (!o)
        return false;
    set_tool(a, T_SELECT);
    take(a, o);
    say(a, tr("Placed %.150s (%d x %d)"), base_name(path), iw, ih);
    return true;
}

static bool field_path(const struct app *a, const char *ext, char *out, size_t n)
{
    char base[PATH_MAX], name[PATH_MAX];
    if (!a->field[0] || a->field[strlen(a->field) - 1] == '/')
        return false;
    snprintf(name, sizeof(name), "%s", a->field);
    if (ext && !strchr(base_name(name), '.') && strlen(name) + strlen(ext) < sizeof(name))
        strcat(name, ext);
    const char *home = getenv("HOME");
    if (name[0] == '/')
        return (size_t)snprintf(out, n, "%s", name) < n;
    if (name[0] == '~' && name[1] == '/' && home)
        return (size_t)snprintf(out, n, "%s%s", home, name + 1) < n;
    if (!getcwd(base, sizeof(base)))
        return false;
    return (size_t)snprintf(out, n, "%s/%s", base, name) < n;
}

/* ---- cards ------------------------------------------------------------------------------------------------------------------ */

static bool picture_name(const char *n)
{
    const char *e = strrchr(n, '.');
    return e && (!strcasecmp(e, ".png") || !strcasecmp(e, ".jpg") || !strcasecmp(e, ".jpeg"));
}

static bool svg_name(const char *n)
{
    size_t l = strlen(n);
    return (l > 4 && !strcasecmp(n + l - 4, ".svg")) || (l > 5 && !strcasecmp(n + l - 5, ".svgz"));
}

/* What Open lists: drawings, and what can be imported. */
static bool open_name(const char *n)
{
    size_t l = strlen(n);
    return svg_name(n) || (l > 3 && !strcasecmp(n + l - 3, ".ai")) || (l > 4 && !strcasecmp(n + l - 4, ".pdf"));
}

static void open_prompt(struct app *a, enum prompt p)
{
    if (p != P_FONT)
        pen_finish(a, false);
    a->prompt = p;
    a->fgrab = -1;
    if (p == P_HELP)
        wlhelp_open(&a->help);
    if (p == P_FONT) {
        const struct vd_text *t = shown_text(a);
        int i = vt_find(t ? t->family : a->family);
        a->ftop = LM_CLAMP((i < 0 ? 0 : i) - FONT_ROWS / 2, 0, LM_MAX(vt_families() - FONT_ROWS, 0));
    }
    a->pc_hover = a->pc_down = -1;
    a->fsel = 0;
    if (p == P_LAYER) {
        snprintf(a->field, sizeof(a->field), "%s", a->doc->layer[a->rename].name);
    } else if (p == P_NEW) {
        snprintf(a->field, sizeof(a->field), "%d", a->doc->w);
        snprintf(a->field2, sizeof(a->field2), "%d", a->doc->h);
    } else if (p == P_OPEN || p == P_SAVEAS || p == P_EXPORT || p == P_PLACE) {
        a->pk.want = p == P_PLACE ? picture_name : p == P_OPEN ? open_name : svg_name;
        const char *home = getenv("HOME");
        char dir[PATH_MAX] = "~/";
        if (a->path[0]) {
            snprintf(dir, sizeof(dir), "%s", a->path);
            char *s = strrchr(dir, '/');
            if (s)
                s[1] = 0;
            if (home && !strncmp(dir, home, strlen(home)) && dir[strlen(home)] == '/') {
                memmove(dir + 1, dir + strlen(home), strlen(dir + strlen(home)) + 1);
                dir[0] = '~';
            }
        }
        const char *name = p == P_OPEN || p == P_PLACE ? "" : a->path[0] ? base_name(a->path) : "drawing.svg";
        int stem = (int)strlen(name);
        bool renamed = p == P_EXPORT || (p == P_SAVEAS && a->imported);
        if (renamed && strrchr(name, '.'))
            stem = (int)(strrchr(name, '.') - name);
        snprintf(a->field, sizeof(a->field), "%.*s%.*s%s", PATH_MAX - 300, dir, stem < 250 ? stem : 250, name, p == P_EXPORT ? ".png" : renamed ? ".svg" : "");
        wlpicker_reset(&a->pk);
    } else if (p == P_COLOR) {
        uint32_t fill, stroke;
        double w, o;
        bool r;
        shown_style(a, &fill, &stroke, &w, &o, &r);
        uint32_t c = a->color_stroke ? stroke : fill;
        if (!a->color_stroke && a->tool == T_GRAD && graded(a) >= 0) {
            const struct vd_grad *g = &gradof(a, a->doc->obj[graded(a)])[0];
            c = g->stop[LM_CLAMP(a->stop, 0, g->n - 1)].c;
        }
        vd_color_text(c >> 24 ? c : 0xff000000u, a->field, sizeof(a->field));
    }
    a->win.redraw = true;
}

/* Something that throws the drawing away: ask first when it is unsaved. */
static void leave(struct app *a, enum pending what)
{
    pen_finish(a, false);
    if (unsaved(a)) {
        a->after = what;
        open_prompt(a, P_DISCARD);
    } else if (what == AF_NEW) {
        open_prompt(a, P_NEW);
    } else if (what == AF_OPEN) {
        open_prompt(a, P_OPEN);
    } else {
        a->win.running = false;
    }
}

static void do_save(struct app *a, bool as)
{
    pen_finish(a, false);
    if (as || !a->path[0] || a->lost || a->imported)
        open_prompt(a, P_SAVEAS);
    else
        save(a, a->path);
}

static int card_rows(const struct app *a) { return wlpicker_fit(a->win.bh, 130); }

static int font_rows(const struct app *a) { return LM_CLAMP((a->win.bh - 130) / FONT_ROW_H, 3, FONT_ROWS); }

static struct wlsbar font_bar(const struct app *a, const struct wlcard *c)
{
    return (struct wlsbar){ c->x + c->w - WLCARD_PAD - wlsbar_w(), c->y + 40, wlsbar_w(), font_rows(a) * FONT_ROW_H, vt_families(), font_rows(a), a->ftop };
}

static void font_scroll(struct app *a, int by)
{
    a->ftop = LM_CLAMP(a->ftop + by, 0, LM_MAX(vt_families() - font_rows(a), 0));
    a->win.redraw = true;
}

static void card_rect(const struct app *a, struct wlcard *c, int *nb)
{
    bool file = a->prompt == P_OPEN || a->prompt == P_SAVEAS || a->prompt == P_EXPORT || a->prompt == P_PLACE;
    *nb = a->prompt == P_HELP || a->prompt == P_FONT ? 1 : a->prompt == P_DISCARD ? 3 : 2;
    c->w = LM_MIN(file ? 480 : a->prompt == P_HELP ? 900 : 440, a->win.bw - 16);
    c->h = LM_MIN(file ? 130 + card_rows(a) * WLPICKER_ROW_H + 8 : a->prompt == P_HELP ? 560 : a->prompt == P_FONT ? 100 + font_rows(a) * FONT_ROW_H : 140, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static void field_box(struct wlwin *w, int x, int y, int width, const char *s, bool focus)
{
    wlwin_round_fill(w, x, y, width, 26, 8, focus ? lm_theme.accent : lm_theme.control);
    wlwin_round_fill(w, x + 1, y + 1, width - 2, 24, 7, lm_theme.background);
    int tw = wlcard_text_w(s), room = width - 18;
    const char *t = s;
    while (tw > room && *t) {                                               /* the end of a long path is what is being typed */
        t++;
        while ((*t & 0xc0) == 0x80)
            t++;
        tw = wlcard_text_w(t);
    }
    wlwin_text(w, x + 8, y + 5, t, 1, lm_theme.text_bright, 0);
    if (focus)
        wlwin_fill(w, x + 9 + tw, y + 5, 1, 16, lm_theme.text_bright);
}

static void paint_card(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    int nb;
    card_rect(a, &c, &nb);
    static const char *const titles[] = { "", N_("New drawing"), N_("Open"), N_("Save as"), N_("Export a PNG picture"), N_("Replace the file?"), N_("Colour"), N_("Unsaved drawing"), N_("How to draw"), N_("Font"), N_("Name of the layer"), N_("Place a picture") };
    wlcard_frame(w, &c, c.w, c.h, a->prompt == P_COLOR ? (a->color_stroke ? tr("Stroke colour") : tr("Fill colour")) : titles[a->prompt],
                 lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    const char *labels[3] = { N_("Cancel"), "OK", "" };
    uint32_t cols[3] = { lm_theme.btn_grey, lm_theme.btn_green, lm_theme.btn_blue };
    int x = c.x + WLCARD_PAD, iw = c.w - 2 * WLCARD_PAD;
    if (a->prompt == P_NEW) {
        labels[1] = tr("Create");
        wlwin_text(w, x, c.y + 52, tr("Width"), 1, lm_theme.text, 0);
        field_box(w, x + 52, c.y + 46, 100, a->field, a->fsel == 0);
        wlwin_text(w, x + 170, c.y + 52, tr("Height"), 1, lm_theme.text, 0);
        field_box(w, x + 232, c.y + 46, 100, a->field2, a->fsel == 1);
    } else if (a->prompt == P_OPEN || a->prompt == P_SAVEAS || a->prompt == P_EXPORT || a->prompt == P_PLACE) {
        labels[1] = a->prompt == P_PLACE ? tr("Place") : a->prompt == P_OPEN ? tr("Open") : a->prompt == P_SAVEAS ? tr("Save") : tr("Export");
        field_box(w, x, c.y + 42, iw, a->field, true);
        int rows = card_rows(a);
        if (rows)
            wlpicker_paint(w, &a->pk, "", a->field, x, c.y + 76, iw, rows, a->px, a->py, true);
    } else if (a->prompt == P_COLOR) {
        field_box(w, x, c.y + 46, 160, a->field, true);
        uint32_t col;
        if (vd_color_parse(a->field, &col) && col >> 24)
            wlwin_round_fill(w, x + 172, c.y + 46, 60, 26, 8, col & 0xffffff);
    } else if (a->prompt == P_LAYER) {
        field_box(w, x, c.y + 46, iw, a->field, true);
    } else if (a->prompt == P_OVERWRITE) {
        labels[1] = tr("Replace");
        wlwin_text(w, x, c.y + 48, tr("A file of this name is there already."), 1, lm_theme.text, iw);
    } else if (a->prompt == P_DISCARD) {
        labels[1] = tr("Discard");
        labels[2] = tr("Save");
        wlwin_text(w, x, c.y + 48, tr("The drawing has changes that are not saved."), 1, lm_theme.text, iw);
    } else if (a->prompt == P_FONT) {
        cols[0] = lm_theme.btn_grey;
        struct wlsbar sb = font_bar(a, &c);
        int rw = iw - (wlsbar_on(&sb) ? wlsbar_w() + 4 : 0);
        const struct vd_text *t = shown_text(a);
        for (int i = 0; i < sb.vis && a->ftop + i < vt_families(); i++) {
            const char *name = vt_family(a->ftop + i);
            struct { int x, y; } r = { x, c.y + 40 + i * FONT_ROW_H };
            bool on = !strcasecmp(name, t ? t->family : a->family), over_ = a->px >= x && a->px < x + rw && a->py >= r.y && a->py < r.y + FONT_ROW_H;
            if (on || over_)
                wlwin_round_fill(w, r.x, r.y, rw, FONT_ROW_H, 10, on ? lm_theme.btn_blue : lm_theme.button_hover);
            wlwin_text(w, r.x + 8, r.y + (FONT_ROW_H - LM_FONT_H) / 2, name, 1, on ? lm_theme.on_colour : lm_theme.text, rw - 16);
        }
        if (!vt_families())
            wlwin_text(w, x, c.y + 48, tr("No TrueType fonts were found."), 1, lm_theme.text, iw);
        wlsbar_paint(w, &sb, a->fgrab >= 0);
    } else {
        labels[0] = tr("Close");
        cols[0] = lm_theme.btn_blue;
        wlhelp_paint(&a->help, w, &c, a->px, a->py, true);
    }
    wlcard_buttons(w, &c, labels, nb, cols, a->pc_hover, a->pc_down, lm_theme.on_colour);
}

static void card_accept(struct app *a, int which)
{
    enum prompt p = a->prompt;
    char path[PATH_MAX];
    a->win.redraw = true;
    if (which == 0 || p == P_HELP || p == P_FONT) {
        a->prompt = P_NONE;
        a->quit_after = false;
        a->after = AF_NONE;
        return;
    }
    if (p == P_LAYER) {
        a->prompt = P_NONE;
        if (a->field[0] && a->rename < a->doc->nlayer && strcmp(a->field, a->doc->layer[a->rename].name)) {
            remember(a);
            snprintf(a->doc->layer[a->rename].name, sizeof(a->doc->layer[a->rename].name), "%.*s", VD_LAYER_NAME - 1, a->field);
        }
    } else if (p == P_NEW) {
        int w = atoi(a->field), h = atoi(a->field2);
        if (w < 1 || h < 1 || w > VD_MAX_PAGE || h > VD_MAX_PAGE) {
            say(a, tr("A side is 1 .. %d pixels"), VD_MAX_PAGE);
            return;
        }
        a->prompt = P_NONE;
        struct vd_doc *d = vd_doc_new(w, h);
        if (d) {
            start_over(a, d);
            a->path[0] = 0;
            title(a);
        }
    } else if (p == P_PLACE) {
        if (field_path(a, NULL, path, sizeof(path)) && place(a, path))
            a->prompt = P_NONE;
    } else if (p == P_OPEN) {
        if (field_path(a, NULL, path, sizeof(path)) && load(a, path))
            a->prompt = P_NONE;
    } else if (p == P_SAVEAS || p == P_EXPORT) {
        if (!field_path(a, p == P_SAVEAS ? ".svg" : ".png", path, sizeof(path))) {
            say(a, tr("Give the file a name"));
            return;
        }
        struct stat st;
        if (stat(path, &st) == 0 && (strcmp(path, a->path) || a->imported)) {
            a->quit_after = p == P_EXPORT;              /* (here: which of the two writes) */
            snprintf(a->field, sizeof(a->field), "%s", path);
            a->prompt = P_OVERWRITE;
            return;
        }
        a->prompt = P_NONE;
        if (p == P_EXPORT)
            export_png(a, path);
        else if (save(a, path) && a->after != AF_NONE) {
            enum pending f = a->after;
            a->after = AF_NONE;
            leave(a, f);
        }
    } else if (p == P_OVERWRITE) {
        a->prompt = P_NONE;
        if (a->quit_after)
            export_png(a, a->field);
        else if (save(a, a->field) && a->after != AF_NONE) {
            enum pending f = a->after;
            a->after = AF_NONE;
            leave(a, f);
        }
        a->quit_after = false;
    } else if (p == P_COLOR) {
        uint32_t col;
        if (!vd_color_parse(a->field, &col)) {
            say(a, tr("Write a colour like #3366cc, or none"));
            return;
        }
        a->prompt = P_NONE;
        set_style(a, a->color_stroke ? ST_STROKE : ST_FILL, col, 0);
    } else if (p == P_DISCARD) {
        enum pending f = a->after;
        a->prompt = P_NONE;
        if (which == 1) {                               /* throw it away */
            a->after = AF_NONE;
            a->saved_change = a->change;
            leave(a, f);
        } else if (a->path[0] && !a->lost && !a->imported) {
            if (save(a, a->path)) {
                a->after = AF_NONE;
                leave(a, f);
            }
        } else {
            open_prompt(a, P_SAVEAS);                   /* a->after goes on after the save */
        }
    }
}

/* ---- the bar at the bottom -------------------------------------------------------------------------------------------------- */

struct rect { int x, y, w, h; };

static bool in(struct rect r, double x, double y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

static struct rect pal_rect(const struct app *a, int i)
{
    int w = LM_CLAMP((a->win.bw - 240) / NPAL, 8, SW_W);
    return (struct rect){ 200 + i * w, a->win.bh - BAR_H + 6, w - 2, 20 };
}

static struct rect op_rect(const struct app *a, int i)
{
    int y1 = a->win.bh - BAR_H + 6, y2 = a->win.bh - BAR_H + 32;
    switch (i) {
    case OP_FILL_NONE: return (struct rect){ 10, y1, 74, 20 };          /* the fill swatch (opens the colour card) */
    case OP_STROKE_NONE: return (struct rect){ 108, y1, 82, 20 };
    case OP_FILL_HEX: return (struct rect){ 84, y1, 18, 20 };           /* "no fill" */
    case OP_STROKE_HEX: return (struct rect){ 190, y1, 8, 20 };
    case OP_THIN: return (struct rect){ 10, y2, 22, 22 };
    case OP_THICK: return (struct rect){ 112, y2, 22, 22 };
    case OP_LESS: return (struct rect){ 146, y2, 22, 22 };
    case OP_MORE: return (struct rect){ 262, y2, 22, 22 };
    case OP_ROUND: return (struct rect){ 296, y2, 74, 22 };
    case OP_SNAP: return (struct rect){ 376, y2, 62, 22 };
    case OP_DASH: return (struct rect){ 512, y2, 78, 22 };
    default: return (struct rect){ 444, y2, 62, 22 };
    }
}

static void small_button(struct wlwin *w, struct rect r, const char *label, bool lit)
{
    wlwin_round_fill(w, r.x, r.y, r.w, r.h, 8, lit ? lm_theme.btn_blue : lm_theme.control);
    wlwin_text(w, r.x + (r.w - wlcard_text_w(label)) / 2, r.y + (r.h - LM_FONT_H) / 2, label, 1, lit ? lm_theme.on_colour : lm_theme.text, r.w);
}

static void paint_swatch(struct wlwin *w, struct rect r, const char *name, uint32_t c)
{
    wlwin_text(w, r.x, r.y + 2, name, 1, lm_theme.text_dim, 0);
    int x = r.x + r.w - 30;
    wlwin_round_fill(w, x, r.y, 30, r.h, 6, lm_theme.control);
    if (c >> 24)
        wlwin_round_fill(w, x + 2, r.y + 2, 26, r.h - 4, 5, c & 0xffffff);
    else
        for (int i = 0; i < r.h - 6; i++)
            wlwin_fill(w, x + 4 + i * 22 / (r.h - 6), r.y + r.h - 4 - i, 2, 2, 0xe03131);
}

static void paint_bar(struct app *a)
{
    struct wlwin *w = &a->win;
    uint32_t fill, stroke;
    double width, opacity;
    bool round_;
    shown_style(a, &fill, &stroke, &width, &opacity, &round_);
    wlwin_fill(w, 0, w->bh - BAR_H, w->bw, BAR_H, lm_theme.bar);
    paint_swatch(w, op_rect(a, OP_FILL_NONE), tr("Fill"), fill);
    paint_swatch(w, op_rect(a, OP_STROKE_NONE), tr("Stroke"), stroke);
    for (int k = 0; k < 2; k++) {
        const struct vd_grad *g = NULL;                         /* of the topmost selected object */
        for (int i = a->doc->n - 1; i >= 0; i--)
            if (a->doc->obj[i]->sel) {
                g = k ? &a->doc->obj[i]->sgrad : &a->doc->obj[i]->grad;
                break;
            }
        struct rect r = op_rect(a, k ? OP_STROKE_NONE : OP_FILL_NONE);
        for (int i = 0; g && g->type && i < 26; i++)
            wlwin_fill(w, r.x + r.w - 28 + i, r.y + 2, 1, r.h - 4, vd_grad_colour(g, i / 25.0) & 0xffffff);
    }
    small_button(w, op_rect(a, OP_FILL_HEX), "x", !(fill >> 24));
    for (int i = 0; i < NPAL; i++) {
        struct rect r = pal_rect(a, i);
        wlwin_round_fill(w, r.x, r.y, r.w, r.h, 4, PALETTE[i]);
    }
    char t[64];
    snprintf(t, sizeof(t), "%.1f px", width);
    small_button(w, op_rect(a, OP_THIN), "-", false);
    wlwin_text(w, 40, w->bh - BAR_H + 35, t, 1, lm_theme.text, 70);
    small_button(w, op_rect(a, OP_THICK), "+", false);
    snprintf(t, sizeof(t), tr("%d %% solid"), (int)(opacity * 100 + 0.5));
    small_button(w, op_rect(a, OP_LESS), "-", false);
    wlwin_text(w, 176, w->bh - BAR_H + 35, t, 1, lm_theme.text, 84);
    small_button(w, op_rect(a, OP_MORE), "+", false);
    small_button(w, op_rect(a, OP_ROUND), round_ ? tr("Round") : tr("Sharp"), false);
    int kind = shown_dash(a);
    small_button(w, op_rect(a, OP_DASH), kind < 0 ? tr("Custom") : DASHES[kind].name, kind != 0);
    small_button(w, op_rect(a, OP_SNAP), tr("Grid"), a->snap);
    snprintf(t, sizeof(t), "%d %%", (int)(a->zoom * 100 + 0.5));
    small_button(w, op_rect(a, OP_FIT), t, false);
    if (a->msg[0])
        wlwin_text(w, 600, w->bh - BAR_H + 35, a->msg, 1, 0xfff3bfu, w->bw - 608);
}

/* ---- the text strip --------------------------------------------------------------------------------------------------------- */

static int strip_y = 6;                 /* below the ruler when it shows */

static struct rect tb_rect(int i)
{
    static const int x[TB_N] = { 0, 188, 216, 278, 312, 344, 380 }, w[TB_N] = { 182, 26, 60, 26, 28, 28, 72 };
    return (struct rect){ SIDE + 8 + x[i], strip_y, w[i], 26 };
}

static void paint_strip(struct app *a)
{
    struct wlwin *w = &a->win;
    if (!text_strip(a))
        return;
    const struct vd_text *t = shown_text(a);
    struct rect first = tb_rect(TB_FONT), last = tb_rect(TB_ALIGN);
    wlwin_round_fill(w, first.x - 4, first.y - 4, last.x + last.w - first.x + 8, first.h + 8, 12, lm_theme.bar);
    char size[24];
    snprintf(size, sizeof(size), "%g px", t ? t->size : a->tsize);
    const char *family = t ? t->family : a->family;
    int al = t ? t->align : a->talign;
    small_button(w, tb_rect(TB_FONT), family, false);
    small_button(w, tb_rect(TB_SMALLER), "-", false);
    small_button(w, tb_rect(TB_SIZE), size, false);
    small_button(w, tb_rect(TB_BIGGER), "+", false);
    small_button(w, tb_rect(TB_BOLD), "B", t ? t->bold : a->tbold);
    small_button(w, tb_rect(TB_ITALIC), "I", t ? t->italic : a->titalic);
    small_button(w, tb_rect(TB_ALIGN), al == 1 ? tr("Centre") : al == 2 ? tr("Right") : tr("Left"), false);
}

static bool press_strip(struct app *a)
{
    if (!text_strip(a))
        return false;
    const struct vd_text *t = shown_text(a);
    double size = t ? t->size : a->tsize;
    int al = t ? t->align : a->talign;
    bool bold = t ? t->bold : a->tbold, italic = t ? t->italic : a->titalic;
    for (int i = 0; i < TB_N; i++) {
        if (!in(tb_rect(i), a->px, a->py))
            continue;
        if (i == TB_FONT)
            open_prompt(a, P_FONT);
        else if (i == TB_SMALLER || i == TB_BIGGER)
            set_text(a, TS_SIZE, NULL, size_step(size, i == TB_BIGGER ? 1 : -1));
        else if (i == TB_BOLD)
            set_text(a, TS_BOLD, NULL, !bold);
        else if (i == TB_ITALIC)
            set_text(a, TS_ITALIC, NULL, !italic);
        else if (i == TB_ALIGN)
            set_text(a, TS_ALIGN, NULL, (al + 1) % 3);
        return true;
    }
    return false;
}

/* ---- the gradient strip ----------------------------------------------------------------------------------------------------- */

static void begin_drag(struct app *a, enum drag d);

static struct rect gb_rect(int i)
{
    static const int x[GB_N] = { 0, 50, 118, 196, 376, 406, 436, 512 }, w[GB_N] = { 46, 64, 68, 170, 26, 26, 70, 62 };
    return (struct rect){ SIDE + 12 + x[i], strip_y, w[i], 26 };
}

static void paint_grad_strip(struct app *a)
{
    struct wlwin *w = &a->win;
    if (a->tool != T_GRAD)
        return;
    int i = graded(a), type = i >= 0 ? gradof(a, a->doc->obj[i])[0].type : VD_FLAT;
    struct rect first = gb_rect(GB_FLAT), last = gb_rect(GB_TARGET), r = gb_rect(GB_RAMP);
    wlwin_round_fill(w, first.x - 4, first.y - 4, last.x + last.w - first.x + 8, first.h + 8 + 8, 12, lm_theme.bar);
    small_button(w, first, tr("Flat"), nselected(a) && !type);
    small_button(w, gb_rect(GB_LINEAR), tr("Linear"), type == VD_LINEAR);
    small_button(w, gb_rect(GB_RADIAL), tr("Radial"), type == VD_RADIAL);
    small_button(w, gb_rect(GB_ADD), "+", false);
    small_button(w, gb_rect(GB_LESS), "-", false);
    small_button(w, gb_rect(GB_REVERSE), tr("Reverse"), false);
    small_button(w, last, a->gstroke ? tr("Stroke") : tr("Fill"), a->gstroke);
    wlwin_fill(w, r.x, r.y + 2, r.w, 18, lm_theme.control);
    if (i < 0)
        return;
    const struct vd_grad *g = &gradof(a, a->doc->obj[i])[0];
    for (int x = 0; x < r.w; x++) {
        uint32_t c = vd_grad_colour(g, x / (r.w - 1.0));
        for (int row = 0; row < 3; row++) {                 /* see-through colours show a chequer through */
            uint32_t under = ((x / 6 + row) & 1) ? 0xffffff : 0xbbbbbb;
            wlwin_fill(w, r.x + x, r.y + 2 + row * 6, 1, 6, lm_mix_rgb(under, c & 0xffffff, (c >> 24) / 255.0));
        }
    }
    for (int k = 0; k < g->n; k++) {
        int x = r.x + (int)(g->stop[k].at * (r.w - 1) + 0.5);
        wlwin_round_fill(w, x - 6, r.y + 17, 13, 13, 6, k == a->stop ? lm_theme.accent : 0xffffff);
        wlwin_round_fill(w, x - 4, r.y + 19, 9, 9, 4, g->stop[k].c & 0xffffff);
    }
}

static bool press_grad_strip(struct app *a)
{
    if (a->tool != T_GRAD)
        return false;
    struct rect r = gb_rect(GB_RAMP);
    if (a->px >= r.x - 6 && a->px < r.x + r.w + 6 && a->py >= r.y && a->py < r.y + 32) {
        int i = graded(a), hit = -1;
        if (i < 0)
            return true;
        const struct vd_grad *g = &gradof(a, a->doc->obj[i])[0];
        for (int k = 0; k < g->n; k++)
            if (fabs(a->px - (r.x + g->stop[k].at * (r.w - 1))) <= 6 && (hit < 0 || k == a->stop || a->py >= r.y + 17))
                hit = k;
        if (hit < 0) {
            stop_add(a, LM_CLAMP((a->px - r.x) / (r.w - 1), 0.0, 1.0));
        } else {
            a->stop = hit;
            begin_drag(a, D_STOP);
        }
        return true;
    }
    for (int k = 0; k < GB_N; k++) {
        if (k == GB_RAMP || !in(gb_rect(k), a->px, a->py))
            continue;
        if (k <= GB_RADIAL)
            grad_kind(a, k);                                /* GB_FLAT .. GB_RADIAL are VD_FLAT .. VD_RADIAL */
        else if (k == GB_ADD)
            stop_more(a);
        else if (k == GB_LESS)
            stop_less(a);
        else if (k == GB_TARGET)
            a->gstroke = !a->gstroke, a->stop = 0;
        else
            grad_reverse(a);
        return true;
    }
    return false;
}

/* ---- the lining up strip ---------------------------------------------------------------------------------------------------- */

static bool align_strip(const struct app *a) { return a->tool == T_SELECT && nselected(a) > 0; }

static int al_count(const struct app *a) { return nselected(a) > 1 ? AL_N : AL_UNION; }

static struct rect al_rect(const struct app *a, int i)
{
    int x = SIDE + 12 + i * 30 + (i >= AL_TOP ? 6 : 0) + (i >= AL_ACROSS ? 6 : 0) + (i >= AL_PAGE ? 6 : 0) + (i >= AL_UNION ? 30 : 0);
    return (struct rect){ x, canvas_h(a) - 32, i == AL_PAGE ? 52 : 28, 26 };
}

/* Two squares over one another: what the operation leaves is filled, the rest only outlined. */
static void bool_icon(struct wlwin *w, struct rect r, int op, uint32_t c)
{
    int x = r.x + r.w / 2 - 8, y = r.y + r.h / 2 - 8;
    for (int py = 0; py < 16; py++)
        for (int px = 0; px < 16; px++) {
            bool a_ = px < 11 && py < 11, b = px >= 5 && py >= 5;
            bool edge = (a_ && (px == 0 || py == 0 || px == 10 || py == 10)) || (b && (px == 5 || py == 5 || px == 15 || py == 15));
            bool fill = op == VB_UNION ? a_ || b : op == VB_SUBTRACT ? a_ && !b : op == VB_INTERSECT ? a_ && b : a_ != b;
            if (fill || edge)
                wlwin_fill(w, x + px, y + py, 1, 1, c);
        }
}

/* A line that things are set against, and two bars of different lengths at it. */
static void al_icon(struct wlwin *w, struct rect r, int how, uint32_t c)
{
    int x = r.x + r.w / 2 - 8, y = r.y + r.h / 2 - 8;
    bool down = how == AL_TOP || how == AL_MIDDLE || how == AL_BOTTOM || how == AL_DOWN;
    /* drawn for the sideways case; `down` swaps the axes */
#define PUT(px, py, pw, ph) wlwin_fill(w, x + (down ? (py) : (px)), y + (down ? (px) : (py)), down ? (ph) : (pw), down ? (pw) : (ph), c)
    if (how == AL_ACROSS || how == AL_DOWN) {
        PUT(0, 0, 2, 16);
        PUT(14, 0, 2, 16);
        PUT(6, 3, 4, 10);
    } else {
        int at = how == AL_LEFT || how == AL_TOP ? 0 : how == AL_CENTRE || how == AL_MIDDLE ? 1 : 2;
        PUT(at * 7, 0, 2, 16);
        PUT(at == 0 ? 3 : at == 1 ? 2 : 1, 3, 12, 4);
        PUT(at == 0 ? 3 : at == 1 ? 4 : 5, 9, 8, 4);
    }
#undef PUT
}

static struct rect tr_rect(const struct app *a, int i)
{
    struct rect last = al_rect(a, al_count(a) - 1);
    return (struct rect){ last.x + last.w + 14 + i * 30, last.y, 28, 26 };
}

/* The selection a quarter turn or mirrored, about its own middle. */
static void turn(struct app *a, int how)
{
    struct vd_box b;
    if (!nselected(a) || !sel_box(a, &b))
        return;
    double cx = (b.x0 + b.x1) / 2, cy = (b.y0 + b.y1) / 2;
    struct vd_mat m = how == TR_LEFT ? (struct vd_mat){ 0, -1, 1, 0, cx - cy, cy + cx } : how == TR_RIGHT ? (struct vd_mat){ 0, 1, -1, 0, cx + cy, cy - cx }
                    : how == TR_ACROSS ? (struct vd_mat){ -1, 0, 0, 1, 2 * cx, 0 } : (struct vd_mat){ 1, 0, 0, -1, 0, 2 * cy };
    remember(a);
    for (int i = 0; i < a->doc->n; i++)
        if (a->doc->obj[i]->sel)
            vd_transform(a->doc->obj[i], m);
    a->win.redraw = true;
}

/* A quarter arrow, or a shape and its mirror image on the two sides of a line. */
static void tr_icon(struct wlwin *w, struct rect r, int how, uint32_t c)
{
    int cx = r.x + r.w / 2, cy = r.y + r.h / 2;
    if (how == TR_LEFT || how == TR_RIGHT) {
        int d = how == TR_RIGHT ? 1 : -1;
        for (int i = 0; i <= 18; i++) {
            double t = -M_PI * 0.5 + i / 18.0 * M_PI * 1.5;
            wlwin_fill(w, cx - d * (int)lround(cos(t) * 6), cy + (int)lround(sin(t) * 6), 2, 2, c);
        }
        for (int i = 0; i < 4; i++)
            wlwin_fill(w, cx + d * (i - 1), cy - 9 + i, 1, 7 - 2 * i, c);
        return;
    }
    bool down = how == TR_DOWN;
    for (int i = 0; i < 6; i++)                             /* two triangles, one filled */
        for (int j = -i - 1; j <= i + 1; j++) {
            int u = -8 + i, v = j;
            wlwin_fill(w, cx + (down ? v : u), cy + (down ? u : v), 1, 1, c);
            if (j == -i - 1 || j == i + 1 || i == 5)
                wlwin_fill(w, cx + (down ? v : -u), cy + (down ? -u : v), 1, 1, c);
        }
    for (int i = -8; i <= 8; i += 3)
        wlwin_fill(w, cx + (down ? i : 0), cy + (down ? 0 : i), 1, 1, c);
}

/* The corner slider: the first selected rectangle's radius, or (the rectangle tool) the one new rectangles get. */
static const struct vd_obj *rounded(const struct app *a)
{
    for (int i = a->doc->n - 1; i >= 0; i--)
        if (a->doc->obj[i]->sel && a->doc->obj[i]->rr.on && !a->doc->obj[i]->img && vd_usable(a->doc, a->doc->obj[i]))
            return a->doc->obj[i];
    return NULL;
}

static bool corner_strip(const struct app *a) { return a->tool == T_RECT || (a->tool == T_SELECT && rounded(a) && !shown_text(a)); }

static struct rect corner_rect(const struct app *a)          /* the slider's track */
{
    return (struct rect){ SIDE + 90, a->rulers ? RULER + 10 : 10, 180, 20 };
}

static double corner_max(const struct app *a)
{
    const struct vd_obj *o = rounded(a);
    return o ? fmax(fmin(o->rr.w, o->rr.h) / 2, 1) : CORNER_NEW_MAX;
}

static void corner_set(struct app *a, double r)
{
    a->corner = r;
    for (int i = 0; i < a->doc->n; i++) {
        struct vd_obj *o = a->doc->obj[i];
        if (o->sel && o->rr.on && !o->img && vd_usable(a->doc, o))
            vd_rrect_radius(o, r);
    }
}

static void corner_drag(struct app *a)
{
    struct rect t = corner_rect(a);
    double r = floor(LM_CLAMP((a->px - t.x) / t.w, 0.0, 1.0) * corner_max(a) + 0.5);
    if (rounded(a))
        changing(a);
    corner_set(a, r);
    a->win.redraw = true;
}

static void paint_corners(struct app *a)
{
    struct wlwin *w = &a->win;
    if (!corner_strip(a))
        return;
    struct rect t = corner_rect(a);
    const struct vd_obj *o = rounded(a);
    double r = o ? o->rr.r : a->corner, f = LM_CLAMP(r / corner_max(a), 0.0, 1.0);
    wlwin_round_fill(w, t.x - 72, t.y - 3, t.w + 140, 26, 12, lm_theme.bar);
    wlwin_text(w, t.x - 62, t.y + 2, tr("Corners"), 1, lm_theme.text, 0);
    wlwin_round_fill(w, t.x, t.y + 7, t.w, 6, 3, lm_theme.control);
    wlwin_round_fill(w, t.x, t.y + 7, (int)(f * t.w) + 1, 6, 3, lm_theme.btn_blue);
    wlwin_round_fill(w, t.x + (int)(f * t.w) - 7, t.y + 3, 14, 14, 7, lm_theme.text);
    char n[32];
    snprintf(n, sizeof(n), "%.0f px", r);
    wlwin_text(w, t.x + t.w + 14, t.y + 2, n, 1, lm_theme.text, 52);
}

static bool press_corners(struct app *a)
{
    struct rect t = corner_rect(a);
    if (!corner_strip(a) || !in((struct rect){ t.x - 72, t.y - 3, t.w + 140, 26 }, a->px, a->py))
        return false;
    if (in((struct rect){ t.x - 8, t.y - 3, t.w + 16, 26 }, a->px, a->py)) {
        begin_drag(a, D_CORNER);
        corner_drag(a);
    }
    return true;
}

static void paint_align(struct app *a)
{
    static const char *const tips[AL_N] = { N_("Left edges  Ctrl+Shift+L"), N_("Centres  Ctrl+Shift+C"), N_("Right edges  Ctrl+Shift+R"), N_("Tops  Ctrl+Shift+T"),
                                            N_("Middles  Ctrl+Shift+M"), N_("Bottoms  Ctrl+Shift+B"), N_("Space out across  Ctrl+Shift+H"),
                                            N_("Space out down  Ctrl+Shift+V"), N_("Line up with the page"), N_("Join  Ctrl+Shift+U"),
                                            N_("Cut the upper ones out  Ctrl+Shift+D"), N_("Keep what they share  Ctrl+Shift+I"), N_("Cut what they share  Ctrl+Shift+X") };
    struct wlwin *w = &a->win;
    if (!align_strip(a))
        return;
    struct rect first = al_rect(a, 0), last = al_rect(a, al_count(a) - 1);
    wlwin_round_fill(w, first.x - 4, first.y - 4, last.x + last.w - first.x + 8, first.h + 8, 12, lm_theme.bar);
    int hot = -1;
    for (int i = 0; i < al_count(a); i++) {
        struct rect r = al_rect(a, i);
        if (a->drag == D_NONE && in(r, a->px, a->py))
            hot = i;
        if (i == AL_PAGE) {
            small_button(w, r, tr("Page"), a->to_page);
            continue;
        }
        wlwin_round_fill(w, r.x, r.y, r.w, r.h, 8, hot == i ? lm_theme.button_hover : lm_theme.control);
        if (i >= AL_UNION)
            bool_icon(w, r, i - AL_UNION, lm_theme.text);           /* AL_UNION .. are VB_UNION .. */
        else
            al_icon(w, r, i, lm_theme.text);
    }
    static const char *const tr_tips[TR_N] = { N_("Turn left  Ctrl+["), N_("Turn right  Ctrl+]"), N_("Mirror across  Ctrl+Shift+F"), N_("Mirror down  Ctrl+Shift+J") };
    struct rect t0 = tr_rect(a, 0), t1 = tr_rect(a, TR_N - 1);
    wlwin_round_fill(w, t0.x - 4, t0.y - 4, t1.x + t1.w - t0.x + 8, t0.h + 8, 12, lm_theme.bar);
    int turn_hot = -1;
    for (int i = 0; i < TR_N; i++) {
        struct rect r = tr_rect(a, i);
        if (a->drag == D_NONE && in(r, a->px, a->py))
            turn_hot = i;
        wlwin_round_fill(w, r.x, r.y, r.w, r.h, 8, turn_hot == i ? lm_theme.button_hover : lm_theme.control);
        tr_icon(w, r, i, lm_theme.text);
    }
    if (turn_hot >= 0) {
        int tw = wlcard_text_w(tr_tips[turn_hot]) + 16, tx = t1.x + t1.w + 4 - tw;
        wlwin_round_fill(w, tx, t0.y - 32, tw, 24, 12, lm_theme.bar);
        wlwin_text(w, tx + 8, t0.y - 28, tr_tips[turn_hot], 1, lm_theme.text, 0);
    }
    if (hot >= 0) {
        int tw = wlcard_text_w(tips[hot]) + 16;
        wlwin_round_fill(w, first.x - 4, first.y - 32, tw, 24, 12, lm_theme.bar);
        wlwin_text(w, first.x + 4, first.y - 28, tips[hot], 1, lm_theme.text, 0);
    }
}

static bool press_align(struct app *a)
{
    if (!align_strip(a))
        return false;
    for (int i = 0; i < TR_N; i++)
        if (in(tr_rect(a, i), a->px, a->py)) {
            turn(a, i);
            return true;
        }
    for (int i = 0; i < al_count(a); i++)
        if (in(al_rect(a, i), a->px, a->py)) {
            if (i >= AL_UNION)
                combine(a, i - AL_UNION);
            else if (i == AL_PAGE)
                a->to_page = !a->to_page;
            else
                line_up(a, i);
            return true;
        }
    return false;
}

/* ---- the layers panel ------------------------------------------------------------------------------------------------------- */

static int layer_count(const struct app *a, int l)
{
    int n = 0;
    for (int i = 0; i < a->doc->n; i++)
        n += a->doc->obj[i]->layer == l;
    return n;
}

static int layer_vis(const struct app *a) { return LM_CLAMP((canvas_h(a) - 92 - 30 - 3 * 28 - 8) / LAYER_H, 1, a->doc->nlayer); }
static int layer_top(const struct app *a) { return LM_CLAMP(a->ltop, 0, a->doc->nlayer - layer_vis(a)); }

static struct rect layer_panel(const struct app *a)
{
    return (struct rect){ SIDE + canvas_w(a) - LAYER_W - 8, 46, LAYER_W, 30 + layer_vis(a) * LAYER_H + 3 * 28 + 8 };
}

static struct wlsbar layer_bar(const struct app *a)
{
    struct rect p = layer_panel(a);
    return (struct wlsbar){ p.x + p.w - wlsbar_w() - 4, p.y + 30, wlsbar_w(), layer_vis(a) * LAYER_H, a->doc->nlayer, layer_vis(a), layer_top(a) };
}

/* Row r of those shown; the top layer comes first. */
static struct rect layer_row(const struct app *a, int r)
{
    struct rect p = layer_panel(a);
    struct wlsbar sb = layer_bar(a);
    return (struct rect){ p.x + 6, p.y + 30 + r * LAYER_H, p.w - 12 - (wlsbar_on(&sb) ? wlsbar_w() : 0), LAYER_H - 2 };
}

static struct rect layer_button(const struct app *a, int i)
{
    struct rect p = layer_panel(a);
    int y = p.y + 30 + layer_vis(a) * LAYER_H + 4, bw = (p.w - 12 - 8) / 3;
    if (i == LB_MOVE)
        return (struct rect){ p.x + 6, y + 56, p.w - 12, 24 };
    return (struct rect){ p.x + 6 + i % 3 * (bw + 4), y + i / 3 * 28, bw, 24 };
}

/* Scrolls so that the active layer is in view. */
static void layer_show(struct app *a)
{
    int vis = layer_vis(a), r = a->doc->nlayer - 1 - a->doc->active;
    a->ltop = LM_CLAMP(layer_top(a), LM_MAX(r - vis + 1, 0), r);
    a->win.redraw = true;
}

/* Nothing of a layer that is hidden or locked stays selected or half made. */
static void layer_let_go(struct app *a)
{
    for (int i = 0; i < a->doc->n; i++)
        if (!vd_usable(a->doc, a->doc->obj[i]))
            a->doc->obj[i]->sel = false;
    a->no = -1;
}

static void layer_rename(struct app *a, int l)
{
    a->rename = l;
    open_prompt(a, P_LAYER);
}

static void layer_do(struct app *a, int what)
{
    struct vd_doc *d = a->doc;
    int l = d->active;
    pen_finish(a, false);
    switch (what) {
    case LB_NEW:
        if (d->nlayer >= VD_MAX_LAYERS) {
            say(a, tr("No room for more layers"));
            return;
        }
        remember(a);
        vd_layer_add(a->doc, l + 1, NULL);
        select_none(a);
        break;
    case LB_DELETE:
        if (d->nlayer < 2) {
            say(a, tr("A drawing has one layer at least"));
            return;
        }
        remember(a);
        say(a, tr("\"%s\" is gone (%d objects); Ctrl+Z brings it back"), a->doc->layer[l].name, layer_count(a, l));
        vd_layer_remove(a->doc, l);
        a->no = -1;
        break;
    case LB_RENAME:
        layer_rename(a, l);
        return;
    case LB_UP:
    case LB_DOWN: {
        int to = l + (what == LB_UP ? 1 : -1);
        if (to < 0 || to >= d->nlayer)
            return;
        remember(a);
        vd_layer_move(a->doc, l, to);
        a->no = -1;
        break;
    }
    case LB_MERGE:
        if (!l) {
            say(a, tr("There is no layer below"));
            return;
        }
        remember(a);
        vd_layer_merge_down(a->doc, l);
        layer_let_go(a);
        break;
    default:
        if (!nselected(a)) {
            say(a, tr("Select something first"));
            return;
        }
        if (!can_draw(a))
            return;
        remember(a);
        for (int i = 0; i < a->doc->n; i++)
            if (a->doc->obj[i]->sel)
                a->doc->obj[i]->layer = l;
        vd_sort(a->doc);
        a->no = -1;
        say(a, tr("Moved to \"%s\""), a->doc->layer[l].name);
        break;
    }
    layer_show(a);
}

static void paint_layers(struct app *a)
{
    static const char *const names[LB_N] = { N_("New"), N_("Delete"), N_("Rename"), N_("Up"), N_("Down"), N_("Merge"), N_("Move selection here") };
    struct wlwin *w = &a->win;
    if (!a->layers)
        return;
    struct rect p = layer_panel(a);
    wlwin_round_fill(w, p.x, p.y, p.w, p.h, 12, lm_theme.bar);
    wlwin_text(w, p.x + 12, p.y + 8, tr("Layers"), 1, lm_theme.text_bright, 0);
    int top = layer_top(a);
    for (int r = 0; r < layer_vis(a); r++) {
        int l = a->doc->nlayer - 1 - top - r;
        const struct vd_layer *ly = &a->doc->layer[l];
        struct rect q = layer_row(a, r);
        bool on = l == a->doc->active;
        uint32_t ink = on ? lm_theme.on_colour : lm_theme.text, bg = on ? lm_theme.btn_blue : lm_theme.control;
        wlwin_round_fill(w, q.x, q.y, q.w, q.h, 8, bg);
        /* the eye: open, or struck through; the lock: shut or open */
        int cx = q.x + 14, cy = q.y + q.h / 2;
        wlwin_round_fill(w, cx - 8, cy - 5, 16, 10, 5, ink);
        wlwin_round_fill(w, cx - 3, cy - 3, 6, 6, 3, bg);
        if (ly->hidden)
            for (int i = -7; i <= 7; i++) {
                wlwin_fill(w, cx + i - 1, cy - i - 1, 3, 2, bg);
                wlwin_fill(w, cx + i, cy - i, 2, 2, ink);
            }
        int lx = q.x + 38;
        wlwin_fill(w, lx - 6, cy - 1, 12, 9, ink);
        wlwin_fill(w, lx - 4 + (ly->locked ? 0 : 6), cy - 7, 2, 6, ink);
        wlwin_fill(w, lx + 2 + (ly->locked ? 0 : 6), cy - 7, 2, ly->locked ? 6 : 3, ink);
        wlwin_fill(w, lx - 4 + (ly->locked ? 0 : 6), cy - 8, 8, 2, ink);
        char n[16];
        snprintf(n, sizeof(n), "%d", layer_count(a, l));
        int nw = wlcard_text_w(n);
        wlwin_text(w, q.x + 54, cy - LM_FONT_H / 2, ly->name, 1, ink, q.w - 54 - nw - 14);
        wlwin_text(w, q.x + q.w - nw - 8, cy - LM_FONT_H / 2, n, 1, on ? lm_theme.on_colour : lm_theme.text_dim, 0);
    }
    struct wlsbar sb = layer_bar(a);
    wlsbar_paint(w, &sb, a->drag == D_LBAR);
    for (int i = 0; i < LB_N; i++) {
        struct rect r = layer_button(a, i);
        small_button(w, r, names[i], a->drag == D_NONE && in(r, a->px, a->py));
    }
}

static bool press_layers(struct app *a, uint32_t time_ms)
{
    if (!a->layers || !in(layer_panel(a), a->px, a->py))
        return false;
    struct wlsbar sb = layer_bar(a);
    int top = sb.top, grab = 0, how = wlsbar_press(&sb, a->px, a->py, &top, &grab);
    if (how) {
        a->ltop = top;
        if (how == 1) {
            a->lgrab = grab;
            a->drag = D_LBAR;
        }
        return true;
    }
    for (int r = 0; r < layer_vis(a); r++) {
        struct rect q = layer_row(a, r);
        if (!in(q, a->px, a->py))
            continue;
        int l = a->doc->nlayer - 1 - layer_top(a) - r;
        pen_finish(a, false);
        if (a->px < q.x + 50) {
            remember(a);
            if (a->px < q.x + 26)
                a->doc->layer[l].hidden = !a->doc->layer[l].hidden;
            else
                a->doc->layer[l].locked = !a->doc->layer[l].locked;
            layer_let_go(a);
        } else {
            bool dbl = a->lclicked == l && time_ms - a->lclick_ms < (uint32_t)lm_metrics.double_click_ms;
            a->lclicked = l;
            a->lclick_ms = dbl ? 0 : time_ms;
            a->doc->active = l;
            if (dbl)
                layer_rename(a, l);
        }
        return true;
    }
    for (int i = 0; i < LB_N; i++)
        if (in(layer_button(a, i), a->px, a->py))
            layer_do(a, i);
    return true;
}

/* ---- the canvas ------------------------------------------------------------------------------------------------------------- */

struct view {
    uint32_t *px;
    int w, h;
    double k, ox, oy;               /* buffer pixel = o + page * k */
    int scale;
};

/* Overlays are drawn with the painter itself, in buffer pixels. */
static void ov(const struct view *v, struct vd_obj *o, uint32_t fill, uint32_t stroke, double width)
{
    if (!o)
        return;
    o->fill = fill;
    o->grad.type = o->sgrad.type = VD_FLAT;
    o->ndash = 0;
    o->stroke = stroke;
    o->width = width * v->scale;
    vd_render_obj(o, v->px, v->w, v->h, v->w, 1, 0, 0);
    vd_obj_free(o);
}

static double bx(const struct view *v, double x) { return v->ox + x * v->k; }
static double by(const struct view *v, double y) { return v->oy + y * v->k; }

static void ov_line(const struct view *v, double x0, double y0, double x1, double y1, uint32_t c, double width)
{
    ov(v, vd_line(x0, y0, x1, y1), 0, c, width);
}

static void ov_box(const struct view *v, double x0, double y0, double x1, double y1, uint32_t fill, uint32_t stroke)
{
    ov(v, vd_rect(x0, y0, x1 - x0, y1 - y0, 0), fill, stroke, 1);
}

static void ov_square(const struct view *v, double x, double y, double r, bool on)
{
    ov_box(v, x - r * v->scale, y - r * v->scale, x + r * v->scale, y + r * v->scale, on ? 0xff2f7de1u : 0xffffffffu, 0xff2f7de1u);
}

static void ov_dot(const struct view *v, double x, double y, double r, bool on)
{
    ov(v, vd_ellipse(x, y, r * v->scale, r * v->scale), on ? 0xff2f7de1u : 0xffffffffu, 0xff2f7de1u, 1);
}

/* An object's outline, thin, over the picture. */
static void ov_outline(const struct view *v, const struct vd_obj *o)
{
    struct vd_obj *c = vd_obj_copy(o);
    if (!c)
        return;
    vd_transform(c, (struct vd_mat){ v->k, 0, 0, v->k, v->ox, v->oy });
    c->opacity = 1;
    c->round = true;
    ov(v, c, 0, 0xc02f7de1u, 1);
}

static void ov_nodes(const struct view *v, const struct vd_obj *o, int hot_sub, int hot_node)
{
    for (int i = 0; i < o->nsub; i++)
        for (int j = 0; j < o->sub[i].n; j++) {
            const struct vd_node *n = &o->sub[i].node[j];
            double x = bx(v, n->p.x), y = by(v, n->p.y);
            const struct vd_pt *h[2] = { &n->in, &n->out };
            for (int k = 0; k < 2; k++)
                if (fabs(h[k]->x - n->p.x) + fabs(h[k]->y - n->p.y) > 1e-6) {
                    ov_line(v, x, y, bx(v, h[k]->x), by(v, h[k]->y), 0x902f7de1u, 1);
                    ov_dot(v, bx(v, h[k]->x), by(v, h[k]->y), 3, false);
                }
            if (n->smooth)
                ov_dot(v, x, y, 4.5, i == hot_sub && j == hot_node);
            else
                ov_square(v, x, y, 4, i == hot_sub && j == hot_node);
        }
}

/* The eight squares of the selection's box (window pixels): 0 NW, 1 N, 2 NE, 3 E, 4 SE, 5 S, 6 SW, 7 W; 8 = the turning circle. */
static void handle_at_pos(const struct app *a, const struct vd_box *b, int i, double *x, double *y)
{
    static const double fx[8] = { 0, .5, 1, 1, 1, .5, 0, 0 }, fy[8] = { 0, 0, 0, .5, 1, 1, 1, .5 };
    double x0 = wx(a, b->x0) - 3, y0 = wy(a, b->y0) - 3, x1 = wx(a, b->x1) + 3, y1 = wy(a, b->y1) + 3;
    if (i == 8) {
        *x = (x0 + x1) / 2;
        *y = y0 - 20;
        return;
    }
    *x = x0 + (x1 - x0) * fx[i];
    *y = y0 + (y1 - y0) * fy[i];
}

static int handle_at(const struct app *a, double px, double py)
{
    struct vd_box b;
    if (a->tool != T_SELECT || !sel_box(a, &b))
        return -1;
    for (int i = 8; i >= 0; i--) {
        double x, y;
        handle_at_pos(a, &b, i, &x, &y);
        if (fabs(px - x) <= 6 && fabs(py - y) <= 6)
            return i;
    }
    return -1;
}

/* A tick every few page pixels, numbers where there is room; the pointer's place is marked. */
static void paint_rulers(struct app *a)
{
    struct wlwin *w = &a->win;
    int cw = canvas_w(a), ch = canvas_h(a);
    uint32_t ink = lm_theme.text_dim;
    wlwin_fill(w, SIDE, 0, cw, RULER, lm_theme.bar);
    wlwin_fill(w, SIDE, 0, RULER, ch, lm_theme.bar);
    double step = 1;
    static const double s[] = { 1, 2, 5, 10, 20, 50, 100, 200, 500, 1000, 2000, 5000 };
    for (int i = 0; i < 12; i++) {
        step = s[i];
        if (step * a->zoom >= 56)
            break;
    }
    for (int dir = 0; dir < 2; dir++) {
        double pan = dir ? a->pany : a->panx, from = dir ? RULER : SIDE + RULER, to = dir ? ch : SIDE + cw;
        double fine = step / 5;
        for (long long k = (long long)floor((from - pan) / a->zoom / fine); ; k++) {
            double at = pan + (double)k * fine * a->zoom;
            if (at >= to)
                break;
            if (at < from)
                continue;
            bool big = k % 5 == 0;
            int len = big ? 8 : 4, q = (int)floor(at);
            if (dir)
                wlwin_fill(w, SIDE + RULER - len, q, len, 1, ink);
            else
                wlwin_fill(w, q, RULER - len, 1, len, ink);
            if (!big)
                continue;
            char t[24];
            snprintf(t, sizeof(t), "%lld", llabs(k / 5) * (long long)step);
            if (!dir && q + 3 + wlcard_text_w(t) < to)
                wlwin_text(w, q + 3, 0, t, 1, ink, 0);
            else if (dir)                                   /* down the side the digits stand on each other */
                for (int c = 0; t[c] && q + 2 + (c + 1) * 11 < to; c++) {
                    char one[2] = { t[c], 0 };
                    wlwin_text(w, SIDE + 1, q + 1 + c * 11, one, 1, ink, 0);
                }
        }
    }
    if (on_canvas(a, a->px, a->py)) {
        wlwin_fill(w, (int)a->px, 0, 1, RULER, lm_theme.accent);
        wlwin_fill(w, SIDE, (int)a->py, RULER, 1, lm_theme.accent);
    }
    wlwin_fill(w, SIDE, 0, RULER, RULER, lm_theme.bar);
}

static void paint_canvas(struct app *a)
{
    struct wlwin *w = &a->win;
    int cw = canvas_w(a), ch = canvas_h(a), S = wlwin_scale(w);
    size_t need = (size_t)cw * (size_t)S * (size_t)ch * (size_t)S;
    if (need > a->canvas_n) {
        uint32_t *g = realloc(a->canvas, need * 4);
        if (!g)
            return;
        a->canvas = g;
        a->canvas_n = need;
    }
    struct view v = { a->canvas, cw * S, ch * S, a->zoom * S, (a->panx - SIDE) * S, a->pany * S, S };
    uint32_t desk = 0xff000000u | lm_mix_rgb(lm_theme.background, 0x808890, 0.25);
    for (size_t i = 0; i < need; i++)
        v.px[i] = desk;

    /* the page and its shadow */
    double px0 = bx(&v, 0), py0 = by(&v, 0), px1 = bx(&v, a->doc->w), py1 = by(&v, a->doc->h);
    ov_box(&v, px0 + 4 * S, py0 + 4 * S, px1 + 4 * S, py1 + 4 * S, 0x60000000u, 0);
    int x0 = LM_CLAMP((int)floor(px0 + 0.5), 0, v.w), x1 = LM_CLAMP((int)floor(px1 + 0.5), 0, v.w);
    int y0 = LM_CLAMP((int)floor(py0 + 0.5), 0, v.h), y1 = LM_CLAMP((int)floor(py1 + 0.5), 0, v.h);
    uint32_t bg = a->doc->bg;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            uint32_t c = bg;
            if (bg >> 24 != 255)
                c = ((x / (8 * S) + y / (8 * S)) & 1) ? 0xffffffffu : 0xffd8d8d8u;
            v.px[(size_t)y * (size_t)v.w + (size_t)x] = c;
        }
    if (a->snap) {
        double g = grid_step(a) * 5;
        for (double x = g; x < a->doc->w; x += g)
            if (bx(&v, x) >= 0 && bx(&v, x) < v.w)
                ov_line(&v, bx(&v, x), py0, bx(&v, x), py1, 0x302f7de1u, 1);
        for (double y = g; y < a->doc->h; y += g)
            if (by(&v, y) >= 0 && by(&v, y) < v.h)
                ov_line(&v, px0, by(&v, y), px1, by(&v, y), 0x302f7de1u, 1);
    }

    vd_render(a->doc, v.px, v.w, v.h, v.w, v.k, v.ox, v.oy);
    if (a->shape)
        vd_render_obj(a->shape, v.px, v.w, v.h, v.w, v.k, v.ox, v.oy);

    if (a->drag == D_PENCIL)
        for (int i = 1; i < a->nink; i++)
            ov_line(&v, bx(&v, a->ink[i - 1].x), by(&v, a->ink[i - 1].y), bx(&v, a->ink[i].x), by(&v, a->ink[i].y), a->stroke >> 24 ? a->stroke : 0xff000000u,
                    a->width * a->zoom);

    if (a->typing) {
        struct vd_pt top = { a->at.x, a->at.y - a->tsize * 0.93 }, bot = { a->at.x, a->at.y + a->tsize * 0.24 };
        if (a->edit >= 0)
            vt_caret(a->doc->obj[a->edit]->text, a->caret, &top, &bot);
        ov_line(&v, bx(&v, top.x), by(&v, top.y), bx(&v, bot.x), by(&v, bot.y), 0xffffffffu, 3);
        ov_line(&v, bx(&v, top.x), by(&v, top.y), bx(&v, bot.x), by(&v, bot.y), 0xff2f7de1u, 1.5);
    }

    if (a->pen) {
        struct vd_sub *s = &a->pen->sub[0];
        ov_outline(&v, a->pen);
        if (s->n && a->drag != D_PEN && on_canvas(a, a->px, a->py)) {
            struct vd_pt p = page_point(a, a->px, a->py);
            struct vd_node *l = &s->node[s->n - 1];
            struct vd_obj *o = vd_line(l->p.x, l->p.y, p.x, p.y);
            if (o) {
                o->sub[0].node[0].out = l->out;
                ov_outline(&v, o);
                vd_obj_free(o);
            }
        }
        ov_nodes(&v, a->pen, -1, -1);
    } else if (a->tool == T_NODES) {
        for (int i = 0; i < a->doc->n; i++)
            if (a->doc->obj[i]->sel && !a->doc->obj[i]->text && !a->doc->obj[i]->img) {
                ov_outline(&v, a->doc->obj[i]);
                ov_nodes(&v, a->doc->obj[i], i == a->no ? a->ns : -1, i == a->no ? a->nn : -1);
            }
    } else if (a->tool == T_GRAD) {
        for (int i = 0; i < a->doc->n; i++)
            if (a->doc->obj[i]->sel)
                ov_outline(&v, a->doc->obj[i]);
        double hx[3], hy[3];
        int n = grad_handles(a, hx, hy);
        for (int i = 0; i < n; i++) {
            hx[i] = (hx[i] - SIDE) * S;
            hy[i] *= S;
        }
        for (int i = 1; i < n; i++) {
            ov_line(&v, hx[0], hy[0], hx[i], hy[i], 0xffffffffu, 3);
            ov_line(&v, hx[0], hy[0], hx[i], hy[i], 0xff2f7de1u, 1.5);
        }
        for (int i = 0; i < n; i++)
            if (i)
                ov_dot(&v, hx[i], hy[i], 5, false);
            else
                ov_square(&v, hx[i], hy[i], 5, false);
    } else if (a->tool == T_SELECT) {
        struct vd_box b;
        if (sel_box(a, &b)) {
            double hx[9], hy[9];
            for (int i = 0; i < 9; i++) {
                handle_at_pos(a, &b, i, &hx[i], &hy[i]);
                hx[i] = (hx[i] - SIDE) * S;
                hy[i] *= S;
            }
            ov_box(&v, hx[0], hy[0], hx[4], hy[4], 0, 0xff2f7de1u);
            ov_line(&v, hx[1], hy[1], hx[8], hy[8], 0xff2f7de1u, 1);
            for (int i = 0; i < 8; i++)
                ov_square(&v, hx[i], hy[i], 4, false);
            ov_dot(&v, hx[8], hy[8], 4.5, false);
        }
    }
    if (a->rulers)
        for (int i = 0; i < a->doc->nguide; i++) {
            double at = a->doc->guide[i].at;
            if (a->doc->guide[i].vertical)
                ov_line(&v, bx(&v, at), 0, bx(&v, at), v.h, 0xff12b5cbu, 1);
            else
                ov_line(&v, 0, by(&v, at), v.w, by(&v, at), 0xff12b5cbu, 1);
        }
    if (a->drag != D_NONE && a->moved) {
        if (!isnan(a->snapx))
            ov_line(&v, bx(&v, a->snapx), 0, bx(&v, a->snapx), v.h, 0xffff3d9au, 1);
        if (!isnan(a->snapy))
            ov_line(&v, 0, by(&v, a->snapy), v.w, by(&v, a->snapy), 0xffff3d9au, 1);
    }
    if (a->drag == D_BAND && a->moved) {
        double ax = (fmin(a->sx, a->px) - SIDE) * S, ay = fmin(a->sy, a->py) * S, cx = (fmax(a->sx, a->px) - SIDE) * S, cy = fmax(a->sy, a->py) * S;
        ov_box(&v, ax, ay, cx + 1, cy + 1, 0x302f7de1u, 0xff2f7de1u);
    }
    for (size_t i = 0; i < need; i++)
        v.px[i] &= 0xffffff;
    wlwin_blit_px(w, SIDE, 0, v.px, v.w, v.h, v.w, SIDE, 0, cw, ch);
    if (a->rulers)
        paint_rulers(a);
}

/* ---- the rails -------------------------------------------------------------------------------------------------------------- */

static void ic_select(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    for (int i = 0; i < 11; i++)
        wlwin_fill(w, cx - 4, cy - 7 + i, 1 + (i < 8 ? i : 10 - i), 1, c);
    wlrail_line(w, cx - 1, cy + 2, cx + 2, cy + 7, 2, c);
}

static void ic_nodes(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlrail_line(w, cx - 6, cy + 4, cx, cy - 6, 1, c);
    wlrail_line(w, cx, cy - 6, cx + 6, cy + 4, 1, c);
    wlwin_fill(w, cx - 8, cy + 2, 5, 5, c);
    wlwin_fill(w, cx - 2, cy - 8, 5, 5, c);
    wlwin_fill(w, cx + 4, cy + 2, 5, 5, c);
}

static void ic_pen(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlrail_line(w, cx - 7, cy + 6, cx - 3, cy - 3, 1, c);
    wlrail_line(w, cx - 7, cy + 6, cx + 2, cy + 2, 1, c);
    wlrail_line(w, cx - 3, cy - 3, cx + 3, cy - 7, 2, c);
    wlrail_line(w, cx + 2, cy + 2, cx + 6, cy - 4, 2, c);
    wlrail_line(w, cx + 3, cy - 7, cx + 6, cy - 4, 2, c);
    wlwin_round_fill(w, cx - 3, cy - 1, 4, 4, 2, c);
    (void)bg;
}

static void ic_pencil(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlrail_line(w, cx - 5, cy + 4, cx + 4, cy - 5, 4, c);
    wlrail_line(w, cx - 7, cy + 7, cx - 5, cy + 5, 1, c);
}

static void ic_line(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlrail_line(w, cx - 7, cy + 6, cx + 6, cy - 7, 2, c);
}

static void ic_rect(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlrail_box(w, cx - 8, cy - 6, 16, 12, c);
}

static void ic_ellipse(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 8, cy - 7, 16, 14, 7, c);
    wlwin_round_fill(w, cx - 6, cy - 5, 12, 10, 5, bg);
}

static void ic_poly(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    static const int8_t at[6][2] = { { 0, -8 }, { 7, -3 }, { 4, 6 }, { -5, 6 }, { -8, -3 }, { 0, -8 } };
    for (int i = 0; i < 5; i++)
        wlrail_line(w, cx + at[i][0], cy + at[i][1], cx + at[i + 1][0], cy + at[i + 1][1], 2, c);
}

static void ic_text(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_fill(w, cx - 7, cy - 7, 14, 3, c);
    wlwin_fill(w, cx - 7, cy - 7, 2, 5, c);
    wlwin_fill(w, cx + 5, cy - 7, 2, 5, c);
    wlwin_fill(w, cx - 1, cy - 6, 3, 13, c);
    wlwin_fill(w, cx - 4, cy + 6, 9, 2, c);
}

static void ic_grad(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    for (int i = 0; i < 14; i++)
        wlwin_fill(w, cx - 7 + i, cy - 7, 1, 14, lm_mix_rgb(c, bg, i / 13.0));
    wlrail_box(w, cx - 8, cy - 8, 16, 16, c);
}

static void ic_hand(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    for (int i = 0; i < 4; i++)
        wlwin_round_fill(w, cx - 6 + i * 3, cy - 8 + (i == 0 || i == 3 ? 3 : 0), 2, 10, 1, c);
    wlwin_round_fill(w, cx - 6, cy, 11, 8, 4, c);
    wlrail_line(w, cx - 8, cy - 1, cx - 5, cy + 4, 2, c);
}

static void ic_layers(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    for (int i = 2; i >= 0; i--) {
        int y = cy - 7 + i * 4;
        wlwin_fill(w, cx - 8, y, 16, 6, bg);
        wlrail_box(w, cx - 8, y, 16, 6, c);
    }
}

static void ic_pick(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlrail_line(w, cx - 6, cy + 6, cx + 2, cy - 2, 3, c);
    wlrail_line(w, cx, cy - 6, cx + 6, cy, 2, c);
    wlwin_round_fill(w, cx + 2, cy - 8, 7, 7, 3, c);
}

static void ic_place(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlrail_box(w, cx - 8, cy - 7, 16, 14, c);
    wlwin_round_fill(w, cx + 1, cy - 4, 4, 4, 2, c);
    wlrail_line(w, cx - 7, cy + 5, cx - 2, cy - 1, 2, c);
    wlrail_line(w, cx - 2, cy - 1, cx + 6, cy + 5, 2, c);
}

static void ic_rulers(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_fill(w, cx - 8, cy - 8, 16, 2, c);
    wlwin_fill(w, cx - 8, cy - 8, 2, 16, c);
    for (int i = 0; i < 4; i++) {
        wlwin_fill(w, cx - 4 + i * 4, cy - 6, 1, i % 2 ? 3 : 5, c);
        wlwin_fill(w, cx - 6, cy - 4 + i * 4, i % 2 ? 3 : 5, 1, c);
    }
}

static void ic_smart(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 7, cy - 8, 14, 14, 7, c);         /* a magnet */
    wlwin_round_fill(w, cx - 3, cy - 4, 6, 6, 3, bg);
    wlwin_fill(w, cx - 7, cy - 1, 14, 9, bg);
    wlwin_fill(w, cx - 7, cy - 1, 4, 8, c);
    wlwin_fill(w, cx + 3, cy - 1, 4, 8, c);
    wlwin_fill(w, cx - 7, cy + 3, 14, 1, bg);
}

static void rails(const struct app *a, struct wlrail L[2])
{
    static const char *const tool_tips[T_N] = { N_("Select  V"), N_("Edit nodes  A"), N_("Pen (curves)  P"), N_("Pencil  B"), N_("Line  L"), N_("Rectangle  R"), N_("Ellipse  E"),
                                                N_("Polygon, star  G"), N_("Text  T"), N_("Gradient  D"), N_("Move the view  H"), N_("Pipette  I") };
    static void (*const tool_icons[T_N])(struct wlwin *, int, int, uint32_t, uint32_t) = { ic_select, ic_nodes, ic_pen, ic_pencil, ic_line, ic_rect,
                                                                                         ic_ellipse, ic_poly, ic_text, ic_grad, ic_hand, ic_pick };
    static const char *const act_tips[A_N] = { N_("New  Ctrl+N"), N_("Open  Ctrl+O"), N_("Save  Ctrl+S"), N_("Save as  Ctrl+Shift+S"), N_("Export PNG  Ctrl+E"), N_("Undo  Ctrl+Z"),
                                               N_("Redo  Ctrl+Y"), N_("Layers  Y"), N_("Help  F1"),
                                               N_("Place a picture  Ctrl+I"), N_("Rulers and guides  Ctrl+R"), N_("Catch on objects  N") };
    static void (*const act_icons[A_N])(struct wlwin *, int, int, uint32_t, uint32_t) = { wlrail_ic_new, wlrail_ic_open, wlrail_ic_save, wlrail_ic_saveas,
                                                                                        wlrail_ic_down, wlrail_ic_undo, wlrail_ic_redo, ic_layers, NULL,
                                                                                        ic_place, ic_rulers, ic_smart };
    memset(L, 0, 2 * sizeof(*L));
    L[0].y1 = L[1].y1 = canvas_h(a);
    L[1].x = a->win.bw - SIDE;
    L[0].n = T_N;
    for (int i = 0; i < T_N; i++)
        L[0].it[i] = (struct wlrail_item){ .tip = tool_tips[i], .icon = tool_icons[i], .base = lm_theme.btn_slate, .lite = lm_theme.btn_blue_lit, .show = true,
                                           .lit = (int)a->tool == i };
    L[1].n = A_N;
    for (int i = 0; i < A_N; i++)
        L[1].it[i] = (struct wlrail_item){ .tip = act_tips[i], .icon = act_icons[i], .text = i == A_HELP ? "?" : NULL, .show = true,
                                           .lit = (i == A_LAYERS && a->layers) || (i == A_RULERS && a->rulers) || (i == A_SMART && a->smart), .base = i < A_UNDO ? lm_theme.btn_teal : i == A_HELP ? lm_theme.btn_rose : lm_theme.btn_slate,
                                           .lite = i < A_UNDO ? lm_theme.btn_teal_lit : i == A_HELP ? lm_theme.btn_rose_lit : lm_theme.btn_slate_lit,
                                           .idle = (i == A_UNDO && !a->nundo) || (i == A_REDO && !a->nredo), .gap = i == A_UNDO || i == A_LAYERS || i == A_PLACE, .bottom = i == A_HELP };
}

/* ---- the dump and the picture ----------------------------------------------------------------------------------------------- */

static void write_dump(struct app *a)
{
    if (!g_dump)
        return;
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%.*s.new", PATH_MAX - 8, g_dump);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    fprintf(f, "state tool=%d objs=%d selected=%d undo=%d redo=%d unsaved=%d prompt=%d zoom=%d panx=%d pany=%d w=%d h=%d pen=%d lost=%d typing=%d\n", a->tool, a->doc->n,
            nselected(a), a->nundo, a->nredo, unsaved(a), a->prompt, (int)(a->zoom * 1000 + 0.5), (int)floor(a->panx + 0.5), (int)floor(a->pany + 0.5), a->doc->w,
            a->doc->h, a->pen ? a->pen->sub[0].n : 0, a->lost, a->typing);
    for (int i = 0; i < a->doc->n; i++) {
        const struct vd_obj *o = a->doc->obj[i];
        struct vd_box b = { 0 };
        vd_bounds(o, &b);
        int nodes = 0;
        for (int k = 0; k < o->nsub; k++)
            nodes += o->sub[k].n;
        char fc[16], sc[16];
        vd_color_text(o->fill, fc, sizeof(fc));
        vd_color_text(o->stroke, sc, sizeof(sc));
        fprintf(f, "obj %d %d %d %d %d nodes=%d sel=%d group=%d fill=%s stroke=%s width=%g\n", i, (int)floor(b.x0 + 0.5), (int)floor(b.y0 + 0.5),
                (int)floor(b.x1 + 0.5), (int)floor(b.y1 + 0.5), nodes, o->sel, o->group, fc, sc, o->width);
        if (o->grad.type) {
            char c0[16], c1[16];
            vd_color_text(o->grad.stop[0].c, c0, sizeof(c0));
            vd_color_text(o->grad.stop[o->grad.n - 1].c, c1, sizeof(c1));
            fprintf(f, "grad%d %d %d %s %s %d %d %d %d\n", i, o->grad.type, o->grad.n, c0, c1, (int)floor(o->grad.m.e + 0.5), (int)floor(o->grad.m.f + 0.5),
                    (int)floor(o->grad.m.e + o->grad.m.a + 0.5), (int)floor(o->grad.m.f + o->grad.m.b + 0.5));
        }
        if (o->ndash)
            fprintf(f, "dash%d %d\n", i, dash_kind(o->dash, o->ndash));
        if (o->sgrad.type)
            fprintf(f, "sgrad%d %d %d\n", i, o->sgrad.type, o->sgrad.n);
        if (o->text) {
            fprintf(f, "text%d ", i);
            for (const char *t = o->text->s; *t; t++)
                if (*t == '\n')
                    fputs("\\n", f);
                else
                    fputc(*t, f);
            fprintf(f, "\nfont%d %g %d %d %d %s\n", i, o->text->size, o->text->bold, o->text->italic, o->text->align, o->text->family);
        }
    }
    if (a->tool == T_GRAD)
        for (int i = 0; i < GB_N; i++) {
            struct rect r = gb_rect(i);
            fprintf(f, "gbtn%d %d %d %d %d\n", i, r.x, r.y, r.w, r.h);
        }
    if (align_strip(a))
        for (int i = 0; i < al_count(a); i++) {
            struct rect r = al_rect(a, i);
            fprintf(f, "abtn%d %d %d %d %d\n", i, r.x, r.y, r.w, r.h);
        }
    fprintf(f, "layers %d %d\n", a->doc->nlayer, a->doc->active);
    for (int l = 0; l < a->doc->nlayer; l++)
        fprintf(f, "layer%d %d %d %d %s\n", l, a->doc->layer[l].hidden, a->doc->layer[l].locked, layer_count(a, l), a->doc->layer[l].name);
    for (int i = 0; i < a->doc->n; i++)
        fprintf(f, "olayer%d %d\n", i, a->doc->obj[i]->layer);
    if (a->layers) {
        for (int r = 0; r < layer_vis(a); r++) {
            struct rect q = layer_row(a, r);
            fprintf(f, "lrow%d %d %d %d %d\n", a->doc->nlayer - 1 - layer_top(a) - r, q.x, q.y, q.w, q.h);
        }
        for (int i = 0; i < LB_N; i++) {
            struct rect q = layer_button(a, i);
            fprintf(f, "lbtn%d %d %d %d %d\n", i, q.x, q.y, q.w, q.h);
        }
    }
    for (int i = 0; i < a->doc->n; i++)
        if (a->doc->obj[i]->img)
            fprintf(f, "image%d %d %d\n", i, a->doc->obj[i]->img->w, a->doc->obj[i]->img->h);
        else if (a->doc->obj[i]->rr.on)
            fprintf(f, "corner%d %g\n", i, a->doc->obj[i]->rr.r);
    fprintf(f, "view rulers=%d smart=%d\n", a->rulers, a->smart);
    for (int i = 0; i < a->doc->nguide; i++)
        fprintf(f, "guide%d %c %d\n", i, a->doc->guide[i].vertical ? 'v' : 'h', (int)floor(a->doc->guide[i].at + 0.5));
    if (align_strip(a))
        for (int i = 0; i < TR_N; i++) {
            struct rect r = tr_rect(a, i);
            fprintf(f, "tbtn%d %d %d %d %d\n", i, r.x, r.y, r.w, r.h);
        }
    if (corner_strip(a)) {
        struct rect r = corner_rect(a);
        fprintf(f, "cslider %d %d %d %d\n", r.x, r.y, r.w, r.h);
    }
    {
        struct rect r = op_rect(a, OP_DASH);
        fprintf(f, "obtn-dash %d %d %d %d\n", r.x, r.y, r.w, r.h);
    }
    if (a->prompt == P_HELP) {
        struct wlcard c;
        int nb;
        card_rect(a, &c, &nb);
        wlhelp_dump(&a->help, f, &c);
    }
    fprintf(f, "path %s\n", a->path);
    fprintf(f, "msg %s\n", a->msg);
    if (a->prompt != P_NONE) {
        struct wlcard c;
        int nb;
        card_rect(a, &c, &nb);
        for (int k = 0; k < nb; k++) {
            int x, y, bw, bh;
            wlcard_button_rect(&c, k, nb, &x, &y, &bw, &bh);
            fprintf(f, "cbtn %d %d %d %d %d\n", k, x, y, bw, bh);
        }
        fprintf(f, "field %s\n", a->field);
    }
    if (fclose(f) == 0)
        rename(tmp, g_dump);
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    if (!a->fitted && w->bw > 0) {
        fit(a);
        a->fitted = true;
    }
    wlwin_fill(w, 0, 0, w->bw, w->bh, lm_theme.background);
    paint_canvas(a);
    paint_strip(a);
    paint_align(a);
    paint_grad_strip(a);
    paint_corners(a);
    paint_layers(a);
    paint_bar(a);
    struct wlrail L[2];
    rails(a, L);
    int64_t now = wlrail_now();
    for (int i = 0; i < 2; i++)
        wlrail_paint(w, &L[i], &a->an[i], a->hover[i], now, lm_theme.bar, lm_theme.bar, lm_theme.accent, lm_theme.text);
    if (a->prompt != P_NONE)
        paint_card(a);
    write_dump(a);
}

/* ---- the pointer on the canvas ---------------------------------------------------------------------------------------------- */

static bool node_hit(struct app *a, double x, double y, int *which)
{
    /* handles first (they can lie on the node), of the selected objects, top first */
    for (int i = a->doc->n - 1; i >= 0; i--) {
        struct vd_obj *o = a->doc->obj[i];
        if (!o->sel || o->text || o->img)
            continue;
        for (int pass = 0; pass < 2; pass++)
            for (int s = 0; s < o->nsub; s++)
                for (int j = 0; j < o->sub[s].n; j++) {
                    struct vd_node *n = &o->sub[s].node[j];
                    for (int k = 0; k < (pass ? 1 : 2); k++) {
                        struct vd_pt p = pass ? n->p : k ? n->out : n->in;
                        if (!pass && fabs(p.x - n->p.x) + fabs(p.y - n->p.y) < 1e-6)
                            continue;
                        if (fabs(wx(a, p.x) - x) <= 6 && fabs(wy(a, p.y) - y) <= 6) {
                            a->no = i;
                            a->ns = s;
                            a->nn = j;
                            *which = pass ? -1 : k;
                            return true;
                        }
                    }
                }
    }
    return false;
}

static void begin_drag(struct app *a, enum drag d)
{
    a->drag = d;
    a->moved = a->pushed = false;
    a->sx = a->lx = a->px;
    a->sy = a->ly = a->py;
    if (d == D_MOVE || d == D_SCALE || d == D_ROTATE || d == D_NODE || d == D_HANDLE || d == D_GLINE || d == D_GHANDLE || d == D_STOP || d == D_GUIDE || d == D_CORNER) {
        vd_doc_free(a->before);
        a->before = vd_doc_copy(a->doc);
        sel_box(a, &a->sbox);
    }
}

/* The first real movement of a drag that changes objects: now it is a step of the history. */
static void changing(struct app *a)
{
    if (a->pushed || !a->before)
        return;
    a->pushed = true;
    push(a->undo, &a->nundo, vd_doc_copy(a->before));
    clear_stack(a->redo, &a->nredo);
    a->change++;
}

/* The guide under the pointer (only when the rulers show them), -1: none. */
static int guide_at(const struct app *a, double px, double py)
{
    for (int i = a->rulers ? a->doc->nguide - 1 : -1; i >= 0; i--)
        if (fabs(a->doc->guide[i].vertical ? wx(a, a->doc->guide[i].at) - px : wy(a, a->doc->guide[i].at) - py) <= 4)
            return i;
    return -1;
}

/* A drag from a ruler makes a guide; a press on one (on empty paper) takes it. */
static bool press_guide(struct app *a)
{
    if (!a->rulers)
        return false;
    bool top = a->py < RULER, left = a->px < SIDE + RULER;
    if (top || left) {
        if (top && left)
            return true;
        if (a->doc->nguide >= VD_MAX_GUIDES) {
            say(a, tr("No room for another guide"));
            return true;
        }
        a->guide = a->doc->nguide;
        begin_drag(a, D_GUIDE);
        a->before->nguide = a->doc->nguide;
        a->doc->guide[a->doc->nguide].vertical = left;
        a->doc->guide[a->doc->nguide].at = left ? dx_(a, a->px) : dy_(a, a->py);
        a->doc->nguide++;
        return true;
    }
    int i = a->tool == T_SELECT && handle_at(a, a->px, a->py) < 0 && object_at(a, a->px, a->py) < 0 ? guide_at(a, a->px, a->py) : -1;
    if (i < 0)
        return false;
    a->guide = i;
    begin_drag(a, D_GUIDE);
    return true;
}

/* The pipette: an object's look goes to the selected ones and to new objects; from a picture or bare paper, one colour (Shift: the stroke). */
static void pick_style(struct app *a, bool shift)
{
    int i = object_at(a, a->px, a->py);
    const struct vd_obj *o = i >= 0 ? a->doc->obj[i] : NULL;
    double x = dx_(a, a->px), y = dy_(a, a->py);
    uint32_t c = x >= 0 && y >= 0 && x < a->doc->w && y < a->doc->h ? a->doc->bg : 0;
    if (!o || o->img) {
        if (o && !vd_image_colour(o, x, y, &c))
            return;
        if (!(c >> 24)) {
            say(a, tr("Nothing to take a colour from here"));
            return;
        }
        char t[16];
        vd_color_text(c, t, sizeof(t));
        set_style(a, shift ? ST_STROKE : ST_FILL, c, 0);
        say(a, tr("%s colour %s"), shift ? tr("Stroke") : tr("Fill"), t);
        return;
    }
    a->fill = o->fill;
    a->stroke = o->stroke;
    a->width = o->width;
    a->opacity = o->opacity;
    a->round = o->round;
    a->dash = LM_MAX(dash_kind(o->dash, o->ndash), 0);
    struct vd_box from, to;
    bool kept = false;
    for (int k = 0; k < a->doc->n; k++) {
        struct vd_obj *t = a->doc->obj[k];
        if (!t->sel || k == i || t->img || !vd_usable(a->doc, t))
            continue;
        if (!kept)
            remember(a);
        kept = true;
        o = a->doc->obj[i];
        t = a->doc->obj[k];
        t->fill = o->fill;
        t->stroke = o->stroke;
        t->width = o->width;
        t->opacity = o->opacity;
        t->round = o->round;
        t->ndash = o->ndash;
        t->dash_off = o->dash_off;
        memcpy(t->dash, o->dash, sizeof(t->dash));
        t->grad = o->grad;
        t->sgrad = o->sgrad;
        /* a gradient is laid from one box into the other */
        if (vd_bounds(o, &from) && vd_bounds(t, &to)) {
            double kx = (to.x1 - to.x0) / fmax(from.x1 - from.x0, 1e-6), ky = (to.y1 - to.y0) / fmax(from.y1 - from.y0, 1e-6);
            struct vd_grad *g[2] = { &t->grad, &t->sgrad };
            for (int j = 0; j < 2; j++) {
                struct vd_mat *m = &g[j]->m;
                if (!g[j]->type)
                    continue;
                *m = (struct vd_mat){ m->a * kx, m->b * ky, m->c * kx, m->d * ky, to.x0 + (m->e - from.x0) * kx, to.y0 + (m->f - from.y0) * ky };
            }
        }
    }
    say(a, kept ? tr("The look is on the selection") : tr("New objects get this look"));
}

static void press_canvas(struct app *a, uint32_t time_ms)
{
    bool shift = a->win.mods & LM_MOD_SHIFT;
    bool dbl = time_ms - a->click_ms < (uint32_t)lm_metrics.double_click_ms && fabs(a->px - a->click_x) < 5 && fabs(a->py - a->click_y) < 5;
    a->click_ms = dbl ? 0 : time_ms;
    a->click_x = a->px;
    a->click_y = a->py;
    a->snapx = a->snapy = NAN;
    if (a->tool != T_HAND && press_guide(a)) {
        a->win.redraw = true;
        return;
    }
    struct vd_pt p = page_point(a, a->px, a->py);
    bool makes = a->tool == T_PEN || a->tool == T_PENCIL || a->tool == T_LINE || a->tool == T_RECT || a->tool == T_ELLIPSE || a->tool == T_POLY;
    if (a->tool == T_TEXT && !a->typing) {
        int i = object_at(a, a->px, a->py);
        makes = i < 0 || !a->doc->obj[i]->text;
    }
    if (makes && !can_draw(a))
        return;
    switch (a->tool) {
    case T_PICK:
        pick_style(a, shift);
        break;
    case T_HAND:
        begin_drag(a, D_PAN);
        break;
    case T_GRAD: {
        double hx[3], hy[3];
        for (int k = grad_handles(a, hx, hy) - 1; k >= 0; k--)
            if (fabs(a->px - hx[k]) <= 7 && fabs(a->py - hy[k]) <= 7) {
                a->handle = k;
                begin_drag(a, D_GHANDLE);
                return;
            }
        int i = object_at(a, a->px, a->py);
        if (i >= 0 && !a->doc->obj[i]->sel) {
            if (!shift)
                select_none(a);
            select_obj(a, i, true);
            a->stop = 0;
        }
        if (nselected(a))
            begin_drag(a, D_GLINE);                 /* a drag (also from beside the object) draws the gradient's line */
        break;
    }
    case T_SELECT: {
        int h = handle_at(a, a->px, a->py);
        if (h >= 0) {
            a->handle = h;
            begin_drag(a, h == 8 ? D_ROTATE : D_SCALE);
            break;
        }
        int i = object_at(a, a->px, a->py);
        if (i < 0) {
            if (!shift)
                select_none(a);
            begin_drag(a, D_BAND);
            break;
        }
        if (dbl && a->doc->obj[i]->text) {
            text_begin(a, i, a->px, a->py);
            break;
        }
        if (shift) {
            select_obj(a, i, !a->doc->obj[i]->sel);
            break;
        }
        if (!a->doc->obj[i]->sel) {
            select_none(a);
            select_obj(a, i, true);
        }
        begin_drag(a, D_MOVE);
        break;
    }
    case T_NODES: {
        int which;
        if (node_hit(a, a->px, a->py, &which)) {
            if (which < 0 && dbl) {
                remember(a);
                a->doc->obj[a->no]->rr.on = false;
                vd_toggle_smooth(&a->doc->obj[a->no]->sub[a->ns], a->nn);
                break;
            }
            a->handle = which;
            begin_drag(a, which < 0 ? D_NODE : D_HANDLE);
            break;
        }
        int i = object_at(a, a->px, a->py);
        int s, seg;
        double t;
        if (dbl && i >= 0 && a->doc->obj[i]->sel && !a->doc->obj[i]->text && !a->doc->obj[i]->img && vd_nearest(a->doc->obj[i], dx_(a, a->px), dy_(a, a->py), 6 / a->zoom + a->doc->obj[i]->width / 2, &s, &seg, &t)) {
            remember(a);
            a->doc->obj[i]->rr.on = false;
            int n = vd_split(&a->doc->obj[i]->sub[s], seg, t);
            if (n >= 0) {
                a->no = i;
                a->ns = s;
                a->nn = n;
            }
            break;
        }
        a->no = -1;
        if (i < 0 || !shift)
            select_none(a);
        if (i >= 0)
            a->doc->obj[i]->sel = true;             /* (one object of a group can be reshaped by itself) */
        if (i >= 0 && a->doc->obj[i]->text)
            say(a, tr("Ctrl+Shift+P turns a text into a path"));
        break;
    }
    case T_PEN: {
        if (!a->pen) {
            a->pen = vd_obj_new();
            if (!a->pen || !vd_sub_add(a->pen)) {
                vd_obj_free(a->pen);
                a->pen = NULL;
                break;
            }
            select_none(a);
        }
        struct vd_sub *s = &a->pen->sub[0];
        if (s->n > 1 && fabs(wx(a, s->node[0].p.x) - a->px) <= 7 && fabs(wy(a, s->node[0].p.y) - a->py) <= 7) {
            pen_finish(a, true);
            break;
        }
        if (dbl && s->n > 1) {
            pen_finish(a, false);
            break;
        }
        vd_node_add(s, p.x, p.y);
        begin_drag(a, D_PEN);
        break;
    }
    case T_TEXT: {
        int i = object_at(a, a->px, a->py);
        if (i >= 0 && a->doc->obj[i]->text && a->typing && i == a->edit) {
            a->caret = vt_index_at(a->doc->obj[i]->text, dx_(a, a->px), dy_(a, a->py));
            break;
        }
        struct vd_obj *o = i >= 0 && a->doc->obj[i]->text ? a->doc->obj[i] : NULL;
        text_finish(a);                             /* (an empty one going away moves the others down) */
        for (i = a->doc->n - 1; i >= 0 && a->doc->obj[i] != o; i--)
            ;
        text_begin(a, o ? i : -1, a->px, a->py);
        break;
    }
    case T_PENCIL:
        a->nink = 0;
        select_none(a);
        begin_drag(a, D_PENCIL);
        break;
    default:
        select_none(a);
        begin_drag(a, D_SHAPE);
        break;
    }
    a->win.redraw = true;
}

static void ink_add(struct app *a)
{
    struct vd_pt p = { dx_(a, a->px), dy_(a, a->py) };
    if (a->nink && hypot(p.x - a->ink[a->nink - 1].x, p.y - a->ink[a->nink - 1].y) * a->zoom < 1.5)
        return;
    if (a->nink == a->capink) {
        int cap = a->capink ? a->capink * 2 : 256;
        struct vd_pt *g = a->nink < 20000 ? realloc(a->ink, (size_t)cap * sizeof(*g)) : NULL;
        if (!g)
            return;
        a->ink = g;
        a->capink = cap;
    }
    a->ink[a->nink++] = p;
}

static void drag_shape(struct app *a)
{
    bool shift = a->win.mods & LM_MOD_SHIFT, ctrl = a->win.mods & LM_MOD_CTRL;
    struct vd_pt p0 = page_point(a, a->sx, a->sy), p1 = page_point(a, a->px, a->py);
    double dx = p1.x - p0.x, dy = p1.y - p0.y;
    vd_obj_free(a->shape);
    a->shape = NULL;
    if (a->tool == T_LINE) {
        if (shift) {
            double len = hypot(dx, dy), ang = round(atan2(dy, dx) / (M_PI / 4)) * (M_PI / 4);
            dx = cos(ang) * len;
            dy = sin(ang) * len;
        }
        if (hypot(dx, dy) * a->zoom >= 3 && (a->shape = vd_line(p0.x, p0.y, p0.x + dx, p0.y + dy)))
            style_new(a, a->shape, true);
        return;
    }
    if (a->tool == T_POLY) {
        double r = hypot(dx, dy), ang = atan2(dy, dx);
        if (shift)
            ang = -M_PI / 2;
        if (r * a->zoom >= 3 && (a->shape = vd_polygon(p0.x, p0.y, r, ang, a->sides, a->star, 0.45)))
            style_new(a, a->shape, false);
        return;
    }
    if (shift) {
        double m = fmax(fabs(dx), fabs(dy));
        dx = dx < 0 ? -m : m;
        dy = dy < 0 ? -m : m;
    }
    double x = fmin(p0.x, p0.x + dx), y = fmin(p0.y, p0.y + dy), w = fabs(dx), h = fabs(dy);
    if (ctrl) {
        x = p0.x - w;
        y = p0.y - h;
        w *= 2;
        h *= 2;
    }
    if (w * a->zoom < 3 || h * a->zoom < 3)
        return;
    a->shape = a->tool == T_RECT ? vd_rrect_make(x, y, w, h, a->corner) : vd_ellipse(x + w / 2, y + h / 2, w / 2, h / 2);
    if (a->shape)
        style_new(a, a->shape, false);
}

/* Every selected object again from how it was, through `m`. */
static void apply_to_selection(struct app *a, struct vd_mat m)
{
    for (int i = 0; i < a->doc->n && a->before && i < a->before->n; i++) {
        if (!a->doc->obj[i]->sel)
            continue;
        struct vd_obj *o = vd_obj_copy(a->before->obj[i]);
        if (!o)
            continue;
        vd_transform(o, m);
        o->sel = true;
        vd_obj_free(a->doc->obj[i]);
        a->doc->obj[i] = o;
    }
}

static void corner_drag(struct app *a);

static void motion_canvas(struct app *a)
{
    if (a->drag == D_NONE) {
        if (a->pen)
            a->win.redraw = true;
        return;
    }
    if (hypot(a->px - a->sx, a->py - a->sy) > 3)
        a->moved = true;
    bool shift = a->win.mods & LM_MOD_SHIFT, ctrl = a->win.mods & LM_MOD_CTRL;
    a->snapx = a->snapy = NAN;
    switch (a->drag) {
    case D_GUIDE: {
        if (!a->moved || a->guide >= a->doc->nguide)
            break;
        changing(a);
        bool v = a->doc->guide[a->guide].vertical;
        struct vd_pt p = page_point(a, a->px, a->py);
        a->doc->guide[a->guide].at = v ? p.x : p.y;
        break;
    }
    case D_CORNER:
        corner_drag(a);
        break;
    case D_PAN:
        a->panx += a->px - a->lx;
        a->pany += a->py - a->ly;
        break;
    case D_MOVE: {
        if (!a->moved)
            break;
        changing(a);
        double dx = (a->px - a->sx) / a->zoom, dy = (a->py - a->sy) / a->zoom;
        if (shift) {
            if (fabs(dx) > fabs(dy))
                dy = 0;
            else
                dx = 0;
        }
        if (a->snap) {                              /* the box's corner goes to the grid */
            double g = grid_step(a);
            if (dx != 0)
                dx = round((a->sbox.x0 + dx) / g) * g - a->sbox.x0;
            if (dy != 0)
                dy = round((a->sbox.y0 + dy) / g) * g - a->sbox.y0;
        }
        if (a->smart) {
            if (dx != 0 || !shift)
                catch_move(a, true, a->sbox.x0, a->sbox.x1, &dx);
            if (dy != 0 || !shift)
                catch_move(a, false, a->sbox.y0, a->sbox.y1, &dy);
        }
        apply_to_selection(a, (struct vd_mat){ 1, 0, 0, 1, dx, dy });
        break;
    }
    case D_SCALE: {
        if (!a->moved)
            break;
        changing(a);
        static const int hx[8] = { -1, 0, 1, 1, 1, 0, -1, -1 }, hy[8] = { -1, -1, -1, 0, 1, 1, 1, 0 };
        int h = a->handle;
        struct vd_box b = a->sbox;
        struct vd_pt p = page_point(a, a->px, a->py);
        double fx = ctrl ? (b.x0 + b.x1) / 2 : hx[h] < 0 ? b.x1 : b.x0, fy = ctrl ? (b.y0 + b.y1) / 2 : hy[h] < 0 ? b.y1 : b.y0;
        double mx = hx[h] < 0 ? b.x0 : b.x1, my = hy[h] < 0 ? b.y0 : b.y1;
        double kx = hx[h] && fabs(mx - fx) > 1e-6 ? (p.x - fx) / (mx - fx) : 1, ky = hy[h] && fabs(my - fy) > 1e-6 ? (p.y - fy) / (my - fy) : 1;
        if (shift && hx[h] && hy[h])
            kx = ky = fabs(kx) > fabs(ky) ? kx : ky;
        if (fabs(kx) < 0.001)
            kx = 0.001;
        if (fabs(ky) < 0.001)
            ky = 0.001;
        apply_to_selection(a, (struct vd_mat){ kx, 0, 0, ky, fx - kx * fx, fy - ky * fy });
        break;
    }
    case D_ROTATE: {
        if (!a->moved)
            break;
        changing(a);
        double cx = (a->sbox.x0 + a->sbox.x1) / 2, cy = (a->sbox.y0 + a->sbox.y1) / 2;
        double ang = atan2(a->py - wy(a, cy), a->px - wx(a, cx)) - atan2(a->sy - wy(a, cy), a->sx - wx(a, cx));
        if (shift)
            ang = round(ang / (M_PI / 12)) * (M_PI / 12);
        double co = cos(ang), si = sin(ang);
        apply_to_selection(a, (struct vd_mat){ co, si, -si, co, cx - co * cx + si * cy, cy - si * cx - co * cy });
        say(a, tr("%.0f degrees"), ang * 180 / M_PI);
        break;
    }
    case D_NODE:
    case D_HANDLE: {
        if (!a->moved || a->no < 0 || a->no >= a->doc->n)
            break;
        changing(a);
        a->doc->obj[a->no]->rr.on = false;
        struct vd_node *n = &a->doc->obj[a->no]->sub[a->ns].node[a->nn];
        struct vd_pt p = page_point(a, a->px, a->py);
        if (a->drag == D_NODE) {
            double dx = p.x - n->p.x, dy = p.y - n->p.y;
            n->p = p;
            n->in.x += dx;
            n->in.y += dy;
            n->out.x += dx;
            n->out.y += dy;
            break;
        }
        struct vd_pt *held = a->handle ? &n->out : &n->in, *other = a->handle ? &n->in : &n->out;
        *held = p;
        double len = hypot(p.x - n->p.x, p.y - n->p.y);
        if (n->smooth && !ctrl && len > 1e-6) {
            double ol = hypot(other->x - n->p.x, other->y - n->p.y);
            other->x = n->p.x - (p.x - n->p.x) / len * ol;
            other->y = n->p.y - (p.y - n->p.y) / len * ol;
        } else if (ctrl) {
            n->smooth = false;                      /* Ctrl breaks the pair */
        }
        break;
    }
    case D_PEN: {
        if (!a->moved || !a->pen)
            break;
        struct vd_node *n = &a->pen->sub[0].node[a->pen->sub[0].n - 1];
        struct vd_pt p = page_point(a, a->px, a->py);
        n->out = p;
        n->in = (struct vd_pt){ 2 * n->p.x - p.x, 2 * n->p.y - p.y };
        n->smooth = true;
        break;
    }
    case D_GLINE: {
        if (!a->moved)
            break;
        changing(a);
        struct vd_pt p0 = page_point(a, a->sx, a->sy), p1 = page_point(a, a->px, a->py);
        double dx = p1.x - p0.x, dy = p1.y - p0.y, r = hypot(dx, dy);
        if (r < 1e-6)
            break;
        if (shift) {
            double ang = round(atan2(dy, dx) / (M_PI / 4)) * (M_PI / 4);
            dx = cos(ang) * r;
            dy = sin(ang) * r;
        }
        for (int i = 0; i < a->doc->n; i++) {
            struct vd_obj *o = a->doc->obj[i];
            if (!o->sel)
                continue;
            struct vd_grad *g = gradof(a, o);
            if (!g->type)
                grad_start(a, o, a->gtype);
            g->m = g->type == VD_RADIAL ? (struct vd_mat){ r, 0, 0, r, p0.x, p0.y } : (struct vd_mat){ dx, dy, -dy, dx, p0.x, p0.y };
        }
        break;
    }
    case D_GHANDLE: {
        int i = graded(a);
        if (!a->moved || i < 0)
            break;
        changing(a);
        struct vd_grad *g = gradof(a, a->doc->obj[i]);
        struct vd_pt p = page_point(a, a->px, a->py);
        struct vd_mat *m = &g->m;
        if (g->type == VD_RADIAL) {
            if (a->handle == 0) {
                m->e = p.x;
                m->f = p.y;
            } else if (a->handle == 1) {
                m->a = p.x - m->e;
                m->b = p.y - m->f;
            } else {
                m->c = p.x - m->e;
                m->d = p.y - m->f;
            }
        } else {
            double x0 = a->handle ? m->e : p.x, y0 = a->handle ? m->f : p.y;
            double x1 = a->handle ? p.x : m->e + m->a, y1 = a->handle ? p.y : m->f + m->b;
            *m = (struct vd_mat){ x1 - x0, y1 - y0, y0 - y1, x1 - x0, x0, y0 };
        }
        break;
    }
    case D_STOP: {
        int i = graded(a);
        if (!a->moved || i < 0)
            break;
        struct vd_grad g = *gradof(a, a->doc->obj[i]);
        int k = LM_CLAMP(a->stop, 0, g.n - 1);
        struct rect r = gb_rect(GB_RAMP);
        changing(a);
        g.stop[k].at = LM_CLAMP((a->px - r.x) / (r.w - 1), k ? g.stop[k - 1].at : 0.0, k + 1 < g.n ? g.stop[k + 1].at : 1.0);
        grad_share(a, &g);
        break;
    }
    case D_PENCIL:
        ink_add(a);
        break;
    case D_SHAPE:
        drag_shape(a);
        break;
    default:
        break;
    }
    a->lx = a->px;
    a->ly = a->py;
    a->win.redraw = true;
}

static void release_canvas(struct app *a)
{
    enum drag d = a->drag;
    if (d == D_NONE)
        return;
    a->drag = D_NONE;
    a->win.redraw = true;
    if (d == D_GUIDE && a->guide < a->doc->nguide) {
        /* let go on the ruler or off the drawing area: the guide goes away (a click on a ruler makes none) */
        bool v = a->doc->guide[a->guide].vertical, gone = v ? a->px < SIDE + RULER || a->px >= SIDE + canvas_w(a) : a->py < RULER || a->py >= canvas_h(a);
        if (gone) {
            changing(a);
            memmove(&a->doc->guide[a->guide], &a->doc->guide[a->guide + 1], (size_t)(a->doc->nguide - a->guide - 1) * sizeof(a->doc->guide[0]));
            a->doc->nguide--;
        } else if (!a->pushed && a->before && a->doc->nguide > a->before->nguide) {
            changing(a);
        }
    } else if (d == D_BAND && a->moved) {
        double x0 = dx_(a, fmin(a->sx, a->px)), x1 = dx_(a, fmax(a->sx, a->px)), y0 = dy_(a, fmin(a->sy, a->py)), y1 = dy_(a, fmax(a->sy, a->py));
        for (int i = 0; i < a->doc->n; i++) {
            struct vd_box b;
            if (vd_usable(a->doc, a->doc->obj[i]) && vd_bounds(a->doc->obj[i], &b) && b.x0 >= x0 && b.x1 <= x1 && b.y0 >= y0 && b.y1 <= y1)
                select_obj(a, i, true);
        }
    } else if (d == D_SHAPE) {
        struct vd_obj *o = a->shape;
        a->shape = NULL;
        take(a, o);
    } else if (d == D_PENCIL) {
        ink_add(a);
        struct vd_obj *o = vd_freehand(a->ink, a->nink, 1.5 / a->zoom);
        if (o) {
            style_new(a, o, !o->sub[0].closed);
            take(a, o);
        }
    }
    vd_doc_free(a->before);
    a->before = NULL;
}

/* ---- buttons ---------------------------------------------------------------------------------------------------------------- */

static void action(struct app *a, int i)
{
    switch (i) {
    case A_NEW: leave(a, AF_NEW); break;
    case A_OPEN: leave(a, AF_OPEN); break;
    case A_SAVE: do_save(a, false); break;
    case A_SAVEAS: do_save(a, true); break;
    case A_EXPORT: open_prompt(a, P_EXPORT); break;
    case A_UNDO: pen_finish(a, false); step_history(a, false); break;
    case A_REDO: pen_finish(a, false); step_history(a, true); break;
    case A_PLACE: open_prompt(a, P_PLACE); break;
    case A_RULERS:
        a->rulers = !a->rulers;
        strip_y = a->rulers ? RULER + 6 : 6;
        say(a, a->rulers ? tr("Drag from a ruler for a guide; drop it back to remove it") : tr("Rulers off"));
        a->win.redraw = true;
        break;
    case A_SMART:
        a->smart = !a->smart;
        say(a, a->smart ? tr("Points catch on objects, guides and the page") : tr("Catching is off"));
        a->win.redraw = true;
        break;
    case A_LAYERS:
        a->layers = !a->layers;
        layer_show(a);
        break;
    case A_HELP: open_prompt(a, P_HELP); break;
    default: break;
    }
    a->win.redraw = true;
}

static bool press_bar(struct app *a, uint32_t button)
{
    if (a->py < a->win.bh - BAR_H)
        return false;
    uint32_t fill, stroke;
    double width, opacity;
    bool round_;
    shown_style(a, &fill, &stroke, &width, &opacity, &round_);
    for (int i = 0; i < NPAL; i++)
        if (in(pal_rect(a, i), a->px, a->py))
            set_style(a, button == BTN_RIGHT ? ST_STROKE : ST_FILL, 0xff000000u | PALETTE[i], 0);
    if (button == BTN_LEFT) {
        if (in(op_rect(a, OP_DASH), a->px, a->py)) {
            set_style(a, ST_DASH, 0, (shown_dash(a) + 1) % NDASHES);
        } else if (in(op_rect(a, OP_FILL_NONE), a->px, a->py) || in(op_rect(a, OP_STROKE_NONE), a->px, a->py)) {
            a->color_stroke = in(op_rect(a, OP_STROKE_NONE), a->px, a->py);
            open_prompt(a, P_COLOR);
        } else if (in(op_rect(a, OP_FILL_HEX), a->px, a->py)) {
            set_style(a, ST_FILL, 0, 0);
        } else if (in(op_rect(a, OP_THIN), a->px, a->py)) {
            set_style(a, ST_WIDTH, 0, width_step(width, -1));
        } else if (in(op_rect(a, OP_THICK), a->px, a->py)) {
            set_style(a, ST_WIDTH, 0, width_step(width, 1));
        } else if (in(op_rect(a, OP_LESS), a->px, a->py)) {
            set_style(a, ST_OPACITY, 0, LM_CLAMP(opacity - 0.1, 0.1, 1.0));
        } else if (in(op_rect(a, OP_MORE), a->px, a->py)) {
            set_style(a, ST_OPACITY, 0, LM_CLAMP(opacity + 0.1, 0.1, 1.0));
        } else if (in(op_rect(a, OP_ROUND), a->px, a->py)) {
            set_style(a, ST_ROUND, 0, !round_);
        } else if (in(op_rect(a, OP_SNAP), a->px, a->py)) {
            a->snap = !a->snap;
        } else if (in(op_rect(a, OP_FIT), a->px, a->py)) {
            fit(a);
        }
    } else if (button == BTN_RIGHT && in(op_rect(a, OP_STROKE_NONE), a->px, a->py)) {
        set_style(a, ST_STROKE, 0, 0);
    }
    a->win.redraw = true;
    return true;
}

static void pointer_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op == LM_WL_POINTER_EVT_ENTER) {
        a->px = lm_fixed_to_double(args[2].f);
        a->py = lm_fixed_to_double(args[3].f);
        return;
    }
    if (op == LM_WL_POINTER_EVT_LEAVE) {
        a->hover[0] = a->hover[1] = -1;
        wlrail_release(&a->an[0]);
        wlrail_release(&a->an[1]);
        w->redraw = true;
        return;
    }
    if (op == LM_WL_POINTER_EVT_MOTION) {
        a->px = lm_fixed_to_double(args[1].f);
        a->py = lm_fixed_to_double(args[2].f);
    }
    if (a->prompt != P_NONE) {
        struct wlcard c;
        int nb;
        card_rect(a, &c, &nb);
        int k = wlcard_button_at(&c, nb, (int)a->px, (int)a->py);
        bool file = a->prompt == P_OPEN || a->prompt == P_SAVEAS || a->prompt == P_EXPORT || a->prompt == P_PLACE;
        int rows = file ? card_rows(a) : 0, x = c.x + WLCARD_PAD, iw = c.w - 2 * WLCARD_PAD;
        if (a->prompt == P_FONT) {
            struct wlsbar sb = font_bar(a, &c);
            bool down = op == LM_WL_POINTER_EVT_BUTTON && args[2].u == BTN_LEFT && args[3].u == 1;
            if (op == LM_WL_POINTER_EVT_AXIS) {
                font_scroll(a, lm_fixed_to_double(args[2].f) > 0 ? 3 : -3);
                return;
            }
            if (op == LM_WL_POINTER_EVT_MOTION && a->fgrab >= 0) {
                a->ftop = wlsbar_drag(&sb, a->py, a->fgrab);
                w->redraw = true;
                return;
            }
            if (op == LM_WL_POINTER_EVT_MOTION)
                w->redraw = true;
            if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1)
                a->fgrab = -1;
            if (down) {
                int top = a->ftop, grab = 0, how = wlsbar_press(&sb, a->px, a->py, &top, &grab);
                if (how) {
                    a->fgrab = how == 1 ? grab : -1;
                    a->ftop = top;
                    w->redraw = true;
                    return;
                }
                int row = a->py >= c.y + 40 && a->px >= x && a->px < x + iw ? (int)(a->py - c.y - 40) / FONT_ROW_H : -1;
                if (row >= 0 && row < sb.vis && a->ftop + row < vt_families()) {
                    a->prompt = P_NONE;
                    set_text(a, TS_FAMILY, vt_family(a->ftop + row), 0);
                    return;
                }
            }
        }
        if (a->prompt == P_HELP) {
            if (op == LM_WL_POINTER_EVT_AXIS && args[1].u == 0) {
                wlhelp_scroll(&a->help, &c, (lm_fixed_to_double(args[2].f) > 0 ? 1 : -1) * WLHELP_LH * 3);
                w->redraw = true;
                return;
            }
            if (op == LM_WL_POINTER_EVT_MOTION) {
                wlhelp_motion(&a->help, &c, a->px, a->py);
                w->redraw = true;
            }
            if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == BTN_LEFT) {
                bool mine = args[3].u == 1 ? wlhelp_press(&a->help, &c, a->px, a->py) || wlhelp_hit(&a->help, &c, a->px, a->py)
                                           : wlhelp_release(&a->help, &c, a->px, a->py);
                if (mine) {
                    w->redraw = true;
                    return;
                }
            }
        }
        if (op == LM_WL_POINTER_EVT_AXIS && file) {
            wlpicker_wheel(&a->pk, lm_fixed_to_double(args[2].f) > 0 ? 1 : -1);
            w->redraw = true;
        } else if (op == LM_WL_POINTER_EVT_MOTION) {
            if (!wlcard_drag_motion(w, &c, a->px, a->py)) {
                if (file && (wlpicker_motion(&a->pk, "", a->field, c.y + 76, rows, a->py) || rows))
                    w->redraw = true;
                if (k != a->pc_hover) {
                    a->pc_hover = k;
                    w->redraw = true;
                }
            }
        } else if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == BTN_LEFT) {
            if (args[3].u == 1) {
                if (k >= 0) {
                    a->pc_down = k;
                } else if (file && rows && wlpicker_inside(x, c.y + 76, iw, rows, a->px, a->py)) {
                    if (wlpicker_press(&a->pk, "", a->field, sizeof(a->field), x, c.y + 76, iw, rows, a->px, a->py, args[1].u,
                                       (uint32_t)lm_metrics.double_click_ms) == WLPICKER_OPEN)
                        card_accept(a, 1);
                } else if (a->prompt == P_NEW && a->py >= c.y + 46 && a->py < c.y + 72) {
                    a->fsel = a->px >= x + 200;
                } else if (!wlcard_drag_press(w, &c, a->px, a->py) && !wlcard_has(&c, (int)a->px, (int)a->py)) {
                    card_accept(a, 0);
                }
            } else {
                wlcard_drag_release(w);
                wlpicker_release(&a->pk);
                int down = a->pc_down;
                a->pc_down = -1;
                if (down >= 0 && down == k)
                    card_accept(a, k);
            }
            w->redraw = true;
        }
        return;
    }
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u == 0 && a->layers && in(layer_panel(a), a->px, a->py)) {
            a->ltop = layer_top(a) + (lm_fixed_to_double(args[2].f) > 0 ? 1 : -1);
            a->ltop = layer_top(a);
            w->redraw = true;
        } else if (args[1].u == 0 && on_canvas(a, a->px, a->py))
            zoom_at(a, lm_fixed_to_double(args[2].f) > 0 ? 1 / 1.2 : 1.2, a->px, a->py);
        else if (args[1].u == 1) {
            a->panx -= lm_fixed_to_double(args[2].f) * 3;
            w->redraw = true;
        }
        return;
    }
    struct wlrail L[2];
    rails(a, L);
    if (op == LM_WL_POINTER_EVT_MOTION) {
        for (int i = 0; i < 2; i++) {
            int h = a->drag == D_NONE ? wlrail_at(&L[i], a->px, a->py) : -1;
            if (h != a->hover[i]) {
                a->hover[i] = h;
                w->redraw = true;
            }
        }
        if (a->drag == D_LBAR) {
            struct wlsbar sb = layer_bar(a);
            a->ltop = wlsbar_drag(&sb, a->py, a->lgrab);
            w->redraw = true;
            return;
        }
        motion_canvas(a);
        if (a->layers)
            w->redraw = true;
        if (align_strip(a) && a->py > canvas_h(a) - 70)
            w->redraw = true;                       /* (the name of the button under the pointer) */
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON)
        return;
    uint32_t button = args[2].u;
    a->wclip.serial = a->wclip.ptr_serial = args[0].u;
    if (args[3].u != 1) {
        wlrail_release(&a->an[0]);
        wlrail_release(&a->an[1]);
        if (button == BTN_LEFT || (button == BTN_MIDDLE && a->drag == D_PAN))
            release_canvas(a);
        w->redraw = true;
        return;
    }
    if (a->drag != D_NONE)
        return;
    for (int i = 0; i < 2 && button == BTN_LEFT; i++) {
        int b = wlrail_at(&L[i], a->px, a->py);
        if (b >= 0) {
            wlrail_press(&a->an[i], b, wlrail_now());
            if (!L[i].it[b].idle) {
                if (i == 0)
                    set_tool(a, (enum tool)b);
                else
                    action(a, b);
            }
            w->redraw = true;
            return;
        }
    }
    if (a->layers && button != BTN_LEFT && in(layer_panel(a), a->px, a->py))
        return;
    if (button == BTN_LEFT && (press_layers(a, args[1].u) || press_strip(a) || press_align(a) || press_grad_strip(a) || press_corners(a))) {
        w->redraw = true;
        return;
    }
    if (press_bar(a, button) || !on_canvas(a, a->px, a->py))
        return;
    if (button == BTN_MIDDLE || (button == BTN_LEFT && a->space)) {
        begin_drag(a, D_PAN);
    } else if (button == BTN_LEFT) {
        press_canvas(a, args[1].u);
    } else if (button == BTN_RIGHT) {
        text_finish(a);
        if (a->pen) {
            pen_finish(a, false);
        } else {
            int i = object_at(a, a->px, a->py);
            if (i >= 0 && !a->doc->obj[i]->sel) {
                select_none(a);
                select_obj(a, i, true);
            }
            if (i >= 0)
                wlwin_menu(w, tr("Copy\nPaste\nDuplicate\nDelete\nBring to front\nSend to back\nGroup\nUngroup\nText to path\nJoin\nCut upper out\nKeep shared\nCut shared"));
        }
        w->redraw = true;
    }
}

static void duplicate(struct app *a)
{
    struct vd_obj *keep[64];
    int n = a->nclip;
    memcpy(keep, a->clip, sizeof(keep));
    a->nclip = 0;
    copy_selected(a);
    paste(a);
    for (int i = 0; i < a->nclip; i++)
        vd_obj_free(a->clip[i]);
    memcpy(a->clip, keep, sizeof(keep));
    a->nclip = n;
}

static void menu_event(struct wlwin *w, int index)
{
    struct app *a = w->data;
    switch (index) {
    case 0: copy_selected(a); break;
    case 1: paste(a); break;
    case 2: duplicate(a); break;
    case 3: delete_selected(a); break;
    case 4: reorder(a, 2); break;
    case 5: reorder(a, -2); break;
    case 6: group(a, true); break;
    case 7: group(a, false); break;
    case 8: to_path(a); break;
    case 9: case 10: case 11: case 12: combine(a, index - 9); break;
    default: break;
    }
    w->redraw = true;
}

/* ---- the keyboard ----------------------------------------------------------------------------------------------------------- */

static void card_key(struct app *a, uint32_t ks)
{
    bool file = a->prompt == P_OPEN || a->prompt == P_SAVEAS || a->prompt == P_EXPORT || a->prompt == P_PLACE;
    if (a->prompt == P_HELP) {
        struct wlcard c;
        int nb;
        card_rect(a, &c, &nb);
        static const struct { uint32_t ks; int to; } KEYS[] = { { LM_KS_Left, WLHELP_LEFT }, { LM_KS_Right, WLHELP_RIGHT }, { LM_KS_Up, WLHELP_UP },
            { LM_KS_Down, WLHELP_DOWN }, { LM_KS_Page_Up, WLHELP_PGUP }, { LM_KS_Page_Down, WLHELP_PGDN }, { ' ', WLHELP_PGDN },
            { LM_KS_Home, WLHELP_HOME }, { LM_KS_End, WLHELP_END } };
        if (ks == LM_KS_Escape || ks == LM_KS_Return || ks == LM_KS_KP_Enter || ks == LM_KS_F1)
            card_accept(a, 0);
        else if (ks >= '1' && ks <= '9')
            wlhelp_nav(&a->help, &c, WLHELP_PAGE, (int)(ks - '1'));
        for (size_t i = 0; i < sizeof(KEYS) / sizeof(KEYS[0]); i++)
            if (ks == KEYS[i].ks)
                wlhelp_nav(&a->help, &c, KEYS[i].to, 0);
        return;
    }
    if (ks == LM_KS_Escape) {
        card_accept(a, 0);
        return;
    }
    if (file && wlpicker_key(&a->pk, "", a->field, sizeof(a->field), card_rows(a), ks) == WLPICKER_OPEN) {
        card_accept(a, 1);
        return;
    }
    if (file && (ks == LM_KS_Up || ks == LM_KS_Down || ks == LM_KS_Page_Up || ks == LM_KS_Page_Down))
        return;
    if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
        card_accept(a, 1);
        return;
    }
    char *f = a->prompt == P_NEW && a->fsel ? a->field2 : a->field;
    size_t cap = f == a->field2 ? sizeof(a->field2) : a->prompt == P_NEW ? 6 : a->prompt == P_LAYER ? VD_LAYER_NAME : sizeof(a->field);
    if (!file && a->prompt != P_NEW && a->prompt != P_COLOR && a->prompt != P_LAYER)
        return;
    size_t n = strlen(f);
    char txt[8];
    if (ks == LM_KS_Tab && a->prompt == P_NEW) {
        a->fsel = !a->fsel;
    } else if (ks == LM_KS_BackSpace) {
        while (n && (f[--n] & 0xc0) == 0x80)
            ;
        f[n] = 0;
    } else if (a->win.mods & LM_MOD_CTRL) {
        return;
    } else {
        int l = lm_keysym_to_utf8(ks, txt);
        if (l <= 0 || (unsigned char)txt[0] < 32 || txt[0] == 127 || (a->prompt == P_NEW && (txt[0] < '0' || txt[0] > '9')) || n + (size_t)l + 1 > cap)
            return;
        memcpy(f + n, txt, (size_t)l);
        f[n + (size_t)l] = 0;
    }
    if (file)
        wlpicker_typed(&a->pk);
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op != LM_WL_KEYBOARD_EVT_KEY)
        return;
    uint32_t ks = lm_keymap_keysym(args[2].u, w->mods);
    a->wclip.serial = args[0].u;
    if (ks == ' ')
        a->space = args[3].u != 0 && !a->typing;
    if (args[3].u == 0)
        return;
    w->redraw = true;
    if (a->prompt != P_NONE) {
        card_key(a, ks);
        return;
    }
    char txt[8];
    int tl = lm_keysym_to_utf8(ks, txt);
    char c = tl == 1 ? (char)(txt[0] >= 'A' && txt[0] <= 'Z' ? txt[0] + 32 : txt[0]) : 0;
    bool ctrl = w->mods & LM_MOD_CTRL, shift = w->mods & LM_MOD_SHIFT;
    if (a->drag != D_NONE)
        return;
    if (ctrl) {
        if (ks >= 'A' && ks <= 'Z')
            c = (char)(ks + 32);
        else if (ks >= 'a' && ks <= 'z')
            c = (char)ks;
    }
    if (a->typing && ks != LM_KS_F1) {
        if (ctrl && c == 'v') {
            text_paste(a);
            return;
        }
        if (!ctrl) {
            text_key(a, ks);
            return;
        }
        if (!c)
            return;                                     /* (Ctrl itself going down) */
        text_finish(a);
    }
    if (ctrl) {
        if (c == 'p' && shift) {
            to_path(a);
            return;
        }
        if (c == '[' || c == ']') {
            turn(a, c == '[' ? TR_LEFT : TR_RIGHT);
            return;
        }
        if (shift && (c == 'f' || c == 'j')) {
            turn(a, c == 'f' ? TR_ACROSS : TR_DOWN);
            return;
        }
        static const char ops[] = "udix";               /* VB_UNION .. VB_EXCLUDE */
        const char *op = shift && c ? strchr(ops, c) : NULL;
        if (op) {
            combine(a, (int)(op - ops));
            return;
        }
        static const char keys[] = "lcrtmbhv";          /* AL_LEFT .. AL_DOWN */
        const char *k = shift && c ? strchr(keys, c) : NULL;
        if (k) {
            line_up(a, (int)(k - keys));
            return;
        }
        switch (c) {
        case 'z': action(a, shift ? A_REDO : A_UNDO); break;
        case 'y': action(a, A_REDO); break;
        case 'n': action(a, A_NEW); break;
        case 'o': action(a, A_OPEN); break;
        case 's': action(a, shift ? A_SAVEAS : A_SAVE); break;
        case 'e': action(a, A_EXPORT); break;
        case 'i': action(a, A_PLACE); break;
        case 'r': action(a, A_RULERS); break;
        case 'q': leave(a, AF_QUIT); break;
        case 'c': copy_selected(a); break;
        case 'x': copy_selected(a); delete_selected(a); break;
        case 'v': paste(a); break;
        case 'd': duplicate(a); break;
        case 'g': group(a, true); break;
        case 'u': group(a, false); break;
        case 'a':
            set_tool(a, T_SELECT);
            for (int i = 0; i < a->doc->n; i++)
                a->doc->obj[i]->sel = vd_usable(a->doc, a->doc->obj[i]);
            break;
        default: break;
        }
        return;
    }
    double step = shift ? 10 : 1;
    if (ks == LM_KS_Escape) {
        if (a->pen) {
            vd_obj_free(a->pen);
            a->pen = NULL;
        } else {
            select_none(a);
        }
    } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
        pen_finish(a, false);
    } else if (ks == LM_KS_Delete || ks == LM_KS_BackSpace) {
        if (a->pen) {
            struct vd_sub *s = &a->pen->sub[0];
            vd_node_remove(s, s->n - 1);
            if (!s->n) {
                vd_obj_free(a->pen);
                a->pen = NULL;
            }
        } else if (a->tool == T_NODES && a->no >= 0 && a->no < a->doc->n && a->ns < a->doc->obj[a->no]->nsub && a->nn < a->doc->obj[a->no]->sub[a->ns].n) {
            remember(a);
            struct vd_obj *o = a->doc->obj[a->no];
            o->rr.on = false;
            vd_node_remove(&o->sub[a->ns], a->nn);
            if (o->sub[a->ns].n < 2) {                  /* nothing left to draw: the piece goes, and an empty object with it */
                free(o->sub[a->ns].node);
                memmove(o->sub + a->ns, o->sub + a->ns + 1, (size_t)(o->nsub - a->ns - 1) * sizeof(*o->sub));
                if (!--o->nsub)
                    vd_remove(a->doc, a->no);
            }
            a->no = -1;
        } else {
            delete_selected(a);
        }
    } else if (ks == LM_KS_Left) {
        nudge(a, -step, 0);
    } else if (ks == LM_KS_Right) {
        nudge(a, step, 0);
    } else if (ks == LM_KS_Up) {
        nudge(a, 0, -step);
    } else if (ks == LM_KS_Down) {
        nudge(a, 0, step);
    } else if (ks == LM_KS_Page_Up) {
        reorder(a, 1);
    } else if (ks == LM_KS_Page_Down) {
        reorder(a, -1);
    } else if (ks == LM_KS_Home) {
        reorder(a, 2);
    } else if (ks == LM_KS_End) {
        reorder(a, -2);
    } else if (ks == LM_KS_F1) {
        open_prompt(a, P_HELP);
    } else if (c == 'v') {
        set_tool(a, T_SELECT);
    } else if (c == 'a') {
        set_tool(a, T_NODES);
    } else if (c == 'p') {
        set_tool(a, T_PEN);
    } else if (c == 'b') {
        set_tool(a, T_PENCIL);
    } else if (c == 'l') {
        set_tool(a, T_LINE);
    } else if (c == 'r') {
        set_tool(a, T_RECT);
    } else if (c == 'e') {
        set_tool(a, T_ELLIPSE);
    } else if (c == 'g') {
        set_tool(a, T_POLY);
    } else if (c == 't') {
        set_tool(a, T_TEXT);
    } else if (c == 'd') {
        set_tool(a, T_GRAD);
    } else if (c == 'y') {
        action(a, A_LAYERS);
    } else if (c == 'h') {
        set_tool(a, T_HAND);
    } else if (c == 'i') {
        set_tool(a, T_PICK);
    } else if (c == 'n') {
        action(a, A_SMART);
    } else if (c == '0') {
        fit(a);
    } else if (c == '1') {
        zoom_at(a, 1 / a->zoom, SIDE + canvas_w(a) / 2.0, canvas_h(a) / 2.0);
    } else if (c == '+' || c == '=') {
        zoom_at(a, 1.25, SIDE + canvas_w(a) / 2.0, canvas_h(a) / 2.0);
    } else if (c == '-') {
        zoom_at(a, 0.8, SIDE + canvas_w(a) / 2.0, canvas_h(a) / 2.0);
    } else if (c == '#') {
        a->snap = !a->snap;
    } else if (c == '[' || c == ']') {
        a->sides = LM_CLAMP(a->sides + (c == ']' ? 1 : -1), 3, 40);
        say(a, "%d %s", a->sides, a->star ? tr("points") : tr("corners"));
    } else if (c == '*') {
        a->star = !a->star;
        say(a, a->star ? tr("A star") : tr("A polygon"));
    } else if (c == 'x') {
        uint32_t fill, stroke;
        double wd, op_;
        bool r;
        shown_style(a, &fill, &stroke, &wd, &op_, &r);
        set_style(a, ST_FILL, stroke, 0);
        set_style(a, ST_STROKE, fill, 0);
    } else if (c == 'f' || c == 's') {
        a->color_stroke = c == 's';
        open_prompt(a, P_COLOR);
    }
}

static bool close_event(struct wlwin *w)
{
    struct app *a = w->data;
    if (!unsaved(a) && !a->pen)
        return true;
    leave(a, AF_QUIT);
    w->redraw = true;
    return !w->running;
}

static void global_event(struct wlwin *w, uint32_t name, const char *iface, uint32_t version)
{
    struct app *a = w->data;
    wlclip_global(&a->wclip, w, name, iface, version);
}

/* ---- the self test ---------------------------------------------------------------------------------------------------------- */

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "selftest: line %d: %s\n", __LINE__, #x); return 1; } } while (0)

static int selftest(void)
{
    uint32_t c;
    CHECK(vd_color_parse("#f00", &c) && c == 0xffff0000u);
    CHECK(vd_color_parse("#11223380", &c) && c == 0x80112233u);
    CHECK(vd_color_parse("rgb(0, 128, 255)", &c) && c == 0xff0080ffu);
    CHECK(vd_color_parse("none", &c) && c == 0);
    CHECK(!vd_color_parse("#12", &c));

    /* painting: a filled square covers its pixels and no others; see-through adds up once */
    struct vd_doc *d = vd_doc_new(40, 40);
    struct vd_obj *o = vd_rect(10, 10, 20, 20, 0);
    o->fill = 0xff00ff00u;
    o->stroke = 0;
    vd_add(d, o);
    static uint32_t px[40 * 40];
    for (int i = 0; i < 40 * 40; i++)
        px[i] = 0xffffffffu;
    vd_render(d, px, 40, 40, 40, 1, 0, 0);
    CHECK(px[20 * 40 + 20] == 0xff00ff00u && px[10 * 40 + 10] == 0xff00ff00u && px[29 * 40 + 29] == 0xff00ff00u);
    CHECK(px[9 * 40 + 20] == 0xffffffffu && px[30 * 40 + 20] == 0xffffffffu && px[20 * 40 + 30] == 0xffffffffu);
    o->stroke = 0xff000000u;
    o->width = 4;
    o->round = false;
    vd_render(d, px, 40, 40, 40, 1, 0, 0);
    CHECK(px[8 * 40 + 8] == 0xff000000u && px[11 * 40 + 20] == 0xff000000u && px[12 * 40 + 20] == 0xff00ff00u && px[7 * 40 + 20] == 0xffffffffu);
    /* a picture partly outside: the left edge still fills */
    for (int i = 0; i < 40 * 40; i++)
        px[i] = 0xffffffffu;
    o->stroke = 0;
    vd_render(d, px, 40, 40, 40, 1, -20, 0);
    CHECK(px[20 * 40 + 0] == 0xff00ff00u && px[20 * 40 + 9] == 0xff00ff00u && px[20 * 40 + 10] == 0xffffffffu);

    CHECK(vd_hit(o, 20, 20, 1) && !vd_hit(o, 35, 20, 1));

    /* SVG: what is written comes back the same */
    struct vd_obj *e = vd_ellipse(20, 20, 10, 5);
    e->fill = 0x80123456u;
    e->group = 1;
    vd_add(d, e);
    d->obj[0]->group = 1;
    size_t n1 = 0, n2 = 0;
    char *s1 = vd_svg_write(d, &n1), err[64];
    int skipped = 0;
    struct vd_doc *r = vd_svg_read(s1, n1, &skipped, err, sizeof(err));
    CHECK(r && !skipped && r->n == 2 && r->w == 40 && r->h == 40 && r->bg == 0xffffffffu);
    CHECK(r->obj[1]->fill == 0x80123456u && r->obj[0]->group && r->obj[0]->group == r->obj[1]->group);
    CHECK(r->obj[1]->sub[0].n == 4 && r->obj[1]->sub[0].closed && r->obj[1]->sub[0].node[0].smooth);
    char *s2 = vd_svg_write(r, &n2);
    CHECK(n1 == n2 && !memcmp(s1, s2, n1));
    vd_doc_free(r);
    free(s1);
    free(s2);

    static const char other[] = "<?xml version=\"1.0\"?><!-- x --><svg viewBox=\"0 0 10 10\" width=\"100\" height=\"100\"><g transform=\"translate(1,2)\" fill=\"red\">"
                                "<rect width=\"2\" height=\"2\"/><path d=\"m0 0h4v4a2 2 0 01-2 2q-1 0-2-2t0-4z\" style=\"fill:#00f\"/></g><image x=\"1\"/></svg>";
    r = vd_svg_read(other, sizeof(other) - 1, &skipped, err, sizeof(err));
    CHECK(r && r->n == 2 && skipped == 1 && r->w == 100);
    struct vd_box b;
    CHECK(vd_bounds(r->obj[0], &b) && fabs(b.x0 - 10) < 0.01 && fabs(b.y0 - 20) < 0.01 && fabs(b.x1 - 30) < 0.01);
    CHECK(r->obj[0]->fill == 0xffff0000u && r->obj[1]->fill == 0xff0000ffu && r->obj[1]->sub[0].closed);
    vd_doc_free(r);
    CHECK(!vd_svg_read("<html></html>", 13, &skipped, err, sizeof(err)));

    /* splitting a curve keeps its shape */
    struct vd_box b1, b2;
    vd_bounds(e, &b1);
    CHECK(vd_split(&e->sub[0], 1, 0.3) == 2 && e->sub[0].n == 5);
    vd_bounds(e, &b2);
    CHECK(fabs(b1.x0 - b2.x0) < 0.05 && fabs(b1.y1 - b2.y1) < 0.05);
    struct vd_pt line[50];
    for (int i = 0; i < 50; i++)
        line[i] = (struct vd_pt){ i, i < 25 ? i : 48 - i };
    struct vd_obj *f = vd_freehand(line, 50, 1);
    CHECK(f && f->sub[0].n == 3 && !f->sub[0].closed);
    vd_obj_free(f);
    vd_doc_free(d);

    /* text: letters have outlines, the file keeps what was typed, a turn is kept too */
    if (vt_families()) {
        d = vd_doc_new(200, 100);
        struct vd_obj *t = vd_obj_new();
        t->text = calloc(1, sizeof(*t->text));
        snprintf(t->text->s, sizeof(t->text->s), "A<b> & \"c\"\nÕö");
        snprintf(t->text->family, sizeof(t->text->family), "%s", vt_family(vt_default()));
        t->text->size = 24;
        t->text->m = (struct vd_mat){ 1, 0, 0, 1, 10, 30 };
        t->fill = 0xff000000u;
        t->stroke = 0;
        CHECK(vt_build(t) && t->nsub > 6 && vd_bounds(t, &b1) && b1.x0 >= 9 && b1.y0 > 5 && b1.y1 > 40);
        vd_transform(t, (struct vd_mat){ 1, 0, 0, 1, 5, 0 });
        CHECK(t->text->m.e == 15 && vd_bounds(t, &b2) && fabs(b2.x0 - b1.x0 - 5) < 0.01);
        CHECK(vt_index_at(t->text, 15, 25) == 0);
        vd_add(d, t);
        s1 = vd_svg_write(d, &n1);
        r = vd_svg_read(s1, n1, &skipped, err, sizeof(err));
        CHECK(r && !skipped && r->n == 1 && r->obj[0]->text && !strcmp(r->obj[0]->text->s, t->text->s) && r->obj[0]->text->m.e == 15);
        CHECK(vt_build(r->obj[0]) && vd_bounds(r->obj[0], &b1) && fabs(b1.x0 - b2.x0) < 0.01 && fabs(b1.y1 - b2.y1) < 0.01);
        vd_doc_free(r);
        free(s1);
        static const char typed[] = "<svg width=\"100\" height=\"50\"><text x=\"5\" y=\"20\" font-size=\"12\">one <tspan>two</tspan></text></svg>";
        r = vd_svg_read(typed, sizeof(typed) - 1, &skipped, err, sizeof(err));
        CHECK(r && r->n == 1 && skipped == 1 && r->obj[0]->text && !strcmp(r->obj[0]->text->s, "one two"));
        vd_doc_free(r);
        vd_doc_free(d);
    }
    /* gradients: the colour runs, a turn takes it along, the file keeps it, another program's forms are read */
    d = vd_doc_new(100, 20);
    struct vd_obj *q = vd_rect(0, 0, 100, 20, 0);
    q->stroke = 0;
    q->grad = (struct vd_grad){ .type = VD_LINEAR, .m = { 100, 0, 0, 100, 0, 0 }, .n = 2, .stop = { { 0, 0xff000000u }, { 1, 0x80ff0000u } } };
    vd_add(d, q);
    static uint32_t gp[100 * 20];
    vd_render(d, gp, 100, 20, 100, 1, 0, 0);
    CHECK(((gp[1000 + 1] >> 16) & 255) < 12 && ((gp[1000 + 98] >> 16) & 255) > 240 && (gp[1000 + 1] >> 24) > 250 && (gp[1000 + 98] >> 24) < 135);
    s1 = vd_svg_write(d, &n1);
    r = vd_svg_read(s1, n1, &skipped, err, sizeof(err));
    CHECK(r && !skipped && r->n == 1 && r->obj[0]->grad.type == VD_LINEAR && r->obj[0]->grad.n == 2 && r->obj[0]->grad.stop[1].c == 0x80ff0000u);
    s2 = vd_svg_write(r, &n2);
    CHECK(n1 == n2 && !memcmp(s1, s2, n1));
    vd_doc_free(r);
    free(s1);
    free(s2);
    vd_transform(q, (struct vd_mat){ 0, 1, -1, 0, 7, 0 });
    CHECK(q->grad.m.a == 0 && q->grad.m.b == 100 && q->grad.m.e == 7);
    vd_doc_free(d);
    static const char ink[] = "<svg width=\"100\" height=\"100\"><defs><linearGradient id=\"a\"><stop offset=\"0\" style=\"stop-color:#00f\"/>"
                              "<stop offset=\"100%\" stop-color=\"#0f0\"/></linearGradient></defs><radialGradient id=\"c\" xlink:href=\"#a\"/>"
                              "<rect x=\"10\" y=\"20\" width=\"40\" height=\"60\" fill=\"url(#a)\"/><rect width=\"10\" height=\"10\" fill=\"url(#c)\"/></svg>";
    r = vd_svg_read(ink, sizeof(ink) - 1, &skipped, err, sizeof(err));
    CHECK(r && r->n == 2 && !skipped && r->obj[0]->grad.type == VD_LINEAR && r->obj[0]->grad.m.a == 40 && r->obj[0]->grad.m.e == 10);
    CHECK(r->obj[1]->grad.type == VD_RADIAL && r->obj[1]->grad.n == 2 && r->obj[1]->grad.m.a == 5 && r->obj[1]->grad.m.e == 5);
    vd_doc_free(r);
    /* joining and cutting: areas come out right, curves stay curves */
    {
        struct vd_obj *p = vd_rect(0, 0, 20, 20, 0), *q2 = vd_rect(10, 10, 20, 20, 0), *c1 = vd_ellipse(40, 40, 10, 10), *c2 = vd_ellipse(50, 40, 10, 10);
        struct vd_obj *side = vd_rect(20, 0, 20, 20, 0), *small = vd_rect(5, 5, 5, 5, 0), *far_ = vd_rect(100, 100, 5, 5, 0);
        p->fill = c1->fill = 0xff000000u;
        const char *why;
        const struct vd_obj *two[2] = { p, q2 };
        struct vd_obj *u = vb_combine(two, 2, VB_UNION, &why);
        CHECK(u && u->nsub == 1 && u->sub[0].n == 8 && vd_bounds(u, &b1) && b1.x1 == 30 && b1.y1 == 30);
        vd_obj_free(u);
        u = vb_combine(two, 2, VB_SUBTRACT, &why);
        CHECK(u && u->nsub == 1 && u->sub[0].n == 6 && vd_hit(u, 5, 5, 0) && !vd_hit(u, 15, 15, 0) && !vd_hit(u, 25, 25, 0));
        vd_obj_free(u);
        u = vb_combine(two, 2, VB_INTERSECT, &why);
        CHECK(u && u->nsub == 1 && u->sub[0].n == 4 && vd_bounds(u, &b1) && fabs(b1.x0 - 10) < 0.05 && fabs(b1.x1 - 20) < 0.05);
        vd_obj_free(u);
        u = vb_combine(two, 2, VB_EXCLUDE, &why);
        CHECK(u && u->nsub == 2);
        u->fill = 0xff000000u;
        CHECK(vd_hit(u, 5, 5, -1) && vd_hit(u, 25, 25, -1) && !vd_hit(u, 15, 15, -1));
        vd_obj_free(u);
        two[1] = side;                                      /* an edge in common goes */
        u = vb_combine(two, 2, VB_UNION, &why);
        CHECK(u && u->nsub == 1 && u->sub[0].n == 4 && vd_bounds(u, &b1) && b1.x1 == 40);
        vd_obj_free(u);
        two[1] = small;                                     /* a hole */
        u = vb_combine(two, 2, VB_SUBTRACT, &why);
        u->fill = 0xff000000u;
        CHECK(u->nsub == 2 && vd_hit(u, 2, 2, -1) && !vd_hit(u, 7.5, 7.5, -1));
        vd_obj_free(u);
        two[1] = far_;
        CHECK(!vb_combine(two, 2, VB_INTERSECT, &why));
        two[1] = p;                                         /* a shape and its own copy */
        u = vb_combine(two, 2, VB_UNION, &why);
        CHECK(u && u->nsub == 1 && u->sub[0].n == 4);
        vd_obj_free(u);
        two[0] = c1;
        two[1] = c2;
        u = vb_combine(two, 2, VB_UNION, &why);
        CHECK(u && u->nsub == 1 && u->sub[0].n <= 10 && vd_bounds(u, &b1) && fabs(b1.x0 - 30) < 0.02 && fabs(b1.x1 - 60) < 0.02 && vd_hit(u, 45, 40, 0));
        bool curved = false;
        for (int i = 0; i < u->sub[0].n; i++)
            curved = curved || fabs(u->sub[0].node[i].out.x - u->sub[0].node[i].p.x) > 1;
        CHECK(curved);
        vd_obj_free(u);
        u = vb_combine(two, 2, VB_INTERSECT, &why);
        CHECK(u && u->nsub == 1 && vd_bounds(u, &b1) && fabs(b1.x0 - 40) < 0.05 && fabs(b1.x1 - 50) < 0.05);
        vd_obj_free(u);
        vd_obj_free(p);
        vd_obj_free(q2);
        vd_obj_free(c1);
        vd_obj_free(c2);
        vd_obj_free(side);
        vd_obj_free(small);
        vd_obj_free(far_);
    }
    /* layers: the order follows them, a hidden one is not painted, the file keeps them */
    {
        d = vd_doc_new(40, 40);
        struct vd_obj *low = vd_rect(0, 0, 20, 20, 0), *high = vd_rect(10, 10, 20, 20, 0), *again = vd_rect(20, 20, 10, 10, 0);
        low->fill = high->fill = again->fill = 0xff000000u;
        vd_add(d, low);
        CHECK(vd_layer_add(d, 1, "Ink & <lines>") && d->active == 1);
        high->layer = 1;
        vd_add(d, high);
        vd_add(d, again);                                   /* layer 0: it goes under `high` */
        CHECK(d->obj[0] == low && d->obj[1] == again && d->obj[2] == high);
        d->layer[1].hidden = d->layer[1].locked = true;
        static uint32_t lp[40 * 40];
        vd_render(d, lp, 40, 40, 40, 1, 0, 0);
        CHECK(!(lp[15 * 40 + 28] >> 24) && (lp[5 * 40 + 5] >> 24) == 255 && !vd_usable(d, high) && vd_usable(d, low));
        s1 = vd_svg_write(d, &n1);
        r = vd_svg_read(s1, n1, &skipped, err, sizeof(err));
        CHECK(r && !skipped && r->nlayer == 2 && r->n == 3 && r->obj[2]->layer == 1 && r->layer[1].hidden && r->layer[1].locked && !r->layer[0].hidden);
        CHECK(!strcmp(r->layer[1].name, "Ink & <lines>"));
        s2 = vd_svg_write(r, &n2);
        CHECK(n1 == n2 && !memcmp(s1, s2, n1));
        free(s1);
        free(s2);
        vd_layer_move(r, 1, 0);
        CHECK(r->obj[0]->layer == 0 && r->layer[0].hidden && r->obj[2]->layer == 1);
        vd_layer_merge_down(r, 1);
        CHECK(r->nlayer == 1 && r->n == 3 && r->active == 0);
        vd_doc_free(r);
        vd_layer_remove(d, 1);
        CHECK(d->nlayer == 1 && d->n == 2);
        vd_layer_remove(d, 0);
        CHECK(d->nlayer == 1 && d->n == 2);
        vd_doc_free(d);
    }
    /* dashes, a gradient on the stroke, and the compressed file */
    {
        d = vd_doc_new(100, 20);
        struct vd_obj *l = vd_line(0, 10, 100, 10);
        l->width = 4;
        l->round = false;
        dash_set(l, 1);                                     /* 16 on, 12 off */
        vd_add(d, l);
        static uint32_t dp[100 * 20];
        vd_render(d, dp, 100, 20, 100, 1, 0, 0);
        CHECK((dp[1000 + 8] >> 24) == 255 && !(dp[1000 + 22] >> 24) && (dp[1000 + 36] >> 24) == 255 && !(dp[1000 + 50] >> 24));
        l->round = true;
        dash_set(l, 2);                                     /* dots every 8 */
        memset(dp, 0, sizeof(dp));
        vd_render(d, dp, 100, 20, 100, 1, 0, 0);
        CHECK((dp[1000 + 16] >> 24) == 255 && !(dp[1000 + 20] >> 24));
        l->sgrad = (struct vd_grad){ .type = VD_LINEAR, .m = { 100, 0, 0, 100, 0, 0 }, .n = 2, .stop = { { 0, 0xff000000u }, { 1, 0xffff0000u } } };
        dash_set(l, 3);
        memset(dp, 0, sizeof(dp));
        vd_render(d, dp, 100, 20, 100, 1, 0, 0);
        CHECK(((dp[1000 + 2] >> 16) & 255) < 20 && ((dp[1000 + 92] >> 16) & 255) > 200);
        s1 = vd_svg_write(d, &n1);
        size_t zn = 0;
        char *z = vd_gzip(s1, n1, &zn);
        CHECK(z && (uint8_t)z[0] == 0x1f);
        r = vd_svg_read(z, zn, &skipped, err, sizeof(err));
        CHECK(r && !skipped && r->obj[0]->sgrad.type == VD_LINEAR && r->obj[0]->ndash == 4 && dash_kind(r->obj[0]->dash, 4) == 3);
        s2 = vd_svg_write(r, &n2);
        CHECK(n1 == n2 && !memcmp(s1, s2, n1));
        vd_doc_free(r);
        z[zn / 2] ^= 0x55;
        r = vd_svg_read(z, 12, &skipped, err, sizeof(err));
        CHECK(!r);
        free(z);
        free(s1);
        free(s2);
        vd_doc_free(d);
        static const char odd[] = "<svg width=\"10\" height=\"10\"><line x2=\"10\" stroke=\"#000\" stroke-width=\"2\" stroke-dasharray=\"6px\"/></svg>";
        r = vd_svg_read(odd, sizeof(odd) - 1, &skipped, err, sizeof(err));
        CHECK(r && !skipped && r->obj[0]->ndash == 2 && r->obj[0]->dash[0] == 3 && r->obj[0]->dash[1] == 3);
        vd_doc_free(r);
    }
    /* a placed picture, a rectangle that keeps its corners, guides: through the SVG and back */
    {
        static const uint8_t ppm[] = "P6\n1 1\n255\n\xff\x00\x00";
        const char *why;
        CHECK(!vd_image_new(ppm, sizeof(ppm) - 1, &why));            /* only PNG and JPEG */
        struct vd_doc *g = vd_doc_new(40, 40);
        uint32_t red = 0xffff0000u;
        uint8_t *png = NULL;
        size_t plen = 0;
        struct vd_obj *box = vd_rect(0, 0, 8, 8, 0);
        box->fill = red;
        box->stroke = 0;
        CHECK(vd_add(g, box));
        char file[] = "/tmp/draw-selftest-XXXXXX";
        int fd = mkstemp(file);
        CHECK(fd >= 0);
        static struct app tmp_app;
        tmp_app.doc = g;
        CHECK(export_png(&tmp_app, file));
        FILE *f = fopen(file, "rb");
        CHECK(f && (png = malloc(1 << 16)) && (plen = fread(png, 1, 1 << 16, f)) > 8);
        fclose(f);
        close(fd);
        unlink(file);
        struct vd_image *im = vd_image_new(png, plen, &why);
        free(png);
        CHECK(im && im->w == 40 && im->h == 40);
        vd_remove(g, 0);
        CHECK(vd_add(g, vd_image_obj(im, 10, 10, 20, 20)));
        CHECK(vd_add(g, vd_rrect_make(2, 2, 20, 10, 3)));
        g->guide[0].vertical = true;
        g->guide[0].at = 12.5;
        g->nguide = 1;
        size_t n = 0;
        int skipped = 0;
        char err[64], *text = vd_svg_write(g, &n);
        struct vd_doc *back = vd_svg_read(text, n, &skipped, err, sizeof(err));
        CHECK(back && !skipped && back->n == 2 && back->obj[0]->img && back->nguide == 1 && back->guide[0].vertical && back->guide[0].at == 12.5);
        CHECK(back->obj[1]->rr.on && back->obj[1]->rr.r == 3 && back->obj[1]->rr.w == 20);
        uint32_t c = 0;
        CHECK(vd_image_colour(back->obj[0], 11, 11, &c) && c == red);
        /* stretching leaves the corners round; mirroring twice is where it was */
        vd_transform(back->obj[1], (struct vd_mat){ 2, 0, 0, 1, 0, 0 });
        struct vd_box b;
        CHECK(back->obj[1]->rr.on && back->obj[1]->rr.w == 40 && back->obj[1]->rr.r == 3);
        vd_transform(back->obj[1], (struct vd_mat){ -1, 0, 0, 1, 50, 0 });
        vd_transform(back->obj[1], (struct vd_mat){ -1, 0, 0, 1, 50, 0 });
        CHECK(vd_bounds(back->obj[1], &b) && fabs(b.x0 - 4) < 0.01 && fabs(b.x1 - 44) < 0.01);
        vd_rrect_radius(back->obj[1], 100);
        CHECK(back->obj[1]->rr.r == 5);
        free(text);
        vd_doc_free(back);
        vd_doc_free(g);
    }
    /* the help: every page has its text and fits the card's room for lines */
    {
        static struct wlhelp h;
        wlhelp_init(&h, HELP, HELP_PAGES);
        for (int i = 0; i < HELP_PAGES; i++) {
            h.page = i;
            wlhelp_layout(&h, 300);
            CHECK(HELP[i].title[0] && h.h > 100 && h.nl > 3 && h.nl < WLHELP_MAX);
        }
    }
    /* what a converted PDF is made of: letters behind <use> (one shape a line, spaces too), a clip path, a gradient of many stops */
    {
        static char many[16384];
        size_t n = (size_t)snprintf(many, sizeof(many),
            "<svg width='100' height='100'><defs><g><g id='glyph-0-0'><path d='M 0 0 L 5 0 L 5 -8 Z'/></g><g id='glyph-0-1'></g></g>"
            "<clipPath id='c'><path d='M 10 10 L 50 10 L 50 50 L 10 50 Z'/></clipPath><linearGradient id='g'>");
        for (int i = 0; i <= 200; i++)
            n += (size_t)snprintf(many + n, sizeof(many) - n, "<stop offset='%g' stop-color='rgb(%d,0,0)'/>", i / 200.0, i);
        n += (size_t)snprintf(many + n, sizeof(many) - n,
            "</linearGradient></defs><g fill='#0000ff'><use href='#glyph-0-0' x='60' y='90'/><use href='#glyph-0-1' x='66' y='90'/>"
            "<use href='#glyph-0-0' x='72' y='90'/></g><g clip-path='url(#c)'><rect x='0' y='0' width='100' height='100' fill='url(#g)'/>"
            "<rect x='60' y='60' width='10' height='10' fill='#000'/></g></svg>");
        struct vd_doc *r = vd_svg_read(many, n, &skipped, err, sizeof(err));
        CHECK(r && r->n == 2 && !skipped);
        CHECK(r->obj[0]->nsub == 2 && r->obj[0]->fill == 0xff0000ffu);
        struct vd_box b;
        CHECK(vd_bounds(r->obj[1], &b) && fabs(b.x0 - 10) < 0.01 && fabs(b.x1 - 50) < 0.01 && fabs(b.y1 - 50) < 0.01);
        CHECK(r->obj[1]->grad.n >= 2 && r->obj[1]->grad.stop[r->obj[1]->grad.n - 1].c == 0xffc80000u);
        vd_doc_free(r);
    }
    puts("selftest ok");
    return 0;
}

/* ---- main ------------------------------------------------------------------------------------------------------------------- */

/* The settings changed, the language perhaps: the window's title is made again. */
static void look_event(struct wlwin *w)
{
    title(w->data);
}

int main(int argc, char **argv)
{
    wlwin_hidpi();
    lm_theme_load_env();
    signal(SIGPIPE, SIG_IGN);
    int win_w = 1000, win_h = 700;
    const char *file = NULL;
    for (int i = 1; i < argc; i++) {
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(argv[i], "--selftest"))
            return selftest();
        if (!strcmp(argv[i], "--size") && v && sscanf(v, "%dx%d", &win_w, &win_h) == 2 && win_w >= 300 && win_h >= 300) {
            i++;
        } else if (argv[i][0] != '-' && !file) {
            file = argv[i];
        } else {
            fprintf(stderr, "usage: mellagui-draw [--size WxH] [file.svg] | --selftest\n");
            return 2;
        }
    }
    g_dump = getenv("MELLAGUI_DRAW_DUMP");
    static struct app a;
    a.doc = vd_doc_new(800, 600);
    if (!a.doc)
        return 1;
    a.fill = 0xffa5d8ffu;
    a.stroke = 0xff000000u;
    a.width = 2;
    a.opacity = 1;
    a.round = true;
    a.sides = 5;
    a.zoom = 1;
    a.tool = T_RECT;
    a.no = -1;
    a.edit = -1;
    a.tsize = 32;
    a.gtype = VD_LINEAR;
    a.smart = true;
    a.snapx = a.snapy = NAN;
    wlhelp_init(&a.help, HELP, HELP_PAGES);
    a.tfill = 0xff000000u;
    a.hover[0] = a.hover[1] = a.pc_hover = a.pc_down = -1;
    wlrail_init(&a.an[0]);
    wlrail_init(&a.an[1]);
    wlpicker_init(&a.pk, svg_name);
    if (vt_default() >= 0)
        snprintf(a.family, sizeof(a.family), "%s", vt_family(vt_default()));
    static const struct wlwin_ops ops = { .paint = paint, .pointer = pointer_event, .keyboard = keyboard_event, .close = close_event, .menu = menu_event, .global = global_event, .look = look_event };
    if (wlwin_connect(&a.win, "mellagui-draw", &ops, &a) < 0)
        return 1;
    if (wlwin_open(&a.win, "Draw", "mellagui.draw", win_w, win_h, 760, 480) < 0)
        return 1;
    wlclip_attach(&a.wclip, &a.win);
    say(&a, tr("F1: help"));
    if (file) {
        char full[PATH_MAX];
        snprintf(a.field, sizeof(a.field), "%s", file);
        if (field_path(&a, NULL, full, sizeof(full)) && !load(&a, full) && access(full, F_OK) != 0) {
            snprintf(a.path, sizeof(a.path), "%s", full);             /* a new file of that name */
            title(&a);
            say(&a, "A new drawing: %.200s", base_name(full));
        }
    }
    while (a.win.running) {
        struct wlrail L[2];
        rails(&a, L);
        int timeout = -1;
        for (int i = 0; i < 2; i++)
            timeout = wlrail_loop(&a.win, &a.an[i], &L[i], a.hover[i], timeout);
        if (!wlwin_step(&a.win, timeout))
            break;
    }
    for (int i = 0; i < a.nclip; i++)
        vd_obj_free(a.clip[i]);
    clear_stack(a.undo, &a.nundo);
    clear_stack(a.redo, &a.nredo);
    vd_obj_free(a.pen);
    vd_obj_free(a.shape);
    vd_doc_free(a.before);
    vd_doc_free(a.doc);
    free(a.ink);
    free(a.canvas);
    wlpicker_free(&a.pk);
    wlwin_destroy(&a.win);
    return 0;
}
