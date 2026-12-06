/* srvnet.c - see srvnet.h */
#include "srvnet.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool srv_net_eligible(const char *n)
{
    return (!strncmp(n, "en", 2) || !strncmp(n, "eth", 3)) && strlen(n) <= 15;
}

static bool ifname_ok(const char *s)
{
    size_t l = strlen(s);
    if (!l || l > 15)
        return false;
    for (; *s; s++)
        if (!isalnum((unsigned char)*s) && *s != '_' && *s != '-' && *s != '.')
            return false;
    return true;
}

/* a.b.c.d (each 0..255, no leading zeros, nothing else); the number in *out. */
static bool ip_num(const char *s, size_t len, uint32_t *out)
{
    uint32_t v = 0;
    int parts = 0;
    for (size_t i = 0; i < len && parts < 4;) {
        size_t st = i;
        unsigned x = 0;
        while (i < len && s[i] >= '0' && s[i] <= '9' && i - st < 4)
            x = x * 10 + (unsigned)(s[i++] - '0');
        if (i == st || i - st > 3 || x > 255 || (i - st > 1 && s[st] == '0'))
            return false;
        v = v << 8 | x;
        parts++;
        if (i < len && s[i] == '.' && parts < 4)
            i++;
        else if (i < len)
            return false;
    }
    if (parts != 4)
        return false;
    *out = v;
    return true;
}

bool srv_net_ip(const char *s)
{
    uint32_t v;
    return ip_num(s, strlen(s), &v) && (v >> 24) != 0 && (v >> 24) != 127 && (v >> 24) < 224;
}

static bool cidr_parts(const char *s, uint32_t *ip, int *bits)
{
    const char *sl = strchr(s, '/');
    if (!sl || !ip_num(s, (size_t)(sl - s), ip) || !sl[1] || strlen(sl + 1) > 2)
        return false;
    char *end;
    long b = strtol(sl + 1, &end, 10);
    if (*end || b < 1 || b > 30 || (sl[1] == '0'))
        return false;
    *bits = (int)b;
    return (*ip >> 24) != 0 && (*ip >> 24) != 127 && (*ip >> 24) < 224;
}

bool srv_net_cidr(const char *s)
{
    uint32_t ip;
    int b;
    return cidr_parts(s, &ip, &b);
}

/* The DNS list: 1 to 3 addresses, separated by commas and / or blanks; each copied (NUL ended) into out[3]. Returns how many, -1 when it is wrong. */
static int dns_list(const char *s, char out[3][20])
{
    int n = 0;
    while (*s) {
        while (*s == ',' || *s == ' ')
            s++;
        if (!*s)
            break;
        size_t l = strcspn(s, ", ");
        if (n >= 3 || l >= 20)
            return -1;
        memcpy(out[n], s, l);
        out[n][l] = 0;
        if (!srv_net_ip(out[n]))
            return -1;
        n++;
        s += l;
    }
    return n;
}

bool srv_net_check(const struct srv_net *n, char *why, size_t wn)
{
    char d[3][20];
    if (!ifname_ok(n->ifname) || !srv_net_eligible(n->ifname)) {
        snprintf(why, wn, "%s", "Choose a wired interface");
        return false;
    }
    if (dns_list(n->dns, d) < 0) {
        snprintf(why, wn, "%s", "DNS servers: up to three IPv4 addresses, like 1.1.1.1, 9.9.9.9");
        return false;
    }
    if (n->dhcp)
        return true;
    uint32_t ip, gw;
    int bits;
    if (!cidr_parts(n->addr, &ip, &bits)) {
        snprintf(why, wn, "%s", "The address is written like 192.168.1.20/24");
        return false;
    }
    if (n->gw[0]) {
        if (!srv_net_ip(n->gw) || !ip_num(n->gw, strlen(n->gw), &gw)) {
            snprintf(why, wn, "%s", "The gateway is written like 192.168.1.1");
            return false;
        }
        uint32_t mask = ~0u << (32 - bits);
        if ((gw & mask) != (ip & mask) || gw == ip) {
            snprintf(why, wn, "%s", "The gateway must be another address in the same network as this machine");
            return false;
        }
    }
    return true;
}

