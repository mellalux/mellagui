/*
 * mellagui-gadget - the desktop gadgets, each one a program of its own (the compositor starts them when they are switched on).
 *
 *   mellagui-gadget clipboard   the clipboard history (newest first; click = use, x = forget, arrows page, trash = forget all)
 *   mellagui-gadget mixer       the volume mixer (master, output, one slider per playing application)
 *   mellagui-gadget system      CPU, memory, temperature, fan speed and the device
 *   mellagui-gadget smart       the devices pinned in mellagui-smart (a switch, or open / stop / close for a blind)
 *   mellagui-gadget mail        the unread mail: what mellagui-mail's watcher keeps (mellagui-mail puts it on the desktop through gadgets/mail.conf; a click
 *                               on a letter opens it)
 *   mellagui-gadget stocks      the first stocks of mellagui-stocks' list: price, today's change and curve, and the holdings' day (stocks.c;
 *                               mellagui-stocks puts it on the desktop through gadgets/stocks.conf; a double click opens mellagui-stocks)
 *   mellagui-gadget weather     the weather now, the next hours and a warning (weather.c; mellagui-weather puts it on the desktop through
 *                               gadgets/weather.conf; a double click opens mellagui-weather)
 *
 * The window is a frameless card (app id mellagui.gadget.NAME, premultiplied ARGB so that the corners are round): the compositor puts it at the
 * bottom of the window stack on every workspace, docks the gadgets in a column at the top right until one is moved, and never gives it the keyboard
 * on a click. The card moves by its title bar and resizes by its edges: this program asks the compositor (xdg_toplevel.move / resize).
 *
 * The clipboard history comes from the compositor's private mellagui_settings_v1 (clip-0 .. clip-4: ten lines each, clip-count) and the card
 * answers with clip-use / clip-del / clip-clear. Super+C gives the card the keyboard: Up / Down / PageUp / PageDown / Home / End move the
 * cursor, Enter uses the entry, Delete forgets it, Shift+Delete forgets all, Esc gives the keyboard back (focus-back). The mixer, the system
 * monitor and the smart home card use the same modules the compositor had before (mixer.c, sysinfo.c, smarthome.c: child processes and /proc reads
 * from this program's loop).
 *
 * While the monitors are in standby (the setting `screen-off`) nobody sees a card: the mixer, the system monitor, the smart home card and a
 * text card stop their periodic work and look again at once when the picture is back (screen_apply).
 */
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "img.h"
#include "deskcard.h"
#include "gazering.h"
#include "tobii.h"
#include "audio.h"
#include "eq.h"
#include "eqspec.h"
#include "font.h"
#include "keymap.h"
#include "loop.h"
#include "metrics.h"
#include "mixer.h"
#include "protocol.h"
#include "smarthome.h"
#include "spotprice.h"
#include "stocks.h"
#include "sysinfo.h"
#include "theme.h"
#include "uikit.h"
#include "util.h"
#include "weather.h"
#include "wlc.h"
#include "wlrail.h"
#include "wlwin.h"
#include "wlsbar.h"
#include "../src/lang.h"

#define TITLE_H 26
#define ENTRY_H 36
#define PAD 8
#define DEL_W 26
#define BTN 20
#define BTN_GAP 4
#define EDGE 6
#define CLIP_MAX 50
#define CLIP_LEN 320            /* a text is cut to 120 bytes; a picture is "\x1f[image WxH]\t/its/file" */
#define THUMBS 12

enum kind { G_CLIP, G_MIXER, G_SYS, G_SMART, G_TEXT, G_WEATHER, G_MUSIC, G_PRICE, G_STOCKS, G_EQ, G_MAIL, G_EYES };

struct app {
    struct wlwin win;
    enum kind kind;
    struct lm_loop *loop;
    char on_all[512];                   /* the setting `gadget-desktop`: ",name,name," = the cards on every workspace */
    char zoom_text[512];                /* the setting `gadget-zoom` ("SEQ:name=pct,...": the last order for a glued stack) ... */
    int zoom_order;                     /* ... the number of the order we have dealt with ... */
    bool zoom_seen;                     /* ... and whether the first burst of settings (it carries an old order) is over */
    int zoom;                           /* the card's content scale in per cent (the card follows: a bigger zoom makes the card bigger) */
    int min_w0, min_h0;                 /* the smallest card at 100 % */
    double base_w, base_h;              /* the card's size at 100 % (so that steps up and down do not add rounding errors) ... */
    int exp_w, exp_h;                   /* ... and the size we asked for last: a different one means somebody else (the user, the compositor) resized it */
    char zname[40];                     /* gadget-NAME: the file that keeps the zoom */
    int want_reset;                     /* a double click on the title: `gadget-reset` goes out a few turns after the new (smaller) minimum size was committed */
    uint32_t settings;
    bool screen_off;                    /* the monitors are in standby (the setting `screen-off`) */
    struct gaze gaze;                   /* the drop of water where the eyes look (gazering.h) */
    int64_t gaze_ms;
    struct lm_rect ring_btn, cal_btn;
    bool bubble_wanted;                 /* the bubble was on when the card last ran: it starts once the tracker streams */
    bool locked;                        /* the screen is locked (the setting `locked`) */
    double px, py;
    bool in;                            /* the pointer is on the card */
    uint32_t title_ms;                  /* time of the last press on the title bar (a double click puts the card back) */
    /* clipboard */
    char chunk[5][3400];
    char text[CLIP_MAX][CLIP_LEN];
    struct clip_thumb {                     /* the pictures of the history, made small once */
        char path[CLIP_LEN];
        struct lm_image small, big;         /* at most 192x52 and 480x360; px NULL = it could not be read */
    } thumb[THUMBS];
    int thumb_next;
    int count;                          /* entries in the history */
    int top;                            /* first entry shown */
    int cursor;                         /* keyboard cursor (an index into the history), -1 = none */
    bool kbd;                           /* the card has the keyboard */
    int hover;                          /* 0 nothing, 1 up, 2 down, 3 clear, 10 + k = the x of the k-th drawn entry */
    /* mixer */
    struct lm_mixer *mixer;
    enum lm_mixer_part drag_part;
    int menu_kind;                      /* the open menu: 0 = zoom, 1 = the mixer's outputs (entries = the mixer's sinks in order, then the card profiles in prof_ids) */
    char profiles[1536];                /* the compositor's `audio-profiles` ("id|Card - Output;id|...") and `audio-profile` (the active id): the other outputs of the sound card */
    char profile[64];
    char prof_ids[4][64];               /* the profiles of the open outputs menu after the sinks */
    int nprof_ids, menu_nsinks;
    bool beep_wanted;                   /* a tick is due as soon as the new master volume is really set (the volume slider makes a sound) */
    int smart_drag;                 /* the smart card: the blind whose slider is being dragged, -1 = none */
    int smart_need;                 /* ... and the height that showed every row last time (the card grows when it gets more) */
    int drag_index;
    /* system */
    struct lm_sysinfo *sys;
    /* smart */
    struct lm_smart *smart;
    /* weather */
    struct wx *wx;
    int64_t wx_ms;                      /* when the cache was looked at last */
    uint32_t body_ms;                   /* time of the last press on the body (a double click opens mellagui-weather) */
    /* price: the electricity exchange's price (spotprice.h) */
    struct spot *sp;
    int64_t sp_ms;
    int sp_hover;                       /* the hour bar under the pointer (an index into the bars of the last paint), -1 */
    int sp_nbar, sp_nbar_last;          /* the bars being laid out, and those of the last paint (the hover's) */
    struct { int x, w; time_t t; double cents, fixed; bool planned; } sp_bar[72];
    int sp_chart_y0, sp_chart_y1;
    bool sp_settings;                   /* the card shows its settings */
    int sp_nbtn, sp_btn_hover;
    struct { struct lm_rect r; char name[16]; } sp_btn[16];
    struct { time_t from, to; char dev[40], code[40]; } sp_plan[32];   /* the price rules' runs (spotprice.h sp_plan_path) */
    int sp_nplan;
    time_t sp_plan_mtime, sp_names_mtime;
    off_t sp_plan_size, sp_names_size;
    char sp_names[2048];                /* "ID\tNAME\n" ... of the smart home's devices */
    char sp_foot[160];
    /* stocks: the list of mellagui-stocks (stocks.h) */
    struct stocks *st;
    int64_t st_ms;
    int st_rows;                        /* rows shown at the last paint */
    /* mail: the unread ones, as the watcher of mellagui-mail writes them ($XDG_RUNTIME_DIR/mellagui-mail-card) */
    struct {
        struct { int acct; uint32_t uid; char from[80], subject[160]; } row[48];
        int unseen[100];                /* the unread of each account */
        uint32_t col[100];              /* the colour marks of the accounts (0xRRGGBB, 0 = none), by their place in mail.conf */
        int n, unread, top;
        bool have, held;                 /* `held`: the scroll bar's thumb */
        int grab;
        int64_t ms, mtime_ns, spawned;
    } ml;
    /* music: what mellagui-music plays ($XDG_RUNTIME_DIR/mellagui-music.now and .cover.ppm) */
    struct {
        bool have;                      /* a player runs and said what it does */
        bool saved;                     /* no player, but the last session is remembered (music-session): its song shows, Play starts it */
        int64_t smtime_ns;
        off_t ssize;
        char state[16], title[400], artist[200], album[200], repeat[8];
        double length, pos;
        int64_t at;                     /* CLOCK_REALTIME ms of pos */
        int pid, cover, shuffle, queue;
        int64_t mtime_ns;
        off_t size;
        uint32_t *px;                   /* the cover (opaque XRGB), cw x ch */
        int cw, ch, cover_loaded;
        int64_t ms;
        int hover;                      /* the button under the pointer (MB_*), -1 */
        bool seeking;                   /* the time bar is being dragged */
        double seek_to;
    } mu;
    /* equalizer: the state of mellagui-equalizer (equalizer.conf), driven from here */
    struct {
        struct eq e;
        long long stamp;
        int hover;
        int64_t ms, spec_ms;
        struct eqspec *spec;            /* the level of the sound in the bands (the fireworks); NULL when asleep or there is no source */
        double last[EQ_BANDS];
        struct { float x, y, vx, vy, life; int band; } sparks[48];
        int nsparks;
    } eqc;
    /* eyes: what the eye tracker sees (tobii.h) */
    bool eyes_off;                      /* switched off with the card's button: the tracker is closed (kept in the file eyes-card.off) */
    struct lm_rect eyes_btn;
    char eyes_shown[96];                /* what the last paint showed (a card that looks the same is not painted again) */
    int64_t eyes_ms;
    /* text: the output of a program, shown in a card (mellagui-gadget text NAME ... -- PROGRAM ARGS) */
    char name[25];
    char title[48];
    char **cmd;                         /* argv of the program */
    uint32_t every_ms;
    struct lm_timer *tick;
    bool ticking;                       /* `tick` is armed */
    struct lm_proc *job;
    char out[16384];
    bool got;                           /* the program has answered at least once */
};

static struct app g_app;
static volatile sig_atomic_t g_refresh;                         /* SIGUSR1: ask the smart home again now (the tests) */

static volatile sig_atomic_t g_term;                            /* SIGTERM to a card that keeps a pid file: end the loop, take the file away */

static void on_usr1(int sig)
{
    (void)sig;
    g_refresh = 1;
}

static void on_term(int sig)
{
    (void)sig;
    g_term = 1;
}

/* For the tests: the state, in the words of the headless control socket's replies, in $MELLAGUI_GADGET_DUMP.NAME after every change. */
static int clip_slots_of(const struct app *a);
static const char *kind_name(enum kind k)
{
    if (k == G_TEXT)
        return g_app.name;
    if (k == G_WEATHER)
        return "weather";
    if (k == G_MUSIC)
        return "music";
    if (k == G_PRICE)
        return "price";
    if (k == G_STOCKS)
        return "stocks";
    if (k == G_EQ)
        return "equalizer";
    if (k == G_MAIL)
        return "mail";
    if (k == G_EYES)
        return "eyes";
    return k == G_CLIP ? "clipboard" : k == G_MIXER ? "mixer" : k == G_SYS ? "system" : "smart";
}

static void dump_state(struct app *a)
{
    const char *base = getenv("MELLAGUI_GADGET_DUMP");
    if (!base || !*base)
        return;
    char path[600], tmp[620];
    snprintf(path, sizeof(path), "%s.%s", base, kind_name(a->kind));
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    if (a->kind == G_CLIP) {
        fprintf(f, "ok n=%d gadget=1 top=%d slots=%d cursor=%d kbd=%d w=%d h=%d zoom=%d\n", a->count, a->top, clip_slots_of(a), a->cursor, a->kbd ? 1 : 0,
                a->win.bw, a->win.bh, a->zoom);
    } else if (a->kind == G_MIXER) {
        const struct lm_mixer_state *ms = lm_mixer_state(a->mixer);
        fprintf(f, "ok visible=1 backend=%s ready=%d volume=%d mute=%d streams=%d output=%s zoom=%d\n",
                ms->backend == LM_MIXER_PULSE ? "pulse" : ms->backend == LM_MIXER_WPCTL ? "wpctl" : ms->backend == LM_MIXER_ALSA ? "alsa" : "none",
                ms->ready ? 1 : 0, ms->volume, ms->mute ? 1 : 0, ms->nstreams, ms->output[0] ? ms->output : "-", a->zoom);
    } else if (a->kind == G_SYS) {
        const struct lm_sysinfo_state *ss = lm_sysinfo_state(a->sys);
        fprintf(f, "ok visible=1 ready=%d cpu=%d cores=%d mem=%d mem_total_kb=%ld swap=%d temp=%d load=%.2f hist=%d fans=%d fan=%d fan_max=%d\n", ss->ready ? 1 : 0, ss->cpu,
                ss->ncores, ss->mem_pct, ss->mem_total_kb, ss->swap_pct, ss->temp_c, ss->load1, ss->nhist, ss->fan.count,
                ss->fan.count ? ss->fan.rpm : -1, ss->fan.max_rpm);
        fprintf(f, "gpu present=%d name=%s|driver=%s|busy=%d|est=%d|freq=%d|max=%d|temp=%d|vram=%ld|vram_total=%ld\n", ss->gpu.present ? 1 : 0, ss->gpu.name, ss->gpu.driver,
                ss->gpu.busy, ss->gpu.busy_estimated ? 1 : 0, ss->gpu.freq_mhz, ss->gpu.freq_max_mhz, ss->gpu.temp_c, ss->gpu.vram_used_kb, ss->gpu.vram_total_kb);
        fprintf(f, "ok maker=%s|model=%s|cpu=%s|os=%s|kernel=%s|host=%s|uptime=%ld\n", ss->maker, ss->model, ss->cpu_model, ss->os_name, ss->kernel,
                ss->host, ss->uptime_s);
    } else if (a->kind == G_WEATHER) {
        char phen[48];
        double t = wx_temp_now(&a->wx->data, time(NULL), phen, sizeof(phen));
        fprintf(f, "weather place=%s temp=%.1f phen=%s hours=%d warnings=%d w=%d h=%d zoom=%d\nok\n", a->wx->place.name, t, phen[0] ? phen : "-", a->wx->data.nhour,
                a->wx->data.nwarn, a->win.bw, a->win.bh, a->zoom);
    } else if (a->kind == G_MUSIC) {
        void music_dump(struct app *, FILE *);
        music_dump(a, f);
    } else if (a->kind == G_EQ) {
        void eqc_dump(struct app *, FILE *);
        eqc_dump(a, f);
    } else if (a->kind == G_MAIL) {
        void mail_dump(struct app *, FILE *);
        mail_dump(a, f);
    } else if (a->kind == G_EYES) {
        void eyes_dump(struct app *, FILE *);
        eyes_dump(a, f);
    } else if (a->kind == G_STOCKS) {
        void stocks_dump(struct app *, FILE *);
        stocks_dump(a, f);
    } else if (a->kind == G_PRICE) {
        void price_dump(struct app *, FILE *);
        price_dump(a, f);
    } else if (a->kind == G_TEXT) {
        fprintf(f, "text name=%s got=%d w=%d h=%d zoom=%d\n", a->name, a->got ? 1 : 0, a->win.bw, a->win.bh, a->zoom);
        fputs(a->out, f);
        fprintf(f, "\nok\n");
    } else {
        const struct lm_smart_state *ms = lm_smart_state(a->smart);
        fprintf(f, "smart visible=1 ready=%d n=%d note=%s\n", ms->ready ? 1 : 0, ms->n, ms->note[0] ? ms->note : "-");
        for (int i = 0; i < ms->nscene; i++)
            fprintf(f, "scene %d %s state=%d name=%s ran=%d\n", i, ms->scene[i].id, ms->scene[i].state, ms->scene[i].name, ms->ran == i);
        for (int i = 0; i < ms->n; i++)
            fprintf(f, "item %d %s kind=%s online=%d on=%d percent=%d battery=%d dock=%s group=%d label=%s\n", i, ms->item[i].name,
                    ms->item[i].kind == LM_SMART_SWITCH ? "switch" : ms->item[i].kind == LM_SMART_BLIND ? "blind" : ms->item[i].kind == LM_SMART_VACUUM ? "vacuum" : "none",
                    ms->item[i].online ? 1 : 0, ms->item[i].on ? 1 : 0, ms->item[i].percent, ms->item[i].battery, ms->item[i].dock_code[0] ? ms->item[i].dock_code : "-",
                    ms->item[i].group_first ? ms->item[i].group_len : 0, ms->item[i].label[0] ? ms->item[i].label : "-");
        fprintf(f, "ok\n");
    }
    fclose(f);
    if (rename(tmp, path) < 0)
        unlink(tmp);
}

/* ---- small drawing helpers (the card is the whole window) ------------------------------------------------------------------------ */

static uint32_t veil_mix(int a)         /* the desktop's light touch on a dark card (hairlines, hovered rows) as an opaque colour */
{
    return lm_mix_rgb(lm_theme.card, lm_theme.veil, (double)a / 255.0);
}

static uint32_t over(uint32_t base, uint32_t top, int a)
{
    return lm_mix_rgb(base, top, (double)a / 255.0);
}

static void rr(struct wlwin *w, struct lm_rect r, int rad, uint32_t rgb)
{
    wlwin_round_fill(w, r.x, r.y, r.w, r.h, rad, rgb);
}

static void rect(struct wlwin *w, struct lm_rect r, uint32_t rgb)
{
    wlwin_fill(w, r.x, r.y, r.w, r.h, rgb);
}

static void text(struct wlwin *w, int x, int y, const char *s, uint32_t rgb)
{
    wlwin_text(w, x, y, s, 1, rgb, 0);
}

static void text_centered(struct wlwin *w, struct lm_rect r, const char *s, uint32_t rgb)
{
    int tw = lm_font_text_width(s);
    wlwin_text(w, r.x + (r.w - tw) / 2, r.y + (r.h - LM_FONT_H) / 2, s, 1, rgb, 0);
}

/* One line cut to `maxw` pixels, ending in ".." when it does not fit. */
static void text_fit(struct wlwin *w, int x, int y, const char *s, int maxw, uint32_t rgb)
{
    if (lm_font_text_width(s) <= maxw) {
        text(w, x, y, s, rgb);
        return;
    }
    char buf[256];
    int n = lm_font_fit(s, maxw - lm_font_text_width(".."));
    if (n < 0)
        n = 0;
    if (n > (int)sizeof(buf) - 4)
        n = (int)sizeof(buf) - 4;
    memcpy(buf, s, (size_t)n);
    strcpy(buf + n, "..");
    text(w, x, y, buf, rgb);
}

/* Up to `lines` lines of `s` wrapped at blanks to `maxw` pixels. */
static void text_wrap(struct wlwin *w, int x, int y, const char *s, int maxw, int lines, uint32_t rgb)
{
    for (int l = 0; l < lines && *s; l++) {
        int n = lm_font_fit(s, maxw), len = (int)strlen(s);
        if (n < len) {
            int cut = n;
            while (cut > 0 && s[cut] != ' ')
                cut--;
            if (cut > 0)
                n = cut;
        }
        if (n <= 0)
            n = len;
        char buf[256];
        int m = n < (int)sizeof(buf) - 1 ? n : (int)sizeof(buf) - 1;
        memcpy(buf, s, (size_t)m);
        buf[m] = 0;
        text(w, x, y + l * (LM_FONT_H + 2), buf, rgb);
        s += n;
        while (*s == ' ')
            s++;
    }
}

static void card_base(struct wlwin *w)
{
    wlwin_round_fill(w, 0, 0, w->bw, w->bh, 12, veil_mix(0x2e));         /* the hairline: the 1 px ring around the body */
    wlwin_round_fill(w, 1, 1, w->bw - 2, w->bh - 2, 11, lm_theme.card);
}

static void grip(struct wlwin *w)
{
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3 - r; k++)
            wlwin_fill(w, w->bw - 11 - k * 4, w->bh - 11 - r * 4, 2, 2, veil_mix(0x70));
}

static void header(struct wlwin *w, const char *title, int tx)
{
    wlwin_text_bold(w, tx, (TITLE_H - LM_FONT_H) / 2, title, 1, lm_theme.text, 0);
    wlwin_fill(w, 12, TITLE_H - 1, w->bw - 24, 1, veil_mix(0x30));
    grip(w);
}

static void pill_badge(struct wlwin *w, const char *t, int right_edge, uint32_t col)
{
    int bw = lm_font_text_width(t) + 14;
    struct lm_rect pill = lm_rect_make(right_edge - bw, (TITLE_H - 16) / 2, bw, 16);
    rr(w, pill, 8, lm_theme.button);
    text_centered(w, pill, t, col);
}

/* Little icons made of rectangles. */
static void tri_up(struct wlwin *w, int cx, int cy, int h, uint32_t col)
{
    for (int i = 0; i < h; i++)
        wlwin_fill(w, cx - i, cy - h / 2 + i, 2 * i + 1, 1, col);
}

static void tri_down(struct wlwin *w, int cx, int cy, int h, uint32_t col)
{
    for (int i = 0; i < h; i++)
        wlwin_fill(w, cx - (h - 1 - i), cy - h / 2 + i, 2 * (h - 1 - i) + 1, 1, col);
}

static void cross(struct wlwin *w, int cx, int cy, int r, uint32_t col)
{
    for (int k = -r; k <= r; k++) {
        wlwin_fill(w, cx + k, cy + k, 2, 2, col);
        wlwin_fill(w, cx + k, cy - k, 2, 2, col);
    }
}

static void trash(struct wlwin *w, int cx, int cy, uint32_t col)
{
    wlwin_fill(w, cx - 5, cy - 4, 11, 2, col);                      /* lid */
    wlwin_fill(w, cx - 2, cy - 6, 5, 2, col);                       /* handle */
    wlwin_fill(w, cx - 4, cy - 2, 9, 9, col);                       /* body */
    for (int i = -1; i <= 1; i += 2)
        wlwin_fill(w, cx + i * 2, cy, 1, 5, lm_theme.card);         /* slits */
}

/* Speaker glyph in `r`: cone and, unless muted, two sound waves; a red slash when muted. */
static void speaker(struct wlwin *w, struct lm_rect r, bool muted, uint32_t col)
{
    int cx = r.x + r.w / 2 - 3, cy = r.y + r.h / 2;
    wlwin_round_fill(w, cx - 5, cy - 3, 4, 6, 1, col);
    for (int i = 0; i < 6; i++)
        wlwin_fill(w, cx - 1 + i, cy - 3 - i, 1, 6 + 2 * i, col);
    if (!muted) {
        uint32_t wave = over(lm_theme.card, col, 0xb0);
        for (int k = 1; k <= 2; k++)
            for (int j = -k - 1; j <= k + 1; j++)
                wlwin_fill(w, cx + 7 + k * 3 - (j * j) / (k + 2), cy + j * 2, 1, 2, wave);
    } else {
        for (int k = -7; k <= 7; k++)
            wlwin_fill(w, r.x + r.w / 2 + k, r.y + r.h / 2 + k, 2, 2, lm_theme.alert);
    }
}

/* A horizontal slider: track, filled part, knob; `value` 0..100; the percentage is written to its right. */
static void slider(struct wlwin *w, struct lm_rect s, int value, bool muted)
{
    int ty = s.y + s.h / 2 - 3;
    rr(w, lm_rect_make(s.x, ty, s.w, 6), 3, lm_theme.button);
    int fw = s.w * LM_CLAMP(value, 0, 100) / 100;
    if (fw > 0)
        rr(w, lm_rect_make(s.x, ty, fw, 6), 3, muted ? lm_theme.text_dim : lm_theme.accent);
    int kx = LM_CLAMP(s.x + fw - 7, s.x, s.x + s.w - 14);          /* (the knob stays inside the track: at 100 % it used to reach into the percentage) */
    rr(w, lm_rect_make(kx, s.y + s.h / 2 - 7, 14, 14), 7, muted ? lm_theme.muted : lm_theme.text);
    char t[12];
    snprintf(t, sizeof(t), "%d%%", value);
    text(w, s.x + s.w + 8, s.y + (s.h - LM_FONT_H) / 2, t, muted ? lm_theme.text_dim : lm_theme.text);
}

