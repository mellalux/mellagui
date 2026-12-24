/*
 * vecdoc.h - the drawing of mellagui-draw (the vector graphics program): objects made of Bezier paths, their geometry, an anti-aliased painter
 * and the SVG reader / writer. No window in here: client/mellagui-draw.c draws the tools, `mellagui-draw --selftest` checks this file.
 *
 * Every object is a PATH (one or more sub-paths of anchors with two handles, absolute page coordinates) with a fill, a stroke and an opacity.
 * Rectangles, ellipses and polygons are made as paths, so every tool works on every object.
 *
 * Colours are 0xAARRGGBB; alpha 0 = none.
 */
#ifndef MELLAGUI_VECDOC_H
#define MELLAGUI_VECDOC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VD_MAX_PAGE 16384
#define VD_MAX_OBJS 20000
#define VD_MAX_NODES 100000                 /* in one sub-path */

struct vd_pt { double x, y; };

struct vd_node {
    struct vd_pt p, in, out;                /* the anchor and its handles (a handle equal to the anchor: a straight end) */
    bool smooth;                            /* moving one handle turns the other with it */
};

struct vd_sub {
    struct vd_node *node;
    int n, cap;
    bool closed;
};

/* 2 x 3 affine: x' = a x + c y + e, y' = b x + d y + f */
struct vd_mat { double a, b, c, d, e, f; };

#define VD_TEXT_MAX 4000
#define VD_MAX_LAYERS 32
#define VD_LAYER_NAME 48

/* What a text object was made from. Its sub-paths are the letters' outlines, built again from this by vt_build (vectext.h). */
struct vd_text {
    char s[VD_TEXT_MAX];                    /* UTF-8, lines end with \n */
    char family[64];
    double size;                            /* pixels, before `m` */
    bool bold, italic;
    int align;                              /* 0 left, 1 centred, 2 right */
    struct vd_mat m;                        /* from the text's own place (the first baseline's start is 0, 0) to the page */
};

#define VD_STOPS 16
#define VD_DASHES 8
#define VD_MAX_GUIDES 64

enum { VD_FLAT, VD_LINEAR, VD_RADIAL };

/* A gradient fill. `m` takes the gradient's own plane to the page: a linear one runs from u = 0 to u = 1, a radial one from the middle (0, 0)
 * to the circle of radius 1; so turning and stretching an object takes its gradient along. The stops are in rising order. */
struct vd_grad {
    int type;                               /* VD_FLAT: the object's `fill` is used */
    struct vd_mat m;
    int n;                                  /* >= 1 when type is not VD_FLAT */
    struct { double at; uint32_t c; } stop[VD_STOPS];
};

struct vd_layer {
    char name[VD_LAYER_NAME];
    bool hidden, locked;                    /* hidden: not painted; either way its objects cannot be picked */
};

/* A picture placed in the drawing (PNG or JPEG), shared by the copies of its object. */
struct vd_image {
    int ref, w, h;
    uint32_t *px;                           /* ARGB */
    uint8_t *file;                          /* as it came, for writing */
    size_t len;
};

/* What a rectangle was made from, so that its corners can be changed later: w x h with corner radius r, taken to the page by m. */
struct vd_rrect {
    bool on;
    double w, h, r;
    struct vd_mat m;
};

struct vd_obj {
    struct vd_image *img;                   /* NULL: not a picture; else the outline is its frame */
    struct vd_mat im;                       /* from the picture's pixels to the page */
    struct vd_rrect rr;                     /* off once the nodes are edited */
    int layer;                              /* index into the drawing's layers */
    struct vd_grad grad, sgrad;             /* of the fill and of the stroke */
    double dash[VD_DASHES], dash_off;       /* on, off, on ... in stroke widths, so a thicker line keeps its look */
    int ndash;                              /* 0: a solid line; else even */
    struct vd_text *text;                   /* NULL: a plain path */
    struct vd_sub *sub;
    int nsub;
    uint32_t fill, stroke;
    double width;                           /* of the stroke, page pixels */
    double opacity;                         /* 0 .. 1, of the whole object */
    bool round;                             /* round joins and caps; else mitre joins and flat caps */
    bool evenodd;
    int group;                              /* objects with the same number > 0 are one */
    bool sel;                               /* (the editor's; kept with the object so that undo keeps it) */
};

struct vd_doc {
    int w, h;                               /* the page */
    uint32_t bg;                            /* alpha 0 = see-through */
    struct vd_obj **obj;                    /* bottom to top; a layer's objects lie together, the layers in their order */
    struct vd_layer layer[VD_MAX_LAYERS];   /* bottom to top, one at least */
    int nlayer, active;                     /* the one new objects go to */
    int n, cap;
    int next_group;
    struct { double at; bool vertical; } guide[VD_MAX_GUIDES];     /* help lines, page pixels */
    int nguide;
};

struct vd_box { double x0, y0, x1, y1; };

struct vd_doc *vd_doc_new(int w, int h);
struct vd_doc *vd_doc_copy(const struct vd_doc *d);
void vd_doc_free(struct vd_doc *d);

