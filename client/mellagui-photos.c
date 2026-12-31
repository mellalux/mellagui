/*
 * mellagui-photos - the photos of this computer's folders: by the day they were taken, by folder, by the people in them and on a map.
 *
 *   mellagui-photos [--size WxH] [--view photos|albums|people|places|favourites] | --selftest
 *
 * The library: the pictures (JPEG, PNG, WebP) of the folders of photos.conf (`folder = PATH`; none written = $XDG_PICTURES_DIR or ~/Pictures),
 * walked a little at a time between the frames like mellagui-music's; what a picture says of itself (EXIF: the time it was taken, the camera, the
 * place, its size) is kept in $XDG_CACHE_HOME/mellagui/photos/photos.tsv, so that a file whose size and time are the same is not read again. A picture
 * without an EXIF date counts by its file's time.
 *
 * The squares of the grids and the big picture of the viewer are made by photothumb.c's threads (kept on disk); the faces by photofaces.c's thread
 * (needs faceid's two model files; grouped into people here, named by the user or by the people mellagui-cctv knows); the map is
 * OpenStreetMap's (osmtiles.c). $MELLAGUI_PHOTOS_DUMP=FILE writes the state after every paint (tests); $MELLAGUI_PHOTOS_FACES=no leaves the faces alone.
 *
 * Keys: 1 photos, 2 albums, 3 people, 4 places, 5 favourites, Ctrl+F or / search, the arrows choose, Enter opens, Esc back, L folders, F5 read
 * the folders again, F1 help, Ctrl+Q. In the viewer: Left / Right, F favourite, I details, Space slide show, + / - zoom, 0 the whole picture, Esc.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "cctvpeople.h"
#include "exif.h"
#include "font.h"
#include "img.h"
#include "keymap.h"
#include "metrics.h"
#include "osmtiles.h"
#include "pathcomp.h"
#include "photofaces.h"
#include "photothumb.h"
#include "protocol.h"
#include "theme.h"
#include "uikit.h"
#include "util.h"
#include "wlc.h"
#include "wlcard.h"
#include "wlclip.h"
#include "wlhelp.h"
#include "wlpicker.h"
#include "wlrail.h"
#include "wlsbar.h"
#include "wltext.h"
#include "wlwin.h"
#include "../src/lang.h"

#define HEAD_H 52                       /* the title and the search field */
#define PAD 16
#define ROW_H 28
#define TILE 148                        /* a photo's square in the grid (wider when the row has room) */
#define GAP 4
#define DAY_H 42                        /* a day's heading */
#define ATILE 176                       /* an album's picture */
#define PTILE 116                       /* a person's round face */
#define TB_H 56                         /* the viewer's bar */
#define INFO_W 330                      /* the viewer's details */
#define INFO_TOP 54                     /* where their lines begin (above: the title) */
#define SCAN_MS 12
#define MAX_FOLDERS 16
#define SLIDE_MS 4000
#define PIN 46                          /* a place's round picture on the map */
#define PIN_CELL 64                     /* photos closer than this on the screen are one place */

enum view { V_PHOTOS, V_ALBUMS, V_PEOPLE, V_PLACES, V_FAVS, V_COUNT };
enum { B_PHOTOS, B_ALBUMS, B_PEOPLE, B_PLACES, B_FAVS, B_FOLDERS, B_RESCAN, B_HELP, B_COUNT };
enum prompt { P_NONE, P_FOLDERS, P_PICK, P_NAME, P_HELP };

struct photo {
    char *path, *camera;
    int64_t mtime, size;
    int64_t when;                       /* when it was taken: the local clock's date and time as seconds (timegm of them) */
    bool dated;                         /* from EXIF (else the file's time) */
    int w, h;                           /* as shown (EXIF orientation applied); 0 = not known */
    bool gps;
    double lat, lon;
    int album;
    /* attached (attach()) */
    bool fav;
    int seen;                           /* its entry in the faces found (-1 = not looked at yet) */
};

struct album {
    char *dir, *name;
    int *photos, n;                     /* newest first */
    int64_t newest, oldest;
};

struct library {
    struct photo *p;                    /* newest first */
    int n, cap;
    struct album *al;                   /* the folders, the newest first */
    int nal;
};

struct scan {
    bool on;
    char **dirs;
    int nd, cap;
    struct library lib;
    int files, read;
    int64_t started_ms, shown_ms;
};

/* the faces found (photofaces.h), a record a picture */
struct seen {
    char *path;
    int64_t mtime, size;
    int n, first;                       /* its faces: face[first .. first + n) (n -1: not readable) */
};

struct face {
    int seen, i;                        /* the picture's record and the face's number in it (its cut: pf_crop_path) */
    float x, y, w, h, score;
    float print[FACEID_PRINT];
    int person;                         /* in a->people, -1 = none shown */
};

struct named {                          /* photos-people.tsv: a name and what the person's faces look like */
    char name[64];
    float print[FACEID_PRINT];
};

struct person {
    char name[64];
    bool cam;                           /* the name comes from the cameras' people */
    int *faces, n;
    int cover;                          /* the clearest face */
    int nphotos;
    struct lm_image crop;               /* PF_CROP, px NULL = not loaded */
    int crop_state;                     /* 0 not tried, 1 there, 2 none */
    uint32_t *round;                    /* the crop as a round ARGB picture of round_d physical pixels */
    int round_d;
    float mid[FACEID_PRINT];            /* the average face */
};

struct section {                        /* a day of a photo grid */
    int first, n;                       /* rows[first .. first + n) */
    int y;                              /* its heading's top, from the grid's top */
    int64_t day;
};

struct pin {                            /* a place of the map: photos close together on the screen */
    double sx, sy;                      /* the middle, window coordinates */
    int *photos, n;
};

struct app {
    struct wlwin win;
    struct wlclip clip;
    enum view view;
    enum prompt prompt;
    int hover;
    struct wlrail_anim ran;
    double px, py;
    bool has_pointer;
    char msg[200];
    int64_t msg_ms;
    /* the library */
    struct library lib;
    struct photo *cache;
    int ncache;
    struct scan scan;
    char folders[MAX_FOLDERS][PATH_MAX];
    int nfolders;
    bool folders_set;
    char **favs;                        /* the favourites' paths, sorted */
    int nfavs;
    /* the faces */
    bool faces_on;
    struct seen *seen;
    int nseen, capseen;
    int *seen_hash, seen_hcap;
    struct face *faces;
    int nfaces, capfaces;
    struct named *names;
    int nnames;
    struct person *people;
    int npeople;
    int singles;                        /* faces seen once, of nobody named */
    bool regroup;
    int64_t grouped_ms;
    /* what is shown */
    char filter[128];
    bool search_focus;
    int album, person;                  /* opened (-1 = the grid of them) */
    int *rows, nrows, rows_cap;
    struct section *sec;
    int nsec, sec_cap, sec_cols, sec_w, sec_ts, sec_h;
    int scroll, scroll_max, sb_grab;
    int ftop, fsb_grab;                 /* the folders card's list: its first row shown, the held scroll bar */
    int itop, ih, isb_grab;             /* the viewer's details: scrolled by, how tall they are, the held scroll bar */
    int sel;
    /* the map */
    int mz;
    double mcx, mcy;                    /* the middle of the map, pixels of the world at zoom mz */
    bool map_fitted, map_drag, map_moved;
    double drag_x, drag_y, drag_cx, drag_cy;
    struct pin *pins;
    int npins;
    int *place, nplace;                 /* the photos of the place opened (nplace 0 = the map) */
    uint32_t map_click_ms;
    /* the viewer */
    int vk;                             /* rows[vk] is shown, -1 = none */
    bool info;
    bool slide;
    int64_t slide_ms;
    double zoom, pan_x, pan_y;
    bool pan_drag;
    double pan_px, pan_py, pan_x0, pan_y0;
    char exif[10][200];
    int nexif, exif_of;
    /* the cards */
    struct wlhelp help;
    int c_hover, c_down;
    char field[PATH_MAX];
    struct wlpicker pick;
    char card_err[160];
    int name_person;
    int menu_row;
};

static const char *g_dump;
static int64_t now_ms(void) { return wlrail_now(); }

static void say(struct app *a, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(a->msg, sizeof(a->msg), fmt, ap);
    va_end(ap);
    a->msg_ms = now_ms();
    a->win.redraw = true;
}

static char *dupe(const char *s) { return strdup(s ? s : ""); }

static const char *base_name(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

/* ================================================================ files ================================================================ */

static void conf_dir(char *out, size_t n)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    if (x && *x)
        snprintf(out, n, "%s/mellagui", x);
    else
        snprintf(out, n, "%s/.config/mellagui", home ? home : "/tmp");
}

static void conf_file(const char *name, char *out, size_t n)
{
    char d[PATH_MAX - 64];
    conf_dir(d, sizeof(d));
    snprintf(out, n, "%s/%s", d, name);
}

static void cache_file(const char *name, char *out, size_t n)
{
    const char *x = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
    if (x && *x)
        snprintf(out, n, "%s/mellagui/photos/%s", x, name);
    else
        snprintf(out, n, "%s/.cache/mellagui/photos/%s", home ? home : "/tmp", name);
}

static void dir_of(const char *path, char *out, size_t n)
{
    snprintf(out, n, "%s", path);
    char *s = strrchr(out, '/');
    if (s && s != out)
        *s = 0;
}

/* $XDG_PICTURES_DIR (user-dirs.dirs), else ~/Pictures */
static void default_folder(char *out, size_t n)
{
    const char *home = getenv("HOME"), *env = getenv("XDG_PICTURES_DIR");
    if (env && *env) {
        snprintf(out, n, "%s", env);
        return;
    }
    char cfg[PATH_MAX], path[PATH_MAX];
    conf_dir(cfg, sizeof(cfg));
    char *sl = strrchr(cfg, '/');
    if (sl)
        *sl = 0;
    snprintf(path, sizeof(path), "%.4000s/user-dirs.dirs", cfg);
    snprintf(out, n, "%s/Pictures", home ? home : "");
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    char line[PATH_MAX];
    while (fgets(line, sizeof(line), f)) {
        char *v = strstr(line, "XDG_PICTURES_DIR=\"");
        if (v != line)
            continue;
        v += 18;
        char *end = strchr(v, '"');
        if (end)
            *end = 0;
        if (!strncmp(v, "$HOME", 5))
            snprintf(out, n, "%s%s", home ? home : "", v + 5);
        else
            snprintf(out, n, "%s", v);
    }
    fclose(f);
}

