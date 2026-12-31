/*
 * mellagui-tv - television and radio from the internet: ERR's own channels (ETV, ETV2, ETV+ and the ERR radios), the free TV channels of the whole
 * world (the iptv-org list) and the radio stations of radio-browser.info, with favourites.
 *
 *   mellagui-tv [URL]                 a URL (or a file) plays at once
 *   mellagui-tv --size WxH
 *   mellagui-tv --cast-find           the TVs with Google Cast that the home network has (client/tvcast.c)
 *   mellagui-tv --selftest            the lists, the search, the playlists, ffmpeg's messages; with ffmpeg also a short stream made on the spot
 *
 * The streams are played by ffmpeg (client/tvplay.c: one ffmpeg, the picture and the sound in step), the lists are fetched by curl (client/tvlist.c).
 * Up / Down and Enter choose in the list, digits play the channel with that number, Space stops / plays, M mutes, + / - the volume, F full screen
 * (there Up / Down change the channel), S stars the channel that plays, / or Ctrl+F searches, Ctrl+1 .. 4 the lists, G the programme guide
 * (client/tvepg.c: ERR's schedule, the world's XMLTV guides of epgshare01.online; R there a reminder of the programme opened, client/tvremind.c),
 * F1 help, Ctrl+Q.  mellagui-tv --reminders: the reminders without a window (the window starts it when it closes with some waiting).
 * Settings and favourites: $XDG_CONFIG_HOME/mellagui/tv.conf; the world lists are kept in $XDG_CACHE_HOME/mellagui/tv/.
 * $MELLAGUI_TV_DUMP=FILE writes the state after every paint for the tests; $MELLAGUI_TV_WORLD=FILE is read instead of fetching the world TV list;
 * the channels' logos (client/tvlogo.c) are kept in $XDG_CACHE_HOME/mellagui/tv/logos/ ($MELLAGUI_TV_LOGOS=DIR another folder).
 */
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "ffaudio.h"
#include "ffpipe.h"
#include "font.h"
#include "keymap.h"
#include "mediakeys.h"
#include "metrics.h"
#include "protocol.h"
#include "theme.h"
#include "tvcast.h"
#include "tvepg.h"
#include "tvlist.h"
#include "tvlogo.h"
#include "tvplay.h"
#include "tvremind.h"
#include "tvsubs.h"
#include "uikit.h"
#include "util.h"
#include "wlc.h"
#include "wlcard.h"
#include "wlclip.h"
#include "wlhelp.h"
#include "wlrail.h"
#include "wlsbar.h"
#include "wltext.h"
#include "wlwin.h"
#include "../src/lang.h"

#define LIST_W 330                  /* the channel list's usual width; it is dragged by its right edge (conf.panel) */
#define LIST_MIN 220
#define HEAD_H 102                  /* the title, the search box, the filters and a line of news */
#define ROW_H 44
#define STAT_H 32
#define ROW_TILE_X 38                               /* a row: its number, the logo's tile, the name */
#define ROW_TILE_W 52
#define ROW_TILE_H 30
#define ROW_TEXT_X 98
#define VOL_W 110
#define WORLD_TV_URL "https://iptv-org.github.io/iptv/index.country.m3u"
#define RADIO_API "https://all.api.radio-browser.info/json/stations"
#define WORLD_MAX_AGE (7 * 24 * 3600)
#define RADIO_TOP_MAX_AGE (24 * 3600)
#define RETRIES 5

enum { TAB_EE, TAB_FAV, TAB_WTV, TAB_WRADIO, TAB_N };
enum { RB_EE, RB_FAV, RB_WTV, RB_WRADIO, RB_HIDDEN, RB_STOP, RB_MUTE, RB_FULL, RB_GUIDE, RB_SOUND, RB_SUBS, RB_SET, RB_HELP, RB_CAST, RB_N };   /* (RB_CAST is painted under RB_SUBS: the bottom ones are laid out apart) */
enum { MK_CHANNEL, MK_SOUND, MK_SUBS, MK_GROUP, MK_HEAD, MK_FIELD, MK_CAST };   /* (MK_GROUP: a channel's group; MK_HEAD: a group's header; MK_FIELD: the name card's text field) */
enum { NAME_NONE, NAME_NEW, NAME_RENAME };              /* the card that asks for a group's name */                 /* what the open menu is of */
enum { PS_IDLE, PS_RESOLVING, PS_PLAYING, PS_CAST };   /* PS_CAST: the channel is on a TV (a->cast) */
enum { M_PLAY, M_FAV, M_GROUP, M_COPY, M_QUALITY, M_SOUND, M_SUBS, M_FULL, M_SET, M_N };

/* The list's filters. A tab offers those that can tell its channels apart. */
enum { FL_FAV, FL_TV, FL_RADIO, FL_HD, FL_BROKEN, FL_N };
static const unsigned TAB_FILTERS[TAB_N] = {
    [TAB_EE] = 1 << FL_FAV | 1 << FL_TV | 1 << FL_RADIO | 1 << FL_BROKEN,
    [TAB_FAV] = 1 << FL_TV | 1 << FL_RADIO | 1 << FL_BROKEN,
    [TAB_WTV] = 1 << FL_FAV | 1 << FL_HD | 1 << FL_BROKEN,
    [TAB_WRADIO] = 1 << FL_FAV | 1 << FL_BROKEN,
};
static const char *const FILTER_NAME[FL_N] = { N_("Favourites"), "TV", N_("Radio"), "HD", N_("Did not play") };
static const char *const FILTER_SHORT[FL_N] = { N_("Fav"), "TV", N_("Radio"), "HD", N_("Failed") };

static const char *const TAB_NAME[TAB_N] = { N_("Estonia"), N_("Favourites"), N_("World TV"), N_("World radio") };

struct app {
    struct wlwin win;
    struct wlclip clip;
    struct wlrail_anim ran;
    int hover;                                      /* the rail button under the pointer */
    double px, py;
    bool has_pointer;
    /* the lists */
    struct tv_list list[TAB_N];
    unsigned filter[TAB_N];                         /* FL_ bits switched on under the search box */
    struct { int x, y, w, h, bit; } chip[FL_N];     /* the filters drawn */
    int nchip, chip_hot;                            /* (chip_hot: under the pointer, -1) */
    int *vis, nvis, viscap;                         /* the rows of the list shown: indices into list[tab] that match the search */
    char query[TAB_N][128];
    char rdone[128];                                /* the search radio-browser answered last (the list holds its stations: no local filter) */
    bool search_focus;
    int tab, top, sel, row_hover, star_hover, sb_grab;
    bool sb_hot;
    struct tv_conf conf;
    /* fetching */
    struct tvfetch wtv, radio[3], master, icy;
    int64_t icy_next;                               /* when to ask the radio again what it plays */
    char icy_title[200];
    struct { int64_t t; char title[200]; } icy_hist[24];   /* what the radio said it played, newest last (the guide of a radio without one) */
    int icy_n;
    bool wtv_tried, radio_tried;
    char lmsg[TAB_N][160];                          /* a line under the search: "Fetching ...", "Could not ..." */
    /* playing */
    struct tv_list now;                             /* the channel that plays (0 or 1 entry) */
    struct tvplay *pl;
    int ps;
    char perr[256];
    int retries;
    int64_t retry_at, started_ms, playing_since;
    bool muted;
    int canvas_w, canvas_h;
    /* the picture */
    uint32_t *scaled;
    int sw, sh;
    unsigned sserial;
    float hist[64];                                 /* the radio's level, the last 64 steps */
    int64_t hist_ms;
    bool fullscreen;
    char osd[160];
    int64_t osd_until;
    int64_t click_ms;
    double click_x, click_y;
    bool vol_drag;
    int digits;
    int64_t digit_ms;
    const struct tv_channel *menu_ch;               /* (a copy is made at once: see menu_target) */
    int menu_kind;                                  /* MK_: a channel's menu, or the rail's choice of a sound / of the subtitles */
    char menu_langs[8][8];                          /* the subtitles' languages the MK_SUBS menu offered (after "Off") */
    int menu_nlangs;
    struct tv_list menu_copy;
    /* the help */
    bool help_open;
    struct wlhelp help;
    int help_hover, help_down;
    bool set_open;                                  /* the Settings card (reminders, quality) */
    int set_hover, set_down;                        /* its Close button */
    struct { int x, y, w, h, v; } set_hit[32];      /* its choices: v = minutes before (>= 0), SET_BEST, SET_LIGHT, SET_DEL - reminder */
    int set_nhit, set_over;
    int set_top;                                    /* the first reminder shown in its list */
    struct { int x, y, w, h; } set_list;            /* the list (the wheel scrolls it) */
    /* the rail and the list are painted again only when something in them changed (a picture plays 25 times a second beside them) */
    uint32_t *side_px;
    size_t side_cap;
    uint64_t side_sig;
    unsigned fav_gen, look_gen;
    struct tvlogo *logos;                           /* the channels' logos (fetched for the rows painted) */
    /* the programme guide */
    struct tvepg *epg;
    bool guide;                                     /* its panel is open (over the right of the picture) */
    int guide_top, guide_pick;                      /* the first programme shown; the one opened (-1 = the one on the air) */
    struct wlsbar guide_sb;                         /* the guide's scroll bar, in programmes (n = 0: none painted) */
    int guide_grab;                                 /* where its thumb is held, -1 = not */
    bool guide_sb_hot;
    char guide_url[1024];                           /* the channel it shows (another one: back to the programme on the air) */
    struct { int y, h, i; } guide_hit[48];
    int guide_nhit;
    struct { int x, y, w, h, i; } guide_bell;       /* the opened programme's "Remind me" button (i = -1: none shown) */
    struct tv_reminders rem;                        /* the programme reminders (the window fires them while it runs) */
    struct tvsubs *subs;                            /* the subtitles followed (tvsubs.h) */
    char play_url[1100];                            /* what start_stream opened: the channel's address, or ERR's old one (web_rights) */
    struct tv_broken broken;                        /* the channels that did not play (tvlist.h) */
    bool split_grab, split_hot;                     /* the list's edge: held, under the pointer */
    int split_off;                                  /* where on the edge it is held (it does not jump to the pointer) */
    int naming;                                     /* NAME_ */
    char gname[TV_GROUP];                           /* what is typed */
    const char *name_error;                         /* why it was not taken, NULL = no reason */
    int name_hover, name_down;                      /* the card's buttons */
    char gfrom[TV_GROUP];                           /* NAME_RENAME: the group renamed; MK_HEAD: the group of the menu */
    struct tv_list name_ch;                         /* NAME_NEW: the channel that goes into it */
    char menu_groups[16][TV_GROUP];                 /* the groups the MK_GROUP menu offered (after "None") */
    int menu_ngroups;
    int fdrag;                                      /* the favourite or group's header (row) the pointer holds, -1 = none: a drag moves it, a
                                                     * click plays it / opens or closes the group */
    bool fdrag_moved;
    double fdrag_y0;
    int64_t fdrag_ms;                               /* the last scroll while it is held at an edge */
    struct tv_sound snd[8];                         /* the playing channel's sounds: its renditions (snd_hls) or the stream's own (ffmpeg's 0:a:N) */
    int nsnd, snd_cur;                              /* how many, the one heard */
    bool snd_hls;                                   /* they are renditions of its master (a new cut of it changes the sound) */
    int snd_stream;                                 /* the stream's own sound asked of ffmpeg (0:a:N) */
    bool snd_switched;                              /* the sound chosen for the channel was looked for in its stream (once a play) */
    int nhidden;                                    /* of the list shown, hidden for that */
    bool ever_played;                               /* the channel that plays reached the picture / sound in one of its tries */
    bool played_on;                                 /* ... and went on 5 s (then it is forgotten as one that did not play) */
    struct { int x, y, w, h; } hidden_hit;          /* "N that did not play are hidden": a click shows them */
    bool no_web_rights;                             /* ERR's live.err.ee refused the programme on now: its sb.err.ee stream (ERR's picture saying so) */
    int64_t no_rights_prog;                         /* the start of that programme (when the guide shows another one, live.err.ee again) */
    int64_t no_rights_ms;                           /* since when (without a guide: live.err.ee again after 15 minutes) */
    struct tv_subtrack subtr[8];                    /* the subtitle renditions of the channel that plays (from its master) */
    int nsubtr;
    char subs_shown[800];                           /* the cues painted last, '|' between them (the dump's) */
    uint32_t settings;                              /* mellagui_settings_v1: the notification cards */
    /* a TV of the home network instead of this computer (tvcast.h); NULL = this computer */
    struct tvcast *cast;
    struct tvcast_find cast_find;
    struct tvcast_dev cast_dev[TVCAST_DEVS], menu_dev[TVCAST_DEVS];   /* found; offered in the MK_CAST menu that is open */
    int ncast_dev, nmenu_dev;
    bool cast_menu_wanted;                          /* the menu opens when the search is done */
    /* the screen stays on while a picture plays */
    uint32_t idle_mgr, inhibitor;
};

static const char *g_dump;

static int64_t now_ms(void) { return wlrail_now(); }

static void osd(struct app *a, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(a->osd, sizeof(a->osd), fmt, ap);
    va_end(ap);
    a->osd_until = now_ms() + 2500;
    a->win.redraw = true;
}

static const struct tv_channel *playing(const struct app *a) { return a->now.n ? &a->now.v[0] : NULL; }

static void conf_save(struct app *a)
{
    a->conf.tab = a->tab;
    tvconf_save(&a->conf, &a->list[TAB_FAV], &a->now);
}

/* ================================================================ the lists ================================================================ */

static bool searching_online(const struct app *a)
{
    return a->radio[0].pid || a->radio[1].pid || a->radio[2].pid;
}

/* the list's width on the screen (0 = hidden) */
static int list_w(const struct app *a)
{
    if (a->conf.panel_hidden)
        return 0;
    int w = a->conf.panel > 0 ? a->conf.panel : LIST_W;
    if (a->win.bw > 0)
        w = LM_MIN(w, a->win.bw - WLRAIL_W - 320);          /* (the picture keeps some room) */
    return LM_MAX(LIST_MIN, w);
}

/* A row of the list: a channel, or (in the favourites, when they have groups) a group's header: vis[k] < 0. */
static struct tv_channel *row_ch(const struct app *a, int k)
{
    return k >= 0 && k < a->nvis && a->vis[k] >= 0 ? &a->list[a->tab].v[a->vis[k]] : NULL;
}

/* the group of the header at row k ("" = the channels of no group); NULL when it is no header */
static const char *row_head(const struct app *a, int k)
{
    return k >= 0 && k < a->nvis && a->vis[k] < 0 ? a->list[a->tab].v[-a->vis[k] - 1].folder : NULL;
}

static int group_closed_at(const struct app *a, const char *name)
{
    for (int i = 0; i < a->conf.nclosed; i++)
        if (!strcmp(a->conf.closed[i], name))
            return i;
    return -1;
}

static void group_set_closed(struct app *a, const char *name, bool closed)
{
    int i = group_closed_at(a, name);
    if (closed && i < 0 && a->conf.nclosed < 32)
        snprintf(a->conf.closed[a->conf.nclosed++], TV_GROUP, "%s", name);
    else if (!closed && i >= 0)
        memmove(&a->conf.closed[i], &a->conf.closed[i + 1], (size_t)(--a->conf.nclosed - i) * sizeof(a->conf.closed[0]));
}

static bool is_fav(const struct app *a, const char *url);

/* 720 lines or more, as the list says it ("1080p, geo-blocked"), or "HD" in the name */
static bool is_hd(const struct tv_channel *c)
{
    for (const char *p = c->note; *p; p++)
        if (*p >= '0' && *p <= '9' && (p == c->note || p[-1] < '0' || p[-1] > '9')) {
            char *end;
            long n = strtol(p, &end, 10);
            if (n >= 720 && (*end == 'p' || *end == 'i'))
                return true;
        }
    const char *h = strstr(c->name, "HD");
    return h && h > c->name && (h[-1] == ' ' || h[-1] == 'F') && !(h[2] >= 'A' && h[2] <= 'Z');
}

static bool filtered(const struct app *a, const struct tv_channel *c, unsigned f, int64_t now)
{
    return (!(f & 1 << FL_FAV) || is_fav(a, c->url)) && (!(f & 1 << FL_TV) || c->kind == TV_TV) && (!(f & 1 << FL_RADIO) || c->kind == TV_RADIO) &&
           (!(f & 1 << FL_HD) || is_hd(c)) && (!(f & 1 << FL_BROKEN) || tvbroken_when(&a->broken, c->url, now));
}

static void refilter(struct app *a)
{
    struct tv_list *l = &a->list[a->tab];
    if (a->viscap < 2 * l->n + 1) {                         /* (a header a group at most) */
        int *v = realloc(a->vis, (size_t)(2 * l->n + 1) * sizeof(int));
        if (!v)
            return;
        a->vis = v;
        a->viscap = 2 * l->n + 1;
    }
    const char *q = a->query[a->tab];
    bool all = !q[0] || (a->tab == TAB_WRADIO && !strcmp(q, a->rdone));
    unsigned f = a->filter[a->tab];
    bool hide = !a->conf.show_broken && !(f & 1 << FL_BROKEN) && (a->tab == TAB_WTV || a->tab == TAB_WRADIO) && a->broken.n;   /* (a favourite or ERR's is never hidden) */
    int64_t now = (int64_t)time(NULL);
    const char *cur = a->now.n ? a->now.v[0].url : "";
    a->nvis = a->nhidden = 0;
    bool grouped = false;
    for (int i = 0; a->tab == TAB_FAV && i < l->n && !grouped; i++)
        grouped = l->v[i].folder[0] != 0;
    const char *head = NULL;                                /* the group whose header is in */
    int first = 0;                                          /* the first channel of the group the loop is in */
    for (int i = 0; i < l->n; i++) {
        if (i == 0 || strcmp(l->v[i].folder, l->v[first].folder))
            first = i;
        if ((all || tvlist_match(&l->v[i], q)) && (!f || filtered(a, &l->v[i], f, now))) {
            if (hide && tvbroken_when(&a->broken, l->v[i].url, now) && strcmp(l->v[i].url, cur)) {   /* (the one just tried stays) */
                a->nhidden++;
                continue;
            }
            if (grouped && (!head || strcmp(head, l->v[i].folder))) {
                head = l->v[i].folder;
                a->vis[a->nvis++] = -first - 1;
            }
            if (!grouped || q[0] || f || group_closed_at(a, l->v[i].folder) < 0)   /* (a search and a filter look into the closed ones too) */
                a->vis[a->nvis++] = i;
        }
    }
    if (a->sel >= a->nvis)
        a->sel = a->nvis - 1;
    if (a->sel < 0 && a->nvis)
        a->sel = 0;
    a->win.redraw = true;
}

static int rows_visible(const struct app *a) { return LM_MAX(1, (a->win.bh - HEAD_H) / ROW_H); }

static void clamp_top(struct app *a)
{
    int vis = rows_visible(a), maxtop = LM_MAX(0, a->nvis - vis);
    a->top = LM_CLAMP(a->top, 0, maxtop);
}

static void show_sel(struct app *a)
{
    int vis = rows_visible(a);
    if (a->sel < a->top)
        a->top = a->sel;
    else if (a->sel >= a->top + vis)
        a->top = a->sel - vis + 1;
    clamp_top(a);
}

/* The favourite of row `from` goes to the place of row `to` (rows of the list shown, a search's too) and into the group it lands in; over a
 * header it goes into the group on the other side of it. The chosen row follows it; returns its new row (or `from`). */
static int fav_move(struct app *a, int from, int to)
{
    struct tv_list *l = &a->list[TAB_FAV];
    if (a->tab != TAB_FAV || from < 0 || to < 0 || from >= a->nvis || to >= a->nvis || from == to || a->vis[from] < 0)
        return from;
    int i = a->vis[from], j = a->vis[to];
    char folder[TV_GROUP];
    if (j >= 0)
        snprintf(folder, sizeof(folder), "%s", l->v[j].folder);
    else {
        int h = -j - 1;                                     /* the first channel under that header */
        if (to < from) {                                    /* upwards: to the end of the group before */
            if (h == 0)
                return from;
            snprintf(folder, sizeof(folder), "%s", l->v[h - 1].folder);
            j = h;
        } else {                                            /* downwards: to the start of its group */
            snprintf(folder, sizeof(folder), "%s", l->v[h].folder);
            j = i < h ? h - 1 : h;
        }
    }
    struct tv_channel t = l->v[i];
    if (i < j)
        memmove(&l->v[i], &l->v[i + 1], (size_t)(j - i) * sizeof(l->v[0]));
    else
        memmove(&l->v[j + 1], &l->v[j], (size_t)(i - j) * sizeof(l->v[0]));
    l->v[j] = t;
    tvlist_set_folder(&l->v[j], folder);
    const char *url = l->v[j].url;                          /* (the string stays where it is) */
    tvlist_group_sort(l);
    group_set_closed(a, folder, false);
    refilter(a);
    int at = from;
    for (int k = 0; k < a->nvis; k++)
        if (a->vis[k] >= 0 && l->v[a->vis[k]].url == url)
            at = a->sel = k;
    a->win.redraw = true;
    return at;
}

/* The channel (a favourite, or made one) goes into the group ("" = none). */
static void set_group(struct app *a, const struct tv_channel *c, const char *folder)
{
    if (!c)
        return;
    struct tv_list one = { 0 };
    tvlist_copy_one(&one, c);                               /* (c may be an entry of the favourites, which move) */
    if (!one.n)
        return;
    struct tv_list *l = &a->list[TAB_FAV];
    int i = tvlist_find_url(l, one.v[0].url);
    if (i < 0) {
        tvlist_copy_one(l, &one.v[0]);
        i = tvlist_find_url(l, one.v[0].url);
    }
    if (i >= 0) {
        tvlist_set_folder(&l->v[i], folder);
        group_set_closed(a, l->v[i].folder, false);
        if (l->v[i].folder[0])
            osd(a, tr("%s is in %s"), one.v[0].name, l->v[i].folder);
        else
            osd(a, tr("%s is in no group"), one.v[0].name);
        tvlist_group_sort(l);
        a->fav_gen++;
        conf_save(a);
        if (a->tab == TAB_FAV) {
            refilter(a);
            for (int k = 0; k < a->nvis; k++)
                if (row_ch(a, k) && !strcmp(row_ch(a, k)->url, one.v[0].url)) {
                    a->sel = k;
                    show_sel(a);
                }
        }
    }
    tvlist_free(&one);
}

/* a header clicked (or Enter on it): the group opens / closes */
static void toggle_group(struct app *a, int k)
{
    const char *name = row_head(a, k);
    if (!name)
        return;
    group_set_closed(a, name, group_closed_at(a, name) < 0);
    conf_save(a);
    a->sel = k;
    refilter(a);
}

/* The group of the header at row `at` goes one place up (-1) or down (+1); returns the header's row, which is the chosen one then. */
static int group_step(struct app *a, int at, int d)
{
    const char *head = row_head(a, at);
    if (!head || !head[0])                                  /* (the channels of no group stay last) */
        return at;
    char name[TV_GROUP];
    snprintf(name, sizeof(name), "%s", head);
    tvlist_group_move(&a->list[TAB_FAV], name, d);
    a->fav_gen++;
    refilter(a);
    for (int k = 0; k < a->nvis; k++)
        if (row_head(a, k) && !strcmp(row_head(a, k), name))
            at = a->sel = k;
    return at;
}

/* A held header dragged to row `to`: upwards it passes a group as soon as the pointer is above itself, downwards only when the pointer is far
 * enough to stay on it after the change (otherwise the two would swap back and forth under a still pointer). */
static int group_drag(struct app *a, int at, int to)
{
    for (int step = 0; step < 64; step++) {
        int d = 0;
        if (to < at)
            d = -1;
        else {
            int next = at + 1;
            while (next < a->nvis && !row_head(a, next))
                next++;
            if (next >= a->nvis || !row_head(a, next)[0])
                break;
            int end = next + 1;
            while (end < a->nvis && !row_head(a, end))
                end++;
            if (to >= at + (end - next))
                d = 1;
        }
        if (!d || !row_head(a, at) || !row_head(a, at)[0])
            break;
        at = group_step(a, at, d);
    }
    return at;
}

/* A group's name is asked for on a card of its own (name_paint). */
static void name_group(struct app *a, int what, const struct tv_channel *c, const char *from)
{
    tvlist_free(&a->name_ch);
    if (c)
        tvlist_copy_one(&a->name_ch, c);
    char old[TV_GROUP];
    snprintf(old, sizeof(old), "%s", from);                 /* (from may be gfrom itself: the header's menu) */
    memcpy(a->gfrom, old, sizeof(old));
    snprintf(a->gname, sizeof(a->gname), "%s", what == NAME_RENAME ? old : "");
    wltext_select_all(a->gname);
    a->naming = what;
    a->name_error = NULL;
    a->name_hover = a->name_down = -1;
    a->search_focus = false;
    a->win.redraw = true;
}

static void name_close(struct app *a)
{
    a->naming = NAME_NONE;
    wlcard_drag_release(&a->win);
    a->win.redraw = true;
}

/* Enter, or the card's main button: the name is taken; one that cannot be stays on the card with the reason. */
static void name_accept(struct app *a)
{
    char n[TV_GROUP];
    const char *t = a->gname;
    while (*t == ' ')
        t++;
    snprintf(n, sizeof(n), "%s", t);
    size_t len = strlen(n);
    while (len && n[len - 1] == ' ')
        n[--len] = 0;
    a->win.redraw = true;
    if (!len || !strcmp(n, "Other") || !strcmp(n, "None")) {   /* (the words for "no group") */
        a->name_error = len ? tr("That name is taken") : tr("A group needs a name");
        return;
    }
    if (a->naming == NAME_NEW) {
        if (a->name_ch.n)
            set_group(a, &a->name_ch.v[0], n);
    } else {
        group_set_closed(a, a->gfrom, false);
        tvlist_group_rename(&a->list[TAB_FAV], a->gfrom, n);
        a->fav_gen++;
        conf_save(a);
        if (a->tab == TAB_FAV)
            refilter(a);
    }
    name_close(a);
}

static void name_key(struct app *a, uint32_t ks, uint32_t mods)
{
    if (ks == LM_KS_Escape)
        name_close(a);
    else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
        name_accept(a);
    else if (wltext_edit(&a->clip, a->gname, sizeof(a->gname), ks, mods))
        a->name_error = NULL;
    a->win.redraw = true;
}

