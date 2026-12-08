/* faceid.c - see faceid.h. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "faceid.h"
#include "nn.h"

#define FIND_WIDE 640                   /* the picture is made at most this wide to look for faces in */
#define SURE 0.8f                       /* a face must be at least this likely */
#define OVERLAP 0.3f                    /* two finds that share more than this are one */
#define CUT 112                         /* the side of the straightened face the second network sees */
#define MAX_FOUND 256

struct faceid {
    struct nn *find, *print;
};

const char *faceid_dir(char *buf, size_t cap)
{
    const char *e = getenv("MELLAGUI_FACE_MODELS"), *data = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
    if (e && *e)
        snprintf(buf, cap, "%s", e);
    else if (data && *data == '/')
        snprintf(buf, cap, "%s/mellagui/models", data);
    else
        snprintf(buf, cap, "%s/.local/share/mellagui/models", home ? home : "");
    return buf;
}

bool faceid_installed(void)
{
    char dir[1024], path[1200];
    faceid_dir(dir, sizeof(dir));
    snprintf(path, sizeof(path), "%s/face_detection_yunet_2023mar.onnx", dir);
    if (access(path, R_OK))
        return false;
    snprintf(path, sizeof(path), "%s/face_recognition_sface_2021dec.onnx", dir);
    return !access(path, R_OK);
}

struct faceid *faceid_open(const char *dir, char *err, size_t cap)
{
    struct faceid *f = calloc(1, sizeof(*f));
    if (!f)
        return NULL;
    char path[1200];
    snprintf(path, sizeof(path), "%s/face_detection_yunet_2023mar.onnx", dir);
    f->find = nn_load(path, err, cap);
    if (f->find) {
        snprintf(path, sizeof(path), "%s/face_recognition_sface_2021dec.onnx", dir);
        f->print = nn_load(path, err, cap);
    }
    if (!f->print) {
        faceid_close(f);
        return NULL;
    }
    return f;
}

void faceid_close(struct faceid *f)
{
    if (!f)
        return;
    nn_free(f->find);
    nn_free(f->print);
    free(f);
}

static float shared(const struct faceid_face *a, const struct faceid_face *b)
{
    float w = fminf(a->x + a->w, b->x + b->w) - fmaxf(a->x, b->x), h = fminf(a->y + a->h, b->y + b->h) - fmaxf(a->y, b->y);
    if (w <= 0 || h <= 0)
        return 0;
    return w * h / (a->w * a->h + b->w * b->h - w * h);
}

static int by_score(const void *a, const void *b)
{
    float d = ((const struct faceid_face *)b)->score - ((const struct faceid_face *)a)->score;
    return d > 0 ? 1 : d < 0 ? -1 : 0;
}

static int by_size(const void *a, const void *b)
{
    const struct faceid_face *p = a, *q = b;
    float d = q->w * q->h - p->w * p->h;
    return d > 0 ? 1 : d < 0 ? -1 : 0;
}

