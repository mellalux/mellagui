/*
 * mellagui-status - the battery, the network, Bluetooth and the notification bell in the panel.
 *
 *   mellagui-status                    runs in the background (the compositor starts it): two buttons in the top bar through mellagui_tray_v1,
 *                                      the battery (icon and percentage, only when there is one) and the network (Wi-Fi strength or Ethernet and
 *                                      the name); a click opens a menu (mellagui_menu_v1): the battery's details, or the Wi-Fi networks to connect to
 *   mellagui-status --password SSID    a small window that asks the password of a new Wi-Fi network and connects
 *   mellagui-status --list             the battery and the network as text
 *   mellagui-status --no-battery / --no-network / --no-bluetooth    leave one of the buttons out
 *   mellagui-status --selftest
 *
 * Battery: /sys/class/power_supply ($MELLAGUI_POWER_ROOT replaces it; the main battery is the one that is not a "Device" (mouse, keyboard), the
 * others are listed in the menu). Network: NetworkManager's `nmcli` ($MELLAGUI_NMCLI names another program), always with LC_ALL=C and
 * the terse output; nothing is changed except by a click on a menu entry. A password goes to nmcli through a pty (`nmcli --ask`), never on
 * a command line. A low battery (15 %, 5 %) shows a notification.
 * Bluetooth: `bluetoothctl` ($MELLAGUI_BLUETOOTHCTL names another program): the button exists while a controller answers (`show`); its icon is dim
 * while the radio is off, a green dot marks a connected device, the text is the first connected one's name. The menu: power on / off, a scan
 * (`--timeout 8 scan on`, the new devices then show with a + and are paired, trusted and connected by a click), the paired devices (* = connected:
 * a click disconnects, else connects). Devices that need a PIN or passkey cannot be paired here (no agent): the failure is shown in a notification.
 */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "btctl.h"
#include "drives.h"
#include "font.h"
#include "keymap.h"
#include "monitor.h"
#include "protocol.h"
#include "theme.h"
#include "util.h"
#include "wlc.h"
#include "wlwin.h"
#include "loop.h"
#include "../src/lang.h"

#define BT_POLL_MS 10000
#define DRIVES_POLL_MS 3000
#define DRIVES_WATCHED_MS 30000     /* with `udisksctl monitor` telling of changes */
#define MAX_BAT 8
#define MAX_NETS 32
#define MENU_ENTRIES 12                 /* LM_MENU_MAX */
#define BAT_POLL_MS 20000
#define NET_POLL_MS 5000
#define NET_WATCHED_MS 30000         /* with `nmcli monitor` telling of changes: only for the signal's strength, which it does not tell */

/* ---- small helpers ------------------------------------------------------------------------------------------------------ */

static void copy(char *dst, size_t n, const char *src)
{
    size_t len = src ? strnlen(src, n - 1) : 0;
    if (len)
        memcpy(dst, src, len);
    dst[len] = 0;
}

static void trim(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t'))
        s[--n] = 0;
}

/* The text of a small file, trimmed; false when it cannot be read. */
static bool read_file(const char *path, char *out, size_t n)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return false;
    size_t got = fread(out, 1, n - 1, f);
    fclose(f);
    out[got] = 0;
    trim(out);
    return true;
}

static long read_long(const char *dir, const char *name, long def)
{
    char path[512], buf[64];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (!read_file(path, buf, sizeof(buf)) || !buf[0])
        return def;
    char *end;
    long v = strtol(buf, &end, 10);
    return end == buf ? def : v;
}

/* Splits one line of nmcli's terse output at the unescaped colons ("\:" is a colon, "\\" a backslash); returns the number of fields. */
static int terse_split(const char *line, char fields[][96], int max)
{
    int n = 0;
    size_t o = 0;
    if (max <= 0)
        return 0;
    fields[0][0] = 0;
    for (const char *p = line; *p; p++) {
        if (*p == '\\' && p[1]) {
            p++;
            if (o + 1 < 96)
                fields[n][o++] = *p;
        } else if (*p == ':') {
            fields[n][o] = 0;
            if (++n >= max)
                return n;
            o = 0;
            fields[n][0] = 0;
        } else if (o + 1 < 96) {
            fields[n][o++] = *p;
        }
    }
    fields[n][o] = 0;
    return n + 1;
}

/* ---- the battery ---------------------------------------------------------------------------------------------------------- */

struct battery {
    char name[40];
    char model[48];
    char status[24];                    /* Charging, Discharging, Full, Not charging, Unknown */
    bool system;                        /* the computer's own battery (not a mouse or a keyboard) */
    int percent;                        /* -1 = unknown */
    int minutes;                        /* until empty / full, -1 = unknown */
};

static const char *power_root(void)
{
    const char *r = getenv("MELLAGUI_POWER_ROOT");
    return r && *r ? r : "/sys/class/power_supply";
}

static bool bat_charging(const struct battery *b) { return !strcasecmp(b->status, "Charging"); }

/* The batteries of `root`, the computer's own first. */
static int read_batteries(const char *root, struct battery *out, int max)
{
    DIR *d = opendir(root);
    if (!d)
        return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < max) {
        if (e->d_name[0] == '.')
            continue;
        char dir[512], buf[640];
        snprintf(dir, sizeof(dir), "%s/%s", root, e->d_name);
        snprintf(buf, sizeof(buf), "%s/type", dir);
        char type[32];
        if (!read_file(buf, type, sizeof(type)) || strcasecmp(type, "Battery"))
            continue;
        if (read_long(dir, "present", 1) == 0)
            continue;
        struct battery *b = &out[n];
        memset(b, 0, sizeof(*b));
        copy(b->name, sizeof(b->name), e->d_name);
        snprintf(buf, sizeof(buf), "%s/model_name", dir);
        if (!read_file(buf, b->model, sizeof(b->model)))
            b->model[0] = 0;
        snprintf(buf, sizeof(buf), "%s/status", dir);
        if (!read_file(buf, b->status, sizeof(b->status)))
            copy(b->status, sizeof(b->status), tr("Unknown"));
        char scope[24] = "";
        snprintf(buf, sizeof(buf), "%s/scope", dir);
        bool has_scope = read_file(buf, scope, sizeof(scope));
        b->system = has_scope ? strcasecmp(scope, "Device") != 0 : (!strncasecmp(e->d_name, "BAT", 3) || !strncasecmp(e->d_name, "CMB", 3));

        long cap = read_long(dir, "capacity", -1);
        long e_now = read_long(dir, "energy_now", -1), e_full = read_long(dir, "energy_full", -1), power = read_long(dir, "power_now", -1);
        long c_now = read_long(dir, "charge_now", -1), c_full = read_long(dir, "charge_full", -1), cur = read_long(dir, "current_now", -1);
        long now = e_now >= 0 ? e_now : c_now, full = e_full >= 0 ? e_full : c_full, rate = e_now >= 0 ? power : cur;
        if (cap < 0 && now >= 0 && full > 0)
            cap = now * 100 / full;
        if (cap < 0) {                                          /* a mouse: only a level */
            char lvl[24];
            snprintf(buf, sizeof(buf), "%s/capacity_level", dir);
            if (read_file(buf, lvl, sizeof(lvl))) {
                cap = !strcasecmp(lvl, "Full") ? 100 : !strcasecmp(lvl, "High") ? 80 : !strcasecmp(lvl, "Normal") ? 50 :
                      !strcasecmp(lvl, "Low") ? 20 : !strcasecmp(lvl, "Critical") ? 5 : -1;
            }
        }
        b->percent = cap > 100 ? 100 : (int)cap;
        b->minutes = -1;
        if (now >= 0 && rate > 0) {
            if (!strcasecmp(b->status, "Discharging"))
                b->minutes = (int)(now * 60 / rate);
            else if (bat_charging(b) && full > now)
                b->minutes = (int)((full - now) * 60 / rate);
        }
        n++;
    }
    closedir(d);
    for (int i = 1; i < n; i++)                                 /* the computer's own battery first, then by name */
        for (int j = i; j > 0 && ((out[j].system && !out[j - 1].system) ||
                                  (out[j].system == out[j - 1].system && strcmp(out[j].name, out[j - 1].name) < 0)); j--) {
            struct battery t = out[j];
            out[j] = out[j - 1];
            out[j - 1] = t;
        }
    return n;
}

static void fmt_minutes(char *out, size_t n, int m)
{
    if (m >= 60)
        snprintf(out, n, "%d h %02d min", m / 60, m % 60);
    else
        snprintf(out, n, tr("%d min"), m);
}

/* ---- the network (nmcli) ------------------------------------------------------------------------------------------------------ */

enum net_kind { NET_NONE, NET_WIFI, NET_ETHERNET };

struct wifi {
    char ssid[64];
    int signal;
    bool secured, active, known;
};

struct netinfo {
    bool have_nm;                       /* nmcli runs */
    bool wifi_present;                  /* a Wi-Fi adapter exists */
    bool wifi_enabled;                  /* ... and the radio is on */
    enum net_kind kind;                 /* what is connected (Ethernet before Wi-Fi) */
    char dev[32];
    char conn[64];                      /* the connection's name */
    char ssid[64];
    int signal;                         /* Wi-Fi: 0..100 */
    char ip[48];
};

static const char *nmcli_program(void)
{
    const char *p = getenv("MELLAGUI_NMCLI");
    return p && *p ? p : "nmcli";
}

static int nmcli(char *out, size_t n, int timeout_ms, ...)
{
    char *argv[24];
    int k = 0;
    argv[k++] = (char *)nmcli_program();
    va_list ap;
    va_start(ap, timeout_ms);
    const char *a;
    while (k < 22 && (a = va_arg(ap, const char *)) != NULL)
        argv[k++] = (char *)a;
    va_end(ap);
    argv[k] = NULL;
    return bt_run_cmd(argv, out, n, timeout_ms);
}

/* The Wi-Fi networks around (strongest per name), the active one first, then by strength. `dev` NULL = any adapter. */
static int wifi_list(const char *dev, struct wifi *out, int max)
{
    static char text[16384];
    int rc = dev && *dev ? nmcli(text, sizeof(text), 8000, "-t", "-f", "IN-USE,SSID,SIGNAL,SECURITY", "dev", "wifi", "list", "ifname", dev, "--rescan", "no", NULL)
                         : nmcli(text, sizeof(text), 8000, "-t", "-f", "IN-USE,SSID,SIGNAL,SECURITY", "dev", "wifi", "list", "--rescan", "no", NULL);
    if (rc != 0)
        return 0;
    static char known[8192];
    known[0] = 0;
    if (nmcli(known, sizeof(known), 5000, "-t", "-f", "NAME,TYPE", "connection", "show", NULL) != 0)
        known[0] = 0;
    int n = 0;
    for (char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n")) {
        char f[4][96];
        if (terse_split(line, f, 4) < 3 || !f[1][0])
            continue;
        struct wifi w = { .signal = atoi(f[2]), .active = f[0][0] == '*', .secured = f[3][0] && strcmp(f[3], "--") != 0 };
        copy(w.ssid, sizeof(w.ssid), f[1]);
        int at = -1;
        for (int i = 0; i < n; i++)
            if (!strcmp(out[i].ssid, w.ssid))
                at = i;
        if (at >= 0) {
            if (w.active || w.signal > out[at].signal) {
                bool act = out[at].active || w.active;
                out[at] = w;
                out[at].active = act;
            }
            continue;
        }
        if (n < max)
            out[n++] = w;
    }
    char kcopy[8192];
    snprintf(kcopy, sizeof(kcopy), "%s", known);
    for (char *line = strtok(kcopy, "\n"); line; line = strtok(NULL, "\n")) {
        char f[2][96];
        if (terse_split(line, f, 2) < 2 || (strcmp(f[1], "802-11-wireless") && strcmp(f[1], "wifi")))
            continue;
        for (int i = 0; i < n; i++)
            if (!strcmp(out[i].ssid, f[0]))
                out[i].known = true;
    }
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && ((out[j].active && !out[j - 1].active) ||
                                  (out[j].active == out[j - 1].active && out[j].signal > out[j - 1].signal)); j--) {
            struct wifi t = out[j];
            out[j] = out[j - 1];
            out[j - 1] = t;
        }
    return n;
}

