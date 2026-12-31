/*
 * mellagui-music - the music of this computer's folders: albums with their covers, artists, all the songs, a play queue and playlists.
 *
 *   mellagui-music [--size WxH] [--view albums|artists|songs|queue|playlists] [FILE ...]
 *   mellagui-music --remote play-pause|play|pause|next|previous|stop       to the player that runs (the media keys: wm.c sends them here)
 *   mellagui-music --selftest
 *
 * The library: the folders of music.conf (`folder = PATH`, as many as wanted; none written = $XDG_MUSIC_DIR or ~/Music), walked a little at a
 * time between the frames (the window never waits for a disk); what every file says of itself is read by musictags.c (no ffmpeg) and kept in
 * $XDG_CACHE_HOME/mellagui/music/library.tsv, so that a file whose size and time are the same is not read again. A folder mounted from the
 * network is a folder like any other.
 *
 * Playing: tvplay.c without a picture (one ffmpeg, the sound through this program to pw-cat / paplay / aplay: the volume changes at once and
 * the level shows). Seeking starts ffmpeg again at that place (-ss), pausing stops it and remembers the place. A song is heard to its end
 * (tvplay's drain) before the next one starts.
 *
 * One player: a second `mellagui-music FILE` hands the files to the first through $XDG_RUNTIME_DIR/mellagui-music.sock and ends; so does
 * --remote. $MELLAGUI_MUSIC_DUMP=FILE writes the state after every paint (tests).
 *
 * Keys: 1 albums, 2 artists, 3 songs, 4 queue, 5 playlists, Ctrl+F or / search, Space play / pause, Ctrl+Left / Right previous / next song,
 * Left / Right 10 seconds back / on (Shift too in the albums' grid), + / - volume, S shuffle, R repeat, L folders, F5 read the folders
 * again, Ctrl+S save the queue as a playlist, Delete (queue: the song; playlists: the playlist), Esc back, F1 help, Ctrl+Q.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "ffaudio.h"
#include "deskcard.h"
#include "font.h"
#include "img.h"
#include "jpegenc.h"
#include "keymap.h"
#include "mediakeys.h"
#include "metrics.h"
#include "musictags.h"
#include "netstream.h"
#include "netstream_url.h"
#include "pathcomp.h"
#include "protocol.h"
#include "sftp.h"
#include "smbfs.h"
#include "theme.h"
#include "tvplay.h"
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
#include "cliutil.h"
#include "../src/lang.h"

#define BAR_H 92                        /* the player at the bottom */
#define HEAD_H 52                       /* the search field and the view's title */
#define PAD 16
#define ROW_H 28
#define TILE 160                        /* an album's cover in the grid */
#define TILE_W (TILE + 22)
#define TILE_H (TILE + 58)
#define THUMB 192                       /* the covers are kept this big (they are drawn at TILE, sharper on a hidpi screen) */
#define SCAN_MS 12                      /* the library is read this long a turn */
#define MAX_FOLDERS 16
#define SEEK_STEP 10.0

enum view { V_ALBUMS, V_ARTISTS, V_SONGS, V_QUEUE, V_LISTS, V_COUNT };
enum { B_ALBUMS, B_ARTISTS, B_SONGS, B_QUEUE, B_LISTS, B_FOLDERS, B_RESCAN, B_CARD, B_HELP, B_COUNT };
enum prompt { P_NONE, P_FOLDERS, P_PICK, P_SAVE, P_DELETE, P_HELP, P_NETADD, P_NETUSER, P_PASS };
enum repeat { REP_OFF, REP_ALL, REP_ONE };
enum sortkey { S_ARTIST, S_TITLE, S_ALBUM, S_YEAR, S_TIME };

struct song {
    char *path, *title, *artist, *album, *aartist, *genre;
    int track, disc, year;
    uint32_t ms;
    int64_t mtime, size;
    bool cover;
    char format[8];
    int album_ix;
};

struct album {
    char *name, *artist;                /* the album's artist: its tag, else the one artist of its songs, else "Various artists" */
    int year;
    int *songs, n;                      /* in disc / track order */
    uint32_t ms;
    struct lm_image thumb;              /* THUMB x THUMB, px NULL = none (yet) */
    int thumb_state;                    /* 0 not tried, 1 there, 2 there is none */
};

struct artist {
    char *name;
    int nsongs, nalbums;
};

struct library {
    struct song *s;
    int n, cap;
    struct album *a;
    int na;
    struct artist *ar;
    int nar;
};

struct qitem {                          /* a song of the queue: a copy, so that it outlives a new reading of the library (and a file from elsewhere) */
    char *path, *title, *artist, *album;
    uint32_t ms;
};

struct scan {                           /* the folders being walked */
    bool on;
    char **dirs;                        /* still to read */
    int nd, cap;
    struct library lib;                 /* what was found so far */
    int files, read;                    /* sound files seen; of them read (not taken from the cache) */
    int64_t started_ms, shown_ms;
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
    struct song *cache;                 /* library.tsv, sorted by path */
    int ncache;
    struct scan scan;
    char folders[MAX_FOLDERS][PATH_MAX];
    int nfolders;
    bool folders_set;                   /* music.conf names its folders (maybe none) */
    /* the network folders (smb://, read by a thread: see "network folders") */
    struct netjob *nj;                  /* the reading that runs (NULL none) */
    bool nj_restart;                    /* the folders changed meanwhile: read again when it ends */
    struct {
        char folder[PATH_MAX];
        int code;                       /* enum smbfs_code of the last reading */
        char why[120];
    } notes[MAX_FOLDERS];
    int nnotes;
    char ask_folder[PATH_MAX];          /* a folder whose server wants a login (asked when the reading ends) */
    char asked[MAX_FOLDERS][200];       /* user@host whose login was not given this run (not asked again) */
    int nasked;
    char login_folder[PATH_MAX];        /* the folder the P_NETUSER / P_PASS card is for */
    struct netplay *np;                 /* a helper being started for a song */
    char net_for[PATH_MAX];             /* the network song that has (or waits for) a helper */
    char net_url[PATH_MAX];             /* its address ("" = not yet) */
    int net_hold;                       /* a connection that keeps the helper running */
    bool net_wait;                      /* play it from net_at when the address comes */
    double net_at;
    /* what is shown */
    char filter[128];
    bool search_focus;
    char artist_only[200];              /* the albums of one artist ("" = all) */
    int album;                          /* the album opened (-1 = the grid) */
    int list;                           /* the playlist opened (-1 = the list of them) */
    int scroll, scroll_max, sb_grab;
    int ftop, fsb_grab;                 /* the folders card's list: its first row shown, the held scroll bar */
    int sel;                            /* the chosen row / tile (-1 none) */
    int *rows, nrows, rows_cap;         /* the songs / albums / artists the view shows, in order */
    enum sortkey sort;
    bool sort_desc;
    uint32_t click_ms;
    int click_row;
    /* playlists */
    char **lists;
    int nlists;
    struct qitem *lsongs;               /* the songs of the playlist opened */
    int nlsongs;
    /* the queue and the player */
    struct qitem *q;
    int nq, qcap;
    int qcur;                           /* the song playing / paused (-1 none) */
    int *order;                         /* the order songs are played in (shuffle) */
    bool shuffle;
    enum repeat repeat;
    struct tvplay *pl;
    double base;                        /* where in the song the ffmpeg that runs started */
    char gap_path[PATH_MAX];            /* the next song given to the player to follow without a gap (tvplay_append), "" = none */
    /* the desktop card (mellagui-gadget music): what plays, in $XDG_RUNTIME_DIR/mellagui-music.now (+ .cover.ppm) */
    char now_sig[PATH_MAX + 64];        /* what the file says now (written again when it changes) */
    double now_pos;                     /* the place it said, and when (CLOCK_REALTIME ms) */
    int64_t now_at;
    int cover_serial, cover_of;         /* the cover file's number, and the song it is of (-2 = none written) */
    bool card_on;
    int64_t card_ms;
    int seg_seen;                       /* tvplay_segment() last looked at */
    bool paused;
    double paused_at;
    int volume;
    bool seek_drag;
    int failed_row;                     /* songs that would not play in a row (stop after all of them) */
    bool adding_next;                   /* q_add: the songs go right after the one playing in the shuffled order too */
    int added;                          /* (how many of them so far) */
    int64_t meter_ms, tick_ms;          /* when the level and the time were last painted */
    int64_t next_at;                    /* after a song that failed: the next one starts then */
    struct lm_image now_cover;          /* the cover of the song playing (THUMB, px NULL = none) */
    int now_cover_of;                   /* for which queue entry */
    /* the cards */
    struct wlhelp help;
    int c_hover, c_down;
    char field[PATH_MAX];
    struct wlpicker pick;
    char card_err[160];
    int del_list;
    /* the remote */
    int rfd;
    char sock_path[108];
    /* no window: the music goes on and the card drives it (see "the session") */
    bool want_bg;                       /* the window was closed while music plays and the card is on the desktop */
    bool want_show;                     /* (no window) the card asked for it */
    bool scanned;                       /* the library was read once in this process */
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

/* ================================================================ files and folders ================================================================ */

static void conf_dir(char *out, size_t n)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    if (x && *x)
        snprintf(out, n, "%s/mellagui", x);
    else
        snprintf(out, n, "%s/.config/mellagui", home ? home : "/tmp");
}

static void cache_dir(char *out, size_t n)
{
    const char *x = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
    if (x && *x)
        snprintf(out, n, "%s/mellagui/music", x);
    else
        snprintf(out, n, "%s/.cache/mellagui/music", home ? home : "/tmp");
}

static void lists_dir(char *out, size_t n)
{
    char d[PATH_MAX];
    conf_dir(d, sizeof(d));
    snprintf(out, n, "%.4000s/playlists", d);
}

/* $XDG_MUSIC_DIR (user-dirs.dirs), else ~/Music */
static void default_folder(char *out, size_t n)
{
    const char *home = getenv("HOME");
    const char *env = getenv("XDG_MUSIC_DIR");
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
    FILE *f = fopen(path, "r");
    snprintf(out, n, "%s/Music", home ? home : "");
    if (!f)
        return;
    char line[PATH_MAX];
    while (fgets(line, sizeof(line), f)) {
        char *v = strstr(line, "XDG_MUSIC_DIR=\"");
        if (v != line)
            continue;
        v += 15;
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
    char d[PATH_MAX - 16], path[PATH_MAX];
    conf_dir(d, sizeof(d));
    snprintf(path, sizeof(path), "%s/music.conf", d);
    a->volume = 100;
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
            } else if (!strcmp(k, "volume")) {
                a->volume = LM_CLAMP(atoi(v), 0, 150);
            } else if (!strcmp(k, "shuffle")) {
                a->shuffle = !strcmp(v, "yes");
            } else if (!strcmp(k, "repeat")) {
                a->repeat = !strcmp(v, "all") ? REP_ALL : !strcmp(v, "one") ? REP_ONE : REP_OFF;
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
    char d[PATH_MAX - 16], path[PATH_MAX], tmp[PATH_MAX + 8];
    conf_dir(d, sizeof(d));
    cli_make_dirs(d);
    snprintf(path, sizeof(path), "%s/music.conf", d);
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    fprintf(f, "# mellagui-music\n");
    if (a->folders_set) {
        for (int i = 0; i < a->nfolders; i++)
            fprintf(f, "folder = %s\n", a->folders[i]);
        if (!a->nfolders)
            fprintf(f, "folders = none\n");
    }
    fprintf(f, "volume = %d\nshuffle = %s\nrepeat = %s\n", a->volume, a->shuffle ? "yes" : "no", a->repeat == REP_ALL ? "all" : a->repeat == REP_ONE ? "one" : "off");
    if (fclose(f) == 0)
        rename(tmp, path);
}

/* ================================================================ the library ================================================================ */

static void song_free(struct song *s)
{
    free(s->path);
    free(s->title);
    free(s->artist);
    free(s->album);
    free(s->aartist);
    free(s->genre);
}

static void lib_clear(struct library *l)
{
    for (int i = 0; i < l->n; i++)
        song_free(&l->s[i]);
    free(l->s);
    for (int i = 0; i < l->na; i++) {
        free(l->a[i].name);
        free(l->a[i].artist);
        free(l->a[i].songs);
        lm_img_free(&l->a[i].thumb);
    }
    free(l->a);
    for (int i = 0; i < l->nar; i++)
        free(l->ar[i].name);
    free(l->ar);
    memset(l, 0, sizeof(*l));
}

static struct song *lib_add(struct library *l)
{
    if (l->n == l->cap) {
        int cap = l->cap ? l->cap * 2 : 256;
        struct song *s = realloc(l->s, (size_t)cap * sizeof(*s));
        if (!s)
            return NULL;
        l->s = s;
        l->cap = cap;
    }
    struct song *s = &l->s[l->n++];
    memset(s, 0, sizeof(*s));
    return s;
}

static const char *song_name(const struct song *s)
{
    if (s->title[0])
        return s->title;
    const char *sl = strrchr(s->path, '/');
    return sl ? sl + 1 : s->path;
}

static const char *song_aartist(const struct song *s) { return s->aartist[0] ? s->aartist : s->artist; }

static void folder_of(const char *path, char *out, size_t n)
{
    snprintf(out, n, "%s", path);
    char *sl = strrchr(out, '/');
    if (sl)
        *sl = 0;
}

static int cmp_song_in_album(const void *x, const void *y, void *ctx)
{
    const struct song *S = ctx;
    const struct song *a = &S[*(const int *)x], *b = &S[*(const int *)y];
    if (a->disc != b->disc)
        return a->disc - b->disc;
    if (a->track != b->track)
        return (a->track ? a->track : 9999) - (b->track ? b->track : 9999);
    return strcmp(a->path, b->path);
}

static const struct song *g_sort_songs;

static int cmp_album_key(const void *x, const void *y)
{
    const struct song *a = &g_sort_songs[*(const int *)x], *b = &g_sort_songs[*(const int *)y];
    int c = strcasecmp(a->album, b->album);
    if (c)
        return c;
    char fa[PATH_MAX], fb[PATH_MAX];
    folder_of(a->path, fa, sizeof(fa));
    folder_of(b->path, fb, sizeof(fb));
    return strcmp(fa, fb);
}

static int cmp_album_show(const void *x, const void *y)
{
    const struct album *a = x, *b = y;
    int c = strcasecmp(a->artist, b->artist);
    if (c)
        return c;
    if (a->year != b->year)
        return a->year - b->year;
    return strcasecmp(a->name, b->name);
}

static int cmp_artist(const void *x, const void *y) { return strcasecmp(((const struct artist *)x)->name, ((const struct artist *)y)->name); }

/* Albums: the songs with the same album name in the same folder (a record whose songs have different artists stays one album); songs without
 * an album name make one album of their folder. Then the artists. */
static void lib_group(struct library *l)
{
    for (int i = 0; i < l->na; i++) {
        free(l->a[i].name);
        free(l->a[i].artist);
        free(l->a[i].songs);
        lm_img_free(&l->a[i].thumb);
    }
    free(l->a);
    l->a = NULL;
    l->na = 0;
    for (int i = 0; i < l->nar; i++)
        free(l->ar[i].name);
    free(l->ar);
    l->ar = NULL;
    l->nar = 0;
    if (!l->n)
        return;
    int *idx = malloc((size_t)l->n * sizeof(int));
    l->a = calloc((size_t)l->n, sizeof(struct album));
    if (!idx || !l->a) {
        free(idx);
        return;
    }
    for (int i = 0; i < l->n; i++)
        idx[i] = i;
    g_sort_songs = l->s;
    qsort(idx, (size_t)l->n, sizeof(int), cmp_album_key);
    for (int i = 0; i < l->n;) {
        int j = i + 1;
        while (j < l->n && cmp_album_key(&idx[i], &idx[j]) == 0)
            j++;
        struct album *al = &l->a[l->na];
        al->n = j - i;
        al->songs = malloc((size_t)al->n * sizeof(int));
        if (!al->songs)
            break;
        memcpy(al->songs, idx + i, (size_t)al->n * sizeof(int));
        qsort_r(al->songs, (size_t)al->n, sizeof(int), cmp_song_in_album, l->s);
        const struct song *f = &l->s[al->songs[0]];
        char folder[PATH_MAX];
        folder_of(f->path, folder, sizeof(folder));
        const char *base = strrchr(folder, '/');
        al->name = dupe(f->album[0] ? f->album : base ? base + 1 : folder);
        const char *art = NULL;
        bool same = true;
        for (int k = 0; k < al->n; k++) {
            const struct song *s = &l->s[al->songs[k]];
            if (s->aartist[0] && !art)
                art = s->aartist;
            if (k && strcasecmp(s->artist, l->s[al->songs[0]].artist))
                same = false;
            al->year = LM_MAX(al->year, s->year);
            al->ms += s->ms;
        }
        if (!art)
            art = same ? f->artist : tr("Various artists");
        if (!art[0])
            art = tr("Unknown artist");
        al->artist = dupe(art);
        l->na++;
        i = j;
    }
    free(idx);
    qsort(l->a, (size_t)l->na, sizeof(struct album), cmp_album_show);
    for (int i = 0; i < l->na; i++)
        for (int k = 0; k < l->a[i].n; k++)
            l->s[l->a[i].songs[k]].album_ix = i;
    /* the artists: an album's artist and every song's own (a hash of their names, so that a big library is quick) */
    size_t hn = 64;
    while (hn < (size_t)l->n * 4)
        hn *= 2;
    int *hash = malloc(hn * sizeof(int));
    l->ar = calloc((size_t)l->n * 2 + 1, sizeof(struct artist));
    int *seen = calloc((size_t)l->n * 2 + 1, sizeof(int));          /* the last album an artist was counted for, + 1 */
    if (!hash || !l->ar || !seen) {
        free(hash);
        free(seen);
        return;
    }
    for (size_t i = 0; i < hn; i++)
        hash[i] = -1;
    for (int ai = 0; ai < l->na; ai++) {
        const struct album *al = &l->a[ai];
        for (int k = -1; k < al->n; k++) {
            const struct song *s = k >= 0 ? &l->s[al->songs[k]] : NULL;
            const char *names[2] = { s ? s->artist : al->artist, s ? s->aartist : "" };
            for (int m = 0; m < 2; m++) {
                const char *nm = names[m];
                if (!nm[0] || (m == 1 && !strcasecmp(names[0], names[1])) || (!s && (!strcmp(nm, "Various artists") || !strcmp(nm, "Unknown artist"))))
                    continue;
                unsigned h = 5381;
                for (const char *p = nm; *p; p++)
                    h = h * 33 + (unsigned)(*p >= 'A' && *p <= 'Z' ? *p + 32 : (unsigned char)*p);
                size_t slot = h & (hn - 1);
                while (hash[slot] >= 0 && strcasecmp(l->ar[hash[slot]].name, nm))
                    slot = (slot + 1) & (hn - 1);
                if (hash[slot] < 0) {
                    hash[slot] = l->nar;
                    l->ar[l->nar++].name = dupe(nm);
                }
                int f = hash[slot];
                if (s && m == 0)
                    l->ar[f].nsongs++;
                if (seen[f] != ai + 1) {
                    seen[f] = ai + 1;
                    l->ar[f].nalbums++;
                }
            }
        }
    }
    free(hash);
    free(seen);
    qsort(l->ar, (size_t)l->nar, sizeof(struct artist), cmp_artist);
}

/* ---- the cache: one line a file, tab separated ---- */

static void clean_field(char *s)
{
    for (; *s; s++)
        if (*s == '\t' || *s == '\n' || *s == '\r')
            *s = ' ';
}

static void cache_save(const struct library *l)
{
    char d[PATH_MAX - 32], path[PATH_MAX], tmp[PATH_MAX + 8];
    cache_dir(d, sizeof(d));
    cli_make_dirs(d);
    snprintf(path, sizeof(path), "%s/library.tsv", d);
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    fprintf(f, "# mellagui-music library 1\n");
    for (int i = 0; i < l->n; i++) {
        const struct song *s = &l->s[i];
        char *v[6] = { s->path, s->title, s->artist, s->album, s->aartist, s->genre };
        for (int k = 0; k < 6; k++)
            clean_field(v[k]);
        fprintf(f, "%s\t%lld\t%lld\t%u\t%d\t%d\t%d\t%d\t%s\t%s\t%s\t%s\t%s\t%s\n", s->path, (long long)s->mtime, (long long)s->size, s->ms, s->track, s->disc,
                s->year, s->cover, s->format, s->title, s->artist, s->album, s->aartist, s->genre);
    }
    if (fclose(f) == 0)
        rename(tmp, path);
}

static int cmp_song_path(const void *x, const void *y) { return strcmp(((const struct song *)x)->path, ((const struct song *)y)->path); }

static void cache_load(struct app *a)
{
    char d[PATH_MAX - 32], path[PATH_MAX];
    cache_dir(d, sizeof(d));
    snprintf(path, sizeof(path), "%s/library.tsv", d);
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
        char *fld[14];
        int n = 0;
        for (char *p = line; n < 14;) {
            fld[n++] = p;
            char *t = strchr(p, '\t');
            if (!t)
                break;
            *t = 0;
            p = t + 1;
        }
        if (n < 14)
            continue;
        struct song *s = lib_add(&l);
        if (!s)
            break;
        s->path = dupe(fld[0]);
        s->mtime = strtoll(fld[1], NULL, 10);
        s->size = strtoll(fld[2], NULL, 10);
        s->ms = (uint32_t)strtoul(fld[3], NULL, 10);
        s->track = atoi(fld[4]);
        s->disc = atoi(fld[5]);
        s->year = atoi(fld[6]);
        s->cover = atoi(fld[7]) != 0;
        snprintf(s->format, sizeof(s->format), "%s", fld[8]);
        s->title = dupe(fld[9]);
        s->artist = dupe(fld[10]);
        s->album = dupe(fld[11]);
        s->aartist = dupe(fld[12]);
        s->genre = dupe(fld[13]);
    }
    free(line);
    fclose(f);
    /* the cache is also the library until the folders have been read */
    a->lib = l;
    lib_group(&a->lib);
}

static const struct song *cache_find(const struct app *a, const char *path)
{
    struct song key = { .path = (char *)path };
    return a->ncache ? bsearch(&key, a->cache, (size_t)a->ncache, sizeof(struct song), cmp_song_path) : NULL;
}

/* ---- walking the folders, a little at a time ---- */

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

static struct song song_copy(const struct song *o)
{
    struct song n = *o;
    n.path = dupe(o->path);
    n.title = dupe(o->title);
    n.artist = dupe(o->artist);
    n.album = dupe(o->album);
    n.aartist = dupe(o->aartist);
    n.genre = dupe(o->genre);
    return n;
}