static void name_rect(const struct app *a, struct wlcard *c)
{
    c->w = LM_MIN(420, a->win.bw - 16);
    c->h = LM_MIN(186, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static void name_field_rect(const struct wlcard *c, int *x, int *y, int *w, int *h)
{
    *x = c->x + WLCARD_PAD;
    *y = c->y + WLCARD_TITLE_H + 34;
    *w = c->w - 2 * WLCARD_PAD;
    *h = 30;
}

static void name_paint(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    name_rect(a, &c);
    wlcard_frame(w, &c, c.w, c.h, a->naming == NAME_NEW ? tr("New group") : tr("Rename the group"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    char line[160];
    if (a->naming == NAME_NEW && a->name_ch.n)
        snprintf(line, sizeof(line), tr("A group for %s. Its name:"), a->name_ch.v[0].name);
    else
        snprintf(line, sizeof(line), tr("A new name for %s:"), a->gfrom);
    wlwin_text_small(w, c.x + WLCARD_PAD, c.y + WLCARD_TITLE_H + 12, line, 0.85, lm_theme.text_dim, c.w - 2 * WLCARD_PAD);
    int x, y, fw, fh;
    name_field_rect(&c, &x, &y, &fw, &fh);
    wlwin_round_fill(w, x, y, fw, fh, 8, lm_theme.accent);
    wlwin_round_fill(w, x + 1, y + 1, fw - 2, fh - 2, 7, lm_theme.field);
    wltext_paint(w, x + 10, y + (fh - LM_FONT_H) / 2, fw - 20, a->gname, true, lm_theme.text_soft, lm_theme.button_hover, lm_theme.text_bright);
    if (a->name_error)
        wlwin_text_small(w, x, y + fh + 6, a->name_error, 0.85, lm_theme.warn, fw);
    const char *label[2] = { N_("Cancel"), a->naming == NAME_NEW ? N_("Create") : N_("Rename") };
    uint32_t colour[2] = { lm_theme.btn_slate, lm_theme.btn_blue };
    wlcard_buttons(w, &c, label, 2, colour, a->name_hover, a->name_down, lm_theme.on_colour);
}

static void name_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    name_rect(a, &c);
    a->win.redraw = true;
    if (op == LM_WL_POINTER_EVT_AXIS)
        return;
    if (op != LM_WL_POINTER_EVT_BUTTON) {
        if (!wlcard_drag_motion(&a->win, &c, a->px, a->py))
            a->name_hover = wlcard_button_at(&c, 2, (int)a->px, (int)a->py);
        return;
    }
    if (args[3].u != 1)
        wlrail_release(&a->ran);
    int x, y, fw, fh;
    name_field_rect(&c, &x, &y, &fw, &fh);
    bool on_field = a->px >= x && a->px < x + fw && a->py >= y && a->py < y + fh;
    if (args[2].u == 273 && args[3].u == 1 && on_field) {   /* the field's own menu: cut, copy, paste ... */
        if (wlwin_menu(&a->win, wltext_menu(a->gname)))
            a->menu_kind = MK_FIELD;
        return;
    }
    if (args[2].u != 272)
        return;
    int k = wlcard_button_at(&c, 2, (int)a->px, (int)a->py);
    if (args[3].u == 1) {
        if (k >= 0)
            a->name_down = k;
        else if (on_field)
            wltext_click(a->gname, (int)a->px - x - 10, (a->win.mods & LM_MOD_SHIFT) != 0);
        else if (!wlcard_drag_press(&a->win, &c, a->px, a->py) && !wlcard_has(&c, (int)a->px, (int)a->py))
            name_close(a);
        return;
    }
    wlcard_drag_release(&a->win);
    int down = a->name_down;
    a->name_down = -1;
    if (down >= 0 && down == k) {
        if (k == 1)
            name_accept(a);
        else
            name_close(a);
    }
}

/* The menu of a channel's group. */
static void group_menu(struct app *a)
{
    const struct tv_channel *c = a->menu_ch;
    if (!c)
        return;
    int f = tvlist_find_url(&a->list[TAB_FAV], c->url);
    const char *now = f >= 0 ? a->list[TAB_FAV].v[f].folder : NULL;
    a->menu_ngroups = tvlist_groups(&a->list[TAB_FAV], a->menu_groups, 16);
    char m[1200];
    size_t o = (size_t)snprintf(m, sizeof(m), tr("~Group of %.60s\n%sNone"), c->name, now && !now[0] ? "* " : "   ");
    for (int i = 0; i < a->menu_ngroups && o < sizeof(m); i++)
        o += (size_t)snprintf(m + o, sizeof(m) - o, "\n%s%s", now && !strcmp(now, a->menu_groups[i]) ? "* " : "   ", a->menu_groups[i]);
    if (o < sizeof(m))
        snprintf(m + o, sizeof(m) - o, tr("\n   New group..."));
    if (wlwin_menu(&a->win, m))
        a->menu_kind = MK_GROUP;
}

/* The menu of a group's header. */
static void head_menu(struct app *a, int k)
{
    const char *name = row_head(a, k);
    if (!name || !name[0])                                  /* (the channels of no group are no group) */
        return;
    snprintf(a->gfrom, sizeof(a->gfrom), "%s", name);
    char names[64][TV_GROUP];
    int n = tvlist_groups(&a->list[TAB_FAV], names, 64), g = 0;
    while (g < n && strcmp(names[g], name))
        g++;
    char m[300];
    snprintf(m, sizeof(m), tr("~Group %s\nRename...\n%sMove up\n%sMove down\nRemove the group (the channels stay)"), name, g > 0 ? "" : "~",
             g + 1 < n ? "" : "~");
    if (wlwin_menu(&a->win, m))
        a->menu_kind = MK_HEAD;
}

/* a filter switched on / off (TV and radio are one or the other) */
static void toggle_filter(struct app *a, int bit)
{
    unsigned *f = &a->filter[a->tab];
    *f ^= 1u << bit;
    if (*f & 1u << bit && (bit == FL_TV || bit == FL_RADIO))
        *f &= ~(1u << (bit == FL_TV ? FL_RADIO : FL_TV));
    a->top = a->sel = 0;
    refilter(a);
    while (a->sel + 1 < a->nvis && a->vis[a->sel] < 0)
        a->sel++;
}

/* the list is hidden / shown */
static void toggle_panel(struct app *a)
{
    a->conf.panel_hidden = !a->conf.panel_hidden;
    a->search_focus = false;
    a->row_hover = a->star_hover = -1;
    conf_save(a);
    a->win.redraw = true;
    if (a->conf.panel_hidden)
        osd(a, tr("The list is hidden (L, or drag its edge back)"));
}

/* something of the list is asked for: it must be there */
static void show_panel(struct app *a)
{
    if (a->conf.panel_hidden)
        toggle_panel(a);
}

static bool file_fresh(const char *path, int max_age)
{
    struct stat st;
    return stat(path, &st) == 0 && st.st_size > 0 && time(NULL) - st.st_mtime < max_age;
}

/* The world TV list: from the cache, fetched again when it is a week old (the old one stays meanwhile). */
static void wtv_load(struct app *a, bool fetch)
{
    char path[PATH_MAX];
    const char *forced = getenv("MELLAGUI_TV_WORLD");
    if (forced && *forced)
        snprintf(path, sizeof(path), "%s", forced);
    else
        tvcache_path(path, sizeof(path), "iptv-countries.m3u");
    if (!a->list[TAB_WTV].n) {
        char *text = tvlist_read_file(path, 64u << 20, NULL);
        if (text) {
            int n = tvlist_parse_m3u(&a->list[TAB_WTV], text, TV_TV);
            free(text);
            snprintf(a->lmsg[TAB_WTV], sizeof(a->lmsg[0]), tr("%d channels from iptv-org"), n);
        }
    }
    if (fetch && !(forced && *forced) && !a->wtv.pid && !a->wtv_tried && !file_fresh(path, WORLD_MAX_AGE)) {
        a->wtv_tried = true;
        if (tvfetch_start(&a->wtv, WORLD_TV_URL, path, 120))
            snprintf(a->lmsg[TAB_WTV], sizeof(a->lmsg[0]), tr("Fetching the list of the world's free channels..."));
        else
            snprintf(a->lmsg[TAB_WTV], sizeof(a->lmsg[0]), tr("curl is needed to fetch the list."));
    }
    if (a->tab == TAB_WTV)
        refilter(a);
}

/* The radio stations: the most liked ones (kept for a day), or a search by name, tag and country at once (three questions, the answers merged). */
static void radio_search(struct app *a, const char *q)
{
    for (int i = 0; i < 3; i++)
        tvfetch_cancel(&a->radio[i]);
    char path[PATH_MAX], url[1024], enc[400];
    if (!q[0]) {
        tvcache_path(path, sizeof(path), "radio-top.json");
        a->rdone[0] = 0;
        if (file_fresh(path, RADIO_TOP_MAX_AGE)) {
            char *text = tvlist_read_file(path, 32u << 20, NULL);
            if (text) {
                tvlist_free(&a->list[TAB_WRADIO]);
                int n = tvlist_parse_radiobrowser(&a->list[TAB_WRADIO], text);
                free(text);
                snprintf(a->lmsg[TAB_WRADIO], sizeof(a->lmsg[0]), tr("The %d most liked stations. Type and press Enter to search."), n);
                refilter(a);
                return;
            }
        }
        snprintf(url, sizeof(url), "%s/search?limit=400&hidebroken=true&order=votes&reverse=true", RADIO_API);
        if (tvfetch_start(&a->radio[0], url, path, 40))
            snprintf(a->lmsg[TAB_WRADIO], sizeof(a->lmsg[0]), tr("Asking radio-browser.info..."));
        else
            snprintf(a->lmsg[TAB_WRADIO], sizeof(a->lmsg[0]), tr("curl is needed to ask radio-browser.info."));
        a->win.redraw = true;
        return;
    }
    tvlist_urlencode(q, enc, sizeof(enc));
    static const char *const by[3] = { "name", "tag", "country" };
    bool any = false;
    for (int i = 0; i < 3; i++) {
        char name[32];
        snprintf(name, sizeof(name), "radio-q%d.json", i);
        tvcache_path(path, sizeof(path), name);
        snprintf(url, sizeof(url), "%s/search?%s=%s&limit=300&hidebroken=true&order=votes&reverse=true", RADIO_API, by[i], enc);
        any |= tvfetch_start(&a->radio[i], url, path, 40);
    }
    snprintf(a->rdone, sizeof(a->rdone), "%s", q);
    snprintf(a->lmsg[TAB_WRADIO], sizeof(a->lmsg[0]), any ? tr("Searching radio-browser.info for \"%.80s\"...") : tr("curl is needed to ask radio-browser.info."), q);
    a->win.redraw = true;
}

static void radio_answers(struct app *a)
{
    bool top = !a->rdone[0];
    tvlist_free(&a->list[TAB_WRADIO]);
    for (int i = 0; i < (top ? 1 : 3); i++) {
        char path[PATH_MAX], name[32];
        snprintf(name, sizeof(name), top ? "radio-top.json" : "radio-q%d.json", i);
        tvcache_path(path, sizeof(path), name);
        char *text = tvlist_read_file(path, 32u << 20, NULL);
        if (text) {
            tvlist_parse_radiobrowser(&a->list[TAB_WRADIO], text);
            free(text);
        }
    }
    tvlist_sort_votes(&a->list[TAB_WRADIO]);
    int n = a->list[TAB_WRADIO].n;
    if (top)
        snprintf(a->lmsg[TAB_WRADIO], sizeof(a->lmsg[0]), n ? tr("The %d most liked stations. Type and press Enter to search.") : tr("radio-browser.info did not answer."), n);
    else if (n)
        snprintf(a->lmsg[TAB_WRADIO], sizeof(a->lmsg[0]), tr("%d stations for \"%.80s\""), n, a->rdone);
    else
        snprintf(a->lmsg[TAB_WRADIO], sizeof(a->lmsg[0]), tr("Nothing found for \"%.80s\""), a->rdone);
    a->sel = 0;
    a->top = 0;
    if (a->tab == TAB_WRADIO)
        refilter(a);
}

static void set_tab(struct app *a, int tab)
{
    if (tab == a->tab && a->nvis)
        return;
    a->tab = tab;
    a->top = 0;
    a->sel = 0;
    a->row_hover = a->star_hover = -1;
    if (tab == TAB_WTV)
        wtv_load(a, true);
    if (tab == TAB_WRADIO && !a->list[TAB_WRADIO].n && !searching_online(a) && !a->radio_tried) {
        a->radio_tried = true;
        radio_search(a, "");
    }
    refilter(a);
    const struct tv_channel *p = playing(a);             /* the channel that plays is chosen in the list when it is there */
    while (a->sel + 1 < a->nvis && a->vis[a->sel] < 0)      /* (a channel, not a group's header) */
        a->sel++;
    for (int k = 0; p && k < a->nvis; k++)
        if (row_ch(a, k) && !strcmp(row_ch(a, k)->url, p->url)) {
            a->sel = k;
            show_sel(a);
            break;
        }
    conf_save(a);
    a->win.redraw = true;
}

static bool is_fav(const struct app *a, const char *url) { return tvlist_find_url(&a->list[TAB_FAV], url) >= 0; }

static void toggle_fav(struct app *a, const struct tv_channel *c)
{
    if (!c)
        return;
    int i = tvlist_find_url(&a->list[TAB_FAV], c->url);
    char name[100];
    snprintf(name, sizeof(name), "%s", c->name);
    if (i >= 0) {
        tvlist_remove(&a->list[TAB_FAV], i);
        osd(a, tr("%s is no longer a favourite"), name);
    } else {
        tvlist_copy_one(&a->list[TAB_FAV], c);
        tvlist_group_sort(&a->list[TAB_FAV]);
        osd(a, tr("%s is a favourite now"), name);
    }
    a->fav_gen++;
    conf_save(a);
    if (a->tab == TAB_FAV)
        refilter(a);
}

/* ================================================================ playing ================================================================ */

static void inhibit_sync(struct app *a)
{
    if (!a->idle_mgr)
        return;
    bool want = a->pl && tvplay_state(a->pl) == TVP_PLAYING && tvplay_info(a->pl)->has_video;     /* (a radio does not keep the screen awake) */
    if (want && !a->inhibitor) {
        a->inhibitor = wlc_alloc(a->win.c, &lm_zwp_idle_inhibitor_v1_interface, NULL, a);
        WLC_SEND(a->win.c, a->idle_mgr, LM_ZWP_IDLE_INHIBIT_MANAGER_V1_REQ_CREATE_INHIBITOR, { .n = a->inhibitor }, { .o = a->win.surface });
    } else if (!want && a->inhibitor) {
        WLC_SEND0(a->win.c, a->inhibitor, LM_ZWP_IDLE_INHIBITOR_V1_REQ_DESTROY);
        wlc_forget(a->win.c, a->inhibitor);
        a->inhibitor = 0;
    }
}

static void stop_stream(struct app *a)
{
    tvplay_close(a->pl);
    a->pl = NULL;
    tvsubs_follow(a->subs, NULL, 0);
    a->nsubtr = 0;
    tvfetch_cancel(&a->master);
    tvfetch_cancel(&a->icy);
    a->icy_next = 0;
    a->ps = PS_IDLE;
    a->retry_at = 0;
    a->win.redraw = true;
}

static bool is_http(const char *u) { return !strncasecmp(u, "http://", 7) || !strncasecmp(u, "https://", 8); }

static bool is_m3u8(const char *u)
{
    size_t n = strcspn(u, "?#");
    return n >= 5 && !strncasecmp(u + n - 5, ".m3u8", 5);
}

static void open_stream(struct app *a, const char *url)
{
    const struct tv_channel *c = playing(a);
    if (!c)
        return;
    struct tvplay_req r = {
        .url = url, .user_agent = c->ua[0] ? c->ua : NULL, .referer = c->ref[0] ? c->ref : NULL, .video = c->kind == TV_TV,
        .w = a->canvas_w, .h = a->canvas_h, .player = ffaudio_players() > 0 ? 0 : -1, .volume = a->muted ? 0 : a->conf.volume,
        .audio = a->snd_hls ? 0 : a->snd_stream,
    };
    a->perr[0] = 0;
    a->pl = tvplay_open(&r, a->perr, sizeof(a->perr));
    a->ps = a->pl ? PS_PLAYING : PS_IDLE;
    a->started_ms = now_ms();
    a->playing_since = 0;
    a->sserial = 0;
    memset(a->hist, 0, sizeof(a->hist));
    tvfetch_cancel(&a->icy);
    a->icy_title[0] = 0;
    a->icy_next = is_http(url) && !is_m3u8(url) && c->kind == TV_RADIO ? now_ms() + 25000 : 0;
    a->win.redraw = true;
}

/* The picture's size: 1280 x 720 (most streams are no bigger), 1920 x 1080 when the window shows more than 1280 pixels across. */
static void pick_canvas(struct app *a)
{
    int k = wlwin_scale(&a->win);
    bool big = (a->fullscreen ? a->win.bw : a->win.bw - WLRAIL_W - list_w(a)) * k > 1300;
    a->canvas_w = big ? 1920 : 1280;
    a->canvas_h = big ? 1080 : 720;
}

/* The channel on the TV chosen: it gets the address and fetches the stream itself. */
static void cast_start(struct app *a)
{
    const struct tv_channel *c = playing(a);
    a->perr[0] = 0;
    a->win.redraw = true;
    if (!is_http(a->play_url)) {
        tvcast_stop(a->cast, now_ms());
        a->ps = PS_IDLE;
        snprintf(a->perr, sizeof(a->perr), tr("A file of this computer cannot be played on a TV"));
        return;
    }
    a->ps = PS_CAST;
    a->started_ms = now_ms();
    tvcast_set_image(a->cast, c->kind == TV_RADIO ? c->logo : NULL);
    tvcast_load(a->cast, a->play_url, tvcast_content_type(a->play_url, c->kind == TV_RADIO, c->note), c->name,
                strstr(a->play_url, "://live.err.ee/") != NULL, now_ms());
}

static void start_stream(struct app *a)
{
    const struct tv_channel *c = playing(a);
    if (!c)
        return;
    tvplay_close(a->pl);
    a->pl = NULL;
    tvsubs_follow(a->subs, NULL, 0);
    a->nsubtr = 0;
    a->nsnd = 0;
    a->snd_cur = 0;
    a->snd_hls = false;
    pick_canvas(a);
    if (!a->no_web_rights || !tvlist_err_old_url(c->url, a->play_url, sizeof(a->play_url)))
        snprintf(a->play_url, sizeof(a->play_url), "%s", c->url);
    if (a->cast) {
        cast_start(a);
        return;
    }
    if (is_http(a->play_url) && is_m3u8(a->play_url)) {     /* a playlist: its best (or lightest) variant is asked for directly, the others are never opened */
        char path[PATH_MAX];
        tvcache_path(path, sizeof(path), "master.m3u8");
        if (tvfetch_start(&a->master, a->play_url, path, 15)) {
            a->ps = PS_RESOLVING;
            a->started_ms = now_ms();
            a->perr[0] = 0;
            a->win.redraw = true;
            return;
        }
    }
    open_stream(a, a->play_url);
}

/* ---- subtitles ---- */

/* A rendition's language, two letters where known ("est" -> "et"); ERR's renditions without one ("und") carry its Estonian subtitles. */
static void sub_lang(const struct tv_channel *c, const struct tv_subtrack *t, char *out, size_t n)
{
    static const char *const known[] = { "et", "ru", "en", "fi", "lv", "lt", "de", "fr", "nl", "sv", "uk" };
    if ((!t->lang[0] || !strcasecmp(t->lang, "und") || !strcasecmp(t->lang, "zxx")) && c && strstr(c->url, "err.ee/")) {
        snprintf(out, n, "et");
        return;
    }
    for (size_t i = 0; i < LM_ARRAY_LEN(known); i++)
        if (tvlist_same_lang(t->lang, known[i])) {
            snprintf(out, n, "%s", known[i]);
            return;
        }
    snprintf(out, n, "%.7s", t->lang);
}

static const char *lang_name(const char *l)
{
    static const struct { const char *code, *name; } names[] = { { "et", N_("Estonian") }, { "ru", N_("Russian") }, { "en", N_("English") }, { "fi", N_("Finnish") },
                                                                 { "lv", N_("Latvian") }, { "lt", N_("Lithuanian") }, { "de", N_("German") }, { "fr", N_("French") },
                                                                 { "nl", N_("Dutch") }, { "sv", N_("Swedish") }, { "uk", N_("Ukrainian") } };
    for (size_t i = 0; i < LM_ARRAY_LEN(names); i++)
        if (!strcmp(l, names[i].code))
            return tr(names[i].name);
    return l[0] ? l : tr("none");
}

/* The languages of the playing channel's subtitles (each once, in the master's order). */
static int sub_langs(const struct app *a, char langs[][8], int max)
{
    const struct tv_channel *c = playing(a);
    int n = 0;
    for (int i = 0; i < a->nsubtr && n < max; i++) {
        char l[8];
        sub_lang(c, &a->subtr[i], l, sizeof(l));
        bool seen = !l[0];
        for (int k = 0; k < n && !seen; k++)
            seen = !strcmp(langs[k], l);
        if (!seen)
            snprintf(langs[n++], 8, "%s", l);
    }
    return n;
}

/* Follows the renditions of the language chosen (none when subtitles are off or the channel has none in it). */
static void subs_apply(struct app *a)
{
    const char *uris[TVSUBS_TRACKS];
    int n = 0;
    const struct tv_channel *c = playing(a);
    for (int i = 0; a->conf.subs[0] && i < a->nsubtr && n < TVSUBS_TRACKS; i++) {
        char l[8];
        sub_lang(c, &a->subtr[i], l, sizeof(l));
        if (!strcmp(l, a->conf.subs))
            uris[n++] = a->subtr[i].uri;
    }
    tvsubs_follow(a->subs, uris, n);
    a->win.redraw = true;
}

static void set_subs(struct app *a, const char *lang)
{
    snprintf(a->conf.subs, sizeof(a->conf.subs), "%s", lang);
    conf_save(a);
    subs_apply(a);
    char langs[8][8];
    int n = sub_langs(a, langs, 8);
    bool here = false;
    for (int i = 0; i < n; i++)
        here |= !strcmp(langs[i], lang);
    if (!lang[0])
        osd(a, tr("Subtitles off"));
    else if (playing(a) && a->pl && !here)
        osd(a, tr("Subtitles: %s (this channel has none in it)"), lang_name(lang));
    else
        osd(a, tr("Subtitles: %s"), lang_name(lang));
}

/* C: off, then each language the channel has, then off */
/* ---- the sound ---- */

/* The words for a sound: its language's name, "No speech" (zxx), else the master's NAME or "Sound N". */
static const char *sound_name(const struct tv_sound *s, int i, char *buf, size_t n)
{
    static const char *const codes[] = { "et", "ru", "en", "fi", "lv", "lt", "de", "fr", "nl", "sv", "uk" };
    if (!strcmp(s->lang, "zxx"))
        return tr("No speech");
    for (size_t k = 0; k < LM_ARRAY_LEN(codes); k++)
        if (s->lang[0] && tvlist_same_lang(s->lang, codes[k]))
            return lang_name(codes[k]);
    if (s->name[0] && strcmp(s->lang, "und"))
        snprintf(buf, n, "%s", s->name);
    else if (s->lang[0] && strcmp(s->lang, "und"))
        snprintf(buf, n, "%s", s->lang);
    else
        snprintf(buf, n, tr("Sound %d"), i + 1);
    return buf;
}

/* ffmpeg listed the stream's own sounds: they are the channel's (when its master had none of its own), and the one chosen for the
 * channel by its language is asked for (once a play). */
static void sound_stream_check(struct app *a)
{
    const struct tv_channel *c = playing(a);
    if (!c || !a->pl || a->snd_hls || a->nsnd)
        return;
    const struct tvplay_info *in = tvplay_info(a->pl);
    if (in->naudio < 1 || tvplay_state(a->pl) != TVP_PLAYING)
        return;
    a->nsnd = LM_MIN(in->naudio, (int)LM_ARRAY_LEN(a->snd));
    for (int i = 0; i < a->nsnd; i++) {
        snprintf(a->snd[i].lang, sizeof(a->snd[i].lang), "%s", in->alang[i]);
        a->snd[i].name[0] = 0;
        a->snd[i].def = i == 0;
    }
    a->snd_cur = LM_MIN(a->snd_stream, a->nsnd - 1);
    const char *pref = tvconf_sound(&a->conf, c->url);
    if (!a->snd_switched && pref[0] && pref[0] != '#') {
        a->snd_switched = true;
        for (int i = 0; i < a->nsnd; i++)
            if (tvlist_same_lang(a->snd[i].lang, pref) && i != a->snd_stream) {
                a->snd_stream = i;                          /* (ffmpeg again, with that sound) */
                start_stream(a);
                return;
            }
    }
    a->win.redraw = true;
}

/* false (and a word on the screen) when the channel has nothing to choose */
static bool sound_choosable(struct app *a)
{
    const struct tv_channel *c = playing(a);
    if (a->cast) {
        osd(a, tr("On %s the sound's language is the TV's own choice"), tvcast_device(a->cast)->name);
        return false;
    }
    if (!c || a->nsnd < 2) {
        osd(a, !c ? tr("Sound: choose a channel first") : a->nsnd ? tr("This channel has one sound") : tr("Sound: wait until the channel plays"));
        return false;
    }
    return true;
}

/* The channel's sound `next` (its place among a->snd) is heard from now on, and kept for it. */
static void set_sound(struct app *a, int next)
{
    const struct tv_channel *c = playing(a);
    if (!c || next < 0 || next >= a->nsnd)
        return;
    if (next == a->snd_cur) {
        char b[64];
        osd(a, tr("Sound: %s"), sound_name(&a->snd[next], next, b, sizeof(b)));
        return;
    }
    bool unique = a->snd[next].lang[0];
    for (int i = 0; i < a->nsnd && unique; i++)
        unique = i == next || !tvlist_same_lang(a->snd[i].lang, a->snd[next].lang);
    char pref[16];
    if (unique)
        snprintf(pref, sizeof(pref), "%.7s", a->snd[next].lang);
    else
        snprintf(pref, sizeof(pref), "#%d", next);
    tvconf_set_sound(&a->conf, c->url, pref);
    conf_save(a);
    char buf[64];
    osd(a, tr("Sound: %s"), sound_name(&a->snd[next], next, buf, sizeof(buf)));
    if (!a->snd_hls) {
        a->snd_stream = next;
        a->snd_switched = true;
    }
    start_stream(a);                                        /* (a live channel goes on where it is now) */
}

static void cycle_sound(struct app *a)
{
    if (sound_choosable(a))
        set_sound(a, (a->snd_cur + 1) % a->nsnd);
}

static void cycle_subs(struct app *a)
{
    char langs[8][8];
    int n = sub_langs(a, langs, 8);
    if (a->cast) {
        osd(a, tr("Subtitles are not sent to %s"), tvcast_device(a->cast)->name);
        return;
    }
    if (!n) {
        if (a->conf.subs[0])
            set_subs(a, "");
        else
            osd(a, playing(a) ? tr("This channel has no subtitles") : tr("Subtitles: choose a channel first"));
        return;
    }
    int cur = -1;
    for (int i = 0; i < n; i++)
        if (!strcmp(langs[i], a->conf.subs))
            cur = i;
    set_subs(a, cur + 1 < n ? langs[cur + 1] : "");
}

/* The rail's sound button: a menu of the channel's sounds ("* " marks the one heard); without the compositor's menu, the next one. */
static void sound_menu(struct app *a)
{
    if (!sound_choosable(a))
        return;
    char m[800], b[64];
    size_t o = (size_t)snprintf(m, sizeof(m), tr("~Sound of %.60s"), playing(a)->name);
    for (int i = 0; i < a->nsnd && o < sizeof(m); i++)
        o += (size_t)snprintf(m + o, sizeof(m) - o, "\n%s%s", i == a->snd_cur ? "* " : "   ", sound_name(&a->snd[i], i, b, sizeof(b)));
    if (wlwin_menu(&a->win, m))
        a->menu_kind = MK_SOUND;
    else
        cycle_sound(a);
}

/* The rail's subtitles button: Off and the channel's languages ("* " the one chosen). */
static void subs_menu(struct app *a)
{
    a->menu_nlangs = sub_langs(a, a->menu_langs, 8);
    if (!a->menu_nlangs && !a->conf.subs[0]) {
        osd(a, playing(a) ? tr("This channel has no subtitles") : tr("Subtitles: choose a channel first"));
        return;
    }
    char m[600];
    size_t o = (size_t)snprintf(m, sizeof(m), tr("~Subtitles\n%sOff"), a->conf.subs[0] ? "   " : "* ");
    for (int i = 0; i < a->menu_nlangs && o < sizeof(m); i++)
        o += (size_t)snprintf(m + o, sizeof(m) - o, "\n%s%s", !strcmp(a->conf.subs, a->menu_langs[i]) ? "* " : "   ", lang_name(a->menu_langs[i]));
    if (wlwin_menu(&a->win, m))
        a->menu_kind = MK_SUBS;
    else
        cycle_subs(a);
}

static void master_done(struct app *a, int r)
{
    const struct tv_channel *c = playing(a);
    if (!c)
        return;
    char variant[4096] = "";
    if (r > 0) {
        char *text = tvlist_read_file(a->master.out, 1 << 20, NULL);
        static char cut[8192];
        if (text) {
            a->nsubtr = tvlist_hls_subs(text, a->play_url, a->subtr, (int)LM_ARRAY_LEN(a->subtr));
            a->nsnd = tvlist_hls_sounds(text, a->conf.high, a->snd, (int)LM_ARRAY_LEN(a->snd));
            const char *pref = tvconf_sound(&a->conf, c->url);
            a->snd_cur = pref[0] == '#' ? atoi(pref + 1) : tvlist_sound_pick(a->snd, a->nsnd, pref);
            if (a->snd_cur < 0 || a->snd_cur >= a->nsnd)
                a->snd_cur = tvlist_sound_pick(a->snd, a->nsnd, NULL);
            a->snd_hls = a->nsnd > 0;
            if (tvlist_hls_cut_k(text, a->play_url, a->conf.high, a->snd_cur, cut, sizeof(cut))) {
                /* the sound is a rendition of its own (ERR's live.err.ee): a playlist of the one picture and the one sound, so that ffmpeg
                 * opens nothing else (the subtitles are fetched here, tvsubs.h) */
                char path[PATH_MAX];
                tvcache_path(path, sizeof(path), "play.m3u8");
                FILE *f = fopen(path, "w");
                if (f && fputs(cut, f) >= 0 && fclose(f) == 0)
                    snprintf(variant, sizeof(variant), "%s", path);
                else if (f)
                    fclose(f);
            } else if (!tvlist_hls_variant(text, a->play_url, a->conf.high, variant, sizeof(variant))) {
                variant[0] = 0;
            }
        }
        free(text);
    }
    open_stream(a, variant[0] ? variant : a->play_url);
    subs_apply(a);
}

static void play(struct app *a, const struct tv_channel *c)
{
    if (!c)
        return;
    struct tv_list one = { 0 };
    tvlist_copy_one(&one, c);                               /* (c may be the entry of a list that changes, even a->now itself) */
    stop_stream(a);
    tvlist_free(&a->now);
    a->now = one;
    if (!a->now.n)
        return;
    snprintf(a->conf.last, sizeof(a->conf.last), "%s", a->now.v[0].url);
    a->conf.resume = true;                                  /* (it plays again when the window opens next time) */
    conf_save(a);
    a->retries = 0;
    a->no_web_rights = false;
    a->ever_played = a->played_on = false;
    const char *pref = tvconf_sound(&a->conf, a->now.v[0].url);
    a->snd_stream = pref[0] == '#' ? LM_CLAMP(atoi(pref + 1), 0, 7) : 0;   /* (a language: looked for when ffmpeg lists the stream's sounds) */
    a->snd_switched = false;
    if (a->broken.n && !a->conf.show_broken)
        refilter(a);                                        /* (the one tried before may be hidden now) */
    a->icy_n = 0;                                           /* (a new station: its titles start again) */
    start_stream(a);
    osd(a, "%s", a->now.v[0].name);
    enum tvepg_state es;
    tvepg_get(a->epg, &a->now.v[0], (int64_t)time(NULL), true, &es);   /* its guide is fetched (the status line shows what is on) */
    for (int k = 0; k < a->nvis; k++)                       /* its row is the one chosen */
        if (row_ch(a, k) && !strcmp(row_ch(a, k)->url, a->now.v[0].url)) {
            a->sel = k;
            show_sel(a);
            break;
        }
}

static void stop_or_play(struct app *a)
{
    if (a->ps != PS_IDLE || a->retry_at) {
        stop_stream(a);
        if (a->cast)
            tvcast_stop(a->cast, now_ms());
        osd(a, tr("Stopped"));
        a->conf.resume = false;                             /* stopped by hand: the window opens without it */
        conf_save(a);
    } else if (playing(a)) {
        a->retries = 0;
        if (!a->conf.resume) {
            a->conf.resume = true;
            conf_save(a);
        }
        start_stream(a);
    } else if (row_ch(a, a->sel)) {
        play(a, row_ch(a, a->sel));
    }
}

/* the volume that the slider shows and moves: the TV's own while one is chosen */
static int cur_volume(const struct app *a)
{
    return a->cast ? LM_MAX(0, tvcast_volume(a->cast)) : a->conf.volume;
}

static bool cur_muted(const struct app *a) { return a->cast ? tvcast_muted(a->cast) : a->muted; }

static void set_volume(struct app *a, int v)
{
    if (a->cast) {
        v = LM_CLAMP(v, 0, 100);
        tvcast_set_volume(a->cast, v);
        osd(a, "%s: volume %d%%", tvcast_device(a->cast)->name, v);
        return;
    }
    a->conf.volume = LM_CLAMP(v, 0, 150);
    a->muted = false;
    tvplay_set_volume(a->pl, a->conf.volume);
    osd(a, tr("Volume %d%%"), a->conf.volume);
    conf_save(a);
}

static void toggle_mute(struct app *a)
{
    if (a->cast) {
        tvcast_set_muted(a->cast, !tvcast_muted(a->cast));
        osd(a, "%s: sound %s", tvcast_device(a->cast)->name, tvcast_muted(a->cast) ? "off" : "on");
        return;
    }
    a->muted = !a->muted;
    tvplay_set_volume(a->pl, a->muted ? 0 : a->conf.volume);
    osd(a, a->muted ? tr("Sound off") : tr("Sound on (%d%%)"), a->conf.volume);
}

/* What plays goes on in another place: a TV, or (dev = NULL) this computer. */
static void cast_choose(struct app *a, const struct tvcast_dev *dev)
{
    if (dev ? a->cast && !strcmp(tvcast_device(a->cast)->ip, dev->ip) : !a->cast)
        return;
    bool active = a->ps != PS_IDLE || a->retry_at;
    struct tvcast *to = NULL;
    if (dev && !(to = tvcast_open(dev, now_ms())))
        return;
    stop_stream(a);
    tvcast_close(a->cast);                                  /* (stops what we played on the TV before) */
    a->cast = to;
    a->perr[0] = 0;
    a->retries = 0;
    a->no_web_rights = false;
    if (active && playing(a))
        start_stream(a);
    if (to)
        osd(a, active ? tr("Playing on %s") : tr("Channels play on %s now"), dev->name);
    else
        osd(a, tr("Playing on this computer"));
}

static void cast_menu(struct app *a)
{
    a->cast_menu_wanted = false;
    a->nmenu_dev = a->ncast_dev;
    memcpy(a->menu_dev, a->cast_dev, sizeof(a->menu_dev));
    char m[1200];
    size_t o = (size_t)snprintf(m, sizeof(m), tr("~Play on\n%sThis computer"), a->cast ? "   " : "* ");
    for (int i = 0; i < a->nmenu_dev && o < sizeof(m); i++)
        o += (size_t)snprintf(m + o, sizeof(m) - o, "\n%s%s", a->cast && !strcmp(tvcast_device(a->cast)->ip, a->menu_dev[i].ip) ? "* " : "   ",
                              a->menu_dev[i].name);
    if (o < sizeof(m))
        snprintf(m + o, sizeof(m) - o, tr("\n   Search again"));
    if (wlwin_menu(&a->win, m))
        a->menu_kind = MK_CAST;
}

static void cast_search(struct app *a)
{
    a->cast_menu_wanted = true;
    if (tvcast_find_start(&a->cast_find))
        osd(a, tr("Looking for TVs..."));
    else
        cast_menu(a);
}

/* every turn of the loop: the search for TVs, and what the TV says */
static void cast_tick(struct app *a, int64_t now)
{
    if (a->cast_find.pid && tvcast_find_poll(&a->cast_find, a->cast_dev, TVCAST_DEVS, &a->ncast_dev)) {
        if (a->cast_menu_wanted) {
            if (a->ncast_dev)
                a->osd_until = 0;
            else
                osd(a, tr("No TV with Google Cast was found (is it switched on?)"));
            cast_menu(a);
        }
        a->win.redraw = true;
    }
    if (!a->cast)
        return;
    if (tvcast_pump(a->cast, now))
        a->win.redraw = true;
    if (a->ps != PS_CAST)
        return;
    enum tvcast_state st = tvcast_state(a->cast);
    const struct tv_channel *c = playing(a);
    char old[1100];
    if (st == TVC_FAILED && c && !a->no_web_rights && tvlist_err_old_url(c->url, old, sizeof(old))) {
        a->no_web_rights = true;                            /* (a programme without web rights: ERR's old stream shows a picture that says so) */
        start_stream(a);
    } else if (st == TVC_FAILED) {
        snprintf(a->perr, sizeof(a->perr), "%s", tvcast_error(a->cast));
        tvcast_stop(a->cast, now);
        a->ps = PS_IDLE;
        a->win.redraw = true;
    } else if (st == TVC_ENDED || st == TVC_IDLE) {
        a->ps = PS_IDLE;
        osd(a, tr("Stopped on %s"), tvcast_device(a->cast)->name);
    }
}

/* where the channel is and how it is doing there, in words */
static void cast_words(const struct app *a, char *out, size_t n)
{
    const char *name = tvcast_device(a->cast)->name;
    enum tvcast_state st = tvcast_state(a->cast);
    if (a->ps != PS_CAST)
        snprintf(out, n, "%s", a->perr[0] ? a->perr : tr("Stopped"));
    else if (st == TVC_PLAYING)
        snprintf(out, n, tr("Playing on %s"), name);
    else if (st == TVC_PAUSED)
        snprintf(out, n, tr("Paused on %s"), name);
    else
        snprintf(out, n, tr("Connecting to %s..."), name);
}

static void set_fullscreen(struct app *a, bool on)
{
    if (on == a->fullscreen)
        return;
    a->fullscreen = on;
    if (on)
        WLC_SEND(a->win.c, a->win.toplevel, LM_XDG_TOPLEVEL_REQ_SET_FULLSCREEN, { .o = 0 });
    else
        WLC_SEND0(a->win.c, a->win.toplevel, LM_XDG_TOPLEVEL_REQ_UNSET_FULLSCREEN);
    a->win.redraw = true;
}

/* The next / previous channel of the list (full screen: Up / Down). */
static void zap(struct app *a, int d)
{
    if (!a->nvis)
        return;
    int at = -1;
    const struct tv_channel *p = playing(a);
    for (int k = 0; p && k < a->nvis; k++)
        if (row_ch(a, k) && !strcmp(row_ch(a, k)->url, p->url))
            at = k;
    at = at < 0 ? (d > 0 ? -1 : a->nvis) : at;
    for (int step = 0; step < a->nvis; step++) {            /* the next channel, over the headers */
        at = ((at + d) % a->nvis + a->nvis) % a->nvis;
        if (row_ch(a, at)) {
            a->sel = at;
            show_sel(a);
            play(a, row_ch(a, at));
            return;
        }
    }
}

/* A reminder whose time has come: a notification card (and the line at the top of the picture). */
static void remind_tick(struct app *a)
{
    int64_t now = (int64_t)time(NULL);
    int i;
    bool changed = false;
    while ((i = tvremind_due(&a->rem, now)) >= 0) {
        char title[200], body[400], msg[640];
        tvremind_text(&a->rem.v[i], now, title, sizeof(title), body, sizeof(body));
        a->rem.v[i].fired = true;
        changed = true;
        if (a->settings && a->win.c) {
            snprintf(msg, sizeof(msg), "TV\x1f%s\t%s\t%d", title, body, 20000);
            WLC_SEND(a->win.c, a->settings, LM_MELLAGUI_SETTINGS_V1_REQ_SET, { .s = "notify" }, { .s = msg });
            wlc_flush(a->win.c);
        }
        osd(a, "%s: %s", title, body);
    }
    changed |= tvremind_prune(&a->rem, now);
    if (changed) {
        tvremind_save(&a->rem);
        a->win.redraw = true;
    }
}

/* The reminder of a programme of the guide's channel, on or off. */
static void toggle_reminder(struct app *a, const struct tv_channel *c, const struct tv_prog *p)
{
    if (!c || !p || p->start <= (int64_t)time(NULL))
        return;
    bool on = tvremind_toggle(&a->rem, c->kind, c->name, c->url, p->start, p->stop, p->title);
    tvremind_save(&a->rem);
    if (on)
        osd(a, tr("Reminder %d min before %s"), a->rem.lead, p->title);
    else
        osd(a, tr("No reminder for %s"), p->title);
    a->win.redraw = true;
}

/* A title the radio sent: kept for its guide panel ("Played lately"). */
static void icy_remember(struct app *a, const char *t)
{
    if (!t[0] || (a->icy_n && !strcmp(a->icy_hist[a->icy_n - 1].title, t)))
        return;
    int max = (int)(sizeof(a->icy_hist) / sizeof(a->icy_hist[0]));
    if (a->icy_n == max) {
        memmove(a->icy_hist, a->icy_hist + 1, sizeof(a->icy_hist[0]) * (size_t)(max - 1));
        a->icy_n--;
    }
    a->icy_hist[a->icy_n].t = (int64_t)time(NULL);
    snprintf(a->icy_hist[a->icy_n].title, sizeof(a->icy_hist[0].title), "%s", t);
    a->icy_n++;
}

/* Called every loop turn: the stream's news, retries, the fetches. */
static const struct tv_prog *on_air(struct app *a, const struct tv_channel *c, bool fetch);
static void fav_drag_to(struct app *a);

static void tick(struct app *a)
{
    if (a->fdrag >= 0 && a->fdrag_moved && now_ms() - a->fdrag_ms > 90) {   /* held at the list's top or bottom: it scrolls */
        int dir = a->py < HEAD_H + ROW_H / 2 ? -1 : a->py > a->win.bh - ROW_H / 2 ? 1 : 0;
        int top = LM_CLAMP(a->top + dir, 0, LM_MAX(0, a->nvis - rows_visible(a)));
        if (dir && top != a->top) {
            a->top = top;
            a->fdrag_ms = now_ms();
            fav_drag_to(a);
        }
    }
    int64_t now = now_ms();
    cast_tick(a, now);
    if (a->pl) {
        enum tvplay_state before = tvplay_state(a->pl);
        unsigned serial;
        if (tvplay_pump(a->pl, now))
            a->win.redraw = true;
        tvplay_frame(a->pl, &serial);
        if (serial != a->sserial)
            a->win.redraw = true;
        enum tvplay_state st = tvplay_state(a->pl);
        if (st == TVP_PLAYING && !a->nsnd && !a->snd_hls) {
            sound_stream_check(a);
            if (!a->pl)
                return;
            st = tvplay_state(a->pl);
        }
        if (st == TVP_PLAYING && before != TVP_PLAYING) {
            a->playing_since = now;
            a->ever_played = true;
        }
        if (st == TVP_PLAYING && a->playing_since && now - a->playing_since > 5000 && !a->played_on) {
            a->played_on = true;                            /* it plays: not one that does not */
            const struct tv_channel *pc = playing(a);
            if (pc && tvbroken_played(&a->broken, pc->url)) {
                tvbroken_save(&a->broken, getenv("MELLAGUI_TV_BROKEN"));
                a->win.redraw = true;
            }
        }
        if (st == TVP_PLAYING && a->playing_since && now - a->playing_since > 30000)
            a->retries = 0;                                 /* it played for a while: a later break may be retried again */
        char old[1100];
        const struct tv_channel *pc = playing(a);
        if ((st == TVP_FAILED || st == TVP_ENDED || tvplay_info(a->pl)->forbidden >= 2) && pc && !a->no_web_rights &&
            tvlist_err_old_url(pc->url, old, sizeof(old))) {
            /* ERR's live.err.ee gives no segments while a programme without web rights is on (403): its old stream shows ERR's picture
             * saying so; when the guide moves on, live.err.ee again (tick) */
            const struct tv_prog *pr = on_air(a, pc, false);
            a->no_web_rights = true;
            a->no_rights_prog = pr ? pr->start : 0;
            a->no_rights_ms = now;
            start_stream(a);
            return;
        }
        if (a->no_web_rights && pc && st == TVP_PLAYING) {
            const struct tv_prog *pr = on_air(a, pc, false);
            if ((pr && pr->start != a->no_rights_prog) || (!pr && now - a->no_rights_ms > 15 * 60000)) {
                a->no_web_rights = false;                   /* another programme: perhaps one with web rights (and subtitles) */
                start_stream(a);
                return;
            }
        }
        if (st == TVP_FAILED || st == TVP_ENDED) {
            bool offline = tvplay_info(a->pl)->offline;
            snprintf(a->perr, sizeof(a->perr), "%s", tvplay_error(a->pl));
            bool again = st == TVP_ENDED || (a->retries == 0 && a->playing_since);
            tvplay_close(a->pl);
            a->pl = NULL;
            a->ps = PS_IDLE;
            if (again && a->retries < RETRIES) {
                a->retries++;
                a->retry_at = now + 1500 * a->retries;
            } else if (!a->ever_played && pc && !offline) {   /* it never played: remembered (hidden in the world lists) */
                tvbroken_failed(&a->broken, pc->url, (int64_t)time(NULL));
                tvbroken_save(&a->broken, getenv("MELLAGUI_TV_BROKEN"));
                if (!a->conf.show_broken && (a->tab == TAB_WTV || a->tab == TAB_WRADIO) && tvlist_find_url(&a->list[a->tab], pc->url) >= 0)
                    osd(a, tr("It did not play: hidden from this list for %d days (Settings)"), TVBROKEN_DAYS);
            }
            a->win.redraw = true;
        }
        if (a->pl && st == TVP_PLAYING && tvplay_info(a->pl)->title[0] && (!a->icy_n || strcmp(a->icy_hist[a->icy_n - 1].title, tvplay_info(a->pl)->title)) &&
            strcmp(a->icy_title, tvplay_info(a->pl)->title))
            icy_remember(a, tvplay_info(a->pl)->title);       /* (ffmpeg reads the stream's titles too) */
        if (a->pl && st == TVP_PLAYING && tvplay_info(a->pl)->has_audio && now - a->hist_ms >= 80) {
            float l, r;
            tvplay_level(a->pl, &l, &r);
            memmove(a->hist, a->hist + 1, sizeof(a->hist) - sizeof(a->hist[0]));
            a->hist[63] = (l + r) / 2;
            a->hist_ms = now;
            if (!tvplay_info(a->pl)->has_video)
                a->win.redraw = true;
        }
    }
    if (a->retry_at && now >= a->retry_at) {
        a->retry_at = 0;
        start_stream(a);
    }
    if (a->icy_next && now >= a->icy_next && !a->icy.pid && a->pl && tvplay_state(a->pl) == TVP_PLAYING && playing(a)) {
        char path[PATH_MAX];                                /* what the radio plays now: every 25 seconds */
        tvcache_path(path, sizeof(path), "icy.bin");
        tvfetch_icy_start(&a->icy, playing(a)->url, path);
        a->icy_next = now + 25000;
    }
    if (a->icy.pid) {
        int r = tvfetch_poll(&a->icy);
        if (r > 0) {
            char hdr[PATH_MAX + 8], t[200];
            snprintf(hdr, sizeof(hdr), "%s.hdr", a->icy.out);
            if (tvlist_icy_title(hdr, a->icy.out, t, sizeof(t)) && strcmp(t, a->icy_title)) {
                snprintf(a->icy_title, sizeof(a->icy_title), "%s", t);
                icy_remember(a, t);
                a->win.redraw = true;
            } else if (!t[0]) {
                a->icy_next = 0;                            /* the stream does not tell: no more questions */
            }
            unlink(a->icy.out);
            unlink(hdr);
        } else if (r < 0) {
            a->icy_next = 0;
        }
    }
    if (a->master.pid) {
        int r = tvfetch_poll(&a->master);
        if (r)
            master_done(a, r);
    }
    if (a->wtv.pid) {
        int r = tvfetch_poll(&a->wtv);
        if (r > 0) {
            tvlist_free(&a->list[TAB_WTV]);
            wtv_load(a, false);
        } else if (r < 0) {
            snprintf(a->lmsg[TAB_WTV], sizeof(a->lmsg[0]), a->list[TAB_WTV].n ? tr("Could not fetch a newer list; this one is older than a week.")
                                                                              : tr("Could not fetch the list of channels (no connection?)."));
            a->win.redraw = true;
        }
    }
    if (searching_online(a)) {
        bool busy = false;
        for (int i = 0; i < 3; i++)
            if (a->radio[i].pid)
                busy |= tvfetch_poll(&a->radio[i]) == 0;
        if (!busy)
            radio_answers(a);
    }
    if (tvlogo_poll(a->logos, now))
        a->win.redraw = true;
    if (tvepg_poll(a->epg, (int64_t)time(NULL)))
        a->win.redraw = true;
    if (tvsubs_poll(a->subs, now_ms(), a->pl ? tvplay_position(a->pl) : 0, (double)time(NULL)))
        a->win.redraw = true;
    remind_tick(a);
    if (a->osd_until && now >= a->osd_until) {
        a->osd_until = 0;
        a->win.redraw = true;
    }
    if (a->digits && now - a->digit_ms > 1300) {            /* the number typed is complete */
        int n = a->digits;
        a->digits = 0;
        int k = 0, left = n;
        for (; k < a->nvis; k++)                            /* the n-th channel: headers have no number */
            if (row_ch(a, k) && --left == 0)
                break;
        if (n >= 1 && k < a->nvis) {
            a->sel = k;
            show_sel(a);
            play(a, row_ch(a, k));
        } else {
            osd(a, tr("There is no channel %d in this list"), n);
        }
    }
    inhibit_sync(a);
}

/* ================================================================ painting ================================================================ */

static void view_rect(const struct app *a, int *x, int *y, int *w, int *h)
{
    if (a->fullscreen) {
        *x = *y = 0;
        *w = a->win.bw;
        *h = a->win.bh;
        return;
    }
    *x = WLRAIL_W + list_w(a);
    *y = 0;
    *w = LM_MAX(a->win.bw - *x, 1);
    *h = LM_MAX(a->win.bh - STAT_H, 1);
}

/* the picture fitted into the view, 16:9 like the canvas */
static void pic_rect(const struct app *a, int vx, int vy, int vw, int vh, int *x, int *y, int *w, int *h)
{
    int cw = a->canvas_w ? a->canvas_w : 16, ch = a->canvas_h ? a->canvas_h : 9;
    *w = vw;
    *h = (int)((long long)vw * ch / cw);
    if (*h > vh) {
        *h = vh;
        *w = (int)((long long)vh * cw / ch);
    }
    *x = vx + (vw - *w) / 2;
    *y = vy + (vh - *h) / 2;
}

/* ---- the programme guide ---- */

/* The channel the guide shows: the one chosen in the list (it follows the cursor), in full screen the one that plays. */
static const struct tv_channel *guide_channel(const struct app *a)
{
    if (!a->fullscreen && row_ch(a, a->sel))
        return row_ch(a, a->sel);
    return playing(a);
}

static void guide_rect(const struct app *a, int *x, int *y, int *w, int *h)
{
    int vx, vy, vw, vh;
    view_rect(a, &vx, &vy, &vw, &vh);
    *w = LM_MIN(400, vw - 40);
    *x = vx + vw - *w;
    *y = vy;
    *h = vh;
}

static bool in_guide(const struct app *a, double px, double py)
{
    if (!a->guide)
        return false;
    int x, y, w, h;
    guide_rect(a, &x, &y, &w, &h);
    return px >= x && py >= y && px < x + w && py < y + h;
}

static void toggle_guide(struct app *a)
{
    a->guide = !a->guide;
    a->guide_url[0] = 0;                                    /* (opened again: from the programme on the air) */
    a->guide_pick = -1;
    a->win.redraw = true;
}

static void hhmm(int64_t t, char *out, size_t n)
{
    time_t tt = (time_t)t;
    struct tm tm;
    localtime_r(&tt, &tm);
    strftime(out, n, "%H:%M", &tm);
}

/* The programme on the air now, or NULL (fetch: its guide is fetched when there is none yet). */
static const struct tv_prog *on_air(struct app *a, const struct tv_channel *c, bool fetch)
{
    enum tvepg_state es;
    int64_t now = (int64_t)time(NULL);
    const struct tv_sched *sc = c ? tvepg_get(a->epg, c, now, fetch, &es) : NULL;
    int i = tvepg_now(sc, now);
    return i >= 0 ? &sc->v[i] : NULL;
}

/* a five-pointed star, filled or as a rim, in a box of `s` pixels */
static void star(struct wlwin *w, int x, int y, int s, uint32_t c, bool filled)
{
    float px[10], py[10], cx = x + s / 2.0f, cy = y + s / 2.0f + s * 0.04f, R = s / 2.0f, r = R * 0.45f;
    for (int i = 0; i < 10; i++) {
        float ang = (float)(-M_PI / 2 + i * M_PI / 5), rad = i % 2 ? r : R;
        px[i] = cx + rad * cosf(ang);
        py[i] = cy + rad * sinf(ang);
    }
    if (!filled) {
        for (int i = 0; i < 10; i++)
            wlrail_line(w, (int)lroundf(px[i]), (int)lroundf(py[i]), (int)lroundf(px[(i + 1) % 10]), (int)lroundf(py[(i + 1) % 10]), 1, c);
        return;
    }
    for (int yy = y; yy < y + s; yy++) {                    /* scan lines: the inside of the polygon (even-odd) */
        float sy = yy + 0.5f, xs[10];
        int n = 0;
        for (int i = 0; i < 10; i++) {
            int j = (i + 1) % 10;
            if ((py[i] <= sy && py[j] > sy) || (py[j] <= sy && py[i] > sy))
                xs[n++] = px[i] + (sy - py[i]) / (py[j] - py[i]) * (px[j] - px[i]);
        }
        for (int i = 1; i < n; i++)
            for (int k = i; k > 0 && xs[k] < xs[k - 1]; k--) {
                float t = xs[k];
                xs[k] = xs[k - 1];
                xs[k - 1] = t;
            }
        for (int i = 0; i + 1 < n; i += 2)
            wlwin_fill(w, (int)lroundf(xs[i]), yy, LM_MAX(1, (int)lroundf(xs[i + 1]) - (int)lroundf(xs[i])), 1, c);
    }
}

static void ic_tv(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 9, cy - 5, 18, 13, 3, c);
    wlwin_round_fill(w, cx - 7, cy - 3, 14, 9, 1, bg);
    wlrail_line(w, cx - 4, cy - 10, cx, cy - 6, 2, c);
    wlrail_line(w, cx + 4, cy - 10, cx, cy - 6, 2, c);
}

static void ic_radio(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 9, cy - 4, 18, 12, 3, c);
    wlwin_round_fill(w, cx - 7, cy - 1, 7, 7, 4, bg);
    wlwin_fill(w, cx + 2, cy - 1, 5, 2, bg);
    wlwin_fill(w, cx + 2, cy + 3, 5, 2, bg);
    wlrail_line(w, cx - 6, cy - 5, cx + 6, cy - 10, 2, c);
}

static void ic_star(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    star(w, cx - 9, cy - 9, 18, c, true);
}

static void ic_stop(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_round_fill(w, cx - 6, cy - 6, 12, 12, 2, c);
}

static void ic_play(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    for (int i = 0; i < 12; i++) {                          /* a triangle pointing right */
        int h = 14 - i * 14 / 12;
        wlwin_fill(w, cx - 5 + i, cy - h / 2, 1, LM_MAX(1, h), c);
    }
}

static void ic_speaker(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg, bool off)
{
    (void)bg;
    wlwin_fill(w, cx - 8, cy - 3, 4, 6, c);
    for (int i = 0; i < 5; i++)
        wlwin_fill(w, cx - 4 + i, cy - 3 - i, 1, 6 + 2 * i, c);
    if (off) {
        wlrail_line(w, cx + 3, cy - 4, cx + 9, cy + 4, 2, c);
        wlrail_line(w, cx + 9, cy - 4, cx + 3, cy + 4, 2, c);
    } else {
        wlrail_line(w, cx + 4, cy - 3, cx + 4, cy + 3, 2, c);
        wlrail_line(w, cx + 7, cy - 6, cx + 8, cy, 2, c);
        wlrail_line(w, cx + 8, cy, cx + 7, cy + 6, 2, c);
    }
}

static void ic_sound(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg) { ic_speaker(w, cx, cy, c, bg, false); }
static void ic_muted(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg) { ic_speaker(w, cx, cy, c, bg, true); }

static void ic_full(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    for (int sx = -1; sx <= 1; sx += 2)
        for (int sy = -1; sy <= 1; sy += 2) {
            int x = cx + sx * 8, y = cy + sy * 7;
            wlwin_fill(w, sx < 0 ? x : x - 5, y - (sy > 0), 6, 2, c);
            wlwin_fill(w, x - (sx > 0), sy < 0 ? y : y - 5, 2, 6, c);
        }
}

static void ic_guide(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    for (int i = -1; i <= 1; i++) {                         /* a schedule: three times and three titles */
        wlwin_fill(w, cx - 9, cy + i * 6 - 1, 4, 3, c);
        wlwin_fill(w, cx - 3, cy + i * 6 - 1, i ? 12 : 9, 3, c);
    }
}

static void ic_gear(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_fill(w, cx - 2, cy - 9, 4, 18, c);                /* the teeth: a cross and its corners */
    wlwin_fill(w, cx - 9, cy - 2, 18, 4, c);
    for (int dx = -1; dx <= 1; dx += 2)
        for (int dy = -1; dy <= 1; dy += 2)
            wlwin_round_fill(w, cx + dx * 5 - 2, cy + dy * 5 - 2, 5, 5, 1, c);
    wlwin_round_fill(w, cx - 6, cy - 6, 12, 12, 6, c);
    wlwin_round_fill(w, cx - 3, cy - 3, 6, 6, 3, bg);
}

/* an eye: the channels that did not play are shown */
static void ic_eye(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 10, cy - 6, 20, 12, 6, c);
    wlwin_round_fill(w, cx - 8, cy - 4, 16, 8, 4, bg);
    wlwin_round_fill(w, cx - 3, cy - 3, 6, 6, 3, c);
}

