/* cctvperson.c - see cctvperson.h. */
#include "cctvperson.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "wltext.h"
#include "../src/lang.h"

struct geom {
    int rows;
    struct lm_rect name, file;          /* the fields */
    int list_y, msg_y, say_y;
};

static bool wanted(const char *name)
{
    static const char *const ext[] = { ".jpg", ".jpeg", ".png", ".mp4", ".mkv", ".mov", ".avi", ".webm" };
    const char *dot = strrchr(name, '.');
    for (size_t k = 0; dot && k < sizeof(ext) / sizeof(ext[0]); k++)
        if (!strcasecmp(dot, ext[k]))
            return true;
    return false;
}

static void layout(struct cctv_person_card *c, struct wlwin *w, struct geom *g)
{
    int other = c->known ? 168 : 206;
    g->rows = wlpicker_fit(w->bh, other);
    c->card.w = LM_MIN(560, w->bw - 16);
    c->card.h = LM_MIN(other + g->rows * WLPICKER_ROW_H, w->bh - 16);
    wlcard_center(w, &c->card);
    int x = c->card.x + WLCARD_PAD, wd = c->card.w - 2 * WLCARD_PAD, y = c->card.y + WLCARD_TITLE_H + 6;
    g->name = (struct lm_rect){ 0, 0, 0, 0 };
    if (!c->known) {
        g->name = (struct lm_rect){ x + 60, y, wd - 60, 26 };
        y += 38;
    }
    g->say_y = y;
    g->file = (struct lm_rect){ x, y + LM_FONT_H + 6, wd, 26 };
    g->list_y = g->file.y + 30;
    g->msg_y = c->card.y + c->card.h - WLCARD_PAD - WLCARD_BTN_H - LM_FONT_H - 8;
}

static void say(struct cctv_person_card *c, bool bad, const char *fmt, const char *arg)
{
    snprintf(c->msg, sizeof(c->msg), fmt, arg);
    c->bad = bad;
}

void cctvperson_open(struct cctv_person_card *c, const char *conf, const char *name, const char *folder)
{
    cctvperson_close(c);
    wlpicker_free(&c->pick);
    memset(c, 0, sizeof(*c));
    wlpicker_init(&c->pick, wanted);
    snprintf(c->conf, sizeof(c->conf), "%s", conf);
    cctv_people_dir(c->people, sizeof(c->people), conf);
    const char *home = getenv("HOME");
    snprintf(c->home, sizeof(c->home), "%s", home && *home ? home : "/");
    struct stat st;
    size_t h = strlen(c->home);
    if (stat(folder, &st) || !S_ISDIR(st.st_mode))
        snprintf(c->start, sizeof(c->start), "~/");
    else if (h > 1 && !strncmp(folder, c->home, h) && folder[h] == '/')
        snprintf(c->start, sizeof(c->start), "~%.*s/", PATH_MAX - 4, folder + h);
    else
        snprintf(c->start, sizeof(c->start), "%.*s/", PATH_MAX - 2, folder);
    snprintf(c->file, sizeof(c->file), "%s", c->start);
    wltext_end(c->file);
    if (name) {
        c->known = true;
        snprintf(c->name, sizeof(c->name), "%s", name);
        c->focus = 1;
    }
    wltext_end(c->name);
    c->hot = c->down = -1;
    c->open = true;
}

/* A folder made for a person of whom nothing was got is taken away again. */
static void tidy(struct cctv_person_card *c)
{
    if (!c->made || c->added)
        return;
    char dir[PATH_MAX + CCTV_PERSON_NAME + 2];
    snprintf(dir, sizeof(dir), "%s/%s", c->people, c->learning);
    rmdir(dir);                         /* (only an empty one goes) */
}

static void stop(struct cctv_person_card *c)
{
    if (c->pid <= 0)
        return;
    close(c->fd);
    kill(c->pid, SIGKILL);
    waitpid(c->pid, NULL, 0);
    c->pid = 0;
    tidy(c);
}

void cctvperson_close(struct cctv_person_card *c)
{
    stop(c);
    c->open = false;
}

bool cctvperson_busy(const struct cctv_person_card *c)
{
    return c->pid > 0;
}

