#include "lang.h"

#include <dirent.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "log.h"

struct entry { char *key, *val, *many; };              /* key: context \004 English; val: translation; many: its plural */
struct table {
    char code[LM_LANG_CODE_MAX];
    struct entry *e;
    size_t cap, n;
    struct table *next;
};

static struct table *tables, *cur;                     /* cur NULL: English. Tables are never freed: callers keep the strings */
static bool chosen;                                    /* a language was set: until then $MELLAGUI_LANG is still to be read */

static uint32_t hash(const char *s)
{
    uint32_t h = 2166136261u;
    for (; *s; s++)
        h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}

static struct entry *slot(struct table *t, const char *key)
{
    for (size_t i = hash(key) & (t->cap - 1);; i = (i + 1) & (t->cap - 1))
        if (!t->e[i].key || !strcmp(t->e[i].key, key))
            return &t->e[i];
}

static struct entry *put(struct table *t, const char *key)
{
    if ((t->n + 1) * 2 > t->cap) {
        size_t cap = t->cap ? t->cap * 2 : 256;
        struct table bigger = { .e = calloc(cap, sizeof(*t->e)), .cap = cap };
        if (!bigger.e)
            return NULL;
        for (size_t i = 0; i < t->cap; i++)
            if (t->e[i].key)
                *slot(&bigger, t->e[i].key) = t->e[i];
        free(t->e);
        t->e = bigger.e;
        t->cap = cap;
    }
    struct entry *e = slot(t, key);
    if (!e->key) {
        if (!(e->key = strdup(key)))
            return NULL;
        t->n++;
    }
    return e;
}

/* The printf conversions of s, one after the other ("%5.1f of %s" -> ".*"-free "f s"): two texts that give the same take the same arguments. */
static void conversions(const char *s, char *out, size_t n)
{
    size_t o = 0;
    while (*s && o + 8 < n) {
        if (*s++ != '%')
            continue;
        if (*s == '%') {
            s++;
            continue;
        }
        if (*s == ' ' || (*s && strchr(".,)", *s) && strchr(" \n", s[1])))         /* "100 % is", "800 %.": a percent sign in a sentence, not a conversion (none here uses the space flag) */
            continue;
        while (*s && strchr("-+ #0123456789.'*", *s)) {
            if (*s == '*')
                out[o++] = '*';
            s++;
        }
        while (*s && strchr("hlLqjzt", *s) && o + 4 < n)
            out[o++] = *s++;
        out[o++] = *s ? *s++ : '?';
        out[o++] = ' ';
    }
    out[o] = 0;
}

static bool same_conversions(const char *a, const char *b)
{
    char ca[96], cb[96];
    conversions(a, ca, sizeof(ca));
    conversions(b, cb, sizeof(cb));
    return !strcmp(ca, cb);
}

/* One "quoted" string at *p into out; false when there is none. */
static bool quoted(const char **p, char *out, size_t n)
{
    const char *s = *p;
    size_t o = 0;
    while (*s == ' ' || *s == '\t')
        s++;
    if (*s++ != '"')
        return false;
    while (*s && *s != '"') {
        char c = *s++;
        if (c == '\\' && *s) {
            c = *s++;
            if (c == 'n')
                c = '\n';
            else if (c == 't')
                c = '\t';
            else if (c == 'x') {
                unsigned v = 0;
                for (int i = 0; i < 2 && *s && strchr("0123456789abcdefABCDEF", *s); i++, s++)
                    v = v * 16 + (unsigned)(*s <= '9' ? *s - '0' : (*s | 32) - 'a' + 10);
                c = (char)v;
            }
        }
        if (o + 1 >= n)
            return false;
        out[o++] = c;
    }
    if (*s != '"')
        return false;
    out[o] = 0;
    *p = s + 1;
    return true;
}