/* the library that is shown is what a new reading compares the files with */
static void cache_from_lib(struct app *a)
{
    if (a->cache)
        return;
    a->cache = malloc((size_t)(a->lib.n ? a->lib.n : 1) * sizeof(struct song));
    if (!a->cache)
        return;
    for (int i = 0; i < a->lib.n; i++)
        a->cache[i] = song_copy(&a->lib.s[i]);
    a->ncache = a->lib.n;
    qsort(a->cache, (size_t)a->ncache, sizeof(struct song), cmp_song_path);
}

static void net_begin(struct app *a);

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
        if (!smbfs_is_url(a->folders[i]))
            scan_push(s, a->folders[i]);
    net_begin(a);
    s->on = true;
    s->started_ms = s->shown_ms = now_ms();
    a->win.redraw = true;
}

static void view_rows(struct app *a);
static bool net_busy(struct app *a);
static void ask_login(struct app *a, const char *folder);

static void scan_done(struct app *a)
{
    struct scan *s = &a->scan;
    s->on = false;
    /* the old library's covers that were made are kept for the albums of the same name */
    struct library old = a->lib;
    a->lib = s->lib;
    memset(&s->lib, 0, sizeof(s->lib));
    lib_group(&a->lib);
    for (int i = 0; i < a->lib.na; i++)
        for (int j = 0; j < old.na; j++)
            if (old.a[j].thumb_state && !strcmp(old.a[j].name, a->lib.a[i].name) && !strcmp(old.a[j].artist, a->lib.a[i].artist) &&
                !(old.a[j].thumb_state == 2 && old.a[j].n && smbfs_is_url(old.s[old.a[j].songs[0]].path))) {   /* (a network cover may have been made since) */
                a->lib.a[i].thumb = old.a[j].thumb;
                a->lib.a[i].thumb_state = old.a[j].thumb_state;
                old.a[j].thumb = (struct lm_image){ 0 };
                old.a[j].thumb_state = 0;
                break;
            }
    if (a->album >= 0) {                                                /* the album opened: the same one in the new library */
        const char *name = a->album < old.na ? old.a[a->album].name : "";
        a->album = -1;
        for (int i = 0; i < a->lib.na && old.na; i++)
            if (!strcmp(a->lib.a[i].name, name))
                a->album = i;
    }
    lib_clear(&old);
    cache_save(&a->lib);
    for (int i = 0; i < a->ncache; i++)
        song_free(&a->cache[i]);
    free(a->cache);
    a->cache = NULL;
    a->ncache = 0;
    view_rows(a);
    a->win.redraw = true;
    if (a->ask_folder[0] && (a->prompt == P_NONE || a->prompt == P_FOLDERS)) {
        char f[PATH_MAX];
        snprintf(f, sizeof(f), "%s", a->ask_folder);
        ask_login(a, f);
    }
    a->ask_folder[0] = 0;
}

static void scan_file(struct app *a, const char *path, const struct stat *st)
{
    struct scan *s = &a->scan;
    s->files++;
    const struct song *c = cache_find(a, path);
    struct song *n = lib_add(&s->lib);
    if (!n)
        return;
    if (c && c->mtime == (int64_t)st->st_mtime && c->size == (int64_t)st->st_size) {
        *n = song_copy(c);
        return;
    }
    struct mtags t;
    if (!mtags_read(path, &t))
        memset(&t, 0, sizeof(t));
    s->read++;
    n->path = dupe(path);
    n->title = dupe(t.title);
    n->artist = dupe(t.artist);
    n->album = dupe(t.album);
    n->aartist = dupe(t.albumartist);
    n->genre = dupe(t.genre);
    n->track = t.track;
    n->disc = t.disc;
    n->year = t.year;
    n->ms = t.duration_ms;
    n->cover = t.cover;
    snprintf(n->format, sizeof(n->format), "%s", t.format);
    n->mtime = (int64_t)st->st_mtime;
    n->size = (int64_t)st->st_size;
}

/* Reads for about SCAN_MS; true when something changed on the screen. */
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
                } else if (S_ISREG(st.st_mode) && mtags_name_ok(e->d_name)) {
                    scan_file(a, p, &st);
                }
            }
            closedir(d);
            for (int i = nsub - 1; i >= 0; i--) {                       /* (a stack: the sub folders are read in name order... near enough) */
                if (s->nd < 100000)
                    scan_push(s, sub[i]);
                free(sub[i]);
            }
            free(sub);
        }
        free(dir);
    }
    if (!s->nd && !net_busy(a)) {
        scan_done(a);
        return true;
    }
    if (!a->lib.n && s->lib.n && now_ms() - s->started_ms > 1000) {     /* the first time: what was found so far shows already */
        s->started_ms = now_ms();
        struct library part = { 0 };
        for (int i = 0; i < s->lib.n; i++) {
            struct song *n = lib_add(&part);
            if (!n)
                break;
            *n = song_copy(&s->lib.s[i]);
        }
        lib_clear(&a->lib);
        a->lib = part;
        lib_group(&a->lib);
        view_rows(a);
    }
    if (now_ms() - s->shown_ms > 300) {                                 /* the count of files on the screen, not every turn */
        s->shown_ms = now_ms();
        a->win.redraw = true;
    }
    return true;
}

/* ================================================================ covers ================================================================ */

/* the middle square of src, made size x size by averaging */
static bool square(const struct lm_image *src, int size, struct lm_image *out)
{
    out->px = malloc((size_t)size * (size_t)size * sizeof(uint32_t));
    if (!out->px || src->w <= 0 || src->h <= 0)
        return false;
    out->w = out->h = size;
    int side = LM_MIN(src->w, src->h), x0 = (src->w - side) / 2, y0 = (src->h - side) / 2;
    for (int y = 0; y < size; y++) {
        int sy0 = y0 + y * side / size, sy1 = LM_MAX(sy0 + 1, y0 + (y + 1) * side / size);
        for (int x = 0; x < size; x++) {
            int sx0 = x0 + x * side / size, sx1 = LM_MAX(sx0 + 1, x0 + (x + 1) * side / size);
            uint32_t r = 0, g = 0, b = 0, n = 0;
            int stepy = LM_MAX(1, (sy1 - sy0) / 4), stepx = LM_MAX(1, (sx1 - sx0) / 4);
            for (int yy = sy0; yy < sy1; yy += stepy)
                for (int xx = sx0; xx < sx1; xx += stepx) {
                    uint32_t p = src->px[(size_t)yy * (size_t)src->w + (size_t)xx];
                    r += (p >> 16) & 0xff;
                    g += (p >> 8) & 0xff;
                    b += p & 0xff;
                    n++;
                }
            out->px[(size_t)y * (size_t)size + (size_t)x] = (r / n) << 16 | (g / n) << 8 | (b / n);
        }
    }
    return true;
}

/* a picture in the song's folder: cover / folder / front / album .jpg / .png, else any picture there */
static bool folder_picture(const char *song_path, struct lm_image *img)
{
    char dir[PATH_MAX], p[PATH_MAX + 300];
    folder_of(song_path, dir, sizeof(dir));
    static const char *const names[] = { "cover", "folder", "front", "album", "Cover", N_("Folder"), "Front", "AlbumArt" };
    static const char *const ext[] = { "jpg", "jpeg", "png" };
    char err[128];
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        for (size_t k = 0; k < 3; k++) {
            snprintf(p, sizeof(p), "%s/%s.%s", dir, names[i], ext[k]);
            if (access(p, R_OK) == 0 && lm_img_load(p, img, err, sizeof(err)) == 0)
                return true;
        }
    DIR *d = opendir(dir);
    if (!d)
        return false;
    struct dirent *e;
    bool ok = false;
    while (!ok && (e = readdir(d))) {
        const char *dot = strrchr(e->d_name, '.');
        if (e->d_name[0] == '.' || !dot || (strcasecmp(dot, ".jpg") && strcasecmp(dot, ".jpeg") && strcasecmp(dot, ".png")))
            continue;
        snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
        ok = lm_img_load(p, img, err, sizeof(err)) == 0;
    }
    closedir(d);
    return ok;
}

static bool net_cover(const char *song_path, const char *album, bool embedded, struct lm_image *thumb);

static bool cover_of(const char *song_path, const char *album, bool embedded, struct lm_image *thumb)
{
    if (smbfs_is_url(song_path))
        return net_cover(song_path, album, embedded, thumb);
    struct lm_image img = { 0 };
    bool ok = (embedded && mtags_cover(song_path, &img)) || folder_picture(song_path, &img);
    if (ok)
        ok = square(&img, THUMB, thumb);
    lm_img_free(&img);
    if (!ok)
        lm_img_free(thumb);
    return ok;
}

static void album_thumb(struct app *a, int i)
{
    struct album *al = &a->lib.a[i];
    if (al->thumb_state)
        return;
    al->thumb_state = 2;
    for (int k = 0; k < al->n && al->thumb_state == 2 && k < 3; k++) {
        const struct song *s = &a->lib.s[al->songs[k]];
        if (cover_of(s->path, s->album, s->cover, &al->thumb))
            al->thumb_state = 1;
    }
}

static int cmp_str(const void *x, const void *y);

/* ================================================================ network folders ================================================================ */
/*
 * A folder of the library may be smb://[user@]host[:port]/share/dir. Such folders are walked by a thread of their own (net_thread) through
 * libsmbclient (smbfs.h): the window never waits for a server. It lists the folders, compares each sound file with the cache (size and time),
 * reads the tags of a new one in pieces (mtags_read_io), and makes the covers here: an album's stored picture or the folder's picture, cut to
 * THUMB and kept as $XDG_CACHE_HOME/mellagui/music/covers/HASH.jpg (an empty file = there is none), so the albums' grid reads only local files.
 * A folder that could not be read keeps its songs of the cache (a server that is off does not empty the library). A server that wants a login
 * asks for it in a card (the password is kept for this run only). A song plays through `mellagui-music --stream` (netstream.h): a helper that
 * gives the file out on 127.0.0.1 with byte ranges, so ffmpeg seeks in it; the window holds it while the song is the one playing.
 */

struct netjob {
    pthread_t th;
    int done, stop;                     /* atomic */
    char folders[MAX_FOLDERS][PATH_MAX];
    int n;
    const struct song *cache;           /* (read only: the window does not change it while a job runs) */
    int ncache;
    char covers[PATH_MAX];
    pthread_mutex_t mu;
    struct song *out;                   /* found, not yet taken by the window */
    int nout, cap;
    int files, read;                    /* atomic */
    int code[MAX_FOLDERS];
    char why[MAX_FOLDERS][120];
};

struct netplay {                        /* netstream_start in a thread (it waits for the server) */
    pthread_t th;
    int done;                           /* atomic */
    char path[PATH_MAX];
    struct smb_conn conn;
    struct smbfs_where where;
    bool ok;
    char url[PATH_MAX], err[200];
};

static void covers_dir(char *out, size_t n)
{
    char d[PATH_MAX - 32];
    cache_dir(d, sizeof(d));
    snprintf(out, n, "%s/covers", d);
}

static uint64_t fnv(const char *a, const char *b)
{
    uint64_t h = 1469598103934665603ull;
    for (const char *s = a; *s; s++)
        h = (h ^ (unsigned char)*s) * 1099511628211ull;
    if (b) {
        h = (h ^ '\t') * 1099511628211ull;
        for (const char *s = b; *s; s++)
            h = (h ^ (unsigned char)*s) * 1099511628211ull;
    }
    return h;
}

/* the file of an album's stored cover (folder + album) or of a folder's picture (album NULL) */
static void cover_file(const char *dir, const char *folder, const char *album, char *out, size_t n)
{
    snprintf(out, n, "%.3000s/%016llx.jpg", dir, (unsigned long long)fnv(folder, album));
}

static bool save_thumb(const char *file, const struct lm_image *img)
{
    struct lm_image t = { 0 };
    bool ok = img && img->px && square(img, THUMB, &t);
    size_t len = 0;
    uint8_t *jpg = ok ? lm_jpeg_encode_xrgb(t.px, THUMB, THUMB, THUMB * 4, 85, &len) : NULL;
    lm_img_free(&t);
    char tmp[PATH_MAX + 8];
    snprintf(tmp, sizeof(tmp), "%s.new", file);
    FILE *f = fopen(tmp, "wb");                                         /* (none: an empty file, so it is not looked for again) */
    if (f) {
        if (jpg)
            fwrite(jpg, 1, len, f);
        if (fclose(f) == 0)
            rename(tmp, file);
    }
    free(jpg);
    return jpg != NULL;
}

static ssize_t net_pread(void *ud, void *buf, size_t n, uint64_t off) { return smbfs_pread(ud, buf, n, off); }

static int cmp_cache_path(const void *k, const void *e) { return strcmp((const char *)k, ((const struct song *)e)->path); }

static void job_put(struct netjob *j, struct song *s)
{
    pthread_mutex_lock(&j->mu);
    if (j->nout == j->cap) {
        int cap = j->cap ? j->cap * 2 : 64;
        struct song *m = realloc(j->out, (size_t)cap * sizeof(*m));
        if (!m) {
            pthread_mutex_unlock(&j->mu);
            song_free(s);
            return;
        }
        j->out = m;
        j->cap = cap;
    }
    j->out[j->nout++] = *s;
    pthread_mutex_unlock(&j->mu);
}

/* one sound file of a network folder: from the cache, or its tags read; its album's cover made when there is none yet. *bare: it has no picture. */
static void net_file(struct netjob *j, const char *dir, const struct smbfs_ent *e, bool *bare)
{
    char path[PATH_MAX];
    if (snprintf(path, sizeof(path), "%s/%s", dir, e->name) >= (int)sizeof(path))
        return;
    __atomic_add_fetch(&j->files, 1, __ATOMIC_RELAXED);
    const struct song *c = j->ncache ? bsearch(path, j->cache, (size_t)j->ncache, sizeof(struct song), cmp_cache_path) : NULL;
    struct song n;
    struct smbfs_file *f = NULL;
    char err[120], cf[PATH_MAX];
    int code;
    if (c && c->mtime == e->mtime && c->size == e->size) {
        n = song_copy(c);
    } else {
        struct mtags t;
        memset(&t, 0, sizeof(t));
        f = smbfs_open(path, &code, err, sizeof(err));
        if (f) {
            struct mtags_io io = { net_pread, f, (uint64_t)smbfs_size(f), e->name };
            if (!mtags_read_io(&io, &t))
                memset(&t, 0, sizeof(t));
        }
        __atomic_add_fetch(&j->read, 1, __ATOMIC_RELAXED);
        memset(&n, 0, sizeof(n));
        n.path = dupe(path);
        n.title = dupe(t.title);
        n.artist = dupe(t.artist);
        n.album = dupe(t.album);
        n.aartist = dupe(t.albumartist);
        n.genre = dupe(t.genre);
        n.track = t.track;
        n.disc = t.disc;
        n.year = t.year;
        n.ms = t.duration_ms;
        n.cover = t.cover;
        snprintf(n.format, sizeof(n.format), "%s", t.format);
        n.mtime = e->mtime;
        n.size = e->size;
    }
    if (n.cover) {
        cover_file(j->covers, dir, n.album, cf, sizeof(cf));
        if (access(cf, F_OK) != 0) {
            if (!f)
                f = smbfs_open(path, &code, err, sizeof(err));
            struct lm_image img = { 0 };
            struct mtags_io io = { net_pread, f, (uint64_t)smbfs_size(f), e->name };
            save_thumb(cf, f && mtags_cover_io(&io, &img) ? &img : NULL);
            lm_img_free(&img);
        }
    } else {
        *bare = true;
    }
    smbfs_close(f);
    job_put(j, &n);
}

/* the picture of a folder, as folder_picture chooses it: cover / folder / front / album .jpg .jpeg .png, else any picture */
static const char *pick_picture(const struct smbfs_ent *e, int n)
{
    static const char *const names[] = { "cover", "folder", "front", "album", "albumart" };
    const char *any = NULL;
    for (size_t k = 0; k < sizeof(names) / sizeof(names[0]); k++)
        for (int i = 0; i < n; i++) {
            const char *dot = strrchr(e[i].name, '.');
            if (e[i].dir || !dot || (strcasecmp(dot, ".jpg") && strcasecmp(dot, ".jpeg") && strcasecmp(dot, ".png")))
                continue;
            if (!any)
                any = e[i].name;
            if ((size_t)(dot - e[i].name) == strlen(names[k]) && !strncasecmp(e[i].name, names[k], strlen(names[k])))
                return e[i].name;
        }
    return any;
}

static void *net_thread(void *ud)
{
    struct netjob *j = ud;
    for (int k = 0; k < j->n && !__atomic_load_n(&j->stop, __ATOMIC_RELAXED); k++) {
        char **st = malloc(sizeof(char *));
        int nst = st ? 1 : 0, cap = 1;
        if (st)
            st[0] = strdup(j->folders[k]);
        bool top = true;
        while (nst && !__atomic_load_n(&j->stop, __ATOMIC_RELAXED)) {
            char *dir = st[--nst];
            struct smbfs_ent *e = NULL;
            int n = 0;
            char err[120];
            int code = dir ? smbfs_list(dir, &e, &n, err, sizeof(err)) : SMBFS_OTHER;
            if (code != SMBFS_OK) {
                if (top || code == SMBFS_NET || code == SMBFS_NOLIB) {   /* (a folder inside that is gone or shut is left out; a lost server is not) */
                    j->code[k] = code;
                    snprintf(j->why[k], sizeof(j->why[k]), "%s", dir ? err : tr("Out of memory"));
                }
                free(dir);
                if (top || code == SMBFS_NET || code == SMBFS_NOLIB)
                    break;
                continue;
            }
            top = false;
            bool bare = false;
            for (int i = 0; i < n; i++) {
                if (e[i].dir) {
                    if (nst == cap) {
                        char **m = realloc(st, (size_t)(cap * 2) * sizeof(char *));
                        if (!m)
                            continue;
                        st = m;
                        cap *= 2;
                    }
                    char p[PATH_MAX];
                    if (snprintf(p, sizeof(p), "%s/%s", dir, e[i].name) < (int)sizeof(p) && nst < 100000)
                        st[nst++] = strdup(p);
                } else if (mtags_name_ok(e[i].name)) {
                    net_file(j, dir, &e[i], &bare);
                }
            }
            const char *pic = bare ? pick_picture(e, n) : NULL;
            char cf[PATH_MAX], pp[PATH_MAX];
            if (pic) {
                cover_file(j->covers, dir, NULL, cf, sizeof(cf));
                if (access(cf, F_OK) != 0 && snprintf(pp, sizeof(pp), "%s/%s", dir, pic) < (int)sizeof(pp)) {
                    uint8_t *data = NULL;
                    size_t len = 0;
                    struct lm_image img = { 0 };
                    char why[120];
                    bool ok = smbfs_read_all(pp, 32u << 20, &data, &len, err, sizeof(err)) == SMBFS_OK && lm_img_decode(data, len, &img, why, sizeof(why)) == 0;
                    save_thumb(cf, ok ? &img : NULL);
                    lm_img_free(&img);
                    free(data);
                }
            }
            free(e);
            free(dir);
        }
        while (nst)
            free(st[--nst]);
        free(st);
    }
    __atomic_store_n(&j->done, 1, __ATOMIC_RELEASE);
    return NULL;
}

/* the songs found so far into the reading of the window */
static void net_drain(struct app *a)
{
    struct netjob *j = a->nj;
    if (!j)
        return;
    pthread_mutex_lock(&j->mu);
    struct song *out = j->out;
    int n = j->nout;
    j->out = NULL;
    j->nout = j->cap = 0;
    pthread_mutex_unlock(&j->mu);
    for (int i = 0; i < n; i++) {
        struct song *s = a->nj_restart ? NULL : lib_add(&a->scan.lib);
        if (s)
            *s = out[i];
        else
            song_free(&out[i]);
    }
    free(out);
}

static void net_start(struct app *a)
{
    a->nj_restart = false;
    struct netjob *j = calloc(1, sizeof(*j));
    if (!j)
        return;
    for (int i = 0; i < a->nfolders; i++)
        if (smbfs_is_url(a->folders[i]))
            snprintf(j->folders[j->n++], PATH_MAX, "%s", a->folders[i]);
    if (!j->n) {
        free(j);
        return;
    }
    j->cache = a->cache;
    j->ncache = a->ncache;
    covers_dir(j->covers, sizeof(j->covers));
    cli_make_dirs(j->covers);
    pthread_mutex_init(&j->mu, NULL);
    if (pthread_create(&j->th, NULL, net_thread, j) != 0) {
        pthread_mutex_destroy(&j->mu);
        free(j);
        return;
    }
    a->nj = j;
}

/* a reading of the network folders; one at a time: one that runs is told to end and the new one starts after it */
static void net_begin(struct app *a)
{
    if (a->nj) {
        __atomic_store_n(&a->nj->stop, 1, __ATOMIC_RELAXED);
        a->nj_restart = true;
    } else {
        net_start(a);
    }
}

static void net_free(struct netjob *j)
{
    for (int i = 0; i < j->nout; i++)
        song_free(&j->out[i]);
    free(j->out);
    pthread_mutex_destroy(&j->mu);
    free(j);
}

static void net_note(struct app *a, const char *folder, int code, const char *why)
{
    int k = 0;
    while (k < a->nnotes && strcmp(a->notes[k].folder, folder))
        k++;
    if (k == a->nnotes) {
        if (!code || a->nnotes >= MAX_FOLDERS)
            return;
        a->nnotes++;
    }
    snprintf(a->notes[k].folder, sizeof(a->notes[k].folder), "%s", folder);
    a->notes[k].code = code;
    snprintf(a->notes[k].why, sizeof(a->notes[k].why), "%s", why);
}

static const char *net_why(const struct app *a, const char *folder)
{
    for (int k = 0; k < a->nnotes; k++)
        if (!strcmp(a->notes[k].folder, folder) && a->notes[k].code)
            return a->notes[k].why;
    return NULL;
}

