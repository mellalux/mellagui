/* mellagui-cctv - live pictures of the network cameras in the house (XiongMai cameras, the ones the iCSee app talks to), a window of the wlwin family.
 *
 *   mellagui-cctv [--config FILE] [--size WxH]
 *   mellagui-cctv --list | --selftest | --watch | --timelapse NAME --every SECONDS | --card NAME
 *
 * The cameras are named in $XDG_CONFIG_HOME/mellagui/cctv.conf ($MELLAGUI_CCTV_CONF), one a line, at most eight:
 *
 *   # name    address[:port]   user    password ("-" = none)
 *   Yard      192.168.1.20     admin   secret
 *
 * The window writes it too (cctvconf.c): + (or the rail's button) adds a camera, a right click on a camera edits or removes it (E and Delete for the one
 * shown alone). The card (cctvform.c) can Test a login - one try a press - and Find the addresses on the local network where a camera answers
 * (cctvfind.c). A change holds at once: only the camera it is about is connected again.
 *
 * All of them are shown side by side (their small streams); a click or a number key shows one alone with its big stream, Esc goes back. The program
 * talks to the cameras directly (dvrip.c), nothing leaves the local network; ffmpeg turns the H.264 / H.265 into pictures. A lost connection is made
 * again by itself, but a camera that REFUSES the login is not asked again until you say so (R): cameras lock accounts after a few wrong tries.
 *
 * S saves a picture and V starts / stops a recording (of the camera shown alone, else of every camera that is live): full size, into ~/CCTV
 * ($MELLAGUI_CCTV_DIR), cctvrec.c. M plays the sound of the camera shown alone ($MELLAGUI_CCTV_PLAYER = a program that takes 16 bit 8000 Hz mono
 * samples, or "none"). O opens the folder.
 * A camera shown alone can be steered: the arrow keys or the pad on its picture move it while they are held (cctvctl.c). P shows a strip with its four
 * positions: a click on one goes there (or 1..4), "Set here" (Shift+1..4) makes the view as it is that position - its small picture is kept beside the
 * list of cameras (cctv-positions/). T talks to the camera, sets its loudspeaker and plays sounds on it
 * (the folder cctv-sounds/ holds the user's own). The wheel, + and - buttons zoom into the picture, which is then dragged.
 * C opens the settings, one card with pages: picture and night (N), detection, alarms (L), arrivals (the path), people, the camera (clock, restart,
 * timelapse, patrol, a card on the desktop). What an alarm does is done by `mellagui-cctv --watch`, a process without a window that goes on when this one
 * is closed (cctvalarm.c). A opens the recordings on its memory card, a day at a time (cctvarch.c): Enter plays one here as it arrives
 * from the camera - nothing is written to the disk; Space pauses, the arrows and the bar move in it, M gives its sound -, S saves it into the folder. F1 (or the ? button) opens the help,
 * pages of text (cctvhelp.h).
 *
 * Every camera has a thread of its own: it keeps the connection, feeds ffmpeg and takes its pictures; the window only shows the newest one.
 */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <sys/file.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <dirent.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "cctvalarm.h"
#include "cctvarch.h"
#include "cctvcast.h"
#include "cctvconf.h"
#include "cctvctl.h"
#include "cctvtalk.h"
#include "cctvsounds.h"
#include "cctvform.h"
#include "cctvhelp.h"
#include "cctvlapse.h"
#include "cctvpeople.h"
#include "cctvperson.h"
#include "cctvwho.h"
#include "cctvrec.h"
#include "dvrip.h"
#include "faceid.h"
#include "nn.h"
#include "ffpipe.h"
#include "font.h"
#include "keymap.h"
#include "metrics.h"
#include "protocol.h"
#include "theme.h"
#include "uikit.h"
#include "util.h"
#include "wlc.h"
#include "wlcard.h"
#include "wlclip.h"
#include "wlrail.h"
#include "wlsbar.h"
#include "wlwin.h"
#include "../src/lang.h"

#define MAX_CAMS CCTV_MAX
#define STAT_H 24
#define GAP 6
#define PENDING_MAX (8u << 20)              /* video waiting for a decoder that is too slow */
#define SILENT_MS 15000                     /* a stream with no pictures for this long is made again */

enum state { ST_IDLE, ST_CONNECTING, ST_WAITING, ST_LIVE, ST_RETRY, ST_REFUSED };
static const char *const STATE_NAME[] = { "idle", "connecting", "waiting", "live", "retry", "refused" };
enum { WANT_NONE, WANT_SUB, WANT_MAIN };
struct playback;

struct decoder {
    pid_t pid;
    int in, out;
    int codec, w, h;                        /* what it reads and the size of the pictures it makes */
    int src_w, src_h;
    uint32_t *px;                           /* the picture being read */
    size_t have;
};

/* A small copy of what a position shows (made when it was set from here). */
struct thumb {
    uint32_t *px;
    int w, h;
};

struct cam {
    /* from the file */
    char name[48], host[128], user[64], pass[96];
    int port;

    pthread_t thread;
    bool running;                           /* the thread was started */
    int wake[2];
    pthread_mutex_t lock;
    /* the window's wishes (under the lock) */
    int want;                               /* WANT_* */
    unsigned cmd;                           /* goes up when the connection has to be made again */
    int box_w, box_h;                       /* the room the picture has, in buffer pixels */
    bool quit;
    bool listen;                            /* play its sound */
    /* what the thread tells (under the lock) */
    enum state state;
    char msg[200];
    uint32_t *px;                           /* the newest picture */
    int w, h;
    int stream;                             /* which stream that picture came from */
    unsigned serial;                        /* goes up with every change worth painting */
    unsigned frames;
    int fps10, kbps;
    int src_w, src_h;
    double aspect;                          /* width / height of what the camera sees (the main stream's), 0 = not known */

    /* the thread's own */
    struct dv_session s;
    struct dv_demux demux;
    struct dv_packets packets;
    struct decoder dec;
    uint8_t *pend;
    size_t pend_len, pend_cap;
    bool need_key;
    int cur_stream;
    unsigned dec_failures;
    unsigned got_frames, got_bytes;         /* since the last count */
    int64_t last_picture;
    pid_t player;                           /* the program that plays the sound, 0 = none */
    int speaker;                            /* its input */
    bool mute_failed;                       /* it ended by itself: not started again before M */
    bool broken;                            /* the connection is to be dropped (cur message says why) */
    char why[200];
    /* the window's own */
    struct cctv_job *rec, *snap;
    struct cctv_ctl *ctl;                   /* steering, once the camera has been shown alone */
    struct cctv_view view;                  /* what it last told */
    bool asked;                             /* its settings, since it was last shown alone */
    unsigned seen, rec_seen;
    int rec_secs;
    struct lm_rect tile, pic;
    struct thumb pos[CCTV_POSITIONS], pos_new[CCTV_POSITIONS];      /* the positions' pictures; pos_new: waiting for the camera to agree */
    int patrol_s, patrol_at;                /* it goes round its positions, this long at each (0 = no); the one it went to last */
    int64_t patrol_next;
    bool pos_loaded;
};

struct app {
    struct wlwin win;
    struct cam *cam[MAX_CAMS];
    int n;
    int single;                             /* the camera shown alone, -1 = all */
    int hover, rhover, shover;              /* the tile, the button of the left and of the right rail under the pointer */
    double px, py;
    struct wlrail_anim ran, san;
    struct wlhelp help;                     /* F1 */
    bool help_open;
    int help_hover, help_down;              /* its Close button */
    const char *conf;
    bool sound;                             /* M */
    int moving, move_dir;                   /* the camera that is being moved (-1 = none) and which way */
    uint32_t move_key;                      /* the key held for it, 0 = the pad is */
    int menu, menu_cam;                     /* the menu that is open: MENU_* */
    int menu_do[16];                        /* what its entries do */
    struct cctv_scene scenes[CCTV_SCENES_MAX];      /* of the smart home, as the alarm menu last asked */
    int nscenes;
    struct cctv_want want[MAX_CAMS];        /* what to do on an alarm */
    bool path_open, path_drag, path_half;   /* the path of the camera shown alone is being set; a side is being drawn; only the first one is there */
    struct cctv_want path_old;              /* as it was before the first side */
    int pick_side;                          /* the lists of sounds and scenes are for this way along the path, -1 = for the alarm */
    bool pos_open;                          /* the panel of positions (of the camera shown alone) */
    bool talk_open;                         /* the panel for talking to the camera and its loudspeaker's volume (T) */
    struct cctv_talk *talk;                 /* the microphone that goes to the camera, NULL = it is off (closing the panel ends it) */
    int talk_level;                         /* what the meter shows */
    bool vol_drag;                          /* the slider is held */
    int vol_val;                            /* the slider's value while it is held, 0..100 */
    struct cctv_sound sounds[CCTV_SOUNDS_MAX];      /* the panel's sound buttons (listed anew when it opens) */
    int nsounds, playing;                   /* playing: the sound `talk` is sending, -1 = it is the microphone */
    double zoom, zx, zy;                    /* the camera shown alone: 1 = all of it; the middle of what is seen, 0..1 */
    bool setup_open;                        /* the settings of the camera shown alone (C): a card with pages */
    int set_page, set_hover, set_down;      /* the page; the item and the tab under the pointer, the one pressed */
    int npeople, pick_person;               /* the people known by their faces; the list of sounds is for this one, -1 = none */
    struct cctv_person_card person;         /* adding a person or pictures of one: over the settings */
    char people[CCTV_PEOPLE_MAX][CCTV_PERSON_NAME], people_sound[CCTV_PEOPLE_MAX][40];
    int people_pics[CCTV_PEOPLE_MAX];
    int64_t restart_ask_until;              /* "Restart" was pressed once: a second press does it */
    int lapse_every, lapse_pictures;        /* the timelapse of the camera shown alone, as last looked at (0 = none) */
    int64_t lapse_look;
    bool card_on;                           /* ... and is it on the desktop */
    bool panning;                           /* the zoomed picture is held */
    double pan_x, pan_y;                    /* where the pointer was */
    int pos_ask;                            /* the position that is asked about before it is replaced, -1 = none */
    int64_t pos_ask_until;
    char wants_path[PATH_MAX];
    /* the card's recordings of a day */
    int arch;                               /* the camera whose recordings are shown, -1 = none */
    struct tm day;
    struct cctv_arch *list, *fetch;
    struct playback *play;                  /* the recording that is being watched, NULL = the list shows */
    int play_file;                          /* which row it is */
    struct dv_file *files;
    int nfiles, *shown, nshown;             /* shown: the files in the list, newest first (movement only: those) */
    int sel, top, bar_grab;
    bool motion_only, loading, bar_held;
    unsigned list_seen, fetch_seen;
    int fetch_pct;
    char fetch_what[16], arch_msg[240];
    int64_t click_ms;
    int click_row;
    char note[600];                         /* a word for the status line */
    int64_t note_until;
    char dir[400];                          /* where pictures and recordings go */
    char last_clip[512];                    /* the clip that was recorded last in this session ("" = none) */
    pid_t share_pid;                        /* the child that makes the copy for Facebook & co (`mellagui-view --share`), 0 = none */
    char share_out[PATH_MAX];               /* the copy it is making */
    char conf_note[300];                    /* why there are no cameras */
    bool started;                           /* the window is there: cameras have threads */
    /* a camera on a TV of the home network (cctvcast.h: a child does it) */
    pid_t tv_pid;                           /* the child, 0 = none */
    int tv_in, tv_out;                      /* its stdin (closing it ends the showing) and stdout */
    char tv_cam[48], tv_line[400];
    int tv_len;
    struct tvcast_dev tv_on;
    struct tvcast_find tv_find;
    struct tvcast_dev tv_dev[TVCAST_DEVS], tv_menu[TVCAST_DEVS];
    int ntv_dev, ntv_menu;
    bool tv_menu_wanted, tv_menu_open;
    struct cctv_form form;                  /* the card that changes the list */
    struct wlclip clip;
};

static const char *g_dump;
static volatile sig_atomic_t g_end;          /* SIGTERM / SIGINT: the recordings are finished first */
static void on_end(int sig) { (void)sig; g_end = 1; }
static const char *g_ffmpeg;

static int64_t now_ms(void) { return wlrail_now(); }

/* ---- the file ------------------------------------------------------------------------------------------------------------ */

static void conf_path(char *out, size_t cap, const char *cli)
{
    const char *env = getenv("MELLAGUI_CCTV_CONF"), *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    if (cli)
        snprintf(out, cap, "%s", cli);
    else if (env && *env)
        snprintf(out, cap, "%s", env);
    else if (xdg && *xdg)
        snprintf(out, cap, "%s/mellagui/cctv.conf", xdg);
    else
        snprintf(out, cap, "%s/.config/mellagui/cctv.conf", home ? home : ".");
}

static void cam_entry(const struct cam *c, struct cctv_entry *e)
{
    memset(e, 0, sizeof(*e));
    memcpy(e->name, c->name, sizeof(e->name));
    memcpy(e->host, c->host, sizeof(e->host));
    memcpy(e->user, c->user, sizeof(e->user));
    memcpy(e->pass, c->pass, sizeof(e->pass));
    e->port = c->port;
}

/* A camera of the list, not yet connected (cam_run). */
static struct cam *cam_new(const struct cctv_entry *e)
{
    struct cam *c = calloc(1, sizeof(*c));
    if (!c || pipe2(c->wake, O_CLOEXEC | O_NONBLOCK) < 0) {
        free(c);
        return NULL;
    }
    memcpy(c->name, e->name, sizeof(c->name));
    memcpy(c->host, e->host, sizeof(c->host));
    memcpy(c->user, e->user, sizeof(c->user));
    memcpy(c->pass, e->pass, sizeof(c->pass));
    c->port = e->port;
    dv_init(&c->s);
    pthread_mutex_init(&c->lock, NULL);
    return c;
}

static void load_conf(struct app *a)
{
    struct cctv_entry e[MAX_CAMS];
    int n = cctvconf_load(a->conf, e, a->conf_note, sizeof(a->conf_note));
    for (int i = 0; i < n; i++)
        if ((a->cam[a->n] = cam_new(&e[i])) != NULL)
            a->n++;
}

/* ---- the decoder --------------------------------------------------------------------------------------------------------- */

static void dec_stop(struct decoder *d)
{
    if (!d->pid)
        return;
    close(d->in);
    close(d->out);
    kill(d->pid, SIGKILL);                  /* it holds nothing worth saving */
    waitpid(d->pid, NULL, 0);
    free(d->px);
    memset(d, 0, sizeof(*d));
}

static bool dec_start(struct decoder *d, int codec, int w, int h)
{
    int in[2], out[2];
    if (!g_ffmpeg || pipe2(in, O_CLOEXEC) < 0)
        return false;
    if (pipe2(out, O_CLOEXEC) < 0) {
        close(in[0]);
        close(in[1]);
        return false;
    }
    uint32_t *px = malloc((size_t)w * (size_t)h * 4);
    char vf[64];
    snprintf(vf, sizeof(vf), "scale=%d:%d:flags=bilinear", w, h);
    pid_t pid = px ? fork() : -1;
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        dup2(in[0], 0);
        dup2(out[1], 1);
        /* (not -fflags nobuffer: with it ffmpeg sometimes throws away the key frame it probed with, and then nothing comes) */
        execl(g_ffmpeg, g_ffmpeg, "-hide_banner", "-loglevel", "quiet", "-flags", "low_delay", "-probesize", "32", "-analyzeduration", "0",
              "-f", codec == DV_CODEC_H265 ? "hevc" : "h264", "-i", "pipe:0", "-an", "-sn", "-vf", vf, "-fps_mode", "passthrough", "-f", "rawvideo", "-pix_fmt", "bgr0",
              "-flush_packets", "1", "pipe:1", (char *)NULL);
        _exit(127);
    }
    close(in[0]);
    close(out[1]);
    if (pid < 0) {
        close(in[1]);
        close(out[0]);
        free(px);
        return false;
    }
    memset(d, 0, sizeof(*d));
    d->pid = pid;
    d->in = in[1];
    d->out = out[0];
    d->codec = codec;
    d->w = w;
    d->h = h;
    d->px = px;
    fcntl(d->in, F_SETFL, O_NONBLOCK);
    fcntl(d->out, F_SETFL, O_NONBLOCK);
    if (fcntl(d->out, F_SETPIPE_SZ, 1 << 20) < 0) {}
    return true;
}

/* ---- a camera's thread ----------------------------------------------------------------------------------------------------- */

static void tell(struct cam *c, enum state st, const char *msg)
{
    pthread_mutex_lock(&c->lock);
    c->state = st;
    snprintf(c->msg, sizeof(c->msg), "%s", msg);
    if (st != ST_LIVE)
        c->fps10 = c->kbps = 0;
    c->serial++;
    pthread_mutex_unlock(&c->lock);
}

/* The shape of the picture: the small streams are often stored squeezed (704 x 576 for a 4:3 or 16:9 view), so the big stream's shape counts. */
static double picture_aspect(double known, int w, int h)
{
    bool squeezed = (w == 704 || w == 960 || w == 352) && (h == 576 || h == 480 || h == 288 || h == 240);
    if (squeezed)
        return known > 0 ? known : 4.0 / 3.0;
    return w > 0 && h > 0 ? (double)w / h : 4.0 / 3.0;
}

/* The size ffmpeg is to make: the picture's shape inside the box, never bigger than the source, even numbers. */
static void output_size(double aspect, int src_w, int src_h, int box_w, int box_h, int *w, int *h)
{
    double full_w = LM_MAX((double)src_w, src_h * aspect);
    double ow = LM_MIN((double)box_w, box_h * aspect);
    ow = LM_CLAMP(ow, 64.0, LM_MAX(full_w, 64.0));
    *w = ((int)(ow + 0.5) + 1) & ~1;
    *h = ((int)(ow / aspect + 0.5) + 1) & ~1;
    *w = LM_CLAMP(*w, 64, 4096);
    *h = LM_CLAMP(*h, 48, 4096);
}

static bool pend_add(struct cam *c, const void *p, size_t n)
{
    if (c->pend_len + n > c->pend_cap) {
        size_t want = c->pend_cap ? c->pend_cap : 1u << 18;
        while (want < c->pend_len + n)
            want *= 2;
        uint8_t *b = realloc(c->pend, want);
        if (!b)
            return false;
        c->pend = b;
        c->pend_cap = want;
    }
    memcpy(c->pend + c->pend_len, p, n);
    c->pend_len += n;
    return true;
}

/* ---- sound ---- */

static void player_stop(struct cam *c)
{
    if (!c->player)
        return;
    close(c->speaker);
    kill(c->player, SIGKILL);               /* silence at once: it would first play out what it holds */
    waitpid(c->player, NULL, 0);
    c->player = 0;
}

static bool player_start(struct cam *c)
{
    const char *own = getenv("MELLAGUI_CCTV_PLAYER");
    int p[2];
    if ((own && !strcmp(own, "none")) || pipe2(p, O_CLOEXEC) < 0)
        return false;
    pid_t pid = fork();
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        dup2(p[0], 0);
        if (own && *own) {
            execl(own, own, (char *)NULL);
        } else {
            execlp("paplay", "paplay", "--raw", "--format=s16le", "--rate=8000", "--channels=1", "--latency-msec=150", (char *)NULL);
            execlp("pw-cat", "pw-cat", "--playback", "--raw", "--format=s16", "--rate=8000", "--channels=1", "-", (char *)NULL);
            execlp("aplay", "aplay", "-q", "-t", "raw", "-f", "S16_LE", "-r", "8000", "-c", "1", (char *)NULL);
        }
        _exit(127);
    }
    close(p[0]);
    if (pid < 0) {
        close(p[1]);
        return false;
    }
    c->player = pid;
    c->speaker = p[1];
    fcntl(c->speaker, F_SETFL, O_NONBLOCK);
    if (fcntl(c->speaker, F_SETPIPE_SZ, 4096) < 0) {}        /* a quarter of a second at most waits in the pipe */
    return true;
}

static int16_t alaw(uint8_t v)
{
    v ^= 0x55;
    int t = (v & 15) << 4, e = (v >> 4) & 7;
    t = e == 0 ? t + 8 : (t + 0x108) << (e - 1);
    return (int16_t)(v & 0x80 ? t : -t);
}

static void play(struct cam *c, const uint8_t *data, size_t len)
{
    pthread_mutex_lock(&c->lock);
    bool wanted = c->listen;
    pthread_mutex_unlock(&c->lock);
    if (!wanted) {
        player_stop(c);
        c->mute_failed = false;
        return;
    }
    if (c->mute_failed || (!c->player && !player_start(c)))
        return;
    int16_t out[1024];
    while (len) {
        size_t n = len < LM_ARRAY_LEN(out) ? len : LM_ARRAY_LEN(out);
        for (size_t i = 0; i < n; i++)
            out[i] = alaw(data[i]);
        if (write(c->speaker, out, n * 2) < 0 && errno != EAGAIN && errno != EINTR) {     /* (a full pipe: these samples are dropped) */
            player_stop(c);
            c->mute_failed = true;
            return;
        }
        data += n;
        len -= n;
    }
}

static void on_frame(void *ud, const struct dv_frame *f)
{
    struct cam *c = ud;
    if (f->kind == DV_AUDIO && f->codec == DV_SOUND_ALAW)
        play(c, f->data, f->len);
    if (f->kind != DV_VIDEO && f->kind != DV_VIDEO_KEY)
        return;
    if (f->kind == DV_VIDEO_KEY && (f->codec == DV_CODEC_H264 || f->codec == DV_CODEC_H265)) {
        pthread_mutex_lock(&c->lock);
        if (c->cur_stream == WANT_MAIN && f->w > 0 && f->h > 0)
            c->aspect = (double)f->w / f->h;
        c->src_w = f->w;
        c->src_h = f->h;
        double asp = picture_aspect(c->aspect, f->w, f->h);
        int bw = c->box_w, bh = c->box_h;
        pthread_mutex_unlock(&c->lock);
        int ow, oh;
        output_size(asp, f->w, f->h, bw > 0 ? bw : 640, bh > 0 ? bh : 480, &ow, &oh);
        /* a decoder lives until the stream changes, or the room has changed by a good deal; a new one begins with a key frame */
        struct decoder *d = &c->dec;
        if (!d->pid || d->codec != f->codec || d->src_w != f->w || d->src_h != f->h || abs(d->w - ow) * 8 > d->w || abs(d->h - oh) * 8 > d->h) {
            dec_stop(d);
            c->pend_len = 0;
            if (!dec_start(d, f->codec, ow, oh)) {
                c->broken = true;
                snprintf(c->why, sizeof(c->why), tr("ffmpeg cannot be started"));
                return;
            }
            d->src_w = f->w;
            d->src_h = f->h;
        }
        c->need_key = false;
    }
    if (!c->dec.pid || c->need_key)
        return;
    if (c->pend_len + f->len > PENDING_MAX) {          /* the decoder cannot keep up: begin again at the next key frame */
        dec_stop(&c->dec);
        c->pend_len = 0;
        c->need_key = true;
        return;
    }
    /* an access unit delimiter behind the frame tells ffmpeg that it is complete: without it the picture waits for the next frame */
    static const uint8_t aud264[] = { 0, 0, 0, 1, 0x09, 0xf0 }, aud265[] = { 0, 0, 0, 1, 0x46, 0x01, 0x50 };
    bool hevc = c->dec.codec == DV_CODEC_H265;
    if (!pend_add(c, f->data, f->len) || !pend_add(c, hevc ? aud265 : aud264, hevc ? sizeof(aud265) : sizeof(aud264))) {
        c->broken = true;
        snprintf(c->why, sizeof(c->why), tr("out of memory"));
    }
}

static void on_packet(void *ud, int msg, const uint8_t *body, size_t len)
{
    struct cam *c = ud;
    if (msg != DV_MSG_STREAM)
        return;
    c->got_bytes += (unsigned)len;
    if (!dv_demux_feed(&c->demux, body, len, on_frame, c)) {
        c->broken = true;
        snprintf(c->why, sizeof(c->why), tr("out of memory"));
    }
}

static void publish(struct cam *c)
{
    struct decoder *d = &c->dec;
    pthread_mutex_lock(&c->lock);
    uint32_t *next = c->px;                 /* the picture shown until now becomes the one to read into, when it is as big */
    if (!next || c->w != d->w || c->h != d->h) {
        next = malloc((size_t)d->w * (size_t)d->h * 4);
        if (!next) {
            pthread_mutex_unlock(&c->lock);
            return;
        }
        free(c->px);
    }
    c->px = d->px;
    c->w = d->w;
    c->h = d->h;
    c->stream = c->cur_stream;
    c->frames++;
    c->serial++;
    bool first = c->state != ST_LIVE;
    if (first) {
        c->state = ST_LIVE;
        c->msg[0] = 0;
    }
    pthread_mutex_unlock(&c->lock);
    d->px = next;
    c->got_frames++;
    c->dec_failures = 0;
    c->last_picture = now_ms();
}

static void drain_wake(struct cam *c)
{
    char b[64];
    while (read(c->wake[0], b, sizeof(b)) > 0) {}
}

/* Takes the pictures the decoder has made and gives it what waits for it. */
static void dec_pump(struct cam *c, bool readable, bool writable)
{
    if (readable && c->dec.pid) {
        size_t total = (size_t)c->dec.w * (size_t)c->dec.h * 4;
        for (;;) {
            ssize_t k = read(c->dec.out, (uint8_t *)c->dec.px + c->dec.have, total - c->dec.have);
            if (k > 0) {
                c->dec.have += (size_t)k;
                if (c->dec.have == total) {
                    c->dec.have = 0;
                    publish(c);
                }
                continue;
            }
            if (k < 0 && (errno == EAGAIN || errno == EINTR))
                break;
            dec_stop(&c->dec);          /* ffmpeg gave up */
            c->pend_len = 0;
            c->need_key = true;
            if (++c->dec_failures >= 3) {
                snprintf(c->why, sizeof(c->why), tr("ffmpeg cannot decode this stream"));
                c->broken = true;
            }
            break;
        }
    }
    if (writable && c->dec.pid && c->pend_len) {
        ssize_t k = write(c->dec.in, c->pend, c->pend_len);
        if (k > 0) {
            memmove(c->pend, c->pend + k, c->pend_len - (size_t)k);
            c->pend_len -= (size_t)k;
        } else if (k < 0 && errno != EAGAIN && errno != EINTR) {
            c->pend_len = 0;            /* (the end of ffmpeg shows on its output) */
        }
    }
}

/* Shows the stream until something goes wrong (c->why says what) or the window wants something else. */
static void watch(struct cam *c, unsigned cmd)
{
    int64_t now = now_ms(), next_alive = now + c->s.alive_s * 500, counted = now;
    c->last_picture = now;
    c->need_key = true;
    c->broken = false;
    c->got_frames = c->got_bytes = 0;
    c->dec_failures = 0;
    fcntl(c->s.data, F_SETFL, O_NONBLOCK);
    fcntl(c->s.ctl, F_SETFL, O_NONBLOCK);
    static __thread uint8_t buf[65536];
    while (!c->broken) {
        struct pollfd p[5] = { { .fd = c->wake[0], .events = POLLIN }, { .fd = c->s.data, .events = POLLIN }, { .fd = c->s.ctl, .events = POLLIN },
                               { .fd = c->dec.pid ? c->dec.out : -1, .events = POLLIN }, { .fd = c->dec.pid && c->pend_len ? c->dec.in : -1, .events = POLLOUT } };
        if (poll(p, 5, 500) < 0 && errno != EINTR)
            break;
        if (p[0].revents) {
            drain_wake(c);
            pthread_mutex_lock(&c->lock);
            bool stop = c->quit || c->cmd != cmd;
            pthread_mutex_unlock(&c->lock);
            if (stop)
                return;
        }
        /* the decoder first: its pictures belong to what was read before */
        dec_pump(c, p[3].revents != 0, p[4].revents != 0);
        if (p[1].revents) {
            ssize_t k = recv(c->s.data, buf, sizeof(buf), 0);
            if (k > 0) {
                if (!dv_packets_feed(&c->packets, buf, (size_t)k, on_packet, c)) {
                    snprintf(c->why, sizeof(c->why), tr("the camera sent something that is not understood"));
                    break;
                }
            } else if (!(k < 0 && (errno == EAGAIN || errno == EINTR))) {
                snprintf(c->why, sizeof(c->why), tr("the connection was lost"));
                break;
            }
        }
        if (p[2].revents) {                 /* answers on the first connection: nothing in them is needed */
            ssize_t k = recv(c->s.ctl, buf, sizeof(buf), 0);
            if (k == 0 || (k < 0 && errno != EAGAIN && errno != EINTR)) {
                snprintf(c->why, sizeof(c->why), tr("the connection was lost"));
                break;
            }
        }
        now = now_ms();
        if (now >= next_alive) {
            next_alive = now + c->s.alive_s * 500;
            if (dv_keepalive(&c->s) < 0) {
                snprintf(c->why, sizeof(c->why), tr("the connection was lost"));
                break;
            }
        }
        if (now - counted >= 2000) {
            pthread_mutex_lock(&c->lock);
            c->fps10 = (int)((int64_t)c->got_frames * 10000 / (now - counted));
            c->kbps = (int)((int64_t)c->got_bytes * 8 / (now - counted));
            c->serial++;
            pthread_mutex_unlock(&c->lock);
            c->got_frames = c->got_bytes = 0;
            counted = now;
        }
        if (now - c->last_picture > SILENT_MS) {
            snprintf(c->why, sizeof(c->why), tr("no picture arrives"));
            break;
        }
    }
}

static void *cam_thread(void *ud)
{
    struct cam *c = ud;
    int backoff = 0;
    unsigned refused_at = 0;                /* the command that was refused: the same one is never tried again */
    bool refused = false;
    unsigned last_cmd = 0;
    for (;;) {
        drain_wake(c);
        pthread_mutex_lock(&c->lock);
        bool quit = c->quit;
        int want = c->want;
        unsigned cmd = c->cmd;
        pthread_mutex_unlock(&c->lock);
        if (quit)
            break;
        if (cmd != last_cmd) {
            backoff = 0;
            last_cmd = cmd;
        }
        if (refused && refused_at != cmd)
            refused = false;
        if (want == WANT_NONE || refused) {
            if (!refused)
                tell(c, ST_IDLE, "");
            struct pollfd p = { .fd = c->wake[0], .events = POLLIN };
            poll(&p, 1, -1);
            continue;
        }
        tell(c, ST_CONNECTING, tr("Connecting..."));
        c->why[0] = 0;
        c->cur_stream = want;
        unsigned frames_before = c->frames;  /* (only this thread writes it) */
        int r = dv_login(&c->s, c->host, c->port, c->user, c->pass, c->wake[0], c->why, sizeof(c->why));
        if (r == 0) {
            tell(c, ST_WAITING, tr("Waiting for the picture..."));
            r = dv_start(&c->s, want == WANT_SUB, c->wake[0], c->why, sizeof(c->why));
            if (r == 0)
                watch(c, cmd);
        }
        bool pictured = c->frames != frames_before;
        dec_stop(&c->dec);
        player_stop(c);
        c->mute_failed = false;
        dv_close(&c->s);
        c->demux.len = c->packets.len = 0;
        c->pend_len = 0;
        pthread_mutex_lock(&c->lock);
        quit = c->quit;
        bool changed = c->cmd != cmd;
        pthread_mutex_unlock(&c->lock);
        if (quit)
            break;
        if (changed)
            continue;                       /* what looked like a failure was the window changing its mind */
        if (r > 0) {
            refused = true;
            refused_at = cmd;
            char m[240];
            snprintf(m, sizeof(m), tr("%s. Press R to try again."), c->why);
            tell(c, ST_REFUSED, m);
            continue;
        }
        if (pictured)
            backoff = 0;
        backoff = backoff ? LM_MIN(backoff * 2, 30000) : 2000;
        char m[240];
        snprintf(m, sizeof(m), tr("%s - trying again in %d s"), c->why[0] ? c->why : tr("the connection failed"), backoff / 1000);
        tell(c, ST_RETRY, m);
        struct pollfd p = { .fd = c->wake[0], .events = POLLIN };
        poll(&p, 1, backoff);               /* (a new command wakes it at once) */
    }
    dv_demux_free(&c->demux);
    dv_packets_free(&c->packets);
    free(c->pend);
    return NULL;
}

/* ---- a recording of the card, played as it arrives --------------------------------------------------------------------------- */

#define PLAY_AHEAD_MS 3000                  /* pictures held before reading stops: the camera sends several times faster than real time */
#define PLAY_BYTES (24u << 20)
#define PLAY_SILENT_MS 5000
#define PLAY_STEP_MS 20000                  /* the arrows: a picture can begin only at a key frame, about ten seconds apart */

struct held {
    struct dv_frame f;                      /* (data is a copy of ours) */
    struct held *next;
};

struct playback {
    struct cam cam;                         /* the session, the decoder, the sound and the picture, as for a live one; its lock guards what follows too */
    struct dv_file file;
    long long begin, length_ms;
    /* the window's wishes */
    bool paused;
    long long seek_ms;                      /* -1 = none */
    /* what the thread tells */
    long long pos_ms;
    bool ended, failed;
    /* the thread's own: what has arrived and waits for its time */
    struct held *first, *last;
    unsigned nvideo;                        /* pictures waiting */
    size_t bytes;
    unsigned long long in_frames, in_samples;
    long long key0, key1;                   /* the first and the newest key frame that arrived (the camera's clock) */
    unsigned long long key0_frames, key1_frames;
    bool eof, keyed;                        /* keyed: the first key frame has come */
    unsigned passed;                        /* frames that were left out before it */
    long long gop, a_key;                   /* seconds between the file's key frames and one of their times, 0 = not seen (kept through seeks) */
};

static void held_clear(struct playback *p)
{
    while (p->first) {
        struct held *h = p->first;
        p->first = h->next;
        free((void *)h->f.data);
        free(h);
    }
    p->last = NULL;
    p->nvideo = 0;
    p->bytes = 0;
    p->in_frames = p->in_samples = 0;
    p->key0 = p->key1 = 0;
    p->eof = p->keyed = false;
}

static void play_arrived(void *ud, const struct dv_frame *f)
{
    struct playback *p = ud;
    bool video = f->kind == DV_VIDEO || f->kind == DV_VIDEO_KEY;
    if (!video && f->kind != DV_AUDIO)
        return;
    if (!p->keyed) {
        if (f->kind != DV_VIDEO_KEY) {
            p->passed++;
            return;                 /* a camera begins in the middle with pictures that need earlier ones: nothing of them is waited through */
        }
        p->keyed = true;
    }
    if (f->kind == DV_VIDEO_KEY && dv_seconds(f->time)) {
        long long t = dv_seconds(f->time);
        if (p->key1 && t > p->key1 && t - p->key1 <= 60)
            p->gop = t - p->key1;
        p->a_key = t;
        p->key1 = t;
        p->key1_frames = p->in_frames;
        if (!p->key0) {
            p->key0 = p->key1;
            p->key0_frames = p->key1_frames;
        }
    }
    if (video)
        p->in_frames++;
    else if (f->codec == DV_SOUND_ALAW)
        p->in_samples += f->len;
    struct held *h = malloc(sizeof(*h));
    uint8_t *copy = h ? malloc(f->len ? f->len : 1) : NULL;
    if (!copy) {
        free(h);
        p->cam.broken = true;
        snprintf(p->cam.why, sizeof(p->cam.why), tr("out of memory"));
        return;
    }
    memcpy(copy, f->data, f->len);
    h->f = *f;
    h->f.data = copy;
    h->next = NULL;
    if (p->last)
        p->last->next = h;
    else
        p->first = h;
    p->last = h;
    p->nvideo += video;
    p->bytes += f->len;
}

