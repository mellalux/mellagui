/*
 * mellagui-settings: the settings panel (wl_shm + xdg-shell + the private mellagui_settings_v1, bitmap font).
 *
 *   Keyboard   layouts (enable, order, active), sticky keys, key repeat delay / rate, a field to try the keyboard
 *   Pointer    pointer speed, natural scrolling
 *   Desktop    clipboard gadget, sound feedback
 *   Security   screen lock: password or PIN, lock after idle minutes, monitor standby while locked, lock at start,
 *              "Lock now" (src/lock.h)
 *
 * Mouse: click checkboxes / radio buttons / buttons, drag the sliders. Keyboard: Tab / Shift+Tab move the focus,
 * Enter or Space activates, Left/Right change a slider, Esc closes. Every change is sent to the compositor at once,
 * which applies it, saves it (see src/settings.h) and answers with the effective values - the window only ever
 * shows what the compositor reports.
 *
 *   mellagui-settings                  the panel
 *   mellagui-settings --get [KEY]      print KEY=VALUE for every setting (or just one)
 *   mellagui-settings --set K=V ...    change settings; prints the resulting values, exit status 1 if one was refused
 *   mellagui-settings --selftest       checks the list / slider helpers without a display
 */
#include <fcntl.h>
#include <pwd.h>
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <strings.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "aiconf.h"
#include "theme.h"
#include "flag.h"
#include "font.h"
#include "keymap.h"
#include "lock.h"
#include "metrics.h"
#include "printers.h"
#include "settingshelp.h"
#include "uikit.h"
#include "util.h"
#include "wlcard.h"
#include "wlclip.h"
#include "wlpicker.h"
#include "wlsbar.h"
#include "wltext.h"
#include "wlwin.h"
#include "../src/lang.h"

/* ---- layout list helpers (pure) ---------------------------------------------------------------------------- */

struct idlist {
    char id[LM_KBD_MAX_LAYOUTS][8];
    int n;
};

static void idlist_parse(struct idlist *l, const char *s)
{
    l->n = 0;
    while (*s && l->n < LM_KBD_MAX_LAYOUTS) {
        size_t len = strcspn(s, ",");
        if (len > 0 && len < sizeof(l->id[0])) {
            memcpy(l->id[l->n], s, len);
            l->id[l->n][len] = 0;
            l->n++;
        }
        s += len + (s[len] ? 1 : 0);
    }
}

static void idlist_format(const struct idlist *l, char *out, size_t n)
{
    out[0] = 0;
    for (int i = 0; i < l->n; i++) {
        size_t len = strlen(out);
        snprintf(out + len, n - len, "%s%s", i ? "," : "", l->id[i]);
    }
}

static int idlist_find(const struct idlist *l, const char *id)
{
    for (int i = 0; i < l->n; i++)
        if (!strcmp(l->id[i], id))
            return i;
    return -1;
}

/* Enabling appends; disabling refuses to remove the last one. Returns false when nothing changed. */
static bool idlist_toggle(struct idlist *l, const char *id)
{
    int i = idlist_find(l, id);
    if (i < 0) {
        if (l->n >= LM_KBD_MAX_LAYOUTS)
            return false;
        snprintf(l->id[l->n++], sizeof(l->id[0]), "%s", id);
        return true;
    }
    if (l->n <= 1)
        return false;
    memmove(l->id[i], l->id[i + 1], sizeof(l->id[0]) * (size_t)(l->n - i - 1));
    l->n--;
    return true;
}

static bool idlist_move_up(struct idlist *l, const char *id)
{
    int i = idlist_find(l, id);
    if (i <= 0)
        return false;
    char tmp[sizeof(l->id[0])];
    memcpy(tmp, l->id[i - 1], sizeof(tmp));
    memcpy(l->id[i - 1], l->id[i], sizeof(tmp));
    memcpy(l->id[i], tmp, sizeof(tmp));
    return true;
}

/* Slider position -> value (snapped to `step`, clamped). */
static int slider_value(int lo, int hi, int step, double frac)
{
    if (frac < 0) frac = 0;
    if (frac > 1) frac = 1;
    double raw = lo + frac * (hi - lo);
    int v = lo + (int)((raw - lo) / step + 0.5) * step;
    return LM_MAX(lo, LM_MIN(hi, v));
}

/* Entry of a "name|description;name|description" list; false at the end. */
static bool next_entry(const char **p, char *name, size_t nn, char *desc, size_t dn)
{
    if (!**p)
        return false;
    const char *end = strchr(*p, ';');
    size_t len = end ? (size_t)(end - *p) : strlen(*p);
    const char *bar = memchr(*p, '|', len);
    size_t nlen = bar ? (size_t)(bar - *p) : len;
    snprintf(name, nn, "%.*s", (int)nlen, *p);
    snprintf(desc, dn, "%.*s", bar ? (int)(len - nlen - 1) : 0, bar ? bar + 1 : "");
    *p = end ? end + 1 : *p + len;
    return true;
}

struct entry { char name[64], desc[96]; };

/*
 * The entries of a device list that fit `cap` rows, in list order. The first entry (the default) and the HDMI/DisplayPort
 * outputs are shown before the others, so that a long list of cards never hides the one the user is looking for.
 */
static int pick_entries(const char *list, int cap, struct entry *out)
{
    struct entry all[24];
    int n = 0;
    const char *p = list;
    while (n < 24 && next_entry(&p, all[n].name, sizeof(all[n].name), all[n].desc, sizeof(all[n].desc)))
        n++;
    bool show[24] = { false };
    int used = 0;
    for (int pass = 0; pass < 3; pass++)
        for (int i = 0; i < n && used < cap; i++) {
            bool hdmi = strstr(all[i].desc, "HDMI") || strstr(all[i].desc, "DisplayPort");
            if (!show[i] && (pass == 0 ? i == 0 : pass == 1 ? hdmi : true)) {
                show[i] = true;
                used++;
            }
        }
    int m = 0;
    for (int i = 0; i < n; i++)
        if (show[i])
            out[m++] = all[i];
    return m;
}

/* "1920x1080@60" + "preferred" -> "1920 x 1080   60 Hz   (preferred)" */
static void mode_label(const char *mode, const char *note, char *out, size_t n)
{
    int w = 0, h = 0, hz = 0;
    sscanf(mode, "%dx%d@%d", &w, &h, &hz);
    snprintf(out, n, "%d x %d   %d Hz%s%s%s", w, h, hz, *note ? "   (" : "", note, *note ? ")" : "");
}

/* What the compositor's `lock-status` means to the user. */
static const char *lock_status_text(const char *st, char *buf, size_t n)
{
    if (!strcmp(st, "ok"))
        return tr("Saved.");
    if (!strcmp(st, "wrong"))
        return tr("The current password / PIN is wrong.");
    if (!strncmp(st, "wait:", 5)) {
        snprintf(buf, n, tr("Too many wrong tries. Wait %s s."), st + 5);
        return buf;
    }
    if (!strcmp(st, "noface"))
        return tr("Teach your face first.");
    if (!strcmp(st, "notracker"))
        return tr("The eye tracker is not connected.");
    if (!strcmp(st, "weak"))
        return tr("Password: 8 or more characters. PIN: 4 to 12 digits.");
    if (!strcmp(st, "invalid"))
        return tr("That combination is not possible.");
    if (!strcmp(st, "error"))
        return tr("Could not save the lock (see the log).");
    return "";
}

/* The `lock-set` value: "current<TAB>kind<TAB>new<TAB>minutes<TAB>start<TAB>blank<TAB>vt". kind is keep when no new secret is typed. */
static void lock_set_value(char *out, size_t n, const char *cur, const char *kind, const char *fresh, int minutes, bool start,
                           int blank, bool vt)
{
    snprintf(out, n, "%s\t%s\t%s\t%d\t%d\t%d\t%d", cur, kind, fresh, minutes, start ? 1 : 0, blank, vt ? 1 : 0);
}

/* Appends one typed character / removes the last one in a UTF-8 buffer of `cap` bytes. */
static void edit_text(char *buf, size_t cap, uint32_t ks, bool plain)
{
    size_t len = strlen(buf);
    char txt[8];
    if (ks == LM_KS_BackSpace) {
        while (len > 0 && (buf[len - 1] & 0xc0) == 0x80)
            len--;
        if (len > 0)
            len--;
        buf[len] = 0;
    } else if (plain && lm_keysym_to_utf8(ks, txt) > 0 && len + strlen(txt) < cap) {
        memcpy(buf + len, txt, strlen(txt) + 1);
    }
}

static int utf8_count(const char *s)
{
    int n = 0;
    for (; *s; s++)
        if (((unsigned char)*s & 0xc0) != 0x80)
            n++;
    return n;
}

static int selftest_fail;

#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "selftest: %s:%d: %s\n", __FILE__, __LINE__, #cond); selftest_fail++; } } while (0)

static void printers_selftest(void)
{
    struct pr_printer p[PR_MAX];
    const char *lp = "printer Office is idle.  enabled since Tue 01 Dec 2026\nprinter Lab now printing Lab-7.  enabled since Tue 01 Dec 2026\n"
                     "printer Old disabled since Tue 01 Dec 2026 -\n\tPaused\n";
    const char *lv = "device for Office: ipp://10.0.0.5/ipp/print\ndevice for Lab: usb://HP/LaserJet\ndevice for Old: socket://10.0.0.9\n";
    const char *lo = "Lab-7  mella  1024  Tue 01 Dec 2026\nLab-8  mella  2048  Tue 01 Dec 2026\nOffice-1 x 1 d\n";
    int n = pr_parse(lp, lv, "system default destination: Lab\n", lo, p, PR_MAX);
    CHECK(n == 3 && !strcmp(p[0].name, "Office") && p[0].enabled && !strcmp(p[0].state, "idle"));
    CHECK(!strcmp(p[1].state, "printing") && p[1].is_default && p[1].jobs == 2 && !p[0].is_default && p[0].jobs == 1);
    CHECK(!p[2].enabled && !strcmp(p[2].state, "paused") && !strcmp(p[2].uri, "socket://10.0.0.9"));
    CHECK(pr_parse("lpstat: No destinations added.\n", NULL, "no system default destination\n", NULL, p, PR_MAX) == 0);
    struct pr_found f[8];
    n = pr_parse_found("network socket\nnetwork dnssd://HP%20Laser%20400._ipp._tcp.local/?uuid=1\ndirect usb://Brother/HL?serial=1\n"
                       "network dnssd://HP%20Laser%20400._ipp._tcp.local/?uuid=1\nserial serial:/dev/ttyS0\n", f, 8);
    CHECK(n == 2 && !strcmp(f[0].label, "HP Laser 400") && !strncmp(f[1].uri, "usb://", 6));
    char uri[100];
    CHECK(pr_addr_uri(" 192.168.50.212 ", uri, sizeof(uri)) && !strcmp(uri, "ipp://192.168.50.212/ipp/print"));
    CHECK(pr_addr_uri("ipps://p.local/ipp/print", uri, sizeof(uri)) && !strcmp(uri, "ipps://p.local/ipp/print"));
    CHECK(!pr_addr_uri("", uri, sizeof(uri)) && !pr_addr_uri("a b", uri, sizeof(uri)) && !pr_addr_uri("file:///etc/passwd", uri, sizeof(uri)) &&
          !pr_addr_uri("x;rm", uri, sizeof(uri)) && !pr_addr_uri("ipp://", uri, sizeof(uri)));
    CHECK(!strcmp(p[0].msg, "") || p[0].msg[0]);
    {
        struct pr_printer q[2];
        int qn = pr_parse("printer A now printing A-1.  enabled since x\n\tConnected to printer.\n\tother\nprinter B is idle.  enabled since y\n", NULL, NULL, NULL, q, 2);
        pr_parse_alerts("printer A now printing A-1.  enabled since x\n\tAlerts: other-error,cups-pki-expired\nprinter B is idle.\n\tAlerts: none\n", q, qn);
        char t[200];
        pr_alerts_text(q[0].alerts, t, sizeof(t));
        CHECK(qn == 2 && !strcmp(q[0].msg, "Connected to printer.") && !q[1].msg[0] && !q[1].alerts[0]);
        CHECK(strstr(t, "reports an error") && strstr(t, "certificate has expired"));
    }
    struct pr_driver dr[3];
    int tot = 0;
    const char *dl = "everywhere IPP Everywhere\ndrv:///sample.drv/generic.ppd Generic PostScript Printer\nlsb/usr/cnijfilter2/canon-ts3100.ppd Canon TS3100 series\n";
    CHECK(pr_parse_drivers(dl, "canon ts3100", dr, 3, &tot) == 1 && tot == 1 && !strncmp(dr[0].model, "lsb/", 4) && !strcmp(dr[0].text, "Canon TS3100 series"));
    CHECK(pr_parse_drivers(dl, "", dr, 2, &tot) == 2 && tot == 3 && pr_parse_drivers(dl, "epson", dr, 3, &tot) == 0 && tot == 0);
    struct pr_job j[4];
    CHECK(pr_parse_jobs(lo, "Lab", j, 4) == 2 && !strcmp(j[0].id, "Lab-7") && !strcmp(j[1].user, "mella") && !strcmp(j[0].size, "1024"));
    CHECK(pr_parse_jobs(lo, NULL, j, 4) == 3 && pr_parse_jobs(lo, "La", j, 4) == 0);
    char nm[PR_NAME_MAX];
    pr_name_from(f[0].label, nm, sizeof(nm));
    CHECK(!strcmp(nm, "HP_Laser_400") && pr_name_ok(nm) && !pr_name_ok("a b") && !pr_name_ok("") && !pr_name_ok("x;y"));
    char out[64];
    const char *echo[] = { "echo", "hi", NULL };
    CHECK(pr_run(echo, out, sizeof(out), 5) == 0 && !strcmp(out, "hi\n"));
    const char *fl[] = { "false", NULL };
    CHECK(pr_run(fl, out, sizeof(out), 5) == 1);
    signal(SIGCHLD, SIG_IGN);                           /* as the panel runs: the status must still come */
    CHECK(pr_run(fl, out, sizeof(out), 5) == 1 && pr_run(echo, out, sizeof(out), 5) == 0);
    signal(SIGCHLD, SIG_DFL);
}

static int selftest(void)
{
    printers_selftest();
    struct idlist l;
    char buf[64];
    idlist_parse(&l, "us,ee");
    CHECK(l.n == 2 && !strcmp(l.id[1], "ee"));
    CHECK(idlist_toggle(&l, "de"));
    idlist_format(&l, buf, sizeof(buf));
    CHECK(!strcmp(buf, "us,ee,de"));
    CHECK(idlist_move_up(&l, "de"));
    idlist_format(&l, buf, sizeof(buf));
    CHECK(!strcmp(buf, "us,de,ee"));
    CHECK(!idlist_move_up(&l, "us"));               /* already first */
    CHECK(!idlist_move_up(&l, "fi"));               /* not enabled */
    CHECK(idlist_toggle(&l, "us"));                 /* disable */
    idlist_format(&l, buf, sizeof(buf));
    CHECK(!strcmp(buf, "de,ee"));
    CHECK(idlist_toggle(&l, "ee"));
    CHECK(!idlist_toggle(&l, "de"));                /* the last one stays */
    idlist_parse(&l, "us,ee,de,fi");
    CHECK(l.n == 4 && !idlist_toggle(&l, "xx"));    /* full */
    idlist_parse(&l, "");
    CHECK(l.n == 0);
    CHECK(slider_value(100, 1000, 50, 0.0) == 100);
    CHECK(slider_value(100, 1000, 50, 1.0) == 1000);
    CHECK(slider_value(100, 1000, 50, 0.5) == 550);
    CHECK(slider_value(100, 1000, 50, -3) == 100);
    CHECK(slider_value(100, 1000, 50, 7) == 1000);
    CHECK(slider_value(1, 60, 1, 0.5) == 31);
    {
        const char *p = "default|System default;plughw:CARD=PCH,DEV=3|HDA Intel PCH - HDMI 0 (HDMI);x|";
        char name[64], desc[96];
        CHECK(next_entry(&p, name, sizeof(name), desc, sizeof(desc)) && !strcmp(name, "default") && !strcmp(desc, "System default"));
        CHECK(next_entry(&p, name, sizeof(name), desc, sizeof(desc)) && !strcmp(name, "plughw:CARD=PCH,DEV=3") && strstr(desc, "HDMI"));
        CHECK(next_entry(&p, name, sizeof(name), desc, sizeof(desc)) && !strcmp(name, "x") && !*desc);
        CHECK(!next_entry(&p, name, sizeof(name), desc, sizeof(desc)));
        const char *e = "";
        CHECK(!next_entry(&e, name, sizeof(name), desc, sizeof(desc)));
    }
    {
        struct entry e[8];
        const char *many = "default|System default;a|USB Audio;b|PCH - HDMI 0 (HDMI);c|PCH - Analog;d|PCH - HDMI 1 (HDMI);e|Other";
        int n = pick_entries(many, 4, e);
        CHECK(n == 4 && !strcmp(e[0].name, "default") && !strcmp(e[1].name, "a") && !strcmp(e[2].name, "b") && !strcmp(e[3].name, "d"));      /* list order, HDMI kept */
        n = pick_entries(many, 3, e);
        CHECK(n == 3 && !strcmp(e[0].name, "default") && !strcmp(e[1].name, "b") && !strcmp(e[2].name, "d"));       /* HDMI before the rest */
        CHECK(pick_entries("", 4, e) == 0);
    }
    {
        char label[96];
        mode_label("1920x1080@60", "preferred", label, sizeof(label));
        CHECK(!strcmp(label, "1920 x 1080   60 Hz   (preferred)"));
        mode_label("2048x858@60", "", label, sizeof(label));
        CHECK(!strcmp(label, "2048 x 858   60 Hz"));
    }
    {
        char b[64], v[256], t[16] = "";
        CHECK(!strcmp(lock_status_text("ok", b, sizeof(b)), "Saved."));
        CHECK(strstr(lock_status_text("wait:25", b, sizeof(b)), "25 s"));
        CHECK(*lock_status_text("", b, sizeof(b)) == 0 && *lock_status_text("weird", b, sizeof(b)) == 0);
        lock_set_value(v, sizeof(v), "old", "password", "new pass", 10, true, 3, true);
        CHECK(!strcmp(v, "old\tpassword\tnew pass\t10\t1\t3\t1"));
        lock_set_value(v, sizeof(v), "", "keep", "", 0, false, 0, false);
        CHECK(!strcmp(v, "\tkeep\t\t0\t0\t0\t0"));
        edit_text(t, sizeof(t), 'a', true);
        edit_text(t, sizeof(t), 0xf5, true);                 /* o with tilde: two bytes */
        CHECK(utf8_count(t) == 2 && strlen(t) == 3);
        edit_text(t, sizeof(t), LM_KS_BackSpace, true);
        CHECK(!strcmp(t, "a"));
        edit_text(t, sizeof(t), 'b', false);                 /* not plain (Ctrl held): ignored */
        CHECK(!strcmp(t, "a"));
        for (int i = 0; i < 40; i++)
            edit_text(t, sizeof(t), 'x', true);
        CHECK(strlen(t) == sizeof(t) - 1);
    }
    if (selftest_fail)
        return 1;
    puts("mellagui-settings selftest ok");
    return 0;
}

/* ---- state -------------------------------------------------------------------------------------------------- */

#define COL_BG      (lm_theme.background)
#define COL_SIDE    (lm_theme.field)
#define COL_FIELD   (lm_theme.field)
#define COL_KEY     (lm_theme.button)
#define COL_HOVER   (lm_theme.button_hover)
#define COL_DOWN    (lm_theme.button_down)
#define COL_ACCENT  (lm_theme.accent)
#define COL_TEXT    (lm_theme.text)
#define COL_DIM     (lm_theme.text_dim)
#define DEFAULT_W 620
#define DEFAULT_H 470                                   /* (the tab list scrolls when it does not fit) */
#define SIDE_W 140
#define MAX_WIDGETS 180
#define MAX_KV 300
#define VALUE_MAX 3300          /* longest value (the lists of resolutions / sound outputs) */

enum page { PAGE_INPUT, PAGE_ACCESS, PAGE_DESKTOP, PAGE_DISPLAY, PAGE_SOUND, PAGE_SECURITY, PAGE_SAVER, PAGE_CONFIG, PAGE_KEYS, PAGE_COLOURS, PAGE_DOCK, PAGE_CLOCK, PAGE_NIGHT, PAGE_AI, PAGE_PRINTERS, PAGE_USER, PAGE_WS, PAGE_LANG, N_PAGES };
static const char *const PAGE_NAMES[N_PAGES] = { N_("Input"), N_("Accessibility"), N_("Desktop"), N_("Display"), N_("Sound"), N_("Security"), N_("Screensaver"), N_("Config"), N_("Keys"), N_("Themes"), N_("Dock"), N_("Clock"), N_("Night"), N_("Assistant"), N_("Printers"), N_("User"), N_("Workspaces"), N_("Language") };

#define NOTE_SIZE 0.8                                     /* fine print is 80 % of the normal size ... */
#define NOTE_LINE_H 14                                  /* ... on lines 14 px apart */

/* Fine print is smaller only in a proportional font; the bitmap font has one size (wlwin_text_small): then it is as large as other text and wraps to that. */
static double note_size(void)
{
    return lm_font_proportional() ? NOTE_SIZE : 1.0;
}

static int note_line_h(void)
{
    return lm_font_proportional() ? NOTE_LINE_H : LM_FONT_H;
}

/* The length of the next line of `p` wrapped to `w` px (it ends at a blank when the text goes on). */
static int note_cut(const char *p, int w)
{
    int n = lm_font_fit(p, (int)((double)w / note_size())), cut = n;
    if (n > 0 && p[n]) {
        int k = n;
        while (k > 0 && p[k] != ' ')
            k--;
        if (k > 0)
            cut = k;
    }
    return cut;
}

static int note_lines(const char *p, int w)
{
    int lines = 0;
    while (*p) {
        int cut = note_cut(p, w);
        if (cut <= 0)
            break;
        p += cut;
        while (*p == ' ')
            p++;
        lines++;
    }
    return lines;
}

enum wkind { W_LABEL, W_HEADING, W_TAB, W_CHECK, W_RADIO, W_BUTTON, W_SLIDER, W_TEXT, W_PASS, W_FIELD, W_INPUT, W_SWATCH, W_HELP, W_NOTE };

struct rect { int x, y, w, h; };

struct widget {
    enum wkind kind;
    struct rect r;
    char text[64];
    char key[24];               /* setting key, or "layout-enable" / "layout-up" / "page" */
    char arg[64];               /* layout id / page number / mode / device name */
    bool on;                    /* check / radio state, selected tab */
    int lo, hi, step, val;      /* slider */
    const char *unit;           /* slider value suffix */
    const char *note;           /* W_NOTE: the whole text (a string that lives on: the widget's own `text` holds 63 bytes) */
    int label_w;                /* slider: width of the label (0 = 150) */
};

struct kv { char k[24], v[VALUE_MAX]; };

struct app {
    struct wlwin win;
    uint32_t settings;
    double px, py;
    bool has_pointer;
    struct kv kvs[MAX_KV];
    int nkv;
    enum page page;
    struct widget wd[MAX_WIDGETS];
    int nw;
    int hover, press, drag, focus;      /* widget indexes, -1 none */
    char test[64];                      /* text typed into the "try it" field */
    uint32_t dbl_last_ms;               /* Pointer page, the double click test: when the box was last pressed (0: not before) */
    int dbl_state;                      /* 0 not tried yet, 1 a single click, 2 a double click */
    char wall[220];                     /* the wallpaper file field while it is being edited */
    char field_key[24];                 /* the setting `wall` is being edited for (any W_FIELD) */
    int wall_ws;                        /* whose picture the wallpaper part edits: 0 = the default, 1..4 = a workspace's own */
    bool wall_edited;                   /* (else the field shows the compositor's value) */
    struct wlclip clip;                 /* the clipboard of the text fields (Ctrl+V / C / X, the right-click menu) */
    int menu_widget;                    /* the field whose right-click menu is showing, -1 none */
    int sel_widget;                     /* the field in which the left button is down (a selection is being dragged), -1 none */
    /* Menu page: the two fields below the entry list ([0] name, [1] command) and the entry they edit (-1 = a new one) */
    char input[10][1024];                /* [2] = the action of the Keys page, [3] = the colour (#rrggbb) of the Colours page,
                                         * [4] [5] [6] = name, icon and command of a Dock button */
    /* Keys page: the shortcut being edited (kcombo from "Record", input[2] its action), the row it came from, and the capture state */
    char kcombo[64];
    char ksel[64];
    bool recording;
    char keys_err[80];
    /* Colours page: which colour of the palette is being edited and its value (0..255 each) */
    int cpage, csel, tpage;
    char cname[32];
    int cr, cg, cb;
    char col_err[80];
    /* Dock page: the part shown (0 buttons, 1 look), the first button listed, the button the form edits (-1 = a new one), a slider that is
     * being dragged (sent when it is let go) */
    int dsub, dpage, dock_sel;
    char dock_err[80];
    char dpend[16];
    int dpend_val;
    /* Sizes page: the page shown and the value of a slider that is being dragged (sent when it is let go) */
    int mpage, mpend, mpend_val;
    /* Security page: a form that is sent in one piece by "Apply" (the compositor needs the current secret for any change) */
    char pw[4][LM_LOCK_MAX_SECRET + 1]; /* current / new / repeat; [3] = the Assistant page's API key (a different form, sent by its own button) */
    /* Printers page: what CUPS says (asked when the page opens and after every action), the row chosen, the devices found */
    struct pr_printer pr[PR_MAX];
    int npr, prsel;
    bool pr_addr_view;                  /* typing the address of a printer */
    bool pr_drv_view;                   /* choosing a driver (for a found device, or for a printer that is there) */
    bool pr_drv_new;                    /* ... for a new printer (else a change of the chosen one's driver) */
    char pr_drv_name[PR_NAME_MAX], pr_drv_uri[200];
    char *pr_drv_text;                  /* the whole of `lpinfo -m`, asked once (malloc) */
    struct pr_driver pd[6];
    int npd, pd_total;
    bool pr_jobs_view;                  /* the jobs of the chosen printer instead of the list */
    struct pr_job pj[12];
    int npj;
    struct pr_found pf[8];
    int npf;
    bool pr_cups;                       /* lpstat is there */
    char pr_msg[200];
    char ai_msg[96];                    /* the Assistant page: what the last Save key / Remove key did */
    int side_top;                       /* the list of tabs at the left: how many pixels it is scrolled (it has a scroll bar when it does not fit) */
    bool side_drag;                     /* ... the thumb of that bar is held */
    int side_grab;
    bool sec_pin;                       /* the new secret is a PIN (else a password) */
    int sound_tab;                      /* the Sound page's part: 0 the outputs and beeps, 1 the microphone */
    int input_tab;                      /* the Input page's part: 0 the keyboard, 1 the mouse and touchpad */
    int access_tab;                     /* the Accessibility page's part: 0 general, 1 the eye tracker, 2 its helper buttons */
    int theme_tab;                      /* the Themes page's part: 0 the theme and its colours, 1 the buttons, 2 the sizes, 3 the font */
    int fpage;                          /* the Font part: which page of the list of fonts */
    int rpage;                          /* the Display page: which page of the list of resolutions */
    int display_tab;                    /* the Display page's part: 0 the resolution, 1 the scale */
    int sec_minutes;                    /* idle minutes (0 = never) */
    int sec_blank;                      /* minutes locked before the monitors go to standby (0 = never) */
    bool sec_start;                     /* lock when MellaGUI starts */
    bool sec_vt;                        /* Ctrl+Alt+F1..F12 switches the console on the lock screen */
    char sec_err[64];                   /* a mistake found before sending */
    int face_fd, face_len;              /* the User page: the pipe of a running `mellagui-face --learn` (-1 = none) */
    char face_out[120], face_msg[120];
    /* the help modal: open while help_title is set (the text may be built for a setting that has no table entry) */
    char help_title[200];
    char help_text[3000];
    int help_scroll;                    /* first visible line when the text is longer than the card */
    /* the wallpaper picker (Browse...): the Open dialog every program has (wlpicker.h), a modal card over the panel */
    bool pick_open;
    char pick_buf[PATH_MAX];            /* its text field */
    char pick_err[120];
    struct wlpicker pick;
    int pick_hover, pick_down;          /* the button under the pointer / held: 0 Cancel, 1 Choose */
};

static void pick_begin(struct app *a);
static void paint_pick(struct app *a);
static void pick_pointer(struct app *a, uint32_t op, const union lm_arg *args);
static void pick_key(struct app *a, uint32_t ks);

static const char *kv_get(const struct app *a, const char *k)
{
    for (int i = 0; i < a->nkv; i++)
        if (!strcmp(a->kvs[i].k, k))
            return a->kvs[i].v;
    return "";
}

static int kv_int(const struct app *a, const char *k, int def)
{
    const char *v = kv_get(a, k);
    return *v ? atoi(v) : def;
}

static void kv_set(struct app *a, const char *k, const char *v)
{
    for (int i = 0; i < a->nkv; i++)
        if (!strcmp(a->kvs[i].k, k)) {
            snprintf(a->kvs[i].v, sizeof(a->kvs[i].v), "%s", v);
            return;
        }
    if (a->nkv < MAX_KV) {
        snprintf(a->kvs[a->nkv].k, sizeof(a->kvs[0].k), "%s", k);
        snprintf(a->kvs[a->nkv].v, sizeof(a->kvs[0].v), "%s", v);
        a->nkv++;
    }
}

static void send_set(struct app *a, const char *key, const char *value)
{
    if (a->settings)
        WLC_SEND(a->win.c, a->settings, LM_MELLAGUI_SETTINGS_V1_REQ_SET, { .s = key }, { .s = value });
}

static void send_set_int(struct app *a, const char *key, int v)
{
    char buf[16];
    snprintf(buf, sizeof(buf), "%d", v);
    send_set(a, key, buf);
}

/* ---- page layout ---------------------------------------------------------------------------------------------- */

#define ROW_H 28
#define BOX 16

