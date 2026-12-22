/* sf2.c - see sf2.h. */
#include "sf2.h"

#include <fcntl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

enum { G_START = 0, G_END = 1, G_LOOPSTART = 2, G_LOOPEND = 3, G_START_C = 4, G_FC = 8, G_END_C = 12, G_PAN = 17, G_DELAY = 33, G_ATTACK = 34,
       G_HOLD = 35, G_DECAY = 36, G_SUSTAIN = 37, G_RELEASE = 38, G_INSTRUMENT = 41, G_KEYS = 43, G_VELS = 44, G_LOOPSTART_C = 45, G_ATT = 48,
       G_LOOPEND_C = 50, G_COARSE = 51, G_FINE = 52, G_SAMPLE = 53, G_MODES = 54, G_SCALE = 56, G_ROOT = 58, G_COUNT = 61 };

struct chunk { const uint8_t *p; size_t n; };

struct sf2 {
    struct chunk smpl, phdr, pbag, pgen, inst, ibag, igen, shdr;
    void *map;
    size_t map_len;
};

static uint32_t le16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return le16(p) | le16(p + 2) << 16; }

/* the chunks of a list; the LISTs inside are entered (one level is all a SoundFont has) */
static void walk(struct sf2 *f, const uint8_t *p, size_t n, int depth)
{
    static const char *const ids[8] = { "smpl", "phdr", "pbag", "pgen", "inst", "ibag", "igen", "shdr" };
    struct chunk *at[8] = { &f->smpl, &f->phdr, &f->pbag, &f->pgen, &f->inst, &f->ibag, &f->igen, &f->shdr };
    while (n >= 8) {
        size_t size = le32(p + 4), take = size > n - 8 ? n - 8 : size;
        if (!memcmp(p, "LIST", 4) && take >= 4 && depth == 0)
            walk(f, p + 12, take - 4, 1);
        else
            for (int i = 0; i < 8; i++)
                if (!memcmp(p, ids[i], 4))
                    *at[i] = (struct chunk){ p + 8, take };
        size_t step = 8 + take + (take & 1);
        if (step >= n)
            break;
        p += step;
        n -= step;
    }
}

struct sf2 *sf2_parse(const void *mem, size_t len)
{
    const uint8_t *p = mem;
    if (len < 12 || memcmp(p, "RIFF", 4) || memcmp(p + 8, "sfbk", 4))
        return NULL;
    struct sf2 *f = calloc(1, sizeof(*f));
    if (!f)
        return NULL;
    size_t n = le32(p + 4);
    walk(f, p + 12, n >= 4 && n - 4 < len - 12 ? n - 4 : len - 12, 0);
    /* every table ends with a record that only closes the one before it */
    if (f->smpl.n < 4 || ((uintptr_t)f->smpl.p & 1) || f->phdr.n < 2 * 38 || f->pbag.n < 8 || f->pgen.n < 4 || f->inst.n < 2 * 22 || f->ibag.n < 8 ||
        f->igen.n < 4 || f->shdr.n < 2 * 46) {
        free(f);
        return NULL;
    }
    return f;
}

struct sf2 *sf2_open(const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return NULL;
    struct stat st;
    void *m = MAP_FAILED;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 12 && st.st_size < (off_t)1 << 31)
        m = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (m == MAP_FAILED)
        return NULL;
    struct sf2 *f = sf2_parse(m, (size_t)st.st_size);
    if (!f) {
        munmap(m, (size_t)st.st_size);
        return NULL;
    }
    f->map = m;
    f->map_len = (size_t)st.st_size;
    madvise(m, f->map_len, MADV_WILLNEED);          /* read it now rather than under the first key */
    return f;
}

void sf2_close(struct sf2 *f)
{
    if (!f)
        return;
    if (f->map)
        munmap(f->map, f->map_len);
    free(f);
}

static int id_bank(int id) { int slot = id >> 7; return slot == 0 ? 0 : slot == 1 ? 128 : slot - 1; }       /* (slot 129 would be bank 128 again, which is slot 1) */

static int preset_index(const struct sf2 *f, int id)
{
    int n = (int)(f->phdr.n / 38) - 1;
    for (int i = 0; i < n && id >= 0; i++) {
        const uint8_t *h = f->phdr.p + 38 * i;
        if ((int)le16(h + 20) == (id & 127) && (int)le16(h + 22) == id_bank(id))
            return i;
    }
    return -1;
}

