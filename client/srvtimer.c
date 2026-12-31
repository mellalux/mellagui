#include "srvtimer.h"

#include <stdio.h>
#include <string.h>

#include "json.h"
#include "srvrules.h"
#include "../src/lang.h"

int srv_timer_parse(const char *text, struct srv_timer *out, int max)
{
    struct json *j = json_parse(text ? text : "");
    int k = 0;
    if (j && j->type == JSON_ARR)
        for (const struct json *o = j->child; o && k < max; o = o->next) {
            struct srv_timer *t = &out[k];
            memset(t, 0, sizeof(*t));
            snprintf(t->unit, sizeof(t->unit), "%.99s", json_str(o, "unit", ""));
            if (!srv_timer_ok(t->unit))
                continue;
            snprintf(t->activates, sizeof(t->activates), "%.99s", json_str(o, "activates", ""));
            t->next_us = (long long)json_num(o, "next", 0);
            t->last_us = (long long)json_num(o, "last", 0);
            t->enabled = -1;
            k++;
        }
    json_free(j);
    return k;
}

void srv_timer_states(const char *text, struct srv_timer *t, int n)
{
    for (int i = 0; i < n; i++)
        t[i].enabled = -1;
    for (const char *l = text ? text : ""; *l;) {
        size_t len = strcspn(l, "\n");
        char name[110], state[40];
        if (len < 200 && sscanf(l, "%109s %39s", name, state) == 2)
            for (int i = 0; i < n; i++)
                if (!strcmp(t[i].unit, name))
                    t[i].enabled = !strcmp(state, "enabled") ? 1 : !strcmp(state, "disabled") ? 0 : -1;
        l += len + (l[len] ? 1 : 0);
    }
}

void srv_timer_span(long long s, char *out, size_t n)
{
    if (s < 0)
        s = -s;
    if (s < 90)
        snprintf(out, n, "%lld s", s);
    else if (s < 3600)
        snprintf(out, n, "%lld min", (s + 30) / 60);
    else if (s < 86400)
        snprintf(out, n, "%lld h %lld min", s / 3600, (s % 3600) / 60);
    else
        snprintf(out, n, trn("%lld day %lld h", "%lld days %lld h", (long)(s / 86400)), s / 86400, (s % 86400) / 3600);
}