static struct widget *add(struct app *a, enum wkind kind, struct rect r, const char *text)
{
    if (a->nw >= MAX_WIDGETS)
        return &a->wd[MAX_WIDGETS - 1];
    struct widget *w = &a->wd[a->nw++];
    memset(w, 0, sizeof(*w));
    w->kind = kind;
    w->r = r;
    snprintf(w->text, sizeof(w->text), "%s", text);
    return w;
}

static struct widget *add_check(struct app *a, int x, int y, int w, const char *text, const char *key, bool on)
{
    struct widget *wd = add(a, W_CHECK, (struct rect){ x, y, w, ROW_H }, text);
    snprintf(wd->key, sizeof(wd->key), "%s", key);
    wd->on = on;
    return wd;
}

static void add_slider(struct app *a, int x, int y, int w, const char *text, const char *key, int lo, int hi,
                       int step, const char *unit)
{
    struct widget *wd = add(a, W_SLIDER, (struct rect){ x, y, w, ROW_H }, text);
    snprintf(wd->key, sizeof(wd->key), "%s", key);
    wd->lo = lo;
    wd->hi = hi;
    wd->step = step;
    wd->unit = unit;
    wd->val = LM_MAX(lo, LM_MIN(hi, kv_int(a, key, lo)));
}

/* The setting the wallpaper field and its buttons write: the default picture, or a workspace's own. */
static const char *wall_key(const struct app *a)
{
    static const char *const keys[9] = { "wallpaper", "wallpaper-1", "wallpaper-2", "wallpaper-3", "wallpaper-4",
                                         "wallpaper-5", "wallpaper-6", "wallpaper-7", "wallpaper-8" };
    return keys[a->wall_ws >= 0 && a->wall_ws < 9 ? a->wall_ws : 0];
}

/* The setting a text field writes. */
static const char *field_setting(const struct app *a, const struct widget *f)
{
    return strcmp(f->key, "wallpaper") ? f->key : wall_key(a);
}

static struct widget *add_radio(struct app *a, int x, int y, int w, const char *text, const char *key, const char *arg, bool on);

static void build_keyboard(struct app *a, int x, int y, int w)
{
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Keyboard layouts"));
    y += ROW_H;
    struct idlist on;
    idlist_parse(&on, kv_get(a, "layouts"));
    const char *active = kv_get(a, "layout");
    /* enabled ones in switching order first, then the others */
    for (int pass = 0; pass < 2; pass++) {
        for (int j = 0; j < (pass == 0 ? on.n : lm_layout_count()); j++) {
            int i = pass == 0 ? lm_layout_find(on.id[j]) : j;
            if (i < 0)
                continue;
            const char *id = lm_layout_id(i);
            bool enabled = idlist_find(&on, id) >= 0;
            if (enabled != (pass == 0))
                continue;
            struct widget *fl = add(a, W_SWATCH, (struct rect){ x, y + (ROW_H - LM_FLAG_H) / 2, LM_FLAG_W, LM_FLAG_H }, "");
            snprintf(fl->arg, sizeof(fl->arg), "f%s", id);                       /* the country's flag, then the language and its short code */
            char nm[64];
            if (strchr(tr(lm_layout_name(i)), '('))                                   /* "English (US)" has its code already */
                snprintf(nm, sizeof(nm), "%s", tr(lm_layout_name(i)));
            else
                snprintf(nm, sizeof(nm), "%s (%c%c)", tr(lm_layout_name(i)), id[0] - 32 * (id[0] >= 'a'), id[1] - 32 * (id[1] >= 'a'));
            struct widget *c = add_check(a, x + LM_FLAG_W + 8, y, LM_MIN(w - 150, 260) - LM_FLAG_W - 8, nm, "layout-enable", enabled);
            snprintf(c->arg, sizeof(c->arg), "%s", id);
            if (enabled) {
                struct widget *r = add(a, W_RADIO, (struct rect){ x + w - 140, y, 90, ROW_H }, N_("active"));
                snprintf(r->key, sizeof(r->key), "layout");
                snprintf(r->arg, sizeof(r->arg), "%s", id);
                r->on = !strcmp(active, id);
                if (idlist_find(&on, id) > 0) {
                    struct widget *u = add(a, W_BUTTON, (struct rect){ x + w - 40, y + 2, 32, ROW_H - 4 }, "^");
                    snprintf(u->key, sizeof(u->key), "layout-up");
                    snprintf(u->arg, sizeof(u->arg), "%s", id);
                }
            }
            y += ROW_H;
        }
    }
    add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("The panel's button (Super+Space switches too):"));
    y += ROW_H;
    const char *style = kv_get(a, "layout-style");
    if (!*style)
        style = "letters";
    {
        static const struct { const char *arg, *text; int w; } looks[] = { { "letters", N_("Letters"), 100 }, { "button", N_("Button"), 96 },
            { "flag-code", N_("Flag+code"), 122 }, { "flag", N_("Flag"), 76 } };
        int rx = x;
        for (int k = 0; k < 4; k++) {
            add_radio(a, rx, y, looks[k].w, looks[k].text, "layout-style", looks[k].arg, !strcmp(style, looks[k].arg));
            rx += looks[k].w;
        }
    }
    y += ROW_H;
    if (!strcmp(style, "button")) {                                  /* only the white button has room for a text beside the flag */
        const char *lab = kv_get(a, "layout-label");
        add(a, W_LABEL, (struct rect){ x, y, 90, ROW_H }, N_("Beside it:"));
        static const struct { const char *arg, *text; int w; } opts[] = { { "none", N_("Nothing"), 96 }, { "code", N_("Code"), 76 }, { "name", N_("Language"), 122 } };
        int rx = x + 100;
        for (int k = 0; k < 3; k++) {
            struct widget *r = add_radio(a, rx, y, opts[k].w, opts[k].text, "layout-label", opts[k].arg, !strcmp(lab[0] ? lab : "none", opts[k].arg));
            (void)r;
            rx += opts[k].w;
        }
    }
    y += ROW_H + 8;
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Typing"));
    y += ROW_H;
    add_slider(a, x, y, w, N_("Repeat delay"), "repeat-delay", 150, 1000, 50, " ms");
    y += ROW_H;
    add_slider(a, x, y, w, N_("Repeat rate"), "repeat-rate", 1, 60, 1, "/s");
    y += ROW_H + 8;
    add(a, W_TEXT, (struct rect){ x, y, w, 48 }, N_("Try it:"));
}


/* A password field: label on the left, the masked field on the right; `field` indexes a->pw. */
static void add_pass(struct app *a, int x, int y, int w, const char *label, int field)
{
    struct widget *p = add(a, W_PASS, (struct rect){ x, y, w, ROW_H }, label);
    snprintf(p->key, sizeof(p->key), "pw");
    snprintf(p->arg, sizeof(p->arg), "%d", field);
}

static struct widget *add_button(struct app *a, int x, int y, int w, const char *text, const char *key)
{
    struct widget *b = add(a, W_BUTTON, (struct rect){ x, y, w, ROW_H - 4 }, text);
    snprintf(b->key, sizeof(b->key), "%s", key);
    return b;
}

static void build_security_lock(struct app *a, int x, int y, int w);

/* Accessibility: what makes the computer easier to use without the usual hands, keys or sight. */
#define MENU_ROW_H 22
static struct widget *menu_button(struct app *a, int x, int y, int w, const char *text, const char *key, int idx);

static void build_access_general(struct app *a, int x, int y, int w)
{
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Accessibility"));
    y += ROW_H;
    add_check(a, x, y, w, N_("Sticky keys"), "sticky", kv_int(a, "sticky", 0) != 0);
    y += ROW_H - 4;
    add(a, W_LABEL, (struct rect){ x + BOX + 10, y, w - BOX - 10, ROW_H - 4 }, N_("Tap a modifier to latch it; Shift x5 toggles."));
    y += ROW_H + 8;
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("On-screen keyboard"));
    y += ROW_H;
    add_check(a, x, y, w, N_("Windows keep out of its way"), "osk-avoid", kv_int(a, "osk-avoid", 1) != 0);
    y += ROW_H - 4;
    add(a, W_LABEL, (struct rect){ x + BOX + 10, y, w - BOX - 10, ROW_H - 4 }, N_("Super+K or the Kbd button in the panel shows it."));
    y += ROW_H - 4;
    y += ROW_H + 8;
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Screen magnifier"));
    y += ROW_H;
    add_check(a, x, y, w, N_("Magnify the screen round the pointer"), "magnifier", kv_int(a, "magnifier", 0) != 0);
    y += ROW_H;
    add_slider(a, x, y, w, N_("Zoom"), "magnifier-zoom", 125, 800, 25, " %");
    y += ROW_H;
    add(a, W_LABEL, (struct rect){ x + BOX + 10, y, w - BOX - 10, ROW_H - 4 }, N_("Super + and Super - zoom in and out."));
}

static void build_access_eyes(struct app *a, int x, int y, int w)
{
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Eye tracker"));
    y += ROW_H;
    add_slider(a, x, y, w, N_("Look to click"), "osk-gaze-ms", 300, 3000, 100, " ms");
    y += ROW_H;
    add_check(a, x, y, w, N_("Also click in program windows"), "gaze-click", kv_int(a, "gaze-click", 1) != 0);
    y += ROW_H - 4;
    add_check(a, x, y, w, N_("Magnify before clicking"), "gaze-zoom", kv_int(a, "gaze-zoom", 1) != 0);
    y += ROW_H - 4;
    add_check(a, x, y, w, N_("Helper buttons at the right edge"), "gaze-helper", kv_int(a, "gaze-helper", 1) != 0);
    y += ROW_H + 8;
    add(a, W_LABEL, (struct rect){ x + BOX + 10, y + ROW_H, w - BOX - 10, ROW_H - 4 }, N_("The gaze bubble is switched on on the Eyes card."));
}

/* The helper buttons as the compositor gives them ("gaze-bar": side, then label and action of each). */
#define GAZE_MAX 6
struct gaze_list { char side[8], label[GAZE_MAX][24], act[GAZE_MAX][200]; int n; };

static void gaze_list_load(const struct app *a, struct gaze_list *l)
{
    const char *p = kv_get(a, "gaze-bar");
    memset(l, 0, sizeof(*l));
    snprintf(l->side, sizeof(l->side), "%.*s", (int)strcspn(p, "\x1f"), *p ? p : "right");
    p += strcspn(p, "\x1f");
    while (*p && l->n < GAZE_MAX) {
        p++;
        snprintf(l->label[l->n], sizeof(l->label[0]), "%.*s", (int)strcspn(p, "\x1f"), p);
        p += strcspn(p, "\x1f");
        if (*p)
            p++;
        snprintf(l->act[l->n], sizeof(l->act[0]), "%.*s", (int)strcspn(p, "\x1f"), p);
        p += strcspn(p, "\x1f");
        l->n++;
    }
}

static void gaze_list_send(struct app *a, const struct gaze_list *l)
{
    char v[GAZE_MAX * 232 + 16];
    size_t o = (size_t)snprintf(v, sizeof(v), "%s", l->side);
    for (int i = 0; i < l->n; i++)
        o += (size_t)snprintf(v + o, sizeof(v) - o, "\x1f%s\x1f%s", l->label[i], l->act[i]);
    send_set(a, "gaze-bar", v);
}

static const struct { const char *label, *act; } gaze_presets[] = {
    { N_("Right click"), "@right" }, { N_("Double click"), "@double" }, { N_("Drag"), "@drag" }, { N_("Copy"), "@key Ctrl+C" },
    { N_("Paste"), "@key Ctrl+V" }, { N_("Undo"), "@key Ctrl+Z" }, { N_("Enter"), "@key Enter" }, { N_("Esc"), "@key Esc" },
};

static void build_access_buttons(struct app *a, int x, int y, int w)
{
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Gaze buttons"));
    y += ROW_H;
    if (!*kv_get(a, "config-file")) {
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("MellaGUI was started without a configuration file."));
        return;
    }
    struct gaze_list l;
    gaze_list_load(a, &l);
    add(a, W_LABEL, (struct rect){ x, y, 120, ROW_H }, N_("Screen edge"));
    add_radio(a, x + 130, y, 100, N_("Left"), "gaze-side", "left", !strcmp(l.side, "left"));
    add_radio(a, x + 240, y, 100, N_("Right"), "gaze-side", "right", strcmp(l.side, "left") != 0);
    y += ROW_H - 4;
    add_check(a, x, y, w, N_("Keep the buttons on the screen"), "gaze-keep", kv_int(a, "gaze-keep", 0) != 0);
    y += ROW_H + 2;
    for (int i = 0; i < l.n; i++) {
        int bx = x + w - 3 * 26;
        char what[240];
        const char *act = l.act[i];
        if (!strncmp(act, "@key ", 5))
            snprintf(what, sizeof(what), tr("Key %s"), act + 5);
        else
            snprintf(what, sizeof(what), "%s%s", *act == '@' ? tr("Next click: ") : tr("Runs "),
                     !strcmp(act, "@right") ? tr("right click") : !strcmp(act, "@double") ? tr("double click") : !strcmp(act, "@drag") ? tr("drag") : act);
        add(a, W_LABEL, (struct rect){ x, y, 120, 24 }, l.label[i]);
        add(a, W_LABEL, (struct rect){ x + 128, y, bx - x - 134, 24 }, what);
        menu_button(a, bx, y, 24, "^", "gaze-up", i);
        menu_button(a, bx + 26, y, 24, "v", "gaze-down", i);
        menu_button(a, bx + 52, y, 24, "x", "gaze-del", i);
        y += MENU_ROW_H;
    }
    y += 6;
    if (l.n >= GAZE_MAX) {
        add(a, W_LABEL, (struct rect){ x, y, w, 24 }, N_("Six buttons is the most. Remove one to add another."));
        y += 30;
    } else {
        add(a, W_LABEL, (struct rect){ x, y, w, 22 }, N_("Add:"));
        y += 22;
        int at = x;
        for (size_t i = 0; i < sizeof(gaze_presets) / sizeof(gaze_presets[0]); i++) {
            int bw = lm_font_text_width(tr(gaze_presets[i].label)) + 20;
            bool there = false;
            for (int k = 0; k < l.n; k++)
                there = there || !strcmp(l.act[k], gaze_presets[i].act);
            if (there)
                continue;
            if (at + bw > x + w) {
                at = x;
                y += MENU_ROW_H;
            }
            menu_button(a, at, y, bw, gaze_presets[i].label, "gaze-add", (int)i);
            at += bw + 6;
        }
        y += MENU_ROW_H + 6;
        struct widget *fn = add(a, W_INPUT, (struct rect){ x, y, 120, 26 }, N_("name"));
        snprintf(fn->arg, sizeof(fn->arg), "8");
        struct widget *fv = add(a, W_INPUT, (struct rect){ x + 128, y, w - 128, 26 }, N_("keys (Ctrl+S) or a program"));
        snprintf(fv->arg, sizeof(fv->arg), "9");
        y += 32;
        add_button(a, x, y, 110, N_("Add key"), "gaze-key")->r.h = 26;
        add_button(a, x + 118, y, 130, N_("Add program"), "gaze-prog")->r.h = 26;
        y += 32;
    }
    add_button(a, x, y, 220, N_("Restore the three buttons"), "gaze-reset")->r.h = 26;
}

/* A button of one's own from the two fields: a key combination or a program. */
static void gaze_add_own(struct app *a, bool key)
{
    struct gaze_list l;
    gaze_list_load(a, &l);
    if (l.n >= GAZE_MAX || !a->input[8][0] || !a->input[9][0])
        return;
    snprintf(l.label[l.n], sizeof(l.label[0]), "%.23s", a->input[8]);
    snprintf(l.act[l.n], sizeof(l.act[0]), "%s%.190s", key ? "@key " : "", a->input[9]);
    l.n++;
    gaze_list_send(a, &l);                       /* (a key the compositor does not know is refused: the fields keep the text) */
}

static void gaze_press(struct app *a, const char *key, const char *arg)
{
    struct gaze_list l;
    gaze_list_load(a, &l);
    int i = atoi(arg);
    if (!strcmp(key, "gaze-reset")) {
        send_set(a, "gaze-bar", "");
        return;
    }
    if (!strcmp(key, "gaze-key") || !strcmp(key, "gaze-prog")) {
        gaze_add_own(a, !strcmp(key, "gaze-key"));
        return;
    }
    if (!strcmp(key, "gaze-side")) {
        snprintf(l.side, sizeof(l.side), "%s", !strcmp(arg, "left") ? "left" : "right");
    } else if (!strcmp(key, "gaze-add")) {
        if (l.n >= GAZE_MAX || i < 0 || i >= (int)(sizeof(gaze_presets) / sizeof(gaze_presets[0])))
            return;
        snprintf(l.label[l.n], sizeof(l.label[0]), "%s", gaze_presets[i].label);
        snprintf(l.act[l.n], sizeof(l.act[0]), "%s", gaze_presets[i].act);
        l.n++;
    } else if (i >= 0 && i < l.n && !strcmp(key, "gaze-del")) {
        memmove(l.label[i], l.label[i + 1 < GAZE_MAX ? i + 1 : i], (size_t)(GAZE_MAX - 1 - i) * sizeof(l.label[0]));
        memmove(l.act[i], l.act[i + 1 < GAZE_MAX ? i + 1 : i], (size_t)(GAZE_MAX - 1 - i) * sizeof(l.act[0]));
        l.n--;
    } else {
        int j = !strcmp(key, "gaze-up") ? i - 1 : i + 1;
        if (i < 0 || i >= l.n || j < 0 || j >= l.n)
            return;
        char t[200];
        memcpy(t, l.label[i], sizeof(l.label[0]));
        memcpy(l.label[i], l.label[j], sizeof(l.label[0]));
        memcpy(l.label[j], t, sizeof(l.label[0]));
        memcpy(t, l.act[i], sizeof(l.act[0]));
        memcpy(l.act[i], l.act[j], sizeof(l.act[0]));
        memcpy(l.act[j], t, sizeof(l.act[0]));
    }
    gaze_list_send(a, &l);
}

static void build_part_tabs(struct app *a, int x, int y, int w, const char *key, const char *const *names, int n, int cur);

static void build_access(struct app *a, int x, int y, int w)
{
    static const char *const names[3] = { N_("General"), N_("Eye tracker"), N_("Buttons") };
    if (a->access_tab == 2)
        build_access_buttons(a, x, y, w);
    else if (a->access_tab == 1)
        build_access_eyes(a, x, y, w);
    else
        build_access_general(a, x, y, w);
    build_part_tabs(a, x, y, w, "access-tab", names, 3, a->access_tab);
}

/* A page with parts (Input, Sound, Display, Themes): small buttons in the heading row. */
static void build_part_tabs(struct app *a, int x, int y, int w, const char *key, const char *const *names, int n, int cur)
{
    int total = -8;
    for (int i = 0; i < n; i++)
        total += lm_font_text_width(tr(names[i])) + 24 + 8;
    int at = x + w - total;
    for (int i = 0; i < n; i++) {
        int bw = lm_font_text_width(tr(names[i])) + 24;
        struct widget *b = add_button(a, at, y + 1, bw, names[i], key);
        snprintf(b->arg, sizeof(b->arg), "%d", i);
        b->on = cur == i;
        at += bw + 8;
    }
}

static void build_security(struct app *a, int x, int y, int w)
{
    build_security_lock(a, x, y, w);
}

static void build_security_lock(struct app *a, int x, int y, int w)
{
    const char *kind = kv_get(a, "lock-kind");
    bool have = *kind && strcmp(kind, "none");
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Screen lock"));
    y += ROW_H;
    char line[96];
    if (kv_int(a, "locked", 0))
        snprintf(line, sizeof(line), tr("The screen is locked."));
    else if (have)
        snprintf(line, sizeof(line), tr("Lock is on (%s). Super+L locks the screen."), kind);
    else
        snprintf(line, sizeof(line), tr("No lock yet. Choose a password or PIN below."));
    add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, line);
    y += ROW_H;
    if (have) {
        add_pass(a, x, y, w, !strcmp(kind, "pin") ? N_("Current PIN") : N_("Current password"), 0);
        y += ROW_H + 2;
    }
    add_radio(a, x, y, 150, N_("Password"), "sec-kind", "password", !a->sec_pin);
    add_radio(a, x + 160, y, 150, "PIN", "sec-kind", "pin", a->sec_pin);
    y += ROW_H;
    add_pass(a, x, y, w, have ? N_("New (empty = keep)") : N_("New"), 1);
    y += ROW_H + 2;
    add_pass(a, x, y, w, N_("Repeat"), 2);
    y += ROW_H + 2;
    {                                                                   /* the rule: the screensaver, when it is on, decides these two itself */
        bool saver_on = kv_int(a, "saver", 1) != 0 && kv_int(a, "saver-minutes", 10) > 0;
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H - 6 }, saver_on ? N_("Screensaver is on: its page decides the lock.") : N_("The screensaver is off, so \"Lock after idle\" applies:"));
        y += ROW_H - 6;
    }
    add_slider(a, x, y, w, N_("Lock after idle"), "sec-minutes", 0, 120, 1, " min");
    a->wd[a->nw - 1].val = a->sec_minutes;
    y += ROW_H;
    add_slider(a, x, y, w, N_("Screen off after"), "sec-blank", 0, 60, 1, " min");
    a->wd[a->nw - 1].val = a->sec_blank;
    y += ROW_H;
    add_check(a, x, y, w, N_("Lock when MellaGUI starts"), "sec-start", a->sec_start);
    y += ROW_H;
    add_check(a, x, y, w, N_("Console switch (Ctrl+Alt+Fn) works while locked"), "sec-vt", a->sec_vt);
    y += ROW_H;
    add_check(a, x, y, w, N_("Show the wallpaper behind the lock screen"), "lock-wallpaper", kv_int(a, "lock-wallpaper", 1) != 0);
    y += ROW_H + 4;
    add_button(a, x, y, 90, N_("Apply"), "sec-apply");
    if (have) {
        add_button(a, x + 100, y, 110, N_("Lock now"), "sec-lock");
        add_button(a, x + 220, y, 130, N_("Remove lock"), "sec-remove");
    }
    y += ROW_H + 2;
    char buf[80];
    const char *msg = a->sec_err[0] ? a->sec_err : lock_status_text(kv_get(a, "lock-status"), buf, sizeof(buf));
    if (*msg)
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, msg);
}

static int dblclick_metric(const struct app *a, int *value, int *lo, int *hi);

static void build_pointer(struct app *a, int x, int y, int w)
{
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Mouse and touchpad"));
    y += ROW_H;
    add_slider(a, x, y, w, N_("Pointer speed"), "pointer-speed", 25, 300, 5, "%");
    y += ROW_H;
    add_check(a, x, y, w, N_("Natural scrolling (content follows the fingers)"), "natural-scroll",
              kv_int(a, "natural-scroll", 0) != 0);
    y += ROW_H + 10;
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Double click"));
    y += ROW_H;
    int v, lo, hi;
    if (*kv_get(a, "config-file") && dblclick_metric(a, &v, &lo, &hi) >= 0) {
        struct widget *sl = add(a, W_SLIDER, (struct rect){ x, y, w, ROW_H }, N_("Double-click time"));
        snprintf(sl->key, sizeof(sl->key), "dblclick");
        sl->lo = lo;
        sl->hi = hi;
        sl->step = 25;
        sl->unit = " ms";
        sl->val = v;
        y += ROW_H + 4;
        const char *label = a->dbl_state == 2 ? tr("Double click!") : a->dbl_state == 1 ? tr("Single click: click again, faster") : tr("Try a double click here");
        struct widget *t = add(a, W_BUTTON, (struct rect){ x, y, LM_MIN(w, 340), 44 }, label);
        snprintf(t->key, sizeof(t->key), "dbl-try");
        t->on = a->dbl_state == 2;
        y += 52;
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("Open programs keep their time until restarted."));
    } else {
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("The double-click time lives in the configuration file:"));
        y += ROW_H;
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("Config page, \"Create it with the defaults\"."));
    }
}

static void build_workspaces(struct app *a, int x, int y, int w)
{
    int nws = LM_CLAMP(kv_int(a, "workspaces", 4), 2, 8);
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Workspaces"));
    y += ROW_H;
    add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("How many there are:"));
    y += ROW_H;
    static const char *const nums[7] = { "2", "3", "4", "5", "6", "7", "8" };
    for (int i = 0; i < 7; i++)
        add_radio(a, x + i * (w / 7), y, w / 7, nums[i], "workspaces", nums[i], nws == i + 2);
    y += ROW_H + 8;
    add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("Switching looks like:"));
    y += ROW_H;
    static const char *const effects[6] = { "cards", "slide", "cube", "zoom", "fade", "none" };
    static const char *const effect_names[6] = { N_("Cards"), N_("Slide"), N_("Cube"), N_("Zoom"), N_("Fade"), N_("None") };
    const char *now = kv_get(a, "workspace-effect");
    for (int i = 0; i < 6; i++) {                       /* three to a line */
        if (i == 3)
            y += ROW_H;
        add_radio(a, x + (i % 3) * (w / 3), y, w / 3, effect_names[i], "workspace-effect", effects[i], !strcmp(now, effects[i]));
    }
    y += ROW_H + 8;
    add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("Names (Enter applies):"));
    y += ROW_H;
    for (int i = 0; i < nws; i++) {                     /* two to a line: eight fit a low screen too */
        int cx = x + (i % 2) * (w / 2), cy = y + (i / 2) * 32;
        add(a, W_LABEL, (struct rect){ cx, cy + 4, 16, ROW_H }, i == 0 ? "1" : nums[i - 1]);
        struct widget *f = add(a, W_FIELD, (struct rect){ cx + 20, cy, w / 2 - 48, 28 }, "workspace-name");
        snprintf(f->key, sizeof(f->key), "workspace-name-%c", '1' + i);
    }
}

static void build_desktop(struct app *a, int x, int y, int w)
{
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Desktop"));
    y += ROW_H;
    add_check(a, x, y, w, N_("Clipboard gadget (Super+G)"), "gadget", kv_int(a, "gadget", 1) != 0);
    y += ROW_H;
    add_check(a, x, y, w, N_("Sound feedback (keys, dock, screenshots)"), "sound", kv_int(a, "sound", 1) != 0);
    y += ROW_H;
    add_check(a, x, y, w, N_("Volume mixer gadget (Super+V)"), "mixer", kv_int(a, "mixer", 0) != 0);
    y += ROW_H;
    add_check(a, x, y, w, N_("System monitor gadget (Super+S)"), "sysinfo", kv_int(a, "sysinfo", 0) != 0);
    y += ROW_H;
    add_check(a, x, y, w, N_("Smart home gadget (Super+H)"), "smart", kv_int(a, "smart", 0) != 0);
    y += ROW_H + 8;
    add(a, W_HEADING, (struct rect){ x, y, 110, ROW_H }, N_("Wallpaper"));
    int nws = LM_CLAMP(kv_int(a, "workspaces", 4), 2, 8);
    if (a->wall_ws > nws)
        a->wall_ws = 0;
    static const char *const slots[9] = { N_("All"), "1", "2", "3", "4", "5", "6", "7", "8" };
    int rx = x + 120, rw = w - 120;                     /* whose picture: every workspace's, or one workspace's own */
    if (nws > 4) {                                      /* too many for the heading's line: a line of their own */
        y += ROW_H;
        rx = x;
        rw = w;
    }
    for (int i = 0; i <= nws; i++) {
        char arg[2] = { (char)('0' + i), 0 };
        add_radio(a, rx + i * (rw / (nws + 1)), y, rw / (nws + 1), slots[i], "wall-ws", arg, a->wall_ws == i);
    }
    y += ROW_H;
    add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("PNG, JPEG or PPM file (~/ is your home). Enter applies."));
    y += ROW_H;
    struct widget *f = add(a, W_FIELD, (struct rect){ x, y, w, 28 }, "wallpaper");
    snprintf(f->key, sizeof(f->key), "wallpaper");
    y += 34;
    static const char *const modes[4] = { "fill", "fit", "stretch", "center" };
    static const char *const names[4] = { N_("Fill"), N_("Fit"), N_("Stretch"), N_("Center") };
    for (int i = 0; i < 4; i++)
        add_radio(a, x + i * (w / 4), y, w / 4, names[i], "wallpaper-mode", modes[i], !strcmp(kv_get(a, "wallpaper-mode"), modes[i]));
    y += ROW_H;
    add_button(a, x, y, 90, N_("Apply"), "wall-apply");
    add_button(a, x + 100, y, 130, N_("No picture"), "wall-clear");
    add_button(a, x + 240, y, 130, N_("Browse..."), "wall-browse");
    y += ROW_H;
    const char *st = kv_get(a, "wallpaper-status");
    if (*st)
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, !strcmp(st, "ok") ? N_("Wallpaper loaded.") : st);
    y += ROW_H + 4;                                     /* (below the wallpaper, so the rows above keep their places) */
    add_check(a, x, y, w, N_("Icons of the files in ~/Desktop"), "desktop-icons", kv_int(a, "desktop-icons", 1) != 0);
    y += ROW_H;
    add_check(a, x, y, w, N_("Tom da Cat walks at the bottom of the screen"), "tom", kv_int(a, "tom", 0) != 0);
}

static struct widget *add_radio(struct app *a, int x, int y, int w, const char *text, const char *key, const char *arg, bool on)
{
    struct widget *r = add(a, W_RADIO, (struct rect){ x, y, w, ROW_H }, text);
    snprintf(r->key, sizeof(r->key), "%s", key);
    snprintf(r->arg, sizeof(r->arg), "%s", arg);
    r->on = on;
    return r;
}

/* "name|WxH|x,y;..." (the `outputs` setting) -> names left to right; returns how many (at most 8). */
static int output_names(const struct app *a, char names[8][40])
{
    const char *list = kv_get(a, "outputs");
    char name[64], desc[96];
    int n = 0;
    while (n < 8 && next_entry(&list, name, sizeof(name), desc, sizeof(desc)))
        snprintf(names[n++], 40, "%.39s", name);
    return n;
}

