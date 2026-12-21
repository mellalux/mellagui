/* writer.c - see writer.h. */
#include "writer.h"

#include <stdio.h>

#include "theme.h"
#include "wltext.h"

static const struct { int x, y, w; const char *label; } box[WR_COUNT] = {
    [WR_LEN1] = { 84, 38, 52, "1" }, [WR_LEN2] = { 140, 38, 52, "1/2" }, [WR_LEN4] = { 196, 38, 52, "1/4" }, [WR_LEN8] = { 252, 38, 52, "1/8" },
    [WR_LEN16] = { 308, 38, 52, "1/16" }, [WR_DOT] = { 368, 38, 64, "DOT" }, [WR_REST] = { 440, 38, 104, "REST" },
    [WR_NATURAL] = { 84, 66, 80, "NATURAL" }, [WR_SHARP] = { 168, 66, 80, "SHARP" }, [WR_FLAT] = { 252, 66, 80, "FLAT" }, [WR_HAND] = { 368, 66, 176, "" },
    [WR_DELETE] = { 84, 94, 80, "DELETE" }, [WR_UNDO] = { 168, 94, 80, "UNDO" }, [WR_REDO] = { 252, 94, 80, "REDO" }, [WR_BACK] = { 336, 94, 80, "<" },
    [WR_ON] = { 420, 94, 80, ">" },
    [WR_COPY] = { 84, 122, 80, "COPY" }, [WR_CUT] = { 168, 122, 80, "CUT" }, [WR_PASTE] = { 252, 122, 80, "PASTE" }, [WR_ALL] = { 336, 122, 80, "ALL" },
    [WR_UP] = { 84, 150, 80, "SEMI UP" }, [WR_DOWN] = { 168, 150, 80, "SEMI DOWN" }, [WR_OCTUP] = { 252, 150, 80, "OCT UP" }, [WR_OCTDOWN] = { 336, 150, 80, "OCT DOWN" },
    [WR_METER] = { 84, 178, 80, "" }, [WR_SLOWER] = { 252, 178, 44, "-" }, [WR_FASTER] = { 388, 178, 44, "+" },
    [WR_PLAY] = { 84, 206, 112, "PLAY" }, [WR_HERE] = { 200, 206, 112, "FROM CURSOR" }, [WR_STOP] = { 316, 206, 80, "STOP" },
    [WR_NEW] = { 84, 234, 112, "NEW" }, [WR_FROM] = { 200, 234, 196, "EDIT CURRENT SONG" },
    [WR_NAME] = { 84, 262, 312, "" }, [WR_SAVE] = { 400, 262, 144, "SAVE" },
    [WR_CLOSE] = { 456, 300, 88, "Close" },
};
#define ROW_H 24

int writer_at(const struct wlcard *c, int x, int y)
{
    for (int i = 0; i < WR_COUNT; i++)
        if (x >= c->x + box[i].x && x < c->x + box[i].x + box[i].w && y >= c->y + box[i].y && y < c->y + box[i].y + (i == WR_CLOSE ? 22 : ROW_H))
            return i;
    return WR_NONE;
}

void writer_place(const struct wlcard *c, int id, int *x, int *y)
{
    *x = c->x + box[id].x + box[id].w / 2;
    *y = c->y + box[id].y + 11;
}

void writer_name_box(const struct wlcard *c, int *x, int *y, int *w)
{
    *x = c->x + box[WR_NAME].x + 8;
    *y = c->y + box[WR_NAME].y + 5;
    *w = box[WR_NAME].w - 16;
}

static void pill(struct wlwin *w, const struct wlcard *c, int i, const char *s, bool on, bool hot)
{
    int x = c->x + box[i].x, y = c->y + box[i].y, bw = box[i].w, h = i == WR_CLOSE ? 22 : ROW_H;
    wlwin_round_fill(w, x, y, bw, h, 6, on ? lm_theme.btn_blue : hot ? lm_theme.button_hover : lm_theme.field);
    uint32_t ink = on ? lm_theme.text_bright : lm_theme.text_soft;
    if (s[0] && !s[1] && (s[0] == '<' || s[0] == '>' || s[0] == '-' || s[0] == '+')) {      /* drawn, not typed */
        int cx = x + bw / 2, cy = y + h / 2;
        if (s[0] == '<' || s[0] == '>')
            for (int k = 0; k < 10; k++) {
                int half = k * 6 / 9;
                wlwin_fill(w, s[0] == '<' ? cx - 5 + k : cx + 4 - k, cy - half, 1, 2 * half + 1, ink);
            }
        else {
            wlwin_round_fill(w, cx - 6, cy - 1, 12, 2, 1, ink);
            if (s[0] == '+')
                wlwin_round_fill(w, cx - 1, cy - 6, 2, 12, 1, ink);
        }
        return;
    }
    int tw = wlwin_text_sized_w(w, s, 0.8, false);
    wlwin_text_sized(w, x + (bw - tw) / 2, y + h / 2 - 7, s, 0.8, false, ink, bw);
}

void writer_paint(struct wlwin *w, const struct wlcard *c, const struct writer_view *v, int hover)
{
    static const char *const rows[] = { "LENGTH", "PITCH", "EDIT", "SELECT", "MOVE", "METER", "LISTEN", "PIECE", "NAME" };
    for (int i = 0; i < 9; i++)
        wlwin_text_sized(w, c->x + 16, c->y + 43 + i * 28, rows[i], 0.8, false, lm_theme.text_dim, 70);
    static const char *const hands[3] = { "HAND: AUTO", "HAND: RIGHT", "HAND: LEFT" };
    char meter[12], s[64];
    snprintf(meter, sizeof(meter), "%d/%d", v->meter_num, v->meter_den);
    for (int i = 0; i < WR_COUNT; i++) {
        if (i == WR_NAME)
            continue;
        const char *label = i == WR_HAND ? hands[v->hand] : i == WR_METER ? meter : box[i].label;
        bool on = (i >= WR_LEN1 && i <= WR_LEN16 && i - WR_LEN1 == v->len) || (i == WR_DOT && v->dot) || (i == WR_NATURAL && v->accidental == 0) ||
                  (i == WR_SHARP && v->accidental > 0) || (i == WR_FLAT && v->accidental < 0) || (i == WR_PLAY && v->playing);
        pill(w, c, i, label, on, hover == i);
    }
    snprintf(s, sizeof(s), "%d BPM", v->bpm);
    wlwin_text(w, c->x + 312, c->y + 182, s, 1, lm_theme.text_soft, 74);
    snprintf(s, sizeof(s), "bar %d, %d notes", v->bar, v->notes);
    wlwin_text_sized(w, c->x + 440, c->y + 183, s, 0.8, false, lm_theme.text_dim, 110);
    int x, y, bw;
    writer_name_box(c, &x, &y, &bw);
    wlwin_round_fill(w, x - 8, y - 5, bw + 16, ROW_H, 6, v->naming ? lm_theme.button_hover : lm_theme.field);
    wltext_paint(w, x, y, bw, v->name, v->naming, lm_theme.text_soft, lm_theme.button_hover, lm_theme.accent);
    wlwin_text_sized(w, c->x + 16, c->y + 304, v->msg[0] ? v->msg : "Drag above the staff: the blue line. Shift+drag: select. Right click: remove.", 0.8, false,
                     v->msg[0] ? lm_theme.error : lm_theme.text_dim, 430);
}