static void conf_load(struct app *a)
{
    char path[PATH_MAX];
    conf_file("photos.conf", path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (f) {
        char line[PATH_MAX + 32];
        while (fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n")] = 0;
            char *eq = strchr(line, '=');
            if (!eq || line[0] == '#')
                continue;
            char *k = line, *v = eq + 1;
            *eq = 0;
            while (*v == ' ')
                v++;
            for (char *e = eq - 1; e >= k && *e == ' '; e--)
                *e = 0;
            if (!strcmp(k, "folder") && a->nfolders < MAX_FOLDERS && *v) {
                snprintf(a->folders[a->nfolders++], PATH_MAX, "%s", v);
                a->folders_set = true;
            } else if (!strcmp(k, "folders") && !strcmp(v, "none")) {
                a->folders_set = true;
            }
        }
        fclose(f);
    }
    if (!a->folders_set) {
        default_folder(a->folders[0], PATH_MAX);
        a->nfolders = 1;
    }
}

static void conf_save(struct app *a)
{
    char d[PATH_MAX - 64], path[PATH_MAX], tmp[PATH_MAX + 8];
    conf_dir(d, sizeof(d));
    pt_mkdirs(d);
    conf_file("photos.conf", path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    fprintf(f, "# mellagui-photos\n");
    for (int i = 0; i < a->nfolders; i++)
        fprintf(f, "folder = %s\n", a->folders[i]);
    if (!a->nfolders)
        fprintf(f, "folders = none\n");
    if (fclose(f) == 0)
        rename(tmp, path);
}

static int cmp_str(const void *x, const void *y) { return strcmp(*(char *const *)x, *(char *const *)y); }

static void favs_load(struct app *a)
{
    char path[PATH_MAX];
    conf_file("photos-favourites", path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    char line[PATH_MAX + 2];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\n")] = 0;
        if (line[0] != '/')
            continue;
        char **n = realloc(a->favs, (size_t)(a->nfavs + 1) * sizeof(char *));
        if (!n)
            break;
        a->favs = n;
        a->favs[a->nfavs++] = strdup(line);
    }
    fclose(f);
    qsort(a->favs, (size_t)a->nfavs, sizeof(char *), cmp_str);
}

static void favs_save(struct app *a)
{
    char d[PATH_MAX - 64], path[PATH_MAX], tmp[PATH_MAX + 8];
    conf_dir(d, sizeof(d));
    pt_mkdirs(d);
    conf_file("photos-favourites", path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    for (int i = 0; i < a->nfavs; i++)
        fprintf(f, "%s\n", a->favs[i]);
    if (fclose(f) == 0)
        rename(tmp, path);
}

static bool fav_has(const struct app *a, const char *path)
{
    return a->nfavs && bsearch(&path, a->favs, (size_t)a->nfavs, sizeof(char *), cmp_str);
}

static void names_load(struct app *a)
{
    char path[PATH_MAX];
    conf_file("photos-people.tsv", path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    char line[1024];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\n")] = 0;
        char *tab = strchr(line, '\t');
        if (!tab || line[0] == '#')
            continue;
        *tab = 0;
        struct named *n = realloc(a->names, (size_t)(a->nnames + 1) * sizeof(*n));
        if (!n)
            break;
        a->names = n;
        snprintf(n[a->nnames].name, sizeof(n[0].name), "%.63s", line);
        if (pf_print_dec(tab + 1, n[a->nnames].print) && line[0])
            a->nnames++;
    }
    fclose(f);
}

static void names_save(struct app *a)
{
    char d[PATH_MAX - 64], path[PATH_MAX], tmp[PATH_MAX + 8];
    conf_dir(d, sizeof(d));
    pt_mkdirs(d);
    conf_file("photos-people.tsv", path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    fprintf(f, "# mellagui-photos: the people named, and what their faces look like on average\n");
    for (int i = 0; i < a->nnames; i++) {
        char b[700];
        pf_print_enc(a->names[i].print, b);
        fprintf(f, "%s\t%s\n", a->names[i].name, b);
    }
    if (fclose(f) == 0)
        rename(tmp, path);
}

/* ================================================================ what a picture says ================================================================ */

static bool picture_name(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot && (!strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg") || !strcasecmp(dot, ".png") || !strcasecmp(dot, ".webp"));
}

static uint32_t be16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint32_t le24(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16; }

/* the size the file's header says (before any turn) */
static bool header_size(const uint8_t *d, size_t n, int *w, int *h)
{
    if (n >= 24 && !memcmp(d, "\x89PNG\r\n\x1a\n", 8) && !memcmp(d + 12, "IHDR", 4)) {
        *w = (int)be32(d + 16);
        *h = (int)be32(d + 20);
        return true;
    }
    if (n >= 4 && d[0] == 0xff && d[1] == 0xd8) {
        size_t p = 2;
        while (p + 9 < n) {
            if (d[p] != 0xff) {
                p++;
                continue;
            }
            unsigned m = d[p + 1];
            if (m == 0xff || m == 0xd8 || m == 0x01 || (m >= 0xd0 && m <= 0xd7)) {
                p += m == 0xff ? 1 : 2;
                continue;
            }
            if ((m >= 0xc0 && m <= 0xc3) || (m >= 0xc5 && m <= 0xc7) || (m >= 0xc9 && m <= 0xcb) || (m >= 0xcd && m <= 0xcf)) {
                *h = (int)be16(d + p + 5);
                *w = (int)be16(d + p + 7);
                return true;
            }
            if (m == 0xda || m == 0xd9)
                return false;
            p += 2 + be16(d + p + 2);
        }
        return false;
    }
    if (n >= 30 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WEBP", 4)) {
        if (!memcmp(d + 12, "VP8X", 4)) {
            *w = (int)le24(d + 24) + 1;
            *h = (int)le24(d + 27) + 1;
            return true;
        }
        if (!memcmp(d + 12, "VP8 ", 4) && n >= 30) {
            *w = (int)((d[26] | d[27] << 8) & 0x3fff);
            *h = (int)((d[28] | d[29] << 8) & 0x3fff);
            return true;
        }
        if (!memcmp(d + 12, "VP8L", 4) && n >= 25) {
            uint32_t b = (uint32_t)d[21] | (uint32_t)d[22] << 8 | (uint32_t)d[23] << 16 | (uint32_t)d[24] << 24;
            *w = (int)(b & 0x3fff) + 1;
            *h = (int)(b >> 14 & 0x3fff) + 1;
            return true;
        }
    }
    return false;
}

static int64_t civil_of_time(time_t t)
{
    struct tm tm;
    localtime_r(&t, &tm);
    return (int64_t)timegm(&tm);
}

static bool parse_taken(const char *s, int64_t *out)
{
    int y, mo, d, h = 0, mi = 0, sec = 0;
    if (sscanf(s, "%d%*c%d%*c%d %d:%d:%d", &y, &mo, &d, &h, &mi, &sec) < 3 || y < 1900 || y > 2200 || mo < 1 || mo > 12 || d < 1 || d > 31)
        return false;
    struct tm tm = { .tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = d, .tm_hour = h, .tm_min = mi, .tm_sec = sec };
    *out = (int64_t)timegm(&tm);
    return true;
}

/* everything the library keeps of a picture; false = not a picture after all */
static bool read_photo(const char *path, const struct stat *st, struct photo *p)
{
    memset(p, 0, sizeof(*p));
    p->path = dupe(path);
    p->mtime = (int64_t)st->st_mtime;
    p->size = (int64_t)st->st_size;
    p->when = civil_of_time(st->st_mtime);
    p->seen = -1;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        p->camera = dupe("");
        return true;
    }
    enum { HEAD = 256 << 10 };
    uint8_t *b = malloc(HEAD);
    ssize_t n = b ? pread(fd, b, HEAD, 0) : -1;
    close(fd);
    struct lm_exif x;
    memset(&x, 0, sizeof(x));
    bool ex = n > 0 && lm_exif_read_mem(b, (size_t)n, &x);
    int w = 0, h = 0;
    if (n > 0 && header_size(b, (size_t)n, &w, &h)) {
        p->w = w;
        p->h = h;
    }
    free(b);
    char cam[200] = "";
    if (ex) {
        int64_t t;
        if (x.taken[0] && parse_taken(x.taken, &t)) {
            p->when = t;
            p->dated = true;
        }
        if (x.make[0] && x.model[0] && !strncasecmp(x.model, x.make, strlen(x.make)))
            snprintf(cam, sizeof(cam), "%s", x.model);
        else
            snprintf(cam, sizeof(cam), "%s%s%s", x.make, x.make[0] && x.model[0] ? " " : "", x.model);
        if (x.has_gps) {
            p->gps = true;
            p->lat = x.lat;
            p->lon = x.lon;
        }
        if (x.orientation >= 5 && x.orientation <= 8) {
            int t2 = p->w;
            p->w = p->h;
            p->h = t2;
        }
    }
    for (char *c = cam; *c; c++)
        if (*c == '\t' || *c == '\n')
            *c = ' ';
    p->camera = dupe(cam);
    return true;
}

/* ================================================================ the library ================================================================ */

static void photo_free(struct photo *p)
{
    free(p->path);
    free(p->camera);
}

static void lib_clear(struct library *l)
{
    for (int i = 0; i < l->n; i++)
        photo_free(&l->p[i]);
    free(l->p);
    for (int i = 0; i < l->nal; i++) {
        free(l->al[i].dir);
        free(l->al[i].name);
        free(l->al[i].photos);
    }
    free(l->al);
    memset(l, 0, sizeof(*l));
}

static struct photo *lib_add(struct library *l)
{
    if (l->n == l->cap) {
        int cap = l->cap ? l->cap * 2 : 256;
        struct photo *n = realloc(l->p, (size_t)cap * sizeof(*n));
        if (!n)
            return NULL;
        l->p = n;
        l->cap = cap;
    }
    struct photo *p = &l->p[l->n++];
    memset(p, 0, sizeof(*p));
    p->seen = -1;
    return p;
}

static struct photo photo_copy(const struct photo *o)
{
    struct photo n = *o;
    n.path = dupe(o->path);
    n.camera = dupe(o->camera);
    return n;
}

static int cmp_newest(const void *x, const void *y)
{
    const struct photo *a = x, *b = y;
    if (a->when != b->when)
        return a->when > b->when ? -1 : 1;
    return strcmp(a->path, b->path);
}

static int cmp_album_dir(const void *x, const void *y) { return strcmp(((const struct album *)x)->dir, ((const struct album *)y)->dir); }

static int cmp_album_newest(const void *x, const void *y)
{
    const struct album *a = x, *b = y;
    if (a->newest != b->newest)
        return a->newest > b->newest ? -1 : 1;
    return strcmp(a->dir, b->dir);
}

/* sorts the photos (newest first) and makes the albums (a folder each) */
static void lib_group(struct library *l)
{
    qsort(l->p, (size_t)l->n, sizeof(struct photo), cmp_newest);
    for (int i = 0; i < l->nal; i++) {
        free(l->al[i].dir);
        free(l->al[i].name);
        free(l->al[i].photos);
    }
    free(l->al);
    l->al = NULL;
    l->nal = 0;
    if (!l->n)
        return;
    struct album *al = calloc((size_t)l->n, sizeof(*al));
    if (!al)
        return;
    int nal = 0;
    for (int i = 0; i < l->n; i++) {                                    /* the folders, once each (sorted names: a bsearch) */
        char d[PATH_MAX];
        dir_of(l->p[i].path, d, sizeof(d));
        struct album key = { .dir = d };
        struct album *f = nal ? bsearch(&key, al, (size_t)nal, sizeof(*al), cmp_album_dir) : NULL;
        if (!f) {
            int at = nal;
            while (at > 0 && strcmp(al[at - 1].dir, d) > 0)
                at--;
            memmove(al + at + 1, al + at, (size_t)(nal - at) * sizeof(*al));
            memset(&al[at], 0, sizeof(*al));
            al[at].dir = dupe(d);
            al[at].name = dupe(base_name(d));
            nal++;
        }
    }
    for (int i = 0; i < l->n; i++) {
        char d[PATH_MAX];
        dir_of(l->p[i].path, d, sizeof(d));
        struct album key = { .dir = d };
        struct album *f = bsearch(&key, al, (size_t)nal, sizeof(*al), cmp_album_dir);
        if (!f)
            continue;
        int *np = realloc(f->photos, (size_t)(f->n + 1) * sizeof(int));
        if (!np)
            continue;
        f->photos = np;
        if (!f->n || l->p[i].when > f->newest)
            f->newest = l->p[i].when;
        if (!f->n || l->p[i].when < f->oldest)
            f->oldest = l->p[i].when;
        f->photos[f->n++] = i;                                          /* (the photos are newest first already) */
    }
    qsort(al, (size_t)nal, sizeof(*al), cmp_album_newest);
    for (int k = 0; k < nal; k++)
        for (int j = 0; j < al[k].n; j++)
            l->p[al[k].photos[j]].album = k;
    l->al = al;
    l->nal = nal;
}

static void clean_field(char *s)
{
    for (; *s; s++)
        if (*s == '\t' || *s == '\n' || *s == '\r')
            *s = ' ';
}

static void cache_save(const struct library *l)
{
    char path[PATH_MAX], tmp[PATH_MAX + 8], dir[PATH_MAX];
    cache_file("photos.tsv", path, sizeof(path));
    dir_of(path, dir, sizeof(dir));
    pt_mkdirs(dir);
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    fprintf(f, "# mellagui-photos library 1\n");
    for (int i = 0; i < l->n; i++) {
        const struct photo *p = &l->p[i];
        clean_field(p->camera);
        fprintf(f, "%s\t%lld\t%lld\t%lld\t%d\t%d\t%d\t%d\t%.7f\t%.7f\t%s\n", p->path, (long long)p->mtime, (long long)p->size, (long long)p->when, p->dated, p->w,
                p->h, p->gps, p->lat, p->lon, p->camera);
    }
    if (fclose(f) == 0)
        rename(tmp, path);
}

static int cmp_photo_path(const void *x, const void *y) { return strcmp(((const struct photo *)x)->path, ((const struct photo *)y)->path); }

static void cache_load(struct app *a)
{
    char path[PATH_MAX];
    cache_file("photos.tsv", path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    struct library l = { 0 };
    char *line = NULL;
    size_t cap = 0;
    while (getline(&line, &cap, f) > 0) {
        if (line[0] == '#')
            continue;
        line[strcspn(line, "\n")] = 0;
        char *fld[11];
        int n = 0;
        for (char *p = line; n < 11;) {
            fld[n++] = p;
            char *t = strchr(p, '\t');
            if (!t)
                break;
            *t = 0;
            p = t + 1;
        }
        if (n < 11)
            continue;
        struct photo *p = lib_add(&l);
        if (!p)
            break;
        p->path = dupe(fld[0]);
        p->mtime = strtoll(fld[1], NULL, 10);
        p->size = strtoll(fld[2], NULL, 10);
        p->when = strtoll(fld[3], NULL, 10);
        p->dated = atoi(fld[4]) != 0;
        p->w = atoi(fld[5]);
        p->h = atoi(fld[6]);
        p->gps = atoi(fld[7]) != 0;
        p->lat = strtod(fld[8], NULL);
        p->lon = strtod(fld[9], NULL);
        p->camera = dupe(fld[10]);
    }
    free(line);
    fclose(f);
    a->lib = l;
    lib_group(&a->lib);
}

static const struct photo *cache_find(const struct app *a, const char *path)
{
    struct photo key = { .path = (char *)path };
    return a->ncache ? bsearch(&key, a->cache, (size_t)a->ncache, sizeof(struct photo), cmp_photo_path) : NULL;
}

/* ================================================================ the faces ================================================================ */

static uint64_t str_hash(const char *s)
{
    uint64_t h = 1469598103934665603ull;
    for (; *s; s++)
        h = (h ^ (unsigned char)*s) * 1099511628211ull;
    return h;
}

static int seen_find(const struct app *a, const char *path)
{
    if (!a->seen_hcap)
        return -1;
    for (size_t i = str_hash(path) & (size_t)(a->seen_hcap - 1);; i = (i + 1) & (size_t)(a->seen_hcap - 1)) {
        int k = a->seen_hash[i];
        if (k < 0)
            return -1;
        if (!strcmp(a->seen[k].path, path))
            return k;
    }
}

static void seen_rehash(struct app *a, int cap)
{
    int *h = malloc((size_t)cap * sizeof(int));
    if (!h)
        return;
    for (int i = 0; i < cap; i++)
        h[i] = -1;
    for (int k = 0; k < a->nseen; k++) {
        size_t i = str_hash(a->seen[k].path) & (size_t)(cap - 1);
        while (h[i] >= 0)
            i = (i + 1) & (size_t)(cap - 1);
        h[i] = k;
    }
    free(a->seen_hash);
    a->seen_hash = h;
    a->seen_hcap = cap;
}

/* a picture's faces (a new record, or one that replaces the record of the same path) */
static void seen_add(struct app *a, const struct pf_result *r)
{
    int k = seen_find(a, r->path);
    if (k < 0) {
        if (a->nseen == a->capseen) {
            int cap = a->capseen ? a->capseen * 2 : 256;
            struct seen *n = realloc(a->seen, (size_t)cap * sizeof(*n));
            if (!n)
                return;
            a->seen = n;
            a->capseen = cap;
        }
        k = a->nseen++;
        a->seen[k].path = dupe(r->path);
        if (a->nseen * 2 > a->seen_hcap)
            seen_rehash(a, a->seen_hcap ? a->seen_hcap * 2 : 1024);
        else {
            size_t i = str_hash(r->path) & (size_t)(a->seen_hcap - 1);
            while (a->seen_hash[i] >= 0)
                i = (i + 1) & (size_t)(a->seen_hcap - 1);
            a->seen_hash[i] = k;
        }
    }
    struct seen *s = &a->seen[k];
    s->mtime = r->mtime;
    s->size = r->size;
    s->n = r->n;
    s->first = a->nfaces;                                               /* (the faces of a record it replaces stay, unused) */
    for (int i = 0; i < r->n; i++) {
        if (a->nfaces == a->capfaces) {
            int cap = a->capfaces ? a->capfaces * 2 : 256;
            struct face *n = realloc(a->faces, (size_t)cap * sizeof(*n));
            if (!n) {
                s->n = i;
                return;
            }
            a->faces = n;
            a->capfaces = cap;
        }
        struct face *f = &a->faces[a->nfaces++];
        f->seen = k;
        f->i = i;
        f->x = r->f[i].x;
        f->y = r->f[i].y;
        f->w = r->f[i].w;
        f->h = r->f[i].h;
        f->score = r->f[i].score;
        memcpy(f->print, r->f[i].print, sizeof(f->print));
        f->person = -1;
    }
}

static void seen_load_one(void *ctx, const struct pf_result *r) { seen_add(ctx, r); }

/* the favourites and the faces of every photo of the library */
static void attach(struct app *a)
{
    for (int i = 0; i < a->lib.n; i++) {
        struct photo *p = &a->lib.p[i];
        p->fav = fav_has(a, p->path);
        int k = seen_find(a, p->path);
        p->seen = k >= 0 && a->seen[k].mtime == p->mtime && a->seen[k].size == p->size ? k : -1;
    }
}

static int photo_faces(const struct app *a, const struct photo *p, int *first)
{
    if (p->seen < 0 || a->seen[p->seen].n <= 0)
        return 0;
    *first = a->seen[p->seen].first;
    return a->seen[p->seen].n;
}

static void person_free(struct person *p)
{
    free(p->faces);
    lm_img_free(&p->crop);
    free(p->round);
}

static void normalise(float *v)
{
    double s = 0;
    for (int i = 0; i < FACEID_PRINT; i++)
        s += (double)v[i] * v[i];
    float k = s > 0 ? (float)(1.0 / sqrt(s)) : 0;
    for (int i = 0; i < FACEID_PRINT; i++)
        v[i] *= k;
}

static float dot(const float *x, const float *y)
{
    float s = 0;
    for (int i = 0; i < FACEID_PRINT; i++)
        s += x[i] * y[i];
    return s;
}

static int cmp_people(const void *x, const void *y)
{
    const struct person *a = x, *b = y;
    if (a->n != b->n)
        return b->n - a->n;
    return strcasecmp(a->name, b->name);
}

static void view_rows(struct app *a);

/* The faces of the library's photos into people: the groups (pf_group), named by photos-people.tsv, else by the cameras' people; groups of the same
 * name are one person; a group of one face of nobody named is left out (counted in `singles`). */
static void people_build(struct app *a)
{
    char opened[64] = "";
    int opened_face = -1;
    if (a->person >= 0 && a->person < a->npeople) {
        snprintf(opened, sizeof(opened), "%s", a->people[a->person].name);
        opened_face = a->people[a->person].cover;
    }
    for (int i = 0; i < a->npeople; i++)
        person_free(&a->people[i]);
    free(a->people);
    a->people = NULL;
    a->npeople = 0;
    a->singles = 0;
    for (int i = 0; i < a->nfaces; i++)
        a->faces[i].person = -1;
    int n = 0;
    for (int i = 0; i < a->lib.n; i++) {
        int f0, k = photo_faces(a, &a->lib.p[i], &f0);
        n += k;
    }
    a->regroup = false;
    a->grouped_ms = now_ms();
    int *idx = NULL, *grp = NULL;
    float (*pr)[FACEID_PRINT] = NULL;
    float *sc = NULL;
    if (!n)
        goto out;
    idx = malloc((size_t)n * sizeof(int));
    grp = malloc((size_t)n * sizeof(int));
    pr = malloc((size_t)n * sizeof(*pr));
    sc = malloc((size_t)n * sizeof(float));
    if (!idx || !grp || !pr || !sc)
        goto out;
    int m = 0;
    for (int i = 0; i < a->lib.n; i++) {
        int f0, k = photo_faces(a, &a->lib.p[i], &f0);
        for (int j = 0; j < k; j++) {
            idx[m] = f0 + j;
            memcpy(pr[m], a->faces[f0 + j].print, sizeof(pr[0]));
            sc[m] = a->faces[f0 + j].score;
            m++;
        }
    }
    int ng = pf_group((const float (*)[FACEID_PRINT])pr, sc, m, grp);
    struct person *g = calloc((size_t)(ng ? ng : 1), sizeof(*g));
    if (!g)
        goto out;
    for (int i = 0; i < m; i++) {
        struct person *p = &g[grp[i]];
        int *nf = realloc(p->faces, (size_t)(p->n + 1) * sizeof(int));
        if (!nf)
            continue;
        p->faces = nf;
        p->faces[p->n++] = idx[i];
        for (int d = 0; d < FACEID_PRINT; d++)
            p->mid[d] += pr[i][d];
    }
    const struct cctv_people *cam = pf_camera_people();
    for (int k = 0; k < ng; k++) {
        struct person *p = &g[k];
        normalise(p->mid);
        float best = PF_SAME;
        for (int j = 0; j < a->nnames; j++) {
            float s = dot(p->mid, a->names[j].print);
            if (s >= best) {
                best = s;
                snprintf(p->name, sizeof(p->name), "%s", a->names[j].name);
            }
        }
        if (!p->name[0] && cam && cam->n) {                             /* the cameras' people: the name most of its faces say */
            int votes[CCTV_PEOPLE_MAX] = { 0 }, top = -1;
            for (int j = 0; j < p->n; j++) {
                int w = cctv_people_who(cam, a->faces[p->faces[j]].print);
                if (w >= 0 && w < CCTV_PEOPLE_MAX && ++votes[w] > (top >= 0 ? votes[top] : 0))
                    top = w;
            }
            if (top >= 0 && votes[top] * 2 >= p->n) {
                snprintf(p->name, sizeof(p->name), "%s", cam->who[top].name);
                p->cam = true;
            }
        }
    }
    /* one person a name */
    for (int k = 0; k < ng; k++) {
        if (!g[k].name[0] || !g[k].n)
            continue;
        for (int j = k + 1; j < ng; j++)
            if (g[j].n && !strcmp(g[j].name, g[k].name)) {
                int *nf = realloc(g[k].faces, (size_t)(g[k].n + g[j].n) * sizeof(int));
                if (!nf)
                    continue;
                g[k].faces = nf;
                memcpy(g[k].faces + g[k].n, g[j].faces, (size_t)g[j].n * sizeof(int));
                g[k].n += g[j].n;
                g[k].cam = g[k].cam && g[j].cam;
                for (int d = 0; d < FACEID_PRINT; d++)
                    g[k].mid[d] += g[j].mid[d];
                normalise(g[k].mid);
                free(g[j].faces);
                g[j].faces = NULL;
                g[j].n = 0;
            }
    }
    int np = 0;
    for (int k = 0; k < ng; k++) {
        if (!g[k].n)
            continue;
        if (g[k].n < 2 && !g[k].name[0]) {
            a->singles++;
            free(g[k].faces);
            continue;
        }
        g[np++] = g[k];
    }
    qsort(g, (size_t)np, sizeof(*g), cmp_people);
    for (int k = 0; k < np; k++) {
        struct person *p = &g[k];
        p->cover = p->faces[0];
        int last_seen = -1;
        for (int j = 0; j < p->n; j++) {
            struct face *f = &a->faces[p->faces[j]];
            f->person = k;
            float sz = f->w * f->h * f->score, best = a->faces[p->cover].w * a->faces[p->cover].h * a->faces[p->cover].score;
            if (sz > best)
                p->cover = p->faces[j];
            if (f->seen != last_seen)                                   /* (the faces of a picture come together) */
                p->nphotos++;
            last_seen = f->seen;
        }
    }
    a->people = g;
    a->npeople = np;
out:
    free(idx);
    free(grp);
    free(pr);
    free(sc);
    if (a->person >= 0) {                                               /* the person opened stays opened */
        int found = -1;
        for (int k = 0; k < a->npeople && found < 0; k++) {
            if (opened[0] && !strcmp(a->people[k].name, opened))
                found = k;
            for (int j = 0; j < a->people[k].n && found < 0 && !opened[0]; j++)
                if (a->people[k].faces[j] == opened_face)
                    found = k;
        }
        a->person = found;
    }
    view_rows(a);
}

/* the photos not looked at yet, the newest first, to the faces' thread */
static void faces_want(struct app *a)
{
    if (!a->faces_on)
        return;
    char **paths = malloc((size_t)(a->lib.n + 1) * sizeof(char *));
    int64_t *mt = malloc((size_t)(a->lib.n + 1) * sizeof(int64_t)), *sz = malloc((size_t)(a->lib.n + 1) * sizeof(int64_t));
    int n = 0;
    for (int i = 0; paths && mt && sz && i < a->lib.n; i++)
        if (a->lib.p[i].seen < 0) {
            paths[n] = a->lib.p[i].path;
            mt[n] = a->lib.p[i].mtime;
            sz[n] = a->lib.p[i].size;
            n++;
        }
    if (paths && mt && sz)
        pf_want(paths, mt, sz, n);
    free(paths);
    free(mt);
    free(sz);
}

/* what the thread found: true when something changed */
static bool faces_take(struct app *a)
{
    if (!a->faces_on)
        return false;
    int n = 0;
    struct pf_result *r = pf_take(&n);
    for (int i = 0; i < n; i++) {
        seen_add(a, &r[i]);
        pf_result_free(&r[i]);
    }
    free(r);
    if (n) {
        attach(a);
        a->regroup = true;
    }
    int64_t now = now_ms();
    if (a->regroup && (pf_left() == 0 || now - a->grouped_ms > 4000)) {
        people_build(a);
        return true;
    }
    return n > 0;
}

/* ================================================================ walking the folders ================================================================ */

static void scan_push(struct scan *s, const char *dir)
{
    if (s->nd == s->cap) {
        int cap = s->cap ? s->cap * 2 : 64;
        char **d = realloc(s->dirs, (size_t)cap * sizeof(char *));
        if (!d)
            return;
        s->dirs = d;
        s->cap = cap;
    }
    s->dirs[s->nd++] = strdup(dir);
}

static void cache_from_lib(struct app *a)
{
    if (a->cache)
        return;
    a->cache = malloc((size_t)(a->lib.n ? a->lib.n : 1) * sizeof(struct photo));
    if (!a->cache)
        return;
    for (int i = 0; i < a->lib.n; i++)
        a->cache[i] = photo_copy(&a->lib.p[i]);
    a->ncache = a->lib.n;
    qsort(a->cache, (size_t)a->ncache, sizeof(struct photo), cmp_photo_path);
}

static void scan_start(struct app *a)
{
    struct scan *s = &a->scan;
    cache_from_lib(a);
    for (int i = 0; i < s->nd; i++)
        free(s->dirs[i]);
    s->nd = 0;
    lib_clear(&s->lib);
    s->files = s->read = 0;
    for (int i = a->nfolders - 1; i >= 0; i--)
        scan_push(s, a->folders[i]);
    s->on = true;
    s->started_ms = s->shown_ms = now_ms();
    a->win.redraw = true;
}

static void lib_replace(struct app *a, struct library l)
{
    char album_dir[PATH_MAX] = "";
    if (a->album >= 0 && a->album < a->lib.nal)
        snprintf(album_dir, sizeof(album_dir), "%s", a->lib.al[a->album].dir);
    char viewing[PATH_MAX] = "";
    if (a->vk >= 0 && a->vk < a->nrows && (a->view != V_ALBUMS || a->album >= 0) && (a->view != V_PEOPLE || a->person >= 0))
        snprintf(viewing, sizeof(viewing), "%s", a->lib.p[a->rows[a->vk]].path);
    lib_clear(&a->lib);
    a->lib = l;
    lib_group(&a->lib);
    attach(a);
    a->album = -1;
    for (int i = 0; album_dir[0] && i < a->lib.nal; i++)
        if (!strcmp(a->lib.al[i].dir, album_dir))
            a->album = i;
    free(a->place);                                                     /* (its photos' numbers are no more) */
    a->place = NULL;
    a->nplace = 0;
    people_build(a);                                                    /* (calls view_rows) */
    a->vk = -1;
    for (int k = 0; viewing[0] && k < a->nrows; k++)
        if (!strcmp(a->lib.p[a->rows[k]].path, viewing))
            a->vk = k;
}

static void scan_done(struct app *a)
{
    struct scan *s = &a->scan;
    s->on = false;
    struct library l = s->lib;
    memset(&s->lib, 0, sizeof(s->lib));
    lib_replace(a, l);
    cache_save(&a->lib);
    for (int i = 0; i < a->ncache; i++)
        photo_free(&a->cache[i]);
    free(a->cache);
    a->cache = NULL;
    a->ncache = 0;
    faces_want(a);
    a->win.redraw = true;
}

static void scan_file(struct app *a, const char *path, const struct stat *st)
{
    struct scan *s = &a->scan;
    s->files++;
    const struct photo *c = cache_find(a, path);
    struct photo *n = lib_add(&s->lib);
    if (!n)
        return;
    if (c && c->mtime == (int64_t)st->st_mtime && c->size == (int64_t)st->st_size) {
        *n = photo_copy(c);
        return;
    }
    s->read++;
    read_photo(path, st, n);
}

static bool scan_step(struct app *a)
{
    struct scan *s = &a->scan;
    if (!s->on)
        return false;
    int64_t t0 = now_ms();
    while (s->nd && now_ms() - t0 < SCAN_MS) {
        char *dir = s->dirs[--s->nd];
        DIR *d = opendir(dir);
        if (d) {
            struct dirent *e;
            char **sub = NULL;
            int nsub = 0;
            while ((e = readdir(d))) {
                if (e->d_name[0] == '.')
                    continue;
                char p[PATH_MAX];
                if (snprintf(p, sizeof(p), "%s/%s", dir, e->d_name) >= (int)sizeof(p))
                    continue;
                struct stat st;
                if (stat(p, &st) != 0)
                    continue;
                if (S_ISDIR(st.st_mode)) {
                    char **ns = realloc(sub, (size_t)(nsub + 1) * sizeof(char *));
                    if (ns) {
                        sub = ns;
                        sub[nsub++] = strdup(p);
                    }
                } else if (S_ISREG(st.st_mode) && st.st_size > 0 && picture_name(e->d_name)) {
                    scan_file(a, p, &st);
                }
            }
            closedir(d);
            for (int i = nsub - 1; i >= 0; i--) {
                if (s->nd < 100000)
                    scan_push(s, sub[i]);
                free(sub[i]);
            }
            free(sub);
        }
        free(dir);
    }
    if (!s->nd) {
        scan_done(a);
        return true;
    }
    if (!a->lib.n && s->lib.n && now_ms() - s->started_ms > 1000) {     /* the first time: what was found so far shows already */
        s->started_ms = now_ms();
        struct library part = { 0 };
        for (int i = 0; i < s->lib.n; i++) {
            struct photo *n = lib_add(&part);
            if (!n)
                break;
            *n = photo_copy(&s->lib.p[i]);
        }
        lib_replace(a, part);
    }
    if (now_ms() - s->shown_ms > 300) {
        s->shown_ms = now_ms();
        a->win.redraw = true;
    }
    return true;
}

/* ================================================================ what is shown ================================================================ */

static bool photo_grid(const struct app *a)
{
    switch (a->view) {
    case V_PHOTOS: case V_FAVS: return true;
    case V_ALBUMS: return a->album >= 0;
    case V_PEOPLE: return a->person >= 0;
    case V_PLACES: return a->nplace > 0;
    default: return false;
    }
}

static bool map_view(const struct app *a) { return a->view == V_PLACES && !a->nplace; }

static void day_text(int64_t when, char *out, size_t n)
{
    time_t t = (time_t)when;
    struct tm tm;
    gmtime_r(&t, &tm);
    int64_t today = civil_of_time(time(NULL)) / 86400, day = when >= 0 ? when / 86400 : (when - 86399) / 86400;
    if (day == today)
        snprintf(out, n, tr("Today"));
    else if (day == today - 1)
        snprintf(out, n, tr("Yesterday"));
    else
        strftime(out, n, "%A, %-d %B %Y", &tm);
}

static bool word_in(const char *hay, const char *w, size_t wl)
{
    for (const char *p = hay; *p; p++)
        if (!strncasecmp(p, w, wl))
            return true;
    return false;
}

/* every word of the search is in the name, the folder, the camera, the date or a name of the people in it */
static bool photo_match(const struct app *a, const struct photo *p, const char *f)
{
    if (!f[0])
        return true;
    char date[120];
    time_t t = (time_t)p->when;
    struct tm tm;
    gmtime_r(&t, &tm);
    strftime(date, sizeof(date), "%Y-%m-%d %B %A", &tm);
    int f0 = 0, nf = photo_faces(a, p, &f0);
    for (const char *w = f; *w;) {
        while (*w == ' ')
            w++;
        size_t wl = strcspn(w, " ");
        if (!wl)
            break;
        bool hit = word_in(p->path, w, wl) || word_in(p->camera, w, wl) || word_in(date, w, wl);
        for (int i = 0; i < nf && !hit; i++) {
            int pe = a->faces[f0 + i].person;
            hit = pe >= 0 && word_in(a->people[pe].name, w, wl);
        }
        if (!hit)
            return false;
        w += wl;
    }
    return true;
}

static void rows_push(struct app *a, int v)
{
    if (a->nrows == a->rows_cap) {
        int cap = a->rows_cap ? a->rows_cap * 2 : 256;
        int *n = realloc(a->rows, (size_t)cap * sizeof(int));
        if (!n)
            return;
        a->rows = n;
        a->rows_cap = cap;
    }
    a->rows[a->nrows++] = v;
}

static int cmp_int(const void *x, const void *y) { return *(const int *)x - *(const int *)y; }

static void view_rows(struct app *a)
{
    a->nrows = 0;
    a->sec_cols = -1;                                                   /* (the days are laid out again) */
    const char *f = a->filter;
    switch (a->view) {
    case V_PHOTOS:
        for (int i = 0; i < a->lib.n; i++)
            if (photo_match(a, &a->lib.p[i], f))
                rows_push(a, i);
        break;
    case V_FAVS:
        for (int i = 0; i < a->lib.n; i++)
            if (a->lib.p[i].fav && photo_match(a, &a->lib.p[i], f))
                rows_push(a, i);
        break;
    case V_ALBUMS:
        if (a->album >= 0 && a->album < a->lib.nal) {
            const struct album *al = &a->lib.al[a->album];
            for (int j = 0; j < al->n; j++)
                if (photo_match(a, &a->lib.p[al->photos[j]], f))
                    rows_push(a, al->photos[j]);
        } else {
            a->album = -1;
            for (int i = 0; i < a->lib.nal; i++)
                if (!f[0] || strcasestr(a->lib.al[i].dir, f))
                    rows_push(a, i);
        }
        break;
    case V_PEOPLE:
        if (a->person >= 0 && a->person < a->npeople) {
            const struct person *p = &a->people[a->person];
            for (int i = 0; i < a->lib.n; i++) {                        /* (in the library's order: newest first) */
                int f0, n = photo_faces(a, &a->lib.p[i], &f0);
                for (int j = 0; j < n; j++)
                    if (a->faces[f0 + j].person == a->person) {
                        rows_push(a, i);
                        break;
                    }
            }
            (void)p;
        } else {
            a->person = -1;
            for (int i = 0; i < a->npeople; i++)
                if (!f[0] || strcasestr(a->people[i].name, f))
                    rows_push(a, i);
        }
        break;
    case V_PLACES:
        if (a->nplace) {
            int *tmp = malloc((size_t)a->nplace * sizeof(int));
            if (tmp) {
                memcpy(tmp, a->place, (size_t)a->nplace * sizeof(int));
                qsort(tmp, (size_t)a->nplace, sizeof(int), cmp_int);    /* (the library's order: newest first) */
                for (int i = 0; i < a->nplace; i++)
                    rows_push(a, tmp[i]);
                free(tmp);
            }
        }
        break;
    default: break;
    }
    if (a->sel >= a->nrows)
        a->sel = a->nrows - 1;
    a->win.redraw = true;
}

static void set_view(struct app *a, enum view v)
{
    if (a->view != v) {
        a->scroll = 0;
        a->sel = -1;
    }
    a->view = v;
    a->vk = -1;
    view_rows(a);
}

/* ================================================================ geometry ================================================================ */

static int cx0(void) { return WLRAIL_W + PAD; }

/* the head above an album / a person / a place opened */
static int open_head_h(const struct app *a)
{
    if (a->view == V_PEOPLE && a->person >= 0)
        return 112;
    if ((a->view == V_ALBUMS && a->album >= 0) || (a->view == V_PLACES && a->nplace))
        return 64;
    return 0;
}

static void body_rect(const struct app *a, int *x, int *y, int *w, int *h)
{
    *x = cx0();
    *y = HEAD_H + 8 + open_head_h(a);
    *w = a->win.bw - *x - PAD;
    *h = a->win.bh - *y;
    if (map_view(a)) {                                                  /* the map goes to the window's edges */
        *x = WLRAIL_W;
        *y = HEAD_H + 4;
        *w = a->win.bw - *x;
        *h = a->win.bh - *y;
    }
}

/* the days of a photo grid: laid out again when the width changes */
static void layout_days(struct app *a)
{
    int x, y, w, h;
    body_rect(a, &x, &y, &w, &h);
    int avail = w - wlsbar_w() - 6;
    int cols = LM_MAX(1, (avail + GAP) / (TILE + GAP));
    if (cols == a->sec_cols && avail == a->sec_w)
        return;
    a->sec_cols = cols;
    a->sec_w = avail;
    a->sec_ts = LM_MAX(40, (avail - (cols - 1) * GAP) / cols);
    a->nsec = 0;
    int yy = 0;
    for (int k = 0; k < a->nrows;) {
        int64_t when = a->lib.p[a->rows[k]].when, day = when >= 0 ? when / 86400 : (when - 86399) / 86400;
        int j = k;
        while (j < a->nrows) {
            int64_t w2 = a->lib.p[a->rows[j]].when, d2 = w2 >= 0 ? w2 / 86400 : (w2 - 86399) / 86400;
            if (d2 != day)
                break;
            j++;
        }
        if (a->nsec == a->sec_cap) {
            int cap = a->sec_cap ? a->sec_cap * 2 : 64;
            struct section *n = realloc(a->sec, (size_t)cap * sizeof(*n));
            if (!n)
                break;
            a->sec = n;
            a->sec_cap = cap;
        }
        struct section *s = &a->sec[a->nsec++];
        s->first = k;
        s->n = j - k;
        s->y = yy;
        s->day = day;
        yy += DAY_H + (s->n + cols - 1) / cols * (a->sec_ts + GAP);
        k = j;
    }
    a->sec_h = yy;
}

static int sec_of(const struct app *a, int k)
{
    int lo = 0, hi = a->nsec - 1;
    while (lo < hi) {
        int mid = (lo + hi + 1) / 2;
        if (a->sec[mid].first <= k)
            lo = mid;
        else
            hi = mid - 1;
    }
    return lo;
}

/* a photo's square in the grid, from the grid's top (not scrolled) */
static void tile_pos(const struct app *a, int k, int *tx, int *ty)
{
    const struct section *s = &a->sec[sec_of(a, k)];
    int i = k - s->first;
    *tx = (i % a->sec_cols) * (a->sec_ts + GAP);
    *ty = s->y + DAY_H + (i / a->sec_cols) * (a->sec_ts + GAP);
}

static int grid_cols(const struct app *a, int tile_w)
{
    int x, y, w, h;
    body_rect(a, &x, &y, &w, &h);
    return LM_MAX(1, (w - wlsbar_w()) / tile_w);
}

#define ATILE_W (ATILE + 22)
#define ATILE_H (ATILE + 58)
#define PTILE_W (PTILE + 34)
#define PTILE_H (PTILE + 56)

static int content_h(struct app *a)
{
    if (photo_grid(a)) {
        layout_days(a);
        return a->sec_h;
    }
    if (a->view == V_ALBUMS)
        return (a->nrows + grid_cols(a, ATILE_W) - 1) / grid_cols(a, ATILE_W) * ATILE_H;
    if (a->view == V_PEOPLE)
        return (a->nrows + grid_cols(a, PTILE_W) - 1) / grid_cols(a, PTILE_W) * PTILE_H + 40;
    return 0;
}

static void clamp_scroll(struct app *a)
{
    int x, y, w, h;
    body_rect(a, &x, &y, &w, &h);
    a->scroll_max = LM_MAX(0, content_h(a) - h + 12);
    a->scroll = LM_CLAMP(a->scroll, 0, a->scroll_max);
}

/* the row (photo, album or person) under a point, -1 none */
static int row_at(struct app *a, double px, double py)
{
    int x, y, w, h;
    body_rect(a, &x, &y, &w, &h);
    if (px < x || px >= x + w - wlsbar_w() || py < y || py >= y + h || map_view(a))
        return -1;
    double gx = px - x, gy = py - y + a->scroll;
    if (photo_grid(a)) {
        layout_days(a);
        if (!a->nsec)
            return -1;
        int lo = 0, hi = a->nsec - 1;
        while (lo < hi) {
            int mid = (lo + hi + 1) / 2;
            if (a->sec[mid].y <= gy)
                lo = mid;
            else
                hi = mid - 1;
        }
        const struct section *s = &a->sec[lo];
        double in = gy - s->y - DAY_H;
        if (in < 0)
            return -1;
        int col = (int)(gx / (a->sec_ts + GAP)), row = (int)(in / (a->sec_ts + GAP));
        if (col >= a->sec_cols || gx - col * (a->sec_ts + GAP) >= a->sec_ts || in - row * (a->sec_ts + GAP) >= a->sec_ts)
            return -1;
        int i = row * a->sec_cols + col;
        return i < s->n ? s->first + i : -1;
    }
    int tw = a->view == V_ALBUMS ? ATILE_W : PTILE_W, th = a->view == V_ALBUMS ? ATILE_H : PTILE_H, cols = grid_cols(a, tw);
    int col = (int)gx / tw, row = (int)gy / th;
    if (col >= cols)
        return -1;
    int k = row * cols + col;
    return k >= 0 && k < a->nrows ? k : -1;
}

static void show_row(struct app *a, int k)
{
    int x, y, w, h;
    body_rect(a, &x, &y, &w, &h);
    int top, bottom;
    if (photo_grid(a)) {
        layout_days(a);
        int tx, ty;
        tile_pos(a, k, &tx, &ty);
        top = ty - (k - a->sec[sec_of(a, k)].first < a->sec_cols ? DAY_H : 0);
        bottom = ty + a->sec_ts + GAP;
    } else {
        int tw = a->view == V_ALBUMS ? ATILE_W : PTILE_W, th = a->view == V_ALBUMS ? ATILE_H : PTILE_H;
        top = k / grid_cols(a, tw) * th;
        bottom = top + th;
    }
    if (top < a->scroll)
        a->scroll = top;
    else if (bottom > a->scroll + h)
        a->scroll = bottom - h;
    clamp_scroll(a);
}

/* ---- the viewer ---- */

struct vgeom {
    int x0, ix, iy, iw, ih;             /* the picture's area */
    int back_x, fav_x, info_x, slide_x, open_x, by;     /* the bar's buttons (centres) */
};

static void viewer_geom(const struct app *a, struct vgeom *g)
{
    g->x0 = WLRAIL_W;
    g->ix = g->x0;
    g->iy = TB_H;
    g->iw = a->win.bw - g->x0 - (a->info ? INFO_W : 0);
    g->ih = a->win.bh - TB_H;
    int r = a->win.bw - (a->info ? INFO_W : 0);
    g->by = TB_H / 2;
    g->back_x = g->x0 + 30;
    g->open_x = r - 30;
    g->info_x = r - 74;
    g->fav_x = r - 118;
    g->slide_x = r - 162;
}

static const struct photo *viewing(const struct app *a)
{
    return a->vk >= 0 && a->vk < a->nrows && photo_grid(a) ? &a->lib.p[a->rows[a->vk]] : NULL;
}

static double pfac(const struct app *a) { return a->win.bw > 0 ? (double)a->win.pw / a->win.bw : 1.0; }

/* where the picture (iw x ih logical when not zoomed) lies */
static void picture_rect(const struct app *a, const struct vgeom *g, int pw, int ph, double *x, double *y, double *w, double *h)
{
    double k = LM_MIN((double)g->iw / pw, (double)g->ih / ph);
    if (k > 1 && a->zoom <= 1.0)
        k = LM_MIN(k, 1.0 * pfac(a) > 0 ? k : 1);                     /* (a small picture is fitted too) */
    *w = pw * k * a->zoom;
    *h = ph * k * a->zoom;
    *x = g->ix + (g->iw - *w) / 2 + a->pan_x;
    *y = g->iy + (g->ih - *h) / 2 + a->pan_y;
}

/* ================================================================ painting ================================================================ */

static void text_right(struct wlwin *w, int right, int y, const char *s, uint32_t c)
{
    wlwin_text(w, right - lm_font_text_width(s), y, s, 1, c, 0);
}

static void paint_head(struct app *a, const char *title, const char *sub)
{
    struct wlwin *w = &a->win;
    int x = cx0(), W = w->bw;
    wlwin_fill(w, WLRAIL_W, 0, W - WLRAIL_W, HEAD_H + (map_view(a) ? 4 : 8), lm_theme.background);
    wlwin_text_sized(w, x, 14, title, 1.35, true, lm_theme.text_bright, W - x - 320);
    int tw = wlwin_text_sized_w(w, title, 1.35, true);
    if (sub && *sub)
        wlwin_text(w, x + tw + 14, 20, sub, 1, lm_theme.text_dim, W - x - 640 - tw > 80 ? W - x - 640 - tw : 80);
    int fw = 260, fx = W - PAD - fw, fy = 12;
    bool on = a->search_focus;
    wlwin_round_fill(w, fx - 1, fy - 1, fw + 2, 30, 15, on ? lm_theme.accent : lm_theme.border);
    wlwin_round_fill(w, fx, fy, fw, 28, 14, lm_theme.field);
    wlwin_round_fill(w, fx + 11, fy + 7, 11, 11, 6, lm_theme.text_dim);
    wlwin_round_fill(w, fx + 13, fy + 9, 7, 7, 4, lm_theme.field);
    wlrail_line(w, fx + 20, fy + 16, fx + 24, fy + 20, 2, lm_theme.text_dim);
    if (on)
        wltext_paint(w, fx + 32, fy + 6, fw - 44, a->filter, true, lm_theme.text, lm_theme.button_hover, lm_theme.accent);
    else
        wlwin_text(w, fx + 32, fy + 6, a->filter[0] ? a->filter : tr("Search"), 1, a->filter[0] ? lm_theme.text : lm_theme.text_dim, fw - 44);
    char s[120] = "";
    int left = a->faces_on ? pf_left() : 0;
    if (a->scan.on)
        snprintf(s, sizeof(s), tr("Reading the folders: %d"), a->scan.files);
    else if (left > 0)
        snprintf(s, sizeof(s), tr("Looking for faces: %d to go"), left);
    if (s[0])
        text_right(w, fx - 14, fy + 6, s, lm_theme.text_dim);
}

static void paint_sbar(struct app *a)
{
    int x, y, w, h;
    body_rect(a, &x, &y, &w, &h);
    struct wlsbar sb = { x + w - wlsbar_w(), y, wlsbar_w(), h, content_h(a), h, a->scroll };
    wlsbar_paint(&a->win, &sb, a->sb_grab >= 0 || (a->has_pointer && wlsbar_has(&sb, a->px, a->py)));
}

static void no_picture(struct wlwin *w, int x, int y, int ww, int hh, bool failed)
{
    wlwin_fill(w, x, y, ww, hh, lm_mix_rgb(lm_theme.background, lm_theme.text, failed ? 0.14 : 0.07));
    if (failed) {
        int cx = x + ww / 2, cy = y + hh / 2;
        wlrail_line(w, cx - 8, cy - 8, cx + 8, cy + 8, 2, lm_theme.text_dim);
        wlrail_line(w, cx - 8, cy + 8, cx + 8, cy - 8, 2, lm_theme.text_dim);
    }
}

/* a photo's square: true when it is there */
static bool draw_square(struct app *a, const struct photo *p, int x, int y, int size)
{
    bool final, failed;
    const uint32_t *px = pt_get(p->path, p->mtime, p->size, &final, &failed);
    if (!px) {
        no_picture(&a->win, x, y, size, size, failed);
        return failed;
    }
    wlwin_blit(&a->win, x, y, size, size, px, PT_SIZE, PT_SIZE, PT_SIZE);
    return final;
}

static void ic_heart(struct wlwin *w, int cx, int cy, int r, uint32_t c)
{
    int lr = (r * 6 + 5) / 10, off = r - lr;                            /* two round lobes and a point under them */
    wlwin_round_fill(w, cx - off - lr, cy - r * 7 / 10 - lr / 2, 2 * lr, 2 * lr, lr, c);
    wlwin_round_fill(w, cx + off - lr, cy - r * 7 / 10 - lr / 2, 2 * lr, 2 * lr, lr, c);
    int top = cy - r * 7 / 10 + lr / 2, bottom = cy + r;
    for (int yy = top; yy <= bottom; yy++) {
        int half = (int)lround((double)r * (bottom - yy) / (bottom - top + 1));
        wlwin_fill(w, cx - half, yy, 2 * half + 1, 1, c);
    }
}

/* the outline: a heart, and a smaller one of the background in it */
static void ic_heart_line(struct wlwin *w, int cx, int cy, int r, uint32_t c, uint32_t bg)
{
    ic_heart(w, cx, cy, r, c);
    ic_heart(w, cx, cy - 1, r - 2, bg);
}

static void paint_photo_grid(struct app *a)
{
    struct wlwin *w = &a->win;
    int x, y, bw, bh;
    body_rect(a, &x, &y, &bw, &bh);
    layout_days(a);
    int ts = a->sec_ts;
    int64_t t0 = now_ms();
    (void)t0;
    for (int si = 0; si < a->nsec; si++) {
        const struct section *s = &a->sec[si];
        int sy = y + s->y - a->scroll, rows = (s->n + a->sec_cols - 1) / a->sec_cols, end = sy + DAY_H + rows * (ts + GAP);
        if (end <= y || sy >= y + bh)
            continue;
        char d[80], cnt[40];
        day_text(s->day * 86400, d, sizeof(d));
        wlwin_text_bold(w, x, sy + 16, d, 1, lm_theme.text_bright, bw - 120);
        snprintf(cnt, sizeof(cnt), "%d", s->n);
        wlwin_text(w, x + lm_font_text_width_bold(d) + 12, sy + 16, cnt, 1, lm_theme.text_dim, 0);
        for (int i = 0; i < s->n; i++) {
            int k = s->first + i;
            int tx = x + (i % a->sec_cols) * (ts + GAP), ty = sy + DAY_H + (i / a->sec_cols) * (ts + GAP);
            if (ty + ts <= y || ty >= y + bh)
                continue;
            const struct photo *p = &a->lib.p[a->rows[k]];
            draw_square(a, p, tx, ty, ts);
            bool hot = a->has_pointer && a->prompt == P_NONE && row_at(a, a->px, a->py) == k;
            if (hot)
                wlwin_shade(w, tx, ty, ts, ts, 0xffffff, 40);
            if (k == a->sel) {
                wlwin_fill(w, tx, ty, ts, 3, lm_theme.accent);
                wlwin_fill(w, tx, ty + ts - 3, ts, 3, lm_theme.accent);
                wlwin_fill(w, tx, ty, 3, ts, lm_theme.accent);
                wlwin_fill(w, tx + ts - 3, ty, 3, ts, lm_theme.accent);
            }
            if (p->fav) {
                wlwin_round_fill(w, tx + ts - 26, ty + 6, 20, 20, 10, 0x000000);
                ic_heart(w, tx + ts - 16, ty + 16, 6, 0xff5577);
            }
        }
    }
    if (!a->nrows) {
        const char *s = a->filter[0] ? tr("No photo matches the search.")
                        : a->view == V_FAVS ? tr("No favourites yet: a photo's heart (F in the viewer) puts it here.")
                        : a->scan.on       ? tr("Reading the folders...")
                                           : tr("No photos were found. Folders (L) says where to look.");
        wlwin_text(w, x, y + 20, s, 1, lm_theme.text_dim, bw);
    }
}

static void paint_albums(struct app *a)
{
    struct wlwin *w = &a->win;
    int x, y, bw, bh;
    body_rect(a, &x, &y, &bw, &bh);
    int cols = grid_cols(a, ATILE_W);
    for (int k = 0; k < a->nrows; k++) {
        int tx = x + (k % cols) * ATILE_W, ty = y + (k / cols) * ATILE_H - a->scroll;
        if (ty + ATILE_H <= y || ty >= y + bh)
            continue;
        const struct album *al = &a->lib.al[a->rows[k]];
        bool hot = a->has_pointer && a->prompt == P_NONE && row_at(a, a->px, a->py) == k;
        if (k == a->sel || hot)
            wlwin_round_fill(w, tx - 6, ty - 6, ATILE + 12, ATILE_H - 6, 10, k == a->sel ? lm_mix_rgb(lm_theme.background, lm_theme.accent, 0.25) : lm_theme.button_hover);
        if (al->n > 1)                                                  /* (a pile) */
            wlwin_round_fill(w, tx + 6, ty - 4, ATILE - 12, 8, 3, lm_mix_rgb(lm_theme.background, lm_theme.text, 0.25));
        draw_square(a, &a->lib.p[al->photos[0]], tx, ty, ATILE);
        wlwin_text_bold(w, tx, ty + ATILE + 6, al->name, 1, lm_theme.text_bright, ATILE);
        char s[120], y0[8], y1[8];
        time_t t0 = (time_t)al->oldest, t1 = (time_t)al->newest;
        struct tm m0, m1;
        gmtime_r(&t0, &m0);
        gmtime_r(&t1, &m1);
        strftime(y0, sizeof(y0), "%Y", &m0);
        strftime(y1, sizeof(y1), "%Y", &m1);
        if (strcmp(y0, y1))
            snprintf(s, sizeof(s), "%d  -  %s - %s", al->n, y0, y1);
        else
            snprintf(s, sizeof(s), "%d  -  %s", al->n, y1);
        wlwin_text(w, tx, ty + ATILE + 6 + LM_FONT_H + 3, s, 1, lm_theme.text_dim, ATILE);
    }
    if (!a->nrows)
        wlwin_text(w, x, y + 20, a->filter[0] ? tr("No folder matches the search.") : a->scan.on ? tr("Reading the folders...") : tr("No photos were found."), 1,
                   lm_theme.text_dim, bw);
}

/* a round picture of a person's face, d logical pixels wide */
static void draw_face(struct app *a, struct person *p, int x, int y, int d)
{
    struct wlwin *w = &a->win;
    if (!p->crop_state) {
        const struct face *f = &a->faces[p->cover];
        const struct seen *s = &a->seen[f->seen];
        char cp[PATH_MAX], err[80];
        pf_crop_path(s->path, s->mtime, s->size, f->i, cp, sizeof(cp));
        p->crop_state = lm_img_load(cp, &p->crop, err, sizeof(err)) == 0 && p->crop.w > 0 ? 1 : 2;
    }
    int D = LM_MAX(8, (int)lround(d * pfac(a)));
    if (p->crop_state == 1 && p->round_d != D) {
        free(p->round);
        p->round = NULL;
        p->round_d = 0;
        struct lm_image sq = { 0 };
        uint32_t *px = malloc((size_t)D * D * 4);
        if (px && pt_fit(&p->crop, D, D, &sq)) {
            double r = D / 2.0;
            for (int yy = 0; yy < D; yy++)
                for (int xx = 0; xx < D; xx++) {
                    double dx = xx + 0.5 - r, dy = yy + 0.5 - r, e = r - sqrt(dx * dx + dy * dy);
                    int al = e >= 1 ? 255 : e <= 0 ? 0 : (int)(e * 255);
                    uint32_t c = sq.px[(size_t)LM_MIN(yy, sq.h - 1) * sq.w + LM_MIN(xx, sq.w - 1)] & 0xffffff;
                    px[yy * D + xx] = (uint32_t)al << 24 | c;
                }
            p->round = px;
            p->round_d = D;
            px = NULL;
        }
        free(px);
        lm_img_free(&sq);
    }
    if (p->round)
        wlwin_blit_px_over(w, x, y, p->round, D, D, D);
    else
        wlwin_round_fill(w, x, y, d, d, d / 2, lm_mix_rgb(lm_theme.background, lm_theme.text, 0.12));
}

static void paint_people(struct app *a)
{
    struct wlwin *w = &a->win;
    int x, y, bw, bh;
    body_rect(a, &x, &y, &bw, &bh);
    int cols = grid_cols(a, PTILE_W);
    for (int k = 0; k < a->nrows; k++) {
        int tx = x + (k % cols) * PTILE_W, ty = y + (k / cols) * PTILE_H - a->scroll;
        if (ty + PTILE_H <= y || ty >= y + bh)
            continue;
        struct person *p = &a->people[a->rows[k]];
        bool hot = a->has_pointer && a->prompt == P_NONE && row_at(a, a->px, a->py) == k;
        if (k == a->sel || hot)
            wlwin_round_fill(w, tx - 4, ty - 6, PTILE + 24, PTILE_H - 8, 12, k == a->sel ? lm_mix_rgb(lm_theme.background, lm_theme.accent, 0.25) : lm_theme.button_hover);
        draw_face(a, p, tx + 6, ty, PTILE);
        const char *name = p->name[0] ? p->name : tr("Add a name");
        int nw = LM_MIN(lm_font_text_width_bold(name), PTILE + 20);
        wlwin_text_bold(w, tx + 6 + PTILE / 2 - nw / 2, ty + PTILE + 6, name, 1, p->name[0] ? lm_theme.text_bright : lm_theme.text_dim, PTILE + 20);
        char s[60];
        snprintf(s, sizeof(s), p->nphotos == 1 ? "1 photo" : "%d photos", p->nphotos);
        int sw = lm_font_text_width(s);
        wlwin_text(w, tx + 6 + PTILE / 2 - sw / 2, ty + PTILE + 8 + LM_FONT_H, s, 1, lm_theme.text_dim, 0);
    }
    int rows = (a->nrows + cols - 1) / cols;
    int ny = y + rows * PTILE_H - a->scroll + 8;
    char note[300] = "";
    char err[200];
    if (!a->faces_on)
        snprintf(note, sizeof(note), tr("Looking for faces is turned off."));
    else if (!pf_installed())
        snprintf(note, sizeof(note), tr("Faces need the two model files of the cameras' face recognition in ~/.local/share/mellagui/models/ (see Help, F1)."));
    else if (pf_failed(err, sizeof(err)))
        snprintf(note, sizeof(note), tr("The face models could not be read: %.200s"), err);
    else if (!a->npeople && pf_left() > 0)
        snprintf(note, sizeof(note), tr("Looking for faces in the photos... (%d to go)"), pf_left());
    else if (!a->npeople)
        snprintf(note, sizeof(note), tr("Nobody was found twice in the photos yet."));
    else if (a->singles)
        snprintf(note, sizeof(note), a->singles == 1 ? tr("And one face that was seen only once.") : tr("And %d faces that were seen only once."), a->singles);
    if (note[0] && ny < y + bh)
        wlwin_text(w, x, LM_MAX(ny, y + 10), note, 1, lm_theme.text_dim, bw - 20);
}

/* ---- the map ---- */

static void map_fit(struct app *a)
{
    double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
    int n = 0;
    for (int i = 0; i < a->lib.n; i++) {
        const struct photo *p = &a->lib.p[i];
        if (!p->gps)
            continue;
        double x = osm_px(p->lon, 0), y = osm_py(p->lat, 0);
        x0 = LM_MIN(x0, x);
        y0 = LM_MIN(y0, y);
        x1 = LM_MAX(x1, x);
        y1 = LM_MAX(y1, y);
        n++;
    }
    int bx, by, bw, bh;
    body_rect(a, &bx, &by, &bw, &bh);
    if (!n) {                                                           /* nothing yet: Europe */
        a->mz = 4;
        a->mcx = osm_px(15, 4);
        a->mcy = osm_py(54, 4);
        return;
    }
    int z = 2;
    while (z < 16 && (x1 - x0) * (1 << (z + 1)) < bw * 0.7 && (y1 - y0) * (1 << (z + 1)) < bh * 0.7)
        z++;
    a->mz = z;
    a->mcx = (x0 + x1) / 2 * (1 << z);
    a->mcy = (y0 + y1) / 2 * (1 << z);
    a->map_fitted = true;
}

static void pins_free(struct app *a)
{
    for (int i = 0; i < a->npins; i++)
        free(a->pins[i].photos);
    free(a->pins);
    a->pins = NULL;
    a->npins = 0;
}

/* the photos with a place, grouped by where they fall on the screen */
static void pins_make(struct app *a)
{
    pins_free(a);
    int bx, by, bw, bh;
    body_rect(a, &bx, &by, &bw, &bh);
    double left = a->mcx - bw / 2.0, top = a->mcy - bh / 2.0;
    for (int i = 0; i < a->lib.n; i++) {
        const struct photo *p = &a->lib.p[i];
        if (!p->gps || !photo_match(a, p, a->filter))
            continue;
        double sx = bx + osm_px(p->lon, a->mz) - left, sy = by + osm_py(p->lat, a->mz) - top;
        if (sx < bx - PIN || sx > bx + bw + PIN || sy < by - PIN || sy > by + bh + PIN)
            continue;
        long cx = (long)floor((osm_px(p->lon, a->mz)) / PIN_CELL), cy = (long)floor((osm_py(p->lat, a->mz)) / PIN_CELL);
        struct pin *f = NULL;
        for (int k = 0; k < a->npins && !f; k++) {
            const struct photo *q = &a->lib.p[a->pins[k].photos[0]];
            if ((long)floor(osm_px(q->lon, a->mz) / PIN_CELL) == cx && (long)floor(osm_py(q->lat, a->mz) / PIN_CELL) == cy)
                f = &a->pins[k];
        }
        if (!f) {
            struct pin *n = realloc(a->pins, (size_t)(a->npins + 1) * sizeof(*n));
            if (!n)
                break;
            a->pins = n;
            f = &a->pins[a->npins++];
            memset(f, 0, sizeof(*f));
        }
        int *np = realloc(f->photos, (size_t)(f->n + 1) * sizeof(int));
        if (!np)
            continue;
        f->photos = np;
        f->photos[f->n] = i;
        f->sx = (f->sx * f->n + sx) / (f->n + 1);
        f->sy = (f->sy * f->n + sy) / (f->n + 1);
        f->n++;
    }
}

static int pin_at(const struct app *a, double px, double py)
{
    for (int k = a->npins - 1; k >= 0; k--)
        if (fabs(px - a->pins[k].sx) <= PIN / 2 + 2 && fabs(py - (a->pins[k].sy - PIN / 2 - 6)) <= PIN / 2 + 2)
            return k;
    return -1;
}

/* the zoom buttons at the map's bottom right */
static void zoom_buttons(const struct app *a, int *x, int *yin, int *yout)
{
    int bx, by, bw, bh;
    body_rect(a, &bx, &by, &bw, &bh);
    *x = bx + bw - 34;
    *yout = by + bh - 52;
    *yin = *yout - 40;
}

static void paint_map(struct app *a)
{
    struct wlwin *w = &a->win;
    if (!a->map_fitted)
        map_fit(a);
    int bx, by, bw, bh;
    body_rect(a, &bx, &by, &bw, &bh);
    osm_frame();
    double left = a->mcx - bw / 2.0, top = a->mcy - bh / 2.0;
    int n = 1 << a->mz;
    uint32_t land = lm_mix_rgb(0xe8e4dc, lm_theme.background, 0.25), line = lm_mix_rgb(land, 0x000000, 0.08);
    for (int ty = (int)floor(top / OSM_TILE); ty * OSM_TILE < top + bh; ty++)
        for (int tx = (int)floor(left / OSM_TILE); tx * OSM_TILE < left + bw; tx++) {
            int sx = bx + (int)lround(tx * OSM_TILE - left), sy = by + (int)lround(ty * OSM_TILE - top);
            if (ty < 0 || ty >= n) {
                wlwin_fill(w, sx, sy, OSM_TILE, OSM_TILE, lm_mix_rgb(land, 0x6688aa, 0.3));
                continue;
            }
            const uint32_t *px = osm_enabled() ? osm_tile(a->mz, tx, ty) : NULL;
            if (px) {
                wlwin_blit(w, sx, sy, OSM_TILE, OSM_TILE, px, OSM_TILE, OSM_TILE, OSM_TILE);
            } else {
                wlwin_fill(w, sx, sy, OSM_TILE, OSM_TILE, land);
                wlwin_fill(w, sx, sy, OSM_TILE, 1, line);
                wlwin_fill(w, sx, sy, 1, OSM_TILE, line);
            }
        }
    pins_make(a);
    for (int k = 0; k < a->npins; k++) {
        const struct pin *p = &a->pins[k];
        int cx = (int)lround(p->sx), cy = (int)lround(p->sy) - PIN / 2 - 6;
        bool hot = a->has_pointer && a->prompt == P_NONE && pin_at(a, a->px, a->py) == k;
        int r = PIN / 2 + (hot ? 3 : 2);
        for (int yy = 0; yy < 8; yy++)                                  /* the point it stands on */
            wlwin_fill(w, cx - (8 - yy) / 2, cy + r - 2 + yy, 8 - yy, 1, 0xffffff);
        wlwin_round_fill(w, cx - r - 1, cy - r - 1, 2 * r + 2, 2 * r + 2, r + 1, 0x000000);
        wlwin_round_fill(w, cx - r, cy - r, 2 * r, 2 * r, r, 0xffffff);
        const struct photo *ph = &a->lib.p[p->photos[0]];
        bool final, failed;
        const uint32_t *px = pt_get(ph->path, ph->mtime, ph->size, &final, &failed);
        int d = PIN - 4, D = LM_MAX(8, (int)lround(d * pfac(a)));
        if (px) {
            uint32_t *round = malloc((size_t)D * D * 4);
            if (round) {
                double rr = D / 2.0;
                for (int yy = 0; yy < D; yy++)
                    for (int xx = 0; xx < D; xx++) {
                        double dx = xx + 0.5 - rr, dy = yy + 0.5 - rr, e = rr - sqrt(dx * dx + dy * dy);
                        int al = e >= 1 ? 255 : e <= 0 ? 0 : (int)(e * 255);
                        round[yy * D + xx] = (uint32_t)al << 24 | (px[(size_t)(yy * PT_SIZE / D) * PT_SIZE + (size_t)(xx * PT_SIZE / D)] & 0xffffff);
                    }
                wlwin_blit_px_over(w, cx - d / 2, cy - d / 2, round, D, D, D);
                free(round);
            }
        } else {
            wlwin_round_fill(w, cx - d / 2, cy - d / 2, d, d, d / 2, lm_mix_rgb(0xffffff, 0x000000, 0.2));
        }
        if (p->n > 1) {
            char s[16];
            snprintf(s, sizeof(s), "%d", p->n);
            int sw = lm_font_text_width(s) + 12;
            wlwin_round_fill(w, cx + r - sw + 8, cy - r - 4, sw, LM_FONT_H + 6, (LM_FONT_H + 6) / 2, lm_theme.accent);
            wlwin_text(w, cx + r - sw + 14, cy - r - 1, s, 1, lm_theme.on_colour, 0);
        }
    }
    int zx, zin, zout;
    zoom_buttons(a, &zx, &zin, &zout);
    for (int i = 0; i < 2; i++) {
        int yy = i ? zout : zin;
        bool hot = a->has_pointer && fabs(a->px - zx) <= 16 && fabs(a->py - yy) <= 16;
        wlwin_round_fill(w, zx - 17, yy - 17, 34, 34, 17, 0x000000);
        wlwin_round_fill(w, zx - 16, yy - 16, 32, 32, 16, hot ? lm_mix_rgb(0xffffff, lm_theme.accent, 0.3) : 0xffffff);
        wlwin_fill(w, zx - 7, yy - 1, 14, 3, 0x333333);
        if (!i)
            wlwin_fill(w, zx - 1, yy - 7, 3, 14, 0x333333);
    }
    const char *attr = osm_enabled() ? tr("(c) OpenStreetMap contributors") : tr("No map pictures ($MELLAGUI_PHOTOS_TILES=none)");
    int aw = lm_font_text_width(attr) + 12;
    wlwin_fill(w, bx + bw - aw, by + bh - LM_FONT_H - 6, aw, LM_FONT_H + 6, lm_mix_rgb(0xffffff, 0x000000, 0.05));
    wlwin_text(w, bx + bw - aw + 6, by + bh - LM_FONT_H - 3, attr, 1, 0x333333, 0);
    int ngps = 0;
    for (int i = 0; i < a->lib.n; i++)
        ngps += a->lib.p[i].gps;
    if (!ngps) {
        const char *s = a->scan.on ? tr("Reading the folders...") : tr("No photo says where it was taken (the place is in the EXIF of a phone's photos).");
        int sw = lm_font_text_width(s) + 28;
        wlwin_round_fill(w, bx + (bw - sw) / 2, by + 20, sw, LM_FONT_H + 14, (LM_FONT_H + 14) / 2, lm_theme.bar_deep);
        wlwin_text(w, bx + (bw - sw) / 2 + 14, by + 27, s, 1, lm_theme.bar_text_bright, 0);
    }
}

/* ---- the head of an album, a person or a place opened ---- */

static void open_button(const struct app *a, int *x, int *y, int *w, int *h)
{
    *w = 110;
    *h = 30;
    *x = cx0() + (a->view == V_PEOPLE ? 112 : 0);
    *y = HEAD_H + 8 + (a->view == V_PEOPLE ? 62 : 28);
    if (a->view == V_PLACES)
        *w = 140;
}

static void paint_open_head(struct app *a)
{
    struct wlwin *w = &a->win;
    int x = cx0(), y = HEAD_H + 8;
    int bx, by, bw, bh;
    open_button(a, &bx, &by, &bw, &bh);
    bool hot = a->has_pointer && a->px >= bx && a->px < bx + bw && a->py >= by && a->py < by + bh;
    const char *label = NULL;
    if (a->view == V_ALBUMS && a->album >= 0) {
        const struct album *al = &a->lib.al[a->album];
        wlwin_text(w, x, y + 4, al->dir, 1, lm_theme.text_dim, a->win.bw - x - PAD);
        label = NULL;
    } else if (a->view == V_PEOPLE && a->person >= 0) {
        struct person *p = &a->people[a->person];
        draw_face(a, p, x, y, 96);
        wlwin_text_sized(w, x + 112, y + 6, p->name[0] ? p->name : tr("Somebody"), 1.35, true, p->name[0] ? lm_theme.text_bright : lm_theme.text_dim, 400);
        char s[120];
        {
            int k = snprintf(s, sizeof(s), trn("%d photo", "%d photos", p->nphotos), p->nphotos);
            snprintf(s + k, sizeof(s) - (size_t)k, "%s", p->cam ? tr("  -  the name comes from the cameras' people") : "");
        }
        wlwin_text(w, x + 112, y + 38, s, 1, lm_theme.text_dim, 500);
        label = p->name[0] ? tr("Rename...") : tr("Name...");
    } else if (a->view == V_PLACES && a->nplace) {
        label = tr("Back to the map");
    }
    if (label) {
        wlwin_drop(w, bx, by, bw, bh, bh / 2, hot ? lm_theme.btn_blue_lit : lm_theme.btn_blue);
        int lw = lm_font_text_width(label);
        wlwin_text(w, bx + (bw - lw) / 2, by + (bh - LM_FONT_H) / 2, label, 1, lm_theme.on_colour, 0);
    }
}

/* ---- the viewer ---- */

static void ic_back(struct wlwin *w, int cx, int cy, uint32_t c)
{
    wlrail_line(w, cx - 7, cy, cx + 7, cy, 2, c);
    wlrail_line(w, cx - 7, cy, cx - 1, cy - 6, 2, c);
    wlrail_line(w, cx - 7, cy, cx - 1, cy + 6, 2, c);
}

static void ic_info(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 9, cy - 9, 18, 18, 9, c);
    wlwin_round_fill(w, cx - 7, cy - 7, 14, 14, 7, bg);
    wlwin_fill(w, cx - 1, cy - 1, 2, 6, c);
    wlwin_fill(w, cx - 1, cy - 5, 2, 2, c);
}

static void ic_open(struct wlwin *w, int cx, int cy, uint32_t c)
{
    wlrail_box(w, cx - 7, cy - 5, 12, 12, c);
    wlrail_line(w, cx - 1, cy + 1, cx + 7, cy - 7, 2, c);
    wlrail_line(w, cx + 2, cy - 7, cx + 7, cy - 7, 2, c);
    wlrail_line(w, cx + 7, cy - 7, cx + 7, cy - 2, 2, c);
}

static void ic_play(struct wlwin *w, int cx, int cy, int r, uint32_t c)
{
    for (int yy = -r; yy <= r; yy++) {
        int len = (r - abs(yy)) * 3 / 2;
        wlwin_fill(w, cx - r / 2, cy + yy, len + 1, 1, c);
    }
}

static void read_exif_lines(struct app *a, const struct photo *p)
{
    if (a->exif_of == a->rows[a->vk])
        return;
    a->exif_of = a->rows[a->vk];
    a->nexif = 0;
    struct lm_exif x;
    if (lm_exif_read_file(p->path, &x))
        a->nexif = lm_exif_lines(&x, a->exif, 10);
}

/* the details' scroll bar, at the window's right edge (the panel's lines are 20 px from it) */
static void info_sbar(const struct app *a, struct wlsbar *sb)
{
    *sb = (struct wlsbar){ a->win.bw - wlsbar_w(), INFO_TOP, wlsbar_w(), a->win.bh - INFO_TOP, a->ih, a->win.bh - INFO_TOP, a->itop };
}

static void paint_viewer(struct app *a)
{
    struct wlwin *w = &a->win;
    const struct photo *p = viewing(a);
    if (!p)
        return;
    struct vgeom g;
    viewer_geom(a, &g);
    uint32_t bg = 0x0c0c0c, ink = 0xe8e8e8, dim = 0x9a9a9a;
    wlwin_fill(w, g.x0, 0, w->bw - g.x0, w->bh, bg);
    double pf = pfac(a);
    int maxw = (int)(g.iw * pf * 1.5), maxh = (int)(g.ih * pf * 1.5);
    bool failed;
    const struct lm_image *big = pt_big(p->path, p->mtime, p->size, maxw, maxh, false, &failed);
    for (int d = -1; d <= 1; d += 2)                                    /* the ones before and after are made ahead */
        if (a->vk + d >= 0 && a->vk + d < a->nrows) {
            const struct photo *q = &a->lib.p[a->rows[a->vk + d]];
            bool f2;
            if (big)
                pt_big(q->path, q->mtime, q->size, maxw, maxh, true, &f2);
        }
    double rx = 0, ry = 0, rw = 0, rh = 0;
    if (big) {
        picture_rect(a, &g, big->w, big->h, &rx, &ry, &rw, &rh);
        wlwin_blit(w, (int)lround(rx), (int)lround(ry), (int)lround(rw), (int)lround(rh), big->px, big->w, big->h, big->w);
    } else {
        bool final, f3;
        const uint32_t *sq = pt_get(p->path, p->mtime, p->size, &final, &f3);
        int s = LM_MIN(256, LM_MIN(g.iw, g.ih) - 40);
        if (sq && s > 20) {
            wlwin_blit(w, g.ix + (g.iw - s) / 2, g.iy + (g.ih - s) / 2, s, s, sq, PT_SIZE, PT_SIZE, PT_SIZE);
            wlwin_shade(w, g.ix + (g.iw - s) / 2, g.iy + (g.ih - s) / 2, s, s, 0x000000, 90);
        }
        const char *t = failed ? tr("This picture cannot be shown.") : tr("Opening...");
        int tw = lm_font_text_width(t);
        wlwin_text(w, g.ix + (g.iw - tw) / 2, g.iy + g.ih / 2 - LM_FONT_H / 2, t, 1, ink, 0);
    }
    /* the faces, with the details */
    if (a->info && big) {
        int f0 = 0, nf = photo_faces(a, p, &f0);
        for (int i = 0; i < nf; i++) {
            const struct face *f = &a->faces[f0 + i];
            int fx = (int)(rx + f->x * rw), fy = (int)(ry + f->y * rh), fw = (int)(f->w * rw), fh = (int)(f->h * rh);
            wlrail_box(w, fx, fy, fw, fh, 0xffffff);
            if (f->person >= 0 && a->people[f->person].name[0]) {
                const char *nm = a->people[f->person].name;
                int nw = lm_font_text_width(nm) + 12;
                wlwin_round_fill(w, fx + fw / 2 - nw / 2, fy + fh + 4, nw, LM_FONT_H + 6, 6, 0x000000);
                wlwin_text(w, fx + fw / 2 - nw / 2 + 6, fy + fh + 7, nm, 1, 0xffffff, 0);
            }
        }
    }
    /* before / after */
    for (int d = -1; d <= 1; d += 2) {
        if (a->vk + d < 0 || a->vk + d >= a->nrows)
            continue;
        int cx = d < 0 ? g.ix + 36 : g.ix + g.iw - 36, cy = g.iy + g.ih / 2;
        bool hot = a->has_pointer && fabs(a->px - cx) < 44 && a->py > g.iy && a->py < g.iy + g.ih;
        if (!hot)
            continue;
        wlwin_round_fill(w, cx - 20, cy - 20, 40, 40, 20, 0x000000);
        wlrail_line(w, cx + 4 * d * -1 + d * 0, cy - 8, cx + 4 * d, cy, 3, 0xffffff);
        wlrail_line(w, cx + 4 * d, cy, cx - 4 * d, cy + 8, 3, 0xffffff);
    }
    /* the bar */
    wlwin_fill(w, g.x0, 0, g.iw, TB_H, 0x161616);
    bool hb = a->has_pointer && fabs(a->px - g.back_x) < 18 && a->py < TB_H;
    if (hb)
        wlwin_round_fill(w, g.back_x - 18, g.by - 18, 36, 36, 18, 0x333333);
    ic_back(w, g.back_x, g.by, ink);
    char d[80], t[40], line[200];
    day_text(p->when, d, sizeof(d));
    time_t tt = (time_t)p->when;
    struct tm tm;
    gmtime_r(&tt, &tm);
    strftime(t, sizeof(t), "%H:%M", &tm);
    snprintf(line, sizeof(line), "%s  %s", d, t);
    wlwin_text_bold(w, g.back_x + 34, 10, line, 1, ink, g.slide_x - g.back_x - 60);
    snprintf(line, sizeof(line), "%s   %d / %d", base_name(p->path), a->vk + 1, a->nrows);
    wlwin_text(w, g.back_x + 34, 12 + LM_FONT_H + 2, line, 1, dim, g.slide_x - g.back_x - 60);
    int bxs[4] = { g.slide_x, g.fav_x, g.info_x, g.open_x };
    for (int i = 0; i < 4; i++) {
        bool hot = a->has_pointer && fabs(a->px - bxs[i]) < 18 && fabs(a->py - g.by) < 18;
        bool on = (i == 0 && a->slide) || (i == 2 && a->info);
        if (hot || on)
            wlwin_round_fill(w, bxs[i] - 18, g.by - 18, 36, 36, 18, on ? 0x3a3a3a : 0x2a2a2a);
        switch (i) {
        case 0:
            if (a->slide) {
                wlwin_fill(w, bxs[i] - 5, g.by - 7, 4, 14, ink);
                wlwin_fill(w, bxs[i] + 2, g.by - 7, 4, 14, ink);
            } else
                ic_play(w, bxs[i] + 1, g.by, 7, ink);
            break;
        case 1:
            if (p->fav)
                ic_heart(w, bxs[i], g.by, 8, 0xff5577);
            else
                ic_heart_line(w, bxs[i], g.by, 8, ink, hot ? 0x2a2a2a : 0x161616);
            break;
        case 2: ic_info(w, bxs[i], g.by, ink, hot || on ? (on ? 0x3a3a3a : 0x2a2a2a) : 0x161616); break;
        default: ic_open(w, bxs[i], g.by, ink); break;
        }
    }
    /* the details */
    if (a->info) {
        int x = w->bw - INFO_W;
        wlwin_fill(w, x, 0, INFO_W, w->bh, lm_theme.background);
        wlwin_fill(w, x, 0, 1, w->bh, lm_theme.border);
        x += 20;
        int tw = INFO_W - 40;
        a->itop = LM_CLAMP(a->itop, 0, LM_MAX(0, a->ih - (w->bh - INFO_TOP)));
        int y = INFO_TOP - a->itop;                                    /* (the lines above the panel's top are painted over by its title) */
        wlwin_text_bold(w, x, y, d, 1, lm_theme.text, tw);
        y += LM_FONT_H + 4;
        snprintf(line, sizeof(line), "%s%s", t, p->dated ? "" : tr("   (the file's time: no date in the picture)"));
        wlwin_text(w, x, y, line, 1, lm_theme.text_dim, tw);
        y += LM_FONT_H + 16;
        wlwin_text_bold(w, x, y, base_name(p->path), 1, lm_theme.text, tw);
        y += LM_FONT_H + 4;
        char dir[PATH_MAX];
        dir_of(p->path, dir, sizeof(dir));
        wlwin_text(w, x, y, dir, 1, lm_theme.text_dim, tw);
        y += LM_FONT_H + 4;
        char sz[60];
        if (p->size >= 1 << 20)
            snprintf(sz, sizeof(sz), "%.1f MB", p->size / 1048576.0);
        else
            snprintf(sz, sizeof(sz), "%lld KB", (long long)(p->size + 1023) / 1024);
        if (p->w && p->h)
            snprintf(line, sizeof(line), "%d x %d   %.1f MP   %s", p->w, p->h, p->w * (double)p->h / 1e6, sz);
        else
            snprintf(line, sizeof(line), "%s", sz);
        wlwin_text(w, x, y, line, 1, lm_theme.text_dim, tw);
        y += LM_FONT_H + 16;
        read_exif_lines(a, p);
        for (int i = 0; i < a->nexif; i++) {
            if (!strncmp(a->exif[i], "Place:", 6) || !strncmp(a->exif[i], "Taken:", 6) || !strncmp(a->exif[i], "Size:", 5))
                continue;
            wlwin_text(w, x, y, a->exif[i], 1, lm_theme.text, tw);
            y += LM_FONT_H + 4;
        }
        if (p->gps) {
            y += 12;
            wlwin_text_bold(w, x, y, tr("Place"), 1, lm_theme.text, tw);
            y += LM_FONT_H + 4;
            snprintf(line, sizeof(line), "%.5f %c, %.5f %c", fabs(p->lat), p->lat >= 0 ? 'N' : 'S', fabs(p->lon), p->lon >= 0 ? 'E' : 'W');
            wlwin_text(w, x, y, line, 1, lm_theme.text_dim, tw);
            y += LM_FONT_H + 8;
            bool hot = a->has_pointer && a->px >= x && a->px < x + 150 && a->py >= y && a->py < y + 28;
            wlwin_drop(w, x, y, 150, 28, 14, hot ? lm_theme.btn_teal_lit : lm_theme.btn_teal);
            const char *lb = tr("Show on the map");
            wlwin_text(w, x + (150 - lm_font_text_width(lb)) / 2, y + (28 - LM_FONT_H) / 2, lb, 1, lm_theme.on_colour, 0);
            y += 36;
        }
        y += 12;
        wlwin_text_bold(w, x, y, tr("People"), 1, lm_theme.text, tw);
        y += LM_FONT_H + 4;
        int f0 = 0, nf = photo_faces(a, p, &f0);
        if (p->seen < 0)
            wlwin_text(w, x, y, a->faces_on && pf_installed() ? tr("Not looked at yet") : tr("Faces are not looked for"), 1, lm_theme.text_dim, tw);
        else if (!nf)
            wlwin_text(w, x, y, tr("No faces"), 1, lm_theme.text_dim, tw);
        else {
            char names[300] = "";
            int unknown = 0;
            for (int i = 0; i < nf; i++) {
                int pe = a->faces[f0 + i].person;
                if (pe >= 0 && a->people[pe].name[0]) {
                    size_t l = strlen(names);
                    snprintf(names + l, sizeof(names) - l, "%s%s", l ? ", " : "", a->people[pe].name);
                } else
                    unknown++;
            }
            if (unknown) {
                size_t l = strlen(names);
                snprintf(names + l, sizeof(names) - l, l ? (unknown == 1 ? tr(" and somebody") : tr(" and %d others")) : (unknown == 1 ? tr("Somebody") : "%d people"), unknown);
            }
            wlwin_text(w, x, y, names, 1, lm_theme.text_dim, tw);
        }
        y += LM_FONT_H + 20;
        a->ih = y + a->itop - INFO_TOP;
        wlwin_fill(w, x - 19, 0, INFO_W - 1, INFO_TOP - 6, lm_theme.background);
        wlwin_text_sized(w, x, 16, tr("Details"), 1.2, true, lm_theme.text_bright, tw);
        struct wlsbar sb;
        info_sbar(a, &sb);
        wlsbar_paint(w, &sb, a->isb_grab >= 0 || (a->has_pointer && wlsbar_has(&sb, a->px, a->py)));
    }
}

/* where the details' "Show on the map" button is (y), -1 = none */
static int map_button_y(struct app *a)
{
    const struct photo *p = viewing(a);
    if (!p || !p->gps || !a->info)
        return -1;
    read_exif_lines(a, p);
    int y = INFO_TOP - a->itop + LM_FONT_H + 4 + LM_FONT_H + 16 + (LM_FONT_H + 4) * 3 + 12;
    for (int i = 0; i < a->nexif; i++)
        if (strncmp(a->exif[i], "Place:", 6) && strncmp(a->exif[i], "Taken:", 6) && strncmp(a->exif[i], "Size:", 5))
            y += LM_FONT_H + 4;
    return y + 12 + LM_FONT_H + 4 + LM_FONT_H + 8;
}

/* ---- the rail ---- */

static void ic_photos(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 9, cy - 8, 18, 16, 3, c);
    wlwin_round_fill(w, cx - 7, cy - 6, 14, 12, 2, bg);
    for (int yy = 0; yy < 6; yy++)                                      /* a hill */
        wlwin_fill(w, cx - 6 + yy / 2, cy + 5 - yy, 9 - yy, 1, c);
    wlwin_round_fill(w, cx + 2, cy - 4, 4, 4, 2, c);
}

static void ic_albums(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 5, cy - 9, 14, 12, 2, c);
    wlwin_round_fill(w, cx - 9, cy - 5, 14, 13, 2, bg);
    wlwin_round_fill(w, cx - 8, cy - 4, 12, 11, 2, c);
}

static void ic_people(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 4, cy - 9, 8, 8, 4, c);
    wlwin_round_fill(w, cx - 8, cy + 1, 16, 12, 6, c);
    wlwin_fill(w, cx - 8, cy + 8, 16, 5, bg);
}

static void ic_places(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 7, cy - 9, 14, 14, 7, c);
    for (int yy = 0; yy < 7; yy++)
        wlwin_fill(w, cx - 5 + yy * 5 / 7, cy + 1 + yy, 11 - yy * 10 / 7, 1, c);
    wlwin_round_fill(w, cx - 3, cy - 5, 6, 6, 3, bg);
}

