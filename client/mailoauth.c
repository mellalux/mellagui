/*
 * mailoauth.c - OAuth2 device code sign-in for mellagui-mail (mailoauth.h).
 */
#include "mailoauth.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define SCOPE "https://outlook.office.com/IMAP.AccessAsUser.All https://outlook.office.com/SMTP.Send offline_access"

bool oauth_valid_client(const char *id)
{
    size_t n = strlen(id);
    if (n < 8 || n > 90)
        return false;
    for (; *id; id++)
        if (!isalnum((unsigned char)*id) && *id != '-')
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
    if (!base || !*base)
        base = "https://login.microsoftonline.com";
    snprintf(url, sizeof(url), "%s/%s/oauth2/v2.0/%s", base, o->tenant, endpoint);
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
        set_err(o, "The application (client) ID is not what Microsoft gives out: letters, digits and - only");
        return false;
    }
    snprintf(o->client, sizeof(o->client), "%s", client);
    snprintf(o->tenant, sizeof(o->tenant), "%s", tenant && *tenant && strspn(tenant, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") == strlen(tenant) ? tenant : "common");
    char sc[300], body[600];
    urlenc(SCOPE, sc, sizeof(sc));
    snprintf(body, sizeof(body), "client_id=%s&scope=%s", o->client, sc);
    if (!run(o, 1, "devicecode", body)) {
        set_err(o, "Could not start curl");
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
        set_err(o, "The application (client) ID is not what Microsoft gives out: letters, digits and - only");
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
        set_err(o, "Could not start curl");
    return ok;
}

static void poll_token(struct oauth *o)
{
    char dc[sizeof(o->device) * 3 + 8], body[sizeof(o->device) * 3 + 400];
    urlenc(o->device, dc, sizeof(dc));
    snprintf(body, sizeof(body), "client_id=%s&grant_type=urn%%3Aietf%%3Aparams%%3Aoauth%%3Agrant-type%%3Adevice_code&device_code=%s", o->client, dc);
    if (!run(o, 2, "token", body))
        set_err(o, "Could not start curl");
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
            snprintf(m, sizeof(m), "Microsoft says: %.200s", desc);
            set_err(o, m);
        }
    } else {
        set_err(o, o->len ? "Microsoft's answer was not understood" : "No answer from Microsoft (is the net up?)");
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
                    snprintf(m, sizeof(m), "Microsoft says: %.200s", d);
                    set_err(o, m);
                } else {
                    set_err(o, o->len ? "Microsoft's answer was not understood" : "No answer from Microsoft (is the net up?)");
                }
            }
        } else {
            take_token(o);
        }
        explicit_bzero(o->buf, sizeof(o->buf));
        o->len = 0;
        return o->state;
    }
    if (o->state == OAUTH_CODE && o->job != 3) {
        time_t now = time(NULL);
        if (now >= o->expires)
            set_err(o, "The code ran out: start again");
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
    char e[32];
    urlenc("a b&c", e, sizeof(e));
    CHECK(!strcmp(e, "a%20b%26c"));
    return bad;
#undef CHECK
}
