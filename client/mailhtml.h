/*
 * mailhtml - the HTML page of the letter that mellagui-mail shows: htmlview's document, its pictures and the buffer it is painted into.
 *
 * Pictures that came with the letter ("cid:" parts, data: addresses) are shown at once. Pictures on the net are fetched only after mh_load() - a letter that
 * loads them by itself tells its sender when and where it was read. They are fetched with curl (http / https only, no cookies, no referrer, a size and a
 * time limit; $MELLAGUI_MAIL_CURL names another program), at most four at a time, without the window ever waiting. Owner: mailhtml.c.
 */
#ifndef MELLAGUI_MAILHTML_H
#define MELLAGUI_MAILHTML_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

struct hv_doc;
struct mm_msg;
struct wlwin;
struct mh_pic;
struct hv_image;

struct mailhtml {
    struct hv_doc *doc;                 /* NULL = no page */
    const struct mm_msg *m;
    struct mh_pic **pic;
    int npic, cappic;
    bool dark;                          /* the page is shown with its lightness turned round (white becomes black, the colours stay what they are) */
    bool asked;                         /* the pictures on the net were asked for */
    size_t total;                       /* bytes of decoded pictures */
    int width, scale;                   /* what the page is laid out for (0 = not yet) */
    uint32_t *buf;
    size_t bufcap;
};

bool mh_decodable(const uint8_t *data, size_t len);             /* a picture a decoder may be given: a usual kind, not a huge one */
void mh_open(struct mailhtml *h, const struct mm_msg *m);       /* m->html becomes the page (none: closed). m must live until mh_close */
void mh_close(struct mailhtml *h);
void mh_layout(struct mailhtml *h, int width, int scale);       /* does nothing when it is laid out for this already */
int mh_height(const struct mailhtml *h);
void mh_paint(struct mailhtml *h, struct wlwin *w, int x, int y, int bw, int bh, int scroll);
const char *mh_link(const struct mailhtml *h, int px, int py);  /* at a position of the page */
const struct hv_image *mh_image_at(const struct mailhtml *h, int px, int py);    /* the picture at a position of the page (its pixels are ARGB) */
bool mh_has_remote(const struct mailhtml *h);                   /* pictures on the net that were not asked for yet */
void mh_load(struct mailhtml *h);
bool mh_busy(const struct mailhtml *h);
bool mh_poll(struct mailhtml *h);                               /* true when a picture came (the page must be painted again) */
void mh_dump(const struct mailhtml *h, FILE *f);

/* Somebody's letter made fit to be quoted under an answer or sent on: its <style> blocks and its body, without scripts, frames, forms, event attributes,
 * javascript: addresses, <meta> / <base> / <link> and comments. malloc'd (NULL = no memory). */
char *mh_quotable(const char *html);
int mh_selftest(void);

#endif