static void ic_favs(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    ic_heart(w, cx, cy, 8, c);
}

static void ic_folder(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_round_fill(w, cx - 9, cy - 7, 8, 5, 2, c);
    wlwin_round_fill(w, cx - 9, cy - 4, 18, 12, 2, c);
}

static void rails(const struct app *a, struct wlrail *L)
{
    static const char *const tips[B_COUNT] = { N_("Photos  1"), N_("Albums  2"), N_("People  3"), N_("Places  4"), N_("Favourites  5"), N_("Folders  L"), N_("Read the folders again  F5"), N_("Help  F1") };
    static void (*const icons[B_COUNT])(struct wlwin *, int, int, uint32_t, uint32_t) = { ic_photos, ic_albums, ic_people, ic_places, ic_favs, ic_folder, wlrail_ic_again, NULL };
    const uint32_t base[B_COUNT] = { lm_theme.btn_blue, lm_theme.btn_amber, lm_theme.btn_purple, lm_theme.btn_teal, lm_theme.btn_rose, lm_theme.btn_green, lm_theme.btn_slate, lm_theme.btn_rose };
    const uint32_t lite[B_COUNT] = { lm_theme.btn_blue_lit, lm_theme.btn_amber_lit, lm_theme.btn_purple_lit, lm_theme.btn_teal_lit, lm_theme.btn_rose_lit, lm_theme.btn_green_lit,
                                     lm_theme.btn_slate_lit, lm_theme.btn_rose_lit };
    memset(L, 0, sizeof(*L));
    L->y1 = a->win.bh > 0 ? a->win.bh : 400;
    L->n = B_COUNT;
    for (int i = 0; i < B_COUNT; i++)
        L->it[i] = (struct wlrail_item){ .tip = tips[i], .icon = icons[i], .text = i == B_HELP ? "?" : NULL, .base = base[i], .lite = lite[i], .show = true,
                                         .lit = (i < V_COUNT && (int)a->view == i) || (i == B_FOLDERS && (a->prompt == P_FOLDERS || a->prompt == P_PICK)) ||
                                                (i == B_RESCAN && a->scan.on),
                                         .gap = i == B_FOLDERS, .bottom = i == B_HELP };
}

