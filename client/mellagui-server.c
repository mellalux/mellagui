/*
 * mellagui-server - the server's settings in one window, laid out like a server app: a sidebar with the machine, its accounts and the services
 * found on it, and a page for each.
 *
 *   mellagui-server              the window
 *   mellagui-server --selftest
 *
 * SERVER    the machine (Overview / Storage / Network), Alerts (failed services, a restart that is due, updates, a disk that is nearly full,
 *           errors in the journal since boot), Logs (the journal: all / warnings / errors, this boot / the last hour / today, a search) and
 *           Stats (CPU, memory and network over the last five minutes)
 * ACCOUNTS  Users and Groups (/etc/passwd and /etc/group; the system accounts on request)
 * SERVICES  the well known services this machine has (SSH, websites, databases, mail, file sharing, the firewall ...): a page with an on / off
 *           switch (systemctl enable --now / disable --now; turning one off asks first), what systemd says of it, the ports it should listen on,
 *           its settings files (a click opens them in the editor or the file manager) and the last lines of its journal
 * ADVANCED  All Services: every service unit; a click opens the same page for it
 *
 * The sidebar and the pages have scroll bars; lines of a log that are too long are read with the bar under them (or Left / Right, Shift+wheel,
 * a sideways wheel).
 *
 * Stage 1 needs no root: the switch asks systemd with --no-ask-password, so without the rights polkit gives it shows systemd's refusal and the
 * command to type in a terminal. Programs run in the background with a time limit, in two lanes (systemctl, journalctl): the window never waits
 * for one, and a slow read of a big journal does not hold up the services.
 * $MELLAGUI_SYSTEMCTL / $MELLAGUI_JOURNALCTL name other programs and $MELLAGUI_SYS_ROOT is put before every file this program reads (the
 * tests); $MELLAGUI_SERVER_DUMP=FILE writes what is shown after every paint.
 */
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <ifaddrs.h>
#include <limits.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/epoll.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "font.h"
#include "json.h"
#include "keymap.h"
#include "metrics.h"
#include "protocol.h"
#include "sysinfo.h"
#include "theme.h"
#include "uikit.h"
#include "util.h"
#include "wlc.h"
#include "wlcard.h"
#include "wlclip.h"
#include "wlsbar.h"
#include "wltext.h"
#include "wlwin.h"

#define SIDE_W 240
#define LOG_TIME_W (15 * LM_FONT_W)      /* the columns of a journal line before its text: the time ... */
#define LOG_SRC_W 150                   /* ... and who said it; these stay while the text scrolls sideways */
#define HSTEP 8                         /* columns a press of Left / Right or a notch of a sideways wheel moves */
#define HEAD_H 78
#define TOOLS_H 40                      /* the Logs page's row of filters under the header */
#define STATUS_H 24
#define PAD 22
#define ROW_H 24
#define SIDE_ROW 28
#define SIDE_HEAD 26
#define MAX_UNITS 4096
#define MAX_LOG 3000
#define MAX_ULOG 60
#define STAT_N 300                      /* five minutes, one sample a second */
#define MAX_HITS 600
#define MAX_ENTRIES 40
#define MAX_UNITS_PER 6
#define MAX_SIDE 64
#define MAX_USERS 512
#define MAX_GROUPS 512
#define MAX_MOUNTS 32
#define MAX_IFS 16
#define MAX_JOBS 24
#define REFRESH_MS 5000

#define COL_BG (lm_theme.background)
#define COL_SIDE (lm_theme.bar)
#define COL_CARD (lm_theme.card)
#define COL_TEXT (lm_theme.text_soft)
#define COL_BRIGHT (lm_theme.text_bright)
#define COL_DIM (lm_theme.text_dim)
#define COL_SEL (lm_theme.button_hover)
#define COL_LINE (lm_theme.divider)

/* ---- the catalogue of the services this program knows ------------------------------------------------------------------------- */

struct known {
    const char *title, *abbr;
    const char *units;                  /* unit names or patterns, by preference, blank separated */
    const char *configs;                /* settings files and folders, blank separated (the ones that exist are shown) */
    const char *blurb;
    int ports[4];                       /* TCP ports it listens on when it is on (0 = none) */
    int hue;                            /* the colour of its icon (hue_of) */
};

static const struct known KNOWN[] = {
    { "Remote Login (SSH)", "SSH", "ssh.socket ssh.service sshd.service", "/etc/ssh/sshd_config /etc/ssh/sshd_config.d",
      "People log in to this machine over the network with ssh, and copy files with scp and sftp.", { 22 }, 0 },
    { "Websites", "Web", "apache2.service nginx.service caddy.service lighttpd.service httpd.service",
      "/etc/apache2/apache2.conf /etc/apache2/sites-enabled /etc/nginx/nginx.conf /etc/nginx/sites-enabled /etc/caddy/Caddyfile /etc/lighttpd/lighttpd.conf",
      "Serves web pages and web applications.", { 80, 443 }, 1 },
    { "PHP", "PHP", "php*-fpm.service", "/etc/php", "Runs the PHP programs of the websites (the FastCGI process manager).", { 0 }, 2 },
    { "Databases", "DB", "mariadb.service mysql.service postgresql.service postgresql@*.service mongod.service redis-server.service",
      "/etc/mysql/my.cnf /etc/mysql/mariadb.conf.d /etc/postgresql /etc/redis/redis.conf", "Keeps the data of the websites and programs (SQL servers, Redis).",
      { 3306, 5432, 6379, 27017 }, 3 },
    { "Mail", "Mail", "postfix.service exim4.service", "/etc/postfix/main.cf /etc/postfix/master.cf /etc/aliases", "Sends and receives e-mail (SMTP).",
      { 25, 587, 465 }, 4 },
    { "Mailboxes", "IMAP", "dovecot.service", "/etc/dovecot/dovecot.conf /etc/dovecot/conf.d", "Lets mail programs read the mailboxes on this machine (IMAP, POP3).",
      { 143, 993, 110, 995 }, 5 },
    { "File Sharing", "SMB", "smbd.service nmbd.service nfs-server.service", "/etc/samba/smb.conf /etc/exports",
      "Shares folders with Windows, macOS and Linux computers (SMB, NFS).", { 445, 139, 2049 }, 6 },
    { "Firewall", "FW", "ufw.service firewalld.service nftables.service", "/etc/ufw/ufw.conf /etc/default/ufw /etc/ufw/user.rules /etc/nftables.conf",
      "Decides which connections from the network may reach this machine.", { 0 }, 7 },
    { "Intrusion Protection", "F2B", "fail2ban.service", "/etc/fail2ban/jail.local /etc/fail2ban/jail.conf /etc/fail2ban/jail.d",
      "Bans the addresses that keep failing to log in (fail2ban).", { 0 }, 8 },
    { "Containers", "Box", "docker.service containerd.service snap.lxd.daemon.service lxd.service podman.service", "/etc/docker/daemon.json",
      "Runs programs in containers (Docker, LXD).", { 0 }, 9 },
    { "DNS", "DNS", "systemd-resolved.service named.service bind9.service unbound.service dnsmasq.service",
      "/etc/systemd/resolved.conf /etc/bind/named.conf /etc/unbound/unbound.conf /etc/dnsmasq.conf",
      "Turns names into addresses for this machine (and for others, with a DNS server).", { 53 }, 10 },
    { "Network", "Net", "NetworkManager.service systemd-networkd.service", "/etc/netplan /etc/NetworkManager/NetworkManager.conf /etc/systemd/network",
      "Brings up the network interfaces and gives them their addresses.", { 0 }, 11 },
    { "VPN", "VPN", "wg-quick@*.service openvpn.service openvpn@*.service openvpn-server@*.service tailscaled.service", "/etc/wireguard /etc/openvpn",
      "Joins this machine to a private network over the internet (WireGuard, OpenVPN, Tailscale).", { 1194 }, 0 },
    { "Time", "Time", "systemd-timesyncd.service chrony.service chronyd.service ntpsec.service ntp.service", "/etc/systemd/timesyncd.conf /etc/chrony/chrony.conf",
      "Keeps the clock right with time servers on the network.", { 0 }, 1 },
    { "Scheduled Tasks", "Cron", "cron.service crond.service anacron.service", "/etc/crontab /etc/cron.d", "Runs commands at set times (cron).", { 0 }, 2 },
    { "Software Updates", "Upd", "unattended-upgrades.service", "/etc/apt/apt.conf.d/50unattended-upgrades /etc/apt/apt.conf.d/20auto-upgrades",
      "Installs the security updates by itself.", { 0 }, 3 },
    { "Printing", "Prt", "cups.service snap.cups.cupsd.service", "/etc/cups/cupsd.conf", "Shares printers with the network (CUPS).", { 631 }, 4 },
    { "Media Server", "Med", "jellyfin.service plexmediaserver.service minidlna.service", "/etc/jellyfin /etc/minidlna.conf",
      "Plays films and music to the televisions and phones of the house.", { 8096, 32400, 8200 }, 5 },
    { "Bluetooth", "BT", "bluetooth.service", "/etc/bluetooth/main.conf", "Talks to Bluetooth devices.", { 0 }, 6 },
};
#define N_KNOWN ((int)(sizeof(KNOWN) / sizeof(KNOWN[0])))

static uint32_t hue_of(int i)
{
    switch (((i % 12) + 12) % 12) {
    case 0: return lm_theme.icon_terminal;
    case 1: return lm_theme.icon_web;
    case 2: return lm_theme.icon_images;
    case 3: return lm_theme.icon_files;
    case 4: return lm_theme.icon_bell;
    case 5: return lm_theme.icon_camera;
    case 6: return lm_theme.icon_monitor;
    case 7: return lm_theme.icon_record;
    case 8: return lm_theme.icon_display;
    case 9: return lm_theme.icon_cctv;
    case 10: return lm_theme.icon_launcher;
    default: return lm_theme.icon_cube;
    }
}

/* ---- data ------------------------------------------------------------------------------------------------------------------ */

enum { LANE_SYSTEMD, LANE_JOURNAL, N_LANES };
#define FILES_MS 30000                  /* the list of installed units is slow to make: less often than the loaded ones */

struct unit {
    char name[100];
    char load[16], active[16], sub[24], file[20];       /* file: enabled / disabled / static / masked ... ("" = not known) */
    char desc[128];
};

struct ufile {
    char name[100], state[20];
};

struct entry {
    const struct known *k;              /* NULL: one unit opened from All Services or an alert */
    char title[100], abbr[8];
    char units[MAX_UNITS_PER][100];
    int nunits, primary;
    uint32_t hue;
};

struct logline {
    long long t;                        /* microseconds since 1970 */
    int pri;                            /* 0 emergency .. 7 debug */
    char src[40];
    char *msg;
};

struct user {
    char name[40], gecos[80], home[120], shell[64], groups[200];
    unsigned uid, gid;
    bool admin;
};

struct group {
    char name[40], members[300];
    unsigned gid;
};

struct mount {
    char dev[80], dir[120], type[16];
    unsigned long long total, avail;
};

struct netif {
    char name[24], mac[24], state[16], addr4[64], addr6[200];
    int speed;
    bool up;
};

struct show {                           /* systemctl show UNIT */
    char unit[100], active[16], sub[24], file[20], since[64], path[200], desc[128];
    long pid;
    long long mem;                      /* bytes, -1 unknown */
    int restarts;
    bool valid;
};

enum page { P_HOST, P_ALERTS, P_LOGS, P_STATS, P_USERS, P_GROUPS, P_SERVICE, P_SVCS };
static const char *const PAGE_NAMES[] = { "host", "alerts", "logs", "stats", "users", "groups", "service", "all" };

enum side_kind { S_HEAD, S_PAGE, S_ENTRY };
struct side_item {
    enum side_kind kind;
    enum page page;
    int entry;
    char label[100];
};

enum jkind { J_FILES, J_UNITS, J_SHOW, J_ULOG, J_LOG, J_ERRS, J_ACTION };
struct job {
    enum jkind kind;
    char *argv[24];
    char tag[128];
    int timeout_ms;
};

enum hit_kind {
    H_NONE, H_SIDE, H_TAB, H_SWITCH, H_USWITCH, H_FILE, H_OPEN_LOGS, H_ALERT, H_LOGPRI, H_LOGTIME, H_SEARCH, H_UNIT_CLEAR, H_ALLROW, H_SYSTEM,
    H_RELOAD, H_LINE
};
struct hit {
    int x, y, w, h;
    enum hit_kind kind;
    int arg;
};

enum alert_kind { A_FAILED, A_REBOOT, A_UPDATES, A_DISK, A_ERRORS, A_NONE };
struct alert {
    enum alert_kind kind;
    int arg;
    char title[160], detail[200];
};

