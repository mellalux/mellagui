/*
 * srvrules.h - what mellagui-server's root helper may touch, shared with the window (which uses it to say what will happen).
 *
 *   srv_path_ok(path)     is this a settings file the helper reads and writes: absolute, plain (no "..", "//", blanks or control characters)
 *                         and one of SRV_PLACES or below one of them
 *   srv_unit_ok(name)     a service or socket unit name that can be given to systemctl
 *   srv_rule(path)        after a change of this file: how it is checked, what takes it into use and whether it must be confirmed within
 *                         SRV_GUARD_S seconds (a change that could lock the machine away is taken back otherwise)
 *
 * The helper's protocol (one line a request, replies carry a counted text):
 *   unit enable|disable|restart|reload UNIT [UNIT]      state UNIT BR [UNIT BR ...]      (B: starts at boot, R: runs; 1, 0 or - = leave)
 *   read PATH      previous PATH (the newest backup)    write PATH BASEHASH|- LENGTH \n bytes      remove PATH BASEHASH
 *   sshd           confirm                              revert                                     quit
 * and the replies `ok N`, `err N`, `guard N` (written, but waiting for confirm), `reverted N` (said by itself when the time ran out), each
 * followed by N bytes. The first thing it says is `ready`, and the first thing it listens to is the line SRV_HELLO: whatever comes before that
 * (the password, when sudo did not ask for one) is dropped unread. BASEHASH is the SHA-256 (hex) of the file as the change was made from it, "-" a
 * file that did not exist: a file that was changed meanwhile is not written over.
 */
#ifndef LM_SRVRULES_H
#define LM_SRVRULES_H

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "sha256.h"

#define SRV_HELLO "mellagui-server"
#define SRV_GUARD_S 60
#define SRV_MAX_FILE (1 << 20)
#define SRV_DROPIN_SSH "/etc/ssh/sshd_config.d/00-mellagui.conf"

static const char *const SRV_PLACES[] = {
    "/etc/ssh/sshd_config", "/etc/ssh/sshd_config.d", "/etc/apache2", "/etc/nginx", "/etc/caddy", "/etc/lighttpd", "/etc/php", "/etc/mysql",
    "/etc/postgresql", "/etc/redis", "/etc/postfix", "/etc/aliases", "/etc/dovecot", "/etc/samba", "/etc/exports", "/etc/ufw", "/etc/default/ufw",
    "/etc/nftables.conf", "/etc/fail2ban", "/etc/docker/daemon.json", "/etc/systemd/resolved.conf", "/etc/bind", "/etc/unbound", "/etc/dnsmasq.conf",
    "/etc/netplan", "/etc/NetworkManager", "/etc/systemd/network", "/etc/wireguard", "/etc/openvpn", "/etc/systemd/timesyncd.conf", "/etc/chrony",
    "/etc/crontab", "/etc/cron.d", "/etc/apt/apt.conf.d", "/etc/cups", "/etc/jellyfin", "/etc/minidlna.conf", "/etc/bluetooth/main.conf",
};

static inline bool srv_below(const char *path, const char *dir)
{
    size_t n = strlen(dir);
    return !strncmp(path, dir, n) && (path[n] == 0 || path[n] == '/');
}

static inline bool srv_path_ok(const char *path)
{
    if (path[0] != '/' || strlen(path) > 400 || strstr(path, "//") || strstr(path, "/../") || strstr(path, "/./"))
        return false;
    size_t l = strlen(path);
    if (path[l - 1] == '/' || (l >= 3 && !strcmp(path + l - 3, "/..")) || (l >= 2 && !strcmp(path + l - 2, "/.")))
        return false;
    for (const char *c = path; *c; c++)
        if ((unsigned char)*c <= ' ' || *c == 127)
            return false;
    for (size_t i = 0; i < sizeof(SRV_PLACES) / sizeof(SRV_PLACES[0]); i++)
        if (srv_below(path, SRV_PLACES[i]))
            return true;
    return false;
}

static inline bool srv_unit_ok(const char *u)
{
    size_t l = strlen(u);
    if (!l || l > 100 || u[0] == '-')
        return false;
    for (const char *c = u; *c; c++)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || strchr("-_.@\\:", *c)))
            return false;
    return (l > 8 && !strcmp(u + l - 8, ".service")) || (l > 7 && !strcmp(u + l - 7, ".socket"));
}

struct srv_rule {
    const char *check[4];               /* the program that says whether the settings are right (check[0] NULL: there is none) */
    const char *apply[3][5];            /* the programs that take the change into use, in order */
    bool guard;                         /* must be confirmed, else it is taken back */
    char buf[2][64];                    /* (names made from the path) */
};

