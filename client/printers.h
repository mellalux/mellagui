/*
 * printers: the printers of CUPS, seen through its command line programs (lpstat, lpadmin, lpinfo, lp, cancel,
 * cupsenable, cupsdisable, lpoptions). No libcups. The parsers are pure (and tested by mellagui-settings --selftest);
 * pr_run starts a program WITHOUT a shell (argv), with LC_ALL=C, and waits for it at most `secs` seconds.
 */
#ifndef MELLAGUI_PRINTERS_H
#define MELLAGUI_PRINTERS_H

#include <stdbool.h>
#include <stddef.h>

#define PR_MAX 16
#define PR_NAME_MAX 64

struct pr_printer {
    char name[PR_NAME_MAX];
    char state[48];             /* "idle", "printing", "paused" */
    char uri[200];              /* the device (from lpstat -v), "" when unknown */
    char msg[120];              /* the line CUPS keeps under the printer ("Connected to printer.", "Unable to cancel print job.") */
    char alerts[64];            /* "Alerts:" of lpstat -l: other-error, media-empty-warning ... ("none" is left out) */
    bool enabled;
    bool is_default;
    int jobs;                   /* jobs waiting (from lpstat -o) */
};

struct pr_found {               /* a device that lpinfo -v found and that can be added without a driver file */
    char uri[200];
    char label[96];
};

/* a printer's name as CUPS accepts it: letters, digits, - and _, 1..63 characters */
bool pr_name_ok(const char *name);
/* the name made from a device's label ("HP LaserJet 400" -> "HP_LaserJet_400") */
void pr_name_from(const char *label, char *out, size_t n);

/* lpstat -p, -v, -d, -o texts -> printers (p = -p output, v = -v output, d = -d output, o = -o output; any may be NULL) */
int pr_parse(const char *p, const char *v, const char *d, const char *o, struct pr_printer *out, int max);
struct pr_job {
    char id[PR_NAME_MAX + 12];  /* "Lab-7", what cancel takes */
    char user[32];
    char size[16];              /* "1024" bytes as lpstat says */
    char when[48];
};
/* lpstat -o text -> the jobs of printer `only` (NULL = all), at most max */
int pr_parse_jobs(const char *o, const char *only, struct pr_job *out, int max);

struct pr_driver {
    char model[160];            /* what lpadmin -m takes ("drv:///sample.drv/generic.ppd") */
    char text[120];             /* "Generic PostScript Printer" */
};
/* lpinfo -m text -> the drivers whose line holds every word of filter (case does not matter); `total` = how many matched, at most max are kept */
int pr_parse_drivers(const char *text, const char *filter, struct pr_driver *out, int max, int *total);

/* what a person typed for a printer's address -> a device URI: "192.168.50.212" or "printer.local" = ipp://HOST/ipp/print; ipp://, ipps://,
 * socket:// and lpd:// ones are kept. false when it is empty, has odd characters or another scheme. */
bool pr_addr_uri(const char *text, char *out, size_t n);

/* lpstat -l -p text -> the Alerts line of every printer in `p` */
void pr_parse_alerts(const char *l, struct pr_printer *p, int n);
/* alert words in plain English ("other-error" -> "the printer reports an error"), several joined with ", " */
void pr_alerts_text(const char *alerts, char *out, size_t n);

/* lpinfo -v text -> the network devices (dnssd:// and ipp(s):// ones; "direct usb://" too), at most max */
int pr_parse_found(const char *text, struct pr_found *out, int max);

/* run argv (no shell); the output (stdout and stderr) into out; returns the exit status, -1 not started / timed out */
int pr_run(const char *const *argv, char *out, size_t n, int secs);
/* is there a CUPS to ask (lpstat on the PATH)? */
bool pr_available(void);

#endif
