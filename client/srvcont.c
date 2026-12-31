#include "srvcont.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "../src/lang.h"

bool srv_ctr_engine_ok(const char *engine)
{
    return engine && (!strcmp(engine, "docker") || !strcmp(engine, "lxd"));
}

bool srv_ctr_name_ok(const char *name)
{
    if (!name || !name[0] || strlen(name) > 63 || !isalnum((unsigned char)name[0]))
        return false;
    for (const char *p = name; *p; p++)
        if (!isalnum((unsigned char)*p) && *p != '.' && *p != '_' && *p != '-')
            return false;
    return true;
}

static void lower(char *s)
{
    for (; *s; s++)
        *s = (char)tolower((unsigned char)*s);
}

/* The text of a member that may be a string or missing. */
static const char *sv(const struct json *o, const char *key)
{
    return json_str(o, key, "");
}

static void add_docker(const char *line, size_t n, struct srv_ctr *out, int *k, int max)
{
    if (*k >= max)
        return;
    char *copy = malloc(n + 1);
    if (!copy)
        return;
    memcpy(copy, line, n);
    copy[n] = 0;
    struct json *j = json_parse(copy);
    free(copy);
    if (j && j->type == JSON_OBJ) {
        struct srv_ctr *c = &out[*k];
        memset(c, 0, sizeof(*c));
        snprintf(c->name, sizeof(c->name), "%.*s", (int)strcspn(sv(j, "Names"), ","), sv(j, "Names"));     /* (several names: the first) */
        if (srv_ctr_name_ok(c->name)) {
            snprintf(c->engine, sizeof(c->engine), "docker");
            snprintf(c->image, sizeof(c->image), "%.95s", sv(j, "Image"));
            snprintf(c->kind, sizeof(c->kind), "container");
            snprintf(c->state, sizeof(c->state), "%.23s", sv(j, "State"));
            lower(c->state);
            const char *ports = sv(j, "Ports");
            snprintf(c->info, sizeof(c->info), "%.60s%s%.50s", sv(j, "Status"), ports[0] ? "   " : "", ports);
            c->running = !strcmp(c->state, "running") || !strcmp(c->state, "restarting");
            (*k)++;
        }
    }
    json_free(j);
}

static void add_lxd(const char *text, struct srv_ctr *out, int *k, int max)
{
    struct json *j = json_parse(text);
    if (!j || j->type != JSON_ARR) {
        json_free(j);
        return;
    }
    for (const struct json *o = j->child; o && *k < max; o = o->next) {
        struct srv_ctr *c = &out[*k];
        memset(c, 0, sizeof(*c));
        snprintf(c->name, sizeof(c->name), "%.63s", sv(o, "name"));
        if (!srv_ctr_name_ok(c->name))
            continue;
        snprintf(c->engine, sizeof(c->engine), "lxd");
        const char *type = sv(o, "type");
        snprintf(c->kind, sizeof(c->kind), "%s", !strcmp(type, "virtual-machine") ? "VM" : "container");
        snprintf(c->state, sizeof(c->state), "%.23s", sv(o, "status"));
        lower(c->state);
        const char *desc = sv(json_get(o, "config"), "image.description");
        snprintf(c->image, sizeof(c->image), "%.95s", desc[0] ? desc : sv(json_get(o, "config"), "image.os"));
        c->running = !strcmp(c->state, "running");
        const struct json *net = json_get(json_get(o, "state"), "network");
        for (const struct json *nic = net ? net->child : NULL; nic && !c->info[0]; nic = nic->next) {
            const struct json *addrs = json_get(nic, "addresses");
            for (const struct json *ad = addrs ? addrs->child : NULL; ad; ad = ad->next)
                if (!strcmp(sv(ad, "family"), "inet") && !strcmp(sv(ad, "scope"), "global")) {
                    snprintf(c->info, sizeof(c->info), "%.40s on %.30s", sv(ad, "address"), nic->key ? nic->key : "");
                    break;
                }
        }
        (*k)++;
    }
    json_free(j);
}

bool srv_ctr_id_ok(const char *id)
{
    size_t l = id ? strlen(id) : 0;
    if (l < 6 || l > 64)
        return false;
    for (; *id; id++)
        if (!isxdigit((unsigned char)*id) || isupper((unsigned char)*id))
            return false;
    return true;
}

bool srv_ctr_volume_ok(const char *n)
{
    size_t l = n ? strlen(n) : 0;
    if (!l || l > 100 || !isalnum((unsigned char)n[0]))
        return false;
    for (; *n; n++)
        if (!isalnum((unsigned char)*n) && *n != '.' && *n != '_' && *n != '-')
            return false;
    return true;
}

/* The lines of the section a header begins ("@@images"), as a pointer into text and a length; a section that is not there has none. */
static const char *section(const char *text, const char *head, size_t *len)
{
    size_t hl = strlen(head);
    const char *start = NULL;
    *len = 0;
    for (const char *l = text; *l;) {
        size_t n = strcspn(l, "\n");
        if (n >= 3 && l[0] == '@' && l[1] == '@') {
            if (start)
                break;
            if (n == hl && !strncmp(l, head, hl))
                start = l + n + (l[n] ? 1 : 0);
        } else if (start) {
            *len = (size_t)(l + n + (l[n] ? 1 : 0) - start);
        }
        l += n + (l[n] ? 1 : 0);
    }
    return start;
}