/* What is connected now. */
static void read_net(struct netinfo *ni)
{
    static char text[8192];
    memset(ni, 0, sizeof(*ni));
    int rc = nmcli(text, sizeof(text), 5000, "-t", "-f", "DEVICE,TYPE,STATE,CONNECTION", "dev", NULL);
    if (rc != 0)
        return;
    ni->have_nm = true;
    for (char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n")) {
        char f[4][96];
        if (terse_split(line, f, 4) < 3)
            continue;
        bool wifi = !strcmp(f[1], "wifi"), eth = !strcmp(f[1], "ethernet");
        if (wifi)
            ni->wifi_present = true;
        if ((!wifi && !eth) || strncmp(f[2], "connected", 9) != 0 || !strcmp(f[2], "connected (externally)"))
            continue;
        if (ni->kind == NET_ETHERNET || (ni->kind == NET_WIFI && !eth))
            continue;
        ni->kind = eth ? NET_ETHERNET : NET_WIFI;
        copy(ni->dev, sizeof(ni->dev), f[0]);
        copy(ni->conn, sizeof(ni->conn), f[3]);
    }
    char radio[32];
    ni->wifi_enabled = ni->wifi_present && nmcli(radio, sizeof(radio), 3000, "radio", "wifi", NULL) == 0 && !strncmp(radio, "enabled", 7);
    if (ni->kind == NET_WIFI) {
        struct wifi nets[MAX_NETS];
        int n = wifi_list(ni->dev, nets, MAX_NETS);
        for (int i = 0; i < n; i++)
            if (nets[i].active) {
                copy(ni->ssid, sizeof(ni->ssid), nets[i].ssid);
                ni->signal = nets[i].signal;
            }
        if (!ni->ssid[0])
            copy(ni->ssid, sizeof(ni->ssid), ni->conn);
    }
    if (ni->kind != NET_NONE) {
        char ip[256];
        if (nmcli(ip, sizeof(ip), 3000, "-t", "-f", "IP4.ADDRESS", "dev", "show", ni->dev, NULL) == 0) {
            char f[2][96];
            char *line = strtok(ip, "\n");
            if (line && terse_split(line, f, 2) >= 2) {
                char *slash = strchr(f[1], '/');
                if (slash)
                    *slash = 0;
                copy(ni->ip, sizeof(ni->ip), f[1]);
            }
        }
    }
}

/* ---- connecting with a password (nmcli --ask on a pty) ------------------------------------------------------------------------- */

/* Connects to a new secured network: nmcli asks for the password on its terminal, which is answered here, so the password is never on a command
 * line. Returns true on success; `msg` gets nmcli's last line. */
static bool connect_with_password(const char *ssid, const char *password, char *msg, size_t n)
{
    msg[0] = 0;
    if (ssid[0] == '-') {                                       /* (a network's name from the air must not be read as an option by nmcli) */
        copy(msg, n, tr("a network name that starts with a dash is not used"));
        return false;
    }
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0 || grantpt(master) < 0 || unlockpt(master) < 0) {
        copy(msg, n, tr("no terminal available"));
        if (master >= 0)
            close(master);
        return false;
    }
    char *slave_name = ptsname(master);
    if (!slave_name) {
        close(master);
        copy(msg, n, tr("no terminal available"));
        return false;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(master);
        return false;
    }
    if (pid == 0) {
        setsid();
        int s = open(slave_name, O_RDWR);
        if (s < 0)
            _exit(126);
#ifdef TIOCSCTTY
        ioctl(s, TIOCSCTTY, 0);
#endif
        dup2(s, 0);
        dup2(s, 1);
        dup2(s, 2);
        if (s > 2)
            close(s);
        close(master);
        setenv("LC_ALL", "C", 1);
        char *argv[] = { (char *)nmcli_program(), "--ask", "--wait", "30", "dev", "wifi", "connect", (char *)ssid, NULL };
        execvp(argv[0], argv);
        _exit(127);
    }
    char buf[2048];
    size_t len = 0;
    bool sent = false;
    uint64_t end = lm_now_ms() + 40000;
    int status = 0;
    bool exited = false;
    while (!exited && lm_now_ms() < end) {
        struct pollfd p = { .fd = master, .events = POLLIN };
        int r = poll(&p, 1, 200);
        if (r > 0 && (p.revents & POLLIN)) {
            char tmp[512];
            ssize_t k = read(master, tmp, sizeof(tmp));
            if (k > 0 && len + (size_t)k < sizeof(buf)) {
                memcpy(buf + len, tmp, (size_t)k);
                len += (size_t)k;
                buf[len] = 0;
            }
            if (!sent && strcasestr(buf, "assword")) {            /* "Password: " */
                sent = true;
                char line[256];
                int m = snprintf(line, sizeof(line), "%s\n", password);
                if (m > 0 && write(master, line, (size_t)m) < 0) {}
            }
        } else if (r > 0 && (p.revents & (POLLHUP | POLLERR))) {
            /* the child closed its side: fall through to waitpid */
        }
        if (waitpid(pid, &status, WNOHANG) == pid)
            exited = true;
    }
    if (!exited) {
        kill(-pid, SIGKILL);
        kill(pid, SIGKILL);
        waitpid(pid, &status, 0);
        copy(msg, n, tr("timed out"));
    }
    for (;;) {                                                  /* what is left in the pipe */
        struct pollfd p = { .fd = master, .events = POLLIN };
        if (poll(&p, 1, 0) <= 0)
            break;
        char tmp[512];
        ssize_t k = read(master, tmp, sizeof(tmp));
        if (k <= 0)
            break;
        if (len + (size_t)k < sizeof(buf)) {
            memcpy(buf + len, tmp, (size_t)k);
            len += (size_t)k;
            buf[len] = 0;
        }
    }
    close(master);
    buf[len] = 0;
    char *last = NULL;                                          /* the last non-empty line, without the password prompt and terminal noise */
    for (char *line = strtok(buf, "\r\n"); line; line = strtok(NULL, "\r\n")) {
        while (*line && (unsigned char)*line < 32)
            line++;
        if (*line && !strcasestr(line, "assword"))
            last = line;
    }
    if (last && !msg[0])
        copy(msg, n, last);
    return exited && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

/* ---- icons (premultiplied ARGB, drawn with signed distances) ---------------------------------------------------------------------- */

static float clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

/* Coverage of a rounded rectangle at pixel centre (x, y): the box is [x0, x1] x [y0, y1], corner radius r; 1 inside, 0 outside, soft over one pixel. */
static float cov_box(float x, float y, float x0, float y0, float x1, float y1, float r)
{
    float cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, hx = (x1 - x0) / 2 - r, hy = (y1 - y0) / 2 - r;
    float qx = fabsf(x - cx) - hx, qy = fabsf(y - cy) - hy;
    float d = hypotf(fmaxf(qx, 0.0f), fmaxf(qy, 0.0f)) + fminf(fmaxf(qx, qy), 0.0f) - r;
    return clamp01(0.5f - d);
}

static void blend(uint32_t *px, uint32_t rgb, float cov, float alpha)
{
    float a = cov * alpha;
    if (a <= 0.0f)
        return;
    uint32_t old = *px, oa = old >> 24;
    uint32_t na = (uint32_t)(a * 255.0f + 0.5f);
    uint32_t r = (uint32_t)((float)((rgb >> 16) & 255) * a + 0.5f), g = (uint32_t)((float)((rgb >> 8) & 255) * a + 0.5f), b = (uint32_t)((float)(rgb & 255) * a + 0.5f);
    uint32_t inv = 255 - na;                                    /* over what is there */
    uint32_t or_ = ((old >> 16) & 255) * inv / 255, og = ((old >> 8) & 255) * inv / 255, ob = (old & 255) * inv / 255;
    uint32_t oaa = oa * inv / 255;
    uint32_t A = LM_MIN(255u, na + oaa), R = LM_MIN(255u, r + or_), G = LM_MIN(255u, g + og), B = LM_MIN(255u, b + ob);
    *px = (A << 24) | (R << 16) | (G << 8) | B;
}

static uint32_t level_colour(int pct)
{
    return pct >= 50 ? lm_theme.ok : pct >= 20 ? lm_theme.warn : lm_theme.alert;
}

/* A battery lying on its side: outline, a fill of `pct`, and a bolt when it charges. */
static void draw_battery(uint32_t *px, int s, int pct, bool charging)
{
    memset(px, 0, (size_t)s * (size_t)s * 4);
    float fs = (float)s;
    float bx0 = fs * 0.06f, bx1 = fs * 0.86f, by0 = fs * 0.28f, by1 = fs * 0.72f, r = fs * 0.08f, line = fmaxf(1.3f, fs * 0.075f);
    uint32_t outline = lm_theme.text, fill = level_colour(pct < 0 ? 50 : pct);
    for (int y = 0; y < s; y++)
        for (int x = 0; x < s; x++) {
            float fx = (float)x + 0.5f, fy = (float)y + 0.5f;
            float outer = cov_box(fx, fy, bx0, by0, bx1, by1, r), inner = cov_box(fx, fy, bx0 + line, by0 + line, bx1 - line, by1 - line, fmaxf(r - line, 0.5f));
            blend(&px[y * s + x], outline, clamp01(outer - inner), 1.0f);
            float fw = (bx1 - line) - (bx0 + line + 1.0f);      /* the fill, from the left, a little in from the outline */
            float fx1 = bx0 + line + 1.0f + fw * (float)(pct < 0 ? 0 : pct) / 100.0f;
            float f = cov_box(fx, fy, bx0 + line + 1.0f, by0 + line + 1.0f, fx1, by1 - line - 1.0f, 0.6f);
            if (pct != 0)
                blend(&px[y * s + x], fill, f * inner, 1.0f);
            blend(&px[y * s + x], outline, cov_box(fx, fy, bx1 + 0.5f, fs * 0.40f, bx1 + fs * 0.09f + 0.5f, fs * 0.60f, 0.8f), 1.0f);     /* the nub */
        }
    if (charging) {                                             /* a bolt: two thin triangles, drawn as a polyline of boxes */
        float cx = (bx0 + bx1) / 2, cy = (by0 + by1) / 2;
        float pts[5][2] = { { cx + fs * 0.06f, cy - fs * 0.30f }, { cx - fs * 0.10f, cy + fs * 0.02f }, { cx + fs * 0.02f, cy + fs * 0.02f },
                            { cx - fs * 0.06f, cy + fs * 0.30f }, { cx + fs * 0.12f, cy - fs * 0.04f } };
        for (int y = 0; y < s; y++)
            for (int x = 0; x < s; x++) {
                float fx = (float)x + 0.5f, fy = (float)y + 0.5f, best = 1e9f;
                for (int i = 0; i < 4; i++) {                   /* the distance to the segments */
                    float ax = pts[i][0], ay = pts[i][1], bxx = pts[i + 1][0], byy = pts[i + 1][1];
                    float dx = bxx - ax, dy = byy - ay, t = clamp01(((fx - ax) * dx + (fy - ay) * dy) / (dx * dx + dy * dy));
                    best = fminf(best, hypotf(fx - (ax + t * dx), fy - (ay + t * dy)));
                }
                blend(&px[y * s + x], 0xffffff, clamp01(1.4f - best), 1.0f);
            }
    }
}

