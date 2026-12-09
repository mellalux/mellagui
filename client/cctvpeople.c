/* cctvpeople.c - see cctvpeople.h. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "cctvpeople.h"

#define LEARN_MOST 6                    /* pictures taken from one file */
#define LEARN_SEEN 600                  /* faces of one file looked at */

const char *cctv_people_dir(char *buf, size_t cap, const char *conf)
{
    const char *e = getenv("MELLAGUI_CCTV_PEOPLE"), *slash = strrchr(conf, '/');
    if (e && *e)
        snprintf(buf, cap, "%s", e);
    else
        snprintf(buf, cap, "%.*scctv-people", slash ? (int)(slash - conf + 1) : 0, conf);
    return buf;
}

bool cctv_person_name_ok(const char *name)
{
    size_t n = strlen(name);
    if (!n || n >= CCTV_PERSON_NAME || name[0] == '.' || name[0] == ' ' || name[n - 1] == ' ')
        return false;
    for (const char *p = name; *p; p++)
        if (*p == '/' || (unsigned char)*p < 32 || *p == 127)
            return false;
    return true;
}

static bool picture_name(const char *name)
{
    const char *dot = strrchr(name, '.');
    return name[0] != '.' && dot && (!strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg") || !strcasecmp(dot, ".png"));
}

static int by_name(const void *a, const void *b)
{
    return strcmp(a, b);
}

static int list_dir(const char *dir, bool folders, char (*out)[256], int max)
{
    DIR *d = opendir(dir);
    if (!d)
        return 0;
    int n = 0;
    struct dirent *e;
    while (n < max && (e = readdir(d))) {
        if (strlen(e->d_name) >= 256 || (folders ? !cctv_person_name_ok(e->d_name) : !picture_name(e->d_name)))
            continue;
        char path[PATH_MAX];
        struct stat st;
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        if (stat(path, &st) < 0 || (folders ? !S_ISDIR(st.st_mode) : !S_ISREG(st.st_mode)))
            continue;
        strcpy(out[n++], e->d_name);
    }
    closedir(d);
    qsort(out, (size_t)n, 256, by_name);
    return n;
}

int cctv_people_names(const char *dir, char (*name)[CCTV_PERSON_NAME], int *pictures, int max)
{
    char (*names)[256] = malloc(256 * CCTV_PEOPLE_MAX), (*pics)[256] = malloc(256 * CCTV_PERSON_PICTURES);
    int n = 0;
    if (names && pics) {
        int all = list_dir(dir, true, names, CCTV_PEOPLE_MAX);
        for (int i = 0; i < all && n < max; i++) {
            char sub[PATH_MAX];
            snprintf(sub, sizeof(sub), "%s/%s", dir, names[i]);
            snprintf(name[n], CCTV_PERSON_NAME, "%.*s", CCTV_PERSON_NAME - 1, names[i]);
            pictures[n++] = list_dir(sub, false, pics, CCTV_PERSON_PICTURES);
        }
    }
    free(names);
    free(pics);
    return n;
}

void cctv_person_sound(const char *dir, const char *name, char *out, size_t cap)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s/sound", dir, name);
    out[0] = 0;
    FILE *f = fopen(path, "re");
    if (!f)
        return;
    if (fgets(out, (int)cap, f))
        out[strcspn(out, "\n")] = 0;
    fclose(f);
}

bool cctv_person_set_sound(const char *dir, const char *name, const char *sound)
{
    char path[PATH_MAX], tmp[PATH_MAX + 8];
    snprintf(path, sizeof(path), "%s/%s/sound", dir, name);
    if (!sound[0])
        return !unlink(path) || errno == ENOENT;
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    unlink(tmp);                                            /* (a leftover of a crash, or a planted link: never written through) */
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        return false;
    bool ok = dprintf(fd, "%s\n", sound) > 0;
    ok = !close(fd) && ok && !rename(tmp, path);
    if (!ok)
        unlink(tmp);
    return ok;
}

/* What was already worked out of the pictures: DIR/.prints, a header and a record a picture. A picture is looked at anew when its time or size change. */
struct kept {
    char key[CCTV_PERSON_NAME + 260];
    int64_t mtime, size;
    int32_t face;
    float print[FACEID_PRINT];
};

#define KEPT_MAGIC "MGPRINT1"
#define KEPT_MAX (CCTV_PEOPLE_MAX * CCTV_PERSON_PICTURES)