/* --learn writes a line with the path of each picture it keeps. */
static void ended(struct cctv_person_card *c)
{
    char head[PATH_MAX + CCTV_PERSON_NAME + 4];
    int n = snprintf(head, sizeof(head), "%s/%s/", c->people, c->learning);
    c->out[c->len] = 0;
    const char *last = "";
    c->added = 0;
    bool faceless = strstr(c->out, "no face clear enough") != NULL, several = strstr(c->out, "more than one face") != NULL;
    for (char *line = strtok(c->out, "\n"); line; line = strtok(NULL, "\n")) {
        if (!strncmp(line, head, (size_t)n))
            c->added++;
        last = line;
    }
    c->done = true;
    if (c->added) {
        snprintf(c->msg, sizeof(c->msg), trn("%d picture of %s added.%s", "%d pictures of %s added.%s", c->added), c->added, c->learning,
                 several ? tr(" Other faces were seen too: look at the pictures.") : "");
        c->bad = false;
    } else if (faceless) {
        say(c, true, "%s", tr("No face clear enough in that file. Try another one."));
    } else {
        say(c, true, tr("It did not work: %.150s"), *last ? last : tr("nothing was said"));
    }
    tidy(c);
}

bool cctvperson_tick(struct cctv_person_card *c)
{
    if (c->pid <= 0)
        return false;
    for (;;) {
        if (c->len > sizeof(c->out) / 2) {      /* (only the newer half of a very long answer is kept) */
            memmove(c->out, c->out + c->len / 2, c->len - c->len / 2);
            c->len -= c->len / 2;
        }
        ssize_t k = read(c->fd, c->out + c->len, sizeof(c->out) - 1 - c->len);
        if (k > 0) {
            c->len += (size_t)k;
            continue;
        }
        if (k < 0 && (errno == EAGAIN || errno == EINTR))
            return false;
        break;
    }
    close(c->fd);
    waitpid(c->pid, NULL, 0);
    c->pid = 0;
    ended(c);
    return true;
}

/* Add: what is in the fields is looked over and the cutting begins. */
static void accept(struct cctv_person_card *c)
{
    char name[sizeof(c->name)], full[PATH_MAX];
    const char *from = c->name;
    while (*from == ' ')
        from++;
    snprintf(name, sizeof(name), "%s", from);
    for (size_t n = strlen(name); n && name[n - 1] == ' '; n--)
        name[n - 1] = 0;
    if (!name[0]) {
        say(c, true, "%s", tr("Write the person's name first."));
        c->focus = 0;
        return;
    }
    if (!cctv_person_name_ok(name)) {
        say(c, true, "%s", tr("A name is shorter than 40 letters, without / and not beginning with a dot."));
        c->focus = 0;
        return;
    }
    struct stat st;
    if (!c->file[0] || c->file[strlen(c->file) - 1] == '/') {
        say(c, true, "%s", tr("Choose a video or a picture from the list."));
        c->focus = 1;
        return;
    }
    lm_resolve_path(c->home, c->file, full, sizeof(full));
    if (stat(full, &st) || !S_ISREG(st.st_mode)) {
        say(c, true, "%s", tr("There is no such file."));
        return;
    }
    if (!faceid_installed()) {
        say(c, true, "%s", tr("The face models are not installed."));
        return;
    }
    static char known[CCTV_PEOPLE_MAX][CCTV_PERSON_NAME];
    int pictures[CCTV_PEOPLE_MAX], n = cctv_people_names(c->people, known, pictures, CCTV_PEOPLE_MAX), at = -1;
    for (int i = 0; i < n; i++)
        if (!strcmp(known[i], name))
            at = i;
    if (at < 0 && n >= CCTV_PEOPLE_MAX) {
        say(c, true, "%s", tr("There is no room for more people."));
        return;
    }
    if (at >= 0 && pictures[at] >= CCTV_PERSON_PICTURES) {
        say(c, true, tr("%s has as many pictures as are read: delete some first."), name);
        return;
    }
    char dir[PATH_MAX + CCTV_PERSON_NAME + 2];
    snprintf(dir, sizeof(dir), "%s/%.*s", c->people, CCTV_PERSON_NAME - 1, name);
    c->made = stat(dir, &st) != 0;
    int p[2];
    if (pipe2(p, O_CLOEXEC) < 0) {
        say(c, true, "%s", tr("It cannot be started."));
        return;
    }
    snprintf(c->learning, sizeof(c->learning), "%.*s", CCTV_PERSON_NAME - 1, name);
    pid_t pid = fork();
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        signal(SIGCHLD, SIG_DFL);
        dup2(p[1], 1);
        dup2(p[1], 2);
        execl("/proc/self/exe", "mellagui-cctv", "--config", c->conf, "--learn", c->learning, full, (char *)NULL);
        _exit(127);
    }
    close(p[1]);
    if (pid < 0) {
        close(p[0]);
        say(c, true, "%s", tr("It cannot be started."));
        return;
    }
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    c->pid = pid;
    c->fd = p[0];
    c->len = 0;
    c->added = 0;
    c->done = false;
    say(c, false, tr("Looking for the faces of %s... A long video takes a while."), c->learning);
}