static void play_packet(void *ud, int msg, const uint8_t *body, size_t len)
{
    struct playback *p = ud;
    if ((msg != DV_MSG_REPLAY && msg != DV_MSG_PLAY) || p->eof)
        return;
    if (!len) {
        p->eof = true;
        return;
    }
    if (!dv_demux_feed(&p->cam.demux, body, len, play_arrived, p)) {
        p->cam.broken = true;
        snprintf(p->cam.why, sizeof(p->cam.why), tr("out of memory"));
    }
}

/* How long one picture lasts, in milliseconds; 0 = not known yet. The pictures carry no times and the rate the stream claims need not be kept: it is
 * counted from the sound that came with them, without sound from the clocks of the key frames. */
static double frame_ms(const struct playback *p)
{
    double ms = 0;
    if (p->in_samples >= 8000 && p->in_frames)
        ms = (double)p->in_samples / 8.0 / (double)p->in_frames;
    else if (!p->in_samples && p->key1 - p->key0 >= 2 && p->key1_frames > p->key0_frames)
        ms = (double)(p->key1 - p->key0) * 1000.0 / (double)(p->key1_frames - p->key0_frames);
    else if (p->eof || p->bytes > PLAY_BYTES / 2)
        ms = 100;
    return ms > 0 ? LM_CLAMP(ms, 10.0, 1000.0) : 0;
}

static void play_told(struct playback *p, long long pos, bool ended)
{
    pthread_mutex_lock(&p->cam.lock);
    if (p->seek_ms < 0 && (p->pos_ms / 200 != pos / 200 || p->ended != ended)) {
        p->pos_ms = pos;
        p->ended = ended;
        p->cam.serial++;
    }
    pthread_mutex_unlock(&p->cam.lock);
}

/* Plays what the camera sends until the window wants something else (true) or the connection fails (false). *at = where it is, in the file. */
static bool play_stream(struct playback *p, long long *at)
{
    struct cam *c = &p->cam;
    int64_t now = now_ms(), last_data = now, next_alive = now + c->s.alive_s * 500;
    double due = (double)now, pos = (double)*at;
    unsigned before = c->frames, fed_first = 0;
    c->need_key = true;
    c->broken = false;
    c->dec_failures = 0;
    fcntl(c->s.data, F_SETFL, O_NONBLOCK);
    fcntl(c->s.ctl, F_SETFL, O_NONBLOCK);
    static __thread uint8_t buf[65536];
    while (!c->broken) {
        pthread_mutex_lock(&c->lock);
        bool go = c->quit || p->seek_ms >= 0, paused = p->paused;
        pthread_mutex_unlock(&c->lock);
        if (go)
            return true;
        double ms = frame_ms(p);
        now = now_ms();
        /* what is due goes to the decoder and to the sound; while paused only as far as the first picture */
        while (p->first && ms > 0 && c->pend_len < (4u << 20)) {
            struct held *h = p->first;
            bool video = h->f.kind != DV_AUDIO;
            bool first = paused && c->frames == before && fed_first < 30;
            if (paused && !first)
                break;
            if (video && !first && (double)now < due)
                break;
            if (video) {
                if (h->f.kind == DV_VIDEO_KEY && dv_seconds(h->f.time))
                    pos = (double)(dv_seconds(h->f.time) - p->begin) * 1000.0;
                else
                    pos += ms;
                pos = LM_CLAMP(pos, 0.0, (double)p->length_ms);
                due = LM_MAX(due + ms, (double)now - 200.0);
                fed_first += c->frames == before;
                p->nvideo--;
            }
            if (video || !paused)
                on_frame(c, &h->f);
            p->first = h->next;
            if (!p->first)
                p->last = NULL;
            p->bytes -= h->f.len;
            free((void *)h->f.data);
            free(h);
        }
        if (paused || !p->first)
            due = LM_MAX(due, (double)now);     /* (what was waited for is not run after) */
        bool ended = p->eof && !p->first;
        if (ended)
            pos = (double)p->length_ms;
        *at = (long long)pos;
        play_told(p, *at, ended);
        bool want = !p->eof && p->bytes < PLAY_BYTES && (ms <= 0 || p->nvideo * ms < PLAY_AHEAD_MS);
        struct pollfd pf[5] = { { .fd = c->wake[0], .events = POLLIN }, { .fd = want ? c->s.data : -1, .events = POLLIN }, { .fd = c->s.ctl, .events = POLLIN },
                                { .fd = c->dec.pid ? c->dec.out : -1, .events = POLLIN }, { .fd = c->dec.pid && c->pend_len ? c->dec.in : -1, .events = POLLOUT } };
        int timeout = 50;
        if (!paused && p->first && ms > 0)
            timeout = (int)LM_CLAMP(due - (double)now, 0.0, 50.0);
        if (poll(pf, 5, timeout) < 0 && errno != EINTR)
            break;
        if (pf[0].revents)
            drain_wake(c);
        dec_pump(c, pf[3].revents != 0, pf[4].revents != 0);
        now = now_ms();
        if (pf[1].revents) {
            ssize_t k = recv(c->s.data, buf, sizeof(buf), 0);
            if (k > 0) {
                last_data = now;
                if (!dv_packets_feed(&c->packets, buf, (size_t)k, play_packet, p)) {
                    snprintf(c->why, sizeof(c->why), tr("the camera sent something that is not understood"));
                    return false;
                }
            } else if (!(k < 0 && (errno == EAGAIN || errno == EINTR))) {
                snprintf(c->why, sizeof(c->why), tr("the connection was lost"));
                if (p->key1 && p->key1 - p->begin >= p->length_ms / 1000 - 12)
                    p->eof = true;              /* (it closed at the file's end) */
                else
                    return false;
            }
        }
        if (!want)
            last_data = now;
        if (want && now - last_data > PLAY_SILENT_MS) {
            if (p->key1 && p->key1 - p->begin >= p->length_ms / 1000 - 12) {
                p->eof = true;                  /* nothing more comes: that was the file */
            } else {
                snprintf(c->why, sizeof(c->why), tr("the camera stopped sending"));
                return false;
            }
        }
        if (pf[2].revents) {
            ssize_t k = recv(c->s.ctl, buf, sizeof(buf), 0);
            if (k == 0 || (k < 0 && errno != EAGAIN && errno != EINTR)) {
                snprintf(c->why, sizeof(c->why), tr("the connection was lost"));
                return false;
            }
        }
        if (now >= next_alive) {
            next_alive = now + c->s.alive_s * 500;
            if (dv_keepalive(&c->s) < 0) {
                snprintf(c->why, sizeof(c->why), tr("the connection was lost"));
                return false;
            }
        }
    }
    return false;
}

static void *play_thread(void *ud)
{
    struct playback *p = ud;
    struct cam *c = &p->cam;
    long long at = 0;
    int failures = 0;
    for (;;) {
        drain_wake(c);
        pthread_mutex_lock(&c->lock);
        bool quit = c->quit;
        if (p->seek_ms >= 0) {
            at = p->seek_ms;
            p->seek_ms = -1;
            p->pos_ms = at;
            p->ended = p->failed = false;
            c->serial++;
            failures = 0;
        }
        bool failed = p->failed;
        pthread_mutex_unlock(&c->lock);
        if (quit)
            break;
        if (failed) {                           /* nothing more is tried until the window asks for another place */
            struct pollfd pf = { .fd = c->wake[0], .events = POLLIN };
            poll(&pf, 1, -1);
            continue;
        }
        held_clear(p);
        c->demux.len = c->packets.len = 0;
        dec_stop(&c->dec);
        c->pend_len = 0;
        c->why[0] = 0;
        bool reused = c->s.ctl >= 0;
        int r = reused ? 0 : dv_login(&c->s, c->host, c->port, c->user, c->pass, c->wake[0], c->why, sizeof(c->why));
        struct dv_file from = p->file;          /* the file, from the place that is wanted */
        if (at > 0) {
            long long want = p->begin + at / 1000;
            if (p->gop > 0) {                   /* just before the key frame at or before it: little is sent in vain, and it comes quickly */
                long long off = (want - p->a_key) % p->gop;
                long long key = want - (off < 0 ? off + p->gop : off);
                want = LM_MAX(key - 1, p->begin);
            }
            time_t when = (time_t)want;
            struct tm t;
            gmtime_r(&when, &t);
            strftime(from.begin, sizeof(from.begin), "%Y-%m-%d %H:%M:%S", &t);
        }
        if (r == 0)
            r = dv_replay_start(&c->s, &from, c->wake[0], c->why, sizeof(c->why));
        long long began = at;
        bool changed = false;
        if (r == 0) {
            changed = play_stream(p, &at);
            pthread_mutex_lock(&c->lock);
            bool leaving = c->quit;             /* (then closing the connection is enough) */
            pthread_mutex_unlock(&c->lock);
            if (changed && !leaving)
                dv_replay_stop(&c->s, &from, -1);
        } else if (reused) {
            dv_close(&c->s);                    /* the old session is of no use any more: a new one, at once */
            continue;
        }
        pthread_mutex_lock(&c->lock);
        changed |= c->quit || p->seek_ms >= 0;  /* (what looked like a failure was the window changing its mind) */
        pthread_mutex_unlock(&c->lock);
        if (changed && r == 0)
            continue;
        dv_close(&c->s);
        player_stop(c);
        if (changed)
            continue;
        failures = at > began + 5000 ? 1 : failures + 1;
        if (r > 0 || failures > 3) {            /* a refused login is never tried again by itself */
            pthread_mutex_lock(&c->lock);
            p->failed = true;
            pthread_mutex_unlock(&c->lock);
            tell(c, r > 0 ? ST_REFUSED : ST_RETRY, c->why[0] ? c->why : tr("the connection failed"));
            continue;
        }
        struct pollfd pf = { .fd = c->wake[0], .events = POLLIN };
        poll(&pf, 1, 1000 * failures);
    }
    held_clear(p);
    dec_stop(&c->dec);
    player_stop(c);
    dv_close(&c->s);
    dv_demux_free(&c->demux);
    dv_packets_free(&c->packets);
    free(c->pend);
    return NULL;
}

static void playback_free(struct playback *p)
{
    if (!p)
        return;
    pthread_mutex_lock(&p->cam.lock);
    p->cam.quit = true;
    pthread_mutex_unlock(&p->cam.lock);
    if (write(p->cam.wake[1], "x", 1) < 0) {}
    pthread_join(p->cam.thread, NULL);
    close(p->cam.wake[0]);
    close(p->cam.wake[1]);
    pthread_mutex_destroy(&p->cam.lock);
    free(p->cam.px);
    free(p);
}

static struct playback *playback_start(const struct cam *from, const struct dv_file *f, bool sound)
{
    struct playback *p = calloc(1, sizeof(*p));
    if (!p)
        return NULL;
    struct cam *c = &p->cam;
    memcpy(c->name, from->name, sizeof(c->name));
    memcpy(c->host, from->host, sizeof(c->host));
    memcpy(c->user, from->user, sizeof(c->user));
    memcpy(c->pass, from->pass, sizeof(c->pass));
    c->port = from->port;
    c->cur_stream = WANT_MAIN;
    c->listen = sound;
    p->file = *f;
    p->begin = dv_seconds_text(f->begin);
    long long len = dv_seconds_text(f->end) - p->begin;
    p->length_ms = LM_CLAMP(len, 1LL, 86400LL) * 1000;
    p->seek_ms = -1;
    dv_init(&c->s);
    pthread_mutex_init(&c->lock, NULL);
    if (pipe2(c->wake, O_CLOEXEC | O_NONBLOCK) < 0) {
        free(p);
        return NULL;
    }
    if (pthread_create(&c->thread, NULL, play_thread, p) != 0) {
        close(c->wake[0]);
        close(c->wake[1]);
        free(p);
        return NULL;
    }
    return p;
}

static void poke(struct cam *c)
{
    if (write(c->wake[1], "x", 1) < 0) {}
}

static bool cam_run(struct cam *c)
{
    c->running = pthread_create(&c->thread, NULL, cam_thread, c) == 0;
    return c->running;
}

/* The end of a camera: it stops moving, its recording is finished, its connections are closed. */
static void cam_free(struct cam *c)
{
    if (!c)
        return;
    pthread_mutex_lock(&c->lock);
    c->quit = true;
    pthread_mutex_unlock(&c->lock);
    poke(c);
    cctv_ctl_free(c->ctl);
    cctv_job_free(c->snap);
    cctv_job_free(c->rec);
    if (c->running)
        pthread_join(c->thread, NULL);
    close(c->wake[0]);
    close(c->wake[1]);
    pthread_mutex_destroy(&c->lock);
    free(c->px);
    for (int k = 0; k < CCTV_POSITIONS; k++) {
        free(c->pos[k].px);
        free(c->pos_new[k].px);
    }
    free(c);
}

/* What each camera is to show now. */
static void set_wants(struct app *a)
{
    for (int i = 0; i < a->n; i++) {
        struct cam *c = a->cam[i];
        int want = a->arch >= 0 ? WANT_NONE : a->single < 0 ? WANT_SUB : a->single == i ? WANT_MAIN : WANT_NONE;
        pthread_mutex_lock(&c->lock);
        c->listen = a->sound && a->single == i;
        bool changed = c->want != want;
        if (changed) {
            c->want = want;
            if (c->state != ST_REFUSED)     /* a refused login stays refused until R */
                c->cmd++;
        }
        pthread_mutex_unlock(&c->lock);
        if (changed)
            poke(c);
    }
    if (a->play) {
        pthread_mutex_lock(&a->play->cam.lock);
        a->play->cam.listen = a->sound;
        pthread_mutex_unlock(&a->play->cam.lock);
    }
}

static void reconnect(struct app *a, int i)
{
    struct cam *c = a->cam[i];
    pthread_mutex_lock(&c->lock);
    c->cmd++;
    if (c->state == ST_REFUSED)
        c->state = ST_CONNECTING;
    pthread_mutex_unlock(&c->lock);
    poke(c);
}

/* ---- the window ----------------------------------------------------------------------------------------------------------- */

/* ---- pictures, recordings, the folder ---- */

static void centred(struct wlwin *w, struct lm_rect r, const char *text, uint32_t color);
static void position_taken(struct app *a, int cam, int n);
struct pos_layout {
    struct lm_rect all, shut, tile[CCTV_POSITIONS], set[CCTV_POSITIONS];
};

static bool pos_layout(struct app *a, struct pos_layout *L);
static void chip(struct wlwin *w, int x, int y, const char *text, int max_w, uint32_t dot);

static void note(struct app *a, const char *text)
{
    snprintf(a->note, sizeof(a->note), "%s", text);
    a->note_until = now_ms() + 6000;
    a->win.redraw = true;
}

static struct cctv_job *start_job(struct app *a, struct cam *c, int kind)
{
    struct cctv_target t = { .name = c->name, .host = c->host, .port = c->port, .user = c->user, .password = c->pass };
    return cctv_job_start(&t, kind, a->dir, g_ffmpeg);
}

static bool is_live(struct cam *c)
{
    pthread_mutex_lock(&c->lock);
    bool live = c->state == ST_LIVE;
    pthread_mutex_unlock(&c->lock);
    return live;
}

/* S: a picture of the camera shown alone, else of every one that shows a picture. (Only those: their login is known to be good.) */
static void snapshot(struct app *a)
{
    int n = 0;
    for (int i = 0; i < a->n; i++) {
        struct cam *c = a->cam[i];
        if ((a->single >= 0 && a->single != i) || !is_live(c))
            continue;
        if (!c->snap)
            c->snap = start_job(a, c, CCTV_SNAPSHOT);
        n += c->snap != NULL;
    }
    note(a, n ? tr("Taking the picture...") : tr("No camera shows a picture"));
}

/* V: stop the recordings of what is shown; when there are none, start them. */
static void toggle_record(struct app *a)
{
    int stopped = 0, started = 0;
    for (int i = 0; i < a->n; i++)
        if ((a->single < 0 || a->single == i) && a->cam[i]->rec) {
            cctv_job_stop(a->cam[i]->rec);
            stopped++;
        }
    if (stopped) {
        note(a, tr("Finishing the recording..."));
        return;
    }
    for (int i = 0; i < a->n; i++) {
        struct cam *c = a->cam[i];
        if ((a->single >= 0 && a->single != i) || !is_live(c))
            continue;
        c->rec = start_job(a, c, CCTV_RECORD);
        c->rec_secs = -1;
        started += c->rec != NULL;
    }
    note(a, started ? tr("Starting to record...") : tr("No camera shows a picture"));
}

static void share_poll(struct app *a);

/* What the jobs have to say; the ones that are over are put away. */
static void collect_jobs(struct app *a)
{
    share_poll(a);
    for (int i = 0; i < a->n; i++) {
        struct cam *c = a->cam[i];
        for (int k = 0; k < 2; k++) {
            struct cctv_job **j = k ? &c->rec : &c->snap;
            if (!*j)
                continue;
            struct cctv_status st;
            cctv_job_status(*j, &st);
            if (k) {
                int secs = st.state == CCTV_RECORDING ? (int)((now_ms() - st.since_ms) / 1000) : -1;
                if (secs != c->rec_secs || st.serial != c->rec_seen) {
                    c->rec_secs = secs;
                    c->rec_seen = st.serial;
                    a->win.redraw = true;
                }
            }
            if (st.state != CCTV_DONE && st.state != CCTV_FAILED)
                continue;
            char text[600];
            const char *base = strrchr(st.file, '/');
            if (st.state == CCTV_FAILED)
                snprintf(text, sizeof(text), "%s: %s", c->name, st.msg);
            else if (base) {
                snprintf(text, sizeof(text), tr("Saved %s in %s"), base + 1, a->dir);
                size_t fl = strlen(st.file);
                if (k && fl > 4 && !strcmp(st.file + fl - 4, ".mp4"))
                    snprintf(a->last_clip, sizeof(a->last_clip), "%s", st.file);
            }
            else
                snprintf(text, sizeof(text), tr("%s: nothing was recorded"), c->name);
            cctv_job_free(*j);
            *j = NULL;
            note(a, text);
        }
    }
}

/* Starts a program of ours (or the one $env names; "none" = nothing) with one argument; nobody has to wait for it. */
static bool spawn_beside(const char *env, const char *name, const char *arg)
{
    const char *own = env ? getenv(env) : NULL;
    if (own && !strcmp(own, "none"))
        return false;
    char prog[PATH_MAX + 32];
    if (own && *own) {
        snprintf(prog, sizeof(prog), "%s", own);
    } else {
        ssize_t n = readlink("/proc/self/exe", prog, PATH_MAX - 1);
        char *slash = n > 0 ? (prog[n] = 0, strrchr(prog, '/')) : NULL;
        strcpy(slash ? slash + 1 : prog, name);
    }
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) {
            setsid();
            execlp(prog, prog, arg, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
    return pid > 0;
}

/* The newest clip of the folder that is not a copy for sharing already ("" when there is none). */
static void newest_clip(const struct app *a, char *out, size_t sz)
{
    out[0] = 0;
    DIR *d = opendir(a->dir);
    if (!d)
        return;
    time_t best = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        size_t n = strlen(e->d_name);
        char path[PATH_MAX];
        struct stat st;
        if (n < 5 || e->d_name[0] == '.' || strcmp(e->d_name + n - 4, ".mp4") || strstr(e->d_name, "-share"))
            continue;
        if (snprintf(path, sizeof(path), "%s/%s", a->dir, e->d_name) >= (int)sizeof(path) || stat(path, &st) != 0 || !S_ISREG(st.st_mode))
            continue;
        if (!out[0] || st.st_mtime > best) {
            best = st.st_mtime;
            snprintf(out, sz, "%s", path);
        }
    }
    closedir(d);
}

/* H: a copy of the last clip that Facebook & co accept (H.264, 30 pictures a second, AAC 48 kHz: `mellagui-view --share`, see ffpipe_share) in a child
 * that takes about as long as the clip; collect_jobs says when it is ready. */
static void share_clip(struct app *a)
{
    if (a->share_pid > 0) {
        note(a, tr("Still making the copy for sharing..."));
        return;
    }
    for (int i = 0; i < a->n; i++)
        if (a->cam[i]->rec) {
            note(a, tr("Stop the recording first (V), then share it"));
            return;
        }
    if (!ffpipe_available()) {
        note(a, tr("Share needs ffmpeg with libx264"));
        return;
    }
    char src[PATH_MAX];
    if (a->last_clip[0] && access(a->last_clip, R_OK) == 0)
        snprintf(src, sizeof(src), "%s", a->last_clip);
    else
        newest_clip(a, src, sizeof(src));
    if (!src[0]) {
        note(a, tr("No clip to share yet: record one (V)"));
        return;
    }
    if (!ffpipe_share_name(src, a->share_out, sizeof(a->share_out))) {
        note(a, tr("No name for the copy"));
        return;
    }
    const char *own = getenv("MELLAGUI_CCTV_SHARE");                    /* tests: another program, "none" = nothing */
    if (own && !strcmp(own, "none"))
        return;
    char prog[PATH_MAX + 32];
    if (own && *own) {
        snprintf(prog, sizeof(prog), "%s", own);
    } else {
        ssize_t n = readlink("/proc/self/exe", prog, PATH_MAX - 1);
        char *slash = n > 0 ? (prog[n] = 0, strrchr(prog, '/')) : NULL;
        strcpy(slash ? slash + 1 : prog, "mellagui-view");
    }
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) {
            dup2(nul, 0);
            dup2(nul, 1);
            dup2(nul, 2);
        }
        execl(prog, prog, "--share", src, a->share_out, (char *)NULL);
        _exit(127);
    }
    if (pid < 0) {
        note(a, tr("Cannot start the converter"));
        return;
    }
    a->share_pid = pid;
    const char *base = strrchr(src, '/');
    char text[600];
    snprintf(text, sizeof(text), tr("Making a copy of %s for sharing (H.264)..."), base ? base + 1 : src);
    note(a, text);
}

/* The copy is ready (or not): said once. */
static void share_poll(struct app *a)
{
    int st = 0;
    if (a->share_pid <= 0 || waitpid(a->share_pid, &st, WNOHANG) != a->share_pid)
        return;
    a->share_pid = 0;
    const char *base = strrchr(a->share_out, '/');
    char text[600];
    if (WIFEXITED(st) && WEXITSTATUS(st) == 0)
        snprintf(text, sizeof(text), tr("Ready to share: %.200s in %.200s"), base ? base + 1 : a->share_out, a->dir);
    else
        snprintf(text, sizeof(text), tr("The copy for sharing could not be made"));
    note(a, text);
}

/* O: the folder in the file manager. */
static void open_folder(struct app *a)
{
    if (mkdir(a->dir, 0700) < 0 && errno != EEXIST) {
        note(a, tr("The folder cannot be made"));
        return;
    }
    spawn_beside("MELLAGUI_CCTV_FILES", "mellagui-files", a->dir);
}

static void toggle_sound(struct app *a)
{
    if (a->single < 0) {
        note(a, tr("Show one camera alone to hear it"));
        return;
    }
    a->sound = !a->sound;
    set_wants(a);
    note(a, a->sound ? tr("Sound on") : tr("Sound off"));
}

/* ---- steering ---- */

static const char *const DIRECTION[4] = { "DirectionUp", "DirectionDown", "DirectionLeft", "DirectionRight" };
enum { MENU_NONE, MENU_CAM, MENU_FIELD, MENU_ASOUND, MENU_ASCENE, MENU_AAFTER };
enum { PG_PICTURE, PG_DETECTION, PG_ALARMS, PG_ARRIVALS, PG_PEOPLE, PG_CAMERA, PG_N };     /* the pages of the settings */
#define DO_EDIT 500
#define DO_REMOVE 501
#define DO_ADD 502
#define DO_NOTIFY 400
#define DO_RECORD 401
#define DO_ASOUND 402                       /* "Sound on the camera: ..." opens the list of sounds, and so on */
#define DO_ASCENE 403
#define DO_AAFTER 404
#define DO_NIGHTLAMP 405
#define DO_HOME 406
#define DO_PICK 600                         /* in such a list: DO_PICK = none, DO_PICK + 1 + i = entry i */
#define DO_PICK_PAGE 700                    /* DO_PICK_PAGE + p = page p of a list that does not fit one menu (the sounds) */
#define PICK_MAX 10
static const struct { const char *mode, *text; } LAMP[] = { { "Close", N_("Off") }, { "KeepOpen", N_("Always on") }, { "Auto", N_("Automatic") } };

/* The steering of a camera, made when it is first wanted. Only for one that shows a picture: its login is known to be good. */
static struct cctv_ctl *steer(struct app *a, int i)
{
    struct cam *c = a->cam[i];
    if (!c->ctl && is_live(c)) {
        struct cctv_target t = { .name = c->name, .host = c->host, .port = c->port, .user = c->user, .password = c->pass };
        c->ctl = cctv_ctl_start(&t);
    }
    return c->ctl;
}

static void move_stop(struct app *a)
{
    if (a->moving < 0)
        return;
    cctv_ctl_move(a->cam[a->moving]->ctl, NULL);
    a->moving = -1;
    a->move_key = 0;
    a->win.redraw = true;
}

static void patrol_end(struct app *a, int cam);

static void move_start(struct app *a, int dir, uint32_t key)
{
    if (a->single < 0 || (a->moving == a->single && a->move_dir == dir))
        return;
    struct cctv_ctl *ctl = steer(a, a->single);
    if (!ctl)
        return;
    patrol_end(a, a->single);
    cctv_ctl_move(ctl, DIRECTION[dir]);     /* (the one before is stopped by it) */
    a->moving = a->single;
    a->move_dir = dir;
    a->move_key = key;
    a->win.redraw = true;
}

/* ---- alarms ---- */

