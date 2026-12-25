/*
 * scandoc.h - what the scanning program does with data, without a window: the list of scanners as `scanimage` tells it, the PNM it writes,
 * turning a page, and a PDF of JPEG pages.
 */
#ifndef MELLAGUI_SCANDOC_H
#define MELLAGUI_SCANDOC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define SCAN_MAX_DEVICES 8
/* For --formatted-device-list: device, vendor, model, a line each. */
#define SCAN_LIST_FORMAT "%d\t%v\t%m%n"

struct scan_device {
    char id[192];
    char name[80];              /* "Canon TS3100 series" */
};

/* The scanners of the list; one that two drivers found is listed once (the airscan one). Returns how many. */
int scan_parse_devices(const char *text, struct scan_device *out, int max);

/* A binary PGM / PPM of 8 or 16 bits as XRGB8888 (malloc'd), NULL when it is not one, is cut off or is too big. */
uint32_t *scan_parse_pnm(const uint8_t *data, size_t len, int *w, int *h);

/* The picture turned clockwise `turns` quarter turns (malloc'd); *w and *h are those of the result. NULL when out of memory. */
uint32_t *scan_rotate(const uint32_t *px, int *w, int *h, int turns);

struct scan_pdf_page {
    const uint8_t *jpeg;        /* a three component JPEG */
    size_t len;
    int w, h, dpi, turns;       /* pixels as scanned; the page is turned clockwise by `turns` quarters */
};

/* A PDF with a page for each, in the paper's size (pixels / dpi). False when writing failed. */
bool scan_write_pdf(FILE *f, const struct scan_pdf_page *pages, int n);

#endif
