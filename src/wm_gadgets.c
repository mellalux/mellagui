/* Part of the window manager (see wm_priv.h): the desktop gadgets and the places kept between runs.
 *
 * A gadget is a program of its own (`mellagui-gadget NAME`, or any program), one process each, and a file NAME.conf in the gadgets folder says how it is
 * run and whether it starts (`autostart`). Four names are known without a file (clipboard, mixer, system, smart): they also have a setting each (`gadget` /
 * `mixer` / `sysinfo` / `smart`, Super+G / V / S / H) that starts and ends them at once, and that writes the file's `autostart`. Its window (app id "mellagui.gadget.NAME") has a role in the wm: no frame, always under every ordinary window, on the workspace where it was switched on or on all of them (the card's menu), not
 * focused by a click (a click only raises it above the other cards: gadget_raise), listed nowhere (win_is_gadget). The card is docked at the top
 * right under the panel, one below the other in the order of the ids, until the user moves it (the program asks for a move with xdg_toplevel.move;
 * the place is remembered by wm_places.c like every program's).
 *
 * The file the places are kept in (gadgets.conf) only has the on-screen keyboard's place now.
 */
#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "launchers.h"
#include "log.h"
#include "wm_priv.h"

static const char *const gadget_names[LM_GADGET_COUNT] = { "clipboard", "mixer", "system", "smart" };

/* Gadgets of other programs: a file NAME.conf in the gadgets folder ($MELLAGUI_GADGET_DIR, else $XDG_CONFIG_HOME/mellagui/gadgets, else
 * ~/.config/mellagui/gadgets) each, with the lines `command = ...` (started like a dock button's: @terminal, ~/, bare mellagui-* ...), `autostart = yes|no`
 * (default yes) and `size = WxH` (what a double click on the title bar goes back to; default 240x120). The program opens a window with the app id
 * "mellagui.gadget.NAME" and from then on is treated like a built-in card. Read once, when the compositor starts. */
#define EXT_NAME 25
#define EXT_CMD 400
static struct gad_ext {
    char name[EXT_NAME];
    char cmd[EXT_CMD];
    int w, h;
    bool autostart;
} ext[LM_GADGET_EXT_MAX];
static int n_ext;
/* The file of one of the four known names: its program (`command`) and size (`size`) replace the usual ones, `autostart` is its on / off (-1 = not said). */
static struct { char cmd[EXT_CMD]; int w, h, autostart; } over[LM_GADGET_COUNT];
static char gadget_dir[600];                                    /* the gadgets folder; "" = none (the headless backend without $MELLAGUI_GADGET_DIR) */

const char *gadget_name(int id)
{
    if (id >= 0 && id < LM_GADGET_COUNT)
        return gadget_names[id];
    if (id >= LM_GADGET_COUNT && id < LM_GADGET_COUNT + n_ext)
        return ext[id - LM_GADGET_COUNT].name;
    return "?";
}

int lm_wm_gadget_by_name(const struct lm_wm *wm, const char *name)
{
    (void)wm;
    if (!name)
        return -1;
    for (int i = 0; i < LM_GADGET_COUNT + n_ext; i++)
        if (!strcmp(name, gadget_name(i)))
            return i;
    return -1;
}

static bool ext_name_ok(const char *n)
{
    size_t len = strlen(n);
    if (len == 0 || len >= EXT_NAME)
        return false;
    for (size_t i = 0; i < len; i++)
        if (!((n[i] >= 'a' && n[i] <= 'z') || (n[i] >= '0' && n[i] <= '9') || n[i] == '-' || n[i] == '_'))
            return false;
    return true;
}

static void ext_read_file(const char *dir, const char *file)
{
    size_t fl = strlen(file);
    if (fl < 6 || strcmp(file + fl - 5, ".conf"))
        return;
    struct gad_ext g = { .autostart = true };                  /* (w = 0: no size given) */
    bool said = false;                                          /* the file has an `autostart` line */
    snprintf(g.name, sizeof(g.name), "%.*s", (int)(fl - 5) < EXT_NAME ? (int)(fl - 5) : EXT_NAME - 1, file);
    if (!ext_name_ok(g.name)) {
        lm_warn("gadgets: %s: the name must be 1..24 letters a-z, digits, - or _, and not a built-in one", file);
        return;
    }
    char path[1000];
    snprintf(path, sizeof(path), "%s/%s", dir, file);
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    char line[EXT_CMD + 40];
    while (fgets(line, sizeof(line), f)) {
        char *nl = strchr(line, '\n');
        if (nl)
            *nl = 0;
        char *eq = strchr(line, '=');
        if (!eq || line[0] == '#' || line[0] == '[')
            continue;
        *eq = 0;
        char *k = line, *v = eq + 1;
        while (*k == ' ' || *k == '\t') k++;
        for (char *e = k + strlen(k); e > k && (e[-1] == ' ' || e[-1] == '\t'); ) *--e = 0;
        while (*v == ' ' || *v == '\t') v++;
        for (char *e = v + strlen(v); e > v && (e[-1] == ' ' || e[-1] == '\t'); ) *--e = 0;
        if (!strcmp(k, "command"))
            snprintf(g.cmd, sizeof(g.cmd), "%s", v);
        else if (!strcmp(k, "autostart"))
            said = true,
            g.autostart = strcmp(v, "no") && strcmp(v, "0") && strcmp(v, "false") && strcmp(v, "off");
        else if (!strcmp(k, "size")) {
            int w, h;
            if (sscanf(v, "%dx%d", &w, &h) == 2 && w >= 40 && w <= 640 && h >= 30 && h <= 1600) {
                g.w = w;
                g.h = h;
            }
        }
    }
    fclose(f);
    for (int i = 0; i < LM_GADGET_COUNT; i++)
        if (!strcmp(g.name, gadget_names[i])) {
            snprintf(over[i].cmd, sizeof(over[i].cmd), "%s", g.cmd);
            over[i].w = g.w;
            over[i].h = g.h;
            over[i].autostart = said ? g.autostart : -1;
            return;
        }
    if (!g.cmd[0]) {
        lm_warn("gadgets: %s has no command", path);
        return;
    }
    if (n_ext >= LM_GADGET_EXT_MAX) {
        lm_warn("gadgets: %s: no room, at most %d cards from the folder", path, LM_GADGET_EXT_MAX);
        return;
    }
    if (!g.w) {
        g.w = 240;
        g.h = 120;
    }
    ext[n_ext++] = g;
}