static void watcher_start(const struct app *a)
{
    if (getenv("MELLAGUI_CCTV_NO_WATCH"))
        return;
    bool any = false;
    for (int i = 0; i < a->n; i++)
        any |= cctv_wanted(&a->want[i]);
    if (!any)
        return;
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) {
            setsid();
            int nul = open("/dev/null", O_RDWR);
            dup2(nul, 0);
            dup2(nul, 1);
            execl("/proc/self/exe", "mellagui-cctv", "--config", a->conf, "--watch", (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
}

/* ---- the positions: a strip of four pictures over the camera shown alone -------------------------------------------------------- */

#define THUMB_W 192                         /* the kept picture is at most this big */
#define THUMB_H 144
#define POS_GAP 8
#define POS_HEAD 26
#define POS_BTN 24
#define POS_ASK_MS 4000

/* The file of a position's picture: beside the list of cameras. */
static void position_file(const struct app *a, const char *camera, int n, char *out, size_t cap)
{
    const char *slash = strrchr(a->conf, '/');
    char name[48];
    snprintf(name, sizeof(name), "%s", camera);
    for (char *p = name; *p; p++)
        if (*p == '/' || (unsigned char)*p < 0x20 || (p == name && *p == '.'))
            *p = '_';
    snprintf(out, cap, "%.*scctv-positions/%s-%d.ppm", slash ? (int)(slash - a->conf + 1) : 0, a->conf, name, n);
}

static void position_path(const struct app *a, int cam, int n, char *out, size_t cap) { position_file(a, a->cam[cam]->name, n, out, cap); }

/* The pictures follow a camera that is renamed (to = NULL: it was taken out, they go too). */
static void positions_renamed(const struct app *a, const char *from, const char *to)
{
    for (int n = 1; n <= CCTV_POSITIONS; n++) {
        char old[PATH_MAX + 80], new[PATH_MAX + 80];
        position_file(a, from, n, old, sizeof(old));
        if (!to) {
            unlink(old);
        } else {
            position_file(a, to, n, new, sizeof(new));
            if (strcmp(old, new) && rename(old, new) < 0) {}       /* (most positions have no picture) */
        }
    }
}

static void position_load(struct app *a, int cam)
{
    struct cam *c = a->cam[cam];
    if (c->pos_loaded)
        return;
    c->pos_loaded = true;
    for (int n = 1; n <= CCTV_POSITIONS; n++) {
        char path[PATH_MAX + 80];
        position_path(a, cam, n, path, sizeof(path));
        FILE *f = fopen(path, "rb");
        int w = 0, h = 0, max = 0;
        if (f && fscanf(f, "P6 %d %d %d", &w, &h, &max) == 3 && fgetc(f) != EOF && max == 255 && w > 0 && h > 0 && w <= THUMB_W && h <= THUMB_H) {
            uint32_t *px = malloc((size_t)w * (size_t)h * 4);
            int i = 0;
            for (uint8_t rgb[3]; px && i < w * h && fread(rgb, 1, 3, f) == 3; i++)
                px[i] = 0xff000000u | (uint32_t)rgb[0] << 16 | (uint32_t)rgb[1] << 8 | rgb[2];
            if (px && i == w * h)
                c->pos[n - 1] = (struct thumb){ px, w, h };
            else
                free(px);
        }
        if (f)
            fclose(f);
    }
}

/* The picture as it is now, made small (each pixel the middle of the ones it stands for). */
static struct thumb position_picture(struct cam *c)
{
    struct thumb t = { 0 };
    pthread_mutex_lock(&c->lock);
    if (c->px && c->w > 0 && c->h > 0) {
        double k = LM_MIN(1.0, LM_MIN((double)THUMB_W / c->w, (double)THUMB_H / c->h));
        int w = LM_MAX((int)(c->w * k), 1), h = LM_MAX((int)(c->h * k), 1);
        t.px = malloc((size_t)w * (size_t)h * 4);
        for (int y = 0; t.px && y < h; y++)
            for (int x = 0; x < w; x++) {
                int x0 = x * c->w / w, x1 = LM_MAX((x + 1) * c->w / w, x0 + 1), y0 = y * c->h / h, y1 = LM_MAX((y + 1) * c->h / h, y0 + 1);
                unsigned r = 0, g = 0, b = 0, n = 0;
                for (int v = y0; v < y1; v++)
                    for (int u = x0; u < x1; u++, n++) {
                        uint32_t p = c->px[v * c->w + u];
                        r += p >> 16 & 255;
                        g += p >> 8 & 255;
                        b += p & 255;
                    }
                t.px[y * w + x] = 0xff000000u | (r / n) << 16 | (g / n) << 8 | b / n;
            }
        if (t.px) {
            t.w = w;
            t.h = h;
        }
    }
    pthread_mutex_unlock(&c->lock);
    return t;
}

/* The camera has taken position n: its new picture is shown and kept (a picture of a home: for the owner's eyes only). */
static void position_taken(struct app *a, int cam, int n)
{
    struct cam *c = a->cam[cam];
    struct thumb t = c->pos_new[n - 1];
    if (!t.px)
        return;
    c->pos_new[n - 1] = (struct thumb){ 0 };
    free(c->pos[n - 1].px);
    c->pos[n - 1] = t;
    char path[PATH_MAX + 80], tmp[PATH_MAX + 100];
    position_path(a, cam, n, path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s", path);
    char *slash = strrchr(tmp, '/');
    if (slash) {
        *slash = 0;
        mkdir(tmp, 0700);
    }
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    unlink(tmp);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    FILE *f = fd >= 0 ? fdopen(fd, "wb") : NULL;
    if (!f) {
        if (fd >= 0)
            close(fd);
        return;
    }
    fprintf(f, "P6\n%d %d\n255\n", t.w, t.h);
    for (int i = 0; i < t.w * t.h; i++) {
        uint8_t rgb[3] = { (uint8_t)(t.px[i] >> 16), (uint8_t)(t.px[i] >> 8), (uint8_t)t.px[i] };
        fwrite(rgb, 1, 3, f);
    }
    if (fclose(f) != 0 || rename(tmp, path) < 0)
        unlink(tmp);
}

static bool pos_layout(struct app *a, struct pos_layout *L)
{
    if (!a->pos_open || a->single < 0 || a->arch >= 0)
        return false;
    struct lm_rect r = a->cam[a->single]->tile;
    int tw = LM_MIN((r.w - 16 - (CCTV_POSITIONS + 1) * POS_GAP) / CCTV_POSITIONS, 150);
    if (tw < 48)
        return false;
    int th = tw * 3 / 4, w = CCTV_POSITIONS * tw + (CCTV_POSITIONS + 1) * POS_GAP, h = POS_HEAD + th + 6 + POS_BTN + POS_GAP;
    L->all = (struct lm_rect){ r.x + (r.w - w) / 2, r.y + r.h - h - 8, w, h };
    L->shut = (struct lm_rect){ L->all.x + w - 26, L->all.y + 3, 20, 20 };
    for (int i = 0; i < CCTV_POSITIONS; i++) {
        int x = L->all.x + POS_GAP + i * (tw + POS_GAP);
        L->tile[i] = (struct lm_rect){ x, L->all.y + POS_HEAD, tw, th };
        L->set[i] = (struct lm_rect){ x, L->all.y + POS_HEAD + th + 6, tw, POS_BTN };
    }
    return true;
}

static void talk_close(struct app *a);

static void setup_close(struct app *a)
{
    if (a->setup_open) {
        a->setup_open = false;
        a->restart_ask_until = 0;
        a->win.redraw = true;
    }
}

static void positions_close(struct app *a)
{
    setup_close(a);
    talk_close(a);
    a->pos_open = false;
    a->pos_ask = -1;
    a->win.redraw = true;
}

/* P: the panel of the camera shown alone. */
static void positions_toggle(struct app *a)
{
    if (a->pos_open) {
        positions_close(a);
        return;
    }
    if (a->single < 0) {
        note(a, tr("Show one camera alone to move it"));
        return;
    }
    if (!steer(a, a->single))
        return;
    talk_close(a);
    setup_close(a);
    position_load(a, a->single);
    a->pos_open = true;
    a->pos_ask = -1;
    a->note[0] = 0;
    a->win.redraw = true;
}

/* A hand on the camera ends its patrol. */
static void patrol_end(struct app *a, int cam)
{
    if (cam >= 0 && a->cam[cam]->patrol_s) {
        a->cam[cam]->patrol_s = 0;
        note(a, tr("The patrol is switched off"));
    }
}

static void position_go(struct app *a, int i)
{
    patrol_end(a, a->single);
    struct cctv_ctl *ctl = steer(a, a->single);
    if (!ctl)
        return;
    move_stop(a);
    a->pos_ask = -1;
    cctv_ctl_position(ctl, i + 1, false);
    a->win.redraw = true;
}

/* The view as it is becomes position i + 1; one that has a picture is asked about first. */
static void position_set(struct app *a, int i)
{
    patrol_end(a, a->single);
    struct cctv_ctl *ctl = steer(a, a->single);
    if (!ctl)
        return;
    struct cam *c = a->cam[a->single];
    move_stop(a);
    if (c->pos[i].px && a->pos_ask != i) {
        a->pos_ask = i;
        a->pos_ask_until = now_ms() + POS_ASK_MS;
        a->win.redraw = true;
        return;
    }
    a->pos_ask = -1;
    free(c->pos_new[i].px);
    c->pos_new[i] = position_picture(c);
    cctv_ctl_position(ctl, i + 1, true);
    a->win.redraw = true;
}

static bool in_rect(struct lm_rect r, double x, double y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

/* 0 = not on the panel; 1 + i = picture i; 101 + i = its button; -1 = the close mark; -2 = elsewhere on the panel. */
static int positions_at(struct app *a, double x, double y)
{
    struct pos_layout L;
    if (!pos_layout(a, &L) || !in_rect(L.all, x, y))
        return 0;
    if (in_rect(L.shut, x, y))
        return -1;
    for (int i = 0; i < CCTV_POSITIONS; i++) {
        if (in_rect(L.tile[i], x, y))
            return 1 + i;
        if (in_rect(L.set[i], x, y))
            return 101 + i;
    }
    return -2;
}

static void paint_positions(struct app *a)
{
    struct wlwin *w = &a->win;
    struct pos_layout L;
    if (!pos_layout(a, &L))
        return;
    struct cam *c = a->cam[a->single];
    int over = positions_at(a, a->px, a->py);
    wlwin_round_fill(w, L.all.x, L.all.y, L.all.w, L.all.h, 10, 0x101418);
    wlwin_text(w, L.all.x + POS_GAP + 2, L.all.y + 5, tr("Positions - click a picture to go there"), 1, 0xf0f2f5, L.all.w - 44);
    wlwin_text(w, L.shut.x + 6, L.shut.y + 2, "x", 1, over == -1 ? 0xffffff : 0x9aa0a8, 0);
    for (int i = 0; i < CCTV_POSITIONS; i++) {
        struct lm_rect t = L.tile[i], b = L.set[i];
        bool hot = over == 1 + i;
        wlwin_fill(w, t.x - 2, t.y - 2, t.w + 4, t.h + 4, hot ? lm_theme.accent : 0x2a3038);
        wlwin_fill(w, t.x, t.y, t.w, t.h, 0x0a0c0f);
        if (c->pos[i].px) {
            int pw = t.w, ph = LM_MAX(1, c->pos[i].h * pw / c->pos[i].w);
            if (ph > t.h) {
                ph = t.h;
                pw = LM_MAX(1, c->pos[i].w * ph / c->pos[i].h);
            }
            wlwin_blit(w, t.x + (t.w - pw) / 2, t.y + (t.h - ph) / 2, pw, ph, c->pos[i].px, c->pos[i].w, c->pos[i].h, c->pos[i].w);
        } else {
            centred(w, t, tr("no picture"), 0x6c737c);
        }
        char num[4];
        snprintf(num, sizeof(num), "%d", i + 1);
        wlwin_round_fill(w, t.x + 4, t.y + 4, 20, 20, 10, lm_theme.accent);
        wlwin_text(w, t.x + 10, t.y + 6, num, 1, 0xffffff, 0);
        bool ask = a->pos_ask == i;
        const char *label = ask ? tr("Replace?") : tr("Set here");
        wlwin_drop(w, b.x, b.y, b.w, b.h, lm_button_radius(b.h / 2),
                   ask ? lm_theme.btn_red : over == 101 + i ? lm_theme.btn_green : lm_theme.btn_slate);
        int lw = wlcard_text_w(label);
        wlwin_text(w, b.x + LM_MAX((b.w - lw) / 2, 2), b.y + (b.h - LM_FONT_H) / 2 - 1, label, 1, lm_theme.on_colour, b.w - 4);
    }
}

/* ---- zooming into the picture of the camera shown alone (the window's own: the camera and what is saved are not touched) ---- */

#define ZOOM_MAX 8.0
#define ZOOM_STEP 1.5
#define ZOOM_BTN 32

static void layout(struct app *a);

/* The + and - buttons at the picture's left side (and the number between them). */
static bool zoom_buttons(const struct app *a, struct lm_rect *in, struct lm_rect *out)
{
    if (a->single < 0 || a->arch >= 0 || a->path_open)
        return false;
    const struct cam *c = a->cam[a->single];
    if (c->pic.w < 200 || c->pic.h < 150)
        return false;
    int x = c->pic.x + 10, mid = c->pic.y + LM_MIN(c->pic.h / 2, 150);
    *in = (struct lm_rect){ x, mid - ZOOM_BTN - 12, ZOOM_BTN, ZOOM_BTN };
    *out = (struct lm_rect){ x, mid + 12, ZOOM_BTN, ZOOM_BTN };
    return true;
}

static void zoom_clamp(struct app *a)
{
    double half = 0.5 / a->zoom;
    a->zx = LM_CLAMP(a->zx, half, 1 - half);
    a->zy = LM_CLAMP(a->zy, half, 1 - half);
}

static void zoom_reset(struct app *a)
{
    a->zoom = 1;
    a->zx = a->zy = 0.5;
    a->panning = false;
    a->win.redraw = true;
}

/* Zoom to `z`; what is under (u, v) of the picture's place (0..1) stays there. */
static void zoom_to(struct app *a, double z, double u, double v)
{
    if (a->single < 0 || a->arch >= 0)
        return;
    z = LM_CLAMP(z, 1.0, ZOOM_MAX);
    if (z < 1.05)
        z = 1;
    double x = a->zx + (u - 0.5) / a->zoom, y = a->zy + (v - 0.5) / a->zoom;      /* the point of the whole picture */
    a->zoom = z;
    a->zx = x - (u - 0.5) / z;
    a->zy = y - (v - 0.5) / z;
    zoom_clamp(a);
    layout(a);                              /* (how many pixels are wanted of the decoder) */
    a->win.redraw = true;
}

static void zoom_step(struct app *a, bool in)
{
    zoom_to(a, in ? a->zoom * ZOOM_STEP : a->zoom / ZOOM_STEP, 0.5, 0.5);
}

/* Moves what is seen by a part of the picture's place (1 = the whole of its width or height). */
static void pan_by(struct app *a, double du, double dv)
{
    a->zx += du / a->zoom;
    a->zy += dv / a->zoom;
    zoom_clamp(a);
    a->win.redraw = true;
}

static void pan_start(struct app *a)
{
    a->panning = true;
    a->pan_x = a->px;
    a->pan_y = a->py;
}

/* The picture follows the pointer. */
static void pan_move(struct app *a)
{
    if (!a->panning || a->single < 0)
        return;
    const struct cam *c = a->cam[a->single];
    if (c->pic.w > 0 && c->pic.h > 0)
        pan_by(a, (a->pan_x - a->px) / c->pic.w, (a->pan_y - a->py) / c->pic.h);
    a->pan_x = a->px;
    a->pan_y = a->py;
}

static void paint_zoom(struct app *a)
{
    struct wlwin *w = &a->win;
    struct lm_rect in, out;
    if (!zoom_buttons(a, &in, &out))
        return;
    for (int k = 0; k < 2; k++) {
        struct lm_rect b = k ? out : in;
        bool dull = k ? a->zoom <= 1 : a->zoom >= ZOOM_MAX, hot = !dull && in_rect(b, a->px, a->py);
        uint32_t fg = dull ? 0x6c737c : 0xffffff;
        wlwin_round_fill(w, b.x, b.y, b.w, b.h, b.w / 2, hot ? 0x2f3a48 : 0x101418);
        wlwin_fill(w, b.x + 9, b.y + b.h / 2 - 1, b.w - 18, 3, fg);
        if (!k)
            wlwin_fill(w, b.x + b.w / 2 - 1, b.y + 9, 3, b.h - 18, fg);
    }
    if (a->zoom > 1) {
        char text[16];
        snprintf(text, sizeof(text), "%.1fx", a->zoom);
        int tw = wlcard_text_w(text), cx = in.x + in.w / 2, cy = in.y + in.h + 12;
        wlwin_round_fill(w, cx - tw / 2 - 5, cy - 9, tw + 10, 18, 9, 0x101418);
        wlwin_text(w, cx - tw / 2, cy - LM_FONT_H / 2, text, 1, 0xffffff, 0);
    }
}

/* ---- talking to the camera: the microphone to its loudspeaker, and its volume ---- */

#define TALK_W 440
#define TALK_H 94                               /* without the sound buttons */
#define SND_COLS 4
#define SND_BTN 24
#define SND_GAP 6

struct talk_layout {
    struct lm_rect all, shut, btn, level, track, hit;
    struct lm_rect snd[CCTV_SOUNDS_MAX + 1];    /* the sounds, then "Folder..." */
    int nsnd;
};

static void sounds_dir(const struct app *a, char *out, size_t cap)
{
    cctv_sounds_dir(a->conf, out, cap);
}

static bool talk_layout(struct app *a, struct talk_layout *L)
{
    if (!a->talk_open || a->single < 0 || a->arch >= 0)
        return false;
    struct lm_rect r = a->cam[a->single]->tile;
    int w = LM_MIN(r.w - 16, TALK_W);
    if (w < 260)
        return false;
    L->nsnd = a->nsounds + 1;
    int rows = (L->nsnd + SND_COLS - 1) / SND_COLS, h = TALK_H + rows * (SND_BTN + SND_GAP) + 4;
    L->all = (struct lm_rect){ r.x + (r.w - w) / 2, LM_MAX(r.y + r.h - h - 8, r.y), w, h };
    L->shut = (struct lm_rect){ L->all.x + w - 26, L->all.y + 3, 20, 20 };
    L->btn = (struct lm_rect){ L->all.x + 12, L->all.y + 30, 124, 28 };
    L->level = (struct lm_rect){ L->btn.x + L->btn.w + 12, L->btn.y + 8, w - 24 - L->btn.w - 12, 12 };
    L->track = (struct lm_rect){ L->all.x + 12 + 76, L->all.y + 72, w - 24 - 76 - 44, 8 };
    L->hit = (struct lm_rect){ L->track.x - 8, L->track.y - 9, L->track.w + 16, L->track.h + 18 };
    int bw = (w - 24 - (SND_COLS - 1) * SND_GAP) / SND_COLS;
    for (int i = 0; i < L->nsnd; i++)
        L->snd[i] = (struct lm_rect){ L->all.x + 12 + (i % SND_COLS) * (bw + SND_GAP), L->all.y + TALK_H + (i / SND_COLS) * (SND_BTN + SND_GAP), bw, SND_BTN };
    return true;
}

static void talk_stop(struct app *a)
{
    if (!a->talk)
        return;
    cctv_talk_free(a->talk);
    a->talk = NULL;
    a->talk_level = 0;
    a->playing = -1;
    a->win.redraw = true;
}

static void talk_close(struct app *a)
{
    talk_stop(a);                           /* (a microphone nobody sees is not left open) */
    a->vol_drag = false;
    if (a->talk_open) {
        a->talk_open = false;
        a->win.redraw = true;
    }
}

/* T: the panel of the camera shown alone. */
static void talk_toggle(struct app *a)
{
    if (a->talk_open) {
        talk_close(a);
        return;
    }
    if (a->single < 0) {
        note(a, tr("Show one camera alone to talk to it"));
        return;
    }
    struct cctv_ctl *ctl = steer(a, a->single);
    if (!ctl)
        return;
    move_stop(a);
    positions_close(a);
    struct cctv_view v;
    cctv_ctl_view(ctl, &v);
    if (!v.known)
        cctv_ctl_query(ctl);
    char dir[PATH_MAX];
    sounds_dir(a, dir, sizeof(dir));
    a->nsounds = cctv_sounds_list(dir, a->sounds, CCTV_SOUNDS_MAX);
    a->playing = -1;
    a->talk_open = true;
    a->note[0] = 0;
    a->win.redraw = true;
}

/* The big button of the panel: the microphone on / off. */
static void talk_press(struct app *a)
{
    if (a->talk) {
        bool was_sound = a->playing >= 0;
        talk_stop(a);
        if (!was_sound)
            return;                         /* (a sound gives way to the microphone) */
    }
    struct cam *c = a->cam[a->single];
    struct cctv_target t = { .name = c->name, .host = c->host, .port = c->port, .user = c->user, .password = c->pass };
    a->talk = cctv_talk_start(&t);
    if (!a->talk)
        note(a, tr("The microphone could not be started"));
    a->win.redraw = true;
}

/* A sound button: play it on the camera; the one that is playing stops. */
static void sound_press(struct app *a, int i)
{
    if (i < 0 || i >= a->nsounds)
        return;
    bool same = a->talk && a->playing == i;
    talk_stop(a);
    if (same)
        return;
    struct cam *c = a->cam[a->single];
    struct cctv_target t = { .name = c->name, .host = c->host, .port = c->port, .user = c->user, .password = c->pass };
    a->talk = cctv_talk_play(&t, &a->sounds[i], g_ffmpeg);
    if (a->talk)
        a->playing = i;
    else
        note(a, tr("The sound could not be started"));
    a->win.redraw = true;
}

static void sounds_folder(struct app *a)
{
    char dir[PATH_MAX];
    sounds_dir(a, dir, sizeof(dir));
    if (mkdir(dir, 0700) < 0 && errno != EEXIST) {
        note(a, tr("The folder of sounds cannot be made"));
        return;
    }
    spawn_beside("MELLAGUI_CCTV_FILES", "mellagui-files", dir);
    note(a, tr("Put sound files in this folder, then open the panel again"));
}

/* Every turn of the loop: what the thread has to say (it ended: why), and the meter. */
static void talk_poll(struct app *a)
{
    if (!a->talk)
        return;
    struct cctv_talk_state st;
    cctv_talk_state(a->talk, &st);
    if (st.state == CCTV_TALK_ENDED) {
        if (st.msg[0])
            note(a, st.msg);
        talk_stop(a);
        return;
    }
    if (st.level != a->talk_level) {
        a->talk_level = st.level;
        a->win.redraw = true;
    }
}

static int volume_at(const struct talk_layout *L, double x)
{
    double v = (x - L->track.x) * 100.0 / L->track.w;
    return v < 0 ? 0 : v > 100 ? 100 : (int)(v + 0.5);
}

/* 0 = not on the panel, 1 = the button, 2 = the slider, 3 = the close mark, 4 = elsewhere on it, 10 + i = sound button i. */
static int talk_at(struct app *a, double x, double y)
{
    struct talk_layout L;
    if (!talk_layout(a, &L) || !(x >= L.all.x && x < L.all.x + L.all.w && y >= L.all.y && y < L.all.y + L.all.h))
        return 0;
    if (x >= L.shut.x && x < L.shut.x + L.shut.w && y >= L.shut.y && y < L.shut.y + L.shut.h)
        return 3;
    if (x >= L.btn.x && x < L.btn.x + L.btn.w && y >= L.btn.y && y < L.btn.y + L.btn.h)
        return 1;
    if (x >= L.hit.x && x < L.hit.x + L.hit.w && y >= L.hit.y && y < L.hit.y + L.hit.h)
        return 2;
    for (int i = 0; i < L.nsnd; i++)
        if (in_rect(L.snd[i], x, y))
            return 10 + i;
    return 4;
}

/* The slider moves with the pointer; the camera is told when it is let go. */
static void volume_drag(struct app *a, double x)
{
    struct talk_layout L;
    if (!talk_layout(a, &L))
        return;
    a->vol_val = volume_at(&L, x);
    a->win.redraw = true;
}

static void volume_release(struct app *a)
{
    if (!a->vol_drag)
        return;
    a->vol_drag = false;
    struct cctv_ctl *ctl = a->single >= 0 ? a->cam[a->single]->ctl : NULL;
    if (ctl)
        cctv_ctl_volume(ctl, a->vol_val);
    a->win.redraw = true;
}

static void paint_talk(struct app *a)
{
    struct wlwin *w = &a->win;
    struct talk_layout L;
    if (!talk_layout(a, &L))
        return;
    int over = talk_at(a, a->px, a->py);
    struct cctv_view v = { .volume = -1 };
    if (a->cam[a->single]->ctl)
        cctv_ctl_view(a->cam[a->single]->ctl, &v);
    struct cctv_talk_state st = { .state = CCTV_TALK_ENDED };
    if (a->talk)
        cctv_talk_state(a->talk, &st);
    bool mic = a->talk && a->playing < 0;
    bool on = a->talk && st.state == CCTV_TALK_ON, starting = mic && st.state == CCTV_TALK_STARTING;
    wlwin_round_fill(w, L.all.x, L.all.y, L.all.w, L.all.h, 10, 0x101418);
    wlwin_text(w, L.all.x + 14, L.all.y + 6, tr("Talk to the camera"), 1, 0xf0f2f5, L.all.w - 44);
    wlwin_text(w, L.shut.x + 6, L.shut.y + 2, "x", 1, over == 3 ? 0xffffff : 0x9aa0a8, 0);
    const char *label = starting ? tr("Connecting...") : mic ? tr("Stop") : tr("Talk");
    wlwin_drop(w, L.btn.x, L.btn.y, L.btn.w, L.btn.h, lm_button_radius(L.btn.h / 2), mic ? lm_theme.btn_red : over == 1 ? lm_theme.btn_green_lit : lm_theme.btn_green);
    wlwin_text(w, L.btn.x + LM_MAX((L.btn.w - wlcard_text_w(label)) / 2, 2), L.btn.y + (L.btn.h - LM_FONT_H) / 2 - 1, label, 1, lm_theme.on_colour, L.btn.w - 4);
    wlwin_round_fill(w, L.level.x, L.level.y, L.level.w, L.level.h, 6, 0x2a3038);          /* the microphone's meter */
    if (on && a->talk_level > 0)
        wlwin_round_fill(w, L.level.x, L.level.y, LM_MAX(L.level.h, L.level.w * a->talk_level / 100), L.level.h, 6, a->talk_level > 85 ? 0xe5484d : 0x46c46f);
    if (!a->talk)
        wlwin_text(w, L.level.x, L.level.y - 1, tr("Microphone is off"), 1, 0x6c737c, L.level.w);
    int vol = a->vol_drag ? a->vol_val : v.volume;
    wlwin_text(w, L.all.x + 14, L.all.y + 68, tr("Speaker"), 1, 0xc4c9d0, 70);
    wlwin_round_fill(w, L.track.x, L.track.y, L.track.w, L.track.h, 4, 0x2a3038);
    if (vol >= 0) {
        int fx = L.track.w * vol / 100;
        wlwin_round_fill(w, L.track.x, L.track.y, LM_MAX(fx, L.track.h), L.track.h, 4, lm_theme.accent);
        wlwin_round_fill(w, L.track.x + fx - 8, L.track.y + L.track.h / 2 - 8, 16, 16, 8, a->vol_drag || over == 2 ? 0xffffff : 0xdfe3e8);
    }
    char num[24];
    if (vol >= 0)
        snprintf(num, sizeof(num), "%d %%", vol);
    else
        snprintf(num, sizeof(num), "%s", v.known ? tr("none") : "...");
    wlwin_text(w, L.track.x + L.track.w + 14, L.all.y + 68, num, 1, 0xf0f2f5, 40);
    for (int i = 0; i < L.nsnd; i++) {
        struct lm_rect b = L.snd[i];
        bool folder = i == a->nsounds, lit = a->talk && a->playing == i, hot = over == 10 + i;
        const char *name = folder ? tr("Folder...") : tr(a->sounds[i].name);
        wlwin_drop(w, b.x, b.y, b.w, b.h, lm_button_radius(b.h / 2),
                   lit ? lm_theme.btn_red : folder ? lm_theme.btn_slate : hot ? lm_theme.btn_blue_lit : lm_theme.btn_blue);
        wlwin_text(w, b.x + LM_MAX((b.w - wlcard_text_w(name)) / 2, 4), b.y + (b.h - LM_FONT_H) / 2 - 1, name, 1, lm_theme.on_colour, b.w - 8);
    }
}

/* ---- the card on the desktop: this program with --card NAME, a gadget window (docs/GADGETS.md) ---- */

/* "camera-" and the name as a gadget's name may be written: a-z 0-9 - _, at most 24 characters in all. */
static void card_name(const char *cam, char *out, size_t cap)
{
    size_t o = (size_t)snprintf(out, cap, "camera-");
    for (const char *p = cam; *p && o + 1 < cap && o < 24; p++) {
        char ch = *p >= 'A' && *p <= 'Z' ? *p - 'A' + 'a' : *p;
        out[o++] = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_' ? ch : '-';
    }
    out[o] = 0;
}

static bool card_lock_path(const char *cam, char *out, size_t cap)
{
    const char *run = getenv("XDG_RUNTIME_DIR"), *display = getenv("WAYLAND_DISPLAY");
    char name[32];
    card_name(cam, name, sizeof(name));
    return run && *run && snprintf(out, cap, "%s/mellagui-cctv.%s-%s", run, name, display && !strchr(display, '/') ? display : "0") < (int)cap;
}

/* The pid of the card of that camera that is on this desktop, 0 = none. */
static int card_running(const char *cam)
{
    char path[PATH_MAX], text[32] = "";
    if (!card_lock_path(cam, path, sizeof(path)))
        return 0;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return 0;
    bool held = flock(fd, LOCK_SH | LOCK_NB) < 0 && errno == EWOULDBLOCK;
    ssize_t n = held ? pread(fd, text, sizeof(text) - 1, 0) : 0;
    close(fd);
    int pid = n > 0 ? atoi(text) : 0;
    return pid > 1 ? pid : 0;
}

/* The file that makes the compositor start the card again ($MELLAGUI_GADGET_DIR, else gadgets/ beside the configuration). */
static bool card_conf_path(const char *cam, char *out, size_t cap)
{
    const char *own = getenv("MELLAGUI_GADGET_DIR"), *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    char dir[PATH_MAX], name[32];
    if (own && *own)
        snprintf(dir, sizeof(dir), "%s", own);
    else if (xdg && *xdg)
        snprintf(dir, sizeof(dir), "%s/mellagui/gadgets", xdg);
    else if (home && *home)
        snprintf(dir, sizeof(dir), "%s/.config/mellagui/gadgets", home);
    else
        return false;
    mkdir(dir, 0700);
    card_name(cam, name, sizeof(name));
    return snprintf(out, cap, "%s/%s.conf", dir, name) < (int)cap;
}

/* In the quotes of a shell (the compositor gives the command to one). */
static void shell_quote(const char *s, char *out, size_t cap)
{
    size_t o = 0;
    if (cap > 3)
        out[o++] = '\'';
    for (; *s && o + 6 < cap; s++) {
        if (*s == '\'') {
            memcpy(out + o, "'\\''", 4);
            o += 4;
        } else {
            out[o++] = *s;
        }
    }
    out[o++] = '\'';
    out[o] = 0;
}

static void card_remove(const char *cam)
{
    char path[PATH_MAX];
    if (card_conf_path(cam, path, sizeof(path)))
        unlink(path);
}

static void card_toggle(struct app *a)
{
    const char *cam = a->cam[a->single]->name;
    int pid = card_running(cam);
    if (pid) {
        card_remove(cam);
        kill(pid, SIGTERM);
        note(a, tr("The card is off the desktop"));
        return;
    }
    char path[PATH_MAX], quoted[120], conf[PATH_MAX];
    shell_quote(cam, quoted, sizeof(quoted));
    shell_quote(a->conf, conf, sizeof(conf));
    FILE *f = card_conf_path(cam, path, sizeof(path)) ? fopen(path, "w") : NULL;
    if (f) {
        fprintf(f, "# A live camera on the desktop, written by mellagui-cctv; deleting this file takes the card away for good.\n"
                "command = mellagui-cctv --config %s --card %s\nautostart = yes\nsize = 320x240\n", conf, quoted);
        fclose(f);
    }
    pid_t child = fork();                   /* (now; the compositor reads the file only when it starts) */
    if (child == 0) {
        if (fork() == 0) {
            setsid();
            int nul = open("/dev/null", O_RDWR);
            dup2(nul, 0);
            dup2(nul, 1);
            execl("/proc/self/exe", "mellagui-cctv", "--config", a->conf, "--card", cam, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (child > 0)
        waitpid(child, NULL, 0);
    note(a, f ? tr("The camera is now a card on the desktop") : tr("The card shows now, but could not be saved for the next time"));
}

/* ---- more: the camera's settings, a timelapse, a patrol ---- */

#define RESTART_ASK_MS 4000

enum { SU_FLIP, SU_MIRROR, SU_MOTION, SU_PERSON, SU_TRACK, SU_LOW, SU_MID, SU_HIGH, SU_CLOCK, SU_RESTART,
       SU_LAPSE, SU_PATROL = SU_LAPSE + 3, SU_CARD = SU_PATROL + 3, SU_N };

static const int LAPSE_S[3] = { 10, 60, 600 }, PATROL_S[3] = { 30, 120, 300 };

/* How a button looks: its words, whether it is lit and whether it can be pressed. */
static void setup_item(const struct app *a, const struct cctv_view *v, int i, char *label, size_t cap, bool *lit, bool *can)
{
    static const char *const NAME[SU_LAPSE] = { N_("Upside down"), N_("Mirrored"), N_("Movement"), N_("Person"), N_("Follow it"), N_("Low"), N_("Medium"), N_("High"), N_("Set clock"), N_("Restart...") };
    const struct cam *c = a->cam[a->single];
    *lit = false;
    *can = true;
    if (i == SU_CARD) {
        *lit = card_running(c->name) != 0;
        snprintf(label, cap, "%s", *lit ? tr("Card: on") : tr("Show a card"));
        return;
    }
    if (i >= SU_PATROL) {
        int s = PATROL_S[i - SU_PATROL];
        snprintf(label, cap, s < 60 ? "%d s" : "%d min", s < 60 ? s : s / 60);
        *lit = c->patrol_s == s;
        return;
    }
    if (i >= SU_LAPSE) {
        int s = LAPSE_S[i - SU_LAPSE];
        snprintf(label, cap, s < 60 ? "%d s" : "%d min", s < 60 ? s : s / 60);
        if (a->lapse_every == s) {
            snprintf(label, cap, tr("Stop (%d)"), a->lapse_pictures);
            *lit = true;
        }
        *can = !a->lapse_every || a->lapse_every == s;
        return;
    }
    snprintf(label, cap, "%s", tr(NAME[i]));
    static const int WHICH[SU_LOW] = { CCTV_SET_FLIP, CCTV_SET_MIRROR, CCTV_SET_MOTION, CCTV_SET_PERSON, CCTV_SET_TRACK };
    if (i < SU_LOW) {
        int value = v->setup_known ? v->value[WHICH[i]] : -1;
        *can = value >= 0;
        *lit = value > 0;
    } else if (i <= SU_HIGH) {
        int value = v->setup_known ? v->value[CCTV_SET_LEVEL] : -1;
        *can = value >= 0;
        *lit = value >= 0 && (value <= 2 ? SU_LOW : value <= 4 ? SU_MID : SU_HIGH) == i;
    } else {
        *can = v->setup_known;
        if (i == SU_RESTART && a->restart_ask_until) {
            snprintf(label, cap, tr("Sure?"));
            *lit = true;
        }
    }
}

static void lapse_look(struct app *a)
{
    int every = 0, pictures = 0;
    if (a->single >= 0)
        cctv_lapse_running(a->cam[a->single]->name, &every, &pictures);
    bool card = a->single >= 0 && card_running(a->cam[a->single]->name) != 0;
    if (every != a->lapse_every || pictures != a->lapse_pictures || card != a->card_on) {
        a->card_on = card;
        a->lapse_every = every;
        a->lapse_pictures = pictures;
        a->win.redraw = true;
    }
    a->lapse_look = now_ms() + 500;
}

static void lapse_start(struct app *a, int every_s)
{
    char every[16];
    snprintf(every, sizeof(every), "%d", every_s);
    if (!g_ffmpeg) {
        note(a, tr("A timelapse needs ffmpeg"));
        return;
    }
    const char *name = a->cam[a->single]->name;
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) {
            setsid();
            int nul = open("/dev/null", O_RDWR);
            dup2(nul, 0);
            dup2(nul, 1);
            execl("/proc/self/exe", "mellagui-cctv", "--config", a->conf, "--timelapse", name, "--every", every, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
    note(a, tr("Timelapse started: it goes on also when this window is closed"));
}

static void patrol_start(struct app *a, int seconds)
{
    struct cam *c = a->cam[a->single];
    position_load(a, a->single);
    int have = 0;
    for (int i = 0; i < CCTV_POSITIONS; i++)
        have += c->pos[i].px != NULL;
    if (have < 2) {
        note(a, tr("A patrol needs two positions or more: set them with P first"));
        return;
    }
    move_stop(a);
    c->patrol_s = seconds;
    c->patrol_at = CCTV_POSITIONS - 1;
    c->patrol_next = now_ms();
    a->win.redraw = true;
}

static void setup_press(struct app *a, int i)
{
    struct cctv_ctl *ctl = steer(a, a->single);
    if (!ctl)
        return;
    struct cctv_view v;
    cctv_ctl_view(ctl, &v);
    char label[32];
    bool lit, can;
    setup_item(a, &v, i, label, sizeof(label), &lit, &can);
    if (!can)
        return;
    static const int WHICH[SU_LOW] = { CCTV_SET_FLIP, CCTV_SET_MIRROR, CCTV_SET_MOTION, CCTV_SET_PERSON, CCTV_SET_TRACK };
    if (i == SU_CARD) {
        card_toggle(a);
        a->lapse_look = 0;
        a->win.redraw = true;
        return;
    }
    if (i != SU_RESTART)
        a->restart_ask_until = 0;
    if (i < SU_LOW) {
        if (WHICH[i] == CCTV_SET_PERSON && !lit && v.value[CCTV_SET_MOTION] == 0) {  /* (seen on a real camera: Person alone raised nothing) */
            cctv_ctl_setup(ctl, CCTV_SET_MOTION, 1);
            note(a, tr("Movement was switched on too: without it there may be no alarm"));
        }
        cctv_ctl_setup(ctl, WHICH[i], !lit);
        if (WHICH[i] == CCTV_SET_MOTION && lit && v.value[CCTV_SET_PERSON] == 1)
            note(a, tr("Without Movement there may be no alarm, not even for a person"));
    } else if (i <= SU_HIGH) {
        cctv_ctl_setup(ctl, CCTV_SET_LEVEL, i == SU_LOW ? 2 : i == SU_MID ? 4 : 6);
    } else if (i == SU_CLOCK) {
        cctv_ctl_clock(ctl);
    } else if (i == SU_RESTART) {
        if (a->restart_ask_until) {
            a->restart_ask_until = 0;
            cctv_ctl_restart(ctl);
        } else {
            a->restart_ask_until = now_ms() + RESTART_ASK_MS;
        }
    } else if (i < SU_PATROL) {
        if (lit) {
            cctv_lapse_stop(a->cam[a->single]->name);
            note(a, tr("Making the video of the timelapse..."));
        } else {
            lapse_start(a, LAPSE_S[i - SU_LAPSE]);
        }
        a->lapse_look = now_ms() + 300;
    } else if (lit) {
        a->cam[a->single]->patrol_s = 0;
    } else {
        patrol_start(a, PATROL_S[i - SU_PATROL]);
    }
    a->win.redraw = true;
}

/* Every turn of the loop: the patrols, how far the timelapse is, the question about restarting. */
static void more_poll(struct app *a)
{
    int64_t now = now_ms();
    const char *unit_env = getenv("MELLAGUI_CCTV_PATROL_UNIT_MS");
    int unit = unit_env && atoi(unit_env) > 0 ? atoi(unit_env) : 1000;
    for (int i = 0; i < a->n; i++) {
        struct cam *c = a->cam[i];
        if (!c->patrol_s || now < c->patrol_next || !c->ctl)
            continue;
        for (int k = 1; k <= CCTV_POSITIONS; k++) {
            int n = (c->patrol_at + k) % CCTV_POSITIONS;
            if (c->pos[n].px) {
                c->patrol_at = n;
                cctv_ctl_position(c->ctl, n + 1, false);
                break;
            }
        }
        c->patrol_next = now + (int64_t)c->patrol_s * unit;
    }
    if (a->setup_open && now >= a->lapse_look)
        lapse_look(a);
    if (a->restart_ask_until && now >= a->restart_ask_until) {
        a->restart_ask_until = 0;
        a->win.redraw = true;
    }
}

static const char *scene_name(const struct app *a, const char *id)
{
    for (int i = 0; i < a->nscenes; i++)
        if (!strcmp(a->scenes[i].id, id))
            return a->scenes[i].name;
    return id[0] ? tr("(gone)") : tr("none");
}

/* The second menu of an alarm's choices: which sound, which scene. More than PICK_MAX are shown in two pages. */
static void pick_menu(struct app *a, int what, int page)
{
    const struct cctv_want *wt = &a->want[a->menu_cam];
    int way = a->pick_side, who = a->pick_person;
    const char *now = who >= 0 ? a->people_sound[who] : way >= 0 ? what == DO_ASOUND ? wt->side[way].sound : wt->side[way].scene
                      : what == DO_ASOUND ? wt->sound : what == DO_ASCENE ? wt->scene : wt->after;
    char menu[700], dir[PATH_MAX];
    if (what == DO_ASOUND) {
        sounds_dir(a, dir, sizeof(dir));
        a->nsounds = cctv_sounds_list(dir, a->sounds, CCTV_SOUNDS_MAX);
    } else if (!a->nscenes) {
        note(a, tr("There are no scenes yet: make one in Smart home first"));
        return;
    }
    const char *head = what == DO_ASOUND ? tr("Play on the camera's loudspeaker") : what == DO_ASCENE ? tr("Scene when something moves") : tr("Scene when it is quiet again");
    if (way == CCTV_STRANGER)
        head = tr("Sound when a stranger is arriving");
    else if (way >= 0)
        head = what == DO_ASOUND ? way == CCTV_LEAVING ? tr("Sound when someone is leaving") : tr("Sound when someone is arriving")
                                 : way == CCTV_LEAVING ? tr("Scene when someone is leaving") : tr("Scene when someone is arriving");
    char greet[96];
    if (who >= 0) {
        snprintf(greet, sizeof(greet), tr("Sound when %s arrives"), a->people[who]);
        head = greet;
    }
    size_t o = (size_t)snprintf(menu, sizeof(menu), tr("~%s\n%sNone"), head, now[0] ? "   " : "* ");
    a->menu_do[0] = -1;
    a->menu_do[1] = DO_PICK;
    int all = what == DO_ASOUND ? a->nsounds : a->nscenes;
    bool paged = all > PICK_MAX;                    /* then the last entry goes to the other page */
    int per = paged ? PICK_MAX - 1 : PICK_MAX, first = paged && page ? per : 0;
    int n = LM_CLAMP(all - first, 0, per);
    bool shown = !now[0];
    for (int k = 0; k < n; k++) {
        int i = first + k;
        const char *name = what == DO_ASOUND ? tr(a->sounds[i].name) : a->scenes[i].name;
        bool on = !strcmp(now, what == DO_ASOUND ? a->sounds[i].name : a->scenes[i].id);
        o += (size_t)snprintf(menu + o, sizeof(menu) - o, "\n%s%.40s", on ? "* " : "   ", name);
        a->menu_do[2 + k] = DO_PICK + 1 + i;
        shown |= on;
    }
    if (paged) {                                    /* (starred when the chosen one is there) */
        snprintf(menu + o, sizeof(menu) - o, "\n%s%s", shown ? "   " : "* ", page ? tr("First ones...") : tr("More sounds..."));
        a->menu_do[2 + n++] = DO_PICK_PAGE + !page;
    }
    for (int i = 2 + n; i < (int)LM_ARRAY_LEN(a->menu_do); i++)
        a->menu_do[i] = -1;
    a->menu = wlwin_menu(&a->win, menu) ? what == DO_ASOUND ? MENU_ASOUND : what == DO_ASCENE ? MENU_ASCENE : MENU_AAFTER : MENU_NONE;
}

static void save_want(struct app *a, int i, struct cctv_want old);

static void change_want(struct app *a, int i, int what)
{
    struct cctv_want old = a->want[i];
    if (what == DO_NOTIFY)
        a->want[i].notify = !old.notify;
    else if (what == DO_NIGHTLAMP)
        a->want[i].lamp = !old.lamp;
    else
        a->want[i].record = !old.record;
    save_want(a, i, old);
}

/* What was picked in the second menu: index 0 = none. */
static void pick_want(struct app *a, int i, int menu, int index)
{
    struct cctv_want old = a->want[i];
    int k = index - 1;
    if (a->pick_person >= 0) {              /* a person's own sound lies with their pictures */
        char dir[PATH_MAX], sound[40] = "";
        cctv_people_dir(dir, sizeof(dir), a->conf);
        if (k >= 0 && k < a->nsounds)
            snprintf(sound, sizeof(sound), "%.39s", a->sounds[k].name);
        if (cctv_person_set_sound(dir, a->people[a->pick_person], sound))
            snprintf(a->people_sound[a->pick_person], sizeof(a->people_sound[0]), "%s", sound);
        else
            note(a, tr("The choice cannot be saved"));
        return;
    }
    if (a->pick_side >= 0) {
        struct cctv_side *s = &a->want[i].side[a->pick_side];
        if (menu == MENU_ASOUND)
            snprintf(s->sound, sizeof(s->sound), "%.39s", k >= 0 && k < a->nsounds ? a->sounds[k].name : "");
        else
            snprintf(s->scene, sizeof(s->scene), "%s", k >= 0 && k < a->nscenes ? a->scenes[k].id : "");
    } else if (menu == MENU_ASOUND)
        snprintf(a->want[i].sound, sizeof(a->want[i].sound), "%.39s", k >= 0 && k < a->nsounds ? a->sounds[k].name : "");
    else
        snprintf(menu == MENU_ASCENE ? a->want[i].scene : a->want[i].after, sizeof(a->want[i].scene), "%s", k >= 0 && k < a->nscenes ? a->scenes[k].id : "");
    save_want(a, i, old);
}

static void save_want(struct app *a, int i, struct cctv_want old)
{
    const char *names[MAX_CAMS];
    for (int k = 0; k < a->n; k++)
        names[k] = a->cam[k]->name;
    if (!cctv_wants_save(a->wants_path, names, a->want, a->n)) {
        a->want[i] = old;
        note(a, tr("The choice cannot be saved"));
        return;
    }
    watcher_start(a);                       /* (one that runs reads the file anew by itself) */
    note(a, cctv_wanted(&a->want[i]) ? tr("The camera is watched, also when this window is closed") : tr("The camera is not watched any more"));
}

/* ---- the path: who goes along it, and which way --------------------------------------------------------------------------- */

enum { LB_SWAP, LB_REMOVE, LB_DONE, LB_N };
#define PATH_BTN 26

struct path_layout {
    struct lm_rect all, btn[LB_N];
};

static bool path_layout(const struct app *a, struct path_layout *L)
{
    if (!a->path_open || a->single < 0 || a->arch >= 0)
        return false;
    const struct cam *c = a->cam[a->single];
    if (c->pic.w < 200 || c->pic.h < 150)
        return false;
    int w = LM_MIN(380, c->pic.w - 8), h = PATH_BTN + 12;
    L->all = (struct lm_rect){ c->pic.x + c->pic.w - w - 4, c->pic.y + c->pic.h - h - 4, w, h };    /* (to the right: the door is often low on the left) */
    int three = (w - 24) / 3;
    for (int i = 0; i < LB_N; i++)
        L->btn[i] = (struct lm_rect){ L->all.x + 6 + i * (three + 6), L->all.y + 6, three, PATH_BTN };
    return true;
}

/* A path that is not finished is forgotten. */
static void path_drop(struct app *a)
{
    if ((a->path_drag || a->path_half) && a->single >= 0)
        a->want[a->single] = a->path_old;
    a->path_drag = a->path_half = false;
}

static void path_close(struct app *a)
{
    if (!a->path_open)
        return;
    path_drop(a);
    a->path_open = false;
    a->win.redraw = true;
}

static void path_edit(struct app *a)
{
    if (a->single < 0)
        return;
    move_stop(a);
    positions_close(a);
    talk_close(a);
    setup_close(a);
    zoom_reset(a);
    a->path_open = true;
    a->path_drag = a->path_half = false;
    layout(a);
}

/* Where the pointer is on the picture, in thousandths. */
static void path_point(const struct app *a, int *x, int *y)
{
    const struct cam *c = a->cam[a->single];
    *x = LM_CLAMP((int)((a->px - c->pic.x) * 1000 / LM_MAX(c->pic.w, 1) + 0.5), 0, 1000);
    *y = LM_CLAMP((int)((a->py - c->pic.y) * 1000 / LM_MAX(c->pic.h, 1) + 0.5), 0, 1000);
}

static void path_move(struct app *a)
{
    if (a->path_drag && a->single >= 0) {
        int *p = a->want[a->single].path + (a->path_half ? 4 : 0);
        path_point(a, &p[2], &p[3]);
    }
}

static void path_release(struct app *a)
{
    if (!a->path_drag || a->single < 0)
        return;
    a->path_drag = false;
    struct cctv_want *wt = &a->want[a->single];
    int *p = wt->path + (a->path_half ? 4 : 0);
    if (abs(p[2] - p[0]) + abs(p[3] - p[1]) < 80) {     /* (a click, not a side) */
        if (!a->path_half)
            *wt = a->path_old;
        else
            memset(p, 0, 4 * sizeof(*p));
        return;
    }
    if (!a->path_half) {
        a->path_half = true;
        return;
    }
    const int *q = wt->path;                /* the second side goes the way the first one does, however it was drawn */
    if ((p[2] - p[0]) * (q[2] - q[0]) + (p[3] - p[1]) * (q[3] - q[1]) < 0) {
        int x = p[0], y = p[1];
        p[0] = p[2];
        p[1] = p[3];
        p[2] = x;
        p[3] = y;
    }
    char text[80];
    int check[CCTV_PATH_N];
    snprintf(text, sizeof(text), "%d,%d,%d,%d,%d,%d,%d,%d", q[0], q[1], q[2], q[3], p[0], p[1], p[2], p[3]);
    a->path_half = false;
    if (!cctv_path_parse(text, check)) {
        *wt = a->path_old;
        note(a, tr("That is too small for a path"));
        return;
    }
    wt->has_path = true;
    if (!a->path_old.has_path)              /* a new path tells of both ways at once */
        wt->side[CCTV_LEAVING].notify = wt->side[CCTV_ARRIVING].notify = true;
    save_want(a, a->single, a->path_old);
}

/* A press while the path is being set. */
static void path_press(struct app *a)
{
    struct path_layout L;
    if (!path_layout(a, &L))
        return;
    struct cctv_want *wt = &a->want[a->single];
    for (int i = 0; i < LB_N; i++) {
        if (!in_rect(L.btn[i], a->px, a->py))
            continue;
        if (i == LB_DONE) {
            path_close(a);
            return;
        }
        path_drop(a);
        struct cctv_want old = *wt;
        if (!wt->has_path) {
            note(a, tr("Draw the path first: both of its sides, from the door towards the exit"));
        } else if (i == LB_SWAP) {
            for (int k = 0; k < CCTV_PATH_N; k++)
                wt->path[k] = old.path[k ^ 2];      /* each side's ends change places */
            save_want(a, a->single, old);
        } else {
            wt->has_path = false;
            memset(wt->path, 0, sizeof(wt->path));
            memset(wt->side, 0, sizeof(wt->side));
            save_want(a, a->single, old);
        }
        return;
    }
    const struct cam *c = a->cam[a->single];
    if (in_rect(L.all, a->px, a->py) || !in_rect(c->pic, a->px, a->py))
        return;
    if (!a->path_half) {                    /* the first side: what was there goes */
        a->path_old = *wt;
        wt->has_path = false;
        memset(wt->path, 0, sizeof(wt->path));
    }
    int *p = wt->path + (a->path_half ? 4 : 0);
    a->path_drag = true;
    path_point(a, &p[0], &p[1]);
    path_point(a, &p[2], &p[3]);
}

static void stroke(struct wlwin *w, double x1, double y1, double x2, double y2, int thick, uint32_t rgb)
{
    int n = LM_MAX((int)LM_MAX(fabs(x2 - x1), fabs(y2 - y1)), 1);
    for (int i = 0; i <= n; i++)
        wlwin_fill(w, (int)(x1 + (x2 - x1) * i / n) - thick / 2, (int)(y1 + (y2 - y1) * i / n) - thick / 2, thick, thick, rgb);
}

static void path_tag(struct app *a, double x, double y, const char *text)
{
    const struct cam *c = a->cam[a->single];
    int tw = wlcard_text_w(text) + 20;
    chip(&a->win, LM_CLAMP((int)x - tw / 2, c->pic.x, c->pic.x + c->pic.w - tw), LM_CLAMP((int)y - 12, c->pic.y, c->pic.y + c->pic.h - 24), text, tw, 0);
}

static void paint_path(struct app *a)
{
    struct wlwin *w = &a->win;
    struct path_layout L;
    if (!path_layout(a, &L))
        return;
    const struct cam *c = a->cam[a->single];
    const struct cctv_want *wt = &a->want[a->single];
    double x[4], y[4];                      /* door 1, exit 1, door 2, exit 2 */
    for (int i = 0; i < 4; i++) {
        x[i] = c->pic.x + wt->path[2 * i] * c->pic.w / 1000.0;
        y[i] = c->pic.y + wt->path[2 * i + 1] * c->pic.h / 1000.0;
    }
    for (int s = 0; s < 2; s++) {
        const int *p = wt->path + 4 * s;
        if (p[0] == p[2] && p[1] == p[3])
            continue;
        /* one side wears the arrow of leaving (towards the exit), the other that of arriving (towards the door) */
        uint32_t colour = s ? 0x30d158 : 0xff9f0a;
        double x1 = x[2 * s + s], y1 = y[2 * s + s], x2 = x[2 * s + 1 - s], y2 = y[2 * s + 1 - s], len = hypot(x2 - x1, y2 - y1);
        stroke(w, x1, y1, x2, y2, 4, colour);
        if (len <= 20 || (a->path_drag && s == a->path_half))      /* (no head while the side is being drawn: either way will do) */
            continue;
        double ux = (x2 - x1) / len, uy = (y2 - y1) / len, tx = x2, ty = y2;
        struct lm_rect under = { L.all.x - 14, L.all.y - 14, L.all.w + 28, L.all.h + 28 };
        for (int back = 4; back < len - 20 && in_rect(under, tx, ty); back += 4) {  /* (only a head the buttons would hide moves back) */
            tx = x2 - ux * back;
            ty = y2 - uy * back;
        }
        stroke(w, tx, ty, tx - ux * 20 - uy * 12, ty - uy * 20 + ux * 12, 4, colour);
        stroke(w, tx, ty, tx - ux * 20 + uy * 12, ty - uy * 20 - ux * 12, 4, colour);
        path_tag(a, (x1 + x2) / 2 + (s ? 56 : -56), (y1 + y2) / 2, s ? tr("Arriving") : tr("Leaving"));
    }
    wlwin_round_fill(w, L.all.x, L.all.y, L.all.w, L.all.h, 10, 0x101418);
    static const char *const LABEL[LB_N] = { N_("Swap ends"), N_("Remove path"), N_("Done") };
    for (int i = 0; i < LB_N; i++) {
        struct lm_rect b = L.btn[i];
        bool can = wt->has_path || i == LB_DONE, over = can && in_rect(b, a->px, a->py);
        if (can)
            wlwin_drop(w, b.x, b.y, b.w, b.h, lm_button_radius(b.h / 2), over ? lm_theme.btn_blue_lit : lm_theme.btn_slate);
        else                                /* flat and dark, so that what it will say can still be read */
            wlwin_round_fill(w, b.x, b.y, b.w, b.h, lm_button_radius(b.h / 2), 0x262c34);
        wlwin_text(w, b.x + LM_MAX((b.w - wlcard_text_w(tr(LABEL[i]))) / 2, 4), b.y + (b.h - LM_FONT_H) / 2 - 1, tr(LABEL[i]), 1, can ? lm_theme.on_colour : 0x9aa3ad, b.w - 8);
    }
}

/* ---- the recordings on the card ---- */

#define ROW_H 22
static const struct { int x; const char *name; } COLUMN[] = { { 14, N_("Time") }, { 110, N_("Length") }, { 180, N_("Kind") }, { 290, N_("Size") } };
#define HEAD_H 30
#define BAR_H 40
#define COL_H 20                            /* the headings of the columns */
#define ROWS_Y (HEAD_H + COL_H)

enum { AB_PREV, AB_NEXT, AB_MOTION, AB_OPEN, AB_SAVE, AB_N };

static char file_kind(const struct dv_file *f)
{
    const char *b = strchr(f->name, '[');
    return b ? b[1] : '?';
}

static const char *kind_text(char k)
{
    return k == 'R' ? tr("Regular") : k == 'M' ? tr("Movement") : k == 'A' ? tr("Alarm") : k == 'H' ? tr("By hand") : tr("Other");
}

static void day_string(const struct tm *t, char *out, size_t cap) { strftime(out, cap, "%Y-%m-%d", t); }

static void filter_files(struct app *a)
{
    free(a->shown);
    a->shown = a->nfiles ? malloc((size_t)a->nfiles * sizeof(int)) : NULL;
    a->nshown = 0;
    for (int i = a->nfiles - 1; a->shown && i >= 0; i--) {
        char k = file_kind(&a->files[i]);
        if (!a->motion_only || k == 'M' || k == 'A')
            a->shown[a->nshown++] = i;
    }
    a->sel = LM_CLAMP(a->sel, 0, LM_MAX(a->nshown - 1, 0));
    a->top = 0;
    a->win.redraw = true;
}

static void load_day(struct app *a)
{
    cctv_arch_free(a->list);
    free(a->files);
    a->files = NULL;
    a->nfiles = a->sel = a->top = 0;
    filter_files(a);
    struct cam *c = a->cam[a->arch];
    struct cctv_target t = { .name = c->name, .host = c->host, .port = c->port, .user = c->user, .password = c->pass };
    char day[16];
    day_string(&a->day, day, sizeof(day));
    a->list = cctv_list_start(&t, day);
    a->list_seen = 0;
    a->loading = a->list != NULL;
    snprintf(a->arch_msg, sizeof(a->arch_msg), tr("Asking the camera..."));
}


static void arch_close(struct app *a)
{
    if (a->arch < 0)
        return;
    playback_free(a->play);
    a->play = NULL;
    cctv_arch_free(a->list);
    cctv_arch_free(a->fetch);
    a->list = a->fetch = NULL;
    free(a->files);
    free(a->shown);
    a->files = NULL;
    a->shown = NULL;
    a->nfiles = a->nshown = 0;
    a->arch = -1;
    a->win.redraw = true;
    set_wants(a);
}

static void arch_open(struct app *a)
{
    if (a->arch >= 0) {
        arch_close(a);
        return;
    }
    if (a->single < 0) {
        note(a, tr("Show one camera alone to see its recordings"));
        return;
    }
    if (!is_live(a->cam[a->single]))
        return;
    move_stop(a);
    positions_close(a);
    a->arch = a->single;
    time_t now = time(NULL);
    localtime_r(&now, &a->day);
    a->motion_only = false;
    a->note[0] = 0;
    set_wants(a);                           /* the live picture rests meanwhile */
    load_day(a);
}

static void other_day(struct app *a, int by)
{
    struct tm t = a->day, today;
    t.tm_hour = 12;
    t.tm_mday += by;
    t.tm_isdst = -1;
    time_t when = mktime(&t), now = time(NULL);
    localtime_r(&now, &today);
    char d1[16], d2[16];
    localtime_r(&when, &t);
    day_string(&t, d1, sizeof(d1));
    day_string(&today, d2, sizeof(d2));
    if (strcmp(d1, d2) > 0)
        return;                             /* there is nothing from tomorrow */
    a->day = t;
    load_day(a);
}

/* NAME-YYYYMMDD-HHMMSS of a recording, fit for a file name. */
static void file_base(const struct cam *c, const struct dv_file *f, char *out, size_t cap)
{
    char name[48], stamp[20];
    snprintf(name, sizeof(name), "%s", c->name);
    for (char *p = name; *p; p++)
        if (*p == '/' || (unsigned char)*p < 0x20 || (p == name && (*p == '.' || *p == '-')))
            *p = '_';
    size_t n = 0;
    for (const char *p = f->begin; *p && n + 1 < sizeof(stamp); p++)
        if (*p >= '0' && *p <= '9')
            stamp[n++] = *p;
        else if (*p == ' ')
            stamp[n++] = '-';
    stamp[n] = 0;
    snprintf(out, cap, "%s-%s", name, stamp);
}

/* S: the chosen recording (or the one that is watched) is saved into the folder. */
static void save_file(struct app *a)
{
    int row = a->play ? a->play_file : a->sel;
    if (row < 0 || row >= a->nshown || !g_ffmpeg)
        return;
    if (a->fetch) {
        note(a, tr("One file is being fetched already (Esc stops it)"));
        return;
    }
    struct cam *c = a->cam[a->arch];
    const struct dv_file *f = a->play ? &a->play->file : &a->files[a->shown[row]];
    char base[96];
    file_base(c, f, base, sizeof(base));
    struct cctv_target t = { .name = c->name, .host = c->host, .port = c->port, .user = c->user, .password = c->pass };
    a->fetch = cctv_fetch_start(&t, f, a->dir, base, g_ffmpeg);
    a->fetch_pct = 0;
    a->fetch_seen = 0;
    snprintf(a->fetch_what, sizeof(a->fetch_what), "%.8s", strlen(f->begin) > 11 ? f->begin + 11 : f->begin);
    a->note[0] = 0;
    a->win.redraw = true;
}

/* Enter: the chosen recording plays, as it comes from the card. */
static void play_open(struct app *a)
{
    if (a->sel < 0 || a->sel >= a->nshown || !g_ffmpeg)
        return;
    playback_free(a->play);
    a->play_file = a->sel;
    a->play = playback_start(a->cam[a->arch], &a->files[a->shown[a->sel]], a->sound);
    if (!a->play)
        note(a, tr("It cannot be played"));
    a->note[0] = 0;
    a->win.redraw = true;
}

static void play_close(struct app *a)
{
    playback_free(a->play);
    a->play = NULL;
    a->win.redraw = true;
}

static void play_seek(struct app *a, long long ms)
{
    struct playback *p = a->play;
    pthread_mutex_lock(&p->cam.lock);
    ms = LM_CLAMP(ms, 0LL, LM_MAX(p->length_ms - 12000, 0LL));          /* (after the last key frame there is nothing to begin with) */
    p->seek_ms = p->pos_ms = ms;
    p->ended = p->failed = false;
    pthread_mutex_unlock(&p->cam.lock);
    if (write(p->cam.wake[1], "x", 1) < 0) {}
    a->win.redraw = true;
}

static void play_jump(struct app *a, long long by)
{
    pthread_mutex_lock(&a->play->cam.lock);
    long long at = a->play->pos_ms;
    pthread_mutex_unlock(&a->play->cam.lock);
    play_seek(a, at + by);
}

/* Space: stop and go on; at the end (or after a failure) from the beginning (from where it failed). */
static void play_pause(struct app *a)
{
    struct playback *p = a->play;
    pthread_mutex_lock(&p->cam.lock);
    bool again = p->ended || p->failed;
    long long at = p->failed ? p->pos_ms : 0;
    p->paused = again ? false : !p->paused;
    pthread_mutex_unlock(&p->cam.lock);
    if (again)
        play_seek(a, at);
    a->win.redraw = true;
}

static void collect_arch(struct app *a)
{
    if (a->arch < 0)
        return;
    struct cctv_arch_status st;
    if (a->list && a->loading) {
        cctv_arch_status(a->list, &st);
        if (st.done) {
            a->loading = false;
            a->nfiles = st.n;
            a->files = st.n ? malloc((size_t)st.n * sizeof(*a->files)) : NULL;
            if (a->files)
                memcpy(a->files, st.files, (size_t)st.n * sizeof(*a->files));
            else
                a->nfiles = 0;
            snprintf(a->arch_msg, sizeof(a->arch_msg), "%s", st.failed ? st.msg : tr("Nothing was recorded on this day (or the camera has no memory card)"));
            filter_files(a);
        }
    }
    if (a->fetch) {
        cctv_arch_status(a->fetch, &st);
        if (st.serial != a->fetch_seen) {
            a->fetch_seen = st.serial;
            a->fetch_pct = st.kb ? (int)LM_MIN((uint64_t)st.got_kb * 100 / st.kb, (uint64_t)100) : 0;
            a->win.redraw = true;
        }
        if (st.done) {
            char text[600];
            const char *base = strrchr(st.path, '/');
            if (st.failed) {
                snprintf(text, sizeof(text), "%s: %s", a->fetch_what, st.msg);
            } else {
                snprintf(text, sizeof(text), tr("Saved %.120s in %s"), base ? base + 1 : st.path, a->dir);
            }
            cctv_arch_free(a->fetch);
            a->fetch = NULL;
            note(a, text);
        }
    }
}

static int arch_rows(const struct app *a) { return LM_MAX((a->win.bh - STAT_H - ROWS_Y - BAR_H) / ROW_H, 1); }
static int arch_w(const struct app *a) { return a->win.bw - WLRAIL_W; }

static struct wlsbar arch_bar(const struct app *a)
{
    return (struct wlsbar){ arch_w(a) - wlsbar_w() - 4, ROWS_Y, wlsbar_w(), arch_rows(a) * ROW_H, a->nshown, arch_rows(a), a->top };
}

static struct lm_rect arch_button(const struct app *a, int i)
{
    static const int wd[AB_N] = { 76, 76, 140, 76, 76 };
    int x = 8;
    for (int k = 0; k < i; k++)
        x += wd[k] + 6;
    return (struct lm_rect){ x, a->win.bh - STAT_H - BAR_H + 6, wd[i], 28 };
}

static void arch_scroll_to(struct app *a)
{
    int rows = arch_rows(a);
    if (a->sel < a->top)
        a->top = a->sel;
    if (a->sel >= a->top + rows)
        a->top = a->sel - rows + 1;
    a->top = LM_CLAMP(a->top, 0, LM_MAX(a->nshown - rows, 0));
}

static void arch_select(struct app *a, int to)
{
    a->sel = LM_CLAMP(to, 0, LM_MAX(a->nshown - 1, 0));
    arch_scroll_to(a);
    a->win.redraw = true;
}

static void arch_press_button(struct app *a, int b)
{
    if (b == AB_PREV)
        other_day(a, -1);
    else if (b == AB_NEXT)
        other_day(a, 1);
    else if (b == AB_MOTION) {
        a->motion_only = !a->motion_only;
        a->sel = 0;
        filter_files(a);
    } else if (b == AB_OPEN) {
        play_open(a);
    } else {
        save_file(a);
    }
}

static void paint_arch(struct app *a)
{
    struct wlwin *w = &a->win;
    int W = arch_w(a), rows = arch_rows(a);
    char text[300], day[40];
    strftime(day, sizeof(day), "%a %d.%m.%Y", &a->day);
    int moves = 0;
    for (int i = 0; i < a->nfiles; i++)
        moves += file_kind(&a->files[i]) == 'M' || file_kind(&a->files[i]) == 'A';
    if (a->loading)
        snprintf(text, sizeof(text), "%s  -  %s", a->cam[a->arch]->name, day);
    else
        snprintf(text, sizeof(text), tr("%s  -  %s  -  %d recordings, %d with movement"), a->cam[a->arch]->name, day, a->nfiles, moves);
    wlwin_fill(w, 0, 0, W, HEAD_H, lm_theme.bar);
    wlwin_text_bold(w, 10, (HEAD_H - LM_FONT_H) / 2, text, 1, lm_theme.text, W - 20);
    for (size_t i = 0; i < LM_ARRAY_LEN(COLUMN); i++)
        wlwin_text_bold(w, COLUMN[i].x, HEAD_H + (COL_H - LM_FONT_H) / 2, tr(COLUMN[i].name), 1, lm_theme.accent, W - COLUMN[i].x - 4);
    wlwin_fill(w, 8, ROWS_Y - 1, W - 16, 1, lm_theme.control);
    if (!a->nshown) {
        const char *why = a->loading || !a->nfiles ? a->arch_msg : tr("No movement was recorded on this day");
        centred(w, (struct lm_rect){ 0, ROWS_Y, W, rows * ROW_H }, why, lm_theme.text);
    }
    struct wlsbar bar = arch_bar(a);
    int rw = wlsbar_on(&bar) ? W - wlsbar_w() - 8 : W - 4;
    for (int r = 0; r < rows && a->top + r < a->nshown; r++) {
        int k = a->top + r, y = ROWS_Y + r * ROW_H;
        const struct dv_file *f = &a->files[a->shown[k]];
        char kind = file_kind(f);
        if (k == a->sel)
            wlwin_round_fill(w, 4, y + 1, rw - 4, ROW_H - 2, 6, lm_theme.accent);
        uint32_t ink = k == a->sel ? 0xffffff : lm_theme.text;
        snprintf(text, sizeof(text), "%.8s", strlen(f->begin) > 11 ? f->begin + 11 : f->begin);
        wlwin_text(w, COLUMN[0].x, y + 3, text, 1, ink, 0);
        struct tm b0 = { 0 }, e0 = { 0 };
        long secs = 0;
        if (sscanf(f->begin, "%*d-%*d-%d %d:%d:%d", &b0.tm_mday, &b0.tm_hour, &b0.tm_min, &b0.tm_sec) == 4 &&
            sscanf(f->end, "%*d-%*d-%d %d:%d:%d", &e0.tm_mday, &e0.tm_hour, &e0.tm_min, &e0.tm_sec) == 4)
            secs = (e0.tm_hour - b0.tm_hour) * 3600L + (e0.tm_min - b0.tm_min) * 60L + e0.tm_sec - b0.tm_sec + (e0.tm_mday != b0.tm_mday ? 86400L : 0);
        snprintf(text, sizeof(text), "%ld:%02ld", secs / 60, secs % 60);
        wlwin_text(w, COLUMN[1].x, y + 3, text, 1, ink, 0);
        wlwin_text(w, COLUMN[2].x, y + 3, kind_text(kind), 1, k == a->sel ? ink : kind == 'M' || kind == 'A' ? lm_theme.warn : lm_theme.text, 0);
        snprintf(text, sizeof(text), "%u.%u MB", f->kb / 1024, f->kb % 1024 * 10 / 1024);
        wlwin_text(w, COLUMN[3].x, y + 3, text, 1, ink, rw - COLUMN[3].x - 4);
    }
    wlsbar_paint(w, &bar, a->bar_held);
    static const char *const label[AB_N] = { N_("< Day"), N_("Day >"), N_("Movement only"), N_("Play"), N_("Save") };
    for (int i = 0; i < AB_N; i++) {
        struct lm_rect b = arch_button(a, i);
        uint32_t c = i == AB_MOTION ? (a->motion_only ? lm_theme.btn_amber_lit : lm_theme.btn_slate) : i >= AB_OPEN ? lm_theme.btn_green : lm_theme.btn_blue;
        wlwin_drop(w, b.x, b.y, b.w, b.h, lm_button_radius(b.h / 2), c);
        wlwin_text(w, b.x + (b.w - wlcard_text_w(tr(label[i]))) / 2, b.y + (b.h - LM_FONT_H) / 2 - 1, tr(label[i]), 1, lm_theme.on_colour, b.w - 4);
    }
}

static void arch_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlsbar bar = arch_bar(a);
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u == 0) {
            a->top = LM_CLAMP(a->top + (lm_fixed_to_double(args[2].f) > 0 ? 3 : -3), 0, LM_MAX(a->nshown - arch_rows(a), 0));
            a->win.redraw = true;
        }
        return;
    }
    if (op == LM_WL_POINTER_EVT_MOTION && a->bar_held) {
        a->top = wlsbar_drag(&bar, a->py, a->bar_grab);
        a->win.redraw = true;
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON || args[2].u != 272)
        return;
    if (args[3].u != 1) {
        a->bar_held = false;
        a->win.redraw = true;
        return;
    }
    int top = a->top, grab = 0, r = wlsbar_press(&bar, a->px, a->py, &top, &grab);
    if (r) {
        a->top = top;
        a->bar_held = r == 1;
        a->bar_grab = grab;
        a->win.redraw = true;
        return;
    }
    for (int i = 0; i < AB_N; i++) {
        struct lm_rect b = arch_button(a, i);
        if (a->px >= b.x && a->px < b.x + b.w && a->py >= b.y && a->py < b.y + b.h) {
            arch_press_button(a, i);
            return;
        }
    }
    int row = a->py >= ROWS_Y && a->px < arch_w(a) ? (int)((a->py - ROWS_Y) / ROW_H) : -1;
    if (row < 0 || row >= arch_rows(a) || a->top + row >= a->nshown)
        return;
    int k = a->top + row;
    int64_t now = now_ms();
    bool again = k == a->click_row && now - a->click_ms <= lm_metrics.double_click_ms;
    a->click_row = k;
    a->click_ms = again ? 0 : now;
    arch_select(a, k);
    if (again)
        play_open(a);
}

static void arch_key(struct app *a, uint32_t ks)
{
    if (ks == LM_KS_Up || ks == LM_KS_Down)
        arch_select(a, a->sel + (ks == LM_KS_Up ? -1 : 1));
    else if (ks == LM_KS_Page_Up || ks == LM_KS_Page_Down)
        arch_select(a, a->sel + (ks == LM_KS_Page_Up ? -1 : 1) * arch_rows(a));
    else if (ks == LM_KS_Home || ks == LM_KS_End)
        arch_select(a, ks == LM_KS_Home ? 0 : a->nshown - 1);
    else if (ks == LM_KS_Left || ks == LM_KS_Right)
        other_day(a, ks == LM_KS_Left ? -1 : 1);
    else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
        play_open(a);
    else if (ks == 's' || ks == 'S')
        save_file(a);
    else if (ks == 'f' || ks == 'F')
        arch_press_button(a, AB_MOTION);
    else if (ks == 'r' || ks == 'R')
        load_day(a);
    else if (ks == 'o' || ks == 'O')
        open_folder(a);
    else if (ks == 'm' || ks == 'M')
        toggle_sound(a);
    else if (ks == 'a' || ks == 'A')
        arch_close(a);
    else if (ks == LM_KS_Escape) {
        if (a->fetch) {
            cctv_arch_free(a->fetch);
            a->fetch = NULL;
            note(a, tr("Stopped"));
        } else {
            arch_close(a);
        }
    }
}

/* ---- the recording that is watched ---- */

enum { PB_LIST, PB_PAUSE, PB_SAVE, PB_N };

static struct lm_rect play_button(const struct app *a, int i)
{
    return (struct lm_rect){ 8 + i * 82, a->win.bh - STAT_H - BAR_H + 6, 76, 28 };
}

static struct lm_rect play_area(const struct app *a)
{
    return (struct lm_rect){ 0, HEAD_H, arch_w(a), LM_MAX(a->win.bh - STAT_H - HEAD_H - BAR_H, 1) };
}

/* The strip that shows the place (and takes a click). */
static struct lm_rect play_bar(const struct app *a)
{
    int x = 8 + PB_N * 82 + 8;
    return (struct lm_rect){ x, a->win.bh - STAT_H - BAR_H + 12, LM_MAX(arch_w(a) - x - 130, 20), 16 };
}

static void paint_play(struct app *a)
{
    struct wlwin *w = &a->win;
    struct playback *p = a->play;
    struct cam *c = &p->cam;
    int W = arch_w(a);
    struct lm_rect area = play_area(a), bar = play_bar(a);
    wlwin_fill(w, area.x, area.y, area.w, area.h, 0x0a0c0f);
    pthread_mutex_lock(&c->lock);
    c->box_w = area.w * wlwin_scale(w);
    c->box_h = area.h * wlwin_scale(w);
    bool have = c->px && c->w > 0, paused = p->paused, ended = p->ended, failed = p->failed;
    long long pos = p->pos_ms, len = p->length_ms;
    char msg[240];
    snprintf(msg, sizeof(msg), "%s", c->msg);
    if (have) {
        double asp = (double)c->w / c->h;
        int pw = LM_MAX(1, (int)(LM_MIN((double)area.w, area.h * asp) + 0.5)), ph = LM_CLAMP((int)(pw / asp + 0.5), 1, area.h);
        wlwin_blit(w, area.x + (area.w - pw) / 2, area.y + (area.h - ph) / 2, pw, ph, c->px, c->w, c->h, c->w);
    }
    pthread_mutex_unlock(&c->lock);
    if (failed) {
        char text[300];
        snprintf(text, sizeof(text), tr("%s  -  Space: try again"), msg);
        if (have)
            chip(w, 8, area.y + area.h - 32, text, area.w - 16, lm_theme.error);
        else
            centred(w, area, text, 0xff9a8f);
    } else if (!have) {
        centred(w, area, tr("Asking the camera..."), 0xc8ccd2);
    }
    char text[300], clock[16];
    time_t when = (time_t)(p->begin + pos / 1000);
    struct tm t;
    gmtime_r(&when, &t);
    strftime(clock, sizeof(clock), "%H:%M:%S", &t);
    snprintf(text, sizeof(text), "%s  -  %.10s %s  -  %s", c->name, p->file.begin, clock, kind_text(file_kind(&p->file)));
    wlwin_fill(w, 0, 0, W, HEAD_H, lm_theme.bar);
    wlwin_text_bold(w, 10, (HEAD_H - LM_FONT_H) / 2, text, 1, lm_theme.text, W - 20);
    const char *label[PB_N] = { N_("< List"), paused || ended || failed ? N_("Play") : N_("Pause"), N_("Save") };
    for (int i = 0; i < PB_N; i++) {
        struct lm_rect b = play_button(a, i);
        uint32_t col = i == PB_LIST ? lm_theme.btn_blue : i == PB_PAUSE ? lm_theme.btn_green : lm_theme.btn_slate;
        wlwin_drop(w, b.x, b.y, b.w, b.h, lm_button_radius(b.h / 2), col);
        wlwin_text(w, b.x + (b.w - wlcard_text_w(tr(label[i]))) / 2, b.y + (b.h - LM_FONT_H) / 2 - 1, tr(label[i]), 1, lm_theme.on_colour, b.w - 4);
    }
    wlwin_round_fill(w, bar.x, bar.y + 5, bar.w, 6, 3, lm_theme.control);
    int done = len > 0 ? (int)((long long)bar.w * pos / len) : 0;
    if (done > 0)
        wlwin_round_fill(w, bar.x, bar.y + 5, LM_CLAMP(done, 6, bar.w), 6, 3, lm_theme.accent);
    wlwin_round_fill(w, bar.x + LM_CLAMP(done - 7, 0, bar.w - 14), bar.y + 1, 14, 14, 7, lm_theme.accent);
    snprintf(text, sizeof(text), "%lld:%02lld / %lld:%02lld", pos / 60000, pos / 1000 % 60, len / 60000, len / 1000 % 60);
    wlwin_text(w, bar.x + bar.w + 12, bar.y, text, 1, lm_theme.text, W - bar.x - bar.w - 16);
}

static void play_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    if (op != LM_WL_POINTER_EVT_BUTTON || args[2].u != 272 || args[3].u != 1)
        return;
    for (int i = 0; i < PB_N; i++) {
        struct lm_rect b = play_button(a, i);
        if (a->px >= b.x && a->px < b.x + b.w && a->py >= b.y && a->py < b.y + b.h) {
            if (i == PB_LIST)
                play_close(a);
            else if (i == PB_PAUSE)
                play_pause(a);
            else
                save_file(a);
            return;
        }
    }
    struct lm_rect bar = play_bar(a), area = play_area(a);
    if (a->px >= bar.x - 4 && a->px < bar.x + bar.w + 4 && a->py >= bar.y - 6 && a->py < bar.y + bar.h + 6)
        play_seek(a, (long long)(LM_CLAMP((a->px - bar.x) / bar.w, 0.0, 1.0) * (double)a->play->length_ms));
    else if (a->px >= area.x && a->px < area.x + area.w && a->py >= area.y && a->py < area.y + area.h)
        play_pause(a);
}

static void play_key(struct app *a, uint32_t ks)
{
    if (ks == ' ' || ks == 'k' || ks == 'K')
        play_pause(a);
    else if (ks == LM_KS_Left || ks == LM_KS_Right)
        play_jump(a, ks == LM_KS_Left ? -PLAY_STEP_MS : PLAY_STEP_MS);
    else if (ks == LM_KS_Page_Up || ks == LM_KS_Page_Down)
        play_jump(a, ks == LM_KS_Page_Up ? -60000 : 60000);
    else if (ks == LM_KS_Home)
        play_seek(a, 0);
    else if (ks == 's' || ks == 'S')
        save_file(a);
    else if (ks == 'm' || ks == 'M')
        toggle_sound(a);
    else if (ks == 'o' || ks == 'O')
        open_folder(a);
    else if (ks == 'a' || ks == 'A')
        arch_close(a);
    else if (ks == LM_KS_Escape || ks == LM_KS_BackSpace) {
        if (a->fetch) {
            cctv_arch_free(a->fetch);
            a->fetch = NULL;
            note(a, tr("Stopped"));
        } else {
            play_close(a);
        }
    }
}

static void form_open(struct app *a, int cam, bool removing);

static void tv_menu_pick(struct app *a, int index);

static void menu_event(struct wlwin *w, int index)
{
    struct app *a = w->data;
    if (a->tv_menu_open) {
        tv_menu_pick(a, index);
        return;
    }
    int menu = a->menu;
    a->menu = MENU_NONE;
    w->redraw = true;
    if (menu == MENU_FIELD) {
        cctvform_menu(&a->form, &a->clip, index);
        return;
    }
    if (menu == MENU_NONE || index < 0 || index >= (int)LM_ARRAY_LEN(a->menu_do) || (menu != MENU_CAM && a->menu_cam != a->single))
        return;
    int d = a->menu_do[index];
    if (menu == MENU_CAM) {
        if (d == DO_ADD)
            form_open(a, -1, false);
        else if ((d == DO_EDIT || d == DO_REMOVE) && a->menu_cam >= 0 && a->menu_cam < a->n)
            form_open(a, a->menu_cam, d == DO_REMOVE);
        return;
    }
    if (menu == MENU_ASOUND || menu == MENU_ASCENE || menu == MENU_AAFTER) {
        if (d >= DO_PICK_PAGE)
            pick_menu(a, menu == MENU_ASOUND ? DO_ASOUND : menu == MENU_ASCENE ? DO_ASCENE : DO_AAFTER, d - DO_PICK_PAGE);
        else if (d >= DO_PICK)
            pick_want(a, a->menu_cam, menu, d - DO_PICK);
        return;
    }
}

/* The camera shown alone is asked for its settings once it shows a picture; what the steering has to say goes to the status line. */
static void watch_steering(struct app *a)
{
    if (a->single >= 0 && !a->cam[a->single]->asked && steer(a, a->single)) {
        cctv_ctl_query(a->cam[a->single]->ctl);
        a->cam[a->single]->asked = true;
    }
    for (int i = 0; i < a->n; i++) {
        struct cam *c = a->cam[i];
        if (!c->ctl)
            continue;
        struct cctv_view v;
        cctv_ctl_view(c->ctl, &v);
        if (v.serial == c->view.serial)
            continue;
        for (int n = 1; n <= CCTV_POSITIONS; n++)
            if (v.stored[n] != c->view.stored[n])
                position_taken(a, i, n);        /* the picture that was taken with the order becomes the position's */
        bool new_word = v.said != c->view.said && v.msg[0];
        c->view = v;
        a->win.redraw = true;
        if (new_word) {
            char text[600];
            snprintf(text, sizeof(text), "%s: %s", c->name, v.msg);
            note(a, text);
        }
    }
}

/* The pad in the corner of the picture of a camera shown alone: its middle, false when there is none. */
#define PAD_R 54

static bool pad_centre(struct app *a, int *cx, int *cy)
{
    if (a->single < 0 || a->arch >= 0 || a->setup_open || a->path_open)
        return false;
    struct cam *c = a->cam[a->single];
    if (c->pic.w < 200 || c->pic.h < 150 || !is_live(c))
        return false;
    *cx = c->pic.x + c->pic.w - PAD_R - 10;
    *cy = c->pic.y + c->pic.h - PAD_R - 10;
    struct pos_layout L;
    if (pos_layout(a, &L))                  /* (the pad makes room for the positions) */
        *cy = LM_MAX(LM_MIN(*cy, L.all.y - PAD_R - 8), c->tile.y + PAD_R + 40);
    struct talk_layout T;
    if (talk_layout(a, &T))
        *cy = LM_MAX(LM_MIN(*cy, T.all.y - PAD_R - 8), c->tile.y + PAD_R + 40);
    return true;
}

/* 0..3 = an arrow of the pad, -2 = elsewhere on the pad, -1 = not on it. */
static int pad_at(struct app *a, double x, double y)
{
    int cx, cy;
    if (!pad_centre(a, &cx, &cy) || (x - cx) * (x - cx) + (y - cy) * (y - cy) > PAD_R * PAD_R)
        return -1;
    double dx = x - cx, dy = y - cy;
    if (dx * dx + dy * dy < 12 * 12)
        return -2;
    return fabs(dx) > fabs(dy) ? (dx < 0 ? 2 : 3) : (dy < 0 ? 0 : 1);
}

static void paint_pad(struct app *a)
{
    struct wlwin *w = &a->win;
    int cx, cy;
    if (!pad_centre(a, &cx, &cy))
        return;
    wlwin_round_fill(w, cx - PAD_R, cy - PAD_R, 2 * PAD_R, 2 * PAD_R, PAD_R, 0x101418);
    static const int at[4][2] = { { 0, -33 }, { 0, 33 }, { -33, 0 }, { 33, 0 } };
    for (int d = 0; d < 4; d++) {
        int x = cx + at[d][0], y = cy + at[d][1];
        bool on = a->moving == a->single && a->move_dir == d;
        wlwin_drop(w, x - 17, y - 17, 34, 34, lm_button_radius(17), on ? lm_theme.btn_blue_lit : lm_theme.btn_slate);
        for (int i = 0; i < 7; i++) {       /* an arrow head, a line at a time */
            if (d < 2)
                wlwin_fill(w, x - i - 1, y + (d == 0 ? i - 4 : 3 - i), 2 * i + 2, 1, 0xffffff);
            else
                wlwin_fill(w, x + (d == 2 ? i - 4 : 3 - i), y - i - 1, 1, 2 * i + 2, 0xffffff);
        }
    }
}

static void speaker_icon(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_fill(w, cx - 7, cy - 3, 4, 7, c);
    for (int i = 0; i < 5; i++)
        wlwin_fill(w, cx - 3 + i, cy - 3 - i, 1, 7 + 2 * i, c);
    wlwin_fill(w, cx + 4, cy - 3, 2, 7, c);
    wlwin_fill(w, cx + 7, cy - 6, 1, 13, c);
}

static void mic_icon(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_round_fill(w, cx - 4, cy - 9, 9, 14, 4, c);           /* the microphone */
    wlwin_fill(w, cx - 7, cy - 2, 2, 5, c);                     /* the stand around it */
    wlwin_fill(w, cx + 6, cy - 2, 2, 5, c);
    wlwin_fill(w, cx - 6, cy + 3, 13, 2, c);
    wlwin_fill(w, cx, cy + 5, 1, 4, c);
    wlwin_fill(w, cx - 4, cy + 8, 9, 2, c);
}

static void gear_icon(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_fill(w, cx - 2, cy - 9, 4, 18, c);                    /* the teeth: a cross and its corners */
    wlwin_fill(w, cx - 9, cy - 2, 18, 4, c);
    for (int dx = -1; dx <= 1; dx += 2)
        for (int dy = -1; dy <= 1; dy += 2)
            wlwin_round_fill(w, cx + dx * 5 - 2, cy + dy * 5 - 2, 5, 5, 1, c);
    wlwin_round_fill(w, cx - 6, cy - 6, 12, 12, 6, c);
    wlwin_round_fill(w, cx - 3, cy - 3, 6, 6, 3, bg);
}

/* ---- the window ---- */

/* the left rail chooses what is shown, the right one does things with it */
enum { B_ALL, B_CAM0, B_ADD = B_CAM0 + MAX_CAMS, B_FOLDER, B_SHARE, B_AGAIN, B_HELP, B_TV, B_COUNT };   /* (B_TV is painted under B_ADD: the bottom ones are laid out apart) */
/* (the last four have no button any more: their keys remain) */
enum { S_SHOT, S_REC, S_SOUND, S_TALK, S_POS, S_ARCH, S_MORE, S_FOLDER, S_SHARE, S_NIGHT, S_ALARM, S_COUNT };
_Static_assert(B_COUNT <= WLRAIL_MAX && S_COUNT <= WLRAIL_MAX, "the rails hold the buttons");

static void share_icon(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_fill(w, cx - 7, cy + 1, 2, 7, c);                     /* the tray */
    wlwin_fill(w, cx + 6, cy + 1, 2, 7, c);
    wlwin_fill(w, cx - 7, cy + 6, 15, 2, c);
    wlwin_fill(w, cx - 1, cy - 5, 3, 10, c);                    /* the arrow out of it */
    for (int i = 0; i < 5; i++)
        wlwin_fill(w, cx - i, cy - 9 + i, 2 * i + 1, 1, c);
}

static void card_icon(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 6, cy - 8, 12, 16, 3, c);
    for (int i = 0; i < 3; i++)
        wlwin_fill(w, cx - 3 + 3 * i, cy - 6, 2, 4, bg);
}

static void plus_icon(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_round_fill(w, cx - 7, cy - 1, 15, 3, 1, c);
    wlwin_round_fill(w, cx - 1, cy - 7, 3, 15, 1, c);
}

/* a screen with waves coming into its corner: show on a TV */
static void tv_icon(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 10, cy - 8, 20, 16, 3, c);
    wlwin_round_fill(w, cx - 8, cy - 6, 16, 12, 2, bg);
    wlwin_fill(w, cx - 11, cy - 1, 13, 10, bg);
    wlwin_round_fill(w, cx - 10, cy + 5, 4, 4, 2, c);
    for (int k = 0; k <= 7; k++) {                              /* two quarter circles, of radius 7 and 11 */
        static const int s7[8] = { 0, 2, 3, 5, 6, 6, 7, 7 }, s11[8] = { 0, 2, 5, 7, 8, 10, 11, 11 };
        wlwin_fill(w, cx - 10 + s7[k], cy + 7 - s7[7 - k], 2, 2, c);
        wlwin_fill(w, cx - 10 + s11[k], cy + 7 - s11[7 - k], 2, 2, c);
    }
}

static void rail(struct app *a, struct wlrail *L)
{
    static char num[MAX_CAMS][4];
    memset(L, 0, sizeof(*L));
    L->y1 = a->win.bh > 0 ? a->win.bh - STAT_H : 400;
    L->n = B_COUNT;
    L->it[B_ALL] = (struct wlrail_item){ .tip = tr("All cameras (Esc)"), .icon = wlrail_ic_panes, .base = lm_theme.btn_blue, .lite = lm_theme.btn_blue_lit,
                                         .show = true, .lit = a->single < 0, .idle = !a->n };
    for (int i = 0; i < MAX_CAMS; i++) {
        snprintf(num[i], sizeof(num[i]), "%d", i + 1);
        L->it[B_CAM0 + i] = (struct wlrail_item){ .tip = i < a->n ? a->cam[i]->name : NULL, .text = num[i], .base = lm_theme.btn_teal, .lite = lm_theme.btn_teal_lit,
                                                  .show = i < a->n, .lit = a->single == i, .gap = i == 0 };
    }
    L->it[B_ADD] = (struct wlrail_item){ .tip = a->n < MAX_CAMS ? tr("Add a camera (+)") : tr("The list is full"), .icon = plus_icon, .base = lm_theme.btn_green,
                                         .lite = lm_theme.btn_green_lit, .show = true, .gap = true, .idle = a->n >= MAX_CAMS };
    L->it[B_FOLDER] = (struct wlrail_item){ .tip = tr("Open the folder (O)"), .icon = wlrail_ic_open, .base = lm_theme.btn_slate, .lite = lm_theme.btn_slate_lit,
                                            .show = true, .bottom = true };
    L->it[B_SHARE] = (struct wlrail_item){ .tip = a->share_pid > 0 ? tr("Making the copy for sharing...") : tr("Share the last clip: a copy for Facebook & co (H)"),
                                           .icon = share_icon, .base = lm_theme.btn_green, .lite = lm_theme.btn_green_lit, .show = true, .bottom = true,
                                           .lit = a->share_pid > 0 };
    L->it[B_HELP] = (struct wlrail_item){ .tip = tr("Help (F1)"), .text = "?", .base = lm_theme.btn_blue, .lite = lm_theme.btn_blue_lit, .show = true,
                                          .bottom = true, .lit = a->help_open };
    static char tvtip[200];
    if (a->tv_pid)
        snprintf(tvtip, sizeof(tvtip), tr("%s is on %s"), a->tv_cam, a->tv_on.name);
    else
        snprintf(tvtip, sizeof(tvtip), a->single >= 0 && a->arch < 0 ? tr("Show on a TV") : tr("Show on a TV: one camera alone"));
    L->it[B_TV] = (struct wlrail_item){ .tip = a->tv_menu_open ? NULL : tvtip, .icon = tv_icon, .base = lm_theme.btn_purple, .lite = lm_theme.btn_purple_lit,
                                        .show = a->n > 0, .lit = a->tv_pid != 0, .idle = !a->tv_pid && (a->single < 0 || a->arch >= 0) };
    bool lost = false;                      /* "Connect again" shows only while there is something to connect again */
    for (int k = 0; k < a->n; k++) {
        pthread_mutex_lock(&a->cam[k]->lock);
        lost |= a->cam[k]->state == ST_REFUSED || a->cam[k]->state == ST_RETRY;
        pthread_mutex_unlock(&a->cam[k]->lock);
    }
    L->it[B_AGAIN] = (struct wlrail_item){ .tip = tr("Connect again (R)"), .icon = wlrail_ic_swap, .base = lm_theme.btn_amber, .lite = lm_theme.btn_amber_lit,
                                           .show = lost, .bottom = true, .idle = !a->n };
}

static void side_rail(struct app *a, struct wlrail *S)
{
    memset(S, 0, sizeof(*S));
    S->x = a->win.inx + a->win.bw - WLRAIL_W;           /* (in window pixels) */
    S->y1 = a->win.bh > 0 ? a->win.bh - STAT_H : 400;
    S->n = S_COUNT;
    bool recording = false;
    for (int i = 0; i < a->n; i++)
        recording |= a->cam[i]->rec && (a->single < 0 || a->single == i);
    bool one = a->single >= 0, arch = a->arch >= 0, live_one = one && !arch, hear = one && (!arch || a->play);
    S->it[S_SHOT] = (struct wlrail_item){ .tip = tr("Save a picture (S)"), .icon = wlrail_ic_camera, .base = lm_theme.btn_green, .lite = lm_theme.btn_green_lit,
                                          .show = true, .idle = !a->n || arch };
    S->it[S_REC] = (struct wlrail_item){ .tip = recording ? tr("Stop recording (V)") : tr("Record (V)"), .icon = wlrail_ic_rec, .base = lm_theme.btn_red,
                                         .lite = lm_theme.btn_red_lit, .show = true, .lit = recording, .idle = !a->n || arch };
    S->it[S_SOUND] = (struct wlrail_item){ .tip = !one ? tr("Sound (M): one camera alone") : a->sound ? tr("Sound off (M)") : tr("Sound on (M)"), .icon = speaker_icon,
                                           .base = lm_theme.btn_purple, .lite = lm_theme.btn_purple_lit, .show = true, .lit = a->sound && hear, .idle = !hear };
    S->it[S_TALK] = (struct wlrail_item){ .tip = one ? (a->talk ? tr("Talking to the camera: it hears the microphone (T)") : tr("Talk to the camera and set its loudspeaker (T)"))
                                                      : tr("Talk (T): one camera alone"),
                                          .icon = mic_icon, .base = lm_theme.btn_purple, .lite = lm_theme.btn_purple_lit, .show = true, .gap = true,
                                          .lit = a->talk_open && live_one, .idle = !live_one };
    S->it[S_POS] = (struct wlrail_item){ .tip = one ? tr("Positions (P)") : tr("Positions (P): one camera alone"), .icon = wlrail_ic_home, .base = lm_theme.btn_teal,
                                         .lite = lm_theme.btn_teal_lit, .show = true, .lit = a->pos_open && live_one, .idle = !live_one };
    S->it[S_ARCH] = (struct wlrail_item){ .tip = !one ? tr("Recordings (A): one camera alone") : arch ? tr("Back to the live picture (A)") : tr("Recordings on the card (A)"),
                                          .icon = card_icon, .base = lm_theme.btn_rose, .lite = lm_theme.btn_rose_lit, .show = true, .lit = arch, .idle = !one };
    S->it[S_MORE] = (struct wlrail_item){ .tip = one ? tr("Settings: picture, detection, alarms, arrivals, people (C)") : tr("Settings (C): one camera alone"),
                                          .icon = gear_icon, .base = lm_theme.btn_slate, .lite = lm_theme.btn_slate_lit, .show = true, .gap = true,
                                          .lit = a->setup_open && !arch, .idle = !one || arch };
}

/* Where the tiles go: all cameras in the arrangement that makes the pictures largest, or one alone. */
static void layout(struct app *a)
{
    int W = a->win.bw - WLRAIL_W, H = a->win.bh - STAT_H;
    for (int i = 0; i < a->n; i++)
        a->cam[i]->tile = a->cam[i]->pic = (struct lm_rect){ 0, 0, 0, 0 };
    if (!a->n || a->arch >= 0 || W < 2 * GAP + 16 || H < 2 * GAP + 16)
        return;
    int shown = a->single >= 0 ? 1 : a->n, cols = 1;
    double best = 0;
    for (int k = 1; k <= shown; k++) {
        int rows = (shown + k - 1) / k;
        double tw = (W - GAP * (k + 1.0)) / k, th = (H - GAP * (rows + 1.0)) / rows, pw = LM_MIN(tw, th * 4 / 3);
        if (pw > best) {
            best = pw;
            cols = k;
        }
    }
    int rows = (shown + cols - 1) / cols, tw = (W - GAP * (cols + 1)) / cols, th = (H - GAP * (rows + 1)) / rows;
    for (int k = 0; k < shown; k++) {
        struct cam *c = a->cam[a->single >= 0 ? a->single : k];
        c->tile = (struct lm_rect){ GAP + (k % cols) * (tw + GAP), GAP + (k / cols) * (th + GAP), tw, th };
        pthread_mutex_lock(&c->lock);
        double asp = c->w > 0 && c->h > 0 ? (double)c->w / c->h : 4.0 / 3.0;
        int sharp = a->single >= 0 && a->zoom > 1 ? 8 : 1;      /* zoomed: all the pixels the stream has (output_size stops there) */
        c->box_w = tw * wlwin_scale(&a->win) * sharp;
        c->box_h = th * wlwin_scale(&a->win) * sharp;
        pthread_mutex_unlock(&c->lock);
        int pw = LM_MAX(1, (int)(LM_MIN((double)tw, th * asp) + 0.5)), ph = LM_MAX(1, (int)(pw / asp + 0.5));
        ph = LM_MIN(ph, th);
        c->pic = (struct lm_rect){ c->tile.x + (tw - pw) / 2, c->tile.y + (th - ph) / 2, pw, ph };
    }
}

static void chip(struct wlwin *w, int x, int y, const char *text, int max_w, uint32_t dot)
{
    int pad = dot ? 22 : 10, tw = LM_MIN(wlcard_text_w(text) + pad + 10, max_w);
    if (tw < 40)
        return;
    wlwin_round_fill(w, x, y, tw, 24, 12, 0x101418);
    if (dot)
        wlwin_round_fill(w, x + 8, y + 8, 8, 8, 4, dot);
    wlwin_text(w, x + pad, y + 4, text, 1, 0xf0f2f5, tw - pad - 6);
}

/* Words in lines, in the middle of a rectangle. */
static void centred(struct wlwin *w, struct lm_rect r, const char *text, uint32_t color)
{
    char line[240];
    int per = LM_CLAMP((r.w - 24) / LM_FONT_W, 8, (int)sizeof(line) - 1);
    const char *lines[8];
    int len[8], n = 0;
    for (const char *p = text; *p && n < 8;) {
        int l = (int)strlen(p);
        if (l > per) {
            l = per;
            while (l > per / 2 && p[l] != ' ')
                l--;
        }
        lines[n] = p;
        len[n++] = l;
        p += l;
        while (*p == ' ')
            p++;
    }
    int y = r.y + (r.h - n * (LM_FONT_H + 2)) / 2;
    for (int i = 0; i < n; i++) {
        snprintf(line, sizeof(line), "%.*s", len[i], lines[i]);
        wlwin_text(w, r.x + (r.w - wlcard_text_w(line)) / 2, y + i * (LM_FONT_H + 2), line, 1, color, r.w - 8);
    }
}

/* ---- the settings ---------------------------------------------------------------------------------------------------------- */

/* One card with a page for each matter. What is on a page is made anew whenever it is wanted (painting, the pointer, the dump): rows with a name at the
 * left and buttons beside it, lines of text under them. A button's number tells what it does; the camera's own settings keep their SU_ numbers. */
enum { SE_NIGHT = 20, SE_LAMP = 30, SE_NOTIFY = 40, SE_RECORD, SE_SOUND, SE_SCENE, SE_AFTER, SE_NIGHTLAMP, SE_HOME, SE_PATH = 50, SE_PATH_OFF, SE_WAY, SE_EDIT = 60, SE_REMOVE,
       SE_PFOLDER = 70, SE_PSOUND = 90, SE_PMORE = 110, SE_PADD = 130, SE_VOLUME = 140, SE_TAB = 200 };

#define SET_ITEMS 48
#define SET_ROWS 20
#define SET_TABS_W 118
#define SET_LABEL 92
#define SET_BTN 24

static const char *const SET_PAGE[PG_N] = { N_("Picture"), N_("Detection"), N_("Alarms"), N_("Arrivals"), N_("People"), N_("Camera") };

struct set_item {
    int id;
    struct lm_rect r;
    char label[56];
    bool lit, can;
};

struct set_view {
    struct wlcard card;
    struct lm_rect tab[PG_N];
    int n, nrow, nnote;
    struct set_item item[SET_ITEMS];
    struct { int y; char text[48]; } row[SET_ROWS];
    struct { int y; char text[100]; } note[8];
    int x, right, cx, y;                    /* where the next button goes */
    struct lm_rect vol;                     /* the loudspeaker's slider (w 0 = not on this page): the track's row */
    int volume;                             /* what the camera has, -1 = none or not known yet */
    bool vol_known;
};

#define SET_VOL_W 260

static void set_row(struct set_view *v, const char *name)
{
    if (v->nrow >= SET_ROWS)
        return;
    if (v->cx > v->x || v->nrow)
        v->y += SET_BTN + 8;
    v->cx = v->x;
    v->row[v->nrow].y = v->y;
    snprintf(v->row[v->nrow++].text, sizeof(v->row[0].text), "%s", name);
}

static void set_button(struct set_view *v, int id, const char *label, bool lit, bool can)
{
    if (v->n >= SET_ITEMS)
        return;
    struct set_item *it = &v->item[v->n++];
    it->id = id;
    snprintf(it->label, sizeof(it->label), "%s", tr(label));
    it->lit = lit;
    it->can = can;
    int w = LM_MIN(LM_MAX(wlcard_text_w(it->label) + 24, 66), v->right - v->x);
    if (v->cx > v->x && v->cx + w > v->right) {            /* no room: the row goes on below */
        v->cx = v->x;
        v->y += SET_BTN + 4;
    }
    it->r = (struct lm_rect){ v->cx, v->y, w, SET_BTN };
    v->cx += w + 6;
}

/* A line of text under what is there, broken where it is too long. */
static void set_note(struct set_view *v, const char *text)
{
    if (!v->nnote)
        v->y += SET_BTN + 14;
    int room = v->right - v->card.x - WLCARD_PAD - SET_TABS_W - 12;
    while (*text && v->nnote < 8) {
        char line[100];
        size_t take = 0, fits = 0;
        while (text[take]) {
            size_t end = take;
            while (text[end] == ' ')
                end++;
            while (text[end] && text[end] != ' ')
                end++;
            if (end >= sizeof(line))
                break;
            memcpy(line, text, end);
            line[end] = 0;
            if (fits && wlcard_text_w(line) > room)
                break;
            take = fits = end;
        }
        if (!fits)
            break;
        v->note[v->nnote].y = v->y;
        snprintf(v->note[v->nnote++].text, sizeof(v->note[0].text), "%.*s", (int)fits, text);
        v->y += LM_FONT_H + 5;
        text += fits;
        while (*text == ' ')
            text++;
    }
}

static void set_sound_button(struct set_view *v, int id, const char *sound, bool can)
{
    char label[56];
    snprintf(label, sizeof(label), tr("Sound: %.30s..."), sound[0] ? tr(sound) : tr("none"));
    set_button(v, id, label, sound[0] != 0, can);
}

static void set_scene_button(const struct app *a, struct set_view *v, int id, const char *what, const char *scene, bool can)
{
    char label[56];
    snprintf(label, sizeof(label), "%s: %.26s...", what, scene_name(a, scene));
    set_button(v, id, label, scene[0] != 0, can);
}

static void set_camera_item(const struct app *a, const struct cctv_view *cv, struct set_view *v, int i)
{
    char label[32];
    bool lit, can;
    setup_item(a, cv, i, label, sizeof(label), &lit, &can);
    set_button(v, i, label, lit, can && a->cam[a->single]->ctl);
}

static const struct { int value; bool lamp; const char *text; } NIGHT[] = {
    { CCTV_NIGHT_AUTO, false, N_("Automatic") }, { CCTV_NIGHT_INFRARED, true, N_("Infrared") }, { CCTV_NIGHT_LAMP, true, N_("Colour, with the lamp") },
    { CCTV_NIGHT_SMART, true, N_("Smart: lamp on movement") }, { CCTV_NIGHT_COLOUR, false, N_("Always colour") }, { CCTV_NIGHT_GREY, false, N_("Black and white") } };

static bool settings_view(const struct app *a, struct set_view *v)
{
    if (!a->setup_open || a->single < 0 || a->arch >= 0)
        return false;
    memset(v, 0, sizeof(*v));
    v->card.w = LM_MIN(660, a->win.bw - 16);
    v->card.h = LM_MIN(430, a->win.bh - 16);
    wlcard_center(&a->win, &v->card);
    int top = v->card.y + WLCARD_TITLE_H + 8;
    for (int i = 0; i < PG_N; i++)
        v->tab[i] = (struct lm_rect){ v->card.x + WLCARD_PAD, top + i * 30, SET_TABS_W - 10, 26 };
    int left = v->card.x + WLCARD_PAD + SET_TABS_W + 4;
    v->x = v->cx = left + SET_LABEL;
    v->right = v->card.x + v->card.w - WLCARD_PAD;
    v->y = top + 1;

    const struct cam *c = a->cam[a->single];
    const struct cctv_want *wt = &a->want[a->single];
    struct cctv_view cv = { 0 };
    if (c->ctl)
        cctv_ctl_view(c->ctl, &cv);
    /* (a camera that shows no picture is not given to the watcher: its login is not known to be good) */
    bool watch = cctv_wanted(wt) || is_live((struct cam *)c);
    switch (a->set_page) {
    case PG_PICTURE:
        set_row(v, tr("Picture"));
        set_camera_item(a, &cv, v, SU_FLIP);
        set_camera_item(a, &cv, v, SU_MIRROR);
        if (cv.known && cv.night >= 0) {
            set_row(v, tr("Night"));
            for (int k = 0; k < (int)LM_ARRAY_LEN(NIGHT); k++)
                if (!NIGHT[k].lamp || cv.lamp[0])
                    set_button(v, SE_NIGHT + k, NIGHT[k].text, cv.night == NIGHT[k].value, true);
        }
        if (cv.known && cv.lamp[0]) {
            set_row(v, tr("Lamp"));
            for (int k = 0; k < (int)LM_ARRAY_LEN(LAMP); k++)
                set_button(v, SE_LAMP + k, LAMP[k].text, !strcmp(cv.lamp, LAMP[k].mode), true);
        }
        if (!cv.known)
            set_note(v, c->ctl ? tr("Asking the camera...") : tr("The camera shows no picture: it cannot be asked."));
        else
            set_note(v, tr("These are written into the camera itself."));
        break;
    case PG_DETECTION:
        set_row(v, tr("Detection"));
        set_camera_item(a, &cv, v, SU_MOTION);
        set_camera_item(a, &cv, v, SU_PERSON);
        set_camera_item(a, &cv, v, SU_TRACK);
        set_row(v, tr("Sensitivity"));
        for (int i = SU_LOW; i <= SU_HIGH; i++)
            set_camera_item(a, &cv, v, i);
        set_note(v, tr("What the camera itself notices. Person works only with Movement on."));
        break;
    case PG_ALARMS:
        set_row(v, tr("On an alarm"));
        set_button(v, SE_NOTIFY, tr("Notification"), wt->notify, watch);
        set_button(v, SE_RECORD, tr("Record"), wt->record, watch);
        set_row(v, tr("Sound"));
        set_sound_button(v, SE_SOUND, wt->sound, watch);
        set_row(v, tr("Smart home"));
        set_scene_button(a, v, SE_SCENE, tr("Scene"), wt->scene, watch);
        set_row(v, tr("When quiet"));
        set_scene_button(a, v, SE_AFTER, tr("Scene"), wt->after, watch);
        if ((cv.known && cv.lamp[0]) || wt->lamp) {
            set_row(v, tr("At night"));
            set_button(v, SE_NIGHTLAMP, tr("Lamp on for a person"), wt->lamp, watch || wt->lamp);
        }
        if (wt->mail[0]) {
            set_row(v, tr("Home"));
            set_button(v, SE_HOME, tr("I am home: no mails"), cctv_home(a->conf), true);
        }
        set_note(v, tr("These happen when the camera itself notices movement or a person, also when this window is closed."));
        if (wt->lamp)
            set_note(v, tr("Lamp: sunset to sunrise, until 2 minutes after the last person. Needs Movement and Person on (page Detection)."));
        break;
    case PG_ARRIVALS: {
        set_row(v, tr("Path"));
        set_button(v, SE_PATH, wt->has_path ? tr("Change the path...") : tr("Draw the path..."), false, watch);
        if (wt->has_path)
            set_button(v, SE_PATH_OFF, tr("Remove"), false, true);
        for (int way = 0; way < CCTV_SIDES; way++) {
            const struct cctv_side *side = &wt->side[way];
            set_row(v, way == CCTV_LEAVING ? tr("Leaving") : way == CCTV_ARRIVING ? tr("Arriving") : tr("Stranger"));
            set_button(v, SE_WAY + way * 3, tr("Notification"), side->notify, wt->has_path);
            set_sound_button(v, SE_WAY + way * 3 + 1, side->sound, wt->has_path);
            if (way != CCTV_STRANGER)
                set_scene_button(a, v, SE_WAY + way * 3 + 2, tr("Scene"), side->scene, wt->has_path);
        }
        set_note(v, tr("Draw the way between your door and the way out. With people known (page People), somebody known gets only their own sound; Stranger is for "
                    "a face that nobody known has; Arriving for the rest."));
        break;
    }
    case PG_PEOPLE: {
        int shown = 0, floor = v->card.y + v->card.h - 148;     /* above Add person, the lines of text and Close */
        for (int i = 0; i < a->npeople && v->y + 2 * SET_BTN < floor; i++, shown++) {
            set_row(v, a->people[i]);
            char label[56];
            snprintf(label, sizeof(label), tr("Sound: %.16s%s"), a->people_sound[i][0] ? tr(a->people_sound[i]) : tr("none"), strlen(a->people_sound[i]) > 16 ? "..." : "");
            set_button(v, SE_PSOUND + i, label, a->people_sound[i][0] != 0, true);
            snprintf(label, sizeof(label), tr("Pictures (%d)"), a->people_pics[i]);
            set_button(v, SE_PFOLDER + i, label, false, true);
            set_button(v, SE_PMORE + i, tr("Add more..."), false, true);
        }
        set_row(v, a->npeople ? tr("New") : tr("Nobody yet"));
        set_button(v, SE_PADD, tr("Add person..."), false, a->npeople < CCTV_PEOPLE_MAX);
        if (shown < a->npeople) {
            char more[64];
            snprintf(more, sizeof(more), tr("%d more do not fit: make the window taller."), a->npeople - shown);
            set_note(v, more);
        }
        set_note(v, faceid_installed() ? tr("Somebody known who arrives along the path gets their sound and no message. Arrivals must have something on for Arriving or Stranger.")
                                       : tr("The face models are not installed: nobody can be recognised."));
        break;
    }
    default:
        set_row(v, tr("Camera"));
        set_camera_item(a, &cv, v, SU_CLOCK);
        set_camera_item(a, &cv, v, SU_RESTART);
        set_button(v, SE_EDIT, tr("Edit..."), false, true);
        set_button(v, SE_REMOVE, tr("Remove..."), false, true);
        set_row(v, tr("Speaker"));                  /* the same setting as the slider of the T panel */
        v->vol = (struct lm_rect){ v->x + 8, v->y, LM_MIN(SET_VOL_W, v->right - v->x - 70), SET_BTN };
        v->volume = c->ctl ? cv.volume : -1;
        v->vol_known = cv.known;
        v->cx = v->x + v->vol.w + 70;
        set_row(v, tr("Timelapse"));
        for (int i = SU_LAPSE; i < SU_PATROL; i++)
            set_camera_item(a, &cv, v, i);
        set_row(v, tr("Patrol"));
        for (int i = SU_PATROL; i < SU_CARD; i++)
            set_camera_item(a, &cv, v, i);
        set_row(v, tr("Desktop"));
        set_camera_item(a, &cv, v, SU_CARD);
        set_note(v, tr("Timelapse: how often a picture is kept. Patrol: how long the camera stays at each position."));
        if (cv.setup_known) {
            char card[48], info[100];
            if (cv.card_mb > 0)
                snprintf(card, sizeof(card), tr("SD card %lld GB"), (cv.card_mb + 512) / 1024);
            else
                snprintf(card, sizeof(card), "%s", cv.card_mb == 0 ? tr("no SD card") : tr("SD card ?"));
            snprintf(info, sizeof(info), "%.30s - %.30s - clock %.8s", card, cv.model[0] ? cv.model : "?", strlen(cv.clock) > 11 ? cv.clock + 11 : "?");
            set_note(v, info);
        }
        break;
    }
    return true;
}

static void people_look(struct app *a)
{
    char dir[PATH_MAX];
    cctv_people_dir(dir, sizeof(dir), a->conf);
    a->npeople = cctv_people_names(dir, a->people, a->people_pics, CCTV_PEOPLE_MAX);
    for (int i = 0; i < a->npeople; i++)
        cctv_person_sound(dir, a->people[i], a->people_sound[i], sizeof(a->people_sound[0]));
}

static void settings_open(struct app *a, int page)
{
    if (a->single < 0) {
        note(a, tr("Show one camera alone to set it up"));
        return;
    }
    if (a->arch >= 0)
        return;
    move_stop(a);                           /* nothing goes on unseen behind the card */
    positions_close(a);
    path_close(a);
    volume_release(a);
    a->panning = false;
    struct cctv_ctl *ctl = steer(a, a->single);
    if (ctl) {
        cctv_ctl_query(ctl);
        cctv_ctl_setup_query(ctl);
    }
    a->nscenes = cctv_scenes_list(a->scenes, CCTV_SCENES_MAX);
    people_look(a);
    a->set_page = LM_CLAMP(page, 0, PG_N - 1);
    a->set_hover = a->set_down = -1;
    a->setup_open = true;
    a->note[0] = 0;
    lapse_look(a);
    a->win.redraw = true;
}

static void settings_shut(struct app *a)
{
    volume_release(a);
    setup_close(a);
    wlcard_drag_release(&a->win);
}

static void help_show(struct app *a);

static void settings_do(struct app *a, int id)
{
    if (id >= SE_TAB) {
        a->set_page = id - SE_TAB;
        a->restart_ask_until = 0;
        if (a->set_page == PG_PEOPLE)
            people_look(a);
        return;
    }
    struct cam *c = a->cam[a->single];
    struct cctv_want *wt = &a->want[a->single];
    a->menu_cam = a->single;
    a->pick_side = a->pick_person = -1;
    if (id < SU_N) {
        setup_press(a, id);
    } else if (id >= SE_NIGHT && id < SE_NIGHT + (int)LM_ARRAY_LEN(NIGHT)) {
        if (c->ctl)
            cctv_ctl_night(c->ctl, NIGHT[id - SE_NIGHT].value, NULL);
    } else if (id >= SE_LAMP && id < SE_LAMP + (int)LM_ARRAY_LEN(LAMP)) {
        if (c->ctl)
            cctv_ctl_night(c->ctl, -1, LAMP[id - SE_LAMP].mode);
    } else if (id == SE_NOTIFY || id == SE_RECORD) {
        change_want(a, a->single, id == SE_NOTIFY ? DO_NOTIFY : DO_RECORD);
    } else if (id == SE_HOME) {
        cctv_home_set(a->conf, !cctv_home(a->conf));
        a->win.redraw = true;
    } else if (id == SE_NIGHTLAMP) {
        change_want(a, a->single, DO_NIGHTLAMP);
    } else if (id >= SE_SOUND && id <= SE_AFTER) {
        pick_menu(a, id == SE_SOUND ? DO_ASOUND : id == SE_SCENE ? DO_ASCENE : DO_AAFTER, 0);
    } else if (id == SE_PATH) {
        settings_shut(a);
        path_edit(a);
    } else if (id == SE_PATH_OFF) {
        struct cctv_want old = *wt;
        wt->has_path = false;
        memset(wt->path, 0, sizeof(wt->path));
        memset(wt->side, 0, sizeof(wt->side));
        save_want(a, a->single, old);
    } else if (id >= SE_WAY && id < SE_WAY + 3 * CCTV_SIDES - 1) {
        int way = (id - SE_WAY) / 3, what = (id - SE_WAY) % 3;
        if (!what) {
            struct cctv_want old = *wt;
            wt->side[way].notify = !wt->side[way].notify;
            save_want(a, a->single, old);
        } else {
            a->pick_side = way;
            pick_menu(a, what == 1 ? DO_ASOUND : DO_ASCENE, 0);
        }
    } else if (id == SE_EDIT || id == SE_REMOVE) {
        settings_shut(a);
        form_open(a, a->single, id == SE_REMOVE);
    } else if (id == SE_PADD) {
        cctvperson_open(&a->person, a->conf, NULL, a->dir);
    } else if (id >= SE_PMORE && id < SE_PMORE + a->npeople) {
        cctvperson_open(&a->person, a->conf, a->people[id - SE_PMORE], a->dir);
    } else if (id >= SE_PSOUND && id < SE_PSOUND + a->npeople) {
        a->pick_person = id - SE_PSOUND;
        pick_menu(a, DO_ASOUND, 0);
    } else if (id >= SE_PFOLDER && id < SE_PFOLDER + a->npeople) {
        char dir[PATH_MAX], one[PATH_MAX + CCTV_PERSON_NAME + 2];
        cctv_people_dir(dir, sizeof(dir), a->conf);
        snprintf(one, sizeof(one), "%s/%s", dir, a->people[id - SE_PFOLDER]);
        spawn_beside("MELLAGUI_CCTV_FILES", "mellagui-files", one);
    }
}

/* What the pointer is on: SE_TAB + a page, a button's number, -2 = elsewhere on the card, -1 = off it. */
static int settings_at(const struct set_view *v, double x, double y)
{
    for (int i = 0; i < PG_N; i++)
        if (in_rect(v->tab[i], x, y))
            return SE_TAB + i;
    for (int i = 0; i < v->n; i++)
        if (in_rect(v->item[i].r, x, y))
            return v->item[i].can ? v->item[i].id : -2;
    if (v->vol.w > 0 && v->volume >= 0 && x >= v->vol.x - 8 && x < v->vol.x + v->vol.w + 8 && y >= v->vol.y && y < v->vol.y + v->vol.h)
        return SE_VOLUME;
    return wlcard_has(&v->card, (int)x, (int)y) ? -2 : -1;
}

static void settings_paint(struct app *a)
{
    struct set_view v;
    if (!settings_view(a, &v))
        return;
    struct wlwin *w = &a->win;
    char title[96];
    snprintf(title, sizeof(title), "%.60s - settings", a->cam[a->single]->name);
    struct wlcard c;
    wlcard_frame(w, &c, v.card.w, v.card.h, title, lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    int over = settings_at(&v, a->px, a->py);
    for (int i = 0; i < PG_N; i++) {
        struct lm_rect r = v.tab[i];
        bool cur = i == a->set_page;
        if (cur || over == SE_TAB + i)
            wlwin_round_fill(w, r.x, r.y, r.w, r.h, 7, cur ? lm_theme.control_hot : lm_theme.control);
        wlwin_text(w, r.x + 8, r.y + (r.h - LM_FONT_H) / 2, tr(SET_PAGE[i]), 1, cur ? lm_theme.text_bright : lm_theme.text_soft, r.w - 10);
    }
    wlwin_fill(w, v.tab[0].x + SET_TABS_W - 4, v.tab[0].y, 1, v.card.h - WLCARD_TITLE_H - 60, lm_theme.border);
    for (int i = 0; i < v.nrow; i++)
        wlwin_text(w, v.x - SET_LABEL, v.row[i].y + (SET_BTN - LM_FONT_H) / 2, v.row[i].text, 1, lm_theme.text_soft, SET_LABEL - 6);
    for (int i = 0; i < v.n; i++) {
        const struct set_item *it = &v.item[i];
        struct lm_rect b = it->r;
        bool red = it->id == SU_RESTART || (it->id >= SU_LAPSE && it->id < SU_PATROL);
        if (it->can)
            wlwin_drop(w, b.x, b.y, b.w, b.h, lm_button_radius(b.h / 2), it->lit ? red ? lm_theme.btn_red : lm_theme.btn_green
                       : over == it->id ? lm_theme.btn_blue_lit : lm_theme.btn_slate);
        else
            wlwin_round_fill(w, b.x, b.y, b.w, b.h, lm_button_radius(b.h / 2), lm_theme.control);
        wlwin_text(w, b.x + LM_MAX((b.w - wlcard_text_w(it->label)) / 2, 4), b.y + (b.h - LM_FONT_H) / 2 - 1, it->label, 1,
                   it->can ? lm_theme.on_colour : lm_theme.text_dim, b.w - 8);
    }
    if (v.vol.w > 0) {
        struct lm_rect t = { v.vol.x, v.vol.y + v.vol.h / 2 - 4, v.vol.w, 8 };
        int vol = a->vol_drag ? a->vol_val : v.volume;
        wlwin_round_fill(w, t.x, t.y, t.w, t.h, 4, lm_theme.control);
        if (vol >= 0) {
            int fx = t.w * vol / 100;
            wlwin_round_fill(w, t.x, t.y, LM_MAX(fx, t.h), t.h, 4, lm_theme.accent);
            wlwin_round_fill(w, t.x + fx - 8, t.y + t.h / 2 - 8, 16, 16, 8, a->vol_drag || over == SE_VOLUME ? lm_theme.text_bright : lm_theme.text);
        }
        char num[24];
        if (vol >= 0)
            snprintf(num, sizeof(num), "%d %%", vol);
        else
            snprintf(num, sizeof(num), "%s", v.vol_known ? "none" : "...");
        wlwin_text(w, v.vol.x + v.vol.w + 16, v.vol.y + (v.vol.h - LM_FONT_H) / 2, num, 1, lm_theme.text_bright, 50);
    }
    for (int i = 0; i < v.nnote; i++)
        wlwin_text(w, v.x - SET_LABEL, v.note[i].y, v.note[i].text, 1, lm_theme.text_dim, v.right - (v.x - SET_LABEL));
    const char *label[1] = { N_("Close") };
    uint32_t colour[1] = { lm_theme.btn_blue };
    wlcard_buttons(w, &c, label, 1, colour, wlcard_button_at(&c, 1, (int)a->px, (int)a->py), a->set_down == -3 ? 0 : -1, lm_theme.on_colour);
}

static int set_volume_at(const struct set_view *v, double x)
{
    double p = (x - v->vol.x) * 100.0 / v->vol.w;
    return p < 0 ? 0 : p > 100 ? 100 : (int)(p + 0.5);
}

/* The pointer while the settings are open: all of it is the card's. */
static void settings_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct set_view v;
    if (!settings_view(a, &v))
        return;
    a->win.redraw = true;
    if (op == LM_WL_POINTER_EVT_AXIS)
        return;
    if (op != LM_WL_POINTER_EVT_BUTTON) {
        if (a->vol_drag)
            a->vol_val = set_volume_at(&v, a->px);
        wlcard_drag_motion(&a->win, &v.card, a->px, a->py);
        return;
    }
    if (args[3].u != 1) {                   /* (also the release after the gear button) */
        wlrail_release(&a->ran);
        wlrail_release(&a->san);
    }
    if (args[2].u != 272)
        return;
    bool close = wlcard_button_at(&v.card, 1, (int)a->px, (int)a->py) == 0;
    if (args[3].u != 1) {
        volume_release(a);                  /* the camera is told once, when the slider is let go */
        wlcard_drag_release(&a->win);
        if (a->set_down == -3 && close)
            settings_shut(a);
        a->set_down = -1;
        return;
    }
    if (close) {
        a->set_down = -3;
    } else if (!wlcard_drag_press(&a->win, &v.card, a->px, a->py)) {
        int at = settings_at(&v, a->px, a->py);
        if (at == SE_VOLUME) {
            a->vol_drag = true;
            a->vol_val = set_volume_at(&v, a->px);
        } else if (at >= 0) {
            settings_do(a, at);
        }
        else if (at == -1)
            settings_shut(a);
    }
}

static void settings_key(struct app *a, uint32_t ks)
{
    if (ks == LM_KS_Escape || ks == LM_KS_Return || ks == 'c' || ks == 'C')
        settings_shut(a);
    else if (ks == 'n' || ks == 'N')
        a->set_page = PG_PICTURE;
    else if (ks == 'l' || ks == 'L')
        a->set_page = PG_ALARMS;
    else if (ks == LM_KS_Up || ks == LM_KS_Left)
        a->set_page = (a->set_page + PG_N - 1) % PG_N;
    else if (ks == LM_KS_Down || ks == LM_KS_Right)
        a->set_page = (a->set_page + 1) % PG_N;
    else if (ks >= '1' && ks < '1' + PG_N)
        settings_do(a, SE_TAB + (int)(ks - '1'));
    else if (ks == LM_KS_F1) {
        settings_shut(a);
        help_show(a);
    }
    a->win.redraw = true;
}

/* ---- the help ---- */

static void help_rect(const struct app *a, struct wlcard *c)
{
    c->w = LM_MIN(900, a->win.bw - 16);
    c->h = LM_MIN(560, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static void help_paint(struct app *a)
{
    if (!a->help_open)
        return;
    struct wlcard c;
    help_rect(a, &c);
    wlcard_frame(&a->win, &c, c.w, c.h, tr("Cameras - help"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    wlhelp_paint(&a->help, &a->win, &c, a->px, a->py, true);
    const char *label[1] = { N_("Close") };
    uint32_t colour[1] = { lm_theme.btn_blue };
    wlcard_buttons(&a->win, &c, label, 1, colour, a->help_hover, a->help_down, lm_theme.on_colour);
}

static void write_dump(struct app *a)
{
    if (!g_dump)
        return;
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s.new", g_dump);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    fprintf(f, "state view=%d n=%d\n", a->single, a->n);
    for (int i = 0; i < a->n; i++) {
        struct cam *c = a->cam[i];
        pthread_mutex_lock(&c->lock);
        fprintf(f, "cam %d name=%s state=%s stream=%d w=%d h=%d src=%dx%d frames=%u fps10=%d kbps=%d\n", i, c->name, STATE_NAME[c->state], c->stream, c->w, c->h,
                c->src_w, c->src_h, c->frames, c->fps10, c->kbps);
        fprintf(f, "msg %d %s\n", i, c->msg);
        pthread_mutex_unlock(&c->lock);
        fprintf(f, "tile %d %d %d %d %d\n", i, c->tile.x, c->tile.y, c->tile.w, c->tile.h);
        fprintf(f, "pic %d %d %d %d %d\n", i, c->pic.x, c->pic.y, c->pic.w, c->pic.h);
        struct cctv_status st = { 0 };
        if (c->rec)
            cctv_job_status(c->rec, &st);
        fprintf(f, "rec %d on=%d state=%d snap=%d\n", i, c->rec != NULL, st.state, c->snap != NULL);
    }
    fprintf(f, "sound on=%d\n", a->sound);
    fprintf(f, "ptz cam=%d dir=%s\n", a->moving, a->moving >= 0 ? DIRECTION[a->move_dir] : "-");
    struct lm_rect zin, zout;
    if (zoom_buttons(a, &zin, &zout)) {
        fprintf(f, "zoom z=%.2f x=%.3f y=%.3f\n", a->zoom, a->zx, a->zy);
        fprintf(f, "zbtn 0 %d %d %d %d\nzbtn 1 %d %d %d %d\n", zin.x, zin.y, zin.w, zin.h, zout.x, zout.y, zout.w, zout.h);
    }
    struct set_view SV;
    if (settings_view(a, &SV)) {
        struct cctv_view v = { 0 };
        if (a->cam[a->single]->ctl)
            cctv_ctl_view(a->cam[a->single]->ctl, &v);
        fprintf(f, "setup open=1 page=%d known=%d card=%lld lapse=%d pictures=%d patrol=%d people=%d\n", a->set_page, v.setup_known, v.card_mb, a->lapse_every,
                a->lapse_pictures, a->cam[a->single]->patrol_s, a->npeople);
        for (int i = 0; i < SV.n; i++) {
            const struct set_item *it = &SV.item[i];
            fprintf(f, "ubtn %d %d %d %d %d %d %d\n", it->id, it->r.x, it->r.y, it->r.w, it->r.h, it->lit, it->can);
        }
        for (int i = 0; i < PG_N; i++)
            fprintf(f, "utab %d %d %d %d %d\n", i, SV.tab[i].x, SV.tab[i].y, SV.tab[i].w, SV.tab[i].h);
        if (SV.vol.w > 0)
            fprintf(f, "svol 0 %d %d %d %d %d\n", SV.vol.x, SV.vol.y, SV.vol.w, SV.vol.h, a->vol_drag ? a->vol_val : SV.volume);
    }
    struct talk_layout TL;
    if (talk_layout(a, &TL)) {
        struct cctv_talk_state ts = { .state = CCTV_TALK_ENDED };
        if (a->talk)
            cctv_talk_state(a->talk, &ts);
        fprintf(f, "talk open=1 on=%d volume=%d\n", a->talk ? ts.state == CCTV_TALK_ON ? 2 : 1 : 0, a->cam[a->single]->view.volume);
        fprintf(f, "tbtn 0 %d %d %d %d\ntvol 0 %d %d %d %d\n", TL.btn.x, TL.btn.y, TL.btn.w, TL.btn.h, TL.track.x, TL.track.y, TL.track.w, TL.track.h);
        for (int i = 0; i < TL.nsnd; i++)
            fprintf(f, "tsnd %d %d %d %d %d\n", i, TL.snd[i].x, TL.snd[i].y, TL.snd[i].w, TL.snd[i].h);
        fprintf(f, "sounds n=%d playing=%d\n", a->nsounds, a->talk ? a->playing : -1);
    }
    for (int i = 0; i < a->n; i++)
        if (a->cam[i]->view.known)
            fprintf(f, "ctl %d night=%d lamp=%s\n", i, a->cam[i]->view.night, a->cam[i]->view.lamp);
    int px, py;
    if (pad_centre(a, &px, &py))
        fprintf(f, "pad %d %d %d\n", a->single, px, py);
    fprintf(f, "menu %d\n", a->menu);
    struct pos_layout L;
    if (pos_layout(a, &L)) {
        fprintf(f, "pos open=1 ask=%d\n", a->pos_ask);
        for (int i = 0; i < CCTV_POSITIONS; i++) {
            fprintf(f, "ptile %d %d %d %d %d %d\n", i + 1, L.tile[i].x, L.tile[i].y, L.tile[i].w, L.tile[i].h, a->cam[a->single]->pos[i].px != NULL);
            fprintf(f, "pset %d %d %d %d %d\n", i + 1, L.set[i].x, L.set[i].y, L.set[i].w, L.set[i].h);
        }
    }
    struct path_layout LL;
    if (path_layout(a, &LL)) {
        const struct cctv_want *wt = &a->want[a->single];
        const int *p = wt->path;
        fprintf(f, "path open=1 set=%d half=%d at=%d,%d,%d,%d,%d,%d,%d,%d\n", wt->has_path, a->path_half, p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7]);
        for (int i = 0; i < LB_N; i++)
            fprintf(f, "lbtn %d %d %d %d %d\n", i, LL.btn[i].x, LL.btn[i].y, LL.btn[i].w, LL.btn[i].h);
        for (int k = 0; k < CCTV_SIDES; k++)
            fprintf(f, "way %d notify=%d sound=%d scene=%s\n", k, wt->side[k].notify, wt->side[k].sound[0] != 0, wt->side[k].scene[0] ? wt->side[k].scene : "-");
    }
    for (int i = 0; i < a->n; i++) {
        fprintf(f, "want %d notify=%d record=%d\n", i, a->want[i].notify, a->want[i].record);
        if (a->want[i].sound[0] || a->want[i].scene[0] || a->want[i].after[0])
            fprintf(f, "act %d sound=%d scene=%s after=%s\n", i, a->want[i].sound[0] != 0, a->want[i].scene[0] ? a->want[i].scene : "-",
                    a->want[i].after[0] ? a->want[i].after : "-");
        if (a->want[i].lamp)
            fprintf(f, "nightlamp %d\n", i);
    }
    if (cctv_home(a->conf))
        fputs("home\n", f);
    if (a->arch >= 0) {
        char day[16];
        day_string(&a->day, day, sizeof(day));
        fprintf(f, "arch cam=%d day=%s loading=%d n=%d shown=%d sel=%d top=%d motion=%d fetch=%d\n", a->arch, day, a->loading, a->nfiles, a->nshown, a->sel, a->top,
                a->motion_only, a->fetch != NULL);
        for (int r = 0; r < arch_rows(a) && a->top + r < a->nshown; r++) {
            const struct dv_file *fl = &a->files[a->shown[a->top + r]];
            fprintf(f, "row %d %.8s %c %u %d\n", a->top + r, fl->begin + 11, file_kind(fl), fl->kb, ROWS_Y + r * ROW_H + ROW_H / 2);
        }
        for (int i = 0; i < AB_N; i++) {
            struct lm_rect b = arch_button(a, i);
            fprintf(f, "abtn %d %d %d %d %d\n", i, b.x, b.y, b.w, b.h);
        }
    }
    if (a->play) {
        struct playback *p = a->play;
        pthread_mutex_lock(&p->cam.lock);
        fprintf(f, "play paused=%d pos=%lld len=%lld ended=%d failed=%d frames=%u w=%d h=%d listen=%d passed=%u\n", p->paused, p->pos_ms, p->length_ms, p->ended,
                p->failed, p->cam.frames, p->cam.w, p->cam.h, p->cam.listen, p->passed);
        fprintf(f, "playmsg %s\n", p->cam.msg);
        pthread_mutex_unlock(&p->cam.lock);
        for (int i = 0; i < PB_N; i++) {
            struct lm_rect b = play_button(a, i);
            fprintf(f, "pbtn %d %d %d %d %d\n", i, b.x, b.y, b.w, b.h);
        }
        struct lm_rect b = play_bar(a);
        fprintf(f, "pbar %d %d %d %d\n", b.x, b.y, b.w, b.h);
    }
    cctvform_dump(&a->form, f);
    cctvperson_dump(&a->person, &a->win, f);
    if (a->help_open) {
        struct wlcard c;
        help_rect(a, &c);
        wlhelp_dump(&a->help, f, &c);
    }
    fprintf(f, "note %s\n", a->note);
    fclose(f);
    if (rename(tmp, g_dump) < 0) {}
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    layout(a);
    wlwin_fill(w, 0, 0, w->bw, w->bh, lm_theme.background);
    if (!a->n) {
        char text[600];
        snprintf(text, sizeof(text), tr("%s Press + (or the button with the plus on the left) to add a camera. The list is kept in %s ."), a->conf_note, a->conf);
        centred(w, (struct lm_rect){ 0, 0, w->bw - WLRAIL_W, w->bh - STAT_H }, text, lm_theme.text);
    }
    for (int i = 0; i < a->n; i++) {
        struct cam *c = a->cam[i];
        if (c->tile.w <= 0)
            continue;
        wlwin_round_fill(w, c->tile.x, c->tile.y, c->tile.w, c->tile.h, 6, 0x0a0c0f);
        pthread_mutex_lock(&c->lock);
        enum state st = c->state;
        char msg[240];
        snprintf(msg, sizeof(msg), "%s", c->msg);
        bool have = c->px && c->w > 0;
        if (have && a->single == i && a->zoom > 1) {            /* a part of the picture, over the whole of its place */
            int sw = LM_CLAMP((int)(c->w / a->zoom + 0.5), 1, c->w), sh = LM_CLAMP((int)(c->h / a->zoom + 0.5), 1, c->h);
            int ox = LM_CLAMP((int)(a->zx * c->w - sw / 2.0 + 0.5), 0, c->w - sw), oy = LM_CLAMP((int)(a->zy * c->h - sh / 2.0 + 0.5), 0, c->h - sh);
            wlwin_blit(w, c->pic.x, c->pic.y, c->pic.w, c->pic.h, c->px + (size_t)oy * (size_t)c->w + ox, sw, sh, c->w);
        } else if (have)
            wlwin_blit(w, c->pic.x, c->pic.y, c->pic.w, c->pic.h, c->px, c->w, c->h, c->w);
        int fps10 = c->fps10, sw = c->src_w, sh = c->src_h, kbps = c->kbps;
        pthread_mutex_unlock(&c->lock);
        uint32_t dot = st == ST_LIVE ? lm_theme.ok : st == ST_REFUSED || st == ST_RETRY ? lm_theme.error : lm_theme.warn;
        if (!have)
            centred(w, c->tile, msg[0] ? msg : "...", st == ST_REFUSED || st == ST_RETRY ? 0xff9a8f : 0xc8ccd2);
        else if (st != ST_LIVE)             /* the last picture stays, with a word about what is wrong */
            chip(w, c->tile.x + 8, c->tile.y + c->tile.h - 32, msg, c->tile.w - 16, 0);
        chip(w, c->tile.x + 8, c->tile.y + 8, c->name, c->tile.w - 16, dot);
        int cy = c->tile.y + 38;
        if (cctv_wanted(&a->want[i])) {
            const struct cctv_want *wt = &a->want[i];
            char what[96];
            snprintf(what, sizeof(what), tr("Alarms:%s%s%s%s%s%s"), wt->notify ? tr(" notify") : "", wt->record ? tr(" record") : "", wt->lamp ? tr(" lamp") : "", wt->sound[0] ? tr(" sound") : "",
                     wt->scene[0] || wt->after[0] ? tr(" smart home") : "", cctv_path_wanted(wt) ? tr(" path") : "");
            chip(w, c->tile.x + 8, cy, what, c->tile.w - 16, lm_theme.warn);
            cy += 30;
        }
        if (c->rec) {
            char r[64];
            snprintf(r, sizeof(r), "%s", tr("Starting to record"));
            if (c->rec_secs >= 0)
                snprintf(r, sizeof(r), "REC %d:%02d", c->rec_secs / 60, c->rec_secs % 60);
            chip(w, c->tile.x + 8, cy, r, c->tile.w - 16, 0xff3b30);
        }
        if (st == ST_LIVE && (a->single == i || a->hover == i)) {
            char info[96];
            snprintf(info, sizeof(info), tr("%d x %d  %d.%d fps  %d kbit/s"), sw, sh, fps10 / 10, fps10 % 10, kbps);
            int tw = LM_MIN(wlcard_text_w(info) + 20, c->tile.w - 16);
            chip(w, c->tile.x + c->tile.w - tw - 8, a->single == i ? c->tile.y + 8 : c->tile.y + c->tile.h - 32, info, c->tile.w - 16, 0);
        }
    }
    if (a->play)
        paint_play(a);
    else if (a->arch >= 0)
        paint_arch(a);
    else {
        paint_positions(a);
        paint_zoom(a);
        paint_talk(a);
        paint_pad(a);
        paint_path(a);
    }
    int sy = w->bh - STAT_H;
    wlwin_fill(w, 0, sy, w->bw, STAT_H, lm_theme.bar);
    char status[300];
    int live = 0;
    for (int i = 0; i < a->n; i++) {
        pthread_mutex_lock(&a->cam[i]->lock);
        live += a->cam[i]->state == ST_LIVE;
        pthread_mutex_unlock(&a->cam[i]->lock);
    }
    int recording = 0;
    for (int i = 0; i < a->n; i++)
        recording += a->cam[i]->rec != NULL;
    if (!g_ffmpeg)
        snprintf(status, sizeof(status), tr("ffmpeg is not installed: the pictures cannot be shown"));
    else if (a->fetch)
        snprintf(status, sizeof(status), tr("Fetching %s... %d %%  -  Esc: stop"), a->fetch_what, a->fetch_pct);
    else if (a->note[0])
        snprintf(status, sizeof(status), "%.299s", a->note);
    else if (a->play)
        snprintf(status, sizeof(status), tr("Space: pause  arrows: 20 s  PgUp/PgDn: 1 min  M: sound %s  S: save  Esc: the list"), a->sound ? tr("off") : tr("on"));
    else if (a->arch >= 0)
        snprintf(status, sizeof(status), tr("Enter: play  S: save  arrows: choose, other day  F: movement only  Esc: back"));
    else if (recording && a->single >= 0 && !a->cam[a->single]->rec)
        snprintf(status, sizeof(status), trn("Recording %d other camera  -  Esc: all cameras", "Recording %d other cameras  -  Esc: all cameras", recording), recording);
    else if (a->path_open)
        snprintf(status, sizeof(status), a->path_half ? tr("Now the other side of the path  -  Esc: done")
                                                      : tr("Drag one side of the path, from the door towards the exit, then the other  -  Esc: done"));
    else if (a->talk_open)
        snprintf(status, sizeof(status), tr("1..9: sounds  Space: microphone on / off  Esc: close (this ends them)"));
    else if (a->pos_open)
        snprintf(status, sizeof(status), tr("1..4: go there  Shift+1..4: set this view  arrows: move  Esc: close"));
    else if (a->single >= 0)
        snprintf(status, sizeof(status), a->zoom > 1 ? tr("%s (%s)  -  drag or Shift+arrows: look around  -  Esc: the whole picture")
                                                     : tr("%s (%s)  -  arrows: move  -  wheel: zoom  -  Esc: all cameras"), a->cam[a->single]->name, a->cam[a->single]->host);
    else
        snprintf(status, sizeof(status), tr("%d of %d cameras live%s"), live, a->n, a->n ? tr("  -  click a picture to see it alone") : "");
    wlwin_text(w, 8, sy + (STAT_H - LM_FONT_H) / 2, status, 1, lm_theme.text, w->bw - 16);
    struct wlrail L;
    rail(a, &L);
    wlrail_foot(w, &L, lm_theme.bar);
    struct wlrail S;
    side_rail(a, &S);
    wlrail_paint(w, &S, &a->san, a->shover, now_ms(), lm_theme.bar, lm_theme.bar, lm_theme.accent, lm_theme.text);
    wlrail_paint(w, &L, &a->ran, a->rhover, now_ms(), lm_theme.bar, lm_theme.bar, lm_theme.accent, lm_theme.text);
    if (a->person.open)
        cctvperson_paint(&a->person, w, a->px, a->py);
    else
        settings_paint(a);
    help_paint(a);
    cctvform_paint(&a->form, w);            /* (last: the card is over everything) */
    write_dump(a);
}

static void show(struct app *a, int i)
{
    path_close(a);
    move_stop(a);
    arch_close(a);
    positions_close(a);
    for (int k = 0; k < a->n; k++)
        a->cam[k]->asked = false;
    a->single = i >= 0 && i < a->n ? i : -1;
    a->hover = -1;
    zoom_reset(a);
    layout(a);                              /* (the new room is known before the connections are made) */
    set_wants(a);
    a->win.redraw = true;
}

/* ---- changing the list ---- */

static void form_open(struct app *a, int cam, bool removing)
{
    path_close(a);
    if (cam < 0 && a->n >= MAX_CAMS) {
        note(a, tr("The list is full: 8 cameras at most"));
        return;
    }
    move_stop(a);
    struct cctv_entry e[MAX_CAMS];
    for (int i = 0; i < a->n; i++)
        cam_entry(a->cam[i], &e[i]);
    if (removing)
        cctvform_open_remove(&a->form, e, a->n, cam);
    else
        cctvform_open(&a->form, e, a->n, cam);
    explicit_bzero(e, sizeof(e));
    wlcard_drag_release(&a->win);
    a->hover = -1;
    a->win.redraw = true;
}

static void form_close(struct app *a)
{
    cctvform_close(&a->form);
    wlcard_drag_release(&a->win);
    a->win.redraw = true;
}

/* Camera `at` (-1 = a new one) becomes `to` (NULL = it is taken out): the file is written, then only that camera's connections are touched. */
static bool change_list(struct app *a, int at, const struct cctv_entry *to, char *err, size_t errsz)
{
    struct cctv_entry from;
    if (at >= 0)
        cam_entry(a->cam[at], &from);
    if (at >= 0 && to && cctvconf_same(&from, to))
        return true;
    struct cam *made = NULL;
    if (to && (at < 0 || !cctvconf_same_login(&from, to))) {
        made = cam_new(to);
        if (!made || (a->started && !cam_run(made))) {
            cam_free(made);
            snprintf(err, errsz, tr("The camera cannot be set up"));
            return false;
        }
    }
    if (!cctvconf_save(a->conf, at >= 0 ? &from : NULL, to, err, errsz)) {
        cam_free(made);
        return false;
    }
    /* what hangs on the numbers of the cameras is put away */
    move_stop(a);
    positions_close(a);
    arch_close(a);
    struct cam *seen = a->single >= 0 ? a->cam[a->single] : NULL;
    bool wanted = false;
    for (int i = 0; i < a->n; i++)
        wanted |= cctv_wanted(&a->want[i]);
    if (at >= 0) {
        bool shared = false;                /* (a list written by hand may have two of a name: their pictures are one) */
        for (int i = 0; i < a->n; i++)
            shared |= i != at && !strcmp(a->cam[i]->name, from.name);
        if (!shared && (!to || strcmp(from.name, to->name)))
            positions_renamed(a, from.name, to ? to->name : NULL);
    }
    if (at < 0) {
        a->want[a->n] = (struct cctv_want){ 0 };
        a->cam[a->n++] = made;
        seen = NULL;                        /* all are shown: the new one among them */
    } else if (!to) {
        if (seen == a->cam[at])
            seen = NULL;
        cam_free(a->cam[at]);
        memmove(&a->cam[at], &a->cam[at + 1], (size_t)(a->n - at - 1) * sizeof(a->cam[0]));
        memmove(&a->want[at], &a->want[at + 1], (size_t)(a->n - at - 1) * sizeof(a->want[0]));
        a->n--;
        a->cam[a->n] = NULL;
        a->want[a->n] = (struct cctv_want){ 0 };
    } else if (made) {
        if (seen == a->cam[at])
            seen = made;
        cam_free(a->cam[at]);
        a->cam[at] = made;
    } else {
        memcpy(a->cam[at]->name, to->name, sizeof(a->cam[at]->name));  /* (the camera's thread does not read it) */
    }
    a->single = -1;
    for (int i = 0; i < a->n; i++) {
        a->cam[i]->asked = false;
        if (a->cam[i] == seen)
            a->single = i;
    }
    a->hover = -1;
    if (!a->n)
        snprintf(a->conf_note, sizeof(a->conf_note), tr("The list of cameras is empty."));
    for (int i = 0; i < a->n; i++)
        wanted |= cctv_wanted(&a->want[i]);
    if (wanted) {
        const char *names[MAX_CAMS];
        for (int i = 0; i < a->n; i++)
            names[i] = a->cam[i]->name;
        if (!cctv_wants_save(a->wants_path, names, a->want, a->n))
            note(a, tr("The choice of alarms cannot be saved"));
    }
    if (a->started) {
        layout(a);
        set_wants(a);
    }
    watcher_start(a);                       /* (one that runs reads the files anew by itself) */
    a->win.redraw = true;
    return true;
}

/* What the card asks for. */
static void form_result(struct app *a, int r)
{
    if (r == CCTVFORM_CANCEL) {
        form_close(a);
        return;
    }
    if (r != CCTVFORM_SAVE && r != CCTVFORM_REMOVE_IT)
        return;
    int at = a->form.at;
    struct cctv_entry to = a->form.result;
    char err[240], word[200];
    snprintf(word, sizeof(word), "%s %s", r == CCTVFORM_REMOVE_IT ? tr("Removed") : at < 0 ? tr("Added") : tr("Saved"),
             r == CCTVFORM_REMOVE_IT ? a->cam[at]->name : to.name);
    if (change_list(a, at, r == CCTVFORM_SAVE ? &to : NULL, err, sizeof(err))) {
        form_close(a);
        note(a, word);
    } else {
        cctvform_error(&a->form, err);
        a->win.redraw = true;
    }
    explicit_bzero(&to, sizeof(to));
}

/* The right-click menu of camera `i` (-1 = of the page: only a new one). */
static void cam_menu(struct app *a, int i)
{
    char menu[200];
    const char *add = a->n < MAX_CAMS ? tr("Add a camera...") : tr("~Add a camera...");
    int n = 0;
    move_stop(a);
    if (i >= 0) {
        snprintf(menu, sizeof(menu), tr("~%s\nEdit...\nRemove...\n%s"), a->cam[i]->name, add);
        a->menu_do[n++] = -1;
        a->menu_do[n++] = DO_EDIT;
        a->menu_do[n++] = DO_REMOVE;
    } else {
        snprintf(menu, sizeof(menu), "%s", add);
    }
    a->menu_do[n] = DO_ADD;
    a->menu = wlwin_menu(&a->win, menu) ? MENU_CAM : MENU_NONE;
    a->menu_cam = i;
}

static void help_show(struct app *a)
{
    move_stop(a);                           /* nothing is left going on behind the card: a moving camera, an open microphone, a drag */
    talk_close(a);
    volume_release(a);
    path_release(a);
    a->panning = false;
    a->help_open = true;
    a->help_hover = a->help_down = -1;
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
    else if (ks >= '0' && ks <= '9')
        wlhelp_nav(&a->help, &c, WLHELP_PAGE, ks == '0' ? 9 : (int)(ks - '1'));
    a->win.redraw = true;
}

/* The pointer while the help is open: all of it is the card's. */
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
    if (args[3].u != 1) {                   /* (also the release after the ? button) */
        wlrail_release(&a->ran);
        wlrail_release(&a->san);
    }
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

/* ---- a camera on a TV ---- */

static void tv_stop(struct app *a)
{
    if (!a->tv_pid)
        return;
    close(a->tv_in);                        /* (the child stops the TV and ends) */
    int64_t end = now_ms() + 2500;
    while (waitpid(a->tv_pid, NULL, WNOHANG) == 0) {
        if (now_ms() > end) {
            kill(a->tv_pid, SIGKILL);
            waitpid(a->tv_pid, NULL, 0);
            break;
        }
        usleep(20000);
    }
    close(a->tv_out);
    a->tv_pid = 0;
    a->win.redraw = true;
}

static void tv_show(struct app *a, const struct tvcast_dev *dev)
{
    if (a->single < 0 || a->arch >= 0) {
        note(a, tr("Show one camera alone to put it on a TV"));
        return;
    }
    tv_stop(a);
    int in[2], out[2];
    if (pipe2(in, O_CLOEXEC) < 0)
        return;
    if (pipe2(out, O_CLOEXEC) < 0) {
        close(in[0]);
        close(in[1]);
        return;
    }
    char port[12];
    snprintf(port, sizeof(port), "%d", dev->port);
    const char *name = a->cam[a->single]->name;
    pid_t pid = fork();
    if (pid == 0) {
        dup2(in[0], 0);
        dup2(out[1], 1);
        execl("/proc/self/exe", "mellagui-cctv", "--config", a->conf, "--cast", name, dev->ip, port, dev->name, (char *)NULL);
        _exit(127);
    }
    close(in[0]);
    close(out[1]);
    if (pid < 0) {
        close(in[1]);
        close(out[0]);
        return;
    }
    fcntl(out[0], F_SETFL, O_NONBLOCK);
    a->tv_pid = pid;
    a->tv_in = in[1];
    a->tv_out = out[0];
    a->tv_len = 0;
    a->tv_on = *dev;
    snprintf(a->tv_cam, sizeof(a->tv_cam), "%s", name);
    char say[240];
    snprintf(say, sizeof(say), tr("Putting %s on %s... (some seconds)"), name, dev->name);
    note(a, say);
}

static void tv_menu(struct app *a)
{
    a->tv_menu_wanted = false;
    a->ntv_menu = a->ntv_dev;
    memcpy(a->tv_menu, a->tv_dev, sizeof(a->tv_menu));
    char m[1200];
    size_t o = (size_t)snprintf(m, sizeof(m), tr("~Show on a TV\n%s"), a->tv_pid ? tr("   Stop showing") : tr("~Not on a TV"));
    for (int i = 0; i < a->ntv_menu && o < sizeof(m); i++)
        o += (size_t)snprintf(m + o, sizeof(m) - o, "\n%s%s", a->tv_pid && !strcmp(a->tv_on.ip, a->tv_menu[i].ip) ? "* " : "   ", a->tv_menu[i].name);
    if (o < sizeof(m))
        snprintf(m + o, sizeof(m) - o, tr("\n   Search again"));
    a->menu = MENU_NONE;
    a->tv_menu_open = wlwin_menu(&a->win, m);
}

static void tv_search(struct app *a)
{
    a->tv_menu_wanted = true;
    if (tvcast_find_start(&a->tv_find))
        note(a, tr("Looking for TVs..."));
    else
        tv_menu(a);
}

static void tv_menu_pick(struct app *a, int index)
{
    a->tv_menu_open = false;
    a->win.redraw = true;
    if (index == 1 && a->tv_pid) {
        tv_stop(a);
        note(a, tr("No longer on the TV"));
    } else if (index >= 2 && index - 2 < a->ntv_menu) {
        tv_show(a, &a->tv_menu[index - 2]);
    } else if (index == a->ntv_menu + 2) {
        tv_search(a);
    }
}

/* every turn of the loop: the search for TVs, and what the child says */
static void tv_poll(struct app *a)
{
    if (a->tv_find.pid && tvcast_find_poll(&a->tv_find, a->tv_dev, TVCAST_DEVS, &a->ntv_dev)) {
        if (a->tv_menu_wanted) {
            if (!a->ntv_dev)
                note(a, tr("No TV with Google Cast was found (is it switched on?)"));
            tv_menu(a);
        }
        a->win.redraw = true;
    }
    if (!a->tv_pid)
        return;
    for (;;) {
        char ch;                            /* (a line or two in all: byte by byte is enough) */
        ssize_t r = read(a->tv_out, &ch, 1);
        if (r < 0 && (errno == EAGAIN || errno == EINTR))
            return;
        if (r > 0 && a->tv_len < (int)sizeof(a->tv_line) - 1)
            a->tv_line[a->tv_len++] = ch;
        a->tv_line[a->tv_len] = 0;
        char *nl;
        while ((nl = strchr(a->tv_line, '\n'))) {
            *nl = 0;
            if (!strcmp(a->tv_line, "playing"))
            {
                char say[240];
                snprintf(say, sizeof(say), tr("%s is on %s"), a->tv_cam, a->tv_on.name);
                note(a, say);
            }
            else if (!strncmp(a->tv_line, "error ", 6)) {
                note(a, a->tv_line + 6);
                a->note_until = now_ms() + 30000;           /* (it may hold a command to read) */
            }
            a->tv_len -= (int)(nl + 1 - a->tv_line);
            memmove(a->tv_line, nl + 1, (size_t)a->tv_len + 1);
        }
        if (a->tv_len == (int)sizeof(a->tv_line) - 1)
            a->tv_line[a->tv_len - 1] = '\n';  /* (too long: cut here) */
        if (r <= 0) {                       /* it has ended */
            waitpid(a->tv_pid, NULL, 0);
            close(a->tv_in);
            close(a->tv_out);
            a->tv_pid = 0;
            a->win.redraw = true;
            return;
        }
    }
}

static void press_button(struct app *a, int b)
{
    if (b == B_TV) {
        if (a->ntv_dev || a->tv_pid)
            tv_menu(a);
        else
            tv_search(a);
        return;
    }
    if (b == B_HELP)
        help_show(a);
    else if (b == B_SHARE)
        share_clip(a);
    else if (b == B_ALL)
        show(a, -1);
    else if (b >= B_CAM0 && b < B_CAM0 + a->n)
        show(a, b - B_CAM0);
    else if (b == B_ADD)
        form_open(a, -1, false);
    else if (b == B_FOLDER)
        open_folder(a);
    else if (b == B_AGAIN)
        for (int i = 0; i < a->n; i++)
            if (a->single < 0 || a->single == i)
                reconnect(a, i);
}


static void press_side(struct app *a, int b)
{
    bool arch = a->arch >= 0;
    if (b == S_POS || b == S_TALK || b == S_ARCH)
        path_close(a);
    if (b == S_SHOT && g_ffmpeg && !arch)
        snapshot(a);
    else if (b == S_REC && g_ffmpeg && !arch)
        toggle_record(a);
    else if (b == S_SOUND && (!arch || a->play))
        toggle_sound(a);
    else if (b == S_FOLDER)
        open_folder(a);
    else if (b == S_SHARE)
        share_clip(a);
    else if (b == S_NIGHT && !arch)
        settings_open(a, PG_PICTURE);
    else if (b == S_POS && !arch)
        positions_toggle(a);
    else if (b == S_TALK && !arch)
        talk_toggle(a);
    else if (b == S_MORE && !arch)
        settings_open(a, a->set_page);
    else if (b == S_ALARM && !arch)
        settings_open(a, PG_ALARMS);
    else if (b == S_ARCH)
        arch_open(a);
}

static int tile_at(const struct app *a, double x, double y)
{
    for (int i = 0; i < a->n; i++) {
        struct lm_rect r = a->cam[i]->tile;
        if (r.w > 0 && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h)
            return i;
    }
    return -1;
}

static void pointer_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op == LM_WL_POINTER_EVT_ENTER || op == LM_WL_POINTER_EVT_MOTION) {
        int k = op == LM_WL_POINTER_EVT_ENTER ? 2 : 1;
        a->px = lm_fixed_to_double(args[k].f);
        a->py = lm_fixed_to_double(args[k + 1].f);
    } else if (op == LM_WL_POINTER_EVT_LEAVE) {
        a->hover = a->rhover = a->shover = a->form.hot = -1;
        volume_release(a);
        path_release(a);
        a->panning = false;
        wlrail_release(&a->ran);
        wlrail_release(&a->san);
        if (!a->move_key)
            move_stop(a);
        w->redraw = true;
        return;
    } else if (op != LM_WL_POINTER_EVT_BUTTON && op != LM_WL_POINTER_EVT_AXIS) {
        return;
    }
    if (op == LM_WL_POINTER_EVT_BUTTON)
        a->clip.serial = args[0].u;
    if (a->help_open) {
        help_pointer(a, op, args);
        return;
    }
    if (a->person.open) {
        if (op == LM_WL_POINTER_EVT_BUTTON) {
            a->clip.serial = args[0].u;
            if (args[3].u != 1) {
                wlrail_release(&a->ran);
                wlrail_release(&a->san);
            }
        }
        cctvperson_pointer(&a->person, w, op, args, a->px, a->py);
        if (!a->person.open)
            people_look(a);
        return;
    }
    if (a->setup_open && a->single >= 0 && a->arch < 0 && a->form.mode == CCTVFORM_CLOSED) {
        settings_pointer(a, op, args);
        return;
    }
    if (a->form.mode != CCTVFORM_CLOSED) {
        bool menu = false;
        int r = cctvform_pointer(&a->form, w, op, args, a->px, a->py, &menu);
        if (menu)
            a->menu = MENU_FIELD;
        if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1) {
            wlrail_release(&a->ran);
            wlrail_release(&a->san);
        }
        form_result(a, r);
        return;
    }
    struct wlrail L, S;
    rail(a, &L);
    side_rail(a, &S);
    if (op != LM_WL_POINTER_EVT_BUTTON) {
        int h = tile_at(a, a->px, a->py), rh = wlrail_at(&L, w->rpx, w->rpy), sh = wlrail_at(&S, w->rpx, w->rpy);
        if (h != a->hover || rh != a->rhover || sh != a->shover)
            w->redraw = true;
        a->hover = h;
        a->rhover = rh;
        a->shover = sh;
        if (a->pos_open || a->talk_open || a->setup_open)
            w->redraw = true;               /* (what the pointer is on is lit) */
        if (a->vol_drag)
            volume_drag(a, a->px);
        pan_move(a);
        path_move(a);
        if (a->path_open)
            w->redraw = true;
        if (a->single >= 0 && a->arch < 0 && !a->path_open) {
            const struct cam *c = a->cam[a->single];
            w->redraw = true;               /* (the zoom buttons light up) */
            if (op == LM_WL_POINTER_EVT_AXIS && args[1].u == 0 && c->pic.w > 0 && in_rect(c->pic, a->px, a->py) && !talk_at(a, a->px, a->py) &&
                !positions_at(a, a->px, a->py))
                zoom_to(a, lm_fixed_to_double(args[2].f) < 0 ? a->zoom * 1.25 : a->zoom / 1.25, (a->px - c->pic.x) / c->pic.w, (a->py - c->pic.y) / c->pic.h);
        }
        if (a->arch >= 0 && !a->play)
            arch_pointer(a, op, args);
        return;
    }
    if (args[3].u != 1) {
        wlrail_release(&a->ran);
        wlrail_release(&a->san);
        if (args[2].u == 272) {
            volume_release(a);
            path_release(a);
            a->panning = false;
        }
        if (args[2].u == 272 && !a->move_key)
            move_stop(a);
        if (a->arch >= 0 && !a->play)
            arch_pointer(a, op, args);
        w->redraw = true;
        return;
    }
    if (args[2].u == 273) {                 /* the menu of a camera: on its picture or its button */
        int b = wlrail_at(&L, w->rpx, w->rpy);
        if (b >= B_CAM0 && b < B_CAM0 + a->n)
            cam_menu(a, b - B_CAM0);
        else if (b < 0 && a->arch < 0 && wlrail_at(&S, w->rpx, w->rpy) < 0 && a->px < w->bw - WLRAIL_W && a->py < w->bh - STAT_H)
            cam_menu(a, tile_at(a, a->px, a->py));
        return;
    }
    if (args[2].u != 272)
        return;
    int b = wlrail_at(&L, w->rpx, w->rpy);
    if (b >= 0) {
        wlrail_press(&a->ran, b, now_ms());
        if (!L.it[b].idle)
            press_button(a, b);
        w->redraw = true;
        return;
    }
    int sb = wlrail_at(&S, w->rpx, w->rpy);
    if (sb >= 0) {
        wlrail_press(&a->san, sb, now_ms());
        if (!S.it[sb].idle)
            press_side(a, sb);
        w->redraw = true;
        return;
    }
    if (a->play) {
        play_pointer(a, op, args);
        return;
    }
    if (a->arch >= 0) {
        arch_pointer(a, op, args);
        return;
    }
    if (a->path_open) {
        path_press(a);
        w->redraw = true;
        return;
    }
    int pd = pad_at(a, a->px, a->py);
    if (pd != -1) {
        if (pd >= 0)
            move_start(a, pd, 0);
        return;
    }
    struct lm_rect zin, zout;
    if (zoom_buttons(a, &zin, &zout) && (in_rect(zin, a->px, a->py) || in_rect(zout, a->px, a->py)) && !talk_at(a, a->px, a->py) &&
        !positions_at(a, a->px, a->py)) {
        zoom_step(a, in_rect(zin, a->px, a->py));
        return;
    }
    if (a->talk_open) {
        int at = talk_at(a, a->px, a->py);
        if (at == 1) {
            talk_press(a);
        } else if (at == 2) {
            struct cctv_view v = { .volume = -1 };
            if (a->cam[a->single]->ctl)
                cctv_ctl_view(a->cam[a->single]->ctl, &v);
            if (v.volume >= 0) {
                a->vol_drag = true;
                volume_drag(a, a->px);
            }
        } else if (at >= 10) {
            if (at - 10 == a->nsounds)
                sounds_folder(a);
            else
                sound_press(a, at - 10);
        } else if (at == 3 || (at == 0 && !(a->zoom > 1 && tile_at(a, a->px, a->py) >= 0))) {
            talk_close(a);
        } else if (at == 0) {
            pan_start(a);
        }
        w->redraw = true;
        return;
    }
    if (a->pos_open) {                      /* a click beside the panel puts it away */
        int at = positions_at(a, a->px, a->py);
        if (at > 100)
            position_set(a, at - 101);
        else if (at > 0)
            position_go(a, at - 1);
        else if (at == -1 || (at == 0 && !(a->zoom > 1 && tile_at(a, a->px, a->py) >= 0)))
            positions_close(a);
        else if (at == 0)
            pan_start(a);
        w->redraw = true;
        return;
    }
    int t = tile_at(a, a->px, a->py);
    if (t >= 0 && a->single == t && a->zoom > 1)
        pan_start(a);                       /* (zoomed, a press holds the picture; Esc leaves) */
    else if (t >= 0)
        show(a, a->single == t ? -1 : t);
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op == LM_WL_KEYBOARD_EVT_LEAVE) {       /* the release of the key may never come */
        move_stop(a);
        return;
    }
    if (op != LM_WL_KEYBOARD_EVT_KEY)
        return;
    a->clip.serial = args[0].u;
    if (args[3].u == 0) {
        if (a->move_key && args[2].u == a->move_key)
            move_stop(a);
        return;
    }
    uint32_t ks = lm_keymap_keysym(args[2].u, w->mods);
    if (w->mods & LM_MOD_CTRL) {
        if (ks == 'q' || ks == 'Q' || ks == 'w' || ks == 'W')
            w->running = false;
        if (a->form.mode == CCTVFORM_CLOSED && !a->person.open)
            return;                         /* (the cards have Ctrl keys of their own: the clipboard) */
    }
    if (a->form.mode != CCTVFORM_CLOSED) {
        if (w->running)
            form_result(a, cctvform_key(&a->form, w, &a->clip, ks));
        return;
    }
    if (a->help_open) {
        help_key(a, ks);
        return;
    }
    if (a->person.open) {
        if (w->running)
            cctvperson_key(&a->person, w, &a->clip, ks);
        if (!a->person.open)
            people_look(a);
        return;
    }
    if (a->setup_open && a->single >= 0 && a->arch < 0) {
        settings_key(a, ks);
        return;
    }
    if (ks == LM_KS_F1) {                   /* (from every view) */
        help_show(a);
        return;
    }
    if (a->arch >= 0) {
        if (ks >= '1' && ks <= '0' + (uint32_t)a->n)
            show(a, (int)(ks - '1'));
        else if (ks == '0' || ks == 'g')
            show(a, -1);
        else if (a->play)
            play_key(a, ks);
        else
            arch_key(a, ks);
        return;
    }
    if (a->path_open) {                     /* (the arrows must not move the camera now: the path belongs to this view) */
        if (ks == LM_KS_Escape || ks == LM_KS_Return)
            path_close(a);
        return;
    }
    if (a->single >= 0) {                   /* zoom: PgUp / PgDn, = and -, Home; Shift+arrows move what is seen */
        if (ks == LM_KS_Page_Up || ks == '=') {
            zoom_step(a, true);
            return;
        }
        if (ks == LM_KS_Page_Down || ks == '-') {
            zoom_step(a, false);
            return;
        }
        if (a->zoom > 1 && (ks == LM_KS_Home || (ks == LM_KS_Escape && !a->talk_open && !a->pos_open && !a->setup_open))) {
            zoom_reset(a);
            layout(a);
            return;
        }
        if (a->zoom > 1 && (w->mods & LM_MOD_SHIFT) && (ks == LM_KS_Up || ks == LM_KS_Down || ks == LM_KS_Left || ks == LM_KS_Right)) {
            pan_by(a, ks == LM_KS_Left ? -0.2 : ks == LM_KS_Right ? 0.2 : 0, ks == LM_KS_Up ? -0.2 : ks == LM_KS_Down ? 0.2 : 0);
            return;
        }
    }
    if (a->talk_open && args[2].u >= 2 && args[2].u < 11 && (int)args[2].u - 2 < a->nsounds && !(w->mods & LM_MOD_SHIFT)) {
        sound_press(a, (int)args[2].u - 2);         /* the keys 1..9 */
        return;
    }
    if (a->talk_open && (ks == LM_KS_Escape || ks == ' ' || ks == LM_KS_Return)) {
        if (ks == LM_KS_Escape)
            talk_close(a);
        else
            talk_press(a);
        return;
    }
    if (a->pos_open) {                      /* 1..4 go to a position, with Shift set it */
        if (args[2].u >= 2 && args[2].u < 2 + CCTV_POSITIONS) {
            if (w->mods & LM_MOD_SHIFT)
                position_set(a, (int)args[2].u - 2);
            else
                position_go(a, (int)args[2].u - 2);
            return;
        }
        if (ks == LM_KS_Escape) {
            positions_close(a);
            return;
        }
    }
    if (ks == LM_KS_Up || ks == LM_KS_Down || ks == LM_KS_Left || ks == LM_KS_Right) {
        if (a->single < 0)
            note(a, tr("Show one camera alone to move it"));
        else
            move_start(a, ks == LM_KS_Up ? 0 : ks == LM_KS_Down ? 1 : ks == LM_KS_Left ? 2 : 3, args[2].u);
    } else if (ks == '+' || ks == LM_KS_Insert) {
        form_open(a, -1, false);
    } else if (ks == 'e' || ks == 'E' || ks == LM_KS_Delete) {
        if (a->single < 0)
            note(a, tr("Show one camera alone to change it (or right-click it)"));
        else
            form_open(a, a->single, ks == LM_KS_Delete);
    } else if (ks == 'n' || ks == 'N') {
        press_side(a, S_NIGHT);
    } else if (ks == 'p' || ks == 'P') {
        press_side(a, S_POS);
    } else if (ks == 'c' || ks == 'C') {
        press_side(a, S_MORE);
    } else if (ks == 't' || ks == 'T') {
        press_side(a, S_TALK);
    } else if (ks == 'l' || ks == 'L') {
        press_side(a, S_ALARM);
    } else if (ks == 'a' || ks == 'A') {
        press_side(a, S_ARCH);
    } else if (ks == LM_KS_Escape || ks == '0' || ks == 'g')
        show(a, -1);
    else if (ks >= '1' && ks <= '0' + (uint32_t)a->n)
        show(a, (int)(ks - '1'));
    else if (ks == 'r' || ks == 'R')
        press_button(a, B_AGAIN);
    else if (ks == 's' || ks == 'S' || ks == ' ')
        press_side(a, S_SHOT);
    else if (ks == 'v' || ks == 'V')
        press_side(a, S_REC);
    else if (ks == 'm' || ks == 'M')
        press_side(a, S_SOUND);
    else if (ks == 'o' || ks == 'O')
        press_side(a, S_FOLDER);
    else if (ks == 'h' || ks == 'H')
        press_side(a, S_SHARE);
}

static void global_event(struct wlwin *w, uint32_t name, const char *iface, uint32_t ver)
{
    struct app *a = w->data;
    wlclip_global(&a->clip, w, name, iface, ver);
}

/* ---- self test ------------------------------------------------------------------------------------------------------------- */

static int g_fail;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); g_fail++; } } while (0)

