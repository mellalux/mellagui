/*
 * mailedit - the writing box of mellagui-mail: text with its looks as it is typed (bold, italic, underline, headings, lists, quotes, links, pictures), a
 * selection, undo, and the letter made of it - HTML, and plain text for those who read that.
 *
 *   me_init(&e); me_set_text(&e, "signature"); ... me_free(&e);
 *   me_key() / me_click() / me_drag() / me_scroll()      input; positions are inside the box, in the window's (logical) pixels
 *   me_style() / me_para() / me_link() / me_add_image() / me_image_size() / me_undo() / me_redo()      what the buttons do
 *   me_paint()                                           a white page, as the receiver sees it
 *   me_formatted() / me_text() / me_html()               what is sent
 *   me_set_html()                                        a draft of ours, read back (only the HTML that me_html writes)
 * Owner: mailedit.c.
 */
#ifndef MELLAGUI_MAILEDIT_H
#define MELLAGUI_MAILEDIT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct wlclip;
struct wlwin;

#define ME_GENERATOR "mellagui-rich"
#define ME_MAX_IMG 30
#define ME_NCOLORS 8

enum { ME_BOLD = 1, ME_ITALIC = 2, ME_UNDERLINE = 4 };
enum { ME_P_TEXT, ME_P_HEADING, ME_P_BULLET, ME_P_NUMBER, ME_P_QUOTE };
enum { ME_NONE, ME_MOVED, ME_CHANGED };

struct me_elem {
    uint32_t cp;                        /* a character; 0xfffc = a picture */
    uint8_t st;                         /* ME_BOLD ... */
    uint8_t para;                       /* on a '\n': what the paragraph it ends is */
    uint16_t link, img;                 /* 1-based (0 = none) */
    uint8_t col, size;                  /* of the text: a colour of me_color_rgb (0 = black), 0 normal, 1 small, 2 large, 3 huge */
    uint8_t face;                       /* mailface.h */
    uint16_t tab;                       /* 1-based: a 0xfffc that is a table */
};

#define ME_ROWS 20
#define ME_COLS 8
#define ME_CELL 200

/* One state of a table (a change makes a new one, so that undo has the old). */
struct me_table {
    int rows, cols;
    char (*cell)[ME_CELL];              /* rows * cols, row by row */
    uint8_t *fmt;                       /* the looks of each cell (ME_CF_*) */
};

#define ME_CF_BOLD 1
#define ME_CF_ITALIC 2
#define ME_CF_ALIGN(f) (((f) >> 2) & 3)         /* 0 left, 1 centre, 2 right */
#define ME_CF_SHADE(f) (((f) >> 4) & 7)         /* 0 none, 1 .. ME_SHADES a tint behind the cell */
#define ME_SHADES 5

struct me_img {
    char name[200], type[32], cid[64];
    uint8_t *data;                      /* the file as it was given */
    size_t len;
    uint32_t *px;                       /* ARGB */
    int w, h;
    int show;                           /* the width it has in the letter */
};

struct me_line;
struct me_snap;

struct mailedit {
    struct me_elem *v;
    int n, cap;
    int cur, anchor;                    /* the selection is between them */
    uint8_t last_para;                  /* the paragraph with no '\n' after it */
    int pending;                        /* the looks of what is typed next (as me_style_now), -1 = those around the caret */
    char **link;
    int nlink;
    struct me_img img[ME_MAX_IMG];
    int nimg;
    struct me_snap *undo, *redo;
    int nundo, nredo;
    bool typing;                        /* the last change was typing: it undoes as one */
    struct me_table *tab;
    int ntab, tabcap;
    int tc_at, tc_r, tc_c;              /* the cell being typed into: the table's element (-1 = none), row, column */
    char tc_buf[ME_CELL];               /* its words (wltext keeps the caret by this address) */
    struct me_elem *clip;               /* what was copied, with its looks */
    int nclip;
    char *clip_text;
    /* the layout */
    struct me_line *ln;
    int nln, lcap;
    int *xs, *wd;
    int xcap;
    int lw, ls;                         /* made for this width and scale (0 = out of date) */
    int vh;                             /* the box's height */
    int top;                            /* scrolled, logical pixels */
    int want_x;
    uint32_t *buf;
    size_t bufcap;
};