/* true while network folders are still being read (the job is taken in when it ends) */
static bool net_busy(struct app *a)
{
    struct netjob *j = a->nj;
    if (!j)
        return false;
    net_drain(a);
    if (!__atomic_load_n(&j->done, __ATOMIC_ACQUIRE))
        return true;
    pthread_join(j->th, NULL);
    net_drain(a);
    a->nj = NULL;
    if (a->nj_restart) {                                                /* the folders changed while it read: again */
        net_free(j);
        net_start(a);
        return a->nj != NULL;
    }
    struct scan *s = &a->scan;
    s->files += j->files;
    s->read += j->read;
    /* a folder that could not be read keeps the songs it had */
    int nfound = s->lib.n;
    char **found = malloc((size_t)(nfound ? nfound : 1) * sizeof(char *));
    for (int i = 0; found && i < nfound; i++)
        found[i] = s->lib.s[i].path;
    if (found)
        qsort(found, (size_t)nfound, sizeof(char *), cmp_str);
    const char *ask = NULL;
    for (int k = 0; k < j->n; k++) {
        net_note(a, j->folders[k], j->code[k], j->why[k]);
        if (!j->code[k])
            continue;
        if (j->code[k] == SMBFS_AUTH && !ask)
            ask = j->folders[k];
        size_t pl = strlen(j->folders[k]);
        for (int i = 0; i < a->ncache; i++) {
            const struct song *c = &a->cache[i];
            const char *key = c->path;
            if (strncmp(c->path, j->folders[k], pl) || c->path[pl] != '/' || (found && bsearch(&key, found, (size_t)nfound, sizeof(char *), cmp_str)))
                continue;
            struct song *n = lib_add(&s->lib);
            if (n)
                *n = song_copy(c);
        }
    }
    free(found);
    if (ask)
        snprintf(a->ask_folder, sizeof(a->ask_folder), "%s", ask);
    net_free(j);
    return false;
}

/* the cover made for a song of a network folder (only local files are read: they were made by the thread) */
static bool net_cover(const char *song_path, const char *album, bool embedded, struct lm_image *thumb)
{
    char dir[PATH_MAX], covers[PATH_MAX], cf[PATH_MAX], err[128];
    folder_of(song_path, dir, sizeof(dir));
    covers_dir(covers, sizeof(covers));
    for (int k = embedded ? 0 : 1; k < 2; k++) {
        cover_file(covers, dir, k == 0 ? album : NULL, cf, sizeof(cf));
        struct stat st;
        struct lm_image img = { 0 };
        if (stat(cf, &st) != 0 || st.st_size == 0 || lm_img_load(cf, &img, err, sizeof(err)) != 0)
            continue;
        if (img.w == THUMB && img.h == THUMB) {
            *thumb = img;
            return true;
        }
        bool ok = square(&img, THUMB, thumb);
        lm_img_free(&img);
        if (ok)
            return true;
        lm_img_free(thumb);
    }
    return false;
}

/* ---- playing a song of a network folder ---- */

static void *stream_thread(void *ud)
{
    struct netplay *p = ud;
    p->ok = netstream_start(&p->conn, p->where.share, p->where.path, p->url, sizeof(p->url), p->err, sizeof(p->err));
    memset(p->conn.pass, 0, sizeof(p->conn.pass));
    __atomic_store_n(&p->done, 1, __ATOMIC_RELEASE);
    return NULL;
}

static void stream_release(struct app *a)
{
    if (a->net_hold >= 0)
        close(a->net_hold);
    a->net_hold = -1;
    a->net_url[0] = a->net_for[0] = 0;
    a->net_wait = false;
}

static void stream_begin(struct app *a)
{
    if (a->np || !a->net_for[0])
        return;
    struct netplay *p = calloc(1, sizeof(*p));
    if (!p)
        return;
    snprintf(p->path, sizeof(p->path), "%s", a->net_for);
    if (!smbfs_split(p->path, &p->where)) {
        free(p);
        say(a, tr("Not an address of a network drive"));
        return;
    }
    snprintf(p->conn.host, sizeof(p->conn.host), "%s", p->where.host);
    snprintf(p->conn.user, sizeof(p->conn.user), "%s", p->where.user);
    smbfs_get_password(p->where.host, p->where.user, p->conn.pass, sizeof(p->conn.pass));
    p->conn.port = p->where.port;
    p->conn.sftp = p->where.sftp;                                       /* (then share is "" and the path is from the server's root) */
    if (pthread_create(&p->th, NULL, stream_thread, p) != 0) {
        free(p);
        return;
    }
    a->np = p;
}

/* the song `path` is to play from `at`: its address is asked for (start_at plays it when it comes) */
static void stream_want(struct app *a, const char *path, double at)
{
    if (strcmp(a->net_for, path)) {
        stream_release(a);
        snprintf(a->net_for, sizeof(a->net_for), "%s", path);
    }
    a->net_at = at;
    a->net_wait = true;
    stream_begin(a);
}

static void start_at(struct app *a, double at);

static bool stream_tick(struct app *a, int64_t now)
{
    struct netplay *p = a->np;
    if (!p || !__atomic_load_n(&p->done, __ATOMIC_ACQUIRE))
        return false;
    pthread_join(p->th, NULL);
    a->np = NULL;
    bool mine = !strcmp(p->path, a->net_for);
    if (mine && p->ok) {
        snprintf(a->net_url, sizeof(a->net_url), "%s", p->url);
        a->net_hold = netstream_hold(p->url);
        if (a->net_wait && !a->paused && a->qcur >= 0 && !strcmp(a->q[a->qcur].path, p->path))
            start_at(a, a->net_at);
        a->net_wait = false;
    } else if (mine) {
        a->net_wait = false;
        a->net_for[0] = 0;
        say(a, "%s: %s", a->qcur >= 0 ? a->q[a->qcur].title : "", p->err);
        if (a->qcur >= 0 && !a->paused) {
            a->paused = true;
            a->paused_at = 0;
            if (++a->failed_row < a->nq)
                a->next_at = now + 1200;
        }
    } else {
        stream_begin(a);                                                /* (another song was chosen meanwhile) */
    }
    free(p);
    return true;
}

/* a cover nobody has: the album's name's first letter on a colour of its name */
static void no_cover(struct wlwin *w, int x, int y, int size, const char *name)
{
    static const uint32_t *const hues[8] = { &lm_theme.hue_1, &lm_theme.hue_2, &lm_theme.hue_3, &lm_theme.hue_4, &lm_theme.hue_5, &lm_theme.hue_6, &lm_theme.hue_7, &lm_theme.hue_8 };
    unsigned h = 5381;
    for (const char *p = name; *p; p++)
        h = h * 33 + (unsigned char)*p;
    uint32_t c = lm_mix_rgb(*hues[h % 8], lm_theme.background, 0.35);
    wlwin_round_fill(w, x, y, size, size, size / 16 + 2, c);
    int cx = x + size / 2, cy = y + size / 2, r = size / 9;           /* a note */
    wlwin_round_fill(w, cx - r * 2, cy + r / 2, r * 2, r * 2, r, lm_mix_rgb(c, 0xffffff, 0.6));
    wlwin_fill(w, cx - r / 3, cy - r * 3, LM_MAX(2, r / 3), r * 4, lm_mix_rgb(c, 0xffffff, 0.6));
    wlwin_fill(w, cx - r / 3, cy - r * 3, r * 2, LM_MAX(2, r / 2), lm_mix_rgb(c, 0xffffff, 0.6));
}

static void draw_cover(struct wlwin *w, int x, int y, int size, const struct lm_image *img, const char *name)
{
    if (img && img->px)
        wlwin_blit(w, x, y, size, size, img->px, img->w, img->h, img->w);
    else
        no_cover(w, x, y, size, name);
}

/* ================================================================ the queue and the player ================================================================ */

static void qitem_free(struct qitem *q)
{
    free(q->path);
    free(q->title);
    free(q->artist);
    free(q->album);
}

static void q_add(struct app *a, int at, const char *path, const char *title, const char *artist, const char *album, uint32_t ms)
{
    if (a->nq == a->qcap) {
        int cap = a->qcap ? a->qcap * 2 : 64;
        struct qitem *q = realloc(a->q, (size_t)cap * sizeof(*q));
        int *o = realloc(a->order, (size_t)cap * sizeof(int));
        if (o)
            a->order = o;
        if (!q || !o) {
            if (q)
                a->q = q;
            return;
        }
        a->q = q;
        a->qcap = cap;
    }
    at = LM_CLAMP(at, 0, a->nq);
    memmove(a->q + at + 1, a->q + at, (size_t)(a->nq - at) * sizeof(struct qitem));
    a->q[at] = (struct qitem){ dupe(path), dupe(title), dupe(artist), dupe(album), ms };
    a->nq++;
    if (a->qcur >= at && a->qcur >= 0 && a->nq > 1)
        a->qcur++;
    for (int i = 0; i < a->nq - 1; i++)                                /* the play order keeps its place for the others; the new one after the current */
        if (a->order[i] >= at)
            a->order[i]++;
    int pos = at;                                                       /* in order: where it is in the queue */
    if (a->shuffle) {                                                   /* shuffled: somewhere after the song playing (right after it: Play next) */
        pos = a->nq - 1;
        for (int i = 0; i < a->nq - 1 && a->qcur >= 0; i++)
            if (a->order[i] == a->qcur)
                pos = i + 1 + (a->adding_next ? a->added : (int)(random() % (unsigned)LM_MAX(1, a->nq - 1 - i)));
    }
    pos = LM_CLAMP(pos, 0, a->nq - 1);
    a->added++;
    memmove(a->order + pos + 1, a->order + pos, (size_t)(a->nq - 1 - pos) * sizeof(int));
    a->order[pos] = at;
}

static void q_add_song(struct app *a, int at, const struct song *s)
{
    q_add(a, at, s->path, song_name(s), s->artist, s->album, s->ms);
}

static void q_add_file(struct app *a, int at, const char *path)
{
    struct mtags t;
    if (!mtags_read(path, &t))
        memset(&t, 0, sizeof(t));
    const char *sl = strrchr(path, '/');
    q_add(a, at, path, t.title[0] ? t.title : sl ? sl + 1 : path, t.artist, t.album, t.duration_ms);
}

static void make_order(struct app *a)
{
    for (int i = 0; i < a->nq; i++)
        a->order[i] = i;
    if (!a->shuffle)
        return;
    for (int i = a->nq - 1; i > 0; i--) {
        int j = (int)(random() % (unsigned)(i + 1));
        int t = a->order[i];
        a->order[i] = a->order[j];
        a->order[j] = t;
    }
    for (int i = 0; i < a->nq && a->qcur >= 0; i++)                   /* the song playing first: the rest after it */
        if (a->order[i] == a->qcur) {
            a->order[i] = a->order[0];
            a->order[0] = a->qcur;
            break;
        }
}

static int order_pos(const struct app *a)
{
    for (int i = 0; i < a->nq; i++)
        if (a->order[i] == a->qcur)
            return i;
    return -1;
}

static void stop_ffmpeg(struct app *a)
{
    tvplay_close(a->pl);
    a->pl = NULL;
    a->gap_path[0] = 0;
    a->seg_seen = 0;
}

static double position(const struct app *a)
{
    if (a->qcur < 0)
        return 0;
    if (a->paused || !a->pl)
        return a->paused_at;
    return a->base + tvplay_heard(a->pl);
}

static void now_cover(struct app *a)
{
    if (a->now_cover_of == a->qcur)
        return;
    lm_img_free(&a->now_cover);
    a->now_cover_of = a->qcur;
    if (a->qcur < 0)
        return;
    const char *path = a->q[a->qcur].path;
    for (int i = 0; i < a->lib.na; i++)                                /* the album's cover, when the song is in the library */
        for (int k = 0; k < a->lib.a[i].n; k++)
            if (!strcmp(a->lib.s[a->lib.a[i].songs[k]].path, path)) {
                album_thumb(a, i);
                if (a->lib.a[i].thumb.px) {
                    a->now_cover.px = malloc((size_t)THUMB * THUMB * sizeof(uint32_t));
                    if (a->now_cover.px) {
                        memcpy(a->now_cover.px, a->lib.a[i].thumb.px, (size_t)THUMB * THUMB * sizeof(uint32_t));
                        a->now_cover.w = a->now_cover.h = THUMB;
                    }
                }
                return;
            }
    cover_of(path, a->q[a->qcur].album, true, &a->now_cover);
}

/* ffmpeg for the song qcur from `at` seconds */
static void start_at(struct app *a, double at)
{
    stop_ffmpeg(a);
    a->paused = false;
    a->base = at;
    a->paused_at = at;
    if (a->qcur < 0 || a->qcur >= a->nq)
        return;
    const char *path = a->q[a->qcur].path;
    if (smbfs_is_url(path)) {                                           /* a network song: through its helper, when it has one */
        if (strcmp(a->net_for, path) || !a->net_url[0]) {
            stream_want(a, path, at);
            now_cover(a);
            a->win.redraw = true;
            return;
        }
        path = a->net_url;
    } else if (a->net_for[0]) {
        stream_release(a);
    }
    struct tvplay_req r = { .url = path, .video = false, .w = 64, .h = 36, .player = ffaudio_players() > 0 ? 0 : -1, .volume = a->volume,
                            .seek = at, .drain = true };
    char err[256];
    a->pl = tvplay_open(&r, err, sizeof(err));
    if (!a->pl)
        say(a, tr("Cannot play: %s"), err);
    now_cover(a);
    a->win.redraw = true;
}

static void play_index(struct app *a, int k)
{
    if (k < 0 || k >= a->nq)
        return;
    a->qcur = k;
    a->next_at = 0;
    start_at(a, 0);
}

/* the next song in the play order (dir 1) or the one before; false at the end (repeat off) */
static bool step_song(struct app *a, int dir, bool by_user)
{
    if (!a->nq)
        return false;
    if (a->repeat == REP_ONE && !by_user && a->qcur >= 0) {
        play_index(a, a->qcur);
        return true;
    }
    int p = order_pos(a);
    int n = p + dir;
    if (n >= a->nq || n < 0) {
        if (a->repeat == REP_OFF && !by_user) {                     /* the end: the first song waits */
            stop_ffmpeg(a);
            a->paused = true;
            a->paused_at = 0;
            if (a->shuffle)
                make_order(a);
            a->qcur = a->order[0];
            now_cover(a);
            a->win.redraw = true;
            return false;
        }
        if (a->shuffle && n >= a->nq) {
            make_order(a);
            n = 0;
            if (a->nq > 1 && a->order[0] == a->qcur) {                 /* (not the same song twice in a row) */
                a->order[0] = a->order[1];
                a->order[1] = a->qcur;
            }
        } else {
            n = (n + a->nq) % a->nq;
        }
    }
    play_index(a, a->order[n]);
    return true;
}

static void play_pause(struct app *a)
{
    if (a->qcur < 0) {
        if (a->nq)
            play_index(a, a->order[0]);
        return;
    }
    if (a->paused) {
        start_at(a, a->paused_at);
    } else {
        a->paused_at = position(a);
        a->paused = true;
        stop_ffmpeg(a);
    }
    a->win.redraw = true;
}

static void seek_to(struct app *a, double t)
{
    if (a->qcur < 0)
        return;
    double len = a->q[a->qcur].ms / 1000.0;
    if (len > 0 && t >= len - 0.5)
        t = LM_MAX(0.0, len - 0.5);
    t = LM_MAX(0.0, t);
    if (a->paused)
        a->paused_at = t;
    else
        start_at(a, t);
    a->win.redraw = true;
}

static void set_volume(struct app *a, int v)
{
    a->volume = LM_CLAMP(v, 0, 150);
    tvplay_set_volume(a->pl, a->volume);
    a->win.redraw = true;
}

/* the queue becomes these songs of the library, and song `first` of them plays */
static void play_songs(struct app *a, const int *songs, int n, int first)
{
    stop_ffmpeg(a);
    for (int i = 0; i < a->nq; i++)
        qitem_free(&a->q[i]);
    a->nq = 0;
    a->qcur = -1;
    for (int i = 0; i < n; i++)
        q_add_song(a, a->nq, &a->lib.s[songs[i]]);
    a->qcur = LM_CLAMP(first, 0, a->nq - 1);
    make_order(a);
    if (a->nq)
        play_index(a, a->qcur);
}

static void play_items(struct app *a, const struct qitem *items, int n, int first)
{
    stop_ffmpeg(a);
    struct qitem *copy = malloc((size_t)(n ? n : 1) * sizeof(*copy));
    if (!copy)
        return;
    for (int i = 0; i < n; i++)
        copy[i] = (struct qitem){ dupe(items[i].path), dupe(items[i].title), dupe(items[i].artist), dupe(items[i].album), items[i].ms };
    for (int i = 0; i < a->nq; i++)
        qitem_free(&a->q[i]);
    a->nq = 0;
    a->qcur = -1;
    for (int i = 0; i < n; i++) {
        q_add(a, a->nq, copy[i].path, copy[i].title, copy[i].artist, copy[i].album, copy[i].ms);
        qitem_free(&copy[i]);
    }
    free(copy);
    a->qcur = LM_CLAMP(first, 0, a->nq - 1);
    make_order(a);
    if (a->nq)
        play_index(a, a->qcur);
}

static void q_remove(struct app *a, int k)
{
    if (k < 0 || k >= a->nq)
        return;
    if (k == a->qcur) {
        stop_ffmpeg(a);
        a->qcur = -1;
        a->paused = false;
        a->paused_at = 0;
    } else if (k < a->qcur) {
        a->qcur--;
    }
    qitem_free(&a->q[k]);
    memmove(a->q + k, a->q + k + 1, (size_t)(a->nq - k - 1) * sizeof(struct qitem));
    int o = 0;
    for (int i = 0; i < a->nq; i++) {
        if (a->order[i] == k)
            continue;
        a->order[o++] = a->order[i] > k ? a->order[i] - 1 : a->order[i];
    }
    a->nq--;
    a->now_cover_of = -2;
    now_cover(a);
}

/* The song that will follow the one playing by itself (what step_song(a, 1, false) would start), -1 = none known now (the end with repeat off,
 * or a new shuffled order to be made). */
static int next_song(const struct app *a)
{
    if (a->qcur < 0 || !a->nq)
        return -1;
    if (a->repeat == REP_ONE)
        return a->qcur;
    int p = order_pos(a);
    if (p < 0)
        return -1;
    if (p + 1 < a->nq)
        return a->order[p + 1];
    return a->repeat == REP_ALL && !a->shuffle ? a->order[0] : -1;
}

/* Gapless: some seconds before a song ends the next one (a file of this computer) is handed to the player, which goes on into it without a
 * gap; when it is heard, it becomes the current song. A change of the order meanwhile takes it back. */
static bool gapless_tick(struct app *a)
{
    if (!a->pl || a->paused)
        return false;
    double start;
    int seg = tvplay_segment(a->pl, &start);
    if (seg != a->seg_seen) {                                           /* the next song is heard now */
        a->seg_seen = seg;
        int k = next_song(a);                                           /* the song it was given for, else the same file elsewhere in the queue */
        if (k >= 0 && (!a->gap_path[0] || strcmp(a->q[k].path, a->gap_path)))
            k = -1;
        for (int i = 0; i < a->nq && k < 0 && a->gap_path[0]; i++)
            if (!strcmp(a->q[i].path, a->gap_path))
                k = i;
        a->gap_path[0] = 0;
        if (k < 0) {                                                    /* (it was taken out of the queue meanwhile) */
            stop_ffmpeg(a);
            step_song(a, 1, false);
            return true;
        }
        a->qcur = k;
        a->base = -start;
        a->failed_row = 0;
        now_cover(a);
        a->win.redraw = true;
        return true;
    }
    int k = next_song(a);
    if (a->gap_path[0] && (k < 0 || strcmp(a->q[k].path, a->gap_path))) {     /* the order changed: the wrong song is waiting */
        if (tvplay_append(a->pl, NULL))
            a->gap_path[0] = 0;
        return false;
    }
    if (a->gap_path[0] || k < 0 || tvplay_state(a->pl) != TVP_PLAYING || smbfs_is_url(a->q[k].path) || a->net_for[0])
        return false;
    double len = a->q[a->qcur].ms / 1000.0;
    if (len <= 0 || len - position(a) > 8)
        return false;
    if (tvplay_append(a->pl, a->q[k].path))
        snprintf(a->gap_path, sizeof(a->gap_path), "%s", a->q[k].path);
    return false;
}

/* What the player did: the next song when one ended, a message when it failed. */
static bool player_tick(struct app *a, int64_t now)
{
    bool changed = stream_tick(a, now);
    if (a->pl && tvplay_pump(a->pl, now) && now - a->meter_ms >= 100) {    /* the level: ten pictures a second are enough */
        a->meter_ms = now;
        changed = true;
    }
    changed |= gapless_tick(a);
    if (a->pl && !a->paused && now - a->tick_ms >= 500) {                 /* the time in the song */
        a->tick_ms = now;
        changed = true;
    }
    if (a->pl && tvplay_state(a->pl) == TVP_ENDED) {
        a->failed_row = 0;
        stop_ffmpeg(a);
        step_song(a, 1, false);
        return true;
    }
    if (a->pl && tvplay_state(a->pl) == TVP_FAILED) {
        say(a, "%s: %s", a->q[a->qcur].title, tvplay_error(a->pl));
        if (a->net_for[0])
            stream_release(a);                                          /* (a helper that is gone: a new one the next time) */
        stop_ffmpeg(a);
        a->paused = true;
        a->paused_at = 0;
        if (++a->failed_row < a->nq)
            a->next_at = now + 1200;
        return true;
    }
    if (a->next_at && now >= a->next_at) {
        a->next_at = 0;
        step_song(a, 1, false);
        changed = true;
    }
    return changed;
}

/* ================================================================ playlists ================================================================ */

static int cmp_str(const void *x, const void *y) { return strcasecmp(*(char *const *)x, *(char *const *)y); }

static void lists_read(struct app *a)
{
    for (int i = 0; i < a->nlists; i++)
        free(a->lists[i]);
    free(a->lists);
    a->lists = NULL;
    a->nlists = 0;
    char d[PATH_MAX];
    lists_dir(d, sizeof(d));
    DIR *dir = opendir(d);
    if (!dir)
        return;
    struct dirent *e;
    while ((e = readdir(dir))) {
        size_t l = strlen(e->d_name);
        if (e->d_name[0] == '.' || l < 5 || strcasecmp(e->d_name + l - 4, ".m3u"))
            continue;
        char **n = realloc(a->lists, (size_t)(a->nlists + 1) * sizeof(char *));
        if (!n)
            break;
        a->lists = n;
        a->lists[a->nlists] = strndup(e->d_name, l - 4);
        a->nlists++;
    }
    closedir(dir);
    qsort(a->lists, (size_t)a->nlists, sizeof(char *), cmp_str);
}

static void list_path(const char *name, char *out, size_t n)
{
    char d[PATH_MAX - 64];
    lists_dir(d, sizeof(d));
    snprintf(out, n, "%s/%s.m3u", d, name);
}

