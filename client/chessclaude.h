/*
 * chessclaude.h - Claude as the opponent of mellagui-chess: one request for one move, asked through `curl` without ever making the window wait.
 *
 * What goes out: the position (FEN and a diagram), the moves of the game and the list of legal moves; nothing else. The answer is held to a JSON
 * schema whose `move` is one of those legal moves, with a `comment` (a sentence for the person), and the move is checked here all the same.
 * The key and the on / off switch are the person's (aiconf.h, Settings > Assistant); every move is a billed request. The curl settings (the key
 * among them) go in through its standard input, the request's body through a file of mode 0600 that is removed afterwards.
 * Environment, as in mellagui-server: $MELLAGUI_AI_MODEL (else `model` of ai.conf, else Claude Sonnet), $MELLAGUI_AI_URL, $MELLAGUI_CURL.
 */
#ifndef LM_CHESSCLAUDE_H
#define LM_CHESSCLAUDE_H

#include <stdbool.h>
#include <stddef.h>

#include "chess.h"

#define CHCLAUDE_COMMENT_MAX 200

struct chclaude;

/* the request's JSON for the side to move (malloc'd, NULL without a legal move or memory) */
char *chclaude_body(const char *model, const struct ch_game *g);
/* reads what curl printed: true with a legal move of `pos` and the comment (one line, possibly ""), else false and a short reason */
bool chclaude_read(const char *out, const struct ch_pos *pos, ch_move *move, char *comment, size_t cn, char *err, size_t en);

/* starts the request; NULL and a reason when the assistant is off, there is no key, or curl cannot be started */
struct chclaude *chclaude_start(const struct ch_game *g, char *err, size_t en);
/* never waits: 0 = no answer yet, 1 = a move, -1 = failed (the reason in err). After 1 or -1 only chclaude_free. */
int chclaude_poll(struct chclaude *c, ch_move *move, char *comment, size_t cn, char *err, size_t en);
void chclaude_free(struct chclaude *c);                  /* ends a curl that still runs; NULL is fine */

#endif