/* ---- the cards ---- */

static void folders_rect(const struct app *a, struct wlcard *c)
{
    c->w = LM_MIN(600, a->win.bw - 16);
    c->h = LM_MIN(130 + LM_MAX(1, a->nfolders) * ROW_H + WLCARD_BTN_H + WLCARD_PAD, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

/* how many folders the card shows at once, and its scroll bar (to the right of the rows) */
static int folders_vis(const struct wlcard *c)
{
    return LM_MAX(1, (c->h - 76 - WLCARD_BTN_H - WLCARD_PAD - 8) / ROW_H);
}

static void folders_sbar(const struct app *a, const struct wlcard *c, struct wlsbar *sb)
{
    int vis = folders_vis(c);
    *sb = (struct wlsbar){ c->x + c->w - WLCARD_PAD - wlsbar_w() + 6, c->y + 76, wlsbar_w(), vis * ROW_H - 2, a->nfolders, vis,
                           LM_CLAMP(a->ftop, 0, LM_MAX(0, a->nfolders - vis)) };
}

/* the right end of the folders' rows: shorter while the bar shows */
static int folders_right(const struct app *a, const struct wlcard *c)
{
    struct wlsbar sb;
    folders_sbar(a, c, &sb);
    return c->x + c->w - WLCARD_PAD - (wlsbar_on(&sb) ? wlsbar_w() : 0);
}

static bool folder_x(const struct app *a, const struct wlcard *c, int k, double px, double py)
{
    struct wlsbar sb;
    folders_sbar(a, c, &sb);
    if (k < sb.top || k >= sb.top + sb.vis)
        return false;
    int y = c->y + 76 + (k - sb.top) * ROW_H, x = folders_right(a, c) - 22;
    return px >= x && px < x + 22 && py >= y && py < y + ROW_H - 2;
}

static void paint_folders(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    folders_rect(a, &c);
    wlcard_frame(w, &c, c.w, c.h, tr("Photo folders"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    wlwin_text(w, c.x + WLCARD_PAD, c.y + 48, tr("The photos are the pictures in these folders and the folders inside them."), 1, lm_theme.text_dim, c.w - 2 * WLCARD_PAD);
    struct wlsbar sb;
    folders_sbar(a, &c, &sb);
    int right = folders_right(a, &c);
    for (int k = sb.top; k < a->nfolders && k < sb.top + sb.vis; k++) {
        int y = c.y + 76 + (k - sb.top) * ROW_H;
        wlwin_round_fill(w, c.x + WLCARD_PAD, y, right - c.x - WLCARD_PAD, ROW_H - 2, 6, lm_mix_rgb(lm_theme.background, lm_theme.text, 0.05));
        wlwin_text(w, c.x + WLCARD_PAD + 10, y + 5, a->folders[k], 1, lm_theme.text, right - c.x - WLCARD_PAD - 50);
        bool hot = a->has_pointer && folder_x(a, &c, k, a->px, a->py);
        int xx = right - 16, yy = y + ROW_H / 2 - 1;
        wlrail_line(w, xx - 5, yy - 5, xx + 5, yy + 5, 2, hot ? lm_theme.danger : lm_theme.text_dim);
        wlrail_line(w, xx - 5, yy + 5, xx + 5, yy - 5, 2, hot ? lm_theme.danger : lm_theme.text_dim);
    }
    wlsbar_paint(w, &sb, a->fsb_grab >= 0 || (a->has_pointer && wlsbar_has(&sb, a->px, a->py)));
    if (!a->nfolders)
        wlwin_text(w, c.x + WLCARD_PAD + 10, c.y + 81, tr("No folders: there are no photos."), 1, lm_theme.text_dim, 0);
    const char *labels[2] = { N_("Add..."), N_("Close") };
    uint32_t colours[2] = { lm_theme.btn_green, lm_theme.btn_blue };
    wlcard_buttons(w, &c, labels, 2, colours, a->c_hover, a->c_down, lm_theme.on_colour);
}

struct pick_geom {
    struct wlcard c;
    int fx, fy, fw, ly, rows;
};

static void pick_geom(const struct app *a, struct pick_geom *g)
{
    g->rows = wlpicker_fit(a->win.bh, 190);
    g->c.w = LM_MIN(a->win.bw - 40, 580);
    g->c.h = LM_MIN(g->rows ? 190 + g->rows * WLPICKER_ROW_H : 150, a->win.bh - 16);
    wlcard_center(&a->win, &g->c);
    g->fx = g->c.x + WLCARD_PAD;
    g->fw = g->c.w - 2 * WLCARD_PAD;
    g->fy = g->c.y + 70;
    g->ly = g->fy + 32;
}

static void pick_base(char *out, size_t n)
{
    const char *home = getenv("HOME");
    snprintf(out, n, "%s", home && *home ? home : "/");
}

static bool no_files(const char *name) { (void)name; return false; }

static void paint_pick(struct app *a)
{
    struct wlwin *w = &a->win;
    struct pick_geom g;
    pick_geom(a, &g);
    wlcard_frame(w, &g.c, g.c.w, g.c.h, tr("Add a photo folder"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    wlwin_text(w, g.fx, g.c.y + 46, tr("Go into the folder and press Add (Tab completes a name)"), 1, lm_theme.text_dim, g.fw);
    wlwin_round_fill(w, g.fx, g.fy, g.fw, 26, 8, lm_theme.field);
    wltext_paint(w, g.fx + 8, g.fy + 5, g.fw - 16, a->field, true, lm_theme.text, lm_theme.button_hover, lm_theme.accent);
    char base[PATH_MAX];
    pick_base(base, sizeof(base));
    if (g.rows)
        wlpicker_paint(w, &a->pick, base, a->field, g.fx, g.ly, g.fw, g.rows, a->px, a->py, a->has_pointer);
    if (a->card_err[0])
        wlwin_text(w, g.fx, g.c.y + g.c.h - WLCARD_PAD - WLCARD_BTN_H - 22, a->card_err, 1, lm_theme.error, g.fw);
    const char *labels[2] = { N_("Cancel"), N_("Add") };
    uint32_t colours[2] = { lm_theme.btn_slate, lm_theme.btn_green };
    wlcard_buttons(w, &g.c, labels, 2, colours, a->c_hover, a->c_down, lm_theme.on_colour);
}

static void small_rect(const struct app *a, struct wlcard *c)
{
    c->w = LM_MIN(460, a->win.bw - 16);
    c->h = 190;
    wlcard_center(&a->win, c);
}

static void paint_name(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    small_rect(a, &c);
    wlcard_frame(w, &c, c.w, c.h, tr("Who is this?"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    wlwin_text(w, c.x + WLCARD_PAD, c.y + 46, tr("The name (the same name twice makes them one person; empty: no name):"), 1, lm_theme.text_dim, c.w - 2 * WLCARD_PAD);
    wlwin_round_fill(w, c.x + WLCARD_PAD, c.y + 76, c.w - 2 * WLCARD_PAD, 26, 8, lm_theme.field);
    wltext_paint(w, c.x + WLCARD_PAD + 8, c.y + 81, c.w - 2 * WLCARD_PAD - 16, a->field, true, lm_theme.text, lm_theme.button_hover, lm_theme.accent);
    if (a->card_err[0])
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 108, a->card_err, 1, lm_theme.error, c.w - 2 * WLCARD_PAD);
    const char *labels[2] = { N_("Cancel"), N_("Save") };
    uint32_t colours[2] = { lm_theme.btn_slate, lm_theme.btn_green };
    wlcard_buttons(w, &c, labels, 2, colours, a->c_hover, a->c_down, lm_theme.on_colour);
}

static const char *const HP_WELCOME[] = {
    "# The photos of this computer",
    N_("Photos shows the pictures of your folders (JPEG, PNG and WebP) by the day they were taken, newest first. Which folders, the Folders button (L) says; at first it is your Pictures folder."),
    N_("The day and the time come from what the camera wrote into the picture (EXIF); a picture without them counts by its file's time."),
    "## The views",
    N_("Photos (1): every photo, a day after another. Albums (2): a folder is an album. People (3): the faces found in the photos, grouped; give a group a name and the search finds that person's photos. Places (4): a map of where the photos were taken (a phone writes the place into its photos). Favourites (5): the photos with a heart."),
    N_("A click opens a photo. The search finds words of the file's name and folder, the camera, the date (2024, May, Sunday) and the names of the people in it."),
};

static const char *const HP_KEYS[] = {
    "# Keys",
    N_("**1 .. 5**  the views    **Ctrl+F** or **/**  search    **Esc**  back"),
    N_("**Arrows**  choose a photo    **Enter**  open it    **PgUp / PgDn, Home / End**  move"),
    N_("**L**  folders    **F5**  read the folders again    **F1**  help    **Ctrl+Q**  quit"),
    "## In a photo",
    N_("**Left / Right**  the photo before / after    **F**  favourite    **I**  details and faces"),
    N_("**Space**  slide show    **+ / -** or the wheel  zoom    **0**  the whole picture    **Esc**  back"),
    N_("**O**  open it in the picture viewer"),
    "## On the map",
    N_("Drag it, zoom with the wheel or + / -; a click on a round picture shows the photos taken there."),
};

static const char *const HP_MORE[] = {
    "# Faces and the map",
    N_("Faces are found by the same two networks as the cameras' faces (YuNet and SFace), in the background, one photo after another; the first time it takes a while. What was found is kept, so a photo is looked at once."),
    N_("The model files are not part of MellaGUI: face_detection_yunet_2023mar.onnx and face_recognition_sface_2021dec.onnx from the OpenCV Zoo belong in ~/.local/share/mellagui/models/."),
    N_("The people the cameras know (their People page) name the groups that look like them."),
    N_("A face that was seen only once is not shown as a person. Two groups of the same person: give them the same name."),
    N_("The map is OpenStreetMap's (c) OpenStreetMap contributors; its pictures are fetched when they are needed and kept for 30 days."),
    N_("Small copies of the photos are kept in ~/.cache/mellagui/photos, so the second time the grid is quick."),
};

static const struct wlhelp_page HELP[] = {
    { N_("Photos"), HP_WELCOME, WLHELP_N(HP_WELCOME) },
    { N_("Keys"), HP_KEYS, WLHELP_N(HP_KEYS) },
    { N_("Faces, map"), HP_MORE, WLHELP_N(HP_MORE) },
};

static void help_rect(const struct app *a, struct wlcard *c)
{
    c->w = LM_MIN(820, a->win.bw - 16);
    c->h = LM_MIN(540, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static void paint_help(struct app *a)
{
    struct wlcard c;
    help_rect(a, &c);
    wlcard_frame(&a->win, &c, c.w, c.h, tr("Photos - help"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    wlhelp_paint(&a->help, &a->win, &c, a->px, a->py, a->has_pointer);
    const char *label[1] = { N_("Close") };
    uint32_t colour[1] = { lm_theme.btn_blue };
    wlcard_buttons(&a->win, &c, label, 1, colour, a->c_hover, a->c_down, lm_theme.on_colour);
}

static void card_rect(const struct app *a, struct wlcard *c)
{
    switch (a->prompt) {
    case P_FOLDERS: folders_rect(a, c); break;
    case P_PICK: {
        struct pick_geom g;
        pick_geom(a, &g);
        *c = g.c;
        break;
    }
    case P_HELP: help_rect(a, c); break;
    default: small_rect(a, c); break;
    }
}

/* ---- the whole ---- */

static void write_dump(struct app *a)
{
    if (!g_dump)
        return;
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%.*s.new", PATH_MAX - 8, g_dump);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    static const char *const VN[V_COUNT] = { "photos", "albums", "people", "places", "favourites" };
    fprintf(f, "state view=%s prompt=%d photos=%d albums=%d people=%d faces=%d seen=%d left=%d scanning=%d files=%d read=%d rows=%d sel=%d album=%d person=%d "
               "place=%d viewing=%d info=%d slide=%d zoom=%.2f made=%d disk=%d tiles=%d models=%d singles=%d filter=%s\n",
            VN[a->view], (int)a->prompt, a->lib.n, a->lib.nal, a->npeople, a->nfaces, a->nseen, a->faces_on ? pf_left() : 0, a->scan.on, a->scan.files, a->scan.read,
            a->nrows, a->sel, a->album, a->person, a->nplace, a->vk, a->info, a->slide, a->zoom, pt_made(), pt_from_disk(), osm_fetched(), pf_installed(), a->singles,
            a->filter);
    for (int i = 0; i < a->lib.n; i++) {
        const struct photo *p = &a->lib.p[i];
        char t[40];
        time_t tt = (time_t)p->when;
        struct tm tm;
        gmtime_r(&tt, &tm);
        strftime(t, sizeof(t), "%Y-%m-%d %H:%M:%S", &tm);
        int f0, nf = photo_faces(a, p, &f0);
        fprintf(f, "photo %d %s\t%s\t%d\t%d\t%d\t%d\t%.5f\t%.5f\t%d\t%d\t%s\n", i, base_name(p->path), t, p->dated, p->w, p->h, p->gps, p->lat, p->lon, p->fav,
                p->seen < 0 ? -1 : nf, p->camera);
    }
    for (int i = 0; i < a->lib.nal; i++)
        fprintf(f, "album %d %s\t%d\n", i, a->lib.al[i].name, a->lib.al[i].n);
    for (int i = 0; i < a->npeople; i++)
        fprintf(f, "person %d %s\t%d\t%d\t%d\n", i, a->people[i].name, a->people[i].n, a->people[i].nphotos, a->people[i].cam);
    int bx, by, bw, bh;
    body_rect(a, &bx, &by, &bw, &bh);
    if (viewing(a)) {
        struct vgeom g;
        viewer_geom(a, &g);
        fprintf(f, "viewer %s\n", base_name(viewing(a)->path));
        fprintf(f, "vbtn back %d %d\nvbtn slide %d %d\nvbtn fav %d %d\nvbtn info %d %d\nvbtn open %d %d\nvbtn next %d %d\nvbtn prev %d %d\n", g.back_x, g.by, g.slide_x,
                g.by, g.fav_x, g.by, g.info_x, g.by, g.open_x, g.by, g.ix + g.iw - 36, g.iy + g.ih / 2, g.ix + 36, g.iy + g.ih / 2);
        int my = map_button_y(a);
        if (my >= INFO_TOP && my + 28 <= a->win.bh)
            fprintf(f, "vbtn map %d %d\n", a->win.bw - INFO_W + 20 + 75, my + 14);
        if (a->info) {
            struct wlsbar sb;
            info_sbar(a, &sb);
            fprintf(f, "sbar info %d %d %d %d %d %d %d\n", sb.n, sb.vis, LM_CLAMP(sb.top, 0, LM_MAX(0, sb.n - sb.vis)), sb.x + sb.w / 2, sb.y, sb.h, wlsbar_on(&sb));
        }
    } else if (map_view(a)) {
        fprintf(f, "map %d %.1f %.1f\n", a->mz, a->mcx, a->mcy);
        for (int k = 0; k < a->npins; k++)
            fprintf(f, "pin %d %d %d %d\n", k, (int)lround(a->pins[k].sx), (int)lround(a->pins[k].sy) - PIN / 2 - 6, a->pins[k].n);
        int zx, zin, zout;
        zoom_buttons(a, &zx, &zin, &zout);
        fprintf(f, "zoom %d %d %d\n", zx, zin, zout);
    } else {
        for (int k = 0; k < a->nrows; k++) {
            int x, y;
            const char *name = "";
            if (photo_grid(a)) {
                int tx, ty;
                tile_pos(a, k, &tx, &ty);
                x = bx + tx + a->sec_ts / 2;
                y = by + ty - a->scroll + a->sec_ts / 2;
                name = base_name(a->lib.p[a->rows[k]].path);
            } else if (a->view == V_ALBUMS) {
                int cols = grid_cols(a, ATILE_W);
                x = bx + (k % cols) * ATILE_W + ATILE / 2;
                y = by + (k / cols) * ATILE_H - a->scroll + ATILE / 2;
                name = a->lib.al[a->rows[k]].name;
            } else {
                int cols = grid_cols(a, PTILE_W);
                x = bx + (k % cols) * PTILE_W + 6 + PTILE / 2;
                y = by + (k / cols) * PTILE_H - a->scroll + PTILE / 2;
                name = a->people[a->rows[k]].name;
            }
            if (y < by || y >= by + bh)
                continue;
            fprintf(f, "row %d %d %d %s\n", k, x, y, name);
        }
        if (photo_grid(a))
            for (int s = 0; s < a->nsec; s++) {
                char d[80];
                day_text(a->sec[s].day * 86400, d, sizeof(d));
                fprintf(f, "day %d %d %s\n", a->sec[s].first, a->sec[s].n, d);
            }
        int ox, oy, ow, oh;
        open_button(a, &ox, &oy, &ow, &oh);
        if (open_head_h(a))
            fprintf(f, "head %d %d\n", ox + ow / 2, oy + oh / 2);
    }
    for (int i = 0; i < a->nfolders; i++)
        fprintf(f, "folder %s\n", a->folders[i]);
    struct wlrail L;
    rails(a, &L);
    int ys[WLRAIL_MAX];
    wlrail_layout(&L, ys);
    for (int i = 0; i < L.n; i++)
        fprintf(f, "btn %d %d %d\n", i, L.x + WLRAIL_W / 2, ys[i] + WLRAIL_W / 2);
    if (a->prompt == P_FOLDERS || a->prompt == P_PICK || a->prompt == P_NAME) {
        struct wlcard c;
        card_rect(a, &c);
        if (a->prompt == P_PICK) {
            struct pick_geom g;
            pick_geom(a, &g);
            char base[PATH_MAX];
            pick_base(base, sizeof(base));
            if (g.rows)
                wlpicker_dump(f, &a->pick, base, a->field, g.fx, g.ly, g.fw, g.rows, 0);
        }
        fprintf(f, "card %d %d %d %d\n", c.x, c.y, c.w, c.h);
        if (a->prompt == P_FOLDERS) {
            struct wlsbar sb;
            folders_sbar(a, &c, &sb);
            for (int k = sb.top; k < a->nfolders && k < sb.top + sb.vis; k++)
                fprintf(f, "fdel %d %d %d\n", k, folders_right(a, &c) - 11, c.y + 76 + (k - sb.top) * ROW_H + ROW_H / 2);
            fprintf(f, "sbar folders %d %d %d %d %d %d %d\n", sb.n, sb.vis, sb.top, sb.x + sb.w / 2, sb.y, sb.h, wlsbar_on(&sb));
        }
        for (int k = 0; k < 2; k++) {
            int x, y, w2, h2;
            wlcard_button_rect(&c, k, 2, &x, &y, &w2, &h2);
            fprintf(f, "cbtn %d %d %d\n", k, x + w2 / 2, y + h2 / 2);
        }
        fprintf(f, "field %s\n", a->field);
    }
    if (a->msg[0])
        fprintf(f, "msg %s\n", a->msg);
    if (fclose(f) == 0)
        rename(tmp, g_dump);
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    pt_frame();
    clamp_scroll(a);
    wlwin_fill(w, 0, 0, w->bw, w->bh, lm_theme.background);
    char sub[200] = "";
    const char *title = tr("Photos");
    if (viewing(a)) {
        paint_viewer(a);
    } else {
        if (map_view(a)) {
            paint_map(a);
            int n = 0;
            for (int i = 0; i < a->lib.n; i++)
                n += a->lib.p[i].gps;
            title = tr("Places");
            snprintf(sub, sizeof(sub), trn("%d photo with a place", "%d photos with a place", n), n);
        } else {
            if (photo_grid(a))
                paint_photo_grid(a);
            else if (a->view == V_ALBUMS)
                paint_albums(a);
            else if (a->view == V_PEOPLE)
                paint_people(a);
            wlwin_fill(w, WLRAIL_W, 0, w->bw - WLRAIL_W, HEAD_H + 8 + open_head_h(a), lm_theme.background);
            switch (a->view) {
            case V_PHOTOS: snprintf(sub, sizeof(sub), "%d", a->nrows); break;
            case V_FAVS: title = tr("Favourites"); snprintf(sub, sizeof(sub), "%d", a->nrows); break;
            case V_ALBUMS:
                if (a->album >= 0) {
                    title = a->lib.al[a->album].name;
                    snprintf(sub, sizeof(sub), tr("%d   (Esc: all the albums)"), a->nrows);
                } else {
                    title = tr("Albums");
                    snprintf(sub, sizeof(sub), "%d", a->nrows);
                }
                break;
            case V_PEOPLE:
                title = tr("People");
                if (a->person >= 0)
                    snprintf(sub, sizeof(sub), tr("(Esc: everybody)"));
                else
                    snprintf(sub, sizeof(sub), "%d", a->nrows);
                break;
            case V_PLACES:
                title = tr("Places");
                snprintf(sub, sizeof(sub), trn("%d photo taken here   (Esc: the map)", "%d photos taken here   (Esc: the map)", a->nrows), a->nrows);
                break;
            default: break;
            }
            paint_open_head(a);
            paint_sbar(a);
        }
        paint_head(a, title, sub);
    }
    if (a->msg[0] && now_ms() - a->msg_ms < 4000) {
        int tw = LM_MIN(lm_font_text_width(a->msg) + 28, w->bw - WLRAIL_W - 20), x = WLRAIL_W + (w->bw - WLRAIL_W - tw) / 2, y = w->bh - LM_FONT_H - 40;
        wlwin_round_fill(w, x, y, tw, LM_FONT_H + 12, (LM_FONT_H + 12) / 2, lm_theme.bar_deep);
        wlwin_text(w, x + 14, y + 6, a->msg, 1, lm_theme.bar_text_bright, tw - 28);
    }
    struct wlrail L;
    rails(a, &L);
    wlrail_paint(w, &L, &a->ran, a->hover, now_ms(), lm_theme.bar, lm_theme.bar, lm_theme.accent, lm_theme.text);
    switch (a->prompt) {
    case P_FOLDERS: paint_folders(a); break;
    case P_PICK: paint_pick(a); break;
    case P_NAME: paint_name(a); break;
    case P_HELP: paint_help(a); break;
    default: break;
    }
    write_dump(a);
}

/* ================================================================ doing ================================================================ */

static void spawn_detached(const char *sibling, const char *arg)
{
    pid_t mid = fork();
    if (mid < 0)
        return;
    if (mid > 0) {
        int st;
        waitpid(mid, &st, 0);
        return;
    }
    if (fork() != 0)
        _exit(0);
    setsid();
    char prog[PATH_MAX];
    snprintf(prog, sizeof(prog), "%s", sibling);
    char exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 40);
    char *slash = n > 0 ? (exe[n] = 0, strrchr(exe, '/')) : NULL;
    if (slash) {
        snprintf(slash + 1, 32, "%s", sibling);
        if (access(exe, X_OK) == 0)
            snprintf(prog, sizeof(prog), "%s", exe);
    }
    int nul = open("/dev/null", O_RDWR);
    if (nul >= 0) {
        dup2(nul, 0);
        dup2(nul, 1);
        dup2(nul, 2);
    }
    signal(SIGCHLD, SIG_DFL);
    execlp(prog, prog, arg, (char *)NULL);
    _exit(127);
}

static void view_open(struct app *a, int k)
{
    if (k < 0 || k >= a->nrows || !photo_grid(a))
        return;
    a->vk = k;
    a->sel = k;
    a->zoom = 1.0;
    a->pan_x = a->pan_y = 0;
    a->itop = 0;
    a->slide_ms = now_ms();
    a->win.redraw = true;
}

static void view_close(struct app *a)
{
    if (a->vk >= 0)
        show_row(a, a->vk);
    a->vk = -1;
    a->slide = false;
    a->win.redraw = true;
}

static void view_step(struct app *a, int d)
{
    int k = a->vk + d;
    if (k < 0 || k >= a->nrows) {
        if (a->slide && d > 0 && a->nrows)
            k = 0;                                                      /* (a slide show goes round) */
        else
            return;
    }
    view_open(a, k);
}

static void toggle_fav(struct app *a, int photo)
{
    struct photo *p = &a->lib.p[photo];
    p->fav = !p->fav;
    if (p->fav) {
        char **n = realloc(a->favs, (size_t)(a->nfavs + 1) * sizeof(char *));
        if (!n)
            return;
        a->favs = n;
        a->favs[a->nfavs++] = strdup(p->path);
        qsort(a->favs, (size_t)a->nfavs, sizeof(char *), cmp_str);
    } else {
        for (int i = 0; i < a->nfavs; i++)
            if (!strcmp(a->favs[i], p->path)) {
                free(a->favs[i]);
                memmove(a->favs + i, a->favs + i + 1, (size_t)(a->nfavs - i - 1) * sizeof(char *));
                a->nfavs--;
                break;
            }
    }
    favs_save(a);
    say(a, p->fav ? tr("Added to the favourites") : tr("Taken out of the favourites"));
    if (a->view == V_FAVS && a->vk < 0)
        view_rows(a);
}

static void show_on_map(struct app *a, const struct photo *p)
{
    if (!p->gps)
        return;
    a->vk = -1;
    a->slide = false;
    free(a->place);
    a->place = NULL;
    a->nplace = 0;
    a->view = V_PLACES;
    a->mz = 15;
    a->mcx = osm_px(p->lon, a->mz);
    a->mcy = osm_py(p->lat, a->mz);
    a->map_fitted = true;
    view_rows(a);
}

static void open_place(struct app *a, int pin)
{
    if (pin < 0 || pin >= a->npins)
        return;
    free(a->place);
    a->place = malloc((size_t)a->pins[pin].n * sizeof(int));
    if (!a->place)
        return;
    memcpy(a->place, a->pins[pin].photos, (size_t)a->pins[pin].n * sizeof(int));
    a->nplace = a->pins[pin].n;
    a->scroll = 0;
    a->sel = -1;
    view_rows(a);
}

static void map_zoom(struct app *a, int dz, double px, double py)
{
    int z = LM_CLAMP(a->mz + dz, 2, OSM_MAX_Z);
    if (z == a->mz)
        return;
    int bx, by, bw, bh;
    body_rect(a, &bx, &by, &bw, &bh);
    double wx = a->mcx - bw / 2.0 + (px - bx), wy = a->mcy - bh / 2.0 + (py - by);  /* the world point under the pointer stays there */
    double k = ldexp(1.0, z - a->mz);
    a->mcx = wx * k - (px - bx) + bw / 2.0;
    a->mcy = wy * k - (py - by) + bh / 2.0;
    a->mz = z;
    a->win.redraw = true;
}

static void open_name(struct app *a, int person)
{
    if (person < 0 || person >= a->npeople)
        return;
    a->prompt = P_NAME;
    a->name_person = person;
    snprintf(a->field, sizeof(a->field), "%s", a->people[person].name);
    wltext_select_all(a->field);
    a->card_err[0] = 0;
    a->c_hover = a->c_down = -1;
}

static void name_accept(struct app *a)
{
    if (a->name_person < 0 || a->name_person >= a->npeople) {
        a->prompt = P_NONE;
        return;
    }
    char name[64];
    snprintf(name, sizeof(name), "%.63s", a->field);
    for (char *c = name; *c; c++)
        if (*c == '\t' || *c == '\n')
            *c = ' ';
    size_t l = strlen(name);
    while (l && name[l - 1] == ' ')
        name[--l] = 0;
    char *s = name;
    while (*s == ' ')
        s++;
    struct person *p = &a->people[a->name_person];
    /* the names this group had go (its own average is close to them), the new one comes */
    for (int i = 0; i < a->nnames;)
        if (dot(a->names[i].print, p->mid) >= PF_SAME || (p->name[0] && !p->cam && !strcmp(a->names[i].name, p->name))) {
            memmove(a->names + i, a->names + i + 1, (size_t)(a->nnames - i - 1) * sizeof(*a->names));
            a->nnames--;
        } else
            i++;
    if (*s) {
        struct named *n = realloc(a->names, (size_t)(a->nnames + 1) * sizeof(*n));
        if (n) {
            a->names = n;
            snprintf(n[a->nnames].name, sizeof(n[0].name), "%s", s);
            memcpy(n[a->nnames].print, p->mid, sizeof(p->mid));
            a->nnames++;
        }
    }
    names_save(a);
    a->prompt = P_NONE;
    char was[64];
    snprintf(was, sizeof(was), "%s", s);
    people_build(a);
    if (was[0]) {
        for (int k = 0; k < a->npeople; k++)
            if (!strcmp(a->people[k].name, was) && a->person >= 0)
                a->person = k;
        say(a, tr("Named %s"), was);
    }
    view_rows(a);
}

static void open_folders(struct app *a)
{
    a->prompt = P_FOLDERS;
    a->c_hover = a->c_down = -1;
    a->win.redraw = true;
}

static void open_pick(struct app *a)
{
    a->prompt = P_PICK;
    snprintf(a->field, sizeof(a->field), "~/");
    wltext_end(a->field);
    a->card_err[0] = 0;
    a->c_hover = a->c_down = -1;
    wlpicker_reset(&a->pick);
}

static void pick_accept(struct app *a)
{
    char base[PATH_MAX], full[PATH_MAX];
    pick_base(base, sizeof(base));
    lm_resolve_path(base, a->field[0] ? a->field : "~/", full, sizeof(full));
    size_t l = strlen(full);
    while (l > 1 && full[l - 1] == '/')
        full[--l] = 0;
    struct stat st;
    if (stat(full, &st) != 0 || !S_ISDIR(st.st_mode)) {
        snprintf(a->card_err, sizeof(a->card_err), tr("There is no such folder"));
        return;
    }
    for (int i = 0; i < a->nfolders; i++)
        if (!strcmp(a->folders[i], full)) {
            snprintf(a->card_err, sizeof(a->card_err), tr("It is in the list already"));
            return;
        }
    if (a->nfolders >= MAX_FOLDERS) {
        snprintf(a->card_err, sizeof(a->card_err), tr("That is %d folders already"), MAX_FOLDERS);
        return;
    }
    snprintf(a->folders[a->nfolders++], PATH_MAX, "%s", full);
    a->ftop = a->nfolders;                                              /* (the new one is shown: the list is cut back to its end) */
    a->folders_set = true;
    conf_save(a);
    a->prompt = P_FOLDERS;
    scan_start(a);
}

static void folder_remove(struct app *a, int k)
{
    if (k < 0 || k >= a->nfolders)
        return;
    memmove(a->folders[k], a->folders[k + 1], (size_t)(a->nfolders - k - 1) * PATH_MAX);
    a->nfolders--;
    a->folders_set = true;
    conf_save(a);
    scan_start(a);
}

static void back(struct app *a)
{
    if (viewing(a)) {
        view_close(a);
        return;
    }
    if (a->search_focus || a->filter[0]) {
        a->search_focus = false;
        a->filter[0] = 0;
    } else if (a->view == V_ALBUMS && a->album >= 0) {
        a->album = -1;
    } else if (a->view == V_PEOPLE && a->person >= 0) {
        a->person = -1;
    } else if (a->view == V_PLACES && a->nplace) {
        free(a->place);
        a->place = NULL;
        a->nplace = 0;
    } else {
        return;
    }
    a->scroll = 0;
    a->sel = -1;
    view_rows(a);
}

static void activate(struct app *a, int k)
{
    if (k < 0 || k >= a->nrows)
        return;
    if (photo_grid(a)) {
        view_open(a, k);
    } else if (a->view == V_ALBUMS) {
        a->album = a->rows[k];
        a->scroll = 0;
        a->sel = -1;
        view_rows(a);
    } else if (a->view == V_PEOPLE) {
        a->person = a->rows[k];
        a->scroll = 0;
        a->sel = -1;
        view_rows(a);
    }
}

static void press_button(struct app *a, int i)
{
    a->vk = -1;
    a->slide = false;
    switch (i) {
    case B_PHOTOS: case B_FAVS:
        set_view(a, (enum view)i);
        break;
    case B_ALBUMS:
        if (a->view == V_ALBUMS)
            a->album = -1;
        set_view(a, V_ALBUMS);
        break;
    case B_PEOPLE:
        if (a->view == V_PEOPLE)
            a->person = -1;
        set_view(a, V_PEOPLE);
        break;
    case B_PLACES:
        if (a->view == V_PLACES && a->nplace) {
            free(a->place);
            a->place = NULL;
            a->nplace = 0;
        }
        set_view(a, V_PLACES);
        break;
    case B_FOLDERS: open_folders(a); break;
    case B_RESCAN:
        if (!a->scan.on)
            scan_start(a);
        break;
    case B_HELP:
        a->prompt = P_HELP;
        a->c_hover = a->c_down = -1;
        wlhelp_open(&a->help);
        break;
    default: break;
    }
    a->win.redraw = true;
}

static void row_menu(struct app *a, int k)
{
    a->menu_row = k;
    if (photo_grid(a)) {
        const struct photo *p = &a->lib.p[a->rows[k]];
        char m[200];
        snprintf(m, sizeof(m), tr("Open\n%s\nOpen in the viewer\nShow the folder%s"), p->fav ? tr("Take out of the favourites") : tr("Add to the favourites"), p->gps ? tr("\nShow on the map") : "");
        wlwin_menu(&a->win, m);
    } else if (a->view == V_PEOPLE) {
        wlwin_menu(&a->win, tr("Open\nName..."));
    } else if (a->view == V_ALBUMS) {
        wlwin_menu(&a->win, tr("Open\nShow the folder"));
    }
}

static void menu_event(struct wlwin *w, int index)
{
    struct app *a = w->data;
    int k = a->menu_row;
    a->menu_row = -1;
    if (k < 0 || k >= a->nrows)
        return;
    if (photo_grid(a)) {
        const struct photo *p = &a->lib.p[a->rows[k]];
        char dir[PATH_MAX];
        switch (index) {
        case 0: view_open(a, k); break;
        case 1: toggle_fav(a, a->rows[k]); break;
        case 2: spawn_detached("mellagui-view", p->path); break;
        case 3:
            dir_of(p->path, dir, sizeof(dir));
            spawn_detached("mellagui-files", dir);
            break;
        case 4: show_on_map(a, p); break;
        default: break;
        }
    } else if (a->view == V_PEOPLE) {
        if (index == 0)
            activate(a, k);
        else if (index == 1)
            open_name(a, a->rows[k]);
    } else if (a->view == V_ALBUMS) {
        if (index == 0)
            activate(a, k);
        else if (index == 1)
            spawn_detached("mellagui-files", a->lib.al[a->rows[k]].dir);
    }
    w->redraw = true;
}

/* ================================================================ input ================================================================ */

static int card_btn_n(const struct app *a) { return a->prompt == P_HELP ? 1 : 2; }

static void card_ok(struct app *a, int k)
{
    switch (a->prompt) {
    case P_FOLDERS:
        if (k == 0)
            open_pick(a);
        else
            a->prompt = P_NONE;
        break;
    case P_PICK:
        if (k == 1)
            pick_accept(a);
        else
            a->prompt = P_FOLDERS;
        break;
    case P_NAME:
        if (k == 1)
            name_accept(a);
        else
            a->prompt = P_NONE;
        break;
    default: a->prompt = P_NONE; break;
    }
    a->c_hover = a->c_down = -1;
}

static void card_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    card_rect(a, &c);
    a->win.redraw = true;
    char base[PATH_MAX];
    pick_base(base, sizeof(base));
    struct pick_geom g;
    pick_geom(a, &g);
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u != 0)
            return;
        if (a->prompt == P_HELP)
            wlhelp_scroll(&a->help, &c, lm_fixed_to_double(args[2].f) > 0 ? WLHELP_LH * 3 : -WLHELP_LH * 3);
        else if (a->prompt == P_PICK && g.rows)
            wlpicker_wheel(&a->pick, args[2].f > 0 ? 1 : -1);
        else if (a->prompt == P_FOLDERS) {
            struct wlsbar sb;
            folders_sbar(a, &c, &sb);
            a->ftop = LM_CLAMP(sb.top + (args[2].f > 0 ? 1 : -1), 0, LM_MAX(0, a->nfolders - sb.vis));
        }
        return;
    }
    int n = card_btn_n(a), k = wlcard_button_at(&c, n, (int)a->px, (int)a->py);
    if (op != LM_WL_POINTER_EVT_BUTTON) {
        if (wlcard_drag_motion(&a->win, &c, a->px, a->py))
            return;
        if (a->prompt == P_FOLDERS && a->fsb_grab >= 0) {
            struct wlsbar sb;
            folders_sbar(a, &c, &sb);
            a->ftop = wlsbar_drag(&sb, a->py, a->fsb_grab);
            return;
        }
        if (a->prompt == P_HELP)
            wlhelp_motion(&a->help, &c, a->px, a->py);
        if (a->prompt == P_PICK)
            wlpicker_motion(&a->pick, base, a->field, g.ly, g.rows, a->py);
        a->c_hover = k;
        return;
    }
    if (args[2].u != 272)
        return;
    if (args[3].u == 1) {
        if (k >= 0) {
            a->c_down = k;
            return;
        }
        if (wlcard_drag_press(&a->win, &c, a->px, a->py))
            return;
        if (a->prompt == P_HELP && wlhelp_press(&a->help, &c, a->px, a->py))
            return;
        if (!wlcard_has(&c, (int)a->px, (int)a->py)) {
            a->prompt = a->prompt == P_PICK ? P_FOLDERS : P_NONE;
            return;
        }
        if (a->prompt == P_FOLDERS) {
            struct wlsbar sb;
            folders_sbar(a, &c, &sb);
            int top = sb.top;
            if (wlsbar_press(&sb, a->px, a->py, &top, &a->fsb_grab)) {
                a->ftop = top;
                return;
            }
            for (int i = 0; i < a->nfolders; i++)
                if (folder_x(a, &c, i, a->px, a->py)) {
                    folder_remove(a, i);
                    return;
                }
        } else if (a->prompt == P_PICK) {
            a->card_err[0] = 0;
            if (a->py >= g.fy && a->py < g.fy + 26)
                wltext_click(a->field, (int)a->px - (g.fx + 8), (a->win.mods & LM_MOD_SHIFT) != 0);
            else if (g.rows && wlpicker_press(&a->pick, base, a->field, sizeof(a->field), g.fx, g.ly, g.fw, g.rows, a->px, a->py, args[1].u,
                                              (uint32_t)lm_metrics.double_click_ms) == WLPICKER_OPEN)
                pick_accept(a);
        } else if (a->prompt == P_NAME) {
            if (a->py >= c.y + 76 && a->py < c.y + 102)
                wltext_click(a->field, (int)a->px - (c.x + WLCARD_PAD + 8), (a->win.mods & LM_MOD_SHIFT) != 0);
        }
        return;
    }
    wlcard_drag_release(&a->win);
    a->fsb_grab = -1;
    if (a->prompt == P_PICK)
        wlpicker_release(&a->pick);
    if (a->prompt == P_HELP) {
        if (a->c_down < 0)
            wlhelp_release(&a->help, &c, a->px, a->py);
        a->help.grab = -1;
    }
    int down = a->c_down;
    a->c_down = -1;
    if (down >= 0 && down == k)
        card_ok(a, k);
}

static void viewer_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct vgeom g;
    viewer_geom(a, &g);
    const struct photo *p = viewing(a);
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u == 0 && a->info && a->px >= a->win.bw - INFO_W) {
            a->itop = LM_CLAMP(a->itop + (lm_fixed_to_double(args[2].f) > 0 ? 3 : -3) * (LM_FONT_H + 4), 0, LM_MAX(0, a->ih - (a->win.bh - INFO_TOP)));
            a->win.redraw = true;
            return;
        }
        if (args[1].u == 0 && a->py > TB_H && a->px < g.ix + g.iw) {
            double v = lm_fixed_to_double(args[2].f), old = a->zoom;
            a->zoom = LM_CLAMP(a->zoom * (v > 0 ? 1 / 1.25 : 1.25), 1.0, 8.0);
            /* the point under the pointer stays there */
            double cx = g.ix + g.iw / 2.0 + a->pan_x, cy = g.iy + g.ih / 2.0 + a->pan_y;
            a->pan_x += (a->px - cx) * (1 - a->zoom / old);
            a->pan_y += (a->py - cy) * (1 - a->zoom / old);
            if (a->zoom <= 1.0)
                a->pan_x = a->pan_y = 0;
        }
        a->win.redraw = true;
        return;
    }
    if (op == LM_WL_POINTER_EVT_MOTION) {
        if (a->isb_grab >= 0) {
            struct wlsbar sb;
            info_sbar(a, &sb);
            a->itop = wlsbar_drag(&sb, a->py, a->isb_grab);
        }
        if (a->pan_drag) {
            a->pan_x = a->pan_x0 + a->px - a->pan_px;
            a->pan_y = a->pan_y0 + a->py - a->pan_py;
        }
        a->win.redraw = true;
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON)
        return;
    if (args[3].u != 1) {
        a->pan_drag = false;
        a->isb_grab = -1;
        return;
    }
    if (args[2].u == 273) {
        a->menu_row = a->vk;
        row_menu(a, a->vk);
        return;
    }
    if (args[2].u != 272 || !p)
        return;
    a->win.redraw = true;
    if (a->py < TB_H && a->px < g.ix + g.iw) {
        if (fabs(a->px - g.back_x) < 20)
            view_close(a);
        else if (fabs(a->px - g.slide_x) < 20) {
            a->slide = !a->slide;
            a->slide_ms = now_ms();
        } else if (fabs(a->px - g.fav_x) < 20)
            toggle_fav(a, a->rows[a->vk]);
        else if (fabs(a->px - g.info_x) < 20)
            a->info = !a->info;
        else if (fabs(a->px - g.open_x) < 20)
            spawn_detached("mellagui-view", p->path);
        return;
    }
    if (a->info && a->px >= a->win.bw - INFO_W) {
        struct wlsbar sb;
        info_sbar(a, &sb);
        int top = sb.top;
        if (wlsbar_press(&sb, a->px, a->py, &top, &a->isb_grab)) {
            a->itop = top;
            return;
        }
        int my = map_button_y(a), x = a->win.bw - INFO_W + 20;
        if (my >= INFO_TOP && a->px >= x && a->px < x + 150 && a->py >= my && a->py < my + 28)
            show_on_map(a, p);
        return;
    }
    if (a->zoom <= 1.0 && a->px < g.ix + 80 && a->vk > 0) {
        view_step(a, -1);
        return;
    }
    if (a->zoom <= 1.0 && a->px > g.ix + g.iw - 80 && a->vk + 1 < a->nrows) {
        view_step(a, 1);
        return;
    }
    a->pan_drag = a->zoom > 1.0;
    a->pan_px = a->px;
    a->pan_py = a->py;
    a->pan_x0 = a->pan_x;
    a->pan_y0 = a->pan_y;
}

static void map_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u == 0)
            map_zoom(a, lm_fixed_to_double(args[2].f) > 0 ? -1 : 1, a->px, a->py);
        return;
    }
    if (op == LM_WL_POINTER_EVT_MOTION) {
        if (a->map_drag) {
            if (fabs(a->px - a->drag_x) + fabs(a->py - a->drag_y) > 3)
                a->map_moved = true;
            a->mcx = a->drag_cx - (a->px - a->drag_x);
            a->mcy = a->drag_cy - (a->py - a->drag_y);
        }
        a->win.redraw = true;
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON || args[2].u != 272)
        return;
    if (args[3].u != 1) {
        bool moved = a->map_moved;
        a->map_drag = a->map_moved = false;
        if (!moved) {
            int k = pin_at(a, a->px, a->py);
            if (k >= 0)
                open_place(a, k);
        }
        a->win.redraw = true;
        return;
    }
    int zx, zin, zout;
    zoom_buttons(a, &zx, &zin, &zout);
    int bx, by, bw, bh;
    body_rect(a, &bx, &by, &bw, &bh);
    if (fabs(a->px - zx) <= 17 && (fabs(a->py - zin) <= 17 || fabs(a->py - zout) <= 17)) {
        map_zoom(a, fabs(a->py - zin) <= 17 ? 1 : -1, bx + bw / 2.0, by + bh / 2.0);
        return;
    }
    uint32_t t = args[1].u;
    if (t - a->map_click_ms <= (uint32_t)lm_metrics.double_click_ms && pin_at(a, a->px, a->py) < 0) {
        map_zoom(a, 1, a->px, a->py);
        a->map_click_ms = 0;
        return;
    }
    a->map_click_ms = t;
    a->map_drag = true;
    a->map_moved = false;
    a->drag_x = a->px;
    a->drag_y = a->py;
    a->drag_cx = a->mcx;
    a->drag_cy = a->mcy;
}

static void pointer_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op == LM_WL_POINTER_EVT_ENTER) {
        a->px = lm_fixed_to_double(args[2].f);
        a->py = lm_fixed_to_double(args[3].f);
        a->has_pointer = true;
        w->redraw = true;
        return;
    }
    if (op == LM_WL_POINTER_EVT_LEAVE) {
        a->hover = -1;
        a->has_pointer = false;
        wlrail_release(&a->ran);
        w->redraw = true;
        return;
    }
    if (op == LM_WL_POINTER_EVT_MOTION) {
        a->px = lm_fixed_to_double(args[1].f);
        a->py = lm_fixed_to_double(args[2].f);
    }
    if (op == LM_WL_POINTER_EVT_BUTTON) {
        a->clip.serial = args[0].u;
        if (args[3].u != 1)
            wlrail_release(&a->ran);
    }
    if (a->prompt != P_NONE) {
        card_pointer(a, op, args);
        return;
    }
    struct wlrail L;
    rails(a, &L);
    if (op == LM_WL_POINTER_EVT_MOTION) {
        int hover = wlrail_at(&L, a->px, a->py);
        if (hover != a->hover)
            a->hover = hover;
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u == 1 && args[2].u == 272) {
        int bi = wlrail_at(&L, a->px, a->py);
        if (bi >= 0) {
            wlrail_press(&a->ran, bi, now_ms());
            press_button(a, bi);
            return;
        }
    }
    if (viewing(a)) {
        viewer_pointer(a, op, args);
        return;
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u == 1 && args[2].u == 272) {
        a->search_focus = false;
        if (a->py >= 12 && a->py < 40 && a->px >= w->bw - PAD - 260) {
            a->search_focus = true;
            wltext_end(a->filter);
            w->redraw = true;
            return;
        }
    }
    if (map_view(a) && a->py >= HEAD_H) {
        map_pointer(a, op, args);
        return;
    }
    int bx, by, bw, bh;
    body_rect(a, &bx, &by, &bw, &bh);
    struct wlsbar sb = { bx + bw - wlsbar_w(), by, wlsbar_w(), bh, content_h(a), bh, a->scroll };
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u == 0) {
            a->scroll += lm_fixed_to_double(args[2].f) > 0 ? 120 : -120;
            clamp_scroll(a);
        }
        w->redraw = true;
        return;
    }
    if (op == LM_WL_POINTER_EVT_MOTION) {
        if (a->sb_grab >= 0)
            a->scroll = wlsbar_drag(&sb, a->py, a->sb_grab);
        w->redraw = true;
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON)
        return;
    uint32_t button = args[2].u;
    if (args[3].u != 1) {
        a->sb_grab = -1;
        return;
    }
    if (button == 272) {
        int top = 0;
        int r = wlsbar_press(&sb, a->px, a->py, &top, &a->sb_grab);
        if (r == 2)
            a->scroll = top;
        if (r) {
            if (r != 1)
                a->sb_grab = -1;
            w->redraw = true;
            return;
        }
        int ox, oy, ow, oh;
        open_button(a, &ox, &oy, &ow, &oh);
        if (open_head_h(a) && a->px >= ox && a->px < ox + ow && a->py >= oy && a->py < oy + oh) {
            if (a->view == V_PEOPLE && a->person >= 0)
                open_name(a, a->person);
            else if (a->view == V_PLACES)
                back(a);
            w->redraw = true;
            return;
        }
    }
    int k = row_at(a, a->px, a->py);
    if (k < 0) {
        w->redraw = true;
        return;
    }
    a->sel = k;
    if (button == 273)
        row_menu(a, k);
    else if (button == 272)
        activate(a, k);
    w->redraw = true;
}

