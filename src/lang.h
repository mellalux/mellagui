#ifndef MELLAGUI_LANG_H
#define MELLAGUI_LANG_H

/*
 * Translation of the on-screen texts, shared by the compositor and the programs. The English text in the code is the key; a language is
 * the folder data/lang/<code>/: common.lang (the language's name, @name, and the texts several programs share) and a .lang file for a
 * program. What they do not hold stays English. Which language: [language] name = et in mellagui.conf (read
 * with [theme], so it changes at once in the running programs too), or $MELLAGUI_LANG, which wins (tests, trying a translation out).
 * The code "xx" is not a file: every text that went through here shows in [brackets], so what did not shows without them.
 *
 * The file, UTF-8, C escapes (\n \t \" \\ \xNN) inside the quotes:
 *
 *     # comment
 *     "Close" = "Sulge"
 *     lock "Exit" = "Välju"                               a context: the same English word, another meaning (trc)
 *     "%d window" "%d windows" = "%d aken" "%d akent"     one and many (trn; two forms: English, Estonian and their like)
 *
 * An empty translation ("") is one not made yet (tools/i18n.py --new writes such files): the text stays English.
 *
 * A translation whose % conversions differ from the English ones (their kinds or order) is left out with a warning: a file must not
 * be able to make printf read what was never passed.
 *
 * Returned strings stay valid for the whole run, also after the language changes. Not thread safe (call from the main thread).
 * Owner: lang.c. Check of the sources and the files: tools/i18n.py.
 */

#include <stdbool.h>

#define LM_LANG_CODE_MAX 16

const char *tr(const char *s) __attribute__((format_arg(1)));
const char *trc(const char *context, const char *s) __attribute__((format_arg(2)));
const char *trn(const char *one, const char *many, long n) __attribute__((format_arg(1))) __attribute__((format_arg(2)));
#define N_(s) (s)               /* marks a text of a static table: it is translated where it is shown, with tr() */

const char *lm_lang(void);              /* the language in use ("en") */
void lm_lang_set(const char *code);     /* NULL or "": "en"; $MELLAGUI_LANG wins over it */
/* The [language] section of mellagui.conf (key `name`), and what is done before a file is read again. */
bool lm_lang_conf(const char *key, const char *value);
void lm_lang_reset(void);

/* The languages there are, "code\tName" each, English first; returns how many were written (at most max). */
struct lm_lang_entry { char code[LM_LANG_CODE_MAX], name[48]; };
int lm_lang_list(struct lm_lang_entry *out, int max);

#endif
