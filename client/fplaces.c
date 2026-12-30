/* fplaces.c - see fplaces.h. */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include "fplaces.h"
#include "../src/lang.h"

static bool is_folder(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/* XDG_xxx_DIR="$HOME/yyy" or XDG_xxx_DIR="/abs": the value of `key` into out; false when the line is not that one. */
static bool user_dir_line(const char *line, const char *key, const char *home, char *out, size_t n)
{
    while (*line == ' ' || *line == '\t')
        line++;
    size_t kl = strlen(key);
    if (strncmp(line, key, kl) || strncmp(line + kl, "=\"", 2))
        return false;
    const char *v = line + kl + 2;
    char val[PATH_MAX];
    size_t k = 0;
    for (; *v && *v != '"' && k + 1 < sizeof(val); v++) {
        if (*v == '\\' && v[1])
            v++;
        val[k++] = *v;
    }
    val[k] = 0;
    int w;
    if (!strncmp(val, "$HOME", 5) && (!val[5] || val[5] == '/'))
        w = snprintf(out, n, "%s%s", home, val + 5);
    else if (val[0] == '/')
        w = snprintf(out, n, "%s", val);
    else
        return false;
    if (w < 0 || (size_t)w >= n)
        return false;
    for (size_t l = strlen(out); l > 1 && out[l - 1] == '/'; l--)
        out[l - 1] = 0;
    return true;
}

int fplaces_user_dirs(const char *home, const char *config_home, struct fplace *out, int max)
{
    static const char *const keys[] = { "XDG_DESKTOP_DIR", "XDG_DOCUMENTS_DIR", "XDG_DOWNLOAD_DIR", "XDG_MUSIC_DIR", "XDG_PICTURES_DIR", "XDG_VIDEOS_DIR" };
    static const char *const names[] = { "Desktop", "Documents", "Downloads", "Music", "Pictures", "Videos" };
    char conf[PATH_MAX], line[PATH_MAX + 64];
    int cw = snprintf(conf, sizeof(conf), "%s/user-dirs.dirs", config_home);
    FILE *f = cw > 0 && cw < (int)sizeof(conf) ? fopen(conf, "r") : NULL;
    int n = 0;
    for (int i = 0; i < 6 && n < max; i++) {
        char path[PATH_MAX];
        bool found = false;
        if (f) {
            rewind(f);
            while (!found && fgets(line, sizeof(line), f)) {
                line[strcspn(line, "\r\n")] = 0;
                found = user_dir_line(line, keys[i], home, path, sizeof(path));
            }
        }
        if (!found) {
            int w = snprintf(path, sizeof(path), "%s/%s", home, names[i]);
            if (w < 0 || w >= (int)sizeof(path))
                continue;
        }
        if (!strcmp(path, home) || !is_folder(path))                    /* (xdg-user-dirs writes the home folder for "switched off") */
            continue;
        struct fplace *p = &out[n++];
        memset(p, 0, sizeof(*p));
        p->kind = FP_DIR;
        const char *base = strrchr(path, '/');
        snprintf(p->label, sizeof(p->label), "%.63s", base && base[1] ? base + 1 : path);
        snprintf(p->path, sizeof(p->path), "%s", path);
    }
    if (f)
        fclose(f);
    return n;
}

/* Adds the folder `env` names, else base/rest, when it exists and no place before it (from `out`) leads there; `unless` = a folder under `home`
 * that is listed elsewhere. */
static void app_dir(struct fplace *out, int *n, int max, int kind, const char *label, const char *env, const char *base, const char *rest, const char *home, const char *unless)
{
    const char *e = getenv(env);
    char path[PATH_MAX], other[PATH_MAX];
    int w = e && *e ? snprintf(path, sizeof(path), "%s", e) : rest ? snprintf(path, sizeof(path), "%s/%s", base, rest) : -1;
    if (w < 0 || w >= (int)sizeof(path))
        return;
    for (size_t l = strlen(path); l > 1 && path[l - 1] == '/'; l--)
        path[l - 1] = 0;
    if (*n >= max || path[0] != '/' || !strcmp(path, home) || !is_folder(path))
        return;
    if (unless && snprintf(other, sizeof(other), "%s/%s", home, unless) < (int)sizeof(other) && !strcmp(path, other))
        return;
    for (int i = 0; i < *n; i++)
        if (!strcmp(out[i].path, path))
            return;
    struct fplace *p = &out[(*n)++];
    memset(p, 0, sizeof(*p));
    p->kind = kind;
    snprintf(p->label, sizeof(p->label), "%.63s", label);
    snprintf(p->path, sizeof(p->path), "%s", path);
}

int fplaces_app_dirs(const char *home, struct fplace *out, int max)
{
    int n = 0;
    app_dir(out, &n, max, FP_CAMERA, tr("Camera"), "MELLAGUI_CAM_DIR", home, tr("Camera"), home, NULL);
    app_dir(out, &n, max, FP_CAMERA, tr("Clips"), "MELLAGUI_CAM_VIDEO_DIR", home, NULL, home, NULL);
    app_dir(out, &n, max, FP_CCTV, "CCTV", "MELLAGUI_CCTV_DIR", home, "CCTV", home, NULL);
    app_dir(out, &n, max, FP_DIR, tr("Screenshots"), "MELLAGUI_SHOT_DIR", home, NULL, home, tr("Pictures"));
    app_dir(out, &n, max, FP_DIR, tr("Recordings"), "MELLAGUI_RECORD_DIR", home, NULL, home, tr("Videos"));
    return n;
}

/* The mounts file writes a blank, a tab, a newline and a back slash as \ooo. */
static void unescape_octal(char *s)
{
    char *o = s;
    while (*s) {
        if (s[0] == '\\' && s[1] >= '0' && s[1] <= '3' && s[2] >= '0' && s[2] <= '7' && s[3] >= '0' && s[3] <= '7') {
            *o++ = (char)((s[1] - '0') * 64 + (s[2] - '0') * 8 + (s[3] - '0'));
            s += 4;
        } else {
            *o++ = *s++;
        }
    }
    *o = 0;
}

static bool under(const char *path, const char *dir)
{
    size_t l = strlen(dir);
    return !strncmp(path, dir, l) && (!path[l] || path[l] == '/');
}

int fplaces_disks(const char *mounts_file, struct fplace *out, int max)
{
    FILE *f = fopen(mounts_file, "r");
    if (!f)
        return 0;
    char line[2 * PATH_MAX + 512], seen[32][128];
    int n = 0, ns = 0;
    while (n < max && fgets(line, sizeof(line), f)) {
        char *save = NULL;
        char *dev = strtok_r(line, " \t\n", &save);
        char *mnt = strtok_r(NULL, " \t\n", &save);
        char *type = strtok_r(NULL, " \t\n", &save);
        if (!dev || !mnt || !type)
            continue;
        unescape_octal(dev);
        unescape_octal(mnt);
        if (strncmp(dev, "/dev/", 5) || !strncmp(dev, "/dev/loop", 9) || !strcmp(type, "squashfs"))
            continue;
        if (mnt[0] != '/' || under(mnt, "/boot") || under(mnt, "/snap") || under(mnt, "/var"))
            continue;
        bool again = false;
        for (int i = 0; i < ns; i++)
            again = again || !strncmp(seen[i], dev, sizeof(seen[i]) - 1);
        if (again)
            continue;
        struct statvfs sv;
        if (statvfs(mnt, &sv) < 0 || sv.f_blocks == 0)
            continue;
        if (ns < 32)
            snprintf(seen[ns++], sizeof(seen[0]), "%.127s", dev);
        struct fplace *p = &out[n++];
        memset(p, 0, sizeof(*p));
        p->kind = FP_DISK;
        const char *base = strrchr(mnt, '/');
        snprintf(p->label, sizeof(p->label), "%.63s", !strcmp(mnt, "/") ? tr("System") : base && base[1] ? base + 1 : mnt);
        snprintf(p->path, sizeof(p->path), "%.*s", (int)sizeof(p->path) - 1, mnt);
        p->total = (long long)sv.f_blocks * (long long)sv.f_frsize;
        p->avail = (long long)sv.f_bavail * (long long)sv.f_frsize;
    }
    fclose(f);
    return n;
}

/* ---- what the user changed ------------------------------------------------------------------------------------------------ */

/* A path that can be a line of the file. */
static bool line_ok(const char *path)
{
    size_t n = 0;
    for (; path[n]; n++)
        if ((unsigned char)path[n] < 32 || path[n] == 127)
            return false;
    return n > 0 && n < PATH_MAX && (path[0] == '/' || strstr(path, "://"));
}

static int find(char list[][PATH_MAX], int n, const char *path)
{
    for (int i = 0; i < n; i++)
        if (!strcmp(list[i], path))
            return i;
    return -1;
}

static void drop(char list[][PATH_MAX], int *n, int i)
{
    memmove(list[i], list[i + 1], (size_t)(*n - i - 1) * PATH_MAX);
    (*n)--;
}

static void keep(char list[][PATH_MAX], int *n, const char *path)
{
    if (*n < FPLACES_PREF_MAX && line_ok(path) && find(list, *n, path) < 0)
        snprintf(list[(*n)++], PATH_MAX, "%s", path);
}

void fplaces_prefs_load(const char *file, struct fplaces_prefs *p)
{
    p->nadd = p->nhide = 0;
    FILE *f = fopen(file, "r");
    if (!f)
        return;
    char line[PATH_MAX + 16];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\n")] = 0;
        if (!strncmp(line, "add=", 4))
            keep(p->add, &p->nadd, line + 4);
        else if (!strncmp(line, "hide=", 5))
            keep(p->hide, &p->nhide, line + 5);
    }
    fclose(f);
}