static int kept_load(const char *dir, struct kept *k)
{
    char path[PATH_MAX], magic[8];
    snprintf(path, sizeof(path), "%s/.prints", dir);
    FILE *f = fopen(path, "re");
    int n = 0;
    if (f && fread(magic, 1, 8, f) == 8 && !memcmp(magic, KEPT_MAGIC, 8))
        while (n < KEPT_MAX && fread(&k[n], sizeof(k[n]), 1, f) == 1) {
            k[n].key[sizeof(k[n].key) - 1] = 0;
            n++;
        }
    if (f)
        fclose(f);
    return n;
}

static void kept_save(const char *dir, const struct kept *k, int n)
{
    char path[PATH_MAX], tmp[PATH_MAX + 16];
    snprintf(path, sizeof(path), "%s/.prints", dir);
    snprintf(tmp, sizeof(tmp), "%s.%d", path, (int)getpid());
    unlink(tmp);                                            /* (a leftover of a crash, or a planted link: never written through) */
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    FILE *f = fd >= 0 ? fdopen(fd, "w") : NULL;
    if (!f) {
        if (fd >= 0)
            close(fd);
        return;
    }
    bool ok = fwrite(KEPT_MAGIC, 1, 8, f) == 8 && (!n || fwrite(k, sizeof(*k), (size_t)n, f) == (size_t)n);
    if (fclose(f) || !ok || rename(tmp, path))
        unlink(tmp);
}

struct cctv_people *cctv_people_load(struct faceid *f, const char *dir, const char *ffmpeg)
{
    struct cctv_people *p = calloc(1, sizeof(*p));
    char (*names)[256] = malloc(256 * CCTV_PEOPLE_MAX), (*pics)[256] = malloc(256 * CCTV_PERSON_PICTURES);
    struct kept *was = malloc(sizeof(*was) * KEPT_MAX), *is = malloc(sizeof(*is) * KEPT_MAX);
    if (!p || !names || !pics || !was || !is) {
        free(p);
        p = NULL;
        goto out;
    }
    int had = kept_load(dir, was), have = 0, worked = 0;
    int n = list_dir(dir, true, names, CCTV_PEOPLE_MAX);
    for (int i = 0; i < n; i++) {
        char sub[PATH_MAX];
        snprintf(sub, sizeof(sub), "%s/%s", dir, names[i]);
        snprintf(p->who[p->n].name, sizeof(p->who[0].name), "%.*s", CCTV_PERSON_NAME - 1, names[i]);
        p->who[p->n].pictures = 0;
        int m = list_dir(sub, false, pics, CCTV_PERSON_PICTURES);
        for (int k = 0; k < m && have < KEPT_MAX; k++) {
            char path[PATH_MAX + 260];
            snprintf(path, sizeof(path), "%s/%s", sub, pics[k]);
            struct stat st;
            if (stat(path, &st))
                continue;
            struct kept *r = &is[have];
            memset(r, 0, sizeof(*r));
            snprintf(r->key, sizeof(r->key), "%s/%s", p->who[p->n].name, pics[k]);
            r->mtime = (int64_t)st.st_mtim.tv_sec * 1000000000 + st.st_mtim.tv_nsec;
            r->size = st.st_size;
            int old = 0;
            while (old < had && (strcmp(was[old].key, r->key) || was[old].mtime != r->mtime || was[old].size != r->size))
                old++;
            if (old < had) {
                *r = was[old];
            } else {
                struct faceid_pictures *in = faceid_pictures_open(path, ffmpeg);
                int w, h;
                uint8_t *px = faceid_pictures_next(in, &w, &h);
                struct faceid_face face;
                r->face = px && faceid_find(f, px, w, h, &face, 1) == 1 && faceid_print(f, px, w, h, &face, r->print);
                free(px);
                faceid_pictures_close(in);
                worked++;
            }
            have++;
            if (r->face)
                memcpy(p->who[p->n].print[p->who[p->n].pictures++], r->print, sizeof(r->print));
        }
        if (p->who[p->n].pictures)
            p->n++;
    }
    if (worked || have != had)
        kept_save(dir, is, have);
out:
    free(names);
    free(pics);
    free(was);
    free(is);
    return p;
}

int cctv_people_who(const struct cctv_people *p, const float print[FACEID_PRINT])
{
    float best = -2, second = -2;
    int who = -1;
    for (int i = 0; i < p->n; i++) {
        float mine = -2;
        for (int k = 0; k < p->who[i].pictures; k++) {
            float s = faceid_alike(print, p->who[i].print[k]);
            mine = s > mine ? s : mine;
        }
        if (mine > best) {
            second = best;
            best = mine;
            who = i;
        } else if (mine > second)
            second = mine;
    }
    return who >= 0 && best >= CCTV_NAMED && best - second >= CCTV_AHEAD ? who : -1;
}

void cctv_tally_add(struct cctv_tally *t, const struct cctv_people *p, const float print[FACEID_PRINT])
{
    int who = cctv_people_who(p, print);
    t->faces++;
    if (who >= 0)
        t->votes[who]++;
}

