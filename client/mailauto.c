/*
 * mailauto.c - a mail account's servers from the address (mailauto.h says how).
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <arpa/nameser.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <resolv.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include "mailauto.h"
#include "../src/lang.h"

#define XML_MAX (256 * 1024)

/* ---- the providers known here -------------------------------------------------------------------------------------- */

static const struct provider {
    const char *domains;                /* " a.com b.com " */
    const char *imap, *smtp;
    int smtp_port;
    enum imap_security smtp_sec;
} PROVIDERS[] = {
    { " gmail.com googlemail.com ", "imap.gmail.com", "smtp.gmail.com", 465, IMAP_SSL },
    { " icloud.com me.com mac.com ", "imap.mail.me.com", "smtp.mail.me.com", 587, IMAP_STARTTLS },
    { " outlook.com hotmail.com live.com msn.com ", "outlook.office365.com", "smtp-mail.outlook.com", 587, IMAP_STARTTLS },
    { " yahoo.com ymail.com ", "imap.mail.yahoo.com", "smtp.mail.yahoo.com", 465, IMAP_SSL },
    { " fastmail.com fastmail.fm ", "imap.fastmail.com", "smtp.fastmail.com", 465, IMAP_SSL },
    { " zoho.com zohomail.com ", "imap.zoho.com", "smtp.zoho.com", 465, IMAP_SSL },
    { " zone.ee zone.eu ", "imap.zone.eu", "smtp.zone.eu", 465, IMAP_SSL },        /* (also the domains hosted there: MX zonemx.eu) */
};

static bool in_list(const char *list, const char *word)
{
    char t[260];
    snprintf(t, sizeof(t), " %.250s ", word);
    return strcasestr(list, t) != NULL;
}

static bool from_table(const char *domain, struct mail_found *f)
{
    for (size_t i = 0; i < sizeof(PROVIDERS) / sizeof(PROVIDERS[0]); i++) {
        const struct provider *p = &PROVIDERS[i];
        if (!in_list(p->domains, domain))
            continue;
        memset(f, 0, sizeof(*f));
        snprintf(f->imap_host, sizeof(f->imap_host), "%s", p->imap);
        snprintf(f->smtp_host, sizeof(f->smtp_host), "%s", p->smtp);
        f->imap_port = 993;
        f->imap_sec = IMAP_SSL;
        f->smtp_port = p->smtp_port;
        f->smtp_sec = p->smtp_sec;
        f->trusted = true;
        return true;
    }
    return false;
}

const char *mailauto_note(const char *s)
{
    const char *at = strrchr(s, '@');
    if (at)
        s = at + 1;
    if (in_list(" gmail.com googlemail.com imap.gmail.com ", s))
        return tr("Google needs an app password: myaccount.google.com/apppasswords");
    if (in_list(" outlook.com hotmail.com live.com msn.com outlook.office365.com ", s))
        return tr("Microsoft wants a sign-in with its page: use the Outlook button of the Add card.");
    if (in_list(" yahoo.com ymail.com imap.mail.yahoo.com ", s))
        return tr("Yahoo needs an app password (Account security).");
    if (in_list(" icloud.com me.com mac.com imap.mail.me.com ", s))
        return tr("iCloud needs an app-specific password (account.apple.com).");
    return NULL;
}

/* ---- the autoconfig file ------------------------------------------------------------------------------------------- */

static bool name_ok(const char *h)
{
    if (!*h || *h == '-' || *h == '.')
        return false;
    for (; *h; h++)
        if (!isalnum((unsigned char)*h) && *h != '.' && *h != '-')
            return false;
    return true;
}

/* The text of the first <tag>..</tag> between p and end. */
static bool tag(const char *p, const char *end, const char *name, char *out, size_t n)
{
    char open[40], close[40];
    snprintf(open, sizeof(open), "<%s>", name);
    snprintf(close, sizeof(close), "</%s>", name);
    const char *a = strstr(p, open);
    if (!a || a >= end)
        return false;
    a += strlen(open);
    const char *b = strstr(a, close);
    if (!b || b > end)
        return false;
    while (a < b && isspace((unsigned char)*a))
        a++;
    while (b > a && isspace((unsigned char)b[-1]))
        b--;
    snprintf(out, n, "%.*s", (int)(b - a), a);
    return true;
}