static void move_sel(struct app *a, int d)
{
    if (!a->nrows || map_view(a))
        return;
    a->sel = LM_CLAMP((a->sel < 0 ? (d > 0 ? -1 : a->nrows) : a->sel) + d, 0, a->nrows - 1);
    show_row(a, a->sel);
}

static int sel_cols(struct app *a)
{
    if (photo_grid(a)) {
        layout_days(a);
        return a->sec_cols;
    }
    return grid_cols(a, a->view == V_ALBUMS ? ATILE_W : PTILE_W);
}

static void card_key(struct app *a, uint32_t ks, char c)
{
    if (a->prompt == P_HELP) {
        struct wlcard hc;
        help_rect(a, &hc);
        if (ks == LM_KS_Escape || ks == LM_KS_F1 || ks == LM_KS_Return)
            a->prompt = P_NONE;
        else if (ks == LM_KS_Left || ks == LM_KS_Right)
            wlhelp_nav(&a->help, &hc, ks == LM_KS_Left ? WLHELP_LEFT : WLHELP_RIGHT, 0);
        else if (ks == LM_KS_Up || ks == LM_KS_Down)
            wlhelp_nav(&a->help, &hc, ks == LM_KS_Up ? WLHELP_UP : WLHELP_DOWN, 0);
        else if (ks == LM_KS_Page_Up || ks == LM_KS_Page_Down)
            wlhelp_nav(&a->help, &hc, ks == LM_KS_Page_Up ? WLHELP_PGUP : WLHELP_PGDN, 0);
        else if (c >= '1' && c <= '9')
            wlhelp_nav(&a->help, &hc, WLHELP_PAGE, c - '1');
        return;
    }
    if (a->prompt == P_FOLDERS) {
        if (ks == LM_KS_Escape || ks == LM_KS_Return || c == 'l')
            a->prompt = P_NONE;
        else if (c == 'a' || ks == LM_KS_Insert)
            open_pick(a);
        return;
    }
    if (a->prompt == P_NAME) {
        if (ks == LM_KS_Escape)
            a->prompt = P_NONE;
        else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
            name_accept(a);
        else if (wltext_edit(&a->clip, a->field, sizeof(a->field), ks, a->win.mods))
            a->card_err[0] = 0;
        return;
    }
    if (a->prompt == P_PICK) {
        struct pick_geom g;
        pick_geom(a, &g);
        char base[PATH_MAX];
        pick_base(base, sizeof(base));
        if (ks == LM_KS_Escape) {
            a->prompt = P_FOLDERS;
        } else if (g.rows && (wlpicker_arrow(&a->pick, ks) || ks == LM_KS_Page_Up || ks == LM_KS_Page_Down ||
                              ((ks == LM_KS_Return || ks == LM_KS_KP_Enter) && a->pick.sel >= 0))) {
            if (wlpicker_key(&a->pick, base, a->field, sizeof(a->field), g.rows, ks) == WLPICKER_OPEN)
                pick_accept(a);
            a->card_err[0] = 0;
        } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
            pick_accept(a);
        } else if (ks == LM_KS_Tab) {
            char list[160];
            int n = lm_complete_path(base, a->field, sizeof(a->field), true, list, sizeof(list));
            snprintf(a->card_err, sizeof(a->card_err), "%s", n == 0 ? tr("Nothing here starts like that") : "");
            wltext_end(a->field);
            wlpicker_typed(&a->pick);
        } else if (wltext_edit(&a->clip, a->field, sizeof(a->field), ks, a->win.mods)) {
            a->card_err[0] = 0;
            wlpicker_typed(&a->pick);
        }
    }
}