/* the eye struck through: they are hidden */
static void ic_eye_off(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    ic_eye(w, cx, cy, c, bg);
    for (int i = -8; i <= 8; i++) {                         /* a stroke from the bottom left to the top right, with the ground around it */
        wlwin_fill(w, cx + i - 1, cy - i - 2, 4, 4, bg);
    }
    for (int i = -8; i <= 8; i++)
        wlwin_fill(w, cx + i, cy - i - 1, 2, 2, c);
}

/* a speech bubble: the sound's language */
static void ic_speech(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 10, cy - 8, 20, 13, 5, c);
    for (int i = 0; i < 4; i++)                             /* its tail */
        wlwin_fill(w, cx - 5 + i, cy + 5 + i - 1, 4 - i, 2, c);
    for (int i = -1; i <= 1; i++)                           /* three dots: words */
        wlwin_round_fill(w, cx + i * 5 - 1, cy - 3, 3, 3, 1, bg);
}

/* subtitles: a picture with two lines of text at its bottom */
static void ic_subs(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 10, cy - 7, 20, 14, 3, c);
    wlwin_round_fill(w, cx - 8, cy - 5, 16, 10, 2, bg);
    wlwin_fill(w, cx - 6, cy - 1, 8, 2, c);
    wlwin_fill(w, cx + 3, cy - 1, 3, 2, c);
    wlwin_fill(w, cx - 6, cy + 2, 4, 2, c);
    wlwin_fill(w, cx - 1, cy + 2, 7, 2, c);
}

/* a screen with waves coming into its corner: play on a TV */
static void ic_cast(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 10, cy - 8, 20, 16, 3, c);
    wlwin_round_fill(w, cx - 8, cy - 6, 16, 12, 2, bg);
    wlwin_fill(w, cx - 11, cy - 1, 13, 10, bg);
    wlwin_round_fill(w, cx - 10, cy + 5, 4, 4, 2, c);
    for (int r = 7; r <= 11; r += 4)
        for (int deg = 0; deg <= 90; deg += 6)
            wlwin_fill(w, cx - 10 + (int)lround(r * sin(deg * M_PI / 180)), cy + 7 - (int)lround(r * cos(deg * M_PI / 180)), 2, 2, c);
}

static void rails(const struct app *a, struct wlrail *L)
{
    memset(L, 0, sizeof(*L));
    L->y1 = a->win.bh > 0 ? a->win.bh : 400;
    L->n = RB_N;
    bool active = a->ps != PS_IDLE || a->retry_at;
    static const char *const tips[RB_N] = { N_("Estonia  Ctrl+1"), N_("Favourites  Ctrl+2"), N_("World TV  Ctrl+3"), N_("World radio  Ctrl+4"), NULL, NULL, NULL, N_("Full screen  F"),
                                            N_("Programme guide  G"), NULL, NULL, N_("Settings"), N_("Help  F1") };
    static char stip[96], ctip[96];
    char sb[64], sl[8][8];
    if (a->nsnd > 1 && a->snd_cur >= 0 && a->snd_cur < a->nsnd)
        snprintf(stip, sizeof(stip), tr("Sound: %s (%d of %d)  A"), sound_name(&a->snd[a->snd_cur], a->snd_cur, sb, sizeof(sb)), a->snd_cur + 1, a->nsnd);
    else
        snprintf(stip, sizeof(stip), tr("Sound: %s  A"), playing(a) ? tr("this channel has one") : tr("choose a channel first"));
    int nsl = sub_langs(a, sl, 8);
    if (a->conf.subs[0])
        snprintf(ctip, sizeof(ctip), tr("Subtitles: %s%s  C"), lang_name(a->conf.subs), nsl || !playing(a) ? "" : tr(" (none here)"));
    else
        snprintf(ctip, sizeof(ctip), nsl ? tr("Subtitles: off (%d languages)  C") : tr("Subtitles: off  C"), nsl);
    static char htip[96];
    int nb = tvbroken_count(&a->broken, (int64_t)time(NULL));
    if (a->conf.show_broken)
        snprintf(htip, sizeof(htip), tr("Channels that did not play: shown (%d)  H"), nb);
    else
        snprintf(htip, sizeof(htip), nb ? tr("Channels that did not play: hidden (%d)  H") : tr("No channel is hidden  H"), nb);
    L->it[RB_EE] = (struct wlrail_item){ .tip = tips[RB_EE], .text = "EE", .base = lm_theme.btn_blue, .lite = lm_theme.btn_blue_lit };
    L->it[RB_FAV] = (struct wlrail_item){ .tip = tips[RB_FAV], .icon = ic_star, .base = lm_theme.btn_amber, .lite = lm_theme.btn_amber_lit };
    L->it[RB_WTV] = (struct wlrail_item){ .tip = tips[RB_WTV], .icon = ic_tv, .base = lm_theme.btn_teal, .lite = lm_theme.btn_teal_lit };
    L->it[RB_WRADIO] = (struct wlrail_item){ .tip = tips[RB_WRADIO], .icon = ic_radio, .base = lm_theme.btn_purple, .lite = lm_theme.btn_purple_lit };
    L->it[RB_HIDDEN] = (struct wlrail_item){ .tip = htip, .icon = a->conf.show_broken ? ic_eye : ic_eye_off, .base = lm_theme.btn_grey,
                                             .lite = lm_theme.btn_slate_lit, .lit = a->conf.show_broken, .idle = !nb && !a->conf.show_broken };
    L->it[RB_STOP] = (struct wlrail_item){ .tip = active ? tr("Stop  Space") : tr("Play  Space"), .icon = active ? ic_stop : ic_play, .base = lm_theme.btn_red,
                                           .lite = lm_theme.btn_red_lit, .gap = true, .idle = !active && !playing(a) && !a->nvis };
    L->it[RB_MUTE] = (struct wlrail_item){ .tip = cur_muted(a) ? tr("Sound on  M") : tr("Sound off  M"), .icon = cur_muted(a) ? ic_muted : ic_sound, .base = lm_theme.btn_slate,
                                           .lite = lm_theme.btn_slate_lit, .lit = cur_muted(a) };
    static char ptip[128];
    snprintf(ptip, sizeof(ptip), tr("Play on: %s"), a->cast ? tvcast_device(a->cast)->name : tr("this computer"));
    L->it[RB_CAST] = (struct wlrail_item){ .tip = a->menu_kind == MK_CAST ? NULL : ptip, .icon = ic_cast, .base = lm_theme.btn_purple, .lite = lm_theme.btn_purple_lit,
                                           .lit = a->cast != NULL };
    L->it[RB_FULL] = (struct wlrail_item){ .tip = tips[RB_FULL], .icon = ic_full, .base = lm_theme.btn_green, .lite = lm_theme.btn_green_lit };
    L->it[RB_GUIDE] = (struct wlrail_item){ .tip = tips[RB_GUIDE], .icon = ic_guide, .base = lm_theme.btn_teal, .lite = lm_theme.btn_teal_lit, .lit = a->guide };
    L->it[RB_SOUND] = (struct wlrail_item){ .tip = a->menu_kind == MK_SOUND ? NULL : stip,   /* (no tip over its open menu) */ .icon = ic_speech, .base = lm_theme.btn_blue, .lite = lm_theme.btn_blue_lit, .gap = true,
                                            .idle = a->nsnd < 2 };
    L->it[RB_SUBS] = (struct wlrail_item){ .tip = a->menu_kind == MK_SUBS ? NULL : ctip, .icon = ic_subs, .base = lm_theme.btn_amber, .lite = lm_theme.btn_amber_lit, .lit = a->conf.subs[0] != 0,
                                           .idle = !nsl && !a->conf.subs[0] };
    L->it[RB_SET] = (struct wlrail_item){ .tip = tips[RB_SET], .icon = ic_gear, .base = lm_theme.btn_slate, .lite = lm_theme.btn_slate_lit, .bottom = true,
                                          .lit = a->set_open };
    L->it[RB_HELP] = (struct wlrail_item){ .tip = tips[RB_HELP], .text = "?", .base = lm_theme.btn_grey, .lite = lm_theme.btn_slate_lit, .bottom = true };
    for (int i = 0; i < RB_N; i++)
        L->it[i].show = true;
    for (int t = 0; t < TAB_N; t++)
        L->it[t].lit = a->tab == t;
}

/* the search field's box and the list's top */
static void search_rect(const struct app *a, int *x, int *y, int *w, int *h)
{
    *x = WLRAIL_W + 10;
    *y = 32;
    *w = list_w(a) - 20;
    *h = 26;
}

static void row_rect(const struct app *a, int k, int *x, int *y, int *w, int *h)
{
    struct wlsbar s = { 0 };
    s.n = a->nvis;
    s.vis = rows_visible(a);
    s.h = a->win.bh - HEAD_H;
    *x = WLRAIL_W;
    *y = HEAD_H + (k - a->top) * ROW_H;
    *w = list_w(a) - (wlsbar_on(&s) ? wlsbar_w() : 0);
    *h = ROW_H;
}

static struct wlsbar list_sbar(const struct app *a)
{
    struct wlsbar s = { .x = WLRAIL_W + list_w(a) - wlsbar_w(), .y = HEAD_H, .w = wlsbar_w(), .h = a->win.bh - HEAD_H,
                        .n = a->conf.panel_hidden ? 0 : a->nvis, .vis = rows_visible(a), .top = a->top };
    return s;
}

/* A channel's logo on a tile of w x h (light, or dark for a light logo on a see-through ground), the logo inside `pad`; false = none (yet). */
static bool logo_tile(struct app *a, const char *url, int x, int y, int w, int h, int r, int pad)
{
    struct wlwin *win = &a->win;
    int k = wlwin_scale(win);
    struct tvlogo_pic pic;
    if (!tvlogo_get(a->logos, url, (w - 2 * pad) * k, (h - 2 * pad) * k, now_ms(), &pic))
        return false;
    wlwin_round_fill(win, x, y, w, h, r, pic.light ? 0x2b3242 : 0xf4f5f7);
    wlwin_blit_px_over(win, x + pad + ((w - 2 * pad) * k - pic.w) / (2 * k), y + pad + ((h - 2 * pad) * k - pic.h) / (2 * k), pic.px, pic.w, pic.h, pic.w);
    return true;
}

/* The big logo over a channel's name in the view (radio, connecting): its tile ends `gap` above `bottom`; false = none, or no room. */
static bool view_logo(struct app *a, const char *url, int cx, int bottom, int top_limit)
{
    struct wlwin *win = &a->win;
    int k = wlwin_scale(win), bw = 220, bh = 100, pad = 12;
    struct tvlogo_pic pic;
    if (!tvlogo_get(a->logos, url, bw * k, bh * k, now_ms(), &pic))
        return false;
    int tw = (pic.w + k - 1) / k + 2 * pad, th = (pic.h + k - 1) / k + 2 * pad, ty = bottom - 18 - th;
    if (ty < top_limit)
        return false;
    return logo_tile(a, url, cx - tw / 2, ty, tw, th, 14, pad);
}