int faceid_find(struct faceid *f, const uint8_t *rgb, int w, int h, struct faceid_face *out, int max)
{
    if (w < 32 || h < 32 || w > 8192 || h > 8192 || max < 1)
        return 0;
    int k = (w + FIND_WIDE - 1) / FIND_WIDE, sw = w / k, sh = h / k, pw = (sw + 31) / 32 * 32, ph = (sh + 31) / 32 * 32;
    float *in = calloc((size_t)pw * (size_t)ph * 3, sizeof(float));
    if (!in)
        return -1;
    for (int y = 0; y < sh; y++)
        for (int x = 0; x < sw; x++) {
            unsigned sum[3] = { 0 };
            for (int j = 0; j < k; j++)
                for (int i = 0; i < k; i++) {
                    const uint8_t *p = rgb + (((size_t)(y * k + j)) * (size_t)w + (size_t)(x * k + i)) * 3;
                    sum[0] += p[0];
                    sum[1] += p[1];
                    sum[2] += p[2];
                }
            for (int c = 0; c < 3; c++)         /* this network wants blue first */
                in[((size_t)c * (size_t)ph + (size_t)y) * (size_t)pw + (size_t)x] = (float)sum[2 - c] / (float)(k * k);
        }
    char err[160];
    bool ran = nn_run(f->find, in, 3, ph, pw, err, sizeof(err));
    free(in);
    if (!ran) {
        fprintf(stderr, "mellagui-cctv: faces: %s\n", err);
        return -1;
    }
    struct faceid_face found[MAX_FOUND];
    int n = 0;
    for (int stride = 8; stride <= 32; stride *= 2) {
        char name[32];
        size_t nc = 0, no = 0, nb = 0, nk = 0;
        snprintf(name, sizeof(name), "cls_%d", stride);
        const float *cls = nn_output(f->find, name, &nc);
        snprintf(name, sizeof(name), "obj_%d", stride);
        const float *obj = nn_output(f->find, name, &no);
        snprintf(name, sizeof(name), "bbox_%d", stride);
        const float *box = nn_output(f->find, name, &nb);
        snprintf(name, sizeof(name), "kps_%d", stride);
        const float *kps = nn_output(f->find, name, &nk);
        int cols = pw / stride, rows = ph / stride;
        size_t cells = (size_t)cols * (size_t)rows;
        if (!cls || !obj || !box || !kps || nc != cells || no != cells || nb != cells * 4 || nk != cells * 10)
            return -1;
        for (size_t i = 0; i < cells && n < MAX_FOUND; i++) {
            float score = sqrtf(fminf(fmaxf(cls[i], 0), 1) * fminf(fmaxf(obj[i], 0), 1));
            if (!(score >= SURE))
                continue;
            float col = (float)(i % (size_t)cols), row = (float)(i / (size_t)cols), s = (float)(stride * k);
            struct faceid_face *a = &found[n++];
            a->score = score;
            a->w = expf(box[i * 4 + 2]) * s;
            a->h = expf(box[i * 4 + 3]) * s;
            a->x = (col + box[i * 4]) * s - a->w / 2;
            a->y = (row + box[i * 4 + 1]) * s - a->h / 2;
            for (int p = 0; p < 5; p++) {
                a->pt[p][0] = (col + kps[i * 10 + 2 * p]) * s;
                a->pt[p][1] = (row + kps[i * 10 + 2 * p + 1]) * s;
            }
        }
    }
    qsort(found, (size_t)n, sizeof(found[0]), by_score);
    int kept = 0;
    for (int i = 0; i < n && kept < max; i++) {
        bool again = false;
        for (int j = 0; j < kept; j++)
            again |= shared(&found[i], &out[j]) > OVERLAP;
        if (!again)
            out[kept++] = found[i];
    }
    qsort(out, (size_t)kept, sizeof(out[0]), by_size);
    return kept;
}