/* Writes `key = value` into NAME.conf in the gadgets folder, keeping its other lines. A file that is not there is written only when `create` is set
 * (it names the program, so it is like any other gadget's; without that a card started by hand would get a file and start with the compositor). */
static bool conf_write(const char *name, const char *key, const char *value, bool create)
{
    if (!gadget_dir[0])
        return false;
    for (char *p = gadget_dir + 1; ; p++)                       /* the folders on the way */
        if (*p == '/' || !*p) {
            char keep = *p;
            *p = 0;
            mkdir(gadget_dir, 0700);
            *p = keep;
            if (!keep)
                break;
        }
    char path[700], tmp[720], text[4096], line[EXT_CMD + 40];
    snprintf(path, sizeof(path), "%s/%s.conf", gadget_dir, name);
    snprintf(tmp, sizeof(tmp), "%s.%d.tmp", path, (int)getpid());
    size_t n = 0;
    FILE *f = fopen(path, "r");
    while (f && fgets(line, sizeof(line), f)) {
        const char *k = line;
        while (*k == ' ' || *k == '\t')
            k++;
        size_t len = strlen(line);
        size_t kl = strlen(key);
        bool same = !strncmp(k, key, kl) && (k[kl] == ' ' || k[kl] == '\t' || k[kl] == '=');
        if (!same && n + len + 2 < sizeof(text)) {
            memcpy(text + n, line, len);
            n += len;
            if (line[len - 1] != '\n')
                text[n++] = '\n';
        }
    }
    if (f)
        fclose(f);
    else if (create)
        n = (size_t)snprintf(text, sizeof(text), "# A desktop gadget; autostart says whether it is on.\ncommand = mellagui-gadget %s\n", name);
    else
        return false;
    FILE *out = fopen(tmp, "w");
    if (!out)
        return false;
    bool ok = fwrite(text, 1, n, out) == n && fprintf(out, "%s = %s\n", key, value) > 0;
    ok = fclose(out) == 0 && ok;
    if (!ok || rename(tmp, path) < 0) {
        lm_warn("gadgets: cannot write %s", path);
        unlink(tmp);
        return false;
    }
    return true;
}

static void conf_remember(int id, bool on)
{
    if (id < 0 || id >= LM_GADGET_COUNT + n_ext)
        return;
    if (conf_write(gadget_name(id), "autostart", on ? "yes" : "no", true) && id < LM_GADGET_COUNT)
        over[id].autostart = on;
}

/* ---- the workspace a card is on -------------------------------------------------------------------------------------------- */

/* A card's workspace is kept as `desktop = all | 1..8` in its file (without a gadgets folder: in wm->gad[].home). DESK_ALL = every workspace,
 * 0 = never said, else the workspace counted from 1. */
#define DESK_ALL (-1)

static int desk_read(const struct lm_wm *wm, const char *name)
{
    int id = lm_wm_gadget_by_name(wm, name);
    if (!gadget_dir[0])
        return id >= 0 ? wm->gad[id].home : 0;
    char path[700], line[EXT_CMD + 40], val[16];
    snprintf(path, sizeof(path), "%s/%s.conf", gadget_dir, name);
    FILE *f = fopen(path, "r");
    int desk = 0;
    while (f && fgets(line, sizeof(line), f))
        if (sscanf(line, " desktop = %15s", val) == 1) {
            int n = atoi(val);
            desk = !strcmp(val, "all") ? DESK_ALL : n >= 1 && n <= LM_MAX_WORKSPACES ? n : 0;
        }
    if (f)
        fclose(f);
    return desk;
}

static void desk_write(struct lm_wm *wm, const char *name, int desk)
{
    int id = lm_wm_gadget_by_name(wm, name);
    if (id >= 0)
        wm->gad[id].home = desk;
    char val[16];
    if (desk == DESK_ALL)
        snprintf(val, sizeof(val), "all");
    else
        snprintf(val, sizeof(val), "%d", desk);
    conf_write(name, "desktop", val, false);
}

static void desk_apply(struct lm_wm *wm, struct lm_window *w, int desk)
{
    w->all_ws = desk == DESK_ALL;
    w->workspace = desk > 0 ? LM_MIN(desk, ws_count(wm)) - 1 : wm->workspace;
}

/* Is the card on the workspace in view (or on all of them)? */
static bool card_shown(const struct lm_wm *wm, const struct lm_window *w)
{
    return win_is_gadget(w) && win_visible(wm, w);
}

/* The menu's "Show on all workspaces" (`all`) / "Only on this workspace" (the one in view). */
void lm_wm_gadget_desktop(struct lm_wm *wm, const char *name, bool all)
{
    struct lm_window *w;
    lm_list_for_each(w, &wm->windows, link) {
        if (!win_is_gadget(w) || !w->mapped || strcmp(w->app_id + 16, name))
            continue;
        struct lm_rect before = frame_outer(w);
        desk_apply(wm, w, all ? DESK_ALL : wm->workspace + 1);
        desk_write(wm, name, all ? DESK_ALL : wm->workspace + 1);
        damage_rect(wm, &before);
        damage_frame(wm, w);
        update_outputs(wm, w);
        gadgets_redock(wm);
        refresh_pointer(wm);
        return;
    }
}

