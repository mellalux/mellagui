/*
 * srvcont.h - mellagui-server's containers: what `docker ps -a --format '{{json .}}'` (one JSON object a line) and `lxc list --format json` say. Nothing
 * here runs a program or reads a file.
 *
 *   srv_ctr_parse(text, out, max, err, errsz)   the helper's answer to `ctr list`: sections "@@docker" and "@@lxd", each the program's own output, or
 *                                               a line that begins with "!" and says why that one could not be asked; the containers (Docker first,
 *                                               then LXD, each in the program's order); `err` gets what could not be asked, "docker: ...; lxd: ..."
 *   srv_ctr_parse_images(text, ...)             the helper's answer to `ctr list` has two more sections:  "@@images" (docker images --format {{json .}}) and "@@volumes"
 *                                               (docker volume ls --format {{json .}}), a line "!why" for one that could not be asked
 *   srv_ctr_id_ok(id)                           an image id (6 to 64 hex digits)       srv_ctr_volume_ok(name)   a volume's name (letters, digits, . _ -; 100 at most)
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

#define SRV_DIMG_MAX 64
#define SRV_DVOL_MAX 64

struct srv_dimg {
    char id[72];
    char name[120];                     /* "nginx:1.27", or "<none>" for one that has lost its name */
    char size[24];                      /* as Docker says it: "187MB" */
    char created[40];                   /* "3 weeks ago" */
};

struct srv_dvol {
    char name[104];
    char driver[24];
};

int srv_ctr_parse_images(const char *text, struct srv_dimg *img, int maxi, int *nimg, struct srv_dvol *vol, int maxv, int *nvol, char *err, size_t errsz);
bool srv_ctr_id_ok(const char *id);
bool srv_ctr_volume_ok(const char *name);
int srv_ctr_parse(const char *text, struct srv_ctr *out, int max, char *err, size_t errsz);
bool srv_ctr_name_ok(const char *name);
bool srv_ctr_engine_ok(const char *engine);

#endif
