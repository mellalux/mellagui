/*
 * The screensaver: start a program after idle time, end it at the first input. See saver.h.
 */
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "idleinhibit.h"
#include "lock.h"
#include "log.h"
#include "loop.h"
#include "saver.h"
#include "screenoff.h"
#include "server.h"
#include "util.h"
#include "wm.h"

struct lm_saver {
    struct lm_server *srv;
    struct lm_timer *tick;              /* 1 s: is it time? did the program end on its own? */
    pid_t pid;                          /* the running program, 0 = none */
    uint64_t last_activity;
    uint64_t started;                   /* when the running program was started */
    uint64_t blank_from;                /* `saver-blank` counts from here: the start, moved on while something keeps the screen awake */
    bool locking;                       /* we are locking the screen right now: the saver stays */
    bool shield;                        /* the lock was made by the saver and it still runs over it */
    bool gone;                          /* the program ended on its own (killed, crashed): no new one before the next input */
    bool preview;                       /* started by hand (the settings panel's "Show it now"): it gets a moment of grace, the pointer has to travel, it does not lock */
    double travel;                      /* how far the pointer has moved since it started (preview) */
};

#define PREVIEW_GRACE_MS 1500           /* a preview ignores all input for this long: the button's release, a hand that is still on the mouse */
#define PREVIEW_TRAVEL 30.0             /* ... and then pointer motion has to add up to this many pixels to end it */

static uint64_t unit_ms(void)
{
    const char *e = getenv("MELLAGUI_LOCK_UNIT_MS");      /* a "minute" in milliseconds; tests make it short */
    long v = e ? atol(e) : 0;
    return v > 0 ? (uint64_t)v : 60000u;
}

/* The saver no longer covers the lock: the lock card has to be painted. */
static void drop_shield(struct lm_saver *s)
{
    if (!s->shield)
        return;
    s->shield = false;
    if (s->srv->wm)
        lm_wm_lock_shield_changed(s->srv->wm);
}

static void reap_if_gone(struct lm_saver *s)
{
    if (s->pid <= 0)
        return;
    int st;
    pid_t r = waitpid(s->pid, &st, WNOHANG);
    if (r == s->pid || (r < 0 && kill(s->pid, 0) != 0)) {          /* ended (by itself, or already reaped elsewhere) */
        s->pid = 0;
        s->gone = true;                                            /* the idle time is still long: without this it would start again in a second */
        drop_shield(s);
    }
}

bool lm_saver_governs(const struct lm_config *c)
{
    return c->saver && c->saver_min > 0;
}

bool lm_saver_running(const struct lm_saver *s)
{
    return s && s->pid > 0;
}

bool lm_saver_shields(const struct lm_saver *s)
{
    return s && s->pid > 0 && s->shield;
}

/* CMD with one more option on its end, written into BUF; when it would not fit, CMD as it is (a cut-off option would be a broken command line). */
static const char *with_option(char *buf, size_t size, const char *cmd, const char *option)
{
    int n = snprintf(buf, size, "%s %s", cmd, option);
    return (n > 0 && (size_t)n < size) ? buf : cmd;
}

bool lm_saver_start(struct lm_saver *s)
{
    if (!s)
        return false;
    reap_if_gone(s);                                           /* (one that ended a moment ago must not keep a new one out) */
    if (s->pid > 0)
        return false;
    const char *cmd = s->srv->config.saver_cmd;
    if (!cmd || !*cmd)
        return false;
    char styled[1024];
    if (s->srv->config.saver_style == 1 && strstr(cmd, "mellagui-matrix") && !strstr(cmd, "--flat")) {      /* the style is for our own program only */
        cmd = with_option(styled, sizeof(styled), cmd, "--flat");
    } else if (!s->srv->config.saver_cat && s->srv->config.saver_style == 0 && strstr(cmd, "mellagui-matrix") && !strstr(cmd, "--no-cat")) {
        cmd = with_option(styled, sizeof(styled), cmd, "--no-cat");            /* (the room without its cat) */
    }
    char turtled[1100];
    if (!s->srv->config.saver_turtle && s->srv->config.saver_style == 0 && strstr(cmd, "mellagui-matrix") && !strstr(cmd, "--no-turtle")) {
        cmd = with_option(turtled, sizeof(turtled), cmd, "--no-turtle");       /* (the room without its turtle) */
    }
    char weathered[1200];
    if (!s->srv->config.saver_weather && s->srv->config.saver_style == 0 && strstr(cmd, "mellagui-matrix") && !strstr(cmd, "--weather")) {
        cmd = with_option(weathered, sizeof(weathered), cmd, "--weather none");  /* (a clear sky behind the window, whatever it is outside) */
    }
    char meowed[1300];
    if (s->srv->config.saver_cat && s->srv->config.saver_meow && s->srv->config.saver_style == 0 && strstr(cmd, "mellagui-matrix") && !strstr(cmd, "--meow")) {
        cmd = with_option(meowed, sizeof(meowed), cmd, "--meow");              /* (Tom meows when he looks at the camera) */
    }
    pid_t pid = lm_server_spawn(s->srv, cmd);
    if (pid <= 0)
        return false;
    s->pid = pid;
    s->gone = false;
    s->started = s->blank_from = lm_now_ms();
    s->shield = false;
    s->preview = false;
    s->travel = 0.0;
    lm_info("screensaver started (pid %d)", (int)pid);
    return true;
}

bool lm_saver_start_preview(struct lm_saver *s)
{
    if (!lm_saver_start(s))
        return false;
    s->preview = true;
    return true;
}