/* The one with the most faces: enough of them, and at least twice as many as anybody else (two people together are not mixed up). */
int cctv_tally_who(const struct cctv_tally *t, const struct cctv_people *p)
{
    int who = -1, most = 0, next = 0;
    for (int i = 0; i < p->n; i++) {
        if (t->votes[i] > most) {
            next = most;
            most = t->votes[i];
            who = i;
        } else if (t->votes[i] > next)
            next = t->votes[i];
    }
    return most >= CCTV_VOTES && most >= 2 * next ? who : -1;
}

/* ---- learning -------------------------------------------------------------------------------------------------------------- */

struct seen {
    float worth, print[FACEID_PRINT];
    int w, h;
    uint8_t *cut;                       /* the face with room around it */
    bool taken;
};

static uint8_t *cut_out(const uint8_t *px, int w, int h, const struct faceid_face *f, int *cw, int *ch)
{
    float side = 2 * (f->w > f->h ? f->w : f->h);
    int x0 = (int)(f->x + f->w / 2 - side / 2), y0 = (int)(f->y + f->h / 2 - side / 2), x1 = x0 + (int)side, y1 = y0 + (int)side;
    x0 = x0 < 0 ? 0 : x0;
    y0 = y0 < 0 ? 0 : y0;
    x1 = x1 > w ? w : x1;
    y1 = y1 > h ? h : y1;
    *cw = (x1 - x0) & ~1;
    *ch = (y1 - y0) & ~1;
    if (*cw < 32 || *ch < 32)
        return NULL;
    uint8_t *out = malloc((size_t)*cw * (size_t)*ch * 3);
    if (out)
        for (int y = 0; y < *ch; y++)
            memcpy(out + (size_t)y * (size_t)*cw * 3, px + ((size_t)(y0 + y) * (size_t)w + (size_t)x0) * 3, (size_t)*cw * 3);
    return out;
}

/* A new file only the user can read. */
static bool save_jpeg(const char *path, const uint8_t *rgb, int w, int h, const char *ffmpeg)
{
    int out = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    int p[2];
    if (out < 0)
        return false;
    if (pipe(p) < 0) {
        close(out);
        unlink(path);
        return false;
    }
    pid_t pid = fork();
    if (pid == 0) {
        dup2(p[0], 0);
        dup2(out, 1);
        close(p[0]);
        close(p[1]);
        char size[40];
        snprintf(size, sizeof(size), "%dx%d", w, h);
        execlp(ffmpeg, ffmpeg, "-v", "error", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", size, "-i", "pipe:0", "-vf", "scale='min(320,iw)':-2",
               "-frames:v", "1", "-q:v", "2", "-c:v", "mjpeg", "-f", "image2pipe", "pipe:1", (char *)NULL);
        _exit(127);
    }
    close(p[0]);
    close(out);
    size_t n = (size_t)w * (size_t)h * 3, at = 0;
    while (pid > 0 && at < n) {
        ssize_t r = write(p[1], rgb + at, n - at);
        if (r <= 0)
            break;
        at += (size_t)r;
    }
    close(p[1]);
    int status = -1;
    bool ok = pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status) && at == n;
    if (!ok)
        unlink(path);
    return ok;
}

static struct faceid *open_models(void)
{
    char dir[1024], err[1300];
    struct faceid *f = faceid_open(faceid_dir(dir, sizeof(dir)), err, sizeof(err));
    if (!f)
        fprintf(stderr, "mellagui-cctv: %s\n", err);
    return f;
}

