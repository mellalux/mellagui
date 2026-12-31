#include "cctvform.h"

#include <stdlib.h>
#include <string.h>

#include "dvrip.h"
#include "font.h"
#include "keymap.h"
#include "metrics.h"
#include "protocol.h"
#include "theme.h"
#include "util.h"
#include "wltext.h"
#include "../src/lang.h"

#define CARD_W 460
#define FIELDS_H 310
#define REMOVE_H 176
#define ROW_Y 44                            /* of the first field, in the card */
#define ROW_STEP 34
#define FIELD_H 28
#define LABEL_W 96
#define SIDE_W 76                           /* the Find and Show buttons */
#define FOUND_ROW 23
#define FIND_H (ROW_Y + CCTVFORM_ROWS * FOUND_ROW + 30 + WLCARD_BTN_H + 2 * WLCARD_PAD)

#define HOT_SHOW 10
#define HOT_FIND 11
#define HOT_ROW 100

static const char *const LABEL[CCTVFORM_N] = { N_("Name"), N_("Address"), N_("Port"), N_("User"), N_("Password") };
static const size_t ROOM[CCTVFORM_N] = { sizeof(((struct cctv_entry *)0)->name), sizeof(((struct cctv_entry *)0)->host), 8, sizeof(((struct cctv_entry *)0)->user),
                                         sizeof(((struct cctv_entry *)0)->pass) };

static void say(struct cctv_form *f, int kind, const char *text)
{
    f->msg_kind = kind;
    snprintf(f->msg, sizeof(f->msg), "%s", text);
}

static void stop_work(struct cctv_form *f)
{
    cctv_try_free(f->trying);
    f->trying = NULL;
    cctv_scan_free(f->scan);
    f->scan = NULL;
}

void cctvform_close(struct cctv_form *f)
{
    stop_work(f);
    explicit_bzero(f->field[CCTVFORM_PASSWORD], sizeof(f->field[0]));
    explicit_bzero(f->result.pass, sizeof(f->result.pass));
    explicit_bzero(f->list, sizeof(f->list));
    f->mode = CCTVFORM_CLOSED;
}

static void begin(struct cctv_form *f, const struct cctv_entry *list, int n, int at, int mode)
{
    cctvform_close(f);
    memset(f, 0, sizeof(*f));
    f->mode = mode;
    f->at = at;
    f->n = LM_CLAMP(n, 0, CCTV_MAX);
    memcpy(f->list, list, (size_t)f->n * sizeof(*list));
    f->hot = f->down = -1;
}

void cctvform_open(struct cctv_form *f, const struct cctv_entry *list, int n, int at)
{
    begin(f, list, n, at, CCTVFORM_FIELDS);
    struct cctv_entry e = { .user = "admin", .port = DV_PORT };
    if (at >= 0 && at < f->n) {
        e = f->list[at];
    } else {
        f->at = -1;
        for (int k = f->n + 1;; k++) {      /* a name that no other camera has */
            snprintf(e.name, sizeof(e.name), tr("Camera%d"), k);
            int i = 0;
            while (i < f->n && strcmp(f->list[i].name, e.name))
                i++;
            if (i == f->n)
                break;
        }
    }
    snprintf(f->field[CCTVFORM_NAME], sizeof(f->field[0]), "%s", e.name);
    snprintf(f->field[CCTVFORM_ADDRESS], sizeof(f->field[0]), "%s", e.host);
    snprintf(f->field[CCTVFORM_PORT], sizeof(f->field[0]), "%d", e.port);
    snprintf(f->field[CCTVFORM_USER], sizeof(f->field[0]), "%s", e.user);
    snprintf(f->field[CCTVFORM_PASSWORD], sizeof(f->field[0]), "%s", e.pass);
    f->focus = f->at < 0 ? CCTVFORM_ADDRESS : CCTVFORM_NAME;
    for (int i = 0; i < CCTVFORM_N; i++)
        wltext_end(f->field[i]);
    if (f->at < 0)
        say(f, 0, tr("Find lists the addresses where a camera answers."));
}