/* Wi-Fi: a dot and three arcs, as many lit as the signal says; `slash` = off. `on` = the button is coloured, the picture is made for that. */
static void draw_wifi(uint32_t *px, int s, int signal, bool slash, bool on)
{
    uint32_t bright = on ? lm_theme.on_colour : lm_theme.text, faint = on ? lm_theme.on_colour : lm_theme.text_dim;
    memset(px, 0, (size_t)s * (size_t)s * 4);
    float fs = (float)s, cx = fs * 0.5f, cy = fs * 0.84f;
    int lit = signal < 0 ? 0 : signal >= 70 ? 3 : signal >= 45 ? 2 : signal >= 20 ? 1 : 0;
    if (!slash && signal >= 0 && signal < 20)
        lit = 0;
    float radius[3] = { fs * 0.28f, fs * 0.52f, fs * 0.76f }, width = fmaxf(1.4f, fs * 0.09f);
    for (int y = 0; y < s; y++)
        for (int x = 0; x < s; x++) {
            float fx = (float)x + 0.5f, fy = (float)y + 0.5f, dx = fx - cx, dy = fy - cy, d = hypotf(dx, dy);
            float ang = atan2f(-dy, dx);                        /* 90 degrees = straight up */
            bool in_fan = ang > (float)M_PI / 4.0f && ang < 3.0f * (float)M_PI / 4.0f;
            blend(&px[y * s + x], bright, clamp01(fs * 0.085f + 0.5f - d), 1.0f);       /* the dot */
            for (int a = 0; a < 3; a++) {
                if (!in_fan)
                    continue;
                float cov = clamp01(width / 2 + 0.5f - fabsf(d - radius[a]));
                blend(&px[y * s + x], a < lit ? bright : faint, cov, a < lit ? 1.0f : 0.35f);
            }
        }
    if (slash) {                                                /* a red slash across */
        for (int y = 0; y < s; y++)
            for (int x = 0; x < s; x++) {
                float fx = (float)x + 0.5f, fy = (float)y + 0.5f;
                float x0 = fs * 0.14f, y0 = fs * 0.14f, x1 = fs * 0.86f, y1 = fs * 0.86f;
                float dx = x1 - x0, dy = y1 - y0, t = clamp01(((fx - x0) * dx + (fy - y0) * dy) / (dx * dx + dy * dy));
                float d = hypotf(fx - (x0 + t * dx), fy - (y0 + t * dy));
                blend(&px[y * s + x], lm_theme.alert, clamp01(width * 0.55f + 0.5f - d), 1.0f);
            }
    }
}

/* Bluetooth: the rune (a vertical stroke with two arrowheads); white (on the blue button) while the radio is on, dim while it is off, a green dot in a white
 * ring while something is connected. */
static void draw_bluetooth(uint32_t *px, int s, bool powered, bool connected)
{
    memset(px, 0, (size_t)s * (size_t)s * 4);
    float fs = (float)s, width = fmaxf(1.5f, fs * 0.1f);
    float pts[6][2] = { { 0.26f, 0.32f }, { 0.74f, 0.68f }, { 0.5f, 0.88f }, { 0.5f, 0.12f }, { 0.74f, 0.32f }, { 0.26f, 0.68f } };
    for (int y = 0; y < s; y++)
        for (int x = 0; x < s; x++) {
            float fx = (float)x + 0.5f, fy = (float)y + 0.5f, best = 1e9f;
            for (int i = 0; i < 5; i++) {
                float ax = pts[i][0] * fs, ay = pts[i][1] * fs, bx = pts[i + 1][0] * fs, by = pts[i + 1][1] * fs;
                float dx = bx - ax, dy = by - ay, t = clamp01(((fx - ax) * dx + (fy - ay) * dy) / (dx * dx + dy * dy));
                best = fminf(best, hypotf(fx - (ax + t * dx), fy - (ay + t * dy)));
            }
            blend(&px[y * s + x], powered ? lm_theme.on_colour : lm_theme.text_dim, clamp01(width / 2 + 0.5f - best), powered ? 1.0f : 0.55f);
            if (connected) {
                float d = hypotf(fx - fs * 0.83f, fy - fs * 0.83f);
                blend(&px[y * s + x], lm_theme.on_colour, clamp01(fs * 0.17f + 0.5f - d), 1.0f);
                blend(&px[y * s + x], lm_theme.ok, clamp01(fs * 0.12f + 0.5f - d), 1.0f);
            }
        }
}

/* The notification bell: a dome that flares out, a lip and a clapper; a red dot when something is unread, a slash while "do not disturb" is on. */
static void draw_bell(uint32_t *px, int s, bool unread, bool dnd)
{
    memset(px, 0, (size_t)s * (size_t)s * 4);
    float fs = (float)s, cx = fs * 0.5f;
    for (int y = 0; y < s; y++)
        for (int x = 0; x < s; x++) {
            float fx = (float)x + 0.5f, fy = (float)y + 0.5f, u = fy / fs, hw = -1.0f;      /* hw = half width of the bell at this height, in s units */
            if (u >= 0.17f && u < 0.40f) {                      /* the dome */
                float dy = (0.40f - u) / 0.23f;
                hw = 0.24f * sqrtf(fmaxf(1.0f - dy * dy, 0.0f));
            } else if (u >= 0.40f && u < 0.64f) {               /* the flare */
                hw = 0.24f + 0.12f * (u - 0.40f) / 0.24f;
            } else if (u >= 0.64f && u < 0.71f) {               /* the lip */
                hw = 0.40f;
            }
            float cov = hw > 0.0f ? clamp01(hw * fs - fabsf(fx - cx) + 0.5f) : 0.0f;
            blend(&px[y * s + x], lm_theme.text, cov, 1.0f);
            blend(&px[y * s + x], lm_theme.text, clamp01(fs * 0.075f + 0.5f - hypotf(fx - cx, fy - fs * 0.15f)), 1.0f);             /* the knob */
            blend(&px[y * s + x], lm_theme.text, clamp01(fs * 0.09f + 0.5f - hypotf(fx - cx, fy - fs * 0.82f)), 1.0f);              /* the clapper */
            if (unread)
                blend(&px[y * s + x], lm_theme.alert, clamp01(fs * 0.14f + 0.5f - hypotf(fx - fs * 0.80f, fy - fs * 0.22f)), 1.0f);
        }
    if (dnd) {
        float width = fmaxf(1.4f, fs * 0.09f);
        for (int y = 0; y < s; y++)
            for (int x = 0; x < s; x++) {
                float fx = (float)x + 0.5f, fy = (float)y + 0.5f;
                float x0 = fs * 0.12f, y0 = fs * 0.12f, x1 = fs * 0.88f, y1 = fs * 0.88f;
                float dx = x1 - x0, dy = y1 - y0, t = clamp01(((fx - x0) * dx + (fy - y0) * dy) / (dx * dx + dy * dy));
                blend(&px[y * s + x], lm_theme.warn, clamp01(width * 0.6f + 0.5f - hypotf(fx - (x0 + t * dx), fy - (y0 + t * dy))), 1.0f);
            }
    }
}

/* Ethernet: a plug (a body with a notch and a cable), white: its button is coloured. */
/* A USB stick: the metal plug above the body. */
static void draw_stick(uint32_t *px, int s)
{
    float u = (float)s / 22.0f;
    memset(px, 0, (size_t)s * (size_t)s * 4);
    for (int y = 0; y < s; y++)
        for (int x = 0; x < s; x++) {
            float fx = (float)x + 0.5f, fy = (float)y + 0.5f;
            float plug = cov_box(fx, fy, 7.5f * u, 2.0f * u, 14.5f * u, 8.0f * u, 1.0f * u);
            float body = cov_box(fx, fy, 5.5f * u, 8.5f * u, 16.5f * u, 20.0f * u, 3.0f * u);
            float pins = LM_MAX(cov_box(fx, fy, 9.0f * u, 3.8f * u, 10.4f * u, 5.8f * u, 0.0f), cov_box(fx, fy, 11.6f * u, 3.8f * u, 13.0f * u, 5.8f * u, 0.0f));
            blend(&px[y * s + x], lm_theme.text, LM_MAX(plug * (1.0f - pins), body), 1.0f);
        }
}

static void draw_ethernet(uint32_t *px, int s)
{
    memset(px, 0, (size_t)s * (size_t)s * 4);
    float fs = (float)s, line = fmaxf(1.3f, fs * 0.08f);
    for (int y = 0; y < s; y++)
        for (int x = 0; x < s; x++) {
            float fx = (float)x + 0.5f, fy = (float)y + 0.5f;
            float outer = cov_box(fx, fy, fs * 0.16f, fs * 0.18f, fs * 0.84f, fs * 0.66f, fs * 0.08f);
            float inner = cov_box(fx, fy, fs * 0.16f + line, fs * 0.18f + line, fs * 0.84f - line, fs * 0.66f - line, 0.5f);
            blend(&px[y * s + x], lm_theme.on_colour, clamp01(outer - inner), 1.0f);
            for (int k = 0; k < 4; k++)                         /* the contacts */
                blend(&px[y * s + x], lm_theme.on_colour, cov_box(fx, fy, fs * (0.30f + 0.12f * (float)k), fs * 0.30f, fs * (0.30f + 0.12f * (float)k) + line, fs * 0.54f, 0.2f), 1.0f);
            blend(&px[y * s + x], lm_theme.on_colour, cov_box(fx, fy, fs * 0.46f, fs * 0.66f, fs * 0.54f, fs * 0.88f, 0.2f), 1.0f);        /* the cable */
        }
}

/* ---- the tray buttons ------------------------------------------------------------------------------------------------------------- */

enum { ITEM_BATTERY, ITEM_NETWORK, ITEM_BELL, ITEM_BLUETOOTH, ITEM_DRIVES, ITEM_COUNT };

struct tray_item {
    uint32_t id, pool, buf;
    int size;
    uint32_t *map;
    size_t map_size;
    bool clicked;
    char text[32];
    char tip[192];                      /* the tooltip as the compositor knows it */
    uint32_t color;                     /* the button's colour as the compositor knows it (0 = the bar's own) */
    uint64_t icon_key;                  /* what the icon shows now (to redraw only on a change) */
    int which;
};

struct app {
    struct wlwin win;
    uint32_t tray, settings, menu_global;
    uint32_t tray_ver;                  /* 2: a button can have a colour, 3: a name, 4: a tooltip */
    struct tray_item item[ITEM_COUNT];
    bool want_battery, want_network, want_bluetooth, want_drives;
    struct drives drives;
    uint64_t drives_at;
    char drive_seen[DRIVES_MAX_VOLS][128];                        /* volumes met already: mounted once, not again after the user unmounted one */
    int ndrive_seen;
    char drive_todo[DRIVES_MAX_VOLS][128];                        /* volumes still to be mounted */
    int ndrive_todo;
    pid_t job;                                                    /* a mount or a removal that runs (0 = none): it may take minutes */
    int job_fd, job_kind;                                         /* what it says; 1 mount, 2 mount and open, 3 removal */
    char job_name[48];
    struct btinfo bt;
    uint64_t bt_at;
    struct { char mac[18]; bool w15, w5; } bt_warn[MAX_BT];       /* which device has been warned about its battery */
    struct battery bats[MAX_BAT];
    int nbats;
    struct netinfo net;
    struct wifi nets[MAX_NETS];
    int nnets;
    uint64_t bat_at, net_at;
    bool warned15, warned5;
    int menu_kind;                      /* 0 none, 1 battery, 2 network, 3 notifications, 4 Bluetooth */
    int unread;                         /* notifications not looked at (the settings value notes-unread) */
    bool dnd;                           /* "do not disturb" is on */
    bool bell_dirty;                    /* unread / dnd changed: look at the bell */
    struct { int action; char ssid[64]; bool secured, known; } menu_act[MENU_ENTRIES];
    int menu_n;
    char self[512];
};

enum { ACT_NONE, ACT_BT_DEVICES, ACT_BT_POWER, ACT_BT_SCAN, ACT_BT_CONNECT, ACT_BT_DISCONNECT, ACT_BT_PAIR, ACT_NOTES_SHOW, ACT_NOTES_DND, ACT_NOTES_CLEAR, ACT_RADIO, ACT_RESCAN, ACT_DISCONNECT, ACT_CONNECT_KNOWN, ACT_CONNECT_OPEN, ACT_CONNECT_PASSWORD, ACT_DRIVE_OPEN, ACT_DRIVE_EJECT };

