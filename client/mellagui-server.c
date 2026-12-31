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
 * ADMINISTRATOR  the padlock on the rail of drops at the left (wlrail.h) asks the sudo password and starts mellagui-server-helper as root (srvsess.h, srvrules.h);
 * the switches work through it. A settings file is edited as a COPY (srvedit.h): the page Changes shows the difference, and Apply has the
 * helper keep the old file, write, run the program that checks the settings, put the old file back when it says no, and take the change into
 * use. A change of SSH, the network or the firewall comes back by itself unless it is confirmed within a minute. "Previous version" puts the
 * last backup back. The SSH page has a short form (port, password login, root login) that writes a drop-in file of its own the same way.
 * Ctrl+Z (the Undo drop of the rail, or the page History) takes back the last switch, applied change, put back version or discarded
 * change; Ctrl+Shift+Z / Ctrl+Y does it again. A step that touches the machine asks first, and a file is only written back when it still holds
 * what that step left there. The history lives as long as the window.
 *
 * Programs run in the background with a time limit, in two lanes (systemctl, journalctl): the window never waits for one, and a slow read of a
 * big journal does not hold up the services.
 * $MELLAGUI_SYSTEMCTL / $MELLAGUI_JOURNALCTL / $MELLAGUI_SUDO / $MELLAGUI_SERVER_HELPER name other programs and $MELLAGUI_SYS_ROOT is put
 * before every file this program reads (the tests); $MELLAGUI_SERVER_DUMP=FILE writes what is shown after every paint.
 */
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <glob.h>
#include <ifaddrs.h>
#include <limits.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <pwd.h>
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
#include "srvai.h"
#include "srvcont.h"
#include "srvbackup.h"
#include "srvcron.h"
#include "srvdisk.h"
#include "srvmail.h"
#include "srvtimer.h"
#include "srvfstab.h"
#include "srvedit.h"
#include "srvform.h"
#include "srvnfs.h"
#include "srvsmb.h"
#include "srvnet.h"
#include "srvrules.h"
#include "srvsess.h"
#include "srvufw.h"
#include "sysinfo.h"
#include "theme.h"
#include "uikit.h"
#include "util.h"
#include "wlc.h"
#include "wlcard.h"
#include "wlclip.h"
#include "srvapt.h"
#include "wlrail.h"
#include "wlsbar.h"
#include "wltext.h"
#include "wlwin.h"
#include "../src/lang.h"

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
#define HIST_MAX 32                     /* steps kept on each side */
#define MAX_CF 64                       /* rows of the "Settings files" of a service */
#define MAX_DIR_FILES 24                /* files shown of a settings folder */
#define DIFF_ROW 18
#define DIFF_GUTTER 60                  /* the line number and the + / - before a line of a difference */
#define MAX_UNITS 4096
#define MAX_LOG 3000
#define MAX_ULOG 60
#define STAT_N 300                      /* five minutes, one sample a second */
#define MAX_HITS 600
#define MAX_ENTRIES 40
#define MAX_UNITS_PER 6
#define MAX_SIDE 64
#define MAX_WEB 160                     /* sites and modules shown */
#define MAX_USERS 512
#define MAX_GROUPS 512
#define MAX_MOUNTS 32
#define SMBU_MAX 32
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
    { N_("Remote Login (SSH)"), "SSH", "ssh.socket ssh.service sshd.service", "/etc/ssh/sshd_config /etc/ssh/sshd_config.d",
      N_("People log in to this machine over the network with ssh, and copy files with scp and sftp."), { 22 }, 0 },
    { N_("Websites"), N_("Web"), "apache2.service nginx.service caddy.service lighttpd.service httpd.service",
      "/etc/apache2/apache2.conf /etc/apache2/ports.conf /etc/apache2/sites-enabled /etc/nginx/nginx.conf /etc/nginx/sites-enabled /etc/caddy/Caddyfile /etc/lighttpd/lighttpd.conf",
      N_("Serves web pages and web applications."), { 80, 443 }, 1 },
    { "PHP", "PHP", "php*-fpm.service", "/etc/php/*/fpm/php.ini /etc/php/*/fpm/pool.d /etc/php/*/apache2/php.ini /etc/php/*/cli/php.ini", N_("Runs the PHP programs of the websites (the FastCGI process manager)."), { 0 }, 2 },
    { N_("Databases"), "DB", "mariadb.service mysql.service postgresql.service postgresql@*.service mongod.service redis-server.service",
      "/etc/mysql/my.cnf /etc/mysql/mariadb.conf.d /etc/postgresql /etc/redis/redis.conf", N_("Keeps the data of the websites and programs (SQL servers, Redis)."),
      { 3306, 5432, 6379, 27017 }, 3 },
    { N_("Mail"), N_("Mail"), "postfix.service exim4.service", "/etc/postfix/main.cf /etc/postfix/master.cf /etc/aliases", N_("Sends and receives e-mail (SMTP)."),
      { 25, 587, 465 }, 4 },
    { N_("Mailboxes"), "IMAP", "dovecot.service", "/etc/dovecot/dovecot.conf /etc/dovecot/conf.d", N_("Lets mail programs read the mailboxes on this machine (IMAP, POP3)."),
      { 143, 993, 110, 995 }, 5 },
    { N_("File Sharing"), "SMB", "smbd.service nmbd.service nfs-server.service", "/etc/samba/smb.conf /etc/exports",
      N_("Shares folders with Windows, macOS and Linux computers (SMB, NFS)."), { 445, 139, 2049 }, 6 },
    { N_("Firewall"), "FW", "ufw.service firewalld.service nftables.service", "/etc/ufw/ufw.conf /etc/default/ufw /etc/ufw/user.rules /etc/nftables.conf",
      N_("Decides which connections from the network may reach this machine."), { 0 }, 7 },
    { N_("Intrusion Protection"), "F2B", "fail2ban.service", "/etc/fail2ban/jail.local /etc/fail2ban/jail.conf /etc/fail2ban/jail.d",
      N_("Bans the addresses that keep failing to log in (fail2ban)."), { 0 }, 8 },
    { N_("Containers"), N_("Box"), "docker.service containerd.service snap.lxd.daemon.service lxd.service podman.service", "/etc/docker/daemon.json",
      N_("Runs programs in containers (Docker, LXD)."), { 0 }, 9 },
    { "DNS", "DNS", "systemd-resolved.service named.service bind9.service unbound.service dnsmasq.service",
      "/etc/systemd/resolved.conf /etc/bind/named.conf /etc/unbound/unbound.conf /etc/dnsmasq.conf",
      N_("Turns names into addresses for this machine (and for others, with a DNS server)."), { 53 }, 10 },
    { N_("Network"), N_("Net"), "NetworkManager.service systemd-networkd.service", "/etc/netplan /etc/NetworkManager/NetworkManager.conf /etc/systemd/network",
      N_("Brings up the network interfaces and gives them their addresses."), { 0 }, 11 },
    { "VPN", "VPN", "wg-quick@*.service openvpn.service openvpn@*.service openvpn-server@*.service tailscaled.service", "/etc/wireguard /etc/openvpn",
      N_("Joins this machine to a private network over the internet (WireGuard, OpenVPN, Tailscale)."), { 1194 }, 0 },
    { N_("Time"), N_("Time"), "systemd-timesyncd.service chrony.service chronyd.service ntpsec.service ntp.service", "/etc/systemd/timesyncd.conf /etc/chrony/chrony.conf",
      N_("Keeps the clock right with time servers on the network."), { 0 }, 1 },
    { N_("Scheduled Tasks"), N_("Cron"), "cron.service crond.service anacron.service", "/etc/crontab /etc/cron.d", N_("Runs commands at set times (cron)."), { 0 }, 2 },
    { N_("Software Updates"), N_("Upd"), "unattended-upgrades.service", "/etc/apt/apt.conf.d/50unattended-upgrades /etc/apt/apt.conf.d/20auto-upgrades",
      N_("Installs the security updates by itself."), { 0 }, 3 },
    { N_("Printing"), N_("Prt"), "cups.service snap.cups.cupsd.service", "/etc/cups/cupsd.conf", N_("Shares printers with the network (CUPS)."), { 631 }, 4 },
    { N_("Media Server"), N_("Med"), "jellyfin.service plexmediaserver.service minidlna.service", "/etc/jellyfin /etc/minidlna.conf",
      N_("Plays films and music to the televisions and phones of the house."), { 8096, 32400, 8200 }, 5 },
    { N_("Bluetooth"), "BT", "bluetooth.service", "/etc/bluetooth/main.conf", N_("Talks to Bluetooth devices."), { 0 }, 6 },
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

enum { LANE_SYSTEMD, LANE_JOURNAL, LANE_AI, LANE_APT, N_LANES };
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

enum page { P_HOST, P_ALERTS, P_LOGS, P_STATS, P_USERS, P_GROUPS, P_SERVICE, P_SVCS, P_CHANGES, P_HISTORY, P_AI, P_UPDATES, P_DISKS, P_TIMERS };
static const char *const PAGE_NAMES[] = { "host", "alerts", "logs", "stats", "users", "groups", "service", "all", "changes", "history", "assistant", "updates", "disks", "schedule" };

enum side_kind { S_HEAD, S_PAGE, S_ENTRY };
struct side_item {
    enum side_kind kind;
    enum page page;
    int entry;
    char label[100];
};

enum jkind { J_FILES, J_UNITS, J_SHOW, J_ULOG, J_LOG, J_ERRS, J_AI, J_APT, J_DISKS, J_TIMERS, J_TFILES };
struct job {
    enum jkind kind;
    char *argv[24];
    char tag[128];
    int timeout_ms;
};

enum hit_kind {
    H_NONE, H_SIDE, H_TAB, H_SWITCH, H_USWITCH, H_FILE, H_OPEN_LOGS, H_ALERT, H_LOGPRI, H_LOGTIME, H_SEARCH, H_UNIT_CLEAR, H_ALLROW, H_SYSTEM,
    H_RELOAD, H_LINE, H_LOGIN, H_REVIEW, H_RESTORE, H_APPLY, H_DISCARD, H_EDIT, H_PORT, H_SSHPW, H_SSHROOT, H_SSHSAVE, H_UNDO, H_REDO,
    H_UADD, H_UPASS, H_UADMIN, H_UDEL, H_GADD, H_GDEL, H_GMEM, H_MEMBER,
    H_NIF, H_NMODE, H_NFIELD, H_NSAVE,
    H_FWON, H_FWIN, H_FWOUT, H_FWDEL, H_FWACT, H_FWPROTO, H_FWFIELD, H_FWADD,
    H_FMFIELD, H_FMOPT, H_FMSAVE,
    H_SITE, H_MOD, H_WEBEDIT, H_WEBFILES, H_WEBMODS, H_WEBFILTER, H_WEBNEW,
    H_SHRO, H_SHGUEST, H_SHEDIT, H_SHDEL, H_SHNEW, H_SHREVIEW, H_SHFILES,
    H_AIASK, H_AIFIELD, H_AISET, H_AISEND, H_AICANCEL, H_AIALERT, H_AICOPY,
    H_APTCHECK, H_APTUP, H_APTFULL, H_APTREMOVE, H_AIUPDATES, H_REBOOT,
    H_SMBADD, H_SMBPASS, H_SMBDEL, H_DISKHEALTH, H_DISKMOUNT, H_DISKBOOT,
    H_NFSRO, H_NFSEDIT, H_NFSDEL, H_NFSNEW, H_NFSREVIEW, H_NFSFILES, H_CTRACT, H_CTRLOOK, H_TMTOGGLE, H_TMRUN, H_DISKTEST, H_CTRLOG, H_CTRDEL, H_CRONFILE, H_MAILFLUSH, H_MAILDEL, H_MAILLOOK, H_DISKFMT, H_BKNEW, H_BKRUN, H_BKDEL, H_IMGDEL, H_VOLDEL, H_UCRONDEL, H_DISKTABLE, H_DISKNEWPART, H_DISKDELPART, H_UCRONNEW
};
static const char *const HIT_NAMES[] = { "none", "side", "tab", "switch", "uswitch", "file", "openlogs", "alert", "logpri", "logtime", "search",
    "unitclear", "allrow", "system", "reload", "line", "login", "review", "restore", "apply", "discard", "edit", "port", "sshpw", "sshroot",
    "sshsave", "undo", "redo", "uadd", "upass", "uadmin", "udel", "gadd", "gdel", "gmem", "member", "nif", "nmode", "nfield", "nsave", "fwon", "fwin", "fwout", "fwdel", "fwact", "fwproto", "fwfield", "fwadd", "fmfield", "fmopt", "fmsave", "site", "mod", "webedit", "webfiles", "webmods", "webfilter", "webnew", "shro", "shguest", "shedit", "shdel", "shnew", "shreview", "shfiles", "aiask", "aifield", "aiset", "aisend", "aicancel", "aialert", "aicopy", "aptcheck", "aptup", "aptfull", "aptremove", "aiupdates", "reboot", "smbadd", "smbpass", "smbdel", "diskhealth", "diskmount", "diskboot", "nfsro", "nfsedit", "nfsdel", "nfsnew", "nfsreview", "nfsfiles", "ctract", "ctrlook", "tmtoggle", "tmrun", "disktest", "ctrlog", "ctrdel", "cronfile", "mailflush", "maildel", "maillook", "diskfmt", "bknew", "bkrun", "bkdel", "imgdel", "voldel", "ucrondel", "disktable", "disknewpart", "diskdelpart", "ucronnew" };
enum card { C_NONE, C_OFF, C_LOGIN, C_GUARD, C_RESTORE, C_QUIT, C_HIST, C_ACCT, C_WEB, C_APT, C_REBOOT };     /* the modal card that is open */
enum { R_LOGIN, R_UNDO, R_REDO, N_RAIL };      /* the rail at the left */
enum pend_kind { PEND_NONE, PEND_SWITCH, PEND_FILE, PEND_APPLY, PEND_RESTORE, PEND_HIST, PEND_ACCT, PEND_FW, PEND_WEB, PEND_APT, PEND_REBOOT, PEND_DISK, PEND_CTR, PEND_TIMER, PEND_MAIL, PEND_BACKUP };    /* what was asked for before logging in */
enum { T_UNIT = 1, T_READ, T_WRITE, T_PREV, T_CUR, T_SSHD, T_CONFIRM, T_REVERT, T_ACCT, T_NETR, T_UFWS, T_UFW, T_APT, T_POWER, T_SMBU, T_DISK, T_CTR, T_CTRL, T_MAILQ, T_UCRON };     /* the requests of the helper */
/* A step that can be taken back. Index 0 of a pair is how it was before the step, 1 how the step left it. */
enum step_kind { ST_SWITCH, ST_FILE, ST_DISCARD, ST_ACCT };
/* What a press on the Users / Groups pages asks for; the card kinds are the ones that open one (the fields of each are in acct_field). */
enum acct_act { ACT_ADD, ACT_PASS, ACT_DEL, ACT_GADD, ACT_GDEL, ACT_ADMIN, ACT_MEMBER, ACT_NEWSITE, ACT_NEWSHARE, ACT_EDITSHARE, ACT_SMBADD, ACT_SMBPASS, ACT_SMBDEL, ACT_NEWEXPORT, ACT_EDITEXPORT, ACT_FORMAT, ACT_NEWBACKUP, ACT_NEWTABLE, ACT_NEWPART, ACT_DELPART, ACT_NEWCRON };
struct step {
    enum step_kind kind;
    char what[300];                     /* "Turned off apache2.service" */
    time_t when;
    struct {                            /* ST_SWITCH */
        char name[100];
        char boot[2], run[2];           /* '1', '0' or '-' (nothing to do about it) */
    } unit[2];
    int nunit;
    char path[256];                     /* ST_FILE, ST_DISCARD (there 1 is the change that was thrown away) */
    char *text[2];                      /* NULL: the file was not there */
    size_t len[2];
    char cmd[2][200];                   /* ST_ACCT: the helper's request that takes it back [0] and that does it again [1] */
    char words[2][160];                 /* ... and what the card says each will do */
    bool once;                          /* ST_ACCT: nothing takes it back (the step only carries the answer; it is not kept) */
};
struct cfile {                          /* a row of "Settings files" */
    char path[256];
    bool dir;
    int depth, more;                    /* more > 0: not a file, "and this many more" */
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
    int confirm;                        /* the card that is open (enum card) */
    int confirm_unit;                   /* C_OFF: the unit that would be turned off */
    /* the administrator */
    struct srvsess sess;
    char password[256], login_why[300], user[64];
    struct {
        enum pend_kind what;
        int j;
        char path[256];
    } pend;
    char asked[256];                    /* the file that was asked to be read / put back */
    long long guard_until;              /* C_GUARD: when the helper takes the change back */
    char guard_path[256];
    struct {                            /* the step the helper is at work on */
        struct step *s;                 /* NULL none */
        int side;                       /* -1 a new one, 0 an undo, 1 a redo */
        int draft;                      /* a new one: the draft it applies, -1 none */
    } op;
    struct step *hist[2][HIST_MAX];     /* [0] what Ctrl+Z takes back, [1] what Ctrl+Shift+Z / Ctrl+Y does again; the newest last */
    int nhist[2];
    int hist_side;                      /* C_HIST: which */
    struct wlrail_anim ran;             /* the springs of the rail */
    int rhover;                         /* the drop of the rail under the pointer, -1 none */
    /* settings files and the changes to them */
    struct srv_drafts drafts;
    struct srv_dline *diff[SRV_MAX_DRAFTS];
    int ndiff[SRV_MAX_DRAFTS], dmax;
    long long next_drafts;
    struct cfile cf[MAX_CF];
    int ncf;
    /* the SSH form */
    struct srv_ssh ssh;
    bool ssh_valid, ssh_asked, pfocus;
    int sshp[SRV_SSH_PORTS], nsshp;     /* the ports the SSH page shows: sshd -T when the administrator is in, else the Port lines of its files */
    char ssh_err[200], f_port[48];
    int f_pw, f_root;
    int card_hover, card_down;
    struct {                            /* C_ACCT: the card of an account action */
        enum acct_act act;
        char name[40];                  /* the person or the group it is about */
        char f[5][SRV_PW_MAX + 8];
        int focus;
        bool home;                      /* ACT_DEL: the home folder goes too */
        char err[200];
    } acct;
    /* the drives of the Storage tab (lsblk) and the health of one (smartctl, for the administrator) */
    struct srv_blk blk[SRV_DISK_MAX];
    int nblk, blk_state;                /* 0 not asked, 1 asked, 2 the list is there, 3 it cannot be (blk_err says why) */
    char blk_err[160];
    struct {
        char dev[32];
        struct srv_smart s;
        char err[200];                  /* "" = the figures are there */
    } smart[8];
    int nsmart;
    char smart_for[32];                 /* the disk whose health is being asked ("" = none) */
    char *fstab_file;                   /* /etc/fstab as it was read, and its lines that mount something */
    size_t fstab_n;
    bool fstab_scanned, fstab_there;
    struct srv_fstab_line fl[SRV_FSTAB_MAX];
    int nfl;
    /* Samba's own passwords (the File Sharing page, for the administrator): the names that have one */
    char smbu[SMBU_MAX][40];
    int nsmbu, smbu_state;              /* 0 not asked, 1 asked, 2 the list is there, 3 it cannot be (smbu_err says why) */
    char smbu_err[200];
    struct srv_ctr ctr[SRV_CTR_MAX];    /* the containers of Docker and LXD (the helper reads them: for the administrator) */
    int nctr, ctr_state;                /* 0 not asked, 1 asked, 2 the list is there, 3 it cannot be (ctr_err says why) */
    char ctr_err[300];
    struct srv_dimg dimg[SRV_DIMG_MAX]; /* Docker's images and volumes (the helper reads them too) */
    struct srv_dvol dvol[SRV_DVOL_MAX];
    int ndimg, ndvol;                   /* (they come with the containers: one answer) */
    char dimg_err[300];
    struct srv_mail mq[SRV_MAIL_MAX];   /* Postfix's queue (the helper reads it: for the administrator) */
    int nmq, mq_state;                  /* 0 not asked, 1 asked, 2 the list is there, 3 it cannot be (mq_err says why) */
    char mq_err[300];
    char ctr_log_for[96], ctr_log_err[200];     /* the container whose log is open ("ENGINE NAME", "" = none), and why it could not be read */
    char *ctr_log;                              /* its text (the newest lines) */
    bool ctr_log_wait;
    struct srv_timer tm[SRV_TIMER_MAX]; /* the systemd timers (the Schedule page; readable by anyone, turning one needs the administrator) */
    int ntm, tm_state;                  /* 0 not asked, 1 asked, 2 the list is there, 3 it cannot be (tm_err says why) */
    struct srv_cron cron[SRV_CRON_MAX]; /* the jobs of /etc/crontab and /etc/cron.d (read as the person: no administrator needed) */
    int ncron;
    bool cron_scanned;
    struct srv_cron ucron[SRV_UCRON_MAX]; /* the crontabs of the people (the helper reads them: for the administrator) */
    int nucron, uc_state;               /* uc_state: 0 not asked, 1 asked, 2 there, 3 cannot be (uc_err says why) */
    char uc_err[200];
    struct srv_backup bk[SRV_BACKUP_MAX];       /* the backups (files /etc/cron.d/mellagui-backup-NAME): what each says, how its last run went, what it has made */
    int nbk;
    char bk_last[SRV_BACKUP_MAX][100], bk_newest[SRV_BACKUP_MAX][80];
    int bk_copies[SRV_BACKUP_MAX];
    long long bk_size[SRV_BACKUP_MAX];
    char tm_err[200], tm_files[24000];  /* tm_files: what list-unit-files said, kept because the two answers come in either order */
    /* the address form of the Network page */
    int net_state;                      /* 0 not asked, 1 asked, 2 the form is there, 3 it cannot be (net_err says why) */
    bool net_there, net_touched;        /* the drop-in file exists; the form was changed */
    char *net_text;                     /* what the drop-in holds (the base of the change) */
    size_t net_len;
    char net_err[200];
    char n_if[24], n_addr[24], n_gw[20], n_dns[80];
    bool n_dhcp;
    int nfocus;                         /* 0 none, 1 address, 2 gateway, 3 DNS */
    /* Websites: the sites and modules of Apache */
    struct webitem {
        char name[64], server[80], root[100];
        bool on, ssl;
    } site[MAX_WEB], mod[MAX_WEB];
    int nsite, nmod;
    bool web_scanned, web_mods_open, wfocus;
    char web_filter[48];
    struct {                            /* C_WEB: what is asked before it goes off */
        bool mod, on, share, nfs, ctr, mail, backup, ucron;
        char name[64];
    } webop;
    /* File Sharing: the exports of NFS (text of /etc/exports: the draft's when it has a change, else the file's) */
    struct srv_nfs_export nx[SRV_NFS_MAX];
    int nnx;
    bool nfs_scanned, nfs_there;
    char *nfs_file;
    size_t nfs_n;
    /* File Sharing: the shares of Samba (text of /etc/samba/smb.conf: the draft's when it has a change, else the file's) */
    struct srv_smb_share sh[SRV_SMB_MAX];
    int nsh;
    bool smb_scanned, smb_there;
    char *smb_file;
    size_t smb_n;
    /* the form of a service (PHP, time, DNS, the database, fail2ban): srvform.h */
    const struct srv_form *fm;          /* its table (NULL: this page has none) */
    int fm_state;                       /* 0 not read, 2 the form is there, 3 the file is not ours */
    char fm_unit[100], fm_path[256], fm_base[1400];
    char fm_v[SRV_FORM_MAX][SRV_FORM_VAL], fm_now[SRV_FORM_MAX][SRV_FORM_VAL];
    bool fm_there;
    char *fm_text;
    size_t fm_len;
    char fm_err[200];
    int fm_focus;                       /* the field with the caret + 1, 0 none */
    /* the firewall form */
    int fw_state;                       /* 0 not asked, 1 asked, 2 the rules are there, 3 they cannot be read (fw_err) */
    struct srv_ufw fw;
    char fw_err[200];
    bool fw_files, fw_on;               /* ufw.conf and /etc/default/ufw were read; ENABLED */
    char fw_in[8], fw_out[8];           /* the default policies: deny / allow / reject */
    int f_act, f_proto;                 /* the new rule: allow / deny / limit; tcp / udp / both */
    char f_fport[14], f_ffrom[20];
    int ffocus;                         /* 0 none, 1 port, 2 from */
    char acct_what[200];                /* what the request that is on its way does, for the message */
    char grp_open[40];                  /* the group whose members show on the Groups page */
    /* the assistant (srvai.h): journal lines the person chose, blotted out, on their way to Claude, and what came back */
    struct {
        int state;                      /* 0 nothing chosen, 1 ready to send (the person reads the text first), 2 asked, 3 answer, 4 it did not work */
        int focus;                      /* 2 the question's field (the key and the switch live in Settings > Assistant: aiconf.h) */
        bool enabled, key_known;        /* what Settings says; read again every second while the page shows */
        char question[200];
        char what[200];                 /* "Logs: Errors, this boot" */
        char ctx[SRV_AI_CONTEXT_MAX + 4096];
        int lines, marks;
        char answer[SRV_AI_ANSWER_MAX];
        char copied[SRV_AI_ANSWER_MAX];             /* what was last put on the clipboard from the answer (the tests read it) */
        char err[200];
        char cfg[300], body[300];       /* the request's files in $XDG_RUNTIME_DIR (0600), gone when curl is done */
    } ai;
    struct {                            /* Explain on an alert that needs the journal: waiting for it (the Logs page's filters are put back afterwards) */
        bool wait;
        char tag[128];                  /* the journal request that is ours */
        int pri, time;
        char unit[100], search[96];
        char title[160], facts[400], question[200];
    } ai_alert;
    struct {                            /* software updates (apt): the list, and the job the helper runs */
        struct srv_apt_list list;
        bool loaded;
        long long stamp;                /* when the lists were last updated (0 = not known) */
        bool running;                   /* the helper's job is on */
        int verb;                       /* what is asked on the card / runs: 0 update, 1 upgrade, 2 full-upgrade, 3 autoremove */
        char run_verb[16], result[200], tail[3000];
        int status;                     /* how the last job ended (-1 = no job seen) */
        long long next_poll;
        bool expect;                    /* a job was started from here: its log is waited for */
    } apt;
    char msg[300];
    long long msg_until, next_refresh, next_sample, next_errs, next_page, next_ai;
};

static void msg(struct app *a, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void msg(struct app *a, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(a->msg, sizeof(a->msg), fmt, ap);
    va_end(ap);
    a->msg_until = lm_mono_ms() + 9000;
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
        snprintf(e->title, sizeof(e->title), "%s", tr(KNOWN[k].title));
        snprintf(e->abbr, sizeof(e->abbr), "%s", trc("icon", KNOWN[k].abbr));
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
    side_add(a, S_HEAD, P_HOST, 0, tr("SERVER"));
    side_add(a, S_PAGE, P_HOST, 0, a->host[0] ? a->host : tr("This server"));
    side_add(a, S_PAGE, P_ALERTS, 0, tr("Alerts"));
    if (srv_drafts_changed(&a->drafts) || a->page == P_CHANGES)
        side_add(a, S_PAGE, P_CHANGES, 0, tr("Changes"));
    if (a->nhist[0] || a->nhist[1] || a->page == P_HISTORY)
        side_add(a, S_PAGE, P_HISTORY, 0, tr("History"));
    side_add(a, S_PAGE, P_LOGS, 0, tr("Logs"));
    side_add(a, S_PAGE, P_AI, 0, tr("Assistant"));
    side_add(a, S_PAGE, P_STATS, 0, tr("Stats"));
    side_add(a, S_PAGE, P_UPDATES, 0, tr("Updates"));
    side_add(a, S_PAGE, P_DISKS, 0, tr("Disks"));
    side_add(a, S_PAGE, P_TIMERS, 0, tr("Schedule"));
    side_add(a, S_HEAD, P_USERS, 0, tr("ACCOUNTS"));
    side_add(a, S_PAGE, P_USERS, 0, tr("Users"));
    side_add(a, S_PAGE, P_GROUPS, 0, tr("Groups"));
    side_add(a, S_HEAD, P_SERVICE, 0, tr("SERVICES"));
    for (int i = 0; i < a->nent; i++)
        side_add(a, S_ENTRY, P_SERVICE, i, a->ent[i].title);
    if (!a->nent)
        side_add(a, S_HEAD, P_SERVICE, 0, a->units_ready ? tr("  (none found)") : tr("  (looking ...)"));
    side_add(a, S_HEAD, P_SVCS, 0, tr("ADVANCED"));
    side_add(a, S_PAGE, P_SVCS, 0, tr("All Services"));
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
    return kind == J_APT ? LANE_APT : kind == J_AI ? LANE_AI : kind == J_ULOG || kind == J_LOG || kind == J_ERRS ? LANE_JOURNAL : LANE_SYSTEMD;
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
        l->t0 = lm_mono_ms();
        struct epoll_event ev = { .events = EPOLLIN, .data.u32 = (uint32_t)n };
        epoll_ctl(a->epfd, EPOLL_CTL_ADD, po[0], &ev);
    }
}

static void job_done(struct app *a, const struct job *j, int rc, char *out);
static void apt_got(struct app *a, int rc, const char *out);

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
    bool late = lm_mono_ms() - l->t0 > l->run.timeout_ms;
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
        msg(a, "systemctl: %s", why[0] ? why : rc < 0 ? tr("no answer (is systemd running?)") : "failed");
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
        msg(a, "journalctl: %s", why[0] ? why : rc < 0 ? tr("no answer") : "failed");
    }
    log_filter(a);
    if (a->page == P_LOGS)
        a->scroll = INT_MAX / 2;                                        /* the newest lines: the end (clamped while painting) */
}

static void queue_refresh(struct app *a);
static void queue_page(struct app *a);
static void config_list(struct app *a);
static void ai_alert_done(struct app *a);
static bool is_ssh(const struct entry *e);
static bool is_net(const struct entry *e);
static bool is_fw(const struct entry *e);
static void ssh_forget(struct app *a);

/* What Settings > Assistant says; true when it changed (the page is painted again). */
static bool ai_refresh(struct app *a)
{
    bool en = aiconf_enabled(), key = aiconf_key_there(), changed = en != a->ai.enabled || key != a->ai.key_known;
    a->ai.enabled = en;
    a->ai.key_known = key;
    return changed;
}

/* The files of the request hold the key: they go as soon as curl is done (or the person said stop, or the window ends). */
static void ai_cleanup(struct app *a)
{
    if (a->ai.cfg[0])
        unlink(a->ai.cfg);
    if (a->ai.body[0])
        unlink(a->ai.body);
    a->ai.cfg[0] = a->ai.body[0] = 0;
}

static void ai_got(struct app *a, int rc, const char *out)
{
    ai_cleanup(a);
    if (a->ai.state != 2)                                               /* (stopped while it was on its way) */
        return;
    a->scroll = 0;                                                      /* (the answer lies at the top) */
    if (srv_ai_answer(out, a->ai.answer, sizeof(a->ai.answer), a->ai.err, sizeof(a->ai.err))) {
        for (char *p = a->ai.answer; *p; p++)                           /* (text from outside: no control characters) */
            if ((unsigned char)*p < 32 && *p != '\n')
                *p = ' ';
        a->ai.state = 3;
        return;
    }
    if (rc == -1)
        snprintf(a->ai.err, sizeof(a->ai.err), "%s", tr("No answer came in time."));
    else if (rc != 0 && !a->ai.err[0])
        snprintf(a->ai.err, sizeof(a->ai.err), tr("curl failed (%d)."), rc);
    a->ai.state = 4;
}

static void job_done(struct app *a, const struct job *j, int rc, char *out)
{
    switch (j->kind) {
    case J_DISKS:
        a->fstab_scanned = false;
        if (rc == 0) {
            a->nblk = srv_disk_parse(out, a->blk, SRV_DISK_MAX);
            a->blk_state = 2;
            a->blk_err[0] = 0;
        } else {
            a->blk_state = 3;
            snprintf(a->blk_err, sizeof(a->blk_err), "lsblk: %.140s", out[0] ? out : tr("it did not answer"));
        }
        a->win.redraw = true;
        break;
    case J_TFILES:
        snprintf(a->tm_files, sizeof(a->tm_files), "%s", rc == 0 ? out : "");
        srv_timer_states(a->tm_files, a->tm, a->ntm);
        a->win.redraw = true;
        break;
    case J_TIMERS:
        if (rc == 0) {
            a->ntm = srv_timer_parse(out, a->tm, SRV_TIMER_MAX);
            srv_timer_states(a->tm_files, a->tm, a->ntm);
            a->tm_state = 2;
            a->tm_err[0] = 0;
        } else {
            a->tm_state = 3;
            snprintf(a->tm_err, sizeof(a->tm_err), "systemctl: %.150s", out[0] ? out : tr("it did not answer"));
        }
        a->win.redraw = true;
        break;
    case J_AI:
        ai_got(a, rc, out);
        break;
    case J_APT:
        apt_got(a, rc, out);
        break;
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
        if (a->ai_alert.wait && !strcmp(j->tag, a->ai_alert.tag))
            ai_alert_done(a);
        break;
    case J_ERRS: {
        int n = 0;
        for (const char *s = out; *s; s++)
            n += *s == '\n';
        a->errs = rc == 0 ? n : -1;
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
        snprintf(a->os, sizeof(a->os), "%s", tr("Linux"));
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
    if (a->apt.loaded) {                                                /* (apt itself has been asked: it knows better than the file of the login message) */
        a->updates = a->apt.list.n;
        a->security = a->apt.list.security;
    }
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
            snprintf(al->title, sizeof(al->title), tr("%s has failed"), a->u[i].name);
            snprintf(al->detail, sizeof(al->detail), "%s", a->u[i].desc[0] ? a->u[i].desc : tr("A service that stopped with an error."));
        }
    if (a->reboot) {
        struct alert *al = &a->alerts[a->nalerts++];
        al->kind = A_REBOOT;
        snprintf(al->title, sizeof(al->title), "%s", tr("A restart is needed"));
        snprintf(al->detail, sizeof(al->detail), tr("Updated: %.180s"), a->reboot_pkgs[0] ? a->reboot_pkgs : tr("system packages"));
    }
    if (a->updates > 0) {
        struct alert *al = &a->alerts[a->nalerts++];
        al->kind = A_UPDATES;
        snprintf(al->title, sizeof(al->title), trn("%d software update can be installed", "%d software updates can be installed", a->updates), a->updates);
        if (a->security > 0)
            snprintf(al->detail, sizeof(al->detail), trn("%d of them is a security update.", "%d of them are security updates.", a->security), a->security);
        else
            snprintf(al->detail, sizeof(al->detail), "%s", tr("sudo apt upgrade installs them."));
    }
    for (int i = 0; i < a->nmnt && a->nalerts < 60; i++)
        if (a->mnt[i].total && a->mnt[i].avail * 10 < a->mnt[i].total) {
            struct alert *al = &a->alerts[a->nalerts++];
            al->kind = A_DISK;
            al->arg = i;
            char f[24];
            human_bytes((double)a->mnt[i].avail, f, sizeof(f));
            snprintf(al->title, sizeof(al->title), tr("%s is nearly full"), a->mnt[i].dir);
            snprintf(al->detail, sizeof(al->detail), tr("Only %s free (%s, %s)."), f, a->mnt[i].dev, a->mnt[i].type);
        }
    if (a->errs > 0 && a->nalerts < 64) {
        struct alert *al = &a->alerts[a->nalerts++];
        al->kind = A_ERRORS;
        if (a->errs >= 1000)
            snprintf(al->title, sizeof(al->title), tr("over %d errors in the journal since the start"), 1000);
        else
            snprintf(al->title, sizeof(al->title), trn("%d error in the journal since the start", "%d errors in the journal since the start", a->errs), a->errs);
        snprintf(al->detail, sizeof(al->detail), "%s", tr("Click to read them in Logs."));
    }
}

/* ---- what is asked of the programs ---------------------------------------------------------------------------------------- */

static void queue_refresh(struct app *a)
{
    const char *sc = prog("MELLAGUI_SYSTEMCTL", "systemctl");
    if (lm_mono_ms() >= a->next_files) {
        JOB(a, J_FILES, "", 15000, sc, "list-unit-files", "--type=service,socket", "--no-legend", "--no-pager");
        a->next_files = lm_mono_ms() + FILES_MS;
    }
    JOB(a, J_UNITS, "", 15000, sc, "list-units", "--type=service,socket", "--all", "--no-legend", "--plain", "--no-pager", "--full");
    a->next_refresh = lm_mono_ms() + REFRESH_MS;
}

static void queue_errs(struct app *a)
{
    JOB(a, J_ERRS, "", 20000, prog("MELLAGUI_JOURNALCTL", "journalctl"), "-b", "-p", "err", "-q", "--no-pager", "-o", "json", "--output-fields=PRIORITY",
        "-n", "1000");
    a->next_errs = lm_mono_ms() + 60000;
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
/* The ports of sshd without a login: the Port lines of sshd_config and of the files of sshd_config.d (readable by everybody); 22 when there is none.
 * (sshd -T has the last word once the administrator is logged in: ssh_ports.) */
static char *file_text(const char *path, size_t *n);

static void ssh_conf_ports(struct app *a)
{
    int all[SRV_SSH_PORTS], n = 0;
    char dir[PATH_MAX];
    sys_path("/etc/ssh/sshd_config.d", dir, sizeof(dir));
    struct dirent *de;
    DIR *d = opendir(dir);
    char *texts[33];
    int nt = 0;
    size_t len = 0;
    texts[nt++] = file_text("/etc/ssh/sshd_config", &len);
    while (d && (de = readdir(d)) && nt < 32) {
        size_t l = strlen(de->d_name);
        if (l > 5 && !strcmp(de->d_name + l - 5, ".conf")) {
            char p[PATH_MAX];
            snprintf(p, sizeof(p), "/etc/ssh/sshd_config.d/%s", de->d_name);
            texts[nt++] = file_text(p, &len);
        }
    }
    if (d)
        closedir(d);
    for (int i = 0; i < nt; i++) {
        int one[SRV_SSH_PORTS], k = texts[i] ? LM_MIN(srv_ssh_ports_in(texts[i], one, SRV_SSH_PORTS), SRV_SSH_PORTS) : 0;
        for (int j = 0; j < k && n < SRV_SSH_PORTS; j++) {
            bool seen = false;
            for (int m = 0; m < n; m++)
                seen |= all[m] == one[j];
            if (!seen)
                all[n++] = one[j];
        }
        free(texts[i]);
    }
    if (!n)
        all[n++] = 22;
    memcpy(a->sshp, all, sizeof(all));
    a->nsshp = n;
}

/* The ports the page of a service lists: for SSH what sshd is set to listen on (not the catalogue's 22), else the catalogue's. */
static int service_ports(const struct app *a, const struct entry *e, int *out)
{
    int n = 0;
    if (is_ssh(e) && (a->ssh_valid || a->nsshp)) {
        n = a->ssh_valid ? LM_MIN(a->ssh.nports, SRV_SSH_PORTS) : a->nsshp;
        memcpy(out, a->ssh_valid ? a->ssh.ports : a->sshp, (size_t)n * sizeof(int));
    } else if (e->k) {
        for (; n < 4 && e->k->ports[n]; n++)
            out[n] = e->k->ports[n];
    }
    return n;
}

static void queue_page(struct app *a)
{
    a->next_page = lm_mono_ms() + REFRESH_MS;
    if (a->page == P_SERVICE) {
        config_list(a);
        const struct entry *e = cur_entry(a);
        if (e && is_ssh(e))
            ssh_conf_ports(a);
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
    } else if (a->page == P_DISKS) {
        read_mounts(a);
        a->blk_state = 1;
        JOB(a, J_DISKS, "disks", 10000, prog("MELLAGUI_LSBLK", "lsblk"), "-J", "-b", "-o", "NAME,TYPE,SIZE,FSTYPE,LABEL,UUID,PARTUUID,PARTLABEL,MOUNTPOINTS,MODEL,RM,RO,ROTA");
    } else if (a->page == P_TIMERS) {
        const char *sc = prog("MELLAGUI_SYSTEMCTL", "systemctl");
        a->tm_state = 1;
        a->cron_scanned = false;
        JOB(a, J_TFILES, "", 15000, sc, "list-unit-files", "--type=timer", "--no-legend", "--no-pager");
        JOB(a, J_TIMERS, "", 15000, sc, "list-timers", "--all", "--no-pager", "--output=json");
    }
}

static void queue_apt(struct app *a);
static void apt_read_log(struct app *a);

static void go_page(struct app *a, enum page p, int entry)
{
    bool same = a->page == p && (p != P_SERVICE || a->cur == entry);
    a->page = p;
    a->cur = entry;
    a->confirm = C_NONE;
    if (!same) {
        a->pfocus = false;
        a->ai.focus = 0;
        ssh_forget(a);
        a->ncf = 0;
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
    if (p == P_AI)
        ai_refresh(a);
    if (p == P_UPDATES && !same) {
        read_updates(a);                                                /* (a restart that became due meanwhile) */
        queue_apt(a);
        apt_read_log(a);
    }
    queue_page(a);
    side_build(a);                                                      /* (Changes comes and goes) */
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
    snprintf(a->gen.abbr, sizeof(a->gen.abbr), "%s", strstr(name, ".socket") ? tr("Sock") : tr("Svc"));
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

static bool is_ssh(const struct entry *e)
{
    return e && e->k && !strcmp(e->k->abbr, "SSH");
}

static bool is_net(const struct entry *e)
{
    return e && e->k && !strcmp(e->k->abbr, "Net");
}

/* The firewall page of a machine that has ufw (not firewalld or plain nftables). */
static bool is_fw(const struct entry *e)
{
    if (!e || !e->k || strcmp(e->k->abbr, "FW"))
        return false;
    for (int i = 0; i < e->nunits; i++)
        if (!strcmp(e->units[i], "ufw.service"))
            return true;
    return false;
}

/* ---- the settings files of a service --------------------------------------------------------------------------------------- */

static void config_add(struct app *a, const char *path, bool dir, int depth, int more)
{
    if (a->ncf >= MAX_CF)
        return;
    struct cfile *c = &a->cf[a->ncf++];
    snprintf(c->path, sizeof(c->path), "%.255s", path);
    c->dir = dir;
    c->depth = depth;
    c->more = more;
}

/* A file of a settings folder worth a row: not hidden, not an old copy, not a key. */
static bool config_name_ok(const char *n)
{
    static const char *const tails[] = { "~", ".bak", ".orig", ".save", ".old", ".pem", ".key", ".db" };
    if (n[0] == '.' || strstr(n, ".dpkg-") || strstr(n, ".ucf-"))
        return false;
    size_t l = strlen(n);
    for (size_t i = 0; i < sizeof(tails) / sizeof(tails[0]); i++)
        if (l >= strlen(tails[i]) && !strcmp(n + l - strlen(tails[i]), tails[i]))
            return false;
    return true;
}

static void config_one(struct app *a, const char *path)
{
    if (!exists(path))
        return;
    bool dir = is_dir(path);
    config_add(a, path, dir, 0, 0);
    if (!dir)
        return;
    char real[PATH_MAX];
    sys_path(path, real, sizeof(real));
    struct dirent **list = NULL;
    int n = scandir(real, &list, NULL, alphasort), shown = 0, more = 0;
    for (int i = 0; i < n; i++) {
        char child[600];
        struct stat st;
        snprintf(child, sizeof(child), "%s/%s", path, list[i]->d_name);
        char rc[PATH_MAX + 300];
        snprintf(rc, sizeof(rc), "%s/%s", real, list[i]->d_name);
        if (config_name_ok(list[i]->d_name) && strlen(child) < sizeof(a->cf[0].path) && stat(rc, &st) == 0 && S_ISREG(st.st_mode)) {
            if (shown < MAX_DIR_FILES)
                config_add(a, child, false, 1, 0), shown++;
            else
                more++;
        }
        free(list[i]);
    }
    free(list);
    if (more)
        config_add(a, path, true, 1, more);
}

static void config_list(struct app *a)
{
    a->ncf = 0;
    const struct entry *e = cur_entry(a);
    if (!e || !e->k)
        return;
    const char *s = e->k->configs;
    char path[200];
    while (next_word(&s, path, sizeof(path))) {
        if (!strchr(path, '*')) {
            config_one(a, path);
            continue;
        }
        char pat[PATH_MAX], root[PATH_MAX];
        sys_path(path, pat, sizeof(pat));
        sys_path("", root, sizeof(root));
        glob_t g;
        if (glob(pat, 0, NULL, &g) == 0)
            for (size_t i = 0; i < g.gl_pathc; i++)
                config_one(a, g.gl_pathv[i] + strlen(root));
        globfree(&g);
    }
}

/* ---- the changes ------------------------------------------------------------------------------------------------------------ */

/* A line of a difference as a string: tabs as blanks. */
static void dline_text(const struct srv_dline *l, char *out, size_t n)
{
    size_t k = 0;
    for (int i = 0; i < l->len && k + 5 < n; i++) {
        if (l->text[i] == '\t') {
            do
                out[k++] = ' ';
            while (k % 4 && k + 5 < n);
        } else if ((unsigned char)l->text[i] >= ' ') {
            out[k++] = l->text[i];
        }
    }
    out[k] = 0;
}

/* After any change of a draft: the differences again (they point into the drafts' texts), the sidebar's row. */
static void changes_refresh(struct app *a)
{
    a->dmax = 0;
    for (int i = 0; i < SRV_MAX_DRAFTS; i++) {
        const struct srv_draft *d = &a->drafts.d[i];
        free(a->diff[i]);
        a->diff[i] = NULL;
        a->ndiff[i] = 0;
        if (!d->used || !d->changed)
            continue;
        a->diff[i] = srv_diff(d->orig, d->norig, d->now, d->nnow, 3, &a->ndiff[i]);
        for (int j = 0; j < a->ndiff[i]; j++) {
            char t[1024];
            dline_text(&a->diff[i][j], t, sizeof(t));
            a->dmax = LM_MAX(a->dmax, cols_of(t));
        }
    }
    side_build(a);
    a->win.redraw = true;
}

/* ---- starting other programs ------------------------------------------------------------------------------------------------- */

/* Starts the editor or the file manager on a path; they are not our children for long (a second fork). */
static void open_program(struct app *a, const char *name, const char *p)
{
    (void)a;
    char exe[PATH_MAX], self[PATH_MAX];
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
                snprintf(exe, sizeof(exe), "%.4095s", sib);
        }
    }
    char *w = getenv("MELLAGUI_SERVER_OPENED");                       /* (the tests: what would have been opened) */
    if (w && *w) {
        FILE *f = fopen(w, "a");
        if (f) {
            fprintf(f, "%s %s\n", name, p ? p : "");
            fclose(f);
        }
        return;
    }
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        if (fork() == 0) {
            int nul = open("/dev/null", O_RDWR);
            dup2(nul, 0);
            dup2(nul, 1);
            dup2(nul, 2);
            char *argv[3] = { exe, (char *)p, NULL };
            execvp(exe, argv);
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
}

/* ---- the administrator ------------------------------------------------------------------------------------------------------ */

static void open_login(struct app *a, enum pend_kind what, int j, const char *path)
{
    a->pend.what = what;
    a->pend.j = j;
    snprintf(a->pend.path, sizeof(a->pend.path), "%.255s", path ? path : "");
    a->confirm = C_LOGIN;
    a->card_hover = a->card_down = -1;
    explicit_bzero(a->password, sizeof(a->password));
    a->login_why[0] = 0;
    a->sfocus = a->pfocus = false;
    a->win.redraw = true;
}

static void login_submit(struct app *a)
{
    if (a->sess.state == SS_AUTH || !a->password[0])
        return;
    a->login_why[0] = 0;
    char why[300];
    if (!srvsess_login(&a->sess, a->password, why, sizeof(why)))
        snprintf(a->login_why, sizeof(a->login_why), "%s", why);
    explicit_bzero(a->password, sizeof(a->password));
    a->win.redraw = true;
}

static void ssh_forget(struct app *a)
{
    a->ssh_valid = a->ssh_asked = false;
    a->ssh_err[0] = 0;
    a->net_state = 0;                                                   /* (the form asks again: it is the files that count) */
    a->smbu_state = a->nsmbu = 0;
    free(a->net_text);
    a->net_text = NULL;
    a->net_err[0] = 0;
    a->nfocus = 0;
    a->fm_state = 0;
    a->fm_focus = 0;
    a->web_scanned = false;
    a->smb_scanned = false;
    a->nfs_scanned = false;
    a->wfocus = false;
    a->fw_state = 0;                                                    /* (the same for the firewall's rules) */
    a->fw_files = false;
    a->ffocus = 0;
}

static void still_busy(struct app *a)
{
    msg(a, "%s", tr("The helper is still busy with the last request: try again in a moment"));
}

/* ---- software updates (apt) -------------------------------------------------------------------------------------------------- */

static const char *const APT_VERBS[] = { "update", "upgrade", "full-upgrade", "autoremove" };

/* What is waiting: `apt-get -s upgrade` needs no rights. (Its numbers are also what Alerts and the Overview say, once they are here.) */
static void queue_apt(struct app *a)
{
    JOB(a, J_APT, "", 90000, prog("MELLAGUI_APT", "apt-get"), "-s", "-o", "Debug::NoLocking=1", "upgrade");
}

static void apt_stamp(struct app *a)
{
    static const char *const files[] = { "/var/lib/apt/periodic/update-success-stamp", "/var/lib/apt/lists" };
    a->apt.stamp = 0;
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]) && !a->apt.stamp; i++) {
        char p[PATH_MAX];
        struct stat st;
        if (stat(sys_path(files[i], p, sizeof(p)), &st) == 0)
            a->apt.stamp = (long long)st.st_mtime;
    }
}

static void apt_numbers(struct app *a)
{
    if (!a->apt.loaded)
        return;
    a->updates = a->apt.list.n;
    a->security = a->apt.list.security;
    build_alerts(a);
}

static void apt_got(struct app *a, int rc, const char *out)
{
    struct srv_apt_list l;
    if (rc == 0 && srv_apt_parse(out, &l)) {
        srv_apt_free(&a->apt.list);
        a->apt.list = l;
        a->apt.loaded = true;
        apt_stamp(a);
        apt_numbers(a);
    } else if (rc == 0) {
        srv_apt_free(&l);
    }
    a->win.redraw = true;
}

/* The helper's log: is a job on, how did the last one end, what did it say last. */
static void apt_read_log(struct app *a)
{
    static char buf[SRV_MAX_FILE / 4];
    ssize_t n = slurp(SRV_APT_LOG, buf, sizeof(buf));
    struct srv_apt_state st;
    bool was = a->apt.running;
    if (n < 0) {
        a->apt.running = false;
        return;
    }
    srv_apt_log(buf, &st);
    bool alive = st.started && !st.over && (st.pid <= 0 || kill(st.pid, 0) == 0 || errno == EPERM);
    a->apt.running = alive;
    if (st.started) {
        snprintf(a->apt.run_verb, sizeof(a->apt.run_verb), "%s", st.verb);
        a->apt.status = st.over ? st.status : -1;
        srv_apt_tail(buf, 12, a->apt.tail, sizeof(a->apt.tail));
    }
    if (st.started && !alive) {
        a->apt.expect = false;
        if (st.over)
            snprintf(a->apt.result, sizeof(a->apt.result), st.status == 0 ? "%s: finished" : tr("%s: failed (exit %d)"), st.verb, st.status);
        else
            snprintf(a->apt.result, sizeof(a->apt.result), tr("%s: stopped without an answer"), st.verb);
    }
    if (was && !alive) {                                                /* it is over: what is left to do is seen again */
        queue_apt(a);
        read_updates(a);
        apt_stamp(a);
        apt_numbers(a);
        msg(a, "%s", a->apt.result);
    }
    a->win.redraw = true;
}

static void apt_send(struct app *a, int verb)
{
    if (a->apt.running) {
        msg(a, "%s", tr("An apt job is running already"));
        return;
    }
    if (a->sess.state != SS_ON) {
        open_login(a, PEND_APT, verb, NULL);
        return;
    }
    a->apt.verb = verb;
    if (!srvsess_send(&a->sess, T_APT, NULL, 0, "apt %s", APT_VERBS[verb]))
        still_busy(a);
}

static void apt_reply(struct app *a, bool ok, const char *why)
{
    if (!ok) {
        msg(a, "%.250s", why);
        return;
    }
    a->apt.running = true;
    a->apt.expect = true;
    a->apt.result[0] = 0;
    snprintf(a->apt.run_verb, sizeof(a->apt.run_verb), "%s", APT_VERBS[a->apt.verb]);
    a->apt.tail[0] = 0;
    a->apt.next_poll = 0;
    a->win.redraw = true;
}

/* The card before an upgrade: what it will do, in words. */
static void reboot_ask(struct app *a)
{
    if (a->apt.running || a->apt.expect) {
        msg(a, "%s", tr("An apt job is running: restart when it is over"));
        return;
    }
    if (a->sess.state != SS_ON) {
        open_login(a, PEND_REBOOT, 0, NULL);
        return;
    }
    a->confirm = C_REBOOT;
    a->card_hover = a->card_down = -1;
    a->win.redraw = true;
}

static void apt_ask(struct app *a, int verb)
{
    a->apt.verb = verb;
    a->confirm = C_APT;
    a->card_hover = a->card_down = -1;
    a->win.redraw = true;
}

static struct step *step_new(enum step_kind kind, const char *path);
static void step_free(struct step *s);

/* ---- people and groups ------------------------------------------------------------------------------------------------------- */

static bool blk_formattable(const struct srv_blk *b);
static bool blk_deletable(const struct app *a, int j);
static bool blk_table_free(const struct app *a, int i, bool *has_parts, unsigned long long *free_b);

static int acct_nfields(enum acct_act act)
{
    if (act == ACT_NEWBACKUP)
        return 5;
    if (act == ACT_NEWTABLE || act == ACT_NEWPART || act == ACT_DELPART)
        return 1;
    if (act == ACT_NEWCRON)
        return 3;
    return act == ACT_ADD || act == ACT_NEWSITE || act == ACT_NEWSHARE || act == ACT_EDITSHARE || act == ACT_SMBADD || act == ACT_FORMAT ? 3 : act == ACT_NEWEXPORT || act == ACT_EDITEXPORT ? 2 : act == ACT_PASS || act == ACT_SMBPASS ? 2 : act == ACT_GADD ? 1 : 0;
}

static const char *acct_label(enum acct_act act, int i)
{
    static const char *const add[] = { N_("User name (small letters and digits)"), N_("Full name"), N_("Password (can be set later)") };
    static const char *const pass[] = { N_("New password"), N_("The same once more") };
    static const char *const site[] = { N_("File name of the site (small letters)"), N_("Domain name (www.example.org)"), N_("Folder of its pages (/var/www/example)") };
    static const char *const share[] = { N_("Name of the share (letters and digits)"), N_("Folder to share (/srv/samba/photos)"), N_("People allowed (names, blank = anybody who logs in)") };
    static const char *const edit[] = { N_("Folder to share"), N_("Comment shown beside the share"), N_("People allowed (names, blank = anybody who logs in)") };
    static const char *const smbadd[] = { N_("Person (a name of the Users page)"), N_("Samba password"), N_("The same once more") };
    static const char *const nfsx[] = { N_("Folder to share (/srv/nfs/photos)"), N_("Who may use it (192.168.1.0/24, a name or an address)"), "" };
    static const char *const bkl[] = { N_("Name of the backup (small letters, digits and -)"), N_("Folder to save (/srv/photos)"),
                                       N_("Where the copies go (below /mnt, /media, /srv, /disks, /data or /var/backups)"), N_("Time of day, every day (HH:MM or HH.MM; blank = 03:00)"), N_("Days to keep a copy (blank = 14)") };
    if (act == ACT_NEWBACKUP)
        return tr(bkl[i]);
    if (act == ACT_NEWTABLE || act == ACT_DELPART)
        return act == ACT_NEWTABLE ? tr("To be sure, type the name of the disk (for example sdc)") : tr("To be sure, type the name of the partition (for example sdc1)");
    if (act == ACT_NEWPART)
        return tr("Size: 500M, 20G or 1T (blank = all that is free)");
    if (act == ACT_NEWCRON) {
        static const char *const cl[] = { N_("Person (a name of the Users page)"), N_("When: daily 03:30, hourly, every 15 minutes, weekly mon 04:00, at start-up, or the five fields of cron"), N_("Command (one line; write \\% for a percent sign)") };
        return tr(cl[i]);
    }
    static const char *const fmt[] = { N_("File system: ext4, xfs or vfat (blank = ext4)"), N_("Label (optional: letters, digits, _ and -)"), N_("To be sure, type the name of the partition (for example sdb1)") };
    if (act == ACT_FORMAT)
        return tr(fmt[i]);
    if (act == ACT_NEWEXPORT || act == ACT_EDITEXPORT)
        return tr(nfsx[i]);
    return tr(act == ACT_SMBADD ? smbadd[i] : act == ACT_ADD ? add[i] : act == ACT_PASS || act == ACT_SMBPASS ? pass[i] : act == ACT_NEWSITE ? site[i] : act == ACT_NEWSHARE ? share[i] : act == ACT_EDITSHARE ? edit[i] : N_("Group name (small letters and digits)"));
}

static bool acct_secret(enum acct_act act, int i)
{
    return act == ACT_PASS || act == ACT_SMBPASS || (act == ACT_ADD && i == 2) || (act == ACT_SMBADD && i >= 1);
}

static bool group_listable(const struct group *g)
{
    if (g->gid >= SRV_UID_MIN && g->gid <= SRV_UID_MAX)
        return true;
    for (size_t i = 0; i < sizeof(SRV_GROUPS) / sizeof(SRV_GROUPS[0]); i++)
        if (!strcmp(g->name, SRV_GROUPS[i]))
            return true;
    return false;
}

static const struct user *find_user(const struct app *a, const char *name)
{
    for (int i = 0; i < a->nusers; i++)
        if (!strcmp(a->users[i].name, name))
            return &a->users[i];
    return NULL;
}

static const struct group *find_group(const struct app *a, const char *name)
{
    for (int i = 0; i < a->ngroups; i++)
        if (!strcmp(a->groups[i].name, name))
            return &a->groups[i];
    return NULL;
}

/* Is this person in the group (by the list, or by it being their own)? */
static bool is_member(const struct user *u, const struct group *g)
{
    return u->gid == g->gid || in_list(g->members, u->name);
}

static void acct_wipe(struct app *a)
{
    explicit_bzero(a->acct.f, sizeof(a->acct.f));
}

/* Sends a request of the helper that has a word to say when it is through (`tag`: T_ACCT, T_UFW). With `undo` it is a step that can be taken back (Ctrl+Z);
 * T_UFW always has a step (the guard card waits for it), one with `once` when there is no undo. `data` is the password that follows. */
static bool helper_step(struct app *a, int tag, const char *cmd, const char *undo, const char *what, const char *w_undo, const char *w_do, const void *data,
                        size_t n)
{
    if (a->action_busy) {
        still_busy(a);
        return false;
    }
    struct step *s = undo || tag == T_UFW ? step_new(ST_ACCT, NULL) : NULL;
    if (((undo || tag == T_UFW) && !s) || !srvsess_send(&a->sess, tag, data, n, "%s", cmd)) {
        step_free(s);
        still_busy(a);
        return false;
    }
    snprintf(a->acct_what, sizeof(a->acct_what), "%s", what);
    if (s) {
        snprintf(s->what, sizeof(s->what), "%s", what);
        s->once = !undo;
        snprintf(s->cmd[0], sizeof(s->cmd[0]), "%s", undo ? undo : "");
        snprintf(s->cmd[1], sizeof(s->cmd[1]), "%s", cmd);
        snprintf(s->words[0], sizeof(s->words[0]), "%s", w_undo);
        snprintf(s->words[1], sizeof(s->words[1]), "%s", w_do);
    }
    a->op.s = s;
    a->op.side = -1;
    a->op.draft = -1;
    a->action_busy = true;
    msg(a, "%s ...", what);
    return true;
}

static bool acct_send(struct app *a, const char *cmd, const char *undo, const char *what, const char *w_undo, const char *w_do, const void *data, size_t n)
{
    return helper_step(a, T_ACCT, cmd, undo, what, w_undo, w_do, data, n);
}

static void acct_open_card(struct app *a, enum acct_act act, const char *name)
{
    memset(&a->acct, 0, sizeof(a->acct));
    a->acct.act = act;
    snprintf(a->acct.name, sizeof(a->acct.name), "%.39s", name);
    a->confirm = C_ACCT;
    a->card_hover = a->card_down = -1;
    a->sfocus = a->pfocus = false;
    a->win.redraw = true;
}

/* A press on one of the buttons of the Users / Groups pages: the administrator first, then a card or the request itself. `arg` is a person
 * or "GROUP PERSON"; `on` says which way a switch goes. */
static void acct_act(struct app *a, enum acct_act act, const char *arg, int on)
{
    if (a->sess.state != SS_ON) {
        open_login(a, PEND_ACCT, act * 2 + on, arg);
        return;
    }
    char cmd[200], undo[200], what[200], wu[160], wd[160];
    switch (act) {
    case ACT_ADD:
    case ACT_PASS:
    case ACT_DEL:
    case ACT_GADD:
    case ACT_GDEL:
    case ACT_NEWSITE:
    case ACT_NEWSHARE:
    case ACT_EDITSHARE:
    case ACT_SMBADD:
    case ACT_SMBPASS:
    case ACT_SMBDEL:
    case ACT_NEWEXPORT:
    case ACT_EDITEXPORT:
    case ACT_FORMAT:
    case ACT_NEWBACKUP:
    case ACT_NEWTABLE:
    case ACT_NEWPART:
    case ACT_DELPART:
    case ACT_NEWCRON:
        acct_open_card(a, act, arg);
        break;
    case ACT_ADMIN:
        snprintf(cmd, sizeof(cmd), "account admin %s %d", arg, on);
        snprintf(undo, sizeof(undo), "account admin %s %d", arg, !on);
        snprintf(what, sizeof(what), on ? tr("Made %s an administrator") : tr("Took %s out of the administrators"), arg);
        snprintf(wu, sizeof(wu), on ? tr("%s is no administrator again.") : tr("%s is an administrator again."), arg);
        snprintf(wd, sizeof(wd), on ? tr("%s is an administrator.") : tr("%s is no administrator."), arg);
        acct_send(a, cmd, undo, what, wu, wd, NULL, 0);
        break;
    case ACT_MEMBER: {
        char g[40] = "", u[40] = "";
        if (sscanf(arg, "%39s %39s", g, u) != 2)
            break;
        snprintf(cmd, sizeof(cmd), "group member %s %s %d", g, u, on);
        snprintf(undo, sizeof(undo), "group member %s %s %d", g, u, !on);
        snprintf(what, sizeof(what), on ? tr("Added %s to the group %s") : tr("Took %s out of the group %s"), u, g);
        snprintf(wu, sizeof(wu), on ? tr("%s is out of the group %s again.") : tr("%s is in the group %s again."), u, g);
        snprintf(wd, sizeof(wd), on ? tr("%s is in the group %s.") : tr("%s is out of the group %s."), u, g);
        acct_send(a, cmd, undo, what, wu, wd, NULL, 0);
        break;
    }
    }
}

/* The file name, the domain and the folder of a new site: NULL when they are fine, else what is wrong. */
static const char *web_site_check(const char *name, const char *dom, const char *dir)
{
    if (!name[0] || strlen(name) > 60 || !isalnum((unsigned char)name[0]) || strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789._-") != strlen(name) || strstr(name, ".."))
        return tr("The file name: small letters, digits, . _ -");
    if (!dom[0] || strlen(dom) > 80 || strspn(dom, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != strlen(dom) || strstr(dom, ".."))
        return tr("The domain name: letters, digits, . and -");
    if (dir[0] != '/' || strlen(dir) > 100 || strspn(dir, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/._-") != strlen(dir) || strstr(dir, ".."))
        return tr("The folder: a full path like /var/www/example");
    return NULL;
}

/* OK of the card: the fields are looked at here, then the request goes to the helper. False: the card stays (with what is wrong under it). */
static const char *smb_submit(struct app *a);
static const char *nfs_submit(struct app *a);
static void nfs_remove(struct app *a, int lineno);
static void smb_remove(struct app *a, const char *name);

static bool acct_submit(struct app *a)
{
    char cmd[400], undo[200], what[200], wu[160], wd[160];
    const char *name = a->acct.name, *e = NULL;
    bool sent = false;
    a->acct.err[0] = 0;
    switch (a->acct.act) {
    case ACT_ADD: {
        const char *n = a->acct.f[0], *full = a->acct.f[1], *pw = a->acct.f[2];
        if (!srv_name_ok(n))
            e = tr("A user name: small letters, digits, _ and -, starting with a letter");
        else if (find_user(a, n) || find_group(a, n))
            e = tr("There is a person or a group of that name already");
        else if (!srv_gecos_ok(full))
            e = tr("The full name may not hold : , = and is at most 60 letters");
        else if (strlen(pw) > SRV_PW_MAX || strchr(pw, '\n'))
            e = tr("That is not a password the helper takes");
        if (e)
            break;
        snprintf(cmd, sizeof(cmd), "account add %s %zu %s", n, strlen(pw), full[0] ? full : n);
        snprintf(what, sizeof(what), tr("Added %s"), n);
        sent = acct_send(a, cmd, NULL, what, "", "", pw, strlen(pw));
        break;
    }
    case ACT_PASS:
        if (!a->acct.f[0][0])
            e = tr("A password cannot be empty");
        else if (strcmp(a->acct.f[0], a->acct.f[1]))
            e = tr("The two are not the same");
        else if (strlen(a->acct.f[0]) > SRV_PW_MAX)
            e = tr("That is too long a password");
        if (e)
            break;
        snprintf(cmd, sizeof(cmd), "account passwd %s %zu", name, strlen(a->acct.f[0]));
        snprintf(what, sizeof(what), tr("New password for %s"), name);
        sent = acct_send(a, cmd, NULL, what, "", "", a->acct.f[0], strlen(a->acct.f[0]));
        break;
    case ACT_DEL:
        snprintf(cmd, sizeof(cmd), "account del %s %d", name, a->acct.home ? 1 : 0);
        snprintf(what, sizeof(what), tr("Deleted %s%s"), name, a->acct.home ? tr(" and the home folder") : "");
        sent = acct_send(a, cmd, NULL, what, "", "", NULL, 0);
        break;
    case ACT_GADD:
        if (!srv_name_ok(a->acct.f[0]))
            e = tr("A group name: small letters, digits, _ and -, starting with a letter");
        else if (find_user(a, a->acct.f[0]) || find_group(a, a->acct.f[0]))
            e = tr("There is a person or a group of that name already");
        if (e)
            break;
        snprintf(cmd, sizeof(cmd), "group add %s", a->acct.f[0]);
        snprintf(undo, sizeof(undo), "group del %s", a->acct.f[0]);
        snprintf(what, sizeof(what), tr("Added the group %s"), a->acct.f[0]);
        snprintf(wu, sizeof(wu), tr("The group %s is deleted again (it is empty)."), a->acct.f[0]);
        snprintf(wd, sizeof(wd), tr("The group %s is added again."), a->acct.f[0]);
        sent = acct_send(a, cmd, undo, what, wu, wd, NULL, 0);
        break;
    case ACT_NEWSITE: {
        const char *n = a->acct.f[0], *dom = a->acct.f[1], *dir = a->acct.f[2];
        char path[300];
        snprintf(path, sizeof(path), "/etc/apache2/sites-available/%.80s.conf", n);
        e = web_site_check(n, dom, dir);
        if (!e && exists(path))
            e = tr("There is a site of that file name already");
        if (e)
            break;
        char text[1200];
        int k = snprintf(text, sizeof(text),
                         "<VirtualHost *:80>\n    ServerName %s\n    DocumentRoot %s\n    ErrorLog ${APACHE_LOG_DIR}/%s-error.log\n"
                         "    CustomLog ${APACHE_LOG_DIR}/%s-access.log combined\n    <Directory %s>\n        Options -Indexes +FollowSymLinks\n"
                         "        AllowOverride All\n        Require all granted\n    </Directory>\n</VirtualHost>\n",
                         dom, dir, n, n, dir);
        struct srv_draft *d = srv_draft_open(&a->drafts, path, "", 0, false);
        if (!d || !srv_draft_set(d, text, (size_t)k)) {
            e = tr("No copy could be made");
            break;
        }
        changes_refresh(a);
        acct_wipe(a);
        a->confirm = C_NONE;
        go_page(a, P_CHANGES, 0);
        msg(a, "%s", tr("The new site waits under Changes: apply it, then turn it on"));
        return true;
    }
    case ACT_NEWEXPORT:
    case ACT_EDITEXPORT:
        e = nfs_submit(a);
        if (!e) {
            acct_wipe(a);
            a->confirm = C_NONE;
            return true;
        }
        break;
    case ACT_NEWSHARE:
    case ACT_EDITSHARE:
        e = smb_submit(a);
        if (!e) {
            acct_wipe(a);
            a->confirm = C_NONE;
            return true;
        }
        break;
    case ACT_SMBADD:
    case ACT_SMBPASS: {
        bool fresh = a->acct.act == ACT_SMBADD;
        const char *who = fresh ? a->acct.f[0] : name, *pw = a->acct.f[fresh ? 1 : 0], *pw2 = a->acct.f[fresh ? 2 : 1];
        if (fresh && !find_user(a, who))
            e = tr("There is nobody of that name on the Users page");
        else if (!pw[0])
            e = tr("A password cannot be empty");
        else if (strcmp(pw, pw2))
            e = tr("The two are not the same");
        else if (strlen(pw) > SRV_PW_MAX)
            e = tr("That is too long a password");
        if (e)
            break;
        snprintf(cmd, sizeof(cmd), "smbuser set %.40s %zu", who, strlen(pw));
        snprintf(what, sizeof(what), tr("Samba password of %.40s set"), who);
        sent = helper_step(a, T_SMBU, cmd, NULL, what, "", "", pw, strlen(pw));
        break;
    }
    case ACT_SMBDEL:
        snprintf(cmd, sizeof(cmd), "smbuser del %s", name);
        snprintf(what, sizeof(what), tr("%s is out of Samba: the shared folders are closed to them"), name);
        sent = helper_step(a, T_SMBU, cmd, NULL, what, "", "", NULL, 0);
        break;
    case ACT_NEWBACKUP: {
        struct srv_backup b;
        memset(&b, 0, sizeof(b));
        snprintf(b.name, sizeof(b.name), "%.31s", a->acct.f[0]);
        snprintf(b.src, sizeof(b.src), "%.159s", a->acct.f[1]);
        snprintf(b.dest, sizeof(b.dest), "%.159s", a->acct.f[2]);
        b.hour = 3;
        b.keep = 14;
        if (a->acct.f[3][0] && sscanf(a->acct.f[3], "%d%*[:.]%d", &b.hour, &b.minute) != 2)
            e = tr("Time of day: hours and minutes, such as 03:30");
        if (a->acct.f[4][0])
            b.keep = atoi(a->acct.f[4]);
        char path[200];
        snprintf(path, sizeof(path), SRV_BACKUP_FILE_FMT, b.name);
        if (e) {
            ;
        } else if (!srv_backup_name_ok(b.name)) {
            e = tr("A name: small letters, digits and -");
        } else if (!srv_backup_path_ok(b.src)) {
            e = tr("Folder to save: a full path, such as /srv/photos");
        } else if (!exists(b.src)) {
            e = tr("That folder is not there");
        } else if (!srv_backup_valid(&b)) {
            e = tr("The copies go below /mnt, /media, /srv, /disks, /data or /var/backups (not into the folder itself); a time of day; 1 to 365 days");
        } else if (exists(path)) {
            e = tr("There is a backup of that name already");
        }
        if (e)
            break;
        size_t len = 0;
        char *text = srv_backup_text(&b, &len);
        struct srv_draft *d = text ? srv_draft_open(&a->drafts, path, "", 0, false) : NULL;
        bool made = d && srv_draft_set(d, text, len);
        free(text);
        if (!made) {
            e = tr("No copy could be made");
            break;
        }
        changes_refresh(a);
        acct_wipe(a);
        a->confirm = C_NONE;
        go_page(a, P_CHANGES, 0);
        msg(a, "%s", tr("The backup waits under Changes: apply it, and cron makes a copy every day"));
        return true;
    }
    case ACT_FORMAT: {
        const char *fs = a->acct.f[0][0] ? a->acct.f[0] : "ext4", *label = a->acct.f[1];
        const struct srv_blk *b = NULL;
        for (int i = 0; i < a->nblk; i++)
            if (!strcmp(a->blk[i].name, name))
                b = &a->blk[i];
        bool label_ok = strlen(label) <= 16;
        for (const char *c = label; *c; c++)
            label_ok = label_ok && (isalnum((unsigned char)*c) || *c == '_' || *c == '-');
        if (!b || !blk_formattable(b))
            e = tr("That partition is not there any more, or it is in use");
        else if (strcmp(fs, "ext4") && strcmp(fs, "xfs") && strcmp(fs, "vfat"))
            e = tr("A file system: ext4, xfs or vfat");
        else if (!label_ok)
            e = tr("A label: letters, digits, _ and -, 16 at most");
        else if (strcmp(a->acct.f[2], name))
            e = tr("To be sure, type the name of the partition as it is written above");
        if (e)
            break;
        snprintf(cmd, sizeof(cmd), "disk format %s %s%s%s", name, fs, label[0] ? " " : "", label);
        snprintf(what, sizeof(what), tr("Formatted %.40s as %.10s: it is empty now"), name, fs);
        sent = helper_step(a, T_ACCT, cmd, NULL, what, "", "", NULL, 0);
        break;
    }
    case ACT_NEWCRON: {
        const char *who = a->acct.f[0], *cmdline = a->acct.f[2];
        char when[64] = "";
        if (!srv_cron_user_ok(who))
            e = tr("A person: a name of the Users page");
        else if (!srv_cron_when_make(a->acct.f[1], when, sizeof(when)))
            e = tr("When: daily 03:30, hourly, every 15 minutes, weekly mon 04:00, at start-up, or five fields such as 30 3 * * *");
        else if (!srv_cron_cmd_ok(cmdline))
            e = tr("A command on one line (300 characters at most); a percent sign is written \\%");
        if (e)
            break;
        char big[700];
        snprintf(big, sizeof(big), "crontab add %.31s %.63s %.300s", who, when, cmdline);
        snprintf(what, sizeof(what), tr("A job is in the crontab of %.31s"), who);
        sent = helper_step(a, T_ACCT, big, NULL, what, "", "", NULL, 0);
        break;
    }
    case ACT_NEWTABLE:
    case ACT_NEWPART:
    case ACT_DELPART: {
        int bi = -1;
        for (int i = 0; i < a->nblk; i++)
            if (!strcmp(a->blk[i].name, name))
                bi = i;
        bool part = a->acct.act == ACT_DELPART;
        char size[16] = "max";
        if (a->acct.act == ACT_NEWPART && a->acct.f[0][0]) {
            snprintf(size, sizeof(size), "%.12s", a->acct.f[0]);
            if (size[0] && size[strlen(size) - 1] >= 'a' && size[strlen(size) - 1] <= 'z')
                size[strlen(size) - 1] = (char)(size[strlen(size) - 1] - 'a' + 'A');
        }
        bool has_parts = false;
        unsigned long long free_b = 0;
        if (bi < 0 || (part ? !blk_deletable(a, bi) : !blk_table_free(a, bi, &has_parts, &free_b)))
            e = tr("That disk is not there any more, or something on it is in use");
        else if (a->acct.act == ACT_NEWTABLE && has_parts)
            e = tr("That disk has partitions: take them out first");
        else if (a->acct.act == ACT_NEWPART && !srv_part_size_ok(size))
            e = tr("A size such as 500M, 20G or 1T, or blank for all that is free");
        else if (a->acct.act != ACT_NEWPART && strcmp(a->acct.f[0], name))
            e = tr("To be sure, type the name as it is written above");
        if (e)
            break;
        if (a->acct.act == ACT_NEWTABLE) {
            snprintf(cmd, sizeof(cmd), "disk newtable %s", name);
            snprintf(what, sizeof(what), tr("A new, empty table is on %.40s: make partitions in it"), name);
        } else if (a->acct.act == ACT_NEWPART) {
            snprintf(cmd, sizeof(cmd), "disk newpart %s %s", name, size);
            snprintf(what, sizeof(what), tr("A new partition is on %.40s: format it to use it"), name);
        } else {
            snprintf(cmd, sizeof(cmd), "disk delpart %s", name);
            snprintf(what, sizeof(what), tr("Took %.40s out of the table: what was on it is lost"), name);
        }
        sent = helper_step(a, T_ACCT, cmd, NULL, what, "", "", NULL, 0);
        break;
    }
    case ACT_GDEL:
        snprintf(cmd, sizeof(cmd), "group del %s", name);
        snprintf(what, sizeof(what), tr("Deleted the group %s"), name);
        sent = acct_send(a, cmd, NULL, what, "", "", NULL, 0);
        break;
    default:
        break;
    }
    if (e)
        snprintf(a->acct.err, sizeof(a->acct.err), "%s", e);
    if (sent) {
        acct_wipe(a);
        a->confirm = C_NONE;
    }
    return sent;
}

/* ---- the address form ------------------------------------------------------------------------------------------------------- */

/* The wired interfaces the form offers (the tests name their own in $MELLAGUI_SERVER_NETIFS). */
static int net_ifs(const struct app *a, char names[][24], int max)
{
    int n = 0;
    const char *env = getenv("MELLAGUI_SERVER_NETIFS");
    if (env) {
        for (const char *s = env; *s && n < max;) {
            size_t l = strcspn(s, " ");
            if (l && l < 24)
                snprintf(names[n++], 24, "%.*s", (int)l, s);
            s += l + (s[l] ? 1 : 0);
        }
        return n;
    }
    for (int i = 0; i < a->nnif && n < max; i++)
        if (srv_net_eligible(a->nif[i].name))
            snprintf(names[n++], 24, "%s", a->nif[i].name);
    return n;
}

/* "192.168.1.20/24" of an interface as it is now. */
static void live_cidr(const char *ifname, char *out, size_t n)
{
    out[0] = 0;
    struct ifaddrs *ifs = NULL;
    if (getifaddrs(&ifs) < 0)
        return;
    for (struct ifaddrs *i = ifs; i; i = i->ifa_next)
        if (i->ifa_name && !strcmp(i->ifa_name, ifname) && i->ifa_addr && i->ifa_addr->sa_family == AF_INET && i->ifa_netmask) {
            char t[INET_ADDRSTRLEN];
            inet_ntop(AF_INET, &((struct sockaddr_in *)(void *)i->ifa_addr)->sin_addr, t, sizeof(t));
            unsigned m = ntohl(((struct sockaddr_in *)(void *)i->ifa_netmask)->sin_addr.s_addr);
            snprintf(out, n, "%s/%d", t, __builtin_popcount(m));
            break;
        }
    freeifaddrs(ifs);
}

/* The default gateway of an interface and the DNS servers of the machine, as the kernel and resolv.conf say. */
static void live_route(const char *ifname, char *gw, size_t n)
{
    char buf[8192];
    gw[0] = 0;
    if (slurp("/proc/net/route", buf, sizeof(buf)) < 0)
        return;
    for (char *l = strtok(buf, "\n"); l; l = strtok(NULL, "\n")) {
        char name[32];
        unsigned dest, via;
        if (sscanf(l, "%31s %x %x", name, &dest, &via) == 3 && !strcmp(name, ifname) && dest == 0 && via != 0) {
            snprintf(gw, n, "%u.%u.%u.%u", via & 255, (via >> 8) & 255, (via >> 16) & 255, via >> 24);
            return;
        }
    }
}

static void live_dns(char *out, size_t n)
{
    char buf[4096];
    out[0] = 0;
    if (slurp("/etc/resolv.conf", buf, sizeof(buf)) < 0)
        return;
    int k = 0;
    for (char *l = strtok(buf, "\n"); l && k < 2; l = strtok(NULL, "\n")) {
        char ip[64];
        if (sscanf(l, "nameserver %63s", ip) == 1 && srv_net_ip(ip)) {
            size_t len = strlen(out);
            snprintf(out + len, n - len, "%s%s", k ? ", " : "", ip);
            k++;
        }
    }
}

/* The form from what the machine does now (no drop-in file of ours yet): the values are there when "Fixed address" is chosen. */
static void net_defaults(struct app *a)
{
    char names[8][24];
    int n = net_ifs(a, names, 8);
    snprintf(a->n_if, sizeof(a->n_if), "%s", n ? names[0] : "");
    a->n_dhcp = true;
    live_cidr(a->n_if, a->n_addr, sizeof(a->n_addr));
    live_route(a->n_if, a->n_gw, sizeof(a->n_gw));
    live_dns(a->n_dns, sizeof(a->n_dns));
}

static void net_loaded(struct app *a, const char *text, size_t n)
{
    struct srv_net f;
    free(a->net_text);
    a->net_text = malloc(n + 1);
    if (!a->net_text) {
        a->net_state = 3;
        snprintf(a->net_err, sizeof(a->net_err), tr("No memory"));
        return;
    }
    memcpy(a->net_text, text, n);
    a->net_text[n] = 0;
    a->net_len = n;
    a->net_there = true;
    if (!srv_net_parse(text, n, &f)) {
        a->net_state = 3;
        snprintf(a->net_err, sizeof(a->net_err), tr("%s holds something this form did not write: change it as a file under Settings files"), SRV_DROPIN_NET);
        return;
    }
    snprintf(a->n_if, sizeof(a->n_if), "%s", f.ifname);
    a->n_dhcp = f.dhcp;
    snprintf(a->n_addr, sizeof(a->n_addr), "%s", f.addr);
    snprintf(a->n_gw, sizeof(a->n_gw), "%s", f.gw);
    snprintf(a->n_dns, sizeof(a->n_dns), "%s", f.dns);
    if (!f.dhcp && !f.addr[0])
        net_defaults(a);
    a->net_state = 2;
    a->net_touched = false;
}

/* Asked for when the Network page is open and the administrator is in: the drop-in file is read by the helper (netplan files are for root only). */
static void net_ask(struct app *a)
{
    a->net_touched = false;
    a->net_there = false;
    if (!exists(SRV_DROPIN_NET)) {
        net_defaults(a);
        a->net_state = 2;
        return;
    }
    if (srvsess_send(&a->sess, T_NETR, NULL, 0, "read %s", SRV_DROPIN_NET))
        a->net_state = 1;
}

static void net_form(const struct app *a, struct srv_net *f)
{
    memset(f, 0, sizeof(*f));
    snprintf(f->ifname, sizeof(f->ifname), "%s", a->n_if);
    f->dhcp = a->n_dhcp;
    if (!f->dhcp) {
        snprintf(f->addr, sizeof(f->addr), "%s", a->n_addr);
        snprintf(f->gw, sizeof(f->gw), "%s", a->n_gw);
    }
    snprintf(f->dns, sizeof(f->dns), "%s", a->n_dns);
}

static bool net_differs(const struct app *a)
{
    if (!a->net_touched)
        return false;
    struct srv_net f;
    net_form(a, &f);
    size_t n = 0;
    char *t = srv_net_render(&f, &n);
    bool d = !t || !a->net_there || n != a->net_len || memcmp(t, a->net_text, n);
    free(t);
    return d;
}

/* The form's values put into the draft of the drop-in; then the Changes page shows the difference. */
static void net_save(struct app *a)
{
    struct srv_net f;
    char why[200];
    net_form(a, &f);
    if (a->net_state != 2 || !net_differs(a))
        return;
    if (!srv_net_check(&f, why, sizeof(why))) {
        msg(a, "%s", why);
        return;
    }
    size_t n = 0;
    char *t = srv_net_render(&f, &n);
    struct srv_draft *d = t ? srv_draft_open(&a->drafts, SRV_DROPIN_NET, a->net_there ? a->net_text : "", a->net_there ? a->net_len : 0, a->net_there) : NULL;
    bool ok = d && srv_draft_set(d, t, n);
    free(t);
    changes_refresh(a);
    if (!ok) {
        msg(a, "%s", tr("No copy could be made"));
        return;
    }
    go_page(a, P_CHANGES, 0);
}

static void net_field(struct app *a, int i, char **buf, size_t *max)
{
    *buf = i == 1 ? a->n_addr : i == 2 ? a->n_gw : a->n_dns;
    *max = i == 1 ? sizeof(a->n_addr) : i == 2 ? sizeof(a->n_gw) : sizeof(a->n_dns);
}

/* ---- the firewall form ------------------------------------------------------------------------------------------------------ */

static const char *const FW_VERBS[] = { "allow", "deny", "limit" };
static const char *const FW_PROTOS[] = { "tcp", "udp", "any" };
static const char *const FW_POLICIES[] = { "deny", "allow", "reject" };

/* ufw.conf and /etc/default/ufw are for everybody to read: whether it is on, and the default policies. */
static void fw_read_files(struct app *a)
{
    char buf[4096];
    a->fw_files = true;
    a->fw_on = slurp("/etc/ufw/ufw.conf", buf, sizeof(buf)) >= 0 && strstr(buf, "ENABLED=yes") != NULL;
    snprintf(a->fw_in, sizeof(a->fw_in), "deny");
    snprintf(a->fw_out, sizeof(a->fw_out), "allow");
    if (slurp("/etc/default/ufw", buf, sizeof(buf)) < 0)
        return;
    static const char *const keys[2] = { "DEFAULT_INPUT_POLICY=", "DEFAULT_OUTPUT_POLICY=" };
    for (int k = 0; k < 2; k++) {
        const char *v = strstr(buf, keys[k]);
        if (!v)
            continue;
        v += strlen(keys[k]);
        if (*v == '"')
            v++;
        char *dst = k ? a->fw_out : a->fw_in;
        snprintf(dst, sizeof(a->fw_in), "%s", !strncmp(v, "ACCEPT", 6) ? "allow" : !strncmp(v, "REJECT", 6) ? "reject" : "deny");
    }
}

/* Does `to` ("22/tcp", "80,443/tcp", "6000:6010/tcp") name this port? */
static bool fw_to_has(const char *to, int port)
{
    for (const char *s = to; *s;) {
        if (!isdigit((unsigned char)*s)) {
            if (*s == ' ' || *s == '/')
                break;
            s++;
            continue;
        }
        char *end;
        long a = strtol(s, &end, 10), b = a;
        if (*end == ':')
            b = strtol(end + 1, &end, 10);
        if (port >= a && port <= b)
            return true;
        s = *end == ',' ? end + 1 : end;
        if (*end != ',')
            break;
    }
    return false;
}

/* Is there a rule that lets SSH in (a port, a name, or everything)? A hint before the firewall is turned on, not a promise. */
static bool fw_lets_ssh_in(const struct app *a)
{
    int one = 22, *ports = a->ssh_valid ? (int *)a->ssh.ports : &one, np = a->ssh_valid ? LM_MIN(a->ssh.nports, SRV_SSH_PORTS) : 1;
    for (int i = 0; i < a->fw.n; i++) {
        const struct srv_ufw_rule *r = &a->fw.r[i];
        if (strncmp(r->action, "ALLOW", 5) && strncmp(r->action, "LIMIT", 5))
            continue;
        if (!strncmp(r->to, "Anywhere", 8) || !strcasecmp(r->to, "SSH") || !strcasecmp(r->to, "OpenSSH"))
            return true;
        for (int k = 0; k < np; k++)                                    /* (any of its ports: the first one alone would miss "22, 22222") */
            if (fw_to_has(r->to, ports[k]))
                return true;
    }
    return false;
}

/* The rules as shown: the twin of a rule for the other address family (v6) is not a row of its own. */
static bool fw_hidden(const struct app *a, int i)
{
    const struct srv_ufw_rule *r = &a->fw.r[i];
    if (!r->v6)
        return false;
    char to[72], from[72];
    snprintf(to, sizeof(to), "%.*s", (int)strcspn(r->to, "("), r->to);
    snprintf(from, sizeof(from), "%.*s", (int)strcspn(r->from, "("), r->from);
    for (char *s = to + strlen(to); s > to && s[-1] == ' '; )
        *--s = 0;
    for (char *s = from + strlen(from); s > from && s[-1] == ' '; )
        *--s = 0;
    for (int k = 0; k < a->fw.n; k++)
        if (!a->fw.r[k].v6 && !strcmp(a->fw.r[k].to, to) && !strcmp(a->fw.r[k].from, from) && !strcmp(a->fw.r[k].action, r->action))
            return true;
    return false;
}

static void fw_ask(struct app *a)
{
    if (srvsess_send(&a->sess, T_UFWS, NULL, 0, "ufw status"))
        a->fw_state = 1;
}

static void fw_field(struct app *a, int i, char **buf, size_t *max)
{
    *buf = i == 1 ? a->f_fport : a->f_ffrom;
    *max = i == 1 ? sizeof(a->f_fport) : sizeof(a->f_ffrom);
}

static void fw_turn(struct app *a, int on)
{
    if (!a->fw_files || on == (a->fw_on ? 1 : 0) || a->action_busy)
        return;
    if (a->sess.state != SS_ON) {
        open_login(a, PEND_FW, on, "");
        return;
    }
    char what[100], wu[100], wd[100];
    snprintf(what, sizeof(what), "%s", on ? tr("Turned the firewall on") : tr("Turned the firewall off"));
    snprintf(wu, sizeof(wu), "%s", on ? tr("The firewall is off again.") : tr("The firewall is on again."));
    snprintf(wd, sizeof(wd), "%s", on ? tr("The firewall is on.") : tr("The firewall is off."));
    helper_step(a, T_UFW, on ? "ufw enable" : "ufw disable", on ? "ufw disable" : "ufw enable", what, wu, wd, NULL, 0);
}

static void fw_default(struct app *a, int dir, int pol)
{
    const char *now = dir ? a->fw_out : a->fw_in, *dn = dir ? "outgoing" : "incoming";
    if (!a->fw_files || pol < 0 || pol > 2 || !strcmp(now, FW_POLICIES[pol]) || a->action_busy)
        return;
    if (a->sess.state != SS_ON) {
        open_login(a, PEND_FW, 10 + dir * 3 + pol, "");
        return;
    }
    char cmd[100], undo[100], what[120], wu[120], wd[120];
    snprintf(cmd, sizeof(cmd), "ufw default %s %s", FW_POLICIES[pol], dn);
    snprintf(undo, sizeof(undo), "ufw default %s %s", now, dn);
    snprintf(what, sizeof(what), dir ? tr("Default for outgoing connections: %s") : tr("Default for incoming connections: %s"), FW_POLICIES[pol]);
    snprintf(wu, sizeof(wu), dir ? tr("The default for outgoing connections is %s again.") : tr("The default for incoming connections is %s again."), now);
    snprintf(wd, sizeof(wd), dir ? tr("The default for outgoing connections is %s.") : tr("The default for incoming connections is %s."), FW_POLICIES[pol]);
    helper_step(a, T_UFW, cmd, undo, what, wu, wd, NULL, 0);
}

static void fw_add(struct app *a)
{
    if (a->sess.state != SS_ON || a->fw_state != 2)
        return;
    const char *verb = FW_VERBS[LM_CLAMP(a->f_act, 0, 2)], *proto = FW_PROTOS[LM_CLAMP(a->f_proto, 0, 2)];
    char from[24];
    snprintf(from, sizeof(from), "%s", a->f_ffrom[0] ? a->f_ffrom : "any");
    if (!srv_ufw_port_ok(a->f_fport, proto)) {
        msg(a, "%s", strchr(a->f_fport, ':') ? tr("A range (6000:6010) needs TCP or UDP") : tr("The port is a number from 1 to 65535"));
        return;
    }
    if (!srv_ufw_src_ok(from)) {
        msg(a, "%s", tr("From: an address like 192.168.1.5 or a network like 192.168.1.0/24, or nothing for everybody"));
        return;
    }
    char cmd[200], undo[200], what[200], wu[200], wd[200];
    snprintf(cmd, sizeof(cmd), "ufw add %s %s %s %s", verb, proto, a->f_fport, from);
    snprintf(undo, sizeof(undo), "ufw del %s %s %s %s", verb, proto, a->f_fport, from);
    const char *colon = strstr(tr("Added the rule: %s %s port %s from %s"), ": ");
    size_t rule_at = colon ? (size_t)(colon + 2 - tr("Added the rule: %s %s port %s from %s")) : 0;
    snprintf(what, sizeof(what), tr("Added the rule: %s %s port %s from %s"), verb, !strcmp(proto, "any") ? tr("tcp and udp") : proto, a->f_fport,
             !strcmp(from, "any") ? tr("anywhere") : from);
    snprintf(wu, sizeof(wu), tr("The rule is gone again: %.150s"), what + rule_at);
    snprintf(wd, sizeof(wd), tr("The rule is there again: %.150s"), what + rule_at);
    if (helper_step(a, T_UFW, cmd, undo, what, wu, wd, NULL, 0))
        a->f_fport[0] = 0;
}

static void fw_delete(struct app *a, int i)
{
    if (i < 0 || i >= a->fw.n || a->sess.state != SS_ON)
        return;
    const struct srv_ufw_rule *r = &a->fw.r[i];
    char cmd[400], what[300];
    snprintf(cmd, sizeof(cmd), "ufw rm %d %s|%s|%s", r->num, r->to, r->action, r->from);
    snprintf(what, sizeof(what), tr("Deleted the rule: %s %s %s"), r->to, r->action, r->from);
    helper_step(a, T_UFW, cmd, NULL, what, "", "", NULL, 0);
}

/* ---- the forms of the services ---------------------------------------------------------------------------------------------- */

static const struct srv_field PHP_FIELDS[] = {
    { "memory_limit", N_("Memory of a script"), FK_SIZE, NULL, NULL, N_("128M, 512M, -1 = no limit") },
    { "upload_max_filesize", N_("Largest upload"), FK_SIZE, NULL, NULL, "2M, 64M" },
    { "post_max_size", N_("Largest request"), FK_SIZE, NULL, NULL, N_("at least as big as an upload") },
    { "max_execution_time", N_("Seconds a script runs"), FK_NUM, NULL, NULL, N_("0 = no limit") },
    { "max_input_vars", N_("Form fields a request has"), FK_NUM, NULL, NULL, "" },
    { "display_errors", N_("Errors on the page"), FK_BOOL, "On|Off", NULL, N_("Off on a real site") },
    { "date.timezone", N_("Time zone"), FK_TEXT, NULL, NULL, "Europe/Tallinn" },
};
static const struct srv_field TIME_FIELDS[] = {
    { "NTP", N_("Time servers"), FK_TEXT, NULL, N_("Time"), N_("blank separated names") },
    { "FallbackNTP", N_("If those do not answer"), FK_TEXT, NULL, N_("Time"), N_("blank separated names") },
};
static const struct srv_field DNS_FIELDS[] = {
    { "DNS", N_("DNS servers"), FK_TEXT, NULL, "Resolve", N_("addresses, blank separated") },
    { "FallbackDNS", N_("If those do not answer"), FK_TEXT, NULL, "Resolve", "addresses" },
    { "Domains", N_("Search domains"), FK_TEXT, NULL, "Resolve", "" },
    { "DNSSEC", "DNSSEC", FK_CHOICE, "no|allow-downgrade|yes", "Resolve", "" },
    { "DNSOverTLS", N_("DNS over TLS"), FK_CHOICE, "no|opportunistic|yes", "Resolve", "" },
    { N_("Cache"), N_("Cache answers"), FK_CHOICE, "yes|no|no-negative", "Resolve", "" },
};
static const struct srv_field DB_FIELDS[] = {
    { "max_connections", N_("Connections at once"), FK_NUM, NULL, "mysqld", "" },
    { "innodb_buffer_pool_size", N_("Memory for tables"), FK_SIZE, NULL, "mysqld", "512M, 2G" },
    { "max_allowed_packet", N_("Largest query"), FK_SIZE, NULL, "mysqld", "16M, 64M" },
    { "wait_timeout", N_("Seconds an idle connection stays"), FK_NUM, NULL, "mysqld", "" },
    { "slow_query_log", N_("Log slow queries"), FK_BOOL, "ON|OFF", "mysqld", "" },
};
static const struct srv_field F2B_FIELDS[] = {
    { "bantime", N_("How long a ban lasts"), FK_TEXT, NULL, "DEFAULT", N_("10m, 1h, 1d, -1 = for ever") },
    { "findtime", N_("Looked at this long"), FK_TEXT, NULL, "DEFAULT", "10m" },
    { "maxretry", N_("Failures before a ban"), FK_NUM, NULL, "DEFAULT", "" },
    { "ignoreip", N_("Never ban these"), FK_TEXT, NULL, "DEFAULT", N_("addresses and networks, blank separated") },
    { "enabled", N_("Guard SSH logins"), FK_BOOL, "true|false", "sshd", N_("the sshd jail") },
};
static const struct srv_field WEB_FIELDS[] = {
    { "Timeout", N_("Seconds a request may take"), FK_NUM, NULL, NULL, "" },
    { "KeepAlive", N_("Keep connections open"), FK_BOOL, "On|Off", NULL, "" },
    { "KeepAliveTimeout", N_("Seconds an idle one stays"), FK_NUM, NULL, NULL, "" },
    { "MaxKeepAliveRequests", N_("Requests on one connection"), FK_NUM, NULL, NULL, "" },
    { "ServerTokens", N_("What the server tells about itself"), FK_CHOICE, "Prod|Major|Minor|Min|OS|Full", NULL, N_("Prod says least") },
    { "ServerSignature", N_("Signature on error pages"), FK_CHOICE, "Off|On|EMail", NULL, "" },
    { "HostnameLookups", N_("Look up names of visitors"), FK_CHOICE, "Off|On|Double", NULL, N_("Off is faster") },
};
#define FORM(t, p, b, sep, head, c, F) { t, p, b, sep, head, c, F, (int)(sizeof(F) / sizeof(F[0])) }
static const struct srv_form FORMS[] = {
    FORM(N_("PHP settings (php-fpm)"), "/etc/php/%V/fpm/conf.d/99-mellagui.ini", "/etc/php/%V/fpm/php.ini", " = ",
         "Written by mellagui-server. PHP reads the files of conf.d after php.ini, and this one last.", ';', PHP_FIELDS),
    FORM(N_("Time servers"), "/etc/systemd/timesyncd.conf.d/99-mellagui.conf", "/etc/systemd/timesyncd.conf", "=",
         "Written by mellagui-server. systemd reads the files of timesyncd.conf.d after timesyncd.conf.", '#', TIME_FIELDS),
    FORM(N_("DNS settings"), "/etc/systemd/resolved.conf.d/99-mellagui.conf", "/etc/systemd/resolved.conf", "=",
         "Written by mellagui-server. systemd reads the files of resolved.conf.d after resolved.conf.", '#', DNS_FIELDS),
    FORM(N_("Database settings (MariaDB)"), "/etc/mysql/mariadb.conf.d/99-mellagui.cnf", "/etc/mysql/mariadb.cnf /etc/mysql/mariadb.conf.d/50-server.cnf", " = ",
         "Written by mellagui-server. MariaDB reads the files of mariadb.conf.d in order, and this one last.", '#', DB_FIELDS),
    FORM(N_("Settings of fail2ban"), "/etc/fail2ban/jail.d/99-mellagui.local", "/etc/fail2ban/jail.conf /etc/fail2ban/jail.local", " = ",
         "Written by mellagui-server. fail2ban reads the .local files of jail.d last.", '#', F2B_FIELDS),
    FORM(N_("Common settings of Apache"), "/etc/apache2/conf-enabled/zz-mellagui.conf", "/etc/apache2/apache2.conf /etc/apache2/conf-enabled/security.conf", " ",
         "Written by mellagui-server. Apache reads conf-enabled in the order of the names, and this one (zz) last.", '#', WEB_FIELDS),
};
enum { FM_PHP, FM_TIME, FM_DNS, FM_DB, FM_F2B, FM_WEB };

/* The form of a service page, NULL when it has none: by what the service is, and which program really runs it (the version of PHP is in `ver`). */
static const struct srv_form *form_for(const struct entry *e, char *ver, size_t vn)
{
    if (!e || !e->k)
        return NULL;
    const char *u = e->units[e->primary], *abbr = e->k->abbr;
    ver[0] = 0;
    if (!strcmp(abbr, "PHP")) {
        char v[8];
        if (sscanf(u, "php%7[0-9.]-fpm.service", v) == 1) {
            snprintf(ver, vn, "%s", v);
            return &FORMS[FM_PHP];
        }
    } else if (!strcmp(abbr, "Time") && !strcmp(u, "systemd-timesyncd.service")) {
        return &FORMS[FM_TIME];
    } else if (!strcmp(abbr, "DNS") && !strcmp(u, "systemd-resolved.service")) {
        return &FORMS[FM_DNS];
    } else if (!strcmp(abbr, "DB") && (!strcmp(u, "mariadb.service") || !strcmp(u, "mysql.service"))) {
        return &FORMS[FM_DB];
    } else if (!strcmp(abbr, "F2B") && !strcmp(u, "fail2ban.service")) {
        return &FORMS[FM_F2B];
    } else if (!strcmp(abbr, "Web") && !strcmp(u, "apache2.service")) {
        return &FORMS[FM_WEB];
    }
    return NULL;
}

/* `text` with %V replaced by the version. */
static void form_expand(const char *text, const char *ver, char *out, size_t n)
{
    size_t k = 0;
    for (const char *s = text; *s && k + 1 < n; s++) {
        if (s[0] == '%' && s[1] == 'V') {
            k += (size_t)snprintf(out + k, n - k, "%s", ver);
            s++;
        } else {
            out[k++] = *s;
        }
    }
    out[k < n ? k : n - 1] = 0;
}

static int fm_options(const struct srv_field *f, char labels[4][24])
{
    int n = 0;
    snprintf(labels[n++], 24, tr("Not set"));
    for (const char *s = f->words; s && *s && n < 4;) {
        size_t l = strcspn(s, "|");
        snprintf(labels[n++], 24, "%.*s", (int)(l < 23 ? l : 23), s);
        s += l + (s[l] ? 1 : 0);
    }
    return n;
}

/* The form of the open page: its drop-in file is read (it is ours, readable by everybody) and what the system's own files say is kept for the hints. */

static void fm_load(struct app *a)
{
    char ver[8];
    const struct entry *e = cur_entry(a);
    a->fm = form_for(e, ver, sizeof(ver));
    free(a->fm_text);
    a->fm_text = NULL;
    a->fm_state = 0;
    a->fm_focus = 0;
    a->fm_err[0] = 0;
    a->fm_there = false;
    if (!a->fm)
        return;
    snprintf(a->fm_unit, sizeof(a->fm_unit), "%s", e->units[e->primary]);
    form_expand(a->fm->path, ver, a->fm_path, sizeof(a->fm_path));
    a->fm_base[0] = 0;
    char base[600];
    form_expand(a->fm->base, ver, base, sizeof(base));
    for (const char *s = base; *s;) {                                   /* (every file with the root of the tests in front of it) */
        size_t l = strcspn(s, " ");
        char one[300], full[PATH_MAX];
        snprintf(one, sizeof(one), "%.*s", (int)(l < sizeof(one) - 1 ? l : sizeof(one) - 1), s);
        sys_path(one, full, sizeof(full));
        size_t k = strlen(a->fm_base);
        snprintf(a->fm_base + k, sizeof(a->fm_base) - k, "%s%s", k ? " " : "", full);
        s += l + (s[l] ? 1 : 0);
    }
    for (int i = 0; i < a->fm->nf; i++) {
        a->fm_v[i][0] = 0;
        snprintf(a->fm_now[i], SRV_FORM_VAL, "%s", srv_form_base(a->fm_base, a->fm->f[i].section, a->fm->f[i].key, !strchr(a->fm->sep, '=')));
    }
    a->fm_state = 2;
    if (!exists(a->fm_path))
        return;
    size_t n = 0;
    char *t = file_text(a->fm_path, &n);
    if (!t) {
        a->fm_state = 3;
        snprintf(a->fm_err, sizeof(a->fm_err), tr("%.150s cannot be read"), a->fm_path);
        return;
    }
    a->fm_text = t;
    a->fm_len = n;
    a->fm_there = true;
    if (!srv_form_parse(a->fm, t, n, a->fm_v)) {
        a->fm_state = 3;
        snprintf(a->fm_err, sizeof(a->fm_err), tr("%.100s holds something this form did not write: change it as a file under Settings files"), a->fm_path);
    }
}

static bool fm_differs(const struct app *a)
{
    if (!a->fm || a->fm_state != 2)
        return false;
    size_t n = 0;
    char *t = srv_form_render(a->fm, a->fm_v, &n);
    bool any = false;
    for (int i = 0; i < a->fm->nf; i++)
        any |= a->fm_v[i][0] != 0;
    bool d = a->fm_there ? !t || n != a->fm_len || memcmp(t, a->fm_text, n) : any;
    free(t);
    return d;
}

/* The values put into the draft of the drop-in; then the Changes page shows the difference. */
static void fm_save(struct app *a)
{
    if (!a->fm || a->fm_state != 2 || !fm_differs(a))
        return;
    for (int i = 0; i < a->fm->nf; i++)
        if (!srv_form_value_ok(&a->fm->f[i], a->fm_v[i])) {
            msg(a, tr("%s: that is not something this setting takes"), tr(a->fm->f[i].label));
            return;
        }
    size_t n = 0;
    char *t = srv_form_render(a->fm, a->fm_v, &n);
    struct srv_draft *d = t ? srv_draft_open(&a->drafts, a->fm_path, a->fm_there ? a->fm_text : "", a->fm_there ? a->fm_len : 0, a->fm_there) : NULL;
    bool ok = d && srv_draft_set(d, t, n);
    free(t);
    changes_refresh(a);
    if (!ok) {
        msg(a, "%s", tr("No copy could be made"));
        return;
    }
    go_page(a, P_CHANGES, 0);
}

/* ---- the steps that can be taken back --------------------------------------------------------------------------------------- */

static struct step *step_new(enum step_kind kind, const char *path)
{
    struct step *s = calloc(1, sizeof(*s));
    if (s) {
        s->kind = kind;
        s->when = time(NULL);
        snprintf(s->path, sizeof(s->path), "%.255s", path ? path : "");
    }
    return s;
}

static void step_free(struct step *s)
{
    if (!s)
        return;
    free(s->text[0]);
    free(s->text[1]);
    free(s);
}

static bool step_text(struct step *s, int k, const char *text, size_t n)
{
    free(s->text[k]);
    s->text[k] = NULL;
    s->len[k] = 0;
    if (!text)
        return true;
    s->text[k] = malloc(n + 1);
    if (!s->text[k])
        return false;
    memcpy(s->text[k], text, n);
    s->text[k][n] = 0;
    s->len[k] = n;
    return true;
}

static void step_push(struct app *a, int side, struct step *s)
{
    if (a->nhist[side] == HIST_MAX) {
        step_free(a->hist[side][0]);
        memmove(&a->hist[side][0], &a->hist[side][1], (HIST_MAX - 1) * sizeof(a->hist[side][0]));
        a->nhist[side]--;
    }
    a->hist[side][a->nhist[side]++] = s;
}

static void steps_clear(struct app *a, int side)
{
    while (a->nhist[side])
        step_free(a->hist[side][--a->nhist[side]]);
}

/* A new step was taken: it can be undone, and what had been undone cannot be done again any more. */
static void step_done_new(struct app *a, struct step *s)
{
    steps_clear(a, 1);
    step_push(a, 0, s);
    side_build(a);
}

/* The helper is through with the step it was at (`ok`: it did it; else `why` it did not). */
static void op_end(struct app *a, bool ok, const char *why)
{
    struct step *s = a->op.s;
    int side = a->op.side;
    a->op.s = NULL;
    a->action_busy = false;
    a->smb_scanned = false;
    a->nfs_scanned = false;
    if (!s)
        return;
    if (ok && s->kind == ST_FILE) {
        struct srv_draft *d = side < 0 && a->op.draft >= 0 ? &a->drafts.d[a->op.draft] : srv_draft_find(&a->drafts, s->path);
        if (side < 0 && a->op.draft >= 0 && d && d->used)
            srv_draft_applied(d, s->text[1] ? s->text[1] : "", s->len[1]);
        else if (d && d->used && !d->changed) {                         /* (its copy, maybe open in the editor, follows the file) */
            const char *now = s->text[side == 0 ? 0 : 1];
            srv_draft_open(&a->drafts, s->path, now ? now : "", s->len[side == 0 ? 0 : 1], now != NULL);
        }
    }
    if (side < 0) {
        if (ok) {
            if (why)
                msg(a, s->once ? "%.280s" : tr("%.220s  -  Ctrl+Z undoes it"), why);
            if (s->once) {
                steps_clear(a, 1);
                step_free(s);
            } else {
                step_done_new(a, s);
            }
        } else {
            msg(a, "%.290s", why ? why : tr("It did not happen"));
            step_free(s);
        }
    } else if (a->nhist[side] && a->hist[side][a->nhist[side] - 1] == s) {
        if (ok) {
            a->nhist[side]--;
            step_push(a, !side, s);
            msg(a, "%s: %.270s", side ? tr("Done again") : tr("Undone"), s->what);
        } else if (why && strstr(why, "changed by someone else")) {     /* it will never fit again */
            a->nhist[side]--;
            step_free(s);
            msg(a, tr("%.250s  (that step is forgotten)"), why);
        } else {
            msg(a, "%.290s", why ? why : tr("It did not happen"));
        }
    }
    changes_refresh(a);
    read_accounts(a);
    ssh_forget(a);
    a->next_files = 0;                                                  /* (what starts at boot may have changed) */
    queue_refresh(a);
    queue_page(a);
}

/* Writes the file of the step that is at work: how it was (an undo) or how the step leaves it. */
static void op_write(struct app *a)
{
    struct step *s = a->op.s;
    int to = a->op.side == 0 ? 0 : 1, from = !to;
    char hash[2 * LM_SHA256_LEN + 1] = "-";
    if (s->text[from])
        srv_hash(s->text[from], s->len[from], hash);
    bool sent = s->text[to] ? srvsess_send(&a->sess, T_WRITE, s->text[to], s->len[to], "write %s %s %zu", s->path, hash, s->len[to])
                            : srvsess_send(&a->sess, T_WRITE, NULL, 0, "remove %s %s", s->path, hash);
    if (!sent) {
        if (a->op.side < 0)
            step_free(s);
        a->op.s = NULL;
        a->action_busy = false;
        still_busy(a);
        return;
    }
    a->action_busy = true;
    msg(a, "%s %s ...", a->op.side == 0 ? tr("Putting back") : tr("Applying"), s->path);
}

/* A change that was thrown away comes back into Changes, or goes again: nothing on the machine is touched. */
static void step_discard(struct app *a, int side)
{
    struct step *s = a->hist[side][a->nhist[side] - 1];
    struct srv_draft *d = srv_draft_find(&a->drafts, s->path);
    bool ok = false;
    if (side == 0) {
        if (d && d->changed) {
            msg(a, tr("Another change of %s waits already: apply or discard it first"), s->path);
            return;
        }
        d = srv_draft_open(&a->drafts, s->path, s->text[0] ? s->text[0] : "", s->len[0], s->text[0] != NULL);
        ok = d && srv_draft_set(d, s->text[1], s->len[1]);
    } else if (d && d->changed && d->nnow == s->len[1] && !memcmp(d->now, s->text[1], s->len[1])) {
        srv_draft_discard(d);
        ok = true;
    } else {
        msg(a, tr("The change of %s is not the same any more"), s->path);
    }
    if (ok) {
        a->nhist[side]--;
        step_push(a, !side, s);
        msg(a, "%s: %.270s", side ? tr("Done again") : tr("Undone"), s->what);
    }
    changes_refresh(a);
}

/* Ctrl+Z (side 0) / Ctrl+Shift+Z (side 1): what touches the machine needs the administrator and asks first. */
static void ask_history(struct app *a, int side)
{
    if (a->action_busy)
        return;
    if (!a->nhist[side]) {
        msg(a, "%s", side ? tr("There is nothing to do again") : tr("There is nothing to undo"));
        return;
    }
    if (a->hist[side][a->nhist[side] - 1]->kind == ST_DISCARD) {
        step_discard(a, side);
        return;
    }
    if (a->sess.state != SS_ON) {
        open_login(a, PEND_HIST, side, NULL);
        return;
    }
    a->confirm = C_HIST;
    a->hist_side = side;
    a->card_hover = a->card_down = -1;
    a->sfocus = a->pfocus = false;
}

static void run_history(struct app *a)
{
    int side = a->hist_side;
    if (!a->nhist[side] || a->action_busy)
        return;
    struct step *s = a->hist[side][a->nhist[side] - 1];
    a->op.s = s;
    a->op.side = side;
    a->op.draft = -1;
    if (s->kind == ST_FILE) {
        op_write(a);
        return;
    }
    if (s->kind == ST_ACCT) {
        if (!srvsess_send(&a->sess, strncmp(s->cmd[side], "ufw ", 4) ? T_ACCT : T_UFW, NULL, 0, "%s", s->cmd[side])) {
            a->op.s = NULL;
            still_busy(a);
            return;
        }
        snprintf(a->acct_what, sizeof(a->acct_what), "%.199s", s->what);
        a->action_busy = true;
        msg(a, "%s: %.270s ...", side ? tr("Doing again") : tr("Undoing"), s->what);
        return;
    }
    char list[300] = "";
    for (int i = 0; i < s->nunit; i++)
        snprintf(list + strlen(list), sizeof(list) - strlen(list), " %s %c%c", s->unit[i].name, s->unit[i].boot[side], s->unit[i].run[side]);
    if (!srvsess_send(&a->sess, T_UNIT, NULL, 0, "state%s", list)) {     /* (side 0 = how it was before, 1 = how the step left it) */
        a->op.s = NULL;
        still_busy(a);
        return;
    }
    a->action_busy = true;
    msg(a, "%s: %.270s ...", side ? tr("Doing again") : tr("Undoing"), s->what);
}

/* "Previous version": the newest backup and what is there now are fetched, then it is a change like any other. */
static void restore_write(struct app *a)
{
    struct step *s = a->op.s;
    if (s->text[0] && s->len[0] == s->len[1] && !memcmp(s->text[0], s->text[1], s->len[1])) {
        op_end(a, false, tr("The file is the same as its previous version already"));
        return;
    }
    op_write(a);
}

static void restore_previous(struct app *a, const char *text, size_t n)
{
    struct step *s = a->op.s;
    if (!step_text(s, 1, text, n)) {
        op_end(a, false, tr("No memory"));
        return;
    }
    if (!exists(s->path)) {
        restore_write(a);
        return;
    }
    size_t now_n = 0;
    char *now = file_text(s->path, &now_n);
    if (now) {
        bool ok = step_text(s, 0, now, now_n);
        free(now);
        if (ok)
            restore_write(a);
        else
            op_end(a, false, tr("No memory"));
    } else if (!srvsess_send(&a->sess, T_CUR, NULL, 0, "read %s", s->path)) {
        op_end(a, false, tr("The helper is still busy with the last request"));
    }
}

/* systemctl enable / disable --now, by the helper. Turning a socket activated service off takes both halves, else the one left would bring it back. */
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
    char units[210];
    snprintf(units, sizeof(units), "%.99s%s%.99s", e->units[j], k >= 0 ? " " : "", k >= 0 ? e->units[k] : "");
    struct step *s = step_new(ST_SWITCH, NULL);
    if (!s || !srvsess_send(&a->sess, T_UNIT, NULL, 0, "unit %s %s", on ? "enable" : "disable", units)) {
        step_free(s);
        still_busy(a);
        return;
    }
    snprintf(s->what, sizeof(s->what), on ? tr("Turned on %s") : tr("Turned off %s"), units);
    for (int i = 0; i < 2; i++) {                                       /* how they are now, for Ctrl+Z */
        int m = i ? k : j;
        if (m < 0)
            continue;
        const struct unit *u = find_unit(a, e->units[m]);
        int q = s->nunit++;
        snprintf(s->unit[q].name, sizeof(s->unit[q].name), "%.99s", e->units[m]);
        s->unit[q].boot[0] = u && !strcmp(u->file, "enabled") ? '1' : u && !strcmp(u->file, "disabled") ? '0' : '-';
        s->unit[q].run[0] = unit_on(u) ? '1' : '0';
        s->unit[q].boot[1] = s->unit[q].boot[0] == '-' ? '-' : on ? '1' : '0';
        s->unit[q].run[1] = on ? '1' : '0';
    }
    a->op.s = s;
    a->op.side = -1;
    a->op.draft = -1;
    a->action_busy = true;
    msg(a, on ? tr("Turning on %s ...") : tr("Turning off %s ..."), units);
}

/* A press on a switch: it needs the administrator; then on at once, off only after the question. */
static void press_switch(struct app *a, int j)
{
    const struct entry *e = cur_entry(a);
    if (!e || j < 0 || j >= e->nunits || a->action_busy)
        return;
    if (a->sess.state != SS_ON) {
        open_login(a, PEND_SWITCH, j, e->units[j]);
        return;
    }
    if (switch_on(a, e, j)) {
        a->confirm = C_OFF;
        a->confirm_unit = j;
        a->card_hover = a->card_down = -1;
    } else {
        switch_unit(a, j, true);
    }
}

static void edit_draft(struct app *a, const struct srv_draft *d)
{
    open_program(a, "mellagui-edit", d->copy);
    msg(a, tr("Editing a copy of %s: save it, then look under Changes"), d->path);
}

/* The draft of a settings file holding `text`, opened in the editor. */
static void edit_text(struct app *a, const char *path, const char *text, size_t n)
{
    if (memchr(text, 0, n)) {
        msg(a, tr("%s is not a text file"), path);
        return;
    }
    struct srv_draft *d = srv_draft_open(&a->drafts, path, text, n, true);
    changes_refresh(a);
    if (!d) {
        msg(a, "%s", tr("No copy could be made (too many changes wait, or the temporary folder cannot be written)"));
        return;
    }
    edit_draft(a, d);
}

/* Reads a file whole, NULL when it cannot be read or is too big. */
static char *file_text(const char *path, size_t *n)
{
    char real[PATH_MAX];
    sys_path(path, real, sizeof(real));
    int fd = open(real, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return NULL;
    char *t = malloc((size_t)SRV_MAX_FILE + 2);
    size_t len = 0;
    ssize_t k = 0;
    while (t && len <= SRV_MAX_FILE && ((k = read(fd, t + len, SRV_MAX_FILE + 1 - len)) > 0 || (k < 0 && errno == EINTR)))
        len += k > 0 ? (size_t)k : 0;
    close(fd);
    if (!t || k < 0 || len > SRV_MAX_FILE) {
        free(t);
        return NULL;
    }
    t[len] = 0;
    *n = len;
    return t;
}

static void edit_file(struct app *a, const char *path)
{
    struct srv_draft *d = srv_draft_find(&a->drafts, path);
    if (d && d->changed) {
        edit_draft(a, d);
        return;
    }
    size_t n = 0;
    char *t = file_text(path, &n);
    if (t) {
        edit_text(a, path, t, n);
        free(t);
        return;
    }
    if (a->sess.state != SS_ON) {                                       /* only root reads it */
        open_login(a, PEND_FILE, 0, path);
        return;
    }
    if (!srvsess_send(&a->sess, T_READ, NULL, 0, "read %s", path)) {
        still_busy(a);
        return;
    }
    snprintf(a->asked, sizeof(a->asked), "%.255s", path);
}

/* A press on a row of "Settings files": a folder opens in the file manager, a file is edited as a copy. */
static void press_file(struct app *a, int i)
{
    if (i < 0 || i >= a->ncf)
        return;
    const struct cfile *c = &a->cf[i];
    char real[PATH_MAX];
    sys_path(c->path, real, sizeof(real));
    if (c->dir) {
        open_program(a, "mellagui-files", real);
        msg(a, tr("Opened %s"), c->path);
    } else if (srv_path_ok(c->path)) {
        edit_file(a, c->path);
    } else {
        open_program(a, "mellagui-edit", real);
        msg(a, tr("Opened %s"), c->path);
    }
}

static void apply_draft(struct app *a, int i)
{
    if (i < 0 || i >= SRV_MAX_DRAFTS || !a->drafts.d[i].used || !a->drafts.d[i].changed || a->action_busy)
        return;
    const struct srv_draft *d = &a->drafts.d[i];
    if (a->sess.state != SS_ON) {
        open_login(a, PEND_APPLY, i, d->path);
        return;
    }
    struct step *s = step_new(ST_FILE, d->path);
    bool there = strcmp(d->base, "-") != 0;
    if (!s || d->nnow > SRV_MAX_FILE || (there && !step_text(s, 0, d->orig, d->norig)) || !step_text(s, 1, d->now, d->nnow)) {
        step_free(s);
        msg(a, "%s", tr("No memory"));
        return;
    }
    snprintf(s->what, sizeof(s->what), tr("Changed %s"), d->path);
    a->op.s = s;
    a->op.side = -1;
    a->op.draft = i;
    op_write(a);
}

static void ask_restore(struct app *a, const char *path)
{
    if (a->sess.state != SS_ON) {
        open_login(a, PEND_RESTORE, 0, path);
        return;
    }
    snprintf(a->asked, sizeof(a->asked), "%.255s", path);
    a->confirm = C_RESTORE;
    a->card_hover = a->card_down = -1;
}

/* What the form shows is what sshd says. */
static void ssh_load(struct app *a)
{
    srv_ports_text(a->ssh.ports, LM_MIN(a->ssh.nports, SRV_SSH_PORTS), a->f_port, sizeof(a->f_port));
    a->f_pw = a->ssh.password;
    a->f_root = a->ssh.root;
}

/* The ports of the field and of sshd are the same set (the order does not matter). A field that is no list of ports differs. */
static bool ssh_ports_differ(const struct app *a)
{
    int mine[SRV_SSH_PORTS], n = srv_ports_parse(a->f_port, mine, SRV_SSH_PORTS), have = LM_MIN(a->ssh.nports, SRV_SSH_PORTS);
    if (n != have)
        return true;
    for (int i = 0; i < n; i++) {
        bool found = false;
        for (int j = 0; j < have; j++)
            found |= mine[i] == a->ssh.ports[j];
        if (!found)
            return true;
    }
    return false;
}

static bool ssh_differs(const struct app *a)
{
    return ssh_ports_differ(a) || a->f_pw != a->ssh.password || a->f_root != a->ssh.root;
}

/* The form's settings put into the drop-in file's draft; then the Changes page shows the difference. */
static void ssh_save(struct app *a)
{
    if (!a->ssh_valid || !ssh_differs(a))
        return;
    int ports[SRV_SSH_PORTS], nports = srv_ports_parse(a->f_port, ports, SRV_SSH_PORTS);
    if (nports < 1) {
        msg(a, "%s", tr("Ports are numbers from 1 to 65535, like 22 or 22, 2222"));
        return;
    }
    bool there = exists(SRV_DROPIN_SSH);
    size_t n = 0;
    char *old = there ? file_text(SRV_DROPIN_SSH, &n) : NULL;
    if (there && !old) {
        msg(a, tr("%s cannot be read"), SRV_DROPIN_SSH);
        return;
    }
    /* What the drop-in carries are the ports that no other file gives: the ones sshd has now, less the drop-in's own, are fixed (a Port line of sshd_config
     * itself cannot be taken out from here, and a second line for the same port would only bind twice). */
    int mine[SRV_SSH_PORTS], nmine = old ? LM_MIN(srv_ssh_ports_in(old, mine, SRV_SSH_PORTS), SRV_SSH_PORTS) : 0, carry[SRV_SSH_PORTS], ncarry = 0;
    for (int i = 0; i < nports; i++) {
        bool fixed = false;
        for (int j = 0; j < a->ssh.nports && j < SRV_SSH_PORTS; j++) {
            bool own = false;
            for (int k = 0; k < nmine; k++)
                own |= mine[k] == a->ssh.ports[j];
            fixed |= a->ssh.ports[j] == ports[i] && !own;
        }
        if (!fixed)
            carry[ncarry++] = ports[i];
    }
    struct srv_draft *d = srv_draft_open(&a->drafts, SRV_DROPIN_SSH, old ? old : "", n, there);
    free(old);
    if (d) {
        size_t len = 0;
        char *t = srv_ssh_dropin(d->now, d->nnow, carry, ssh_ports_differ(a) ? (ncarry ? ncarry : -1) : 0, a->f_pw != a->ssh.password ? a->f_pw : -1,
                                 a->f_root != a->ssh.root ? a->f_root : -1, &len);
        if (!t || !srv_draft_set(d, t, len))
            d = NULL;
        free(t);
    }
    changes_refresh(a);
    if (!d) {
        msg(a, "%s", tr("No copy could be made"));
        return;
    }
    go_page(a, P_CHANGES, 0);
}

static void web_ask(struct app *a, bool mod, const char *name, bool on);

/* ---- /etc/fstab: what mounts at start-up ---- */

#define FSTAB "/etc/fstab"

/* What the page works on: the draft's text when it holds a change, else what the file held when it was read. */
static const char *fstab_text(const struct app *a, size_t *n)
{
    const struct srv_draft *d = srv_draft_find((struct srv_drafts *)&a->drafts, FSTAB);
    if (d && d->used && d->changed) {
        *n = d->nnow;
        return d->now ? d->now : "";
    }
    *n = a->fstab_file ? a->fstab_n : 0;
    return a->fstab_file ? a->fstab_file : "";
}

static void fstab_parse(struct app *a)
{
    size_t n;
    const char *t = fstab_text(a, &n);
    a->nfl = srv_fstab_parse(t, n, a->fl, SRV_FSTAB_MAX);
}

static void fstab_scan(struct app *a)
{
    free(a->fstab_file);
    a->fstab_file = NULL;
    a->fstab_n = 0;
    a->fstab_there = exists(FSTAB);
    if (a->fstab_there)
        a->fstab_file = file_text(FSTAB, &a->fstab_n);
    a->fstab_scanned = true;
    fstab_parse(a);
}

/* The line of fstab that mounts this device (the draft's, when there is one), or -1. */
static int fstab_line_for(const struct app *a, const struct srv_blk *b)
{
    for (int i = 0; i < a->nfl; i++)
        if (srv_fstab_matches(&a->fl[i], b))
            return i;
    return -1;
}

/* Can this block device be mounted by this program (it holds a file system of a kind it knows)? */
static bool blk_mountable(const struct srv_blk *b)
{
    return (!strcmp(b->type, "part") || !strcmp(b->type, "disk")) && srv_mount_type_ok(b->fstype) && srv_disk_name_ok(b->name);
}

/* A partition that may be given a new file system here: not mounted, and not something that holds a volume (LVM, RAID, encryption, swap, ZFS) */
static bool blk_formattable(const struct srv_blk *b)
{
    static const char *const KEEP[] = { "LVM2_member", "linux_raid_member", "crypto_LUKS", "swap", "zfs_member", N_("BitLocker"), NULL };
    if (strcmp(b->type, "part") || b->nmount || !srv_disk_name_ok(b->name))
        return false;
    for (int i = 0; KEEP[i]; i++)
        if (!strcmp(b->fstype, KEEP[i]))
            return false;
    return true;
}

/* A whole disk that nothing is mounted on (the disk, its partitions, what lies on those) and that holds no file system of its own: its table may be
 * changed. has_parts: it has partitions; free_b: what is not in any partition (the table's own room taken off). */
static bool blk_table_free(const struct app *a, int i, bool *has_parts, unsigned long long *free_b)
{
    const struct srv_blk *d = &a->blk[i];
    if (strcmp(d->type, "disk") || d->depth != 0 || !srv_disk_name_ok(d->name) || d->nmount || d->fstype[0] || d->ro)
        return false;
    unsigned long long used = 0;
    bool parts = false;
    for (int j = i + 1; j < a->nblk && a->blk[j].depth > 0; j++) {
        if (a->blk[j].nmount)
            return false;
        if (a->blk[j].depth == 1) {
            parts = true;
            used += a->blk[j].size;
        }
    }
    if (has_parts)
        *has_parts = parts;
    if (free_b)
        *free_b = d->size > used + (2u << 20) ? d->size - used - (2u << 20) : 0;
    return true;
}

/* A partition that may be taken out of its table: one that may be formatted (so not mounted, not swap or a volume) on a disk with nothing mounted. */
static bool blk_deletable(const struct app *a, int j)
{
    if (j < 0 || j >= a->nblk || !blk_formattable(&a->blk[j]))
        return false;
    int i = j;
    while (i > 0 && a->blk[i].depth > 0)
        i--;
    return blk_table_free(a, i, NULL, NULL);
}

/* Does it hold the system (so that it is neither let go nor taken out of fstab here)? */
static bool blk_system(const struct srv_blk *b)
{
    return b->nmount > 1 || (b->nmount == 1 && srv_mount_protected(b->mount));
}

static bool fstab_put(struct app *a, char *text, size_t n)
{
    if (!text)
        return false;
    struct srv_draft *d = srv_draft_open(&a->drafts, FSTAB, a->fstab_file ? a->fstab_file : "", a->fstab_file ? a->fstab_n : 0, a->fstab_there);
    bool ok = d && srv_draft_set(d, text, n);
    free(text);
    changes_refresh(a);
    fstab_parse(a);
    a->win.redraw = true;
    return ok;
}

/* "At startup" of a partition: the line is added to fstab (nofail, so a disk that is away does not stop the boot) or taken out. A change to look at under Changes. */
static void disk_boot(struct app *a, const struct srv_blk *b)
{
    if (!blk_mountable(b) || blk_system(b)) {
        msg(a, "%s", tr("This one holds the system or cannot be mounted here: it is left alone"));
        return;
    }
    size_t n, len = 0;
    const char *t = fstab_text(a, &n);
    int li = fstab_line_for(a, b);
    char *o = NULL;
    if (li >= 0) {
        if (srv_mount_protected(a->fl[li].dir)) {
            msg(a, "%s", tr("That line mounts something of the system: edit /etc/fstab by hand"));
            return;
        }
        o = srv_fstab_remove(t, n, a->fl[li].lineno, &len);
    } else {
        char dir[160];
        srv_mount_dir_for(b, dir, sizeof(dir));
        o = srv_fstab_add(t, n, b, dir, &len);
        if (!o) {
            msg(a, "%s", tr("This disk has no UUID or a file system this program does not put into fstab"));
            return;
        }
    }
    if (fstab_put(a, o, len)) {
        go_page(a, P_CHANGES, 0);
        msg(a, li >= 0 ? tr("%s will not be mounted at start-up: look at the change, then apply it") : tr("%s will be mounted at start-up: look at the change, then apply it"), b->name);
    }
}

/* Mount or let go of a partition: a step that Ctrl+Z takes back. */
static void disk_mount(struct app *a, const struct srv_blk *b, bool on)
{
    if (a->sess.state != SS_ON) {
        open_login(a, PEND_DISK, on ? 1 : 2, b->name);
        return;
    }
    char dir[160], cmd[240], undo[240], what[200], wu[160], wd[160];
    if (on) {
        int li = fstab_line_for(a, b);
        if (li >= 0 && srv_mount_dir_ok(a->fl[li].dir))
            snprintf(dir, sizeof(dir), "%s", a->fl[li].dir);
        else
            srv_mount_dir_for(b, dir, sizeof(dir));
        snprintf(cmd, sizeof(cmd), "disk mount %s %.100s", b->name, dir);
        snprintf(undo, sizeof(undo), "disk umount %s", b->name);
        snprintf(what, sizeof(what), tr("Mounted %s at %.100s"), b->name, dir);
        snprintf(wu, sizeof(wu), tr("%s is let go again."), b->name);
        snprintf(wd, sizeof(wd), tr("%s is mounted at %.100s again."), b->name, dir);
    } else {
        if (blk_system(b) || !b->nmount) {
            msg(a, "%s", tr("This one holds the system or is not mounted: it is left alone"));
            return;
        }
        snprintf(cmd, sizeof(cmd), "disk umount %s", b->name);
        snprintf(undo, sizeof(undo), "disk mount %s %.150s", b->name, b->mount);
        snprintf(what, sizeof(what), tr("Let go of %s (it was at %.100s)"), b->name, b->mount);
        snprintf(wu, sizeof(wu), tr("%s is mounted at %.100s again."), b->name, b->mount);
        snprintf(wd, sizeof(wd), tr("%s is let go again."), b->name);
    }
    helper_step(a, T_ACCT, cmd, undo, what, wu, wd, NULL, 0);
}

/* A short self test of one disk (it runs inside the disk and the disk stays usable): not a step to take back, the log says what came of it. */
static void disk_selftest(struct app *a, const char *name)
{
    if (a->sess.state != SS_ON) {
        open_login(a, PEND_DISK, 3, name);
        return;
    }
    if (!srv_disk_name_ok(name))
        return;
    char cmd[80], what[160];
    snprintf(cmd, sizeof(cmd), "disk selftest %s", name);
    snprintf(what, sizeof(what), "A short self test of %s is started: press Health in a few minutes to read how it went", name);
    helper_step(a, T_ACCT, cmd, NULL, what, "", "", NULL, 0);
}

/* The health of one disk (smartctl, through the helper: the administrator). */
static void disk_health(struct app *a, const char *name)
{
    if (a->sess.state != SS_ON) {
        open_login(a, PEND_DISK, 0, name);
        return;
    }
    if (!srv_disk_name_ok(name) || a->smart_for[0])
        return;
    if (srvsess_send(&a->sess, T_DISK, NULL, 0, "disk smart %s", name)) {
        snprintf(a->smart_for, sizeof(a->smart_for), "%s", name);
        a->win.redraw = true;
    } else {
        msg(a, "%s", tr("The helper is busy: try again in a moment"));
    }
}

static void ctr_act(struct app *a, const char *engine, const char *name, int verb);
static void timer_act(struct app *a, const char *unit, int verb);
static void mail_flush(struct app *a);
static void webop_none(struct app *a);
static void backup_run(struct app *a, int i);
static void backup_del(struct app *a, const char *name);
static bool has_unit(const struct entry *e, const char *unit);

static void run_pending(struct app *a)
{
    enum pend_kind what = a->pend.what;
    a->pend.what = PEND_NONE;
    const struct entry *e = cur_entry(a);
    if (what == PEND_SWITCH && a->page == P_SERVICE && e && a->pend.j < e->nunits && !strcmp(e->units[a->pend.j], a->pend.path))
        press_switch(a, a->pend.j);
    else if (what == PEND_FILE)
        edit_file(a, a->pend.path);
    else if (what == PEND_APPLY)
        apply_draft(a, a->pend.j);
    else if (what == PEND_RESTORE)
        ask_restore(a, a->pend.path);
    else if (what == PEND_HIST)
        ask_history(a, a->pend.j);
    else if (what == PEND_FW) {
        int j = a->pend.j;
        if (j < 2)
            fw_turn(a, j);
        else
            fw_default(a, (j - 10) / 3, (j - 10) % 3);
    } else if (what == PEND_ACCT)
        acct_act(a, (enum acct_act)(a->pend.j / 2), a->pend.path, a->pend.j % 2);
    else if (what == PEND_WEB)
        web_ask(a, a->pend.j >= 2, a->pend.path, a->pend.j % 2);
    else if (what == PEND_REBOOT)
        reboot_ask(a);
    else if (what == PEND_MAIL)
        mail_flush(a);
    else if (what == PEND_BACKUP) {
        if (a->pend.j == 1) {
            backup_del(a, a->pend.path);
        } else {
            for (int i = 0; i < a->nbk; i++)
                if (!strcmp(a->bk[i].name, a->pend.path))
                    backup_run(a, i);
        }
    }
    else if (what == PEND_TIMER)
        timer_act(a, a->pend.path, a->pend.j);
    else if (what == PEND_CTR) {
        char eng[16], nm[100];
        if (sscanf(a->pend.path, "%15s %99s", eng, nm) == 2)
            ctr_act(a, eng, nm, a->pend.j);
    } else if (what == PEND_DISK && a->pend.j == 3) {
        disk_selftest(a, a->pend.path);
    } else if (what == PEND_DISK && a->pend.j == 0)
        disk_health(a, a->pend.path);
    else if (what == PEND_DISK) {
        for (int i = 0; i < a->nblk; i++)
            if (!strcmp(a->blk[i].name, a->pend.path))
                disk_mount(a, &a->blk[i], a->pend.j == 1);
    }
    else if (what == PEND_APT) {
        if (a->pend.j == 1 || a->pend.j == 2)
            apt_ask(a, a->pend.j);
        else
            apt_send(a, a->pend.j);
    }
}

static void open_guard(struct app *a, const char *path, const char *seconds)
{
    a->confirm = C_GUARD;
    a->card_hover = a->card_down = -1;
    a->guard_until = lm_mono_ms() + LM_CLAMP(atoi(seconds), 1, 3600) * 1000LL;
    snprintf(a->guard_path, sizeof(a->guard_path), "%.255s", path);
    a->msg[0] = 0;
}

/* The helper answered. */
static void reply_arrived(struct app *a, int tag, const char *word, const char *text, size_t len)
{
    bool ok = !strcmp(word, "ok"), guard = !strcmp(word, "guard");
    char why[240];
    first_line(text, why, sizeof(why));
    switch (tag) {
    case T_UNIT:
        if (!a->op.s)
            break;
        if (ok) {
            char done[320];
            snprintf(done, sizeof(done), tr("%.300s: done"), a->op.s->what);
            op_end(a, true, done);
        } else {
            char no[600];
            snprintf(no, sizeof(no), "%.300s: %s", a->op.s->what, why[0] ? why : tr("refused"));
            op_end(a, false, no);
        }
        break;
    case T_UFWS:
        if (ok) {
            srv_ufw_parse(text, &a->fw);
            a->fw_state = 2;
        } else {
            a->fw_state = 3;
            snprintf(a->fw_err, sizeof(a->fw_err), "ufw: %.190s", why);
        }
        break;
    case T_APT:
        apt_reply(a, ok, why);
        break;
    case T_POWER:
        msg(a, "%.250s", ok ? tr("The machine is restarting ...") : why);
        break;
    case T_UFW:
        if (guard) {
            open_guard(a, tr("the firewall"), text);
        } else if (a->op.s) {
            op_end(a, ok, ok ? a->acct_what : why);
        } else {
            a->action_busy = false;
            msg(a, "%.290s", ok ? a->acct_what : why);
        }
        break;
    case T_NETR:
        if (ok) {
            net_loaded(a, text, len);
        } else {
            a->net_state = 3;
            snprintf(a->net_err, sizeof(a->net_err), "%.190s", why);
        }
        break;
    case T_DISK: {
        int k = -1;
        for (int i = 0; i < a->nsmart; i++)
            if (!strcmp(a->smart[i].dev, a->smart_for))
                k = i;
        if (k < 0 && a->nsmart < 8)
            k = a->nsmart++;
        if (k < 0)
            k = 0;
        snprintf(a->smart[k].dev, sizeof(a->smart[k].dev), "%s", a->smart_for);
        a->smart[k].err[0] = 0;
        if (!ok)
            snprintf(a->smart[k].err, sizeof(a->smart[k].err), "%.190s", why[0] ? why : tr("No answer"));
        else if (!srv_smart_parse(text, &a->smart[k].s))
            snprintf(a->smart[k].err, sizeof(a->smart[k].err), "%s", tr("The disk does not report its health (a virtual disk, or a USB box that hides it)"));
        a->smart_for[0] = 0;
        a->win.redraw = true;
        break;
    }
    case T_MAILQ:
        a->nmq = 0;
        if (ok) {
            a->nmq = srv_mail_parse(text, a->mq, SRV_MAIL_MAX);
            a->mq_state = 2;
            a->mq_err[0] = 0;
        } else {
            a->mq_state = 3;
            snprintf(a->mq_err, sizeof(a->mq_err), "%.250s", why[0] ? why : tr("Nothing answered"));
        }
        a->win.redraw = true;
        break;
    case T_CTRL:
        a->ctr_log_wait = false;
        free(a->ctr_log);
        a->ctr_log = NULL;
        a->ctr_log_err[0] = 0;
        if (ok)
            a->ctr_log = strndup(text, len < 12000 ? len : 12000);
        else
            snprintf(a->ctr_log_err, sizeof(a->ctr_log_err), "%.190s", why[0] ? why : tr("It did not answer"));
        a->win.redraw = true;
        break;
    case T_CTR:
        a->nctr = a->ndimg = a->ndvol = 0;
        a->dimg_err[0] = 0;
        if (ok) {
            srv_ctr_parse_images(text, a->dimg, SRV_DIMG_MAX, &a->ndimg, a->dvol, SRV_DVOL_MAX, &a->ndvol, a->dimg_err, sizeof(a->dimg_err));
            a->nctr = srv_ctr_parse(text, a->ctr, SRV_CTR_MAX, a->ctr_err, sizeof(a->ctr_err));
            a->ctr_state = 2;
        } else {
            a->ctr_state = 3;
            snprintf(a->ctr_err, sizeof(a->ctr_err), "%.250s", why[0] ? why : tr("Nothing answered"));
        }
        a->win.redraw = true;
        break;
    case T_UCRON:
        a->nucron = 0;
        a->uc_err[0] = 0;
        if (ok) {
            a->nucron = srv_cron_parse_spool(text, a->ucron, SRV_UCRON_MAX);
            a->uc_state = 2;
        } else {
            a->uc_state = 3;
            snprintf(a->uc_err, sizeof(a->uc_err), "%.190s", why[0] ? why : tr("Nothing answered"));
        }
        a->win.redraw = true;
        break;
    case T_SMBU:
        if (a->smbu_state == 1) {                                       /* the list */
            a->nsmbu = 0;
            if (ok) {
                for (const char *l = text; *l && a->nsmbu < SMBU_MAX;) {
                    size_t n = strcspn(l, "\n");
                    if (n > 0 && n < sizeof(a->smbu[0]))
                        snprintf(a->smbu[a->nsmbu++], sizeof(a->smbu[0]), "%.*s", (int)n, l);
                    l += n + (l[n] ? 1 : 0);
                }
                a->smbu_state = 2;
                a->smbu_err[0] = 0;
            } else {
                a->smbu_state = 3;
                snprintf(a->smbu_err, sizeof(a->smbu_err), "%.190s", why[0] ? why : tr("pdbedit did not answer"));
            }
        } else {                                                        /* a change: said, and the list is read again */
            a->action_busy = false;
            msg(a, "%.290s", ok ? a->acct_what : why[0] ? why : tr("It did not happen"));
            a->smbu_state = 0;
        }
        a->win.redraw = true;
        break;
    case T_ACCT:
        a->web_scanned = false;
        a->blk_state = 0;                                               /* (a mount moved: the drives are read again) */
        a->ctr_state = 0;                                               /* (a container moved: they are read again) */
        a->uc_state = 0;                                                /* (and a crontab) */
        a->tm_state = 0;                                                /* (a timer moved: so are the timers) */
        a->mq_state = 0;                                                /* (a letter moved: so is the queue) */
        if (a->op.s) {
            op_end(a, ok, ok ? a->acct_what : why);
        } else {
            a->action_busy = false;
            a->web_scanned = false;
            if (ok)
                msg(a, "%s", a->acct_what);
            else
                msg(a, "%.290s", why[0] ? why : tr("It did not happen"));
            read_accounts(a);
        }
        break;
    case T_READ:
        if (ok)
            edit_text(a, a->asked, text, len);
        else
            msg(a, "%s", why);
        break;
    case T_WRITE:
        if (!a->op.s)
            break;
        if (guard) {
            open_guard(a, a->op.s->path, text);
            break;
        }
        a->fstab_scanned = false;                                       /* (it may have been fstab) */
        a->cron_scanned = false;                                        /* (or a cron file) */
        if (!ok && a->op.side < 0 && a->op.draft >= 0 && a->drafts.d[a->op.draft].used)
            snprintf(a->drafts.d[a->op.draft].err, sizeof(a->drafts.d[0].err), "%.1999s", text);
        op_end(a, ok, why);
        break;
    case T_PREV:
        if (!a->op.s)
            break;
        if (ok)
            restore_previous(a, text, len);
        else
            op_end(a, false, why);
        break;
    case T_CUR:
        if (!a->op.s)
            break;
        if (ok && step_text(a->op.s, 0, text, len))
            restore_write(a);
        else
            op_end(a, false, why);
        break;
    case T_SSHD:
        if (ok && srv_ssh_parse(text, &a->ssh)) {
            a->ssh_valid = true;
            ssh_load(a);
        } else {
            snprintf(a->ssh_err, sizeof(a->ssh_err), "sshd -T: %.180s", ok ? tr("an answer that cannot be read") : why);
        }
        break;
    case T_CONFIRM:
    case T_REVERT:
        if (a->confirm == C_GUARD)
            a->confirm = C_NONE;
        if (!ok) {
            msg(a, "%s", why);
        } else if (tag == T_CONFIRM) {
            char kept[320];
            snprintf(kept, sizeof(kept), tr("%s is kept"), a->guard_path);
            op_end(a, true, kept);
            if (!strcmp(a->guard_path, "the firewall"))
                ssh_forget(a);
        } else {
            char back[320];
            snprintf(back, sizeof(back), tr("%s is as it was before"), a->guard_path);
            op_end(a, false, back);
            msg(a, "%s", back);
        }
        break;
    }
}

static void sess_event(void *user, enum srv_event ev, int tag, const char *word, const char *text, size_t len)
{
    struct app *a = user;
    switch (ev) {
    case SE_LOGIN:
        if (a->confirm == C_LOGIN)
            a->confirm = C_NONE;
        ssh_forget(a);
        msg(a, "%s", tr("Logged in as administrator"));
        run_pending(a);
        break;
    case SE_LOGIN_FAILED:
        snprintf(a->login_why, sizeof(a->login_why), "%.299s", text);
        break;
    case SE_REPLY:
        reply_arrived(a, tag, word, text, len);
        break;
    case SE_REVERTED: {
        if (a->confirm == C_GUARD)
            a->confirm = C_NONE;
        char why[240];
        first_line(text, why, sizeof(why));
        op_end(a, false, why);
        msg(a, "%s", why);
        ssh_forget(a);
        queue_refresh(a);
        break;
    }
    case SE_CLOSED: {
        bool guard = a->confirm == C_GUARD;
        if (guard)
            a->confirm = C_NONE;
        op_end(a, false, NULL);
        ssh_forget(a);
        msg(a, tr("The administrator session ended%s"), guard ? tr(": the old file comes back") : "");
        break;
    }
    }
    a->win.redraw = true;
}

static void press_login(struct app *a)
{
    if (a->sess.state == SS_ON) {
        srvsess_logout(&a->sess);
        op_end(a, false, NULL);
        ssh_forget(a);
        msg(a, "%s", tr("Logged out"));
    } else {
        open_login(a, PEND_NONE, 0, NULL);
    }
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
/* The hits of the pieces carry `base` + their number. */
static int segmented_arg(struct app *a, int x, int y, const char *const *labels, int n, int sel, enum hit_kind kind, int base, bool content)
{
    struct wlwin *w = &a->win;
    int tw[8], total = 0;
    for (int i = 0; i < n && i < 8; i++) {
        tw[i] = text_w(tr(labels[i])) + 26;
        total += tw[i];
    }
    wlwin_round_fill(w, x, y, total + 4, 28, 14, lm_theme.field);
    int cx = x + 2;
    for (int i = 0; i < n && i < 8; i++) {
        bool on = i == sel, h = hot(a, kind, base + i);
        if (on || h)
            wlwin_round_fill(w, cx, y + 2, tw[i], 24, 12, on ? lm_theme.accent : lm_mix_rgb(lm_theme.field, COL_SEL, 0.6));
        wlwin_text(w, cx + 13, y + 6, tr(labels[i]), 1, on ? lm_theme.on_colour : COL_TEXT, 0);
        add_hit(a, cx, y + 2, tw[i], 24, kind, base + i, content);
        cx += tw[i];
    }
    return total + 4;
}

static int segmented(struct app *a, int x, int y, const char *const *labels, int n, int sel, enum hit_kind kind, bool content)
{
    return segmented_arg(a, x, y, labels, n, sel, kind, 0, content);
}

/* A plain pill button. */
static int pill_colour(struct app *a, int x, int y, const char *label, uint32_t col, uint32_t lit, enum hit_kind kind, int arg, bool content)
{
    struct wlwin *w = &a->win;
    int bw = text_w(label) + 28;
    wlwin_drop(w, x, y, bw, 26, 13, hot(a, kind, arg) ? lit : col);
    wlwin_text(w, x + 14, y + 4, label, 1, lm_theme.on_colour, 0);
    add_hit(a, x, y, bw, 26, kind, arg, content);
    return bw;
}

static int pill(struct app *a, int x, int y, const char *label, enum hit_kind kind, int arg, bool content)
{
    return pill_colour(a, x, y, label, lm_theme.btn_blue, lm_theme.btn_blue_lit, kind, arg, content);
}

static int paint_drives(struct app *a, int x, int y, int cw);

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
        } else if (s->page == P_CHANGES) {
            icon_tile(w, ix, iy, 20, lm_theme.icon_editor, "+-");
            int n = srv_drafts_changed(&a->drafts);
            if (n) {
                char t[8];
                snprintf(t, sizeof(t), "%d", n);
                int nw = LM_MAX(text_w(t) + 10, 20);
                wlwin_round_fill(w, right - 18 - nw, y + 5, nw, 18, 9, lm_theme.warn);
                wlwin_text(w, right - 18 - nw + (nw - text_w(t)) / 2, y + 6, t, 1, lm_theme.on_colour, 0);
            }
        } else if (s->page == P_HISTORY) {
            icon_tile(w, ix, iy, 20, lm_theme.icon_timer, tr("Und"));
        } else if (s->page == P_LOGS) {
            icon_tile(w, ix, iy, 20, lm_theme.icon_note, tr("Log"));
        } else if (s->page == P_STATS) {
            icon_tile(w, ix, iy, 20, lm_theme.icon_monitor, "%");
        } else if (s->page == P_USERS) {
            icon_tile(w, ix, iy, 20, lm_theme.icon_files, "U");
        } else if (s->page == P_GROUPS) {
            icon_tile(w, ix, iy, 20, lm_theme.icon_overview, "G");
        } else {
            icon_tile(w, ix, iy, 20, lm_theme.icon_generic, tr("All"));
        }
        wlwin_text(w, 44, y + 6, s->label, 1, here ? COL_BRIGHT : COL_TEXT, right - 44 - 34);
        int top = LM_MAX(y, 0), bot = LM_MIN(y + h, bh);
        if (bot > top)
            add_hit(a, 8, top, right - 17, bot - top, H_SIDE, i, false);
        y += h;
    }
    wlsbar_paint(w, &sb, a->side_drag || wlsbar_has(&sb, a->px, a->py));
}

/* ---- the rail ---------------------------------------------------------------------------------------------------------- */

/* A padlock, closed (the administrator is logged out) or with its bow swung open (logged in). */
static void ic_lock(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg, bool open)
{
    int bx = open ? cx + 1 : cx - 4;
    wlwin_round_fill(w, bx, cy - 8, 9, 12, 4, c);
    wlwin_round_fill(w, bx + 2, cy - 6, 5, 10, 2, bg);
    if (open)
        wlwin_fill(w, bx + 7, cy - 2, 2, 4, bg);
    wlwin_round_fill(w, cx - 7, cy - 1, 13, 10, 3, c);
    wlwin_fill(w, cx - 2, cy + 2, 3, 4, bg);
}

static void ic_locked(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    ic_lock(w, cx, cy, c, bg, false);
}

static void ic_unlocked(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    ic_lock(w, cx, cy, c, bg, true);
}

/* Log in / out at the top, below it Undo and Redo; the name beside the one under the pointer says what it would do. */
static void server_rail(const struct app *a, struct wlrail *r)
{
    static char tip[N_RAIL][420];
    memset(r, 0, sizeof(*r));
    r->y1 = a->win.bh > 0 ? a->win.bh - STATUS_H : 400;
    r->n = N_RAIL;
    bool on = a->sess.state == SS_ON, auth = a->sess.state == SS_AUTH;
    if (on)
        snprintf(tip[R_LOGIN], sizeof(tip[0]), tr("Log out %s"), a->user);
    else
        snprintf(tip[R_LOGIN], sizeof(tip[0]), "%s", auth ? tr("Checking ...") : tr("Log in"));
    r->it[R_LOGIN] = (struct wlrail_item){ .tip = tip[R_LOGIN], .icon = on ? ic_unlocked : ic_locked, .show = true,
        .base = on ? lm_theme.btn_green : auth ? lm_theme.btn_grey : lm_theme.btn_blue,
        .lite = on ? lm_theme.btn_green_lit : auth ? lm_theme.btn_grey_lit : lm_theme.btn_blue_lit };
    for (int s = 0; s < 2; s++) {
        int i = R_UNDO + s;
        if (a->nhist[s])
            snprintf(tip[i], sizeof(tip[0]), "%s: %.300s  %s", s ? tr("Redo") : tr("Undo"), a->hist[s][a->nhist[s] - 1]->what, s ? tr("Ctrl+Y") : tr("Ctrl+Z"));
        else
            snprintf(tip[i], sizeof(tip[0]), "%s", s ? tr("Nothing to do again") : tr("Nothing to undo"));
        r->it[i] = (struct wlrail_item){ .tip = tip[i], .icon = s ? wlrail_ic_redo : wlrail_ic_undo, .show = true, .idle = !a->nhist[s],
            .base = lm_theme.btn_blue, .lite = lm_theme.btn_blue_lit, .gap = !s };
    }
}

static uint32_t rail_colour(void)
{
    return lm_mix_rgb(lm_theme.bar, 0x000000, 0.28);                   /* (darker than the sidebar beside it: a strip of its own) */
}

static void paint_rail(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlrail r;
    server_rail(a, &r);
    int inset = w->inx;
    w->inx = 0;
    wlwin_fill(w, 0, r.y1, WLRAIL_W, w->bh - r.y1, lm_theme.bar);          /* (the status line's row) */
    wlwin_fill(w, 0, r.y1, WLRAIL_W, 1, COL_LINE);
    w->inx = inset;
    wlrail_paint(w, &r, &a->ran, a->rhover, wlrail_now(), rail_colour(), COL_BG, lm_theme.accent, COL_BRIGHT);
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
        snprintf(t1, sizeof(t1), tr("%d running"), on);
        snprintf(t2, sizeof(t2), "%d", failed);
        if (a->updates >= 0)
            snprintf(t3, sizeof(t3), "%d", a->updates);
        else
            snprintf(t3, sizeof(t3), "%s", "?");
        vals[0] = t0;
        vals[1] = t1;
        vals[2] = t2;
        vals[3] = t3;
        const char *labs[4] = { N_("Up for"), N_("Services"), N_("Failed services"), a->reboot ? N_("Updates (restart needed)") : N_("Updates") };
        uint32_t cols[4] = { COL_BRIGHT, lm_theme.ok, failed ? lm_theme.error : COL_BRIGHT, a->updates > 0 || a->reboot ? lm_theme.warn : COL_BRIGHT };
        for (int i = 0; i < 4; i++) {
            int col = i % n, row = i / n;
            tile(a, x + col * (tw + gap), y + row * (70 + gap), tw, vals[i], tr(labs[i]), cols[i]);
        }
        y += (4 / n) * (70 + gap) + 14;
        heading(a, x, y, cw, tr("This machine"));
        y += 32;
        kv(a, x, y, cw, tr("Name"), a->host, COL_TEXT), y += ROW_H;
        kv(a, x, y, cw, tr("System"), a->os, COL_TEXT), y += ROW_H;
        kv(a, x, y, cw, tr("Kernel"), a->kernel, COL_TEXT), y += ROW_H;
        if (a->model[0])
            kv(a, x, y, cw, tr("Computer"), a->model, COL_TEXT), y += ROW_H;
        snprintf(v, sizeof(v), trn("%s%s%d core", "%s%s%d cores", a->ncores), a->cpu_model, a->cpu_model[0] ? ", " : "", a->ncores);
        kv(a, x, y, cw, tr("Processor"), v, COL_TEXT), y += ROW_H;
        snprintf(v, sizeof(v), tr("%.2f  %.2f  %.2f  (1, 5 and 15 minutes)"), a->load[0], a->load[1], a->load[2]);
        kv(a, x, y, cw, tr("Load"), v, a->load[0] > a->ncores ? lm_theme.warn : COL_TEXT), y += ROW_H;
        human_bytes((double)(a->mem_total_kb - a->mem_avail_kb) * 1024, v2, sizeof(v2));
        char tot[32];
        human_bytes((double)a->mem_total_kb * 1024, tot, sizeof(tot));
        snprintf(v, sizeof(v), tr("%.40s of %.30s in use"), v2, tot);
        kv(a, x, y, cw, tr("Memory"), v, COL_TEXT);
        if (a->mem_total_kb > 0) {
            double f = 1.0 - (double)a->mem_avail_kb / (double)a->mem_total_kb;
            bar(w, x + 180 + text_w(v) + 16, y + 5, 120, 8, f, load_colour(f));
        }
        y += ROW_H;
        if (a->swap_total_kb > 0) {
            human_bytes((double)(a->swap_total_kb - a->swap_free_kb) * 1024, v2, sizeof(v2));
            human_bytes((double)a->swap_total_kb * 1024, tot, sizeof(tot));
            snprintf(v, sizeof(v), tr("%.40s of %.30s in use"), v2, tot);
            kv(a, x, y, cw, tr("Swap"), v, COL_TEXT), y += ROW_H;
        }
        read_netifs(a);
        for (int i = 0; i < a->nnif; i++)
            if (a->nif[i].addr4[0]) {
                snprintf(v, sizeof(v), "%s  (%s)", a->nif[i].addr4, a->nif[i].name);
                kv(a, x, y, cw, tr("Address"), v, COL_TEXT), y += ROW_H;
            }
        y += 12;
        heading(a, x, y, cw, tr("Administration"));
        y += 32;
        wlwin_text(w, x, y, tr("Switching services and changing their settings files needs the administrator: the padlock at the left"), 1, COL_DIM, cw);
        y += ROW_H - 4;
        wlwin_text(w, x, y, tr("asks your sudo password. Looking needs none."), 1, COL_DIM, cw);
        y += ROW_H;
    } else if (a->host_tab == 1) {
        heading(a, x, y, cw, tr("Mounted"));
        y += 34;
        if (!a->nmnt) {
            wlwin_text(w, x, y, tr("No disks found."), 1, COL_DIM, cw);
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
            snprintf(v, sizeof(v), tr("%s free of %s"), fr, to);
            double f = m->total ? 1.0 - (double)m->avail / (double)m->total : 0;
            int bx = x + cw / 2, bw = cw / 2 - 14;
            wlwin_text(w, bx, y + 10, v, 1, COL_TEXT, bw);
            bar(w, bx, y + 36, bw, 10, f, load_colour(f));
            y += 74;
        }
    } else {
        heading(a, x, y, cw, tr("Network interfaces"));
        y += 34;
        if (!a->nnif) {
            wlwin_text(w, x, y, tr("No network interfaces found."), 1, COL_DIM, cw);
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
                snprintf(v + strlen(v), sizeof(v) - strlen(v), tr(", %d Mbit/s"), n->speed);
            wlwin_text(w, x + 32 + lm_font_text_width_bold(n->name) + 12, y + 10, v, 1, COL_DIM, cw / 2);
            int ky = y + 34;
            kv(a, x + 32, ky, cw - 46, "IPv4", n->addr4[0] ? n->addr4 : "-", COL_TEXT), ky += ROW_H;
            kv(a, x + 32, ky, cw - 46, "IPv6", n->addr6[0] ? n->addr6 : "-", COL_TEXT), ky += ROW_H;
            kv(a, x + 32, ky, cw - 46, tr("Hardware address"), n->mac[0] ? n->mac : "-", COL_TEXT);
            y += ch + 10;
        }
        y += 6;
        wlwin_text(w, x, y, tr("The network's settings files are on the Network service's page; a change there comes back unless you keep it."), 1, COL_DIM, cw);
        y += ROW_H;
    }
    return y;
}

static int wrap_paint(struct app *a, int x, int y, int w, const char *text, uint32_t col);

/* ---- Updates ------------------------------------------------------------------------------------------------------------------ */

static void apt_ago(long long stamp, char *out, size_t n)
{
    if (!stamp) {
        snprintf(out, n, "%s", tr("not known"));
        return;
    }
    long long d = (long long)time(NULL) - stamp;
    if (d < 90)
        snprintf(out, n, "%s", tr("just now"));
    else if (d < 5400)
        snprintf(out, n, tr("%lld minutes ago"), d / 60);
    else if (d < 2 * 86400)
        snprintf(out, n, tr("%lld hours ago"), d / 3600);
    else
        snprintf(out, n, tr("%lld days ago"), d / 86400);
}

/* The Disks page: the drives with what lies on them, their health, mounting and what mounts at start-up. */
static int paint_disks(struct app *a, int y)
{
    int x = SIDE_W + PAD, cw = content_w(a);
    return paint_drives(a, x, y, cw);
}

/* The jobs of /etc/crontab and of every file in /etc/cron.d (Debian's rule for the names: letters, digits, _ and -). */
static void cron_add(struct app *a, const char *path)
{
    size_t n = 0;
    char *t = file_text(path, &n);
    if (t) {
        a->ncron += srv_cron_parse(t, n, path, a->cron + a->ncron, SRV_CRON_MAX - a->ncron);
        free(t);
    }
}

static int name_cmp(const void *x, const void *y)
{
    return strcmp((const char *)x, (const char *)y);
}

/* A backup of this program: its file (first line), how its last run went (its log), and what the folder of the copies holds. */
static void backup_add(struct app *a, const char *path)
{
    if (a->nbk >= SRV_BACKUP_MAX)
        return;
    size_t n = 0;
    char *t = file_text(path, &n);
    struct srv_backup *b = &a->bk[a->nbk];
    bool ok = t && srv_backup_parse(t, n, b);
    free(t);
    if (!ok)
        return;
    int k = a->nbk++;
    char lp[200], p[PATH_MAX];
    snprintf(lp, sizeof(lp), SRV_BACKUP_LOG_FMT, b->name);
    size_t ln = 0;
    char *log = file_text(lp, &ln);
    srv_backup_last(log, a->bk_last[k], sizeof(a->bk_last[k]));
    free(log);
    a->bk_copies[k] = 0;
    a->bk_newest[k][0] = 0;
    a->bk_size[k] = -1;
    DIR *d = opendir(sys_path(b->dest, p, sizeof(p)));
    size_t pl = strlen(b->name) + 1;
    for (struct dirent *e = d ? readdir(d) : NULL; e; e = readdir(d)) {
        size_t l = strlen(e->d_name);
        if (l > pl + 7 && !strncmp(e->d_name, b->name, pl - 1) && e->d_name[pl - 1] == '-' && !strcmp(e->d_name + l - 7, ".tar.gz")) {
            a->bk_copies[k]++;
            if (strcmp(e->d_name, a->bk_newest[k]) > 0)
                snprintf(a->bk_newest[k], sizeof(a->bk_newest[k]), "%.79s", e->d_name);
        }
    }
    if (d)
        closedir(d);
    if (a->bk_newest[k][0]) {
        char fp[PATH_MAX + 100];
        struct stat st;
        snprintf(fp, sizeof(fp), "%s/%s", p, a->bk_newest[k]);
        if (stat(fp, &st) == 0)
            a->bk_size[k] = (long long)st.st_size;
    }
}

static void cron_scan(struct app *a)
{
    a->ncron = 0;
    a->nbk = 0;
    cron_add(a, "/etc/crontab");
    char p[PATH_MAX], names[64][100];
    int nn = 0;
    DIR *d = opendir(sys_path("/etc/cron.d", p, sizeof(p)));
    for (struct dirent *e = d ? readdir(d) : NULL; e && nn < 64; e = readdir(d)) {
        bool ok = e->d_name[0] != 0;
        for (const char *c = e->d_name; *c; c++)
            ok = ok && (isalnum((unsigned char)*c) || *c == '_' || *c == '-');
        if (ok && strlen(e->d_name) < 80)
            snprintf(names[nn++], sizeof(names[0]), "%s", e->d_name);
    }
    if (d)
        closedir(d);
    qsort(names, (size_t)nn, sizeof(names[0]), name_cmp);
    for (int i = 0; i < nn; i++) {
        char path[160];
        snprintf(path, sizeof(path), "/etc/cron.d/%.80s", names[i]);
        if (!strncmp(names[i], "mellagui-backup-", 16))
            backup_add(a, path);
        else
            cron_add(a, path);
    }
    a->cron_scanned = true;
}

/* One line of a person's crontab is taken away: asked first (a card); the helper takes it only when the line still is what was seen (its number and a hash of its text). */
static void ucron_del_ask(struct app *a, const struct srv_cron *c)
{
    webop_none(a);
    a->webop.ucron = true;
    snprintf(a->webop.name, sizeof(a->webop.name), "%.31s %d %x", c->user, c->lineno, c->hash);
    a->confirm = C_WEB;
    a->card_hover = a->card_down = -1;
    a->sfocus = a->pfocus = a->wfocus = false;
}

static void ucron_del(struct app *a, const char *key)
{
    char user[40], cmd[120], what[160];
    int lineno;
    unsigned hash;
    if (sscanf(key, "%31s %d %x", user, &lineno, &hash) != 3 || !srv_cron_user_ok(user) || lineno < 1)
        return;
    snprintf(cmd, sizeof(cmd), "crontab del %s %d %x", user, lineno, hash);
    snprintf(what, sizeof(what), tr("A job of %s is taken out of their crontab"), user);
    helper_step(a, T_ACCT, cmd, NULL, what, "", "", NULL, 0);
}

static void backup_run(struct app *a, int i)
{
    if (i < 0 || i >= a->nbk)
        return;
    if (a->sess.state != SS_ON) {
        open_login(a, PEND_BACKUP, 0, a->bk[i].name);
        return;
    }
    char cmd[80], what[160];
    snprintf(cmd, sizeof(cmd), "backup run %s", a->bk[i].name);
    snprintf(what, sizeof(what), tr("The backup %s is running: Look again in a while to read how it went"), a->bk[i].name);
    helper_step(a, T_ACCT, cmd, NULL, what, "", "", NULL, 0);
}

static void webop_none(struct app *a)                                   /* (every opener of the question card starts here, then sets its own flag) */
{
    a->webop.mod = a->webop.on = a->webop.share = a->webop.nfs = a->webop.ctr = a->webop.mail = a->webop.backup = a->webop.ucron = false;
}

static void backup_del_ask(struct app *a, const struct srv_backup *b)
{
    webop_none(a);
    a->webop.backup = true;
    snprintf(a->webop.name, sizeof(a->webop.name), "%s", b->name);
    a->confirm = C_WEB;
    a->card_hover = a->card_down = -1;
    a->sfocus = a->pfocus = a->wfocus = false;
}

static void backup_del(struct app *a, const char *name)
{
    char cmd[80], what[160];
    if (!srv_backup_name_ok(name))
        return;
    if (a->sess.state != SS_ON) {
        open_login(a, PEND_BACKUP, 1, name);
        return;
    }
    snprintf(cmd, sizeof(cmd), "backup del %s", name);
    snprintf(what, sizeof(what), tr("The backup %s is taken away: the copies it made stay"), name);
    helper_step(a, T_ACCT, cmd, NULL, what, "", "", NULL, 0);
}

/* The Schedule page: what systemd runs by the clock. */
static int paint_timers(struct app *a, int y)
{
    struct wlwin *w = &a->win;
    int x = SIDE_W + PAD, cw = content_w(a);
    heading(a, x, y, cw, tr("Timers"));
    y += 34;
    if (a->tm_state == 3) {
        wlwin_text(w, x, y, a->tm_err, 1, lm_theme.error, cw);
        return y + ROW_H + 10;
    }
    if (a->tm_state != 2) {
        wlwin_text(w, x, y, tr("Looking ..."), 1, COL_DIM, cw);
        return y + ROW_H + 10;
    }
    long long now_s = (long long)time(NULL);
    if (!a->ntm)
        wlwin_text(w, x, y, tr("No timers."), 1, COL_DIM, cw), y += ROW_H + 10;
    for (int i = 0; i < a->ntm; i++) {
        const struct srv_timer *t = &a->tm[i];
        bool busy = a->action_busy;
        wlwin_round_fill(w, x, y, cw, 48, 12, COL_CARD);
        wlwin_round_fill(w, x + 14, y + 19, 10, 10, 5, t->enabled == 1 ? lm_theme.btn_green : lm_theme.btn_grey);
        wlwin_text_bold(w, x + 34, y + 6, t->unit, 1, COL_BRIGHT, cw - 330);
        char sp[48], l1[160];
        int n = 0;
        if (t->next_us > 0) {
            srv_timer_span(t->next_us / 1000000 - now_s, sp, sizeof(sp));
            n = snprintf(l1, sizeof(l1), t->next_us / 1000000 >= now_s ? tr("next in %s") : tr("was due %s ago"), sp);
        } else {
            n = snprintf(l1, sizeof(l1), "%s", t->enabled == 1 ? tr("nothing planned") : "off");
        }
        if (t->last_us > 0) {
            srv_timer_span(now_s - t->last_us / 1000000, sp, sizeof(sp));
            snprintf(l1 + n, sizeof(l1) - (size_t)n, tr("   last ran %s ago"), sp);
        } else {
            snprintf(l1 + n, sizeof(l1) - (size_t)n, tr("   has not run"));
        }
        wlwin_text(w, x + 34, y + 26, l1, 1, t->enabled == 1 ? COL_TEXT : COL_DIM, cw - 330);
        int rx = x + cw - 14;
        if (t->enabled >= 0) {
            const char *sw = t->enabled == 1 ? tr("Turn off") : tr("Turn on");
            rx -= text_w(sw) + 28;
            pill_colour(a, rx, y + 11, sw, t->enabled == 1 ? lm_theme.btn_grey : lm_theme.btn_blue, t->enabled == 1 ? lm_theme.btn_grey_lit : lm_theme.btn_blue_lit, H_TMTOGGLE, i, !busy);
            rx -= 8;
        }
        rx -= text_w(tr("Run now")) + 28;
        pill_colour(a, rx, y + 11, tr("Run now"), lm_theme.btn_grey, lm_theme.btn_grey_lit, H_TMRUN, i, !busy && srv_unit_ok(t->activates));
        y += 56;
    }
    y += 10;
    heading(a, x, y, cw - 140, tr("Backups"));
    pill(a, x + cw - 120, y - 6, tr("New backup"), H_BKNEW, 0, true);
    y += 34;
    if (!a->nbk) {
        wlwin_text(w, x, y, tr("None yet: a backup is a copy of a folder every day, kept for some days."), 1, COL_DIM, cw);
        y += ROW_H + 10;
    }
    for (int i = 0; i < a->nbk; i++) {
        const struct srv_backup *b = &a->bk[i];
        wlwin_round_fill(w, x, y, cw, 70, 12, COL_CARD);
        char l1[400], l2[300], sz[24];
        snprintf(l1, sizeof(l1), tr("%s   %s  to  %s"), b->name, b->src, b->dest);
        wlwin_text_bold(w, x + 14, y + 6, l1, 1, COL_BRIGHT, cw - 260);
        snprintf(l2, sizeof(l2), trn("every day at %02d:%02d   keeps %d day", "every day at %02d:%02d   keeps %d days", b->keep), b->hour, b->minute, b->keep);
        wlwin_text(w, x + 14, y + 26, l2, 1, COL_DIM, cw - 260);
        bool failed = strstr(a->bk_last[i], "FAILED") != NULL;
        snprintf(l1, sizeof(l1), "%s", a->bk_last[i][0] ? a->bk_last[i] : tr("Has not run yet"));
        wlwin_text(w, x + 14, y + 46, l1, 1, failed ? lm_theme.error : COL_TEXT, cw / 2 - 20);
        if (a->bk_copies[i]) {
            human_bytes((double)a->bk_size[i], sz, sizeof(sz));
            snprintf(l2, sizeof(l2), trn("%d copy, the newest %s (%s)", "%d copies, the newest %s (%s)", a->bk_copies[i]), a->bk_copies[i], a->bk_newest[i], a->bk_size[i] >= 0 ? sz : "?");
        } else {
            snprintf(l2, sizeof(l2), "%s", tr("No copies there yet"));
        }
        wlwin_text(w, x + cw / 2, y + 46, l2, 1, COL_DIM, cw / 2 - 20);
        int rx = x + cw - 14 - text_w(tr("Take away")) - 28;
        pill_colour(a, rx, y + 8, tr("Take away"), lm_theme.btn_red, lm_theme.btn_red_lit, H_BKDEL, i, !a->action_busy);
        rx -= 8 + text_w(tr("Run now")) + 28;
        pill_colour(a, rx, y + 8, tr("Run now"), lm_theme.btn_grey, lm_theme.btn_grey_lit, H_BKRUN, i, !a->action_busy);
        y += 78;
    }
    y += 10;
    heading(a, x, y, cw, tr("Cron jobs"));
    y += 34;
    if (!a->ncron) {
        wlwin_text(w, x, y, tr("None in /etc/crontab or /etc/cron.d."), 1, COL_DIM, cw);
        y += ROW_H + 10;
    }
    for (int i = 0; i < a->ncron; i++) {
        const struct srv_cron *c = &a->cron[i];
        wlwin_round_fill(w, x, y, cw, 48, 12, COL_CARD);
        char when[96], l1[200];
        srv_cron_describe(c->when, when, sizeof(when));
        snprintf(l1, sizeof(l1), "%s   as %s", when, c->user);
        wlwin_text_bold(w, x + 14, y + 6, l1, 1, COL_BRIGHT, cw - 200);
        wlwin_text(w, x + 14, y + 26, c->cmd, 1, COL_DIM, cw - 200);
        pill(a, x + cw - 14 - text_w(tr("Edit file")) - 28, y + 11, tr("Edit file"), H_CRONFILE, i, true);
        y += 56;
    }
    y += 10;
    heading(a, x, y, cw - 140, tr("Crontabs of people"));
    if (a->sess.state == SS_ON && a->uc_state == 2)
        pill(a, x + cw - 120, y - 6, tr("New job"), H_UCRONNEW, 0, !a->action_busy);
    y += 34;
    if (a->sess.state != SS_ON) {
        wlwin_text(w, x, y + 4, tr("What a person keeps in their own crontab: for the administrator."), 1, COL_DIM, cw - 110);
        pill(a, x + cw - 90, y, tr("Log in"), H_LOGIN, 0, true);
        return y + 40;
    }
    if (a->uc_state == 3) {
        wlwin_text(w, x, y, a->uc_err, 1, lm_theme.error, cw);
        return y + ROW_H + 10;
    }
    if (a->uc_state != 2) {
        wlwin_text(w, x, y, tr("Reading ..."), 1, COL_DIM, cw);
        return y + ROW_H + 10;
    }
    if (!a->nucron) {
        wlwin_text(w, x, y, tr("Nobody has a crontab."), 1, COL_DIM, cw);
        y += ROW_H + 10;
    }
    for (int i = 0; i < a->nucron; i++) {
        const struct srv_cron *c = &a->ucron[i];
        wlwin_round_fill(w, x, y, cw, 48, 12, COL_CARD);
        char when[96], l1[200];
        srv_cron_describe(c->when, when, sizeof(when));
        snprintf(l1, sizeof(l1), "%s   as %s", when, c->user);
        wlwin_text_bold(w, x + 14, y + 6, l1, 1, COL_BRIGHT, cw - 200);
        wlwin_text(w, x + 14, y + 26, c->cmd, 1, COL_DIM, cw - 200);
        pill_colour(a, x + cw - 14 - text_w(tr("Take away")) - 28, y + 11, tr("Take away"), lm_theme.btn_red, lm_theme.btn_red_lit, H_UCRONDEL, i, !a->action_busy);
        y += 56;
    }
    return y + 6;
}

static int paint_updates(struct app *a, int y)
{
    struct wlwin *w = &a->win;
    int x = SIDE_W + PAD, cw = content_w(a);
    const struct srv_apt_list *l = &a->apt.list;
    char t[300], ago[48];
    bool busy_now = a->apt.running || a->apt.expect;
    apt_ago(a->apt.stamp, ago, sizeof(ago));
    heading(a, x, y, cw, tr("Software updates"));
    y += 34;
    if (!a->apt.loaded) {
        wlwin_text(w, x, y, tr("Looking at what apt has waiting ..."), 1, COL_DIM, cw);
    } else if (!l->n) {
        snprintf(t, sizeof(t), tr("Everything is up to date. The lists were updated: %s."), ago);
        wlwin_text(w, x, y, t, 1, COL_TEXT, cw);
    } else {
        if (l->security)
            snprintf(t, sizeof(t), trn("%d update can be installed, %d security. The lists were updated: %s.", "%d updates can be installed, %d security. The lists were updated: %s.", l->n), l->n, l->security, ago);
        else
            snprintf(t, sizeof(t), trn("%d update can be installed. The lists were updated: %s.", "%d updates can be installed. The lists were updated: %s.", l->n), l->n, ago);
        wlwin_text(w, x, y, t, 1, l->security ? lm_theme.warn : COL_TEXT, cw);
    }
    y += ROW_H + 8;
    if (a->reboot) {
        wlwin_text(w, x, y, tr("A restart is needed to finish an earlier update."), 1, lm_theme.warn, cw - 200);
        pill_colour(a, x + cw - text_w(tr("Restart now")) - 28, y - 4, tr("Restart now"), lm_theme.btn_red, lm_theme.btn_red, H_REBOOT, 1, !busy_now);
        y += ROW_H + 10;
    }
    int px = x;
    bool busy = a->apt.running || a->apt.expect;
    const char *b0 = tr("Check for updates");
    snprintf(t, sizeof(t), l->n == 1 ? tr("Install the update") : tr("Install %d updates"), l->n);
    const char *b1 = l->n ? t : tr("Nothing to install");
    pill(a, px, y, b0, H_APTCHECK, 0, !busy);
    px += text_w(b0) + 28 + 10;
    if (l->n && !busy) {
        pill_colour(a, px, y, b1, lm_theme.btn_blue, lm_theme.btn_blue_lit, H_APTUP, 0, true);
    } else {
        pill_colour(a, px, y, b1, lm_theme.btn_grey, lm_theme.btn_grey, H_NONE, 0, false);
    }
    px += text_w(b1) + 28 + 10;
    if (l->nkept && !busy) {
        const char *b2 = tr("Install with removals");
        pill_colour(a, px, y, b2, lm_theme.btn_grey, lm_theme.btn_grey_lit, H_APTFULL, 0, true);
        px += text_w(b2) + 28 + 10;
    }
    y += 40;
    if (a->sess.state != SS_ON) {
        wlwin_text(w, x, y, tr("This needs the administrator: the buttons ask for the password."), 1, COL_DIM, cw);
        y += ROW_H + 6;
    }
    if (busy || a->apt.result[0]) {
        snprintf(t, sizeof(t), busy ? tr("Running: apt-get %s") : "%s", busy ? a->apt.run_verb : a->apt.result);
        heading(a, x, y, cw, t);
        y += 34;
        int lines = 0;
        for (const char *s = a->apt.tail; *s; lines++)
            s += strcspn(s, "\n") + (s[strcspn(s, "\n")] ? 1 : 0);
        int bh = LM_MAX(lines, 1) * (ROW_H - 4) + 14;
        wlwin_round_fill(w, x, y, cw, bh, 8, lm_theme.field);
        int ly = y + 7;
        for (const char *s = a->apt.tail; *s;) {
            size_t n = strcspn(s, "\n");
            char line[260];
            snprintf(line, sizeof(line), "%.*s", (int)LM_MIN(n, sizeof(line) - 1), s);
            wlwin_text(w, x + 10, ly, line, 1, a->apt.status > 0 && !busy ? lm_theme.error : COL_DIM, cw - 20);
            ly += ROW_H - 4;
            s += n + (s[n] ? 1 : 0);
        }
        if (!lines)
            wlwin_text(w, x + 10, ly, busy ? tr("Starting ...") : "", 1, COL_DIM, cw - 20);
        y += bh + 14;
    }
    if (a->apt.loaded && l->n) {
        heading(a, x, y, cw, tr("Waiting"));
        y += 34;
        int shown = 0;
        for (int pass = 0; pass < 2; pass++)                            /* the security ones first */
            for (int i = 0; i < l->n && shown < 300; i++) {
                const struct srv_pkg *p = &l->p[i];
                if (p->security != (pass == 0))
                    continue;
                wlwin_text(w, x + 6, y, p->name, 1, p->security ? COL_BRIGHT : COL_TEXT, cw / 2 - 20);
                snprintf(t, sizeof(t), "%s  >  %s", p->from, p->to);
                wlwin_text(w, x + cw / 2, y, t, 1, COL_DIM, cw / 2 - 90);
                if (p->security) {
                    int bw = text_w("security") + 14;
                    wlwin_round_fill(w, x + cw - bw - 4, y - 1, bw, 20, 10, lm_theme.warn);
                    wlwin_text(w, x + cw - bw + 3, y + 1, tr("security"), 1, lm_theme.on_colour, 0);
                }
                y += ROW_H - 2;
                shown++;
            }
        if (shown < l->n) {
            snprintf(t, sizeof(t), tr("... and %d more"), l->n - shown);
            wlwin_text(w, x + 6, y, t, 1, COL_DIM, cw);
            y += ROW_H;
        }
        y += 8;
    }
    if (l->nkept) {
        heading(a, x, y, cw, tr("Kept back"));
        y += 34;
        wlwin_text(w, x, y, tr("apt will not install these by itself: they need packages added or removed."), 1, COL_DIM, cw);
        y += ROW_H;
        char names[600];
        names[0] = 0;
        for (int i = 0; i < l->nkept && strlen(names) < 500; i++)
            snprintf(names + strlen(names), sizeof(names) - strlen(names), "%s%s", i ? ", " : "", l->kept[i]);
        y = wrap_paint(a, x, y, cw, names, COL_TEXT) + 6;
    }
    if (a->apt.loaded) {
        pill_colour(a, x, y + 6, tr("Remove packages nobody needs"), lm_theme.btn_grey, lm_theme.btn_grey_lit, H_APTREMOVE, 0, !busy);
        pill_colour(a, x + text_w(tr("Remove packages nobody needs")) + 28 + 10, y + 6, tr("Restart the machine"), lm_theme.btn_grey, lm_theme.btn_grey_lit, H_REBOOT, 0, !busy);
        y += 44;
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
        wlwin_text_bold(w, x + 40, y + 14, tr("No alerts"), 1, COL_BRIGHT, cw - 60);
        wlwin_text(w, x + 40, y + 36, a->units_ready ? tr("Every service runs as it should, and nothing waits for you.") : tr("Looking ..."), 1, COL_DIM, cw - 60);
        return y + 74;
    }
    for (int i = 0; i < a->nalerts; i++) {
        const struct alert *al = &a->alerts[i];
        bool h = hot(a, H_ALERT, i);
        bool clickable = al->kind == A_FAILED || al->kind == A_ERRORS || al->kind == A_UPDATES || al->kind == A_REBOOT;
        wlwin_round_fill(w, x, y, cw, 60, 12, h && clickable ? lm_mix_rgb(COL_CARD, COL_SEL, 0.5) : COL_CARD);
        uint32_t c = al->kind == A_FAILED || al->kind == A_DISK ? lm_theme.error : lm_theme.warn;
        wlwin_round_fill(w, x + 14, y + 20, 20, 20, 10, c);
        wlwin_text_bold(w, x + 21, y + 22, "!", 1, lm_theme.on_colour, 0);
        int pw = text_w(tr("Explain")) + 28, room = cw - 60 - pw - 10;
        wlwin_text_bold(w, x + 46, y + 12, al->title, 1, COL_BRIGHT, room);
        wlwin_text(w, x + 46, y + 34, al->detail, 1, COL_DIM, room);
        if (clickable)
            add_hit(a, x, y, cw, 60, H_ALERT, i, true);
        pill(a, x + cw - pw - 14, y + 17, tr("Explain"), H_AIALERT, i, true);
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

/* ---- the assistant: the lines of the Logs page, blotted out, to Claude and back (srvai.h) ------------------------------------ */

static bool ai_write_private(const char *path, const char *data, size_t len)
{
    unlink(path);
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0)
        return false;
    bool ok = write(fd, data, len) == (ssize_t)len;
    ok = close(fd) == 0 && ok;
    if (!ok)
        unlink(path);
    return ok;
}

/* What goes to Claude: `facts` (a line or two about the state, may be NULL) and, with `with_log`, the lines the Logs page shows now (the newest ones that
 * fit), as text; the addresses and names are blotted out before the person sees it. `title` names it on the page ("" = the Logs page's filters). */
static void ai_prepare(struct app *a, const char *title, const char *facts, const char *question, bool with_log)
{
    bool have_facts = facts && *facts;
    int nl = with_log ? a->nlshown : 0;
    if (!nl && !have_facts) {
        msg(a, "%s", tr("There are no lines to explain: choose what to look at first."));
        return;
    }
    enum { MAX_LINES = 80, ONE = 400 };
    int first = nl, bytes = 0;
    while (first > 0 && nl - first < MAX_LINES) {
        const struct logline *l = &a->log[a->lshown[first - 1]];
        int k = (int)LM_MIN(strlen(l->msg), (size_t)ONE) + (int)strlen(l->src) + 24;
        if (bytes + k > SRV_AI_CONTEXT_MAX)
            break;
        bytes += k;
        first--;
    }
    size_t cap = (size_t)bytes + (have_facts ? strlen(facts) : 0) + 64;
    char *raw = malloc(cap);
    if (!raw)
        return;
    size_t len = 0;
    if (have_facts)
        len += (size_t)snprintf(raw + len, cap - len, "%s\n", facts);
    for (int i = first; i < nl; i++) {
        const struct logline *l = &a->log[a->lshown[i]];
        char t[32];
        fmt_log_time(l->t, t, sizeof(t));
        len += (size_t)snprintf(raw + len, cap - len, "%s %s: %.*s\n", t, l->src, ONE, l->msg);
    }
    raw[len] = 0;
    a->ai.marks = (int)srv_ai_redact(raw, a->ai.ctx, sizeof(a->ai.ctx));
    free(raw);
    a->ai.lines = nl - first + (have_facts ? 1 : 0);
    if (title && *title) {
        snprintf(a->ai.what, sizeof(a->ai.what), "%s", title);
    } else {
        static const char *const pri[] = { N_("all lines"), N_("warnings and worse"), N_("errors and worse") };
        static const char *const tim[] = { N_("this boot"), N_("the last hour"), "today" };
        int k = snprintf(a->ai.what, sizeof(a->ai.what), tr("Logs: %s, %s"), pri[a->log_pri], tim[a->log_time]);
        if (a->log_unit[0] && k > 0 && (size_t)k < sizeof(a->ai.what))
            k += snprintf(a->ai.what + k, sizeof(a->ai.what) - (size_t)k, ", %.99s", a->log_unit);
        if (a->search[0] && k > 0 && (size_t)k < sizeof(a->ai.what))
            snprintf(a->ai.what + k, sizeof(a->ai.what) - (size_t)k, ", containing \"%.60s\"", a->search);
    }
    if (question)
        snprintf(a->ai.question, sizeof(a->ai.question), "%s", question);
    a->ai.state = 1;
    a->ai.answer[0] = a->ai.err[0] = 0;
    go_page(a, P_AI, 0);
}

/* Explain on the updates: the packages themselves (name, versions, security), what is kept back and whether a restart waits - from apt's own list when it is
 * here, else only what the alert says. It stages the text; nothing leaves before Send. */
static void ai_explain_updates(struct app *a)
{
    const struct srv_apt_list *l = &a->apt.list;
    char *facts = malloc(6000);
    if (!facts)
        return;
    size_t k = 0;
    if (a->apt.loaded) {
        k += (size_t)snprintf(facts + k, 6000 - k, "%d software update%s can be installed (%d security), %d kept back%s.\n", l->n, l->n == 1 ? "" : "s", l->security,
                              l->nkept, a->reboot ? ", and a restart of the machine is already due" : "");
        for (int pass = 0; pass < 2; pass++)
            for (int i = 0; i < l->n && k + 160 < 5600; i++)
                if (l->p[i].security == (pass == 0))
                    k += (size_t)snprintf(facts + k, 6000 - k, "%s %s -> %s%s\n", l->p[i].name, l->p[i].from, l->p[i].to, l->p[i].security ? " (security)" : "");
        if (l->nkept) {
            k += (size_t)snprintf(facts + k, 6000 - k, "Kept back by apt:");
            for (int i = 0; i < l->nkept && k + 80 < 5900; i++)
                k += (size_t)snprintf(facts + k, 6000 - k, " %s", l->kept[i]);
            facts[k++] = '\n';
        }
    } else {
        k += (size_t)snprintf(facts + k, 6000 - k, "%d software updates can be installed (%d security).\n", a->updates > 0 ? a->updates : 0, a->security > 0 ? a->security : 0);
    }
    facts[k < 6000 ? k : 5999] = 0;
    char title[200];
    snprintf(title, sizeof(title), tr("Updates: %d waiting"), a->apt.loaded ? l->n : a->updates > 0 ? a->updates : 0);
    ai_prepare(a, title, facts, tr("Which of these matter most, is it safe to install them now, and what could go wrong (a kernel, openssl, a service that restarts)?"), false);
    free(facts);
}

/* The Explain button of an alert. A failed service and the errors of the journal need the journal first (asked for like the Logs page does, its filters put
 * back when it has come); the others are facts the window knows already. */
static void ai_explain_alert(struct app *a, int i)
{
    if (i < 0 || i >= a->nalerts)
        return;
    const struct alert *al = &a->alerts[i];
    char facts[400], q[200];
    snprintf(facts, sizeof(facts), "%s. %s", al->title, al->detail);
    switch (al->kind) {
    case A_FAILED:
    case A_ERRORS: {
        a->ai_alert.wait = true;
        a->ai_alert.pri = a->log_pri;
        a->ai_alert.time = a->log_time;
        snprintf(a->ai_alert.unit, sizeof(a->ai_alert.unit), "%s", a->log_unit);
        snprintf(a->ai_alert.search, sizeof(a->ai_alert.search), "%s", a->search);
        snprintf(a->ai_alert.title, sizeof(a->ai_alert.title), tr("Alert: %s"), al->title);
        if (al->kind == A_FAILED) {
            snprintf(a->ai_alert.facts, sizeof(a->ai_alert.facts), "%s (%s)", al->title, al->detail);
            snprintf(a->ai_alert.question, sizeof(a->ai_alert.question), tr("Why did %s fail, and what should I check first?"), a->u[al->arg].name);
            a->log_pri = 0;
            snprintf(a->log_unit, sizeof(a->log_unit), "%s", a->u[al->arg].name);
        } else {
            snprintf(a->ai_alert.facts, sizeof(a->ai_alert.facts), "%s", al->title);
            snprintf(a->ai_alert.question, sizeof(a->ai_alert.question), "%s", tr("What do these errors mean, and which of them matter?"));
            a->log_pri = 2;
            a->log_unit[0] = 0;
        }
        a->log_time = 0;
        a->search[0] = 0;
        queue_log(a);
        snprintf(a->ai_alert.tag, sizeof(a->ai_alert.tag), "%d %d %s", a->log_pri, a->log_time, a->log_unit);
        msg(a, "%s", tr("Reading the journal ..."));
        return;
    }
    case A_UPDATES:
        if (a->apt.loaded) {                                            /* (apt's own list: the packages, not only their number) */
            ai_explain_updates(a);
            return;
        }
        snprintf(q, sizeof(q), "%s", tr("Should I install these now, is a restart needed afterwards, and what can go wrong?"));
        break;
    case A_REBOOT:
        snprintf(q, sizeof(q), "%s", tr("Why is a restart needed, and can it wait?"));
        break;
    case A_DISK: {
        const struct mount *m = al->arg >= 0 && al->arg < a->nmnt ? &a->mnt[al->arg] : NULL;
        if (m) {
            char tot[24], av[24];
            human_bytes((double)m->total, tot, sizeof(tot));
            human_bytes((double)m->avail, av, sizeof(av));
            snprintf(facts, sizeof(facts), tr("%s is nearly full: %s free of %s (device %s, %s)."), m->dir, av, tot, m->dev, m->type);
        }
        snprintf(q, sizeof(q), "%s", tr("What usually fills a disk like this, and what can I safely check or clean?"));
        break;
    }
    default:
        return;
    }
    char title[200];
    snprintf(title, sizeof(title), tr("Alert: %s"), al->title);
    ai_prepare(a, title, facts, q, false);
}

/* The journal of an alert has come: stage it, then put the Logs page's filters back (its list was read for the alert's: it is read again when it is opened). */
static void ai_alert_done(struct app *a)
{
    a->ai_alert.wait = false;
    char title[sizeof(a->ai_alert.title)], facts[sizeof(a->ai_alert.facts)], q[sizeof(a->ai_alert.question)];
    snprintf(title, sizeof(title), "%s", a->ai_alert.title);
    snprintf(facts, sizeof(facts), "%s", a->ai_alert.facts);
    snprintf(q, sizeof(q), "%s", a->ai_alert.question);
    a->msg[0] = 0;
    ai_prepare(a, title, facts, q, true);
    a->log_pri = a->ai_alert.pri;
    a->log_time = a->ai_alert.time;
    snprintf(a->log_unit, sizeof(a->log_unit), "%s", a->ai_alert.unit);
    snprintf(a->search, sizeof(a->search), "%s", a->ai_alert.search);
    log_free(a);
    free(a->lshown);
    a->lshown = NULL;
    a->nlshown = 0;
}

/* Writes the request (the body, and the config of curl that holds the key: both 0600 in the runtime folder) and queues curl. */
static void ai_send(struct app *a)
{
    if (a->ai.state == 2 || !a->ai.ctx[0])
        return;
    char key[260], q[400], conf_model[80] = "";
    const char *run = getenv("XDG_RUNTIME_DIR");
    ai_refresh(a);
    if (!a->ai.enabled || !aiconf_key_read(key, sizeof(key)))          /* (off, or no key: the page says so and where to change it) */
        return;
    a->ai.err[0] = 0;
    if (!run || !*run) {
        snprintf(a->ai.err, sizeof(a->ai.err), "%s", tr("There is no folder for the request (XDG_RUNTIME_DIR)."));
        a->ai.state = 4;
        explicit_bzero(key, sizeof(key));
        return;
    }
    srv_ai_redact(a->ai.question, q, sizeof(q));
    const char *model = getenv("MELLAGUI_AI_MODEL"), *url = getenv("MELLAGUI_AI_URL"), *curl = getenv("MELLAGUI_CURL");
    if (!(model && *model) && aiconf_get("model", conf_model, sizeof(conf_model)) && *conf_model)
        model = conf_model;
    char *body = srv_ai_body(model && *model ? model : SRV_AI_DEFAULT_MODEL, q, a->ai.ctx);
    ai_cleanup(a);
    snprintf(a->ai.body, sizeof(a->ai.body), "%s/mellagui-ai-%ld.json", run, (long)getpid());
    snprintf(a->ai.cfg, sizeof(a->ai.cfg), "%s/mellagui-ai-%ld.cfg", run, (long)getpid());
    char *cfg = body ? srv_ai_config(a->ai.body, key, url && *url ? url : SRV_AI_DEFAULT_URL) : NULL;
    bool ok = body && cfg && ai_write_private(a->ai.body, body, strlen(body)) && ai_write_private(a->ai.cfg, cfg, strlen(cfg));
    explicit_bzero(key, sizeof(key));
    if (cfg)
        explicit_bzero(cfg, strlen(cfg));
    free(cfg);
    free(body);
    if (!ok) {
        ai_cleanup(a);
        snprintf(a->ai.err, sizeof(a->ai.err), "%s", tr("The request could not be made ready."));
        a->ai.state = 4;
        return;
    }
    a->ai.state = 2;
    job_addv(a, J_AI, "ai", 100000, (const char *const[]){ curl && *curl ? curl : "curl", "-q", "-K", a->ai.cfg, NULL });
}

static void ai_cancel(struct app *a)
{
    if (a->ai.state == 2) {
        job_cancel(a, J_AI);
        ai_cleanup(a);
        a->ai.state = 1;
        return;
    }
    a->ai.state = 0;
    a->ai.focus = 0;
}

/* Text laid out in lines of at most `w` pixels (words are not cut); returns where the next thing goes. */
static int wrap_do(struct app *a, int x, int y, int w, const char *text, uint32_t col, bool draw)
{
    char line[820];
    size_t ll = 0;
    line[0] = 0;
    for (const char *p = text; *p;) {
        if (*p == '\n') {
            if (draw)
                wlwin_text(&a->win, x, y, line, 1, col, w);
            y += ROW_H;
            line[0] = 0;
            ll = 0;
            p++;
            continue;
        }
        const char *e = p;
        while (*e && *e != ' ' && *e != '\n')
            e++;
        size_t wl = LM_MIN((size_t)(e - p), 200);
        char word[210], trial[820];
        memcpy(word, p, wl);
        word[wl] = 0;
        snprintf(trial, sizeof(trial), "%s%s%s", line, ll ? " " : "", word);
        if (ll && text_w(trial) > w) {
            if (draw)
                wlwin_text(&a->win, x, y, line, 1, col, w);
            y += ROW_H;
            snprintf(line, sizeof(line), "%s", word);
        } else {
            snprintf(line, sizeof(line), "%s", trial);
        }
        ll = strlen(line);
        p += wl;
        while (*p == ' ')
            p++;
    }
    if (ll) {
        if (draw)
                wlwin_text(&a->win, x, y, line, 1, col, w);
        y += ROW_H;
    }
    return y;
}

static int wrap_paint(struct app *a, int x, int y, int w, const char *text, uint32_t col)
{
    return wrap_do(a, x, y, w, text, col, true);
}

/* A line of the answer that is a command to run: "sudo ...", "$ ...", or a known program first. `out` gets what is copied: without the "$ " and without a
 * trailing remark in brackets ("... (only if you decide ...)"). */
static bool ai_command_line(const char *line, char *out, size_t n)
{
    static const char *const known[] = { "journalctl", "systemctl", "ls", "lsusb", "lspci", "lsblk", "lsof", "cat", "grep", "df", "du", "apt", "apt-get", "dpkg",
                                         "ip", "ss", "ps", "top", "htop", "free", "find", "tail", "head", "dmesg", "networkctl", "nmcli", "ufw", "iptables",
                                         "nft", "docker", "chmod", "chown", "mount", "umount", "fsck", "smartctl", "ping", "curl", "ssh", "fail2ban-client",
                                         "last", "lastb", "who", "uname", "uptime", "timedatectl", "hostnamectl", "resolvectl", "less", "tee", "sort", "uniq" };
    while (*line == ' ' || *line == '\t')
        line++;
    const char *c = line;
    if (c[0] == '$' && c[1] == ' ')
        c += 2;
    else if (strncmp(c, "sudo ", 5)) {
        size_t wl = strcspn(c, " ");
        bool ok = false;
        for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++)
            ok |= strlen(known[i]) == wl && !strncmp(c, known[i], wl);
        if (!ok || !c[wl])
            return false;
    }
    snprintf(out, n, "%s", c);
    size_t l = strlen(out);
    while (l && (out[l - 1] == ' ' || out[l - 1] == '\r'))
        out[--l] = 0;
    if (l && out[l - 1] == ')') {
        char *open = strstr(out, " (");
        if (open && open > out) {
            *open = 0;
            l = (size_t)(open - out);
        }
    }
    return l > 0;
}

/* The answer: its lines, the commands in a box of their own that copies the command when it is pressed. */
static int ai_answer_paint(struct app *a, int x, int y, int cw)
{
    int idx = 0;
    for (const char *p = a->ai.answer; *p; idx++) {
        size_t l = strcspn(p, "\n");
        char line[820], cmd[820];
        snprintf(line, sizeof(line), "%.*s", (int)LM_MIN(l, sizeof(line) - 1), p);
        p += l + (p[l] ? 1 : 0);
        if (ai_command_line(line, cmd, sizeof(cmd))) {
            int h = wrap_do(a, 0, 0, cw - 24, line, COL_TEXT, false) + 8;
            wlwin_round_fill(&a->win, x, y, cw, h, 6, lm_theme.field);
            wrap_paint(a, x + 12, y + 4, cw - 24, line, COL_TEXT);
            add_hit(a, x, y, cw, h, H_AICOPY, idx, true);
            y += h + 4;
        } else {
            y = wrap_paint(a, x, y, cw, line, COL_TEXT);
            if (!line[0])
                y += ROW_H / 2;
        }
    }
    return y;
}

static void ai_copy(struct app *a, int idx)
{
    const char *p = a->ai.answer;
    char text[sizeof(a->ai.copied)];
    text[0] = 0;
    if (idx < 0) {
        snprintf(text, sizeof(text), "%s", p);
    } else {
        for (int i = 0; *p; i++) {
            size_t l = strcspn(p, "\n");
            if (i == idx) {
                char line[820];
                snprintf(line, sizeof(line), "%.*s", (int)LM_MIN(l, sizeof(line) - 1), p);
                if (!ai_command_line(line, text, sizeof(text)))
                    text[0] = 0;
                break;
            }
            p += l + (p[l] ? 1 : 0);
        }
    }
    if (!text[0])
        return;
    wlclip_copy(&a->clip, text);
    snprintf(a->ai.copied, sizeof(a->ai.copied), "%s", text);
    msg(a, "%s", idx < 0 ? tr("The answer is copied.") : tr("The command is copied."));
}

static void ai_field(struct app *a, int x, int y, int fw, int which, const char *buf, const char *hint)
{
    struct wlwin *w = &a->win;
    bool f = a->ai.focus == which;
    wlwin_round_fill(w, x, y, fw, 28, 8, f ? lm_mix_rgb(lm_theme.field, lm_theme.accent, 0.15) : lm_theme.field);
    if (!buf[0] && !f)
        wlwin_text(w, x + 10, y + 6, hint, 1, COL_DIM, fw - 20);
    else
        wltext_paint(w, x + 10, y + 6, fw - 20, buf, f, COL_TEXT, COL_SEL, COL_TEXT);
    add_hit(a, x, y, fw, 28, H_AIFIELD, which, true);
}

static int paint_ai(struct app *a, int y)
{
    struct wlwin *w = &a->win;
    int x = SIDE_W + PAD, cw = content_w(a);
    wlwin_text_bold(w, x, y, tr("Claude explains what the journal says"), 1, COL_BRIGHT, cw);
    y = wrap_paint(a, x, y + 30, cw, tr("It reads only the lines you choose. It cannot run anything or change anything on this machine."), COL_TEXT);
    y = wrap_paint(a, x, y, cw, tr("The lines go to api.anthropic.com when you press Send; addresses and names are blotted out first."), COL_DIM) + 14;
    if (a->ai.state == 3) {
        heading(a, x, y, cw, tr("Claude's answer"));
        pill(a, x + cw - text_w(tr("Copy all")) - 28, y - 6, tr("Copy all"), H_AICOPY, -1, true);
        y = ai_answer_paint(a, x, y + 34, cw) + 14;
    } else if (a->ai.state == 4) {
        heading(a, x, y, cw, tr("It did not work"));
        y = wrap_paint(a, x, y + 34, cw, a->ai.err, lm_theme.error) + 14;
    }
    bool ready = a->ai.enabled && a->ai.key_known;
    heading(a, x, y, cw, ready ? tr("On") : tr("Not ready"));
    y += 34;
    const char *why = !a->ai.enabled ? tr("The assistant is off. Turn it on, and give it an API key, in Settings > Assistant.")
                      : !a->ai.key_known ? tr("The assistant is on, but it has no API key yet. Give it one in Settings > Assistant.")
                                         : tr("The assistant is on and has its key (Settings > Assistant). Programs may ask it; this one only when you press Send.");
    if (ready) {
        y = wrap_paint(a, x, y, cw - 150, why, COL_DIM);
        pill(a, x + cw - text_w(tr("Settings")) - 28, y - ROW_H - 2, tr("Settings"), H_AISET, 0, true);
    } else {
        y = wrap_paint(a, x, y, cw, why, COL_TEXT);
        pill(a, x, y + 2, tr("Open Settings"), H_AISET, 0, true);
        y += 36;
    }
    y += 10;
    if (a->ai.state == 0) {
        y += 8;
        return wrap_paint(a, x, y, cw, tr("Nothing is chosen yet. Open Logs, choose what to look at (errors, one service, a time) and press Explain."), COL_DIM);
    }
    y += 6;
    heading(a, x, y, cw, tr("The question"));
    y += 34;
    char t[320];
    char nl[80], nm[80];
    snprintf(nl, sizeof(nl), trn("%d line", "%d lines", a->ai.lines), a->ai.lines);
    snprintf(nm, sizeof(nm), trn("%d address or name", "%d addresses or names", a->ai.marks), a->ai.marks);
    snprintf(t, sizeof(t), tr("%s: %s, %s blotted out"), a->ai.what, nl, nm);
    wlwin_text(w, x, y, t, 1, COL_TEXT, cw);
    y += ROW_H + 6;
    ai_field(a, x, y, cw, 2, a->ai.question, tr("Your own question (optional); the lines are explained without one"));
    y += 40;
    if (a->ai.state == 2) {
        wlwin_text(w, x, y + 4, tr("Asking Claude ..."), 1, COL_DIM, cw - 120);
        pill_colour(a, x + cw - text_w(tr("Stop")) - 28, y, tr("Stop"), lm_theme.btn_grey, lm_theme.btn_grey, H_AICANCEL, 0, true);
    } else {
        if (ready)
            x += pill(a, x, y, a->ai.state == 1 ? tr("Send to Claude") : tr("Ask again"), H_AISEND, 0, true) + 10;
        pill_colour(a, x, y, tr("Clear"), lm_theme.btn_grey, lm_theme.btn_grey, H_AICANCEL, 0, true);
        x = SIDE_W + PAD;
    }
    y += 44;
    heading(a, x, y, cw, tr("This is all that is sent"));
    y += 34;
    for (const char *p = a->ai.ctx; *p;) {
        size_t n = strcspn(p, "\n");
        if (y + 20 >= a->clip_top && y <= a->clip_bottom) {
            char line[400];
            snprintf(line, sizeof(line), "%.*s", (int)LM_MIN(n, sizeof(line) - 1), p);
            wlwin_text_cells(w, x, y + 2, line, 1, COL_DIM, cw);
        }
        y += 20;
        p += n + (p[n] ? 1 : 0);
    }
    return y;
}

static void paint_log_tools(struct app *a)
{
    struct wlwin *w = &a->win;
    int x = SIDE_W + PAD, y = HEAD_H + 6;
    wlwin_fill(w, SIDE_W, HEAD_H, w->bw - SIDE_W, TOOLS_H, COL_BG);
    static const char *const pri[] = { N_("All"), N_("Warnings"), N_("Errors") };
    static const char *const tim[] = { N_("This boot"), N_("Last hour"), N_("Today") };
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
    x += pill(a, x, y + 1, tr("Explain"), H_AIASK, 0, false) + 10;
    int sw = LM_MAX(w->bw - PAD - x, 120);
    wlwin_round_fill(w, x, y, sw, 28, 8, a->sfocus ? lm_mix_rgb(lm_theme.field, lm_theme.accent, 0.15) : lm_theme.field);
    if (!a->search[0] && !a->sfocus)
        wlwin_text(w, x + 10, y + 6, tr("Search (Ctrl+F)"), 1, COL_DIM, sw - 20);
    else
        wltext_paint(w, x + 10, y + 6, sw - 20, a->search, a->sfocus, COL_TEXT, COL_SEL, COL_TEXT);
    add_hit(a, x, y, sw, 28, H_SEARCH, 0, false);
}

static int paint_logs(struct app *a, int y)
{
    struct wlwin *w = &a->win;
    int x = SIDE_W + PAD, cw = content_w(a);
    if (!a->nlshown) {
        wlwin_text(w, x, y, a->log_loading ? tr("Reading the journal ...") : a->nlog ? tr("No line has that text.") : tr("The journal has no lines for this choice."), 1,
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
    snprintf(v, sizeof(v), tr("Processor   %d%% now"), a->nst ? a->st_cpu[a->nst - 1] : 0);
    heading(a, x, y, cw, v);
    y += 30;
    graph(a, x, y, cw, gh, c, NULL, a->nst, 100, lm_theme.accent, 0);
    y += gh + 18;
    snprintf(v, sizeof(v), tr("Memory   %d%% in use"), a->nst ? a->st_mem[a->nst - 1] : 0);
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
    snprintf(v, sizeof(v), tr("Network   in %s/s, out %s/s   (the top of the graph: %s/s)"), rx, tx, top);
    heading(a, x, y, cw, v);
    y += 30;
    graph(a, x, y, cw, gh, a->st_rx, a->st_tx, a->nst, mx, lm_theme.icon_files, lm_theme.warn);
    y += gh + 10;
    wlwin_text(w, x, y, tr("The last five minutes, one sample a second, while this window is open. In: the filled part; out: the line."), 1, COL_DIM, cw);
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
    snprintf(t, sizeof(t), tr("Show the system's own %s"), what);
    wlwin_text(w, x + 24, y + 1, t, 1, COL_TEXT, 0);
    add_hit(a, x, y, 24 + text_w(t), 20, H_SYSTEM, 0, true);
    return y + 30;
}

static int paint_users(struct app *a, int y)
{
    struct wlwin *w = &a->win;
    int x = SIDE_W + PAD, cw = content_w(a);
    y = system_toggle(a, x, y, "accounts");
    int pw = pill(a, x, y, tr("Add person"), H_UADD, 0, true);
    wlwin_text(w, x + pw + 14, y + 5, a->sess.state == SS_ON ? tr("Adds an account with a home folder") : tr("Adding and changing people is for the administrator"), 1,
               COL_DIM, cw - pw - 14);
    y += 40;
    int c1 = x, c2 = x + 160, c3 = x + 360, c4 = x + 430;
    wlwin_text(w, c1, y, tr("Name"), 1, COL_DIM, 0);
    wlwin_text(w, c2, y, tr("Full name"), 1, COL_DIM, 0);
    wlwin_text(w, c3, y, tr("UID"), 1, COL_DIM, 0);
    wlwin_text(w, c4, y, tr("Home and shell"), 1, COL_DIM, 0);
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
            int bw = text_w(tr("Administrator")) + 14;
            wlwin_round_fill(w, gx, y + 1, bw, 20, 10, lm_theme.accent);
            wlwin_text(w, gx + 7, y + 3, tr("Administrator"), 1, lm_theme.on_colour, 0);
            gx += bw + 10;
        }
        bool self = !strcmp(u->name, a->user), regular = u->uid >= SRV_UID_MIN && u->uid <= SRV_UID_MAX;
        int bx = x + cw;                                                /* the buttons, from the right */
        if (regular) {
            const char *adm = u->admin ? tr("Remove admin") : tr("Make admin");
            if (!self) {
                bx -= text_w(tr("Delete")) + 28;
                pill_colour(a, bx, y - 2, tr("Delete"), lm_theme.btn_red, lm_theme.btn_red_lit, H_UDEL, i, true);
                bx -= 8;
            }
            if (!(self && u->admin)) {
                bx -= text_w(adm) + 28;
                pill(a, bx, y - 2, adm, H_UADMIN, i, true);
                bx -= 8;
            }
            bx -= text_w(tr("Password")) + 28;
            pill(a, bx, y - 2, tr("Password"), H_UPASS, i, true);
            bx -= 12;
        }
        snprintf(t, sizeof(t), tr("Groups: %s%s"), u->groups[0] ? u->groups : "-", self ? tr("   (you)") : "");
        wlwin_text(w, gx, y + 3, t, 1, COL_DIM, bx - gx);
        y += ROW_H + 12;
        wlwin_fill(w, x, y - 3, cw, 1, lm_mix_rgb(COL_BG, COL_LINE, 0.7));
    }
    y += 10;
    wlwin_text(w, x, y, tr("Only people with their own number (1000 and up) can be changed here; you cannot delete yourself."), 1, COL_DIM, cw);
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
    int pw = pill(a, x, y, tr("Add group"), H_GADD, 0, true);
    wlwin_text(w, x + pw + 14, y + 5, a->sess.state == SS_ON ? tr("Members are chosen under Members") : tr("Adding and changing groups is for the administrator"), 1,
               COL_DIM, cw - pw - 14);
    y += 40;
    int c1 = x, c2 = x + 180, c3 = x + 260;
    wlwin_text(w, c1, y, tr("Group"), 1, COL_DIM, 0);
    wlwin_text(w, c2, y, tr("GID"), 1, COL_DIM, 0);
    wlwin_text(w, c3, y, tr("Members"), 1, COL_DIM, 0);
    y += ROW_H;
    wlwin_fill(w, x, y - 4, cw, 1, COL_LINE);
    for (int i = 0; i < a->ngroups; i++) {
        const struct group *g = &a->groups[i];
        if (!group_shown(a, g))
            continue;
        char t[600] = "";
        group_members(a, g, t, sizeof(t));
        bool listable = group_listable(g), own = g->gid >= SRV_UID_MIN && g->gid <= SRV_UID_MAX, open = listable && !strcmp(a->grp_open, g->name);
        int bx = x + cw;                                                /* the buttons, from the right */
        if (own) {
            bx -= text_w(tr("Delete")) + 28;
            pill_colour(a, bx, y, tr("Delete"), lm_theme.btn_red, lm_theme.btn_red_lit, H_GDEL, i, true);
            bx -= 8;
        }
        if (listable) {
            bx -= text_w(tr("Members")) + 28;
            pill_colour(a, bx, y, tr("Members"), open ? lm_theme.btn_green : lm_theme.btn_blue, open ? lm_theme.btn_green_lit : lm_theme.btn_blue_lit, H_GMEM, i, true);
            bx -= 8;
        }
        wlwin_text_bold(w, c1, y + 4, g->name, 1, COL_BRIGHT, c2 - c1 - 8);
        char gid[16];
        snprintf(gid, sizeof(gid), "%u", g->gid);
        wlwin_text(w, c2, y + 4, gid, 1, COL_TEXT, c3 - c2 - 8);
        wlwin_text(w, c3, y + 4, t[0] ? t : "-", 1, COL_DIM, bx - c3);
        y += ROW_H + 8;
        if (open) {                                                     /* everyone who can be one, a press puts them in or takes them out */
            int cx = c1 + 16, rowh = 30;
            wlwin_text(w, cx, y + 4, tr("Press a name to put the person in the group or take them out:"), 1, COL_DIM, cw - 16);
            y += ROW_H + 2;
            for (int k = 0; k < a->nusers; k++) {
                const struct user *u = &a->users[k];
                if (u->uid < SRV_UID_MIN || u->uid > SRV_UID_MAX)
                    continue;
                bool in = is_member(u, g), fixed = u->gid == g->gid;
                int cwid = text_w(u->name) + 40;
                if (cx + cwid > x + cw && cx > c1 + 16) {
                    cx = c1 + 16;
                    y += rowh;
                }
                uint32_t col = in ? (fixed ? COL_SEL : lm_theme.accent) : lm_theme.field;
                wlwin_round_fill(w, cx, y, cwid, 24, 12, hot(a, H_MEMBER, k) && !fixed ? lm_mix_rgb(col, 0xffffff, 0.2) : col);
                wlwin_text(w, cx + 12, y + 4, u->name, 1, in && !fixed ? lm_theme.on_colour : COL_TEXT, cwid - 24);
                if (in)
                    wlwin_text_bold(w, cx + cwid - 20, y + 3, "v", 1, in && !fixed ? lm_theme.on_colour : COL_DIM, 0);
                if (!fixed)
                    add_hit(a, cx, y, cwid, 24, H_MEMBER, k, true);
                cx += cwid + 8;
            }
            y += rowh + 6;
        }
        wlwin_fill(w, x, y - 2, cw, 1, lm_mix_rgb(COL_BG, COL_LINE, 0.5));
    }
    return y + ROW_H;
}

static const char *state_word(const struct unit *u)
{
    if (!u)
        return tr("not found");
    if (unit_failed(u))
        return tr("failed");
    if (!strcmp(u->active, "active"))
        return !strcmp(u->sub, "listening") ? tr("listening") : !strcmp(u->sub, "exited") ? tr("done") : tr("running");
    if (!strcmp(u->active, "activating"))
        return tr("starting");
    if (!strcmp(u->active, "deactivating"))
        return tr("stopping");
    return tr("stopped");
}

static int paint_net(struct app *a, int x, int y, int cw)
{
    struct wlwin *w = &a->win;
    heading(a, x, y, cw, tr("Address of this machine (IPv4)"));
    y += 32;
    if (a->sess.state != SS_ON) {
        wlwin_text(w, x, y + 4, tr("The address, the gateway and the DNS servers: for the administrator."), 1, COL_DIM, cw - 110);
        pill(a, x + cw - 90, y, tr("Log in"), H_LOGIN, 0, true);
        return y + 34;
    }
    char nm[6][24];
    int ni = net_ifs(a, nm, 6);
    if (a->net_state != 2) {
        bool bad = a->net_state == 3;
        wlwin_text(w, x, y, bad ? a->net_err : tr("Reading the settings ..."), 1, bad ? lm_theme.error : COL_DIM, cw);
        return y + ROW_H + 6;
    }
    if (!ni) {
        wlwin_text(w, x, y, tr("No wired interface (en*, eth*) here. Wi-Fi is set up in NetworkManager."), 1, COL_DIM, cw);
        return y + ROW_H + 6;
    }
    const char *names[6];
    int sel = -1;
    for (int i = 0; i < ni; i++) {
        names[i] = nm[i];
        if (!strcmp(names[i], a->n_if))
            sel = i;
    }
    wlwin_text(w, x, y + 6, tr("Interface"), 1, COL_DIM, 170);
    segmented(a, x + 180, y, names, ni, sel, H_NIF, true);
    y += 36;
    static const char *const modes[] = { N_("Automatic (DHCP)"), N_("Fixed address") };
    wlwin_text(w, x, y + 6, tr("Address from"), 1, COL_DIM, 170);
    segmented(a, x + 180, y, modes, 2, a->n_dhcp ? 0 : 1, H_NMODE, true);
    y += 36;
    static const char *const labels[] = { N_("Address / prefix"), N_("Gateway"), N_("DNS servers") };
    static const char *const hints[] = { "192.168.1.20/24", "192.168.1.1", "1.1.1.1, 9.9.9.9" };
    for (int i = 1; i <= 3; i++) {
        if (a->n_dhcp && i < 3)
            continue;
        char *buf;
        size_t max;
        net_field(a, i, &buf, &max);
        bool f = a->nfocus == i;
        wlwin_text(w, x, y + 6, a->n_dhcp ? tr("Own DNS servers") : labels[i - 1], 1, COL_DIM, 170);
        wlwin_round_fill(w, x + 180, y, 260, 28, 8, f ? lm_mix_rgb(lm_theme.field, lm_theme.accent, 0.15) : lm_theme.field);
        if (!buf[0] && !f)
            wlwin_text(w, x + 190, y + 6, a->n_dhcp ? tr("(the ones DHCP gives)") : hints[i - 1], 1, COL_DIM, 240);
        else
            wltext_paint(w, x + 190, y + 6, 240, buf, f, COL_TEXT, COL_SEL, COL_TEXT);
        add_hit(a, x + 180, y, 260, 28, H_NFIELD, i, true);
        y += 36;
    }
    y += 2;
    wlwin_text(w, x, y, tr("It takes effect at once. If you lose the connection, the old settings come back after 60 seconds unless you keep them."), 1, lm_theme.warn,
               cw);
    y += ROW_H + 4;
    if (net_differs(a))
        pill(a, x + 180, y, tr("Review the change"), H_NSAVE, 0, true);
    else
        wlwin_text(w, x + 180, y + 4, tr("Change something to review it."), 1, COL_DIM, cw - 180);
    return y + 34;
}

static int paint_fw(struct app *a, int x, int y, int cw)
{
    struct wlwin *w = &a->win;
    heading(a, x, y, cw, tr("Firewall (ufw)"));
    y += 32;
    if (!a->fw_files) {
        wlwin_text(w, x, y, tr("Reading ..."), 1, COL_DIM, cw);
        return y + ROW_H + 6;
    }
    static const char *const onoff[] = { N_("Off"), N_("On") };
    static const char *const pol[] = { N_("Deny"), N_("Allow"), N_("Reject") };
    int sin = !strcmp(a->fw_in, "allow") ? 1 : !strcmp(a->fw_in, "reject") ? 2 : 0, sout = !strcmp(a->fw_out, "allow") ? 1 : !strcmp(a->fw_out, "reject") ? 2 : 0;
    wlwin_text(w, x, y + 6, tr("Firewall"), 1, COL_DIM, 170);
    segmented(a, x + 180, y, onoff, 2, a->fw_on ? 1 : 0, H_FWON, true);
    if (!a->fw_on && a->fw_state == 2 && !fw_lets_ssh_in(a))
        wlwin_text(w, x + 180 + 130, y + 6, tr("No rule lets SSH in: turning it on may cut you off"), 1, lm_theme.warn, cw - 330);
    y += 36;
    wlwin_text(w, x, y + 6, tr("Incoming connections"), 1, COL_DIM, 170);
    segmented(a, x + 180, y, pol, 3, sin, H_FWIN, true);
    y += 36;
    wlwin_text(w, x, y + 6, tr("Outgoing connections"), 1, COL_DIM, 170);
    segmented(a, x + 180, y, pol, 3, sout, H_FWOUT, true);
    y += 42;
    if (a->sess.state != SS_ON) {
        wlwin_text(w, x, y + 4, tr("The rules, and changing anything: for the administrator."), 1, COL_DIM, cw - 110);
        pill(a, x + cw - 90, y, tr("Log in"), H_LOGIN, 0, true);
        return y + 34;
    }
    if (a->fw_state != 2) {
        bool bad = a->fw_state == 3;
        wlwin_text(w, x, y, bad ? a->fw_err : tr("Asking ufw ..."), 1, bad ? lm_theme.error : COL_DIM, cw);
        return y + ROW_H + 6;
    }
    heading(a, x, y, cw, tr("Rules"));
    y += 32;
    int shown = 0;
    for (int i = 0; i < a->fw.n; i++) {
        if (fw_hidden(a, i))
            continue;
        const struct srv_ufw_rule *r = &a->fw.r[i];
        bool allow = !strncmp(r->action, "ALLOW", 5), limit = !strncmp(r->action, "LIMIT", 5);
        wlwin_round_fill(w, x, y, cw, 32, 8, COL_CARD);
        wlwin_text_bold(w, x + 14, y + 8, r->to, 1, COL_BRIGHT, 230);
        wlwin_text_bold(w, x + 260, y + 8, r->action, 1, allow ? lm_theme.ok : limit ? lm_theme.warn : lm_theme.error, 110);
        wlwin_text(w, x + 380, y + 8, strcmp(r->from, "Anywhere") ? r->from : tr("from anywhere"), 1, COL_TEXT, cw - 380 - 100);
        pill_colour(a, x + cw - 88, y + 3, tr("Delete"), lm_theme.btn_red, lm_theme.btn_red_lit, H_FWDEL, i, true);
        y += 38;
        shown++;
    }
    if (!shown) {
        wlwin_text(w, x, y, tr("No rule. Everything follows the defaults above."), 1, COL_DIM, cw);
        y += ROW_H + 4;
    }
    y += 10;
    heading(a, x, y, cw, tr("New rule"));
    y += 34;
    static const char *const acts[] = { N_("Allow"), N_("Deny"), N_("Limit") };
    static const char *const protos[] = { "TCP", "UDP", N_("Both") };
    int ax = x + segmented(a, x, y, acts, 3, a->f_act, H_FWACT, true) + 10;
    segmented(a, ax, y, protos, 3, a->f_proto, H_FWPROTO, true);
    y += 38;
    for (int i = 1; i <= 2; i++) {
        char *buf;
        size_t max;
        fw_field(a, i, &buf, &max);
        bool f = a->ffocus == i;
        int fx = i == 1 ? x : x + 170, fwid = i == 1 ? 150 : 200;
        wlwin_round_fill(w, fx, y, fwid, 28, 8, f ? lm_mix_rgb(lm_theme.field, lm_theme.accent, 0.15) : lm_theme.field);
        if (!buf[0] && !f)
            wlwin_text(w, fx + 10, y + 6, i == 1 ? tr("Port (22 or 6000:6010)") : tr("From (everybody)"), 1, COL_DIM, fwid - 14);
        else
            wltext_paint(w, fx + 10, y + 6, fwid - 20, buf, f, COL_TEXT, COL_SEL, COL_TEXT);
        add_hit(a, fx, y, fwid, 28, H_FWFIELD, i, true);
    }
    pill(a, x + 390, y + 1, tr("Add rule"), H_FWADD, 0, true);
    y += 38;
    wlwin_text(w, x, y, tr("A rule that blocks, and every deletion, comes back after 60 seconds unless you keep it."), 1, COL_DIM, cw);
    return y + ROW_H + 6;
}

static int paint_form(struct app *a, int x, int y, int cw)
{
    struct wlwin *w = &a->win;
    char ver[8];
    const struct srv_form *spec = form_for(cur_entry(a), ver, sizeof(ver));
    if (!spec)
        return y;
    heading(a, x, y, cw, spec->title);
    y += 32;
    if (a->fm != spec || a->fm_state == 0) {
        wlwin_text(w, x, y, tr("Reading ..."), 1, COL_DIM, cw);
        return y + ROW_H + 6;
    }
    if (a->fm_state == 3) {
        wlwin_text(w, x, y, a->fm_err, 1, lm_theme.error, cw);
        return y + ROW_H + 6;
    }
    for (int i = 0; i < spec->nf; i++) {
        const struct srv_field *f = &spec->f[i];
        wlwin_text(w, x, y + 6, tr(f->label), 1, COL_DIM, 200);
        int cx = x + 210;
        if (f->kind == FK_BOOL || f->kind == FK_CHOICE) {
            char lab[4][24];
            const char *ptr[4];
            int n = fm_options(f, lab), sel = 0;
            for (int k = 0; k < n; k++) {
                ptr[k] = lab[k];
                if (k && !strcmp(lab[k], a->fm_v[i]))
                    sel = k;
            }
            int tw = segmented_arg(a, cx, y, ptr, n, sel, H_FMOPT, i * 8, true);
            if (!a->fm_v[i][0] && a->fm_now[i][0]) {
                char t[120];
                snprintf(t, sizeof(t), tr("now: %s"), a->fm_now[i]);
                wlwin_text(w, cx + tw + 8, y + 6, t, 1, COL_DIM, cw - 210 - tw - 8);
            }
        } else {
            bool foc = a->fm_focus == i + 1;
            wlwin_round_fill(w, cx, y, 220, 28, 8, foc ? lm_mix_rgb(lm_theme.field, lm_theme.accent, 0.15) : lm_theme.field);
            if (!a->fm_v[i][0] && !foc) {
                char t[120];
                snprintf(t, sizeof(t), a->fm_now[i][0] ? tr("now: %s") : tr("not set"), a->fm_now[i]);
                wlwin_text(w, cx + 10, y + 6, t, 1, COL_DIM, 200);
            } else {
                wltext_paint(w, cx + 10, y + 6, 200, a->fm_v[i], foc, COL_TEXT, COL_SEL, COL_TEXT);
            }
            add_hit(a, cx, y, 220, 28, H_FMFIELD, i, true);
            if (f->what[0])
                wlwin_text(w, cx + 230, y + 6, f->what, 1, COL_DIM, cw - 230 - 210);
        }
        y += 36;
    }
    y += 4;
    if (fm_differs(a))
        pill(a, x + 210, y, tr("Review the change"), H_FMSAVE, 0, true);
    else
        wlwin_text(w, x + 210, y + 4, tr("A field left empty is not touched: the system's own value stays."), 1, COL_DIM, cw - 210);
    return y + 34;
}

/* ---- Websites: the sites and modules of Apache ------------------------------------------------------------------------------- */

static bool is_web(const struct entry *e)
{
    return e && e->k && !strcmp(e->k->abbr, "Web") && !strcmp(e->units[e->primary], "apache2.service");
}

static int web_cmp(const void *x, const void *y)
{
    return strcmp(((const struct webitem *)x)->name, ((const struct webitem *)y)->name);
}

/* ServerName and DocumentRoot of a site's file (the first of each), and whether it speaks TLS. */
static void web_parse_site(const char *file, struct webitem *it)
{
    char buf[8192];
    if (slurp(file, buf, sizeof(buf)) < 0)
        return;
    it->ssl = strstr(buf, "SSLEngine") || strstr(buf, "SSLCertificateFile") || strstr(buf, ":443");
    for (char *l = strtok(buf, "\n"); l; l = strtok(NULL, "\n")) {
        while (*l == ' ' || *l == '\t')
            l++;
        char *dst = NULL;
        size_t dn = 0;
        if (!strncasecmp(l, "ServerName ", 11) && !it->server[0]) {
            dst = it->server;
            dn = sizeof(it->server);
            l += 11;
        } else if (!strncasecmp(l, "DocumentRoot ", 13) && !it->root[0]) {
            dst = it->root;
            dn = sizeof(it->root);
            l += 13;
        }
        if (dst) {
            while (*l == ' ' || *l == '"')
                l++;
            snprintf(dst, dn, "%.*s", (int)strcspn(l, " \t\r\""), l);
        }
    }
}

static int web_list(struct webitem *out, const char *dir, const char *ext, const char *enabled_dir, bool parse)
{
    int n = 0;
    char p[PATH_MAX];
    DIR *d = opendir(sys_path(dir, p, sizeof(p)));
    for (struct dirent *e; d && (e = readdir(d)) && n < MAX_WEB;) {
        size_t l = strlen(e->d_name), xl = strlen(ext);
        if (l <= xl || strcmp(e->d_name + l - xl, ext) || l - xl >= sizeof(out[0].name) || (!strcmp(ext, ".load") && !strncmp(e->d_name, "mpm_", 4)))
            continue;
        struct webitem *it = &out[n++];
        memset(it, 0, sizeof(*it));
        snprintf(it->name, sizeof(it->name), "%.*s", (int)(l - xl), e->d_name);
        char path[PATH_MAX], en[PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        snprintf(en, sizeof(en), "%s/%s", enabled_dir, e->d_name);
        it->on = exists(en);
        if (parse)
            web_parse_site(path, it);
    }
    if (d)
        closedir(d);
    qsort(out, (size_t)n, sizeof(out[0]), web_cmp);
    return n;
}

static void web_scan(struct app *a)
{
    a->nsite = web_list(a->site, "/etc/apache2/sites-available", ".conf", "/etc/apache2/sites-enabled", true);
    a->nmod = web_list(a->mod, "/etc/apache2/mods-available", ".load", "/etc/apache2/mods-enabled", false);
    a->web_scanned = true;
}

static bool web_shown(const struct app *a, const struct webitem *it)
{
    if (!a->web_filter[0])
        return true;
    return strcasestr(it->name, a->web_filter) || strcasestr(it->server, a->web_filter) || strcasestr(it->root, a->web_filter);
}

static void web_send(struct app *a, bool mod, const char *name, bool on)
{
    char cmd[200], undo[200], what[200], wu[200], wd[200];
    const char *kind = mod ? "module" : "site";
    snprintf(cmd, sizeof(cmd), "apache %s %s %s", mod ? "mod" : "site", on ? "enable" : "disable", name);
    snprintf(undo, sizeof(undo), "apache %s %s %s", mod ? "mod" : "site", on ? "disable" : "enable", name);
    snprintf(what, sizeof(what), on ? tr("Turned on the %s %s") : tr("Turned off the %s %s"), tr(kind), name);
    snprintf(wu, sizeof(wu), on ? tr("The %s %s is off again.") : tr("The %s %s is on again."), tr(kind), name);
    snprintf(wd, sizeof(wd), on ? tr("The %s %s is on.") : tr("The %s %s is off."), tr(kind), name);
    helper_step(a, T_ACCT, cmd, undo, what, wu, wd, NULL, 0);
}

/* A press on a switch: the administrator first; turning on goes at once, turning off asks (a site that goes off stops answering for its names). */
static void web_ask(struct app *a, bool mod, const char *name, bool on)
{
    if (a->action_busy)
        return;
    if (a->sess.state != SS_ON) {
        open_login(a, PEND_WEB, (mod ? 2 : 0) + (on ? 1 : 0), name);
        return;
    }
    if (on) {
        web_send(a, mod, name, true);
        return;
    }
    webop_none(a);
    a->webop.mod = mod;
    a->webop.on = on;
    snprintf(a->webop.name, sizeof(a->webop.name), "%s", name);
    a->confirm = C_WEB;
    a->card_hover = a->card_down = -1;
    a->sfocus = a->pfocus = a->wfocus = false;
}

static int paint_web(struct app *a, int x, int y, int cw)
{
    struct wlwin *w = &a->win;
    if (!a->web_scanned)
        return y;
    heading(a, x, y, cw, tr("Sites"));
    y += 32;
    int fw = cw - 130;
    wlwin_round_fill(w, x, y, fw, 28, 8, a->wfocus ? lm_mix_rgb(lm_theme.field, lm_theme.accent, 0.15) : lm_theme.field);
    if (!a->web_filter[0] && !a->wfocus)
        wlwin_text(w, x + 10, y + 6, tr("Search sites and modules"), 1, COL_DIM, fw - 20);
    else
        wltext_paint(w, x + 10, y + 6, fw - 20, a->web_filter, a->wfocus, COL_TEXT, COL_SEL, COL_TEXT);
    add_hit(a, x, y, fw, 28, H_WEBFILTER, 0, true);
    pill(a, x + cw - 118, y + 1, tr("New site"), H_WEBNEW, 0, true);
    y += 40;
    int shown = 0;
    for (int i = 0; i < a->nsite; i++) {
        const struct webitem *it = &a->site[i];
        if (!web_shown(a, it))
            continue;
        shown++;
        bool login = a->sess.state != SS_ON;
        wlwin_round_fill(w, x, y, cw, 44, 10, COL_CARD);
        wlwin_text_bold(w, x + 14, y + 5, it->name, 1, COL_BRIGHT, cw - 330);
        if (it->ssl)
            wlwin_text(w, x + 20 + text_w(it->name), y + 5, tr("TLS"), 1, lm_theme.ok, 0);
        char t[240];
        snprintf(t, sizeof(t), "%s%s%s", it->server[0] ? it->server : tr("(no ServerName)"), it->root[0] ? "   " : "", it->root);
        wlwin_text(w, x + 14, y + 24, t, 1, COL_DIM, cw - 330);
        int bx = x + cw - 54;
        draw_switch(a, bx, y + 12, 40, 20, it->on, hot(a, H_SITE, i));
        add_hit(a, bx, y + 12, 40, 20, H_SITE, i, true);
        bx -= 8;
        bx -= text_w(tr("Files")) + 28;
        if (it->root[0])
            pill_colour(a, bx, y + 9, tr("Files"), lm_theme.btn_grey, lm_theme.btn_grey_lit, H_WEBFILES, i, true);
        bx -= 8;
        bx -= text_w(tr("Edit")) + 28;
        pill_colour(a, bx, y + 9, tr("Edit"), lm_theme.btn_grey, lm_theme.btn_grey_lit, H_WEBEDIT, i, true);
        (void)login;
        y += 50;
    }
    if (!shown) {
        wlwin_text(w, x, y, a->nsite ? tr("No site has that text.") : tr("No site is set up yet: New site makes the first one."), 1, COL_DIM, cw);
        y += ROW_H + 4;
    }
    y += 6;
    bool open = a->web_mods_open || a->web_filter[0];
    if (!open) {
        char t[60];
        snprintf(t, sizeof(t), tr("Show the %d modules"), a->nmod);
        pill_colour(a, x, y, t, lm_theme.btn_grey, lm_theme.btn_grey_lit, H_WEBMODS, 0, true);
        return y + 40;
    }
    heading(a, x, y, cw, tr("Modules"));
    y += 34;
    int ms = 0;
    for (int i = 0; i < a->nmod; i++) {
        const struct webitem *it = &a->mod[i];
        if (!web_shown(a, it))
            continue;
        ms++;
        wlwin_text(w, x + 6, y + 3, it->name, 1, it->on ? COL_BRIGHT : COL_DIM, cw - 80);
        draw_switch(a, x + cw - 54, y, 40, 20, it->on, hot(a, H_MOD, i));
        add_hit(a, x + cw - 54, y, 40, 20, H_MOD, i, true);
        y += 26;
    }
    if (!ms) {
        wlwin_text(w, x, y, tr("No module has that text."), 1, COL_DIM, cw);
        y += ROW_H;
    }
    if (!a->web_filter[0])
        pill_colour(a, x, y + 6, tr("Hide the modules"), lm_theme.btn_grey, lm_theme.btn_grey_lit, H_WEBMODS, 0, true);
    return y + 44;
}

/* ---- File Sharing: the shared folders of Samba ------------------------------------------------------------------------------- */

#define SMB_CONF "/etc/samba/smb.conf"

static bool is_smb(const struct entry *e)
{
    if (!e || !e->k || strcmp(e->k->abbr, "SMB"))
        return false;
    for (int i = 0; i < e->nunits; i++)
        if (!strcmp(e->units[i], "smbd.service"))
            return true;
    return false;
}

/* What the page works on: the draft's text when it holds a change, else what the file held when the page was read. */
static const char *smb_text(const struct app *a, size_t *n)
{
    const struct srv_draft *d = srv_draft_find((struct srv_drafts *)&a->drafts, SMB_CONF);
    if (d && d->used && d->changed) {
        *n = d->nnow;
        return d->now ? d->now : "";
    }
    *n = a->smb_file ? a->smb_n : 0;
    return a->smb_file ? a->smb_file : "";
}

static void smb_parse(struct app *a)
{
    size_t n;
    const char *t = smb_text(a, &n);
    a->nsh = srv_smb_parse(t, n, a->sh, SRV_SMB_MAX);
}

static bool is_ctr(const struct entry *e)
{
    return e && e->k && !strcmp(e->k->abbr, "Box");
}

/* The containers of Docker and of LXD (`ctr list`: root, because Docker's socket is root's); asked once the administrator is in and again after every change. */
static void ctr_ask(struct app *a)
{
    if (srvsess_send(&a->sess, T_CTR, NULL, 0, "ctr list"))
        a->ctr_state = 1;
}

static bool is_mail(const struct entry *e)
{
    return e && e->k && !strcmp(e->k->abbr, "Mail") && has_unit(e, "postfix.service");
}

/* Postfix's queue (`mail list`: the administrator); asked once the administrator is in and again after every change. */
static void mail_ask(struct app *a)
{
    if (srvsess_send(&a->sess, T_MAILQ, NULL, 0, "mail list"))
        a->mq_state = 1;
}

static void mail_flush(struct app *a)
{
    if (a->sess.state != SS_ON) {
        open_login(a, PEND_MAIL, 0, "");
        return;
    }
    helper_step(a, T_ACCT, "mail flush", NULL, tr("Postfix is trying the queue again: look again in a moment"), "", "", NULL, 0);
}

static void mail_del_ask(struct app *a, const struct srv_mail *m)
{
    webop_none(a);
    a->webop.mail = true;
    snprintf(a->webop.name, sizeof(a->webop.name), "%s", m->id);
    a->confirm = C_WEB;
    a->card_hover = a->card_down = -1;
    a->sfocus = a->pfocus = a->wfocus = false;
}

static void mail_del(struct app *a, const char *id)
{
    char cmd[80], what[120];
    if (!srv_mail_id_ok(id))
        return;
    snprintf(cmd, sizeof(cmd), "mail del %s", id);
    snprintf(what, sizeof(what), tr("Took the letter %s out of the queue"), id);
    helper_step(a, T_ACCT, cmd, NULL, what, "", "", NULL, 0);
}

/* The newest lines of one's log (Docker: what it printed; LXD: the log of its last start); closed again with arg -1. */
static void ctr_log_open(struct app *a, const struct srv_ctr *c)
{
    if (a->ctr_log_wait)
        return;
    char key[96];
    snprintf(key, sizeof(key), "%s %s", c->engine, c->name);
    free(a->ctr_log);
    a->ctr_log = NULL;
    a->ctr_log_err[0] = 0;
    snprintf(a->ctr_log_for, sizeof(a->ctr_log_for), "%s", key);
    if (srvsess_send(&a->sess, T_CTRL, NULL, 0, "ctr logs %s %s", c->engine, c->name))
        a->ctr_log_wait = true;
    else
        msg(a, "%s", tr("The helper is busy: try again in a moment"));
}

/* Take one that is not running away: asked first (a card), and nothing takes it back. */
static void ctr_remove_ask(struct app *a, const struct srv_ctr *c)
{
    if (c->running) {
        msg(a, "%s", tr("Stop it first: a running one is not removed"));
        return;
    }
    webop_none(a);
    a->webop.ctr = true;
    snprintf(a->webop.name, sizeof(a->webop.name), "%.7s %.54s", c->engine, c->name);
    a->confirm = C_WEB;
    a->card_hover = a->card_down = -1;
    a->sfocus = a->pfocus = a->wfocus = false;
}

/* One image (by its id) or one volume of Docker: asked first (a card), never forced (Docker itself refuses what a container uses), nothing takes it back. */
static void dimg_remove_ask(struct app *a, bool image, int i)
{
    webop_none(a);
    a->webop.ctr = true;
    if (image)
        snprintf(a->webop.name, sizeof(a->webop.name), "image %.40s", a->dimg[i].id);
    else
        snprintf(a->webop.name, sizeof(a->webop.name), "volume %.50s", a->dvol[i].name);
    a->confirm = C_WEB;
    a->card_hover = a->card_down = -1;
    a->sfocus = a->pfocus = a->wfocus = false;
}

static void ctr_remove(struct app *a, const char *key)
{
    char eng[16], nm[64], cmd[120], what[160];
    if (sscanf(key, "%15s %63s", eng, nm) != 2)
        return;
    if (!strcmp(eng, "image") || !strcmp(eng, "volume")) {
        bool image = !strcmp(eng, "image");
        if (image ? !srv_ctr_id_ok(nm) : !srv_ctr_volume_ok(nm))
            return;
        snprintf(cmd, sizeof(cmd), "ctr %s %s", image ? "rmi" : "rmv", nm);
        snprintf(what, sizeof(what), image ? tr("Removed the image %s") : tr("Removed the volume %s"), nm);
        helper_step(a, T_ACCT, cmd, NULL, what, "", "", NULL, 0);
        return;
    }
    if (!srv_ctr_engine_ok(eng) || !srv_ctr_name_ok(nm))
        return;
    snprintf(cmd, sizeof(cmd), "ctr rm %s %s", eng, nm);
    snprintf(what, sizeof(what), tr("Removed %s"), nm);
    helper_step(a, T_ACCT, cmd, NULL, what, "", "", NULL, 0);
}

/* Start, stop or restart one: a step that Ctrl+Z takes back (start and stop are each other's undo; a restart has none). verb 0 start, 1 stop, 2 restart. */
static void ctr_act(struct app *a, const char *engine, const char *name, int verb)
{
    if (a->sess.state != SS_ON) {
        char who[100];
        snprintf(who, sizeof(who), "%.15s %.70s", engine, name);
        open_login(a, PEND_CTR, verb, who);
        return;
    }
    static const char *const V[] = { "start", "stop", "restart" }, *const P[] = { N_("Started"), N_("Stopped"), N_("Restarted") };
    char cmd[200], undo[200], what[200], wu[160], wd[160];
    if (!srv_ctr_engine_ok(engine) || !srv_ctr_name_ok(name) || verb < 0 || verb > 2)
        return;
    snprintf(cmd, sizeof(cmd), "ctr %s %s %s", V[verb], engine, name);
    snprintf(what, sizeof(what), "%s %s", tr(P[verb]), name);
    snprintf(undo, sizeof(undo), "ctr %s %s %s", verb == 0 ? "stop" : "start", engine, name);
    snprintf(wu, sizeof(wu), verb == 0 ? tr("%s is stopped again.") : tr("%s is started again."), name);
    snprintf(wd, sizeof(wd), verb == 0 ? tr("%s is started again.") : tr("%s is stopped again."), name);
    helper_step(a, T_ACCT, cmd, verb == 2 ? NULL : undo, what, verb == 2 ? "" : wu, verb == 2 ? "" : wd, NULL, 0);
}

/* One timer: verb 0 turns it on or off (whichever it is not: a step that Ctrl+Z takes back), 1 runs its service now (nothing to take back). */
static void timer_act(struct app *a, const char *unit, int verb)
{
    if (a->sess.state != SS_ON) {
        open_login(a, PEND_TIMER, verb, unit);
        return;
    }
    const struct srv_timer *t = NULL;
    for (int i = 0; i < a->ntm; i++)
        if (!strcmp(a->tm[i].unit, unit))
            t = &a->tm[i];
    if (!t || !srv_timer_ok(unit))
        return;
    char cmd[240], undo[240], what[240], wu[160], wd[160];
    if (verb == 1) {
        if (!srv_unit_ok(t->activates)) {
            msg(a, "%s", tr("This timer does not start a service this program may run"));
            return;
        }
        snprintf(cmd, sizeof(cmd), "unit restart %s", t->activates);
        snprintf(what, sizeof(what), tr("Started %s"), t->activates);
        helper_step(a, T_ACCT, cmd, NULL, what, "", "", NULL, 0);
        return;
    }
    if (t->enabled < 0) {
        msg(a, "%s", tr("This timer is part of the system (or masked): it is left alone"));
        return;
    }
    bool on = t->enabled == 0;
    snprintf(cmd, sizeof(cmd), "unit %s %s", on ? "enable" : "disable", unit);
    snprintf(undo, sizeof(undo), "unit %s %s", on ? "disable" : "enable", unit);
    snprintf(what, sizeof(what), on ? tr("Turned on %s") : tr("Turned off %s"), unit);
    snprintf(wu, sizeof(wu), on ? tr("%s is turned off again.") : tr("%s is turned on again."), unit);
    snprintf(wd, sizeof(wd), on ? tr("%s is turned on again.") : tr("%s is turned off again."), unit);
    helper_step(a, T_ACCT, cmd, undo, what, wu, wd, NULL, 0);
}

/* The names that have a Samba password (root only: pdbedit -L); asked once the administrator is in and again after every change. */
static void smbu_ask(struct app *a)
{
    if (srvsess_send(&a->sess, T_SMBU, NULL, 0, "smbuser list"))
        a->smbu_state = 1;
}

static void smb_scan(struct app *a)
{
    free(a->smb_file);
    a->smb_file = NULL;
    a->smb_n = 0;
    a->smb_there = exists(SMB_CONF);
    if (a->smb_there)
        a->smb_file = file_text(SMB_CONF, &a->smb_n);
    a->smb_scanned = true;
    smb_parse(a);
}

/* The new text becomes the draft of smb.conf (it is ours now: freed here); the Changes page shows what is different. */
static bool smb_put(struct app *a, char *text, size_t n)
{
    if (!text)
        return false;
    struct srv_draft *d = srv_draft_open(&a->drafts, SMB_CONF, a->smb_file ? a->smb_file : "", a->smb_file ? a->smb_n : 0, a->smb_there);
    bool ok = d && srv_draft_set(d, text, n);
    free(text);
    changes_refresh(a);
    smb_parse(a);
    a->win.redraw = true;
    return ok;
}

static bool smb_key(struct app *a, const char *share, const char *key, const char *value)
{
    size_t n, len = 0;
    const char *t = smb_text(a, &n);
    char *o = srv_smb_set(t, n, share, key, value, &len);
    return smb_put(a, o, len);
}

static void smb_remove(struct app *a, const char *name)
{
    size_t n, len = 0;
    const char *t = smb_text(a, &n);
    char *o = srv_smb_remove(t, n, name, &len);
    if (smb_put(a, o, len))
        msg(a, tr("%s is taken out: look under Changes before applying"), name);
}

static const struct srv_smb_share *smb_find(const struct app *a, const char *name)
{
    for (int i = 0; i < a->nsh; i++)
        if (!strcasecmp(a->sh[i].name, name))
            return &a->sh[i];
    return NULL;
}

/* The card of a new or an existing share was answered: NULL when the change is made, else what is wrong with the fields. */
static const char *smb_submit(struct app *a)
{
    bool fresh = a->acct.act == ACT_NEWSHARE;
    const char *name = fresh ? a->acct.f[0] : a->acct.name, *path = fresh ? a->acct.f[1] : a->acct.f[0];
    const char *comment = fresh ? "" : a->acct.f[1], *users = a->acct.f[2];
    if (fresh && !srv_smb_name_ok(name))
        return tr("A name: letters, digits, . _ - (not homes, global, printers)");
    if (fresh && smb_find(a, name))
        return tr("There is a share of that name already");
    if (!srv_smb_path_ok(path))
        return tr("The folder: a full path like /srv/samba/photos");
    if (!is_dir(path))
        return tr("That folder is not there: make it first (the file manager does)");
    if (!srv_smb_comment_ok(comment))
        return tr("The comment may not hold ; # [ ] = and is at most 80 letters");
    if (!srv_smb_users_ok(users))
        return tr("People: names of the system, blank separated (@name for a group)");
    size_t n, len = 0;
    const char *t = smb_text(a, &n);
    if (fresh) {
        struct srv_smb_share s;
        memset(&s, 0, sizeof(s));
        snprintf(s.name, sizeof(s.name), "%.47s", name);
        snprintf(s.path, sizeof(s.path), "%s", path);
        snprintf(s.users, sizeof(s.users), "%.159s", users);
        s.ro = 1;
        s.guest = 0;
        char *o = srv_smb_add(t, n, &s, &len);
        if (!smb_put(a, o, len))
            return tr("No copy could be made");
    } else {
        const char *keys[3] = { "path", "comment", "valid users" }, *vals[3] = { path, comment[0] ? comment : NULL, users[0] ? users : NULL };
        for (int i = 0; i < 3; i++) {
            if (!smb_key(a, name, keys[i], vals[i]))
                return tr("No copy could be made");
        }
    }
    msg(a, "%s", fresh ? tr("The new share waits under Changes: look at it, then apply") : tr("The change waits under Changes: look at it, then apply"));
    return NULL;
}

static void smb_open_edit(struct app *a, int i)
{
    if (i < 0 || i >= a->nsh)
        return;
    const struct srv_smb_share *s = &a->sh[i];
    acct_open_card(a, ACT_EDITSHARE, s->name);
    snprintf(a->acct.f[0], sizeof(a->acct.f[0]), "%s", s->path);
    snprintf(a->acct.f[1], sizeof(a->acct.f[1]), "%s", s->comment);
    snprintf(a->acct.f[2], sizeof(a->acct.f[2]), "%s", s->users);
}

static int smb_changes(const struct app *a)
{
    const struct srv_draft *d = srv_draft_find((struct srv_drafts *)&a->drafts, SMB_CONF);
    return d && d->used && d->changed;
}

/* ---- File Sharing: the NFS exports (/etc/exports) ---------------------------------------------------------------------------- */

#define NFS_CONF "/etc/exports"

static bool has_unit(const struct entry *e, const char *unit)
{
    for (int i = 0; e && i < e->nunits; i++)
        if (!strcmp(e->units[i], unit))
            return true;
    return false;
}

static bool is_nfs(const struct entry *e)
{
    return e && e->k && !strcmp(e->k->abbr, "SMB") && has_unit(e, "nfs-server.service");
}

static const char *nfs_text(const struct app *a, size_t *n)
{
    const struct srv_draft *d = srv_draft_find((struct srv_drafts *)&a->drafts, NFS_CONF);
    if (d && d->used && d->changed) {
        *n = d->nnow;
        return d->now ? d->now : "";
    }
    *n = a->nfs_file ? a->nfs_n : 0;
    return a->nfs_file ? a->nfs_file : "";
}

static void nfs_parse(struct app *a)
{
    size_t n;
    const char *t = nfs_text(a, &n);
    a->nnx = srv_nfs_parse(t, n, a->nx, SRV_NFS_MAX);
}

static void nfs_scan(struct app *a)
{
    free(a->nfs_file);
    a->nfs_file = NULL;
    a->nfs_n = 0;
    a->nfs_there = exists(NFS_CONF);
    if (a->nfs_there)
        a->nfs_file = file_text(NFS_CONF, &a->nfs_n);
    a->nfs_scanned = true;
    nfs_parse(a);
}

static int nfs_changes(const struct app *a)
{
    const struct srv_draft *d = srv_draft_find((struct srv_drafts *)&a->drafts, NFS_CONF);
    return d && d->used && d->changed;
}

static bool nfs_put(struct app *a, char *text, size_t n)
{
    if (!text)
        return false;
    struct srv_draft *d = srv_draft_open(&a->drafts, NFS_CONF, a->nfs_file ? a->nfs_file : "", a->nfs_file ? a->nfs_n : 0, a->nfs_there);
    bool ok = d && srv_draft_set(d, text, n);
    free(text);
    changes_refresh(a);
    nfs_parse(a);
    a->win.redraw = true;
    return ok;
}

static void nfs_set_ro(struct app *a, int lineno, bool ro)
{
    size_t n, len = 0;
    const char *t = nfs_text(a, &n);
    char *o = srv_nfs_set_ro(t, n, lineno, ro, &len);                   /* (len is set by the call: not an argument of the same line) */
    nfs_put(a, o, len);
}

static void nfs_remove(struct app *a, int lineno)
{
    size_t n, len = 0;
    const char *t = nfs_text(a, &n);
    char *o = srv_nfs_remove(t, n, lineno, &len);
    if (nfs_put(a, o, len))
        msg(a, "%s", tr("The export is taken out: look under Changes before applying"));
}

static const struct srv_nfs_export *nfs_find(const struct app *a, const char *path)
{
    for (int i = 0; i < a->nnx; i++)
        if (!strcmp(a->nx[i].path, path))
            return &a->nx[i];
    return NULL;
}

/* The card of a new or an existing export was answered: NULL when the change is made, else what is wrong with the fields. */
static const char *nfs_submit(struct app *a)
{
    bool fresh = a->acct.act == ACT_NEWEXPORT;
    const char *path = a->acct.f[0], *who = a->acct.f[1];
    if (!srv_nfs_path_ok(path))
        return tr("The folder: a full path like /srv/nfs/photos");
    if (!is_dir(path))
        return tr("That folder is not there: make it first (the file manager does)");
    if (!srv_nfs_who_ok(who))
        return tr("Who: names, addresses or networks (192.168.1.0/24), blank separated, options in brackets");
    const struct srv_nfs_export *same = nfs_find(a, path);
    if (fresh && same)
        return tr("That folder is exported already");
    size_t n, len = 0;
    const char *t = nfs_text(a, &n);
    char *o = fresh ? srv_nfs_add(t, n, path, who, &len) : srv_nfs_set(t, n, atoi(a->acct.name), path, who, &len);
    if (!nfs_put(a, o, len))
        return tr("No copy could be made");
    msg(a, "%s", tr("The change waits under Changes: look at it, then apply"));
    return NULL;
}

static void nfs_open_edit(struct app *a, int i)
{
    if (i < 0 || i >= a->nnx)
        return;
    acct_open_card(a, ACT_EDITEXPORT, "");
    snprintf(a->acct.name, sizeof(a->acct.name), "%d", a->nx[i].lineno);       /* (the line of the file: the card's title shows the folder) */
    snprintf(a->acct.f[0], sizeof(a->acct.f[0]), "%s", a->nx[i].path);
    snprintf(a->acct.f[1], sizeof(a->acct.f[1]), "%s", a->nx[i].who);
}

static int paint_nfs(struct app *a, int x, int y, int cw)
{
    struct wlwin *w = &a->win;
    heading(a, x, y, cw, tr("NFS exports (Linux and Unix computers)"));
    y += 32;
    if (!a->nfs_scanned)
        return y;
    int bx = x;
    bx += pill(a, bx, y, tr("New export"), H_NFSNEW, 0, true) + 10;
    if (nfs_changes(a))
        pill_colour(a, bx, y, tr("Review the changes"), lm_theme.btn_green, lm_theme.btn_green_lit, H_NFSREVIEW, 0, true);
    y += 42;
    for (int i = 0; i < a->nnx; i++) {
        const struct srv_nfs_export *e = &a->nx[i];
        wlwin_round_fill(w, x, y, cw, 78, 10, COL_CARD);
        wlwin_text_bold(w, x + 14, y + 6, e->path, 1, COL_BRIGHT, cw - 28);
        char t[300];
        snprintf(t, sizeof(t), "for: %s", e->who[0] ? e->who : "nobody");
        wlwin_text(w, x + 14, y + 26, t, 1, COL_DIM, cw - 28);
        static const char *const rw[] = { N_("Read only"), N_("Read and write") };
        int sx = x + 14, sy = y + 46;
        segmented_arg(a, sx, sy, rw, 2, e->ro == 1 ? 0 : e->ro == 0 ? 1 : -1, H_NFSRO, i * 2, true);
        int rx = x + cw - 14;
        rx -= text_w(tr("Remove")) + 28;
        pill_colour(a, rx, sy, tr("Remove"), lm_theme.btn_red, lm_theme.btn_red_lit, H_NFSDEL, i, true);
        rx -= 8 + text_w(tr("Details")) + 28;
        pill_colour(a, rx, sy, tr("Details"), lm_theme.btn_grey, lm_theme.btn_grey_lit, H_NFSEDIT, i, true);
        rx -= 8 + text_w(tr("Folder")) + 28;
        pill_colour(a, rx, sy, tr("Folder"), lm_theme.btn_grey, lm_theme.btn_grey_lit, H_NFSFILES, i, true);
        y += 86;
    }
    if (!a->nnx) {
        wlwin_text(w, x, y, tr("No folder is exported yet: New export makes the first one."), 1, COL_DIM, cw);
        y += ROW_H + 4;
    }
    wlwin_text(w, x, y, tr("Only the computers named for an export may use it. A change waits under Changes until you apply it (exportfs -ra)."), 1, COL_DIM, cw);
    return y + ROW_H + 10;
}

static int paint_smb(struct app *a, int x, int y, int cw)
{
    struct wlwin *w = &a->win;
    heading(a, x, y, cw, tr("Shared folders (Windows, macOS and Linux: Samba)"));
    y += 32;
    if (!a->smb_scanned)
        return y;
    if (!a->smb_there) {
        wlwin_text(w, x, y, tr("There is no /etc/samba/smb.conf: the file sharing is not set up here."), 1, COL_DIM, cw);
        return y + ROW_H + 6;
    }
    int bx = x;
    bx += pill(a, bx, y, tr("New share"), H_SHNEW, 0, true) + 10;
    if (smb_changes(a))
        pill_colour(a, bx, y, tr("Review the changes"), lm_theme.btn_green, lm_theme.btn_green_lit, H_SHREVIEW, 0, true);
    y += 42;
    for (int i = 0; i < a->nsh; i++) {
        const struct srv_smb_share *s = &a->sh[i];
        bool home = !strcasecmp(s->name, "homes");
        wlwin_round_fill(w, x, y, cw, 78, 10, COL_CARD);
        wlwin_text_bold(w, x + 14, y + 6, home ? tr("homes (everybody's own folder)") : s->name, 1, COL_BRIGHT, cw - 28);
        if (s->comment[0])
            wlwin_text(w, x + 24 + text_w(s->name), y + 6, s->comment, 1, COL_DIM, cw - 60 - text_w(s->name));
        char t[420];
        snprintf(t, sizeof(t), "%s%s%s", s->path[0] ? s->path : (home ? tr("the home folders") : tr("(no folder)")), s->users[0] ? "   for: " : tr("   for: anybody who logs in"), s->users);
        wlwin_text(w, x + 14, y + 26, t, 1, COL_DIM, cw - 28);
        static const char *const rw[] = { N_("Read only"), N_("Read and write") };
        int sx = x + 14, sy = y + 46;
        sx += segmented_arg(a, sx, sy, rw, 2, s->ro == 0 ? 1 : 0, H_SHRO, i * 2, true) + 18;
        wlwin_text(w, sx, sy + 6, tr("Guests"), 1, COL_DIM, 0);
        sx += text_w(tr("Guests")) + 10;
        draw_switch(a, sx, sy + 4, 40, 20, s->guest == 1, hot(a, H_SHGUEST, i));
        add_hit(a, sx, sy + 4, 40, 20, H_SHGUEST, i, true);
        int rx = x + cw - 14;
        rx -= text_w(tr("Remove")) + 28;
        pill_colour(a, rx, sy, tr("Remove"), lm_theme.btn_red, lm_theme.btn_red_lit, H_SHDEL, i, true);
        rx -= 8 + text_w(tr("Details")) + 28;
        pill_colour(a, rx, sy, tr("Details"), lm_theme.btn_grey, lm_theme.btn_grey_lit, H_SHEDIT, i, true);
        if (s->path[0]) {
            rx -= 8 + text_w(tr("Folder")) + 28;
            pill_colour(a, rx, sy, tr("Folder"), lm_theme.btn_grey, lm_theme.btn_grey_lit, H_SHFILES, i, true);
        }
        y += 86;
    }
    if (!a->nsh) {
        wlwin_text(w, x, y, tr("No folder is shared yet: New share makes the first one."), 1, COL_DIM, cw);
        y += ROW_H + 4;
    }
    if (a->nsh)
        wlwin_text(w, x, y, tr("A change waits under Changes until you apply it."), 1, COL_DIM, cw);
    y += ROW_H + 10;
    heading(a, x, y, cw, tr("Who may open them (Samba passwords)"));
    y += 32;
    if (a->sess.state != SS_ON) {
        wlwin_text(w, x, y + 4, tr("Samba keeps its own passwords. Setting them is for the administrator."), 1, COL_DIM, cw - 110);
        pill(a, x + cw - 90, y, tr("Log in"), H_LOGIN, 0, true);
        return y + 40;
    }
    if (a->smbu_state != 2) {
        wlwin_text(w, x, y, a->smbu_state == 3 ? a->smbu_err : tr("Asking Samba ..."), 1, a->smbu_state == 3 ? lm_theme.error : COL_DIM, cw);
        return y + ROW_H + 10;
    }
    pill(a, x, y, tr("Add a person"), H_SMBADD, 0, !a->action_busy);
    y += 42;
    for (int i = 0; i < a->nsmbu; i++) {
        wlwin_round_fill(w, x, y, cw, 44, 10, COL_CARD);
        wlwin_text_bold(w, x + 14, y + 12, a->smbu[i], 1, COL_BRIGHT, cw / 2);
        int rx = x + cw - 14 - text_w(tr("Take out")) - 28;
        pill_colour(a, rx, y + 8, tr("Take out"), lm_theme.btn_red, lm_theme.btn_red_lit, H_SMBDEL, i, !a->action_busy);
        rx -= 8 + text_w(tr("New password")) + 28;
        pill_colour(a, rx, y + 8, tr("New password"), lm_theme.btn_grey, lm_theme.btn_grey_lit, H_SMBPASS, i, !a->action_busy);
        y += 52;
    }
    if (!a->nsmbu) {
        wlwin_text(w, x, y, tr("Nobody has a Samba password yet: only guests can open a folder that lets them."), 1, COL_DIM, cw);
        y += ROW_H + 4;
    }
    return y + 10;
}

/* The Storage tab's drives: each disk with what lies on it, and its health when asked. Returns the next y. */
static int paint_drives(struct app *a, int x, int y, int cw)
{
    struct wlwin *w = &a->win;
    heading(a, x, y, cw, tr("Drives"));
    y += 34;
    if (a->blk_state != 2) {
        wlwin_text(w, x, y, a->blk_state == 3 ? a->blk_err : tr("Looking ..."), 1, a->blk_state == 3 ? lm_theme.error : COL_DIM, cw);
        return y + ROW_H + 16;
    }
    int shown = 0;
    unsigned long long free_bytes = 0;
    for (int i = 0; i < a->nblk; i++) {
        const struct srv_blk *d = &a->blk[i];
        if (d->depth != 0 || strcmp(d->type, "disk"))
            continue;
        shown++;
        int rows = 0;
        for (int j = i + 1; j < a->nblk && a->blk[j].depth > 0; j++)
            rows++;
        const struct srv_blk *sm_blk = d;
        int si = -1;
        for (int k = 0; k < a->nsmart; k++)
            if (!strcmp(a->smart[k].dev, sm_blk->name))
                si = k;
        int prow = 0;                                                   /* the height of the partition rows: a row with buttons is taller */
        for (int j = i + 1; j < a->nblk && a->blk[j].depth > 0; j++)
            prow += blk_mountable(&a->blk[j]) || blk_formattable(&a->blk[j]) ? 34 : ROW_H - 2;
        (void)rows;
        bool has_test = si >= 0 && !a->smart[si].err[0] && a->smart[si].s.selftest[0];
        bool has_parts = false, tfree = blk_table_free(a, i, &has_parts, &free_bytes);
        int ch = 12 + ROW_H + 6 + (si >= 0 ? ROW_H + 4 : 0) + (has_test ? ROW_H + 4 : 0) + (tfree ? 34 : 0) + prow + 10;
        wlwin_round_fill(w, x, y, cw, ch, 12, COL_CARD);
        char sz[24], t[300];
        human_bytes((double)d->size, sz, sizeof(sz));
        const char *kind = !strncmp(d->name, "nvme", 4) ? tr("NVMe SSD") : d->rm ? tr("Removable") : d->rota ? tr("Hard disk") : "SSD";
        wlwin_text_bold(w, x + 14, y + 10, d->name, 1, COL_BRIGHT, 120);
        snprintf(t, sizeof(t), "%s   %s   %s%s", d->model[0] ? d->model : tr("(no name)"), sz, kind, d->ro ? tr("   read only") : "");
        wlwin_text(w, x + 14 + text_w(d->name) + 14, y + 10, t, 1, COL_DIM, cw - 200 - text_w(d->name));
        bool asking = a->smart_for[0] != 0;
        pill_colour(a, x + cw - 14 - text_w(asking && !strcmp(a->smart_for, d->name) ? tr("Asking ...") : tr("Health")) - 28, y + 6,
                    asking && !strcmp(a->smart_for, d->name) ? tr("Asking ...") : tr("Health"), lm_theme.btn_grey, lm_theme.btn_grey_lit, H_DISKHEALTH, i, !asking);
        pill_colour(a, x + cw - 14 - text_w(asking && !strcmp(a->smart_for, d->name) ? tr("Asking ...") : tr("Health")) - 28 - 8 - text_w(tr("Self test")) - 28, y + 6, tr("Self test"),
                    lm_theme.btn_grey, lm_theme.btn_grey_lit, H_DISKTEST, i, !a->action_busy && !asking);
        int ly = y + 12 + ROW_H + 6;
        if (si >= 0) {
            const struct srv_smart *sm = &a->smart[si].s;
            if (a->smart[si].err[0]) {
                wlwin_text(w, x + 14, ly, a->smart[si].err, 1, lm_theme.error, cw - 28);
            } else {
                int n = snprintf(t, sizeof(t), tr("Health: %s"), sm->health[0] ? sm->health : tr("not said"));
                if (sm->temp_c >= 0)
                    n += snprintf(t + n, sizeof(t) - (size_t)n, "   %d C", sm->temp_c);
                if (sm->hours >= 0)
                    n += snprintf(t + n, sizeof(t) - (size_t)n, tr("   %lld hours on"), sm->hours);
                if (sm->used_pct >= 0)
                    n += snprintf(t + n, sizeof(t) - (size_t)n, "   %d%% worn", sm->used_pct);
                if (sm->realloc >= 0)
                    n += snprintf(t + n, sizeof(t) - (size_t)n, "   %lld reallocated", sm->realloc);
                if (sm->pending >= 0)
                    snprintf(t + n, sizeof(t) - (size_t)n, "   %lld pending", sm->pending);
                bool bad = !strcmp(sm->health, "FAILED") || sm->realloc > 0 || sm->pending > 0;
                wlwin_text(w, x + 14, ly, t, 1, bad ? lm_theme.error : sm->health[0] ? COL_TEXT : COL_DIM, cw - 28);
            }
            ly += ROW_H + 4;
            if (has_test) {
                const struct srv_smart *st = &a->smart[si].s;
                char ago[48] = "";
                if (st->selftest_hours >= 0 && st->hours >= st->selftest_hours) {
                    if (st->hours == st->selftest_hours)
                        snprintf(ago, sizeof(ago), tr("   (just now)"));
                    else
                        snprintf(ago, sizeof(ago), tr("   (%lld h ago)"), st->hours - st->selftest_hours);
                }
                snprintf(t, sizeof(t), tr("Last self test: %s%s"), st->selftest, ago);
                bool bad = !st->selftest_running && !strstr(st->selftest, "Completed without error");
                wlwin_text(w, x + 14, ly, t, 1, bad ? lm_theme.error : st->selftest_running ? lm_theme.warn : COL_TEXT, cw - 28);
                ly += ROW_H + 4;
            }
        }
        if (tfree) {                                                    /* nothing of the disk is mounted: its table may be changed */
            char fs[24];
            human_bytes((double)free_bytes, fs, sizeof(fs));
            snprintf(t, sizeof(t), has_parts ? tr("Not in a partition: about %s") : tr("No partitions: about %s"), fs);
            int px = x + cw - 14 - text_w(tr("New partition")) - 28;
            pill_colour(a, px, ly - 3, tr("New partition"), lm_theme.btn_blue, lm_theme.btn_blue_lit, H_DISKNEWPART, i, !a->action_busy);
            int lx = px;
            if (!has_parts) {
                lx = px - 8 - text_w(tr("New table")) - 28;
                pill_colour(a, lx, ly - 3, tr("New table"), lm_theme.btn_red, lm_theme.btn_red_lit, H_DISKTABLE, i, !a->action_busy);
            }
            wlwin_text(w, x + 14, ly + 3, t, 1, COL_DIM, lx - x - 24);
            ly += 34;
        }
        for (int j = i + 1; j < a->nblk && a->blk[j].depth > 0; j++) {
            const struct srv_blk *p = &a->blk[j];
            char ps[24];
            human_bytes((double)p->size, ps, sizeof(ps));
            snprintf(t, sizeof(t), "%s   %s   %s%s%s   %s%s", p->name, ps, p->fstype[0] ? p->fstype : p->type, p->label[0] ? "   " : "", p->label,
                     p->nmount ? p->mount : tr("not mounted"), p->nmount > 1 ? " ..." : "");
            int tx = x + 14 + 18 * (p->depth > 0 ? p->depth - 1 : 0) + 8;
            if (!blk_mountable(p)) {
                if (blk_formattable(p)) {
                    int fx = x + cw - 14 - text_w(tr("Format")) - 28;
                    pill_colour(a, fx, ly - 3, tr("Format"), lm_theme.btn_red, lm_theme.btn_red_lit, H_DISKFMT, j, !a->action_busy);
                    if (blk_deletable(a, j)) {
                        fx -= 8 + text_w(tr("Delete")) + 28;
                        pill_colour(a, fx, ly - 3, tr("Delete"), lm_theme.btn_red, lm_theme.btn_red_lit, H_DISKDELPART, j, !a->action_busy);
                    }
                    wlwin_text(w, tx, ly + 3, t, 1, COL_DIM, fx - tx - 10);
                    ly += 34;
                    continue;
                }
                wlwin_text(w, tx, ly, t, 1, p->nmount ? COL_TEXT : COL_DIM, cw - 40 - 18 * p->depth);
                ly += ROW_H - 2;
                continue;
            }
            bool sys = blk_system(p), busy = a->action_busy;
            int rx = x + cw - 14;
            if (!sys) {
                int li = fstab_line_for(a, p);
                const char *boot = li >= 0 ? tr("At startup: on") : tr("At startup: off");
                if (blk_formattable(p)) {                                   /* (a file system that is there but not one of the mountable kinds is not here) */
                    rx -= text_w(tr("Format")) + 28;
                    pill_colour(a, rx, ly - 3, tr("Format"), lm_theme.btn_red, lm_theme.btn_red_lit, H_DISKFMT, j, !busy);
                    rx -= 8;
                    if (blk_deletable(a, j)) {
                        rx -= text_w(tr("Delete")) + 28;
                        pill_colour(a, rx, ly - 3, tr("Delete"), lm_theme.btn_red, lm_theme.btn_red_lit, H_DISKDELPART, j, !busy);
                        rx -= 8;
                    }
                }
                rx -= text_w(boot) + 28;
                pill_colour(a, rx, ly - 3, boot, li >= 0 ? lm_theme.btn_green : lm_theme.btn_grey, li >= 0 ? lm_theme.btn_green_lit : lm_theme.btn_grey_lit, H_DISKBOOT, j, !busy);
                rx -= 8;
                const char *mt = p->nmount ? tr("Unmount") : tr("Mount");
                rx -= text_w(mt) + 28;
                pill_colour(a, rx, ly - 3, mt, p->nmount ? lm_theme.btn_red : lm_theme.btn_blue, p->nmount ? lm_theme.btn_red_lit : lm_theme.btn_blue_lit, H_DISKMOUNT, j, !busy);
            } else {
                rx -= text_w(tr("holds the system"));
                wlwin_text(w, rx, ly + 3, tr("holds the system"), 1, COL_DIM, 0);
            }
            wlwin_text(w, tx, ly + 3, t, 1, p->nmount ? COL_TEXT : COL_DIM, rx - tx - 10);
            ly += 34;
        }
        y += ch + 8;
    }
    if (!shown) {
        wlwin_text(w, x, y, tr("No disks found (a virtual machine may show them differently)."), 1, COL_DIM, cw);
        y += ROW_H;
    }
    return y + 10;
}

static int paint_mail(struct app *a, int x, int y, int cw)
{
    struct wlwin *w = &a->win;
    heading(a, x, y, cw - 240, tr("Mail queue"));
    if (a->sess.state != SS_ON) {
        y += 32;
        wlwin_text(w, x, y + 4, tr("The letters that wait to be sent: for the administrator."), 1, COL_DIM, cw - 110);
        pill(a, x + cw - 90, y, tr("Log in"), H_LOGIN, 0, true);
        return y + 40;
    }
    pill(a, x + cw - 110, y - 6, tr("Look again"), H_MAILLOOK, 0, a->mq_state != 1);
    pill(a, x + cw - 110 - 8 - text_w(tr("Send now")) - 28, y - 6, tr("Send now"), H_MAILFLUSH, 0, !a->action_busy && a->mq_state == 2 && a->nmq > 0);
    y += 34;
    if (a->mq_state == 3) {
        wlwin_text(w, x, y, a->mq_err, 1, lm_theme.error, cw);
        return y + ROW_H + 10;
    }
    if (a->mq_state != 2) {
        wlwin_text(w, x, y, tr("Asking Postfix ..."), 1, COL_DIM, cw);
        return y + ROW_H + 10;
    }
    if (!a->nmq) {
        wlwin_text(w, x, y, tr("The queue is empty: everything that was sent has gone."), 1, COL_DIM, cw);
        return y + ROW_H + 10;
    }
    long long now_s = (long long)time(NULL);
    for (int i = 0; i < a->nmq; i++) {
        const struct srv_mail *m = &a->mq[i];
        wlwin_round_fill(w, x, y, cw, 52, 12, COL_CARD);
        char l1[260], l2[300], age[40], sz[24];
        snprintf(l1, sizeof(l1), tr("%s   to %s%s   from %s"), m->id, m->rcpt, m->nrcpt > 1 ? tr(" and more") : "", m->sender[0] ? m->sender : tr("(nobody)"));
        wlwin_text_bold(w, x + 14, y + 6, l1, 1, COL_BRIGHT, cw - 130);
        srv_timer_span(now_s - m->arrival, age, sizeof(age));
        human_bytes((double)m->size, sz, sizeof(sz));
        snprintf(l2, sizeof(l2), "%s   %s ago   %s%s%s", m->queue, age, sz, m->reason[0] ? "   " : "", m->reason);
        wlwin_text(w, x + 14, y + 28, l2, 1, m->reason[0] ? lm_theme.warn : COL_DIM, cw - 130);
        pill_colour(a, x + cw - 14 - text_w(tr("Delete")) - 28, y + 13, tr("Delete"), lm_theme.btn_red, lm_theme.btn_red_lit, H_MAILDEL, i, !a->action_busy);
        y += 60;
    }
    return y + 6;
}

static int paint_ctr(struct app *a, int x, int y, int cw)
{
    struct wlwin *w = &a->win;
    heading(a, x, y, cw - 120, tr("Containers and virtual machines"));
    if (a->sess.state != SS_ON) {
        y += 32;
        wlwin_text(w, x, y + 4, tr("Docker and LXD answer to the administrator only."), 1, COL_DIM, cw - 110);
        pill(a, x + cw - 90, y, tr("Log in"), H_LOGIN, 0, true);
        return y + 40;
    }
    pill(a, x + cw - 110, y - 6, tr("Look again"), H_CTRLOOK, 0, a->ctr_state != 1);
    y += 34;
    if (a->ctr_state == 3) {
        wlwin_text(w, x, y, a->ctr_err, 1, lm_theme.error, cw);
        return y + ROW_H + 10;
    }
    if (a->ctr_state != 2) {
        wlwin_text(w, x, y, tr("Asking Docker and LXD ..."), 1, COL_DIM, cw);
        return y + ROW_H + 10;
    }
    if (a->ctr_err[0]) {                                                /* (one of the two did not answer: the other's list is still good) */
        wlwin_text(w, x, y, a->ctr_err, 1, COL_DIM, cw);
        y += ROW_H + 4;
    }
    if (!a->nctr) {
        wlwin_text(w, x, y, tr("No containers."), 1, COL_DIM, cw);
        y += ROW_H + 10;
    }
    for (int i = 0; i < a->nctr; i++) {
        const struct srv_ctr *c = &a->ctr[i];
        bool busy = a->action_busy;
        wlwin_round_fill(w, x, y, cw, 48, 12, COL_CARD);
        wlwin_round_fill(w, x + 14, y + 19, 10, 10, 5, c->running ? lm_theme.btn_green : lm_theme.btn_grey);
        wlwin_text_bold(w, x + 34, y + 6, c->name, 1, COL_BRIGHT, 220);
        char t[300];
        snprintf(t, sizeof(t), "%s   %s   %s", c->engine, c->kind, c->state);
        wlwin_text(w, x + 34, y + 26, t, 1, c->running ? COL_TEXT : COL_DIM, 260);
        int rx = x + cw - 14;
        if (!c->running) {
            rx -= text_w(tr("Remove")) + 28;
            pill_colour(a, rx, y + 11, tr("Remove"), lm_theme.btn_red, lm_theme.btn_red_lit, H_CTRDEL, i, !busy);
            rx -= 8;
        }
        rx -= text_w(tr("Log")) + 28;
        pill_colour(a, rx, y + 11, tr("Log"), lm_theme.btn_grey, lm_theme.btn_grey_lit, H_CTRLOG, i, !a->ctr_log_wait);
        rx -= 8;
        static const char *const L[] = { N_("Start"), N_("Stop"), N_("Restart") };
        for (int v = 2; v >= 0; v--) {
            if ((v == 0 && c->running) || (v == 1 && !c->running))
                continue;
            rx -= text_w(L[v]) + 28;
            pill_colour(a, rx, y + 11, L[v], v == 0 ? lm_theme.btn_blue : v == 1 ? lm_theme.btn_red : lm_theme.btn_grey,
                        v == 0 ? lm_theme.btn_blue_lit : v == 1 ? lm_theme.btn_red_lit : lm_theme.btn_grey_lit, H_CTRACT, i * 3 + v, !busy);
            rx -= 8;
        }
        int tx = x + 34 + 270;
        snprintf(t, sizeof(t), "%s%s%s", c->image, c->image[0] && c->info[0] ? "   " : "", c->info);
        if (rx - tx > 60)
            wlwin_text(w, tx, y + 14, t, 1, COL_DIM, rx - tx - 10);
        y += 56;
    }
    if (a->ctr_log_for[0]) {
        char head[140];
        snprintf(head, sizeof(head), tr("Log of %s"), strchr(a->ctr_log_for, ' ') ? strchr(a->ctr_log_for, ' ') + 1 : a->ctr_log_for);
        y += 6;
        heading(a, x, y, cw - 100, head);
        pill(a, x + cw - 90, y - 6, tr("Close"), H_CTRLOG, -1, true);
        y += 34;
        if (a->ctr_log_wait) {
            wlwin_text(w, x, y, tr("Reading ..."), 1, COL_DIM, cw);
            y += ROW_H;
        } else if (a->ctr_log_err[0]) {
            wlwin_text(w, x, y, a->ctr_log_err, 1, lm_theme.error, cw);
            y += ROW_H;
        } else if (!a->ctr_log || !a->ctr_log[0]) {
            wlwin_text(w, x, y, tr("It has said nothing."), 1, COL_DIM, cw);
            y += ROW_H;
        } else {
            const char *end = a->ctr_log + strlen(a->ctr_log);
            if (end > a->ctr_log && end[-1] == '\n')
                end--;
            const char *start = end;                                    /* the newest 16 lines */
            for (int n = 0; start > a->ctr_log;) {
                if (start[-1] == '\n' && ++n == 16)
                    break;
                start--;
            }
            for (const char *l = start; l < end;) {
                size_t n = strcspn(l, "\n");
                char line[260];
                snprintf(line, sizeof(line), "%.*s", (int)(n < sizeof(line) - 1 ? n : sizeof(line) - 1), l);
                wlwin_text(w, x, y, line, 1, COL_TEXT, cw);
                y += ROW_H - 4;
                l += n + 1;
            }
        }
    }
    if (a->ndimg || a->ndvol) {                                         /* Docker's images and volumes (only when Docker has any) */
        y += 10;
        heading(a, x, y, cw, tr("Docker images"));
        y += 34;
        if (!a->ndimg) {
            wlwin_text(w, x, y, tr("No images."), 1, COL_DIM, cw);
            y += ROW_H + 6;
        }
        for (int i = 0; i < a->ndimg; i++) {
            const struct srv_dimg *m = &a->dimg[i];
            wlwin_round_fill(w, x, y, cw, 40, 10, COL_CARD);
            wlwin_text_bold(w, x + 14, y + 11, m->name, 1, strcmp(m->name, "<none>") ? COL_BRIGHT : COL_DIM, cw / 2 - 20);
            char t[120];
            snprintf(t, sizeof(t), "%s   %s   %s", m->size, m->created, m->id);
            int rx = x + cw - 14 - text_w(tr("Remove")) - 28;
            wlwin_text(w, x + cw / 2, y + 11, t, 1, COL_DIM, rx - (x + cw / 2) - 10);
            pill_colour(a, rx, y + 6, tr("Remove"), lm_theme.btn_red, lm_theme.btn_red_lit, H_IMGDEL, i, !a->action_busy);
            y += 46;
        }
        y += 6;
        heading(a, x, y, cw, tr("Docker volumes"));
        y += 34;
        if (!a->ndvol) {
            wlwin_text(w, x, y, tr("No volumes."), 1, COL_DIM, cw);
            y += ROW_H + 6;
        }
        for (int i = 0; i < a->ndvol; i++) {
            const struct srv_dvol *v = &a->dvol[i];
            wlwin_round_fill(w, x, y, cw, 40, 10, COL_CARD);
            int rx = x + cw - 14 - text_w(tr("Remove")) - 28;
            wlwin_text_bold(w, x + 14, y + 11, v->name, 1, COL_BRIGHT, rx - x - 120);
            wlwin_text(w, rx - 90, y + 11, v->driver, 1, COL_DIM, 80);
            pill_colour(a, rx, y + 6, tr("Remove"), lm_theme.btn_red, lm_theme.btn_red_lit, H_VOLDEL, i, !a->action_busy);
            y += 46;
        }
    }
    return y + 6;
}

static int paint_ssh(struct app *a, int x, int y, int cw)
{
    struct wlwin *w = &a->win;
    heading(a, x, y, cw, tr("Common settings"));
    y += 32;
    if (a->sess.state != SS_ON) {
        wlwin_text(w, x, y + 4, tr("The port, and who may log in: for the administrator."), 1, COL_DIM, cw - 110);
        pill(a, x + cw - 90, y, tr("Log in"), H_LOGIN, 0, true);
        return y + 34;
    }
    if (!a->ssh_valid) {
        wlwin_text(w, x, y, a->ssh_err[0] ? a->ssh_err : tr("Asking sshd ..."), 1, a->ssh_err[0] ? lm_theme.error : COL_DIM, cw);
        return y + ROW_H + 6;
    }
    wlwin_text(w, x, y + 6, a->ssh.nports > 1 ? tr("Ports") : tr("Port"), 1, COL_DIM, 170);
    wlwin_round_fill(w, x + 180, y, 200, 28, 8, a->pfocus ? lm_mix_rgb(lm_theme.field, lm_theme.accent, 0.15) : lm_theme.field);
    wltext_paint(w, x + 190, y + 6, 180, a->f_port, a->pfocus, COL_TEXT, COL_SEL, COL_TEXT);
    add_hit(a, x + 180, y, 200, 28, H_PORT, 0, true);
    {
        char t[160];
        if (a->ssh.nports > SRV_SSH_PORTS)
            snprintf(t, sizeof(t), tr("sshd listens on %d ports; the first %d are shown"), a->ssh.nports, SRV_SSH_PORTS);
        else
            snprintf(t, sizeof(t), "%s", a->ssh.nports > 1 ? tr("Separated by commas") : tr("Several: 22, 2222"));
        wlwin_text(w, x + 392, y + 6, t, 1, COL_DIM, cw - 392);
    }
    y += 30;
    wlwin_text(w, x + 180, y, tr("Ports from sshd_config itself stay: edit that file."), 1, COL_DIM, cw - 180);
    y += 22;
    static const char *const yn[] = { N_("No"), N_("Yes") };
    static const char *const root[] = { N_("No"), N_("With a key only"), N_("Yes") };
    wlwin_text(w, x, y + 6, tr("Password login"), 1, COL_DIM, 170);
    segmented(a, x + 180, y, yn, 2, a->f_pw, H_SSHPW, true);
    y += 36;
    wlwin_text(w, x, y + 6, tr("Root login"), 1, COL_DIM, 170);
    segmented(a, x + 180, y, root, 3, a->f_root < 3 ? a->f_root : -1, H_SSHROOT, true);
    y += 38;
    if (ssh_differs(a))
        pill(a, x + 180, y, tr("Review the change"), H_SSHSAVE, 0, true);
    else
        wlwin_text(w, x + 180, y + 4, tr("Change something to review it."), 1, COL_DIM, cw - 180);
    return y + 34;
}

static int paint_files(struct app *a, int x, int y, int cw)
{
    struct wlwin *w = &a->win;
    if (!a->ncf) {
        wlwin_text(w, x, y, tr("None of the usual files is here."), 1, COL_DIM, cw);
        return y + ROW_H;
    }
    for (int i = 0; i < a->ncf; i++) {
        const struct cfile *c = &a->cf[i];
        int ix = x + c->depth * 22;
        char lab[300];
        if (c->more) {
            snprintf(lab, sizeof(lab), tr("... and %d more: open the folder"), c->more);        /* (a link: the folder opens in the file manager) */
            bool hm = hot(a, H_FILE, i);
            int tw = LM_MIN(text_w(lab), cw - 40);
            wlwin_text(w, ix, y, lab, 1, hm ? lm_theme.text_bright : lm_theme.accent, cw - 40);
            if (hm)
                wlwin_fill(w, ix, y + LM_FONT_H, tw, 1, lm_theme.accent);
            add_hit(a, ix, y - 2, tw, ROW_H, H_FILE, i, true);
            y += ROW_H;
            continue;
        }
        const char *slash = strrchr(c->path, '/');
        snprintf(lab, sizeof(lab), "%s%s", c->depth && slash ? slash + 1 : c->path, c->dir ? "/" : "");
        bool h = hot(a, H_FILE, i);
        int room = cw - c->depth * 22 - 170, tw = LM_MIN(text_w(lab), room);
        wlwin_text(w, ix, y, lab, 1, h ? lm_theme.text_bright : lm_theme.accent, room);
        if (h)
            wlwin_fill(w, ix, y + LM_FONT_H, tw, 1, lm_theme.accent);
        add_hit(a, ix, y - 2, tw, ROW_H, H_FILE, i, true);
        if (c->dir) {
            wlwin_text(w, ix + tw + 12, y, tr("folder"), 1, COL_DIM, 0);
        } else if (srv_path_ok(c->path)) {
            const struct srv_draft *d = srv_draft_find(&a->drafts, c->path);
            if (d && d->changed) {
                int pw = text_w(tr("Review")) + 28;
                pill_colour(a, x + cw - pw, y - 5, tr("Review"), lm_theme.btn_green, lm_theme.btn_green_lit, H_REVIEW, i, true);
                wlwin_text(w, x + cw - pw - text_w(tr("changed")) - 10, y, tr("changed"), 1, lm_theme.warn, 0);
            } else if (a->sess.state == SS_ON) {
                const char *t = tr("Previous version");
                int pw = text_w(t);
                bool hr = hot(a, H_RESTORE, i);
                wlwin_text(w, x + cw - pw, y, t, 1, hr ? lm_theme.text_bright : COL_DIM, 0);
                if (hr)
                    wlwin_fill(w, x + cw - pw, y + LM_FONT_H, pw, 1, COL_DIM);
                add_hit(a, x + cw - pw, y - 2, pw, ROW_H, H_RESTORE, i, true);
            }
        }
        y += ROW_H;
    }
    return y;
}

static int paint_service(struct app *a, int y)
{
    struct wlwin *w = &a->win;
    int x = SIDE_W + PAD, cw = content_w(a);
    const struct entry *e = cur_entry(a);
    if (!e)
        return y;
    if (e->k) {
        wlwin_text(w, x, y, tr(e->k->blurb), 1, COL_TEXT, cw);
        y += ROW_H + 10;
    }
    heading(a, x, y, cw, tr("Status"));
    y += 32;
    const struct unit *pu = find_unit(a, e->units[e->primary]);
    char v[300];
    for (int j = 0; j < e->nunits; j++) {
        const struct unit *u = find_unit(a, e->units[j]);
        int st = unit_on(u) ? 1 : unit_failed(u) ? -1 : 0;
        status_dot(&a->win, x + 4, y + 8, st);
        snprintf(v, sizeof(v), "%s%s", state_word(u), u && u->file[0] ? (!strcmp(u->file, "enabled") ? tr(", starts at boot") :
                 !strcmp(u->file, "disabled") ? tr(", does not start at boot") : !strcmp(u->file, "masked") ? tr(", masked (cannot start)") : "") : "");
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
            kv(a, x, y, cw, tr("Running since"), a->show.since, COL_TEXT), y += ROW_H;
        if (a->show.pid > 0) {
            snprintf(v, sizeof(v), "%ld", a->show.pid);
            kv(a, x, y, cw, tr("Main process"), v, COL_TEXT), y += ROW_H;
        }
        if (a->show.mem >= 0) {
            human_bytes((double)a->show.mem, v, sizeof(v));
            kv(a, x, y, cw, tr("Memory"), v, COL_TEXT), y += ROW_H;
        }
        if (a->show.restarts > 0) {
            snprintf(v, sizeof(v), "%d", a->show.restarts);
            kv(a, x, y, cw, tr("Restarted by systemd"), v, lm_theme.warn), y += ROW_H;
        }
        if (a->show.path[0])
            kv(a, x, y, cw, tr("Unit file"), a->show.path, COL_DIM), y += ROW_H;
    }
    if (e->k && e->k->ports[0]) {
        int px = x + 180, shown[SRV_SSH_PORTS], ns = service_ports(a, e, shown);
        wlwin_text(w, x, y, ns > 1 ? tr("Ports") : tr("Port"), 1, COL_DIM, 170);
        for (int i = 0; i < ns; i++) {
            bool open = port_open(a, shown[i]);
            snprintf(v, sizeof(v), "%d %s", shown[i], open ? "open" : "closed");
            int bw = text_w(v) + 16;
            wlwin_round_fill(w, px, y - 1, bw, 20, 10, open ? lm_mix_rgb(COL_BG, lm_theme.ok, 0.35) : lm_theme.field);
            wlwin_text(w, px + 8, y + 1, v, 1, open ? COL_BRIGHT : COL_DIM, 0);
            px += bw + 8;
        }
        y += ROW_H + 2;
    }
    if (is_ssh(e))
        y = paint_ssh(a, x, y + 10, cw);
    else if (is_net(e))
        y = paint_net(a, x, y + 10, cw);
    else if (is_fw(e))
        y = paint_fw(a, x, y + 10, cw);
    else if (is_web(e))
        y = paint_form(a, x, paint_web(a, x, y + 10, cw) + 10, cw);
    else if (is_ctr(e))
        y = paint_ctr(a, x, y + 10, cw);
    else if (is_mail(e))
        y = paint_mail(a, x, y + 10, cw);
    else if (is_smb(e) || is_nfs(e)) {
        y += 10;
        if (is_smb(e))
            y = paint_smb(a, x, y, cw);
        if (is_nfs(e))
            y = paint_nfs(a, x, y, cw);
    }
    else
        y = paint_form(a, x, y + 10, cw);
    if (e->k) {
        y += 10;
        heading(a, x, y, cw, tr("Settings files"));
        y += 32;
        y = paint_files(a, x, y, cw);
    }
    y += 10;
    heading(a, x, y, cw - 140, tr("Recent log"));
    pill(a, x + cw - 130, y - 6, tr("Open in Logs"), H_OPEN_LOGS, 0, true);
    y += 32;
    bool got = !strcmp(a->ulog_for, e->units[e->primary]);
    if (!got || !a->nulog)
        wlwin_text(w, x, y, got ? tr("The journal has nothing about it.") : tr("Reading ..."), 1, COL_DIM, cw), y += ROW_H;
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
        wlwin_text(w, x + 10, y + 6, tr("Filter (Ctrl+F)"), 1, COL_DIM, sw - 20);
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
        wlwin_text(w, x, y, a->units_ready ? tr("No service has that name.") : tr("Asking systemd ..."), 1, COL_DIM, cw), row = 1;
    return y + row * rh;
}

/* ---- the changes that wait ------------------------------------------------------------------------------------------------ */

/* What applying a change of this file does, in two or three lines. */
static void rule_words(const char *path, char l[3][300])
{
    struct srv_rule r;
    srv_rule(path, &r);
    char t[200] = "";
    for (int i = 0; i < 4 && r.check[i]; i++)
        snprintf(t + strlen(t), sizeof(t) - strlen(t), "%s%s", i ? " " : "", r.check[i]);
    if (t[0])
        snprintf(l[0], 300, tr("The old file is kept; checked with  %s  and put back when that refuses it."), t);
    else
        snprintf(l[0], 300, "%s", tr("The old file is kept. There is no program that checks this file: look at the difference."));
    t[0] = 0;
    for (int i = 0; i < 3 && r.apply[i][0]; i++) {
        snprintf(t + strlen(t), sizeof(t) - strlen(t), "%s", i ? ", " : "");
        for (int j = 0; j < 5 && r.apply[i][j]; j++)
            snprintf(t + strlen(t), sizeof(t) - strlen(t), "%s%s", j ? " " : "", r.apply[i][j]);
    }
    if (t[0])
        snprintf(l[1], 300, tr("Then: %s"), t);
    else
        snprintf(l[1], 300, "%s", tr("Nothing is restarted."));
    l[2][0] = 0;
    if (r.guard)
        snprintf(l[2], 300, tr("It is taken back after %d s unless you keep it."), SRV_GUARD_S);
}

static int paint_changes(struct app *a, int y)
{
    struct wlwin *w = &a->win;
    int x = SIDE_W + PAD, cw = content_w(a), shown = 0;
    for (int i = 0; i < SRV_MAX_DRAFTS; i++) {
        const struct srv_draft *d = &a->drafts.d[i];
        if (!d->used || !d->changed)
            continue;
        shown++;
        heading(a, x, y, cw, d->path);
        y += 32;
        char words[3][300];
        rule_words(d->path, words);
        for (int k = 0; k < 3 && words[k][0]; k++, y += DIFF_ROW + 2)
            wlwin_text(w, x, y, words[k], 1, k == 2 ? lm_theme.warn : COL_DIM, cw);
        y += 6;
        const char *e = d->err;
        for (int k = 0; *e && k < 12; k++) {
            char t[400];
            snprintf(t, sizeof(t), "%.*s", (int)strcspn(e, "\n"), e);
            wlwin_text(w, x, y, t, 1, lm_theme.error, cw);
            y += DIFF_ROW;
            e += strcspn(e, "\n");
            e += *e == '\n';
        }
        if (d->err[0])
            y += 6;
        int bx = x;
        bx += pill_colour(a, bx, y, tr("Apply"), lm_theme.btn_green, lm_theme.btn_green_lit, H_APPLY, i, true) + 10;
        bx += pill(a, bx, y, tr("Edit"), H_EDIT, i, true) + 10;
        pill_colour(a, bx, y, tr("Discard"), lm_theme.btn_grey, lm_theme.btn_grey_lit, H_DISCARD, i, true);
        y += 36;
        for (int j = 0; j < a->ndiff[i]; j++, y += DIFF_ROW) {
            if (y + DIFF_ROW < a->clip_top || y > a->clip_bottom)
                continue;
            const struct srv_dline *l = &a->diff[i][j];
            if (l->tag == '+' || l->tag == '-')
                wlwin_fill(w, x - 4, y, cw + 8, DIFF_ROW, lm_mix_rgb(COL_BG, l->tag == '+' ? lm_theme.ok : lm_theme.error, 0.22));
            if (l->tag == '@') {
                char t[60];
                snprintf(t, sizeof(t), l->line ? tr("... %d lines the same") : tr("(only the end of the file differs)"), l->line);
                wlwin_text(w, x + DIFF_GUTTER, y + 1, t, 1, COL_DIM, cw - DIFF_GUTTER);
                continue;
            }
            char num[16], t[1024], tag[2] = { l->tag, 0 };
            snprintf(num, sizeof(num), "%d", l->line);
            wlwin_text(w, x + 36 - LM_MIN(text_w(num), 36), y + 1, num, 1, COL_DIM, 36);
            wlwin_text(w, x + 44, y + 1, tag, 1, COL_BRIGHT, 0);
            dline_text(l, t, sizeof(t));
            wlwin_text_cells(w, x + DIFF_GUTTER, y + 1, from_col(t, a->hx), 1, l->tag == ' ' ? COL_TEXT : COL_BRIGHT, cw - DIFF_GUTTER);
        }
        y += 18;
    }
    if (!shown) {
        wlwin_text(w, x, y, tr("Nothing waits to be applied."), 1, COL_BRIGHT, cw);
        wlwin_text(w, x, y + ROW_H, tr("A change of a settings file, or of the SSH form, is shown here before anything is written."), 1, COL_DIM, cw);
        y += 2 * ROW_H;
    }
    return y;
}

/* ---- the history ----------------------------------------------------------------------------------------------------------- */

static int paint_history(struct app *a, int y)
{
    struct wlwin *w = &a->win;
    int x = SIDE_W + PAD, cw = content_w(a);
    if (!a->nhist[0] && !a->nhist[1]) {
        wlwin_text(w, x, y, tr("Nothing has been changed yet."), 1, COL_BRIGHT, cw);
        return y + ROW_H;
    }
    int rows = a->nhist[1] + a->nhist[0];
    for (int r = 0; r < rows; r++, y += 34) {                           /* the newest on top: what was undone, then what stands */
        int side = r < a->nhist[1] ? 1 : 0;
        int i = side ? r : a->nhist[0] - 1 - (r - a->nhist[1]);
        const struct step *s = a->hist[side][i];
        wlwin_round_fill(w, x - 6, y, cw + 12, 30, 8, side ? lm_mix_rgb(COL_BG, COL_CARD, 0.4) : COL_CARD);
        char t[16];
        struct tm tm;
        localtime_r(&s->when, &tm);
        strftime(t, sizeof(t), "%H:%M:%S", &tm);
        wlwin_text(w, x + 6, y + 7, t, 1, COL_DIM, 80);
        wlwin_text(w, x + 90, y + 7, s->what, 1, side ? COL_DIM : COL_BRIGHT, cw - 90 - 160);
        if (i == a->nhist[side] - 1) {
            const char *lab = side ? tr("Redo") : tr("Undo");
            pill(a, x + cw - text_w(lab) - 28, y + 2, lab, side ? H_REDO : H_UNDO, 0, true);
        }
        if (side)
            wlwin_text(w, x + cw - 150, y + 7, tr("undone"), 1, lm_theme.warn, 70);
    }
    y += 8;
    wlwin_text(w, x, y, tr("Ctrl+Z undoes, Ctrl+Shift+Z or Ctrl+Y does it again. The history is forgotten when the window closes."), 1, COL_DIM, cw);
    return y + ROW_H;
}

/* What a step of the history would do now, for its card. */
static void step_words(const struct step *s, int side, char *out, size_t n)
{
    if (s->kind == ST_FILE) {
        int to = side;                                                  /* an undo goes to 0 (before), a redo to 1 (after) */
        if (!s->text[to])
            snprintf(out, n, "%s", tr("The file is removed (it was not there). It is checked as usual."));
        else
            snprintf(out, n, "%s", side ? tr("The change is written again. It is checked as usual.") : tr("The text it had before is written back and checked."));
        return;
    }
    if (s->kind == ST_ACCT) {
        snprintf(out, n, "%s", s->words[side]);
        return;
    }
    out[0] = 0;
    for (int i = 0; i < s->nunit; i++) {
        const char *run = s->unit[i].run[side] == '1' ? "runs" : "stopped";
        const char *boot = s->unit[i].boot[side] == '1' ? tr(", starts at boot") : s->unit[i].boot[side] == '0' ? tr(", not at boot") : "";
        snprintf(out + strlen(out), n - strlen(out), "%s%s: %s%s", i ? ";  " : tr("Afterwards:  "), s->unit[i].name, run, boot);
    }
}

/* ---- the cards ------------------------------------------------------------------------------------------------------------- */

static void card_rect(const struct app *a, struct wlcard *c)
{
    c->w = LM_MIN(a->confirm == C_LOGIN ? 460 : a->confirm == C_ACCT ? 500 : a->confirm == C_HIST ? 640 : 540, a->win.bw - 16);
    c->h = LM_MIN(a->confirm == C_LOGIN ? 200 : a->confirm == C_ACCT ? 160 + LM_MAX(acct_nfields(a->acct.act) * 54, 40) : 180, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

/* Field i of the account card (its label lies above it); the checkbox of "Delete" takes the place of the first. */
static void acct_field_rect(const struct wlcard *c, int i, int *x, int *y, int *fw)
{
    *x = c->x + WLCARD_PAD;
    *y = c->y + 96 + i * 54;
    *fw = c->w - 2 * WLCARD_PAD;
}

/* The password field of the login card. */
static void field_rect(const struct wlcard *c, int *x, int *y, int *fw)
{
    *x = c->x + WLCARD_PAD;
    *y = c->y + 76;
    *fw = c->w - 2 * WLCARD_PAD;
}

static void paint_card(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    card_rect(a, &c);
    char title[300], l1[400] = "", l2[400] = "";
    const char *labels[2] = { N_("Cancel"), "OK" };
    uint32_t cols[2] = { lm_theme.btn_grey, lm_theme.btn_blue };
    uint32_t accent = lm_theme.accent, c2 = lm_theme.warn;
    if (a->confirm == C_OFF) {
        const struct entry *e = cur_entry(a);
        if (!e)
            return;
        int j = a->confirm_unit < e->nunits ? a->confirm_unit : 0;
        snprintf(title, sizeof(title), tr("Turn off %s?"), e->nunits > 1 ? e->units[j] : e->title);
        snprintf(l1, sizeof(l1), tr("This stops %s and keeps it from starting at boot."), e->units[j]);
        if (e->k && e->k->ports[0] == 22)
            snprintf(l2, sizeof(l2), "%s", tr("If you are connected over SSH, you lose the connection."));
        else if (e->k && !strcmp(e->k->abbr, "Net"))
            snprintf(l2, sizeof(l2), "%s", tr("The machine may lose its network connection."));
        else if (e->k && !strcmp(e->k->abbr, "FW"))
            snprintf(l2, sizeof(l2), "%s", tr("Every port is then open to the network."));
        accent = lm_theme.warn;
        labels[1] = tr("Turn off");
        cols[1] = lm_theme.btn_red;
    } else if (a->confirm == C_LOGIN) {
        snprintf(title, sizeof(title), tr("Log in as administrator"));
        snprintf(l1, sizeof(l1), tr("The password of %s, as sudo asks it:"), a->user);
        if (a->sess.state == SS_AUTH)
            snprintf(l2, sizeof(l2), "%s", tr("Checking ...")), c2 = COL_DIM;
        else
            snprintf(l2, sizeof(l2), "%s", a->login_why), c2 = lm_theme.error;
        labels[1] = tr("Log in");
    } else if (a->confirm == C_GUARD) {
        long long left = (a->guard_until - lm_mono_ms() + 999) / 1000;
        snprintf(title, sizeof(title), tr("Keep this change?"));
        snprintf(l1, sizeof(l1), tr("%s is in use."), a->guard_path);
        snprintf(l2, sizeof(l2), tr("If you do nothing, the old file comes back in %lld s."), LM_MAX(left, 0));
        accent = lm_theme.warn;
        labels[0] = tr("Revert now");
        labels[1] = tr("Keep");
        cols[1] = lm_theme.btn_green;
    } else if (a->confirm == C_RESTORE) {
        snprintf(title, sizeof(title), tr("Put back the previous version?"));
        snprintf(l1, sizeof(l1), "%s", a->asked);
        snprintf(l2, sizeof(l2), "%s", tr("It is checked and taken into use like any change; Ctrl+Z takes it back.")), c2 = COL_DIM;
        labels[1] = tr("Put back");
    } else if (a->confirm == C_WEB && a->webop.ucron) {
        char user[40], when[96] = "";
        int lineno;
        unsigned hash;
        const struct srv_cron *job = NULL;
        if (sscanf(a->webop.name, "%31s %d %x", user, &lineno, &hash) == 3)
            for (int i = 0; i < a->nucron && !job; i++)
                if (!strcmp(a->ucron[i].user, user) && a->ucron[i].lineno == lineno && a->ucron[i].hash == hash)
                    job = &a->ucron[i];
        if (job)
            srv_cron_describe(job->when, when, sizeof(when));
        snprintf(title, sizeof(title), tr("Take this job of %s away?"), job ? job->user : "a person");
        snprintf(l1, sizeof(l1), "%s: %.150s", when, job ? job->cmd : "");
        snprintf(l2, sizeof(l2), "%s", tr("It leaves their crontab for good: Ctrl+Z does not bring it back."));
        c2 = lm_theme.error;
        labels[1] = tr("Take away");
        cols[1] = lm_theme.btn_red;
    } else if (a->confirm == C_WEB && a->webop.backup) {
        snprintf(title, sizeof(title), tr("Take away the backup %s?"), a->webop.name);
        snprintf(l1, sizeof(l1), "%s", tr("It makes no more copies. The copies it made stay where they are."));
        snprintf(l2, sizeof(l2), "%s", tr("Nothing takes this back: Ctrl+Z does not."));
        c2 = lm_theme.error;
        labels[1] = tr("Take away");
        cols[1] = lm_theme.btn_red;
    } else if (a->confirm == C_WEB && a->webop.mail) {
        snprintf(title, sizeof(title), tr("Delete the letter %s?"), a->webop.name);
        snprintf(l1, sizeof(l1), "%s", tr("It is taken out of the queue and never sent."));
        snprintf(l2, sizeof(l2), "%s", tr("Nothing takes this back: Ctrl+Z does not."));
        c2 = lm_theme.error;
        labels[1] = tr("Delete");
        cols[1] = lm_theme.btn_red;
    } else if (a->confirm == C_WEB && a->webop.ctr) {
        const char *key = strchr(a->webop.name, ' ') ? strchr(a->webop.name, ' ') + 1 : a->webop.name;
        bool image = !strncmp(a->webop.name, "image ", 6), volume = !strncmp(a->webop.name, "volume ", 7);
        const char *shown = key;
        for (int i = 0; image && i < a->ndimg; i++)
            if (!strcmp(a->dimg[i].id, key))
                shown = a->dimg[i].name[0] && strcmp(a->dimg[i].name, "<none>") ? a->dimg[i].name : key;
        snprintf(title, sizeof(title), tr("Remove %s%s?"), image ? tr("the image ") : volume ? tr("the volume ") : "", shown);
        snprintf(l1, sizeof(l1), "%s", image    ? tr("Docker refuses one that a container uses. It can be pulled from the net again.")
                                      : volume ? tr("What is in the volume (a database, uploaded files) goes for good. Docker refuses one in use.")
                                               : tr("The container and what is inside it (not in a volume) go for good."));
        snprintf(l2, sizeof(l2), "%s", tr("Nothing takes this back: Ctrl+Z does not."));
        c2 = lm_theme.error;
        labels[1] = tr("Remove");
        cols[1] = lm_theme.btn_red;
    } else if (a->confirm == C_WEB && a->webop.nfs) {
        snprintf(title, sizeof(title), tr("Stop exporting %s?"), a->webop.name);
        snprintf(l1, sizeof(l1), "%s", tr("The line goes from /etc/exports; the folder and what is in it stay."));
        snprintf(l2, sizeof(l2), "%s", tr("It becomes a change to look at first, and Ctrl+Z takes it back after applying."));
        c2 = COL_DIM;
        labels[1] = tr("Remove");
        cols[1] = lm_theme.btn_red;
    } else if (a->confirm == C_WEB && a->webop.share) {
        snprintf(title, sizeof(title), tr("Stop sharing %s?"), a->webop.name);
        snprintf(l1, sizeof(l1), "%s", tr("The share goes from the file; the folder and what is in it stay."));
        snprintf(l2, sizeof(l2), "%s", tr("It becomes a change to look at first, and Ctrl+Z takes it back after applying."));
        c2 = COL_DIM;
        labels[1] = tr("Remove");
        cols[1] = lm_theme.btn_red;
    } else if (a->confirm == C_WEB) {
        snprintf(title, sizeof(title), a->webop.mod ? tr("Turn off the module %s?") : tr("Turn off the site %s?"), a->webop.name);
        snprintf(l1, sizeof(l1), "%s", a->webop.mod ? tr("Sites that need it stop working until it is on again.") : tr("Its addresses stop answering until it is on again."));
        snprintf(l2, sizeof(l2), "%s", tr("Apache is checked first; if it will not take it, it stays as it was. Ctrl+Z turns it on again."));
        c2 = COL_DIM;
        labels[1] = tr("Turn off");
        cols[1] = lm_theme.btn_red;
    } else if (a->confirm == C_ACCT) {
        static const char *const titles[21] = { [ACT_NEWCRON] = N_("New job in a crontab"), [ACT_NEWTABLE] = N_("New partition table on %s?"), [ACT_NEWPART] = N_("New partition on %s"), [ACT_DELPART] = N_("Delete the partition %s?"), [ACT_NEWBACKUP] = N_("New backup"), [ACT_FORMAT] = N_("Format %s?"), [ACT_NEWEXPORT] = N_("New NFS export"), [ACT_EDITEXPORT] = N_("Edit the NFS export"), [ACT_SMBADD] = N_("A person for the shared folders"), [ACT_SMBPASS] = N_("Samba password of %s"), [ACT_SMBDEL] = N_("Take %s out of Samba?"),
                                                [ACT_NEWSHARE] = N_("New shared folder"), [ACT_EDITSHARE] = N_("Shared folder %s"), [ACT_ADD] = N_("Add a person"), [ACT_PASS] = N_("New password for %s"), [ACT_DEL] = N_("Delete %s?"),
                                               [ACT_GADD] = N_("Add a group"), [ACT_GDEL] = N_("Delete the group %s?"), [ACT_NEWSITE] = N_("New site") };
        static const char *const lines[21] = { [ACT_NEWCRON] = N_("It runs as that person, at the end of their crontab; cron checks the line when it is taken in."), [ACT_NEWTABLE] = N_("An empty GPT: the disk can then be divided. Nothing takes this back: Ctrl+Z does not."), [ACT_NEWPART] = N_("It takes the first free place on the disk; format it afterwards to use it."), [ACT_DELPART] = N_("The partition goes out of the table and what is on it is lost. Nothing takes this back: Ctrl+Z does not."), [ACT_NEWBACKUP] = N_("A gzip'd copy of the folder every day, and the old ones go after the days named. It is a change to look at first."), [ACT_FORMAT] = N_("Everything on it is erased for good. Nothing takes this back: Ctrl+Z does not."), [ACT_NEWEXPORT] = N_("Read only to begin with. Only the computers named here may use it: a network is written 192.168.1.0/24."),
                                              [ACT_EDITEXPORT] = N_("Options in brackets stay as typed (ro or rw, sync, no_subtree_check, root_squash ...)."), [ACT_SMBADD] = N_("Samba keeps its own passwords: a person needs one to open a shared folder."),
                                              [ACT_SMBPASS] = N_("It need not be the password of the login; it is not kept here."), [ACT_SMBDEL] = N_("The person cannot open the shared folders any more; the account stays."),
                                               [ACT_NEWSHARE] = N_("It becomes a change to look at first. Read only to begin with; guests are not let in."),
                                              [ACT_EDITSHARE] = N_("The folder must exist. It is a change to look at before it is applied."), [ACT_ADD] = N_("A home folder is made. The password can be set later."),
                                              [ACT_PASS] = N_("The administrator sets it; it is not kept here."),
                                              [ACT_DEL] = N_("The account goes. Its files stay unless you say otherwise."),
                                              [ACT_GADD] = N_("Groups let people share files and rights."), [ACT_GDEL] = N_("People in it stay; only the group goes."),
                                              [ACT_NEWSITE] = N_("It becomes a change to look at first; turn the site on after applying it.") };
        snprintf(title, sizeof(title), titles[a->acct.act], a->acct.name);
        snprintf(l1, sizeof(l1), "%s", lines[a->acct.act]);
        snprintf(l2, sizeof(l2), "%s", a->acct.err), c2 = lm_theme.error;
        labels[1] = a->acct.act == ACT_ADD || a->acct.act == ACT_GADD || a->acct.act == ACT_SMBADD ? tr("Add") : a->acct.act == ACT_PASS || a->acct.act == ACT_SMBPASS ? tr("Change") : a->acct.act == ACT_SMBDEL ? tr("Take out") : a->acct.act == ACT_NEWSITE || a->acct.act == ACT_NEWSHARE || a->acct.act == ACT_NEWEXPORT || a->acct.act == ACT_NEWBACKUP || a->acct.act == ACT_NEWCRON ? tr("Create") : a->acct.act == ACT_EDITSHARE || a->acct.act == ACT_EDITEXPORT ? tr("Keep") : a->acct.act == ACT_FORMAT ? tr("Format") : a->acct.act == ACT_NEWPART ? tr("Make") : a->acct.act == ACT_NEWTABLE ? tr("Make table") : tr("Delete");
        if (a->acct.act == ACT_DEL || a->acct.act == ACT_GDEL || a->acct.act == ACT_SMBDEL || a->acct.act == ACT_FORMAT || a->acct.act == ACT_NEWTABLE || a->acct.act == ACT_DELPART) {
            accent = lm_theme.warn;
            cols[1] = lm_theme.btn_red;
        }
    } else if (a->confirm == C_APT) {
        int n = a->apt.list.n;
        snprintf(title, sizeof(title), a->apt.verb == 2 ? tr("Install everything, with removals?") : trn("Install %d update?", "Install %d updates?", n), n);
        if (a->apt.verb == 2)
            snprintf(l1, sizeof(l1), "%s", tr("Packages may be added or removed, and the kept back ones go too."));
        else
            snprintf(l1, sizeof(l1), "%s", tr("It takes minutes. Updated services restart."));
        snprintf(l2, sizeof(l2), "%s", tr("It goes on if you close this window.")), c2 = COL_DIM;
        labels[1] = tr("Install");
        accent = lm_theme.warn;
    } else if (a->confirm == C_REBOOT) {
        snprintf(title, sizeof(title), tr("Restart the machine now?"));
        snprintf(l1, sizeof(l1), "%s", tr("Everybody is logged out and every service stops for a while."));
        snprintf(l2, sizeof(l2), "%s", a->reboot ? tr("A restart is waiting for it: this finishes the updates.") : tr("Nothing waits for a restart.")), c2 = a->reboot ? COL_DIM : lm_theme.warn;
        labels[1] = tr("Restart");
        cols[1] = lm_theme.btn_red;
        accent = lm_theme.warn;
    } else if (a->confirm == C_HIST) {
        const struct step *s = a->nhist[a->hist_side] ? a->hist[a->hist_side][a->nhist[a->hist_side] - 1] : NULL;
        if (!s)
            return;
        snprintf(title, sizeof(title), "%s", a->hist_side ? tr("Do it again?") : tr("Undo?"));
        snprintf(l1, sizeof(l1), "%s", s->what);
        step_words(s, a->hist_side, l2, sizeof(l2));
        c2 = COL_DIM;
        labels[1] = a->hist_side ? tr("Redo") : tr("Undo");
    } else {
        int n = srv_drafts_changed(&a->drafts);
        snprintf(title, sizeof(title), tr("Close without applying?"));
        snprintf(l1, sizeof(l1), trn("%d change has not been applied and would be lost.", "%d changes have not been applied and would be lost.", n), n);
        accent = lm_theme.warn;
        labels[1] = tr("Close");
        cols[1] = lm_theme.btn_red;
    }
    wlcard_frame(w, &c, c.w, c.h, title, accent, COL_BG, COL_BRIGHT);
    wlwin_text(w, c.x + WLCARD_PAD, c.y + 48, l1, 1, COL_TEXT, c.w - 2 * WLCARD_PAD);
    int y2 = c.y + 48 + ROW_H + 2;
    if (a->confirm == C_LOGIN) {
        int fx, fy, fw;
        field_rect(&c, &fx, &fy, &fw);
        wlwin_round_fill(w, fx, fy, fw, 28, 8, lm_mix_rgb(lm_theme.field, lm_theme.accent, 0.15));
        wltext_paint_secret(w, fx + 10, fy + 6, fw - 20, a->password, a->sess.state != SS_AUTH, COL_TEXT, COL_SEL, COL_TEXT);
        y2 = fy + 38;
    }
    if (a->confirm == C_ACCT) {
        int nf = acct_nfields(a->acct.act);
        for (int i = 0; i < nf; i++) {
            int fx, fy, fw;
            acct_field_rect(&c, i, &fx, &fy, &fw);
            wlwin_text(w, fx, fy - 20, acct_label(a->acct.act, i), 1, COL_DIM, fw);
            wlwin_round_fill(w, fx, fy, fw, 28, 8, a->acct.focus == i ? lm_mix_rgb(lm_theme.field, lm_theme.accent, 0.15) : lm_theme.field);
            if (acct_secret(a->acct.act, i))
                wltext_paint_secret(w, fx + 10, fy + 6, fw - 20, a->acct.f[i], a->acct.focus == i, COL_TEXT, COL_SEL, COL_TEXT);
            else
                wltext_paint(w, fx + 10, fy + 6, fw - 20, a->acct.f[i], a->acct.focus == i, COL_TEXT, COL_SEL, COL_TEXT);
        }
        if (a->acct.act == ACT_DEL) {
            int fx, fy, fw;
            acct_field_rect(&c, 0, &fx, &fy, &fw);
            wlwin_round_fill(w, fx, fy + 4, 18, 18, 4, a->acct.home ? lm_theme.accent : lm_theme.field);
            if (a->acct.home)
                wlwin_text_bold(w, fx + 5, fy + 4, "v", 1, lm_theme.on_colour, 0);
            wlwin_text(w, fx + 28, fy + 5, tr("Also delete the home folder and everything in it"), 1, COL_TEXT, fw - 28);
        }
        y2 = c.y + 96 + LM_MAX(nf * 54, 40) - 10;
    }
    if (l2[0])
        wlwin_text(w, c.x + WLCARD_PAD, y2, l2, 1, c2, c.w - 2 * WLCARD_PAD);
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
    } else if (a->page == P_CHANGES) {
        n = a->dmax;
        vis = (content_w(a) - DIFF_GUTTER) / LM_FONT_W;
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
    case P_CHANGES: end = paint_changes(a, y); break;
    case P_HISTORY: end = paint_history(a, y); break;
    case P_AI: end = paint_ai(a, y); break;
    case P_UPDATES: end = paint_updates(a, y); break;
    case P_DISKS: end = paint_disks(a, y); break;
    case P_TIMERS: end = paint_timers(a, y); break;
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
        snprintf(sub, sizeof(sub), tr("%s  -  up %s"), a->os, up);
        paint_header(a, a->host, sub, 1, lm_theme.icon_settings, "");
        static const char *const tabs[] = { N_("Overview"), N_("Storage"), N_("Network") };
        int tw = text_w(tr("Overview")) + text_w(tr("Storage")) + text_w(tr("Network")) + 3 * 26 + 4;
        segmented(a, w->bw - PAD - tw, (HEAD_H - 28) / 2, tabs, 3, a->host_tab, H_TAB, false);
        break;
    }
    case P_ALERTS:
        snprintf(sub, sizeof(sub), "%s", a->nalerts ? tr("What needs a look") : tr("Nothing needs a look"));
        paint_header(a, tr("Alerts"), sub, 0, lm_theme.icon_bell, "!");
        pill(a, w->bw - PAD - text_w(tr("Check again")) - 28, (HEAD_H - 26) / 2, tr("Check again"), H_RELOAD, 0, false);
        break;
    case P_LOGS:
        snprintf(sub, sizeof(sub), "%d line%s%s", a->nlshown, a->nlshown == 1 ? "" : "s", a->nlog >= 2000 ? tr(" (the newest 2000)") : "");
        paint_header(a, tr("Logs"), a->log_loading ? tr("Reading ...") : sub, 0, lm_theme.icon_note, tr("Log"));
        pill(a, w->bw - PAD - text_w(tr("Read again")) - 28, (HEAD_H - 26) / 2, tr("Read again"), H_RELOAD, 0, false);
        paint_log_tools(a);
        break;
    case P_STATS:
        paint_header(a, tr("Stats"), tr("Processor, memory and network"), 0, lm_theme.icon_monitor, "%");
        break;
    case P_UPDATES:
        if (a->apt.running || a->apt.expect)
            snprintf(sub, sizeof(sub), tr("apt %s is running"), a->apt.run_verb);
        else if (!a->apt.loaded)
            snprintf(sub, sizeof(sub), "%s", tr("Reading ..."));
        else
            snprintf(sub, sizeof(sub), "%s", a->apt.list.n ? tr("Software that has a newer version") : tr("Nothing waits"));
        paint_header(a, tr("Updates"), sub, 0, lm_theme.icon_settings, tr("Upd"));
        if (a->apt.loaded && (a->apt.list.n || a->apt.list.nkept))
            pill(a, w->bw - PAD - text_w(tr("Explain")) - 28, (HEAD_H - 26) / 2, tr("Explain"), H_AIUPDATES, 0, false);
        break;
    case P_DISKS:
        snprintf(sub, sizeof(sub), a->blk_state == 2 ? "%d device%s" : tr("Looking ..."), a->nblk, a->nblk == 1 ? "" : "s");
        paint_header(a, tr("Disks"), sub, 0, lm_theme.icon_files, tr("Dsk"));
        pill(a, w->bw - PAD - text_w(tr("Look again")) - 28, (HEAD_H - 26) / 2, tr("Look again"), H_RELOAD, 0, false);
        break;
    case P_TIMERS:
        snprintf(sub, sizeof(sub), a->tm_state == 2 ? "%d timer%s" : tr("Looking ..."), a->ntm, a->ntm == 1 ? "" : "s");
        paint_header(a, tr("Schedule"), sub, 0, lm_theme.icon_settings, tr("Tim"));
        pill(a, w->bw - PAD - text_w(tr("Look again")) - 28, (HEAD_H - 26) / 2, tr("Look again"), H_RELOAD, 0, false);
        break;
    case P_USERS:
        paint_header(a, tr("Users"), tr("The people who can log in to this machine"), 0, lm_theme.icon_files, "U");
        break;
    case P_GROUPS:
        paint_header(a, tr("Groups"), tr("What the accounts may do together"), 0, lm_theme.icon_overview, "G");
        break;
    case P_SERVICE:
        if (e) {
            bool on = switch_on(a, e, e->primary);
            const char *word = on ? tr("On") : unit_failed(find_unit(a, e->units[e->primary])) ? tr("Failed") : tr("Off");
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
        snprintf(sub, sizeof(sub), tr("%d services, %d failed"), n, failed);
        paint_header(a, tr("All Services"), sub, 0, lm_theme.icon_generic, tr("All"));
        pill(a, w->bw - PAD - text_w(tr("Read again")) - 28, (HEAD_H - 26) / 2, tr("Read again"), H_RELOAD, 0, false);
        paint_all_tools(a);
        break;
    }
    case P_CHANGES:
        paint_header(a, tr("Changes"), tr("What waits to be applied"), 0, lm_theme.icon_editor, "+-");
        break;
    case P_HISTORY:
        paint_header(a, tr("History"), tr("What was changed from this window"), 0, lm_theme.icon_timer, tr("Und"));
        break;
    case P_AI:
        paint_header(a, tr("Assistant"), tr("Claude reads the journal lines you choose"), 0, lm_theme.icon_editor, "AI");
        break;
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
    case P_LOGS: hint = tr("Ctrl+F search   Esc clears it   Ctrl+R read again   PgUp / PgDn scroll   Left / Right long lines"); break;
    case P_SERVICE: hint = tr("The switch turns the service on or off (and at boot)   A settings file is edited as a copy"); break;
    case P_CHANGES: hint = tr("Apply writes the file, checks it and takes it into use   Left / Right long lines"); break;
    case P_HISTORY: hint = tr("Ctrl+Z undo   Ctrl+Shift+Z / Ctrl+Y redo"); break;
    case P_AI: hint = tr("Enter sends the question   Esc leaves a field   Nothing leaves this machine until you press Send"); break;
    case P_SVCS: hint = tr("Click a service to open its page   Ctrl+F filter"); break;
    default: hint = tr("Up / Down: the sidebar   Ctrl+R read again   Ctrl+Q close"); break;
    }
    if (a->msg[0] && lm_mono_ms() < a->msg_until)
        wlwin_text(w, 10, bottom + 4, a->msg, 1, lm_theme.caution, w->bw - 20);
    else
        wlwin_text(w, 10, bottom + 4, !a->units_ready || a->action_busy || (a->page == P_LOGS && a->log_loading) ? tr("Working ...") : hint, 1, COL_DIM,
                   w->bw - 20);
    paint_rail(a);                                                      /* (last but the card: a button's name lies over the sidebar) */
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
    if (a->page == P_TIMERS) {
        fprintf(f, "backups n=%d\n", a->nbk);
        for (int i = 0; i < a->nbk; i++)
            fprintf(f, "backup %d %s src=%s dest=%s at=%02d:%02d keep=%d last=%s copies=%d newest=%s size=%lld\n", i, a->bk[i].name, a->bk[i].src, a->bk[i].dest, a->bk[i].hour,
                    a->bk[i].minute, a->bk[i].keep, a->bk_last[i], a->bk_copies[i], a->bk_newest[i], a->bk_size[i]);
        fprintf(f, "ucron state=%d n=%d err=%s\n", a->uc_state, a->nucron, a->uc_err);
        for (int i = 0; i < a->nucron; i++)
            fprintf(f, "ucronjob %d %s line=%d when=%s hash=%x cmd=%s\n", i, a->ucron[i].user, a->ucron[i].lineno, a->ucron[i].when, a->ucron[i].hash, a->ucron[i].cmd);
        fprintf(f, "cron n=%d\n", a->ncron);
        for (int i = 0; i < a->ncron; i++) {
            char plain[96];
            srv_cron_describe(a->cron[i].when, plain, sizeof(plain));
            fprintf(f, "cronjob %d %s:%d user=%s when=%s plain=%s cmd=%s\n", i, a->cron[i].file, a->cron[i].lineno, a->cron[i].user, a->cron[i].when, plain, a->cron[i].cmd);
        }
        fprintf(f, "timers state=%d n=%d err=%s\n", a->tm_state, a->ntm, a->tm_err);
        for (int i = 0; i < a->ntm; i++)
            fprintf(f, "timer %d %s activates=%s next=%lld last=%lld enabled=%d\n", i, a->tm[i].unit, a->tm[i].activates, a->tm[i].next_us, a->tm[i].last_us, a->tm[i].enabled);
    }
    if (a->page == P_DISKS) {
        fprintf(f, "drives state=%d n=%d err=%s\n", a->blk_state, a->nblk, a->blk_err);
        for (int i = 0; i < a->nblk; i++)
            fprintf(f, "blk %d %s type=%s depth=%d size=%llu fs=%s label=%s mount=%s nmount=%d model=%s rm=%d rota=%d\n", i, a->blk[i].name, a->blk[i].type, a->blk[i].depth,
                    a->blk[i].size, a->blk[i].fstype, a->blk[i].label, a->blk[i].mount, a->blk[i].nmount, a->blk[i].model, a->blk[i].rm, a->blk[i].rota);
        for (int i = 0; i < a->nblk; i++) {
            bool hp = false;
            unsigned long long fb = 0;
            if (blk_table_free(a, i, &hp, &fb))
                fprintf(f, "tablefree %s parts=%d free=%llu\n", a->blk[i].name, hp ? 1 : 0, fb);
            if (blk_deletable(a, i))
                fprintf(f, "deletable %s\n", a->blk[i].name);
        }
        fprintf(f, "fstab there=%d lines=%d\n", a->fstab_there ? 1 : 0, a->nfl);
        for (int i = 0; i < a->nfl; i++)
            fprintf(f, "fline %d %s %s %s\n", i, a->fl[i].spec, a->fl[i].dir, a->fl[i].type);
        for (int i = 0; i < a->nsmart; i++)
            if (a->smart[i].s.selftest[0])
                fprintf(f, "selftest %s running=%d hours=%lld text=%s\n", a->smart[i].dev, a->smart[i].s.selftest_running ? 1 : 0, a->smart[i].s.selftest_hours, a->smart[i].s.selftest);
        for (int i = 0; i < a->nsmart; i++)
            fprintf(f, "smart %s health=%s temp=%d hours=%lld used=%d realloc=%lld pending=%lld err=%s\n", a->smart[i].dev, a->smart[i].s.health, a->smart[i].s.temp_c,
                    a->smart[i].s.hours, a->smart[i].s.used_pct, a->smart[i].s.realloc, a->smart[i].s.pending, a->smart[i].err);
    }
    fprintf(f, "page=%s tab=%d units=%d ready=%d confirm=%d busy=%d\n", PAGE_NAMES[a->page], a->host_tab, a->nu, a->units_ready ? 1 : 0, a->confirm,
            a->action_busy ? 1 : 0);
    fprintf(f, "session %d why=%s\n", a->sess.state, a->login_why);
    fprintf(f, "history undo=%d redo=%d\n", a->nhist[0], a->nhist[1]);
    for (int s = 0; s < 2; s++)
        for (int i = 0; i < a->nhist[s]; i++)
            fprintf(f, "step %s %s\n", s ? "redo" : "undo", a->hist[s][i]->what);
    if (a->page == P_SERVICE) {
        for (int i = 0; i < a->ncf; i++)
            fprintf(f, "cfile %d dir=%d more=%d %s\n", i, a->cf[i].dir ? 1 : 0, a->cf[i].more, a->cf[i].path);
        if (is_smb(cur_entry(a)) && a->smb_scanned) {
            fprintf(f, "smb shares=%d there=%d changes=%d\n", a->nsh, a->smb_there ? 1 : 0, smb_changes(a));
            for (int i = 0; i < a->nsh; i++)
                fprintf(f, "share %d %s ro=%d guest=%d path=%s users=%s comment=%s\n", i, a->sh[i].name, a->sh[i].ro, a->sh[i].guest, a->sh[i].path, a->sh[i].users, a->sh[i].comment);
        }
        if (is_nfs(cur_entry(a)) && a->nfs_scanned) {
            fprintf(f, "nfs exports=%d there=%d changes=%d\n", a->nnx, a->nfs_there ? 1 : 0, nfs_changes(a));
            for (int i = 0; i < a->nnx; i++)
                fprintf(f, "export %d %s ro=%d line=%d who=%s\n", i, a->nx[i].path, a->nx[i].ro, a->nx[i].lineno, a->nx[i].who);
        }
        if (is_mail(cur_entry(a))) {
            fprintf(f, "mailq state=%d n=%d err=%s\n", a->mq_state, a->nmq, a->mq_err);
            for (int i = 0; i < a->nmq; i++)
                fprintf(f, "letter %d %s queue=%s size=%lld from=%s to=%s n=%d reason=%s\n", i, a->mq[i].id, a->mq[i].queue, a->mq[i].size, a->mq[i].sender, a->mq[i].rcpt, a->mq[i].nrcpt, a->mq[i].reason);
        }
        if (is_ctr(cur_entry(a))) {
            fprintf(f, "ctr state=%d n=%d err=%s\n", a->ctr_state, a->nctr, a->ctr_err);
            for (int i = 0; i < a->nctr; i++)
                fprintf(f, "container %d %s %s kind=%s state=%s running=%d image=%s info=%s\n", i, a->ctr[i].engine, a->ctr[i].name, a->ctr[i].kind, a->ctr[i].state,
                        a->ctr[i].running ? 1 : 0, a->ctr[i].image, a->ctr[i].info);
            fprintf(f, "dimages n=%d v=%d err=%s\n", a->ndimg, a->ndvol, a->dimg_err);
            for (int i = 0; i < a->ndimg; i++)
                fprintf(f, "dimage %d %s name=%s size=%s created=%s\n", i, a->dimg[i].id, a->dimg[i].name, a->dimg[i].size, a->dimg[i].created);
            for (int i = 0; i < a->ndvol; i++)
                fprintf(f, "dvolume %d %s driver=%s\n", i, a->dvol[i].name, a->dvol[i].driver);
            if (a->ctr_log_for[0]) {
                int nl = 0;
                for (const char *l = a->ctr_log ? a->ctr_log : ""; *l; l += strcspn(l, "\n") + (l[strcspn(l, "\n")] ? 1 : 0))
                    nl++;
                fprintf(f, "ctrlog %s wait=%d lines=%d err=%s\n", a->ctr_log_for, a->ctr_log_wait ? 1 : 0, nl, a->ctr_log_err);
                int k = 0;
                for (const char *l = a->ctr_log ? a->ctr_log : ""; *l; l += strcspn(l, "\n") + (l[strcspn(l, "\n")] ? 1 : 0))
                    fprintf(f, "ctrlogline %d %.*s\n", k++, (int)strcspn(l, "\n"), l);
            }
        }
        if (is_smb(cur_entry(a))) {
            fprintf(f, "smbu state=%d err=%s", a->smbu_state, a->smbu_err);
            for (int i = 0; i < a->nsmbu; i++)
                fprintf(f, " name=%s", a->smbu[i]);
            fprintf(f, "\n");
        }
        if (is_web(cur_entry(a)) && a->web_scanned) {
            fprintf(f, "web sites=%d mods=%d open=%d filter=%s\n", a->nsite, a->nmod, a->web_mods_open ? 1 : 0, a->web_filter);
            for (int i = 0; i < a->nsite; i++)
                fprintf(f, "site %d %s on=%d ssl=%d server=%s root=%s\n", i, a->site[i].name, a->site[i].on ? 1 : 0, a->site[i].ssl ? 1 : 0, a->site[i].server, a->site[i].root);
            for (int i = 0; i < a->nmod; i++)
                fprintf(f, "mod %d %s on=%d\n", i, a->mod[i].name, a->mod[i].on ? 1 : 0);
        }
        if (a->fm && a->fm_state) {
            fprintf(f, "form %s state=%d differs=%d path=%s err=%s\n", a->fm->title, a->fm_state, fm_differs(a) ? 1 : 0, a->fm_path, a->fm_err);
            for (int i = 0; i < a->fm->nf; i++)
                fprintf(f, "fmval %d %s=%s now=%s\n", i, a->fm->f[i].key, a->fm_v[i], a->fm_now[i]);
        }
        if (is_fw(cur_entry(a))) {
            fprintf(f, "fw state=%d on=%d in=%s out=%s rules=%d ssh=%d act=%d proto=%d err=%s\n", a->fw_state, a->fw_on ? 1 : 0, a->fw_in, a->fw_out, a->fw.n,
                    fw_lets_ssh_in(a) ? 1 : 0, a->f_act, a->f_proto, a->fw_err);
            for (int i = 0; i < a->fw.n; i++)
                fprintf(f, "fwrule %d %d %d %s|%s|%s\n", i, a->fw.r[i].num, fw_hidden(a, i) ? 1 : 0, a->fw.r[i].to, a->fw.r[i].action, a->fw.r[i].from);
        }
        if (is_net(cur_entry(a)))
            fprintf(f, "net state=%d if=%s dhcp=%d addr=%s gw=%s dns=%s differs=%d err=%s\n", a->net_state, a->n_if, a->n_dhcp ? 1 : 0, a->n_addr, a->n_gw,
                    a->n_dns, net_differs(a) ? 1 : 0, a->net_err);
        if (is_ssh(cur_entry(a))) {
            fprintf(f, "ssh valid=%d port=%s password=%d root=%d err=%s\n", a->ssh_valid ? 1 : 0, a->f_port, a->f_pw, a->f_root, a->ssh_err);
            int shown[SRV_SSH_PORTS], ns = service_ports(a, cur_entry(a), shown);
            fprintf(f, "ports");                                        /* what the Ports row lists, each with whether it is open */
            for (int i = 0; i < ns; i++)
                fprintf(f, " %d=%s", shown[i], port_open(a, shown[i]) ? "open" : "closed");
            fprintf(f, "\n");
        }
    }
    if (a->page == P_UPDATES) {
        fprintf(f, "apt loaded=%d n=%d security=%d kept=%d running=%d verb=%s status=%d result=%s stamp=%lld\n", a->apt.loaded ? 1 : 0, a->apt.list.n, a->apt.list.security,
                a->apt.list.nkept, a->apt.running ? 1 : 0, a->apt.run_verb, a->apt.status, a->apt.result, a->apt.stamp);
        for (int i = 0; i < a->apt.list.n && i < 50; i++)
            fprintf(f, "aptpkg %s %s %s %d\n", a->apt.list.p[i].name, a->apt.list.p[i].from, a->apt.list.p[i].to, a->apt.list.p[i].security ? 1 : 0);
        for (const char *p = a->apt.tail; *p; p += strcspn(p, "\n") + (p[strcspn(p, "\n")] ? 1 : 0))
            fprintf(f, "apttail %.*s\n", (int)strcspn(p, "\n"), p);
    }
    if (a->page == P_AI) {
        fprintf(f, "ai state=%d enabled=%d key=%d focus=%d lines=%d marks=%d question=%s what=%s err=%s\n", a->ai.state, a->ai.enabled ? 1 : 0,
                a->ai.key_known ? 1 : 0, a->ai.focus, a->ai.lines, a->ai.marks, a->ai.question, a->ai.what, a->ai.err);
        for (const char *p = a->ai.ctx; *p; p += strcspn(p, "\n") + (p[strcspn(p, "\n")] ? 1 : 0))
            fprintf(f, "aictx %.*s\n", (int)strcspn(p, "\n"), p);
        for (const char *p = a->ai.answer; *p; p += strcspn(p, "\n") + (p[strcspn(p, "\n")] ? 1 : 0))
            fprintf(f, "aianswer %.*s\n", (int)strcspn(p, "\n"), p);
        if (a->ai.copied[0])
            fprintf(f, "aicopied %s\n", a->ai.copied);
    }
    for (int i = 0; i < SRV_MAX_DRAFTS; i++) {
        const struct srv_draft *d = &a->drafts.d[i];
        if (!d->used || !d->changed)
            continue;
        fprintf(f, "change %d %s lines=%d\n", i, d->path, a->ndiff[i]);
        fprintf(f, "changeerr %d %.*s\n", i, (int)strcspn(d->err, "\n"), d->err);
        for (int j = 0; j < a->ndiff[i] && j < 60; j++)
            fprintf(f, "diff %c %.*s\n", a->diff[i][j].tag, a->diff[i][j].len, a->diff[i][j].text);
    }
    for (int i = 0; i < a->nhits; i++) {
        const struct hit *h = &a->hits[i];
        if (h->kind != H_SIDE && h->kind != H_ALLROW)
            fprintf(f, "hit %s %d %d %d %d %d\n", HIT_NAMES[h->kind], h->arg, h->x + a->win.inx, h->y, h->w, h->h);
    }
    if (a->confirm == C_ACCT) {
        struct wlcard c;
        card_rect(a, &c);
        fprintf(f, "acct act=%d name=%s focus=%d home=%d err=%s\n", a->acct.act, a->acct.name, a->acct.focus, a->acct.home ? 1 : 0, a->acct.err);
        for (int i = 0; i < 3; i++)
            fprintf(f, "acctfield %d %s len=%zu\n", i, acct_secret(a->acct.act, i) ? "*" : a->acct.f[i], strlen(a->acct.f[i]));
        for (int i = 0; i < (acct_nfields(a->acct.act) ? acct_nfields(a->acct.act) : 1); i++) {
            int fx, fy, fw;
            acct_field_rect(&c, i, &fx, &fy, &fw);
            fprintf(f, "acctrect %d %d %d %d %d\n", i, fx + a->win.inx, fy, fw, 28);
        }
    }
    if (a->confirm) {
        struct wlcard c;
        card_rect(a, &c);
        for (int k = 0; k < 2; k++) {
            int x, y, bw, bh;
            wlcard_button_rect(&c, k, 2, &x, &y, &bw, &bh);
            fprintf(f, "button %d %d %d %d %d\n", k, x + a->win.inx, y, bw, bh);
        }
    }
    {
        struct wlrail r;
        server_rail(a, &r);
        int ys[WLRAIL_MAX];
        wlrail_layout(&r, ys);
        static const char *const names[] = { "login", "undo", "redo" };
        for (int i = 0; i < r.n; i++)
            if (ys[i] >= 0)
                fprintf(f, "rail %s %d %d %d %d idle=%d %s\n", names[i], (WLRAIL_W - WLRAIL_D) / 2, ys[i], WLRAIL_D, WLRAIL_D, r.it[i].idle ? 1 : 0,
                        r.it[i].tip);
    }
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
    fprintf(f, "msg=%s\n", a->msg[0] && lm_mono_ms() < a->msg_until ? a->msg : "");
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
    msg(a, "%s", tr("Reading again ..."));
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
    case H_FILE:
        press_file(a, h->arg);
        break;
    case H_LOGIN:
        press_login(a);
        break;
    case H_REVIEW:
        go_page(a, P_CHANGES, 0);
        break;
    case H_RESTORE:
        if (h->arg < a->ncf)
            ask_restore(a, a->cf[h->arg].path);
        break;
    case H_APPLY:
        apply_draft(a, h->arg);
        break;
    case H_EDIT:
        if (a->drafts.d[h->arg].used)
            edit_draft(a, &a->drafts.d[h->arg]);
        break;
    case H_DISCARD:
        if (a->drafts.d[h->arg].used && a->drafts.d[h->arg].changed && !a->action_busy) {
            struct srv_draft *d = &a->drafts.d[h->arg];
            struct step *s = step_new(ST_DISCARD, d->path);
            bool kept = s && (!strcmp(d->base, "-") || step_text(s, 0, d->orig, d->norig)) && step_text(s, 1, d->now, d->nnow);
            msg(a, tr("The change of %s is discarded%s"), d->path, kept ? tr("  -  Ctrl+Z brings it back") : "");
            srv_draft_discard(d);
            if (kept) {
                snprintf(s->what, sizeof(s->what), tr("Discarded a change of %s"), s->path);
                step_done_new(a, s);
            } else {
                step_free(s);
            }
            changes_refresh(a);
        }
        break;
    case H_UADD:
        acct_act(a, ACT_ADD, "", 0);
        break;
    case H_UPASS:
    case H_UDEL:
    case H_UADMIN:
        if (h->arg >= 0 && h->arg < a->nusers) {
            const struct user *u = &a->users[h->arg];
            acct_act(a, h->kind == H_UPASS ? ACT_PASS : h->kind == H_UDEL ? ACT_DEL : ACT_ADMIN, u->name, u->admin ? 0 : 1);
        }
        break;
    case H_DISKMOUNT:
        if (h->arg >= 0 && h->arg < a->nblk)
            disk_mount(a, &a->blk[h->arg], !a->blk[h->arg].nmount);
        break;
    case H_DISKTABLE:
        if (h->arg >= 0 && h->arg < a->nblk && blk_table_free(a, h->arg, NULL, NULL))
            acct_act(a, ACT_NEWTABLE, a->blk[h->arg].name, 0);
        break;
    case H_DISKNEWPART:
        if (h->arg >= 0 && h->arg < a->nblk && blk_table_free(a, h->arg, NULL, NULL))
            acct_act(a, ACT_NEWPART, a->blk[h->arg].name, 0);
        break;
    case H_DISKDELPART:
        if (h->arg >= 0 && h->arg < a->nblk && blk_deletable(a, h->arg))
            acct_act(a, ACT_DELPART, a->blk[h->arg].name, 0);
        break;
    case H_DISKFMT:
        if (h->arg >= 0 && h->arg < a->nblk && blk_formattable(&a->blk[h->arg]))
            acct_act(a, ACT_FORMAT, a->blk[h->arg].name, 0);
        break;
    case H_DISKBOOT:
        if (h->arg >= 0 && h->arg < a->nblk)
            disk_boot(a, &a->blk[h->arg]);
        break;
    case H_CTRACT:
        if (h->arg >= 0 && h->arg / 3 < a->nctr)
            ctr_act(a, a->ctr[h->arg / 3].engine, a->ctr[h->arg / 3].name, h->arg % 3);
        break;
    case H_UCRONNEW:
        acct_act(a, ACT_NEWCRON, "", 0);
        break;
    case H_UCRONDEL:
        if (h->arg >= 0 && h->arg < a->nucron)
            ucron_del_ask(a, &a->ucron[h->arg]);
        break;
    case H_IMGDEL:
        if (h->arg >= 0 && h->arg < a->ndimg)
            dimg_remove_ask(a, true, h->arg);
        break;
    case H_VOLDEL:
        if (h->arg >= 0 && h->arg < a->ndvol)
            dimg_remove_ask(a, false, h->arg);
        break;
    case H_BKNEW:
        acct_act(a, ACT_NEWBACKUP, "", 0);
        break;
    case H_BKRUN:
        backup_run(a, h->arg);
        break;
    case H_BKDEL:
        if (h->arg >= 0 && h->arg < a->nbk)
            backup_del_ask(a, &a->bk[h->arg]);
        break;
    case H_MAILFLUSH:
        mail_flush(a);
        break;
    case H_MAILDEL:
        if (h->arg >= 0 && h->arg < a->nmq)
            mail_del_ask(a, &a->mq[h->arg]);
        break;
    case H_MAILLOOK:
        a->mq_state = 0;
        break;
    case H_CRONFILE:
        if (h->arg >= 0 && h->arg < a->ncron)
            edit_file(a, a->cron[h->arg].file);
        break;
    case H_TMTOGGLE:
    case H_TMRUN:
        if (h->arg >= 0 && h->arg < a->ntm)
            timer_act(a, a->tm[h->arg].unit, h->kind == H_TMRUN);
        break;
    case H_CTRLOG:
        if (h->arg >= 0 && h->arg < a->nctr) {
            ctr_log_open(a, &a->ctr[h->arg]);
        } else {
            a->ctr_log_for[0] = 0;
            free(a->ctr_log);
            a->ctr_log = NULL;
        }
        break;
    case H_CTRDEL:
        if (h->arg >= 0 && h->arg < a->nctr)
            ctr_remove_ask(a, &a->ctr[h->arg]);
        break;
    case H_CTRLOOK:
        a->ctr_state = 0;
        break;
    case H_DISKTEST:
        if (h->arg >= 0 && h->arg < a->nblk)
            disk_selftest(a, a->blk[h->arg].name);
        break;
    case H_DISKHEALTH:
        if (h->arg >= 0 && h->arg < a->nblk)
            disk_health(a, a->blk[h->arg].name);
        break;
    case H_SMBADD:
        acct_act(a, ACT_SMBADD, "", 0);
        break;
    case H_SMBPASS:
    case H_SMBDEL:
        if (h->arg >= 0 && h->arg < a->nsmbu)
            acct_act(a, h->kind == H_SMBPASS ? ACT_SMBPASS : ACT_SMBDEL, a->smbu[h->arg], 0);
        break;
    case H_GADD:
        acct_act(a, ACT_GADD, "", 0);
        break;
    case H_GDEL:
        if (h->arg >= 0 && h->arg < a->ngroups)
            acct_act(a, ACT_GDEL, a->groups[h->arg].name, 0);
        break;
    case H_GMEM:
        if (h->arg >= 0 && h->arg < a->ngroups) {
            bool same = !strcmp(a->grp_open, a->groups[h->arg].name);
            snprintf(a->grp_open, sizeof(a->grp_open), "%s", same ? "" : a->groups[h->arg].name);
        }
        break;
    case H_MEMBER: {
        const struct group *g = find_group(a, a->grp_open);
        if (g && h->arg >= 0 && h->arg < a->nusers) {
            char both[100];
            snprintf(both, sizeof(both), "%s %s", g->name, a->users[h->arg].name);
            acct_act(a, ACT_MEMBER, both, is_member(&a->users[h->arg], g) ? 0 : 1);
        }
        break;
    }
    case H_UNDO:
        ask_history(a, 0);
        break;
    case H_REDO:
        ask_history(a, 1);
        break;
    case H_PORT:
        a->pfocus = true;
        break;
    case H_AIASK:
        ai_prepare(a, NULL, NULL, NULL, true);
        break;
    case H_AIALERT:
        ai_explain_alert(a, h->arg);
        break;
    case H_AICOPY:
        ai_copy(a, h->arg);
        break;
    case H_AIUPDATES:
        ai_explain_updates(a);
        break;
    case H_REBOOT:
        reboot_ask(a);
        break;
    case H_APTCHECK:
        apt_send(a, 0);
        break;
    case H_APTUP:
        if (a->sess.state != SS_ON)
            open_login(a, PEND_APT, 1, NULL);
        else
            apt_ask(a, 1);
        break;
    case H_APTFULL:
        if (a->sess.state != SS_ON)
            open_login(a, PEND_APT, 2, NULL);
        else
            apt_ask(a, 2);
        break;
    case H_APTREMOVE:
        apt_send(a, 3);
        break;
    case H_AIFIELD:
        a->ai.focus = h->arg;
        a->sfocus = a->pfocus = a->wfocus = false;
        a->nfocus = a->ffocus = a->fm_focus = 0;
        break;
    case H_AISET:
        open_program(a, "mellagui-settings", NULL);
        break;
    case H_AISEND:
        ai_send(a);
        break;
    case H_AICANCEL:
        ai_cancel(a);
        break;
    case H_NIF:
    case H_NMODE:
    case H_NFIELD:
        if (h->kind == H_NIF) {
            char nm[6][24];
            int ni = net_ifs(a, nm, 6);
            if (h->arg >= 0 && h->arg < ni && strcmp(a->n_if, nm[h->arg])) {
                snprintf(a->n_if, sizeof(a->n_if), "%s", nm[h->arg]);
                a->net_touched = true;
            }
        } else if (h->kind == H_NMODE) {
            a->n_dhcp = h->arg == 0;
            a->net_touched = true;
            a->nfocus = 0;
        } else {
            a->nfocus = h->arg;
            a->pfocus = a->sfocus = false;
        }
        break;
    case H_NSAVE:
        net_save(a);
        break;
    case H_FWON:
        fw_turn(a, h->arg);
        break;
    case H_FWIN:
    case H_FWOUT:
        fw_default(a, h->kind == H_FWOUT, h->arg);
        break;
    case H_FWDEL:
        fw_delete(a, h->arg);
        break;
    case H_FWACT:
        a->f_act = h->arg;
        break;
    case H_FWPROTO:
        a->f_proto = h->arg;
        break;
    case H_FWFIELD:
        a->ffocus = h->arg;
        a->pfocus = a->sfocus = false;
        a->nfocus = 0;
        break;
    case H_FWADD:
        fw_add(a);
        break;
    case H_FMFIELD:
        a->fm_focus = h->arg + 1;
        a->pfocus = a->sfocus = false;
        a->nfocus = a->ffocus = 0;
        break;
    case H_FMOPT:
        if (a->fm && a->fm_state == 2 && h->arg / 8 < a->fm->nf) {
            const struct srv_field *f = &a->fm->f[h->arg / 8];
            char lab[4][24];
            int n = fm_options(f, lab), o = h->arg % 8;
            snprintf(a->fm_v[h->arg / 8], SRV_FORM_VAL, "%s", o > 0 && o < n ? lab[o] : "");
        }
        break;
    case H_FMSAVE:
        fm_save(a);
        break;
    case H_NFSNEW:
        acct_open_card(a, ACT_NEWEXPORT, "");
        break;
    case H_NFSREVIEW:
        go_page(a, P_CHANGES, 0);
        break;
    case H_NFSEDIT:
        nfs_open_edit(a, h->arg);
        break;
    case H_NFSFILES:
        if (h->arg >= 0 && h->arg < a->nnx) {
            char real[PATH_MAX];
            sys_path(a->nx[h->arg].path, real, sizeof(real));
            open_program(a, "mellagui-files", real);
            msg(a, tr("Opened %s"), a->nx[h->arg].path);
        }
        break;
    case H_NFSRO:
        if (h->arg / 2 < a->nnx)
            nfs_set_ro(a, a->nx[h->arg / 2].lineno, h->arg % 2 == 0);
        break;
    case H_NFSDEL:
        if (h->arg >= 0 && h->arg < a->nnx) {
            webop_none(a);
            a->webop.nfs = true;
            snprintf(a->webop.name, sizeof(a->webop.name), "%d", a->nx[h->arg].lineno);
            a->confirm = C_WEB;
            a->card_hover = a->card_down = -1;
            a->sfocus = a->pfocus = a->wfocus = false;
        }
        break;
    case H_SHNEW:
        acct_open_card(a, ACT_NEWSHARE, "");
        break;
    case H_SHREVIEW:
        go_page(a, P_CHANGES, 0);
        break;
    case H_SHEDIT:
        smb_open_edit(a, h->arg);
        break;
    case H_SHFILES:
        if (h->arg >= 0 && h->arg < a->nsh && a->sh[h->arg].path[0]) {
            char real[PATH_MAX];
            sys_path(a->sh[h->arg].path, real, sizeof(real));
            open_program(a, "mellagui-files", real);
            msg(a, tr("Opened %s"), a->sh[h->arg].path);
        }
        break;
    case H_SHRO:
    case H_SHGUEST:
        if (h->kind == H_SHRO ? h->arg / 2 < a->nsh : h->arg < a->nsh) {
            const struct srv_smb_share *s = &a->sh[h->kind == H_SHRO ? h->arg / 2 : h->arg];
            char name[48];
            snprintf(name, sizeof(name), "%s", s->name);
            if (h->kind == H_SHRO)
                smb_key(a, name, tr("read only"), h->arg % 2 ? "no" : "yes");
            else
                smb_key(a, name, tr("guest ok"), s->guest == 1 ? "no" : "yes");
        }
        break;
    case H_SHDEL:
        if (h->arg >= 0 && h->arg < a->nsh) {
            webop_none(a);
            a->webop.share = true;
            snprintf(a->webop.name, sizeof(a->webop.name), "%s", a->sh[h->arg].name);
            a->confirm = C_WEB;
            a->card_hover = a->card_down = -1;
            a->sfocus = a->pfocus = a->wfocus = false;
        }
        break;
    case H_WEBFILTER:
        a->wfocus = true;
        a->sfocus = a->pfocus = false;
        a->nfocus = a->ffocus = a->fm_focus = 0;
        break;
    case H_WEBMODS:
        a->web_mods_open = !a->web_mods_open;
        break;
    case H_WEBNEW:
        acct_open_card(a, ACT_NEWSITE, "");
        break;
    case H_SITE:
    case H_MOD: {
        bool mod = h->kind == H_MOD;
        const struct webitem *it = h->arg >= 0 && h->arg < (mod ? a->nmod : a->nsite) ? &(mod ? a->mod : a->site)[h->arg] : NULL;
        if (it)
            web_ask(a, mod, it->name, !it->on);
        break;
    }
    case H_WEBEDIT:
    case H_WEBFILES:
        if (h->arg >= 0 && h->arg < a->nsite) {
            const struct webitem *it = &a->site[h->arg];
            char path[200], real[PATH_MAX];
            if (h->kind == H_WEBFILES) {
                sys_path(it->root, real, sizeof(real));
                open_program(a, "mellagui-files", real);
                msg(a, tr("Opened %s"), it->root);
            } else {
                snprintf(path, sizeof(path), "/etc/apache2/sites-available/%s.conf", it->name);
                edit_file(a, path);
            }
        }
        break;
    case H_SSHPW:
        a->f_pw = h->arg;
        break;
    case H_SSHROOT:
        a->f_root = h->arg;
        break;
    case H_SSHSAVE:
        ssh_save(a);
        break;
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
        } else if (al->kind == A_UPDATES || al->kind == A_REBOOT) {
            go_page(a, P_UPDATES, 0);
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
    switch (a->confirm) {
    case C_OFF:
        a->confirm = C_NONE;
        if (k == 1)
            switch_unit(a, a->confirm_unit, false);
        break;
    case C_LOGIN:
        if (k == 1) {
            login_submit(a);
        } else {
            if (a->sess.state == SS_AUTH)
                srvsess_logout(&a->sess);
            explicit_bzero(a->password, sizeof(a->password));
            a->pend.what = PEND_NONE;
            a->confirm = C_NONE;
        }
        break;
    case C_GUARD:                                       /* the card stays until the helper says it is done */
        if (!srvsess_send(&a->sess, k == 1 ? T_CONFIRM : T_REVERT, NULL, 0, "%s", k == 1 ? "confirm" : "revert"))
            still_busy(a);
        break;
    case C_RESTORE:
        a->confirm = C_NONE;
        if (k == 1 && !a->action_busy) {
            struct step *s = step_new(ST_FILE, a->asked);
            if (s && srvsess_send(&a->sess, T_PREV, NULL, 0, "previous %s", a->asked)) {
                snprintf(s->what, sizeof(s->what), tr("Put back the previous version of %s"), s->path);
                a->op.s = s;
                a->op.side = -1;
                a->op.draft = -1;
                a->action_busy = true;
            } else {
                step_free(s);
                still_busy(a);
            }
        }
        break;
    case C_HIST:
        a->confirm = C_NONE;
        if (k == 1)
            run_history(a);
        break;
    case C_APT:
        a->confirm = C_NONE;
        if (k == 1)
            apt_send(a, a->apt.verb);
        break;
    case C_REBOOT:
        a->confirm = C_NONE;
        if (k == 1 && !srvsess_send(&a->sess, T_POWER, NULL, 0, "power restart"))
            still_busy(a);
        break;
    case C_WEB:
        a->confirm = C_NONE;
        if (k == 1 && a->webop.ucron)
            ucron_del(a, a->webop.name);
        else if (k == 1 && a->webop.backup)
            backup_del(a, a->webop.name);
        else if (k == 1 && a->webop.mail)
            mail_del(a, a->webop.name);
        else if (k == 1 && a->webop.ctr)
            ctr_remove(a, a->webop.name);
        else if (k == 1 && a->webop.nfs)
            nfs_remove(a, atoi(a->webop.name));
        else if (k == 1 && a->webop.share)
            smb_remove(a, a->webop.name);
        else if (k == 1)
            web_send(a, a->webop.mod, a->webop.name, false);
        break;
    case C_ACCT:
        if (k == 1) {
            acct_submit(a);
        } else {
            acct_wipe(a);
            a->confirm = C_NONE;
        }
        break;
    default:
        a->confirm = C_NONE;
        if (k == 1)
            a->win.running = false;
        break;
    }
    a->win.redraw = true;
}

/* A press inside the account card: a field gets the caret, the checkbox turns. True when it was on one. */
static bool acct_click(struct app *a, const struct wlcard *c)
{
    int nf = acct_nfields(a->acct.act);
    for (int i = 0; i < (nf ? nf : 1); i++) {
        int fx, fy, fw;
        acct_field_rect(c, i, &fx, &fy, &fw);
        if (a->px < fx || a->px >= fx + fw || a->py < fy || a->py >= fy + 28)
            continue;
        if (!nf) {
            a->acct.home = !a->acct.home;
        } else {
            a->acct.focus = i;
            bool shift = (a->win.mods & LM_MOD_SHIFT) != 0;
            if (acct_secret(a->acct.act, i))
                wltext_click_secret(a->acct.f[i], (int)a->px - fx - 10, shift);
            else
                wltext_click(a->acct.f[i], (int)a->px - fx - 10, shift);
        }
        return true;
    }
    return false;
}

/* Closing with changes that wait asks first (a second try closes). */
static bool may_close(struct wlwin *w)
{
    struct app *a = w->data;
    if (!srv_drafts_changed(&a->drafts) || a->confirm == C_QUIT || a->confirm == C_GUARD)
        return true;
    a->confirm = C_QUIT;
    a->card_hover = a->card_down = -1;
    w->redraw = true;
    return false;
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
        a->hover = a->rhover = -1;
        wlrail_release(&a->ran);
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
        struct wlrail r;
        server_rail(a, &r);
        int rh = a->sb_drag || a->side_drag || a->hb_drag ? -1 : wlrail_at(&r, w->rpx, w->rpy);
        if (rh != a->rhover) {
            a->rhover = rh;
            w->redraw = true;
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
                int fx, fy, fw;
                field_rect(&c, &fx, &fy, &fw);
                if (k >= 0)
                    a->card_down = k;
                else if (a->confirm == C_LOGIN && a->px >= fx && a->px < fx + fw && a->py >= fy && a->py < fy + 28)
                    wltext_click_secret(a->password, (int)a->px - fx - 10, (w->mods & LM_MOD_SHIFT) != 0);
                else if (a->confirm == C_ACCT && acct_click(a, &c))
                    ;
                else if (wlcard_drag_press(w, &c, a->px, a->py))
                    ;
                else if (!wlcard_has(&c, (int)a->px, (int)a->py) && a->confirm != C_GUARD)
                    card_answer(a, 0);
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
            wlrail_release(&a->ran);                                    /* (the drop springs back) */
            w->redraw = true;
            break;
        }
        if (!left)
            break;
        struct wlrail rail;
        server_rail(a, &rail);
        int ri = wlrail_at(&rail, w->rpx, w->rpy);
        if (ri >= 0) {
            wlrail_press(&a->ran, ri, wlrail_now());
            a->sfocus = a->pfocus = false;
            if (ri == R_LOGIN)
                press_login(a);
            else
                ask_history(a, ri == R_REDO);
            w->redraw = true;
            break;
        }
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
        bool was_port = a->pfocus;
        if (h < 0 || a->hits[h].kind != H_PORT)
            a->pfocus = false;
        int was_ai = a->ai.focus;
        if (h < 0 || a->hits[h].kind != H_AIFIELD)
            a->ai.focus = 0;
        int was_fm = a->fm_focus;
        bool was_web = a->wfocus;
        if (h < 0 || a->hits[h].kind != H_FMFIELD)
            a->fm_focus = 0;
        if (h < 0 || a->hits[h].kind != H_WEBFILTER)
            a->wfocus = false;
        int was_net = a->nfocus, was_fw = a->ffocus;
        if (h < 0 || a->hits[h].kind != H_NFIELD)
            a->nfocus = 0;
        if (h < 0 || a->hits[h].kind != H_FWFIELD)
            a->ffocus = 0;
        if (h >= 0) {
            struct hit copy = a->hits[h];
            if (copy.kind == H_SEARCH && was_focus)
                wltext_click(a->page == P_SVCS ? a->all_filter : a->search, (int)a->px - copy.x - 10, (w->mods & LM_MOD_SHIFT) != 0);
            if (copy.kind == H_AIFIELD && was_ai == copy.arg)
                wltext_click(a->ai.question, (int)a->px - copy.x - 10, (w->mods & LM_MOD_SHIFT) != 0);
            if (copy.kind == H_WEBFILTER && was_web)
                wltext_click(a->web_filter, (int)a->px - copy.x - 10, (w->mods & LM_MOD_SHIFT) != 0);
            if (copy.kind == H_FMFIELD && was_fm == copy.arg + 1 && a->fm)
                wltext_click(a->fm_v[copy.arg], (int)a->px - copy.x - 10, (w->mods & LM_MOD_SHIFT) != 0);
            if (copy.kind == H_FWFIELD && was_fw == copy.arg) {
                char *buf;
                size_t max;
                fw_field(a, copy.arg, &buf, &max);
                wltext_click(buf, (int)a->px - copy.x - 10, (w->mods & LM_MOD_SHIFT) != 0);
            }
            if (copy.kind == H_NFIELD && was_net == copy.arg) {
                char *buf;
                size_t max;
                net_field(a, copy.arg, &buf, &max);
                wltext_click(buf, (int)a->px - copy.x - 10, (w->mods & LM_MOD_SHIFT) != 0);
            }
            if (copy.kind == H_PORT && was_port)
                wltext_click(a->f_port, (int)a->px - copy.x - 10, (w->mods & LM_MOD_SHIFT) != 0);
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
        else if (ks == LM_KS_Escape || (c == 'n' && a->confirm != C_LOGIN && !(a->confirm == C_ACCT && acct_nfields(a->acct.act))))
            card_answer(a, 0);
        else if (a->confirm == C_ACCT) {
            int nf = acct_nfields(a->acct.act);
            if (!nf) {
                if (c == 'h' || ks == ' ')
                    a->acct.home = !a->acct.home;
            } else if (ks == LM_KS_Tab) {
                a->acct.focus = (a->acct.focus + 1) % nf;
            } else {
                bool copies = (ctrl && (c == 'c' || c == 'x' || ks == LM_KS_Insert)) || (ks == LM_KS_Delete && (w->mods & LM_MOD_SHIFT));
                if (!(copies && acct_secret(a->acct.act, a->acct.focus)))
                    wltext_edit(&a->clip, a->acct.f[a->acct.focus], sizeof(a->acct.f[0]), ks, w->mods);
            }
        }
        else if (a->confirm == C_LOGIN && a->sess.state != SS_AUTH) {
            bool copies = (ctrl && (c == 'c' || c == 'x' || ks == LM_KS_Insert)) || (ks == LM_KS_Delete && (w->mods & LM_MOD_SHIFT));
            if (!copies)                                                /* (a password does not go to the clipboard) */
                wltext_edit(&a->clip, a->password, sizeof(a->password), ks, w->mods);
        }
        return;
    }
    if (ctrl && c == 'q') {
        if (may_close(w))
            w->running = false;
        return;
    }
    if (a->ai.focus) {
        if (ks == LM_KS_Escape || ks == LM_KS_Tab) {
            a->ai.focus = 0;
        } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
            a->ai.focus = 0;
            if (a->ai.state == 1 || a->ai.state == 3 || a->ai.state == 4)
                ai_send(a);
        } else {
            wltext_edit(&a->clip, a->ai.question, sizeof(a->ai.question), ks, w->mods);
        }
        return;
    }
    if (a->wfocus) {
        if (ks == LM_KS_Escape || ks == LM_KS_Return || ks == LM_KS_KP_Enter || ks == LM_KS_Tab)
            a->wfocus = false;
        else
            wltext_edit(&a->clip, a->web_filter, sizeof(a->web_filter), ks, w->mods);
        return;
    }
    if (a->fm_focus && a->fm) {
        int i = a->fm_focus - 1;
        if (ks == LM_KS_Escape) {
            a->fm_focus = 0;
        } else if (ks == LM_KS_Tab) {
            int k = i + 1;
            while (k < a->fm->nf && (a->fm->f[k].kind == FK_BOOL || a->fm->f[k].kind == FK_CHOICE))
                k++;
            a->fm_focus = k < a->fm->nf ? k + 1 : 0;
        } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
            a->fm_focus = 0;
            fm_save(a);
        } else {
            wltext_edit(&a->clip, a->fm_v[i], SRV_FORM_VAL, ks, w->mods);
        }
        return;
    }
    if (a->ffocus) {
        char *buf;
        size_t max;
        fw_field(a, a->ffocus, &buf, &max);
        if (ks == LM_KS_Escape) {
            a->ffocus = 0;
        } else if (ks == LM_KS_Tab) {
            a->ffocus = a->ffocus == 1 ? 2 : 0;
        } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
            a->ffocus = 0;
            fw_add(a);
        } else {
            wltext_edit(&a->clip, buf, max, ks, w->mods);
        }
        return;
    }
    if (a->nfocus) {
        char *buf;
        size_t max;
        net_field(a, a->nfocus, &buf, &max);
        if (ks == LM_KS_Escape) {
            a->nfocus = 0;
        } else if (ks == LM_KS_Tab) {
            a->nfocus = a->nfocus < 3 && !a->n_dhcp ? a->nfocus + 1 : 0;
        } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
            a->nfocus = 0;
            net_save(a);
        } else {
            wltext_edit(&a->clip, buf, max, ks, w->mods);
            a->net_touched = true;
        }
        return;
    }
    if (a->pfocus) {
        if (ks == LM_KS_Escape || ks == LM_KS_Tab) {
            a->pfocus = false;
        } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
            a->pfocus = false;
            ssh_save(a);
        } else {
            wltext_edit(&a->clip, a->f_port, sizeof(a->f_port) - 1, ks, w->mods);
            size_t k = 0;
            for (size_t i = 0; a->f_port[i]; i++)
                if ((a->f_port[i] >= '0' && a->f_port[i] <= '9') || a->f_port[i] == ',' || a->f_port[i] == ' ')
                    a->f_port[k++] = a->f_port[i];
            a->f_port[k] = 0;
        }
        return;
    }
    if (ctrl && c == 'r') {
        reload(a);
        return;
    }
    if (ctrl && (c == 'z' || c == 'y') && !a->sfocus) {
        ask_history(a, c == 'y' || (w->mods & LM_MOD_SHIFT) ? 1 : 0);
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
    {                                                                   /* the forms of the services: values, the file, and nothing else read back */
        const struct srv_form *fp = &FORMS[FM_F2B];
        char v[SRV_FORM_MAX][SRV_FORM_VAL], w[SRV_FORM_MAX][SRV_FORM_VAL];
        memset(v, 0, sizeof(v));
        snprintf(v[0], SRV_FORM_VAL, "1h");
        snprintf(v[2], SRV_FORM_VAL, "3");
        snprintf(v[4], SRV_FORM_VAL, "true");
        size_t n = 0;
        char *t = srv_form_render(fp, v, &n);
        CHECK(t && strstr(t, "[DEFAULT]\nbantime = 1h\nmaxretry = 3\n[sshd]\nenabled = true\n"));
        CHECK(t && srv_form_parse(fp, t, n, w) && !strcmp(w[0], "1h") && !strcmp(w[2], "3") && !strcmp(w[4], "true") && !w[1][0]);
        free(t);
        CHECK(!srv_form_parse(fp, "[DEFAULT]\nbantime = 1h\nactions = x\n", 34, w));
        CHECK(!srv_form_parse(fp, "bantime = 1h\n", 14, w));                  /* (no section) */
        CHECK(srv_form_value_ok(&PHP_FIELDS[0], "-1") && srv_form_value_ok(&PHP_FIELDS[0], "128M") && !srv_form_value_ok(&PHP_FIELDS[0], "12MB"));
        CHECK(!srv_form_value_ok(&PHP_FIELDS[3], "1x") && !srv_form_value_ok(&PHP_FIELDS[5], "yes") && !srv_form_value_ok(&PHP_FIELDS[6], "a\nb"));
        memset(v, 0, sizeof(v));                                        /* (Apache: "Key value" lines, no section) */
        snprintf(v[0], SRV_FORM_VAL, "60");
        snprintf(v[4], SRV_FORM_VAL, "Prod");
        t = srv_form_render(&FORMS[FM_WEB], v, &n);
        CHECK(t && strstr(t, "\nTimeout 60\nServerTokens Prod\n"));
        CHECK(t && srv_form_parse(&FORMS[FM_WEB], t, n, w) && !strcmp(w[0], "60") && !strcmp(w[4], "Prod") && !w[1][0]);
        free(t);
        CHECK(web_site_check("Bad Name", "a.org", "/var/www/a") && web_site_check("wiki", "wiki.example.org", "/var/www/wiki") == NULL);
        CHECK(web_site_check("wiki", "a b", "/var/www/a") && web_site_check("wiki", "a.org", "var/www") && web_site_check("wiki", "a.org", "/var/../etc"));
        {                                                               /* the shares of smb.conf: read as Samba reads them, changed line by line */
            const char *sm = "[global]\n   workgroup = X\n[homes]\n   read only = no\n\n[pics]\n    path = /srv/pics\n    ; keep\n    Read Only = yes\n    public = yes\n";
            struct srv_smb_share sh[8];
            {
                static const char *const lj = "{\"blockdevices\":[{\"name\":\"loop0\",\"type\":\"loop\",\"size\":10},{\"name\":\"sda\",\"type\":\"disk\",\"size\":1000,\"model\":\"M X  \","
                    "\"rota\":false,\"mountpoints\":[null],\"children\":[{\"name\":\"sda1\",\"type\":\"part\",\"size\":500,\"fstype\":\"ext4\",\"mountpoints\":[\"/\",\"/b\"]}]}]}";
                struct srv_blk bk[8];
                CHECK(srv_disk_parse(lj, bk, 8) == 2 && !strcmp(bk[0].name, "sda") && !strcmp(bk[0].model, "M X") && bk[0].depth == 0 && bk[1].depth == 1 && bk[1].nmount == 2 && !strcmp(bk[1].mount, "/"));
                CHECK(srv_disk_name_ok("nvme0n1") && !srv_disk_name_ok("sda1;rm") && !srv_disk_name_ok("../x") && !srv_disk_name_ok("a"));
                struct srv_smart sm2;
                CHECK(srv_smart_parse("SMART overall-health self-assessment test result: PASSED\n  5 Reallocated_Sector_Ct 0x0033 100 100 010 Pre-fail Always - 2\n"
                                      "  9 Power_On_Hours 0x0032 097 097 000 Old_age Always - 1234\n194 Temperature_Celsius 0x0022 066 050 000 Old_age Always - 34 (Min/Max 20/45)\n", &sm2) &&
                      !strcmp(sm2.health, "PASSED") && sm2.realloc == 2 && sm2.hours == 1234 && sm2.temp_c == 34 && sm2.pending == -1);
                CHECK(srv_smart_parse("SMART overall-health self-assessment test result: PASSED\nTemperature:                        35 Celsius\nPower On Hours:                     1,234\nPercentage Used:                    7%\n", &sm2) &&
                      sm2.temp_c == 35 && sm2.hours == 1234 && sm2.used_pct == 7);
                CHECK(!srv_smart_parse("nothing useful here\n", &sm2));
                {
                    struct srv_smart st;
                    CHECK(srv_smart_parse("SMART overall-health self-assessment test result: PASSED\n# 1  Short offline       Completed without error       00%     12345         -\n# 2  Extended offline    Completed: read failure       10%     12000         123\n", &st));
                    CHECK(!strcmp(st.selftest, "Short offline: Completed without error") && st.selftest_hours == 12345 && !st.selftest_running);
                    CHECK(srv_smart_parse("SMART overall-health self-assessment test result: PASSED\n# 1  Short offline       Self-test routine in progress 90%     12345         -\n", &st) && st.selftest_running);
                    CHECK(srv_smart_parse("SMART overall-health self-assessment test result: PASSED\nNo self-tests have been logged.\n", &st) && !st.selftest[0] && st.selftest_hours == -1);
                }
                {
                    static const char *const ex = "# e\n/srv/a 10.0.0.0/24(rw,sync) *(ro)\n\n/srv/b host\n";
                    struct srv_nfs_export nx[4];
                    CHECK(srv_nfs_parse(ex, strlen(ex), nx, 4) == 2 && nx[0].lineno == 2 && nx[0].ro == -1 && nx[1].lineno == 4 && nx[1].ro == 0 && !strcmp(nx[1].who, "host"));
                    size_t nl = 0;
                    char *o = srv_nfs_set_ro(ex, strlen(ex), 2, 1, &nl);
                    CHECK(o && strstr(o, "/srv/a 10.0.0.0/24(ro,sync) *(ro)\n") && strstr(o, "# e\n") && strstr(o, "/srv/b host\n"));
                    free(o);
                    o = srv_nfs_set_ro(ex, strlen(ex), 4, 1, &nl);
                    CHECK(o && strstr(o, "/srv/b host(ro)\n"));
                    free(o);
                    o = srv_nfs_add(ex, strlen(ex), "/srv/c", "192.168.0.0/16", &nl);
                    CHECK(o && strstr(o, "/srv/c 192.168.0.0/16(ro,sync,no_subtree_check)\n") && !strncmp(o, ex, strlen(ex)));
                    free(o);
                    o = srv_nfs_remove(ex, strlen(ex), 2, &nl);
                    CHECK(o && !strstr(o, "/srv/a") && strstr(o, "/srv/b host\n"));
                    free(o);
                    CHECK(srv_nfs_path_ok("/srv/nfs/x") && !srv_nfs_path_ok("/srv/../x") && !srv_nfs_path_ok("srv") && !srv_nfs_path_ok("/srv/a b"));
                    CHECK(srv_nfs_who_ok("*") && srv_nfs_who_ok("10.0.0.0/24(rw,sync) @grp") && !srv_nfs_who_ok("") && !srv_nfs_who_ok("a(b") && !srv_nfs_who_ok("a b c d e f g") && !srv_nfs_who_ok("x(RW)"));
                    CHECK(!srv_nfs_add(ex, strlen(ex), "/srv/c", "bad(", &nl));
                }
                {
                    char w[64];
                    CHECK(srv_cron_when_make("daily 03:30", w, sizeof(w)) && !strcmp(w, "30 3 * * *"));
                    CHECK(srv_cron_when_make("Daily 4.05", w, sizeof(w)) && !strcmp(w, "5 4 * * *"));
                    CHECK(srv_cron_when_make("hourly", w, sizeof(w)) && !strcmp(w, "0 * * * *"));
                    CHECK(srv_cron_when_make("every 15 minutes", w, sizeof(w)) && !strcmp(w, "*/15 * * * *"));
                    CHECK(srv_cron_when_make("weekly mon 04:00", w, sizeof(w)) && !strcmp(w, "0 4 * * 1"));
                    CHECK(srv_cron_when_make("weekly Sunday 23.59", w, sizeof(w)) && !strcmp(w, "59 23 * * 0"));
                    CHECK(srv_cron_when_make("at start-up", w, sizeof(w)) && !strcmp(w, "@reboot"));
                    CHECK(srv_cron_when_make("30 3 * * *", w, sizeof(w)) && !strcmp(w, "30 3 * * *"));
                    CHECK(srv_cron_when_make("*/10 8-18 * * 1-5", w, sizeof(w)) && !strcmp(w, "*/10 8-18 * * 1-5"));
                    CHECK(srv_cron_when_make("@daily", w, sizeof(w)) && !strcmp(w, "@daily"));
                    CHECK(!srv_cron_when_make("", w, sizeof(w)) && !srv_cron_when_make("sometimes", w, sizeof(w)) && !srv_cron_when_make("daily 25:00", w, sizeof(w)) && !srv_cron_when_make("daily 3", w, sizeof(w)) &&
                          !srv_cron_when_make("every 0 minutes", w, sizeof(w)) && !srv_cron_when_make("every 60 minutes", w, sizeof(w)) && !srv_cron_when_make("weekly funday 04:00", w, sizeof(w)) &&
                          !srv_cron_when_make("30 3 * *", w, sizeof(w)) && !srv_cron_when_make("30 3 * * * *", w, sizeof(w)) && !srv_cron_when_make("30 3 * * x", w, sizeof(w)) && !srv_cron_when_make("@sometimes", w, sizeof(w)) &&
                          !srv_cron_when_make("30 3 * * *; ls", w, sizeof(w)));
                    CHECK(srv_cron_when_ok("0 */2 * * *") && !srv_cron_when_ok("0  2 * * *") && !srv_cron_when_ok(" 0 2 * * *") && !srv_cron_when_ok("0 2 * * * ") && !srv_cron_when_ok("0 2 * * mon"));
                    CHECK(srv_cron_cmd_ok("/bin/save --all") && srv_cron_cmd_ok("date +\\%F") && srv_cron_cmd_ok("a | b > /dev/null 2>&1"));
                    CHECK(!srv_cron_cmd_ok("") && !srv_cron_cmd_ok("#x") && !srv_cron_cmd_ok("date +%F") && !srv_cron_cmd_ok(" x") && !srv_cron_cmd_ok("x ") && !srv_cron_cmd_ok("a\tb") && !srv_cron_cmd_ok("x\\"));
                }
                {
                    CHECK(srv_part_size_ok("max") && srv_part_size_ok("500M") && srv_part_size_ok("20G") && srv_part_size_ok("1T") && srv_part_size_ok("1234567G"));
                    CHECK(!srv_part_size_ok("") && !srv_part_size_ok("G") && !srv_part_size_ok("0G") && !srv_part_size_ok("-1G") && !srv_part_size_ok("20") && !srv_part_size_ok("20g") &&
                          !srv_part_size_ok("20GB") && !srv_part_size_ok("1.5G") && !srv_part_size_ok("12345678G") && !srv_part_size_ok("1G 2G") && !srv_part_size_ok("+1G"));
                }
                {
                    struct srv_cron uc[8];
                    const char *ut = "@@alice\n# c\nMAILTO=a\n30 3 * * * /bin/save --all  \n@@bob\n@daily echo hi\n*/5 * * *\n@@bad name\n1 1 * * * x\n@@root\n@reboot /bin/x\n";
                    int un = srv_cron_parse_spool(ut, uc, 8);
                    CHECK(un == 3);
                    CHECK(un == 3 && !strcmp(uc[0].user, "alice") && uc[0].lineno == 3 && !strcmp(uc[0].when, "30 3 * * *") && !strcmp(uc[0].cmd, "/bin/save --all") && !strcmp(uc[0].file, "crontab of alice"));
                    CHECK(un == 3 && !strcmp(uc[1].user, "bob") && uc[1].lineno == 1 && !strcmp(uc[1].when, "@daily") && !strcmp(uc[1].cmd, "echo hi"));
                    CHECK(un == 3 && !strcmp(uc[2].user, "root") && !strcmp(uc[2].when, "@reboot"));
                    CHECK(un == 3 && uc[0].hash == srv_cron_hash("30 3 * * * /bin/save --all  ", 28) && uc[0].hash != uc[1].hash);
                    CHECK(srv_cron_user_ok("alice") && srv_cron_user_ok("a.b-c_d") && !srv_cron_user_ok("") && !srv_cron_user_ok("a b") && !srv_cron_user_ok("../x") && !srv_cron_user_ok("0123456789012345678901234567890123"));
                }
                {
                    struct srv_dimg im[4];
                    struct srv_dvol vo[4];
                    int ni, nv;
                    char er[200];
                    const char *dt = "@@images\n{\"ID\":\"a1b2c3d4e5f6\",\"Repository\":\"nginx\",\"Tag\":\"1.27\",\"Size\":\"187MB\",\"CreatedSince\":\"3 weeks ago\"}\n"
                                     "{\"ID\":\"sha256:0123456789ab\",\"Repository\":\"<none>\",\"Tag\":\"<none>\",\"Size\":\"5MB\",\"CreatedSince\":\"1 day ago\"}\n"
                                     "{\"ID\":\"x; rm -rf\",\"Repository\":\"evil\"}\n@@volumes\n{\"Name\":\"pgdata\",\"Driver\":\"local\"}\n{\"Name\":\"-bad\",\"Driver\":\"local\"}\n";
                    CHECK(srv_ctr_parse_images(dt, im, 4, &ni, vo, 4, &nv, er, sizeof(er)) == 3 && ni == 2 && nv == 1);
                    CHECK(ni == 2 && !strcmp(im[0].id, "a1b2c3d4e5f6") && !strcmp(im[0].name, "nginx:1.27") && !strcmp(im[0].size, "187MB") && !strcmp(im[1].id, "0123456789ab") && !strcmp(im[1].name, "<none>"));
                    CHECK(nv == 1 && !strcmp(vo[0].name, "pgdata") && !er[0]);
                    CHECK(srv_ctr_parse_images("@@images\n!not installed here\n@@volumes\n!not installed here\n", im, 4, &ni, vo, 4, &nv, er, sizeof(er)) == 0 && strstr(er, "images: not installed here") && strstr(er, "volumes: "));
                    CHECK(srv_ctr_id_ok("a1b2c3d4e5f6") && !srv_ctr_id_ok("A1B2C3D4E5F6") && !srv_ctr_id_ok("a1b2c") && !srv_ctr_id_ok("a1b2c3d4e5f6;ls") && !srv_ctr_id_ok("-fa1b2c3d4"));
                    CHECK(srv_ctr_volume_ok("pg_data-1.x") && !srv_ctr_volume_ok("-f") && !srv_ctr_volume_ok("a b") && !srv_ctr_volume_ok("../x") && !srv_ctr_volume_ok(""));
                }
                {
                    struct srv_backup bk = { "photos", "/srv/photos", "/mnt/backup/photos", 3, 30, 14 }, bk2;
                    char cmd[1200], cmd2[1200];
                    CHECK(srv_backup_valid(&bk));
                    size_t bl = 0;
                    char *bt = srv_backup_text(&bk, &bl);
                    CHECK(bt && srv_backup_parse(bt, bl, &bk2) && !strcmp(bk2.name, "photos") && !strcmp(bk2.src, "/srv/photos") && !strcmp(bk2.dest, "/mnt/backup/photos") && bk2.hour == 3 && bk2.minute == 30 && bk2.keep == 14);
                    CHECK(bt && strstr(bt, "30 3 * * * root mkdir -p /mnt/backup/photos && { tar -czf /mnt/backup/photos/photos-$(date +\\%F).tar.gz -C / srv/photos && find /mnt/backup/photos") != NULL);
                    free(bt);
                    srv_backup_command(&bk, false, cmd, sizeof(cmd));
                    srv_backup_command(&bk, true, cmd2, sizeof(cmd2));
                    CHECK(strstr(cmd, "date +%F") && strstr(cmd2, "date +\\%F") && strstr(cmd, "-mtime +14 -delete") && strstr(cmd, ">> /var/log/mellagui-backup-photos.log"));
                    struct srv_backup nb = bk;
                    snprintf(nb.dest, sizeof(nb.dest), "%s", "/etc/backup");
                    CHECK(!srv_backup_valid(&nb));
                    snprintf(nb.dest, sizeof(nb.dest), "%s", "/srv/photos/inside");
                    CHECK(!srv_backup_valid(&nb));
                    nb = bk;
                    snprintf(nb.src, sizeof(nb.src), "%s", "/srv/a b");
                    CHECK(!srv_backup_valid(&nb));
                    nb = bk;
                    nb.keep = 0;
                    CHECK(!srv_backup_valid(&nb));
                    nb = bk;
                    snprintf(nb.name, sizeof(nb.name), "%s", "Bad;name");
                    CHECK(!srv_backup_valid(&nb));
                    char last[100];
                    srv_backup_last("2026-12-06T03:30:01+02:00 FAILED\nnoise tar: x\n2026-12-07T03:30:02+02:00 ok\n", last, sizeof(last));
                    CHECK(!strcmp(last, "2026-12-07T03:30:02+02:00 ok"));
                    srv_backup_last("only noise\n", last, sizeof(last));
                    CHECK(!last[0]);
                }
                {
                    static const char *const cr = "# m h dom mon dow user command\nSHELL=/bin/sh\nPATH=/usr/bin\n\n17 *\t* * *\troot    cd / && run-parts --report /etc/cron.hourly\n"
                                                  "*/5 * * * * www-data /usr/bin/php /var/www/cron.php\n@reboot backup /opt/start.sh\n30 3 * * 1 root /usr/local/bin/weekly\n5 4 * *\n";
                    struct srv_cron cj[8];
                    int ncj = srv_cron_parse(cr, strlen(cr), "/etc/crontab", cj, 8);
                    CHECK(ncj == 4 && cj[0].lineno == 5 && !strcmp(cj[0].user, "root") && !strcmp(cj[0].cmd, "cd / && run-parts --report /etc/cron.hourly") && !strcmp(cj[0].when, "17 * * * *"));
                    CHECK(!strcmp(cj[1].user, "www-data") && !strcmp(cj[2].when, "@reboot") && !strcmp(cj[2].user, "backup") && !strcmp(cj[3].when, "30 3 * * 1"));
                    char dsc[96];
                    srv_cron_describe("*/5 * * * *", dsc, sizeof(dsc));
                    CHECK(!strcmp(dsc, "every 5 minutes"));
                    srv_cron_describe("30 3 * * *", dsc, sizeof(dsc));
                    CHECK(!strcmp(dsc, "every day at 03:30"));
                    srv_cron_describe("30 3 * * 1", dsc, sizeof(dsc));
                    CHECK(!strcmp(dsc, "every Monday at 03:30"));
                    srv_cron_describe("17 * * * *", dsc, sizeof(dsc));
                    CHECK(!strcmp(dsc, "every hour at :17"));
                    srv_cron_describe("0 0 1,15 * *", dsc, sizeof(dsc));
                    CHECK(!strcmp(dsc, "0 0 1,15 * *"));
                    srv_cron_describe("@reboot", dsc, sizeof(dsc));
                    CHECK(!strcmp(dsc, "at start-up"));
                }
                {
                    static const char *const tj = "[{\"next\":1796629140000000,\"last\":1796627341470914,\"unit\":\"backup.timer\",\"activates\":\"backup.service\"},"
                                                  "{\"next\":0,\"unit\":\"old.timer\",\"activates\":\"old.service\"},{\"unit\":\"bad name.timer\"}]";
                    struct srv_timer tm[4];
                    int nt = srv_timer_parse(tj, tm, 4);
                    CHECK(nt == 2 && !strcmp(tm[0].unit, "backup.timer") && tm[0].next_us == 1796629140000000LL && tm[0].last_us == 1796627341470914LL && tm[1].next_us == 0);
                    srv_timer_states("backup.timer enabled enabled\nold.timer disabled enabled\nother.timer static -\n", tm, nt);
                    CHECK(tm[0].enabled == 1 && tm[1].enabled == 0);
                    srv_timer_states("backup.timer static -\n", tm, nt);
                    CHECK(tm[0].enabled == -1 && tm[1].enabled == -1);
                    char sp[40];
                    srv_timer_span(45, sp, sizeof(sp));
                    CHECK(!strcmp(sp, "45 s"));
                    srv_timer_span(3 * 3600 + 12 * 60 + 5, sp, sizeof(sp));
                    CHECK(!strcmp(sp, "3 h 12 min"));
                    srv_timer_span(2 * 86400 + 4 * 3600, sp, sizeof(sp));
                    CHECK(!strcmp(sp, "2 days 4 h"));
                    CHECK(srv_timer_ok("a-b.timer") && !srv_timer_ok("a.service") && !srv_timer_ok(".timer") && !srv_timer_ok("a b.timer") && !srv_timer_ok("-x.timer"));
                }
                {
                    static const char *const mq = "{\"queue_name\":\"deferred\",\"queue_id\":\"4F1A2B3C4D\",\"arrival_time\":1796600000,\"message_size\":2048,\"sender\":\"a@b.c\","
                                                  "\"recipients\":[{\"address\":\"x@y.z\",\"delay_reason\":\"timed out\"},{\"address\":\"q@y.z\"}]}\nnot json\n"
                                                  "{\"queue_name\":\"hold\",\"queue_id\":\"bad id\"}\n";
                    struct srv_mail ml[4];
                    int nm = srv_mail_parse(mq, ml, 4);
                    CHECK(nm == 1 && !strcmp(ml[0].id, "4F1A2B3C4D") && ml[0].arrival == 1796600000LL && ml[0].size == 2048 && ml[0].nrcpt == 2 && !strcmp(ml[0].rcpt, "x@y.z") && !strcmp(ml[0].reason, "timed out"));
                    CHECK(srv_mail_id_ok("4F1A2B3C4D") && !srv_mail_id_ok("ABC") && !srv_mail_id_ok("a b c d e f") && !srv_mail_id_ok("ALL;rm 1234") && !srv_mail_id_ok(NULL));
                }
                {
                    static const char *const ct = "@@docker\n{\"Names\":\"web,alias\",\"Image\":\"nginx\",\"State\":\"running\",\"Status\":\"Up 1 hour\",\"Ports\":\"80/tcp\"}\n"
                                                  "{\"Names\":\"-bad\",\"Image\":\"x\",\"State\":\"exited\"}\n@@lxd\n"
                                                  "[{\"name\":\"vm1\",\"type\":\"virtual-machine\",\"status\":\"Stopped\",\"config\":{},\"state\":null},"
                                                  "{\"name\":\"c1\",\"type\":\"container\",\"status\":\"Running\",\"config\":{\"image.description\":\"Ubuntu\"},"
                                                  "\"state\":{\"network\":{\"eth0\":{\"addresses\":[{\"family\":\"inet\",\"address\":\"10.0.0.2\",\"scope\":\"global\"}]}}}}]\n";
                    struct srv_ctr c[8];
                    char err[200];
                    int n = srv_ctr_parse(ct, c, 8, err, sizeof(err));
                    CHECK(n == 3 && !err[0] && !strcmp(c[0].name, "web") && c[0].running && !strcmp(c[0].engine, "docker") && strstr(c[0].info, "Up 1 hour") && strstr(c[0].info, "80/tcp"));
                    CHECK(!strcmp(c[1].name, "vm1") && !strcmp(c[1].kind, "VM") && !c[1].running && !strcmp(c[1].state, "stopped"));
                    CHECK(!strcmp(c[2].name, "c1") && c[2].running && !strcmp(c[2].image, "Ubuntu") && strstr(c[2].info, "10.0.0.2"));
                    n = srv_ctr_parse("@@docker\n!Cannot connect to the Docker daemon\n@@lxd\n!not installed here\n", c, 8, err, sizeof(err));
                    CHECK(n == 0 && !strcmp(err, "docker: Cannot connect to the Docker daemon; lxd: not installed here"));
                    CHECK(srv_ctr_name_ok("web-1.a_b") && !srv_ctr_name_ok("-x") && !srv_ctr_name_ok("a b") && !srv_ctr_name_ok("") && !srv_ctr_name_ok("a;b"));
                    CHECK(srv_ctr_engine_ok("docker") && srv_ctr_engine_ok("lxd") && !srv_ctr_engine_ok("lxc") && !srv_ctr_engine_ok(NULL));
                }
                {
                    static const char *const ft = "# c\n/dev/disk/by-uuid/AAAA-1 / ext4 defaults 0 1\n\nUUID=bbb /disks/x\\040y ext4 defaults,nofail 0 2\ntmpfs /tmp tmpfs defaults 0 0\n/dev/sdb1\t/mnt/q\text4\tdefaults\n";
                    struct srv_fstab_line fl[8];
                    int nf = srv_fstab_parse(ft, strlen(ft), fl, 8);
                    CHECK(nf == 4 && fl[0].lineno == 2 && fl[1].lineno == 4 && !strcmp(fl[1].dir, "/disks/x y") && !strcmp(fl[3].dir, "/mnt/q"));
                    struct srv_blk b1 = { .name = "sda2", .uuid = "aaaa-1", .fstype = "ext4" }, b2 = { .name = "sdb1", .uuid = "bbb", .fstype = "ext4", .label = "data" };
                    CHECK(srv_fstab_matches(&fl[0], &b1) && !srv_fstab_matches(&fl[0], &b2) && srv_fstab_matches(&fl[1], &b2) && srv_fstab_matches(&fl[3], &b2));
                    size_t fn = 0;
                    char *added = srv_fstab_add(ft, strlen(ft), &b2, "/mnt/data", &fn);
                    CHECK(added && fn > strlen(ft) && strstr(added, "UUID=bbb /mnt/data ext4 defaults,nofail 0 2\n") && !strncmp(added, ft, strlen(ft)));
                    free(added);
                    char *gone = srv_fstab_remove(ft, strlen(ft), 4, &fn);
                    CHECK(gone && !strstr(gone, "UUID=bbb") && strstr(gone, "tmpfs /tmp") && strstr(gone, "# c"));
                    free(gone);
                    struct srv_blk nouuid = { .name = "sdc1", .fstype = "ext4" };
                    CHECK(!srv_fstab_add(ft, strlen(ft), &nouuid, "/mnt/c", &fn) && !srv_fstab_add(ft, strlen(ft), &b2, "/etc/x", &fn));
                    CHECK(srv_mount_dir_ok("/mnt/backup") && srv_mount_dir_ok("/disks/SSD") && !srv_mount_dir_ok("/mnt") && !srv_mount_dir_ok("/etc/x") && !srv_mount_dir_ok("/mnt/../etc") &&
                          !srv_mount_dir_ok("/mnt/a b"));
                    CHECK(srv_mount_protected("/") && srv_mount_protected("/boot/efi") && srv_mount_protected("/var/lib") && !srv_mount_protected("/mnt/backup") && !srv_mount_protected("/srv/data"));
                    CHECK(srv_mount_type_ok("ext4") && srv_mount_type_ok("ntfs3") && !srv_mount_type_ok("swap") && !srv_mount_type_ok("crypto_LUKS"));
                    char dd[64];
                    srv_mount_dir_for(&b2, dd, sizeof(dd));
                    CHECK(!strcmp(dd, "/mnt/data"));
                }
            }
            CHECK(srv_smb_parse(sm, strlen(sm), sh, 8) == 2 && !strcmp(sh[1].name, "pics") && sh[1].ro == 1 && sh[1].guest == 1 && sh[0].ro == 0 && sh[0].guest == -1);
            size_t ln = 0;
            char *o = srv_smb_set(sm, strlen(sm), "pics", "read only", "no", &ln);
            CHECK(o && strstr(o, "    read only = no\n") && !strstr(o, "Read Only") && strstr(o, "; keep\n") && strstr(o, "workgroup = X\n"));
            free(o);
            o = srv_smb_set(sm, strlen(sm), "homes", "guest ok", "yes", &ln);                     /* (a new line goes after the last setting of its section) */
            CHECK(o && strstr(o, "read only = no\n    guest ok = yes\n\n[pics]"));
            free(o);
            o = srv_smb_set(sm, strlen(sm), "pics", "guest ok", NULL, &ln);                      /* (public is guest ok) and the key goes */
            CHECK(o && !strstr(o, "public") && strstr(o, "path = /srv/pics"));
            free(o);
            CHECK(srv_smb_set(sm, strlen(sm), "nothere", "path", "/x", &ln) == NULL);
            o = srv_smb_remove(sm, strlen(sm), "homes", &ln);
            CHECK(o && !strstr(o, "homes") && strstr(o, "[global]") && strstr(o, "[pics]") && !strstr(o, "\n\n\n"));
            free(o);
            struct srv_smb_share ns;
            memset(&ns, 0, sizeof(ns));
            snprintf(ns.name, sizeof(ns.name), "music");
            snprintf(ns.path, sizeof(ns.path), "/srv/music");
            ns.ro = 1;
            o = srv_smb_add(sm, strlen(sm), &ns, &ln);
            CHECK(o && strstr(o, "\n\n[music]\n    path = /srv/music\n    read only = yes\n    guest ok = no\n"));
            free(o);
            CHECK(srv_smb_name_ok("music") && !srv_smb_name_ok("global") && !srv_smb_name_ok("Homes") && !srv_smb_name_ok("a b") && !srv_smb_name_ok(""));
            CHECK(srv_smb_path_ok("/srv/a") && !srv_smb_path_ok("srv/a") && !srv_smb_path_ok("/srv/../etc") && !srv_smb_path_ok("/srv/a b"));
            CHECK(srv_smb_users_ok("ada bob @staff") && srv_smb_users_ok("") && !srv_smb_users_ok("Ada") && !srv_smb_users_ok("a;b"));
            CHECK(srv_smb_comment_ok("Photos of us") && !srv_smb_comment_ok("a = b") && !srv_smb_comment_ok("x;y"));
        }
        CHECK(srv_form_value_ok(&DNS_FIELDS[3], "allow-downgrade") && !srv_form_value_ok(&DNS_FIELDS[3], "maybe"));
    }
    {                                                                   /* the address form's file: made, read back, and nothing else read */
        struct srv_net f = { "enp3s0", false, "192.168.1.20/24", "192.168.1.1", "1.1.1.1, 9.9.9.9" }, g;
        size_t n = 0;
        char why[100];
        CHECK(srv_net_check(&f, why, sizeof(why)));
        char *t = srv_net_render(&f, &n);
        CHECK(t && strstr(t, "dhcp4: false") && strstr(t, "via: 192.168.1.1") && strstr(t, "addresses: [1.1.1.1, 9.9.9.9]"));
        CHECK(t && srv_net_parse(t, n, &g) && !g.dhcp && !strcmp(g.addr, f.addr) && !strcmp(g.gw, f.gw) && !strcmp(g.dns, f.dns) && !strcmp(g.ifname, "enp3s0"));
        free(t);
        struct srv_net d = { "eth0", true, "", "", "" };
        t = srv_net_render(&d, &n);
        CHECK(t && !strstr(t, "addresses") && srv_net_parse(t, n, &g) && g.dhcp && !g.dns[0]);
        free(t);
        {
            const char *odd = "network:\n  version: 2\n  ethernets:\n    eth0:\n      dhcp4: true\n      optional: true\n";
            CHECK(!srv_net_parse(odd, strlen(odd), &g));
        }
        f.gw[0] = 0;
        snprintf(f.gw, sizeof(f.gw), "192.168.2.1");
        CHECK(!srv_net_check(&f, why, sizeof(why)));                   /* another network */
        snprintf(f.gw, sizeof(f.gw), "192.168.1.20");
        CHECK(!srv_net_check(&f, why, sizeof(why)));                   /* the machine itself */
        snprintf(f.gw, sizeof(f.gw), "192.168.1.1");
        snprintf(f.addr, sizeof(f.addr), "192.168.1.20/33");
        CHECK(!srv_net_check(&f, why, sizeof(why)));
        snprintf(f.addr, sizeof(f.addr), "192.168.01.20/24");
        CHECK(!srv_net_check(&f, why, sizeof(why)));
        snprintf(f.addr, sizeof(f.addr), "192.168.1.20/24");
        snprintf(f.dns, sizeof(f.dns), "1.1.1.1 9.9.9.9 8.8.8.8 4.4.4.4");
        CHECK(!srv_net_check(&f, why, sizeof(why)));
        snprintf(f.dns, sizeof(f.dns), "1.1.1.1\n  evil: x");
        CHECK(!srv_net_check(&f, why, sizeof(why)));
        snprintf(f.dns, sizeof(f.dns), "1.1.1.1");
        snprintf(f.ifname, sizeof(f.ifname), "wlan0");
        CHECK(!srv_net_check(&f, why, sizeof(why)));
        CHECK(srv_net_eligible("enp3s0") && srv_net_eligible("eth1") && !srv_net_eligible("wlp2s0") && !srv_net_eligible("docker0"));
    }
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
        CHECK(a.nside == 13 + a.nent + 2);
        free(a.u);
    }
    {                                                                   /* apt's plan: updates, security, kept back, the log of the helper */
        struct srv_apt_list l;
        static const char plan[] = "Reading package lists...\nThe following packages have been kept back:\n  linux-image-generic libfoo1\n"
            "Inst openssl [3.0.2-1] (3.0.2-2 Ubuntu:22.04/jammy-security [amd64])\nInst curl [7.81] (7.82 Ubuntu:22.04/jammy-updates [amd64])\n"
            "Inst newpkg (1.0 Ubuntu:22.04/jammy [amd64])\nRemv oldpkg [1.0]\n";
        CHECK(srv_apt_parse(plan, &l));
        CHECK(l.n == 2 && l.security == 1 && l.news == 1 && l.removes == 1 && l.nkept == 2);
        CHECK(l.n == 2 && !strcmp(l.p[0].name, "openssl") && !strcmp(l.p[0].from, "3.0.2-1") && !strcmp(l.p[0].to, "3.0.2-2") && l.p[0].security && !l.p[1].security);
        CHECK(l.nkept == 2 && !strcmp(l.kept[1], "libfoo1"));
        srv_apt_free(&l);
        CHECK(!srv_apt_parse("sudo: a password is required\n", &l));
        srv_apt_free(&l);
        CHECK(srv_apt_name_ok("libstdc++6") && !srv_apt_name_ok("Bad") && !srv_apt_name_ok("-x") && !srv_apt_name_ok("a b"));
        struct srv_apt_state st;
        srv_apt_log("== start 42 upgrade\nline 1\nline 2\n", &st);
        CHECK(st.started && !st.over && st.pid == 42 && !strcmp(st.verb, "upgrade") && st.lines == 2);
        srv_apt_log("== start 42 upgrade\nline 1\n== exit 100\n", &st);
        CHECK(st.over && st.status == 100 && st.lines == 1);
        char tail[200];
        srv_apt_tail("== start 1 x\na\nb\nc\n== exit 0\n", 2, tail, sizeof(tail));
        CHECK(!strcmp(tail, "b\nc\n"));
    }
    {                                                                   /* the SSH form's file, the differences, the helper's list */
        struct srv_ssh ssh;
        CHECK(srv_ssh_parse("port 22\nport 2222\npasswordauthentication no\npermitrootlogin without-password\n", &ssh));
        CHECK(ssh.port == 22 && ssh.nports == 2 && ssh.ports[0] == 22 && ssh.ports[1] == 2222 && ssh.password == 0 && ssh.root == 1);
        {
            int p[8], one[1] = { 2200 }, two[2] = { 22, 22222 };
            char txt[48];
            CHECK(srv_ports_parse("22, 22222", p, 8) == 2 && p[0] == 22 && p[1] == 22222);
            CHECK(srv_ports_parse(" 22,22 ,  80 ", p, 8) == 2 && p[1] == 80);
            CHECK(srv_ports_parse("", p, 8) == 0 && srv_ports_parse("0", p, 8) < 0 && srv_ports_parse("70000", p, 8) < 0 && srv_ports_parse("22a", p, 8) < 0);
            srv_ports_text(two, 2, txt, sizeof(txt));
            CHECK(!strcmp(txt, "22, 22222"));
            size_t n2 = 0;
            char *u = srv_ssh_dropin("Port 22\nX11Forwarding no\nport 23\n", 34, two, 2, -1, -1, &n2);
            CHECK(u && !strcmp(u, "Port 22\nPort 22222\nX11Forwarding no\n"));
            free(u);
            u = srv_ssh_dropin("", 0, one, 1, -1, -1, &n2);
            CHECK(u && strstr(u, "\nPort 2200\n"));
            free(u);
        }
        CHECK(!srv_ssh_parse("nothing\n", &ssh));
        static const char mine[] = "# mine\nPort 22\nX11Forwarding no\nport 23\nMatch User bob\n    PasswordAuthentication yes";
        size_t n = 0;
        char *t = srv_ssh_dropin(mine, sizeof(mine) - 1, (const int[]){ 2200 }, 1, 0, -1, &n);
        CHECK(t && !strcmp(t, "# mine\nPort 2200\nX11Forwarding no\nPasswordAuthentication no\nMatch User bob\n    PasswordAuthentication yes\n"));
        CHECK(t && n == strlen(t));
        free(t);
        t = srv_ssh_dropin("PermitRootLogin yes\n", 20, NULL, 0, -1, 0, &n);
        CHECK(t && !strcmp(t, "PermitRootLogin no\n"));
        free(t);
        t = srv_ssh_dropin("", 0, NULL, 0, 1, -1, &n);
        CHECK(t && t[0] == '#' && strstr(t, "\nPasswordAuthentication yes\n"));
        free(t);
        int count = 0;
        struct srv_dline *d = srv_diff("a\nb\nc\nd\ne\nf\ng\n", 14, "a\nb\nc\nD\ne\nf\ng\n", 14, 1, &count);
        CHECK(d && count == 5 && d[0].tag == '@' && d[0].line == 2 && d[1].tag == ' ' && d[2].tag == '-' && d[3].tag == '+' && d[3].line == 4 &&
              d[4].tag == ' ');
        free(d);
        CHECK(!srv_diff("same\n", 5, "same\n", 5, 3, &count) && count == 0);
        CHECK(srv_path_ok("/etc/ssh/sshd_config") && srv_path_ok("/etc/apache2/sites-enabled/x.conf"));
        CHECK(!srv_path_ok("/etc/shadow") && !srv_path_ok("/etc/ssh/ssh_host_ed25519_key") && !srv_path_ok("/etc/apache2/../shadow") &&
              !srv_path_ok("/etc/ssh/sshd_config.d/.."));
        CHECK(srv_unit_ok("ssh.socket") && srv_unit_ok("wg-quick@wg0.service") && !srv_unit_ok("-x.service") && !srv_unit_ok("ssh") &&
              !srv_unit_ok("a b.service"));
    }
    {
        char o[300], k[64];
        CHECK(srv_ai_redact("Failed password for invalid user bob from 203.0.113.7 port 22 ssh2", o, sizeof(o)) == 2 &&
              !strcmp(o, "Failed password for invalid user <user> from <ip> port 22 ssh2"));
        CHECK(srv_ai_redact("up at 12:30:45 v1.2.3.4.5 for mail bob@example.com mac aa:bb:cc:dd:ee:ff fe80::1 /home/bob/x", o, sizeof(o)) == 4 &&
              strstr(o, "12:30:45") && strstr(o, "v1.2.3.4.5") && strstr(o, "<email>") && strstr(o, "<mac>") && strstr(o, "/home/<user>/x") && !strstr(o, "bob"));
        CHECK(srv_ai_redact("session for root, user root", o, sizeof(o)) == 0);
        snprintf(k, sizeof(k), "%s", "sk-ant-api03-abcdefghijklmnop");
        CHECK(aiconf_key_ok(k) && !aiconf_key_ok("short") && !aiconf_key_ok("sk-ant-api03-abc defghijklmnop") && !aiconf_key_ok("sk-ant-api03-abc\"defghijklmnop"));
        char text[200], err[200];
        CHECK(srv_ai_answer("{\"content\":[{\"type\":\"text\",\"text\":\"All fine.\"}]}", text, sizeof(text), err, sizeof(err)) && !strcmp(text, "All fine."));
        CHECK(!srv_ai_answer("{\"type\":\"error\",\"error\":{\"message\":\"invalid x-api-key\"}}", text, sizeof(text), err, sizeof(err)) && !strcmp(err, "invalid x-api-key"));
        CHECK(!srv_ai_answer("curl: (6) Could not resolve host\n", text, sizeof(text), err, sizeof(err)) && strstr(err, "resolve"));
        char *cfg = srv_ai_config("/run/user/1/b.json", k, "https://example.test/v1/messages");
        CHECK(cfg && strstr(cfg, "x-api-key: sk-ant-api03-abcdefghijklmnop") && strstr(cfg, "@/run/user/1/b.json"));
        free(cfg);
        CHECK(!srv_ai_config("/run/a\"b", k, "https://x"));
        char dir[] = "/tmp/aiconf-XXXXXX", path[200], v[80];
        if (mkdtemp(dir)) {                                             /* the settings the panel writes and the programs read */
            snprintf(path, sizeof(path), "%s/ai.conf", dir);
            setenv("MELLAGUI_AI_CONF", path, 1);
            snprintf(path, sizeof(path), "%s/sub/key", dir);
            setenv("MELLAGUI_AI_KEY", path, 1);
            CHECK(!aiconf_enabled() && !aiconf_ready() && !aiconf_key_there());
            CHECK(aiconf_set_enabled(true) && aiconf_enabled() && !aiconf_ready());
            CHECK(aiconf_put("model", "claude-x") && aiconf_get("model", v, sizeof(v)) && !strcmp(v, "claude-x") && aiconf_enabled());
            CHECK(aiconf_set_enabled(false) && !aiconf_enabled() && aiconf_get("model", v, sizeof(v)) && !strcmp(v, "claude-x"));
            CHECK(aiconf_put("model", "") && !aiconf_get("model", v, sizeof(v)));
            CHECK(!aiconf_key_write("short") && aiconf_key_write(k) && aiconf_key_there());
            struct stat st;
            CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600);
            CHECK(aiconf_set_enabled(true) && aiconf_ready());
            aiconf_key_forget();
            CHECK(!aiconf_key_there() && !aiconf_ready() && aiconf_enabled());
            unsetenv("MELLAGUI_AI_CONF");
            unsetenv("MELLAGUI_AI_KEY");
            char cmd[300];
            snprintf(cmd, sizeof(cmd), "rm -rf %s", dir);
            if (system(cmd)) {}
        }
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
    static const struct wlwin_ops ops = { .paint = paint, .global = global_event, .pointer = pointer_event, .keyboard = keyboard_event, .close = may_close };
    static struct app a;
    a.hover = a.card_hover = a.card_down = a.rhover = -1;
    wlrail_init(&a.ran);
    a.epfd = epoll_create1(EPOLL_CLOEXEC);
    if (a.epfd < 0) {
        perror("mellagui-server: epoll");
        return 1;
    }
    a.errs = -1;
    a.updates = a.security = -1;
    a.apt.status = -1;
    srvsess_init(&a.sess, a.epfd);
    const struct passwd *pw = getpwuid(getuid());
    snprintf(a.user, sizeof(a.user), "%.63s", pw ? pw->pw_name : "you");
    read_host(&a);
    read_accounts(&a);
    read_updates(&a);
    read_mounts(&a);
    read_netifs(&a);
    sample(&a);
    side_build(&a);
    if (wlwin_connect(&a.win, "mellagui-server", &ops, &a) < 0)
        return 1;
    wlwin_set_inset(&a.win, WLRAIL_W);                                  /* (after the connect, which clears the window; before the open: it makes room) */
    if (wlwin_open(&a.win, "Server", "mellagui.server", 1040 - WLRAIL_W, 660, 760, 460) < 0)
        return 1;
    wlclip_attach(&a.clip, &a.win);
    queue_refresh(&a);
    queue_errs(&a);
    a.next_sample = lm_mono_ms() + 1000;
    while (a.win.running) {
        job_start(&a);
        long long now = lm_mono_ms();
        long long next = LM_MIN(a.next_sample, a.next_refresh);
        if (a.page == P_SERVICE || a.page == P_HOST)
            next = LM_MIN(next, a.next_page);
        if (a.msg_until > now)
            next = LM_MIN(next, a.msg_until);
        if (a.page == P_AI)
            next = LM_MIN(next, a.next_ai);
        if (a.page == P_UPDATES || a.apt.running || a.apt.expect)
            next = LM_MIN(next, a.apt.next_poll);
        int timeout = (int)LM_CLAMP(next - now, 0, 1000);
        if (a.lane[LANE_SYSTEMD].pid > 0 || a.lane[LANE_JOURNAL].pid > 0 || a.lane[LANE_AI].pid > 0 || a.lane[LANE_APT].pid > 0)
            timeout = LM_MIN(timeout, 200);                             /* (the time limits) */
        if (a.sess.state == SS_AUTH || a.confirm == C_GUARD)
            timeout = LM_MIN(timeout, 250);                             /* (the login's limit, the card's countdown) */
        for (int i = 0; i < SRV_MAX_DRAFTS; i++)
            if (a.drafts.d[i].used)
                timeout = LM_MIN(timeout, 500);                         /* (a copy that the editor saves) */
        struct wlrail rail;
        server_rail(&a, &rail);
        timeout = wlrail_loop(&a.win, &a.ran, &rail, a.rhover, timeout);    /* the drops are moving: a frame every 16 ms */
        if (!wlwin_step_fd(&a.win, timeout, a.epfd))
            break;
        for (int i = 0; i < N_LANES; i++)
            lane_poll(&a, &a.lane[i]);
        srvsess_poll(&a.sess, sess_event, &a);
        now = lm_mono_ms();
        if (now >= a.next_drafts && !a.action_busy && a.confirm != C_GUARD) {
            a.next_drafts = now + 400;
            if (srv_drafts_poll(&a.drafts)) {
                changes_refresh(&a);
                int n = srv_drafts_changed(&a.drafts);
                if (n)
                    msg(&a, trn("%d change waits: look under Changes before applying", "%d changes wait: look under Changes before applying", n), n);
            }
        }
        if (a.page == P_SERVICE && is_ssh(cur_entry(&a)) && a.sess.state == SS_ON && !a.ssh_asked && !a.confirm)
            a.ssh_asked = srvsess_send(&a.sess, T_SSHD, NULL, 0, "sshd");
        if (a.page == P_SERVICE && is_net(cur_entry(&a)) && a.sess.state == SS_ON && a.net_state == 0 && !a.confirm && !a.action_busy)
            net_ask(&a);
        if (a.page == P_SERVICE && !is_ssh(cur_entry(&a)) && !is_net(cur_entry(&a)) && !is_fw(cur_entry(&a))) {
            char ver[8];
            const struct entry *ce = cur_entry(&a);
            const struct srv_form *want = form_for(ce, ver, sizeof(ver));
            if (want != a.fm || (want && (a.fm_state == 0 || strcmp(a.fm_unit, ce->units[ce->primary])))) {
                fm_load(&a);
                a.win.redraw = true;
            }
        }
        if (a.page == P_TIMERS && a.tm_state == 0 && !job_waiting(&a, J_TIMERS))
            queue_page(&a);
        if (a.page == P_TIMERS && !a.cron_scanned) {
            cron_scan(&a);
            a.win.redraw = true;
        }
        if (a.page == P_DISKS) {
            if (a.blk_state == 0 && !job_waiting(&a, J_DISKS))
                queue_page(&a);
            if (!a.fstab_scanned) {
                fstab_scan(&a);
                a.win.redraw = true;
            }
        }
        if (a.page == P_SERVICE && is_smb(cur_entry(&a)) && a.sess.state == SS_ON && a.smbu_state == 0 && !a.confirm && !a.action_busy)
            smbu_ask(&a);
        if (a.page == P_SERVICE && is_mail(cur_entry(&a)) && a.sess.state == SS_ON && a.mq_state == 0 && !a.confirm && !a.action_busy)
            mail_ask(&a);
        if (a.page == P_TIMERS && a.sess.state == SS_ON && a.uc_state == 0 && !a.confirm && !a.action_busy && srvsess_send(&a.sess, T_UCRON, NULL, 0, "crontab list"))
            a.uc_state = 1;
        if (a.page == P_SERVICE && is_ctr(cur_entry(&a)) && a.sess.state == SS_ON && a.ctr_state == 0 && !a.confirm && !a.action_busy)
            ctr_ask(&a);
        if (a.page == P_SERVICE && is_nfs(cur_entry(&a)) && !a.nfs_scanned) {
            nfs_scan(&a);
            a.win.redraw = true;
        }
        if (a.page == P_SERVICE && is_smb(cur_entry(&a)) && !a.smb_scanned) {
            smb_scan(&a);
            a.win.redraw = true;
        }
        if (a.page == P_SERVICE && is_web(cur_entry(&a)) && !a.web_scanned) {
            web_scan(&a);
            a.win.redraw = true;
        }
        if (a.page == P_SERVICE && is_fw(cur_entry(&a))) {
            if (!a.fw_files)
                fw_read_files(&a);
            if (a.sess.state == SS_ON && a.fw_state == 0 && !a.confirm && !a.action_busy)
                fw_ask(&a);
        }
        if (a.confirm == C_GUARD) {
            static long long shown;
            long long left = (a.guard_until - now + 999) / 1000;
            if (left != shown)
                a.win.redraw = true;
            shown = left;
        }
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
        if ((a.page == P_UPDATES || a.apt.running || a.apt.expect) && now >= a.apt.next_poll) {
            a.apt.next_poll = now + (a.apt.running || a.apt.expect ? 600 : 3000);
            apt_read_log(&a);
        }
        if (a.page == P_AI && now >= a.next_ai) {                       /* (Settings may have changed the key or the switch) */
            a.next_ai = now + 1000;
            if (ai_refresh(&a))
                a.win.redraw = true;
        }
        if (a.msg_until && now >= a.msg_until) {
            a.msg_until = 0;
            a.win.redraw = true;
        }
    }
    for (int i = 0; i < N_LANES; i++)
        lane_kill(&a.lane[i]);
    ai_cleanup(&a);
    srvsess_logout(&a.sess);                                            /* (the helper takes back what nobody confirmed) */
    if (a.op.s && a.op.side < 0)
        step_free(a.op.s);
    steps_clear(&a, 0);
    steps_clear(&a, 1);
    srv_drafts_end(&a.drafts);
    explicit_bzero(a.password, sizeof(a.password));
    wlwin_destroy(&a.win);
    return 0;
}