static bool server(const char *xml, const char *element, const char *type, const char *domain, bool allow_plain, char *host, size_t hn, int *port, enum imap_security *sec,
                   bool *local)
{
    char open[60], close[40];
    snprintf(open, sizeof(open), "<%s type=\"%s\"", element, type);
    snprintf(close, sizeof(close), "</%s>", element);
    for (const char *p = strstr(xml, open); p; p = strstr(p + 1, open)) {
        const char *end = strstr(p, close);
        if (!end)
            return false;
        char h[220], t[40], s[40], u[60] = "", out[220];
        if (!tag(p, end, "hostname", h, sizeof(h)) || !tag(p, end, "port", t, sizeof(t)) || !tag(p, end, "socketType", s, sizeof(s)))
            continue;
        char *v = strstr(h, "%EMAILDOMAIN%");
        if (v)
            snprintf(out, sizeof(out), "%.*s%s%s", (int)(v - h), h, domain, v + 13);
        else
            snprintf(out, sizeof(out), "%s", h);
        int pt = atoi(t);
        if (!name_ok(out) || pt < 1 || pt > 65535)
            continue;
        enum imap_security k;
        if (!strcasecmp(s, "SSL"))
            k = IMAP_SSL;
        else if (!strcasecmp(s, "STARTTLS"))
            k = IMAP_STARTTLS;
        else if (allow_plain)
            k = IMAP_PLAIN;
        else
            continue;
        snprintf(host, hn, "%s", out);
        *port = pt;
        *sec = k;
        if (local) {
            tag(p, end, "username", u, sizeof(u));
            *local = strstr(u, "%EMAILLOCALPART%") != NULL;
        }
        return true;
    }
    return false;
}

bool mailauto_parse_xml(const char *xml, const char *domain, bool allow_plain, struct mail_found *f)
{
    memset(f, 0, sizeof(*f));
    if (!server(xml, "incomingServer", "imap", domain, allow_plain, f->imap_host, sizeof(f->imap_host), &f->imap_port, &f->imap_sec, &f->user_local))
        return false;
    if (!server(xml, "outgoingServer", "smtp", domain, allow_plain, f->smtp_host, sizeof(f->smtp_host), &f->smtp_port, &f->smtp_sec, NULL))
        f->smtp_host[0] = 0;
    f->trusted = true;
    return true;
}

/* ---- the child: the looking ----------------------------------------------------------------------------------------- */

static bool fetch(const char *url, const char *domain, bool allow_plain, struct mail_found *f)
{
    int fd[2];
    if (pipe(fd) < 0)
        return false;
    pid_t p = fork();
    if (p < 0) {
        close(fd[0]);
        close(fd[1]);
        return false;
    }
    if (p == 0) {
        dup2(fd[1], 1);
        close(fd[0]);
        close(fd[1]);
        const char *curl = getenv("MELLAGUI_MAIL_CURL");
        if (!curl || !*curl)
            curl = "curl";
        execlp(curl, curl, "-fsL", "--proto", "=https", "--max-time", "8", "--max-filesize", "262144", "-A", "mellagui-mail", "--", url, (char *)NULL);
        _exit(127);
    }
    close(fd[1]);
    char *xml = malloc(XML_MAX + 1);
    size_t len = 0;
    ssize_t r;
    while (xml && len < XML_MAX && (r = read(fd[0], xml + len, XML_MAX - len)) > 0)
        len += (size_t)r;
    close(fd[0]);
    int st = 0;
    waitpid(p, &st, 0);
    bool ok = false;
    if (xml && len && WIFEXITED(st) && !WEXITSTATUS(st)) {
        xml[len] = 0;
        for (char *c = strstr(xml, "<!--"); c; c = strstr(c, "<!--")) {         /* comments hold examples */
            char *e = strstr(c, "-->");
            if (!e) {
                *c = 0;
                break;
            }
            memmove(c, e + 3, strlen(e + 3) + 1);
        }
        ok = mailauto_parse_xml(xml, domain, allow_plain, f);
    }
    free(xml);
    return ok;
}