/* The names of the cards that are on every workspace, ",name,name,": what the cards' menus go by (setting `gadget-desktop`). */
void lm_wm_gadget_desktop_text(const struct lm_wm *wm, char *out, size_t n)
{
    size_t o = (size_t)snprintf(out, n, ",");
    struct lm_window *w;
    lm_list_for_each(w, &wm->windows, link)
        if (win_is_gadget(w) && w->mapped && w->all_ws && o < n)
            o += (size_t)snprintf(out + o, n - o, "%s,", w->app_id + 16);
}

/* A card that is on, but on another workspace, is brought to the one in view (its shortcut). False = it needs no bringing. */
bool lm_wm_gadget_bring(struct lm_wm *wm, int id)
{
    struct lm_window *w = lm_wm_gadget_visible_id(wm, id) ? gadget_window(wm, id) : NULL;
    if (!w || win_visible(wm, w))
        return false;
    lm_wm_gadget_desktop(wm, gadget_name(id), false);
    lm_settings_changed(wm->srv->settings);
    return true;
}

bool lm_wm_gadgets_have_folder(void)
{
    return gadget_dir[0] != 0;
}

static int ext_cmp(const void *a, const void *b)
{
    return strcmp(((const struct gad_ext *)a)->name, ((const struct gad_ext *)b)->name);
}

static void ext_load(struct lm_wm *wm, bool headless)
{
    const char *dir = getenv("MELLAGUI_GADGET_DIR");
    char buf[600];
    if (!dir || !*dir) {
        if (headless)
            return;                                             /* (the tests read a folder only when they name one) */
        const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
        if (xdg && *xdg)
            snprintf(buf, sizeof(buf), "%s/mellagui/gadgets", xdg);
        else if (home && *home)
            snprintf(buf, sizeof(buf), "%s/.config/mellagui/gadgets", home);
        else
            return;
        dir = buf;
    }
    snprintf(gadget_dir, sizeof(gadget_dir), "%s", dir);
    for (int i = 0; i < LM_GADGET_COUNT; i++)
        over[i].autostart = -1;
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)))
            ext_read_file(dir, de->d_name);
        closedir(d);
    }
    /* the four known names: their file says on or off; one that does not yet (settings kept from before the files) gets the present state written */
    for (int i = 0; i < LM_GADGET_COUNT; i++) {
        if (over[i].autostart >= 0)
            wm->gad[i].visible = over[i].autostart;
        else
            conf_remember(i, wm->gad[i].visible);
    }
    qsort(ext, (size_t)n_ext, sizeof(ext[0]), ext_cmp);         /* (docked in the order of the names) */
    for (int i = 0; i < n_ext; i++)
        wm->gad[LM_GADGET_COUNT + i].visible = ext[i].autostart;
}

/* ---- the on-screen keyboard's place, kept between runs ----------------------------------------------------------------------- */

void gadgets_save(struct lm_wm *wm)
{
    const char *path = wm->srv->config.gadgets_path;
    if (!path || !*path)
        return;
    char dir[512], tmp[560];
    if (snprintf(dir, sizeof(dir), "%s", path) >= (int)sizeof(dir) ||
        snprintf(tmp, sizeof(tmp), "%s.%d.tmp", path, (int)getpid()) >= (int)sizeof(tmp))
        return;
    for (char *p = dir + 1; *p; p++) {
        if (*p != '/')
            continue;
        *p = 0;
        if (mkdir(dir, 0755) < 0 && errno != EEXIST)
            return;
        *p = '/';
    }
    FILE *f = fopen(tmp, "w");
    if (!f) {
        lm_warn("gadgets: cannot write %s: %s", tmp, strerror(errno));
        return;
    }
    if (wm->osk_pl.w > 0)                                           /* the on-screen keyboard: top left corner, width and key height */
        fprintf(f, "keyboard %d %d %d %d\n", wm->osk_pl.x, wm->osk_pl.y, wm->osk_pl.w, wm->osk_pl.kh);
    if (wm->osk_keep)
        fputs("keyboard-open\n", f);
    bool ok = !ferror(f);
    if (fclose(f) != 0)
        ok = false;
    if (!ok || rename(tmp, path) < 0) {
        lm_warn("gadgets: cannot save %s: %s", path, strerror(errno));
        unlink(tmp);
    }
}

void gadgets_load(struct lm_wm *wm)
{
    const char *path = wm->srv->config.gadgets_path;
    FILE *f = path && *path ? fopen(path, "r") : NULL;
    if (!f)
        return;
    char line[160], name[24];
    while (fgets(line, sizeof(line), f)) {
        int x, y, w, h;
        if (!strcmp(line, "keyboard-open\n")) {
            wm->osk_keep = true;
            continue;
        }
        if (sscanf(line, "%23s %d %d %d %d", name, &x, &y, &w, &h) != 5 || strcmp(name, "keyboard"))
            continue;
        if (abs(x) <= 20000 && abs(y) <= 20000 && w > 0 && w <= 20000 && h > 0 && h <= 1000) {   /* (clamped to the output when it is laid out) */
            wm->osk_pl.x = x;
            wm->osk_pl.y = y;
            wm->osk_pl.w = w;
            wm->osk_pl.kh = h;
        }
    }
    fclose(f);
}

/* ---- the windows ------------------------------------------------------------------------------------------------------------- */

static int gadget_rank(const struct lm_window *w)
{
    for (int i = 0; i < LM_GADGET_COUNT + n_ext; i++)
        if (w->app_id && !strcmp(w->app_id + 16, gadget_name(i)))
            return i;
    return LM_GADGET_COUNT + n_ext;                             /* (a card nobody listed: after the others) */
}

/* Where the next docked card goes: its right edge, its top, the width of the column so far. */
struct dock_at { int x, y, colw; };