bool faceid_print(struct faceid *f, const uint8_t *rgb, int w, int h, const struct faceid_face *face, float print[FACEID_PRINT])
{
    /* where the five points are to be in the straightened face */
    static const float PLACE[5][2] = { { 38.2946f, 51.6963f }, { 73.5318f, 51.5014f }, { 56.0252f, 71.7366f }, { 41.5493f, 92.3655f },
                                       { 70.7299f, 92.2041f } };
    float mx = 0, my = 0, px = 0, py = 0;
    for (int i = 0; i < 5; i++) {
        mx += face->pt[i][0] / 5;
        my += face->pt[i][1] / 5;
        px += PLACE[i][0] / 5;
        py += PLACE[i][1] / 5;
    }
    float a = 0, b = 0, norm = 0;       /* the turn, size and shift that bring the face's points closest to those places */
    for (int i = 0; i < 5; i++) {
        float x = face->pt[i][0] - mx, y = face->pt[i][1] - my, u = PLACE[i][0] - px, v = PLACE[i][1] - py;
        a += x * u + y * v;
        b += x * v - y * u;
        norm += x * x + y * y;
    }
    if (norm < 1)
        return false;
    a /= norm;
    b /= norm;
    float det = a * a + b * b;
    if (det < 1e-8f)
        return false;
    float *in = malloc(sizeof(float) * 3 * CUT * CUT);
    if (!in)
        return false;
    int fine = (int)(1.0f / sqrtf(det));        /* a big face: several points of it go into one */
    fine = fine < 1 ? 1 : fine > 4 ? 4 : fine;
    for (int v = 0; v < CUT; v++)
        for (int u = 0; u < CUT; u++) {
            float sum[3] = { 0 };
            for (int j = 0; j < fine; j++)
                for (int i = 0; i < fine; i++) {
                    float du = (float)u + ((float)i + 0.5f) / (float)fine - 0.5f - px, dv = (float)v + ((float)j + 0.5f) / (float)fine - 0.5f - py;
                    float x = (a * du + b * dv) / det + mx, y = (-b * du + a * dv) / det + my;
                    x = fminf(fmaxf(x, 0), (float)(w - 1));
                    y = fminf(fmaxf(y, 0), (float)(h - 1));
                    int x0 = (int)x, y0 = (int)y, x1 = x0 + 1 < w ? x0 + 1 : x0, y1 = y0 + 1 < h ? y0 + 1 : y0;
                    float fx = x - (float)x0, fy = y - (float)y0;
                    const uint8_t *p00 = rgb + ((size_t)y0 * (size_t)w + (size_t)x0) * 3, *p10 = rgb + ((size_t)y0 * (size_t)w + (size_t)x1) * 3;
                    const uint8_t *p01 = rgb + ((size_t)y1 * (size_t)w + (size_t)x0) * 3, *p11 = rgb + ((size_t)y1 * (size_t)w + (size_t)x1) * 3;
                    for (int c = 0; c < 3; c++)
                        sum[c] += (1 - fy) * ((1 - fx) * (float)p00[c] + fx * (float)p10[c]) + fy * ((1 - fx) * (float)p01[c] + fx * (float)p11[c]);
                }
            for (int c = 0; c < 3; c++)
                in[(c * CUT + v) * CUT + u] = sum[c] / (float)(fine * fine);
        }
    char err[160];
    bool ran = nn_run(f->print, in, 3, CUT, CUT, err, sizeof(err));
    free(in);
    size_t n = 0;
    const float *o = ran ? nn_output(f->print, "fc1", &n) : NULL;
    if (!o || n != FACEID_PRINT) {
        fprintf(stderr, "mellagui-cctv: faces: %s\n", ran ? "the network gave no description" : err);
        return false;
    }
    double len = 0;
    for (int i = 0; i < FACEID_PRINT; i++)
        len += (double)o[i] * (double)o[i];
    if (!(len > 0))
        return false;
    for (int i = 0; i < FACEID_PRINT; i++)
        print[i] = (float)((double)o[i] / sqrt(len));
    return true;
}

float faceid_alike(const float a[FACEID_PRINT], const float b[FACEID_PRINT])
{
    float s = 0;
    for (int i = 0; i < FACEID_PRINT; i++)
        s += a[i] * b[i];
    return s;
}

/* ---- --face-test ----------------------------------------------------------------------------------------------------------- */

static double ms_now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1000 + (double)t.tv_nsec / 1e6;
}

struct faceid_pictures {
    FILE *f;
    pid_t pid;
};