static bool ispdb(const char *domain, bool allow_plain, struct mail_found *f)
{
    char url[400];
    snprintf(url, sizeof(url), "https://autoconfig.thunderbird.net/v1.1/%s", domain);
    return fetch(url, domain, allow_plain, f);
}

/* The best record of a kind: MX (preference) or SRV (priority, port). */
static bool dns_one(const char *name, int type, char *host, size_t hn, int *port)
{
    unsigned char ans[4096];
    int n = res_query(name, ns_c_in, type, ans, sizeof(ans));
    ns_msg msg;
    if (n <= 0 || n > (int)sizeof(ans) || ns_initparse(ans, n, &msg) < 0)
        return false;
    int best = 1 << 20;
    for (int i = 0; i < ns_msg_count(msg, ns_s_an); i++) {
        ns_rr rr;
        if (ns_parserr(&msg, ns_s_an, i, &rr) < 0 || (int)ns_rr_type(rr) != type)
            continue;
        const unsigned char *d = ns_rr_rdata(rr);
        int skip = type == ns_t_mx ? 2 : 6;
        if (ns_rr_rdlen(rr) <= skip)
            continue;
        int pref = ns_get16(d);
        char t[256];
        if (pref >= best || ns_name_uncompress(ns_msg_base(msg), ns_msg_end(msg), d + skip, t, sizeof(t)) < 0 || !name_ok(t))
            continue;
        best = pref;
        snprintf(host, hn, "%s", t);
        if (port)
            *port = type == ns_t_srv ? ns_get16(d + 4) : 0;
    }
    return best < (1 << 20);
}

static bool answers(const char *host, int port)
{
    char sp[12];
    snprintf(sp, sizeof(sp), "%d", port);
    struct addrinfo hint = { .ai_socktype = SOCK_STREAM }, *res = NULL;
    if (getaddrinfo(host, sp, &hint, &res) || !res)
        return false;
    bool ok = false;
    int fd = socket(res->ai_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd >= 0) {
        if (connect(fd, res->ai_addr, res->ai_addrlen) == 0) {
            ok = true;
        } else if (errno == EINPROGRESS) {
            struct pollfd p = { .fd = fd, .events = POLLOUT };
            int e = 1;
            socklen_t l = sizeof(e);
            ok = poll(&p, 1, 4000) == 1 && !getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &l) && !e;
        }
        close(fd);
    }
    freeaddrinfo(res);
    return ok;
}

/* The last two labels ("mx1.mail.example.com" -> "example.com"; three under "co.uk" and the like). */
static const char *base_domain(const char *h)
{
    const char *dot[3] = { NULL, NULL, NULL };
    for (const char *p = h + strlen(h); p > h; p--)
        if (p[-1] == '.') {
            if (!dot[0])
                dot[0] = p;
            else if (!dot[1])
                dot[1] = p;
            else {
                dot[2] = p;
                break;
            }
        }
    if (!dot[1])
        return h;
    size_t second = (size_t)(dot[0] - dot[1]) - 1;
    if (second <= 3)
        return dot[2] ? dot[2] : h;
    return dot[1];
}

static bool inside(const char *host, const char *domain)
{
    size_t h = strlen(host), d = strlen(domain);
    return h >= d && !strcasecmp(host + h - d, domain) && (h == d || host[h - d - 1] == '.');
}

