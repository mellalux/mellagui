/* cellarkeys.c - see cellarkeys.h. */
#include "cellarkeys.h"
#include "../src/lang.h"

#include <stdio.h>
#include <string.h>

static const struct {
	const char *id, *name;
	int key[CK_SLOTS];
} k_acts[CK_N] = {
	[CK_FORWARD] = { "forward", N_("Forward"), { 17, 103 } }, [CK_BACK] = { "back", N_("Back"), { 31, 108 } },
	[CK_LEFT] = { "left", N_("Step left"), { 30, 0 } }, [CK_RIGHT] = { "right", N_("Step right"), { 32, 0 } },
	[CK_TURN_LEFT] = { "turn_left", N_("Turn left"), { 105, 0 } }, [CK_TURN_RIGHT] = { "turn_right", N_("Turn right"), { 106, 0 } },
	[CK_JUMP] = { "jump", N_("Jump"), { 57, 0 } }, [CK_RUN] = { "run", N_("Run"), { 42, 54 } }, [CK_USE] = { "use", N_("Open / use"), { 18, 0 } },
	[CK_SHOOT] = { "shoot", N_("Shoot"), { 29, 97 } }, [CK_W1] = { "claws", N_("Claws"), { 2, 0 } }, [CK_W2] = { "popgun", N_("Popgun"), { 3, 0 } },
	[CK_W3] = { "double", N_("Laser"), { 4, 0 } }, [CK_W4] = { "fizz", N_("Fizz"), { 5, 0 } },
	[CK_W5] = { "auto", N_("Automatic"), { 6, 0 } },
	[CK_W6] = { "minigun", N_("Minigun"), { 7, 0 } }, [CK_MAP] = { "map", N_("Map"), { 15, 0 } },
	[CK_MUSIC] = { "music", N_("Music"), { 50, 0 } }, [CK_SOUNDS] = { "sounds", N_("Sounds"), { 49, 0 } },
	[CK_VIEW] = { "view", N_("View"), { 47, 0 } }, [CK_HELPERS] = { "helpers", N_("Helpers"), { 35, 0 } },
};

void ck_defaults(struct ck_keys *k)
{
	for (int a = 0; a < CK_N; a++)
		memcpy(k->key[a], k_acts[a].key, sizeof k->key[a]);
	k->sens = CK_SENS_USUAL;
	k->invert = k->third = false;
}

const char *ck_act_name(int act)
{
	return act >= 0 && act < CK_N ? k_acts[act].name : "";
}

void ck_key_name(int code, char *out, size_t n)
{
	static const struct {
		int code;
		const char *name;
	} named[] = {
		{ 12, "-" }, { 13, "=" }, { 14, N_("Bksp") }, { 15, N_("Tab") }, { 26, "[" }, { 27, "]" }, { 28, N_("Enter") }, { 29, N_("Ctrl") }, { 39, ";" }, { 40, "'" },
		{ 41, "`" }, { 42, N_("Shift") }, { 43, "\\" }, { 51, "," }, { 52, "." }, { 53, "/" }, { 54, "R Shift" }, { 56, N_("Alt") }, { 57, N_("Space") }, { 58, N_("Caps") },
		{ 97, "R Ctrl" }, { 100, "R Alt" }, { 102, N_("Home") }, { 103, N_("Up") }, { 104, N_("PgUp") }, { 105, N_("Left") }, { 106, N_("Right") }, { 107, N_("End") },
		{ 108, N_("Down") }, { 109, N_("PgDn") }, { 110, N_("Ins") }, { 111, N_("Del") }, { 125, N_("Super") },
	};
	static const struct {
		int first;
		const char *row;
	} rows[] = { { 2, "1234567890" }, { 16, "QWERTYUIOP" }, { 30, "ASDFGHJKL" }, { 44, "ZXCVBNM" } };
	for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++)
		if (code >= rows[i].first && code < rows[i].first + (int)strlen(rows[i].row)) {
			snprintf(out, n, "%c", rows[i].row[code - rows[i].first]);
			return;
		}
	for (size_t i = 0; i < sizeof named / sizeof named[0]; i++)
		if (named[i].code == code) {
			snprintf(out, n, "%s", tr(named[i].name));
			return;
		}
	if (code >= 59 && code <= 68)
		snprintf(out, n, "F%d", code - 58);
	else if (code)
		snprintf(out, n, tr("Key %d"), code);
	else
		snprintf(out, n, "-");
}

bool ck_is(const struct ck_keys *k, int act, int code)
{
	return code && (k->key[act][0] == code || k->key[act][1] == code);
}

bool ck_reserved(int code)
{
	return code == 1 || (code >= 59 && code <= 64);               /* (Esc and F1 .. F6 */
}

int ck_bind(struct ck_keys *k, int act, int slot, int code)
{
	int from = -1;
	if (act < 0 || act >= CK_N || slot < 0 || slot >= CK_SLOTS || code < 0 || code > 255 || ck_reserved(code))
		return -1;
	for (int a = 0; code && a < CK_N; a++)
		for (int s = 0; s < CK_SLOTS; s++)
			if (k->key[a][s] == code && (a != act || s != slot)) {
				k->key[a][s] = 0;
				if (a != act)
					from = a;
			}
	k->key[act][slot] = code;
	return from;
}

void ck_parse(struct ck_keys *k, const char *text)
{
	for (const char *p = text; *p;) {
		const char *end = strchr(p, '\n');
		size_t len = end ? (size_t)(end - p) : strlen(p);
		char line[96], id[24];
		int a, b;
		snprintf(line, sizeof line, "%.*s", (int)(len < sizeof line ? len : sizeof line - 1), p);
		p += len + (end != NULL);
		if (sscanf(line, "key %23s = %d %d", id, &a, &b) == 3) {
			for (int act = 0; act < CK_N; act++)
				if (!strcmp(id, k_acts[act].id) && a >= 0 && a <= 255 && b >= 0 && b <= 255 && !ck_reserved(a) && !ck_reserved(b)) {
					ck_bind(k, act, 0, a);
					ck_bind(k, act, 1, b);
				}
		} else if (sscanf(line, "sensitivity = %d", &a) == 1 && a >= 1 && a <= CK_SENS_MAX) {
			k->sens = a;
		} else if (sscanf(line, "invert = %d", &a) == 1) {
			k->invert = a != 0;
		} else if (sscanf(line, "third = %d", &a) == 1) {
			k->third = a != 0;
		}
	}
}

int ck_print(const struct ck_keys *k, char *out, size_t n)
{
	int at = snprintf(out, n, "sensitivity = %d\ninvert = %d\nthird = %d\n", k->sens, k->invert, k->third);
	for (int a = 0; a < CK_N && at >= 0 && (size_t)at < n; a++)
		at += snprintf(out + at, n - (size_t)at, "key %s = %d %d\n", k_acts[a].id, k->key[a][0], k->key[a][1]);
	return at >= 0 && (size_t)at < n ? at : -1;
}