void lm_saver_stop(struct lm_saver *s)
{
    if (!s || s->pid <= 0)
        return;
    kill(-s->pid, SIGTERM);                                    /* the program leads its own session: the whole group */
    kill(s->pid, SIGTERM);
    waitpid(s->pid, NULL, WNOHANG);                            /* (a zombie is picked up by the next tick if it is not ready yet) */
    lm_info("screensaver ended");
    s->pid = 0;
    drop_shield(s);
}

bool lm_saver_activity(struct lm_saver *s, const struct lm_input_event *ev)
{
    if (!s)
        return false;
    s->last_activity = lm_now_ms();
    reap_if_gone(s);
    s->gone = false;                                           /* someone is here again: it may start after the next idle period */
    if (s->pid > 0 && s->preview && ev) {                      /* a preview shown by hand: it must not vanish at the click that started it */
        if (lm_now_ms() - s->started < PREVIEW_GRACE_MS)
            return true;                                       /* (swallowed: the settings panel under it must not see the button's release) */
        if (ev->type == LM_INPUT_POINTER_MOTION || ev->type == LM_INPUT_POINTER_MOTION_ABS) {
            s->travel += ev->type == LM_INPUT_POINTER_MOTION ? fabs(ev->u.motion.dx) + fabs(ev->u.motion.dy) : 40.0;
            if (s->travel < PREVIEW_TRAVEL)
                return true;
        }
    }
    if (s->pid > 0) {
        lm_saver_stop(s);
        return true;                                           /* this event only woke the screen up */
    }
    return false;
}

void lm_saver_locked(struct lm_saver *s, bool locked)
{
    if (!s)
        return;
    s->last_activity = lm_now_ms();
    s->gone = false;
    if (locked && s->locking && s->pid > 0) {                  /* our own lock: the saver goes on running over it */
        s->shield = true;
        return;
    }
    if (locked)
        lm_saver_stop(s);
    else if (s->shield)
        lm_saver_stop(s);                                      /* unlocked some other way while it covered the lock: it must not cover the session */
}

static void tick_cb(void *data)
{
    struct lm_saver *s = data;
    struct lm_config *cfg = &s->srv->config;
    reap_if_gone(s);
    if (s->pid > 0 && !s->preview && cfg->saver_lock_min > 0 && !s->shield && s->srv->lock && !lm_lock_active(s->srv->lock) &&
        lm_lock_configured(s->srv->lock) && lm_now_ms() - s->started >= (uint64_t)cfg->saver_lock_min * unit_ms()) {
        s->locking = true;                                     /* it has run long enough: lock the screen, but keep it running */
        lm_lock_now(s->srv->lock);
        s->locking = false;
        return;
    }
    if (lm_screenoff_off(s->srv->screenoff)) {                 /* the monitors sleep: nobody sees the picture, so nothing may draw it (the room costs 4 cores) */
        if (s->pid > 0)
            lm_saver_stop(s);
        s->gone = true;                                        /* and it is not started before the next input */
        return;
    }
    if (lm_saver_governs(cfg) && cfg->saver_blank_min > 0 && !lm_screenoff_active(s->srv->screenoff) &&
        !(s->srv->lock && lm_lock_active(s->srv->lock) && !s->shield)) {    /* (the lock screen in front goes by the Security page's "Screen off after", lock.c) */
        /* counted from the start of the saver; when none runs (it ended on its own, there is no command) from the moment it was due */
        uint64_t from = s->pid > 0 ? s->blank_from : s->last_activity + (uint64_t)cfg->saver_min * unit_ms();
        if (lm_idle_inhibited(s->srv->idle_inhibit))            /* a film is on: the times start when it is over */
            s->last_activity = s->blank_from = lm_now_ms();
        else if (lm_now_ms() >= from + (uint64_t)cfg->saver_blank_min * unit_ms() &&
                 (s->pid > 0 || !(s->srv->wm && lm_wm_has_fullscreen(s->srv->wm))))      /* (not under a full screen window that has no saver over it) */
            lm_screenoff_start(s->srv->screenoff);
    }
    if (s->pid > 0 || s->gone || !cfg->saver || cfg->saver_min <= 0)
        return;
    if (lm_idle_inhibited(s->srv->idle_inhibit)) {              /* a film is on: the idle time starts when it is over */
        s->last_activity = lm_now_ms();
        return;
    }
    if (lm_now_ms() - s->last_activity < (uint64_t)cfg->saver_min * unit_ms())
        return;
    if (s->srv->lock && lm_lock_active(s->srv->lock))
        return;
    if (lm_screenoff_active(s->srv->screenoff))                /* the screen is going dark: no saver for the last two seconds */
        return;
    if (s->srv->wm && lm_wm_has_fullscreen(s->srv->wm))        /* a film or a game: nobody touches the keyboard, nobody wants a screensaver */
        return;
    if (!lm_saver_start(s))
        s->last_activity = lm_now_ms();                        /* no command / no fork: try again after another idle period */
}

struct lm_saver *lm_saver_create(struct lm_server *srv)
{
    struct lm_saver *s = calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    s->srv = srv;
    s->last_activity = lm_now_ms();
    s->tick = lm_loop_add_timer(srv->loop, tick_cb, s);
    if (s->tick)
        lm_timer_arm_ms(s->tick, 1000, 1000);
    return s;
}

void lm_saver_destroy(struct lm_saver *s)
{
    if (!s)
        return;
    lm_saver_stop(s);
    if (s->tick)
        lm_timer_destroy(s->tick);
    free(s);
}
