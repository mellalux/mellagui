#ifndef MELLAGUI_MAILMSG_H
#define MELLAGUI_MAILMSG_H

/*
 * One mail message read as text, for mellagui-mail: the headers (RFC 5322, words in RFC 2047 form), the MIME tree (RFC 2045 / 2046: multipart, base64,
 * quoted-printable, the character set of a part) and the text to show. Nothing but libc: the character sets are the tables of cptables.h and mailcp.h
 * (UTF-8, US-ASCII, ISO-8859-1 / 2 / 4 / 5 / 13 / 15, windows-1250 / 1251 / 1252 / 1253 / 1254 / 1257, KOI8-R); an unknown one is read as windows-1252.
 * Everything that comes out is UTF-8, malloc'd, and a damaged message gives what could be read, never a crash (the fuzzer-minded way: every length is checked).
 *
 *   mm_parse(raw, n, &m)    the message (raw = what the server sent for BODY[], lines end CRLF or LF)
 *   m.text                  the body to show: text/plain, else the HTML turned into text; a multipart/alternative gives one of its parts, a multipart/mixed
 *                           all of its text parts one after the other
 *   m.part[]                what is not shown as text: attachments and pictures, decoded (`data`), with their names
 *
 * The small ones are here for the list, too (mm_header_value, mm_decode_words, mm_date, mm_address). Owner: mailmsg.c.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

struct mm_part {
    char type[64];                      /* "image/png" (lower case) */
    char name[200];                     /* the file name, UTF-8 (empty = none) */
    uint8_t *data;                      /* decoded; NUL terminated one byte past `len` */
    size_t len;
    bool inl;                           /* Content-Disposition: inline (a picture of the page) */
    char cid[200];                      /* Content-ID without <> ("" = none) */
    bool embedded;                      /* a picture the HTML shows ("cid:...") */
};

struct mm_msg {
    char *from, *to, *cc, *bcc, *subject, *date_text, *msgid, *reply_to;       /* decoded headers (NULL when there is none) */
    char *irt, *refs;                   /* In-Reply-To: and References: (a draft that is edited keeps them) */
    time_t date;                        /* the Date header, 0 when it cannot be read */
    char *text;                         /* the body to show, never NULL after mm_parse */
    char *html;                         /* the HTML body as UTF-8, NULL when there is none */
    bool html_only;                     /* text came from an HTML part (nothing else was there) */
    struct mm_part *part;
    int npart;
    int nutf;                           /* (the bytes that were not valid in their character set and were shown as ?) */
};

int mm_parse(const char *raw, size_t n, struct mm_msg *m);              /* 0 */
void mm_free(struct mm_msg *m);

/* The value of a header (folded lines joined by one blank, trimmed) out of a block of headers (`hdr`, `n` bytes: the part before the first empty line). The name is
 * matched without regard to case. Returns a malloc'd string, or NULL when the header is not there. */
char *mm_header_value(const char *hdr, size_t n, const char *name);
/* "=?UTF-8?B?...?=" words turned into UTF-8 (words of one header separated by blanks only are joined). malloc'd. */
char *mm_decode_words(const char *s);
/* An RFC 5322 date ("Tue, 1 Jul 2003 10:52:37 +0200", also without the weekday or the seconds, and the zone names UT / GMT / EST ...) as a UNIX time; 0 = unreadable. */
time_t mm_date(const char *s);
/* The first address of a header ("Name" <a@b>, a@b (Name), Name <a@b>, ...): the name (UTF-8, empty when there is none) and the address. */
void mm_address(const char *value, char *name, size_t nn, char *addr, size_t na);
/* Every address of a header, one by one (for a reply to all): returns the number found, fills at most `max` addr[] (each up to 254 bytes). */
int mm_addresses(const char *value, char (*addr)[256], int max);