static void paint_list(struct app *a)
{
    struct wlwin *w = &a->win;
    int lx = WLRAIL_W, lw = list_w(a);
    a->hidden_hit.w = 0;
    a->nchip = 0;
    if (!lw)
        return;
    wlwin_fill(w, lx, 0, lw, w->bh, lm_theme.background);
    wlwin_fill(w, lx + lw - 1, 0, 1, w->bh, lm_theme.divider);
    char head[96];
    snprintf(head, sizeof(head), "%s", tr(TAB_NAME[a->tab]));
    wlwin_text_bold(w, lx + 12, 8, head, 1, lm_theme.text_bright, lw - 100);
    char count[48];
    int nch = 0, before = 0;                                /* the channels shown, and those above the first row */
    for (int k = 0; k < a->nvis; k++) {
        nch += a->vis[k] >= 0;
        before += k < a->top && a->vis[k] >= 0;
    }
    bool headed = nch < a->nvis;
    if (nch == a->list[a->tab].n || (headed && !a->query[a->tab][0] && !a->filter[a->tab]))      /* (a closed group hides nothing) */
        snprintf(count, sizeof(count), "%d", a->list[a->tab].n);
    else
        snprintf(count, sizeof(count), tr("%d of %d"), nch, a->list[a->tab].n);
    wlwin_text_small(w, lx + lw - 12 - (int)(lm_font_text_width(count) * 0.85), 10, count, 0.85, lm_theme.text_dim, 0);
    int sx, sy, sw, sh;
    search_rect(a, &sx, &sy, &sw, &sh);
    wlwin_round_fill(w, sx, sy, sw, sh, sh / 2, a->search_focus ? lm_theme.accent : lm_theme.border);
    wlwin_round_fill(w, sx + 1, sy + 1, sw - 2, sh - 2, sh / 2 - 1, lm_theme.field);
    const char *q = a->query[a->tab];
    if (!q[0] && !a->search_focus)
        wlwin_text(w, sx + 12, sy + (sh - LM_FONT_H) / 2, a->tab == TAB_WRADIO ? tr("Name, genre or country + Enter") : tr("Search"), 1, lm_theme.text_dim, sw - 24);
    else
        wltext_paint(w, sx + 12, sy + (sh - LM_FONT_H) / 2, sw - 24, a->query[a->tab], a->search_focus, lm_theme.text_soft, lm_theme.button_hover, lm_theme.text_bright);
    const char *msg = a->lmsg[a->tab];
    if (!msg[0] && a->tab == TAB_FAV && !a->list[TAB_FAV].n)
        msg = tr("Star a channel (S, or the star of its row) to keep it here.");
    if (!msg[0] && a->tab == TAB_EE)
        msg = tr("ERR's own channels, free to watch.");
    int cy = sy + sh + 5, ch = 18, wide = 0;                /* the filters: short words when the long ones do not fit */
    for (int i = 0; i < FL_N; i++)
        if (TAB_FILTERS[a->tab] & 1u << i)
            wide += (int)(lm_font_text_width(tr(FILTER_NAME[i])) * 0.8) + 18;
    const char *const *word = wide <= lw - 20 ? FILTER_NAME : FILTER_SHORT;
    for (int i = 0, cx = sx; i < FL_N; i++) {
        if (!(TAB_FILTERS[a->tab] & 1u << i))
            continue;
        int cw = (int)(lm_font_text_width(tr(word[i])) * 0.8) + 14;
        bool on = a->filter[a->tab] & 1u << i, hot = a->chip_hot == a->nchip;
        wlwin_round_fill(w, cx, cy, cw, ch, ch / 2, on ? lm_theme.accent : hot ? lm_theme.button_hover : lm_theme.control);
        wlwin_text_small(w, cx + 7, cy + (ch - LM_FONT_H) / 2 + 1, tr(word[i]), 0.8, on ? lm_theme.on_colour : hot ? lm_theme.text_bright : lm_theme.text_soft, 0);
        a->chip[a->nchip].x = cx;
        a->chip[a->nchip].y = cy;
        a->chip[a->nchip].w = cw;
        a->chip[a->nchip].h = ch;
        a->chip[a->nchip++].bit = i;
        cx += cw + 4;
    }
    char hid[200];
    if (a->nhidden && !searching_online(a) && !(a->filter[a->tab] & 1 << FL_BROKEN)) {               /* (instead of the line: what is hidden, and a click shows it) */
        snprintf(hid, sizeof(hid), tr("%d hidden: did not play. Show"), a->nhidden);
        msg = hid;
        a->hidden_hit.x = lx + 12;
        a->hidden_hit.y = sy + sh + 26;
        a->hidden_hit.w = LM_MIN(lw - 24, (int)(lm_font_text_width(hid) * 0.8) + 4);
        a->hidden_hit.h = 16;
    }
    wlwin_text_small(w, lx + 12, sy + sh + 28, msg, 0.8, msg == hid ? lm_theme.accent : lm_theme.text_dim, lw - 24);
    const struct tv_channel *p = playing(a);
    int vis = rows_visible(a), number = before;
    for (int k = a->top; k < a->nvis && k < a->top + vis + 1; k++) {
        int x, y, rw, rh;
        row_rect(a, k, &x, &y, &rw, &rh);
        if (y >= w->bh)
            break;
        if (a->vis[k] < 0) {                                /* a group's header: open or closed, its name, how many */
            const char *g = row_head(a, k);
            int n = 0;
            for (int i = 0; i < a->list[a->tab].n; i++)
                n += !strcmp(a->list[a->tab].v[i].folder, g);
            if (k == a->fdrag && a->fdrag_moved) {          /* the group being moved: lifted, with an edge */
                wlwin_round_fill(w, x + 3, y + 7, rw - 6, rh - 10, 9, lm_theme.accent);
                wlwin_round_fill(w, x + 5, y + 9, rw - 10, rh - 14, 7, lm_theme.button_hover);
            } else if (k == a->sel || k == a->row_hover)
                wlwin_round_fill(w, x + 4, y + 8, rw - 8, rh - 12, 8, k == a->sel && !a->search_focus ? lm_theme.button_hover : lm_theme.control);
            bool open = a->query[a->tab][0] || a->filter[a->tab] || group_closed_at(a, g) < 0;
            int ax = x + 16, ay = y + rh / 2 + 2;
            for (int i = 0; i < 5; i++) {                   /* the arrow: down when open, to the right when closed */
                if (open)
                    wlwin_fill(w, ax - 4 + i, ay - 2 + i, 9 - 2 * i, 1, lm_theme.text_soft);
                else
                    wlwin_fill(w, ax - 2 + i, ay - 4 + i, 1, 9 - 2 * i, lm_theme.text_soft);
            }
            wlwin_text_bold(w, x + 28, ay - LM_FONT_H / 2, g[0] ? g : tr("Other"), 1, lm_theme.text_bright, rw - 80);
            char num[16];
            snprintf(num, sizeof(num), "%d", n);
            wlwin_text_small(w, x + rw - 16 - (int)(lm_font_text_width(num) * 0.8), ay - (int)(LM_FONT_H * 0.4), num, 0.8, lm_theme.text_dim, 0);
            wlwin_fill(w, x + 12, y + rh - 2, rw - 24, 1, lm_theme.divider);
            continue;
        }
        const struct tv_channel *c = &a->list[a->tab].v[a->vis[k]];
        bool now = p && !strcmp(p->url, c->url);
        if (k == a->fdrag && a->fdrag_moved) {             /* the favourite being moved: lifted, with an edge */
            wlwin_round_fill(w, x + 3, y, rw - 6, rh, 9, lm_theme.accent);
            wlwin_round_fill(w, x + 5, y + 2, rw - 10, rh - 4, 7, lm_theme.button_hover);
        } else if (k == a->sel)
            wlwin_round_fill(w, x + 4, y + 1, rw - 8, rh - 2, 8, a->search_focus ? lm_theme.control : lm_theme.button_hover);
        else if (k == a->row_hover)
            wlwin_round_fill(w, x + 4, y + 1, rw - 8, rh - 2, 8, lm_theme.control);
        if (now)
            wlwin_round_fill(w, x + 4, y + 8, 3, rh - 16, 1, lm_theme.accent);
        char num[16];
        snprintf(num, sizeof(num), "%d", ++number);
        int nw = (int)(lm_font_text_width(num) * 0.75);
        wlwin_text_small(w, x + ROW_TILE_X - 5 - nw, y + (rh - (int)(LM_FONT_H * 0.75)) / 2, num, 0.75, lm_theme.text_dim, 0);
        int lx0 = x + ROW_TILE_X, ly0 = y + (rh - ROW_TILE_H) / 2;
        if (!logo_tile(a, c->logo, lx0, ly0, ROW_TILE_W, ROW_TILE_H, 6, 3)) {
            uint32_t tile = lm_mix_rgb(k == a->sel ? lm_theme.button_hover : lm_theme.background, lm_theme.text_dim, 0.12);
            wlwin_round_fill(w, lx0, ly0, ROW_TILE_W, ROW_TILE_H, 6, tile);
            (c->kind == TV_RADIO ? ic_radio : ic_tv)(w, lx0 + ROW_TILE_W / 2, ly0 + ROW_TILE_H / 2, now ? lm_theme.accent : lm_theme.text_dim, tile);
        }
        int tx = x + ROW_TEXT_X, tw = rw - ROW_TEXT_X - 30;
        bool broken = a->broken.n && tvbroken_when(&a->broken, c->url, (int64_t)time(NULL));
        (now ? wlwin_text_bold : wlwin_text)(w, tx, y + 5, c->name, 1, now ? lm_theme.text_bright : broken ? lm_theme.text_dim : lm_theme.text, tw);
        char sub[300];
        const struct tv_prog *pr = on_air(a, c, a->tab == TAB_EE || a->tab == TAB_FAV);   /* (the long world lists never start downloads) */
        if (pr) {                                           /* what is on: its start, its title and how far it is */
            char t[16];
            hhmm(pr->start, t, sizeof(t));
            snprintf(sub, sizeof(sub), "%s  %s", t, pr->title);
            wlwin_text_small(w, tx, y + 24, sub, 0.8, lm_theme.text_soft, tw);
            int64_t nw = (int64_t)time(NULL);
            double f = (double)(nw - pr->start) / (double)LM_MAX(1, pr->stop - pr->start);
            int bw = LM_MIN(tw, 120);
            wlwin_fill(w, tx, y + rh - 4, bw, 2, lm_theme.control);
            wlwin_fill(w, tx, y + rh - 4, LM_MAX(2, (int)(bw * f)), 2, now ? lm_theme.accent : lm_theme.text_dim);
        } else {
            const char *grp = a->tab == TAB_EE ? "" : c->group;
            snprintf(sub, sizeof(sub), "%s%s%s%s", broken ? tr("Did not play · ") : "", grp, grp[0] && c->note[0] ? " · " : "", c->note[0] ? tr(c->note) : "");
            wlwin_text_small(w, tx, y + 24, sub, 0.8, lm_theme.text_dim, tw);
        }
        bool fav = is_fav(a, c->url);
        if (fav || k == a->row_hover || k == a->star_hover)
            star(w, x + rw - 28, y + 13, 18, fav ? lm_theme.warn : k == a->star_hover ? lm_theme.text : lm_theme.text_dim, fav);
    }
    if (!a->nvis) {
        const char *empty = a->list[a->tab].n ? (a->filter[a->tab] ? tr("Nothing matches the filters.") : tr("Nothing matches the search.")) : a->tab == TAB_FAV ? tr("No favourites yet.") : searching_online(a) || a->wtv.pid ? "" : tr("The list is empty.");
        wlwin_text(w, lx + 16, HEAD_H + 12, empty, 1, lm_theme.text_dim, lw - 32);
    }
    struct wlsbar s = list_sbar(a);
    wlsbar_paint(w, &s, a->sb_hot || a->sb_grab >= 0);
}

/* nearest-neighbour scaling of the picture into a buffer of the physical size it is shown at (made again only for a new picture or another size) */
static void scale_into(struct app *a, const uint32_t *src, int sw, int sh, int dw, int dh)
{
    if (dw <= 0 || dh <= 0)
        return;
    if (a->sw != dw || a->sh != dh || !a->scaled) {
        uint32_t *n = realloc(a->scaled, (size_t)dw * (size_t)dh * 4);
        if (!n)
            return;
        a->scaled = n;
        a->sw = dw;
        a->sh = dh;
    }
    static int *xm;
    static int xm_n;
    if (xm_n < dw) {
        int *n = realloc(xm, (size_t)dw * sizeof(int));
        if (!n)
            return;
        xm = n;
        xm_n = dw;
    }
    for (int x = 0; x < dw; x++)
        xm[x] = (int)((long long)x * sw / dw);
    for (int y = 0; y < dh; y++) {
        const uint32_t *s = src + (size_t)((long long)y * sh / dh) * (size_t)sw;
        uint32_t *d = a->scaled + (size_t)y * (size_t)dw;
        if (dw == sw)
            memcpy(d, s, (size_t)dw * 4);
        else
            for (int x = 0; x < dw; x++)
                d[x] = s[xm[x]];
    }
}

static void centred(struct wlwin *w, int cx, int y, const char *s, int scale, uint32_t c, int maxw, bool bold)
{
    int tw = (bold ? lm_font_text_width_bold(s) : lm_font_text_width(s)) * scale;
    if (tw > maxw)
        tw = maxw;
    (bold ? wlwin_text_bold : wlwin_text)(w, cx - tw / 2, y, s, scale, c, maxw);
}

static void paint_radio(struct app *a, int vx, int vy, int vw, int vh)
{
    struct wlwin *w = &a->win;
    const struct tv_channel *c = playing(a);
    const struct tvplay_info *in = a->pl ? tvplay_info(a->pl) : NULL;
    for (int y = 0; y < vh; y += 4)                         /* a deep gradient */
        wlwin_fill(w, vx, vy + y, vw, 4, lm_mix_rgb(0x101828, 0x24163a, (double)y / vh));
    int cx = vx + vw / 2, y = vy + vh / 2 - 90;
    view_logo(a, c->logo, cx, y, vy + 12);
    centred(w, cx, y, c->name, 2, 0xffffff, vw - 40, true);
    y += LM_FONT_H * 2 + 14;
    const struct tv_prog *pr = on_air(a, c, false);
    if (pr) {                                               /* the programme on the air (ERR's radios) */
        char t0[16], t1[16], line0[400];
        hhmm(pr->start, t0, sizeof(t0));
        hhmm(pr->stop, t1, sizeof(t1));
        snprintf(line0, sizeof(line0), "%s - %s  %s", t0, t1, pr->title);
        centred(w, cx, y, line0, 1, 0x9fd0ff, vw - 40, true);
        y += LM_FONT_H + 6;
    }
    const char *title = a->icy_title[0] ? a->icy_title : in ? in->title : "";
    if (title[0]) {
        centred(w, cx, y, title, 1, 0xffe9a8, vw - 40, false);
        y += LM_FONT_H + 6;
    }
    char line[300] = "";
    if (in && in->icy_desc[0] && strcmp(in->icy_desc, c->name))
        snprintf(line, sizeof(line), "%s", in->icy_desc);
    else if (c->group[0])
        snprintf(line, sizeof(line), "%s", c->group);
    centred(w, cx, y, line, 1, 0xa9b4cc, vw - 40, false);
    int bars = 64, bw = LM_MIN(8, LM_MAX(3, (vw - 80) / bars - 2)), total = bars * (bw + 2), bx = cx - total / 2, base = vy + vh / 2 + 80;
    for (int i = 0; i < bars; i++) {                         /* the level of the last seconds, scrolling to the left, mirrored */
        float v = a->hist[i];
        int h = (int)(sqrtf(v) * 70);
        uint32_t col = lm_mix_rgb(0x4fb3ff, 0xff7ad9, (double)i / bars);
        if (h > 0) {
            wlwin_round_fill(w, bx + i * (bw + 2), base - h, bw, h, bw / 2, col);
            wlwin_round_fill(w, bx + i * (bw + 2), base + 2, bw, h / 3 + 1, bw / 2, lm_mix_rgb(col, 0x101828, 0.6));
        }
    }
}

/* Words wrapped into lines of at most maxw pixels (scale `sc`); at most `maxl` lines, the last one cut. Returns the lines painted. */
static int wrapped(struct wlwin *w, int x, int y, int maxw, const char *s, double sc, uint32_t col, int lh, int maxl)
{
    int lines = 0;
    while (*s && lines < maxl) {
        while (*s == ' ')
            s++;
        int fit = lm_font_fit(s, (int)(maxw / sc)), len = (int)strlen(s);
        if (fit <= 0)
            break;
        if (fit < len && lines + 1 < maxl) {
            int sp = fit;
            while (sp > 0 && s[sp] != ' ')
                sp--;
            fit = sp > 0 ? sp : fit;
        }
        char line[512];
        snprintf(line, sizeof(line), "%.*s", LM_MIN(fit, (int)sizeof(line) - 1), s);
        wlwin_text_small(w, x, y + lines * lh, line, sc, col, maxw);
        lines++;
        s += fit;
    }
    return lines;
}

/* how wide wlwin_text_small draws a text (logical pixels) */
static int small_w(const char *s, double size)
{
    if (!lm_font_proportional() || size >= 1.0 || size < 0.5)
        return wlcard_text_w(s);
    int w = 0, len = (int)strlen(s);
    for (int i = 0; i < len;) {
        int used;
        uint32_t cp = lm_utf8_decode(s + i, len - i, &used);
        i += used > 0 ? used : 1;
        struct lm_font_glyph g;
        lm_font_label_scaled(cp, size, false, &g);
        w += g.advance;
    }
    return w;
}

/* a small bell (a reminder) at cx, cy */
static void bell(struct wlwin *w, int cx, int cy, uint32_t c)
{
    wlwin_round_fill(w, cx - 5, cy - 6, 10, 11, 5, c);      /* the dome */
    wlwin_fill(w, cx - 5, cy - 1, 10, 4, c);
    wlwin_round_fill(w, cx - 7, cy + 3, 14, 3, 1, c);       /* the rim */
    wlwin_round_fill(w, cx - 2, cy + 6, 4, 3, 1, c);        /* the clapper */
}

static void paint_guide(struct app *a)
{
    struct wlwin *w = &a->win;
    int gx, gy, gw, gh;
    guide_rect(a, &gx, &gy, &gw, &gh);
    wlwin_fill(w, gx, gy, gw, gh, 0x12161f);
    wlwin_fill(w, gx, gy, 1, gh, 0x2c3446);
    a->guide_sb.n = 0;
    a->guide_nhit = 0;
    a->guide_bell.i = -1;
    const struct tv_channel *c = guide_channel(a);
    if (!c) {
        wlwin_text(w, gx + 18, gy + 18, tr("Choose a channel to see its programmes."), 1, 0x9aa3b5, gw - 36);
        return;
    }
    enum tvepg_state es;
    int64_t now = (int64_t)time(NULL);
    const struct tv_sched *sc = tvepg_get(a->epg, c, now, true, &es);
    wlwin_text_bold(w, gx + 18, gy + 14, c->name, 1, 0xffffff, gw - 36);
    int cur = tvepg_now(sc, now);
    if (strcmp(a->guide_url, c->url)) {                     /* another channel: from the programme on the air */
        snprintf(a->guide_url, sizeof(a->guide_url), "%s", c->url);
        a->guide_pick = -1;
        a->guide_top = -1;
    }
    const struct tv_channel *pl = playing(a);
    if ((!sc || !sc->n) && c->kind == TV_RADIO && pl && !strcmp(pl->url, c->url) && a->icy_n) {
        wlwin_text_small(w, gx + 18, gy + 34, tr("Played lately (the station's own titles)"), 0.8, 0x8a93a6, gw - 36);
        int y = gy + 58;
        for (int i = a->icy_n - 1; i >= 0 && y < gy + gh - 22; i--) {   /* newest first */
            char t[16];
            hhmm(a->icy_hist[i].t, t, sizeof(t));
            bool newest = i == a->icy_n - 1;
            if (newest)
                wlwin_round_fill(w, gx + 8, y - 2, 3, 22, 1, lm_theme.accent);
            wlwin_text(w, gx + 18, y, t, 1, newest ? 0xffffff : 0xa9b2c3, 0);
            int lines = wrapped(w, gx + 76, y, gw - 76 - 16, a->icy_hist[i].title, 1.0, newest ? 0xffffff : 0xd6dbe5, 20, 2);
            y += LM_MAX(1, lines) * 20 + 4;
        }
        return;
    }
    if (!sc || !sc->n) {
        const char *why = c->kind == TV_RADIO ? (pl && !strcmp(pl->url, c->url) ? tr("This station sends no programme guide. The titles it sends of what it plays are listed here as they come.")
                                                                                  : tr("This station sends no programme guide. While it plays, the titles it sends of what it plays are listed here."))
                        : es == TVEPG_LOADING ? tr("Fetching the programme guide...")
                        : es == TVEPG_FAILED  ? tr("The programme guide could not be fetched (no connection?).")
                        : sc                  ? tr("The guide has no programmes for this channel now.")
                                              : tr("No programme guide is known for this channel.");
        wrapped(w, gx + 18, gy + 44, gw - 36, why, 0.9, 0x9aa3b5, 18, 4);
        return;
    }
    if (a->guide_top < 0) {                                 /* the one before the programme on the air is shown too */
        int first = 0;
        while (first < sc->n && sc->v[first].stop <= now)
            first++;
        a->guide_top = LM_MAX(0, (cur >= 0 ? cur : first) - 1);
    }
    a->guide_top = LM_MAX(0, LM_MIN(a->guide_top, sc->n - 1));
    char day[64];
    {
        time_t tt = (time_t)sc->v[a->guide_top].start;
        struct tm tm;
        localtime_r(&tt, &tm);
        strftime(day, sizeof(day), tr("Programme guide · %A %d.%m."), &tm);
    }
    wlwin_text_small(w, gx + 18, gy + 34, day, 0.8, 0x8a93a6, gw - 36);
    int sbw = wlsbar_w() + 4;                               /* (room for the scroll bar at the right) */
    int y = gy + 58, tx = gx + 76, tw = gw - 76 - 16 - sbw, last_day = -1, shown = 0;
    for (int i = a->guide_top; i < sc->n && y < gy + gh - 22; i++) {
        shown++;
        const struct tv_prog *p = &sc->v[i];
        time_t tt = (time_t)p->start;
        struct tm tm;
        localtime_r(&tt, &tm);
        if (last_day >= 0 && tm.tm_yday != last_day) {      /* a new day */
            char d[48];
            strftime(d, sizeof(d), "%A %d.%m.", &tm);
            wlwin_fill(w, gx + 18, y + 6, gw - 36, 1, 0x2c3446);
            wlwin_text_small(w, gx + 18, y + 10, d, 0.8, 0x8a93a6, gw - 36);
            y += 30;
        }
        last_day = tm.tm_yday;
        bool on = i == cur, past = p->stop <= now, open = i == a->guide_pick || (a->guide_pick < 0 && on);
        int y0 = y;
        char t[16];
        hhmm(p->start, t, sizeof(t));
        if (on)
            wlwin_round_fill(w, gx + 8, y - 2, 3, 22, 1, lm_theme.accent);
        wlwin_text(w, gx + 18, y, t, 1, past ? 0x5d6576 : on ? 0xffffff : 0xa9b2c3, 0);
        bool reminded = tvremind_find(&a->rem, c->url, p->start) >= 0;
        if (reminded)
            bell(w, gx + gw - 24 - sbw, y + 8, 0xffc04d);
        (on ? wlwin_text_bold : wlwin_text)(w, tx, y, p->title, 1, past ? 0x6f7787 : on ? 0xffffff : 0xd6dbe5, tw - (reminded ? 22 : 0));
        y += 22;
        if (open) {
            if (on) {                                       /* how far it is, and how long is left */
                double f = (double)(now - p->start) / (double)LM_MAX(1, p->stop - p->start);
                int bw = tw - 70;
                wlwin_round_fill(w, tx, y + 5, bw, 4, 2, 0x2c3446);
                wlwin_round_fill(w, tx, y + 5, LM_MAX(4, (int)(bw * f)), 4, 2, lm_theme.accent);
                char left[32];
                snprintf(left, sizeof(left), tr("%d min left"), (int)((p->stop - now + 59) / 60));
                wlwin_text_small(w, tx + bw + 8, y, left, 0.75, 0x8a93a6, 0);
                y += 16;
            } else {
                char e[16], span[48];
                hhmm(p->stop, e, sizeof(e));
                snprintf(span, sizeof(span), "%s - %s, %d min", t, e, (int)((p->stop - p->start + 30) / 60));
                wlwin_text_small(w, tx, y, span, 0.75, 0x8a93a6, tw);
                y += 16;
                if (!past) {                                /* a programme to come: a reminder can be set */
                    char lbl[64];
                    if (reminded)
                        snprintf(lbl, sizeof(lbl), tr("Reminder on, %d min before"), a->rem.lead);
                    else
                        snprintf(lbl, sizeof(lbl), tr("Remind me"));
                    int bw = small_w(lbl, 0.85) + 44, bh = 24;
                    wlwin_round_fill(w, tx, y + 4, bw, bh, bh / 2, reminded ? 0x5a4612 : 0x26304a);
                    bell(w, tx + 16, y + 4 + bh / 2 - 1, reminded ? 0xffc04d : 0xc9d3e6);
                    wlwin_text_small(w, tx + 30, y + 4 + (bh - LM_FONT_H) / 2, lbl, 0.85, reminded ? 0xffe3a3 : 0xe2e8f2, 0);
                    a->guide_bell.x = tx;
                    a->guide_bell.y = y + 4;
                    a->guide_bell.w = bw;
                    a->guide_bell.h = bh;
                    a->guide_bell.i = i;
                    y += bh + 8;
                }
            }
            if (p->desc[0])
                y += wrapped(w, tx, y + 2, tw, p->desc, 0.85, 0xb8c0d0, 17, 7) * 17 + 4;
            y += 6;
        }
        if (a->guide_nhit < (int)(sizeof(a->guide_hit) / sizeof(a->guide_hit[0])))
            a->guide_hit[a->guide_nhit++] = (typeof(a->guide_hit[0])){ y0 - 2, y - y0, i };
    }
    /* the scroll bar, in programmes: a page is as many as show (they are not all of one height, so the thumb is near enough) */
    struct wlsbar sb = { .x = gx + gw - wlsbar_w() - 2, .y = gy + 54, .w = wlsbar_w(), .h = gh - 58, .n = sc->n,
                         .vis = LM_MAX(1, shown - (y >= gy + gh - 22 ? 1 : 0)), .top = a->guide_top };
    if (wlsbar_on(&sb)) {
        a->guide_sb = sb;
        wlsbar_paint(w, &sb, a->guide_grab >= 0 || a->guide_sb_hot);
    }
}

/* The subtitles on now, over the bottom of the picture (x, y, pw, ph: the canvas; the stream's own picture inside it). */
static void paint_subs(struct app *a, int x, int y, int pw, int ph)
{
    a->subs_shown[0] = 0;
    if (!a->conf.subs[0] || !a->pl || !a->subs)
        return;
    const struct tvplay_info *in = tvplay_info(a->pl);
    if (in->src_w > 0 && in->src_h > 0) {                   /* (the black bars of the canvas are not the picture) */
        int cw = a->canvas_w, ch = a->canvas_h, iw = cw, ih = (int)((long long)cw * in->src_h / in->src_w);
        if (ih > ch) {
            ih = ch;
            iw = (int)((long long)ch * in->src_w / in->src_h);
        }
        int nx = x + (int)((long long)(cw - iw) / 2 * pw / cw), ny = y + (int)((long long)(ch - ih) / 2 * ph / ch);
        pw = (int)((long long)iw * pw / cw);
        ph = (int)((long long)ih * ph / ch);
        x = nx;
        y = ny;
    }
    const struct tv_cue *cue[4];
    int n = tvsubs_at(a->subs, tvplay_position(a->pl), (double)time(NULL), cue, 4);
    if (!n)
        return;
    struct wlwin *w = &a->win;
    double size = LM_CLAMP(ph / 19.0 / LM_FONT_H, 0.8, 4.0);
    int lh = (int)lround(LM_FONT_H * size), pad = LM_MAX(4, lh / 4), maxw = pw * 9 / 10 - 2 * pad;
    char lines[12][400];
    int nl = 0;
    for (int i = 0; i < n; i++) {
        const char *s = cue[i]->text;
        while (*s && nl < 12) {                             /* its lines, wrapped at words where they are too wide */
            size_t len = strcspn(s, "\n");
            char one[400];
            snprintf(one, sizeof(one), "%.*s", (int)len, s);
            char *p = one;
            while (*p && nl < 12) {
                size_t fit = strlen(p);
                char save;
                for (;;) {
                    save = p[fit];
                    p[fit] = 0;
                    int tw = wlwin_text_sized_w(w, p, size, true);
                    p[fit] = save;
                    if (tw <= maxw || fit <= 1)
                        break;
                    size_t b = fit;
                    while (b > 0 && p[b] != ' ')
                        b--;
                    if (b == 0) {                           /* one long word: cut where it fits */
                        fit--;
                        while (fit > 1 && (p[fit] & 0xc0) == 0x80)
                            fit--;
                    } else {
                        fit = b;
                    }
                }
                snprintf(lines[nl++], sizeof(lines[0]), "%.*s", (int)fit, p);
                p += fit;
                while (*p == ' ')
                    p++;
            }
            s += len;
            if (*s == '\n')
                s++;
        }
        size_t o = strlen(a->subs_shown);                   /* (for the dump) */
        snprintf(a->subs_shown + o, sizeof(a->subs_shown) - o, "%s%s", o ? "|" : "", cue[i]->text);
    }
    int gap = LM_MAX(1, lh / 10), total = nl * (lh + 2 * gap);
    int ly = y + ph - ph / 14 - total;
    for (int i = 0; i < nl; i++, ly += lh + 2 * gap) {
        int tw = wlwin_text_sized_w(w, lines[i], size, true), bx = x + (pw - tw) / 2 - pad;
        wlwin_shade(w, bx, ly, tw + 2 * pad, lh + 2 * gap, 0x000000, 175);
        wlwin_text_sized(w, bx + pad, ly + gap, lines[i], size, true, 0xffffff, 0);
    }
}

static void paint_view(struct app *a)
{
    struct wlwin *w = &a->win;
    int vx, vy, vw, vh;
    view_rect(a, &vx, &vy, &vw, &vh);
    wlwin_fill(w, vx, vy, vw, vh, 0x000000);
    if (a->guide) {                                         /* the picture makes room for the guide beside it */
        int gx, gy, gw, gh;
        guide_rect(a, &gx, &gy, &gw, &gh);
        vw -= gw;
    }
    const struct tv_channel *c = playing(a);
    const uint32_t *frame = NULL;
    unsigned serial = 0;
    if (a->pl)
        frame = tvplay_frame(a->pl, &serial);
    if (c && c->kind == TV_RADIO && a->pl && tvplay_state(a->pl) == TVP_PLAYING) {
        paint_radio(a, vx, vy, vw, vh);
    } else if (frame) {
        int x, y, pw, ph, fw, fh, k = wlwin_scale(w);
        pic_rect(a, vx, vy, vw, vh, &x, &y, &pw, &ph);
        tvplay_size(a->pl, &fw, &fh);
        if (serial != a->sserial || a->sw != pw * k || a->sh != ph * k)
            scale_into(a, frame, fw, fh, pw * k, ph * k);
        a->sserial = serial;
        if (a->scaled && a->sw == pw * k && a->sh == ph * k)
            wlwin_blit_px(w, x, y, a->scaled, a->sw, a->sh, a->sw, vx, vy, vw, vh);
        paint_subs(a, x, y, pw, ph);
    }
    int cx = vx + vw / 2, cy = vy + vh / 2;
    if (c && a->cast) {
        char what[320];
        cast_words(a, what, sizeof(what));
        view_logo(a, c->logo, cx, cy - 30, vy + 12);
        centred(w, cx, cy - 30, c->name, 2, 0xffffff, vw - 40, true);
        centred(w, cx, cy + 10, what, 1, a->ps != PS_CAST && a->perr[0] ? 0xff9a8a : 0xb8c0d0, vw - 40, false);
    } else if (!c) {
        centred(w, cx, cy - 40, tr("Television and radio"), 2, 0xe8ecf4, vw - 40, true);
        centred(w, cx, cy + 4, tr("Choose a channel at the left, or press Enter."), 1, 0x9aa3b5, vw - 40, false);
        centred(w, cx, cy + 26, tr("World TV and World radio list thousands of free channels."), 1, 0x9aa3b5, vw - 40, false);
    } else if (!frame || !a->pl || tvplay_state(a->pl) != TVP_PLAYING) {
        bool radio_on = c->kind == TV_RADIO && a->pl && tvplay_state(a->pl) == TVP_PLAYING;
        if (!radio_on) {
            const char *what = a->ps == PS_RESOLVING || (a->pl && tvplay_state(a->pl) == TVP_CONNECTING) ? tr("Connecting...") : a->retry_at ? tr("The stream broke off: trying again...") : a->perr[0] ? a->perr : tr("Stopped");
            if (!frame) {
                view_logo(a, c->logo, cx, cy - 30, vy + 12);
                centred(w, cx, cy - 30, c->name, 2, 0xffffff, vw - 40, true);
                centred(w, cx, cy + 10, what, 1, a->perr[0] && !a->retry_at && a->ps == PS_IDLE ? 0xff9a8a : 0xb8c0d0, vw - 40, false);
            }
        }
    }
    if (a->guide)
        paint_guide(a);
    int64_t now = now_ms();
    if (a->osd_until > now && a->osd[0]) {                  /* what just changed, at the top of the picture */
        int tw = LM_MIN(lm_font_text_width_bold(a->osd) + 28, vw - 20);
        wlwin_round_fill(w, vx + (vw - tw) / 2, vy + 14, tw, 30, 15, 0x202634);
        wlwin_text_bold(w, vx + (vw - tw) / 2 + 14, vy + 14 + (30 - LM_FONT_H) / 2, a->osd, 1, 0xffffff, tw - 28);
    }
    if (a->digits) {
        char n[16];
        snprintf(n, sizeof(n), "%d", a->digits);
        wlwin_text_bold(w, vx + vw - 30 - lm_font_text_width_bold(n) * 3, vy + 20, n, 3, 0x7dff9a, 0);
    }
}

static void vol_rect(const struct app *a, int *x, int *y, int *w, int *h)
{
    *w = VOL_W;
    *h = 6;
    *x = a->win.bw - VOL_W - 16;
    *y = a->win.bh - STAT_H / 2 - 3;
}

static void paint_status(struct app *a)
{
    struct wlwin *w = &a->win;
    int vx, vy, vw, vh;
    view_rect(a, &vx, &vy, &vw, &vh);
    int y = w->bh - STAT_H;
    wlwin_fill(w, vx, y, vw, STAT_H, lm_theme.bar);
    char line[400] = "";
    const struct tv_channel *c = playing(a);
    if (c && a->pl && tvplay_state(a->pl) == TVP_PLAYING) {
        const struct tvplay_info *in = tvplay_info(a->pl);
        char v[96] = "", s[64] = "";
        if (in->has_video && in->vcodec[0])
            snprintf(v, sizeof(v), " · %s %dx%d%s%.0f%s", in->vcodec, in->src_w, in->src_h, in->fps > 0 ? " " : "", in->fps, in->fps > 0 ? " fps" : "");
        if (in->has_audio && in->acodec[0])
            snprintf(s, sizeof(s), " · %s %d kHz", in->acodec, (in->rate + 500) / 1000);
        char snd[96] = "", buf[64];
        if (a->nsnd > 1 && a->snd_cur >= 0 && a->snd_cur < a->nsnd)
            snprintf(snd, sizeof(snd), tr(" · sound: %s"), sound_name(&a->snd[a->snd_cur], a->snd_cur, buf, sizeof(buf)));
        const struct tv_prog *pr = on_air(a, c, false);
        snprintf(line, sizeof(line), "%s%s%s%s%s%s", c->name, pr ? " · " : "", pr ? pr->title : "", snd, v, s);
    } else if (c && a->cast && a->ps == PS_CAST) {
        char what[320];
        cast_words(a, what, sizeof(what));
        const struct tv_prog *pr = on_air(a, c, false);
        snprintf(line, sizeof(line), "%s%s%s · %s", c->name, pr ? " · " : "", pr ? pr->title : "", what);
    } else if (c) {
        snprintf(line, sizeof(line), "%s · %s", c->name, a->ps == PS_RESOLVING || a->pl ? tr("connecting") : a->retry_at ? tr("trying again") : tr("stopped"));
    } else {
        snprintf(line, sizeof(line), tr("Nothing plays"));
    }
    int vxr, vyr, vwr, vhr;
    vol_rect(a, &vxr, &vyr, &vwr, &vhr);
    wlwin_text(w, vx + 12, y + (STAT_H - LM_FONT_H) / 2, line, 1, lm_theme.text_soft, vxr - vx - 80);
    char vol[24];
    int level = cur_volume(a), top = a->cast ? 100 : 150;
    snprintf(vol, sizeof(vol), cur_muted(a) ? tr("off") : "%d%%", level);
    wlwin_text_small(w, vxr - 8 - (int)(lm_font_text_width(vol) * 0.85), y + (STAT_H - LM_FONT_H) / 2 + 2, vol, 0.85, lm_theme.text_dim, 0);
    wlwin_round_fill(w, vxr, vyr, vwr, vhr, 3, lm_theme.control);
    int fill = vwr * level / top;
    wlwin_round_fill(w, vxr, vyr, fill, vhr, 3, cur_muted(a) ? lm_theme.text_dim : lm_theme.accent);
    if (!a->cast)
        wlwin_fill(w, vxr + vwr * 100 / 150, vyr - 3, 1, vhr + 6, lm_theme.text_dim);     /* where 100 % is */
    wlwin_round_fill(w, vxr + fill - 6, vyr - 4, 12, 14, 6, lm_theme.text_bright);
}

