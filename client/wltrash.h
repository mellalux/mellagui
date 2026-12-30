/* wltrash.h - moves a file or a folder into the trash of the XDG kind ($XDG_DATA_HOME/Trash), with a .trashinfo so the file manager can put it back.
 * Header only; used by the desktop and the picture viewer. */
#ifndef MELLAGUI_WLTRASH_H
#define MELLAGUI_WLTRASH_H

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "../src/lang.h"

static inline void wltrash_dir(char *out, size_t n)
{
    const char *x = getenv("XDG_DATA_HOME"), *h = getenv("HOME");
    if (x && *x)
        snprintf(out, n, tr("%s/Trash"), x);
    else
        snprintf(out, n, "%s/.local/share/Trash", h && *h ? h : "");
}

static inline void wltrash__mkdirs(const char *path)
{
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%.*s", PATH_MAX - 1, path);
    for (char *p = tmp + 1; *p; p++)
        if (*p == '/') {
            *p = 0;
            mkdir(tmp, 0700);
            *p = '/';
        }
    mkdir(tmp, 0700);
}

static inline void wltrash__encode(const char *in, char *out, size_t n)
{
    size_t k = 0;
    for (; *in && k + 4 < n; in++) {
        unsigned char c = (unsigned char)*in;
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '/' || c == '-' || c == '_' || c == '.' || c == '~')
            out[k++] = (char)c;
        else
            k += (size_t)snprintf(out + k, n - k, "%%%02X", c);
    }
    out[k] = 0;
}

/* Into the trash with a .trashinfo so the file manager can put it back. 0, or -1 with the reason in err. */
static inline int wltrash_put(const char *src, char *err, size_t errsz)
{
    char trash[PATH_MAX], files[PATH_MAX + 8], info[PATH_MAX + 8];
    wltrash_dir(trash, sizeof(trash));
    snprintf(files, sizeof(files), "%s/files", trash);
    snprintf(info, sizeof(info), "%s/info", trash);
    wltrash__mkdirs(files);
    wltrash__mkdirs(info);
    const char *base = strrchr(src, '/');
    base = base ? base + 1 : src;
    for (int k = 1; k < 1000; k++) {
        char name[NAME_MAX + 16], dst[PATH_MAX * 2], ipath[PATH_MAX * 2];
        if (k == 1)
            snprintf(name, sizeof(name), "%.*s", NAME_MAX, base);
        else
            snprintf(name, sizeof(name), "%.*s.%d", NAME_MAX - 5, base, k);
        snprintf(dst, sizeof(dst), "%s/%s", files, name);
        snprintf(ipath, sizeof(ipath), "%s/%s.trashinfo", info, name);
        struct stat st;
        if (lstat(dst, &st) == 0)
            continue;
        int fd = open(ipath, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd < 0) {
            if (errno == EEXIST)
                continue;
            snprintf(err, errsz, tr("cannot write the trash info: %s"), strerror(errno));
            return -1;
        }
        char enc[PATH_MAX * 3], date[32], body[PATH_MAX * 3 + 96];
        wltrash__encode(src, enc, sizeof(enc));
        time_t now = time(NULL);
        struct tm lt;
        localtime_r(&now, &lt);
        strftime(date, sizeof(date), "%Y-%m-%dT%H:%M:%S", &lt);
        int bl = snprintf(body, sizeof(body), "[Trash Info]\nPath=%s\nDeletionDate=%s\n", enc, date);
        bool ok = write(fd, body, (size_t)bl) == bl;
        ok = close(fd) == 0 && ok;
        if (!ok || rename(src, dst) < 0) {
            snprintf(err, errsz, tr("cannot move %.200s to the trash: %s"), base, !ok ? tr("the info file failed") : strerror(errno));
            unlink(ipath);
            return -1;
        }
        return 0;
    }
    snprintf(err, errsz, tr("no free name in the trash for %.200s"), base);
    return -1;
}

#endif