void cctvform_open_remove(struct cctv_form *f, const struct cctv_entry *list, int n, int at)
{
    if (at >= 0 && at < n)
        begin(f, list, n, at, CCTVFORM_REMOVE);
}

void cctvform_error(struct cctv_form *f, const char *text) { say(f, 2, text); }

/* The camera the fields describe (spaces around a word, as a paste often brings, are left out). */
static void entry(const struct cctv_form *f, struct cctv_entry *e)
{
    memset(e, 0, sizeof(*e));
    char word[CCTVFORM_N][128];
    for (int i = 0; i < CCTVFORM_PASSWORD; i++) {
        const char *s = f->field[i];
        while (*s == ' ')
            s++;
        snprintf(word[i], sizeof(word[i]), "%s", s);
        for (size_t n = strlen(word[i]); n && word[i][n - 1] == ' '; n--)
            word[i][n - 1] = 0;
    }
    snprintf(e->name, sizeof(e->name), "%.*s", (int)sizeof(e->name) - 1, word[CCTVFORM_NAME]);
    snprintf(e->host, sizeof(e->host), "%s", word[CCTVFORM_ADDRESS]);
    snprintf(e->user, sizeof(e->user), "%.*s", (int)sizeof(e->user) - 1, word[CCTVFORM_USER]);
    snprintf(e->pass, sizeof(e->pass), "%.*s", (int)sizeof(e->pass) - 1, f->field[CCTVFORM_PASSWORD]);
    const char *p = word[CCTVFORM_PORT];
    if (!*p) {
        e->port = DV_PORT;
    } else {
        char *end;
        long v = strtol(p, &end, 10);
        e->port = !*end && v > 0 && v < 65536 ? (int)v : 0;
    }
}

static int save(struct cctv_form *f)
{
    entry(f, &f->result);
    const char *wrong = cctvconf_check(&f->result, f->list, f->n, f->at, false);
    if (wrong) {
        say(f, 2, wrong);
        return CCTVFORM_NOTHING;
    }
    return CCTVFORM_SAVE;
}

static void test(struct cctv_form *f)
{
    if (f->trying)
        return;                             /* one try at a time */
    struct cctv_entry e;
    entry(f, &e);
    const char *wrong = cctvconf_check(&e, f->list, f->n, f->at, true);
    if (wrong) {
        say(f, 2, wrong);
        return;
    }
    f->trying = cctv_try_start(&e);
    say(f, f->trying ? 0 : 2, f->trying ? tr("Trying to log in...") : tr("The try cannot be started"));
    explicit_bzero(e.pass, sizeof(e.pass));
}

static void find(struct cctv_form *f)
{
    stop_work(f);
    f->mode = CCTVFORM_FIND;
    f->msg[0] = 0;
    memset(&f->found, 0, sizeof(f->found));
    f->sel = f->top = 0;
    f->hot = f->down = -1;
    f->scan = cctv_scan_start();
    if (!f->scan) {
        f->found.done = true;
        snprintf(f->found.msg, sizeof(f->found.msg), tr("The network cannot be looked at"));
    }
}

static void back(struct cctv_form *f)
{
    stop_work(f);
    f->mode = CCTVFORM_FIELDS;
    f->hot = f->down = -1;
}

static void pick(struct cctv_form *f, int i)
{
    if (i < 0 || i >= f->found.n)
        return;
    char port[8];
    snprintf(port, sizeof(port), "%d", f->found.port);
    snprintf(f->field[CCTVFORM_ADDRESS], sizeof(f->field[0]), "%s", f->found.host[i]);
    snprintf(f->field[CCTVFORM_PORT], sizeof(f->field[0]), "%s", port);
    wltext_end(f->field[CCTVFORM_ADDRESS]);
    wltext_end(f->field[CCTVFORM_PORT]);
    back(f);
    f->focus = f->at < 0 ? CCTVFORM_PASSWORD : CCTVFORM_ADDRESS;
    say(f, 0, tr("Give its user name and password, then Test or Save."));
}

