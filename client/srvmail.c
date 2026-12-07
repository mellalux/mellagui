#include "srvmail.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"

bool srv_mail_id_ok(const char *id)
{
    size_t l = id ? strlen(id) : 0;
    if (l < 6 || l > 24)
        return false;
    for (; *id; id++)
        if (!isalnum((unsigned char)*id))
            return false;
    return true;
}

int srv_mail_parse(const char *text, struct srv_mail *out, int max)
{
    int k = 0;
    for (const char *l = text ? text : ""; *l && k < max;) {
        size_t len = strcspn(l, "\n");
        char *line = malloc(len + 1);
        if (line) {
            memcpy(line, l, len);
            line[len] = 0;
            struct json *j = len > 2 ? json_parse(line) : NULL;
            if (j && j->type == JSON_OBJ && srv_mail_id_ok(json_str(j, "queue_id", ""))) {
                struct srv_mail *m = &out[k++];
                memset(m, 0, sizeof(*m));
                snprintf(m->id, sizeof(m->id), "%s", json_str(j, "queue_id", ""));
                snprintf(m->queue, sizeof(m->queue), "%.15s", json_str(j, "queue_name", ""));
                m->arrival = (long long)json_num(j, "arrival_time", 0);
                m->size = (long long)json_num(j, "message_size", 0);
                snprintf(m->sender, sizeof(m->sender), "%.99s", json_str(j, "sender", ""));
                const struct json *r = json_get(j, "recipients");
                for (const struct json *x = r ? r->child : NULL; x; x = x->next) {
                    if (!m->nrcpt) {
                        snprintf(m->rcpt, sizeof(m->rcpt), "%.99s", json_str(x, "address", ""));
                        snprintf(m->reason, sizeof(m->reason), "%.139s", json_str(x, "delay_reason", ""));
                    }
                    m->nrcpt++;
                }
            }
            json_free(j);
            free(line);
        }
        l += len + (l[len] ? 1 : 0);
    }
    return k;
}
