#ifndef MELLAGUI_MAILNET_H
#define MELLAGUI_MAILNET_H

/*
 * The line under imap.c and smtp.c: how the bytes of a mail server travel (the same three ways for both).
 *   mailnet_spawn_tls     `openssl s_client -quiet -connect HOST:PORT -verify_return_error -verify_hostname HOST` as a child (-starttls PROTO for STARTTLS: "imap" /
 *                         "smtp"); its standard input and output are the connection, its standard error is what to explain a refusal from. $MELLAGUI_MAIL_OPENSSL (or the
 *                         older $MELLAGUI_IMAP_OPENSSL) names another program. The certificate IS checked.
 *   mailnet_connect_plain a non-blocking TCP socket, no encryption (the tests, a server on this network).
 *   mailnet_explain       openssl's complaints as a sentence ("The server's certificate is not trusted (...)").
 *   mailnet_b64           base64 with padding (out has room for 4 * (n + 2) / 3 + 1 bytes).
 * Owner: mailnet.c.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

bool mailnet_spawn_tls(const char *host, int port, bool starttls, const char *proto, int *rfd, int *wfd, int *efd, pid_t *pid);
bool mailnet_connect_plain(const char *host, int port, int *fd, bool *connecting, char *err, size_t errsz);
void mailnet_explain(const char *openssl_stderr, char *out, size_t n);
void mailnet_b64(const uint8_t *s, size_t n, char *out);

#endif