static void build_display_resolution(struct app *a, int x, int y, int w)
{
    char onames[8][40];
    int nout = output_names(a, onames);
    if (nout >= 2) {                                    /* several monitors: their order, left to right */
        { struct widget *hd = add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Monitors, left to right")); hd->label_w = w - 210; }
        y += ROW_H;
        const char *ol = kv_get(a, "outputs");
        char nm[64], ds[96];
        for (int i = 0; next_entry(&ol, nm, sizeof(nm), ds, sizeof(ds)) && i < nout; i++) {
            char size[64] = "";
            sscanf(ds, "%63[^|]", size);
            char line[112];
            snprintf(line, sizeof(line), "%s   %s", nm, size);
            add(a, W_LABEL, (struct rect){ x, y, w - 76, ROW_H }, line);
            struct widget *l = add(a, W_BUTTON, (struct rect){ x + w - 68, y + 2, 32, ROW_H - 4 }, "<");
            snprintf(l->key, sizeof(l->key), "out-left");
            snprintf(l->arg, sizeof(l->arg), "%s", nm);
            struct widget *r = add(a, W_BUTTON, (struct rect){ x + w - 32, y + 2, 32, ROW_H - 4 }, ">");
            snprintf(r->key, sizeof(r->key), "out-right");
            snprintf(r->arg, sizeof(r->arg), "%s", nm);
            y += ROW_H;
        }
        y += 6;
    }
    const char *pending = kv_get(a, "resolution-confirm");
    if (*pending) {                                     /* a change waits to be kept; it is undone otherwise */
        char msg[96];
        snprintf(msg, sizeof(msg), tr("Keep this resolution? It goes back in %s s."), pending);
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, msg);
        y += ROW_H;
        struct widget *k = add(a, W_BUTTON, (struct rect){ x, y, 90, ROW_H - 4 }, N_("Keep"));
        snprintf(k->key, sizeof(k->key), "resolution-confirm");
        snprintf(k->arg, sizeof(k->arg), "1");
        struct widget *u = add(a, W_BUTTON, (struct rect){ x + 100, y, 90, ROW_H - 4 }, N_("Go back"));
        snprintf(u->key, sizeof(u->key), "resolution-confirm");
        snprintf(u->arg, sizeof(u->arg), "0");
        y += ROW_H + 8;
    }
    /* The monitor: who made it, what it is called, where it is connected and how big it is. */
    {
        char mk[40] = "", mo[40] = "", con[40] = "";
        int mmw = 0, mmh = 0;
        const char *v = kv_get(a, "monitor");
        if (*v && sscanf(v, "%39[^|]|%39[^|]|%39[^|]|%d|%d", mk, mo, con, &mmw, &mmh) >= 3) {
            char line[112];
            if (!strcmp(mk, "DRM") || !strcmp(mk, "MellaGUI"))
                snprintf(line, sizeof(line), tr("Monitor: %s"), mo);                 /* no manufacturer known */
            else
                snprintf(line, sizeof(line), tr("Monitor: %s %s"), mk, mo);
            { struct widget *hd = add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, line); hd->label_w = nout >= 2 ? 0 : w - 210; }
            y += ROW_H;
            char info[112];
            if (mmw > 0 && mmh > 0)
                snprintf(info, sizeof(info), tr("%s   %d x %d mm  (%.1f\")"), con, mmw, mmh,
                         sqrt((double)mmw * mmw + (double)mmh * mmh) / 25.4);
            else
                snprintf(info, sizeof(info), "%s", con);
            add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, info);
            y += ROW_H + 6;
        }
    }
    /* The heading carries what the screen runs at right now, in numbers, so it is always in view. */
    char head[112];
    snprintf(head, sizeof(head), "%s", tr("Resolution"));
    int nw = 0, nh = 0, nhz = 0;
    if (sscanf(kv_get(a, "resolution-now"), "%dx%d@%d", &nw, &nh, &nhz) >= 2 && nw > 0 && nh > 0) {
        if (nhz > 0)
            snprintf(head, sizeof(head), tr("Current resolution: %d x %d @ %d Hz"), nw, nh, nhz);
        else
            snprintf(head, sizeof(head), tr("Current resolution: %d x %d"), nw, nh);
    }
    { struct widget *hd = add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, head); hd->label_w = (nout < 2 && !*kv_get(a, "monitor")) ? w - 210 : 0; }
    y += ROW_H;
    const char *cur = kv_get(a, "resolution");
    add_radio(a, x, y, w, N_("Automatic (the panel's own shape)"), "resolution", "auto", !strcmp(cur, "auto"));
    y += ROW_H;
    add_radio(a, x, y, w, N_("The monitor's preferred mode"), "resolution", "preferred", !strcmp(cur, "preferred"));
    y += ROW_H;
    const char *list = kv_get(a, "resolutions");
    char name[64], note[96], label[96];
    int total = 0;
    for (const char *p = list; next_entry(&p, name, sizeof(name), note, sizeof(note));)
        total++;
    int per = nout >= 2 ? 3 : 7;
    if (total > per)
        per--;                                                  /* a row for the pager */
    int pages = LM_MAX(1, (total + per - 1) / per);
    a->rpage = LM_CLAMP(a->rpage, 0, pages - 1);
    int shown = 0, idx = 0;
    while (shown < per && next_entry(&list, name, sizeof(name), note, sizeof(note))) {
        if (idx++ < a->rpage * per)
            continue;
        mode_label(name, note, label, sizeof(label));
        add_radio(a, x, y, w, label, "resolution", name, !strcmp(cur, name));
        y += ROW_H;
        shown++;
    }
    if (pages > 1) {                                            /* every size at every rate the monitor lists: a page at a time */
        add_button(a, x, y + 2, 40, "<", "res-prev");
        add_button(a, x + 48, y + 2, 40, ">", "res-next");
        char pg[64];
        snprintf(pg, sizeof(pg), tr("%d-%d of %d"), a->rpage * per + 1, LM_MIN(total, (a->rpage + 1) * per), total);
        add(a, W_LABEL, (struct rect){ x + 100, y, w - 100, ROW_H }, pg);
        y += ROW_H;
    }
    /* below the resolutions: the monitor's own settings (brightness, volume, input ...) are a program of their own */
    struct widget *mb = add(a, W_BUTTON, (struct rect){ x, y + 10, 260, ROW_H - 4 }, N_("Monitor settings..."));
    snprintf(mb->key, sizeof(mb->key), "launch");
    snprintf(mb->arg, sizeof(mb->arg), "mellagui-monitor");
}

/* The scale: everything of the shell and of the programs that know it gets bigger (a bigger font, bigger buttons, as sharp as ever). */
static void build_display_scale(struct app *a, int x, int y, int w)
{
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Scale"));
    y += ROW_H;
    if (!*kv_get(a, "scale")) {
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("This MellaGUI cannot change the scale."));
        return;
    }
    int cur = atoi(kv_get(a, "scale"));
    char line[96], nm[8], lab[16];
    int nw = 0, nh = 0, nhz = 0;
    if (sscanf(kv_get(a, "resolution-now"), "%dx%d@%d", &nw, &nh, &nhz) >= 2 && nw > 0)
        snprintf(line, sizeof(line), tr("The screen has %d x %d pixels; at %d %% the shell works in %d x %d."), nw, nh, cur,
                 (int)((double)nw * 100.0 / cur), (int)((double)nh * 100.0 / cur));
    else
        snprintf(line, sizeof(line), tr("Makes everything bigger. Now %d %%."), cur);
    add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, line);
    y += ROW_H + 2;
    static const int steps[] = { 100, 125, 150, 175, 200, 250, 300 };
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++, y += ROW_H) {
        snprintf(nm, sizeof(nm), "%d", steps[i]);
        snprintf(lab, sizeof(lab), "%d %%", steps[i]);
        add_radio(a, x, y, 200, lab, "scale", nm, cur == steps[i]);
    }
    y += 4;
    add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("It applies to every monitor. A program that does not know the scale"));
    y += ROW_H - 6;
    add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("is enlarged by the shell and looks softer until it is updated."));
}

static void build_display(struct app *a, int x, int y, int w)
{
    static const char *const names[2] = { N_("Resolution"), N_("Scale") };
    if (a->display_tab == 1)
        build_display_scale(a, x, y, w);
    else
        build_display_resolution(a, x, y, w);
    build_part_tabs(a, x, y, w, "display-tab", names, 2, a->display_tab);
}

/* The hand-written mellagui.conf: dock, shortcuts, colours, sizes. The panel does not edit them, it opens the file. */
static void build_config(struct app *a, int x, int y, int w)
{
    const char *file = kv_get(a, "config-file"), *status = kv_get(a, "config-status");
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Configuration file"));
    y += ROW_H;
    if (!*file) {
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("MellaGUI was started without a configuration file."));
        return;
    }
    add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, file);
    y += ROW_H;
    char line[96];
    if (!strcmp(status, "missing"))
        snprintf(line, sizeof(line), tr("The file does not exist yet."));
    else if (!strncmp(status, "ignored:", 8))
        snprintf(line, sizeof(line), tr("Read, but %s line(s) were ignored (see the log)."), status + 8);
    else
        snprintf(line, sizeof(line), tr("The dock, shortcuts, colours and sizes are set here."));
    add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, line);
    y += ROW_H + 6;
    if (!strcmp(status, "missing")) {
        add_button(a, x, y, 260, N_("Create it with the defaults"), "config-create");
    } else {
        struct widget *e = add_button(a, x, y, 260, N_("Edit the file..."), "config-edit");
        snprintf(e->arg, sizeof(e->arg), "%s", file);
        y += ROW_H + 4;
        add_button(a, x, y, 260, N_("Reload (Super+Shift+R)"), "config-reload");
    }
    y += ROW_H + 10;
    add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("Running programs keep their colours until restarted."));
}

/* ---- shared helpers of the list pages (Dock, Keys, Colours, Sizes) ---------------------------------------------------------------- */

#define MENU_US "\x1f"

static struct widget *menu_button(struct app *a, int x, int y, int w, const char *text, const char *key, int idx)
{
    struct widget *b = add(a, W_BUTTON, (struct rect){ x, y, w, MENU_ROW_H - 2 }, text);
    snprintf(b->key, sizeof(b->key), "%s", key);
    snprintf(b->arg, sizeof(b->arg), "%d", idx);
    return b;
}

/* ---- Dock page: the round buttons along the bottom ([dock] and [dock-apps] of mellagui.conf), changed through the dock-* settings ---- */

#define DOCK_ROWS 8
#define DOCK_MAX 16

struct dock_opt { const char *key, *label; int lo, hi, step; const char *unit; };
static const struct dock_opt dock_opts[] = {
    { "icon-size", N_("Icon size"), 24, 128, 2, " px" }, { "zoom", N_("Zoom under the pointer"), 100, 250, 5, " %" },
    { "gap", N_("Space between icons"), 0, 40, 1, " px" }, { "margin", N_("Distance from the edge"), 0, 100, 1, " px" },
};

/* The value of an option of the "dock-opts" setting ("enabled=1 autohide=0 icon-size=48 ..."). */
static int dock_opt(const struct app *a, const char *key, int def)
{
    const char *p = kv_get(a, "dock-opts");
    size_t kl = strlen(key);
    for (; *p; p++)
        if ((p == kv_get(a, "dock-opts") || p[-1] == ' ') && !strncmp(p, key, kl) && p[kl] == '=')
            return atoi(p + kl + 1);
    return def;
}

/* The icon-background option ("light", "dark", "none" or "#rrggbb"). */
static const char *dock_bg(const struct app *a, char *buf, size_t n)
{
    const char *p = kv_get(a, "dock-opts"), *key = "icon-background=";
    size_t kl = strlen(key);
    for (const char *q = p; *q; q++)
        if ((q == p || q[-1] == ' ') && !strncmp(q, key, kl)) {
            size_t l = strcspn(q + kl, " ");
            snprintf(buf, n, "%.*s", (int)l, q + kl);
            return buf;
        }
    snprintf(buf, n, "light");
    return buf;
}

static void dock_flush(struct app *a)
{
    if (!a->dpend[0])
        return;
    char v[48];
    snprintf(v, sizeof(v), "%s\x1f%d", a->dpend, a->dpend_val);
    send_set(a, "dock-set", v);
    a->dpend[0] = 0;
}

static void build_dock(struct app *a, int x, int y, int w)
{
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Dock"));
    y += ROW_H;
    if (!*kv_get(a, "config-file")) {
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("MellaGUI was started without a configuration file."));
        return;
    }
    struct widget *t0 = menu_button(a, x, y, 90, N_("Buttons"), "dock-sub", 0), *t1 = menu_button(a, x + 96, y, 90, N_("Look"), "dock-sub", 1);
    t0->on = a->dsub == 0;
    t1->on = a->dsub == 1;
    y += MENU_ROW_H + 8;
    if (a->dsub == 1) {
        add_check(a, x, y, w, N_("Show the dock"), "dock-enabled", dock_opt(a, "enabled", 1));
        y += ROW_H;
        add_check(a, x, y, w, N_("Hide it until the pointer touches the bottom edge"), "dock-autohide", dock_opt(a, "autohide", 0));
        y += ROW_H + 6;
        {
            char bg[16];
            dock_bg(a, bg, sizeof(bg));
            add(a, W_LABEL, (struct rect){ x, y, 200, ROW_H }, N_("Plate under logos"));
            static const char *const vals[3] = { "light", "dark", "none" };
            static const char *const names[3] = { N_("Light"), N_("Dark"), N_("None") };
            for (int i = 0; i < 3; i++)
                add_radio(a, x + 200 + i * ((w - 200) / 3), y, (w - 200) / 3, names[i], "dock-bg", vals[i], !strcmp(bg, vals[i]));
            y += ROW_H + 6;
        }
        for (size_t i = 0; i < sizeof(dock_opts) / sizeof(dock_opts[0]); i++) {
            const struct dock_opt *o = &dock_opts[i];
            struct widget *sl = add(a, W_SLIDER, (struct rect){ x, y, w, 26 }, o->label);
            snprintf(sl->key, sizeof(sl->key), "dk-%s", o->key);
            sl->lo = o->lo;
            sl->hi = o->hi;
            sl->step = o->step;
            sl->label_w = 200;
            sl->val = !strcmp(a->dpend, o->key) ? a->dpend_val : LM_CLAMP(dock_opt(a, o->key, o->lo), o->lo, o->hi);
            sl->unit = o->unit;
            y += 26;
        }
        y += 8;
        add_button(a, x, y, 220, N_("Restore the built-in dock"), "dock-reset")->r.h = MENU_ROW_H - 2;
        add(a, W_LABEL, (struct rect){ x, y + MENU_ROW_H + 4, w, 24 }, N_("Applied when you let go of a slider."));
        return;
    }
    char key[16];
    int n = 0;
    for (; n < DOCK_MAX; n++) {
        snprintf(key, sizeof(key), "dock-%d", n);
        if (!strchr(kv_get(a, key), 0x1f))
            break;
    }
    int pages = LM_MAX(1, (n + DOCK_ROWS - 1) / DOCK_ROWS);
    a->dpage = LM_CLAMP(a->dpage, 0, pages - 1);
    for (int i = a->dpage * DOCK_ROWS; i < LM_MIN(n, (a->dpage + 1) * DOCK_ROWS); i++) {
        snprintf(key, sizeof(key), "dock-%d", i);
        const char *v = kv_get(a, key), *us1 = strchr(v, 0x1f), *us2 = strchr(us1 + 1, 0x1f);
        char name[64], line[200];
        snprintf(name, sizeof(name), "%.*s", (int)LM_MIN((size_t)(us1 - v), sizeof(name) - 1), v);
        if (us2 && us2 > us1 + 1)
            snprintf(line, sizeof(line), "[%.*s] %s", (int)(us2 - us1 - 1), us1 + 1, us2 + 1);
        else
            snprintf(line, sizeof(line), "%s", us2 ? us2 + 1 : us1 + 1);
        struct widget *e = menu_button(a, x, y, 110, name, "dock-edit", i);
        e->on = a->dock_sel == i;
        int bx = x + w - 3 * 26;
        add(a, W_LABEL, (struct rect){ x + 118, y, bx - x - 122, MENU_ROW_H }, line);
        menu_button(a, bx, y, 24, "^", "dock-up", i);
        menu_button(a, bx + 26, y, 24, "v", "dock-down", i);
        menu_button(a, bx + 52, y, 24, "x", "dock-del", i);
        y += MENU_ROW_H;
    }
    y = 14 + ROW_H + MENU_ROW_H + 8 + DOCK_ROWS * MENU_ROW_H + 2;
    if (pages > 1) {
        menu_button(a, x, y, 24, "<", "dock-prev", 0);
        char lbl[32];
        snprintf(lbl, sizeof(lbl), "%d / %d", a->dpage + 1, pages);
        add(a, W_LABEL, (struct rect){ x + 32, y, 80, MENU_ROW_H }, lbl);
        menu_button(a, x + 100, y, 24, ">", "dock-next", 0);
    }
    y += MENU_ROW_H + 4;
    if (a->dock_sel >= n)
        a->dock_sel = -1;
    struct widget *fn = add(a, W_INPUT, (struct rect){ x, y, 120, 26 }, N_("name"));
    snprintf(fn->arg, sizeof(fn->arg), "4");
    struct widget *fi = add(a, W_INPUT, (struct rect){ x + 128, y, w - 128, 26 }, N_("icon: terminal, files, theme:firefox ... or a picture file"));
    snprintf(fi->arg, sizeof(fi->arg), "5");
    y += 30;
    struct widget *fc = add(a, W_INPUT, (struct rect){ x, y, w - 78, 26 }, N_("command"));
    snprintf(fc->arg, sizeof(fc->arg), "6");
    add_button(a, x + w - 70, y, 70, a->dock_sel >= 0 ? N_("Update") : N_("Add"), "dock-put")->r.h = 26;
    y += 32;
    const char *hint = a->dock_err[0] ? a->dock_err : n >= DOCK_MAX ? tr("The dock is full (16 buttons).") : tr("Click a name to edit it. An empty icon is guessed.");
    add(a, W_LABEL, (struct rect){ x, y - 1, w, 24 }, hint);
    y += 26;
    add_button(a, x, y, LM_MIN(w, 330), N_("Add all MellaGUI programs to the launcher"), "launcher-defaults")->r.h = MENU_ROW_H - 2;     /* (it belongs with the lists of buttons, not with the look) */
}

/* ---- Saver page: the screensaver (mellagui-matrix, started by the compositor when nothing has been touched for a while) ---------- */

/* Fine print under a page's rows: its rectangle is as high as the text wrapped to `w` needs (returns that height). */
static int add_note(struct app *a, int x, int y, int w, const char *text)
{
    int h = LM_MAX(note_lines(tr(text), w), 1) * note_line_h();
    struct widget *nt = add(a, W_NOTE, (struct rect){ x, y, w, h }, "");
    if (nt)
        nt->note = text;
    return h;
}

static void build_saver(struct app *a, int x, int y, int w)
{
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Screensaver"));
    y += ROW_H;
    add_check(a, x, y, w, N_("Start the screensaver when nobody uses the computer"), "saver", kv_int(a, "saver", 1) != 0);
    y += ROW_H;
    add_slider(a, x, y, w, N_("Starts after"), "saver-minutes", 1, 30, 1, " min");
    y += ROW_H;
    add_slider(a, x, y, w, N_("Lock after"), "saver-lock", 0, 30, 1, " min");
    y += ROW_H;
    add_slider(a, x, y, w, N_("Monitor sleeps after"), "saver-blank", 0, 30, 1, " min");
    y += ROW_H;
    const char *style = kv_get(a, "saver-style");
    add(a, W_LABEL, (struct rect){ x, y, 80, ROW_H }, N_("Style"));
    add_radio(a, x + 80, y, 170, N_("Room (3D)"), "saver-style", "room", strcmp(style, "flat") != 0);
    add_radio(a, x + 260, y, 170, N_("Flat"), "saver-style", "flat", !strcmp(style, "flat"));
    y += ROW_H;
    add_check(a, x, y, w, N_("A cat lives in the room (Tom da Cat)"), "saver-cat", kv_int(a, "saver-cat", 1) != 0);
    y += ROW_H;
    add_check(a, x, y, w, N_("A turtle swims through the room (Filip)"), "saver-turtle", kv_int(a, "saver-turtle", 1) != 0);
    y += ROW_H;
    add_check(a, x, y, w, N_("The weather outside shows behind the window"), "saver-weather", kv_int(a, "saver-weather", 1) != 0);
    y += ROW_H;
    add_check(a, x, y, w, N_("Tom da Cat meows when he looks at you (a sound)"), "saver-meow", kv_int(a, "saver-meow", 0) != 0);
    y += ROW_H + 8;
    add_button(a, x, y, 230, N_("Show it now (any key ends it)"), "saver-now");
    y += ROW_H + 10;
    add_note(a, x, y, w,
             N_("While the screensaver is on these times decide (the Security page's \"Lock after idle\" is not used). \"Starts after\" counts from the last "
             "touch, the others from when it started; 0 = never. A lock needs a password or PIN. The monitor fades out, then sleeps; any touch wakes it "
             "and is not passed on. It does not start over a full screen window."));
}

/* ---- Language page: of the texts on the screen ([language] name of mellagui.conf), a row for each folder of data/lang ----------- */

static void build_language(struct app *a, int x, int y, int w)
{
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Language"));
    y += ROW_H;
    char list[512];
    snprintf(list, sizeof(list), "%s", kv_get(a, "languages"));
    char *save = NULL;
    for (char *e = strtok_r(list, ";", &save); e; e = strtok_r(NULL, ";", &save)) {
        char *name = strchr(e, '|');
        if (!name)
            continue;
        *name++ = 0;
        add_radio(a, x, y, w, name, "language", e, !strcmp(kv_get(a, "language"), e));
        y += ROW_H;
    }
    y += 6;
    add_note(a, x, y, w, N_("The texts of the desktop and the programs change at once. What a language does not hold stays English."));
}

/* ---- Clock page: the panel's clock, the date and the calendar that a click on the clock shows (mellagui-calendar) ---------------- */

static void build_clock(struct app *a, int x, int y, int w)
{
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Clock and date"));
    y += ROW_H;
    add_radio(a, x, y, w / 2, N_("24 hour clock"), "clock-hours", "24", !strcmp(kv_get(a, "clock-hours"), "24"));
    add_radio(a, x + w / 2, y, w / 2, N_("12 hour (AM / PM)"), "clock-hours", "12", !strcmp(kv_get(a, "clock-hours"), "12"));
    y += ROW_H;
    add_check(a, x, y, w, N_("Show seconds"), "clock-seconds", kv_int(a, "clock-seconds", 0) != 0);
    y += ROW_H;
    add_check(a, x, y, w, N_("Show the date in the panel"), "clock-date", kv_int(a, "clock-date", 1) != 0);
    y += ROW_H;
    add_check(a, x, y, w, N_("Weekday before the date"), "clock-weekday", kv_int(a, "clock-weekday", 0) != 0);
    y += ROW_H;
    static const char *const fmts[4] = { "dmy", "ymd", "mdy", "long" };
    static const char *const names[4] = { "10.11.2026", "2026-11-10", "11/10/2026", "10 Nov 2026" };
    for (int i = 0; i < 4; i++)
        add_radio(a, x + (i % 2) * (w / 2), y + (i / 2) * ROW_H, w / 2, names[i], "date-format", fmts[i], !strcmp(kv_get(a, "date-format"), fmts[i]));
    y += 2 * ROW_H + 8;
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Calendar"));
    y += ROW_H;
    add_check(a, x, y, w, N_("A click on the clock shows the calendar"), "cal-enabled", kv_int(a, "cal-enabled", 1) != 0);
    y += ROW_H;
    add_radio(a, x, y, w / 2, N_("Week starts on Monday"), "cal-week-start", "mon", !strcmp(kv_get(a, "cal-week-start"), "mon"));
    add_radio(a, x + w / 2, y, w / 2, N_("... on Sunday"), "cal-week-start", "sun", !strcmp(kv_get(a, "cal-week-start"), "sun"));
    y += ROW_H;
    add_check(a, x, y, w, N_("Show week numbers"), "cal-weeks", kv_int(a, "cal-weeks", 0) != 0);
    y += ROW_H;
    add_note(a, x, y, w, N_("An event is reminded of this many minutes before it begins:"));
    y += ROW_H;
    {
        static const char *const lead[4] = { "5 min", "10 min", "30 min", "1 hour" }, *const val[4] = { "5", "10", "30", "60" };
        for (int k = 0; k < 4; k++)
            add_radio(a, x + k * w / 4, y, w / 4, lead[k], "cal-remind", val[k], !strcmp(kv_get(a, "cal-remind"), val[k]));
    }
    y += ROW_H + 6;
    add_note(a, x, y, w, N_("The calendar is mellagui-calendar, started with the desktop; another program: [commands] calendar = ... in mellagui.conf."));

}

/* "HH:MM" -> minutes after midnight rounded down to 15, def when it is not a time */
static int time_minutes(const char *t, int def)
{
    int h, m;
    return t && sscanf(t, "%d:%d", &h, &m) == 2 && h >= 0 && h < 24 && m >= 0 && m < 60 ? h * 60 + m / 15 * 15 : def;
}

static bool time_slider(const struct widget *w)
{
    return w->kind == W_SLIDER && (!strcmp(w->key, "night-from") || !strcmp(w->key, "night-to"));
}

/* Night light: a warmer display in the evening (src/nightlight.c). */
static void build_night(struct app *a, int x, int y, int w)
{
    static const char *const modes[3] = { "off", "on", "auto" };
    static const char *const names[3] = { N_("Off"), N_("On"), N_("Scheduled") };
    const char *cur = kv_get(a, "night-light");
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Night light"));
    y += ROW_H;
    for (int i = 0; i < 3; i++)
        add_radio(a, x + i * (w / 3), y, w / 3, names[i], "night-light", modes[i], !strcmp(cur, modes[i]));
    y += ROW_H + 6;
    add_slider(a, x, y, w, N_("Colour temperature"), "night-temp", 2000, 6500, 100, " K");
    y += ROW_H;
    add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("6500 K is no change; lower is warmer (less blue)."));
    y += ROW_H + 8;
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Schedule"));
    y += ROW_H;
    bool sun = kv_int(a, "night-sun", 0) != 0;
    add_radio(a, x, y, w / 2, N_("At set times"), "night-sun", "0", !sun);
    add_radio(a, x + w / 2, y, w / 2, N_("Sunset to sunrise"), "night-sun", "1", sun);
    y += ROW_H;
    char sunline[160] = "";
    if (sun) {                                                          /* "HH:MM|HH:MM|PLACE": today's sunrise and sunset and where from */
        const char *info = kv_get(a, "night-sun-info");
        if (strlen(info) > 12) {
            char place[64];
            snprintf(place, sizeof(place), "%s", info + 12);
            for (char *q = place; *q; q++)
                if (*q == '_')
                    *q = ' ';
            snprintf(sunline, sizeof(sunline), tr("Today: sunset %.5s, sunrise %.5s (%s)"), info + 6, info, place);
        } else {
            snprintf(sunline, sizeof(sunline), tr("The place is not known (or no sunset today): the times below apply."));
        }
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, sunline);
        y += ROW_H;
    }
    bool times_shown = !sun || strlen(kv_get(a, "night-sun-info")) <= 12;
    if (times_shown) {
    struct widget *f = add(a, W_SLIDER, (struct rect){ x, y, w, ROW_H }, N_("From"));
    snprintf(f->key, sizeof(f->key), "night-from");
    f->lo = 0;
    f->hi = 23 * 60 + 45;
    f->step = 15;
    f->val = time_minutes(kv_get(a, "night-from"), 21 * 60);
    y += ROW_H;
    struct widget *t = add(a, W_SLIDER, (struct rect){ x, y, w, ROW_H }, N_("Until"));
    snprintf(t->key, sizeof(t->key), "night-to");
    t->lo = 0;
    t->hi = 23 * 60 + 45;
    t->step = 15;
    t->val = time_minutes(kv_get(a, "night-to"), 6 * 60 + 30);
    y += ROW_H;
    }
    y += 6;
    add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("Used when 'Scheduled' is chosen."));
    add(a, W_LABEL, (struct rect){ x, y + ROW_H - 8, w, ROW_H }, N_("Super+Shift+N switches the night light on and off."));
}

static void dock_clear_form(struct app *a)
{
    a->input[4][0] = a->input[5][0] = a->input[6][0] = 0;
    a->dock_sel = -1;
}

static void dock_put(struct app *a)
{
    a->dock_err[0] = 0;
    char *icon_text = a->input[5];
    size_t il = strlen(icon_text);
    if (il >= 2 && icon_text[0] == '[' && icon_text[il - 1] == ']') {      /* "[theme:firefox]" as the file writes it: the brackets are not part of the icon */
        memmove(icon_text, icon_text + 1, il - 2);
        icon_text[il - 2] = 0;
    }
    const char *name = a->input[4], *icon = a->input[5], *cmd = a->input[6];
    size_t nl = strlen(name);
    if (!nl || !*cmd) {
        snprintf(a->dock_err, sizeof(a->dock_err), tr("Type a name and a command."));
        return;
    }
    if (nl >= 64 || strchr(name, '=') || name[0] == '#' || name[0] == ';' || name[0] == '[' || name[0] == ' ' || name[nl - 1] == ' ') {
        snprintf(a->dock_err, sizeof(a->dock_err), tr("Name: no '=', no leading # ; [ or spaces."));
        return;
    }
    if (icon[0] == ' ' || (*icon && icon[strlen(icon) - 1] == ' ') || strchr(icon, ']') || icon[0] == '[') {
        snprintf(a->dock_err, sizeof(a->dock_err), tr("Icon: a name, theme:NAME or a picture file."));
        return;
    }
    if (cmd[0] == ' ' || cmd[strlen(cmd) - 1] == ' ') {
        snprintf(a->dock_err, sizeof(a->dock_err), tr("Command: no space at the start or end."));
        return;
    }
    char key[16];
    for (int i = 0; i < DOCK_MAX; i++) {
        snprintf(key, sizeof(key), "dock-%d", i);
        const char *v = kv_get(a, key), *us = strchr(v, 0x1f);
        if (!us)
            break;
        if (i != a->dock_sel && strlen(name) == (size_t)(us - v) && !strncasecmp(name, v, nl)) {
            snprintf(a->dock_err, sizeof(a->dock_err), tr("There is already a button with that name."));
            return;
        }
    }
    char v[1700];
    snprintf(v, sizeof(v), "%d" MENU_US "%s" MENU_US "%s" MENU_US "%s", a->dock_sel, name, icon, cmd);
    send_set(a, "dock-put", v);
    dock_clear_form(a);
}