int sf2_preset_ids(const struct sf2 *f, int *ids, int max)
{
    int got = 0, n = f ? (int)(f->phdr.n / 38) - 1 : 0;
    for (int i = 0; i < n && got < max; i++) {
        const uint8_t *h = f->phdr.p + 38 * i;
        int prog = (int)le16(h + 20), bank = (int)le16(h + 22);
        if (prog < 128 && bank <= 509)
            ids[got++] = bank == 0 ? prog : bank == 128 ? 128 + prog : (bank + 1) * 128 + prog;
    }
    for (int i = 1; i < got; i++) {                             /* by id (a few hundred at most) */
        int v = ids[i], j = i;
        for (; j > 0 && ids[j - 1] > v; j--)
            ids[j] = ids[j - 1];
        ids[j] = v;
    }
    return got;
}

const char *sf2_preset_name(const struct sf2 *f, int program)
{
    static __thread char name[21];
    int i = f ? preset_index(f, program) : -1;
    if (i < 0)
        return NULL;
    memcpy(name, f->phdr.p + 38 * i, 20);
    name[20] = 0;
    return name;
}

/* The generators of zone `bag` over `g`; false when the zone does not take this key and velocity. *last = the terminal generator was there. */
static bool zone(const struct chunk *bags, const struct chunk *gens, size_t bag, int note, int vel, int terminal, int *g, bool *set, bool *last)
{
    *last = false;
    if ((bag + 2) * 4 > bags->n)
        return false;
    size_t from = le16(bags->p + 4 * bag), to = le16(bags->p + 4 * bag + 4);
    for (size_t i = from; i < to && (i + 1) * 4 <= gens->n; i++) {
        const uint8_t *r = gens->p + 4 * i;
        unsigned op = le16(r);
        if (op == G_KEYS && (note < r[2] || note > r[3]))
            return false;
        if (op == G_VELS && (vel < r[2] || vel > r[3]))
            return false;
        if (op < G_COUNT) {
            g[op] = (int16_t)le16(r + 2);
            set[op] = true;
            *last = (int)op == terminal;
        }
    }
    return true;
}

static float seconds(int timecents)
{
    return timecents <= -12000 ? 0.001f : (float)pow(2.0, (timecents > 8000 ? 8000 : timecents) / 1200.0);
}

static bool region(const struct sf2 *f, const int *g, struct sf2_region *o)
{
    size_t id = (uint16_t)g[G_SAMPLE], total = f->smpl.n / 2;
    if (id + 1 >= f->shdr.n / 46)
        return false;
    const uint8_t *h = f->shdr.p + 46 * id;
    if (le16(h + 44) & 0x8000)                      /* a sample in the sound card's own memory */
        return false;
    int64_t start = (int64_t)le32(h + 20) + g[G_START] + 32768ll * g[G_START_C], end = (int64_t)le32(h + 24) + g[G_END] + 32768ll * g[G_END_C];
    int64_t ls = (int64_t)le32(h + 28) + g[G_LOOPSTART] + 32768ll * g[G_LOOPSTART_C], le = (int64_t)le32(h + 32) + g[G_LOOPEND] + 32768ll * g[G_LOOPEND_C];
    uint32_t rate = le32(h + 36);
    if (start < 0 || end > (int64_t)total || end - start < 8 || rate < 400 || rate > 200000)
        return false;
    o->data = (const int16_t *)(const void *)f->smpl.p + start;
    o->length = (uint32_t)(end - start);
    o->loop = g[G_MODES] & 3;
    if (o->loop == 2 || ls < start || le > end || le - ls < 8)
        o->loop = 0;
    o->loop_start = o->loop ? (uint32_t)(ls - start) : 0;
    o->loop_end = o->loop ? (uint32_t)(le - start) : 0;
    return true;
}