struct seen { int n[4]; size_t bytes; int w, h, codec; };
static void count_frame(void *ud, const struct dv_frame *f)
{
    struct seen *s = ud;
    s->n[f->kind]++;
    s->bytes += f->len;
    if (f->kind == DV_VIDEO_KEY) {
        s->w = f->w;
        s->h = f->h;
        s->codec = f->codec;
    }
}

static int selftest(void)
{
    CHECK(nn_selftest());
    static struct wlhelp hp;
    wlhelp_init(&hp, CCTV_HELP, CCTV_HELP_N);
    for (int p = 0; p < CCTV_HELP_N; p++) {
        static const int widths[] = { 270, 500, 680 };
        for (size_t k = 0; k < LM_ARRAY_LEN(widths); k++) {
            hp.page = p;
            hp.lpage = -1;
            wlhelp_layout(&hp, widths[k]);
            CHECK(hp.nl > 3 && hp.nl < WLHELP_MAX && hp.h > 0);
        }
    }
    char h[9];
    dv_hash("", h);
    CHECK(!strcmp(h, "tlJwpbo6"));                           /* the well known value of an empty password */
    /* a stream of frames, with rubbish between, fed in pieces of every size */
    static const uint8_t stream[] = {
        0, 0, 1, 0xfc, 0x12, 6, 68, 243, 0, 0, 0, 0, 4, 0, 0, 0, 'K', 'E', 'Y', '!',          /* 2592 x 1944, H.264 */
        0, 0, 1, 0xfa, 14, 2, 3, 0, 'a', 'u', 'd',
        'j', 'u', 'n', 'k', 0, 0,
        0, 0, 1, 0xfd, 2, 0, 0, 0, 'p', 'p',
        0, 0, 1, 0xf9, 1, 0, 1, 0, 'i',
    };
    for (size_t step = 1; step <= sizeof(stream); step++) {
        struct dv_demux d = { 0 };
        struct seen s = { 0 };
        for (size_t at = 0; at < sizeof(stream); at += step)
            CHECK(dv_demux_feed(&d, stream + at, LM_MIN(step, sizeof(stream) - at), count_frame, &s));
        CHECK(s.n[DV_VIDEO_KEY] == 1 && s.n[DV_VIDEO] == 1 && s.n[DV_AUDIO] == 1 && s.n[DV_INFO] == 1 && s.bytes == 10 && d.skipped == 6);
        CHECK(s.w == 2592 && s.h == 1944 && s.codec == DV_CODEC_H264);
        dv_demux_free(&d);
    }
    char l1[] = "Yard 10.0.0.2 admin two words \n", l2[] = "  # nothing\n", l3[] = "Door 10.0.0.3:1234 u -\n", l4[] = "Bad 10.0.0.4\n", l5[] = "X h:99999 u p\n";
    struct cctv_entry c;
    CHECK(cctvconf_parse(l1, &c) == 1 && !strcmp(c.pass, "two words") && c.port == DV_PORT && !strcmp(c.host, "10.0.0.2"));
    CHECK(cctvconf_parse(l2, &c) == 0);
    CHECK(cctvconf_parse(l3, &c) == 1 && !c.pass[0] && c.port == 1234 && !strcmp(c.host, "10.0.0.3"));
    CHECK(cctvconf_parse(l4, &c) == -1);
    CHECK(cctvconf_parse(l5, &c) == -1);
    struct cctv_entry two[2] = { { "Yard", "10.0.0.2", "admin", "", DV_PORT }, { "Door", "10.0.0.3", "admin", "x y", 1234 } };
    CHECK(!cctvconf_check(&two[0], two, 2, 0, false) && !cctvconf_check(&two[1], two, 2, 1, false));
    CHECK(cctvconf_check(&two[0], two, 2, 1, false) && cctvconf_check(&two[0], two, 2, -1, false));       /* the name is taken */
    static const struct cctv_entry wrong[] = {
        { "", "h", "u", "", 1 }, { "a b", "h", "u", "", 1 }, { "#a", "h", "u", "", 1 }, { "a", "", "u", "", 1 }, { "a", "h h", "u", "", 1 },
        { "a", "h:5", "u", "", 1 }, { "a", "h", "u", "", 0 }, { "a", "fe80::1", "u", "", 5 }, { "a", "h", "", "", 1 }, { "a", "h", "-", "", 1 },
        { "a", "h", "u v", "", 1 }, { "a", "h", "u", "-", 1 }, { "a", "h", "u", " p", 1 }, { "a", "h", "u", "p ", 1 }, { "a", "h", "u", "p\nq", 1 } };
    for (size_t i = 0; i < LM_ARRAY_LEN(wrong); i++)
        CHECK(cctvconf_check(&wrong[i], two, 2, -1, false));
    CHECK(picture_aspect(0, 704, 576) > 1.33 && picture_aspect(0, 704, 576) < 1.34);
    CHECK(picture_aspect(16.0 / 9, 704, 576) > 1.77);
    CHECK(picture_aspect(0, 1920, 1080) > 1.77);
    int ow, oh;
    output_size(4.0 / 3, 2592, 1944, 1920, 1000, &ow, &oh);
    CHECK(ow == 1334 && oh == 1000);
    output_size(4.0 / 3, 704, 576, 4000, 4000, &ow, &oh);
    CHECK(ow == 768 && oh == 576);                           /* never bigger than the source */
    const char *reply = "{ \"Name\" : \"Camera.Param\", \"Camera.Param\" : [ { \"X\" : { \"Mode\" : [\"}\"] }, \"DayNightColor\" : \"0x00000003\", \"Z\" : 5 } ], \"Ret\" : 100 }";
    char *v = dv_config_change(reply, "Camera.Param", "DayNightColor", "0x00000001");
    CHECK(v && !strcmp(v, "[ { \"X\" : { \"Mode\" : [\"}\"] }, \"DayNightColor\" : \"0x00000001\", \"Z\" : 5 } ]"));
    free(v);
    CHECK(!dv_config_change(reply, "Camera.Param", "NoSuch", "1") && !dv_config_change(reply, "Camera.Other", "DayNightColor", "1"));
    CHECK(!dv_config_change(reply, "Camera.Param", "Ret", "1"));                 /* outside the setting */
    CHECK(!dv_config_change("{\"A\":[{\"k\":\"v\"", "A", "k", "w"));             /* cut off */
    printf("%s\n", g_fail ? "selftest FAILED" : "selftest ok");
    return g_fail != 0;
}