int fplaces_prefs_save(const char *file, const struct fplaces_prefs *p)
{
    char tmp[PATH_MAX + 32];
    if (snprintf(tmp, sizeof(tmp), "%s.%d.tmp", file, (int)getpid()) >= (int)sizeof(tmp))
        return -1;
    for (char *c = tmp + 1; *c; c++)
        if (*c == '/') {
            *c = 0;
            mkdir(tmp, 0755);
            *c = '/';
        }
    FILE *f = fopen(tmp, "w");
    if (!f)
        return -1;
    fputs("# mellagui-files: the places added to the sidebar and the ones taken out of it\n", f);
    for (int i = 0; i < p->nadd; i++)
        fprintf(f, "add=%s\n", p->add[i]);
    for (int i = 0; i < p->nhide; i++)
        fprintf(f, "hide=%s\n", p->hide[i]);
    if (fclose(f) != 0 || rename(tmp, file) < 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

bool fplaces_prefs_hidden(const struct fplaces_prefs *p, const char *path)
{
    for (int i = 0; i < p->nhide; i++)
        if (!strcmp(p->hide[i], path))
            return true;
    return false;
}

enum fplaces_result fplaces_prefs_add(struct fplaces_prefs *p, const char *path)
{
    if (!line_ok(path))
        return FPL_BAD;
    int h = find(p->hide, p->nhide, path);
    if (h >= 0) {
        drop(p->hide, &p->nhide, h);
        return FPL_OK;
    }
    if (find(p->add, p->nadd, path) >= 0)
        return FPL_THERE;
    if (p->nadd >= FPLACES_PREF_MAX)
        return FPL_FULL;
    keep(p->add, &p->nadd, path);
    return FPL_OK;
}

enum fplaces_result fplaces_prefs_remove(struct fplaces_prefs *p, const char *path)
{
    if (!line_ok(path))
        return FPL_BAD;
    int i = find(p->add, p->nadd, path);
    if (i >= 0) {
        drop(p->add, &p->nadd, i);
        return FPL_OK;
    }
    if (fplaces_prefs_hidden(p, path))
        return FPL_THERE;
    if (p->nhide >= FPLACES_PREF_MAX)
        return FPL_FULL;
    keep(p->hide, &p->nhide, path);
    return FPL_OK;
}

void fplaces_prefs_restore(struct fplaces_prefs *p)
{
    p->nhide = 0;
}