/* The faces of one file; of them the best and then those most unlike what is taken already, so that the pictures differ. */
static int learn_file(struct faceid *f, const char *to, const char *name, const char *file, const char *ffmpeg, int *number)
{
    struct seen *s = calloc(LEARN_SEEN, sizeof(*s));
    if (!s)
        return 0;
    struct faceid_pictures *in = faceid_pictures_open(file, ffmpeg);
    uint8_t *px;
    int w, h, n = 0, several = 0;
    while (n < LEARN_SEEN && (px = faceid_pictures_next(in, &w, &h))) {
        struct faceid_face face[2];
        int found = faceid_find(f, px, w, h, face, 2);
        several += found > 1;
        if (found > 0 && face[0].score >= 0.85f && faceid_print(f, px, w, h, &face[0], s[n].print)) {
            s[n].worth = face[0].w * face[0].score * face[0].score;
            s[n].cut = cut_out(px, w, h, &face[0], &s[n].w, &s[n].h);
            n += s[n].cut != NULL;
        }
        free(px);
    }
    faceid_pictures_close(in);
    if (several)
        printf("%s: more than one face in %d pictures - only the biggest was taken; look at what was saved\n", file, several);
    int saved = 0;
    float taken[LEARN_MOST][FACEID_PRINT];
    while (saved < LEARN_MOST) {
        int best = -1;
        float least = 2;
        for (int i = 0; i < n; i++) {
            if (s[i].taken)
                continue;
            float near = -2;
            for (int k = 0; k < saved; k++) {
                float a = faceid_alike(s[i].print, taken[k]);
                near = a > near ? a : near;
            }
            if (saved && (near > 0.9f || near < 0.25f))         /* the same picture again, or too odd to trust */
                continue;
            if (best < 0 || (saved ? near < least : s[i].worth > s[best].worth)) {
                best = i;
                least = near;
            }
        }
        if (best < 0)
            break;
        s[best].taken = true;
        char path[PATH_MAX + 128], stamp[32];
        time_t now = time(NULL);
        struct tm tm;
        strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", localtime_r(&now, &tm));
        snprintf(path, sizeof(path), "%s/%s-%s-%02d.jpg", to, name, stamp, ++*number);
        if (!save_jpeg(path, s[best].cut, s[best].w, s[best].h, ffmpeg)) {
            fprintf(stderr, "mellagui-cctv: cannot write %s: %s\n", path, strerror(errno));
            break;
        }
        memcpy(taken[saved++], s[best].print, sizeof(taken[0]));
        printf("%s\n", path);
    }
    for (int i = 0; i < n; i++)
        free(s[i].cut);
    free(s);
    if (!saved)
        printf("%s: no face clear enough\n", file);
    return saved;
}

int cctv_people_learn(const char *dir, const char *name, int nfile, char **file, const char *ffmpeg)
{
    if (!cctv_person_name_ok(name)) {
        fprintf(stderr, "mellagui-cctv: not a name a folder can have: %s\n", name);
        return 2;
    }
    struct faceid *f = open_models();
    if (!f)
        return 1;
    signal(SIGPIPE, SIG_IGN);
    char to[PATH_MAX];
    snprintf(to, sizeof(to), "%s/%s", dir, name);
    int saved = 0, number = 0;
    if ((mkdir(dir, 0700) < 0 && errno != EEXIST) || (mkdir(to, 0700) < 0 && errno != EEXIST))
        fprintf(stderr, "mellagui-cctv: cannot make %s: %s\n", to, strerror(errno));
    else
        for (int i = 0; i < nfile; i++)
            saved += learn_file(f, to, name, file[i], ffmpeg, &number);
    if (saved)
        free(cctv_people_load(f, dir, ffmpeg));     /* (kept at once: the next arrival does not wait for it) */
    faceid_close(f);
    return saved ? 0 : 1;
}

int cctv_people_tell(const char *dir, const char *file, const char *ffmpeg)
{
    struct faceid *f = open_models();
    struct cctv_people *p = f ? cctv_people_load(f, dir, ffmpeg) : NULL;
    if (!p) {
        faceid_close(f);
        return 1;
    }
    struct faceid_pictures *in = faceid_pictures_open(file, ffmpeg);
    struct cctv_tally t = { 0 };
    uint8_t *px;
    int w, h, k = 0, told = -1;
    while ((px = faceid_pictures_next(in, &w, &h))) {
        struct faceid_face face[4];
        int n = faceid_find(f, px, w, h, face, 4);
        for (int i = 0; i < n; i++) {
            float print[FACEID_PRINT];
            if (faceid_print(f, px, w, h, &face[i], print))
                cctv_tally_add(&t, p, print);
        }
        free(px);
        int who = cctv_tally_who(&t, p);
        if (who >= 0 && who != told) {
            printf("%.1f %s\n", k * 0.5, p->who[who].name);
            told = who;
        }
        k++;
    }
    faceid_pictures_close(in);
    int who = cctv_tally_who(&t, p);
    printf("%s: %d faces", who >= 0 ? p->who[who].name : t.faces ? "unknown" : "no face", t.faces);
    for (int i = 0; i < p->n; i++)
        printf(", %d %s", t.votes[i], p->who[i].name);
    printf("\n");
    free(p);
    faceid_close(f);
    return 0;
}

int cctv_people_print(const char *dir, const char *ffmpeg)
{
    struct faceid *f = open_models();
    struct cctv_people *p = f ? cctv_people_load(f, dir, ffmpeg) : NULL;
    if (p)
        for (int i = 0; i < p->n; i++)
            printf("%s: %d pictures\n", p->who[i].name, p->who[i].pictures);
    int ret = p ? 0 : 1;
    free(p);
    faceid_close(f);
    return ret;
}