static void load_line(struct table *t, const char *line, const char *path, int no)
{
    static char one[2048], many[2048], val[2048], vmany[2048], key[2200];
    const char *p = line;
    while (*p == ' ' || *p == '\t')
        p++;
    if (!*p || *p == '#' || *p == '@' || *p == '\n' || *p == '\r')
        return;
    char ctx[32] = "";
    if (*p != '"') {
        size_t l = strcspn(p, " \t\"");
        snprintf(ctx, sizeof(ctx), "%.*s", (int)l, p);
        p += l;
    }
    if (!quoted(&p, one, sizeof(one)))
        goto bad;
    bool plural = quoted(&p, many, sizeof(many));
    while (*p == ' ' || *p == '\t')
        p++;
    if (*p++ != '=' || !quoted(&p, val, sizeof(val)) || (plural && !quoted(&p, vmany, sizeof(vmany))))
        goto bad;
    if (!*val || (plural && !*vmany))                                      /* not translated yet (tools/i18n.py --new): English */
        return;
    if (!same_conversions(one, val) || (plural && !same_conversions(many, vmany))) {
        lm_warn("%s:%d: the %% conversions of the translation differ from the English ones: left out", path, no);
        return;
    }
    snprintf(key, sizeof(key), "%s\004%s", ctx, one);
    struct entry *e = put(t, key);
    if (e && !e->val) {
        e->val = strdup(val);
        e->many = plural ? strdup(vmany) : NULL;
    }
    return;
bad:
    lm_warn("%s:%d: not a translation line", path, no);
}

/* Where the folders of the languages are, the first that has the language wins. */
static int lang_dirs(char dir[4][PATH_MAX])
{
    int n = 0;
    const char *env = getenv("MELLAGUI_LANG_DIR"), *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    if (env && *env)
        snprintf(dir[n++], PATH_MAX, "%s", env);
    if (xdg && *xdg)
        snprintf(dir[n++], PATH_MAX, "%s/mellagui/lang", xdg);
    else if (home && *home)
        snprintf(dir[n++], PATH_MAX, "%s/.config/mellagui/lang", home);
    char self[PATH_MAX - 64];
    ssize_t len = readlink("/proc/self/exe", self, sizeof(self) - 1);
    if (len > 0) {
        self[len] = 0;
        char *slash = strrchr(self, '/');
        if (slash) {
            *slash = 0;
            snprintf(dir[n++], PATH_MAX, "%s/../data/lang", self);             /* run from build/ */
            snprintf(dir[n++], PATH_MAX, "%s/../share/mellagui/lang", self);   /* installed */
        }
    }
    return n;
}

static FILE *open_lang(const char *code, char *path, size_t n)
{
    static char dir[4][PATH_MAX];
    int nd = lang_dirs(dir);
    for (int i = 0; i < nd; i++) {
        snprintf(path, n, "%.*s/%s/common.lang", (int)(n > 64 ? n - 64 : 0), dir[i], code);
        FILE *f = fopen(path, "re");
        if (f)
            return f;
    }
    return NULL;
}

