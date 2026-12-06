/*
 * srvform.h - mellagui-server's forms of the services: a fixed list of settings kept in ONE small file of ours (a drop-in that comes last, so it wins),
 * the same way for PHP, time, DNS, the database and fail2ban. The table of a service is in mellagui-server.c; this file is what it is made of.
 *
 *   srv_form_value_ok(&f, v)             v is something the setting takes ("" = not set here, always fine)
 *   srv_form_render(&form, vals, &len)   the drop-in file: a header, then [Section] and "key<sep>value" lines for the values that are set (malloc'd)
 *   srv_form_parse(&form, text, n, vals) reads back what render wrote - and ONLY that (anything else: false: a file somebody wrote by hand is never
 *                                        overwritten by the form)
 *   srv_form_base(files, section, key, blank)  (blank: "Key value" lines, else "key = value") what the system's own files say about a key now (the first value found in the last file that has one;
 *                                        sections respected); a pointer into a static buffer, "" when nobody says
 */
#ifndef LM_SRVFORM_H
#define LM_SRVFORM_H

#include <stdbool.h>
#include <stddef.h>

#define SRV_FORM_MAX 10
#define SRV_FORM_VAL 80

enum srv_fk {
    FK_TEXT,                            /* letters, digits and  . , : / _ @ % - and blanks */
    FK_NUM,                             /* digits */
    FK_SIZE,                            /* 128M, 2G, 512K, -1 */
    FK_BOOL,                            /* words = "On|Off" */
    FK_CHOICE,                          /* words = "a|b|c" */
};

struct srv_field {
    const char *key, *label;
    enum srv_fk kind;
    const char *words;                  /* FK_BOOL, FK_CHOICE */
    const char *section;                /* NULL: the file has no sections */
    const char *what;                   /* a few words about it, shown beside the field */
};

struct srv_form {
    const char *title;
    const char *path;                   /* the drop-in; %V is the version (PHP) */
    const char *base;                   /* the system's own files (blank separated; %V too), for "now: ..." */
    const char *sep;                    /* between key and value: "=", " = " or " " (Apache) */
    const char *head;                   /* the comment that heads the file (without the comment sign) */
    char comment;                       /* '#' or ';' */
    const struct srv_field *f;
    int nf;
};

bool srv_form_value_ok(const struct srv_field *f, const char *v);
char *srv_form_render(const struct srv_form *form, const char vals[][SRV_FORM_VAL], size_t *len);
bool srv_form_parse(const struct srv_form *form, const char *text, size_t n, char vals[][SRV_FORM_VAL]);
const char *srv_form_base(const char *files, const char *section, const char *key, bool blank);

#endif
