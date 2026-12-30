/* cellaredit_ui.h - the level editor in Tom's Cellar's window: the floor plan seen from above, rooms drawn as rectangles, things and enemies put
 * on it. The model and the file are cellaredit.h. It draws with wlwin and takes the pointer and the keys; the program plays what it holds. */
#ifndef MELLAGUI_CELLAREDIT_UI_H
#define MELLAGUI_CELLAREDIT_UI_H

#include <limits.h>
#include <stdint.h>
#include <stdio.h>

#include "cellaredit.h"
#include "wlclip.h"
#include "wlwin.h"

#define CED_UNDO 40
#define CED_BUTTONS 64

enum ced_result { CED_STAY, CED_PLAY, CED_BACK, CED_HELP };

struct ced_button {
	int x, y, w, h, id, value;
};

struct ced {
	struct cl_design d;
	char path[PATH_MAX];            /* the file it is kept in */
	int number;                     /* level-N.lvl of one's own folder; 0: a file named with --edit */
	bool dirty, locked;             /* locked: the file could not be read, so it is never written over */
	int tool, sel;                  /* sel: a room, -1 */
	int thing, key, foe, from;      /* what the Thing and the Enemy tools put down */
	int piece, face, group;         /* the Furnish tool's piece and which way one out in a room faces, and the building new enemies are of (0: none) */
	float vx, vy, zoom;             /* the metre at the canvas's top left, pixels a metre */
	float far_zoom;                 /* as far out as it goes */
	int drag, drag_index, edge;
	bool house;                     /* Select: the house round (house_x, house_y) has its two handles, to turn and to carry it */
	float house_x, house_y;
	int in_turn;                    /* the turned house the pointer's press was in, -1 */
	float from_x, from_y, turn_from;
	double px, py;
	float ax, ay, bx, by;           /* the drag: where it began and is, in metres */
	float rx, ry;                   /* where it began, not snapped */
	struct cl_design before;        /* as it was when the drag began */
	struct cl_design *undo[CED_UNDO], *redo[CED_UNDO];
	int undos, redos;
	int corner;                     /* the corner dragged, or the first of the edge's two */
	bool joined;                    /* Shift: the corners of other rooms at the same spot go along */
	bool naming;                    /* the name is being typed */
	bool sure;                      /* "Delete level" was pressed once */
	char name[CL_NAME];
	struct wlclip clip;             /* the program attaches it */
	struct ced_button button[CED_BUTTONS];
	int buttons, hover;
	bool hidden;                    /* Tab: the tools card is put away */
	bool covered;                   /* another card (the help) is up: the program sets it, the tools card is not drawn */
	int card_x, card_y, card_w, card_h;     /* where the card is drawn (with card windows the compositor carries it from there) */
	bool moving;                    /* the card is carried (where there are no card windows) */
	double grab_x, grab_y;
	char msg[200];
	bool placed;                    /* the view has been set */
	int storey;                     /* the one being drawn, 0 the ground */
	int tab;                        /* which group of tools the card shows */
	bool flat;                      /* the House tool: no pitched roof */
	struct cl_stroke line;          /* the one being drawn by hand */
	int water_mode, path_mode;      /* 0 by hand, 1 (water) a lake's shore; the last one: a rectangle */
	float river_w, path_w, bridge_w;
	int path_mat, bridge_mat;       /* what a path and a bridge are laid with (k_roads) */
	struct cl_design checked;       /* the status line's verdict, and of which design */
	const char *wrong;
	bool judged;
	bool rounding;                  /* a corner is chosen, to be rounded: where */
	float round_x, round_y;
	int house_storeys, house_logs;  /* what the House tool builds */
	float win_w, win_sill, win_h;   /* what the Window tool puts in */
};

void ced_open(struct ced *e, const char *path);    /* NULL: one's own folder, the first level there (or a new one) */
void ced_close(struct ced *e);                     /* saved if changed, the undo stack freed */
bool ced_keep(struct ced *e);                      /* save if changed; false: it could not be */
/* one's own levels as the game goes on to them: level `number` of one's own folder into `d` (false: none, or it cannot be played), the first
 * playable one after `after` (0: there is none), and the editor turned to a level */
bool ced_own_load(int number, struct cl_design *d);
int ced_own_next(int after);
void ced_show(struct ced *e, int number);
void ced_paint(struct ced *e, struct wlwin *w);
/* button: 272 left, 273 right; wheel: +1 down, -1 up */
enum ced_result ced_press(struct ced *e, struct wlwin *w, double px, double py, int button);
void ced_motion(struct ced *e, struct wlwin *w, double px, double py);
void ced_release(struct ced *e);
void ced_wheel(struct ced *e, struct wlwin *w, int step);
enum ced_result ced_keypress(struct ced *e, struct wlwin *w, uint32_t code);

#endif