static void viewer_key(struct app *a, uint32_t ks, char c)
{
    const struct photo *p = viewing(a);
    if (ks == LM_KS_Escape || ks == LM_KS_BackSpace)
        view_close(a);
    else if (ks == LM_KS_Left || ks == LM_KS_Page_Up)
        view_step(a, -1);
    else if (ks == LM_KS_Right || ks == LM_KS_Page_Down)
        view_step(a, 1);
    else if (ks == LM_KS_Home)
        view_open(a, 0);
    else if (ks == LM_KS_End)
        view_open(a, a->nrows - 1);
    else if (c == 'f')
        toggle_fav(a, a->rows[a->vk]);
    else if (c == 'i')
        a->info = !a->info;
    else if (c == ' ') {
        a->slide = !a->slide;
        a->slide_ms = now_ms();
        say(a, a->slide ? tr("Slide show: a photo every %d seconds") : tr("Slide show stopped"), SLIDE_MS / 1000);
    } else if (c == '+' || c == '=')
        a->zoom = LM_MIN(8.0, a->zoom * 1.25);
    else if (c == '-') {
        a->zoom = LM_MAX(1.0, a->zoom / 1.25);
        if (a->zoom <= 1.0)
            a->pan_x = a->pan_y = 0;
    } else if (c == '0') {
        a->zoom = 1.0;
        a->pan_x = a->pan_y = 0;
    } else if (c == 'o' && p)
        spawn_detached("mellagui-view", p->path);
    else if (c == 'm' && p)
        show_on_map(a, p);
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op != LM_WL_KEYBOARD_EVT_KEY || args[3].u == 0)
        return;
    uint32_t ks = lm_keymap_keysym(args[2].u, w->mods);
    char txt[8];
    int tl = lm_keysym_to_utf8(ks, txt);
    txt[tl > 0 ? tl : 0] = 0;
    char c = tl == 1 ? (char)(txt[0] >= 'A' && txt[0] <= 'Z' ? txt[0] + 32 : txt[0]) : 0;
    w->redraw = true;
    if ((w->mods & LM_MOD_CTRL) && c == 'q') {
        w->running = false;
        return;
    }
    if (a->prompt != P_NONE) {
        card_key(a, ks, c);
        return;
    }
    if (viewing(a)) {
        viewer_key(a, ks, c);
        return;
    }
    if (a->search_focus) {
        if (ks == LM_KS_Escape) {
            back(a);
        } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter || ks == LM_KS_Down || ks == LM_KS_Tab) {
            a->search_focus = false;
            if (a->nrows)
                a->sel = 0;
        } else if (wltext_edit(&a->clip, a->filter, sizeof(a->filter), ks, w->mods)) {
            if (a->view == V_PLACES && !a->nplace) {
                a->view = V_PHOTOS;                                     /* (the map is not searched: the photos are) */
            }
            a->scroll = 0;
            a->sel = -1;
            view_rows(a);
        }
        return;
    }
    if (w->mods & LM_MOD_CTRL) {
        if (c == 'f') {
            a->search_focus = true;
            wltext_select_all(a->filter);
        }
        return;
    }
    if (map_view(a)) {
        int bx, by, bw, bh;
        body_rect(a, &bx, &by, &bw, &bh);
        if (c == '+' || c == '=')
            map_zoom(a, 1, bx + bw / 2.0, by + bh / 2.0);
        else if (c == '-')
            map_zoom(a, -1, bx + bw / 2.0, by + bh / 2.0);
        else if (ks == LM_KS_Left || ks == LM_KS_Right)
            a->mcx += (ks == LM_KS_Left ? -1 : 1) * bw / 4.0;
        else if (ks == LM_KS_Up || ks == LM_KS_Down)
            a->mcy += (ks == LM_KS_Up ? -1 : 1) * bh / 4.0;
        else if (c == '0')
            map_fit(a);
    }
    if (c >= '1' && c <= '5')
        press_button(a, c - '1');
    else if (c == '/') {
        a->search_focus = true;
        wltext_end(a->filter);
    } else if (c == 'l')
        open_folders(a);
    else if (ks == LM_KS_F1)
        press_button(a, B_HELP);
    else if (ks == LM_KS_F1 + 4)
        press_button(a, B_RESCAN);
    else if (ks == LM_KS_Escape || ks == LM_KS_BackSpace)
        back(a);
    else if (map_view(a))
        return;
    else if (ks == LM_KS_Left || ks == LM_KS_Right)
        move_sel(a, ks == LM_KS_Left ? -1 : 1);
    else if (ks == LM_KS_Up || ks == LM_KS_Down)
        move_sel(a, (ks == LM_KS_Up ? -1 : 1) * sel_cols(a));
    else if (ks == LM_KS_Page_Up || ks == LM_KS_Page_Down) {
        int x, y, bw, bh;
        body_rect(a, &x, &y, &bw, &bh);
        a->scroll += (ks == LM_KS_Page_Up ? -1 : 1) * (bh - 60);
        clamp_scroll(a);
    } else if (ks == LM_KS_Home) {
        a->scroll = 0;
        a->sel = a->nrows ? 0 : -1;
    } else if (ks == LM_KS_End) {
        a->sel = a->nrows - 1;
        if (a->sel >= 0)
            show_row(a, a->sel);
    } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
        activate(a, a->sel >= 0 ? a->sel : 0);
    } else if (c == 'f' && photo_grid(a) && a->sel >= 0) {
        toggle_fav(a, a->rows[a->sel]);
    } else if (c == 'n' && a->view == V_PEOPLE) {
        open_name(a, a->person >= 0 ? a->person : a->sel >= 0 ? a->rows[a->sel] : -1);
    }
}