/* ---- Keys page: the keyboard shortcuts ([keys] of mellagui.conf), changed through the keys-* settings -------------------------- */

#define KEYS_ROWS 10

static void build_keys(struct app *a, int x, int y, int w)
{
    if (!*kv_get(a, "config-file")) {
        add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Keyboard shortcuts"));
        add(a, W_LABEL, (struct rect){ x, y + ROW_H, w, ROW_H }, N_("MellaGUI was started without a configuration file."));
        return;
    }
    int count = kv_int(a, "keys-count", 0), page = kv_int(a, "keys-page", 0);
    int pages = LM_MAX(1, (count + KEYS_ROWS - 1) / KEYS_ROWS);
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Keyboard shortcuts"));
    y += ROW_H;
    char key[16];
    for (int i = 0; i < KEYS_ROWS; i++) {
        snprintf(key, sizeof(key), "keys-row-%d", i);
        const char *v = kv_get(a, key), *us = strchr(v, 0x1f);
        if (!us)
            break;
        char combo[64];
        snprintf(combo, sizeof(combo), "%.*s", (int)LM_MIN((size_t)(us - v), sizeof(combo) - 1), v);
        struct widget *e = menu_button(a, x, y, 150, combo, "keys-edit", i);
        e->on = !strcmp(a->ksel, combo);
        add(a, W_LABEL, (struct rect){ x + 158, y, w - 158 - 28, MENU_ROW_H }, us + 1);
        menu_button(a, x + w - 24, y, 24, "x", "keys-del", i);
        y += MENU_ROW_H;
    }
    int py = 14 + ROW_H + KEYS_ROWS * MENU_ROW_H + 4;      /* the pager sits below all ten rows, the list may be shorter */
    menu_button(a, x, py, 24, "<", "keys-prev", 0);
    char lbl[32];
    snprintf(lbl, sizeof(lbl), "%d / %d", page + 1, pages);
    add(a, W_LABEL, (struct rect){ x + 32, py, 80, MENU_ROW_H }, lbl);
    menu_button(a, x + 100, py, 24, ">", "keys-next", 0);
    add_button(a, x + w - 150, py, 150, N_("Restore defaults"), "keys-reset")->r.h = MENU_ROW_H - 2;
    py += MENU_ROW_H + 6;
    const char *rec = a->recording ? tr("Press the keys...") : a->kcombo[0] ? a->kcombo : tr("Record a key...");
    struct widget *r = add(a, W_BUTTON, (struct rect){ x, py, 150, 26 }, rec);
    snprintf(r->key, sizeof(r->key), "keys-record");
    r->on = a->recording;
    struct widget *f = add(a, W_INPUT, (struct rect){ x + 158, py, w - 158 - 124, 26 }, N_("action, e.g. close"));
    snprintf(f->arg, sizeof(f->arg), "2");
    menu_button(a, x + w - 118, py, 24, "<", "keys-act-prev", 0)->r.h = 26;
    menu_button(a, x + w - 92, py, 24, ">", "keys-act-next", 0)->r.h = 26;
    add_button(a, x + w - 64, py, 64, a->ksel[0] ? N_("Update") : N_("Add"), "keys-put")->r.h = 26;
    py += 32;
    add(a, W_LABEL, (struct rect){ x, py, w, 24 },
        a->keys_err[0] ? a->keys_err : N_("Click a shortcut to change it; < > pick an action."));
}

/* The action names the keys-actions setting lists, as a cyclic walk from the word the field starts with. */
static void keys_cycle_action(struct app *a, int dir)
{
    char names[512];
    snprintf(names, sizeof(names), "%s", kv_get(a, "keys-actions"));
    char *list[40];
    int n = 0;
    for (char *t = strtok(names, " "); t && n < 40; t = strtok(NULL, " "))
        list[n++] = t;
    if (!n)
        return;
    char cur[64];
    snprintf(cur, sizeof(cur), "%.*s", (int)strcspn(a->input[2], " "), a->input[2]);
    int at = -1;
    for (int i = 0; i < n; i++)
        if (!strcmp(list[i], cur))
            at = i;
    int to = at < 0 ? (dir > 0 ? 0 : n - 1) : (at + dir + n) % n;
    bool ws = !strcmp(list[to], "workspace") || !strcmp(list[to], "move-to-workspace");
    const char *rest = a->input[2] + strcspn(a->input[2], " ");
    while (*rest == ' ')
        rest++;
    char out[300];
    if (ws)
        snprintf(out, sizeof(out), "%s %s", list[to], *rest && atoi(rest) >= 1 && atoi(rest) <= 8 ? rest : "1");
    else if (!strcmp(list[to], "exec"))
        snprintf(out, sizeof(out), "%s%s%s", list[to], *rest ? " " : "", at >= 0 && !strcmp(cur, "exec") ? rest : "");
    else
        snprintf(out, sizeof(out), "%s", list[to]);
    snprintf(a->input[2], sizeof(a->input[2]), "%s", out);
    a->keys_err[0] = 0;
}

static void colour_apply(struct app *a)
{
    uint32_t c;
    if (a->csel < 0 || !lm_theme_parse_color(a->input[3], &c)) {
        snprintf(a->col_err, sizeof(a->col_err), tr("Type a colour like #6fa8ff."));
        return;
    }
    char v[64];
    snprintf(v, sizeof(v), "%s\x1f#%06x", a->cname, (unsigned)c);
    send_set(a, "theme-set", v);
    a->col_err[0] = 0;
}

static void keys_put(struct app *a)
{
    a->keys_err[0] = 0;
    if (!a->kcombo[0] || !a->input[2][0]) {
        snprintf(a->keys_err, sizeof(a->keys_err), tr("Record a key and choose an action first."));
        return;
    }
    char word[48];
    snprintf(word, sizeof(word), "%.*s", (int)LM_MIN(strcspn(a->input[2], " "), sizeof(word) - 1), a->input[2]);
    char names[512];
    snprintf(names, sizeof(names), " %s ", kv_get(a, "keys-actions"));
    char pat[52];
    snprintf(pat, sizeof(pat), " %s ", word);
    if (!strstr(names, pat)) {
        snprintf(a->keys_err, sizeof(a->keys_err), tr("Unknown action '%s'. Use < > to pick one."), word);
        return;
    }
    const char *arg = a->input[2] + strlen(word);
    while (*arg == ' ')
        arg++;
    bool ws = !strcmp(word, "workspace") || !strcmp(word, "move-to-workspace"), ex = !strcmp(word, "exec");
    if ((ws && !(atoi(arg) >= 1 && atoi(arg) <= 8)) || (ex && !*arg) || (!ws && !ex && *arg) || strlen(a->input[2]) > 250) {
        snprintf(a->keys_err, sizeof(a->keys_err), ws ? tr("workspace needs a number 1..8.") : ex ? tr("exec needs a command.") : tr("That action takes no argument."));
        return;
    }
    if (a->ksel[0] && strcmp(a->ksel, a->kcombo))                    /* moved to another key: the old one goes */
        send_set(a, "keys-del", a->ksel);
    char v[400];
    snprintf(v, sizeof(v), "%s\x1f%s", a->kcombo, a->input[2]);
    send_set(a, "keys-set", v);
    a->kcombo[0] = a->ksel[0] = a->input[2][0] = 0;
}

/* ---- Colours page: the palette ([theme] of mellagui.conf), changed through the theme-* settings ------------------------------- */

#define COLS_ROWS 8
#define MAX_COLOURS 160

struct colour { char name[32]; unsigned value; bool changed; };

static int colour_list(const struct app *a, struct colour *out, int max)
{
    char text[VALUE_MAX];
    snprintf(text, sizeof(text), "%s", kv_get(a, "theme-colors"));
    int n = 0;
    for (char *t = strtok(text, " "); t && n < max; t = strtok(NULL, " ")) {
        char *eq = strchr(t, '=');
        if (!eq || eq[1] != '#')
            continue;
        *eq = 0;
        snprintf(out[n].name, sizeof(out[n].name), "%s", t);
        out[n].value = (unsigned)strtoul(eq + 2, NULL, 16);
        out[n].changed = strchr(eq, '*') != NULL;
        n++;
    }
    return n;
}

/* The themes the compositor offers (theme-list: "colorful* graphite light ...", * = in use). */
#define MAX_THEMES 24
#define THEMES_SHOWN 5
#define THEME_ROW_H (MENU_ROW_H + 6)
struct theme_entry { char name[LM_THEME_NAME_MAX]; bool active; };

static int theme_names(const struct app *a, struct theme_entry *out, int max)
{
    char text[VALUE_MAX];
    snprintf(text, sizeof(text), "%s", kv_get(a, "theme-list"));
    int n = 0;
    for (char *t = strtok(text, " "); t && n < max; t = strtok(NULL, " ")) {
        size_t len = strlen(t);
        out[n].active = len && t[len - 1] == '*';
        if (out[n].active)
            t[len - 1] = 0;
        snprintf(out[n].name, sizeof(out[n].name), "%s", t);
        n++;
    }
    return n;
}

static void colour_set_hex(struct app *a)
{
    snprintf(a->input[3], sizeof(a->input[3]), "#%02x%02x%02x", a->cr, a->cg, a->cb);
}

static void build_colours(struct app *a, int x, int y, int w)
{
    if (!*kv_get(a, "config-file")) {
        add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Colours"));
        add(a, W_LABEL, (struct rect){ x, y + ROW_H, w, ROW_H }, N_("MellaGUI was started without a configuration file."));
        return;
    }
    struct colour cols[MAX_COLOURS];
    int n = colour_list(a, cols, MAX_COLOURS), pages = LM_MAX(1, (n + COLS_ROWS - 1) / COLS_ROWS);
    a->cpage = LM_CLAMP(a->cpage, 0, pages - 1);
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Colours"));
    y += ROW_H;
    struct theme_entry th[MAX_THEMES];
    int nth = theme_names(a, th, MAX_THEMES);
    if (nth > 0) {                                  /* the theme: a name picks a whole palette; the colours below are tweaks on top of it */
        a->tpage = LM_CLAMP(a->tpage, 0, (nth - 1) / THEMES_SHOWN);
        add(a, W_LABEL, (struct rect){ x, y, 56, MENU_ROW_H }, N_("Theme"));
        int bx = x + 60, bw = LM_MIN(104, (w - 60 - (nth > THEMES_SHOWN ? 60 : 0)) / THEMES_SHOWN - 4);
        if (nth > THEMES_SHOWN)
            menu_button(a, bx, y, 24, "<", "th-prev", 0);
        if (nth > THEMES_SHOWN)
            bx += 28;
        for (int i = a->tpage * THEMES_SHOWN; i < LM_MIN(nth, (a->tpage + 1) * THEMES_SHOWN); i++, bx += bw + 4) {
            struct widget *b = menu_button(a, bx, y, bw, th[i].name, "theme-use", i);
            b->on = th[i].active;
        }
        if (nth > THEMES_SHOWN)
            menu_button(a, bx, y, 24, ">", "th-next", 0);
        y += THEME_ROW_H;
    }
    for (int i = a->cpage * COLS_ROWS; i < LM_MIN(n, (a->cpage + 1) * COLS_ROWS); i++) {
        struct widget *sw = add(a, W_SWATCH, (struct rect){ x, y + 2, 22, MENU_ROW_H - 4 }, "");
        sw->val = (int)cols[i].value;
        struct widget *e = menu_button(a, x + 30, y, 170, cols[i].name, "col-edit", i);
        e->on = a->csel == i;
        char hex[16];
        snprintf(hex, sizeof(hex), "#%06x%s", cols[i].value, cols[i].changed ? " *" : "");
        add(a, W_LABEL, (struct rect){ x + 208, y, 100, MENU_ROW_H }, hex);
        y += MENU_ROW_H;
    }
    y = 14 + ROW_H + (nth > 0 ? THEME_ROW_H : 0) + COLS_ROWS * MENU_ROW_H + 4;
    menu_button(a, x, y, 24, "<", "col-prev", 0);
    char lbl[32];
    snprintf(lbl, sizeof(lbl), "%d / %d", a->cpage + 1, pages);
    add(a, W_LABEL, (struct rect){ x + 32, y, 80, MENU_ROW_H }, lbl);
    menu_button(a, x + 100, y, 24, ">", "col-next", 0);
    add_button(a, x + w - 150, y, 150, N_("Restore defaults"), "col-reset")->r.h = MENU_ROW_H - 2;
    y += MENU_ROW_H + 6;
    if (a->csel < 0 || a->csel >= n) {
        add(a, W_LABEL, (struct rect){ x, y, w, 24 }, N_("Click a colour to change it."));
        return;
    }
    struct widget *pv = add(a, W_SWATCH, (struct rect){ x, y, 26, 26 }, "");
    pv->val = (a->cr << 16) | (a->cg << 8) | a->cb;
    struct widget *hx = add(a, W_INPUT, (struct rect){ x + 34, y, 100, 26 }, "#rrggbb");
    snprintf(hx->arg, sizeof(hx->arg), "3");
    add_button(a, x + 142, y, 64, N_("Apply"), "col-apply")->r.h = 26;
    add_button(a, x + 212, y, 120, N_("Built-in"), "col-default")->r.h = 26;
    add(a, W_LABEL, (struct rect){ x + 340, y + 2, w - 340, 24 }, a->cname);
    y += 30;
    static const char *const chan[3] = { N_("Red"), N_("Green"), N_("Blue") }, *const ckey[3] = { "col-r", "col-g", "col-b" };
    const int *val[3] = { &a->cr, &a->cg, &a->cb };
    for (int i = 0; i < 3; i++) {
        add_slider(a, x, y, w, chan[i], ckey[i], 0, 255, 1, "");
        a->wd[a->nw - 1].val = *val[i];
        a->wd[a->nw - 1].r.h = 22;
        y += 22;
    }
    if (a->col_err[0])
        add(a, W_LABEL, (struct rect){ x, y, w, 22 }, a->col_err);
}

/* ---- Sizes page: window frames, panel, menu, gadgets ([windows] [panel] [gadgets] [notifications]), through the metrics-* settings ---- */

#define METRIC_ROWS 8
#define MAX_METRICS 40

struct metric { char name[48]; int value, lo, hi, def; };

static int metric_list(const struct app *a, struct metric *out, int max)
{
    char text[VALUE_MAX];
    snprintf(text, sizeof(text), "%s", kv_get(a, "metrics"));
    int n = 0;
    for (char *t = strtok(text, " "); t && n < max; t = strtok(NULL, " ")) {
        char *eq = strchr(t, '=');
        if (!eq)
            continue;
        *eq = 0;
        snprintf(out[n].name, sizeof(out[n].name), "%s", t);
        if (sscanf(eq + 1, "%d:%d:%d:%d", &out[n].value, &out[n].lo, &out[n].hi, &out[n].def) == 4)
            n++;
    }
    return n;
}

/* A size by its "section.name": its index in the `metrics` setting (or -1) and its value (the pending one while the slider is held). */
static int named_metric(const struct app *a, const char *name, int *value, int *lo, int *hi)
{
    struct metric m[MAX_METRICS];
    int n = metric_list(a, m, MAX_METRICS);
    for (int i = 0; i < n; i++)
        if (!strcmp(m[i].name, name)) {
            *value = a->mpend == i ? a->mpend_val : m[i].value;
            *lo = m[i].lo;
            *hi = m[i].hi;
            return i;
        }
    return -1;
}

/* The [windows] double-click-ms size. */
static int dblclick_metric(const struct app *a, int *value, int *lo, int *hi)
{
    return named_metric(a, "windows.double-click-ms", value, lo, hi);
}

/* ---- Theme page, second part: the shape and the colours of the buttons (dock, launcher, the programs' coloured buttons) ---- */

static void build_buttons(struct app *a, int x, int y, int w)
{
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Buttons"));
    y += ROW_H;
    int round = 100, lo = 0, hi = 100;
    bool have = *kv_get(a, "config-file") && named_metric(a, "windows.button-roundness", &round, &lo, &hi) >= 0;
    if (!have) {
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("MellaGUI was started without a configuration file."));
        return;
    }
    add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("Dock, launcher and the programs' buttons."));
    y += ROW_H + 2;
    const uint32_t sample[7] = { lm_theme.icon_files, lm_theme.icon_editor, lm_theme.icon_images, lm_theme.icon_camera, lm_theme.icon_code, lm_theme.icon_bell, lm_theme.icon_launcher };
    for (int i = 0; i < 7; i++) {                                   /* a preview in the shape and the colours that are set */
        struct widget *p = add(a, W_SWATCH, (struct rect){ x + i * 54, y, 44, 44 }, "");
        p->val = (int)sample[i];
        snprintf(p->arg, sizeof(p->arg), "r%d", round);
    }
    y += 52;
    struct widget *sl = add(a, W_SLIDER, (struct rect){ x, y, w, ROW_H }, N_("Roundness"));
    snprintf(sl->key, sizeof(sl->key), "roundness");
    sl->lo = lo;
    sl->hi = hi;
    sl->step = 5;
    sl->unit = " %";
    sl->val = round;
    y += ROW_H + 6;
    const char *mode = kv_get(a, "theme-buttons");
    add(a, W_LABEL, (struct rect){ x, y, 80, ROW_H }, N_("Colours"));
    add_radio(a, x + 80, y, 120, N_("Colourful"), "theme-buttons", "colourful", !strcmp(mode, "colourful") || !*mode);
    add_radio(a, x + 210, y, 130, N_("One colour"), "theme-buttons", "accent", !strcmp(mode, "accent"));
    add_radio(a, x + 350, y, 90, N_("Grey"), "theme-buttons", "grey", !strcmp(mode, "grey"));
    y += ROW_H + 4;
    struct colour cols[MAX_COLOURS];
    int n = colour_list(a, cols, MAX_COLOURS);
    for (int i = 0; i < n; i++)
        if (!strcmp(cols[i].name, "button-accent")) {
            struct widget *sw = add(a, W_SWATCH, (struct rect){ x + 80, y + 2, 22, ROW_H - 4 }, "");
            sw->val = (int)cols[i].value;
            char hex[40];
            snprintf(hex, sizeof(hex), "#%06x%s", cols[i].value, cols[i].changed ? " *" : "");
            add(a, W_LABEL, (struct rect){ x + 110, y, 90, ROW_H }, hex);
            add_button(a, x + 210, y, 230, N_("Choose the one colour..."), "theme-accent");
            add(a, W_LABEL, (struct rect){ x, y, 80, ROW_H }, N_("Accent"));
            break;
        }
    y += ROW_H + 8;
    add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("One colour keeps each button's lightness."));
    y += ROW_H + 8;
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Top panel"));
    y += ROW_H;
    add_button(a, x, y, 150, N_("Default order"), "panel-reset");
}

/* ---- the Font part of the Themes page ------------------------------------------------------------------------------------ */

#define FONTS_MAX 64
#define FONTS_ROWS 4

static char g_fonts[FONTS_MAX][LM_FONT_PATH_MAX];       /* the monospace fonts found, looked for once (-1 = not yet) */
static int g_nfonts = -1;

static void font_label(const char *path, char *out, size_t n)
{
    if (!strcmp(path, "bitmap")) {
        snprintf(out, n, tr("the built-in pixel font"));
        return;
    }
    const char *b = strrchr(path, '/');
    snprintf(out, n, "%s", b ? b + 1 : path);
    size_t len = strlen(out);
    if (len > 4 && !strcasecmp(out + len - 4, ".ttf"))
        out[len - 4] = 0;
}

static void build_font(struct app *a, int x, int y, int w)
{
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Font"));
    y += ROW_H;
    if (!*kv_get(a, "config-file")) {
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("MellaGUI was started without a configuration file."));
        return;
    }
    if (g_nfonts < 0)
        g_nfonts = lm_font_list(g_fonts, FONTS_MAX);
    char name[48], line[64];
    font_label(kv_get(a, "font-name"), name, sizeof(name));
    snprintf(line, sizeof(line), tr("In use: %.50s"), name);
    add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, line);
    y += ROW_H;
    add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, "AaBbCc ÕÄÖÜ õäöü Šš Žž 0123456789 {}[]");
    y += ROW_H + 4;
    if (!strcmp(kv_get(a, "font-locked"), "1")) {
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("MELLAGUI_FONT is set: it decides, not this page."));
        y += ROW_H;
    }
    const char *cur = kv_get(a, "font-file");
    add_radio(a, x, y, 130, N_("Automatic"), "font-pick", "auto", !strcmp(cur, "auto") || !*cur);
    add_radio(a, x + 140, y, 200, N_("Built-in pixel font"), "font-pick", "bitmap", !strcmp(cur, "bitmap"));
    y += ROW_H + 4;
    const char *ui = kv_get(a, "font-ui");
    add(a, W_LABEL, (struct rect){ x, y, 70, ROW_H }, N_("Labels"));
    add_radio(a, x + 70, y, 150, N_("Proportional"), "font-ui", "auto", strcmp(ui, "mono") != 0);
    add_radio(a, x + 230, y, 140, N_("Monospace"), "font-ui", "mono", !strcmp(ui, "mono"));
    y += ROW_H + 4;
    int pages = LM_MAX(1, (g_nfonts + FONTS_ROWS - 1) / FONTS_ROWS);
    a->fpage = LM_CLAMP(a->fpage, 0, pages - 1);
    if (g_nfonts == 0) {
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("No monospace TrueType font is installed."));
        y += ROW_H;
    }
    for (int i = a->fpage * FONTS_ROWS; i < LM_MIN(g_nfonts, (a->fpage + 1) * FONTS_ROWS); i++, y += ROW_H) {
        char idx[16];
        snprintf(idx, sizeof(idx), "#%d", i);
        font_label(g_fonts[i], name, sizeof(name));
        add_radio(a, x, y, LM_MIN(w, 340), name, "font-pick", idx, !strcmp(cur, g_fonts[i]));
    }
    if (pages > 1) {
        y += 4;
        add_button(a, x, y, 40, "<", "font-prev");
        add_button(a, x + 48, y, 40, ">", "font-next");
        snprintf(line, sizeof(line), tr("%d-%d of %d"), a->fpage * FONTS_ROWS + 1, LM_MIN(g_nfonts, (a->fpage + 1) * FONTS_ROWS), g_nfonts);
        add(a, W_LABEL, (struct rect){ x + 100, y, w - 100, ROW_H }, line);
    }
    y += pages > 1 ? ROW_H + 8 : 8;
    if (*kv_get(a, "scale")) {                               /* the size of the text = the scale of the shell (Display > Scale): every layout is in pixels around the line */
        int sc = atoi(kv_get(a, "scale"));
        static const int steps[] = { 100, 125, 150, 200 };
        add(a, W_LABEL, (struct rect){ x, y, 70, ROW_H }, N_("Size"));
        for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
            char nm[8], lab[16];
            snprintf(nm, sizeof(nm), "%d", steps[i]);
            snprintf(lab, sizeof(lab), "%d %%", steps[i]);
            add_radio(a, x + 70 + (int)i * 90, y, 86, lab, "scale", nm, sc == steps[i]);
        }
    }
}


static void metric_flush(struct app *a)
{
    dock_flush(a);
    if (a->mpend < 0)
        return;
    struct metric m[MAX_METRICS];
    int n = metric_list(a, m, MAX_METRICS);
    if (a->mpend < n) {
        char v[96];
        snprintf(v, sizeof(v), "%s\x1f%d", m[a->mpend].name, a->mpend_val);
        send_set(a, "metrics-set", v);
    }
    a->mpend = -1;
}

static void build_sizes(struct app *a, int x, int y, int w)
{
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Sizes in pixels"));
    y += ROW_H;
    if (!*kv_get(a, "config-file")) {
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("MellaGUI was started without a configuration file."));
        return;
    }
    struct metric m[MAX_METRICS];
    int n = metric_list(a, m, MAX_METRICS), pages = LM_MAX(1, (n + METRIC_ROWS - 1) / METRIC_ROWS);
    a->mpage = LM_CLAMP(a->mpage, 0, pages - 1);
    for (int i = a->mpage * METRIC_ROWS; i < LM_MIN(n, (a->mpage + 1) * METRIC_ROWS); i++) {
        struct widget *sl = add(a, W_SLIDER, (struct rect){ x, y, w, 26 }, m[i].name);
        snprintf(sl->key, sizeof(sl->key), "met-%d", i);
        sl->lo = m[i].lo;
        sl->hi = m[i].hi;
        sl->step = 1;
        sl->label_w = 200;
        int v = a->mpend == i ? a->mpend_val : m[i].value;
        sl->val = v;
        sl->unit = v != m[i].def ? " *" : "";
        y += 26;
    }
    y = 14 + ROW_H + METRIC_ROWS * 26 + 4;
    menu_button(a, x, y, 24, "<", "met-prev", 0);
    char lbl[32];
    snprintf(lbl, sizeof(lbl), "%d / %d", a->mpage + 1, pages);
    add(a, W_LABEL, (struct rect){ x + 32, y, 80, MENU_ROW_H }, lbl);
    menu_button(a, x + 100, y, 24, ">", "met-next", 0);
    add_button(a, x + w - 150, y, 150, N_("Restore defaults"), "met-reset")->r.h = MENU_ROW_H - 2;
    y += MENU_ROW_H + 6;
    add(a, W_LABEL, (struct rect){ x, y, w, 24 }, N_("Applied when you let go. * = not the built-in size."));
}

static void build_sound_output(struct app *a, int x, int y, int w)
{
    struct entry ents[8];
    int shown;
    const char *cur;
    /* 1. the sound card's output (PipeWire card profile): analog, HDMI, S/PDIF - this is how HDMI audio is chosen */
    shown = pick_entries(kv_get(a, "audio-profiles"), 3, ents);
    if (shown) {
        add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Output device (HDMI, analog ...)"));
        y += ROW_H;
        cur = kv_get(a, "audio-profile");
        for (int i = 0; i < shown; i++) {
            add_radio(a, x, y, w, ents[i].desc, "audio-profile", ents[i].name, !strcmp(cur, ents[i].name));
            y += ROW_H;
        }
        y += 6;
    }
    /* 2. the sound server's default output for applications */
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Applications (PulseAudio / PipeWire)"));
    y += ROW_H;
    cur = kv_get(a, "sink");
    shown = pick_entries(kv_get(a, "sinks"), 2, ents);
    for (int i = 0; i < shown; i++) {
        add_radio(a, x, y, w, *ents[i].desc ? ents[i].desc : ents[i].name, "sink", ents[i].name, !strcmp(cur, ents[i].name));
        y += ROW_H;
    }
    if (!shown) {
        const char *why = kv_get(a, "sinks-status");
        if (!strcmp(why, "missing-tools")) {
            add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("Neither pactl nor wpctl is installed."));
            add(a, W_LABEL, (struct rect){ x, y + ROW_H, w, ROW_H }, "sudo apt install pulseaudio-utils");
            y += 2 * ROW_H;
        } else if (!strcmp(why, "no-server")) {
            add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("No sound server answers. Start it with:"));
            add(a, W_LABEL, (struct rect){ x, y + ROW_H, w, ROW_H }, "systemctl --user enable --now pipewire");
            add(a, W_LABEL, (struct rect){ x, y + 2 * ROW_H, w, ROW_H }, "pipewire-pulse wireplumber");
            y += 3 * ROW_H;
        } else {
            add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("Looking for a sound server..."));
            y += ROW_H;
        }
    }
    y += 6;
    /* 3. MellaGUI's own beeps (ALSA device) */
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("MellaGUI's own beeps (ALSA)"));
    y += ROW_H;
    cur = kv_get(a, "audio-out");
    shown = pick_entries(kv_get(a, "audio-outs"), 4, ents);
    for (int i = 0; i < shown; i++) {
        add_radio(a, x, y, w, ents[i].desc, "audio-out", ents[i].name, !strcmp(cur, ents[i].name));
        y += ROW_H;
    }
    /* 4. the start-up chime */
    y += 4;
    add_check(a, x, y, w - 110, N_("Play the start-up chime"), "startup-sound", kv_int(a, "startup-sound", 1) != 0);
    struct widget *pl = add_button(a, x + w - 100, y + 2, 84, N_("Play now"), "startup-sound-play");
    pl->r.h = ROW_H - 6;
    /* 5. the equalizer: a program of its own (ten bands and presets for all the sound of the computer) */
    y += ROW_H + 8;
    struct widget *eqb = add(a, W_BUTTON, (struct rect){ x, y, 260, ROW_H - 4 }, N_("Equalizer..."));
    snprintf(eqb->key, sizeof(eqb->key), "launch");
    snprintf(eqb->arg, sizeof(eqb->arg), "mellagui-equalizer");
}

/* The microphone: which input applications record from, its level and mute. */
static void build_sound_mic(struct app *a, int x, int y, int w)
{
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Microphone"));
    y += ROW_H;
    struct entry ents[8];
    int shown = pick_entries(kv_get(a, "sources"), 2, ents);
    if (!shown) {
        const char *why = kv_get(a, "sinks-status");
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, !strcmp(why, "ok") ? N_("No microphone found.") : N_("No sound server answers (see the Output part)."));
        return;
    }
    const char *cur = kv_get(a, "source");
    for (int i = 0; i < shown; i++) {
        add_radio(a, x, y, w, *ents[i].desc ? ents[i].desc : ents[i].name, "source", ents[i].name, !strcmp(cur, ents[i].name));
        y += ROW_H;
    }
    y += 6;
    add_slider(a, x, y, w, N_("Input level"), "source-volume", 0, 100, 5, " %");
    y += ROW_H;
    add_check(a, x, y, w, N_("Muted"), "source-mute", kv_int(a, "source-mute", 0) != 0);
}

static void build_sound(struct app *a, int x, int y, int w)
{
    static const char *const names[2] = { N_("Output"), N_("Microphone") };
    if (a->sound_tab == 1)
        build_sound_mic(a, x, y, w);
    else
        build_sound_output(a, x, y, w);
    build_part_tabs(a, x, y, w, "sound-tab", names, 2, a->sound_tab);
}

