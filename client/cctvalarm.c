#include "cctvalarm.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "cctvconf.h"
#include "cctvlamp.h"
#include "cctvpeople.h"
#include "cctvwho.h"
#include "cctvsounds.h"
#include "cctvtalk.h"
#include "dvrip.h"
#include "util.h"

#define MAX_WATCHED CCTV_MAX

static const char *const WAY[CCTV_SIDES] = { "leave", "arrive", "stranger" };

/* A sound's name out of the file (spaces are written %20). */
static void unspaced(const char *p, char *out, size_t cap)
{
    size_t o = 0;
    for (; *p && o + 1 < cap; p++) {
        if (!strncmp(p, "%20", 3)) {
            out[o++] = ' ';
            p += 2;
        } else {
            out[o++] = *p;
        }
    }
    out[o] = 0;
}

static void put_sound(FILE *f, const char *key, const char *name)
{
    fprintf(f, " %s=", key);
    for (const char *p = name; *p; p++)
        if (*p == ' ')
            fputs("%20", f);
        else
            fputc((unsigned char)*p < 0x20 ? '_' : *p, f);
}

/* The words of a path's two ways, and of a stranger. */
static void side_word(struct cctv_want *want, const char *w)
{
    for (int k = 0; k < CCTV_SIDES; k++) {
        size_t n = strlen(WAY[k]);
        if (strncmp(w, WAY[k], n))
            continue;
        struct cctv_side *s = &want->side[k];
        if (!w[n])
            s->notify = true;
        else if (!strncmp(w + n, "-sound=", 7))
            unspaced(w + n + 7, s->sound, sizeof(s->sound));
        else if (!strncmp(w + n, "-scene=", 7))
            snprintf(s->scene, sizeof(s->scene), "%s", w + n + 7);
    }
}

void cctv_wants_load(const char *path, const char *const *name, struct cctv_want *want, int n)
{
    memset(want, 0, (size_t)n * sizeof(*want));
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    char line[1024];
    while (fgets(line, sizeof(line), f)) {
        char *save = NULL, *w = strtok_r(line, " \t\r\n", &save);
        if (!w || *w == '#')
            continue;
        int i = 0;
        while (i < n && strcmp(name[i], w))
            i++;
        while (i < n && (w = strtok_r(NULL, " \t\r\n", &save))) {
            if (!strcmp(w, "notify"))
                want[i].notify = true;
            else if (!strcmp(w, "record"))
                want[i].record = true;
            else if (!strcmp(w, "lamp"))
                want[i].lamp = true;
            else if (!strncmp(w, "mail=", 5) && strchr(w + 5, '@') && w[5] != '-' && strlen(w + 5) < sizeof(want[i].mail))
                snprintf(want[i].mail, sizeof(want[i].mail), "%s", w + 5);
            else if (!strncmp(w, "scene=", 6))
                snprintf(want[i].scene, sizeof(want[i].scene), "%s", w + 6);
            else if (!strncmp(w, "after=", 6))
                snprintf(want[i].after, sizeof(want[i].after), "%s", w + 6);
            else if (!strncmp(w, "sound=", 6))
                unspaced(w + 6, want[i].sound, sizeof(want[i].sound));
            else if (!strncmp(w, "path=", 5))
                want[i].has_path = cctv_path_parse(w + 5, want[i].path);
            else
                side_word(&want[i], w);
        }
    }
    fclose(f);
}

bool cctv_wants_save(const char *path, const char *const *name, const struct cctv_want *want, int n)
{
    char tmp[PATH_MAX + 16], dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash && slash != dir) {
        *slash = 0;
        mkdir(dir, 0700);
    }
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    unlink(tmp);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    FILE *f = fd >= 0 ? fdopen(fd, "w") : NULL;
    if (!f) {
        if (fd >= 0)
            close(fd);
        return false;
    }
    fprintf(f, "# What mellagui-cctv --watch does when a camera raises an alarm: NAME [notify] [record] [sound=S] [scene=ID] [after=ID] [lamp] [mail=ADDRESS] [path=X1,Y1,...,X4,Y4 [leave|arrive[-sound=S|-scene=ID]] [stranger] [stranger-sound=S]]\n");
    for (int i = 0; i < n; i++) {
        if (!cctv_wanted(&want[i]) && !want[i].has_path)
            continue;
        fprintf(f, "%s%s%s", name[i], want[i].notify ? " notify" : "", want[i].record ? " record" : "");
        if (want[i].lamp)
            fputs(" lamp", f);
        if (want[i].mail[0])
            fprintf(f, " mail=%s", want[i].mail);
        if (want[i].sound[0])
            put_sound(f, "sound", want[i].sound);
        if (want[i].scene[0])
            fprintf(f, " scene=%s", want[i].scene);
        if (want[i].after[0])
            fprintf(f, " after=%s", want[i].after);
        if (want[i].has_path) {
            const int *l = want[i].path;
            fprintf(f, " path=%d,%d,%d,%d,%d,%d,%d,%d", l[0], l[1], l[2], l[3], l[4], l[5], l[6], l[7]);
            for (int k = 0; k < CCTV_SIDES; k++) {
                const struct cctv_side *s = &want[i].side[k];
                char key[24];
                if (s->notify)
                    fprintf(f, " %s", WAY[k]);
                if (s->sound[0]) {
                    snprintf(key, sizeof(key), "%s-sound", WAY[k]);
                    put_sound(f, key, s->sound);
                }
                if (s->scene[0])
                    fprintf(f, " %s-scene=%s", WAY[k], s->scene);
            }
        }
        fputc('\n', f);
    }
    bool ok = !ferror(f);
    ok = fclose(f) == 0 && ok && rename(tmp, path) == 0;
    return ok;
}

/* The watcher's own diary, cctv-watch.log beside the list of cameras: what it saw, what it played and why not, each line with its date and time.
 * Opened for every line, so it is there however long the watcher has run (its stderr is the compositor's log, which is rotated away from under it). */
#define WATCH_LOG_MAX (256 * 1024)          /* then it becomes cctv-watch.log.1 */

static const char *g_log_conf;              /* set while this process is the watcher */