static bool look(const char *domain, struct mail_found *f)
{
    bool plain = getenv("MELLAGUI_MAIL_AUTO_PLAIN") != NULL;
    char url[600], h[256];
    if (from_table(domain, f))
        return true;
    snprintf(url, sizeof(url), "https://autoconfig.%s/mail/config-v1.1.xml", domain);
    if (fetch(url, domain, plain, f))
        return true;
    snprintf(url, sizeof(url), "https://%s/.well-known/autoconfig/mail/config-v1.1.xml", domain);
    if (fetch(url, domain, plain, f))
        return true;
    if (ispdb(domain, plain, f))
        return true;
    if (getenv("MELLAGUI_MAIL_NODNS"))
        return false;
    if (dns_one(domain, ns_t_mx, h, sizeof(h), NULL)) {
        if (inside(h, "google.com") || inside(h, "googlemail.com")) {
            from_table("gmail.com", f);
            return true;
        }
        if (inside(h, "outlook.com")) {
            from_table("outlook.com", f);
            return true;
        }
        if (inside(h, "zonemx.eu")) {
            from_table("zone.eu", f);
            return true;
        }
        const char *b = base_domain(h);
        if (strcasecmp(b, domain) && ispdb(b, plain, f)) {
            f->trusted = inside(f->imap_host, domain);                  /* (DNS said where to look) */
            return true;
        }
    }
    int port = 0;
    snprintf(url, sizeof(url), "_imaps._tcp.%s", domain);
    if (dns_one(url, ns_t_srv, h, sizeof(h), &port) && port) {
        memset(f, 0, sizeof(*f));
        snprintf(f->imap_host, sizeof(f->imap_host), "%.219s", h);
        f->imap_port = port;
        f->imap_sec = IMAP_SSL;
        snprintf(url, sizeof(url), "_submissions._tcp.%s", domain);
        if (dns_one(url, ns_t_srv, h, sizeof(h), &port) && port) {
            f->smtp_sec = IMAP_SSL;
        } else {
            snprintf(url, sizeof(url), "_submission._tcp.%s", domain);
            if (!dns_one(url, ns_t_srv, h, sizeof(h), &port) || !port)
                h[0] = 0;
            f->smtp_sec = IMAP_STARTTLS;
        }
        snprintf(f->smtp_host, sizeof(f->smtp_host), "%.219s", h);
        f->smtp_port = port;
        f->trusted = inside(f->imap_host, domain) && (!f->smtp_host[0] || inside(f->smtp_host, domain));
        return true;
    }
    static const char *const PRE[2] = { "imap.", "mail." };
    for (int i = 0; i < 2; i++) {
        memset(f, 0, sizeof(*f));
        snprintf(f->imap_host, sizeof(f->imap_host), "%s%.200s", PRE[i], domain);
        if (!answers(f->imap_host, 993))
            continue;
        f->imap_port = 993;
        f->imap_sec = IMAP_SSL;
        static const char *const OUT[2] = { "smtp.", "mail." };
        for (int k = 0; k < 4 && !f->smtp_port; k++) {
            char o[220];
            snprintf(o, sizeof(o), "%s%.200s", OUT[k / 2], domain);
            int pt = k % 2 ? 587 : 465;
            if (answers(o, pt)) {
                snprintf(f->smtp_host, sizeof(f->smtp_host), "%s", o);
                f->smtp_port = pt;
                f->smtp_sec = pt == 465 ? IMAP_SSL : IMAP_STARTTLS;
            }
        }
        f->trusted = true;                                              /* (names of the domain itself; the certificate is checked at login) */
        return true;
    }
    return false;
}

/* ---- the program's side --------------------------------------------------------------------------------------------- */

bool mailauto_start(struct mailauto *a, const char *address)
{
    mailauto_cancel(a);
    const char *at = strrchr(address, '@');
    if (!at || at == address || !strchr(at, '.') || !name_ok(at + 1) || strlen(at + 1) > 180)
        return false;
    int fd[2];
    if (pipe(fd) < 0)
        return false;
    pid_t p = fork();
    if (p < 0) {
        close(fd[0]);
        close(fd[1]);
        return false;
    }
    if (p == 0) {
        setpgid(0, 0);
        signal(SIGCHLD, SIG_DFL);
        dup2(fd[1], 1);
        for (int k = 3; k < 256; k++)
            close(k);
        struct mail_found f;
        if (look(at + 1, &f)) {
            char line[600];
            int n = snprintf(line, sizeof(line), "%s %d %d %s %d %d %d %d\n", f.imap_host, f.imap_port, (int)f.imap_sec, f.smtp_host[0] ? f.smtp_host : "-", f.smtp_port,
                             (int)f.smtp_sec, f.user_local, f.trusted);
            if (n > 0 && write(1, line, (size_t)n) != n)
                _exit(1);
        }
        _exit(0);
    }
    setpgid(p, p);
    close(fd[1]);
    fcntl(fd[0], F_SETFL, fcntl(fd[0], F_GETFL) | O_NONBLOCK);
    fcntl(fd[0], F_SETFD, FD_CLOEXEC);
    a->pid = p;
    a->fd = fd[0];
    a->len = 0;
    return true;
}

