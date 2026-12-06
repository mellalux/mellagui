/*
 * aiconf.h - the assistant's settings, shared by every program that may ask Claude (mellagui-server now, others later) and by the
 * settings panel that changes them (Settings > Assistant). Plain files in the user's own configuration folder, read and written by the
 * programs themselves: the compositor does not know about them and the key never goes through its protocol.
 *
 *   ai.conf      $MELLAGUI_AI_CONF, else $XDG_CONFIG_HOME/mellagui/ai.conf (~/.config/mellagui/ai.conf): lines "key = value":
 *                  enabled = yes|no   (anything but yes is no: the assistant is OFF until the person turns it on)
 *                  model = NAME       (optional; $MELLAGUI_AI_MODEL wins)
 *   the key      $MELLAGUI_AI_KEY (a file), else $XDG_CONFIG_HOME/mellagui/anthropic-key; mode 0600 in a folder of 0700
 *
 * A program asks `aiconf_ready()` before it offers anything that sends text out: on AND a key. Turning it off keeps the key; removing
 * the key turns nothing off (the assistant is then simply not ready).
 */
#ifndef LM_AICONF_H
#define LM_AICONF_H

#include <stdbool.h>
#include <stddef.h>

bool aiconf_enabled(void);
bool aiconf_set_enabled(bool on);
bool aiconf_get(const char *key, char *out, size_t n);          /* the value of a line of ai.conf; false when there is none */
bool aiconf_put(const char *key, const char *value);            /* keeps every other line; "" removes the line */
bool aiconf_ready(void);

bool aiconf_key_path(char *out, size_t n);
bool aiconf_key_ok(const char *key);                            /* printable, no blank, 20..200 characters (what is safe inside curl's config) */
bool aiconf_key_read(char *key, size_t n);
bool aiconf_key_write(const char *key);
void aiconf_key_forget(void);
bool aiconf_key_there(void);                                    /* a key is saved (does not read it into memory for the caller) */

#endif
