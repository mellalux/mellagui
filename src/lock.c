/*
 * Screen lock. See lock.h for the contract.
 */
#include "lock.h"
#include "tobiidev.h"
#include "audio.h"
#include "idleinhibit.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <linux/input-event-codes.h>

#include "backend.h"
#include "clockfmt.h"
#include "input.h"
#include "keymap.h"
#include "log.h"
#include "loop.h"
#include "render.h"
#include "saver.h"
#include "screenoff.h"
#include "seat.h"
#include "settings.h"
#include "sha256.h"
#include "wm.h"
#include "lang.h"

#define SALT_LEN 16
#define HASH_LEN 32
#define DEFAULT_ITER 200000u
#define MIN_ITER 1000u
#define MAX_ITER 10000000u
#define FREE_TRIES 3                 /* wrong attempts before the delay starts */
#define BASE_DELAY_MS 5000u
#define MAX_DELAY_MS 300000u
#define MAX_TIMEOUT_MIN 1440
#define MAX_BLANK_MIN 240
#define DEFAULT_BLANK_MIN 1

enum kind { KIND_NONE, KIND_PASSWORD, KIND_PIN };

#define LM_FACE_DOTS 4
#define DEFAULT_FACE_WAIT_S 4   /* a monitor that was in standby takes some seconds to show a picture */
#define MAX_FACE_WAIT_S 15
#define LM_FACE_DOT_MS 900           /* (mellagui-face has the same numbers) */

struct lm_lock {
    struct lm_server *srv;
    /* opening by face (lock.conf face= and faceprints=): mellagui-face looks into the camera when somebody touches the computer */
    bool face;
    uint8_t face_hash[LM_SHA256_LEN];   /* of the file of prints as it was when the user turned it on: another file does not open the screen */
    struct lm_proc *face_job;
    int face_tries;                     /* looks that failed since the screen was locked */
    bool face_failed;                   /* the last one did: the input stays until another is asked for */
    uint64_t locked_at;
    int face_wait_s;                    /* after the monitors woke, the look starts this much later (lock.conf facewait=) */
    struct lm_timer *face_delay;
    bool face_waiting;                  /* ... and that time is running */
    bool face_free;                     /* the look after a wake-up: if it fails it is not counted and one more follows by itself */
    struct lm_timer *face_anim;         /* repaints while the dot shows */
    double dot[LM_FACE_DOTS][2];        /* this look's places of the dot (fractions of the screen) ... */
    uint64_t dot_t0;                    /* ... and when the first one comes (CLOCK_MONOTONIC ms) */
    int on_dot;                         /* the last dot the helper said the gaze has come to, -1 none, */
    uint64_t on_at;                     /* and since when */
    /* what lock.conf holds */
    enum kind kind;
    uint32_t iter;
    uint8_t salt[SALT_LEN], hash[HASH_LEN];
    uint64_t eat_enter_until;        /* after an unlock by length (no Enter pressed): an Enter pressed out of habit within this time is eaten, it must not reach the window under the lock */
    uint32_t eating;                 /* the Enter being eaten (its release is eaten too) */
    int secret_len;                  /* characters (code points) the secret has, 0 = not known yet: typing that many tries it without Enter (learnt at the first unlock of an old file) */
    int timeout_min;
    bool lock_on_start;
    int blank_min;                   /* monitors go to standby this long after the last input while locked, 0 = never */
    bool vt_switch;                  /* Ctrl+Alt+F1..F12 works while locked (default yes) */
    int pending_act;                 /* locked on purpose to ask for the secret before an action: LM_LOCK_ACT_* (quit, suspend, restart, shutdown), 0 none */
    bool pending_temp;               /* ... and the screen was not locked before: cancelling unlocks it again */
    struct lm_proc *sudo_job;        /* the account's password is being checked (suspend / restart / shutdown with config.sudo_prog) */
    /* run time */
    bool locked;
    bool blanked;                    /* we put the monitors in standby */
    char input[LM_LOCK_MAX_SECRET + 1];
    size_t len;                      /* bytes in input */
    int nchars;                      /* code points in input */
    int fails;                       /* consecutive wrong secrets (lock screen and lm_lock_apply together) */
    uint64_t blocked_until;          /* lm_now_ms(): no attempts before this */
    /* The same for changing the lock through the settings (lm_lock_apply). A separate counter: a program that spams wrong
     * secrets there must not be able to keep the lock screen's own delay running (a denial of service on unlocking). */
    int set_fails;
    uint64_t set_blocked_until;
    char message[64];
    char status[24];
    uint64_t last_activity;
    struct lm_timer *tick;           /* 1 s: idle check, countdown, clock */
    char shown_clock[16];
    int shown_wait;
};

/* ---- small helpers ------------------------------------------------------------------------------------------- */

static uint64_t unit_ms(void)
{
    const char *e = getenv("MELLAGUI_LOCK_UNIT_MS");      /* a "minute" in milliseconds; tests make it short */
    long v = e ? atol(e) : 0;
    return v > 0 ? (uint64_t)v : 60000u;
}

static uint32_t delay_for(int fails)
{
    if (fails < FREE_TRIES)
        return 0;
    const char *e = getenv("MELLAGUI_LOCK_DELAY_MS");     /* tests */
    long base = e ? atol(e) : 0;
    uint64_t d = base > 0 ? (uint64_t)base : BASE_DELAY_MS;
    for (int i = FREE_TRIES + 1; i <= fails && d < MAX_DELAY_MS; i++)
        d *= 2;
    return d > MAX_DELAY_MS ? MAX_DELAY_MS : (uint32_t)d;
}

static uint32_t iterations_for_new(void)
{
    const char *e = getenv("MELLAGUI_LOCK_ITER");        /* tests: the 200000 default takes ~0.1 s per check */
    long v = e ? atol(e) : 0;
    if (v >= (long)MIN_ITER && v <= (long)MAX_ITER)
        return (uint32_t)v;
    return DEFAULT_ITER;
}

static void update_timer(struct lm_lock *l);

/* Suspend, restart and shutdown ask for the account's own password, checked by sudo (so it must be a sudo user's). */
static bool asks_sudo(const struct lm_lock *l)
{
    return l->pending_act >= LM_LOCK_ACT_SUSPEND && l->srv->config.sudo_prog;
}

static int wait_seconds(const struct lm_lock *l)
{
    uint64_t now = lm_now_ms();
    return l->blocked_until > now ? (int)((l->blocked_until - now + 999) / 1000) : 0;
}

