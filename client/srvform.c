/* srvform.c - see srvform.h */
#include "srvform.h"

#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Is `v` one of the `|` separated words? */
static bool one_of(const char *words, const char *v)
{
    for (const char *s = words; s && *s;) {
        size_t l = strcspn(s, "|");
        if (strlen(v) == l && !strncmp(s, v, l))
            return true;
        s += l + (s[l] ? 1 : 0);
    }
    return false;
}

bool srv_form_value_ok(const struct srv_field *f, const char *v)
{
    size_t l = strlen(v);
    if (!l)
        return true;
    if (l >= SRV_FORM_VAL)
        return false;
    switch (f->kind) {
    case FK_NUM:
        for (const char *c = v; *c; c++)
            if (!isdigit((unsigned char)*c))
                return false;
        return l <= 9;
    case FK_SIZE: {
        const char *c = v + (*v == '-');
        if (!isdigit((unsigned char)*c))
            return false;
        while (isdigit((unsigned char)*c))
            c++;
        if (*c && strchr("KMGkmg", *c))
            c++;
        return !*c && l <= 12;
    }
    case FK_BOOL:
    case FK_CHOICE:
        return one_of(f->words, v);
    case FK_TEXT:
        if (isspace((unsigned char)v[0]) || isspace((unsigned char)v[l - 1]))
            return false;
        for (const char *c = v; *c; c++)
            if (!isalnum((unsigned char)*c) && !strchr(" .,:/_@%-", *c))
                return false;
        return true;
    }
    return false;
}

char *srv_form_render(const struct srv_form *form, const char vals[][SRV_FORM_VAL], size_t *len)
{
    size_t cap = 512 + (size_t)form->nf * (SRV_FORM_VAL + 80);
    char *out = malloc(cap);
    if (!out)
        return NULL;
    size_t k = (size_t)snprintf(out, cap, "%c %s\n", form->comment, form->head);
    for (int i = 0; i < form->nf; i++) {                                /* a section at a time, in the order the table names them */
        const char *sec = form->f[i].section;
        bool first = true;
        for (int j = 0; j < i; j++)
            if ((form->f[j].section == NULL) == (sec == NULL) && (!sec || !strcmp(form->f[j].section, sec)))
                first = false;
        if (!first)
            continue;
        bool header = false;
        for (int j = i; j < form->nf; j++) {
            const struct srv_field *f = &form->f[j];
            if (((f->section == NULL) != (sec == NULL)) || (sec && strcmp(f->section, sec)) || !vals[j][0])
                continue;
            if (sec && !header) {
                k += (size_t)snprintf(out + k, cap - k, "[%s]\n", sec);
                header = true;
            }
            k += (size_t)snprintf(out + k, cap - k, "%s%s%s\n", f->key, form->sep, vals[j]);
        }
    }
    *len = k;
    return out;
}

static void trim(char *s)
{
    size_t l = strlen(s);
    while (l && isspace((unsigned char)s[l - 1]))
        s[--l] = 0;
    size_t k = strspn(s, " \t");
    memmove(s, s + k, strlen(s + k) + 1);
}

bool srv_form_parse(const struct srv_form *form, const char *text, size_t n, char vals[][SRV_FORM_VAL])
{
    for (int i = 0; i < form->nf; i++)
        vals[i][0] = 0;
    const char *sec = NULL;
    char cursec[40] = "";
    bool in_sec = false;
    (void)sec;
    for (size_t i = 0; i < n;) {
        const char *e = memchr(text + i, '\n', n - i);
        size_t l = e ? (size_t)(e - (text + i)) : n - i;
        char line[200];
        if (l >= sizeof(line))
            return false;
        memcpy(line, text + i, l);
        line[l] = 0;
        i += l + 1;
        trim(line);
        if (!line[0] || line[0] == form->comment)
            continue;
        if (line[0] == '[') {
            char *close = strchr(line, ']');
            if (!close || close[1] || close - line - 1 >= (long)sizeof(cursec))
                return false;
            snprintf(cursec, sizeof(cursec), "%.*s", (int)(close - line - 1), line + 1);
            in_sec = true;
            continue;
        }
        bool blank = !strchr(form->sep, '=');                           /* (Apache: "Timeout 60") */
        char *eq = blank ? strpbrk(line, " \t") : strchr(line, '=');
        if (!eq)
            return false;
        *eq = 0;
        char *key = line, *val = eq + 1;
        trim(key);
        trim(val);
        int hit = -1;
        for (int j = 0; j < form->nf; j++) {
            const struct srv_field *f = &form->f[j];
            if (strcmp(f->key, key))
                continue;
            if ((f->section == NULL) == in_sec || (f->section && strcmp(f->section, cursec)))
                continue;
            hit = j;
        }
        if (hit < 0 || vals[hit][0] || !val[0] || !srv_form_value_ok(&form->f[hit], val))
            return false;
        snprintf(vals[hit], SRV_FORM_VAL, "%s", val);
    }
    return true;
}

/* What one file says about a key (in its section): the last active line wins, as it does for the programs. */
static bool in_file(const char *file, const char *section, const char *key, bool blank, char *out, size_t on)
{
    int fd = open(file, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    static char buf[1 << 17];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0)
        return false;
    buf[n] = 0;
    bool found = false, ok = section == NULL;
    size_t kl = strlen(key);
    for (char *p = buf; *p;) {
        size_t l = strcspn(p, "\n");
        char line[300];
        snprintf(line, sizeof(line), "%.*s", (int)(l < sizeof(line) - 1 ? l : sizeof(line) - 1), p);
        p += l + (p[l] ? 1 : 0);
        trim(line);
        if (line[0] == '[') {
            char *close = strchr(line, ']');
            ok = section == NULL || (close && (size_t)(close - line - 1) == strlen(section) && !strncmp(line + 1, section, strlen(section)));
            continue;
        }
        if (!ok || strncmp(line, key, kl))
            continue;
        char *rest = line + kl;
        while (*rest == ' ' || *rest == '\t')
            rest++;
        if (blank ? (rest == line + kl) : *rest != '=')
            continue;
        if (!blank)
            rest++;
        char *c = strpbrk(rest, ";#");                                  /* (a trailing comment) */
        if (c && c > rest && (c[-1] == ' ' || c[-1] == '\t'))
            *c = 0;
        trim(rest);
        if (*rest == '"' && rest[strlen(rest) - 1] == '"' && strlen(rest) > 1) {
            rest[strlen(rest) - 1] = 0;
            rest++;
        }
        snprintf(out, on, "%s", rest);
        found = true;
    }
    return found;
}

const char *srv_form_base(const char *files, const char *section, const char *key, bool blank)
{
    static char val[SRV_FORM_VAL];
    val[0] = 0;
    for (const char *s = files; s && *s;) {
        size_t l = strcspn(s, " ");
        char file[300], v[SRV_FORM_VAL];
        snprintf(file, sizeof(file), "%.*s", (int)(l < sizeof(file) - 1 ? l : sizeof(file) - 1), s);
        if (l && in_file(file, section, key, blank, v, sizeof(v)))
            snprintf(val, sizeof(val), "%s", v);
        s += l + (s[l] ? 1 : 0);
    }
    return val;
}
