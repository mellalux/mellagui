#include "srvfstab.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* fstab writes a blank in a name as \040 */
static void unescape(char *s)
{
    char *o = s;
    for (; *s; s++) {
        if (s[0] == '\\' && isdigit((unsigned char)s[1]) && isdigit((unsigned char)s[2]) && isdigit((unsigned char)s[3])) {
            *o++ = (char)(((s[1] - '0') << 6) | ((s[2] - '0') << 3) | (s[3] - '0'));
            s += 3;
        } else {
            *o++ = *s;
        }
    }
    *o = 0;
}

int srv_fstab_parse(const char *text, size_t n, struct srv_fstab_line *out, int max)
{
    int count = 0, lineno = 0;
    for (size_t i = 0; i < n && count < max;) {
        size_t e = i;
        while (e < n && text[e] != '\n')
            e++;
        lineno++;
        char line[600];
        snprintf(line, sizeof(line), "%.*s", (int)(e - i < sizeof(line) - 1 ? e - i : sizeof(line) - 1), text + i);
        i = e + 1;
        char *p = line;
        while (*p == ' ' || *p == '\t')
            p++;
        if (*p == '#' || !*p)
            continue;
        char f[4][160];
        int k = 0;
        while (*p && k < 4) {
            size_t w = strcspn(p, " \t");
            snprintf(f[k], sizeof(f[k]), "%.*s", (int)(w < 159 ? w : 159), p);
            k++;
            p += w;
            while (*p == ' ' || *p == '\t')
                p++;
        }
        if (k < 4)
            continue;
        struct srv_fstab_line *l = &out[count++];
        snprintf(l->spec, sizeof(l->spec), "%s", f[0]);
        snprintf(l->dir, sizeof(l->dir), "%s", f[1]);
        snprintf(l->type, sizeof(l->type), "%.23s", f[2]);
        snprintf(l->opts, sizeof(l->opts), "%.119s", f[3]);
        unescape(l->spec);
        unescape(l->dir);
        l->lineno = lineno;
    }
    return count;
}

static bool same(const char *a, const char *b)
{
    return a[0] && b[0] && !strcasecmp(a, b);
}

bool srv_fstab_matches(const struct srv_fstab_line *l, const struct srv_blk *b)
{
    const char *s = l->spec;
    if (!strncmp(s, "UUID=", 5))
        return same(s + 5, b->uuid);
    if (!strncmp(s, "LABEL=", 6))
        return b->label[0] && !strcmp(s + 6, b->label);
    if (!strncmp(s, "PARTUUID=", 9))
        return same(s + 9, b->partuuid);
    if (!strncmp(s, "PARTLABEL=", 10))
        return b->partlabel[0] && !strcmp(s + 10, b->partlabel);
    if (!strncmp(s, "/dev/disk/by-uuid/", 18))
        return same(s + 18, b->uuid);
    if (!strncmp(s, "/dev/disk/by-label/", 19))
        return b->label[0] && !strcmp(s + 19, b->label);
    if (!strncmp(s, "/dev/disk/by-partuuid/", 22))
        return same(s + 22, b->partuuid);
    if (!strncmp(s, "/dev/disk/by-partlabel/", 23))
        return b->partlabel[0] && !strcmp(s + 23, b->partlabel);
    if (!strncmp(s, "/dev/", 5))
        return !strcmp(s + 5, b->name);
    return false;
}

static bool dir_chars_ok(const char *d)
{
    size_t l = strlen(d);
    if (d[0] != '/' || l < 2 || l > 100 || d[l - 1] == '/' || strstr(d, "//") || strstr(d, "/../") || strstr(d, "/./"))
        return false;
    for (const char *c = d; *c; c++)
        if (!(isalnum((unsigned char)*c) || strchr("/._-", *c)))
            return false;
    return true;
}

static bool below(const char *path, const char *dir)
{
    size_t n = strlen(dir);
    return !strncmp(path, dir, n) && (path[n] == 0 || path[n] == '/');
}

bool srv_mount_dir_ok(const char *dir)
{
    static const char *const roots[] = { "/mnt", "/media", "/srv", "/disks", "/data" };
    if (!dir_chars_ok(dir))
        return false;
    for (size_t i = 0; i < sizeof(roots) / sizeof(roots[0]); i++)
        if (below(dir, roots[i]) && strcmp(dir, roots[i]))
            return true;
    return false;
}

bool srv_mount_protected(const char *dir)
{
    static const char *const sys[] = { "/boot", "/usr", "/var", "/etc", "/home", "/opt", "/tmp", "/bin", "/sbin", "/lib", "/lib64", "/proc", "/sys", "/dev", "/run", "/snap" };
    if (!strcmp(dir, "/") || !dir[0])
        return true;
    for (size_t i = 0; i < sizeof(sys) / sizeof(sys[0]); i++)
        if (below(dir, sys[i]))
            return true;
    return false;
}

bool srv_mount_type_ok(const char *t)
{
    static const char *const ok[] = { "ext2", "ext3", "ext4", "xfs", "btrfs", "vfat", "exfat", "ntfs", "ntfs3", "f2fs", "iso9660", "udf" };
    for (size_t i = 0; i < sizeof(ok) / sizeof(ok[0]); i++)
        if (!strcmp(t, ok[i]))
            return true;
    return false;
}

void srv_mount_dir_for(const struct srv_blk *b, char *out, size_t n)
{
    char word[48];
    const char *src = b->label[0] ? b->label : b->name;
    size_t k = 0;
    for (const char *c = src; *c && k < sizeof(word) - 1; c++)
        word[k++] = isalnum((unsigned char)*c) || *c == '-' || *c == '_' ? *c : '_';
    word[k] = 0;
    snprintf(out, n, "/mnt/%s", word[0] ? word : b->name);
}

char *srv_fstab_add(const char *text, size_t n, const struct srv_blk *b, const char *dir, size_t *len)
{
    if (!b->uuid[0] || !srv_mount_dir_ok(dir) || !srv_mount_type_ok(b->fstype))
        return NULL;
    char line[400];
    int k = snprintf(line, sizeof(line), "UUID=%s %s %s defaults,nofail 0 2\n", b->uuid, dir, b->fstype);
    char *o = malloc(n + (size_t)k + 2);
    if (!o)
        return NULL;
    memcpy(o, text, n);
    size_t m = n;
    if (m && o[m - 1] != '\n')
        o[m++] = '\n';
    memcpy(o + m, line, (size_t)k);
    m += (size_t)k;
    o[m] = 0;
    *len = m;
    return o;
}

char *srv_fstab_remove(const char *text, size_t n, int lineno, size_t *len)
{
    char *o = malloc(n + 1);
    if (!o)
        return NULL;
    size_t m = 0;
    int no = 0;
    for (size_t i = 0; i < n;) {
        size_t e = i;
        while (e < n && text[e] != '\n')
            e++;
        size_t next = e < n ? e + 1 : e;
        if (++no != lineno) {
            memcpy(o + m, text + i, next - i);
            m += next - i;
        }
        i = next;
    }
    o[m] = 0;
    *len = m;
    return o;
}