bool cctvform_busy(const struct cctv_form *f) { return f->trying || (f->scan && !f->found.done); }

bool cctvform_tick(struct cctv_form *f)
{
    bool changed = false;
    if (f->trying) {
        bool good;
        char msg[240];
        if (cctv_try_done(f->trying, &good, msg, sizeof(msg))) {
            say(f, good ? 1 : 2, msg);
            cctv_try_free(f->trying);
            f->trying = NULL;
            changed = true;
        }
    }
    if (f->scan) {
        struct cctv_scan_status st;
        cctv_scan_status(f->scan, &st);
        if (st.serial != f->found.serial) {
            char chosen[16] = "";
            if (f->sel < f->found.n)
                snprintf(chosen, sizeof(chosen), "%s", f->found.host[f->sel]);
            f->found = st;
            for (int i = 0; i < st.n; i++)          /* (the choice stays with its address when others come in before it) */
                if (!strcmp(st.host[i], chosen) && f->sel > 0)
                    f->sel = i;
            changed = true;
        }
    }
    return changed;
}

/* ---- where things are ---- */

static struct lm_rect field_rect(const struct cctv_form *f, int i)
{
    int w = f->card.w - LABEL_W - 2 * WLCARD_PAD;
    if (i == CCTVFORM_ADDRESS || i == CCTVFORM_PASSWORD)
        w -= SIDE_W + 8;
    else if (i == CCTVFORM_PORT)
        w = 96;
    return (struct lm_rect){ f->card.x + WLCARD_PAD + LABEL_W, f->card.y + ROW_Y + i * ROW_STEP, w, FIELD_H };
}

/* The button beside field i (the address: Find, the password: Show). */
static struct lm_rect side_rect(const struct cctv_form *f, int i)
{
    struct lm_rect r = field_rect(f, i);
    return (struct lm_rect){ r.x + r.w + 8, r.y, SIDE_W, FIELD_H };
}

static struct lm_rect found_rect(const struct cctv_form *f, int row)
{
    return (struct lm_rect){ f->card.x + WLCARD_PAD, f->card.y + ROW_Y + row * FOUND_ROW, f->card.w - 2 * WLCARD_PAD, FOUND_ROW };
}

static int buttons(const struct cctv_form *f, const char **label, uint32_t *colour)
{
    if (f->mode == CCTVFORM_FIELDS) {
        label[0] = tr("Test"), label[1] = tr("Cancel"), label[2] = tr("Save");
        colour[0] = lm_theme.btn_blue, colour[1] = lm_theme.btn_slate, colour[2] = lm_theme.btn_green;
        return 3;
    }
    if (f->mode == CCTVFORM_FIND) {
        label[0] = tr("Again"), label[1] = tr("Back");
        colour[0] = lm_theme.btn_blue, colour[1] = lm_theme.btn_slate;
        return 2;
    }
    label[0] = tr("Cancel"), label[1] = tr("Remove");
    colour[0] = lm_theme.btn_slate, colour[1] = lm_theme.btn_red;
    return 2;
}

