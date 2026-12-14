/*
 * mailbook - the address book of mellagui-mail: names and addresses, kept as a vCard 3.0 file (so other programs can read it), written 0600.
 * Of a card the fields of struct mb_entry are kept (what else is imported is lost); one entry for each address. Owner: mailbook.c.
 */
#ifndef MELLAGUI_MAILBOOK_H
#define MELLAGUI_MAILBOOK_H

#include <stdbool.h>
#include <stddef.h>

struct mb_entry { char name[120], addr[200], phone[80], org[120], address[200], bday[24], web[200], note[1200]; };                   /* (the note may have line ends) */

enum { MB_NAME, MB_ADDR, MB_PHONE, MB_ORG, MB_ADDRESS, MB_BDAY, MB_WEB, MB_NOTE, MB_FIELDS };
char *mb_field(struct mb_entry *e, int k, size_t *size);                             /* the k-th of them and its room */

struct mailbook {
    struct mb_entry *v;                 /* sorted by name (the address when there is none) */
    int n, cap;
};

void mb_free(struct mailbook *b);
int mb_find(const struct mailbook *b, const char *addr);                            /* -1 = not there (case does not matter) */
/* Adds; an address that is there gets the name when it had none. Returns its place, -1 = no address in it / full. */
int mb_add(struct mailbook *b, const char *name, const char *addr);
void mb_remove(struct mailbook *b, int i);
/* A whole entry as it was typed. replace >= 0: that entry is being edited, and what is empty in *e is emptied; replace < 0: a new one, and one with the
 * same address keeps what *e has nothing to say about. Returns its place, -1 = no address in it / full. */
int mb_put(struct mailbook *b, const struct mb_entry *e, int replace);
int mb_import(struct mailbook *b, const char *vcard, size_t len);                   /* how many addresses were new */
bool mb_load(struct mailbook *b, const char *path);                                 /* false = no file */
bool mb_save(const struct mailbook *b, const char *path);                           /* the directories above are made */
/* The entries whose name (any word of it) or address starts with `typed`; at most `max` into out[]. */
int mb_match(const struct mailbook *b, const char *typed, int *out, int max);
int mb_add_typed(struct mailbook *b, const char *list);                             /* "Name <a@b>, c@d": each one; how many were new */
/* "Name <addr>" as it goes into a To field (the name quoted when it has to be). */
void mb_format(const struct mb_entry *e, char *out, size_t n);
int mb_selftest(void);

#endif