int sf2_regions(const struct sf2 *f, int program, int note, int velocity, struct sf2_region *out, int max)
{
    int pi = f ? preset_index(f, program) : -1, got = 0;
    if (pi < 0 || note < 0 || note > 127)
        return 0;
    size_t pfrom = le16(f->phdr.p + 38 * pi + 24), pto = le16(f->phdr.p + 38 * (pi + 1) + 24);
    int pglob[G_COUNT] = { 0 };
    bool pglob_set[G_COUNT] = { false };
    for (size_t pz = pfrom; pz < pto && got < max; pz++) {
        int pg[G_COUNT];
        bool ps[G_COUNT], last;
        memcpy(pg, pglob, sizeof(pg));
        memcpy(ps, pglob_set, sizeof(ps));
        if (!zone(&f->pbag, &f->pgen, pz, note, velocity, G_INSTRUMENT, pg, ps, &last))
            continue;
        if (!last) {                                /* the first zone without an instrument speaks for all */
            if (pz == pfrom) {
                memcpy(pglob, pg, sizeof(pg));
                memcpy(pglob_set, ps, sizeof(ps));
            }
            continue;
        }
        size_t ii = (uint16_t)pg[G_INSTRUMENT];
        if ((ii + 2) * 22 > f->inst.n)
            continue;
        size_t ifrom = le16(f->inst.p + 22 * ii + 20), ito = le16(f->inst.p + 22 * (ii + 1) + 20);
        int iglob[G_COUNT] = { 0 };
        iglob[G_FC] = 13500;
        iglob[G_DELAY] = iglob[G_ATTACK] = iglob[G_HOLD] = iglob[G_DECAY] = iglob[G_RELEASE] = -12000;
        iglob[G_SCALE] = 100;
        iglob[G_ROOT] = -1;
        bool iglob_set[G_COUNT] = { false };
        for (size_t iz = ifrom; iz < ito && got < max; iz++) {
            int g[G_COUNT];
            bool s[G_COUNT];
            memcpy(g, iglob, sizeof(g));
            memcpy(s, iglob_set, sizeof(s));
            if (!zone(&f->ibag, &f->igen, iz, note, velocity, G_SAMPLE, g, s, &last))
                continue;
            if (!last) {
                if (iz == ifrom) {
                    memcpy(iglob, g, sizeof(g));
                    memcpy(iglob_set, s, sizeof(s));
                }
                continue;
            }
            /* the preset's numbers are added to the instrument's */
            static const int added[] = { G_FC, G_PAN, G_DELAY, G_ATTACK, G_HOLD, G_DECAY, G_SUSTAIN, G_RELEASE, G_ATT, G_COARSE, G_FINE };
            for (size_t k = 0; k < sizeof(added) / sizeof(added[0]); k++)
                if (ps[added[k]])
                    g[added[k]] += pg[added[k]];
            struct sf2_region *o = &out[got];
            if (!region(f, g, o))
                continue;
            const uint8_t *h = f->shdr.p + 46 * (size_t)(uint16_t)g[G_SAMPLE];
            int root = g[G_ROOT] >= 0 && g[G_ROOT] <= 127 ? g[G_ROOT] : h[40] <= 127 ? h[40] : 60;
            double cents = (note - root) * (double)g[G_SCALE] + 100.0 * g[G_COARSE] + g[G_FINE] + (int8_t)h[41];
            o->step = le32(h + 36) * pow(2.0, cents / 1200.0);
            int att = g[G_ATT] < 0 ? 0 : g[G_ATT] > 1440 ? 1440 : g[G_ATT];
            o->gain = (float)pow(10.0, -att * 0.4 / 200.0);    /* (the factor the fonts are made for) */
            o->pan = (float)(g[G_PAN] < -500 ? -500 : g[G_PAN] > 500 ? 500 : g[G_PAN]) / 500.0f;
            o->delay = seconds(g[G_DELAY]);
            o->attack = seconds(g[G_ATTACK]);
            o->hold = seconds(g[G_HOLD]);
            o->decay = seconds(g[G_DECAY]);
            o->release = seconds(g[G_RELEASE]);
            int sus = g[G_SUSTAIN] < 0 ? 0 : g[G_SUSTAIN] > 1000 ? 1000 : g[G_SUSTAIN];
            o->sustain = (float)pow(10.0, -sus / 200.0);
            int fc = g[G_FC] < 1500 ? 1500 : g[G_FC] > 13500 ? 13500 : g[G_FC];
            o->cutoff = (float)(8.176 * pow(2.0, fc / 1200.0));
            got++;
        }
    }
    return got;
}