static void hash_secret(const struct lm_lock *l, const char *secret, size_t len, uint8_t out[HASH_LEN])
{
    lm_pbkdf2_sha256(secret, len, l->salt, SALT_LEN, l->iter, out, HASH_LEN);
}

static bool verify(const struct lm_lock *l, const char *secret, size_t len)
{
    uint8_t h[HASH_LEN];
    hash_secret(l, secret, len, h);
    bool ok = lm_ct_equal(h, l->hash, HASH_LEN);
    lm_secure_zero(h, sizeof(h));
    return ok;
}

static int set_wait_seconds(const struct lm_lock *l)
{
    uint64_t now = lm_now_ms();
    return l->set_blocked_until > now ? (int)((l->set_blocked_until - now + 999) / 1000) : 0;
}

static void note_set_failure(struct lm_lock *l)
{
    if (l->set_fails < 1000)
        l->set_fails++;
    uint32_t d = delay_for(l->set_fails);
    l->set_blocked_until = d ? lm_now_ms() + d : 0;
}

static void note_failure(struct lm_lock *l)
{
    if (l->fails < 1000)
        l->fails++;
    uint32_t d = delay_for(l->fails);
    l->blocked_until = d ? lm_now_ms() + d : 0;
}

static void announce(struct lm_lock *l)
{
    lm_settings_changed(l->srv->settings);
}

static void repaint(struct lm_lock *l)
{
    if (l->srv->render)
        lm_render_damage_all(l->srv->render);
}

static void wipe_input(struct lm_lock *l)
{
    lm_secure_zero(l->input, sizeof(l->input));
    l->len = 0;
    l->nchars = 0;
}

static void set_status(struct lm_lock *l, const char *s)
{
    snprintf(l->status, sizeof(l->status), "%s", s);
}

/* ---- lock.conf ------------------------------------------------------------------------------------------------ */

static void mkdir_parents(char *path)
{
    for (char *p = path + 1; *p; p++) {
        if (*p != '/')
            continue;
        *p = 0;
        if (mkdir(path, 0700) < 0 && errno != EEXIST) {
            *p = '/';
            return;
        }
        *p = '/';
    }
}

static bool load(struct lm_lock *l)
{
    const char *path = l->srv->config.lock_path;
    FILE *f = path ? fopen(path, "r") : NULL;
    if (!f)
        return false;
    struct stat st;
    if (fstat(fileno(f), &st) == 0 && (st.st_mode & 077))
        lm_warn("lock: %s is readable by others (mode %o); chmod 600 it", path, (unsigned)(st.st_mode & 0777));
    enum kind kind = KIND_NONE;
    uint32_t iter = 0;
    uint8_t salt[SALT_LEN], hash[HASH_LEN];
    bool have_salt = false, have_hash = false;
    int timeout = 0, blank = DEFAULT_BLANK_MIN, slen = 0;
    bool start = false, vt = true, face = false, have_prints = false;
    uint8_t prints[LM_SHA256_LEN] = {0};
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char *eq = strchr(line, '=');
        if (line[0] == '#' || !eq)
            continue;
        *eq = 0;
        char *val = eq + 1;
        val[strcspn(val, "\r\n")] = 0;
        if (!strcmp(line, "kind"))
            kind = !strcmp(val, "password") ? KIND_PASSWORD : !strcmp(val, "pin") ? KIND_PIN : KIND_NONE;
        else if (!strcmp(line, "iter"))
            iter = (uint32_t)strtoul(val, NULL, 10);
        else if (!strcmp(line, "salt"))
            have_salt = lm_hex_decode(val, salt, SALT_LEN);
        else if (!strcmp(line, "hash"))
            have_hash = lm_hex_decode(val, hash, HASH_LEN);
        else if (!strcmp(line, "timeout"))
            timeout = atoi(val);
        else if (!strcmp(line, "start"))
            start = atoi(val) != 0;
        else if (!strcmp(line, "blank"))
            blank = atoi(val);
        else if (!strcmp(line, "vt"))
            vt = atoi(val) != 0;
        else if (!strcmp(line, "len"))
            slen = atoi(val);
        else if (!strcmp(line, "face"))
            face = atoi(val) != 0;
        else if (!strcmp(line, "facewait"))
            l->face_wait_s = LM_CLAMP(atoi(val), 0, MAX_FACE_WAIT_S);
        else if (!strcmp(line, "faceprints"))
            have_prints = lm_hex_decode(val, prints, LM_SHA256_LEN);
    }
    fclose(f);
    if (kind == KIND_NONE || !have_salt || !have_hash || iter < MIN_ITER || iter > MAX_ITER) {
        lm_warn("lock: %s is not a valid lock file; the screen lock is off", path);
        return false;
    }
    l->kind = kind;
    l->iter = iter;
    memcpy(l->salt, salt, SALT_LEN);
    memcpy(l->hash, hash, HASH_LEN);
    l->timeout_min = timeout < 0 ? 0 : timeout > MAX_TIMEOUT_MIN ? MAX_TIMEOUT_MIN : timeout;
    l->lock_on_start = start;
    l->blank_min = blank < 0 ? 0 : blank > MAX_BLANK_MIN ? MAX_BLANK_MIN : blank;
    l->vt_switch = vt;
    l->secret_len = slen >= 1 && slen <= LM_LOCK_MAX_SECRET ? slen : 0;
    l->face = face && have_prints;
    memcpy(l->face_hash, prints, LM_SHA256_LEN);
    return true;
}

