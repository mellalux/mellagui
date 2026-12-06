/*
 * srvnet.h - the address form of mellagui-server's Network page: what a person may type, the netplan drop-in it makes and the way back.
 *
 *   srv_net_check(&n, why, size)     the form is something netplan can take (IPv4 only): interface, address/prefix, gateway inside the subnet, DNS
 *   srv_net_render(&n, &len)         the drop-in file SRV_DROPIN_NET (malloc'd, NUL terminated); it comes last in netplan's order, so it wins
 *   srv_net_parse(text, n, &out)     reads back a file this program made, and ONLY such a file (anything else: false, so a file somebody wrote
 *                                    by hand is never overwritten by the form)
 *   srv_net_eligible(ifname)         a wired interface (en*, eth*) - Wi-Fi, bridges, containers' links are left to NetworkManager / their owners
 */
#ifndef LM_SRVNET_H
#define LM_SRVNET_H

#include <stdbool.h>
#include <stddef.h>

#define SRV_DROPIN_NET "/etc/netplan/99-mellagui.yaml"

struct srv_net {
    char ifname[24];
    bool dhcp;                          /* false: a fixed address (addr, gw) */
    char addr[24];                      /* 192.168.1.20/24 */
    char gw[20];                        /* "" none */
    char dns[80];                       /* "1.1.1.1, 9.9.9.9", "" none (DHCP's own) */
};

bool srv_net_eligible(const char *ifname);
bool srv_net_ip(const char *s);
bool srv_net_cidr(const char *s);
bool srv_net_check(const struct srv_net *n, char *why, size_t wn);
char *srv_net_render(const struct srv_net *n, size_t *len);
bool srv_net_parse(const char *text, size_t n, struct srv_net *out);

#endif