int srv_ctr_parse_images(const char *text, struct srv_dimg *img, int maxi, int *nimg, struct srv_dvol *vol, int maxv, int *nvol, char *err, size_t errsz)
{
    *nimg = *nvol = 0;
    if (err && errsz)
        err[0] = 0;
    for (int s = 0; s < 2 && text; s++) {
        size_t len;
        const char *sec = section(text, s ? "@@volumes" : "@@images", &len);
        if (!sec || !len)
            continue;
        if (sec[0] == '!') {
            if (err && errsz) {
                size_t at = strlen(err);
                snprintf(err + at, errsz - at, "%s%s: %.*s", at ? "; " : "", s ? "volumes" : "images", (int)strcspn(sec + 1, "\n"), sec + 1);
            }
            continue;
        }
        for (const char *l = sec; l < sec + len;) {
            size_t n = strcspn(l, "\n");
            char *copy = n > 1 ? malloc(n + 1) : NULL;
            if (copy) {
                memcpy(copy, l, n);
                copy[n] = 0;
                struct json *j = json_parse(copy);
                if (j && j->type == JSON_OBJ) {
                    const char *jid = json_str(j, "ID", "");
                    if (!strncmp(jid, "sha256:", 7))
                        jid += 7;
                    if (s == 0 && *nimg < maxi && srv_ctr_id_ok(jid)) {
                        struct srv_dimg *d = &img[(*nimg)++];
                        memset(d, 0, sizeof(*d));
                        snprintf(d->id, sizeof(d->id), "%s", jid);
                        const char *repo = json_str(j, "Repository", ""), *tag = json_str(j, "Tag", "");
                        if (!strcmp(repo, "<none>") || !repo[0])
                            snprintf(d->name, sizeof(d->name), "<none>");
                        else
                            snprintf(d->name, sizeof(d->name), "%.80s%s%.30s", repo, tag[0] && strcmp(tag, "<none>") ? ":" : "", strcmp(tag, "<none>") ? tag : "");
                        snprintf(d->size, sizeof(d->size), "%.23s", json_str(j, "Size", ""));
                        snprintf(d->created, sizeof(d->created), "%.39s", json_str(j, "CreatedSince", ""));
                    } else if (s == 1 && *nvol < maxv && srv_ctr_volume_ok(json_str(j, "Name", ""))) {
                        struct srv_dvol *v = &vol[(*nvol)++];
                        memset(v, 0, sizeof(*v));
                        snprintf(v->name, sizeof(v->name), "%s", json_str(j, "Name", ""));
                        snprintf(v->driver, sizeof(v->driver), "%.23s", json_str(j, "Driver", ""));
                    }
                }
                json_free(j);
                free(copy);
            }
            l += n + 1;
        }
    }
    return *nimg + *nvol;
}

int srv_ctr_parse(const char *text, struct srv_ctr *out, int max, char *err, size_t errsz)
{
    int k = 0;
    if (err && errsz)
        err[0] = 0;
    if (!text || max <= 0)
        return 0;
    /* the two sections: a line "@@docker" or "@@lxd" begins each */
    const char *sec[2] = { NULL, NULL };
    size_t len[2] = { 0, 0 };
    int cur = -1;
    for (const char *l = text; *l;) {
        size_t n = strcspn(l, "\n");
        if (n >= 3 && l[0] == '@' && l[1] == '@') {
            cur = n == 8 && !strncmp(l, "@@docker", 8) ? 0 : n == 5 && !strncmp(l, "@@lxd", 5) ? 1 : -1;
            if (cur >= 0)
                sec[cur] = l + n + (l[n] ? 1 : 0);
        } else if (cur >= 0 && sec[cur]) {
            len[cur] = (size_t)(l + n + (l[n] ? 1 : 0) - sec[cur]);
        }
        l += n + (l[n] ? 1 : 0);
    }
    for (int s = 0; s < 2; s++) {
        if (!sec[s] || !len[s])
            continue;
        const char *name = s ? "lxd" : "docker";
        if (sec[s][0] == '!') {
            size_t n = strcspn(sec[s] + 1, "\n");
            if (err && errsz) {
                size_t at = strlen(err);
                snprintf(err + at, errsz - at, "%s%s: %.*s", at ? "; " : "", name, (int)n, sec[s] + 1);
            }
            continue;
        }
        if (s == 0) {
            for (const char *l = sec[0]; l < sec[0] + len[0];) {
                size_t n = strcspn(l, "\n");
                if (n > 1)
                    add_docker(l, n, out, &k, max);
                l += n + 1;
            }
        } else {
            char *copy = malloc(len[1] + 1);
            if (copy) {
                memcpy(copy, sec[1], len[1]);
                copy[len[1]] = 0;
                add_lxd(copy, out, &k, max);
                free(copy);
            }
        }
    }
    return k;
}