static void global_event(struct wlwin *w, uint32_t name, const char *iface, uint32_t ver)
{
    struct app *a = w->data;
    wlclip_global(&a->clip, w, name, iface, ver);
}

/* ================================================================ main ================================================================ */

static int selftest(void)
{
    int bad = 0;
    /* a picture turned by EXIF orientation 6 (the camera held on its side) */
    struct lm_image im = { 2, 1, malloc(8) };
    im.px[0] = 1;
    im.px[1] = 2;
    lm_img_orient(&im, 6);
    if (im.w != 1 || im.h != 2 || im.px[0] != 1 || im.px[1] != 2) {
        fprintf(stderr, "selftest: orientation 6 gives %dx%d %u %u\n", im.w, im.h, im.px[0], im.px[1]);
        bad++;
    }
    lm_img_free(&im);
    /* the middle square */
    struct lm_image wide = { 4, 2, calloc(8, 4) };
    for (int y = 0; y < 2; y++)
        for (int x = 0; x < 4; x++)
            wide.px[y * 4 + x] = x == 1 || x == 2 ? 0xffffff : 0;
    uint32_t sq[4];
    if (!pt_square(&wide, 2, sq) || sq[0] != 0xffffff || sq[3] != 0xffffff) {
        fprintf(stderr, "selftest: the middle square is not the middle\n");
        bad++;
    }
    free(wide.px);
    /* the EXIF time */
    int64_t t;
    if (!parse_taken("2023:03:14 12:34:56", &t) || t != 1678797296) {
        fprintf(stderr, "selftest: EXIF time %lld\n", (long long)t);
        bad++;
    }
    /* the map */
    double x = osm_px(24.7536, 10), y = osm_py(59.4370, 10);
    if (fabs(osm_lon(x, 10) - 24.7536) > 1e-9 || fabs(osm_lat(y, 10) - 59.4370) > 1e-9 || (int)(x / 256) != 582 || (int)(y / 256) != 300) {
        fprintf(stderr, "selftest: Tallinn on the map %.3f %.3f\n", x / 256, y / 256);
        bad++;
    }
    /* grouping: two people of three faces each, and one stranger */
    float pr[7][FACEID_PRINT], sc[7] = { 0.9f, 0.8f, 0.95f, 0.9f, 0.7f, 0.85f, 0.9f };
    int grp[7];
    srandom(1);
    for (int i = 0; i < 7; i++) {
        for (int d = 0; d < FACEID_PRINT; d++)
            pr[i][d] = (float)(random() % 1000) / 4000.0f;
        int who = i < 3 ? 0 : i < 6 ? 1 : 2;
        for (int d = 0; d < 8; d++)
            pr[i][who * 8 + d] += 3.0f;
        normalise(pr[i]);
    }
    int ng = pf_group((const float (*)[FACEID_PRINT])pr, sc, 7, grp);
    if (ng != 3 || grp[0] != grp[1] || grp[1] != grp[2] || grp[3] != grp[4] || grp[4] != grp[5] || grp[0] == grp[3] || grp[6] != 2) {
        fprintf(stderr, "selftest: %d groups: %d %d %d / %d %d %d / %d\n", ng, grp[0], grp[1], grp[2], grp[3], grp[4], grp[5], grp[6]);
        bad++;
    }
    char b[700];
    float back[FACEID_PRINT];
    pf_print_enc(pr[3], b);
    if (!pf_print_dec(b, back) || memcmp(back, pr[3], sizeof(back))) {
        fprintf(stderr, "selftest: a print does not come back from base64\n");
        bad++;
    }
    /* a PNG's size from its header */
    static const uint8_t png[24] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R', 0, 0, 1, 44, 0, 0, 0, 200 };
    int w = 0, h = 0;
    if (!header_size(png, sizeof(png), &w, &h) || w != 300 || h != 200) {
        fprintf(stderr, "selftest: PNG size %dx%d\n", w, h);
        bad++;
    }
    printf("mellagui-photos selftest %s\n", bad ? "FAILED" : "ok");
    return bad ? 1 : 0;
}