/* ---- the help ---- */

static const char *const HP_WELCOME[] = {
    "# Television and radio",
    N_("This program plays TV channels and radio stations that are free to watch and to listen to on the internet."),
    "",
    N_("- Estonia: ERR's own channels: ETV, ETV2 and ETV+ with their pictures, and the ERR radios (Vikerraadio, Raadio 2, Klassikaraadio, Raadio 4, Raadio Tallinn, the R2 and KlaRa channels)."),
    N_("- World TV: the free TV channels of the whole world, from the iptv-org project's list (github.com/iptv-org/iptv). The list is fetched once and kept for a week; the search finds a channel by its name or its country."),
    N_("- World radio: the stations of radio-browser.info, a database that radio listeners keep. At first the most liked ones; type a name, a genre (jazz, rock, news) or a country and press Enter."),
    N_("- Favourites: the channels you starred."),
    "",
    N_("The programme guide (G, or the list button at the left) shows what is on: ERR's own schedules for ETV, ETV2, ETV+ and the radios Vikerraadio, Raadio 2, Klassikaraadio, Raadio 4 and Raadio Tallinn, and for many TV channels of the world the guides of epgshare01.online. A row of the list shows the programme on the air and how far it is. A radio station without a guide lists there the titles it sends while it plays."),
    "",
    N_("Subtitles: C switches them (off, then each language the channel sends them in; also in Settings). ERR's channels send Estonian ones - the made subtitles of foreign programmes, and the words of its own programmes written as they are spoken - and sometimes Russian ones. Other channels seldom send any."),
    N_("Sound: when a channel has more than one, A (or the channel's menu) takes the next and the status line names the one you hear; each channel keeps its own choice. ERR's ETV has Estonian and No speech (the picture's own sounds, without the words), ETV2 also Russian, ETV+ Russian and Estonian; many channels of the world send two languages in one stream."),
    "",
    N_("Reminders: open a programme to come in the guide and press Remind me (or R). A card tells you 5 minutes before it starts (Settings, the gear at the bottom left: how long before, and the list of your reminders, where x deletes one), also when this window is closed then (a small process without a window waits for it; it ends when no reminder is left). A bell marks the programmes you will be reminded of."),
    "",
    N_("On a TV: an Android TV box or a Chromecast of your home network can show the channel instead of this window. Press Play on (the screen with waves at the left) and choose the TV. It fetches the stream itself; this window stays the remote: the channels, stop, the volume and the mute go to the TV. Subtitles and the choice of the sound's language stay with this computer. Closing the window stops the TV."),
    "",
    N_("Some programmes are not allowed on the internet: ETV then shows a picture that says so for as long as the programme lasts. Some channels of the world lists show only in their own country, and some of their addresses no longer work: the program says what the server answered."),
};
static const char *const HP_KEYS[] = {
    "# Keys",
    N_("|Up, Down|Choose in the list (full screen: the next or the previous channel)"),
    N_("|Enter|Play the channel chosen"),
    N_("|1 .. 9|Play the channel with that number (type two digits quickly for 10 and more)"),
    N_("|Space|Stop / play again"),
    N_("|M|Sound off / on"),
    N_("|+, -|Louder, softer (also the mouse wheel over the picture)"),
    N_("|F, F11, double click|Full screen; Esc leaves it"),
    N_("|S|Star the channel that plays (a favourite), or take the star away"),
    N_("|G|The programme guide of the channel chosen (the mouse wheel scrolls it, a click opens a programme); Esc closes it"),
    N_("|R|In the guide: a reminder for the programme opened (again: no reminder)"),
    N_("|A|Sound: the channel's next one (ERR's ETV2: Estonian, no speech, Russian)"),
    N_("|C|Subtitles: off, then each language the channel sends them in"),
    N_("|L|Hide / show the channel list (also: its tab's button again, or drag its edge - its width too)"),
    N_("|H|Channels that did not play: show them in the world's lists, or hide them again (the eye at the left)"),
    N_("|Ctrl+Up / Down|Favourites: the chosen one moves, into the next group too (or drag it with the mouse)"),
    N_("|Drag a header|A group moves with its channels (Ctrl+Up / Down when its header is chosen)"),
    N_("|Right click|A channel's menu: its favourite group (or a new one); a group's header: rename, move, remove"),
    N_("|/, Ctrl+F|Search the list"),
    N_("|Filters|The words under the search box: favourites, TV / radio, HD, did not play (click; Esc takes them off)"),
    N_("|Ctrl+1 .. 4|Estonia, Favourites, World TV, World radio"),
    N_("|F1|This help"),
    N_("|Ctrl+Q|Quit"),
    "",
    N_("A right click on a row or on the picture opens a menu: favourite, copy the address, the quality, full screen."),
};
static const char *const HP_HOW[] = {
    "# How it works",
    N_("ffmpeg plays every stream: one ffmpeg gives the picture and the sound, the sound goes to the loudspeakers through pw-cat (PipeWire), paplay or aplay, and the picture waits for the sound so that the words and the lips meet."),
    N_("When a TV channel has several qualities, the best one is taken. A right click > Quality: lightest takes the one that needs the least data (for a slow connection)."),
    N_("A stream that breaks off is opened again by itself, a few times."),
    N_("The programme guide: ERR's schedule for its TV channels (today's programmes); for the world's channels a country's whole guide from epgshare01.online, found by the channel's id in the iptv-org list or by its name. Not every channel is in a guide. ERR's radios have their day's schedule (it ends at midnight; the next day comes after it); the world's radio stations have none, but many send the title of what they play."),
    "",
    "# Files",
    N_("- Favourites, the volume and the list shown last: ~/.config/mellagui/tv.conf"),
    N_("- The world lists, the logos and the programme guides: ~/.cache/mellagui/tv/"),
    N_("- The reminders: ~/.config/mellagui/tv-reminders (lead = how many minutes before the start, 5 at first: chosen in Settings)"),
    "",
    "# When nothing plays",
    N_("- ffmpeg must be installed (it plays) and curl (it fetches the lists)."),
    N_("- No sound: pw-cat, paplay or aplay is needed; the picture plays without them."),
    N_("- The message under the channel's name is the server's own answer: 403 or 404 means that the address is no longer served to us."),
};
static const struct wlhelp_page TV_HELP[] = {
    { N_("Welcome"), HP_WELCOME, WLHELP_N(HP_WELCOME) },
    { N_("Keys"), HP_KEYS, WLHELP_N(HP_KEYS) },
    { N_("How it works"), HP_HOW, WLHELP_N(HP_HOW) },
};