/* Docks the cards of one set: those on every workspace (`ws` < 0) or those of workspace `ws` alone. */
static void redock_set(struct lm_wm *wm, const struct lm_output *o, int ws, struct dock_at *at)
{
    int margin = GADGET_MARGIN;
    for (int rank = 0; rank <= LM_GADGET_COUNT + n_ext; rank++) {
        struct lm_window *w;
        lm_list_for_each(w, &wm->windows, link) {
            if (!win_is_gadget(w) || !w->mapped || WIN(w)->gad_placed || gadget_rank(w) != rank)
                continue;
            if (ws < 0 ? !w->all_ws : w->all_ws || w->workspace != ws)
                continue;
            if (at->y + w->height > o->y + o->height - margin && at->colw > 0) {
                at->x -= at->colw + margin;                     /* a small screen: a new column to the left */
                at->y = o->y + LM_PANEL_HEIGHT + margin;
                at->colw = 0;
            }
            int nx = at->x - w->width, ny = at->y;
            if (nx != w->x || ny != w->y) {
                struct lm_rect before = frame_outer(w);
                w->x = nx;
                w->y = ny;
                damage_rect(wm, &before);
                damage_frame(wm, w);
                update_outputs(wm, w);
            }
            at->y += w->height + margin;
            at->colw = LM_MAX(at->colw, w->width);
        }
    }
}

/* The docked cards (not moved by the user) stack downwards from the top right in the order of the ids; when the next one does not fit below the
 * previous one it starts a new column to its left. The cards that are on every workspace come first, each workspace's own cards go on from there.
 * Run whenever a gadget window comes or goes. */
void gadgets_redock(struct lm_wm *wm)
{
    struct lm_output *o = gadget_output(wm);
    if (!o)
        return;
    struct dock_at all = { o->x + o->width - GADGET_MARGIN, o->y + LM_PANEL_HEIGHT + GADGET_MARGIN, 0 };
    redock_set(wm, o, -1, &all);
    for (int ws = 0; ws < ws_count(wm); ws++) {
        struct dock_at at = all;
        redock_set(wm, o, ws, &at);
    }
}

void gadget_map(struct lm_wm *wm, struct lm_window *w)
{
    struct wm_win *ww = WIN(w);
    struct lm_rect was = { 0, 0, 0, 0 };
    bool was_max = false;
    ww->placed = true;
    if (places_find(wm, w, &was, &was_max)) {
        struct lm_output *o = lm_output_nearest(wm->srv, was.x + was.w / 2.0, was.y + was.h / 2.0);
        w->x = was.x;
        w->y = was.y;
        if (o) {                                                /* (kept on the screen it was on) */
            w->x = LM_CLAMP(w->x, o->x, LM_MAX(o->x + o->width - w->width, o->x));
            w->y = LM_CLAMP(w->y, o->y + LM_PANEL_HEIGHT, LM_MAX(o->y + o->height - w->height, o->y + LM_PANEL_HEIGHT));
        }
        ww->gad_placed = true;
        if (was.w > 0 && was.h > 0 && (was.w != w->width || was.h != w->height))
            send_configure(wm, w, was.w, was.h);
    }
    int rank = gadget_rank(w);
    if (!ww->gad_placed && rank < LM_GADGET_COUNT + n_ext) {      /* a card from the folder (or one whose file names a size) starts at that size */
        int gw = 0, gh = 0;
        if (rank >= LM_GADGET_COUNT) {
            gw = ext[rank - LM_GADGET_COUNT].w;
            gh = ext[rank - LM_GADGET_COUNT].h;
        } else if (over[rank].w > 0) {
            gw = over[rank].w;
            gh = over[rank].h;
        }
        if (gw > 0 && (gw != w->width || gh != w->height))
            send_configure(wm, w, gw, gh);
    }
    /* The workspace: the one its file says. A card that started with the compositor and says none is on all of them, one that was switched on
     * now is on the one in view. */
    const char *name = w->app_id + 16;
    int desk = desk_read(wm, name);
    bool at_start = rank < LM_GADGET_COUNT + n_ext && wm->gad[rank].at_start;
    if (!desk) {
        desk = at_start ? DESK_ALL : wm->workspace + 1;
        desk_write(wm, name, desk);
    }
    if (at_start)
        wm->gad[rank].at_start = false;
    w->mapped = true;
    desk_apply(wm, w, desk);
    w->minimized = false;
    lm_list_remove(&w->link);
    lm_list_insert(&wm->windows, &w->link);                     /* the bottom of the stack: above the wallpaper, below every window */
    gadgets_redock(wm);
    update_outputs(wm, w);
    damage_frame(wm, w);
    refresh_pointer(wm);
    lm_settings_changed(wm->srv->settings);                     /* (`gadget-desktop`) */
}

/* ---- the programs -------------------------------------------------------------------------------------------------------------- */

static struct gad_proc {
    struct lm_wm *wm;
    int id;
    pid_t pid;
} procs[LM_GADGET_TOTAL];

static void proc_exit(void *data, int status, const char *err)
{
    struct gad_proc *p = data;
    if (status != 0)
        lm_warn("gadget %s ended with status %d%s%s", gadget_name(p->id), status, err && *err ? ": " : "", err ? err : "");
    p->pid = 0;
    struct lm_wm *wm = p->wm;
    if (wm && wm->gad[p->id].visible) {                         /* it ended on its own (a crash, or its window was closed): the gadget is off */
        wm->gad[p->id].visible = false;
        if (status == 0)                                        /* (closed, not crashed: it stays off) */
            conf_remember(p->id, false);
        lm_settings_changed(wm->srv->settings);
    }
}