static bool is_picture(const char *file)
{
    const char *dot = strrchr(file, '.');
    return dot && (!strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg") || !strcasecmp(dot, ".png") || !strcasecmp(dot, ".ppm"));
}

/* ffmpeg gives them as PPM, one after the other. */
struct faceid_pictures *faceid_pictures_open(const char *file, const char *ffmpeg)
{
    struct faceid_pictures *r = calloc(1, sizeof(*r));
    int p[2];
    if (!r || !ffmpeg || pipe(p) < 0) {
        free(r);
        return NULL;
    }
    char path[4200];                    /* (a name that begins with - or has a : is still a file) */
    snprintf(path, sizeof(path), "file:%s", file);
    r->pid = fork();
    if (r->pid == 0) {
        dup2(p[1], 1);
        close(p[0]);
        close(p[1]);
        execlp(ffmpeg, ffmpeg, "-nostdin", "-v", "error", "-i", path, "-an", "-sn", "-vf",
               is_picture(file) ? "scale='min(1296,iw)':-2" : "fps=2,scale='min(1296,iw)':-2", "-c:v", "ppm", "-f", "image2pipe", "-", (char *)NULL);
        _exit(127);
    }
    close(p[1]);
    r->f = r->pid > 0 ? fdopen(p[0], "rb") : NULL;
    if (!r->f) {
        close(p[0]);
        faceid_pictures_close(r);
        return NULL;
    }
    return r;
}

uint8_t *faceid_pictures_next(struct faceid_pictures *p, int *w, int *h)
{
    int max = 0;
    if (!p || fscanf(p->f, "P6 %d %d %d", w, h, &max) != 3 || fgetc(p->f) == EOF || max != 255 || *w < 1 || *h < 1 || *w > 8192 || *h > 8192)
        return NULL;
    size_t n = (size_t)*w * (size_t)*h * 3;
    uint8_t *px = malloc(n);
    if (px && fread(px, 1, n, p->f) != n) {
        free(px);
        px = NULL;
    }
    return px;
}

void faceid_pictures_close(struct faceid_pictures *p)
{
    if (!p)
        return;
    if (p->f)
        fclose(p->f);
    if (p->pid > 0)
        waitpid(p->pid, NULL, 0);
    free(p);
}

int faceid_test(const char *file, const char *like, const char *ffmpeg)
{
    char dir[1024], err[1300];
    double t0 = ms_now();
    struct faceid *f = faceid_open(faceid_dir(dir, sizeof(dir)), err, sizeof(err));
    if (!f) {
        fprintf(stderr, "mellagui-cctv: %s\n", err);
        return 1;
    }
    printf("models read in %.0f ms\n", ms_now() - t0);
    float known[FACEID_PRINT], print[FACEID_PRINT];
    struct faceid_face face[8];
    bool have = false;
    int w, h;
    if (like) {
        struct faceid_pictures *p = faceid_pictures_open(like, ffmpeg);
        uint8_t *px = faceid_pictures_next(p, &w, &h);
        have = px && faceid_find(f, px, w, h, face, 8) > 0 && faceid_print(f, px, w, h, &face[0], known);
        free(px);
        faceid_pictures_close(p);
        if (!have) {
            fprintf(stderr, "mellagui-cctv: no face in %s\n", like);
            faceid_close(f);
            return 1;
        }
    }
    bool video = !is_picture(file);
    struct faceid_pictures *p = faceid_pictures_open(file, ffmpeg);
    uint8_t *px;
    int k = 0;
    double find_ms = 0, print_ms = 0;
    int finds = 0, prints = 0;
    while ((px = faceid_pictures_next(p, &w, &h))) {
        double a = ms_now();
        int n = faceid_find(f, px, w, h, face, 8);
        double b = ms_now();
        find_ms += b - a;
        finds++;
        for (int i = 0; i < n; i++) {
            printf("%.1f face %.0f %.0f %.0f %.0f score %.2f", video ? k * 0.5 : 0.0, face[i].x, face[i].y, face[i].w, face[i].h, face[i].score);
            double c = ms_now();
            if (faceid_print(f, px, w, h, &face[i], print)) {
                print_ms += ms_now() - c;
                prints++;
                if (have)
                    printf(" alike %.3f", faceid_alike(known, print));
            }
            printf("\n");
        }
        free(px);
        k++;
    }
    faceid_pictures_close(p);
    faceid_close(f);
    printf("pictures %d, finding %.0f ms each; faces described %d, %.0f ms each\n", k, finds ? find_ms / finds : 0, prints, prints ? print_ms / prints : 0);
    return k ? 0 : 1;
}