static void help_rect(const struct app *a, struct wlcard *c)
{
    c->w = LM_MIN(820, a->win.bw - 16);
    c->h = LM_MIN(520, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static void help_paint(struct app *a)
{
    struct wlcard c;
    help_rect(a, &c);
    wlcard_frame(&a->win, &c, c.w, c.h, tr("Television and radio - help"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    wlhelp_paint(&a->help, &a->win, &c, a->px, a->py, a->has_pointer);
    const char *label[1] = { N_("Close") };
    uint32_t colour[1] = { lm_theme.btn_blue };
    wlcard_buttons(&a->win, &c, label, 1, colour, a->help_hover, a->help_down, lm_theme.on_colour);
}

static void help_open(struct app *a)
{
    a->help_open = true;
    a->help_hover = a->help_down = -1;
    a->search_focus = false;
    wlhelp_open(&a->help);
    a->win.redraw = true;
}

static void help_close(struct app *a)
{
    a->help_open = false;
    a->help.grab = -1;
    wlcard_drag_release(&a->win);
    a->win.redraw = true;
}

/* ---- the Settings card: how long before a programme a reminder tells, the picture's quality ---- */

enum { SET_BEST = -1, SET_LIGHT = -2, SET_HIDE = -3, SET_SHOW = -4, SET_SUB = -10, SET_DEL = -100 };  /* SET_SUB - k: subtitles SET_SUBS[k]; SET_DEL - i: the delete button of reminder i */
static const char *const SET_SUBS[] = { "", "et", "ru", "en" };
#define SET_ROWS 5                                          /* reminders shown at once in the card */
#define SET_ROW_H 28
static const int SET_LEADS[] = { 0, 1, 2, 5, 10, 15, 30, 60 };

static void set_quality(struct app *a, bool high)
{
    if (a->conf.high == high)
        return;
    a->conf.high = high;
    conf_save(a);
    osd(a, high ? tr("Quality: the best") : tr("Quality: the lightest"));
    const struct tv_channel *p = playing(a);
    if (p && a->ps != PS_IDLE && !a->cast && p->kind == TV_TV && is_m3u8(p->url))
        start_stream(a);
}

static void set_lead(struct app *a, int min)
{
    min = LM_CLAMP(min, 0, 120);
    if (a->rem.lead == min)
        return;
    a->rem.lead = min;
    tvremind_save(&a->rem);
    if (min)
        osd(a, tr("Reminders: %d min before a programme starts"), min);
    else
        osd(a, tr("Reminders: when a programme starts"));
    a->win.redraw = true;
}

static void set_rect(const struct app *a, struct wlcard *c)
{
    int rows = LM_MIN(a->rem.n, SET_ROWS);
    c->w = LM_MIN(640, a->win.bw - 16);
    c->h = LM_MIN((a->win.bw < 600 ? 330 : 290) + 144 + (rows ? rows * SET_ROW_H + 6 : 0), a->win.bh - 16);   /* (a narrow window: the minutes take two lines) */
    wlcard_center(&a->win, c);
}

/* the reminders by their start: idx[] gets indexes of a->rem.v; returns how many */
static int set_order(const struct app *a, int *idx, int max)
{
    int n = 0;
    for (int i = 0; i < a->rem.n && n < max; i++) {
        int k = n++;
        while (k > 0 && a->rem.v[idx[k - 1]].start > a->rem.v[i].start) {
            idx[k] = idx[k - 1];
            k--;
        }
        idx[k] = i;
    }
    return n;
}

/* "Today 20:00", "Tomorrow 06:30", "Sat 12.12. 21:00" */
static void set_when(int64_t t, char *out, size_t n)
{
    time_t tt = (time_t)t, now = time(NULL), tom = now + 86400;
    struct tm tm, tn, tt2;
    localtime_r(&tt, &tm);
    localtime_r(&now, &tn);
    localtime_r(&tom, &tt2);
    char hm[8];
    strftime(hm, sizeof(hm), "%H:%M", &tm);
    if (tm.tm_year == tn.tm_year && tm.tm_yday == tn.tm_yday)
        snprintf(out, n, tr("Today %s"), hm);
    else if (tm.tm_year == tt2.tm_year && tm.tm_yday == tt2.tm_yday)
        snprintf(out, n, tr("Tomorrow %s"), hm);
    else {
        char d[24];
        strftime(d, sizeof(d), "%a %d.%m.", &tm);
        snprintf(out, n, "%s %s", d, hm);
    }
}

/* the list of reminders with a delete button each (y: its top; returns the y after it) */
static int set_reminders(struct app *a, int x, int y, int tw)
{
    struct wlwin *w = &a->win;
    static int idx[512];
    int n = set_order(a, idx, (int)LM_ARRAY_LEN(idx));
    int rows = LM_MIN(n, SET_ROWS);
    a->set_top = LM_CLAMP(a->set_top, 0, LM_MAX(0, n - rows));
    a->set_list.x = x;
    a->set_list.y = y;
    a->set_list.w = tw;
    a->set_list.h = rows * SET_ROW_H;
    int64_t now = (int64_t)time(NULL);
    int sbw = n > rows ? 8 : 0;                             /* a scroll bar when they are more than shown */
    for (int r = 0; r < rows; r++) {
        int i = idx[a->set_top + r], ry = y + r * SET_ROW_H;
        const struct tv_reminder *m = &a->rem.v[i];
        bool on = m->start <= now, told = m->fired;
        wlwin_round_fill(w, x, ry + 1, tw - sbw - (sbw ? 4 : 0), SET_ROW_H - 2, 6, lm_mix_rgb(lm_theme.background, lm_theme.text, r % 2 ? 0.05 : 0.09));
        char when[48], what[300];
        set_when(m->start, when, sizeof(when));
        uint32_t ink = told ? lm_theme.text_dim : lm_theme.text;
        int ty = ry + (SET_ROW_H - LM_FONT_H) / 2;
        wlwin_text_small(w, x + 10, ty, when, 0.85, told ? lm_theme.text_dim : lm_theme.text_bright, 128);
        wlwin_text_small(w, x + 146, ty, m->chan, 0.85, ink, 120);
        snprintf(what, sizeof(what), "%s%s", m->title, told && on ? tr("  (on now)") : told ? "  (told)" : on ? tr("  (on now)") : "");
        int bx = x + tw - sbw - (sbw ? 4 : 0) - 30;
        wlwin_text_small(w, x + 274, ty, what, 0.85, ink, bx - (x + 274) - 6);
        if (a->set_nhit < (int)LM_ARRAY_LEN(a->set_hit)) {  /* the delete button: a round x */
            bool over = a->set_over == a->set_nhit;
            int bs = 22, by = ry + (SET_ROW_H - bs) / 2;
            wlwin_round_fill(w, bx, by, bs, bs, bs / 2, over ? lm_theme.btn_red : lm_mix_rgb(lm_theme.background, lm_theme.text, 0.18));
            uint32_t xc = over ? 0xffffff : lm_theme.text;
            for (int k = -4; k <= 4; k++) {
                wlwin_fill(w, bx + bs / 2 + k - 1, by + bs / 2 + k - 1, 2, 2, xc);
                wlwin_fill(w, bx + bs / 2 + k - 1, by + bs / 2 - k - 1, 2, 2, xc);
            }
            a->set_hit[a->set_nhit].x = bx;
            a->set_hit[a->set_nhit].y = by;
            a->set_hit[a->set_nhit].w = bs;
            a->set_hit[a->set_nhit].h = bs;
            a->set_hit[a->set_nhit].v = SET_DEL - i;
            a->set_nhit++;
        }
    }
    if (sbw) {
        int th = rows * SET_ROW_H, kh = LM_MAX(16, th * rows / n), ky = y + (th - kh) * a->set_top / LM_MAX(1, n - rows);
        wlwin_round_fill(w, x + tw - sbw, y, sbw, th, sbw / 2, lm_mix_rgb(lm_theme.background, lm_theme.text, 0.08));
        wlwin_round_fill(w, x + tw - sbw, ky, sbw, kh, sbw / 2, lm_mix_rgb(lm_theme.background, lm_theme.text, 0.35));
    }
    return y + rows * SET_ROW_H + 6;
}

/* a row of pill choices (kept for the pointer), on more lines when they do not fit before x1; *y = the last line's */
static void set_pills(struct app *a, int x, int *y, int x1, const char *const *label, const int *val, int n, int on)
{
    struct wlwin *w = &a->win;
    int x0 = x;
    for (int i = 0; i < n && a->set_nhit < (int)LM_ARRAY_LEN(a->set_hit); i++) {
        int bw = small_w(tr(label[i]), 0.85) + 26, bh = 28;
        if (x > x0 && x + bw > x1) {
            x = x0;
            *y += bh + 6;
        }
        bool lit = val[i] == on, over = a->set_over == a->set_nhit;
        uint32_t bg = lit ? lm_theme.accent : over ? lm_mix_rgb(lm_theme.background, lm_theme.text, 0.22) : lm_mix_rgb(lm_theme.background, lm_theme.text, 0.12);
        wlwin_round_fill(w, x, *y, bw, bh, bh / 2, bg);
        wlwin_text_small(w, x + 13, *y + (bh - LM_FONT_H) / 2, tr(label[i]), 0.85, lit ? lm_theme.on_colour : lm_theme.text, 0);
        a->set_hit[a->set_nhit].x = x;
        a->set_hit[a->set_nhit].y = *y;
        a->set_hit[a->set_nhit].w = bw;
        a->set_hit[a->set_nhit].h = bh;
        a->set_hit[a->set_nhit].v = val[i];
        a->set_nhit++;
        x += bw + 6;
    }
}

static void set_paint(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    set_rect(a, &c);
    wlcard_frame(w, &c, c.w, c.h, tr("Television and radio - settings"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    a->set_nhit = 0;
    int x = c.x + WLCARD_PAD + 4, y = c.y + WLCARD_TITLE_H + 12, tw = c.w - 2 * WLCARD_PAD - 8;
    wlwin_text_bold(w, x, y, tr("Reminders"), 1, lm_theme.text_bright, tw);
    y += 22;
    wlwin_text_small(w, x, y, tr("A card tells you this long before a programme you chose starts:"), 0.85, lm_theme.text_dim, tw);
    y += 22;
    const char *lab[LM_ARRAY_LEN(SET_LEADS) + 1];
    int val[LM_ARRAY_LEN(SET_LEADS) + 1], n = 0;
    char own[24] = "";
    bool listed = false;
    for (size_t i = 0; i < LM_ARRAY_LEN(SET_LEADS); i++)
        listed |= SET_LEADS[i] == a->rem.lead;
    static char words[LM_ARRAY_LEN(SET_LEADS)][16];
    for (size_t i = 0; i < LM_ARRAY_LEN(SET_LEADS); i++) {
        if (!listed && i > 0 && SET_LEADS[i - 1] < a->rem.lead && a->rem.lead < SET_LEADS[i]) {
            snprintf(own, sizeof(own), "%d min", a->rem.lead);  /* (another one, written in the file by hand) */
            lab[n] = own;
            val[n++] = a->rem.lead;
        }
        if (SET_LEADS[i])
            snprintf(words[i], sizeof(words[i]), "%d min", SET_LEADS[i]);
        else
            snprintf(words[i], sizeof(words[i]), tr("At the start"));
        lab[n] = words[i];
        val[n++] = SET_LEADS[i];
    }
    if (!listed && a->rem.lead > SET_LEADS[LM_ARRAY_LEN(SET_LEADS) - 1]) {
        snprintf(own, sizeof(own), "%d min", a->rem.lead);
        lab[n] = own;
        val[n++] = a->rem.lead;
    }
    set_pills(a, x, &y, x + tw, lab, val, n, a->rem.lead);
    y += 36;
    char line[160];
    if (a->rem.n)
        snprintf(line, sizeof(line), tr("Your reminders (%d; x deletes one). A new one: in the programme guide (G), open a programme, then Remind me."), a->rem.n);
    else
        snprintf(line, sizeof(line), tr("No reminder waits. Set one in the programme guide (G): open a programme, then Remind me."));
    wlwin_text_small(w, x, y, line, 0.8, lm_theme.text_dim, tw);
    y += 22;
    if (a->rem.n)
        y = set_reminders(a, x, y, tw);
    y += 8;
    wlwin_text_bold(w, x, y, tr("Picture quality"), 1, lm_theme.text_bright, tw);
    y += 22;
    wlwin_text_small(w, x, y, tr("Of the channels that offer several (ERR's and many others):"), 0.85, lm_theme.text_dim, tw);
    y += 22;
    static const char *const qlab[2] = { N_("The best"), N_("The lightest") };
    static const int qval[2] = { SET_BEST, SET_LIGHT };
    set_pills(a, x, &y, x + tw, qlab, qval, 2, a->conf.high ? SET_BEST : SET_LIGHT);
    y += 40;
    wlwin_text_bold(w, x, y, tr("Subtitles"), 1, lm_theme.text_bright, tw);
    y += 22;
    wlwin_text_small(w, x, y, tr("When the channel sends them (ERR's: Estonian, sometimes Russian). C switches them while you watch."), 0.85, lm_theme.text_dim,
                     tw);
    y += 22;
    static const char *const slab[4] = { N_("Off"), N_("Estonian"), N_("Russian"), N_("English") };
    static const int sval[4] = { SET_SUB - 0, SET_SUB - 1, SET_SUB - 2, SET_SUB - 3 };
    int son = SET_SUB - 0;
    for (int k = 1; k < 4; k++)
        if (!strcmp(a->conf.subs, SET_SUBS[k]))
            son = SET_SUB - k;
    set_pills(a, x, &y, x + tw, slab, sval, 4, son);
    y += 40;
    wlwin_text_bold(w, x, y, tr("Channels that did not play"), 1, lm_theme.text_bright, tw);
    y += 22;
    int nb = tvbroken_count(&a->broken, (int64_t)time(NULL));
    snprintf(line, sizeof(line), tr("In the world's lists, for %d days (%d now). Favourites stay."), TVBROKEN_DAYS, nb);
    wlwin_text_small(w, x, y, line, 0.85, lm_theme.text_dim, tw);
    y += 22;
    static const char *const blab[2] = { N_("Hide them"), N_("Show them") };
    static const int bval[2] = { SET_HIDE, SET_SHOW };
    set_pills(a, x, &y, x + tw, blab, bval, 2, a->conf.show_broken ? SET_SHOW : SET_HIDE);
    const char *label[1] = { N_("Close") };
    uint32_t colour[1] = { lm_theme.btn_blue };
    wlcard_buttons(w, &c, label, 1, colour, a->set_hover, a->set_down, lm_theme.on_colour);
}

static void set_open(struct app *a)
{
    if (a->help_open)
        return;
    a->set_open = true;
    a->set_hover = a->set_down = a->set_over = -1;
    a->set_top = 0;
    a->search_focus = false;
    a->win.redraw = true;
}

static void set_close(struct app *a)
{
    a->set_open = false;
    wlcard_drag_release(&a->win);
    a->win.redraw = true;
}

static int set_hit_at(const struct app *a, double px, double py)
{
    for (int i = 0; i < a->set_nhit; i++)
        if (px >= a->set_hit[i].x && px < a->set_hit[i].x + a->set_hit[i].w && py >= a->set_hit[i].y && py < a->set_hit[i].y + a->set_hit[i].h)
            return i;
    return -1;
}

static void set_show_broken(struct app *a, bool show)
{
    if (a->conf.show_broken == show)
        return;
    a->conf.show_broken = show;
    conf_save(a);
    char keep[1100] = "";                                   /* the chosen row stays chosen */
    if (row_ch(a, a->sel))
        snprintf(keep, sizeof(keep), "%s", row_ch(a, a->sel)->url);
    refilter(a);
    for (int k = 0; keep[0] && k < a->nvis; k++)
        if (row_ch(a, k) && !strcmp(row_ch(a, k)->url, keep)) {
            a->sel = k;
            break;
        }
    show_sel(a);
}

/* the rail's eye (H): the channels that did not play are shown in the world's lists, or hidden again */
static void toggle_hidden(struct app *a)
{
    int nb = tvbroken_count(&a->broken, (int64_t)time(NULL));
    if (!nb && !a->conf.show_broken) {
        osd(a, tr("No channel is hidden"));
        return;
    }
    set_show_broken(a, !a->conf.show_broken);
    if (a->conf.show_broken)
        osd(a, tr("Channels that did not play are shown (%d)"), nb);
    else
        osd(a, tr("Channels that did not play are hidden (%d)"), nb);
}

static void set_choose(struct app *a, int v)
{
    if (v <= SET_SUB && v > SET_SUB - 4) {                  /* the subtitles' language */
        set_subs(a, SET_SUBS[SET_SUB - v]);
    } else if (v <= SET_DEL) {                              /* a reminder deleted */
        int i = SET_DEL - v;
        if (i < a->rem.n) {
            osd(a, tr("No reminder for %s"), a->rem.v[i].title);
            tvremind_remove(&a->rem, i);
            tvremind_save(&a->rem);
            a->set_over = -1;
        }
    } else if (v == SET_BEST || v == SET_LIGHT)
        set_quality(a, v == SET_BEST);
    else if (v == SET_HIDE || v == SET_SHOW)
        set_show_broken(a, v == SET_SHOW);
    else
        set_lead(a, v);
    a->win.redraw = true;
}

static void set_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    set_rect(a, &c);
    a->win.redraw = true;
    if (op == LM_WL_POINTER_EVT_AXIS) {                     /* the wheel scrolls the reminders */
        if (args[1].u == 0 && a->px >= a->set_list.x && a->px < a->set_list.x + a->set_list.w && a->py >= a->set_list.y &&
            a->py < a->set_list.y + a->set_list.h) {
            a->set_top += lm_fixed_to_double(args[2].f) > 0 ? 1 : -1;
            a->set_over = -1;
        }
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON) {
        if (wlcard_drag_motion(&a->win, &c, a->px, a->py))
            return;
        a->set_hover = wlcard_button_at(&c, 1, (int)a->px, (int)a->py);
        a->set_over = set_hit_at(a, a->px, a->py);
        return;
    }
    if (args[3].u != 1)
        wlrail_release(&a->ran);
    if (args[2].u != 272)
        return;
    int k = wlcard_button_at(&c, 1, (int)a->px, (int)a->py);
    if (args[3].u == 1) {
        int h = set_hit_at(a, a->px, a->py);
        if (k >= 0)
            a->set_down = k;
        else if (h >= 0)
            set_choose(a, a->set_hit[h].v);
        else if (!wlcard_drag_press(&a->win, &c, a->px, a->py) && !wlcard_has(&c, (int)a->px, (int)a->py))
            set_close(a);
        return;
    }
    wlcard_drag_release(&a->win);
    if (a->set_down >= 0 && a->set_down == k)
        set_close(a);
    a->set_down = -1;
}

/* Esc / Enter close; Left / Right the reminders' time, Up / Down the quality */
static void set_key(struct app *a, uint32_t ks)
{
    if (ks == LM_KS_Escape || ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
        set_close(a);
    } else if (ks == LM_KS_Left || ks == LM_KS_Right) {
        int n = (int)LM_ARRAY_LEN(SET_LEADS), i;
        if (ks == LM_KS_Right) {
            for (i = 0; i < n && SET_LEADS[i] <= a->rem.lead; i++)
                ;
            set_lead(a, i < n ? SET_LEADS[i] : a->rem.lead);
        } else {
            for (i = n - 1; i >= 0 && SET_LEADS[i] >= a->rem.lead; i--)
                ;
            set_lead(a, i >= 0 ? SET_LEADS[i] : a->rem.lead);
        }
    } else if (ks == LM_KS_Up || ks == LM_KS_Down) {
        set_quality(a, ks == LM_KS_Up);
    }
    a->win.redraw = true;
}

/* ---- the dump for the tests ---- */

static void dump_word(FILE *f, const char *key, const char *s)
{
    fprintf(f, " %s=", key);
    for (; *s; s++)
        fputc(*s == ' ' ? '_' : *s == '\n' ? '_' : *s, f);
}

static void write_dump(struct app *a)
{
    if (!g_dump)
        return;
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%.*s.new", PATH_MAX - 8, g_dump);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    const struct tv_channel *c = playing(a);
    static const char *const st[] = { "connecting", "playing", "ended", "failed" };
    fprintf(f, "state tab=%d n=%d vis=%d sel=%d top=%d fav=%d ps=%d stream=%s frames=%u audio=%.2f full=%d volume=%d muted=%d help=%d search=%d retries=%d",
            a->tab, a->list[a->tab].n, a->nvis, a->sel, a->top, a->list[TAB_FAV].n, a->ps, a->pl ? st[tvplay_state(a->pl)] : "none", a->pl ? tvplay_frames(a->pl) : 0,
            a->pl ? tvplay_audio_seconds(a->pl) : 0.0, a->fullscreen, a->conf.volume, a->muted, a->help_open, a->search_focus, a->retries);
    dump_word(f, "name", c ? c->name : "");
    dump_word(f, "query", a->query[a->tab]);
    fputc('\n', f);
    {
        char ls[80] = "";
        for (int i = 0; i < a->nsnd; i++)
            snprintf(ls + strlen(ls), sizeof(ls) - strlen(ls), "%s%s", i ? "," : "", a->snd[i].lang[0] ? a->snd[i].lang : "-");
        const struct tv_channel *pc = playing(a);
        fprintf(f, "sound n=%d cur=%d langs=%s hls=%d stream=%d pref=%s\n", a->nsnd, a->snd_cur, ls[0] ? ls : "-", a->snd_hls, a->snd_stream,
                pc && tvconf_sound(&a->conf, pc->url)[0] ? tvconf_sound(&a->conf, pc->url) : "-");
    }
    fprintf(f, "broken n=%d hidden=%d show=%d hit=%d,%d,%d,%d\n", tvbroken_count(&a->broken, (int64_t)time(NULL)), a->nhidden, a->conf.show_broken,
            a->hidden_hit.x, a->hidden_hit.y, a->hidden_hit.w, a->hidden_hit.h);
    if (a->pl) {
        const struct tvplay_info *in = tvplay_info(a->pl);
        fprintf(f, "info video=%d audio=%d w=%d h=%d", in->has_video, in->has_audio, in->src_w, in->src_h);
        dump_word(f, "vcodec", in->vcodec);
        dump_word(f, "acodec", in->acodec);
        dump_word(f, "title", a->icy_title[0] ? a->icy_title : in->title);
        fputc('\n', f);
    }
    if (a->perr[0]) {
        fprintf(f, "error");
        dump_word(f, "text", a->perr);
        fputc('\n', f);
    }
    int vx, vy, vw, vh;
    view_rect(a, &vx, &vy, &vw, &vh);
    fprintf(f, "view %d %d %d %d\n", vx, vy, vw, vh);
    int sx, sy, sw, sh;
    search_rect(a, &sx, &sy, &sw, &sh);
    fprintf(f, "searchbox %d %d %d %d\n", sx, sy, sw, sh);
    struct wlrail L;
    rails(a, &L);
    int ry[WLRAIL_MAX];
    wlrail_layout(&L, ry);
    for (int i = 0; i < L.n; i++)
        if (ry[i] >= 0)
            fprintf(f, "rail %d %d %d %d %d\n", i, L.x + (WLRAIL_W - WLRAIL_D) / 2, ry[i], WLRAIL_D, WLRAIL_D);
    for (int k = a->top; k < a->nvis && k < a->top + rows_visible(a); k++) {
        int x, y, rw, rh;
        if (a->conf.panel_hidden)
            break;
        row_rect(a, k, &x, &y, &rw, &rh);
        if (a->vis[k] < 0) {
            fprintf(f, "head %d %d %d %d %d open=%d", k, x, y, rw, rh, a->query[a->tab][0] || a->filter[a->tab] || group_closed_at(a, row_head(a, k)) < 0);
            dump_word(f, "name", row_head(a, k)[0] ? row_head(a, k) : tr("Other"));
            fputc('\n', f);
            continue;
        }
        const struct tv_channel *ch = &a->list[a->tab].v[a->vis[k]];
        fprintf(f, "row %d %d %d %d %d star=%d,%d fav=%d", k, x, y, rw, rh, x + rw - 19, y + 22, is_fav(a, ch->url));
        dump_word(f, "name", ch->name);
        struct tvlogo_pic pic;
        fprintf(f, " logo=%d", tvlogo_get(a->logos, ch->logo, (ROW_TILE_W - 6) * wlwin_scale(&a->win), (ROW_TILE_H - 6) * wlwin_scale(&a->win), now_ms(), &pic));
        const struct tv_prog *pr = on_air(a, ch, false);
        dump_word(f, "now", pr ? pr->title : "");
        fprintf(f, " broken=%d\n", tvbroken_when(&a->broken, ch->url, (int64_t)time(NULL)) != 0);
    }
    {
        const struct tv_channel *gc = guide_channel(a);
        enum tvepg_state es = TVEPG_NONE;
        const struct tv_sched *sc = gc ? tvepg_get(a->epg, gc, (int64_t)time(NULL), false, &es) : NULL;
        int cur = tvepg_now(sc, (int64_t)time(NULL));
        fprintf(f, "guide open=%d state=%d n=%d top=%d pick=%d played=%d sb=%d,%d,%d,%d,%d", a->guide, (int)es, sc ? sc->n : 0, a->guide_top, a->guide_pick,
                a->icy_n, a->guide_sb.x, a->guide_sb.y, a->guide_sb.w, a->guide_sb.h, a->guide_sb.n ? a->guide_sb.vis : 0);
        dump_word(f, "channel", gc ? gc->name : "");
        dump_word(f, "now", cur >= 0 ? sc->v[cur].title : "");
        fputc('\n', f);
        for (int i = 0; a->guide && i < a->guide_nhit; i++)
            fprintf(f, "gprog %d %d %d %d\n", a->guide_hit[i].i, a->guide_hit[i].y, a->guide_hit[i].h,
                    sc && gc && a->guide_hit[i].i < sc->n && tvremind_find(&a->rem, gc->url, sc->v[a->guide_hit[i].i].start) >= 0);
        if (a->guide && a->guide_bell.i >= 0)
            fprintf(f, "gbell %d %d %d %d %d\n", a->guide_bell.x, a->guide_bell.y, a->guide_bell.w, a->guide_bell.h, a->guide_bell.i);
        fprintf(f, "reminders n=%d pending=%d lead=%d\n", a->rem.n, (int)tvremind_pending(&a->rem, (int64_t)time(NULL)), a->rem.lead);
    }
    if (a->help_open) {
        struct wlcard hc;
        help_rect(a, &hc);
        wlhelp_dump(&a->help, f, &hc);
    }
    for (int i = 0; !a->conf.panel_hidden && i < a->nchip; i++) {
        fprintf(f, "chip %d %d %d %d %d on=%d", i, a->chip[i].x, a->chip[i].y, a->chip[i].w, a->chip[i].h, (a->filter[a->tab] >> a->chip[i].bit) & 1);
        dump_word(f, "name", FILTER_NAME[a->chip[i].bit]);
        fputc('\n', f);
    }
    fprintf(f, "side w=%d hidden=%d naming=%d\n", list_w(a), a->conf.panel_hidden, a->naming);
    if (a->naming) {                                        /* the name card: its field, Cancel and the main button */
        struct wlcard nc;
        name_rect(a, &nc);
        int x, y, nw, nh;
        name_field_rect(&nc, &x, &y, &nw, &nh);
        fprintf(f, "namecard field=%d,%d,%d,%d", x, y, nw, nh);
        for (int k = 0; k < 2; k++) {
            wlcard_button_rect(&nc, k, 2, &x, &y, &nw, &nh);
            fprintf(f, " %s=%d,%d", k ? "ok" : "cancel", x + nw / 2, y + nh / 2);
        }
        fprintf(f, " error=%d", a->name_error != NULL);
        dump_word(f, "text", a->gname);
        fputc('\n', f);
    }
    if (a->cast) {
        fprintf(f, "cast state=%d volume=%d muted=%d", (int)tvcast_state(a->cast), tvcast_volume(a->cast), tvcast_muted(a->cast));
        dump_word(f, "name", tvcast_device(a->cast)->name);
        fputc('\n', f);
    }
    fprintf(f, "settings open=%d lead=%d high=%d\n", a->set_open, a->rem.lead, a->conf.high);
    {
        int st, sc, ss;
        tvsubs_stats(a->subs, &st, &sc, &ss);
        char langs[8][8], ls[80] = "";
        int nl = sub_langs(a, langs, 8);
        for (int i = 0; i < nl; i++)
            snprintf(ls + strlen(ls), sizeof(ls) - strlen(ls), "%s%s", i ? "," : "", langs[i]);
        fprintf(f, "subs lang=%s langs=%s tracks=%d cues=%d segs=%d pos=%.2f norights=%d", a->conf.subs[0] ? a->conf.subs : "off", ls[0] ? ls : "-",
                st, sc, ss, a->pl ? tvplay_position(a->pl) : 0.0, a->no_web_rights);
        dump_word(f, "on", a->subs_shown);
        fputc('\n', f);
    }
    for (int i = 0; a->set_open && i < a->set_nhit; i++)
        fprintf(f, "spill %d %d %d %d %d\n", a->set_hit[i].x, a->set_hit[i].y, a->set_hit[i].w, a->set_hit[i].h, a->set_hit[i].v);
    if (fclose(f) == 0)
        rename(tmp, g_dump);
}

static uint64_t fnv(uint64_t h, const void *p, size_t n)
{
    for (size_t i = 0; i < n; i++)
        h = (h ^ ((const uint8_t *)p)[i]) * 1099511628211ull;
    return h;
}

/* Everything the rail and the list show. */
static uint64_t side_signature(const struct app *a)
{
    const struct tv_channel *p = playing(a);
    int v[] = { a->win.bw, a->win.bh, a->win.pw, a->win.ph, a->tab, a->top, a->sel, a->row_hover, a->star_hover, a->search_focus, a->nvis, a->list[a->tab].n,
                (int)a->fav_gen, a->ps != PS_IDLE || a->retry_at, a->muted, a->sb_hot, a->sb_grab >= 0, a->hover, (int)a->look_gen, a->ran.down,
                (int)wltext_cursor(a->query[a->tab]), searching_online(a), a->wtv.pid != 0, (int)lm_theme.background, (int)lm_theme.bar,
                (int)tvlogo_gen(a->logos), (int)tvepg_gen(a->epg), (int)(time(NULL) / 60),
                list_w(a), a->split_hot || a->split_grab, a->fdrag, a->fdrag >= 0 && a->fdrag_moved,
                (int)a->filter[a->tab], a->chip_hot, a->cast != NULL, cur_muted(a), a->menu_kind == MK_CAST };
    uint64_t h = fnv(1469598103934665603ull, v, sizeof(v));
    h = fnv(h, a->ran.d, sizeof(a->ran.d));
    h = fnv(h, a->query[a->tab], strlen(a->query[a->tab]) + 1);
    h = fnv(h, a->lmsg[a->tab], strlen(a->lmsg[a->tab]) + 1);
    return p ? fnv(h, p->url, strlen(p->url)) : h;
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    clamp_top(a);
    paint_view(a);
    if (!a->fullscreen) {
        int sw = (WLRAIL_W + list_w(a)) * wlwin_scale(w);
        sw = LM_MIN(sw, w->pw);
        uint64_t sig = side_signature(a);
        size_t need = (size_t)sw * (size_t)w->ph;
        if (sig == a->side_sig && a->side_px && a->side_cap == need) {
            for (int y = 0; y < w->ph; y++)
                memcpy(w->pixels + (size_t)y * (size_t)w->pw, a->side_px + (size_t)y * (size_t)sw, (size_t)sw * 4);
        } else {
            paint_list(a);
            wlwin_fill(w, 0, 0, WLRAIL_W, w->bh, lm_theme.bar);
            struct wlrail L;
            rails(a, &L);
            if (a->split_hot || a->split_grab)              /* the edge that is dragged */
                wlwin_fill(w, WLRAIL_W + list_w(a) - (list_w(a) ? 3 : 2), 0, list_w(a) ? 3 : 2, w->bh, lm_theme.accent);
            wlrail_paint(w, &L, &a->ran, a->hover, now_ms(), lm_theme.bar, lm_theme.bar, lm_theme.accent, lm_theme.text);
            if (a->side_cap != need) {
                free(a->side_px);
                a->side_px = malloc(need * 4);
                a->side_cap = a->side_px ? need : 0;
            }
            if (a->side_px) {
                for (int y = 0; y < w->ph; y++)
                    memcpy(a->side_px + (size_t)y * (size_t)sw, w->pixels + (size_t)y * (size_t)w->pw, (size_t)sw * 4);
                a->side_sig = sig;
            }
        }
        paint_status(a);
    }
    if (a->help_open)
        help_paint(a);
    else if (a->set_open)
        set_paint(a);
    else if (a->naming)
        name_paint(a);
    write_dump(a);
}

/* ================================================================ input ================================================================ */

static void menu_target(struct app *a, const struct tv_channel *c)
{
    tvlist_free(&a->menu_copy);
    if (c)
        tvlist_copy_one(&a->menu_copy, c);
    a->menu_ch = a->menu_copy.n ? &a->menu_copy.v[0] : NULL;
}

static void open_menu(struct app *a, const struct tv_channel *c)
{
    menu_target(a, c);
    a->menu_kind = MK_CHANNEL;
    char m[700];
    bool fav = c && is_fav(a, c->url);
    const struct tv_channel *p = playing(a);
    bool this_plays = c && p && !strcmp(p->url, c->url) && (a->ps != PS_IDLE || a->retry_at);
    char snd[120], buf[64];
    snprintf(snd, sizeof(snd), "%s", tr("Sound: the channel's own"));
    if (a->nsnd > 1 && a->snd_cur >= 0 && a->snd_cur < a->nsnd)
        snprintf(snd, sizeof(snd), tr("Sound: %s (click: next of %d)"), sound_name(&a->snd[a->snd_cur], a->snd_cur, buf, sizeof(buf)), a->nsnd);
    int fi = c ? tvlist_find_url(&a->list[TAB_FAV], c->url) : -1;
    char grp[80];
    snprintf(grp, sizeof(grp), tr("Favourite group: %s..."), fi >= 0 && a->list[TAB_FAV].v[fi].folder[0] ? a->list[TAB_FAV].v[fi].folder : tr("none"));
    size_t o = (size_t)snprintf(m, sizeof(m), "%s%s\n%s%s\n%s%s", c ? "" : "~", this_plays ? tr("Stop") : tr("Play"), c ? "" : "~",
                                fav ? tr("Remove from the favourites") : tr("Add to the favourites"), c ? "" : "~", grp);
    snprintf(m + o, sizeof(m) - o, tr("\n%sCopy the address\nQuality: %s\n%s%s\nSubtitles: %s (click: next)\n%s\nSettings..."), c ? "" : "~",
             a->conf.high ? tr("best (click: lightest)") : tr("lightest (click: best)"), a->nsnd > 1 ? "" : "~", snd, a->conf.subs[0] ? lang_name(a->conf.subs) : tr("off"),
             a->fullscreen ? tr("Leave full screen") : tr("Full screen"));
    wlwin_menu(&a->win, m);
}

static void menu_event(struct wlwin *w, int index)
{
    struct app *a = w->data;
    int kind = a->menu_kind;
    a->menu_kind = MK_CHANNEL;
    w->redraw = true;
    if (kind == MK_SOUND) {                                 /* (entry 0 is the title) */
        if (index >= 1)
            set_sound(a, index - 1);
        return;
    }
    if (kind == MK_CAST) {                                  /* (entry 0 is the title, 1 this computer, then the TVs, then the search) */
        if (index == 1)
            cast_choose(a, NULL);
        else if (index >= 2 && index - 2 < a->nmenu_dev)
            cast_choose(a, &a->menu_dev[index - 2]);
        else if (index == a->nmenu_dev + 2)
            cast_search(a);
        return;
    }
    if (kind == MK_FIELD) {
        if (a->naming) {
            wltext_menu_do(&a->clip, a->gname, sizeof(a->gname), index);
            a->name_error = NULL;
        }
        return;
    }
    if (kind == MK_GROUP) {                                 /* (entry 0 is the title, 1 none, then the groups, then a new one) */
        if (index == 1)
            set_group(a, a->menu_ch, "");
        else if (index >= 2 && index - 2 < a->menu_ngroups)
            set_group(a, a->menu_ch, a->menu_groups[index - 2]);
        else if (index == a->menu_ngroups + 2 && a->menu_ch)
            name_group(a, NAME_NEW, a->menu_ch, "");
        return;
    }
    if (kind == MK_HEAD) {
        struct tv_list *l = &a->list[TAB_FAV];
        if (index == 1)
            name_group(a, NAME_RENAME, NULL, a->gfrom);
        else if (index >= 2 && index <= 4) {
            if (index == 4) {
                group_set_closed(a, a->gfrom, false);
                tvlist_group_rename(l, a->gfrom, "");
            } else
                tvlist_group_move(l, a->gfrom, index == 2 ? -1 : 1);
            a->fav_gen++;
            conf_save(a);
            if (a->tab == TAB_FAV)
                refilter(a);
        }
        return;
    }
    if (kind == MK_SUBS) {
        if (index == 1)
            set_subs(a, "");
        else if (index >= 2 && index - 2 < a->menu_nlangs)
            set_subs(a, a->menu_langs[index - 2]);
        return;
    }
    const struct tv_channel *c = a->menu_ch;
    const struct tv_channel *p = playing(a);
    switch (index) {
    case M_PLAY:
        if (c && p && !strcmp(p->url, c->url) && (a->ps != PS_IDLE || a->retry_at))
            stop_or_play(a);
        else
            play(a, c);
        break;
    case M_FAV: toggle_fav(a, c); break;
    case M_GROUP: group_menu(a); break;
    case M_COPY:
        if (c) {
            wlclip_copy(&a->clip, c->url);
            osd(a, tr("The address is on the clipboard"));
        }
        break;
    case M_QUALITY: set_quality(a, !a->conf.high); break;
    case M_SOUND: cycle_sound(a); break;
    case M_SUBS: cycle_subs(a); break;
    case M_FULL: set_fullscreen(a, !a->fullscreen); break;
    case M_SET: set_open(a); break;
    default: break;
    }
    w->redraw = true;
}

static void press_rail(struct app *a, int i)
{
    switch (i) {
    case RB_EE: case RB_FAV: case RB_WTV: case RB_WRADIO:
        if (i == a->tab || a->conf.panel_hidden)            /* the list shown: its own button hides it, and brings it back */
            toggle_panel(a);
        set_tab(a, i);
        break;
    case RB_HIDDEN: toggle_hidden(a); break;
    case RB_STOP: stop_or_play(a); break;
    case RB_MUTE: toggle_mute(a); break;
    case RB_FULL: set_fullscreen(a, true); break;
    case RB_GUIDE: toggle_guide(a); break;
    case RB_SOUND: sound_menu(a); break;
    case RB_SUBS: subs_menu(a); break;
    case RB_SET: set_open(a); break;
    case RB_HELP: help_open(a); break;
    case RB_CAST:
        if (a->ncast_dev || a->cast)
            cast_menu(a);
        else
            cast_search(a);
        break;
    default: break;
    }
}

static int row_at(const struct app *a, double px, double py, bool *on_star);

/* the list's right edge, that the pointer drags (hidden: the rail's right edge) */
static bool on_split(const struct app *a, double px)
{
    double e = WLRAIL_W + list_w(a);
    return !a->fullscreen && px >= e - (a->conf.panel_hidden ? 3 : 1) && px < e + 6;
}

/* The pointer moved (or the list scrolled under it) while it holds a favourite: past 6 px it is dragged, to the row under the pointer. */
static void fav_drag_to(struct app *a)
{
    if (!a->fdrag_moved && fabs(a->py - a->fdrag_y0) < 6)
        return;
    a->fdrag_moved = true;
    int x, y, rw, rh, to;
    row_rect(a, a->top, &x, &y, &rw, &rh);
    if (a->py < y)
        to = a->top;
    else {
        to = a->top + (int)((a->py - y) / ROW_H);
        to = LM_MIN(to, LM_MIN(a->nvis - 1, a->top + rows_visible(a) - 1));
    }
    if (to != a->fdrag && to >= 0)
        a->fdrag = row_head(a, a->fdrag) ? group_drag(a, a->fdrag, to) : fav_move(a, a->fdrag, to);
    a->win.redraw = true;
}

static int chip_at(const struct app *a, double px, double py)
{
    for (int i = 0; !a->conf.panel_hidden && i < a->nchip; i++)
        if (px >= a->chip[i].x && px < a->chip[i].x + a->chip[i].w && py >= a->chip[i].y && py < a->chip[i].y + a->chip[i].h)
            return i;
    return -1;
}

static int row_at(const struct app *a, double px, double py, bool *on_star)
{
    if (a->fullscreen || px < WLRAIL_W || px >= WLRAIL_W + list_w(a) || py < HEAD_H)
        return -1;
    for (int k = a->top; k < a->nvis && k <= a->top + rows_visible(a); k++) {
        int x, y, rw, rh;
        row_rect(a, k, &x, &y, &rw, &rh);
        if (px >= x && px < x + rw && py >= y && py < y + rh) {
            if (on_star)
                *on_star = px >= x + rw - 34;
            return k;
        }
    }
    return -1;
}

static bool in_view(const struct app *a, double px, double py)
{
    int vx, vy, vw, vh;
    view_rect(a, &vx, &vy, &vw, &vh);
    return px >= vx && py >= vy && px < vx + vw && py < vy + vh;
}

static bool on_volume(const struct app *a, double px, double py)
{
    if (a->fullscreen)
        return false;
    int x, y, w, h;
    vol_rect(a, &x, &y, &w, &h);
    return px >= x - 8 && px < x + w + 8 && py >= a->win.bh - STAT_H;
}

static void volume_at(struct app *a, double px)
{
    int x, y, w, h;
    vol_rect(a, &x, &y, &w, &h);
    int v = (int)lround((px - x) * (a->cast ? 100 : 150) / w / 5) * 5;
    if (abs(v - 100) <= 4)
        v = 100;                                            /* 100 % is easy to hit */
    set_volume(a, v);
}

static void help_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    help_rect(a, &c);
    a->win.redraw = true;
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u == 0)
            wlhelp_scroll(&a->help, &c, lm_fixed_to_double(args[2].f) > 0 ? WLHELP_LH * 3 : -WLHELP_LH * 3);
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON) {
        if (wlcard_drag_motion(&a->win, &c, a->px, a->py))
            return;
        wlhelp_motion(&a->help, &c, a->px, a->py);
        a->help_hover = wlcard_button_at(&c, 1, (int)a->px, (int)a->py);
        return;
    }
    if (args[3].u != 1)
        wlrail_release(&a->ran);
    if (args[2].u != 272)
        return;
    int k = wlcard_button_at(&c, 1, (int)a->px, (int)a->py);
    if (args[3].u == 1) {
        if (k >= 0)
            a->help_down = k;
        else if (!wlcard_drag_press(&a->win, &c, a->px, a->py) && !wlhelp_press(&a->help, &c, a->px, a->py) && !wlcard_has(&c, (int)a->px, (int)a->py))
            help_close(a);
        return;
    }
    wlcard_drag_release(&a->win);
    if (a->help_down < 0)
        wlhelp_release(&a->help, &c, a->px, a->py);
    else if (a->help_down == k)
        help_close(a);
    a->help.grab = -1;
    a->help_down = -1;
}

static void pointer_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op == LM_WL_POINTER_EVT_ENTER) {
        a->px = lm_fixed_to_double(args[2].f);
        a->py = lm_fixed_to_double(args[3].f);
        a->has_pointer = true;
        return;
    }
    if (op == LM_WL_POINTER_EVT_LEAVE) {
        a->hover = a->row_hover = a->star_hover = -1;
        a->has_pointer = false;
        a->sb_hot = false;
        wlrail_release(&a->ran);
        w->redraw = true;
        return;
    }
    if (op == LM_WL_POINTER_EVT_MOTION) {
        a->px = lm_fixed_to_double(args[1].f);
        a->py = lm_fixed_to_double(args[2].f);
    }
    if (a->help_open) {
        help_pointer(a, op, args);
        return;
    }
    if (a->set_open) {
        set_pointer(a, op, args);
        return;
    }
    if (a->naming) {
        name_pointer(a, op, args);
        return;
    }
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u != 0)
            return;
        double v = lm_fixed_to_double(args[2].f);
        if (in_guide(a, a->px, a->py)) {
            a->guide_top += v > 0 ? 1 : -1;                 /* (kept within the programmes when painted) */
        } else if (in_view(a, a->px, a->py) || on_volume(a, a->px, a->py)) {
            set_volume(a, cur_volume(a) + (v > 0 ? -5 : 5));
        } else if (a->px >= WLRAIL_W && a->px < WLRAIL_W + list_w(a)) {
            a->top += v > 0 ? 3 : -3;
            clamp_top(a);
        }
        w->redraw = true;
        return;
    }
    if (op == LM_WL_POINTER_EVT_MOTION) {
        if (a->vol_drag) {
            volume_at(a, a->px);
            return;
        }
        if (a->split_grab) {                                /* the list's edge is dragged; far to the left the list goes away */
            int nw = (int)a->px - WLRAIL_W - a->split_off;
            a->conf.panel_hidden = nw < LIST_MIN / 2;
            if (!a->conf.panel_hidden)
                a->conf.panel = LM_CLAMP(nw, LIST_MIN, LM_MAX(LIST_MIN, a->win.bw - WLRAIL_W - 320));
            w->redraw = true;
            return;
        }
        bool shot = on_split(a, a->px);
        if (shot != a->split_hot) {
            a->split_hot = shot;
            w->redraw = true;
        }
        if (a->fdrag >= 0) {
            fav_drag_to(a);
            return;
        }
        if (a->guide_grab >= 0) {                           /* the guide's thumb is held */
            int top = wlsbar_drag(&a->guide_sb, (int)a->py, a->guide_grab);
            if (top != a->guide_top) {
                a->guide_top = LM_MAX(0, top);
                w->redraw = true;
            }
            return;
        }
        bool ghot = a->guide && a->guide_sb.n && wlsbar_has(&a->guide_sb, a->px, a->py);
        if (ghot != a->guide_sb_hot) {
            a->guide_sb_hot = ghot;
            w->redraw = true;
        }
        if (a->sb_grab >= 0) {
            struct wlsbar s = list_sbar(a);
            a->top = wlsbar_drag(&s, (int)a->py, a->sb_grab);
            clamp_top(a);
            w->redraw = true;
            return;
        }
        struct wlrail L;
        rails(a, &L);
        int hover = a->fullscreen ? -1 : wlrail_at(&L, a->px, a->py);
        bool star_on = false;
        int row = row_at(a, a->px, a->py, &star_on);
        int chip = a->fullscreen ? -1 : chip_at(a, a->px, a->py);
        if (chip != a->chip_hot) {
            a->chip_hot = chip;
            w->redraw = true;
        }
        struct wlsbar s = list_sbar(a);
        bool sb = !a->fullscreen && wlsbar_has(&s, a->px, a->py);
        if (hover != a->hover || row != a->row_hover || (star_on ? row : -1) != a->star_hover || sb != a->sb_hot) {
            a->hover = hover;
            a->row_hover = row;
            a->star_hover = star_on ? row : -1;
            a->sb_hot = sb;
            w->redraw = true;
        }
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON)
        return;
    uint32_t button = args[2].u;
    if (args[3].u != 1) {
        wlrail_release(&a->ran);
        a->sb_grab = -1;
        a->guide_grab = -1;
        if (a->split_grab) {
            a->split_grab = false;
            conf_save(a);                                   /* (the new width) */
        }
        if (a->fdrag >= 0 && button == 272) {
            int r = a->fdrag;
            a->fdrag = -1;
            if (a->fdrag_moved)
                conf_save(a);                               /* (the new order) */
            else if (row_ch(a, r))
                play(a, row_ch(a, r));                      /* not moved: a click, it plays */
            else if (row_head(a, r))
                toggle_group(a, r);
        }
        if (a->vol_drag) {
            a->vol_drag = false;
            conf_save(a);
        }
        w->redraw = true;
        return;
    }
    bool star_on = false;
    int row = row_at(a, a->px, a->py, &star_on);
    if (button == 273) {                                    /* the right button: the menu of the row, or of what plays */
        if (row >= 0 && row_head(a, row))
            head_menu(a, row);
        else if (row >= 0)
            open_menu(a, row_ch(a, row));
        else if (in_view(a, a->px, a->py))
            open_menu(a, playing(a));
        return;
    }
    if (button != 272)
        return;
    w->redraw = true;
    if (!a->fullscreen) {
        struct wlrail L;
        rails(a, &L);
        int bi = wlrail_at(&L, a->px, a->py);
        if (bi >= 0) {
            wlrail_press(&a->ran, bi, now_ms());
            if (!L.it[bi].idle)
                press_rail(a, bi);
            return;
        }
        if (on_split(a, a->px)) {
            a->split_grab = true;
            a->split_off = a->conf.panel_hidden ? 0 : (int)a->px - WLRAIL_W - list_w(a);
            return;
        }
        struct wlsbar s = list_sbar(a);
        int top = a->top, r = wlsbar_press(&s, a->px, a->py, &top, &a->sb_grab);
        if (r) {
            if (r == 2)
                a->top = top;
            clamp_top(a);
            return;
        }
        int sx, sy, sw, sh;
        search_rect(a, &sx, &sy, &sw, &sh);
        if (a->px >= sx && a->px < sx + sw && a->py >= sy && a->py < sy + sh) {
            a->search_focus = true;
            wltext_click(a->query[a->tab], (int)a->px - sx - 12, (w->mods & LM_MOD_SHIFT) != 0);
            return;
        }
        int chip = chip_at(a, a->px, a->py);
        if (chip >= 0) {
            a->search_focus = false;
            toggle_filter(a, a->chip[chip].bit);
            return;
        }
        if (a->hidden_hit.w && a->px >= a->hidden_hit.x && a->px < a->hidden_hit.x + a->hidden_hit.w && a->py >= a->hidden_hit.y &&
            a->py < a->hidden_hit.y + a->hidden_hit.h) {
            set_show_broken(a, true);                       /* "N that did not play are hidden. Show them" */
            osd(a, tr("Channels that did not play are shown (Settings hides them again)"));
            return;
        }
        if (on_volume(a, a->px, a->py)) {
            a->vol_drag = true;
            volume_at(a, a->px);
            return;
        }
    }
    a->search_focus = false;
    if (in_guide(a, a->px, a->py) && a->guide_sb.n) {      /* the guide's scroll bar: its thumb taken, or a page */
        int top = a->guide_top, r = wlsbar_press(&a->guide_sb, a->px, a->py, &top, &a->guide_grab);
        if (r) {
            if (r == 2)
                a->guide_top = LM_MAX(0, top);
            return;
        }
    }
    if (in_guide(a, a->px, a->py)) {                        /* a programme: its description opens (again: the one on the air) */
        if (a->guide_bell.i >= 0 && a->px >= a->guide_bell.x && a->px < a->guide_bell.x + a->guide_bell.w && a->py >= a->guide_bell.y &&
            a->py < a->guide_bell.y + a->guide_bell.h) {
            enum tvepg_state es;
            const struct tv_channel *gc = guide_channel(a);
            const struct tv_sched *sc = gc ? tvepg_get(a->epg, gc, (int64_t)time(NULL), false, &es) : NULL;
            if (sc && a->guide_bell.i < sc->n)
                toggle_reminder(a, gc, &sc->v[a->guide_bell.i]);
            return;
        }
        for (int i = 0; i < a->guide_nhit; i++)
            if (a->py >= a->guide_hit[i].y && a->py < a->guide_hit[i].y + a->guide_hit[i].h)
                a->guide_pick = a->guide_pick == a->guide_hit[i].i ? -1 : a->guide_hit[i].i;
        return;
    }
    if (row >= 0 && row_head(a, row)) {                     /* a header: opens / closes when the button is let go, unless it was dragged */
        a->sel = row;
        a->fdrag = row;
        a->fdrag_moved = false;
        a->fdrag_y0 = a->py;
        return;
    }
    if (row >= 0) {
        const struct tv_channel *c = row_ch(a, row);
        if (star_on) {
            toggle_fav(a, c);
            return;
        }
        a->sel = row;
        if (a->tab == TAB_FAV) {                            /* a favourite: it plays when the button is let go, unless it was dragged */
            a->fdrag = row;
            a->fdrag_moved = false;
            a->fdrag_y0 = a->py;
            return;
        }
        play(a, c);
        return;
    }
    if (in_view(a, a->px, a->py)) {                         /* a double click: full screen */
        int64_t now = now_ms();
        if (now - a->click_ms < lm_metrics.double_click_ms && fabs(a->px - a->click_x) < 6 && fabs(a->py - a->click_y) < 6) {
            set_fullscreen(a, !a->fullscreen);
            a->click_ms = 0;
        } else {
            a->click_ms = now;
            a->click_x = a->px;
            a->click_y = a->py;
        }
    }
}

static void help_key(struct app *a, uint32_t ks)
{
    struct wlcard c;
    help_rect(a, &c);
    if (ks == LM_KS_Escape || ks == LM_KS_Return || ks == LM_KS_KP_Enter || ks == LM_KS_F1)
        help_close(a);
    else if (ks == LM_KS_Left || ks == LM_KS_Right)
        wlhelp_nav(&a->help, &c, ks == LM_KS_Left ? WLHELP_LEFT : WLHELP_RIGHT, 0);
    else if (ks == LM_KS_Up || ks == LM_KS_Down)
        wlhelp_nav(&a->help, &c, ks == LM_KS_Up ? WLHELP_UP : WLHELP_DOWN, 0);
    else if (ks == LM_KS_Page_Up || ks == LM_KS_Page_Down || ks == ' ')
        wlhelp_nav(&a->help, &c, ks == LM_KS_Page_Up ? WLHELP_PGUP : WLHELP_PGDN, 0);
    else if (ks == LM_KS_Home || ks == LM_KS_End)
        wlhelp_nav(&a->help, &c, ks == LM_KS_Home ? WLHELP_HOME : WLHELP_END, 0);
    else if (ks >= '1' && ks <= '9')
        wlhelp_nav(&a->help, &c, WLHELP_PAGE, (int)(ks - '1'));
    a->win.redraw = true;
}

static void move_sel(struct app *a, int d)
{
    if (!a->nvis)
        return;
    a->sel = LM_CLAMP(a->sel + d, 0, a->nvis - 1);
    show_sel(a);
}

static void search_key(struct app *a, uint32_t ks, uint32_t mods)
{
    char *q = a->query[a->tab];
    if (ks == LM_KS_Escape) {
        if (q[0]) {
            q[0] = 0;
            wltext_end(q);
            if (a->tab == TAB_WRADIO && a->rdone[0])
                radio_search(a, "");
            refilter(a);
        } else {
            a->search_focus = false;
        }
        return;
    }
    if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
        if (a->tab == TAB_WRADIO && strcmp(q, a->rdone)) {
            radio_search(a, q);
            return;
        }
        a->search_focus = false;
        for (int k = LM_MAX(0, a->sel); k < a->nvis; k++)
            if (row_ch(a, k)) {
                play(a, row_ch(a, k));
                break;
            }
        return;
    }
    if (ks == LM_KS_Down || ks == LM_KS_Tab) {
        a->search_focus = false;
        return;
    }
    char before[128];
    snprintf(before, sizeof(before), "%s", q);
    if (wltext_edit(&a->clip, q, sizeof(a->query[0]), ks, mods) && strcmp(before, q)) {
        a->sel = 0;
        a->top = 0;
        refilter(a);
    }
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op != LM_WL_KEYBOARD_EVT_KEY || args[3].u == 0)
        return;
    w->redraw = true;
    uint32_t code = args[2].u;
    if (code == MK_PLAYPAUSE || code == MK_PLAYCD || code == MK_STOPCD || code == MK_STOP) {
        stop_or_play(a);
        return;
    }
    if (code == MK_NEXTSONG || code == MK_PREVSONG) {
        zap(a, code == MK_NEXTSONG ? 1 : -1);
        return;
    }
    uint32_t ks = lm_keymap_keysym(code, w->mods);
    if (a->help_open) {
        help_key(a, ks);
        return;
    }
    if (a->set_open && !(w->mods & LM_MOD_CTRL)) {
        set_key(a, ks);
        return;
    }
    if (a->naming && !((w->mods & LM_MOD_CTRL) && (ks == 'q' || ks == 'Q'))) {
        name_key(a, ks, w->mods);
        return;
    }
    char txt[8];
    int tl = lm_keysym_to_utf8(ks, txt);
    char c = tl == 1 ? (char)(txt[0] >= 'A' && txt[0] <= 'Z' ? txt[0] + 32 : txt[0]) : 0;
    if (w->mods & LM_MOD_CTRL) {
        if (c == 'q')
            w->running = false;
        else if (c == 'f') {
            show_panel(a);
            a->search_focus = true;
            wltext_select_all(a->query[a->tab]);
        } else if (c >= '1' && c <= '4') {
            show_panel(a);
            set_tab(a, c - '1');
        }
        else if ((ks == LM_KS_Up || ks == LM_KS_Down) && a->tab == TAB_FAV && !a->fullscreen && a->sel >= 0) {
            int to = a->sel + (ks == LM_KS_Down ? 1 : -1);  /* Ctrl+Up / Down: the favourite or group chosen moves */
            if (row_head(a, a->sel)) {
                group_step(a, a->sel, ks == LM_KS_Down ? 1 : -1);
                show_sel(a);
                conf_save(a);
            } else if (to >= 0 && to < a->nvis) {
                fav_move(a, a->sel, to);
                show_sel(a);
                conf_save(a);
            }
        } else if (a->search_focus)
            search_key(a, ks, w->mods);
        return;
    }
    if (a->search_focus && !a->fullscreen) {
        search_key(a, ks, w->mods);
        return;
    }
    if (ks == LM_KS_F1) {
        help_open(a);
    } else if (ks == LM_KS_Escape) {
        if (a->guide)
            toggle_guide(a);
        else if (a->fullscreen)
            set_fullscreen(a, false);
        else if (a->digits)
            a->digits = 0;
        else if (a->query[a->tab][0])                       /* the search is emptied */
            search_key(a, ks, w->mods);
        else if (a->filter[a->tab]) {                       /* ... then the filters go */
            a->filter[a->tab] = 0;
            a->top = a->sel = 0;
            refilter(a);
        }
    } else if (c == 'f' || ks == LM_KS_F1 + 10) {
        set_fullscreen(a, !a->fullscreen);
    } else if (ks == LM_KS_Up || ks == LM_KS_Down) {
        if (a->fullscreen)
            zap(a, ks == LM_KS_Down ? 1 : -1);
        else
            move_sel(a, ks == LM_KS_Down ? 1 : -1);
    } else if (ks == LM_KS_Page_Up || ks == LM_KS_Page_Down) {
        if (a->fullscreen)
            zap(a, ks == LM_KS_Page_Down ? 1 : -1);
        else
            move_sel(a, (ks == LM_KS_Page_Down ? 1 : -1) * LM_MAX(1, rows_visible(a) - 1));
    } else if (ks == LM_KS_Home || ks == LM_KS_End) {
        move_sel(a, ks == LM_KS_Home ? -1000000 : 1000000);
    } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
        if (row_head(a, a->sel))
            toggle_group(a, a->sel);
        else if (row_ch(a, a->sel))
            play(a, row_ch(a, a->sel));
    } else if (c == ' ') {
        stop_or_play(a);
    } else if (c == 'm') {
        toggle_mute(a);
    } else if (c == 'g') {
        toggle_guide(a);
    } else if (c == 'a') {
        cycle_sound(a);
    } else if (c == 'h') {
        toggle_hidden(a);
    } else if (c == 'c') {
        cycle_subs(a);
    } else if (c == 'l' && !a->fullscreen) {
        toggle_panel(a);
    } else if (c == 'r' && a->guide) {                      /* a reminder for the programme opened, else the next one */
        enum tvepg_state es;
        const struct tv_channel *gc = guide_channel(a);
        int64_t now = (int64_t)time(NULL);
        const struct tv_sched *sc = gc ? tvepg_get(a->epg, gc, now, false, &es) : NULL;
        int k = a->guide_pick;
        if (sc && (k < 0 || k >= sc->n || sc->v[k].start <= now))
            for (k = 0; k < sc->n && sc->v[k].start <= now; k++)
                ;
        if (sc && k >= 0 && k < sc->n)
            toggle_reminder(a, gc, &sc->v[k]);
    } else if (c == '+' || c == '=') {
        set_volume(a, cur_volume(a) + 5);
    } else if (c == '-') {
        set_volume(a, cur_volume(a) - 5);
    } else if (c == 's') {
        toggle_fav(a, playing(a));
    } else if (c == '/') {
        if (!a->fullscreen) {
            show_panel(a);
            a->search_focus = true;
        }
    } else if (c >= '0' && c <= '9') {
        int64_t now = now_ms();
        a->digits = a->digits && now - a->digit_ms < 1300 && a->digits < 1000 ? a->digits * 10 + (c - '0') : c - '0';
        a->digit_ms = now;
    }
}