/* Text in a character set ("iso-8859-1", NULL = UTF-8) as UTF-8: malloc'd, NUL terminated; *bad = the bytes that were not valid (shown as ?). */
char *mm_to_utf8(const char *charset, const char *s, size_t n, int *bad);
/* base64 and quoted-printable (header = the "Q" encoding of RFC 2047: _ is a blank). The result has room for n bytes + 4. Returns the length. */
size_t mm_base64(const char *s, size_t n, uint8_t *out);
size_t mm_qp(const char *s, size_t n, uint8_t *out, bool header);
/* HTML as plain text: tags dropped, <br> <p> <div> <li> <tr> become line ends, <style> and <script> go, &entities; read. malloc'd. */
char *mm_html_text(const char *html, size_t n);
/* "&amp;" "&#228;" "&euro;" at s: the bytes it takes and the character (0 = no entity there). */
size_t mm_entity(const char *s, size_t n, uint32_t *cp);
/* Modified UTF-7 (RFC 3501 5.1.3), the way folder names travel: both directions, malloc'd. */
char *mm_utf7_decode(const char *s);
char *mm_utf7_encode(const char *utf8);

/* ---- writing a message ---- */

/* A file that goes with a message. */
struct mm_att {
    const char *name;                   /* UTF-8 */
    const char *type;                   /* "image/png"; NULL or odd = application/octet-stream */
    const uint8_t *data;
    size_t len;
};

/* A picture the HTML shows ("cid:" + cid). */
struct mm_inline {
    const char *cid, *type;
    const uint8_t *data;
    size_t len;
};

#define MM_REPLY_TYPE "text/calendar; method=REPLY; charset=UTF-8"

struct mm_out {
    const char *from_name, *from_addr;  /* From: Name <addr> */
    const char *bcc;                    /* only a draft has it (NULL: no such line) */
    const char *to, *cc;                /* as typed: a comma list of "a@b.c" or "Name <a@b.c>" (names may be UTF-8) */
    const char *subject;                /* UTF-8 */
    const char *body;                   /* UTF-8, lines end LF */
    const char *in_reply_to, *references;      /* "<id>" / "<id> <id>" or NULL (a reply) */
    time_t date;                        /* 0 = now */
    const struct mm_att *att;           /* natt files: the message is multipart/mixed then, the text first */
    int natt;
    const char *html;                   /* the same words with their looks: a multipart/alternative with `body` then */
    const struct mm_inline *inl;        /* ninl pictures of it: multipart/related */
    int ninl;
};

/* The message as it goes into SMTP / APPEND: CRLF line ends, headers folded under 78 columns, every non-ASCII header as RFC 2047 words, the body 7bit or
 * quoted-printable UTF-8. malloc'd, NUL terminated (*len without it). NULL when there is no From address. */
char *mm_build(const struct mm_out *o, size_t *len);
/* Header text as ASCII: "=?UTF-8?B?...?=" words (each under 75 characters, cut between characters) when there is anything but ASCII. */
char *mm_encode_words(const char *utf8);
/* "a@b.c, Name <a@b.c>" as a header value that is safe: names with specials quoted, non-ASCII ones as words. malloc'd. */
char *mm_format_addresses(const char *typed);
/* "Re: x" from "x" (and "Re: x" stays "Re: x"; also for "Fwd:"); malloc'd. */
char *mm_prefix_subject(const char *subject, const char *prefix);
/* A reply's quoted text: "On <date>, <who> wrote:" and every line of `text` after "> ". malloc'd. */
char *mm_quote_reply(const char *who, time_t date, const char *text);
/* The Reply-To: or From: address, and for reply-all every address of To: and Cc: but `me`. n = how many (at most max). */
int mm_reply_all(const struct mm_msg *m, const char *me, char (*addr)[256], int max);

/* A header's addresses as a person edits them: "Name <a@b>, c@d", names decoded, one that holds a comma or a bracket quoted. malloc'd. */
char *mm_edit_addresses(const char *value);
/* The MIME type of a file by its name's ending (application/octet-stream when it says nothing). */
const char *mm_type_for(const char *name);

int mm_selftest(void);                  /* the checks, 0 when all pass (prints what failed) */

#endif