/* After one file: the same person, another file. */
static void again(struct cctv_person_card *c)
{
    c->known = true;
    snprintf(c->name, sizeof(c->name), "%s", c->learning);
    char *slash = strrchr(c->file, '/');
    if (slash)
        slash[1] = 0;
    wltext_end(c->file);
    wlpicker_reset(&c->pick);
    c->focus = 1;
    c->done = false;
    c->msg[0] = 0;
}

/* The buttons as they are now: Cancel + Add, Stop while it works, then Another file + Done. */
static int buttons(const struct cctv_person_card *c, const char **label)
{
    if (c->pid > 0) {
        label[0] = tr("Stop");
        return 1;
    }
    if (c->done && c->added) {
        label[0] = tr("More");
        label[1] = tr("Done");
        return 2;
    }
    label[0] = tr("Cancel");
    label[1] = tr("Add");
    return 2;
}

static void press(struct cctv_person_card *c, int b)
{
    if (c->pid > 0) {
        stop(c);
        say(c, false, "%s", tr("Stopped: nothing was added."));
    } else if (b == 0 && c->done && c->added) {
        again(c);
    } else if (b == 1 && c->done && c->added) {
        c->open = false;
    } else if (b == 0) {
        c->open = false;
    } else {
        accept(c);
    }
}