/* the songs of a playlist (an M3U: #EXTINF lines are read for the title and the length; relative paths are from its folder) */
static void list_load(struct app *a, int k)
{
    for (int i = 0; i < a->nlsongs; i++)
        qitem_free(&a->lsongs[i]);
    free(a->lsongs);
    a->lsongs = NULL;
    a->nlsongs = 0;
    if (k < 0 || k >= a->nlists)
        return;
    char path[PATH_MAX], d[PATH_MAX];
    list_path(a->lists[k], path, sizeof(path));
    folder_of(path, d, sizeof(d));
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    char line[PATH_MAX + 512], title[400] = "", artist[200] = "";
    int secs = 0;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, "#EXTINF:", 8)) {
            secs = atoi(line + 8);
            const char *c = strchr(line, ',');
            snprintf(title, sizeof(title), "%s", c ? c + 1 : "");
            char *dash = strstr(title, " - ");
            artist[0] = 0;
            if (dash) {
                *dash = 0;
                snprintf(artist, sizeof(artist), "%.*s", (int)sizeof(artist) - 1, title);
                memmove(title, dash + 3, strlen(dash + 3) + 1);
            }
            continue;
        }
        if (!line[0] || line[0] == '#')
            continue;
        char full[PATH_MAX];
        if (line[0] == '/' || smbfs_is_url(line))
            snprintf(full, sizeof(full), "%.4000s", line);
        else
            snprintf(full, sizeof(full), "%.2000s/%.2000s", d, line);
        struct qitem *n = realloc(a->lsongs, (size_t)(a->nlsongs + 1) * sizeof(*n));
        if (!n)
            break;
        a->lsongs = n;
        const char *sl = strrchr(full, '/');
        a->lsongs[a->nlsongs++] = (struct qitem){ dupe(full), dupe(title[0] ? title : sl ? sl + 1 : full), dupe(artist), dupe(""), secs > 0 ? (uint32_t)secs * 1000 : 0 };
        title[0] = artist[0] = 0;
        secs = 0;
    }
    fclose(f);
}

static bool list_save(struct app *a, const char *name)
{
    char d[PATH_MAX], path[PATH_MAX];
    lists_dir(d, sizeof(d));
    cli_make_dirs(d);
    list_path(name, path, sizeof(path));
    FILE *f = fopen(path, "w");
    if (!f)
        return false;
    fprintf(f, "#EXTM3U\n");
    for (int i = 0; i < a->nq; i++) {
        const struct qitem *q = &a->q[i];
        if (q->artist[0])
            fprintf(f, "#EXTINF:%u,%s - %s\n", q->ms / 1000, q->artist, q->title);
        else
            fprintf(f, "#EXTINF:%u,%s\n", q->ms / 1000, q->title);
        fprintf(f, "%s\n", q->path);
    }
    return fclose(f) == 0;
}

/* ================================================================ what a view shows ================================================================ */

static bool match(const char *hay, const char *needle) { return !needle[0] || strcasestr(hay, needle); }

static bool song_match(const struct song *s, const char *f)
{
    return !f[0] || match(song_name(s), f) || match(s->artist, f) || match(s->album, f) || match(s->aartist, f) || match(s->genre, f);
}

static void rows_push(struct app *a, int v)
{
    if (a->nrows == a->rows_cap) {
        int cap = a->rows_cap ? a->rows_cap * 2 : 256;
        int *r = realloc(a->rows, (size_t)cap * sizeof(int));
        if (!r)
            return;
        a->rows = r;
        a->rows_cap = cap;
    }
    a->rows[a->nrows++] = v;
}

static const struct app *g_sort_app;

static int cmp_songs_view(const void *x, const void *y)
{
    const struct app *a = g_sort_app;
    const struct song *p = &a->lib.s[*(const int *)x], *q = &a->lib.s[*(const int *)y];
    int c = 0;
    switch (a->sort) {
    case S_TITLE: c = strcasecmp(song_name(p), song_name(q)); break;
    case S_ALBUM: c = strcasecmp(p->album, q->album); break;
    case S_YEAR: c = p->year - q->year; break;
    case S_TIME: c = (p->ms > q->ms) - (p->ms < q->ms); break;
    default: c = strcasecmp(song_aartist(p), song_aartist(q)); break;
    }
    if (!c)
        c = p->album_ix - q->album_ix;
    if (!c)
        c = cmp_song_in_album(x, y, (void *)a->lib.s);
    return a->sort_desc ? -c : c;
}

static bool album_has_artist(const struct app *a, const struct album *al, const char *name)
{
    if (!strcasecmp(al->artist, name))
        return true;
    for (int k = 0; k < al->n; k++)
        if (!strcasecmp(a->lib.s[al->songs[k]].artist, name))
            return true;
    return false;
}

/* the rows of the view: album numbers (the grid), song numbers (an album, the songs), artist numbers, queue entries, playlists or their songs */
static void view_rows(struct app *a)
{
    a->nrows = 0;
    const struct library *l = &a->lib;
    switch (a->view) {
    case V_ALBUMS:
        if (a->album >= 0 && a->album < l->na) {
            for (int k = 0; k < l->a[a->album].n; k++)
                rows_push(a, l->a[a->album].songs[k]);
            break;
        }
        a->album = -1;
        for (int i = 0; i < l->na; i++) {
            const struct album *al = &l->a[i];
            if (a->artist_only[0] && !album_has_artist(a, al, a->artist_only))
                continue;
            bool ok = !a->filter[0] || match(al->name, a->filter) || match(al->artist, a->filter);
            for (int k = 0; k < al->n && !ok; k++)
                ok = song_match(&l->s[al->songs[k]], a->filter);
            if (ok)
                rows_push(a, i);
        }
        break;
    case V_ARTISTS:
        for (int i = 0; i < l->nar; i++)
            if (match(l->ar[i].name, a->filter))
                rows_push(a, i);
        break;
    case V_SONGS:
        for (int i = 0; i < l->n; i++)
            if (song_match(&l->s[i], a->filter))
                rows_push(a, i);
        g_sort_app = a;
        qsort(a->rows, (size_t)a->nrows, sizeof(int), cmp_songs_view);
        break;
    case V_QUEUE:
        for (int i = 0; i < a->nq; i++)
            rows_push(a, i);
        break;
    case V_LISTS:
        if (a->list >= 0) {
            for (int i = 0; i < a->nlsongs; i++)
                rows_push(a, i);
        } else {
            for (int i = 0; i < a->nlists; i++)
                if (match(a->lists[i], a->filter))
                    rows_push(a, i);
        }
        break;
    default: break;
    }
    if (a->sel >= a->nrows)
        a->sel = a->nrows - 1;
}

static void set_view(struct app *a, enum view v)
{
    if (v == V_LISTS && a->view != V_LISTS) {
        lists_read(a);
        a->list = -1;
    }
    a->view = v;
    a->scroll = 0;
    a->sel = -1;
    a->search_focus = false;
    if (v != V_ALBUMS)
        a->album = -1;
    view_rows(a);
    a->win.redraw = true;
}

/* ================================================================ geometry ================================================================ */

static int cx0(void) { return WLRAIL_W + PAD; }

/* the area the rows / tiles scroll in */
static void body_rect(const struct app *a, int *x, int *y, int *w, int *h)
{
    *x = cx0();
    *y = HEAD_H + 8;
    *w = a->win.bw - *x - PAD;
    *h = a->win.bh - BAR_H - *y;
    if (a->view == V_SONGS || (a->view == V_ALBUMS && a->album >= 0) || (a->view == V_LISTS && a->list >= 0) || a->view == V_QUEUE) {
        int head = a->view == V_SONGS ? ROW_H : 150;
        *y += head;
        *h -= head;
    }
}

static bool grid_view(const struct app *a) { return a->view == V_ALBUMS && a->album < 0; }

static int grid_cols(const struct app *a)
{
    int x, y, w, h;
    body_rect(a, &x, &y, &w, &h);
    return LM_MAX(1, (w - wlsbar_w()) / TILE_W);
}

static int content_h(const struct app *a)
{
    if (grid_view(a))
        return (a->nrows + grid_cols(a) - 1) / grid_cols(a) * TILE_H;
    return a->nrows * ROW_H;
}

static void clamp_scroll(struct app *a)
{
    int x, y, w, h;
    body_rect(a, &x, &y, &w, &h);
    a->scroll_max = LM_MAX(0, content_h(a) - h);
    a->scroll = LM_CLAMP(a->scroll, 0, a->scroll_max);
}

/* the row / tile under a point, -1 none */
static int row_at(const struct app *a, double px, double py)
{
    int x, y, w, h;
    body_rect(a, &x, &y, &w, &h);
    if (px < x || px >= x + w - wlsbar_w() || py < y || py >= y + h)
        return -1;
    int k;
    if (grid_view(a)) {
        int col = (int)(px - x) / TILE_W, row = (int)(py - y + a->scroll) / TILE_H;
        if (col >= grid_cols(a))
            return -1;
        k = row * grid_cols(a) + col;
    } else {
        k = (int)(py - y + a->scroll) / ROW_H;
    }
    return k >= 0 && k < a->nrows ? k : -1;
}

static void show_row(struct app *a, int k)
{
    int x, y, w, h;
    body_rect(a, &x, &y, &w, &h);
    int top, bottom;
    if (grid_view(a)) {
        top = k / grid_cols(a) * TILE_H;
        bottom = top + TILE_H;
    } else {
        top = k * ROW_H;
        bottom = top + ROW_H;
    }
    if (top < a->scroll)
        a->scroll = top;
    else if (bottom > a->scroll + h)
        a->scroll = bottom - h;
    clamp_scroll(a);
}

/* the player bar's parts */
struct bar {
    int y, cover, tx, tw;
    int shuf, prev, play, next, rep;    /* centres x of the buttons (y = by) */
    int by;
    int sx, sy, sw;                     /* the seek bar */
    int vx, vy, vw;                     /* the volume */
};

static void bar_geom(const struct app *a, struct bar *b)
{
    int W = a->win.bw;
    b->y = a->win.bh - BAR_H;
    b->cover = 64;
    b->tx = WLRAIL_W + PAD + b->cover + 14;
    int mid = WLRAIL_W + (W - WLRAIL_W) / 2;
    if (mid - 110 < b->tx + 180)
        mid = b->tx + 290;
    b->by = b->y + 30;
    b->play = mid;
    b->prev = mid - 46;
    b->next = mid + 46;
    b->shuf = mid - 88;
    b->rep = mid + 88;
    b->tw = LM_MAX(60, b->shuf - 24 - b->tx);
    b->sx = mid - 230;
    b->sw = 460;
    if (b->sx < b->tx) {
        b->sx = b->tx;
        b->sw = LM_MAX(120, W - 200 - b->sx);
    }
    b->sy = b->y + 64;
    b->vw = 110;
    b->vx = W - PAD - b->vw;
    b->vy = b->y + 34;
}

/* ================================================================ painting ================================================================ */

static void fmt_time(double s, char *out, size_t n)
{
    int t = (int)(s + 0.0001);
    if (t < 0)
        t = 0;
    if (t >= 3600)
        snprintf(out, n, "%d:%02d:%02d", t / 3600, t / 60 % 60, t % 60);
    else
        snprintf(out, n, "%d:%02d", t / 60, t % 60);
}

static void text_right(struct wlwin *w, int right, int y, const char *s, uint32_t c)
{
    wlwin_text(w, right - lm_font_text_width(s), y, s, 1, c, 0);
}

static void paint_head(struct app *a, const char *title, const char *sub)
{
    struct wlwin *w = &a->win;
    int x = cx0(), W = w->bw;
    wlwin_text_sized(w, x, 14, title, 1.35, true, lm_theme.text_bright, W - x - 320);
    if (sub && *sub)
        wlwin_text(w, x + wlwin_text_sized_w(w, title, 1.35, true) + 14, 20, sub, 1, lm_theme.text_dim, W - x - 360 - wlwin_text_sized_w(w, title, 1.35, true));
    /* the search field */
    int fw = 260, fx = W - PAD - fw, fy = 12;
    bool on = a->search_focus;
    wlwin_round_fill(w, fx - 1, fy - 1, fw + 2, 30, 15, on ? lm_theme.accent : lm_theme.border);
    wlwin_round_fill(w, fx, fy, fw, 28, 14, lm_theme.field);
    wlwin_round_fill(w, fx + 11, fy + 7, 11, 11, 6, lm_theme.text_dim);  /* a magnifying glass */
    wlwin_round_fill(w, fx + 13, fy + 9, 7, 7, 4, lm_theme.field);
    wlrail_line(w, fx + 20, fy + 16, fx + 24, fy + 20, 2, lm_theme.text_dim);
    if (on)
        wltext_paint(w, fx + 32, fy + 6, fw - 44, a->filter, true, lm_theme.text, lm_theme.button_hover, lm_theme.accent);
    else
        wlwin_text(w, fx + 32, fy + 6, a->filter[0] ? a->filter : tr("Search"), 1, a->filter[0] ? lm_theme.text : lm_theme.text_dim, fw - 44);
    if (a->scan.on) {
        char s[80];
        snprintf(s, sizeof(s), tr("Reading the folders: %d"), a->scan.files);
        text_right(w, fx - 14, fy + 6, s, lm_theme.text_dim);
    }
}

static void paint_sbar(struct app *a)
{
    int x, y, w, h;
    body_rect(a, &x, &y, &w, &h);
    struct wlsbar sb = { x + w - wlsbar_w(), y, wlsbar_w(), h, content_h(a), h, a->scroll };
    wlsbar_paint(&a->win, &sb, a->sb_grab >= 0 || (a->has_pointer && wlsbar_has(&sb, a->px, a->py)));
}

static void paint_grid(struct app *a)
{
    struct wlwin *w = &a->win;
    char sub[200];
    if (a->artist_only[0])
        snprintf(sub, sizeof(sub), tr("%.150s  -  %d   (Esc: all)"), a->artist_only, a->nrows);
    else
        snprintf(sub, sizeof(sub), "%d", a->nrows);
    int x, y, bw, bh;
    body_rect(a, &x, &y, &bw, &bh);
    int cols = grid_cols(a);
    int64_t t0 = now_ms();
    bool more = false;
    for (int k = 0; k < a->nrows; k++) {
        int tx = x + (k % cols) * TILE_W, ty = y + (k / cols) * TILE_H - a->scroll;
        if (ty + TILE_H <= y || ty >= y + bh)
            continue;
        struct album *al = &a->lib.a[a->rows[k]];
        if (!al->thumb_state) {                                         /* the covers are made as they come into view, a few a frame */
            if (now_ms() - t0 < 25)
                album_thumb(a, a->rows[k]);
            else
                more = true;
        }
        bool hot = a->has_pointer && row_at(a, a->px, a->py) == k;
        if (k == a->sel || hot)
            wlwin_round_fill(w, tx - 6, ty - 6, TILE + 12, TILE_H - 6, 10, k == a->sel ? lm_mix_rgb(lm_theme.background, lm_theme.accent, 0.25) : lm_theme.button_hover);
        draw_cover(w, tx, ty, TILE, al->thumb_state == 1 ? &al->thumb : NULL, al->name);
        wlwin_text_bold(w, tx, ty + TILE + 6, al->name, 1, lm_theme.text_bright, TILE);
        wlwin_text(w, tx, ty + TILE + 6 + LM_FONT_H + 3, al->artist, 1, lm_theme.text_dim, TILE);
    }
    wlwin_fill(w, x, y - 8, bw, 8, lm_theme.background);                /* (the tiles' top edge under the title) */
    paint_head(a, tr("Albums"), sub);
    if (!a->nrows) {
        const char *s = a->lib.n ? tr("No album matches the search.") : a->scan.on ? tr("Reading the folders...") : tr("No music was found. Folders (L) says where to look.");
        wlwin_text(w, x, y + 20, s, 1, lm_theme.text_dim, bw);
    }
    if (more)
        w->redraw = true;
    paint_sbar(a);
}

/* a list of songs (an album, the songs, the queue, a playlist): numbered rows with the title, the artist, the album and the time */
struct col {
    const char *name;
    int x, w;
};

static void song_cols(const struct app *a, struct col *c, bool album_col)
{
    int x, y, w, h;
    body_rect(a, &x, &y, &w, &h);
    w -= wlsbar_w();
    int tw = 60;
    c[0] = (struct col){ "#", x + 6, 34 };
    int rest = w - 40 - tw - 10;
    if (album_col) {
        c[1] = (struct col){ tr("Title"), x + 40, rest * 40 / 100 };
        c[2] = (struct col){ tr("Artist"), c[1].x + c[1].w + 10, rest * 27 / 100 - 10 };
        c[3] = (struct col){ tr("Album"), c[2].x + c[2].w + 10, rest * 33 / 100 - 20 };
    } else {
        c[1] = (struct col){ tr("Title"), x + 40, rest * 60 / 100 };
        c[2] = (struct col){ tr("Artist"), c[1].x + c[1].w + 10, rest * 40 / 100 - 10 };
        c[3] = (struct col){ "", c[2].x + c[2].w, 0 };
    }
    c[4] = (struct col){ tr("Time"), x + w - tw - 6, tw };
}

static void paint_song_row(struct app *a, int k, int ry, const char *num, const char *title, const char *artist, const char *album, uint32_t ms, bool playing, bool album_col)
{
    struct wlwin *w = &a->win;
    int x, y, bw, bh;
    body_rect(a, &x, &y, &bw, &bh);
    struct col c[5];
    song_cols(a, c, album_col);
    bool hot = a->has_pointer && row_at(a, a->px, a->py) == k;
    uint32_t bg = k == a->sel ? lm_mix_rgb(lm_theme.background, lm_theme.accent, 0.25) : hot ? lm_theme.button_hover : k % 2 ? lm_mix_rgb(lm_theme.background, lm_theme.text, 0.03) : lm_theme.background;
    wlwin_round_fill(w, x, ry, bw - wlsbar_w() - 2, ROW_H - 2, 6, bg);
    uint32_t ink = playing ? lm_theme.accent : lm_theme.text;
    int ty = ry + (ROW_H - 2 - LM_FONT_H) / 2;
    if (playing) {                                                      /* a loudspeaker's bars where the number was */
        float l = 0.5f, r = 0.5f;
        tvplay_level(a->pl, &l, &r);
        for (int i = 0; i < 3; i++) {
            int bh2 = a->paused || !a->pl ? 4 : 4 + (int)(10 * (i == 1 ? (l + r) / 2 : i ? r : l));
            wlwin_fill(w, c[0].x + 4 + i * 6, ry + ROW_H - 7 - bh2, 4, bh2, lm_theme.accent);
        }
    } else {
        wlwin_text(w, c[0].x, ty, num, 1, lm_theme.text_dim, c[0].w);
    }
    wlwin_text(w, c[1].x, ty, title, 1, ink, c[1].w);
    wlwin_text(w, c[2].x, ty, artist, 1, playing ? ink : lm_theme.text_soft, c[2].w);
    if (album_col)
        wlwin_text(w, c[3].x, ty, album, 1, lm_theme.text_soft, c[3].w);
    char t[16] = "";
    if (ms)
        fmt_time(ms / 1000.0, t, sizeof(t));
    text_right(w, c[4].x + c[4].w, ty, t, lm_theme.text_dim);
}

static bool is_playing_path(const struct app *a, const char *path) { return a->qcur >= 0 && !strcmp(a->q[a->qcur].path, path); }

static void paint_rows_clip_begin(struct app *a, int *y0, int *y1)
{
    int x, y, w, h;
    body_rect(a, &x, &y, &w, &h);
    *y0 = y;
    *y1 = y + h;
    (void)a;
}

static void paint_songs(struct app *a)
{
    struct wlwin *w = &a->win;
    int y0, y1;
    paint_rows_clip_begin(a, &y0, &y1);
    for (int k = a->scroll / ROW_H; k < a->nrows; k++) {
        int ry = y0 + k * ROW_H - a->scroll;
        if (ry >= y1)
            break;
        const struct song *s = &a->lib.s[a->rows[k]];
        char num[16];
        snprintf(num, sizeof(num), "%d", k + 1);
        paint_song_row(a, k, ry, num, song_name(s), s->artist, s->album, s->ms, is_playing_path(a, s->path), true);
    }
    wlwin_fill(w, cx0(), y0 - ROW_H - 8, w->bw - cx0(), ROW_H + 8 + (a->scroll % ROW_H ? 0 : 0), lm_theme.background);
    struct col c[5];
    song_cols(a, c, true);
    static const enum sortkey keys[5] = { S_ARTIST, S_TITLE, S_ARTIST, S_ALBUM, S_TIME };
    for (int i = 1; i < 5; i++) {                                       /* the heads: a click sorts */
        char h[40];
        bool on = a->sort == keys[i];
        snprintf(h, sizeof(h), "%s%s", c[i].name, on ? (a->sort_desc ? "  v" : "  ^") : "");
        if (i == 4)
            text_right(w, c[i].x + c[i].w, y0 - ROW_H + 4, h, on ? lm_theme.text_bright : lm_theme.text_dim);
        else
            wlwin_text_bold(w, c[i].x, y0 - ROW_H + 4, h, 1, on ? lm_theme.text_bright : lm_theme.text_dim, c[i].w);
    }
    char sub[40];
    snprintf(sub, sizeof(sub), "%d", a->nrows);
    paint_head(a, tr("Songs"), sub);
    if (!a->nrows)
        wlwin_text(w, cx0(), y0 + 20, a->lib.n ? tr("No song matches the search.") : tr("No music was found. Folders (L) says where to look."), 1, lm_theme.text_dim, 0);
    paint_sbar(a);
}

/* the head of an album / a playlist / the queue: a big cover, the name, what is in it, Play and Shuffle */
static void big_head(struct app *a, const struct lm_image *img, const char *cover_name, const char *kind, const char *name, const char *line2, const char *line3)
{
    struct wlwin *w = &a->win;
    int x = cx0(), y = HEAD_H + 8;
    draw_cover(w, x, y, 132, img, cover_name);
    wlwin_text(w, x + 150, y + 4, kind, 1, lm_theme.text_dim, 0);
    wlwin_text_sized(w, x + 150, y + 26, name, 1.6, true, lm_theme.text_bright, w->bw - x - 170);
    wlwin_text(w, x + 150, y + 62, line2, 1, lm_theme.text_soft, w->bw - x - 170);
    wlwin_text(w, x + 150, y + 82, line3, 1, lm_theme.text_dim, w->bw - x - 170);
}

/* Play and Shuffle under a big head: their rectangles */
static void head_buttons(const struct app *a, int *x, int *y, int *bw, int *bh)
{
    (void)a;
    *x = cx0() + 150;
    *y = HEAD_H + 8 + 104;
    *bw = 92;
    *bh = 28;
}

static void paint_head_buttons(struct app *a, const char *first, const char *second)
{
    int x, y, bw, bh;
    head_buttons(a, &x, &y, &bw, &bh);
    bool h0 = a->has_pointer && a->py >= y && a->py < y + bh && a->px >= x && a->px < x + bw;
    bool h1 = a->has_pointer && a->py >= y && a->py < y + bh && a->px >= x + bw + 10 && a->px < x + 2 * bw + 10;
    wlcard_drop(&a->win, x, y, bw, bh, lm_theme.btn_rose, h0, false, first, lm_theme.on_colour);
    wlcard_drop(&a->win, x + bw + 10, y, bw, bh, lm_theme.btn_slate, h1, false, second, lm_theme.on_colour);
}

