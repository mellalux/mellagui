#ifndef MELLAGUI_MAILOAUTH_H
#define MELLAGUI_MAILOAUTH_H

/*
 * Signing in to a Microsoft account (Outlook.com, Hotmail, Microsoft 365) with OAuth2, for mellagui-mail: the "device code" flow. The program asks Microsoft for a
 * short code, the person types it at a web page (microsoft.com/devicelogin) on any device and says yes, and the program gets an access token (about an hour) and a
 * refresh token (months). The IMAP and SMTP servers are then logged in to with SASL XOAUTH2 (imap.c, smtp.c): the "password" they are given is OAUTH_PFX and the
 * access token.
 * The person must have an app registered at Microsoft (Entra, "Mobile and desktop", public client, "Allow public client flows", the permissions IMAP.AccessAsUser.All,
 * SMTP.Send and offline_access): its Application (client) ID is what this program needs; no secret.
 * The work is done by a curl child (the net waits); the answer comes through a pipe and oauth_poll() reads it. Only the client id, the scope and the codes are ever
 * sent, over HTTPS (the certificate is checked by curl). $MELLAGUI_MAIL_CURL names another curl, $MELLAGUI_MAIL_OAUTH_URL another base address (the tests).
 * The refresh token is kept by mellagui-mail only when the person asked for the login to be remembered. Owner: mailoauth.c.
 */

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>
#include <time.h>

#define OAUTH_PFX "\x01xoauth2\x01"       /* in front of an access token where a password is expected */
#define OAUTH_TOK 4096

enum { OAUTH_IDLE, OAUTH_RUNNING, OAUTH_CODE, OAUTH_TOKEN, OAUTH_FAILED };

struct oauth {
    pid_t pid;
    int fd;
    int job;                            /* 1 = asking for a code, 2 = asking whether it was said yes to, 3 = refreshing */
    char buf[OAUTH_TOK + 1024];
    size_t len;
    char client[96], tenant[48];
    char device[1200];
    char user_code[48], url[200];
    int interval;
    time_t next, expires;
    char access[OAUTH_TOK], refresh[OAUTH_TOK];
    char err[300];
    bool refresh_refused;               /* the refresh token is no longer good: the person has to sign in again */
    int state;
};

bool oauth_valid_client(const char *id);                                        /* letters, digits and - only (a GUID) */
bool oauth_device_start(struct oauth *o, const char *client, const char *tenant);
bool oauth_refresh_start(struct oauth *o, const char *client, const char *tenant, const char *refresh);
int oauth_poll(struct oauth *o);                                                /* OAUTH_*; call often while it is not IDLE */
void oauth_cancel(struct oauth *o);
void oauth_wipe(struct oauth *o);
/* SASL XOAUTH2 initial response (not base64): "user=USER^Aauth=Bearer TOKEN^A^A"; malloc'd. */
char *oauth_xoauth2(const char *user, const char *token, size_t *len);
const char *oauth_token_of(const char *pass);                                   /* the token when `pass` is OAUTH_PFX + token, else NULL */
int oauth_selftest(void);

#endif
