#include "rooflist.h"

#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "roofedit.h"
#include "../src/lang.h"

static void path_of(const char *dir, int slot, char *out, size_t n) { snprintf(out, n, "%s/level-%d.txt", dir, slot + 1); }

static bool read_text(const char *path, char out[ROOFEDIT_TEXT_MAX])
{
    FILE *f = fopen(path, "r");
    if (!f)
        return false;
    size_t got = fread(out, 1, ROOFEDIT_TEXT_MAX - 1, f);
    fclose(f);
    out[got] = 0;
    return true;
}

static int write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (!f)
        return -1;
    bool ok = fputs(text, f) >= 0;
    return fclose(f) == 0 && ok ? 0 : -1;
}

/* which slots have a file */
static void present(const char *dir, bool have[ROOFLIST_MAX])
{
    memset(have, 0, ROOFLIST_MAX * sizeof(have[0]));
    DIR *d = opendir(dir);
    if (!d)
        return;
    for (struct dirent *e; (e = readdir(d));) {
        int n, end = 0;
        if (sscanf(e->d_name, "level-%d.txt%n", &n, &end) == 1 && end && !e->d_name[end] && n >= 1 && n <= ROOFLIST_MAX)
            have[n - 1] = true;
    }
    closedir(d);
}

int rooflist_slots(const char *dir, int *slots, int max)
{
    bool have[ROOFLIST_MAX];
    present(dir, have);
    int count = 0, v;
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/order", dir);
    FILE *f = fopen(path, "r");
    if (f) {
        while (count < max && fscanf(f, "%d", &v) == 1)
            if (v >= 1 && v <= ROOFLIST_MAX && have[v - 1]) {
                slots[count++] = v - 1;
                have[v - 1] = false;
            }
        fclose(f);
    }
    for (int i = 0; i < ROOFLIST_MAX && count < max; i++)
        if (have[i])
            slots[count++] = i;
    return count;
}

int rooflist_load(const char *dir, struct rooflist_item *it, int max)
{
    static int slots[ROOFLIST_MAX];
    int n = rooflist_slots(dir, slots, max < ROOFLIST_MAX ? max : ROOFLIST_MAX);
    for (int i = 0; i < n; i++) {
        struct rooflist_item *o = &it[i];
        memset(o, 0, sizeof(*o));
        memset(o->cell, ROOF_AIR, sizeof(o->cell));
        o->slot = slots[i];
        char path[PATH_MAX], text[ROOFEDIT_TEXT_MAX], err[120];
        path_of(dir, o->slot, path, sizeof(path));
        struct stat st;
        if (!stat(path, &st))
            o->mtime = (long long)st.st_mtim.tv_sec * 1000000000 + st.st_mtim.tv_nsec;
        static struct roofedit ed;
        static struct roof_level lv;
        if (!read_text(path, text) || roofedit_load(&ed, text, err, sizeof(err))) {
            snprintf(o->why, sizeof(o->why), tr("not a level of this game"));
            continue;
        }
        memcpy(o->cell, ed.p.cell, sizeof(o->cell));
        memcpy(o->name, ed.p.name, sizeof(o->name));
        o->ready = !roof_level_parse(&lv, text, o->why, sizeof(o->why)) && roof_reachable(&lv, o->why, sizeof(o->why));
    }
    return n;
}

void rooflist_save_order(const char *dir, const struct rooflist_item *it, int n)
{
    static char text[ROOFLIST_MAX * 5 + 1];
    int len = 0;
    text[0] = 0;
    for (int i = 0; i < n && i < ROOFLIST_MAX; i++)
        len += snprintf(text + len, sizeof(text) - (size_t)len, "%d\n", it[i].slot + 1);
    char path[PATH_MAX], tmp[PATH_MAX];
    snprintf(path, sizeof(path), "%s/order", dir);
    snprintf(tmp, sizeof(tmp), "%s/order.new", dir);
    if (!write_text(tmp, text))
        rename(tmp, path);
}

void rooflist_move(struct rooflist_item *it, int n, int from, int to)
{
    if (from < 0 || from >= n || to < 0 || to >= n || from == to)
        return;
    struct rooflist_item held = it[from];
    if (to > from)
        memmove(&it[from], &it[from + 1], (size_t)(to - from) * sizeof(held));
    else
        memmove(&it[to + 1], &it[to], (size_t)(from - to) * sizeof(held));
    it[to] = held;
}

static int by_name_cmp(const void *pa, const void *pb)
{
    const struct rooflist_item *a = pa, *b = pb;
    if (a->ready != b->ready)
        return a->ready ? -1 : 1;
    if (!a->name[0] != !b->name[0])
        return a->name[0] ? -1 : 1;
    int c = strcasecmp(a->name, b->name);
    return c ? c : a->slot - b->slot;
}

static int by_date_cmp(const void *pa, const void *pb)
{
    const struct rooflist_item *a = pa, *b = pb;
    if (a->ready != b->ready)
        return a->ready ? -1 : 1;
    return a->mtime != b->mtime ? (a->mtime > b->mtime ? -1 : 1) : a->slot - b->slot;
}

void rooflist_sort(struct rooflist_item *it, int n, bool by_date) { qsort(it, (size_t)n, sizeof(*it), by_date ? by_date_cmp : by_name_cmp); }

int rooflist_free_slot(const char *dir)
{
    bool have[ROOFLIST_MAX];
    present(dir, have);
    int last = -1;
    for (int i = 0; i < ROOFLIST_MAX; i++)
        if (have[i])
            last = i;
    if (last + 1 < ROOFLIST_MAX)
        return last + 1;
    for (int i = 0; i < ROOFLIST_MAX; i++)
        if (!have[i])
            return i;
    return -1;
}

int rooflist_rename(const char *dir, int slot, const char *name)
{
    char path[PATH_MAX], text[ROOFEDIT_TEXT_MAX], err[120];
    static struct roofedit ed;
    path_of(dir, slot, path, sizeof(path));
    if (!read_text(path, text) || roofedit_load(&ed, text, err, sizeof(err)))
        return -1;
    snprintf(ed.p.name, sizeof(ed.p.name), "%s", name);
    roofedit_text(&ed, text);
    return write_text(path, text);
}

int rooflist_copy(const char *dir, int slot, int to)
{
    char path[PATH_MAX], text[ROOFEDIT_TEXT_MAX];
    path_of(dir, slot, path, sizeof(path));
    if (to < 0 || !read_text(path, text))
        return -1;
    path_of(dir, to, path, sizeof(path));
    return write_text(path, text);
}

int rooflist_delete(const char *dir, int slot)
{
    char path[PATH_MAX], gone[PATH_MAX + 16];
    path_of(dir, slot, path, sizeof(path));
    snprintf(gone, sizeof(gone), "%s.deleted", path);
    return rename(path, gone) ? -1 : 0;
}