static bool code_ok(const char *c)
{
    size_t l = strlen(c);
    return l > 0 && l < LM_LANG_CODE_MAX && strspn(c, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-") == l;
}

static void load_file(struct table *t, FILE *f, const char *path)
{
    char line[4096];
    for (int no = 1; fgets(line, sizeof(line), f); no++)
        load_line(t, line, path, no);
    fclose(f);
}

/* The other files of the language's folder (`main_path` is its common.lang): a file for a program. */
static void load_parts(struct table *t, const char *main_path)
{
    char dir[PATH_MAX + 32];
    const char *slash = strrchr(main_path, '/');
    if (!slash || (size_t)(slash - main_path) >= sizeof(dir))
        return;
    snprintf(dir, sizeof(dir), "%.*s", (int)(slash - main_path), main_path);
    DIR *d = opendir(dir);
    if (!d)
        return;
    for (struct dirent *de; (de = readdir(d));) {
        const char *dot = strrchr(de->d_name, '.');
        if (!dot || strcmp(dot, ".lang") || !strcmp(de->d_name, "common.lang"))
            continue;
        char path[PATH_MAX + 300];
        snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
        FILE *f = fopen(path, "re");
        if (f)
            load_file(t, f, path);
    }
    closedir(d);
}

static void use(const char *code)
{
    if (!code || !*code || !strcmp(code, "en") || !code_ok(code)) {
        cur = NULL;
        return;
    }
    for (struct table *t = tables; t; t = t->next)
        if (!strcmp(t->code, code)) {
            cur = t;
            return;
        }
    char path[PATH_MAX + 32] = "";
    FILE *f = strcmp(code, "xx") ? open_lang(code, path, sizeof(path)) : NULL;
    if (!f && strcmp(code, "xx")) {
        lm_warn("language %s: no file %s/common.lang, the texts stay English", code, code);
        cur = NULL;
        return;
    }
    struct table *t = calloc(1, sizeof(*t));
    if (!t) {
        if (f)
            fclose(f);
        return;
    }
    snprintf(t->code, sizeof(t->code), "%s", code);
    if (f) {
        load_file(t, f, path);
        load_parts(t, path);
    }
    t->next = tables;
    tables = cur = t;
}

void lm_lang_set(const char *code)
{
    const char *env = getenv("MELLAGUI_LANG");
    chosen = true;
    use(env && *env ? env : code);
}

void lm_lang_reset(void) { lm_lang_set(NULL); }

static void choose(void)
{
    if (!chosen)
        lm_lang_set(NULL);
}

const char *lm_lang(void)
{
    choose();
    return cur ? cur->code : "en";
}

bool lm_lang_conf(const char *key, const char *value)
{
    if (strcmp(key, "name") || !code_ok(value))
        return false;
    lm_lang_set(value);
    return true;
}

/* The pseudo language: [text], made once for every text asked. */
static const char *pseudo(const char *key, const char *s)
{
    if (!strpbrk(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"))
        return s;                                      /* a number, a symbol */
    struct entry *e = put(cur, key);
    if (!e)
        return s;
    if (!e->val) {
        size_t n = strlen(s) + 3;
        if ((e->val = malloc(n)))
            snprintf(e->val, n, "[%s]", s);
    }
    return e->val ? e->val : s;
}

static const struct entry *find(const char *context, const char *s)
{
    static char key[2200];
    choose();
    if (!cur || !s || !*s)
        return NULL;
    snprintf(key, sizeof(key), "%s\004%s", context, s);
    if (!strcmp(cur->code, "xx")) {
        pseudo(key, s);
        const struct entry *p = cur->cap ? slot(cur, key) : NULL;
        return p && p->key ? p : NULL;
    }
    if (!cur->cap)
        return NULL;
    const struct entry *e = slot(cur, key);
    return e->key ? e : NULL;
}

const char *trc(const char *context, const char *s)
{
    const struct entry *e = find(context, s);
    return e && e->val ? e->val : s;
}

const char *tr(const char *s) { return trc("", s); }

const char *trn(const char *one, const char *many, long n)
{
    const char *english = n == 1 ? one : many;
    choose();
    if (cur && !strcmp(cur->code, "xx"))
        return trc("", english);
    const struct entry *e = find("", one);
    const char *v = e ? (n == 1 ? e->val : e->many) : NULL;
    return v ? v : english;
}

int lm_lang_list(struct lm_lang_entry *out, int max)
{
    static char dir[4][PATH_MAX];
    int nd = lang_dirs(dir), n = 0;
    if (max > 0) {
        snprintf(out[0].code, sizeof(out[0].code), "en");
        snprintf(out[0].name, sizeof(out[0].name), "English");
        n = 1;
    }
    for (int i = 0; i < nd; i++) {
        DIR *d = opendir(dir[i]);
        if (!d)
            continue;
        struct dirent *de;
        while ((de = readdir(d)) && n < max) {
            if (!code_ok(de->d_name))
                continue;
            char path[PATH_MAX + 300], line[256];
            snprintf(path, sizeof(path), "%.4000s/%.255s/common.lang", dir[i], de->d_name);
            FILE *f = fopen(path, "re");
            if (!f)
                continue;
            struct lm_lang_entry *le = &out[n];
            snprintf(le->code, sizeof(le->code), "%.*s", LM_LANG_CODE_MAX - 1, de->d_name);
            bool seen = false;
            for (int k = 0; k < n; k++)
                seen = seen || !strcmp(out[k].code, le->code);
            if (seen) {
                fclose(f);
                continue;
            }
            snprintf(le->name, sizeof(le->name), "%s", le->code);
            while (fgets(line, sizeof(line), f))
                if (!strncmp(line, "@name = ", 8)) {                    /* the language's own name, for the settings */
                    line[strcspn(line, "\r\n")] = 0;
                    snprintf(le->name, sizeof(le->name), "%.47s", line + 8);
                    break;
                }
            fclose(f);
            n++;
        }
        closedir(d);
    }
    return n;
}