/* Writes the current state (mode 0600, atomically). No path = nothing to write = fine. Returns false on a write error. */
static bool save(const struct lm_lock *l)
{
    const char *path = l->srv->config.lock_path;
    if (!path || !*path)
        return true;
    if (l->kind == KIND_NONE) {
        if (unlink(path) < 0 && errno != ENOENT) {
            lm_warn("lock: cannot remove %s: %s", path, strerror(errno));
            return false;
        }
        return true;
    }
    char dir[512], tmp[560];
    if (snprintf(dir, sizeof(dir), "%s", path) >= (int)sizeof(dir) ||
        snprintf(tmp, sizeof(tmp), "%s.%d.tmp", path, (int)getpid()) >= (int)sizeof(tmp))
        return false;
    mkdir_parents(dir);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) {
        lm_warn("lock: cannot write %s: %s", tmp, strerror(errno));
        return false;
    }
    char salt[2 * SALT_LEN + 1], hash[2 * HASH_LEN + 1], text[1024];
    lm_hex_encode(l->salt, SALT_LEN, salt);
    lm_hex_encode(l->hash, HASH_LEN, hash);
    int n = snprintf(text, sizeof(text),
                     "# MellaGUI screen lock (written by the settings panel). Only a salted PBKDF2-HMAC-SHA256 hash is kept.\n"
                     "# Forgot the secret? Delete this file from another login (ssh / another VT) and restart MellaGUI.\n"
                     "# len = how many characters the secret has: typing that many tries it at once, without Enter.\n"
                     "kind=%s\niter=%u\nsalt=%s\nhash=%s\ntimeout=%d\nstart=%d\nblank=%d\nvt=%d\nlen=%d\n",
                     l->kind == KIND_PIN ? "pin" : "password", (unsigned)l->iter, salt, hash, l->timeout_min,
                     l->lock_on_start ? 1 : 0, l->blank_min, l->vt_switch ? 1 : 0, l->secret_len);
    if (n > 0 && n < (int)sizeof(text))
        n += snprintf(text + n, sizeof(text) - (size_t)n, "facewait=%d\n", l->face_wait_s);
    if (l->face && n > 0 && n < (int)sizeof(text)) {
        char prints[2 * LM_SHA256_LEN + 1];
        lm_hex_encode(l->face_hash, LM_SHA256_LEN, prints);
        n += snprintf(text + n, sizeof(text) - (size_t)n, "face=1\nfaceprints=%s\n", prints);
    }
    bool ok = n > 0 && n < (int)sizeof(text) && write(fd, text, (size_t)n) == n;
    if (ok && fsync(fd) < 0)
        ok = false;
    if (close(fd) < 0)
        ok = false;
    if (!ok || rename(tmp, path) < 0) {
        lm_warn("lock: cannot save %s: %s", path, strerror(errno));
        unlink(tmp);
        return false;
    }
    return true;
}

/* ---- locking / unlocking ---------------------------------------------------------------------------------------- */

/* Monitors on / in standby (DPMS). `blanked` only says that it was us. */
static void set_blank(struct lm_lock *l, bool blank)
{
    if (l->blanked == blank)
        return;
    l->blanked = blank;
    if (blank)
        l->face_waiting = false;
    if (blank)
        l->face_failed = false;                                 /* (whoever touches it next has just arrived) */
    if (blank)
        lm_screenoff_start(l->srv->screenoff);                  /* the picture fades out, then the monitors sleep */
    else
        lm_screenoff_wake(l->srv->screenoff);
    if (!blank)
        repaint(l);
    lm_info("lock: monitors %s", blank ? "in standby" : "on");
}

static void lock_enter(struct lm_lock *l)
{
    if (l->locked)
        return;
    l->locked = true;
    l->face_tries = 0;
    l->face_failed = false;
    l->face_waiting = l->face_free = false;
    l->locked_at = lm_now_ms();
    l->last_activity = lm_now_ms();               /* the standby timeout counts from now */
    wipe_input(l);
    l->message[0] = 0;
    l->shown_clock[0] = 0;
    l->shown_wait = -1;
    if (l->srv->seat)
        lm_seat_set_locked(l->srv->seat, true);
    if (l->srv->wm)
        lm_wm_lock_changed(l->srv->wm, true);
    repaint(l);
    announce(l);
    lm_info("lock: screen locked");
}

static void lock_leave(struct lm_lock *l)
{
    if (!l->locked)
        return;
    l->locked = false;
    l->face_waiting = l->face_free = false;
    lm_proc_cancel(l->face_job);
    l->face_job = NULL;
    lm_proc_cancel(l->sudo_job);
    l->sudo_job = NULL;
    l->pending_act = 0;
    l->pending_temp = false;
    set_blank(l, false);
    wipe_input(l);
    l->message[0] = 0;
    l->fails = 0;
    l->blocked_until = 0;
    l->last_activity = lm_now_ms();
    if (l->srv->seat)
        lm_seat_set_locked(l->srv->seat, false);
    if (l->srv->wm)
        lm_wm_lock_changed(l->srv->wm, false);
    repaint(l);
    announce(l);
    lm_info("lock: screen unlocked");
}

bool lm_lock_now(struct lm_lock *l)
{
    if (!l || l->kind == KIND_NONE)
        return false;
    lock_enter(l);
    return true;
}

bool lm_lock_active(const struct lm_lock *l) { return l && l->locked; }
bool lm_lock_configured(const struct lm_lock *l) { return l && l->kind != KIND_NONE; }
const char *lm_lock_kind(const struct lm_lock *l)
{
    return !l || l->kind == KIND_NONE ? "none" : l->kind == KIND_PIN ? "pin" : "password";
}
int lm_lock_timeout(const struct lm_lock *l) { return l ? l->timeout_min : 0; }
bool lm_lock_start(const struct lm_lock *l) { return l && l->lock_on_start; }
int lm_lock_blank(const struct lm_lock *l) { return l ? l->blank_min : 0; }
bool lm_lock_vt(const struct lm_lock *l) { return !l || l->vt_switch; }

bool lm_lock_request_action(struct lm_lock *l, int action)
{
    bool sudo = l && action >= LM_LOCK_ACT_SUSPEND && l->srv->config.sudo_prog;
    if (!l || (l->kind == KIND_NONE && !sudo))
        return false;
    bool was_locked = l->locked;
    if (!l->locked)
        lock_enter(l);
    l->pending_act = action;
    l->pending_temp = !was_locked;
    update_timer(l);                                /* (with no lock set nothing else would count a delay down) */
    repaint(l);
    announce(l);
    return true;
}

static void face_look(struct lm_lock *l);

bool lm_lock_request_quit(struct lm_lock *l)
{
    if (!l || l->kind == KIND_NONE)
        return false;
    if (!l->locked) {                                           /* (an already locked screen just asks the next secret, as before) */
        lm_lock_request_action(l, LM_LOCK_ACT_QUIT);
        face_look(l);                                       /* the eyes are enough for Exit too */
        return true;
    }
    return true;
}
const char *lm_lock_status(const struct lm_lock *l) { return l ? l->status : ""; }

bool lm_lock_eat_key(struct lm_lock *l, uint32_t code, bool pressed)
{
    if (!l || l->locked || (code != KEY_ENTER && code != KEY_KPENTER))
        return false;
    if (pressed && lm_now_ms() < l->eat_enter_until) {
        l->eating = code;
        return true;
    }
    if (!pressed && l->eating == code) {
        l->eating = 0;
        return true;
    }
    return false;
}

static void face_look(struct lm_lock *l);
static void face_look_woken(struct lm_lock *l);