static bool in(struct lm_rect r, double x, double y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

static int hot_at(const struct cctv_form *f, double x, double y)
{
    const char *label[3];
    uint32_t colour[3];
    int b = wlcard_button_at(&f->card, buttons(f, label, colour), (int)x, (int)y);
    if (b >= 0)
        return b;
    if (f->mode == CCTVFORM_FIELDS) {
        if (in(side_rect(f, CCTVFORM_ADDRESS), x, y))
            return HOT_FIND;
        if (in(side_rect(f, CCTVFORM_PASSWORD), x, y))
            return HOT_SHOW;
    }
    if (f->mode == CCTVFORM_FIND)
        for (int r = 0; r < CCTVFORM_ROWS && f->top + r < f->found.n; r++)
            if (in(found_rect(f, r), x, y))
                return HOT_ROW + f->top + r;
    return -1;
}

static int press(struct cctv_form *f, int what)
{
    if (f->mode == CCTVFORM_FIELDS) {
        if (what == 0)
            test(f);
        else if (what == 1)
            return CCTVFORM_CANCEL;
        else if (what == 2)
            return save(f);
        else if (what == HOT_FIND)
            find(f);
        else if (what == HOT_SHOW)
            f->show = !f->show;
    } else if (f->mode == CCTVFORM_FIND) {
        if (what == 0)
            find(f);
        else if (what == 1)
            back(f);
        else if (what >= HOT_ROW)
            pick(f, what - HOT_ROW);
    } else if (what == 0) {
        return CCTVFORM_CANCEL;
    } else if (what == 1) {
        return CCTVFORM_REMOVE_IT;
    }
    return CCTVFORM_NOTHING;
}

/* ---- painting ---- */

/* Words in at most `lines` lines. */
static void wrapped(struct wlwin *w, int x, int y, int width, int lines, const char *text, uint32_t ink)
{
    for (int i = 0; i < lines && *text; i++) {
        int len = (int)strlen(text), fit = lm_font_ui_cells_get() ? width / LM_FONT_W : lm_font_fit(text, width);
        if (len > fit && i + 1 < lines) {
            int cut = fit;
            while (cut > fit / 2 && text[cut] != ' ')
                cut--;
            fit = cut > fit / 2 ? cut : fit;
        }
        char line[256];
        snprintf(line, sizeof(line), "%.*s", LM_MIN(len, fit), text);
        wlwin_text(w, x, y + i * (LM_FONT_H + 2), line, 1, ink, width);
        text += LM_MIN(len, fit);
        while (*text == ' ')
            text++;
    }
}

static void side_button(struct cctv_form *f, struct wlwin *w, int field, const char *label, int hot)
{
    struct lm_rect r = side_rect(f, field);
    wlcard_drop(w, r.x, r.y, r.w, r.h, lm_theme.btn_teal, f->hot == hot, f->down == hot, label, lm_theme.on_colour);
}

void cctvform_paint(struct cctv_form *f, struct wlwin *w)
{
    if (f->mode == CCTVFORM_CLOSED)
        return;
    char title[96];
    if (f->mode == CCTVFORM_FIND)
        snprintf(title, sizeof(title), tr("Cameras on the network"));
    else if (f->mode == CCTVFORM_REMOVE)
        snprintf(title, sizeof(title), tr("Remove %s?"), f->list[f->at].name);
    else if (f->at < 0)
        snprintf(title, sizeof(title), tr("Add a camera"));
    else
        snprintf(title, sizeof(title), tr("Edit %s"), f->list[f->at].name);
    f->card.w = CARD_W;
    f->card.h = f->mode == CCTVFORM_FIELDS ? FIELDS_H : f->mode == CCTVFORM_FIND ? FIND_H : REMOVE_H;
    wlcard_center(w, &f->card);
    wlcard_frame(w, &f->card, f->card.w, f->card.h, title, lm_theme.accent, lm_theme.bar, lm_theme.accent);
    struct wlcard *c = &f->card;
    if (f->mode == CCTVFORM_FIELDS) {
        for (int i = 0; i < CCTVFORM_N; i++) {
            struct lm_rect r = field_rect(f, i);
            wlwin_text(w, c->x + WLCARD_PAD, r.y + (r.h - LM_FONT_H) / 2, tr(LABEL[i]), 1, lm_theme.text, LABEL_W - 8);
            if (f->focus == i)
                wlwin_round_fill(w, r.x - 2, r.y - 2, r.w + 4, r.h + 4, 16, lm_theme.accent);
            wlwin_round_fill(w, r.x, r.y, r.w, r.h, 14, lm_theme.background);
            if (i == CCTVFORM_PASSWORD && !f->show)
                wltext_paint_secret(w, r.x + 12, r.y + (r.h - LM_FONT_H) / 2, r.w - 24, f->field[i], f->focus == i, lm_theme.text_soft, lm_theme.button_hover,
                                    lm_theme.text_soft);
            else
                wltext_paint(w, r.x + 12, r.y + (r.h - LM_FONT_H) / 2, r.w - 24, f->field[i], f->focus == i, lm_theme.text_soft, lm_theme.button_hover,
                             lm_theme.text_soft);
        }
        side_button(f, w, CCTVFORM_ADDRESS, tr("Find"), HOT_FIND);
        side_button(f, w, CCTVFORM_PASSWORD, f->show ? tr("Hide") : tr("Show"), HOT_SHOW);
        wrapped(w, c->x + WLCARD_PAD, c->y + ROW_Y + CCTVFORM_N * ROW_STEP + 4, c->w - 2 * WLCARD_PAD, 2, f->msg,
                f->msg_kind == 1 ? lm_theme.ok : f->msg_kind == 2 ? lm_theme.error : lm_theme.text_dim);
    } else if (f->mode == CCTVFORM_FIND) {
        struct lm_rect first = found_rect(f, 0);
        wlwin_round_fill(w, first.x, first.y, first.w, CCTVFORM_ROWS * FOUND_ROW, 8, lm_theme.background);
        f->top = LM_CLAMP(f->top, 0, LM_MAX(f->found.n - CCTVFORM_ROWS, 0));
        for (int row = 0; row < CCTVFORM_ROWS && f->top + row < f->found.n; row++) {
            int i = f->top + row;
            struct lm_rect r = found_rect(f, row);
            bool on = i == f->sel;
            if (on || f->hot == HOT_ROW + i)
                wlwin_round_fill(w, r.x + 2, r.y + 1, r.w - 4, r.h - 2, 6, on ? lm_theme.accent : lm_theme.button_hover);
            uint32_t ink = on ? 0xffffff : lm_theme.text_soft;
            wlwin_text(w, r.x + 12, r.y + (r.h - LM_FONT_H) / 2, f->found.host[i], 1, ink, 0);
            for (int k = 0; k < f->n; k++)
                if (!strcmp(f->list[k].host, f->found.host[i]) && f->list[k].port == f->found.port) {
                    char text[80];
                    snprintf(text, sizeof(text), tr("in the list: %s"), f->list[k].name);
                    wlwin_text(w, r.x + 160, r.y + (r.h - LM_FONT_H) / 2, text, 1, ink, r.w - 170);
                    break;
                }
        }
        char status[200];
        if (f->found.msg[0])
            snprintf(status, sizeof(status), "%s", f->found.msg);
        else if (!f->found.done)
            snprintf(status, sizeof(status), tr("Looking... %d so far"), f->found.n);
        else if (!f->found.n)
            snprintf(status, sizeof(status), tr("Nothing answers on port %d"), f->found.port);
        else
            snprintf(status, sizeof(status), trn("%d answer on port %d - click one", "%d answers on port %d - click one", f->found.n), f->found.n, f->found.port);
        wlwin_text(w, c->x + WLCARD_PAD, first.y + CCTVFORM_ROWS * FOUND_ROW + 8, status, 1, f->found.msg[0] ? lm_theme.error : lm_theme.text_dim,
                   c->w - 2 * WLCARD_PAD);
    } else {
        wrapped(w, c->x + WLCARD_PAD, c->y + ROW_Y + 4, c->w - 2 * WLCARD_PAD, 3,
                tr("It is taken out of the list, with the small pictures of its positions. Recordings and snapshots stay, and nothing is changed in the camera."),
                lm_theme.text);
        if (f->msg[0])
            wrapped(w, c->x + WLCARD_PAD, c->y + ROW_Y + 4 + 3 * (LM_FONT_H + 2), c->w - 2 * WLCARD_PAD, 1, f->msg, lm_theme.error);
    }
    const char *label[3];
    uint32_t colour[3];
    int n = buttons(f, label, colour);
    if (f->mode == CCTVFORM_FIELDS && f->trying)
        colour[0] = lm_theme.control;
    wlcard_buttons(w, c, label, n, colour, f->hot, f->down, lm_theme.on_colour);
}

/* ---- events ---- */

/* The text of a field was changed: what was said about the old one does not hold. */
static void edited(struct cctv_form *f)
{
    cctv_try_free(f->trying);
    f->trying = NULL;
    f->msg[0] = 0;
}

int cctvform_key(struct cctv_form *f, struct wlwin *w, struct wlclip *clip, uint32_t ks)
{
    bool ctrl = (w->mods & LM_MOD_CTRL) != 0, shift = (w->mods & LM_MOD_SHIFT) != 0, enter = ks == LM_KS_Return || ks == LM_KS_KP_Enter;
    w->redraw = true;
    if (f->mode == CCTVFORM_REMOVE)
        return ks == LM_KS_Escape ? CCTVFORM_CANCEL : enter ? CCTVFORM_REMOVE_IT : CCTVFORM_NOTHING;
    if (f->mode == CCTVFORM_FIND) {
        if (ks == LM_KS_Escape || ks == LM_KS_BackSpace)
            back(f);
        else if (enter)
            pick(f, f->sel);
        else if (ks == LM_KS_Up || ks == LM_KS_Down) {
            f->sel = LM_CLAMP(f->sel + (ks == LM_KS_Up ? -1 : 1), 0, LM_MAX(f->found.n - 1, 0));
            f->top = LM_CLAMP(f->top, f->sel - CCTVFORM_ROWS + 1, f->sel);
        }
        return CCTVFORM_NOTHING;
    }
    if (ks == LM_KS_Escape)
        return CCTVFORM_CANCEL;
    if (enter)
        return save(f);
    if (ks == LM_KS_Tab || ks == LM_KS_Up || ks == LM_KS_Down) {
        int by = ks == LM_KS_Up || (ks == LM_KS_Tab && shift) ? -1 : 1;
        f->focus = (f->focus + by + CCTVFORM_N) % CCTVFORM_N;
        wltext_select_all(f->field[f->focus]);
        return CCTVFORM_NOTHING;
    }
    if (f->focus == CCTVFORM_PASSWORD && !f->show &&               /* a hidden password does not go to the clipboard */
        ((ctrl && (ks == 'c' || ks == 'C' || ks == 'x' || ks == 'X' || ks == LM_KS_Insert)) || (shift && ks == LM_KS_Delete)))
        return CCTVFORM_NOTHING;
    char before[128];
    snprintf(before, sizeof(before), "%s", f->field[f->focus]);
    wltext_edit(clip, f->field[f->focus], ROOM[f->focus], ks, w->mods);
    if (strcmp(before, f->field[f->focus]))
        edited(f);
    explicit_bzero(before, sizeof(before));
    return CCTVFORM_NOTHING;
}

int cctvform_pointer(struct cctv_form *f, struct wlwin *w, uint32_t op, const union lm_arg *args, double px, double py, bool *menu)
{
    *menu = false;
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (f->mode == CCTVFORM_FIND && args[1].u == 0) {
            f->top = LM_CLAMP(f->top + (lm_fixed_to_double(args[2].f) > 0 ? 1 : -1), 0, LM_MAX(f->found.n - CCTVFORM_ROWS, 0));
            w->redraw = true;
        }
        return CCTVFORM_NOTHING;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON) {
        if (wlcard_drag_motion(w, &f->card, px, py))
            return CCTVFORM_NOTHING;
        int h = hot_at(f, px, py);
        if (h != f->hot) {
            f->hot = h;
            w->redraw = true;
        }
        return CCTVFORM_NOTHING;
    }
    uint32_t button = args[2].u;
    bool down = args[3].u == 1;
    w->redraw = true;
    if (!down) {
        wlcard_drag_release(w);
        int was = f->down;
        f->down = -1;
        return button == 272 && was >= 0 && was == hot_at(f, px, py) ? press(f, was) : CCTVFORM_NOTHING;
    }
    if (button == 272) {
        f->down = hot_at(f, px, py);
        if (f->down >= 0)
            return CCTVFORM_NOTHING;
        if (wlcard_drag_press(w, &f->card, px, py))
            return CCTVFORM_NOTHING;
    }
    if (f->mode != CCTVFORM_FIELDS || (button != 272 && button != 273))
        return CCTVFORM_NOTHING;
    for (int i = 0; i < CCTVFORM_N; i++) {
        struct lm_rect r = field_rect(f, i);
        if (!in(r, px, py))
            continue;
        f->focus = i;
        bool hidden = i == CCTVFORM_PASSWORD && !f->show;
        if (button == 273) {
            const char *entries = wltext_menu(f->field[i]);
            if (hidden)                     /* (no Cut and no Copy) */
                entries = f->field[i][0] ? tr("~Cut\n~Copy\nPaste\nSelect all\nClear") : entries;
            *menu = wlwin_menu(w, entries);
        } else if (hidden) {
            wltext_click_secret(f->field[i], (int)px - (r.x + 12), (w->mods & LM_MOD_SHIFT) != 0);
        } else {
            wltext_click(f->field[i], (int)px - (r.x + 12), (w->mods & LM_MOD_SHIFT) != 0);
        }
    }
    return CCTVFORM_NOTHING;
}

