#include "srvdisk.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "json.h"

bool srv_part_size_ok(const char *s)
{
    if (!s)
        return false;
    if (!strcmp(s, "max"))
        return true;
    size_t n = strlen(s);
    if (n < 2 || n > 8 || s[0] == '0' || !strchr("MGT", s[n - 1]))
        return false;
    for (size_t i = 0; i + 1 < n; i++)
        if (!isdigit((unsigned char)s[i]))
            return false;
    return true;
}

bool srv_disk_name_ok(const char *name)
{
    size_t n = name ? strlen(name) : 0;
    if (n < 2 || n > 20)
        return false;
    for (size_t i = 0; i < n; i++)
        if (!isalnum((unsigned char)name[i]))
            return false;
    return true;
}

static void trim_copy(char *dst, size_t n, const char *src)
{
    while (*src == ' ')
        src++;
    snprintf(dst, n, "%s", src);
    for (size_t k = strlen(dst); k > 0 && dst[k - 1] == ' '; k--)
        dst[k - 1] = 0;
}

static int walk(const struct json *list, int depth, struct srv_blk *out, int n, int max)
{
    for (const struct json *d = list ? list->child : NULL; d && n < max; d = d->next) {
        const char *type = json_str(d, "type", "");
        bool skip = !strcmp(type, "loop") || !strcmp(type, "ram") || !strncmp(json_str(d, "name", ""), "zram", 4);
        if (!skip) {
            struct srv_blk *b = &out[n++];
            memset(b, 0, sizeof(*b));
            snprintf(b->name, sizeof(b->name), "%s", json_str(d, "name", ""));
            snprintf(b->type, sizeof(b->type), "%s", type);
            trim_copy(b->model, sizeof(b->model), json_str(d, "model", ""));
            snprintf(b->fstype, sizeof(b->fstype), "%s", json_str(d, "fstype", ""));
            snprintf(b->label, sizeof(b->label), "%s", json_str(d, "label", ""));
            snprintf(b->uuid, sizeof(b->uuid), "%s", json_str(d, "uuid", ""));
            snprintf(b->partuuid, sizeof(b->partuuid), "%s", json_str(d, "partuuid", ""));
            snprintf(b->partlabel, sizeof(b->partlabel), "%s", json_str(d, "partlabel", ""));
            b->size = (unsigned long long)json_num(d, "size", 0);
            b->rm = json_bool(d, "rm", false);
            b->ro = json_bool(d, "ro", false);
            b->rota = json_bool(d, "rota", false);
            b->depth = depth;
            const struct json *mp = json_get(d, "mountpoints");
            for (const struct json *m = mp ? mp->child : NULL; m; m = m->next)
                if (m->type == JSON_STR && m->str && m->str[0]) {
                    if (!b->nmount)
                        snprintf(b->mount, sizeof(b->mount), "%s", m->str);
                    b->nmount++;
                }
            n = walk(json_get(d, "children"), depth + 1, out, n, max);
        }
    }
    return n;
}

int srv_disk_parse(const char *text, struct srv_blk *out, int max)
{
    struct json *j = text ? json_parse(text) : NULL;
    if (!j)
        return 0;
    int n = walk(json_get(j, "blockdevices"), 0, out, 0, max);
    json_free(j);
    return n;
}

/* The number at the start of s (commas as thousands separators are skipped); -1 when there is none. */
static long long number_at(const char *s)
{
    while (*s == ' ' || *s == '\t')
        s++;
    if (!isdigit((unsigned char)*s))
        return -1;
    long long v = 0;
    for (; isdigit((unsigned char)*s) || *s == ','; s++)
        if (*s != ',')
            v = v * 10 + (*s - '0');
    return v;
}

/* The last whitespace separated word of the attribute line is its raw value ("34 (Min/Max 20/45)" starts with the number): take the text after the
 * ninth column. */
static const char *raw_of(const char *line)
{
    const char *p = line;
    for (int col = 0; col < 9; col++) {
        while (*p == ' ' || *p == '\t')
            p++;
        if (!*p)
            return NULL;
        while (*p && *p != ' ' && *p != '\t')
            p++;
    }
    return p;
}