bool lm_lock_activity(struct lm_lock *l)
{
    if (!l)
        return false;
    l->last_activity = lm_now_ms();
    bool ours = l->locked && l->blanked;            /* the first input only wakes the monitors */
    bool dark = ours || (l->locked && lm_screenoff_off(l->srv->screenoff));   /* (the screensaver's standby too) */
    if (ours)
        set_blank(l, false);
    if (dark)
        face_look_woken(l);
    else
        face_look(l);
    return ours;
}

/* ---- opening by face ------------------------------------------------------------------------------------------- */

/* face.prints beside lock.conf, and the hash of what is in it. */
static bool face_prints(const struct lm_lock *l, char *path, size_t cap, uint8_t hash[LM_SHA256_LEN])
{
    const char *lock = l->srv->config.lock_path, *slash = lock ? strrchr(lock, '/') : NULL;
    if (!slash || snprintf(path, cap, "%.*s/face.prints", (int)(slash - lock), lock) >= (int)cap)
        return false;
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    uint8_t buf[16384];
    size_t n = fread(buf, 1, sizeof(buf), f);
    bool whole = n > 0 && feof(f);
    fclose(f);
    if (whole)
        lm_sha256(buf, n, hash);
    return whole;
}

/* Which dot is due now: 0 .. LM_FACE_DOTS - 1, -1 = none. */
static int face_dot(const struct lm_lock *l)
{
    uint64_t now = lm_now_ms();
    if (!l->face_job || now < l->dot_t0)
        return -1;
    uint64_t i = (now - l->dot_t0) / LM_FACE_DOT_MS;
    return i < LM_FACE_DOTS ? (int)i : -1;
}

static void face_anim_cb(void *data)
{
    struct lm_lock *l = data;
    if ((!l->face_job && !l->face_waiting) || !l->locked)
        return;
    int i = face_dot(l);
    char line[16];
    snprintf(line, sizeof(line), "on %d\n", i);
    if (i >= 0 && l->on_dot != i && strstr(lm_proc_output(l->face_job), line)) {
        l->on_dot = i;
        l->on_at = lm_now_ms();
    }
    repaint(l);
    lm_timer_arm_ms(l->face_anim, 50, 0);
}

/* The animated eyes that stand in for the input while the face is looked at: before the dots they look about, then from dot to dot (the pupils glide
 * over in a fifth of a second), and they blink now and then. */
static void eyes_now(const struct lm_lock *l, struct lm_lock_info *info)
{
    uint64_t now = lm_now_ms();
    int i = face_dot(l);
    if (i < 0) {
        uint64_t t = now % 1600;                        /* side to side and back */
        info->look_x = 0.3 + 0.4 * (double)(t < 800 ? t : 1600 - t) / 800.0;
        info->look_y = 0.45;
    } else {
        double k = (double)((now - l->dot_t0) % LM_FACE_DOT_MS) / 200.0;
        k = k > 1.0 ? 1.0 : k * k * (3.0 - 2.0 * k);
        double fx = i ? l->dot[i - 1][0] : 0.5, fy = i ? l->dot[i - 1][1] : 0.45;
        info->look_x = fx + (l->dot[i][0] - fx) * k;
        info->look_y = fy + (l->dot[i][1] - fy) * k;
    }
    uint64_t b = now % 2600;                            /* a blink of 200 ms */
    info->lids = b < 200 ? (b < 100 ? 1.0 - (double)b / 100.0 : (double)(b - 100) / 100.0) : 1.0;
}

/* Four of six places, in an order nobody can know beforehand (not at the top: the tracker sits under the screen). */
static bool pick_dots(struct lm_lock *l)
{
    static const double at[6][2] = { { 0.2, 0.4 }, { 0.5, 0.4 }, { 0.8, 0.4 }, { 0.2, 0.8 }, { 0.5, 0.8 }, { 0.8, 0.8 } };
    uint32_t r[LM_FACE_DOTS];
    int left[6] = { 0, 1, 2, 3, 4, 5 };
    if (getrandom(r, sizeof(r), 0) != (ssize_t)sizeof(r))
        return false;
    for (int i = 0; i < LM_FACE_DOTS; i++) {
        int k = (int)(r[i] % (uint32_t)(6 - i)), j = left[k];
        left[k] = left[5 - i];
        l->dot[i][0] = at[j][0];
        l->dot[i][1] = at[j][1];
    }
    return true;
}

static void face_delay_start(struct lm_lock *l, uint64_t ms);

static bool face_may_look(const struct lm_lock *l)
{
    bool quit = l->pending_act == LM_LOCK_ACT_QUIT;           /* Exit: asked for on purpose, so no pause after locking */
    return l->locked && l->face && !l->face_job && !l->face_waiting && (!l->pending_act || quit) && l->face_tries < 3 && !l->face_failed &&
           (quit || lm_now_ms() - l->locked_at >= unit_ms() / 20) && !wait_seconds(l) && lm_tobii_present();   /* (no tracker, no look) */
}

static void face_anim_start(struct lm_lock *l)
{
    if (!l->face_anim)
        l->face_anim = lm_loop_add_timer(l->srv->loop, face_anim_cb, l);
    if (l->face_anim)
        lm_timer_arm_ms(l->face_anim, 50, 0);
    repaint(l);
}

static void face_delay_cb(void *data)
{
    struct lm_lock *l = data;
    if (!l->face_waiting)
        return;
    l->face_waiting = false;
    l->message[0] = 0;
    if (!lm_screenoff_off(l->srv->screenoff))
        face_look(l);
    repaint(l);
}

/* A look in `ms` (the eyes show meanwhile). */
static void face_delay_start(struct lm_lock *l, uint64_t ms)
{
    if (!l->face_delay)
        l->face_delay = lm_loop_add_timer(l->srv->loop, face_delay_cb, l);
    if (!l->face_delay || !ms) {
        face_look(l);
        return;
    }
    l->face_waiting = true;
    lm_timer_arm_ms(l->face_delay, (int)ms, 0);
    face_anim_start(l);
}

/* The monitors were in standby: the dots would be gone before the picture shows, so the look waits, and one that fails gets another. */
static void face_look_woken(struct lm_lock *l)
{
    l->face_failed = false;                                 /* (whoever touches it now has just arrived) */
    if (!face_may_look(l))
        return;
    l->face_free = true;
    face_delay_start(l, (uint64_t)l->face_wait_s * unit_ms() / 60);
}

static void accept(struct lm_lock *l);