int mailauto_poll(struct mailauto *a, struct mail_found *f)
{
    if (!a->pid)
        return MAILAUTO_NOTHING;
    for (;;) {
        ssize_t r = a->len < sizeof(a->buf) - 1 ? read(a->fd, a->buf + a->len, sizeof(a->buf) - 1 - a->len) : 0;
        if (r > 0) {
            a->len += (size_t)r;
            continue;
        }
        if (r < 0 && (errno == EAGAIN || errno == EINTR))
            return MAILAUTO_RUNNING;
        break;
    }
    a->buf[a->len] = 0;
    memset(f, 0, sizeof(*f));
    int isec, ssec, local, trusted;
    bool ok = sscanf(a->buf, "%219s %d %d %219s %d %d %d %d", f->imap_host, &f->imap_port, &isec, f->smtp_host, &f->smtp_port, &ssec, &local, &trusted) == 8;
    if (ok) {
        f->imap_sec = (enum imap_security)isec;
        f->smtp_sec = (enum imap_security)ssec;
        f->user_local = local;
        f->trusted = trusted;
        if (!strcmp(f->smtp_host, "-"))
            f->smtp_host[0] = 0;
    }
    mailauto_cancel(a);
    return ok ? MAILAUTO_FOUND : MAILAUTO_NOTHING;
}

void mailauto_cancel(struct mailauto *a)
{
    if (!a->pid)
        return;
    kill(-a->pid, SIGKILL);
    kill(a->pid, SIGKILL);
    waitpid(a->pid, NULL, 0);
    close(a->fd);
    a->pid = 0;
    a->len = 0;
}

/* ---- checks ---- */

#define CHECK(c) \
    do { \
        if (!(c)) { \
            fprintf(stderr, "mailauto selftest: line %d: %s\n", __LINE__, #c); \
            bad++; \
        } \
    } while (0)

int mailauto_selftest(void)
{
    int bad = 0;
    struct mail_found f;
    static const char X[] = "<clientConfig><emailProvider><incomingServer type=\"pop3\"><hostname>pop.x.org</hostname><port>995</port><socketType>SSL</socketType></incomingServer>"
                            "<incomingServer type=\"imap\"><hostname>imap.%EMAILDOMAIN%</hostname><port>143</port><socketType>plain</socketType></incomingServer>"
                            "<incomingServer type=\"imap\"><hostname> imap.%EMAILDOMAIN% </hostname><port>993</port><socketType>SSL</socketType><username>%EMAILLOCALPART%</username>"
                            "</incomingServer><outgoingServer type=\"smtp\"><hostname>smtp.x.org</hostname><port>587</port><socketType>STARTTLS</socketType></outgoingServer>";
    CHECK(mailauto_parse_xml(X, "x.org", false, &f) && !strcmp(f.imap_host, "imap.x.org") && f.imap_port == 993 && f.imap_sec == IMAP_SSL && f.user_local);
    CHECK(!strcmp(f.smtp_host, "smtp.x.org") && f.smtp_port == 587 && f.smtp_sec == IMAP_STARTTLS);
    CHECK(mailauto_parse_xml(X, "x.org", true, &f) && f.imap_port == 143 && f.imap_sec == IMAP_PLAIN);
    CHECK(!mailauto_parse_xml("<incomingServer type=\"imap\"><hostname>bad host;</hostname><port>993</port><socketType>SSL</socketType></incomingServer>", "x.org", false, &f));
    CHECK(!mailauto_parse_xml("<incomingServer type=\"imap\">", "x.org", false, &f));
    CHECK(from_table("GMail.com", &f) && !strcmp(f.imap_host, "imap.gmail.com") && f.trusted && !from_table("x.org", &f));
    CHECK(mailauto_note("a@gmail.com") && mailauto_note("imap.gmail.com") && !mailauto_note("a@x.org"));
    CHECK(!strcmp(base_domain("mx1.mail.example.com"), "example.com") && !strcmp(base_domain("mx.example.co.uk"), "example.co.uk") && !strcmp(base_domain("x.org"), "x.org"));
    CHECK(inside("imap.x.org", "x.org") && !inside("imapx.org", "x.org"));
    printf("mailauto selftest %s\n", bad ? "FAILED" : "ok");
    return bad ? 1 : 0;
}
