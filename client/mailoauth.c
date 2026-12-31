/*
 * mailoauth.c - OAuth2 device code sign-in for mellagui-mail (mailoauth.h).
 */
#include "mailoauth.h"
#include "../src/sha256.h"
#include "../src/lang.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#define SCOPE "https://outlook.office.com/IMAP.AccessAsUser.All https://outlook.office.com/SMTP.Send offline_access"

bool oauth_valid_client(const char *id)
{
    size_t n = strlen(id);
    if (n < 8 || n > 90)
        return false;
    for (; *id; id++)
        if (!isalnum((unsigned char)*id) && *id != '-' && *id != '.' && *id != '_')
            return false;
    return true;
}

const char *oauth_token_of(const char *pass)
{
    return pass && !strncmp(pass, OAUTH_PFX, sizeof(OAUTH_PFX) - 1) ? pass + sizeof(OAUTH_PFX) - 1 : NULL;
}

char *oauth_xoauth2(const char *user, const char *token, size_t *len)
{
    size_t n = strlen(user) + strlen(token) + 32;
    char *s = malloc(n);
    if (!s)
        return NULL;
    int k = snprintf(s, n, "user=%s\001auth=Bearer %s\001\001", user, token);
    *len = (size_t)k;
    return s;
}

/* The string value of "key" in a flat JSON object (escapes: \/ \" \\ \n \uXXXX is left as it is); false when it is not there. */
static bool json_str(const char *j, const char *key, char *out, size_t n)
{
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(j, pat);
    if (!p)
        return false;
    p += strlen(pat);
    while (*p == ' ' || *p == ':' || *p == '\t' || *p == '\n')
        p++;
    if (*p != '"')
        return false;
    p++;
    size_t o = 0;
    for (; *p && *p != '"'; p++) {
        char c = *p;
        if (c == '\\' && p[1]) {
            p++;
            c = *p == 'n' ? ' ' : *p;
        }
        if (o + 1 >= n)
            return false;                                       /* too long to be what it should be */
        out[o++] = c;
    }
    out[o] = 0;
    return *p == '"';
}

static long json_num(const char *j, const char *key)
{
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(j, pat);
    if (!p)
        return -1;
    p += strlen(pat);
    while (*p == ' ' || *p == ':' || *p == '"')
        p++;
    return isdigit((unsigned char)*p) ? atol(p) : -1;
}

static void urlenc(const char *s, char *out, size_t n)
{
    size_t o = 0;
    for (; *s && o + 4 < n; s++) {
        if (isalnum((unsigned char)*s) || *s == '-' || *s == '_' || *s == '.' || *s == '~')
            out[o++] = *s;
        else
            o += (size_t)snprintf(out + o, n - o, "%%%02X", (unsigned char)*s);
    }
    out[o] = 0;
}

/* One curl: the request body goes in through its stdin (the codes and tokens are never on a command line), the answer comes back through a pipe. */
static bool run(struct oauth *o, int job, const char *endpoint, const char *body)
{
    char url[400];
    const char *base = getenv("MELLAGUI_MAIL_OAUTH_URL");
    if (o->google)
        snprintf(url, sizeof(url), "%s/%s", base && *base ? base : "https://oauth2.googleapis.com", getenv("MELLAGUI_MAIL_OAUTH_URL") ? "google/token" : "token");
    else
        snprintf(url, sizeof(url), "%s/%s/oauth2/v2.0/%s", base && *base ? base : "https://login.microsoftonline.com", o->tenant, endpoint);
    int in[2], out[2];
    if (pipe(in) < 0)
        return false;
    if (pipe(out) < 0) {
        close(in[0]);
        close(in[1]);
        return false;
    }
    pid_t p = fork();
    if (p < 0) {
        close(in[0]);
        close(in[1]);
        close(out[0]);
        close(out[1]);
        return false;
    }
    if (p == 0) {
        dup2(in[0], 0);
        dup2(out[1], 1);
        for (int k = 3; k < 256; k++)
            close(k);
        const char *curl = getenv("MELLAGUI_MAIL_CURL");
        if (!curl || !*curl)
            curl = "curl";
        const char *proto = strncmp(url, "https://", 8) ? "=http,https" : "=https";
        execlp(curl, curl, "-sS", "--proto", proto, "--max-time", "30", "--max-filesize", "65536", "-A", "mellagui-mail", "--data-binary", "@-", "--", url, (char *)NULL);
        _exit(127);
    }
    close(in[0]);
    close(out[1]);
    signal(SIGPIPE, SIG_IGN);
    size_t n = strlen(body), at = 0;
    while (at < n) {
        ssize_t w = write(in[1], body + at, n - at);
        if (w <= 0)
            break;
        at += (size_t)w;
    }
    close(in[1]);
    fcntl(out[0], F_SETFL, fcntl(out[0], F_GETFL) | O_NONBLOCK);
    o->pid = p;
    o->fd = out[0];
    o->len = 0;
    o->job = job;
    o->state = OAUTH_RUNNING;
    return true;
}

