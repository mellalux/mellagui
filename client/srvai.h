/*
 * srvai.h - mellagui-server's assistant ("Explain"): what is asked of Claude, what is kept back, and what comes back. No window, no processes:
 * the window queues `curl` (job queue, its own lane), this file only makes and reads the pieces.
 *
 * The assistant has NO hands. It gets text the window already shows (the journal's lines of the Logs page), with the addresses and names that
 * identify somebody blotted out first, the person sees exactly that text before anything leaves, and what comes back is text to read. Nothing
 * of it is ever run or written to a file; a command in the answer is a command for the person to look at.
 *
 *   srv_ai_redact(in, out, n)        copies `in` with IPv4 / IPv6 addresses, MAC addresses, e-mail addresses and "user NAME" / "for NAME" names
 *                                    of the login lines replaced by <ip>, <mac>, <email>, <user>; returns how many places were blotted out
 *   (the API key and whether the assistant is on are settings of the person, not of this program: aiconf.h, changed in Settings > Assistant)
 *   srv_ai_body(model, question, ctx) the JSON of the request (malloc'd); `question` may be ""; the system prompt says the text is data
 *   srv_ai_config(path_body, key, url) the text of the config file for `curl -K` (the key goes through a 0600 file, never through argv)
 *   srv_ai_answer(out, text, n, err, en)  reads curl's output: true and the answer's text, or false and a short reason
 */
#ifndef LM_SRVAI_H
#define LM_SRVAI_H

#include <stdbool.h>
#include <stddef.h>

#include "aiconf.h"                     /* the key and the on / off switch: shared with the settings panel and the other programs */

#define SRV_AI_CONTEXT_MAX 12000        /* bytes of journal that go out at most (the newest lines) */
#define SRV_AI_ANSWER_MAX 8000
#define SRV_AI_DEFAULT_MODEL "claude-sonnet-5-5"
#define SRV_AI_DEFAULT_URL "https://api.anthropic.com/v1/messages"

size_t srv_ai_redact(const char *in, char *out, size_t n);

char *srv_ai_body(const char *model, const char *question, const char *context);
char *srv_ai_config(const char *body_path, const char *key, const char *url);
bool srv_ai_answer(const char *out, char *text, size_t n, char *err, size_t en);

#endif
