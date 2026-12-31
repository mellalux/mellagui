/*
 * srvrules.h - what mellagui-server's root helper may touch, shared with the window (which uses it to say what will happen).
 *
 *   srv_path_ok(path)     is this a settings file the helper reads and writes: absolute, plain (no "..", "//", blanks or control characters)
 *                         and one of SRV_PLACES or below one of them
 *   srv_unit_ok(name)     a service or socket unit name that can be given to systemctl
 *   srv_timer_ok(name)    a timer unit name (`unit enable|disable` takes these too)
 *   srv_rule(path)        after a change of this file: how it is checked, what takes it into use and whether it must be confirmed within
 *                         SRV_GUARD_S seconds (a change that could lock the machine away is taken back otherwise)
 *
 * The helper's protocol (one line a request, replies carry a counted text):
 *   unit enable|disable|restart|reload UNIT [UNIT]      state UNIT BR [UNIT BR ...]      (B: starts at boot, R: runs; 1, 0 or - = leave)
 *   read PATH      previous PATH (the newest backup)    write PATH BASEHASH|- LENGTH \n bytes      remove PATH BASEHASH
 *   sshd           confirm                              revert                                     quit
 *   account add NAME PWLEN FULL NAME...      (a new person: home folder, bash; PWLEN bytes of password follow, 0 = none)
 *   account passwd NAME PWLEN                (PWLEN bytes of password follow)       account del NAME 0|1  (1: the home folder too)
 *   account admin NAME 0|1                   (in the sudo / admin group or not)
 *   group add NAME      group del NAME       group member GROUP NAME 0|1
 *   power restart                                (systemctl reboot; refused while an apt job runs)
 *   apt update|upgrade|full-upgrade|autoremove    (apt-get, no other word and no package name is accepted: the job runs on its own, as its own session,
 *                                                  and writes SRV_APT_LOG: "== start PID VERB", apt's output, "== exit N"; the reply `ok` only says it started)
 * Only people with a number from SRV_UID_MIN up, and groups from SRV_GID_MIN up (or the SRV_GROUPS of the system), are touched; the one who
 * logged in (SUDO_USER) is never deleted or taken out of the administrators, and the last administrator stays.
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
#include "../src/lang.h"

#define SRV_HELLO "mellagui-server"
#define SRV_GUARD_S 60
#define SRV_MAX_FILE (1 << 20)
#define SRV_APT_LOG "/var/log/mellagui-server-apt.log"
#define SRV_DROPIN_SSH "/etc/ssh/sshd_config.d/00-mellagui.conf"

static const char *const SRV_PLACES[] = {
    "/etc/ssh/sshd_config", "/etc/ssh/sshd_config.d", "/etc/apache2", "/etc/nginx", "/etc/caddy", "/etc/lighttpd", "/etc/php", "/etc/mysql",
    "/etc/postgresql", "/etc/redis", "/etc/postfix", "/etc/aliases", "/etc/dovecot", "/etc/samba", "/etc/exports", "/etc/ufw", "/etc/default/ufw",
    "/etc/nftables.conf", "/etc/fail2ban", "/etc/docker/daemon.json", "/etc/systemd/resolved.conf", "/etc/systemd/resolved.conf.d", "/etc/bind", "/etc/unbound", "/etc/dnsmasq.conf",
    "/etc/netplan", "/etc/NetworkManager", "/etc/systemd/network", "/etc/wireguard", "/etc/openvpn", "/etc/systemd/timesyncd.conf", "/etc/systemd/timesyncd.conf.d", "/etc/chrony",
    "/etc/crontab", "/etc/cron.d", "/etc/fstab", "/etc/apt/apt.conf.d", "/etc/cups", "/etc/jellyfin", "/etc/minidlna.conf", "/etc/bluetooth/main.conf",
};

#define SRV_UID_MIN 1000
#define SRV_UID_MAX 60000
#define SRV_PW_MAX 200

/* Groups of the system whose members may be changed (the people's own groups, from SRV_UID_MIN up, always may). */
static const char *const SRV_GROUPS[] = { "sudo", "admin", "adm", "docker", "www-data", "sambashare", "video", "audio", "plugdev", "dialout", "cdrom", "lxd",
                                          "input", "render", "netdev", "bluetooth", "lpadmin", "scanner", "kvm", "libvirt", "ssl-cert" };

/* A user or group name as useradd accepts it (and no more): a lower case letter or _, then letters, digits, _ and -. */
static inline bool srv_name_ok(const char *n)
{
    size_t l = strlen(n);
    if (!l || l > 32 || !((n[0] >= 'a' && n[0] <= 'z') || n[0] == '_'))
        return false;
    for (const char *c = n; *c; c++)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '_' || *c == '-'))
            return false;
    return true;
}

/* The full name that goes to /etc/passwd: no ':' , ',' or control character (they would make another field), at most 60 bytes. */
static inline bool srv_gecos_ok(const char *s)
{
    if (strlen(s) > 60)
        return false;
    for (const char *c = s; *c; c++)
        if (*c == ':' || *c == ',' || *c == '=' || (unsigned char)*c < ' ' || *c == 127)
            return false;
    return true;
}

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

/* A timer unit (what the Schedule page turns on and off). */
static inline bool srv_timer_ok(const char *u)
{
    size_t l = strlen(u);
    if (l <= 6 || l > 100 || strcmp(u + l - 6, ".timer") || u[0] == '-')
        return false;
    for (const char *c = u; *c; c++)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || strchr("-_.@\\:", *c)))
            return false;
    return true;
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
    } else if (!strcmp(path, "/etc/exports")) {
        SRV_APPLY(0, "exportfs", "-ra");                                /* (no check without trying it: a line it will not take fails here and the old file is back) */
    } else if (!strcmp(path, "/etc/fstab")) {
        SRV_CHECK("findmnt", "--verify");                               /* (errors give 1; warnings alone, e.g. a disk that is away, do not) */
        SRV_APPLY(0, "systemctl", "daemon-reload");                     /* (systemd makes its mount units from it) */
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
    } else if (srv_below(path, "/etc/systemd/resolved.conf") || srv_below(path, "/etc/systemd/resolved.conf.d")) {
        SRV_APPLY(0, "systemctl", "try-restart", "systemd-resolved.service");
        r->guard = true;                                                /* (a wrong DNS cuts the machine off from every name) */
    } else if (srv_below(path, "/etc/systemd/timesyncd.conf") || srv_below(path, "/etc/systemd/timesyncd.conf.d")) {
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