char *srv_net_render(const struct srv_net *n, size_t *len)
{
    char *out = malloc(1024);
    if (!out)
        return NULL;
    char d[3][20];
    int nd = dns_list(n->dns, d);
    size_t k = (size_t)snprintf(out, 1024,
                                "# Written by mellagui-server. netplan reads its files in order and this one comes last, so it wins.\n"
                                "network:\n  version: 2\n  ethernets:\n    %s:\n      dhcp4: %s\n",
                                n->ifname, n->dhcp ? "true" : "false");
    if (!n->dhcp) {
        k += (size_t)snprintf(out + k, 1024 - k, "      addresses: [%s]\n", n->addr);
        if (n->gw[0])
            k += (size_t)snprintf(out + k, 1024 - k, "      routes:\n        - to: default\n          via: %s\n", n->gw);
    }
    if (nd > 0) {
        k += (size_t)snprintf(out + k, 1024 - k, "      nameservers:\n        addresses: [");
        for (int i = 0; i < nd; i++)
            k += (size_t)snprintf(out + k, 1024 - k, "%s%s", i ? ", " : "", d[i]);
        k += (size_t)snprintf(out + k, 1024 - k, "]\n");
    }
    *len = k;
    return out;
}

/* The text after "key:" on a line, trimmed; NULL when the line does not start with that key. */
static const char *value_of(const char *line, const char *key)
{
    size_t kl = strlen(key);
    if (strncmp(line, key, kl))
        return NULL;
    line += kl;
    while (*line == ' ')
        line++;
    return line;
}

/* "[a, b]" -> "a, b" */
static bool unbracket(const char *v, char *out, size_t n)
{
    size_t l = strlen(v);
    if (l < 2 || v[0] != '[' || v[l - 1] != ']' || l - 2 >= n)
        return false;
    memcpy(out, v + 1, l - 2);
    out[l - 2] = 0;
    return true;
}

bool srv_net_parse(const char *text, size_t len, struct srv_net *out)
{
    struct srv_net n;
    memset(&n, 0, sizeof(n));
    bool in_ns = false, got_if = false, got_dhcp = false;
    int stage = 0;                                      /* 1 network, 2 version, 3 ethernets */
    for (size_t i = 0; i < len;) {
        const char *e = memchr(text + i, '\n', len - i);
        size_t l = e ? (size_t)(e - (text + i)) : len - i;
        char line[200];
        if (l >= sizeof(line))
            return false;
        memcpy(line, text + i, l);
        line[l] = 0;
        i += l + 1;
        while (l && (line[l - 1] == ' ' || line[l - 1] == '\r'))
            line[--l] = 0;
        if (!l || line[0] == '#')
            continue;
        size_t ind = strspn(line, " ");
        const char *s = line + ind, *v;
        if (ind == 0 && !strcmp(s, "network:") && stage == 0)
            stage = 1;
        else if (ind == 2 && !strcmp(s, "version: 2") && stage == 1)
            stage = 2;
        else if (ind == 2 && !strcmp(s, "ethernets:") && stage == 2)
            stage = 3;
        else if (ind == 4 && stage == 3 && !got_if && s[l - ind - 1] == ':') {
            line[l - 1] = 0;
            if (!ifname_ok(s))
                return false;
            snprintf(n.ifname, sizeof(n.ifname), "%.23s", s);
            got_if = true;
        } else if (ind == 6 && got_if && (v = value_of(s, "dhcp4:")) && !got_dhcp && (!strcmp(v, "true") || !strcmp(v, "false"))) {
            n.dhcp = !strcmp(v, "true");
            got_dhcp = true;
        } else if (ind == 6 && got_dhcp && !n.dhcp && !n.addr[0] && (v = value_of(s, "addresses:"))) {
            if (!unbracket(v, n.addr, sizeof(n.addr)))
                return false;
        } else if (ind == 6 && !strcmp(s, "routes:") && !n.dhcp) {
            ;
        } else if (ind == 8 && !strcmp(s, "- to: default") && !n.dhcp) {
            ;
        } else if (ind == 10 && !n.gw[0] && (v = value_of(s, "via:")) && !n.dhcp && strlen(v) < sizeof(n.gw)) {
            snprintf(n.gw, sizeof(n.gw), "%s", v);
        } else if (ind == 6 && !strcmp(s, "nameservers:") && got_dhcp && !in_ns) {
            in_ns = true;
        } else if (ind == 8 && in_ns && !n.dns[0] && (v = value_of(s, "addresses:"))) {
            if (!unbracket(v, n.dns, sizeof(n.dns)))
                return false;
        } else {
            return false;
        }
    }
    if (!got_dhcp || (!n.dhcp && !n.addr[0]))
        return false;
    char why[100];
    if (!srv_net_check(&n, why, sizeof(why)))
        return false;
    *out = n;
    return true;
}