static void paint_album(struct app *a)
{
    struct wlwin *w = &a->win;
    struct album *al = &a->lib.a[a->album];
    album_thumb(a, a->album);
    int y0, y1;
    paint_rows_clip_begin(a, &y0, &y1);
    for (int k = a->scroll / ROW_H; k < a->nrows; k++) {
        int ry = y0 + k * ROW_H - a->scroll;
        if (ry >= y1)
            break;
        const struct song *s = &a->lib.s[a->rows[k]];
        char num[16];
        snprintf(num, sizeof(num), "%d", s->track ? s->track : k + 1);
        paint_song_row(a, k, ry, num, song_name(s), s->artist, "", s->ms, is_playing_path(a, s->path), false);
    }
    wlwin_fill(w, cx0(), 0, w->bw - cx0(), y0, lm_theme.background);
    char l2[300], l3[200], t[16];
    fmt_time(al->ms / 1000.0, t, sizeof(t));
    snprintf(l2, sizeof(l2), "%s", al->artist);
    if (al->year)
        snprintf(l3, sizeof(l3), trn("%d  -  %d song, %s", "%d  -  %d songs, %s", al->n), al->year, al->n, t);
    else
        snprintf(l3, sizeof(l3), trn("%d song, %s", "%d songs, %s", al->n), al->n, t);
    paint_head(a, tr("Albums"), "");
    big_head(a, al->thumb_state == 1 ? &al->thumb : NULL, al->name, tr("Album   (Esc: back)"), al->name, l2, l3);
    paint_head_buttons(a, tr("Play"), tr("Add"));
    paint_sbar(a);
}

static void paint_artists(struct app *a)
{
    struct wlwin *w = &a->win;
    int x, y0, bw, bh;
    body_rect(a, &x, &y0, &bw, &bh);
    for (int k = a->scroll / ROW_H; k < a->nrows; k++) {
        int ry = y0 + k * ROW_H - a->scroll;
        if (ry >= y0 + bh)
            break;
        const struct artist *ar = &a->lib.ar[a->rows[k]];
        bool hot = a->has_pointer && row_at(a, a->px, a->py) == k;
        wlwin_round_fill(w, x, ry, bw - wlsbar_w() - 2, ROW_H - 2, 6, k == a->sel ? lm_mix_rgb(lm_theme.background, lm_theme.accent, 0.25) : hot ? lm_theme.button_hover : lm_theme.background);
        wlwin_text(w, x + 10, ry + (ROW_H - 2 - LM_FONT_H) / 2, ar->name, 1, lm_theme.text, bw - 260);
        char s[64];
        {
            int k = snprintf(s, sizeof(s), trn("%d album, ", "%d albums, ", ar->nalbums), ar->nalbums);
            snprintf(s + k, sizeof(s) - (size_t)k, trn("%d song", "%d songs", ar->nsongs), ar->nsongs);
        }
        text_right(w, x + bw - wlsbar_w() - 12, ry + (ROW_H - 2 - LM_FONT_H) / 2, s, lm_theme.text_dim);
    }
    wlwin_fill(w, cx0(), 0, w->bw - cx0(), y0, lm_theme.background);
    char sub[40];
    snprintf(sub, sizeof(sub), "%d", a->nrows);
    paint_head(a, tr("Artists"), sub);
    paint_sbar(a);
}

static void paint_queue(struct app *a)
{
    struct wlwin *w = &a->win;
    int y0, y1;
    paint_rows_clip_begin(a, &y0, &y1);
    for (int k = a->scroll / ROW_H; k < a->nrows; k++) {
        int ry = y0 + k * ROW_H - a->scroll;
        if (ry >= y1)
            break;
        const struct qitem *q = &a->q[k];
        char num[16];
        snprintf(num, sizeof(num), "%d", k + 1);
        paint_song_row(a, k, ry, num, q->title, q->artist, q->album, q->ms, k == a->qcur, true);
    }
    wlwin_fill(w, cx0(), 0, w->bw - cx0(), y0, lm_theme.background);
    uint32_t total = 0;
    for (int i = 0; i < a->nq; i++)
        total += a->q[i].ms;
    char l2[300], l3[120], t[16];
    fmt_time(total / 1000.0, t, sizeof(t));
    const struct qitem *c = a->qcur >= 0 ? &a->q[a->qcur] : NULL;
    snprintf(l2, sizeof(l2), "%s%s%s", c ? c->artist : tr("Nothing is playing."), c && c->album[0] ? "  -  " : "", c ? c->album : "");
    snprintf(l3, sizeof(l3), trn("%d song in the queue, %s", "%d songs in the queue, %s", a->nq), a->nq, t);
    paint_head(a, tr("Queue"), "");
    big_head(a, a->now_cover.px ? &a->now_cover : NULL, c ? c->album : "queue", tr("Playing now   (Ctrl+S: save as a playlist)"), c ? c->title : tr("The queue"), l2, l3);
    paint_head_buttons(a, a->pl && !a->paused ? tr("Pause") : tr("Play"), tr("Clear"));
    paint_sbar(a);
}

static void paint_lists(struct app *a)
{
    struct wlwin *w = &a->win;
    if (a->list >= 0) {
        int y0, y1;
        paint_rows_clip_begin(a, &y0, &y1);
        uint32_t total = 0;
        for (int k = 0; k < a->nlsongs; k++)
            total += a->lsongs[k].ms;
        for (int k = a->scroll / ROW_H; k < a->nrows; k++) {
            int ry = y0 + k * ROW_H - a->scroll;
            if (ry >= y1)
                break;
            const struct qitem *q = &a->lsongs[k];
            char num[16];
            snprintf(num, sizeof(num), "%d", k + 1);
            paint_song_row(a, k, ry, num, q->title, q->artist, "", q->ms, is_playing_path(a, q->path), false);
        }
        wlwin_fill(w, cx0(), 0, w->bw - cx0(), y0, lm_theme.background);
        char l3[120], t[16];
        fmt_time(total / 1000.0, t, sizeof(t));
        snprintf(l3, sizeof(l3), trn("%d song, %s", "%d songs, %s", a->nlsongs), a->nlsongs, t);
        paint_head(a, tr("Playlists"), "");
        big_head(a, NULL, a->lists[a->list], tr("Playlist   (Esc: back, Delete: delete it)"), a->lists[a->list], "", l3);
        paint_head_buttons(a, tr("Play"), tr("Add"));
        paint_sbar(a);
        return;
    }
    int x, y0, bw, bh;
    body_rect(a, &x, &y0, &bw, &bh);
    for (int k = a->scroll / ROW_H; k < a->nrows; k++) {
        int ry = y0 + k * ROW_H - a->scroll;
        if (ry >= y0 + bh)
            break;
        bool hot = a->has_pointer && row_at(a, a->px, a->py) == k;
        wlwin_round_fill(w, x, ry, bw - wlsbar_w() - 2, ROW_H - 2, 6, k == a->sel ? lm_mix_rgb(lm_theme.background, lm_theme.accent, 0.25) : hot ? lm_theme.button_hover : lm_theme.background);
        wlwin_text(w, x + 10, ry + (ROW_H - 2 - LM_FONT_H) / 2, a->lists[a->rows[k]], 1, lm_theme.text, bw - 40);
    }
    wlwin_fill(w, cx0(), 0, w->bw - cx0(), y0, lm_theme.background);
    char sub[40];
    snprintf(sub, sizeof(sub), "%d", a->nrows);
    paint_head(a, tr("Playlists"), sub);
    if (!a->nlists)
        wlwin_text(w, x, y0 + 10, tr("No playlists yet. Put songs in the queue and press Ctrl+S there."), 1, lm_theme.text_dim, bw);
    paint_sbar(a);
}

/* ---- the player bar ---- */

static void ic_play(struct wlwin *w, int cx, int cy, int r, uint32_t c)
{
    for (int y = -r; y <= r; y++) {
        int len = (int)lround((r - fabs((double)y)) * 1.7);
        if (len > 0)
            wlwin_fill(w, cx - r * 2 / 3, cy + y, len, 1, c);
    }
}

static void ic_pause(struct wlwin *w, int cx, int cy, int r, uint32_t c)
{
    wlwin_fill(w, cx - r * 2 / 3, cy - r, r / 2 + 1, 2 * r, c);
    wlwin_fill(w, cx + r / 6, cy - r, r / 2 + 1, 2 * r, c);
}

static void ic_skip(struct wlwin *w, int cx, int cy, int r, uint32_t c, int dir)
{
    for (int y = -r; y <= r; y++) {
        int len = (int)lround((r - fabs((double)y)) * 1.4);
        if (len <= 0)
            continue;
        if (dir > 0)
            wlwin_fill(w, cx - r, cy + y, len, 1, c);
        else
            wlwin_fill(w, cx + r - len, cy + y, len, 1, c);
    }
    wlwin_fill(w, dir > 0 ? cx + r / 2 : cx - r / 2 - 2, cy - r, 3, 2 * r, c);
}

static void ic_shuffle(struct wlwin *w, int cx, int cy, uint32_t c)
{
    wlrail_line(w, cx - 9, cy - 5, cx - 3, cy - 5, 2, c);
    wlrail_line(w, cx - 3, cy - 5, cx + 3, cy + 5, 2, c);
    wlrail_line(w, cx + 3, cy + 5, cx + 8, cy + 5, 2, c);
    wlrail_line(w, cx - 9, cy + 5, cx - 3, cy + 5, 2, c);
    wlrail_line(w, cx - 3, cy + 5, cx + 3, cy - 5, 2, c);
    wlrail_line(w, cx + 3, cy - 5, cx + 8, cy - 5, 2, c);
    wlrail_line(w, cx + 6, cy - 8, cx + 9, cy - 5, 2, c);
    wlrail_line(w, cx + 6, cy - 2, cx + 9, cy - 5, 2, c);
    wlrail_line(w, cx + 6, cy + 2, cx + 9, cy + 5, 2, c);
    wlrail_line(w, cx + 6, cy + 8, cx + 9, cy + 5, 2, c);
}

static void ic_repeat(struct wlwin *w, int cx, int cy, uint32_t c, bool one, uint32_t bg)
{
    wlwin_round_fill(w, cx - 9, cy - 6, 18, 12, 5, c);
    wlwin_round_fill(w, cx - 7, cy - 4, 14, 8, 3, bg);
    wlwin_fill(w, cx - 1, cy + 3, 4, 4, bg);
    wlrail_line(w, cx + 1, cy + 2, cx - 2, cy + 5, 2, c);
    wlrail_line(w, cx + 1, cy + 8, cx - 2, cy + 5, 2, c);
    if (one)
        wlwin_text_small(w, cx - 3, cy - 6, "1", 0.7, c, 0);
}

static bool near(const struct app *a, int cx, int cy, int r) { return a->has_pointer && fabs(a->px - cx) <= r && fabs(a->py - cy) <= r; }

static void paint_bar(struct app *a)
{
    struct wlwin *w = &a->win;
    struct bar b;
    bar_geom(a, &b);
    uint32_t bg = lm_theme.bar;
    wlwin_fill(w, WLRAIL_W, b.y, w->bw - WLRAIL_W, BAR_H, bg);
    wlwin_fill(w, WLRAIL_W, b.y, w->bw - WLRAIL_W, 1, lm_theme.divider);
    const struct qitem *c = a->qcur >= 0 ? &a->q[a->qcur] : NULL;
    int cy = b.y + (BAR_H - b.cover) / 2;
    draw_cover(w, WLRAIL_W + PAD, cy, b.cover, a->now_cover.px ? &a->now_cover : NULL, c ? c->album : "-");
    if (c) {
        wlwin_text_bold(w, b.tx, cy + 8, c->title, 1, lm_theme.bar_text_bright, b.tw);
        char l[400];
        snprintf(l, sizeof(l), "%s%s%s", c->artist, c->artist[0] && c->album[0] ? "  -  " : "", c->album);
        wlwin_text(w, b.tx, cy + 30, l, 1, lm_theme.bar_text, b.tw);
    } else {
        wlwin_text(w, b.tx, cy + 20, a->nq ? tr("Space plays the queue") : tr("Double click a song"), 1, lm_theme.bar_text, b.tw);
    }
    uint32_t ink = lm_theme.bar_text_bright, dim = lm_mix_rgb(lm_theme.bar_text, bg, 0.3);
    bool playing = a->pl && !a->paused;
    uint32_t pc = near(a, b.play, b.by, 20) ? lm_mix_rgb(lm_theme.icon_music, 0xffffff, 0.18) : lm_theme.icon_music;
    wlwin_round_fill(w, b.play - 19, b.by - 19, 38, 38, 19, pc);
    if (playing)
        ic_pause(w, b.play, b.by, 8, 0xffffff);
    else
        ic_play(w, b.play + 2, b.by, 9, 0xffffff);
    ic_skip(w, b.prev, b.by, 8, near(a, b.prev, b.by, 16) ? ink : lm_theme.bar_text, -1);
    ic_skip(w, b.next, b.by, 8, near(a, b.next, b.by, 16) ? ink : lm_theme.bar_text, 1);
    ic_shuffle(w, b.shuf, b.by, a->shuffle ? lm_theme.icon_music : near(a, b.shuf, b.by, 14) ? ink : dim);
    ic_repeat(w, b.rep, b.by, a->repeat ? lm_theme.icon_music : near(a, b.rep, b.by, 14) ? ink : dim, a->repeat == REP_ONE, bg);
    /* the place in the song */
    double pos = position(a), len = c ? c->ms / 1000.0 : 0;
    char t1[16], t2[16];
    fmt_time(pos, t1, sizeof(t1));
    fmt_time(len, t2, sizeof(t2));
    text_right(w, b.sx - 10, b.sy - LM_FONT_H / 2, t1, lm_theme.bar_text);
    wlwin_text(w, b.sx + b.sw + 10, b.sy - LM_FONT_H / 2, len > 0 ? t2 : "", 1, lm_theme.bar_text, 0);
    wlwin_round_fill(w, b.sx, b.sy - 2, b.sw, 4, 2, lm_mix_rgb(bg, lm_theme.bar_text, 0.25));
    if (len > 0) {
        int fx = (int)lround(LM_CLAMP(pos / len, 0.0, 1.0) * b.sw);
        wlwin_round_fill(w, b.sx, b.sy - 2, LM_MAX(4, fx), 4, 2, lm_theme.icon_music);
        if (near(a, b.sx + b.sw / 2, b.sy, b.sw / 2 + 4) && fabs(a->py - b.sy) < 8)
            wlwin_round_fill(w, b.sx + fx - 6, b.sy - 6, 12, 12, 6, ink);
    }
    /* the volume, with the level under it */
    int vy = b.vy;
    wlrail_line(w, b.vx - 22, vy - 3, b.vx - 18, vy - 3, 2, lm_theme.bar_text);
    wlrail_line(w, b.vx - 22, vy + 3, b.vx - 18, vy + 3, 2, lm_theme.bar_text);
    wlrail_line(w, b.vx - 18, vy - 3, b.vx - 13, vy - 7, 2, lm_theme.bar_text);
    wlrail_line(w, b.vx - 18, vy + 3, b.vx - 13, vy + 7, 2, lm_theme.bar_text);
    wlrail_line(w, b.vx - 13, vy - 7, b.vx - 13, vy + 7, 2, lm_theme.bar_text);
    wlwin_round_fill(w, b.vx, vy - 2, b.vw, 4, 2, lm_mix_rgb(bg, lm_theme.bar_text, 0.25));
    int vx = b.vx + a->volume * b.vw / 150;
    wlwin_round_fill(w, b.vx, vy - 2, LM_MAX(4, vx - b.vx), 4, 2, a->volume > 100 ? lm_theme.warn : lm_theme.bar_text_bright);
    wlwin_round_fill(w, vx - 6, vy - 6, 12, 12, 6, lm_theme.bar_text_bright);
    char v[16];
    snprintf(v, sizeof(v), "%d%%", a->volume);
    wlwin_text_small(w, b.vx + b.vw / 2 - 12, vy + 9, v, 0.8, lm_theme.bar_text, 0);
    float l = 0, r = 0;
    if (playing)
        tvplay_level(a->pl, &l, &r);
    wlwin_fill(w, b.vx, vy + 28, (int)(b.vw * LM_MIN(1.0f, l)), 2, lm_theme.icon_music);
    wlwin_fill(w, b.vx, vy + 31, (int)(b.vw * LM_MIN(1.0f, r)), 2, lm_theme.icon_music);
}

/* ---- the rail ---- */

static void ic_albums(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    for (int k = 0; k < 4; k++)
        wlwin_round_fill(w, cx - 8 + (k % 2) * 9, cy - 8 + (k / 2) * 9, 7, 7, 2, c);
}

static void ic_artists(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 4, cy - 9, 8, 8, 4, c);
    wlwin_round_fill(w, cx - 8, cy + 1, 16, 12, 6, c);
    wlwin_fill(w, cx - 8, cy + 8, 16, 5, bg);
}

static void ic_songs(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_round_fill(w, cx - 8, cy + 2, 8, 7, 3, c);
    wlwin_fill(w, cx - 2, cy - 9, 2, 15, c);
    wlrail_line(w, cx - 1, cy - 9, cx + 6, cy - 5, 2, c);
}

static void ic_queue(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    for (int k = 0; k < 3; k++)
        wlwin_fill(w, cx - 8, cy - 7 + k * 5, k == 2 ? 9 : 16, 2, c);
    for (int y = -4; y <= 4; y++)
        wlwin_fill(w, cx + 3, cy + 5 + y, 4 - abs(y), 1, c);
}

static void ic_lists(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    for (int k = 0; k < 3; k++)
        wlwin_fill(w, cx - 8, cy - 7 + k * 5, 10, 2, c);
    wlwin_round_fill(w, cx + 2, cy + 3, 6, 5, 2, c);
    wlwin_fill(w, cx + 6, cy - 7, 2, 12, c);
}

static void ic_folder(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_round_fill(w, cx - 9, cy - 7, 8, 5, 2, c);
    wlwin_round_fill(w, cx - 9, cy - 4, 18, 12, 2, c);
}

static void ic_card(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 9, cy - 7, 18, 14, 3, c);
    wlwin_round_fill(w, cx - 7, cy - 5, 14, 10, 2, bg);
    wlwin_round_fill(w, cx - 5, cy - 3, 5, 5, 2, c);
    wlwin_fill(w, cx + 1, cy - 2, 4, 1, c);
    wlwin_fill(w, cx + 1, cy + 1, 4, 1, c);
}