struct vd_obj *vd_obj_new(void);            /* no sub-paths, black stroke of 2, no fill, opaque */
struct vd_obj *vd_obj_copy(const struct vd_obj *o);
void vd_obj_free(struct vd_obj *o);
void vd_clear_path(struct vd_obj *o);                /* the sub-paths go, the rest stays */
bool vd_add(struct vd_doc *d, struct vd_obj *o);        /* on top of its layer; takes the object (freed when it does not fit) */
/* Puts the objects back into layer order after their layers or places were changed (objects of one layer keep their order). */
void vd_sort(struct vd_doc *d);
bool vd_usable(const struct vd_doc *d, const struct vd_obj *o);        /* its layer is neither hidden nor locked */
/* A new empty layer at place `at` (0 = bottom), which becomes the active one; `name` NULL: "Layer N". False: there are too many. */
bool vd_layer_add(struct vd_doc *d, int at, const char *name);
void vd_layer_remove(struct vd_doc *d, int i);          /* with its objects; the last layer stays */
void vd_layer_move(struct vd_doc *d, int i, int to);
void vd_layer_merge_down(struct vd_doc *d, int i);      /* its objects go on top of the layer below */
void vd_remove(struct vd_doc *d, int i);

struct vd_sub *vd_sub_add(struct vd_obj *o);
bool vd_node_add(struct vd_sub *s, double x, double y);                  /* a corner with no handles at the end */
bool vd_node_insert(struct vd_sub *s, int at, const struct vd_node *n);
void vd_node_remove(struct vd_sub *s, int i);
/* Splits segment `seg` (from node seg to the next) at t without changing the shape; returns the new node's index, or -1. */
int vd_split(struct vd_sub *s, int seg, double t);
/* A corner becomes smooth (handles along the line between the neighbours) and a smooth one a corner without handles. */
void vd_toggle_smooth(struct vd_sub *s, int i);

struct vd_obj *vd_rect(double x, double y, double w, double h, double r);
struct vd_obj *vd_ellipse(double cx, double cy, double rx, double ry);
struct vd_obj *vd_line(double x0, double y0, double x1, double y1);
/* sides >= 3; star: points at r alternate with points at r * inner. `angle` = where the first point is (radians). */
struct vd_obj *vd_polygon(double cx, double cy, double r, double angle, int sides, bool star, double inner);
/* A freehand line: the points are thinned (to within `tol`) and joined smoothly. */
struct vd_obj *vd_freehand(const struct vd_pt *pt, int n, double tol);

void vd_transform(struct vd_obj *o, struct vd_mat m);
bool vd_bounds(const struct vd_obj *o, struct vd_box *b);               /* of the outline itself (not the stroke); false when empty */
/* Is (x, y) on the object: inside its fill, or within width / 2 + tol of its outline. */
bool vd_hit(const struct vd_obj *o, double x, double y, double tol);
/* The segment of the outline nearest to (x, y): false when none within tol. */
bool vd_nearest(const struct vd_obj *o, double x, double y, double tol, int *sub, int *seg, double *t);

/*
 * Paints the objects over `px` (w x h pixels, stride in pixels, 0xAARRGGBB): page point (x, y) lands on pixel (ox + x * scale, oy + y * scale).
 * The pixels' alpha is kept right, so a see-through picture can be painted too. The page background is NOT painted here.
 */
void vd_render(const struct vd_doc *d, uint32_t *px, int w, int h, int stride, double scale, double ox, double oy);
void vd_render_obj(const struct vd_obj *o, uint32_t *px, int w, int h, int stride, double scale, double ox, double oy);

/* A rectangle that keeps what it is made of. */
struct vd_obj *vd_rrect_make(double x, double y, double w, double h, double r);
void vd_rrect_radius(struct vd_obj *o, double r);             /* held to half the shorter side; only for o->rr.on */

/* A picture from a PNG or JPEG file's bytes (copied). NULL: *why says in words. */
struct vd_image *vd_image_new(const uint8_t *file, size_t len, const char **why);
void vd_image_unref(struct vd_image *im);
/* An object showing the picture in the box (takes the reference; no fill, no stroke). */
struct vd_obj *vd_image_obj(struct vd_image *im, double x, double y, double w, double h);
/* The picture's colour under a page point; false: not on it. */
bool vd_image_colour(const struct vd_obj *o, double x, double y, uint32_t *c);

/* The drawing as an SVG file (malloc'd, NUL ended; *len without the NUL). */
char *vd_svg_write(const struct vd_doc *d, size_t *len);
/*
 * Reads SVG: paths, rect, circle, ellipse, line, polyline, polygon, groups, transforms, viewBox, plain fill / stroke styles.
 * *skipped counts what could not be kept (text, images, gradients, <style> ...): a program must not write over such a file unasked.
 */
struct vd_doc *vd_svg_read(const char *buf, size_t len, int *skipped, char *err, size_t errsz);

/* `n` bytes as a gzip file (.svgz), malloc'd; NULL: out of memory. vd_svg_read takes such a file as it is. */
char *vd_gzip(const char *in, size_t n, size_t *outn);

/* The colour of a gradient at t (held at the ends). */
uint32_t vd_grad_colour(const struct vd_grad *g, double t);

/* "#rgb", "#rrggbb", "#rrggbbaa", a few names, "none". */
bool vd_color_parse(const char *s, uint32_t *out);
void vd_color_text(uint32_t c, char *out, size_t n);                     /* "#rrggbb", "#rrggbbaa" or "none" */

#endif