__attribute__((format(printf, 1, 2))) static void wlog(const char *fmt, ...)
{
    char text[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    fprintf(stderr, "mellagui-cctv: %s\n", text);
    if (!g_log_conf)
        return;
    char file[PATH_MAX], old[PATH_MAX + 4], when[32];
    const char *slash = strrchr(g_log_conf, '/');
    snprintf(file, sizeof(file), "%.*scctv-watch.log", slash ? (int)(slash - g_log_conf + 1) : 0, g_log_conf);
    struct stat st;
    if (stat(file, &st) == 0 && st.st_size > WATCH_LOG_MAX) {
        snprintf(old, sizeof(old), "%s.1", file);
        if (rename(file, old) != 0) {}
    }
    int fd = open(file, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        return;
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", &tm);
    dprintf(fd, "%s %s\n", when, text);
    close(fd);
}

static void home_file(const char *conf, char *out, size_t cap)
{
    const char *slash = strrchr(conf, '/');
    snprintf(out, cap, "%.*scctv-home", slash ? (int)(slash - conf + 1) : 0, conf);
}

bool cctv_home(const char *conf)
{
    char file[PATH_MAX];
    home_file(conf, file, sizeof(file));
    return access(file, F_OK) == 0;
}

bool cctv_home_set(const char *conf, bool home)
{
    char file[PATH_MAX];
    home_file(conf, file, sizeof(file));
    if (!home)
        return unlink(file) == 0 || errno == ENOENT;
    int fd = open(file, O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        return false;
    close(fd);
    return true;
}

struct watched {
    struct cctv_entry e;
    struct cctv_target t;                   /* points into e: aim() after e was written or moved */
    struct dv_session s;
    struct dv_packets packets;
    struct cctv_job *rec;
    int64_t next_try, next_alive, rec_end, rec_start;
    int64_t told_motion, told_other;
    int backoff;
    bool refused;
    struct cctv_talk *talk;                 /* a sound that is being played on the camera */
    char playing[40];                       /* its name */
    int64_t told_sound, quiet_at;           /* quiet_at: a movement goes on until then (0 = quiet) */
    char after[40];                         /* the scene to run when it is over */
    struct cctv_follow *follow;             /* watching the path, NULL = no */
    int path[CCTV_PATH_N];                  /* ... this one */
    int64_t told_way[CCTV_WAYS];
    char then[40];                          /* a sound that waits for the one being played */
    pid_t who_pid;                          /* mellagui-cctv --whois (cctvwho.h), 0 = none runs */
    int who_fd;
    char who_line[CCTV_PERSON_NAME + 8];
    size_t who_len;
    int64_t who_kill, who_at;               /* when it is given up on; when `who` was said */
    char who[CCTV_PERSON_NAME];             /* its answer: a name, "?" or "-"; "" = none yet */
    bool greet;                             /* an arrival waits for the answer */
    bool no_who;                            /* the login was refused to it: not tried again */
    struct cctv_lamp *lamp;                 /* the camera's lamp is being held on, or put back */
    int64_t lamp_next;                      /* when a lamp left on is next tried */
    int64_t told_lamp;                      /* the last card about a lamp that would not light */
    struct cctv_job *shot;                  /* the picture for a mail */
    int64_t mail_since, mail_at, mailed;    /* a mail that waits: since when, when it goes (0 = none); the last one */
    int64_t known_at, left_at, came_at;     /* somebody known was named; somebody left / came along the path */
    bool second, present;                   /* the second mail is wanted; the camera reports a person just now */
    int64_t seen_at, gone_at;               /* the last report of a person; when they were found to have gone (0 = not) */
    bool by_path;                           /* ... by the path */
    char film[512];                         /* the recording the pictures come from, and when it began */
    int64_t film_at;
    int64_t down_since, last_at;            /* since when the camera cannot be reached (0 = it can); the last picture was asked for */
    bool told_lost;
    struct cctv_job *lastj;
    char last[512];                         /* that picture, "" = none */
    int64_t heard_at;                       /* when the camera last sent anything */
    int64_t greet_by;                       /* until when arriving waits for a face */
    bool unseen;                            /* ... and it has been told without one */
    char greeted[4][CCTV_PERSON_NAME];      /* who was greeted lately, and when */
    int64_t greeted_at[4];
};

static volatile sig_atomic_t g_quit;
static void on_quit(int sig) { (void)sig; g_quit = 1; }

static void notify(const char *title, const char *body, const char *action)
{
    const char *own = getenv("MELLAGUI_CCTV_NOTIFY");
    char prog[PATH_MAX + 32] = "mellagui-notify";
    if (own && !strcmp(own, "none"))
        return;
    if (own && *own) {
        snprintf(prog, sizeof(prog), "%s", own);
    } else {
        ssize_t n = readlink("/proc/self/exe", prog, PATH_MAX - 1);
        char *slash = n > 0 ? (prog[n] = 0, strrchr(prog, '/')) : NULL;
        strcpy(slash ? slash + 1 : prog, "mellagui-notify");
    }
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) {
            if (action)
                setenv("MELLAGUI_NOTIFY_ACTION", action, 1);
            else
                unsetenv("MELLAGUI_NOTIFY_ACTION");
            setenv("MELLAGUI_NOTIFY_FROM", "CCTV", 1);
            execlp(prog, prog, title, body, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
}

static void smart_program(char *out, size_t cap)
{
    const char *own = getenv("MELLAGUI_SMART_BIN");
    if (own && *own) {
        snprintf(out, cap, "%s", own);
        return;
    }
    ssize_t n = readlink("/proc/self/exe", out, cap - 32);
    char *slash = n > 0 ? (out[n] = 0, strrchr(out, '/')) : NULL;
    strcpy(slash ? slash + 1 : out, "mellagui-smart");
}

int cctv_scenes_list(struct cctv_scene *out, int max)
{
    char prog[PATH_MAX + 32];
    smart_program(prog, sizeof(prog));
    int p[2];
    if (pipe2(p, O_CLOEXEC) < 0)
        return 0;
    pid_t pid = fork();
    if (pid == 0) {
        dup2(p[1], 1);
        execlp(prog, prog, "--scenes", (char *)NULL);
        _exit(127);
    }
    close(p[1]);
    int n = 0;
    FILE *f = fdopen(p[0], "r");
    char line[256];
    while (f && n < max && fgets(line, sizeof(line), f)) {      /* "ID  NAME  (2 things to do)" */
        char *gap = strstr(line, "  "), *end = NULL;
        for (char *q = line; (q = strstr(q, "  (")); q++)
            end = q;
        if (!gap || !end || end <= gap + 2 || gap == line || gap - line >= (int)sizeof(out[n].id) || memchr(line, ' ', (size_t)(gap - line)))
            continue;
        snprintf(out[n].id, sizeof(out[n].id), "%.*s", (int)(gap - line), line);
        snprintf(out[n].name, sizeof(out[n].name), "%.*s", (int)(end - gap - 2), gap + 2);
        n++;
    }
    if (f)
        fclose(f);
    else
        close(p[0]);
    if (pid > 0)
        waitpid(pid, NULL, 0);
    return n;
}

static void run_scene(const char *id)
{
    char prog[PATH_MAX + 32];
    smart_program(prog, sizeof(prog));
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) {
            execlp(prog, prog, "--scene", id, "--notify", (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
}

struct heard {
    struct watched *w;
    const struct cctv_want *want;
    const char *dir, *ffmpeg, *sounds, *conf;
    int after_ms, quiet_ms;
};

/* A person is there: a picture now, the mail after a while (mail_due), unless one waits or one just went. */
static void mail_wanted(const struct heard *h)
{
    struct watched *w = h->w;
    int64_t now = lm_mono_ms();
    if (!h->want->mail[0] || cctv_home(h->conf) || w->mail_at || (w->mailed && now - w->mailed < CCTV_MAIL_EVERY_MS))
        return;
    const char *env = getenv("MELLAGUI_CCTV_MAIL_WAIT_MS");
    w->mail_since = now;
    w->second = true;
    w->seen_at = now;
    w->gone_at = 0;
    w->film[0] = 0;
    if (!w->rec && h->ffmpeg) {
        w->rec = cctv_job_start(&w->t, CCTV_RECORD, h->dir, h->ffmpeg);
        w->rec_start = now;
        w->rec_end = now + CCTV_AFTER_MS;
    }
    w->mail_at = now + (env && atoi(env) > 0 ? atoi(env) : CCTV_MAIL_WAIT_MS);
    cctv_job_free(w->shot);
    w->shot = h->ffmpeg ? cctv_job_start(&w->t, CCTV_SNAPSHOT, h->dir, h->ffmpeg) : NULL;
}

struct alert {
    const char *camera, *to, *subject, *text;
    const char *picture;                    /* one, ready; or NULL */
    const char *ffmpeg, *film;              /* else: CCTV_SERIES pictures out of this recording, from `from` seconds on, `len` long */
    double from, len;
};

static void run_wait(char *const *argv, int *status)
{
    pid_t p = fork();
    if (p == 0) {
        execvp(argv[0], argv);
        _exit(127);
    }
    *status = -1;
    if (p > 0 && waitpid(p, status, 0) != p)
        *status = -1;
}

/* In a child of a child: the pictures are cut, the mail program runs, the pictures are removed; a card when the mail did not go. */
static void mail_child(const struct alert *m)
{
    const char *own = getenv("MELLAGUI_CCTV_MAIL_BIN");
    char prog[PATH_MAX + 32] = "mellagui-mail";
    if (own && *own) {
        snprintf(prog, sizeof(prog), "%s", own);
    } else {
        ssize_t n = readlink("/proc/self/exe", prog, PATH_MAX - 1);
        char *slash = n > 0 ? (prog[n] = 0, strrchr(prog, '/')) : NULL;
        strcpy(slash ? slash + 1 : prog, "mellagui-mail");
    }
    static char dir[PATH_MAX], file[CCTV_SERIES][PATH_MAX + 16];
    char *argv[5 + CCTV_SERIES + 1] = { prog, "--alert", (char *)m->to, (char *)m->subject, (char *)m->text };
    int argc = 5, status = 0;
    const char *run = getenv("XDG_RUNTIME_DIR");
    dir[0] = 0;
    if (m->picture) {
        argv[argc++] = (char *)m->picture;
    } else if (m->film && run) {
        snprintf(dir, sizeof(dir), "%s/mellagui-cctv-mail-XXXXXX", run);
        if (mkdtemp(dir)) {
            char from[32], len[32], rate[32], out[PATH_MAX + 16];
            snprintf(from, sizeof(from), "%.1f", m->from);
            snprintf(len, sizeof(len), "%.1f", m->len);
            snprintf(rate, sizeof(rate), "fps=%.3f,scale=1280:-2", CCTV_SERIES / m->len);
            snprintf(out, sizeof(out), "%s/%%02d.jpg", dir);
            char *cut[] = { (char *)m->ffmpeg, "-nostdin", "-v", "error", "-ss", from, "-t", len, "-i", (char *)m->film, "-vf", rate, "-q:v", "4",
                            "-frames:v", "8", out, NULL };
            run_wait(cut, &status);
            for (int i = 0; i < CCTV_SERIES; i++) {
                snprintf(file[i], sizeof(file[i]), "%s/%02d.jpg", dir, i + 1);
                if (access(file[i], R_OK) == 0)
                    argv[argc++] = file[i];
            }
        } else {
            dir[0] = 0;
        }
    }
    run_wait(argv, &status);
    if (status < 0 || !WIFEXITED(status) || WEXITSTATUS(status)) {
        char title[96];
        snprintf(title, sizeof(title), "Camera %s", m->camera);
        notify(title, "The mail could not be sent", NULL);
    }
    if (dir[0]) {
        for (int i = 0; i < CCTV_SERIES; i++)
            unlink(file[i]);
        rmdir(dir);
    }
}

static void mail_send(const struct alert *m)
{
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) {
            mail_child(m);
            _exit(0);
        }
        _exit(0);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
}

/* The clock's time of a moment of the monotonic clock. */
static void clock_text(int64_t at, const char *form, char *out, size_t cap)
{
    time_t t = time(NULL) - (time_t)((lm_mono_ms() - at) / 1000);
    struct tm tm;
    out[0] = 0;
    if (localtime_r(&t, &tm))
        strftime(out, cap, form, &tm);
}

/* The second mail: is the person gone, and is the film of it finished? */
static void mail_gone(struct watched *w, const struct cctv_want *want, const char *conf, const char *ffmpeg, int64_t now)
{
    if (!w->second)
        return;
    struct cctv_status s = { .state = CCTV_DONE };
    if (w->rec) {
        cctv_job_status(w->rec, &s);
        if (s.file[0]) {
            snprintf(w->film, sizeof(w->film), "%s", s.file);
            if (s.state == CCTV_RECORDING)
                w->film_at = s.since_ms;
        }
    }
    if (w->mail_at)                                 /* (the first mail has not gone) */
        return;
    if (!want->mail[0] || !ffmpeg || cctv_home(conf) || now - w->mail_since > CCTV_GONE_GIVE_UP_MS) {
        w->second = false;
        return;
    }
    const char *env = getenv("MELLAGUI_CCTV_GONE_MS");
    int gone = env && atoi(env) > 0 ? atoi(env) : CCTV_GONE_MS;
    if (!w->gone_at) {
        if (w->left_at >= w->mail_since && w->left_at > w->came_at) {
            w->gone_at = w->left_at;
            w->by_path = true;
        } else if (!w->present && now - w->seen_at >= gone) {
            w->gone_at = w->seen_at;
            w->by_path = false;
        }
        return;
    }
    if (w->by_path && now - w->gone_at < (gone < 10000 ? gone : 10000))
        return;                                     /* (the film goes on until they are out of the picture) */
    if (w->rec && s.state != CCTV_DONE && s.state != CCTV_FAILED) {
        cctv_job_stop(w->rec);
        return;
    }
    w->second = false;
    double off = w->film_at ? (double)(w->gone_at - w->film_at) / 1000 : 0;
    double from = off - (w->by_path ? 4 : 12), len = 14;
    char when[32], date[32], subject[128], text[200];
    clock_text(w->gone_at, "%H:%M:%S", when, sizeof(when));
    clock_text(w->gone_at, "%d.%m.%Y", date, sizeof(date));
    snprintf(subject, sizeof(subject), w->by_path ? "Camera %s: the person left, %s %s" : "Camera %s: no person seen since %s %s", w->t.name, date, when);
    snprintf(text, sizeof(text), "%s\n", subject);
    struct alert m = { .camera = w->t.name, .to = want->mail, .subject = subject, .text = text, .ffmpeg = ffmpeg, .film = w->film[0] ? w->film : NULL,
                       .from = from > 0 ? from : 0, .len = len };
    mail_send(&m);
}

/* A mail that waits goes when its time has come, the faces are done and the picture is there. */
static void mail_due(struct watched *w, const struct cctv_want *want, const char *conf, int64_t now)
{
    if (!w->mail_at || now < w->mail_at || w->who_pid > 0 || w->greet)
        return;
    struct cctv_status s = { .state = CCTV_FAILED };
    if (w->shot)
        cctv_job_status(w->shot, &s);
    if (w->shot && s.state != CCTV_DONE && s.state != CCTV_FAILED && now < w->mail_at + 15000)
        return;
    int64_t from = w->mail_since - 30000;
    bool known = w->known_at && w->known_at >= from;
    bool only_left = w->left_at && w->left_at >= from && !(w->came_at && w->came_at >= from);
    if (want->mail[0] && !known && !only_left && !cctv_home(conf)) {
        w->mailed = now;
        bool picture = s.state == CCTV_DONE && s.file[0];
        char when[32], subject[128], text[256];
        clock_text(w->mail_since, "%d.%m.%Y %H:%M", when, sizeof(when));
        snprintf(subject, sizeof(subject), "Camera %s: a person at %s", w->t.name, when);
        snprintf(text, sizeof(text), "The camera %s saw a person (%s).%s\n", w->t.name, when, picture ? "" : " No picture could be taken.");
        struct alert m = { .camera = w->t.name, .to = want->mail, .subject = subject, .text = text, .picture = picture ? s.file : NULL };
        mail_send(&m);
    } else {
        w->second = false;
    }
    w->mail_at = 0;
    cctv_job_free(w->shot);
    w->shot = NULL;
}

/* A sound on the camera's loudspeaker, by its name. */
static void play_sound(const struct heard *h, const char *name)
{
    struct cctv_sound list[CCTV_SOUNDS_MAX];
    int n = cctv_sounds_list(h->sounds, list, CCTV_SOUNDS_MAX);
    for (int i = 0; i < n; i++)
        if (!strcmp(list[i].name, name)) {
            h->w->talk = cctv_talk_play(&h->w->t, &list[i], h->ffmpeg);
            snprintf(h->w->playing, sizeof(h->w->playing), "%s", name);
            wlog("%s: sound %s: %s", h->w->t.name, name, h->w->talk ? "being sent to the camera" : "COULD NOT BE STARTED");
            return;
        }
    wlog("%s: sound %s: NOT FOUND among the sounds", h->w->t.name, name);
}

/* What an alert's card says, with the name of the sound that goes with it, if any. */
static void tell(const char *camera, const char *text, const char *sound, bool moving)
{
    char title[96], body[256], name[40], action[64];
    snprintf(action, sizeof(action), "cctv/%s", camera);
    snprintf(title, sizeof(title), "Camera %s", camera);
    snprintf(name, sizeof(name), "%s", sound);
    for (char *p = name; *p; p++)
        if (*p == '_')
            *p = ' ';
    snprintf(body, sizeof(body), "%s%s%s", text, name[0] ? " - sound: " : "", name);
    notify(title, body, moving && strlen(action) <= 40 ? action : NULL);
}

/* Is the camera there? A mail when it has been gone for a while, and when it is back; meanwhile a picture of it is kept for the first one. */
static void camera_there(struct watched *w, const struct cctv_want *want, const char *conf, const char *ffmpeg, int64_t now)
{
    const char *env = getenv("MELLAGUI_CCTV_LOST_MS"), *run = getenv("XDG_RUNTIME_DIR");
    if (w->lastj) {
        struct cctv_status s;
        cctv_job_status(w->lastj, &s);
        if (s.state == CCTV_DONE || s.state == CCTV_FAILED) {
            if (s.state == CCTV_DONE && s.file[0]) {
                if (w->last[0] && strcmp(w->last, s.file))
                    unlink(w->last);
                snprintf(w->last, sizeof(w->last), "%s", s.file);
            }
            cctv_job_free(w->lastj);
            w->lastj = NULL;
        }
    }
    if (!want->mail[0] || w->refused) {
        w->down_since = 0;
        w->told_lost = false;
        return;
    }
    if (w->s.ctl >= 0 && ffmpeg && run && !w->lastj && (!w->last_at || now - w->last_at >= CCTV_LAST_MS)) {
        char dir[PATH_MAX];
        snprintf(dir, sizeof(dir), "%s/mellagui-cctv-last", run);
        w->last_at = now;
        w->lastj = cctv_job_start(&w->t, CCTV_SNAPSHOT, dir, ffmpeg);
    }
    bool back = w->s.ctl >= 0 && w->told_lost, lost = false;
    if (w->s.ctl >= 0) {
        w->down_since = 0;
        w->told_lost = false;
    } else if (!w->down_since) {
        w->down_since = now;
    } else if (!w->told_lost && now - w->down_since >= (env && atoi(env) > 0 ? atoi(env) : CCTV_LOST_MS)) {
        w->told_lost = lost = true;
        tell(w->t.name, "The camera cannot be reached", "", false);
    }
    if ((!back && !lost) || cctv_home(conf))
        return;
    char when[32], subject[128], text[256];
    clock_text(lost ? w->down_since : now, "%d.%m.%Y %H:%M", when, sizeof(when));
    snprintf(subject, sizeof(subject), lost ? "Camera %s cannot be reached since %s" : "Camera %s is back, %s", w->t.name, when);
    snprintf(text, sizeof(text), "%s\n%s", subject, lost && w->last[0] ? "The picture is the last one kept of it, at most 10 minutes older than that.\n" : "");
    struct alert m = { .camera = w->t.name, .to = want->mail, .subject = subject, .text = text, .picture = lost && w->last[0] ? w->last : NULL };
    mail_send(&m);
}

/* Where the mode the lamp had is kept while it is on: beside the list of cameras. */
static void lamp_file(const char *conf, const char *camera, char *out, size_t cap)
{
    const char *slash = strrchr(conf, '/');
    int n = snprintf(out, cap, "%.*scctv-lamp-", slash ? (int)(slash - conf + 1) : 0, conf);
    for (; *camera && n >= 0 && (size_t)n + 1 < cap; camera++)
        out[n++] = *camera == '/' ? '_' : *camera;
    if (n >= 0 && (size_t)n < cap)
        out[n] = 0;
}

static void lamp_for(const struct heard *h, int ms)
{
    struct watched *w = h->w;
    if (w->lamp && cctv_lamp_keep(w->lamp, ms))
        return;
    cctv_lamp_free(w->lamp);
    char file[PATH_MAX];
    lamp_file(h->conf, w->t.name, file, sizeof(file));
    w->lamp = cctv_lamp_start(&w->t, file, ms);
}

static void on_message(void *ud, int msg, const uint8_t *body, size_t len)
{
    struct heard *h = ud;
    struct watched *w = h->w;
    char event[64];
    bool begins;
    if (msg != DV_MSG_ALARM || !dv_alarm_parse((const char *)body, len, event, sizeof(event), &begins))
        return;
    bool human = strstr(event, "Human") || strstr(event, "human"), motion = human || strstr(event, "Motion") || strstr(event, "motion");
    int64_t now = lm_mono_ms();
    if (motion && h->want->record) {
        if (begins && !w->rec) {
            w->rec = cctv_job_start(&w->t, CCTV_RECORD, h->dir, h->ffmpeg);
            w->rec_start = now;
        }
        if (w->rec)
            w->rec_end = now + h->after_ms;
    }
    if (motion && (h->want->scene[0] || h->want->after[0]) && (begins || w->quiet_at)) {
        if (!w->quiet_at && h->want->scene[0])
            run_scene(h->want->scene);
        w->quiet_at = now + h->quiet_ms;
        snprintf(w->after, sizeof(w->after), "%s", h->want->after);
    }
    if (human && h->want->lamp && ((begins && cctv_lamp_night()) || (w->lamp && !cctv_lamp_done(w->lamp))))
        lamp_for(h, h->quiet_ms);
    if (human && begins)
        mail_wanted(h);
    if (human) {
        w->present = begins;
        w->seen_at = now;
        if (begins)
            w->gone_at = 0;                     /* (there again) */
    }
    const char *sound = "";                 /* the one this event sets off */
    if (motion && begins && h->want->sound[0] && !w->talk && (!w->told_sound || now - w->told_sound >= CCTV_SOUND_EVERY_MS)) {
        w->told_sound = now;
        play_sound(h, h->want->sound);
        sound = h->want->sound;
    }
    if (begins)
        wlog("%s: the camera reports %s%s%s", w->t.name, event, sound[0] ? ", sound: " : "", sound);
    if (!begins || !h->want->notify)
        return;
    int64_t *told = motion ? &w->told_motion : &w->told_other;
    if (*told && now - *told < CCTV_NOTIFY_EVERY_MS)
        return;
    *told = now;
    char text[160];
    if (motion)
        snprintf(text, sizeof(text), "%s%s", human ? "A person is moving" : "Something is moving", h->want->record ? " - recording" : "");
    else
        snprintf(text, sizeof(text), "Alarm: %s", event);
    tell(w->t.name, text, sound, motion);
}

/* A sound now, or after the one that is being played. */
static void sound_in_turn(const struct heard *h, const char *name)
{
    if (h->w->talk) {
        snprintf(h->w->then, sizeof(h->w->then), "%s", name);
        wlog("%s: sound %s: waits for %s to end", h->w->t.name, name, h->w->playing);
    } else
        play_sound(h, name);
}

/* ---- who is arriving (cctvwho.h) -------------------------------------------------------------------------------------------- */

#define WHO_FRESH_MS 20000              /* an answer got before the arrival was told counts this long */

/* Is there anybody with pictures? */
static bool known_people(const char *conf)
{
    static char name[CCTV_PEOPLE_MAX][CCTV_PERSON_NAME];
    int pictures[CCTV_PEOPLE_MAX];
    char dir[PATH_MAX];
    cctv_people_dir(dir, sizeof(dir), conf);
    int n = cctv_people_names(dir, name, pictures, CCTV_PEOPLE_MAX);
    for (int i = 0; i < n; i++)
        if (pictures[i])
            return true;
    return false;
}

static bool naming_wanted(const struct heard *h)
{
    return h->ffmpeg && !h->w->no_who && (cctv_side_wanted(&h->want->side[CCTV_ARRIVING]) || cctv_side_wanted(&h->want->side[CCTV_STRANGER]))
           && faceid_installed() && known_people(h->conf);
}

static void who_stop(struct watched *w)
{
    if (w->who_pid > 0) {
        close(w->who_fd);
        kill(w->who_pid, SIGKILL);          /* (its ffmpeg goes with it) */
        waitpid(w->who_pid, NULL, 0);
    }
    w->who_pid = 0;
    w->who[0] = 0;
    w->greet = false;
}

static void who_start(const struct heard *h)
{
    struct watched *w = h->w;
    int p[2];
    if (w->who_pid > 0 || pipe2(p, O_CLOEXEC) < 0)
        return;
    pid_t pid = fork();
    if (pid == 0) {
        dup2(p[1], 1);
        execl("/proc/self/exe", "mellagui-cctv", "--config", h->conf, "--whois", w->t.name, (char *)NULL);
        _exit(127);
    }
    close(p[1]);
    if (pid < 0) {
        close(p[0]);
        return;
    }
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    const char *env = getenv("MELLAGUI_CCTV_WHO_MS");
    w->who_pid = pid;
    w->who_fd = p[0];
    w->who_len = 0;
    w->who[0] = 0;
    w->who_kill = lm_mono_ms() + (env && atoi(env) > 0 ? atoi(env) : CCTV_WHO_MS) + 15000;
}

/* The faces' own files are read once ahead of time (cctvpeople keeps what it works out), so that the first arrival does not wait for it. */
static void who_ready(const struct heard *h)
{
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) {
            int null = open("/dev/null", O_WRONLY);
            if (null >= 0)
                dup2(null, 1);
            execl("/proc/self/exe", "mellagui-cctv", "--config", h->conf, "--people", (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
}

static void who_read(struct watched *w, int64_t now)
{
    if (w->who_pid <= 0)
        return;
    ssize_t k = read(w->who_fd, w->who_line + w->who_len, sizeof(w->who_line) - 1 - w->who_len);
    if (k > 0)
        w->who_len += (size_t)k;
    bool ended = k == 0 || (k < 0 && errno != EAGAIN && errno != EINTR) || w->who_len == sizeof(w->who_line) - 1;
    if (!ended && now < w->who_kill)
        return;
    close(w->who_fd);
    if (!ended)
        kill(w->who_pid, SIGKILL);
    int status = 0;
    if (waitpid(w->who_pid, &status, 0) == w->who_pid && WIFEXITED(status) && WEXITSTATUS(status) == CCTV_WHO_REFUSED)
        w->no_who = true;
    w->who_pid = 0;
    w->who_line[w->who_len] = 0;
    char *nl = strchr(w->who_line, '\n');
    if (nl)
        *nl = 0;
    snprintf(w->who, sizeof(w->who), "%.*s", CCTV_PERSON_NAME - 1, nl && w->who_line[0] ? w->who_line : "-");
    w->who_at = now;
    wlog("%s: the faces: %s", w->t.name, !strcmp(w->who, "?") ? "somebody not known" : !strcmp(w->who, "-") ? "no face seen" : w->who);
}

/* Was this one greeted a short while ago? If not, now they are. */
static bool greeted_lately(struct watched *w, const char *name, int64_t now)
{
    int old = 0;
    for (int i = 0; i < 4; i++) {
        if (w->greeted_at[i] && !strcmp(w->greeted[i], name)) {
            if (now - w->greeted_at[i] < CCTV_GREET_EVERY_MS)
                return true;
            old = i;
            break;
        }
        if (w->greeted_at[i] < w->greeted_at[old])
            old = i;
    }
    snprintf(w->greeted[old], sizeof(w->greeted[old]), "%s", name);
    w->greeted_at[old] = now;
    return false;
}

/* Arriving's card and sound, or a stranger's. At home the sound is left out. */
static void arrival_told(const struct heard *h, bool stranger, const char *text, bool quiet)
{
    struct watched *w = h->w;
    const struct cctv_side *s = &h->want->side[stranger ? CCTV_STRANGER : CCTV_ARRIVING];
    const char *sound = quiet || cctv_home(h->conf) ? "" : s->sound;
    wlog("%s: %s, sound: %s%s", w->t.name, text, sound[0] ? sound : "none",
         sound[0] || !s->sound[0] ? "" : quiet ? " (the same one was just played)" : " (left out: somebody is home)");
    if (s->notify)
        tell(w->t.name, text, sound, true);
    if (sound[0])
        sound_in_turn(h, sound);
}

static const char *s_arrive(const struct heard *h) { return h->want->side[CCTV_ARRIVING].sound; }

/* The answer about who is there. Somebody known: their own sound and no card. Else, for an arrival that waits, a card and a sound: a stranger's, or
 * arriving's. After arriving was already told without a face only a known one's greeting or a stranger's own is still to come. */
static void greet(const struct heard *h)
{
    struct watched *w = h->w;
    bool unknown = !strcmp(w->who, "?"), noface = !strcmp(w->who, "-");
    if (!unknown && !noface) {
        char dir[PATH_MAX], sound[40];
        cctv_people_dir(dir, sizeof(dir), h->conf);
        cctv_person_sound(dir, w->who, sound, sizeof(sound));
        w->known_at = lm_mono_ms();
        if (!greeted_lately(w, w->who, w->known_at)) {
            wlog("%s: %s is there, sound: %s", w->t.name, w->who, sound[0] ? sound : "none");
            if (sound[0])
                sound_in_turn(h, sound);
        }
    } else {
        bool stranger = unknown && cctv_side_wanted(&h->want->side[CCTV_STRANGER]);
        if (!w->unseen || stranger)
            arrival_told(h, stranger, stranger ? "A stranger is arriving" : unknown ? "Someone is arriving (not recognised)" : "Someone is arriving (no face seen)",
                         w->unseen && !strcmp(s_arrive(h), h->want->side[CCTV_STRANGER].sound));      /* (the same warning was just played) */
    }
    w->greet = w->unseen = false;
    w->who[0] = 0;
}

/* Somebody goes along the path. */
static void walked(const struct heard *h, int way)
{
    struct watched *w = h->w;
    const struct cctv_side *s = &h->want->side[way];
    int64_t now = lm_mono_ms();
    bool naming = way == CCTV_ARRIVING && naming_wanted(h);
    bool just_greeted = way == CCTV_ARRIVING && w->known_at && lm_mono_ms() - w->known_at < 30000;
    wlog("%s: seen %s along the path", w->t.name, way == CCTV_LEAVING ? "leaving" : "arriving");
    if (way == CCTV_ARRIVING) {
        w->came_at = now;
        mail_wanted(h);
        w->gone_at = 0;
    } else if (way == CCTV_LEAVING) {
        w->left_at = now;
    }
    if (!naming && !cctv_side_wanted(s))
        return;
    if (w->told_way[way] && now - w->told_way[way] < CCTV_WAY_EVERY_MS) {
        wlog("%s: nothing told: it was told %d s ago", w->t.name, (int)((now - w->told_way[way]) / 1000));
        return;
    }
    w->told_way[way] = now;
    if (s->scene[0])
        run_scene(s->scene);
    if (just_greeted) {                     /* (known by their face before the way was) */
        wlog("%s: nothing told: somebody known was just greeted", w->t.name);
        return;
    }
    if (!naming) {
        const char *sound = way == CCTV_ARRIVING && cctv_home(h->conf) ? "" : s->sound;
        wlog("%s: sound: %s%s", w->t.name, sound[0] ? sound : "none", !sound[0] && s->sound[0] ? " (left out: somebody is home)" : "");
        if (s->notify)
            tell(w->t.name, way == CCTV_LEAVING ? "Someone is leaving" : "Someone is arriving", sound, true);
        if (sound[0])
            sound_in_turn(h, sound);
        return;
    }
    if (w->who[0] && (!strcmp(w->who, "-") || now - w->who_at > WHO_FRESH_MS))
        w->who[0] = 0;                      /* (what was seen before is of no use: look again) */
    if (!w->who[0])
        who_start(h);
    if (w->who_pid <= 0 && !w->who[0])
        snprintf(w->who, sizeof(w->who), "-");
    w->greet = true;                        /* (the card and the sound follow when it is known who: greet) */
    w->unseen = false;
    const char *wait = getenv("MELLAGUI_CCTV_FACE_WAIT_MS");
    w->greet_by = now + (wait && atoi(wait) > 0 ? atoi(wait) : CCTV_FACE_WAIT_MS);
}

static void drop(struct watched *w, int64_t now)
{
    if (w->s.ctl >= 0)
        wlog("%s: the connection was lost", w->e.name);
    dv_close(&w->s);
    w->packets.len = 0;
    w->backoff = w->backoff ? (w->backoff * 2 > 60000 ? 60000 : w->backoff * 2) : 2000;
    w->next_try = now + w->backoff;
}

static void aim(struct watched *w)
{
    w->t = (struct cctv_target){ .name = w->e.name, .host = w->e.host, .port = w->e.port, .user = w->e.user, .password = w->e.pass };
}

static void forget(struct watched *w)
{
    cctv_job_free(w->rec);                  /* (stops it first: the file is finished) */
    w->rec = NULL;
    cctv_talk_free(w->talk);
    w->talk = NULL;
    w->then[0] = 0;
    who_stop(w);
    cctv_job_free(w->shot);
    w->shot = NULL;
    cctv_job_free(w->lastj);
    w->lastj = NULL;
    if (w->last[0])
        unlink(w->last);
    w->mail_at = 0;
    w->second = false;
    cctv_lamp_free(w->lamp);
    w->lamp = NULL;
    cctv_follow_free(w->follow);
    w->follow = NULL;
    if (w->quiet_at && w->after[0])
        run_scene(w->after);                /* (a lamp switched on for a movement is not left on) */
    w->quiet_at = 0;
    dv_close(&w->s);
    dv_packets_free(&w->packets);
}

/* Reads the list again when its file is another than the one read before; *n cameras of w[] are kept up to date. */
static void follow_list(const char *path, struct stat *seen, struct watched *w, int *n)
{
    struct stat st;
    if (stat(path, &st) != 0)
        memset(&st, 0, sizeof(st));
    if (st.st_ino == seen->st_ino && st.st_size == seen->st_size && st.st_mtim.tv_sec == seen->st_mtim.tv_sec && st.st_mtim.tv_nsec == seen->st_mtim.tv_nsec)
        return;
    *seen = st;
    struct cctv_entry e[CCTV_MAX];
    char note[200];
    int now = cctvconf_load(path, e, note, sizeof(note));
    static struct watched old[MAX_WATCHED];
    int had = *n;
    bool used[MAX_WATCHED] = { false };
    memcpy(old, w, sizeof(old));
    for (int i = 0; i < now; i++) {
        int from = -1;                      /* the one with this address and login, best the one with the name too */
        for (int k = 0; k < had; k++)
            if (!used[k] && cctvconf_same_login(&old[k].e, &e[i]) && (from < 0 || !strcmp(old[k].e.name, e[i].name)))
                from = k;
        if (from >= 0) {
            used[from] = true;
            w[i] = old[from];
        } else {
            memset(&w[i], 0, sizeof(w[i]));
            dv_init(&w[i].s);
        }
        w[i].e = e[i];
        aim(&w[i]);
    }
    for (int k = 0; k < had; k++)
        if (!used[k]) {
            aim(&old[k]);
            forget(&old[k]);
        }
    *n = now;
}

int cctv_watch(const char *conf_path, const char *wants_path, const char *dir, const char *ffmpeg)
{
    const char *run = getenv("XDG_RUNTIME_DIR"), *display = getenv("WAYLAND_DISPLAY");
    if (!run || !*run) {
        fprintf(stderr, "mellagui-cctv: XDG_RUNTIME_DIR is not set\n");
        return 1;
    }
    char lock[PATH_MAX], socket_path[PATH_MAX] = "";
    snprintf(lock, sizeof(lock), "%s/mellagui-cctv.watch", run);
    int lfd = open(lock, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (lfd < 0 || flock(lfd, LOCK_EX | LOCK_NB) < 0)
        return 1;                           /* another one watches: it reads the file anew by itself */
    if (display && *display)
        snprintf(socket_path, sizeof(socket_path), "%s%s%s", display[0] == '/' ? "" : run, display[0] == '/' ? "" : "/", display);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_DFL);               /* (an ignored one is inherited, and then no child tells how it ended) */
    struct sigaction sa = { .sa_handler = on_quit };
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    static struct watched w[MAX_WATCHED];
    struct cctv_want want[MAX_WATCHED];
    struct stat listed = { 0 };
    int n = 0, idle_turns = 0;
    const char *env = getenv("MELLAGUI_CCTV_AFTER_MS");
    int after = env && atoi(env) > 0 ? atoi(env) : CCTV_AFTER_MS;
    const char *qenv = getenv("MELLAGUI_CCTV_QUIET_MS");
    int quiet = qenv && atoi(qenv) > 0 ? atoi(qenv) : CCTV_QUIET_MS;
    char sounds[PATH_MAX];
    cctv_sounds_dir(conf_path, sounds, sizeof(sounds));
    static uint8_t buf[65536];
    g_log_conf = conf_path;
    int home = -1;                          /* (not looked yet) */
    wlog("the watcher started (pid %d)", (int)getpid());
    while (!g_quit) {
        if (home != (int)cctv_home(conf_path)) {
            home = cctv_home(conf_path);
            wlog("%s", home ? "somebody is home: no arriving or stranger sound, no mail" : "nobody is home: sounds and mail are on");
        }
        follow_list(conf_path, &listed, w, &n);
        const char *names[MAX_WATCHED];
        for (int i = 0; i < n; i++)
            names[i] = w[i].e.name;
        cctv_wants_load(wants_path, names, want, n);
        struct stat st;
        if (socket_path[0] && stat(socket_path, &st) != 0)
            break;
        bool anything = false;
        int64_t now = lm_mono_ms();
        for (int i = 0; i < n; i++) {
            bool path = ffmpeg && cctv_path_wanted(&want[i]);
            bool wanted = want[i].notify || (want[i].record && ffmpeg) || want[i].lamp || want[i].mail[0] || want[i].sound[0] || want[i].scene[0] || want[i].after[0] || path;
            anything |= wanted;
            struct heard h = { .w = &w[i], .want = &want[i], .dir = dir, .ffmpeg = ffmpeg, .sounds = sounds, .conf = conf_path };
            if (w[i].follow && (!path || w[i].refused || memcmp(w[i].path, want[i].path, sizeof(w[i].path)))) {
                cctv_follow_free(w[i].follow);
                w[i].follow = NULL;
                who_stop(&w[i]);
            }
            if (w[i].follow) {
                unsigned x = cctv_follow_take(w[i].follow);
                if (w[i].who[0] && !w[i].greet && now - w[i].who_at > WHO_FRESH_MS)
                    w[i].who[0] = 0;
                if ((x & CCTV_SOMEBODY) && !w[i].who[0] && naming_wanted(&h))
                    who_start(&h);          /* the faces are looked at before the way is known */
                if ((x & 1u << CCTV_LEAVING) && !(x & 1u << CCTV_ARRIVING) && !w[i].greet)
                    who_stop(&w[i]);
                for (int k = 0; k < CCTV_WAYS; k++)
                    if (x & 1u << k)
                        walked(&h, k);
            }
            who_read(&w[i], now);
            bool named = w[i].who[0] && strcmp(w[i].who, "?") && strcmp(w[i].who, "-");
            if (w[i].greet && w[i].who[0]) {
                greet(&h);
            } else if (named && !(w[i].left_at && now - w[i].left_at < 60000)) {
                greet(&h);                  /* known: no need to know the way */
            } else if (w[i].greet && !w[i].unseen && now >= w[i].greet_by) {
                w[i].unseen = true;
                arrival_told(&h, false, "Someone is arriving (no face seen yet)", false);
            }
            mail_due(&w[i], &want[i], conf_path, now);
            mail_gone(&w[i], &want[i], conf_path, ffmpeg, now);
            camera_there(&w[i], &want[i], conf_path, ffmpeg, now);
            if (w[i].talk) {
                struct cctv_talk_state ts;
                cctv_talk_state(w[i].talk, &ts);
                if (ts.state == CCTV_TALK_ENDED) {
                    wlog("%s: sound %s: %s%s", w[i].t.name, w[i].playing, ts.failed ? "FAILED: " : "sent", ts.failed ? ts.msg : "");
                    cctv_talk_free(w[i].talk);
                    w[i].talk = NULL;
                }
            }
            if (!w[i].talk && w[i].then[0]) {
                play_sound(&h, w[i].then);
                w[i].then[0] = 0;
            }
            if (w[i].quiet_at && now >= w[i].quiet_at) {
                w[i].quiet_at = 0;
                if (w[i].after[0])
                    run_scene(w[i].after);
            }
            if (w[i].rec) {
                struct cctv_status rs;
                cctv_job_status(w[i].rec, &rs);
                if (rs.state == CCTV_DONE || rs.state == CCTV_FAILED) {
                    cctv_job_free(w[i].rec);
                    w[i].rec = NULL;
                } else if ((!want[i].record && !w[i].second) || (now >= w[i].rec_end && !w[i].second) || now - w[i].rec_start >= CCTV_LONGEST_MS) {
                    cctv_job_stop(w[i].rec);
                }
            }
            if (w[i].second && !w[i].rec && !w[i].gone_at && ffmpeg && w[i].s.ctl >= 0 && now - w[i].rec_start >= CCTV_LONGEST_MS) {
                w[i].rec = cctv_job_start(&w[i].t, CCTV_RECORD, dir, ffmpeg);
                w[i].rec_start = now;
                w[i].rec_end = now + after;
            }
            if (w[i].lamp && !want[i].lamp)
                cctv_lamp_off(w[i].lamp);
            int news = w[i].lamp ? cctv_lamp_news(w[i].lamp) : 0;
            if (news > 0)
                tell(w[i].t.name, "Lamp switched on for a person", "", true);
            else if (news < 0 && (!w[i].told_lamp || now - w[i].told_lamp >= CCTV_NOTIFY_EVERY_MS)) {
                w[i].told_lamp = now;
                tell(w[i].t.name, "The lamp could not be switched on", "", true);
            }
            if (w[i].lamp && cctv_lamp_done(w[i].lamp)) {
                cctv_lamp_free(w[i].lamp);
                w[i].lamp = NULL;
                w[i].lamp_next = now + 60000;
            }
            if (!w[i].lamp && w[i].s.ctl >= 0 && now >= w[i].lamp_next) {    /* (one that was left on, by a watcher that was killed) */
                char file[PATH_MAX];
                lamp_file(conf_path, w[i].t.name, file, sizeof(file));
                if (access(file, F_OK) == 0)
                    lamp_for(&h, 0);
            }
            if (!wanted) {
                dv_close(&w[i].s);
                continue;
            }
            if (path && !w[i].follow && w[i].s.ctl >= 0) {      /* (only with a login that was just let in) */
                w[i].follow = cctv_follow_start(&w[i].t, want[i].path, ffmpeg);
                memcpy(w[i].path, want[i].path, sizeof(w[i].path));
                if (naming_wanted(&h))
                    who_ready(&h);
            }
            if (w[i].s.ctl >= 0 || w[i].refused || now < w[i].next_try)
                continue;
            char err[160] = "";
            int r = dv_login(&w[i].s, w[i].t.host, w[i].t.port, w[i].t.user, w[i].t.password, -1, err, sizeof(err));
            if (r > 0) {
                w[i].refused = true;
                wlog("%s: not watched, the login was refused: %s", w[i].t.name, err);
                char title[96];
                snprintf(title, sizeof(title), "Camera %s is not watched", w[i].t.name);
                notify(title, err, NULL);
                continue;
            }
            if (r != 0 || dv_alarm_subscribe(&w[i].s, -1) != 0) {
                drop(&w[i], lm_mono_ms());
                continue;
            }
            wlog("%s: connected", w[i].t.name);
            w[i].packets.len = 0;
            w[i].heard_at = lm_mono_ms();
            w[i].next_alive = lm_mono_ms() + w[i].s.alive_s * 500;
            fcntl(w[i].s.ctl, F_SETFL, O_NONBLOCK);
        }
        bool recording = false, following = false;
        for (int i = 0; i < n; i++) {
            recording |= w[i].rec != NULL || w[i].talk != NULL || w[i].lamp != NULL;
            following |= w[i].follow != NULL;
        }
        /* (twice in a row: while a camera is renamed the two files can disagree for a moment) */
        idle_turns = !anything && !recording ? idle_turns + 1 : 0;
        if (idle_turns >= 2)
            break;
        struct pollfd p[MAX_WATCHED];
        for (int i = 0; i < n; i++)
            p[i] = (struct pollfd){ .fd = w[i].s.ctl, .events = POLLIN };
        if (poll(p, (nfds_t)n, following ? 100 : 500) < 0 && errno != EINTR)    /* (what is seen is told at once) */
            break;
        now = lm_mono_ms();
        for (int i = 0; i < n; i++) {
            if (w[i].s.ctl < 0)
                continue;
            if (p[i].revents) {
                ssize_t k = recv(w[i].s.ctl, buf, sizeof(buf), 0);
                if (k > 0) {
                    w[i].heard_at = now;
                    struct heard h = { .w = &w[i], .want = &want[i], .dir = dir, .ffmpeg = ffmpeg, .sounds = sounds, .conf = conf_path };
                    h.after_ms = after;
                    h.quiet_ms = quiet;
                    if (!dv_packets_feed(&w[i].packets, buf, (size_t)k, on_message, &h)) {
                        drop(&w[i], now);
                        continue;
                    }
                    w[i].backoff = 0;
                } else if (!(k < 0 && (errno == EAGAIN || errno == EINTR))) {
                    drop(&w[i], now);
                    continue;
                }
            }
            if (w[i].s.alive_s && now - w[i].heard_at > w[i].s.alive_s * 2000) {       /* (keep-alives are answered: a pulled plug) */
                drop(&w[i], now);
                continue;
            }
            if (now >= w[i].next_alive) {
                w[i].next_alive = now + w[i].s.alive_s * 500;
                if (dv_keepalive(&w[i].s) < 0)
                    drop(&w[i], now);
            }
        }
    }
    for (int i = 0; i < n; i++)
        if (w[i].rec)
            cctv_job_stop(w[i].rec);
    for (int i = 0; i < n; i++)
        forget(&w[i]);
    wlog("the watcher ends: %s", g_quit ? "it was told to" : "nothing to watch, or the desktop has gone");
    close(lfd);
    return 0;
}