static void face_done(void *data, const char *output)
{
    struct lm_lock *l = data;
    l->face_job = NULL;
    bool again = l->face_free;
    l->face_free = false;
    if (!l->locked || !l->face || (l->pending_act && l->pending_act != LM_LOCK_ACT_QUIT) || wait_seconds(l) > 0)
        return;
    repaint(l);                                             /* (the dot goes) */
    size_t n = strlen(output);                              /* the answer is the last line (before it: "on I") */
    while (n && output[n - 1] == '\n')
        n--;
    while (n && output[n - 1] != '\n')
        n--;
    output += n;
    if (!strncmp(output, "match", 5)) {
        lm_info("lock: the face is the user's");
        accept(l);                                          /* (unlocks; after Exit it also quits) */
        return;
    }
    const char *why = !strncmp(output, "no follow", 9) ? tr("The eyes did not follow the dot.") : tr("Face not recognised.");
    if (again && !lm_screenoff_off(l->srv->screenoff)) {    /* the monitor may still have been dark: once more */
        snprintf(l->message, sizeof(l->message), tr("%s Once more..."), why);
        face_delay_start(l, unit_ms() / 40);
        return;
    }
    l->face_tries++;
    l->face_failed = true;
    snprintf(l->message, sizeof(l->message), "%s", why);
    repaint(l);
}

/* Somebody touched a locked computer: look who. Not right after locking (the user is still there), not for quitting or switching off (those ask for the
 * secret), three looks at most for one locking. */
static void face_look(struct lm_lock *l)
{
    uint64_t now = lm_now_ms();
    if (!face_may_look(l))
        return;
    char prints[600], prog[600];
    uint8_t hash[LM_SHA256_LEN];
    if (!face_prints(l, prints, sizeof(prints), hash) || !lm_ct_equal(hash, l->face_hash, LM_SHA256_LEN))
        return;
    const char *bin = getenv("MELLAGUI_FACE_BIN");
    if (bin && *bin) {
        snprintf(prog, sizeof(prog), "%s", bin);
    } else {
        ssize_t n = readlink("/proc/self/exe", prog, sizeof(prog) - 20);
        prog[n > 0 ? n : 0] = 0;
        char *slash = strrchr(prog, '/');
        snprintf(slash ? slash + 1 : prog, 20, "mellagui-face");
    }
    if (!pick_dots(l))
        return;
    l->dot_t0 = now + 500;
    l->on_dot = -1;
    char dots[96], start[32];
    int len = 0;
    for (int i = 0; i < LM_FACE_DOTS; i++)
        len += snprintf(dots + len, sizeof(dots) - (size_t)len, "%.2f,%.2f;", l->dot[i][0], l->dot[i][1]);
    snprintf(start, sizeof(start), "%llu", (unsigned long long)l->dot_t0);
    char *argv[] = { prog, "--check", prints, dots, start, NULL };
    l->face_job = lm_proc_run(l->srv->loop, argv, 9000, face_done, l);
    if (l->face_job) {
        snprintf(l->message, sizeof(l->message), tr("Look at the dot and follow it."));
        face_anim_start(l);
    }
}

static bool can_retry(const struct lm_lock *l)
{
    return l->locked && l->face && l->face_failed && !l->face_job && (!l->pending_act || l->pending_act == LM_LOCK_ACT_QUIT) &&
           l->face_tries < 3 && !wait_seconds(l) && lm_tobii_present();
}

void lm_lock_face_retry(struct lm_lock *l)
{
    if (!l || !can_retry(l))
        return;
    l->face_failed = false;
    wipe_input(l);
    l->message[0] = 0;
    face_look(l);
    repaint(l);
}

bool lm_lock_face(const struct lm_lock *l) { return l && l->face; }

int lm_lock_face_wait(const struct lm_lock *l) { return l ? l->face_wait_s : DEFAULT_FACE_WAIT_S; }

bool lm_lock_set_face_wait(struct lm_lock *l, int seconds)
{
    if (!l || l->locked || seconds < 0 || seconds > MAX_FACE_WAIT_S)
        return false;
    int was = l->face_wait_s;
    l->face_wait_s = seconds;
    if (!save(l)) {
        l->face_wait_s = was;
        return false;
    }
    announce(l);
    return true;
}

bool lm_lock_face_apply(struct lm_lock *l, const char *secret, bool on)
{
    if (!l)
        return false;
    if (l->locked || l->kind == KIND_NONE) {
        set_status(l, l->locked ? "locked" : "invalid");
        return false;
    }
    int wait = set_wait_seconds(l);
    if (wait > 0 || !verify(l, secret, strlen(secret))) {
        if (wait <= 0)
            note_set_failure(l);
        wait = set_wait_seconds(l);
        char st[24] = "wrong";
        if (wait > 0)
            snprintf(st, sizeof(st), "wait:%d", wait);
        set_status(l, st);
        return false;
    }
    bool was = l->face;
    uint8_t old[LM_SHA256_LEN], hash[LM_SHA256_LEN] = {0};
    memcpy(old, l->face_hash, LM_SHA256_LEN);
    char path[600];
    if (on && !lm_tobii_present()) {
        set_status(l, "notracker");
        return false;
    }
    if (on && !face_prints(l, path, sizeof(path), hash)) {
        set_status(l, "noface");
        return false;
    }
    l->face = on;
    memcpy(l->face_hash, hash, LM_SHA256_LEN);
    if (!save(l)) {
        l->face = was;
        memcpy(l->face_hash, old, LM_SHA256_LEN);
        set_status(l, "error");
        return false;
    }
    set_status(l, "ok");
    announce(l);
    return true;
}

/* ---- the lock screen's keyboard ------------------------------------------------------------------------------- */

static void utf8_pop(struct lm_lock *l)
{
    if (l->len == 0)
        return;
    while (l->len > 0 && ((unsigned char)l->input[l->len - 1] & 0xc0) == 0x80)
        l->len--;
    if (l->len > 0)
        l->len--;
    l->input[l->len] = 0;
    if (l->nchars > 0)
        l->nchars--;
}

