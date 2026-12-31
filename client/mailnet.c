/*
 * mailnet.c - the line under imap.c and smtp.c (mailnet.h says what is here).
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include "mailnet.h"
#include "../src/lang.h"

/* What openssl s_client complained about, in words. */
void mailnet_explain(const char *e, char *out, size_t n)
{
    const char *v = strstr(e, "verify error:");
    if (v) {
        const char *w = strrchr(v, ':');
        char t[200];
        snprintf(t, sizeof(t), "%.*s", (int)strcspn(w ? w + 1 : v, "\r\n"), w ? w + 1 : v);
        snprintf(out, n, tr("The server's certificate is not trusted (%s)"), t);
    } else if (strstr(e, "hostname mismatch") || strstr(e, "Hostname mismatch")) {
        snprintf(out, n, tr("The server's certificate is not for this host name"));
    } else if (strstr(e, "onnection refused") || strstr(e, "errno=111")) {
        snprintf(out, n, tr("The server refused the connection (is the port right?)"));
    } else if (strstr(e, "Name or service not known") || strstr(e, "getaddrinfo") || strstr(e, "nodename nor servname")) {
        snprintf(out, n, tr("Cannot find that server (check the name)"));
    } else if (strstr(e, "timed out") || strstr(e, "errno=110")) {
        snprintf(out, n, tr("The server did not answer"));
    } else if (strstr(e, "wrong version number") || strstr(e, "packet length too long")) {
        snprintf(out, n, tr("The server does not speak TLS on this port (try STARTTLS or another port)"));
    } else if (strstr(e, "No such file") || strstr(e, "not found")) {
        snprintf(out, n, tr("openssl is not installed"));
    } else {
        const char *l = e;
        const char *last = e;
        while (*l) {
            const char *nl = strchr(l, '\n');
            if (!nl)
                break;
            if (nl > l + 1)
                last = l;
            l = nl + 1;
        }
        snprintf(out, n, tr("The connection was closed%s%.*s"), *last ? ": " : "", (int)strcspn(last, "\r\n"), last);
    }
}

void mailnet_b64(const uint8_t *s, size_t n, char *out)
{
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)s[i] << 16 | (i + 1 < n ? (uint32_t)s[i + 1] << 8 : 0) | (i + 2 < n ? s[i + 2] : 0);
        out[o++] = T[v >> 18];
        out[o++] = T[(v >> 12) & 63];
        out[o++] = i + 1 < n ? T[(v >> 6) & 63] : '=';
        out[o++] = i + 2 < n ? T[v & 63] : '=';
    }
    out[o] = 0;
}

bool mailnet_spawn_tls(const char *host, int port, bool starttls, const char *proto, int *rfd, int *wfd, int *efd, pid_t *pidp)
{
    int in[2], out[2], er[2];
    if (pipe(in) < 0)
        return false;
    if (pipe(out) < 0) {
        close(in[0]);
        close(in[1]);
        return false;
    }
    if (pipe(er) < 0) {
        close(in[0]);
        close(in[1]);
        close(out[0]);
        close(out[1]);
        return false;
    }
    const char *prog = getenv("MELLAGUI_MAIL_OPENSSL");
    if (!prog || !*prog)
        prog = getenv("MELLAGUI_IMAP_OPENSSL");
    if (!prog || !*prog)
        prog = "openssl";
    char hp[400];
    snprintf(hp, sizeof(hp), "%s:%d", host, port);
    struct in6_addr a6;
    struct in_addr a4;
    bool numeric = inet_pton(AF_INET, host, &a4) == 1 || inet_pton(AF_INET6, host, &a6) == 1;
    pid_t pid = fork();
    if (pid < 0) {
        close(in[0]);
        close(in[1]);
        close(out[0]);
        close(out[1]);
        close(er[0]);
        close(er[1]);
        return false;
    }
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        setpgid(0, 0);
        signal(SIGPIPE, SIG_DFL);
        dup2(in[0], 0);
        dup2(out[1], 1);
        dup2(er[1], 2);
        for (int fd = 3; fd < 256; fd++)
            close(fd);
        const char *av[20];
        int k = 0;
        av[k++] = prog;
        av[k++] = "s_client";
        av[k++] = "-quiet";
        av[k++] = "-connect";
        av[k++] = hp;
        av[k++] = "-verify_return_error";
        av[k++] = numeric ? "-verify_ip" : "-verify_hostname";
        av[k++] = host;
        if (!numeric) {
            av[k++] = "-servername";
            av[k++] = host;
        }
        if (starttls) {
            av[k++] = "-starttls";
            av[k++] = proto;
        }
        av[k] = NULL;
        execvp(prog, (char *const *)av);
        const char *m = "openssl: No such file or directory\n";
        if (write(2, m, strlen(m)) < 0)
            _exit(127);
        _exit(127);
    }
    close(in[0]);
    close(out[1]);
    close(er[1]);
    *pidp = pid;
    *wfd = in[1];
    *rfd = out[0];
    *efd = er[0];
    return true;
}

bool mailnet_connect_plain(const char *host, int port, int *fdp, bool *connecting, char *err, size_t en)
{
    struct addrinfo hints = { .ai_socktype = SOCK_STREAM }, *res = NULL;
    char ps[16];
    snprintf(ps, sizeof(ps), "%d", port);
    if (getaddrinfo(host, ps, &hints, &res) != 0 || !res) {
        snprintf(err, en, tr("Cannot find that server (check the name)"));
        return false;
    }
    int fd = socket(res->ai_family, res->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        freeaddrinfo(res);
        return false;
    }
    int r = connect(fd, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);
    if (r < 0 && errno != EINPROGRESS) {
        snprintf(err, en, tr("The server refused the connection (is the port right?)"));
        close(fd);
        return false;
    }
    *fdp = fd;
    *connecting = r < 0;
    return true;
}
