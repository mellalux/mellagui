#include "srvbackup.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool srv_backup_name_ok(const char *name)
{
    size_t l = name ? strlen(name) : 0;
    if (!l || l > 24 || !(islower((unsigned char)name[0]) || isdigit((unsigned char)name[0])))
        return false;
    for (const char *c = name; *c; c++)
        if (!islower((unsigned char)*c) && !isdigit((unsigned char)*c) && *c != '-')
            return false;
    return true;
}

bool srv_backup_path_ok(const char *p)
{
    size_t l = p ? strlen(p) : 0;
    if (l < 2 || l > 150 || p[0] != '/' || p[l - 1] == '/' || strstr(p, "..") || strstr(p, "//"))
        return false;
    for (const char *c = p; *c; c++)
        if (!isalnum((unsigned char)*c) && *c != '.' && *c != '_' && *c != '-' && *c != '/')
            return false;
    return true;
}

static bool below(const char *p, const char *dir)
{
    size_t n = strlen(dir);
    return !strncmp(p, dir, n) && p[n] == '/';
}

bool srv_backup_valid(const struct srv_backup *b)
{
    static const char *const PLACES[] = { "/mnt", "/media", "/srv", "/disks", "/data", "/var/backups", NULL };
    if (!srv_backup_name_ok(b->name) || !srv_backup_path_ok(b->src) || !srv_backup_path_ok(b->dest))
        return false;
    if (b->hour < 0 || b->hour > 23 || b->minute < 0 || b->minute > 59 || b->keep < 1 || b->keep > 365)
        return false;
    bool place = false;
    for (int i = 0; PLACES[i]; i++)
        place = place || below(b->dest, PLACES[i]);
    return place && strcmp(b->dest, b->src) && !below(b->dest, b->src);
}

void srv_backup_command(const struct srv_backup *b, bool cron, char *out, size_t n)
{
    const char *pct = cron ? "\\%" : "%";
    snprintf(out, n,
             "mkdir -p %s && { tar -czf %s/%s-$(date +%sF).tar.gz -C / %s && find %s -maxdepth 1 -name '%s-*.tar.gz' -mtime +%d -delete; } >> " SRV_BACKUP_LOG_FMT
             " 2>&1 && echo \"$(date -Is) ok\" >> " SRV_BACKUP_LOG_FMT " || echo \"$(date -Is) FAILED\" >> " SRV_BACKUP_LOG_FMT,
             b->dest, b->dest, b->name, pct, b->src + 1, b->dest, b->name, b->keep, b->name, b->name, b->name);
}

char *srv_backup_text(const struct srv_backup *b, size_t *len)
{
    char cmd[1200];
    srv_backup_command(b, true, cmd, sizeof(cmd));
    size_t cap = strlen(cmd) + 600;
    char *t = malloc(cap);
    if (!t)
        return NULL;
    int k = snprintf(t, cap, "# mellagui-backup %s %s %s %02d:%02d %d\n# Made by the server program: it is changed or taken away on its Schedule page.\n%d %d * * * root %s\n",
                     b->name, b->src, b->dest, b->hour, b->minute, b->keep, b->minute, b->hour, cmd);
    *len = (size_t)k;
    return t;
}

bool srv_backup_parse(const char *text, size_t n, struct srv_backup *o)
{
    char line[600];
    size_t l = 0;
    while (l < n && text[l] != '\n' && l + 1 < sizeof(line)) {
        line[l] = text[l];
        l++;
    }
    line[l] = 0;
    memset(o, 0, sizeof(*o));
    char name[32], src[160], dest[160];
    int h, m, keep;
    if (sscanf(line, "# mellagui-backup %31s %159s %159s %d:%d %d", name, src, dest, &h, &m, &keep) != 6)
        return false;
    snprintf(o->name, sizeof(o->name), "%s", name);
    snprintf(o->src, sizeof(o->src), "%s", src);
    snprintf(o->dest, sizeof(o->dest), "%s", dest);
    o->hour = h;
    o->minute = m;
    o->keep = keep;
    return srv_backup_valid(o);
}

void srv_backup_last(const char *log, char *out, size_t n)
{
    out[0] = 0;
    if (!log)
        return;
    const char *last = NULL;
    for (const char *l = log; *l;) {
        size_t len = strcspn(l, "\n");
        if (len > 8 && (!strncmp(l + len - 3, " ok", 3) || !strncmp(l + len - 7, " FAILED", 7)))
            last = l;
        l += len + (l[len] ? 1 : 0);
    }
    if (last)
        snprintf(out, n, "%.*s", (int)strcspn(last, "\n"), last);
}