/* The secret was right: do what the screen was locked for, or just unlock. */
static void accept(struct lm_lock *l)
{
    int act = l->pending_act;
    if (act == LM_LOCK_ACT_SUSPEND) {
        l->pending_act = 0;
        l->pending_temp = false;
        lm_info("lock: secret accepted, suspending as asked");
        if (l->kind == KIND_NONE) {                     /* (no lock of its own: nothing to stay locked with) */
            lock_leave(l);
        } else {                                        /* it stays locked: after the wake-up the secret is asked again */
            snprintf(l->message, sizeof(l->message), tr("Suspending..."));
            repaint(l);
        }
        if (l->srv->wm)
            lm_wm_power_run(l->srv->wm, act);
        return;
    }
    lock_leave(l);
    if (act == LM_LOCK_ACT_QUIT) {
        lm_info("lock: secret accepted, quitting as asked");
        lm_server_quit(l->srv);
    } else if (act == LM_LOCK_ACT_REBOOT || act == LM_LOCK_ACT_POWEROFF) {
        lm_info("lock: secret accepted, %s as asked", act == LM_LOCK_ACT_REBOOT ? "restarting" : "shutting down");
        if (l->srv->wm)
            lm_wm_power_run(l->srv->wm, act);
    }
}

static void wrong(struct lm_lock *l, const char *what)
{
    note_failure(l);
    snprintf(l->message, sizeof(l->message), "%s", !strcmp(what, "PIN") ? tr("Wrong PIN.") : tr("Wrong password."));
    lm_warn("lock: wrong secret (%d in a row)", l->fails);
    repaint(l);
    announce(l);
}

static void sudo_done(void *data, const char *output)
{
    struct lm_lock *l = data;
    l->sudo_job = NULL;
    l->message[0] = 0;
    if (!strncmp(output, "ok", 2)) {
        l->fails = 0;
        accept(l);
    } else {
        wrong(l, "password");
    }
}

/* sudo -k (nothing remembered is used, nothing is remembered) runs `echo ok`: only the right password gets the word out. */
static void try_sudo(struct lm_lock *l)
{
    char line[LM_LOCK_MAX_SECRET + 2];
    size_t n = l->len;
    memcpy(line, l->input, n);
    line[n++] = '\n';
    wipe_input(l);
    char *argv[] = { (char *)l->srv->config.sudo_prog, "-k", "-S", "-p", "", "--", "/bin/echo", "ok", NULL };
    l->sudo_job = lm_proc_run_input(l->srv->loop, argv, line, n, 30000, sudo_done, l);
    lm_secure_zero(line, sizeof(line));
    snprintf(l->message, sizeof(l->message), "%s", l->sudo_job ? tr("Checking...") : tr("Cannot run sudo."));
    repaint(l);
    announce(l);
}

static void try_unlock(struct lm_lock *l)
{
    int wait = wait_seconds(l);
    if (wait > 0) {
        wipe_input(l);
        return;
    }
    if (l->len == 0)
        return;
    if (asks_sudo(l)) {
        try_sudo(l);
        return;
    }
    int typed = l->nchars;
    bool ok = verify(l, l->input, l->len);
    wipe_input(l);
    if (!ok) {
        wrong(l, l->kind == KIND_PIN ? "PIN" : "password");
        return;
    }
    if (l->secret_len != typed && typed >= 1 && typed <= LM_LOCK_MAX_SECRET) {           /* an old lock file: now the length is known, and the next time it needs no Enter */
        l->secret_len = typed;
        save(l);
    }
    accept(l);
}

void lm_lock_key(struct lm_lock *l, uint32_t code, uint32_t mods, uint32_t group)
{
    if (!l || !l->locked)
        return;
    bool ctrl = (mods & LM_MOD_CTRL) != 0, alt = (mods & LM_MOD_ALT) != 0, super = (mods & LM_MOD_SUPER) != 0;

    if (ctrl && alt && !super) {                                  /* Ctrl+Alt+F1..F12: the other VTs have their own login */
        int vt = 0;
        if (code >= KEY_F1 && code <= KEY_F10)
            vt = (int)(code - KEY_F1) + 1;
        else if (code == KEY_F11)
            vt = 11;
        else if (code == KEY_F12)
            vt = 12;
        if (vt && l->vt_switch && l->srv->backend)
            lm_backend_switch_vt(l->srv->backend, vt);
        return;
    }
    if (super && code == KEY_SPACE && !ctrl && !alt) {            /* the secret may need another layout */
        if (l->srv->input)
            lm_input_cycle_layout(l->srv->input, (mods & LM_MOD_SHIFT) ? -1 : 1);
        repaint(l);
        return;
    }
    if (ctrl || alt || super)
        return;

    if (l->sudo_job) {                                            /* being checked: only Esc, which gives it up */
        if (code != KEY_ESC)
            return;
        lm_proc_cancel(l->sudo_job);
        l->sudo_job = NULL;
        l->message[0] = 0;
    }
    if (wait_seconds(l) > 0 && code != KEY_ESC) {                 /* in the delay: typing does nothing */
        wipe_input(l);
        return;
    }
    if (l->message[0]) {
        l->message[0] = 0;
        announce(l);
    }
    if (code == KEY_TAB && can_retry(l)) {
        lm_lock_face_retry(l);
        return;
    }
    if (code == KEY_ENTER || code == KEY_KPENTER) {
        try_unlock(l);
        return;
    }
    if (code == KEY_BACKSPACE) {
        utf8_pop(l);
    } else if (code == KEY_ESC) {
        if (l->len == 0 && l->pending_act) {                      /* Esc on an empty field: do not do it after all */
            bool unlock = l->pending_temp && l->pending_act != LM_LOCK_ACT_QUIT;
            l->pending_act = 0;
            l->pending_temp = false;
            if (unlock)
                lock_leave(l);                                    /* it was locked only to ask */
            else
                announce(l);
        }
        wipe_input(l);
    } else {
        int layouts[LM_KBD_MAX_LAYOUTS], n = l->srv->config.kbd_nlayouts;
        if (n < 1 || n > LM_KBD_MAX_LAYOUTS)
            n = 0;
        for (int i = 0; i < n; i++)
            layouts[i] = l->srv->config.kbd_layouts[i];
        lm_keymap_set_groups(layouts, n);
        lm_keymap_client_group(group);
        if (code >= KEY_KP7 && code <= KEY_KPDOT)
            mods |= LM_MOD_NUM;                                   /* the keypad types digits here whatever NumLock says */
        uint32_t ks = lm_keymap_keysym(code, mods & ~(uint32_t)(LM_MOD_CTRL | LM_MOD_ALT | LM_MOD_SUPER));
        char txt[8];
        int k = ks ? lm_keysym_to_utf8(ks, txt) : 0;
        if (k <= 0)
            return;
        if (l->kind == KIND_PIN && !asks_sudo(l) && (k != 1 || txt[0] < '0' || txt[0] > '9'))
            return;
        if (l->len + (size_t)k > LM_LOCK_MAX_SECRET)
            return;
        memcpy(l->input + l->len, txt, (size_t)k);
        l->len += (size_t)k;
        l->input[l->len] = 0;
        l->nchars++;
        repaint(l);
        if (!asks_sudo(l) && l->secret_len > 0 && l->nchars >= l->secret_len) {   /* as long as the secret: try it, no Enter needed */
            try_unlock(l);
            if (!l->locked)
                l->eat_enter_until = lm_now_ms() + 1500;
        }
        return;
    }
    repaint(l);
}