static void buffer_nothing(struct wlc *c, uint32_t id, uint32_t op, const union lm_arg *args, void *data)
{
    (void)c; (void)id; (void)op; (void)args; (void)data;                    /* wl_buffer.release: the compositor copied the picture at once */
}

static void notify(struct app *a, const char *title, const char *body, int ms)
{
    if (!a->settings || !a->win.c)
        return;
    char msg[800];
    snprintf(msg, sizeof(msg), "%s\t%s\t%d", title, body, ms);
    WLC_SEND(a->win.c, a->settings, LM_MELLAGUI_SETTINGS_V1_REQ_SET, { .s = "notify" }, { .s = msg });
    wlc_flush(a->win.c);
}

static bool g_icon_wanted;                                      /* an item learnt its size: draw its icon now, not at the next poll */

static void tray_item_event(struct wlc *c, uint32_t id, uint32_t op, const union lm_arg *args, void *data)
{
    (void)c; (void)id;
    struct tray_item *it = data;
    if (op == LM_MELLAGUI_TRAY_ITEM_V1_EVT_SIZE && !it->buf && args[0].i >= 8 && args[0].i <= 64) {
        struct app *a = (struct app *)((char *)it - offsetof(struct app, item) - (size_t)it->which * sizeof(struct tray_item));
        int s = it->size = args[0].i;
        it->map_size = (size_t)s * (size_t)s * 4;
        int fd = memfd_create("mellagui-status-icon", MFD_CLOEXEC);
        if (fd < 0 || ftruncate(fd, (off_t)it->map_size) < 0) {
            if (fd >= 0)
                close(fd);
            return;
        }
        it->map = mmap(NULL, it->map_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (it->map == MAP_FAILED) {
            it->map = NULL;
            close(fd);
            return;
        }
        it->pool = wlc_alloc(a->win.c, &lm_wl_shm_pool_interface, NULL, NULL);
        WLC_SEND(a->win.c, a->win.shm, LM_WL_SHM_REQ_CREATE_POOL, { .n = it->pool }, { .h = fd }, { .i = (int32_t)it->map_size });
        close(fd);
        it->buf = wlc_alloc(a->win.c, &lm_wl_buffer_interface, buffer_nothing, NULL);
        WLC_SEND(a->win.c, it->pool, LM_WL_SHM_POOL_REQ_CREATE_BUFFER, { .n = it->buf }, { .i = 0 }, { .i = s }, { .i = s }, { .i = s * 4 },
                 { .u = LM_WL_SHM_FORMAT_ARGB8888 });
        WLC_SEND0(a->win.c, it->pool, LM_WL_SHM_POOL_REQ_DESTROY);
        wlc_forget(a->win.c, it->pool);
        it->pool = 0;
        it->icon_key = UINT64_MAX;                                      /* the next update draws it */
        g_icon_wanted = true;
    } else if (op == LM_MELLAGUI_TRAY_ITEM_V1_EVT_CLICKED) {
        it->clicked = true;
    }
}

static void item_make(struct app *a, int which)
{
    struct tray_item *it = &a->item[which];
    if (it->id)
        return;
    it->which = which;
    it->id = wlc_alloc(a->win.c, &lm_mellagui_tray_item_v1_interface, tray_item_event, it);
    WLC_SEND(a->win.c, a->tray, LM_MELLAGUI_TRAY_V1_REQ_CREATE_ITEM, { .n = it->id });
    if (a->tray_ver >= 3) {
        static const char *const names[ITEM_COUNT] = { "battery", "network", "bell", "bluetooth", "drives" };
        WLC_SEND(a->win.c, it->id, LM_MELLAGUI_TRAY_ITEM_V1_REQ_SET_NAME, { .s = names[which] });
    }
    it->icon_key = UINT64_MAX;
}

static void item_drop(struct app *a, int which)
{
    struct tray_item *it = &a->item[which];
    if (!it->id)
        return;
    WLC_SEND0(a->win.c, it->id, LM_MELLAGUI_TRAY_ITEM_V1_REQ_DESTROY);
    wlc_forget(a->win.c, it->id);
    if (it->buf) {
        WLC_SEND0(a->win.c, it->buf, LM_WL_BUFFER_REQ_DESTROY);
        wlc_forget(a->win.c, it->buf);
    }
    if (it->map)
        munmap(it->map, it->map_size);
    memset(it, 0, sizeof(*it));
}

static void item_set(struct app *a, int which, uint64_t icon_key, const char *text, void (*draw)(struct app *, struct tray_item *))
{
    struct tray_item *it = &a->item[which];
    if (!it->id)
        return;
    if (it->buf && it->icon_key != icon_key) {
        it->icon_key = icon_key;
        draw(a, it);
        WLC_SEND(a->win.c, it->id, LM_MELLAGUI_TRAY_ITEM_V1_REQ_SET_ICON, { .o = it->buf });
    }
    if (strcmp(it->text, text)) {
        copy(it->text, sizeof(it->text), text);
        WLC_SEND(a->win.c, it->id, LM_MELLAGUI_TRAY_ITEM_V1_REQ_SET_TEXT, { .s = it->text });
    }
}

/* The button's own colour (0 = the bar's); a compositor with the first version of the tray cannot, the white picture then sits on the grey button. */
static void item_color(struct app *a, int which, uint32_t color)
{
    struct tray_item *it = &a->item[which];
    if (!it->id || a->tray_ver < 2 || it->color == color)
        return;
    it->color = color;
    WLC_SEND(a->win.c, it->id, LM_MELLAGUI_TRAY_ITEM_V1_REQ_SET_COLOR, { .u = color });
}

/* What the bar says when the pointer rests on the button. */
static void item_tip(struct app *a, int which, const char *tip)
{
    struct tray_item *it = &a->item[which];
    if (!it->id || a->tray_ver < 4 || !strcmp(it->tip, tip))
        return;
    copy(it->tip, sizeof(it->tip), tip);
    WLC_SEND(a->win.c, it->id, LM_MELLAGUI_TRAY_ITEM_V1_REQ_SET_TOOLTIP, { .s = it->tip });
}

static void battery_tip(const struct battery *b, char *out, size_t n)
{
    char t[32];
    size_t o = (size_t)snprintf(out, n, tr("Battery"));
    if (b->percent >= 0 && o < n)
        o += (size_t)snprintf(out + o, n - o, " %d%%", b->percent);
    if (o < n)
        o += (size_t)snprintf(out + o, n - o, ", %s", b->status);
    if (b->minutes >= 0 && o < n) {
        fmt_minutes(t, sizeof(t), b->minutes);
        snprintf(out + o, n - o, "\n%s %s", t, bat_charging(b) ? tr("until full") : tr("left"));
    }
}

static void network_tip(const struct netinfo *n, char *out, size_t size)
{
    if (n->kind == NET_WIFI)
        snprintf(out, size, tr("Wi-Fi: %.40s (%d%%)%s%s"), n->ssid, n->signal, n->ip[0] ? "\n" : "", n->ip);
    else if (n->kind == NET_ETHERNET)
        snprintf(out, size, tr("Ethernet connected%s%s"), n->ip[0] ? "\n" : "", n->ip);
    else if (n->wifi_present && !n->wifi_enabled)
        snprintf(out, size, tr("Wi-Fi is off"));
    else
        snprintf(out, size, tr("Not connected"));
}

static void bluetooth_tip(const struct btinfo *bt, char *out, size_t n)
{
    if (!bt->powered) {
        snprintf(out, n, tr("Bluetooth is off"));
        return;
    }
    size_t o = (size_t)snprintf(out, n, tr("Bluetooth is on"));
    int shown = 0;
    for (int i = 0; i < bt->n && shown < 3 && o < n; i++) {
        const struct btdev *d = &bt->dev[i];
        if (!d->connected)
            continue;
        o += (size_t)snprintf(out + o, n - o, "\n%.40s", d->name);
        if (d->battery >= 0 && o < n)
            o += (size_t)snprintf(out + o, n - o, " (%d%%)", d->battery);
        shown++;
    }
    if (!shown && o < n)
        snprintf(out + o, n - o, tr("\nNo device connected"));
}

/* The network button is coloured while there is a connection or the Wi-Fi radio is on. */
static bool net_on(const struct netinfo *n)
{
    return n->kind == NET_ETHERNET || n->kind == NET_WIFI || (n->wifi_present && n->wifi_enabled);
}

static void draw_battery_item(struct app *a, struct tray_item *it)
{
    const struct battery *b = a->nbats > 0 ? &a->bats[0] : NULL;
    draw_battery(it->map, it->size, b ? b->percent : -1, b && bat_charging(b));
}

static void draw_bell_item(struct app *a, struct tray_item *it)
{
    draw_bell(it->map, it->size, a->unread > 0, a->dnd);
}

static void draw_bluetooth_item(struct app *a, struct tray_item *it)
{
    draw_bluetooth(it->map, it->size, a->bt.powered, a->bt.nconn > 0);
}

static void draw_drives_item(struct app *a, struct tray_item *it)
{
    (void)a;
    draw_stick(it->map, it->size);
}

static void draw_network_item(struct app *a, struct tray_item *it)
{
    const struct netinfo *n = &a->net;
    if (n->kind == NET_ETHERNET)
        draw_ethernet(it->map, it->size);
    else if (n->kind == NET_WIFI)
        draw_wifi(it->map, it->size, n->signal, false, true);
    else
        draw_wifi(it->map, it->size, -1, !net_on(n), net_on(n));
}

/* The two buttons follow what there is: a battery button only while there is a battery, a network button while nmcli runs. */
static void items_update(struct app *a)
{
    bool have_bat = a->want_battery && a->nbats > 0 && a->bats[0].system;
    if (have_bat)
        item_make(a, ITEM_BATTERY);
    else
        item_drop(a, ITEM_BATTERY);
    if (have_bat) {
        const struct battery *b = &a->bats[0];
        char t[32] = "";
        if (b->percent >= 0)
            snprintf(t, sizeof(t), "%d%%", b->percent);
        item_set(a, ITEM_BATTERY, (uint64_t)(b->percent + 2) * 4 + (bat_charging(b) ? 1 : 0) + ((uint64_t)lm_theme.text << 32), t, draw_battery_item);
        char tip[192];
        battery_tip(b, tip, sizeof(tip));
        item_tip(a, ITEM_BATTERY, tip);
    }
    bool have_net = a->want_network && a->net.have_nm;
    if (have_net)
        item_make(a, ITEM_NETWORK);
    else
        item_drop(a, ITEM_NETWORK);
    if (have_net) {
        const struct netinfo *n = &a->net;
        char t[32] = "";
        if (n->kind == NET_WIFI)
            snprintf(t, sizeof(t), "%.14s", n->ssid);
        else if (n->kind == NET_ETHERNET)
            snprintf(t, sizeof(t), tr("Ethernet"));
        uint64_t key = (uint64_t)n->kind * 1000 + (uint64_t)(n->signal / 10) * 10 + (n->wifi_enabled ? 1 : 0) + (n->wifi_present ? 2 : 0) + ((uint64_t)lm_theme.text << 32);
        item_set(a, ITEM_NETWORK, key, t, draw_network_item);
        item_color(a, ITEM_NETWORK, net_on(n) ? 0xff000000u | lm_theme.btn_green : 0);
        char tip[192];
        network_tip(n, tip, sizeof(tip));
        item_tip(a, ITEM_NETWORK, tip);
    }
    bool have_bt = a->want_bluetooth && a->bt.have;
    if (have_bt)
        item_make(a, ITEM_BLUETOOTH);
    else
        item_drop(a, ITEM_BLUETOOTH);
    if (have_bt) {
        char t[32] = "";
        if (a->bt.nconn > 0 && a->bt.first_battery >= 0)
            snprintf(t, sizeof(t), "%.12s %d%%", a->bt.first, a->bt.first_battery);        /* the name and the device's own battery */
        else if (a->bt.nconn > 0)
            snprintf(t, sizeof(t), "%.14s", a->bt.first);
        item_set(a, ITEM_BLUETOOTH, (a->bt.powered ? 2u : 0u) + (a->bt.nconn > 0 ? 1u : 0u) + ((uint64_t)lm_theme.on_colour << 32), t, draw_bluetooth_item);
        item_color(a, ITEM_BLUETOOTH, a->bt.powered ? 0xff000000u | lm_theme.icon_bluetooth : 0);
        char tip[192];
        bluetooth_tip(&a->bt, tip, sizeof(tip));
        item_tip(a, ITEM_BLUETOOTH, tip);
    }
    bool have_drives = a->drives.ndisks > 0 && a->tray_ver >= 5;        /* (an older compositor takes four buttons of a program) */
    if (have_drives)
        item_make(a, ITEM_DRIVES);
    else
        item_drop(a, ITEM_DRIVES);
    if (have_drives) {
        char t[32] = "", tip[192];
        size_t o = 0;
        if (a->drives.ndisks > 1)
            snprintf(t, sizeof(t), "%d", a->drives.ndisks);
        for (int i = 0; i < a->drives.ndisks && o < sizeof(tip); i++)
            o += (size_t)snprintf(tip + o, sizeof(tip) - o, "%s%s", i ? "\n" : "", a->drives.disk[i].name);
        item_set(a, ITEM_DRIVES, 1 + ((uint64_t)lm_theme.text << 32), t, draw_drives_item);
        item_tip(a, ITEM_DRIVES, tip);
    }
    bool have_bell = a->settings && (a->unread > 0 || a->dnd);          /* the bell is there while there is something to read or DND is on */
    if (have_bell)
        item_make(a, ITEM_BELL);
    else
        item_drop(a, ITEM_BELL);
    if (have_bell) {
        char t[32] = "";
        if (a->unread > 0)
            snprintf(t, sizeof(t), "%d", a->unread);
        else
            snprintf(t, sizeof(t), "DND");
        item_set(a, ITEM_BELL, (uint64_t)LM_MIN(a->unread, 99) * 4 + (a->dnd ? 2 : 0) + (a->unread > 0 ? 1 : 0) + ((uint64_t)lm_theme.text << 32), t, draw_bell_item);
        char tip[96];
        if (a->unread > 0)
            snprintf(tip, sizeof(tip), trn("%d unread notification%s", "%d unread notifications%s", a->unread), a->unread, a->dnd ? tr("\nDo not disturb is on") : "");
        else
            snprintf(tip, sizeof(tip), tr("Do not disturb is on"));
        item_tip(a, ITEM_BELL, tip);
    }
}

static void refresh_battery(struct app *a)
{
    a->nbats = read_batteries(power_root(), a->bats, MAX_BAT);
    a->bat_at = lm_now_ms();
    if (a->nbats > 0 && a->bats[0].system && a->bats[0].percent >= 0) {         /* a warning when it runs low */
        const struct battery *b = &a->bats[0];
        bool dis = !strcasecmp(b->status, "Discharging");
        if (!dis || b->percent > 20) {
            a->warned15 = a->warned5 = false;
        } else if (dis && b->percent <= 5 && !a->warned5) {
            a->warned5 = a->warned15 = true;
            notify(a, tr("Battery almost empty"), tr("Plug the computer in now"), 0);
        } else if (dis && b->percent <= 15 && !a->warned15) {
            a->warned15 = true;
            char body[96];
            snprintf(body, sizeof(body), tr("%d%% left"), b->percent);
            notify(a, tr("Battery low"), body, 10000);
        }
    }
}

/* A connected Bluetooth device whose own battery is low (15 %, again below 5 %) says so once, like the laptop's battery does. */
static void bt_battery_warnings(struct app *a)
{
    for (int i = 0; i < a->bt.n; i++) {
        const struct btdev *d = &a->bt.dev[i];
        int slot = -1;
        for (int k = 0; k < MAX_BT && slot < 0; k++)
            if (!strcmp(a->bt_warn[k].mac, d->mac))
                slot = k;
        for (int k = 0; k < MAX_BT && slot < 0; k++)
            if (!a->bt_warn[k].mac[0]) {
                slot = k;
                copy(a->bt_warn[k].mac, sizeof(a->bt_warn[k].mac), d->mac);
            }
        if (slot < 0 || !d->connected || d->battery < 0)
            continue;
        if (d->battery > 20) {
            a->bt_warn[slot].w15 = a->bt_warn[slot].w5 = false;
        } else if (d->battery <= 5 && !a->bt_warn[slot].w5) {
            a->bt_warn[slot].w5 = a->bt_warn[slot].w15 = true;
            char body[96];
            snprintf(body, sizeof(body), "%.40s: %d%% left", d->name, d->battery);
            notify(a, tr("Bluetooth battery almost empty"), body, 0);
        } else if (d->battery <= 15 && !a->bt_warn[slot].w15) {
            a->bt_warn[slot].w15 = true;
            char body[96];
            snprintf(body, sizeof(body), "%.40s: %d%% left", d->name, d->battery);
            notify(a, tr("Bluetooth battery low"), body, 10000);
        }
    }
}

static void refresh_bt(struct app *a)
{
    read_bt(&a->bt);
    a->bt_at = lm_now_ms();
    bt_battery_warnings(a);
}

static void refresh_net(struct app *a)
{
    read_net(&a->net);
    a->net_at = lm_now_ms();
}

/* ---- menus ------------------------------------------------------------------------------------------------------------------------ */

static void menu_line(char *buf, size_t n, size_t *o, const char *line)
{
    *o += (size_t)snprintf(buf + *o, n - *o, "%s%.46s", *o ? "\n" : "", line);
}

static void open_battery_menu(struct app *a)
{
    char buf[1024];
    size_t o = 0;
    a->menu_n = 0;
    for (int i = 0; i < a->nbats && a->menu_n < MENU_ENTRIES; i++) {
        const struct battery *b = &a->bats[i];
        char line[96], t[32];
        const char *name = b->model[0] ? b->model : b->system ? tr("Battery") : b->name;
        if (b->percent >= 0)
            snprintf(line, sizeof(line), "~%.24s  %d%%  %s", name, b->percent, b->status);
        else
            snprintf(line, sizeof(line), "~%.24s  %s", name, b->status);
        menu_line(buf, sizeof(buf), &o, line);
        a->menu_act[a->menu_n++].action = ACT_NONE;
        if (b->minutes >= 0 && a->menu_n < MENU_ENTRIES) {
            fmt_minutes(t, sizeof(t), b->minutes);
            snprintf(line, sizeof(line), "~   %s %s", t, bat_charging(b) ? tr("until full") : tr("left"));
            menu_line(buf, sizeof(buf), &o, line);
            a->menu_act[a->menu_n++].action = ACT_NONE;
        }
    }
    if (!a->menu_n)
        return;
    a->menu_kind = 1;
    wlwin_menu(&a->win, buf);
}

static void open_network_menu(struct app *a)
{
    refresh_net(a);
    a->nnets = a->net.wifi_enabled ? wifi_list(NULL, a->nets, MAX_NETS) : 0;
    char buf[2048], line[128];
    size_t o = 0;
    a->menu_n = 0;
#define ADD(act, text, ssid_, secured_, known_) do { \
        if (a->menu_n < MENU_ENTRIES) { \
            menu_line(buf, sizeof(buf), &o, text); \
            a->menu_act[a->menu_n].action = (act); \
            copy(a->menu_act[a->menu_n].ssid, sizeof(a->menu_act[0].ssid), ssid_); \
            a->menu_act[a->menu_n].secured = (secured_); \
            a->menu_act[a->menu_n].known = (known_); \
            a->menu_n++; \
        } } while (0)
    if (a->net.kind == NET_WIFI)
        snprintf(line, sizeof(line), tr("~Connected to %.20s  %s"), a->net.ssid, a->net.ip);
    else if (a->net.kind == NET_ETHERNET)
        snprintf(line, sizeof(line), tr("~Ethernet connected  %s"), a->net.ip);
    else
        snprintf(line, sizeof(line), tr("~Not connected"));
    ADD(ACT_NONE, line, "", false, false);
    if (a->net.wifi_present) {
        ADD(ACT_RADIO, a->net.wifi_enabled ? tr("Turn Wi-Fi off") : tr("Turn Wi-Fi on"), "", false, false);
        if (a->net.wifi_enabled)
            ADD(ACT_RESCAN, tr("Scan for networks"), "", false, false);
    }
    for (int i = 0; i < a->nnets; i++) {
        const struct wifi *w = &a->nets[i];
        snprintf(line, sizeof(line), "%c %.22s %3d%%%s", w->active ? '*' : ' ', w->ssid, w->signal, w->secured ? tr(" lock") : "");
        ADD(w->active ? ACT_DISCONNECT : w->known ? ACT_CONNECT_KNOWN : w->secured ? ACT_CONNECT_PASSWORD : ACT_CONNECT_OPEN, line, w->ssid, w->secured, w->known);
    }
#undef ADD
    a->menu_kind = 2;
    wlwin_menu(&a->win, buf);
}

