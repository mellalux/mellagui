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

#endif