static inline void srv_rule(const char *path, struct srv_rule *r)
{
    memset(r, 0, sizeof(*r));
#define SRV_CHECK(...) memcpy(r->check, (const char *[4]){ __VA_ARGS__ }, sizeof(r->check))
#define SRV_APPLY(i, ...) memcpy(r->apply[i], (const char *[5]){ __VA_ARGS__ }, sizeof(r->apply[i]))
    if (srv_below(path, "/etc/ssh")) {
        SRV_CHECK("sshd", "-t");
        SRV_APPLY(0, "systemctl", "daemon-reload");                     /* (socket activation takes the port from the settings) */
        SRV_APPLY(1, "systemctl", "try-restart", "ssh.socket");
        SRV_APPLY(2, "systemctl", "try-reload-or-restart", "ssh.service");
        r->guard = true;
    } else if (srv_below(path, "/etc/apache2")) {
        SRV_CHECK("apache2ctl", "configtest");
        SRV_APPLY(0, "systemctl", "try-reload-or-restart", "apache2.service");
    } else if (srv_below(path, "/etc/nginx")) {
        SRV_CHECK("nginx", "-t");
        SRV_APPLY(0, "systemctl", "try-reload-or-restart", "nginx.service");
    } else if (srv_below(path, "/etc/php")) {
        char ver[8] = "";                                               /* /etc/php/8.5/... */
        if (sscanf(path, "/etc/php/%7[0-9.]", ver) == 1) {
            snprintf(r->buf[0], sizeof(r->buf[0]), "php-fpm%s", ver);
            snprintf(r->buf[1], sizeof(r->buf[1]), "php%s-fpm.service", ver);
            SRV_CHECK(r->buf[0], "-t");
            SRV_APPLY(0, "systemctl", "try-reload-or-restart", r->buf[1]);
        }
    } else if (srv_below(path, "/etc/mysql")) {
        SRV_APPLY(0, "systemctl", "try-restart", "mariadb.service");
    } else if (srv_below(path, "/etc/postfix")) {
        SRV_CHECK("postfix", "check");
        SRV_APPLY(0, "systemctl", "try-reload-or-restart", "postfix.service");
    } else if (srv_below(path, "/etc/aliases")) {
        SRV_APPLY(0, "newaliases");
    } else if (srv_below(path, "/etc/dovecot")) {
        SRV_CHECK("doveconf", "-n");
        SRV_APPLY(0, "systemctl", "try-reload-or-restart", "dovecot.service");
    } else if (srv_below(path, "/etc/samba")) {
        SRV_CHECK("testparm", "-s");
        SRV_APPLY(0, "systemctl", "try-reload-or-restart", "smbd.service");
    } else if (srv_below(path, "/etc/fail2ban")) {
        SRV_CHECK("fail2ban-client", "-t");
        SRV_APPLY(0, "systemctl", "try-reload-or-restart", "fail2ban.service");
    } else if (srv_below(path, "/etc/netplan")) {
        SRV_CHECK("netplan", "generate");
        SRV_APPLY(0, "netplan", "apply");
        r->guard = true;
    } else if (srv_below(path, "/etc/NetworkManager")) {
        SRV_APPLY(0, "systemctl", "try-reload-or-restart", "NetworkManager.service");
        r->guard = true;
    } else if (srv_below(path, "/etc/systemd/network")) {
        SRV_APPLY(0, "systemctl", "try-reload-or-restart", "systemd-networkd.service");
        r->guard = true;
    } else if (srv_below(path, "/etc/ufw") || srv_below(path, "/etc/default/ufw")) {
        SRV_APPLY(0, "ufw", "reload");
        r->guard = true;
    } else if (srv_below(path, "/etc/nftables.conf")) {
        SRV_CHECK("nft", "-c", "-f", "/etc/nftables.conf");
        SRV_APPLY(0, "systemctl", "try-reload-or-restart", "nftables.service");
        r->guard = true;
    } else if (srv_below(path, "/etc/systemd/resolved.conf")) {
        SRV_APPLY(0, "systemctl", "try-restart", "systemd-resolved.service");
    } else if (srv_below(path, "/etc/systemd/timesyncd.conf")) {
        SRV_APPLY(0, "systemctl", "try-restart", "systemd-timesyncd.service");
    }
#undef SRV_CHECK
#undef SRV_APPLY
}

static inline void srv_hash(const void *data, size_t len, char out[2 * LM_SHA256_LEN + 1])
{
    uint8_t h[LM_SHA256_LEN];
    lm_sha256(data, len, h);
    for (int i = 0; i < LM_SHA256_LEN; i++)
        snprintf(out + 2 * i, 3, "%02x", h[i]);
}

#endif