static void open_bluetooth_menu(struct app *a)
{
    refresh_bt(a);
    char buf[2048], line[128];
    size_t o = 0;
    a->menu_n = 0;
#define ADD(act, text, mac_, conn_) do { \
        if (a->menu_n < MENU_ENTRIES) { \
            menu_line(buf, sizeof(buf), &o, text); \
            a->menu_act[a->menu_n].action = (act); \
            copy(a->menu_act[a->menu_n].ssid, sizeof(a->menu_act[0].ssid), mac_); \
            a->menu_act[a->menu_n].known = (conn_); \
            a->menu_n++; \
        } } while (0)
    if (!a->bt.powered)
        snprintf(line, sizeof(line), tr("~Bluetooth is off"));
    else if (a->bt.nconn > 0)
        snprintf(line, sizeof(line), tr("~Bluetooth on, %d connected"), a->bt.nconn);
    else
        snprintf(line, sizeof(line), tr("~Bluetooth on"));
    ADD(ACT_NONE, line, "", false);
    ADD(ACT_BT_DEVICES, tr("Devices around..."), "", false);
    ADD(ACT_BT_POWER, a->bt.powered ? tr("Turn Bluetooth off") : tr("Turn Bluetooth on"), "", false);
    if (a->bt.powered) {
        ADD(ACT_BT_SCAN, tr("Scan for devices (8 s)"), "", false);
        for (int i = 0; i < a->bt.n; i++) {
            const struct btdev *d = &a->bt.dev[i];
            char bat[16] = "";
            if (d->connected && d->battery >= 0)
                snprintf(bat, sizeof(bat), "  %d%%", d->battery);
            snprintf(line, sizeof(line), "%c %.24s%s%s", d->connected ? '*' : d->paired ? ' ' : '+', d->name, bat, d->paired || d->connected ? "" : " (new)");
            ADD(d->connected ? ACT_BT_DISCONNECT : d->paired ? ACT_BT_CONNECT : ACT_BT_PAIR, line, d->mac, d->connected);
        }
    }
#undef ADD
    a->menu_kind = 4;
    wlwin_menu(&a->win, buf);
}

/* The last non-empty line of a program's output, for a notification. */
static const char *last_line(char *text)
{
    trim(text);
    char *nl = strrchr(text, '\n');
    return nl ? nl + 1 : text;
}

