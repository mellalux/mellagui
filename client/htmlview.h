/*
 * htmlview.h - the HTML of a mail shown as a page, for mellagui-mail. No library, no scripts, no network and no files: what a picture is comes from the
 * program's callback.
 *
 *   hv_parse(html, n)                 the text (UTF-8) as a tree with its styles computed: the tags of a letter (headings, p, div, lists, quotes, pre, tables
 *                                     nested in tables, img, a, font, center ...), <style> blocks with tag / .class / #id selectors, style="" attributes.
 *                                     Scripts, forms' behaviour, @media blocks, floats and positioning are not there.
 *   hv_layout(d, width, scale, cb)    the page set out for a column of `width` logical pixels on a window of buffer scale `scale`
 *   hv_paint(d, px, pw, ph, scroll)   draws the part from `scroll` down into a buffer of pw x ph PHYSICAL pixels (XRGB), white behind
 *   hv_link_at(d, x, y)               the address of the link at a page position, NULL when there is none
 *   hv_remote(d, i)                   the addresses of the pictures that are on the net (i < hv_nremote): the program fetches them only when asked
 *
 * The tracking pictures (1 x 1) are neither shown nor listed. Everything is bounded (nodes, depth, rules, items), a damaged page gives what could be read.
 * Owner: htmlview.c.
 */
#ifndef MELLAGUI_HTMLVIEW_H
#define MELLAGUI_HTMLVIEW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

struct hv_doc;

struct hv_image {
    int w, h;
    const uint32_t *px;                 /* ARGB, alpha in the top byte, not premultiplied */
};

/* The picture of an <img src="url">, NULL when there is none (yet). The pointer must stay good until the next hv_layout or hv_free. */
typedef const struct hv_image *(*hv_image_fn)(void *ud, const char *url);

struct hv_doc *hv_parse(const char *html, size_t n);
void hv_free(struct hv_doc *d);
void hv_layout(struct hv_doc *d, int width, double scale, hv_image_fn image, void *ud);
int hv_height(const struct hv_doc *d);
void hv_paint(const struct hv_doc *d, uint32_t *px, int pw, int ph, int scroll);
const char *hv_link_at(const struct hv_doc *d, int x, int y);
const struct hv_image *hv_image_at(const struct hv_doc *d, int x, int y);   /* the picture shown at a page position, NULL when there is none */
/* Marking words to copy them (in the units of hv_link_at): the word nearest a point (-1: the page has none), the words from one to another (either way round;
 * b < 0: nothing), and what is marked as text (malloc'd, NULL = nothing). A new layout forgets the marking. */
int hv_text_at(const struct hv_doc *d, int x, int y);
void hv_select(struct hv_doc *d, int a, int b);
char *hv_selection(const struct hv_doc *d);
/* For searching: the page's words as one text (malloc'd; NULL = none), a space where the page has one; `*item` gets, for every byte, the word it is of (malloc'd,
 * the units of hv_select). hv_item_span: where a word is on the page. */
char *hv_flat(const struct hv_doc *d, int **item);
bool hv_item_span(const struct hv_doc *d, int i, int *y, int *h);
int hv_nremote(const struct hv_doc *d);
const char *hv_remote(const struct hv_doc *d, int i);
/* For the tests: "text x y w h |words|", "img x y w h url", "link x y w h url" lines. */
void hv_dump(const struct hv_doc *d, FILE *f, int max);
int hv_selftest(void);                  /* 0 when all pass (prints what failed) */

#endif