struct app {
    struct wlwin win;
    struct wlclip clip;
    /* the services */
    struct unit *u;
    int nu;
    struct ufile *uf;
    int nuf;
    bool units_ready;
    struct entry ent[MAX_ENTRIES];
    int nent;
    struct entry gen;                   /* the page of one unit */
    struct side_item side[MAX_SIDE];
    int nside, side_top;
    /* what is shown */
    enum page page;
    int cur;                            /* the entry of P_SERVICE (-1 = gen) */
    int host_tab;                       /* 0 overview, 1 storage, 2 network */
    int scroll, content_h;              /* the content, in pixels */
    int hx;                             /* a log: the first column of the text that shows */
    int lmax, umax;                     /* the longest text of the journal's lines shown / of the page's recent log, in columns */
    bool side_drag, hb_drag;            /* the thumb of the sidebar's / the sideways bar is held */
    bool show_system;                   /* users / groups: the system accounts too */
    char all_filter[64];
    /* the page of one service */
    struct show show;
    char **ulog;
    int nulog;
    char ulog_for[100];
    unsigned char ports[65536 / 8];     /* TCP ports somebody listens on */
    bool action_busy;
    /* the journal */
    struct logline *log;
    int nlog;
    int log_pri;                        /* 0 all, 1 warnings and worse, 2 errors and worse */
    int log_time;                       /* 0 this boot, 1 the last hour, 2 today */
    char log_unit[100];                 /* only this unit's lines ("" = every line) */
    char search[96];
    bool sfocus;
    int *lshown, nlshown;
    bool log_loading;
    int errs;                           /* error lines in the journal since boot (-1 unknown) */
    /* the machine */
    char host[64], os[80], kernel[64], model[120], cpu_model[80];
    int ncores;
    long mem_total_kb, mem_avail_kb, swap_total_kb, swap_free_kb;
    long uptime_s;
    double load[3];
    struct lm_cpu_times cpu_prev;
    unsigned long long rx_prev, tx_prev;
    int st_cpu[STAT_N], st_mem[STAT_N];
    double st_rx[STAT_N], st_tx[STAT_N];          /* bytes a second */
    int nst;
    int updates, security;              /* -1 unknown */
    bool reboot;
    char reboot_pkgs[200];
    struct mount mnt[MAX_MOUNTS];
    int nmnt;
    struct netif nif[MAX_IFS];
    int nnif;
    struct user users[MAX_USERS];
    int nusers;
    struct group groups[MAX_GROUPS];
    int ngroups;
    struct alert alerts[64];
    int nalerts;
    /* the programs that run in the background */
    struct job q[MAX_JOBS];
    int nq;
    struct lane {
        struct job run;
        pid_t pid;                      /* > 0 while a program runs */
        int fd;
        char *buf;
        size_t len, cap;
        long long t0;
    } lane[N_LANES];
    int epfd;                           /* readable when a lane's pipe is */
    long long next_files;
    /* input and the picture */
    struct hit hits[MAX_HITS];
    int nhits;
    int hover;                          /* index into hits, -1 none */
    int clip_top, clip_bottom;          /* hits of the content are cut to this band */
    double px, py;
    bool sb_drag;
    int sb_grab;
    int confirm;                        /* 0 none, 1 turn off a unit of the page ... */
    int confirm_unit;                   /* ... this one */
    int card_hover, card_down;
    char msg[300];
    long long msg_until, next_refresh, next_sample, next_errs, next_page;
};

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void msg(struct app *a, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void msg(struct app *a, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(a->msg, sizeof(a->msg), fmt, ap);
    va_end(ap);
    a->msg_until = now_ms() + 9000;
    a->win.redraw = true;
}

static const char *prog(const char *env, const char *def)
{
    const char *e = getenv(env);
    return e && *e ? e : def;
}

/* A file of the machine, with $MELLAGUI_SYS_ROOT before it. */
static const char *sys_path(const char *path, char *out, size_t n)
{
    const char *root = getenv("MELLAGUI_SYS_ROOT");
    snprintf(out, n, "%s%s", root ? root : "", path);
    return out;
}

static ssize_t slurp(const char *path, char *buf, size_t n)
{
    char p[PATH_MAX];
    int fd = open(sys_path(path, p, sizeof(p)), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        buf[0] = 0;
        return -1;
    }
    size_t len = 0;
    while (len + 1 < n) {
        ssize_t k = read(fd, buf + len, n - 1 - len);
        if (k <= 0)
            break;
        len += (size_t)k;
    }
    close(fd);
    buf[len] = 0;
    return (ssize_t)len;
}

static bool exists(const char *path)
{
    char p[PATH_MAX];
    return access(sys_path(path, p, sizeof(p)), F_OK) == 0;
}

static bool is_dir(const char *path)
{
    char p[PATH_MAX];
    struct stat st;
    return stat(sys_path(path, p, sizeof(p)), &st) == 0 && S_ISDIR(st.st_mode);
}

static bool contains_ci(const char *hay, const char *needle)
{
    if (!needle[0])
        return true;
    return strcasestr(hay, needle) != NULL;
}

static void human_bytes(double b, char *out, size_t n)
{
    const char *u[] = { "B", "KB", "MB", "GB", "TB", "PB" };
    int i = 0;
    while (b >= 1000 && i < 5) {
        b /= 1024;
        i++;
    }
    if (i == 0)
        snprintf(out, n, "%.0f %s", b, u[i]);
    else
        snprintf(out, n, b < 10 ? "%.1f %s" : "%.0f %s", b, u[i]);
}

/* Splits the next blank separated word off *s into out; false at the end. */
static bool next_word(const char **s, char *out, size_t n)
{
    const char *p = *s;
    while (*p == ' ' || *p == '\t')
        p++;
    if (!*p)
        return false;
    size_t l = strcspn(p, " \t\n");
    snprintf(out, n, "%.*s", (int)LM_MIN(l, n - 1), p);
    *s = p + l;
    return true;
}

/* ---- parsers (the selftest checks them) ----------------------------------------------------------------------------------- */

/* One line of `systemctl list-units --plain --no-legend --full`: UNIT LOAD ACTIVE SUB DESCRIPTION... (a leading bullet of a failed unit is
 * skipped). */
static bool parse_unit_line(const char *line, struct unit *u)
{
    memset(u, 0, sizeof(*u));
    const char *s = line;
    while (*s == ' ' || (unsigned char)*s >= 0x80)                     /* ("●" before a failed one, without --plain) */
        s++;
    char w[4][100];
    for (int i = 0; i < 4; i++)
        if (!next_word(&s, w[i], sizeof(w[i])))
            return false;
    if (!strchr(w[0], '.') || !strcmp(w[0], "UNIT"))
        return false;
    snprintf(u->name, sizeof(u->name), "%s", w[0]);
    snprintf(u->load, sizeof(u->load), "%.15s", w[1]);
    snprintf(u->active, sizeof(u->active), "%.15s", w[2]);
    snprintf(u->sub, sizeof(u->sub), "%.23s", w[3]);
    while (*s == ' ' || *s == '\t')
        s++;
    snprintf(u->desc, sizeof(u->desc), "%.*s", (int)strcspn(s, "\n"), s);
    return true;
}

/* One line of `systemctl list-unit-files --no-legend`: UNIT STATE [PRESET]. */
static bool parse_file_line(const char *line, struct ufile *f)
{
    const char *s = line;
    char w[2][100];
    if (!next_word(&s, w[0], sizeof(w[0])) || !next_word(&s, w[1], sizeof(w[1])) || !strchr(w[0], '.'))
        return false;
    snprintf(f->name, sizeof(f->name), "%s", w[0]);
    snprintf(f->state, sizeof(f->state), "%.19s", w[1]);
    return true;
}

/* `systemctl show UNIT -p ...`: KEY=VALUE lines. */
static void parse_show(const char *text, struct show *s)
{
    memset(s, 0, sizeof(*s));
    s->mem = -1;
    for (const char *p = text; *p;) {
        size_t l = strcspn(p, "\n");
        char line[400];
        snprintf(line, sizeof(line), "%.*s", (int)LM_MIN(l, sizeof(line) - 1), p);
        p += l + (p[l] ? 1 : 0);
        char *eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq = 0;
        const char *k = line, *v = eq + 1;
        if (!strcmp(k, "Id"))
            snprintf(s->unit, sizeof(s->unit), "%s", v);
        else if (!strcmp(k, "ActiveState"))
            snprintf(s->active, sizeof(s->active), "%s", v);
        else if (!strcmp(k, "SubState"))
            snprintf(s->sub, sizeof(s->sub), "%s", v);
        else if (!strcmp(k, "UnitFileState"))
            snprintf(s->file, sizeof(s->file), "%s", v);
        else if (!strcmp(k, "ActiveEnterTimestamp"))
            snprintf(s->since, sizeof(s->since), "%s", v);
        else if (!strcmp(k, "FragmentPath"))
            snprintf(s->path, sizeof(s->path), "%s", v);
        else if (!strcmp(k, "Description"))
            snprintf(s->desc, sizeof(s->desc), "%s", v);
        else if (!strcmp(k, "MainPID"))
            s->pid = atol(v);
        else if (!strcmp(k, "NRestarts"))
            s->restarts = atoi(v);
        else if (!strcmp(k, "MemoryCurrent"))
            s->mem = isdigit((unsigned char)v[0]) ? atoll(v) : -1;
    }
    s->valid = s->unit[0] != 0;
}

/* One line of `journalctl -o json`. */
static bool parse_log_json(const char *line, struct logline *out)
{
    struct json *j = json_parse(line);
    if (!j)
        return false;
    memset(out, 0, sizeof(*out));
    out->t = atoll(json_str(j, "__REALTIME_TIMESTAMP", "0"));
    out->pri = atoi(json_str(j, "PRIORITY", "6"));
    const char *src = json_str(j, "SYSLOG_IDENTIFIER", NULL);
    if (!src)
        src = json_str(j, "_COMM", NULL);
    if (!src)
        src = json_str(j, "_SYSTEMD_UNIT", "kernel");
    snprintf(out->src, sizeof(out->src), "%s", src);
    struct json *m = json_get(j, "MESSAGE");
    if (m && m->type == JSON_STR) {
        out->msg = strdup(m->str);
    } else if (m && m->type == JSON_ARR) {                              /* bytes that are not text: shown with the odd ones as dots */
        size_t n = 0;
        for (struct json *c = m->child; c; c = c->next)
            n++;
        out->msg = malloc(n + 1);
        if (out->msg) {
            size_t i = 0;
            for (struct json *c = m->child; c; c = c->next) {
                int b = (int)c->num;
                out->msg[i++] = b >= 32 && b < 127 ? (char)b : '.';
            }
            out->msg[i] = 0;
        }
    } else {
        out->msg = strdup("");
    }
    for (char *c = out->msg; c && *c; c++)                              /* one line on the screen */
        if (*c == '\n' || *c == '\t' || *c == '\r')
            *c = ' ';
    json_free(j);
    return out->msg != NULL;
}

/* /var/lib/update-notifier/updates-available: "N updates can be applied immediately." and "M of these updates are standard security
 * updates." (-1 = the file does not say). */
static void parse_updates(const char *text, int *updates, int *security)
{
    *updates = *security = -1;
    for (const char *p = text; *p;) {
        size_t l = strcspn(p, "\n");
        char line[300];
        snprintf(line, sizeof(line), "%.*s", (int)LM_MIN(l, sizeof(line) - 1), p);
        p += l + (p[l] ? 1 : 0);
        int n;
        if (strstr(line, "can be applied immediately") && sscanf(line, "%d", &n) == 1)
            *updates = n;
        else if (strstr(line, "security update") && sscanf(line, "%d", &n) == 1)
            *security = n;
    }
}

/* /proc/net/tcp or tcp6: the ports in the LISTEN state (0A) into the bitmap. Returns how many lines were listening. */
static int parse_listen(const char *text, unsigned char *bits)
{
    int n = 0;
    for (const char *p = text; *p;) {
        size_t l = strcspn(p, "\n");
        char line[400];
        snprintf(line, sizeof(line), "%.*s", (int)LM_MIN(l, sizeof(line) - 1), p);
        p += l + (p[l] ? 1 : 0);
        char local[80], remote[80], st[8];
        if (sscanf(line, " %*d: %79s %79s %7s", local, remote, st) != 3 || strcmp(st, "0A"))
            continue;
        char *colon = strrchr(local, ':');
        if (!colon)
            continue;
        unsigned port = (unsigned)strtoul(colon + 1, NULL, 16);
        if (port < 65536) {
            bits[port / 8] |= (unsigned char)(1u << (port % 8));
            n++;
        }
    }
    return n;
}

static bool port_open(const struct app *a, int port)
{
    return port > 0 && port < 65536 && (a->ports[port / 8] & (1u << (port % 8)));
}

/* ---- the units -------------------------------------------------------------------------------------------------------------- */

static int cmp_unit(const void *x, const void *y)
{
    return strcmp(((const struct unit *)x)->name, ((const struct unit *)y)->name);
}

static int cmp_ufile(const void *x, const void *y)
{
    return strcmp(((const struct ufile *)x)->name, ((const struct ufile *)y)->name);
}

static struct unit *find_unit(const struct app *a, const char *name)
{
    struct unit key;
    snprintf(key.name, sizeof(key.name), "%s", name);
    return a->nu ? bsearch(&key, a->u, (size_t)a->nu, sizeof(*a->u), cmp_unit) : NULL;
}

static bool unit_on(const struct unit *u)
{
    return u && (!strcmp(u->active, "active") || !strcmp(u->active, "reloading") || !strcmp(u->active, "activating"));
}

static bool unit_failed(const struct unit *u)
{
    return u && !strcmp(u->active, "failed");
}

/* Is the unit a real one that can be shown (not a template, an alias or a name systemd does not find)? */
static bool unit_usable(const struct unit *u)
{
    return strstr(u->name, "@.") == NULL && strcmp(u->file, "alias") && strcmp(u->load, "not-found");
}

/* The entries of KNOWN that this machine has: their units, and the one the switch works on (enabled or running first). */
static void detect_entries(struct app *a)
{
    int old_cur = a->cur;
    char old_title[100] = "";
    if (a->page == P_SERVICE && old_cur >= 0 && old_cur < a->nent)
        snprintf(old_title, sizeof(old_title), "%s", a->ent[old_cur].title);
    a->nent = 0;
    for (int k = 0; k < N_KNOWN && a->nent < MAX_ENTRIES; k++) {
        struct entry *e = &a->ent[a->nent];
        memset(e, 0, sizeof(*e));
        e->k = &KNOWN[k];
        const char *s = KNOWN[k].units;
        char pat[100];
        while (next_word(&s, pat, sizeof(pat)) && e->nunits < MAX_UNITS_PER)
            for (int i = 0; i < a->nu && e->nunits < MAX_UNITS_PER; i++) {
                const struct unit *u = &a->u[i];
                if (!unit_usable(u) || fnmatch(pat, u->name, 0) != 0)
                    continue;
                bool dup = false;
                for (int j = 0; j < e->nunits; j++)
                    dup |= !strcmp(e->units[j], u->name);
                if (!dup)
                    snprintf(e->units[e->nunits++], sizeof(e->units[0]), "%s", u->name);
            }
        if (!e->nunits)
            continue;
        e->primary = 0;
        for (int j = 0; j < e->nunits; j++) {
            const struct unit *u = find_unit(a, e->units[j]);
            if (u && (!strcmp(u->file, "enabled") || unit_on(u))) {
                e->primary = j;
                break;
            }
        }
        snprintf(e->title, sizeof(e->title), "%s", KNOWN[k].title);
        snprintf(e->abbr, sizeof(e->abbr), "%s", KNOWN[k].abbr);
        e->hue = hue_of(KNOWN[k].hue);
        a->nent++;
    }
    if (old_title[0]) {                                                 /* the page stays on the same service */
        a->cur = -1;
        for (int i = 0; i < a->nent; i++)
            if (!strcmp(a->ent[i].title, old_title))
                a->cur = i;
        if (a->cur < 0) {
            a->page = P_HOST;
            a->cur = 0;
        }
    }
}

static const struct entry *cur_entry(const struct app *a)
{
    if (a->cur < 0)
        return &a->gen;
    return a->cur < a->nent ? &a->ent[a->cur] : NULL;
}

/* 1 on, 0 off, -1 failed (any of its units failed and none is on). */
static int entry_state(const struct app *a, const struct entry *e)
{
    bool on = false, failed = false;
    for (int j = 0; j < e->nunits; j++) {
        const struct unit *u = find_unit(a, e->units[j]);
        on |= unit_on(u);
        failed |= unit_failed(u);
    }
    return on ? 1 : failed ? -1 : 0;
}

/* ---- the sidebar ----------------------------------------------------------------------------------------------------------- */

static void side_add(struct app *a, enum side_kind kind, enum page page, int entry, const char *label)
{
    if (a->nside >= MAX_SIDE)
        return;
    struct side_item *s = &a->side[a->nside++];
    s->kind = kind;
    s->page = page;
    s->entry = entry;
    snprintf(s->label, sizeof(s->label), "%s", label);
}

static void side_build(struct app *a)
{
    a->nside = 0;
    side_add(a, S_HEAD, P_HOST, 0, "SERVER");
    side_add(a, S_PAGE, P_HOST, 0, a->host[0] ? a->host : "This server");
    side_add(a, S_PAGE, P_ALERTS, 0, "Alerts");
    side_add(a, S_PAGE, P_LOGS, 0, "Logs");
    side_add(a, S_PAGE, P_STATS, 0, "Stats");
    side_add(a, S_HEAD, P_USERS, 0, "ACCOUNTS");
    side_add(a, S_PAGE, P_USERS, 0, "Users");
    side_add(a, S_PAGE, P_GROUPS, 0, "Groups");
    side_add(a, S_HEAD, P_SERVICE, 0, "SERVICES");
    for (int i = 0; i < a->nent; i++)
        side_add(a, S_ENTRY, P_SERVICE, i, a->ent[i].title);
    if (!a->nent)
        side_add(a, S_HEAD, P_SERVICE, 0, a->units_ready ? "  (none found)" : "  (looking ...)");
    side_add(a, S_HEAD, P_SVCS, 0, "ADVANCED");
    side_add(a, S_PAGE, P_SVCS, 0, "All Services");
}

static int side_item_h(const struct side_item *s)
{
    return s->kind == S_HEAD ? SIDE_HEAD : SIDE_ROW;
}

static int side_total_h(const struct app *a)
{
    int h = 8;
    for (int i = 0; i < a->nside; i++)
        h += side_item_h(&a->side[i]);
    return h + 8;
}

static bool side_is_here(const struct app *a, const struct side_item *s)
{
    if (s->kind == S_HEAD)
        return false;
    if (s->kind == S_ENTRY)
        return a->page == P_SERVICE && a->cur == s->entry;
    if (s->page == P_SVCS)
        return a->page == P_SVCS || (a->page == P_SERVICE && a->cur < 0);
    return a->page == s->page;
}

/* ---- the programs that run in the background ------------------------------------------------------------------------------ */

static void job_free(struct job *j)
{
    for (int i = 0; j->argv[i]; i++) {
        free(j->argv[i]);
        j->argv[i] = NULL;
    }
}

/* Puts a program in the queue (argv ends with NULL); a program of the same kind and tag that is waiting already is not queued twice. */
static void job_addv(struct app *a, enum jkind kind, const char *tag, int timeout_ms, const char *const *argv)
{
    for (int i = 0; i < a->nq; i++)
        if (a->q[i].kind == kind && !strcmp(a->q[i].tag, tag))
            return;
    if (a->nq >= MAX_JOBS)
        return;
    struct job *j = &a->q[a->nq++];
    memset(j, 0, sizeof(*j));
    j->kind = kind;
    j->timeout_ms = timeout_ms;
    snprintf(j->tag, sizeof(j->tag), "%s", tag);
    for (int n = 0; argv[n] && n < 23; n++)
        j->argv[n] = strdup(argv[n]);
}

#define JOB(a, kind, tag, ms, ...) job_addv(a, kind, tag, ms, (const char *const[]){ __VA_ARGS__, NULL })

static int lane_of(enum jkind kind)
{
    return kind == J_ULOG || kind == J_LOG || kind == J_ERRS ? LANE_JOURNAL : LANE_SYSTEMD;
}

static bool job_waiting(const struct app *a, enum jkind kind)
{
    const struct lane *l = &a->lane[lane_of(kind)];
    if (l->pid > 0 && l->run.kind == kind)
        return true;
    for (int i = 0; i < a->nq; i++)
        if (a->q[i].kind == kind)
            return true;
    return false;
}

static void lane_kill(struct lane *l)
{
    if (l->pid <= 0)
        return;
    kill(-l->pid, SIGKILL);
    kill(l->pid, SIGKILL);
    waitpid(l->pid, NULL, 0);
    close(l->fd);
    l->pid = 0;
    job_free(&l->run);
}

/* Forgets the jobs of a kind, waiting and running: what they would say is not wanted any more (another page, another filter). */
static void job_cancel(struct app *a, enum jkind kind)
{
    for (int i = 0; i < a->nq;)
        if (a->q[i].kind == kind) {
            job_free(&a->q[i]);
            memmove(&a->q[i], &a->q[i + 1], (size_t)(--a->nq - i) * sizeof(a->q[0]));
        } else {
            i++;
        }
    struct lane *l = &a->lane[lane_of(kind)];
    if (l->pid > 0 && l->run.kind == kind)
        lane_kill(l);
}

/* Starts the next waiting program of every free lane; the count of errors (nobody waits for it) goes last. */
static void job_start(struct app *a)
{
    for (int n = 0; n < N_LANES; n++) {
        struct lane *l = &a->lane[n];
        if (l->pid > 0)
            continue;
        int pick = -1;
        for (int i = 0; i < a->nq; i++)
            if (lane_of(a->q[i].kind) == n && (pick < 0 || (a->q[pick].kind == J_ERRS && a->q[i].kind != J_ERRS)))
                pick = i;
        if (pick < 0)
            continue;
        l->run = a->q[pick];
        memmove(&a->q[pick], &a->q[pick + 1], (size_t)(--a->nq - pick) * sizeof(a->q[0]));
        if (!l->buf) {
            l->cap = 65536;
            l->buf = malloc(l->cap);
        }
        int po[2];
        if (!l->buf || pipe2(po, O_CLOEXEC) < 0) {
            job_free(&l->run);
            continue;
        }
        pid_t pid = fork();
        if (pid < 0) {
            close(po[0]);
            close(po[1]);
            job_free(&l->run);
            continue;
        }
        if (pid == 0) {
            setpgid(0, 0);
            signal(SIGPIPE, SIG_DFL);
            int nul = open("/dev/null", O_RDONLY);
            dup2(nul, 0);
            dup2(po[1], 1);
            dup2(po[1], 2);
            setenv("LC_ALL", "C", 1);
            setenv("SYSTEMD_PAGER", "", 1);
            setenv("SYSTEMD_COLORS", "0", 1);
            execvp(l->run.argv[0], l->run.argv);
            _exit(127);
        }
        close(po[1]);
        fcntl(po[0], F_SETFL, O_NONBLOCK);
        l->pid = pid;
        l->fd = po[0];
        l->len = 0;
        l->t0 = now_ms();
        struct epoll_event ev = { .events = EPOLLIN, .data.u32 = (uint32_t)n };
        epoll_ctl(a->epfd, EPOLL_CTL_ADD, po[0], &ev);
    }
}

static void job_done(struct app *a, const struct job *j, int rc, char *out);

/* Reads what a running program wrote; when it is done (or too slow) hands its text to job_done. */
static void lane_poll(struct app *a, struct lane *l)
{
    if (l->pid <= 0)
        return;
    bool eof = false;
    for (;;) {
        if (l->len + 16384 + 1 > l->cap && l->cap < (16u << 20)) {
            char *nb = realloc(l->buf, l->cap * 2);
            if (!nb)
                break;
            l->buf = nb;
            l->cap *= 2;
        }
        if (l->len + 1 >= l->cap) {                                     /* (full: the rest is not wanted) */
            eof = true;
            break;
        }
        ssize_t k = read(l->fd, l->buf + l->len, l->cap - l->len - 1);
        if (k > 0) {
            l->len += (size_t)k;
            continue;
        }
        if (k == 0)
            eof = true;
        else if (errno == EINTR)
            continue;
        else if (errno != EAGAIN)
            eof = true;
        break;
    }
    bool late = now_ms() - l->t0 > l->run.timeout_ms;
    if (!eof && !late)
        return;
    close(l->fd);
    if (late && !eof) {
        kill(-l->pid, SIGKILL);
        kill(l->pid, SIGKILL);
    }
    int status = 0;
    pid_t w = waitpid(l->pid, &status, 0);
    l->pid = 0;
    l->buf[l->len] = 0;
    int rc = late && !eof ? -1 : w > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    struct job j = l->run;
    memset(&l->run, 0, sizeof(l->run));
    job_done(a, &j, rc, l->buf);
    job_free(&j);
    a->win.redraw = true;
}

/* ---- what the programs say ------------------------------------------------------------------------------------------------- */

static void first_line(const char *text, char *out, size_t n)
{
    while (*text == '\n' || *text == ' ')
        text++;
    size_t l = strcspn(text, "\n");
    snprintf(out, n, "%.*s", (int)LM_MIN(l, n - 1), text);
}

static void got_files(struct app *a, const char *out)
{
    free(a->uf);
    a->uf = NULL;
    a->nuf = 0;
    int cap = 0;
    for (const char *s = out; *s;) {
        size_t l = strcspn(s, "\n");
        char line[300];
        snprintf(line, sizeof(line), "%.*s", (int)LM_MIN(l, sizeof(line) - 1), s);
        s += l + (s[l] ? 1 : 0);
        struct ufile f;
        if (!parse_file_line(line, &f) || a->nuf >= MAX_UNITS)
            continue;
        if (a->nuf == cap) {
            cap = cap ? cap * 2 : 256;
            struct ufile *nb = realloc(a->uf, (size_t)cap * sizeof(*nb));
            if (!nb)
                break;
            a->uf = nb;
        }
        a->uf[a->nuf++] = f;
    }
    if (a->nuf)
        qsort(a->uf, (size_t)a->nuf, sizeof(*a->uf), cmp_ufile);
}

static void side_keep_visible(struct app *a);

static void got_units(struct app *a, int rc, const char *out)
{
    if (rc != 0) {
        char why[200];
        first_line(out, why, sizeof(why));
        msg(a, "systemctl: %s", why[0] ? why : rc < 0 ? "no answer (is systemd running?)" : "failed");
        return;
    }
    struct unit *nu = calloc(MAX_UNITS, sizeof(*nu));
    if (!nu)
        return;
    int n = 0;
    for (const char *s = out; *s && n < MAX_UNITS;) {
        size_t l = strcspn(s, "\n");
        char line[400];
        snprintf(line, sizeof(line), "%.*s", (int)LM_MIN(l, sizeof(line) - 1), s);
        s += l + (s[l] ? 1 : 0);
        if (parse_unit_line(line, &nu[n]))
            n++;
    }
    qsort(nu, (size_t)n, sizeof(*nu), cmp_unit);
    int loaded = n;
    for (int i = 0; i < a->nuf && n < MAX_UNITS; i++) {                 /* installed but not loaded: off */
        struct unit key;
        snprintf(key.name, sizeof(key.name), "%s", a->uf[i].name);
        struct unit *u = loaded ? bsearch(&key, nu, (size_t)loaded, sizeof(*nu), cmp_unit) : NULL;
        if (u) {
            snprintf(u->file, sizeof(u->file), "%s", a->uf[i].state);
            continue;
        }
        struct unit *x = &nu[n++];
        memset(x, 0, sizeof(*x));
        snprintf(x->name, sizeof(x->name), "%s", a->uf[i].name);
        snprintf(x->load, sizeof(x->load), "%s", "loaded");
        snprintf(x->active, sizeof(x->active), "%s", "inactive");
        snprintf(x->sub, sizeof(x->sub), "%s", "dead");
        snprintf(x->file, sizeof(x->file), "%s", a->uf[i].state);
    }
    qsort(nu, (size_t)n, sizeof(*nu), cmp_unit);
    free(a->u);
    a->u = nu;
    a->nu = n;
    a->units_ready = true;
    detect_entries(a);
    side_build(a);
    side_keep_visible(a);
}

/* How many cells a UTF-8 text takes. */
static int cols_of(const char *s)
{
    int n = 0;
    for (; *s; s++)
        n += ((unsigned char)*s & 0xc0) != 0x80;
    return n;
}

/* The text from its column `skip` on. */
static const char *from_col(const char *s, int skip)
{
    for (; *s && skip > 0; skip--)
        for (s++; ((unsigned char)*s & 0xc0) == 0x80; s++)
            ;
    return s;
}

static void got_lines(char ***arr, int *n, const char *out, int max, bool keep_last)
{
    for (int i = 0; i < *n; i++)
        free((*arr)[i]);
    free(*arr);
    *arr = NULL;
    *n = 0;
    int total = 0;
    for (const char *s = out; *s; s += strcspn(s, "\n") + (s[strcspn(s, "\n")] ? 1 : 0))
        total++;
    int skip = keep_last && total > max ? total - max : 0;
    *arr = calloc((size_t)max, sizeof(char *));
    if (!*arr)
        return;
    int i = 0;
    for (const char *s = out; *s && *n < max; i++) {
        size_t l = strcspn(s, "\n");
        if (i >= skip)
            (*arr)[(*n)++] = strndup(s, l);
        s += l + (s[l] ? 1 : 0);
    }
}

static void log_free(struct app *a)
{
    for (int i = 0; i < a->nlog; i++)
        free(a->log[i].msg);
    free(a->log);
    a->log = NULL;
    a->nlog = 0;
}

static void log_filter(struct app *a)
{
    free(a->lshown);
    a->lshown = malloc((size_t)(a->nlog ? a->nlog : 1) * sizeof(int));
    a->nlshown = 0;
    if (!a->lshown)
        return;
    a->lmax = 0;
    for (int i = 0; i < a->nlog; i++)
        if (contains_ci(a->log[i].msg, a->search) || contains_ci(a->log[i].src, a->search)) {
            a->lshown[a->nlshown++] = i;
            a->lmax = LM_MAX(a->lmax, cols_of(a->log[i].msg));
        }
}

static void got_log(struct app *a, int rc, const char *out)
{
    log_free(a);
    a->log = calloc(MAX_LOG, sizeof(*a->log));
    a->log_loading = false;
    if (!a->log)
        return;
    for (const char *s = out; *s && a->nlog < MAX_LOG;) {
        size_t l = strcspn(s, "\n");
        char *line = strndup(s, l);
        s += l + (s[l] ? 1 : 0);
        if (line && line[0] == '{' && parse_log_json(line, &a->log[a->nlog]))
            a->nlog++;
        free(line);
    }
    if (rc != 0 && !a->nlog) {
        char why[200];
        first_line(out, why, sizeof(why));
        msg(a, "journalctl: %s", why[0] ? why : rc < 0 ? "no answer" : "failed");
    }
    log_filter(a);
    if (a->page == P_LOGS)
        a->scroll = INT_MAX / 2;                                        /* the newest lines: the end (clamped while painting) */
}

static void queue_refresh(struct app *a);
static void queue_page(struct app *a);

static void job_done(struct app *a, const struct job *j, int rc, char *out)
{
    switch (j->kind) {
    case J_FILES:
        if (rc == 0)
            got_files(a, out);
        break;
    case J_UNITS:
        got_units(a, rc, out);
        break;
    case J_SHOW:
        parse_show(out, &a->show);
        break;
    case J_ULOG:
        got_lines(&a->ulog, &a->nulog, out, MAX_ULOG, true);
        snprintf(a->ulog_for, sizeof(a->ulog_for), "%.99s", j->tag);
        a->umax = 0;
        for (int i = 0; i < a->nulog; i++)
            a->umax = LM_MAX(a->umax, cols_of(a->ulog[i]));
        break;
    case J_LOG:
        got_log(a, rc, out);
        break;
    case J_ERRS: {
        int n = 0;
        for (const char *s = out; *s; s++)
            n += *s == '\n';
        a->errs = rc == 0 ? n : -1;
        break;
    }
    case J_ACTION: {
        a->action_busy = false;
        char why[240];
        first_line(out, why, sizeof(why));
        const char *verb = j->argv[2] ? j->argv[2] : "?";
        if (rc == 0)
            msg(a, "%s %s: done", !strcmp(verb, "enable") ? "Turned on" : "Turned off", j->tag);
        else if (strstr(out, "authentication required") || strstr(out, "Access denied") || strstr(out, "not authorized"))
            msg(a, "Administrator rights are needed: type  sudo systemctl %s --now %s  in a terminal (this program asks for them in a later step)", verb,
                j->tag);
        else
            msg(a, "%s %s: %s", verb, j->tag, why[0] ? why : rc < 0 ? "no answer" : "refused");
        a->next_files = 0;                                              /* (what starts at boot changed) */
        queue_refresh(a);
        queue_page(a);
        break;
    }
    }
}

/* ---- reading the machine (plain file reads, in the loop) ------------------------------------------------------------------- */

static void read_host(struct app *a)
{
    char buf[8192];
    if (gethostname(a->host, sizeof(a->host)) < 0)
        snprintf(a->host, sizeof(a->host), "%s", "server");
    a->host[sizeof(a->host) - 1] = 0;
    if (slurp("/etc/os-release", buf, sizeof(buf)) < 0 || !lm_sysinfo_parse_os_name(buf, a->os, sizeof(a->os)))
        snprintf(a->os, sizeof(a->os), "%s", "Linux");
    struct utsname un;
    if (uname(&un) == 0)
        snprintf(a->kernel, sizeof(a->kernel), "%.40s %.16s", un.release, un.machine);
    if (slurp("/proc/cpuinfo", buf, sizeof(buf)) < 0 || !lm_sysinfo_parse_cpu_model(buf, a->cpu_model, sizeof(a->cpu_model)))
        a->cpu_model[0] = 0;
    struct lm_sysinfo_state st;
    memset(&st, 0, sizeof(st));
    const char *root = getenv("MELLAGUI_SYS_ROOT");
    lm_sysinfo_read_device(root ? root : "", &st);
    snprintf(a->model, sizeof(a->model), "%s%s%s", st.maker, st.maker[0] && st.model[0] ? " " : "", st.model);
    long nc = sysconf(_SC_NPROCESSORS_ONLN);
    a->ncores = nc > 0 ? (int)nc : 1;
}

static void read_updates(struct app *a)
{
    char buf[4096];
    a->updates = a->security = -1;
    if (slurp("/var/lib/update-notifier/updates-available", buf, sizeof(buf)) >= 0)
        parse_updates(buf, &a->updates, &a->security);
    a->reboot = exists("/var/run/reboot-required") || exists("/run/reboot-required");
    a->reboot_pkgs[0] = 0;
    if (a->reboot && (slurp("/run/reboot-required.pkgs", buf, sizeof(buf)) > 0 || slurp("/var/run/reboot-required.pkgs", buf, sizeof(buf)) > 0)) {
        for (char *c = buf; *c; c++)
            if (*c == '\n')
                *c = ' ';
        snprintf(a->reboot_pkgs, sizeof(a->reboot_pkgs), "%.199s", buf);
    }
}

static unsigned long long net_bytes(bool tx)
{
    char buf[8192];
    if (slurp("/proc/net/dev", buf, sizeof(buf)) < 0)
        return 0;
    unsigned long long sum = 0;
    for (char *p = buf; *p;) {
        size_t l = strcspn(p, "\n");
        char line[512];
        snprintf(line, sizeof(line), "%.*s", (int)LM_MIN(l, sizeof(line) - 1), p);
        p += l + (p[l] ? 1 : 0);
        char *colon = strchr(line, ':');
        if (!colon)
            continue;
        *colon = 0;
        char *name = line;
        while (*name == ' ')
            name++;
        if (!strcmp(name, "lo"))
            continue;
        unsigned long long v[16] = { 0 };
        if (sscanf(colon + 1, "%llu %llu %llu %llu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8]) == 9)
            sum += tx ? v[8] : v[0];
    }
    return sum;
}

/* Once a second: the load, the memory, the network, for the overview and the graphs. */
static void sample(struct app *a)
{
    char buf[16384];
    struct lm_cpu_times tot, cores[LM_SYS_MAX_CORES];
    int cpu = 0;
    if (slurp("/proc/stat", buf, sizeof(buf)) > 0 && lm_sysinfo_parse_stat(buf, &tot, cores, LM_SYS_MAX_CORES) >= 0) {
        if (a->cpu_prev.total)
            cpu = lm_sysinfo_cpu_percent(&a->cpu_prev, &tot);
        a->cpu_prev = tot;
    }
    if (slurp("/proc/meminfo", buf, sizeof(buf)) > 0)
        lm_sysinfo_parse_meminfo(buf, &a->mem_total_kb, &a->mem_avail_kb, &a->swap_total_kb, &a->swap_free_kb);
    if (slurp("/proc/uptime", buf, sizeof(buf)) > 0)
        a->uptime_s = lm_sysinfo_parse_uptime(buf);
    if (slurp("/proc/loadavg", buf, sizeof(buf)) > 0)
        sscanf(buf, "%lf %lf %lf", &a->load[0], &a->load[1], &a->load[2]);
    unsigned long long rx = net_bytes(false), tx = net_bytes(true);
    double drx = a->rx_prev && rx >= a->rx_prev ? (double)(rx - a->rx_prev) : 0, dtx = a->tx_prev && tx >= a->tx_prev ? (double)(tx - a->tx_prev) : 0;
    a->rx_prev = rx;
    a->tx_prev = tx;
    if (a->nst == STAT_N) {
        memmove(a->st_cpu, a->st_cpu + 1, (STAT_N - 1) * sizeof(int));
        memmove(a->st_mem, a->st_mem + 1, (STAT_N - 1) * sizeof(int));
        memmove(a->st_rx, a->st_rx + 1, (STAT_N - 1) * sizeof(double));
        memmove(a->st_tx, a->st_tx + 1, (STAT_N - 1) * sizeof(double));
        a->nst--;
    }
    a->st_cpu[a->nst] = cpu;
    a->st_mem[a->nst] = a->mem_total_kb > 0 ? (int)(100 - a->mem_avail_kb * 100 / a->mem_total_kb) : 0;
    a->st_rx[a->nst] = drx;
    a->st_tx[a->nst] = dtx;
    a->nst++;
}

static void read_mounts(struct app *a)
{
    static const char *const real[] = { "ext2", "ext3", "ext4", "xfs", "btrfs", "zfs", "f2fs", "vfat", "exfat", "ntfs", "ntfs3", "fuseblk", "jfs",
                                        "reiserfs", "bcachefs", "nfs", "nfs4", "cifs", "smb3" };
    char *buf = malloc(65536);
    a->nmnt = 0;
    if (!buf)
        return;
    if (slurp("/proc/mounts", buf, 65536) < 0) {
        free(buf);
        return;
    }
    for (char *p = buf; *p && a->nmnt < MAX_MOUNTS;) {
        size_t l = strcspn(p, "\n");
        char line[600];
        snprintf(line, sizeof(line), "%.*s", (int)LM_MIN(l, sizeof(line) - 1), p);
        p += l + (p[l] ? 1 : 0);
        char dev[200], dir[300], type[40];
        if (sscanf(line, "%199s %299s %39s", dev, dir, type) != 3)
            continue;
        bool ok = false;
        for (size_t i = 0; i < sizeof(real) / sizeof(real[0]); i++)
            ok |= !strcmp(type, real[i]);
        if (!ok || !strncmp(dir, "/snap/", 6) || !strncmp(dir, "/var/snap/", 10))
            continue;
        bool dup = false;                                               /* (one device mounted twice: a bind mount) */
        for (int i = 0; i < a->nmnt; i++)
            dup |= !strcmp(a->mnt[i].dev, dev);
        if (dup)
            continue;
        struct statvfs vf;
        if (statvfs(dir, &vf) < 0 || !vf.f_blocks)
            continue;
        struct mount *m = &a->mnt[a->nmnt++];
        snprintf(m->dev, sizeof(m->dev), "%.79s", dev);
        snprintf(m->dir, sizeof(m->dir), "%.119s", dir);
        snprintf(m->type, sizeof(m->type), "%.15s", type);
        m->total = (unsigned long long)vf.f_blocks * vf.f_frsize;
        m->avail = (unsigned long long)vf.f_bavail * vf.f_frsize;
    }
    free(buf);
}

static void read_sysfs(const char *ifname, const char *what, char *out, size_t n)
{
    char p[160];
    snprintf(p, sizeof(p), "/sys/class/net/%s/%s", ifname, what);
    if (slurp(p, out, n) < 0)
        out[0] = 0;
    out[strcspn(out, "\n")] = 0;
}

static void read_netifs(struct app *a)
{
    a->nnif = 0;
    struct ifaddrs *ifs = NULL;
    if (getifaddrs(&ifs) < 0)
        return;
    for (struct ifaddrs *i = ifs; i; i = i->ifa_next) {
        if (!i->ifa_name || !strcmp(i->ifa_name, "lo"))
            continue;
        struct netif *n = NULL;
        for (int k = 0; k < a->nnif; k++)
            if (!strcmp(a->nif[k].name, i->ifa_name))
                n = &a->nif[k];
        if (!n) {
            if (a->nnif >= MAX_IFS)
                continue;
            n = &a->nif[a->nnif++];
            memset(n, 0, sizeof(*n));
            snprintf(n->name, sizeof(n->name), "%s", i->ifa_name);
            n->up = (i->ifa_flags & IFF_UP) && (i->ifa_flags & IFF_RUNNING);
            char t[64];
            read_sysfs(n->name, "address", n->mac, sizeof(n->mac));
            read_sysfs(n->name, "operstate", n->state, sizeof(n->state));
            read_sysfs(n->name, "speed", t, sizeof(t));
            n->speed = atoi(t);
        }
        if (!i->ifa_addr)
            continue;
        char txt[INET6_ADDRSTRLEN] = "";
        if (i->ifa_addr->sa_family == AF_INET) {
            inet_ntop(AF_INET, &((struct sockaddr_in *)(void *)i->ifa_addr)->sin_addr, txt, sizeof(txt));
            if (!n->addr4[0])
                snprintf(n->addr4, sizeof(n->addr4), "%s", txt);
        } else if (i->ifa_addr->sa_family == AF_INET6) {
            inet_ntop(AF_INET6, &((struct sockaddr_in6 *)(void *)i->ifa_addr)->sin6_addr, txt, sizeof(txt));
            size_t l = strlen(n->addr6);
            if (l + strlen(txt) + 3 < sizeof(n->addr6))
                snprintf(n->addr6 + l, sizeof(n->addr6) - l, "%s%s", l ? "  " : "", txt);
        }
    }
    freeifaddrs(ifs);
}

static void read_ports(struct app *a)
{
    char *buf = malloc(1 << 20);
    memset(a->ports, 0, sizeof(a->ports));
    if (!buf)
        return;
    if (slurp("/proc/net/tcp", buf, 1 << 20) > 0)
        parse_listen(buf, a->ports);
    if (slurp("/proc/net/tcp6", buf, 1 << 20) > 0)
        parse_listen(buf, a->ports);
    free(buf);
}

static bool in_list(const char *list, const char *name)
{
    const char *s = list;
    char w[64];
    while (*s) {
        size_t l = strcspn(s, ",");
        snprintf(w, sizeof(w), "%.*s", (int)LM_MIN(l, sizeof(w) - 1), s);
        if (!strcmp(w, name))
            return true;
        s += l + (s[l] ? 1 : 0);
    }
    return false;
}

static void read_accounts(struct app *a)
{
    char *buf = malloc(1 << 18);
    a->nusers = a->ngroups = 0;
    if (!buf)
        return;
    if (slurp("/etc/group", buf, 1 << 18) >= 0)
        for (char *p = buf; *p && a->ngroups < MAX_GROUPS;) {
            size_t l = strcspn(p, "\n");
            char line[600];
            snprintf(line, sizeof(line), "%.*s", (int)LM_MIN(l, sizeof(line) - 1), p);
            p += l + (p[l] ? 1 : 0);
            char *f[4] = { 0 };
            char *s = line;
            for (int i = 0; i < 4; i++) {
                f[i] = s;
                char *c = s ? strchr(s, ':') : NULL;
                if (c)
                    *c = 0;
                s = c ? c + 1 : NULL;
            }
            if (!f[0][0] || f[0][0] == '#' || !f[2] || !f[3])
                continue;
            struct group *g = &a->groups[a->ngroups++];
            snprintf(g->name, sizeof(g->name), "%s", f[0]);
            g->gid = (unsigned)strtoul(f[2], NULL, 10);
            snprintf(g->members, sizeof(g->members), "%s", f[3]);
        }
    if (slurp("/etc/passwd", buf, 1 << 18) >= 0)
        for (char *p = buf; *p && a->nusers < MAX_USERS;) {
            size_t l = strcspn(p, "\n");
            char line[600];
            snprintf(line, sizeof(line), "%.*s", (int)LM_MIN(l, sizeof(line) - 1), p);
            p += l + (p[l] ? 1 : 0);
            char *f[7] = { 0 };
            char *s = line;
            for (int i = 0; i < 7; i++) {
                f[i] = s;
                char *c = s ? strchr(s, ':') : NULL;
                if (c)
                    *c = 0;
                s = c ? c + 1 : NULL;
            }
            if (!f[0][0] || f[0][0] == '#' || !f[6])
                continue;
            struct user *u = &a->users[a->nusers++];
            memset(u, 0, sizeof(*u));
            snprintf(u->name, sizeof(u->name), "%s", f[0]);
            u->uid = (unsigned)strtoul(f[2], NULL, 10);
            u->gid = (unsigned)strtoul(f[3], NULL, 10);
            snprintf(u->gecos, sizeof(u->gecos), "%.*s", (int)strcspn(f[4], ","), f[4]);
            snprintf(u->home, sizeof(u->home), "%s", f[5]);
            snprintf(u->shell, sizeof(u->shell), "%s", f[6]);
            for (int k = 0; k < a->ngroups; k++) {
                const struct group *g = &a->groups[k];
                if (g->gid != u->gid && !in_list(g->members, u->name))
                    continue;
                size_t gl = strlen(u->groups);
                if (gl + strlen(g->name) + 3 < sizeof(u->groups))
                    snprintf(u->groups + gl, sizeof(u->groups) - gl, "%s%s", gl ? ", " : "", g->name);
                if (!strcmp(g->name, "sudo") || !strcmp(g->name, "admin") || !strcmp(g->name, "wheel"))
                    u->admin = true;
            }
            if (u->uid == 0)
                u->admin = true;
        }
    free(buf);
}

static bool user_shown(const struct app *a, const struct user *u)
{
    return a->show_system || (u->uid >= 1000 && u->uid < 65534);
}

static bool group_shown(const struct app *a, const struct group *g)
{
    static const char *const notable[] = { "sudo", "adm", "admin", "wheel", "www-data", "docker", "lxd", "sambashare", "video", "input", "audio", "ssl-cert" };
    if (a->show_system || (g->gid >= 1000 && g->gid < 65534))
        return true;
    for (size_t i = 0; i < sizeof(notable) / sizeof(notable[0]); i++)
        if (!strcmp(g->name, notable[i]))
            return true;
    return false;
}

/* What needs a look: failed services, a restart that is due, updates, a disk that is nearly full, errors in the journal. */
static void build_alerts(struct app *a)
{
    a->nalerts = 0;
    for (int i = 0; i < a->nu && a->nalerts < 40; i++)
        if (unit_failed(&a->u[i])) {
            struct alert *al = &a->alerts[a->nalerts++];
            al->kind = A_FAILED;
            al->arg = i;
            snprintf(al->title, sizeof(al->title), "%s has failed", a->u[i].name);
            snprintf(al->detail, sizeof(al->detail), "%s", a->u[i].desc[0] ? a->u[i].desc : "A service that stopped with an error.");
        }
    if (a->reboot) {
        struct alert *al = &a->alerts[a->nalerts++];
        al->kind = A_REBOOT;
        snprintf(al->title, sizeof(al->title), "%s", "A restart is needed");
        snprintf(al->detail, sizeof(al->detail), "Updated: %.180s", a->reboot_pkgs[0] ? a->reboot_pkgs : "system packages");
    }
    if (a->updates > 0) {
        struct alert *al = &a->alerts[a->nalerts++];
        al->kind = A_UPDATES;
        snprintf(al->title, sizeof(al->title), "%d software update%s can be installed", a->updates, a->updates == 1 ? "" : "s");
        if (a->security > 0)
            snprintf(al->detail, sizeof(al->detail), "%d of them %s security updates.", a->security, a->security == 1 ? "is a" : "are");
        else
            snprintf(al->detail, sizeof(al->detail), "%s", "sudo apt upgrade installs them.");
    }
    for (int i = 0; i < a->nmnt && a->nalerts < 60; i++)
        if (a->mnt[i].total && a->mnt[i].avail * 10 < a->mnt[i].total) {
            struct alert *al = &a->alerts[a->nalerts++];
            al->kind = A_DISK;
            al->arg = i;
            char f[24];
            human_bytes((double)a->mnt[i].avail, f, sizeof(f));
            snprintf(al->title, sizeof(al->title), "%s is nearly full", a->mnt[i].dir);
            snprintf(al->detail, sizeof(al->detail), "Only %s free (%s, %s).", f, a->mnt[i].dev, a->mnt[i].type);
        }
    if (a->errs > 0 && a->nalerts < 64) {
        struct alert *al = &a->alerts[a->nalerts++];
        al->kind = A_ERRORS;
        snprintf(al->title, sizeof(al->title), "%s%d error%s in the journal since the start", a->errs >= 1000 ? "over " : "", a->errs >= 1000 ? 1000 : a->errs,
                 a->errs == 1 ? "" : "s");
        snprintf(al->detail, sizeof(al->detail), "%s", "Click to read them in Logs.");
    }
}

/* ---- what is asked of the programs ---------------------------------------------------------------------------------------- */

static void queue_refresh(struct app *a)
{
    const char *sc = prog("MELLAGUI_SYSTEMCTL", "systemctl");
    if (now_ms() >= a->next_files) {
        JOB(a, J_FILES, "", 15000, sc, "list-unit-files", "--type=service,socket", "--no-legend", "--no-pager");
        a->next_files = now_ms() + FILES_MS;
    }
    JOB(a, J_UNITS, "", 15000, sc, "list-units", "--type=service,socket", "--all", "--no-legend", "--plain", "--no-pager", "--full");
    a->next_refresh = now_ms() + REFRESH_MS;
}

static void queue_errs(struct app *a)
{
    JOB(a, J_ERRS, "", 20000, prog("MELLAGUI_JOURNALCTL", "journalctl"), "-b", "-p", "err", "-q", "--no-pager", "-o", "json", "--output-fields=PRIORITY",
        "-n", "1000");
    a->next_errs = now_ms() + 60000;
}

static void queue_log(struct app *a)
{
    const char *argv[20];
    int n = 0;
    argv[n++] = prog("MELLAGUI_JOURNALCTL", "journalctl");
    argv[n++] = "-o";
    argv[n++] = "json";
    argv[n++] = "--output-fields=MESSAGE,PRIORITY,SYSLOG_IDENTIFIER,_COMM,_SYSTEMD_UNIT";
    argv[n++] = "--no-pager";
    argv[n++] = "-q";
    argv[n++] = "-n";
    argv[n++] = "2000";
    if (a->log_pri) {
        argv[n++] = "-p";
        argv[n++] = a->log_pri == 2 ? "err" : "warning";
    }
    if (a->log_unit[0]) {
        argv[n++] = "-u";
        argv[n++] = a->log_unit;
    }
    if (a->log_time == 0) {
        argv[n++] = "-b";
    } else {
        argv[n++] = "--since";
        argv[n++] = a->log_time == 1 ? "-1h" : "today";
    }
    argv[n] = NULL;
    char tag[128];
    snprintf(tag, sizeof(tag), "%d %d %s", a->log_pri, a->log_time, a->log_unit);
    job_cancel(a, J_LOG);
    a->log_loading = true;
    job_addv(a, J_LOG, tag, 30000, argv);
}

/* What the page in front needs again (every few seconds while it is shown). */
static void queue_page(struct app *a)
{
    a->next_page = now_ms() + REFRESH_MS;
    if (a->page == P_SERVICE) {
        const struct entry *e = cur_entry(a);
        if (!e || !e->nunits)
            return;
        const char *unit = e->units[e->primary];
        JOB(a, J_SHOW, unit, 10000, prog("MELLAGUI_SYSTEMCTL", "systemctl"), "show", unit, "--no-pager", "-p",
            "Id,Description,ActiveState,SubState,UnitFileState,MainPID,MemoryCurrent,ActiveEnterTimestamp,FragmentPath,NRestarts");
        const char *argv[2 * MAX_UNITS_PER + 10];
        int n = 0;
        argv[n++] = prog("MELLAGUI_JOURNALCTL", "journalctl");
        for (int j = 0; j < e->nunits; j++) {
            argv[n++] = "-u";
            argv[n++] = e->units[j];
        }
        static const char *const tail[] = { "-n", "40", "-q", "--no-pager", "-o", "short-iso" };
        for (size_t i = 0; i < sizeof(tail) / sizeof(tail[0]); i++)
            argv[n++] = tail[i];
        argv[n] = NULL;
        job_addv(a, J_ULOG, unit, 10000, argv);
        read_ports(a);
    } else if (a->page == P_HOST) {
        read_mounts(a);
        read_netifs(a);
    }
}

static void go_page(struct app *a, enum page p, int entry)
{
    bool same = a->page == p && (p != P_SERVICE || a->cur == entry);
    a->page = p;
    a->cur = entry;
    a->confirm = 0;
    if (!same) {
        a->scroll = 0;
        a->hx = 0;
        job_cancel(a, J_SHOW);
        job_cancel(a, J_ULOG);
        if (p == P_SERVICE) {
            memset(&a->show, 0, sizeof(a->show));
            for (int i = 0; i < a->nulog; i++)
                free(a->ulog[i]);
            a->nulog = 0;
            a->ulog_for[0] = 0;
        }
    }
    if (p == P_LOGS && (!a->log || !same))
        queue_log(a);
    if (p == P_ALERTS)
        read_mounts(a);
    queue_page(a);
    a->win.redraw = true;
}

/* Opens the page of one unit (from All Services or an alert): the entry it belongs to when there is one. */
static void open_unit(struct app *a, const char *name)
{
    for (int i = 0; i < a->nent; i++)
        for (int j = 0; j < a->ent[i].nunits; j++)
            if (!strcmp(a->ent[i].units[j], name)) {
                go_page(a, P_SERVICE, i);
                return;
            }
    memset(&a->gen, 0, sizeof(a->gen));
    snprintf(a->gen.title, sizeof(a->gen.title), "%s", name);
    snprintf(a->gen.abbr, sizeof(a->gen.abbr), "%s", strstr(name, ".socket") ? "Sock" : "Svc");
    snprintf(a->gen.units[0], sizeof(a->gen.units[0]), "%s", name);
    a->gen.nunits = 1;
    a->gen.hue = lm_theme.icon_generic;
    a->cur = -2;                                                        /* (so that go_page sees a new page) */
    go_page(a, P_SERVICE, -1);
}

/* The other half of a socket activated service in the same entry (ssh.socket <-> ssh.service), -1 none. */
static int partner_of(const struct entry *e, int j)
{
    const char *dot = strrchr(e->units[j], '.');
    if (!dot)
        return -1;
    for (int k = 0; k < e->nunits; k++) {
        const char *d2 = strrchr(e->units[k], '.');
        if (k != j && d2 && d2 - e->units[k] == dot - e->units[j] && !strncmp(e->units[k], e->units[j], (size_t)(dot - e->units[j])))
            return k;
    }
    return -1;
}

/* Is the switch of unit j on: it, or its partner, runs. */
static bool switch_on(const struct app *a, const struct entry *e, int j)
{
    int k = partner_of(e, j);
    return unit_on(find_unit(a, e->units[j])) || (k >= 0 && unit_on(find_unit(a, e->units[k])));
}

/* systemctl enable / disable --now. Turning a socket activated service off takes both halves, else the one left would bring it back. */
static void switch_unit(struct app *a, int j, bool on)
{
    const struct entry *e = cur_entry(a);
    if (!e || j < 0 || j >= e->nunits || a->action_busy)
        return;
    int k = on ? -1 : partner_of(e, j);
    if (k >= 0) {
        const struct unit *u = find_unit(a, e->units[k]);
        if (!unit_on(u) && !(u && !strcmp(u->file, "enabled")))
            k = -1;
    }
    char tag[128];
    snprintf(tag, sizeof(tag), "%.60s%s%.60s", e->units[j], k >= 0 ? " " : "", k >= 0 ? e->units[k] : "");
    a->action_busy = true;
    JOB(a, J_ACTION, tag, 60000, prog("MELLAGUI_SYSTEMCTL", "systemctl"), "--no-ask-password", on ? "enable" : "disable", "--now", e->units[j],
        k >= 0 ? e->units[k] : NULL);
    msg(a, "%s %s ...", on ? "Turning on" : "Turning off", tag);
}

/* A press on a switch: on at once, off only after the question. */
static void press_switch(struct app *a, int j)
{
    const struct entry *e = cur_entry(a);
    if (!e || j < 0 || j >= e->nunits || a->action_busy)
        return;
    if (switch_on(a, e, j)) {
        a->confirm = 1;
        a->confirm_unit = j;
        a->card_hover = a->card_down = -1;
    } else {
        switch_unit(a, j, true);
    }
}

/* Starts the editor (a file) or the file manager (a folder) on a settings file; they are not our children for long (a second fork). */
static void open_path(struct app *a, const char *path)
{
    char p[PATH_MAX], exe[PATH_MAX], self[PATH_MAX];
    sys_path(path, p, sizeof(p));
    const char *name = is_dir(path) ? "mellagui-files" : "mellagui-edit";
    snprintf(exe, sizeof(exe), "%s", name);
    ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
    if (n > 0) {
        self[n] = 0;
        char *slash = strrchr(self, '/');
        if (slash) {
            *slash = 0;
            char sib[PATH_MAX + 32];
            snprintf(sib, sizeof(sib), "%s/%s", self, name);
            if (access(sib, X_OK) == 0 && strlen(sib) < sizeof(exe))
                snprintf(exe, sizeof(exe), "%s", sib);
        }
    }
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        if (fork() == 0) {
            int nul = open("/dev/null", O_RDWR);
            dup2(nul, 0);
            dup2(nul, 1);
            dup2(nul, 2);
            char *argv[3] = { exe, p, NULL };
            execvp(exe, argv);
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
    char *w = getenv("MELLAGUI_SERVER_OPENED");                       /* (the tests: what would have been opened) */
    if (w && *w) {
        FILE *f = fopen(w, "a");
        if (f) {
            fprintf(f, "%s %s\n", name, p);
            fclose(f);
        }
    }
    msg(a, "Opened %s%s", path, access(p, W_OK) == 0 ? "" : " (read only: changing it needs administrator rights)");
}

/* ---- painting helpers ------------------------------------------------------------------------------------------------------- */

static void add_hit(struct app *a, int x, int y, int w, int h, enum hit_kind kind, int arg, bool content)
{
    if (a->nhits >= MAX_HITS)
        return;
    if (content) {                                                      /* cut to the band of the content that shows */
        int y0 = LM_MAX(y, a->clip_top), y1 = LM_MIN(y + h, a->clip_bottom);
        if (y1 <= y0)
            return;
        y = y0;
        h = y1 - y0;
    }
    a->hits[a->nhits++] = (struct hit){ x, y, w, h, kind, arg };
}

static bool hot(const struct app *a, enum hit_kind kind, int arg)
{
    return a->hover >= 0 && a->hover < a->nhits && a->hits[a->hover].kind == kind && a->hits[a->hover].arg == arg;
}

static int text_w(const char *s)
{
    return lm_font_text_width(s);
}

/* A coloured rounded square with a short name in it (the icons of the sidebar and the page headers). */
static void icon_tile(struct wlwin *w, int x, int y, int size, uint32_t col, const char *abbr)
{
    wlwin_round_fill(w, x, y, size, size, size / 4, col);
    wlwin_round_fill(w, x + 1, y + 1, size - 2, size / 2 - 1, size / 4, lm_mix_rgb(col, 0xffffff, 0.12));
    wlwin_round_fill(w, x + 1, y + size / 2, size - 2, size / 2 - 1, size / 4, col);
    if (size >= 36) {
        int tw = lm_font_text_width_bold(abbr);
        wlwin_text_bold(w, x + (size - tw) / 2, y + (size - LM_FONT_H) / 2, abbr, 1, lm_theme.on_colour, size - 4);
    } else {
        double s = strlen(abbr) >= 4 ? 0.6 : strlen(abbr) == 3 ? 0.68 : 0.78;
        int tw = (int)(text_w(abbr) * s);
        wlwin_text_small(w, x + (size - tw) / 2, y + (size - (int)(LM_FONT_H * s)) / 2 - 1, abbr, s, lm_theme.on_colour, size);
    }
}

/* The machine's icon: a tower with two drive bays and a light. */
static void icon_server(struct wlwin *w, int x, int y, int size, uint32_t col)
{
    wlwin_round_fill(w, x, y, size, size, size / 4, col);
    int bx = x + size * 30 / 100, bw = size * 40 / 100, by = y + size * 16 / 100, bh = size * 68 / 100;
    wlwin_round_fill(w, bx, by, bw, bh, LM_MAX(size / 14, 1), lm_mix_rgb(col, 0xffffff, 0.85));
    for (int k = 0; k < 2; k++)
        wlwin_fill(w, bx + bw / 6, by + bh * (2 + 3 * k) / 10, bw * 4 / 6, LM_MAX(size / 18, 1), lm_mix_rgb(col, 0x000000, 0.25));
    int d = LM_MAX(size / 9, 2);
    wlwin_round_fill(w, bx + bw / 2 - d / 2, by + bh - d * 2, d, d, d / 2, lm_theme.ok);
}

static void status_dot(struct wlwin *w, int cx, int cy, int st)
{
    uint32_t c = st > 0 ? lm_theme.ok : st < 0 ? lm_theme.error : lm_theme.control_idle;
    wlwin_round_fill(w, cx - 4, cy - 4, 8, 8, 4, c);
}

/* A row of pill buttons, one chosen; returns the width. */
static int segmented(struct app *a, int x, int y, const char *const *labels, int n, int sel, enum hit_kind kind, bool content)
{
    struct wlwin *w = &a->win;
    int tw[8], total = 0;
    for (int i = 0; i < n && i < 8; i++) {
        tw[i] = text_w(labels[i]) + 26;
        total += tw[i];
    }
    wlwin_round_fill(w, x, y, total + 4, 28, 14, lm_theme.field);
    int cx = x + 2;
    for (int i = 0; i < n && i < 8; i++) {
        bool on = i == sel, h = hot(a, kind, i);
        if (on || h)
            wlwin_round_fill(w, cx, y + 2, tw[i], 24, 12, on ? lm_theme.accent : lm_mix_rgb(lm_theme.field, COL_SEL, 0.6));
        wlwin_text(w, cx + 13, y + 6, labels[i], 1, on ? lm_theme.on_colour : COL_TEXT, 0);
        add_hit(a, cx, y + 2, tw[i], 24, kind, i, content);
        cx += tw[i];
    }
    return total + 4;
}

/* A plain pill button. */
static int pill(struct app *a, int x, int y, const char *label, enum hit_kind kind, int arg, bool content)
{
    struct wlwin *w = &a->win;
    int bw = text_w(label) + 28;
    bool h = hot(a, kind, arg);
    wlwin_drop(w, x, y, bw, 26, 13, h ? lm_theme.btn_blue_lit : lm_theme.btn_blue);
    wlwin_text(w, x + 14, y + 4, label, 1, lm_theme.on_colour, 0);
    add_hit(a, x, y, bw, 26, kind, arg, content);
    return bw;
}

static void heading(struct app *a, int x, int y, int w, const char *text)
{
    wlwin_text_bold(&a->win, x, y, text, 1, COL_BRIGHT, w);
    wlwin_fill(&a->win, x, y + LM_FONT_H + 6, w, 1, COL_LINE);
}

static void kv(struct app *a, int x, int y, int w, const char *key, const char *val, uint32_t col)
{
    wlwin_text(&a->win, x, y, key, 1, COL_DIM, 170);
    wlwin_text(&a->win, x + 180, y, val, 1, col, w - 180);
}

static void bar(struct wlwin *w, int x, int y, int bw, int bh, double frac, uint32_t col)
{
    wlwin_round_fill(w, x, y, bw, bh, bh / 2, lm_theme.field);
    int f = (int)(bw * LM_CLAMP(frac, 0.0, 1.0));
    if (f > 0)
        wlwin_round_fill(w, x, y, LM_MAX(f, bh), bh, bh / 2, col);
}

static uint32_t load_colour(double frac)
{
    return frac > 0.9 ? lm_theme.error : frac > 0.75 ? lm_theme.warn : lm_theme.ok;
}

/* ---- the sidebar ----------------------------------------------------------------------------------------------------------- */

static int side_rows_h(const struct app *a)
{
    return a->win.bh - STATUS_H;
}

static struct wlsbar side_bar(const struct app *a)
{
    return (struct wlsbar){ SIDE_W - wlsbar_w() - 1, 0, wlsbar_w(), side_rows_h(a), side_total_h(a), side_rows_h(a), a->side_top };
}

static void side_keep_visible(struct app *a)
{
    int maxtop = LM_MAX(side_total_h(a) - side_rows_h(a), 0);
    a->side_top = LM_CLAMP(a->side_top, 0, maxtop);
}

static void paint_side(struct app *a)
{
    struct wlwin *w = &a->win;
    int bh = side_rows_h(a);
    wlwin_fill(w, 0, 0, SIDE_W, bh, COL_SIDE);
    wlwin_fill(w, SIDE_W - 1, 0, 1, bh, COL_LINE);
    side_keep_visible(a);
    struct wlsbar sb = side_bar(a);
    int right = SIDE_W - (wlsbar_on(&sb) ? wlsbar_w() : 0);              /* the rows end before the bar */
    int y = 8 - a->side_top;
    for (int i = 0; i < a->nside; i++) {
        const struct side_item *s = &a->side[i];
        int h = side_item_h(s);
        if (y + h <= 0 || y >= bh) {
            y += h;
            continue;
        }
        if (s->kind == S_HEAD) {
            wlwin_text_small(w, 16, y + 9, s->label, 0.8, COL_DIM, SIDE_W - 24);
            y += h;
            continue;
        }
        bool here = side_is_here(a, s), h_ = hot(a, H_SIDE, i);
        if (here || h_)
            wlwin_round_fill(w, 8, y + 1, right - 17, h - 2, 7, here ? COL_SEL : lm_mix_rgb(COL_SIDE, COL_SEL, 0.45));
        int ix = 16, iy = y + 4;
        if (s->kind == S_ENTRY) {
            const struct entry *e = &a->ent[s->entry];
            icon_tile(w, ix, iy, 20, e->hue, e->abbr);
            status_dot(w, right - 24, y + h / 2, entry_state(a, e));
        } else if (s->page == P_HOST) {
            icon_server(w, ix, iy, 20, lm_theme.icon_settings);
        } else if (s->page == P_ALERTS) {
            icon_tile(w, ix, iy, 20, lm_theme.icon_bell, "!");
            if (a->nalerts) {
                char n[8];
                snprintf(n, sizeof(n), "%d", a->nalerts);
                int nw = LM_MAX(text_w(n) + 10, 20);
                wlwin_round_fill(w, right - 18 - nw, y + 5, nw, 18, 9, lm_theme.alert);
                wlwin_text(w, right - 18 - nw + (nw - text_w(n)) / 2, y + 6, n, 1, lm_theme.on_colour, 0);
            }
        } else if (s->page == P_LOGS) {
            icon_tile(w, ix, iy, 20, lm_theme.icon_note, "Log");
        } else if (s->page == P_STATS) {
            icon_tile(w, ix, iy, 20, lm_theme.icon_monitor, "%");
        } else if (s->page == P_USERS) {
            icon_tile(w, ix, iy, 20, lm_theme.icon_files, "U");
        } else if (s->page == P_GROUPS) {
            icon_tile(w, ix, iy, 20, lm_theme.icon_overview, "G");
        } else {
            icon_tile(w, ix, iy, 20, lm_theme.icon_generic, "All");
        }
        wlwin_text(w, 44, y + 6, s->label, 1, here ? COL_BRIGHT : COL_TEXT, right - 44 - 34);
        int top = LM_MAX(y, 0), bot = LM_MIN(y + h, bh);
        if (bot > top)
            add_hit(a, 8, top, right - 17, bot - top, H_SIDE, i, false);
        y += h;
    }
    wlsbar_paint(w, &sb, a->side_drag || wlsbar_has(&sb, a->px, a->py));
}

/* ---- the header of a page ---------------------------------------------------------------------------------------------- */

static void paint_header(struct app *a, const char *title, const char *sub, int kind, uint32_t col, const char *abbr)
{
    struct wlwin *w = &a->win;
    int x = SIDE_W;
    wlwin_fill(w, x, 0, w->bw - x, HEAD_H, COL_BG);
    wlwin_fill(w, x, HEAD_H - 1, w->bw - x, 1, COL_LINE);
    if (kind == 1)
        icon_server(w, x + PAD, 16, 46, col);
    else
        icon_tile(w, x + PAD, 16, 46, col, abbr);
    wlwin_text_bold(w, x + PAD + 60, 18, title, 1, COL_BRIGHT, w->bw - x - PAD - 60 - 240);
    wlwin_text(w, x + PAD + 60, 40, sub, 1, COL_DIM, w->bw - x - PAD - 60 - 240);
}

static void draw_switch(struct app *a, int x, int y, int sw, int sh, bool on, bool hover)
{
    struct wlwin *w = &a->win;
    uint32_t track = on ? lm_theme.ok : lm_theme.control;
    if (a->action_busy)
        track = lm_mix_rgb(track, COL_BG, 0.5);
    else if (hover)
        track = lm_mix_rgb(track, 0xffffff, 0.12);
    wlwin_round_fill(w, x, y, sw, sh, sh / 2, track);
    wlwin_round_fill(w, on ? x + sw - sh + 2 : x + 2, y + 2, sh - 4, sh - 4, (sh - 4) / 2, 0xffffff);
}

/* The big on / off switch at the right of a service's header. */
static void paint_switch(struct app *a, bool on)
{
    struct wlwin *w = &a->win;
    int sw = 64, sh = 32, x = w->bw - PAD - sw, y = (HEAD_H - sh) / 2;
    draw_switch(a, x, y, sw, sh, on, hot(a, H_SWITCH, 0));
    const char *lab = on ? "ON" : "OFF";
    wlwin_text_bold(w, x - 12 - lm_font_text_width_bold(lab), y + 8, lab, 1, on ? lm_theme.ok : COL_DIM, 0);
    add_hit(a, x - 50, y, sw + 50, sh, H_SWITCH, 0, false);
}

/* ---- the pages ------------------------------------------------------------------------------------------------------------- */

static int content_top(const struct app *a)
{
    return HEAD_H + (a->page == P_LOGS || a->page == P_SVCS ? TOOLS_H : 0);
}

static int content_w(const struct app *a)
{
    return a->win.bw - SIDE_W - 2 * PAD - wlsbar_w();
}

static int tile(struct app *a, int x, int y, int tw, const char *value, const char *label, uint32_t col)
{
    struct wlwin *w = &a->win;
    wlwin_round_fill(w, x, y, tw, 70, 12, COL_CARD);
    wlwin_text_bold(w, x + 14, y + 14, value, 1, col, tw - 28);
    wlwin_text(w, x + 14, y + 40, label, 1, COL_DIM, tw - 28);
    return 70;
}

static int paint_host(struct app *a, int y)
{
    struct wlwin *w = &a->win;
    int x = SIDE_W + PAD, cw = content_w(a);
    char v[160], v2[160];
    if (a->host_tab == 0) {
        int on = 0, failed = 0;
        for (int i = 0; i < a->nu; i++) {
            on += unit_on(&a->u[i]) && strstr(a->u[i].name, ".service") != NULL;
            failed += unit_failed(&a->u[i]);
        }
        int n = cw >= 760 ? 4 : 2, gap = 12, tw = (cw - gap * (n - 1)) / n;
        const char *vals[4];
        char t0[32], t1[32], t2[32], t3[48];
        lm_sysinfo_format_uptime(a->uptime_s, t0, sizeof(t0));
        snprintf(t1, sizeof(t1), "%d running", on);
        snprintf(t2, sizeof(t2), "%d", failed);
        if (a->updates >= 0)
            snprintf(t3, sizeof(t3), "%d", a->updates);
        else
            snprintf(t3, sizeof(t3), "%s", "?");
        vals[0] = t0;
        vals[1] = t1;
        vals[2] = t2;
        vals[3] = t3;
        const char *labs[4] = { "Up for", "Services", "Failed services", a->reboot ? "Updates (restart needed)" : "Updates" };
        uint32_t cols[4] = { COL_BRIGHT, lm_theme.ok, failed ? lm_theme.error : COL_BRIGHT, a->updates > 0 || a->reboot ? lm_theme.warn : COL_BRIGHT };
        for (int i = 0; i < 4; i++) {
            int col = i % n, row = i / n;
            tile(a, x + col * (tw + gap), y + row * (70 + gap), tw, vals[i], labs[i], cols[i]);
        }
        y += (4 / n) * (70 + gap) + 14;
        heading(a, x, y, cw, "This machine");
        y += 32;
        kv(a, x, y, cw, "Name", a->host, COL_TEXT), y += ROW_H;
        kv(a, x, y, cw, "System", a->os, COL_TEXT), y += ROW_H;
        kv(a, x, y, cw, "Kernel", a->kernel, COL_TEXT), y += ROW_H;
        if (a->model[0])
            kv(a, x, y, cw, "Computer", a->model, COL_TEXT), y += ROW_H;
        snprintf(v, sizeof(v), "%s%s%d core%s", a->cpu_model, a->cpu_model[0] ? ", " : "", a->ncores, a->ncores == 1 ? "" : "s");
        kv(a, x, y, cw, "Processor", v, COL_TEXT), y += ROW_H;
        snprintf(v, sizeof(v), "%.2f  %.2f  %.2f  (1, 5 and 15 minutes)", a->load[0], a->load[1], a->load[2]);
        kv(a, x, y, cw, "Load", v, a->load[0] > a->ncores ? lm_theme.warn : COL_TEXT), y += ROW_H;
        human_bytes((double)(a->mem_total_kb - a->mem_avail_kb) * 1024, v2, sizeof(v2));
        char tot[32];
        human_bytes((double)a->mem_total_kb * 1024, tot, sizeof(tot));
        snprintf(v, sizeof(v), "%.40s of %.30s in use", v2, tot);
        kv(a, x, y, cw, "Memory", v, COL_TEXT);
        if (a->mem_total_kb > 0) {
            double f = 1.0 - (double)a->mem_avail_kb / (double)a->mem_total_kb;
            bar(w, x + 180 + text_w(v) + 16, y + 5, 120, 8, f, load_colour(f));
        }
        y += ROW_H;
        if (a->swap_total_kb > 0) {
            human_bytes((double)(a->swap_total_kb - a->swap_free_kb) * 1024, v2, sizeof(v2));
            human_bytes((double)a->swap_total_kb * 1024, tot, sizeof(tot));
            snprintf(v, sizeof(v), "%.40s of %.30s in use", v2, tot);
            kv(a, x, y, cw, "Swap", v, COL_TEXT), y += ROW_H;
        }
        read_netifs(a);
        for (int i = 0; i < a->nnif; i++)
            if (a->nif[i].addr4[0]) {
                snprintf(v, sizeof(v), "%s  (%s)", a->nif[i].addr4, a->nif[i].name);
                kv(a, x, y, cw, "Address", v, COL_TEXT), y += ROW_H;
            }
        y += 12;
        heading(a, x, y, cw, "Administration");
        y += 32;
        wlwin_text(w, x, y, "Changing services and files needs administrator rights. In this first step the switches ask systemd without a", 1, COL_DIM, cw);
        y += ROW_H - 4;
        wlwin_text(w, x, y, "password: what it refuses is shown with the command to type in a terminal.", 1, COL_DIM, cw);
        y += ROW_H;
    } else if (a->host_tab == 1) {
        heading(a, x, y, cw, "Disks");
        y += 34;
        if (!a->nmnt) {
            wlwin_text(w, x, y, "No disks found.", 1, COL_DIM, cw);
            y += ROW_H;
        }
        for (int i = 0; i < a->nmnt; i++) {
            const struct mount *m = &a->mnt[i];
            wlwin_round_fill(w, x, y, cw, 64, 12, COL_CARD);
            wlwin_text_bold(w, x + 14, y + 10, m->dir, 1, COL_BRIGHT, cw / 2);
            snprintf(v, sizeof(v), "%s   %s", m->dev, m->type);
            wlwin_text(w, x + 14, y + 34, v, 1, COL_DIM, cw / 2 - 20);
            char fr[24], to[24];
            human_bytes((double)m->avail, fr, sizeof(fr));
            human_bytes((double)m->total, to, sizeof(to));
            snprintf(v, sizeof(v), "%s free of %s", fr, to);
            double f = m->total ? 1.0 - (double)m->avail / (double)m->total : 0;
            int bx = x + cw / 2, bw = cw / 2 - 14;
            wlwin_text(w, bx, y + 10, v, 1, COL_TEXT, bw);
            bar(w, bx, y + 36, bw, 10, f, load_colour(f));
            y += 74;
        }
    } else {
        heading(a, x, y, cw, "Network interfaces");
        y += 34;
        if (!a->nnif) {
            wlwin_text(w, x, y, "No network interfaces found.", 1, COL_DIM, cw);
            y += ROW_H;
        }
        for (int i = 0; i < a->nnif; i++) {
            const struct netif *n = &a->nif[i];
            int ch = 30 + 3 * ROW_H;
            wlwin_round_fill(w, x, y, cw, ch, 12, COL_CARD);
            status_dot(w, x + 18, y + 18, n->up ? 1 : 0);
            wlwin_text_bold(w, x + 32, y + 10, n->name, 1, COL_BRIGHT, cw / 2);
            snprintf(v, sizeof(v), "%s", n->state[0] ? n->state : n->up ? "up" : "down");
            if (n->speed > 0)
                snprintf(v + strlen(v), sizeof(v) - strlen(v), ", %d Mbit/s", n->speed);
            wlwin_text(w, x + 32 + lm_font_text_width_bold(n->name) + 12, y + 10, v, 1, COL_DIM, cw / 2);
            int ky = y + 34;
            kv(a, x + 32, ky, cw - 46, "IPv4", n->addr4[0] ? n->addr4 : "-", COL_TEXT), ky += ROW_H;
            kv(a, x + 32, ky, cw - 46, "IPv6", n->addr6[0] ? n->addr6 : "-", COL_TEXT), ky += ROW_H;
            kv(a, x + 32, ky, cw - 46, "Hardware address", n->mac[0] ? n->mac : "-", COL_TEXT);
            y += ch + 10;
        }
        y += 6;
        wlwin_text(w, x, y, "Changing the network comes later, with a guard that undoes a change you do not confirm within a minute.", 1, COL_DIM, cw);
        y += ROW_H;
    }
    return y;
}

static int paint_alerts(struct app *a, int y)
{
    struct wlwin *w = &a->win;
    int x = SIDE_W + PAD, cw = content_w(a);
    if (!a->nalerts) {
        wlwin_round_fill(w, x, y, cw, 64, 12, COL_CARD);
        status_dot(w, x + 22, y + 32, 1);
        wlwin_text_bold(w, x + 40, y + 14, "No alerts", 1, COL_BRIGHT, cw - 60);
        wlwin_text(w, x + 40, y + 36, a->units_ready ? "Every service runs as it should, and nothing waits for you." : "Looking ...", 1, COL_DIM, cw - 60);
        return y + 74;
    }
    for (int i = 0; i < a->nalerts; i++) {
        const struct alert *al = &a->alerts[i];
        bool h = hot(a, H_ALERT, i);
        bool clickable = al->kind == A_FAILED || al->kind == A_ERRORS;
        wlwin_round_fill(w, x, y, cw, 60, 12, h && clickable ? lm_mix_rgb(COL_CARD, COL_SEL, 0.5) : COL_CARD);
        uint32_t c = al->kind == A_FAILED || al->kind == A_DISK ? lm_theme.error : lm_theme.warn;
        wlwin_round_fill(w, x + 14, y + 20, 20, 20, 10, c);
        wlwin_text_bold(w, x + 21, y + 22, "!", 1, lm_theme.on_colour, 0);
        wlwin_text_bold(w, x + 46, y + 12, al->title, 1, COL_BRIGHT, cw - 60);
        wlwin_text(w, x + 46, y + 34, al->detail, 1, COL_DIM, cw - 60);
        if (clickable)
            add_hit(a, x, y, cw, 60, H_ALERT, i, true);
        y += 70;
    }
    return y;
}

static void fmt_log_time(long long us, char *out, size_t n)
{
    time_t t = (time_t)(us / 1000000);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(out, n, "%m-%d %H:%M:%S", &tm);
}

static uint32_t pri_colour(int pri)
{
    return pri <= 3 ? lm_theme.error : pri == 4 ? lm_theme.warn : pri == 7 ? COL_DIM : COL_TEXT;
}

static void paint_log_tools(struct app *a)
{
    struct wlwin *w = &a->win;
    int x = SIDE_W + PAD, y = HEAD_H + 6;
    wlwin_fill(w, SIDE_W, HEAD_H, w->bw - SIDE_W, TOOLS_H, COL_BG);
    static const char *const pri[] = { "All", "Warnings", "Errors" };
    static const char *const tim[] = { "This boot", "Last hour", "Today" };
    x += segmented(a, x, y, pri, 3, a->log_pri, H_LOGPRI, false) + 10;
    x += segmented(a, x, y, tim, 3, a->log_time, H_LOGTIME, false) + 10;
    if (a->log_unit[0]) {
        char chip[140];
        snprintf(chip, sizeof(chip), "%s  x", a->log_unit);
        int cw2 = text_w(chip) + 20;
        bool h = hot(a, H_UNIT_CLEAR, 0);
        wlwin_round_fill(w, x, y, cw2, 28, 14, h ? lm_theme.btn_amber_lit : lm_theme.btn_amber);
        wlwin_text(w, x + 10, y + 6, chip, 1, lm_theme.on_colour, 0);
        add_hit(a, x, y, cw2, 28, H_UNIT_CLEAR, 0, false);
        x += cw2 + 10;
    }
    int sw = LM_MAX(w->bw - PAD - x, 120);
    wlwin_round_fill(w, x, y, sw, 28, 8, a->sfocus ? lm_mix_rgb(lm_theme.field, lm_theme.accent, 0.15) : lm_theme.field);
    if (!a->search[0] && !a->sfocus)
        wlwin_text(w, x + 10, y + 6, "Search (Ctrl+F)", 1, COL_DIM, sw - 20);
    else
        wltext_paint(w, x + 10, y + 6, sw - 20, a->search, a->sfocus, COL_TEXT, COL_SEL, COL_TEXT);
    add_hit(a, x, y, sw, 28, H_SEARCH, 0, false);
}

static int paint_logs(struct app *a, int y)
{
    struct wlwin *w = &a->win;
    int x = SIDE_W + PAD, cw = content_w(a);
    if (!a->nlshown) {
        wlwin_text(w, x, y, a->log_loading ? "Reading the journal ..." : a->nlog ? "No line has that text." : "The journal has no lines for this choice.", 1,
                   COL_DIM, cw);
        return y + ROW_H;
    }
    int rh = 20, total = a->nlshown * rh;
    int first = LM_MAX((a->clip_top - y) / rh, 0), last = LM_MIN((a->clip_bottom - y) / rh + 1, a->nlshown);
    int tw = LOG_TIME_W, sx = x + tw, srcw = LOG_SRC_W;
    for (int i = first; i < last; i++) {
        const struct logline *l = &a->log[a->lshown[i]];
        int ly = y + i * rh;
        char t[32];
        fmt_log_time(l->t, t, sizeof(t));
        wlwin_text_cells(w, x, ly + 2, t, 1, COL_DIM, tw);
        wlwin_text(w, sx, ly + 2, l->src, 1, l->pri <= 4 ? pri_colour(l->pri) : lm_theme.accent, srcw - 8);
        wlwin_text_cells(w, sx + srcw, ly + 2, from_col(l->msg, a->hx), 1, pri_colour(l->pri), cw - tw - srcw);
    }
    return y + total;
}

static void graph(struct app *a, int x, int y, int gw, int gh, const double *v1, const double *v2, int n, double max, uint32_t c1, uint32_t c2)
{
    struct wlwin *w = &a->win;
    wlwin_round_fill(w, x, y, gw, gh, 10, COL_CARD);
    for (int k = 1; k < 4; k++)
        wlwin_fill(w, x + 8, y + gh * k / 4, gw - 16, 1, lm_mix_rgb(COL_CARD, COL_LINE, 0.7));
    if (n < 2 || max <= 0)
        return;
    int iw = gw - 16, ih = gh - 16;
    for (int s = 0; s < 2; s++) {
        const double *v = s ? v2 : v1;
        if (!v)
            continue;
        uint32_t c = s ? c2 : c1;
        for (int px = 0; px < iw; px++) {
            double fi = (double)px * (STAT_N - 1) / (iw - 1) - (STAT_N - n);
            if (fi < 0)
                continue;
            int i = LM_MIN((int)fi, n - 1);
            int h = (int)(v[i] / max * ih);
            h = LM_CLAMP(h, 0, ih);
            if (!s)
                wlwin_fill(w, x + 8 + px, y + 8 + ih - h, 1, h, lm_mix_rgb(COL_CARD, c, 0.55));
            else
                wlwin_fill(w, x + 8 + px, y + 8 + ih - h, 1, 2, c);
        }
    }
}

static int paint_stats(struct app *a, int y)
{
    struct wlwin *w = &a->win;
    int x = SIDE_W + PAD, cw = content_w(a), gh = 120;
    double c[STAT_N], m[STAT_N];
    for (int i = 0; i < a->nst; i++) {
        c[i] = a->st_cpu[i];
        m[i] = a->st_mem[i];
    }
    char v[160];
    snprintf(v, sizeof(v), "Processor   %d%% now", a->nst ? a->st_cpu[a->nst - 1] : 0);
    heading(a, x, y, cw, v);
    y += 30;
    graph(a, x, y, cw, gh, c, NULL, a->nst, 100, lm_theme.accent, 0);
    y += gh + 18;
    snprintf(v, sizeof(v), "Memory   %d%% in use", a->nst ? a->st_mem[a->nst - 1] : 0);
    heading(a, x, y, cw, v);
    y += 30;
    graph(a, x, y, cw, gh, m, NULL, a->nst, 100, lm_theme.ok, 0);
    y += gh + 18;
    double mx = 1024;
    for (int i = 0; i < a->nst; i++)
        mx = LM_MAX(mx, LM_MAX(a->st_rx[i], a->st_tx[i]));
    char rx[24], tx[24], top[24];
    human_bytes(a->nst ? a->st_rx[a->nst - 1] : 0, rx, sizeof(rx));
    human_bytes(a->nst ? a->st_tx[a->nst - 1] : 0, tx, sizeof(tx));
    human_bytes(mx, top, sizeof(top));
    snprintf(v, sizeof(v), "Network   in %s/s, out %s/s   (the top of the graph: %s/s)", rx, tx, top);
    heading(a, x, y, cw, v);
    y += 30;
    graph(a, x, y, cw, gh, a->st_rx, a->st_tx, a->nst, mx, lm_theme.icon_files, lm_theme.warn);
    y += gh + 10;
    wlwin_text(w, x, y, "The last five minutes, one sample a second, while this window is open. In: the filled part; out: the line.", 1, COL_DIM, cw);
    return y + ROW_H;
}

static int system_toggle(struct app *a, int x, int y, const char *what)
{
    struct wlwin *w = &a->win;
    bool h = hot(a, H_SYSTEM, 0);
    wlwin_round_fill(w, x, y + 2, 16, 16, 4, a->show_system ? lm_theme.accent : (h ? COL_SEL : lm_theme.field));
    if (a->show_system)
        wlwin_text_bold(w, x + 4, y + 1, "v", 1, lm_theme.on_colour, 0);
    char t[80];
    snprintf(t, sizeof(t), "Show the system's own %s", what);
    wlwin_text(w, x + 24, y + 1, t, 1, COL_TEXT, 0);
    add_hit(a, x, y, 24 + text_w(t), 20, H_SYSTEM, 0, true);
    return y + 30;
}

static int paint_users(struct app *a, int y)
{
    struct wlwin *w = &a->win;
    int x = SIDE_W + PAD, cw = content_w(a);
    y = system_toggle(a, x, y, "accounts");
    int c1 = x, c2 = x + 160, c3 = x + 360, c4 = x + 430;
    wlwin_text(w, c1, y, "Name", 1, COL_DIM, 0);
    wlwin_text(w, c2, y, "Full name", 1, COL_DIM, 0);
    wlwin_text(w, c3, y, "UID", 1, COL_DIM, 0);
    wlwin_text(w, c4, y, "Home and shell", 1, COL_DIM, 0);
    y += ROW_H;
    wlwin_fill(w, x, y - 4, cw, 1, COL_LINE);
    for (int i = 0; i < a->nusers; i++) {
        const struct user *u = &a->users[i];
        if (!user_shown(a, u))
            continue;
        char t[260];
        wlwin_text_bold(w, c1, y + 4, u->name, 1, COL_BRIGHT, c2 - c1 - 8);
        wlwin_text(w, c2, y + 4, u->gecos[0] ? u->gecos : "-", 1, COL_TEXT, c3 - c2 - 8);
        snprintf(t, sizeof(t), "%u", u->uid);
        wlwin_text(w, c3, y + 4, t, 1, COL_TEXT, c4 - c3 - 8);
        snprintf(t, sizeof(t), "%.120s   %.64s", u->home, u->shell);
        wlwin_text(w, c4, y + 4, t, 1, COL_DIM, x + cw - c4);
        y += ROW_H + 2;
        int gx = c1;
        if (u->admin) {
            int bw = text_w("Administrator") + 14;
            wlwin_round_fill(w, gx, y + 1, bw, 20, 10, lm_theme.accent);
            wlwin_text(w, gx + 7, y + 3, "Administrator", 1, lm_theme.on_colour, 0);
            gx += bw + 10;
        }
        snprintf(t, sizeof(t), "Groups: %s", u->groups[0] ? u->groups : "-");
        wlwin_text(w, gx, y + 3, t, 1, COL_DIM, x + cw - gx);
        y += ROW_H + 6;
        wlwin_fill(w, x, y - 3, cw, 1, lm_mix_rgb(COL_BG, COL_LINE, 0.7));
    }
    y += 10;
    wlwin_text(w, x, y, "Adding people, changing passwords and groups comes in a later step (it needs administrator rights).", 1, COL_DIM, cw);
    return y + ROW_H;
}

/* "a, b, c": the people whose own group it is, then the members the group names. */
static void group_members(const struct app *a, const struct group *g, char *out, size_t n)
{
    size_t l = 0;
    out[0] = 0;
    for (int k = 0; k < a->nusers; k++)
        if (a->users[k].gid == g->gid && !in_list(g->members, a->users[k].name) && l + strlen(a->users[k].name) + 3 < n)
            l += (size_t)snprintf(out + l, n - l, "%s%s", l ? ", " : "", a->users[k].name);
    for (const char *s = g->members; *s;) {
        size_t k = strcspn(s, ",");
        if (k && l + k + 3 < n)
            l += (size_t)snprintf(out + l, n - l, "%s%.*s", l ? ", " : "", (int)k, s);
        s += k + (s[k] ? 1 : 0);
    }
}

static int paint_groups(struct app *a, int y)
{
    struct wlwin *w = &a->win;
    int x = SIDE_W + PAD, cw = content_w(a);
    y = system_toggle(a, x, y, "groups");
    int c1 = x, c2 = x + 180, c3 = x + 260;
    wlwin_text(w, c1, y, "Group", 1, COL_DIM, 0);
    wlwin_text(w, c2, y, "GID", 1, COL_DIM, 0);
    wlwin_text(w, c3, y, "Members", 1, COL_DIM, 0);
    y += ROW_H;
    wlwin_fill(w, x, y - 4, cw, 1, COL_LINE);
    for (int i = 0; i < a->ngroups; i++) {
        const struct group *g = &a->groups[i];
        if (!group_shown(a, g))
            continue;
        char t[600] = "";
        group_members(a, g, t, sizeof(t));
        wlwin_text_bold(w, c1, y + 4, g->name, 1, COL_BRIGHT, c2 - c1 - 8);
        char gid[16];
        snprintf(gid, sizeof(gid), "%u", g->gid);
        wlwin_text(w, c2, y + 4, gid, 1, COL_TEXT, c3 - c2 - 8);
        wlwin_text(w, c3, y + 4, t[0] ? t : "-", 1, COL_DIM, x + cw - c3);
        y += ROW_H + 4;
        wlwin_fill(w, x, y - 2, cw, 1, lm_mix_rgb(COL_BG, COL_LINE, 0.5));
    }
    return y + ROW_H;
}

static const char *state_word(const struct unit *u)
{
    if (!u)
        return "not found";
    if (unit_failed(u))
        return "failed";
    if (!strcmp(u->active, "active"))
        return !strcmp(u->sub, "listening") ? "listening" : !strcmp(u->sub, "exited") ? "done" : "running";
    if (!strcmp(u->active, "activating"))
        return "starting";
    if (!strcmp(u->active, "deactivating"))
        return "stopping";
    return "stopped";
}

static int paint_service(struct app *a, int y)
{
    struct wlwin *w = &a->win;
    int x = SIDE_W + PAD, cw = content_w(a);
    const struct entry *e = cur_entry(a);
    if (!e)
        return y;
    if (e->k) {
        wlwin_text(w, x, y, e->k->blurb, 1, COL_TEXT, cw);
        y += ROW_H + 10;
    }
    heading(a, x, y, cw, "Status");
    y += 32;
    const struct unit *pu = find_unit(a, e->units[e->primary]);
    char v[300];
    for (int j = 0; j < e->nunits; j++) {
        const struct unit *u = find_unit(a, e->units[j]);
        int st = unit_on(u) ? 1 : unit_failed(u) ? -1 : 0;
        status_dot(&a->win, x + 4, y + 8, st);
        snprintf(v, sizeof(v), "%s%s", state_word(u), u && u->file[0] ? (!strcmp(u->file, "enabled") ? ", starts at boot" :
                 !strcmp(u->file, "disabled") ? ", does not start at boot" : !strcmp(u->file, "masked") ? ", masked (cannot start)" : "") : "");
        wlwin_text(w, x + 16, y, e->units[j], 1, COL_BRIGHT, 260);
        wlwin_text(w, x + 280, y, v, 1, st < 0 ? lm_theme.error : COL_TEXT, cw - 330);
        if (e->nunits > 1) {                                            /* a switch for every unit of the entry */
            draw_switch(a, x + cw - 40, y - 1, 40, 20, switch_on(a, e, j), hot(a, H_USWITCH, j));
            add_hit(a, x + cw - 40, y - 1, 40, 20, H_USWITCH, j, true);
        }
        y += ROW_H;
    }
    y += 6;
    if (a->show.valid && pu && !strcmp(a->show.unit, pu->name)) {
        if (a->show.since[0] && unit_on(pu))
            kv(a, x, y, cw, "Running since", a->show.since, COL_TEXT), y += ROW_H;
        if (a->show.pid > 0) {
            snprintf(v, sizeof(v), "%ld", a->show.pid);
            kv(a, x, y, cw, "Main process", v, COL_TEXT), y += ROW_H;
        }
        if (a->show.mem >= 0) {
            human_bytes((double)a->show.mem, v, sizeof(v));
            kv(a, x, y, cw, "Memory", v, COL_TEXT), y += ROW_H;
        }
        if (a->show.restarts > 0) {
            snprintf(v, sizeof(v), "%d", a->show.restarts);
            kv(a, x, y, cw, "Restarted by systemd", v, lm_theme.warn), y += ROW_H;
        }
        if (a->show.path[0])
            kv(a, x, y, cw, "Unit file", a->show.path, COL_DIM), y += ROW_H;
    }
    if (e->k && e->k->ports[0]) {
        int px = x + 180;
        wlwin_text(w, x, y, "Ports", 1, COL_DIM, 170);
        for (int i = 0; i < 4 && e->k->ports[i]; i++) {
            bool open = port_open(a, e->k->ports[i]);
            snprintf(v, sizeof(v), "%d %s", e->k->ports[i], open ? "open" : "closed");
            int bw = text_w(v) + 16;
            wlwin_round_fill(w, px, y - 1, bw, 20, 10, open ? lm_mix_rgb(COL_BG, lm_theme.ok, 0.35) : lm_theme.field);
            wlwin_text(w, px + 8, y + 1, v, 1, open ? COL_BRIGHT : COL_DIM, 0);
            px += bw + 8;
        }
        y += ROW_H + 2;
    }
    if (e->k) {
        int shown = 0;
        y += 10;
        heading(a, x, y, cw, "Settings files");
        y += 32;
        const char *s = e->k->configs;
        char path[200];
        int idx = 0;
        while (next_word(&s, path, sizeof(path))) {
            int i = idx++;
            if (!exists(path))
                continue;
            bool h = hot(a, H_FILE, i);
            bool dir = is_dir(path);
            char lab[240];
            snprintf(lab, sizeof(lab), "%s%s", path, dir ? "/" : "");
            wlwin_text(w, x, y, lab, 1, h ? lm_theme.text_bright : lm_theme.accent, cw - 150);
            if (h)
                wlwin_fill(w, x, y + LM_FONT_H, text_w(lab), 1, lm_theme.accent);
            wlwin_text(w, x + LM_MIN(text_w(lab), cw - 150) + 12, y, dir ? "folder" : "", 1, COL_DIM, 0);
            add_hit(a, x, y - 2, LM_MIN(text_w(lab), cw - 150), ROW_H, H_FILE, i, true);
            y += ROW_H;
            shown++;
        }
        if (!shown)
            wlwin_text(w, x, y, "None of the usual files is here.", 1, COL_DIM, cw), y += ROW_H;
    }
    y += 10;
    heading(a, x, y, cw - 140, "Recent log");
    pill(a, x + cw - 130, y - 6, "Open in Logs", H_OPEN_LOGS, 0, true);
    y += 32;
    bool got = !strcmp(a->ulog_for, e->units[e->primary]);
    if (!got || !a->nulog)
        wlwin_text(w, x, y, got ? "The journal has nothing about it." : "Reading ...", 1, COL_DIM, cw), y += ROW_H;
    for (int i = 0; got && i < a->nulog; i++) {
        const char *l = a->ulog[i];
        uint32_t c = strcasestr(l, "error") || strcasestr(l, "fail") ? lm_theme.error : strcasestr(l, "warn") ? lm_theme.warn : COL_TEXT;
        wlwin_text_cells(w, x, y, from_col(l, a->hx), 1, c, cw);
        y += 18;
    }
    return y + 8;
}

static bool all_matches(const struct app *a, const struct unit *u)
{
    return strstr(u->name, ".service") && unit_usable(u) && (contains_ci(u->name, a->all_filter) || contains_ci(u->desc, a->all_filter));
}

static void paint_all_tools(struct app *a)
{
    struct wlwin *w = &a->win;
    int x = SIDE_W + PAD, y = HEAD_H + 6;
    wlwin_fill(w, SIDE_W, HEAD_H, w->bw - SIDE_W, TOOLS_H, COL_BG);
    int sw = LM_MIN(w->bw - PAD - x, 360);
    wlwin_round_fill(w, x, y, sw, 28, 8, a->sfocus ? lm_mix_rgb(lm_theme.field, lm_theme.accent, 0.15) : lm_theme.field);
    if (!a->all_filter[0] && !a->sfocus)
        wlwin_text(w, x + 10, y + 6, "Filter (Ctrl+F)", 1, COL_DIM, sw - 20);
    else
        wltext_paint(w, x + 10, y + 6, sw - 20, a->all_filter, a->sfocus, COL_TEXT, COL_SEL, COL_TEXT);
    add_hit(a, x, y, sw, 28, H_SEARCH, 0, false);
}

static int paint_all(struct app *a, int y)
{
    struct wlwin *w = &a->win;
    int x = SIDE_W + PAD, cw = content_w(a);
    int rh = ROW_H + 2, row = 0;
    for (int pass = 0; pass < 3; pass++)                                /* failed, running, the rest */
        for (int i = 0; i < a->nu; i++) {
            const struct unit *u = &a->u[i];
            if (!all_matches(a, u))
                continue;
            int grp = unit_failed(u) ? 0 : unit_on(u) ? 1 : 2;
            if (grp != pass)
                continue;
            int ry = y + row * rh;
            row++;
            if (ry + rh < a->clip_top || ry > a->clip_bottom)
                continue;
            bool h = hot(a, H_ALLROW, i);
            if (h)
                wlwin_round_fill(w, x - 6, ry, cw + 12, rh - 2, 6, lm_mix_rgb(COL_BG, COL_SEL, 0.5));
            status_dot(w, x + 4, ry + rh / 2 - 1, grp == 0 ? -1 : grp == 1 ? 1 : 0);
            wlwin_text(w, x + 16, ry + 4, u->name, 1, COL_BRIGHT, 280);
            wlwin_text(w, x + 300, ry + 4, state_word(u), 1, grp == 0 ? lm_theme.error : COL_TEXT, 90);
            wlwin_text(w, x + 390, ry + 4, u->file, 1, COL_DIM, 80);
            wlwin_text(w, x + 480, ry + 4, u->desc, 1, COL_DIM, cw - 480);
            add_hit(a, x - 6, ry, cw + 12, rh - 2, H_ALLROW, i, true);
        }
    if (!row)
        wlwin_text(w, x, y, a->units_ready ? "No service has that name." : "Asking systemd ...", 1, COL_DIM, cw), row = 1;
    return y + row * rh;
}

/* ---- the card that asks before a service is turned off ----------------------------------------------------------------------- */

static void card_rect(const struct app *a, struct wlcard *c)
{
    c->w = LM_MIN(520, a->win.bw - 16);
    c->h = LM_MIN(190, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static void paint_card(struct app *a)
{
    struct wlwin *w = &a->win;
    const struct entry *e = cur_entry(a);
    if (!e)
        return;
    struct wlcard c;
    card_rect(a, &c);
    char title[160], l1[240], l2[240] = "";
    snprintf(title, sizeof(title), "Turn off %s?", e->nunits > 1 ? e->units[a->confirm_unit < e->nunits ? a->confirm_unit : 0] : e->title);
    wlcard_frame(w, &c, c.w, c.h, title, lm_theme.warn, COL_BG, COL_BRIGHT);
    snprintf(l1, sizeof(l1), "This stops %s and keeps it from starting at boot.", e->units[a->confirm_unit < e->nunits ? a->confirm_unit : 0]);
    if (e->k && e->k->ports[0] == 22)
        snprintf(l2, sizeof(l2), "%s", "If you are connected over SSH, you lose the connection and cannot log in again from the network.");
    else if (e->k && !strcmp(e->k->abbr, "Net"))
        snprintf(l2, sizeof(l2), "%s", "The machine may lose its network connection.");
    else if (e->k && !strcmp(e->k->abbr, "FW"))
        snprintf(l2, sizeof(l2), "%s", "Every port is then open to the network.");
    wlwin_text(w, c.x + WLCARD_PAD, c.y + 48, l1, 1, COL_TEXT, c.w - 2 * WLCARD_PAD);
    if (l2[0])
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 48 + ROW_H + 2, l2, 1, lm_theme.warn, c.w - 2 * WLCARD_PAD);
    const char *labels[2] = { "Cancel", "Turn off" };
    uint32_t cols[2] = { lm_theme.btn_grey, lm_theme.btn_red };
    wlcard_buttons(w, &c, labels, 2, cols, a->card_hover, a->card_down, lm_theme.on_colour);
}

/* ---- the whole picture ----------------------------------------------------------------------------------------------------- */

static void dump(struct app *a);

/* The bar under a log whose lines do not fit (columns); wlsbar_on(flipped) false when there is nothing to scroll. */
static struct wlsbar side_ways(const struct app *a)
{
    int n = 0, vis = 0;
    if (a->page == P_LOGS) {
        n = a->nlshown ? a->lmax : 0;
        vis = (content_w(a) - LOG_TIME_W - LOG_SRC_W) / LM_FONT_W;
    } else if (a->page == P_SERVICE) {
        const struct entry *e = cur_entry(a);
        n = e && !strcmp(a->ulog_for, e->units[e->primary]) ? a->umax : 0;
        vis = content_w(a) / LM_FONT_W;
    }
    return (struct wlsbar){ SIDE_W, a->win.bh - STATUS_H - wlsbar_w(), a->win.bw - SIDE_W - wlsbar_w(), wlsbar_w(), n, LM_MAX(vis, 1), a->hx };
}

static int side_ways_h(const struct app *a)
{
    struct wlsbar h = side_ways(a), f = wlsbar_flip(&h);
    return wlsbar_on(&f) ? wlsbar_w() : 0;
}

static void hscroll(struct app *a, int cols)
{
    struct wlsbar h = side_ways(a);
    a->hx = LM_CLAMP(a->hx + cols, 0, LM_MAX(h.n - h.vis, 0));
    a->win.redraw = true;
}

static struct wlsbar content_bar(const struct app *a)
{
    int top = content_top(a), h = a->win.bh - STATUS_H - side_ways_h(a) - top;
    return (struct wlsbar){ a->win.bw - wlsbar_w(), top, wlsbar_w(), h, a->content_h, h, a->scroll };
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    a->nhits = 0;
    build_alerts(a);
    wlwin_fill(w, 0, 0, w->bw, w->bh, COL_BG);
    struct wlsbar hb = side_ways(a);
    a->hx = LM_CLAMP(a->hx, 0, LM_MAX(hb.n - hb.vis, 0));
    int hh = side_ways_h(a);
    int top = content_top(a), bottom = w->bh - STATUS_H, view = bottom - hh - top;
    a->clip_top = top;
    a->clip_bottom = bottom - hh;
    int y0 = top + 18;
    /* the content first (scrolled), then the header and the bars over its ends */
    int maxs = LM_MAX(a->content_h - view, 0);
    a->scroll = LM_CLAMP(a->scroll, 0, maxs);
    int y = y0 - a->scroll, end = y;
    switch (a->page) {
    case P_HOST: end = paint_host(a, y); break;
    case P_ALERTS: end = paint_alerts(a, y); break;
    case P_LOGS: end = paint_logs(a, y); break;
    case P_STATS: end = paint_stats(a, y); break;
    case P_USERS: end = paint_users(a, y); break;
    case P_GROUPS: end = paint_groups(a, y); break;
    case P_SERVICE: end = paint_service(a, y); break;
    case P_SVCS: end = paint_all(a, y); break;
    }
    int ch = end - y + 18 + 10;
    if (ch != a->content_h) {                                           /* the height changed (a list came): clamp again on the next picture */
        a->content_h = ch;
        int m = LM_MAX(a->content_h - view, 0);
        if (a->scroll > m)
            w->redraw = true;
    }
    char sub[300];
    const struct entry *e = cur_entry(a);
    switch (a->page) {
    case P_HOST: {
        char up[32];
        lm_sysinfo_format_uptime(a->uptime_s, up, sizeof(up));
        snprintf(sub, sizeof(sub), "%s  -  up %s", a->os, up);
        paint_header(a, a->host, sub, 1, lm_theme.icon_settings, "");
        static const char *const tabs[] = { "Overview", "Storage", "Network" };
        int tw = text_w("Overview") + text_w("Storage") + text_w("Network") + 3 * 26 + 4;
        segmented(a, w->bw - PAD - tw, (HEAD_H - 28) / 2, tabs, 3, a->host_tab, H_TAB, false);
        break;
    }
    case P_ALERTS:
        snprintf(sub, sizeof(sub), "%s", a->nalerts ? "What needs a look" : "Nothing needs a look");
        paint_header(a, "Alerts", sub, 0, lm_theme.icon_bell, "!");
        pill(a, w->bw - PAD - text_w("Check again") - 28, (HEAD_H - 26) / 2, "Check again", H_RELOAD, 0, false);
        break;
    case P_LOGS:
        snprintf(sub, sizeof(sub), "%d line%s%s", a->nlshown, a->nlshown == 1 ? "" : "s", a->nlog >= 2000 ? " (the newest 2000)" : "");
        paint_header(a, "Logs", a->log_loading ? "Reading ..." : sub, 0, lm_theme.icon_note, "Log");
        pill(a, w->bw - PAD - text_w("Read again") - 28, (HEAD_H - 26) / 2, "Read again", H_RELOAD, 0, false);
        paint_log_tools(a);
        break;
    case P_STATS:
        paint_header(a, "Stats", "Processor, memory and network", 0, lm_theme.icon_monitor, "%");
        break;
    case P_USERS:
        paint_header(a, "Users", "The people who can log in to this machine", 0, lm_theme.icon_files, "U");
        break;
    case P_GROUPS:
        paint_header(a, "Groups", "What the accounts may do together", 0, lm_theme.icon_overview, "G");
        break;
    case P_SERVICE:
        if (e) {
            bool on = switch_on(a, e, e->primary);
            const char *word = on ? "On" : unit_failed(find_unit(a, e->units[e->primary])) ? "Failed" : "Off";
            snprintf(sub, sizeof(sub), "%s  -  %s", word, e->units[e->primary]);
            paint_header(a, e->title, sub, 0, e->hue, e->abbr);
            paint_switch(a, on);
        }
        break;
    case P_SVCS: {
        int n = 0, failed = 0;
        for (int i = 0; i < a->nu; i++)
            if (strstr(a->u[i].name, ".service") && unit_usable(&a->u[i])) {
                n++;
                failed += unit_failed(&a->u[i]);
            }
        snprintf(sub, sizeof(sub), "%d services, %d failed", n, failed);
        paint_header(a, "All Services", sub, 0, lm_theme.icon_generic, "All");
        pill(a, w->bw - PAD - text_w("Read again") - 28, (HEAD_H - 26) / 2, "Read again", H_RELOAD, 0, false);
        paint_all_tools(a);
        break;
    }
    }
    if (hh) {                                                           /* the content ends above the sideways bar */
        hb = side_ways(a);
        wlwin_fill(w, SIDE_W, bottom - hh, w->bw - SIDE_W, hh, COL_BG);
        wlsbar_h_paint(w, &hb, a->hb_drag || wlsbar_h_has(&hb, a->px, a->py));
    }
    struct wlsbar sb = content_bar(a);
    wlsbar_paint(w, &sb, a->sb_drag || wlsbar_has(&sb, a->px, a->py));
    paint_side(a);
    wlwin_fill(w, 0, bottom, w->bw, STATUS_H, lm_theme.bar);
    wlwin_fill(w, 0, bottom, w->bw, 1, COL_LINE);
    const char *hint;
    switch (a->page) {
    case P_LOGS: hint = "Ctrl+F search   Esc clears it   Ctrl+R read again   PgUp / PgDn scroll   Left / Right long lines"; break;
    case P_SERVICE: hint = "The switch turns the service on or off (and at boot)   Ctrl+R read again"; break;
    case P_SVCS: hint = "Click a service to open its page   Ctrl+F filter"; break;
    default: hint = "Up / Down: the sidebar   Ctrl+R read again   Ctrl+Q close"; break;
    }
    if (a->msg[0] && now_ms() < a->msg_until)
        wlwin_text(w, 10, bottom + 4, a->msg, 1, lm_theme.caution, w->bw - 20);
    else
        wlwin_text(w, 10, bottom + 4, !a->units_ready || a->action_busy || (a->page == P_LOGS && a->log_loading) ? "Working ..." : hint, 1, COL_DIM,
                   w->bw - 20);
    if (a->confirm)
        paint_card(a);
    dump(a);
}

/* $MELLAGUI_SERVER_DUMP: what is on the screen, for the tests. */
static void dump(struct app *a)
{
    const char *path = getenv("MELLAGUI_SERVER_DUMP");
    if (!path || !*path)
        return;
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    const struct entry *e = cur_entry(a);
    fprintf(f, "page=%s tab=%d units=%d ready=%d confirm=%d busy=%d\n", PAGE_NAMES[a->page], a->host_tab, a->nu, a->units_ready ? 1 : 0, a->confirm,
            a->action_busy ? 1 : 0);
    for (int i = 0; i < a->nside; i++) {
        const struct side_item *s = &a->side[i];
        if (s->kind == S_ENTRY)
            fprintf(f, "side entry %s state=%d units=%d\n", s->label, entry_state(a, &a->ent[s->entry]), a->ent[s->entry].nunits);
        else if (s->kind == S_PAGE)
            fprintf(f, "side page %s here=%d\n", s->label, side_is_here(a, s) ? 1 : 0);
    }
    if (a->page == P_SERVICE && e) {
        fprintf(f, "service %s primary=%s state=%d\n", e->title, e->units[e->primary], entry_state(a, e));
        for (int j = 0; j < e->nunits; j++)
            fprintf(f, "unit %s\n", e->units[j]);
        fprintf(f, "show valid=%d unit=%s pid=%ld\n", a->show.valid ? 1 : 0, a->show.unit, a->show.pid);
        fprintf(f, "ulog %d for=%s\n", a->nulog, a->ulog_for);
    }
    if (a->page == P_LOGS) {
        fprintf(f, "logs %d shown %d pri=%d time=%d unit=%s search=%s\n", a->nlog, a->nlshown, a->log_pri, a->log_time, a->log_unit, a->search);
        for (int i = 0; i < a->nlshown && i < 50; i++)
            fprintf(f, "log %d %s %s\n", a->log[a->lshown[i]].pri, a->log[a->lshown[i]].src, a->log[a->lshown[i]].msg);
    }
    for (int i = 0; i < a->nalerts; i++)
        fprintf(f, "alert %d %s\n", a->alerts[i].kind, a->alerts[i].title);
    if (a->page == P_USERS)
        for (int i = 0; i < a->nusers; i++)
            if (user_shown(a, &a->users[i]))
                fprintf(f, "user %s admin=%d groups=%s\n", a->users[i].name, a->users[i].admin ? 1 : 0, a->users[i].groups);
    if (a->page == P_GROUPS)
        for (int i = 0; i < a->ngroups; i++)
            if (group_shown(a, &a->groups[i]))
            {
                char t[600];
                group_members(a, &a->groups[i], t, sizeof(t));
                fprintf(f, "group %s members=%s\n", a->groups[i].name, t);
            }
    {
        struct wlsbar side = side_bar(a), ways = side_ways(a);
        fprintf(f, "side top=%d total=%d rows=%d\n", side.top, side.n, side.vis);
        fprintf(f, "ways hx=%d cols=%d vis=%d\n", ways.top, ways.n, ways.vis);
    }
    fprintf(f, "msg=%s\n", a->msg[0] && now_ms() < a->msg_until ? a->msg : "");
    fprintf(f, "ok\n");
    fclose(f);
    rename(tmp, path);
}

/* ---- input ----------------------------------------------------------------------------------------------------------------- */

static int hit_at(const struct app *a, double px, double py)
{
    for (int i = a->nhits - 1; i >= 0; i--) {
        const struct hit *h = &a->hits[i];
        if (px >= h->x && px < h->x + h->w && py >= h->y && py < h->y + h->h)
            return i;
    }
    return -1;
}

static void side_step(struct app *a, int dir)
{
    int here = -1;
    for (int i = 0; i < a->nside; i++)
        if (side_is_here(a, &a->side[i]))
            here = i;
    for (int i = here + dir; i >= 0 && i < a->nside; i += dir)
        if (a->side[i].kind != S_HEAD) {
            go_page(a, a->side[i].page, a->side[i].kind == S_ENTRY ? a->side[i].entry : 0);
            int y = 8;                                                  /* keep it in view */
            for (int k = 0; k < i; k++)
                y += side_item_h(&a->side[k]);
            if (y - a->side_top < 0)
                a->side_top = y - 8;
            else if (y + SIDE_ROW - a->side_top > side_rows_h(a))
                a->side_top = y + SIDE_ROW - side_rows_h(a) + 8;
            return;
        }
}

static void reload(struct app *a)
{
    read_accounts(a);
    read_updates(a);
    read_mounts(a);
    queue_refresh(a);
    queue_errs(a);
    if (a->page == P_LOGS)
        queue_log(a);
    queue_page(a);
    msg(a, "%s", "Reading again ...");
}

static void press_hit(struct app *a, const struct hit *h)
{
    switch (h->kind) {
    case H_SIDE: {
        const struct side_item *s = &a->side[h->arg];
        go_page(a, s->page, s->kind == S_ENTRY ? s->entry : 0);
        a->sfocus = false;
        break;
    }
    case H_TAB:
        a->host_tab = h->arg;
        a->scroll = 0;
        queue_page(a);
        break;
    case H_SWITCH: {
        const struct entry *e = cur_entry(a);
        if (e)
            press_switch(a, e->primary);
        break;
    }
    case H_USWITCH:
        press_switch(a, h->arg);
        break;
    case H_FILE: {
        const struct entry *e = cur_entry(a);
        if (!e || !e->k)
            break;
        const char *s = e->k->configs;
        char path[200];
        for (int i = 0; next_word(&s, path, sizeof(path)); i++)
            if (i == h->arg) {
                open_path(a, path);
                break;
            }
        break;
    }
    case H_OPEN_LOGS: {
        const struct entry *e = cur_entry(a);
        if (!e)
            break;
        snprintf(a->log_unit, sizeof(a->log_unit), "%s", e->units[e->primary]);
        a->search[0] = 0;
        go_page(a, P_LOGS, 0);
        queue_log(a);
        break;
    }
    case H_ALERT: {
        const struct alert *al = &a->alerts[h->arg];
        if (al->kind == A_FAILED && al->arg < a->nu) {
            char name[100];
            snprintf(name, sizeof(name), "%s", a->u[al->arg].name);
            open_unit(a, name);
        } else if (al->kind == A_ERRORS) {
            a->log_pri = 2;
            a->log_time = 0;
            a->log_unit[0] = 0;
            a->search[0] = 0;
            go_page(a, P_LOGS, 0);
            queue_log(a);
        }
        break;
    }
    case H_LOGPRI:
        a->log_pri = h->arg;
        queue_log(a);
        break;
    case H_LOGTIME:
        a->log_time = h->arg;
        queue_log(a);
        break;
    case H_UNIT_CLEAR:
        a->log_unit[0] = 0;
        queue_log(a);
        break;
    case H_SEARCH:
        a->sfocus = true;
        break;
    case H_ALLROW:
        if (h->arg < a->nu) {
            char name[100];
            snprintf(name, sizeof(name), "%s", a->u[h->arg].name);
            open_unit(a, name);
        }
        break;
    case H_SYSTEM:
        a->show_system = !a->show_system;
        break;
    case H_RELOAD:
        reload(a);
        break;
    default:
        break;
    }
    a->win.redraw = true;
}

static void card_answer(struct app *a, int k)
{
    a->confirm = 0;
    if (k == 1)
        switch_unit(a, a->confirm_unit, false);
    a->win.redraw = true;
}

static void pointer_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    switch (op) {
    case LM_WL_POINTER_EVT_ENTER:
        a->px = lm_fixed_to_double(args[2].f);
        a->py = lm_fixed_to_double(args[3].f);
        break;
    case LM_WL_POINTER_EVT_LEAVE:
        a->hover = -1;
        a->sb_drag = a->side_drag = a->hb_drag = false;
        w->redraw = true;
        break;
    case LM_WL_POINTER_EVT_MOTION: {
        a->px = lm_fixed_to_double(args[1].f);
        a->py = lm_fixed_to_double(args[2].f);
        if (a->confirm) {
            struct wlcard c;
            card_rect(a, &c);
            if (!wlcard_drag_motion(w, &c, a->px, a->py)) {
                int k = wlcard_button_at(&c, 2, (int)a->px, (int)a->py);
                if (k != a->card_hover) {
                    a->card_hover = k;
                    w->redraw = true;
                }
            } else {
                w->redraw = true;
            }
            break;
        }
        if (a->sb_drag) {
            struct wlsbar sb = content_bar(a);
            a->scroll = wlsbar_drag(&sb, a->py, a->sb_grab);
            w->redraw = true;
            break;
        }
        if (a->side_drag) {
            struct wlsbar s = side_bar(a);
            a->side_top = wlsbar_drag(&s, a->py, a->sb_grab);
            w->redraw = true;
            break;
        }
        if (a->hb_drag) {
            struct wlsbar s = side_ways(a);
            a->hx = wlsbar_h_drag(&s, a->px, a->sb_grab);
            w->redraw = true;
            break;
        }
        int h = hit_at(a, a->px, a->py);
        if (h != a->hover) {
            a->hover = h;
            w->redraw = true;
        }
        break;
    }
    case LM_WL_POINTER_EVT_BUTTON: {
        a->clip.serial = args[0].u;
        bool left = args[2].u == 272, down = args[3].u == 1;
        if (a->confirm) {
            if (!left)
                break;
            struct wlcard c;
            card_rect(a, &c);
            int k = wlcard_button_at(&c, 2, (int)a->px, (int)a->py);
            if (down) {
                if (k >= 0)
                    a->card_down = k;
                else if (wlcard_drag_press(w, &c, a->px, a->py))
                    ;
                else if (!wlcard_has(&c, (int)a->px, (int)a->py))
                    a->confirm = 0;
            } else {
                wlcard_drag_release(w);
                if (a->card_down >= 0 && a->card_down == k)
                    card_answer(a, k);
                a->card_down = -1;
            }
            w->redraw = true;
            break;
        }
        if (!down) {
            a->sb_drag = a->side_drag = a->hb_drag = false;
            w->redraw = true;
            break;
        }
        if (!left)
            break;
        struct wlsbar side = side_bar(a);
        int rs = wlsbar_press(&side, a->px, a->py, &a->side_top, &a->sb_grab);
        if (rs) {
            a->side_drag = rs == 1;
            w->redraw = true;
            break;
        }
        struct wlsbar ways = side_ways(a);
        int rh = wlsbar_h_press(&ways, a->px, a->py, &a->hx, &a->sb_grab);
        if (rh) {
            a->hb_drag = rh == 1;
            w->redraw = true;
            break;
        }
        struct wlsbar sb = content_bar(a);
        int r = wlsbar_press(&sb, a->px, a->py, &a->scroll, &a->sb_grab);
        if (r == 1) {
            a->sb_drag = true;
            break;
        }
        if (r == 2) {
            w->redraw = true;
            break;
        }
        int h = hit_at(a, a->px, a->py);
        bool was_focus = a->sfocus;
        if (h < 0 || a->hits[h].kind != H_SEARCH)
            a->sfocus = false;
        if (h >= 0) {
            struct hit copy = a->hits[h];
            if (copy.kind == H_SEARCH && was_focus)
                wltext_click(a->page == P_SVCS ? a->all_filter : a->search, (int)a->px - copy.x - 10, (w->mods & LM_MOD_SHIFT) != 0);
            press_hit(a, &copy);
        }
        w->redraw = true;
        break;
    }
    case LM_WL_POINTER_EVT_AXIS:
        if (a->px >= SIDE_W && (args[1].u == 1 || (w->mods & LM_MOD_SHIFT))) {          /* sideways: a sideways wheel, or Shift */
            if (args[2].f)
                hscroll(a, args[2].f > 0 ? HSTEP : -HSTEP);
            break;
        }
        if (args[1].u == 0) {
            double v = lm_fixed_to_double(args[2].f);
            if (a->px < SIDE_W) {
                a->side_top += v > 0 ? 3 * SIDE_ROW / 2 : -3 * SIDE_ROW / 2;
                side_keep_visible(a);
            } else {
                a->scroll += v > 0 ? 60 : v < 0 ? -60 : 0;
                a->scroll = LM_MAX(a->scroll, 0);
            }
            w->redraw = true;
        }
        break;
    }
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op != LM_WL_KEYBOARD_EVT_KEY)
        return;
    a->clip.serial = args[0].u;
    if (args[3].u == 0)
        return;
    uint32_t ks = lm_keymap_keysym(args[2].u, w->mods);
    bool ctrl = (w->mods & LM_MOD_CTRL) != 0;
    char txt[8];
    int tl = lm_keysym_to_utf8(ks, txt);
    char c = tl == 1 ? (char)tolower((unsigned char)txt[0]) : 0;
    w->redraw = true;
    if (a->confirm) {
        if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
            card_answer(a, 1);
        else if (ks == LM_KS_Escape || c == 'n')
            card_answer(a, 0);
        return;
    }
    if (ctrl && c == 'q') {
        w->running = false;
        return;
    }
    if (ctrl && c == 'r') {
        reload(a);
        return;
    }
    if (ctrl && c == 'f') {
        if (a->page != P_SVCS && a->page != P_LOGS)
            go_page(a, P_LOGS, 0);
        a->sfocus = true;
        return;
    }
    int view = w->bh - STATUS_H - side_ways_h(a) - content_top(a);
    if (a->sfocus) {
        char *buf = a->page == P_SVCS ? a->all_filter : a->search;
        size_t max = a->page == P_SVCS ? sizeof(a->all_filter) : sizeof(a->search);
        if (ks == LM_KS_Escape) {
            buf[0] = 0;
            a->sfocus = false;
        } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter || ks == LM_KS_Tab) {
            a->sfocus = false;
        } else if (ks == LM_KS_Page_Up || ks == LM_KS_Page_Down) {
            a->scroll += ks == LM_KS_Page_Up ? -(view - 40) : view - 40;
            return;
        } else {
            wltext_edit(&a->clip, buf, max, ks, w->mods);
        }
        if (a->page == P_LOGS) {
            log_filter(a);
            a->hx = 0;
            a->scroll = INT_MAX / 2;
        } else {
            a->scroll = 0;
        }
        return;
    }
    if (ks == LM_KS_Up && !ctrl)
        side_step(a, -1);
    else if (ks == LM_KS_Down && !ctrl)
        side_step(a, 1);
    else if (ks == LM_KS_Left)
        hscroll(a, -HSTEP);
    else if (ks == LM_KS_Right)
        hscroll(a, HSTEP);
    else if (ks == LM_KS_Page_Up)
        a->scroll -= view - 40;
    else if (ks == LM_KS_Page_Down)
        a->scroll += view - 40;
    else if (ks == LM_KS_Home)
        a->scroll = 0;
    else if (ks == LM_KS_End)
        a->scroll = INT_MAX / 2;
    else if (ks == LM_KS_Escape && a->page == P_LOGS && (a->search[0] || a->log_unit[0])) {
        a->search[0] = 0;
        if (a->log_unit[0]) {
            a->log_unit[0] = 0;
            queue_log(a);
        }
        log_filter(a);
    } else if (a->page == P_HOST && c >= '1' && c <= '3') {
        a->host_tab = c - '1';
        a->scroll = 0;
        queue_page(a);
    } else if (c == '/' && (a->page == P_LOGS || a->page == P_SVCS)) {
        a->sfocus = true;
    }
    a->scroll = LM_MAX(a->scroll, 0);
}

static void global_event(struct wlwin *w, uint32_t name, const char *iface, uint32_t ver)
{
    struct app *a = w->data;
    wlclip_global(&a->clip, w, name, iface, ver);
}

/* ---- main ----------------------------------------------------------------------------------------------------------------- */

static int selftest(void)
{
    int bad = 0;
#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "mellagui-server: selftest failed: %s (line %d)\n", #cond, __LINE__); bad++; } } while (0)
    struct unit u;
    CHECK(parse_unit_line("apache2.service   loaded active running The Apache HTTP Server", &u));
    CHECK(!strcmp(u.name, "apache2.service") && !strcmp(u.active, "active") && !strcmp(u.sub, "running") && !strcmp(u.desc, "The Apache HTTP Server"));
    CHECK(parse_unit_line("\xe2\x97\x8f foo.service loaded failed failed Foo", &u) && !strcmp(u.name, "foo.service") && unit_failed(&u));
    CHECK(parse_unit_line("ssh.socket loaded active listening OpenBSD Secure Shell server socket", &u) && unit_on(&u) && !strcmp(state_word(&u), "listening"));
    CHECK(!parse_unit_line("UNIT LOAD ACTIVE SUB DESCRIPTION", &u));
    CHECK(!parse_unit_line("", &u));
    struct ufile f;
    CHECK(parse_file_line("ssh.service                  disabled        enabled", &f) && !strcmp(f.name, "ssh.service") && !strcmp(f.state, "disabled"));
    CHECK(parse_file_line("sshd.service alias -", &f) && !strcmp(f.state, "alias"));
    CHECK(!parse_file_line("3 unit files listed.", &f));
    struct show s;
    parse_show("Id=apache2.service\nActiveState=active\nSubState=running\nMainPID=1234\nMemoryCurrent=52428800\nNRestarts=2\n"
               "ActiveEnterTimestamp=Sat 2026-12-05 10:01:02 EET\nUnitFileState=enabled\n", &s);
    CHECK(s.valid && !strcmp(s.unit, "apache2.service") && s.pid == 1234 && s.mem == 52428800 && s.restarts == 2 && !strcmp(s.file, "enabled") &&
          strstr(s.since, "2026-12-05"));
    parse_show("Id=x.service\nMemoryCurrent=[not set]\n", &s);
    CHECK(s.valid && s.mem == -1);
    struct logline l;
    CHECK(parse_log_json("{\"__REALTIME_TIMESTAMP\":\"1796471828101822\",\"PRIORITY\":\"3\",\"SYSLOG_IDENTIFIER\":\"sshd\",\"MESSAGE\":\"Failed password\\nfor root\"}", &l));
    CHECK(l.t == 1796471828101822LL && l.pri == 3 && !strcmp(l.src, "sshd") && !strcmp(l.msg, "Failed password for root"));
    free(l.msg);
    CHECK(parse_log_json("{\"PRIORITY\":\"6\",\"_COMM\":\"x\",\"MESSAGE\":[104,105,1]}", &l) && !strcmp(l.msg, "hi.") && !strcmp(l.src, "x"));
    free(l.msg);
    CHECK(!parse_log_json("not json", &l));
    int up, sec;
    parse_updates("\n12 updates can be applied immediately.\n5 of these updates are standard security updates.\n", &up, &sec);
    CHECK(up == 12 && sec == 5);
    parse_updates("Expanded Security Maintenance for Applications is enabled.\n\n0 updates can be applied immediately.\n", &up, &sec);
    CHECK(up == 0 && sec == -1);
    unsigned char bits[65536 / 8];
    memset(bits, 0, sizeof(bits));
    CHECK(parse_listen("  sl  local_address rem_address   st\n   0: 00000000:0016 00000000:0000 0A 00000000:00000000\n"
                       "   1: 0100007F:0CEA 0100007F:A1B2 01 00000000:00000000\n", bits) == 1);
    CHECK((bits[22 / 8] & (1u << (22 % 8))) && !(bits[0x0cea / 8] & (1u << (0x0cea % 8))));
    CHECK(in_list("mella,root", "root") && !in_list("mella,root", "roo") && !in_list("", "x"));
    {                                                                   /* the catalogue finds the services of a machine like lux */
        static struct app a;
        static const char *const names[][3] = {
            { "apache2.service", "active", "enabled" }, { "ssh.socket", "active", "enabled" }, { "ssh.service", "inactive", "disabled" },
            { "sshd.service", "inactive", "alias" }, { "php8.5-fpm.service", "active", "enabled" }, { "mariadb.service", "failed", "enabled" },
            { "smbd.service", "active", "enabled" }, { "nmbd.service", "active", "enabled" }, { "wg-quick@.service", "inactive", "disabled" },
        };
        int n = (int)(sizeof(names) / sizeof(names[0]));
        a.u = calloc((size_t)n, sizeof(*a.u));
        for (int i = 0; i < n; i++) {
            snprintf(a.u[i].name, sizeof(a.u[i].name), "%s", names[i][0]);
            snprintf(a.u[i].load, sizeof(a.u[i].load), "loaded");
            snprintf(a.u[i].active, sizeof(a.u[i].active), "%s", names[i][1]);
            snprintf(a.u[i].file, sizeof(a.u[i].file), "%s", names[i][2]);
        }
        qsort(a.u, (size_t)n, sizeof(*a.u), cmp_unit);
        a.nu = n;
        detect_entries(&a);
        int ssh = -1, web = -1, php = -1, db = -1, smb = -1, vpn = -1;
        for (int i = 0; i < a.nent; i++) {
            if (!strcmp(a.ent[i].abbr, "SSH"))
                ssh = i;
            if (!strcmp(a.ent[i].abbr, "Web"))
                web = i;
            if (!strcmp(a.ent[i].abbr, "PHP"))
                php = i;
            if (!strcmp(a.ent[i].abbr, "DB"))
                db = i;
            if (!strcmp(a.ent[i].abbr, "SMB"))
                smb = i;
            if (!strcmp(a.ent[i].abbr, "VPN"))
                vpn = i;
        }
        CHECK(ssh >= 0 && a.ent[ssh].nunits == 2 && !strcmp(a.ent[ssh].units[a.ent[ssh].primary], "ssh.socket"));       /* (the alias is left out) */
        CHECK(web >= 0 && entry_state(&a, &a.ent[web]) == 1);
        CHECK(php >= 0 && !strcmp(a.ent[php].units[0], "php8.5-fpm.service"));
        CHECK(db >= 0 && entry_state(&a, &a.ent[db]) == -1);
        CHECK(smb >= 0 && a.ent[smb].nunits == 2);
        CHECK(vpn < 0);                                                 /* a template alone is no service */
        CHECK(ssh >= 0 && partner_of(&a.ent[ssh], 0) == 1 && partner_of(&a.ent[ssh], 1) == 0 && partner_of(&a.ent[smb], 0) < 0);
        a.cur = ssh;
        CHECK(switch_on(&a, &a.ent[ssh], 1));                           /* ssh.service is off, but its socket listens */
        side_build(&a);
        CHECK(a.nside == 9 + a.nent + 2);
        free(a.u);
    }
    if (!bad)
        puts("mellagui-server selftest ok");
    return bad ? 1 : 0;
}

int main(int argc, char **argv)
{
    wlwin_hidpi();
    lm_theme_load_env();
    if (argc > 1 && !strcmp(argv[1], "--selftest"))
        return selftest();
    if (argc > 1) {
        fprintf(stderr, "usage: mellagui-server [--selftest]\n");
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_DFL);                                           /* (a starter that ignores it hands that on: waitpid would then know no exit status) */
    static const struct wlwin_ops ops = { .paint = paint, .global = global_event, .pointer = pointer_event, .keyboard = keyboard_event };
    static struct app a;
    a.hover = a.card_hover = a.card_down = -1;
    a.epfd = epoll_create1(EPOLL_CLOEXEC);
    if (a.epfd < 0) {
        perror("mellagui-server: epoll");
        return 1;
    }
    a.errs = -1;
    a.updates = a.security = -1;
    read_host(&a);
    read_accounts(&a);
    read_updates(&a);
    read_mounts(&a);
    read_netifs(&a);
    sample(&a);
    side_build(&a);
    if (wlwin_connect(&a.win, "mellagui-server", &ops, &a) < 0)
        return 1;
    if (wlwin_open(&a.win, "Server", "mellagui.server", 1040, 660, 760, 460) < 0)
        return 1;
    wlclip_attach(&a.clip, &a.win);
    queue_refresh(&a);
    queue_errs(&a);
    a.next_sample = now_ms() + 1000;
    while (a.win.running) {
        job_start(&a);
        long long now = now_ms();
        long long next = LM_MIN(a.next_sample, a.next_refresh);
        if (a.page == P_SERVICE || a.page == P_HOST)
            next = LM_MIN(next, a.next_page);
        if (a.msg_until > now)
            next = LM_MIN(next, a.msg_until);
        int timeout = (int)LM_CLAMP(next - now, 0, 1000);
        if (a.lane[LANE_SYSTEMD].pid > 0 || a.lane[LANE_JOURNAL].pid > 0)
            timeout = LM_MIN(timeout, 200);                             /* (the time limits) */
        if (!wlwin_step_fd(&a.win, timeout, a.epfd))
            break;
        for (int i = 0; i < N_LANES; i++)
            lane_poll(&a, &a.lane[i]);
        now = now_ms();
        if (now >= a.next_sample) {
            sample(&a);
            a.next_sample = now + 1000;
            if (a.page == P_STATS || a.page == P_HOST)
                a.win.redraw = true;
        }
        if (now >= a.next_refresh && !job_waiting(&a, J_UNITS) && !a.confirm)
            queue_refresh(&a);
        if (now >= a.next_errs && !job_waiting(&a, J_ERRS)) {
            queue_errs(&a);
            read_updates(&a);
        }
        if ((a.page == P_SERVICE || a.page == P_HOST) && now >= a.next_page)
            queue_page(&a);
        if (a.msg_until && now >= a.msg_until) {
            a.msg_until = 0;
            a.win.redraw = true;
        }
    }
    for (int i = 0; i < N_LANES; i++)
        lane_kill(&a.lane[i]);
    wlwin_destroy(&a.win);
    return 0;
}