static void bt_action(struct app *a, int action, const char *mac)
{
    static char out[2048];
    const char *name = mac;
    for (int i = 0; i < a->bt.n; i++)
        if (!strcmp(a->bt.dev[i].mac, mac))
            name = a->bt.dev[i].name;
    int rc;
    switch (action) {
    case ACT_BT_POWER:
        rc = btctl(out, sizeof(out), 8000, "power", a->bt.powered ? "off" : "on", NULL);
        if (rc != 0)
            notify(a, tr("Bluetooth"), out[0] ? last_line(out) : tr("Could not switch it (is it blocked? rfkill unblock bluetooth)"), 8000);
        break;
    case ACT_BT_SCAN:
    {
        int before = 0, after = 0;
        for (int i = 0; i < a->bt.n; i++)
            before += !a->bt.dev[i].paired && !a->bt.dev[i].connected;
        btctl(out, sizeof(out), 14000, "--timeout", "8", "scan", "on", NULL);
        refresh_bt(a);
        for (int i = 0; i < a->bt.n; i++)
            after += !a->bt.dev[i].paired && !a->bt.dev[i].connected;
        char msg[96];
        if (after > before)
            snprintf(msg, sizeof(msg), trn("Scan finished: %d new device in the menu (+)", "Scan finished: %d new devices in the menu (+)", after - before), after - before);
        else
            snprintf(msg, sizeof(msg), tr("Scan finished: no new devices with a name found"));
        notify(a, tr("Bluetooth"), msg, 5000);
        break;
    }
    case ACT_BT_CONNECT:
        rc = btctl(out, sizeof(out), 20000, "connect", mac, NULL);
        if (rc == 0 && strstr(out, "successful"))
            notify(a, tr("Bluetooth connected"), name, 6000);
        else
            notify(a, tr("Bluetooth: could not connect"), bt_explain(out) ? bt_explain(out) : out[0] ? last_line(out) : tr("No answer"), 12000);
        break;
    case ACT_BT_DISCONNECT:
        rc = btctl(out, sizeof(out), 10000, "disconnect", mac, NULL);
        notify(a, tr("Bluetooth"), rc == 0 ? tr("Disconnected") : out[0] ? last_line(out) : tr("Could not disconnect"), 4000);
        break;
    case ACT_BT_PAIR:
        rc = btctl(out, sizeof(out), 30000, "pair", mac, NULL);
        if (rc != 0 || !strstr(out, "successful")) {
            notify(a, tr("Bluetooth pairing failed"), bt_explain(out) ? bt_explain(out) : out[0] ? last_line(out) : tr("No answer from the device"), 10000);
            break;
        }
        btctl(out, sizeof(out), 5000, "trust", mac, NULL);          /* so that it reconnects by itself next time */
        rc = btctl(out, sizeof(out), 20000, "connect", mac, NULL);
        if (rc == 0)
            notify(a, tr("Bluetooth connected"), name, 6000);
        else
            notify(a, tr("Paired, but it did not connect"), bt_explain(out) ? bt_explain(out) : out[0] ? last_line(out) : tr("No answer from the device"), 12000);
        break;
    default:
        break;
    }
    refresh_bt(a);
    items_update(a);
}

static void settings_send(struct app *a, const char *key, const char *value)
{
    if (a->settings)
        WLC_SEND(a->win.c, a->settings, LM_MELLAGUI_SETTINGS_V1_REQ_SET, { .s = key }, { .s = value });
}