static void proc_start(struct lm_wm *wm, int id)
{
    struct gad_proc *p = &procs[id];
    if (p->pid > 0 && kill(p->pid, 0) == 0)
        return;
    if (getenv("MELLAGUI_NO_GADGET_PROCS"))                          /* (the fuzzer: no program may connect to it) */
        return;
    char spec[96], cmd[PATH_MAX + 64];
    const char *dump = getenv("MELLAGUI_GADGET_DUMP");               /* (the tests: the program writes its state there; an old file would be stale) */
    if (dump && *dump) {
        char path[600];
        snprintf(path, sizeof(path), "%s.%s", dump, gadget_name(id));
        unlink(path);
    }
    snprintf(spec, sizeof(spec), "mellagui-gadget %s", gadget_name(id));
    if (id >= LM_GADGET_COUNT)
        lm_launch_expand(ext[id - LM_GADGET_COUNT].cmd, cmd, sizeof(cmd));
    else
        lm_launch_expand(over[id].cmd[0] ? over[id].cmd : spec, cmd, sizeof(cmd));
    p->wm = wm;
    p->id = id;
    p->pid = lm_server_spawn_watch(wm->srv, cmd, proc_exit, p);
    if (p->pid <= 0) {
        p->pid = 0;
        lm_warn("gadget %s: cannot start %s", gadget_name(id), cmd);
    }
}

static void proc_stop(int id)
{
    struct gad_proc *p = &procs[id];
    if (p->pid > 0)
        kill(-p->pid, SIGTERM);                                 /* the whole process group: the shell and the program */
}

/* At start: the gadgets that are switched on. */
void lm_wm_gadgets_start(struct lm_wm *wm, bool headless)
{
    ext_load(wm, headless);
    for (int i = 0; i < LM_GADGET_COUNT + n_ext; i++) {
        if (!wm->gad[i].visible)
            continue;
        /* The clipboard card is on by default: the headless backend (the tests) starts it only when asked, the others are on only when asked anyway. */
        if (headless && i == LM_GADGET_CLIPBOARD && !getenv("MELLAGUI_GADGETS_PRELOAD"))
            wm->gad[i].visible = false;
        else {
            wm->gad[i].at_start = true;
            proc_start(wm, i);
        }
    }
}

/*
 * Gadgets are sticky: a card that is dragged within GADGET_SNAP of another card's edge (or of the screen's) jumps flush against it. Beside another card it
 * needs to overlap it vertically (within the same reach), above / below it horizontally; a card that touches another one with a side also lines up with
 * it (same left / right / top / bottom edge). A resized edge sticks to the edges that line up with it.
 */
/* Is `w` one of the cards that come along with the one being moved? */
static bool glued_to_grab(const struct lm_wm *wm, const struct lm_window *w)
{
    for (int i = 0; i < wm->glue.n; i++)
        if (wm->glue.win[i] == w)
            return true;
    return false;
}

/* The cards that hang under `win` - their top edge touches its bottom edge (within 2 px, a snap makes it exact) with some width in common - and
 * those that hang under them in turn: dragging the top card carries them all. */
void gadget_glue_begin(struct lm_wm *wm, struct lm_window *win)
{
    wm->glue.n = 0;
    wm->glue.minx = win->x;
    wm->glue.miny = win->y;
    wm->glue.maxx = win->x + win->width;
    wm->glue.maxy = win->y + win->height;
    struct lm_window *queue[LM_GADGET_TOTAL + 1];
    int qh = 0, qt = 0;
    queue[qt++] = win;
    while (qh < qt) {
        const struct lm_window *cur = queue[qh++];
        struct lm_window *other;
        lm_list_for_each(other, &wm->windows, link) {
            if (other == win || !card_shown(wm, other) || glued_to_grab(wm, other) || wm->glue.n >= LM_GADGET_TOTAL)
                continue;
            bool touches = abs(other->y - (cur->y + cur->height)) <= 2 && other->x < cur->x + cur->width && other->x + other->width > cur->x;
            if (!touches)
                continue;
            int i = wm->glue.n++;
            wm->glue.win[i] = other;
            wm->glue.x[i] = other->x;
            wm->glue.y[i] = other->y;
            WIN(other)->gad_placed = true;                      /* (it is not docked any more: nobody moves it but this drag) */
            wm->glue.minx = LM_MIN(wm->glue.minx, other->x);
            wm->glue.miny = LM_MIN(wm->glue.miny, other->y);
            wm->glue.maxx = LM_MAX(wm->glue.maxx, other->x + other->width);
            wm->glue.maxy = LM_MAX(wm->glue.maxy, other->y + other->height);
            if (qt <= LM_GADGET_TOTAL)
                queue[qt++] = other;
        }
    }
}

void gadget_glue_end(struct lm_wm *wm)
{
    for (int i = 0; i < wm->glue.n; i++)
        places_remember(wm, wm->glue.win[i]);                   /* they moved, too: the next start puts them back there */
    wm->glue.n = 0;
}

static void gadget_snap(struct lm_wm *wm, const struct lm_window *self, const struct lm_output *o, int32_t *px, int32_t *py, int32_t w, int32_t h)
{
    int32_t x = *px, y = *py, nx = x, ny = y;
    int bestx = GADGET_SNAP + 1, besty = GADGET_SNAP + 1;
#define TRY_X(c) do { int32_t cand_ = (c); int d_ = abs(cand_ - x); if (d_ < bestx) { bestx = d_; nx = cand_; } } while (0)
#define TRY_Y(c) do { int32_t cand_ = (c); int d_ = abs(cand_ - y); if (d_ < besty) { besty = d_; ny = cand_; } } while (0)
    TRY_X(o->x);
    TRY_X(o->x + o->width - w);
    TRY_Y(o->y + LM_PANEL_HEIGHT);
    TRY_Y(o->y + o->height - h);
    struct lm_window *other;
    lm_list_for_each(other, &wm->windows, link) {
        if (other == self || !card_shown(wm, other) || glued_to_grab(wm, other))
            continue;
        struct lm_rect pr = lm_rect_make(other->x, other->y, other->width, other->height);
        bool vover = y < pr.y + pr.h + GADGET_SNAP && y + h > pr.y - GADGET_SNAP;
        bool hover = x < pr.x + pr.w + GADGET_SNAP && x + w > pr.x - GADGET_SNAP;
        bool side = abs(x - (pr.x + pr.w)) <= GADGET_SNAP || abs(x + w - pr.x) <= GADGET_SNAP;       /* beside it */
        bool stack = abs(y - (pr.y + pr.h)) <= GADGET_SNAP || abs(y + h - pr.y) <= GADGET_SNAP;      /* above / below it */
        if (vover) {
            TRY_X(pr.x + pr.w);
            TRY_X(pr.x - w);
        }
        if (hover) {
            TRY_Y(pr.y + pr.h);
            TRY_Y(pr.y - h);
        }
        if (stack && hover) {                                       /* stacked: the same left or right edge */
            TRY_X(pr.x);
            TRY_X(pr.x + pr.w - w);
        }
        if (side && vover) {                                        /* side by side: the same top or bottom edge */
            TRY_Y(pr.y);
            TRY_Y(pr.y + pr.h - h);
        }
    }
#undef TRY_X
#undef TRY_Y
    *px = nx;
    *py = ny;
}