int main(int argc, char **argv)
{
    int win_w = 1120, win_h = 760;
    enum view view = V_PHOTOS;
    for (int i = 1; i < argc; i++) {
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(argv[i], "--selftest"))
            return selftest();
        if (!strcmp(argv[i], "--size") && v && sscanf(v, "%dx%d", &win_w, &win_h) == 2 && win_w >= 300 && win_h >= 300) {
            i++;
        } else if (!strcmp(argv[i], "--view") && v) {
            view = !strcmp(v, "albums") ? V_ALBUMS : !strcmp(v, "people") ? V_PEOPLE : !strcmp(v, "places") ? V_PLACES : !strcmp(v, "favourites") ? V_FAVS : V_PHOTOS;
            i++;
        } else {
            fprintf(stderr, "usage: mellagui-photos [--size WxH] [--view photos|albums|people|places|favourites] | --selftest\n");
            return 2;
        }
    }
    wlwin_hidpi();
    lm_theme_load_env();
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_DFL);                                           /* (a parent that ignored it: the map's curl is waited for) */
    g_dump = getenv("MELLAGUI_PHOTOS_DUMP");
    static struct app a;
    a.hover = -1;
    a.album = a.person = -1;
    a.sel = -1;
    a.vk = -1;
    a.sb_grab = -1;
    a.fsb_grab = -1;
    a.isb_grab = -1;
    a.c_hover = a.c_down = -1;
    a.menu_row = -1;
    a.name_person = -1;
    a.exif_of = -1;
    a.zoom = 1.0;
    a.sec_cols = -1;
    const char *fo = getenv("MELLAGUI_PHOTOS_FACES");
    a.faces_on = !(fo && (!strcmp(fo, "no") || !strcmp(fo, "off") || !strcmp(fo, "0")));
    conf_load(&a);
    favs_load(&a);
    names_load(&a);
    if (a.faces_on)
        pf_load(seen_load_one, &a);
    cache_load(&a);
    attach(&a);
    people_build(&a);
    wlrail_init(&a.ran);
    wlhelp_init(&a.help, HELP, WLHELP_N(HELP));
    wlpicker_init(&a.pick, no_files);
    static const struct wlwin_ops ops = { .paint = paint, .global = global_event, .pointer = pointer_event, .keyboard = keyboard_event, .menu = menu_event };
    if (wlwin_connect(&a.win, "mellagui-photos", &ops, &a) < 0)
        return 1;
    wlclip_attach(&a.clip, &a.win);
    if (wlwin_open(&a.win, N_("Photos"), "mellagui.photos", win_w, win_h, 640, 480) < 0)
        return 1;
    set_view(&a, view);
    scan_start(&a);
    bool cam_named = false;
    while (a.win.running) {
        if (!wlwin_step(&a.win, 0))
            break;
        int64_t now = now_ms();
        scan_step(&a);
        if (faces_take(&a))
            a.win.redraw = true;
        if (!cam_named && a.faces_on && pf_camera_people()) {           /* the cameras' people came: they name groups */
            cam_named = true;
            if (pf_camera_people()->n) {
                people_build(&a);
                a.win.redraw = true;
            }
        }
        if (pt_fresh())
            a.win.redraw = true;
        if (osm_poll())
            a.win.redraw = true;
        if (a.slide && viewing(&a) && now - a.slide_ms >= SLIDE_MS) {
            a.slide_ms = now;
            view_step(&a, 1);
        }
        if (a.msg[0] && now - a.msg_ms >= 4000 && now - a.msg_ms < 4300)
            a.win.redraw = true;
        struct wlrail L;
        rails(&a, &L);
        int timeout = wlrail_loop(&a.win, &a.ran, &L, a.hover, -1);
        int want = a.scan.on ? 1 : (pt_busy() || osm_busy()) ? 30 : a.faces_on && pf_left() > 0 ? 250 : a.slide ? 200 : 5000;
        if (a.msg[0] && now - a.msg_ms < 4300)
            want = LM_MIN(want, 300);
        if (timeout < 0 || timeout > want)
            timeout = want;
        struct pollfd pf = { .fd = wlc_fd(a.win.c), .events = POLLIN };
        timeout = wlwin_watch_timeout(&a.win, timeout);
        if (!a.win.redraw && poll(&pf, 1, timeout) < 0 && errno != EINTR)
            break;
    }
    return 0;
}
