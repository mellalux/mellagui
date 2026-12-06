/*
 * srvufw.h - mellagui-server's firewall form (ufw): what a rule may say, and the list `ufw status numbered` prints, read back.
 *
 *   srv_ufw_parse(text, &u)          the numbered list: u.active (Status: active) and the rules [N] to / action / from
 *   srv_ufw_port_ok(port, proto)     "22", "6000:6010" (a range needs tcp or udp), proto tcp / udp / any
 *   srv_ufw_src_ok(src)              "any", "a.b.c.d" or "a.b.c.d/1..32"
 *   srv_ufw_verb_ok(verb)            allow / deny / limit / reject
 *
 * The helper (root) checks every request with these before it runs ufw, so a rule can only be something this file says it can.
 */
#ifndef LM_SRVUFW_H
#define LM_SRVUFW_H

#include <stdbool.h>
#include <stddef.h>

#define SRV_UFW_MAX 160

struct srv_ufw_rule {
    int num;
    char to[72], action[20], from[72];
    bool v6;
};

struct srv_ufw {
    bool active;
    struct srv_ufw_rule r[SRV_UFW_MAX];
    int n;
};

bool srv_ufw_parse(const char *text, struct srv_ufw *u);
bool srv_ufw_port_ok(const char *port, const char *proto);
bool srv_ufw_src_ok(const char *src);
bool srv_ufw_verb_ok(const char *verb);

#endif