static void rails(const struct app *a, struct wlrail *L)
{
    static const char *const tips[B_COUNT] = { N_("Albums  1"), N_("Artists  2"), N_("Songs  3"), N_("Queue  4"), N_("Playlists  5"), N_("Folders  L"), N_("Read the folders again  F5"),
                                               N_("Card on the desktop  C"), N_("Help  F1") };
    static void (*const icons[B_COUNT])(struct wlwin *, int, int, uint32_t, uint32_t) = { ic_albums, ic_artists, ic_songs, ic_queue, ic_lists, ic_folder, wlrail_ic_again,
                                                                                          ic_card, NULL };
    const uint32_t base[B_COUNT] = { lm_theme.btn_rose, lm_theme.btn_purple, lm_theme.btn_blue, lm_theme.btn_teal, lm_theme.btn_amber, lm_theme.btn_green, lm_theme.btn_slate,
                                     lm_theme.btn_teal, lm_theme.btn_rose };
    const uint32_t lite[B_COUNT] = { lm_theme.btn_rose_lit, lm_theme.btn_purple_lit, lm_theme.btn_blue_lit, lm_theme.btn_teal_lit, lm_theme.btn_amber_lit, lm_theme.btn_green_lit,
                                     lm_theme.btn_slate_lit, lm_theme.btn_teal_lit, lm_theme.btn_rose_lit };
    memset(L, 0, sizeof(*L));
    L->y1 = a->win.bh > 0 ? a->win.bh : 400;
    L->n = B_COUNT;
    for (int i = 0; i < B_COUNT; i++)
        L->it[i] = (struct wlrail_item){ .tip = tips[i], .icon = icons[i], .text = i == B_HELP ? "?" : NULL, .base = base[i], .lite = lite[i], .show = true,
                                         .lit = (i < V_COUNT && (int)a->view == i) || (i == B_FOLDERS && (a->prompt == P_FOLDERS || a->prompt == P_PICK)) ||
                                                (i == B_RESCAN && a->scan.on) || (i == B_CARD && a->card_on),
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

/* the ✕ of folder k */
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
    wlcard_frame(w, &c, c.w, c.h, tr("Music folders"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    wlwin_text(w, c.x + WLCARD_PAD, c.y + 48, tr("The library is every sound file in these folders and the folders inside them (Network...: a share)."), 1, lm_theme.text_dim, c.w - 2 * WLCARD_PAD);
    struct wlsbar sb;
    folders_sbar(a, &c, &sb);
    int right = folders_right(a, &c);
    for (int k = sb.top; k < a->nfolders && k < sb.top + sb.vis; k++) {
        int y = c.y + 76 + (k - sb.top) * ROW_H;
        wlwin_round_fill(w, c.x + WLCARD_PAD, y, right - c.x - WLCARD_PAD, ROW_H - 2, 6, lm_mix_rgb(lm_theme.background, lm_theme.text, 0.05));
        const char *why = smbfs_is_url(a->folders[k]) ? net_why(a, a->folders[k]) : NULL;
        int ww = why ? LM_MIN(lm_font_text_width(why), (right - c.x) / 3) : 0;
        wlwin_text(w, c.x + WLCARD_PAD + 10, y + 5, a->folders[k], 1, lm_theme.text, right - c.x - WLCARD_PAD - 50 - (why ? ww + 12 : 0));
        if (why)
            wlwin_text(w, right - 34 - ww, y + 5, why, 1, lm_theme.error, ww);
        bool hot = a->has_pointer && folder_x(a, &c, k, a->px, a->py);
        int xx = right - 16, yy = y + ROW_H / 2 - 1;
        wlrail_line(w, xx - 5, yy - 5, xx + 5, yy + 5, 2, hot ? lm_theme.danger : lm_theme.text_dim);
        wlrail_line(w, xx - 5, yy + 5, xx + 5, yy - 5, 2, hot ? lm_theme.danger : lm_theme.text_dim);
    }
    wlsbar_paint(w, &sb, a->fsb_grab >= 0 || (a->has_pointer && wlsbar_has(&sb, a->px, a->py)));
    if (!a->nfolders)
        wlwin_text(w, c.x + WLCARD_PAD + 10, c.y + 81, tr("No folders: the library is empty."), 1, lm_theme.text_dim, 0);
    const char *labels[3] = { N_("Add..."), N_("Network..."), N_("Close") };
    uint32_t colours[3] = { lm_theme.btn_green, lm_theme.btn_teal, lm_theme.btn_blue };
    wlcard_buttons(w, &c, labels, 3, colours, a->c_hover, a->c_down, lm_theme.on_colour);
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
    wlcard_frame(w, &g.c, g.c.w, g.c.h, tr("Add a music folder"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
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
    c->h = 168;
    wlcard_center(&a->win, c);
}

static void paint_save(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    small_rect(a, &c);
    wlcard_frame(w, &c, c.w, c.h, tr("Save the queue as a playlist"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    wlwin_text(w, c.x + WLCARD_PAD, c.y + 46, tr("Its name:"), 1, lm_theme.text_dim, 0);
    wlwin_round_fill(w, c.x + WLCARD_PAD, c.y + 68, c.w - 2 * WLCARD_PAD, 26, 8, lm_theme.field);
    wltext_paint(w, c.x + WLCARD_PAD + 8, c.y + 73, c.w - 2 * WLCARD_PAD - 16, a->field, true, lm_theme.text, lm_theme.button_hover, lm_theme.accent);
    if (a->card_err[0])
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 100, a->card_err, 1, lm_theme.error, c.w - 2 * WLCARD_PAD);
    const char *labels[2] = { N_("Cancel"), N_("Save") };
    uint32_t colours[2] = { lm_theme.btn_slate, lm_theme.btn_green };
    wlcard_buttons(w, &c, labels, 2, colours, a->c_hover, a->c_down, lm_theme.on_colour);
}

/* a card of one line of text and a field: a network folder's address, a user name, a password */
static void paint_field_card(struct app *a, const char *title, const char *text, const char *ok, bool secret)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    small_rect(a, &c);
    wlcard_frame(w, &c, c.w, c.h, title, lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    wlwin_text(w, c.x + WLCARD_PAD, c.y + 46, text, 1, lm_theme.text_dim, c.w - 2 * WLCARD_PAD);
    wlwin_round_fill(w, c.x + WLCARD_PAD, c.y + 68, c.w - 2 * WLCARD_PAD, 26, 8, lm_theme.field);
    if (secret)
        wltext_paint_secret(w, c.x + WLCARD_PAD + 8, c.y + 73, c.w - 2 * WLCARD_PAD - 16, a->field, true, lm_theme.text, lm_theme.button_hover, lm_theme.accent);
    else
        wltext_paint(w, c.x + WLCARD_PAD + 8, c.y + 73, c.w - 2 * WLCARD_PAD - 16, a->field, true, lm_theme.text, lm_theme.button_hover, lm_theme.accent);
    if (a->card_err[0])
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 100, a->card_err, 1, lm_theme.error, c.w - 2 * WLCARD_PAD);
    const char *labels[2] = { N_("Cancel"), ok };
    uint32_t colours[2] = { lm_theme.btn_slate, lm_theme.btn_green };
    wlcard_buttons(w, &c, labels, 2, colours, a->c_hover, a->c_down, lm_theme.on_colour);
}

static void paint_login(struct app *a)
{
    struct smbfs_where wh;
    char text[300];
    if (!smbfs_split(a->login_folder, &wh))
        memset(&wh, 0, sizeof(wh));
    if (a->prompt == P_NETUSER) {
        snprintf(text, sizeof(text), tr("%s does not let a guest in. Your user name there:"), wh.host);
        paint_field_card(a, tr("Log in to the server"), text, tr("Next"), false);
    } else {
        snprintf(text, sizeof(text), tr("The password of %s on %s (kept until the player is closed):"), wh.user, wh.host);
        paint_field_card(a, tr("Log in to the server"), text, tr("Log in"), true);
    }
}

static void paint_delete(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    small_rect(a, &c);
    wlcard_frame(w, &c, c.w, c.h, tr("Delete the playlist"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    char s[300];
    snprintf(s, sizeof(s), tr("\"%s\" is deleted. The songs stay where they are."), a->del_list >= 0 && a->del_list < a->nlists ? a->lists[a->del_list] : "");
    wlwin_text(w, c.x + WLCARD_PAD, c.y + 56, s, 1, lm_theme.text, c.w - 2 * WLCARD_PAD);
    const char *labels[2] = { N_("Cancel"), N_("Delete") };
    uint32_t colours[2] = { lm_theme.btn_slate, lm_theme.btn_red };
    wlcard_buttons(w, &c, labels, 2, colours, a->c_hover, a->c_down, lm_theme.on_colour);
}

static const char *const HP_WELCOME[] = {
    "# The music of this computer",
    N_("Music plays the sound files of your folders: MP3, FLAC, Ogg Vorbis, Opus, M4A (AAC, ALAC) and WAV. Which folders, the Folders button (L) says; at first it is your Music folder."),
    N_("What a file says about itself (the title, the artist, the album, its number, the year, the cover) is read from the file. A cover can also be a picture beside the songs: cover.jpg, folder.jpg, front.jpg or any picture in the album's folder."),
    "## The views",
    N_("Albums (1) shows the covers; a click opens an album, Play plays it from the start, Add puts it after the queue. Artists (2): a click shows that artist's albums. Songs (3) is every song in one list: a click on a column's name sorts by it."),
    N_("Queue (4) is what plays, in order. Playlists (5) are queues you saved (Ctrl+S in the queue); they are M3U files that other players read too."),
    N_("A double click on a song (or Enter) plays the list it is in from that song. The right button gives Play next and Add to the queue."),
};

static const char *const HP_KEYS[] = {
    "# Keys",
    N_("**Space**  play / pause"),
    N_("**Ctrl+Left / Right**  the song before / the next song"),
    N_("**Left / Right**  10 seconds back / on (Shift+Left / Right in the albums)"),
    N_("**+ / -**  louder / softer (up to 150 %)"),
    N_("**S**  shuffle    **R**  repeat: off, all, one"),
    N_("**1 .. 5**  the views    **Ctrl+F** or **/**  search    **Esc**  back"),
    N_("**Delete**  in the queue: the song; in the playlists: the playlist"),
    N_("**L**  folders    **F5**  read the folders again    **C**  the card on the desktop"),
    "**F1**  help    **Ctrl+Q**  quit",
    N_("The keyboard's play, next and previous keys work even when another window has the focus."),
};

static const char *const HP_MORE[] = {
    "# Good to know",
    N_("The folders are read again at every start and with F5. Only new and changed files are opened, so it is quick the second time."),
    N_("A folder of a network drive or of an SSH server is added in Folders with Network... (N): smb://server/share/folder or sftp://server/folder. Write user@server to log in as someone; a password is asked for and kept only while Music runs."),
    N_("Songs follow each other without a gap when they are on this computer."),
    N_("The card on the desktop (C, or the button under the folders) shows what plays, with its cover, a time bar and the buttons. A double click on it brings this window back. C again takes it away."),
    N_("The sound goes the same way as the rest of the desktop's (PipeWire or PulseAudio, else ALSA). Tom on the desktop dances to it."),
    N_("Another `mellagui-music FILE` while this one runs gives it the files: they are added to the queue and the first one plays."),
};

static const struct wlhelp_page HELP[] = {
    { N_("Music"), HP_WELCOME, WLHELP_N(HP_WELCOME) },
    { N_("Keys"), HP_KEYS, WLHELP_N(HP_KEYS) },
    { N_("More"), HP_MORE, WLHELP_N(HP_MORE) },
};

static void help_rect(const struct app *a, struct wlcard *c)
{
    c->w = LM_MIN(820, a->win.bw - 16);
    c->h = LM_MIN(520, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static void paint_help(struct app *a)
{
    struct wlcard c;
    help_rect(a, &c);
    wlcard_frame(&a->win, &c, c.w, c.h, tr("Music - help"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    wlhelp_paint(&a->help, &a->win, &c, a->px, a->py, a->has_pointer);
    const char *label[1] = { N_("Close") };
    uint32_t colour[1] = { lm_theme.btn_blue };
    wlcard_buttons(&a->win, &c, label, 1, colour, a->c_hover, a->c_down, lm_theme.on_colour);
}

/* ---- the whole ---- */

static int card_btn_n(const struct app *a);
static void card_toggle(struct app *a);

static void write_dump(struct app *a)
{
    if (!g_dump)
        return;
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%.*s.new", PATH_MAX - 8, g_dump);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    static const char *const VN[V_COUNT] = { "albums", "artists", "songs", "queue", "playlists" };
    static const char *const RN[3] = { "off", "all", "one" };
    fprintf(f, "state view=%s prompt=%d songs=%d albums=%d artists=%d scanning=%d files=%d read=%d rows=%d sel=%d album=%d list=%d filter=%s artist=%s\n", VN[a->view],
            (int)a->prompt, a->lib.n, a->lib.na, a->lib.nar, a->scan.on, a->scan.files, a->scan.read, a->nrows, a->sel, a->album, a->list, a->filter, a->artist_only);
    fprintf(f, "deskcard on=%d\n", a->card_on);
    fprintf(f, "player queue=%d cur=%d playing=%d paused=%d pos=%.2f vol=%d shuffle=%d repeat=%s state=%d heard=%.2f\n", a->nq, a->qcur, a->pl && !a->paused, a->paused,
            position(a), a->volume, a->shuffle, RN[a->repeat], a->pl ? (int)tvplay_state(a->pl) : -1, a->pl ? tvplay_heard(a->pl) : 0.0);
    if (a->qcur >= 0)
        fprintf(f, "now %s\t%s\t%s\n", a->q[a->qcur].title, a->q[a->qcur].artist, a->q[a->qcur].album);
    for (int i = 0; i < a->nq; i++)
        fprintf(f, "q %d %d %s\n", i, a->order[i], a->q[i].title);
    for (int i = 0; i < a->lib.na; i++)
        fprintf(f, "album %d %s\t%s\t%d\t%d\n", i, a->lib.a[i].name, a->lib.a[i].artist, a->lib.a[i].n, a->lib.a[i].thumb_state);
    int bx, by, bw, bh;
    body_rect(a, &bx, &by, &bw, &bh);
    for (int k = 0; k < a->nrows; k++) {
        int x, y;
        if (grid_view(a)) {
            x = bx + (k % grid_cols(a)) * TILE_W + TILE / 2;
            y = by + (k / grid_cols(a)) * TILE_H - a->scroll + TILE / 2;
        } else {
            x = bx + 120;
            y = by + k * ROW_H - a->scroll + ROW_H / 2;
        }
        if (y < by || y >= by + bh)
            continue;
        const char *name = "";
        switch (a->view) {
        case V_ALBUMS: name = a->album >= 0 ? song_name(&a->lib.s[a->rows[k]]) : a->lib.a[a->rows[k]].name; break;
        case V_ARTISTS: name = a->lib.ar[a->rows[k]].name; break;
        case V_SONGS: name = song_name(&a->lib.s[a->rows[k]]); break;
        case V_QUEUE: name = a->q[a->rows[k]].title; break;
        case V_LISTS: name = a->list >= 0 ? a->lsongs[a->rows[k]].title : a->lists[a->rows[k]]; break;
        default: break;
        }
        fprintf(f, "row %d %d %d %s\n", k, x, y, name);
    }
    for (int i = 0; i < a->nlists; i++)
        fprintf(f, "playlist %s\n", a->lists[i]);
    for (int i = 0; i < a->nfolders; i++)
        fprintf(f, "folder %s\n", a->folders[i]);
    for (int i = 0; i < a->nnotes; i++)
        if (a->notes[i].code)
            fprintf(f, "fnote %d %s\t%s\n", a->notes[i].code, a->notes[i].folder, a->notes[i].why);
    fprintf(f, "net reading=%d stream=%d wait=%d url=%d for=%s\n", a->nj != NULL, a->np != NULL, a->net_wait, a->net_url[0] != 0, a->net_for);
    struct bar b;
    bar_geom(a, &b);
    fprintf(f, "bar play %d %d prev %d next %d shuffle %d repeat %d seek %d %d %d vol %d %d %d\n", b.play, b.by, b.prev, b.next, b.shuf, b.rep, b.sx, b.sy, b.sw, b.vx, b.vy, b.vw);
    int hx, hy, hw, hh;
    head_buttons(a, &hx, &hy, &hw, &hh);
    fprintf(f, "head %d %d %d\n", hx + hw / 2, hy + hh / 2, hx + hw + 10 + hw / 2);
    struct wlrail L;
    rails(a, &L);
    int ys[WLRAIL_MAX];
    wlrail_layout(&L, ys);
    for (int i = 0; i < L.n; i++)
        fprintf(f, "btn %d %d %d\n", i, L.x + WLRAIL_W / 2, ys[i] + WLRAIL_W / 2);
    if (a->prompt == P_FOLDERS || a->prompt == P_PICK || a->prompt == P_SAVE || a->prompt == P_DELETE || a->prompt == P_NETADD || a->prompt == P_NETUSER ||
        a->prompt == P_PASS) {
        struct wlcard c;
        if (a->prompt == P_FOLDERS)
            folders_rect(a, &c);
        else if (a->prompt == P_PICK) {
            struct pick_geom g;
            pick_geom(a, &g);
            c = g.c;
            char base[PATH_MAX];
            pick_base(base, sizeof(base));
            if (g.rows)
                wlpicker_dump(f, &a->pick, base, a->field, g.fx, g.ly, g.fw, g.rows, 0);
        } else
            small_rect(a, &c);
        fprintf(f, "card %d %d %d %d\n", c.x, c.y, c.w, c.h);              /* (a card is a window of its own: the tests click it where it is) */
        if (a->prompt == P_FOLDERS) {
            struct wlsbar sb;
            folders_sbar(a, &c, &sb);
            for (int k = sb.top; k < a->nfolders && k < sb.top + sb.vis; k++)
                fprintf(f, "fdel %d %d %d\n", k, folders_right(a, &c) - 11, c.y + 76 + (k - sb.top) * ROW_H + ROW_H / 2);
            fprintf(f, "sbar folders %d %d %d %d %d %d %d\n", sb.n, sb.vis, sb.top, sb.x + sb.w / 2, sb.y, sb.h, wlsbar_on(&sb));
        }
        int nb = card_btn_n(a);
        for (int k = 0; k < nb; k++) {
            int x, y, w2, h2;
            wlcard_button_rect(&c, k, nb, &x, &y, &w2, &h2);
            fprintf(f, "cbtn %d %d %d\n", k, x + w2 / 2, y + h2 / 2);
        }
        fprintf(f, "field %s\n", a->prompt == P_PASS ? (a->field[0] ? "***" : "") : a->field);
        if (a->card_err[0])
            fprintf(f, "cerr %s\n", a->card_err);
    }
    if (a->msg[0])
        fprintf(f, "msg %s\n", a->msg);
    if (fclose(f) == 0)
        rename(tmp, g_dump);
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    clamp_scroll(a);
    wlwin_fill(w, 0, 0, w->bw, w->bh, lm_theme.background);
    switch (a->view) {
    case V_ALBUMS:
        if (a->album >= 0)
            paint_album(a);
        else
            paint_grid(a);
        break;
    case V_ARTISTS: paint_artists(a); break;
    case V_SONGS: paint_songs(a); break;
    case V_QUEUE: paint_queue(a); break;
    case V_LISTS: paint_lists(a); break;
    default: break;
    }
    paint_bar(a);
    if (a->msg[0] && now_ms() - a->msg_ms < 4000) {
        int tw = LM_MIN(lm_font_text_width(a->msg) + 28, w->bw - WLRAIL_W - 20), x = WLRAIL_W + (w->bw - WLRAIL_W - tw) / 2, y = w->bh - BAR_H - LM_FONT_H - 24;
        wlwin_round_fill(w, x, y, tw, LM_FONT_H + 12, (LM_FONT_H + 12) / 2, lm_theme.bar_deep);
        wlwin_text(w, x + 14, y + 6, a->msg, 1, lm_theme.bar_text_bright, tw - 28);
    }
    struct wlrail L;
    rails(a, &L);
    wlrail_paint(w, &L, &a->ran, a->hover, now_ms(), lm_theme.bar, lm_theme.bar, lm_theme.accent, lm_theme.text);
    switch (a->prompt) {
    case P_FOLDERS: paint_folders(a); break;
    case P_PICK: paint_pick(a); break;
    case P_SAVE: paint_save(a); break;
    case P_DELETE: paint_delete(a); break;
    case P_HELP: paint_help(a); break;
    case P_NETADD: paint_field_card(a, tr("Add a network folder"), tr("smb://server/share/folder or sftp://server/path - user@server to log in"), tr("Add"), false); break;
    case P_NETUSER:
    case P_PASS: paint_login(a); break;
    default: break;
    }
    write_dump(a);
}

/* ================================================================ input ================================================================ */

static void open_album(struct app *a, int album)
{
    a->album = album;
    a->scroll = 0;
    a->sel = -1;
    view_rows(a);
    a->win.redraw = true;
}

static void back(struct app *a)
{
    if (a->search_focus || a->filter[0]) {
        a->search_focus = false;
        a->filter[0] = 0;
    } else if (a->view == V_ALBUMS && a->album >= 0) {
        a->album = -1;
    } else if (a->view == V_ALBUMS && a->artist_only[0]) {
        a->artist_only[0] = 0;
    } else if (a->view == V_LISTS && a->list >= 0) {
        a->list = -1;
    } else {
        return;
    }
    a->scroll = 0;
    a->sel = -1;
    view_rows(a);
    a->win.redraw = true;
}

/* the songs a list view holds (album / songs / playlist) - for "play from here" */
static void activate(struct app *a, int k)
{
    if (k < 0 || k >= a->nrows)
        return;
    switch (a->view) {
    case V_ALBUMS:
        if (a->album < 0)
            open_album(a, a->rows[k]);
        else
            play_songs(a, a->rows, a->nrows, k);
        break;
    case V_ARTISTS:
        snprintf(a->artist_only, sizeof(a->artist_only), "%s", a->lib.ar[a->rows[k]].name);
        a->filter[0] = 0;
        set_view(a, V_ALBUMS);
        break;
    case V_SONGS: play_songs(a, a->rows, a->nrows, k); break;
    case V_QUEUE:
        play_index(a, a->rows[k]);
        a->failed_row = 0;
        break;
    case V_LISTS:
        if (a->list < 0) {
            a->list = a->rows[k];
            list_load(a, a->list);
            a->scroll = 0;
            a->sel = -1;
            view_rows(a);
        } else {
            play_items(a, a->lsongs, a->nlsongs, k);
        }
        break;
    default: break;
    }
    a->failed_row = 0;
    a->win.redraw = true;
}

/* the songs of row k as queue entries: an album's (the grid) or the one song */
static void add_row(struct app *a, int k, bool next)
{
    if (k < 0 || k >= a->nrows)
        return;
    int at = next && a->qcur >= 0 ? a->qcur + 1 : a->nq, n0 = a->nq;
    a->adding_next = next;
    a->added = 0;
    if (a->view == V_ALBUMS && a->album < 0) {
        const struct album *al = &a->lib.a[a->rows[k]];
        for (int i = 0; i < al->n; i++)
            q_add_song(a, at + i, &a->lib.s[al->songs[i]]);
    } else if (a->view == V_SONGS || a->view == V_ALBUMS) {
        q_add_song(a, at, &a->lib.s[a->rows[k]]);
    } else if (a->view == V_LISTS && a->list >= 0) {
        const struct qitem *q = &a->lsongs[a->rows[k]];
        q_add(a, at, q->path, q->title, q->artist, q->album, q->ms);
    }
    a->adding_next = false;
    if (a->nq > n0)
        say(a, next ? trn("%d song will play next", "%d songs will play next", a->nq - n0) : trn("%d song added to the queue", "%d songs added to the queue", a->nq - n0), a->nq - n0);
}

static int g_menu_row = -1;

static void row_menu(struct app *a, int k)
{
    if (a->view == V_ARTISTS || a->view == V_QUEUE || (a->view == V_LISTS && a->list < 0)) {
        if (a->view == V_QUEUE && wlwin_menu(&a->win, tr("Play\nRemove from the queue")))
            g_menu_row = k;
        else if (a->view == V_LISTS && wlwin_menu(&a->win, tr("Open\nDelete...")))
            g_menu_row = k;
        return;
    }
    if (wlwin_menu(&a->win, tr("Play\nPlay next\nAdd to the queue")))
        g_menu_row = k;
}

static void ask_delete(struct app *a, int list)
{
    a->del_list = list;
    a->prompt = P_DELETE;
    a->c_hover = a->c_down = -1;
}

static void menu_event(struct wlwin *w, int index)
{
    struct app *a = w->data;
    int k = g_menu_row;
    g_menu_row = -1;
    if (k < 0 || k >= a->nrows)
        return;
    if (a->view == V_QUEUE) {
        if (index == 0)
            activate(a, k);
        else if (index == 1) {
            q_remove(a, a->rows[k]);
            view_rows(a);
        }
    } else if (a->view == V_LISTS && a->list < 0) {
        if (index == 0)
            activate(a, k);
        else if (index == 1)
            ask_delete(a, a->rows[k]);
    } else if (index == 0) {
        activate(a, k);
    } else if (index == 1 || index == 2) {
        add_row(a, k, index == 1);
    }
    w->redraw = true;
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

static void open_netadd(struct app *a)
{
    a->prompt = P_NETADD;
    snprintf(a->field, sizeof(a->field), "smb://");
    wltext_end(a->field);
    a->card_err[0] = 0;
    a->c_hover = a->c_down = -1;
}

static void netadd_accept(struct app *a)
{
    char f[PATH_MAX];
    snprintf(f, sizeof(f), "%s", a->field);
    size_t l = strlen(f);
    while (l && (f[l - 1] == ' ' || f[l - 1] == '/'))
        f[--l] = 0;
    char *b = f;
    while (*b == ' ')
        b++;
    struct smbfs_where w;
    if (!smbfs_split(b, &w)) {
        snprintf(a->card_err, sizeof(a->card_err), tr("Write it as smb://server/share/folder or sftp://server/folder"));
        return;
    }
    char full[PATH_MAX];
    smbfs_join(&w, full, sizeof(full));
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
    a->ftop = a->nfolders;
    a->folders_set = true;
    conf_save(a);
    a->prompt = P_FOLDERS;
    a->c_hover = a->c_down = -1;
    scan_start(a);
}

static void login_who(const char *folder, char *out, size_t n)
{
    struct smbfs_where w;
    if (!smbfs_split(folder, &w))
        memset(&w, 0, sizeof(w));
    snprintf(out, n, "%s@%s", w.user, w.host);
}

/* the server of `folder` refused: a card asks for a user name (a guest was refused) or the password (none or a wrong one) */
static void ask_login(struct app *a, const char *folder)
{
    struct smbfs_where w;
    char who[200];
    if (!smbfs_split(folder, &w))
        return;
    login_who(folder, who, sizeof(who));
    for (int i = 0; i < a->nasked; i++)
        if (!strcasecmp(a->asked[i], who))
            return;                                                     /* (not given this run: the folder shows "Access denied", F5 asks again) */
    snprintf(a->login_folder, sizeof(a->login_folder), "%s", folder);
    a->field[0] = 0;
    wltext_end(a->field);
    a->card_err[0] = 0;
    if (w.user[0] && smbfs_get_password(w.host, w.user, NULL, 0))
        snprintf(a->card_err, sizeof(a->card_err), tr("Wrong user name or password"));
    a->c_hover = a->c_down = -1;
    a->prompt = w.user[0] ? P_PASS : P_NETUSER;
    a->win.redraw = true;
}

static void login_cancel(struct app *a)
{
    if (a->nasked < MAX_FOLDERS)
        login_who(a->login_folder, a->asked[a->nasked++], sizeof(a->asked[0]));
    memset(a->field, 0, sizeof(a->field));
    a->prompt = P_NONE;
}

static void netuser_accept(struct app *a)
{
    char name[64];
    size_t nl = strlen(a->field);
    memcpy(name, a->field, nl < sizeof(name) ? nl + 1 : 1);
    if (nl >= sizeof(name))
        name[0] = 0;
    struct smbfs_where w;
    if (!name[0] || strpbrk(name, "@:/ ") || !smbfs_split(a->login_folder, &w)) {
        snprintf(a->card_err, sizeof(a->card_err), tr("Give a user name"));
        return;
    }
    snprintf(w.user, sizeof(w.user), "%s", name);
    char now[PATH_MAX];
    smbfs_join(&w, now, sizeof(now));
    for (int i = 0; i < a->nfolders; i++)                               /* the folder's address gets the user: it is asked for that one from now on */
        if (!strcmp(a->folders[i], a->login_folder))
            snprintf(a->folders[i], PATH_MAX, "%s", now);
    a->folders_set = true;
    conf_save(a);
    net_note(a, a->login_folder, 0, "");                                /* (the old address is not in the list any more) */
    snprintf(a->login_folder, sizeof(a->login_folder), "%s", now);
    a->field[0] = 0;
    wltext_end(a->field);
    a->card_err[0] = 0;
    a->prompt = P_PASS;
}

static void pass_accept(struct app *a)
{
    struct smbfs_where w;
    if (smbfs_split(a->login_folder, &w))
        smbfs_password(w.host, w.user, a->field);
    memset(a->field, 0, sizeof(a->field));
    a->prompt = P_NONE;
    say(a, tr("Reading %s ..."), w.host);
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

static void open_save(struct app *a)
{
    if (!a->nq) {
        say(a, tr("The queue is empty"));
        return;
    }
    a->prompt = P_SAVE;
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(a->field, sizeof(a->field), tr("Playlist %Y-%m-%d"), &tm);
    wltext_end(a->field);
    a->card_err[0] = 0;
    a->c_hover = a->c_down = -1;
}

static void save_accept(struct app *a)
{
    char name[200];
    snprintf(name, sizeof(name), "%.190s", a->field);
    for (char *p = name; *p; p++)
        if (*p == '/')
            *p = '-';
    size_t l = strlen(name);
    while (l && name[l - 1] == ' ')
        name[--l] = 0;
    if (!name[0] || name[0] == '.') {
        snprintf(a->card_err, sizeof(a->card_err), tr("Give it a name"));
        return;
    }
    if (!list_save(a, name)) {
        snprintf(a->card_err, sizeof(a->card_err), tr("It could not be saved: %s"), strerror(errno));
        return;
    }
    a->prompt = P_NONE;
    lists_read(a);
    say(a, tr("Saved as the playlist \"%s\""), name);
}

static void delete_accept(struct app *a)
{
    if (a->del_list >= 0 && a->del_list < a->nlists) {
        char path[PATH_MAX];
        list_path(a->lists[a->del_list], path, sizeof(path));
        unlink(path);
    }
    a->prompt = P_NONE;
    a->list = -1;
    lists_read(a);
    view_rows(a);
}

static void press_button(struct app *a, int i)
{
    switch (i) {
    case B_ALBUMS:
        if (a->view == V_ALBUMS) {                                      /* again: all the albums */
            a->album = -1;
            a->artist_only[0] = 0;
        }
        set_view(a, V_ALBUMS);
        break;
    case B_ARTISTS: case B_SONGS: case B_QUEUE: case B_LISTS: set_view(a, (enum view)i); break;
    case B_FOLDERS: open_folders(a); break;
    case B_RESCAN:
        if (!a->scan.on)
            scan_start(a);
        break;
    case B_CARD: card_toggle(a); break;
    case B_HELP:
        a->prompt = P_HELP;
        a->c_hover = a->c_down = -1;
        wlhelp_open(&a->help);
        break;
    default: break;
    }
    a->win.redraw = true;
}

/* a press on the player bar; true when it was there */
static bool bar_press(struct app *a)
{
    struct bar b;
    bar_geom(a, &b);
    if (a->py < b.y)
        return false;
    if (near(a, b.play, b.by, 20))
        play_pause(a);
    else if (near(a, b.prev, b.by, 16)) {
        if (position(a) > 3)
            seek_to(a, 0);
        else
            step_song(a, -1, true);
    } else if (near(a, b.next, b.by, 16))
        step_song(a, 1, true);
    else if (near(a, b.shuf, b.by, 14)) {
        a->shuffle = !a->shuffle;
        make_order(a);
        conf_save(a);
    } else if (near(a, b.rep, b.by, 14)) {
        a->repeat = (enum repeat)((a->repeat + 1) % 3);
        conf_save(a);
    } else if (a->px >= b.sx - 6 && a->px <= b.sx + b.sw + 6 && fabs(a->py - b.sy) < 10 && a->qcur >= 0) {
        a->seek_drag = true;
    } else if (a->px >= b.vx - 6 && a->px <= b.vx + b.vw + 6 && fabs(a->py - b.vy) < 12) {
        set_volume(a, (int)lround((a->px - b.vx) * 150.0 / b.vw));
        a->seek_drag = false;
        conf_save(a);
    }
    a->win.redraw = true;
    return true;
}

static bool head_press(struct app *a)
{
    bool head = (a->view == V_ALBUMS && a->album >= 0) || a->view == V_QUEUE || (a->view == V_LISTS && a->list >= 0);
    if (!head)
        return false;
    int x, y, bw, bh;
    head_buttons(a, &x, &y, &bw, &bh);
    if (a->py < y || a->py >= y + bh)
        return false;
    int k = a->px >= x && a->px < x + bw ? 0 : a->px >= x + bw + 10 && a->px < x + 2 * bw + 10 ? 1 : -1;
    if (k < 0)
        return false;
    if (a->view == V_QUEUE) {
        if (k == 0)
            play_pause(a);
        else {                                                          /* Clear */
            stop_ffmpeg(a);
            for (int i = 0; i < a->nq; i++)
                qitem_free(&a->q[i]);
            a->nq = 0;
            a->qcur = -1;
            a->paused = false;
            a->paused_at = 0;
            now_cover(a);
            view_rows(a);
        }
    } else if (k == 0) {
        activate(a, 0);
    } else {
        int n0 = a->nq;
        for (int i = 0; i < a->nrows; i++) {
            if (a->view == V_ALBUMS)
                q_add_song(a, a->nq, &a->lib.s[a->rows[i]]);
            else
                q_add(a, a->nq, a->lsongs[i].path, a->lsongs[i].title, a->lsongs[i].artist, a->lsongs[i].album, a->lsongs[i].ms);
        }
        say(a, trn("%d song added to the queue", "%d songs added to the queue", a->nq - n0), a->nq - n0);
    }
    a->win.redraw = true;
    return true;
}

static void songs_head_press(struct app *a)
{
    struct col c[5];
    song_cols(a, c, true);
    static const enum sortkey keys[5] = { S_ARTIST, S_TITLE, S_ARTIST, S_ALBUM, S_TIME };
    for (int i = 1; i < 5; i++)
        if (a->px >= c[i].x && a->px < c[i].x + c[i].w) {
            if (a->sort == keys[i])
                a->sort_desc = !a->sort_desc;
            else {
                a->sort = keys[i];
                a->sort_desc = false;
            }
            view_rows(a);
            a->win.redraw = true;
            return;
        }
}

/* the card's pointer: buttons, the drag of its title, a click outside closes */
static int card_btn_n(const struct app *a) { return a->prompt == P_HELP ? 1 : a->prompt == P_FOLDERS ? 3 : 2; }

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

static void card_ok(struct app *a, int k)
{
    switch (a->prompt) {
    case P_FOLDERS:
        if (k == 0)
            open_pick(a);
        else if (k == 1)
            open_netadd(a);
        else
            a->prompt = P_NONE;
        break;
    case P_NETADD:
        if (k == 1)
            netadd_accept(a);
        else
            a->prompt = P_FOLDERS;
        break;
    case P_NETUSER:
    case P_PASS:
        if (k == 1)
            (a->prompt == P_PASS ? pass_accept : netuser_accept)(a);
        else
            login_cancel(a);
        break;
    case P_PICK:
        if (k == 1)
            pick_accept(a);
        else
            a->prompt = P_FOLDERS;
        break;
    case P_SAVE:
        if (k == 1)
            save_accept(a);
        else
            a->prompt = P_NONE;
        break;
    case P_DELETE:
        if (k == 1)
            delete_accept(a);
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
            if (a->prompt == P_NETUSER || a->prompt == P_PASS)
                login_cancel(a);
            else
                a->prompt = a->prompt == P_PICK || a->prompt == P_NETADD ? P_FOLDERS : P_NONE;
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
        } else if (a->prompt == P_SAVE || a->prompt == P_NETADD || a->prompt == P_NETUSER || a->prompt == P_PASS) {
            if (a->py >= c.y + 68 && a->py < c.y + 94)
                (a->prompt == P_PASS ? wltext_click_secret : wltext_click)(a->field, (int)a->px - (c.x + WLCARD_PAD + 8), (a->win.mods & LM_MOD_SHIFT) != 0);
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
    int bx, by, bw, bh;
    body_rect(a, &bx, &by, &bw, &bh);
    struct wlsbar sb = { bx + bw - wlsbar_w(), by, wlsbar_w(), bh, content_h(a), bh, a->scroll };
    if (op == LM_WL_POINTER_EVT_AXIS) {
        struct bar b;
        bar_geom(a, &b);
        double v = lm_fixed_to_double(args[2].f);
        if (args[1].u == 0 && a->py >= b.y && a->px >= b.vx - 30) {     /* the wheel on the volume */
            set_volume(a, a->volume + (v > 0 ? -5 : 5));
            conf_save(a);
        } else if (args[1].u == 0) {
            a->scroll += v > 0 ? ROW_H * 3 : -ROW_H * 3;
            clamp_scroll(a);
        }
        w->redraw = true;
        return;
    }
    struct wlrail L;
    rails(a, &L);
    if (op == LM_WL_POINTER_EVT_MOTION) {
        if (a->seek_drag)
            w->redraw = true;
        if (a->sb_grab >= 0) {
            a->scroll = wlsbar_drag(&sb, a->py, a->sb_grab);
            w->redraw = true;
        }
        int hover = wlrail_at(&L, a->px, a->py);
        if (hover != a->hover)
            a->hover = hover;
        w->redraw = true;                                               /* (the rows light under the pointer) */
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON)
        return;
    uint32_t button = args[2].u, t = args[1].u;
    if (args[3].u != 1) {                                               /* a release */
        if (a->seek_drag) {
            struct bar b;
            bar_geom(a, &b);
            a->seek_drag = false;
            if (a->qcur >= 0)
                seek_to(a, LM_CLAMP((a->px - b.sx) / b.sw, 0.0, 1.0) * a->q[a->qcur].ms / 1000.0);
        }
        a->sb_grab = -1;
        return;
    }
    int bi = wlrail_at(&L, a->px, a->py);
    if (bi >= 0 && button == 272) {
        wlrail_press(&a->ran, bi, now_ms());
        press_button(a, bi);
        return;
    }
    if (button == 272 && bar_press(a))
        return;
    a->search_focus = false;
    if (button == 272 && a->py >= 12 && a->py < 40 && a->px >= w->bw - PAD - 260) {      /* the search field */
        a->search_focus = true;
        wltext_end(a->filter);
        w->redraw = true;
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
        if (head_press(a))
            return;
        if (a->view == V_SONGS && a->py >= by - ROW_H && a->py < by) {
            songs_head_press(a);
            return;
        }
    }
    int k = row_at(a, a->px, a->py);
    if (k < 0) {
        w->redraw = true;
        return;
    }
    if (button == 273) {
        a->sel = k;
        row_menu(a, k);
        w->redraw = true;
        return;
    }
    if (button != 272)
        return;
    bool dbl = k == a->click_row && t - a->click_ms <= (uint32_t)lm_metrics.double_click_ms;
    a->click_row = k;
    a->click_ms = t;
    a->sel = k;
    if (dbl || grid_view(a) || a->view == V_ARTISTS || (a->view == V_LISTS && a->list < 0)) {
        a->click_row = -1;
        activate(a, k);
    }
    w->redraw = true;
}

static void move_sel(struct app *a, int d)
{
    if (!a->nrows)
        return;
    a->sel = LM_CLAMP((a->sel < 0 ? (d > 0 ? -1 : a->nrows) : a->sel) + d, 0, a->nrows - 1);
    show_row(a, a->sel);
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
        else if (c == 'n')
            open_netadd(a);
        return;
    }
    if (a->prompt == P_DELETE) {
        if (ks == LM_KS_Escape)
            a->prompt = P_NONE;
        else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
            delete_accept(a);
        return;
    }
    if (a->prompt == P_NETADD || a->prompt == P_NETUSER || a->prompt == P_PASS) {
        if (ks == LM_KS_Escape) {
            if (a->prompt == P_NETADD)
                a->prompt = P_FOLDERS;
            else
                login_cancel(a);
        } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
            (a->prompt == P_NETADD ? netadd_accept : a->prompt == P_PASS ? pass_accept : netuser_accept)(a);
        } else if (a->prompt == P_PASS && (((a->win.mods & LM_MOD_CTRL) && ks != 'v' && ks != 'V' && ks != 'a' && ks != 'A') ||
                                           (ks == LM_KS_Delete && (a->win.mods & LM_MOD_SHIFT)))) {
            /* a password is never copied or cut to the clipboard (as in the file manager) */
        } else if (wltext_edit(&a->clip, a->field, sizeof(a->field), ks, a->win.mods)) {
            a->card_err[0] = 0;
        }
        return;
    }
    if (a->prompt == P_SAVE) {
        if (ks == LM_KS_Escape)
            a->prompt = P_NONE;
        else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
            save_accept(a);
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

static void media_key(struct app *a, uint32_t code)
{
    if (code == MK_PLAYPAUSE || code == MK_PLAYCD)
        play_pause(a);
    else if (code == MK_NEXTSONG)
        step_song(a, 1, true);
    else if (code == MK_PREVSONG)
        step_song(a, -1, true);
    else if ((code == MK_STOPCD || code == MK_STOP) && a->qcur >= 0 && !a->paused)
        play_pause(a);
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op != LM_WL_KEYBOARD_EVT_KEY || args[3].u == 0)
        return;
    uint32_t code = args[2].u;
    if (code == MK_PLAYPAUSE || code == MK_PLAYCD || code == MK_NEXTSONG || code == MK_PREVSONG || code == MK_STOPCD || code == MK_STOP) {
        media_key(a, code);
        w->redraw = true;
        return;
    }
    uint32_t ks = lm_keymap_keysym(code, w->mods);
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
    if (a->search_focus) {
        if (ks == LM_KS_Escape) {
            back(a);
        } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter || ks == LM_KS_Down || ks == LM_KS_Tab) {
            a->search_focus = false;
            if (a->nrows)
                a->sel = 0;
        } else if (wltext_edit(&a->clip, a->filter, sizeof(a->filter), ks, w->mods)) {
            if (a->view == V_QUEUE || (a->view == V_ALBUMS && a->album >= 0) || (a->view == V_LISTS && a->list >= 0)) {
                a->view = V_SONGS;                                      /* (these lists are not searched: the songs are) */
                a->album = -1;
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
        } else if (c == 's')
            open_save(a);
        else if (ks == LM_KS_Left)
            step_song(a, -1, true);
        else if (ks == LM_KS_Right)
            step_song(a, 1, true);
        return;
    }
    if (c >= '1' && c <= '5')
        press_button(a, c - '1');
    else if (c == '/') {
        a->search_focus = true;
        wltext_end(a->filter);
    } else if (c == ' ')
        play_pause(a);
    else if (c == 's') {
        a->shuffle = !a->shuffle;
        make_order(a);
        conf_save(a);
        say(a, a->shuffle ? tr("Shuffle on") : tr("Shuffle off"));
    } else if (c == 'r') {
        a->repeat = (enum repeat)((a->repeat + 1) % 3);
        conf_save(a);
        say(a, a->repeat == REP_ALL ? tr("Repeat all") : a->repeat == REP_ONE ? tr("Repeat this song") : tr("Repeat off"));
    } else if (c == 'l')
        open_folders(a);
    else if (c == 'c')
        card_toggle(a);
    else if (c == '+' || c == '=') {
        set_volume(a, a->volume + 5);
        conf_save(a);
    } else if (c == '-') {
        set_volume(a, a->volume - 5);
        conf_save(a);
    } else if (ks == LM_KS_F1)
        press_button(a, B_HELP);
    else if (ks == LM_KS_F1 + 4)
        press_button(a, B_RESCAN);
    else if (ks == LM_KS_Escape || ks == LM_KS_BackSpace)
        back(a);
    else if (ks == LM_KS_Left || ks == LM_KS_Right) {
        if (grid_view(a) && !(w->mods & LM_MOD_SHIFT))
            move_sel(a, ks == LM_KS_Left ? -1 : 1);
        else
            seek_to(a, position(a) + (ks == LM_KS_Left ? -SEEK_STEP : SEEK_STEP));
    } else if (ks == LM_KS_Up || ks == LM_KS_Down)
        move_sel(a, (ks == LM_KS_Up ? -1 : 1) * (grid_view(a) ? grid_cols(a) : 1));
    else if (ks == LM_KS_Page_Up || ks == LM_KS_Page_Down) {
        int x, y, bw, bh;
        body_rect(a, &x, &y, &bw, &bh);
        a->scroll += (ks == LM_KS_Page_Up ? -1 : 1) * (bh - ROW_H);
        clamp_scroll(a);
    } else if (ks == LM_KS_Home) {
        a->scroll = 0;
        a->sel = a->nrows ? 0 : -1;
    } else if (ks == LM_KS_End) {
        a->sel = a->nrows - 1;
        if (a->sel >= 0)
            show_row(a, a->sel);
    } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
        if (a->sel >= 0)
            activate(a, a->sel);
        else if (a->nrows && a->view != V_ARTISTS && !grid_view(a) && !(a->view == V_LISTS && a->list < 0))
            activate(a, 0);
    } else if (ks == LM_KS_Delete) {
        if (a->view == V_QUEUE && a->sel >= 0) {
            q_remove(a, a->rows[a->sel]);
            view_rows(a);
        } else if (a->view == V_LISTS) {
            int k = a->list >= 0 ? a->list : a->sel >= 0 ? a->rows[a->sel] : -1;
            if (k >= 0)
                ask_delete(a, k);
        }
    }
}

static void global_event(struct wlwin *w, uint32_t name, const char *iface, uint32_t ver)
{
    struct app *a = w->data;
    wlclip_global(&a->clip, w, name, iface, ver);
}

/* ================================================================ the desktop card ================================================================ */

static volatile sig_atomic_t g_term;                                    /* SIGTERM / SIGHUP: end as by Ctrl+Q (the card's file goes away) */

static void on_term(int sig)
{
    (void)sig;
    g_term = 1;
}

static void runtime_file(const char *name, char *out, size_t n)
{
    const char *rt = getenv("XDG_RUNTIME_DIR");
    snprintf(out, n, "%s/%s", rt && *rt ? rt : "/tmp", name);
}

static int64_t wall_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void one_line(char *dst, size_t n, const char *s)              /* (no line breaks in a value of the file) */
{
    snprintf(dst, n, "%s", s ? s : "");
    for (char *c = dst; *c; c++)
        if (*c == '\n' || *c == '\r')
            *c = ' ';
}

/* The cover of the song playing for the card: a P6 picture (the card needs no decoder), written when the song's cover changes. */
static void cover_write(struct app *a)
{
    if (a->cover_of == a->qcur)
        return;
    a->cover_of = a->qcur;
    char path[PATH_MAX], tmp[PATH_MAX + 8];
    runtime_file("mellagui-music.cover.ppm", path, sizeof(path));
    if (!a->now_cover.px || a->now_cover.w <= 0 || a->now_cover.h <= 0) {
        unlink(path);
        a->cover_serial = 0;
        return;
    }
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    FILE *f = fopen(tmp, "wb");
    if (!f)
        return;
    int w = a->now_cover.w, h = a->now_cover.h;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    uint8_t *row = malloc((size_t)w * 3);
    for (int y = 0; row && y < h; y++) {
        for (int x = 0; x < w; x++) {
            uint32_t p = a->now_cover.px[(size_t)y * (size_t)w + (size_t)x];
            row[x * 3] = (uint8_t)(p >> 16);
            row[x * 3 + 1] = (uint8_t)(p >> 8);
            row[x * 3 + 2] = (uint8_t)p;
        }
        fwrite(row, 3, (size_t)w, f);
    }
    free(row);
    if (fclose(f) == 0 && rename(tmp, path) == 0)
        a->cover_serial++;
    else
        unlink(tmp);
}

/* $XDG_RUNTIME_DIR/mellagui-music.now: what plays, for the card. Written by the player that has the socket, when something in it changes (the place:
 * when it is not where the last one said it would be by now). Taken away when the player ends. */
static void now_write(struct app *a, bool gone)
{
    if (a->rfd < 0)
        return;
    char path[PATH_MAX], tmp[PATH_MAX + 8];
    runtime_file("mellagui-music.now", path, sizeof(path));
    if (gone) {
        unlink(path);
        if (a->qcur < 0) {                                              /* (a remembered song keeps its cover for the card: see the session) */
            runtime_file("mellagui-music.cover.ppm", path, sizeof(path));
            unlink(path);
        }
        return;
    }
    if (a->qcur >= 0)
        now_cover(a);
    cover_write(a);
    char title[400] = "", artist[200] = "", album[200] = "";
    double len = 0, pos = position(a);
    const char *state = a->qcur < 0 ? "stopped" : a->paused || !a->pl ? (a->np || a->net_wait ? "loading" : "paused") : "playing";
    if (a->qcur >= 0 && a->qcur < a->nq) {
        one_line(title, sizeof(title), a->q[a->qcur].title);
        one_line(artist, sizeof(artist), a->q[a->qcur].artist);
        one_line(album, sizeof(album), a->q[a->qcur].album);
        len = a->q[a->qcur].ms / 1000.0;
    }
    if (!strcmp(state, "loading"))
        state = "playing";
    char sig[sizeof(a->now_sig)];
    snprintf(sig, sizeof(sig), "%s|%d|%.300s|%d|%d|%d|%d", state, a->qcur, title, a->cover_serial, a->shuffle, (int)a->repeat, a->nq);
    int64_t now = wall_ms();
    double expect = a->now_pos + (!strcmp(state, "playing") ? (double)(now - a->now_at) / 1000.0 : 0);
    if (!strcmp(sig, a->now_sig) && fabs(expect - pos) < 0.6)
        return;
    snprintf(a->now_sig, sizeof(a->now_sig), "%s", sig);
    a->now_pos = pos;
    a->now_at = now;
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    fprintf(f, "pid=%d\nstate=%s\ntitle=%s\nartist=%s\nalbum=%s\nlength=%.3f\npos=%.3f\nat=%lld\ncover=%d\nshuffle=%d\nrepeat=%s\nqueue=%d\n", (int)getpid(),
            state, title, artist, album, len, pos, (long long)now, a->cover_serial, a->shuffle, a->repeat == REP_ALL ? "all" : a->repeat == REP_ONE ? "one" : "off",
            a->nq);
    if (fclose(f) == 0)
        rename(tmp, path);
    else
        unlink(tmp);
}

/* the card's process, 0 = none: it writes its pid into $XDG_RUNTIME_DIR/mellagui-music-card.pid, and the process must still be
 * "mellagui-gadget music" */
static int card_pid(void)
{
    return deskcard_pid("music");
}

/* The card on the desktop and away again (deskcard.h). */
static void card_toggle(struct app *a)
{
    int r = deskcard_toggle("music", "300x128", "What plays, on the desktop; written by mellagui-music");
    a->card_on = r != 0;
    say(a, r == 0 ? tr("The music card is off the desktop") : r == 1 ? tr("What plays is now a card on the desktop")
                                                                 : tr("The card shows now, but could not be saved for the next time"));
    a->win.redraw = true;
}

/* ================================================================ one player: the socket ================================================================ */

static void sock_addr(struct sockaddr_un *sa, char *path, size_t n)
{
    const char *rt = getenv("XDG_RUNTIME_DIR");
    snprintf(path, n, "%s/mellagui-music.sock", rt && *rt ? rt : "/tmp");
    memset(sa, 0, sizeof(*sa));
    sa->sun_family = AF_UNIX;
    snprintf(sa->sun_path, sizeof(sa->sun_path), "%s", path);
}

/* Sends one message ("cmd\0arg\0arg..."); true when a player took it. */
static bool remote_send(const char *msg, size_t len)
{
    struct sockaddr_un sa;
    char path[108];
    sock_addr(&sa, path, sizeof(path));
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return false;
    bool ok = sendto(fd, msg, len, 0, (struct sockaddr *)&sa, sizeof(sa)) == (ssize_t)len;
    close(fd);
    return ok;
}

static void remote_listen(struct app *a)
{
    struct sockaddr_un sa;
    sock_addr(&sa, a->sock_path, sizeof(a->sock_path));
    if (remote_send("ping", 5))                                         /* another player has it */
        return;
    a->rfd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (a->rfd < 0)
        return;
    unlink(a->sock_path);                                               /* (a socket left by a player that crashed: nobody answers on it) */
    if (bind(a->rfd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        close(a->rfd);
        a->rfd = -1;
        a->sock_path[0] = 0;
        return;
    }
    chmod(a->sock_path, 0600);
}

static void remote_files(struct app *a, const char *const *files, int n, bool play);

static void remote_read(struct app *a)
{
    char buf[65536];
    for (;;) {
        struct sockaddr_un from;
        socklen_t fl = sizeof(from);
        ssize_t k = recvfrom(a->rfd, buf, sizeof(buf) - 1, 0, (struct sockaddr *)&from, &fl);
        if (k <= 0)
            return;
        buf[k] = 0;
        const char *args[256];
        int n = 0;
        for (size_t off = strlen(buf) + 1; off < (size_t)k && n < 256; off += strlen(buf + off) + 1)
            args[n++] = buf + off;
        if (!strcmp(buf, "play-pause"))
            play_pause(a);
        else if (!strcmp(buf, "play") && (a->paused || a->qcur < 0))
            play_pause(a);
        else if ((!strcmp(buf, "pause") || !strcmp(buf, "stop")) && a->qcur >= 0 && !a->paused)
            play_pause(a);
        else if (!strcmp(buf, "next"))
            step_song(a, 1, true);
        else if (!strcmp(buf, "previous"))
            step_song(a, -1, true);
        else if (!strcmp(buf, "files"))
            remote_files(a, args, n, true);
        else if (!strcmp(buf, "seek") && n >= 1)                       /* the card's time bar */
            seek_to(a, atof(args[0]));
        else if (!strcmp(buf, "show")) {                                /* the card: the window to the front (none: open it) */
            if (a->win.c)
                wlwin_raise(&a->win);
            else
                a->want_show = true;
        }
        a->win.redraw = true;
    }
}

/* files from the command line (here or of a second start): to the end of the queue, the first plays */
static void remote_files(struct app *a, const char *const *files, int n, bool play)
{
    int first = a->nq;
    for (int i = 0; i < n; i++) {
        char full[PATH_MAX];
        if (files[i][0] != '/' && realpath(files[i], full))
            q_add_file(a, a->nq, full);
        else
            q_add_file(a, a->nq, files[i]);
    }
    if (play && a->nq > first) {
        play_index(a, first);
        if (a->win.c)
            set_view(a, V_QUEUE);
    }
}

/* ================================================================ the session: what was playing, and no window ================================================================ */

/* $XDG_CONFIG_HOME/mellagui/music-session: the queue, the song and the place, written when the player ends (or goes on without a window). The next
 * player gets them back (paused), and the card shows them while no player runs; its Play starts a player without a window (--background). Same
 * key=value lines as the .now file for the card, then one `song=PATH TAB TITLE TAB ARTIST TAB ALBUM TAB MS` line for each song of the queue. */
#define SESSION_MAX 10000

static void session_path(char *out, size_t n)
{
    char d[PATH_MAX - 32];
    conf_dir(d, sizeof(d));
    snprintf(out, n, "%s/music-session", d);
}

static void session_field(char *dst, size_t n, const char *s)
{
    one_line(dst, n, s);
    for (char *c = dst; *c; c++)
        if (*c == '\t')
            *c = ' ';
}

static bool session_song_ok(const struct qitem *q)
{
    return !strpbrk(q->path, "\t\n\r");
}

static void session_save(struct app *a)
{
    if (a->rfd < 0)                                                     /* (only the player that has the socket: a second window is not the player) */
        return;
    char path[PATH_MAX], tmp[PATH_MAX + 8];
    session_path(path, sizeof(path));
    if (a->nq <= 0) {
        unlink(path);
        return;
    }
    char d[PATH_MAX];
    conf_dir(d, sizeof(d));
    cli_make_dirs(d);
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    int cur = -1, n = 0;
    for (int i = 0; i < a->nq && n < SESSION_MAX; i++) {
        if (!session_song_ok(&a->q[i]))
            continue;
        if (i == a->qcur)
            cur = n;
        n++;
    }
    char title[400] = "", artist[200] = "", album[200] = "";
    double len = 0;
    if (cur >= 0) {
        session_field(title, sizeof(title), a->q[a->qcur].title);
        session_field(artist, sizeof(artist), a->q[a->qcur].artist);
        session_field(album, sizeof(album), a->q[a->qcur].album);
        len = a->q[a->qcur].ms / 1000.0;
    }
    fprintf(f, "state=paused\nqueue=%d\ncurrent=%d\npos=%.3f\nlength=%.3f\ntitle=%s\nartist=%s\nalbum=%s\n", n, cur, cur >= 0 ? position(a) : 0.0, len, title,
            artist, album);
    int k = 0;
    for (int i = 0; i < a->nq && k < n; i++) {
        const struct qitem *q = &a->q[i];
        if (!session_song_ok(q))
            continue;
        char t[400], ar[200], al[200];
        session_field(t, sizeof(t), q->title);
        session_field(ar, sizeof(ar), q->artist);
        session_field(al, sizeof(al), q->album);
        fprintf(f, "song=%s\t%s\t%s\t%s\t%u\n", q->path, t, ar, al, (unsigned)q->ms);
        k++;
    }
    if (fclose(f) == 0)
        rename(tmp, path);
    else
        unlink(tmp);
}

/* The queue and the place of the last session, paused. False when there is none (or nothing of it can be played). */
static bool session_restore(struct app *a)
{
    char path[PATH_MAX];
    session_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f)
        return false;
    char *line = NULL;
    size_t cap = 0;
    int cur = -1, idx = 0, mapped = -1;
    double pos = 0;
    while (getline(&line, &cap, f) > 0) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, "current=", 8)) {
            cur = atoi(line + 8);
        } else if (!strncmp(line, "pos=", 4)) {
            pos = atof(line + 4);
        } else if (!strncmp(line, "song=", 5) && idx < SESSION_MAX) {
            char *fld[5] = { line + 5, NULL, NULL, NULL, NULL };
            int nf = 1;
            for (char *c = line + 5; *c && nf < 5; c++)
                if (*c == '\t') {
                    *c = 0;
                    fld[nf++] = c + 1;
                }
            if (nf < 5)
                continue;
            int at = idx++;
            if (fld[0][0] == '/' && access(fld[0], R_OK) < 0)           /* (a file that is gone: left out) */
                continue;
            if (at == cur)
                mapped = a->nq;
            q_add(a, a->nq, fld[0], fld[1], fld[2], fld[3], (uint32_t)strtoul(fld[4], NULL, 10));
        }
    }
    free(line);
    fclose(f);
    if (a->nq == 0)
        return false;
    a->qcur = mapped;
    a->paused = mapped >= 0;
    a->paused_at = mapped >= 0 ? LM_MAX(0.0, pos) : 0;
    make_order(a);
    if (mapped >= 0)
        now_cover(a);
    return true;
}

/* The window was closed (the X button, not Ctrl+Q): when music plays and the card is on the desktop, the player goes on without a window. */
static bool win_close(struct wlwin *w)
{
    struct app *a = w->data;
    a->want_bg = a->rfd >= 0 && a->qcur >= 0 && !a->paused && card_pid() != 0;
    return true;
}

static const struct wlwin_ops g_ops = { .paint = paint, .global = global_event, .pointer = pointer_event, .keyboard = keyboard_event, .menu = menu_event,
                                        .close = win_close };

static void window_drop(struct app *a)
{
    wlclip_release(&a->clip);
    memset(&a->clip, 0, sizeof(a->clip));
    if (a->win.pixels)
        munmap(a->win.pixels, a->win.map_size);
    wlwin_destroy(&a->win);
    memset(&a->win, 0, sizeof(a->win));
}

static int window_open(struct app *a, int w, int h)
{
    if (wlwin_connect(&a->win, "mellagui-music", &g_ops, a) < 0)
        return -1;
    wlclip_attach(&a->clip, &a->win);
    if (wlwin_open(&a->win, tr("Music"), "mellagui.music", w, h, 640, 480) < 0)
        return -1;
    a->win.redraw = true;
    return 0;
}

/* Without a window: the music plays, the card's words come through the socket. True = the window is asked for (open it), false = the end (paused,
 * stopped, SIGTERM). */
static bool bg_loop(struct app *a)
{
    while (!g_term) {
        int64_t now = now_ms();
        player_tick(a, now);
        now_write(a, false);
        if (a->want_show) {
            a->want_show = false;
            return true;
        }
        if (a->qcur < 0 || (a->paused && !a->next_at && !a->np))
            return false;
        struct pollfd pf[1 + TVPLAY_NPOLL];
        int timeout = -1;
        pf[0] = (struct pollfd){ .fd = a->rfd, .events = POLLIN };
        int n = 1 + tvplay_poll(a->pl, pf + 1, now, &timeout);
        if (timeout < 0 || timeout > 100)
            timeout = 100;
        if (poll(pf, (nfds_t)n, timeout) > 0 && (pf[0].revents & POLLIN))
            remote_read(a);
    }
    return false;
}

/* ================================================================ main ================================================================ */

static int selftest(void)
{
    char dir[] = "/tmp/mellagui-music-test-XXXXXX";
    if (!mkdtemp(dir)) {
        perror("mkdtemp");
        return 1;
    }
    int bad = mtags_selftest(dir) + smbfs_selftest();
    /* the albums: one folder with a record of two artists and no album artist is one album of "Various artists" */
    struct library l = { 0 };
    const char *rows[][5] = { { "/m/A/1.mp3", "One", "X", "Rec", "" }, { "/m/A/2.mp3", "Two", "Y", "Rec", "" }, { "/m/B/1.mp3", "Three", "X", "Rec", "" },
                              { "/m/C/1.mp3", "Four", "Z", "", "" } };
    for (int i = 0; i < 4; i++) {
        struct song *s = lib_add(&l);
        s->path = dupe(rows[i][0]);
        s->title = dupe(rows[i][1]);
        s->artist = dupe(rows[i][2]);
        s->album = dupe(rows[i][3]);
        s->aartist = dupe(rows[i][4]);
        s->genre = dupe("");
        s->track = 2 - i % 2;                                           /* ("Two" is the first of its album) */
    }
    lib_group(&l);
    if (l.na != 3 || l.nar != 3) {
        fprintf(stderr, "selftest: %d albums, %d artists\n", l.na, l.nar);
        bad++;
    }
    for (int i = 0; i < l.na; i++)
        if (!strcmp(l.a[i].name, "Rec") && l.a[i].n == 2 && (strcmp(l.a[i].artist, "Various artists") || strcmp(l.s[l.a[i].songs[0]].title, "Two"))) {
            fprintf(stderr, "selftest: the album of two artists is %s, first %s\n", l.a[i].artist, l.s[l.a[i].songs[0]].title);
            bad++;
        }
    bool c = false;
    for (int i = 0; i < l.na; i++)
        c |= !strcmp(l.a[i].name, "C") && !strcmp(l.a[i].artist, "Z");
    if (!c) {
        fprintf(stderr, "selftest: a folder without album names is not an album of its own\n");
        bad++;
    }
    lib_clear(&l);
    char cmd[PATH_MAX];
    snprintf(cmd, sizeof(cmd), "rm -rf -- '%s'", dir);
    if (system(cmd) != 0) {}
    printf("mellagui-music selftest %s\n", bad ? "FAILED" : "ok");
    return bad ? 1 : 0;
}

int main(int argc, char **argv)
{
    if (getenv("MELLAGUI_ASKPASS"))                                     /* ssh asks for an SSH server's password through this program (sftp.h) */
        return sftp_askpass_main();
    int win_w = 1060, win_h = 720;
    enum view view = V_ALBUMS;
    const char *files[256];
    int nfiles = 0;
    const char *bg_word = NULL;                                         /* --background WORD: no window; the last session goes on (play|next|previous) */
    for (int i = 1; i < argc; i++) {
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(argv[i], "--selftest"))
            return selftest();
        if (!strcmp(argv[i], "--stream"))                               /* the helper of a network song (netstream.h starts this program so) */
            return netstream_serve_main();
        if (!strcmp(argv[i], "--remote") && v) {
            static const char *const ok[] = { "play-pause", "play", "pause", "next", "previous", "stop" };
            for (size_t k = 0; k < sizeof(ok) / sizeof(ok[0]); k++)
                if (!strcmp(v, ok[k]))
                    return remote_send(v, strlen(v) + 1) ? 0 : 1;
            fprintf(stderr, "mellagui-music: --remote play-pause|play|pause|next|previous|stop\n");
            return 2;
        }
        if (!strcmp(argv[i], "--background") && v && (!strcmp(v, "play") || !strcmp(v, "next") || !strcmp(v, "previous"))) {
            bg_word = v;
            i++;
        } else if (!strcmp(argv[i], "--size") && v && sscanf(v, "%dx%d", &win_w, &win_h) == 2 && win_w >= 300 && win_h >= 300) {
            i++;
        } else if (!strcmp(argv[i], "--view") && v) {
            view = !strcmp(v, "artists") ? V_ARTISTS : !strcmp(v, "songs") ? V_SONGS : !strcmp(v, "queue") ? V_QUEUE : !strcmp(v, "playlists") ? V_LISTS : V_ALBUMS;
            i++;
        } else if (argv[i][0] != '-' && nfiles < 256) {
            files[nfiles++] = argv[i];
        } else {
            fprintf(stderr, "usage: mellagui-music [--size WxH] [--view albums|artists|songs|queue|playlists] [FILE ...] | --background play|next|previous | --remote CMD | --selftest\n");
            return 2;
        }
    }
    if (nfiles) {                                                       /* a player runs already: it takes the files */
        char msg[65536];
        size_t n = 0;
        memcpy(msg, "files", 6);
        n = 6;
        for (int i = 0; i < nfiles; i++) {
            char full[PATH_MAX];
            const char *p = realpath(files[i], full) ? full : files[i];
            size_t l = strlen(p) + 1;
            if (n + l > sizeof(msg))
                break;
            memcpy(msg + n, p, l);
            n += l;
        }
        if (remote_send(msg, n))
            return 0;
    }
    wlwin_hidpi();
    lm_theme_load_env();
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_DFL);                                           /* (a parent that ignored it: tvplay waits for its ffmpeg) */
    signal(SIGTERM, on_term);
    signal(SIGHUP, on_term);
    srandom((unsigned)time(NULL) ^ (unsigned)getpid());
    g_dump = getenv("MELLAGUI_MUSIC_DUMP");
    static struct app a;
    a.hover = -1;
    a.album = -1;
    a.list = -1;
    a.sel = -1;
    a.qcur = -1;
    a.now_cover_of = -1;
    a.cover_of = -2;
    a.sb_grab = -1;
    a.fsb_grab = -1;
    a.click_row = -1;
    a.c_hover = a.c_down = -1;
    a.rfd = -1;
    a.del_list = -1;
    a.net_hold = -1;
    lm_jpeg_encode_init();
    conf_load(&a);
    cache_load(&a);
    lists_read(&a);
    wlrail_init(&a.ran);
    wlhelp_init(&a.help, HELP, WLHELP_N(HELP));
    wlpicker_init(&a.pick, no_files);
    remote_listen(&a);
    if (bg_word) {                                                      /* the card's Play with no player: the last session, without a window */
        if (a.rfd < 0)                                                  /* (a player runs already: it gets the word) */
            return remote_send(bg_word, strlen(bg_word) + 1) ? 0 : 1;
        if (!session_restore(&a) || a.qcur < 0)
            return 1;
        if (!strcmp(bg_word, "play"))
            start_at(&a, a.paused_at);
        else
            step_song(&a, !strcmp(bg_word, "next") ? 1 : -1, true);
        a.want_bg = true;
    } else {
        if (!nfiles && a.rfd >= 0)
            session_restore(&a);
        if (window_open(&a, win_w, win_h) < 0)
            return 1;
        set_view(&a, view);
        scan_start(&a);
        a.scanned = true;
        if (nfiles)
            remote_files(&a, files, nfiles, true);
    }
    for (;;) {
        while (a.win.c && a.win.running && !g_term) {
            if (!wlwin_step(&a.win, 0))
                break;
            int64_t now = now_ms();
            if (player_tick(&a, now))
                a.win.redraw = true;
            now_write(&a, false);
            if (now - a.card_ms >= 3000) {                                  /* the card may have been closed elsewhere */
                a.card_ms = now;
                bool on = card_pid() != 0;
                if (on != a.card_on) {
                    a.card_on = on;
                    a.win.redraw = true;
                }
            }
            scan_step(&a);
            if (a.msg[0] && now - a.msg_ms >= 4000 && now - a.msg_ms < 4300)
                a.win.redraw = true;
            struct wlrail L;
            rails(&a, &L);
            int timeout = wlrail_loop(&a.win, &a.ran, &L, a.hover, -1);
            struct pollfd pf[2 + TVPLAY_NPOLL];
            pf[0] = (struct pollfd){ .fd = wlc_fd(a.win.c), .events = POLLIN };
            int n = 1;
            if (a.rfd >= 0)
                pf[n++] = (struct pollfd){ .fd = a.rfd, .events = POLLIN };
            n += tvplay_poll(a.pl, pf + n, now, &timeout);
            int want = a.scan.on ? (a.scan.nd ? 1 : 50) : a.pl && !a.paused ? 100 : a.next_at || a.np ? 100 : 3000;
            if (a.np)
                want = LM_MIN(want, 50);
            if (a.msg[0] && now - a.msg_ms < 4300)
                want = LM_MIN(want, 300);
            if (timeout < 0 || timeout > want)
                timeout = want;
            if (a.win.redraw && a.win.configured && !a.win.buffer_busy)
                timeout = 0;
            timeout = wlwin_watch_timeout(&a.win, timeout);
            if (poll(pf, (nfds_t)n, timeout) > 0 && a.rfd >= 0 && (pf[1].revents & POLLIN))
                remote_read(&a);
        }
        if (g_term || !a.want_bg)
            break;
        a.want_bg = false;                                              /* the window is gone, the music goes on: the card is its window now */
        session_save(&a);
        if (a.win.c)
            window_drop(&a);
        if (!bg_loop(&a))
            break;
        if (window_open(&a, win_w, win_h) < 0)                          /* the card asked for the window */
            break;
        set_view(&a, a.view);
        if (!a.scanned) {
            scan_start(&a);
            a.scanned = true;
        }
    }
    session_save(&a);
    stop_ffmpeg(&a);
    stream_release(&a);
    now_write(&a, true);
    if (a.nj)
        __atomic_store_n(&a.nj->stop, 1, __ATOMIC_RELAXED);            /* (not waited for: the process ends) */
    conf_save(&a);
    if (a.rfd >= 0) {
        close(a.rfd);
        unlink(a.sock_path);
    }
    if (a.win.c)
        wlwin_destroy(&a.win);
    lib_clear(&a.lib);
    lib_clear(&a.scan.lib);
    return 0;
}