void me_init(struct mailedit *e);
void me_free(struct mailedit *e);
void me_set_text(struct mailedit *e, const char *utf8);        /* plain text; the caret at the start, nothing to undo */
/* `get` finds a "cid:" picture of the draft: its bytes (not taken) or NULL. */
bool me_set_html(struct mailedit *e, const char *html, const uint8_t *(*get)(void *ud, const char *cid, size_t *len), void *ud);

int me_key(struct mailedit *e, struct wlclip *clip, uint32_t ks, uint32_t mods);
void me_click(struct mailedit *e, int x, int y, bool shift, int clicks);
void me_drag(struct mailedit *e, int x, int y);
void me_scroll(struct mailedit *e, int pixels);
void me_style(struct mailedit *e, int bit);
void me_para(struct mailedit *e, int para);                     /* the same again: back to plain text */
void me_color(struct mailedit *e, int color);                   /* 0 .. ME_NCOLORS - 1 */
void me_text_size(struct mailedit *e, int by);                  /* -1 smaller, 1 larger */
void me_align(struct mailedit *e);                              /* the paragraph: left, centred, right, left ... */
int me_color_now(const struct mailedit *e);
void me_font(struct mailedit *e);                               /* sans, serif, mono, sans ... */
int me_font_now(const struct mailedit *e);
bool me_insert_table(struct mailedit *e);                       /* 2 columns, 3 rows, the first cell open */
void me_append_text(struct mailedit *e, const char *utf8);    /* plain words after everything (one step for undo) */
bool me_in_table(const struct mailedit *e);                     /* a cell is open: Tab and Esc are for the table */
void me_table_change(struct mailedit *e, int rows, int cols);   /* +1 / -1 at the open cell */
void me_leave_table(struct mailedit *e);
enum { ME_CELL_BOLD, ME_CELL_ITALIC, ME_CELL_ALIGN, ME_CELL_SHADE };
void me_cell_format(struct mailedit *e, int what);              /* the open cell: bold / italic on and off, the next alignment, the next tint (undoes) */
unsigned me_cell_now(const struct mailedit *e);                 /* its ME_CF_* (0 when no cell is open) */
uint32_t me_shade_rgb(int shade);                               /* 1 .. ME_SHADES */
int me_align_now(const struct mailedit *e);
uint32_t me_color_rgb(int color);
bool me_link(struct mailedit *e, const char *url);              /* on the selection, or the address itself; "" takes the link off */
bool me_add_image(struct mailedit *e, const char *name, uint8_t *data, size_t len);       /* at the caret; `data` is taken when true */
void me_image_size(struct mailedit *e);                         /* the selected picture: small, medium, large */
bool me_image_selected(const struct mailedit *e);
void me_undo(struct mailedit *e);
void me_redo(struct mailedit *e);
int me_style_now(const struct mailedit *e);                    /* the bits ME_BOLD ...; higher bits: colour and size */
int me_para_now(const struct mailedit *e);
const char *me_link_now(const struct mailedit *e);              /* "" when the caret is in no link */

void me_layout(struct mailedit *e, int width, int scale);
int me_height(struct mailedit *e);                              /* logical pixels */
void me_paint(struct mailedit *e, struct wlwin *w, int x, int y, int bw, int bh, bool focus);

bool me_formatted(const struct mailedit *e);                    /* is there anything plain text cannot say */
char *me_text(const struct mailedit *e, bool marked);           /* marked: list signs, "> ", link addresses, picture names; malloc'd */
char *me_html(const struct mailedit *e);                        /* malloc'd */
int me_used_images(const struct mailedit *e, const struct me_img **out, int max);     /* how many there are; fills at most max */
size_t me_bytes(const struct mailedit *e);                      /* of the pictures in the text */

int me_selftest(void);

#endif
