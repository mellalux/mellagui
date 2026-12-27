/* cellarkeys.h - the keys of Tom's Cellar: which key does what, their names, and the file they are kept in. No window.
 * A key is an evdev code (the place on the keyboard, whatever the layout); 0 is none. */
#ifndef MELLAGUI_CELLARKEYS_H
#define MELLAGUI_CELLARKEYS_H

#include <stdbool.h>
#include <stddef.h>

enum ck_act { CK_FORWARD, CK_BACK, CK_LEFT, CK_RIGHT, CK_TURN_LEFT, CK_TURN_RIGHT, CK_JUMP, CK_RUN, CK_USE, CK_SHOOT, CK_W1, CK_W2, CK_W3, CK_W4, CK_W5, CK_W6,
              CK_MAP, CK_MUSIC, CK_SOUNDS, CK_VIEW, CK_HELPERS, CK_N };

#define CK_SLOTS 2              /* two keys for everything */
#define CK_SENS_MAX 30
#define CK_SENS_USUAL 10

struct ck_keys {
	int key[CK_N][CK_SLOTS];
	int sens;               /* of the mouse, 1 .. CK_SENS_MAX */
	bool invert;            /* pushing the mouse forward looks down */
	bool third;             /* the cat is seen from behind */
};

void ck_defaults(struct ck_keys *k);
const char *ck_act_name(int act);                   /* "Forward" */
void ck_key_name(int code, char *out, size_t n);    /* "W", "Space", "-" for none */
bool ck_is(const struct ck_keys *k, int act, int code);
/* Esc, F1 (this card) and F3 stay what they are. */
bool ck_reserved(int code);
/* Put `code` (0: nothing) in a place; it is taken from wherever else it was. Returns the act it was taken from, -1 none. */
int ck_bind(struct ck_keys *k, int act, int slot, int code);
/* The file: lines "key NAME = CODE CODE", "sensitivity = N", "invert = 0|1", "third = 0|1". What cannot be read is left as it was. */
void ck_parse(struct ck_keys *k, const char *text);
int ck_print(const struct ck_keys *k, char *out, size_t n);     /* bytes, or -1: no room */

#endif
