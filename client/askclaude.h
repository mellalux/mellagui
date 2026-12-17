/*
 * askclaude.h - one request to Claude through `curl`, without ever making a window wait: the process part of an opponent in a game.
 *
 * The caller makes the request's JSON and reads the answer; this file takes the key (aiconf.h, Settings > Assistant: off or no key = no request),
 * gives curl its settings (the key among them) through its standard input and the body through a file of mode 0600 that is removed afterwards.
 * Environment, as in mellagui-server and the chess: $MELLAGUI_AI_MODEL (else `model` of ai.conf, else Claude Sonnet), $MELLAGUI_AI_URL, $MELLAGUI_CURL.
 * (client/chessclaude.c has the same part of its own, written before this file.)
 */
#ifndef LM_ASKCLAUDE_H
#define LM_ASKCLAUDE_H

#include <stdbool.h>
#include <stddef.h>

struct askclaude;

void askclaude_model(char *out, size_t n);                   /* the model a request made now would name */
bool askclaude_takes_fallbacks(const char *model);           /* put "fallbacks":"default" in the body: askclaude_start adds the header */
/* starts the request; NULL and a reason when the assistant is off, there is no key, or curl cannot be started */
struct askclaude *askclaude_start(const char *body, const char *model, int max_seconds, char *err, size_t en);
/* never waits: false = no answer yet; true = curl has ended and *out is all it printed (owned by `c`). After true only askclaude_free. */
bool askclaude_poll(struct askclaude *c, const char **out);
void askclaude_free(struct askclaude *c);                    /* ends a curl that still runs; NULL is fine */

/* ---- a move of a board game (draughts, gomoku) ---- */

#define ASKCLAUDE_COMMENT 200                                /* bytes of the sentence Claude says with its move */

/* The request's JSON: structured output whose `move` is one of the `n` legal moves, and a `comment`. false without a move or room. */
bool askclaude_move_body(const char *model, const char *system, const char *user, const char *const *moves, int n, char *out, size_t size);
/* Reads what curl printed: the index of the move in `moves` and the comment as one line, else -1 and a short reason. */
int askclaude_move_read(const char *out, const char *const *moves, int n, char *comment, size_t cn, char *err, size_t en);
/* `text` in lines no wider than `width` by `measure`; at most `max` lines, the last cut off. Returns how many. */
int askclaude_wrap(const char *text, int width, int (*measure)(const char *), char lines[][ASKCLAUDE_COMMENT + 1], int max);

#endif