bool srv_smart_parse(const char *text, struct srv_smart *o)
{
    memset(o, 0, sizeof(*o));
    o->temp_c = o->used_pct = -1;
    o->hours = o->realloc = o->pending = o->selftest_hours = -1;
    for (const char *l = text; l && *l;) {
        size_t len = strcspn(l, "\n");
        char line[300];
        snprintf(line, sizeof(line), "%.*s", (int)(len < sizeof(line) - 1 ? len : sizeof(line) - 1), l);
        l += len + (l[len] ? 1 : 0);
        char *colon = strchr(line, ':');
        if (colon && !strncmp(line, "SMART overall-health", 20)) {
            const char *v = colon + 1;
            while (*v == ' ')
                v++;
            snprintf(o->health, sizeof(o->health), "%.15s", !strncasecmp(v, "PASSED", 6) || !strncasecmp(v, "OK", 2) ? "PASSED" : !strncasecmp(v, "FAILED", 6) ? "FAILED" : v);
            o->valid = true;
        } else if (colon && (!strncmp(line, "Device Model", 12) || !strncmp(line, "Model Number", 12) || !strncmp(line, "Model Family", 12))) {
            if (!o->model[0])
                trim_copy(o->model, sizeof(o->model), colon + 1);
        } else if (colon && !strncmp(line, "Temperature:", 12)) {                  /* NVMe */
            o->temp_c = (int)number_at(colon + 1);
            o->valid = true;
        } else if (colon && !strncmp(line, "Power On Hours:", 15)) {
            o->hours = number_at(colon + 1);
            o->valid = true;
        } else if (colon && !strncmp(line, "Percentage Used:", 16)) {
            o->used_pct = (int)number_at(colon + 1);
            o->valid = true;
        } else if (!strncmp(line, "# 1 ", 4)) {                                 /* the newest line of the self-test log: "# 1  Short offline  Completed without error  00%  12345  -" */
            char *part[5];
            int np = 0;
            for (char *p = line + 4; *p && np < 5;) {
                while (*p == ' ')
                    p++;
                if (!*p)
                    break;
                part[np++] = p;
                char *e = p;
                while (*e && !(e[0] == ' ' && e[1] == ' '))
                    e++;
                if (!*e)
                    break;
                *e = 0;
                p = e + 1;
            }
            if (np >= 2) {
                snprintf(o->selftest, sizeof(o->selftest), "%.40s: %.50s", part[0], part[1]);
                o->selftest_running = strstr(part[1], "in progress") != NULL;
                char *sp = strrchr(o->selftest, ' ');                       /* "... in progress 90%": the part that is still to run */
                if (o->selftest_running && sp && sp[1] && sp[strlen(sp) - 1] == '%') {
                    char pct[16];
                    snprintf(pct, sizeof(pct), "%.12s", sp + 1);
                    snprintf(sp, sizeof(o->selftest) - (size_t)(sp - o->selftest), " (%s left)", pct);
                }
                for (int k = 2; k < np && o->selftest_hours < 0; k++)           /* the first column of only digits: the hours ("00%" and "90%" are not) */
                    if (part[k][strspn(part[k], "0123456789")] == 0 && part[k][0])
                        o->selftest_hours = number_at(part[k]);
            }
        } else if (isdigit((unsigned char)line[strspn(line, " ")]) && strchr(line, '_')) {   /* ATA attribute: ID NAME FLAG VALUE WORST THRESH TYPE UPDATED WHEN_FAILED RAW */
            int id = atoi(line);
            const char *raw = raw_of(line);
            long long v = raw ? number_at(raw) : -1;
            if (v < 0)
                continue;
            if (id == 5)
                o->realloc = v;
            else if (id == 197)
                o->pending = v;
            else if (id == 9)
                o->hours = v;
            else if ((id == 194 || id == 190) && o->temp_c < 0)
                o->temp_c = (int)(v & 0xff);
            else
                continue;
            o->valid = true;
        }
    }
    return o->valid;
}