void cctvperson_paint(struct cctv_person_card *c, struct wlwin *w, double px, double py)
{
    if (!c->open)
        return;
    struct geom g;
    layout(c, w, &g);
    char title[96];
    if (c->known)
        snprintf(title, sizeof(title), tr("More pictures of %.60s"), c->name);
    else
        snprintf(title, sizeof(title), tr("Add a person"));
    struct wlcard frame;
    wlcard_frame(w, &frame, c->card.w, c->card.h, title, lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    int x = c->card.x + WLCARD_PAD, wd = c->card.w - 2 * WLCARD_PAD;
    if (!c->known) {
        wlwin_text(w, x, g.name.y + (g.name.h - LM_FONT_H) / 2, tr("Name"), 1, lm_theme.text_soft, 56);
        wlwin_round_fill(w, g.name.x, g.name.y, g.name.w, g.name.h, 8, lm_theme.control);
        wltext_paint(w, g.name.x + 8, g.name.y + 5, g.name.w - 16, c->name, c->focus == 0, lm_theme.text_bright, lm_theme.button_hover, lm_theme.accent);
    }
    wlwin_text(w, x, g.say_y, tr("A video or a picture of this person alone:"), 1, lm_theme.text_soft, wd);
    wlwin_round_fill(w, g.file.x, g.file.y, g.file.w, g.file.h, 8, lm_theme.control);
    wltext_paint(w, g.file.x + 8, g.file.y + 5, g.file.w - 16, c->file, c->focus == 1, lm_theme.text_bright, lm_theme.button_hover, lm_theme.accent);
    if (g.rows)
        wlpicker_paint(w, &c->pick, c->home, c->file, g.file.x, g.list_y, g.file.w, g.rows, px, py, true);
    if (c->msg[0])
        wlwin_text(w, x, g.msg_y, c->msg, 1, c->bad ? lm_theme.error : lm_theme.text_bright, wd);
    const char *label[2];
    int n = buttons(c, label);
    uint32_t colour[2] = { lm_theme.btn_slate, lm_theme.btn_blue };
    if (n == 1)
        colour[0] = lm_theme.btn_red;
    wlcard_buttons(w, &frame, label, n, colour, wlcard_button_at(&frame, n, (int)px, (int)py), c->down, lm_theme.on_colour);
}

void cctvperson_key(struct cctv_person_card *c, struct wlwin *w, struct wlclip *clip, uint32_t ks)
{
    struct geom g;
    layout(c, w, &g);
    w->redraw = true;
    bool enter = ks == LM_KS_Return || ks == LM_KS_KP_Enter;
    if (ks == LM_KS_Escape) {
        if (c->pid > 0)
            press(c, 0);
        else
            c->open = false;
        return;
    }
    if (c->pid > 0)
        return;
    if (c->done && c->added) {
        if (enter)
            c->open = false;
        return;
    }
    if (c->focus == 0) {
        if (enter || ks == LM_KS_Tab)
            c->focus = 1;
        else if (wltext_edit(clip, c->name, sizeof(c->name), ks, w->mods))
            c->msg[0] = 0;
        return;
    }
    if (g.rows && (wlpicker_arrow(&c->pick, ks) || ks == LM_KS_Page_Up || ks == LM_KS_Page_Down || (enter && c->pick.sel >= 0))) {
        if (wlpicker_key(&c->pick, c->home, c->file, sizeof(c->file), g.rows, ks) == WLPICKER_OPEN)
            accept(c);
        else
            c->msg[0] = 0;
    } else if (enter) {
        accept(c);
    } else if (ks == LM_KS_Tab) {
        char list[160];
        lm_complete_path(c->home, c->file, sizeof(c->file), true, list, sizeof(list));
        wltext_end(c->file);
        wlpicker_typed(&c->pick);
    } else if (wltext_edit(clip, c->file, sizeof(c->file), ks, w->mods)) {
        c->msg[0] = 0;
        wlpicker_typed(&c->pick);
    }
}

static bool inside(struct lm_rect r, double x, double y)
{
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

void cctvperson_pointer(struct cctv_person_card *c, struct wlwin *w, uint32_t op, const union lm_arg *args, double px, double py)
{
    struct geom g;
    layout(c, w, &g);
    w->redraw = true;
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (g.rows && args[1].u == 0)
            wlpicker_wheel(&c->pick, args[2].f > 0 ? 1 : -1);
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON) {
        if (!wlcard_drag_motion(w, &c->card, px, py))
            wlpicker_motion(&c->pick, c->home, c->file, g.list_y, g.rows, py);
        return;
    }
    if (args[2].u != 272)
        return;
    const char *label[2];
    int n = buttons(c, label), at = wlcard_button_at(&c->card, n, (int)px, (int)py);
    if (args[3].u != 1) {
        int down = c->down;
        c->down = -1;
        wlcard_drag_release(w);
        wlpicker_release(&c->pick);
        if (down >= 0 && down == at)
            press(c, at);
        return;
    }
    if (at >= 0) {
        c->down = at;
        return;
    }
    if (wlcard_drag_press(w, &c->card, px, py) || c->pid > 0 || (c->done && c->added))
        return;                         /* (a click beside the card does nothing: what was typed stays) */
    if (!c->known && inside(g.name, px, py)) {
        c->focus = 0;
        wltext_click(c->name, (int)px - (g.name.x + 8), (w->mods & LM_MOD_SHIFT) != 0);
    } else if (inside(g.file, px, py)) {
        c->focus = 1;
        wltext_click(c->file, (int)px - (g.file.x + 8), (w->mods & LM_MOD_SHIFT) != 0);
    } else if (g.rows) {
        int did = wlpicker_press(&c->pick, c->home, c->file, sizeof(c->file), g.file.x, g.list_y, g.file.w, g.rows, px, py, args[1].u,
                                 (uint32_t)lm_metrics.double_click_ms);
        if (did != WLPICKER_NOTHING) {
            c->focus = 1;
            c->msg[0] = 0;
        }
        if (did == WLPICKER_OPEN)
            accept(c);
    }
}

void cctvperson_dump(struct cctv_person_card *c, struct wlwin *w, FILE *out)
{
    if (!c->open)
        return;
    struct geom g;
    layout(c, w, &g);
    const char *label[2];
    int n = buttons(c, label);
    fprintf(out, "add open=1 known=%d busy=%d done=%d added=%d focus=%d\n", c->known, c->pid > 0, c->done, c->added, c->focus);
    fprintf(out, "addname %s\naddfile %s\naddmsg %s\n", c->name, c->file, c->msg);
    for (int i = 0; i < n; i++) {
        int x, y, bw, bh;
        wlcard_button_rect(&c->card, i, n, &x, &y, &bw, &bh);
        fprintf(out, "addbtn %d %d %d %d %d\n", i, x, y, bw, bh);
    }
}
