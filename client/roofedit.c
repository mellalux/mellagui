#include "roofedit.h"
#include "../src/lang.h"

#include <stdio.h>
#include <string.h>

static void blank(struct roofedit_page *p)
{
    memset(p->cell, ROOF_AIR, sizeof(p->cell));
    p->every = 24;
    p->max = 4;
    p->name[0] = 0;
}

void roofedit_new(struct roofedit *e)
{
    blank(&e->p);
    e->at = e->n = 0;
    memset(e->p.cell[ROOF_ROWS - 1], ROOF_TILE, ROOF_COLS);
    e->p.cell[ROOF_ROWS - 2][2] = ROOF_START;
    e->p.cell[ROOF_ROWS - 2][ROOF_COLS - 3] = ROOF_VANE;
}

int roofedit_load(struct roofedit *e, const char *text, char *err, int errn)
{
    struct roofedit_page p;
    blank(&p);
    const char *line[ROOF_ROWS];
    int len[ROOF_ROWS], n = 0;
    for (const char *s = text; *s;) {
        int l = (int)strcspn(s, "\n");
        if (*s == '@') {
            int v;
            if (l >= 6 && !strncmp(s, "@name ", 6) && l - 6 < ROOF_NAME_MAX)
                snprintf(p.name, sizeof(p.name), "%.*s", l - 6 - (s[l - 1] == '\r'), s + 6);
            else if (sscanf(s, "@every %d", &v) == 1 && v >= 4 && v <= 1000)
                p.every = v;
            else if (sscanf(s, "@barrels %d", &v) == 1 && v >= 0 && v <= ROOF_MAX_BARRELS)
                p.max = v;
            else
                goto bad;
        } else {
            if (n == ROOF_ROWS)
                goto bad;
            if (l && s[l - 1] == '\r')
                l--;
            if (l > ROOF_COLS)
                goto bad;
            line[n] = s;
            len[n++] = l;
        }
        s += strcspn(s, "\n");
        if (*s)
            s++;
    }
    for (int i = 0; i < n; i++)
        for (int x = 0; x < len[i]; x++) {
            char c = line[i][x] == ' ' ? ROOF_AIR : line[i][x];
            if (!c || !strchr(".=#-TH$^GV&SBURFDZ", c))
                goto bad;
            p.cell[ROOF_ROWS - n + i][x] = c;
        }
    e->p = p;
    e->at = e->n = 0;
    return 0;
bad:
    roofedit_new(e);
    snprintf(err, (size_t)errn, tr("not a level of this game"));
    return -1;
}

void roofedit_text(const struct roofedit *e, char out[ROOFEDIT_TEXT_MAX])
{
    int n = snprintf(out, ROOFEDIT_TEXT_MAX, "@every %d\n@barrels %d\n", e->p.every, e->p.max);
    if (e->p.name[0])
        n += snprintf(out + n, (size_t)(ROOFEDIT_TEXT_MAX - n), "@name %s\n", e->p.name);
    for (int y = 0; y < ROOF_ROWS; y++)
        n += snprintf(out + n, (size_t)(ROOFEDIT_TEXT_MAX - n), "%.*s\n", ROOF_COLS, e->p.cell[y]);
}

void roofedit_mark(struct roofedit *e)
{
    e->undo[e->at] = e->p;
    e->at = (e->at + 1) % ROOFEDIT_UNDO;
    if (e->n < ROOFEDIT_UNDO)
        e->n++;
}

bool roofedit_undo(struct roofedit *e)
{
    /* marks of strokes that changed nothing are passed over */
    while (e->n) {
        e->at = (e->at + ROOFEDIT_UNDO - 1) % ROOFEDIT_UNDO;
        e->n--;
        if (memcmp(&e->undo[e->at], &e->p, sizeof(e->p))) {
            e->p = e->undo[e->at];
            return true;
        }
    }
    return false;
}

bool roofedit_put(struct roofedit *e, int x, int y, char c)
{
    if (x < 0 || x >= ROOF_COLS || y < 0 || y >= ROOF_ROWS)
        return false;
    char old = e->p.cell[y][x];
    if (old == c || old == ROOF_START || old == ROOF_VANE)
        return false;
    int hatches = 0;
    for (int j = 0; j < ROOF_ROWS; j++)
        for (int i = 0; i < ROOF_COLS; i++) {
            hatches += e->p.cell[j][i] == ROOF_HATCH;
            if ((c == ROOF_START || c == ROOF_VANE) && e->p.cell[j][i] == c)
                e->p.cell[j][i] = ROOF_AIR;
        }
    if (c == ROOF_HATCH && hatches >= ROOF_MAX_HATCHES)
        return false;
    e->p.cell[y][x] = c;
    return true;
}