/* The 1 s timer only runs while there is a lock to watch. */
static void update_timer(struct lm_lock *l)
{
    if (l->tick)
        lm_timer_arm_ms(l->tick, l->kind != KIND_NONE || l->locked ? 1000 : 0, l->kind != KIND_NONE || l->locked ? 1000 : 0);
}

/* ---- changing the lock -------------------------------------------------------------------------------------------- */

static bool valid_password(const char *s)
{
    size_t n = strlen(s);
    if (n < LM_LOCK_MIN_PASSWORD || n > LM_LOCK_MAX_SECRET)
        return false;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)s[i] < 0x20 || s[i] == 0x7f)
            return false;
    return true;
}

static bool valid_pin(const char *s)
{
    size_t n = strlen(s);
    if (n < LM_LOCK_MIN_PIN || n > LM_LOCK_MAX_PIN)
        return false;
    for (size_t i = 0; i < n; i++)
        if (s[i] < '0' || s[i] > '9')
            return false;
    return true;
}

bool lm_lock_apply(struct lm_lock *l, const char *old, const char *kind, const char *secret, const char *minutes,
                   const char *start, const char *blank, const char *vt)
{
    if (!l)
        return false;
    old = old ? old : "";
    kind = kind ? kind : "";
    secret = secret ? secret : "";
    minutes = minutes ? minutes : "";
    start = start ? start : "";
    blank = blank ? blank : "";
    vt = vt ? vt : "";
    bool ok = false;
    char st[24];
    struct lm_lock next;
    memset(&next, 0, sizeof(next));

    if (l->locked) {                                              /* nobody changes the lock behind a locked screen */
        set_status(l, "locked");
        goto done;
    }
    if (l->kind != KIND_NONE) {                                   /* changing an existing lock needs the secret */
        int wait = set_wait_seconds(l);
        if (wait > 0) {
            snprintf(st, sizeof(st), "wait:%d", wait);
            set_status(l, st);
            goto done;
        }
        if (!verify(l, old, strlen(old))) {
            note_set_failure(l);
            int w = set_wait_seconds(l);
            if (w > 0)
                snprintf(st, sizeof(st), "wait:%d", w);
            else
                snprintf(st, sizeof(st), "wrong");
            set_status(l, st);
            lm_warn("lock: wrong current secret in a settings change (%d in a row)", l->set_fails);
            goto done;
        }
        l->set_fails = 0;
        l->set_blocked_until = 0;
    }

    next = *l;
    wipe_input(&next);                                            /* a copy must not carry what is being typed */
    bool new_secret = false;
    if (!strcmp(kind, "none")) {
        next.kind = KIND_NONE;
        next.timeout_min = 0;
        next.lock_on_start = true;                                /* the defaults of the next lock */
        next.blank_min = DEFAULT_BLANK_MIN;
        next.vt_switch = true;
    } else if (!strcmp(kind, "password") || !strcmp(kind, "pin")) {
        bool pin = !strcmp(kind, "pin");
        if (!(pin ? valid_pin(secret) : valid_password(secret))) {
            set_status(l, "weak");
            goto done;
        }
        next.kind = pin ? KIND_PIN : KIND_PASSWORD;
        new_secret = true;
    } else if (!strcmp(kind, "keep")) {
        if (l->kind == KIND_NONE) {
            set_status(l, "invalid");
            goto done;
        }
    } else {
        set_status(l, "invalid");
        goto done;
    }
    if (next.kind != KIND_NONE) {
        if (*minutes) {
            char *end;
            long m = strtol(minutes, &end, 10);
            if (*end || m < 0 || m > MAX_TIMEOUT_MIN) {
                set_status(l, "invalid");
                goto done;
            }
            next.timeout_min = (int)m;
        }
        if (*start) {
            if (strcmp(start, "0") && strcmp(start, "1")) {
                set_status(l, "invalid");
                goto done;
            }
            next.lock_on_start = start[0] == '1';
        }
        if (*vt) {
            if (strcmp(vt, "0") && strcmp(vt, "1")) {
                set_status(l, "invalid");
                goto done;
            }
            next.vt_switch = vt[0] == '1';
        }
        if (*blank) {
            char *end;
            long m = strtol(blank, &end, 10);
            if (*end || m < 0 || m > MAX_BLANK_MIN) {
                set_status(l, "invalid");
                goto done;
            }
            next.blank_min = (int)m;
        }
    }
    if (new_secret) {
        if (l->kind == KIND_NONE && !*blank)
            next.blank_min = DEFAULT_BLANK_MIN;                   /* a fresh lock: monitors sleep 3 minutes after it locked */
        next.iter = iterations_for_new();
        if (getrandom(next.salt, SALT_LEN, 0) != SALT_LEN) {
            set_status(l, "error");
            goto done;
        }
        hash_secret(&next, secret, strlen(secret), next.hash);
        int cps = 0;
        for (const char *q = secret; *q; q++)
            cps += ((unsigned char)*q & 0xc0) != 0x80;                 /* code points, as the lock screen counts what is typed */
        next.secret_len = cps;
    }
    if (!save(&next)) {
        set_status(l, "error");
        goto done;
    }
    l->kind = next.kind;
    l->iter = next.iter;
    memcpy(l->salt, next.salt, SALT_LEN);
    memcpy(l->hash, next.hash, HASH_LEN);
    l->timeout_min = next.timeout_min;
    l->lock_on_start = next.lock_on_start;
    l->blank_min = next.blank_min;
    l->vt_switch = next.vt_switch;
    l->secret_len = next.secret_len;
    l->last_activity = lm_now_ms();
    set_status(l, "ok");
    ok = true;
    lm_info("lock: now %s, timeout %d, lock at start %d, standby after %d, console switch %d", lm_lock_kind(l),
            l->timeout_min, l->lock_on_start ? 1 : 0, l->blank_min, l->vt_switch ? 1 : 0);
done:
    lm_secure_zero(&next, sizeof(next));
    update_timer(l);
    announce(l);
    return ok;
}

/* ---- timer, scene info ------------------------------------------------------------------------------------------ */