static void attach_help(struct app *a, int px, int pw);

static void build_input(struct app *a, int x, int y, int w)
{
    static const char *const names[2] = { N_("Keyboard"), N_("Pointer") };
    if (a->input_tab == 1)
        build_pointer(a, x, y, w);
    else
        build_keyboard(a, x, y, w);
    build_part_tabs(a, x, y, w, "input-tab", names, 2, a->input_tab);
}

static void build_theme(struct app *a, int x, int y, int w)
{
    static const char *const names[4] = { N_("Font"), N_("Colours"), N_("Buttons"), N_("Sizes") };  /* Font (part 3) stands first: the others keep their places */
    if (a->theme_tab == 3)
        build_font(a, x, y, w);
    else if (a->theme_tab == 2)
        build_sizes(a, x, y, w);
    else if (a->theme_tab == 1)
        build_buttons(a, x, y, w);
    else
        build_colours(a, x, y, w);
    build_part_tabs(a, x, y, w, "theme-tab", names, 4, (a->theme_tab + 1) % 4);
}

/* Assistant: whether programs may ask Claude, and the key they ask with. Plain files of the user's own (aiconf.h): the programs read them
 * themselves, the compositor never sees the key. */
static void build_printers(struct app *a, int x, int y, int w);
static void build_user(struct app *a, int x, int y, int w);
static void build_assistant(struct app *a, int x, int y, int w)
{
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Assistant (Claude)"));
    y += ROW_H;
    add_check(a, x, y, w, N_("Let programs ask Claude"), "ai-enabled", aiconf_enabled());
    y += ROW_H;
    bool key = aiconf_key_there();
    add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, key ? N_("An API key is saved.") : N_("No API key yet: nothing can ask without one."));
    y += ROW_H + 8;
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("API key"));
    y += ROW_H;
    add_pass(a, x, y, w, key ? N_("New key (replaces it)") : N_("API key"), 3);
    y += ROW_H + 4;
    add_button(a, x, y, 110, N_("Save key"), "ai-save");
    if (key)
        add_button(a, x + 120, y, 130, N_("Remove key"), "ai-forget");
    y += ROW_H + 2;
    if (a->ai_msg[0]) {
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, a->ai_msg);
        y += ROW_H;
    }
    y += 8;
    add_note(a, x, y, w,
             N_("The key is made at platform.claude.com/settings/keys (it is not a Claude subscription). It is kept in a file only you can read, "
             "~/.config/mellagui/anthropic-key. The switch is in ~/.config/mellagui/ai.conf. Nothing is sent while the switch is off. When it is on, a "
             "program asks only for what you choose in it. The Server program (its Assistant page, the Explain button of the Logs) shows exactly what would "
             "be sent and waits for Send, addresses and names blotted out. A game you play against Claude sends the position and the moves by itself."));
}

#define TAB_TOP 12
#define TAB_PITCH 32                                            /* tabs are always this far apart: a list that does not fit scrolls */
#define TAB_END 8

/* The scroll bar of the list of tabs: the whole height of the window, at the right edge of the list; it is there only while the tabs do not fit. */
static struct wlsbar side_bar(const struct app *a)
{
    return (struct wlsbar){ SIDE_W - wlsbar_w(), 0, wlsbar_w(), a->win.bh, TAB_TOP + N_PAGES * TAB_PITCH + TAB_END, a->win.bh, a->side_top };
}

static void side_clamp(struct app *a)
{
    struct wlsbar b = side_bar(a);
    a->side_top = LM_CLAMP(a->side_top, 0, LM_MAX(b.n - b.vis, 0));
}

static void build(struct app *a)
{
    a->nw = 0;
    side_clamp(a);
    int pitch = TAB_PITCH;
    struct wlsbar sbar = side_bar(a);
    int tab_w = wlsbar_on(&sbar) ? SIDE_W - 8 - wlsbar_w() - 2 : SIDE_W - 16;
    int order[N_PAGES];                                                 /* the list at the left is in alphabetical order (the page numbers stay what they are) */
    for (int i = 0; i < N_PAGES; i++) {
        int k = i;
        while (k > 0 && strcasecmp(tr(PAGE_NAMES[order[k - 1]]), tr(PAGE_NAMES[i])) > 0) {
            order[k] = order[k - 1];
            k--;
        }
        order[k] = i;
    }
    for (int i = 0; i < N_PAGES; i++) {
        struct widget *t = add(a, W_TAB, (struct rect){ 8, TAB_TOP + i * pitch - a->side_top, tab_w, pitch - 4 }, PAGE_NAMES[order[i]]);
        snprintf(t->key, sizeof(t->key), "page");
        snprintf(t->arg, sizeof(t->arg), "%d", order[i]);
        t->on = (int)a->page == order[i];
    }
    int x = SIDE_W + 20, y = 14, w = a->win.bw - x - 20;
    if (w < 200)
        w = 200;
    switch (a->page) {
    case PAGE_INPUT: build_input(a, x, y, w); break;
    case PAGE_ACCESS: build_access(a, x, y, w); break;
    case PAGE_DISPLAY: build_display(a, x, y, w); break;
    case PAGE_SOUND: build_sound(a, x, y, w); break;
    case PAGE_SECURITY: build_security(a, x, y, w); break;
    case PAGE_SAVER: build_saver(a, x, y, w); break;
    case PAGE_CONFIG: build_config(a, x, y, w); break;
    case PAGE_KEYS: build_keys(a, x, y, w); break;
    case PAGE_COLOURS: build_theme(a, x, y, w); break;
    case PAGE_DOCK: build_dock(a, x, y, w); break;
    case PAGE_CLOCK: build_clock(a, x, y, w); break;
    case PAGE_NIGHT: build_night(a, x, y, w); break;
    case PAGE_AI: build_assistant(a, x, y, w); break;
    case PAGE_PRINTERS: build_printers(a, x, y, w); break;
    case PAGE_USER: build_user(a, x, y, w); break;
    case PAGE_WS: build_workspaces(a, x, y, w); break;
    case PAGE_LANG: build_language(a, x, y, w); break;
    default: build_desktop(a, x, y, w); break;
    }
    attach_help(a, x, w);
    if (a->focus >= a->nw)
        a->focus = -1;
}

static bool focusable(const struct widget *w)
{
    return w->kind != W_LABEL && w->kind != W_HEADING;
}

/* The track of a slider: label on the left, value text on the right. */
static struct rect slider_track(const struct widget *w)
{
    int label_w = w->label_w ? w->label_w : 150, value_w = 70;
    return (struct rect){ w->r.x + label_w, w->r.y + w->r.h / 2 - 3, LM_MAX(w->r.w - label_w - value_w, 40), 6 };
}

static int widget_at(const struct app *a, double x, double y)
{
    for (int i = a->nw - 1; i >= 0; i--) {
        const struct widget *w = &a->wd[i];
        if (focusable(w) && x >= w->r.x && x < w->r.x + w->r.w && y >= w->r.y && y < w->r.y + w->r.h)
            return i;
    }
    return -1;
}

/* ---- help: the small "?" circle at the end of a setting opens a modal card ------------------------------------------------------- */

static void fill(struct app *a, struct rect r, uint32_t color);
static void draw_text(struct app *a, int x, int y, const char *s, uint32_t color, int max_w);

#define HELP_D 18                                       /* diameter of the circle */
#define HELP_LINES 80
#define HELP_COLS 180

/* The key under which a widget's help is kept ("@Heading" for a heading), or false for a widget that has none. */
static bool help_key(const struct widget *w, char *key, size_t n, const char **arg)
{
    *arg = NULL;
    switch (w->kind) {
    case W_HEADING:
        if (!strncmp(w->text, tr("Current resolution: %d x %d"), strcspn(tr("Current resolution: %d x %d"), "%")) || !strcmp(w->text, tr("Resolution")))
            snprintf(key, n, "@Resolution");
        else
            snprintf(key, n, "@%.62s", w->text);
        return true;
    case W_CHECK:
    case W_SLIDER:
    case W_RADIO:
    case W_FIELD:
        if (!strcmp(w->key, "layout-enable") || !strcmp(w->key, "layout"))          /* the layouts' rows have their own buttons at the end: the heading explains them */
            return false;
        if (!strncmp(w->key, "workspace-name-", 15) && strcmp(w->key, "workspace-name-2"))    /* one "?" for all the names, at the end of the first line */
            return false;
        snprintf(key, n, "%s", w->key);
        *arg = w->arg;
        return w->key[0] != 0;
    case W_PASS:
        snprintf(key, n, "%s", w->key);
        *arg = w->arg;
        return true;
    default:
        return false;
    }
}

/* Does something have a help text: a table entry, or one of the Sizes sliders ("met-N")? */
static bool help_exists(const char *key, const char *arg)
{
    if (!strcmp(key, "@Resolution"))
        key = "resolution";
    return settings_help_known(key, arg) || !strncmp(key, "met-", 4);
}

/* Fills the modal's title and text for `key` (a Sizes slider gets its text from the sizes table). */
static void help_open(struct app *a, const char *key, const char *arg)
{
    const char *title = NULL, *text = NULL;
    if (!strncmp(key, "met-", 4)) {
        struct metric m[MAX_METRICS];
        int n = metric_list(a, m, MAX_METRICS), i = atoi(key + 4);
        if (i >= 0 && i < n) {
            char sec[32], nm[48];
            const char *dot = strchr(m[i].name, '.');
            if (dot) {
                snprintf(sec, sizeof(sec), "%.*s", (int)LM_MIN((size_t)(dot - m[i].name), sizeof(sec) - 1), m[i].name);
                snprintf(nm, sizeof(nm), "%s", dot + 1);
                const char *what = lm_metrics_what(sec, nm);
                snprintf(a->help_title, sizeof(a->help_title), "%s", m[i].name);
                snprintf(a->help_text, sizeof(a->help_text),
                         tr("%s%s.\nBuilt-in size: %d pixels; allowed: %d to %d.\nThe size is sent when you let go of the slider and the shell follows at once. "
                         "A * after the value marks a size that is not the built-in one; 'Restore defaults' brings all of them back."),
                         what && *what ? tr("Size of the ") : "", what && *what ? what : tr("A size of the shell"), m[i].def, m[i].lo, m[i].hi);
                a->help_scroll = 0;
                a->win.redraw = true;
                return;
            }
        }
    }
    if (!strcmp(key, "@Resolution"))
        key = "resolution";
    if (!settings_help(key, arg, &title, &text)) {
        title = tr("No help");
        text = tr("There is no help text for this one yet.");
    }
    snprintf(a->help_title, sizeof(a->help_title), "%s", tr(title));
    snprintf(a->help_text, sizeof(a->help_text), "%s", tr(text));
    a->help_scroll = 0;
    a->win.redraw = true;
}

static void help_close(struct app *a)
{
    a->help_title[0] = 0;
    a->win.redraw = true;
}

/* After the page is built: a "?" at the end of every setting row (and after a heading's text), the row's own widgets made shorter to make room. */
static void attach_help(struct app *a, int px, int pw)
{
    int n0 = a->nw;
    char seen[24][80];
    int nseen = 0;
    for (int i = 0; i < n0; i++) {
        const struct widget *w = &a->wd[i];
        char key[64];
        const char *arg;
        if (!help_key(w, key, sizeof(key), &arg) || !help_exists(key, arg))
            continue;
        char id[80];                                            /* one circle for a group of radios; the lock's three fields have three */
        snprintf(id, sizeof(id), "%s|%s", key, w->kind == W_PASS || w->kind == W_SLIDER ? (arg ? arg : "") : "");
        bool dup = false;
        for (int k = 0; k < nseen; k++)
            if (!strcmp(seen[k], id))
                dup = true;
        if (dup)
            continue;
        if (nseen < 24)
            snprintf(seen[nseen++], sizeof(seen[0]), "%s", id);
        struct rect hr;
        if (w->kind == W_HEADING) {
            int tw = LM_MIN(lm_font_text_width_bold(tr(w->text)), w->label_w > 0 ? w->label_w : 1 << 20) + 10;
            hr = (struct rect){ w->r.x + LM_MIN(tw, w->r.w - HELP_D - 2), w->r.y + (w->r.h - HELP_D) / 2 - 1, HELP_D, HELP_D };
        } else {
            hr = (struct rect){ px + pw - HELP_D - 2, w->r.y + (w->r.h - HELP_D) / 2, HELP_D, HELP_D };
            for (int j = 0; j < n0; j++) {                      /* what lies in that row ends before the circle */
                struct widget *o = &a->wd[j];
                if (o->kind == W_TAB || o->kind == W_BUTTON || o->r.y + o->r.h <= w->r.y || o->r.y >= w->r.y + w->r.h)
                    continue;
                if (o->r.x + o->r.w > hr.x - 6)
                    o->r.w = LM_MAX(hr.x - 6 - o->r.x, 30);
            }
        }
        if (a->nw >= MAX_WIDGETS)
            break;
        memmove(&a->wd[i + 2], &a->wd[i + 1], (size_t)(a->nw - i - 1) * sizeof(a->wd[0]));        /* the circle comes right after its row's first widget: Tab visits it there */
        a->nw++;
        struct widget *h = &a->wd[i + 1];
        memset(h, 0, sizeof(*h));
        h->kind = W_HELP;
        h->r = hr;
        snprintf(h->text, sizeof(h->text), "%s", key);
        snprintf(h->key, sizeof(h->key), "help");
        snprintf(h->arg, sizeof(h->arg), "%s", arg ? arg : "");
        i++;                                                    /* (the widgets that came after it have moved on one place) */
        n0++;
    }
}

/* Word wraps `text` into lines of at most `cols` characters; '\n' ends a paragraph (and leaves an empty line between). */
static int help_wrap(const char *text, int cols, char lines[][HELP_COLS + 1], int max)
{
    int n = 0;
    cols = LM_MIN(cols, HELP_COLS);
    for (const char *p = text; *p && n < max;) {
        size_t pl = strcspn(p, "\n");
        char para[3000];
        snprintf(para, sizeof(para), "%.*s", (int)LM_MIN(pl, sizeof(para) - 1), p);
        p += pl + (p[pl] ? 1 : 0);
        char line[HELP_COLS + 1] = "";
        for (char *tok = strtok(para, " "); tok && n < max; tok = strtok(NULL, " ")) {
            size_t ll = strlen(line);
            if (ll && lm_font_text_width(line) + lm_font_advance(' ') + lm_font_text_width(tok) > cols * LM_FONT_W) {
                snprintf(lines[n++], HELP_COLS + 1, "%s", line);
                line[0] = 0;
                ll = 0;
            }
            if (n >= max)
                break;
            snprintf(line + ll, sizeof(line) - ll, "%s%.*s", ll ? " " : "", cols, tok);
        }
        if (n < max && line[0])
            snprintf(lines[n++], HELP_COLS + 1, "%s", line);
        if (n < max && *p)
            lines[n++][0] = 0;                                  /* a gap between paragraphs */
    }
    return n;
}

/* A card of this size in the middle of the window, or where the user moved it (wlcard.h). */
static struct rect card_place(const struct app *a, int cw, int ch)
{
    struct wlcard c = { 0, 0, cw, ch };
    wlcard_center(&a->win, &c);
    return (struct rect){ c.x, c.y, cw, ch };
}

static struct wlcard rect_card(const struct rect *r) { return (struct wlcard){ r->x, r->y, r->w, r->h }; }

struct help_geom {
    struct rect card, close;
    int cols, visible, nlines;
    char lines[HELP_LINES][HELP_COLS + 1];
};

static void help_geom(const struct app *a, struct help_geom *g)
{
    int cw = LM_MIN(a->win.bw - 40, 560);
    g->cols = LM_MAX((cw - 48) / LM_FONT_W, 20);
    g->nlines = help_wrap(a->help_text, g->cols, g->lines, HELP_LINES);
    int line_h = LM_FONT_H + 3, chrome = 24 + 28 + 14 + 30 + 20;
    int max_lines = LM_MAX((a->win.bh - 40 - chrome) / line_h, 3);
    g->visible = LM_MIN(g->nlines, max_lines);
    int ch = chrome + g->visible * line_h;
    g->card = card_place(a, cw, ch);
    g->close = (struct rect){ g->card.x + (cw - 90) / 2, g->card.y + ch - 20 - 28, 90, 28 };
}

static void paint_help(struct app *a)
{
    wlwin_dim(&a->win, 0.6);                                    /* the page behind the card is dimmed */
    a->win.card_shown = true;
    struct help_geom *g = calloc(1, sizeof(*g));
    if (!g)
        return;
    help_geom(a, g);
    const struct rect *c = &g->card;
    wlcard_pane(&a->win, c->x, c->y, c->w, c->h, 11, COL_ACCENT, true);
    const char *hd = getenv("MELLAGUI_SETTINGS_DUMP");                  /* where the card is, for the tests */
    if (hd && *hd) {
        FILE *f = fopen(hd, "w");
        if (f) {
            fprintf(f, "helpcard %d %d %d %d\n", c->x, c->y, c->w, c->h);
            fclose(f);
        }
    }
    wlwin_round_fill(&a->win, c->x - 1, c->y - 1, c->w + 2, c->h + 2, 11, COL_ACCENT);
    wlwin_round_fill(&a->win, c->x, c->y, c->w, c->h, 10, COL_BG);
    int hx = c->x + 20, hy = c->y + 20;
    wlwin_round_fill(&a->win, hx, hy - 1, HELP_D, HELP_D, HELP_D / 2, COL_ACCENT);
    draw_text(a, hx + (HELP_D - lm_font_text_width("?")) / 2, hy, "?", COL_BG, 0);
    draw_text(a, hx + HELP_D + 10, hy, a->help_title, COL_TEXT, c->w - 40 - HELP_D - 10);
    fill(a, (struct rect){ c->x + 20, hy + 22, c->w - 40, 1 }, COL_KEY);
    int line_h = LM_FONT_H + 3, ty = hy + 32;
    a->help_scroll = LM_CLAMP(a->help_scroll, 0, LM_MAX(g->nlines - g->visible, 0));
    for (int i = 0; i < g->visible; i++)
        draw_text(a, c->x + 24, ty + i * line_h, g->lines[a->help_scroll + i], COL_TEXT, c->w - 48);
    if (g->nlines > g->visible) {
        char more[32];
        snprintf(more, sizeof(more), "%d / %d", a->help_scroll + 1, g->nlines - g->visible + 1);
        draw_text(a, c->x + c->w - 24 - lm_font_text_width(more), g->close.y + 6, more, COL_DIM, 0);
    }
    bool hot = a->px >= g->close.x && a->px < g->close.x + g->close.w && a->py >= g->close.y && a->py < g->close.y + g->close.h;
    wlwin_round_fill(&a->win, g->close.x, g->close.y, g->close.w, g->close.h, 14, hot ? COL_DOWN : COL_HOVER);
    draw_text(a, g->close.x + (g->close.w - lm_font_text_width(tr("Close"))) / 2, g->close.y + (g->close.h - LM_FONT_H) / 2, N_("Close"), COL_TEXT, 0);
    free(g);
}

/* A pointer event while the card is open: a click on Close or outside the card ends it, the wheel scrolls a long text. */
static void help_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    if (op == LM_WL_POINTER_EVT_MOTION) {
        a->px = lm_fixed_to_double(args[1].f);
        a->py = lm_fixed_to_double(args[2].f);
        if (a->win.card_drag) {                                 /* the card is held by its title: it follows the pointer */
            struct help_geom *g = calloc(1, sizeof(*g));
            if (g) {
                help_geom(a, g);
                struct wlcard c = rect_card(&g->card);
                free(g);
                wlcard_drag_motion(&a->win, &c, a->px, a->py);
            }
            return;
        }
        a->win.redraw = true;
    } else if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && args[3].u == 0) {
        wlcard_drag_release(&a->win);
    } else if (op == LM_WL_POINTER_EVT_AXIS && args[1].u == 0) {
        double v = lm_fixed_to_double(args[2].f);
        a->help_scroll += v > 0 ? 2 : v < 0 ? -2 : 0;
        a->win.redraw = true;
    } else if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && args[3].u == 1) {
        struct help_geom *g = calloc(1, sizeof(*g));
        if (!g)
            return;
        help_geom(a, g);
        bool on_close = a->px >= g->close.x && a->px < g->close.x + g->close.w && a->py >= g->close.y && a->py < g->close.y + g->close.h;
        bool inside = a->px >= g->card.x && a->px < g->card.x + g->card.w && a->py >= g->card.y && a->py < g->card.y + g->card.h;
        struct wlcard c = rect_card(&g->card);
        free(g);
        if (!on_close && wlcard_drag_press(&a->win, &c, a->px, a->py))      /* the title: take hold of the card */
            return;
        if (on_close || !inside)
            help_close(a);
    }
}

static void help_key_event(struct app *a, uint32_t ks)
{
    int page = 6;
    if (ks == LM_KS_Escape || ks == LM_KS_Return || ks == LM_KS_KP_Enter || ks == ' ')
        help_close(a);
    else if (ks == LM_KS_Down)
        a->help_scroll++;
    else if (ks == LM_KS_Up)
        a->help_scroll--;
    else if (ks == LM_KS_Page_Down)
        a->help_scroll += page;
    else if (ks == LM_KS_Page_Up)
        a->help_scroll -= page;
    a->win.redraw = true;
}

/* ---- the wallpaper picker: the Open dialog of every program (wlpicker.h) as a card over the panel ------------------------------------------------ */

struct pick_geom {
    struct rect card, cancel, ok;
    int fx, fy, fw, ly, rows;
};

static void pick_geom(const struct app *a, struct pick_geom *g)
{
    int cw = LM_MIN(a->win.bw - 40, 560);
    g->rows = wlpicker_fit(a->win.bh, 170);
    int ch = g->rows ? 170 + g->rows * WLPICKER_ROW_H : 130;
    ch = LM_MIN(ch, a->win.bh - 16);
    g->card = card_place(a, cw, ch);
    g->fx = g->card.x + 16;
    g->fw = cw - 32;
    g->fy = g->card.y + 66;
    g->ly = g->fy + 30;
    int by = g->card.y + ch - 16 - 28;
    g->ok = (struct rect){ g->card.x + cw - 16 - 88, by, 88, 28 };
    g->cancel = (struct rect){ g->ok.x - 8 - 88, by, 88, 28 };
}

static bool in_rect(const struct rect *r, double x, double y)
{
    return x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h;
}

/* A relative path means the home folder here. */
static void pick_base(char *out, size_t n)
{
    const char *home = getenv("HOME");
    snprintf(out, n, "%s", home && *home ? home : "/");
}

static void pick_begin(struct app *a)
{
    const char *cur = kv_get(a, wall_key(a));
    char start[PATH_MAX] = "";
    if (*cur && strcmp(cur, "-")) {                                     /* the folder of the picture in use */
        snprintf(start, sizeof(start), "%s", cur);
        char *sl = strrchr(start, '/');
        if (sl)
            sl[1] = 0;
        else
            start[0] = 0;
    }
    if (!start[0]) {
        const char *pics = getenv("XDG_PICTURES_DIR"), *home = getenv("HOME");
        char d[PATH_MAX];
        struct stat st;
        snprintf(d, sizeof(d), "%s", pics && *pics ? pics : home && *home ? "~/Pictures" : "/");
        char full[PATH_MAX], hb[PATH_MAX];
        pick_base(hb, sizeof(hb));
        lm_resolve_path(hb, d, full, sizeof(full));
        snprintf(start, sizeof(start), "%s", stat(full, &st) == 0 && S_ISDIR(st.st_mode) ? d : "~/");
        size_t l = strlen(start);
        if (l && start[l - 1] != '/' && l + 1 < sizeof(start))
            strcat(start, "/");
    }
    snprintf(a->pick_buf, sizeof(a->pick_buf), "%s", start);
    wltext_end(a->pick_buf);
    a->pick_err[0] = 0;
    a->pick_hover = a->pick_down = -1;
    wlpicker_reset(&a->pick);
    a->pick_open = true;
    a->win.redraw = true;
}

static void pick_close(struct app *a)
{
    a->pick_open = false;
    a->win.redraw = true;
}

static void pick_accept(struct app *a)
{
    char base[PATH_MAX], full[PATH_MAX];
    struct stat st;
    pick_base(base, sizeof(base));
    if (!a->pick_buf[0] || a->pick_buf[strlen(a->pick_buf) - 1] == '/') {
        snprintf(a->pick_err, sizeof(a->pick_err), tr("Pick a picture from the list, or type its name"));
        return;
    }
    lm_resolve_path(base, a->pick_buf, full, sizeof(full));
    if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) {
        snprintf(a->pick_err, sizeof(a->pick_err), tr("There is no such file"));
        return;
    }
    send_set(a, wall_key(a), full);                                     /* the same setting the field and Apply write */
    pick_close(a);
}

static void paint_pick(struct app *a)
{
    struct wlwin *w = &a->win;
    struct pick_geom g;
    pick_geom(a, &g);
    wlwin_dim(w, 0.6);
    const struct rect *c = &g.card;
    wlcard_pane(w, c->x, c->y, c->w, c->h, 11, COL_ACCENT, true);
    wlwin_round_fill(w, c->x - 1, c->y - 1, c->w + 2, c->h + 2, 11, COL_ACCENT);
    wlwin_round_fill(w, c->x, c->y, c->w, c->h, 10, COL_BG);
    draw_text(a, c->x + 16, c->y + 14, N_("Choose a wallpaper"), COL_TEXT, c->w - 32);
    draw_text(a, c->x + 16, c->y + 40, N_("Pick a picture below or type its path (Tab completes)"), COL_DIM, c->w - 32);
    wlwin_round_fill(w, g.fx, g.fy, g.fw, 26, 8, COL_FIELD);
    wltext_paint(w, g.fx + 8, g.fy + 5, g.fw - 16, a->pick_buf, true, COL_TEXT, COL_HOVER, COL_ACCENT);
    char base[PATH_MAX];
    pick_base(base, sizeof(base));
    if (g.rows)
        wlpicker_paint(w, &a->pick, base, a->pick_buf, g.fx, g.ly, g.fw, g.rows, a->px, a->py, true);
    if (a->pick_err[0])
        draw_text(a, g.fx, g.cancel.y - 22, a->pick_err, lm_theme.error, g.fw);
    static const char *dump;
    if (!dump)
        dump = getenv("MELLAGUI_SETTINGS_DUMP") ? getenv("MELLAGUI_SETTINGS_DUMP") : "";
    if (*dump) {                                                        /* the picker's state for the tests: where the card, its list and its buttons are */
        FILE *f = fopen(dump, "w");
        if (f) {
            fprintf(f, "pick field=%s err=%s\n", a->pick_buf, a->pick_err);
            fprintf(f, "card %d %d %d %d\n", c->x, c->y, c->w, c->h);
            if (g.rows)
                wlpicker_dump(f, &a->pick, base, a->pick_buf, g.fx, g.ly, g.fw, g.rows, 0);
            fprintf(f, "cbtn 0 %d %d %d %d\ncbtn 1 %d %d %d %d\n", g.cancel.x, g.cancel.y, g.cancel.w, g.cancel.h, g.ok.x, g.ok.y, g.ok.w, g.ok.h);
            fclose(f);
        }
    }
    const struct rect *bs[2] = { &g.cancel, &g.ok };
    static const char *const names[2] = { N_("Cancel"), N_("Choose") };
    for (int i = 0; i < 2; i++) {
        bool hot = in_rect(bs[i], a->px, a->py);
        wlwin_round_fill(w, bs[i]->x, bs[i]->y, bs[i]->w, bs[i]->h, 14, a->pick_down == i ? COL_DOWN : hot || a->pick_hover == i ? COL_HOVER : COL_KEY);
        draw_text(a, bs[i]->x + (bs[i]->w - lm_font_text_width(tr(names[i]))) / 2, bs[i]->y + (bs[i]->h - LM_FONT_H) / 2, names[i], COL_TEXT, 0);
    }
}

static void pick_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct pick_geom g;
    pick_geom(a, &g);
    struct wlcard pc = rect_card(&g.card);
    char base[PATH_MAX];
    pick_base(base, sizeof(base));
    if (op == LM_WL_POINTER_EVT_MOTION) {
        a->px = lm_fixed_to_double(args[1].f);
        a->py = lm_fixed_to_double(args[2].f);
        if (a->win.card_drag) {                                         /* the card is held by its title: it follows the pointer */
            wlcard_drag_motion(&a->win, &pc, a->px, a->py);
            return;
        }
        wlpicker_motion(&a->pick, base, a->pick_buf, g.ly, g.rows, a->py);
        a->win.redraw = true;
    } else if (op == LM_WL_POINTER_EVT_AXIS && args[1].u == 0) {
        if (g.rows)
            wlpicker_wheel(&a->pick, args[2].f > 0 ? 1 : -1);
        a->win.redraw = true;
    } else if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272) {
        a->clip.serial = args[0].u;
        if (args[3].u == 1) {
            if (in_rect(&g.cancel, a->px, a->py))
                a->pick_down = 0;
            else if (in_rect(&g.ok, a->px, a->py))
                a->pick_down = 1;
            else if (wlcard_drag_press(&a->win, &pc, a->px, a->py))
                ;                                                       /* the title: take hold of the card */
            else if (!in_rect(&g.card, a->px, a->py))
                pick_close(a);                                          /* a click outside the card cancels */
            else if (a->py >= g.fy && a->py < g.fy + 26)
                wltext_click(a->pick_buf, (int)a->px - (g.fx + 8), (a->win.mods & LM_MOD_SHIFT) != 0);
            else if (g.rows && wlpicker_press(&a->pick, base, a->pick_buf, sizeof(a->pick_buf), g.fx, g.ly, g.fw, g.rows, a->px, a->py, args[1].u,
                                              (uint32_t)lm_metrics.double_click_ms) == WLPICKER_OPEN)
                pick_accept(a);
            a->pick_err[0] = 0;
        } else {
            int down = a->pick_down;
            a->pick_down = -1;
            wlcard_drag_release(&a->win);
            wlpicker_release(&a->pick);
            if (down == 0 && in_rect(&g.cancel, a->px, a->py))
                pick_close(a);
            else if (down == 1 && in_rect(&g.ok, a->px, a->py))
                pick_accept(a);
        }
        a->win.redraw = true;
    }
}