static void look_event(struct wlwin *w)
{
    struct app *a = w->data;
    a->look_gen++;
}

static void global_event(struct wlwin *w, uint32_t name, const char *iface, uint32_t ver)
{
    struct app *a = w->data;
    wlclip_global(&a->clip, w, name, iface, ver);
    if (!strcmp(iface, "zwp_idle_inhibit_manager_v1"))
        a->idle_mgr = wlc_bind(w->c, w->registry, name, &lm_zwp_idle_inhibit_manager_v1_interface, 1, NULL, a);
    if (!strcmp(iface, "mellagui_settings_v1"))
        a->settings = wlc_bind(w->c, w->registry, name, &lm_mellagui_settings_v1_interface, 1, NULL, a);
}

/* ================================================================ the self test ================================================================ */

static int selftest(void)
{
    int bad = 0;
#define CHECK(cond, ...) do { if (!(cond)) { fprintf(stderr, "selftest: " __VA_ARGS__); fputc('\n', stderr); bad++; } } while (0)
    struct tv_list l = { 0 };
    /* an iptv-org playlist */
    const char *m3u = "#EXTM3U\n"
                      "#EXTINF:-1 tvg-id=\"A.ee@SD\" tvg-logo=\"https://x/a.png\" group-title=\"Estonia\",Alpha TV (1080p) [Geo-blocked]\n"
                      "#EXTVLCOPT:http-user-agent=Mozilla/5.0 Test\n"
                      "#EXTVLCOPT:http-referrer=https://alpha.example/\n"
                      "https://alpha.example/live/index.m3u8\r\n"
                      "#EXTINF:-1 tvg-id=\"\" tvg-logo=\"\" group-title=\"Undefined\",Beta, the \"comma\" channel\n"
                      "http://beta.example/s.m3u8\n"
                      "#EXTINF:-1 group-title=\"Brazil;Portugal\",Café Brasil\n"
                      "https://cafe.example/c.m3u8\n";
    CHECK(tvlist_parse_m3u(&l, m3u, TV_TV) == 3 && l.n == 3, "m3u: %d entries", l.n);
    if (l.n == 3) {
        CHECK(!strcmp(l.v[0].name, "Alpha TV") && !strcmp(l.v[0].note, "1080p, geo-blocked"), "m3u name/note: '%s' '%s'", l.v[0].name, l.v[0].note);
        CHECK(!strcmp(l.v[0].group, "Estonia") && !strcmp(l.v[0].logo, "https://x/a.png"), "m3u group/logo");
        CHECK(!strcmp(l.v[0].ua, "Mozilla/5.0 Test") && !strcmp(l.v[0].ref, "https://alpha.example/"), "m3u ua/ref: '%s' '%s'", l.v[0].ua, l.v[0].ref);
        CHECK(!strcmp(l.v[0].url, "https://alpha.example/live/index.m3u8"), "m3u url '%s'", l.v[0].url);
        CHECK(!strcmp(l.v[1].name, "Beta, the \"comma\" channel") && !l.v[1].group[0] && !l.v[1].ua[0], "m3u second: '%s' '%s'", l.v[1].name, l.v[1].group);
        CHECK(!strcmp(l.v[2].group, "Brazil, Portugal"), "m3u groups: '%s'", l.v[2].group);
        CHECK(tvlist_match(&l.v[2], "cafe"), "search: accents");
        CHECK(tvlist_match(&l.v[2], "BRASIL portugal"), "search: two words, case");
        CHECK(!tvlist_match(&l.v[2], "cafe estonia"), "search: every word must match");
        CHECK(tvlist_match(&l.v[0], "estonia") && tvlist_match(&l.v[0], ""), "search: the group, empty");
    }
    tvlist_free(&l);
    /* the same stream under two countries: one entry with both */
    CHECK(tvlist_parse_m3u(&l, "#EXTINF:-1 group-title=\"Austria\",X (Germany)\nhttp://x/1\n#EXTINF:-1 group-title=\"Germany\",X (Germany)\nhttp://x/1\n"
                               "#EXTINF:-1 group-title=\"Germany\",Y\nhttp://y/1\n", TV_TV) == 2 && l.n == 2 && !strcmp(l.v[0].group, "Austria, Germany"),
          "m3u: the same address twice (%d, '%s')", l.n, l.n ? l.v[0].group : "");
    tvlist_free(&l);
    struct tv_list e = { 0 };
    tvlist_estonia(&e);
    CHECK(e.n >= 10 && e.v[0].kind == TV_TV && !strcmp(e.v[0].name, "ETV"), "the Estonian list");
    struct tv_channel cyr = { .name = "Радио Вера", .group = "", .note = "" };
    CHECK(tvlist_match(&cyr, "радио") && tvlist_match(&cyr, "РАДИО"), "search: Cyrillic");
    struct tv_channel ee = { .name = "Õhtu Äärel", .group = "Šveits", .note = "" };
    CHECK(tvlist_match(&ee, "ohtu aarel sveits"), "search: Estonian letters");
    tvlist_free(&e);
    /* radio-browser */
    const char *js = "[{\"name\":\" Jazz FM \",\"url\":\"http://j/pls\",\"url_resolved\":\"http://j/stream\",\"country\":\"The United States Of America\","
                     "\"tags\":\"jazz,smooth jazz,easy,lounge\",\"codec\":\"MP3\",\"bitrate\":192,\"votes\":5,\"favicon\":\"http://j/f.ico\"},"
                     "{\"name\":\"Rock\",\"url\":\"http://r\",\"url_resolved\":\"\",\"country\":\"Estonia\",\"tags\":\"\",\"codec\":\"AAC\",\"bitrate\":0,\"votes\":50},"
                     "{\"name\":\"Dup\",\"url_resolved\":\"http://j/stream\",\"votes\":1},{\"name\":\"\",\"url_resolved\":\"http://n\"}]";
    CHECK(tvlist_parse_radiobrowser(&l, js) == 2 && l.n == 2, "radio-browser: %d", l.n);
    if (l.n == 2) {
        CHECK(!strcmp(l.v[0].name, "Jazz FM") && !strcmp(l.v[0].url, "http://j/stream") && l.v[0].kind == TV_RADIO, "radio-browser first");
        CHECK(!strcmp(l.v[0].group, "United States · jazz, smooth jazz, easy") && !strcmp(l.v[0].note, "MP3 192k"), "radio-browser group '%s' note '%s'",
              l.v[0].group, l.v[0].note);
        CHECK(!strcmp(l.v[1].url, "http://r") && !strcmp(l.v[1].note, "AAC"), "radio-browser second");
        tvlist_sort_votes(&l);
        CHECK(!strcmp(l.v[0].name, "Rock"), "radio-browser by votes");
    }
    tvlist_free(&l);
    CHECK(tvlist_parse_radiobrowser(&l, "{\"error\":1}") == 0 && tvlist_parse_radiobrowser(&l, "not json") == 0, "radio-browser: no array");
    /* HLS */
    const char *master = "#EXTM3U\n#EXT-X-STREAM-INF:PROGRAM-ID=1,BANDWIDTH=800000\nhttps://cdn/etv-kval1/index.m3u8?id=7\n"
                         "#EXT-X-STREAM-INF:PROGRAM-ID=1,BANDWIDTH=400000\nlow/index.m3u8\n#EXT-X-STREAM-INF:BANDWIDTH=1500000,RESOLUTION=1280x720\n/abs/hi.m3u8\n";
    char out[512];
    CHECK(tvlist_hls_variant(master, "https://sb.err.ee/live/etv.m3u8?x=1", true, out, sizeof(out)) && !strcmp(out, "https://sb.err.ee/abs/hi.m3u8"), "hls best '%s'", out);
    CHECK(tvlist_hls_variant(master, "https://sb.err.ee/live/etv.m3u8?x=1", false, out, sizeof(out)) && !strcmp(out, "https://sb.err.ee/live/low/index.m3u8"),
          "hls lightest '%s'", out);
    CHECK(!tvlist_hls_variant("#EXTM3U\n#EXTINF:6,\nseg1.ts\n", "https://a/b.m3u8", true, out, sizeof(out)), "hls: a media playlist");
    CHECK(!tvlist_hls_variant("#EXTM3U\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"a\",URI=\"a.m3u8\"\n#EXT-X-STREAM-INF:BANDWIDTH=1,AUDIO=\"a\"\nv.m3u8\n", "https://a/b.m3u8", true,
                              out, sizeof(out)), "hls: separate sound");
    char enc[64];
    tvlist_urlencode("jazz & blues/õ", enc, sizeof(enc));
    CHECK(!strcmp(enc, "jazz%20%26%20blues%2F%C3%B5"), "urlencode '%s'", enc);
    /* ffmpeg's messages */
    struct tvplay_info in = { 0 };
    char err[256] = "";
    CHECK(tvplay_parse_line("  Stream #0:0[0x100]: Video: h264 (High) ([27][0][0][0] / 0x001B), yuv420p(progressive), 1280x720 [SAR 1:1 DAR 16:9], 25 fps, 25 tbr, 90k tbn",
                            true, &in, err, sizeof(err)) == 1 && !strcmp(in.vcodec, "h264 (High)") && in.src_w == 1280 && in.src_h == 720 && in.fps == 25,
          "ffmpeg video line: '%s' %dx%d %.1f", in.vcodec, in.src_w, in.src_h, in.fps);
    CHECK(tvplay_parse_line("  Stream #0:1[0x101](und): Audio: aac (LC) ([15][0][0][0] / 0x000F), 44100 Hz, stereo, fltp, 128 kb/s", true, &in, err, sizeof(err)) == 1 &&
          !strcmp(in.acodec, "aac (LC)") && in.rate == 44100, "ffmpeg audio line: '%s' %d", in.acodec, in.rate);
    CHECK(tvplay_parse_line("  Stream #0:0: Video: rawvideo (BGR[0] / 0x524742), bgr0, 1280x720", true, &in, err, sizeof(err)) == 0, "the output's own line");
    CHECK(tvplay_parse_line("    icy-name        : Vikerraadio", false, &in, err, sizeof(err)) == 1 && !strcmp(in.icy_name, "Vikerraadio"), "icy-name");
    CHECK(tvplay_parse_line("    StreamTitle     : SMILERS - Ahvatlused", false, &in, err, sizeof(err)) == 1 && !strcmp(in.title, "SMILERS - Ahvatlused"), "StreamTitle");
    CHECK(tvplay_parse_line("[https @ 0x55d5] HTTP error 403 Forbidden", true, &in, err, sizeof(err)) == 2 && !strcmp(err, "HTTP error 403 Forbidden") &&
              in.forbidden == 1, "error '%s'", err);
    {                                                       /* the sounds: renditions of a master, and the stream's own */
        const char *m = "#EXTM3U\n"
                        "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"lo\",LANGUAGE=\"et\",NAME=\"Estonian\",DEFAULT=YES,URI=\"lo-et.m3u8\"\n"
                        "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"hi\",LANGUAGE=\"et\",NAME=\"Estonian\",DEFAULT=YES,URI=\"hi-et.m3u8\"\n"
                        "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"hi\",LANGUAGE=\"zxx\",NAME=\"No linguistic content\",URI=\"hi-zxx.m3u8\"\n"
                        "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"hi\",LANGUAGE=\"ru\",NAME=\"Russian\",URI=\"hi-ru.m3u8\"\n"
                        "#EXT-X-STREAM-INF:BANDWIDTH=300000,AUDIO=\"lo\"\nlo.m3u8\n#EXT-X-STREAM-INF:BANDWIDTH=3000000,AUDIO=\"hi\"\nhi.m3u8\n";
        struct tv_sound sv[8];
        int ns = tvlist_hls_sounds(m, true, sv, 8);
        CHECK(ns == 3 && !strcmp(sv[0].lang, "et") && sv[0].def && !strcmp(sv[1].lang, "zxx") && !strcmp(sv[2].name, "Russian") && !sv[2].def,
              "the best picture's sounds (%d)", ns);
        CHECK(tvlist_hls_sounds(m, false, sv, 8) == 1, "the lightest picture's sounds");
        ns = tvlist_hls_sounds(m, true, sv, 8);
        CHECK(tvlist_sound_pick(sv, ns, "rus") == 2 && tvlist_sound_pick(sv, ns, "fi") == 0 && tvlist_sound_pick(sv, ns, NULL) == 0, "the sound picked");
        char cut[2048];
        CHECK(tvlist_hls_cut_k(m, "https://h/live/master.m3u8", true, 2, cut, sizeof(cut)) && strstr(cut, "https://h/live/hi-ru.m3u8") &&
                  strstr(cut, "https://h/live/hi.m3u8"), "cut with the third sound: %s", cut);
        CHECK(tvlist_hls_cut_k(m, "https://h/live/master.m3u8", true, 9, cut, sizeof(cut)) && strstr(cut, "hi-et.m3u8"), "cut, no such sound: the default");
        char b[64];
        CHECK(!strcmp(sound_name(&sv[1], 1, b, sizeof(b)), "No speech") && !strcmp(sound_name(&sv[2], 2, b, sizeof(b)), "Russian"), "sound names");
        struct tv_sound un = { "", "", false }, odd = { "tur", "", false };
        CHECK(!strcmp(sound_name(&un, 1, b, sizeof(b)), "Sound 2") && !strcmp(sound_name(&odd, 0, b, sizeof(b)), "tur"), "sound names of a stream");
        memset(&in, 0, sizeof(in));
        tvplay_parse_line("  Stream #0:1[0x101](est): Audio: aac (LC), 48000 Hz, stereo, fltp", true, &in, err, sizeof(err));
        tvplay_parse_line("  Stream #0:2[0x102]: Audio: mp2, 48000 Hz, stereo, fltp", true, &in, err, sizeof(err));
        tvplay_parse_line("  Stream #1:0: Audio: pcm_s16le, 48000 Hz, stereo, s16, 1536 kb/s", true, &in, err, sizeof(err));
        CHECK(in.naudio == 2 && !strcmp(in.alang[0], "est") && !in.alang[1][0] && !strcmp(in.acodec, "aac (LC)"), "the stream's own sounds (%d)", in.naudio);
        struct tv_conf sc = { 0 };
        tvconf_set_sound(&sc, "http://a/1", "ru");
        tvconf_set_sound(&sc, "http://a/2", "#1");
        tvconf_set_sound(&sc, "http://a/1", "zxx");
        CHECK(sc.nsound == 2 && !strcmp(tvconf_sound(&sc, "http://a/1"), "zxx") && !strcmp(tvconf_sound(&sc, "http://a/2"), "#1") &&
                  !tvconf_sound(&sc, "http://a/3")[0], "a channel's sound");
        tvconf_set_sound(&sc, "http://a/2", "");
        CHECK(sc.nsound == 1, "a channel's sound forgotten");
    }
    memset(&in, 0, sizeof(in));
    tvplay_parse_line("[tcp @ 0x5d] Failed to resolve hostname x.example: Temporary failure in name resolution", true, &in, err, sizeof(err));
    CHECK(in.offline, "not on the net");
    {                                                       /* the channels that did not play */
        char bp[PATH_MAX];
        snprintf(bp, sizeof(bp), "/tmp/mellagui-tv-selftest-%d.broken", (int)getpid());
        struct tv_broken b = { 0 };
        int64_t t = (int64_t)time(NULL);
        CHECK(tvbroken_failed(&b, "http://a/1", t - 86400) && !tvbroken_failed(&b, "http://a/1", t) && tvbroken_failed(&b, "http://a/2", t - 20 * 86400),
              "failed: new once");
        CHECK(tvbroken_when(&b, "http://a/1", t) == t && !tvbroken_when(&b, "http://a/2", t) && !tvbroken_when(&b, "http://a/3", t) &&
                  tvbroken_count(&b, t) == 1, "only the fresh ones");
        CHECK(tvbroken_failed(&b, "http://a/2", t), "an old one fails again: new");
        CHECK(tvbroken_save(&b, bp), "saved");
        struct tv_broken c = { 0 };
        CHECK(tvbroken_load(&c, bp) && c.n == 2 && tvbroken_when(&c, "http://a/1", t) == t && c.v[0].times + c.v[1].times == 4, "loaded %d", c.n);
        CHECK(tvbroken_played(&c, "http://a/1") && !tvbroken_played(&c, "http://a/1") && !tvbroken_when(&c, "http://a/1", t) && c.n == 1, "played: forgotten");
        tvbroken_free(&b);
        tvbroken_free(&c);
        unlink(bp);
    }
    CHECK(tvplay_parse_line("  Duration: N/A, start: 1796924679.389313, bitrate: 1157 kb/s", true, &in, err, sizeof(err)) == 1 &&
              fabs(in.start - 1796924679.389313) < 1e-6, "the stream's start: %f", in.start);
    CHECK(tvplay_parse_line("Stream map '0:v:0' matches no streams.", true, &in, err, sizeof(err)) == 3, "no picture");
    CHECK(tvplay_parse_line("Stream map '0:a:0' matches no streams.", true, &in, err, sizeof(err)) == 4, "no sound");
    CHECK(tvplay_parse_line("Failed to set value '0:v:0' for option 'map': Invalid argument", true, &in, err, sizeof(err)) == 3, "no picture (ffmpeg 8)");
    CHECK(tvplay_parse_line("[out#1/s16le @ 0x5610] Output file does not contain any stream", true, &in, err, sizeof(err)) == 4, "no sound (out#1)");
    CHECK(tvplay_parse_line("[out#0/s16le @ 0x5610] Output file does not contain any stream", false, &in, err, sizeof(err)) == 4, "no sound (out#0)");
    int16_t s[4] = { 20000, -20000, 1000, -32768 };
    float pl, pr;
    tvplay_scale(s, 2, 150, &pl, &pr);
    CHECK(s[0] == 30000 && s[1] == -30000 && s[3] == -32768 && pl > 0.89f && pr > 0.99f, "volume 150 %%: %d %d %d", s[0], s[1], s[3]);
    tvplay_scale(s, 2, 0, &pl, &pr);
    CHECK(!s[0] && !s[1] && !s[2] && !s[3] && pl == 0, "volume 0");
    /* what an Icecast radio plays */
    {
        char d2[] = "/tmp/mellagui-tv-icy-XXXXXX";
        if (mkdtemp(d2)) {
            char hp[PATH_MAX], bp[PATH_MAX], t[200];
            snprintf(hp, sizeof(hp), "%s/h", d2);
            snprintf(bp, sizeof(bp), "%s/b", d2);
            FILE *hf = fopen(hp, "w"), *bf = fopen(bp, "wb");
            if (hf && bf) {
                fprintf(hf, "HTTP/1.1 302 Found\r\nLocation: x\r\n\r\nHTTP/1.0 200 OK\r\nicy-name: R\r\nicy-metaint: 8\r\n\r\n");
                fwrite("AAAAAAAA\0BBBBBBBB", 1, 17, bf);          /* an empty block first, then one with the title (Latin-1) */
                const char meta[32] = "StreamTitle='Caf\xe9 - Song';";
                fputc(2, bf);
                fwrite(meta, 1, 32, bf);
            }
            if (hf)
                fclose(hf);
            if (bf)
                fclose(bf);
            CHECK(tvlist_icy_title(hp, bp, t, sizeof(t)) && !strcmp(t, "Café - Song"), "icy title '%s'", t);
            unlink(hp);
            unlink(bp);
            rmdir(d2);
        }
    }
    {                                                       /* the favourites' groups */
        struct tv_list g = { 0 };
        for (int i = 0; i < 5; i++) {
            char url[24];
            snprintf(url, sizeof(url), "http://g/%d", i);
            tvlist_add(&g, TV_TV, url + 9, url, "", "", "");
        }
        tvlist_set_folder(&g.v[1], "News");
        tvlist_set_folder(&g.v[2], "Music");
        tvlist_set_folder(&g.v[4], "News");
        tvlist_group_sort(&g);
#define ORDER(s) ({ char o[8] = ""; for (int i = 0; i < g.n; i++) strcat(o, g.v[i].name); !strcmp(o, s); })
        CHECK(ORDER("14203"), "groups together, in the order they first come, the loose ones last");
        char names[8][TV_GROUP];
        CHECK(tvlist_groups(&g, names, 8) == 2 && !strcmp(names[0], "News") && !strcmp(names[1], "Music"), "the groups' names");
        tvlist_group_move(&g, "Music", -1);
        CHECK(ORDER("21403"), "a group moved up");
        tvlist_group_move(&g, "Music", -1);
        CHECK(ORDER("21403"), "the first cannot go higher");
        tvlist_group_rename(&g, "Music", "News");
        CHECK(ORDER("21403") && tvlist_groups(&g, names, 8) == 1, "renamed into another: joined");
        tvlist_group_rename(&g, "News", "");
        CHECK(tvlist_groups(&g, names, 8) == 0 && g.n == 5, "a group taken away, its channels stay");
        CHECK(tvlist_match(&g.v[0], "") && !g.v[0].folder[0], "no group");
        tvlist_set_folder(&g.v[0], "a\tb\nc");
        CHECK(!strcmp(g.v[0].folder, "a b c") && tvlist_match(&g.v[0], "a b"), "a name's tabs: spaces; the search finds a group");
#undef ORDER
        tvlist_free(&g);
    }
    /* tv.conf */
    char dir[] = "/tmp/mellagui-tv-test-XXXXXX";
    if (mkdtemp(dir)) {
        setenv("XDG_CONFIG_HOME", dir, 1);
        struct tv_conf c = { .volume = 70, .high = false, .tab = 2 };
        snprintf(c.last, sizeof(c.last), "https://x/y.m3u8");
        struct tv_list f = { 0 };
        struct tv_channel *ch = tvlist_add(&f, TV_RADIO, "Tab\there", "http://r/1", "Estonia · rock", "", "MP3 128k");
        if (ch) {
            free(ch->ua);
            ch->ua = strdup("Agent 1");
        }
        tvlist_add(&f, TV_TV, "ETV", "https://sb.err.ee/live/etv.m3u8", "", "", "");
        tvlist_set_folder(&f.v[f.n - 1], "Uudised ja õhtu");
        c.panel = 412;
        c.panel_hidden = true;
        snprintf(c.closed[c.nclosed++], TV_GROUP, "Uudised ja õhtu");
        snprintf(c.closed[c.nclosed++], TV_GROUP, "%s", "");
        struct tv_list nw = { 0 }, nw2 = { 0 };
        struct tv_channel *lc = tvlist_add(&nw, TV_TV, "Far Away TV", "https://x/y.m3u8", "Peru", "https://x/logo.png", "720p");
        if (lc) {
            free(lc->ref);
            lc->ref = strdup("https://x/");
        }
        CHECK(tvconf_save(&c, &f, &nw), "tv.conf cannot be written");
        struct tv_conf c2;
        struct tv_list f2 = { 0 };
        CHECK(tvconf_load(&c2, &f2, &nw2) && c2.volume == 70 && !c2.high && c2.tab == 2 && !strcmp(c2.last, c.last) && !c2.resume, "tv.conf settings");
        CHECK(nw2.n == 1 && !strcmp(nw2.v[0].name, "Far Away TV") && !strcmp(nw2.v[0].logo, "https://x/logo.png") && !strcmp(nw2.v[0].ref, "https://x/") &&
                  !strcmp(nw2.v[0].group, "Peru"), "tv.conf: the channel played last (%d)", nw2.n);
        tvlist_free(&nw);
        tvlist_free(&nw2);
        c.resume = true;
        tvconf_set_sound(&c, "https://x/etv2.m3u8", "ru");
        tvconf_set_sound(&c, "http://y/1.ts", "#2");
        CHECK(tvconf_save(&c, &f, NULL) && tvconf_load(&c2, NULL, &nw2) && c2.resume && !nw2.n, "tv.conf: resume");
        CHECK(c2.nsound == 2 && !strcmp(tvconf_sound(&c2, "https://x/etv2.m3u8"), "ru") && !strcmp(tvconf_sound(&c2, "http://y/1.ts"), "#2"),
              "tv.conf: the channels' sounds (%d)", c2.nsound);
        CHECK(f2.n == 2 && !strcmp(f2.v[0].name, "Tab here") && f2.v[0].kind == TV_RADIO && !strcmp(f2.v[0].ua, "Agent 1") && !strcmp(f2.v[0].note, "MP3 128k") &&
                  !strcmp(f2.v[1].url, "https://sb.err.ee/live/etv.m3u8") && f2.v[1].kind == TV_TV,
              "tv.conf favourites (%d)", f2.n);
        CHECK(!strcmp(f2.v[1].folder, "Uudised ja õhtu") && !f2.v[0].folder[0] && c2.panel == 412 && c2.panel_hidden && c2.nclosed == 2 &&
                  !strcmp(c2.closed[0], "Uudised ja õhtu") && !c2.closed[1][0],
              "tv.conf: groups and the list's width");
        tvlist_free(&f);
        tvlist_free(&f2);
        char p[PATH_MAX];
        tvconf_path(p, sizeof(p), "tv.conf");
        unlink(p);
        snprintf(p, sizeof(p), "%s/mellagui", dir);
        rmdir(p);
        rmdir(dir);
    }
    {   /* logos: fitting, light or dark, a local file, a broken one, an address that is not fetched */
        uint32_t src[4 * 2], dst[10 * 10];
        for (int i = 0; i < 8; i++)
            src[i] = i < 4 ? 0xffff0000u : 0x000000ffu;     /* the top row red, the bottom see-through */
        int dw, dh;
        tvlogo_fit(src, 4, 2, 10, 10, dst, &dw, &dh);
        CHECK(dw == 10 && dh == 5, "a logo keeps its shape (%dx%d)", dw, dh);
        CHECK((dst[0] & 0xffffffu) == 0xff0000 && dst[0] >> 24 == 255 && dst[4 * 10] >> 24 == 0, "bilinear enlarging (%08x %08x)", dst[0], dst[40]);
        CHECK((dst[2 * 10 + 5] & 0xffffffu) == 0xff0000, "a see-through neighbour does not darken the colour (%08x)", dst[25]);
        uint32_t big[8 * 8];
        for (int i = 0; i < 64; i++)
            big[i] = (i % 2) ? 0xffffffffu : 0xff000000u;
        tvlogo_fit(big, 8, 8, 2, 2, dst, &dw, &dh);
        CHECK(dw == 2 && dh == 2 && ((dst[0] >> 16) & 255) >= 126 && ((dst[0] >> 16) & 255) <= 129, "area average (%08x)", dst[0]);
        uint32_t white[16];
        for (int i = 0; i < 16; i++)
            white[i] = i < 8 ? 0xfff0f0f0u : 0;
        CHECK(tvlogo_is_light(white, 4, 4), "a white logo on nothing is light");
        for (int i = 0; i < 8; i++)
            white[i] = 0xff202020u;
        CHECK(!tvlogo_is_light(white, 4, 4), "a dark logo is not");
        for (int i = 0; i < 16; i++)
            white[i] = 0xfff0f0f0u;
        CHECK(!tvlogo_is_light(white, 4, 4), "an opaque light picture needs no dark tile");
        char dir[] = "/tmp/mellagui-tv-logo-XXXXXX";
        if (mkdtemp(dir)) {
            char ppm[PATH_MAX], broken[PATH_MAX];
            snprintf(ppm, sizeof(ppm), "%s/logo.ppm", dir);
            snprintf(broken, sizeof(broken), "%s/bad.png", dir);
            FILE *f = fopen(ppm, "wb");
            if (f) {
                fprintf(f, "P6\n40 20\n255\n");
                for (int i = 0; i < 40 * 20; i++)
                    fwrite("\x10\x80\xf0", 1, 3, f);
                fclose(f);
            }
            f = fopen(broken, "wb");
            if (f) {
                fputs("<html>not found</html>", f);
                fclose(f);
            }
            struct tvlogo *t = tvlogo_new(dir);
            struct tvlogo_pic pic;
            CHECK(tvlogo_get(t, ppm, 30, 30, 0, &pic) && pic.w == 30 && pic.h == 15 && pic.px[0] == 0xff1080f0u && !pic.light, "a local logo (%dx%d)", pic.w, pic.h);
            CHECK(tvlogo_get(t, ppm, 60, 40, 0, &pic) && pic.w == 60 && pic.h == 30, "the same logo for a bigger box");
            CHECK(!tvlogo_get(t, broken, 30, 30, 0, &pic) && !tvlogo_get(t, "/nonexistent/x.png", 30, 30, 0, &pic) && !tvlogo_busy(t), "no logo from a broken or a missing file");
            CHECK(!tvlogo_get(t, "ftp://example.org/x.png", 30, 30, 0, &pic) && !tvlogo_get(t, "", 30, 30, 0, &pic) && !tvlogo_busy(t), "only http(s) is fetched");
            CHECK(!tvlogo_get(t, "http://127.0.0.1:9/logo.png", 30, 30, 1000, &pic) && tvlogo_busy(t), "an address is queued");
            tvlogo_poll(t, 1000 + 6000);                    /* not asked for again in 5 s: let go, not fetched */
            CHECK(!tvlogo_busy(t), "a logo no longer shown is not fetched");
            tvlogo_free(t);
            unlink(ppm);
            unlink(broken);
            rmdir(dir);
        }
    }
    {   /* the programme guide: ERR's JSON, XMLTV (times, entities, the hours kept), gzip, the index, finding a channel */
        struct tv_sched sc;
        CHECK(tvepg_parse_err("{\"apiVersion\":\"2.0\",\"data\":[{\"startTime\":2000,\"endTime\":3000,\"programName\":\"B\",\"lead\":\"two\\nlines\"},"
                              "{\"startTime\":1000,\"endTime\":2000,\"programName\":\"A\",\"lead\":\"\"},{\"startTime\":3000,\"programName\":\"C\"},"
                              "{\"startTime\":0,\"programName\":\"bad\"}]}", &sc) && sc.n == 3, "ERR's schedule (%d)", sc.n);
        CHECK(sc.n == 3 && !strcmp(sc.v[0].title, "A") && !strcmp(sc.v[1].desc, "two lines") && sc.v[2].stop == 4800, "sorted, a lead in one line, an end made");
        CHECK(tvepg_now(&sc, 999) == -1 && tvepg_now(&sc, 1000) == 0 && tvepg_now(&sc, 2999) == 1 && tvepg_now(&sc, 4800) == -1, "the programme on the air");
        tvepg_sched_free(&sc);
        struct tv_sched none;
        CHECK(!tvepg_parse_err("<html>", &none) && !tvepg_parse_err("{\"error\":1}", &none), "not a schedule");
        CHECK(tvepg_parse_err("[{\"startTime\":100,\"endTime\":200,\"programName\":\"Reporteritund*\",\"contents\":[{\"heading\":\"Reporteritund. Majandus\","
                              "\"lead\":\"<p>R\xc3\xa4\xc3\xa4gime <b>BRICSist</b>.</p>\\n<p>Teine&nbsp;l\xc3\xb5ik &amp; l\xc3\xb5pp</p>\"}]},"
                              "{\"startTime\":200,\"endTime\":300,\"programName\":\"Sport\",\"contents\":[{\"heading\":\"Sport\",\"lead\":\"\"}]}]", &sc) &&
                  sc.n == 2, "a radio's day (%d)", sc.n);
        CHECK(sc.n == 2 && !strcmp(sc.v[0].desc, "Reporteritund. Majandus - R\xc3\xa4\xc3\xa4gime BRICSist. Teine l\xc3\xb5ik & l\xc3\xb5pp") && !sc.v[1].desc[0],
              "a radio's heading and its lead without HTML (%s)", sc.n ? sc.v[0].desc : "");
        tvepg_sched_free(&sc);
        CHECK(tvepg_xmltv_time("20261210042500 +0000") == 1796876700 && tvepg_xmltv_time("20261210062500 +0200") == 1796876700 &&
                  tvepg_xmltv_time("20261210012500 -0300") == 1796876700 && tvepg_xmltv_time("2026121") == -1, "XMLTV times");
        static const char xml[] =
            "<?xml version=\"1.0\"?>\n<tv generator-info-name=\"x\">\n"
            "<channel id=\"Das.Erste.de\"><display-name lang=\"de\">Das Erste</display-name><icon src=\"x\"/></channel>\n"
            "<channel id=\"3sat.de\"><display-name>3sat</display-name></channel>\n"
            "<programme start=\"20261210180000 +0000\" stop=\"20261210190000 +0000\" channel=\"3sat.de\">\n"
            "  <title lang=\"de\">Kultur &amp; Natur</title><sub-title>x</sub-title>\n  <desc lang=\"de\">Eine\tReise\\n\\nnach &#252;berall &#x263A;\n"
            " weiter</desc>\n</programme>\n"
            "<programme start=\"20261201000000 +0000\" stop=\"20261201010000 +0000\" channel=\"3sat.de\"><title>Old</title></programme>\n"
            "<programme start=\"20261220000000 +0000\" stop=\"20261220010000 +0000\" channel=\"3sat.de\"><title>Far</title></programme>\n"
            "<programme start=\"20261210190000 +0000\" stop=\"20261210200000 +0000\" channel=\"Das.Erste.de\"><title><![CDATA[Tagesschau]]></title></programme>\n"
            "</tv>\n";
        char *out = NULL;
        size_t outn = 0;
        FILE *mf = open_memstream(&out, &outn);
        long np = mf ? tvepg_xmltv_compact(xml, strlen(xml), mf, 1796940000 - 86400, 1796940000 + 86400) : -2;
        if (mf)
            fclose(mf);
        CHECK(np == 2, "XMLTV: the programmes of the hours kept (%ld)", np);
        CHECK(out && strstr(out, "C\tDas.Erste.de\tDas Erste\n") && strstr(out, "C\t3sat.de\t3sat\n"), "XMLTV channels: %s", out ? out : "");
        CHECK(out && strstr(out, "P\t3sat.de\t1796925600\t1796929200\tKultur & Natur\tEine Reise nach \xc3\xbc" "berall \xe2\x98\xba weiter\n"),
              "XMLTV programme: %s", out ? out : "");
        CHECK(out && strstr(out, "\tTagesschau\t\n") && !strstr(out, "Old") && !strstr(out, "Far"), "CDATA, the hours");
        free(out);
        FILE *nf = fopen("/dev/null", "w");
        CHECK(nf && tvepg_xmltv_compact("<html><body>no</body></html>", 28, nf, 0, 1) == -1, "not XMLTV");
        if (nf)
            fclose(nf);
        uint8_t gz[64] = { 0x1f, 0x8b, 8, 8, 0, 0, 0, 0, 0, 3, 'x', '.', 'x', 'm', 'l', 0, 1, 5, 0, 0xfa, 0xff, 'h', 'e', 'l', 'l', 'o', 0, 0, 0, 0, 5, 0, 0, 0 };
        size_t gl = 0;
        char *un = tvepg_gunzip(gz, 34, 100, &gl);          /* (a stored block, with a file name in the header) */
        CHECK(un && gl == 5 && !strcmp(un, "hello"), "gunzip");
        free(un);
        CHECK(!tvepg_gunzip(gz, 34, 4, &gl) && !tvepg_gunzip((const uint8_t *)"plain text that is long", 23, 100, &gl), "gunzip: too big, not gzip");
        char names[8][48];
        const char *html = "<a href=\"epg_ripper_DE1.xml.gz\">epg_ripper_DE1.xml.gz</a> <a href=\"epg_ripper_DELUXEMUSIC1.xml.gz\"> epg_ripper_IN1.xml.gz "
                           "epg_ripper_IN4.xml.gz epg_ripper_US_LOCALS1.xml.gz epg_ripper_US2.xml.gz";
        CHECK(tvepg_index_files(html, "de", names, 8) == 1 && !strcmp(names[0], "epg_ripper_DE1.xml.gz"), "the index: one German file");
        CHECK(tvepg_index_files(html, "in", names, 8) == 2 && !strcmp(names[1], "epg_ripper_IN4.xml.gz"), "the index: two Indian files");
        CHECK(tvepg_index_files(html, "us", names, 8) == 1 && tvepg_index_files(html, "ee", names, 8) == 0, "the index: US, none for Estonia");
        char cc[3];
        CHECK(tvepg_country("Nelonen.fi@SD", cc) && !strcmp(cc, "fi") && tvepg_country("3sat.de", cc) && !strcmp(cc, "de") &&
                  !tvepg_country("Nothing", cc) && !tvepg_country("A.abc@HD", cc), "the country of a guide id");
        char nb[32];
        tvepg_norm("Das.Erste-HD 2", nb, sizeof(nb));
        CHECK(!strcmp(nb, "daserstehd2"), "normalised names (%s)", nb);
        struct tv_list ee = { 0 };
        tvlist_estonia(&ee);
        CHECK(ee.n > 4 && tvepg_err_name(&ee.v[0]) && !strcmp(tvepg_err_name(&ee.v[0]), "etv") && !strcmp(tvepg_err_name(&ee.v[2]), "etvpluss") &&
                  !tvepg_err_name(&ee.v[3]), "ERR's schedule names");
        CHECK(!strcmp(tvepg_err_radio_name(&ee.v[3]), "vikerraadio") && !strcmp(tvepg_err_radio_name(&ee.v[4]), "raadio2") &&
                  !strcmp(tvepg_err_radio_name(&ee.v[7]), "raadiotallinn") && !tvepg_err_radio_name(&ee.v[8]) && !tvepg_err_radio_name(&ee.v[0]), "ERR's radio schedule names");
        struct tv_channel opus = ee.v[3];
        opus.url = (char *)"http://icecast.err.ee/vikerraadio.opus";
        CHECK(tvepg_err_radio_name(&opus) && !strcmp(tvepg_err_radio_name(&opus), "vikerraadio"), "an ERR radio from radio-browser");
        tvlist_free(&ee);
    }
    {   /* subtitles: ERR's playlists and WebVTT segments, the master cut to one picture and one sound */
        static const char master[] =
            "#EXTM3U\n#EXT-X-VERSION:7\n"
            "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aud\",LANGUAGE=\"et\",NAME=\"Estonian\",DEFAULT=YES,AUTOSELECT=YES,CHANNELS=\"2\",URI=\"etv-audio_est=1.m3u8?id=7\"\n"
            "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aud\",LANGUAGE=\"ru\",NAME=\"Russian\",AUTOSELECT=YES,URI=\"etv-audio_rus=1.m3u8?id=7\"\n"
            "#EXT-X-MEDIA:TYPE=SUBTITLES,GROUP-ID=\"textstream\",LANGUAGE=\"et\",NAME=\"Estonian, \\\"made\\\"\",DEFAULT=YES,URI=\"etv-text_est=8000.m3u8?id=7\"\n"
            "#EXT-X-MEDIA:TYPE=SUBTITLES,GROUP-ID=\"textstream\",LANGUAGE=\"ru\",NAME=\"Russian\",URI=\"etv-text_rus=8000.m3u8?id=7\"\n"
            "#EXT-X-MEDIA:TYPE=SUBTITLES,GROUP-ID=\"textstream\",NAME=\"textstream_und\",URI=\"etv-text_und=8000.m3u8?id=7\"\n"
            "#EXT-X-STREAM-INF:BANDWIDTH=743000,CODECS=\"mp4a.40.2,avc1.42E00D\",RESOLUTION=320x180,AUDIO=\"aud\",SUBTITLES=\"textstream\"\n"
            "etv-video=454400.m3u8?id=7\n"
            "#EXT-X-STREAM-INF:BANDWIDTH=3665000,CODECS=\"mp4a.40.2,avc1.640028\",RESOLUTION=1920x1080,AUDIO=\"aud\",SUBTITLES=\"textstream\"\n"
            "etv-video=3110800.m3u8?id=7\n";
        const char *base = "https://live.err.ee/live/etv.m3u8";
        static char cut[4096];
        CHECK(tvlist_hls_cut(master, base, true, NULL, cut, sizeof(cut)) && strstr(cut, "https://live.err.ee/live/etv-video=3110800.m3u8?id=7\n") &&
                  strstr(cut, "URI=\"https://live.err.ee/live/etv-audio_est=1.m3u8?id=7\"") && strstr(cut, "RESOLUTION=1920x1080") && !strstr(cut, "rus"),
              "the master cut to the best picture and the default sound: %s", cut);
        CHECK(tvlist_hls_cut(master, base, false, "rus", cut, sizeof(cut)) && strstr(cut, "video=454400") && strstr(cut, "audio_rus"),
              "the lightest picture and the Russian sound");
        CHECK(!tvlist_hls_cut("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1\nv.m3u8\n", base, true, NULL, cut, sizeof(cut)), "a master with the sound in its picture is not cut");
        struct tv_subtrack st[8];
        int ns = tvlist_hls_subs(master, base, st, 8);
        CHECK(ns == 3 && !strcmp(st[0].lang, "et") && !strcmp(st[0].uri, "https://live.err.ee/live/etv-text_est=8000.m3u8?id=7") && !strcmp(st[1].lang, "ru") &&
                  !st[2].lang[0] && !strcmp(st[2].name, "textstream_und"),
              "the subtitle renditions (%d)", ns);
        struct tv_channel etv = { .kind = TV_TV, .name = "ETV", .url = (char *)base };
        char l[8];
        sub_lang(&etv, &st[2], l, sizeof(l));
        CHECK(!strcmp(l, "et"), "ERR's rendition without a language is Estonian: %s", l);
        struct tv_subtrack rus = { .lang = "rus" };
        sub_lang(&etv, &rus, l, sizeof(l));
        CHECK(!strcmp(l, "ru") && tvlist_same_lang("et-EE", "est") && !tvlist_same_lang("et", "en"), "language codes");
        char ou[64] = "https://sb.err.ee/live/etv2.m3u8", other[64] = "https://sb.err.ee/live/etv2.m3u8?x", r4[64] = "https://sb.err.ee/live/r4.m3u8";
        CHECK(tvlist_err_new_url(ou, sizeof(ou)) && !strcmp(ou, "https://live.err.ee/live/etv2.m3u8") && !tvlist_err_new_url(other, sizeof(other)) &&
                  !tvlist_err_new_url(r4, sizeof(r4)) && !tvlist_err_new_url(ou, sizeof(ou)),
              "ERR's old address of a channel is written anew: %s", ou);
        struct tv_channel moved = { .url = ou, .id = "" };
        CHECK(tvepg_err_name(&moved) && !strcmp(tvepg_err_name(&moved), "etv2"), "the guide knows ERR's new address");
        char v[64];
        CHECK(tvlist_hls_attr("#EXT-X-MEDIA:TYPE=SUBTITLES,NAME=\"a, b\",LANGUAGE=et", "LANGUAGE", v, sizeof(v)) && !strcmp(v, "et") &&
                  tvlist_hls_attr("#EXT-X-MEDIA:NAME=\"a, b\",X=1", "NAME", v, sizeof(v)) && !strcmp(v, "a, b") &&
                  !tvlist_hls_attr("#EXT-X-MEDIA:XNAME=1", "NAME", v, sizeof(v)),
              "playlist attributes");

        static const char pl[] = "#EXTM3U\n#EXT-X-VERSION:7\n#EXT-X-MEDIA-SEQUENCE:935894329\n#EXT-X-TARGETDURATION:2\n"
                                 "#EXT-X-PROGRAM-DATE-TIME:2026-12-10T15:38:30.729333Z\n"
                                 "#EXTINF:1.92, no desc\nhls/etv-text_und=8000-935894329.webvtt\n#EXTINF:1.92, no desc\nhls/etv-text_und=8000-935894330.webvtt\n"
                                 "#EXTINF:1.92, no desc\nhls/etv-text_und=8000-935894331.webvtt\n";
        struct tvsubs_seg seg[2];
        double target;
        int ng = tvsubs_parse_playlist(pl, "https://live.err.ee/live/etv-text_und=8000.m3u8?id=7", seg, 2, &target, 0);
        double t0 = 1796917110.729333;
        CHECK(ng == 2 && target == 2 && seg[0].seq == 935894330 && seg[1].seq == 935894331 && fabs(seg[1].pdt - (t0 + 3.84)) < 1e-3 &&
                  !strcmp(seg[1].uri, "https://live.err.ee/live/hls/etv-text_und=8000-935894331.webvtt"),
              "a subtitle playlist: its last two segments (%d)", ng);
        struct tvsubs_seg seg2[2];
        ng = tvsubs_parse_playlist(pl, "https://live.err.ee/live/etv-text_und=8000.m3u8?id=7", seg2, 2, &target, t0 + 1.0);
        CHECK(ng == 2 && seg2[0].seq == 935894329 && seg2[1].seq == 935894330, "the segments from a time on (%d, %lld)", ng, ng ? seg2[0].seq : 0);
        ng = tvsubs_parse_playlist(pl, "https://live.err.ee/live/etv-text_und=8000.m3u8?id=7", seg2, 2, &target, t0 + 3.9);
        CHECK(ng == 1 && seg2[0].seq == 935894331, "from a time near the end (%d)", ng);
        CHECK(fabs(tvsubs_pdt("2026-12-10T17:38:30.5+02:00") - (t0 - 0.229333)) < 1e-3 && tvsubs_pdt("yesterday") == 0, "a date of the playlist");
        char g[256];
        CHECK(tvsubs_guess_uri(seg[1].uri, 935894331, 935894400, g, sizeof(g)) && !strcmp(g, "https://live.err.ee/live/hls/etv-text_und=8000-935894400.webvtt") &&
                  !tvsubs_guess_uri("https://x/seg.vtt?n=935894331", 935894331, 1, g, sizeof(g)) && !tvsubs_guess_uri("https://x/a8000.vtt", 800, 1, g, sizeof(g)),
              "the next segment's address: %s", g);

        static const char vtt[] = "WEBVTT\nX-TIMESTAMP-MAP=MPEGTS:492339655,LOCAL:00:00:00.000\n\n"
                                  "NOTE a note\n00:00:00.000 --> 00:00:01.000\n\n"
                                  "4040087666\n00:00:00.000 --> 00:00:01.920 position:41% line:80% size:57% align:center\nS\xc3\xb5ites <i>Pri\xc5\xa1tinast</i> &amp; umbes\n10 kilomeetrit v\xc3\xa4lja,\n\n"
                                  "17\n00:01.500 --> 00:01.920 line:72%\n-\n\n";
        struct tv_cue cue[8];
        int nc = tvsubs_parse_vtt(vtt, t0, cue, 8);
        CHECK(nc == 1 && !strcmp(cue[0].text, "S\xc3\xb5ites Pri\xc5\xa1tinast & umbes\n10 kilomeetrit v\xc3\xa4lja,") && cue[0].line == 80 &&
                  fabs(cue[0].t0 - t0) < 1e-6 && fabs(cue[0].t1 - (t0 + 1.92)) < 1e-6 && fabs(cue[0].m0 - 492339655 / 90000.0) < 1e-6,
              "a WebVTT segment: its cue, tags and entities away, a NOTE and a dash left out (%d)", nc);
        struct tv_cue list[4];
        int n = 0;
        n = tvsubs_merge(list, n, 4, &cue[0]);
        struct tv_cue next = cue[0];
        next.t0 += 1.92;
        next.t1 += 1.92;
        next.m0 += 1.92;
        next.m1 += 1.92;
        next.track = 1;
        n = tvsubs_merge(list, n, 4, &next);
        CHECK(n == 1 && fabs(list[0].t1 - (t0 + 3.84)) < 1e-6 && fabs(list[0].m1 - list[0].m0 - 3.84) < 1e-6 && list[0].track == 0,
              "the pieces of a cue over two segments are one");
        next.t0 += 30;
        next.t1 += 30;
        next.m0 += 30;
        next.m1 += 30;
        n = tvsubs_merge(list, n, 4, &next);
        CHECK(n == 2, "the same words later are another cue");
    }
    {   /* reminders: when they fire, the words, the file */
        char dir[] = "/tmp/mellagui-tv-remind-XXXXXX";
        if (mkdtemp(dir)) {
            char *old = getenv("XDG_CONFIG_HOME") ? strdup(getenv("XDG_CONFIG_HOME")) : NULL;
            setenv("XDG_CONFIG_HOME", dir, 1);
            struct tv_reminders r = { 0 };
            CHECK(!tvremind_load(&r) && r.n == 0 && r.lead == 5, "no reminders yet, 5 minutes before");
            int64_t t0 = 1796929200;                        /* 10.12.2026 20:00 UTC+2... (the words use the local time) */
            CHECK(tvremind_toggle(&r, TV_TV, "ETV2", "https://sb.err.ee/live/etv2.m3u8", t0, t0 + 3600, "Film\tnight") && r.n == 1, "a reminder is set");
            CHECK(tvremind_toggle(&r, TV_RADIO, "Vikerraadio", "https://icecast.err.ee/vikerraadiokorge.mp3", t0 + 7200, t0 + 7500, "News") && r.n == 2, "two");
            CHECK(tvremind_due(&r, t0 - 301) == -1 && tvremind_due(&r, t0 - 300) == 0 && tvremind_next(&r, t0 - 1000) == t0 - 300, "it fires 5 minutes before");
            char title[200], body[400];
            tvremind_text(&r.v[0], t0 - 300, title, sizeof(title), body, sizeof(body));
            CHECK(!strncmp(title, "ETV2 at ", 8) && !strcmp(body, "Film\tnight starts in 5 minutes."), "the card: %s / %s", title, body);
            tvremind_text(&r.v[0], t0 - 59, title, sizeof(title), body, sizeof(body));
            CHECK(!strcmp(body, "Film\tnight starts in 1 minute."), "one minute: %s", body);
            tvremind_text(&r.v[0], t0 + 600, title, sizeof(title), body, sizeof(body));
            CHECK(!strncmp(body, "Film\tnight started at ", 22), "a late one: %s", body);
            r.v[0].fired = true;
            CHECK(tvremind_due(&r, t0) == -1 && tvremind_next(&r, t0) == t0 + 7200 - 300 && tvremind_pending(&r, t0), "a fired one waits no more");
            r.lead = 15;
            CHECK(tvremind_save(&r), "the reminders cannot be written");
            struct tv_reminders r2 = { 0 };
            CHECK(tvremind_load(&r2) && r2.n == 2 && r2.lead == 15 && r2.v[0].fired && !r2.v[1].fired && r2.v[1].kind == TV_RADIO &&
                      !strcmp(r2.v[0].title, "Film night") && !strcmp(r2.v[1].chan, "Vikerraadio") && r2.v[1].stop == t0 + 7500, "the file read back");
            CHECK(tvremind_due(&r2, t0 + 7200 - 900) == 1, "lead 15 minutes");
            CHECK(!tvremind_prune(&r2, t0 + 3599) && r2.n == 2 && tvremind_prune(&r2, t0 + 3600) && r2.n == 1 && !tvremind_pending(&r2, t0 + 7500),
                  "an ended programme's reminder goes");
            CHECK(!tvremind_toggle(&r2, TV_RADIO, "Vikerraadio", "https://icecast.err.ee/vikerraadiokorge.mp3", t0 + 7200, t0 + 7500, "News") && r2.n == 0,
                  "a reminder is taken away");
            tvremind_free(&r);
            tvremind_free(&r2);
            char p[PATH_MAX];
            tvconf_path(p, sizeof(p), "tv-reminders");
            unlink(p);
            snprintf(p, sizeof(p), "%s/mellagui", dir);
            rmdir(p);
            rmdir(dir);
            if (old) {
                setenv("XDG_CONFIG_HOME", old, 1);
                free(old);
            } else {
                unsetenv("XDG_CONFIG_HOME");
            }
        }
    }
    /* a stream made on the spot: the picture and the sound come, in step */
    if (ffpipe_ffmpeg_path()) {
        char tdir[] = "/tmp/mellagui-tv-play-XXXXXX", file[PATH_MAX];
        if (mkdtemp(tdir)) {
            snprintf(file, sizeof(file), "%s/t.ts", tdir);
            char cmd[PATH_MAX + 400];
            snprintf(cmd, sizeof(cmd), "'%s' -hide_banner -loglevel error -nostdin -f lavfi -i testsrc=size=320x240:rate=25 -f lavfi -i sine=frequency=440:sample_rate=44100 "
                     "-t 2 -c:v mpeg2video -c:a mp2 -y '%s'", ffpipe_ffmpeg_path(), file);
            if (system(cmd) == 0) {
                struct tvplay_req r = { .url = file, .video = true, .w = 160, .h = 90, .player = -1, .volume = 100 };
                struct tvplay *p = tvplay_open(&r, err, sizeof(err));
                CHECK(p, "tvplay_open: %s", err);
                int64_t t0 = now_ms();
                while (p && tvplay_state(p) <= TVP_PLAYING && now_ms() - t0 < 10000) {
                    struct pollfd pf[TVPLAY_NPOLL];
                    int timeout = 50, n = tvplay_poll(p, pf, now_ms(), &timeout);
                    poll(pf, (nfds_t)n, timeout);
                    tvplay_pump(p, now_ms());
                }
                if (p) {
                    const struct tvplay_info *i2 = tvplay_info(p);
                    CHECK(tvplay_state(p) == TVP_ENDED, "the stream did not end by itself: %d %s", tvplay_state(p), tvplay_error(p));
                    CHECK(tvplay_frames(p) >= 30 && tvplay_frames(p) <= 51, "pictures shown: %u", tvplay_frames(p));
                    CHECK(tvplay_audio_seconds(p) > 1.5 && tvplay_audio_seconds(p) < 2.5, "sound: %.2f s", tvplay_audio_seconds(p));
                    CHECK(i2->src_w == 320 && i2->src_h == 240 && i2->has_video && i2->has_audio, "info %dx%d", i2->src_w, i2->src_h);
                    CHECK(now_ms() - t0 >= 1700, "it played at its own pace (%lld ms)", (long long)(now_ms() - t0));
                    tvplay_close(p);
                }
                /* a sound file played as TV: the picture is given up, the sound plays */
                snprintf(cmd, sizeof(cmd), "'%s' -hide_banner -loglevel error -nostdin -f lavfi -i sine=frequency=440 -t 1 -c:a mp2 -y '%s/s.mp2'", ffpipe_ffmpeg_path(), tdir);
                if (system(cmd) == 0) {
                    char sfile[PATH_MAX + 8];
                    snprintf(sfile, sizeof(sfile), "%s/s.mp2", tdir);
                    r.url = sfile;
                    p = tvplay_open(&r, err, sizeof(err));
                    t0 = now_ms();
                    while (p && tvplay_state(p) <= TVP_PLAYING && now_ms() - t0 < 10000) {
                        struct pollfd pf[TVPLAY_NPOLL];
                        int timeout = 50, n = tvplay_poll(p, pf, now_ms(), &timeout);
                        poll(pf, (nfds_t)n, timeout);
                        tvplay_pump(p, now_ms());
                    }
                    CHECK(p && tvplay_state(p) == TVP_ENDED && !tvplay_info(p)->has_video && tvplay_audio_seconds(p) > 0.8, "a sound file as TV: %d %.2f %s",
                          p ? (int)tvplay_state(p) : -1, tvplay_audio_seconds(p), p ? tvplay_error(p) : err);
                    tvplay_close(p);
                    unlink(sfile);
                }
                /* nothing there */
                r.url = "/nonexistent/stream.ts";
                p = tvplay_open(&r, err, sizeof(err));
                t0 = now_ms();
                while (p && tvplay_state(p) <= TVP_PLAYING && now_ms() - t0 < 10000) {
                    struct pollfd pf[TVPLAY_NPOLL];
                    int timeout = 50, n = tvplay_poll(p, pf, now_ms(), &timeout);
                    poll(pf, (nfds_t)n, timeout);
                    tvplay_pump(p, now_ms());
                }
                CHECK(p && tvplay_state(p) == TVP_FAILED && strstr(tvplay_error(p), "No such file"), "a missing file: '%s'", p ? tvplay_error(p) : err);
                tvplay_close(p);
            }
            unlink(file);
            rmdir(tdir);
        }
    }
    printf("mellagui-tv selftest %s\n", bad ? "FAILED" : "ok");
    return bad ? 1 : 0;
}