/* ---- the card ------------------------------------------------------------------------------------------------------------- */

struct card {
    struct wlwin win;
    struct cam *cam;
    const char *conf, *dir;                 /* the list of cameras; where pictures are saved */
    uint32_t click_ms;
    double px, py;
    bool started;
    bool screen_off;                        /* the monitors sleep (the setting `screen-off`) */
    bool asleep;                            /* ... and so the stream is not asked for */
    bool paused;                            /* the menu's Pause: no stream either; the last picture stays, dimmed */
    bool streaming;                         /* what was last asked of the camera's thread */
    bool fill;                              /* the picture fills the card (cut at two edges) instead of fitting in it */
    struct cctv_job *snap;                  /* Take a picture */
    struct cctv_job *rec;                   /* Record: a connection of its own to the main stream, goes on whatever the card shows */
    int rec_secs;                           /* how long it has recorded (-1 = not yet) */
    bool sound;                             /* the camera's sound is played (while the stream is there) */
    struct cctv_ctl *ctl;                   /* the steering, made when an arrow is first pressed */
    int moving;                             /* the arrow held (0..3, DIRECTION), -1 = none */
    bool in;                                /* the pointer is on the card: the arrows show */
    struct lm_rect pic;                     /* where the picture was painted */
    uint32_t settings;
    char on_all[512];                       /* the setting `gadget-desktop`: the cards on every workspace */
    char note[160];                         /* a word in the title row for a few seconds ("Saved", why a picture failed) */
    int64_t note_until;
};