/* A line (an edge of the card being resized) sticks to the edges that line up with it: the screen's and those of the other cards that it faces.
 * `vertical` = the line is a left/right edge at x = v (the card spans [lo, hi] in y), else a top/bottom edge at y = v (the card spans [lo, hi] in x). */
static int32_t gadget_snap_line(struct lm_wm *wm, const struct lm_window *self, const struct lm_output *o, bool vertical, int32_t v, int32_t lo, int32_t hi)
{
    int32_t best = v;
    int bestd = GADGET_SNAP + 1;
#define TRY_LINE(c) do { int32_t cand_ = (c); int d_ = abs(cand_ - v); if (d_ < bestd) { bestd = d_; best = cand_; } } while (0)
    if (vertical) {
        TRY_LINE(o->x);
        TRY_LINE(o->x + o->width);
    } else {
        TRY_LINE(o->y + LM_PANEL_HEIGHT);
        TRY_LINE(o->y + o->height);
    }
    struct lm_window *other;
    lm_list_for_each(other, &wm->windows, link) {
        if (other == self || !card_shown(wm, other))
            continue;
        struct lm_rect pr = lm_rect_make(other->x, other->y, other->width, other->height);
        if (vertical && lo < pr.y + pr.h + GADGET_SNAP && hi > pr.y - GADGET_SNAP) {
            TRY_LINE(pr.x);
            TRY_LINE(pr.x + pr.w);
        } else if (!vertical && lo < pr.x + pr.w + GADGET_SNAP && hi > pr.x - GADGET_SNAP) {
            TRY_LINE(pr.y);
            TRY_LINE(pr.y + pr.h);
        }
    }
#undef TRY_LINE
    return best;
}

/* A card is moved / resized: the pointer moved by (dx, dy) since the grab began (grab_x/y/w/h = the card back then). */
void gadget_grab_motion(struct lm_wm *wm, struct lm_window *win, double dx, double dy)
{
    struct lm_output *o = gadget_output(wm);
    if (!o)
        return;
    int32_t x = wm->grab_x, y = wm->grab_y, w = wm->grab_w, h = wm->grab_h;
    int32_t right = x + w, bottom = y + h;
    int32_t minw = LM_MAX(win->min_w, 1), minh = LM_MAX(win->min_h, 1);
    int32_t maxw = win->max_w > 0 ? win->max_w : 640, maxh = win->max_h > 0 ? win->max_h : 1600;
    if (wm->grab_kind == GRAB_MOVE) {
        x += (int32_t)dx;
        y += (int32_t)dy;
        gadget_snap(wm, win, o, &x, &y, w, h);
        /* the whole group stays on the screen: the box of the card and what hangs under it is kept inside the output */
        int32_t mx = x - wm->grab_x, my = y - wm->grab_y;
        mx = LM_CLAMP(mx, o->x - wm->glue.minx, LM_MAX(o->x - wm->glue.minx, o->x + o->width - wm->glue.maxx));
        my = LM_CLAMP(my, o->y + LM_PANEL_HEIGHT - wm->glue.miny, LM_MAX(o->y + LM_PANEL_HEIGHT - wm->glue.miny, o->y + o->height - wm->glue.maxy));
        x = wm->grab_x + mx;
        y = wm->grab_y + my;
        if (x == win->x && y == win->y)
            return;
        struct lm_rect before = frame_outer(win);
        win->x = x;
        win->y = y;
        damage_rect(wm, &before);
        damage_frame(wm, win);
        update_outputs(wm, win);
        for (int i = 0; i < wm->glue.n; i++) {                  /* what is glued to it comes along */
            struct lm_window *m = wm->glue.win[i];
            struct lm_rect mb = frame_outer(m);
            m->x = wm->glue.x[i] + mx;
            m->y = wm->glue.y[i] + my;
            damage_rect(wm, &mb);
            damage_frame(wm, m);
            update_outputs(wm, m);
        }
        return;
    }
    uint32_t e = wm->grab_edges;
    if (e & LM_EDGE_RIGHT) {
        int32_t edge = gadget_snap_line(wm, win, o, true, x + w + (int32_t)dx, y, y + h);
        w = LM_CLAMP(edge - x, minw, LM_MIN(maxw, o->x + o->width - x));
    }
    if (e & LM_EDGE_LEFT) {
        int32_t edge = gadget_snap_line(wm, win, o, true, x + (int32_t)dx, y, y + h);
        w = LM_CLAMP(right - edge, minw, LM_MIN(maxw, right - o->x));
    }
    if (e & LM_EDGE_BOTTOM) {
        int32_t edge = gadget_snap_line(wm, win, o, false, y + h + (int32_t)dy, x, x + w);
        h = LM_CLAMP(edge - y, minh, LM_MIN(maxh, o->y + o->height - y));
    }
    if (e & LM_EDGE_TOP) {
        int32_t edge = gadget_snap_line(wm, win, o, false, y + (int32_t)dy, x, x + w);
        h = LM_CLAMP(bottom - edge, minh, LM_MIN(maxh, bottom - o->y - LM_PANEL_HEIGHT));
    }
    win->states |= LM_WINDOW_RESIZING;
    send_configure(wm, win, w, h);                              /* (a left / top edge: lm_wm_window_set_geometry keeps the far edge in place) */
}