/* ================================================================ main ================================================================ */

int main(int argc, char **argv)
{
    wlwin_hidpi();
    lm_theme_load_env();
    signal(SIGPIPE, SIG_IGN);
    int win_w = 1180, win_h = 640;
    const char *start_url = NULL;
    for (int i = 1; i < argc; i++) {
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(argv[i], "--selftest"))
            return selftest();
        if (!strcmp(argv[i], "--cast-find")) {
            struct tvcast_find f = { 0 };
            struct tvcast_dev dev[TVCAST_DEVS];
            int n = 0;
            if (!tvcast_find_start(&f))
                return 1;
            while (!tvcast_find_poll(&f, dev, TVCAST_DEVS, &n)) {
                struct pollfd pf = { .fd = f.fd, .events = POLLIN };
                poll(&pf, 1, 200);
            }
            for (int k = 0; k < n; k++)
                printf("%s:%d  %s\n", dev[k].ip, dev[k].port, dev[k].name);
            return n ? 0 : 1;
        }
        if (!strcmp(argv[i], "--reminders"))               /* the reminders without a window (started when the window closes) */
            return tvremind_daemon();
        if (!strcmp(argv[i], "--size") && v && sscanf(v, "%dx%d", &win_w, &win_h) == 2 && win_w >= 400 && win_h >= 300) {
            i++;
        } else if (argv[i][0] != '-' && !start_url) {
            start_url = argv[i];
        } else {
            fprintf(stderr, "usage: mellagui-tv [URL] [--size WxH] | --cast-find | --reminders | --selftest\n");
            return 2;
        }
    }
    g_dump = getenv("MELLAGUI_TV_DUMP");
    static struct app a;
    a.hover = a.row_hover = a.star_hover = a.sb_grab = -1;
    a.fdrag = -1;
    a.chip_hot = -1;
    a.guide_grab = -1;
    a.help_hover = a.help_down = -1;
    struct tv_list last = { 0 };                            /* the channel played last (whole: a world list's or a search's may not be here yet) */
    tvconf_load(&a.conf, &a.list[TAB_FAV], &last);
    tvlist_group_sort(&a.list[TAB_FAV]);
    tvlist_estonia(&a.list[TAB_EE]);
    bool moved = tvlist_err_new_url(a.conf.last, sizeof(a.conf.last));
    if (last.n) {
        char nu[1100];
        snprintf(nu, sizeof(nu), "%s", last.v[0].url);
        char *u = tvlist_err_new_url(nu, sizeof(nu)) ? strdup(nu) : NULL;
        if (u) {
            free(last.v[0].url);
            last.v[0].url = u;
        }
    }
    for (int i = 0; i < a.list[TAB_FAV].n; i++) {          /* a favourite starred before ERR's channels had logos gets theirs */
        struct tv_channel *f = &a.list[TAB_FAV].v[i];
        char nu[1100];
        snprintf(nu, sizeof(nu), "%s", f->url);
        char *u = tvlist_err_new_url(nu, sizeof(nu)) ? strdup(nu) : NULL;
        if (u) {                                            /* (ERR's old address: the one with subtitles) */
            free(f->url);
            f->url = u;
            moved = true;
        }
        int e = tvlist_find_url(&a.list[TAB_EE], f->url);
        char *logo = e >= 0 && !f->logo[0] ? strdup(a.list[TAB_EE].v[e].logo) : NULL;
        if (logo) {
            free(f->logo);
            f->logo = logo;
        }
    }
    if (moved)
        tvconf_save(&a.conf, &a.list[TAB_FAV], &last);
    a.logos = tvlogo_new(getenv("MELLAGUI_TV_LOGOS"));
    a.epg = tvepg_new();
    a.guide_pick = -1;
    a.guide_bell.i = -1;
    a.subs = tvsubs_new(getenv("MELLAGUI_TV_SUBS_DIR"));
    tvbroken_load(&a.broken, getenv("MELLAGUI_TV_BROKEN"));
    tvremind_stop_daemon();                                 /* (the window fires the reminders now) */
    tvremind_load(&a.rem);
    bool rmoved = false;
    for (int i = 0; i < a.rem.n; i++)
        rmoved |= tvlist_err_new_url(a.rem.v[i].url, sizeof(a.rem.v[i].url));
    if (tvremind_prune(&a.rem, (int64_t)time(NULL)) || rmoved)
        tvremind_save(&a.rem);
    wlrail_init(&a.ran);
    wlhelp_init(&a.help, TV_HELP, WLHELP_N(TV_HELP));
    static const struct wlwin_ops ops = { .paint = paint, .global = global_event, .pointer = pointer_event, .keyboard = keyboard_event, .menu = menu_event, .look = look_event };
    if (wlwin_connect(&a.win, "mellagui-tv", &ops, &a) < 0)
        return 1;
    if (wlwin_open(&a.win, "Television", "mellagui.tv", win_w, win_h, 760, 420) < 0)
        return 1;
    wlclip_attach(&a.clip, &a.win);
    a.tab = -1;
    set_tab(&a, LM_CLAMP(a.conf.tab, 0, TAB_N - 1));
    if (start_url) {                                        /* a URL of the command line: a channel of its own */
        struct tv_list one = { 0 };
        for (int t = 0; t < TAB_N && !one.n; t++) {           /* a channel of the lists keeps its name */
            int i = tvlist_find_url(&a.list[t], start_url);
            if (i >= 0)
                tvlist_copy_one(&one, &a.list[t].v[i]);
        }
        const char *slash = strrchr(start_url, '/');
        bool sound = ffaudio_name_is_audio(start_url) || strstr(start_url, "icecast") || strstr(start_url, ".mp3") || strstr(start_url, ".aac");
        if (!one.n)
            tvlist_add(&one, sound ? TV_RADIO : TV_TV, slash && slash[1] ? slash + 1 : start_url, start_url, "", "", "");
        if (one.n)
            play(&a, &one.v[0]);
        tvlist_free(&one);
    } else if (a.conf.resume && a.conf.last[0]) {           /* what played when the window closed plays again */
        int e = last.n ? -1 : tvlist_find_url(&a.list[TAB_EE], a.conf.last);
        int f = last.n || e >= 0 ? -1 : tvlist_find_url(&a.list[TAB_FAV], a.conf.last);   /* (a file of before "now = ": ERR's or a favourite) */
        const struct tv_channel *c = last.n ? &last.v[0] : e >= 0 ? &a.list[TAB_EE].v[e] : f >= 0 ? &a.list[TAB_FAV].v[f] : NULL;
        if (c)
            play(&a, c);
    }
    tvlist_free(&last);
    while (a.win.running) {
        if (!wlwin_step(&a.win, 0))
            break;
        tick(&a);
        struct wlrail L;
        rails(&a, &L);
        int timeout = wlrail_loop(&a.win, &a.ran, &L, a.hover, -1);
        int64_t now = now_ms();
        struct pollfd pf[4 + TVPLAY_NPOLL];
        pf[0] = (struct pollfd){ .fd = wlc_fd(a.win.c), .events = POLLIN };
        int n = 1 + tvplay_poll(a.pl, pf + 1, now, &timeout);
        if (tvcast_poll(a.cast, pf + n, now, &timeout))
            n++;
        if (a.cast_find.pid)
            pf[n++] = (struct pollfd){ .fd = a.cast_find.fd, .events = POLLIN };
        int64_t wake[2] = { a.retry_at, a.osd_until };
        for (int k = 0; k < 2; k++)
            if (wake[k]) {
                int left = (int)LM_MAX(1, wake[k] - now);
                timeout = timeout < 0 || timeout > left ? left : timeout;
            }
        if (a.master.pid || a.wtv.pid || searching_online(&a) || a.digits || tvlogo_busy(a.logos) || tvepg_busy(a.epg))
            timeout = timeout < 0 || timeout > 100 ? 100 : timeout;
        int to_minute = (int)(60000 - (int64_t)time(NULL) % 60 * 1000) + 50;   /* the programmes on the air change on the minute */
        timeout = timeout < 0 || timeout > to_minute ? to_minute : timeout;
        int st = tvsubs_timeout(a.subs, now_ms());
        if (st >= 0)
            timeout = timeout < 0 || timeout > st ? st : timeout;
        int64_t rn = tvremind_next(&a.rem, (int64_t)time(NULL));
        if (rn) {                                           /* (a reminder's time) */
            int left = (int)LM_MIN(60000, LM_MAX(0, (rn - (int64_t)time(NULL)) * 1000) + 20);
            timeout = timeout < 0 || timeout > left ? left : timeout;
        }
        if (a.win.redraw && a.win.configured && !a.win.buffer_busy)
            timeout = 0;
        poll(pf, (nfds_t)n, timeout);
    }
    stop_stream(&a);
    if (a.cast) {
        a.conf.resume = false;                              /* it played on a TV: the next window does not start it on this computer */
        tvcast_close(a.cast);
    }
    tvcast_find_cancel(&a.cast_find);
    tvfetch_cancel(&a.wtv);
    for (int i = 0; i < 3; i++)
        tvfetch_cancel(&a.radio[i]);
    conf_save(&a);
    wlwin_destroy(&a.win);
    if (tvremind_pending(&a.rem, (int64_t)time(NULL)))     /* reminders wait: a process without a window fires them */
        tvremind_spawn_daemon();
    tvremind_free(&a.rem);
    tvsubs_free(a.subs);
    tvbroken_free(&a.broken);
    tvlogo_free(a.logos);
    tvepg_free(a.epg);
    for (int t = 0; t < TAB_N; t++)
        tvlist_free(&a.list[t]);
    tvlist_free(&a.now);
    tvlist_free(&a.menu_copy);
    free(a.vis);
    free(a.scaled);
    free(a.side_px);
    return 0;
}