void cctvform_menu(struct cctv_form *f, struct wlclip *clip, int index)
{
    if (f->mode != CCTVFORM_FIELDS || index < 0)
        return;
    if (f->focus == CCTVFORM_PASSWORD && !f->show && index < 2)
        return;
    char before[128];
    snprintf(before, sizeof(before), "%s", f->field[f->focus]);
    wltext_menu_do(clip, f->field[f->focus], ROOM[f->focus], index);
    if (strcmp(before, f->field[f->focus]))
        edited(f);
    explicit_bzero(before, sizeof(before));
}

static void dump_rect(FILE *out, const char *what, int i, struct lm_rect r)
{
    fprintf(out, "%s %d %d %d %d %d\n", what, i, r.x, r.y, r.w, r.h);
}

void cctvform_dump(const struct cctv_form *f, FILE *out)
{
    fprintf(out, "form mode=%d at=%d focus=%d show=%d kind=%d busy=%d\n", f->mode, f->at, f->focus, f->show, f->msg_kind, cctvform_busy(f));
    if (f->mode == CCTVFORM_CLOSED)
        return;
    fprintf(out, "formmsg %s\n", f->msg);
    const char *label[3];
    uint32_t colour[3];
    int n = buttons(f, label, colour);
    for (int i = 0; i < n; i++) {
        struct lm_rect r;
        wlcard_button_rect(&f->card, i, n, &r.x, &r.y, &r.w, &r.h);
        dump_rect(out, "fbtn", i, r);
    }
    if (f->mode == CCTVFORM_FIELDS) {
        for (int i = 0; i < CCTVFORM_N; i++) {
            dump_rect(out, "ffield", i, field_rect(f, i));
            if (i == CCTVFORM_PASSWORD)
                fprintf(out, "fvalue %d %zu letters\n", i, strlen(f->field[i]));
            else
                fprintf(out, "fvalue %d %s\n", i, f->field[i]);
        }
        dump_rect(out, "fside", CCTVFORM_ADDRESS, side_rect(f, CCTVFORM_ADDRESS));
        dump_rect(out, "fside", CCTVFORM_PASSWORD, side_rect(f, CCTVFORM_PASSWORD));
    }
    if (f->mode == CCTVFORM_FIND) {
        fprintf(out, "found n=%d done=%d sel=%d\n", f->found.n, f->found.done, f->sel);
        for (int r = 0; r < CCTVFORM_ROWS && f->top + r < f->found.n; r++) {
            dump_rect(out, "frow", f->top + r, found_rect(f, r));
            fprintf(out, "fhost %d %s\n", f->top + r, f->found.host[f->top + r]);
        }
    }
}
