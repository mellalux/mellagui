#include "aiconf.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool conf_path(char *out, size_t n)
{
    const char *env = getenv("MELLAGUI_AI_CONF"), *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    int k;
    if (env && *env)
        k = snprintf(out, n, "%s", env);
    else if (xdg && *xdg)
        k = snprintf(out, n, "%s/mellagui/ai.conf", xdg);
    else if (home && *home)
        k = snprintf(out, n, "%s/.config/mellagui/ai.conf", home);
    else
        return false;
    return k > 0 && (size_t)k < n;
}

static void make_dirs(char *path)
{
    for (char *p = strchr(path + 1, '/'); p; p = strchr(p + 1, '/')) {
        *p = 0;
        if (mkdir(path, 0700) < 0 && errno != EEXIST) {
            *p = '/';
            return;
        }
        *p = '/';
    }
}

/* The whole file (NUL terminated, malloc'd), or NULL when it is not there. */
static char *slurp_file(const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return NULL;
    char *buf = malloc(8192);
    ssize_t k = buf ? read(fd, buf, 8191) : -1;
    close(fd);
    if (k < 0) {
        free(buf);
        return NULL;
    }
    buf[k] = 0;
    return buf;
}

/* Is `line` (up to its end) "key = ..."? Returns where the value starts, or NULL. */
static const char *line_value(const char *line, size_t len, const char *key)
{
    size_t kl = strlen(key), i = 0;
    while (i < len && (line[i] == ' ' || line[i] == '\t'))
        i++;
    if (len - i < kl || strncmp(line + i, key, kl))
        return NULL;
    i += kl;
    while (i < len && (line[i] == ' ' || line[i] == '\t'))
        i++;
    if (i >= len || line[i] != '=')
        return NULL;
    i++;
    while (i < len && (line[i] == ' ' || line[i] == '\t'))
        i++;
    return line + i;
}

bool aiconf_get(const char *key, char *out, size_t n)
{
    char path[400];
    if (!conf_path(path, sizeof(path)) || n == 0)
        return false;
    char *text = slurp_file(path);
    if (!text)
        return false;
    bool found = false;
    for (const char *l = text; *l && !found;) {
        size_t len = strcspn(l, "\n");
        const char *v = line_value(l, len, key);
        if (v && l[0] != '#') {
            size_t vl = (size_t)(l + len - v);
            while (vl > 0 && isspace((unsigned char)v[vl - 1]))
                vl--;
            snprintf(out, n, "%.*s", (int)vl, v);
            found = true;
        }
        l += len + (l[len] ? 1 : 0);
    }
    free(text);
    return found;
}

bool aiconf_put(const char *key, const char *value)
{
    char path[400], tmp[420];
    if (!conf_path(path, sizeof(path)) || strpbrk(key, "=\n") || strpbrk(value, "\n\r"))
        return false;
    char *old = slurp_file(path);
    size_t cap = (old ? strlen(old) : 0) + strlen(key) + strlen(value) + 16;
    char *neu = malloc(cap);
    if (!neu) {
        free(old);
        return false;
    }
    size_t len = 0;
    bool done = false;
    for (const char *l = old ? old : ""; *l;) {
        size_t ll = strcspn(l, "\n");
        if (l[0] != '#' && line_value(l, ll, key)) {
            if (*value && !done)
                len += (size_t)snprintf(neu + len, cap - len, "%s = %s\n", key, value);
            done = true;
        } else {
            len += (size_t)snprintf(neu + len, cap - len, "%.*s\n", (int)ll, l);
        }
        l += ll + (l[ll] ? 1 : 0);
    }
    if (!done && *value)
        len += (size_t)snprintf(neu + len, cap - len, "%s = %s\n", key, value);
    free(old);
    make_dirs(path);
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    unlink(tmp);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    bool ok = fd >= 0 && write(fd, neu, len) == (ssize_t)len;
    if (fd >= 0)
        ok = close(fd) == 0 && ok;
    free(neu);
    if (!ok || rename(tmp, path) < 0) {
        unlink(tmp);
        return false;
    }
    return true;
}

bool aiconf_enabled(void)
{
    char v[16];
    return aiconf_get("enabled", v, sizeof(v)) && !strcmp(v, "yes");
}

bool aiconf_set_enabled(bool on)
{
    return aiconf_put("enabled", on ? "yes" : "no");
}

bool aiconf_ready(void)
{
    char key[260];
    bool ok = aiconf_enabled() && aiconf_key_read(key, sizeof(key));
    explicit_bzero(key, sizeof(key));
    return ok;
}

/* ---- the key ----------------------------------------------------------------------------------------------------------------- */

bool aiconf_key_path(char *out, size_t n)
{
    const char *env = getenv("MELLAGUI_AI_KEY"), *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    int k;
    if (env && *env)
        k = snprintf(out, n, "%s", env);
    else if (xdg && *xdg)
        k = snprintf(out, n, "%s/mellagui/anthropic-key", xdg);
    else if (home && *home)
        k = snprintf(out, n, "%s/.config/mellagui/anthropic-key", home);
    else
        return false;
    return k > 0 && (size_t)k < n;
}

bool aiconf_key_ok(const char *key)
{
    size_t len = strlen(key);
    if (len < 20 || len > 200)
        return false;
    for (size_t i = 0; i < len; i++)
        if (!isalnum((unsigned char)key[i]) && key[i] != '-' && key[i] != '_')
            return false;
    return true;
}

bool aiconf_key_read(char *key, size_t n)
{
    char path[400];
    if (!aiconf_key_path(path, sizeof(path)) || n < 2)
        return false;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return false;
    ssize_t k = read(fd, key, n - 1);
    close(fd);
    if (k <= 0)
        return false;
    key[k] = 0;
    while (k > 0 && isspace((unsigned char)key[k - 1]))
        key[--k] = 0;
    size_t lead = 0;
    while (isspace((unsigned char)key[lead]))
        lead++;
    memmove(key, key + lead, strlen(key + lead) + 1);
    return aiconf_key_ok(key);
}

bool aiconf_key_there(void)
{
    char key[260];
    bool ok = aiconf_key_read(key, sizeof(key));
    explicit_bzero(key, sizeof(key));
    return ok;
}

bool aiconf_key_write(const char *key)
{
    char path[400], tmp[420];
    if (!aiconf_key_ok(key) || !aiconf_key_path(path, sizeof(path)))
        return false;
    make_dirs(path);
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    unlink(tmp);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0)
        return false;
    size_t len = strlen(key);
    bool ok = write(fd, key, len) == (ssize_t)len && write(fd, "\n", 1) == 1 && fsync(fd) == 0;
    ok = close(fd) == 0 && ok;
    if (!ok || rename(tmp, path) < 0) {
        unlink(tmp);
        return false;
    }
    return true;
}

void aiconf_key_forget(void)
{
    char path[400];
    if (aiconf_key_path(path, sizeof(path)))
        unlink(path);
}