#define CARD_TOP 28                         /* the title row, as tall as the other cards' (mellagui-gadget's TITLE_H + 2) */
#define CARD_PAD 7
#define CARD_PAD_R 32                       /* the steering arrows: a disc in the picture's corner, shown while the pointer is on the card */

static uint32_t card_veil(int a)            /* the desktop's light touch on a card (hairlines), as mellagui-gadget makes it */
{
    return lm_mix_rgb(lm_theme.card, lm_theme.veil, (double)a / 255.0);
}

static struct lm_rect card_picture_room(const struct wlwin *w)
{
    return (struct lm_rect){ CARD_PAD, CARD_TOP, LM_MAX(w->bw - 2 * CARD_PAD, 0), LM_MAX(w->bh - CARD_TOP - CARD_PAD, 0) };
}

/* The steering arrows' middle, false while they are not shown (the pointer elsewhere, no live picture, too small a picture). */
static bool card_pad_centre(struct card *k, int *cx, int *cy)
{
    if (!k->in || k->paused || k->asleep || !is_live(k->cam) || k->pic.w < 150 || k->pic.h < 100)
        return false;
    *cx = k->pic.x + k->pic.w - CARD_PAD_R - 6;
    *cy = k->pic.y + k->pic.h - CARD_PAD_R - 6;
    return true;
}