/* The size a gadget card starts with (and gets back after a double click on its title bar). */
static void gadget_default_size(int id, int *w, int *h)
{
    if (id >= 0 && id < LM_GADGET_COUNT && over[id].w > 0) {
        *w = over[id].w;
        *h = over[id].h;
        return;
    }
    switch (id) {
    case LM_GADGET_MIXER: *w = LM_MAX(lm_metrics.mixer_width, 210); *h = lm_metrics.mixer_height; break;
    case LM_GADGET_SYSTEM: *w = lm_metrics.sys_width; *h = lm_metrics.sys_height; break;
    case LM_GADGET_SMART: *w = 290; *h = 180; break;
    default:
        if (id >= LM_GADGET_COUNT && id < LM_GADGET_COUNT + n_ext) {
            *w = ext[id - LM_GADGET_COUNT].w;
            *h = ext[id - LM_GADGET_COUNT].h;
            break;
        }
        *w = lm_metrics.gadget_width;
        *h = 26 + 5 * 36 + 8;
        break;
    }
}

/* Double click on the title bar: back to the default size, docked top right. */
void lm_wm_gadget_reset(struct lm_wm *wm, int id)
{
    struct lm_window *w = gadget_window(wm, id);
    if (!w)
        return;
    WIN(w)->gad_placed = false;
    int dw, dh;
    gadget_default_size(id, &dw, &dh);
    if (dw != w->width || dh != w->height)
        send_configure(wm, w, dw, dh);
    gadgets_redock(wm);
    places_forget(wm, w);
}

/* ---- zooming a glued stack ------------------------------------------------------------------------------------------------------------------ */

/* Does `bot` hang on `top` (its top edge touches top's bottom edge with some width in common)? The same test as the one that carries cards along. */
static bool hangs_on(const struct lm_window *top, const struct lm_window *bot)
{
    return abs(bot->y - (top->y + top->height)) <= 2 && bot->x < top->x + top->width && bot->x + bot->width > top->x;
}

/* `origin` and all the cards glued to it - above and below, and what is glued to those - breadth first. Returns their number. */
static int gadget_stack(struct lm_wm *wm, struct lm_window *origin, struct lm_window *list[LM_GADGET_TOTAL])
{
    int n = 0;
    list[n++] = origin;
    for (int head = 0; head < n; head++) {
        struct lm_window *other;
        lm_list_for_each(other, &wm->windows, link) {
            if (!card_shown(wm, other) || n >= LM_GADGET_TOTAL)
                continue;
            bool seen = false;
            for (int i = 0; i < n; i++)
                seen |= list[i] == other;
            if (!seen && (hangs_on(list[head], other) || hangs_on(other, list[head])))
                list[n++] = other;
        }
    }
    return n;
}

/* A click on a card that lies partly under another one: the card, with the cards glued to it (in the order they have among themselves), comes to
 * the top of the cards. The cards as a whole stay under every ordinary window. */
void gadget_raise(struct lm_wm *wm, struct lm_window *w)
{
    struct lm_window *stack[LM_GADGET_TOTAL], *order[LM_GADGET_TOTAL], *c;
    int n = gadget_stack(wm, w, stack), k = 0;
    lm_list_for_each(c, &wm->windows, link)                     /* as they lie now, from the bottom */
        for (int i = 0; i < n; i++)
            if (stack[i] == c)
                order[k++] = c;
    struct lm_list *above = &wm->windows;                       /* the first window that is no card; the head = there is none */
    lm_list_for_each(c, &wm->windows, link)
        if (!win_is_gadget(c) && !win_is_desktop(c)) {
            above = &c->link;
            break;
        }
    struct lm_list *at = above->prev;                           /* already the topmost cards, in this order? */
    int i = k - 1;
    while (i >= 0 && at == &order[i]->link) {
        at = at->prev;
        i--;
    }
    if (i < 0)
        return;
    for (i = 0; i < k; i++) {
        lm_list_remove(&order[i]->link);
        lm_list_append(above, &order[i]->link);                 /* just below `above` */
        damage_frame(wm, order[i]);
    }
}

/* A card was zoomed to `pct` per cent: all the cards glued to it - above and below, and what is glued to those - get the same zoom (the cards are
 * separate programs, they hear it through the setting `gadget-zoom`), and the stack is remembered as it was so that it can be put together again
 * while the cards take their new sizes (gadget_zoomglue_fit): the top of a stack stays where it is, every card below it follows the bottom edge of the
 * one it hangs on. */
void lm_wm_gadget_zoom(struct lm_wm *wm, int id, int pct)
{
    struct lm_window *origin = gadget_window(wm, id);
    if (!origin)
        return;
    struct lm_window *list[LM_GADGET_TOTAL];
    int n = gadget_stack(wm, origin, list);
    for (int i = 1; i < n; i++)                                 /* by the top edge: a card comes after the one it hangs on */
        for (int j = i; j > 0 && (list[j]->y < list[j - 1]->y || (list[j]->y == list[j - 1]->y && list[j]->x < list[j - 1]->x)); j--) {
            struct lm_window *t = list[j];
            list[j] = list[j - 1];
            list[j - 1] = t;
        }
    wm->zoomglue.n = n;
    wm->zoomglue.until = lm_now_ms() + 2500;
    wm->zoomglue.seq++;
    int o = snprintf(wm->zoomglue.text, sizeof(wm->zoomglue.text), "%d:", wm->zoomglue.seq);
    for (int i = 0; i < n; i++) {
        struct lm_window *w = list[i];
        wm->zoomglue.win[i] = w;
        wm->zoomglue.x[i] = w->x;
        wm->zoomglue.y[i] = w->y;
        wm->zoomglue.w[i] = w->width;
        wm->zoomglue.h[i] = w->height;
        wm->zoomglue.parent[i] = -1;
        for (int j = 0; j < i && wm->zoomglue.parent[i] < 0; j++)
            if (hangs_on(list[j], w))
                wm->zoomglue.parent[i] = j;
        if (i > 0)
            WIN(w)->gad_placed = true;                          /* (it is not docked by the wm any more: it hangs on a card) */
        if (o > 0 && (size_t)o < sizeof(wm->zoomglue.text))
            o += snprintf(wm->zoomglue.text + o, sizeof(wm->zoomglue.text) - o, "%s%s=%d", i ? "," : "", w->app_id ? w->app_id + 16 : "", pct);
    }
}