/* ---- clipboard ------------------------------------------------------------------------------------------------------------------ */

static int clip_slots(const struct wlwin *w)
{
    return LM_CLAMP((w->bh - TITLE_H - PAD) / ENTRY_H, 1, CLIP_MAX);
}

static int clip_slots_of(const struct app *a)
{
    return clip_slots(&a->win);
}

static struct lm_rect clip_btn(const struct wlwin *w, int k)
{
    return lm_rect_make(w->bw - 34 - (3 - k) * (BTN + BTN_GAP) + BTN_GAP, (TITLE_H - BTN) / 2, BTN, BTN);
}

static struct lm_rect clip_slot(const struct wlwin *w, int i)
{
    return lm_rect_make(12, TITLE_H + 4 + i * ENTRY_H, w->bw - 24, ENTRY_H - 4);
}

static struct lm_rect clip_del(const struct wlwin *w, int i)
{
    struct lm_rect s = clip_slot(w, i);
    return lm_rect_make(s.x + s.w - DEL_W, s.y + (s.h - 22) / 2, DEL_W - 4, 22);
}

static bool in_rect(struct lm_rect r, double x, double y)
{
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static void clip_clamp(struct app *a)
{
    int slots = clip_slots(&a->win);
    if (a->cursor >= a->count)
        a->cursor = a->count - 1;
    if (a->kbd && a->cursor < 0 && a->count)
        a->cursor = 0;
    if (a->cursor >= 0) {                                           /* the cursor stays in view */
        if (a->cursor < a->top)
            a->top = a->cursor;
        if (a->cursor >= a->top + slots)
            a->top = a->cursor - slots + 1;
    }
    if (a->top > a->count - slots)
        a->top = a->count - slots;
    if (a->top < 0)
        a->top = 0;
}

static void clip_parse(struct app *a)
{
    char newest[CLIP_LEN];
    snprintf(newest, sizeof(newest), "%s", a->count ? a->text[0] : "");
    int had = a->count;
    a->count = 0;
    for (int c = 0; c < 5; c++) {
        const char *p = a->chunk[c];
        while (*p && a->count < CLIP_MAX) {
            const char *nl = strchr(p, '\n');
            size_t len = nl ? (size_t)(nl - p) : strlen(p);
            if (len >= CLIP_LEN)
                len = CLIP_LEN - 1;
            memcpy(a->text[a->count], p, len);
            a->text[a->count][len] = 0;
            a->count++;
            if (!nl)
                break;
            p = nl + 1;
        }
    }
    if (a->count > had || (a->count && strcmp(newest, a->text[0])))
        a->top = 0;                                                 /* something new was copied (or an old one used): the newest is in view */
    clip_clamp(a);
}

static void send_set(struct app *a, const char *key, const char *value)
{
    if (a->settings)
        WLC_SEND(a->win.c, a->settings, LM_MELLAGUI_SETTINGS_V1_REQ_SET, { .s = key }, { .s = value });
}

static void send_index(struct app *a, const char *key, int idx)
{
    char v[16];
    snprintf(v, sizeof(v), "%d", idx);
    send_set(a, key, v);
}

/* A copy of src that fits in mw x mh (never larger than it is), each pixel the average of what it stands for. */
static void img_fit(const struct lm_image *src, int mw, int mh, struct lm_image *out)
{
    int w = src->w, h = src->h;
    if (w > mw) {
        h = (int)((long long)h * mw / w);
        w = mw;
    }
    if (h > mh) {
        w = (int)((long long)w * mh / h);
        h = mh;
    }
    out->w = w > 0 ? w : 1;
    out->h = h > 0 ? h : 1;
    out->px = malloc((size_t)out->w * (size_t)out->h * sizeof(uint32_t));
    for (int y = 0; out->px && y < out->h; y++) {
        int y0 = (int)((long long)y * src->h / out->h), y1 = (int)((long long)(y + 1) * src->h / out->h);
        for (int x = 0; x < out->w; x++) {
            int x0 = (int)((long long)x * src->w / out->w), x1 = (int)((long long)(x + 1) * src->w / out->w);
            unsigned long long r = 0, g = 0, b = 0, n = 0;
            for (int sy = y0; sy < (y1 > y0 ? y1 : y0 + 1); sy++)
                for (int sx = x0; sx < (x1 > x0 ? x1 : x0 + 1); sx++, n++) {
                    uint32_t p = src->px[(size_t)sy * (size_t)src->w + (size_t)sx];
                    r += p >> 16 & 255, g += p >> 8 & 255, b += p & 255;
                }
            out->px[(size_t)y * (size_t)out->w + (size_t)x] = (uint32_t)(r / n) << 16 | (uint32_t)(g / n) << 8 | (uint32_t)(b / n);
        }
    }
}

static struct clip_thumb *clip_thumb(struct app *a, const char *path)
{
    for (int i = 0; i < THUMBS; i++)
        if (!strcmp(a->thumb[i].path, path))
            return &a->thumb[i];
    struct clip_thumb *t = &a->thumb[a->thumb_next++ % THUMBS];
    lm_img_free(&t->small);
    lm_img_free(&t->big);
    snprintf(t->path, sizeof(t->path), "%s", path);
    struct lm_image full = { 0 };
    char err[80];
    if (lm_img_load(path, &full, err, sizeof(err)) == 0) {
        img_fit(&full, 192, 52, &t->small);
        img_fit(&full, 480, 360, &t->big);
        lm_img_free(&full);
    }
    return t;
}

/* The picture as large as fits in r, in its middle (smaller ones are not blown up). */
static struct lm_rect fit_in(struct lm_rect r, const struct lm_image *img)
{
    int w = img->w, h = img->h;
    if (w > r.w) {
        h = h * r.w / w;
        w = r.w;
    }
    if (h > r.h) {
        w = w * r.h / h;
        h = r.h;
    }
    return lm_rect_make(r.x + (r.w - w) / 2, r.y + (r.h - h) / 2, w > 0 ? w : 1, h > 0 ? h : 1);
}

static struct lm_rect clip_pic(const struct wlwin *w, int i)
{
    struct lm_rect s = clip_slot(w, i);
    return lm_rect_make(s.x + 10, s.y + 3, 72, s.h - 6);
}

/* A picture entry: \x1f, "[image WxH]", a tab, the file. */
static bool clip_is_picture(const struct app *a, int e)
{
    return a->text[e][0] == '\x1f' && strchr(a->text[e], '\t');
}

static void paint_clip(struct app *a)
{
    struct wlwin *w = &a->win;
    card_base(w);
    /* header: a clipboard glyph, the title, the count */
    struct lm_rect icon = lm_rect_make(14, (TITLE_H - 14) / 2, 11, 14);
    rr(w, icon, 2, lm_theme.accent);
    rr(w, lm_rect_make(icon.x + 3, icon.y - 2, 5, 4), 1, lm_theme.text);
    rr(w, lm_rect_make(icon.x + 2, icon.y + 4, 7, 8), 1, lm_theme.card);
    header(w, "Clipboard", 32);
    char badge[8];
    snprintf(badge, sizeof(badge), "%d", a->count);
    if (clip_btn(w, 0).x - 8 - (lm_font_text_width(badge) + 14) > 112)
        pill_badge(w, badge, clip_btn(w, 0).x - 8, lm_theme.accent);

    int slots = clip_slots(w);
    static const int hov[3] = { 1, 2, 3 };
    for (int k = 0; k < 3; k++) {                                   /* up and down (a page; dim when there is nothing more that way), clear all */
        struct lm_rect b = clip_btn(w, k);
        bool can = k == 0 ? a->top > 0 : k == 1 ? a->top + slots < a->count : a->count > 0;
        bool hot = a->hover == hov[k];
        if (hot && can)
            rr(w, b, 6, veil_mix(0x34));
        uint32_t col = !can ? veil_mix(0x58) : hot && k == 2 ? lm_theme.danger : lm_theme.text;
        int cx = b.x + b.w / 2, cy = b.y + b.h / 2;
        if (k == 0)
            tri_up(w, cx, cy, 5, col);
        else if (k == 1)
            tri_down(w, cx, cy, 5, col);
        else
            trash(w, cx, cy, col);
    }
    if (!a->count) {
        text_centered(w, lm_rect_make(1, TITLE_H, w->bw - 2, ENTRY_H), "Nothing copied yet", lm_theme.text_dim);
        return;
    }
    for (int i = 0; i < slots && a->top + i < a->count; i++) {
        int e = a->top + i;
        struct lm_rect slot = clip_slot(w, i);
        bool newest = e == 0;
        rr(w, slot, 7, veil_mix(newest ? 0x26 : 0x12));
        if (newest)
            rr(w, lm_rect_make(slot.x + 4, slot.y + 6, 3, slot.h - 12), 1, lm_theme.accent);
        if (a->kbd && e == a->cursor) {                             /* keyboard cursor: an accent outline */
            wlwin_fill(w, slot.x, slot.y, slot.w, 2, lm_theme.accent);
            wlwin_fill(w, slot.x, slot.y + slot.h - 2, slot.w, 2, lm_theme.accent);
            wlwin_fill(w, slot.x, slot.y, 2, slot.h, lm_theme.accent);
            wlwin_fill(w, slot.x + slot.w - 2, slot.y, 2, slot.h, lm_theme.accent);
        }
        struct lm_rect del = clip_del(w, i);
        bool del_hot = a->hover == 10 + i;
        if (del_hot)
            rr(w, del, 6, veil_mix(0x34));
        cross(w, del.x + del.w / 2, del.y + del.h / 2, 4, del_hot ? lm_theme.danger : over(veil_mix(0x12), lm_theme.text_dim, 0xa0));
        uint32_t ink = newest ? lm_theme.text : lm_theme.text_dim;
        if (clip_is_picture(a, e)) {
            struct clip_thumb *t = clip_thumb(a, strchr(a->text[e], '\t') + 1);
            struct lm_rect pic = clip_pic(w, i);
            if (t->small.px) {
                struct lm_rect at = fit_in(pic, &t->small);
                wlwin_blit(w, at.x, at.y, at.w, at.h, t->small.px, t->small.w, t->small.h, t->small.w);
            }
            char label[64];                                 /* "WxH" out of "[image WxH]" */
            snprintf(label, sizeof(label), "%.*s", (int)strcspn(a->text[e] + 1, "]\t"), a->text[e] + 1);
            text_fit(w, pic.x + pic.w + 10, slot.y + (slot.h - LM_FONT_H) / 2, !strncmp(label, "[image ", 7) ? label + 7 : label,
                     slot.w - pic.w - 20 - DEL_W - 6, ink);
        } else {
            text_fit(w, slot.x + 14, slot.y + (slot.h - LM_FONT_H) / 2, a->text[e], slot.w - 14 - DEL_W - 6, ink);
        }
    }
    int i = a->hover - 100, e = a->top + i;                 /* the pointer on a small picture: it is shown large beside it */
    if (i >= 0 && i < slots && e < a->count && clip_is_picture(a, e)) {
        struct clip_thumb *t = clip_thumb(a, strchr(a->text[e], '\t') + 1);
        struct lm_rect pic = clip_pic(w, i);
        struct lm_rect room = lm_rect_make(pic.x + pic.w + 8, TITLE_H + 6, w->bw - (pic.x + pic.w + 8) - 12, w->bh - TITLE_H - 12);
        if (t->big.px && room.w > 20 && room.h > 20) {
            struct lm_rect at = fit_in(room, &t->big);
            rr(w, lm_rect_make(at.x - 4, at.y - 4, at.w + 8, at.h + 8), 6, lm_theme.card);
            wlwin_blit(w, at.x, at.y, at.w, at.h, t->big.px, t->big.w, t->big.h, t->big.w);
        }
    }
}

static int clip_hover(struct app *a, double x, double y)
{
    struct wlwin *w = &a->win;
    for (int k = 0; k < 3; k++)
        if (in_rect(clip_btn(w, k), x, y))
            return k + 1;
    int slots = clip_slots(w);
    for (int i = 0; i < slots && a->top + i < a->count; i++)
        if (in_rect(clip_del(w, i), x, y))
            return 10 + i;
    for (int i = 0; i < slots && a->top + i < a->count; i++)
        if (clip_is_picture(a, a->top + i) && in_rect(clip_pic(w, i), x, y))
            return 100 + i;
    return 0;
}

static bool clip_press(struct app *a)
{
    struct wlwin *w = &a->win;
    int slots = clip_slots(w);
    int h = clip_hover(a, a->px, a->py);
    if (h == 1) {
        a->top -= slots;
    } else if (h == 2) {
        a->top += slots;
    } else if (h == 3) {
        send_set(a, "clip-clear", "1");
    } else if (h >= 10 && h < 100) {
        send_index(a, "clip-del", a->top + h - 10);
    } else {
        for (int i = 0; i < slots && a->top + i < a->count; i++)
            if (in_rect(clip_slot(w, i), a->px, a->py)) {
                send_index(a, "clip-use", a->top + i);
                return true;
            }
        return false;
    }
    clip_clamp(a);
    w->redraw = true;
    return true;
}

static void clip_key(struct app *a, uint32_t ks)
{
    int slots = clip_slots(&a->win);
    if (ks == LM_KS_Escape) {
        send_set(a, "focus-back", "1");
        return;
    }
    if (ks == LM_KS_Down)
        a->cursor++;
    else if (ks == LM_KS_Up)
        a->cursor--;
    else if (ks == LM_KS_Page_Down)
        a->cursor += slots;
    else if (ks == LM_KS_Page_Up)
        a->cursor -= slots;
    else if (ks == LM_KS_Home)
        a->cursor = 0;
    else if (ks == LM_KS_End)
        a->cursor = a->count - 1;
    else if ((ks == LM_KS_Return || ks == LM_KS_KP_Enter) && a->cursor >= 0 && a->cursor < a->count) {
        send_index(a, "clip-use", a->cursor);
        send_set(a, "focus-back", "1");
        return;
    } else if (ks == LM_KS_Delete) {
        if (a->win.mods & LM_MOD_SHIFT) {
            send_set(a, "clip-clear", "1");
            send_set(a, "focus-back", "1");                         /* nothing left to choose from */
        } else if (a->cursor >= 0 && a->cursor < a->count)
            send_index(a, "clip-del", a->cursor);
    }
    if (a->cursor < 0)
        a->cursor = 0;
    clip_clamp(a);
}

/* ---- mixer ---------------------------------------------------------------------------------------------------------------------- */

static void mixer_layout(struct app *a, struct lm_mixer_layout *l)
{
    const struct lm_mixer_state *st = lm_mixer_state(a->mixer);
    struct lm_rect card = lm_rect_make(0, 0, a->win.bw, a->win.bh);
    lm_mixer_layout(&card, TITLE_H, st->nstreams, st->backend == LM_MIXER_PULSE, l);
}

/* The tick of the volume slider: the compositor plays it through the default output, so it must come AFTER pactl has set the level. */
static void mixer_beep_when_set(struct app *a)
{
    if (lm_mixer_busy(a->mixer))
        a->beep_wanted = true;
    else
        send_set(a, "sink-beep", "1");
}

static void mixer_applied(void *data)
{
    struct app *a = data;
    if (a->beep_wanted) {
        a->beep_wanted = false;
        send_set(a, "sink-beep", "1");
    }
}

static void mixer_slide(struct app *a, enum lm_mixer_part part, int idx, double x)
{
    struct lm_mixer_layout l;
    mixer_layout(a, &l);
    if (part == LM_MIXER_MASTER_SLIDER)
        lm_mixer_set_master(a->mixer, lm_mixer_slider_value(l.master_slider.x, l.master_slider.w, x));
    else if (part == LM_MIXER_STREAM_SLIDER && idx >= 0 && idx < l.nstreams)
        lm_mixer_set_stream(a->mixer, idx, lm_mixer_slider_value(l.stream[idx].slider.x, l.stream[idx].slider.w, x));
}

/* The sound card's other outputs (analog, HDMI, S/PDIF ...): a PipeWire card offers one output at a time, so the sound server lists
 * only one sink and the others are card profiles. `ids` gets the profile ids (not the active one), `desc` their texts. */
static int mixer_profiles(const struct app *a, char ids[][64], char desc[][96], int max)
{
    int n = 0;
    const char *p = a->profiles;
    while (*p && n < max) {
        const char *end = strchr(p, ';');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        const char *bar = memchr(p, '|', len);
        if (bar) {
            snprintf(ids[n], 64, "%.*s", (int)(bar - p), p);
            snprintf(desc[n], 96, "%.*s", (int)(len - (size_t)(bar - p) - 1), bar + 1);
            size_t dl = strlen(desc[n]);
            if (dl > 7 && !strcmp(desc[n] + dl - 7, " Output"))
                desc[n][dl - 7] = 0;                                /* (the menu is narrow: "Digital Stereo (HDMI)" says it) */
            if (strcmp(ids[n], a->profile))
                n++;
        }
        p = end ? end + 1 : p + len;
    }
    return n;
}

static int mixer_choices(const struct app *a)
{
    char ids[4][64], desc[4][96];
    const struct lm_mixer_state *st = lm_mixer_state(a->mixer);
    return (st->nsinks > 1 ? st->nsinks : 0) + mixer_profiles(a, ids, desc, 4);
}

/* A click on the output row: a menu of every output - the sinks of the sound server (the one in use marked), then the other outputs
 * of the sound card, which are chosen by switching the card's profile. Without a menu service the next sink is taken. */
static void mixer_output_menu(struct app *a)
{
    const struct lm_mixer_state *st = lm_mixer_state(a->mixer);
    send_set(a, "audio-rescan", "1");                               /* (the next click sees what changed, e.g. an HDMI cable plugged in) */
    char pdesc[4][96];
    a->nprof_ids = mixer_profiles(a, a->prof_ids, pdesc, 4);
    a->menu_nsinks = st->nsinks;
    if (st->nsinks < 2 && a->nprof_ids == 0)
        return;
    char entries[(LM_MIXER_MAX_SINKS + 4) * 128];
    size_t n = 0;
    for (int i = 0; i < st->nsinks; i++) {
        const struct lm_mixer_sink *s = &st->sinks[i];
        n += (size_t)snprintf(entries + n, sizeof(entries) - n, "%s%s%s", n ? "\n" : "", i == st->cur ? "* " : "  ", s->desc[0] ? s->desc : s->name);
    }
    for (int i = 0; i < a->nprof_ids; i++)
        n += (size_t)snprintf(entries + n, sizeof(entries) - n, "%s  %s", n ? "\n" : "", pdesc[i]);
    a->menu_kind = 1;
    if (!wlwin_menu(&a->win, entries)) {
        a->menu_kind = 0;
        lm_mixer_next_output(a->mixer);
    }
}

/* The wheel over a volume row (the slider, its speaker or its percentage; the row of an application likewise) moves it 5 % a notch. */
static void mixer_wheel(struct app *a, double v)
{
    if (v == 0 || a->drag_part != LM_MIXER_NOTHING)
        return;
    const struct lm_mixer_state *st = lm_mixer_state(a->mixer);
    struct lm_mixer_layout l;
    mixer_layout(a, &l);
    int step = v < 0 ? 5 : -5;                                      /* (scrolling up is a negative value) */
    int y = (int)a->py;
    if (y >= l.master_mute.y - 4 && y < l.master_mute.y + l.master_mute.h + 4) {
        lm_mixer_set_master(a->mixer, LM_CLAMP(st->volume + step, 0, 100));
        mixer_beep_when_set(a);
    }
    for (int i = 0; i < l.nstreams && i < st->nstreams; i++)
        if (y >= l.stream[i].label.y && y < l.stream[i].slider.y + l.stream[i].slider.h + 6)
            lm_mixer_set_stream(a->mixer, i, LM_CLAMP(st->streams[i].volume + step, 0, 100));
}

static bool mixer_press(struct app *a)
{
    struct lm_mixer_layout l;
    mixer_layout(a, &l);
    int idx;
    enum lm_mixer_part part = lm_mixer_hit(&l, (int)a->px, (int)a->py, &idx);
    switch (part) {
    case LM_MIXER_MASTER_MUTE: lm_mixer_toggle_master_mute(a->mixer); return true;
    case LM_MIXER_OUTPUT: mixer_output_menu(a); return true;
    case LM_MIXER_STREAM_MUTE: lm_mixer_toggle_stream_mute(a->mixer, idx); return true;
    case LM_MIXER_MASTER_SLIDER:
    case LM_MIXER_STREAM_SLIDER:
        mixer_slide(a, part, idx, a->px);
        if (part == LM_MIXER_MASTER_SLIDER)
            mixer_beep_when_set(a);
        a->drag_part = part;
        a->drag_index = idx;
        return true;
    default:
        return false;
    }
}

static void paint_mixer(struct app *a)
{
    struct wlwin *w = &a->win;
    const struct lm_mixer_state *st = lm_mixer_state(a->mixer);
    card_base(w);
    speaker(w, lm_rect_make(10, (TITLE_H - 20) / 2, 20, 20), st->mute, lm_theme.accent);
    header(w, trc("sound", "Volume"), 36);
    char badge[16];
    if (st->backend == LM_MIXER_NONE)
        snprintf(badge, sizeof(badge), "--");
    else if (st->mute)
        snprintf(badge, sizeof(badge), "%s", tr("muted"));
    else
        snprintf(badge, sizeof(badge), "%d%%", st->volume);
    pill_badge(w, badge, w->bw - 36, st->mute ? lm_theme.alert : lm_theme.accent);
    if (st->backend == LM_MIXER_NONE) {
        text_centered(w, lm_rect_make(12, TITLE_H, w->bw - 24, w->bh - TITLE_H - 12),
                      st->ready ? tr("No mixer found (pactl or amixer)") : tr("Looking for a mixer..."), lm_theme.text_dim);
        return;
    }
    bool pulse = st->backend == LM_MIXER_PULSE;
    struct lm_mixer_layout l;
    mixer_layout(a, &l);
    rr(w, l.master_mute, 6, st->mute ? over(lm_theme.card, lm_theme.alert, 0x40) : veil_mix(0x26));
    speaker(w, l.master_mute, st->mute, st->mute ? lm_theme.alert : lm_theme.text);
    slider(w, l.master_slider, st->volume, st->mute);
    if (pulse) {
        rr(w, l.output, 7, veil_mix(0x1a));
        char label[96];
        snprintf(label, sizeof(label), "%s%s", st->output, mixer_choices(a) ? "   v" : "");
        text(w, l.output.x + 10, l.output.y + (l.output.h - LM_FONT_H) / 2, label, lm_theme.text);
    }
    for (int i = 0; i < l.nstreams; i++) {
        const struct lm_mixer_stream *s = &st->streams[i];
        text_fit(w, l.stream[i].label.x, l.stream[i].label.y, s->name, l.stream[i].label.w, s->mute ? lm_theme.text_dim : lm_theme.text);
        rr(w, l.stream[i].mute, 5, s->mute ? over(lm_theme.card, lm_theme.alert, 0x40) : veil_mix(0x26));
        speaker(w, lm_rect_make(l.stream[i].mute.x + 2, l.stream[i].mute.y, 18, 20), s->mute, s->mute ? lm_theme.alert : lm_theme.text);
        slider(w, l.stream[i].slider, s->volume, s->mute);
    }
    if (l.hint.w > 0 && l.nstreams == st->nstreams) {
        const char *hint = st->backend == LM_MIXER_ALSA ? tr("ALSA Master (no per-app volume)") :
                           st->backend == LM_MIXER_WPCTL ? tr("Install pulseaudio-utils for apps") :
                           st->nstreams ? "" : tr("Applications that play sound show up here.");
        if (*hint)
            text_fit(w, l.hint.x, l.hint.y + 2, hint, l.hint.w, lm_theme.text_dim);
    }
}

/* ---- system monitor ------------------------------------------------------------------------------------------------------------- */

static uint32_t level_color(int pct, int warn, int crit)
{
    return pct >= crit ? lm_theme.alert : pct >= warn ? lm_theme.warn : lm_theme.accent;
}

/* A labelled horizontal bar: `label` left, `value` text right, a track with a fill below. */
static void meter(struct wlwin *w, int x, int y, int width, const char *label, const char *value, int pct, uint32_t col)
{
    text(w, x, y, label, lm_theme.text_dim);
    text(w, x + width - lm_font_text_width(value), y, value, lm_theme.text);
    rr(w, lm_rect_make(x, y + 17, width, 6), 3, lm_theme.button);
    int fw = width * LM_CLAMP(pct, 0, 100) / 100;
    if (fw >= 2)
        rr(w, lm_rect_make(x, y + 17, fw, 6), 3, col);
}

static void paint_system(struct app *a)
{
    struct wlwin *w = &a->win;
    const struct lm_sysinfo_state *st = lm_sysinfo_state(a->sys);
    card_base(w);
    struct lm_rect chip = lm_rect_make(14, (TITLE_H - 12) / 2, 12, 12);
    rr(w, chip, 2, lm_theme.accent);
    rr(w, lm_rect_make(chip.x + 3, chip.y + 3, 6, 6), 1, lm_theme.card);
    for (int i = 0; i < 3; i++) {                                   /* pins */
        wlwin_fill(w, chip.x + 2 + i * 4, chip.y - 3, 1, 3, lm_theme.muted);
        wlwin_fill(w, chip.x + 2 + i * 4, chip.y + 12, 1, 3, lm_theme.muted);
        wlwin_fill(w, chip.x - 3, chip.y + 2 + i * 4, 3, 1, lm_theme.muted);
        wlwin_fill(w, chip.x + 12, chip.y + 2 + i * 4, 3, 1, lm_theme.muted);
    }
    header(w, tr("System"), 38);
    char badge[16];
    snprintf(badge, sizeof(badge), "%d%%", st->cpu);
    pill_badge(w, badge, w->bw - 36, level_color(st->cpu, 70, 90));
    if (!st->ready) {
        text_centered(w, lm_rect_make(12, TITLE_H, w->bw - 24, w->bh - TITLE_H - 12), tr("Reading..."), lm_theme.text_dim);
        return;
    }
    int x = 12, width = w->bw - 24, y = TITLE_H + 6, bottom = w->bh - 8;
    /* What fits, in order of importance: CPU, memory, temperature are always drawn (the minimum card height holds them), then the CPU graph,
     * the per-core bars, the fan and swap as room allows. */
    int room = bottom - y - (28 + 30 + 30);
    bool graph = room >= 32, cores, swap;
    if (graph)
        room -= 32;
    cores = room >= 22 && st->ncores > 1;
    if (cores)
        room -= 22;
    bool fan = st->fan.count > 0 && room >= 30;                     /* (no row at all without a sensor: many machines have none) */
    if (fan)
        room -= 30;
    swap = room >= 30 && st->swap_total_kb > 0;
    if (swap)
        room -= 30;
    bool gpu = st->gpu.present && room >= 30;                       /* the graphics chip, and its own memory (not an integrated chip's) */
    if (gpu)
        room -= 30;
    bool vram = gpu && st->gpu.vram_total_kb > 0 && room >= 30;

    char val[64];
    snprintf(val, sizeof(val), tr("%d%%   load %.2f"), st->cpu, st->load1);
    meter(w, x, y, width, "CPU", val, st->cpu, level_color(st->cpu, 70, 90));
    y += 28;
    if (graph) {                                                    /* the last minute, one bar per second */
        struct lm_rect area = lm_rect_make(x, y, width, 26);
        rr(w, area, 5, veil_mix(0x12));
        int n = st->nhist, bwid = LM_MAX(1, (width - 4) / LM_SYS_HISTORY);
        for (int i = 0; i < n; i++) {
            int v = st->hist[i], hh = LM_MAX(1, (area.h - 6) * v / 100);
            struct lm_rect bar = lm_rect_make(area.x + area.w - 2 - (n - i) * bwid, area.y + area.h - 3 - hh, LM_MAX(1, bwid - 1), hh);
            if (bar.x >= area.x + 1)
                rect(w, bar, over(lm_theme.card, level_color(v, 70, 90), 0xd0));
        }
        y += 32;
    }
    if (cores) {                                                    /* one small bar per logical CPU */
        int n = st->ncores, gap = 3, bwid = LM_MAX(3, (width - gap * (n - 1)) / n);
        for (int i = 0; i < n; i++) {
            struct lm_rect slot = lm_rect_make(x + i * (bwid + gap), y, bwid, 16);
            if (slot.x + slot.w > x + width)
                break;
            rr(w, slot, 2, lm_theme.button);
            int hh = 16 * st->core[i] / 100;
            if (hh > 0)
                rr(w, lm_rect_make(slot.x, slot.y + 16 - hh, slot.w, hh), 2, level_color(st->core[i], 70, 90));
        }
        y += 22;
    }
    snprintf(val, sizeof(val), tr("%.1f / %.1f GiB   %d%%"), (double)(st->mem_total_kb - st->mem_avail_kb) / 1048576.0,
             (double)st->mem_total_kb / 1048576.0, st->mem_pct);
    meter(w, x, y, width, tr("Memory"), val, st->mem_pct, level_color(st->mem_pct, 80, 92));
    y += 30;
    if (swap) {
        snprintf(val, sizeof(val), tr("%.1f / %.1f GiB   %d%%"), (double)(st->swap_total_kb - st->swap_free_kb) / 1048576.0,
                 (double)st->swap_total_kb / 1048576.0, st->swap_pct);
        meter(w, x, y, width, tr("Swap"), val, st->swap_pct, level_color(st->swap_pct, 30, 70));
        y += 30;
    }
    if (st->temp_c >= 0) {
        snprintf(val, sizeof(val), "%d \xc2\xb0""C", st->temp_c);
        int pct = LM_CLAMP((st->temp_c - 20) * 100 / 80, 0, 100);   /* the bar spans 20..100 degrees */
        meter(w, x, y, width, tr("Temperature"), val, pct, st->temp_c >= 85 ? lm_theme.alert : st->temp_c >= 70 ? lm_theme.warn : lm_theme.ok);
    } else {
        meter(w, x, y, width, tr("Temperature"), tr("no sensor"), 0, lm_theme.accent);
    }
    y += 30;
    if (fan) {
        const struct lm_fan *f = &st->fan;
        int pct = f->max_rpm > 0 ? LM_CLAMP(f->rpm * 100 / f->max_rpm, 0, 100) : 0;      /* no known top speed: the number only */
        if (f->max_rpm > 0)
            snprintf(val, sizeof(val), "%d / %d RPM", f->rpm, f->max_rpm);
        else
            snprintf(val, sizeof(val), "%d RPM", f->rpm);
        meter(w, x, y, width, f->spinning > 1 ? tr("Fans, fastest") : tr("Fan"), val, pct, level_color(pct, 70, 90));
        y += 30;
    }
    if (gpu) {
        const struct lm_gpu *g = &st->gpu;
        /* An estimated busy value (an Intel chip: the clock's place between its ends, or the RC6 sleep) says little - the driver raises the clock at the
         * slightest load - so no percentage is written and the bar shows the clock, which is what is really known. */
        bool clock_only = g->busy_estimated && g->freq_max_mhz > 0 && g->freq_mhz > 0;
        int pct = clock_only ? LM_CLAMP(g->freq_mhz * 100 / g->freq_max_mhz, 0, 100)
                : g->busy >= 0 ? g->busy : g->freq_max_mhz > 0 ? LM_CLAMP(g->freq_mhz * 100 / g->freq_max_mhz, 0, 100) : 0;
        char parts[96] = "";
        if (g->busy >= 0 && !clock_only)
            snprintf(parts, sizeof(parts), "%d%%", g->busy);
        if (g->freq_mhz > 0) {
            size_t o = strlen(parts);
            if (g->freq_max_mhz > 0)
                snprintf(parts + o, sizeof(parts) - o, "%s%d / %d MHz", o ? "   " : "", g->freq_mhz, g->freq_max_mhz);
            else
                snprintf(parts + o, sizeof(parts) - o, "%s%d MHz", o ? "   " : "", g->freq_mhz);
        }
        if (g->temp_c >= 0 && strlen(parts) < 70) {
            size_t o = strlen(parts);
            snprintf(parts + o, sizeof(parts) - o, "%s%d \xc2\xb0""C", o ? "   " : "", g->temp_c);
        }
        meter(w, x, y, width, clock_only ? tr("GPU clock") : "GPU", parts[0] ? parts : g->driver, pct, clock_only ? lm_theme.accent : level_color(pct, 70, 90));
        y += 30;
    }
    if (vram) {
        const struct lm_gpu *g = &st->gpu;
        int pct = (int)(g->vram_used_kb * 100 / g->vram_total_kb);
        snprintf(val, sizeof(val), tr("%.1f / %.1f GiB   %d%%"), (double)g->vram_used_kb / 1048576.0, (double)g->vram_total_kb / 1048576.0, pct);
        meter(w, x, y, width, tr("Video memory"), val, pct, level_color(pct, 80, 92));
        y += 30;
    }

    char up[24];                                                    /* the device: what room is left, in order of importance */
    lm_sysinfo_format_uptime(st->uptime_s, up, sizeof(up));
    const struct { const char *label, *value; } info[] = {
        { N_("Model"), st->model }, { N_("Maker"), st->maker }, { "CPU", st->cpu_model }, { "GPU", st->gpu.name }, { "OS", st->os_name },
        { N_("Kernel"), st->kernel }, { N_("Host"), st->host }, { N_("Uptime"), st->uptime_s >= 0 ? up : "" },
    };
    int rows = (bottom - y - 4) / 16;
    if (rows > 0) {
        wlwin_fill(w, x, y - 6, width, 1, veil_mix(0x30));
        int vx = x + 64;
        for (size_t i = 0; i < sizeof(info) / sizeof(info[0]) && rows > 0; i++) {
            if (!info[i].value[0])
                continue;
            text(w, x, y, tr(info[i].label), lm_theme.text_dim);
            text_fit(w, vx, y, info[i].value, x + width - vx, lm_theme.text);
            y += 16;
            rows--;
        }
    }
}

/* ---- smart home ----------------------------------------------------------------------------------------------------------------- */

static void smart_layout(struct app *a, struct lm_smart_layout *l)
{
    const struct lm_smart_state *st = lm_smart_state(a->smart);
    lm_smart_layout(0, 0, a->win.bw, a->win.bh, TITLE_H, st, l);
}

static bool smart_press(struct app *a)
{
    const struct lm_smart_state *st = lm_smart_state(a->smart);
    struct lm_smart_layout l;
    smart_layout(a, &l);
    int idx = 0;
    enum lm_smart_part part = lm_smart_hit(&l, st, (int)a->px, (int)a->py, &idx);
    if (part == LM_SMART_SCENE_PART) {
        lm_smart_scene_run(a->smart, idx);
    } else if (part == LM_SMART_SLIDER) {                                  /* a blind's position: follows the pointer, sent when the button is let go */
        a->smart_drag = idx;
        lm_smart_blind_position(a->smart, idx, lm_smart_slider_value(&l, idx, (int)a->px), false);
    } else if (part == LM_SMART_SWITCH_PART)
        lm_smart_toggle(a->smart, idx);
    else if (part == LM_SMART_CLEAN || part == LM_SMART_DOCK)
        lm_smart_vacuum(a->smart, idx, part == LM_SMART_CLEAN ? 0 : 1);
    else if (part == LM_SMART_CARD)
        lm_smart_open_card(a->smart, idx);                          /* beside the controls: the device's own view opens */
    else if (part != LM_SMART_NOTHING)
        lm_smart_blind(a->smart, idx, part - LM_SMART_OPEN);
    return part != LM_SMART_NOTHING;
}

/* A button of the smart home card: the drop the program's window uses, in the same colours. */
static void card_button(struct wlwin *w, struct lm_rect r, uint32_t rgb)
{
    wlwin_card_drop(w, r.x, r.y, r.w, r.h, LM_MAX(lm_button_radius(r.h / 2), 3), rgb);
}

/* A check box (18 px, centred in `hit`): green with a tick while the switch is on. */
static void check_box(struct wlwin *w, struct lm_smart_rect hit, bool on)
{
    int x = hit.x + (hit.w - 18) / 2, y = hit.y + (hit.h - 18) / 2;
    rr(w, lm_rect_make(x - 1, y - 1, 20, 20), 5, on ? lm_theme.ok : lm_theme.border);
    rr(w, lm_rect_make(x, y, 18, 18), 4, on ? lm_theme.ok : lm_theme.button);
    if (on) {
        for (int i = 0; i < 4; i++)
            wlwin_fill(w, x + 4 + i, y + 8 + i, 2, 2, lm_theme.on_colour);
        for (int i = 0; i < 7; i++)
            wlwin_fill(w, x + 7 + i, y + 11 - i, 2, 2, lm_theme.on_colour);
    }
}

static void paint_smart(struct app *a)
{
    struct wlwin *w = &a->win;
    const struct lm_smart_state *st = lm_smart_state(a->smart);
    card_base(w);
    int iy = (TITLE_H - 14) / 2;                                    /* a small house: walls and a stepped roof */
    wlwin_fill(w, 14, iy + 7, 12, 7, lm_theme.accent);
    for (int i = 0; i < 4; i++)
        wlwin_fill(w, 20 - (i + 1) * 2 + 1, iy + 3 + i, (i + 1) * 4 - 2, 1, lm_theme.accent);
    header(w, tr("Smart home"), 36);
    if (!st->n && !st->nscene) {
        const char *note = st->note[0] ? st->note : st->ready ? tr("Nothing is pinned yet.") : tr("Asking the smart home ...");
        text_wrap(w, 14, TITLE_H + 8, note, w->bw - 28, 4, lm_theme.text_dim);
        return;
    }
    struct lm_smart_layout l;
    smart_layout(a, &l);
    for (int i = 0; i < st->nscene; i++) {                          /* the scenes: a button each */
        struct lm_rect r = lm_rect_make(l.scene[i].x, l.scene[i].y, l.scene[i].w, l.scene[i].h);
        if (r.w <= 0)
            continue;
        int on = st->scene[i].state;                                /* a toggling scene is like Wi-Fi in the bar: coloured while on, grey while off */
        card_button(w, r, on > 0 || (on < 0 && st->ran == i) ? lm_theme.btn_green : on == 0 ? lm_theme.btn_slate : lm_theme.btn_teal);
        int tw = lm_font_text_width(st->scene[i].name), room = r.w - 12;
        text_fit(w, r.x + (tw < room ? (r.w - tw) / 2 : 6), r.y + (r.h - LM_FONT_H) / 2, st->scene[i].name, room, lm_theme.on_colour);
    }
    for (int i = 0; i < l.rows; i++) {
        const struct lm_smart_item *it = &st->item[i];
        struct lm_rect row = lm_rect_make(l.row[i].x, l.row[i].y, l.row[i].w, l.row[i].h);
        if (it->label[0]) {                                             /* one switch of a device that has several: the device is one card, its name on top */
            if (l.group[i].w > 0) {
                struct lm_rect gr = lm_rect_make(l.group[i].x, l.group[i].y, l.group[i].w, l.group[i].h);
                rr(w, gr, 7, veil_mix(0x12));
                int hy = l.head[i].y + (l.head[i].h - LM_FONT_H) / 2;
                text_fit(w, 18, hy, it->name, l.head[i].w - 36 - (it->online ? 0 : lm_font_text_width("offline") + 8), it->online ? lm_theme.text : lm_theme.text_dim);
                if (!it->online) {
                    int ow = lm_font_text_width("offline");
                    text(w, gr.x + gr.w - 8 - ow, hy, tr("offline"), lm_theme.text_dim);
                }
                wlwin_fill(w, gr.x + 8, l.head[i].y + l.head[i].h - 1, gr.w - 16, 1, veil_mix(0x28));       /* a hairline under the name */
            }
            const char *lab = !strncmp(it->label, "Switch ", 7) ? it->label + 7 : it->label;      /* "Switch 3" -> "3" */
            text_fit(w, l.name[i].x, l.name[i].y, lab, l.name[i].w, it->online ? lm_theme.text : lm_theme.text_dim);
            if (it->online)
                check_box(w, l.sw[i], it->on);
            continue;
        }
        rr(w, row, 7, veil_mix(0x12));
        bool two = it->kind == LM_SMART_BLIND && it->can_pos;           /* a blind with a slider: the name on the first line, the slider on the second */
        int ty = two ? row.y + 7 : row.y + (row.h - LM_FONT_H) / 2;
        int namew = two ? w->bw - 36 : it->kind == LM_SMART_BLIND ? l.btn[i][0].x - 8 - 18 : it->kind == LM_SMART_SWITCH ? l.sw[i].x - 8 - 18 :
                    it->kind == LM_SMART_VACUUM ? l.vac[i][0].x - 8 - 18 : w->bw - 36;
        char label[80];
        if (it->kind == LM_SMART_BLIND && it->percent >= 0 && !two)
            snprintf(label, sizeof(label), "%s  %d%%", it->name, it->percent);
        else if (it->kind == LM_SMART_VACUUM && it->battery >= 0)
            snprintf(label, sizeof(label), "%s  %d%%", it->name, it->battery);
        else
            snprintf(label, sizeof(label), "%s", it->name);
        text_fit(w, 18, ty, label, namew, it->online ? lm_theme.text : lm_theme.text_dim);
        if (!it->online) {
            int ow = lm_font_text_width("offline");
            text(w, row.x + row.w - 8 - ow, ty, tr("offline"), lm_theme.text_dim);
            continue;
        }
        if (two) {
            struct lm_smart_rect sr = l.slider[i];
            slider(w, lm_rect_make(sr.x, sr.y, sr.w, sr.h), it->percent < 0 ? 0 : it->percent, it->percent < 0);
            continue;
        }
        if (it->kind == LM_SMART_SWITCH) {
            check_box(w, l.sw[i], it->on);
        } else if (it->kind == LM_SMART_VACUUM) {                       /* its own buttons: Start / Stop cleaning, and home to the dock */
            struct lm_rect cr = lm_rect_make(l.vac[i][0].x, l.vac[i][0].y, l.vac[i][0].w, l.vac[i][0].h);
            card_button(w, cr, it->on ? lm_theme.btn_red : lm_theme.btn_green);
            text_centered(w, cr, it->on ? tr("Stop") : tr("Start"), lm_theme.on_colour);
            if (it->dock_code[0]) {
                struct lm_rect dr = lm_rect_make(l.vac[i][1].x, l.vac[i][1].y, l.vac[i][1].w, l.vac[i][1].h);
                card_button(w, dr, lm_theme.btn_slate);
                text_centered(w, dr, tr("Dock"), lm_theme.on_colour);
            }
        } else if (it->kind == LM_SMART_BLIND) {
            for (int b = 0; b < 3; b++) {
                struct lm_rect br = lm_rect_make(l.btn[i][b].x, l.btn[i][b].y, l.btn[i][b].w, l.btn[i][b].h);
                card_button(w, br, lm_theme.btn_slate);
                int cx = br.x + br.w / 2, cy = br.y + br.h / 2;
                if (b == 0)
                    tri_up(w, cx, cy, 6, lm_theme.on_colour);
                else if (b == 1)
                    rr(w, lm_rect_make(cx - 4, cy - 4, 8, 8), 1, lm_theme.on_colour);        /* stop: a small square */
                else
                    tri_down(w, cx, cy, 6, lm_theme.on_colour);
            }
        }
    }
}

/* ---- window --------------------------------------------------------------------------------------------------------------------- */

/* ---- text: a card that shows what a program prints (the way to make a gadget out of a shell script) ------------------------------------ */

static void paint_text(struct app *a)
{
    struct wlwin *w = &a->win;
    card_base(w);
    header(w, a->title, 14);
    int y = TITLE_H + 6, lh = LM_FONT_H + 2;
    if (!a->got || !a->out[0]) {
        text(w, 14, y, a->got ? tr("(no output)") : "...", lm_theme.text_dim);
        return;
    }
    const char *p = a->out;
    while (*p && y + LM_FONT_H <= w->bh - 8) {
        const char *e = strchr(p, '\n');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        char line[256];
        snprintf(line, sizeof(line), "%.*s", n < sizeof(line) - 1 ? (int)n : (int)sizeof(line) - 1, p);
        text_fit(w, 14, y, line, w->bw - 28, lm_theme.text);
        y += lh;
        p = e ? e + 1 : p + n;
    }
}

static void text_done(void *data, const char *output)
{
    struct app *a = data;
    a->job = NULL;
    snprintf(a->out, sizeof(a->out), "%s", output ? output : "");
    size_t n = strlen(a->out);
    while (n && (a->out[n - 1] == '\n' || a->out[n - 1] == ' '))
        a->out[--n] = 0;
    a->got = true;
    a->win.redraw = true;
}

static void text_tick(void *data)
{
    struct app *a = data;
    if (!a->job)
        a->job = lm_proc_run(a->loop, a->cmd, 30000, text_done, a);
}

/* Nobody looks at a card while the monitors sleep: no polling then. Switching a module on again makes it look at once. Called for every burst
 * of settings and after the modules are made, so it only acts on a change. */
static void screen_apply(struct app *a)
{
    bool on = !a->screen_off;
    lm_mixer_set_active(a->mixer, on);                              /* (all three accept NULL) */
    lm_sysinfo_set_active(a->sys, on);
    lm_smart_set_active(a->smart, on);
    if (a->tick && a->ticking != on) {
        a->ticking = on;
        lm_timer_arm_ms(a->tick, on ? 1 : 0, on ? a->every_ms : 0);
    }
}

/* ---- the weather ---- */

static void paint_weather(struct app *a)
{
    struct wlwin *w = &a->win;
    const struct wx_data *d = &a->wx->data;
    card_base(w);
    header(w, tr("Weather"), 14);
    int pw = lm_font_text_width(a->wx->place.name);
    text_fit(w, LM_MAX(80, w->bw - 36 - pw), (TITLE_H - LM_FONT_H) / 2, a->wx->place.name, w->bw - 116, lm_theme.text_dim);
    time_t now = time(NULL);
    if (!d->has_obs && !d->nhour) {
        text(w, 14, TITLE_H + 10, wx_busy(a->wx) ? tr("Fetching the weather...") : tr("No weather yet"), lm_theme.text_dim);
        return;
    }
    char phen[48], t[16];
    double temp = wx_temp_now(d, now, phen, sizeof(phen));
    int strength;
    enum wx_icon ic = wx_icon_of(phen, &strength);
    int y = TITLE_H + 6, big = 54;
    wx_draw_icon(w, 14 + big / 2, y + big / 2 + 2, big, ic, strength, wx_is_night(&a->wx->place, now), lm_theme.card);
    wx_temp_text(temp, t, sizeof(t));
    int tx = 14 + big + 10;
    wlwin_text_sized(w, tx, y, t, 2.2, true, isnan(temp) ? lm_theme.text_dim : temp < 0 ? 0x5aa5f0 : 0xf08c2a, 0);
    text_fit(w, tx, y + (int)(LM_FONT_H * 2.2) + 2, phen[0] ? phen : "-", w->bw - tx - 10, lm_theme.text);
    int h = wx_hour_now(d, now);
    double wind = d->has_obs && !isnan(d->obs.wind) ? d->obs.wind : h >= 0 ? d->hour[h].wind : NAN;
    double gust = d->has_obs && !isnan(d->obs.gust) ? d->obs.gust : h >= 0 ? d->hour[h].gust : NAN;
    double wdir = d->has_obs && !isnan(d->obs.wdir) ? d->obs.wdir : h >= 0 ? d->hour[h].wdir : NAN;
    if (!isnan(wind)) {
        char ws[64];
        if (!isnan(gust))
            snprintf(ws, sizeof(ws), tr("Wind %.0f m/s %s, gusts %.0f"), wind, wx_compass(wdir), gust);
        else
            snprintf(ws, sizeof(ws), tr("Wind %.0f m/s %s"), wind, wx_compass(wdir));
        text_fit(w, tx, y + (int)(LM_FONT_H * 2.2) + LM_FONT_H + 4, ws, w->bw - tx - 10, lm_theme.text_dim);
    }
    y += LM_MAX(big + 8, (int)(LM_FONT_H * 2.2) + 2 * LM_FONT_H + 12);
    /* the next hours, every second one */
    int first = h >= 0 ? h + 1 : 0, cols = LM_MAX(1, (w->bw - 16) / 40);
    int bottom = w->bh - 10;
    char date[16];
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(date, sizeof(date), "%Y-%m-%d", &tm);
    int level = wx_level(d, date), land = 0;
    const struct wx_warn *wf = NULL;
    for (int i = 0; i < d->nwarn; i++)
        if (!d->warn[i].sea) {
            land++;
            if (!wf)
                wf = &d->warn[i];
        }
    bool warn = level > 0 || land > 0;
    if (warn)
        bottom -= LM_FONT_H + 10;
    if (y + LM_FONT_H * 2 + 26 <= bottom && first < d->nhour) {
        int cw = (w->bw - 16) / cols;
        for (int c = 0; c < cols; c++) {
            int i = first + c * 2;
            if (i >= d->nhour)
                break;
            const struct wx_hour *o = &d->hour[i];
            int cx = 8 + c * cw + cw / 2;
            char hl[8], tt[16];
            localtime_r(&o->t, &tm);
            snprintf(hl, sizeof(hl), "%02d", tm.tm_hour);
            wlwin_text_small(w, cx - lm_font_text_width(hl) * 4 / 10, y, hl, 0.8, lm_theme.text_dim, 0);
            int s;
            enum wx_icon hic = wx_icon_of(o->phen, &s);
            wx_draw_icon(w, cx, y + LM_FONT_H + 10, 22, hic, s, wx_is_night(&a->wx->place, o->t + 1800), lm_theme.card);
            wx_temp_text(o->temp, tt, sizeof(tt));
            wlwin_text_small(w, cx - lm_font_text_width(tt) * 4 / 10, y + LM_FONT_H + 22, tt, 0.8, lm_theme.text, 0);
        }
    }
    if (warn) {
        int wy = w->bh - 10 - LM_FONT_H - 6;
        uint32_t col = level >= 3 ? 0xe03131 : level == 2 ? 0xf08c00 : 0xf2c200;
        wlwin_round_fill(w, 10, wy, w->bw - 20, LM_FONT_H + 6, (LM_FONT_H + 6) / 2, col);
        char line[200];
        if (wf)
            snprintf(line, sizeof(line), tr("Warning: %.60s - %.120s"), wf->area, wf->text);
        else
            snprintf(line, sizeof(line), tr("A %s warning today"), level >= 3 ? tr("red") : level == 2 ? tr("orange") : tr("yellow"));
        text_fit(w, 20, wy + 3, line, w->bw - 40, 0x1a1a1a);
    }
}

static void open_program(const char *name)
{
    pid_t child = fork();
    if (child == 0) {
        if (fork() == 0) {
            setsid();
            signal(SIGCHLD, SIG_DFL);
            char self[4096], prog[4200];
            ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
            self[n > 0 ? n : 0] = 0;
            char *slash = strrchr(self, '/');
            if (slash) {
                *slash = 0;
                snprintf(prog, sizeof(prog), "%s/%s", self, name);
                execl(prog, name, (char *)NULL);
            }
            execlp(name, name, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (child > 0)
        waitpid(child, NULL, 0);
}

static void weather_tick(struct app *a)
{
    if (!a->wx || a->screen_off)
        return;
    int64_t ms = wlrail_now();
    if (a->wx_ms && ms - a->wx_ms < 2000 && !wx_busy(a->wx))
        return;
    a->wx_ms = ms;
    time_t now = time(NULL);
    if (wx_tick(a->wx, now)) {
        wx_write_summary(a->wx, now);
        a->win.redraw = true;
    }
    static time_t minute;
    if (now / 60 != minute) {                                           /* the hours move on */
        minute = now / 60;
        a->win.redraw = true;
    }
}


/* ---- the electricity price ---- */

static uint32_t price_colour(double v, double lo, double hi)
{
    double f = hi > lo ? (v - lo) / (hi - lo) : 0.5;
    return f < 1.0 / 3.0 ? 0x3fa45a : f < 2.0 / 3.0 ? 0xd29a2a : 0xd9504a;      /* the cheap, the middle and the dear third of the day */
}

/* The hours shown: from today's midnight to the end of what is known (tomorrow's too after 14:00), the mean of each hour's units (what is shown, and
 * its fixed part: the network and the fees). */
static int price_hours(const struct app *a, time_t now, time_t *t, double *cents, double *fixed, int max)
{
    const struct sp_data *d = &a->sp->d;
    int n = 0;
    for (time_t h = sp_day_start(now, 0); n < max && h < sp_day_start(now, 2); h += 3600) {
        double sum = 0.0, fs = 0.0;
        int k = 0;
        for (int i = sp_at(d, h); i >= 0 && i < d->n && d->t[i] < h + 3600; i++, k++) {
            sum += sp_shown(a->sp, i);
            fs += sp_fixed_shown(a->sp, i);
        }
        if (!k)
            break;
        t[n] = h;
        cents[n] = sum / k;
        fixed[n] = fs / k;
        n++;
    }
    return n;
}

/* A file read again when its time or size changed. */
static bool file_changed(const char *path, time_t *mt, off_t *sz)
{
    struct stat st;
    time_t m = 0;
    off_t z = -1;
    if (stat(path, &st) == 0) {
        m = st.st_mtime;
        z = st.st_size;
    }
    if (m == *mt && z == *sz)
        return false;
    *mt = m;
    *sz = z;
    return true;
}

/* The price rules' plan and the devices' names (written by mellagui-smart). */
static bool price_plan_read(struct app *a)
{
    char path[PATH_MAX], line[256];
    bool changed = false;
    sp_plan_path(path, sizeof(path));
    if (file_changed(path, &a->sp_plan_mtime, &a->sp_plan_size)) {
        changed = true;
        a->sp_nplan = 0;
        FILE *f = fopen(path, "r");
        while (f && fgets(line, sizeof(line), f) && a->sp_nplan < (int)(sizeof(a->sp_plan) / sizeof(a->sp_plan[0]))) {
            long from, to;
            char dev[40], code[40];
            if (sscanf(line, "%ld %ld %39s %39s", &from, &to, dev, code) != 4 || to <= from)
                continue;
            a->sp_plan[a->sp_nplan].from = from;
            a->sp_plan[a->sp_nplan].to = to;
            snprintf(a->sp_plan[a->sp_nplan].dev, sizeof(a->sp_plan[0].dev), "%s", dev);
            snprintf(a->sp_plan[a->sp_nplan].code, sizeof(a->sp_plan[0].code), "%s", code);
            a->sp_nplan++;
        }
        if (f)
            fclose(f);
    }
    sp_names_path(path, sizeof(path));
    if (file_changed(path, &a->sp_names_mtime, &a->sp_names_size)) {
        changed = true;
        a->sp_names[0] = 0;
        FILE *f = fopen(path, "r");
        if (f) {
            size_t n = fread(a->sp_names, 1, sizeof(a->sp_names) - 1, f);
            a->sp_names[n] = 0;
            fclose(f);
        }
    }
    return changed;
}

/* The device's name from the smart home's list, else "A device". */
static void price_dev_name(const struct app *a, const char *id, char *out, size_t n)
{
    size_t l = strlen(id);
    for (const char *p = a->sp_names; *p; ) {
        const char *e = strchr(p, '\n');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len > l && !strncmp(p, id, l) && p[l] == '\t') {
            snprintf(out, n, "%.*s", (int)(len - l - 1), p + l + 1);
            return;
        }
        if (!e)
            break;
        p = e + 1;
    }
    snprintf(out, n, "A device");
}

static void hm_text(time_t t, char *out, size_t n)
{
    struct tm tm;
    localtime_r(&t, &tm);
    snprintf(out, n, "%02d:%02d", tm.tm_hour, tm.tm_min);
}

/* "Plug 02:00-04:00" for a run of the plan (", tomorrow" when it begins after midnight). */
static void plan_text(const struct app *a, int k, time_t now, char *out, size_t n)
{
    char name[64], t1[8], t2[8];
    price_dev_name(a, a->sp_plan[k].dev, name, sizeof(name));
    hm_text(a->sp_plan[k].from, t1, sizeof(t1));
    hm_text(a->sp_plan[k].to, t2, sizeof(t2));
    snprintf(out, n, tr("%s on %s-%s%s"), name, t1, t2, a->sp_plan[k].from >= sp_day_start(now, 1) ? tr(" tomorrow") : "");
}

static struct lm_rect price_add_btn(struct app *a, const char *name, int x, int y, int w, int h)
{
    struct lm_rect r = lm_rect_make(x, y, w, h);
    if (a->sp_nbtn < (int)(sizeof(a->sp_btn) / sizeof(a->sp_btn[0]))) {
        a->sp_btn[a->sp_nbtn].r = r;
        snprintf(a->sp_btn[a->sp_nbtn].name, sizeof(a->sp_btn[0].name), "%s", name);
        a->sp_nbtn++;
    }
    return r;
}

static bool price_btn_hot(const struct app *a, const char *name)
{
    return a->in && a->sp_btn_hover >= 0 && a->sp_btn_hover < a->sp_nbtn && !strcmp(a->sp_btn[a->sp_btn_hover].name, name);
}

/* A cog: the settings. */
static void ic_cog(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_fill(w, cx - 1, cy - 7, 3, 14, c);
    wlwin_fill(w, cx - 7, cy - 1, 14, 3, c);
    for (int k = -1; k <= 1; k += 2) {
        for (int i = 0; i < 3; i++) {
            wlwin_fill(w, cx - 5 + i, cy + k * (5 - i) - 1, 2, 2, c);
            wlwin_fill(w, cx + 4 - i, cy + k * (5 - i) - 1, 2, 2, c);
        }
    }
    wlwin_round_fill(w, cx - 5, cy - 5, 11, 11, 5, c);
    wlwin_round_fill(w, cx - 2, cy - 2, 5, 5, 2, bg);
}

/* The settings: a row each, [<] value [>]. */
static void paint_price_settings(struct app *a)
{
    struct wlwin *w = &a->win;
    const struct spot *sp = a->sp;
    header(w, tr("Electricity price"), 14);
    int dw = lm_font_text_width(tr("Done")) + 20;
    struct lm_rect done = price_add_btn(a, "done", w->bw - 36 - dw, (TITLE_H - 20) / 2, dw, 20);
    card_button(w, done, price_btn_hot(a, "done") ? lm_theme.btn_green_lit : lm_theme.btn_green);
    text_centered(w, done, tr("Done"), 0xffffff);
    char val[4][48];
    snprintf(val[0], sizeof(val[0]), "%s", sp->exchange_only ? tr("Exchange + VAT") : tr("All in"));
    snprintf(val[1], sizeof(val[1]), "%s", sp_net_name(sp->net));
    snprintf(val[2], sizeof(val[2]), "%g %%", sp->vat);
    snprintf(val[3], sizeof(val[3]), "%.2f c/kWh", sp->margin);
    static const char *const LABEL[4] = { N_("Price"), N_("Network"), "VAT", N_("Seller's margin") };      /* (the area is in price.conf: area = fi) */
    static const char *const NAME[4] = { "show", "net", "vat", "margin" };
    int rows = 4, top = TITLE_H + 4, bottom = w->bh - 32, rh = LM_CLAMP((bottom - top) / rows, 18, 30);   /* (the zoom's buttons come up at the bottom) */
    int bw = LM_MIN(20, rh - 2), vw = LM_MIN(130, w->bw / 2 - 10), x2 = w->bw - 12 - bw, x1 = x2 - vw - bw;
    for (int r = 0; r < rows; r++) {
        int y = top + r * rh, cy = y + (rh - bw) / 2;
        text_fit(w, 14, y + (rh - LM_FONT_H) / 2, tr(LABEL[r]), x1 - 20, lm_theme.text_dim);
        char nm[16];
        snprintf(nm, sizeof(nm), "%s-", NAME[r]);
        struct lm_rect lb = price_add_btn(a, nm, x1, cy, bw, bw);
        snprintf(nm, sizeof(nm), "%s+", NAME[r]);
        struct lm_rect rb = price_add_btn(a, nm, x2, cy, bw, bw);
        for (int k = 0; k < 2; k++) {
            struct lm_rect b = k ? rb : lb;
            snprintf(nm, sizeof(nm), "%s%c", NAME[r], k ? '+' : '-');
            rr(w, b, bw / 2, price_btn_hot(a, nm) ? lm_theme.button_hover : lm_theme.button);
            int cx = b.x + b.w / 2, cyy = b.y + b.h / 2;
            for (int i = 0; i < 4; i++)                             /* a small arrow head */
                wlwin_fill(w, k ? cx - 2 + i : cx + 1 - i, cyy - 3 + i, 1, 7 - 2 * i, lm_theme.text);
        }
        int tw = lm_font_text_width(val[r]);
        text_fit(w, x1 + bw + LM_MAX(4, (vw - tw) / 2), y + (rh - LM_FONT_H) / 2, val[r], vw - 8, lm_theme.text);
    }
    a->sp_foot[0] = 0;
}

static void paint_price(struct app *a)
{
    struct wlwin *w = &a->win;
    card_base(w);
    a->sp_nbtn = 0;
    a->sp_nbar = 0;
    if (a->sp_settings) {
        paint_price_settings(a);
        a->sp_nbar_last = 0;
        return;
    }
    header(w, tr("Electricity"), 14);
    struct lm_rect cog = price_add_btn(a, "settings", w->bw - 36 - 22, (TITLE_H - 22) / 2, 22, 22);
    if (price_btn_hot(a, "settings"))
        rr(w, cog, 11, lm_theme.button_hover);
    ic_cog(w, cog.x + 11, cog.y + 11, price_btn_hot(a, "settings") ? lm_theme.text : lm_theme.text_dim, price_btn_hot(a, "settings") ? lm_theme.button_hover : lm_theme.card);
    char tag[64];
    snprintf(tag, sizeof(tag), "%s, %s", !strcmp(a->sp->area, "fi") ? "FI" : !strcmp(a->sp->area, "lv") ? "LV" : !strcmp(a->sp->area, "lt") ? "LT" : "EE",
             a->sp->exchange_only ? tr("exchange + VAT") : a->sp->net == SP_NET_NONE ? tr("all in") : sp_net_name(a->sp->net));
    int tagw = lm_font_text_width(tag);
    text_fit(w, LM_MAX(110, cog.x - 6 - tagw), (TITLE_H - LM_FONT_H) / 2, tag, cog.x - 6 - 110, lm_theme.text_dim);
    time_t now = time(NULL);
    const struct sp_data *d = &a->sp->d;
    int cur = sp_at(d, now);
    a->sp_foot[0] = 0;
    if (cur < 0) {
        text(w, 14, TITLE_H + 10, sp_busy(a->sp) ? tr("Fetching the prices...") : a->sp->failed ? tr("No prices: is the network there?") : tr("No prices yet"), lm_theme.text_dim);
        a->sp_nbar_last = 0;
        return;
    }
    time_t ht[48];
    double hc[48], hf[48];
    int nh = price_hours(a, now, ht, hc, hf, 48), today = 0;
    time_t midnight = sp_day_start(now, 1);
    double lo[2] = { 1e9, 1e9 }, hi[2] = { -1e9, -1e9 }, lo_t = 0, hi_t = 0;   /* today's and tomorrow's range: each day's bars are coloured by its own */
    for (int i = 0; i < nh; i++) {
        int dd = ht[i] >= midnight;
        if (hc[i] < lo[dd]) { lo[dd] = hc[i]; if (!dd) lo_t = (double)ht[i]; }
        if (hc[i] > hi[dd]) { hi[dd] = hc[i]; if (!dd) hi_t = (double)ht[i]; }
        today += !dd;
    }
    /* the price now (its own unit, not the hour's mean), or of the hour under the pointer */
    bool hov = a->in && a->sp_hover >= 0 && a->sp_hover < a->sp_nbar_last;
    double c = hov ? a->sp_bar[a->sp_hover].cents : sp_shown(a->sp, cur);
    int cday = hov && a->sp_bar[a->sp_hover].t >= midnight;
    char big[32], unit[64], t1[8], t2[8];
    snprintf(big, sizeof(big), "%.1f", c);
    int y = TITLE_H + 6;
    wlwin_text_sized(w, 14, y, big, 2.2, true, price_colour(c, lo[cday], hi[cday]), 0);
    int bx = 14 + wlwin_text_sized_w(w, big, 2.2, true) + 8;
    time_t ts = hov ? a->sp_bar[a->sp_hover].t : d->t[cur], te = hov ? ts + 3600 : d->t[cur] + d->step;
    hm_text(ts, t1, sizeof(t1));
    hm_text(te, t2, sizeof(t2));
    text(w, bx, y + 2, "c/kWh", lm_theme.text);
    snprintf(unit, sizeof(unit), "%s, %s-%s", !hov ? tr("now") : cday ? tr("tomorrow") : tr("today"), t1, t2);
    text_fit(w, bx, y + LM_FONT_H + 6, unit, w->bw - bx - 10, lm_theme.text_dim);
    y += (int)(LM_FONT_H * 2.2) + 10;
    /* the bars: the whole price, its fixed part (network, fees) darker at the bottom, a strip under the hours a price rule takes */
    int bottom = w->bh - 12 - LM_FONT_H - 10, top = y + 4;
    if (nh && bottom - top >= 24) {
        double cmax = 0.0, cmin = 0.0;
        for (int i = 0; i < nh; i++) {
            cmax = fmax(cmax, hc[i]);
            cmin = fmin(cmin, hc[i]);
        }
        if (cmax - cmin < 1.0)
            cmax = cmin + 1.0;
        int x0 = 12, x1 = w->bw - 12, span = x1 - x0;
        int zero = top + (int)((bottom - top) * cmax / (cmax - cmin));
        for (int i = 0; i < nh && i < 72; i++) {
            int bx0 = x0 + span * i / nh, bx1 = x0 + span * (i + 1) / nh - 1, bwid = LM_MAX(1, bx1 - bx0);
            int bh = (int)((bottom - top) * fabs(hc[i]) / (cmax - cmin) + 0.5);
            bool now_hour = now >= ht[i] && now < ht[i] + 3600, hv = a->in && a->sp_hover == i, past = ht[i] + 3600 <= now;
            int dd = ht[i] >= midnight;
            uint32_t col = price_colour(hc[i], lo[dd], hi[dd]);
            if (past)
                col = over(col, lm_theme.card, 0x70);                   /* the past is dimmer */
            if (hv)
                col = over(col, 0xffffff, 0x50);
            int by = hc[i] >= 0.0 ? zero - LM_MAX(bh, 1) : zero;
            wlwin_fill(w, bx0, by, bwid, LM_MAX(bh, 1), col);
            if (hc[i] > 0.0 && hf[i] > 0.0) {
                int fh = (int)((bottom - top) * fmin(hf[i], hc[i]) / (cmax - cmin) + 0.5);
                if (fh > 0)
                    wlwin_fill(w, bx0, zero - fh, bwid, fh, over(col, lm_theme.card, 0x80));
            }
            if (now_hour)
                wlwin_fill(w, bx0, top - 3, bwid, 2, lm_theme.text_bright);
            bool planned = false;
            for (int k = 0; k < a->sp_nplan; k++)
                planned |= a->sp_plan[k].from < ht[i] + 3600 && a->sp_plan[k].to > ht[i];
            if (planned)
                wlwin_fill(w, bx0, bottom + 3, bwid + (i + 1 < nh ? 1 : 0), 3, past ? over(0x3fb6c8, lm_theme.card, 0x70) : 0x3fb6c8);
            a->sp_bar[a->sp_nbar].x = bx0;
            a->sp_bar[a->sp_nbar].w = LM_MAX(1, bx1 - bx0 + 1);
            a->sp_bar[a->sp_nbar].t = ht[i];
            a->sp_bar[a->sp_nbar].cents = hc[i];
            a->sp_bar[a->sp_nbar].fixed = hf[i];
            a->sp_bar[a->sp_nbar].planned = planned;
            a->sp_nbar++;
            if (i && ht[i] == midnight) {                               /* midnight: tomorrow begins */
                wlwin_fill(w, bx0 - 1, top - 2, 1, bottom - top + 4, veil_mix(0x60));
                wlwin_text_small(w, bx0 + 3, top - 2, tr("tomorrow"), 0.75, lm_theme.text_dim, 0);
            }
        }
        if (cmin < 0.0)
            wlwin_fill(w, x0, zero, span, 1, veil_mix(0x50));
        a->sp_chart_y0 = top - 4;
        a->sp_chart_y1 = bottom + 6;
    }
    a->sp_nbar_last = a->sp_nbar;
    /* the line under them: the hovered hour's parts or the rule that takes it; else the next run of a rule, else today's cheapest and dearest */
    char *line = a->sp_foot;
    size_t ln = sizeof(a->sp_foot);
    int next = -1;
    for (int k = 0; k < a->sp_nplan; k++)
        if (a->sp_plan[k].to > now && (next < 0 || a->sp_plan[k].from < a->sp_plan[next].from))
            next = k;
    uint32_t fcol = lm_theme.text_dim;
    if (hov) {
        const time_t h0 = a->sp_bar[a->sp_hover].t;
        int k = -1;
        for (int q = 0; q < a->sp_nplan && k < 0; q++)
            if (a->sp_plan[q].from < h0 + 3600 && a->sp_plan[q].to > h0)
                k = q;
        if (k >= 0) {
            plan_text(a, k, now, line, ln);
            fcol = 0x3fb6c8;
        } else if (!a->sp->exchange_only) {
            double f = a->sp_bar[a->sp_hover].fixed;
            snprintf(line, ln, tr("Exchange %.1f + network and fees %.1f"), a->sp_bar[a->sp_hover].cents - f, f);
        } else {
            snprintf(line, ln, tr("The exchange's price with %g %% VAT"), a->sp->vat);
        }
    } else if (next >= 0) {
        plan_text(a, next, now, line, ln);
        fcol = 0x3fb6c8;
    } else if (today) {
        char l1[8], l2[8];
        hm_text((time_t)lo_t, l1, sizeof(l1));
        hm_text((time_t)hi_t, l2, sizeof(l2));
        snprintf(line, ln, tr("Low %.1f at %s   High %.1f at %s"), lo[0], l1, hi[0], l2);
    }
    text_fit(w, 14, w->bh - 10 - LM_FONT_H, line, w->bw - 28, fcol);
}

static void price_tick(struct app *a)
{
    if (!a->sp || a->screen_off)
        return;
    int64_t ms = wlrail_now();
    if (a->sp_ms && ms - a->sp_ms < 1000)
        return;
    a->sp_ms = ms;
    time_t now = time(NULL);
    if (sp_tick(a->sp, now))
        a->win.redraw = true;
    if (price_plan_read(a))
        a->win.redraw = true;
    static time_t minute;
    if (now / 60 != minute) {                                           /* the price changes every quarter of an hour */
        minute = now / 60;
        a->win.redraw = true;
    }
}

static int price_hit(const struct app *a, double x, double y)
{
    if (a->sp_settings || y < a->sp_chart_y0 || y > a->sp_chart_y1)
        return -1;
    for (int i = 0; i < a->sp_nbar_last; i++)
        if (x >= a->sp_bar[i].x && x < a->sp_bar[i].x + a->sp_bar[i].w)
            return i;
    return -1;
}

static int price_btn_at(const struct app *a, double x, double y)
{
    for (int i = 0; i < a->sp_nbtn; i++)
        if (in_rect(a->sp_btn[i].r, x, y))
            return i;
    return -1;
}

/* A button of the card: the cog, Done, or a setting one step on (it is saved at once: the smart home's rules use it too). */
static bool price_press(struct app *a, uint32_t serial)
{
    int b = price_btn_at(a, a->px, a->py);
    if (b < 0) {
        if (a->py >= TITLE_H) {                                         /* the body carries the card */
            wlwin_move(&a->win, serial);
            return true;
        }
        return false;
    }
    const char *n = a->sp_btn[b].name;
    struct spot *sp = a->sp;
    size_t l = strlen(n);
    int dir = l && n[l - 1] == '+' ? 1 : -1;
    bool save = true;
    if (!strcmp(n, "settings")) {
        a->sp_settings = true;
        save = false;
    } else if (!strcmp(n, "done")) {
        a->sp_settings = false;
        save = false;
    } else if (!strncmp(n, "show", 4)) {
        sp->exchange_only = !sp->exchange_only;
    } else if (!strncmp(n, "net", 3)) {
        sp_set_network(sp, (sp->net + dir + SP_NET_COUNT) % SP_NET_COUNT);
    } else if (!strncmp(n, "vat", 3)) {
        sp->vat = LM_CLAMP(round(sp->vat) + dir, 0, 50);
    } else if (!strncmp(n, "margin", 6)) {
        sp->margin = LM_CLAMP(round(sp->margin * 20.0 + dir) / 20.0, -5.0, 10.0);
    }
    if (save) {
        sp_save(sp);
        sp_tick(sp, time(NULL));
    }
    a->sp_btn_hover = -1;
    a->win.redraw = true;
    return true;
}

void price_dump(struct app *a, FILE *f)
{
    time_t now = time(NULL);
    const struct sp_data *d = &a->sp->d;
    int cur = sp_at(d, now);
    fprintf(f, "price units=%d step=%d now=%d cents=%.2f area=%s vat=%g show=%s net=%s margin=%.2f bars=%d plan=%d settings=%d busy=%d failed=%d w=%d h=%d "
               "zoom=%d\n", d->n, d->step, cur, cur >= 0 ? sp_shown(a->sp, cur) : 0.0, a->sp->area, a->sp->vat, a->sp->exchange_only ? "exchange" : "all",
            sp_net_word(a->sp->net), a->sp->margin, a->sp_nbar, a->sp_nplan, a->sp_settings, sp_busy(a->sp), a->sp->failed, a->win.bw, a->win.bh, a->zoom);
    for (int i = 0; i < a->sp_nbar; i++)
        fprintf(f, "pbar %d %d %d %ld %.2f %.2f %d\n", i, a->sp_bar[i].x, a->sp_bar[i].w, (long)a->sp_bar[i].t, a->sp_bar[i].cents, a->sp_bar[i].fixed,
                a->sp_bar[i].planned);
    for (int i = 0; i < a->sp_nbtn; i++)
        fprintf(f, "pbtn %s %d %d %d %d\n", a->sp_btn[i].name, a->sp_btn[i].r.x, a->sp_btn[i].r.y, a->sp_btn[i].r.w, a->sp_btn[i].r.h);
    fprintf(f, "pfoot %s\nchart %d %d hover=%d\nok\n", a->sp_foot, a->sp_chart_y0, a->sp_chart_y1, a->sp_hover);
}

/* ---- the music: what mellagui-music plays ---- */

enum { MB_PREV, MB_PLAY, MB_NEXT, MB_BAR, MB_OPEN, MB_COUNT };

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

/* the player's words to its socket ("cmd\0arg\0"); false when no player took them */
static bool music_send(const char *cmd, const char *arg)
{
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    char path[PATH_MAX];
    runtime_file("mellagui-music.sock", path, sizeof(path));
    if (strlen(path) >= sizeof(sa.sun_path))
        return false;
    memcpy(sa.sun_path, path, strlen(path) + 1);
    char msg[128];
    size_t n = (size_t)snprintf(msg, sizeof(msg), "%s", cmd) + 1;
    if (arg)
        n += (size_t)snprintf(msg + n, sizeof(msg) - n, "%s", arg) + 1;
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return false;
    bool ok = sendto(fd, msg, n, MSG_DONTWAIT, (struct sockaddr *)&sa, sizeof(sa)) == (ssize_t)n;
    close(fd);
    return ok;
}

static void music_start_player(const char *background)
{
    pid_t child = fork();
    if (child == 0) {
        if (fork() == 0) {
            setsid();
            signal(SIGCHLD, SIG_DFL);
            char self[4096], prog[4200];
            ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
            self[n > 0 ? n : 0] = 0;
            char *slash = strrchr(self, '/');
            if (slash) {
                *slash = 0;
                snprintf(prog, sizeof(prog), "%s/mellagui-music", self);
                if (background)
                    execl(prog, "mellagui-music", "--background", background, (char *)NULL);
                else
                    execl(prog, "mellagui-music", (char *)NULL);
            }
            if (background)
                execlp("mellagui-music", "mellagui-music", "--background", background, (char *)NULL);
            execlp("mellagui-music", "mellagui-music", (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (child > 0)
        waitpid(child, NULL, 0);
}

static void music_cover_load(struct app *a)
{
    free(a->mu.px);
    a->mu.px = NULL;
    a->mu.cw = a->mu.ch = 0;
    a->mu.cover_loaded = a->mu.cover;
    if (!a->mu.cover)
        return;
    char path[PATH_MAX];
    runtime_file("mellagui-music.cover.ppm", path, sizeof(path));
    FILE *f = fopen(path, "rb");
    if (!f)
        return;
    int w = 0, h = 0, max = 0;
    if (fscanf(f, "P6 %d %d %d", &w, &h, &max) == 3 && fgetc(f) != EOF && w > 0 && h > 0 && w <= 1024 && h <= 1024 && max == 255) {
        uint8_t *rgb = malloc((size_t)w * (size_t)h * 3);
        a->mu.px = malloc((size_t)w * (size_t)h * sizeof(uint32_t));
        if (rgb && a->mu.px && fread(rgb, 3, (size_t)w * (size_t)h, f) == (size_t)w * (size_t)h) {
            for (size_t i = 0; i < (size_t)w * (size_t)h; i++)
                a->mu.px[i] = 0xff000000u | (uint32_t)rgb[i * 3] << 16 | (uint32_t)rgb[i * 3 + 1] << 8 | rgb[i * 3 + 2];
            a->mu.cw = w;
            a->mu.ch = h;
        } else {
            free(a->mu.px);
            a->mu.px = NULL;
        }
        free(rgb);
    }
    fclose(f);
}

/* The key=value lines of the player's .now file or of the session file. False when it cannot be opened. */
static bool music_parse(struct app *a, const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return false;
    char line[700];
    a->mu.title[0] = a->mu.artist[0] = a->mu.album[0] = 0;
    a->mu.cover = 0;
    a->mu.pid = 0;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\n")] = 0;
        char *eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq = 0;
        const char *k = line, *v = eq + 1;
        if (!strcmp(k, "pid")) a->mu.pid = atoi(v);
        else if (!strcmp(k, "state")) snprintf(a->mu.state, sizeof(a->mu.state), "%s", v);
        else if (!strcmp(k, "title")) snprintf(a->mu.title, sizeof(a->mu.title), "%s", v);
        else if (!strcmp(k, "artist")) snprintf(a->mu.artist, sizeof(a->mu.artist), "%s", v);
        else if (!strcmp(k, "album")) snprintf(a->mu.album, sizeof(a->mu.album), "%s", v);
        else if (!strcmp(k, "length")) a->mu.length = atof(v);
        else if (!strcmp(k, "pos")) a->mu.pos = atof(v);
        else if (!strcmp(k, "at")) a->mu.at = atoll(v);
        else if (!strcmp(k, "cover")) a->mu.cover = atoi(v);
        else if (!strcmp(k, "shuffle")) a->mu.shuffle = atoi(v);
        else if (!strcmp(k, "repeat")) snprintf(a->mu.repeat, sizeof(a->mu.repeat), "%s", v);
        else if (!strcmp(k, "queue")) a->mu.queue = atoi(v);
        else if (!strncmp(k, "song", 5)) break;                         /* (the session's list of songs: the head has all the card needs) */
    }
    fclose(f);
    return true;
}

/* no player: the last session (mellagui-music's music-session in the config folder), read again when it changed */
static void music_saved_read(struct app *a)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    char path[PATH_MAX];
    if (x && *x)
        snprintf(path, sizeof(path), "%.3000s/mellagui/music-session", x);
    else
        snprintf(path, sizeof(path), "%.3000s/.config/mellagui/music-session", home ? home : "/tmp");
    struct stat st;
    if (stat(path, &st) < 0) {
        if (a->mu.saved)
            a->win.redraw = true;
        a->mu.saved = false;
        a->mu.smtime_ns = 0;
        return;
    }
    int64_t m = (int64_t)st.st_mtim.tv_sec * 1000000000 + st.st_mtim.tv_nsec;
    if (m == a->mu.smtime_ns && st.st_size == a->mu.ssize)
        return;
    a->mu.smtime_ns = m;
    a->mu.ssize = st.st_size;
    a->win.redraw = true;
    if (!music_parse(a, path)) {
        a->mu.saved = false;
        return;
    }
    a->mu.saved = a->mu.title[0] != 0;
    snprintf(a->mu.state, sizeof(a->mu.state), "paused");
    a->mu.at = 0;
    a->mu.cover = 1 << 30;                                              /* (its own number: the cover file of the song that was playing) */
    if (a->mu.saved)
        music_cover_load(a);
}

/* the player's file again when it changed; nothing when the player is gone */
static void music_read(struct app *a)
{
    char path[PATH_MAX];
    runtime_file("mellagui-music.now", path, sizeof(path));
    struct stat st;
    bool had = a->mu.have;
    if (stat(path, &st) < 0) {
        a->mu.have = false;
        a->mu.mtime_ns = 0;
    } else if ((int64_t)st.st_mtim.tv_sec * 1000000000 + st.st_mtim.tv_nsec != a->mu.mtime_ns || st.st_size != a->mu.size) {
        a->mu.mtime_ns = (int64_t)st.st_mtim.tv_sec * 1000000000 + st.st_mtim.tv_nsec;
        a->mu.size = st.st_size;
        if (music_parse(a, path)) {
            a->mu.have = a->mu.pid > 0;
            if (a->mu.cover != a->mu.cover_loaded)
                music_cover_load(a);
        }
        a->win.redraw = true;
    }
    if (a->mu.have && kill(a->mu.pid, 0) < 0 && errno == ESRCH)        /* (a player that crashed leaves its file) */
        a->mu.have = false;
    if (a->mu.have) {
        a->mu.saved = false;
        a->mu.smtime_ns = 0;                                            /* (the session is read again when the player ends) */
    } else {
        if (had)
            a->mu.saved = false;
        music_saved_read(a);
    }
    if (had != a->mu.have)
        a->win.redraw = true;
}

/* nothing to show: no player and nothing remembered, or a player with nothing */
static bool music_idle(const struct app *a)
{
    return a->mu.have ? !strcmp(a->mu.state, "stopped") : !a->mu.saved;
}

static double music_pos(const struct app *a)
{
    if (a->mu.seeking)
        return a->mu.seek_to;
    double p = a->mu.pos + (!strcmp(a->mu.state, "playing") ? (double)(wall_ms() - a->mu.at) / 1000.0 : 0);
    if (a->mu.length > 0 && p > a->mu.length)
        p = a->mu.length;
    return p < 0 ? 0 : p;
}

/* where the parts are: the cover square, the text column, the time bar, the three buttons (or the one "Open Music") */
struct music_lay {
    struct lm_rect cover, bar, btn[MB_COUNT];
    int tx, tw, ty;
};

static void music_layout(const struct app *a, struct music_lay *L)
{
    const struct wlwin *w = &a->win;
    int top = TITLE_H + 8, bottom = w->bh - 10;
    int cs = LM_CLAMP(bottom - top, 40, 140);
    if (cs > w->bw / 2 - 12)
        cs = LM_MAX(40, w->bw / 2 - 12);
    L->cover = (struct lm_rect){ 12, top, cs, cs };
    L->tx = 12 + cs + 12;
    L->tw = LM_MAX(40, w->bw - L->tx - 12);
    L->ty = top;
    int by = bottom - 28;
    L->bar = (struct lm_rect){ L->tx, by - 16, L->tw, 8 };
    int d = 28, gap = 10, x0 = L->tx + (L->tw - 3 * d - 2 * gap) / 2;
    for (int i = 0; i < 3; i++)
        L->btn[i] = (struct lm_rect){ x0 + i * (d + gap), by, d, d };
    L->btn[MB_BAR] = (struct lm_rect){ L->bar.x, L->bar.y - 6, L->bar.w, L->bar.h + 12 };
    int ow = lm_font_text_width(tr("Open Music")) + 28;
    L->btn[MB_OPEN] = (struct lm_rect){ L->tx, top + LM_FONT_H * 2 + 16, LM_MIN(ow, L->tw), 28 };
}

static void time_text(double s, char *out, size_t n)
{
    int t = (int)(s + 0.5);
    if (t >= 3600)
        snprintf(out, n, "%d:%02d:%02d", t / 3600, t / 60 % 60, t % 60);
    else
        snprintf(out, n, "%d:%02d", t / 60, t % 60);
}

static void music_icon(struct wlwin *w, struct lm_rect r, int which, bool playing, uint32_t c)
{
    int cx = r.x + r.w / 2, cy = r.y + r.h / 2;
    if (which == MB_PLAY && playing) {                                  /* two bars */
        wlwin_fill(w, cx - 5, cy - 6, 4, 12, c);
        wlwin_fill(w, cx + 1, cy - 6, 4, 12, c);
        return;
    }
    int dir = which == MB_PREV ? -1 : 1, x0 = which == MB_PLAY ? cx - 3 : cx - dir * 4;
    for (int i = 0; i <= 6; i++) {                                      /* a triangle, pointing `dir` */
        int x = x0 + dir * i, h = 6 - i;
        wlwin_fill(w, x, cy - h, 1, 2 * h + 1, c);
    }
    if (which != MB_PLAY)                                               /* and a bar at its point */
        wlwin_fill(w, dir > 0 ? x0 + 7 : x0 - 8, cy - 6, 2, 13, c);
}

/* ---- mail ---- */

#define MAIL_ROW (2 * LM_FONT_H + 12)

static uint32_t mail_col(const struct app *a, int i)
{
    int ac = a->ml.row[i].acct;
    return ac >= 0 && ac < (int)LM_ARRAY_LEN(a->ml.col) ? a->ml.col[ac] : 0;
}

/* The colour of the "N unread" badge: the mark of the account when all the unread mail is in one account that has a mark, else the theme's accent. */
static uint32_t mail_badge_col(const struct app *a)
{
    int with = -1, n = 0;
    for (int i = 0; i < (int)LM_ARRAY_LEN(a->ml.unseen); i++)
        if (a->ml.unseen[i] > 0) {
            with = i;
            n++;
        }
    return n == 1 && a->ml.col[with] ? (0xff000000u | a->ml.col[with]) : lm_theme.accent;
}

static int mail_rows(const struct app *a) { return LM_MAX(1, (a->win.bh - TITLE_H - 10) / MAIL_ROW); }

/* The watcher (one a session: a second one ends at once) is what asks the servers; the card only reads. */
static void mail_watcher(void)
{
    const char *e = getenv("MELLAGUI_MAIL_WATCH");
    if (e && !strcmp(e, "0"))
        return;
    pid_t child = fork();
    if (child == 0) {
        if (fork() == 0) {
            setsid();
            signal(SIGCHLD, SIG_DFL);
            char self[4096], prog[4200];
            ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
            self[n > 0 ? n : 0] = 0;
            char *slash = strrchr(self, '/');
            if (slash) {
                *slash = 0;
                snprintf(prog, sizeof(prog), "%s/mellagui-mail", self);
                execl(prog, "mellagui-mail", "--watch", (char *)NULL);
            }
            _exit(127);
        }
        _exit(0);
    }
    if (child > 0)
        waitpid(child, NULL, 0);
}

static void mail_tick(struct app *a)
{
    if (a->kind != G_MAIL || a->screen_off)
        return;
    int64_t ms = wlrail_now();
    if (!a->ml.spawned || ms - a->ml.spawned > 60000) {         /* (it may have ended: no account then, or a new password since) */
        a->ml.spawned = ms;
        mail_watcher();
    }
    if (a->ml.ms && ms - a->ml.ms < 1000)
        return;
    a->ml.ms = ms;
    char path[PATH_MAX], line[400];
    runtime_file("mellagui-mail-card", path, sizeof(path));
    struct stat st;
    if (stat(path, &st) != 0)
        return;
    int64_t m = (int64_t)st.st_mtim.tv_sec * 1000000000 + st.st_mtim.tv_nsec;
    if (a->ml.have && m == a->ml.mtime_ns)
        return;
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    a->ml.have = true;
    a->ml.mtime_ns = m;
    a->ml.n = a->ml.unread = 0;
    memset(a->ml.col, 0, sizeof(a->ml.col));
    memset(a->ml.unseen, 0, sizeof(a->ml.unseen));
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\n")] = 0;
        int acct, unseen;
        unsigned uid, rgb;
        if (sscanf(line, "c %d %x", &acct, &rgb) == 2) {
            if (acct >= 0 && acct < (int)LM_ARRAY_LEN(a->ml.col))
                a->ml.col[acct] = rgb & 0xffffff;
        } else if (sscanf(line, "a %d %d", &acct, &unseen) == 2) {
            a->ml.unread += unseen;
            if (acct >= 0 && acct < (int)LM_ARRAY_LEN(a->ml.unseen))
                a->ml.unseen[acct] = unseen;
        } else if (sscanf(line, "m %d %u", &acct, &uid) == 2 && a->ml.n < (int)LM_ARRAY_LEN(a->ml.row)) {
            char *from = strchr(line, '\t'), *subject = from ? strchr(from + 1, '\t') : NULL;
            if (!subject)
                continue;
            *subject = 0;
            a->ml.row[a->ml.n].acct = acct;
            a->ml.row[a->ml.n].uid = uid;
            snprintf(a->ml.row[a->ml.n].from, sizeof(a->ml.row[0].from), "%s", from + 1);
            snprintf(a->ml.row[a->ml.n].subject, sizeof(a->ml.row[0].subject), "%s", subject + 1);
            a->ml.n++;
        }
    }
    fclose(f);
    a->ml.top = LM_CLAMP(a->ml.top, 0, LM_MAX(a->ml.n - mail_rows(a), 0));
    a->win.redraw = true;
}

static void mail_bar(const struct app *a, struct wlsbar *s)
{
    *s = (struct wlsbar){ a->win.bw - wlsbar_w() - 3, TITLE_H + 4, wlsbar_w(), a->win.bh - TITLE_H - 10, a->ml.n, mail_rows(a), a->ml.top };
}

static void paint_mail(struct app *a)
{
    struct wlwin *w = &a->win;
    card_base(w);
    header(w, tr("Mail"), 14);
    if (a->ml.unread) {
        char t[32];
        snprintf(t, sizeof(t), tr("%d unread"), a->ml.unread);
        pill_badge(w, t, w->bw - 36, mail_badge_col(a));
    }
    if (!a->ml.n) {
        text_wrap(w, 14, TITLE_H + 10, a->ml.have ? tr("No unread mail.") : tr("Looking... (an account needs its password remembered: mellagui-mail)."), w->bw - 28, 4,
                  lm_theme.text_dim);
        return;
    }
    struct wlsbar sb;
    mail_bar(a, &sb);
    int rows = mail_rows(a), wide = w->bw - 28 - (wlsbar_on(&sb) ? wlsbar_w() : 0);
    for (int k = 0; k < rows && a->ml.top + k < a->ml.n; k++) {
        int y = TITLE_H + 4 + k * MAIL_ROW, i = a->ml.top + k;
        uint32_t col = mail_col(a, i);
        if (col)                                                /* the colour mark of the letter's account: a bar at the left edge of the row */
            wlwin_round_fill(w, 5, y + 4, 3, MAIL_ROW - 8, 1, col);
        text_fit(w, 14, y + 4, a->ml.row[i].from, wide, lm_theme.text_bright);
        text_fit(w, 14, y + 6 + LM_FONT_H, a->ml.row[i].subject, wide, lm_theme.text_dim);
    }
    wlsbar_paint(w, &sb, false);
}

/* A press: a letter is opened (in Mail), the empty card opens Mail. */
static bool mail_press(struct app *a)
{
    if (a->py < TITLE_H)
        return false;
    struct wlsbar sb;
    mail_bar(a, &sb);
    int hit = wlsbar_press(&sb, a->px, a->py, &a->ml.top, &a->ml.grab);
    if (hit) {
        a->ml.held = hit == 1;
        a->win.redraw = true;
        return true;
    }
    int i = a->ml.top + (int)(a->py - TITLE_H - 4) / MAIL_ROW;
    pid_t child = fork();
    if (child == 0) {
        if (fork() == 0) {
            setsid();
            signal(SIGCHLD, SIG_DFL);
            char self[4096], prog[4200], acct[16], uid[16];
            ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
            self[n > 0 ? n : 0] = 0;
            char *slash = strrchr(self, '/');
            if (slash)
                *slash = 0;
            snprintf(prog, sizeof(prog), "%s/mellagui-mail", self);
            if (i >= 0 && i < a->ml.n) {
                snprintf(acct, sizeof(acct), "%d", a->ml.row[i].acct);
                snprintf(uid, sizeof(uid), "%u", a->ml.row[i].uid);
                execl(prog, "mellagui-mail", "--open", acct, uid, (char *)NULL);
            }
            execl(prog, "mellagui-mail", (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (child > 0)
        waitpid(child, NULL, 0);
    return true;
}

static void mail_drag(struct app *a)
{
    struct wlsbar sb;
    mail_bar(a, &sb);
    a->ml.top = wlsbar_drag(&sb, a->py, a->ml.grab);
    a->win.redraw = true;
}

void mail_dump(struct app *a, FILE *f)
{
    fprintf(f, "mail n=%d unread=%d w=%d h=%d badge=%06x\n", a->ml.n, a->ml.unread, a->win.bw, a->win.bh, mail_badge_col(a) & 0xffffff);
    for (int k = 0; k < mail_rows(a) && a->ml.top + k < a->ml.n; k++)
    {
        fprintf(f, "mrow %d %d %d %u %s\n", k, 40, TITLE_H + 4 + k * MAIL_ROW + MAIL_ROW / 2, a->ml.row[a->ml.top + k].uid, a->ml.row[a->ml.top + k].subject);
        fprintf(f, "mcol %d %06x\n", k, mail_col(a, a->ml.top + k));
    }
    fprintf(f, "ok\n");
}

/* ---- stocks ---- */

static void stocks_tick(struct app *a)
{
    if (!a->st || a->screen_off)
        return;
    int64_t ms = wlrail_now();
    if (a->st_ms && ms - a->st_ms < 1000)
        return;
    a->st_ms = ms;
    time_t now = time(NULL);
    if (st_tick(a->st, now))
        a->win.redraw = true;
    static time_t looked;                                               /* the price alerts' process runs while alerts wait (the card starts with the session) */
    if (now - looked >= 60 || looked == 0) {
        looked = now;
        if (st_alerts_armed(a->st, now))
            st_alerts_spawn();
    }
}

static uint32_t stocks_colour(double d)
{
    return !isfinite(d) || fabs(d) < 1e-12 ? lm_theme.text_dim : d > 0 ? lm_theme.btn_green : lm_theme.btn_red;
}

/* Today's change of the holdings in euros (NAN when none is known) and how many holdings there are. */
static double stocks_day(const struct stocks *s, double *value, int *held)
{
    double day = 0.0, val = 0.0;
    int known = 0;
    *held = 0;
    for (int i = 0; i < s->n; i++) {
        const struct st_item *it = &s->item[i];
        if (it->qty <= 0.0)
            continue;
        (*held)++;
        const struct st_quote *q = st_quote_of(s, it->sym);
        const struct st_meta *m = st_meta_of(s, it->sym);
        double rate = m ? st_eur(s, m->currency) / st_total_rate(s) : NAN;   /* (into the totals' currency: stocks.h) */
        if (!q || !isfinite(q->price) || !isfinite(rate))
            continue;
        known++;
        val += q->price * it->qty * rate;
        if (isfinite(q->prev))
            day += (q->price - q->prev) * it->qty * rate;
    }
    *value = known ? val : NAN;
    return known ? day : NAN;
}

static void paint_stocks(struct app *a)
{
    struct wlwin *w = &a->win;
    const struct stocks *s = a->st;
    card_base(w);
    header(w, tr("Stocks"), 14);
    int held = 0;
    double value, day = stocks_day(s, &value, &held);
    if (held && isfinite(day)) {                                        /* the holdings' day in the title bar */
        char t[48];
        snprintf(t, sizeof(t), "%+.2f %s", day, st_total_sign(s));
        pill_badge(w, t, w->bw - 36, stocks_colour(day));
    }
    a->st_rows = 0;
    if (!s->n) {
        text_wrap(w, 14, TITLE_H + 10, tr("No stocks yet: add some in the Stocks window (double click here)."), w->bw - 28, 3, lm_theme.text_dim);
        return;
    }
    int row_h = LM_FONT_H + 14, y = TITLE_H + 6, rows = LM_MAX(0, (w->bh - y - 8) / row_h);
    for (int i = 0; i < s->n && i < rows; i++, y += row_h) {
        const struct st_item *it = &s->item[i];
        const struct st_quote *q = st_quote_of(s, it->sym);
        double chg = q && isfinite(q->prev) && q->prev != 0.0 ? (q->price - q->prev) / q->prev * 100.0 : NAN;
        char price[40], pct[24];
        st_price_text(s, it->sym, q ? q->price : NAN, price, sizeof(price));
        if (isfinite(chg))
            snprintf(pct, sizeof(pct), "%+.2f%%", chg);
        else
            snprintf(pct, sizeof(pct), "-");
        int ty = y + (row_h - LM_FONT_H) / 2, pw = lm_font_text_width("+00.00%") + 12, pctx = w->bw - 12 - pw;
        int prw = lm_font_text_width(price), prx = pctx - 8 - prw;
        int symw = LM_MIN(lm_font_text_width(it->sym), LM_MAX(40, prx - 8 - 14));   /* the symbol first, the curve in what is left (up to 70) */
        int sx = 14 + symw + 10, sw = LM_MIN(70, prx - 8 - sx);
        if (sw < 24) {                                                  /* narrow: no curve */
            sw = 0;
            symw = prx - 8 - 14;
        } else {
            sx = prx - 8 - sw;
        }
        text_fit(w, 14, ty, it->sym, symw, it->qty > 0.0 ? lm_theme.text_bright : lm_theme.text);
        if (sw > 0 && q && q->n >= 2) {
            double lo = q->c[0], hi = q->c[0];
            for (int k = 0; k < q->n; k++) {
                lo = fmin(lo, q->c[k]);
                hi = fmax(hi, q->c[k]);
            }
            if (isfinite(q->prev)) {
                lo = fmin(lo, q->prev);
                hi = fmax(hi, q->prev);
            }
            if (hi - lo < 1e-12)
                hi = lo + 1.0;
            int top = y + 4, h = row_h - 8;
            if (isfinite(q->prev)) {
                int ry = top + h - 1 - (int)((q->prev - lo) / (hi - lo) * (h - 1) + 0.5);
                for (int xx = sx; xx < sx + sw; xx += 4)
                    wlwin_fill(w, xx, ry, 2, 1, veil_mix(0x50));
            }
            double t0 = (double)q->t[0], t1 = (double)q->t[q->n - 1];
            if (t1 <= t0)
                t1 = t0 + 1.0;
            uint32_t col = stocks_colour(chg);
            int px0 = -1, py0 = 0;
            for (int k = 0; k < q->n; k++) {
                int xx = sx + (int)(((double)q->t[k] - t0) / (t1 - t0) * (sw - 1) + 0.5);
                int yy = top + h - 1 - (int)((q->c[k] - lo) / (hi - lo) * (h - 1) + 0.5);
                if (px0 >= 0)
                    wlrail_line(w, px0, py0, xx, yy, 1, col);
                px0 = xx;
                py0 = yy;
            }
        }
        text(w, prx, ty, price, lm_theme.text);
        struct lm_rect pr = lm_rect_make(pctx, y + 4, pw, row_h - 8);
        rr(w, pr, (row_h - 8) / 2, stocks_colour(chg));
        text_centered(w, pr, pct, lm_theme.on_colour);
        a->st_rows++;
    }
    if (a->st_rows < s->n && rows > 0) {                                /* more than fit: say how many */
        char more[32];
        snprintf(more, sizeof(more), "+%d", s->n - a->st_rows);
        wlwin_text(w, 14, w->bh - LM_FONT_H - 2, more, 1, lm_theme.text_dim, 0);
    }
}

void stocks_dump(struct app *a, FILE *f)
{
    const struct stocks *s = a->st;
    int held = 0;
    double value, day = stocks_day(s, &value, &held);
    fprintf(f, "stocks n=%d rows=%d quotes=%d held=%d day=%.2f value=%.2f busy=%d failed=%d w=%d h=%d zoom=%d\n", s->n, a->st_rows, s->nq, held, day, value,
            st_busy(s), s->failed, a->win.bw, a->win.bh, a->zoom);
    for (int i = 0; i < a->st_rows; i++) {
        const struct st_quote *q = st_quote_of(s, s->item[i].sym);
        fprintf(f, "srow %d %s price=%.6g prev=%.6g\n", i, s->item[i].sym, q ? q->price : NAN, q ? q->prev : NAN);
    }
    fprintf(f, "ok\n");
}

/* ---- eyes: what the eye tracker sees ------------------------------------------------------------------------------------------------------------------- */

static const char *const eyes_status[] = { "starting", "absent", "noaccess", "busy", "silent", "streaming" };

static const char *eye_word(const struct tobii_eye *e)
{
    return e->gaze ? "tracking" : e->seen ? "seen" : "none";
}

/* The advice line: where the head should go so that the tracker sees it better. */
static const char *eyes_advice(const struct tobii_state *s)
{
    double x = 0, y = 0, z = 0;
    int n = 0;
    for (int i = 0; i < 2; i++)
        if (s->eye[i].seen) {
            x += s->eye[i].box[0];
            y += s->eye[i].box[1];
            z += s->eye[i].box[2];
            n++;
        }
    if (!n)
        return tr("No eyes in view");
    x /= n, y /= n, z /= n;
    if (y > 0.85)
        return tr("Low in view: sit higher or tilt the screen");
    if (y < 0.15)
        return tr("High in view: sit lower or tilt the screen");
    if (x > 0.85)
        return tr("Move to the right");
    if (x < 0.15)
        return tr("Move to the left");
    if (z < 0.12)
        return tr("Too close");
    if (z > 0.88)
        return tr("Too far");
    return tr("Good position");
}

/* The words of the card (the picture's places are rounded to 1 %, so that noise alone does not repaint it). */
static void eyes_key(const struct tobii_state *s, char *out, size_t cap)
{
    int len = snprintf(out, cap, "%d %d", s->status, s->hz / 5);
    for (int i = 0; i < 2 && len > 0 && len < (int)cap; i++) {
        const struct tobii_eye *e = &s->eye[i];
        len += snprintf(out + len, cap - (size_t)len, " %d%d %.0f %.0f %.0f %.1f", e->seen, e->gaze, e->box[0] * 100, e->box[1] * 100, e->dist_mm / 10, e->pupil_mm);
    }
}

/* The button's state outlives the card: the file is there while the tracker is switched off. */
static bool eyes_off_path(char *out, size_t cap)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    char dir[PATH_MAX];
    if (x && *x)
        snprintf(dir, sizeof(dir), "%s/mellagui", x);
    else if (h && *h)
        snprintf(dir, sizeof(dir), "%s/.config/mellagui", h);
    else
        return false;
    mkdir(dir, 0700);
    return snprintf(out, cap, "%s/eyes-card.off", dir) < (int)cap;
}

/* The gaze bubble's wish, kept the same way: the file eyes-card.bubble is there while it is on. */
static void bubble_save(bool on)
{
    char path[PATH_MAX], file[PATH_MAX];
    if (!eyes_off_path(path, sizeof(path)) || snprintf(file, sizeof(file), "%.*sbubble", (int)strlen(path) - 3, path) >= (int)sizeof(file))
        return;
    FILE *f = on ? fopen(file, "w") : NULL;
    if (f)
        fclose(f);
    else if (!on)
        unlink(file);
}

static bool bubble_saved(void)
{
    char path[PATH_MAX], file[PATH_MAX];
    return eyes_off_path(path, sizeof(path)) && snprintf(file, sizeof(file), "%.*sbubble", (int)strlen(path) - 3, path) < (int)sizeof(file) &&
           access(file, F_OK) == 0;
}

static double mono_s(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static void gaze_send(void *data, const char *key, const char *value)
{
    struct app *a = data;
    send_set(a, key, value);
    wlc_flush(a->win.c);
}

static bool inside_btn(const struct app *a, struct lm_rect r) { return a->px >= r.x && a->px < r.x + r.w && a->py >= r.y && a->py < r.y + r.h; }

static bool eyes_press(struct app *a)
{
    struct lm_rect r = a->eyes_btn;
    if (!a->eyes_off && (inside_btn(a, a->ring_btn) || inside_btn(a, a->cal_btn))) {
        a->gaze.send = gaze_send;
        a->gaze.data = a;
        if (inside_btn(a, a->ring_btn) && a->gaze.stage != GAZE_OFF)
            gaze_stop(&a->gaze);
        else
            gaze_start(&a->gaze, inside_btn(a, a->cal_btn), mono_s());
        a->bubble_wanted = false;
        bubble_save(a->gaze.stage != GAZE_OFF);
        a->win.redraw = true;
        return true;
    }
    if (a->px < r.x || a->px >= r.x + r.w || a->py < r.y || a->py >= r.y + r.h)
        return false;
    a->eyes_off = !a->eyes_off;
    char path[PATH_MAX];
    if (eyes_off_path(path, sizeof(path))) {
        FILE *f = a->eyes_off ? fopen(path, "w") : NULL;
        if (f)
            fclose(f);
        else if (!a->eyes_off)
            unlink(path);
    }
    if (a->eyes_off) {
        gaze_stop(&a->gaze);
        a->bubble_wanted = false;
        bubble_save(false);
        tobii_stop();                                                   /* now: the infrared lights go out */
    }
    return true;
}

static void zoom_rects(const struct app *a, struct lm_rect *minus, struct lm_rect *label, struct lm_rect *plus);

static void paint_eyes(struct app *a)
{
    struct wlwin *w = &a->win;
    struct tobii_state s = tobii_get();
    eyes_key(&s, a->eyes_shown, sizeof(a->eyes_shown));
    card_base(w);
    header(w, tr("Eyes"), 14);
    const char *label = a->eyes_off ? tr("Turn on") : tr("Turn off");
    int lw = lm_font_text_width(label) + 16;
    a->eyes_btn = lm_rect_make(w->bw - 36 - lw, (TITLE_H - 18) / 2, lw, 18);
    rr(w, a->eyes_btn, 9, a->eyes_off ? lm_theme.accent : lm_theme.button);
    text_centered(w, a->eyes_btn, label, a->eyes_off ? lm_theme.on_colour : lm_theme.text);
    if (a->eyes_off) {
        text_wrap(w, 14, TITLE_H + 10, tr("The eye tracker is switched off."), w->bw - 28, 3, lm_theme.text_dim);
        return;
    }
    bool bubble = a->gaze.stage != GAZE_OFF;
    const char *ring = bubble ? tr("Bubble off") : tr("Gaze bubble"), *cal = tr("Calibrate");
    int rw = lm_font_text_width(ring) + 24, cw = lm_font_text_width(cal) + 24;
    /* at the right: the bottom left corner is the size control's (it shows while the pointer is on the card); a narrow card lifts them above it */
    struct lm_rect mi, la, pl;
    zoom_rects(a, &mi, &la, &pl);
    int bx = w->bw - 22 - cw - 8 - rw, by = w->bh - 28;
    if (bx < pl.x + pl.w + 6)
        by = mi.y - 24, bx = LM_MAX(12, bx);
    a->ring_btn = lm_rect_make(bx, by, rw, 20);
    a->cal_btn = lm_rect_make(bx + rw + 8, by, cw, 20);
    rr(w, a->ring_btn, 10, bubble ? lm_theme.accent : lm_theme.button);
    text_centered(w, a->ring_btn, ring, bubble ? lm_theme.on_colour : lm_theme.text);
    rr(w, a->cal_btn, 10, lm_theme.button);
    text_centered(w, a->cal_btn, cal, lm_theme.text);
    if (s.status == TOBII_STREAMING) {
        char t[24];
        snprintf(t, sizeof(t), tr("%d Hz"), s.hz);
        pill_badge(w, t, a->eyes_btn.x - 6, lm_theme.text);
    }
    if (s.status != TOBII_STREAMING) {
        const char *msg = s.status == TOBII_ABSENT ? tr("No Tobii Eye Tracker 4C found.") : s.status == TOBII_NO_ACCESS
                              ? tr("No access to the tracker: a udev rule is needed (see client/tobii.h).")
                          : s.status == TOBII_BUSY ? tr("Another program is using the tracker.") : s.status == TOBII_SILENT ? tr("The tracker is silent.") : tr("Starting...");
        text_wrap(w, 14, TITLE_H + 10, msg, w->bw - 28, 4, lm_theme.text_dim);
        return;
    }
    int row_h = LM_FONT_H + 6, foot = 3 * row_h + 8 + (w->bh - a->ring_btn.y) + 2;      /* (the rows end above the buttons, wherever those are) */
    struct lm_rect view = lm_rect_make(12, TITLE_H + 6, w->bw - 24, LM_MAX(30, w->bh - TITLE_H - 6 - foot));
    rr(w, view, 8, veil_mix(0x20));
    /* half the eye's height. Across, the picture is twice the tracker's view (kept inside the frame): the eyes are only some 15 % of the view apart */
    int er = LM_CLAMP(LM_MIN(view.w / 12, view.h / 5), 6, 36);
    for (int i = 0; i < 2; i++) {
        const struct tobii_eye *e = &s.eye[i];
        if (!e->seen)
            continue;
        int ew = er * 12 / 5;
        int cx = view.x + ew / 2 + 2 + (int)(LM_CLAMP(0.5 + 2.0 * (0.5 - e->box[0]), 0.0, 1.0) * (view.w - ew - 4));
        int cy = view.y + er + 2 + (int)(LM_CLAMP(e->box[1], 0.0, 1.0) * (view.h - 2 * er - 4));
        rr(w, lm_rect_make(cx - ew / 2, cy - er, ew, 2 * er), er, e->gaze ? lm_theme.text_bright : lm_theme.text_dim);
        int ir = LM_MAX(3, er * 3 / 4);
        rr(w, lm_rect_make(cx - ir, cy - ir, 2 * ir, 2 * ir), ir, e->gaze ? 0x7d8490 : 0x545963);        /* a blue-grey iris, not the theme's colour */
        int pr = e->pupil_mm > 0 ? LM_CLAMP((int)(ir * e->pupil_mm / 8.0 + 0.5), 1, ir - 1) : LM_MAX(1, ir / 3);
        rr(w, lm_rect_make(cx - pr, cy - pr, 2 * pr, 2 * pr), pr, 0x101010);
    }
    int y = view.y + view.h + 4;
    double dist = 0;
    int n = 0;
    for (int i = 0; i < 2; i++, y += row_h) {
        const struct tobii_eye *e = &s.eye[i];
        char t[64];
        text(w, 14, y, i ? tr("Right eye") : tr("Left eye"), lm_theme.text);
        if (e->pupil_mm > 0)
            snprintf(t, sizeof(t), tr("Tracking, pupil %.1f mm"), e->pupil_mm);
        else
            snprintf(t, sizeof(t), "%s", e->gaze ? tr("Tracking") : e->seen ? tr("Seen, no gaze") : tr("Not seen"));
        text(w, w->bw - 14 - lm_font_text_width(t), y, t, e->gaze ? lm_theme.text_bright : lm_theme.text_dim);
        if (e->seen)
            dist += e->dist_mm, n++;
    }
    char t[96];
    if (n)
        snprintf(t, sizeof(t), "%.0f cm  %s", dist / n / 10, eyes_advice(&s));
    else
        snprintf(t, sizeof(t), "%s", eyes_advice(&s));
    text_fit(w, 14, y, t, w->bw - 28, lm_theme.text_dim);
}

void eyes_dump(struct app *a, FILE *f)
{
    struct tobii_state s = tobii_get();
    fprintf(f, "eyes on=%d status=%s left=%s right=%s dist=%.0f pupil=%.1f,%.1f advice=%s w=%d h=%d zoom=%d bubble=%s ringbtn=%d,%d\nok\n", !a->eyes_off, eyes_status[s.status], eye_word(&s.eye[0]),
            eye_word(&s.eye[1]), s.eye[0].seen ? s.eye[0].dist_mm : s.eye[1].dist_mm, s.eye[0].pupil_mm, s.eye[1].pupil_mm, eyes_advice(&s), a->win.bw, a->win.bh,
            a->zoom, a->gaze.stage == GAZE_OFF ? "off" : a->gaze.stage == GAZE_ON ? "on" : a->gaze.stage == GAZE_CAL ? "cal" : "wait",
            a->ring_btn.x + a->ring_btn.w / 2, a->ring_btn.y + a->ring_btn.h / 2);
}

/* Ten times a second is enough for the eye to follow. The tracker rests while the monitors sleep. */
static void eyes_tick(struct app *a)
{
    if (a->kind != G_EYES)
        return;
    if (a->screen_off || a->eyes_off || a->locked) {      /* (locked: mellagui-face needs the tracker) */
        if (a->gaze.stage == GAZE_CAL)
            gaze_stop(&a->gaze);
        tobii_stop();
        return;
    }
    tobii_start();
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    int64_t now = ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
    if (a->bubble_wanted && tobii_get().status == TOBII_STREAMING) {    /* (waited for: the tracker may be slow at start-up) */
        a->bubble_wanted = false;
        a->gaze.send = gaze_send;
        a->gaze.data = a;
        gaze_start(&a->gaze, false, now / 1000.0);
        a->win.redraw = true;
    }
    if (a->gaze.stage != GAZE_OFF && now - a->gaze_ms >= 30) {          /* the one reading serves the bubble and the picture */
        struct tobii_state g = tobii_get();
        a->gaze_ms = now;
        gaze_tick(&a->gaze, &g, now / 1000.0);
        if (a->gaze.stage == GAZE_OFF)
            a->win.redraw = true;
    }
    if (now - a->eyes_ms < 100)
        return;
    a->eyes_ms = now;
    struct tobii_state s = tobii_get();
    char key[sizeof(a->eyes_shown)];
    eyes_key(&s, key, sizeof(key));
    if (strcmp(key, a->eyes_shown))
        a->win.redraw = true;
}

static void paint_music(struct app *a)
{
    struct wlwin *w = &a->win;
    card_base(w);
    header(w, tr("Music"), 14);
    struct music_lay L;
    music_layout(a, &L);
    int hov = a->in ? a->mu.hover : -1;
    if (music_idle(a)) {
        rr(w, L.cover, 8, veil_mix(0x18));
        for (int i = 0; i < 2; i++) {                                   /* a note in the empty square */
            int cx = L.cover.x + L.cover.w / 2 - 6 + i * 14, cy = L.cover.y + L.cover.h / 2 + 8 - i * 3;
            wlwin_round_fill(w, cx - 6, cy - 5, 12, 10, 5, lm_theme.text_dim);
            wlwin_fill(w, cx + 4, cy - 22 + i * 0, 2, 20, lm_theme.text_dim);
        }
        text_fit(w, L.tx, L.ty + 2, a->mu.have ? tr("Nothing is playing") : tr("The music player is closed"), L.tw, lm_theme.text);
        text_fit(w, L.tx, L.ty + LM_FONT_H + 8, a->mu.have ? tr("Choose something in Music") : tr("Start it to play your songs"), L.tw, lm_theme.text_dim);
        card_button(w, L.btn[MB_OPEN], hov == MB_OPEN ? lm_theme.btn_blue_lit : lm_theme.btn_blue);
        text_centered(w, L.btn[MB_OPEN], tr("Open Music"), lm_theme.on_colour);
        return;
    }
    if (a->mu.px)
        wlwin_blit(w, L.cover.x, L.cover.y, L.cover.w, L.cover.h, a->mu.px, a->mu.cw, a->mu.ch, a->mu.cw);
    else {
        rr(w, L.cover, 8, veil_mix(0x18));
        wlwin_round_fill(w, L.cover.x + L.cover.w / 2 - 7, L.cover.y + L.cover.h / 2, 12, 10, 5, lm_theme.text_dim);
        wlwin_fill(w, L.cover.x + L.cover.w / 2 + 3, L.cover.y + L.cover.h / 2 - 18, 2, 20, lm_theme.text_dim);
    }
    int y = L.ty;
    wlwin_text_bold(w, L.tx, y, a->mu.title[0] ? a->mu.title : tr("Untitled"), 1, lm_theme.text_bright, L.tw);
    y += LM_FONT_H + 4;
    char who[420];
    if (a->mu.artist[0] && a->mu.album[0])
        snprintf(who, sizeof(who), "%s - %s", a->mu.artist, a->mu.album);
    else
        snprintf(who, sizeof(who), "%s", a->mu.artist[0] ? a->mu.artist : a->mu.album);
    text_fit(w, L.tx, y, who, L.tw, lm_theme.text_dim);
    /* the time bar */
    double pos = music_pos(a), len = a->mu.length;
    rr(w, L.bar, 4, veil_mix(0x30));
    if (len > 0) {
        int fw = (int)(L.bar.w * LM_CLAMP(pos / len, 0.0, 1.0));
        if (fw > 0)
            rr(w, (struct lm_rect){ L.bar.x, L.bar.y, fw, L.bar.h }, 4, lm_theme.accent);
        if (hov == MB_BAR || a->mu.seeking)
            wlwin_round_fill(w, L.bar.x + fw - 6, L.bar.y - 2, 12, 12, 6, lm_theme.text_bright);
    }
    char t1[16], t2[16];
    time_text(pos, t1, sizeof(t1));
    time_text(len, t2, sizeof(t2));
    int side = L.btn[MB_PREV].x - L.tx - 4, ty = L.btn[MB_PREV].y + (L.btn[MB_PREV].h - LM_FONT_H * 8 / 10) / 2;  /* the times beside the buttons */
    if (lm_font_text_width(t1) * 8 / 10 <= side)
        wlwin_text_small(w, L.tx, ty, t1, 0.8, lm_theme.text_dim, 0);
    if (len > 0 && lm_font_text_width(t2) * 8 / 10 <= side)
        wlwin_text_small(w, L.tx + L.tw - lm_font_text_width(t2) * 8 / 10, ty, t2, 0.8, lm_theme.text_dim, 0);
    bool playing = !strcmp(a->mu.state, "playing");
    for (int i = MB_PREV; i <= MB_NEXT; i++) {
        uint32_t bg = i == MB_PLAY ? (hov == i ? lm_theme.btn_blue_lit : lm_theme.btn_blue) : hov == i ? lm_theme.btn_slate_lit : lm_theme.btn_slate;
        card_button(w, L.btn[i], bg);
        music_icon(w, L.btn[i], i, playing, lm_theme.on_colour);
    }
}

static int music_hit(const struct app *a, double x, double y)
{
    struct music_lay L;
    music_layout(a, &L);
    if (music_idle(a))
        return in_rect(L.btn[MB_OPEN], x, y) ? MB_OPEN : -1;
    for (int i = 0; i < MB_COUNT; i++)
        if (i != MB_OPEN && in_rect(L.btn[i], x, y))
            return i;
    return -1;
}

static double music_bar_value(const struct app *a, double x)
{
    struct music_lay L;
    music_layout(a, &L);
    return LM_CLAMP((x - L.bar.x) / (double)LM_MAX(1, L.bar.w), 0.0, 1.0) * a->mu.length;
}

static void music_tick(struct app *a)
{
    if (a->kind != G_MUSIC || a->screen_off)
        return;
    int64_t ms = wlrail_now();
    if (ms - a->mu.ms < 400)
        return;
    a->mu.ms = ms;
    music_read(a);
    if (a->mu.have && !strcmp(a->mu.state, "playing"))
        a->win.redraw = true;                                           /* the time moves */
}

void music_dump(struct app *a, FILE *f)
{
    struct music_lay L;
    music_layout(a, &L);
    fprintf(f, "music have=%d state=%s pos=%.1f length=%.1f cover=%d covered=%dx%d w=%d h=%d zoom=%d saved=%d\n", a->mu.have, a->mu.have ? a->mu.state : "-",
            music_pos(a), a->mu.length, a->mu.cover, a->mu.cw, a->mu.ch, a->win.bw, a->win.bh, a->zoom, a->mu.saved);
    fprintf(f, "now %s\t%s\t%s\n", a->mu.title, a->mu.artist, a->mu.album);
    static const char *const names[MB_COUNT] = { "prev", "play", "next", "bar", "open" };
    for (int i = 0; i < MB_COUNT; i++)
        fprintf(f, "mbtn %s %d %d %d %d\n", names[i], L.btn[i].x, L.btn[i].y, L.btn[i].w, L.btn[i].h);
    fprintf(f, "ok\n");
}

/* a press on the card's body: true when it was the music's */
static bool music_press(struct app *a, uint32_t serial, uint32_t time_ms)
{
    if (a->py < TITLE_H)
        return false;
    int b = music_hit(a, a->px, a->py);
    switch (b) {
    case MB_PREV:
        if (!music_send("previous", NULL) && a->mu.saved)               /* no player: the remembered one starts, without a window */
            music_start_player("previous");
        break;
    case MB_PLAY:
        if (!music_send("play-pause", NULL) && a->mu.saved)
            music_start_player("play");
        break;
    case MB_NEXT:
        if (!music_send("next", NULL) && a->mu.saved)
            music_start_player("next");
        break;
    case MB_OPEN:
        if (!a->mu.have || !music_send("show", NULL))
            music_start_player(NULL);
        break;
    case MB_BAR:
        if (a->mu.length > 0 && a->mu.have) {
            a->mu.seeking = true;
            a->mu.seek_to = music_bar_value(a, a->px);
        }
        break;
    default:                                                            /* the body: a double click shows the player, a drag carries the card */
        if (a->body_ms && time_ms - a->body_ms < (uint32_t)lm_metrics.double_click_ms) {
            a->body_ms = 0;
            if (!a->mu.have || !music_send("show", NULL))
                music_start_player(NULL);
        } else {
            a->body_ms = time_ms;
            wlwin_move(&a->win, serial);
        }
        break;
    }
    a->mu.ms = 0;                                                       /* (look at the player's answer soon) */
    a->win.redraw = true;
    return true;
}

static void paint_zoom_ui(struct app *a);


/* ================================================================ the equalizer card (mellagui-gadget equalizer) ================================================================ */

enum { EB_PREV, EB_ONOFF, EB_NEXT, EB_COUNT };

struct eqc_lay {
    struct lm_rect curve, btn[EB_COUNT];
    int tx, ty, tw;
};

static void eqc_layout(const struct app *a, struct eqc_lay *L)
{
    const struct wlwin *w = &a->win;
    int top = TITLE_H + 8, bottom = w->bh - 12, by = bottom - 30;
    L->tx = 12;
    L->tw = LM_MAX(40, w->bw - 24);
    L->ty = top;
    int cy = top + LM_FONT_H + 10;
    L->curve = (struct lm_rect){ L->tx, cy, L->tw, LM_MAX(20, by - 10 - cy) };
    int d = 30, ow = 76, gap = 10, x0 = L->tx + (L->tw - 2 * d - ow - 2 * gap) / 2;
    L->btn[EB_PREV] = (struct lm_rect){ x0, by, d, d };
    L->btn[EB_ONOFF] = (struct lm_rect){ x0 + d + gap, by, ow, d };
    L->btn[EB_NEXT] = (struct lm_rect){ x0 + d + gap + ow + gap, by, d, d };
}

/* the built-in presets, then the user's: the one before / after the state's (round) */
static void eqc_step(struct app *a, int dir)
{
    static char names[32 + EQ_USER_MAX][EQ_NAME];
    int n = 0, cur = -1;
    for (int i = 0; i < eq_builtin_count(); i++)
        snprintf(names[n++], EQ_NAME, "%s", eq_builtin_name(i));
    n += eq_user_list(names + n, EQ_USER_MAX);
    for (int i = 0; i < n; i++)
        if (!strcasecmp(names[i], a->eqc.e.preset))
            cur = i;
    int k = cur < 0 ? (dir > 0 ? 0 : n - 1) : (cur + dir + n) % n;
    double g[EQ_BANDS], p = 0;
    if (!eq_preset_find(names[k], g, &p, NULL))
        return;
    memcpy(a->eqc.e.gain, g, sizeof(g));
    a->eqc.e.preamp = p;
    snprintf(a->eqc.e.preset, sizeof(a->eqc.e.preset), "%.47s", names[k]);
    eq_save(&a->eqc.e);
    a->eqc.stamp = eq_conf_stamp();
    if (a->eqc.e.enabled)
        eq_engine_apply(&a->eqc.e);
}

static void eqc_toggle(struct app *a)
{
    char err[200] = "";
    a->eqc.e.enabled = !a->eqc.e.enabled;
    if (!eq_engine_sync(&a->eqc.e, err, sizeof(err)))
        a->eqc.e.enabled = false;
    eq_save(&a->eqc.e);
    a->eqc.stamp = eq_conf_stamp();
}

/* the window (mellagui-equalizer) when none is open */
static void eqc_open_window(void)
{
    char pidp[PATH_MAX];
    runtime_file("mellagui-equalizer.pid", pidp, sizeof(pidp));
    FILE *f = fopen(pidp, "r");
    int pid = 0;
    if (f) {
        if (fscanf(f, "%d", &pid) != 1)
            pid = 0;
        fclose(f);
    }
    if (pid > 1 && kill(pid, 0) == 0)
        return;
    pid_t child = fork();
    if (child == 0) {
        if (fork() == 0) {
            setsid();
            signal(SIGCHLD, SIG_DFL);
            char self[4096], prog[4200];
            ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
            self[n > 0 ? n : 0] = 0;
            char *slash = strrchr(self, '/');
            if (slash) {
                *slash = 0;
                snprintf(prog, sizeof(prog), "%s/mellagui-equalizer", self);
                execl(prog, "mellagui-equalizer", (char *)NULL);
            }
            execlp("mellagui-equalizer", "mellagui-equalizer", (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (child > 0)
        waitpid(child, NULL, 0);
}

/* the curve's box: the ten bars stand in it, a band's centre where the curve has it */
static struct lm_rect eqc_bar(const struct lm_rect *c, int b, int *bottom)
{
    int inner = c->w - 8, x0 = c->x + 4 + inner * b / EQ_BANDS, x1 = c->x + 4 + inner * (b + 1) / EQ_BANDS;
    *bottom = c->y + c->h - 2;
    return (struct lm_rect){ x0 + 1, c->y + 2, LM_MAX(2, x1 - x0 - 2), c->h - 4 };
}

static void eqc_spectrum(struct app *a, int64_t ms)
{
    if (a->screen_off) {                                                /* asleep: no capture */
        if (a->eqc.spec) {
            eqspec_free(a->eqc.spec);
            a->eqc.spec = NULL;
            a->eqc.nsparks = 0;
        }
        return;
    }
    if (!a->eqc.spec) {
        if (ms - a->eqc.spec_ms < 3000)                                 /* (no source: not asked again at once) */
            return;
        a->eqc.spec_ms = ms;
        a->eqc.spec = eqspec_start();
        if (!a->eqc.spec)
            return;
    }
    if (ms - a->eqc.spec_ms < 30)
        return;
    double dt = LM_MIN(0.1, (ms - a->eqc.spec_ms) / 1000.0);
    a->eqc.spec_ms = ms;
    bool moved = eqspec_update(a->eqc.spec);
    struct eqc_lay L;
    eqc_layout(a, &L);
    for (int b = 0; b < EQ_BANDS; b++) {
        double lv = eqspec_level(a->eqc.spec, b), jump = lv - a->eqc.last[b];
        a->eqc.last[b] = lv;
        if (jump > 0.1 && lv > 0.3) {                                   /* a band that jumps throws sparks from its bar's top */
            int bottom;
            struct lm_rect r = eqc_bar(&L.curve, b, &bottom);
            int n = 1 + (int)(jump * 6);
            for (int k = 0; k < n && a->eqc.nsparks < (int)(sizeof(a->eqc.sparks) / sizeof(a->eqc.sparks[0])); k++) {
                typeof(a->eqc.sparks[0]) *sp = &a->eqc.sparks[a->eqc.nsparks++];
                sp->band = b;
                sp->x = (float)(r.x + r.w / 2 + (random() % 9 - 4));
                sp->y = (float)(bottom - lv * (bottom - r.y));
                sp->vx = (float)(random() % 81 - 40);
                sp->vy = -(float)(50 + random() % 90);
                sp->life = 0.5f + (float)(random() % 30) / 100.0f;
            }
        }
    }
    for (int i = 0; i < a->eqc.nsparks;) {
        typeof(a->eqc.sparks[0]) *sp = &a->eqc.sparks[i];
        sp->x += sp->vx * (float)dt;
        sp->y += sp->vy * (float)dt;
        sp->vy += 220.0f * (float)dt;
        sp->life -= (float)dt;
        if (sp->life <= 0 || sp->y > L.curve.y + L.curve.h)
            *sp = a->eqc.sparks[--a->eqc.nsparks];
        else
            i++;
    }
    if (moved || a->eqc.nsparks)
        a->win.redraw = true;
}

static void eqc_tick(struct app *a)
{
    if (a->kind != G_EQ)
        return;
    eq_engine_tick();
    int64_t ms = wlrail_now();
    eqc_spectrum(a, ms);
    if (ms - a->eqc.ms < 400)
        return;
    a->eqc.ms = ms;
    long long st = eq_conf_stamp();
    if (st != a->eqc.stamp) {                                           /* the window changed it */
        eq_load(&a->eqc.e);
        a->eqc.stamp = st;
        a->win.redraw = true;
    }
}

static void paint_eqc(struct app *a)
{
    struct wlwin *w = &a->win;
    card_base(w);
    header(w, tr("Equalizer"), 14);
    struct eqc_lay L;
    eqc_layout(a, &L);
    const struct eq *e = &a->eqc.e;
    char name[EQ_NAME + 4];
    if (!e->preset[0])
        snprintf(name, sizeof(name), tr("Custom"));
    else
        snprintf(name, sizeof(name), "%s%s", tr(e->preset), eq_matches_preset(e) ? "" : " *");
    wlwin_text_bold(w, L.tx, L.ty, name, 1, e->enabled ? lm_theme.text_bright : lm_theme.text_dim, L.tw);
    struct lm_rect c = L.curve;
    rr(w, c, 6, veil_mix(0x14));
    int zero = c.y + c.h / 2, half = LM_MAX(2, c.h / 2 - 4);
    wlwin_fill(w, c.x + 4, zero, c.w - 8, 1, veil_mix(0x40));
    if (a->eqc.spec) {                                                  /* the fireworks: a bar for each band, its peak, the sparks */
        for (int b = 0; b < EQ_BANDS; b++) {
            int bottom;
            struct lm_rect r = eqc_bar(&c, b, &bottom);
            int hh = bottom - r.y, top = bottom - (int)(eqspec_level(a->eqc.spec, b) * hh);
            uint32_t hc = eqspec_hue_rgb(eqspec_band_hue(b), 0.75, 1.0);
            for (int y = top; y < bottom; y += 2)
                wlwin_fill(w, r.x, y, r.w, LM_MIN(2, bottom - y), lm_mix_rgb(lm_theme.background, hc, 0.6 - 0.4 * (y - top) / (double)LM_MAX(1, bottom - top)));
            double pk = eqspec_peak(a->eqc.spec, b);
            if (pk > 0.03)
                wlwin_fill(w, r.x, bottom - (int)(pk * hh) - 1, r.w, 2, lm_mix_rgb(hc, 0xffffff, 0.45));
        }
    }
    uint32_t col = e->enabled ? lm_theme.accent : lm_theme.text_dim;
    int prev = -1000;
    for (int px = 4; px < c.w - 4; px++) {
        double hz = 31.0 * pow(2.0, ((px - 4) / (double)(c.w - 8)) * 10.0 - 0.5);
        double db = eq_response_db(e, hz);
        db = db < -EQ_MAX_DB ? -EQ_MAX_DB : db > EQ_MAX_DB ? EQ_MAX_DB : db;
        int y = zero - (int)(db / EQ_MAX_DB * half + (db < 0 ? -0.5 : 0.5));
        int y0 = prev == -1000 ? y : LM_MIN(y, prev), y1 = prev == -1000 ? y : LM_MAX(y, prev);
        wlwin_fill(w, c.x + px, y0 - 1, 1, y1 - y0 + 2, col);
        prev = y;
    }
    for (int i = 0; i < a->eqc.nsparks; i++) {
        const typeof(a->eqc.sparks[0]) *k = &a->eqc.sparks[i];
        uint32_t hc = lm_mix_rgb(eqspec_hue_rgb(eqspec_band_hue(k->band), 0.55, 1.0), 0xffffff, 0.3);
        wlwin_fill(w, (int)k->x - 1, (int)k->y - 1, 3, 3, lm_mix_rgb(lm_theme.background, hc, LM_MIN(1.0, k->life * 1.8)));
    }
    int hov = a->in ? a->eqc.hover : -1;
    for (int i = 0; i < EB_COUNT; i++) {
        bool on = i == EB_ONOFF && e->enabled;
        uint32_t bg = on ? (hov == i ? lm_theme.btn_blue_lit : lm_theme.btn_blue) : hov == i ? lm_theme.btn_slate_lit : lm_theme.btn_slate;
        card_button(w, L.btn[i], bg);
        text_centered(w, L.btn[i], i == EB_PREV ? "<" : i == EB_NEXT ? ">" : e->enabled ? tr("On") : tr("Off"), lm_theme.on_colour);
    }
}

static int eqc_hit(const struct app *a, double x, double y)
{
    struct eqc_lay L;
    eqc_layout(a, &L);
    for (int i = 0; i < EB_COUNT; i++)
        if (in_rect(L.btn[i], x, y))
            return i;
    return -1;
}

void eqc_dump(struct app *a, FILE *f)
{
    struct eqc_lay L;
    eqc_layout(a, &L);
    const struct eq *e = &a->eqc.e;
    fprintf(f, "eq enabled=%d changed=%d running=%d w=%d h=%d zoom=%d\n", e->enabled, e->preset[0] && !eq_matches_preset(e), eq_engine_pid() > 0 ? 1 : 0, a->win.bw,
            a->win.bh, a->zoom);
    fprintf(f, "preset %s\n", e->preset);
    fprintf(f, "spec on=%d sparks=%d\n", a->eqc.spec != NULL, a->eqc.nsparks);
    for (int i = 0; a->eqc.spec && i < EQ_BANDS; i++)
        fprintf(f, "level %d %.3f\n", i, eqspec_level(a->eqc.spec, i));
    static const char *const names[EB_COUNT] = { "prev", "onoff", "next" };
    for (int i = 0; i < EB_COUNT; i++)
        fprintf(f, "ebtn %s %d %d %d %d\n", names[i], L.btn[i].x, L.btn[i].y, L.btn[i].w, L.btn[i].h);
    fprintf(f, "ok\n");
}

/* a press on the card's body: true when it was the equalizer's */
static bool eqc_press(struct app *a, uint32_t serial, uint32_t time_ms)
{
    if (a->py < TITLE_H)
        return false;
    switch (eqc_hit(a, a->px, a->py)) {
    case EB_PREV: eqc_step(a, -1); break;
    case EB_NEXT: eqc_step(a, 1); break;
    case EB_ONOFF: eqc_toggle(a); break;
    default:                                                            /* the body: a double click shows the window, a drag carries the card */
        if (a->body_ms && time_ms - a->body_ms < (uint32_t)lm_metrics.double_click_ms) {
            a->body_ms = 0;
            eqc_open_window();
        } else {
            a->body_ms = time_ms;
            wlwin_move(&a->win, serial);
        }
        break;
    }
    a->win.redraw = true;
    return true;
}

/* The small "x" at every card's top right corner. */
static struct lm_rect close_rect(const struct wlwin *w) { return lm_rect_make(w->bw - 30, (TITLE_H - 18) / 2, 18, 18); }

static void paint_close(struct app *a)
{
    struct lm_rect r = close_rect(&a->win);
    rr(&a->win, r, 9, lm_theme.button);
    text_centered(&a->win, r, "x", lm_theme.text);
}

static bool close_press(struct app *a)
{
    if (!in_rect(close_rect(&a->win), a->px, a->py))
        return false;
    static const char *const setting[] = { [G_CLIP] = "gadget", [G_MIXER] = "mixer", [G_SYS] = "sysinfo", [G_SMART] = "smart" };
    static const struct { enum kind kind; const char *name, *size; } desk[] = {
        { G_WEATHER, "weather", "270x190" }, { G_MUSIC, "music", "300x128" }, { G_PRICE, "price", "300x170" }, { G_STOCKS, "stocks", "300x230" },
        { G_EQ, "equalizer", "300x150" }, { G_MAIL, "mail", "300x240" }, { G_EYES, "eyes", "340x270" } };
    for (size_t i = 0; i < sizeof(desk) / sizeof(desk[0]); i++)
        if (desk[i].kind == a->kind) {                  /* gadgets/NAME.conf goes and this process ends (deskcard.h) */
            char path[PATH_MAX];
            deskcard_pidfile(desk[i].name, path, sizeof(path));
            FILE *f = fopen(path, "w");
            if (f) {
                fprintf(f, "%d\n", (int)getpid());
                fclose(f);
                signal(SIGCHLD, SIG_DFL);
                deskcard_toggle(desk[i].name, desk[i].size, tr("A desktop card"));
            }
            return true;
        }
    if (a->kind == G_CLIP || a->kind == G_MIXER || a->kind == G_SYS || a->kind == G_SMART)
        send_set(a, setting[a->kind], "0");
    else
        send_set(a, "gadget-close", a->name);
    return true;
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    switch (a->kind) {
    case G_TEXT: paint_text(a); break;
    case G_CLIP: paint_clip(a); break;
    case G_MIXER: paint_mixer(a); break;
    case G_SYS: paint_system(a); break;
    case G_SMART: paint_smart(a); break;
    case G_WEATHER: paint_weather(a); break;
    case G_MUSIC: paint_music(a); break;
    case G_PRICE: paint_price(a); break;
    case G_STOCKS: paint_stocks(a); break;
    case G_MAIL: paint_mail(a); break;
    case G_EQ: paint_eqc(a); break;
    case G_EYES: paint_eyes(a); break;
    }
    paint_close(a);
    paint_zoom_ui(a);
    dump_state(a);
}

static void changed(void *data)
{
    struct app *a = data;
    a->win.redraw = true;
    if (a->kind == G_SMART && a->win.toplevel) {                         /* more rows than before (a power strip's sockets): the card grows to show them all */
        int need = lm_smart_height(lm_smart_state(a->smart), a->win.bw, TITLE_H);
        if (need > a->smart_need && a->win.bh < need) {
            a->base_h = need;
            a->exp_w = a->win.w;
            a->exp_h = (int)(need * a->zoom / 100.0 + 0.5);
            wlwin_request_size(&a->win, a->exp_w, a->exp_h);
        }
        a->smart_need = need;
    }
}

static void zoom_apply(struct app *a, int pct, bool resize);

/* After a burst of settings: was there a new order for the glued stack, and is this card named in it? (The first burst only shows the old order that
 * was current when the card started: that one is not ours.) */
static void zoom_order_check(struct app *a)
{
    int seq = a->zoom_text[0] ? atoi(a->zoom_text) : 0;
    if (!a->zoom_seen) {
        a->zoom_seen = true;
        a->zoom_order = seq;
        return;
    }
    if (seq == a->zoom_order || !a->zoom_text[0])
        return;
    a->zoom_order = seq;
    const char *p = strchr(a->zoom_text, ':');
    const char *me = kind_name(a->kind);
    size_t len = strlen(me);
    for (p = p ? p + 1 : a->zoom_text; p && *p;) {
        if (!strncmp(p, me, len) && p[len] == '=') {
            zoom_apply(a, atoi(p + len + 1), true);
            break;
        }
        p = strchr(p, ',');
        if (p)
            p++;
    }
}

static void settings_event(struct wlc *c, uint32_t id, uint32_t op, const union lm_arg *args, void *data)
{
    (void)c; (void)id;
    struct app *a = data;
    if (op == LM_MELLAGUI_SETTINGS_V1_EVT_DONE) {
        zoom_order_check(a);
        clip_parse(a);
        screen_apply(a);
        a->win.redraw = true;
        return;
    }
    if (op != LM_MELLAGUI_SETTINGS_V1_EVT_VALUE)
        return;
    const char *k = args[0].s;
    if (!strcmp(k, "locked"))
        a->locked = !strcmp(args[1].s, "1");
    if (!strcmp(k, "screen-off")) {
        a->screen_off = !strcmp(args[1].s, "1");
        return;
    }
    if (!strcmp(k, "gadget-zoom")) {                                /* "SEQ:name=pct,name=pct": a card of the stack we are glued to was zoomed */
        snprintf(a->zoom_text, sizeof(a->zoom_text), "%s", args[1].s);
        return;
    }
    if (!strcmp(k, "gadget-desktop")) {
        snprintf(a->on_all, sizeof(a->on_all), "%s", args[1].s);
        return;
    }
    if (!strcmp(k, "audio-profiles")) {
        snprintf(a->profiles, sizeof(a->profiles), "%s", args[1].s);
        a->win.redraw = true;
        return;
    }
    if (!strcmp(k, "audio-profile")) {
        snprintf(a->profile, sizeof(a->profile), "%s", args[1].s);
        a->win.redraw = true;
        return;
    }
    if (!strncmp(k, "clip-", 5) && k[5] >= '0' && k[5] <= '4' && !k[6])
        snprintf(a->chunk[k[5] - '0'], sizeof(a->chunk[0]), "%s", args[1].s);
}

static void global_event(struct wlwin *w, uint32_t name, const char *iface, uint32_t ver)
{
    (void)ver;
    struct app *a = w->data;
    if (!strcmp(iface, "mellagui_settings_v1"))
        a->settings = wlc_bind(w->c, w->registry, name, &lm_mellagui_settings_v1_interface, 1, settings_event, a);
}

/* ---- the zoom of the card's content: a small "- 100 % +" pill at the bottom left corner while the pointer is on the card (a click on the
 * percentage goes back to 100 %), the right button's menu, and Ctrl + / - / 0 while the clipboard card has the keyboard. The card grows and shrinks
 * with it. */

#define ZOOM_MIN 50
#define ZOOM_MAX 300
#define ZOOM_STEP 5                     /* one press of + / - */

static int zoom_snap(int pct)           /* the nearest step (a zoom from an old configuration file may be anything) */
{
    if (pct <= 0)
        return 100;
    return LM_CLAMP((pct + ZOOM_STEP / 2) / ZOOM_STEP * ZOOM_STEP, ZOOM_MIN, ZOOM_MAX);
}

static void zoom_limits(struct app *a)
{
    if (!a->win.toplevel)
        return;
    a->win.min_w = a->min_w0 * a->zoom / 100;                       /* (the library clamps the sizes the compositor sends to these, too) */
    a->win.min_h = a->min_h0 * a->zoom / 100;
    WLC_SEND(a->win.c, a->win.toplevel, LM_XDG_TOPLEVEL_REQ_SET_MIN_SIZE, { .i = a->min_w0 * a->zoom / 100 }, { .i = a->min_h0 * a->zoom / 100 });
    WLC_SEND(a->win.c, a->win.toplevel, LM_XDG_TOPLEVEL_REQ_SET_MAX_SIZE, { .i = 640 * LM_MAX(a->zoom, 100) / 100 }, { .i = 1600 * LM_MAX(a->zoom, 100) / 100 });
}

/* resize: the card is made as much bigger / smaller as the content (not when the compositor is about to set the size itself). */
static void zoom_apply(struct app *a, int pct, bool resize)
{
    pct = zoom_snap(pct);
    if (pct == a->zoom)
        return;
    int old = a->zoom;
    a->zoom = pct;
    wlwin_set_zoom(&a->win, pct);
    zoom_limits(a);
    lm_zoom_conf_save(a->zname, pct);
    if (a->win.w != a->exp_w || a->win.h != a->exp_h) {                 /* resized from outside since: what it is now is the new base */
        a->base_w = a->win.w * 100.0 / old;
        a->base_h = a->win.h * 100.0 / old;
    }
    if (resize) {
        a->exp_w = (int)(a->base_w * pct / 100.0 + 0.5);
        a->exp_h = (int)(a->base_h * pct / 100.0 + 0.5);
        wlwin_request_size(&a->win, a->exp_w, a->exp_h);
    }
    a->win.redraw = true;
}

/* The user zoomed this card: the cards glued to it (above, below, and what hangs on those) get the same zoom - the compositor finds them and
 * says so through the setting `gadget-zoom` (see settings_event). */
static void zoom_user(struct app *a, int pct)
{
    int before = a->zoom;
    zoom_apply(a, pct, true);
    if (a->zoom == before)
        return;
    char v[64];
    snprintf(v, sizeof(v), "%s %d", kind_name(a->kind), a->zoom);
    send_set(a, "gadget-zoom", v);
}

static void zoom_step(struct app *a, int dir)
{
    zoom_user(a, a->zoom + dir * ZOOM_STEP);
}

#define ZB_H 18
#define ZB_W 22
#define ZB_LABEL 40
#define ZB_MARGIN 8

/* The pill's three places in the card's own (content) pixels. */
static void zoom_rects(const struct app *a, struct lm_rect *minus, struct lm_rect *label, struct lm_rect *plus)
{
    int y = a->win.bh - ZB_MARGIN - ZB_H;
    *minus = lm_rect_make(ZB_MARGIN, y, ZB_W, ZB_H);
    *label = lm_rect_make(ZB_MARGIN + ZB_W, y, ZB_LABEL, ZB_H);
    *plus = lm_rect_make(ZB_MARGIN + ZB_W + ZB_LABEL, y, ZB_W, ZB_H);
}

static void paint_zoom_ui(struct app *a)
{
    if (!a->in)
        return;
    struct wlwin *w = &a->win;
    struct lm_rect mi, la, pl;
    zoom_rects(a, &mi, &la, &pl);
    uint32_t bg = lm_mix_rgb(lm_theme.card, 0xffffff, 0.14), fg = lm_theme.text;
    rr(w, lm_rect_make(mi.x, mi.y, pl.x + pl.w - mi.x, mi.h), ZB_H / 2, bg);
    int cy = mi.y + mi.h / 2;
    wlwin_fill(w, mi.x + 7, cy, ZB_W - 14, 2, a->zoom > ZOOM_MIN ? fg : lm_theme.text_dim);                       /* - */
    wlwin_fill(w, pl.x + 7, cy, ZB_W - 14, 2, a->zoom < ZOOM_MAX ? fg : lm_theme.text_dim);               /* + */
    if (a->zoom < ZOOM_MAX)
        wlwin_fill(w, pl.x + ZB_W / 2 - 1, cy - 5, 2, 12, fg);
    char t[16];
    snprintf(t, sizeof(t), "%d%%", a->zoom);
    text_centered(w, la, t, a->zoom == 100 ? lm_theme.text_dim : lm_theme.accent);
}

/* A press on the pill: true when it was one. */
static bool zoom_press(struct app *a)
{
    struct lm_rect mi, la, pl;
    zoom_rects(a, &mi, &la, &pl);
    if (in_rect(mi, a->px, a->py))
        zoom_step(a, -1);
    else if (in_rect(pl, a->px, a->py))
        zoom_step(a, 1);
    else if (in_rect(la, a->px, a->py))
        zoom_user(a, 100);
    else
        return false;
    return true;
}

/* Is this card on every workspace? */
static bool on_every_desktop(const struct app *a)
{
    char key[64];
    snprintf(key, sizeof(key), ",%s,", kind_name(a->kind));
    return strstr(a->on_all, key) != NULL;
}

/* The right button: the zoom, then where the card is. */
static void card_menu_open(struct app *a)
{
    char menu[400];
    snprintf(menu, sizeof(menu), "%s\n%s",
             a->zoom >= ZOOM_MAX ? tr("~Bigger\nSmaller\nNormal size (100 %)") : a->zoom <= ZOOM_MIN ? tr("Bigger\n~Smaller\nNormal size (100 %)") : tr("Bigger\nSmaller\nNormal size (100 %)"),
             on_every_desktop(a) ? tr("Only on this workspace") : tr("Show on all workspaces"));
    a->menu_kind = 0;
    wlwin_menu(&a->win, menu);
}

static void menu_event(struct wlwin *w, int index)
{
    struct app *a = w->data;
    int kind = a->menu_kind;
    a->menu_kind = 0;
    if (kind == 1) {                                                /* the outputs */
        if (index >= 0 && index < a->menu_nsinks)
            lm_mixer_set_output(a->mixer, index);
        else if (index >= a->menu_nsinks && index - a->menu_nsinks < a->nprof_ids) {
            send_set(a, "audio-profile", a->prof_ids[index - a->menu_nsinks]);     /* the card switches its output; the new sink shows up in a moment */
            lm_mixer_refresh(a->mixer);
        }
        return;
    }
    if (index == 0)
        zoom_step(a, 1);
    else if (index == 1)
        zoom_step(a, -1);
    else if (index == 2)
        zoom_user(a, 100);
    else if (index == 3) {
        char v[64];
        snprintf(v, sizeof(v), "%s %s", kind_name(a->kind), on_every_desktop(a) ? "here" : "all");
        send_set(a, "gadget-desktop", v);
    }
}

static uint32_t edges_at(const struct wlwin *w, double x, double y)
{
    uint32_t e = 0;
    double z = w->zoom > 0.01 ? w->zoom : 1.0;
    x *= z;                                                         /* the zones are in window pixels, as the compositor's cursor hint is */
    y *= z;
    if (x < EDGE)
        e |= 4;                                                     /* xdg_toplevel resize_edge: top 1, bottom 2, left 4, right 8 */
    if (x >= w->w - EDGE)
        e |= 8;
    if (y >= w->h - EDGE)
        e |= 2;
    if (y < 3)
        e |= 1;                                                     /* (the title bar is below: the top zone is thin) */
    return e;
}

static void pointer_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op == LM_WL_POINTER_EVT_MOTION || op == LM_WL_POINTER_EVT_ENTER) {
        a->px = lm_fixed_to_double(args[op == LM_WL_POINTER_EVT_ENTER ? 2 : 1].f);
        a->py = lm_fixed_to_double(args[op == LM_WL_POINTER_EVT_ENTER ? 3 : 2].f);
        if (!a->in)
            w->redraw = true;                                       /* (the zoom pill appears) */
        a->in = true;
        if (a->kind == G_CLIP) {
            int h = clip_hover(a, a->px, a->py);
            if (h != a->hover) {
                a->hover = h;
                w->redraw = true;
            }
        } else if (a->kind == G_PRICE) {
            int h = price_hit(a, a->px, a->py), b = price_btn_at(a, a->px, a->py);
            if (h != a->sp_hover || b != a->sp_btn_hover) {
                a->sp_hover = h;
                a->sp_btn_hover = b;
                w->redraw = true;
            }
        } else if (a->kind == G_EQ) {
            int h = eqc_hit(a, a->px, a->py);
            if (h != a->eqc.hover) {
                a->eqc.hover = h;
                w->redraw = true;
            }
        } else if (a->kind == G_MUSIC) {
            if (a->mu.seeking)
                a->mu.seek_to = music_bar_value(a, a->px);
            int h = music_hit(a, a->px, a->py);
            if (h != a->mu.hover || a->mu.seeking) {
                a->mu.hover = h;
                w->redraw = true;
            }
        } else if (a->kind == G_MAIL && a->ml.held) {
            mail_drag(a);
        } else if (a->kind == G_MIXER && a->drag_part != LM_MIXER_NOTHING) {
            mixer_slide(a, a->drag_part, a->drag_index, a->px);
        } else if (a->kind == G_SMART && a->smart_drag >= 0) {
            struct lm_smart_layout l;
            smart_layout(a, &l);
            lm_smart_blind_position(a->smart, a->smart_drag, lm_smart_slider_value(&l, a->smart_drag, (int)a->px), false);
        }
    } else if (op == LM_WL_POINTER_EVT_LEAVE) {
        a->in = false;
        a->hover = 0;
        w->redraw = true;
    } else if (op == LM_WL_POINTER_EVT_AXIS && args[1].u == 0 && a->kind == G_CLIP) {
        double v = lm_fixed_to_double(args[2].f);
        a->top += v > 0 ? 1 : v < 0 ? -1 : 0;
        clip_clamp(a);
        w->redraw = true;
    } else if (op == LM_WL_POINTER_EVT_AXIS && args[1].u == 0 && a->kind == G_MAIL) {
        double v = lm_fixed_to_double(args[2].f);
        a->ml.top = LM_CLAMP(a->ml.top + (v > 0 ? 1 : v < 0 ? -1 : 0), 0, LM_MAX(a->ml.n - mail_rows(a), 0));
        w->redraw = true;
    } else if (op == LM_WL_POINTER_EVT_AXIS && args[1].u == 0 && a->kind == G_MIXER) {
        mixer_wheel(a, lm_fixed_to_double(args[2].f));
    } else if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 273) {
        if (args[3].u == 1) {
            card_menu_open(a);
        }
    } else if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272) {
        if (args[3].u == 0) {                                       /* released */
            if (a->kind == G_MIXER && a->drag_part == LM_MIXER_MASTER_SLIDER)
                mixer_beep_when_set(a);                             /* ... and the level where the drag ended */
            a->ml.held = false;
            if (a->kind == G_MUSIC && a->mu.seeking) {
                char v[32];
                snprintf(v, sizeof(v), "%.2f", a->mu.seek_to);
                music_send("seek", v);
                a->mu.pos = a->mu.seek_to;                          /* (shown there until the player's file says so) */
                a->mu.at = wall_ms();
                a->mu.seeking = false;
                a->mu.ms = 0;
                w->redraw = true;
            }
            a->drag_part = LM_MIXER_NOTHING;
            if (a->kind == G_SMART && a->smart_drag >= 0) {
                struct lm_smart_layout l;
                smart_layout(a, &l);
                lm_smart_blind_position(a->smart, a->smart_drag, lm_smart_slider_value(&l, a->smart_drag, (int)a->px), true);
                a->smart_drag = -1;
            }
            return;
        }
        uint32_t serial = args[0].u;
        if (a->in && zoom_press(a))
            return;
        if (close_press(a))
            return;
        uint32_t e = edges_at(w, a->px, a->py);
        if (e) {
            wlwin_resize(w, serial, e);
            return;
        }
        bool handled = false;
        switch (a->kind) {
        case G_CLIP: handled = clip_press(a); break;
        case G_MIXER: handled = mixer_press(a); break;
        case G_SMART: handled = smart_press(a); break;
        case G_MUSIC: handled = music_press(a, serial, args[1].u); break;
        case G_PRICE: handled = price_press(a, serial); break;
        case G_EQ: handled = eqc_press(a, serial, args[1].u); break;
        case G_EYES: handled = eyes_press(a); break;
        case G_MAIL: handled = mail_press(a); break;
        case G_STOCKS:
        case G_WEATHER:
            if (a->py >= TITLE_H) {                                 /* the body: a double click opens the window, a drag carries the card */
                uint32_t now = args[1].u;
                if (a->body_ms && now - a->body_ms < (uint32_t)lm_metrics.double_click_ms) {
                    a->body_ms = 0;
                    open_program(a->kind == G_STOCKS ? "mellagui-stocks" : "mellagui-weather");
                } else {
                    a->body_ms = now;
                    wlwin_move(w, serial);
                }
                handled = true;
            }
            break;
        default: break;
        }
        if (!handled && a->py < TITLE_H) {
            uint32_t now = args[1].u;
            if (a->title_ms && now - a->title_ms < (uint32_t)lm_metrics.double_click_ms) {
                a->title_ms = 0;
                zoom_apply(a, 100, false);                          /* the compositor puts the card back at its normal size: the content goes back to 100 % with it */
                a->want_reset = 1;                                  /* (after the commit that carries the new minimum: or the old one would hold the card at the big size) */
            } else {
                a->title_ms = now;
                wlwin_move(w, serial);
            }
        }
        w->redraw = true;
    }
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (a->kind != G_CLIP)
        return;
    if (op == LM_WL_KEYBOARD_EVT_ENTER) {
        a->kbd = true;
        a->cursor = a->count ? 0 : -1;
        a->top = 0;
        w->redraw = true;
    } else if (op == LM_WL_KEYBOARD_EVT_LEAVE) {
        a->kbd = false;
        a->cursor = -1;
        w->redraw = true;
    } else if (op == LM_WL_KEYBOARD_EVT_KEY && args[3].u != 0) {
        uint32_t ks = lm_keymap_keysym(args[2].u, w->mods);
        if ((w->mods & LM_MOD_CTRL) && (ks == '=' || ks == '+' || ks == '-' || ks == '0')) {
            if (ks == '0')
                zoom_user(a, 100);
            else
                zoom_step(a, ks == '-' ? -1 : 1);
            return;
        }
        clip_key(a, ks);
        w->redraw = true;
    }
}

static bool close_ask(struct wlwin *w)
{
    (void)w;
    return true;
}

int main(int argc, char **argv)
{
    wlwin_hidpi();
    wlwin_argb();
    lm_theme_load_env();
    static const struct { const char *name, *title; int w, h, min_w, min_h; } def[] = {
        [G_CLIP] = { "clipboard", "Clipboard", 0, 0, 224, TITLE_H + ENTRY_H + PAD },
        [G_MIXER] = { "mixer", "Volume", 0, 0, 210, 120 },
        [G_SYS] = { "system", "System", 0, 0, 210, 130 },
        [G_SMART] = { "smart", "Smart home", 290, 180, 220, 80 },
    };
    struct app *a = &g_app;
    int kind = -1;
    int tw = 240, th = 120;
    if (argc >= 2 && !strcmp(argv[1], "text")) {
        /* mellagui-gadget text NAME [--title T] [--every SECONDS] [--size WxH] [--] PROGRAM [ARGS...] */
        kind = G_TEXT;
        if (argc < 3) {
            fprintf(stderr, "usage: mellagui-gadget text NAME [--title T] [--every SECONDS] [--size WxH] [--] PROGRAM [ARGS...]\n");
            return 2;
        }
        snprintf(a->name, sizeof(a->name), "%s", argv[2]);
        snprintf(a->title, sizeof(a->title), "%s", argv[2]);
        a->every_ms = 5000;
        int i = 3;
        for (; i < argc; i++) {
            if (!strcmp(argv[i], "--")) {
                i++;
                break;
            } else if (!strcmp(argv[i], "--title") && i + 1 < argc) {
                snprintf(a->title, sizeof(a->title), "%s", argv[++i]);
            } else if (!strcmp(argv[i], "--every") && i + 1 < argc) {
                int sec = atoi(argv[++i]);
                a->every_ms = (uint32_t)LM_CLAMP(sec, 1, 86400) * 1000u;
            } else if (!strcmp(argv[i], "--size") && i + 1 < argc) {
                int w, h;
                if (sscanf(argv[++i], "%dx%d", &w, &h) == 2 && w >= 120 && w <= 640 && h >= 60 && h <= 1600) {
                    tw = w;
                    th = h;
                }
            } else {
                break;
            }
        }
        if (i >= argc || !a->name[0]) {
            fprintf(stderr, "mellagui-gadget text: which program?\n");
            return 2;
        }
        for (const char *c = a->name; *c; c++)
            if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-' || *c == '_')) {
                fprintf(stderr, "mellagui-gadget text: the name is letters a-z, digits, - and _\n");
                return 2;
            }
        a->cmd = &argv[i];
    } else if (argc >= 2 && !strcmp(argv[1], "weather")) {
        kind = G_WEATHER;
        snprintf(a->name, sizeof(a->name), "weather");
        snprintf(a->title, sizeof(a->title), "Weather");
        tw = 270;
        th = 190;
    } else if (argc >= 2 && !strcmp(argv[1], "price")) {
        kind = G_PRICE;
        snprintf(a->name, sizeof(a->name), "price");
        snprintf(a->title, sizeof(a->title), "Electricity");
        tw = 300;
        th = 170;
    } else if (argc >= 2 && !strcmp(argv[1], "stocks")) {
        kind = G_STOCKS;
        snprintf(a->name, sizeof(a->name), "stocks");
        snprintf(a->title, sizeof(a->title), "Stocks");
        tw = 300;
        th = 230;
    } else if (argc >= 2 && !strcmp(argv[1], "mail")) {
        kind = G_MAIL;
        snprintf(a->name, sizeof(a->name), "mail");
        snprintf(a->title, sizeof(a->title), "Mail");
        tw = 300;
        th = 240;
    } else if (argc >= 2 && !strcmp(argv[1], "equalizer")) {
        kind = G_EQ;
        snprintf(a->name, sizeof(a->name), "equalizer");
        snprintf(a->title, sizeof(a->title), "Equalizer");
        tw = 300;
        th = 150;
    } else if (argc >= 2 && !strcmp(argv[1], "eyes")) {
        if (argc >= 3 && !strcmp(argv[2], "--toggle")) {                  /* put the card on the desktop for good, or take it away */
            signal(SIGCHLD, SIG_DFL);
            int r = deskcard_toggle("eyes", "340x270", "What the eye tracker sees");
            printf("%s\n", r == 0 ? "The Eyes card is off." : r == 1 ? "The Eyes card is on." : "The Eyes card is on, but it could not be remembered.");
            return 0;
        }
        kind = G_EYES;
        snprintf(a->name, sizeof(a->name), "eyes");
        snprintf(a->title, sizeof(a->title), "Eyes");
        tw = 340;
        th = 270;
    } else if (argc >= 2 && !strcmp(argv[1], "music")) {
        kind = G_MUSIC;
        snprintf(a->name, sizeof(a->name), "music");
        snprintf(a->title, sizeof(a->title), "Music");
        tw = 300;
        th = 128;
    } else {
        for (int i = 1; i < argc; i++)
            for (int k = 0; k < 4; k++)
                if (!strcmp(argv[i], def[k].name))
                    kind = k;
    }
    if (kind < 0) {
        fprintf(stderr, "usage: mellagui-gadget clipboard|mixer|system|smart|weather|music|price|stocks|equalizer|mail|eyes [--toggle] | text NAME [options] -- PROGRAM [ARGS...]\n");
        return 2;
    }
    a->kind = (enum kind)kind;
    a->cursor = -1;
    a->drag_part = LM_MIXER_NOTHING;
    a->smart_drag = -1;
    int dw = def[kind < 4 ? kind : 0].w, dh = def[kind < 4 ? kind : 0].h;
    int min_w = kind < 4 ? def[kind].min_w : 120, min_h = kind < 4 ? def[kind].min_h : 60;
    const char *app_name = kind < 4 ? def[kind].name : a->name, *title = kind < 4 ? def[kind].title : a->title;
    if (kind == G_TEXT || kind == G_WEATHER || kind == G_MUSIC || kind == G_PRICE || kind == G_STOCKS || kind == G_EQ || kind == G_MAIL || kind == G_EYES) {
        dw = tw;
        dh = th;
        if (kind == G_WEATHER) {
            min_w = 200;
            min_h = 110;
        } else if (kind == G_MUSIC) {
            min_w = 220;
            min_h = 100;
        } else if (kind == G_PRICE) {
            min_w = 220;
            min_h = 120;
        } else if (kind == G_STOCKS) {
            min_w = 200;
            min_h = 110;
        } else if (kind == G_EQ) {
            min_w = 220;
            min_h = 120;
        } else if (kind == G_MAIL) {
            min_w = 220;
            min_h = 110;
        } else if (kind == G_EYES) {
            min_w = 240;
            min_h = 170;
        }
    } else if (kind == G_CLIP) {
        dw = lm_metrics.gadget_width;
        dh = TITLE_H + 5 * ENTRY_H + PAD;
    } else if (kind == G_MIXER) {
        dw = LM_MAX(lm_metrics.mixer_width, min_w);
        dh = lm_metrics.mixer_height;
    } else if (kind == G_SYS) {
        dw = lm_metrics.sys_width;
        dh = lm_metrics.sys_height;
    }
    signal(SIGCHLD, kind == G_WEATHER || kind == G_PRICE || kind == G_STOCKS || kind == G_EQ || kind == G_MAIL ? SIG_DFL : SIG_IGN);         /* fire-and-forget children (pactl, mellagui-smart --set); the weather waits for its curl */
    signal(SIGPIPE, SIG_IGN);
    static const struct wlwin_ops ops = { .paint = paint, .global = global_event, .pointer = pointer_event, .keyboard = keyboard_event, .close = close_ask, .menu = menu_event };
    if (wlwin_connect(&a->win, "mellagui-gadget", &ops, a) < 0)
        return 1;
    a->loop = lm_loop_create();
    if (kind == G_CLIP && !a->settings) {
        fprintf(stderr, "mellagui-gadget: the compositor offers no mellagui_settings_v1 (or not to this program)\n");
        wlwin_destroy(&a->win);
        return 1;
    }
    if (kind == G_MIXER) {
        a->mixer = lm_mixer_create(a->loop, changed, a);
        lm_mixer_on_applied(a->mixer, mixer_applied, a);
    } else if (kind == G_SYS) {
        a->sys = lm_sysinfo_create(a->loop, changed, a);
    } else if (kind == G_SMART) {
        a->smart = lm_smart_create(a->loop, changed, a);
    } else if (kind == G_TEXT) {
        a->tick = lm_loop_add_timer(a->loop, text_tick, a);
    } else if (kind == G_PRICE) {
        static struct spot sp;
        sp_init(&sp);
        a->sp = &sp;
        a->sp_hover = -1;
        a->sp_btn_hover = -1;
        a->sp_plan_size = a->sp_names_size = -2;
        price_plan_read(a);
        char path[PATH_MAX];                                            /* mellagui-smart finds the card by this */
        runtime_file("mellagui-price-card.pid", path, sizeof(path));
        FILE *pf = fopen(path, "w");
        if (pf) {
            fprintf(pf, "%d\n", (int)getpid());
            fclose(pf);
        }
    } else if (kind == G_STOCKS) {
        static struct stocks st;
        st_init(&st, 120);
        a->st = &st;
        char path[PATH_MAX];                                            /* mellagui-stocks finds the card by this (its C button takes it away) */
        runtime_file("mellagui-stocks-card.pid", path, sizeof(path));
        FILE *pf = fopen(path, "w");
        if (pf) {
            fprintf(pf, "%d\n", (int)getpid());
            fclose(pf);
        }
    } else if (kind == G_MAIL) {
        char path[PATH_MAX];                                            /* mellagui-mail and its watcher find the card by this */
        runtime_file("mellagui-mail-card.pid", path, sizeof(path));
        FILE *pf = fopen(path, "w");
        if (pf) {
            fprintf(pf, "%d\n", (int)getpid());
            fclose(pf);
        }
    } else if (kind == G_EQ) {
        a->eqc.hover = -1;
        eq_load(&a->eqc.e);
        a->eqc.stamp = eq_conf_stamp();
        char path[PATH_MAX];                                            /* mellagui-equalizer finds the card by this (its Desktop card button takes it away) */
        runtime_file("mellagui-equalizer-card.pid", path, sizeof(path));
        FILE *pf = fopen(path, "w");
        if (pf) {
            fprintf(pf, "%d\n", (int)getpid());
            fclose(pf);
        }
    } else if (kind == G_EYES) {
        char path[PATH_MAX];
        a->eyes_off = eyes_off_path(path, sizeof(path)) && access(path, F_OK) == 0;
        a->bubble_wanted = !a->eyes_off && bubble_saved() && gaze_calibrated();    /* (no black screen unasked) */                                      /* --toggle finds the card by this */
        deskcard_pidfile("eyes", path, sizeof(path));
        FILE *pf = fopen(path, "w");
        if (pf) {
            fprintf(pf, "%d\n", (int)getpid());
            fclose(pf);
        }
    } else if (kind == G_MUSIC) {
        a->mu.hover = -1;
        char path[PATH_MAX];                                            /* mellagui-music finds the card by this (its C button takes it away) */
        runtime_file("mellagui-music-card.pid", path, sizeof(path));
        FILE *pf = fopen(path, "w");
        if (pf) {
            fprintf(pf, "%d\n", (int)getpid());
            fclose(pf);
        }
        music_read(a);
    } else if (kind == G_WEATHER) {
        static struct wx wx;
        wx_init(&wx);
        a->wx = &wx;
        char path[4096];                                                /* mellagui-weather finds the card by this (its C button takes it away) */
        wx_cache_path(path, sizeof(path), "card.pid");
        FILE *pf = fopen(path, "w");
        if (pf) {
            fprintf(pf, "%d\n", (int)getpid());
            fclose(pf);
        }
        deskcard_pidfile("weather", path, sizeof(path));             /* mellagui-gadgets finds it by this */
        FILE *df = fopen(path, "w");
        if (df) {
            fprintf(df, "%d\n", (int)getpid());
            fclose(df);
        }
    }
    screen_apply(a);
    if (kind == G_CLIP && wlc_roundtrip(a->win.c) < 0) {            /* the value burst */
        wlwin_destroy(&a->win);
        return 1;
    }
    char app_id[64];
    snprintf(app_id, sizeof(app_id), "mellagui.gadget.%.24s", app_name);
    snprintf(a->zname, sizeof(a->zname), "gadget-%.24s", app_name);
    a->zoom = zoom_snap(lm_zoom_conf_load(a->zname));                   /* the content scale this card was left at */
    a->min_w0 = min_w;
    a->min_h0 = min_h;
    wlwin_set_zoom(&a->win, a->zoom);
    a->base_w = dw;
    a->base_h = dh;
    dw = (int)(dw * a->zoom / 100.0 + 0.5);
    dh = (int)(dh * a->zoom / 100.0 + 0.5);
    a->exp_w = dw;
    a->exp_h = dh;
    if (wlwin_open(&a->win, title, app_id, dw, dh, min_w * a->zoom / 100, min_h * a->zoom / 100) < 0)
        return 1;
    zoom_limits(a);                                                     /* the compositor holds the card to these */
    signal(SIGUSR1, on_usr1);
    if (kind == G_MUSIC || kind == G_WEATHER || kind == G_PRICE || kind == G_STOCKS || kind == G_EQ || kind == G_MAIL || kind == G_EYES)
        signal(SIGTERM, on_term);
    while (!g_term && wlwin_step(&a->win, a->screen_off ? 1000 : a->gaze.stage != GAZE_OFF ? 30 : 50)) { /* asleep: settings still wake it at once */
        lm_loop_dispatch(a->loop, 0);
        weather_tick(a);
        music_tick(a);
        price_tick(a);
        stocks_tick(a);
        mail_tick(a);
        eqc_tick(a);
        eyes_tick(a);
        if (a->want_reset && !a->win.redraw && ++a->want_reset > 3) {
            a->want_reset = 0;
            send_set(a, "gadget-reset", kind_name(a->kind));
        }
        if (g_refresh) {
            g_refresh = 0;
            if (a->smart)
                lm_smart_refresh(a->smart);
        }
    }
    if (a->kind == G_MUSIC || a->kind == G_PRICE || a->kind == G_STOCKS || a->kind == G_EQ || a->kind == G_MAIL) {
        char path[PATH_MAX];
        runtime_file(a->kind == G_MUSIC ? "mellagui-music-card.pid" : a->kind == G_PRICE ? "mellagui-price-card.pid" : a->kind == G_EQ ? "mellagui-equalizer-card.pid" : a->kind == G_MAIL ? "mellagui-mail-card.pid" : "mellagui-stocks-card.pid", path, sizeof(path));
        FILE *pf = fopen(path, "r");
        int pid = 0;
        if (pf) {
            if (fscanf(pf, "%d", &pid) != 1)
                pid = 0;
            fclose(pf);
        }
        if (pid == (int)getpid())
            unlink(path);
        free(a->mu.px);
        if (a->sp)
            sp_free(a->sp);
        if (a->st)
            st_free(a->st);
    }
    if (a->kind == G_EYES) {
        gaze_stop(&a->gaze);
        wlc_flush(a->win.c);
        tobii_stop();
        char path[PATH_MAX];
        if (deskcard_pid("eyes") == (int)getpid()) {
            deskcard_pidfile("eyes", path, sizeof(path));
            unlink(path);
        }
    }
    if (a->wx) {
        char path[4096];
        wx_cache_path(path, sizeof(path), "card.pid");
        char *t = wx_read_file(path, 64, NULL);
        if (t && atoi(t) == (int)getpid())
            unlink(path);
        free(t);
        wx_free(a->wx);
    }
    wlwin_destroy(&a->win);
    return 0;
}
