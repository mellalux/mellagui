/*
 * mailthread.c - conversations (mailthread.h).
 */
#include "mailthread.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

struct key {
    const char *s;
    int len, m;
};

static int root(int *up, int i)
{
    while (up[i] != i)
        i = up[i] = up[up[i]];
    return i;
}

/* The smaller index (the newer message) stands for the conversation. */
static void join(int *up, int a, int b)
{
    a = root(up, a);
    b = root(up, b);
    if (a < b)
        up[b] = a;
    else
        up[a] = b;
}

static int cmp_id(const void *x, const void *y)
{
    const struct key *a = x, *b = y;
    int n = a->len < b->len ? a->len : b->len, c = memcmp(a->s, b->s, (size_t)n);
    return c ? c : a->len - b->len;
}

/* Subjects without regard to case; the same subject: the older message first. */
static int cmp_subject(const void *x, const void *y)
{
    const struct key *a = x, *b = y;
    int c = strcasecmp(a->s, b->s);
    return c ? c : b->m - a->m;
}

/* The subject without "Re:", "Fwd:" and their relatives; *reply = there was one. */
static const char *base_subject(const char *s, bool *reply)
{
    static const char *const pre[] = { "re:", "fwd:", "fw:", "aw:", "sv:", "vs:" };
    *reply = false;
    for (;;) {
        while (*s == ' ' || *s == '\t')
            s++;
        size_t i = 0;
        while (i < sizeof(pre) / sizeof(*pre) && strncasecmp(s, pre[i], strlen(pre[i])))
            i++;
        if (i == sizeof(pre) / sizeof(*pre))
            return s;
        s += strlen(pre[i]);
        *reply = true;
    }
}

/* The <...> ids in s, at most max. */
static int ids(const char *s, int m, struct key *out, int max)
{
    int n = 0;
    while (s && n < max && (s = strchr(s, '<'))) {
        const char *e = strchr(s + 1, '>');
        if (!e)
            break;
        out[n++] = (struct key){ s, (int)(e - s) + 1, m };
        s = e + 1;
    }
    return n;
}

#define IDS_EACH 24

int mt_rows(const struct imap_msg *ms, int n, bool group, const uint32_t *open, int nopen, struct mt_row *rows, int *th)
{
    if (n <= 0)
        return 0;
    for (int i = 0; i < n; i++)
        th[i] = i;
    struct key *k = group && n > 1 ? malloc(sizeof(*k) * (size_t)n * IDS_EACH) : NULL;
    if (k) {
        int nk = 0;
        for (int i = 0; i < n; i++) {
            nk += ids(ms[i].msgid, i, k + nk, 1);
            nk += ids(ms[i].ref, i, k + nk, IDS_EACH - 1);
        }
        qsort(k, (size_t)nk, sizeof(*k), cmp_id);
        for (int i = 1; i < nk; i++)
            if (!cmp_id(&k[i - 1], &k[i]))
                join(th, k[i - 1].m, k[i].m);
        nk = 0;
        for (int i = 0; i < n; i++) {
            bool reply;
            const char *s = base_subject(ms[i].subject ? ms[i].subject : "", &reply);
            if (*s)
                k[nk++] = (struct key){ s, 0, i };
        }
        qsort(k, (size_t)nk, sizeof(*k), cmp_subject);
        for (int i = 1; i < nk; i++) {                          /* a reply goes with the one before it; a new letter with an old subject starts anew */
            bool reply;
            base_subject(ms[k[i].m].subject, &reply);
            if (reply && !strcasecmp(k[i - 1].s, k[i].s))
                join(th, k[i - 1].m, k[i].m);
        }
        free(k);
    }
    for (int i = 0; i < n; i++)
        th[i] = root(th, i);
    /* (th[i] <= i: the newest of each comes first, so its row is made before the others are counted into it) */
    int nr = 0;
    int *chain = n > 0 ? malloc(sizeof(*chain) * (size_t)(unsigned)n * 2) : NULL, *next = chain, *last = chain ? chain + n : NULL;
    for (int i = 0; chain && i < n; i++) {
        next[i] = -1;
        if (th[i] != i)
            next[last[th[i]]] = i;
        last[th[i]] = i;
    }
    for (int i = 0; i < n; i++) {
        if (chain && th[i] != i)
            continue;
        struct mt_row head = { .m = i };
        int count = 0;
        for (int j = i; j >= 0; j = chain ? next[j] : -1) {
            count++;
            head.unread |= !(ms[j].flags & IMAP_SEEN);
            for (int o = 0; o < nopen; o++)
                head.open |= open[o] == ms[j].uid;
        }
        head.count = count > 1 ? count : 0;
        head.open &= count > 1;
        rows[nr++] = head;
        for (int j = head.open ? next[i] : -1; j >= 0; j = next[j])
            rows[nr++] = (struct mt_row){ .m = j, .child = true };
    }
    free(chain);
    return nr;
}

int mt_selftest(void)
{
    /* newest first: a reply by subject only, one tied by References, a new letter with an old subject, the letters they belong to */
    static char *const sub[] = { "Re: Lunch", "Other words", "Lunch", "Plan", "lunch" }, *const id[] = { "<5>", "<4>", "<3>", "<2>", "<1>" },
                      *const ref[] = { "", "<0> <2>", "", "", "" };
    struct imap_msg m[5] = { 0 };
    for (int i = 0; i < 5; i++)
        m[i] = (struct imap_msg){ .uid = (uint32_t)(10 - i), .flags = i == 4 ? 0 : IMAP_SEEN, .subject = sub[i], .msgid = id[i], .ref = ref[i] };
    struct mt_row r[5];
    int th[5], bad = 0;
    bad += mt_rows(m, 5, false, NULL, 0, r, th) != 5 || r[0].count;
    bad += mt_rows(m, 5, true, NULL, 0, r, th) != 3;            /* {0, 2}: the reply joins the letter before it; {1, 3} by id; {4} alone */
    bad += r[0].m != 0 || r[0].count != 2 || r[1].m != 1 || r[1].count != 2 || r[2].m != 4 || r[2].count || !r[2].unread;
    uint32_t open = 7;                                          /* (the older one of {1, 3}) */
    bad += mt_rows(m, 5, true, &open, 1, r, th) != 4 || !r[1].open || r[2].m != 3 || !r[2].child || r[3].m != 4;
    bad += mt_rows(m, 0, true, NULL, 0, r, th) != 0;
    return bad;
}