/* 0..3 = an arrow (DIRECTION), -2 = elsewhere on the disc, -1 = not on it. */
static int card_pad_at(struct card *k, double x, double y)
{
    int cx, cy;
    if (!card_pad_centre(k, &cx, &cy))
        return -1;
    double dx = x - cx, dy = y - cy;
    if (dx * dx + dy * dy > CARD_PAD_R * CARD_PAD_R)
        return -1;
    if (dx * dx + dy * dy < 8 * 8)
        return -2;
    return fabs(dx) > fabs(dy) ? (dx < 0 ? 2 : 3) : (dy < 0 ? 0 : 1);
}

static void card_paint_pad(struct card *k)
{
    struct wlwin *w = &k->win;
    int cx, cy;
    if (!card_pad_centre(k, &cx, &cy))
        return;
    wlwin_round_fill(w, cx - CARD_PAD_R, cy - CARD_PAD_R, 2 * CARD_PAD_R, 2 * CARD_PAD_R, CARD_PAD_R, lm_theme.card);
    static const int at[4][2] = { { 0, -19 }, { 0, 19 }, { -19, 0 }, { 19, 0 } };
    for (int d = 0; d < 4; d++) {
        int x = cx + at[d][0], y = cy + at[d][1];
        wlwin_round_fill(w, x - 11, y - 11, 22, 22, 11, k->moving == d ? lm_theme.accent : lm_theme.button);
        uint32_t col = k->moving == d ? lm_theme.on_colour : lm_theme.text;
        for (int i = 0; i < 5; i++) {       /* an arrow head, a line at a time */
            if (d < 2)
                wlwin_fill(w, x - i - 1, y + (d == 0 ? i - 3 : 2 - i), 2 * i + 2, 1, col);
            else
                wlwin_fill(w, x + (d == 2 ? i - 3 : 2 - i), y - i - 1, 1, 2 * i + 2, col);
        }
    }
}

