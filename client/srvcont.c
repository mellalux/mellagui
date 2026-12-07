#include "srvcont.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"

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