static void set_err(struct oauth *o, const char *m)
{
    snprintf(o->err, sizeof(o->err), "%s", m);
    o->state = OAUTH_FAILED;
}

bool oauth_device_start(struct oauth *o, const char *client, const char *tenant)
{
    oauth_cancel(o);
    memset(o, 0, sizeof(*o));
    o->fd = -1;
    if (!oauth_valid_client(client)) {
        set_err(o, tr("The application (client) ID is not what Microsoft gives out: letters, digits and - only"));
        return false;
    }
    snprintf(o->client, sizeof(o->client), "%s", client);
    snprintf(o->tenant, sizeof(o->tenant), "%s", tenant && *tenant && strspn(tenant, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") == strlen(tenant) ? tenant : "common");
    char sc[300], body[600];
    urlenc(SCOPE, sc, sizeof(sc));
    snprintf(body, sizeof(body), "client_id=%s&scope=%s", o->client, sc);
    if (!run(o, 1, "devicecode", body)) {
        set_err(o, tr("Could not start curl"));
        return false;
    }
    return true;
}

bool oauth_refresh_start(struct oauth *o, const char *client, const char *tenant, const char *refresh)
{
    oauth_cancel(o);
    memset(o, 0, sizeof(*o));
    o->fd = -1;
    if (!oauth_valid_client(client)) {
        set_err(o, tr("The application (client) ID is not what Microsoft gives out: letters, digits and - only"));
        return false;
    }
    snprintf(o->client, sizeof(o->client), "%s", client);
    snprintf(o->tenant, sizeof(o->tenant), "%s", tenant && *tenant && strspn(tenant, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") == strlen(tenant) ? tenant : "common");
    char sc[300], rt[OAUTH_TOK * 3 + 8], body[OAUTH_TOK * 3 + 700];
    urlenc(SCOPE, sc, sizeof(sc));
    urlenc(refresh, rt, sizeof(rt));
    snprintf(body, sizeof(body), "client_id=%s&grant_type=refresh_token&scope=%s&refresh_token=%s", o->client, sc, rt);
    bool ok = run(o, 3, "token", body);
    explicit_bzero(body, sizeof(body));
    explicit_bzero(rt, sizeof(rt));
    if (!ok)
        set_err(o, tr("Could not start curl"));
    return ok;
}

static void b64url(const uint8_t *d, size_t n, char *out, size_t cap)
{
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    size_t o = 0;
    for (size_t i = 0; i < n && o + 4 < cap; i += 3) {
        uint32_t v = (uint32_t)d[i] << 16 | (i + 1 < n ? (uint32_t)d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
        out[o++] = T[v >> 18];
        out[o++] = T[(v >> 12) & 63];
        if (i + 1 < n)
            out[o++] = T[(v >> 6) & 63];
        if (i + 2 < n)
            out[o++] = T[v & 63];
    }
    out[o] = 0;
}

static bool random_bytes(uint8_t *b, size_t n)
{
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    bool ok = read(fd, b, n) == (ssize_t)n;
    close(fd);
    return ok;
}

#define GSCOPE "https://mail.google.com/"

static void google_init(struct oauth *o, const char *client, const char *secret)
{
    oauth_cancel(o);
    memset(o, 0, sizeof(*o));
    o->fd = -1;
    o->lfd = -1;
    o->google = true;
    snprintf(o->client, sizeof(o->client), "%s", client);
    snprintf(o->secret, sizeof(o->secret), "%s", secret);
}

bool oauth_google_start(struct oauth *o, const char *client, const char *secret)
{
    google_init(o, client, secret);
    if (!oauth_valid_client(client) || !secret[0] || strspn(secret, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") != strlen(secret)) {
        set_err(o, tr("Give the client ID and the client secret of your Google app, with a space between them"));
        return false;
    }
    uint8_t rnd[48];
    if (!random_bytes(rnd, sizeof(rnd))) {
        set_err(o, tr("No random numbers"));
        return false;
    }
    b64url(rnd, 32, o->verifier, sizeof(o->verifier));
    b64url(rnd + 32, 12, o->state_tok, sizeof(o->state_tok));
    uint8_t h[LM_SHA256_LEN];
    lm_sha256(o->verifier, strlen(o->verifier), h);
    char chal[64];
    b64url(h, sizeof(h), chal, sizeof(chal));
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    struct sockaddr_in sa = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK), .sin_port = 0 };
    socklen_t sl = sizeof(sa);
    if (fd < 0 || bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0 || listen(fd, 2) < 0 || getsockname(fd, (struct sockaddr *)&sa, &sl) < 0) {
        if (fd >= 0)
            close(fd);
        set_err(o, tr("Could not listen for the answer of the browser"));
        return false;
    }
    o->lfd = fd;
    o->port = ntohs(sa.sin_port);
    char cl[300], redir[80], re[200], sc[80];
    urlenc(client, cl, sizeof(cl));
    snprintf(redir, sizeof(redir), "http://127.0.0.1:%d", o->port);
    urlenc(redir, re, sizeof(re));
    urlenc(GSCOPE, sc, sizeof(sc));
    const char *base = getenv("MELLAGUI_MAIL_OAUTH_URL");
    snprintf(o->url, sizeof(o->url), "%s/o/oauth2/v2/auth?client_id=%s&redirect_uri=%s&response_type=code&scope=%s&code_challenge=%s&code_challenge_method=S256&state=%s&access_type=offline&prompt=consent",
             base && *base ? "http://127.0.0.1/google" : "https://accounts.google.com", cl, re, sc, chal, o->state_tok);
    o->expires = time(NULL) + 600;
    o->job = 4;
    o->state = OAUTH_CODE;
    return true;
}

bool oauth_google_refresh(struct oauth *o, const char *client, const char *secret, const char *refresh)
{
    google_init(o, client, secret);
    if (!oauth_valid_client(client)) {
        set_err(o, tr("The client ID is not what Google gives out"));
        return false;
    }
    char cl[300], se[200], rt[OAUTH_TOK * 3 + 8], body[OAUTH_TOK * 3 + 700];
    urlenc(client, cl, sizeof(cl));
    urlenc(secret, se, sizeof(se));
    urlenc(refresh, rt, sizeof(rt));
    snprintf(body, sizeof(body), "client_id=%s&client_secret=%s&grant_type=refresh_token&refresh_token=%s", cl, se, rt);
    bool ok = run(o, 3, "token", body);
    explicit_bzero(body, sizeof(body));
    explicit_bzero(rt, sizeof(rt));
    if (!ok)
        set_err(o, tr("Could not start curl"));
    return ok;
}

/* The browser came back to 127.0.0.1: "GET /?code=...&state=... HTTP/1.1". Answered with a page that says to close it; the code is exchanged for the tokens. */
static void google_answer(struct oauth *o)
{
    int c = accept4(o->lfd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
    if (c < 0)
        return;
    char req[2048];
    size_t n = 0;
    for (int tries = 0; tries < 20 && n < sizeof(req) - 1; tries++) {
        ssize_t r = read(c, req + n, sizeof(req) - 1 - n);
        if (r > 0) {
            n += (size_t)r;
            if (memchr(req, '\n', n))
                break;
        } else if (r < 0 && (errno == EAGAIN || errno == EINTR)) {
            usleep(10000);
        } else {
            break;
        }
    }
    req[n] = 0;
    char code[400] = "", st[80] = "", err[80] = "";
    char *q = strstr(req, "GET /?");
    if (q) {
        q += 6;
        char *end = strchr(q, ' ');
        if (end)
            *end = 0;
        for (char *p = q; p && *p;) {
            char *amp = strchr(p, '&');
            if (amp)
                *amp = 0;
            if (!strncmp(p, "code=", 5))
                snprintf(code, sizeof(code), "%s", p + 5);
            else if (!strncmp(p, "state=", 6))
                snprintf(st, sizeof(st), "%s", p + 6);
            else if (!strncmp(p, "error=", 6))
                snprintf(err, sizeof(err), "%s", p + 6);
            p = amp ? amp + 1 : NULL;
        }
    }
    bool good = code[0] && !strcmp(st, o->state_tok) && strspn(code, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_%./") == strlen(code);
    const char *page = good ? "<html><body style=\"font-family:sans-serif\"><h3>Signed in.</h3>You can close this page and go back to the mail program.</body></html>"
                            : "<html><body style=\"font-family:sans-serif\"><h3>Not signed in.</h3>You can close this page.</body></html>";
    char resp[600];
    int rl = snprintf(resp, sizeof(resp), "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s", strlen(page), page);
    (void)!write(c, resp, (size_t)rl);
    close(c);
    if (!q || strcmp(st, o->state_tok))
        return;                                                 /* (a favicon, a stray request or one that is not for this sign-in: go on waiting) */
    close(o->lfd);
    o->lfd = -1;
    if (!good) {
        char m[160];
        snprintf(m, sizeof(m), tr("Google did not sign you in%s%.60s"), err[0] ? ": " : "", err);
        set_err(o, m);
        return;
    }
    char cl[300], se[200], dc[500], vf[200], re[200], body[1600], redir[80];
    urlenc(o->client, cl, sizeof(cl));
    urlenc(o->secret, se, sizeof(se));
    urlenc(code, dc, sizeof(dc));
    urlenc(o->verifier, vf, sizeof(vf));
    snprintf(redir, sizeof(redir), "http://127.0.0.1:%d", o->port);
    urlenc(redir, re, sizeof(re));
    snprintf(body, sizeof(body), "client_id=%s&client_secret=%s&grant_type=authorization_code&code=%s&code_verifier=%s&redirect_uri=%s", cl, se, dc, vf, re);
    if (!run(o, 2, "token", body))
        set_err(o, tr("Could not start curl"));
    explicit_bzero(body, sizeof(body));
    explicit_bzero(dc, sizeof(dc));
}

static void poll_token(struct oauth *o)
{
    char dc[sizeof(o->device) * 3 + 8], body[sizeof(o->device) * 3 + 400];
    urlenc(o->device, dc, sizeof(dc));
    snprintf(body, sizeof(body), "client_id=%s&grant_type=urn%%3Aietf%%3Aparams%%3Aoauth%%3Agrant-type%%3Adevice_code&device_code=%s", o->client, dc);
    if (!run(o, 2, "token", body))
        set_err(o, tr("Could not start curl"));
    explicit_bzero(body, sizeof(body));
    explicit_bzero(dc, sizeof(dc));
}

/* An answer of the token endpoint: a token, or what is wrong. */
static void take_token(struct oauth *o)
{
    char t[OAUTH_TOK], err[80], desc[200];
    if (json_str(o->buf, "access_token", t, sizeof(t))) {
        snprintf(o->access, sizeof(o->access), "%s", t);
        char r[OAUTH_TOK];
        if (json_str(o->buf, "refresh_token", r, sizeof(r)))
            snprintf(o->refresh, sizeof(o->refresh), "%s", r);
        explicit_bzero(r, sizeof(r));
        long ex = json_num(o->buf, "expires_in");
        o->expires = time(NULL) + (ex > 60 ? ex : 3000);
        o->state = OAUTH_TOKEN;
    } else if (json_str(o->buf, "error", err, sizeof(err))) {
        if (o->job == 2 && (!strcmp(err, "authorization_pending") || !strcmp(err, "slow_down"))) {
            o->next = time(NULL) + o->interval + (!strcmp(err, "slow_down") ? 5 : 0);
            o->state = OAUTH_CODE;
        } else {
            o->refresh_refused = o->job == 3 && !strcmp(err, "invalid_grant");
            if (!json_str(o->buf, "error_description", desc, sizeof(desc)))
                snprintf(desc, sizeof(desc), "%s", err);
            desc[strcspn(desc, "\r\n")] = 0;
            char m[260];
            snprintf(m, sizeof(m), "%s says: %.200s", o->google ? "Google" : "Microsoft", desc);
            set_err(o, m);
        }
    } else {
        set_err(o, o->len ? tr("The answer was not understood") : tr("No answer (is the net up?)"));
    }
    explicit_bzero(t, sizeof(t));
}

int oauth_poll(struct oauth *o)
{
    if (o->state == OAUTH_IDLE || o->state == OAUTH_TOKEN || o->state == OAUTH_FAILED)
        return o->state;
    if (o->pid) {
        for (;;) {
            if (o->len >= sizeof(o->buf) - 1)
                break;
            ssize_t r = read(o->fd, o->buf + o->len, sizeof(o->buf) - 1 - o->len);
            if (r > 0) {
                o->len += (size_t)r;
                continue;
            }
            if (r < 0 && (errno == EAGAIN || errno == EINTR))
                return o->state;
            break;
        }
        close(o->fd);
        o->fd = -1;
        waitpid(o->pid, NULL, 0);
        o->pid = 0;
        o->buf[o->len] = 0;
        if (o->job == 1) {
            char iv[16];
            long iv_n = json_num(o->buf, "interval"), ex = json_num(o->buf, "expires_in");
            (void)iv;
            if (json_str(o->buf, "device_code", o->device, sizeof(o->device)) && json_str(o->buf, "user_code", o->user_code, sizeof(o->user_code))) {
                if (!json_str(o->buf, "verification_uri", o->url, sizeof(o->url)))
                    snprintf(o->url, sizeof(o->url), "https://microsoft.com/devicelogin");
                o->interval = iv_n >= 1 && iv_n <= 60 ? (int)iv_n : 5;
                o->expires = time(NULL) + (ex > 30 ? ex : 900);
                o->next = time(NULL) + o->interval;
                o->state = OAUTH_CODE;
            } else {
                char d[200], m[260];
                if (json_str(o->buf, "error_description", d, sizeof(d))) {
                    d[strcspn(d, "\r\n")] = 0;
                    snprintf(m, sizeof(m), tr("Microsoft says: %.200s"), d);
                    set_err(o, m);
                } else {
                    set_err(o, o->len ? tr("Microsoft's answer was not understood") : tr("No answer from Microsoft (is the net up?)"));
                }
            }
        } else {
            take_token(o);
        }
        explicit_bzero(o->buf, sizeof(o->buf));
        o->len = 0;
        return o->state;
    }
    if (o->state == OAUTH_CODE && o->google && o->lfd >= 0) {
        if (time(NULL) >= o->expires) {
            close(o->lfd);
            o->lfd = -1;
            set_err(o, tr("The sign-in ran out: start again"));
        } else {
            google_answer(o);
        }
        return o->state;
    }
    if (o->state == OAUTH_CODE && o->job != 3) {
        time_t now = time(NULL);
        if (now >= o->expires)
            set_err(o, tr("The code ran out: start again"));
        else if (now >= o->next)
            poll_token(o);
    }
    return o->state;
}

void oauth_cancel(struct oauth *o)
{
    if (o->pid > 0) {
        kill(o->pid, SIGTERM);
        waitpid(o->pid, NULL, 0);
    }
    if (o->fd >= 0)
        close(o->fd);
    if (o->lfd > 0)
        close(o->lfd);
    o->lfd = -1;
    o->pid = 0;
    o->fd = -1;
    o->state = OAUTH_IDLE;
    explicit_bzero(o->buf, sizeof(o->buf));
    o->len = 0;
}

void oauth_wipe(struct oauth *o)
{
    oauth_cancel(o);
    explicit_bzero(o->access, sizeof(o->access));
    explicit_bzero(o->refresh, sizeof(o->refresh));
    explicit_bzero(o->device, sizeof(o->device));
    explicit_bzero(o->verifier, sizeof(o->verifier));
}

bool oauth_sync_token(bool google, const char *client, const char *tenant, const char *secret, const char *refresh, char *access, size_t an, char *newrefresh, size_t rn, bool *refused)
{
    static struct oauth o;                                      /* (big: not on the stack) */
    bool ok = google ? oauth_google_refresh(&o, client, secret, refresh) : oauth_refresh_start(&o, client, tenant, refresh);
    int st = ok ? OAUTH_RUNNING : OAUTH_FAILED;
    for (int i = 0; ok && i < 1250 && (st = oauth_poll(&o)) == OAUTH_RUNNING; i++)
        usleep(20000);
    if (refused)
        *refused = o.refresh_refused;
    ok = st == OAUTH_TOKEN;
    if (ok) {
        snprintf(access, an, "%s", o.access);
        snprintf(newrefresh, rn, "%s", o.refresh);
    }
    oauth_wipe(&o);
    return ok;
}

int oauth_selftest(void)
{
    int bad = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "oauth selftest: %s (line %d)\n", #c, __LINE__); bad++; } } while (0)
    CHECK(oauth_valid_client("0123abcd-4567-89ef-0123-456789abcdef"));
    CHECK(!oauth_valid_client("short"));
    CHECK(!oauth_valid_client("0123abcd 4567&scope=x"));
    char v[64];
    CHECK(json_str("{\"a\":\"b\",\"user_code\": \"ABCD-EFGH\"}", "user_code", v, sizeof(v)) && !strcmp(v, "ABCD-EFGH"));
    CHECK(!json_str("{\"a\":1}", "user_code", v, sizeof(v)));
    CHECK(json_num("{\"interval\":5,\"expires_in\": 900}", "expires_in") == 900);
    size_t n;
    char *x = oauth_xoauth2("me@x.com", "TOK", &n);
    CHECK(x && n == strlen("user=me@x.com") + 1 + strlen("auth=Bearer TOK") + 2 && x[n - 1] == 1 && x[n - 2] == 1);
    free(x);
    CHECK(!strcmp(oauth_token_of(OAUTH_PFX "abc"), "abc") && !oauth_token_of("abc"));
    uint8_t h[LM_SHA256_LEN];
    char b[64];
    lm_sha256("abc", 3, h);
    b64url(h, sizeof(h), b, sizeof(b));
    CHECK(!strcmp(b, "ungWv48Bz-pBQUDeXa4iI7ADYaOWF3qctBD_YfIAFa0"));
    CHECK(oauth_valid_client("123456-abc.apps.googleusercontent.com"));
    char e[32];
    urlenc("a b&c", e, sizeof(e));
    CHECK(!strcmp(e, "a%20b%26c"));
    return bad;
#undef CHECK
}