static void card_move(struct card *k, int dir)
{
    if (dir == k->moving)
        return;
    if (dir >= 0 && !k->ctl && is_live(k->cam)) {
        struct cam *c = k->cam;
        struct cctv_target t = { .name = c->name, .host = c->host, .port = c->port, .user = c->user, .password = c->pass };
        k->ctl = cctv_ctl_start(&t);
    }
    if (!k->ctl)
        return;
    cctv_ctl_move(k->ctl, dir >= 0 ? DIRECTION[dir] : NULL);    /* (a new direction stops the one before) */
    k->moving = dir;
    k->win.redraw = true;
}

static void card_dump(struct card *k)
{
    struct cam *c = k->cam;
    const char *dump = getenv("MELLAGUI_CCTV_CARD_DUMP");
    char tmp[PATH_MAX];
    if (!dump || snprintf(tmp, sizeof(tmp), "%s.tmp", dump) >= (int)sizeof(tmp))
        return;
    FILE *f = fopen(tmp, "w");              /* (then renamed: a reader never sees half of it) */
    if (!f)
        return;
    pthread_mutex_lock(&c->lock);
    fprintf(f, "card name=%s live=%d have=%d w=%d h=%d asleep=%d paused=%d fill=%d snap=%d sound=%d rec=%d moving=%d\n", c->name, c->state == ST_LIVE,
            c->px && c->w > 0, k->win.bw, k->win.bh, k->asleep, k->paused, k->fill, k->snap != NULL, c->listen, k->rec != NULL, k->moving);
    pthread_mutex_unlock(&c->lock);
    int cx, cy;
    if (card_pad_centre(k, &cx, &cy))
        fprintf(f, "pad %d %d %d\n", cx, cy, CARD_PAD_R);
    fprintf(f, "note %s\n", k->note[0] && now_ms() < k->note_until ? k->note : "-");
    if (fclose(f) != 0 || rename(tmp, dump) < 0)
        unlink(tmp);
}

static void card_setting(struct wlc *c, uint32_t id, uint32_t op, const union lm_arg *args, void *data)
{
    (void)c; (void)id;
    struct card *k = data;
    if (op == LM_MELLAGUI_SETTINGS_V1_EVT_VALUE && !strcmp(args[0].s, "screen-off"))
        k->screen_off = !strcmp(args[1].s, "1");
    if (op == LM_MELLAGUI_SETTINGS_V1_EVT_VALUE && !strcmp(args[0].s, "gadget-desktop"))
        snprintf(k->on_all, sizeof(k->on_all), "%s", args[1].s);
}

static bool card_on_all(const struct card *k)
{
    char name[48], key[52];
    card_name(k->cam->name, name, sizeof(name));
    snprintf(key, sizeof(key), ",%s,", name);
    return strstr(k->on_all, key) != NULL;
}

static void card_global(struct wlwin *w, uint32_t name, const char *iface, uint32_t ver)
{
    (void)ver;
    if (!strcmp(iface, "mellagui_settings_v1"))
        ((struct card *)w->data)->settings = wlc_bind(w->c, w->registry, name, &lm_mellagui_settings_v1_interface, 1, card_setting, w->data);
}

/* Asks the camera's thread for the small stream, or for nothing. A refused login is not tried again by this (`again` = the menu's Connect again). */
static void card_stream(struct card *k, bool on, bool again)
{
    struct cam *c = k->cam;
    struct lm_rect r = card_picture_room(&k->win);
    pthread_mutex_lock(&c->lock);
    c->box_w = r.w * wlwin_scale(&k->win);
    c->box_h = r.h * wlwin_scale(&k->win);
    c->want = on ? WANT_SUB : WANT_NONE;
    c->listen = on && k->sound;
    if (c->state != ST_REFUSED || again)
        c->cmd++;
    if (again && c->state == ST_REFUSED)
        c->state = ST_CONNECTING;
    pthread_mutex_unlock(&c->lock);
    k->streaming = on;
    poke(c);
}

static void card_note(struct card *k, const char *text)
{
    snprintf(k->note, sizeof(k->note), "%s", text);
    k->note_until = now_ms() + 4000;
    k->win.redraw = true;
}

/* The picture in `room`: whole (bars at two sides, the card's colour) or filling it (cut at two sides). Gives where it went. */
static struct lm_rect card_blit(struct wlwin *w, struct lm_rect room, const struct cam *c, bool fill)
{
    double asp = c->aspect > 0 ? c->aspect : (double)c->w / c->h, room_asp = (double)room.w / room.h;
    if (!fill) {
        int pw = LM_MAX(1, (int)(LM_MIN((double)room.w, room.h * asp) + 0.5)), ph = LM_CLAMP((int)(pw / asp + 0.5), 1, room.h);
        struct lm_rect r = { room.x + (room.w - pw) / 2, room.y + (room.h - ph) / 2, pw, ph };
        wlwin_blit(w, r.x, r.y, r.w, r.h, c->px, c->w, c->h, c->w);
        return r;
    }
    int sx = 0, sy = 0, sw = c->w, sh = c->h;            /* the part of the source that has the room's shape (aspect counts non-square pixels) */
    if (asp > room_asp)
        sw = LM_CLAMP((int)(c->w * room_asp / asp + 0.5), 1, c->w), sx = (c->w - sw) / 2;
    else
        sh = LM_CLAMP((int)(c->h * asp / room_asp + 0.5), 1, c->h), sy = (c->h - sh) / 2;
    wlwin_blit(w, room.x, room.y, room.w, room.h, c->px + (size_t)sy * (size_t)c->w + (size_t)sx, sw, sh, c->w);
    return room;
}

/* Darkens what is painted in `r` (the paused picture). */
static void card_darken(struct wlwin *w, struct lm_rect r, double t)
{
    double f = (double)w->pw / LM_MAX(w->bw, 1);
    int x0 = LM_MAX((int)(r.x * f), 0), y0 = LM_MAX((int)(r.y * f), 0), x1 = LM_MIN((int)((r.x + r.w) * f + 0.5), w->pw), y1 = LM_MIN((int)((r.y + r.h) * f + 0.5), w->ph);
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            uint32_t *p = &w->pixels[(size_t)y * (size_t)w->pw + (size_t)x];
            *p = (*p & 0xff000000u) | lm_mix_rgb(*p & 0xffffff, 0x000000, t);
        }
}

static void card_paint(struct wlwin *w)
{
    struct card *k = w->data;
    struct cam *c = k->cam;
    wlwin_round_fill(w, 0, 0, w->bw, w->bh, 12, card_veil(0x2e));         /* the hairline and the body, like every card on the desktop */
    wlwin_round_fill(w, 1, 1, w->bw - 2, w->bh - 2, 11, lm_theme.card);
    struct lm_rect room = card_picture_room(w);
    pthread_mutex_lock(&c->lock);
    enum state st = c->state;
    char msg[240];
    snprintf(msg, sizeof(msg), "%s", c->msg);
    bool have = c->px && c->w > 0 && c->h > 0;
    if (k->streaming) {
        c->box_w = room.w * wlwin_scale(w);
        c->box_h = room.h * wlwin_scale(w);
    }
    struct lm_rect pic = room;
    if (have && room.w > 0 && room.h > 0)
        pic = card_blit(w, room, c, k->fill);
    pthread_mutex_unlock(&c->lock);
    char *press = strstr(msg, " Press R");                  /* (the window's key; the card has the menu's Connect again) */
    if (press)
        *press = 0;
    bool bad = st == ST_REFUSED || st == ST_RETRY;
    if (k->paused && have) {
        card_darken(w, pic, 0.45);
    } else if (!have) {
        wlwin_round_fill(w, room.x, room.y, room.w, room.h, 8, card_veil(0x10));
        centred(w, room, k->paused ? tr("Paused") : k->asleep ? tr("The screen sleeps") : msg[0] ? msg : "...", bad && !k->paused ? lm_theme.error : lm_theme.text_dim);
    }
    k->pic = have ? pic : (struct lm_rect){ 0, 0, 0, 0 };
    card_paint_pad(k);
    if (k->paused && have) {                                /* a pause sign in a disc in the middle */
        int cx = room.x + room.w / 2, cy = room.y + room.h / 2;
        wlwin_round_fill(w, cx - 22, cy - 22, 44, 44, 22, lm_theme.card);
        wlwin_round_fill(w, cx - 8, cy - 10, 6, 20, 2, lm_theme.text);
        wlwin_round_fill(w, cx + 2, cy - 10, 6, 20, 2, lm_theme.text);
    }
    /* the title row: a dot that tells the state, the camera's name, at the right a short word */
    uint32_t dot = k->paused ? lm_theme.text_dim : st == ST_LIVE ? lm_theme.ok : bad ? lm_theme.error : lm_theme.warn;
    int ty = (CARD_TOP - LM_FONT_H) / 2;
    wlwin_round_fill(w, 13, CARD_TOP / 2 - 4, 8, 8, 4, dot);
    char rec[32] = "";
    if (k->rec)
        snprintf(rec, sizeof(rec), k->rec_secs >= 0 ? "REC %d:%02d" : "REC", k->rec_secs / 60, k->rec_secs % 60);
    bool noting = k->note[0] && now_ms() < k->note_until;
    const char *word = noting ? k->note : k->rec ? rec : k->snap ? tr("Taking a picture...") : k->paused ? tr("Paused") : cctv_home(k->conf) ? tr("Home") : "";
    wlwin_round_fill(w, w->bw - 30, (CARD_TOP - 18) / 2, 18, 18, 9, lm_theme.button);       /* the "x" every desktop card has */
    wlwin_text(w, w->bw - 21 - wlcard_text_w("x") / 2, (CARD_TOP - LM_FONT_H) / 2, "x", 1, lm_theme.text, 0);
    int right = w->bw - 36;
    if (k->sound && k->streaming) {                         /* a small loudspeaker while the sound plays */
        speaker_icon(w, right - 7, CARD_TOP / 2, lm_theme.accent, lm_theme.card);
        right -= 22;
    }
    int word_w = word[0] ? LM_MIN(wlcard_text_w(word), w->bw / 2) : 0;
    if (word[0]) {
        bool red = k->rec && !noting;
        if (red)                                            /* (the recording's dot beside its time) */
            wlwin_round_fill(w, right - word_w - 12, CARD_TOP / 2 - 3, 7, 7, 3, lm_theme.error);
        wlwin_text(w, right - word_w, ty, word, 1, red ? lm_theme.error : lm_theme.text_dim, word_w);
        word_w += red ? 12 : 0;
    }
    wlwin_text_bold(w, 28, ty, c->name, 1, lm_theme.text, LM_MAX(right - 28 - word_w - (word_w ? 10 : 0), 0));
    card_dump(k);
}

/* The cameras' window (detached), with this camera shown alone. */
static void card_open_window(struct card *k)
{
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) {
            setsid();
            execl("/proc/self/exe", "mellagui-cctv", "--config", k->conf, "--show", k->cam->name, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
}

static void card_snapshot(struct card *k)
{
    if (k->snap || !is_live(k->cam))
        return;
    struct cam *c = k->cam;
    struct cctv_target t = { .name = c->name, .host = c->host, .port = c->port, .user = c->user, .password = c->pass };
    k->snap = cctv_job_start(&t, CCTV_SNAPSHOT, k->dir, g_ffmpeg);
    card_note(k, k->snap ? tr("Taking a picture...") : tr("Cannot take a picture"));
}

static void card_snap_poll(struct card *k)
{
    if (!k->snap)
        return;
    struct cctv_status st;
    cctv_job_status(k->snap, &st);
    if (st.state != CCTV_DONE && st.state != CCTV_FAILED)
        return;
    if (st.state == CCTV_FAILED)
        fprintf(stderr, "mellagui-cctv: %s: %s\n", k->cam->name, st.msg);
    card_note(k, st.state == CCTV_DONE && st.file[0] ? tr("Picture saved") : tr("No picture"));
    cctv_job_free(k->snap);
    k->snap = NULL;
}

static void card_record(struct card *k)
{
    if (k->rec) {
        cctv_job_stop(k->rec);              /* (it ends its file; card_rec_poll puts it away) */
        card_note(k, tr("Finishing the recording..."));
        return;
    }
    if (!is_live(k->cam))
        return;
    struct cam *c = k->cam;
    struct cctv_target t = { .name = c->name, .host = c->host, .port = c->port, .user = c->user, .password = c->pass };
    k->rec = cctv_job_start(&t, CCTV_RECORD, k->dir, g_ffmpeg);
    k->rec_secs = -1;
    if (!k->rec)
        card_note(k, tr("Cannot record"));
    k->win.redraw = true;
}

static void card_rec_poll(struct card *k)
{
    if (!k->rec)
        return;
    struct cctv_status st;
    cctv_job_status(k->rec, &st);
    int secs = st.state == CCTV_RECORDING ? (int)((now_ms() - st.since_ms) / 1000) : -1;
    if (secs != k->rec_secs) {
        k->rec_secs = secs;
        k->win.redraw = true;
    }
    if (st.state != CCTV_DONE && st.state != CCTV_FAILED)
        return;
    if (st.state == CCTV_FAILED)
        fprintf(stderr, "mellagui-cctv: %s: %s\n", k->cam->name, st.msg);
    card_note(k, st.state == CCTV_DONE && st.files ? tr("Recording saved") : tr("Nothing was recorded"));
    cctv_job_free(k->rec);
    k->rec = NULL;
}

enum { CM_PAUSE, CM_SOUND, CM_PICTURE, CM_RECORD, CM_FILL, CM_AGAIN, CM_OPEN, CM_CLOSE, CM_REMOVE, CM_HOME, CM_DESK };

static void card_pointer(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct card *k = w->data;
    if (op == LM_WL_POINTER_EVT_ENTER || op == LM_WL_POINTER_EVT_MOTION) {
        int at = op == LM_WL_POINTER_EVT_ENTER ? 2 : 1;
        k->px = lm_fixed_to_double(args[at].f);
        k->py = lm_fixed_to_double(args[at + 1].f);
        if (!k->in) {
            k->in = true;
            w->redraw = true;               /* (the arrows show) */
        }
        return;
    }
    if (op == LM_WL_POINTER_EVT_LEAVE) {
        card_move(k, -1);
        k->in = false;
        w->redraw = true;
        return;
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u == 0 && args[2].u == 272) {
        card_move(k, -1);                   /* an arrow let go */
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON || args[3].u != 1)
        return;
    if (args[2].u == 273) {
        struct cam *c = k->cam;
        pthread_mutex_lock(&c->lock);
        bool live = c->state == ST_LIVE, stuck = c->state == ST_REFUSED || c->state == ST_RETRY;
        pthread_mutex_unlock(&c->lock);
        card_move(k, -1);
        char menu[400];                     /* (in the order of CM_*; "~" = cannot be chosen now) */
        snprintf(menu, sizeof(menu), tr("%s\n%s%s\n%sTake a picture\n%s%s\n%s\n%sConnect again\nOpen Cameras\nClose\nTake this card off the desktop\n%s"),
                 k->paused ? tr("Resume") : tr("Pause"), k->paused || k->asleep ? "~" : "", k->sound ? tr("Sound off") : tr("Sound on"),
                 live && !k->paused && !k->snap ? "" : "~", live || k->rec ? "" : "~", k->rec ? tr("Stop recording") : tr("Record"),
                 k->fill ? tr("Show the whole picture") : tr("Fill the card"), stuck && !k->paused && !k->asleep ? "" : "~",
                 cctv_home(k->conf) ? tr("I am away: alert mails on") : tr("I am home: no alert mails"));
        size_t used = strlen(menu);
        snprintf(menu + used, sizeof(menu) - used, "\n%s", card_on_all(k) ? tr("Only on this workspace") : tr("Show on all workspaces"));
        wlwin_menu(w, menu);
        return;
    }
    if (args[2].u != 272)
        return;
    double px = k->px, py = k->py;
    if (px >= w->bw - 30 && px < w->bw - 12 && py >= (CARD_TOP - 18) / 2 && py < (CARD_TOP - 18) / 2 + 18) {
        card_remove(k->cam->name);          /* off the desktop, like the menu's last line */
        w->running = false;
        return;
    }
    uint32_t edges = (px < 8 ? 4u : 0) | (px >= w->bw - 8 ? 8u : 0) | (py >= w->bh - 8 ? 2u : 0) | (py < 4 ? 1u : 0);
    int arrow = edges ? -1 : card_pad_at(k, px, py);
    if (arrow >= 0) {
        card_move(k, arrow);                /* while it is held */
    } else if (arrow == -2) {
        /* (the disc's middle: nothing; the card is not dragged from it) */
    } else if (edges) {
        wlwin_resize(w, args[0].u, edges);
    } else if (k->click_ms && args[1].u - k->click_ms < (uint32_t)lm_metrics.double_click_ms) {
        k->click_ms = 0;
        card_open_window(k);
    } else {
        k->click_ms = args[1].u;
        wlwin_move(w, args[0].u);
    }
}

static void card_menu(struct wlwin *w, int index)
{
    struct card *k = w->data;
    switch (index) {
    case CM_PAUSE:
        k->paused = !k->paused;
        w->redraw = true;                   /* (the loop asks the camera's thread) */
        break;
    case CM_SOUND:
        k->sound = !k->sound;
        pthread_mutex_lock(&k->cam->lock);
        k->cam->listen = k->sound && k->streaming;
        pthread_mutex_unlock(&k->cam->lock);
        w->redraw = true;
        break;
    case CM_PICTURE:
        card_snapshot(k);
        break;
    case CM_RECORD:
        card_record(k);
        break;
    case CM_FILL:
        k->fill = !k->fill;
        w->redraw = true;
        break;
    case CM_AGAIN:
        card_stream(k, true, true);
        break;
    case CM_OPEN:
        card_open_window(k);
        break;
    case CM_CLOSE:                          /* only now: the file stays, so the card is back at the next login */
        w->running = false;
        break;
    case CM_HOME:
        cctv_home_set(k->conf, !cctv_home(k->conf));
        w->redraw = true;
        break;
    case CM_DESK: {
        char v[80], name[48];
        card_name(k->cam->name, name, sizeof(name));
        snprintf(v, sizeof(v), "%s %s", name, card_on_all(k) ? "here" : "all");
        if (k->settings)
            WLC_SEND(k->win.c, k->settings, LM_MELLAGUI_SETTINGS_V1_REQ_SET, { .s = "gadget-desktop" }, { .s = v });
        break;
    }
    case CM_REMOVE:
        card_remove(k->cam->name);
        w->running = false;
        break;
    }
    card_dump(k);
}

/* mellagui-cctv --card NAME: the small stream of one camera in a card on the desktop, until the card is taken away or the session ends. */
static int card_main(struct cam *c, const char *conf, const char *dir)
{
    char lock[PATH_MAX], app_id[48] = "mellagui.gadget.", text[32];
    if (!card_lock_path(c->name, lock, sizeof(lock)))
        return 1;
    int lfd = open(lock, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (lfd < 0 || flock(lfd, LOCK_EX | LOCK_NB) < 0)
        return 0;                           /* it is there already */
    int n = snprintf(text, sizeof(text), "%d\n", (int)getpid());
    if (ftruncate(lfd, 0) < 0 || pwrite(lfd, text, (size_t)n, 0) != n)
        return 1;
    card_name(c->name, app_id + 16, sizeof(app_id) - 16);
    g_ffmpeg = ffpipe_ffmpeg_path();
    static struct card k;
    k.cam = c;
    k.moving = -1;
    k.conf = conf;
    k.dir = dir;
    static const struct wlwin_ops ops = { .paint = card_paint, .global = card_global, .pointer = card_pointer, .menu = card_menu };
    wlwin_argb();
    if (wlwin_connect(&k.win, "mellagui-cctv", &ops, &k) < 0 || wlwin_open(&k.win, c->name, app_id, 320, 240, 160, 120) < 0)
        return 1;
    struct sigaction sa = { .sa_handler = on_end };
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    if (!cam_run(c))
        return 1;
    bool shown_note = false;
    while (k.win.running && !g_end) {
        bool want = !k.screen_off && !k.paused;             /* nobody sees a sleeping monitor or a paused card: no stream, no decoder */
        if (k.win.configured && (!k.started || k.asleep != k.screen_off || k.streaming != want)) {
            k.started = true;
            k.asleep = k.screen_off;
            card_stream(&k, want, false);
            k.win.redraw = true;
            card_dump(&k);
        }
        bool noting = k.note[0] && now_ms() < k.note_until;
        if (shown_note && !noting)
            k.win.redraw = true;            /* (the word goes) */
        shown_note = noting;
        if (!wlwin_step(&k.win, !want && !k.snap && !k.rec && !noting ? 1000 : k.rec && !want ? 250 : 40))
            break;
        card_snap_poll(&k);
        card_rec_poll(&k);
        pthread_mutex_lock(&c->lock);
        if (c->serial != c->seen) {
            c->seen = c->serial;
            k.win.redraw = true;
        }
        pthread_mutex_unlock(&c->lock);
    }
    if (k.snap)
        cctv_job_free(k.snap);              /* (waits for it) */
    if (k.rec)
        cctv_job_free(k.rec);               /* (stops it: the file is finished) */
    if (k.ctl)
        cctv_ctl_free(k.ctl);               /* (stops a movement) */
    pthread_mutex_lock(&c->lock);
    c->quit = true;
    pthread_mutex_unlock(&c->lock);
    poke(c);
    cam_free(c);
    wlwin_destroy(&k.win);
    return 0;
}

/* ---- main ----------------------------------------------------------------------------------------------------------------- */

int main(int argc, char **argv)
{
    wlwin_hidpi();
    lm_theme_load_env();
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_DFL);                           /* (the file manager hands SIG_IGN on: the converter's end would not be seen) */
    const char *cli_conf = NULL;
    int win_w = 1000, win_h = 500;
    bool list = false, watch = false;
    const char *lapse = NULL, *card = NULL, *show_first = NULL;
    int every = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--selftest"))
            return selftest();
        if (!strcmp(argv[i], "--home") || !strcmp(argv[i], "--away") || !strcmp(argv[i], "--mode")) {    /* (a --config before this counts) */
            char list_of[PATH_MAX];
            conf_path(list_of, sizeof(list_of), cli_conf);
            if (strcmp(argv[i], "--mode") && !cctv_home_set(list_of, !strcmp(argv[i], "--home"))) {
                fprintf(stderr, "mellagui-cctv: it could not be written\n");
                return 1;
            }
            puts(cctv_home(list_of) ? "home" : "away");
            return 0;
        }
        if (!strcmp(argv[i], "--list")) {
            list = true;
        } else if (!strcmp(argv[i], "--watch")) {
            watch = true;
        } else if (!strcmp(argv[i], "--path-test") && i + 2 < argc) {      /* FILE PATH [-v] */
            int path[CCTV_PATH_N];
            if (!cctv_path_parse(argv[i + 2], path)) {
                fprintf(stderr, "mellagui-cctv: a path is two sides, each from the door to the exit: X1,Y1,X2,Y2,X3,Y3,X4,Y4 in thousandths of the picture\n");
                return 2;
            }
            return cctv_path_test(argv[i + 1], path, ffpipe_ffmpeg_path(), i + 3 < argc && !strcmp(argv[i + 3], "-v"));
        } else if (!strcmp(argv[i], "--face-test") && i + 1 < argc) {      /* FILE [PICTURE OF A PERSON] */
            return faceid_test(argv[i + 1], i + 2 < argc ? argv[i + 2] : NULL, ffpipe_ffmpeg_path());
        } else if ((!strcmp(argv[i], "--learn") && i + 2 < argc) || (!strcmp(argv[i], "--who") && i + 1 < argc) || !strcmp(argv[i], "--people")) {
            char list_of[PATH_MAX], people[PATH_MAX];       /* (a --config before this counts) */
            conf_path(list_of, sizeof(list_of), cli_conf);
            cctv_people_dir(people, sizeof(people), list_of);
            if (!strcmp(argv[i], "--learn"))                /* NAME FILE... */
                return cctv_people_learn(people, argv[i + 1], argc - i - 2, argv + i + 2, ffpipe_ffmpeg_path());
            return !strcmp(argv[i], "--who") ? cctv_people_tell(people, argv[i + 1], ffpipe_ffmpeg_path()) : cctv_people_print(people, ffpipe_ffmpeg_path());
        } else if (!strcmp(argv[i], "--whois") && i + 1 < argc) {      /* CAMERA: who is there (the watcher's helper, cctvwho.h) */
            char list_of[PATH_MAX], people[PATH_MAX], said[200];
            conf_path(list_of, sizeof(list_of), cli_conf);
            cctv_people_dir(people, sizeof(people), list_of);
            static struct cctv_entry e[CCTV_MAX];
            int n = cctvconf_load(list_of, e, said, sizeof(said));
            for (int k = 0; k < n; k++)
                if (!strcmp(e[k].name, argv[i + 1])) {
                    struct cctv_target t = { .name = e[k].name, .host = e[k].host, .port = e[k].port, .user = e[k].user, .password = e[k].pass };
                    return cctv_who(&t, people, ffpipe_ffmpeg_path());
                }
            fprintf(stderr, "mellagui-cctv: no camera %s\n", argv[i + 1]);
            return 1;
        } else if (!strcmp(argv[i], "--cast") && i + 4 < argc) {       /* CAMERA IP PORT TVNAME: the window's helper (cctvcast.h) */
            char list_of[PATH_MAX], said[200];
            conf_path(list_of, sizeof(list_of), cli_conf);
            static struct cctv_entry e[CCTV_MAX];
            int n = cctvconf_load(list_of, e, said, sizeof(said));
            struct tvcast_dev tv = { .port = atoi(argv[i + 3]) };
            snprintf(tv.ip, sizeof(tv.ip), "%s", argv[i + 2]);
            snprintf(tv.name, sizeof(tv.name), "%s", argv[i + 4]);
            for (int k = 0; k < n; k++)
                if (!strcmp(e[k].name, argv[i + 1])) {
                    struct cctv_target t = { .name = e[k].name, .host = e[k].host, .port = e[k].port, .user = e[k].user, .password = e[k].pass };
                    return cctv_cast_run(&t, &tv, ffpipe_ffmpeg_path());
                }
            printf("error no camera %s\n", argv[i + 1]);
            return 1;
        } else if (!strcmp(argv[i], "--card") && i + 1 < argc) {
            card = argv[++i];
        } else if (!strcmp(argv[i], "--show") && i + 1 < argc) {      /* NAME: the window starts with this camera shown alone (the card's Open Cameras) */
            show_first = argv[++i];
        } else if (!strcmp(argv[i], "--timelapse") && i + 1 < argc) {
            lapse = argv[++i];
        } else if (!strcmp(argv[i], "--every") && i + 1 < argc) {
            every = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--config") && i + 1 < argc) {
            cli_conf = argv[++i];
        } else if (!strcmp(argv[i], "--size") && i + 1 < argc) {
            char junk;
            if (sscanf(argv[++i], "%dx%d%c", &win_w, &win_h, &junk) != 2 || win_w < 520 || win_h < 440) {
                fprintf(stderr, "mellagui-cctv: --size wants a size like 960x440\n");
                return 2;
            }
        } else {
            fprintf(stderr, "usage: mellagui-cctv [--config FILE] [--size WxH] [--show NAME] | --card NAME | --list | --selftest | --watch\n");
            return 2;
        }
    }
    static struct app a;
    static char path[PATH_MAX];
    conf_path(path, sizeof(path), cli_conf);
    a.conf = path;
    a.single = a.hover = a.rhover = a.shover = a.moving = a.arch = a.click_row = a.pos_ask = -1;
    a.playing = -1;
    a.zoom = 1;
    a.zx = a.zy = 0.5;
    load_conf(&a);
    const char *dir = getenv("MELLAGUI_CCTV_DIR"), *home = getenv("HOME");
    if (dir && *dir)
        snprintf(a.dir, sizeof(a.dir), "%s", dir);
    else
        snprintf(a.dir, sizeof(a.dir), "%s/CCTV", home ? home : ".");
    const char *alarms = getenv("MELLAGUI_CCTV_ALARMS");
    if (alarms && *alarms) {
        snprintf(a.wants_path, sizeof(a.wants_path), "%s", alarms);
    } else {                                /* beside the list of cameras */
        const char *slash = strrchr(path, '/');
        snprintf(a.wants_path, sizeof(a.wants_path), "%.*scctv-alarms.conf", slash ? (int)(slash - path + 1) : 0, path);
    }
    const char *names[MAX_CAMS];
    for (int i = 0; i < a.n; i++)
        names[i] = a.cam[i]->name;
    cctv_wants_load(a.wants_path, names, a.want, a.n);
    if (lapse) {
        for (int i = 0; i < a.n; i++)
            if (!strcmp(a.cam[i]->name, lapse)) {
                const struct cam *c = a.cam[i];
                struct cctv_target t = { .name = c->name, .host = c->host, .port = c->port, .user = c->user, .password = c->pass };
                return cctv_lapse_run(&t, every, a.dir, ffpipe_ffmpeg_path());
            }
        fprintf(stderr, "mellagui-cctv: no camera called %s\n", lapse);
        return 1;
    }
    if (card) {
        for (int i = 0; i < a.n; i++)
            if (!strcmp(a.cam[i]->name, card))
                return card_main(a.cam[i], path, a.dir);
        fprintf(stderr, "mellagui-cctv: no camera called %s\n", card);
        return 0;                           /* (not an error to be complained about at every start of the session) */
    }
    if (watch)
        return a.n ? cctv_watch(path, a.wants_path, a.dir, ffpipe_ffmpeg_path()) : 0;
    if (list) {
        for (int i = 0; i < a.n; i++)
            printf("%s\t%s:%d\t%s\t%s\n", a.cam[i]->name, a.cam[i]->host, a.cam[i]->port, a.cam[i]->user, a.cam[i]->pass[0] ? "password set" : "no password");
        if (!a.n)
            fprintf(stderr, "mellagui-cctv: %s (%s)\n", a.conf_note, a.conf);
        return a.n ? 0 : 1;
    }
    for (int i = 0; show_first && i < a.n; i++)
        if (!strcmp(a.cam[i]->name, show_first))
            a.single = i;                   /* (the first layout and connections follow it) */
    g_ffmpeg = ffpipe_ffmpeg_path();
    g_dump = getenv("MELLAGUI_CCTV_DUMP");
    wlrail_init(&a.ran);
    wlrail_init(&a.san);
    wlhelp_init(&a.help, CCTV_HELP, CCTV_HELP_N);
    a.pick_person = -1;
    watcher_start(&a);
    static const struct wlwin_ops ops = { .paint = paint, .global = global_event, .pointer = pointer_event, .keyboard = keyboard_event, .menu = menu_event };
    if (wlwin_connect(&a.win, "mellagui-cctv", &ops, &a) < 0)
        return 1;
    wlwin_set_inset(&a.win, WLRAIL_W);
    if (wlwin_open(&a.win, "Cameras", "mellagui.cctv", win_w, win_h, 520, 450) < 0)
        return 1;
    wlclip_attach(&a.clip, &a.win);
    for (int i = 0; i < a.n; i++)
        if (!cam_run(a.cam[i])) {
            fprintf(stderr, "mellagui-cctv: cannot start a thread\n");
            return 1;
        }
    struct sigaction sa = { .sa_handler = on_end };
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    bool connected = false;
    a.started = true;
    while (a.win.running && !g_end) {
        if (!connected && a.win.configured) {       /* connect when the room for the pictures is known */
            layout(&a);
            set_wants(&a);
            connected = true;
        }
        struct wlrail L;
        rail(&a, &L);
        int timeout = wlrail_loop(&a.win, &a.ran, &L, a.rhover, a.n ? 30 : -1);
        struct wlrail S;
        side_rail(&a, &S);
        timeout = wlrail_loop(&a.win, &a.san, &S, a.shover, timeout);
        if ((cctvform_busy(&a.form) || cctvperson_busy(&a.person)) && (timeout < 0 || timeout > 100))
            timeout = 100;
        bool patrols = false;
        for (int i = 0; i < a.n; i++)
            patrols |= a.cam[i]->patrol_s != 0;
        if ((patrols || a.setup_open) && (timeout < 0 || timeout > 200))
            timeout = 200;
        if ((a.tv_pid || a.tv_find.pid) && (timeout < 0 || timeout > 200))
            timeout = 200;
        if (a.talk && (timeout < 0 || timeout > 60))
            timeout = 60;                   /* (the meter, and the thread that ends by itself) */
        if (!wlwin_step(&a.win, timeout))
            break;
        if (cctvform_tick(&a.form))
            a.win.redraw = true;
        if (cctvperson_tick(&a.person)) {
            people_look(&a);
            a.win.redraw = true;
        }
        collect_jobs(&a);
        tv_poll(&a);
        watch_steering(&a);
        collect_arch(&a);
        talk_poll(&a);
        more_poll(&a);
        if (a.pos_ask >= 0 && now_ms() >= a.pos_ask_until) {
            a.pos_ask = -1;
            a.win.redraw = true;
        }
        if (a.note[0] && now_ms() >= a.note_until) {
            a.note[0] = 0;
            a.win.redraw = true;
        }
        for (int i = 0; i < a.n + (a.play != NULL); i++) {
            struct cam *c = i < a.n ? a.cam[i] : &a.play->cam;
            pthread_mutex_lock(&c->lock);
            if (c->serial != c->seen) {
                c->seen = c->serial;
                a.win.redraw = true;
            }
            pthread_mutex_unlock(&c->lock);
        }
    }
    for (int i = 0; i < a.n; i++) {
        struct cam *c = a.cam[i];
        pthread_mutex_lock(&c->lock);
        c->quit = true;
        pthread_mutex_unlock(&c->lock);
        poke(c);
    }
    talk_close(&a);
    tv_stop(&a);
    tvcast_find_cancel(&a.tv_find);
    cctvform_close(&a.form);
    cctvperson_close(&a.person);
    wlpicker_free(&a.person.pick);
    playback_free(a.play);
    cctv_arch_free(a.list);
    cctv_arch_free(a.fetch);
    for (int i = 0; i < a.n; i++) {         /* a camera that moves is stopped before anything else */
        cctv_ctl_free(a.cam[i]->ctl);
        a.cam[i]->ctl = NULL;
    }
    for (int i = 0; i < a.n; i++)           /* all are told first, so that they finish side by side */
        if (a.cam[i]->rec)
            cctv_job_stop(a.cam[i]->rec);
    for (int i = 0; i < a.n; i++)
        cam_free(a.cam[i]);
    wlclip_release(&a.clip);
    wlwin_destroy(&a.win);
    return 0;
}
