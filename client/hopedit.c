#include "hopedit.h"
#include "../src/lang.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const WORLDS[] = { "garden", "roofs", "aquarium", "cellar" };

static void blank(struct hopedit_page *p, int cols)
{
    memset(p, 0, sizeof(*p));
    memset(p->cell, '.', sizeof(p->cell));
    p->cols = cols;
}

void hopedit_new(struct hopedit *e)
{
    blank(&e->p, 96);
    for (int y = 13; y < HOP_ROWS; y++)
        memset(e->p.cell[y], '#', 96);
    e->p.cell[12][3] = 'S';
    e->p.cell[12][88] = 'F';
    e->first = e->n = 0;
}

int hopedit_load(struct hopedit *e, const char *text, char *err, int errn)
{
    static struct hopedit_page q;
    blank(&q, 0);
    int lines = 0;
    for (const char *s = text; *s;) {
        const char *end = strchr(s, '\n');
        lines += *s != '@';
        s = end ? end + 1 : s + strlen(s);
    }
    if (lines > HOP_ROWS) {
        snprintf(err, (size_t)errn, tr("a level has at most %d lines, this one has %d"), HOP_ROWS, lines);
        return -1;
    }
    int y = HOP_ROWS - lines;
    for (const char *s = text; *s;) {
        const char *end = strchr(s, '\n');
        size_t len = end ? (size_t)(end - s) : strlen(s);
        if (*s == '@') {
            char word[32];
            if (sscanf(s, "@world %31s", word) == 1)
                for (int i = 0; i < 4; i++)
                    if (!strcmp(word, WORLDS[i]))
                        q.world = i;
            if (len >= 6 && !strncmp(s, "@water", 6))
                q.water = true;
        } else {
            int x = 0;
            for (size_t i = 0; i < len; i++) {
                char c = s[i];
                if (c == '\r')
                    continue;
                if (x >= HOP_MAX_COLS) {
                    snprintf(err, (size_t)errn, tr("a line is wider than %d tiles"), HOP_MAX_COLS);
                    return -1;
                }
                if (c == '~') {
                    q.water = true;
                    c = '.';
                } else if (c == ' ') {
                    c = '.';
                }
                if (!c || !strchr(".#BX=?CY9o^mgpdTKGNVPSF", c)) {
                    snprintf(err, (size_t)errn, tr("this is not a level: '%c' is not a tile"), c);
                    return -1;
                }
                q.cell[y][x++] = c;
            }
            if (x > q.cols)
                q.cols = x;
            y++;
        }
        s += len + (end ? 1 : 0);
    }
    if (q.cols < HOPEDIT_MIN_COLS)
        q.cols = HOPEDIT_MIN_COLS;
    e->p = q;
    e->first = e->n = 0;
    return 0;
}

void hopedit_text(const struct hopedit *e, char out[HOPEDIT_TEXT_MAX])
{
    char *o = out + sprintf(out, "@world %s\n%s", WORLDS[e->p.world], e->p.water ? "@water\n" : "");
    for (int y = 0; y < HOP_ROWS; y++) {
        memcpy(o, e->p.cell[y], (size_t)e->p.cols);
        o += e->p.cols;
        *o++ = '\n';
    }
    *o = 0;
}

void hopedit_mark(struct hopedit *e)
{
    if (!e->undo && !(e->undo = malloc(sizeof(*e->undo) * HOPEDIT_UNDO)))
        abort();
    if (e->n == HOPEDIT_UNDO) {
        e->first = (e->first + 1) % HOPEDIT_UNDO;
        e->n--;
    }
    e->undo[(e->first + e->n++) % HOPEDIT_UNDO] = e->p;
}

bool hopedit_undo(struct hopedit *e)
{
    if (!e->n)
        return false;
    e->p = e->undo[(e->first + --e->n) % HOPEDIT_UNDO];
    return true;
}

bool hopedit_put(struct hopedit *e, int tx, int ty, char c)
{
    if (tx < 0 || tx >= e->p.cols || ty < 0 || ty >= HOP_ROWS || e->p.cell[ty][tx] == c)
        return false;
    const char *one = c == 'S' ? "S" : c == 'F' ? "F" : strchr("KGNV", c) && c ? "KGNV" : NULL;
    if (one)
        for (int y = 0; y < HOP_ROWS; y++)
            for (int x = 0; x < HOP_MAX_COLS; x++)
                if (strchr(one, e->p.cell[y][x]))
                    e->p.cell[y][x] = '.';
    e->p.cell[ty][tx] = c;
    return true;
}

void hopedit_width(struct hopedit *e, int cols)
{
    cols = cols < HOPEDIT_MIN_COLS ? HOPEDIT_MIN_COLS : cols > HOP_MAX_COLS ? HOP_MAX_COLS : cols;
    for (int y = 0; y < HOP_ROWS; y++)
        for (int x = cols; x < HOP_MAX_COLS; x++)
            e->p.cell[y][x] = '.';
    e->p.cols = cols;
}

void hopedit_view(const struct hopedit *e, struct hop_level *lv, bool *start)
{
    memset(lv, 0, sizeof(*lv));
    memset(lv->cell, HOP_AIR, sizeof(lv->cell));
    lv->cols = e->p.cols;
    lv->world = e->p.world;
    lv->water = e->p.water;
    lv->finish = lv->boss_tx = -1;
    *start = false;
    for (int y = 0; y < HOP_ROWS; y++)
        for (int x = 0; x < e->p.cols; x++) {
            char c = e->p.cell[y][x];
            switch (c) {
            case '.': break;
            case 'S': lv->sx = x; lv->sy = y; *start = true; break;
            case 'm': case 'g': case 'p': case 'd':
                if (lv->nmice < HOP_MAX_MICE) {
                    lv->mouse[lv->nmice].tx = (int16_t)x;
                    lv->mouse[lv->nmice].ty = (int16_t)y;
                    lv->mouse[lv->nmice++].kind = c == 'g' ? HOP_E_GULL : c == 'p' ? HOP_E_FISH : c == 'd' ? HOP_E_DUST : HOP_E_MOUSE;
                }
                break;
            case 'T':
                if (lv->nfilips < HOP_MAX_FILIPS) {
                    lv->filip[lv->nfilips].tx = (int16_t)x;
                    lv->filip[lv->nfilips++].ty = (int16_t)y;
                }
                break;
            case 'K': case 'G': case 'N': case 'V':
                lv->boss_kind = c == 'G' ? HOP_K_GULL : c == 'N' ? HOP_K_PIKE : c == 'V' ? HOP_K_VACUUM : HOP_K_RAT;
                lv->boss_tx = x;
                lv->boss_ty = y;
                break;
            case HOP_FINISH: lv->finish = x; lv->cell[y][x] = HOP_FINISH; break;
            default: lv->cell[y][x] = (uint8_t)c; break;
            }
        }
}