/* Another program of ours next to this one (started twice, so that nobody has to wait for it). */
static void start_sibling(struct app *a, const char *prog)
{
    char path[sizeof(a->self) + 32];
    snprintf(path, sizeof(path), "%s", a->self);
    char *slash = strrchr(path, '/');
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) {
            setsid();
            if (slash) {
                snprintf(slash + 1, sizeof(path) - (size_t)(slash + 1 - path), "%s", prog);
                execl(path, path, (char *)NULL);
            }
            execlp(prog, prog, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
}

static void open_bell_menu(struct app *a)
{
    char buf[512], line[96];
    size_t o = 0;
    a->menu_n = 0;
    if (a->unread > 0)
        snprintf(line, sizeof(line), trn("~%d unread notification", "~%d unread notifications", a->unread), a->unread);
    else
        snprintf(line, sizeof(line), tr("~No unread notifications"));
    menu_line(buf, sizeof(buf), &o, line);
    a->menu_act[a->menu_n++].action = ACT_NONE;
    menu_line(buf, sizeof(buf), &o, tr("Show notifications..."));
    a->menu_act[a->menu_n++].action = ACT_NOTES_SHOW;
    menu_line(buf, sizeof(buf), &o, a->dnd ? tr("Turn Do not disturb off") : tr("Turn Do not disturb on"));
    a->menu_act[a->menu_n++].action = ACT_NOTES_DND;
    menu_line(buf, sizeof(buf), &o, tr("Clear the history"));
    a->menu_act[a->menu_n++].action = ACT_NOTES_CLEAR;
    a->menu_kind = 3;
    wlwin_menu(&a->win, buf);
}

/* ---- USB sticks and external disks ------------------------------------------------------------------------------------ */

static void paint_nothing(struct wlwin *w);
static void global_event(struct wlwin *w, uint32_t name, const char *iface, uint32_t ver);

/* Mounting and removing run in a child of their own: writing out a stick can take minutes and the other buttons stay alive. */
static bool drive_job(struct app *a, int kind, int vol)
{
    int p[2];
    if (a->job || pipe2(p, O_CLOEXEC) < 0)
        return false;
    pid_t pid = fork();
    if (pid == 0) {
        close(p[0]);
        char msg[512] = "";
        bool ok = kind == 3 ? drives_eject(&a->drives, a->drives.vol[vol].disk, msg, sizeof(msg))
                            : drives_mount(&a->drives.vol[vol], msg, sizeof(msg));
        if (write(p[1], msg, strlen(msg)) < 0) {}
        _exit(ok ? 0 : 1);
    }
    close(p[1]);
    if (pid < 0) {
        close(p[0]);
        return false;
    }
    a->job = pid;
    a->job_fd = p[0];
    a->job_kind = kind;
    copy(a->job_name, sizeof(a->job_name), kind == 3 ? a->drives.disk[a->drives.vol[vol].disk].name : a->drives.vol[vol].label);
    return true;
}

static void drives_open(struct app *a, const char *path)
{
    char prog[sizeof(a->self) + 32];
    snprintf(prog, sizeof(prog), "%s", a->self);
    char *slash = strrchr(prog, '/');
    if (slash)
        snprintf(slash + 1, sizeof(prog) - (size_t)(slash + 1 - prog), "mellagui-files");
    else
        snprintf(prog, sizeof(prog), "mellagui-files");
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) {
            setsid();
            signal(SIGCHLD, SIG_DFL);
            execlp(prog, prog, path, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
}

/* The next volume that waits to be mounted. */
static void drives_next(struct app *a)
{
    while (!a->job && a->ndrive_todo > 0) {
        char id[128];
        copy(id, sizeof(id), a->drive_todo[0]);
        memmove(a->drive_todo[0], a->drive_todo[1], (size_t)--a->ndrive_todo * sizeof(a->drive_todo[0]));
        for (int i = 0; i < a->drives.nvols; i++)
            if (!strcmp(a->drives.vol[i].id, id) && !a->drives.vol[i].mount[0])
                drive_job(a, 1, i);
    }
}

/* Reads the list again; a volume that was not there before is mounted. */
static void refresh_drives(struct app *a)
{
    drives_read(&a->drives);
    a->drives_at = lm_now_ms();
    char seen[DRIVES_MAX_VOLS][128];
    int n = 0;
    for (int i = 0; i < a->drives.nvols; i++) {
        const struct drive_vol *v = &a->drives.vol[i];
        bool met = false;
        for (int k = 0; k < a->ndrive_seen; k++)
            met = met || !strcmp(a->drive_seen[k], v->id);
        if (!met && !v->mount[0] && !v->locked && a->ndrive_todo < DRIVES_MAX_VOLS)
            copy(a->drive_todo[a->ndrive_todo++], sizeof(a->drive_todo[0]), v->id);
        else if (!met && v->locked)
            notify(a, tr("Encrypted drive"), tr("Opening encrypted drives is not supported yet"), 8000);
        copy(seen[n++], sizeof(seen[0]), v->id);
    }
    memcpy(a->drive_seen, seen, sizeof(seen));
    a->ndrive_seen = n;
    drives_next(a);
}

/* The running mount or removal has ended: says so. */
static void drives_job_done(struct app *a)
{
    int status = 0;
    if (!a->job || waitpid(a->job, &status, WNOHANG) != a->job)
        return;
    char msg[512] = "";
    ssize_t k = read(a->job_fd, msg, sizeof(msg) - 1);
    msg[k > 0 ? k : 0] = 0;
    close(a->job_fd);
    a->job = 0;
    bool ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    char body[640];
    if (a->job_kind == 3) {
        snprintf(body, sizeof(body), "%s%s%.500s", a->job_name, ok ? tr(" can be pulled out now") : ": ", ok ? "" : msg);
        notify(a, ok ? tr("Safe to remove") : tr("Do not pull it out yet"), body, ok ? 8000 : 0);
    } else if (!ok) {
        snprintf(body, sizeof(body), "%s: %.500s", a->job_name, msg);
        notify(a, tr("Cannot open the drive"), body, 0);
    } else if (a->job_kind == 2) {
        drives_open(a, msg);
    } else {
        notify(a, tr("Drive connected"), a->job_name, 5000);
    }
    refresh_drives(a);
    items_update(a);
}

static void open_drives_menu(struct app *a)
{
    char buf[1024], line[128];
    size_t o = 0;
    a->menu_n = 0;
    for (int d = 0; d < a->drives.ndisks && a->menu_n < MENU_ENTRIES - 1; d++) {
        for (int i = 0; i < a->drives.nvols && a->menu_n < MENU_ENTRIES - 1; i++) {
            const struct drive_vol *v = &a->drives.vol[i];
            if (v->disk != d)
                continue;
            double gb = (double)v->size / 1e9;
            snprintf(line, sizeof(line), v->locked ? tr("~%s  (%.*f GB, encrypted)") : tr("Open %s  (%.*f GB)"), v->label, gb < 10 ? 1 : 0, gb);
            menu_line(buf, sizeof(buf), &o, line);
            a->menu_act[a->menu_n].action = v->locked ? ACT_NONE : ACT_DRIVE_OPEN;
            copy(a->menu_act[a->menu_n++].ssid, sizeof(a->menu_act[0].ssid), v->dev);
        }
        for (int i = 0; i < a->drives.nvols; i++)
            if (a->drives.vol[i].disk == d) {
                snprintf(line, sizeof(line), tr("Safely remove %s"), a->drives.disk[d].name);
                menu_line(buf, sizeof(buf), &o, line);
                a->menu_act[a->menu_n].action = ACT_DRIVE_EJECT;
                copy(a->menu_act[a->menu_n++].ssid, sizeof(a->menu_act[0].ssid), a->drives.vol[i].dev);
                break;
            }
    }
    if (!a->menu_n)
        return;
    a->menu_kind = 5;
    wlwin_menu(&a->win, buf);
}

static void drive_action(struct app *a, int action, const char *dev)
{
    for (int i = 0; i < a->drives.nvols; i++) {
        const struct drive_vol *v = &a->drives.vol[i];
        if (strcmp(v->dev, dev))
            continue;
        if (action == ACT_DRIVE_OPEN && v->mount[0]) {
            drives_open(a, v->mount);
        } else if (a->job) {
            notify(a, tr("Drives"), tr("Wait until the previous one is done"), 5000);
        } else if (action == ACT_DRIVE_OPEN) {
            drive_job(a, 2, i);
        } else {
            notify(a, tr("Removing the drive"), tr("Writing the last data, do not pull it out yet"), 4000);
            drive_job(a, 3, i);
        }
        return;
    }
}

/* `--eject DIR` (the file manager's Places): removes the drive that is mounted there and says how it went. */
static int run_eject(const char *dir)
{
    static const struct wlwin_ops ops = { .paint = paint_nothing, .global = global_event };
    struct app a = { 0 };
    bool shown = wlwin_connect(&a.win, "mellagui-status", &ops, &a) == 0;
    drives_read(&a.drives);
    int v = drives_at(&a.drives, dir);
    char msg[512] = "", body[640];
    bool ok = false;
    if (v < 0) {
        snprintf(body, sizeof(body), tr("%.500s is not a removable drive"), dir);
    } else {
        const char *name = a.drives.disk[a.drives.vol[v].disk].name;
        notify(&a, tr("Removing the drive"), tr("Writing the last data, do not pull it out yet"), 4000);
        ok = drives_eject(&a.drives, a.drives.vol[v].disk, msg, sizeof(msg));
        snprintf(body, sizeof(body), "%s%s%.500s", name, ok ? tr(" can be pulled out now") : ": ", ok ? "" : msg);
    }
    notify(&a, ok ? tr("Safe to remove") : tr("Do not pull it out yet"), body, ok ? 8000 : 0);
    fprintf(stderr, "mellagui-status: %s\n", body);
    if (shown) {
        wlc_dispatch(a.win.c, 100);
        wlwin_destroy(&a.win);
    }
    return ok ? 0 : 1;
}

static void do_action(struct app *a, int idx)
{
    if (idx < 0 || idx >= a->menu_n)
        return;
    const char *ssid = a->menu_act[idx].ssid;
    char out[512];
    int rc;
    int act = a->menu_act[idx].action;
    if (ssid[0] == '-' && (act == ACT_CONNECT_KNOWN || act == ACT_CONNECT_OPEN || act == ACT_CONNECT_PASSWORD)) {
        notify(a, tr("Wi-Fi"), tr("A network name that starts with a dash is not used"), 6000);   /* (nmcli could read it as an option) */
        return;
    }
    switch (a->menu_act[idx].action) {
    case ACT_DRIVE_OPEN: case ACT_DRIVE_EJECT:
        drive_action(a, a->menu_act[idx].action, ssid);
        return;
    case ACT_BT_DEVICES:
        start_sibling(a, "mellagui-bluetooth");
        return;
    case ACT_BT_POWER: case ACT_BT_SCAN: case ACT_BT_CONNECT: case ACT_BT_DISCONNECT: case ACT_BT_PAIR:
        bt_action(a, a->menu_act[idx].action, ssid);
        return;
    case ACT_NOTES_SHOW:
        start_sibling(a, "mellagui-notes");
        return;
    case ACT_NOTES_DND:
        settings_send(a, "dnd", a->dnd ? "0" : "1");
        return;
    case ACT_NOTES_CLEAR:
        settings_send(a, "notes-clear", "1");
        return;
    case ACT_RADIO:
        rc = nmcli(out, sizeof(out), 8000, "radio", "wifi", a->net.wifi_enabled ? "off" : "on", NULL);
        if (rc != 0)
            notify(a, tr("Wi-Fi"), tr("Could not change the Wi-Fi switch"), 6000);
        break;
    case ACT_RESCAN:
        nmcli(out, sizeof(out), 10000, "dev", "wifi", "rescan", NULL);
        break;
    case ACT_DISCONNECT:
        rc = nmcli(out, sizeof(out), 10000, "dev", "disconnect", a->net.dev, NULL);
        notify(a, tr("Wi-Fi"), rc == 0 ? tr("Disconnected") : tr("Could not disconnect"), 4000);
        break;
    case ACT_CONNECT_KNOWN:
        rc = nmcli(out, sizeof(out), 30000, "connection", "up", "id", ssid, NULL);
        trim(out);
        notify(a, tr("Wi-Fi"), rc == 0 ? ssid : out[0] ? out : tr("Could not connect"), rc == 0 ? 3000 : 8000);
        break;
    case ACT_CONNECT_OPEN:
        rc = nmcli(out, sizeof(out), 30000, "dev", "wifi", "connect", ssid, NULL);
        trim(out);
        notify(a, tr("Wi-Fi"), rc == 0 ? ssid : out[0] ? out : tr("Could not connect"), rc == 0 ? 3000 : 8000);
        break;
    case ACT_CONNECT_PASSWORD: {                                /* a small window of ours asks for the password */
        pid_t pid = fork();                                     /* (twice, so that nobody has to wait for the window) */
        if (pid == 0) {
            if (fork() == 0) {
                setsid();
                execl(a->self, a->self, "--password", ssid, (char *)NULL);
                _exit(127);
            }
            _exit(0);
        }
        if (pid > 0)
            waitpid(pid, NULL, 0);
        break;
    }
    default:
        break;
    }
    refresh_net(a);
    items_update(a);
}

static void menu_event(struct wlwin *w, int index)
{
    struct app *a = w->data;
    int kind = a->menu_kind;
    a->menu_kind = 0;
    if ((kind == 2 || kind == 3 || kind == 4 || kind == 5) && index >= 0)
        do_action(a, index);
}

/* ---- the connection to the compositor ----------------------------------------------------------------------------------------------- */

static void settings_event(struct wlc *c, uint32_t id, uint32_t op, const union lm_arg *args, void *data)
{
    (void)c; (void)id;
    struct app *a = data;
    if (op != LM_MELLAGUI_SETTINGS_V1_EVT_VALUE)
        return;
    if (!strcmp(args[0].s, "notes-unread") && atoi(args[1].s) != a->unread) {
        a->unread = atoi(args[1].s);
        a->bell_dirty = true;
    } else if (!strcmp(args[0].s, "dnd") && (atoi(args[1].s) != 0) != a->dnd) {
        a->dnd = atoi(args[1].s) != 0;
        a->bell_dirty = true;
    }
}

static void global_event(struct wlwin *w, uint32_t name, const char *iface, uint32_t ver)
{
    struct app *a = w->data;
    if (!strcmp(iface, "mellagui_tray_v1"))
        a->tray = wlc_bind(w->c, w->registry, name, &lm_mellagui_tray_v1_interface, a->tray_ver = LM_MIN(ver, 5u), settings_event, a);
    else if (!strcmp(iface, "mellagui_settings_v1"))
        a->settings = wlc_bind(w->c, w->registry, name, &lm_mellagui_settings_v1_interface, 1, settings_event, a);
}

static void paint_nothing(struct wlwin *w) { (void)w; }

static int run_background(bool battery, bool network, bool bluetooth, bool drives)
{
    static const struct wlwin_ops ops = { .paint = paint_nothing, .global = global_event, .menu = menu_event };
    struct app a = { .want_battery = battery, .want_network = network, .want_bluetooth = bluetooth, .want_drives = drives };
    ssize_t k = readlink("/proc/self/exe", a.self, sizeof(a.self) - 1);
    if (k > 0)
        a.self[k] = 0;
    else
        copy(a.self, sizeof(a.self), "mellagui-status");
    int rc = 1;
    if (wlwin_connect(&a.win, "mellagui-status", &ops, &a) < 0)
        return 1;
    if (!a.tray) {
        fprintf(stderr, "mellagui-status: the compositor has no mellagui_tray_v1 (or it is not served to this program)\n");
        goto out;
    }
    refresh_battery(&a);
    refresh_net(&a);
    if (bluetooth)
        refresh_bt(&a);
    if (drives)
        refresh_drives(&a);
    items_update(&a);
    if (!a.item[ITEM_BATTERY].id && !a.item[ITEM_NETWORK].id && !a.settings) {
        rc = 0;                                                  /* nothing to show: no battery and no NetworkManager */
        goto out;
    }
    int mon = -1;
    pid_t mon_pid = -1;
    bool net_stale = false;
    if (network) {
        const char *watch[] = { nmcli_program(), "monitor", NULL };
        mon_pid = monitor_start(watch, &mon);
    }
    int dmon = -1;
    pid_t dmon_pid = -1;
    bool drives_stale = false;
    if (drives && drives_udisksctl()) {
        const char *watch[] = { drives_udisksctl(), "monitor", NULL };
        dmon_pid = monitor_start(watch, &dmon);
    }
    for (;;) {
        uint64_t now = lm_now_ms();
        if (monitor_heard(dmon_pid, &dmon))
            drives_stale = true;
        drives_job_done(&a);
        if (a.want_drives && ((drives_stale && now - a.drives_at >= 1000) || now - a.drives_at >= (dmon >= 0 ? DRIVES_WATCHED_MS : DRIVES_POLL_MS))) {
            drives_stale = false;
            refresh_drives(&a);
            items_update(&a);
        }
        if (monitor_heard(mon_pid, &mon))
            net_stale = true;
        if (now - a.bat_at >= BAT_POLL_MS) {
            refresh_battery(&a);
            items_update(&a);
        }
        if (a.want_bluetooth && now - a.bt_at >= BT_POLL_MS) {
            refresh_bt(&a);
            items_update(&a);
        }
        if (now - a.net_at >= (mon >= 0 ? NET_WATCHED_MS : NET_POLL_MS) || (net_stale && now - a.net_at >= 1000)) {
            net_stale = false;
            refresh_net(&a);
            items_update(&a);
        }
        if (wlc_dispatch(a.win.c, 500) < 0)
            break;
        if (g_icon_wanted) {
            g_icon_wanted = false;
            items_update(&a);
        }
        if (a.bell_dirty) {
            a.bell_dirty = false;
            items_update(&a);
        }
        if (a.item[ITEM_DRIVES].clicked) {
            a.item[ITEM_DRIVES].clicked = false;
            refresh_drives(&a);
            items_update(&a);
            open_drives_menu(&a);
        }
        if (a.item[ITEM_BELL].clicked) {
            a.item[ITEM_BELL].clicked = false;
            open_bell_menu(&a);
        }
        if (a.item[ITEM_BATTERY].clicked) {
            a.item[ITEM_BATTERY].clicked = false;
            refresh_battery(&a);
            items_update(&a);
            open_battery_menu(&a);
        }
        if (a.item[ITEM_BLUETOOTH].clicked) {
            a.item[ITEM_BLUETOOTH].clicked = false;
            open_bluetooth_menu(&a);
            items_update(&a);
        }
        if (a.item[ITEM_NETWORK].clicked) {
            a.item[ITEM_NETWORK].clicked = false;
            open_network_menu(&a);
            items_update(&a);
        }
        wlc_flush(a.win.c);
    }
    rc = 0;
out:
    wlwin_destroy(&a.win);
    return rc;
}

/* ---- the password window ------------------------------------------------------------------------------------------------------------ */

struct pw {
    struct wlwin win;
    uint32_t settings;
    char ssid[64];
    char text[128];
    int len;
    bool busy;
    bool done;
    char msg[160];
};

static void pw_paint(struct wlwin *w)
{
    struct pw *p = w->data;
    wlwin_fill(w, 0, 0, w->bw, w->bh, lm_theme.background);
    char title[128];
    snprintf(title, sizeof(title), tr("Password for %s"), p->ssid);
    wlwin_text(w, 14, 14, title, 1, lm_theme.text, w->bw - 28);
    wlwin_fill(w, 14, 40, w->bw - 28, LM_FONT_H + 12, lm_theme.field);
    wlwin_fill(w, 14, 40 + LM_FONT_H + 11, w->bw - 28, 1, lm_theme.accent);
    char stars[130];
    int n = 0;
    for (const char *s = p->text; *s && n < (int)sizeof(stars) - 1; s++)        /* one star per character */
        if (((unsigned char)*s & 0xc0) != 0x80)
            stars[n++] = '*';
    stars[n] = 0;
    wlwin_text_cells(w, 20, 46, stars, 1, lm_theme.text, w->bw - 40);
    if (!p->busy)
        wlwin_fill(w, 20 + n * LM_FONT_W, 46, 2, LM_FONT_H, lm_theme.accent);
    wlwin_text(w, 14, 84, p->busy ? tr("Connecting...") : p->msg[0] ? p->msg : tr("Enter connects, Esc cancels"), 1, p->busy ? lm_theme.accent : p->msg[0] ? lm_theme.error : lm_theme.text_dim, w->bw - 28);
}

static void utf8_append(char *buf, size_t max, uint32_t cp)
{
    size_t n = strlen(buf);
    char tmp[5];
    int k = 0;
    if (cp < 0x80) tmp[k++] = (char)cp;
    else if (cp < 0x800) { tmp[k++] = (char)(0xc0 | (cp >> 6)); tmp[k++] = (char)(0x80 | (cp & 0x3f)); }
    else if (cp < 0x10000) { tmp[k++] = (char)(0xe0 | (cp >> 12)); tmp[k++] = (char)(0x80 | ((cp >> 6) & 0x3f)); tmp[k++] = (char)(0x80 | (cp & 0x3f)); }
    else { tmp[k++] = (char)(0xf0 | (cp >> 18)); tmp[k++] = (char)(0x80 | ((cp >> 12) & 0x3f)); tmp[k++] = (char)(0x80 | ((cp >> 6) & 0x3f)); tmp[k++] = (char)(0x80 | (cp & 0x3f)); }
    if (n + (size_t)k < max) {
        memcpy(buf + n, tmp, (size_t)k);
        buf[n + (size_t)k] = 0;
    }
}

static void pw_connect(struct pw *p)
{
    p->busy = true;
    p->win.redraw = true;
    while (wlwin_step(&p->win, 0)) {                            /* show "Connecting..." before the call blocks */
        if (!p->win.redraw)
            break;
    }
    char msg[256];
    bool ok = connect_with_password(p->ssid, p->text, msg, sizeof(msg));
    memset(p->text, 0, sizeof(p->text));
    p->len = 0;
    if (p->settings) {
        char m[800];
        snprintf(m, sizeof(m), "Wi-Fi\t%s\t%d", ok ? p->ssid : (msg[0] ? msg : tr("Could not connect")), ok ? 3000 : 8000);
        WLC_SEND(p->win.c, p->settings, LM_MELLAGUI_SETTINGS_V1_REQ_SET, { .s = "notify" }, { .s = m });
        wlc_roundtrip(p->win.c);
    }
    if (ok) {
        p->done = true;
        p->win.running = false;
        return;
    }
    p->busy = false;
    copy(p->msg, sizeof(p->msg), msg[0] ? msg : tr("Could not connect"));
    p->win.redraw = true;
}

static void pw_keyboard(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct pw *p = w->data;
    if (op != LM_WL_KEYBOARD_EVT_KEY || args[3].u == 0 || p->busy)
        return;
    uint32_t ks = lm_keymap_keysym(args[2].u, w->mods);
    p->msg[0] = 0;
    if (ks == LM_KS_Escape) {
        w->running = false;
    } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
        if (p->text[0])
            pw_connect(p);
    } else if (ks == LM_KS_BackSpace) {
        size_t n = strlen(p->text);
        while (n > 0 && ((unsigned char)p->text[n - 1] & 0xc0) == 0x80)
            n--;
        if (n > 0)
            p->text[n - 1] = 0;
    } else if ((ks >= 0x20 && ks <= 0x7e) || (ks >= 0xa0 && ks <= 0xff)) {
        utf8_append(p->text, sizeof(p->text), ks);
    } else if ((ks & 0xff000000u) == 0x01000000u) {
        utf8_append(p->text, sizeof(p->text), ks & 0x00ffffffu);
    }
    w->redraw = true;
}

static void pw_global(struct wlwin *w, uint32_t name, const char *iface, uint32_t ver)
{
    (void)ver;
    struct pw *p = w->data;
    if (!strcmp(iface, "mellagui_settings_v1"))
        p->settings = wlc_bind(w->c, w->registry, name, &lm_mellagui_settings_v1_interface, 1, settings_event, p);
}

static int run_password(const char *ssid)
{
    static const struct wlwin_ops ops = { .paint = pw_paint, .global = pw_global, .keyboard = pw_keyboard };
    static struct pw p;
    copy(p.ssid, sizeof(p.ssid), ssid);
    int rc = 1;
    if (wlwin_connect(&p.win, "mellagui-status", &ops, &p) < 0)
        return 1;
    if (wlwin_open(&p.win, N_("Wi-Fi password"), "mellagui.wifi", 380, 120, 380, 120) < 0)
        goto out;
    while (wlwin_step(&p.win, -1))
        ;
    rc = 0;
out:
    wlwin_destroy(&p.win);
    return rc;
}

/* ---- text output and the self test -------------------------------------------------------------------------------------------------- */

static int run_list(void)
{
    struct battery b[MAX_BAT];
    int n = read_batteries(power_root(), b, MAX_BAT);
    for (int i = 0; i < n; i++)
        printf("battery %s %s system=%d percent=%d minutes=%d status=%s\n", b[i].name, b[i].model[0] ? b[i].model : "-", b[i].system, b[i].percent, b[i].minutes, b[i].status);
    struct netinfo ni;
    read_net(&ni);
    printf("network nm=%d wifi=%d radio=%d kind=%s dev=%s ssid=%s signal=%d ip=%s\n", ni.have_nm, ni.wifi_present, ni.wifi_enabled,
           ni.kind == NET_WIFI ? "wifi" : ni.kind == NET_ETHERNET ? "ethernet" : "none", ni.dev[0] ? ni.dev : "-", ni.ssid[0] ? ni.ssid : "-", ni.signal, ni.ip[0] ? ni.ip : "-");
    struct btinfo bi;
    read_bt(&bi);
    printf("bluetooth have=%d powered=%d connected=%d\n", bi.have, bi.powered, bi.nconn);
    for (int i = 0; i < bi.n; i++)
        printf("bt %s %s paired=%d connected=%d battery=%d\n", bi.dev[i].mac, bi.dev[i].name, bi.dev[i].paired, bi.dev[i].connected, bi.dev[i].battery);
    if (ni.wifi_enabled) {
        struct wifi w[MAX_NETS];
        int m = wifi_list(NULL, w, MAX_NETS);
        for (int i = 0; i < m; i++)
            printf("wifi %s signal=%d secured=%d active=%d known=%d\n", w[i].ssid, w[i].signal, w[i].secured, w[i].active, w[i].known);
    }
    return 0;
}

static int selftest(void)
{
    int bad = 0;
#define CHECK(cond, ...) do { if (!(cond)) { fprintf(stderr, "mellagui-status selftest: " __VA_ARGS__); fputc('\n', stderr); bad++; } } while (0)
    char f[4][96];
    int n = terse_split("*:Home\\:Net:82:WPA2", f, 4);
    CHECK(n == 4 && !strcmp(f[0], "*") && !strcmp(f[1], "Home:Net") && !strcmp(f[2], "82") && !strcmp(f[3], "WPA2"), "terse_split %d '%s'", n, f[1]);
    n = terse_split("a\\\\b:", f, 4);
    CHECK(n == 2 && !strcmp(f[0], "a\\b") && !f[1][0], "terse_split backslash");
    char root[] = "/tmp/mellagui-status-test-XXXXXX";
    if (!mkdtemp(root)) {
        fprintf(stderr, "mellagui-status selftest: no temp dir\n");
        return 1;
    }
    char cmd[512];
    snprintf(cmd, sizeof(cmd), "mkdir -p %s/BAT0 %s/hidpp_battery_1 %s/AC && cd %s && printf Battery > BAT0/type && printf Discharging > BAT0/status && "
             "printf 40000000 > BAT0/energy_now && printf 50000000 > BAT0/energy_full && printf 10000000 > BAT0/power_now && "
             "printf Battery > hidpp_battery_1/type && printf Device > hidpp_battery_1/scope && printf Normal > hidpp_battery_1/capacity_level && "
             "printf Discharging > hidpp_battery_1/status && printf Mains > AC/type", root, root, root, root);
    if (system(cmd) != 0) {
        fprintf(stderr, "mellagui-status selftest: cannot make the test tree\n");
        return 1;
    }
    struct battery b[MAX_BAT];
    n = read_batteries(root, b, MAX_BAT);
    CHECK(n == 2, "found %d batteries", n);
    CHECK(n == 2 && b[0].system && !strcmp(b[0].name, "BAT0") && b[0].percent == 80 && b[0].minutes == 240, "BAT0 %d%% %d min", b[0].percent, b[0].minutes);
    CHECK(n == 2 && !b[1].system && b[1].percent == 50, "mouse %d%%", b[1].percent);
    snprintf(cmd, sizeof(cmd), "rm -rf %s", root);
    if (system(cmd) != 0) {}
    uint32_t px[22 * 22];
    draw_battery(px, 22, 80, true);
    int lit = 0;
    for (int i = 0; i < 22 * 22; i++)
        lit += (px[i] >> 24) > 128;
    CHECK(lit > 60, "battery icon is empty (%d)", lit);
    draw_wifi(px, 22, 60, false, true);
    lit = 0;
    for (int i = 0; i < 22 * 22; i++)
        lit += (px[i] >> 24) > 128;
    CHECK(lit > 30, "wifi icon is empty (%d)", lit);
    struct btdev bd[4];
    n = parse_bt_devices("Device AA:BB:CC:DD:EE:01 My Headset\nDevice nonsense x\n\tDevice 11:22:33:44:55:66 Tab\n", bd, 4);
    CHECK(n == 2 && !strcmp(bd[0].mac, "AA:BB:CC:DD:EE:01") && !strcmp(bd[0].name, "My Headset") && !strcmp(bd[1].name, "Tab"), "parse_bt_devices %d", n);
    CHECK(bt_battery("\tConnected: yes\n\tBattery Percentage: 0x56 (86)\n\tRSSI: x\n") == 86 && bt_battery("\tConnected: yes\n") == -1 &&
          bt_battery("Battery Percentage: 0x64 (100)") == 100, "bt_battery");
    char fv[32];
    CHECK(bt_field("Device X\n\tName: a b\n\tConnected: yes\n", "Connected", fv, sizeof(fv)) && !strcmp(fv, "yes") && bt_yes("\tPowered: yes\n", "Powered") &&
          !bt_yes("\tPowered: no\n", "Powered") && !bt_field("\tName: x\n", "Alias", fv, sizeof(fv)), "bt_field");
    CHECK(bt_explain("Failed to connect: org.bluez.Error.Failed br-connection-profile-unavailable") && !bt_explain("Connection successful") &&
          bt_explain("Failed to pair: org.bluez.Error.AuthenticationFailed") && bt_explain("org.bluez.Error.Failed page-timeout"), "bt_explain");
    draw_bluetooth(px, 22, true, true);
    lit = 0;
    for (int i = 0; i < 22 * 22; i++)
        lit += (px[i] >> 24) > 128;
    CHECK(lit > 20, "bluetooth icon is empty (%d)", lit);
    char t[32];
    fmt_minutes(t, sizeof(t), 135);
    CHECK(!strcmp(t, "2 h 15 min"), "fmt_minutes '%s'", t);
#undef CHECK
    if (!bad)
        printf("mellagui-status selftest ok\n");
    return bad ? 1 : 0;
}

int main(int argc, char **argv)
{
    signal(SIGCHLD, SIG_DFL);           /* (inherited as ignored, waitpid would tell nothing about a mount) */
    wlwin_hidpi();                      /* the password window draws through the wlwin_* calls only */
    lm_theme_load_env();
    bool battery = true, network = true, bluetooth = true, drives = true;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--selftest"))
            return selftest();
        if (!strcmp(argv[i], "--list"))
            return run_list();
        if (!strcmp(argv[i], "--password") && i + 1 < argc)
            return run_password(argv[i + 1]);
        if (!strcmp(argv[i], "--eject") && i + 1 < argc)
            return run_eject(argv[i + 1]);
        if (!strcmp(argv[i], "--no-drives"))
            drives = false;
        else if (!strcmp(argv[i], "--no-battery"))
            battery = false;
        else if (!strcmp(argv[i], "--no-network"))
            network = false;
        else if (!strcmp(argv[i], "--no-bluetooth"))
            bluetooth = false;
        else {
            fprintf(stderr, "usage: mellagui-status [--no-battery] [--no-network] [--no-bluetooth] [--no-drives] | --eject DIR | --password SSID | --list | --selftest\n");
            return 2;
        }
    }
    return run_background(battery, network, bluetooth, drives);
}