static void pick_key(struct app *a, uint32_t ks)
{
    struct pick_geom g;
    pick_geom(a, &g);
    char base[PATH_MAX];
    pick_base(base, sizeof(base));
    if (ks == LM_KS_Escape) {
        pick_close(a);
        return;
    }
    if (g.rows && (wlpicker_arrow(&a->pick, ks) || ks == LM_KS_Page_Up || ks == LM_KS_Page_Down || ((ks == LM_KS_Return || ks == LM_KS_KP_Enter) && a->pick.sel >= 0))) {
        if (wlpicker_key(&a->pick, base, a->pick_buf, sizeof(a->pick_buf), g.rows, ks) == WLPICKER_OPEN)
            pick_accept(a);
        a->pick_err[0] = 0;
    } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
        pick_accept(a);
    } else if (ks == LM_KS_Tab) {
        char list[160];
        int n = lm_complete_path(base, a->pick_buf, sizeof(a->pick_buf), true, list, sizeof(list));
        if (n == 0)
            snprintf(a->pick_err, sizeof(a->pick_err), tr("Nothing here starts like that"));
        else if (n > 1)
            snprintf(a->pick_err, sizeof(a->pick_err), tr("%d matches"), n);
        else
            a->pick_err[0] = 0;
        wltext_end(a->pick_buf);
        wlpicker_typed(&a->pick);
    } else if (wltext_edit(&a->clip, a->pick_buf, sizeof(a->pick_buf), ks, a->win.mods)) {
        a->pick_err[0] = 0;
        wlpicker_typed(&a->pick);
    }
    a->win.redraw = true;
}

/* ---- actions ------------------------------------------------------------------------------------------------ */

/* A slider changed: the Security form keeps its value until "Apply", the others go to the compositor at once. */
static void slider_set(struct app *a, const struct widget *w, int v)
{
    if (!strcmp(w->key, "sec-minutes")) {
        a->sec_minutes = v;
        a->win.redraw = true;
    } else if (!strcmp(w->key, "sec-blank")) {
        a->sec_blank = v;
        a->win.redraw = true;
    } else if (!strncmp(w->key, "met-", 4) && w->key[4] >= '0' && w->key[4] <= '9') {      /* a size: sent when the slider is let go */
        a->mpend = atoi(w->key + 4);
        a->mpend_val = v;
        a->win.redraw = true;
    } else if (!strcmp(w->key, "roundness")) {                                /* the buttons' roundness: a size, sent when the slider is let go */
        int cur, lo, hi, i = named_metric(a, "windows.button-roundness", &cur, &lo, &hi);
        if (i >= 0) {
            a->mpend = i;
            a->mpend_val = v;
            a->win.redraw = true;
        }
    } else if (!strcmp(w->key, "dblclick")) {                                 /* the double-click time: a size, sent when the slider is let go */
        int cur, lo, hi, i = dblclick_metric(a, &cur, &lo, &hi);
        if (i >= 0) {
            a->mpend = i;
            a->mpend_val = v;
            a->win.redraw = true;
        }
    } else if (!strncmp(w->key, "dk-", 3)) {                                  /* a dock option: sent when the slider is let go */
        snprintf(a->dpend, sizeof(a->dpend), "%s", w->key + 3);
        a->dpend_val = v;
        a->win.redraw = true;
    } else if (!strncmp(w->key, "col-", 4) && w->key[4] && !w->key[5]) {      /* col-r / col-g / col-b: only the working colour */
        *(w->key[4] == 'r' ? &a->cr : w->key[4] == 'g' ? &a->cg : &a->cb) = v;
        colour_set_hex(a);
        a->col_err[0] = 0;
        a->win.redraw = true;
    } else if (time_slider(w)) {
        char t[16];
        snprintf(t, sizeof(t), "%02d:%02d", v / 60, v % 60);
        send_set(a, w->key, t);
    } else {
        send_set_int(a, w->key, v);
    }
}

static void slider_drag_to(struct app *a, int idx, double x)
{
    const struct widget *w = &a->wd[idx];
    struct rect t = slider_track(w);
    int v = slider_value(w->lo, w->hi, w->step, (x - t.x) / (double)t.w);
    if (v != w->val)
        slider_set(a, w, v);
}

/* Starts another MellaGUI program next to this one (the monitor panel); it is not waited for. */
static void launch_sibling(const char *name, const char *arg, const char *arg2);

#define PR_SEL_ONLY (-2)                                /* (prsel: the page was just entered - the printer is chosen if there is just one) */

static void printers_refresh(struct app *a)
{
    char p[4096], v[4096], d[256], o[4096];
    a->pr_cups = pr_available();
    a->npr = 0;
    if (!a->pr_cups && a->prsel == PR_SEL_ONLY)
        a->prsel = -1;
    if (!a->pr_cups)
        return;
    const char *cp[] = { "lpstat", "-p", NULL }, *cv[] = { "lpstat", "-v", NULL }, *cd[] = { "lpstat", "-d", NULL }, *co[] = { "lpstat", "-o", NULL };
    pr_run(cp, p, sizeof(p), 5);
    pr_run(cv, v, sizeof(v), 5);
    pr_run(cd, d, sizeof(d), 5);
    pr_run(co, o, sizeof(o), 5);
    a->npr = pr_parse(p, v, d, o, a->pr, PR_MAX);
    {
        char l[16384];
        const char *cl[] = { "lpstat", "-l", "-p", NULL };
        pr_run(cl, l, sizeof(l), 5);
        pr_parse_alerts(l, a->pr, a->npr);
    }
    if (a->prsel == PR_SEL_ONLY)
        a->prsel = a->npr == 1 ? 0 : -1;
    if (a->prsel >= a->npr)
        a->prsel = a->npr - 1;
    a->npj = a->prsel >= 0 ? pr_parse_jobs(o, a->pr[a->prsel].name, a->pj, 12) : 0;
    if (!a->npj)
        a->pr_jobs_view = false;
}

/* run one CUPS command, say what came of it, and look again */
static void printers_do(struct app *a, const char *const *argv, const char *ok)
{
    char out[190];
    int jobs_before = a->npj;
    int st = pr_run(argv, out, sizeof(out), 15);
    out[strcspn(out, "\n")] = 0;
    if (st == 0)
        snprintf(a->pr_msg, sizeof(a->pr_msg), "%s", ok);
    else if (strstr(out, "Forbidden"))
        snprintf(a->pr_msg, sizeof(a->pr_msg), tr("Forbidden: you are not in the lpadmin group (sudo usermod -aG lpadmin $USER, then log in again)."));
    else
        snprintf(a->pr_msg, sizeof(a->pr_msg), "%s", st < 0 ? tr("CUPS did not answer in time.") : out[0] ? out : tr("CUPS refused it."));
    printers_refresh(a);
    if (st == 0 && !strcmp(argv[0], "cancel")) {            /* a job that is being printed goes only when the filter lets go of it: look again for a few seconds */
        int left = !strcmp(argv[1], "-a") ? 0 : jobs_before - 1;
        for (int i = 0; i < 10 && a->npj > left; i++) {
            usleep(400000);
            printers_refresh(a);
        }
        if (a->npj > left)
            snprintf(a->pr_msg, sizeof(a->pr_msg), tr("CUPS was told to cancel it, but the printer still holds it. Try again in a moment."));
    }
    a->win.redraw = true;
}

static void printers_drv_search(struct app *a)
{
    if (!a->pr_drv_text) {
        size_t cap = 4u << 20;
        a->pr_drv_text = malloc(cap);
        if (!a->pr_drv_text)
            return;
        const char *c[] = { "lpinfo", "-m", NULL };
        if (pr_run(c, a->pr_drv_text, cap, 40) != 0) {
            snprintf(a->pr_msg, sizeof(a->pr_msg), tr("Could not list the drivers (lpinfo needs the rights of a CUPS administrator)."));
            free(a->pr_drv_text);
            a->pr_drv_text = NULL;
            a->npd = a->pd_total = 0;
            return;
        }
    }
    a->npd = pr_parse_drivers(a->pr_drv_text, a->input[0], a->pd, 6, &a->pd_total);
    a->pr_msg[0] = 0;
}

static void printers_drv_open(struct app *a, bool fresh, const char *name, const char *uri, const char *hint)
{
    a->pr_drv_view = true;
    a->pr_drv_new = fresh;
    snprintf(a->pr_drv_name, sizeof(a->pr_drv_name), "%s", name);
    snprintf(a->pr_drv_uri, sizeof(a->pr_drv_uri), "%s", uri);
    snprintf(a->input[0], sizeof(a->input[0]), "%.*s", (int)strcspn(hint, " _-"), hint);
    a->npd = a->pd_total = 0;
    a->pr_msg[0] = 0;
    printers_drv_search(a);
}

/* use a driver ("everywhere" = none, the printer tells what it can) */
static void printers_drv_use(struct app *a, const char *model)
{
    char *argv[12];
    int n = 0;
    argv[n++] = "lpadmin";
    argv[n++] = "-p";
    argv[n++] = a->pr_drv_name;
    argv[n++] = "-E";
    if (a->pr_drv_new) {
        argv[n++] = "-v";
        argv[n++] = a->pr_drv_uri;
    }
    argv[n++] = "-m";
    argv[n++] = (char *)model;
    argv[n] = NULL;
    printers_do(a, (const char *const *)argv, a->pr_drv_new ? tr("The printer is added.") : tr("The driver is changed."));
    a->pr_drv_view = false;
    a->npf = 0;
}

/* the address typed: ask the printer what it is (ipptool, when there is one) and go on to the driver */
static void printers_addr_next(struct app *a)
{
    char uri[200], out[4096], name[PR_NAME_MAX] = "", host[64];
    if (!pr_addr_uri(a->input[1], uri, sizeof(uri))) {
        snprintf(a->pr_msg, sizeof(a->pr_msg), tr("That is not an address (an IP number, a name like printer.local, or ipp://...)."));
        return;
    }
    const char *tool[] = { "ipptool", "-tv", uri, "get-printer-attributes.test", NULL };
    char hint[96] = "";
    if (pr_run(tool, out, sizeof(out), 8) == 0) {
        const char *m = strstr(out, "printer-make-and-model (textWithoutLanguage) = ");
        if (m) {
            m += strlen("printer-make-and-model (textWithoutLanguage) = ");
            snprintf(hint, sizeof(hint), "%.*s", (int)strcspn(m, "\r\n"), m);
            pr_name_from(hint, name, sizeof(name));
        }
    } else {
        snprintf(a->pr_msg, sizeof(a->pr_msg), tr("Nothing answered at that address (or ipptool is not installed): going on anyway."));
    }
    if (!name[0]) {
        const char *h = strstr(uri, "://") + 3;
        snprintf(host, sizeof(host), "%.*s", (int)strcspn(h, "/:"), h);
        pr_name_from(host, name, sizeof(name));
        snprintf(hint, sizeof(hint), "%s", "");
    }
    a->pr_addr_view = false;
    printers_drv_open(a, true, name, uri, hint[0] ? hint : "");
}

static void build_printers(struct app *a, int x, int y, int w)
{
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Printers"));
    y += ROW_H;
    if (!a->pr_cups) {
        add_note(a, x, y, w, N_("CUPS is not installed (there is no lpstat). Install it (cups, and cups-filters for driverless printing), then press Refresh."));
        y += 3 * ROW_H;
        add_button(a, x, y, 110, N_("Refresh"), "pr-refresh");
        return;
    }
    if (a->pr_addr_view) {
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("The printer's address"));
        y += ROW_H;
        struct widget *f = add(a, W_INPUT, (struct rect){ x, y, w - 88, 26 }, N_("192.168.1.50, printer.local or ipp://..."));
        snprintf(f->arg, sizeof(f->arg), "1");
        add_button(a, x + w - 80, y, 80, N_("Next"), "pr-addr-next")->r.h = 26;
        y += ROW_H + 6;
        add_button(a, x, y, 100, N_("Back"), "pr-addr-back");
        y += ROW_H + 6;
        if (a->pr_msg[0]) {
            add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, a->pr_msg);
            y += ROW_H;
        }
        add_note(a, x, y, w, N_("Use this when Find printers does not show it. Give the printer a fixed address in your router so it does not change."));
        return;
    }
    if (a->pr_drv_view) {
        char t[160];
        snprintf(t, sizeof(t), tr("Driver for %s"), a->pr_drv_name);
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, t);
        y += ROW_H;
        add_button(a, x, y, w, N_("No driver: the printer tells what it can (IPP Everywhere)"), "pr-drv-none");
        y += ROW_H + 6;
        struct widget *f = add(a, W_INPUT, (struct rect){ x, y, w - 88, 26 }, N_("search the drivers: make and model"));
        snprintf(f->arg, sizeof(f->arg), "0");
        add_button(a, x + w - 80, y, 80, N_("Search"), "pr-drv-search")->r.h = 26;
        y += ROW_H + 4;
        for (int i = 0; i < a->npd; i++) {
            struct widget *b = add_button(a, x, y, w, a->pd[i].text, "pr-drv-use");
            snprintf(b->arg, sizeof(b->arg), "%d", i);
            y += ROW_H;
        }
        if (a->pd_total > a->npd) {
            snprintf(t, sizeof(t), tr("%d more match: add words to the search."), a->pd_total - a->npd);
            add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, t);
            y += ROW_H;
        } else if (!a->npd && a->pr_drv_text) {
            add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("No driver matches. Install one (printer-driver-gutenprint, the maker's) and search again."));
            y += ROW_H;
        }
        y += 4;
        add_button(a, x, y, 100, N_("Back"), "pr-drv-back");
        y += ROW_H + 4;
        if (a->pr_msg[0])
            add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, a->pr_msg);
        return;
    }
    if (a->pr_jobs_view && a->prsel >= 0 && a->prsel < a->npr) {
        char t[160];
        snprintf(t, sizeof(t), tr("Jobs of %s"), a->pr[a->prsel].name);
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, t);
        y += ROW_H;
        for (int i = 0; i < a->npj; i++) {
            snprintf(t, sizeof(t), tr("x  %s  %s  %s bytes  %s"), a->pj[i].id, a->pj[i].user, a->pj[i].size, a->pj[i].when);
            struct widget *b = add_button(a, x, y, w, t, "pr-jobcancel");
            snprintf(b->arg, sizeof(b->arg), "%d", i);
            y += ROW_H;
        }
        y += 6;
        add_button(a, x, y, 100, N_("Back"), "pr-back");
        add_button(a, x + 110, y, 130, N_("Cancel all"), "pr-cancel");
        y += ROW_H + 6;
        if (a->pr_msg[0]) {
            add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, a->pr_msg);
            y += ROW_H;
        }
        add_note(a, x, y, w, N_("Press a job to cancel it."));
        return;
    }
    if (!a->npr) {
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("No printers are set up yet."));
        y += ROW_H;
    }
    for (int i = 0; i < a->npr && i < 6; i++) {                 /* an accordion: a printer's row opens its details under it */
        const struct pr_printer *p = &a->pr[i];
        bool open = i == a->prsel;
        char t[200], jobs[24] = "";
        if (p->jobs)
            snprintf(jobs, sizeof(jobs), trn(", %d job", ", %d jobs", p->jobs), p->jobs);
        snprintf(t, sizeof(t), "%s%s  -  %s%s", p->name, p->is_default ? tr(" (default)") : "", tr(p->state), jobs);
        struct widget *b = add_button(a, x, y, w - 36, t, "pr-sel");
        snprintf(b->arg, sizeof(b->arg), "%d", i);
        struct widget *c = add_button(a, x + w - 32, y, 32, open ? "^" : "v", "pr-sel");
        snprintf(c->arg, sizeof(c->arg), "%d", i);
        y += ROW_H;
        if (!open)
            continue;
        int ix = x + 16, iw = w - 16;
        snprintf(t, sizeof(t), "%s", p->uri[0] ? p->uri : tr("device unknown"));
        add(a, W_LABEL, (struct rect){ ix, y, iw, ROW_H }, t);
        y += ROW_H;
        char st[300], al[200];
        pr_alerts_text(p->alerts, al, sizeof(al));
        snprintf(st, sizeof(st), tr("Status: %s%s%s"), p->msg[0] ? p->msg : tr(p->state), al[0] ? " - " : "", al);
        add(a, W_LABEL, (struct rect){ ix, y, iw, ROW_H }, st);
        y += ROW_H;
        add_button(a, ix, y, 130, N_("Make default"), "pr-default");
        add_button(a, ix + 140, y, 90, p->enabled ? N_("Pause") : N_("Resume"), "pr-pause");
        add_button(a, ix + 240, y, 110, N_("Test page"), "pr-test");
        y += ROW_H;
        char jb[32];
        snprintf(jb, sizeof(jb), tr("Jobs (%d)"), p->jobs);
        add_button(a, ix, y, 130, jb, "pr-jobs");
        add_button(a, ix + 140, y, 90, N_("Remove"), "pr-remove");
        add_button(a, ix + 240, y, 110, N_("Driver..."), "pr-drv-change");
        y += ROW_H + 6;
    }
    y += 4;
    add_button(a, x, y, 100, N_("Refresh"), "pr-refresh");
    add_button(a, x + 110, y, 150, N_("Find printers"), "pr-find");
    y += ROW_H;
    add_button(a, x, y, 170, N_("Add by address"), "pr-addr");
    y += ROW_H + 4;
    for (int i = 0; i < a->npf && i < 4; i++) {
        char t[200];
        snprintf(t, sizeof(t), tr("Add: %s"), a->pf[i].label);
        struct widget *b = add_button(a, x, y, w, t, "pr-add");
        snprintf(b->arg, sizeof(b->arg), "%d", i);
        y += ROW_H;
    }
    if (a->pr_msg[0]) {
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, a->pr_msg);
        y += ROW_H;
    }
    y += 6;
    add_note(a, x, y, w,
             N_("Printers are found on the network (Bonjour / IPP) or on USB and added without a driver file (IPP Everywhere). Adding, pausing and removing "
             "need the rights of a CUPS administrator (the lpadmin group); the default printer is your own choice (~/.cups/lpoptions)."));
}

static void launch_sibling(const char *name, const char *arg, const char *arg2)
{
    pid_t pid = fork();
    if (pid != 0)
        return;                                         /* the parent goes on (children are reaped: SIGCHLD is ignored) */
    setsid();
    signal(SIGCHLD, SIG_DFL);                           /* (an ignored one would go on into the new program) */
    char self[512], path[560];
    ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
    if (n > 0) {
        self[n] = 0;
        char *slash = strrchr(self, '/');
        if (slash) {
            *slash = 0;
            snprintf(path, sizeof(path), "%s/%s", self, name);
            execl(path, name, arg, arg2, (char *)NULL);
        }
    }
    execlp(name, name, arg, arg2, (char *)NULL);                   /* installed on the PATH */
    _exit(127);
}

/* ---- the User page: who you are and opening the lock screen by face ------------------------------------------------------------------------------------- */

static bool face_prints_path(char *out, size_t n)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    if (x && *x == '/')
        return snprintf(out, n, "%s/mellagui/face.prints", x) < (int)n;
    return h && *h && snprintf(out, n, "%s/.config/mellagui/face.prints", h) < (int)n;
}

/* `mellagui-face --learn` in the background: its one line comes back through a pipe (the panel stays alive meanwhile). */
static void face_learn_start(struct app *a)
{
    char prints[900], self[512] = "", prog[600];
    int fd[2];
    if (a->face_fd >= 0 || !face_prints_path(prints, sizeof(prints)) || pipe(fd) < 0)
        return;
    char dir[900];
    snprintf(dir, sizeof(dir), "%s", prints);
    *strrchr(dir, '/') = 0;
    mkdir(dir, 0700);
    ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
    self[n > 0 ? n : 0] = 0;
    char *slash = strrchr(self, '/');
    if (slash)
        *slash = 0;
    snprintf(prog, sizeof(prog), "%s/mellagui-face", self);
    const char *env = getenv("MELLAGUI_FACE_BIN");
    pid_t pid = fork();
    if (pid == 0) {
        signal(SIGCHLD, SIG_DFL);
        dup2(fd[1], 1);
        close(fd[0]);
        close(fd[1]);
        if (env && *env)
            execl(env, "mellagui-face", "--learn", prints, (char *)NULL);
        else
            execl(prog, "mellagui-face", "--learn", prints, (char *)NULL);
        execlp("mellagui-face", "mellagui-face", "--learn", prints, (char *)NULL);
        _exit(127);
    }
    close(fd[1]);
    if (pid < 0) {
        close(fd[0]);
        return;
    }
    fcntl(fd[0], F_SETFL, O_NONBLOCK);
    a->face_fd = fd[0];
    a->face_len = 0;
    snprintf(a->face_msg, sizeof(a->face_msg), tr("Look at the camera and move your head a little..."));
}

static void face_learn_poll(struct app *a)
{
    if (a->face_fd < 0)
        return;
    char buf[120];
    ssize_t n = read(a->face_fd, buf, sizeof(buf));
    if (n < 0 && errno == EAGAIN)
        return;
    if (n > 0) {
        int room = (int)sizeof(a->face_out) - 1 - a->face_len, take = (int)n < room ? (int)n : room;
        memcpy(a->face_out + a->face_len, buf, (size_t)take);
        a->face_len += take;
        return;
    }
    close(a->face_fd);
    a->face_fd = -1;
    a->face_out[a->face_len] = 0;
    a->face_out[strcspn(a->face_out, "\n")] = 0;
    if (!strncmp(a->face_out, "ok ", 3))
        snprintf(a->face_msg, sizeof(a->face_msg), tr("Your face is learned. Now turn face unlock on below."));
    else
        snprintf(a->face_msg, sizeof(a->face_msg), "%.100s", !strncmp(a->face_out, "error: ", 7) ? a->face_out + 7 : tr("Learning failed."));
    a->win.redraw = true;
}

static void build_user(struct app *a, int x, int y, int w)
{
    struct passwd *pw = getpwuid(getuid());
    char line[200], name[80] = "";
    if (pw && pw->pw_gecos)
        snprintf(name, sizeof(name), "%.*s", (int)strcspn(pw->pw_gecos, ","), pw->pw_gecos);
    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Account"));
    y += ROW_H;
    snprintf(line, sizeof(line), tr("%s  (login name: %s)"), name[0] ? name : tr("No full name"), pw ? pw->pw_name : "?");
    add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, line);
    y += ROW_H;
    add_button(a, x, y, 150, N_("Change name..."), "user-name");
    add_button(a, x + 160, y, 180, N_("Change password..."), "user-pass");
    y += ROW_H + 8;

    add(a, W_HEADING, (struct rect){ x, y, w, ROW_H }, N_("Face unlock"));
    y += ROW_H;
    y += add_note(a, x, y, w, N_("The locked screen looks at the camera when you touch the computer. Your password or PIN works as before. "
                              "A photograph of you opens it too."));
    bool tracker = kv_int(a, "lock-face-tracker", 0) != 0;
    if (!tracker)
        y += add_note(a, x, y, w, N_("Face unlock needs the eye tracker (Tobii 4C). It is not connected, so face unlock cannot be used."));
    char prints[900];
    bool taught = face_prints_path(prints, sizeof(prints)) && access(prints, R_OK) == 0;
    bool on = kv_int(a, "lock-face", 0) != 0;
    add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, on ? N_("Face unlock is on.") : taught ? N_("Your face is learned; face unlock is off.") : N_("No face learned yet."));
    y += ROW_H;
    if (tracker)
        add_button(a, x, y, 150, N_("Teach my face"), "face-learn");
    if (taught)
        add_button(a, x + 160, y, 150, N_("Forget my face"), "face-forget");
    y += ROW_H + 4;
    const char *kind = kv_get(a, "lock-kind");
    if (!*kind || !strcmp(kind, "none")) {
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, N_("First set a password or PIN on the Security page."));
        y += ROW_H;
    } else if (on || (taught && tracker)) {
        add_pass(a, x, y, w, !strcmp(kind, "pin") ? N_("Current PIN") : N_("Current password"), 0);
        y += ROW_H + 2;
        add_button(a, x, y, 210, on ? N_("Turn face unlock off") : N_("Turn face unlock on"), "face-toggle");
        y += ROW_H;
        if (tracker) {
            add_slider(a, x, y, w, N_("Wait after wake-up"), "lock-face-wait", 0, 15, 1, " s");
            y += ROW_H;
        }
    }
    char buf[80];
    const char *msg = a->face_msg[0] ? a->face_msg : lock_status_text(kv_get(a, "lock-status"), buf, sizeof(buf));
    if (*msg)
        add(a, W_LABEL, (struct rect){ x, y, w, ROW_H }, msg);
}

static void sec_wipe(struct app *a)
{
    memset(a->pw, 0, sizeof(a->pw));
    a->sec_err[0] = 0;
}

/* The Assistant page's "Save key" (or Enter in its field): the key goes into its own file (aiconf.h) and is forgotten here. */
static void ai_save_key(struct app *a)
{
    char *k = a->pw[3];
    while (isspace((unsigned char)*k))
        k++;
    for (size_t n = strlen(k); n > 0 && isspace((unsigned char)k[n - 1]); n--)
        k[n - 1] = 0;
    if (aiconf_key_write(k)) {
        snprintf(a->ai_msg, sizeof(a->ai_msg), "%s", tr("The key is saved."));
        explicit_bzero(a->pw[3], sizeof(a->pw[3]));
    } else {
        snprintf(a->ai_msg, sizeof(a->ai_msg), "%s", tr("That does not look like an API key (letters, digits, - and _, 20 to 200 of them)."));
    }
    a->win.redraw = true;
}

/* Ctrl+V / Shift+Insert in the API key's field: what is on the clipboard goes in, without blanks and line ends (a key is one word). The lock's secrets have no
 * clipboard on purpose; this one is a key that is made once and has to be carried over from a web page. */
static void ai_paste_key(struct app *a)
{
    size_t n = 0;
    char *t = wltext_paste_text(&a->clip, &n);
    if (!t)
        return;
    size_t len = strlen(a->pw[3]);
    bool cut = false;
    for (size_t i = 0; i < n && t[i]; i++)
        if (t[i] != ' ') {
            if (len + 1 >= sizeof(a->pw[3])) {
                cut = true;
                break;
            }
            a->pw[3][len++] = t[i];
        }
    a->pw[3][len] = 0;
    free(t);
    snprintf(a->ai_msg, sizeof(a->ai_msg), "%s", cut ? tr("That is longer than a key can be: it was cut, do not save it.") : "");
}

/* "Apply" / "Remove lock": send the form in one `lock-set`, then forget the typed secrets. */
static void sec_send(struct app *a, bool remove)
{
    bool have = strcmp(kv_get(a, "lock-kind"), "none") != 0 && *kv_get(a, "lock-kind");
    char v[3 * LM_LOCK_MAX_SECRET + 64];
    a->sec_err[0] = 0;
    if (!remove && strcmp(a->pw[1], a->pw[2])) {
        snprintf(a->sec_err, sizeof(a->sec_err), tr("The two new entries differ."));
    } else if (!remove && !have && !a->pw[1][0]) {
        snprintf(a->sec_err, sizeof(a->sec_err), tr("Type the new password / PIN first."));
    } else {
        const char *kind = remove ? "none" : a->pw[1][0] ? (a->sec_pin ? "pin" : "password") : "keep";
        lock_set_value(v, sizeof(v), have ? a->pw[0] : "", kind, remove ? "" : a->pw[1], a->sec_minutes, a->sec_start,
                       a->sec_blank, a->sec_vt);
        send_set(a, "lock-set", v);
        memset(v, 0, sizeof(v));
        memset(a->pw, 0, sizeof(a->pw));
    }
    a->win.redraw = true;
}

/* The page that was open last, kept by its name in $XDG_CONFIG_HOME/mellagui/settings-panel.conf (not settings.conf: that one is the compositor's).
 * $MELLAGUI_SETTINGS_PAGE=0 keeps nothing and opens on Input (the tests). */
static bool page_file(char *path, size_t n, bool make)
{
    const char *off = getenv("MELLAGUI_SETTINGS_PAGE"), *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    char dir[900];
    if (off && !strcmp(off, "0"))
        return false;
    if (xdg && *xdg == '/')
        snprintf(dir, sizeof(dir), "%s", xdg);
    else if (home && *home)
        snprintf(dir, sizeof(dir), "%s/.config", home);
    else
        return false;
    if (make)
        mkdir(dir, 0755);
    size_t len = strlen(dir);
    snprintf(dir + len, sizeof(dir) - len, "/mellagui");
    if (make)
        mkdir(dir, 0755);
    return snprintf(path, n, "%s/settings-panel.conf", dir) < (int)n;
}

static enum page page_load(void)
{
    char path[1024], line[64];
    FILE *f = page_file(path, sizeof(path), false) ? fopen(path, "r") : NULL;
    enum page page = PAGE_INPUT;
    if (!f)
        return page;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (strncmp(line, "page=", 5))
            continue;
        for (int i = 0; i < N_PAGES; i++)
            if (!strcmp(line + 5, PAGE_NAMES[i]))
                page = (enum page)i;
    }
    fclose(f);
    return page;
}

static void page_save(enum page page)
{
    char path[1024];
    FILE *f = page_file(path, sizeof(path), true) ? fopen(path, "w") : NULL;
    if (!f)
        return;
    fprintf(f, "page=%s\n", PAGE_NAMES[page]);
    fclose(f);
}

/* A page comes up (a tab was pressed, or the panel opens on the one it was left on). */
static void page_enter(struct app *a, enum page page)
{
    a->page = page;
    if (page == PAGE_PRINTERS) {
        a->pr_msg[0] = 0;
        a->npf = 0;
        a->pr_jobs_view = a->pr_drv_view = a->pr_addr_view = false;
        a->prsel = PR_SEL_ONLY;
        printers_refresh(a);
    }
    a->win.redraw = true;
    if (page == PAGE_SOUND)
        send_set(a, "audio-rescan", "1");               /* ask `pactl` again: devices come and go */
    if (page == PAGE_USER) {
        sec_wipe(a);
        a->face_msg[0] = 0;
    }
    if (page == PAGE_SECURITY) {
        sec_wipe(a);
        a->sec_minutes = kv_int(a, "lock-timeout", 0);
        a->sec_blank = kv_int(a, "lock-blank", 1);
        a->sec_start = kv_int(a, "lock-start", 0) != 0;
        a->sec_vt = kv_int(a, "lock-vt", 1) != 0;
    }
}