static void format_clock(const struct lm_lock *l, char *clock, size_t cn, char *date, size_t dn)
{
    time_t t = time(NULL);
    struct tm tm;
    if (!localtime_r(&t, &tm)) {
        clock[0] = date[0] = 0;
        return;
    }
    const struct lm_clockfmt f = l->srv->config.clock;                  /* the lock screen writes the time and the date like the panel does */
    lm_clock_time_text(&f, &tm, clock, cn);
    lm_clock_date_text(&f, &tm, date, dn);
}

static void tick_cb(void *data)
{
    struct lm_lock *l = data;
    if (l->kind == KIND_NONE && !l->locked)
        return;
    if (!l->locked) {
        if (lm_idle_inhibited(l->srv->idle_inhibit)) {
            l->last_activity = lm_now_ms();                       /* a film is on: the idle time starts when it is over */
            return;
        }
        if (!lm_saver_governs(&l->srv->config) && l->timeout_min > 0 && lm_now_ms() - l->last_activity >= (uint64_t)l->timeout_min * unit_ms())
            lock_enter(l);                                        /* (with the screensaver on, saver.c decides when the screen locks) */
        return;
    }
    if (l->blanked || lm_screenoff_active(l->srv->screenoff))
        return;                                                   /* nobody is looking: no clock, no countdown */
    if (l->blank_min > 0 && !lm_saver_shields(l->srv->saver) && lm_now_ms() - l->last_activity >= (uint64_t)l->blank_min * unit_ms()) {
        /* (the lock screen in front always follows the Security page's "Screen off after", the screensaver on or not; while the saver runs over the
         * lock, its own "Monitor sleeps after" decides, saver.c) */
        set_blank(l, true);
        return;
    }
    char clock[16], date[32];
    format_clock(l, clock, sizeof(clock), date, sizeof(date));
    int wait = wait_seconds(l);
    if (strcmp(clock, l->shown_clock) || wait != l->shown_wait) {
        snprintf(l->shown_clock, sizeof(l->shown_clock), "%s", clock);
        l->shown_wait = wait;
        repaint(l);
    }
}

void lm_lock_info(const struct lm_lock *l, struct lm_output *out, struct lm_lock_info *info)
{
    memset(info, 0, sizeof(*info));
    info->output = out;
    if (!l)
        return;
    info->wallpaper = l->srv->config.lock_wallpaper;
    info->pin = l->kind == KIND_PIN && !asks_sudo(l);
    info->nchars = l->nchars;
    int wait = wait_seconds(l);
    info->blocked = wait > 0;
    if (wait > 0)
        snprintf(info->message, sizeof(info->message), tr("Too many attempts. Try again in %d s."), wait);
    else if (l->message[0])
        snprintf(info->message, sizeof(info->message), "%s", l->message);
    else if (l->pending_act) {
        static const char *const what[5] = { "", N_("quit MellaGUI"), N_("suspend"), N_("restart"), N_("shut down") };
        snprintf(info->message, sizeof(info->message), tr("Enter %s to %s. Esc on an empty field cancels."), asks_sudo(l) ? tr("your password") : tr("the secret"),
                 tr(what[l->pending_act]));
    }
    info->quit = l->pending_act == LM_LOCK_ACT_QUIT;
    int dot = face_dot(l);
    if (dot >= 0 && out && out->x == 0 && out->y == 0) {           /* one screen: the one the tracker sits under */
        info->dot = true;
        info->dot_x = l->dot[dot][0];
        info->dot_y = l->dot[dot][1];
        if (l->on_dot == dot) {
            uint64_t ms = lm_now_ms() - l->on_at;
            info->dot_on = ms >= 200 ? 1.0 : (double)(ms + 1) / 201.0;
        }
    }
    if ((l->face_job || l->face_waiting) && !l->nchars && wait <= 0) {
        info->eyes = true;
        eyes_now(l, info);
    }
    info->retry = can_retry(l);
    format_clock(l, info->clock, sizeof(info->clock), info->date, sizeof(info->date));
    if (l->srv->input)
        snprintf(info->layout, sizeof(info->layout), "%s", lm_input_layout_id(l->srv->input, lm_input_layout(l->srv->input)));
    for (char *p = info->layout; *p; p++)
        if (*p >= 'a' && *p <= 'z')
            *p = (char)(*p - 'a' + 'A');
}

void lm_lock_describe(const struct lm_lock *l, char *out, size_t n)
{
    if (!l) {
        snprintf(out, n, "kind=none");
        return;
    }
    struct lm_lock_info info;
    lm_lock_info(l, NULL, &info);
    snprintf(out, n, "kind=%s locked=%d timeout=%d start=%d blank=%d blanked=%d vt=%d quit=%d action=%d typed=%d len=%d fails=%d wait=%d status=%s message=%s",
             lm_lock_kind(l), l->locked ? 1 : 0, l->timeout_min, l->lock_on_start ? 1 : 0, l->blank_min, l->blanked ? 1 : 0,
             l->vt_switch ? 1 : 0, l->pending_act == LM_LOCK_ACT_QUIT ? 1 : 0, l->pending_act,
             l->nchars, l->secret_len, l->fails,
             wait_seconds(l), l->status[0] ? l->status : "-", info.message[0] ? info.message : "-");
}

/* ---- lifecycle ------------------------------------------------------------------------------------------------ */

struct lm_lock *lm_lock_create(struct lm_server *srv)
{
    struct lm_lock *l = calloc(1, sizeof(*l));
    if (!l)
        return NULL;
    l->srv = srv;
    l->last_activity = lm_now_ms();
    l->shown_wait = -1;
    l->blank_min = DEFAULT_BLANK_MIN;                             /* what a new lock starts with (the panel shows it) */
    l->vt_switch = true;
    l->lock_on_start = true;
    l->face_wait_s = DEFAULT_FACE_WAIT_S;
    load(l);
    l->tick = lm_loop_add_timer(srv->loop, tick_cb, l);
    update_timer(l);
    if (l->kind != KIND_NONE && l->lock_on_start)
        lock_enter(l);
    return l;
}

void lm_lock_destroy(struct lm_lock *l)
{
    if (!l)
        return;
    lm_proc_cancel(l->face_job);
    if (l->face_anim)
        lm_timer_destroy(l->face_anim);
    if (l->face_delay)
        lm_timer_destroy(l->face_delay);
    if (l->tick)
        lm_timer_destroy(l->tick);
    lm_secure_zero(l, sizeof(*l));
    free(l);
}
