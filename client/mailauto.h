#ifndef MELLAGUI_MAILAUTO_H
#define MELLAGUI_MAILAUTO_H

/*
 * Finding a mail account's servers from the address ("name@example.com"), for mellagui-mail's account card. The work is done by a child process (DNS and HTTPS
 * wait), the answer comes through a pipe. In this order:
 *   1. the big providers known here (Gmail, iCloud, Outlook, Yahoo ...)
 *   2. the autoconfig file of the domain (https://autoconfig.DOMAIN/..., https://DOMAIN/.well-known/...) and Mozilla's list (autoconfig.thunderbird.net)
 *   3. the domain's MX record: mail hosted at Google or Microsoft, else Mozilla's list for the MX host's domain
 *   4. SRV records (RFC 6186)
 *   5. a guess: imap. / mail.DOMAIN that answers on 993, smtp. / mail.DOMAIN on 465 or 587
 * Only the DOMAIN is ever sent anywhere (never the address or the password); the files are fetched with curl over HTTPS only; an answer without encryption is not
 * taken. `trusted` is false when the server was found by a way that could be faked or is only a guess and lies outside the address's domain: the card then shows
 * it and waits for another Connect before the password goes there.
 * $MELLAGUI_MAIL_CURL names another curl, $MELLAGUI_MAIL_NODNS=1 leaves out steps 3-5, $MELLAGUI_MAIL_AUTO_PLAIN=1 takes unencrypted answers (the tests).
 * Owner: mailauto.c.
 */

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

#include "imap.h"

struct mail_found {
    char imap_host[220], smtp_host[220];
    int imap_port, smtp_port;
    enum imap_security imap_sec, smtp_sec;
    bool user_local;                    /* the user name is the part before the "@" */
    bool trusted;
};

struct mailauto {
    pid_t pid;                          /* 0: nothing is being looked for */
    int fd;
    char buf[700];
    size_t len;
};

enum { MAILAUTO_RUNNING, MAILAUTO_FOUND, MAILAUTO_NOTHING };

bool mailauto_start(struct mailauto *a, const char *address);
int mailauto_poll(struct mailauto *a, struct mail_found *f);                 /* ends the child when it has answered */
void mailauto_cancel(struct mailauto *a);

/* Reads a config-v1.1.xml: true when it names an IMAP server (the first of each kind is taken). */
bool mailauto_parse_xml(const char *xml, const char *domain, bool allow_plain, struct mail_found *f);
/* What a person has to know about a provider before logging in (by the IMAP server's or the address's domain), or NULL. */
const char *mailauto_note(const char *host_or_address);

int mailauto_selftest(void);

#endif