static void activate(struct app *a, int idx)
{
    const struct widget *w = &a->wd[idx];
    char buf[64];
    struct idlist l;
    switch (w->kind) {
    case W_HELP:
        help_open(a, w->text, w->arg);
        break;
    case W_TAB:
        a->focus = idx;
        page_enter(a, (enum page)atoi(w->arg));
        page_save(a->page);
        break;
    case W_CHECK:
        if (!strcmp(w->key, "sec-start")) {
            a->sec_start = !a->sec_start;
        } else if (!strcmp(w->key, "sec-vt")) {
            a->sec_vt = !a->sec_vt;
        } else if (!strcmp(w->key, "ai-enabled")) {
            a->ai_msg[0] = 0;
            if (!aiconf_set_enabled(!w->on))
                snprintf(a->ai_msg, sizeof(a->ai_msg), "%s", tr("The setting could not be written."));
            a->win.redraw = true;
        } else if (!strcmp(w->key, "dock-enabled") || !strcmp(w->key, "dock-autohide")) {
            char v[32];
            snprintf(v, sizeof(v), "%s\x1f%s", w->key + 5, w->on ? "no" : "yes");
            send_set(a, "dock-set", v);
        } else if (!strcmp(w->key, "layout-enable")) {
            idlist_parse(&l, kv_get(a, "layouts"));
            if (idlist_toggle(&l, w->arg)) {
                idlist_format(&l, buf, sizeof(buf));
                send_set(a, "layouts", buf);
            }
        } else {
            send_set_int(a, w->key, w->on ? 0 : 1);
        }
        break;
    case W_RADIO:
        if (!strcmp(w->key, "gaze-side")) {                                 /* (part of the list of buttons) */
            gaze_press(a, w->key, w->arg);
            break;
        }
        if (!strcmp(w->key, "wall-ws")) {
            a->wall_ws = w->arg[0] - '0';
            a->wall_edited = false;
        } else if (!strcmp(w->key, "sec-kind")) {
            a->sec_pin = !strcmp(w->arg, "pin");
        } else if (!strcmp(w->key, "font-pick")) {                      /* a font of the list goes by its number: a path does not fit the widget */
            int i = w->arg[0] == '#' ? atoi(w->arg + 1) : -1;
            if (w->arg[0] != '#')
                send_set(a, "font-use", w->arg);
            else if (i >= 0 && i < g_nfonts)
                send_set(a, "font-use", g_fonts[i]);
        } else if (!strcmp(w->key, "dock-bg")) {                        /* the plate under the logos: a dock option */
            char v[48];
            snprintf(v, sizeof(v), "icon-background\x1f%s", w->arg);
            send_set(a, "dock-set", v);
        } else
            send_set(a, w->key, w->arg);
        break;
    case W_BUTTON:
        if (!strcmp(w->key, "sec-apply") || !strcmp(w->key, "sec-remove")) {
            sec_send(a, !strcmp(w->key, "sec-remove"));
        } else if (!strcmp(w->key, "ai-save")) {
            ai_save_key(a);
        } else if (!strcmp(w->key, "ai-forget")) {
            aiconf_key_forget();
            snprintf(a->ai_msg, sizeof(a->ai_msg), "%s", tr("The key is removed."));
            a->win.redraw = true;
        } else if (!strncmp(w->key, "pr-", 3)) {
            const char *name = a->prsel >= 0 && a->prsel < a->npr ? a->pr[a->prsel].name : "";
            if (!strcmp(w->key, "pr-refresh")) {
                a->pr_msg[0] = 0;
                printers_refresh(a);
            } else if (!strcmp(w->key, "pr-sel")) {
                a->prsel = a->prsel == atoi(w->arg) ? -1 : atoi(w->arg);          /* the open one closes */
                printers_refresh(a);
            } else if (!strcmp(w->key, "pr-jobs")) {
                printers_refresh(a);
                a->pr_jobs_view = a->npj > 0;
                a->pr_msg[0] = 0;
                if (!a->npj)
                    snprintf(a->pr_msg, sizeof(a->pr_msg), tr("No jobs are waiting."));
            } else if (!strcmp(w->key, "pr-back")) {
                a->pr_jobs_view = false;
            } else if (!strcmp(w->key, "pr-jobcancel")) {
                int i = atoi(w->arg);
                if (i >= 0 && i < a->npj) {
                    char id[sizeof(a->pj[0].id)];
                    snprintf(id, sizeof(id), "%s", a->pj[i].id);
                    const char *c[] = { "cancel", id, NULL };
                    printers_do(a, c, tr("The job is cancelled."));
                }
            } else if (!strcmp(w->key, "pr-find")) {
                char out[8192];
                const char *c[] = { "lpinfo", "-v", NULL };
                int st = pr_run(c, out, sizeof(out), 20);
                a->npf = st == 0 ? pr_parse_found(out, a->pf, 8) : 0;
                snprintf(a->pr_msg, sizeof(a->pr_msg), "%s", st != 0 ? tr("Could not look for printers (lpinfo needs the rights of a CUPS administrator).") :
                         a->npf ? tr("Choose one to add.") : tr("No new printers were found."));
            } else if (!strcmp(w->key, "pr-addr")) {
                a->pr_addr_view = true;
                a->pr_msg[0] = 0;
            } else if (!strcmp(w->key, "pr-addr-back")) {
                a->pr_addr_view = false;
                a->pr_msg[0] = 0;
            } else if (!strcmp(w->key, "pr-addr-next")) {
                printers_addr_next(a);
            } else if (!strcmp(w->key, "pr-add")) {
                int i = atoi(w->arg);
                if (i >= 0 && i < a->npf) {
                    char nm[PR_NAME_MAX];
                    pr_name_from(a->pf[i].label, nm, sizeof(nm));
                    printers_drv_open(a, true, nm, a->pf[i].uri, a->pf[i].label);
                }
            } else if (name[0] && !strcmp(w->key, "pr-drv-change")) {
                printers_drv_open(a, false, name, a->pr[a->prsel].uri, name);
            } else if (!strcmp(w->key, "pr-drv-none")) {
                printers_drv_use(a, "everywhere");
            } else if (!strcmp(w->key, "pr-drv-search")) {
                printers_drv_search(a);
            } else if (!strcmp(w->key, "pr-drv-back")) {
                a->pr_drv_view = false;
                a->pr_msg[0] = 0;
            } else if (!strcmp(w->key, "pr-drv-use")) {
                int i = atoi(w->arg);
                if (i >= 0 && i < a->npd) {
                    char model[sizeof(a->pd[0].model)];
                    snprintf(model, sizeof(model), "%s", a->pd[i].model);
                    printers_drv_use(a, model);
                }
            } else if (name[0] && !strcmp(w->key, "pr-default")) {
                const char *c[] = { "lpoptions", "-d", name, NULL };
                printers_do(a, c, tr("It is your default printer now."));
            } else if (name[0] && !strcmp(w->key, "pr-pause")) {
                const char *c[] = { a->pr[a->prsel].enabled ? "cupsdisable" : "cupsenable", name, NULL };
                printers_do(a, c, a->pr[a->prsel].enabled ? tr("Paused.") : tr("Resumed."));
            } else if (name[0] && !strcmp(w->key, "pr-test")) {
                const char *c[] = { "lp", "-d", name, "/usr/share/cups/data/testprint", NULL };
                printers_do(a, c, tr("The test page was sent."));
            } else if (name[0] && !strcmp(w->key, "pr-cancel")) {
                const char *c[] = { "cancel", "-a", name, NULL };
                printers_do(a, c, tr("The jobs are cancelled."));
            } else if (name[0] && !strcmp(w->key, "pr-remove")) {
                const char *c[] = { "lpadmin", "-x", name, NULL };
                printers_do(a, c, tr("The printer is removed."));
            }
            a->win.redraw = true;
        } else if (!strcmp(w->key, "sec-lock")) {
            send_set(a, "lock-now", "1");
        } else if (!strcmp(w->key, "user-name")) {
            launch_sibling("mellagui-term", "-e", "chfn");
        } else if (!strcmp(w->key, "user-pass")) {
            launch_sibling("mellagui-term", "-e", "passwd");
        } else if (!strcmp(w->key, "face-learn")) {
            face_learn_start(a);
        } else if (!strcmp(w->key, "face-forget")) {
            char prints[900];
            if (face_prints_path(prints, sizeof(prints)))
                unlink(prints);                         /* without the file the compositor opens to no face */
            snprintf(a->face_msg, sizeof(a->face_msg), tr("Forgotten."));
        } else if (!strcmp(w->key, "face-toggle")) {
            char v[LM_LOCK_MAX_SECRET + 8];
            snprintf(v, sizeof(v), "%s\t%d", a->pw[0], kv_int(a, "lock-face", 0) ? 0 : 1);
            send_set(a, "lock-face", v);
            memset(v, 0, sizeof(v));
            memset(a->pw, 0, sizeof(a->pw));
            a->face_msg[0] = 0;
        } else if (!strcmp(w->key, "launch")) {
            launch_sibling(w->arg, NULL, NULL);
        } else if (!strcmp(w->key, "met-prev") || !strcmp(w->key, "met-next")) {
            a->mpage = LM_MAX(0, a->mpage + (!strcmp(w->key, "met-next") ? 1 : -1));
        } else if (!strcmp(w->key, "met-reset")) {
            send_set(a, "metrics-reset", "1");
            a->mpend = -1;
        } else if (!strcmp(w->key, "col-edit")) {
            struct colour cols[MAX_COLOURS];
            int n = colour_list(a, cols, MAX_COLOURS), i = atoi(w->arg);
            if (i >= 0 && i < n) {
                a->csel = i;
                snprintf(a->cname, sizeof(a->cname), "%s", cols[i].name);
                a->cr = (int)(cols[i].value >> 16) & 255;
                a->cg = (int)(cols[i].value >> 8) & 255;
                a->cb = (int)cols[i].value & 255;
                colour_set_hex(a);
                a->col_err[0] = 0;
            }
        } else if (!strcmp(w->key, "theme-use")) {
            struct theme_entry th[MAX_THEMES];
            int n = theme_names(a, th, MAX_THEMES), i = atoi(w->arg);
            if (i >= 0 && i < n) {
                send_set(a, "theme-use", th[i].name);
                a->csel = -1;
            }
        } else if (!strcmp(w->key, "th-prev") || !strcmp(w->key, "th-next")) {
            a->tpage = LM_MAX(0, a->tpage + (!strcmp(w->key, "th-next") ? 1 : -1));
        } else if (!strcmp(w->key, "col-prev") || !strcmp(w->key, "col-next")) {
            a->cpage = LM_MAX(0, a->cpage + (!strcmp(w->key, "col-next") ? 1 : -1));
        } else if (!strcmp(w->key, "col-apply")) {
            colour_apply(a);
        } else if (!strcmp(w->key, "col-default") && a->csel >= 0) {
            send_set(a, "theme-del", a->cname);
            a->csel = -1;
        } else if (!strcmp(w->key, "col-reset")) {
            send_set(a, "theme-reset", "1");
            a->csel = -1;
        } else if (!strcmp(w->key, "keys-edit")) {
            char key[16];
            snprintf(key, sizeof(key), "keys-row-%d", atoi(w->arg));
            const char *v = kv_get(a, key), *us = strchr(v, 0x1f);
            if (us) {
                snprintf(a->kcombo, sizeof(a->kcombo), "%.*s", (int)LM_MIN((size_t)(us - v), sizeof(a->kcombo) - 1), v);
                snprintf(a->ksel, sizeof(a->ksel), "%s", a->kcombo);
                snprintf(a->input[2], sizeof(a->input[2]), "%s", us + 1);
                a->keys_err[0] = 0;
            }
        } else if (!strcmp(w->key, "keys-del")) {
            char key[16];
            snprintf(key, sizeof(key), "keys-row-%d", atoi(w->arg));
            const char *v = kv_get(a, key), *us = strchr(v, 0x1f);
            if (us) {
                char combo[64];
                snprintf(combo, sizeof(combo), "%.*s", (int)LM_MIN((size_t)(us - v), sizeof(combo) - 1), v);
                send_set(a, "keys-del", combo);
            }
            a->kcombo[0] = a->ksel[0] = a->input[2][0] = 0;
        } else if (!strcmp(w->key, "keys-prev") || !strcmp(w->key, "keys-next")) {
            send_set_int(a, "keys-page", LM_MAX(0, kv_int(a, "keys-page", 0) + (!strcmp(w->key, "keys-next") ? 1 : -1)));
        } else if (!strcmp(w->key, "keys-record")) {
            a->recording = true;
            send_set(a, "keys-capture", "1");
        } else if (!strcmp(w->key, "keys-act-prev") || !strcmp(w->key, "keys-act-next")) {
            keys_cycle_action(a, !strcmp(w->key, "keys-act-next") ? 1 : -1);
        } else if (!strcmp(w->key, "keys-put")) {
            keys_put(a);
        } else if (!strcmp(w->key, "keys-reset")) {
            send_set(a, "keys-reset", "1");
            a->kcombo[0] = a->ksel[0] = a->input[2][0] = 0;
        } else if (!strcmp(w->key, "dock-sub")) {
            a->dsub = atoi(w->arg);
        } else if (!strcmp(w->key, "dock-prev") || !strcmp(w->key, "dock-next")) {
            a->dpage = LM_MAX(0, a->dpage + (!strcmp(w->key, "dock-next") ? 1 : -1));
        } else if (!strcmp(w->key, "dock-edit")) {
            char key[16];
            snprintf(key, sizeof(key), "dock-%d", atoi(w->arg));
            const char *v = kv_get(a, key), *us1 = strchr(v, 0x1f), *us2 = us1 ? strchr(us1 + 1, 0x1f) : NULL;
            if (us2) {
                snprintf(a->input[4], sizeof(a->input[4]), "%.*s", (int)LM_MIN((size_t)(us1 - v), sizeof(a->input[4]) - 1), v);
                snprintf(a->input[5], sizeof(a->input[5]), "%.*s", (int)LM_MIN((size_t)(us2 - us1 - 1), sizeof(a->input[5]) - 1), us1 + 1);
                snprintf(a->input[6], sizeof(a->input[6]), "%s", us2 + 1);
                a->dock_sel = atoi(w->arg);
                a->dock_err[0] = 0;
            }
        } else if (!strcmp(w->key, "dock-up") || !strcmp(w->key, "dock-down")) {
            char v[24];
            snprintf(v, sizeof(v), "%d" MENU_US "%d", atoi(w->arg), !strcmp(w->key, "dock-up") ? -1 : 1);
            send_set(a, "dock-move", v);
            dock_clear_form(a);
        } else if (!strcmp(w->key, "dock-del")) {
            send_set(a, "dock-del", w->arg);
            dock_clear_form(a);
        } else if (!strcmp(w->key, "dock-reset")) {
            send_set(a, "dock-reset", "1");
            dock_clear_form(a);
            a->dpend[0] = 0;
        } else if (!strcmp(w->key, "sound-tab")) {
            a->sound_tab = atoi(w->arg) == 1 ? 1 : 0;
            if (a->sound_tab == 1)
                send_set(a, "audio-rescan", "1");                         /* ask again: microphones come and go */
            a->focus = -1;
            a->win.redraw = true;
        } else if (!strcmp(w->key, "access-tab")) {
            a->access_tab = LM_CLAMP(atoi(w->arg), 0, 2);
            a->focus = -1;
            a->win.redraw = true;
        } else if (!strcmp(w->key, "gaze-up") || !strcmp(w->key, "gaze-down") || !strcmp(w->key, "gaze-del") ||
                   !strcmp(w->key, "gaze-add") || !strcmp(w->key, "gaze-key") || !strcmp(w->key, "gaze-prog") || !strcmp(w->key, "gaze-reset")) {
            gaze_press(a, w->key, w->arg);
        } else if (!strcmp(w->key, "input-tab")) {
            a->input_tab = atoi(w->arg) == 1 ? 1 : 0;
            a->focus = -1;
            a->win.redraw = true;
        } else if (!strcmp(w->key, "display-tab")) {
            a->display_tab = atoi(w->arg) == 1 ? 1 : 0;
            a->focus = -1;
            a->win.redraw = true;
        } else if (!strcmp(w->key, "theme-tab")) {
            a->theme_tab = (LM_CLAMP(atoi(w->arg), 0, 3) + 3) % 4;       /* the buttons are Font, Colours, Buttons, Sizes */
            a->focus = -1;
            a->win.redraw = true;
        } else if (!strcmp(w->key, "res-prev") || !strcmp(w->key, "res-next")) {
            a->rpage += !strcmp(w->key, "res-next") ? 1 : -1;
            a->focus = -1;
            a->win.redraw = true;
        } else if (!strcmp(w->key, "font-prev") || !strcmp(w->key, "font-next")) {
            a->fpage += !strcmp(w->key, "font-next") ? 1 : -1;
            a->focus = -1;
            a->win.redraw = true;
        } else if (!strcmp(w->key, "theme-accent")) {                     /* the one colour: the Colours part with it selected */
            struct colour cols[MAX_COLOURS];
            int n = colour_list(a, cols, MAX_COLOURS);
            a->theme_tab = 0;
            for (int i = 0; i < n; i++)
                if (!strcmp(cols[i].name, "button-accent")) {
                    a->csel = i;
                    a->cpage = i / COLS_ROWS;
                    snprintf(a->cname, sizeof(a->cname), "%.31s", cols[i].name);
                    a->cr = (int)(cols[i].value >> 16) & 255;
                    a->cg = (int)(cols[i].value >> 8) & 255;
                    a->cb = (int)cols[i].value & 255;
                    colour_set_hex(a);
                    a->col_err[0] = 0;
                }
            a->focus = -1;
            a->win.redraw = true;
        } else if (!strcmp(w->key, "panel-reset")) {
            send_set(a, "panel-order", "");
        } else if (!strcmp(w->key, "launcher-defaults")) {
            send_set(a, "launcher-defaults", "1");
        } else if (!strcmp(w->key, "dock-put")) {
            dock_put(a);
        } else if (!strcmp(w->key, "config-edit")) {
            launch_sibling("mellagui-edit", w->arg, NULL);
        } else if (!strcmp(w->key, "wall-browse")) {
            pick_begin(a);
        } else if (!strcmp(w->key, "config-reload") || !strcmp(w->key, "config-create") || !strcmp(w->key, "saver-now") || !strcmp(w->key, "startup-sound-play")) {
            send_set(a, w->key, "1");
        } else if (!strcmp(w->key, "out-left") || !strcmp(w->key, "out-right")) {
            char names[8][40];
            int n = output_names(a, names), at = -1;
            for (int i = 0; i < n; i++)
                if (!strcmp(names[i], w->arg))
                    at = i;
            int to = at + (!strcmp(w->key, "out-left") ? -1 : 1);
            if (at >= 0 && to >= 0 && to < n) {
                char t[40];
                memcpy(t, names[at], sizeof(t));
                memcpy(names[at], names[to], sizeof(t));
                memcpy(names[to], t, sizeof(t));
                char joined[200] = "";
                for (int i = 0; i < n; i++)
                    snprintf(joined + strlen(joined), sizeof(joined) - strlen(joined), "%s%.39s", i ? "," : "", names[i]);
                send_set(a, "output-order", joined);
            }
        } else if (!strcmp(w->key, "wall-apply")) {
            send_set(a, wall_key(a), a->wall_edited && !strcmp(a->field_key, wall_key(a)) ? a->wall : kv_get(a, wall_key(a)));
            a->wall_edited = false;
        } else if (!strcmp(w->key, "wall-clear")) {
            send_set(a, wall_key(a), "");
            a->wall_edited = false;
        } else if (!strcmp(w->key, "resolution-confirm")) {
            send_set(a, w->key, w->arg);
        } else if (!strcmp(w->key, "layout-up")) {
            idlist_parse(&l, kv_get(a, "layouts"));
            if (idlist_move_up(&l, w->arg)) {
                idlist_format(&l, buf, sizeof(buf));
                send_set(a, "layouts", buf);
            }
        }
        break;
    default:
        break;
    }
}

static void move_focus(struct app *a, int dir)
{
    if (a->nw == 0)
        return;
    int i = a->focus;
    for (int n = 0; n < a->nw; n++) {
        i = (i + dir + a->nw) % a->nw;
        if (i < 0)
            i = a->nw - 1;
        if (focusable(&a->wd[i])) {
            a->focus = i;
            if (a->wd[i].kind == W_TAB) {                       /* the tab that has the focus is in view */
                int y0 = a->wd[i].r.y + a->side_top;
                if (y0 < 4)
                    a->side_top = y0 - 4;
                else if (y0 + a->wd[i].r.h > a->win.bh - 4)
                    a->side_top = y0 + a->wd[i].r.h - a->win.bh + 4;
                side_clamp(a);
            }
            a->win.redraw = true;
            return;
        }
    }
}

/* ---- drawing -------------------------------------------------------------------------------------------------- */

static void fill(struct app *a, struct rect r, uint32_t color)
{
    wlwin_fill(&a->win, r.x, r.y, r.w, r.h, color);
}

static void outline(struct app *a, struct rect r, uint32_t color)
{
    fill(a, (struct rect){ r.x, r.y, r.w, 1 }, color);
    fill(a, (struct rect){ r.x, r.y + r.h - 1, r.w, 1 }, color);
    fill(a, (struct rect){ r.x, r.y, 1, r.h }, color);
    fill(a, (struct rect){ r.x + r.w - 1, r.y, 1, r.h }, color);
}

/* Draws up to max_w pixels of text (clipped on a character boundary), 0 = no limit. */
static void draw_text(struct app *a, int x, int y, const char *s, uint32_t color, int max_w)
{
    s = tr(s);
    wlwin_text(&a->win, x, y, s, 1, color, max_w);
}

static int text_y(const struct rect *r)
{
    return r->y + (r->h - LM_FONT_H) / 2;
}

/* The one-character buttons of the lists (^ v x < >) are drawn as small arrows and a cross instead of letters. */
static bool draw_glyph_button(struct app *a, const struct rect *r, const char *text, uint32_t color)
{
    if (!text || !text[0] || text[1] || !strchr("^vx<>", text[0]))
        return false;
    int cx = r->x + r->w / 2, cy = r->y + r->h / 2, n = 4;
    for (int i = -n; i <= n; i++) {
        int k = i < 0 ? -i : i;
        switch (text[0]) {
        case '^': fill(a, (struct rect){ cx + i - 1, cy - n / 2 + k - 1, 2, 2 }, color); break;      /* a chevron pointing up ... */
        case 'v': fill(a, (struct rect){ cx + i - 1, cy + n / 2 - k - 1, 2, 2 }, color); break;      /* ... down */
        case '<': fill(a, (struct rect){ cx - n / 2 + k - 1, cy + i - 1, 2, 2 }, color); break;      /* ... left */
        case '>': fill(a, (struct rect){ cx + n / 2 - k - 1, cy + i - 1, 2, 2 }, color); break;      /* ... right */
        default:                                                                                     /* a cross */
            fill(a, (struct rect){ cx + i - 1, cy + i - 1, 2, 2 }, color);
            fill(a, (struct rect){ cx + i - 1, cy - i - 1, 2, 2 }, color);
            break;
        }
    }
    return true;
}

static void paint_widget(struct app *a, int idx)
{
    const struct widget *w = &a->wd[idx];
    bool hot = idx == a->hover, focus = idx == a->focus;
    const struct rect *r = &w->r;
    switch (w->kind) {
    case W_HEADING:
        wlwin_text_bold(&a->win, r->x, text_y(r), tr(w->text), 1, COL_ACCENT, w->label_w > 0 ? w->label_w : r->w);
        fill(a, (struct rect){ r->x, r->y + r->h - 2, r->w, 1 }, COL_KEY);
        break;
    case W_LABEL:
        draw_text(a, r->x, text_y(r), w->text, COL_DIM, r->w);
        break;
    case W_NOTE: {                                              /* fine print: smaller type, wrapped to the width, as many lines as the rectangle holds */
        const char *p = tr(w->note ? w->note : w->text);
        int ny = r->y, lh = note_line_h();
        while (*p && ny + lh <= r->y + r->h + 2) {
            int cut = note_cut(p, r->w);
            if (cut <= 0)
                break;
            char line[256];
            snprintf(line, sizeof(line), "%.*s", cut < 255 ? cut : 255, p);
            wlwin_text_small(&a->win, r->x, ny, line, NOTE_SIZE, COL_DIM, r->w);
            p += cut;
            while (*p == ' ')
                p++;
            ny += lh;
        }
        break;
    }
    case W_HELP:                                                /* the small "?" circle */
        wlwin_round_fill(&a->win, r->x, r->y, r->w, r->h, r->w / 2, hot ? COL_ACCENT : COL_KEY);
        draw_text(a, r->x + (r->w - lm_font_text_width("?")) / 2, r->y + (r->h - LM_FONT_H) / 2, "?", hot ? COL_BG : COL_TEXT, 0);
        if (focus)
            outline(a, (struct rect){ r->x - 2, r->y - 2, r->w + 4, r->h + 4 }, COL_ACCENT);
        break;
    case W_TAB: {
        fill(a, *r, w->on ? COL_KEY : (hot ? COL_HOVER : COL_SIDE));
        if (w->on)
            fill(a, (struct rect){ r->x, r->y, 3, r->h }, COL_ACCENT);
        draw_text(a, r->x + 14, text_y(r), w->text, COL_TEXT, r->w - 16);
        if (focus)
            outline(a, *r, COL_ACCENT);
        break;
    }
    case W_CHECK: {
        struct rect b = { r->x, r->y + (r->h - BOX) / 2, BOX, BOX };
        fill(a, b, hot ? COL_HOVER : COL_FIELD);
        outline(a, b, focus ? COL_ACCENT : COL_DIM);
        if (w->on)
            fill(a, (struct rect){ b.x + 4, b.y + 4, BOX - 8, BOX - 8 }, COL_ACCENT);
        draw_text(a, r->x + BOX + 10, text_y(r), w->text, COL_TEXT, r->w - BOX - 10);
        break;
    }
    case W_RADIO: {                                             /* a round radio button: a ring, with a dot in it when it is the chosen one */
        const int d = 16;
        int cy = r->y + (r->h - d) / 2;
        wlwin_round_fill(&a->win, r->x, cy, d, d, d / 2, w->on || focus ? COL_ACCENT : (hot ? COL_TEXT : COL_DIM));
        wlwin_round_fill(&a->win, r->x + 2, cy + 2, d - 4, d - 4, (d - 4) / 2, hot ? COL_HOVER : COL_FIELD);
        if (w->on)
            wlwin_round_fill(&a->win, r->x + 5, cy + 5, d - 10, d - 10, (d - 10) / 2, COL_ACCENT);
        draw_text(a, r->x + 26, text_y(r), w->text, w->on ? COL_TEXT : COL_DIM, r->w - 26);
        if (focus)
            outline(a, (struct rect){ r->x - 2, r->y + 2, r->w, r->h - 4 }, COL_ACCENT);
        break;
    }
    case W_BUTTON:
        wlwin_drop(&a->win, r->x, r->y, r->w, r->h, lm_button_radius(r->h / 2), w->on && !strcmp(w->key, "dbl-try") ? lm_theme.ok : a->press == idx && hot ? COL_DOWN : (hot ? COL_HOVER : COL_KEY));
        if (!draw_glyph_button(a, r, w->text, w->text[0] == 'x' ? lm_theme.alert : COL_TEXT))
            draw_text(a, r->x + (r->w - lm_font_text_width(tr(w->text))) / 2, text_y(r), w->text, COL_TEXT, 0);
        if (focus)
            outline(a, *r, COL_ACCENT);
        break;
    case W_SLIDER: {
        struct rect t = slider_track(w);
        draw_text(a, r->x, text_y(r), w->text, COL_TEXT, (w->label_w ? w->label_w : 150) - 2);
        fill(a, t, COL_KEY);
        int kx = t.x + (int)((double)(w->val - w->lo) / (double)(w->hi - w->lo) * t.w);
        fill(a, (struct rect){ t.x, t.y, kx - t.x, t.h }, COL_ACCENT);
        struct rect knob = { kx - 5, r->y + 4, 10, r->h - 8 };
        fill(a, knob, a->drag == idx ? COL_DOWN : (hot ? COL_HOVER : COL_TEXT));
        if (focus)
            outline(a, (struct rect){ knob.x - 2, knob.y - 2, knob.w + 4, knob.h + 4 }, COL_ACCENT);
        char v[24];
        if (time_slider(w))
            snprintf(v, sizeof(v), "%02d:%02d", w->val / 60, w->val % 60);
        else
            snprintf(v, sizeof(v), "%d%s", w->val, w->unit ? tr(w->unit) : "");
        draw_text(a, t.x + t.w + 12, text_y(r), v, COL_DIM, 0);
        break;
    }
    case W_PASS: {
        draw_text(a, r->x, text_y(r), w->text, COL_TEXT, 170);
        struct rect f = { r->x + 180, r->y + 2, LM_MAX(r->w - 180, 60), r->h - 4 };
        fill(a, f, COL_FIELD);
        outline(a, f, focus ? COL_ACCENT : COL_KEY);
        char dots[LM_LOCK_MAX_SECRET + 3];
        int n = LM_MIN(utf8_count(a->pw[atoi(w->arg)]), (int)sizeof(dots) - 3);
        memset(dots, '*', (size_t)n);
        dots[n] = 0;
        if (focus) {
            dots[n] = '_';
            dots[n + 1] = 0;
        }
        draw_text(a, f.x + 6, f.y + (f.h - LM_FONT_H) / 2, dots, COL_TEXT, f.w - 12);
        break;
    }
    case W_FIELD: {
        fill(a, *r, COL_FIELD);
        outline(a, *r, focus ? COL_ACCENT : COL_KEY);
        const char *key = field_setting(a, w);
        bool edited = a->wall_edited && !strcmp(a->field_key, key);
        if (focus && edited) {
            wltext_paint(&a->win, r->x + 6, r->y + (r->h - LM_FONT_H) / 2, r->w - 12, a->wall, true, COL_TEXT, COL_HOVER, COL_ACCENT);
        } else {
            char shown[240];
            snprintf(shown, sizeof(shown), "%s%s", edited ? a->wall : kv_get(a, key), focus ? "_" : "");
            draw_text(a, r->x + 6, r->y + (r->h - LM_FONT_H) / 2, shown, COL_TEXT, r->w - 12);
        }
        break;
    }
    case W_SWATCH:
        if (w->arg[0] == 'f') {                                           /* a keyboard layout's country flag */
            struct lm_flag_rect fr[LM_FLAG_MAX];
            int n = lm_flag_rects(w->arg + 1, fr);
            for (int k = 0; k < n; k++)
                fill(a, (struct rect){ r->x + fr[k].x, r->y + fr[k].y, fr[k].w, fr[k].h }, fr[k].rgb);
            outline(a, *r, COL_DIM);
            break;
        }
        if (w->arg[0] == 'r') {                                           /* a preview button: as round as the setting says (100 = a circle) */
            int pct = atoi(w->arg + 1);
            wlwin_round_fill(&a->win, r->x, r->y, r->w, r->h, LM_MIN(r->w, r->h) / 2 * pct / 100, (uint32_t)w->val & 0xffffff);
            break;
        }
        fill(a, *r, (uint32_t)w->val & 0xffffff);
        outline(a, *r, COL_DIM);
        break;
    case W_INPUT: {
        const char *buf = a->input[atoi(w->arg)];
        fill(a, *r, COL_FIELD);
        outline(a, *r, focus ? COL_ACCENT : COL_KEY);
        if (focus) {
            wltext_paint(&a->win, r->x + 6, r->y + (r->h - LM_FONT_H) / 2, r->w - 12, buf, true, COL_TEXT, COL_HOVER, COL_ACCENT);
        } else {
            draw_text(a, r->x + 6, r->y + (r->h - LM_FONT_H) / 2, *buf ? buf : w->text, *buf ? COL_TEXT : COL_DIM, r->w - 12);
        }
        break;
    }
    case W_TEXT: {
        draw_text(a, r->x, r->y + 2, w->text, COL_DIM, r->w);
        struct rect f = { r->x, r->y + 20, r->w, 28 };
        fill(a, f, COL_FIELD);
        outline(a, f, focus ? COL_ACCENT : COL_KEY);
        if (focus)
            wltext_paint(&a->win, f.x + 6, f.y + (f.h - LM_FONT_H) / 2, f.w - 12, a->test, true, COL_TEXT, COL_HOVER, COL_ACCENT);
        else
            draw_text(a, f.x + 6, f.y + (f.h - LM_FONT_H) / 2, a->test, COL_TEXT, f.w - 12);
        break;
    }
    }
}