void lm_wm_gadget_zoom_text(const struct lm_wm *wm, char *out, size_t n)
{
    snprintf(out, n, "%s", wm->zoomglue.text);
}

/* A card of the zoomed stack has its new size: every card below another one is put under it again (same distance as before, the sideways offset
 * grows with the width of the card it hangs on). The cards are asked one by one, so this runs once per card that resizes. */
void gadget_zoomglue_fit(struct lm_wm *wm, struct lm_window *w)
{
    if (wm->zoomglue.n <= 0)
        return;
    if (lm_now_ms() > wm->zoomglue.until) {
        wm->zoomglue.n = 0;
        return;
    }
    bool member = false;
    for (int i = 0; i < wm->zoomglue.n; i++)
        member |= wm->zoomglue.win[i] == w;
    if (!member)
        return;
    for (int i = 0; i < wm->zoomglue.n; i++) {
        int p = wm->zoomglue.parent[i];
        if (p < 0)
            continue;
        struct lm_window *par = wm->zoomglue.win[p], *m = wm->zoomglue.win[i];
        int32_t pw0 = LM_MAX(wm->zoomglue.w[p], 1);
        int32_t nx = par->x + (int32_t)((int64_t)(wm->zoomglue.x[i] - wm->zoomglue.x[p]) * par->width / pw0);
        int32_t ny = par->y + par->height + (wm->zoomglue.y[i] - (wm->zoomglue.y[p] + wm->zoomglue.h[p]));
        if (nx == m->x && ny == m->y)
            continue;
        struct lm_rect before = frame_outer(m);
        m->x = nx;
        m->y = ny;
        damage_rect(wm, &before);
        damage_frame(wm, m);
        update_outputs(wm, m);
    }
}

/* SIGUSR1: the smart home card asks its program again (the control socket's `smart refresh`). */
void lm_wm_gadget_refresh(struct lm_wm *wm, int id)
{
    (void)wm;
    if (id >= 0 && id < LM_GADGET_COUNT && procs[id].pid > 0)
        kill(procs[id].pid, SIGUSR1);
}

void gadget_procs_stop(struct lm_wm *wm)
{
    (void)wm;
    for (int i = 0; i < LM_GADGET_COUNT + n_ext; i++) {
        proc_stop(i);
        procs[i].wm = NULL;                                     /* (its exit must not touch the wm any more) */
    }
}

bool lm_wm_gadget_visible_id(const struct lm_wm *wm, int id)
{
    return id >= 0 && id < LM_GADGET_COUNT + n_ext && wm->gad[id].visible;
}

bool lm_wm_gadget_visible(const struct lm_wm *wm)
{
    return lm_wm_gadget_visible_id(wm, LM_GADGET_CLIPBOARD);
}

void lm_wm_set_gadget_id(struct lm_wm *wm, int id, bool visible)
{
    if (id < 0 || id >= LM_GADGET_COUNT + n_ext || wm->gad[id].visible == visible)
        return;
    wm->gad[id].visible = visible;
    wm->gad[id].at_start = false;
    conf_remember(id, visible);
    if (visible) {
        desk_write(wm, gadget_name(id), wm->workspace + 1);     /* a card that is switched on comes to the workspace in view */
        proc_start(wm, id);
    } else {
        proc_stop(id);
    }
    lm_settings_changed(wm->srv->settings);                     /* the panel's checkbox follows Super+G / V / S / H */
}

/* A card's "x": off now and at the next start. */
void lm_wm_gadget_close(struct lm_wm *wm, int id)
{
    if (id < 0 || id >= LM_GADGET_COUNT + n_ext)
        return;
    lm_wm_set_gadget_id(wm, id, false);
    if (id >= LM_GADGET_COUNT)
        conf_remember(id, false);
}

void lm_wm_set_gadget(struct lm_wm *wm, bool visible)
{
    lm_wm_set_gadget_id(wm, LM_GADGET_CLIPBOARD, visible);
}

/* The card's window (global coordinates); false when the program has no window (yet). */
bool lm_wm_gadget_rect_id(const struct lm_wm *wm, int id, struct lm_rect *out)
{
    struct lm_window *w;
    if (id < 0 || id >= LM_GADGET_COUNT + n_ext)
        return false;
    lm_list_for_each(w, &wm->windows, link)
        if (win_is_gadget(w) && w->mapped && !strcmp(w->app_id + 16, gadget_name(id))) {
            *out = lm_rect_make(w->x, w->y, w->width, w->height);
            return true;
        }
    return false;
}

/* The window of a gadget (to give it the keyboard: Super+C). */
struct lm_window *gadget_window(struct lm_wm *wm, int id)
{
    struct lm_window *w;
    lm_list_for_each(w, &wm->windows, link)
        if (win_is_gadget(w) && w->mapped && gadget_rank(w) == id)
            return w;
    return NULL;
}

void damage_panels(struct lm_wm *wm)
{
    if (!wm->srv->backend)
        return;
    struct lm_output *o;
    lm_list_for_each(o, &wm->srv->backend->outputs, link) {
        struct lm_rect r = output_panel_rect(o);
        r.h += LM_PANEL_SHADOW;                         /* (the shadow below it) */
        damage_rect(wm, &r);
    }
    dock_damage(wm);                                    /* (windows come and go here: the dock's "running" dots) */
    tooltip_damage(wm);                                 /* (what it says may have changed) */
}
