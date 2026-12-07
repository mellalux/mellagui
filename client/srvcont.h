/*
 * srvcont.h - mellagui-server's containers: what `docker ps -a --format '{{json .}}'` (one JSON object a line) and `lxc list --format json` say. Nothing
 * here runs a program or reads a file.
 *
 *   srv_ctr_parse(text, out, max, err, errsz)   the helper's answer to `ctr list`: sections "@@docker" and "@@lxd", each the program's own output, or
 *                                               a line that begins with "!" and says why that one could not be asked; the containers (Docker first,
 *                                               then LXD, each in the program's order); `err` gets what could not be asked, "docker: ...; lxd: ..."
 *   srv_ctr_name_ok(name)                       a name the helper takes (letters, digits, . _ -; not beginning with - or .)
 *   srv_ctr_engine_ok(engine)                   "docker" or "lxd"
 */
#ifndef LM_SRVCONT_H
#define LM_SRVCONT_H

#include <stdbool.h>
#include <stddef.h>

#define SRV_CTR_MAX 96

struct srv_ctr {
    char engine[8];                     /* "docker" or "lxd" */
    char name[64];
    char image[96];                     /* Docker: the image; LXD: the image's description (or the kind) */
    char kind[16];                      /* "container" or "VM" */
    char state[24];                     /* running, exited, paused, stopped ... as the program says it, lower case */
    char info[120];                     /* Docker: the status ("Up 2 hours") and the ports; LXD: the first IPv4 address */
    bool running;
};

int srv_ctr_parse(const char *text, struct srv_ctr *out, int max, char *err, size_t errsz);
bool srv_ctr_name_ok(const char *name);
bool srv_ctr_engine_ok(const char *engine);

#endif