/* Where the page's content ends (the lowest widget right of the list of tabs). */
static int content_bottom(const struct app *a)
{
    int bottom = 0;
    for (int i = 0; i < a->nw; i++)
        if (a->wd[i].kind != W_TAB && a->wd[i].r.x >= SIDE_W && a->wd[i].r.y + a->wd[i].r.h > bottom)
            bottom = a->wd[i].r.y + a->wd[i].r.h;
    return bottom;
}

/* The small print at the bottom ("Changes apply at once ..." and where they are saved) never lies over the page: the whole of it when there is room under the
 * content, else only the line that says where the changes go, else none (a low window, a long page). */
static void paint_footer(struct app *a)
{
    const char *file = kv_get(a, "file");
    bool saved = a->settings && *file;
    int bh = a->win.bh, bottom = content_bottom(a), x = SIDE_W + 20, w = a->win.bw - SIDE_W - 30, lines = 0, top = bh;
    if (bottom + 2 <= bh - (saved ? 44 : 24))
        lines = saved ? 2 : 1;
    else if (saved && bottom + 2 <= bh - 24)
        lines = 1;
    if (lines == 2 || (lines == 1 && !saved)) {
        const char *l1 = !a->settings ? tr("The compositor has no settings interface.")
                       : saved ? tr("Changes apply at once and are saved to:")
                               : tr("Changes apply at once (this session is not saving them).");
        top = bh - (saved ? 44 : 24);
        draw_text(a, x, top, l1, COL_DIM, w);
    }
    if (lines >= 1 && saved) {
        int room = w / LM_FONT_W, len = (int)strlen(file);
        char one[300];
        const char *shown = len > room ? file + (len - room) : file;
        if (lines == 1) {                                               /* (one line: it says what the path is, too) */
            snprintf(one, sizeof(one), tr("Changes are saved to %s"), file);
            len = (int)strlen(one);
            shown = len > room ? one + (len - room) : one;
            top = bh - 24;
        }
        draw_text(a, x, bh - 24, shown, COL_DIM, 0);
    }
    const char *dump = getenv("MELLAGUI_SETTINGS_DUMP");                /* (the tests: what the page and its small print take) */
    if (dump && *dump && !a->pick_open) {
        FILE *f = fopen(dump, "w");
        if (f) {
            int cut_off = 0;                                            /* labels whose text is wider than the room they have (it would be cut at the right) */
            for (int i = 0; i < a->nw; i++)
                if (a->wd[i].kind == W_LABEL && a->wd[i].r.x >= SIDE_W && lm_font_text_width(tr(a->wd[i].text)) > a->wd[i].r.w) {
                    cut_off++;
                    fprintf(f, "cutlabel %s\n", a->wd[i].text);
                }
            fprintf(f, "footer page=%s lines=%d top=%d bottom=%d cut=%d\n", PAGE_NAMES[a->page], lines, top, bottom, cut_off);
            fclose(f);
        }
    }
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    fill(a, (struct rect){ 0, 0, a->win.bw, a->win.bh }, COL_BG);
    fill(a, (struct rect){ 0, 0, SIDE_W, a->win.bh }, COL_SIDE);
    build(a);
    for (int i = 0; i < a->nw; i++)
        paint_widget(a, i);
    {
        struct wlsbar sb = side_bar(a);
        fill(a, (struct rect){ sb.x, 0, sb.w, a->win.bh }, COL_SIDE);               /* (a tab that was longer than its room does not show under it) */
        wlsbar_paint(&a->win, &sb, a->side_drag || wlsbar_has(&sb, a->px, a->py));
    }
    paint_footer(a);
    if (a->help_title[0])
        paint_help(a);
    if (a->pick_open)
        paint_pick(a);
}

/* ---- protocol events -------------------------------------------------------------------------------------- */

static void settings_event(struct wlc *c, uint32_t id, uint32_t op, const union lm_arg *args, void *data)
{
    (void)c; (void)id;
    struct app *a = data;
    if (op == LM_MELLAGUI_SETTINGS_V1_EVT_VALUE) {
        bool changed = strcmp(kv_get(a, args[0].s), args[1].s) != 0;
        kv_set(a, args[0].s, args[1].s);
        if (changed && !strcmp(args[0].s, "font-name") && args[1].s[0]) {    /* ... and the font it chooses */
            lm_font_use(args[1].s);
            if (*kv_get(a, "font-ui-name"))
                lm_font_use_ui(kv_get(a, "font-ui-name"));
            a->win.redraw = true;
        }
        if (changed && !strcmp(args[0].s, "font-ui-name") && args[1].s[0]) {
            lm_font_use_ui(args[1].s);
            a->win.redraw = true;
        }
        if (changed && !strcmp(args[0].s, "theme-colors")) {                 /* the panel wears the palette it edits */
            struct colour cols[MAX_COLOURS];
            char hex[16];
            int n = colour_list(a, cols, MAX_COLOURS);
            for (int i = 0; i < n; i++) {
                snprintf(hex, sizeof(hex), "#%06x", cols[i].value);
                lm_theme_set(cols[i].name, hex);
            }
        }
        if (changed && !strcmp(args[0].s, "lock-timeout"))
            a->sec_minutes = atoi(args[1].s);
        else if (changed && !strcmp(args[0].s, "lock-blank"))
            a->sec_blank = atoi(args[1].s);
        else if (changed && !strcmp(args[0].s, "lock-vt"))
            a->sec_vt = atoi(args[1].s) != 0;
        else if (changed && !strcmp(args[0].s, "lock-start"))
            a->sec_start = atoi(args[1].s) != 0;
    } else if (op == LM_MELLAGUI_SETTINGS_V1_EVT_DONE) {
        if (a->recording && !strcmp(kv_get(a, "keys-capture"), "0")) {      /* the compositor has recorded a combination (or Escape cancelled) */
            a->recording = false;
            if (*kv_get(a, "keys-captured")) {
                snprintf(a->kcombo, sizeof(a->kcombo), "%s", kv_get(a, "keys-captured"));
                a->keys_err[0] = 0;
            }
        }
        a->win.redraw = true;
    }
}

static char *field_buffer(struct app *a, const struct widget *f, size_t *max);

static void pointer_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    build(a);
    if (a->help_title[0] && op != LM_WL_POINTER_EVT_ENTER && op != LM_WL_POINTER_EVT_LEAVE) {      /* the help card is modal */
        help_pointer(a, op, args);
        return;
    }
    if (a->pick_open && op != LM_WL_POINTER_EVT_ENTER && op != LM_WL_POINTER_EVT_LEAVE) {          /* so is the wallpaper picker */
        pick_pointer(a, op, args);
        return;
    }
    if (op == LM_WL_POINTER_EVT_AXIS && args[1].u == 0 && a->px < SIDE_W) {        /* the wheel over the list of tabs */
        double v = lm_fixed_to_double(args[2].f);
        a->side_top += v > 0 ? TAB_PITCH : v < 0 ? -TAB_PITCH : 0;
        side_clamp(a);
        build(a);
        a->win.redraw = true;
        return;
    }
    if (a->side_drag && op == LM_WL_POINTER_EVT_MOTION) {
        a->px = lm_fixed_to_double(args[1].f);
        a->py = lm_fixed_to_double(args[2].f);
        struct wlsbar sb = side_bar(a);
        a->side_top = wlsbar_drag(&sb, a->py, a->side_grab);
        build(a);
        a->win.redraw = true;
        return;
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272) {
        if (args[3].u == 0 && a->side_drag) {
            a->side_drag = false;
            a->win.redraw = true;
            return;
        }
        struct wlsbar sb = side_bar(a);
        if (args[3].u == 1 && wlsbar_has(&sb, a->px, a->py)) {
            int r = wlsbar_press(&sb, a->px, a->py, &a->side_top, &a->side_grab);
            a->side_drag = r == 1;
            build(a);
            a->win.redraw = true;
            return;
        }
    }
    switch (op) {
    case LM_WL_POINTER_EVT_ENTER:
        a->has_pointer = true;
        a->px = lm_fixed_to_double(args[2].f);
        a->py = lm_fixed_to_double(args[3].f);
        break;
    case LM_WL_POINTER_EVT_LEAVE:
        metric_flush(a);
        a->has_pointer = false;
        a->press = a->drag = -1;
        break;
    case LM_WL_POINTER_EVT_MOTION:
        a->px = lm_fixed_to_double(args[1].f);
        a->py = lm_fixed_to_double(args[2].f);
        if (a->drag >= 0)
            slider_drag_to(a, a->drag, a->px);
        if (a->sel_widget >= 0 && a->sel_widget < a->nw) {                          /* dragging in a text field: the selection follows */
            size_t max;
            char *buf = field_buffer(a, &a->wd[a->sel_widget], &max);
            if (buf) {
                wltext_click(buf, (int)a->px - (a->wd[a->sel_widget].r.x + 6), true);
                a->win.redraw = true;
            }
        }
        break;
    case LM_WL_POINTER_EVT_BUTTON:
        a->clip.serial = args[0].u;
        if (args[2].u == 273 && args[3].u == 1) {                     /* BTN_RIGHT on a text field: Cut / Copy / Paste / Clear */
            int idx = widget_at(a, a->px, a->py);
            size_t max;
            char *buf = idx >= 0 && (a->wd[idx].kind == W_INPUT || a->wd[idx].kind == W_FIELD || a->wd[idx].kind == W_TEXT) ?
                        field_buffer(a, &a->wd[idx], &max) : NULL;
            if (buf) {
                a->focus = idx;
                a->menu_widget = idx;
                if (!wlwin_menu(&a->win, wltext_menu(buf)))
                    a->menu_widget = -1;
                a->win.redraw = true;
            }
            break;
        }
        if (args[2].u != 272) /* BTN_LEFT */
            break;
        if (args[3].u == 1) {
            int idx = widget_at(a, a->px, a->py);
            a->press = idx;
            if (idx >= 0 && a->wd[idx].kind == W_BUTTON && !strcmp(a->wd[idx].key, "dbl-try")) {      /* the double-click test: two presses within the time */
                int cur = 400, lo, hi;
                dblclick_metric(a, &cur, &lo, &hi);
                uint32_t t = args[1].u;
                bool dbl = a->dbl_last_ms && t - a->dbl_last_ms < (uint32_t)cur;
                a->dbl_state = dbl ? 2 : 1;
                a->dbl_last_ms = dbl ? 0 : t;                      /* (a third click starts again) */
            }
            if (idx >= 0 && (a->wd[idx].kind == W_INPUT || a->wd[idx].kind == W_FIELD || a->wd[idx].kind == W_TEXT)) {
                size_t max;
                char *buf = field_buffer(a, &a->wd[idx], &max);                   /* the caret goes where it was clicked */
                if (buf) {
                    wltext_click(buf, (int)a->px - (a->wd[idx].r.x + 6), (a->win.mods & LM_MOD_SHIFT) != 0);
                    a->sel_widget = idx;
                }
            }
            if (idx >= 0) {
                a->focus = idx;
                if (a->wd[idx].kind == W_SLIDER) {
                    a->drag = idx;
                    slider_drag_to(a, idx, a->px);
                }
            }
        } else {
            a->sel_widget = -1;
            int idx = widget_at(a, a->px, a->py);
            if (idx >= 0 && idx == a->press && a->drag < 0)
                activate(a, idx);
            metric_flush(a);
            a->press = a->drag = -1;
        }
        a->win.redraw = true;
        break;
    }
    int hover = a->has_pointer ? widget_at(a, a->px, a->py) : -1;
    if (hover != a->hover) {
        a->hover = hover;
        a->win.redraw = true;
    }
}

/* The text a field edits and how much fits (the wallpaper field starts from the compositor's value); NULL for a widget that is no text field
 * (the lock secrets are left out on purpose: no clipboard for them). */
static char *field_buffer(struct app *a, const struct widget *f, size_t *max)
{
    if (f->kind == W_INPUT) {
        int which = atoi(f->arg);
        *max = which == 8 ? 24 : which == 9 ? 180 : which == 0 ? 80 : which == 4 ? 64 : which == 2 || which == 5 ? 250 : which == 3 ? 12 : sizeof(a->input[1]);
        return a->input[which];
    }
    if (f->kind == W_FIELD) {
        const char *key = field_setting(a, f);
        if (!a->wall_edited || strcmp(a->field_key, key)) {
            snprintf(a->wall, sizeof(a->wall), "%s", kv_get(a, key));
            snprintf(a->field_key, sizeof(a->field_key), "%s", key);
            a->wall_edited = true;
        }
        *max = strncmp(key, "wallpaper", 9) ? 24 : sizeof(a->wall);      /* (a workspace's name is short) */
        return a->wall;
    }
    if (f->kind == W_TEXT) {
        *max = sizeof(a->test);
        return a->test;
    }
    return NULL;
}

/* What typing into an input field also does: forget old error messages, let the colour sliders follow the hex text. */
static void field_edited(struct app *a, const struct widget *f)
{
    if (f->kind != W_INPUT)
        return;
    a->keys_err[0] = a->col_err[0] = a->dock_err[0] = 0;
    uint32_t c;
    if (atoi(f->arg) == 3 && lm_theme_parse_color(a->input[3], &c)) {
        a->cr = (int)(c >> 16) & 255;
        a->cg = (int)(c >> 8) & 255;
        a->cb = (int)c & 255;
    }
}

static void menu_event(struct wlwin *w, int index)
{
    struct app *a = w->data;
    int idx = a->menu_widget;
    a->menu_widget = -1;
    build(a);
    if (index < 0 || idx < 0 || idx >= a->nw)
        return;
    size_t max;
    char *buf = field_buffer(a, &a->wd[idx], &max);
    if (!buf)
        return;
    wltext_menu_do(&a->clip, buf, max, index);
    field_edited(a, &a->wd[idx]);
    a->win.redraw = true;
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    switch (op) {
    case LM_WL_KEYBOARD_EVT_KEY: {
        a->clip.serial = args[0].u;
        if (args[3].u == 0)
            break;
        build(a);
        uint32_t ks = lm_keymap_keysym(args[2].u, a->win.mods);
        if (a->help_title[0]) {                                 /* the help card is modal: Esc / Enter / Space close it (not the panel) */
            help_key_event(a, ks);
            break;
        }
        if (a->pick_open) {                                     /* the wallpaper picker: the keys of every Open dialog */
            pick_key(a, ks);
            break;
        }
        struct widget *f = a->focus >= 0 ? &a->wd[a->focus] : NULL;
        bool plain = !(a->win.mods & (LM_MOD_CTRL | LM_MOD_ALT | LM_MOD_SUPER));
        if (ks == LM_KS_Escape) {
            a->win.running = false;
        } else if (ks == LM_KS_Tab) {
            move_focus(a, (a->win.mods & LM_MOD_SHIFT) ? -1 : 1);
        } else if (f && f->kind == W_PASS) {
            if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
                if (atoi(f->arg) == 3)
                    ai_save_key(a);
                else
                    sec_send(a, false);
            } else if (atoi(f->arg) == 3 && (((a->win.mods & LM_MOD_CTRL) && !(a->win.mods & (LM_MOD_ALT | LM_MOD_SUPER)) && (ks == 'v' || ks == 'V')) ||
                                             ((a->win.mods & LM_MOD_SHIFT) && ks == LM_KS_Insert))) {
                ai_paste_key(a);
            } else {
                edit_text(a->pw[atoi(f->arg)], sizeof(a->pw[0]), ks, plain);
                a->sec_err[0] = 0;
            }
            a->win.redraw = true;
        } else if (f && f->kind == W_INPUT) {
            if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
                if (atoi(f->arg) >= 8) {
                    gaze_add_own(a, strchr(a->input[9], '+') != NULL);
                } else if (atoi(f->arg) == 1) {
                    printers_addr_next(a);
                } else if (atoi(f->arg) == 0) {
                    printers_drv_search(a);
                } else if (atoi(f->arg) == 3)
                    colour_apply(a);
                else if (atoi(f->arg) == 2)
                    keys_put(a);
                else
                    dock_put(a);
            } else {
                size_t max;
                char *buf = field_buffer(a, f, &max);
                if (buf && wltext_edit(&a->clip, buf, max, ks, a->win.mods))     /* a caret, a selection, the clipboard (wltext.h) */
                    field_edited(a, f);
            }
            a->win.redraw = true;
        } else if (f && f->kind == W_FIELD) {
            if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
                const char *key = field_setting(a, f);
                send_set(a, key, a->wall_edited && !strcmp(a->field_key, key) ? a->wall : kv_get(a, key));
                a->wall_edited = false;
            } else {
                size_t max;
                char *buf = field_buffer(a, f, &max);                            /* (starts from the compositor's value) */
                if (buf)
                    wltext_edit(&a->clip, buf, max, ks, a->win.mods);
            }
            a->win.redraw = true;
        } else if (f && f->kind == W_TEXT) {
            wltext_edit(&a->clip, a->test, sizeof(a->test), ks, a->win.mods);
            a->win.redraw = true;
        } else if (f && f->kind == W_SLIDER && (ks == LM_KS_Left || ks == LM_KS_Right)) {
            int v = LM_MAX(f->lo, LM_MIN(f->hi, f->val + (ks == LM_KS_Right ? f->step : -f->step)));
            if (v != f->val) {
                slider_set(a, f, v);
                metric_flush(a);
            }
        } else if (f && (ks == LM_KS_Return || ks == LM_KS_KP_Enter || ks == ' ')) {
            activate(a, a->focus);
        } else if (!f && (ks == LM_KS_Down || ks == LM_KS_Right)) {
            move_focus(a, 1);
        }
        break;
    }
    }
}

static void global_event(struct wlwin *w, uint32_t name, const char *iface, uint32_t ver)
{
    struct app *a = w->data;
    if (!strcmp(iface, "mellagui_settings_v1"))
        a->settings = wlc_bind(w->c, w->registry, name, &lm_mellagui_settings_v1_interface, 1, settings_event, a);
    else
        wlclip_global(&a->clip, w, name, iface, ver);
}

/* Every setting on every page has a help text, every "?" opens something, and the texts wrap into the card. */
static int selftest_help(void)
{
    static struct app fa;
    static const struct { const char *k, *v; } kvs[] = {
        { "config-file", "/x/mellagui.conf" }, { "config-status", "exists" },
        { "metrics", "windows.titlebar-height=28:20:64:28 panel.height=32:20:64:32 windows.double-click-ms=400:100:1000:400" },
        { "dock-opts", "enabled=1 autohide=0 icon-size=48 zoom=160 gap=10 margin=8 icon-background=light" },
        { "gaze-bar", "right\x1f" "Right click\x1f" "@right\x1f" "Copy\x1f" "@key Ctrl+C" }, { "config-file", "/tmp/x.conf" },
        { "outputs", "A|1024x600|0,0;B|800x600|1024,0" }, { "resolutions", "1024x600|;800x600|" }, { "resolution", "auto" },
        { "audio-profiles", "p1|Analog|;p2|HDMI|" }, { "sources", "mic1|Built-in microphone;mic2|USB headset" }, { "source", "mic1" }, { "source-volume", "60" }, { "audio-profile", "p1" }, { "sink", "s1" }, { "audio-outs", "default|System default;hw:0|Card 0" },
        { "audio-out", "default" }, { "layouts", "us,ee" }, { "layout", "us" }, { "wallpaper-mode", "fill" }, { "lock-state", "set" },
        { "dock-0", "Files\x1f" "files\x1f" "mellagui-files" }, { "theme-colors", "background=#14171f accent=#6fa8ff button-accent=#4c8dff" }, { "theme-buttons", "colourful" }, { "saver-style", "room" }, { "config-file", "/x/mellagui.conf" },
        { "metrics", "windows.button-roundness=100:0:100:100 windows.double-click-ms=400:100:1000:400" }, { "theme-list", "colorful* graphite light contrast" }, { "font-name", "bitmap" }, { "font-file", "auto" }, { "font-ui", "auto" }, { "scale", "100" }, { "smart", "0" }, { "resolution-now", "1024x600@60" },
    };
    int bad = 0, shown = 0;
    static const struct { enum page pg; int input, sound, theme, display, access; } extra[] = {      /* the second and further parts of the pages with parts */
        { PAGE_COLOURS, 0, 0, 1, 0, 0 }, { PAGE_COLOURS, 0, 0, 2, 0, 0 }, { PAGE_INPUT, 1, 0, 0, 0, 0 }, { PAGE_SOUND, 0, 1, 0, 0, 0 },
        { PAGE_COLOURS, 0, 0, 3, 0, 0 }, { PAGE_DISPLAY, 0, 0, 0, 1, 0 }, { PAGE_ACCESS, 0, 0, 0, 0, 1 }, { PAGE_ACCESS, 0, 0, 0, 0, 2 },
    };
    for (int pgi = 0; pgi < N_PAGES + (int)(sizeof(extra) / sizeof(extra[0])); pgi++) {
        int pg = pgi < N_PAGES ? pgi : (int)extra[pgi - N_PAGES].pg;
        memset(&fa, 0, sizeof(fa));
        for (size_t i = 0; i < sizeof(kvs) / sizeof(kvs[0]); i++)
            kv_set(&fa, kvs[i].k, kvs[i].v);
        fa.page = (enum page)pg;
        if (pgi >= N_PAGES) {
            fa.input_tab = extra[pgi - N_PAGES].input;
            fa.access_tab = extra[pgi - N_PAGES].access;
            fa.sound_tab = extra[pgi - N_PAGES].sound;
            fa.theme_tab = extra[pgi - N_PAGES].theme;
            fa.display_tab = extra[pgi - N_PAGES].display;
        }
        fa.win.bw = 860;
        fa.win.bh = 560;
        fa.focus = fa.hover = fa.press = fa.drag = fa.menu_widget = fa.sel_widget = -1;
        fa.dock_sel = -1;
        build(&fa);
        for (int i = 0; i < fa.nw; i++) {
            const struct widget *w = &fa.wd[i];
            char key[64];
            const char *arg;
            if (help_key(w, key, sizeof(key), &arg)) {
                bool owned = help_exists(key, arg);
                if (!owned && w->kind != W_HEADING) {
                    fprintf(stderr, "selftest: page %s: '%s' (key %s) has no help text\n", PAGE_NAMES[pg], w->text, key);
                    bad++;
                }
                if (owned && w->kind == W_HEADING)
                    shown++;
            }
            if (w->kind == W_HELP) {
                help_open(&fa, w->text, w->arg);
                if (!fa.help_title[0] || !strcmp(fa.help_title, "No help")) {
                    fprintf(stderr, "selftest: page %s: a '?' for %s opens nothing\n", PAGE_NAMES[pg], w->text);
                    bad++;
                }
                struct help_geom *g = calloc(1, sizeof(*g));
                help_geom(&fa, g);
                if (g->visible < 1 || g->card.h > fa.win.bh) {
                    fprintf(stderr, "selftest: the help of %s does not fit the window\n", w->text);
                    bad++;
                }
                free(g);
                fa.help_title[0] = 0;
            }
        }
    }
    if (bad)
        return 1;
    printf("mellagui-settings help selftest ok (%d headings explained)\n", shown);
    return 0;
}

/* ---- command line ----------------------------------------------------------------------------------------- */

static int cli(struct app *a, int argc, char **argv)
{
    if (!a->settings) {
        fprintf(stderr, "mellagui-settings: the compositor has no mellagui_settings_v1\n");
        return 1;
    }
    int bad = 0;
    if (!strcmp(argv[1], "--set")) {
        for (int i = 2; i < argc; i++) {
            char *eq = strchr(argv[i], '=');
            if (!eq) {
                fprintf(stderr, "mellagui-settings: expected KEY=VALUE, got '%s'\n", argv[i]);
                return 2;
            }
            *eq = 0;
            if (!strcmp(argv[i], "lock-set")) {
                fprintf(stderr, "mellagui-settings: set the lock in the panel (a secret on a command line shows up in ps)\n");
                return 2;
            }
            send_set(a, argv[i], eq + 1);
            if (wlc_roundtrip(a->win.c) < 0)
                return 1;
            printf("%s=%s\n", argv[i], kv_get(a, argv[i]));
            if (strcmp(kv_get(a, argv[i]), eq + 1)) {
                fprintf(stderr, "mellagui-settings: '%s=%s' was not accepted as given\n", argv[i], eq + 1);
                bad = 1;
            }
        }
        return bad;
    }
    /* --get [KEY] */
    if (argc > 2) {
        if (!*kv_get(a, argv[2]) && strcmp(argv[2], "file")) {
            fprintf(stderr, "mellagui-settings: unknown setting '%s'\n", argv[2]);
            return 1;
        }
        printf("%s=%s\n", argv[2], kv_get(a, argv[2]));
        return 0;
    }
    for (int i = 0; i < a->nkv; i++)
        printf("%s=%s\n", a->kvs[i].k, a->kvs[i].v);
    return 0;
}

int main(int argc, char **argv)
{
    wlwin_hidpi();                      /* draws through the wlwin_* calls only: sharp on a scaled screen */
    lm_theme_load_env();
    if (argc > 1 && !strcmp(argv[1], "--selftest"))
        return selftest() ? 1 : selftest_help();
    bool cli_mode = argc > 1 && (!strcmp(argv[1], "--get") || !strcmp(argv[1], "--set"));
    if (argc > 1 && !cli_mode) {
        fprintf(stderr, "usage: mellagui-settings [--get [KEY] | --set KEY=VALUE... | --selftest]\n");
        return 2;
    }

    signal(SIGCHLD, SIG_IGN);                           /* the panels started from here are nobody's business afterwards */
    static const struct wlwin_ops ops = { .paint = paint, .global = global_event, .pointer = pointer_event,
                                          .keyboard = keyboard_event, .menu = menu_event };
    struct app a = { .press = -1, .drag = -1, .hover = -1, .focus = -1, .csel = -1, .mpend = -1, .dock_sel = -1, .menu_widget = -1, .sel_widget = -1, .face_fd = -1 };
    wlpicker_init(&a.pick, wlpicker_picture);
    if (wlwin_connect(&a.win, "mellagui-settings", &ops, &a) < 0)
        return 1;
    if (a.settings && wlc_roundtrip(a.win.c) < 0)       /* the value burst that follows the bind */
        return 1;
    if (cli_mode) {
        int rc = cli(&a, argc, argv);
        wlwin_destroy(&a.win);
        return rc;
    }
    if (wlwin_open(&a.win, N_("Settings"), "mellagui.settings", DEFAULT_W, DEFAULT_H, 520, 420) < 0)
        return 1;
    a.win.title_key = N_("Settings");
    wlclip_attach(&a.clip, &a.win);
    page_enter(&a, page_load());                        /* where it was left */
    bool previewing = false;                            /* the gaze buttons' part is open: they are shown at the screen edge */
    while (wlwin_step(&a.win, a.face_fd >= 0 ? 200 : previewing ? 500 : -1)) {
        face_learn_poll(&a);
        bool want = a.page == PAGE_ACCESS && a.access_tab == 2;
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        static int64_t said;
        int64_t now = ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
        if (want ? !previewing || now - said >= 1000 : previewing) {
            send_set(&a, "gaze-preview", want ? "1" : "0");
            wlc_flush(a.win.c);
            said = now;
            previewing = want;
        }
    }
    wlwin_destroy(&a.win);
    return 0;
}
