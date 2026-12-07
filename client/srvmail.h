/*
 * srvmail.h - mellagui-server's mail queue (Postfix): what `postqueue -j` says, one JSON object a line (the letters that wait to be sent, and why they
 * could not go). Nothing here runs a program.
 *
 *   srv_mail_parse(text, out, max)   the letters in the order postqueue lists them; how many
 *   srv_mail_id_ok(id)               a queue id the helper takes (letters and digits, 6 to 24 of them)
 */
#ifndef LM_SRVMAIL_H
#define LM_SRVMAIL_H

#include <stdbool.h>
#include <stddef.h>

#define SRV_MAIL_MAX 100

struct srv_mail {
    char id[28];
    char queue[16];                     /* active, deferred, hold, incoming ... */
    long long arrival;                  /* seconds since 1970 */
    long long size;                     /* bytes */
    char sender[100];
    char rcpt[100];                     /* the first one */
    int nrcpt;
    char reason[140];                   /* why it waits: the first recipient's delay reason ("" = none said) */
};

int srv_mail_parse(const char *text, struct srv_mail *out, int max);
bool srv_mail_id_ok(const char *id);

#endif
