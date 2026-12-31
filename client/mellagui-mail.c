/*
 * mellagui-mail - a mail client for IMAP: the folders of an account, the messages of a folder, a message to read, its attachments to save, and the
 * everyday things done to a message (read / unread, a star, a move to the trash, delete). The talking is client/imap.c, the reading of a message
 * client/mailmsg.c; this file is the window. (Writing and sending mail is not here yet.)
 *
 *   mellagui-mail [--size WxH]
 *   mellagui-mail --selftest            the checks of mailmsg.c and imap.c
 *
 * The account is in $XDG_CONFIG_HOME/mellagui/mail.conf (KEY=VALUE: host, port, security = ssl | starttls | plain, user, pass-cmd). The password is never
 * written there: it is asked at every start, or - with `pass-cmd=` - got from a command whose first output line it is (`pass show mail/me`, `secret-tool
 * lookup ...`), the way mutt and isync do it. Keys: Up / Down the message, Ctrl+Up / Down the folder, PageUp / PageDown / Space the text, Delete, U read /
 * unread, S star, F5 look for new mail, F1 help, Ctrl+Q.
 * $MELLAGUI_MAIL_DUMP=FILE writes the state after every paint (tests).
 */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "font.h"
#include "imap.h"
#include "mailauto.h"
#include "mailoauth.h"
#include "smtp.h"
#include "wlarea.h"
#include "htmlview.h"
#include "../src/png.h"
#include "printers.h"
#include "mailhtml.h"
#include "mailcache.h"
#include "mailbook.h"
#include "feeds.h"
#include "events.h"
#include "mailwatch.h"
#include "deskcard.h"
#include "mailthread.h"
#include "mailedit.h"
#include "wlpicker.h"
#include "keymap.h"
#include "mailmsg.h"
#include "metrics.h"
#include "protocol.h"
#include "theme.h"
#include "uikit.h"
#include "util.h"
#include "wlc.h"
#include "wlcard.h"
#include "wlclip.h"
#include "wlhelp.h"
#include "wlrail.h"
#include "wlsbar.h"
#include "wltext.h"
#include "wlwin.h"
#include "../src/lang.h"

#define STAT_H 28
#define PAD 8
#define ROW_H 54
#define FROW_H 30
#define HEAD_H 38
#define PAGE_MSGS 100
#define NOOP_MS 30000
#define MAX_ATT 12                      /* the files of one message that is written */
#define ATT_BYTES (20u << 20)           /* ... and their bytes together (most providers take 25 MB of base64) */
#define MAX_RCPT 50
#define SIG_MAX 1000
#define MAX_RULES 40
#define MAX_SHOW (32u << 20)            /* a message bigger than this is not fetched to be shown */

enum { B_REFRESH, B_NEW, B_REPLY, B_FORWARD, B_DELETE, B_READ, B_STAR, B_BOOK, B_SET, B_HELP, B_COUNT };
enum prompt { P_NONE, P_ACCOUNT, P_HELP, P_CONFIRM, P_COMPOSE, P_ADD, P_BOOK, P_FEED, P_SETTINGS, P_MOVE, P_FOLDER, P_GLOBAL, P_RULES, P_OAUTH };
enum phase { PH_NEW, PH_PASSCMD, PH_CONNECTING, PH_ONLINE, PH_FAILED };

struct box { int x, y, w, h; };

#define MAXACC 8
#define UNI_N 5                         /* the folders of "All Accounts": Inbox, Sent, Drafts, Junk, Trash */
#define UNI_INBOX 0
#define UNI_MAX 300

struct conf {
    char acct[80], id[40];              /* the name in the list of accounts; the part of the password file's name (empty: the first account's "mail-password") */
    char host[220], user[200], pass_cmd[300];
    int port;
    enum imap_security sec;
    char smtp_host[220];                /* "smtp=host[:port]"; empty = made from the IMAP server's name */
    char smtp_user[200];                /* "smtp-user="; empty = the IMAP user name (the password is the same one) */
    int smtp_port;
    int tag;                            /* the colour mark of the account in the pane ("color="): 0 none, 1 .. TAG_N */
    int smtp_sec;                       /* -1 = not said: SSL/TLS (STARTTLS for an IMAP server that has no SSL, none for "plain") */
    char name[120], address[200];       /* "name=" (the From: name) and "address=" (empty: the user name, when it is an address) */
    int save_sent;                      /* -1 = not said: yes, except where the server keeps sent mail itself (gmail) */
    char sig[SIG_MAX + 1];              /* "signature=" (\n and \\ escaped): goes under a new message, a reply and a forward */
    bool no_cache;                      /* "cache=no": nothing of the mail is kept on this computer */
    bool oauth;                         /* "auth=oauth2": a Microsoft account, no password: the access token comes from mailoauth.c */
    bool oauth_google;                  /* "oauth-provider=google": the sign-in is Google's (a loopback page, the app's ID and secret) */
    char oauth_secret[100];             /* "oauth-secret=": the client secret of that app (a desktop app's is no secret) */
    char oauth_client[96], oauth_tenant[48];   /* "oauth-client=" (the Application ID of the app the person registered), "oauth-tenant=" (empty: common) */
};

struct wline { int off, len; };

struct catt { char name[200], type[64]; uint8_t *data; size_t len; };
struct cinl { char cid[200], type[64]; uint8_t *data; size_t len; };       /* a picture of the quoted letter */
#define Q_MARK "<!--mg-quote-->"                /* around the quoted letter in what is sent, so that a draft comes apart again */
#define Q_END "<!--/mg-quote-->"

enum { T_BOLD, T_ITALIC, T_UNDER, T_TITLE, T_LIST, T_NUMBER, T_QUOTE, T_LINK, T_PICTURE, T_UNDO, T_REDO, T_SIZE, T_SMALLER, T_LARGER, T_COLOR, T_ALIGN, T_FONT, T_TABLE, T_ROWADD, T_ROWDEL, T_COLADD, T_COLDEL, T_SHADE, T_SOURCE, T_REMIND, T_TEMPLATE, T_PLAIN, T_COUNT };

struct app {
    struct wlwin win;
    struct wlclip clip;
    struct imap im;
    struct imap bim;                    /* the other connection: it fetches what "All Accounts" lacks from the accounts that are not in use (bg_*) */
    bool bon, bnext;                    /* it is there; it is done with this account and goes on (bg_poll) */
    int bac, brole, bstep;              /* the account it asks, the kind of folder (UNI_*), how far it is */
    unsigned bdone[MAXACC];             /* per account: the kinds (bits) it has asked in this session */
    char bkey[500], bpath[300];
    uint32_t bval;
    struct conf cf;                     /* the account in use (a copy of accts[cur]; conf_save() copies it back) */
    struct conf accts[MAXACC];
    char accts_pass[MAXACC][OAUTH_TOK + 64];       /* the passwords of this session (memory only, wiped at the end): going back to an account does not ask again */
    int nacct, acur;                    /* how many accounts; the one in use */
    int fw, lw;                         /* the widths of the folders and the messages (0 = by the window's size): dragged by the gaps between the three parts */
    char last[80];                      /* the account used last (opened at the start) */
    bool acc_shut, f_new, f_rm_ask;     /* the folders of the account in use are folded away; the card makes a new account; "Remove" was asked once */
    int acc_hover;                      /* the account's header under the pointer (none under it), -1 */
    char f_name[80];
    char conf_path[PATH_MAX];
    enum phase phase;
    enum prompt prompt;
    char fail[300];
    unsigned gen;                       /* grows with every choice of a folder: an answer of an earlier one is thrown away */
    int64_t last_noop, last_counts;
    int64_t retry_at;                   /* a connection that is not there is tried again then (0: not set) */
    int retry_n;                        /* ... how many times it has been */
    bool did_ready;
    bool early;                         /* the kept folders and letters are shown while the login is still going */
    bool counts_due;                    /* the folders' unread counts are asked for once nothing else waits */
    struct oauth oa;                    /* a Microsoft sign-in or refresh that is going on */
    bool oa_remember, oa_url_hover;
    bool oa_silent;                     /* the running refresh is a renewal of a token that is in use: nothing is shown, nothing reconnects */
    char oa_rt[4096];                   /* the refresh token of this session (OAUTH_TOK), to renew the access token before it runs out */
    time_t oa_when;                     /* when the access token in use was got */
    int oa_bhover, oa_bdown;
    char oa_err[300];
    bool f_google;                      /* the card's fourth choice: Gmail through Google's own sign-in (the second field holds "client-id secret") */
    bool f_outlook;                     /* the simple card's third choice: Outlook / Microsoft (the second field holds the Application ID) */
    int edit_pending;                   /* the account to edit, chosen in a menu: its card opens once the menu is gone (-1: none) */
    int edit_tab;                       /* ... and the page it opens at */
    uint64_t f_snap;                    /* the incoming settings as the account card was opened: they are saved only with Save */
    uint64_t f_soft, f_clicked;         /* what saves by itself as it was saved last, and its buttons as they were at the last look */
    int f_blur;                         /* the page and the field the caret was in at the last look */
    int f_leave;                        /* unsaved incoming settings were asked about once: 1 + the account chosen instead, -1 closing (0: not asked) */
    int c_acct;                         /* the account a message being written goes out through */
    char start_with[80];                /* "start-with=": the account that is opened at the start (empty: the one used last) */
    char send_from[80];                 /* "send-from=": the name of the account new messages go out through (empty: the one in use) */
    int uni;                            /* "All accounts": the role of the folder shown (UNI_*), -1 = a folder of the account in use */
    bool uni_open;                      /* its folders are unfolded in the pane */
    int *ms_acct;                       /* in "All accounts": the account of every row of ms */
    int want_role;                      /* the folder a want goes to (-1: the INBOX) */
    bool offline;                       /* no connection, and what is kept on this computer is read */
    /* the password command */
    pid_t pc_pid;
    int pc_fd;
    char pc_buf[400];
    size_t pc_len;
    /* the folders and the messages */
    struct imap_folder *fo;
    int nfo, fsel, ftop;
    char fshut[32][256];                /* the folders that are folded away (their path on the server): what is inside them is not listed; this account only; kept in mail-folder-fold */
    int nfshut;
    char gshut[16][160];                /* the groups of feeds that are folded away (the whole name: "Outer/Inner") */
    int ngshut;
    int ntop, nsb_grab;                 /* the News box under the folders: its feeds scrolled */
    struct imap_msg *ms;
    int nms, msel, mtop;                /* (mtop is a row of the list) */
    bool threads;                       /* conversations ("threads=yes" in mail.conf) */
    bool plain_text;                    /* letters are written as plain text ("plain-text=yes"): the "Plain text" button, as it was left */
    struct mt_row *rows;                /* what the list shows (rows_build) and the conversation of each message */
    int *th, nrows, rows_cap;
    uint32_t topen[64];                 /* uids of opened conversations */
    int ntopen;
    struct box tbtn;                    /* the list header's button for them */
    struct box ubtn;                    /* ... and the one for "unread only" */
    bool unread_only;                   /* only the letters not read yet are listed (the open one stays) */
    struct box ivbtn[3];                /* Accept / Maybe / Decline under an invitation */
    uint32_t iv_uid;                    /* the letter that was answered in this run, and how */
    int iv_said;
    bool sel_down, sel_on, sel_page;    /* marking text in the letter: the button is held, something is marked, on the HTML page (else the plain text) */
    int sel_a, sel_b;                   /* from where to where: the page's words, or bytes of the plain text */
    double sel_x, sel_y;                /* where the button went down */
    struct box tbox;                    /* where the plain text is painted */
    bool find_open;                     /* Ctrl+G: looking for words in the letter */
    char find_text[128];
    int find_n, find_i;                 /* how many places; the one shown */
    int find_y;                         /* where it is in the letter: the field gets out of its way */
    struct box fbar;
    bool m_body;                        /* the right-click menu is the letter's */
    bool m_row;                         /* ... or a row of the list's: the letter `m_uid` */
    uint32_t m_uid;
    /* a folder is made, renamed or deleted (the right button on the folder pane) */
    int tpl_n;
    char pr_name[12][PR_NAME_MAX];      /* the printers of the menu that opens when there are several ("Print...") */
    int pr_n;
    int m_dir;                          /* the pane's menu is open: 1 a folder's, 2 the account's */
    char m_path[300], m_names[300];     /* ... that folder: its path (the server's words) and whole name; empty: none */
    int fn_mode;                        /* the card: FN_NEW, FN_RENAME, FN_DELETE */
    char fn_text[160], fn_path[300], fn_parent[300], fn_err[80];
    int fn_hover, fn_down;
    char fn_keep[300];                  /* the folder that stays shown when the list is read again */
    bool partial;                       /* a big letter: only its first part is here (the attachments come when one is asked for) */
    uint32_t partial_size;              /* ... and how big the whole is */
    int pend_att;                       /* the attachment to save when the whole letter is here (-1 none) */
    /* rules: what is done with the letters that come */
    struct rule { char acct[80]; int field, act; char text[100], folder[200]; int field2; char text2[100], where[200]; } rules[40];     /* field2 -1: no second condition; where "": the INBOX */
    int nrules;
    bool in_rules;
    int rl_field, rl_field2, rl_where, rl_focus, rl_act, rl_fo, rl_top, rl_hover, rl_bhover, rl_bdown, rl_grab;
    bool rl_held;
    char rl_text[100], rl_text2[100], rl_err[80];
    /* a search in every folder (Ctrl+Enter in the search line): the hits, folder by folder, on a card */
    struct gres { int fo; uint32_t uid; unsigned flags; time_t date; char from[100], subject[140]; } *gr;
    int ngr, grcap, g_next, g_cur, g_top, g_hover, g_found, g_bhover, g_bdown;
    bool g_run, g_held;
    unsigned g_gen;
    int g_grab;
    char g_q[200];                      /* what is searched for */
    uint32_t pend_uid;                  /* a hit that was clicked: opened when its folder is shown */
    char *raw;                          /* the open letter as the server sent it (for "Save as file") */
    size_t nraw;
    /* several letters chosen (Ctrl / Shift + click): what is done to one is done to all of them */
    uint32_t mark[256], anchor_uid;
    int nmark;
    /* a letter taken to another folder: dragged from the list, or chosen on the "Move to" card */
    uint32_t dg_uid, mv_uid;
    bool dg_on;                         /* the pointer has gone far enough from where it was pressed */
    bool dg_keep;                       /* pressed on one of the chosen ones: they stay chosen for a drag, a mere click leaves only this one */
    int dg_x, dg_y;
    int adr, fdr;                       /* an account header / a folder that the button went down on (-1: none): it is moved when the pointer has gone far */
    bool rdr_on;
    int rdr_x, rdr_y;
    int mv_top, mv_sel, mv_hover, mv_bhover, mv_bdown, mv_grab;
    bool mv_held;
    int want_acct;                      /* the letter a notification's click asked for: its account and uid (0: none) */
    uint32_t want_uid;
    bool want_looked;                   /* the server was asked for new mail on its account */
    int64_t want_ms;
    char want_path[PATH_MAX];           /* where a second start leaves its wish for this window */
    struct box tpbtn;                   /* "Always" / "Stop" beside "Load pictures": this sender's pictures */
    long exists;                        /* the number of messages the server says the folder has */
    long lo_seq;                        /* the lowest message number (of the folder) that is in `ms` */
    bool loading;                       /* a fetch of headers is under way */
    uint32_t validity;                  /* the folder's UIDVALIDITY (0 = not known yet) */
    bool stale;                         /* the list is the kept one: the server has not answered yet */
    bool s_open, s_focus, found;        /* the search field is shown, typed into; the list holds what was found */
    char s_text[200], s_for[200];       /* what is typed; what the list is the answer to */
    struct box findbtn, findbox;
    /* the news feeds, under the folders */
    struct feeds feeds;
    int feed;                           /* the one that is shown (-1: a mail folder) */
    int64_t last_feeds;
    char feed_url[1000], feed_err[120];
    bool feed_rm;                       /* the card asks whether the shown one goes */
    int m_acct;                         /* the account whose menu (colour) is open */
    int m_feed;                         /* the right-button menu of the News box: the feed (-1 none) */
    int fn_feed;                        /* the folder card of a feed: which */
    int feed_hover, feed_down;
    /* the address book */
    struct mailbook book;
    int ac_n, ac_sel, ac_idx[6];        /* what is offered under To / Cc */
    bool ac_off;                        /* ... closed with Escape until something is typed */
    struct mb_entry b_e;                /* the fields of the contacts card */
    struct wlarea b_note;               /* its note, of several lines */
    int b_ngrab;
    char *m_buf;                        /* the field whose right-click menu is open; NULL: an area (m_area) */
    size_t m_max;
    struct wlarea *m_area;
    char b_msg[160];
    int b_top, b_sel, b_focus, b_hover, b_down, b_grab;
    bool b_pick;                        /* the card shows the folders, to import a .vcf */
    char b_path[PATH_MAX];
    /* the settings card: the senders whose pictures are always loaded, read when it opens */
    char st_who[64][200];
    int st_nwho, st_top, st_grab, st_hover, st_bhover, st_bdown;
    bool st_held;
    /* the message being read */
    struct mm_msg cur;
    bool have_cur, loading_body;
    uint32_t cur_uid;
    char cur_note[160];                 /* "Loading...", "Too big", an error */
    struct wline *wl;
    int nwl, wl_w, wl_cap;
    int btop;                           /* the text's scroll, pixels */
    struct box attbox[24];
    int attpart[24];                    /* the part each chip is */
    int natt;
    struct bspart {                     /* a file of a big letter, from its BODYSTRUCTURE: it is fetched alone, by its section */
        char name[200], section[32], enc[24];
        uint32_t size;
    } bs[16];
    int nbs;
    struct mailhtml mh;                 /* the letter's page, when it has HTML */
    bool as_text;                       /* "Text" was chosen for this letter */
    struct box hbody, hbtn, pbtn, cbtn;
    struct box xbtn;                    /* "Empty", over the list of the trash */
    bool ask_empty;                     /* the confirm card asks about that */
    bool no_notify;                     /* "notify=no" in mail.conf */
    bool dark_pages;                    /* "dark-pages=yes": HTML letters are shown with their lightness turned round */
    const struct hv_image *m_pic;       /* the picture the body menu was opened on ("Save picture") */
    int mark_read;                      /* "mark-read=": an opened letter is read at once (0), after so many seconds, or only by hand (-1, "never") */
    uint32_t read_uid;                  /* the letter whose seconds are running (0: none) */
    int64_t read_at;
    bool card_on;                       /* the mail's card is on the desktop */
    int64_t auto_at;            /* when the message being written was last kept (compose-autosave) */
    bool auto_tried;            /* the start-up look for a message that was not sent has been done */
    int64_t card_checked;       /* where the page is; "Text" / "HTML", "Load pictures" */
    char link_hover[600];
    /* the pointer and the bars */
    double px, py;
    bool has_pointer;
    int hover, rail_hover;
    struct wlrail_anim ran;
    int fsb_grab, lsb_grab, bsb_grab;
    /* the cards */
    char f_host[220], f_user[200], f_pass[OAUTH_TOK + 64];
    int f_sec, f_focus, f_hover, f_down;
    struct box klink;                   /* the address of the app passwords page on the "Add account" card (w 0: not shown) */
    int f_tab;                          /* the card's page: 0 incoming, 1 outgoing */
    char f_shost[220], f_suser[200], f_fname[120], f_addr[200], f_err[160];
    char f_port[8], f_sport[8];         /* the ports of the two pages: their own fields, made from the security chosen until one is typed */
    char f_auto[6][220];                /* what the card last put into each automatic field (AF_*) */
    unsigned f_own;                     /* bit i: the field AF_i holds the user's own value; else it follows what it is made from */
    struct mailauto au;                 /* the servers being looked for (the card's server field was empty) */
    bool f_gmail;                       /* the simple card's choice: Gmail, or any other */
    int f_tag;                          /* the card's colour mark (0 none, 1 .. TAG_N) */
    int f_ssec, f_sent;                 /* outgoing security, "keep a copy in Sent": -1 = not chosen (the usual one is shown) */
    bool f_remember;                    /* the card's "Remember the password" */
    char pend_pass[256];                /* a password to keep once the login has worked */
    bool pend_save, pass_file;          /* ... and whether the password file exists */
    struct wlhelp help;
    int help_hover, help_down;
    int ask_hover, ask_down;
    char msg[240];
    int64_t msg_ms;
    /* writing */
    char c_to[2000], c_cc[2000], c_bcc[2000], c_subj[300], c_irt[300], c_refs[1000], c_err[400], c_title[40];
    struct catt c_att[MAX_ATT];
    int c_natt;
    char *c_orig, *c_orig_text;         /* the letter that is answered or sent on, with its looks (HTML) and as plain words; NULL = none */
    struct cinl c_inl[ME_MAX_IMG];
    int c_ninl;
    uint32_t c_draft;                   /* the draft being edited (its UID in Drafts): it goes away when this is sent or saved again */
    bool saving;                        /* the draft is on its way to the server */
    bool c_pick;                        /* the card shows the folder list to choose files */
    struct wlpicker pk;
    char pick_path[PATH_MAX];
    struct box editbox;                 /* "Edit draft" in the reading part */
    struct box abtn[5];                 /* the row of buttons over the letter: Reply, Reply all, Forward, Delete, Move */
    bool c_src;                         /* the message is shown as its HTML code, to be edited as it is */
    bool c_plain, c_plain_ask;          /* this message is plain text; "Plain text" was pressed once over formatting and asked first */
    struct wlarea c_srca;               /* ... that code */
    struct { char cid[64]; uint8_t *data; size_t len; } c_srcimg[ME_MAX_IMG];      /* the pictures the code shows ("cid:"), kept while it is edited */
    int c_nsrcimg;
    struct wlarea f_sig;                /* the account card's third page */
    struct mailedit ed;                 /* the words being written, with their looks */
    bool c_link;                        /* the link address is being typed */
    char c_url[900];
    bool c_pic;                         /* the folder list is choosing a picture */
    bool e_drag;                        /* a selection is being dragged */
    uint32_t e_click_ms;                /* the last press in the words, for double clicks */
    int e_clicks;
    double e_cx, e_cy;
    int c_tool, c_tdown;                /* the looks button under the pointer, the one that is held; -1 = none */
    bool c_colors;                      /* the row of colours is open */
    int c_focus, c_hover, c_down, c_grab;      /* c_focus: 0 To, 1 Cc, 2 Subject, 3 the text, 4 Bcc */
    int c_remind;                       /* 0 off, 1..3: tell if no answer comes in REMIND_DAYS[c_remind] days */
    bool c_bcc_on, c_draft_hdr;         /* the Bcc row is shown; the message that is made is a draft (it keeps the Bcc line) */
    int split_grab, split_hover, split_x0, split_w0;     /* the gap being dragged (0 folders | list, 1 list | reading), -1 none */
    bool c_dirty, c_esc, sending;
    struct smtp sm;
    char *out_msg;
    size_t out_len;
};

static const char *g_dump;

static int64_t now_ms(void) { return wlrail_now(); }

static void say(struct app *a, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(a->msg, sizeof(a->msg), fmt, ap);
    va_end(ap);
    a->msg_ms = now_ms();
    a->win.redraw = true;
}

static bool in_box(struct box b, double x, double y) { return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h; }

/* ================================================================ the account ================================================================ */

static void conf_path(struct app *a)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    if (x && *x)
        snprintf(a->conf_path, sizeof(a->conf_path), "%s/mellagui/mail.conf", x);
    else
        snprintf(a->conf_path, sizeof(a->conf_path), "%s/.config/mellagui/mail.conf", h ? h : "");
}

#define TAG_N 8
#define TAG_COL EV_TAG_RGB                                      /* (events.h: the events that come from an account wear its mark) */
#define TAG_MENU N_("No colour\nRed\nOrange\nYellow\nGreen\nTeal\nBlue\nPurple\nPink")

static void conf_defaults(struct conf *c)
{
    memset(c, 0, sizeof(*c));
    c->sec = IMAP_SSL;
    c->smtp_sec = c->save_sent = -1;
}

/* The file: global keys (folders-width, list-width, last) and one section "[name]" for every account; keys before the first section belong to an account of the
 * older, one-account file (no id: its password file is plain "mail-password"). */
static void conf_read(struct app *a)
{
    a->nacct = 0;
    a->acur = 0;
    a->no_notify = false;
    a->threads = false;
    a->plain_text = false;
    a->mark_read = 0;
    conf_defaults(&a->cf);
    FILE *f = fopen(a->conf_path, "r");
    if (!f)
        return;
    char l[2600];
    struct conf *c = NULL;
    while (fgets(l, sizeof(l), f)) {
        l[strcspn(l, "\r\n")] = 0;
        if (l[0] == '[' && l[strlen(l) - 1] == ']') {
            c = NULL;
            if (a->nacct < MAXACC) {
                c = &a->accts[a->nacct++];
                conf_defaults(c);
                l[strlen(l) - 1] = 0;
                snprintf(c->acct, sizeof(c->acct), "%.79s", l + 1);
            }
            continue;
        }
        char *eq = strchr(l, '=');
        if (!eq || l[0] == '#')
            continue;
        *eq++ = 0;
        if (!strcmp(l, "folders-width")) {
            a->fw = atoi(eq);
            continue;
        }
        if (!strcmp(l, "list-width")) {
            a->lw = atoi(eq);
            continue;
        }
        if (!strcmp(l, "dark-pages")) {
            a->dark_pages = !strcmp(eq, "yes");
            continue;
        }
        if (!strcmp(l, "threads")) {
            a->threads = !strcmp(eq, "yes");
            continue;
        }
        if (!strcmp(l, "plain-text")) {
            a->plain_text = !strcmp(eq, "yes");
            continue;
        }
        if (!strcmp(l, "mark-read")) {
            a->mark_read = !strcmp(eq, "never") ? -1 : LM_CLAMP(atoi(eq), 0, 600);
            continue;
        }
        if (!strcmp(l, "notify")) {
            a->no_notify = !strcmp(eq, "no");
            continue;
        }
        if (!strcmp(l, "send-from")) {
            snprintf(a->send_from, sizeof(a->send_from), "%.79s", eq);
            continue;
        }
        if (!strcmp(l, "start-with")) {
            snprintf(a->start_with, sizeof(a->start_with), "%.79s", eq);
            continue;
        }
        if (!strcmp(l, "last")) {
            snprintf(a->last, sizeof(a->last), "%s", eq);
            continue;
        }
        if (!c && a->nacct == 0) {                              /* the older file */
            c = &a->accts[a->nacct++];
            conf_defaults(c);
        }
        if (!c)
            continue;
        if (!strcmp(l, "host"))
            snprintf(c->host, sizeof(c->host), "%s", eq);
        else if (!strcmp(l, "id"))
            snprintf(c->id, sizeof(c->id), "%s", eq);
        else if (!strcmp(l, "user"))
            snprintf(c->user, sizeof(c->user), "%s", eq);
        else if (!strcmp(l, "pass-cmd"))
            snprintf(c->pass_cmd, sizeof(c->pass_cmd), "%s", eq);
        else if (!strcmp(l, "port"))
            c->port = atoi(eq);
        else if (!strcmp(l, "smtp"))
            snprintf(c->smtp_host, sizeof(c->smtp_host), "%s", eq);
        else if (!strcmp(l, "smtp-user"))
            snprintf(c->smtp_user, sizeof(c->smtp_user), "%.199s", eq);
        else if (!strcmp(l, "smtp-port"))
            c->smtp_port = atoi(eq);
        else if (!strcmp(l, "smtp-security"))
            c->smtp_sec = !strcmp(eq, "starttls") ? IMAP_STARTTLS : !strcmp(eq, "plain") ? IMAP_PLAIN : IMAP_SSL;
        else if (!strcmp(l, "name"))
            snprintf(c->name, sizeof(c->name), "%s", eq);
        else if (!strcmp(l, "address"))
            snprintf(c->address, sizeof(c->address), "%s", eq);
        else if (!strcmp(l, "signature")) {
            size_t o = 0;
            for (const char *p = eq; *p && o < SIG_MAX; p++) {
                if (*p == '\\' && p[1])
                    c->sig[o++] = *++p == 'n' ? '\n' : *p;
                else
                    c->sig[o++] = *p;
            }
            c->sig[o] = 0;
        }
        else if (!strcmp(l, "auth"))
            c->oauth = !strcmp(eq, "oauth2");
        else if (!strcmp(l, "oauth-client"))
            snprintf(c->oauth_client, sizeof(c->oauth_client), "%.95s", eq);
        else if (!strcmp(l, "oauth-provider"))
            c->oauth_google = !strcmp(eq, "google");
        else if (!strcmp(l, "oauth-secret"))
            snprintf(c->oauth_secret, sizeof(c->oauth_secret), "%.99s", eq);
        else if (!strcmp(l, "oauth-tenant"))
            snprintf(c->oauth_tenant, sizeof(c->oauth_tenant), "%.47s", eq);
        else if (!strcmp(l, "cache"))
            c->no_cache = !strcmp(eq, "no");
        else if (!strcmp(l, "color"))
            c->tag = LM_CLAMP(atoi(eq), 0, TAG_N);
        else if (!strcmp(l, "save-sent"))
            c->save_sent = atoi(eq) ? 1 : 0;
        else if (!strcmp(l, "security"))
            c->sec = !strcmp(eq, "starttls") ? IMAP_STARTTLS : !strcmp(eq, "plain") ? IMAP_PLAIN : IMAP_SSL;
    }
    fclose(f);
    for (int i = 0; i < a->nacct; i++) {                        /* every account has a name that is its own */
        struct conf *k = &a->accts[i];
        if (!k->acct[0])
            snprintf(k->acct, sizeof(k->acct), "%s", k->user[0] ? k->user : k->host[0] ? k->host : tr("Mail"));
        for (int j = 0; j < i; j++)
            if (!strcmp(a->accts[j].acct, k->acct)) {
                size_t n = strlen(k->acct);
                snprintf(k->acct + (n > 70 ? 70 : n), sizeof(k->acct) - (n > 70 ? 70 : n), " %d", i + 1);
                break;
            }
        if (!a->start_with[0] && a->last[0] && !strcmp(a->last, k->acct))
            a->acur = i;
    }
    for (int i = 0; a->start_with[0] && i < a->nacct; i++)           /* the account chosen in the settings, whichever was used last */
        if (!strcmp(a->start_with, a->accts[i].acct))
            a->acur = i;
    if (a->nacct)
        a->cf = a->accts[a->acur];
}
static bool conf_save(struct app *a)
{
    if (a->nacct && a->acur < a->nacct)
        a->accts[a->acur] = a->cf;
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", a->conf_path);
    char *sl = strrchr(dir, '/');
    if (sl) {
        *sl = 0;
        mkdir(dir, 0700);
    }
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%.*s.new", PATH_MAX - 8, a->conf_path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    FILE *f = fd >= 0 ? fdopen(fd, "w") : NULL;
    if (!f) {
        if (fd >= 0)
            close(fd);
        return false;
    }
    static const char *const SEC[] = { "ssl", "starttls", "plain" };
    if (a->fw)
        fprintf(f, "folders-width=%d\n", a->fw);
    if (a->lw)
        fprintf(f, "list-width=%d\n", a->lw);
    if (a->no_notify)
        fputs("notify=no\n", f);
    if (a->threads)
        fputs("threads=yes\n", f);
    if (a->plain_text)
        fputs("plain-text=yes\n", f);
    if (a->dark_pages)
        fputs("dark-pages=yes\n", f);
    if (a->mark_read < 0)
        fputs("mark-read=never\n", f);
    else if (a->mark_read > 0)
        fprintf(f, "mark-read=%d\n", a->mark_read);
    if (a->nacct)
        fprintf(f, "last=%s\n", a->accts[a->acur].acct);
    if (a->send_from[0])
        fprintf(f, "send-from=%s\n", a->send_from);
    if (a->start_with[0])
        fprintf(f, "start-with=%s\n", a->start_with);
    for (int i = 0; i < a->nacct; i++) {
        const struct conf *c = &a->accts[i];
        fprintf(f, "\n[%s]\n", c->acct);
        if (c->id[0])
            fprintf(f, "id=%s\n", c->id);
        fprintf(f, "host=%s\nport=%d\nsecurity=%s\nuser=%s\n", c->host, c->port, SEC[c->sec], c->user);
        if (c->pass_cmd[0])
            fprintf(f, "pass-cmd=%s\n", c->pass_cmd);
        if (c->smtp_host[0])
            fprintf(f, "smtp=%s\n", c->smtp_host);
        if (c->smtp_user[0])
            fprintf(f, "smtp-user=%s\n", c->smtp_user);
        if (c->smtp_port)
            fprintf(f, "smtp-port=%d\n", c->smtp_port);
        if (c->smtp_sec >= 0)
            fprintf(f, "smtp-security=%s\n", SEC[c->smtp_sec]);
        if (c->name[0])
            fprintf(f, "name=%s\n", c->name);
        if (c->address[0])
            fprintf(f, "address=%s\n", c->address);
        if (c->save_sent >= 0)
            fprintf(f, "save-sent=%d\n", c->save_sent);
        if (c->no_cache)
            fputs("cache=no\n", f);
        if (c->tag > 0)
            fprintf(f, "color=%d\n", c->tag);
        if (c->oauth)
            fprintf(f, "auth=oauth2\noauth-client=%s\n", c->oauth_client);
        if (c->oauth && c->oauth_tenant[0])
            fprintf(f, "oauth-tenant=%s\n", c->oauth_tenant);
        if (c->oauth && c->oauth_google)
            fprintf(f, "oauth-provider=google\noauth-secret=%s\n", c->oauth_secret);
        if (c->sig[0]) {
            fputs("signature=", f);
            for (const char *p = c->sig; *p; p++) {
                if (*p == '\n')
                    fputs("\\n", f);
                else if (*p == '\\')
                    fputs("\\\\", f);
                else
                    fputc(*p, f);
            }
            fputc('\n', f);
        }
    }
    bool ok = fclose(f) == 0;
    return ok && rename(tmp, a->conf_path) == 0;
}
/* ---- the password file ----
 * mail-password beside mail.conf, 0600, the first line. Plain text, kept only by its permissions (the way cctv.conf keeps its passwords): `pass-cmd` is the
 * safer way. A file that others can read, or that is not the user's own, is not used. */
static void pass_path_id(const struct app *a, const char *id, char *out, size_t n)
{
    snprintf(out, n, "%s", a->conf_path);
    char *sl = strrchr(out, '/');
    snprintf(sl ? sl + 1 : out, n - (size_t)(sl ? sl + 1 - out : 0), id[0] ? "mail-password.%s" : "mail-password", id);
}

static void pass_path(const struct app *a, char *out, size_t n) { pass_path_id(a, a->cf.id, out, n); }

static bool pass_load_id(struct app *a, const char *id, char *out, size_t n)
{
    char path[PATH_MAX];
    pass_path_id(a, id, path, sizeof(path));
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return false;
    struct stat st;
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == getuid() && !(st.st_mode & 077);
    if (!ok) {
        snprintf(a->fail, sizeof(a->fail), tr("mail-password must be yours and not readable by others (chmod 600 it)"));
        close(fd);
        return false;
    }
    char b[300];
    ssize_t r = read(fd, b, sizeof(b) - 1);
    close(fd);
    if (r <= 0) {
        explicit_bzero(b, sizeof(b));
        return false;
    }
    b[r] = 0;
    b[strcspn(b, "\r\n")] = 0;
    snprintf(out, n, "%.*s", (int)(n - 1), b);
    explicit_bzero(b, sizeof(b));
    return out[0] != 0;
}

static bool pass_load(struct app *a, char *out, size_t n) { return pass_load_id(a, a->cf.id, out, n); }

static bool pass_save(struct app *a, const char *pw)
{
    char path[PATH_MAX], tmp[PATH_MAX];
    pass_path(a, path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%.*s.new", PATH_MAX - 8, path);
    unlink(tmp);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        return false;
    size_t l = strlen(pw);
    bool ok = write(fd, pw, l) == (ssize_t)l && write(fd, "\n", 1) == 1;
    ok = close(fd) == 0 && ok && rename(tmp, path) == 0;
    if (!ok)
        unlink(tmp);
    return ok;
}

static void pass_forget(struct app *a)
{
    char path[PATH_MAX];
    pass_path(a, path, sizeof(path));
    unlink(path);
    a->pass_file = false;
}

/* ================================================================ the list of folders and of messages ================================================================ */

struct ctx {
    struct app *a;
    unsigned gen;
    uint32_t uid;
    int aux;
};

static struct ctx *mkctx(struct app *a, uint32_t uid, int aux)
{
    struct ctx *c = calloc(1, sizeof(*c));
    if (c) {
        c->a = a;
        c->gen = a->gen;
        c->uid = uid;
        c->aux = aux;
    }
    return c;
}

static void folder_roles(struct imap_folder *fo, int n);

static int folder_rank(const struct imap_folder *f)
{
    if (f->attr & IMAP_F_INBOX)
        return 0;
    if (f->attr & IMAP_F_DRAFTS)
        return 1;
    if (f->attr & IMAP_F_SENT)
        return 2;
    if (f->attr & IMAP_F_ARCHIVE)
        return 3;
    if (f->attr & IMAP_F_JUNK)
        return 4;
    if (f->attr & IMAP_F_TRASH)
        return 5;
    return 10;
}

static int folder_cmp_default(const struct imap_folder *p, const struct imap_folder *q)
{
    int d = folder_rank(p) - folder_rank(q);
    return d ? d : strcasecmp(p->name, q->name);
}

/* The order the user gave (dragging folders): paths in the order they go; a folder is put among its brothers by it, those it does not name come after, in the usual order. */
static char (*g_ord)[256];
static int g_nord;

static int ord_pos(const char *path, size_t n)
{
    for (int i = 0; i < g_nord; i++)
        if (strlen(g_ord[i]) == n && !strncmp(g_ord[i], path, n))
            return i;
    return -1;
}

static int folder_cmp(const void *x, const void *y)
{
    const struct imap_folder *p = x, *q = y;
    const unsigned SYS = IMAP_F_INBOX | IMAP_F_SENT | IMAP_F_TRASH | IMAP_F_DRAFTS | IMAP_F_JUNK;
    bool sp = p->attr & SYS, sq = q->attr & SYS;
    if (sp != sq)                                               /* the system folders are first, whatever order the user gave the others */
        return sp ? -1 : 1;
    if (sp)
        return folder_cmp_default(p, q);
    char dl = p->delim ? p->delim : q->delim;
    if (!g_nord || !dl)
        return folder_cmp_default(p, q);
    size_t i = 0;
    for (;;) {                                                  /* the first part of the two paths in which they differ */
        const char *ep = strchr(p->path + i, dl), *eq = strchr(q->path + i, dl);
        size_t lp = ep ? (size_t)(ep - p->path) : strlen(p->path), lq = eq ? (size_t)(eq - q->path) : strlen(q->path);
        if (lp == lq && !strncmp(p->path, q->path, lp)) {
            if (!ep || !eq)
                return (ep != NULL) - (eq != NULL);             /* one is the other's parent: the parent first */
            i = lp + 1;
            continue;
        }
        int a = ord_pos(p->path, lp), b = ord_pos(q->path, lq);
        if (a >= 0 && b >= 0)
            return a - b;
        if (a >= 0 || b >= 0)
            return a >= 0 ? -1 : 1;
        return folder_cmp_default(p, q);
    }
}

struct lay;
static bool folder_has_children(const struct app *a, int i);
static int folder_at(const struct app *a, const struct lay *L, double x, double y);
static int frow_y(const struct app *a, const struct lay *L, int i);
static int folder_by_path(const struct app *a, const char *path);
static bool folder_drop(const struct app *a, const struct lay *L, double x, double y, int *sib, bool *after);
static int account_drop(const struct app *a, const struct lay *L, double x, double y);
static void account_row_click(struct app *a, int k);

static int folder_depth(const struct imap_folder *f)
{
    int d = 0;
    if (f->delim)
        for (const char *s = f->name; *s; s++)
            if (*s == f->delim)
                d++;
    return d;
}

/* Folders inside a folder that is folded away are not in the list. */
static bool folder_shut(const struct app *a, int i)
{
    for (int k = 0; k < a->nfshut; k++)
        if (!strcmp(a->fshut[k], a->fo[i].path))
            return true;
    return false;
}

static bool folder_hidden(const struct app *a, int i)
{
    const struct imap_folder *f = &a->fo[i];
    for (int k = 0; k < a->nfshut && f->delim; k++) {
        size_t n = strlen(a->fshut[k]);
        if (!strncmp(f->path, a->fshut[k], n) && f->path[n] == f->delim)
            return true;
    }
    return false;
}

/* The place of folder i among the folders that are listed; -1 when it is folded away. */
static int folder_row(const struct app *a, int i)
{
    if (i < 0 || i >= a->nfo || folder_hidden(a, i))
        return -1;
    int r = 0;
    for (int k = 0; k < i; k++)
        r += !folder_hidden(a, k);
    return r;
}

static int folder_rows(const struct app *a)
{
    int r = 0;
    for (int k = 0; k < a->nfo; k++)
        r += !folder_hidden(a, k);
    return r;
}

static const char *folder_leaf(const struct imap_folder *f)
{
    const char *s = f->delim ? strrchr(f->name, f->delim) : NULL;
    return s ? s + 1 : f->name;
}

static void cache_key(const struct conf *c, char *out, size_t n) { snprintf(out, n, "%s@%s:%d", c->user, c->host, c->port); }

/* The folder that is shown, while it may be kept: NULL = keep nothing. */
static const char *cache_folder(const struct app *a, char *key, size_t n)
{
    if (a->cf.no_cache || a->fsel < 0 || a->fsel >= a->nfo)
        return NULL;
    cache_key(&a->cf, key, n);
    return a->fo[a->fsel].path;
}

/* The list as it is, for the next time the folder is opened (not what a search found, not the kept list itself). */
static void cache_save(const struct app *a)
{
    char key[500];
    const char *fo = cache_folder(a, key, sizeof(key));
    if (fo && !a->found && !a->stale)
        mc_list_put(key, fo, a->validity, a->ms, a->nms);
}

/* The folders of the account as the server told them last: so that the kept mail can be read with no connection at all. */
static void folders_keep(const struct app *a)
{
    if (a->cf.no_cache || !a->nfo)
        return;
    char key[500];
    cache_key(&a->cf, key, sizeof(key));
    size_t cap = (size_t)a->nfo * 620 + 16, at = 0;
    char *buf = malloc(cap);
    if (!buf)
        return;
    for (int i = 0; i < a->nfo; i++)
        at += (size_t)snprintf(buf + at, cap - at, "%s\t%s\t%d\t%u\n", a->fo[i].path, a->fo[i].name, a->fo[i].delim, a->fo[i].attr);
    mc_body_put(key, ".folders", 1, 1, buf, at);
    free(buf);
}

/* The folders kept for the account whose cache key it is: how many, in *out (malloc'd). */
static int folders_load(const char *key, struct imap_folder **out)
{
    size_t len = 0;
    char *txt = mc_body_get(key, ".folders", 1, 1, &len);
    *out = NULL;
    if (!txt)
        return 0;
    int n = 0;
    for (size_t i = 0; i < len; i++)
        n += txt[i] == '\n';
    struct imap_folder *fo = calloc((size_t)n + 1, sizeof(*fo));
    int k = 0;
    char *save = NULL;
    for (char *l = strtok_r(txt, "\n", &save); fo && l && k < n; l = strtok_r(NULL, "\n", &save)) {
        char *f[4] = { l, NULL, NULL, NULL };
        int c = 1;
        for (char *t = l; c < 4 && (t = strchr(t, '\t')); ) {
            *t++ = 0;
            f[c++] = t;
        }
        if (c < 4)
            continue;
        snprintf(fo[k].path, sizeof(fo[k].path), "%s", f[0]);
        snprintf(fo[k].name, sizeof(fo[k].name), "%s", f[1]);
        fo[k].delim = (char)atoi(f[2]);
        fo[k].attr = (unsigned)strtoul(f[3], NULL, 10);
        fo[k].messages = fo[k].unseen = -1;
        k++;
    }
    free(txt);
    if (!k) {
        free(fo);
        return 0;
    }
    folder_roles(fo, k);
    *out = fo;
    return k;
}

static void fold_load(struct app *a);
static void folder_order_load(const struct app *a);

static bool folders_kept(struct app *a)
{
    if (a->cf.no_cache)
        return false;
    char key[500];
    cache_key(&a->cf, key, sizeof(key));
    struct imap_folder *fo;
    int k = folders_load(key, &fo);
    if (!k)
        return false;
    if (k > 1) {                                                /* (kept as the server listed them, when another account's look wrote them) */
        folder_order_load(a);
        qsort(fo, (size_t)k, sizeof(*fo), folder_cmp);
    }
    free(a->fo);
    a->fo = fo;
    a->nfo = k;
    fold_load(a);
    return true;
}

static void clear_messages(struct app *a)
{
    for (int i = 0; i < a->nms; i++)
        imap_msg_free(&a->ms[i]);
    free(a->ms);
    free(a->ms_acct);
    a->ms_acct = NULL;
    a->ms = NULL;
    a->nms = 0;
    a->msel = -1;
    a->mtop = 0;
    a->nmark = 0;
    a->anchor_uid = 0;
}

static void clear_current(struct app *a)
{
    a->nbs = 0;
    mh_close(&a->mh);
    a->partial = false;
    a->pend_att = -1;
    free(a->raw);
    a->raw = NULL;
    a->nraw = 0;
    a->read_uid = 0;
    a->link_hover[0] = 0;
    a->sel_down = a->sel_on = a->find_open = false;
    if (a->have_cur)
        mm_free(&a->cur);
    a->have_cur = false;
    a->loading_body = false;
    a->cur_uid = 0;
    a->cur_note[0] = 0;
    a->nwl = 0;
    a->wl_w = 0;
    a->btop = 0;
    a->natt = 0;
}

static int cmp_uid_desc(const void *x, const void *y)
{
    const struct imap_msg *p = x, *q = y;
    return p->uid < q->uid ? 1 : p->uid > q->uid ? -1 : 0;
}

static int find_uid(const struct app *a, uint32_t uid)
{
    for (int i = 0; i < a->nms; i++)
        if (a->ms[i].uid == uid)
            return i;
    return -1;
}

/* The messages of a FETCH answer join the list (newest first). */
static void add_messages(struct app *a, const struct imap_reply *r)
{
    uint32_t keep = a->msel >= 0 && a->msel < a->nms ? a->ms[a->msel].uid : 0;
    for (int i = 0; i < r->n; i++) {
        struct imap_msg m;
        if (!imap_msg_from(r->line[i], &m))
            continue;
        int at = find_uid(a, m.uid);
        if (at >= 0) {                                          /* already there: its flags may be news */
            a->ms[at].flags = m.flags;
            imap_msg_free(&m);
            continue;
        }
        struct imap_msg *nm = realloc(a->ms, sizeof(*nm) * (size_t)(a->nms + 1));
        if (!nm) {
            imap_msg_free(&m);
            continue;
        }
        a->ms = nm;
        a->ms[a->nms++] = m;
    }
    if (a->nms > 1)
        qsort(a->ms, (size_t)a->nms, sizeof(*a->ms), cmp_uid_desc);
    if (keep) {
        a->msel = find_uid(a, keep);
    }
}

static void on_headers(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud);
static void rules_run(struct app *a, bool all);
static void open_message(struct app *a, int i);
static void search_run(struct app *a);

static void set_flag(struct app *a, int i, unsigned flag, bool on);
static void mark_opened(struct app *a, int i);

static void on_body(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud);

/* The rest of a big letter (att: the attachment to save as soon as it is here, -1 none). */
static void load_whole(struct app *a, int att)
{
    if (!a->partial || a->loading_body || !a->cur_uid)
        return;
    int i = find_uid(a, a->cur_uid);
    if (i >= 0 && a->ms[i].size > MAX_SHOW) {
        say(a, tr("This letter is %u MB: too big to load here"), a->ms[i].size >> 20);
        return;
    }
    a->pend_att = att;
    a->loading_body = true;
    imap_cmd(&a->im, on_body, mkctx(a, a->cur_uid, 2), "UID FETCH %u (UID BODY.PEEK[])", a->cur_uid);
    say(a, tr("Loading the whole letter..."));
}

static void fetch_range(struct app *a, long lo, long hi)
{
    if (lo < 1)
        lo = 1;
    if (hi < lo)
        return;
    a->loading = true;
    void *c = mkctx(a, 0, (int)(lo > INT_MAX ? INT_MAX : lo));
    imap_cmd(&a->im, on_headers, c, "FETCH %ld:%ld (UID FLAGS INTERNALDATE RFC822.SIZE BODY.PEEK[HEADER.FIELDS (FROM TO SUBJECT DATE MESSAGE-ID REFERENCES IN-REPLY-TO)])", lo, hi);
}

static void on_headers(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    struct ctx *c = ud;
    struct app *a = c->a;
    if (c->gen == a->gen) {
        a->loading = false;
        if (ok) {
            bool was_stale = a->stale;
            if (was_stale) {                                    /* the server's list takes the place of the kept one */
                uint32_t keep = a->cur_uid;
                int top = a->mtop;
                clear_messages(a);
                a->mtop = top;
                a->stale = false;
                add_messages(a, r);
                a->msel = keep ? find_uid(a, keep) : -1;
                if (keep && a->msel < 0)
                    clear_current(a);                           /* (it is not there any more) */
                else if (a->msel >= 0)
                    mark_opened(a, a->msel);
            } else {
                add_messages(a, r);
            }
            if (c->aux > 0 && (a->lo_seq == 0 || c->aux < a->lo_seq))
                a->lo_seq = c->aux;
            cache_save(a);
            if (a->pend_uid && a->feed < 0) {                   /* a hit of the search in every folder: here it is */
                int pi = find_uid(a, a->pend_uid);
                if (pi >= 0) {
                    a->pend_uid = 0;
                    open_message(a, pi);
                } else if (!a->found && a->g_q[0]) {            /* older than the newest ones: this folder is asked for it */
                    snprintf(a->s_text, sizeof(a->s_text), "%s", a->g_q);
                    a->s_open = true;
                    search_run(a);
                } else {
                    a->pend_uid = 0;
                }
            }
            rules_run(a, false);
        } else {
            say(a, tr("Could not read the list: %s"), text);
        }
        a->win.redraw = true;
    }
    free(c);
}

/* The kept list has been made the same as the server's newest letters from number `lo` up. */
static void sync_done(struct app *a, long lo)
{
    a->loading = false;
    a->stale = false;
    a->lo_seq = lo;
    a->msel = a->cur_uid ? find_uid(a, a->cur_uid) : -1;
    if (a->cur_uid && a->msel < 0)
        clear_current(a);                                       /* (it is not there any more) */
    else if (a->msel >= 0)
        mark_opened(a, a->msel);
    int pend = a->pend_uid && a->feed < 0 ? find_uid(a, a->pend_uid) : -1;
    cache_save(a);
    if (a->pend_uid && a->feed < 0) {
        if (pend >= 0) {
            a->pend_uid = 0;
            open_message(a, pend);
        } else if (!a->found && a->g_q[0]) {
            snprintf(a->s_text, sizeof(a->s_text), "%s", a->g_q);
            a->s_open = true;
            search_run(a);
        } else {
            a->pend_uid = 0;
        }
    }
    rules_run(a, false);
}

static void on_missing(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    struct ctx *c = ud;
    struct app *a = c->a;
    if (c->gen == a->gen) {
        if (ok) {
            add_messages(a, r);
            sync_done(a, c->aux);
        } else {
            a->loading = false;
            say(a, tr("Could not read the list: %s"), text);
        }
        a->win.redraw = true;
    }
    free(c);
}

/* The UIDs and flags of the newest letters, to hold against the kept list: what is gone leaves it, the flags are taken, and only the letters it does not
 * have are asked for with their headers. */
static void on_sync(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)text;
    struct ctx *c = ud;
    struct app *a = c->a;
    if (c->gen != a->gen) {
        free(c);
        return;
    }
    bool *there = calloc((size_t)a->nms + 1, sizeof(bool));
    char set[PAGE_MSGS * 11 + 16];
    size_t at = 0;
    int missing = 0, got = 0;
    for (int i = 0; ok && there && i < r->n; i++) {
        struct imap_msg m;
        if (!imap_msg_from(r->line[i], &m))
            continue;
        if (m.uid) {
            got++;
            int k = find_uid(a, m.uid);
            if (k >= 0) {
                there[k] = true;
                a->ms[k].flags = m.flags;
            } else if (++missing <= PAGE_MSGS) {
                at += (size_t)snprintf(set + at, sizeof(set) - at, "%s%u", at ? "," : "", m.uid);
            }
        }
        imap_msg_free(&m);
    }
    if (!ok || !there || !got || missing > PAGE_MSGS) {         /* no answer to go by, or nearly all of it is new: the whole page */
        fetch_range(a, a->exists - PAGE_MSGS + 1, a->exists);
    } else {
        int n = 0;
        for (int i = 0; i < a->nms; i++) {
            if (there[i])
                a->ms[n++] = a->ms[i];
            else
                imap_msg_free(&a->ms[i]);
        }
        a->nms = n;
        a->msel = -1;
        if (missing)
            imap_cmd(&a->im, on_missing, mkctx(a, 0, c->aux), "UID FETCH %s (UID FLAGS INTERNALDATE RFC822.SIZE BODY.PEEK[HEADER.FIELDS (FROM TO SUBJECT DATE MESSAGE-ID REFERENCES IN-REPLY-TO)])", set);
        else
            sync_done(a, c->aux);
    }
    free(there);
    a->win.redraw = true;
    free(c);
}

static void on_select(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    struct ctx *c = ud;
    struct app *a = c->a;
    if (c->gen == a->gen) {
        if (!ok) {
            a->loading = false;
            say(a, tr("Could not open the folder: %s"), text);
        } else {
            a->exists = imap_reply_exists(r);
            if (a->exists < 0)
                a->exists = 0;
            a->lo_seq = 0;
            long v = imap_reply_code(r, "UIDVALIDITY");
            uint32_t now = v > 0 ? (uint32_t)v : 0;
            if (a->stale && now != a->validity) {               /* the numbers mean something else now */
                clear_messages(a);
                clear_current(a);
                a->stale = false;
            }
            a->validity = now;
            if (a->exists > 0 && a->stale && a->nms > 0 && now) {
                long want = LM_MIN(a->exists, (long)LM_CLAMP(a->nms, PAGE_MSGS, 200)), lo = a->exists - want + 1;
                imap_cmd(&a->im, on_sync, mkctx(a, 0, (int)LM_MIN(lo, (long)INT_MAX)), "FETCH %ld:%ld (UID FLAGS)", lo, a->exists);
            } else if (a->exists > 0) {
                fetch_range(a, a->exists - PAGE_MSGS + 1, a->exists);
            } else {
                clear_messages(a);
                clear_current(a);
                a->stale = false;
                a->loading = false;
                cache_save(a);
            }
        }
        a->win.redraw = true;
    }
    free(c);
}

static void select_folder(struct app *a, int i)
{
    if (i < 0 || i >= a->nfo || (a->fo[i].attr & IMAP_F_NOSELECT) || (a->phase != PH_ONLINE && !(a->offline && a->phase == PH_FAILED) && !(a->early && a->phase == PH_CONNECTING)))
        return;
    a->gen++;
    a->uni = -1;
    a->fsel = i;
    clear_messages(a);
    clear_current(a);
    a->exists = 0;
    a->lo_seq = 0;
    a->loading = true;
    a->validity = 0;
    a->stale = a->found = a->s_open = a->s_focus = false;
    a->feed = -1;
    char q[400], key[500];
    if (!imap_quote(a->fo[i].path, q, sizeof(q)))
        return;
    const char *fo = cache_folder(a, key, sizeof(key));
    if (fo) {                                                   /* what was there the last time shows until the server answers */
        a->nms = mc_list_get(key, fo, &a->validity, &a->ms);
        a->stale = a->nms > 0;
        a->exists = a->nms;
    }
    if (a->phase != PH_ONLINE) {                                /* no connection (yet): the kept list is all there is */
        a->loading = a->early;
        a->stale = a->early;                                    /* (before the login nothing may be changed by it) */
        a->win.redraw = true;
        return;
    }
    imap_cmd(&a->im, on_select, mkctx(a, 0, 0), "SELECT %s", q);
    a->win.redraw = true;
}

static void on_status(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)text;
    struct ctx *c = ud;
    struct app *a = c->a;
    if (ok)
        for (int i = 0; i < r->n; i++) {
            char path[300];
            int m, u;
            if (!imap_status_from(r->line[i], path, sizeof(path), &m, &u))
                continue;
            for (int k = 0; k < a->nfo; k++)
                if (!strcmp(a->fo[k].path, path)) {
                    a->fo[k].messages = m;
                    a->fo[k].unseen = u;
                }
        }
    a->win.redraw = true;
    free(c);
}

static void ask_counts(struct app *a)
{
    a->last_counts = now_ms();
    for (int i = 0; i < a->nfo; i++) {
        char q[400];
        if ((a->fo[i].attr & IMAP_F_NOSELECT) || !imap_quote(a->fo[i].path, q, sizeof(q)))
            continue;
        imap_cmd(&a->im, on_status, mkctx(a, 0, 0), "STATUS %s (MESSAGES UNSEEN)", q);
    }
}

/* A card of mellagui-notify (the one beside this program), not waited for. */
static void feed_notify(const char *title, const char *body)
{
    char prog[PATH_MAX + 32] = "mellagui-notify", self[PATH_MAX];
    const char *other = getenv("MELLAGUI_MAIL_NOTIFY");
    ssize_t l = readlink("/proc/self/exe", self, sizeof(self) - 1);
    if (other && *other) {
        snprintf(prog, sizeof(prog), "%s", other);
    } else if (l > 0) {
        self[l] = 0;
        char *sl = strrchr(self, '/');
        if (sl) {
            *sl = 0;
            snprintf(prog, sizeof(prog), "%s/mellagui-notify", self);
        }
    }
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) {
            setenv("MELLAGUI_NOTIFY_FROM", "News", 1);
            execlp(prog, prog, "-t", "15000", title, body, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
}

/* New items a feed brought: one card for each feed that has some (unless the notices are off). */
static void feeds_tell(struct app *a)
{
    for (int i = 0; i < a->feeds.n; i++) {
        struct fd_feed *f = &a->feeds.f[i];
        if (!f->fresh)
            continue;
        if (!a->no_notify) {
            char body[160];
            snprintf(body, sizeof(body), trn("%d new item", "%d new items", f->fresh), f->fresh);
            feed_notify(f->title[0] ? f->title : f->url, body);
        }
        f->fresh = 0;
    }
}

static void watch_start(const struct app *a);
static void invite_answer(struct app *a, int k);
static const char *link_under(const struct app *a);
static char *sel_text(const struct app *a);

static void conf_dir_file(const struct app *a, const char *name, char *out, size_t n)
{
    snprintf(out, n, "%s", a->conf_path);
    char *sl = strrchr(out, '/');
    snprintf(sl ? sl + 1 : out, sl ? n - (size_t)(sl + 1 - out) : n, "%s", name);
}

#define FORDER_MAX 400

/* The order the user gave this account's folders (mail-folder-order: "account TAB path" lines) into g_ord. */
static void folder_order_load(const struct app *a)
{
    static char store[FORDER_MAX][256];
    g_ord = store;
    g_nord = 0;
    char path[PATH_MAX], l[700];
    conf_dir_file(a, "mail-folder-order", path, sizeof(path));
    FILE *f = fopen(path, "re");
    size_t al = strlen(a->accts[a->acur].acct);
    while (f && fgets(l, sizeof(l), f) && g_nord < FORDER_MAX) {
        l[strcspn(l, "\r\n")] = 0;
        char *t = strchr(l, '\t');
        if (t && (size_t)(t - l) == al && !strncmp(l, a->accts[a->acur].acct, al))
            snprintf(store[g_nord++], sizeof(store[0]), "%s", t + 1);
    }
    if (f)
        fclose(f);
}

/* g_ord (n paths) is this account's order: the other accounts' lines stay. */
static void folder_order_save(const struct app *a)
{
    char path[PATH_MAX], tmp[PATH_MAX + 8], l[700];
    conf_dir_file(a, "mail-folder-order", path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    FILE *o = fd < 0 ? NULL : fdopen(fd, "w"), *in = o ? fopen(path, "re") : NULL;
    if (!o) {
        if (fd >= 0)
            close(fd);
        return;
    }
    const char *an = a->accts[a->acur].acct;
    size_t al = strlen(an);
    while (in && fgets(l, sizeof(l), in)) {
        char *t = strchr(l, '\t');
        if (!(t && (size_t)(t - l) == al && !strncmp(l, an, al)))
            fputs(l, o);
    }
    if (in)
        fclose(in);
    for (int i = 0; i < g_nord; i++)
        fprintf(o, "%s\t%s\n", an, g_ord[i]);
    if (fclose(o) != 0 || rename(tmp, path) != 0)
        unlink(tmp);
}

/* The folders of this account that are folded (mail-folder-fold: "account TAB path" lines): kept from one start to the next. */
static void fold_load(struct app *a)
{
    char path[PATH_MAX], l[700];
    conf_dir_file(a, "mail-folder-fold", path, sizeof(path));
    a->nfshut = 0;
    FILE *f = fopen(path, "re");
    size_t al = strlen(a->accts[a->acur].acct);
    while (f && fgets(l, sizeof(l), f) && a->nfshut < (int)LM_ARRAY_LEN(a->fshut)) {
        l[strcspn(l, "\r\n")] = 0;
        char *t = strchr(l, '\t');
        if (t && (size_t)(t - l) == al && !strncmp(l, a->accts[a->acur].acct, al) && strlen(t + 1) < sizeof(a->fshut[0]))
            snprintf(a->fshut[a->nfshut++], sizeof(a->fshut[0]), "%s", t + 1);
    }
    if (f)
        fclose(f);
}

static void fold_save(const struct app *a)
{
    char path[PATH_MAX], tmp[PATH_MAX + 8], l[700];
    conf_dir_file(a, "mail-folder-fold", path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    FILE *o = fd < 0 ? NULL : fdopen(fd, "w"), *in = o ? fopen(path, "re") : NULL;
    if (!o) {
        if (fd >= 0)
            close(fd);
        return;
    }
    const char *an = a->accts[a->acur].acct;
    size_t al = strlen(an);
    while (in && fgets(l, sizeof(l), in)) {
        char *t = strchr(l, '\t');
        if (!(t && (size_t)(t - l) == al && !strncmp(l, an, al)))
            fputs(l, o);
    }
    if (in)
        fclose(in);
    for (int i = 0; i < a->nfshut; i++)
        fprintf(o, "%s\t%s\n", an, a->fshut[i]);
    if (fclose(o) != 0 || rename(tmp, path) != 0)
        unlink(tmp);
}

static void on_list(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    struct ctx *c = ud;
    struct app *a = c->a;
    bool again = c->aux == 1;                                   /* (after a folder was made or changed) */
    free(c);
    if (!ok) {
        say(a, tr("Could not read the folders: %s"), text);
        return;
    }
    struct imap_folder *fo = calloc((size_t)r->n + 1, sizeof(*fo));
    int n = 0;
    for (int i = 0; fo && i < r->n; i++)
        if (imap_folder_from(r->line[i], &fo[n]))
            n++;
    if (!n) {
        free(fo);
        return;
    }
    folder_roles(fo, n);
    if (n > 1) {
        folder_order_load(a);
        qsort(fo, (size_t)n, sizeof(*fo), folder_cmp);
    }
    char shown[300] = "";
    if (a->early && a->fsel >= 0 && a->fsel < a->nfo)
        snprintf(shown, sizeof(shown), "%s", a->fo[a->fsel].path);
    a->early = false;
    free(a->fo);
    a->fo = fo;
    a->nfo = n;
    fold_load(a);
    folders_keep(a);
    a->counts_due = true;                                       /* (not before the letters: a STATUS for every folder takes a while) */
    a->last_counts = now_ms();
    watch_start(a);                                             /* (logged in: the password, if remembered, is in its file) */
    if (again) {                                                /* the folder that was shown stays, where it is still there */
        a->fsel = -1;
        for (int i = 0; i < n; i++)
            if (!strcmp(fo[i].path, a->fn_keep))
                a->fsel = i;
        a->win.redraw = true;
        if (a->fsel >= 0 || a->feed >= 0)
            return;
    }
    if (a->feed >= 0 || (shown[0] && a->uni >= 0))
        return;
    if (shown[0])                                               /* the folder that was up from the kept mail: it stays, with the letter that is open */
        for (int i = 0; i < n; i++)
            if (!strcmp(fo[i].path, shown) && !(fo[i].attr & IMAP_F_NOSELECT)) {
                char q[400];
                a->fsel = i;
                a->gen++;
                a->loading = true;
                a->loading_body = false;
                if (imap_quote(fo[i].path, q, sizeof(q)))
                    imap_cmd(&a->im, on_select, mkctx(a, 0, 0), "SELECT %s", q);
                a->win.redraw = true;
                return;
            }
    int first = -1;
    for (int i = 0; i < n && first < 0; i++)
        if ((fo[i].attr & IMAP_F_INBOX) && !(fo[i].attr & IMAP_F_NOSELECT))
            first = i;
    for (int i = 0; i < n && first < 0; i++)
        if (!(fo[i].attr & IMAP_F_NOSELECT))
            first = i;
    select_folder(a, LM_MAX(first, 0));
}

static void compose_open(struct app *a, int mode);
static char *c_buf(struct app *a, int k);
static void book_open(struct app *a);
static bool contact_of_letter(const struct app *a, char *name, size_t nn, char *addr, size_t an);
static const char *my_address(const struct app *a);
static void book_save(struct app *a);

/* ================================================================ one message ================================================================ */

static void wrap_body(struct app *a, int width)
{
    a->nwl = 0;
    a->wl_w = width;
    if (!a->have_cur || !a->cur.text)
        return;
    const char *t = a->cur.text;
    size_t n = strlen(t), p = 0;
    while (p <= n) {
        size_t e = p;
        while (e < n && t[e] != '\n')
            e++;
        size_t q = p;
        do {                                                    /* one paragraph line, broken to the width */
            size_t rest = e - q;
            int fit = 0;
            if (rest) {
                char tmp[1024];
                size_t take = rest < sizeof(tmp) - 1 ? rest : sizeof(tmp) - 1;
                while (take && ((unsigned char)t[q + take] & 0xc0) == 0x80 && q + take < e)
                    take--;
                memcpy(tmp, t + q, take);
                tmp[take] = 0;
                fit = lm_font_fit(tmp, width);
                if (fit <= 0)
                    fit = 1;
                if ((size_t)fit < rest) {                       /* back to the last blank, when there is one */
                    int b = fit;
                    while (b > 0 && t[q + (size_t)b - 1] != ' ')
                        b--;
                    if (b > 0)
                        fit = b;
                }
            }
            if (a->nwl == a->wl_cap) {
                int nc = a->wl_cap ? a->wl_cap * 2 : 256;
                struct wline *nw = realloc(a->wl, sizeof(*nw) * (size_t)nc);
                if (!nw)
                    return;
                a->wl = nw;
                a->wl_cap = nc;
            }
            int len = fit;
            while (len > 0 && t[q + (size_t)len - 1] == ' ')
                len--;
            a->wl[a->nwl++] = (struct wline){ (int)q, len };
            q += (size_t)fit;
            while (q < e && t[q] == ' ' && fit != (int)rest)
                q++;
            if (a->nwl > 200000)
                return;
        } while (q < e);
        p = e + 1;
    }
}

/* The senders whose pictures are fetched without asking: mail-pictures beside mail.conf, one address a line. */
static bool pictures_path(const struct app *a, char *out, size_t n)
{
    const char *sl = strrchr(a->conf_path, '/');
    return sl && (size_t)snprintf(out, n, "%.*s/mail-pictures", (int)(sl - a->conf_path), a->conf_path) < n;
}

static const char *sender_of_current(const struct app *a)
{
    if (a->feed >= 0 || !a->have_cur || a->msel < 0 || a->msel >= a->nms || a->ms[a->msel].uid != a->cur_uid)
        return "";
    return a->ms[a->msel].from_addr ? a->ms[a->msel].from_addr : "";
}

static bool pictures_trusted(const struct app *a, const char *addr)
{
    char path[PATH_MAX], line[300];
    FILE *f = addr[0] && pictures_path(a, path, sizeof(path)) ? fopen(path, "re") : NULL;
    bool found = false;
    while (f && !found && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        found = !strcasecmp(line, addr);
    }
    if (f)
        fclose(f);
    return found;
}

static bool pictures_trust(const struct app *a, const char *addr, bool on)
{
    char path[PATH_MAX], tmp[PATH_MAX + 8], line[300];
    if (!addr[0] || !pictures_path(a, path, sizeof(path)))
        return false;
    snprintf(tmp, sizeof(tmp), "%s~", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    FILE *out = fd < 0 ? NULL : fdopen(fd, "w"), *in = out ? fopen(path, "re") : NULL;
    if (!out) {
        if (fd >= 0)
            close(fd);
        return false;
    }
    while (in && fgets(line, sizeof(line), in)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] && strcasecmp(line, addr))
            fprintf(out, "%s\n", line);
    }
    if (in)
        fclose(in);
    if (on)
        fprintf(out, "%s\n", addr);
    if (fclose(out) != 0 || rename(tmp, path) != 0) {
        unlink(tmp);
        return false;
    }
    return true;
}

static void show_letter(struct app *a, const char *d, size_t l)
{
    free(a->raw);
    a->raw = malloc(l + 1);
    a->nraw = a->raw ? l : 0;
    if (a->raw)
        memcpy(a->raw, d, l);
    mm_parse(d, l, &a->cur);
    a->have_cur = true;
    a->sel_down = a->sel_on = a->find_open = false;
    mh_open(&a->mh, &a->cur);
    if (mh_has_remote(&a->mh) && pictures_trusted(a, sender_of_current(a)))
        mh_load(&a->mh);
    a->as_text = false;
    a->cur_note[0] = 0;
    a->nwl = 0;
    a->wl_w = 0;
}

static void pictures_always(struct app *a)
{
    const char *who = sender_of_current(a);
    bool on = !pictures_trusted(a, who);
    if (!pictures_trust(a, who, on)) {
        say(a, tr("That could not be saved"));
        return;
    }
    if (on)
        mh_load(&a->mh);
    say(a, on ? tr("Pictures of %.80s are always loaded") : tr("Pictures of %.80s are asked for again"), who);
    a->win.redraw = true;
}

static void save_attachment(struct app *a, int i);

/* ---- one file of a big letter: BODYSTRUCTURE tells which parts there are, then only the part asked for comes ---- */

static const char *bs_str(const struct imap_node *n)
{
    return n && (n->t == IN_STR || n->t == IN_ATOM) && strcasecmp(n->s, "NIL") ? n->s : "";
}

/* the value of NAME / FILENAME in a parameter list ("NAME" "x" ...) */
static void bs_param(const struct imap_node *l, const char *key, char *out, size_t n)
{
    if (!l || l->t != IN_LIST)
        return;
    for (const struct imap_node *k = l->kid; k && k->next; k = k->next->next)
        if (!strcasecmp(bs_str(k), key)) {
            char *d = mm_decode_words(bs_str(k->next));
            snprintf(out, n, "%s", d ? d : bs_str(k->next));
            free(d);
            for (char *c = out; *c; c++)
                if (*c == '/' || *c == '\\' || (unsigned char)*c < 32)
                    *c = '_';
            return;
        }
}

static void bs_walk(struct app *a, const struct imap_node *body, const char *sect, int depth)
{
    if (!body || body->t != IN_LIST || !body->kid || depth > 6)
        return;
    if (body->kid->t == IN_LIST) {                              /* a multipart: its bodies, then the subtype */
        int n = 1;
        for (const struct imap_node *k = body->kid; k && k->t == IN_LIST; k = k->next, n++) {
            char s[32];
            snprintf(s, sizeof(s), "%s%s%d", sect, sect[0] ? "." : "", n);
            bs_walk(a, k, s, depth + 1);
        }
        return;
    }
    const struct imap_node *f[16] = { 0 };
    int n = 0;
    for (const struct imap_node *k = body->kid; k && n < 16; k = k->next)
        f[n++] = k;
    if (n < 7 || a->nbs >= (int)LM_ARRAY_LEN(a->bs))
        return;
    bool text = !strcasecmp(bs_str(f[0]), "TEXT"), msg = !strcasecmp(bs_str(f[0]), "MESSAGE");
    if (msg)
        return;
    int ext = text ? 8 : 7;                                     /* (md5, then the disposition) */
    char name[200] = "";
    bs_param(f[2], "NAME", name, sizeof(name));
    if (ext + 1 < n && f[ext + 1] && f[ext + 1]->t == IN_LIST && f[ext + 1]->kid)
        bs_param(f[ext + 1]->kid->next, "FILENAME", name, sizeof(name));
    if (!name[0])
        return;
    struct bspart *b = &a->bs[a->nbs++];
    snprintf(b->name, sizeof(b->name), "%s", name);
    snprintf(b->section, sizeof(b->section), "%s", sect[0] ? sect : "1");
    snprintf(b->enc, sizeof(b->enc), "%s", bs_str(f[5]));
    b->size = imap_u32(f[6]);
}

static void on_structure(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)text;
    struct ctx *c = ud;
    struct app *a = c->a;
    if (ok && c->gen == a->gen && c->uid == a->cur_uid && a->partial) {
        a->nbs = 0;
        for (int i = 0; i < r->n; i++) {
            const struct imap_node *it = r->line[i] && r->line[i]->kid && r->line[i]->kid->next && r->line[i]->kid->next->next ? r->line[i]->kid->next->next->next : NULL;
            const struct imap_node *bsn = it && it->t == IN_LIST ? imap_key(it, "BODYSTRUCTURE") : NULL;
            if (bsn)
                bs_walk(a, bsn, "", 0);
        }
        a->win.redraw = true;
    }
    free(c);
}

static void save_download(struct app *a, const char *want, const char *fallback, const char *data, size_t len);

static void on_section(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    struct ctx *c = ud;
    struct app *a = c->a;
    a->loading_body = false;
    int k = c->aux - 10;
    bool got = false;
    if (c->gen == a->gen && c->uid == a->cur_uid && k >= 0 && k < a->nbs) {
        for (int i = 0; ok && i < r->n && !got; i++) {
            uint32_t uid;
            const char *d;
            size_t l;
            if (!imap_body_from(r->line[i], &uid, &d, &l))
                continue;
            uint8_t *o = malloc(l + 1);
            if (!o)
                break;
            size_t ol;
            if (!strcasecmp(a->bs[k].enc, "BASE64"))
                ol = mm_base64(d, l, o);
            else if (!strcasecmp(a->bs[k].enc, "QUOTED-PRINTABLE"))
                ol = mm_qp(d, l, o, false);
            else {
                memcpy(o, d, l);
                ol = l;
            }
            save_download(a, a->bs[k].name, "attachment", (const char *)o, ol);
            free(o);
            got = true;
        }
        if (!got)
            say(a, tr("The file could not be fetched: %s"), ok ? tr("it is not there") : text);
        a->win.redraw = true;
    }
    free(c);
}

static void fetch_section(struct app *a, int k)
{
    if (k < 0 || k >= a->nbs || a->loading_body || !a->cur_uid)
        return;
    a->loading_body = true;
    imap_cmd(&a->im, on_section, mkctx(a, a->cur_uid, 10 + k), "UID FETCH %u (UID BODY.PEEK[%s])", a->cur_uid, a->bs[k].section);
    say(a, tr("Fetching %s..."), a->bs[k].name);
}

static void on_body(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    struct ctx *c = ud;
    struct app *a = c->a;
    if (c->gen == a->gen && c->uid == a->cur_uid) {
        a->loading_body = false;
        bool got = false;
        for (int i = 0; ok && i < r->n && !got; i++) {
            uint32_t uid;
            const char *d;
            size_t l;
            if (imap_body_from(r->line[i], &uid, &d, &l)) {
                char key[500];
                const char *fo = cache_folder(a, key, sizeof(key));
                if (fo && c->aux != 1)                          /* (a part of a letter is not kept) */
                    mc_body_put(key, fo, a->validity, uid, d, l);
                if (c->aux == 2) {                              /* the whole, asked for: the part that was shown goes */
                    mh_close(&a->mh);
                    mm_free(&a->cur);
                    a->have_cur = false;
                }
                show_letter(a, d, l);
                a->partial = c->aux == 1;
                if (a->partial) {
                    int mi = find_uid(a, uid);
                    a->partial_size = mi >= 0 ? a->ms[mi].size : 0;
                    imap_cmd(&a->im, on_structure, mkctx(a, uid, 3), "UID FETCH %u (UID BODYSTRUCTURE)", uid);
                }
                if (c->aux == 2 && a->pend_att >= 0 && a->pend_att < a->cur.npart)
                    save_attachment(a, a->pend_att);
                if (c->aux == 2)
                    a->pend_att = -1;
                got = true;
            }
        }
        if (!got)
            snprintf(a->cur_note, sizeof(a->cur_note), "%s", ok ? tr("The message is not there any more") : text);
        a->win.redraw = true;
    }
    free(c);
}

static void on_store(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)r;
    struct ctx *c = ud;
    if (!ok)
        say(c->a, tr("The change was refused: %s"), text);
    free(c);
}

static void set_flag(struct app *a, int i, unsigned flag, bool on)
{
    if (i < 0 || i >= a->nms || a->stale || a->uni >= 0)        /* (a kept list, or the letters of every account: nothing is changed by it) */
        return;
    if (a->feed >= 0) {                                         /* (only "read" means something for a feed's item) */
        if (flag == IMAP_SEEN && a->feed < a->feeds.n && a->ms[i].size < (uint32_t)a->feeds.f[a->feed].n) {
            feeds_set_read(&a->feeds, a->feeds.f[a->feed].it[a->ms[i].size].id, on);
            a->ms[i].flags = on ? a->ms[i].flags | IMAP_SEEN : a->ms[i].flags & ~IMAP_SEEN;
            a->win.redraw = true;
        }
        return;
    }
    struct imap_msg *m = &a->ms[i];
    static const struct { unsigned f; const char *n; } NAME[] = { { IMAP_SEEN, "\\Seen" }, { IMAP_FLAGGED, "\\Flagged" }, { IMAP_DELETED, "\\Deleted" } };
    const char *nm = "\\Seen";
    for (size_t k = 0; k < sizeof(NAME) / sizeof(NAME[0]); k++)
        if (NAME[k].f == flag)
            nm = NAME[k].n;
    bool had = (m->flags & flag) != 0;
    if (had == on)
        return;
    if (on)
        m->flags |= flag;
    else
        m->flags &= ~flag;
    if (flag == IMAP_SEEN && a->fsel >= 0 && a->fsel < a->nfo && a->fo[a->fsel].unseen >= 0)
        a->fo[a->fsel].unseen = LM_MAX(0, a->fo[a->fsel].unseen + (on ? -1 : 1));
    imap_cmd(&a->im, on_store, mkctx(a, m->uid, 0), "UID STORE %u %sFLAGS.SILENT (%s)", m->uid, on ? "+" : "-", nm);
    cache_save(a);
    a->win.redraw = true;
}

/* The letter `i` was opened: read now, when its seconds are over (mark_poll), or never by itself. */
static void mark_opened(struct app *a, int i)
{
    a->read_uid = 0;
    if (!a->mark_read)
        set_flag(a, i, IMAP_SEEN, true);
    else if (a->mark_read > 0 && i >= 0 && i < a->nms) {
        a->read_uid = a->ms[i].uid;
        a->read_at = now_ms() + a->mark_read * 1000;
    }
}

/* ... still the one that is open? */
static void mark_poll(struct app *a)
{
    if (!a->read_uid || now_ms() < a->read_at)
        return;
    if (a->feed < 0 && a->cur_uid == a->read_uid && a->msel >= 0 && a->msel < a->nms && a->ms[a->msel].uid == a->read_uid)
        set_flag(a, a->msel, IMAP_SEEN, true);
    a->read_uid = 0;
}

static void feed_open(struct app *a, int i);

/* A letter bigger than this is fetched in part first ($MELLAGUI_MAIL_LARGE and _FIRST are for the tests). */
static unsigned env_bytes(const char *name, unsigned def)
{
    const char *e = getenv(name);
    return e && atoi(e) > 0 ? (unsigned)atoi(e) : def;
}

static unsigned big_letter(void) { return env_bytes("MELLAGUI_MAIL_LARGE", 1u << 20); }
static unsigned first_bytes(void) { return env_bytes("MELLAGUI_MAIL_FIRST", 128u << 10); }

static void uni_go(struct app *a, int i);

static void open_message(struct app *a, int i)
{
    if (i < 0 || i >= a->nms)
        return;
    if (a->uni >= 0) {                                          /* (the letters of every account: a click goes to the account that has it) */
        uni_go(a, i);
        return;
    }
    if (a->feed >= 0) {
        feed_open(a, i);
        return;
    }
    a->msel = i;
    struct imap_msg *m = &a->ms[i];
    if (m->uid == a->cur_uid && (a->have_cur || a->loading_body))
        return;
    clear_current(a);
    a->cur_uid = m->uid;
    {
        char key[500];
        const char *fo = cache_folder(a, key, sizeof(key));
        size_t len = 0;
        char *kept = fo ? mc_body_get(key, fo, a->validity, m->uid, &len) : NULL;
        if (kept) {                                             /* read before: not fetched again */
            show_letter(a, kept, len);
            free(kept);
        } else if (a->phase != PH_ONLINE) {
            say(a, a->early ? tr("Still connecting: this letter can be read in a moment") : tr("This letter is not kept on this computer: it cannot be read without a connection"));
            a->cur_uid = 0;
        } else if (m->size > big_letter()) {                    /* only the beginning: what the words are comes first, the files later */
            a->loading_body = true;
            imap_cmd(&a->im, on_body, mkctx(a, m->uid, 1), "UID FETCH %u (UID BODY.PEEK[]<0.%u>)", m->uid, first_bytes());
        } else {
            a->loading_body = true;
            imap_cmd(&a->im, on_body, mkctx(a, m->uid, 0), "UID FETCH %u (UID BODY.PEEK[])", m->uid);
        }
    }
    mark_opened(a, i);
    a->win.redraw = true;
}

/* The rows of the list as they are now (made anew wherever they are used: it costs little and they are never out of date). */
static int mark_of(const struct app *a, uint32_t uid);

static void rows_build(struct app *a)
{
    if (a->nms > a->rows_cap) {
        struct mt_row *r = realloc(a->rows, sizeof(*r) * (size_t)(a->nms + 64));
        a->rows = r ? r : a->rows;
        int *t = realloc(a->th, sizeof(*t) * (size_t)(a->nms + 64));
        a->th = t ? t : a->th;
        if (r && t)
            a->rows_cap = a->nms + 64;
    }
    a->nrows = a->nms <= a->rows_cap && a->nms ? mt_rows(a->ms, a->nms, a->threads && a->feed < 0, a->topen, a->ntopen, a->rows, a->th) : 0;
    if (!a->unread_only || a->feed >= 0)
        return;
    int n = 0;
    bool keep = false;
    for (int k = 0; k < a->nrows; k++) {                        /* the unread ones, the open one, and what is chosen */
        const struct mt_row *r = &a->rows[k];
        if (!r->child) {
            const struct imap_msg *m = &a->ms[r->m];
            keep = (r->count && !r->open ? r->unread : !(m->flags & IMAP_SEEN)) || r->unread || m->uid == a->cur_uid || mark_of(a, m->uid) >= 0;
            for (int j = 0; !keep && j < a->nms; j++)
                keep = a->th[j] == r->m && a->ms[j].uid == a->cur_uid;
        }
        if (keep)
            a->rows[n++] = *r;
    }
    a->nrows = n;
}

/* The row of message i; a message of a closed conversation is at its first row. */
static int row_of(const struct app *a, int i)
{
    for (int k = 0; k < a->nrows; k++)
        if (a->rows[k].m == i)
            return k;
    for (int k = 0; k < a->nrows && i >= 0 && i < a->nms; k++)
        if (a->rows[k].m == a->th[i])
            return k;
    return -1;
}

/* Opens (on) or closes the conversation of message i. */
static void thread_show(struct app *a, int i, bool on)
{
    rows_build(a);
    if (i < 0 || i >= a->nms || !a->nrows)
        return;
    int n = 0;
    for (int o = 0; o < a->ntopen; o++) {                       /* without any mark of this conversation */
        bool mine = false;
        for (int j = 0; j < a->nms; j++)
            mine |= a->th[j] == a->th[i] && a->ms[j].uid == a->topen[o];
        if (!mine)
            a->topen[n++] = a->topen[o];
    }
    a->ntopen = n;
    if (on) {
        if (a->ntopen == (int)LM_ARRAY_LEN(a->topen))
            memmove(a->topen, a->topen + 1, sizeof(*a->topen) * (size_t)--a->ntopen);
        a->topen[a->ntopen++] = a->ms[a->th[i]].uid;
    }
    rows_build(a);
    a->win.redraw = true;
}

static void unread_toggle(struct app *a)
{
    a->unread_only = !a->unread_only;
    a->mtop = 0;
    rows_build(a);
    say(a, a->unread_only ? tr("Only the letters not read yet") : tr("All the letters"));
}

static void threads_toggle(struct app *a)
{
    a->threads = !a->threads;
    a->ntopen = 0;
    a->mtop = 0;
    conf_save(a);
    say(a, a->threads ? tr("Conversations: letters and their answers are one row") : tr("Every letter has its own row"));
}

static void choose_next(struct app *a, int d)
{
    if (!a->nms)
        return;
    a->nmark = 0;
    rows_build(a);
    if (!a->nrows)
        return;
    int k = row_of(a, a->msel);
    k = k < 0 ? (d > 0 ? 0 : a->nrows - 1) : LM_CLAMP(k + d, 0, a->nrows - 1);
    if (a->uni >= 0)
        a->msel = a->rows[k].m;                                 /* (only the mark moves: a click goes to the letter) */
    else
        open_message(a, a->rows[k].m);
    int vis = LM_MAX(1, (a->win.bh - STAT_H - HEAD_H - 2 * PAD - 30) / ROW_H);
    if (k < a->mtop)
        a->mtop = k;
    else if (k >= a->mtop + vis)
        a->mtop = k - vis + 1;
}

/* The trash of this account, -1 when there is none. */
static int trash_folder(const struct app *a)
{
    for (int i = 0; i < a->nfo; i++)
        if (a->fo[i].attr & IMAP_F_TRASH)
            return i;
    for (int i = 0; i < a->nfo; i++)
        if (!strcasecmp(a->fo[i].name, "Trash") || !strcasecmp(a->fo[i].name, "Deleted Items") || !strcasecmp(a->fo[i].name, "Bin"))
            return i;
    return -1;
}

static void mark_drop(struct app *a, uint32_t uid);

static void forget_message(struct app *a, int i)
{
    uint32_t uid = a->ms[i].uid;
    bool unseen = !(a->ms[i].flags & IMAP_SEEN);
    char key[500];
    const char *kf = cache_folder(a, key, sizeof(key));
    if (kf)
        mc_body_drop(key, kf, a->validity, uid);
    mark_drop(a, uid);
    imap_msg_free(&a->ms[i]);
    memmove(&a->ms[i], &a->ms[i + 1], sizeof(*a->ms) * (size_t)(a->nms - i - 1));
    a->nms--;
    cache_save(a);
    if (a->exists > 0)
        a->exists--;
    if (a->fsel >= 0 && a->fsel < a->nfo) {
        if (a->fo[a->fsel].messages > 0)
            a->fo[a->fsel].messages--;
        if (unseen && a->fo[a->fsel].unseen > 0)
            a->fo[a->fsel].unseen--;
    }
    if (a->cur_uid != uid) {                                    /* (another one than the open one: that one stays, or still none) */
        a->msel = a->cur_uid ? find_uid(a, a->cur_uid) : -1;
        return;
    }
    clear_current(a);
    if (a->nms) {
        a->msel = -1;
        open_message(a, LM_MIN(i, a->nms - 1));
    } else {
        a->msel = -1;
    }
}

static void expunge_one(struct app *a, uint32_t uid)
{
    imap_cmd(&a->im, on_store, mkctx(a, uid, 0), "UID STORE %u +FLAGS.SILENT (\\Deleted)", uid);
    if (imap_has(&a->im, "UIDPLUS"))
        imap_cmd(&a->im, on_store, mkctx(a, uid, 0), "UID EXPUNGE %u", uid);
    else
        imap_cmd(&a->im, on_store, mkctx(a, uid, 0), "EXPUNGE");
}

static bool can_empty(const struct app *a);

static void on_emptied(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)r;
    struct ctx *c = ud;
    struct app *a = c->a;
    if (!ok) {
        say(a, tr("The folder was not emptied: %s"), text);
        if (c->gen == a->gen)
            select_folder(a, a->fsel);                          /* what is really there */
    }
    free(c);
}

/* Everything in the selected folder, the trash, goes from the server: the older messages that are not in the list too. */
static void empty_trash(struct app *a)
{
    if (!can_empty(a))
        return;
    char key[500];
    const char *fo = cache_folder(a, key, sizeof(key));
    if (fo)
        mc_folder_drop(key, fo);
    imap_cmd(&a->im, on_store, mkctx(a, 0, 0), "STORE 1:* +FLAGS.SILENT (\\Deleted)");
    imap_cmd(&a->im, on_emptied, mkctx(a, 0, 0), "EXPUNGE");
    a->fo[a->fsel].messages = 0;
    a->fo[a->fsel].unseen = 0;
    clear_messages(a);
    clear_current(a);
    a->exists = 0;
    a->lo_seq = 0;
    say(a, tr("The folder is empty"));
    a->win.redraw = true;
}

/* Every letter of the folder shown is read (also the older ones that are not in the list). */
static void read_all(struct app *a)
{
    if (a->phase != PH_ONLINE || a->feed >= 0 || a->uni >= 0 || a->stale || a->fsel < 0 || a->fsel >= a->nfo)
        return;
    imap_cmd(&a->im, on_store, mkctx(a, 0, 0), "STORE 1:* +FLAGS.SILENT (\\Seen)");
    for (int i = 0; i < a->nms; i++)
        a->ms[i].flags |= IMAP_SEEN;
    a->fo[a->fsel].unseen = 0;
    a->read_uid = 0;
    say(a, tr("All letters are marked read"));
    a->win.redraw = true;
}

static int mark_of(const struct app *a, uint32_t uid)
{
    for (int k = 0; k < a->nmark; k++)
        if (a->mark[k] == uid)
            return k;
    return -1;
}

static void mark_add(struct app *a, uint32_t uid)
{
    if (mark_of(a, uid) < 0 && a->nmark < (int)LM_ARRAY_LEN(a->mark))
        a->mark[a->nmark++] = uid;
}

static void mark_drop(struct app *a, uint32_t uid)
{
    int k = mark_of(a, uid);
    if (k >= 0)
        a->mark[k] = a->mark[--a->nmark];
}

/* A row of the list is chosen or let go: its letter, or the whole conversation that is folded into it. */
static void mark_row(struct app *a, int row, bool on)
{
    if (row < 0 || row >= a->nrows)
        return;
    int m = a->rows[row].m;
    bool folded = a->rows[row].count && !a->rows[row].open;
    for (int i = 0; i < a->nms; i++)
        if (i == m || (folded && a->th[i] == a->th[m])) {
            if (on)
                mark_add(a, a->ms[i].uid);
            else
                mark_drop(a, a->ms[i].uid);
        }
}

/* Ctrl + click adds or takes away (the open letter is in from the start), Shift + click takes everything from the last click to here. */
static void mark_click(struct app *a, int m, bool range)
{
    rows_build(a);
    int row = row_of(a, m), from = -1;
    if (!a->nmark && a->msel >= 0 && a->msel < a->nms)
        mark_row(a, row_of(a, a->msel), true);
    if (range) {
        uint32_t at = a->anchor_uid ? a->anchor_uid : a->msel >= 0 && a->msel < a->nms ? a->ms[a->msel].uid : 0;
        int i = at ? find_uid(a, at) : -1;
        from = i >= 0 ? row_of(a, i) : row;
        a->nmark = 0;
        for (int k = LM_MIN(from, row); k >= 0 && k <= LM_MAX(from, row); k++)
            mark_row(a, k, true);
    } else {
        mark_row(a, row, mark_of(a, a->ms[m].uid) < 0);
        a->anchor_uid = a->ms[m].uid;
    }
    a->win.redraw = true;
}

/* May the letters of the folder shown go to folder `to`? */
static bool move_to_ok(const struct app *a, int to)
{
    return a->feed < 0 && !a->stale && a->phase == PH_ONLINE && to >= 0 && to < a->nfo && to != a->fsel && !(a->fo[to].attr & IMAP_F_NOSELECT);
}

/* The letter `uid` of the folder shown goes to folder `to` (UID MOVE, or copied and taken away where the server cannot). */
static bool move_message(struct app *a, uint32_t uid, int to)
{
    int i = find_uid(a, uid);
    char q[400];
    if (i < 0 || !move_to_ok(a, to) || !imap_quote(a->fo[to].path, q, sizeof(q)))
        return false;
    bool unseen = !(a->ms[i].flags & IMAP_SEEN);
    if (imap_has(&a->im, "MOVE")) {
        imap_cmd(&a->im, on_store, mkctx(a, uid, 0), "UID MOVE %u %s", uid, q);
    } else {
        imap_cmd(&a->im, on_store, mkctx(a, uid, 0), "UID COPY %u %s", uid, q);
        expunge_one(a, uid);
    }
    if (a->fo[to].messages >= 0)
        a->fo[to].messages++;
    if (unseen && a->fo[to].unseen >= 0)
        a->fo[to].unseen++;
    say(a, tr("Moved to %s"), a->fo[to].name);
    forget_message(a, i);
    a->win.redraw = true;
    return true;
}

/* The chosen ones, the open letter last: what opens after it is then one that stays. */
static int marked_in_order(struct app *a, uint32_t *out)
{
    int n = 0;
    for (int k = 0; k < a->nmark; k++)
        if (a->mark[k] != a->cur_uid)
            out[n++] = a->mark[k];
    if (mark_of(a, a->cur_uid) >= 0)
        out[n++] = a->cur_uid;
    return n;
}

/* The letter `uid` goes to folder `to`, and with it all the chosen ones when it is one of them. */
static void move_letters(struct app *a, uint32_t uid, int to)
{
    if (mark_of(a, uid) < 0) {
        move_message(a, uid, to);
        return;
    }
    uint32_t v[LM_ARRAY_LEN(a->mark)];
    int n = marked_in_order(a, v), done = 0;
    for (int k = 0; k < n; k++)
        done += move_message(a, v[k], to);
    if (done > 1)
        say(a, tr("%d letters moved to %s"), done, a->fo[to].name);
}

static void delete_message(struct app *a, bool for_ever)
{
    if (a->feed >= 0 || a->uni >= 0)
        return;
    if (!a->nmark && (a->msel < 0 || a->msel >= a->nms))
        return;
    if (a->stale) {
        say(a, tr("Still asking the server about this folder"));
        return;
    }
    int trsh = trash_folder(a);
    if (a->nmark) {
        if (!for_ever && trsh >= 0 && trsh != a->fsel) {
            move_letters(a, a->mark[0], trsh);
        } else if (!for_ever) {
            a->ask_empty = false;
            a->prompt = P_CONFIRM;
        } else {
            uint32_t v[LM_ARRAY_LEN(a->mark)];
            int n = marked_in_order(a, v), done = 0;
            for (int k = 0; k < n; k++) {
                int i = find_uid(a, v[k]);
                if (i < 0)
                    continue;
                expunge_one(a, v[k]);
                forget_message(a, i);
                done++;
            }
            say(a, tr("%d letters deleted"), done);
        }
        a->win.redraw = true;
        return;
    }
    uint32_t uid = a->ms[a->msel].uid;
    if (!for_ever && trsh >= 0 && trsh != a->fsel) {
        move_message(a, uid, trsh);
        return;
    } else if (!for_ever) {
        a->ask_empty = false;
        a->prompt = P_CONFIRM;                                  /* nowhere to move it to, or it is in the trash: for ever, after asking */
        a->win.redraw = true;
        return;
    } else {
        expunge_one(a, uid);
        say(a, tr("Deleted"));
    }
    forget_message(a, a->msel);
    a->win.redraw = true;
}

static void on_noop(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)text;
    struct ctx *c = ud;
    struct app *a = c->a;
    if (ok && c->gen == a->gen && a->feed < 0) {
        long ex = imap_reply_exists(r);
        if (ex > a->exists && a->exists >= 0 && !a->stale) {                 /* new mail: just the new ones */
            long from = a->exists + 1;
            a->exists = ex;
            if (!a->found)                                      /* (what a search found stays as it is) */
                fetch_range(a, from, ex);
            if (c->aux)
                say(a, trn("%ld new message", "%ld new messages", ex - from + 1), ex - from + 1);
        } else if (ex >= 0 && ex < a->exists) {                 /* some are gone (another program deleted them): read the folder again */
            if (a->found)
                a->exists = ex;
            else
                select_folder(a, a->fsel);
        }
    }
    free(c);
}

static void look_for_mail(struct app *a, bool by_hand)
{
    if (a->phase != PH_ONLINE)
        return;
    a->last_noop = now_ms();
    imap_cmd(&a->im, on_noop, mkctx(a, 0, by_hand ? 0 : 1), "NOOP");
    if (by_hand || now_ms() - a->last_counts > 120000)
        ask_counts(a);
}

/* ================================================================ news feeds ================================================================ */

static void card_rect(const struct app *a, struct wlcard *c, int w, int h);

#define FEED_EVERY_MS (15 * 60 * 1000)

/* The shown feed's items as the list of messages (the uid is the item's place). */
static void feed_list(struct app *a)
{
    if (a->feed < 0 || a->feed >= a->feeds.n)
        return;
    const struct fd_feed *f = &a->feeds.f[a->feed];
    uint64_t open = a->have_cur && a->msel >= 0 && a->msel < a->nms && a->ms[a->msel].size < (uint32_t)f->n ? (uint64_t)a->cur_uid : 0;
    char *subject = open && a->cur.subject ? strdup(a->cur.subject) : NULL;
    int top = a->mtop;
    clear_messages(a);
    a->ms = calloc((size_t)f->n + 1, sizeof(*a->ms));
    for (int i = 0; a->ms && i < f->n; i++) {
        const struct fd_item *it = &f->it[i];
        if (a->found && a->s_for[0] && !strcasestr(it->title, a->s_for) && !strcasestr(it->author, a->s_for) && !strcasestr(it->html, a->s_for))
            continue;                                           /* (a search in the feed: the items that have the words) */
        struct imap_msg *m = &a->ms[a->nms++];
        m->uid = (uint32_t)i + 1;
        m->size = (uint32_t)i;
        m->date = it->date;
        m->flags = feeds_is_read(&a->feeds, it->id) ? IMAP_SEEN : 0;
        m->subject = strdup(it->title);
        m->from = strdup(it->author[0] ? it->author : f->title[0] ? f->title : f->url);
        m->from_addr = strdup("");
        m->to = strdup("");
        m->msgid = strdup("");
        m->ref = strdup("");
        if (subject && !strcmp(subject, it->title)) {
            a->msel = i;
            a->cur_uid = m->uid;                                /* (the open one stays open) */
        }
    }
    a->mtop = top;
    a->exists = a->nms;
    if (open && a->msel < 0)
        clear_current(a);
    free(subject);
}

static void select_feed(struct app *a, int k)
{
    if (k < 0 || k >= a->feeds.n)
        return;
    a->gen++;                                                   /* (answers of the mail folder are not wanted now) */
    a->feed = k;
    a->uni = -1;
    a->fsel = -1;
    a->s_open = a->s_focus = a->found = a->stale = false;
    a->loading = false;
    a->lo_seq = 0;
    clear_current(a);
    clear_messages(a);
    feed_list(a);
    if (!a->feeds.f[k].n)
        feeds_refresh(&a->feeds, k);
    a->win.redraw = true;
}

/* A letter made of an item: what the reading part (and Forward) work with. */
static void feed_open(struct app *a, int i)
{
    const struct fd_feed *f = &a->feeds.f[a->feed];
    if (i < 0 || i >= a->nms || a->ms[i].size >= (uint32_t)f->n)
        return;
    const struct fd_item *it = &f->it[a->ms[i].size];
    a->msel = i;
    if (a->have_cur && a->cur_uid == a->ms[i].uid)
        return;
    clear_current(a);
    a->cur_uid = a->ms[i].uid;
    char *html = NULL;
    size_t len = 0;
    FILE *m = open_memstream(&html, &len);
    if (!m)
        return;
    fputs("<html><head><meta charset=\"utf-8\"></head><body>", m);
    fputs(it->html, m);
    if (it->link[0]) {
        fputs("<p><a href=\"", m);
        for (const char *p = it->link; *p; p++)
            if (*p == '"')
                fputs("%22", m);
            else
                fputc(*p, m);
        fputs("\">Read it on the site</a></p>", m);
    }
    fputs("</body></html>", m);
    if (fclose(m) != 0) {
        free(html);
        return;
    }
    memset(&a->cur, 0, sizeof(a->cur));
    a->cur.subject = strdup(it->title);
    a->cur.from = strdup(a->ms[i].from);
    a->cur.date = it->date;
    a->cur.html = html;
    a->cur.text = mm_html_text(html, len);
    if (!a->cur.text)
        a->cur.text = strdup("");
    a->have_cur = true;
    a->sel_down = a->sel_on = a->find_open = false;
    mh_open(&a->mh, &a->cur);
    a->as_text = false;
    feeds_set_read(&a->feeds, it->id, true);
    a->ms[i].flags |= IMAP_SEEN;
    a->win.redraw = true;
}

static int news_n(const struct app *a);

static void feed_card_open(struct app *a, bool remove)
{
    a->prompt = P_FEED;
    a->feed_rm = remove;
    a->feed_url[0] = a->feed_err[0] = 0;
    a->feed_hover = a->feed_down = -1;
    wltext_end(a->feed_url);
    a->win.redraw = true;
}

static void feed_act(struct app *a, int k)
{
    if (k != 1) {
        a->prompt = P_NONE;
    } else if (a->feed_rm) {
        a->prompt = P_NONE;
        feeds_remove(&a->feeds, a->feed);
        clear_current(a);
        clear_messages(a);
        a->feed = -1;
        a->exists = 0;
        for (int i = 0; i < a->nfo; i++)
            if (!(a->fo[i].attr & IMAP_F_NOSELECT)) {
                select_folder(a, i);
                break;
            }
    } else {
        if (a->feed_url[0] == '/' || a->feed_url[0] == '~') {         /* a file: the feeds of an OPML list */
            int added = 0, found = feeds_import_opml(&a->feeds, a->feed_url, &added);
            if (found < 0) {
                snprintf(a->feed_err, sizeof(a->feed_err), tr("That is not an OPML file that can be read"));
                return;
            }
            a->prompt = P_NONE;
            feeds_refresh_all(&a->feeds);
            say(a, trn("%d feed added (%d in the file)", "%d feeds added (%d in the file)", added), added, found);
            a->win.redraw = true;
            return;
        }
        int i = feeds_add(&a->feeds, a->feed_url);
        if (i < 0) {
            snprintf(a->feed_err, sizeof(a->feed_err), tr("Type the feed's address, like example.com/rss.xml"));
            return;
        }
        a->prompt = P_NONE;
        feeds_refresh(&a->feeds, i);
        select_feed(a, i);
        a->ntop = news_n(a);                                   /* (the new one is the last: the box is scrolled to its end) */
    }
    a->win.redraw = true;
}

static const char *const FEED_ADD_BTN[] = { N_("Cancel"), N_("Add") };
static const char *const FEED_RM_BTN[] = { N_("Cancel"), N_("Remove") };

static void paint_feed_card(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    card_rect(a, &c, 480, 190);
    wlcard_frame(w, &c, c.w, c.h, a->feed_rm ? tr("Remove the feed") : tr("Add a news feed"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    int x = c.x + WLCARD_PAD, y = c.y + WLCARD_TITLE_H + 14, wd = c.w - 2 * WLCARD_PAD;
    if (a->feed_rm) {
        const struct fd_feed *f = a->feed >= 0 && a->feed < a->feeds.n ? &a->feeds.f[a->feed] : NULL;
        wlwin_text(w, x, y + 4, f ? f->title[0] ? f->title : f->url : "", 1, lm_theme.text_bright, wd);
        wlwin_text(w, x, y + 28, f ? f->url : "", 1, lm_theme.text_dim, wd);
    } else {
        wlwin_text(w, x, y, tr("The address of a feed, or the file of an OPML list"), 1, lm_theme.text_dim, wd);
        wlwin_round_fill(w, x, y + 22, wd, 30, 8, lm_theme.accent);
        wlwin_round_fill(w, x + 1, y + 23, wd - 2, 28, 7, lm_theme.field);
        wltext_paint(w, x + 8, y + 22 + (30 - LM_FONT_H) / 2, wd - 16, a->feed_url, true, lm_theme.text_bright, lm_theme.accent, lm_theme.text_bright);
        wlwin_text(w, x, y + 60, a->feed_err, 1, lm_theme.warn, wd);
    }
    const uint32_t col[] = { lm_theme.btn_slate, a->feed_rm ? lm_theme.btn_red : lm_theme.btn_green };
    wlcard_buttons(w, &c, a->feed_rm ? FEED_RM_BTN : FEED_ADD_BTN, 2, col, a->feed_hover, a->feed_down, lm_theme.on_colour);
}

static void feed_key(struct app *a, uint32_t ks)
{
    a->win.redraw = true;
    if (ks == LM_KS_Escape) {
        a->prompt = P_NONE;
    } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
        feed_act(a, 1);
    } else if (!a->feed_rm) {
        a->feed_err[0] = 0;
        wltext_edit(&a->clip, a->feed_url, sizeof(a->feed_url), ks, a->win.mods);
    }
}

/* ================================================================ searching ================================================================ */

#define FIND_MAX 200

static int cmp_u32_desc(const void *x, const void *y)
{
    uint32_t p = *(const uint32_t *)x, q = *(const uint32_t *)y;
    return p < q ? 1 : p > q ? -1 : 0;
}

static void on_search(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    struct ctx *c = ud;
    struct app *a = c->a;
    unsigned gen = c->gen;
    free(c);
    if (gen != a->gen)
        return;
    a->loading = false;
    a->win.redraw = true;
    if (!ok) {
        say(a, tr("The search was refused: %s"), text);
        return;
    }
    uint32_t *uid = NULL;
    int n = 0, cap = 0;
    for (int i = 0; i < r->n; i++) {
        const struct imap_node *k = r->line[i]->kid;            /* "*" "SEARCH" number number ... */
        if (!k || !k->next || !imap_is(k->next, "SEARCH"))
            continue;
        for (k = k->next->next; k; k = k->next) {
            uint32_t u = imap_u32(k);
            if (!u || n >= 100000)
                continue;
            if (n == cap) {
                int nc = cap ? cap * 2 : 256;
                uint32_t *nu = realloc(uid, (size_t)nc * sizeof(*uid));
                if (!nu)
                    break;
                uid = nu;
                cap = nc;
            }
            uid[n++] = u;
        }
    }
    if (n) {
        if (n > 1)
            qsort(uid, (size_t)n, sizeof(*uid), cmp_u32_desc);
        int show = LM_MIN(n, FIND_MAX);
        char set[FIND_MAX * 11 + 1];
        size_t at = 0;
        for (int i = 0; i < show; i++)
            at += (size_t)snprintf(set + at, sizeof(set) - at, "%s%u", i ? "," : "", uid[i]);
        a->loading = true;
        imap_cmd(&a->im, on_headers, mkctx(a, 0, 0),
                 "UID FETCH %s (UID FLAGS INTERNALDATE RFC822.SIZE BODY.PEEK[HEADER.FIELDS (FROM TO SUBJECT DATE MESSAGE-ID REFERENCES IN-REPLY-TO)])", set);
        if (n > show)
            say(a, tr("Showing the newest %d of %d found"), show, n);
    }
    free(uid);
}

/* What is typed becomes an IMAP search: words are looked for anywhere in a letter; from:, to:, cc:, subject: (a value with spaces in quotes), since:YYYY-MM-DD, before:YYYY-MM-DD,
 * is:unread / is:read / is:starred narrow it down. `cmd` is the command up to the one value that is not plain ASCII (a literal, kept in `lit`: it goes last); false = nothing to look for. */
static bool search_build(const char *text, char *cmd, size_t cn, char *lit, size_t ln, bool *has_lit)
{
    static const char *const MON[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    static const struct { const char *key, *imap; } KEY[] = { { "from:", "FROM" }, { "to:", "TO" }, { "cc:", "CC" }, { "subject:", "SUBJECT" } };
    char free_text[400] = "";
    size_t n = (size_t)snprintf(cmd, cn, "UID SEARCH CHARSET UTF-8");
    bool any = false;
    *has_lit = false;
    lit[0] = 0;
    char last[40] = "";
    for (const char *p = text; *p;) {
        while (*p == ' ')
            p++;
        if (!*p)
            break;
        int ki = -1;
        for (int k = 0; k < 4; k++)
            if (!strncasecmp(p, KEY[k].key, strlen(KEY[k].key)))
                ki = k;
        bool date_since = !strncasecmp(p, "since:", 6), date_before = !strncasecmp(p, "before:", 7), is = !strncasecmp(p, "is:", 3);
        if (ki >= 0 || date_since || date_before || is) {
            p = strchr(p, ':') + 1;
            char v[200];
            size_t vl = 0;
            if (*p == '"') {
                p++;
                while (*p && *p != '"' && vl < sizeof(v) - 1)
                    v[vl++] = *p++;
                if (*p == '"')
                    p++;
            } else {
                while (*p && *p != ' ' && vl < sizeof(v) - 1)
                    v[vl++] = *p++;
            }
            v[vl] = 0;
            if (!vl)
                continue;
            if (date_since || date_before) {
                int y, m, d;
                if (sscanf(v, "%d-%d-%d", &y, &m, &d) == 3 && y > 1970 && y < 2200 && m >= 1 && m <= 12 && d >= 1 && d <= 31) {
                    n += (size_t)snprintf(cmd + n, cn - LM_MIN(n, cn), " %s %d-%s-%d", date_since ? "SINCE" : "BEFORE", d, MON[m - 1], y);
                    any = true;
                }
            } else if (is) {
                const char *c = !strcasecmp(v, "unread") ? "UNSEEN" : !strcasecmp(v, "read") ? "SEEN" : !strcasecmp(v, "starred") ? "FLAGGED" : NULL;
                if (c) {
                    n += (size_t)snprintf(cmd + n, cn - LM_MIN(n, cn), " %s", c);
                    any = true;
                }
            } else {
                bool plain = true;
                for (const char *c = v; *c; c++)
                    if ((unsigned char)*c < 0x20 || (unsigned char)*c > 0x7e || *c == '"' || *c == '\\')
                        plain = false;
                if (plain)
                    n += (size_t)snprintf(cmd + n, cn - LM_MIN(n, cn), " %s \"%s\"", KEY[ki].imap, v);
                else if (!*has_lit) {
                    *has_lit = true;
                    snprintf(lit, ln, "%s", v);
                    snprintf(last, sizeof(last), "%s", KEY[ki].imap);
                }
                any = true;
            }
            continue;
        }
        const char *e = p;                                      /* a word of the free text */
        while (*e && *e != ' ')
            e++;
        snprintf(free_text + strlen(free_text), sizeof(free_text) - strlen(free_text), "%s%.*s", free_text[0] ? " " : "", (int)(e - p), p);
        p = e;
    }
    if (free_text[0]) {
        bool plain = true;
        for (const char *c = free_text; *c; c++)
            if ((unsigned char)*c < 0x20 || (unsigned char)*c > 0x7e || *c == '"' || *c == '\\')
                plain = false;
        if (plain)
            n += (size_t)snprintf(cmd + n, cn - LM_MIN(n, cn), " TEXT \"%s\"", free_text);
        else if (!*has_lit) {
            *has_lit = true;
            snprintf(lit, ln, "%s", free_text);
            snprintf(last, sizeof(last), "TEXT");
        } else {
            return any;
        }
        any = true;
    }
    if (*has_lit && n < cn)
        snprintf(cmd + n, cn - n, " %s {%zu}", last, strlen(lit));
    return any;
}

/* The folder that is shown is asked for what is typed (anywhere in a letter: the server looks). */
static void search_run(struct app *a)
{
    if (a->feed >= 0 && a->s_text[0]) {                         /* a feed: its items that have the words, looked for here */
        snprintf(a->s_for, sizeof(a->s_for), "%s", a->s_text);
        a->found = true;
        a->s_focus = false;
        a->mtop = 0;
        feed_list(a);
        a->win.redraw = true;
        return;
    }
    if (a->phase != PH_ONLINE || a->fsel < 0 || !a->s_text[0])
        return;
    a->gen++;
    clear_messages(a);
    clear_current(a);
    a->lo_seq = 0;
    a->stale = false;
    a->found = true;
    a->s_focus = false;
    snprintf(a->s_for, sizeof(a->s_for), "%s", a->s_text);
    char cmd[900], lit[400];
    bool has_lit;
    if (!search_build(a->s_text, cmd, sizeof(cmd), lit, sizeof(lit), &has_lit)) {
        a->loading = false;
        a->found = false;
        say(a, tr("Nothing to look for: words, from:, to:, subject:, since:2026-01-31, is:unread"));
        return;
    }
    a->loading = has_lit ? imap_cmd_cont(&a->im, on_search, mkctx(a, 0, 0), lit, "%s", cmd) : imap_cmd(&a->im, on_search, mkctx(a, 0, 0), "%s", cmd);
    a->win.redraw = true;
}

static void search_open(struct app *a)
{
    if (a->feed < 0 && (a->phase != PH_ONLINE || a->fsel < 0))
        return;
    if (!a->s_open) {
        a->s_open = true;
        a->s_text[0] = 0;
    }
    a->s_focus = true;
    wltext_end(a->s_text);
    a->win.redraw = true;
}

static void search_close(struct app *a)
{
    bool was = a->found;
    a->s_open = a->s_focus = false;
    a->found = false;
    if (was && a->feed >= 0)
        feed_list(a);                                           /* all the items again */
    else if (was)
        select_folder(a, a->fsel);                              /* the whole folder again */
    a->win.redraw = true;
}

/* ================================================================ connecting ================================================================ */

static void offline_enter(struct app *a);
static void bg_stop(struct app *a);

static void start_connect(struct app *a)
{
    if (a->cf.no_cache) {                                       /* what was kept before it was turned off goes */
        char key[500];
        cache_key(&a->cf, key, sizeof(key));
        mc_forget(key);
    }
    if (a->phase == PH_CONNECTING || a->phase == PH_ONLINE)
        imap_close(&a->im);
    a->gen++;
    a->did_ready = false;
    if (!imap_open(&a->im, a->cf.host, a->cf.port, a->cf.sec, a->cf.user, a->f_pass)) {
        snprintf(a->fail, sizeof(a->fail), "%s", a->im.err);
        imap_close(&a->im);
        a->phase = PH_FAILED;
        offline_enter(a);
    } else {
        a->phase = PH_CONNECTING;
        a->offline = false;
        a->fail[0] = 0;
        a->early = false;
        if (a->feed < 0 && a->uni < 0 && (a->nfo || folders_kept(a))) {      /* what is kept shows at once, the login goes on behind it */
            int first = -1;
            for (int i = 0; i < a->nfo && first < 0; i++)
                if (a->fo[i].attr & IMAP_F_INBOX)
                    first = i;
            if (first >= 0) {
                a->early = true;
                select_folder(a, first);
            }
        }
    }
    snprintf(a->accts_pass[a->acur], sizeof(a->accts_pass[a->acur]), "%s", a->f_pass);
    explicit_bzero(a->f_pass, sizeof(a->f_pass));
    a->win.redraw = true;
}

/* The connection is not there (or was lost): what is kept can still be read. */
static void offline_enter(struct app *a)
{
    a->offline = false;
    if (a->early) {                                             /* the kept list was up already: now it is all there is */
        a->early = false;
        a->loading = a->stale = false;
    }
    if (!a->nfo && !folders_kept(a))
        return;
    a->offline = true;
    if (a->fsel < 0 || a->fsel >= a->nfo) {
        int first = -1;
        for (int i = 0; i < a->nfo && first < 0; i++)
            if (a->fo[i].attr & IMAP_F_INBOX)
                first = i;
        for (int i = 0; i < a->nfo && first < 0; i++)
            if (!(a->fo[i].attr & IMAP_F_NOSELECT))
                first = i;
        if (first >= 0)
            select_folder(a, first);
    }
}

/* ---- "All Accounts": the folders of every account of one kind in one list ---- */

static const unsigned UNI_ATTR[UNI_N] = { IMAP_F_INBOX, IMAP_F_SENT, IMAP_F_DRAFTS, IMAP_F_JUNK, IMAP_F_TRASH };

static const char *const UNI_NAMES[UNI_N][8] = {           /* a server that does not say which folder is which: by name */
    { NULL },
    { "Sent", "Sent Items", "Sent Mail", "Sent Messages", "Saadetud", "Saadetud kirjad", NULL },
    { "Drafts", "Draft", "Mustandid", NULL },
    { "Junk", "Spam", "Junk E-mail", "Junk Email", "R\xc3\xa4mps", "R\xc3\xa4mpspost", NULL },
    { "Trash", "Deleted Items", "Deleted Messages", "Bin", "Pr\xc3\xbc" "gikast", NULL },
};

/* A part that the server marked no folder for goes to the folder that is called so, at the top or right under INBOX (a "Work/Trash" stays a folder like
 * any other). Done when a list of folders comes in, so that "Empty", the bold names and what cannot be deleted all see the same. */
static void folder_roles(struct imap_folder *fo, int n)
{
    for (int role = UNI_INBOX + 1; role < UNI_N; role++) {
        int at = -1;
        for (int i = 0; i < n && at < 0; i++)
            if (fo[i].attr & UNI_ATTR[role])
                at = i;
        for (int k = 0; at < 0 && UNI_NAMES[role][k]; k++)
            for (int i = 0; i < n && at < 0; i++) {
                const char *s = fo[i].name;
                if (!strncasecmp(s, "INBOX", 5) && s[5] && (s[5] == fo[i].delim || s[5] == '/'))
                    s += 6;
                if (!(fo[i].attr & (IMAP_F_NOSELECT | IMAP_F_INBOX | IMAP_F_SENT | IMAP_F_TRASH | IMAP_F_DRAFTS | IMAP_F_JUNK | IMAP_F_ARCHIVE)) && !strcasecmp(s, UNI_NAMES[role][k]))
                    at = i;
            }
        if (at >= 0)
            fo[at].attr |= UNI_ATTR[role];
    }
}

/* The folder of an account that plays the part `role` (-1 = there is none). */
static int role_folder(const struct imap_folder *fo, int n, int role)
{
    for (int i = 0; i < n; i++)
        if (!(fo[i].attr & IMAP_F_NOSELECT) && (fo[i].attr & UNI_ATTR[role]))
            return i;
    for (int i = 0; role == UNI_INBOX && i < n; i++)
        if (!strcasecmp(fo[i].path, "INBOX"))
            return i;
    for (int k = 0; UNI_NAMES[role][k]; k++)
        for (int i = 0; i < n; i++)
            if (!(fo[i].attr & IMAP_F_NOSELECT) && !strcasecmp(folder_leaf(&fo[i]), UNI_NAMES[role][k]))
                return i;
    return -1;
}

struct um {
    struct imap_msg m;
    int ac;
};

static int um_newer(const void *x, const void *y)
{
    const struct um *p = x, *q = y;
    return p->m.date < q->m.date ? 1 : p->m.date > q->m.date ? -1 : 0;
}

/* What every account keeps on this computer for that kind of folder (the account in use: what it has just shown), newest first. A click on a row goes to the letter in its own account. */
static void uni_build(struct app *a, int role)
{
    if (a->nacct < 2 || role < 0 || role >= UNI_N)
        return;
    cache_save(a);                                              /* (the list of the account in use is what it shows now) */
    struct um *all = NULL;
    int n = 0, cap = 0;
    for (int ac = 0; ac < a->nacct; ac++) {
        if (a->accts[ac].no_cache)
            continue;
        char key[500];
        cache_key(&a->accts[ac], key, sizeof(key));
        struct imap_folder *own = NULL, *fo = ac == a->acur && a->nfo ? a->fo : NULL;
        int nf = fo ? a->nfo : 0;
        if (!fo)
            nf = folders_load(key, &own), fo = own;
        int f = fo ? role_folder(fo, nf, role) : -1;
        struct imap_msg *m = NULL;
        uint32_t val = 0;
        int nm = f >= 0 ? mc_list_get(key, fo[f].path, &val, &m) : 0;
        for (int i = 0; i < nm; i++) {
            if (i >= 60 || (n == cap && !(all = realloc(all, (size_t)(cap = cap ? cap * 2 : 128) * sizeof(*all))))) {
                imap_msg_free(&m[i]);
                continue;
            }
            char tag[400], **who = role == 1 || role == 2 ? &m[i].to : &m[i].from;       /* (Sent and Drafts show who it went to) */
            snprintf(tag, sizeof(tag), "[%.60s] %.300s", a->accts[ac].acct, *who ? *who : "");
            free(*who);
            *who = strdup(tag);
            all[n].m = m[i];
            all[n++].ac = ac;
        }
        free(m);
        free(own);
    }
    if (n > 1)
        qsort(all, (size_t)n, sizeof(*all), um_newer);              /* (never with a NULL list: nothing was kept) */
    int total = n;
    if (n > UNI_MAX)
        n = UNI_MAX;
    a->gen++;                                                   /* (answers of the folder that was shown are not wanted now) */
    clear_current(a);
    clear_messages(a);
    a->ms = calloc((size_t)n + 1, sizeof(*a->ms));
    a->ms_acct = calloc((size_t)n + 1, sizeof(int));
    if (!a->ms || !a->ms_acct)
        n = 0;
    for (int i = 0; i < n; i++) {
        a->ms[i] = all[i].m;
        a->ms_acct[i] = all[i].ac;
    }
    a->nms = n;
    for (int i = n; i < total; i++)
        imap_msg_free(&all[i].m);
    free(all);
    a->uni = role;
    a->feed = -1;
    a->fsel = -1;
    a->s_open = a->s_focus = a->found = a->stale = false;
    a->loading = false;
    a->lo_seq = 0;
    a->exists = n;
    a->msel = -1;
    a->mtop = 0;
    a->win.redraw = true;
}

/* ---- what "All Accounts" lacks: the other accounts are asked in the background, one after the other, on a connection of their own ---- */

static bool sender_ok(const struct app *a, int ac);
static bool sender_pass(struct app *a, int ac);
static void bg_advance(struct app *a);

static void bg_stop(struct app *a)
{
    if (a->bon)
        imap_close(&a->bim);
    a->bon = false;
}

static void bg_end(struct app *a)                               /* this account is done (or could not be asked): the next one, once the connection is out of its own callback */
{
    a->bnext = true;
}

static void bg_done_list(struct app *a, const struct imap_msg *m, int n)
{
    mc_list_put(a->bkey, a->bpath, a->bval, m, n);
    if (a->uni == a->brole)
        uni_build(a, a->brole);                                 /* (what it shows now has one account more) */
}

static void on_bg_headers(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)text;
    struct app *a = ud;
    struct imap_msg *m = ok ? calloc((size_t)r->n + 1, sizeof(*m)) : NULL;
    int n = 0;
    for (int i = 0; m && i < r->n; i++)
        if (imap_msg_from(r->line[i], &m[n]))
            n++;
    if (m && n > 1)
        qsort(m, (size_t)n, sizeof(*m), cmp_uid_desc);
    if (m)
        bg_done_list(a, m, n);
    for (int i = 0; i < n; i++)
        imap_msg_free(&m[i]);
    free(m);
    bg_end(a);
}

static void on_bg_select(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)text;
    struct app *a = ud;
    long ex = ok ? imap_reply_exists(r) : -1;
    long v = ok ? imap_reply_code(r, "UIDVALIDITY") : 0;
    a->bval = v > 0 ? (uint32_t)v : 0;
    if (ex < 0) {
        bg_end(a);
    } else if (ex == 0) {
        bg_done_list(a, NULL, 0);
        bg_end(a);
    } else {
        long lo = ex - 59 < 1 ? 1 : ex - 59;
        imap_cmd(&a->bim, on_bg_headers, a, "FETCH %ld:%ld (UID FLAGS INTERNALDATE RFC822.SIZE BODY.PEEK[HEADER.FIELDS (FROM TO SUBJECT DATE MESSAGE-ID REFERENCES IN-REPLY-TO)])", lo, ex);
    }
}

static void on_bg_list(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)text;
    struct app *a = ud;
    struct imap_folder *fo = ok ? calloc((size_t)r->n + 1, sizeof(*fo)) : NULL;
    int n = 0;
    for (int i = 0; fo && i < r->n; i++)
        if (imap_folder_from(r->line[i], &fo[n]))
            n++;
    if (fo)
        folder_roles(fo, n);
    int f = fo ? role_folder(fo, n, a->brole) : -1;
    if (f >= 0) {
        size_t cap = (size_t)n * 620 + 16, at = 0;              /* (what folders_keep writes: the kept folders of an account that is not open) */
        char *buf = malloc(cap);
        for (int i = 0; buf && i < n; i++)
            at += (size_t)snprintf(buf + at, cap - at, "%s\t%s\t%d\t%u\n", fo[i].path, fo[i].name, fo[i].delim, fo[i].attr);
        if (buf)
            mc_body_put(a->bkey, ".folders", 1, 1, buf, at);
        free(buf);
        char q[400];
        snprintf(a->bpath, sizeof(a->bpath), "%s", fo[f].path);
        if (imap_quote(fo[f].path, q, sizeof(q))) {
            a->bstep = 2;
            imap_cmd(&a->bim, on_bg_select, a, "SELECT %s", q);
            free(fo);
            return;
        }
    }
    free(fo);
    bg_end(a);
}

/* The next account that was not asked for this kind of folder: the ones that keep mail here and have a password at hand (the one in use too: it shows only the folder it has open). */
static void bg_advance(struct app *a)
{
    while (++a->bac < a->nacct) {
        int ac = a->bac;
        const struct conf *c = &a->accts[ac];
        if (c->no_cache || c->oauth || (a->bdone[ac] >> a->brole & 1) || !sender_ok(a, ac) || !sender_pass(a, ac) || !a->accts_pass[ac][0])
            continue;
        a->bdone[ac] |= 1u << a->brole;
            cache_key(c, a->bkey, sizeof(a->bkey));
        if (imap_open(&a->bim, c->host, c->port, c->sec, c->user, a->accts_pass[ac])) {
            a->bon = true;
            a->bstep = 0;
            return;
        }
        imap_close(&a->bim);
    }
}

static void bg_start(struct app *a, int role)
{
    bg_stop(a);
    a->bnext = false;
    a->brole = role;
    a->bac = -1;
    bg_advance(a);
}

static void bg_poll(struct app *a)
{
    if (!a->bon)
        return;
    imap_pump(&a->bim);
    if (a->bnext || a->bim.state == IMAP_DEAD) {
        a->bnext = false;
        bg_stop(a);
        bg_advance(a);
    } else if (a->bim.state == IMAP_READY && a->bstep == 0) {
        a->bstep = 1;
        imap_cmd(&a->bim, on_bg_list, a, "LIST \"\" \"*\"");
    }
}

static void uni_select(struct app *a, int role)
{
    uni_build(a, role);
    if (a->nacct >= 2 && role >= 0 && role < UNI_N)
        bg_start(a, role);
}

static void want_set(struct app *a, int acct, uint32_t uid);

/* A row of "All Accounts": its account is switched to and the letter opened in its folder (the way a notice's click does it). */
static void uni_go(struct app *a, int i)
{
    if (i < 0 || i >= a->nms || !a->ms_acct || a->uni < 0)
        return;
    int role = a->uni;
    want_set(a, a->ms_acct[i], a->ms[i].uid);
    a->want_role = role;
}

static void reset_account_data(struct app *a)
{
    explicit_bzero(a->oa_rt, sizeof(a->oa_rt));
    a->oa_silent = false;
    clear_messages(a);
    clear_current(a);
    free(a->fo);
    a->fo = NULL;
    a->nfo = 0;
    a->nfshut = 0;
    a->fsel = -1;
    a->feed = -1;
    a->uni = -1;
    a->exists = 0;
}

static void passcmd_start(struct app *a)
{
    int fd[2];
    if (pipe(fd) < 0)
        return;
    pid_t p = fork();
    if (p < 0) {
        close(fd[0]);
        close(fd[1]);
        return;
    }
    if (p == 0) {
        dup2(fd[1], 1);
        for (int k = 3; k < 256; k++)
            close(k);
        execl("/bin/sh", "sh", "-c", a->cf.pass_cmd, (char *)NULL);
        _exit(127);
    }
    close(fd[1]);
    fcntl(fd[0], F_SETFL, fcntl(fd[0], F_GETFL) | O_NONBLOCK);
    a->pc_pid = p;
    a->pc_fd = fd[0];
    a->pc_len = 0;
    a->phase = PH_PASSCMD;
}

static bool sent_default(const char *host) { return !strcasestr(host, "gmail") && !strcasestr(host, "googlemail"); }

static void smtp_derive_host(const char *imap, char *out, size_t n)
{
    if (!strncasecmp(imap, "imap.", 5))
        snprintf(out, n, "smtp.%s", imap + 5);
    else
        snprintf(out, n, "%s", imap);
}

/* SMTP: the server's name made from the IMAP one ("imap.example.com" -> "smtp.example.com") when nothing is said. */
static void smtp_target(const struct conf *cf, char *host, size_t hn, int *port, enum imap_security *sec)
{
    snprintf(host, hn, "%s", cf->smtp_host);
    int p = cf->smtp_port;
    char *colon = strrchr(host, ':');
    if (colon && colon[1] >= '0' && colon[1] <= '9') {
        p = atoi(colon + 1);
        *colon = 0;
    }
    if (!host[0])
        smtp_derive_host(cf->host, host, hn);
    *sec = cf->smtp_sec >= 0 ? (enum imap_security)cf->smtp_sec : cf->sec == IMAP_PLAIN ? IMAP_PLAIN : IMAP_SSL;
    *port = p ? p : *sec == IMAP_SSL ? 465 : *sec == IMAP_STARTTLS ? 587 : 25;
}

/* ---- the automatic fields of the account card ----
 * The fields of the Outgoing page (server, port, user name, your name, address) and the port of the Incoming page are never empty: each shows what it is
 * made from (the incoming server, the security chosen, the user name) until something else is typed; it is grey then. Emptying a field makes it follow again. */
enum { AF_PORT, AF_SHOST, AF_SPORT, AF_SUSER, AF_FNAME, AF_ADDR, AF_N };

static char *af_buf(struct app *a, int i, size_t *max)
{
    switch (i) {
    case AF_PORT: if (max) *max = sizeof(a->f_port); return a->f_port;
    case AF_SHOST: if (max) *max = sizeof(a->f_shost); return a->f_shost;
    case AF_SPORT: if (max) *max = sizeof(a->f_sport); return a->f_sport;
    case AF_SUSER: if (max) *max = sizeof(a->f_suser); return a->f_suser;
    case AF_FNAME: if (max) *max = sizeof(a->f_fname); return a->f_fname;
    default: if (max) *max = sizeof(a->f_addr); return a->f_addr;
    }
}

static int af_tab(int i) { return i == AF_PORT ? 0 : 1; }
static int af_focus(int i) { static const int F[AF_N] = { 5, 0, 5, 1, 2, 3 }; return F[i]; }

/* The automatic field that card field K of the shown page is, or -1. */
static int af_of(const struct app *a, int k)
{
    for (int i = 0; i < AF_N; i++)
        if (af_tab(i) == a->f_tab && af_focus(i) == k)
            return i;
    return -1;
}

static bool af_own(const struct app *a, int i) { return (a->f_own >> i) & 1; }

/* A value that code (not the keyboard) puts into an automatic field: it is the user's own from then on. */
static void af_set(struct app *a, int i, const char *v)
{
    size_t max;
    char *b = af_buf(a, i, &max);
    snprintf(b, max, "%s", v);
    a->f_auto[i][0] = 0;
    a->f_own |= 1u << i;
}

static int imap_default_port(int sec) { return sec == IMAP_SSL ? 993 : 143; }
static int smtp_default_port(int sec) { return sec == IMAP_SSL ? 465 : sec == IMAP_STARTTLS ? 587 : 25; }
static int card_smtp_sec(const struct app *a) { return a->f_ssec >= 0 ? a->f_ssec : a->f_sec == IMAP_PLAIN ? IMAP_PLAIN : IMAP_SSL; }

/* "Words Like This" from the part of an address before the @ ("jaan.tamm@x" -> "Jaan Tamm"); empty when it is not made of letters. */
static void guess_name(const char *user, char *out, size_t n)
{
    size_t o = 0;
    bool word = true;
    for (const char *p = user; *p && *p != '@' && o + 2 < n; p++) {
        if (*p == '.' || *p == '_' || *p == '-') {
            if (o && out[o - 1] != ' ')
                out[o++] = ' ';
            word = true;
        } else if (isalpha((unsigned char)*p) || (unsigned char)*p >= 0x80) {
            out[o++] = word ? (char)toupper((unsigned char)*p) : *p;
            word = false;
        } else {
            o = 0;
            break;
        }
    }
    while (o && out[o - 1] == ' ')
        o--;
    out[o] = 0;
}

/* user@domain for a user name that is not an address: the domain of the incoming server without its imap. / mail. in front. */
static void guess_address(const char *user, const char *host, char *out, size_t n)
{
    out[0] = 0;
    if (strchr(user, '@')) {
        snprintf(out, n, "%s", user);
        return;
    }
    if (!user[0] || !strchr(host, '.') || strspn(host, "0123456789.") == strlen(host))
        return;
    if (!strncasecmp(host, "imap.", 5) || !strncasecmp(host, "mail.", 5) || !strncasecmp(host, "pop.", 4))
        host += strcspn(host, ".") + 1;
    snprintf(out, n, "%.100s@%.100s", user, host);
}

static bool trailing_port(const char *s, int *port)
{
    const char *c = strrchr(s, ':');
    if (!c || !c[1] || strspn(c + 1, "0123456789") != strlen(c + 1))
        return false;
    *port = atoi(c + 1);
    return true;
}

/* "host:port" typed in a server field goes to the host and the port field (not while the host is being typed: its digits would go astray). */
static void card_split(struct app *a, bool force)
{
    int p;
    if ((force || !(a->f_tab == 0 && a->f_focus == 2)) && trailing_port(a->f_host, &p)) {
        *strrchr(a->f_host, ':') = 0;
        snprintf(a->f_port, sizeof(a->f_port), "%d", p);
    }
    if ((force || !(a->f_tab == 1 && a->f_focus == 0)) && trailing_port(a->f_shost, &p)) {
        *strrchr(a->f_shost, ':') = 0;
        snprintf(a->f_sport, sizeof(a->f_sport), "%d", p);
    }
}

static void card_auto(struct app *a)
{
    char host[220], want[AF_N][220];
    snprintf(host, sizeof(host), "%s", a->f_host);
    if (strrchr(host, ':') && strspn(strrchr(host, ':') + 1, "0123456789") == strlen(strrchr(host, ':') + 1))
        *strrchr(host, ':') = 0;
    snprintf(want[AF_PORT], sizeof(want[0]), "%d", imap_default_port(a->f_sec));
    smtp_derive_host(host, want[AF_SHOST], sizeof(want[0]));
    snprintf(want[AF_SPORT], sizeof(want[0]), "%d", smtp_default_port(card_smtp_sec(a)));
    snprintf(want[AF_SUSER], sizeof(want[0]), "%s", a->f_user);
    guess_name(a->f_user, want[AF_FNAME], sizeof(want[0]));
    guess_address(a->f_user, host, want[AF_ADDR], sizeof(want[0]));
    for (int i = 0; i < AF_N; i++) {
        size_t max;
        char *b = af_buf(a, i, &max);
        if (strcmp(b, a->f_auto[i])) {                          /* changed by someone else than this function: typed, or put there by the code */
            if (b[0])
                a->f_own |= 1u << i;
            else
                a->f_own &= ~(1u << i);
        }
        if (af_own(a, i))
            continue;
        bool editing = af_tab(i) == a->f_tab && af_focus(i) == a->f_focus && a->prompt == P_ACCOUNT;
        if (editing && !b[0])                                   /* emptied to type another: it is filled in when the caret leaves */
            continue;
        if (strcmp(b, want[i]))
            snprintf(b, max, "%.*s", (int)max - 1, want[i]);
        snprintf(a->f_auto[i], sizeof(a->f_auto[i]), "%.219s", want[i]);
    }
}

/* One of the security buttons of the shown page. A usual port goes with it, also one that was saved with the account; a port of one's own stays. */
static void card_set_sec(struct app *a, int s)
{
    if (a->f_tab == 0)
        a->f_sec = s;
    else
        a->f_ssec = s;
    int i = a->f_tab == 0 ? AF_PORT : AF_SPORT;
    char *b = af_buf(a, i, NULL);
    bool usual = a->f_tab == 0 ? !strcmp(b, "993") || !strcmp(b, "143") : !strcmp(b, "465") || !strcmp(b, "587") || !strcmp(b, "25");
    if (usual) {
        a->f_own &= ~(1u << i);
        snprintf(a->f_auto[i], sizeof(a->f_auto[i]), "%s", b);
    }
    card_auto(a);
}

/* The caret comes to field K of the shown page: an automatic value is selected, so that typing replaces it. */
static void card_focus_enter(struct app *a)
{
    int i = a->f_tab < 2 ? af_of(a, a->f_focus) : -1;
    if (i >= 0 && !af_own(a, i) && *af_buf(a, i, NULL))
        wltext_select_all(af_buf(a, i, NULL));
}

static bool port_text_ok(const char *s)
{
    return s[0] && strspn(s, "0123456789") == strlen(s) && atoi(s) >= 1 && atoi(s) <= 65535;
}

static uint64_t hash_of(const char *const *t, size_t nt, const int *n, size_t nn)
{
    uint64_t h = 1469598103934665603u;
    for (size_t i = 0; i < nt; i++)
        for (const char *q = t[i];; q++) {
            h = (h ^ (unsigned char)*q) * 1099511628211u;
            if (!*q)
                break;
        }
    for (size_t i = 0; i < nn; i++)
        h = (h ^ (uint64_t)(n[i] + 2)) * 1099511628211u;
    return h;
}

/* What a new connection is made with: saved only with Save (a half typed server must never be sent the kept password). */
static uint64_t card_hard(struct app *a)
{
    const char *t[] = { a->f_host, af_own(a, AF_PORT) ? a->f_port : "", a->f_user, a->f_pass };
    const int n[] = { a->f_sec, a->f_remember };
    return hash_of(t, LM_ARRAY_LEN(t), n, LM_ARRAY_LEN(n));
}

/* What saves by itself: of the automatic fields only a value of the user's own counts. */
#define OWN(i, buf) (af_own(a, i) ? (buf) : "")
static uint64_t card_soft(struct app *a)
{
    const char *t[] = { a->f_name, OWN(AF_SHOST, a->f_shost), OWN(AF_SPORT, a->f_sport), OWN(AF_SUSER, a->f_suser), OWN(AF_FNAME, a->f_fname),
                        OWN(AF_ADDR, a->f_addr), wlarea_text(&a->f_sig) };
    const int n[] = { a->f_ssec, a->f_sent, a->f_tag };
    return hash_of(t, LM_ARRAY_LEN(t), n, LM_ARRAY_LEN(n));
}
#undef OWN

static uint64_t card_buttons(const struct app *a)
{
    const int n[] = { a->f_ssec, a->f_sent, a->f_tag };
    return hash_of(NULL, 0, n, LM_ARRAY_LEN(n));
}

static void open_account_card(struct app *a, bool for_edit)
{
    snprintf(a->f_name, sizeof(a->f_name), "%s", a->cf.acct);
    snprintf(a->f_host, sizeof(a->f_host), "%s", a->cf.host);
    a->f_port[0] = 0;                                           /* (the usual port is the automatic one) */
    if (a->cf.host[0] && a->cf.port && !((a->cf.sec == IMAP_SSL && a->cf.port == 993) || (a->cf.sec != IMAP_SSL && a->cf.port == 143)))
        snprintf(a->f_port, sizeof(a->f_port), "%d", a->cf.port);
    memset(a->f_auto, 0, sizeof(a->f_auto));
    a->f_own = 0;
    snprintf(a->f_user, sizeof(a->f_user), "%s", a->cf.user);
    a->f_pass[0] = 0;
    a->f_sec = (int)a->cf.sec;
    a->f_remember = a->pass_file;
    a->f_new = a->nacct == 0;
    a->f_rm_ask = false;
    a->f_focus = a->cf.host[0] && !for_edit ? 1 : 0;
    a->f_tab = 0;
    a->f_err[0] = 0;
    snprintf(a->f_shost, sizeof(a->f_shost), "%s", a->cf.smtp_host);
    a->f_sport[0] = 0;
    if (a->cf.smtp_port)
        snprintf(a->f_sport, sizeof(a->f_sport), "%d", a->cf.smtp_port);
    snprintf(a->f_suser, sizeof(a->f_suser), "%s", a->cf.smtp_user);
    snprintf(a->f_fname, sizeof(a->f_fname), "%s", a->cf.name);
    snprintf(a->f_addr, sizeof(a->f_addr), "%s", a->cf.address);
    a->f_ssec = a->cf.smtp_sec;
    a->f_sent = a->cf.save_sent;
    a->f_tag = a->cf.tag;
    wlarea_set(&a->f_sig, a->cf.sig);
    a->f_sig.cur = 0;
    a->prompt = P_ACCOUNT;
    wltext_end(a->f_user);
    wltext_end(a->f_host);
    card_split(a, true);
    card_auto(a);
    a->f_snap = card_hard(a);
    a->f_soft = card_soft(a);
    a->f_clicked = card_buttons(a);
    a->f_blur = a->f_tab * 16 + a->f_focus;
    a->f_leave = 0;
    mailauto_cancel(&a->au);
    a->win.redraw = true;
}

/* The card for one more account: empty, the name first. */
static void new_account_card(struct app *a)
{
    if (a->nacct >= MAXACC) {
        say(a, tr("There are %d accounts already"), MAXACC);
        return;
    }
    open_account_card(a, true);
    a->f_name[0] = a->f_host[0] = a->f_user[0] = 0;
    a->f_shost[0] = a->f_suser[0] = a->f_fname[0] = a->f_addr[0] = a->f_port[0] = a->f_sport[0] = 0;
    memset(a->f_auto, 0, sizeof(a->f_auto));
    a->f_own = 0;
    a->f_ssec = a->f_sent = -1;
    a->f_tag = 0;
    a->f_sec = 0;
    a->f_remember = false;
    a->f_new = true;
    wlarea_set(&a->f_sig, "");
    a->f_focus = 0;                     /* (the address) */
    a->f_gmail = a->f_outlook = a->f_google = false;
    a->prompt = P_ADD;                  /* the simple card; "By hand" or a failed looking goes to the whole one */
}

/* An unused name for an account ("Work", "Work 2" ...), and the part of its password file's name. */
static void unique_name(const struct app *a, char *name, size_t n, int skip)
{
    char base[80];
    snprintf(base, sizeof(base), "%s", name);
    for (int k = 2;; k++) {
        bool used = false;
        for (int i = 0; i < a->nacct; i++)
            if (i != skip && !strcmp(a->accts[i].acct, name))
                used = true;
        if (!used)
            return;
        snprintf(name, n, "%.60s %d", base, k);
    }
}

static void make_id(const struct app *a, struct conf *c)
{
    char id[40];
    size_t o = 0;
    for (const char *p = c->acct; *p && o < 24; p++)
        id[o++] = isalnum((unsigned char)*p) || *p == '-' || *p == '_' ? *p : '_';
    id[o] = 0;
    if (!o)
        strcpy(id, "acct");
    char t[40];
    snprintf(t, sizeof(t), "%s", id);
    for (int k = 2;; k++) {
        bool used = false;
        for (int i = 0; i < a->nacct; i++)
            if (!strcmp(a->accts[i].id, t))
                used = true;
        if (!used)
            break;
        snprintf(t, sizeof(t), "%.24s-%d", id, k);
    }
    snprintf(c->id, sizeof(c->id), "%s", t);
}

static void begin_account(struct app *a);
static void oauth_begin(struct app *a);
static void oauth_rt_forget(const struct app *a);

/* The sending side, the name of the sender, the colour and the signature of the card into the account. What follows by itself is not written (the account
 * then follows too); a server and a port of the user's own are written as host:port. */
static void card_put(struct app *a)
{
    a->cf.smtp_port = 0;
    if (af_own(a, AF_SHOST) && af_own(a, AF_SPORT))
        snprintf(a->cf.smtp_host, sizeof(a->cf.smtp_host), "%.200s:%s", a->f_shost, a->f_sport);
    else if (af_own(a, AF_SHOST))
        snprintf(a->cf.smtp_host, sizeof(a->cf.smtp_host), "%s", a->f_shost);
    else {
        a->cf.smtp_host[0] = 0;
        a->cf.smtp_port = af_own(a, AF_SPORT) ? atoi(a->f_sport) : 0;
    }
    snprintf(a->cf.smtp_user, sizeof(a->cf.smtp_user), "%s", af_own(a, AF_SUSER) ? a->f_suser : "");
    snprintf(a->cf.name, sizeof(a->cf.name), "%s", a->f_fname);
    snprintf(a->cf.address, sizeof(a->cf.address), "%s", af_own(a, AF_ADDR) || !strchr(a->cf.user, '@') ? a->f_addr : "");
    a->cf.smtp_sec = a->f_ssec;
    a->cf.save_sent = a->f_sent;
    a->cf.tag = a->f_tag;
    snprintf(a->cf.sig, sizeof(a->cf.sig), "%.*s", SIG_MAX, wlarea_text(&a->f_sig));
}

/* Saves what needs no new connection, if it was changed. False: something of it cannot be saved as it is (it is said on the card when `say_why`). */
static bool card_autosave(struct app *a, bool say_why)
{
    if (a->prompt != P_ACCOUNT || a->f_new || !a->nacct || !a->cf.host[0])
        return true;
    card_split(a, say_why);
    card_auto(a);
    uint64_t h = card_soft(a);
    if (h == a->f_soft)
        return true;
    const char *bad = strpbrk(a->f_name, "[]\r\n") ? tr("The account name cannot hold [ or ]")
                    : strpbrk(a->f_shost, " \t/\"'") ? tr("That is not a server name")
                    : af_own(a, AF_SPORT) && !port_text_ok(a->f_sport) ? tr("A port is a number from 1 to 65535")
                    : a->f_addr[0] && af_own(a, AF_ADDR) && (!strchr(a->f_addr, '@') || strpbrk(a->f_addr, " \t<>,")) ? tr("That is not an e-mail address") : NULL;
    if (bad) {
        if (say_why)
            snprintf(a->f_err, sizeof(a->f_err), "%s", bad);
        return false;
    }
    card_put(a);
    char nm[80];
    snprintf(nm, sizeof(nm), "%.79s", a->f_name[0] ? a->f_name : a->cf.user);
    if (strcmp(nm, a->cf.acct)) {
        unique_name(a, nm, sizeof(nm), a->acur);
        snprintf(a->cf.acct, sizeof(a->cf.acct), "%s", nm);
        snprintf(a->last, sizeof(a->last), "%s", nm);
    }
    if (!conf_save(a)) {
        snprintf(a->f_err, sizeof(a->f_err), tr("The account could not be saved"));
        return false;
    }
    a->f_soft = h;
    say(a, tr("Saved"));
    a->win.redraw = true;
    return true;
}

/* Called at every turn of the loop: the caret has left a field or a button of the card was pressed. */
static void card_tick(struct app *a)
{
    if (a->prompt != P_ACCOUNT)
        return;
    int at = a->f_tab * 16 + a->f_focus;
    uint64_t b = card_buttons(a);
    if (at == a->f_blur && b == a->f_clicked)
        return;
    a->f_blur = at;
    a->f_clicked = b;
    card_autosave(a, false);
}

/* Close (the button, Escape): what saves by itself is saved; changed incoming settings are asked about once. */
static void card_close(struct app *a)
{
    bool exists = !a->f_new && a->nacct && a->cf.host[0];
    if (exists && a->f_leave != -1) {
        if (!card_autosave(a, true)) {
            a->f_leave = -1;
            a->win.redraw = true;
            return;
        }
        if (card_hard(a) != a->f_snap) {
            a->f_leave = -1;
            snprintf(a->f_err, sizeof(a->f_err), tr("The server settings are not saved. Press Save, or close again to leave them."));
            a->win.redraw = true;
            return;
        }
    }
    mailauto_cancel(&a->au);
    a->prompt = P_NONE;
}

static void account_connect(struct app *a)
{
    card_split(a, true);
    card_auto(a);
    char host[220];
    snprintf(host, sizeof(host), "%s", a->f_host);
    int port = 0;
    if (!a->f_user[0] || strpbrk(host, " \t/\"'") || strpbrk(a->f_name, "[]\r\n")) {
        a->f_tab = 0;
        snprintf(a->f_err, sizeof(a->f_err), "%s", strpbrk(a->f_name, "[]") ? tr("The account name cannot hold [ or ]") : !a->f_user[0] ? tr("Type your e-mail address") : tr("That is not a server name"));
        return;
    }
    if (!host[0]) {                                             /* no server named: look for it */
        a->f_tab = 0;
        if (a->au.pid)
            return;
        if (!a->f_pass[0]) {
            a->f_focus = 1;
            snprintf(a->f_err, sizeof(a->f_err), tr("Type the password"));
        } else if (mailauto_start(&a->au, a->f_user)) {
            snprintf(a->f_err, sizeof(a->f_err), tr("Looking for the servers..."));
        } else {
            a->f_focus = 2;
            snprintf(a->f_err, sizeof(a->f_err), tr("Type the server (it is found only from a whole e-mail address)"));
        }
        return;
    }
    mailauto_cancel(&a->au);
    if (!port_text_ok(a->f_port)) {
        a->f_tab = 0;
        a->f_focus = 5;
        snprintf(a->f_err, sizeof(a->f_err), tr("A port is a number from 1 to 65535"));
        return;
    }
    port = atoi(a->f_port);
    if (strpbrk(a->f_shost, " \t/\"'") || !port_text_ok(a->f_sport) || (a->f_addr[0] && (!strchr(a->f_addr, '@') || strpbrk(a->f_addr, " \t<>,")))) {
        a->f_tab = 1;
        a->f_focus = strpbrk(a->f_shost, " \t/\"'") ? 0 : !port_text_ok(a->f_sport) ? 5 : 3;
        snprintf(a->f_err, sizeof(a->f_err), "%s", a->f_focus == 0 ? tr("That is not a server name") : a->f_focus == 5 ? tr("A port is a number from 1 to 65535") : tr("That is not an e-mail address"));
        return;
    }
    bool changed = a->f_new || strcmp(host, a->cf.host) || strcmp(a->f_user, a->cf.user) || a->f_sec != (int)a->cf.sec;
    bool oa = a->f_outlook || a->f_google || (a->cf.oauth && !a->f_new);      /* a Microsoft or Google sign-in account: there is no password */
    if (!a->f_pass[0] && !oa) {                                        /* nothing typed: the session's or the remembered one, when the account is the same */
        if (changed) {
            a->f_tab = 0;
            a->f_focus = 1;
            snprintf(a->f_err, sizeof(a->f_err), tr("Type the password"));
            return;
        }
        if (a->accts_pass[a->acur][0]) {
            snprintf(a->f_pass, sizeof(a->f_pass), "%s", a->accts_pass[a->acur]);
        } else if (!(a->pass_file && pass_load(a, a->f_pass, sizeof(a->f_pass))) && !a->cf.pass_cmd[0]) {
            a->f_tab = 0;                                       /* (with pass-cmd the command is run again below) */
            a->f_focus = 1;
            snprintf(a->f_err, sizeof(a->f_err), tr("Type the password"));
            return;
        }
    }
    if (a->f_new) {                                             /* a new account: the one in use is put away first */
        if (a->nacct >= MAXACC)
            return;
        if (a->nacct)
            a->accts[a->acur] = a->cf;
        if (a->phase == PH_CONNECTING || a->phase == PH_ONLINE)
            imap_close(&a->im);
        a->acc_shut = false;
        a->ftop = 0;
        reset_account_data(a);
        conf_defaults(&a->cf);
        a->acur = a->nacct++;
        a->pass_file = false;
        a->cf.id[0] = 0;
        a->cf.acct[0] = 0;
    }
    char nm[80];
    snprintf(nm, sizeof(nm), "%.79s", a->f_name[0] ? a->f_name : a->f_user);
    unique_name(a, nm, sizeof(nm), a->acur);
    snprintf(a->cf.acct, sizeof(a->cf.acct), "%s", nm);
    if (a->f_new && a->acur > 0)                                 /* (the first account of an older file keeps the plain file name) */
        make_id(a, &a->cf);
    snprintf(a->cf.host, sizeof(a->cf.host), "%s", host);
    snprintf(a->cf.user, sizeof(a->cf.user), "%s", a->f_user);
    a->cf.sec = (enum imap_security)a->f_sec;
    a->cf.port = port ? port : a->cf.sec == IMAP_SSL ? 993 : 143;
    card_put(a);
    if (changed)
        a->cf.pass_cmd[0] = 0;
    if (oa) {
        if (a->f_outlook) {
            a->cf.oauth = true;
            a->cf.oauth_google = false;
            a->cf.oauth_secret[0] = 0;
            snprintf(a->cf.oauth_client, sizeof(a->cf.oauth_client), "%.95s", a->f_pass);
            a->cf.oauth_tenant[0] = 0;
        } else if (a->f_google) {
            char id[96] = "", sec[100] = "";
            sscanf(a->f_pass, "%95s %99s", id, sec);
            a->cf.oauth = true;
            a->cf.oauth_google = true;
            snprintf(a->cf.oauth_client, sizeof(a->cf.oauth_client), "%s", id);
            snprintf(a->cf.oauth_secret, sizeof(a->cf.oauth_secret), "%s", sec);
            a->cf.oauth_tenant[0] = 0;
            explicit_bzero(sec, sizeof(sec));
        }
        explicit_bzero(a->f_pass, sizeof(a->f_pass));
        a->oa_remember = a->f_remember;
        if (!a->f_remember)
            oauth_rt_forget(a);
        a->pend_save = false;
    } else if (a->f_remember) {                                 /* kept when the login has worked (a wrong one is not kept) */
        snprintf(a->pend_pass, sizeof(a->pend_pass), "%.255s", a->f_pass);
        a->pend_save = true;
    } else {
        pass_forget(a);
        a->pend_save = false;
    }
    snprintf(a->last, sizeof(a->last), "%s", a->cf.acct);
    if (!conf_save(a))
        say(a, tr("The account could not be saved"));
    a->prompt = P_NONE;
    reset_account_data(a);
    if (oa) {
        oauth_begin(a);
    } else if (a->f_pass[0]) {
        start_connect(a);
    } else {                                                    /* only pass-cmd can say */
        if (a->phase == PH_CONNECTING || a->phase == PH_ONLINE)
            imap_close(&a->im);
        a->phase = PH_NEW;
        a->gen++;
        passcmd_start(a);
    }
}

/* The looking has ended: the card is filled in and, when the answer can be trusted, used at once. */
static void detect_poll(struct app *a)
{
    if (!a->au.pid)
        return;
    if (a->prompt != P_ACCOUNT && a->prompt != P_ADD) {
        mailauto_cancel(&a->au);
        return;
    }
    struct mail_found f;
    int r = mailauto_poll(&a->au, &f);
    if (r == MAILAUTO_RUNNING)
        return;
    a->win.redraw = true;
    if (r != MAILAUTO_FOUND) {
        a->prompt = P_ACCOUNT;                                  /* by hand, with what was typed */
        a->f_tab = 0;
        a->f_focus = 2;
        snprintf(a->f_err, sizeof(a->f_err), tr("The servers were not found: type the incoming server"));
        return;
    }
    card_auto(a);                                               /* (what is the user's own and what is not) */
    snprintf(a->f_host, sizeof(a->f_host), "%.200s", f.imap_host);
    a->f_sec = (int)f.imap_sec;
    if (f.imap_port != imap_default_port(a->f_sec)) {
        char pn[8];
        snprintf(pn, sizeof(pn), "%d", f.imap_port);
        af_set(a, AF_PORT, pn);
    } else {
        a->f_port[0] = 0;
        a->f_own &= ~(1u << AF_PORT);
    }
    if (f.smtp_host[0] && !af_own(a, AF_SHOST)) {
        a->f_ssec = (int)f.smtp_sec;
        af_set(a, AF_SHOST, f.smtp_host);
        if (f.smtp_port != smtp_default_port(a->f_ssec)) {
            char pn[8];
            snprintf(pn, sizeof(pn), "%d", f.smtp_port);
            af_set(a, AF_SPORT, pn);
        } else {
            a->f_sport[0] = 0;
            a->f_own &= ~(1u << AF_SPORT);
        }
    }
    char *at = strrchr(a->f_user, '@');
    if (at) {
        if (f.user_local || !af_own(a, AF_ADDR))
            af_set(a, AF_ADDR, a->f_user);                      /* (the login is then the part before the @: the address has to be written down) */
        if (!a->f_name[0])
            snprintf(a->f_name, sizeof(a->f_name), "%.79s", a->f_user);
        if (f.user_local)
            *at = 0;
    }
    if (strstr(f.imap_host, "gmail.com")) {                     /* (Google shows its app passwords in groups) */
        size_t o = 0;
        for (size_t i = 0; a->f_pass[i]; i++)
            if (a->f_pass[i] != ' ')
                a->f_pass[o++] = a->f_pass[i];
        a->f_pass[o] = 0;
    }
    a->f_err[0] = 0;
    wltext_end(a->f_user);
    if (f.trusted) {
        account_connect(a);
        return;
    }
    a->prompt = P_ACCOUNT;                                      /* (show what was found before the password goes there) */
    a->f_tab = 0;
    snprintf(a->f_err, sizeof(a->f_err), tr("Found %.90s - press %s if that is your server"), f.imap_host, a->f_new ? tr("Add") : tr("Save"));
}

/* Going to another account: the connection of this one ends, the other's password is the remembered one of the session, its file, its command, or asked. */
static void switch_account(struct app *a, int i)
{
    if (i < 0 || i >= a->nacct || a->sending)
        return;
    if (i == a->acur && (a->phase == PH_CONNECTING || a->phase == PH_ONLINE))
        return;
    a->accts[a->acur] = a->cf;
    if (a->phase == PH_CONNECTING || a->phase == PH_ONLINE)
        imap_close(&a->im);
    if (a->phase == PH_PASSCMD && a->pc_pid > 0) {
        kill(a->pc_pid, SIGTERM);
        waitpid(a->pc_pid, NULL, 0);
        close(a->pc_fd);
        a->pc_pid = 0;
        a->pc_fd = -1;
        explicit_bzero(a->pc_buf, sizeof(a->pc_buf));
    }
    a->loading = a->loading_body = false;
    reset_account_data(a);
    a->acur = i;
    a->acc_shut = false;
    a->ftop = 0;
    a->cf = a->accts[i];
    a->gen++;
    snprintf(a->last, sizeof(a->last), "%s", a->cf.acct);
    conf_save(a);
    begin_account(a);
}

static void account_remove(struct app *a)
{
    if (!a->nacct)
        return;
    pass_forget(a);
    char key[500];
    cache_key(&a->cf, key, sizeof(key));
    mc_forget(key);
    explicit_bzero(a->accts_pass[a->acur], sizeof(a->accts_pass[a->acur]));
    if (a->phase == PH_CONNECTING || a->phase == PH_ONLINE)
        imap_close(&a->im);
    a->loading = a->loading_body = false;
    reset_account_data(a);
    bg_stop(a);                                                 /* (the numbers of the accounts change) */
    memset(a->bdone, 0, sizeof(a->bdone));
    for (int i = a->acur; i + 1 < a->nacct; i++) {
        a->accts[i] = a->accts[i + 1];
        memcpy(a->accts_pass[i], a->accts_pass[i + 1], sizeof(a->accts_pass[i]));
    }
    explicit_bzero(a->accts_pass[a->nacct - 1], sizeof(a->accts_pass[0]));
    a->nacct--;
    a->gen++;
    a->prompt = P_NONE;
    if (a->acur >= a->nacct)
        a->acur = a->nacct ? a->nacct - 1 : 0;
    if (a->nacct)
        a->cf = a->accts[a->acur];
    else
        conf_defaults(&a->cf);
    a->last[0] = 0;
    if (a->nacct)
        snprintf(a->last, sizeof(a->last), "%s", a->cf.acct);
    conf_save(a);
    begin_account(a);
}

/* What the account in use does at its start: ask nothing when it can be done without (the session's password, the command, the file), else the card. */
static void begin_account(struct app *a)
{
    a->fail[0] = 0;
    a->pend_save = false;
    explicit_bzero(a->pend_pass, sizeof(a->pend_pass));
    a->prompt = P_NONE;
    char path[PATH_MAX];
    pass_path(a, path, sizeof(path));
    a->pass_file = a->cf.host[0] && access(path, F_OK) == 0;
    if (!a->cf.host[0]) {                                       /* no account yet */
        a->phase = PH_NEW;
        if (a->nacct)
            open_account_card(a, true);
        else
            new_account_card(a);
    } else if (a->cf.oauth) {                                   /* (the token of the session may have run out: always a new one) */
        oauth_begin(a);
    } else if (a->accts_pass[a->acur][0]) {
        snprintf(a->f_pass, sizeof(a->f_pass), "%s", a->accts_pass[a->acur]);
        start_connect(a);
    } else if (a->cf.pass_cmd[0]) {
        passcmd_start(a);
    } else if (a->pass_file && pass_load(a, a->f_pass, sizeof(a->f_pass))) {
        start_connect(a);
    } else {
        a->phase = PH_NEW;
        open_account_card(a, false);
        if (a->pass_file && a->fail[0]) {                       /* the file is there but not usable (its permissions) */
            say(a, "%s", a->fail);
            a->fail[0] = 0;
        }
    }
}

/* ================================================================ drawing ================================================================ */

struct lay {
    int fx, fw, lx, lw, rx, rw, y0, y1;
};

static void layout(const struct app *a, struct lay *L)
{
    int bw = a->win.bw, bh = a->win.bh;
    L->y0 = PAD;
    L->y1 = bh - STAT_H - PAD;
    L->fx = WLRAIL_W + PAD;
    int fw = a->fw ? a->fw : bw >= 1000 ? 200 : bw >= 800 ? 160 : 130;
    int lw = a->lw ? a->lw : bw >= 1000 ? 370 : bw >= 800 ? 300 : 250;
    fw = LM_MAX(100, LM_MIN(fw, 420));
    lw = LM_MAX(200, LM_MIN(lw, 800));
    int room = bw - WLRAIL_W - 4 * PAD - 200;                   /* the reading part keeps 200 */
    if (fw + lw > room) {
        lw = LM_MAX(200, room - fw);
        if (fw + lw > room)
            fw = LM_MAX(100, room - lw);
    }
    L->fw = fw;
    L->lx = L->fx + L->fw + PAD;
    L->lw = lw;
    L->rx = L->lx + L->lw + PAD;
    L->rw = bw - L->rx - PAD;
    if (L->rw < 200)
        L->rw = 200;
}

/* The gap between two parts the pointer is on (0, 1), -1 none: a bit wider than the gap, so it is easy to take. */
static int split_at(const struct lay *L, double x, double y)
{
    if (y < L->y0 || y >= L->y1)
        return -1;
    if (x >= L->fx + L->fw - 2 && x < L->lx + 2)
        return 0;
    if (x >= L->lx + L->lw - 2 && x < L->rx + 2)
        return 1;
    return -1;
}

static void sbar_list(struct app *a, const struct lay *L, struct wlsbar *s)
{
    rows_build(a);
    int vis = LM_MAX(1, (L->y1 - L->y0 - HEAD_H - 4) / ROW_H);
    *s = (struct wlsbar){ L->lx + L->lw - wlsbar_w(), L->y0 + HEAD_H, wlsbar_w(), L->y1 - L->y0 - HEAD_H, a->nrows + (a->lo_seq > 1 ? 1 : 0), vis, a->mtop };
}

/* "News" is a box of its own at the bottom of the folder column: its heading stays, its feeds scroll; at most half of the column. */
static struct box news_box(const struct app *a, const struct lay *L)
{
    int most = LM_MAX(2, (L->y1 - L->y0) / 2 / FROW_H), rows = LM_MIN(1 + news_n(a), most);
    int h = rows * FROW_H + 8;
    return (struct box){ L->fx, L->y1 - h, L->fw, h };
}

static int folders_end(const struct app *a, const struct lay *L) { return news_box(a, L).y - PAD; }

static int news_vis(const struct app *a, const struct lay *L) { return (news_box(a, L).h - 8) / FROW_H - 1; }     /* feed rows under the heading */

/* Where row i of the column is (folders, then nfo = the News heading, then the feeds); -1 = scrolled out. */
/* The folder pane is an accordion: a header for every account, the folders under the one in use, then "Add account...". `p` counts these rows. */
static int acc_folders(const struct app *a) { return a->acc_shut || !a->nacct ? 0 : folder_rows(a); }
static int acc_all(const struct app *a) { return a->nacct >= 2 ? 1 + (a->uni_open ? UNI_N : 0) : 0; }      /* "All accounts": a header and, unfolded, its folders, over the accounts */
static int acc_rows(const struct app *a) { return acc_all(a) + a->nacct + acc_folders(a); }

static int acc_pos_y(const struct app *a, const struct lay *L, int p)
{
    int y = L->y0 + 4 + (p - a->ftop) * FROW_H;
    return p >= a->ftop && y + FROW_H <= folders_end(a, L) ? y : -1;
}

/* The header of account `k` (nacct: the row "Add account..."), -1 when it is scrolled away. */
static int acc_y(const struct app *a, const struct lay *L, int k) { return acc_pos_y(a, L, acc_all(a) + (k <= a->acur ? k : k + acc_folders(a))); }

#define ACC_ALL (-2)
static int all_y(const struct app *a, const struct lay *L) { return a->nacct >= 2 ? acc_pos_y(a, L, 0) : -1; }

static int acc_at(const struct app *a, const struct lay *L, double x, double y)
{
    if (x < L->fx || x >= L->fx + L->fw - 2)
        return -1;
    int ay = all_y(a, L);
    if (ay >= 0 && y >= ay && y < ay + FROW_H)
        return ACC_ALL;
    for (int r = 0; r < UNI_N && a->nacct >= 2 && a->uni_open; r++) {
        int ry = acc_pos_y(a, L, 1 + r);
        if (ry >= 0 && y >= ry && y < ry + FROW_H)
            return ACC_ALL - 1 - r;
    }
    for (int k = 0; k < a->nacct; k++) {
        int ry = acc_y(a, L, k);
        if (ry >= 0 && y >= ry && y < ry + FROW_H)
            return k;
    }
    return -1;
}

/* The rows of the News box under its heading: the feeds that are in no group, then a heading for every group and (unless it is folded) its feeds and the groups inside it
   ("Outer/Inner" is a group in a group).
   out[k] >= 0 is a feed; < 0 a heading: -(index of the group's first feed * 8 + how deep it is, 0 = in no group) - 1. */
#define NEWS_MAX (2 * FD_MAX_FEEDS)

static bool group_shut(const struct app *a, const char *g)
{
    for (int k = 0; k < a->ngshut; k++)
        if (!strcmp(a->gshut[k], g))
            return true;
    return false;
}

static bool in_group(const char *g, const char *p)           /* the group p, or one inside it ("" = any group) */
{
    size_t n = strlen(p);
    return !n ? g[0] != 0 : !strncmp(g, p, n) && (g[n] == 0 || g[n] == '/');
}

static int head_feed(int e) { return (-e - 1) / 8; }
static int head_depth(int e) { return (-e - 1) % 8; }

/* The path of a heading ("Outer/Inner") and the name it shows ("Inner"). */
static void head_path(const struct app *a, int e, char *path, size_t pn, const char **name)
{
    const char *g = a->feeds.f[head_feed(e)].group;
    int d = head_depth(e), k = 0;
    size_t len = 0;
    for (; g[len] && k <= d; len++)
        if (g[len] == '/' && k++ == d)
            break;
    if (g[len] == '/')
        k = d + 1;
    snprintf(path, pn, "%.*s", (int)len, g);
    const char *sl = strrchr(path, '/');
    *name = sl ? sl + 1 : path;
}

static int news_level(const struct app *a, const char *p, int depth, int *out, int n)
{
    size_t pl = strlen(p);
    for (int j = 0; j < a->feeds.n && n < NEWS_MAX; j++)
        if (!strcmp(a->feeds.f[j].group, p))
            out[n++] = j;
    for (int i = 0; i < a->feeds.n && depth < 7 && n < NEWS_MAX - 1; i++) {
        const char *g = a->feeds.f[i].group;
        if (!in_group(g, p) || !strcmp(g, p))
            continue;
        const char *rest = g + (pl ? pl + 1 : 0);
        char child[160];
        snprintf(child, sizeof(child), "%.*s%s%.*s", (int)pl, p, pl ? "/" : "", (int)strcspn(rest, "/"), rest);
        bool seen = false;
        for (int j = 0; j < i && !seen; j++)
            seen = in_group(a->feeds.f[j].group, child);
        if (seen)
            continue;
        out[n++] = -(i * 8 + depth) - 1;
        if (!group_shut(a, child))
            n = news_level(a, child, depth + 1, out, n);
    }
    return n;
}

static int news_list(const struct app *a, int *out)
{
    return news_level(a, "", 0, out, 0);                         /* (the feeds in no group come first) */
}

static int news_n(const struct app *a)
{
    int l[NEWS_MAX];
    return news_list(a, l);
}

static int frow_y(const struct app *a, const struct lay *L, int i)
{
    if (i < a->nfo) {
        int r = folder_row(a, i);
        return r >= 0 && r < acc_folders(a) ? acc_pos_y(a, L, acc_all(a) + a->acur + 1 + r) : -1;
    }
    struct box b = news_box(a, L);
    int k = i - a->nfo - 1;
    if (k < 0)
        return b.y + 4;
    return k >= a->ntop && k < a->ntop + news_vis(a, L) && k < news_n(a) ? b.y + 4 + FROW_H * (1 + k - a->ntop) : -1;
}

static void sbar_fold(const struct app *a, const struct lay *L, struct wlsbar *s)
{
    int h = folders_end(a, L) - (L->y0 + 4), vis = LM_MAX(1, h / FROW_H);
    *s = (struct wlsbar){ L->fx + L->fw - wlsbar_w(), L->y0 + 4, wlsbar_w(), h, acc_rows(a), vis, a->ftop };
}

static void sbar_news(const struct app *a, const struct lay *L, struct wlsbar *s)
{
    struct box b = news_box(a, L);
    *s = (struct wlsbar){ b.x + b.w - wlsbar_w(), b.y + 4 + FROW_H, wlsbar_w(), b.h - 8 - FROW_H, news_n(a), LM_MAX(1, news_vis(a, L)), a->ntop };
}

static int body_top(const struct app *a, const struct lay *L);

static bool page_shown(const struct app *a);

static void sbar_body(const struct app *a, const struct lay *L, struct wlsbar *s)
{
    if (page_shown(a)) {
        int top = body_top(a, L);
        *s = (struct wlsbar){ L->rx + L->rw - wlsbar_w() - 6, top, wlsbar_w(), L->y1 - top - 8, mh_height(&a->mh), L->y1 - top - 8, a->btop };
        return;
    }
    int top = body_top(a, L);
    *s = (struct wlsbar){ L->rx + L->rw - wlsbar_w(), top, wlsbar_w(), L->y1 - top, a->nwl * (LM_FONT_H + 4), L->y1 - top, a->btop };
}

static void format_date(time_t t, char *out, size_t n)
{
    if (!t) {
        out[0] = 0;
        return;
    }
    time_t now = time(NULL);
    struct tm a, b;
    localtime_r(&t, &a);
    localtime_r(&now, &b);
    if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday)
        strftime(out, n, "%H:%M", &a);
    else if (a.tm_year == b.tm_year)
        strftime(out, n, "%d %b", &a);
    else
        strftime(out, n, "%d %b %Y", &a);
}

static void paint_panel(struct wlwin *w, int x, int y, int bw, int bh)
{
    wlwin_round_fill(w, x, y, bw, bh, 10, lm_mix_rgb(lm_theme.background, lm_theme.card, 0.6));
}

/* The folder pane: the accordion of the accounts (folders under the one in use), the news feeds in their box below. */

static void paint_folders(struct app *a, const struct lay *L)
{
    struct wlwin *w = &a->win;
    paint_panel(w, L->fx, L->y0, L->fw, folders_end(a, L) - L->y0);
    struct wlsbar sb;
    sbar_fold(a, L, &sb);
    int rw = L->fw - (wlsbar_on(&sb) ? wlsbar_w() : 0) - 8;
    struct box nb = news_box(a, L);
    paint_panel(w, nb.x, nb.y, nb.w, nb.h);
    struct wlsbar ns;
    sbar_news(a, L, &ns);
    int nw = L->fw - (wlsbar_on(&ns) ? wlsbar_w() : 0) - 8;
    a->ntop = LM_CLAMP(a->ntop, 0, LM_MAX(news_n(a) - news_vis(a, L), 0));
    a->ftop = LM_CLAMP(a->ftop, 0, LM_MAX(sb.n - sb.vis, 0));
    int ay = all_y(a, L);
    if (ay >= 0) {                                              /* "All accounts": the first of the accordion, like an account */
        static const char *const UN[UNI_N] = { N_("Inbox"), N_("Sent"), N_("Drafts"), N_("Junk"), N_("Trash") };
        bool in = a->uni >= 0;
        if (a->acc_hover == ACC_ALL)
            wlwin_round_fill(w, L->fx + 4, ay + 1, rw, FROW_H - 2, 8, lm_theme.button_hover);
        else if (in)
            wlwin_round_fill(w, L->fx + 4, ay + 1, rw, FROW_H - 2, 8, lm_mix_rgb(lm_theme.background, lm_theme.text_dim, 0.18));
        int cx = L->fx + 15, cy = ay + FROW_H / 2;
        uint32_t mark = in ? lm_theme.text_bright : lm_theme.text_dim;
        if (a->uni_open) {
            wlrail_line(w, cx - 4, cy - 2, cx, cy + 2, 2, mark);
            wlrail_line(w, cx + 4, cy - 2, cx, cy + 2, 2, mark);
        } else {
            wlrail_line(w, cx - 2, cy - 4, cx + 2, cy, 2, mark);
            wlrail_line(w, cx - 2, cy + 4, cx + 2, cy, 2, mark);
        }
        wlwin_text_bold(w, L->fx + 26, ay + (FROW_H - LM_FONT_H) / 2, tr("All Accounts"), 1, in ? lm_theme.text_bright : lm_theme.text, rw - 28);
        for (int r = 0; r < UNI_N && a->uni_open; r++) {
            int y = acc_pos_y(a, L, 1 + r);
            if (y < 0)
                continue;
            if (a->uni == r)
                wlwin_round_fill(w, L->fx + 4, y + 1, rw, FROW_H - 2, 8, lm_mix_rgb(lm_theme.background, lm_theme.accent, 0.3));
            else if (a->acc_hover == ACC_ALL - 1 - r)
                wlwin_round_fill(w, L->fx + 4, y + 1, rw, FROW_H - 2, 8, lm_theme.button_hover);
            wlwin_text_bold(w, L->fx + 26, y + (FROW_H - LM_FONT_H) / 2, tr(UN[r]), 1, lm_theme.text, rw - 32);
        }
    }
    for (int k = 0; k < a->nacct; k++) {                        /* the accounts: the headers of the accordion */
        int y = acc_y(a, L, k);
        if (y < 0)
            continue;
        bool add = k == a->nacct, cur = !add && k == a->acur, open = cur && !a->acc_shut;
        if (a->acc_hover == k)
            wlwin_round_fill(w, L->fx + 4, y + 1, rw, FROW_H - 2, 8, lm_theme.button_hover);
        else if (cur)
            wlwin_round_fill(w, L->fx + 4, y + 1, rw, FROW_H - 2, 8, lm_mix_rgb(lm_theme.background, lm_theme.text_dim, 0.18));
        int cx = L->fx + 15, cy = y + FROW_H / 2;
        uint32_t mark = add ? lm_theme.accent : cur ? lm_theme.text_bright : lm_theme.text_dim;
        if (add) {
            wlwin_fill(w, cx - 4, cy - 1, 10, 2, mark);
            wlwin_fill(w, cx, cy - 5, 2, 10, mark);
        } else if (open) {                                      /* v: its folders are below */
            wlrail_line(w, cx - 4, cy - 2, cx, cy + 2, 2, mark);
            wlrail_line(w, cx + 4, cy - 2, cx, cy + 2, 2, mark);
        } else {                                                /* > */
            wlrail_line(w, cx - 2, cy - 4, cx + 2, cy, 2, mark);
            wlrail_line(w, cx - 2, cy + 4, cx + 2, cy, 2, mark);
        }
        int cw = 0, unseen = 0;
        for (int i = 0; cur && a->acc_shut && i < a->nfo; i++)
            if (a->fo[i].attr & IMAP_F_INBOX || !strcasecmp(a->fo[i].path, "INBOX"))
                unseen = a->fo[i].unseen;
        if (unseen > 0) {                                       /* folded away: the unread mail stays in sight */
            char t[16];
            snprintf(t, sizeof(t), "%d", unseen);
            cw = lm_font_text_width(t) + 14;
            wlwin_round_fill(w, L->fx + 4 + rw - cw - 6, y + (FROW_H - LM_FONT_H - 6) / 2, cw, LM_FONT_H + 6, (LM_FONT_H + 6) / 2, lm_theme.accent);
            wlwin_text(w, L->fx + 4 + rw - cw - 6 + 7, y + (FROW_H - LM_FONT_H) / 2, t, 1, lm_theme.on_colour, 0);
        }
        int dot = !add && a->accts[k].tag > 0 ? 16 : 0;           /* the colour mark: a dot before the name */
        if (dot)
            wlwin_round_fill(w, L->fx + 26, y + (FROW_H - 10) / 2, 10, 10, 5, TAG_COL[a->accts[k].tag - 1]);
        wlwin_text_bold(w, L->fx + 26 + dot, y + (FROW_H - LM_FONT_H) / 2, add ? tr("Add account...") : a->accts[k].acct, 1, add ? lm_theme.accent : cur ? lm_theme.text_bright : lm_theme.text,
                        rw - 28 - dot - (cw ? cw + 8 : 0));
    }
    int nl[NEWS_MAX], nln = news_list(a, nl);
    for (int i = 0, frw = rw; i < a->nfo + 1 + nln; i++) {
        int y = frow_y(a, L, i);
        if (y < 0)
            continue;
        rw = i > a->nfo ? nw : i == a->nfo ? L->fw - 8 : frw;    /* (a box with a scroll bar is narrower) */
        if (i >= a->nfo) {                                      /* the news feeds: a heading with "+", then each */
            int fi = i - a->nfo - 1;
            bool hot = a->hover == i;
            if (fi < 0) {
                wlwin_text_bold(w, L->fx + 12, y + (FROW_H - LM_FONT_H) / 2, tr("News"), 1, lm_theme.text_dim, rw - 40);
                wlwin_drop(w, L->fx + 4 + rw - 28, y + 4, 22, 22, lm_button_radius(11), hot ? lm_theme.btn_green_lit : lm_theme.btn_green);
                wlwin_fill(w, L->fx + 4 + rw - 22, y + 14, 10, 2, lm_theme.on_colour);
                wlwin_fill(w, L->fx + 4 + rw - 18, y + 10, 2, 10, lm_theme.on_colour);
                continue;
            }
            if (nl[fi] < 0) {                                   /* a group: its name, folded or not */
                char gp[160];
                const char *g;
                head_path(a, nl[fi], gp, sizeof(gp), &g);
                bool shut = group_shut(a, gp);
                int hin = 14 * head_depth(nl[fi]);
                int cx = L->fx + 16 + hin, cy = y + FROW_H / 2, un = 0;
                if (hot)
                    wlwin_round_fill(w, L->fx + 4, y + 1, rw, FROW_H - 2, 8, lm_theme.button_hover);
                for (int j = 0; shut && j < a->feeds.n; j++)
                    if (in_group(a->feeds.f[j].group, gp))
                        un += feeds_unread(&a->feeds, j);
                if (shut) {
                    wlrail_line(w, cx - 2, cy - 4, cx + 2, cy, 2, lm_theme.text_dim);
                    wlrail_line(w, cx - 2, cy + 4, cx + 2, cy, 2, lm_theme.text_dim);
                } else {
                    wlrail_line(w, cx - 4, cy - 2, cx, cy + 2, 2, lm_theme.text_dim);
                    wlrail_line(w, cx + 4, cy - 2, cx, cy + 2, 2, lm_theme.text_dim);
                }
                int cw = 0;
                if (un) {
                    char cnt[16];
                    snprintf(cnt, sizeof(cnt), "%d", un);
                    cw = lm_font_text_width(cnt) + 14;
                    wlwin_round_fill(w, L->fx + 4 + rw - cw - 6, y + (FROW_H - LM_FONT_H - 6) / 2, cw, LM_FONT_H + 6, (LM_FONT_H + 6) / 2, lm_theme.accent);
                    wlwin_text(w, L->fx + 4 + rw - cw - 6 + 7, y + (FROW_H - LM_FONT_H) / 2, cnt, 1, lm_theme.on_colour, 0);
                }
                wlwin_text_bold(w, L->fx + 28 + hin, y + (FROW_H - LM_FONT_H) / 2, g, 1, lm_theme.text, rw - 34 - hin - (cw ? cw + 8 : 0));
                continue;
            }
            fi = nl[fi];
            const struct fd_feed *fd = &a->feeds.f[fi];
            int gin = 0;
            for (const char *c = fd->group; fd->group[0] && *c; c++)
                if (*c == '/')
                    gin += 14;
            gin += fd->group[0] ? 14 : 0;
            bool sel = a->feed == fi;
            if (sel)
                wlwin_round_fill(w, L->fx + 4, y + 1, rw, FROW_H - 2, 8, lm_mix_rgb(lm_theme.background, lm_theme.accent, 0.3));
            else if (hot)
                wlwin_round_fill(w, L->fx + 4, y + 1, rw, FROW_H - 2, 8, lm_theme.button_hover);
            int un = feeds_unread(&a->feeds, fi), cw = 0;
            if (sel) {                                          /* the shown one has an "x" */
                wlwin_drop(w, L->fx + 4 + rw - 26, y + 5, 20, 20, lm_button_radius(10), lm_theme.btn_red);
                wlwin_text(w, L->fx + 4 + rw - 16 - lm_font_text_width("x") / 2, y + (FROW_H - LM_FONT_H) / 2, "x", 1, lm_theme.on_colour, 0);
                cw = 24;
            } else if (un) {
                char cnt[16];
                snprintf(cnt, sizeof(cnt), "%d", un);
                cw = lm_font_text_width(cnt) + 14;
                wlwin_round_fill(w, L->fx + 4 + rw - cw - 6, y + (FROW_H - LM_FONT_H - 6) / 2, cw, LM_FONT_H + 6, (LM_FONT_H + 6) / 2, lm_theme.accent);
                wlwin_text(w, L->fx + 4 + rw - cw - 6 + 7, y + (FROW_H - LM_FONT_H) / 2, cnt, 1, lm_theme.on_colour, 0);
            }
            wlwin_text(w, L->fx + 14 + gin, y + (FROW_H - LM_FONT_H) / 2, fd->title[0] ? fd->title : fd->url, 1, fd->failed ? lm_theme.warn : un ? lm_theme.text_bright : lm_theme.text,
                       rw - 20 - gin - (cw ? cw + 8 : 0));
            continue;
        }
        const struct imap_folder *f = &a->fo[i];
        bool dim = f->attr & IMAP_F_NOSELECT;
        if (i == a->fsel)
            wlwin_round_fill(w, L->fx + 4, y + 1, rw, FROW_H - 2, 8, lm_mix_rgb(lm_theme.background, lm_theme.accent, 0.3));
        else if (i == a->hover && !dim)
            wlwin_round_fill(w, L->fx + 4, y + 1, rw, FROW_H - 2, 8, lm_theme.button_hover);
        int ind = 12 + LM_MIN(folder_depth(f), 4) * 12;
        char cnt[16] = "";
        int cw = 0, unseen = f->unseen > 0 ? f->unseen : 0;
        if (folder_has_children(a, i)) {                        /* a triangle: the folders inside are listed (down) or folded away (right) */
            bool shut = folder_shut(a, i);
            int cx = L->fx + 4 + LM_MIN(folder_depth(f), 4) * 12 + 11, cy = y + FROW_H / 2;
            if (shut) {
                wlrail_line(w, cx - 2, cy - 4, cx + 2, cy, 2, lm_theme.text_dim);
                wlrail_line(w, cx - 2, cy + 4, cx + 2, cy, 2, lm_theme.text_dim);
                for (int k = i + 1; k < a->nfo && folder_hidden(a, k); k++)     /* (the unread mail inside stays in sight) */
                    if (!strncmp(a->fo[k].path, f->path, strlen(f->path)) && a->fo[k].path[strlen(f->path)] == f->delim && a->fo[k].unseen > 0)
                        unseen += a->fo[k].unseen;
            } else {
                wlrail_line(w, cx - 4, cy - 2, cx, cy + 2, 2, lm_theme.text_dim);
                wlrail_line(w, cx + 4, cy - 2, cx, cy + 2, 2, lm_theme.text_dim);
            }
        }
        if (unseen > 0) {
            snprintf(cnt, sizeof(cnt), "%d", unseen);
            cw = lm_font_text_width(cnt) + 14;
            wlwin_round_fill(w, L->fx + 4 + rw - cw - 6, y + (FROW_H - LM_FONT_H - 6) / 2, cw, LM_FONT_H + 6, (LM_FONT_H + 6) / 2, lm_theme.accent);
            wlwin_text(w, L->fx + 4 + rw - cw - 6 + 7, y + (FROW_H - LM_FONT_H) / 2, cnt, 1, lm_theme.on_colour, 0);
        }
        bool sys = f->attr & (IMAP_F_INBOX | IMAP_F_SENT | IMAP_F_TRASH | IMAP_F_DRAFTS | IMAP_F_JUNK);
        (sys ? wlwin_text_bold : wlwin_text)(w, L->fx + 14 + ind, y + (FROW_H - LM_FONT_H) / 2, folder_leaf(f), 1,
                   dim ? lm_theme.text_dim : unseen > 0 ? lm_theme.text_bright : lm_theme.text, rw - 20 - ind - (cw ? cw + 8 : 0));
    }
    if (a->rdr_on && (a->adr >= 0 || a->fdr >= 0)) {            /* something is carried: a line where it would go, its name at the pointer */
        int ly = -1, sib;
        bool after;
        if (a->adr >= 0) {
            int t = account_drop(a, L, a->px, a->py);
            if (t >= 0 && t != a->adr && t != a->adr + 1)
                ly = acc_y(a, L, t);
        } else if (folder_drop(a, L, a->px, a->py, &sib, &after)) {
            ly = frow_y(a, L, sib);
            for (int k = sib + 1; ly >= 0 && after && k < a->nfo; k++)
                if (!folder_hidden(a, k) && a->fo[k].delim && !strncmp(a->fo[k].path, a->fo[sib].path, strlen(a->fo[sib].path)) &&
                    a->fo[k].path[strlen(a->fo[sib].path)] == a->fo[k].delim)
                    ly += FROW_H;
            if (ly >= 0 && after)
                ly += FROW_H;
        }
        if (ly >= 0)
            wlwin_fill(w, L->fx + 6, ly - 1, L->fw - 12, 3, lm_theme.accent);
        const char *nm = a->adr >= 0 ? a->accts[a->adr].acct : a->fdr < a->nfo ? folder_leaf(&a->fo[a->fdr]) : "";
        int tw = lm_font_text_width(nm) + 16;
        wlwin_round_fill(w, (int)a->px + 12, (int)a->py - 2, tw, FROW_H - 4, 8, lm_mix_rgb(lm_theme.background, lm_theme.accent, 0.5));
        wlwin_text(w, (int)a->px + 20, (int)a->py - 2 + (FROW_H - 4 - LM_FONT_H) / 2, nm, 1, lm_theme.text_bright, 0);
    }
    wlsbar_paint(w, &sb, a->fsb_grab >= 0);
    wlsbar_paint(w, &ns, a->nsb_grab >= 0);
}

static uint32_t flag_colour(void) { return lm_theme.warn; }

static struct box find_btn(const struct lay *L) { return (struct box){ L->lx + L->lw - 32, L->y0 + (HEAD_H - 24) / 2, 24, 24 }; }
static struct box find_box(const struct lay *L) { return (struct box){ L->lx + 8, L->y0 + 5, L->lw - 46, HEAD_H - 10 }; }

/* The trash is shown, the server has answered for it, and there is something in it. */
static bool can_empty(const struct app *a)
{
    return a->phase == PH_ONLINE && a->feed < 0 && a->fsel >= 0 && a->fsel < a->nfo && (a->fo[a->fsel].attr & (IMAP_F_TRASH | IMAP_F_JUNK)) && a->exists > 0 && !a->stale && !a->loading && !a->found;
}

static void paint_list(struct app *a, const struct lay *L)
{
    struct wlwin *w = &a->win;
    paint_panel(w, L->lx, L->y0, L->lw, L->y1 - L->y0);
    struct box fb = find_btn(L);
    a->xbtn = (struct box){ 0, 0, 0, 0 };
    a->tbtn = a->ubtn = (struct box){ 0, 0, 0, 0 };
    if (a->unread_only && a->feed < 0)
        rows_build(a);                                          /* (what was read since is let go of) */
    if (!a->s_open && a->feed < 0) {
        a->ubtn = (struct box){ fb.x - 2 * (fb.w + 6), fb.y, fb.w, fb.h };
        bool uhot = a->has_pointer && in_box(a->ubtn, a->px, a->py);
        wlwin_drop(w, a->ubtn.x, a->ubtn.y, a->ubtn.w, a->ubtn.h, lm_button_radius(a->ubtn.h / 2), a->unread_only ? uhot ? lm_theme.btn_green_lit : lm_theme.btn_green : uhot ? lm_theme.btn_blue_lit : lm_theme.btn_slate);
        wlwin_round_fill(w, a->ubtn.x + (a->ubtn.w - 10) / 2, a->ubtn.y + (a->ubtn.h - 10) / 2, 10, 10, 5, lm_theme.on_colour);
        a->tbtn = (struct box){ fb.x - fb.w - 6, fb.y, fb.w, fb.h };
        bool hot = a->has_pointer && in_box(a->tbtn, a->px, a->py);
        wlwin_drop(w, a->tbtn.x, a->tbtn.y, a->tbtn.w, a->tbtn.h, lm_button_radius(a->tbtn.h / 2), a->threads ? hot ? lm_theme.btn_green_lit : lm_theme.btn_green : hot ? lm_theme.btn_blue_lit : lm_theme.btn_slate);
        for (int k = 0; k < 3; k++)                             /* a letter and its answers */
            wlwin_fill(w, a->tbtn.x + (k ? 11 : 6), a->tbtn.y + 6 + k * 5, a->tbtn.w - (k ? 17 : 12), 2, lm_theme.on_colour);
    }
    bool over = a->has_pointer && in_box(fb, a->px, a->py);
    wlwin_drop(w, fb.x, fb.y, fb.w, fb.h, lm_button_radius(fb.h / 2), a->s_open ? lm_theme.btn_red : over ? lm_theme.btn_blue_lit : lm_theme.btn_blue);
    if (a->s_open) {
        wlwin_text(w, fb.x + (fb.w - lm_font_text_width("x")) / 2, fb.y + (fb.h - LM_FONT_H) / 2, "x", 1, lm_theme.text_bright, 0);
        struct box b = find_box(L);
        wlwin_round_fill(w, b.x, b.y, b.w, b.h, 8, a->s_focus ? lm_theme.accent : lm_theme.button);
        wlwin_round_fill(w, b.x + 1, b.y + 1, b.w - 2, b.h - 2, 7, lm_theme.field);
        if (!a->s_text[0])
            wlwin_text(w, b.x + 8, b.y + (b.h - LM_FONT_H) / 2, tr("Search this folder, Enter; all folders, Ctrl+Enter (from: to: subject: since: is:unread)"), 1, lm_theme.text_dim, b.w - 16);
        wltext_paint(w, b.x + 8, b.y + (b.h - LM_FONT_H) / 2, b.w - 16, a->s_text, a->s_focus, lm_theme.text_bright, lm_theme.accent, lm_theme.text_bright);
    } else {
        char head[300];
        static const char *const UNH[UNI_N] = { N_("All Accounts: Inbox"), N_("All Accounts: Sent"), N_("All Accounts: Drafts"), N_("All Accounts: Junk"), N_("All Accounts: Trash") };
        const char *fname = a->uni >= 0 ? tr(UNH[a->uni]) : a->fsel >= 0 && a->fsel < a->nfo ? folder_leaf(&a->fo[a->fsel])
                            : a->feed >= 0 && a->feed < a->feeds.n ? a->feeds.f[a->feed].title[0] ? a->feeds.f[a->feed].title : a->feeds.f[a->feed].url : tr("Messages");
        snprintf(head, sizeof(head), "%.299s", fname);
        wlwin_text_bold(w, L->lx + 14, L->y0 + (HEAD_H - LM_FONT_H) / 2, head, 1, lm_theme.text_bright, L->lw - 150);
        int cx = fb.x + 5, cy = fb.y + 5;                       /* a magnifying glass */
        wlwin_round_fill(w, cx, cy, 11, 11, 5, lm_theme.text_bright);
        wlwin_round_fill(w, cx + 2, cy + 2, 7, 7, 3, over ? lm_theme.btn_blue_lit : lm_theme.btn_blue);
        for (int k = 0; k < 4; k++)
            wlwin_round_fill(w, cx + 8 + k, cy + 8 + k, 3, 3, 1, lm_theme.text_bright);
        if (a->exists > 0) {
            char c[40];
            snprintf(c, sizeof(c), "%ld", a->exists);
            if (a->nmark > 1)
                snprintf(c, sizeof(c), tr("%d chosen"), a->nmark);
            int cr = a->ubtn.w ? a->ubtn.x : a->tbtn.w ? a->tbtn.x : fb.x;
            wlwin_text(w, cr - 8 - lm_font_text_width(c), L->y0 + (HEAD_H - LM_FONT_H) / 2, c, 1, lm_theme.text_dim, 0);
            if (can_empty(a)) {
                a->xbtn = (struct box){ cr - 16 - lm_font_text_width(c) - 66, L->y0 + (HEAD_H - 24) / 2, 66, 24 };
                bool hot = a->has_pointer && in_box(a->xbtn, a->px, a->py);
                wlwin_drop(w, a->xbtn.x, a->xbtn.y, a->xbtn.w, a->xbtn.h, lm_button_radius(12), hot ? lm_theme.btn_red_lit : lm_theme.btn_red);
                wlwin_text(w, a->xbtn.x + (a->xbtn.w - lm_font_text_width(tr("Empty"))) / 2, a->xbtn.y + (24 - LM_FONT_H) / 2, tr("Empty"), 1, lm_theme.on_colour, 0);
            }
        }
    }
    struct wlsbar sb;
    sbar_list(a, L, &sb);
    int rw = L->lw - (wlsbar_on(&sb) ? wlsbar_w() : 0) - 8;
    if (!a->nms) {
        bool fetching = a->feed >= 0 && a->feed < a->feeds.n && a->feeds.f[a->feed].pid;
        const char *t = a->feed >= 0 ? fetching ? tr("Fetching...") : a->feed < a->feeds.n && a->feeds.f[a->feed].failed ? tr("The feed could not be read") : tr("Nothing in this feed")
                        : a->loading ? a->found ? tr("Searching...") : tr("Loading...") : a->found ? tr("Nothing found") : a->phase == PH_ONLINE ? tr("No messages") : "";
        wlwin_text(w, L->lx + 16, L->y0 + HEAD_H + 12, t, 1, lm_theme.text_dim, L->lw - 32);
    }
    for (int k = 0, row = a->mtop; row <= a->nrows && k < sb.vis + 1; row++, k++) {
        int i = row < a->nrows ? a->rows[row].m : a->nms;
        int y = L->y0 + HEAD_H + k * ROW_H;
        if (y + ROW_H > L->y1)
            break;
        if (i == a->nms) {                                      /* the end: older ones may be on the server */
            if (a->lo_seq > 1) {
                bool hot = a->hover == 10000 + i;
                wlwin_round_fill(w, L->lx + 12, y + 8, rw - 8, 32, 16, hot ? lm_theme.button_hover : lm_theme.button);
                const char *t = a->loading ? tr("Loading...") : tr("Load older messages");
                wlwin_text(w, L->lx + 12 + (rw - 8 - lm_font_text_width(t)) / 2, y + 8 + (32 - LM_FONT_H) / 2, t, 1, lm_theme.text, 0);
            }
            break;
        }
        const struct imap_msg *m = &a->ms[i];
        const struct mt_row *r = &a->rows[row];
        bool unread = r->count && !r->open ? r->unread : !(m->flags & IMAP_SEEN);
        int in = r->child ? 16 : 0;                             /* (the further letters of a conversation stand in) */
        if (r->child)
            wlwin_fill(w, L->lx + 14, y, 2, ROW_H, lm_theme.button);
        bool chosen = a->nmark ? mark_of(a, m->uid) >= 0 : row_of(a, a->msel) == row;
        if (chosen)
            wlwin_round_fill(w, L->lx + 4, y + 1, rw, ROW_H - 2, 9, lm_mix_rgb(lm_theme.background, lm_theme.accent, a->nmark ? 0.42 : 0.28));
        else if (a->hover == 10000 + i)
            wlwin_round_fill(w, L->lx + 4, y + 1, rw, ROW_H - 2, 9, lm_theme.button_hover);
        int tag = 0;                                            /* the colour mark of the letter's account, a bar at the left edge of the row: in All Accounts, and in what a search found */
        if (a->uni >= 0 && a->ms_acct && i < a->nms && a->ms_acct[i] >= 0 && a->ms_acct[i] < a->nacct)
            tag = a->accts[a->ms_acct[i]].tag;
        else if (a->found && a->feed < 0 && a->uni < 0)
            tag = a->cf.tag;
        if (tag > 0)
            wlwin_round_fill(w, L->lx + 5, y + 6, 3, ROW_H - 12, 1, TAG_COL[tag - 1]);
        if (unread)
            wlwin_round_fill(w, L->lx + 11 + in, y + 11, 8, 8, 4, lm_theme.accent);
        char date[40];
        format_date(m->date, date, sizeof(date));
        int dw = lm_font_text_width(date);
        int tx = L->lx + 26 + in, pw = 0;
        if (r->count) {
            char c[16];
            snprintf(c, sizeof(c), "%d %s", r->count, r->open ? "-" : "+");
            pw = lm_font_text_width(c) + 16;
            struct box p = { L->lx + 4 + rw - pw - 8, y + 6 + LM_FONT_H + 3, pw, LM_FONT_H + 4 };
            wlwin_round_fill(w, p.x, p.y, p.w, p.h, p.h / 2, r->open ? lm_theme.accent : lm_theme.button);
            wlwin_text(w, p.x + 8, p.y + 2, c, 1, lm_theme.text_bright, 0);
        }
        const char *who = a->fsel >= 0 && a->fsel < a->nfo && (a->fo[a->fsel].attr & (IMAP_F_SENT | IMAP_F_DRAFTS)) ? m->to : a->uni == 1 || a->uni == 2 ? m->to : m->from;
        if (m->flags & IMAP_FLAGGED) {
            wlwin_text(w, L->lx + 4 + rw - dw - 22, y + 6, "*", 1, flag_colour(), 0);
        }
        wlwin_text(w, L->lx + 4 + rw - dw - 8, y + 6, date, 1, lm_theme.text_dim, 0);
        if (unread)
            wlwin_text_bold(w, tx, y + 6, who[0] ? who : tr("(no sender)"), 1, lm_theme.text_bright, rw - 40 - dw - 30 - in);
        else
            wlwin_text(w, tx, y + 6, who[0] ? who : tr("(no sender)"), 1, lm_theme.text, rw - 40 - dw - 30 - in);
        wlwin_text(w, tx, y + 6 + LM_FONT_H + 5, m->subject[0] ? m->subject : tr("(no subject)"), 1, unread ? lm_theme.text_bright : lm_theme.text_dim, rw - 36 - in - (pw ? pw + 8 : 0));
    }
    wlsbar_paint(w, &sb, a->lsb_grab >= 0);
}

static bool is_calendar(const struct mm_part *p);

/* The part of the open letter that is an invitation someone else sent, -1 = none; org = who is answered. */
static int invite_part(const struct app *a, char *org, size_t on, char *title, size_t tn)
{
    if (a->feed >= 0 || !a->have_cur || a->loading_body)
        return -1;
    for (int i = 0; i < a->cur.npart; i++) {
        if (!is_calendar(&a->cur.part[i]))
            continue;
        char *r = ev_reply((const char *)a->cur.part[i].data, a->cur.part[i].len, "", NULL, org, on, title, tn);
        if (r) {
            free(r);
            return strcasecmp(org, my_address(a)) ? i : -1;
        }
    }
    return -1;
}

static int head_height(const struct app *a)
{
    return 6 + 36 + 26 + 3 * (LM_FONT_H + 4) + 14 + (a->have_cur && a->mh.doc ? 34 : 0);     /* (a row of buttons for a page) */
}

static bool page_shown(const struct app *a) { return a->have_cur && a->mh.doc && !a->as_text; }

static bool chip_shown(const struct app *a, int i) { return !(page_shown(a) && a->cur.part[i].embedded); }

static int body_top(const struct app *a, const struct lay *L)
{
    int t = L->y0 + head_height(a), n = 0;
    for (int i = 0; a->have_cur && !(a->partial && a->nbs) && i < a->cur.npart && n < 24; i++)
        n += chip_shown(a, i);
    n += a->have_cur && a->partial && a->nbs ? LM_MIN(a->nbs, 22) : 0;       /* (a big letter: its files from the BODYSTRUCTURE) */
    n += a->have_cur && a->partial && n < 24;                   /* (the chip that loads the rest) */
    if (n)
        t += 34 * (1 + (n - 1) / 3);
    char org[256], title[200];
    if (invite_part(a, org, sizeof(org), title, sizeof(title)) >= 0)
        t += 34 + LM_FONT_H + 4;                                /* (who is answered, and the buttons that do it) */
    return t;
}

static bool is_calendar(const struct mm_part *p)
{
    size_t n = strlen(p->name);
    return !strcmp(p->type, "text/calendar") || !strcmp(p->type, "application/ics") || (n > 4 && !strcasecmp(p->name + n - 4, ".ics"));
}

static bool is_vcard(const struct mm_part *p)
{
    size_t n = strlen(p->name);
    return !strcmp(p->type, "text/vcard") || !strcmp(p->type, "text/x-vcard") || (n > 4 && !strcasecmp(p->name + n - 4, ".vcf"));
}

static void paint_attach_chip(struct wlwin *w, struct box b, const struct mm_part *p, bool hot)
{
    bool cal = is_calendar(p), card = !cal && is_vcard(p);
    wlwin_drop(w, b.x, b.y, b.w, b.h, lm_button_radius(b.h / 2), cal || card ? hot ? lm_theme.btn_green_lit : lm_theme.btn_green : hot ? lm_theme.btn_slate_lit : lm_theme.btn_slate);
    char t[260];
    if (cal)
        snprintf(t, sizeof(t), tr("Add to calendar: %s"), p->name[0] ? p->name : "invitation");
    else if (card)
        snprintf(t, sizeof(t), tr("Add to contacts: %s"), p->name[0] ? p->name : "vCard");
    else if (p->len >= 1 << 20)
        snprintf(t, sizeof(t), "%s  %.1f MB", p->name[0] ? p->name : p->type, (double)p->len / (1 << 20));
    else
        snprintf(t, sizeof(t), "%s  %.0f kB", p->name[0] ? p->name : p->type, (double)p->len / 1024.0 + 0.5);
    wlwin_text(w, b.x + 12, b.y + (b.h - LM_FONT_H) / 2, t, 1, lm_theme.text, b.w - 24);
}

static int drafts_folder(const struct app *a);
static void paint_pill(struct wlwin *w, struct box b, const char *label, bool on, bool hot);
static void paint_drop(struct wlwin *w, struct box b, const char *label, uint32_t colour, bool on);
static uint32_t tool_colour(int t, bool hot);

static void paint_find(struct app *a, struct box area)
{
    a->fbar = (struct box){ 0, 0, 0, 0 };
    if (!a->find_open)
        return;
    struct wlwin *w = &a->win;
    int bw = LM_MIN(300, area.w - 4);
    bool low = a->find_y >= 0 && a->find_y - a->btop < 40;           /* (the place is at the very top: the field goes below) */
    struct box b = { area.x + area.w - bw - 2, low ? area.y + area.h - 36 : area.y + 4, bw, 32 };
    a->fbar = b;
    wlwin_round_fill(w, b.x, b.y, b.w, b.h, 9, lm_mix_rgb(lm_theme.background, lm_theme.accent, 0.7));
    wlwin_round_fill(w, b.x + 1, b.y + 1, b.w - 2, b.h - 2, 8, lm_theme.bar);
    int ty = b.y + (b.h - LM_FONT_H) / 2;
    char n[32] = "";
    if (a->find_text[0])
        snprintf(n, sizeof(n), a->find_n ? "%d/%d" : "none", a->find_i + 1, a->find_n);
    int nw = n[0] ? lm_font_text_width(n) + 8 : 0, fw = b.w - 44 - nw;
    if (!a->find_text[0])
        wlwin_text(w, b.x + 10, ty, tr("Find in this letter"), 1, lm_theme.text_dim, fw);
    wltext_paint(w, b.x + 10, ty, fw, a->find_text, true, lm_theme.text_bright, lm_theme.button_hover, lm_theme.accent);
    if (n[0])
        wlwin_text(w, b.x + b.w - 30 - nw, ty, n, 1, a->find_n ? lm_theme.text_dim : lm_theme.warn, 0);
    wlwin_text(w, b.x + b.w - 16 - lm_font_text_width("x") / 2, ty, "x", 1, lm_theme.text_bright, 0);
}

static void paint_reading(struct app *a, const struct lay *L)
{
    struct wlwin *w = &a->win;
    paint_panel(w, L->rx, L->y0, L->rw, L->y1 - L->y0);
    a->natt = 0;
    a->editbox = a->hbtn = a->pbtn = a->tpbtn = a->cbtn = a->hbody = (struct box){ 0, 0, 0, 0 };
    memset(a->ivbtn, 0, sizeof(a->ivbtn));
    a->fbar = (struct box){ 0, 0, 0, 0 };
    bool kept_view = (a->offline && a->phase == PH_FAILED) || (a->early && a->phase == PH_CONNECTING);
    if (kept_view && (a->cur_uid == 0 || a->msel < 0)) {
        wlwin_text_bold(w, L->rx + 24, L->y0 + 30, tr("No connection"), 1, lm_theme.text_bright, L->rw - 48);
        wlwin_text(w, L->rx + 24, L->y0 + 30 + LM_FONT_H + 10, tr("What is kept on this computer can be read: choose a folder and a letter."), 1, lm_theme.text_dim, L->rw - 48);
        wlwin_text(w, L->rx + 24, L->y0 + 30 + 2 * (LM_FONT_H + 10), tr("The Refresh button tries the connection again."), 1, lm_theme.text_dim, L->rw - 48);
        return;
    }
    if (!kept_view && (a->phase == PH_FAILED || (a->phase != PH_ONLINE && a->prompt == P_NONE))) {
        const char *t = a->phase == PH_FAILED ? (a->nfo ? tr("The connection was lost") : tr("Could not connect")) : a->phase == PH_NEW ? tr("No mail account yet") : tr("Connecting...");
        wlwin_text_bold(w, L->rx + 24, L->y0 + 30, t, 1, lm_theme.text_bright, L->rw - 48);
        if (a->phase == PH_FAILED)
        {
            wlwin_text(w, L->rx + 24, L->y0 + 30 + LM_FONT_H + 10, a->fail, 1, lm_theme.text_dim, L->rw - 48);
            const char *note = mailauto_note(a->cf.host);
            if (note)
                wlwin_text(w, L->rx + 24, L->y0 + 30 + 2 * (LM_FONT_H + 10), note, 1, lm_theme.warn, L->rw - 48);
        }
        else if (a->phase == PH_NEW)
            wlwin_text(w, L->rx + 24, L->y0 + 30 + LM_FONT_H + 10, tr("Settings (Ctrl+,), \"Add...\" adds an account."), 1, lm_theme.text_dim, L->rw - 48);
        return;
    }
    if (a->cur_uid == 0 || a->msel < 0) {
        const char *t = a->nms ? tr("Choose a message to read it") : "";
        wlwin_text(w, L->rx + 24, L->y0 + 30, t, 1, lm_theme.text_dim, L->rw - 48);
        return;
    }
    const struct imap_msg *m = &a->ms[a->msel];
    int x = L->rx + 20, cw = L->rw - 40 - wlsbar_w();
    int y = L->y0 + 12;
    int sw = cw;
    if (a->feed < 0 && a->acur < a->nacct && a->cf.tag > 0)     /* the colour mark of the account the letter is in: a bar at the left edge of the letter's head */
        wlwin_round_fill(w, L->rx + 9, y - 4, 4, head_height(a) - 10, 2, TAG_COL[a->cf.tag - 1]);
    memset(a->abtn, 0, sizeof(a->abtn));
    {                                                           /* what is done with the letter, over it */
        static const char *const lab[5] = { N_("Reply"), N_("All"), N_("Forward"), N_("Delete"), N_("Move") };
        int bx = x;
        for (int k = 0; k < 5; k++) {
            int bw = lm_font_text_width(tr(lab[k])) + 16;
            bool off = (a->feed >= 0 ? k != 2 : (!a->have_cur && k < 3)) || bx + bw > x + cw;
            if (!off) {
                static const int tool[5] = { T_BOLD, T_LIST, T_SIZE, T_ROWDEL, T_COLOR };      /* (their colours: blue, teal, orange, red, purple) */
                a->abtn[k] = (struct box){ bx, y - 4, bw, 28 };
                paint_drop(w, a->abtn[k], lab[k], tool_colour(tool[k], a->hover == 30030 + k), false);
            }
            bx += bw + 5;
        }
        y += 36;
    }
    if (a->have_cur && a->fsel == drafts_folder(a)) {
        a->editbox = (struct box){ x + cw - 110, y - 2, 110, 28 };
        paint_pill(w, a->editbox, tr("Edit draft"), false, a->hover == 30000);
        sw -= 120;
    }
    wlwin_text_sized(w, x, y, m->subject[0] ? m->subject : tr("(no subject)"), 1.3, true, lm_theme.text_bright, sw);
    y += 26 + 4;
    char name[200] = "", addr[256] = "";
    if (a->have_cur)
        mm_address(a->cur.from, name, sizeof(name), addr, sizeof(addr));
    else {
        snprintf(name, sizeof(name), "%s", m->from);
        snprintf(addr, sizeof(addr), "%s", m->from_addr);
    }
    char line[600];
    snprintf(line, sizeof(line), name[0] ? "%s  <%s>" : "%s%s", name[0] ? name : addr, name[0] ? addr : "");
    wlwin_text_bold(w, x, y, line, 1, lm_theme.text, cw);
    y += LM_FONT_H + 4;
    if (a->have_cur && a->cur.to) {
        char *to = mm_decode_words(a->cur.to);
        snprintf(line, sizeof(line), tr("To: %s"), to ? to : a->cur.to);
        free(to);
        wlwin_text(w, x, y, line, 1, lm_theme.text_dim, cw);
    }
    y += LM_FONT_H + 4;
    if (m->date) {
        struct tm tm;
        localtime_r(&m->date, &tm);
        strftime(line, sizeof(line), "%a %d %b %Y, %H:%M", &tm);
        wlwin_text(w, x, y, line, 1, lm_theme.text_dim, cw);
    }
    if (a->feed < 0 && contact_of_letter(a, NULL, 0, NULL, 0)) {       /* (on the date's row: the sender's may be long) */
        char who[256];
        contact_of_letter(a, NULL, 0, who, sizeof(who));
        bool have = mb_find(&a->book, who) >= 0;
        int bw = have ? 80 : 108;
        a->cbtn = (struct box){ x + cw - bw, y - 3, bw, 22 };
        paint_pill(w, a->cbtn, have ? tr("Contact") : tr("Add contact"), false, a->hover == 30003);
    }
    y += LM_FONT_H + 10;
    if (a->have_cur && a->mh.doc) {                             /* a row of its own: the page or plain text, its pictures */
        a->hbtn = (struct box){ x, y - 2, 68, 26 };
        paint_pill(w, a->hbtn, a->as_text ? "HTML" : tr("Text"), false, a->hover == 30001);
        if (!a->as_text && mh_has_remote(&a->mh)) {
            a->pbtn = (struct box){ a->hbtn.x + a->hbtn.w + 8, y - 2, 128, 26 };
            paint_pill(w, a->pbtn, tr("Load pictures"), false, a->hover == 30002);
        }
        const char *who = sender_of_current(a);
        if (!a->as_text && who[0]) {                            /* beside it: this sender's pictures without asking, and taking that back */
            bool trusted = pictures_trusted(a, who);
            if (trusted || a->pbtn.w) {
                a->tpbtn = (struct box){ (a->pbtn.w ? a->pbtn.x + a->pbtn.w : a->hbtn.x + a->hbtn.w) + 8, y - 2, trusted ? 150 : 76, 26 };
                paint_pill(w, a->tpbtn, trusted ? tr("Ask for pictures") : tr("Always"), false, a->hover == 30004);
            }
        }
        y += 34;
    }
    if (a->have_cur) {
        for (int i = 0, k = 0; a->partial && a->nbs && i < a->nbs && k < 22; i++) {
            int chw = (cw - 16) / 3;
            struct box b = { x + (k % 3) * (chw + 8), y + (k / 3) * 34, chw, 28 };
            struct mm_part tp;
            memset(&tp, 0, sizeof(tp));
            snprintf(tp.name, sizeof(tp.name), "%s", a->bs[i].name);
            snprintf(tp.type, sizeof(tp.type), "file");
            tp.len = !strcasecmp(a->bs[i].enc, "BASE64") ? (size_t)a->bs[i].size / 4 * 3 : a->bs[i].size;
            a->attbox[k] = b;
            a->attpart[k] = -2 - i;
            paint_attach_chip(w, b, &tp, a->hover == 20000 + k);
            a->natt = ++k;
        }
        for (int i = 0, k = a->natt; !(a->partial && a->nbs) && i < a->cur.npart && k < 24; i++) {
            if (!chip_shown(a, i))
                continue;
            int chw = (cw - 16) / 3;
            struct box b = { x + (k % 3) * (chw + 8), y + (k / 3) * 34, chw, 28 };
            a->attbox[k] = b;
            a->attpart[k] = i;
            paint_attach_chip(w, b, &a->cur.part[i], a->hover == 20000 + k);
            a->natt = ++k;
        }
        if (a->partial && a->natt < 24 && !a->loading_body) {   /* a big letter: the rest, with its files, on a click */
            int k = a->natt, chw = (cw - 16) / 3;
            struct box b = { x + (k % 3) * (chw + 8), y + (k / 3) * 34, chw, 28 };
            bool hot = a->hover == 20000 + k;
            char t[80];
            snprintf(t, sizeof(t), tr("Load the whole letter  %.1f MB"), (double)a->partial_size / (1 << 20));
            wlwin_drop(w, b.x, b.y, b.w, b.h, lm_button_radius(b.h / 2), hot ? lm_theme.btn_green_lit : lm_theme.btn_green);
            wlwin_text(w, b.x + 12, b.y + (b.h - LM_FONT_H) / 2, t, 1, lm_theme.on_colour, b.w - 24);
            a->attbox[k] = b;
            a->attpart[k] = -1;
            a->natt = k + 1;
        }
    }
    int top = body_top(a, L);
    char org[256], title[200];
    if (!a->loading_body && !a->cur_note[0] && invite_part(a, org, sizeof(org), title, sizeof(title)) >= 0) {
        static const char *const what[3] = { N_("Accept"), N_("Maybe"), N_("Decline") };
        for (int k = 0; k < 3; k++) {
            a->ivbtn[k] = (struct box){ x + k * 84, top - 40, 76, 26 };
            paint_pill(w, a->ivbtn[k], what[k], a->iv_uid == a->cur_uid && a->iv_said == k, a->hover == 30010 + k);
        }
        char line[320];
        snprintf(line, sizeof(line), tr("Answer %s:"), org);
        wlwin_text(w, x, top - 40 - LM_FONT_H - 4, line, 1, lm_theme.text_dim, cw);
    }
    wlwin_fill(w, L->rx + 14, top - 6, L->rw - 28, 1, lm_mix_rgb(lm_theme.background, lm_theme.text_dim, 0.4));
    if (a->loading_body || a->cur_note[0] || !a->have_cur) {
        wlwin_text(w, x, top + 8, a->cur_note[0] ? a->cur_note : tr("Loading..."), 1, lm_theme.text_dim, cw);
        return;
    }
    if (page_shown(a)) {
        a->hbody = (struct box){ L->rx + 8, top, L->rw - 16 - wlsbar_w() - 4, L->y1 - top - 8 };
        mh_layout(&a->mh, a->hbody.w, wlwin_scale(w));
        a->btop = LM_MAX(0, LM_MIN(a->btop, mh_height(&a->mh) - a->hbody.h));
        a->mh.dark = a->dark_pages;
        mh_paint(&a->mh, w, a->hbody.x, a->hbody.y, a->hbody.w, a->hbody.h, a->btop);
        struct wlsbar ps;
        sbar_body(a, L, &ps);
        wlsbar_paint(w, &ps, a->bsb_grab >= 0);
        paint_find(a, a->hbody);
        return;
    }
    if (a->wl_w != cw)
        wrap_body(a, cw);
    int lh = LM_FONT_H + 4, vis_h = L->y1 - top;
    int first = a->btop / lh;
    a->tbox = (struct box){ x, top, cw, vis_h };
    int s0 = LM_MIN(a->sel_a, a->sel_b), s1 = LM_MAX(a->sel_a, a->sel_b);
    for (int i = first; i < a->nwl; i++) {
        int yy = top + i * lh - a->btop;
        if (yy + lh > L->y1)
            break;
        if (a->wl[i].len > 0) {
            char tmp[1100];
            int n = LM_MIN(a->wl[i].len, (int)sizeof(tmp) - 1);
            memcpy(tmp, a->cur.text + a->wl[i].off, (size_t)n);
            tmp[n] = 0;
            int off = a->wl[i].off, p = LM_MAX(s0 - off, 0), q = LM_MIN(s1 - off, n);
            if (a->sel_on && !a->sel_page && q > p) {
                char keep = tmp[p];
                tmp[p] = 0;
                int px = lm_font_text_width(tmp);
                tmp[p] = keep;
                keep = tmp[q];
                tmp[q] = 0;
                int qx = lm_font_text_width(tmp);
                tmp[q] = keep;
                wlwin_fill(w, x + px, yy, qx - px, lh, lm_mix_rgb(lm_theme.background, lm_theme.accent, 0.45));
            }
            wlwin_text(w, x, yy + 2, tmp, 1, lm_theme.text_soft, cw + 4);
        }
    }
    if (a->cur.html_only)
        wlwin_text(w, L->rx + L->rw - 16 - lm_font_text_width(tr("HTML as text")), L->y1 - LM_FONT_H - 6, tr("HTML as text"), 1, lm_theme.text_dim, 0);
    struct wlsbar sb;
    sbar_body(a, L, &sb);
    sb.vis = vis_h;
    wlsbar_paint(w, &sb, a->bsb_grab >= 0);
    paint_find(a, a->tbox);
}

static void stat_line(struct app *a)
{
    struct wlwin *w = &a->win;
    int y = w->bh - STAT_H;
    wlwin_fill(w, 0, y, w->bw, STAT_H, lm_theme.bar);
    char line[700];
    if (a->link_hover[0]) {                                     /* where a click would go: a letter may show one address and lead to another */
        wlwin_text(w, 12, y + (STAT_H - LM_FONT_H) / 2, a->link_hover, 1, lm_theme.bar_text_bright, w->bw - 24);
        return;
    }
    if (a->phase == PH_ONLINE)
        snprintf(line, sizeof(line), "%.150s@%.200s   %s%s", a->cf.user, a->cf.host, a->cf.sec == IMAP_PLAIN ? tr("Not encrypted!") : tr("Encrypted"),
                 imap_busy(&a->im) ? tr("   Working...") : "");
    else if (a->phase == PH_CONNECTING || a->phase == PH_PASSCMD)
        snprintf(line, sizeof(line), tr("Connecting to %s..."), a->cf.host);
    else if (a->phase == PH_FAILED)
        snprintf(line, sizeof(line), tr("Not connected: %s"), a->fail);
    else
        snprintf(line, sizeof(line), tr("No account"));
    wlwin_text(w, WLRAIL_W + 12, y + (STAT_H - LM_FONT_H) / 2, line, 1, a->phase == PH_FAILED || a->cf.sec == IMAP_PLAIN ? lm_theme.warn : lm_theme.text_soft,
               w->bw - WLRAIL_W - 24);
}

/* ---- the rail's pictures ---- */

static void ic_trash(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_fill(w, cx - 8, cy - 6, 16, 2, c);
    wlwin_fill(w, cx - 3, cy - 8, 6, 2, c);
    wlwin_round_fill(w, cx - 6, cy - 4, 12, 12, 2, c);
    wlwin_fill(w, cx - 3, cy - 2, 2, 8, bg);
    wlwin_fill(w, cx + 1, cy - 2, 2, 8, bg);
}

static void ic_envelope(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 9, cy - 6, 18, 13, 2, c);
    wlrail_line(w, cx - 8, cy - 5, cx, cy + 1, 1, bg);
    wlrail_line(w, cx + 8, cy - 5, cx, cy + 1, 1, bg);
}

static void ic_star(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    static const int PX[10][2] = { { 0, -8 }, { 2, -3 }, { 8, -3 }, { 3, 1 }, { 5, 8 }, { 0, 4 }, { -5, 8 }, { -3, 1 }, { -8, -3 }, { -2, -3 } };
    for (int i = 0; i < 10; i++)
        wlrail_line(w, cx + PX[i][0], cy + PX[i][1], cx + PX[(i + 1) % 10][0], cy + PX[(i + 1) % 10][1], 2, c);
    wlwin_fill(w, cx - 2, cy - 2, 5, 5, c);
}

static void ic_pencil(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlrail_line(w, cx - 6, cy + 6, cx + 6, cy - 6, 3, c);
    wlrail_line(w, cx - 7, cy + 7, cx - 5, cy + 5, 1, c);
    wlwin_fill(w, cx - 8, cy + 6, 5, 2, c);
}

static void ic_reply(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlrail_line(w, cx - 7, cy - 1, cx - 1, cy - 7, 2, c);
    wlrail_line(w, cx - 7, cy - 1, cx - 1, cy + 5, 2, c);
    wlrail_line(w, cx - 6, cy - 1, cx + 5, cy - 1, 2, c);
    wlrail_line(w, cx + 5, cy - 1, cx + 7, cy + 6, 2, c);
}

static void ic_forward(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlrail_line(w, cx + 7, cy - 1, cx + 1, cy - 7, 2, c);
    wlrail_line(w, cx + 7, cy - 1, cx + 1, cy + 5, 2, c);
    wlrail_line(w, cx + 6, cy - 1, cx - 5, cy - 1, 2, c);
    wlrail_line(w, cx - 5, cy - 1, cx - 7, cy + 6, 2, c);
}

static void ic_book(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 6, cy - 7, 13, 15, 2, c);
    wlwin_fill(w, cx - 3, cy - 7, 1, 15, bg);
    wlwin_round_fill(w, cx - 1, cy - 4, 5, 5, 2, bg);
    wlwin_fill(w, cx - 2, cy + 2, 7, 3, bg);
}

static void ic_gear(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    static const int8_t TOOTH[8][2] = { { 0, -8 }, { 6, -6 }, { 8, 0 }, { 6, 6 }, { 0, 8 }, { -6, 6 }, { -8, 0 }, { -6, -6 } };
    for (int k = 0; k < 8; k++)
        wlwin_round_fill(w, cx + TOOTH[k][0] - 2, cy + TOOTH[k][1] - 2, 5, 5, 1, c);
    wlwin_round_fill(w, cx - 7, cy - 7, 15, 15, 7, c);
    wlwin_round_fill(w, cx - 3, cy - 3, 7, 7, 3, bg);
}

static void rails(const struct app *a, struct wlrail *L)
{
    static const char *const tips[B_COUNT] = { N_("Look for new mail  F5"), N_("New message  Ctrl+N"), N_("Reply  R   (all: Shift+R)"), N_("Forward  F"), N_("Delete  Del"), N_("Read / unread  U"), N_("Star  S"), N_("Contacts  Ctrl+B"), N_("Settings  Ctrl+,"), N_("Help  F1") };
    static void (*const icons[B_COUNT])(struct wlwin *, int, int, uint32_t, uint32_t) = { wlrail_ic_reload, ic_pencil, ic_reply, ic_forward, ic_trash, ic_envelope, ic_star, ic_book, ic_gear, NULL };
    const uint32_t base[B_COUNT] = { lm_theme.btn_blue, lm_theme.btn_green, lm_theme.btn_sky, lm_theme.btn_olive, lm_theme.btn_red, lm_theme.btn_teal, lm_theme.btn_amber,
                                     lm_theme.btn_slate, lm_theme.btn_teal, lm_theme.btn_rose };
    const uint32_t lite[B_COUNT] = { lm_theme.btn_blue_lit, lm_theme.btn_green_lit, lm_theme.btn_sky_lit, lm_theme.btn_olive_lit, lm_theme.btn_red_lit, lm_theme.btn_teal_lit,
                                     lm_theme.btn_amber_lit, lm_theme.btn_blue_lit, lm_theme.btn_teal_lit, lm_theme.btn_rose_lit };
    memset(L, 0, sizeof(*L));
    L->y1 = a->win.bh > 0 ? a->win.bh - STAT_H : 400;
    L->n = B_COUNT;
    bool have = a->msel >= 0 && a->msel < a->nms && (a->phase == PH_ONLINE || a->feed >= 0);
    for (int i = 0; i < B_COUNT; i++)
        L->it[i] = (struct wlrail_item){ .tip = tips[i], .icon = icons[i], .text = i == B_HELP ? "?" : NULL, .base = base[i], .lite = lite[i], .show = true,
                                         .idle = ((i == B_REPLY || i == B_FORWARD || i == B_DELETE || i == B_READ || i == B_STAR) && !have) || (i == B_NEW && a->phase != PH_ONLINE && (!a->cf.host[0] || a->phase == PH_NEW || a->phase == PH_PASSCMD)) ||
                                                 (a->feed >= 0 && (i == B_REPLY || i == B_DELETE || i == B_STAR)), .lit = (i == B_STAR && have && (a->ms[a->msel].flags & IMAP_FLAGGED)),
                                         .gap = i == B_NEW || i == B_DELETE || i == B_BOOK, .bottom = i == B_BOOK || i == B_SET || i == B_HELP };
}

/* ---- the cards ---- */

static void card_rect(const struct app *a, struct wlcard *c, int w, int h)
{
    c->w = LM_MIN(w, a->win.bw - 16);
    c->h = LM_MIN(h, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static void paint_field_c(struct wlwin *w, struct box b, const char *text, bool focus, bool secret, uint32_t colour)
{
    wlwin_round_fill(w, b.x, b.y, b.w, b.h, 6, focus ? lm_theme.accent : lm_mix_rgb(lm_theme.background, lm_theme.text_dim, 0.4));
    wlwin_round_fill(w, b.x + 1, b.y + 1, b.w - 2, b.h - 2, 5, lm_theme.field);
    if (secret)
        wltext_paint_secret(w, b.x + 8, b.y + (b.h - LM_FONT_H) / 2, b.w - 16, text, focus, colour, lm_theme.button_hover, lm_theme.accent);
    else
        wltext_paint(w, b.x + 8, b.y + (b.h - LM_FONT_H) / 2, b.w - 16, text, focus, colour, lm_theme.button_hover, lm_theme.accent);
}

static void paint_field(struct wlwin *w, struct box b, const char *text, bool focus, bool secret)
{
    paint_field_c(w, b, text, focus, secret, lm_theme.text_bright);
}

/* The distance of the four fields: tighter on a low window, so that the box and the buttons under them never meet. */
static int acct_pitch(const struct wlcard *c) { return LM_MAX(44, LM_MIN((c->h - 240) / 4, 62)); }

static struct box acct_field(const struct wlcard *c, int k) { return (struct box){ c->x + WLCARD_PAD, c->y + 66 + k * acct_pitch(c), c->w - 2 * WLCARD_PAD, 30 }; }

static struct box acct_sec(const struct wlcard *c, int k)
{
    int bw = (c->w - 2 * WLCARD_PAD - 16) / 3;
    return (struct box){ c->x + WLCARD_PAD + k * (bw + 8), c->y + 66 + 4 * acct_pitch(c) + 4, bw, 28 };
}

static struct box acct_check(const struct wlcard *c) { return (struct box){ c->x + WLCARD_PAD, c->y + 66 + 4 * acct_pitch(c) + 70, c->w - 2 * WLCARD_PAD, 22 }; }

/* The colour marks under the box: none, then the eight (TAG_COL); on the first two pages. */
static struct box acct_tagbox(const struct wlcard *c, int k) { return (struct box){ c->x + WLCARD_PAD + 76 + k * 28, acct_check(c).y + 30, 22, 22 }; }

/* The two pages of the card, "Incoming" and "Outgoing": pills at the right of the title strip. */
static struct box acct_tab(const struct wlcard *c, int k) { return (struct box){ c->x + c->w - WLCARD_PAD - 282 + k * 96, c->y + 6, 90, 26 }; }

/* With several accounts the title is the account itself: a button that lists them, to edit another one. */
static bool acct_has_pick(const struct app *a) { return !a->f_new && a->nacct >= 2; }
static struct box acct_pick(const struct wlcard *c)
{
    int x = c->x + WLCARD_PAD - 6;
    return (struct box){ x, c->y + 6, acct_tab(c, 0).x - 8 - x, 26 };
}

static void paint_acct_pick(struct app *a, const struct wlcard *c)
{
    struct wlwin *w = &a->win;
    struct box b = acct_pick(c);
    wlwin_round_fill(w, b.x, b.y, b.w, b.h, 7, lm_mix_rgb(lm_theme.background, lm_theme.text_dim, a->f_hover == 23 ? 0.6 : 0.4));
    wlwin_round_fill(w, b.x + 1, b.y + 1, b.w - 2, b.h - 2, 6, lm_theme.field);
    int x = b.x + 10;
    if (a->f_tag > 0) {
        wlwin_round_fill(w, x, b.y + b.h / 2 - 5, 10, 10, 5, TAG_COL[a->f_tag - 1]);
        x += 17;
    }
    wlwin_text(w, x, b.y + (b.h - LM_FONT_H) / 2, a->cf.acct, 1, lm_theme.text_bright, b.x + b.w - 26 - x);
    int cx = b.x + b.w - 16, cy = b.y + b.h / 2;
    wlrail_line(w, cx - 5, cy - 2, cx, cy + 3, 2, lm_theme.text);
    wlrail_line(w, cx, cy + 3, cx + 5, cy - 2, 2, lm_theme.text);
}

static void acct_pick_open(struct app *a)
{
    char menu[1400] = "";
    for (int i = 0; i < a->nacct; i++)
        snprintf(menu + strlen(menu), sizeof(menu) - strlen(menu), "%s%.60s%s", i ? "\n" : "", a->accts[i].acct, i == a->acur ? "  \xe2\x80\xa2" : "");
    a->m_dir = 10;
    a->m_buf = NULL;
    a->m_area = NULL;
    a->m_body = a->m_row = false;
    wlwin_menu(&a->win, menu);
}

/* Account INDEX was chosen in that list. */
static void acct_pick_event(struct app *a, int index)
{
    if (a->prompt != P_ACCOUNT || index >= a->nacct || index == a->acur || a->sending)
        return;
    if (a->f_leave != index + 1) {
        bool saved = card_autosave(a, true);
        if (!saved || card_hard(a) != a->f_snap) {
            a->f_leave = index + 1;
            if (saved)
                snprintf(a->f_err, sizeof(a->f_err), tr("The server settings are not saved. Press Save, or choose the account again to leave them."));
            return;
        }
    }
    a->edit_pending = index;
    a->edit_tab = a->f_tab;
}

/* The third page: the box of the signature. */
static struct box acct_sigbox(const struct wlcard *c)
{
    int y = c->y + 66, b = acct_check(c).y + 22;
    return (struct box){ c->x + WLCARD_PAD, y, c->w - 2 * WLCARD_PAD, b - y - LM_FONT_H - 8 };
}

static char *acct_buf(struct app *a, int k, size_t *max)
{
    if (k == 5) {                                               /* the port beside the server */
        if (max)
            *max = a->f_tab == 0 ? sizeof(a->f_port) : sizeof(a->f_sport);
        return a->f_tab == 0 ? a->f_port : a->f_sport;
    }
    char *b[2][4] = { { a->f_user, a->f_pass, a->f_host, a->f_name }, { a->f_shost, a->f_suser, a->f_fname, a->f_addr } };
    const size_t n[2][4] = { { sizeof(a->f_user), sizeof(a->f_pass), sizeof(a->f_host), sizeof(a->f_name) },
                             { sizeof(a->f_shost), sizeof(a->f_suser), sizeof(a->f_fname), sizeof(a->f_addr) } };
    if (max)
        *max = n[a->f_tab][k];
    return b[a->f_tab][k];
}

/* The server's row holds the port as well: field 5 is that port, the server is narrower. */
#define PORT_W 84
static struct box acct_rect(const struct app *a, const struct wlcard *c, int k)
{
    int row = k == 5 ? (a->f_tab == 0 ? 2 : 0) : k;
    struct box b = acct_field(c, row);
    if (k == 5) {
        b.x += b.w - PORT_W;
        b.w = PORT_W;
    } else if (row == (a->f_tab == 0 ? 2 : 0)) {
        b.w -= PORT_W + 10;
    }
    return b;
}

/* The fields of the page in the order of the Tab key (and 4, the box under them). */
static int card_step(const struct app *a, int dir)
{
    static const int T0[6] = { 0, 1, 2, 5, 3, 4 }, T1[6] = { 0, 5, 1, 2, 3, 4 };
    const int *t = a->f_tab == 0 ? T0 : T1;
    int i = 0;
    while (i < 5 && t[i] != a->f_focus)
        i++;
    return t[(i + dir + 6) % 6];
}

/* What sending will use with what the card holds now. */
static void card_target(const struct app *a, char *host, size_t hn, int *port, enum imap_security *sec)
{
    struct conf t;
    conf_defaults(&t);
    snprintf(t.host, sizeof(t.host), "%s", a->f_host);
    char *colon = strrchr(t.host, ':');
    if (colon)
        *colon = 0;
    t.sec = (enum imap_security)a->f_sec;
    snprintf(t.smtp_host, sizeof(t.smtp_host), "%s", a->f_shost);
    t.smtp_sec = a->f_ssec;
    smtp_target(&t, host, hn, port, sec);
}

/* The buttons of the card: Cancel, Add / Save; with an account that exists, Remove first (asked twice). The action of button k: 0 remove, 1 cancel, 2 save and connect. */
static int acct_nbtn(const struct app *a) { return !a->f_new && a->nacct > 0 ? 3 : 2; }
static int acct_action(const struct app *a, int k) { return acct_nbtn(a) == 3 ? k : k + 1; }

/* A drop of a colour; one that is on has a light ring. */
static void paint_drop(struct wlwin *w, struct box b, const char *label, uint32_t colour, bool on)
{
    if (on) {
        wlwin_drop(w, b.x - 2, b.y - 2, b.w + 4, b.h + 4, lm_button_radius((b.h + 4) / 2), lm_theme.on_colour);
        colour = lm_mix_rgb(colour, 0xffffff, 0.12);
    }
    wlcard_drop(w, b.x, b.y, b.w, b.h, colour, false, false, tr(label), lm_theme.on_colour);
}

static uint32_t tool_colour(int t, bool hot)
{
    uint32_t c, lit;
    switch (t) {
    case T_BOLD: case T_ITALIC: case T_UNDER: c = lm_theme.btn_blue, lit = lm_theme.btn_blue_lit; break;
    case T_SMALLER: case T_LARGER: case T_COLOR: case T_FONT: c = lm_theme.btn_purple, lit = lm_theme.btn_purple_lit; break;
    case T_ROWDEL: case T_COLDEL: c = lm_theme.btn_red, lit = lm_theme.btn_red_lit; break;
    case T_TABLE: case T_ROWADD: case T_COLADD: case T_SHADE: c = lm_theme.btn_green, lit = lm_theme.btn_green_lit; break;
    case T_TITLE: case T_LIST: case T_NUMBER: c = lm_theme.btn_teal, lit = lm_theme.btn_teal_lit; break;
    case T_QUOTE: case T_ALIGN: c = lm_theme.btn_deep_teal, lit = lm_theme.btn_deep_teal_lit; break;
    case T_LINK: case T_PICTURE: case T_SIZE: c = lm_theme.btn_green, lit = lm_theme.btn_green_lit; break;
    case T_SOURCE: case T_PLAIN: case T_REMIND: case T_TEMPLATE: c = lm_theme.btn_slate, lit = lm_theme.btn_slate_lit; break;
    default: c = lm_theme.btn_amber, lit = lm_theme.btn_amber_lit; break;
    }
    return hot ? lit : c;
}

/* A choice among a few (tabs, security, the provider) and the reading column's buttons: each has its colour, those not chosen a darker one. */
static void paint_pill(struct wlwin *w, struct box b, const char *label, bool on, bool hot)
{
    static const struct { const char *label; int kind; } KIND[] = {
        { N_("Incoming"), 1 }, { N_("Outgoing"), 2 }, { N_("Signature"), 3 }, { "SSL/TLS", 2 }, { "STARTTLS", 1 }, { N_("None"), 4 }, { N_("Gmail"), 5 }, { N_("Other"), 1 },
        { N_("Text"), 3 }, { "HTML", 3 }, { N_("Load pictures"), 4 },
    };
    int kind = 1;
    for (size_t i = 0; i < LM_ARRAY_LEN(KIND); i++)
        if (!strcmp(KIND[i].label, label))
            kind = KIND[i].kind;
    bool action = !strcmp(label, "Text") || !strcmp(label, "HTML") || !strcmp(label, "Load pictures");
    uint32_t c = kind == 2 ? lm_theme.btn_green : kind == 3 ? lm_theme.btn_purple : kind == 4 ? lm_theme.btn_orange : kind == 5 ? lm_theme.btn_red : lm_theme.btn_blue;
    if (!on && !action)
        c = lm_mix_rgb(c, lm_theme.background, 0.45);
    if (hot && !on)
        c = lm_mix_rgb(c, 0xffffff, 0.16);
    paint_drop(w, b, label, c, on);
}

/* The password the card's empty field stands for: what an unchanged account already has. NULL when there is none. */
static const char *kept_password(const struct app *a)
{
    if (a->f_new || !a->nacct)
        return NULL;
    char host[220];
    snprintf(host, sizeof(host), "%s", a->f_host);
    char *colon = strrchr(host, ':');
    if (colon && colon[1] >= '0' && colon[1] <= '9')
        *colon = 0;
    if (strcmp(host, a->cf.host) || strcmp(a->f_user, a->cf.user) || a->f_sec != (int)a->cf.sec)
        return NULL;                                            /* (another server or user: it has to be typed) */
    return a->pass_file ? tr("Password (saved; type to change it)") : a->cf.pass_cmd[0] ? tr("Password (from pass-cmd; type to change it)")
         : a->accts_pass[a->acur][0] ? tr("Password (in use until you quit; type to change it)") : NULL;
}

static void paint_account(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    card_rect(a, &c, 520, 500);
    wlcard_frame(w, &c, c.w, c.h, a->f_new ? tr("New mail account") : acct_has_pick(a) ? "" : tr("Mail account"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    if (acct_has_pick(a))
        paint_acct_pick(a, &c);
    paint_pill(w, acct_tab(&c, 0), tr("Incoming"), a->f_tab == 0, a->f_hover == 20);
    paint_pill(w, acct_tab(&c, 1), tr("Outgoing"), a->f_tab == 1, a->f_hover == 21);
    paint_pill(w, acct_tab(&c, 2), tr("Signature"), a->f_tab == 2, a->f_hover == 22);
    if (a->f_tab == 2) {
        struct box b = acct_sigbox(&c);
        wlwin_text(w, b.x, b.y - LM_FONT_H - 2, tr("Signature"), 1, lm_theme.text_dim, b.w);
        wlwin_round_fill(w, b.x, b.y, b.w, b.h, 6, lm_theme.accent);
        wlwin_round_fill(w, b.x + 1, b.y + 1, b.w - 2, b.h - 2, 5, lm_theme.field);
        wlarea_paint(&a->f_sig, w, b.x + 8, b.y + 6, b.w - 16, b.h - 12, true, lm_theme.text_bright, lm_theme.accent);
        wlwin_text(w, b.x, b.y + b.h + 6, a->f_err[0] ? a->f_err : tr("Put under new messages, replies and forwards."), 1, a->f_err[0] ? lm_theme.warn : lm_theme.text_dim, b.w);
        const char *sl[3] = { a->f_rm_ask ? N_("Sure?") : N_("Remove"), a->f_new ? N_("Cancel") : N_("Close"), a->f_new ? N_("Add") : N_("Save") };
        uint32_t sc[3] = { lm_theme.btn_red, lm_theme.btn_grey, lm_theme.btn_green };
        int sn = acct_nbtn(a);
        wlcard_buttons(w, &c, sl + (3 - sn), sn, sc + (3 - sn), a->f_hover >= 0 && a->f_hover < 10 ? a->f_hover : -1, a->f_down, lm_theme.on_colour);
        return;
    }
    char host[220];
    int port;
    enum imap_security eff;
    card_split(a, false);
    card_auto(a);
    card_target(a, host, sizeof(host), &port, &eff);
    const char *labels[2][4] = { { N_("E-mail address (or user name)"), N_("Password"), N_("Server (empty: found from the address)"), N_("Account name (empty: the address)") },
                                 { N_("Outgoing server (SMTP)"), N_("User name"), N_("Your name (the sender)"), N_("E-mail address") } };
    static const int SHOWN[5] = { 0, 1, 2, 3, 5 };
    for (int fi = 0; fi < 5; fi++) {
        int k = SHOWN[fi];
        struct box b = acct_rect(a, &c, k);
        bool secret = a->f_tab == 0 && k == 1;
        const char *kept = secret && !a->f_pass[0] ? kept_password(a) : NULL;
        int af = af_of(a, k);
        wlwin_text(w, b.x, b.y - LM_FONT_H - 2, kept ? kept : k == 5 ? tr("Port") : tr(labels[a->f_tab][k]), 1, lm_theme.text_dim, b.w);
        paint_field_c(w, b, acct_buf(a, k, NULL), a->f_focus == k, secret, af >= 0 && !af_own(a, af) ? lm_theme.text_dim : lm_theme.text_bright);
        for (int d = 0; kept && d < 8; d++)                    /* dots in grey: there is one, it is not shown */
            wlwin_round_fill(w, b.x + 16 + d * 11, b.y + b.h / 2 - 3, 6, 6, 3, lm_theme.text_dim);
    }
    static const char *const sec[3] = { "SSL/TLS", "STARTTLS", N_("None") };
    int cur = a->f_tab == 0 ? a->f_sec : (int)eff;
    for (int k = 0; k < 3; k++)
        paint_pill(w, acct_sec(&c, k), sec[k], cur == k, a->f_hover == 10 + k);
    int ny = c.y + 66 + 4 * acct_pitch(&c) + 40;
    const char *note = a->f_tab == 0 ? mailauto_note(a->f_host[0] ? a->f_host : a->f_user) : NULL;
    if (a->f_err[0])
        wlwin_text(w, c.x + WLCARD_PAD, ny, a->f_err, 1, a->au.pid ? lm_theme.text : lm_theme.warn, c.w - 32);
    else if (note)
        wlwin_text(w, c.x + WLCARD_PAD, ny, note, 1, lm_theme.warn, c.w - 32);
    else if (cur == 2)
        wlwin_text(w, c.x + WLCARD_PAD, ny, tr("Not encrypted: the password travels in the clear."), 1, lm_theme.warn, c.w - 32);
    else
        wlwin_text(w, c.x + WLCARD_PAD, ny, a->f_tab == 0 ? tr("The server's certificate is checked.") : tr("Grey = automatic; type to change it. The password is the incoming one."), 1,
                   lm_theme.text_dim, c.w - 32);
    bool on = a->f_tab == 0 ? a->f_remember : a->f_sent >= 0 ? a->f_sent : sent_default(a->f_host);
    struct box cb = acct_check(&c);
    wlwin_round_fill(w, cb.x, cb.y, 20, 20, 5, a->f_focus == 4 ? lm_theme.accent : lm_mix_rgb(lm_theme.background, lm_theme.text_dim, 0.5));
    wlwin_round_fill(w, cb.x + 1, cb.y + 1, 18, 18, 4, on ? lm_theme.accent : lm_theme.field);
    if (on) {
        wlrail_line(w, cb.x + 5, cb.y + 10, cb.x + 8, cb.y + 14, 2, lm_theme.on_colour);
        wlrail_line(w, cb.x + 8, cb.y + 14, cb.x + 15, cb.y + 5, 2, lm_theme.on_colour);
    }
    wlwin_text(w, cb.x + 30, cb.y + 2, a->f_tab == 0 ? tr("Remember the password (kept in a file only you can read)") : tr("Keep a copy of sent mail in the Sent folder"), 1,
               lm_theme.text, c.w - 80);
    if (a->f_tab < 2) {                                         /* the colour mark of the account */
        wlwin_text(w, c.x + WLCARD_PAD, acct_tagbox(&c, 0).y + 3, tr("Colour"), 1, lm_theme.text_dim, 70);
        for (int k = 0; k <= TAG_N; k++) {
            struct box b = acct_tagbox(&c, k);
            bool sel = a->f_tag == k;
            if (sel)
                wlwin_round_fill(w, b.x - 3, b.y - 3, b.w + 6, b.h + 6, (b.h + 6) / 2, lm_theme.text_bright);
            if (k == 0) {                                       /* none: an empty ring */
                wlwin_round_fill(w, b.x, b.y, b.w, b.h, b.h / 2, lm_theme.text_dim);
                wlwin_round_fill(w, b.x + 2, b.y + 2, b.w - 4, b.h - 4, (b.h - 4) / 2, lm_theme.field);
            } else {
                wlwin_round_fill(w, b.x, b.y, b.w, b.h, b.h / 2, TAG_COL[k - 1]);
            }
        }
    }
    const char *bl[3] = { a->f_rm_ask ? N_("Sure?") : N_("Remove"), a->f_new ? N_("Cancel") : N_("Close"), a->f_new ? N_("Add") : N_("Save") };
    uint32_t cols[3] = { lm_theme.btn_red, lm_theme.btn_grey, lm_theme.btn_green };
    int nb = acct_nbtn(a);
    wlcard_buttons(w, &c, bl + (3 - nb), nb, cols + (3 - nb), a->f_hover >= 0 && a->f_hover < 10 ? a->f_hover : -1, a->f_down, lm_theme.on_colour);
}
/* ---- the simple card for a new account: Gmail or other, the address and the password ---- */

#define ADD_W 480
#define ADD_H 384

static struct box add_prov(const struct wlcard *c, int k)
{
    int bw = (c->w - 2 * WLCARD_PAD - 36) / 4;
    return (struct box){ c->x + WLCARD_PAD + k * (bw + 12), c->y + 44, bw, 32 };
}

static struct box add_field(const struct wlcard *c, int k) { return (struct box){ c->x + WLCARD_PAD, c->y + 106 + k * 58, c->w - 2 * WLCARD_PAD, 30 }; }

static struct box add_check(const struct wlcard *c) { return (struct box){ c->x + WLCARD_PAD, c->y + 276, c->w - 2 * WLCARD_PAD, 22 }; }

static void paint_check(struct wlwin *w, struct box cb, bool on, bool focus, const char *label, int maxw)
{
    wlwin_round_fill(w, cb.x, cb.y, 20, 20, 5, focus ? lm_theme.accent : lm_mix_rgb(lm_theme.background, lm_theme.text_dim, 0.5));
    wlwin_round_fill(w, cb.x + 1, cb.y + 1, 18, 18, 4, on ? lm_theme.accent : lm_theme.field);
    if (on) {
        wlrail_line(w, cb.x + 5, cb.y + 10, cb.x + 8, cb.y + 14, 2, lm_theme.on_colour);
        wlrail_line(w, cb.x + 8, cb.y + 14, cb.x + 15, cb.y + 5, 2, lm_theme.on_colour);
    }
    wlwin_text(w, cb.x + 30, cb.y + 2, tr(label), 1, lm_theme.text, maxw);
}

#define APP_PASSWORDS "myaccount.google.com/apppasswords"

/* "lead" and the address of the page as a link: underlined, opened in the browser by a click. */
static void paint_app_link(struct app *a, int x, int y, const char *lead)
{
    struct wlwin *w = &a->win;
    wlwin_text(w, x, y, lead, 1, lm_theme.warn, 0);
    x += lm_font_text_width(lead);
    a->klink = (struct box){ x, y, lm_font_text_width(APP_PASSWORDS), LM_FONT_H + 3 };
    uint32_t col = a->f_hover == 30 ? lm_theme.text_bright : lm_theme.accent;
    wlwin_text(w, x, y, APP_PASSWORDS, 1, col, 0);
    wlwin_fill(w, x, y + LM_FONT_H + 1, a->klink.w, 1, col);
}

static void paint_add(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    card_rect(a, &c, ADD_W, ADD_H);
    wlcard_frame(w, &c, c.w, c.h, tr("Add account"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    paint_pill(w, add_prov(&c, 0), tr("Gmail"), a->f_gmail, a->f_hover == 20);
    paint_pill(w, add_prov(&c, 1), tr("Other"), !a->f_gmail && !a->f_outlook && !a->f_google, a->f_hover == 21);
    paint_pill(w, add_prov(&c, 2), tr("Outlook"), a->f_outlook, a->f_hover == 22);
    paint_pill(w, add_prov(&c, 3), tr("Gmail login"), a->f_google, a->f_hover == 23);
    const char *labels[2] = { a->f_gmail || a->f_google ? N_("Gmail address") : a->f_outlook ? N_("Outlook / Microsoft address") : N_("E-mail address"),
                              a->f_gmail ? N_("App password (16 letters)") : a->f_google ? N_("Client ID and client secret of your app at Google (with a space)") : a->f_outlook ? N_("Application (client) ID of your app at Microsoft") : N_("Password") };
    for (int k = 0; k < 2; k++) {
        struct box b = add_field(&c, k);
        wlwin_text(w, b.x, b.y - LM_FONT_H - 3, labels[k], 1, lm_theme.text_dim, b.w);
        paint_field(w, b, k ? a->f_pass : a->f_user, a->f_focus == k, k == 1 && !a->f_outlook && !a->f_google);
    }
    int ny = c.y + 208, tw = c.w - 2 * WLCARD_PAD;
    const char *note = mailauto_note(a->f_gmail ? "gmail.com" : a->f_user);
    a->klink = (struct box){ 0, 0, 0, 0 };
    if (a->f_err[0]) {
        wlwin_text(w, c.x + WLCARD_PAD, ny, a->f_err, 1, a->au.pid ? lm_theme.text : lm_theme.warn, tw);
        if (a->f_gmail)
            paint_app_link(a, c.x + WLCARD_PAD, ny + LM_FONT_H + 3, tr("Make an app password: "));
    } else if (a->f_google) {
        wlwin_text(w, c.x + WLCARD_PAD, ny, tr("No password here: Google asks for it on its own page. You need an app of"), 1, lm_theme.text, tw);
        wlwin_text(w, c.x + WLCARD_PAD, ny + LM_FONT_H + 3, tr("your own (Google Cloud, a \"Desktop app\" client); its ID and secret go above."), 1, lm_theme.text, tw);
    } else if (a->f_outlook) {
        wlwin_text(w, c.x + WLCARD_PAD, ny, tr("No password here: Microsoft asks for it on its own page. You need an app"), 1, lm_theme.text, tw);
        wlwin_text(w, c.x + WLCARD_PAD, ny + LM_FONT_H + 3, tr("registered at Microsoft (Entra, public client); its ID goes above (see Help)."), 1, lm_theme.text, tw);
    } else if (a->f_gmail) {
        wlwin_text(w, c.x + WLCARD_PAD, ny, tr("Not your usual password. Turn on 2-Step Verification, then"), 1, lm_theme.text, tw);
        paint_app_link(a, c.x + WLCARD_PAD, ny + LM_FONT_H + 3, tr("make one at "));
    } else {
        wlwin_text(w, c.x + WLCARD_PAD, ny, tr("The servers are found from your address."), 1, lm_theme.text_dim, tw);
        if (note && strstr(note, APP_PASSWORDS))
            paint_app_link(a, c.x + WLCARD_PAD, ny + LM_FONT_H + 3, tr("Google needs an app password: "));
        else if (note)
            wlwin_text(w, c.x + WLCARD_PAD, ny + LM_FONT_H + 3, note, 1, lm_theme.warn, tw);
    }
    paint_check(w, add_check(&c), a->f_remember, a->f_focus == 2, a->f_outlook || a->f_google ? tr("Remember the sign-in") : tr("Remember the password"), c.w - 80);
    const char *bl[3] = { N_("By hand"), N_("Cancel"), N_("Add") };
    uint32_t cols[3] = { lm_theme.btn_blue, lm_theme.btn_grey, lm_theme.btn_green };
    wlcard_buttons(w, &c, bl, 3, cols, a->f_hover >= 0 && a->f_hover < 10 ? a->f_hover : -1, a->f_down, lm_theme.on_colour);
}

static void paint_confirm(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    card_rect(a, &c, 440, 190);
    wlcard_frame(w, &c, c.w, c.h, a->ask_empty ? (a->fsel >= 0 && a->fsel < a->nfo && (a->fo[a->fsel].attr & IMAP_F_JUNK) ? tr("Empty the junk folder?") : tr("Empty the trash?")) : tr("Delete for ever?"), lm_theme.btn_red, lm_theme.background, lm_theme.text_bright);
    if (a->ask_empty) {
        char t[120];
        snprintf(t, sizeof(t), trn("%ld message will be removed from the server.", "%ld messages will be removed from the server.", a->exists), a->exists);
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 56, t, 1, lm_theme.text, c.w - 32);
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 56 + LM_FONT_H + 8, tr("This cannot be undone."), 1, lm_theme.text_bright, c.w - 32);
        const char *el[2] = { N_("Cancel"), N_("Empty") };
        uint32_t ec[2] = { lm_theme.btn_grey, lm_theme.btn_red };
        wlcard_buttons(w, &c, el, 2, ec, a->ask_hover, a->ask_down, lm_theme.on_colour);
        return;
    }
    const char *s = a->msel >= 0 && a->msel < a->nms ? a->ms[a->msel].subject : "";
    char many[64];
    snprintf(many, sizeof(many), trn("%d letter", "%d letters", a->nmark), a->nmark);
    wlwin_text(w, c.x + WLCARD_PAD, c.y + 56, a->nmark ? tr("These will be removed from the server:") : tr("This message will be removed from the server:"), 1, lm_theme.text, c.w - 32);
    wlwin_text_bold(w, c.x + WLCARD_PAD, c.y + 56 + LM_FONT_H + 8, a->nmark ? many : s[0] ? s : tr("(no subject)"), 1, lm_theme.text_bright, c.w - 32);
    const char *bl[2] = { N_("Cancel"), N_("Delete") };
    uint32_t cols[2] = { lm_theme.btn_grey, lm_theme.btn_red };
    wlcard_buttons(w, &c, bl, 2, cols, a->ask_hover, a->ask_down, lm_theme.on_colour);
}

static const char *const HP_MAIL[] = {
    "# Mail",
    N_("This reads the mail of one IMAP account: the folders at the left, the messages of the chosen folder in the middle, the message at the right."),
    N_("- Choose a message and it opens; the dot before it goes away."),
    N_("- The envelope button marks it unread again, the star keeps it in sight, the bin moves it to the trash (a message that is in the trash, or an account with no trash, asks before it is deleted for ever)."),
    N_("- Under an invitation to a meeting: Accept, Maybe or Decline sends the answer to the organizer and puts the event into the calendar (Decline takes it out)."),
    N_("- Ctrl+G (or the right button's menu) finds words in the letter that is open: the place is marked, Enter goes to the next one, Shift+Enter back, Esc ends. Ctrl+F searches the folder."),
    N_("- Text of a letter is marked by dragging over it (Ctrl+A: all of it, Esc: none) and copied with Ctrl+C or the right button's menu. A link opens when the button comes up without having moved."),
    N_("- The button beside the magnifying glass shows conversations: a letter and its answers in one row, with their number. A click (or Right) shows the others, a click on the number (or Left) hides them. Delete takes the one letter that is chosen."),
    N_("- The round button over the list (or O) shows only the letters not read yet."),
    N_("- Ctrl + click chooses several letters, Shift + click everything from the last click: Delete, moving, Read / unread and Star then do all of them; Esc lets go."),
    N_("- A folder that has folders inside it has a small triangle: a click on it folds them away or lists them again (the unread mail inside shows on the folded one)."),
    N_("- The right button on a folder (or on the account's name) makes, renames and deletes folders; the special ones (INBOX, Sent, Trash...) stay."),
    N_("- A letter goes to another folder by dragging it there, with M, or with \"Move to...\" of the right button's menu on its row."),
    N_("- Settings (Ctrl+,) has the switches in one place: notifications, the card, conversations, keeping mail on this computer, when an opened letter becomes read, the senders whose pictures are always loaded, and the account."),
    N_("- Settings, \"Card on the desktop\": the unread mail on the desktop, a click opens the letter."),
    N_("- Settings, \"New mail notifications\". They come with this window closed too, for every account whose password is remembered (or has pass-cmd): at once where the server can IDLE, else once a minute."),
    N_("- Over a letter: Reply, All, Forward, Delete and Move. Ctrl+Enter in the search line looks in every folder (a click on a hit opens it where it is)."),
    N_("- Settings, \"Rules...\": what is done with a new letter of the INBOX (move it, mark it read, star it, delete it, junk it) when its sender, receiver or subject has some words; the first rule that fits wins. A letter's right-button menu \"Block sender\" makes a rule that sends its sender's letters to the junk folder."),
    N_("- With no connection the folders and the letters that were read before can still be read (the Refresh button tries again)."),
    N_("- Outlook / Hotmail: the Add card's Outlook button. Microsoft wants an app of your own: register one at Microsoft Entra (public client, allow public client flows, permissions IMAP.AccessAsUser.All, SMTP.Send, offline_access) and paste its Application (client) ID in the card; the password is typed at Microsoft's page with a code. \"Remember the sign-in\" keeps the login in ~/.config/mellagui/mail-oauth (only you can read it)."),
    N_("- A paperclip row of buttons above the text holds the attachments: a click saves one in the Downloads folder."),
    N_("- Writing: select words with the mouse or Shift and the arrows, then B, I, U (Ctrl+B, I, U), A- / A+ (size), Color, Title, List, Quote, Left / Centre / Right or Link (Ctrl+K). Files dragged onto the writing window are attached; a picture let go over the words goes into them. Picture puts a picture into the text (a copied screenshot can be pasted too; a large photo is made smaller); click it and Resize changes its width. Ctrl+Z takes back. A message with none of these is sent as plain text."),
    N_("- A letter in HTML is shown as a page. Text (H) shows it as plain text. Pictures on the net are fetched only when you press Load pictures (I): a letter that loads them by itself tells its sender that you read it. Always, beside it, fetches them for this sender without asking; Ask for pictures takes that back."),
    N_("- The bar at the bottom shows where a link goes before you click it; web links open in the browser, mail addresses in the writing window."),
    N_("- In the writing window Attach (Ctrl+O) opens the folder list: click a file and Attach, or mark several with Ctrl / Shift click. The x on a file takes it off. 20 MB together at most. A forwarded message takes the files of the original with it."),
    N_("- Save draft (Ctrl+S) keeps the message in the Drafts folder on the server. Open a draft there and press Edit draft (or Enter): when it is sent or saved again, the old one goes."),
    N_("- A signature is written on the Signature page of the account card; it is put under every new message, reply and forward."),
    "",
    N_("- The pencil button (Ctrl+N) writes a new message. R replies to the one you are reading (Shift+R to everyone on it), F forwards it. The window that opens holds To, Cc, Subject and the text; Ctrl+Enter sends. Several addresses are separated by commas."),
    N_("- A sent message is also kept in the Sent folder, where the server does not do that itself."),
};
static const char *const HP_KEYS[] = {
    "# Keys",
    N_("|Up Down|The previous / next message"),
    N_("|Ctrl+Up Down|The previous / next folder (not those folded away)"),
    N_("|PageUp PageDown Space|Scroll the text"),
    "|U|Read / unread",
    "|S|Star",
    N_("|Delete|Move to the trash"),
    N_("|H  I|HTML page or plain text; load the pictures from the net"),
    N_("|Ctrl+N|A new message"),
    N_("|R  Shift+R  F|Reply, reply to all, forward"),
    N_("|Ctrl+Enter|Send (in the writing window); Tab moves between its fields"),
    N_("|Ctrl+S  Ctrl+O|Save a draft, attach files (in the writing window)"),
    N_("|Enter|Edit the draft that is shown (in Drafts)"),
    N_("|Ctrl+1 ... Ctrl+9|The account with that number"),
    N_("|F5|Look for new mail (it is done every half a minute anyway)"),
    N_("|F1|This help"),
    N_("|Ctrl+Q|Quit"),
};
static const char *const HP_ACCOUNT[] = {
    "# Accounts",
    N_("Up to 8 accounts. Each has its name above its folders: a click on another one goes there, a click on the one in use folds its folders away. Settings (Ctrl+,), \"Add...\" adds an account; \"Edit...\" edits the one in use; its Remove button (asked twice) takes it off this computer, the mail stays on the server."),
    N_("Settings, \"Add account...\" asks only for Gmail or other, your address and password: the servers are looked for by themselves (only the domain is asked about). If they are not found, or with \"By hand\", the whole card opens."),
    N_("- Gmail: turn on 2-Step Verification in your Google account, make an app password at myaccount.google.com/apppasswords and use it here. iCloud and Yahoo want one too. Outlook / Hotmail do not work yet (OAuth2)."),
    N_("An account has a name of your choice, the server, your user name and the password. Port 993 with SSL/TLS is what most providers want; STARTTLS is port 143."),
    N_("- The certificate of the server is checked. A server that fails it is refused, and the reason is shown."),
    N_("- The password is asked for again at every start unless you let it be remembered: the box under the fields keeps it in ~/.config/mellagui/mail-password, a file only you can read (and only after the login has worked). Safer: put a line `pass-cmd=COMMAND` in ~/.config/mellagui/mail.conf; the first line the command prints is the password (`pass show mail`, `secret-tool lookup service mail`)."),
    N_("- Sending uses the same user name and password. The sending server is made from the receiving one (imap.example.com -> smtp.example.com, port 465 with SSL/TLS). All of this can be changed on the Outgoing page of the account card (PageUp / PageDown or the pills at its top): the server and port, the security, another user name, your name, your address (when the user name is not one) and whether a copy is kept in Sent."),
    N_("- Providers that want an app password (Gmail, iCloud) need one made on their side."),
};
static const struct wlhelp_page HELP[] = {
    { N_("Mail"), HP_MAIL, WLHELP_N(HP_MAIL) },
    { N_("Keys"), HP_KEYS, WLHELP_N(HP_KEYS) },
    { N_("Account"), HP_ACCOUNT, WLHELP_N(HP_ACCOUNT) },
};

static void help_rect(const struct app *a, struct wlcard *c) { card_rect(a, c, 820, 540); }

static void paint_help(struct app *a)
{
    struct wlcard c;
    help_rect(a, &c);
    wlcard_frame(&a->win, &c, c.w, c.h, tr("Mail - help"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    wlhelp_paint(&a->help, &a->win, &c, a->px, a->py, a->has_pointer);
    const char *label[1] = { N_("Close") };
    uint32_t colour[1] = { lm_theme.btn_blue };
    wlcard_buttons(&a->win, &c, label, 1, colour, a->help_hover, a->help_down, lm_theme.on_colour);
}

/* ================================================================ writing ================================================================ */

struct cgeo {
    struct wlcard c;
    struct box f[5], body, text, bcc_chip, from;  /* To, Cc, Subject, (unused), Bcc; the "Bcc" chip; the box of the text, and where its lines go */
    int att_y, att_w, status_y;         /* the attached files: rows of four under the text */
    struct box tool[T_COUNT];
    struct box orig;                    /* the chip of the quoted letter */                /* the buttons of the looks (w = 0: not shown) */
    struct box swatch;                  /* the row of colours (w = 0: closed) */
};

static const char *const TOOL[T_COUNT] = { "B", "I", "U", N_("Title"), N_("List"), "1. 2.", N_("Quote"), N_("Link"), N_("Picture"), N_("Undo"), N_("Redo"), N_("Resize"), "A-", "A+", N_("Color"), N_("Right"), N_("Serif"), N_("Table"), N_("+Row"), N_("-Row"), N_("+Col"), N_("-Col"), N_("Shade"), "HTML", N_("Remind"), N_("Template"), N_("Plain text") };
/* How they stand: rows of groups. The looks of the words and of the paragraph; what goes into the letter and undo, with what is about the whole letter at
 * the right edge; and a row of its own for what only a picture or a table has. -1 starts a group, -2 a row, -3 what stands at the right. */
static const int TOOL_ORDER[] = { T_BOLD, T_ITALIC, T_UNDER, -1, T_FONT, T_SMALLER, T_LARGER, T_COLOR, -1, T_TITLE, T_LIST, T_NUMBER, T_QUOTE, T_ALIGN, -2,
                                  T_LINK, T_PICTURE, T_TABLE, -1, T_UNDO, T_REDO, -3, T_TEMPLATE, T_REMIND, T_PLAIN, T_SOURCE, -2,
                                  T_SIZE, -1, T_ROWADD, T_ROWDEL, T_COLADD, T_COLDEL, T_SHADE };

static const char *const REMIND_LABEL[4] = { N_("Remind: off"), N_("Remind: 1 day"), N_("Remind: 3 days"), N_("Remind: 7 days") };
static const int REMIND_DAYS[4] = { 0, 1, 3, 7 };

static bool tool_shown(const struct app *a, int i)
{
    if (a->c_src)
        return i == T_SOURCE || i == T_REMIND || i == T_TEMPLATE;
    if (a->c_plain)
        return i == T_PLAIN || i == T_UNDO || i == T_REDO || i == T_REMIND || i == T_TEMPLATE;
    if (i == T_SIZE)
        return me_image_selected(&a->ed);
    return !(i >= T_ROWADD && i <= T_SHADE) || me_in_table(&a->ed);
}

/* As wide as the longest it can say: the buttons do not move when "Left" becomes "Centre". */
static int tool_w(int i)
{
    int w = wlcard_text_w(tr(TOOL[i]));
    if (i == T_ALIGN)
        w = LM_MAX(wlcard_text_w(tr("Centre")), LM_MAX(wlcard_text_w(tr("Left")), wlcard_text_w(tr("Right"))));
    else if (i == T_FONT)
        w = LM_MAX(wlcard_text_w(tr("Sans")), LM_MAX(wlcard_text_w(tr("Serif")), wlcard_text_w(tr("Mono"))));
    else if (i == T_SOURCE)
        w = LM_MAX(w, wlcard_text_w(tr("Editor")));
    else if (i == T_REMIND)
        for (int k = 0; k < 4; k++)
            w = LM_MAX(w, wlcard_text_w(tr(REMIND_LABEL[k])));
    return LM_MAX(30, w + 16);
}

static void compose_geo(const struct app *a, struct cgeo *g)
{
    card_rect(a, &g->c, 780, 600);
    const struct wlcard *c = &g->c;
    int fx = c->x + WLCARD_PAD + 64, fw = c->w - 2 * WLCARD_PAD - 64;
    int y = c->y + WLCARD_TITLE_H + 14;
    g->from = (struct box){ 0, 0, 0, 0 };
    if (a->nacct >= 2) {                                        /* "From": which account sends it */
        g->from = (struct box){ fx, y, fw, 30 };
        y += 38;
    }
    bool bcc = a->c_bcc_on || a->c_bcc[0];
    g->f[0] = (struct box){ fx, y, fw, 30 };
    g->f[1] = (struct box){ fx, y + 38, fw - (bcc ? 0 : 56), 30 };
    g->f[4] = bcc ? (struct box){ fx, y + 76, fw, 30 } : (struct box){ 0, 0, 0, 0 };
    g->f[2] = (struct box){ fx, y + (bcc ? 114 : 76), fw, 30 };
    g->f[3] = (struct box){ 0, 0, 0, 0 };
    g->bcc_chip = bcc ? (struct box){ 0, 0, 0, 0 } : (struct box){ fx + fw - 50, y + 38 + 2, 50, 26 };
    int rows = (a->c_natt + 3) / 4;
    int ty = y + (bcc ? 4 : 3) * 38 + 2, tx = c->x + WLCARD_PAD;
    memset(g->tool, 0, sizeof(g->tool));
    int left = tx, right = c->x + c->w - WLCARD_PAD, gap = 0, order_n = (int)LM_ARRAY_LEN(TOOL_ORDER);
    for (int n = 0; n < order_n; n++) {
        int i = TOOL_ORDER[n];
        if (i == -1) {
            gap = tx > left ? 12 : 0;
            continue;
        }
        if (i == -2) {
            if (tx > left)
                tx = left, ty += 30;
            gap = 0;
            continue;
        }
        if (i == -3) {                                          /* up to the end of the row: against the right edge, on the next row when there is no room */
            int need = -4;
            for (int k = n + 1; k < order_n && TOOL_ORDER[k] != -2; k++)
                if (TOOL_ORDER[k] >= 0 && tool_shown(a, TOOL_ORDER[k]))
                    need += tool_w(TOOL_ORDER[k]) + 4;
            if (tx > left && tx + 12 + need > right)
                ty += 30;
            tx = LM_MAX(left, right - need);
            gap = 0;
            continue;
        }
        if (!tool_shown(a, i))
            continue;
        int w = tool_w(i);
        tx += gap;
        gap = 0;
        if (tx + w > right) {
            tx = left;
            ty += 30;
        }
        g->tool[i] = (struct box){ tx, ty, w, 26 };
        tx += w + 4;
    }
    if (tx == left)
        ty -= 30;                                               /* (the last row stayed empty) */
    g->swatch = (struct box){ 0, 0, 0, 0 };
    if (a->c_colors) {
        g->swatch = (struct box){ c->x + WLCARD_PAD, ty + 30, ME_NCOLORS * 34, 26 };
        ty += 30;
    }
    g->orig = (struct box){ 0, 0, 0, 0 };
    if (a->c_orig) {
        g->orig = (struct box){ c->x + WLCARD_PAD, ty + 30, c->w - 2 * WLCARD_PAD, 26 };
        ty += 30;
    }
    int by = ty + 32, bb = c->y + c->h - WLCARD_PAD - WLCARD_BTN_H - 34 - rows * 30;
    g->body = (struct box){ c->x + WLCARD_PAD, by, c->w - 2 * WLCARD_PAD, LM_MAX(bb - by, 40) };
    g->text = (struct box){ g->body.x + 2, g->body.y + 2, g->body.w - 4 - wlsbar_w() - 2, g->body.h - 4 };
    g->att_y = bb + 4;
    g->att_w = (g->body.w - 3 * 8) / 4;
    g->status_y = bb + rows * 30 + 8;
}

static struct box catt_box(const struct cgeo *g, int i) { return (struct box){ g->body.x + (i % 4) * (g->att_w + 8), g->att_y + (i / 4) * 30, g->att_w, 26 }; }

static const char *pick_base(void);

/* ---- the address book ---- */

static void book_path(char *out, size_t n)
{
    const char *x = getenv("XDG_DATA_HOME"), *h = getenv("HOME");
    if (x && x[0] == '/')
        snprintf(out, n, "%s/mellagui/contacts.vcf", x);
    else
        snprintf(out, n, "%s/.local/share/mellagui/contacts.vcf", h && h[0] == '/' ? h : "/tmp");
}

static void book_load(struct app *a)
{
    char p[PATH_MAX];
    book_path(p, sizeof(p));
    mb_load(&a->book, p);
}

static void book_save(struct app *a)
{
    char p[PATH_MAX];
    book_path(p, sizeof(p));
    if (!mb_save(&a->book, p))
        say(a, tr("The contacts could not be saved"));
}

/* The row that was chosen stands in the fields. */
static void book_pick_row(struct app *a, int i)
{
    a->b_sel = i >= 0 && i < a->book.n ? i : -1;
    memset(&a->b_e, 0, sizeof(a->b_e));
    if (a->b_sel >= 0)
        a->b_e = a->book.v[i];
    for (int k = 0; k < MB_FIELDS; k++) {
        size_t n;
        wltext_end(mb_field(&a->b_e, k, &n));
    }
    wlarea_set(&a->b_note, a->b_e.note);
    a->b_note.top = 0;
}

/* What the note's area holds is the entry's note. */
static void note_synced(struct app *a)
{
    snprintf(a->b_e.note, sizeof(a->b_e.note), "%s", wlarea_text(&a->b_note));
}

/* Who the open letter is from (in one of your own: whom it went to); false = nobody to keep. */
static bool contact_of_letter(const struct app *a, char *name, size_t nn, char *addr, size_t an)
{
    if (!a->have_cur || !a->cur.from)
        return false;
    char n[200], m[256];
    mm_address(a->cur.from, n, sizeof(n), m, sizeof(m));
    const char *me = my_address(a);
    if (!strcasecmp(m, me) && a->cur.to) {
        char list[1][256];
        if (mm_addresses(a->cur.to, list, 1) != 1 || !strcasecmp(list[0], me))
            return false;
        snprintf(m, sizeof(m), "%s", list[0]);
        n[0] = 0;
    } else if (!strcasecmp(m, me)) {
        return false;
    }
    if (!strchr(m, '@'))
        return false;
    if (name)
        snprintf(name, nn, "%s", n);
    if (addr)
        snprintf(addr, an, "%s", m);
    return true;
}

#define BOOK_ROW 40

static int book_rows(const struct app *a);

static void book_open(struct app *a)
{
    book_load(a);                                               /* (another program may have written it) */
    a->prompt = P_BOOK;
    a->b_pick = false;
    a->b_msg[0] = 0;
    a->b_top = 0;
    a->b_focus = 0;
    a->b_hover = a->b_down = a->b_grab = -1;
    book_pick_row(a, -1);
    char name[200], addr[256];
    if (a->feed < 0 && contact_of_letter(a, name, sizeof(name), addr, sizeof(addr))) {       /* who wrote the open letter */
        int i = mb_find(&a->book, addr);
        if (i >= 0) {
            book_pick_row(a, i);
            a->b_top = LM_CLAMP(i - book_rows(a) / 2, 0, LM_MAX(a->book.n - book_rows(a), 0));
        } else {
            snprintf(a->b_e.name, sizeof(a->b_e.name), "%.119s", name);
            snprintf(a->b_e.addr, sizeof(a->b_e.addr), "%.199s", addr);
            wltext_end(a->b_e.name);
            wltext_end(a->b_e.addr);
            a->b_focus = MB_PHONE;                              /* (the name and the address are there) */
        }
    }
    a->win.redraw = true;
}

static void book_keep(struct app *a)
{
    int i = mb_put(&a->book, &a->b_e, a->b_sel);
    if (i < 0) {
        snprintf(a->b_msg, sizeof(a->b_msg), tr("Type an address like name@example.com"));
        return;
    }
    book_save(a);
    book_pick_row(a, i);
    snprintf(a->b_msg, sizeof(a->b_msg), tr("Kept"));
}

static void book_delete(struct app *a)
{
    if (a->b_sel < 0)
        return;
    mb_remove(&a->book, a->b_sel);
    book_save(a);
    book_pick_row(a, -1);
    snprintf(a->b_msg, sizeof(a->b_msg), tr("Removed"));
}

/* A new message to the one in the fields. */
static void book_write(struct app *a)
{
    struct mb_entry e = a->b_e;
    if (!strchr(e.addr, '@') || a->phase != PH_ONLINE)
        return;
    a->prompt = P_NONE;
    compose_open(a, 0);
    mb_format(&e, a->c_to, sizeof(a->c_to));
    wltext_end(a->c_to);
    a->c_focus = 2;
}

static void book_import(struct app *a, const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    char *d = fd < 0 ? NULL : malloc(4 << 20);
    ssize_t n = d ? read(fd, d, 4 << 20) : -1;
    if (fd >= 0)
        close(fd);
    if (n < 0) {
        snprintf(a->b_msg, sizeof(a->b_msg), tr("The file cannot be read"));
    } else {
        int got = mb_import(&a->book, d, (size_t)n);
        if (got)
            book_save(a);
        snprintf(a->b_msg, sizeof(a->b_msg), trn("%d new address", "%d new addresses", got), got);
        book_pick_row(a, -1);
    }
    free(d);
}

struct bgeo { struct wlcard c; struct box list, f[MB_FIELDS]; int vis; };

static void book_geo(const struct app *a, struct bgeo *g)
{
    card_rect(a, &g->c, 720, 448);
    const struct wlcard *c = &g->c;
    int x = c->x + WLCARD_PAD, wd = c->w - 2 * WLCARD_PAD;
    int top = c->y + WLCARD_TITLE_H + 10, h = c->y + c->h - WLCARD_PAD - WLCARD_BTN_H - 28 - top;
    g->list = (struct box){ x, top, LM_MIN(260, wd * 2 / 5), h };                  /* the contacts on the left, the chosen one on the right */
    int fx = x + g->list.w + 12 + 74, step = LM_MIN(32, (h - 56) / MB_NOTE);
    for (int k = 0; k < MB_FIELDS; k++)
        g->f[k] = (struct box){ fx, top + k * step, x + wd - fx, step - 4 };
    g->f[MB_NOTE].h = top + h - g->f[MB_NOTE].y;                                   /* the note has the rest */
    g->vis = LM_MAX(1, (g->list.h - 4) / BOOK_ROW);
}

static int book_rows(const struct app *a)
{
    struct bgeo g;
    book_geo(a, &g);
    return g.vis;
}

#define NOTE_LH (LM_FONT_H + 4)

/* Where the note's text is, and how wide: beside the scroll bar. */
static struct box note_text(const struct bgeo *g)
{
    struct box b = g->f[MB_NOTE];
    return (struct box){ b.x + 8, b.y + 4, b.w - 16 - wlsbar_w(), b.h - 8 };
}

static struct wlsbar note_bar(struct app *a, const struct bgeo *g)
{
    struct box b = g->f[MB_NOTE], t = note_text(g);
    return (struct wlsbar){ b.x + b.w - wlsbar_w() - 2, b.y + 2, wlsbar_w(), b.h - 4, wlarea_lines(&a->b_note, t.w), LM_MAX(1, t.h / NOTE_LH), a->b_note.top };
}

static struct wlsbar book_bar(const struct app *a, const struct bgeo *g)
{
    return (struct wlsbar){ g->list.x + g->list.w - wlsbar_w() - 2, g->list.y + 2, wlsbar_w(), g->list.h - 4, a->book.n, g->vis, a->b_top };
}

static const char *const BOOK_BTN[] = { N_("Import"), N_("Remove"), N_("Write"), N_("Close"), N_("Keep") };

static void book_field(struct app *a, struct box b, const char *label, const char *text, bool focus)
{
    struct wlwin *w = &a->win;
    wlwin_text(w, b.x - 74, b.y + (b.h - LM_FONT_H) / 2, tr(label), 1, lm_theme.text_dim, 70);
    wlwin_round_fill(w, b.x, b.y, b.w, b.h, 8, focus ? lm_theme.accent : lm_theme.button);
    wlwin_round_fill(w, b.x + 1, b.y + 1, b.w - 2, b.h - 2, 7, lm_theme.field);
    wltext_paint(w, b.x + 8, b.y + (b.h - LM_FONT_H) / 2, b.w - 16, text, focus, lm_theme.text_bright, lm_theme.accent, lm_theme.text_bright);
}

struct bpick { struct box field; int ly, rows; };

static void book_pick_geo(const struct bgeo *g, struct bpick *p)
{
    p->field = (struct box){ g->list.x, g->list.y, g->list.w, 30 };
    p->ly = g->list.y + 40;
    p->rows = LM_MAX(3, (g->c.y + g->c.h - WLCARD_PAD - p->ly - 8) / WLPICKER_ROW_H);
}

static void paint_book(struct app *a)
{
    struct wlwin *w = &a->win;
    struct bgeo g;
    book_geo(a, &g);
    wlcard_frame(w, &g.c, g.c.w, g.c.h, a->b_pick ? tr("Import a vCard file (.vcf)") : tr("Contacts"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    if (a->b_pick) {
        struct bpick p;
        book_pick_geo(&g, &p);
        wlwin_round_fill(w, p.field.x, p.field.y, p.field.w, p.field.h, 8, lm_theme.accent);
        wlwin_round_fill(w, p.field.x + 1, p.field.y + 1, p.field.w - 2, p.field.h - 2, 7, lm_theme.field);
        wltext_paint(w, p.field.x + 8, p.field.y + 7, p.field.w - 16, a->b_path, true, lm_theme.text_bright, lm_theme.accent, lm_theme.text_bright);
        wlpicker_paint(w, &a->pk, pick_base(), a->b_path, p.field.x, p.ly, p.field.w, p.rows, a->px, a->py, a->has_pointer);
        return;
    }
    wlwin_round_fill(w, g.list.x, g.list.y, g.list.w, g.list.h, 8, lm_theme.field);
    if (!a->book.n)
        wlwin_text(w, g.list.x + 12, g.list.y + 12, tr("Nobody yet"), 1, lm_theme.text_dim, g.list.w - 24);
    struct wlsbar sb = book_bar(a, &g);
    int rw = g.list.w - 8 - (wlsbar_on(&sb) ? wlsbar_w() : 0);
    for (int k = 0; k < g.vis && a->b_top + k < a->book.n; k++) {
        int i = a->b_top + k, y = g.list.y + 2 + k * BOOK_ROW;
        if (i == a->b_sel)
            wlwin_round_fill(w, g.list.x + 4, y, rw, BOOK_ROW - 2, 7, lm_mix_rgb(lm_theme.background, lm_theme.accent, 0.35));
        const struct mb_entry *e = &a->book.v[i];
        wlwin_text(w, g.list.x + 12, y + 3, e->name[0] ? e->name : e->addr, 1, lm_theme.text_bright, rw - 16);
        char under[340];
        snprintf(under, sizeof(under), "%s%s%s", e->name[0] ? e->addr : "", e->name[0] && e->org[0] ? ", " : "", e->org);
        wlwin_text(w, g.list.x + 12, y + 3 + LM_FONT_H + 1, under, 1, lm_theme.text_dim, rw - 16);
    }
    wlsbar_paint(w, &sb, a->b_grab >= 0);
    static const char *const LABEL[MB_FIELDS] = { N_("Name"), "E-mail", N_("Phone"), N_("Company"), N_("Address"), N_("Birthday"), N_("Web"), N_("Note") };
    for (int k = 0; k < MB_NOTE; k++) {
        size_t n;
        book_field(a, g.f[k], LABEL[k], mb_field(&a->b_e, k, &n), a->b_focus == k);
    }
    struct box nb = g.f[MB_NOTE], nt = note_text(&g);
    wlwin_text(w, nb.x - 74, nb.y + 8, tr(LABEL[MB_NOTE]), 1, lm_theme.text_dim, 70);
    wlwin_round_fill(w, nb.x, nb.y, nb.w, nb.h, 8, a->b_focus == MB_NOTE ? lm_theme.accent : lm_theme.button);
    wlwin_round_fill(w, nb.x + 1, nb.y + 1, nb.w - 2, nb.h - 2, 7, lm_theme.field);
    wlarea_paint(&a->b_note, w, nt.x, nt.y, nt.w, nt.h, a->b_focus == MB_NOTE, lm_theme.text_bright, lm_theme.accent);
    struct wlsbar ns = note_bar(a, &g);
    wlsbar_paint(w, &ns, a->b_ngrab >= 0);
    wlwin_text(w, g.list.x, g.list.y + g.list.h + 8, a->b_msg, 1, lm_theme.text_dim, g.c.w - 2 * WLCARD_PAD);
    const uint32_t col[] = { lm_theme.btn_teal, a->b_sel >= 0 ? lm_theme.btn_red : lm_theme.control_idle,
                             strchr(a->b_e.addr, '@') && a->phase == PH_ONLINE ? lm_theme.btn_blue : lm_theme.control_idle, lm_theme.btn_slate, lm_theme.btn_green };
    wlcard_buttons(w, &g.c, BOOK_BTN, 5, col, a->b_hover, a->b_down, lm_theme.on_colour);
}

/* The file that the path names: a folder is entered, a file imported. */
static void book_take(struct app *a)
{
    char full[PATH_MAX];
    lm_resolve_path(pick_base(), a->b_path, full, sizeof(full));
    struct stat st;
    if (stat(full, &st) != 0)
        return;
    if (S_ISDIR(st.st_mode)) {
        size_t n = strlen(a->b_path);
        if (n && a->b_path[n - 1] != '/' && n + 2 < sizeof(a->b_path))
            strcpy(a->b_path + n, "/");
        wltext_end(a->b_path);
        wlpicker_typed(&a->pk);
        return;
    }
    book_import(a, full);
    a->b_pick = false;
}

static void book_key(struct app *a, uint32_t ks)
{
    a->win.redraw = true;
    a->b_msg[0] = 0;
    struct bgeo g;
    book_geo(a, &g);
    if (a->b_pick) {
        struct bpick p;
        book_pick_geo(&g, &p);
        if (ks == LM_KS_Escape) {
            a->b_pick = false;
            return;
        }
        int r = wlpicker_key(&a->pk, pick_base(), a->b_path, sizeof(a->b_path), p.rows, ks);
        if (r == WLPICKER_OPEN || (r == WLPICKER_NOTHING && (ks == LM_KS_Return || ks == LM_KS_KP_Enter))) {
            book_take(a);
        } else if (r == WLPICKER_NOTHING) {
            wltext_edit(&a->clip, a->b_path, sizeof(a->b_path), ks, a->win.mods);
            if (ks != LM_KS_Left && ks != LM_KS_Right && ks != LM_KS_Home && ks != LM_KS_End)
                wlpicker_typed(&a->pk);
        }
        return;
    }
    if (ks == LM_KS_Escape) {
        a->prompt = P_NONE;
    } else if (ks == LM_KS_Tab || ks == 0xfe20) {
        a->b_focus = (a->b_focus + (ks == 0xfe20 || (a->win.mods & LM_MOD_SHIFT) ? MB_FIELDS - 1 : 1)) % MB_FIELDS;
    } else if (a->b_focus == MB_NOTE && !((ks == LM_KS_Return || ks == LM_KS_KP_Enter) && (a->win.mods & LM_MOD_CTRL))) {
        struct box t = note_text(&g);
        wlarea_key(&a->b_note, &a->clip, ks, a->win.mods, t.w, t.h / NOTE_LH);
        int li = 0, vis = LM_MAX(1, t.h / NOTE_LH);             /* the caret stays in view */
        for (int i = 0; i < a->b_note.nln; i++)
            if ((size_t)a->b_note.ln[i].off <= a->b_note.cur)
                li = i;
        (void)wlarea_lines(&a->b_note, t.w);
        a->b_note.top = LM_CLAMP(a->b_note.top, li - vis + 1, li);
        note_synced(a);
    } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
        book_keep(a);
    } else if (ks == LM_KS_Up || ks == LM_KS_Down) {
        if (a->book.n) {
            book_pick_row(a, LM_CLAMP(a->b_sel + (ks == LM_KS_Up ? -1 : 1), 0, a->book.n - 1));
            a->b_top = LM_CLAMP(a->b_top, a->b_sel - g.vis + 1, a->b_sel);
        }
    } else {
        size_t n;
        char *t = mb_field(&a->b_e, a->b_focus, &n);
        wltext_edit(&a->clip, t, n, ks, a->win.mods);
    }
}

static void book_act(struct app *a, int k)
{
    a->b_msg[0] = 0;
    if (k == 0) {                                               /* Import */
        a->b_pick = true;
        snprintf(a->b_path, sizeof(a->b_path), "~/");
        wltext_end(a->b_path);
        wlpicker_reset(&a->pk);
    } else if (k == 1) {
        book_delete(a);
    } else if (k == 2) {
        book_write(a);
    } else if (k == 3) {
        a->prompt = P_NONE;
    } else {
        book_keep(a);
    }
}

/* The completion under To / Cc: what is typed after the last comma. */
static char *ac_token(struct app *a)
{
    char *t = a->c_focus == 0 ? a->c_to : a->c_focus == 1 ? a->c_cc : a->c_focus == 4 ? a->c_bcc : NULL;
    if (!t)
        return NULL;
    char *from = t;
    bool quoted = false;
    for (char *p = t; *p; p++) {
        if (*p == '"')
            quoted = !quoted;
        else if (!quoted && (*p == ',' || *p == ';'))
            from = p + 1;
    }
    while (*from == ' ')
        from++;
    return from;
}

static void ac_update(struct app *a)
{
    const char *tok = ac_token(a);
    a->ac_n = tok && !a->ac_off && !a->c_pick ? mb_match(&a->book, tok, a->ac_idx, 6) : 0;
    if (a->ac_n == 1 && !strcasecmp(a->book.v[a->ac_idx[0]].addr, tok))
        a->ac_n = 0;                                            /* (typed to the end) */
    a->ac_sel = LM_CLAMP(a->ac_sel, 0, LM_MAX(a->ac_n - 1, 0));
}

static void ac_accept(struct app *a, int k)
{
    char *tok = ac_token(a);
    if (!tok || k < 0 || k >= a->ac_n)
        return;
    char one[400];
    mb_format(&a->book.v[a->ac_idx[k]], one, sizeof(one));
    char *buf = c_buf(a, a->c_focus);
    size_t at = (size_t)(tok - buf), max = sizeof(a->c_to);
    if (at + strlen(one) + 3 < max)
        snprintf(buf + at, max - at, "%s, ", one);
    wltext_end(buf);
    a->ac_n = 0;
    a->c_dirty = true;
}

static void orig_free(struct app *a)
{
    free(a->c_orig);
    free(a->c_orig_text);
    a->c_orig = a->c_orig_text = NULL;
    for (int i = 0; i < a->c_ninl; i++)
        free(a->c_inl[i].data);
    a->c_ninl = 0;
}

static void src_drop(struct app *a)
{
    a->c_src = false;
    a->c_remind = 0;
    wlarea_set(&a->c_srca, "");
    for (int i = 0; i < a->c_nsrcimg; i++)
        free(a->c_srcimg[i].data);
    a->c_nsrcimg = 0;
}

static const uint8_t *src_picture(void *ud, const char *cid, size_t *len)
{
    const struct app *a = ud;
    for (int i = 0; i < a->c_nsrcimg; i++)
        if (!strcmp(a->c_srcimg[i].cid, cid)) {
            *len = a->c_srcimg[i].len;
            return a->c_srcimg[i].data;
        }
    return NULL;
}

/* The HTML view: the message as the code it is sent as. Back to the editor only when the editor can show that code (it reads what it writes). */
static void src_toggle(struct app *a)
{
    if (!a->c_src) {
        char *h = me_html(&a->ed);
        if (!h) {
            snprintf(a->c_err, sizeof(a->c_err), tr("Not enough memory"));
            return;
        }
        const struct me_img *g[ME_MAX_IMG];
        int ni = me_used_images(&a->ed, g, ME_MAX_IMG);
        a->c_nsrcimg = 0;
        for (int i = 0; i < ni; i++) {
            uint8_t *d = malloc(g[i]->len + 1);
            if (!d)
                continue;
            memcpy(d, g[i]->data, g[i]->len);
            snprintf(a->c_srcimg[a->c_nsrcimg].cid, sizeof(a->c_srcimg[0].cid), "%s", g[i]->cid);
            a->c_srcimg[a->c_nsrcimg].data = d;
            a->c_srcimg[a->c_nsrcimg++].len = g[i]->len;
        }
        a->c_srca.max = 2u << 20;
        wlarea_set(&a->c_srca, h);
        a->c_srca.cur = 0;
        a->c_srca.top = 0;
        free(h);
        a->c_src = true;
        return;
    }
    if (!me_set_html(&a->ed, wlarea_text(&a->c_srca), src_picture, a)) {
        snprintf(a->c_err, sizeof(a->c_err), tr("The editor cannot show this code (it knows only its own tags): it stays as code, and is sent as it is."));
        return;
    }
    src_drop(a);
    a->c_dirty = true;
}

/* The message that is being written is kept every few seconds in a file of its own (mail-compose, 0600, plain text), so that a closed window or a crash does not take it: the next start opens it again.
   It goes when the message is sent, saved as a draft or thrown away (compose_free). */
static bool autosave_path(const struct app *a, char *out, size_t n)
{
    snprintf(out, n, "%s", a->conf_path);
    char *sl = strrchr(out, '/');
    if (!sl)
        return false;
    snprintf(sl + 1, n - (size_t)(sl + 1 - out), "mail-compose");
    return true;
}

static void autosave_remove(const struct app *a)
{
    char p[PATH_MAX];
    if (autosave_path(a, p, sizeof(p)))
        unlink(p);
}

static void autosave_write(struct app *a)
{
    char p[PATH_MAX], t[PATH_MAX + 8];
    if (!autosave_path(a, p, sizeof(p)))
        return;
    snprintf(t, sizeof(t), "%s.new", p);
    unlink(t);
    int fd = open(t, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        return;
    char *body = a->c_src ? mm_html_text(wlarea_text(&a->c_srca), strlen(wlarea_text(&a->c_srca))) : me_text(&a->ed, false);
    FILE *f = fdopen(fd, "w");
    bool ok = f != NULL;
    if (ok) {
        fprintf(f, "to=%s\ncc=%s\nbcc=%s\nsubject=%s\nacct=%d\n\n%s", a->c_to, a->c_cc, a->c_bcc, a->c_subj, a->c_acct, body ? body : "");
        ok = fclose(f) == 0;
    } else {
        close(fd);
    }
    free(body);
    if (!ok || rename(t, p) != 0)
        unlink(t);
}

static void compose_free(struct app *a)
{
    autosave_remove(a);
    me_free(&a->ed);
    src_drop(a);
    a->c_link = a->c_pic = a->e_drag = a->c_colors = a->c_plain = a->c_plain_ask = false;
    for (int i = 0; i < a->c_natt; i++)
        free(a->c_att[i].data);
    a->c_natt = 0;
    orig_free(a);
    a->c_pick = false;
    a->c_draft = 0;
    a->saving = false;
}

static size_t compose_bytes(const struct app *a)
{
    size_t n = me_bytes(&a->ed);
    for (int i = 0; i < a->c_natt; i++)
        n += a->c_att[i].len;
    return n;
}

/* One more file for the message; `data` is taken (freed here when there is no room). */
static bool compose_add(struct app *a, const char *name, const char *type, uint8_t *data, size_t len)
{
    if (a->c_natt >= MAX_ATT || compose_bytes(a) + len > ATT_BYTES) {
        if (a->c_natt >= MAX_ATT)
            snprintf(a->c_err, sizeof(a->c_err), tr("No more than %d files go with one message"), MAX_ATT);
        else
            snprintf(a->c_err, sizeof(a->c_err), tr("Too big: the files of one message can be %u MB together"), ATT_BYTES >> 20);
        free(data);
        return false;
    }
    struct catt *t = &a->c_att[a->c_natt++];
    snprintf(t->name, sizeof(t->name), "%s", name[0] ? name : "attachment");
    snprintf(t->type, sizeof(t->type), "%s", type);
    t->data = data;
    t->len = len;
    return true;
}

/* A whole file that may go with a message (malloc'd), NULL with the reason on the card. */
static uint8_t *compose_read(struct app *a, const char *path, size_t *out_len)
{
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        snprintf(a->c_err, sizeof(a->c_err), tr("Could not attach %.300s"), path);
        if (fd >= 0)
            close(fd);
        return NULL;
    }
    if ((uint64_t)st.st_size > ATT_BYTES) {
        snprintf(a->c_err, sizeof(a->c_err), tr("Too big: the files of one message can be %u MB together"), ATT_BYTES >> 20);
        close(fd);
        return NULL;
    }
    size_t cap = (size_t)st.st_size, len = 0;
    uint8_t *d = malloc(cap + 1);
    while (d && len < cap) {
        ssize_t r = read(fd, d + len, cap - len);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            break;
        len += (size_t)r;
    }
    close(fd);
    if (!d || len != cap) {
        snprintf(a->c_err, sizeof(a->c_err), tr("Could not read %.300s"), path);
        free(d);
        return NULL;
    }
    *out_len = len;
    return d;
}

static bool compose_attach_file(struct app *a, const char *path)
{
    size_t len = 0;
    uint8_t *d = compose_read(a, path, &len);
    if (!d)
        return false;
    const char *sl = strrchr(path, '/');
    const char *name = sl ? sl + 1 : path;
    if (!compose_add(a, name, mm_type_for(name), d, len))
        return false;
    a->c_dirty = true;
    return true;
}

static bool compose_picture_file(struct app *a, const char *path);

/* Files dragged onto the writing card: a picture let go over the words goes into them there, everything else is attached. */
static void on_drop(struct wlclip *c, char **paths, int n, double x, double y, void *data)
{
    struct app *a = data;
    if (a->prompt != P_COMPOSE || a->c_pick || a->sending || a->saving)
        return;
    if (!c->own_on_main && wlwin_pane_shown(&a->win, WLPANE_CARD)) {    /* the card is a window of its own: from its corner to where it is painted */
        x += a->win.pane[WLPANE_CARD].x;
        y += a->win.pane[WLPANE_CARD].y;
    }
    struct cgeo g;
    compose_geo(a, &g);
    bool words = in_box(g.body, x, y);
    if (words)
        me_click(&a->ed, (int)(x - g.text.x), (int)(y - g.text.y), false, 1);
    a->c_err[0] = 0;
    for (int i = 0; i < n; i++) {
        const char *type = mm_type_for(paths[i]);
        bool picture = !strcmp(type, "image/png") || !strcmp(type, "image/jpeg") || !strcmp(type, "image/gif") || !strcmp(type, "image/webp");
        if (!(words && picture && !a->c_plain ? compose_picture_file(a, paths[i]) : compose_attach_file(a, paths[i])))
            break;
    }
    a->c_esc = false;
    a->win.redraw = true;
}

/* A picture into the words, where the caret is. */
static bool compose_picture_file(struct app *a, const char *path)
{
    size_t len = 0;
    uint8_t *d = compose_read(a, path, &len);
    if (!d)
        return false;
    const char *sl = strrchr(path, '/');
    if (compose_bytes(a) + len > ATT_BYTES)
        snprintf(a->c_err, sizeof(a->c_err), tr("Too big: the files of one message can be %u MB together"), ATT_BYTES >> 20);
    else if (!me_add_image(&a->ed, sl ? sl + 1 : path, d, len))
        snprintf(a->c_err, sizeof(a->c_err), tr("Not a picture that can go into the text (PNG, JPEG, GIF, WebP): %.200s"), sl ? sl + 1 : path);
    else {
        a->c_dirty = true;
        a->c_focus = 3;
        return true;
    }
    free(d);
    return false;
}

/* ---- the folder list for choosing files ---- */

struct pgeo {
    struct wlcard c;
    struct box field;
    int ly, rows;
};

static void pick_geo(const struct app *a, struct pgeo *g)
{
    g->rows = LM_MAX(3, wlpicker_fit(a->win.bh, 170));
    card_rect(a, &g->c, 620, 170 + g->rows * WLPICKER_ROW_H);
    g->field = (struct box){ g->c.x + WLCARD_PAD, g->c.y + WLCARD_TITLE_H + 14, g->c.w - 2 * WLCARD_PAD, 30 };
    g->ly = g->field.y + 40;
}

static const char *pick_base(void)
{
    const char *h = getenv("HOME");
    return h && *h ? h : "/";
}

static void pick_open(struct app *a)
{
    if (a->sending || a->saving)
        return;
    if (!a->pick_path[0])
        snprintf(a->pick_path, sizeof(a->pick_path), "~/");
    else {                                                              /* the folder used last time */
        char *sl = strrchr(a->pick_path, '/');
        if (sl)
            sl[1] = 0;
    }
    wltext_end(a->pick_path);
    wlpicker_reset(&a->pk);
    a->c_pick = true;
    a->c_pic = a->c_link = false;
    a->c_hover = a->c_down = -1;
    a->c_err[0] = 0;
}

/* "Attach": the marked files, else the one the field names (a folder is entered). */
static void pick_take(struct app *a)
{
    int marked = wlpicker_marked(&a->pk);
    a->c_err[0] = 0;
    if (marked) {
        char path[PATH_MAX];
        for (int k = 0; k < marked && wlpicker_marked_path(&a->pk, k, path, sizeof(path)); k++)
            if (!(a->c_pic ? compose_picture_file(a, path) : compose_attach_file(a, path)))
                break;
        a->c_pick = false;
        return;
    }
    char full[PATH_MAX];
    lm_resolve_path(pick_base(), a->pick_path, full, sizeof(full));
    struct stat st;
    if (stat(full, &st) != 0)
        return;                                                         /* (half a name: the list shows what it can be) */
    if (S_ISDIR(st.st_mode)) {
        size_t n = strlen(a->pick_path);
        if (n && a->pick_path[n - 1] != '/' && n + 2 < sizeof(a->pick_path))
            strcpy(a->pick_path + n, "/");
        wltext_end(a->pick_path);
        wlpicker_typed(&a->pk);
        return;
    }
    if (a->c_pic)
        compose_picture_file(a, full);
    else
        compose_attach_file(a, full);
    a->c_pick = false;
}

static const char *my_address(const struct app *a)
{
    if (a->cf.address[0])
        return a->cf.address;
    return strchr(a->cf.user, '@') ? a->cf.user : "";
}

/* The account a message that is written goes out through (the one in use, unless another was chosen and its password is known in this session). */
static const struct conf *sender(const struct app *a)
{
    return a->c_acct >= 0 && a->c_acct < a->nacct && a->c_acct != a->acur ? &a->accts[a->c_acct] : &a->cf;
}

static const char *sender_address(const struct app *a)
{
    const struct conf *c = sender(a);
    if (c->address[0])
        return c->address;
    return strchr(c->user, '@') ? c->user : "";
}

static int send_default(const struct app *a)                    /* the account of "send-from", -1 */
{
    for (int i = 0; a->send_from[0] && i < a->nacct; i++)
        if (!strcmp(a->accts[i].acct, a->send_from))
            return i;
    return -1;
}

/* Can this account send now: it is the one in use, its password is known here, or it can be got without asking (a remembered one, a pass-cmd). */
static bool sender_ok(const struct app *a, int ac)
{
    if (ac == a->acur)
        return true;
    if (ac < 0 || ac >= a->nacct)
        return false;
    if (a->accts_pass[ac][0])
        return true;
    char path[PATH_MAX];
    pass_path_id(a, a->accts[ac].id, path, sizeof(path));
    return !a->accts[ac].oauth && (a->accts[ac].pass_cmd[0] || access(path, R_OK) == 0);
}

/* The password of another account for sending: from its file, or from its pass-cmd (waited for up to 4 s). */
static bool sender_pass(struct app *a, int ac)
{
    if (ac == a->acur || (ac >= 0 && ac < a->nacct && a->accts_pass[ac][0]))
        return true;
    if (!sender_ok(a, ac))
        return false;
    char *dst = a->accts_pass[ac];
    size_t n = sizeof(a->accts_pass[ac]);
    char fail[sizeof(a->fail)];
    snprintf(fail, sizeof(fail), "%s", a->fail);
    bool ok = pass_load_id(a, a->accts[ac].id, dst, n);
    snprintf(a->fail, sizeof(a->fail), "%s", fail);
    if (ok || !a->accts[ac].pass_cmd[0])
        return ok;
    int fd[2];
    if (pipe(fd) < 0)
        return false;
    pid_t pid = fork();
    if (pid < 0) {
        close(fd[0]);
        close(fd[1]);
        return false;
    }
    if (pid == 0) {
        dup2(fd[1], 1);
        for (int k = 3; k < 256; k++)
            close(k);
        execl("/bin/sh", "sh", "-c", a->accts[ac].pass_cmd, (char *)NULL);
        _exit(127);
    }
    close(fd[1]);
    size_t len = 0;
    struct pollfd pf = { fd[0], POLLIN, 0 };
    for (int waited = 0; waited < 4000 && len < n - 1; waited += 100) {
        if (poll(&pf, 1, 100) <= 0)
            continue;
        ssize_t r = read(fd[0], dst + len, n - 1 - len);
        if (r <= 0)
            break;
        len += (size_t)r;
        if (memchr(dst, '\n', len))
            break;
    }
    close(fd[0]);
    kill(pid, SIGTERM);
    waitpid(pid, NULL, 0);
    dst[len] = 0;
    dst[strcspn(dst, "\r\n")] = 0;
    return dst[0] != 0;
}

static char *c_buf(struct app *a, int k) { return k == 0 ? a->c_to : k == 1 ? a->c_cc : k == 4 ? a->c_bcc : a->c_subj; }
#define C_ADDR(f) ((f) == 0 || (f) == 1 || (f) == 4)         /* the fields of addresses: they complete */
/* The field after / before the one in use (To, Cc, Bcc when shown, Subject, the text); `wrap`: the text is followed by To. */
static void c_step(struct app *a, int d, bool wrap)
{
    int order[5] = { 0, 1, 4, 2, 3 }, n = 0, at = 0;
    bool bcc = a->c_bcc_on || a->c_bcc[0];
    for (int i = 0; i < 5; i++)
        if (order[i] != 4 || bcc) {
            if (order[i] == a->c_focus)
                at = n;
            order[n++] = order[i];
        }
    int to = at + d;
    if (to < 0)
        to = wrap ? n - 1 : 0;
    else if (to >= n)
        to = wrap ? 0 : n - 1;
    a->c_focus = order[to];
}

static size_t c_max(int k) { return k == 0 || k == 1 || k == 4 ? 400 : 300; }

static const uint8_t *draft_picture(void *ud, const char *cid, size_t *len)
{
    const struct mm_msg *m = ud;
    for (int i = 0; i < m->npart; i++)
        if (!strcmp(m->part[i].cid, cid)) {
            *len = m->part[i].len;
            return m->part[i].data;
        }
    return NULL;
}

/* The plain words of a quoted letter that only its HTML is left of: every line after "> ". */
static char *quoted_words(const char *html)
{
    char *t = mm_html_text(html, strlen(html)), *out = NULL;
    size_t len = 0;
    FILE *f = t ? open_memstream(&out, &len) : NULL;
    if (f) {
        fputs("\n\n", f);
        for (const char *p = t; *p;) {
            size_t n = strcspn(p, "\n");
            fprintf(f, "> %.*s\n", (int)n, p);
            p += n + (p[n] == '\n');
        }
        fclose(f);
    }
    free(t);
    return out;
}

/* The pictures that `html` shows are carried along. */
static void orig_pictures(struct app *a, const struct mm_msg *m, const char *html)
{
    for (int i = 0; i < m->npart && a->c_ninl < ME_MAX_IMG; i++) {
        const struct mm_part *p = &m->part[i];
        char ref[220];
        snprintf(ref, sizeof(ref), "cid:%s", p->cid);
        if (!p->cid[0] || !strstr(html, ref))
            continue;
        struct cinl *c = &a->c_inl[a->c_ninl];
        if (!(c->data = malloc(p->len + 1)))
            continue;
        memcpy(c->data, p->data, p->len);
        c->len = p->len;
        snprintf(c->cid, sizeof(c->cid), "%s", p->cid);
        snprintf(c->type, sizeof(c->type), "%s", p->type);
        a->c_ninl++;
    }
}

static void esc_to(FILE *f, const char *s)
{
    for (; s && *s; s++)
        if (*s == '<')
            fputs("&lt;", f);
        else if (*s == '&')
            fputs("&amp;", f);
        else
            fputc(*s, f);
}

/* The letter that is shown, kept under the card with its looks: `head` is what stands above it. False = it has none. */
static bool orig_take(struct app *a, const char *head, const char *plain)
{
    const struct mm_msg *m = &a->cur;
    char *q = m->html ? mh_quotable(m->html) : NULL, *out = NULL;
    size_t len = 0;
    FILE *f = q ? open_memstream(&out, &len) : NULL;
    if (!f) {
        free(q);
        return false;
    }
    fputs("<div><br></div>\n<div style=\"color: #5f6b7a\">", f);
    for (const char *p = head; *p; p++)
        if (*p == '\n')
            fputs("<br>\n", f);
        else
            esc_to(f, (char[]){ *p, 0 });
    fprintf(f, "</div>\n<blockquote style=\"margin: 8px 0 0 0; border-left: 3px solid #a8b0c0; padding-left: 10px\">\n%s\n</blockquote>\n", q);
    fclose(f);
    free(q);
    a->c_orig = out;
    a->c_orig_text = strdup(plain ? plain : "");
    orig_pictures(a, m, out);
    return a->c_orig && a->c_orig_text;
}

/* The looks are given up: the letter goes into the words as plain text, where it can be cut. */
static void orig_to_words(struct app *a)
{
    if (!a->c_orig)
        return;
    me_append_text(&a->ed, a->c_orig_text);
    orig_free(a);
    a->c_dirty = true;
    a->win.redraw = true;
}

/* mode: 0 new, 1 reply, 2 reply to all, 3 forward, 4 the draft that is shown. */

static void compose_open(struct app *a, int mode)
{
    if (a->sending || a->saving || (a->phase != PH_ONLINE && (mode == 4 || !a->cf.host[0] || a->phase == PH_NEW || a->phase == PH_PASSCMD)))
        return;                                                 /* (a letter goes out by SMTP: it can be written without the IMAP connection, a draft cannot be opened) */
    if (a->uni >= 0 && mode != 0)
        return;
    if (a->feed >= 0 && (mode == 1 || mode == 2)) {
        say(a, tr("A news item cannot be answered: Forward sends it on"));
        return;
    }
    if (mode && !(a->have_cur && a->msel >= 0 && a->msel < a->nms && a->cur_uid == a->ms[a->msel].uid)) {
        say(a, tr("Open a message first"));
        return;
    }
    if (a->partial && (mode == 3 || mode == 4)) {
        say(a, tr("Load the whole letter first: only its beginning is here"));
        return;
    }
    compose_free(a);
    a->c_tool = a->c_tdown = -1;
    book_load(a);
    a->ac_n = a->ac_sel = 0;
    a->ac_off = true;
    a->c_to[0] = a->c_cc[0] = a->c_bcc[0] = a->c_subj[0] = a->c_irt[0] = a->c_refs[0] = a->c_err[0] = 0;
    a->c_dirty = a->c_esc = a->c_bcc_on = false;
    a->c_hover = a->c_down = a->c_grab = -1;
    snprintf(a->c_title, sizeof(a->c_title), "%s", mode == 0 ? tr("New message") : mode == 1 ? tr("Reply") : mode == 2 ? tr("Reply to all") : mode == 3 ? tr("Forward") : tr("Draft"));
    const struct mm_msg *m = &a->cur;
    a->c_acct = a->acur;                                        /* a new message: the default account, when its password is known here; an answer: the one in use */
    if (mode == 0 && send_default(a) >= 0 && sender_pass(a, send_default(a)))
        a->c_acct = send_default(a);
    char sig[SIG_MAX + 8] = "";                                 /* "-- " on a line of its own marks where the signature starts */
    if (sender(a)->sig[0])
        snprintf(sig, sizeof(sig), "\n\n-- \n%s", sender(a)->sig);
    if (mode == 0) {
        me_set_text(&a->ed, sig);
        a->c_focus = 0;
    } else if (mode == 4) {
        bool ours = m->html && strstr(m->html, "content=\"" ME_GENERATOR "\"");        /* written here: its looks come back */
        char *to = mm_edit_addresses(m->to), *cc = mm_edit_addresses(m->cc);
        bool whole = (!m->html || ours) && (!to || strlen(to) < sizeof(a->c_to)) && (!cc || strlen(cc) < sizeof(a->c_cc));
        snprintf(a->c_to, sizeof(a->c_to), "%s", to ? to : "");
        snprintf(a->c_cc, sizeof(a->c_cc), "%s", cc ? cc : "");
        char *bcc = mm_edit_addresses(m->bcc);
        snprintf(a->c_bcc, sizeof(a->c_bcc), "%s", bcc ? bcc : "");
        whole = whole && (!bcc || strlen(bcc) < sizeof(a->c_bcc));
        free(bcc);
        free(to);
        free(cc);
        snprintf(a->c_subj, sizeof(a->c_subj), "%s", m->subject ? m->subject : "");
        snprintf(a->c_irt, sizeof(a->c_irt), "%s", m->irt ? m->irt : "");
        snprintf(a->c_refs, sizeof(a->c_refs), "%s", m->refs ? m->refs : "");
        const char *q0 = ours ? strstr(m->html, Q_MARK) : NULL, *q1 = q0 ? strstr(q0, Q_END) : NULL;
        if (q1) {                                               /* a quoted letter under it: taken out again */
            char *own = NULL;
            size_t before = (size_t)(q0 - m->html);
            a->c_orig = strndup(q0 + strlen(Q_MARK), (size_t)(q1 - q0) - strlen(Q_MARK));
            a->c_orig_text = a->c_orig ? quoted_words(a->c_orig) : NULL;
            if (a->c_orig_text)
                orig_pictures(a, m, a->c_orig);
            else
                whole = false;
            if ((own = malloc(strlen(m->html) + 1))) {
                memcpy(own, m->html, before);
                strcpy(own + before, q1 + strlen(Q_END));
            }
            if (!own || !me_set_html(&a->ed, own, draft_picture, (void *)m))
                whole = false;
            free(own);
        } else if (!ours) {
            me_set_text(&a->ed, m->text);
        } else if (!me_set_html(&a->ed, m->html, draft_picture, (void *)m)) {
            whole = false;
        }
        for (int i = 0; i < m->npart; i++) {
            if (ours && m->part[i].embedded)
                continue;                                       /* (it is in the words) */
            uint8_t *d = malloc(m->part[i].len + 1);
            if (d)
                memcpy(d, m->part[i].data, m->part[i].len);
            if (!d || !compose_add(a, m->part[i].name, m->part[i].type, d, m->part[i].len))
                whole = false;
        }
        a->c_draft = whole ? a->cur_uid : 0;                    /* what cannot be carried whole is not thrown away */
        if (!whole)
            snprintf(a->c_err, sizeof(a->c_err), tr("Not all of this draft can be edited here (formatting or files): the original stays in Drafts."));
        a->c_focus = a->c_to[0] ? 3 : 0;
    } else {
        char name[200] = "", addr[256] = "", fn[200] = "", fa[256] = "";
        mm_address(m->from, fn, sizeof(fn), fa, sizeof(fa));
        mm_address(m->reply_to && *m->reply_to ? m->reply_to : m->from, name, sizeof(name), addr, sizeof(addr));
        char *subj = mm_prefix_subject(m->subject, mode == 3 ? tr("Fwd") : tr("Re")), *body = NULL;
        if (subj)
            snprintf(a->c_subj, sizeof(a->c_subj), "%s", subj);
        free(subj);
        if (m->msgid) {
            snprintf(a->c_irt, sizeof(a->c_irt), "%s", m->msgid);
            snprintf(a->c_refs, sizeof(a->c_refs), "%s", m->msgid);
        }
        if (mode == 3) {
            char d[100] = "", *to = m->to ? mm_decode_words(m->to) : NULL;
            if (m->date)
                format_date(m->date, d, sizeof(d));
            size_t n = strlen(m->text) + (to ? strlen(to) : 0) + strlen(fn) + strlen(fa) + strlen(m->subject ? m->subject : "") + 300;
            body = malloc(n);
            if (body) {
                char *head = malloc(n);
                if (head)
                    snprintf(head, n, "---------- Forwarded message ----------\nFrom: %s%s%s%s\nDate: %s\nSubject: %s\nTo: %s", fn, fn[0] ? " <" : "", fa,
                             fn[0] ? ">" : "", d, m->subject ? m->subject : "", to ? to : "");
                snprintf(body, n, "\n\n%s\n\n%s", head ? head : "", m->text);
                if (head && orig_take(a, head, body))
                    body[0] = 0;                                /* (it goes under the words as it is) */
                free(head);
            }
            free(to);
            a->c_irt[0] = a->c_refs[0] = 0;
            for (int i = 0; i < m->npart; i++) {                /* the files go along */
                if (m->part[i].embedded)
                    continue;                                   /* (with the looks, or not at all) */
                uint8_t *d = malloc(m->part[i].len + 1);
                if (d) {
                    memcpy(d, m->part[i].data, m->part[i].len);
                    compose_add(a, m->part[i].name, m->part[i].type, d, m->part[i].len);
                }
            }
        } else {
            if (mode == 1) {
                snprintf(a->c_to, sizeof(a->c_to), name[0] ? "%s <%s>" : "%s%s", name[0] ? name : addr, name[0] ? addr : "");
            } else {
                char ad[16][256];
                int n = mm_reply_all(m, my_address(a), ad, 16);
                size_t tl = 0;
                for (int i = 0; i < n; i++) {
                    char *dst = i == 0 ? a->c_to : a->c_cc;
                    size_t cap = sizeof(a->c_to), cur = i == 0 ? 0 : tl;
                    if (cur + strlen(ad[i]) + 3 >= cap)
                        break;
                    snprintf(dst + cur, cap - cur, "%s%.255s", i > 1 ? ", " : "", ad[i]);
                    if (i)
                        tl = strlen(a->c_cc);
                }
            }
            body = mm_quote_reply(fn[0] ? fn : fa, m->date, m->text);
            const char *nl = body ? strstr(body, " wrote:") : NULL;
            char *head = nl ? strndup(body, (size_t)(nl - body) + 7) : NULL;
            if (head) {
                const char *h = head + strspn(head, "\n");
                if (orig_take(a, h, body))
                    body[0] = 0;
                free(head);
            }
        }
        size_t n = strlen(sig) + (body ? strlen(body) : 0) + 1;
        char *all = malloc(n);
        if (all)
            snprintf(all, n, "%s%s", sig, body ? body : "");
        me_set_text(&a->ed, all ? all : "");
        free(all);
        free(body);
        a->c_focus = mode == 3 ? 0 : 3;
    }
    if (a->plain_text && (mode != 4 || !(me_formatted(&a->ed) || a->c_orig))) {
        if (a->c_orig)
            orig_to_words(a);
        a->c_plain = !a->c_orig;
        a->c_dirty = false;
        a->c_focus = mode == 0 || mode == 3 ? 0 : mode == 4 ? a->c_focus : 3;
    }
    wltext_end(a->c_to);
    wltext_end(a->c_cc);
    wltext_end(a->c_subj);
    a->prompt = P_COMPOSE;
    a->win.redraw = true;
}

/* The folder with a use: what the server marks, else one that is called so - at any depth ("INBOX.Drafts"). */
static int use_folder(const struct app *a, unsigned attr, const char *const *names)
{
    for (int i = 0; i < a->nfo; i++)
        if (a->fo[i].attr & attr)
            return i;
    for (int k = 0; names[k]; k++)
        for (int i = 0; i < a->nfo; i++)
            if (!(a->fo[i].attr & IMAP_F_NOSELECT) && !strcasecmp(folder_leaf(&a->fo[i]), names[k]))
                return i;
    return -1;
}

static int sent_folder(const struct app *a)
{
    static const char *const names[] = { "Sent", "Sent Items", "Sent Mail", "Sent Messages", "Saadetud", "Saadetud kirjad", NULL };
    return use_folder(a, IMAP_F_SENT, names);
}

static int drafts_folder(const struct app *a)
{
    static const char *const names[] = { "Drafts", "Draft", "Mustandid", NULL };
    return use_folder(a, IMAP_F_DRAFTS, names);
}

/* Where a new folder "Drafts" goes: some servers keep everything under INBOX. */
static void new_folder_name(const struct app *a, const char *leaf, char *out, size_t n)
{
    int under = 0, beside = 0;
    char delim = 0;
    for (int i = 0; i < a->nfo; i++) {
        const struct imap_folder *f = &a->fo[i];
        if (f->attr & IMAP_F_INBOX)
            continue;
        if (f->delim && !strncasecmp(f->path, "INBOX", 5) && f->path[5] == f->delim) {
            under++;
            delim = f->delim;
        } else {
            beside++;
        }
    }
    if (under && !beside)
        snprintf(out, n, "INBOX%c%s", delim, leaf);
    else
        snprintf(out, n, "%s", leaf);
}

/* A folder that was asked for (Drafts or Sent: the ctx says which) is there: it joins the list (at the end: the places of the others stay). */
static void on_folder_made(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)text;
    (void)r;
    struct ctx *c = ud;
    struct app *a = c->a;
    unsigned attr = (unsigned)c->aux;
    free(c);
    if (!ok || (attr == IMAP_F_DRAFTS ? drafts_folder(a) : sent_folder(a)) >= 0)       /* (a failure: the APPEND behind it says why) */
        return;
    struct imap_folder *fo = realloc(a->fo, (size_t)(a->nfo + 1) * sizeof(*fo));
    if (!fo)
        return;
    a->fo = fo;
    struct imap_folder *f = &fo[a->nfo];
    memset(f, 0, sizeof(*f));
    new_folder_name(a, attr == IMAP_F_DRAFTS ? tr("Drafts") : tr("Sent"), f->path, sizeof(f->path));
    snprintf(f->name, sizeof(f->name), "%s", f->path);
    f->delim = a->nfo ? a->fo[0].delim : 0;
    f->attr = attr;
    f->messages = f->unseen = -1;
    a->nfo++;
    a->win.redraw = true;
}

static void on_append(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)r;
    struct ctx *c = ud;
    if (!ok)
        say(c->a, tr("Sent, but a copy could not be kept: %s"), text);
    free(c);
}

/* The message as the card holds it. */
static char *compose_message(struct app *a, const char *me, size_t *len)
{
    struct mm_att att[MAX_ATT];
    for (int i = 0; i < a->c_natt; i++)
        att[i] = (struct mm_att){ a->c_att[i].name, a->c_att[i].type, a->c_att[i].data, a->c_att[i].len };
    const struct me_img *g[ME_MAX_IMG];
    struct mm_inline inl[2 * ME_MAX_IMG];
    bool rich = !a->c_plain && (me_formatted(&a->ed) || a->c_orig || a->c_src);  /* plain words stay a plain message */
    int ni = rich ? me_used_images(&a->ed, g, ME_MAX_IMG) : 0;
    for (int i = 0; i < ni; i++)
        inl[i] = (struct mm_inline){ g[i]->cid, g[i]->type, g[i]->data, g[i]->len };
    for (int i = 0; i < a->c_ninl; i++)
        inl[ni++] = (struct mm_inline){ a->c_inl[i].cid, a->c_inl[i].type, a->c_inl[i].data, a->c_inl[i].len };
    char *body = a->c_src ? mm_html_text(wlarea_text(&a->c_srca), strlen(wlarea_text(&a->c_srca))) : me_text(&a->ed, rich);
    char *html = a->c_src ? strdup(wlarea_text(&a->c_srca)) : rich ? me_html(&a->ed) : NULL, *out = NULL;
    if (a->c_orig && body && html) {                            /* the quoted letter: after the words in both */
        const char *end = strstr(html, "</body>");
        size_t at = end ? (size_t)(end - html) : strlen(html);
        size_t hn = strlen(html) + strlen(a->c_orig) + sizeof(Q_MARK) + sizeof(Q_END), bn = strlen(body) + strlen(a->c_orig_text) + 1;
        char *h = malloc(hn), *b = malloc(bn);
        if (h && b) {
            snprintf(h, hn, "%.*s" Q_MARK "%s" Q_END "%s", (int)at, html, a->c_orig, html + at);
            snprintf(b, bn, "%s%s", body, a->c_orig_text);
            free(html);
            free(body);
            html = h;
            body = b;
        } else {
            free(h);
            free(b);
            free(body);
            body = NULL;
        }
    }
    if (body && (!rich || html)) {
        struct mm_out o = { .from_name = sender(a)->name, .from_addr = me, .to = a->c_to, .cc = a->c_cc, .bcc = a->c_draft_hdr ? a->c_bcc : NULL, .subject = a->c_subj, .body = body,
                            .in_reply_to = a->c_irt[0] ? a->c_irt : NULL, .references = a->c_refs[0] ? a->c_refs : a->c_irt[0] ? a->c_irt : NULL,
                            .att = att, .natt = a->c_natt, .html = html, .inl = inl, .ninl = ni };
        out = mm_build(&o, len);
    }
    free(body);
    free(html);
    return out;
}

/* The draft that was edited has been sent or saved anew: the old one goes. (The card is modal, so the folder shown is still Drafts.) */
static void drop_old_draft(struct app *a)
{
    uint32_t uid = a->c_draft;
    a->c_draft = 0;
    if (!uid || a->phase != PH_ONLINE || a->fsel < 0 || a->fsel != drafts_folder(a))
        return;
    int i = find_uid(a, uid);
    expunge_one(a, uid);
    if (i >= 0)
        forget_message(a, i);
}

static void on_draft_saved(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)r;
    struct ctx *c = ud;
    struct app *a = c->a;
    free(c);
    if (!a->saving || a->prompt != P_COMPOSE)
        return;
    a->saving = false;
    a->win.redraw = true;
    if (!ok) {
        snprintf(a->c_err, sizeof(a->c_err), tr("The draft was not saved: %.300s"), text);
        return;
    }
    drop_old_draft(a);
    compose_free(a);
    a->prompt = P_NONE;
    say(a, tr("Saved in Drafts"));
    look_for_mail(a, true);
}

static void compose_save_draft(struct app *a)
{
    if (a->sending || a->saving)
        return;
    int df = drafts_folder(a);
    const char *me = sender_address(a);
    char fa[600];
    if (a->phase != PH_ONLINE) {
        snprintf(a->c_err, sizeof(a->c_err), tr("Not connected: the draft cannot be saved"));
        return;
    }
    char made[320] = "";
    if (df < 0)
        new_folder_name(a, tr("Drafts"), made, sizeof(made));
    if (!imap_folder_arg(df < 0 ? made : a->fo[df].name, fa, sizeof(fa))) {
        snprintf(a->c_err, sizeof(a->c_err), tr("The Drafts folder cannot be named"));
        return;
    }
    if (!me[0]) {
        snprintf(a->c_err, sizeof(a->c_err), tr("Say who you are: the account card, Outgoing, E-mail address"));
        return;
    }
    size_t len = 0;
    a->c_draft_hdr = true;
    char *msg = compose_message(a, me, &len);
    if (msg && df < 0)                                          /* an account that has none yet: made first */
        imap_cmd(&a->im, on_folder_made, mkctx(a, 0, IMAP_F_DRAFTS), "CREATE %s", fa);
    if (!msg || !imap_cmd_cont(&a->im, on_draft_saved, mkctx(a, 0, df), msg, "APPEND %s (\\Draft \\Seen) {%zu}", fa, len)) {
        snprintf(a->c_err, sizeof(a->c_err), tr("The draft could not be saved"));
    } else {
        a->saving = true;
        a->c_err[0] = 0;
    }
    free(msg);
    a->win.redraw = true;
}

static void compose_send(struct app *a)
{
    if (a->sending || a->saving)
        return;
    const char *me = sender_address(a);
    if (!me[0]) {
        snprintf(a->c_err, sizeof(a->c_err), tr("Say who you are: the account card, Outgoing, E-mail address"));
        return;
    }
    if (!sender_pass(a, a->c_acct)) {
        snprintf(a->c_err, sizeof(a->c_err), tr("Open that account once first: its password is asked for there"));
        return;
    }
    static char to[MAX_RCPT + 1][256], cc[MAX_RCPT + 1][256], bc[MAX_RCPT + 1][256];
    int nt = mm_addresses(a->c_to, to, MAX_RCPT + 1), nc = mm_addresses(a->c_cc, cc, MAX_RCPT + 1), nb = mm_addresses(a->c_bcc, bc, MAX_RCPT + 1);
    nc += nb ? 0 : 0;
    if (nt + nc + nb > MAX_RCPT) {
        snprintf(a->c_err, sizeof(a->c_err), tr("No more than %d receivers at once"), MAX_RCPT);
        return;
    }
    if (nt + nc + nb == 0) {
        snprintf(a->c_err, sizeof(a->c_err), tr("Type who the message is for"));
        a->c_focus = 0;
        return;
    }
    const char *rcpt[MAX_RCPT];
    int n = 0;
    for (int i = 0; i < nt; i++)
        rcpt[n++] = to[i];
    for (int i = 0; i < nc; i++)
        rcpt[n++] = cc[i];
    for (int i = 0; i < nb; i++)                                /* (only the server is told of these: no header) */
        rcpt[n++] = bc[i];
    size_t len = 0;
    a->c_draft_hdr = false;
    char *msg = compose_message(a, me, &len);
    if (!msg) {
        snprintf(a->c_err, sizeof(a->c_err), tr("The message could not be made"));
        return;
    }
    char host[220];
    int port;
    enum imap_security sec;
    smtp_target(sender(a), host, sizeof(host), &port, &sec);
    int pw = a->c_acct >= 0 && a->c_acct < a->nacct ? a->c_acct : a->acur;
    if (!smtp_start(&a->sm, host, port, sec, sender(a)->smtp_user[0] ? sender(a)->smtp_user : sender(a)->user, a->accts_pass[pw], me, rcpt, n, msg, len)) {
        snprintf(a->c_err, sizeof(a->c_err), "%s", a->sm.err[0] ? a->sm.err : tr("Sending could not be started"));
        smtp_close(&a->sm);
        free(msg);
        return;
    }
    free(a->out_msg);
    a->out_msg = msg;
    a->out_len = len;
    a->sending = true;
    a->c_err[0] = 0;
    a->win.redraw = true;
}

/* A message that wants an answer: a line for the watcher (mailwatch.c, "remind me if there is no answer"). */
static void followup_add(struct app *a)
{
    if (!a->c_remind || !a->out_msg)
        return;
    const char *h = strcasestr(a->out_msg, "\nMessage-ID:");
    if (!h)
        return;
    h += 13;
    while (*h == ' ')
        h++;
    char id[200];
    size_t l = strcspn(h, "\r\n");
    snprintf(id, sizeof(id), "%.*s", (int)LM_MIN(l, sizeof(id) - 1), h);
    const char *x = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
    char dir[PATH_MAX], path[PATH_MAX + 32];
    if (x && x[0] == '/')
        snprintf(dir, sizeof(dir), "%s/mellagui", x);
    else if (home && home[0] == '/')
        snprintf(dir, sizeof(dir), "%s/.local/share/mellagui", home);
    else
        return;
    for (char *p = dir + 1; *p; p++)
        if (*p == '/') {
            *p = 0;
            mkdir(dir, 0700);
            *p = '/';
        }
    mkdir(dir, 0700);
    snprintf(path, sizeof(path), "%s/mail-followups", dir);
    const char *unit = getenv("MELLAGUI_MAIL_REMIND_UNIT");        /* (seconds in a "day": a test makes it short) */
    long secs = unit && atol(unit) > 0 ? atol(unit) : 86400;
    const struct conf *cf = sender(a);
    char subj[160];
    snprintf(subj, sizeof(subj), "%.159s", a->c_subj);
    for (char *c = subj; *c; c++)
        if (*c == '\t' || *c == '\n' || *c == '\r')
            *c = ' ';
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC, 0600);
    FILE *f = fd < 0 ? NULL : fdopen(fd, "a");
    if (!f) {
        if (fd >= 0)
            close(fd);
        return;
    }
    int port = cf->port ? cf->port : cf->sec == IMAP_SSL ? 993 : 143;
    fprintf(f, "%ld\t%s@%s:%d\t%s\t%s\n", (long)time(NULL) + secs * REMIND_DAYS[a->c_remind], cf->user, cf->host, port, id, subj);
    fclose(f);
}

static void compose_finish(struct app *a)
{
    followup_add(a);
    smtp_close(&a->sm);
    a->sending = false;
    a->prompt = P_NONE;
    bool other = sender(a) != &a->cf;                           /* sent through another account: its Sent folder is not on this connection */
    bool keep = !other && (a->cf.save_sent >= 0 ? a->cf.save_sent : sent_default(a->cf.host));
    int sf = keep ? sent_folder(a) : -1;
    char fa[600], made[320] = "";
    if (keep && sf < 0)
        new_folder_name(a, tr("Sent"), made, sizeof(made));
    if (keep && a->phase == PH_ONLINE && a->out_msg && imap_folder_arg(sf < 0 ? made : a->fo[sf].name, fa, sizeof(fa))) {
        if (sf < 0)                                             /* an account that has none yet: made first */
            imap_cmd(&a->im, on_folder_made, mkctx(a, 0, IMAP_F_SENT), "CREATE %s", fa);
        imap_cmd_cont(&a->im, on_append, mkctx(a, 0, sf), a->out_msg, "APPEND %s (\\Seen) {%zu}", fa, a->out_len);
    }
    drop_old_draft(a);
    book_load(a);                                               /* who was written to is remembered */
    if (mb_add_typed(&a->book, a->c_to) + mb_add_typed(&a->book, a->c_cc) + mb_add_typed(&a->book, a->c_bcc))
        book_save(a);
    if (keep && a->phase != PH_ONLINE)
        say(a, tr("Message sent (no copy in Sent: there was no connection to the mail server)"));
    else
        say(a, other ? tr("Message sent through %.60s (no copy is kept: that account is not the open one)") : tr("Message sent"), sender(a)->acct);
    free(a->out_msg);
    a->out_msg = NULL;
    compose_free(a);
}

/* Every few seconds a message that has been typed into is kept; at the first look online a kept one is opened again. */
static void autosave_tick(struct app *a)
{
    const char *e = getenv("MELLAGUI_MAIL_AUTOSAVE_MS");
    int64_t every = e && atol(e) >= 100 ? atol(e) : 8000;
    if (a->prompt == P_COMPOSE) {
        if (a->c_dirty && !a->sending && now_ms() - a->auto_at >= every) {
            a->auto_at = now_ms();
            autosave_write(a);
        }
        return;
    }
    a->auto_at = now_ms();
    if (a->auto_tried || a->phase != PH_ONLINE || a->prompt != P_NONE)
        return;
    a->auto_tried = true;
    char p[PATH_MAX];
    if (!autosave_path(a, p, sizeof(p)))
        return;
    int fd = open(p, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return;
    struct stat st;
    char *buf = NULL;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == getuid() && !(st.st_mode & 077) && st.st_size > 0 && st.st_size < (8 << 20))
        buf = calloc(1, (size_t)st.st_size + 1);
    ssize_t got = buf ? read(fd, buf, (size_t)st.st_size) : -1;
    close(fd);
    if (got <= 0) {
        free(buf);
        return;
    }
    char *body = strstr(buf, "\n\n");
    if (!body) {
        free(buf);
        return;
    }
    *body = 0;
    body += 2;
    char to[sizeof(a->c_to)] = "", cc[sizeof(a->c_cc)] = "", bcc[sizeof(a->c_bcc)] = "", subj[sizeof(a->c_subj)] = "";
    int acct = -1;
    for (char *l = buf, *nx; l && *l; l = nx) {
        nx = strchr(l, '\n');
        if (nx)
            *nx++ = 0;
        if (!strncmp(l, "to=", 3))
            snprintf(to, sizeof(to), "%s", l + 3);
        else if (!strncmp(l, "cc=", 3))
            snprintf(cc, sizeof(cc), "%s", l + 3);
        else if (!strncmp(l, "bcc=", 4))
            snprintf(bcc, sizeof(bcc), "%s", l + 4);
        else if (!strncmp(l, "subject=", 8))
            snprintf(subj, sizeof(subj), "%s", l + 8);
        else if (!strncmp(l, "acct=", 5))
            acct = atoi(l + 5);
    }
    if (!to[0] && !cc[0] && !bcc[0] && !subj[0] && !body[strspn(body, " \t\r\n")]) {
        free(buf);
        autosave_remove(a);
        return;
    }
    compose_open(a, 0);                                         /* (it forgets the file: what is in memory is put back) */
    if (a->prompt != P_COMPOSE) {
        free(buf);
        return;
    }
    snprintf(a->c_to, sizeof(a->c_to), "%s", to);
    snprintf(a->c_cc, sizeof(a->c_cc), "%s", cc);
    snprintf(a->c_bcc, sizeof(a->c_bcc), "%s", bcc);
    snprintf(a->c_subj, sizeof(a->c_subj), "%s", subj);
    a->c_bcc_on = bcc[0] != 0;
    if (acct >= 0 && acct < a->nacct && acct != a->c_acct && sender_pass(a, acct))
        a->c_acct = acct;
    me_set_text(&a->ed, body);
    a->c_dirty = true;
    a->c_focus = 3;
    snprintf(a->c_err, sizeof(a->c_err), tr("This message was not sent when the window closed: here it is again (the looks and the files are not kept)."));
    free(buf);
    autosave_write(a);
    a->win.redraw = true;
}

static void compose_poll(struct app *a)
{
    if (!a->sending)
        return;
    if (smtp_pump(&a->sm))
        a->win.redraw = true;
    if (a->sm.state == SMTP_DONE) {
        compose_finish(a);
    } else if (a->sm.state == SMTP_FAILED) {
        snprintf(a->c_err, sizeof(a->c_err), "%s", a->sm.err);
        smtp_close(&a->sm);
        a->sending = false;
        free(a->out_msg);
        a->out_msg = NULL;
        a->win.redraw = true;
    }
}

/* The answer goes to the organizer through the writing card (it closes when the letter is away, and says what went wrong); the calendar follows. */
static void invite_answer(struct app *a, int k)
{
    static const char *const stat[3] = { "ACCEPTED", "TENTATIVE", "DECLINED" }, *const word[3] = { N_("Accepted"), N_("Tentative"), N_("Declined") };
    char org[256], title[200];
    int p = invite_part(a, org, sizeof(org), title, sizeof(title));
    const char *me = my_address(a);
    if (p < 0 || a->phase != PH_ONLINE || a->sending)
        return;
    if (!me[0]) {
        say(a, tr("Say who you are first: the account card, Outgoing, E-mail address"));
        return;
    }
    const struct mm_part *part = &a->cur.part[p];
    char *ics = ev_reply((const char *)part->data, part->len, me, stat[k], org, sizeof(org), title, sizeof(title));
    if (!ics)
        return;
    struct evlist l = { 0 }, one = { 0 };
    ev_load(&l);
    l.import_tag = a->cf.tag;
    ev_import(&one, (const char *)part->data, part->len, NULL);
    if (k < 2) {
        ev_import(&l, (const char *)part->data, part->len, NULL);
    } else {
        for (int i = l.n - 1; one.n && i >= 0; i--)
            if (!strcmp(l.v[i].uid, one.v[0].uid))
                ev_remove(&l, i);
    }
    ev_save(&l);
    ev_free(&l);
    ev_free(&one);
    uint32_t uid = a->cur_uid;
    compose_open(a, 0);
    if (a->prompt != P_COMPOSE) {
        free(ics);
        return;
    }
    snprintf(a->c_to, sizeof(a->c_to), "%s", org);
    snprintf(a->c_subj, sizeof(a->c_subj), "%s: %s", word[k], title);
    char body[300];
    snprintf(body, sizeof(body), "%s: %s\n", word[k], title);
    me_set_text(&a->ed, body);
    if (!compose_add(a, "invite.ics", MM_REPLY_TYPE, (uint8_t *)ics, strlen(ics)))
        return;
    a->iv_uid = uid;
    a->iv_said = k;
    compose_send(a);
}

/* Cancel / Escape: a message that was typed into asks once more (any other key forgets it). */
static void compose_cancel(struct app *a)
{
    if (a->saving)
        return;                                                 /* (the server's answer closes the card, or says why not) */
    if (a->sending) {
        smtp_close(&a->sm);
        a->sending = false;
        free(a->out_msg);
        a->out_msg = NULL;
        say(a, tr("Sending was stopped"));
    } else if (a->c_dirty && !a->c_esc) {
        a->c_esc = true;
        snprintf(a->c_err, sizeof(a->c_err), tr("Not sent. \"Save draft\" keeps it; Cancel again throws the changes away."));
        return;
    }
    a->prompt = P_NONE;
    compose_free(a);
}

static void paint_picker(struct app *a)
{
    struct wlwin *w = &a->win;
    struct pgeo g;
    pick_geo(a, &g);
    wlcard_frame(w, &g.c, g.c.w, g.c.h, a->c_pic ? tr("Add pictures") : tr("Attach files"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    paint_field(w, g.field, a->pick_path, true, false);
    wlpicker_paint(w, &a->pk, pick_base(), a->pick_path, g.field.x, g.ly, g.field.w, g.rows, a->px, a->py, a->has_pointer);
    const char *bl[2] = { N_("Back"), a->c_pic ? N_("Insert") : N_("Attach") };
    uint32_t cols[2] = { lm_theme.btn_grey, lm_theme.btn_green };
    wlcard_buttons(w, &g.c, bl, 2, cols, a->c_hover, a->c_down, lm_theme.on_colour);
}

static struct box swatch_box(const struct cgeo *g, int k) { return (struct box){ g->swatch.x + k * 34, g->swatch.y, 30, 26 }; }

static struct box link_box(const struct cgeo *g)
{
    int x = g->c.x + WLCARD_PAD + wlcard_text_w(tr("Link address")) + 12;
    return (struct box){ x, g->status_y - 6, g->c.x + g->c.w - WLCARD_PAD - x, 28 };
}

static struct box ac_box(const struct cgeo *g, int focus, int k) { return (struct box){ g->f[focus].x, g->f[focus].y + g->f[focus].h + 2 + k * 28, g->f[focus].w, 28 }; }

static void paint_ac(struct app *a, const struct cgeo *g)
{
    if (!C_ADDR(a->c_focus) || !a->ac_n)
        return;
    struct wlwin *w = &a->win;
    struct box top = ac_box(g, a->c_focus, 0);
    wlwin_round_fill(w, top.x - 1, top.y - 1, top.w + 2, a->ac_n * 28 + 2, 9, lm_theme.accent);
    wlwin_round_fill(w, top.x, top.y, top.w, a->ac_n * 28, 8, lm_theme.background);
    for (int k = 0; k < a->ac_n; k++) {
        struct box b = ac_box(g, a->c_focus, k);
        const struct mb_entry *e = &a->book.v[a->ac_idx[k]];
        char one[360];
        mb_format(e, one, sizeof(one));
        if (k == a->ac_sel)
            wlwin_round_fill(w, b.x + 3, b.y + 2, b.w - 6, b.h - 4, 7, lm_mix_rgb(lm_theme.background, lm_theme.accent, 0.4));
        wlwin_text(w, b.x + 10, b.y + (b.h - LM_FONT_H) / 2, one, 1, lm_theme.text_bright, b.w - 20);
    }
}

static void paint_compose(struct app *a)
{
    struct wlwin *w = &a->win;
    if (a->c_pick)
        return paint_picker(a);
    struct cgeo g;
    compose_geo(a, &g);
    wlcard_frame(w, &g.c, g.c.w, g.c.h, a->c_title, lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    const char *lab[5] = { trc("mail", "To"), "Cc", trc("mail", "Subject"), "", "Bcc" };
    if (!g.from.w && sender(a)->tag > 0)                        /* (one account: no From row, the mark is in the title strip) */
        wlwin_round_fill(w, g.c.x + g.c.w - WLCARD_PAD - 10, g.c.y + (WLCARD_TITLE_H - 10) / 2, 10, 10, 5, TAG_COL[sender(a)->tag - 1]);
    if (g.from.w) {
        char who[600];
        const struct conf *sc = sender(a);
        snprintf(who, sizeof(who), "%.80s   %.200s", sc->acct, sender_address(a));
        wlwin_text(w, g.c.x + WLCARD_PAD, g.from.y + (g.from.h - LM_FONT_H) / 2, "From", 1, lm_theme.text_dim, 60);
        bool hot = a->has_pointer && in_box(g.from, a->px, a->py) && !a->sending;
        wlwin_round_fill(w, g.from.x, g.from.y, g.from.w, g.from.h, 8, lm_mix_rgb(lm_theme.background, hot ? lm_theme.accent : lm_theme.text_dim, 0.4));
        wlwin_round_fill(w, g.from.x + 1, g.from.y + 1, g.from.w - 2, g.from.h - 2, 7, lm_theme.field);
        int dot = sc->tag > 0 ? 16 : 0;                         /* the colour mark of the account the letter goes out through */
        if (dot)
            wlwin_round_fill(w, g.from.x + 10, g.from.y + (g.from.h - 10) / 2, 10, 10, 5, TAG_COL[sc->tag - 1]);
        wlwin_text(w, g.from.x + 10 + dot, g.from.y + (g.from.h - LM_FONT_H) / 2, who, 1, lm_theme.text_bright, g.from.w - 40 - dot);
        int cx = g.from.x + g.from.w - 18, cy = g.from.y + g.from.h / 2;
        wlrail_line(w, cx - 4, cy - 2, cx, cy + 2, 2, lm_theme.text_dim);
        wlrail_line(w, cx + 4, cy - 2, cx, cy + 2, 2, lm_theme.text_dim);
    }
    for (int k = 0; k < 5; k++) {
        if (!g.f[k].w)
            continue;
        wlwin_text(w, g.c.x + WLCARD_PAD, g.f[k].y + (g.f[k].h - LM_FONT_H) / 2, lab[k], 1, lm_theme.text_dim, 60);
        paint_field(w, g.f[k], c_buf(a, k), a->c_focus == k && !a->sending, false);
    }
    if (g.bcc_chip.w) {                                         /* "Bcc": the hidden receivers' row */
        bool hot = a->has_pointer && in_box(g.bcc_chip, a->px, a->py);
        wlwin_drop(w, g.bcc_chip.x, g.bcc_chip.y, g.bcc_chip.w, g.bcc_chip.h, lm_button_radius(13), hot ? lm_theme.btn_blue_lit : lm_theme.btn_slate);
        wlwin_text(w, g.bcc_chip.x + (g.bcc_chip.w - lm_font_text_width("Bcc")) / 2, g.bcc_chip.y + (g.bcc_chip.h - LM_FONT_H) / 2, "Bcc", 1, lm_theme.on_colour, 0);
    }
    bool bf = a->c_focus == 3 && !a->sending && !a->c_link;
    int st = me_style_now(&a->ed), para = me_para_now(&a->ed);
    for (int i = 0; i < T_COUNT; i++) {
        if (!g.tool[i].w)
            continue;
        unsigned cell = me_cell_now(&a->ed);
        bool in_cell = me_in_table(&a->ed);
        if (in_cell && i <= T_ITALIC)
            st = (int)((cell & ME_CF_BOLD ? 1 << T_BOLD : 0) | (cell & ME_CF_ITALIC ? 1 << T_ITALIC : 0));
        bool on = (i <= T_UNDER && (st & (1 << i))) || (i == T_SHADE && ME_CF_SHADE(cell)) || (i == T_TITLE && para == ME_P_HEADING) || (i == T_LIST && para == ME_P_BULLET) ||
                  (i == T_NUMBER && para == ME_P_NUMBER) || (i == T_QUOTE && para == ME_P_QUOTE) || (i == T_LINK && (a->c_link || me_link_now(&a->ed)[0])) ||
                  (i == T_COLOR && a->c_colors) || (i == T_SOURCE && a->c_src) || (i == T_PLAIN && a->c_plain) || (i == T_REMIND && a->c_remind);
        int al = in_cell ? (int)ME_CF_ALIGN(cell) : me_align_now(&a->ed);
        int face = me_font_now(&a->ed);
        const char *label = i == T_ALIGN ? al == 1 ? tr("Centre") : al == 2 ? tr("Right") : tr("Left") : i == T_FONT ? face == 1 ? tr("Serif") : face == 2 ? tr("Mono") : tr("Sans") : i == T_SOURCE && a->c_src ? tr("Editor") : i == T_REMIND ? REMIND_LABEL[a->c_remind] : TOOL[i];
        uint32_t col = tool_colour(i, a->c_tool == i);
        if (i == T_COLOR && me_color_now(&a->ed))
            col = me_color_rgb(me_color_now(&a->ed));                  /* (the button wears the colour in use) */
        paint_drop(w, g.tool[i], label, col, on);
    }
    for (int k = 0; g.swatch.w && k < ME_NCOLORS; k++) {
        struct box b = swatch_box(&g, k);
        paint_drop(w, b, "", me_color_rgb(k), me_color_now(&a->ed) == k);
    }
    wlwin_round_fill(w, g.body.x, g.body.y, g.body.w, g.body.h, 6, bf ? lm_theme.accent : lm_mix_rgb(lm_theme.background, lm_theme.text_dim, 0.4));
    wlwin_round_fill(w, g.body.x + 1, g.body.y + 1, g.body.w - 2, g.body.h - 2, 5, lm_theme.field);
    if (g.orig.w) {                                             /* the quoted letter: a click on the x puts it into the words as plain text */
        struct box b = g.orig;
        wlwin_drop(w, b.x, b.y, b.w, b.h, lm_button_radius(b.h / 2), lm_theme.btn_slate);
        wlwin_text(w, b.x + 10, b.y + (b.h - LM_FONT_H) / 2, tr("The original letter goes below, with its looks"), 1, lm_theme.text, b.w - 150);
        wlwin_text(w, b.x + b.w - 132, b.y + (b.h - LM_FONT_H) / 2, tr("Edit as text  x"), 1, lm_theme.text, 124);
    }
    struct wlsbar sb;
    if (a->c_src) {
        wlarea_paint(&a->c_srca, w, g.text.x + 4, g.text.y + 2, g.text.w - 8, g.text.h - 4, bf, lm_theme.text_bright, lm_theme.accent);
        sb = (struct wlsbar){ g.body.x + g.body.w - wlsbar_w() - 3, g.body.y + 3, wlsbar_w(), g.body.h - 6, wlarea_lines(&a->c_srca, g.text.w - 8), LM_MAX(1, (g.text.h - 4) / (LM_FONT_H + 4)), a->c_srca.top };
    } else {
        me_paint(&a->ed, w, g.text.x, g.text.y, g.text.w, g.text.h, bf);
        sb = (struct wlsbar){ g.body.x + g.body.w - wlsbar_w() - 3, g.body.y + 3, wlsbar_w(), g.body.h - 6, me_height(&a->ed), g.text.h, a->ed.top };
    }
    wlsbar_paint(w, &sb, a->c_grab >= 0);
    for (int i = 0; i < a->c_natt; i++) {                      /* the files: a click on the x takes one off */
        struct box b = catt_box(&g, i);
        bool over = a->has_pointer && in_box(b, a->px, a->py) && a->px >= b.x + b.w - 26;
        wlwin_drop(w, b.x, b.y, b.w, b.h, lm_button_radius(b.h / 2), lm_theme.btn_slate);
        char t[32];                                             /* the size keeps its place: a long name is what gets cut */
        if (a->c_att[i].len >= 1 << 20)
            snprintf(t, sizeof(t), "%.1f MB", (double)a->c_att[i].len / (1 << 20));
        else
            snprintf(t, sizeof(t), "%.0f kB", (double)a->c_att[i].len / 1024.0 + 0.5);
        int sw = lm_font_text_width(t);
        wlwin_text(w, b.x + 10, b.y + (b.h - LM_FONT_H) / 2, a->c_att[i].name, 1, lm_theme.text, b.w - 44 - sw);
        wlwin_text(w, b.x + b.w - 28 - sw, b.y + (b.h - LM_FONT_H) / 2, t, 1, lm_theme.text_dim, 0);
        int cx = b.x + b.w - 15, cy = b.y + b.h / 2;
        uint32_t xc = over ? lm_theme.warn : lm_theme.text_dim;
        wlrail_line(w, cx - 4, cy - 4, cx + 4, cy + 4, 2, xc);
        wlrail_line(w, cx - 4, cy + 4, cx + 4, cy - 4, 2, xc);
    }
    if (a->sending)
        wlwin_text(w, g.c.x + WLCARD_PAD, g.status_y, tr("Sending..."), 1, lm_theme.text_dim, g.c.w - 2 * WLCARD_PAD);
    else if (a->saving)
        wlwin_text(w, g.c.x + WLCARD_PAD, g.status_y, tr("Saving the draft..."), 1, lm_theme.text_dim, g.c.w - 2 * WLCARD_PAD);
    else if (a->c_err[0])
        wlwin_text(w, g.c.x + WLCARD_PAD, g.status_y, a->c_err, 1, lm_theme.warn, g.c.w - 2 * WLCARD_PAD);
    else if (a->c_link) {
        wlwin_text(w, g.c.x + WLCARD_PAD, g.status_y, tr("Link address"), 1, lm_theme.text_dim, 0);
        paint_field(w, link_box(&g), a->c_url, true, false);
    } else if (me_link_now(&a->ed)[0])
        wlwin_text(w, g.c.x + WLCARD_PAD, g.status_y, me_link_now(&a->ed), 1, lm_theme.text_dim, g.c.w - 2 * WLCARD_PAD);
    else
        wlwin_text(w, g.c.x + WLCARD_PAD, g.status_y, tr("Ctrl+Enter sends, Ctrl+S saves a draft, Ctrl+O attaches."), 1, lm_theme.text_dim, g.c.w - 2 * WLCARD_PAD);
    const char *bl[4] = { N_("Attach"), N_("Save draft"), a->sending ? N_("Stop") : N_("Cancel"), N_("Send") };
    uint32_t cols[4] = { lm_theme.btn_blue, lm_theme.btn_blue, lm_theme.btn_grey, a->sending ? lm_mix_rgb(lm_theme.btn_green, lm_theme.background, 0.6) : lm_theme.btn_green };
    wlcard_buttons(w, &g.c, bl, 4, cols, a->c_hover, a->c_down, lm_theme.on_colour);
    ac_update(a);
    paint_ac(a, &g);
}

/* ---- the settings card ---- */

enum { ST_NOTIFY, ST_CARD, ST_THREADS, ST_CACHE, ST_SEEN, ST_SENDER, ST_START, ST_DARK, ST_N };
#define ST_W 540
#define ST_H 554
#define ST_PITCH 34
#define ST_ROW 24

struct sgeo {
    struct wlcard c;
    struct box sw[ST_N], list;
    int vis;
};

static void settings_geo(const struct app *a, struct sgeo *g)
{
    card_rect(a, &g->c, ST_W, ST_H);
    for (int k = 0; k < ST_N; k++)
        g->sw[k] = (struct box){ g->c.x + g->c.w - WLCARD_PAD - 150, g->c.y + 50 + k * ST_PITCH, 150, 28 };       /* (the same size for every switch) */
    int y = g->c.y + 50 + ST_N * ST_PITCH + LM_FONT_H + 16, h = g->c.y + g->c.h - 62 - y;
    g->list = (struct box){ g->c.x + WLCARD_PAD, y, g->c.w - 2 * WLCARD_PAD, LM_MAX(h, ST_ROW) };
    g->vis = LM_MAX(1, g->list.h / ST_ROW);
}

static void settings_bar(const struct app *a, const struct sgeo *g, struct wlsbar *s)
{
    *s = (struct wlsbar){ g->list.x + g->list.w - wlsbar_w(), g->list.y, wlsbar_w(), g->list.h, a->st_nwho, g->vis, a->st_top };
}

static void settings_who(struct app *a)
{
    char path[PATH_MAX], line[300];
    a->st_nwho = 0;
    FILE *f = pictures_path(a, path, sizeof(path)) ? fopen(path, "re") : NULL;
    while (f && a->st_nwho < (int)LM_ARRAY_LEN(a->st_who) && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0])
            snprintf(a->st_who[a->st_nwho++], sizeof(a->st_who[0]), "%.199s", line);
    }
    if (f)
        fclose(f);
}

static bool settings_on(const struct app *a, int k)
{
    return k == ST_NOTIFY ? !a->no_notify : k == ST_CARD ? a->card_on : k == ST_THREADS ? a->threads : k == ST_DARK ? a->dark_pages : a->nacct > 0 && !a->cf.no_cache;
}

static void settings_open(struct app *a)
{
    settings_who(a);
    a->st_top = 0;
    a->st_held = false;
    a->st_hover = a->st_bhover = a->st_bdown = -1;
    a->prompt = P_SETTINGS;
    a->win.redraw = true;
}

static void paint_settings(struct app *a)
{
    struct wlwin *w = &a->win;
    struct sgeo g;
    settings_geo(a, &g);
    wlcard_frame(w, &g.c, g.c.w, g.c.h, tr("Mail settings"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    char cache[160];
    snprintf(cache, sizeof(cache), tr("Keep mail on this computer (%.80s)"), a->nacct ? a->cf.acct : tr("no account"));
    const char *names[ST_N] = { N_("New mail notifications"), N_("Card on the desktop: the unread mail"), N_("Conversations: a letter and its answers in one row"), cache, N_("An opened letter is marked as read"), N_("New messages go out through"), N_("Open at the start"), N_("HTML letters in dark colours") };
    for (int k = 0; k < ST_N; k++) {
        wlwin_text(w, g.c.x + WLCARD_PAD, g.sw[k].y + (g.sw[k].h - LM_FONT_H) / 2, tr(names[k]), 1, lm_theme.text, g.c.w - 2 * WLCARD_PAD - g.sw[k].w - 12);
        char when[24];
        snprintf(when, sizeof(when), "%s", tr("At once"));
        if (k == ST_SEEN && a->mark_read < 0)
            snprintf(when, sizeof(when), tr("By hand"));
        else if (k == ST_SEEN && a->mark_read > 0)
            snprintf(when, sizeof(when), tr("After %d s"), a->mark_read);
        bool hot = a->st_hover == k;
        const char *label;
        uint32_t col;
        if (k == ST_SENDER) {                                   /* the account new messages are written from: a click goes round */
            int d = send_default(a);
            label = d >= 0 ? a->accts[d].acct : tr("The open one");
            col = hot ? lm_theme.btn_purple_lit : lm_theme.btn_purple;
        } else if (k == ST_START) {                             /* the account opened at the start: a click goes round */
            int d = -1;
            for (int i = 0; a->start_with[0] && i < a->nacct; i++)
                if (!strcmp(a->accts[i].acct, a->start_with))
                    d = i;
            label = d >= 0 ? a->accts[d].acct : tr("The last one used");
            col = hot ? lm_theme.btn_purple_lit : lm_theme.btn_purple;
        } else if (k == ST_SEEN) {
            label = when;
            col = hot ? lm_theme.btn_blue_lit : lm_theme.btn_blue;
        } else if (settings_on(a, k)) {
            label = tr("On");
            col = hot ? lm_theme.btn_green_lit : lm_theme.btn_green;
        } else {
            label = tr("Off");
            col = hot ? lm_theme.btn_slate_lit : lm_theme.btn_slate;
        }
        paint_drop(w, g.sw[k], label, col, false);
    }
    wlwin_text(w, g.list.x, g.list.y - LM_FONT_H - 6, tr("Pictures in letters are always loaded from:"), 1, lm_theme.text_dim, g.list.w);
    if (!a->st_nwho)
        wlwin_text(w, g.list.x, g.list.y + 4, tr("Nobody yet: \"Always\" beside \"Load pictures\" adds a sender."), 1, lm_theme.text_dim, g.list.w);
    struct wlsbar sb;
    settings_bar(a, &g, &sb);
    int wide = g.list.w - (wlsbar_on(&sb) ? wlsbar_w() + 4 : 0);
    for (int k = 0; k < g.vis && a->st_top + k < a->st_nwho; k++) {
        int y = g.list.y + k * ST_ROW;
        wlwin_text(w, g.list.x + 4, y + (ST_ROW - LM_FONT_H) / 2, a->st_who[a->st_top + k], 1, lm_theme.text_bright, wide - 32);
        if (a->st_hover == 10 + k)
            wlwin_round_fill(w, g.list.x + wide - 22, y + 2, 20, 20, 10, lm_theme.btn_red);
        wlwin_text(w, g.list.x + wide - 12 - lm_font_text_width("x") / 2, y + (ST_ROW - LM_FONT_H) / 2, "x", 1, lm_theme.text_bright, 0);
    }
    wlsbar_paint(w, &sb, a->st_held);
    const char *bl[4] = { N_("Add..."), N_("Edit..."), N_("Rules..."), N_("Close") };
    uint32_t cols[4] = { lm_theme.btn_green, lm_theme.btn_blue, lm_theme.btn_slate, lm_theme.btn_grey };
    wlcard_buttons(w, &g.c, bl, 4, cols, a->st_bhover, a->st_bdown, lm_theme.on_colour);
    static const char *const tips[4] = { N_("Add an account"), N_("Change an account"), N_("Rules for incoming letters"), N_("Close the settings") };
    if (a->st_bhover >= 0 && a->st_bhover < 4) {                /* the name of the button under the pointer, over it */
        int bx, by, bw, bh;
        wlcard_button_rect(&g.c, a->st_bhover, 4, &bx, &by, &bw, &bh);
        int tw = lm_font_text_width(tr(tips[a->st_bhover])) + 18, tx = bx + bw - tw;
        if (tx < g.c.x + 8)
            tx = g.c.x + 8;
        wlwin_round_fill(w, tx - 1, by - 34, tw + 2, 28, 14, lm_theme.text_dim);
        wlwin_round_fill(w, tx, by - 33, tw, 26, 13, lm_theme.background);
        wlwin_text(w, tx + 9, by - 33 + (26 - LM_FONT_H) / 2, tr(tips[a->st_bhover]), 1, lm_theme.text_bright, 0);
    }
}

/* ---- the "Move to" card ---- */

#define MV_W 360
#define MV_H 420

struct mgeo {
    struct wlcard c;
    struct box list;
    int vis, n, fo[256];                /* the folders a letter may go to */
};

static void move_geo(const struct app *a, struct mgeo *g)
{
    card_rect(a, &g->c, MV_W, MV_H);
    g->list = (struct box){ g->c.x + 12, g->c.y + 46, g->c.w - 24, LM_MAX(g->c.h - 46 - 62, FROW_H) };
    g->vis = LM_MAX(1, g->list.h / FROW_H);
    g->n = 0;
    for (int i = 0; i < a->nfo && g->n < (int)LM_ARRAY_LEN(g->fo); i++)
        if (move_to_ok(a, i))
            g->fo[g->n++] = i;
}

static void move_bar(const struct app *a, const struct mgeo *g, struct wlsbar *s)
{
    *s = (struct wlsbar){ g->list.x + g->list.w - wlsbar_w(), g->list.y, wlsbar_w(), g->list.h, g->n, g->vis, a->mv_top };
}

static void move_open(struct app *a, uint32_t uid)
{
    struct mgeo g;
    move_geo(a, &g);
    if (a->uni >= 0 || find_uid(a, uid) < 0 || !g.n) {
        say(a, a->feed >= 0 ? tr("News are not moved") : tr("There is no other folder to move it to"));
        return;
    }
    a->mv_uid = uid;
    a->mv_top = a->mv_sel = 0;
    a->mv_held = false;
    a->mv_hover = a->mv_bhover = a->mv_bdown = -1;
    a->prompt = P_MOVE;
    a->win.redraw = true;
}

static void paint_move(struct app *a)
{
    struct wlwin *w = &a->win;
    struct mgeo g;
    move_geo(a, &g);
    char title[48];
    snprintf(title, sizeof(title), "%s", tr("Move to"));
    if (a->nmark > 1 && mark_of(a, a->mv_uid) >= 0)
        snprintf(title, sizeof(title), tr("Move %d letters to"), a->nmark);
    wlcard_frame(w, &g.c, g.c.w, g.c.h, title, lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    struct wlsbar sb;
    move_bar(a, &g, &sb);
    int rw = g.list.w - (wlsbar_on(&sb) ? wlsbar_w() + 4 : 0);
    for (int k = 0; k < g.vis && a->mv_top + k < g.n; k++) {
        int y = g.list.y + k * FROW_H, i = a->mv_top + k;
        if (i == a->mv_sel)
            wlwin_round_fill(w, g.list.x, y + 1, rw, FROW_H - 2, 8, lm_mix_rgb(lm_theme.background, lm_theme.accent, 0.3));
        else if (i == a->mv_hover)
            wlwin_round_fill(w, g.list.x, y + 1, rw, FROW_H - 2, 8, lm_theme.button_hover);
        const struct imap_folder *f = &a->fo[g.fo[i]];
        int ind = LM_MIN(folder_depth(f), 4) * 12;
        wlwin_text(w, g.list.x + 12 + ind, y + (FROW_H - LM_FONT_H) / 2, folder_leaf(f), 1, lm_theme.text_bright, rw - 20 - ind);
    }
    wlsbar_paint(w, &sb, a->mv_held);
    const char *bl[1] = { N_("Cancel") };
    uint32_t cols[1] = { lm_theme.btn_grey };
    wlcard_buttons(w, &g.c, bl, 1, cols, a->mv_bhover, a->mv_bdown, lm_theme.on_colour);
}

static void move_choose(struct app *a, int k)
{
    struct mgeo g;
    move_geo(a, &g);
    a->prompt = P_NONE;
    if (k >= 0 && k < g.n)
        move_letters(a, a->mv_uid, g.fo[k]);
    a->win.redraw = true;
}

/* "Read / unread" and "Star": the open letter's, or all the chosen ones alike (on, unless every one of them has it already). */
static void flag_letters(struct app *a, unsigned flag)
{
    a->read_uid = 0;
    if (a->uni >= 0)
        return;
    if (!a->nmark) {
        if (a->msel >= 0 && a->msel < a->nms)
            set_flag(a, a->msel, flag, !(a->ms[a->msel].flags & flag));
        return;
    }
    bool on = false;
    for (int k = 0; k < a->nmark; k++) {
        int i = find_uid(a, a->mark[k]);
        on |= i >= 0 && !(a->ms[i].flags & flag);
    }
    for (int k = 0; k < a->nmark; k++)
        set_flag(a, find_uid(a, a->mark[k]), flag, on);
}

/* ---- a folder: new, renamed, deleted ---- */

enum { FN_NEW, FN_RENAME, FN_DELETE, FN_GROUP };
#define FN_W 440
#define FN_H 200

static struct box fn_field(const struct wlcard *c) { return (struct box){ c->x + WLCARD_PAD, c->y + 56 + LM_FONT_H + 8, c->w - 2 * WLCARD_PAD, 30 }; }

static int folder_by_path(const struct app *a, const char *path)
{
    for (int i = 0; path[0] && i < a->nfo; i++)
        if (!strcmp(a->fo[i].path, path))
            return i;
    return -1;
}

/* A click on an account's header (k = nacct: "Add account..."): the one in use folds, another one is gone to. */
static void account_row_click(struct app *a, int k)
{
    if (k == a->nacct)
        new_account_card(a);
    else if (k != a->acur)
        switch_account(a, k);
    else if (a->phase != PH_CONNECTING && a->phase != PH_ONLINE)
        switch_account(a, k);                                   /* (not connected: the header tries again) */
    else {
        a->acc_shut = !a->acc_shut;
        a->ftop = 0;
    }
    a->win.redraw = true;
}

static bool same_parent(const char *x, const char *y, char dl)
{
    const char *px = strrchr(x, dl), *py = strrchr(y, dl);
    if (!px || !py)
        return !px && !py;
    return px - x == py - y && !strncmp(x, y, (size_t)(px - x));
}

/* The folder dragged (a->fdr) goes before or after one of its brothers: the one under the pointer, or the one whose folders it is over. */
static bool folder_drop(const struct app *a, const struct lay *L, double x, double y, int *sib, bool *after)
{
    int d = a->fdr, h = folder_at(a, L, x, y);
    if (d < 0 || d >= a->nfo || h < 0 || h >= a->nfo || !a->fo[d].delim)
        return false;
    char dl = a->fo[d].delim, path[300];
    snprintf(path, sizeof(path), "%s", a->fo[h].path);
    while (!same_parent(path, a->fo[d].path, dl)) {
        char *sl = strrchr(path, dl);
        if (!sl)
            return false;
        *sl = 0;
    }
    int si = folder_by_path(a, path);
    int ry = si >= 0 ? frow_y(a, L, si) : -1;
    if (si < 0 || si == d || ry < 0)
        return false;
    *sib = si;
    *after = y >= ry + FROW_H / 2;
    return true;
}

/* Dropped: the order of the brothers is changed, kept in the file, and the list sorted again. */
static void folder_reorder(struct app *a, int d, int sib, bool after)
{
    char dp[256], sp[256];
    char dl = a->fo[d].delim;
    snprintf(dp, sizeof(dp), "%.255s", a->fo[d].path);
    snprintf(sp, sizeof(sp), "%.255s", a->fo[sib].path);
    static char cur[FORDER_MAX][256];
    int n = LM_MIN(a->nfo, FORDER_MAX), slots[FORDER_MAX], ns = 0, sibs[FORDER_MAX];
    for (int i = 0; i < n; i++) {
        snprintf(cur[i], sizeof(cur[0]), "%.255s", a->fo[i].path);
        if (same_parent(cur[i], dp, dl)) {
            slots[ns] = i;
            sibs[ns++] = i;
        }
    }
    int order[FORDER_MAX], no = 0;                              /* the brothers (indexes into cur), the dragged one moved */
    for (int k = 0; k < ns; k++)
        if (strcmp(cur[sibs[k]], dp))
            order[no++] = sibs[k];
    int at = 0;
    for (int k = 0; k < no; k++)
        if (!strcmp(cur[order[k]], sp))
            at = k + (after ? 1 : 0);
    char moved[FORDER_MAX][256];
    for (int k = 0; k < ns; k++) {                              /* the brothers' paths in their new order */
        int src = k < at ? order[k] : k == at ? -1 : order[k - 1];
        snprintf(moved[k], sizeof(moved[0]), "%.255s", src < 0 ? dp : cur[src]);
    }
    for (int k = 0; k < ns; k++)
        snprintf(cur[slots[k]], sizeof(cur[0]), "%.255s", moved[k]);
    folder_order_load(a);                                       /* (g_ord: the array) */
    for (int i = 0; i < n; i++)
        snprintf(g_ord[i], sizeof(g_ord[0]), "%.255s", cur[i]);
    g_nord = n;
    folder_order_save(a);
    char keep[256] = "";
    if (a->fsel >= 0 && a->fsel < a->nfo)
        snprintf(keep, sizeof(keep), "%.255s", a->fo[a->fsel].path);
    qsort(a->fo, (size_t)a->nfo, sizeof(*a->fo), folder_cmp);
    a->fsel = keep[0] ? folder_by_path(a, keep) : a->fsel;
    a->win.redraw = true;
}

/* Account `from` is put where `to` is; the others move over. */
static void account_move(struct app *a, int from, int to)
{
    bg_stop(a);                                                 /* (the numbers of the accounts change) */
    memset(a->bdone, 0, sizeof(a->bdone));
    if (from < 0 || to < 0 || from >= a->nacct || to >= a->nacct || from == to)
        return;
    a->accts[a->acur] = a->cf;
    struct conf c = a->accts[from];
    static char pw[OAUTH_TOK + 64];
    memcpy(pw, a->accts_pass[from], sizeof(pw));
    int step = to > from ? 1 : -1;
    for (int i = from; i != to; i += step) {
        a->accts[i] = a->accts[i + step];
        memcpy(a->accts_pass[i], a->accts_pass[i + step], sizeof(a->accts_pass[i]));
    }
    a->accts[to] = c;
    memcpy(a->accts_pass[to], pw, sizeof(pw));
    explicit_bzero(pw, sizeof(pw));
    if (a->acur == from)
        a->acur = to;
    else if (to > from && a->acur > from && a->acur <= to)
        a->acur--;
    else if (to < from && a->acur >= to && a->acur < from)
        a->acur++;
    conf_save(a);
    a->win.redraw = true;
}

/* Where an account dragged over (x, y) would go: before the account with this number (nacct: last). */
static int account_drop(const struct app *a, const struct lay *L, double x, double y)
{
    if (x < L->fx || x >= L->fx + L->fw)
        return -1;
    for (int k = 0; k < a->nacct; k++) {
        int ay = acc_y(a, L, k);
        if (ay >= 0 && y < ay + FROW_H / 2)
            return k;
    }
    return a->nacct;
}

/* Fold the folders inside folder i away, or list them again. A shown folder that goes under the fold is left for the one that holds it. */
static void folder_toggle(struct app *a, int i)
{
    bool was = false;
    for (int k = 0; k < a->nfshut; k++)
        if (!strcmp(a->fshut[k], a->fo[i].path)) {
            memmove(a->fshut[k], a->fshut[--a->nfshut], sizeof(a->fshut[0]));
            was = true;
            break;
        }
    if (!was && a->nfshut < (int)LM_ARRAY_LEN(a->fshut) && strlen(a->fo[i].path) < sizeof(a->fshut[0]))
        snprintf(a->fshut[a->nfshut++], sizeof(a->fshut[0]), "%s", a->fo[i].path);
    fold_save(a);
    if (a->fsel >= 0 && a->fsel < a->nfo && folder_hidden(a, a->fsel) && !(a->fo[i].attr & IMAP_F_NOSELECT))
        select_folder(a, i);
    a->win.redraw = true;
}

static bool folder_has_children(const struct app *a, int i)
{
    size_t n = strlen(a->fo[i].path);
    for (int k = 0; a->fo[i].delim && k < a->nfo; k++)
        if (!strncmp(a->fo[k].path, a->fo[i].path, n) && a->fo[k].path[n] == a->fo[i].delim)
            return true;
    return false;
}

/* `path`: the folder the card is about (renamed, deleted, or the one the new one goes under; "" = under none). */
static void folder_card(struct app *a, int mode, const char *path)
{
    int i = folder_by_path(a, path);
    if (a->phase != PH_ONLINE || (mode != FN_NEW && i < 0))
        return;
    a->fn_mode = mode;
    a->fn_text[0] = a->fn_err[0] = a->fn_path[0] = a->fn_parent[0] = 0;
    if (i >= 0) {
        snprintf(a->fn_path, sizeof(a->fn_path), "%s", a->fo[i].path);
        const char *leaf = folder_leaf(&a->fo[i]);
        if (mode == FN_NEW)
            snprintf(a->fn_parent, sizeof(a->fn_parent), "%.*s%c", (int)sizeof(a->fn_parent) - 3, a->fo[i].name, a->fo[i].delim);
        else
            snprintf(a->fn_parent, sizeof(a->fn_parent), "%.*s", (int)(leaf - a->fo[i].name), a->fo[i].name);
        if (mode != FN_NEW)
            snprintf(a->fn_text, sizeof(a->fn_text), "%.99s", leaf);
    }
    a->fn_hover = a->fn_down = -1;
    a->prompt = P_FOLDER;
    a->win.redraw = true;
}

static void paint_folder_card(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    card_rect(a, &c, FN_W, FN_H);
    static const char *const title[4] = { N_("New folder"), N_("Rename folder"), N_("Delete folder?"), N_("Folder of the feed") }, *const go[4] = { N_("Create"), N_("Rename"), N_("Delete"), N_("Set") };
    wlcard_frame(w, &c, c.w, c.h, tr(title[a->fn_mode]), a->fn_mode == FN_DELETE ? lm_theme.btn_red : lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    int x = c.x + WLCARD_PAD, wide = c.w - 2 * WLCARD_PAD;
    if (a->fn_mode == FN_GROUP)
        snprintf(a->fn_parent, sizeof(a->fn_parent), "%s", "");
    if (a->fn_mode == FN_DELETE) {
        int i = folder_by_path(a, a->fn_path);
        char t[160];
        int n = i >= 0 ? a->fo[i].messages : -1;
        if (n >= 0)
            snprintf(t, sizeof(t), trn("It and its %d letter are removed from the server.", "It and its %d letters are removed from the server.", n), n);
        else
            snprintf(t, sizeof(t), tr("It and the letters in it are removed from the server."));
        wlwin_text_bold(w, x, c.y + 56, a->fn_text, 1, lm_theme.text_bright, wide);
        wlwin_text(w, x, c.y + 56 + LM_FONT_H + 8, t, 1, lm_theme.text, wide);
        wlwin_text(w, x, c.y + 56 + 2 * (LM_FONT_H + 8), tr("This cannot be undone."), 1, lm_theme.text_bright, wide);
    } else {
        char t[400];
        snprintf(t, sizeof(t), "%s", a->fn_mode == FN_GROUP ? tr("Folder (empty: none)") : tr("Name"));
        if (a->fn_mode == FN_NEW && a->fn_parent[0])
            snprintf(t, sizeof(t), tr("Name (inside %.*s)"), (int)strlen(a->fn_parent) - 1, a->fn_parent);
        wlwin_text(w, x, c.y + 56, t, 1, lm_theme.text_dim, wide);
        paint_field(w, fn_field(&c), a->fn_text, true, false);
        if (a->fn_err[0])
            wlwin_text(w, x, fn_field(&c).y + 36, a->fn_err, 1, lm_theme.warn, wide);
    }
    const char *bl[2] = { N_("Cancel"), go[a->fn_mode] };
    uint32_t cols[2] = { lm_theme.btn_grey, a->fn_mode == FN_DELETE ? lm_theme.btn_red : lm_theme.btn_green };
    wlcard_buttons(w, &c, bl, 2, cols, a->fn_hover, a->fn_down, lm_theme.on_colour);
}

static void on_folder_changed(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)r;
    struct ctx *c = ud;
    struct app *a = c->a;
    free(c);
    if (!ok)
        say(a, tr("The server refused: %s"), text);
    imap_cmd(im, on_list, mkctx(a, 0, 1), "LIST \"\" \"*\"");
}

static void folder_act(struct app *a, int k)
{
    a->win.redraw = true;
    if (k != 1) {
        a->prompt = P_NONE;
        return;
    }
    if (a->fn_mode == FN_GROUP) {                               /* the feed goes into a folder of the News box (or out of it) */
        feeds_set_group(&a->feeds, a->fn_feed, a->fn_text);
        a->prompt = P_NONE;
        return;
    }
    int i = folder_by_path(a, a->fn_path);
    if (a->phase != PH_ONLINE || (a->fn_mode != FN_NEW && i < 0)) {
        a->prompt = P_NONE;
        return;
    }
    char from[400], to[900], whole[520];
    int at = folder_by_path(a, a->fsel >= 0 && a->fsel < a->nfo ? a->fo[a->fsel].path : "");
    snprintf(a->fn_keep, sizeof(a->fn_keep), "%s", at >= 0 ? a->fo[at].path : "");
    if (a->fn_mode != FN_DELETE) {
        char delim = i >= 0 ? a->fo[i].delim : a->nfo ? a->fo[0].delim : 0;
        if (!a->fn_text[0]) {
            snprintf(a->fn_err, sizeof(a->fn_err), tr("Write a name"));
            return;
        }
        if (delim && strchr(a->fn_text, delim)) {
            snprintf(a->fn_err, sizeof(a->fn_err), tr("A name cannot have \"%c\" in it"), delim);
            return;
        }
        snprintf(whole, sizeof(whole), "%s%s", a->fn_parent, a->fn_text);
        if (!imap_folder_arg(whole, to, sizeof(to))) {
            snprintf(a->fn_err, sizeof(a->fn_err), tr("That name is too long"));
            return;
        }
    }
    a->prompt = P_NONE;
    if (a->fn_mode == FN_NEW) {
        imap_cmd(&a->im, on_folder_changed, mkctx(a, 0, 0), "CREATE %s", to);
        return;
    }
    if (!imap_quote(a->fn_path, from, sizeof(from)))
        return;
    if (a->fn_mode == FN_RENAME) {
        if (at == i && at >= 0) {                               /* (the shown one goes on under its new name) */
            char *u = mm_utf7_encode(whole);
            snprintf(a->fn_keep, sizeof(a->fn_keep), "%s", u ? u : "");
            free(u);
        }
        imap_cmd(&a->im, on_folder_changed, mkctx(a, 0, 0), "RENAME %s %s", from, to);
    } else {
        if (at == i)                                            /* a folder that is open is left first */
            for (int n = 0; n < a->nfo; n++)
                if (a->fo[n].attr & IMAP_F_INBOX) {
                    select_folder(a, n);
                    snprintf(a->fn_keep, sizeof(a->fn_keep), "%s", a->fo[n].path);
                }
        imap_cmd(&a->im, on_folder_changed, mkctx(a, 0, 0), "DELETE %s", from);
    }
}

/* ---- the search in every folder ---- */

static void simple_card_pointer(struct app *a, uint32_t op, const union lm_arg *args, int w, int h, int nbtn, int *hover, int *down, void (*act)(struct app *, int));

#define GS_W 560
#define GS_H 440
#define GS_ROW 40
#define GS_EACH 15                                              /* the newest hits of each folder that are listed */
#define GS_MAX 300

static void g_step(struct app *a);

struct ggeo {
    struct wlcard c;
    struct box list;
    int vis;
};

static void g_geo(const struct app *a, struct ggeo *g)
{
    card_rect(a, &g->c, GS_W, GS_H);
    g->list = (struct box){ g->c.x + 12, g->c.y + 70, g->c.w - 24, LM_MAX(g->c.h - 70 - 62, GS_ROW) };
    g->vis = LM_MAX(1, g->list.h / GS_ROW);
}

static void g_bar(const struct app *a, const struct ggeo *g, struct wlsbar *s)
{
    *s = (struct wlsbar){ g->list.x + g->list.w - wlsbar_w(), g->list.y, wlsbar_w(), g->list.h, a->ngr, g->vis, a->g_top };
}

static void on_g_headers(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)text;
    struct ctx *c = ud;
    struct app *a = c->a;
    bool mine = c->gen == a->g_gen && a->g_run;
    int fo = c->aux;
    free(c);
    if (!mine)
        return;
    for (int i = 0; ok && i < r->n; i++) {
        struct imap_msg m;
        if (!imap_msg_from(r->line[i], &m))
            continue;
        if (a->ngr < GS_MAX) {
            if (a->ngr == a->grcap) {
                int nc = a->grcap ? a->grcap * 2 : 64;
                struct gres *g = realloc(a->gr, (size_t)nc * sizeof(*g));
                if (!g) {
                    imap_msg_free(&m);
                    continue;
                }
                a->gr = g;
                a->grcap = nc;
            }
            struct gres *g = &a->gr[a->ngr++];
            g->fo = fo;
            g->uid = m.uid;
            g->flags = m.flags;
            g->date = m.date;
            snprintf(g->from, sizeof(g->from), "%s", m.from ? m.from : "");
            snprintf(g->subject, sizeof(g->subject), "%s", m.subject ? m.subject : "");
        }
        imap_msg_free(&m);
    }
    g_step(a);
}

static void on_g_search(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)text;
    struct ctx *c = ud;
    struct app *a = c->a;
    bool mine = c->gen == a->g_gen && a->g_run;
    int fo = c->aux;
    free(c);
    if (!mine)
        return;
    uint32_t all[4096];
    int na = 0;
    for (int i = 0; ok && i < r->n; i++) {
        const struct imap_node *k = r->line[i]->kid;
        if (!k || !k->next || !imap_is(k->next, "SEARCH"))
            continue;
        for (k = k->next->next; k; k = k->next) {
            uint32_t u = imap_u32(k);
            if (u && na < (int)LM_ARRAY_LEN(all))
                all[na++] = u;
        }
    }
    if (!na) {
        g_step(a);
        return;
    }
    if (na > 1)
        qsort(all, (size_t)na, sizeof(*all), cmp_u32_desc);
    int n = LM_MIN(na, GS_EACH);
    char set[GS_EACH * 11 + 1];
    size_t at = 0;
    for (int i = 0; i < n; i++)
        at += (size_t)snprintf(set + at, sizeof(set) - at, "%s%u", i ? "," : "", all[i]);
    a->g_found += na;
    struct ctx *cc = mkctx(a, 0, fo);
    if (cc)
        cc->gen = a->g_gen;
    imap_cmd(&a->im, on_g_headers, cc,
             "UID FETCH %s (UID FLAGS INTERNALDATE RFC822.SIZE BODY.PEEK[HEADER.FIELDS (FROM TO SUBJECT DATE MESSAGE-ID REFERENCES IN-REPLY-TO)])", set);
}

static void on_g_select(struct imap *im, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)im;
    (void)text;
    (void)r;
    struct ctx *c = ud;
    struct app *a = c->a;
    bool mine = c->gen == a->g_gen && a->g_run;
    int fo = c->aux;
    free(c);
    if (!mine)
        return;
    if (!ok) {
        g_step(a);
        return;
    }
    struct ctx *cc = mkctx(a, 0, fo);
    if (cc)
        cc->gen = a->g_gen;
    char cmd[900], lit[400];
    bool has_lit;
    if (!search_build(a->g_q, cmd, sizeof(cmd), lit, sizeof(lit), &has_lit))
        snprintf(cmd, sizeof(cmd), "UID SEARCH CHARSET UTF-8 TEXT \"\""), has_lit = false;
    if (has_lit)
        imap_cmd_cont(&a->im, on_g_search, cc, lit, "%s", cmd);
    else
        imap_cmd(&a->im, on_g_search, cc, "%s", cmd);
}

/* The next folder is asked (read only: EXAMINE); after the last the folder that was shown is shown again. */
static void g_step(struct app *a)
{
    a->win.redraw = true;
    while (a->g_next < a->nfo && (a->fo[a->g_next].attr & IMAP_F_NOSELECT))
        a->g_next++;
    if (a->g_next >= a->nfo || a->ngr >= GS_MAX) {
        a->g_run = false;
        a->g_cur = -1;
        if (a->fsel >= 0 && a->fsel < a->nfo)
            select_folder(a, a->fsel);                          /* (the server's selected folder is the shown one again) */
        return;
    }
    int fo = a->g_cur = a->g_next++;
    char q[400];
    if (!imap_quote(a->fo[fo].path, q, sizeof(q))) {
        g_step(a);
        return;
    }
    struct ctx *c = mkctx(a, 0, fo);
    if (c)
        c->gen = a->g_gen;
    imap_cmd(&a->im, on_g_select, c, "EXAMINE %s", q);
}

static void global_search(struct app *a)
{
    if (a->phase != PH_ONLINE || a->feed >= 0 || !a->s_text[0] || a->g_run)
        return;
    snprintf(a->g_q, sizeof(a->g_q), "%s", a->s_text);
    a->ngr = 0;
    a->g_next = 0;
    a->g_top = a->g_found = 0;
    a->g_hover = a->g_bhover = a->g_bdown = -1;
    a->g_held = false;
    a->g_gen++;
    a->g_run = true;
    a->prompt = P_GLOBAL;
    a->s_focus = false;
    g_step(a);
}

static void g_close(struct app *a)
{
    bool was = a->g_run;
    a->g_gen++;
    a->g_run = false;
    a->g_cur = -1;
    a->prompt = P_NONE;
    if (was && a->fsel >= 0 && a->fsel < a->nfo)
        select_folder(a, a->fsel);
    a->win.redraw = true;
}

static void g_choose(struct app *a, int k)
{
    if (k < 0 || k >= a->ngr)
        return;
    struct gres g = a->gr[k];
    a->g_gen++;
    a->g_run = false;
    a->g_cur = -1;
    a->prompt = P_NONE;
    if (g.fo == a->fsel && !a->found) {                         /* in the folder that is shown: only the letter */
        int i = find_uid(a, g.uid);
        if (i >= 0) {
            open_message(a, i);
            a->win.redraw = true;
            return;
        }
    }
    a->s_open = a->s_focus = a->found = false;
    a->pend_uid = g.uid;
    select_folder(a, g.fo);
    a->win.redraw = true;
}

static void paint_global(struct app *a)
{
    struct wlwin *w = &a->win;
    struct ggeo g;
    g_geo(a, &g);
    wlcard_frame(w, &g.c, g.c.w, g.c.h, tr("Search in all folders"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    char line[300];
    if (a->g_run && a->g_cur >= 0 && a->g_cur < a->nfo)
        snprintf(line, sizeof(line), tr("Looking in %.200s ..."), a->fo[a->g_cur].name);
    else if (a->ngr)
        snprintf(line, sizeof(line), tr("%d found%s"), a->g_found, a->g_found > a->ngr ? tr(", the newest of each folder are listed") : "");
    else
        snprintf(line, sizeof(line), tr("Nothing found"));
    wlwin_text(w, g.c.x + WLCARD_PAD, g.c.y + 40, a->g_q, 1, lm_theme.text_bright, g.c.w - 2 * WLCARD_PAD);
    wlwin_text(w, g.c.x + WLCARD_PAD, g.c.y + 40 + LM_FONT_H + 6, line, 1, lm_theme.text_dim, g.c.w - 2 * WLCARD_PAD);
    struct wlsbar sb;
    g_bar(a, &g, &sb);
    int rw = g.list.w - (wlsbar_on(&sb) ? wlsbar_w() + 4 : 0);
    for (int k = 0; k < g.vis && a->g_top + k < a->ngr; k++) {
        int y = g.list.y + k * GS_ROW, i = a->g_top + k;
        const struct gres *r = &a->gr[i];
        if (i == a->g_hover)
            wlwin_round_fill(w, g.list.x, y + 1, rw, GS_ROW - 2, 8, lm_theme.button_hover);
        if (a->cf.tag > 0)                                      /* (the folders of one account: the mark of it) */
            wlwin_round_fill(w, g.list.x + 3, y + 6, 3, GS_ROW - 12, 1, TAG_COL[a->cf.tag - 1]);
        char date[40];
        format_date(r->date, date, sizeof(date));
        int dw = lm_font_text_width(date);
        wlwin_text(w, g.list.x + rw - dw - 8, y + 4, date, 1, lm_theme.text_dim, 0);
        const char *fn = r->fo < a->nfo ? folder_leaf(&a->fo[r->fo]) : "";
        char who[260];
        snprintf(who, sizeof(who), "%.100s  -  %.120s", r->from[0] ? r->from : tr("(no sender)"), fn);
        if (r->flags & IMAP_SEEN)
            wlwin_text(w, g.list.x + 10, y + 4, who, 1, lm_theme.text, rw - dw - 30);
        else
            wlwin_text_bold(w, g.list.x + 10, y + 4, who, 1, lm_theme.text_bright, rw - dw - 30);
        wlwin_text(w, g.list.x + 10, y + 6 + LM_FONT_H, r->subject[0] ? r->subject : tr("(no subject)"), 1, lm_theme.text_dim, rw - 20);
    }
    wlsbar_paint(w, &sb, a->g_held);
    const char *bl[1] = { N_("Close") };
    uint32_t cols[1] = { lm_theme.btn_grey };
    wlcard_buttons(w, &g.c, bl, 1, cols, a->g_bhover, a->g_bdown, lm_theme.on_colour);
}

static void g_close_btn(struct app *a, int k)
{
    (void)k;
    g_close(a);
}

static void g_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct ggeo g;
    g_geo(a, &g);
    struct wlsbar sb;
    g_bar(a, &g, &sb);
    a->win.redraw = true;
    int rw = g.list.w - (wlsbar_on(&sb) ? wlsbar_w() + 4 : 0);
    int row = in_box((struct box){ g.list.x, g.list.y, rw, g.vis * GS_ROW }, a->px, a->py) ? a->g_top + (int)(a->py - g.list.y) / GS_ROW : -1;
    if (row >= a->ngr)
        row = -1;
    if (op == LM_WL_POINTER_EVT_AXIS) {
        double v = lm_fixed_to_double(args[2].f);
        a->g_top = LM_CLAMP(a->g_top + (v > 0 ? 2 : v < 0 ? -2 : 0), 0, LM_MAX(a->ngr - g.vis, 0));
        return;
    }
    if (op == LM_WL_POINTER_EVT_MOTION) {
        a->g_hover = row;
        if (a->g_held)
            a->g_top = wlsbar_drag(&sb, a->py, a->g_grab);
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272) {
        if (args[3].u != 1) {
            a->g_held = false;
        } else {
            int top = a->g_top, hit = wlsbar_press(&sb, a->px, a->py, &top, &a->g_grab);
            if (hit) {
                a->g_held = hit == 1;
                a->g_top = top;
                return;
            }
            if (row >= 0) {
                g_choose(a, row);
                return;
            }
        }
    }
    simple_card_pointer(a, op, args, GS_W, GS_H, 1, &a->g_bhover, &a->g_bdown, g_close_btn);
}

static void open_link(struct app *a, const char *url);
static void oauth_tick(struct app *a);

/* ---- a Microsoft account: OAuth2 ---- */

#define OA_W 520
#define OA_H 300

static void oauth_path(const struct app *a, char *out, size_t n)
{
    snprintf(out, n, "%s", a->conf_path);
    char *sl = strrchr(out, '/');
    snprintf(sl ? sl + 1 : out, n - (size_t)(sl ? sl + 1 - out : 0), a->cf.id[0] ? "mail-oauth.%s" : "mail-oauth", a->cf.id);
}

/* The refresh token kept for this account (only when the person let the login be remembered): the file is yours and 0600, or it is not used. */
static bool oauth_rt_load(const struct app *a, char *out, size_t n)
{
    char path[PATH_MAX];
    oauth_path(a, path, sizeof(path));
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return false;
    struct stat st;
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == getuid() && !(st.st_mode & 077);
    ssize_t r = ok ? read(fd, out, n - 1) : -1;
    close(fd);
    if (r <= 0)
        return false;
    out[r] = 0;
    out[strcspn(out, "\r\n")] = 0;
    return out[0] != 0;
}

static void oauth_rt_save(const struct app *a, const char *rt)
{
    char path[PATH_MAX], tmp[PATH_MAX];
    oauth_path(a, path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%.*s.new", PATH_MAX - 8, path);
    unlink(tmp);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        return;
    size_t l = strlen(rt);
    bool ok = write(fd, rt, l) == (ssize_t)l && write(fd, "\n", 1) == 1;
    ok = close(fd) == 0 && ok && rename(tmp, path) == 0;
    if (!ok)
        unlink(tmp);
}

static void oauth_rt_forget(const struct app *a)
{
    char path[PATH_MAX];
    oauth_path(a, path, sizeof(path));
    unlink(path);
}

/* The access token is got: by the refresh token that was kept, else by the person (the card with a code). */
static bool oauth_refresh_go(struct app *a, const char *rt)
{
    return a->cf.oauth_google ? oauth_google_refresh(&a->oa, a->cf.oauth_client, a->cf.oauth_secret, rt) : oauth_refresh_start(&a->oa, a->cf.oauth_client, a->cf.oauth_tenant, rt);
}

static void oauth_begin(struct app *a)
{
    char rt[OAUTH_TOK];
    a->oa_err[0] = 0;
    if (oauth_rt_load(a, rt, sizeof(rt))) {
        a->oa_remember = true;
        if (oauth_refresh_go(a, rt)) {
            a->phase = PH_PASSCMD;
            a->win.redraw = true;
            explicit_bzero(rt, sizeof(rt));
            return;
        }
        explicit_bzero(rt, sizeof(rt));
    }
    a->phase = PH_NEW;
    a->oa_url_hover = false;
    a->oa_bhover = a->oa_bdown = -1;
    if (a->cf.oauth_google ? oauth_google_start(&a->oa, a->cf.oauth_client, a->cf.oauth_secret) : oauth_device_start(&a->oa, a->cf.oauth_client, a->cf.oauth_tenant))
        a->oa_err[0] = 0;
    else
        snprintf(a->oa_err, sizeof(a->oa_err), "%s", a->oa.err);
    a->prompt = P_OAUTH;
    a->win.redraw = true;
}

static void oauth_gone(struct app *a, const char *why)
{
    oauth_wipe(&a->oa);
    if (a->prompt == P_OAUTH)
        a->prompt = P_NONE;
    snprintf(a->fail, sizeof(a->fail), "%s", why);
    a->phase = PH_FAILED;
    a->loading = a->loading_body = false;
    offline_enter(a);
    a->win.redraw = true;
}

/* How long an access token is used before a new one is asked for (Microsoft's last about an hour); $MELLAGUI_MAIL_OAUTH_AGE is for tests. */
static int oauth_age(void)
{
    const char *e = getenv("MELLAGUI_MAIL_OAUTH_AGE");
    int n = e ? atoi(e) : 0;
    return n > 0 ? n : 3000;
}

static void oauth_tick(struct app *a)
{
    if (a->cf.oauth && a->oa.state == OAUTH_IDLE && a->phase == PH_ONLINE && a->oa_rt[0] && a->oa_when && time(NULL) - a->oa_when >= oauth_age() && a->prompt != P_OAUTH) {
        if (oauth_refresh_go(a, a->oa_rt))
            a->oa_silent = true;
        else
            a->oa_when = time(NULL) + 300 - oauth_age();
    }
    if (a->oa.state == OAUTH_IDLE || !a->cf.oauth)
        return;
    int st = oauth_poll(&a->oa);
    if (st == OAUTH_CODE || st == OAUTH_RUNNING) {
        a->win.redraw = true;
        return;
    }
    if (st == OAUTH_TOKEN) {
        snprintf(a->f_pass, sizeof(a->f_pass), OAUTH_PFX "%s", a->oa.access);
        if (a->oa.refresh[0])
            snprintf(a->oa_rt, sizeof(a->oa_rt), "%s", a->oa.refresh);
        a->oa_when = time(NULL);
        if (a->oa_remember && a->oa.refresh[0])
            oauth_rt_save(a, a->oa.refresh);
        oauth_wipe(&a->oa);
        if (a->oa_silent) {                                     /* a renewal: the connection goes on, the new token is for the next one (a send, a reconnect) */
            a->oa_silent = false;
            snprintf(a->accts_pass[a->acur], sizeof(a->accts_pass[a->acur]), "%s", a->f_pass);
            return;
        }
        if (a->prompt == P_OAUTH)
            a->prompt = P_NONE;
        start_connect(a);
        return;
    }
    if (st == OAUTH_FAILED && a->oa_silent) {                   /* the renewal did not work: the old token is used until it fails, and tried again in a while */
        a->oa_silent = false;
        a->oa_when = time(NULL) + 300 - oauth_age();
        oauth_wipe(&a->oa);
        return;
    }
    if (st == OAUTH_FAILED) {
        if (a->oa.refresh_refused) {                            /* the kept login is no good any more: asked again, from the start */
            oauth_rt_forget(a);
            a->oa.refresh_refused = false;
            oauth_begin(a);
            return;
        }
        snprintf(a->oa_err, sizeof(a->oa_err), "%s", a->oa.err);
        if (a->prompt == P_OAUTH) {
            a->oa.state = OAUTH_IDLE;                           /* the card says why and waits for Cancel */
            a->win.redraw = true;
        } else {
            oauth_gone(a, a->oa_err);
        }
    }
}

static void oauth_cancel_all(struct app *a)
{
    bool was = a->oa.state != OAUTH_IDLE || a->prompt == P_OAUTH;
    oauth_wipe(&a->oa);
    if (was && a->prompt == P_OAUTH) {
        a->prompt = P_NONE;
        oauth_gone(a, a->oa_err[0] ? a->oa_err : tr("Not signed in"));
    }
}

static void paint_oauth(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    card_rect(a, &c, OA_W, OA_H);
    wlcard_frame(w, &c, c.w, c.h, a->cf.oauth_google ? tr("Sign in with Google") : tr("Sign in with Microsoft"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    int x = c.x + WLCARD_PAD, tw = c.w - 2 * WLCARD_PAD, y = c.y + 44;
    if (a->oa.state == OAUTH_CODE && a->oa.google) {
        wlwin_text(w, x, y, tr("Press Open page: your browser asks Google for your sign-in."), 1, lm_theme.text, tw);
        wlwin_text(w, x, y + LM_FONT_H + 6, tr("When you have said yes, this window goes on by itself."), 1, lm_theme.text, tw);
        wlwin_text(w, x, y + 3 * (LM_FONT_H + 6), tr("The browser comes back to this computer only (127.0.0.1)."), 1, lm_theme.text_dim, tw);
    } else if (a->oa.state == OAUTH_CODE && a->oa.user_code[0]) {
        wlwin_text(w, x, y, tr("1. Open this page (on any device):"), 1, lm_theme.text, tw);
        wlwin_text_bold(w, x, y + LM_FONT_H + 6, a->oa.url, 1, a->oa_url_hover ? lm_theme.text_bright : lm_theme.accent, tw);
        wlwin_text(w, x, y + 2 * (LM_FONT_H + 6) + 8, tr("2. Type this code:"), 1, lm_theme.text, tw);
        wlwin_text_sized(w, x, y + 3 * (LM_FONT_H + 6) + 10, a->oa.user_code, 2.0, true, lm_theme.text_bright, tw);
        wlwin_text(w, x, y + 3 * (LM_FONT_H + 6) + 52, tr("3. Say yes. This window goes on by itself."), 1, lm_theme.text, tw);
    } else if (a->oa_err[0]) {
        wlwin_text(w, x, y, a->oa_err, 1, lm_theme.warn, tw);
        wlwin_text(w, x, y + LM_FONT_H + 10, a->cf.oauth_google ? tr("The ID and secret are the ones of an app you made at Google (see Help).") : tr("The Application (client) ID is the one of an app you registered at Microsoft (see Help)."), 1, lm_theme.text_dim, tw);
    } else {
        wlwin_text(w, x, y, a->cf.oauth_google ? tr("Asking Google...") : tr("Asking Microsoft..."), 1, lm_theme.text_dim, tw);
    }
    if (a->oa.state == OAUTH_CODE || a->oa.state == OAUTH_RUNNING)
        wlwin_text(w, x, c.y + c.h - 84, a->cf.oauth_google ? tr("Only the app's ID, its secret and the codes go to Google - not your password.") : tr("Only the app's ID and the codes go to Microsoft - not your password (you type that on their page)."), 1, lm_theme.text_dim, tw);
    const char *bl[2] = { N_("Open page"), N_("Cancel") };
    uint32_t cols[2] = { lm_theme.btn_blue, lm_theme.btn_grey };
    wlcard_buttons(w, &c, bl, 2, cols, a->oa_bhover, a->oa_bdown, lm_theme.on_colour);
}

static void oauth_open_page(struct app *a)
{
    if (a->oa.state == OAUTH_CODE && a->oa.url[0])
        open_link(a, a->oa.url);
}

static void oauth_btn(struct app *a, int k)
{
    if (k == 0)
        oauth_open_page(a);
    else
        oauth_cancel_all(a);
    a->win.redraw = true;
}

static void oauth_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    a->win.redraw = true;
    simple_card_pointer(a, op, args, OA_W, OA_H, 2, &a->oa_bhover, &a->oa_bdown, oauth_btn);
}

/* ---- rules: what happens to the letters that come ---- */

#define RL_W 580
#define RL_H 500
#define RL_ROW 26
#define RL_VIS 4

static const char *const RL_FIELD[3] = { "From", "To", "Subject" };

/* the same as they stand on the screen (the calculator's "From" / "To" mean something else) */
static const char *rl_field(int k)
{
    return k == 0 ? trc("mail", "From") : k == 1 ? trc("mail", "To") : trc("mail", "Subject");
}
static const char *const RL_ACT[5] = { N_("Move to"), N_("Mark read"), N_("Star"), N_("Delete"), N_("Junk") };

static bool rules_path(char *out, size_t n, bool state)
{
    const char *x = getenv(state ? "XDG_DATA_HOME" : "XDG_CONFIG_HOME"), *h = getenv("HOME");
    if (x && x[0] == '/')
        snprintf(out, n, "%s/mellagui/%s", x, state ? "mail-rules-seen" : "mail-rules");
    else if (h && h[0])
        snprintf(out, n, "%s/%s/mellagui/%s", h, state ? ".local/share" : ".config", state ? "mail-rules-seen" : "mail-rules");
    else
        return false;
    return true;
}

static void rules_load(struct app *a)
{
    a->nrules = 0;
    char path[PATH_MAX];
    FILE *f = rules_path(path, sizeof(path), false) ? fopen(path, "re") : NULL;
    char l[600];
    while (f && fgets(l, sizeof(l), f) && a->nrules < MAX_RULES) {
        l[strcspn(l, "\r\n")] = 0;
        char *p[8];
        int n = 0;
        for (char *c = l; n < 8; ) {
            p[n++] = c;
            char *t = strchr(c, '\t');
            if (!t)
                break;
            *t = 0;
            c = t + 1;
        }
        if (n < 4)
            continue;
        struct rule *r = &a->rules[a->nrules];
        memset(r, 0, sizeof(*r));
        snprintf(r->acct, sizeof(r->acct), "%s", p[0]);
        r->field = LM_CLAMP(atoi(p[1]), 0, 2);
        snprintf(r->text, sizeof(r->text), "%s", p[2]);
        r->act = LM_CLAMP(atoi(p[3]), 0, 4);
        snprintf(r->folder, sizeof(r->folder), "%s", n > 4 ? p[4] : "");
        r->field2 = n > 6 && p[6][0] ? LM_CLAMP(atoi(p[5]), 0, 2) : -1;
        snprintf(r->text2, sizeof(r->text2), "%s", n > 6 ? p[6] : "");
        snprintf(r->where, sizeof(r->where), "%s", n > 7 ? p[7] : "");
        if (r->text[0])
            a->nrules++;
    }
    if (f)
        fclose(f);
}

static void rules_save(const struct app *a)
{
    char path[PATH_MAX], tmp[PATH_MAX + 8];
    if (!rules_path(path, sizeof(path), false))
        return;
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", path);
    char *sl = strrchr(dir, '/');
    if (sl) {
        *sl = 0;
        mkdir(dir, 0700);
    }
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    FILE *f = fd < 0 ? NULL : fdopen(fd, "w");
    if (!f)
        return;
    for (int i = 0; i < a->nrules; i++)
        fprintf(f, "%s\t%d\t%s\t%d\t%s\t%d\t%s\t%s\n", a->rules[i].acct, a->rules[i].field, a->rules[i].text, a->rules[i].act, a->rules[i].folder, LM_MAX(a->rules[i].field2, 0),
                a->rules[i].field2 >= 0 ? a->rules[i].text2 : "", a->rules[i].where);
    if (fclose(f) != 0 || rename(tmp, path) != 0)
        unlink(tmp);
}

/* The newest letter of this account that the rules have been through (0 = none yet). */
static uint32_t rules_seen(const struct app *a)
{
    char path[PATH_MAX], l[300];
    FILE *f = rules_path(path, sizeof(path), true) ? fopen(path, "re") : NULL;
    uint32_t hw = 0;
    while (f && fgets(l, sizeof(l), f)) {
        char *t = strchr(l, '\t');
        if (t && (size_t)(t - l) == strlen(a->accts[a->acur].acct) && !strncmp(l, a->accts[a->acur].acct, (size_t)(t - l)))
            hw = (uint32_t)strtoul(t + 1, NULL, 10);
    }
    if (f)
        fclose(f);
    return hw;
}

static void rules_seen_set(const struct app *a, uint32_t hw)
{
    char path[PATH_MAX], tmp[PATH_MAX + 8], l[300];
    if (!rules_path(path, sizeof(path), true))
        return;
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", path);
    char *sl = strrchr(dir, '/');
    if (sl) {
        *sl = 0;
        mkdir(dir, 0700);
    }
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    FILE *o = fd < 0 ? NULL : fdopen(fd, "w"), *in = o ? fopen(path, "re") : NULL;
    if (!o)
        return;
    size_t al = strlen(a->accts[a->acur].acct);
    while (in && fgets(l, sizeof(l), in)) {
        char *t = strchr(l, '\t');
        if (!(t && (size_t)(t - l) == al && !strncmp(l, a->accts[a->acur].acct, al)))
            fputs(l, o);
    }
    if (in)
        fclose(in);
    fprintf(o, "%s\t%u\n", a->accts[a->acur].acct, hw);
    if (fclose(o) != 0 || rename(tmp, path) != 0)
        unlink(tmp);
}

static bool rule_cond(int field, const char *text, const struct imap_msg *m)
{
    const char *h1 = field == 0 ? m->from : field == 1 ? m->to : m->subject, *h2 = field == 0 ? m->from_addr : "";
    return (h1 && strcasestr(h1, text)) || (h2 && h2[0] && strcasestr(h2, text));
}

/* Both conditions must hold (the second one is optional). */
static bool rule_matches(const struct rule *r, const struct imap_msg *m)
{
    return rule_cond(r->field, r->text, m) && (r->field2 < 0 || !r->text2[0] || rule_cond(r->field2, r->text2, m));
}

/* Does the rule belong to the folder that shows: "" is the INBOX. */
static bool rule_here(const struct app *a, const struct rule *r)
{
    if (a->fsel < 0 || a->fsel >= a->nfo)
        return false;
    if (!r->where[0])
        return (a->fo[a->fsel].attr & IMAP_F_INBOX) != 0;
    return !strcmp(a->fo[a->fsel].path, r->where);
}

static int junk_folder(const struct app *a)
{
    for (int i = 0; i < a->nfo; i++)
        if (a->fo[i].attr & IMAP_F_JUNK)
            return i;
    return -1;
}

/* The rules of this account go through the letters of the INBOX that shows: the new ones (all = every one). A letter is dealt with by the first rule that fits. */
static bool in_junk(const struct app *a)
{
    return a->fsel >= 0 && a->fsel < a->nfo && (a->fo[a->fsel].attr & IMAP_F_JUNK);
}

static int inbox_index(const struct app *a)
{
    for (int i = 0; i < a->nfo; i++)
        if (a->fo[i].attr & IMAP_F_INBOX)
            return i;
    return -1;
}

static void rules_run(struct app *a, bool all)
{
    if (a->phase != PH_ONLINE || a->feed >= 0 || a->found || a->stale || a->fsel < 0 || a->fsel >= a->nfo || a->in_rules)
        return;
    bool inbox = (a->fo[a->fsel].attr & IMAP_F_INBOX) != 0;
    if (!inbox && !all)
        return;                                                 /* (the other folders are gone through only when asked: "Run here") */
    const char *acct = a->accts[a->acur].acct;
    int mine = 0;
    for (int i = 0; i < a->nrules; i++)
        mine += !strcmp(a->rules[i].acct, acct) && rule_here(a, &a->rules[i]);
    uint32_t hw = rules_seen(a), top = 0;
    for (int i = 0; i < a->nms; i++)
        top = LM_MAX(top, a->ms[i].uid);
    if (!mine || (inbox && !hw && !all)) {                      /* (the letters that were there before the first rule are left alone) */
        if (inbox && !hw && a->nms && !a->loading)
            rules_seen_set(a, top);
        return;
    }
    struct { uint32_t uid; int rule; } todo[200];
    int n = 0;
    for (int i = 0; i < a->nms && n < 200; i++) {
        if (!all && a->ms[i].uid <= hw)
            continue;
        for (int k = 0; k < a->nrules; k++)
            if (!strcmp(a->rules[k].acct, acct) && rule_here(a, &a->rules[k]) && rule_matches(&a->rules[k], &a->ms[i])) {
                todo[n].uid = a->ms[i].uid;
                todo[n++].rule = k;
                break;
            }
    }
    a->in_rules = true;
    for (int t = 0; t < n; t++) {
        const struct rule *r = &a->rules[todo[t].rule];
        int i = find_uid(a, todo[t].uid), to = -1;
        if (i < 0)
            continue;
        if (r->act == 1)
            set_flag(a, i, IMAP_SEEN, true);
        else if (r->act == 2)
            set_flag(a, i, IMAP_FLAGGED, true);
        else {
            if (r->act == 0)
                to = folder_by_path(a, r->folder);
            else if (r->act == 3)
                to = trash_folder(a);
            else
                to = junk_folder(a) >= 0 ? junk_folder(a) : trash_folder(a);
            if (to >= 0 && to != a->fsel)
                move_message(a, todo[t].uid, to);
        }
    }
    a->in_rules = false;
    if (inbox && top > hw)
        rules_seen_set(a, top);
    if (n)
        say(a, trn("Rules: %d letter dealt with", "Rules: %d letters dealt with", n), n);
}

struct rgeo {
    struct wlcard c;
    struct box list, fbtn, text, f2btn, text2, wbtn, abtn, obtn;
    int vis;
};

static void rules_geo(const struct app *a, struct rgeo *g)
{
    card_rect(a, &g->c, RL_W, RL_H);
    int x = g->c.x + WLCARD_PAD, w = g->c.w - 2 * WLCARD_PAD;
    g->list = (struct box){ x, g->c.y + 48, w, RL_VIS * RL_ROW };
    g->vis = RL_VIS;
    int y = g->list.y + g->list.h + 40;
    g->fbtn = (struct box){ x + 40, y, 92, 30 };
    g->text = (struct box){ x + 40 + 92 + 8 + 40, y, w - 40 - 92 - 8 - 40, 30 };
    g->f2btn = (struct box){ x + 40, y + 38, 92, 30 };
    g->text2 = (struct box){ x + 40 + 92 + 8 + 40, y + 38, w - 40 - 92 - 8 - 40, 30 };
    g->wbtn = (struct box){ x + 40, y + 76, w - 40, 30 };
    g->abtn = (struct box){ x + 40, y + 114, 120, 30 };
    g->obtn = (struct box){ x + 40 + 120 + 8, y + 114, w - 40 - 120 - 8, 30 };
}

/* The folders a rule may move to: all that can be selected. */
static int rule_target(const struct app *a, int k)
{
    int n = 0;
    for (int i = 0; i < a->nfo; i++)
        if (!(a->fo[i].attr & (IMAP_F_NOSELECT | IMAP_F_INBOX)) && n++ == k)
            return i;
    return -1;
}

static int rule_targets(const struct app *a)
{
    int n = 0;
    for (int i = 0; i < a->nfo; i++)
        n += !(a->fo[i].attr & (IMAP_F_NOSELECT | IMAP_F_INBOX));
    return n;
}

/* The folder a rule works on: 0 = the INBOX, k = the k-th other folder that can be selected. */
static int rule_where(const struct app *a, int k)
{
    if (k <= 0) {
        for (int i = 0; i < a->nfo; i++)
            if (a->fo[i].attr & IMAP_F_INBOX)
                return i;
        return -1;
    }
    return rule_target(a, k - 1);
}

static void rules_open(struct app *a)
{
    rules_load(a);
    a->rl_text[0] = a->rl_text2[0] = a->rl_err[0] = 0;
    a->rl_field2 = a->rl_where = a->rl_focus = 0;
    a->rl_field = 0;
    a->rl_act = 0;
    a->rl_fo = 0;
    a->rl_top = 0;
    a->rl_hover = a->rl_bhover = a->rl_bdown = -1;
    a->rl_held = false;
    a->prompt = P_RULES;
    a->win.redraw = true;
}

static bool rules_add(struct app *a, int field, const char *text, int act, const char *folder, int field2, const char *text2, const char *where)
{
    if (a->nrules >= MAX_RULES || !text[0])
        return false;
    struct rule *r = &a->rules[a->nrules++];
    memset(r, 0, sizeof(*r));
    {
        const char *an = a->accts[a->acur].acct;
        size_t al = strnlen(an, sizeof(r->acct) - 1);
        memmove(r->acct, an, al);
        r->acct[al] = 0;
    }
    r->field = field;
    size_t tn = strnlen(text, sizeof(r->text) - 1);
    memmove(r->text, text, tn);
    r->text[tn] = 0;
    for (char *c = r->text; *c; c++)
        if (*c == '\t' || *c == '\n' || *c == '\r')
            *c = ' ';
    r->act = act;
    size_t fl = strnlen(folder, sizeof(r->folder) - 1);
    memmove(r->folder, folder, fl);
    r->folder[fl] = 0;
    r->field2 = text2[0] ? field2 : -1;
    size_t t2 = strnlen(text2, sizeof(r->text2) - 1);
    memmove(r->text2, text2, t2);
    r->text2[t2] = 0;
    for (char *c = r->text2; *c; c++)
        if (*c == '\t' || *c == '\n' || *c == '\r')
            *c = ' ';
    size_t wl = strnlen(where, sizeof(r->where) - 1);
    memmove(r->where, where, wl);
    r->where[wl] = 0;
    rules_save(a);
    return true;
}

static void rules_act(struct app *a, int k)
{
    a->win.redraw = true;
    if (k == 2) {
        a->prompt = P_NONE;
        return;
    }
    if (k == 1) {                                               /* run them on the whole folder that shows */
        a->prompt = P_NONE;
        rules_run(a, true);
        return;
    }
    if (!a->rl_text[0]) {
        snprintf(a->rl_err, sizeof(a->rl_err), tr("Type what to look for"));
        return;
    }
    int to = a->rl_act == 0 ? rule_target(a, a->rl_fo) : -1;
    if (a->rl_act == 0 && to < 0) {
        snprintf(a->rl_err, sizeof(a->rl_err), tr("There is no folder to move to"));
        return;
    }
    int wf = rule_where(a, a->rl_where);
    bool inbox = wf >= 0 && (a->fo[wf].attr & IMAP_F_INBOX);
    if (!rules_add(a, a->rl_field, a->rl_text, a->rl_act, to >= 0 ? a->fo[to].path : "", a->rl_field2 > 0 ? a->rl_field2 - 1 : -1, a->rl_field2 > 0 ? a->rl_text2 : "", wf >= 0 && !inbox ? a->fo[wf].path : "")) {
        snprintf(a->rl_err, sizeof(a->rl_err), tr("No more rules fit"));
        return;
    }
    a->rl_text[0] = a->rl_text2[0] = a->rl_err[0] = 0;
    a->rl_focus = 0;
}

static int rules_mine(const struct app *a, int k)                /* the k-th rule of this account (index into rules), -1 */
{
    for (int i = 0, n = 0; i < a->nrules; i++)
        if (!strcmp(a->rules[i].acct, a->accts[a->acur].acct) && n++ == k)
            return i;
    return -1;
}

static int rules_count(const struct app *a)
{
    int n = 0;
    for (int i = 0; i < a->nrules; i++)
        n += !strcmp(a->rules[i].acct, a->accts[a->acur].acct);
    return n;
}

static void paint_rules(struct app *a)
{
    struct wlwin *w = &a->win;
    struct rgeo g;
    rules_geo(a, &g);
    wlcard_frame(w, &g.c, g.c.w, g.c.h, tr("Rules"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    int mine = rules_count(a);
    wlwin_text(w, g.c.x + WLCARD_PAD, g.c.y + 30, tr("A new letter in the INBOX is dealt with by the first rule that fits; a rule of another folder works when you press Run here."), 1, lm_theme.text_dim, g.c.w - 2 * WLCARD_PAD);
    struct wlsbar sb = { g.list.x + g.list.w - wlsbar_w(), g.list.y, wlsbar_w(), g.list.h, mine, g.vis, a->rl_top };
    int rw = g.list.w - (wlsbar_on(&sb) ? wlsbar_w() + 4 : 0);
    if (!mine)
        wlwin_text(w, g.list.x + 8, g.list.y + 6, tr("No rules yet."), 1, lm_theme.text_dim, rw - 16);
    for (int k = 0; k < g.vis && a->rl_top + k < mine; k++) {
        int y = g.list.y + k * RL_ROW, i = rules_mine(a, a->rl_top + k);
        const struct rule *r = &a->rules[i];
        if (a->rl_hover == k)
            wlwin_round_fill(w, g.list.x, y + 1, rw, RL_ROW - 2, 8, lm_theme.button_hover);
        char t[520], two[160] = "", in[140] = "";
        int to = r->act == 0 ? folder_by_path(a, r->folder) : -1;
        if (r->field2 >= 0 && r->text2[0])
            snprintf(two, sizeof(two), tr(" and %s has \"%.40s\""), rl_field(r->field2), r->text2);
        if (r->where[0]) {
            int wi = folder_by_path(a, r->where);
            snprintf(in, sizeof(in), tr("In %.100s: "), wi >= 0 ? a->fo[wi].name : r->where);
        }
        snprintf(t, sizeof(t), tr("%s%s has \"%.50s\"%s  ->  %s%s%.100s"), in, rl_field(r->field), r->text, two, tr(RL_ACT[r->act]), to >= 0 ? " " : "", to >= 0 ? a->fo[to].name : "");
        wlwin_text(w, g.list.x + 8, y + (RL_ROW - LM_FONT_H) / 2, t, 1, lm_theme.text_bright, rw - 40);
        wlwin_round_fill(w, g.list.x + rw - 22, y + 3, 20, 20, 10, a->rl_hover == k ? lm_theme.btn_red : lm_theme.button);
        wlwin_text(w, g.list.x + rw - 12 - lm_font_text_width("x") / 2, y + (RL_ROW - LM_FONT_H) / 2, "x", 1, lm_theme.text_bright, 0);
    }
    wlsbar_paint(w, &sb, a->rl_held);
    wlwin_text(w, g.c.x + WLCARD_PAD, g.fbtn.y - 22, tr("New rule"), 1, lm_theme.text_dim, 200);
    wlwin_text(w, g.c.x + WLCARD_PAD, g.fbtn.y + (g.fbtn.h - LM_FONT_H) / 2, tr("If"), 1, lm_theme.text_dim, 24);
    paint_drop(w, g.fbtn, rl_field(a->rl_field), lm_theme.btn_slate, false);
    wlwin_text(w, g.fbtn.x + g.fbtn.w + 8, g.fbtn.y + (g.fbtn.h - LM_FONT_H) / 2, tr("has"), 1, lm_theme.text_dim, 40);
    paint_field(w, g.text, a->rl_text, a->rl_focus == 0, false);
    wlwin_text(w, g.c.x + WLCARD_PAD, g.f2btn.y + (g.f2btn.h - LM_FONT_H) / 2, tr("And"), 1, lm_theme.text_dim, 36);
    paint_drop(w, g.f2btn, a->rl_field2 > 0 ? rl_field(a->rl_field2 - 1) : N_("(nothing)"), a->rl_field2 > 0 ? lm_theme.btn_slate : lm_theme.btn_grey, false);
    if (a->rl_field2 > 0) {
        wlwin_text(w, g.f2btn.x + g.f2btn.w + 8, g.f2btn.y + (g.f2btn.h - LM_FONT_H) / 2, tr("has"), 1, lm_theme.text_dim, 40);
        paint_field(w, g.text2, a->rl_text2, a->rl_focus == 1, false);
    }
    wlwin_text(w, g.c.x + WLCARD_PAD, g.wbtn.y + (g.wbtn.h - LM_FONT_H) / 2, tr("In"), 1, lm_theme.text_dim, 36);
    {
        int wf = rule_where(a, a->rl_where);
        paint_drop(w, g.wbtn, wf >= 0 ? a->fo[wf].name : "INBOX", a->rl_where ? lm_theme.btn_blue : lm_theme.btn_slate, false);
    }
    wlwin_text(w, g.c.x + WLCARD_PAD, g.abtn.y + (g.abtn.h - LM_FONT_H) / 2, tr("Then"), 1, lm_theme.text_dim, 40);
    paint_drop(w, g.abtn, RL_ACT[a->rl_act], lm_theme.btn_slate, false);
    if (a->rl_act == 0) {
        int to = rule_target(a, a->rl_fo);
        paint_drop(w, g.obtn, to >= 0 ? a->fo[to].name : "-", lm_theme.btn_slate, false);
    }
    if (a->rl_err[0])
        wlwin_text(w, g.c.x + WLCARD_PAD, g.abtn.y + 38, a->rl_err, 1, lm_theme.warn, g.c.w - 2 * WLCARD_PAD);
    const char *bl[3] = { N_("Add rule"), N_("Run here"), N_("Close") };
    uint32_t cols[3] = { lm_theme.btn_green, lm_theme.btn_blue, lm_theme.btn_grey };
    wlcard_buttons(w, &g.c, bl, 3, cols, a->rl_bhover, a->rl_bdown, lm_theme.on_colour);
}

static void rules_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct rgeo g;
    rules_geo(a, &g);
    int mine = rules_count(a);
    struct wlsbar sb = { g.list.x + g.list.w - wlsbar_w(), g.list.y, wlsbar_w(), g.list.h, mine, g.vis, a->rl_top };
    a->win.redraw = true;
    int rw = g.list.w - (wlsbar_on(&sb) ? wlsbar_w() + 4 : 0);
    int row = in_box((struct box){ g.list.x, g.list.y, rw, g.vis * RL_ROW }, a->px, a->py) ? (int)(a->py - g.list.y) / RL_ROW : -1;
    if (row >= 0 && a->rl_top + row >= mine)
        row = -1;
    if (op == LM_WL_POINTER_EVT_AXIS) {
        double v = lm_fixed_to_double(args[2].f);
        a->rl_top = LM_CLAMP(a->rl_top + (v > 0 ? 1 : v < 0 ? -1 : 0), 0, LM_MAX(mine - g.vis, 0));
        return;
    }
    if (op == LM_WL_POINTER_EVT_MOTION) {
        a->rl_hover = row;
        if (a->rl_held)
            a->rl_top = wlsbar_drag(&sb, a->py, a->rl_grab);
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272) {
        if (args[3].u != 1) {
            a->rl_held = false;
        } else {
            int top = a->rl_top, hit = wlsbar_press(&sb, a->px, a->py, &top, &a->rl_grab);
            if (hit) {
                a->rl_held = hit == 1;
                a->rl_top = top;
                return;
            }
            if (row >= 0 && a->px >= g.list.x + rw - 28) {      /* the x: this rule goes */
                int i = rules_mine(a, a->rl_top + row);
                if (i >= 0) {
                    memmove(&a->rules[i], &a->rules[i + 1], sizeof(a->rules[0]) * (size_t)(a->nrules - i - 1));
                    a->nrules--;
                    rules_save(a);
                    a->rl_top = LM_CLAMP(a->rl_top, 0, LM_MAX(rules_count(a) - g.vis, 0));
                }
                return;
            }
            if (in_box(g.fbtn, a->px, a->py)) {
                a->rl_field = (a->rl_field + 1) % 3;
                return;
            }
            if (in_box(g.f2btn, a->px, a->py)) {                /* nothing, From, To, Subject */
                a->rl_field2 = (a->rl_field2 + 1) % 4;
                if (!a->rl_field2)
                    a->rl_focus = 0;
                return;
            }
            if (in_box(g.wbtn, a->px, a->py)) {
                a->rl_where = (a->rl_where + 1) % (rule_targets(a) + 1);
                return;
            }
            if (a->rl_field2 > 0 && in_box(g.text2, a->px, a->py)) {
                a->rl_focus = 1;
                wltext_click(a->rl_text2, (int)(a->px - g.text2.x - 8), false);
                return;
            }
            if (in_box(g.abtn, a->px, a->py)) {
                a->rl_act = (a->rl_act + 1) % 5;
                return;
            }
            if (a->rl_act == 0 && in_box(g.obtn, a->px, a->py)) {
                a->rl_fo = (a->rl_fo + 1) % LM_MAX(rule_targets(a), 1);
                return;
            }
            if (in_box(g.text, a->px, a->py)) {
                a->rl_focus = 0;
                wltext_click(a->rl_text, (int)(a->px - g.text.x - 8), false);
                return;
            }
        }
    }
    simple_card_pointer(a, op, args, RL_W, RL_H, 3, &a->rl_bhover, &a->rl_bdown, rules_act);
}

static void write_dump(struct app *a, const struct lay *L)
{
    if (!g_dump)
        return;
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%.*s.new", PATH_MAX - 8, g_dump);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    static const char *const PH[] = { "new", "passcmd", "connecting", "online", "failed" };
    static const char *const PN[] = { "none", "account", "help", "confirm", "compose", "add", "book", "feed", "settings", "move", "folder", "global", "rules", "oauth" };
    fprintf(f, "state pwfile=%d phase=%s prompt=%s folder=%d nfolders=%d nmsgs=%d sel=%d exists=%ld lo=%ld loading=%d body=%d note=%s\n", a->pass_file, PH[a->phase], PN[a->prompt], a->fsel, a->nfo,
            a->nms, a->msel, a->exists, a->lo_seq, a->loading, a->loading_body, a->cur_note[0] ? "yes" : "no");
    fprintf(f, "fail %s\n", a->fail);
    fprintf(f, "layout %d %d %d %d %d %d %d %d\n", L->fx, L->fw, L->lx, L->lw, L->rx, L->rw, L->y0, L->y1);
    for (int i = 0; i < a->nfo; i++) {
        int y = frow_y(a, L, i);
        if (y < 0)
            continue;
        fprintf(f, "folder %d %d %d %d %d unseen=%d msgs=%d attr=%u name=%s\n", i, L->fx, y, L->fw, FROW_H, a->fo[i].unseen, a->fo[i].messages, a->fo[i].attr, a->fo[i].name);
    }
    rows_build(a);
    if (a->ubtn.w)
        fprintf(f, "ubtn2 %d %d %d\n", a->ubtn.x + a->ubtn.w / 2, a->ubtn.y + a->ubtn.h / 2, a->unread_only);
    if (a->tbtn.w)
        fprintf(f, "tbtn %d %d %d\n", a->tbtn.x + a->tbtn.w / 2, a->tbtn.y + a->tbtn.h / 2, a->threads);
    for (int k = a->mtop; k < a->nrows; k++) {
        int i = a->rows[k].m, y = L->y0 + HEAD_H + (k - a->mtop) * ROW_H;
        if (y + ROW_H > L->y1)
            break;
        if (a->rows[k].count || a->rows[k].child)
            fprintf(f, "thr %d %d %d %d\n", i, a->rows[k].count, a->rows[k].child, a->rows[k].open);
        fprintf(f, "msg %d %d %d %d %d uid=%u flags=%u mk=%d from=%s subject=%s\n", i, L->lx, y, L->lw, ROW_H, a->ms[i].uid, a->ms[i].flags, a->nmark && mark_of(a, a->ms[i].uid) >= 0, a->ms[i].from, a->ms[i].subject);
    }
    if (a->editbox.w)
        fprintf(f, "edit %d %d %d %d\n", a->editbox.x, a->editbox.y, a->editbox.w, a->editbox.h);
    if (a->have_cur) {
        fprintf(f, "cur uid=%u parts=%d html=%d lines=%d\n", a->cur_uid, a->cur.npart, a->cur.html_only, a->nwl);
        for (int k = 0; k < a->natt; k++) {
            if (a->attpart[k] <= -2) {
                fprintf(f, "bsatt %d %d %d %d %d name=%s sect=%s\n", k, a->attbox[k].x, a->attbox[k].y, a->attbox[k].w, a->attbox[k].h, a->bs[-2 - a->attpart[k]].name, a->bs[-2 - a->attpart[k]].section);
                continue;
            }
            if (a->attpart[k] < 0) {
                fprintf(f, "attrest %d %d\n", a->attbox[k].x + a->attbox[k].w / 2, a->attbox[k].y + a->attbox[k].h / 2);
                continue;
            }
            const struct mm_part *p = &a->cur.part[a->attpart[k]];
            fprintf(f, "att %d %d %d %d %d name=%s type=%s len=%zu\n", k, a->attbox[k].x, a->attbox[k].y, a->attbox[k].w, a->attbox[k].h, p->name, p->type, p->len);
        }
        char *marked = sel_text(a);
        if (marked) {
            for (char *p = marked; *p; p++)
                if (*p == '\n')
                    *p = '|';
            fprintf(f, "seltext %s\n", marked);
            free(marked);
        }
        if (!page_shown(a) && a->tbox.w)
            fprintf(f, "tbox %d %d %d %d\n", a->tbox.x, a->tbox.y, a->tbox.w, a->tbox.h);
        fprintf(f, "html view=%d pics=%d busy=%d height=%d scroll=%d\n", page_shown(a), mh_has_remote(&a->mh), mh_busy(&a->mh), mh_height(&a->mh), a->btop);
        for (int k = 0; k < 5; k++)
            if (a->abtn[k].w)
                fprintf(f, "hact %d %d %d\n", k, a->abtn[k].x + a->abtn[k].w / 2, a->abtn[k].y + a->abtn[k].h / 2);
        if (a->hbtn.w)
            fprintf(f, "hbtn %d %d %d %d\n", a->hbtn.x, a->hbtn.y, a->hbtn.w, a->hbtn.h);
        if (a->cbtn.w)
            fprintf(f, "kbtn %d %d %d %d\n", a->cbtn.x, a->cbtn.y, a->cbtn.w, a->cbtn.h);
        if (a->ivbtn[0].w)
            for (int k = 0; k < 3; k++)
                fprintf(f, "ivbtn %d %d %d\n", k, a->ivbtn[k].x + a->ivbtn[k].w / 2, a->ivbtn[k].y + a->ivbtn[k].h / 2);
        if (a->tpbtn.w)
            fprintf(f, "tpbtn %d %d %d %d\n", a->tpbtn.x, a->tpbtn.y, a->tpbtn.w, a->tpbtn.h);
        if (a->pbtn.w)
            fprintf(f, "ibtn %d %d %d %d\n", a->pbtn.x, a->pbtn.y, a->pbtn.w, a->pbtn.h);
        if (page_shown(a)) {
            fprintf(f, "hbody %d %d %d %d\n", a->hbody.x, a->hbody.y, a->hbody.w, a->hbody.h);
            mh_dump(&a->mh, f);
        }
        if (a->link_hover[0])
            fprintf(f, "hover %s\n", a->link_hover);
        for (int i = 0; i < a->nwl && i < 60; i++)
            fprintf(f, "text %.*s\n", a->wl[i].len, a->cur.text + a->wl[i].off);
    }
    struct wlrail R;
    rails(a, &R);
    int ry[B_COUNT];
    wlrail_layout(&R, ry);
    if (a->find_open)
        fprintf(f, "lfind n=%d i=%d x=%d y=%d btop=%d\n", a->find_n, a->find_i, a->fbar.x + a->fbar.w - 14, a->fbar.y + a->fbar.h / 2, a->btop);
    if (a->prompt == P_OAUTH) {
        struct wlcard c;
        card_rect(a, &c, OA_W, OA_H);
        fprintf(f, "oauth state=%d code=%s url=%s err=%s\n", a->oa.state, a->oa.user_code[0] ? a->oa.user_code : "-", a->oa.url[0] ? a->oa.url : "-", a->oa_err[0] ? "1" : "0");
        for (int k = 0; k < 2; k++) {
            int bx, by, bw, bh;
            wlcard_button_rect(&c, k, 2, &bx, &by, &bw, &bh);
            fprintf(f, "oab %d %d %d\n", k, bx + bw / 2, by + bh / 2);
        }
    }
    if (a->prompt == P_RULES) {
        struct rgeo g;
        rules_geo(a, &g);
        fprintf(f, "rules n=%d mine=%d field=%d act=%d fo=%d field2=%d where=%d focus=%d text=%s\n", a->nrules, rules_count(a), a->rl_field, a->rl_act, a->rl_fo, a->rl_field2, a->rl_where, a->rl_focus, a->rl_text);
        fprintf(f, "rlf2 %d %d\nrlw %d %d\nrlt2 %d %d\n", g.f2btn.x + g.f2btn.w / 2, g.f2btn.y + g.f2btn.h / 2, g.wbtn.x + g.wbtn.w / 2, g.wbtn.y + g.wbtn.h / 2, g.text2.x + g.text2.w / 2, g.text2.y + g.text2.h / 2);
        fprintf(f, "rlf %d %d\nrla %d %d\nrlo %d %d\n", g.fbtn.x + g.fbtn.w / 2, g.fbtn.y + g.fbtn.h / 2, g.abtn.x + g.abtn.w / 2, g.abtn.y + g.abtn.h / 2,
                g.obtn.x + g.obtn.w / 2, g.obtn.y + g.obtn.h / 2);
        for (int k = 0; k < 3; k++) {
            int bx, by, bw, bh;
            wlcard_button_rect(&g.c, k, 3, &bx, &by, &bw, &bh);
            fprintf(f, "rlb %d %d %d\n", k, bx + bw / 2, by + bh / 2);
        }
    }
    if (a->prompt == P_GLOBAL) {
        struct ggeo g;
        g_geo(a, &g);
        fprintf(f, "gsearch run=%d n=%d found=%d\n", a->g_run, a->ngr, a->g_found);
        fprintf(f, "gbar %d %d\n", g.list.x + 4, g.list.y + GS_ROW / 2);
        for (int k = 0; k < g.vis && a->g_top + k < a->ngr; k++)
            fprintf(f, "gs %d %d %s|%s\n", g.list.x + g.list.w / 2, g.list.y + k * GS_ROW + GS_ROW / 2, a->fo[a->gr[a->g_top + k].fo].name, a->gr[a->g_top + k].subject);
    }
    if (a->prompt == P_MOVE) {
        struct mgeo g;
        move_geo(a, &g);
        for (int k = 0; k < g.vis && a->mv_top + k < g.n; k++)
            fprintf(f, "mv %d %d %s\n", g.list.x + g.list.w / 2, g.list.y + k * FROW_H + FROW_H / 2, a->fo[g.fo[a->mv_top + k]].name);
    }
    if (a->prompt == P_FOLDER) {
        struct wlcard c;
        card_rect(a, &c, FN_W, FN_H);
        int bx, by, bw, bh;
        wlcard_button_rect(&c, 1, 2, &bx, &by, &bw, &bh);
        fprintf(f, "fncard %d %d %d %s\n", a->fn_mode, bx + bw / 2, by + bh / 2, a->fn_text);
    }
    fprintf(f, "rail_set %d %d\n", WLRAIL_W / 2, ry[B_SET] + 14);
    if (a->prompt == P_SETTINGS) {
        struct sgeo g;
        settings_geo(a, &g);
        fprintf(f, "settings who=%d top=%d\n", a->st_nwho, a->st_top);
        int bx, by, bw, bh;
        wlcard_button_rect(&g.c, 1, 4, &bx, &by, &bw, &bh);
        fprintf(f, "stacct %d %d\n", bx + bw / 2, by + bh / 2);
        wlcard_button_rect(&g.c, 0, 4, &bx, &by, &bw, &bh);
        fprintf(f, "stadd %d %d\n", bx + bw / 2, by + bh / 2);
        wlcard_button_rect(&g.c, 2, 4, &bx, &by, &bw, &bh);
        fprintf(f, "strules %d %d\n", bx + bw / 2, by + bh / 2);
        for (int k = 0; k < ST_N; k++)
            fprintf(f, "stsw %d %d %d %d\n", k, g.sw[k].x + g.sw[k].w / 2, g.sw[k].y + g.sw[k].h / 2, k == ST_SEEN ? a->mark_read : settings_on(a, k));
        for (int k = 0; k < g.vis && a->st_top + k < a->st_nwho; k++)
            fprintf(f, "stwho %d %d %d %s\n", k, g.list.x + g.list.w - (a->st_nwho > g.vis ? wlsbar_w() + 4 : 0) - 12, g.list.y + k * ST_ROW + ST_ROW / 2, a->st_who[a->st_top + k]);
    }
    struct box fb = find_btn(L);
    fprintf(f, "find %d %d %d %d\n", fb.x, fb.y, fb.w, fb.h);
    fprintf(f, "feedv n=%d shown=%d busy=%d\n", a->feeds.n, a->feed, feeds_busy(&a->feeds));
    int dl[NEWS_MAX], dn = news_list(a, dl);
    for (int i = 0; i < dn + 1; i++) {
        int y = frow_y(a, L, a->nfo + i), e = i ? dl[i - 1] : 0;
        char hp[160];
        const char *hn = "";
        if (i && e < 0)
            head_path(a, e, hp, sizeof(hp), &hn);
        if (y >= 0)
            fprintf(f, "frow %d %d %d %d %d unread=%d name=%s%s\n", i, L->fx, y, L->fw, FROW_H, i && e >= 0 ? feeds_unread(&a->feeds, e) : 0,
                    i && e < 0 ? "> " : "", !i ? tr("News") : e < 0 ? hn : a->feeds.f[e].title);
    }
    if (a->prompt == P_FEED) {
        struct wlcard fc;
        card_rect(a, &fc, 480, 190);
        for (int k = 0; k < 2; k++) {
            int x, y, bw, bh;
            wlcard_button_rect(&fc, k, 2, &x, &y, &bw, &bh);
            fprintf(f, "fbtn %d %d %d %d %d\n", k, x, y, bw, bh);
        }
    }
    if (a->prompt == P_COMPOSE && C_ADDR(a->c_focus))
        for (int k = 0; k < a->ac_n; k++) {
            struct cgeo cg;
            compose_geo(a, &cg);
            struct box b = ac_box(&cg, a->c_focus, k);
            fprintf(f, "ac %d %d %d %d %d\n", k, b.x, b.y, b.w, b.h);
        }
    if (a->prompt == P_BOOK) {
        struct bgeo bg;
        book_geo(a, &bg);
        fprintf(f, "book n=%d sel=%d pick=%d\n", a->book.n, a->b_sel, a->b_pick);
        for (int i = 0; i < a->book.n && i < 50; i++)
            fprintf(f, "bentry %s|%s\n", a->book.v[i].name, a->book.v[i].addr);
        fprintf(f, "bfields %s|%s\n", a->b_e.name, a->b_e.addr);
        fprintf(f, "bmore %s|%s|%s|%s|%s|%s\n", a->b_e.phone, a->b_e.org, a->b_e.address, a->b_e.bday, a->b_e.web, a->b_e.note);
        for (int k = 0; k < MB_FIELDS; k++)
            fprintf(f, "bbox %d %d %d %d %d\n", k, bg.f[k].x, bg.f[k].y, bg.f[k].w, bg.f[k].h);
        for (int k = 0; k < 5; k++) {
            int x, y, bw, bh;
            wlcard_button_rect(&bg.c, k, 5, &x, &y, &bw, &bh);
            fprintf(f, "bbtn %d %d %d %d %d\n", k, x, y, bw, bh);
        }
    }
    if (a->xbtn.w)
        fprintf(f, "xbtn %d %d %d %d\n", a->xbtn.x, a->xbtn.y, a->xbtn.w, a->xbtn.h);
    fprintf(f, "search open=%d focus=%d found=%d stale=%d text=%s\n", a->s_open, a->s_focus, a->found, a->stale, a->s_text);
    if (a->msg[0])
        fprintf(f, "msg-line %s\n", a->msg);
    fprintf(f, "accounts cur=%d n=%d open=%d new=%d\n", a->acur, a->nacct, !a->acc_shut, a->f_new);
    if (acc_y(a, L, a->acur) >= 0)
        fprintf(f, "head %d %d %d %d\n", L->fx, acc_y(a, L, a->acur), L->fw, FROW_H);
    if (all_y(a, L) >= 0)
        fprintf(f, "allrow %d %d %d %d\n", L->fx, all_y(a, L), L->fw, FROW_H);
    for (int r = 0; r < UNI_N && a->uni_open && a->nacct >= 2; r++)
        if (acc_pos_y(a, L, 1 + r) >= 0)
            fprintf(f, "unirow %d %d %d %d %d\n", r, L->fx, acc_pos_y(a, L, 1 + r), L->fw, FROW_H);
    for (int i = 0; i < a->nacct; i++) {
        fprintf(f, "acct %d %d %d %d %d name=%s id=%s\n", i, L->fx, acc_y(a, L, i), L->fw, FROW_H, a->accts[i].acct, a->accts[i].id);
        fprintf(f, "acctag %d %d\n", i, a->accts[i].tag);
    }
    if (a->prompt == P_ACCOUNT) {
        struct wlcard c;
        card_rect(a, &c, 520, 500);
        struct box n = acct_sec(&c, 2);
        fprintf(f, "sigtab %d %d\n", acct_tab(&c, 2).x + acct_tab(&c, 2).w / 2, acct_tab(&c, 2).y + acct_tab(&c, 2).h / 2);
        fputs("sig ", f);
        for (const char *t = wlarea_text(&a->f_sig); *t; t++)
            fputs(*t == '\n' ? "\\n" : (char[]){ *t, 0 }, f);
        fputc('\n', f);
        fprintf(f, "nosec %d %d\n", n.x + n.w / 2, n.y + n.h / 2);
        for (int t = 0; t <= TAG_N; t++)
            fprintf(f, "tagsw %d %d %d\n", t, acct_tagbox(&c, t).x + 11, acct_tagbox(&c, t).y + 11);
        fprintf(f, "outtab %d %d\n", acct_tab(&c, 1).x + acct_tab(&c, 1).w / 2, acct_tab(&c, 1).y + acct_tab(&c, 1).h / 2);
        if (acct_has_pick(a))
            fprintf(f, "acctpick %d %d\n", acct_pick(&c).x + acct_pick(&c).w / 2, acct_pick(&c).y + acct_pick(&c).h / 2);
        fprintf(f, "ports %s %s\n", a->f_port[0] ? a->f_port : "-", a->f_sport[0] ? a->f_sport : "-");
        for (int k = 0; k < 3; k++)
            fprintf(f, "secbtn %d %d %d\n", k, acct_sec(&c, k).x + acct_sec(&c, k).w / 2, acct_sec(&c, k).y + acct_sec(&c, k).h / 2);
        fprintf(f, "portfield %d %d\n", acct_rect(a, &c, 5).x + acct_rect(a, &c, 5).w / 2, acct_rect(a, &c, 5).y + acct_rect(a, &c, 5).h / 2);
        fprintf(f, "card tab=%d err=%d looking=%d kept=%d\n", a->f_tab, a->f_err[0] != 0, a->au.pid != 0, !a->f_pass[0] && kept_password(a) != NULL);
        for (int i = 0; i < acct_nbtn(a); i++) {
            int x, y, bw, bh;
            wlcard_button_rect(&c, i, acct_nbtn(a), &x, &y, &bw, &bh);
            fprintf(f, "abtn %d %d %d %d %d\n", i, x, y, bw, bh);
        }
    }
    if (a->prompt == P_ADD) {
        struct wlcard c;
        card_rect(a, &c, ADD_W, ADD_H);
        fprintf(f, "card tab=0 err=%d looking=%d gmail=%d outlook=%d google=%d\n", a->f_err[0] != 0, a->au.pid != 0, a->f_gmail, a->f_outlook, a->f_google);
        fprintf(f, "outlook %d %d\n", add_prov(&c, 2).x + add_prov(&c, 2).w / 2, add_prov(&c, 2).y + add_prov(&c, 2).h / 2);
        fprintf(f, "googlep %d %d\n", add_prov(&c, 3).x + add_prov(&c, 3).w / 2, add_prov(&c, 3).y + add_prov(&c, 3).h / 2);
        fprintf(f, "gmail %d %d\n", add_prov(&c, 0).x + add_prov(&c, 0).w / 2, add_prov(&c, 0).y + add_prov(&c, 0).h / 2);
        for (int i = 0; i < 3; i++) {
            int x, y, bw, bh;
            wlcard_button_rect(&c, i, 3, &x, &y, &bw, &bh);
            fprintf(f, "abtn %d %d %d %d %d\n", i, x, y, bw, bh);
        }
        if (a->klink.w)
            fprintf(f, "klink %d %d\n", a->klink.x + a->klink.w / 2, a->klink.y + a->klink.h / 2);
    }
    if (a->prompt == P_COMPOSE) {
        struct cgeo g;
        compose_geo(a, &g);
        fprintf(f, "compose focus=%d sending=%d dirty=%d lines=%d from=%d\n", a->c_focus, a->sending, a->c_dirty, a->ed.nln, a->c_acct);
        {
            struct cgeo cg;
            compose_geo(a, &cg);
            if (cg.from.w)
                fprintf(f, "cfromb %d %d\nfromdot %d %d\n", cg.from.x + cg.from.w / 2, cg.from.y + cg.from.h / 2, cg.from.x + 15, cg.from.y + cg.from.h / 2);
        }
        fprintf(f, "cbcc %d %s\n", a->c_bcc_on || a->c_bcc[0], a->c_bcc);
        struct cgeo bg2;
        compose_geo(a, &bg2);
        if (bg2.bcc_chip.w)
            fprintf(f, "bccchip %d %d\n", bg2.bcc_chip.x + bg2.bcc_chip.w / 2, bg2.bcc_chip.y + bg2.bcc_chip.h / 2);
        fprintf(f, "cto %s\ncc %s\ncsubj %s\ncerr %s\n", a->c_to, a->c_cc, a->c_subj, a->c_err);
        for (int i = 0; i < 4 && !a->c_pick; i++) {
            int x, y, bw, bh;
            wlcard_button_rect(&g.c, i, 4, &x, &y, &bw, &bh);
            fprintf(f, "cbtn %d %d %d %d %d\n", i, x, y, bw, bh);
        }
        for (int i = 0; i < a->c_natt; i++) {
            struct box b = catt_box(&g, i);
            fprintf(f, "catt %d %d %d %d %d len=%zu name=%s\n", i, b.x, b.y, b.w, b.h, a->c_att[i].len, a->c_att[i].name);
        }
        if (a->c_pick) {
            struct pgeo p;
            pick_geo(a, &p);
            fprintf(f, "cpick %s\n", a->pick_path);
            wlpicker_dump(f, &a->pk, pick_base(), a->pick_path, p.field.x, p.ly, p.field.w, p.rows, 0);
            for (int i = 0; i < 2; i++) {
                int x, y, bw, bh;
                wlcard_button_rect(&p.c, i, 2, &x, &y, &bw, &bh);
                fprintf(f, "abtn2 %d %d %d %d %d\n", i, x, y, bw, bh);
            }
        }
        char *body = me_text(&a->ed, false);
        fputs("cbody ", f);
        for (const char *t = body ? body : ""; *t; t++)
            fputs(*t == '\n' ? "\\n" : *t == '\\' ? "\\\\" : (char[]){ *t, 0 }, f);
        fputc('\n', f);
        free(body);
        fprintf(f, "rich src=%d srclen=%zu formatted=%d sel=%d cur=%d link=%d images=%d\n", a->c_src, strlen(wlarea_text(&a->c_srca)), me_formatted(&a->ed), abs(a->ed.cur - a->ed.anchor), a->ed.cur, a->c_link, me_used_images(&a->ed, NULL, 0));
        for (int i = 0; i < T_COUNT; i++)
            if (g.tool[i].w)
                fprintf(f, "tool %d %d %d %d %d\n", i, g.tool[i].x, g.tool[i].y, g.tool[i].w, g.tool[i].h);
        fprintf(f, "ebody %d %d %d %d\n", g.text.x, g.text.y, g.text.w, g.text.h);
        fprintf(f, "plain %d\n", a->c_plain);
        if (g.tool[T_PLAIN].w)
            fprintf(f, "ptool %d %d\n", g.tool[T_PLAIN].x + g.tool[T_PLAIN].w / 2, g.tool[T_PLAIN].y + g.tool[T_PLAIN].h / 2);
        if (g.orig.w)
            fprintf(f, "corig %d %d %d %d\n", g.orig.x, g.orig.y, g.orig.w, g.orig.h);
        for (int k = 0; g.swatch.w && k < ME_NCOLORS; k++)
            fprintf(f, "swatch %d %d %d %d %d\n", k, swatch_box(&g, k).x, swatch_box(&g, k).y, swatch_box(&g, k).w, swatch_box(&g, k).h);
    }
    fclose(f);
    rename(tmp, g_dump);
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    wlwin_fill(w, 0, 0, w->bw, w->bh, lm_theme.background);
    struct lay L;
    layout(a, &L);
    paint_folders(a, &L);
    paint_list(a, &L);
    paint_reading(a, &L);
    if (a->split_hover >= 0 || a->split_grab >= 0) {            /* the gap that can be dragged */
        int k = a->split_grab >= 0 ? a->split_grab : a->split_hover;
        int gx = (k == 0 ? L.fx + L.fw : L.lx + L.lw) + PAD / 2 - 1;
        wlwin_fill(w, gx, L.y0 + 6, 2, L.y1 - L.y0 - 12, a->split_grab >= 0 ? lm_theme.accent : lm_mix_rgb(lm_theme.background, lm_theme.accent, 0.5));
    }
    if (a->msg[0] && now_ms() - a->msg_ms < 4000) {
        int tw = lm_font_text_width(a->msg) + 28, x = WLRAIL_W + (w->bw - WLRAIL_W - tw) / 2, y = w->bh - STAT_H - LM_FONT_H - 26;
        wlwin_round_fill(w, x, y, tw, LM_FONT_H + 12, (LM_FONT_H + 12) / 2, lm_theme.bar_deep);
        wlwin_text(w, x + 14, y + 6, a->msg, 1, lm_theme.bar_text_bright, 0);
    }
    if (a->dg_on && a->prompt == P_NONE) {
        int i = find_uid(a, a->dg_uid), over = folder_at(a, &L, a->px, a->py);
        if (over >= 0 && over < a->nfo && move_to_ok(a, over)) {
            int ry = frow_y(a, &L, over);
            for (int k = 0; k < 2; k++)
                wlwin_fill(w, L.fx + 4, k ? ry + FROW_H - 3 : ry + 1, L.fw - 8, 2, lm_theme.accent);
        }
        if (i >= 0) {
            const char *t = a->ms[i].subject[0] ? a->ms[i].subject : tr("(no subject)");
            char many[32];
            if (a->nmark > 1 && mark_of(a, a->dg_uid) >= 0) {
                snprintf(many, sizeof(many), trn("%d letter", "%d letters", a->nmark), a->nmark);
                t = many;
            }
            int tw = LM_MIN(lm_font_text_width(t) + 20, 260), x = (int)a->px + 12, y = (int)a->py + 8;
            x = LM_MIN(x, w->bw - tw - 2);
            wlwin_round_fill(w, x, y, tw, LM_FONT_H + 12, 8, lm_theme.bar);
            wlwin_text(w, x + 10, y + 6, t, 1, lm_theme.bar_text_bright, tw - 20);
        }
    }
    stat_line(a);
    struct wlrail R;
    rails(a, &R);
    wlrail_paint(w, &R, &a->ran, a->rail_hover, now_ms(), lm_theme.bar, lm_theme.bar, lm_theme.accent, lm_theme.text);
    if (a->prompt == P_ACCOUNT)
        paint_account(a);
    else if (a->prompt == P_HELP)
        paint_help(a);
    else if (a->prompt == P_CONFIRM)
        paint_confirm(a);
    else if (a->prompt == P_COMPOSE)
        paint_compose(a);
    else if (a->prompt == P_ADD)
        paint_add(a);
    else if (a->prompt == P_BOOK)
        paint_book(a);
    else if (a->prompt == P_FEED)
        paint_feed_card(a);
    else if (a->prompt == P_SETTINGS)
        paint_settings(a);
    else if (a->prompt == P_MOVE)
        paint_move(a);
    else if (a->prompt == P_FOLDER)
        paint_folder_card(a);
    else if (a->prompt == P_GLOBAL)
        paint_global(a);
    else if (a->prompt == P_RULES)
        paint_rules(a);
    else if (a->prompt == P_OAUTH)
        paint_oauth(a);
    write_dump(a, &L);
}

/* ================================================================ input ================================================================ */

/* A click on a calendar file: its events go into the calendar (Shift saves the file as any other). */
static bool add_to_calendar(struct app *a, int i)
{
    if (!a->have_cur || i < 0 || i >= a->cur.npart || !is_calendar(&a->cur.part[i]) || (a->win.mods & LM_MOD_SHIFT))
        return false;
    struct evlist l = { 0 };
    ev_load(&l);
    l.import_tag = a->cf.tag;                                   /* (the event wears the mark of the account it came by) */
    struct ev first = { 0 };
    int n = ev_import(&l, (const char *)a->cur.part[i].data, a->cur.part[i].len, &first);
    if (!n) {
        say(a, tr("There is no event in this file"));
    } else if (!ev_save(&l)) {
        say(a, tr("The calendar could not be saved"));
    } else if (!first.start) {
        say(a, tr("Removed from the calendar"));
    } else {
        struct tm tm;
        localtime_r(&first.start, &tm);
        char when[40];
        if (first.allday)
            snprintf(when, sizeof(when), "%02d.%02d.%04d", tm.tm_mday, tm.tm_mon + 1, tm.tm_year + 1900);
        else
            snprintf(when, sizeof(when), "%02d.%02d.%04d %02d:%02d", tm.tm_mday, tm.tm_mon + 1, tm.tm_year + 1900, tm.tm_hour, tm.tm_min);
        say(a, tr("In the calendar: %s, %s"), first.title[0] ? first.title : tr("(no title)"), when);
    }
    ev_free(&l);
    return true;
}

/* A click on a vCard: its people go into the contacts (Shift saves the file). */
static bool add_to_contacts(struct app *a, int i)
{
    if (!a->have_cur || i < 0 || i >= a->cur.npart || !is_vcard(&a->cur.part[i]) || (a->win.mods & LM_MOD_SHIFT))
        return false;
    book_load(a);
    int got = mb_import(&a->book, (const char *)a->cur.part[i].data, a->cur.part[i].len);
    book_save(a);
    say(a, trn("%d new contact", "%d new contacts", got), got);
    return true;
}

/* A file into the Downloads folder, never over one that is there. */
static void save_download(struct app *a, const char *want, const char *fallback, const char *data, size_t len)
{
    const char *home = getenv("HOME");
    char dir[PATH_MAX], name[220];
    const char *dl = getenv("XDG_DOWNLOAD_DIR");
    if (dl && *dl)
        snprintf(dir, sizeof(dir), "%s", dl);
    else
        snprintf(dir, sizeof(dir), "%s/Downloads", home ? home : ".");
    mkdir(dir, 0755);
    snprintf(name, sizeof(name), "%s", want[0] ? want : fallback);
    for (char *s = name; *s; s++)
        if (*s == '/' || *s == '\\' || (unsigned char)*s < 0x20)
            *s = '_';
    char *base = name;
    while (*base == '.')
        base++;
    if (!*base)
        base = (char *)fallback;
    char path[PATH_MAX];
    int fd = -1;
    for (int k = 0; k < 100 && fd < 0; k++) {                   /* never over a file that is there */
        if (k == 0)
            snprintf(path, sizeof(path), "%.1500s/%.220s", dir, base);
        else {
            const char *dot = strrchr(base, '.');
            snprintf(path, sizeof(path), "%.1500s/%.*s (%d)%.20s", dir, (int)LM_MIN(dot ? dot - base : (long)strlen(base), 180), base, k, dot ? dot : "");
        }
        fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (fd < 0 && errno != EEXIST)
            break;
    }
    if (fd < 0) {
        say(a, tr("Could not save: %s"), strerror(errno));
        return;
    }
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, data + off, len - off);
        if (n <= 0)
            break;
        off += (size_t)n;
    }
    close(fd);
    if (off == len)
        say(a, tr("Saved %s"), path);
    else
        say(a, tr("Could not save the whole file"));
}

static void save_attachment(struct app *a, int i)
{
    if (!a->have_cur || i < 0 || i >= a->cur.npart)
        return;
    const struct mm_part *p = &a->cur.part[i];
    save_download(a, p->name, "attachment", (const char *)p->data, p->len);
}

/* The open letter as a .eml file (what the server sent, as it is). */
static void save_letter(struct app *a)
{
    if (!a->have_cur || !a->raw || a->partial)
        return;
    char name[240];
    snprintf(name, sizeof(name), "%.200s.eml", a->cur.subject && a->cur.subject[0] ? a->cur.subject : "message");
    save_download(a, name, "message.eml", a->raw, a->nraw);
}

/* The open letter on paper: its headers and its text go to CUPS (`lp`, the default printer) as a plain text file; what CUPS says is told in the line under the list. */
static bool print_ok(const struct app *a)
{
    return a->feed < 0 && a->have_cur && a->cur.text && !a->partial;
}

#define PRINT_W 760                     /* the page is laid out for this many logical pixels, at twice the size */
#define PRINT_H 1075                    /* and cut into pieces of this height (A4's shape) */
#define PRINT_PAGES 30

/* An HTML letter as it looks: the page laid out for paper, painted piece by piece into PNG files (white, never the dark colours), and `lp` prints them
   fitted to the paper. The screen's layout is put back afterwards. */
static void print_page(struct app *a, const char *printer)
{
    const char *dir = getenv("XDG_RUNTIME_DIR");
    char tdir[PATH_MAX];
    snprintf(tdir, sizeof(tdir), "%s/mellagui-print-XXXXXX", dir && dir[0] == '/' ? dir : "/tmp");
    if (!mkdtemp(tdir)) {
        say(a, tr("The letter could not be written for printing"));
        return;
    }
    const int sc = 2;
    mh_layout(&a->mh, PRINT_W, sc);
    int total = mh_height(&a->mh), np = LM_CLAMP((total + PRINT_H - 1) / PRINT_H, 1, PRINT_PAGES);
    int pw = PRINT_W * sc, ph = PRINT_H * sc;
    uint32_t *buf = malloc((size_t)pw * (size_t)ph * 4);
    char names[PRINT_PAGES][PATH_MAX + 32];
    int made = 0;
    for (int k = 0; buf && k < np; k++) {
        hv_paint(a->mh.doc, buf, pw, ph, k * PRINT_H);
        size_t len = 0;
        uint8_t *png = lm_png_encode_xrgb(buf, pw, ph, (size_t)pw * 4, &len);
        if (!png)
            break;
        snprintf(names[k], sizeof(names[k]), "%s/page-%02d.png", tdir, k + 1);
        FILE *f = fopen(names[k], "wb");
        bool ok = f && fwrite(png, 1, len, f) == len;
        if (f)
            ok = fclose(f) == 0 && ok;
        free(png);
        if (!ok)
            break;
        made++;
    }
    free(buf);
    mh_layout(&a->mh, a->hbody.w > 0 ? a->hbody.w : PRINT_W, wlwin_scale(&a->win));   /* (the window's own layout again) */
    const char *argv[PRINT_PAGES + 8];
    int n = 0;
    argv[n++] = "lp";
    argv[n++] = "-t";
    argv[n++] = a->cur.subject && a->cur.subject[0] ? a->cur.subject : "letter";
    if (printer) {
        argv[n++] = "-d";
        argv[n++] = printer;
    }
    argv[n++] = "-o";
    argv[n++] = "fit-to-page";
    for (int k = 0; k < made; k++)
        argv[n++] = names[k];
    argv[n] = NULL;
    char out[300] = "";
    int rc = made == np ? pr_run(argv, out, sizeof(out), 30) : -1;
    for (int k = 0; k < made; k++)
        unlink(names[k]);
    rmdir(tdir);
    out[strcspn(out, "\r\n")] = 0;
    if (rc == 0)
        say(a, trn("Sent to the printer%s%s (%d page as it looks)", "Sent to the printer%s%s (%d pages as it looks)", made), out[0] ? ": " : "", out, made);
    else
        say(a, tr("Not printed: %s"), out[0] ? out : rc == 127 ? tr("there is no printing system (CUPS)") : tr("the printer did not take it"));
    a->win.redraw = true;
}

/* `printer` NULL = the default one. A letter shown as a page is printed as it looks, any other as text. */
static void print_to(struct app *a, const char *printer)
{
    if (!print_ok(a)) {
        say(a, tr("Open a letter first"));
        return;
    }
    if (page_shown(a)) {
        print_page(a, printer);
        return;
    }
    const char *dir = getenv("XDG_RUNTIME_DIR");
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/mellagui-print-XXXXXX", dir && dir[0] == '/' ? dir : "/tmp");
    int fd = mkstemp(path);
    if (fd < 0) {
        say(a, tr("The letter could not be written for printing"));
        return;
    }
    FILE *f = fdopen(fd, "w");
    if (!f) {
        close(fd);
        unlink(path);
        return;
    }
    const struct mm_msg *m = &a->cur;
    fprintf(f, "From: %s\nTo: %s\n", m->from ? m->from : "", m->to ? m->to : "");
    if (m->cc && m->cc[0])
        fprintf(f, "Cc: %s\n", m->cc);
    fprintf(f, "Date: %s\nSubject: %s\n", m->date_text ? m->date_text : "", m->subject ? m->subject : "");
    for (int i = 0; i < m->npart; i++)
        if (m->part[i].name[0] && !m->part[i].embedded)
            fprintf(f, "Attachment: %s\n", m->part[i].name);
    fprintf(f, "\n%s\n", m->text);
    bool good = fclose(f) == 0;
    char out[300] = "";
    const char *argv[] = { "lp", "-t", m->subject && m->subject[0] ? m->subject : "letter", "-d", printer ? printer : "", path, NULL };
    if (!printer) {                                             /* (no -d: the default printer) */
        argv[3] = path;
        argv[4] = NULL;
    }
    int rc = good ? pr_run(argv, out, sizeof(out), 15) : -1;
    unlink(path);
    out[strcspn(out, "\r\n")] = 0;
    if (rc == 0)
        say(a, tr("Sent to the printer%s%s"), out[0] ? ": " : "", out);
    else
        say(a, tr("Not printed: %s"), out[0] ? out : rc == 127 ? tr("there is no printing system (CUPS)") : tr("the printer did not take it"));
}

/* "Print...": one printer (or none known: CUPS'es default) prints at once; several make a menu of them first. */
static void print_letter(struct app *a)
{
    if (!print_ok(a)) {
        say(a, tr("Open a letter first"));
        return;
    }
    char p[4000] = "", d[400] = "";
    const char *ap[] = { "lpstat", "-p", NULL }, *ad[] = { "lpstat", "-d", NULL };
    struct pr_printer pr[PR_MAX];
    int n = 0;
    if (pr_run(ap, p, sizeof(p), 5) == 0) {
        pr_run(ad, d, sizeof(d), 5);
        n = pr_parse(p, NULL, d, NULL, pr, PR_MAX);
    }
    if (n < 2) {
        print_to(a, NULL);
        return;
    }
    char menu[1400] = "";
    a->pr_n = 0;
    for (int i = 0; i < n && a->pr_n < 12; i++) {
        snprintf(a->pr_name[a->pr_n++], PR_NAME_MAX, "%.63s", pr[i].name);
        snprintf(menu + strlen(menu), sizeof(menu) - strlen(menu), "%s%s%.60s%s", i ? "\n" : "", pr[i].enabled ? "" : "~", pr[i].name, pr[i].is_default ? "  (default)" : "");
    }
    a->m_dir = 6;
    a->m_buf = NULL;
    a->m_area = NULL;
    a->m_body = a->m_row = false;
    wlwin_menu(&a->win, menu);
    a->win.redraw = true;
}

/* A link of the page: a web address opens in the browser, an e-mail address in the writing card. */
static void open_link(struct app *a, const char *url)
{
    if (!strncasecmp(url, "mailto:", 7)) {
        char to[400];
        snprintf(to, sizeof(to), "%.*s", (int)strcspn(url + 7, "?"), url + 7);
        compose_open(a, 0);
        if (a->prompt == P_COMPOSE) {
            snprintf(a->c_to, sizeof(a->c_to), "%s", to);
            wltext_end(a->c_to);
            a->c_focus = 2;
        }
        return;
    }
    if (strncasecmp(url, "http://", 7) && strncasecmp(url, "https://", 8))
        return;
    pid_t pid = fork();                                         /* (twice: the browser is not this program's child) */
    if (pid == 0) {
        if (fork() == 0) {
            const char *prog = getenv("MELLAGUI_XDG_OPEN");
            if (!prog || !*prog)
                prog = "xdg-open";
            setsid();
            execlp(prog, prog, url, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
    say(a, tr("Opened %.180s"), url);
}

/* ---- marking text in the letter ---- */

static bool sel_inside(const struct app *a)
{
    if (!a->have_cur || a->loading_body || a->cur_note[0])
        return false;
    return in_box(page_shown(a) ? a->hbody : a->tbox, a->px, a->py);
}

/* What is under the pointer: a word of the page, or a byte of the plain text (the gap nearest to it). */
static int sel_hit(const struct app *a)
{
    if (a->sel_page)
        return hv_text_at(a->mh.doc, (int)a->px - a->hbody.x, (int)a->py - a->hbody.y + a->btop);
    int lh = LM_FONT_H + 4, y = (int)a->py - a->tbox.y + a->btop, i = y / lh;
    if (y < 0 || !a->nwl)
        return 0;
    if (i >= a->nwl)
        return a->wl[a->nwl - 1].off + a->wl[a->nwl - 1].len;
    char tmp[1100];
    int n = LM_MIN(a->wl[i].len, (int)sizeof(tmp) - 1), want = (int)a->px - a->tbox.x, at = 0, was = 0;
    memcpy(tmp, a->cur.text + a->wl[i].off, (size_t)n);
    while (at < n) {
        int next = at + 1;
        while (next < n && (tmp[next] & 0xc0) == 0x80)          /* (whole letters) */
            next++;
        char keep = tmp[next];
        tmp[next] = 0;
        int w = lm_font_text_width(tmp);
        tmp[next] = keep;
        if ((was + w) / 2 > want)
            break;
        was = w;
        at = next;
    }
    return a->wl[i].off + at;
}

static char *sel_text(const struct app *a)
{
    if (!a->sel_on || !a->have_cur)
        return NULL;
    if (a->sel_page)
        return a->mh.doc ? hv_selection(a->mh.doc) : NULL;
    int s0 = LM_MIN(a->sel_a, a->sel_b), s1 = LM_MAX(a->sel_a, a->sel_b), len = (int)strlen(a->cur.text);
    s1 = LM_MIN(s1, len);
    return s0 >= 0 && s1 > s0 ? strndup(a->cur.text + s0, (size_t)(s1 - s0)) : NULL;
}

static void sel_clear(struct app *a)
{
    a->sel_on = false;
    if (a->mh.doc)
        hv_select(a->mh.doc, 0, -1);
    a->win.redraw = true;
}

static void sel_all(struct app *a)
{
    if (!a->have_cur || !a->cur.text)
        return;
    a->sel_page = page_shown(a);
    a->sel_a = 0;
    a->sel_b = a->sel_page ? INT_MAX - 1 : (int)strlen(a->cur.text);
    if (a->sel_page)
        hv_select(a->mh.doc, a->sel_a, a->sel_b);
    a->sel_on = true;
    a->win.redraw = true;
}

static void sel_copy(struct app *a)
{
    char *t = sel_text(a);
    if (!t)
        return;
    a->clip.serial = a->win.cur_serial;
    wlclip_copy(&a->clip, t);
    say(a, tr("Copied"));
    free(t);
}

/* The button is held in the letter: the marking follows, past an edge the letter scrolls. A press that did not move is a click (a link is opened). */
static void sel_drag(struct app *a, uint32_t op, const union lm_arg *args)
{
    if (op == LM_WL_POINTER_EVT_MOTION) {
        double dx = a->px - a->sel_x, dy = a->py - a->sel_y;
        if (!a->sel_on && dx * dx + dy * dy < 16)
            return;
        struct box b = a->sel_page ? a->hbody : a->tbox;
        if (a->py < b.y)
            a->btop = LM_MAX(0, a->btop - (LM_FONT_H + 4));
        else if (a->py > b.y + b.h)
            a->btop += LM_FONT_H + 4;
        a->sel_b = sel_hit(a);
        a->sel_on = true;
        if (a->sel_page)
            hv_select(a->mh.doc, a->sel_a, a->sel_b);
        a->win.redraw = true;
    } else if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && args[3].u != 1) {
        a->sel_down = false;
        if (!a->sel_on && link_under(a))
            open_link(a, link_under(a));
        a->win.redraw = true;
    }
}

/* ---- words in the letter (Ctrl+G) ---- */

/* `s` in small letters (Latin-1's and Estonian's too), every run of blanks one space; `from[k]` = where byte k of the result was. */
static char *find_fold(const char *s, int **from)
{
    size_t len = strlen(s), n = 0;
    char *out = malloc(len + 1);
    int *map = malloc((len + 1) * sizeof(*map));
    if (!out || !map) {
        free(out);
        free(map);
        return NULL;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i], d = (unsigned char)s[i + 1];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (n && out[n - 1] == ' ')
                continue;
            c = ' ';
        } else if (c < 0x80) {
            c = c >= 'A' && c <= 'Z' ? (unsigned char)(c + 32) : c;
        } else if ((c == 0xc3 && d >= 0x80 && d <= 0x9e && d != 0x97) || (c == 0xc5 && (d == 0xa0 || d == 0xbd))) {
            map[n] = (int)i;
            out[n++] = (char)c;
            map[n] = (int)++i;
            out[n++] = (char)(c == 0xc3 ? d + 0x20 : d + 1);
            continue;
        }
        map[n] = (int)i;
        out[n++] = (char)c;
    }
    out[n] = 0;
    map[n] = (int)len;
    *from = map;
    return out;
}

/* Marks place number find_i of the letter that is shown and brings it into view; counts them all. */
static void find_show(struct app *a)
{
    a->find_n = 0;
    a->find_y = -1;
    sel_clear(a);
    if (!a->have_cur || a->loading_body || !a->find_text[0])
        return;
    bool page = page_shown(a);
    int *item = NULL, *map = NULL, *nmap = NULL;
    char *flat = page ? hv_flat(a->mh.doc, &item) : NULL;
    const char *src = page ? flat : a->cur.text;
    char *hay = src ? find_fold(src, &map) : NULL, *needle = find_fold(a->find_text, &nmap);
    size_t ln = needle ? strlen(needle) : 0;
    int count = 0;
    for (const char *p = hay; p && ln && (p = strstr(p, needle)); p += ln)
        count++;
    a->find_n = count;
    a->find_i = count ? ((a->find_i % count) + count) % count : 0;
    const char *p = count ? strstr(hay, needle) : NULL;
    for (int k = 0; p && k < a->find_i; k++)
        p = strstr(p + ln, needle);
    if (p) {
        int at = map[p - hay], last = map[p - hay + (long)ln - 1], y = -1, h = LM_FONT_H + 4;
        struct box b = page ? a->hbody : a->tbox;
        a->sel_page = page;
        a->sel_a = page ? item[at] : at;
        a->sel_b = page ? item[last] : last + 1;
        a->sel_on = true;
        if (page) {
            hv_select(a->mh.doc, a->sel_a, a->sel_b);
            if (!hv_item_span(a->mh.doc, a->sel_a, &y, &h))
                y = -1;
        } else {
            int i = 0;
            while (i + 1 < a->nwl && a->wl[i + 1].off <= at)
                i++;
            y = i * h;
        }
        a->find_y = y;
        if (y >= 0 && (y < a->btop + 40 || y + h > a->btop + b.h))      /* (the field lies over the top of the letter) */
            a->btop = LM_MAX(0, y - b.h / 3);
    }
    free(flat);
    free(item);
    free(hay);
    free(map);
    free(needle);
    free(nmap);
    a->win.redraw = true;
}

static void find_begin(struct app *a)
{
    if (!a->have_cur || a->loading_body || a->cur_note[0])
        return;
    a->find_open = true;
    a->find_i = 0;
    a->find_text[0] = 0;
    find_show(a);
    a->win.redraw = true;
}

static void find_close(struct app *a)
{
    a->find_open = false;
    sel_clear(a);
}

static void find_step(struct app *a, int d)
{
    a->find_i += d;
    find_show(a);
}

/* A picture of the page as a PNG in the Downloads folder (what has an alpha is put on white). */
static void save_picture(struct app *a, const struct hv_image *im)
{
    if (!im || !im->px || im->w < 1 || im->h < 1)
        return;
    size_t n = (size_t)im->w * (size_t)im->h;
    uint32_t *x = malloc(n * sizeof(*x));
    if (!x)
        return;
    for (size_t i = 0; i < n; i++) {
        uint32_t c = im->px[i], al = c >> 24;
        uint32_t r = (((c >> 16) & 255) * al + 255 * (255 - al)) / 255, g = (((c >> 8) & 255) * al + 255 * (255 - al)) / 255, b = ((c & 255) * al + 255 * (255 - al)) / 255;
        x[i] = r << 16 | g << 8 | b;
    }
    size_t len = 0;
    uint8_t *png = lm_png_encode_xrgb(x, im->w, im->h, (size_t)im->w * 4, &len);
    free(x);
    if (!png) {
        say(a, tr("The picture could not be saved"));
        return;
    }
    save_download(a, "picture.png", "picture.png", (const char *)png, len);
    free(png);
}

/* The link under the pointer, NULL when there is none. */
static const char *link_under(const struct app *a)
{
    if (!page_shown(a) || !a->hbody.w || !in_box(a->hbody, a->px, a->py))
        return NULL;
    return mh_link(&a->mh, (int)a->px - a->hbody.x, (int)a->py - a->hbody.y + a->btop);
}

static void toggle_page(struct app *a)
{
    if (a->have_cur && a->mh.doc) {
        a->as_text = !a->as_text;
        a->sel_down = a->sel_on = a->find_open = false;
        if (a->mh.doc)
            hv_select(a->mh.doc, 0, -1);
        a->btop = 0;
        a->link_hover[0] = 0;
        a->win.redraw = true;
    }
}

/* The accounts for the watcher (mailwatch.h): read from mail.conf as the window reads them. */
static int watch_accounts(struct mw_acct *v, int max, bool *on)
{
    struct app *a = calloc(1, sizeof(*a));
    if (!a)
        return 0;
    conf_path(a);
    conf_read(a);
    *on = !a->no_notify;
    int n = 0;
    for (int i = 0; i < a->nacct && n < max; i++, n++) {
        a->cf = a->accts[i];
        struct mw_acct *m = &v[n];
        memset(m, 0, sizeof(*m));
        snprintf(m->name, sizeof(m->name), "%s", a->cf.acct);
        m->index = i;
        m->color = a->cf.tag > 0 ? TAG_COL[a->cf.tag - 1] : 0;
        snprintf(m->host, sizeof(m->host), "%s", a->cf.host);
        snprintf(m->user, sizeof(m->user), "%s", a->cf.user);
        snprintf(m->pass_cmd, sizeof(m->pass_cmd), "%s", a->cf.pass_cmd);
        m->sec = a->cf.sec;
        m->port = a->cf.port ? a->cf.port : a->cf.sec == IMAP_SSL ? 993 : 143;
        pass_path(a, m->pass_path, sizeof(m->pass_path));
        if (a->cf.oauth) {
            m->oauth = true;
            m->google = a->cf.oauth_google;
            snprintf(m->client, sizeof(m->client), "%s", a->cf.oauth_client);
            snprintf(m->tenant, sizeof(m->tenant), "%s", a->cf.oauth_tenant);
            snprintf(m->secret, sizeof(m->secret), "%s", a->cf.oauth_secret);
            oauth_path(a, m->oauth_path, sizeof(m->oauth_path));
        }
    }
    free(a);
    return n;
}

/*
 * mellagui-mail --alert TO SUBJECT TEXT [FILE.jpg|.mp3|.wav ...]: one message with no window, for a program that has something to tell (the camera watcher). It goes
 * from the account whose address is TO, else from the first whose password can be had. No copy is put in Sent. 0 = the server took it.
 */
#define ALERT_PICTURES 12

static int alert_send(const char *to, const char *subject, const char *text, char *const *picture, int npic)
{
    static struct mw_acct v[MW_ACCOUNTS];
    bool on;
    int nv = watch_accounts(v, MW_ACCOUNTS, &on);
    struct app *a = calloc(1, sizeof(*a));
    if (!a)
        return 1;
    conf_path(a);
    conf_read(a);
    static char pass[OAUTH_TOK + 16];
    int from = -1;
    for (int own = 1; own >= 0 && from < 0; own--)
        for (int i = 0; i < nv && i < a->nacct && from < 0; i++) {
            const struct conf *c = &a->accts[i];
            if (!strcasecmp(c->address[0] ? c->address : c->user, to) == !!own && strchr(c->address[0] ? c->address : c->user, '@') && c->host[0]
                && mw_password(&v[i], pass, sizeof(pass)))
                from = i;
        }
    if (from < 0) {
        fprintf(stderr, "mellagui-mail: no account with a remembered password to send from\n");
        free(a);
        return 1;
    }
    const struct conf *c = &a->accts[from];
    struct mm_att att[ALERT_PICTURES] = { 0 };
    int natt = 0;
    for (int i = 0; i < npic && natt < ALERT_PICTURES; i++) {
        FILE *f = fopen(picture[i], "rb");
        uint8_t *data = f ? malloc(2 << 20) : NULL;
        size_t dlen = data ? fread(data, 1, 2 << 20, f) : 0;
        if (f)
            fclose(f);
        const char *slash = strrchr(picture[i], '/');
        if (dlen)
            {
            const char *dot = strrchr(picture[i], '.');
            const char *type = dot && !strcasecmp(dot, ".mp3") ? "audio/mpeg" : dot && !strcasecmp(dot, ".wav") ? "audio/wav" : "image/jpeg";
            att[natt++] = (struct mm_att){ .name = slash ? slash + 1 : picture[i], .type = type, .data = data, .len = dlen };
        }
        else
            free(data);
    }
    const char *me = c->address[0] ? c->address : c->user;
    struct mm_out o = { .from_name = c->name, .from_addr = me, .to = to, .cc = "", .subject = subject, .body = text, .att = att, .natt = natt };
    size_t len = 0;
    char *msg = mm_build(&o, &len);
    char host[220];
    int port;
    enum imap_security sec;
    smtp_target(c, host, sizeof(host), &port, &sec);
    const char *rcpt[1] = { to };
    static struct smtp sm;
    bool ok = msg && smtp_start(&sm, host, port, sec, c->smtp_user[0] ? c->smtp_user : c->user, pass, me, rcpt, 1, msg, len);
    explicit_bzero(pass, sizeof(pass));
    for (int ms = 0; ok && sm.state == SMTP_RUNNING && ms < 120000; ms += 100) {
        struct pollfd pf = { .fd = smtp_fd(&sm), .events = POLLIN };
        poll(&pf, 1, 100);
        smtp_pump(&sm);
    }
    ok = ok && sm.state == SMTP_DONE;
    if (!ok)
        fprintf(stderr, "mellagui-mail: not sent: %s\n", sm.err[0] ? sm.err : "no answer from the server");
    smtp_close(&sm);
    free(msg);
    for (int i = 0; i < natt; i++)
        free((void *)att[i].data);
    free(a);
    return ok ? 0 : 1;
}

/* The watcher is started unless it is not wanted (a test says MELLAGUI_MAIL_WATCH=0). */
static void watch_start(const struct app *a)
{
    const char *e = getenv("MELLAGUI_MAIL_WATCH");
    if ((!a->no_notify || a->card_on) && !(e && !strcmp(e, "0")))
        mw_spawn();
}

static void card_toggle(struct app *a)
{
    int r = deskcard_toggle("mail", "300x240", tr("The unread mail, on the desktop; written by mellagui-mail"));
    a->card_on = r != 0;
    a->card_checked = now_ms();                                 /* (the card needs a moment to write its pid file) */
    say(a, r == 0 ? tr("The card is off the desktop") : tr("The card is on the desktop: it lists the unread mail of the accounts whose password is remembered"));
    if (r)
        watch_start(a);
}

static void notify_toggle(struct app *a)
{
    a->no_notify = !a->no_notify;
    if (!conf_save(a)) {
        say(a, tr("The setting could not be saved"));
        return;
    }
    watch_start(a);
    bool can = false;
    struct mw_acct v[MW_ACCOUNTS];
    bool on;
    int n = watch_accounts(v, MW_ACCOUNTS, &on);
    for (int i = 0; i < n; i++)
        can |= v[i].pass_cmd[0] || access(v[i].pass_path, F_OK) == 0;
    say(a, a->no_notify ? tr("New mail notifications are off") : can ? tr("New mail notifications are on") : tr("Notifications need the password remembered (account card)"));
}

static void press_button(struct app *a, int b)
{
    switch (b) {
    case B_REFRESH:
        if (a->uni >= 0) {                                      /* (the kept lists are read again, and the other accounts are asked again) */
            for (int i = 0; i < MAXACC; i++)
                a->bdone[i] &= ~(1u << a->uni);
            uni_select(a, a->uni);
            break;
        }
        a->last_feeds = now_ms();
        feeds_refresh_all(&a->feeds);
        if (a->feed >= 0) {
            look_for_mail(a, false);
        } else if (a->phase == PH_FAILED && a->cf.host[0] && a->cf.oauth) {
            oauth_begin(a);                                     /* a new access token (the kept login, else the code) */
        } else if (a->phase == PH_FAILED && a->cf.host[0] && a->cf.pass_cmd[0]) {
            passcmd_start(a);                                   /* the password comes from its command again */
        } else if (a->phase == PH_FAILED && a->cf.host[0] && a->pass_file && pass_load(a, a->f_pass, sizeof(a->f_pass))) {
            start_connect(a);
        } else if (a->phase == PH_FAILED || a->phase == PH_NEW) {
            if (a->nacct)
                open_account_card(a, !a->cf.host[0]);
            else
                new_account_card(a);
        } else {
            look_for_mail(a, true);
        }
        break;
    case B_NEW:
        compose_open(a, 0);
        break;
    case B_REPLY:
        compose_open(a, (a->win.mods & LM_MOD_SHIFT) ? 2 : 1);
        break;
    case B_FORWARD:
        compose_open(a, 3);
        break;
    case B_DELETE:
        delete_message(a, false);
        break;
    case B_READ:
        flag_letters(a, IMAP_SEEN);
        break;
    case B_STAR:
        flag_letters(a, IMAP_FLAGGED);
        break;
    case B_BOOK:
        book_open(a);
        break;
    case B_SET:
        settings_open(a);
        break;
    case B_HELP:
        wlhelp_open(&a->help);
        a->prompt = P_HELP;
        break;
    }
    a->win.redraw = true;
}

static int folder_at(const struct app *a, const struct lay *L, double x, double y)
{
    if (x < L->fx || x >= L->fx + L->fw - 2 || y < L->y0 || y >= L->y1)
        return -1;
    for (int i = 0, nn = news_n(a); i < a->nfo + 1 + nn; i++) {
        int ry = frow_y(a, L, i);
        if (ry >= 0 && y >= ry && y < ry + FROW_H)
            return i;
    }
    return -1;
}

/* A row of the message list (index into ms; a->nms = the "Load older" row), -1 none. */
static int msg_at(struct app *a, const struct lay *L, double x, double y)
{
    if (x < L->lx || x >= L->lx + L->lw - 2 || y < L->y0 + HEAD_H || y >= L->y1)
        return -1;
    rows_build(a);
    int i = a->mtop + ((int)y - L->y0 - HEAD_H) / ROW_H;
    if (i == a->nrows && a->lo_seq > 1)
        return a->nms;
    return i >= 0 && i < a->nrows ? a->rows[i].m : -1;
}

static void load_older(struct app *a)
{
    if (a->loading || a->lo_seq <= 1)
        return;
    fetch_range(a, a->lo_seq - PAGE_MSGS, a->lo_seq - 1);
}

static bool sbar_event(struct app *a, struct wlsbar *sb, int *top, int *grab, uint32_t op, const union lm_arg *args)
{
    if (op == LM_WL_POINTER_EVT_MOTION && *grab >= 0) {
        *top = wlsbar_drag(sb, a->py, *grab);
        a->win.redraw = true;
        return true;
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1)
        *grab = -1;
    if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u == 1 && args[2].u == 272) {
        int t = 0, r = wlsbar_press(sb, a->px, a->py, &t, grab);
        if (r) {
            if (r == 2) {
                *top = t;
                *grab = -1;
            }
            a->win.redraw = true;
            return true;
        }
    }
    return false;
}

static void card_pointer(struct app *a, struct wlcard *c, int nbtn, int *hover, int *down, uint32_t op, const union lm_arg *args, int *k_out, bool *clicked)
{
    (void)args;
    int k = wlcard_button_at(c, nbtn, (int)a->px, (int)a->py);
    *k_out = k;
    *clicked = false;
    if (op != LM_WL_POINTER_EVT_BUTTON) {
        if (!wlcard_drag_motion(&a->win, c, a->px, a->py))
            *hover = k;
        return;
    }
    if (args[2].u != 272)
        return;
    if (args[3].u == 1) {
        if (k >= 0)
            *down = k;
        return;
    }
    wlcard_drag_release(&a->win);
    *clicked = *down >= 0 && *down == k;
}

static void account_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    card_rect(a, &c, 520, 500);
    a->win.redraw = true;
    if (op == LM_WL_POINTER_EVT_AXIS && a->f_tab == 2) {
        struct box b = acct_sigbox(&c);
        if (args[1].u == 0)
            wlarea_wheel(&a->f_sig, lm_fixed_to_double(args[2].f) > 0 ? 3 : -3, b.w - 16, (b.h - 12) / (LM_FONT_H + 4));
        return;
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && args[3].u == 1) {
        a->f_err[0] = 0;
        for (int t = 0; t < 3; t++)
            if (acct_has_pick(a) && in_box(acct_pick(&c), a->px, a->py)) {
                acct_pick_open(a);
                return;
            } else if (in_box(acct_tab(&c, t), a->px, a->py)) {
                a->f_tab = t;
                a->f_focus = 0;
                if (t < 2) {
                    card_auto(a);
                    wltext_end(acct_buf(a, a->f_focus, NULL));
                    card_focus_enter(a);
                }
                return;
            }
        if (a->f_tab == 2) {
            struct box b = acct_sigbox(&c);
            if (in_box(b, a->px, a->py)) {
                wlarea_click(&a->f_sig, (int)(a->px - b.x - 8), (int)(a->py - b.y - 6), b.w - 16);
                return;
            }
        }
        for (int fi = 0; fi < 5 && a->f_tab < 2; fi++) {
            static const int SHOWN[5] = { 0, 1, 2, 3, 5 };
            int f = SHOWN[fi];
            struct box b = acct_rect(a, &c, f);
            if (in_box(b, a->px, a->py)) {
                bool was = a->f_focus == f;
                a->f_focus = f;
                a->f_rm_ask = false;
                int af = af_of(a, f);
                if (a->f_tab == 0 && f == 1)
                    wltext_click_secret(a->f_pass, (int)(a->px - b.x - 8), false);
                else if (af >= 0 && !af_own(a, af) && !was && *acct_buf(a, f, NULL))
                    wltext_select_all(acct_buf(a, f, NULL));        /* (an automatic value: the first click selects it, typing replaces it) */
                else
                    wltext_click(acct_buf(a, f, NULL), (int)(a->px - b.x - 8), false);
                return;
            }
        }
        for (int s = 0; s < 3 && a->f_tab < 2; s++)
            if (in_box(acct_sec(&c, s), a->px, a->py)) {
                card_set_sec(a, s);
                return;
            }
        for (int t = 0; t <= TAG_N && a->f_tab < 2; t++)
            if (in_box(acct_tagbox(&c, t), a->px, a->py)) {
                a->f_tag = t;
                return;
            }
        if (a->f_tab < 2 && in_box(acct_check(&c), a->px, a->py)) {
            if (a->f_tab == 0)
                a->f_remember = !a->f_remember;
            else
                a->f_sent = !(a->f_sent >= 0 ? a->f_sent : sent_default(a->f_host));
            a->f_focus = 4;
            return;
        }
        if (wlcard_button_at(&c, acct_nbtn(a), (int)a->px, (int)a->py) < 0 && wlcard_drag_press(&a->win, &c, a->px, a->py))
            return;
    }
    int k;
    bool clicked;
    int hv = a->f_hover;
    card_pointer(a, &c, acct_nbtn(a), &hv, &a->f_down, op, args, &k, &clicked);
    if (op != LM_WL_POINTER_EVT_BUTTON) {
        a->f_hover = k >= 0 ? k : -1;
        for (int s = 0; s < 3; s++)
            if (in_box(acct_sec(&c, s), a->px, a->py))
                a->f_hover = 10 + s;
        for (int t = 0; t < 3; t++)
            if (in_box(acct_tab(&c, t), a->px, a->py))
                a->f_hover = 20 + t;
        if (acct_has_pick(a) && in_box(acct_pick(&c), a->px, a->py))
            a->f_hover = 23;
    }
    if (clicked) {
        int act = acct_action(a, k);
        if (act == 2) {
            account_connect(a);
        } else if (act == 0) {
            if (a->f_rm_ask)
                account_remove(a);
            else
                a->f_rm_ask = true;
        } else {
            card_close(a);
        }
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1)
        a->f_down = -1;
}

/* "Add": the address must be a whole one (a Gmail name gets its ending), then the servers are looked for. */
static void add_go(struct app *a)
{
    if (a->au.pid)
        return;
    if (a->f_outlook) {
        const char *at = strchr(a->f_user, '@');
        if (!at || at == a->f_user || !strchr(at, '.')) {
            a->f_focus = 0;
            snprintf(a->f_err, sizeof(a->f_err), tr("Type your whole e-mail address"));
            return;
        }
        wltext_end(a->f_user);
        wltext_end(a->f_pass);
        if (!oauth_valid_client(a->f_pass)) {
            a->f_focus = 1;
            snprintf(a->f_err, sizeof(a->f_err), tr("Paste the Application (client) ID of your app at Microsoft (letters, digits and -)"));
            return;
        }
        const char *th = getenv("MELLAGUI_MAIL_OUTLOOK_TEST");         /* "imaphost:port,smtphost:port": plain, for the tests */
        if (th && strchr(th, ',')) {
            snprintf(a->f_host, sizeof(a->f_host), "%.*s", (int)strcspn(th, ","), th);
            snprintf(a->f_shost, sizeof(a->f_shost), "%.200s", strchr(th, ',') + 1);
            a->f_sec = a->f_ssec = IMAP_PLAIN;
        } else {
            snprintf(a->f_host, sizeof(a->f_host), "outlook.office365.com:993");
            a->f_sec = IMAP_SSL;
            snprintf(a->f_shost, sizeof(a->f_shost), "smtp.office365.com:587");
            a->f_ssec = IMAP_STARTTLS;
        }
        account_connect(a);
        return;
    }
    if (a->f_google) {
        if (a->f_user[0] && !strchr(a->f_user, '@') && strlen(a->f_user) + 11 < sizeof(a->f_user))
            strcat(a->f_user, "@gmail.com");
        const char *at = strchr(a->f_user, '@');
        if (!at || at == a->f_user || !strchr(at, '.')) {
            a->f_focus = 0;
            snprintf(a->f_err, sizeof(a->f_err), tr("Type your whole e-mail address"));
            return;
        }
        wltext_end(a->f_user);
        wltext_end(a->f_pass);
        char id[96] = "", sec[100] = "";
        if (sscanf(a->f_pass, "%95s %99s", id, sec) != 2 || !oauth_valid_client(id)) {
            a->f_focus = 1;
            snprintf(a->f_err, sizeof(a->f_err), tr("Paste the client ID and the client secret of your app at Google, with a space between"));
            return;
        }
        snprintf(a->f_pass, sizeof(a->f_pass), "%s %s", id, sec);
        const char *th = getenv("MELLAGUI_MAIL_OUTLOOK_TEST");
        if (th && strchr(th, ',')) {
            snprintf(a->f_host, sizeof(a->f_host), "%.*s", (int)strcspn(th, ","), th);
            snprintf(a->f_shost, sizeof(a->f_shost), "%.200s", strchr(th, ',') + 1);
            a->f_sec = a->f_ssec = IMAP_PLAIN;
        } else {
            snprintf(a->f_host, sizeof(a->f_host), "imap.gmail.com:993");
            a->f_sec = IMAP_SSL;
            snprintf(a->f_shost, sizeof(a->f_shost), "smtp.gmail.com:587");
            a->f_ssec = IMAP_STARTTLS;
        }
        account_connect(a);
        return;
    }
    if (a->f_gmail && a->f_user[0] && !strchr(a->f_user, '@') && strlen(a->f_user) + 11 < sizeof(a->f_user))
        strcat(a->f_user, "@gmail.com");
    const char *at = strchr(a->f_user, '@');
    if (!at || at == a->f_user || !strchr(at, '.')) {
        a->f_focus = 0;
        snprintf(a->f_err, sizeof(a->f_err), tr("Type your whole e-mail address"));
        return;
    }
    wltext_end(a->f_user);
    a->f_host[0] = 0;                                           /* (this card always looks) */
    account_connect(a);
}

static void add_by_hand(struct app *a)
{
    mailauto_cancel(&a->au);
    a->f_err[0] = 0;
    a->f_tab = 0;
    a->f_focus = a->f_user[0] ? 2 : 0;
    a->prompt = P_ACCOUNT;
}

static void add_provider(struct app *a, int which)
{
    mailauto_cancel(&a->au);
    a->f_gmail = which == 0;
    a->f_outlook = which == 2;
    a->f_google = which == 3;
    a->f_err[0] = 0;
    a->f_focus = 0;
}

static void add_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    card_rect(a, &c, ADD_W, ADD_H);
    a->win.redraw = true;
    if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && args[3].u == 1) {
        for (int k = 0; k < 4; k++)
            if (in_box(add_prov(&c, k), a->px, a->py)) {
                add_provider(a, k);
                return;
            }
        for (int k = 0; k < 2; k++) {
            struct box b = add_field(&c, k);
            if (in_box(b, a->px, a->py)) {
                a->f_focus = k;
                if (k)
                    wltext_click_secret(a->f_pass, (int)(a->px - b.x - 8), false);
                else
                    wltext_click(a->f_user, (int)(a->px - b.x - 8), false);
                return;
            }
        }
        if (in_box(add_check(&c), a->px, a->py)) {
            a->f_remember = !a->f_remember;
            a->f_focus = 2;
            return;
        }
        if (a->klink.w && in_box(a->klink, a->px, a->py)) {
            open_link(a, "https://" APP_PASSWORDS);
            a->win.redraw = true;
            return;
        }
        if (wlcard_button_at(&c, 3, (int)a->px, (int)a->py) < 0 && wlcard_drag_press(&a->win, &c, a->px, a->py))
            return;
    }
    int k;
    bool clicked;
    int hv = a->f_hover;
    card_pointer(a, &c, 3, &hv, &a->f_down, op, args, &k, &clicked);
    if (op != LM_WL_POINTER_EVT_BUTTON) {
        a->f_hover = k >= 0 ? k : -1;
        if (a->klink.w && in_box(a->klink, a->px, a->py))
            a->f_hover = 30;
        for (int p = 0; p < 3; p++)
            if (in_box(add_prov(&c, p), a->px, a->py))
                a->f_hover = 20 + p;
    }
    if (clicked) {
        if (k == 2) {
            add_go(a);
        } else if (k == 0) {
            add_by_hand(a);
        } else {
            mailauto_cancel(&a->au);
            a->prompt = P_NONE;
        }
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1)
        a->f_down = -1;
}

static void add_key(struct app *a, uint32_t ks)
{
    if (ks == LM_KS_Escape) {
        mailauto_cancel(&a->au);
        a->prompt = P_NONE;
        return;
    }
    if (a->au.pid)
        return;                                                 /* (the looking: only Escape) */
    a->f_err[0] = 0;
    if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
        add_go(a);
    else if (ks == LM_KS_Page_Up || ks == LM_KS_Page_Down)
        add_provider(a, a->f_gmail ? 1 : 0);
    else if (ks == LM_KS_Tab || ks == LM_KS_Down)
        a->f_focus = (a->f_focus + 1) % 3;
    else if (ks == LM_KS_Up)
        a->f_focus = (a->f_focus + 2) % 3;
    else if (a->f_focus == 2) {
        if (ks == ' ')
            a->f_remember = !a->f_remember;
    } else if (a->f_focus == 0) {
        wltext_edit(&a->clip, a->f_user, sizeof(a->f_user), ks, a->win.mods);
    } else {
        wltext_edit(&a->clip, a->f_pass, sizeof(a->f_pass), ks, a->win.mods);
    }
}

static void settings_switch(struct app *a, int k)
{
    if (k == ST_NOTIFY) {
        notify_toggle(a);
    } else if (k == ST_CARD) {
        card_toggle(a);
    } else if (k == ST_THREADS) {
        threads_toggle(a);
    } else if (k == ST_DARK) {
        a->dark_pages = !a->dark_pages;
        if (!conf_save(a))
            say(a, tr("The setting could not be saved"));
    } else if (k == ST_SENDER) {                                /* the open one, then each account, round */
        int d = send_default(a) + 1;
        if (d >= a->nacct)
            a->send_from[0] = 0;
        else
            snprintf(a->send_from, sizeof(a->send_from), "%s", a->accts[d].acct);
        if (!conf_save(a))
            say(a, tr("The setting could not be saved"));
    } else if (k == ST_START) {                                 /* the last one used, then each account, round */
        int d = -1;
        for (int i = 0; a->start_with[0] && i < a->nacct; i++)
            if (!strcmp(a->accts[i].acct, a->start_with))
                d = i;
        if (++d >= a->nacct)
            a->start_with[0] = 0;
        else
            snprintf(a->start_with, sizeof(a->start_with), "%s", a->accts[d].acct);
        if (!conf_save(a))
            say(a, tr("The setting could not be saved"));
    } else if (k == ST_SEEN) {                                  /* at once, 3 s, 10 s, by hand, round */
        a->mark_read = a->mark_read < 0 ? 0 : !a->mark_read ? 3 : a->mark_read < 10 ? 10 : -1;
        a->read_uid = 0;
        if (!conf_save(a))
            say(a, tr("The setting could not be saved"));
    } else if (a->nacct) {
        a->cf.no_cache = !a->cf.no_cache;
        if (!conf_save(a)) {
            say(a, tr("The setting could not be saved"));
            return;
        }
        if (a->cf.no_cache) {
            char key[500];
            cache_key(&a->cf, key, sizeof(key));
            mc_forget(key);
        } else {
            cache_save(a);
        }
        say(a, a->cf.no_cache ? tr("Nothing of this account's mail is kept on this computer") : tr("The lists and letters read are kept on this computer"));
    }
    a->win.redraw = true;
}

static void settings_act(struct app *a, int k)
{
    a->prompt = P_NONE;
    if (k == 2) {
        if (a->nacct && a->phase == PH_ONLINE)
            rules_open(a);
    } else if (k == 0) {
        new_account_card(a);
    } else if (k == 1) {
        if (a->nacct)                                           /* the one in use; another is chosen on the card */
            open_account_card(a, true);
        else
            new_account_card(a);
    }
    a->win.redraw = true;
}

/* What the pointer is over: a switch (its number), a sender's x (10 + the line), -1. */
static int settings_at(const struct app *a, const struct sgeo *g)
{
    for (int k = 0; k < ST_N; k++)
        if (in_box(g->sw[k], a->px, a->py))
            return k;
    int wide = g->list.w - (a->st_nwho > g->vis ? wlsbar_w() + 4 : 0);
    int line = a->py >= g->list.y ? (int)(a->py - g->list.y) / ST_ROW : -1;
    if (line >= 0 && line < g->vis && a->st_top + line < a->st_nwho && a->px >= g->list.x + wide - 22 && a->px < g->list.x + wide - 2)
        return 10 + line;
    return -1;
}

static void settings_scroll(struct app *a, int top)
{
    struct sgeo g;
    settings_geo(a, &g);
    a->st_top = LM_CLAMP(top, 0, LM_MAX(a->st_nwho - g.vis, 0));
    a->win.redraw = true;
}

static void move_cancel(struct app *a, int k)
{
    (void)k;
    a->prompt = P_NONE;
    a->win.redraw = true;
}

static void move_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct mgeo g;
    move_geo(a, &g);
    struct wlsbar sb;
    move_bar(a, &g, &sb);
    a->win.redraw = true;
    int rw = g.list.w - (wlsbar_on(&sb) ? wlsbar_w() + 4 : 0);
    int row = in_box((struct box){ g.list.x, g.list.y, rw, g.vis * FROW_H }, a->px, a->py) ? a->mv_top + (int)(a->py - g.list.y) / FROW_H : -1;
    if (row >= g.n)
        row = -1;
    if (op == LM_WL_POINTER_EVT_AXIS) {
        double v = lm_fixed_to_double(args[2].f);
        a->mv_top = LM_CLAMP(a->mv_top + (v > 0 ? 2 : v < 0 ? -2 : 0), 0, LM_MAX(g.n - g.vis, 0));
        return;
    }
    if (op == LM_WL_POINTER_EVT_MOTION) {
        a->mv_hover = row;
        if (a->mv_held)
            a->mv_top = wlsbar_drag(&sb, a->py, a->mv_grab);
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272) {
        if (args[3].u != 1) {
            a->mv_held = false;
        } else {
            int top = a->mv_top, hit = wlsbar_press(&sb, a->px, a->py, &top, &a->mv_grab);
            if (hit) {
                a->mv_held = hit == 1;
                a->mv_top = top;
                return;
            }
            if (row >= 0) {
                move_choose(a, row);
                return;
            }
        }
    }
    simple_card_pointer(a, op, args, MV_W, MV_H, 1, &a->mv_bhover, &a->mv_bdown, move_cancel);
}

static void simple_card_pointer(struct app *a, uint32_t op, const union lm_arg *args, int w, int h, int nbtn, int *hover, int *down, void (*act)(struct app *, int))
{
    struct wlcard c;
    card_rect(a, &c, w, h);
    a->win.redraw = true;
    if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && args[3].u == 1 && wlcard_button_at(&c, nbtn, (int)a->px, (int)a->py) < 0 &&
        wlcard_drag_press(&a->win, &c, a->px, a->py))
        return;
    int k;
    bool clicked;
    card_pointer(a, &c, nbtn, hover, down, op, args, &k, &clicked);
    if (clicked)
        act(a, k);
    if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1)
        *down = -1;
}

static void confirm_act(struct app *a, int k)
{
    a->prompt = P_NONE;
    if (k == 1 && a->ask_empty)
        empty_trash(a);
    else if (k == 1)
        delete_message(a, true);
    a->ask_empty = false;
}

static void picker_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct pgeo g;
    pick_geo(a, &g);
    a->win.redraw = true;
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u == 0)
            wlpicker_wheel(&a->pk, lm_fixed_to_double(args[2].f) > 0 ? 1 : -1);
        return;
    }
    if (op == LM_WL_POINTER_EVT_MOTION) {
        if (wlcard_drag_motion(&a->win, &g.c, a->px, a->py))
            return;
        wlpicker_motion(&a->pk, pick_base(), a->pick_path, g.ly, g.rows, a->py);
        a->c_hover = wlcard_button_at(&g.c, 2, (int)a->px, (int)a->py);
        return;
    }
    if (args[2].u != 272)
        return;
    int k = wlcard_button_at(&g.c, 2, (int)a->px, (int)a->py);
    if (args[3].u != 1) {
        wlpicker_release(&a->pk);
        wlcard_drag_release(&a->win);
        int was = a->c_down;
        a->c_down = -1;
        if (was >= 0 && was == k) {
            if (k == 0)
                a->c_pick = false;
            else
                pick_take(a);
        }
        return;
    }
    if (k >= 0) {
        a->c_down = k;
    } else if (in_box(g.field, a->px, a->py)) {
        wltext_click(a->pick_path, (int)(a->px - g.field.x - 8), false);
    } else if ((a->win.mods & (LM_MOD_CTRL | LM_MOD_SHIFT)) && wlpicker_inside(g.field.x, g.ly, g.field.w, g.rows, a->px, a->py)) {
        wlpicker_mark_click(&a->pk, pick_base(), a->pick_path, g.field.x, g.ly, g.field.w, g.rows, a->px, a->py, (a->win.mods & LM_MOD_SHIFT) != 0);
    } else if (wlpicker_press(&a->pk, pick_base(), a->pick_path, sizeof(a->pick_path), g.field.x, g.ly, g.field.w, g.rows, a->px, a->py, args[1].u,
                              (uint32_t)lm_metrics.double_click_ms) == WLPICKER_OPEN) {
        pick_take(a);
    } else {
        wlcard_drag_press(&a->win, &g.c, a->px, a->py);
    }
}

static void picker_key(struct app *a, uint32_t ks)
{
    struct pgeo g;
    pick_geo(a, &g);
    if (ks == LM_KS_Escape) {
        a->c_pick = false;
        return;
    }
    if (wlpicker_multi_key(&a->pk, pick_base(), a->pick_path, g.rows, ks, a->win.mods) != WLPICKER_NOTHING)
        return;                                                         /* (Shift+Up / Down, Ctrl+A: files are marked) */
    int r = wlpicker_key(&a->pk, pick_base(), a->pick_path, sizeof(a->pick_path), g.rows, ks);
    if (r == WLPICKER_OPEN || (r == WLPICKER_NOTHING && (ks == LM_KS_Return || ks == LM_KS_KP_Enter))) {
        pick_take(a);
    } else if (r == WLPICKER_NOTHING) {
        char was[sizeof(a->pick_path)];
        memcpy(was, a->pick_path, sizeof(was));
        wltext_edit(&a->clip, a->pick_path, sizeof(a->pick_path), ks, a->win.mods);
        if (strcmp(was, a->pick_path))                                  /* (not for Ctrl or Shift alone: the chosen row stays) */
            wlpicker_typed(&a->pk);
    }
}

static void link_open(struct app *a)
{
    snprintf(a->c_url, sizeof(a->c_url), "%s", me_link_now(&a->ed));
    wltext_end(a->c_url);
    a->c_link = true;
}

static void link_apply(struct app *a)
{
    if (!me_link(&a->ed, a->c_url) && a->c_url[0]) {
        snprintf(a->c_err, sizeof(a->c_err), tr("That is not an address a link can have (web or e-mail)"));
    } else {
        a->c_dirty = true;
    }
    a->c_link = false;
    a->c_focus = 3;
}

/* ---- ready texts: the file mail-templates ("@@ name" on a line, then the text), put in the message at the caret ---- */

#define TPL_MAX 8
struct tpl {
    char name[48];
    char *text;
};

static bool tpl_path(const struct app *a, char *out, size_t n)
{
    snprintf(out, n, "%s", a->conf_path);
    char *sl = strrchr(out, '/');
    if (!sl)
        return false;
    snprintf(sl + 1, n - (size_t)(sl + 1 - out), "mail-templates");
    return true;
}

static void tpl_free(struct tpl *v, int n)
{
    for (int i = 0; i < n; i++)
        free(v[i].text);
}

static int tpl_load(const struct app *a, struct tpl *v)
{
    char path[PATH_MAX];
    FILE *f = tpl_path(a, path, sizeof(path)) ? fopen(path, "re") : NULL;
    int n = 0;
    char line[2000];
    size_t cap = 0, len = 0;
    while (f && fgets(line, sizeof(line), f)) {
        if (!strncmp(line, "@@ ", 3)) {
            if (n >= TPL_MAX)
                break;
            snprintf(v[n].name, sizeof(v[n].name), "%.47s", line + 3);
            v[n].name[strcspn(v[n].name, "\r\n")] = 0;
            v[n].text = calloc(1, 1);
            cap = 1;
            len = 0;
            n++;
        } else if (n && v[n - 1].text) {
            size_t l = strlen(line);
            if (len + l + 1 > cap) {
                cap = (len + l + 1) * 2;
                char *t = realloc(v[n - 1].text, cap);
                if (!t)
                    break;
                v[n - 1].text = t;
            }
            memcpy(v[n - 1].text + len, line, l + 1);
            len += l;
        }
    }
    if (f)
        fclose(f);
    for (int i = 0; i < n; i++)                                 /* (the line break that ends the text is not part of it) */
        if (v[i].text) {
            size_t l = strlen(v[i].text);
            while (l && (v[i].text[l - 1] == '\n' || v[i].text[l - 1] == '\r'))
                v[i].text[--l] = 0;
        }
    return n;
}

static void tpl_save(const struct app *a, const struct tpl *v, int n)
{
    char path[PATH_MAX], tmp[PATH_MAX + 8];
    if (!tpl_path(a, path, sizeof(path)))
        return;
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    FILE *f = fd < 0 ? NULL : fdopen(fd, "w");
    if (!f) {
        if (fd >= 0)
            close(fd);
        return;
    }
    for (int i = 0; i < n; i++)
        fprintf(f, "@@ %s\n%s\n", v[i].name, v[i].text ? v[i].text : "");
    if (fclose(f) != 0 || rename(tmp, path) != 0)
        unlink(tmp);
}

/* the text of the template typed into the editor, character by character (as if it were typed) */
static void tpl_insert(struct app *a, const char *t)
{
    for (const unsigned char *p = (const unsigned char *)t; *p;) {
        uint32_t cp = *p++;
        if (cp >= 0xc0) {
            int more = cp >= 0xf0 ? 3 : cp >= 0xe0 ? 2 : 1;
            cp &= 0x3f >> more;
            while (more-- && (*p & 0xc0) == 0x80)
                cp = cp << 6 | (*p++ & 0x3f);
        }
        uint32_t ks = cp == '\n' ? LM_KS_Return : cp < 0x100 ? cp : 0x01000000u + cp;
        if (cp == '\r')
            continue;
        me_key(&a->ed, &a->clip, ks, 0);
    }
    a->c_dirty = true;
}

static void template_menu(struct app *a)
{
    struct tpl v[TPL_MAX];
    memset(v, 0, sizeof(v));
    int n = tpl_load(a, v);
    char menu[800] = "";
    for (int i = 0; i < n; i++)
        snprintf(menu + strlen(menu), sizeof(menu) - strlen(menu), "%.*s\n", 47, v[i].name);
    snprintf(menu + strlen(menu), sizeof(menu) - strlen(menu), tr("Keep this text as a template\n%sForget a template..."), n ? "" : "~");
    tpl_free(v, n);
    a->tpl_n = n;
    a->m_dir = 7;
    a->m_buf = NULL;
    a->m_area = NULL;
    a->m_body = a->m_row = false;
    wlwin_menu(&a->win, menu);
    a->win.redraw = true;
}

/* index: the entry of the menu (m_dir 7: the templates, then "keep", then "forget"; m_dir 8: the one to forget) */
static void template_event(struct app *a, int index)
{
    struct tpl v[TPL_MAX + 1];
    memset(v, 0, sizeof(v));
    int n = tpl_load(a, v);
    if (a->m_dir == 8) {
        if (index < n) {
            free(v[index].text);
            memmove(&v[index], &v[index + 1], sizeof(v[0]) * (size_t)(n - index));
            tpl_save(a, v, n - 1);
            say(a, tr("The template is forgotten"));
            n--;
        }
    } else if (index < n) {
        if (!a->c_src && v[index].text)
            tpl_insert(a, v[index].text);
    } else if (index == n) {                                    /* keep: named by its first line */
        char *body = a->c_src ? NULL : me_text(&a->ed, false);
        if (!body || !body[strspn(body, " \t\r\n")]) {
            say(a, tr("Type the text first"));
        } else {
            char name[48];
            const char *s = body + strspn(body, " \t\r\n");
            snprintf(name, sizeof(name), "%.*s", (int)LM_MIN(strcspn(s, "\r\n"), 30), s);
            int at = -1;
            for (int i = 0; i < n; i++)
                if (!strcmp(v[i].name, name))
                    at = i;
            if (at < 0 && n >= TPL_MAX) {
                say(a, tr("There are %d templates already: forget one first"), TPL_MAX);
            } else {
                if (at < 0)
                    at = n++;
                else
                    free(v[at].text);
                snprintf(v[at].name, sizeof(v[at].name), "%s", name);
                v[at].text = body;
                body = NULL;
                tpl_save(a, v, n);
                say(a, tr("Kept as a template: %s"), name);
            }
        }
        free(body);
    } else if (index == n + 1 && n) {                           /* forget: which one */
        char menu[800] = "";
        for (int i = 0; i < n; i++)
            snprintf(menu + strlen(menu), sizeof(menu) - strlen(menu), "%s%.*s", i ? "\n" : "", 47, v[i].name);
        tpl_free(v, n);
        a->m_dir = 8;
        a->m_buf = NULL;
        a->m_area = NULL;
        wlwin_menu(&a->win, menu);
        a->win.redraw = true;
        return;
    }
    tpl_free(v, n);
    a->m_dir = 0;
    a->win.redraw = true;
}

/* "Plain text" on and off. On: the looks go (asked first), the pictures of the words become attached files, a quoted letter becomes words. */
static void plain_toggle(struct app *a)
{
    bool looks = !a->c_plain && (me_formatted(&a->ed) || a->c_orig);
    if (looks && !a->c_plain_ask) {
        a->c_plain_ask = true;
        snprintf(a->c_err, sizeof(a->c_err), tr("The formatting goes, and pictures become attachments. Press \"Plain text\" again."));
        return;
    }
    a->c_plain_ask = false;
    if (looks) {
        const struct me_img *g[ME_MAX_IMG];
        int ni = me_used_images(&a->ed, g, ME_MAX_IMG);
        for (int i = 0; i < ni; i++) {
            uint8_t *d = malloc(g[i]->len + 1);
            if (d)
                memcpy(d, g[i]->data, g[i]->len);
            if (!d || !compose_add(a, g[i]->name, g[i]->type, d, g[i]->len))
                return;                                         /* (no room for it: nothing is changed, the reason is on the card) */
        }
        char *t = me_text(&a->ed, true);
        if (!t) {
            snprintf(a->c_err, sizeof(a->c_err), tr("Not enough memory"));
            return;
        }
        me_set_text(&a->ed, t);
        free(t);
        if (a->c_orig)
            orig_to_words(a);
        a->c_dirty = true;
    }
    a->c_plain = !a->c_plain;
    a->c_colors = false;
    a->plain_text = a->c_plain;
    if (a->nacct)
        conf_save(a);
}

static void tool_press(struct app *a, int t)
{
    a->c_focus = 3;
    a->c_esc = false;
    a->c_err[0] = 0;
    a->c_link = false;
    bool changed = a->ed.cur != a->ed.anchor;
    if (!tool_shown(a, t) && !(t <= T_UNDER && !a->c_src && !a->c_plain))     /* (the shortcuts come here too) */
        return;
    if (t != T_PLAIN)
        a->c_plain_ask = false;
    switch (t) {
    case T_PLAIN: plain_toggle(a); return;
    case T_SOURCE: src_toggle(a); break;
    case T_REMIND: a->c_remind = (a->c_remind + 1) % 4; break;
    case T_TEMPLATE: template_menu(a); break;
    case T_BOLD: case T_ITALIC:
        if (me_in_table(&a->ed)) {                              /* in a cell: the cell's looks */
            me_cell_format(&a->ed, t == T_BOLD ? ME_CELL_BOLD : ME_CELL_ITALIC);
            changed = true;
            break;
        }
        me_style(&a->ed, 1 << t);
        break;
    case T_UNDER: me_style(&a->ed, 1 << t); break;
    case T_TITLE: me_para(&a->ed, ME_P_HEADING); changed = true; break;
    case T_LIST: me_para(&a->ed, ME_P_BULLET); changed = true; break;
    case T_NUMBER: me_para(&a->ed, ME_P_NUMBER); changed = true; break;
    case T_QUOTE: me_para(&a->ed, ME_P_QUOTE); changed = true; break;
    case T_LINK: link_open(a); return;
    case T_PICTURE:
        pick_open(a);
        a->c_pic = a->c_pick;
        return;
    case T_UNDO: me_undo(&a->ed); changed = true; break;
    case T_REDO: me_redo(&a->ed); changed = true; break;
    case T_SIZE: me_image_size(&a->ed); changed = true; break;
    case T_SMALLER: me_text_size(&a->ed, -1); break;
    case T_LARGER: me_text_size(&a->ed, 1); break;
    case T_COLOR: a->c_colors = !a->c_colors; return;
    case T_ALIGN:
        if (me_in_table(&a->ed))
            me_cell_format(&a->ed, ME_CELL_ALIGN);
        else
            me_align(&a->ed);
        changed = true;
        break;
    case T_SHADE: me_cell_format(&a->ed, ME_CELL_SHADE); changed = true; break;
    case T_FONT: me_font(&a->ed); break;
    case T_TABLE: me_insert_table(&a->ed); changed = true; break;
    case T_ROWADD: me_table_change(&a->ed, 1, 0); changed = true; break;
    case T_ROWDEL: me_table_change(&a->ed, -1, 0); changed = true; break;
    case T_COLADD: me_table_change(&a->ed, 0, 1); changed = true; break;
    case T_COLDEL: me_table_change(&a->ed, 0, -1); changed = true; break;
    }
    a->c_dirty |= changed;
}

static void book_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct bgeo g;
    book_geo(a, &g);
    a->win.redraw = true;
    if (a->b_pick) {
        struct bpick p;
        book_pick_geo(&g, &p);
        if (op == LM_WL_POINTER_EVT_AXIS) {
            if (args[1].u == 0)
                wlpicker_wheel(&a->pk, lm_fixed_to_double(args[2].f) > 0 ? 1 : -1);
        } else if (op == LM_WL_POINTER_EVT_MOTION) {
            wlpicker_motion(&a->pk, pick_base(), a->b_path, p.ly, p.rows, a->py);
        } else if (args[2].u == 272 && args[3].u != 1) {
            wlpicker_release(&a->pk);
        } else if (args[2].u == 272) {
            if (wlpicker_press(&a->pk, pick_base(), a->b_path, sizeof(a->b_path), p.field.x, p.ly, p.field.w, p.rows, a->px, a->py, args[1].u,
                               (uint32_t)lm_metrics.double_click_ms) == WLPICKER_OPEN)
                book_take(a);
        }
        return;
    }
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u == 0 && in_box(g.f[MB_NOTE], a->px, a->py))
            wlarea_wheel(&a->b_note, lm_fixed_to_double(args[2].f) > 0 ? 2 : -2, note_text(&g).w, note_text(&g).h / NOTE_LH);
        else if (args[1].u == 0)
            a->b_top = LM_CLAMP(a->b_top + (lm_fixed_to_double(args[2].f) > 0 ? 2 : -2), 0, LM_MAX(a->book.n - g.vis, 0));
        return;
    }
    struct wlsbar ns = note_bar(a, &g);
    if (sbar_event(a, &ns, &a->b_note.top, &a->b_ngrab, op, args))
        return;
    struct wlsbar sb = book_bar(a, &g);
    if (sbar_event(a, &sb, &a->b_top, &a->b_grab, op, args))
        return;
    if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && args[3].u == 1) {
        a->b_msg[0] = 0;
        if (in_box(g.list, a->px, a->py)) {
            int i = a->b_top + ((int)a->py - g.list.y - 2) / BOOK_ROW;
            if (i < a->book.n)
                book_pick_row(a, i);
            return;
        }
        for (int k = 0; k < MB_FIELDS; k++) {
            struct box b = g.f[k];
            if (in_box(b, a->px, a->py)) {
                a->b_focus = k;
                if (k == MB_NOTE) {
                    struct box t = note_text(&g);
                    wlarea_click(&a->b_note, (int)a->px - t.x, (int)a->py - t.y, t.w);
                    return;
                }
                size_t n;
                wltext_click(mb_field(&a->b_e, k, &n), (int)(a->px - b.x - 8), false);
                return;
            }
        }
        if (wlcard_button_at(&g.c, 5, (int)a->px, (int)a->py) < 0 && wlcard_drag_press(&a->win, &g.c, a->px, a->py))
            return;
    }
    int k;
    bool clicked;
    card_pointer(a, &g.c, 5, &a->b_hover, &a->b_down, op, args, &k, &clicked);
    if (clicked)
        book_act(a, k);
    if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1)
        a->b_down = -1;
}

static void compose_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    if (a->c_pick)
        return picker_pointer(a, op, args);
    struct cgeo g;
    compose_geo(a, &g);
    a->win.redraw = true;
    if (C_ADDR(a->c_focus) && a->ac_n) {                            /* the completion lies over the fields under it */
        for (int k = 0; k < a->ac_n; k++)
            if (in_box(ac_box(&g, a->c_focus, k), a->px, a->py)) {
                if (op == LM_WL_POINTER_EVT_MOTION)
                    a->ac_sel = k;
                else if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && args[3].u == 1)
                    ac_accept(a, k);
                return;
            }
    }
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u == 0) {
            if (a->c_src)
                wlarea_wheel(&a->c_srca, lm_fixed_to_double(args[2].f) > 0 ? 3 : -3, g.text.w - 8, (g.text.h - 4) / (LM_FONT_H + 4));
            else
                me_scroll(&a->ed, lm_fixed_to_double(args[2].f) > 0 ? 60 : -60);
        }
        return;
    }
    if (a->e_drag) {                                            /* a selection follows the pointer */
        if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && args[3].u != 1)
            a->e_drag = false;
        else if (op == LM_WL_POINTER_EVT_MOTION)
            if (!a->c_src)
                me_drag(&a->ed, (int)(a->px - g.text.x), (int)(a->py - g.text.y));
        return;
    }
    struct wlsbar sb = a->c_src ? (struct wlsbar){ g.body.x + g.body.w - wlsbar_w() - 3, g.body.y + 3, wlsbar_w(), g.body.h - 6, wlarea_lines(&a->c_srca, g.text.w - 8), LM_MAX(1, (g.text.h - 4) / (LM_FONT_H + 4)), a->c_srca.top }
                                : (struct wlsbar){ g.body.x + g.body.w - wlsbar_w() - 3, g.body.y + 3, wlsbar_w(), g.body.h - 6, me_height(&a->ed), g.text.h, a->ed.top };
    if (sbar_event(a, &sb, a->c_src ? &a->c_srca.top : &a->ed.top, &a->c_grab, op, args))
        return;
    a->c_tool = -1;
    for (int i = 0; i < T_COUNT; i++)
        if (g.tool[i].w && in_box(g.tool[i], a->px, a->py))
            a->c_tool = i;
    bool press = op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && args[3].u == 1;
    if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && args[3].u != 1 && a->c_tdown >= 0) {
        int t = a->c_tdown;                                     /* (on the release: a card that this opens must not get it) */
        a->c_tdown = -1;
        if (t == a->c_tool && !a->sending && !a->saving)
            tool_press(a, t);
        return;
    }
    if (press && !a->sending && !a->saving) {
        if (g.from.w && in_box(g.from, a->px, a->py)) {         /* the accounts, the ones that cannot send yet greyed */
            char menu[1400] = "";
            for (int i = 0; i < a->nacct; i++)
                snprintf(menu + strlen(menu), sizeof(menu) - strlen(menu), "%s%s%.60s%s", i ? "\n" : "", sender_ok(a, i) ? "" : "~", a->accts[i].acct, sender_ok(a, i) ? "" : tr(" (open it once)"));
            a->m_dir = 4;
            a->m_buf = NULL;
            a->m_area = NULL;
            a->m_body = a->m_row = false;
            wlwin_menu(&a->win, menu);
            return;
        }
        for (int k = 0; g.swatch.w && k < ME_NCOLORS; k++)
            if (in_box(swatch_box(&g, k), a->px, a->py)) {
                a->c_dirty |= a->ed.cur != a->ed.anchor;
                me_color(&a->ed, k);
                a->c_colors = false;
                a->c_focus = 3;
                return;
            }
        if (a->c_tool >= 0) {
            a->c_tdown = a->c_tool;
            return;
        }
        if (a->c_link && in_box(link_box(&g), a->px, a->py)) {
            wltext_click(a->c_url, (int)(a->px - link_box(&g).x - 8), false);
            return;
        }
        if (g.orig.w && in_box(g.orig, a->px, a->py) && a->px >= g.orig.x + g.orig.w - 140) {
            orig_to_words(a);
            return;
        }
        for (int i = 0; i < a->c_natt; i++) {
            struct box b = catt_box(&g, i);
            if (in_box(b, a->px, a->py) && a->px >= b.x + b.w - 26) {
                free(a->c_att[i].data);
                memmove(&a->c_att[i], &a->c_att[i + 1], sizeof(a->c_att[0]) * (size_t)(a->c_natt - i - 1));
                a->c_natt--;
                a->c_dirty = true;
                return;
            }
        }
        if (g.bcc_chip.w && in_box(g.bcc_chip, a->px, a->py)) {
            a->c_bcc_on = true;
            a->c_focus = 4;
            a->ac_off = true;
            a->ac_n = 0;
            return;
        }
        for (int k = 0; k < 5; k++)
            if (g.f[k].w && in_box(g.f[k], a->px, a->py)) {
                a->c_focus = k;
                a->ac_off = true;
                a->ac_n = 0;
                wltext_click(c_buf(a, k), (int)(a->px - g.f[k].x - 8), false);
                return;
            }
        if (in_box(g.body, a->px, a->py)) {
            a->c_focus = 3;
            a->c_link = false;
            uint32_t ms = args[1].u;
            bool again = ms - a->e_click_ms < 400 && fabs(a->px - a->e_cx) < 5 && fabs(a->py - a->e_cy) < 5;
            a->e_clicks = again ? a->e_clicks + 1 : 1;
            a->e_click_ms = ms;
            a->e_cx = a->px;
            a->e_cy = a->py;
            if (a->c_src) {
                wlarea_click(&a->c_srca, (int)(a->px - g.text.x - 4), (int)(a->py - g.text.y - 2), g.text.w - 8);
                return;
            }
            me_click(&a->ed, (int)(a->px - g.text.x), (int)(a->py - g.text.y), (a->win.mods & LM_MOD_SHIFT) != 0, a->e_clicks);
            a->e_drag = a->e_clicks == 1;
            return;
        }
    }
    if (press && wlcard_button_at(&g.c, 4, (int)a->px, (int)a->py) < 0 && wlcard_drag_press(&a->win, &g.c, a->px, a->py))
        return;
    int k;
    bool clicked;
    int hv = a->c_hover;
    card_pointer(a, &g.c, 4, &hv, &a->c_down, op, args, &k, &clicked);
    if (op != LM_WL_POINTER_EVT_BUTTON)
        a->c_hover = k;
    if (clicked) {
        if (k == 0)
            pick_open(a);
        else if (k == 1)
            compose_save_draft(a);
        else if (k == 2)
            compose_cancel(a);
        else
            compose_send(a);
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1)
        a->c_down = -1;
}

static void help_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    help_rect(a, &c);
    a->win.redraw = true;
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u == 0)
            wlhelp_scroll(&a->help, &c, lm_fixed_to_double(args[2].f) > 0 ? WLHELP_LH * 3 : -WLHELP_LH * 3);
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON) {
        if (wlcard_drag_motion(&a->win, &c, a->px, a->py))
            return;
        wlhelp_motion(&a->help, &c, a->px, a->py);
        a->help_hover = wlcard_button_at(&c, 1, (int)a->px, (int)a->py);
        return;
    }
    if (args[2].u != 272)
        return;
    int k = wlcard_button_at(&c, 1, (int)a->px, (int)a->py);
    if (args[3].u == 1) {
        if (k >= 0)
            a->help_down = k;
        else if (!wlcard_drag_press(&a->win, &c, a->px, a->py) && !wlhelp_press(&a->help, &c, a->px, a->py) && !wlcard_has(&c, (int)a->px, (int)a->py))
            a->prompt = P_NONE;
        return;
    }
    wlcard_drag_release(&a->win);
    if (a->help_down < 0)
        wlhelp_release(&a->help, &c, a->px, a->py);
    else if (a->help_down == k)
        a->prompt = P_NONE;
    a->help.grab = -1;
    a->help_down = -1;
}

/* ---- the right-click menu of the text fields ---- */

static bool field_menu_open(struct app *a, char *buf, size_t max, bool secret)
{
    a->m_body = false;
    a->m_buf = buf;
    a->m_max = max;
    a->m_area = NULL;
    wlwin_menu(&a->win, secret ? tr("~Cut\n~Copy\nPaste\n~Select all\nClear") : wltext_menu(buf));     /* (a password is not copied out) */
    a->win.redraw = true;
    return true;
}

static bool area_menu_open(struct app *a, struct wlarea *area)
{
    a->m_body = false;
    a->m_buf = NULL;
    a->m_area = area;
    wlwin_menu(&a->win, *wlarea_text(area) ? tr("Cut all\nCopy all\nPaste\n~Select all\nClear") : tr("~Cut all\n~Copy all\nPaste\n~Select all\n~Clear"));
    a->win.redraw = true;
    return true;
}

/* A right press: the menu of the field under the pointer, which also gets the keys. */
static bool field_menu(struct app *a)
{
    double x = a->px, y = a->py;
    if (a->prompt == P_BOOK) {
        struct bgeo g;
        book_geo(a, &g);
        if (a->b_pick) {
            struct bpick p;
            book_pick_geo(&g, &p);
            return in_box(p.field, x, y) && field_menu_open(a, a->b_path, sizeof(a->b_path), false);
        }
        for (int k = 0; k < MB_FIELDS; k++)
            if (in_box(g.f[k], x, y)) {
                a->b_focus = k;
                if (k == MB_NOTE)
                    return area_menu_open(a, &a->b_note);
                size_t n;
                char *t = mb_field(&a->b_e, k, &n);
                return field_menu_open(a, t, n, false);
            }
    } else if (a->prompt == P_COMPOSE && !a->c_pick && !a->sending && !a->saving) {
        struct cgeo g;
        compose_geo(a, &g);
        if (a->c_link && in_box(link_box(&g), x, y))
            return field_menu_open(a, a->c_url, sizeof(a->c_url), false);
        for (int k = 0; k < 5; k++)
            if (g.f[k].w && in_box(g.f[k], x, y)) {
                a->c_focus = k;
                a->ac_off = true;
                a->ac_n = 0;
                return field_menu_open(a, c_buf(a, k), c_max(k), false);
            }
    } else if (a->prompt == P_ACCOUNT) {
        struct wlcard c;
        card_rect(a, &c, 520, 500);
        if (a->f_tab == 2) {
            if (in_box(acct_sigbox(&c), x, y))
                return area_menu_open(a, &a->f_sig);
        } else {
            for (int f = 0; f < 6; f++)
                if (f != 4 && in_box(acct_rect(a, &c, f), x, y)) {
                    a->f_focus = f;
                    size_t n;
                    char *t = acct_buf(a, f, &n);
                    return field_menu_open(a, t, n, a->f_tab == 0 && f == 1);
                }
        }
    } else if (a->prompt == P_ADD) {
        struct wlcard c;
        card_rect(a, &c, ADD_W, ADD_H);
        for (int k = 0; k < 2; k++)
            if (in_box(add_field(&c, k), x, y)) {
                a->f_focus = k;
                return field_menu_open(a, k ? a->f_pass : a->f_user, k ? sizeof(a->f_pass) : sizeof(a->f_user), k == 1);
            }
    } else if (a->prompt == P_FEED && !a->feed_rm) {
        struct wlcard c;
        card_rect(a, &c, 480, 190);
        struct box b = { c.x + WLCARD_PAD, c.y + WLCARD_TITLE_H + 36, c.w - 2 * WLCARD_PAD, 30 };
        return in_box(b, x, y) && field_menu_open(a, a->feed_url, sizeof(a->feed_url), false);
    } else if (a->prompt == P_NONE && a->s_open) {
        struct lay L;
        layout(a, &L);
        if (in_box(find_box(&L), x, y)) {
            a->s_focus = true;
            return field_menu_open(a, a->s_text, sizeof(a->s_text), false);
        }
    }
    if (a->prompt == P_FOLDER && a->fn_mode != FN_DELETE) {
        struct wlcard c;
        card_rect(a, &c, FN_W, FN_H);
        return in_box(fn_field(&c), x, y) && field_menu_open(a, a->fn_text, sizeof(a->fn_text), false);
    }
    if (a->prompt == P_NONE) {                                  /* the News box: a feed, or the heading */
        struct lay L;
        layout(a, &L);
        int i = folder_at(a, &L, x, y);
        if (i >= a->nfo) {
            int nl[NEWS_MAX], nn = news_list(a, nl), r = i - a->nfo - 1;
            a->m_buf = NULL;
            a->m_area = NULL;
            a->m_body = a->m_row = false;
            a->m_dir = 3;
            a->m_feed = r >= 0 && r < nn && nl[r] >= 0 ? nl[r] : r < 0 ? -1 : -2;      /* -1: the heading, -2: a folder of feeds */
            wlwin_menu(&a->win, a->m_feed >= 0 ? tr("Refresh\nFolder...\nRemove...") : a->m_feed == -1 ? tr("Add a feed...\nRefresh all\nSave the list (OPML)") : tr("Refresh all"));
            a->win.redraw = true;
            return true;
        }
    }
    if (a->prompt == P_NONE && a->phase == PH_ONLINE) {         /* the folder pane */
        struct lay L;
        layout(a, &L);
        int i = folder_at(a, &L, x, y), k = acc_at(a, &L, x, y);
        if ((i >= 0 && i < a->nfo) || (k >= 0 && k < a->nacct)) {
            a->m_buf = NULL;
            a->m_area = NULL;
            a->m_body = a->m_row = false;
            a->m_dir = k == a->acur ? 2 : k >= 0 ? 9 : 1;
            a->m_acct = k;
            a->m_path[0] = 0;
            char menu[300];                /* (an account: the colour mark; the one in use can have a folder made, too) */
            snprintf(menu, sizeof(menu), "%s%s", tr("New folder...\n"), TAG_MENU);
            if (a->m_dir == 9)
                snprintf(menu, sizeof(menu), "%s", TAG_MENU);
            if (a->m_dir == 1) {
                const struct imap_folder *f = &a->fo[i];
                snprintf(a->m_path, sizeof(a->m_path), "%s", f->path);
                bool own = !(f->attr & (IMAP_F_INBOX | IMAP_F_SENT | IMAP_F_TRASH | IMAP_F_DRAFTS | IMAP_F_JUNK | IMAP_F_ARCHIVE | IMAP_F_NOSELECT));
                snprintf(menu, sizeof(menu), tr("%sNew folder inside...\n%sRename...\n%sDelete...\nNew folder...\n%sMark all as read"), f->delim ? "" : "~", own ? "" : "~",
                         own && !folder_has_children(a, i) ? "" : "~", i == a->fsel && a->feed < 0 && !a->stale && !(f->attr & IMAP_F_NOSELECT) ? "" : "~");
            }
            wlwin_menu(&a->win, menu);
            a->win.redraw = true;
            return true;
        }
    }
    if (a->prompt == P_NONE && a->feed < 0 && a->uni < 0 && !a->stale) {
        struct lay L;
        layout(a, &L);
        int m = msg_at(a, &L, x, y);
        if (m >= 0 && m < a->nms) {
            a->m_buf = NULL;
            a->m_area = NULL;
            a->m_body = false;
            a->m_dir = 0;
            a->m_row = true;
            a->m_uid = a->ms[m].uid;
            if (mark_of(a, a->m_uid) < 0)
                a->nmark = 0;
            char rm[120];
            snprintf(rm, sizeof(rm), tr("Open\nRead / unread\nStar\nMove to...  M\nDelete\n%sSave as file\nBlock sender\n%sPrint...\n%s"), a->cur_uid == a->m_uid && a->raw && !a->partial && !a->nmark ? "" : "~", a->cur_uid == a->m_uid && print_ok(a) && !a->nmark ? "" : "~",
                     in_junk(a) ? tr("Not junk") : junk_folder(a) >= 0 && a->uni < 0 && a->feed < 0 && !a->found ? tr("Junk") : tr("~Junk"));
            wlwin_menu(&a->win, rm);
            a->win.redraw = true;
            return true;
        }
    }
    if (a->prompt == P_NONE && sel_inside(a)) {
        a->m_buf = NULL;
        a->m_area = NULL;
        a->m_body = true;
        a->m_row = false;
        a->m_dir = 0;
        a->m_pic = page_shown(a) && a->hbody.w && in_box(a->hbody, a->px, a->py) ? mh_image_at(&a->mh, (int)a->px - a->hbody.x, (int)a->py - a->hbody.y + a->btop) : NULL;
        char bm[120];
        snprintf(bm, sizeof(bm), tr("%s\nSelect all\nFind in letter  Ctrl+G\n%sSave picture\n%sPrint...  Ctrl+P"), a->sel_on ? tr("Copy") : tr("~Copy"), a->m_pic ? "" : "~", print_ok(a) ? "" : "~");
        wlwin_menu(&a->win, bm);
        a->win.redraw = true;
        return true;
    }
    return false;
}

static void menu_event(struct wlwin *w, int index)
{
    struct app *a = w->data;
    if (index < 0)
        return;
    if (a->m_dir == 7 || a->m_dir == 8) {                       /* the ready texts */
        template_event(a, index);
        return;
    }
    if (a->m_dir == 6) {                                        /* the printer */
        a->m_dir = 0;
        if (index < a->pr_n)
            print_to(a, a->pr_name[index]);
        a->win.redraw = true;
        return;
    }
    if (a->m_dir == 10) {                                       /* another account, chosen on the account card */
        a->m_dir = 0;
        acct_pick_event(a, index);
        a->win.redraw = true;
        return;
    }
    if (a->m_dir == 4) {                                        /* the account a message goes out through */
        a->m_dir = 0;
        if (a->prompt == P_COMPOSE && index < a->nacct && sender_pass(a, index) && !a->sending) {
            a->c_acct = index;
            a->c_dirty = true;
        }
        a->win.redraw = true;
        return;
    }
    if (a->m_dir == 3) {                                        /* the News box */
        a->m_dir = 0;
        int fd = a->m_feed;
        if (a->prompt != P_NONE)
            return;
        if (fd >= 0 && index == 0) {
            feeds_refresh(&a->feeds, fd);
        } else if (fd >= 0 && index == 1) {
            a->fn_mode = FN_GROUP;
            a->fn_feed = fd;
            snprintf(a->fn_text, sizeof(a->fn_text), "%.159s", a->feeds.f[fd].group);
            a->fn_err[0] = a->fn_path[0] = a->fn_parent[0] = 0;
            a->fn_hover = a->fn_down = -1;
            a->prompt = P_FOLDER;
        } else if (fd >= 0 && index == 2) {
            select_feed(a, fd);
            feed_card_open(a, true);
        } else if (fd == -1 && index == 0) {
            feed_card_open(a, false);
        } else if (fd == -1 && index == 2) {
            size_t n = 0;
            char *x = feeds_export_opml(&a->feeds, &n);
            if (x) {
                save_download(a, "feeds.opml", "feeds.opml", x, n);
                free(x);
            }
        } else {
            feeds_refresh_all(&a->feeds);
        }
        a->win.redraw = true;
        return;
    }
    if (a->m_dir == 9 || (a->m_dir == 2 && index >= 1)) {              /* the colour mark of an account */
        int k = a->m_acct, t = a->m_dir == 9 ? index : index - 1;
        a->m_dir = 0;
        if (k >= 0 && k < a->nacct && t >= 0 && t <= TAG_N) {
            a->accts[k].tag = t;
            if (k == a->acur)
                a->cf.tag = t;
            if (!conf_save(a))
                say(a, tr("The setting could not be saved"));
        }
        a->win.redraw = true;
        return;
    }
    if (a->m_dir) {
        int dir = a->m_dir;
        a->m_dir = 0;
        if (a->prompt != P_NONE)
            return;
        if (index == 4 && dir == 1)
            read_all(a);
        else if (dir == 2 || index == 3)
            folder_card(a, FN_NEW, "");
        else
            folder_card(a, index == 0 ? FN_NEW : index == 1 ? FN_RENAME : FN_DELETE, a->m_path);
        return;
    }
    if (a->m_row) {
        a->m_row = false;
        int i = find_uid(a, a->m_uid);
        if (i < 0 || a->prompt != P_NONE)
            return;
        if (index == 0) {
            a->nmark = 0;
            open_message(a, i);
        } else if ((index == 1 || index == 2) && a->nmark) {
            flag_letters(a, index == 1 ? IMAP_SEEN : IMAP_FLAGGED);
        } else if (index == 6) {                                /* Block sender: what comes from it goes to the junk folder */
            const char *who = a->ms[i].from_addr;
            if (who[0] && rules_add(a, 0, who, 4, "", -1, "", "")) {
                say(a, tr("%s is blocked: its letters go to the junk folder"), who);
                if (a->fo[a->fsel].attr & IMAP_F_INBOX)
                    rules_run(a, true);
            }
        } else if (index == 8) {                                /* Junk: into the junk folder; in it: back to the INBOX */
            int to = in_junk(a) ? inbox_index(a) : junk_folder(a);
            if (to >= 0 && to != a->fsel && a->uni < 0 && a->feed < 0)
                move_message(a, a->m_uid, to);
        } else if (index == 7) {
            if (a->cur_uid == a->m_uid)
                print_letter(a);
        } else if (index == 5) {
            if (a->cur_uid == a->m_uid)
                save_letter(a);
        } else if (index == 4 && a->nmark) {
            delete_message(a, false);
        } else if (index == 1 || index == 2) {
            unsigned flag = index == 1 ? IMAP_SEEN : IMAP_FLAGGED;
            if (index == 1 && a->read_uid == a->m_uid)
                a->read_uid = 0;
            set_flag(a, i, flag, !(a->ms[i].flags & flag));
        } else if (index == 3) {
            move_open(a, a->m_uid);
        } else {
            open_message(a, i);
            delete_message(a, false);
        }
        w->redraw = true;
        return;
    }
    if (a->m_body) {
        a->m_body = false;
        if (index == 0)
            sel_copy(a);
        else if (index == 1)
            sel_all(a);
        else if (index == 2)
            find_begin(a);
        else if (index == 3 && a->m_pic)
            save_picture(a, a->m_pic);
        else if (index == 4)
            print_letter(a);
    } else if (a->m_area) {
        static const uint32_t KEY[] = { 'x', 'c', 'v' };
        if (index < 3)
            wlarea_key(a->m_area, &a->clip, KEY[index], LM_MOD_CTRL, 300, 4);
        else if (index == 4)
            wlarea_set(a->m_area, "");
        if (a->m_area == &a->b_note)
            note_synced(a);
    } else if (a->m_buf) {
        wltext_menu_do(&a->clip, a->m_buf, a->m_max, index);
        if (a->m_buf == a->b_path || a->m_buf == a->pick_path)
            wlpicker_typed(&a->pk);
    }
    if (a->prompt == P_COMPOSE && index != 1 && index != 3)
        a->c_dirty = true;
    w->redraw = true;
}

static void pointer_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op == LM_WL_POINTER_EVT_ENTER) {
        a->px = lm_fixed_to_double(args[2].f);
        a->py = lm_fixed_to_double(args[3].f);
        a->has_pointer = true;
        w->redraw = true;
        return;
    }
    if (op == LM_WL_POINTER_EVT_LEAVE) {
        a->rail_hover = a->hover = a->split_hover = -1;
        a->has_pointer = false;
        wlrail_release(&a->ran);
        w->redraw = true;
        return;
    }
    if (op == LM_WL_POINTER_EVT_MOTION) {
        a->px = lm_fixed_to_double(args[1].f);
        a->py = lm_fixed_to_double(args[2].f);
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1)
        wlrail_release(&a->ran);
    if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 273 && args[3].u == 1 && field_menu(a))
        return;
    if (a->prompt == P_HELP)
        return help_pointer(a, op, args);
    if (a->prompt == P_ACCOUNT)
        return account_pointer(a, op, args);
    if (a->prompt == P_COMPOSE)
        return compose_pointer(a, op, args);
    if (a->prompt == P_ADD)
        return add_pointer(a, op, args);
    if (a->prompt == P_BOOK)
        return book_pointer(a, op, args);
    if (a->prompt == P_FEED)
        return simple_card_pointer(a, op, args, 480, 190, 2, &a->feed_hover, &a->feed_down, feed_act);
    if (a->prompt == P_SETTINGS) {
        struct sgeo g;
        settings_geo(a, &g);
        struct wlsbar sb;
        settings_bar(a, &g, &sb);
        if (op == LM_WL_POINTER_EVT_AXIS) {
            double v = lm_fixed_to_double(args[2].f);
            settings_scroll(a, a->st_top + (v > 0 ? 3 : v < 0 ? -3 : 0));
            return;
        }
        if (op == LM_WL_POINTER_EVT_MOTION) {
            a->st_hover = settings_at(a, &g);
            if (a->st_held)
                settings_scroll(a, wlsbar_drag(&sb, a->py, a->st_grab));
        }
        if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272) {
            if (args[3].u != 1) {
                a->st_held = false;
            } else {
                int top = a->st_top, hit = wlsbar_press(&sb, a->px, a->py, &top, &a->st_grab);
                if (hit) {
                    a->st_held = hit == 1;
                    settings_scroll(a, top);
                    return;
                }
                int k = settings_at(a, &g);
                if (k >= 10) {
                    pictures_trust(a, a->st_who[a->st_top + k - 10], false);
                    settings_who(a);
                    a->st_hover = -1;
                    settings_scroll(a, a->st_top);
                    return;
                }
                if (k >= 0) {
                    settings_switch(a, k);
                    return;
                }
            }
        }
        return simple_card_pointer(a, op, args, ST_W, ST_H, 4, &a->st_bhover, &a->st_bdown, settings_act);
    }
    if (a->prompt == P_CONFIRM)
        return simple_card_pointer(a, op, args, 440, 190, 2, &a->ask_hover, &a->ask_down, confirm_act);
    if (a->prompt == P_MOVE)
        return move_pointer(a, op, args);
    if (a->prompt == P_GLOBAL)
        return g_pointer(a, op, args);
    if (a->prompt == P_RULES)
        return rules_pointer(a, op, args);
    if (a->prompt == P_OAUTH)
        return oauth_pointer(a, op, args);
    if (a->prompt == P_FOLDER)
        return simple_card_pointer(a, op, args, FN_W, FN_H, 2, &a->fn_hover, &a->fn_down, folder_act);
    struct lay L;
    layout(a, &L);
    if (a->adr >= 0 || a->fdr >= 0) {                           /* an account header or a folder held: moved among its brothers */
        if (op == LM_WL_POINTER_EVT_MOTION) {
            if (!a->rdr_on && abs((int)a->px - a->rdr_x) + abs((int)a->py - a->rdr_y) > 8)
                a->rdr_on = true;
            if (a->rdr_on) {
                a->hover = -1;
                w->redraw = true;
                return;
            }
        } else if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && args[3].u != 1) {
            int ad = a->adr, fd = a->fdr;
            bool on = a->rdr_on;
            a->adr = a->fdr = -1;
            a->rdr_on = false;
            w->redraw = true;
            if (ad >= 0 && on) {
                int t = account_drop(a, &L, a->px, a->py);
                if (t >= 0)
                    account_move(a, ad, t > ad ? t - 1 : t);
            } else if (ad >= 0) {
                account_row_click(a, ad);                       /* (not moved: it was a click) */
            } else if (fd >= 0 && on) {
                int sib;
                bool after;
                a->fdr = fd;
                if (folder_drop(a, &L, a->px, a->py, &sib, &after))
                    folder_reorder(a, fd, sib, after);
                a->fdr = -1;
            }
            return;
        }
    }
    if (a->dg_uid) {                                            /* a letter held: dropped on a folder it goes there */
        if (op == LM_WL_POINTER_EVT_MOTION) {
            if (!a->dg_on && abs((int)a->px - a->dg_x) + abs((int)a->py - a->dg_y) > 8)
                a->dg_on = true;
            if (a->dg_on) {
                a->hover = -1;
                w->redraw = true;
                return;
            }
        } else if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && args[3].u != 1) {
            int to = a->dg_on ? folder_at(a, &L, a->px, a->py) : -1;
            uint32_t uid = a->dg_uid;
            if (!a->dg_on && a->dg_keep) {                      /* a click on a chosen one: only it */
                int i = find_uid(a, uid);
                a->nmark = 0;
                a->anchor_uid = uid;
                if (i >= 0)
                    open_message(a, i);
            }
            a->dg_uid = 0;
            a->dg_on = false;
            w->redraw = true;
            if (to >= 0 && to < a->nfo)
                move_letters(a, uid, to);
            return;
        }
    }
    if (a->split_grab >= 0) {                                   /* dragging a gap */
        if (op == LM_WL_POINTER_EVT_MOTION) {
            int nw = a->split_w0 + (int)(a->px - a->split_x0);
            if (a->split_grab == 0)
                a->fw = LM_MAX(100, LM_MIN(nw, 420));
            else
                a->lw = LM_MAX(200, LM_MIN(nw, 800));
            w->redraw = true;
        } else if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1) {
            a->split_grab = -1;
            conf_save(a);
            w->redraw = true;
        }
        return;
    }
    if (op == LM_WL_POINTER_EVT_MOTION) {
        int sh = split_at(&L, a->px, a->py);
        if (sh != a->split_hover) {
            a->split_hover = sh;
            w->redraw = true;
        }
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && args[3].u == 1 && a->lsb_grab < 0 && a->fsb_grab < 0 && a->nsb_grab < 0 && a->bsb_grab < 0) {
        int sh = split_at(&L, a->px, a->py);
        struct wlsbar t;
        sbar_list(a, &L, &t);
        bool on_bar = in_box((struct box){ t.x, t.y, t.w, t.h }, a->px, a->py);
        sbar_fold(a, &L, &t);
        on_bar = on_bar || in_box((struct box){ t.x, t.y, t.w, t.h }, a->px, a->py);
        if (sh >= 0 && !on_bar) {
            a->split_grab = sh;
            a->split_x0 = (int)a->px;
            a->split_w0 = sh == 0 ? L.fw : L.lw;
            return;
        }
    }
    struct wlsbar sb;
    sbar_list(a, &L, &sb);
    if (sbar_event(a, &sb, &a->mtop, &a->lsb_grab, op, args))
        return;
    sbar_fold(a, &L, &sb);
    if (sbar_event(a, &sb, &a->ftop, &a->fsb_grab, op, args))
        return;
    sbar_news(a, &L, &sb);
    if (sbar_event(a, &sb, &a->ntop, &a->nsb_grab, op, args))
        return;
    sbar_body(a, &L, &sb);
    if (sbar_event(a, &sb, &a->btop, &a->bsb_grab, op, args))
        return;
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u != 0)
            return;
        int d = lm_fixed_to_double(args[2].f) > 0 ? 1 : -1;
        if (a->px >= L.rx)
            a->btop = LM_MAX(0, a->btop + d * 3 * (LM_FONT_H + 4));
        else if (a->px >= L.lx)
            a->mtop = LM_MAX(0, a->mtop + d * 2);
        else if (a->px >= L.fx && a->py >= news_box(a, &L).y)
            a->ntop = LM_CLAMP(a->ntop + d, 0, LM_MAX(news_n(a) - news_vis(a, &L), 0));
        else if (a->px >= L.fx) {
            struct wlsbar fs;
            sbar_fold(a, &L, &fs);
            a->ftop = LM_CLAMP(a->ftop + d, 0, LM_MAX(fs.n - fs.vis, 0));
        }
        w->redraw = true;
        return;
    }
    if (a->sel_down && a->have_cur && (op == LM_WL_POINTER_EVT_MOTION || op == LM_WL_POINTER_EVT_BUTTON)) {
        sel_drag(a, op, args);
        return;
    }
    struct wlrail R;
    rails(a, &R);
    if (op == LM_WL_POINTER_EVT_MOTION) {
        a->rail_hover = wlrail_at(&R, a->px, a->py);
        int h = -1, f = folder_at(a, &L, a->px, a->py), m = msg_at(a, &L, a->px, a->py);
        if (f >= 0)
            h = f;
        else if (m >= 0)
            h = 10000 + m;
        else
            for (int i = 0; i < a->natt; i++)
                if (in_box(a->attbox[i], a->px, a->py))
                    h = 20000 + i;
        for (int k = 0; k < 5; k++)
            if (a->abtn[k].w && in_box(a->abtn[k], a->px, a->py))
                h = 30030 + k;
        if (a->editbox.w && in_box(a->editbox, a->px, a->py))
            h = 30000;
        if (a->hbtn.w && in_box(a->hbtn, a->px, a->py))
            h = 30001;
        if (a->pbtn.w && in_box(a->pbtn, a->px, a->py))
            h = 30002;
        if (a->cbtn.w && in_box(a->cbtn, a->px, a->py))
            h = 30003;
        if (a->tpbtn.w && in_box(a->tpbtn, a->px, a->py))
            h = 30004;
        for (int k = 0; k < 3; k++)
            if (a->ivbtn[k].w && in_box(a->ivbtn[k], a->px, a->py))
                h = 30010 + k;
        const char *url = link_under(a);
        snprintf(a->link_hover, sizeof(a->link_hover), "%s", url ? url : "");
        a->hover = h;
        a->acc_hover = acc_at(a, &L, a->px, a->py);
        w->redraw = true;
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON || args[2].u != 272 || args[3].u != 1)
        return;
    int bi = wlrail_at(&R, a->px, a->py);
    if (bi >= 0) {
        wlrail_press(&a->ran, bi, now_ms());
        press_button(a, bi);
        return;
    }
    if (a->find_open && a->fbar.w && in_box(a->fbar, a->px, a->py)) {
        if (a->px >= a->fbar.x + a->fbar.w - 28)
            find_close(a);
        w->redraw = true;
        return;
    }
    int k = acc_at(a, &L, a->px, a->py);
    if (k <= ACC_ALL) {                                         /* "All Accounts" folds or opens; one of its folders shows the letters of every account */
        if (k == ACC_ALL) {
            a->uni_open = !a->uni_open;
            a->ftop = 0;
            if (a->uni_open && a->uni < 0)
                uni_select(a, UNI_INBOX);
        } else {
            uni_select(a, ACC_ALL - 1 - k);
        }
        w->redraw = true;
        return;
    }
    if (k >= 0 && k < a->nacct && a->nacct > 1) {               /* an account header: a click when the button comes up where it went down, else it is moved */
        a->adr = k;
        a->fdr = -1;
        a->rdr_on = false;
        a->rdr_x = (int)a->px;
        a->rdr_y = (int)a->py;
        return;
    }
    if (k >= 0) {
        account_row_click(a, k);
        w->redraw = true;
        return;
    }
    int f = folder_at(a, &L, a->px, a->py);
    if (f >= 0) {
        struct wlsbar fs;
        sbar_fold(a, &L, &fs);
        int rx = L.fx + 4 + L.fw - (wlsbar_on(&fs) ? wlsbar_w() : 0) - 8;       /* the rows' right end */
        if (f < a->nfo) {
            if (folder_has_children(a, f) && a->px < L.fx + 4 + LM_MIN(folder_depth(&a->fo[f]), 4) * 12 + 22) {
                folder_toggle(a, f);                            /* the triangle */
            } else {
                select_folder(a, f);
                a->fdr = f;                                     /* (and the row can be dragged among its brothers) */
                a->adr = -1;
                a->rdr_on = false;
                a->rdr_x = (int)a->px;
                a->rdr_y = (int)a->py;
            }
        } else if (f == a->nfo) {
            if (a->px >= rx - 34)
                feed_card_open(a, false);
        } else {
            int nl[NEWS_MAX], nn = news_list(a, nl), r = f - a->nfo - 1, fd = r < nn ? nl[r] : -1;
            if (fd < 0 && r < nn) {                             /* a group: folded away or opened again */
                char g[160];
                const char *gn;
                head_path(a, fd, g, sizeof(g), &gn);
                if (group_shut(a, g)) {
                    for (int k = 0; k < a->ngshut; k++)
                        if (!strcmp(a->gshut[k], g))
                            memmove(a->gshut[k], a->gshut[--a->ngshut], sizeof(a->gshut[0]));
                } else if (a->ngshut < (int)LM_ARRAY_LEN(a->gshut)) {
                    snprintf(a->gshut[a->ngshut++], sizeof(a->gshut[0]), "%s", g);
                }
            } else if (fd == a->feed && a->px >= rx - 30) {
                feed_card_open(a, true);
            } else if (fd >= 0) {
                select_feed(a, fd);
            }
        }
        return;
    }
    if (a->xbtn.w && can_empty(a) && !a->s_open && in_box(a->xbtn, a->px, a->py)) {
        a->ask_empty = true;
        a->ask_hover = a->ask_down = -1;
        a->prompt = P_CONFIRM;
        w->redraw = true;
        return;
    }
    if (in_box(find_btn(&L), a->px, a->py)) {
        if (a->s_open)
            search_close(a);
        else
            search_open(a);
        return;
    }
    bool typing = a->s_open && in_box(find_box(&L), a->px, a->py);
    if (a->s_focus != typing) {
        a->s_focus = typing;
        w->redraw = true;
    }
    if (typing) {
        wltext_click(a->s_text, (int)(a->px - find_box(&L).x - 8), false);
        return;
    }
    if (a->ubtn.w && in_box(a->ubtn, a->px, a->py)) {
        unread_toggle(a);
        a->win.redraw = true;
        return;
    }
    if (a->tbtn.w && in_box(a->tbtn, a->px, a->py)) {
        threads_toggle(a);
        a->win.redraw = true;
        return;
    }
    int m = msg_at(a, &L, a->px, a->py);
    if (m == a->nms && a->lo_seq > 1) {
        load_older(a);
        return;
    }
    if (m >= 0 && m < a->nms && a->feed < 0 && (w->mods & (LM_MOD_CTRL | LM_MOD_SHIFT))) {
        mark_click(a, m, (w->mods & LM_MOD_SHIFT) != 0);
        if (a->msel < 0)
            a->msel = m;                                        /* (the rail's buttons have something to work on) */
        return;
    }
    if (m >= 0 && m < a->nms && a->nmark > 1 && mark_of(a, a->ms[m].uid) >= 0) {
        a->dg_uid = a->ms[m].uid;
        a->dg_keep = true;
        a->dg_on = false;
        a->dg_x = (int)a->px;
        a->dg_y = (int)a->py;
        return;
    }
    if (m >= 0) {
        int row = a->mtop + ((int)a->py - L.y0 - HEAD_H) / ROW_H;
        if (row < a->nrows && a->rows[row].count) {             /* a click opens the conversation, the number closes it too */
            struct wlsbar sb;
            sbar_list(a, &L, &sb);
            int right = L.lx + L.lw - (wlsbar_on(&sb) ? wlsbar_w() : 0) - 4;
            bool pill = a->px >= right - 60 && ((int)a->py - L.y0 - HEAD_H) % ROW_H > ROW_H / 2;
            if (pill && a->rows[row].open) {
                thread_show(a, m, false);
                return;
            }
            thread_show(a, m, true);
        }
        if (a->feed < 0 && a->uni < 0 && m < a->nms) {
            a->nmark = 0;
            a->anchor_uid = a->ms[m].uid;
            a->dg_uid = a->ms[m].uid;
            a->dg_keep = false;
            a->dg_on = false;
            a->dg_x = (int)a->px;
            a->dg_y = (int)a->py;
        }
        open_message(a, m);
        return;
    }
    for (int i = 0; i < a->natt; i++)
        if (in_box(a->attbox[i], a->px, a->py)) {
            if (a->attpart[i] <= -2)
                fetch_section(a, -2 - a->attpart[i]);
            else if (a->attpart[i] < 0 || a->partial)           /* (a file that was cut off is not saved) */
                load_whole(a, a->attpart[i]);
            else if (!add_to_calendar(a, a->attpart[i]) && !add_to_contacts(a, a->attpart[i]))
                save_attachment(a, a->attpart[i]);
        }
    for (int k = 0; k < 5; k++)
        if (a->abtn[k].w && in_box(a->abtn[k], a->px, a->py)) {
            if (k == 0)
                compose_open(a, 1);
            else if (k == 1)
                compose_open(a, 2);
            else if (k == 2)
                compose_open(a, 3);
            else if (k == 3)
                delete_message(a, false);
            else if (a->msel >= 0 && a->msel < a->nms)
                move_open(a, a->ms[a->msel].uid);
            return;
        }
    if (a->editbox.w && in_box(a->editbox, a->px, a->py))
        compose_open(a, 4);
    else if (a->cbtn.w && in_box(a->cbtn, a->px, a->py))
        book_open(a);
    else if (a->hbtn.w && in_box(a->hbtn, a->px, a->py))
        toggle_page(a);
    else if (a->pbtn.w && in_box(a->pbtn, a->px, a->py))
        mh_load(&a->mh);
    else if (a->tpbtn.w && in_box(a->tpbtn, a->px, a->py))
        pictures_always(a);
    else if (a->ivbtn[0].w && in_box(a->ivbtn[0], a->px, a->py))
        invite_answer(a, 0);
    else if (a->ivbtn[1].w && in_box(a->ivbtn[1], a->px, a->py))
        invite_answer(a, 1);
    else if (a->ivbtn[2].w && in_box(a->ivbtn[2], a->px, a->py))
        invite_answer(a, 2);
    else if (sel_inside(a)) {                                   /* marking starts; a link is opened when the button comes up again */
        sel_clear(a);
        a->sel_page = page_shown(a);
        a->sel_x = a->px;
        a->sel_y = a->py;
        a->sel_a = a->sel_b = sel_hit(a);
        a->sel_down = a->sel_a >= 0;
    }
}

static void account_key(struct app *a, uint32_t ks)
{
    a->f_rm_ask = false;
    if (a->au.pid && ks != LM_KS_Escape)
        return;                                                 /* (the looking: only Escape) */
    a->f_err[0] = 0;
    bool paging = ks == LM_KS_Page_Up || ks == LM_KS_Page_Down || ((ks == LM_KS_Tab || ks == 0xfe20) && (a->win.mods & LM_MOD_CTRL));
    if (a->f_tab == 2 && ks != LM_KS_Escape && !paging) {           /* the signature takes everything else, Enter too */
        struct wlcard c;
        card_rect(a, &c, 520, 500);
        struct box b = acct_sigbox(&c);
        a->f_sig.max = SIG_MAX;
        wlarea_key(&a->f_sig, &a->clip, ks, a->win.mods, b.w - 16, (b.h - 12) / (LM_FONT_H + 4));
        return;
    }
    if (ks == LM_KS_Escape)
        card_close(a);
    else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
        account_connect(a);
    else if (ks == LM_KS_Page_Up || ks == LM_KS_Page_Down || ((ks == LM_KS_Tab || ks == 0xfe20) && (a->win.mods & LM_MOD_CTRL))) {
        a->f_tab = (a->f_tab + (ks == LM_KS_Page_Up || ks == 0xfe20 || (a->win.mods & LM_MOD_SHIFT) ? 2 : 1)) % 3;
        a->f_focus = 0;
        if (a->f_tab < 2) {
            card_auto(a);
            wltext_end(acct_buf(a, a->f_focus, NULL));
            card_focus_enter(a);
        }
    } else if (ks == LM_KS_Tab || ks == LM_KS_Down || ks == 0xfe20 || ks == LM_KS_Up) {
        bool back = ks == LM_KS_Up || ks == 0xfe20 || (ks == LM_KS_Tab && (a->win.mods & LM_MOD_SHIFT));
        a->f_focus = card_step(a, back ? -1 : 1);
        card_auto(a);
        if (a->f_focus < 4 || a->f_focus == 5)
            wltext_end(acct_buf(a, a->f_focus, NULL));
        card_focus_enter(a);
    } else if (a->f_focus == 4) {
        if (ks == ' ') {
            if (a->f_tab == 0)
                a->f_remember = !a->f_remember;
            else
                a->f_sent = !(a->f_sent >= 0 ? a->f_sent : sent_default(a->f_host));
        }
    } else {
        size_t max;
        char *b = acct_buf(a, a->f_focus, &max);
        wltext_edit(&a->clip, b, max, ks, a->win.mods);
    }
}static void compose_key(struct app *a, uint32_t ks)
{
    bool ctrl = (a->win.mods & LM_MOD_CTRL) != 0, shift = (a->win.mods & LM_MOD_SHIFT) != 0;
    if (a->c_pick)
        return picker_key(a, ks);
    struct cgeo g;
    compose_geo(a, &g);
    ac_update(a);
    if (C_ADDR(a->c_focus) && a->ac_n && !ctrl) {                   /* the completion takes these */
        if (ks == LM_KS_Up || ks == LM_KS_Down) {
            a->ac_sel = (a->ac_sel + (ks == LM_KS_Up ? a->ac_n - 1 : 1)) % a->ac_n;
            return;
        }
        if (ks == LM_KS_Return || ks == LM_KS_KP_Enter || (ks == LM_KS_Tab && !shift)) {
            ac_accept(a, a->ac_sel);
            return;
        }
        if (ks == LM_KS_Escape) {
            a->ac_off = true;
            a->ac_n = 0;
            return;
        }
    }
    if (ks == LM_KS_Escape) {
        if (a->c_link)
            a->c_link = false;
        else if (me_in_table(&a->ed) && a->c_focus == 3)
            me_leave_table(&a->ed);
        else
            compose_cancel(a);
        return;
    }
    if (a->sending || a->saving)
        return;
    a->c_esc = false;
    if (a->c_err[0])
        a->c_err[0] = 0;
    if (ctrl && (ks == LM_KS_Return || ks == LM_KS_KP_Enter)) {
        compose_send(a);
        return;
    }
    if (ctrl && (ks == 's' || ks == 'S')) {
        compose_save_draft(a);
        return;
    }
    if (ctrl && (ks == 'o' || ks == 'O')) {
        pick_open(a);
        return;
    }
    if (a->c_link) {
        if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
            link_apply(a);
        else
            wltext_edit(&a->clip, a->c_url, sizeof(a->c_url), ks, a->win.mods);
        return;
    }
    if ((ks == LM_KS_Tab || ks == 0xfe20) && !(a->c_focus == 3 && me_in_table(&a->ed))) {   /* (Shift+Tab is ISO_Left_Tab on some maps) */
        c_step(a, shift || ks == 0xfe20 ? -1 : 1, true);
        a->ac_off = true;
        return;
    }
    if (a->c_focus == 3 && a->c_src) {                          /* the code: plain editing */
        struct cgeo g;
        compose_geo(a, &g);
        if (wlarea_key(&a->c_srca, &a->clip, ks, a->win.mods, g.text.w - 8, (g.text.h - 4) / (LM_FONT_H + 4)))
            a->c_dirty = true;
        return;
    }
    if (a->c_focus == 3) {
        uint32_t l = ks >= 'A' && ks <= 'Z' ? ks + 32 : ks;
        if (ctrl && (l == 'b' || l == 'i' || l == 'u'))
            tool_press(a, l == 'b' ? T_BOLD : l == 'i' ? T_ITALIC : T_UNDER);
        else if (ctrl && l == 'k')
            tool_press(a, T_LINK);
        else if (ctrl && (l == 'z' || l == 'y'))
            tool_press(a, l == 'y' || shift ? T_REDO : T_UNDO);
        else if (me_key(&a->ed, &a->clip, ks, a->win.mods) == ME_CHANGED)
            a->c_dirty = true;
        return;
    }
    if (ks == LM_KS_Return || ks == LM_KS_KP_Enter || ks == LM_KS_Down) {
        c_step(a, 1, false);
        return;
    }
    if (ks == LM_KS_Up) {
        c_step(a, -1, false);
        return;
    }
    a->ac_off = false;
    a->ac_sel = 0;
    if (wltext_edit(&a->clip, c_buf(a, a->c_focus), c_max(a->c_focus), ks, a->win.mods) && ks != LM_KS_Left && ks != LM_KS_Right && ks != LM_KS_Home && ks != LM_KS_End)
        a->c_dirty = true;
}

/* Closing the window with a message that was typed into and is nowhere yet asks first, once. */
static bool may_close(struct wlwin *w)
{
    struct app *a = w->data;
    card_autosave(a, false);
    if (a->prompt != P_COMPOSE || (!a->c_dirty && !a->sending) || a->c_esc)
        return true;
    a->c_pick = false;
    a->c_esc = true;
    snprintf(a->c_err, sizeof(a->c_err), tr("Not sent. \"Save draft\" keeps it; close again to quit anyway."));
    w->redraw = true;
    return false;
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op != LM_WL_KEYBOARD_EVT_KEY || args[3].u == 0)
        return;
    uint32_t ks = lm_keymap_keysym(args[2].u, w->mods);
    char txt[8];
    int tl = lm_keysym_to_utf8(ks, txt);
    txt[tl > 0 ? tl : 0] = 0;
    char c = tl == 1 ? (char)(txt[0] >= 'A' && txt[0] <= 'Z' ? txt[0] + 32 : txt[0]) : 0;
    w->redraw = true;
    bool ctrl = (w->mods & LM_MOD_CTRL) != 0;
    if (ctrl && c == 'q') {
        if (may_close(w))
            w->running = false;
        return;
    }
    if (ctrl && ks == ',' && a->prompt == P_NONE) {
        settings_open(a);
        return;
    }
    if (a->prompt == P_HELP) {
        struct wlcard hc;
        help_rect(a, &hc);
        if (ks == LM_KS_Escape || ks == LM_KS_F1 || ks == LM_KS_Return)
            a->prompt = P_NONE;
        else if (ks == LM_KS_Left || ks == LM_KS_Right)
            wlhelp_nav(&a->help, &hc, ks == LM_KS_Left ? WLHELP_LEFT : WLHELP_RIGHT, 0);
        else if (ks == LM_KS_Up || ks == LM_KS_Down)
            wlhelp_nav(&a->help, &hc, ks == LM_KS_Up ? WLHELP_UP : WLHELP_DOWN, 0);
        else if (ks == LM_KS_Page_Up || ks == LM_KS_Page_Down)
            wlhelp_nav(&a->help, &hc, ks == LM_KS_Page_Up ? WLHELP_PGUP : WLHELP_PGDN, 0);
        return;
    }
    if (a->prompt == P_ACCOUNT)
        return account_key(a, ks);
    if (a->prompt == P_COMPOSE)
        return compose_key(a, ks);
    if (a->prompt == P_ADD)
        return add_key(a, ks);
    if (a->prompt == P_BOOK)
        return book_key(a, ks);
    if (a->prompt == P_FEED)
        return feed_key(a, ks);
    if (a->prompt == P_SETTINGS) {
        if (ks == LM_KS_Escape || ks == LM_KS_Return || ks == LM_KS_KP_Enter)
            settings_act(a, 3);
        return;
    }
    if (a->prompt == P_OAUTH) {
        if (ks == LM_KS_Escape)
            oauth_cancel_all(a);
        return;
    }
    if (a->prompt == P_RULES) {
        if (ks == LM_KS_Escape)
            a->prompt = P_NONE;
        else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
            rules_act(a, 0);
        else if (ks == LM_KS_Tab && a->rl_field2 > 0)
            a->rl_focus ^= 1;
        else {
            a->rl_err[0] = 0;
            if (a->rl_focus == 1 && a->rl_field2 > 0)
                wltext_edit(&a->clip, a->rl_text2, sizeof(a->rl_text2), ks, a->win.mods);
            else
                wltext_edit(&a->clip, a->rl_text, sizeof(a->rl_text), ks, a->win.mods);
        }
        return;
    }
    if (a->prompt == P_GLOBAL) {
        struct ggeo g;
        g_geo(a, &g);
        if (ks == LM_KS_Escape)
            g_close(a);
        else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
            g_choose(a, a->g_hover >= 0 ? a->g_hover : 0);
        else if (ks == LM_KS_Up || ks == LM_KS_Down) {
            a->g_hover = LM_CLAMP((a->g_hover < 0 ? -1 : a->g_hover) + (ks == LM_KS_Up ? -1 : 1), 0, LM_MAX(a->ngr - 1, 0));
            a->g_top = LM_CLAMP(a->g_top, a->g_hover - g.vis + 1, a->g_hover);
        }
        return;
    }
    if (a->prompt == P_MOVE) {
        struct mgeo g;
        move_geo(a, &g);
        if (ks == LM_KS_Escape)
            a->prompt = P_NONE;
        else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
            move_choose(a, a->mv_sel);
        else if (ks == LM_KS_Up || ks == LM_KS_Down) {
            a->mv_sel = LM_CLAMP(a->mv_sel + (ks == LM_KS_Up ? -1 : 1), 0, LM_MAX(g.n - 1, 0));
            a->mv_top = LM_CLAMP(a->mv_top, a->mv_sel - g.vis + 1, a->mv_sel);
        }
        return;
    }
    if (a->prompt == P_FOLDER) {
        if (ks == LM_KS_Escape)
            a->prompt = P_NONE;
        else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
            folder_act(a, a->fn_mode == FN_DELETE ? 0 : 1);         /* (Enter does not delete) */
        else if (a->fn_mode != FN_DELETE) {
            a->fn_err[0] = 0;
            wltext_edit(&a->clip, a->fn_text, sizeof(a->fn_text), ks, a->win.mods);
        }
        return;
    }
    if (a->prompt == P_CONFIRM) {
        if (ks == LM_KS_Escape)
            a->prompt = P_NONE;
        else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
            confirm_act(a, 1);
        return;
    }
    struct lay L;
    layout(a, &L);
    int page = L.y1 - body_top(a, &L);
    if (ctrl && c >= '1' && c <= '9') {
        switch_account(a, c - '1');
        return;
    }
    if (ctrl && c == 'b') {
        press_button(a, B_BOOK);
        return;
    }
    if (ctrl && c == 'i') {
        a->uni_open = true;
        uni_select(a, UNI_INBOX);
        return;
    }
    if (ctrl && c == 'p' && a->prompt == P_NONE) {
        print_letter(a);
        return;
    }
    if (ctrl && c == 'g') {
        if (a->find_open)
            find_step(a, a->win.mods & LM_MOD_SHIFT ? -1 : 1);
        else
            find_begin(a);
        return;
    }
    if (a->find_open && ks != LM_KS_Up && ks != LM_KS_Down && ks != LM_KS_Page_Up && ks != LM_KS_Page_Down && (!ctrl || c == 'v' || c == 'x' || c == 'a')) {
        if (ks == LM_KS_Escape)
            find_close(a);
        else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
            find_step(a, a->win.mods & LM_MOD_SHIFT ? -1 : 1);
        else {
            char was[sizeof(a->find_text)];
            snprintf(was, sizeof(was), "%s", a->find_text);
            wltext_edit(&a->clip, a->find_text, sizeof(a->find_text), ks, a->win.mods);
            if (strcmp(was, a->find_text)) {
                a->find_i = 0;
                find_show(a);
            }
        }
        a->win.redraw = true;
        return;
    }
    if ((ctrl && c == 'f') || (!ctrl && c == '/' && !a->s_focus)) {
        search_open(a);
        return;
    }
    if (a->s_open && ks == LM_KS_Escape) {
        search_close(a);
        return;
    }
    if (a->s_open && a->s_focus && ks != LM_KS_Up && ks != LM_KS_Down) {       /* typing */
        if ((ks == LM_KS_Return || ks == LM_KS_KP_Enter) && ctrl)
            global_search(a);
        else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
            search_run(a);
        else
            wltext_edit(&a->clip, a->s_text, sizeof(a->s_text), ks, a->win.mods);
        a->win.redraw = true;
        return;
    }
    if (ctrl && c == 'c')
        sel_copy(a);
    else if (ctrl && c == 'a')
        sel_all(a);
    else if (ks == LM_KS_Escape && a->nmark)
        a->nmark = 0;
    else if (ks == LM_KS_Escape && a->sel_on)
        sel_clear(a);
    else if ((ks == LM_KS_Return || ks == LM_KS_KP_Enter) && a->editbox.w)
        compose_open(a, 4);
    else if (ks == LM_KS_Delete)
        delete_message(a, false);
    else if (ks == LM_KS_F1)
        press_button(a, B_HELP);
    else if (ks == LM_KS_F1 + 4)
        press_button(a, B_REFRESH);
    else if (ctrl && (ks == LM_KS_Up || ks == LM_KS_Down)) {
        int i = a->fsel + (ks == LM_KS_Up ? -1 : 1);
        while (i >= 0 && i < a->nfo && ((a->fo[i].attr & IMAP_F_NOSELECT) || folder_hidden(a, i)))
            i += ks == LM_KS_Up ? -1 : 1;
        select_folder(a, i);
    } else if ((ks == LM_KS_Left || ks == LM_KS_Right) && a->threads && a->msel >= 0)
        thread_show(a, a->msel, ks == LM_KS_Right);
    else if (ks == LM_KS_Up || ks == LM_KS_Down)
        choose_next(a, ks == LM_KS_Up ? -1 : 1);
    else if (ks == LM_KS_Page_Down || ks == ' ')
        a->btop = LM_MAX(0, a->btop + page - 2 * (LM_FONT_H + 4));
    else if (ks == LM_KS_Page_Up)
        a->btop = LM_MAX(0, a->btop - page + 2 * (LM_FONT_H + 4));
    else if (ctrl && c == 'n')
        press_button(a, B_NEW);
    else if (!ctrl && c == 'r')
        press_button(a, B_REPLY);
    else if (!ctrl && c == 'f')
        press_button(a, B_FORWARD);
    else if (!ctrl && c == 'u')
        press_button(a, B_READ);
    else if (!ctrl && c == 's')
        press_button(a, B_STAR);
    else if (!ctrl && c == 'h')
        toggle_page(a);
    else if (!ctrl && c == 'o' && a->feed < 0 && a->prompt == P_NONE)
        unread_toggle(a);
    else if (!ctrl && c == 'm' && (a->nmark || (a->msel >= 0 && a->msel < a->nms)))
        move_open(a, a->nmark ? a->mark[0] : a->ms[a->msel].uid);
    else if (!ctrl && c == 'i' && page_shown(a))
        mh_load(&a->mh);
}

static void global_event(struct wlwin *w, uint32_t name, const char *iface, uint32_t ver)
{
    struct app *a = w->data;
    wlclip_global(&a->clip, w, name, iface, ver);
}

/* ================================================================ main ================================================================ */

static int selftest(void)
{
    int bad = mm_selftest() + imap_selftest() + smtp_selftest() + mailauto_selftest() + hv_selftest() + mh_selftest() + me_selftest() + mc_selftest() + mb_selftest() + feeds_selftest() + ev_selftest() + mt_selftest() + oauth_selftest();
    printf("mellagui-mail selftest %s\n", bad ? "FAILED" : "ok");
    return bad ? 1 : 0;
}

/* The password command's answer: the first line of what it printed. */
static void passcmd_poll(struct app *a)
{
    if (a->phase != PH_PASSCMD || a->cf.oauth)
        return;
    for (;;) {
        if (a->pc_len >= sizeof(a->pc_buf) - 1)
            break;
        ssize_t r = read(a->pc_fd, a->pc_buf + a->pc_len, sizeof(a->pc_buf) - 1 - a->pc_len);
        if (r > 0) {
            a->pc_len += (size_t)r;
            continue;
        }
        if (r < 0 && (errno == EAGAIN || errno == EINTR))
            return;
        break;
    }
    close(a->pc_fd);
    int st;
    waitpid(a->pc_pid, &st, 0);
    a->pc_pid = 0;
    a->pc_buf[a->pc_len] = 0;
    a->pc_buf[strcspn(a->pc_buf, "\r\n")] = 0;
    if (!a->pc_buf[0]) {
        say(a, tr("The password command gave nothing"));
        a->phase = PH_NEW;
        open_account_card(a, false);
    } else {
        snprintf(a->f_pass, sizeof(a->f_pass), "%.255s", a->pc_buf);
        start_connect(a);
    }
    explicit_bzero(a->pc_buf, sizeof(a->pc_buf));
}

/* A connection that was lost, or could not be made, is tried again by itself: after 5 s, 15, 30, then every minute. What is on the screen stays as it is
 * until the server answers. A login the server refused is not tried again. */
static void retry_connection(struct app *a)
{
    if (a->phase == PH_ONLINE)
        a->retry_at = 0, a->retry_n = 0;
    if (a->phase != PH_FAILED || !a->cf.host[0] || a->cf.oauth || (a->prompt != P_NONE && a->prompt != P_COMPOSE) || a->uni >= 0 || a->feed >= 0 || a->found || a->s_open || strstr(a->fail, "refused the login"))
        return;
    int64_t now = now_ms();
    if (!a->retry_at) {
        static const int WAIT[] = { 5, 15, 30, 60 };
        const char *t = getenv("MELLAGUI_MAIL_RETRY_MS");       /* (the tests) */
        a->retry_at = now + (t ? atoi(t) : 1000 * WAIT[LM_MIN(a->retry_n, 3)]);
        return;
    }
    if (now < a->retry_at)
        return;
    a->retry_at = 0;
    a->retry_n++;
    char pass[sizeof(a->f_pass)] = "";
    if (a->accts_pass[a->acur][0])
        snprintf(pass, sizeof(pass), "%.*s", (int)sizeof(pass) - 1, a->accts_pass[a->acur]);
    else if (!a->pass_file || !pass_load(a, pass, sizeof(pass)))
        return;
    a->gen++;
    a->did_ready = false;
    if (imap_open(&a->im, a->cf.host, a->cf.port, a->cf.sec, a->cf.user, pass)) {
        snprintf(a->accts_pass[a->acur], sizeof(a->accts_pass[a->acur]), "%s", pass);
        a->phase = PH_CONNECTING;
        a->early = a->offline && a->fsel >= 0 && a->fsel < a->nfo;     /* the kept view stays up; the folder in it is asked for when the list comes */
        a->stale = a->early && a->nms > 0;
        a->offline = false;
    } else {
        imap_close(&a->im);
    }
    explicit_bzero(pass, sizeof(pass));
    a->win.redraw = true;
}

static void watch_connection(struct app *a)
{
    bg_poll(a);
    retry_connection(a);
    if (a->phase != PH_CONNECTING && a->phase != PH_ONLINE)
        return;
    if (imap_pump(&a->im))
        a->win.redraw = true;
    if (a->im.state == IMAP_DEAD) {
        snprintf(a->fail, sizeof(a->fail), "%s", a->im.err[0] ? a->im.err : tr("The connection was lost"));
        fprintf(stderr, "mellagui-mail: %s: %s: %s\n", a->cf.host, a->did_ready ? "connection lost" : "could not connect", a->fail);     /* (into the session's log) */
        if (!a->did_ready)
            explicit_bzero(a->accts_pass[a->acur], sizeof(a->accts_pass[a->acur]));       /* (a refused one is not tried again) */
        imap_close(&a->im);
        a->phase = PH_FAILED;
        a->loading = a->loading_body = false;
        offline_enter(a);
        a->win.redraw = true;
        return;
    }
    if (a->im.state == IMAP_READY && !a->did_ready) {
        a->did_ready = true;
        a->phase = PH_ONLINE;
        if (a->pend_save) {
            if (pass_save(a, a->pend_pass))
                a->pass_file = true;
            else
                say(a, tr("The password could not be kept"));
            a->pend_save = false;
        }
        explicit_bzero(a->pend_pass, sizeof(a->pend_pass));
        a->last_noop = now_ms();
        imap_cmd(&a->im, on_list, mkctx(a, 0, 0), "LIST \"\" \"*\"");
        a->win.redraw = true;
    }
    if (a->phase == PH_ONLINE && a->counts_due && !imap_busy(&a->im)) {
        a->counts_due = false;
        ask_counts(a);
    }
    if (a->phase == PH_ONLINE && !imap_busy(&a->im) && now_ms() - a->last_noop > NOOP_MS)
        look_for_mail(a, false);
}

/* ---- a letter asked for from outside (a click on a notification) ---- */

static bool window_file(char *out, size_t n, const char *end)
{
    const char *dir = getenv("XDG_RUNTIME_DIR"), *d = getenv("WAYLAND_DISPLAY");
    const char *sl = d ? strrchr(d, '/') : NULL;
    return dir && *dir && (size_t)snprintf(out, n, "%s/mellagui-mail-%s.%s", dir, sl ? sl + 1 : d && *d ? d : "0", end) < n;
}

/* true: a Mail window of this session is open already and has been told. Else this one keeps the lock (while it runs) and remembers where wishes come. */
static bool hand_over(struct app *a, int acct, uint32_t uid)
{
    char lock[PATH_MAX];
    if (!window_file(lock, sizeof(lock), "lock") || !window_file(a->want_path, sizeof(a->want_path), "open")) {
        a->want_path[0] = 0;
        return false;
    }
    int fd = open(lock, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0 || flock(fd, LOCK_EX | LOCK_NB) == 0)
        return false;                                           /* (fd stays open: the lock is this window's) */
    close(fd);
    if (!uid)
        return false;                                           /* (a second window asked for by hand is given) */
    int out = open(a->want_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (out < 0)
        return false;
    dprintf(out, "%d %u\n", acct, uid);
    close(out);
    return true;
}

static void want_set(struct app *a, int acct, uint32_t uid)
{
    a->want_acct = acct;
    a->want_role = -1;
    a->want_uid = uid;
    a->want_looked = false;
    a->want_ms = now_ms();
}

/* Every turn of the loop: a wish that was left, and the way to the letter - its account, INBOX, the server's news, the letter. */
static void want_poll(struct app *a)
{
    int fd = a->want_path[0] ? open(a->want_path, O_RDONLY | O_CLOEXEC) : -1;
    if (fd >= 0) {
        char t[40] = "";
        ssize_t r = read(fd, t, sizeof(t) - 1);
        close(fd);
        int acct;
        unsigned uid;
        if (r > 0 && sscanf(t, "%d %u", &acct, &uid) == 2) {
            unlink(a->want_path);
            want_set(a, acct, uid);
        }
    }
    if (!a->want_uid)
        return;
    if (now_ms() - a->want_ms > 20000) {
        a->want_uid = 0;
        say(a, tr("The letter of the notification is not there any more"));
        return;
    }
    if (a->prompt != P_NONE)                                    /* (a card is open: nothing is taken from under the hands) */
        return;
    if (a->want_acct >= 0 && a->want_acct < a->nacct && a->want_acct != a->acur) {
        switch_account(a, a->want_acct);
        return;
    }
    if (a->phase != PH_ONLINE || a->loading || !a->nfo)
        return;
    int inbox = role_folder(a->fo, a->nfo, a->want_role >= 0 ? a->want_role : UNI_INBOX);
    if (inbox < 0)
        return;
    if (a->fsel != inbox || a->feed >= 0 || a->found) {
        select_folder(a, inbox);
        return;
    }
    int i = find_uid(a, a->want_uid);
    if (i < 0) {
        if (!a->want_looked && a->exists >= 0 && !imap_busy(&a->im)) {
            a->want_looked = true;
            look_for_mail(a, false);
        }
        return;
    }
    a->want_uid = 0;
    thread_show(a, i, true);
    open_message(a, i);
    rows_build(a);
    int k = row_of(a, i), vis = LM_MAX(1, (a->win.bh - STAT_H - HEAD_H - 2 * PAD - 30) / ROW_H);
    if (k >= 0 && (k < a->mtop || k >= a->mtop + vis))
        a->mtop = k;
    a->win.redraw = true;
}

int main(int argc, char **argv)
{
    wlwin_hidpi();
    lm_theme_load_env();
    signal(SIGPIPE, SIG_IGN);
    if (argc >= 5 && !strcmp(argv[1], "--alert"))
        return alert_send(argv[2], argv[3], argv[4], argv + 5, argc - 5);
    if (argc == 2 && !strcmp(argv[1], "--watch")) {             /* new mail, without a window (mailwatch.h) */
        struct app *tmp = calloc(1, sizeof(*tmp));
        if (!tmp)
            return 1;
        conf_path(tmp);
        char cp[PATH_MAX];
        snprintf(cp, sizeof(cp), "%s", tmp->conf_path);
        free(tmp);
        return mw_run(watch_accounts, cp);
    }
    int win_w = 1180, win_h = 720, open_acct = 0;
    uint32_t open_uid = 0;
    for (int i = 1; i < argc; i++) {
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(argv[i], "--selftest"))
            return selftest();
        if (!strcmp(argv[i], "--open") && i + 2 < argc) {       /* a letter of INBOX: what a click on a notification asks */
            open_acct = atoi(argv[++i]);
            open_uid = (uint32_t)strtoul(argv[++i], NULL, 10);
            continue;
        }
        if (!strcmp(argv[i], "--size") && v && sscanf(v, "%dx%d", &win_w, &win_h) == 2 && win_w >= 500 && win_h >= 300) {
            i++;
        } else {
            fprintf(stderr, "usage: mellagui-mail [--size WxH] [--open ACCOUNT UID] | --watch | --selftest\n");
            return 2;
        }
    }
    static struct app a;
    a.adr = a.fdr = -1;
    if (hand_over(&a, open_acct, open_uid))
        return 0;
    g_dump = getenv("MELLAGUI_MAIL_DUMP");
    mc_trim(MC_LIMIT);
    signal(SIGCHLD, SIG_DFL);
    a.hover = a.rail_hover = -1;
    a.fsb_grab = a.nsb_grab = a.lsb_grab = a.bsb_grab = -1;
    a.msel = a.fsel = a.feed = -1;
    a.f_hover = a.f_down = a.help_hover = a.help_down = a.ask_hover = a.ask_down = -1;
    a.pc_fd = -1;
    a.acc_hover = -1;
    a.uni = -1;
    a.edit_pending = -1;
    a.want_role = -1;
    a.c_grab = a.c_hover = a.c_down = a.split_grab = a.split_hover = -1;
    conf_path(&a);
    conf_read(&a);
    watch_start(&a);
    wlrail_init(&a.ran);
    wlhelp_init(&a.help, HELP, WLHELP_N(HELP));
    wlpicker_init(&a.pk, NULL);
    a.pk.multi = true;
    wlarea_init(&a.b_note);
    a.b_note.max = sizeof(a.b_e.note) - 1;
    a.b_ngrab = -1;
    wlarea_init(&a.f_sig);
    wlarea_init(&a.c_srca);
    a.f_sig.max = SIG_MAX;
    static const struct wlwin_ops ops = { .paint = paint, .pointer = pointer_event, .keyboard = keyboard_event, .global = global_event, .close = may_close, .menu = menu_event };
    if (wlwin_connect(&a.win, "mellagui-mail", &ops, &a) < 0)
        return 1;
    if (wlwin_open(&a.win, N_("Mail"), "mellagui.mail", win_w, win_h, 760, 460) < 0)
        return 1;
    wlclip_attach(&a.clip, &a.win);
    wlclip_accept_drops(&a.clip, on_drop, &a);
    a.card_on = deskcard_pid("mail") != 0;
    begin_account(&a);
    if (open_uid)
        want_set(&a, open_acct, open_uid);
    rules_load(&a);
    feeds_load(&a.feeds);
    a.last_feeds = now_ms();
    feeds_refresh_all(&a.feeds);
    while (a.win.running) {
        if (now_ms() - a.last_feeds > FEED_EVERY_MS) {
            a.last_feeds = now_ms();
            feeds_refresh_all(&a.feeds);
        }
        if (feeds_poll(&a.feeds)) {
            feeds_tell(&a);
            if (a.feed >= 0)
                feed_list(&a);
            a.win.redraw = true;
        }
        if (now_ms() - a.card_checked > 3000) {
            a.card_checked = now_ms();
            bool on = deskcard_pid("mail") != 0;
            if (on != a.card_on) {
                a.card_on = on;
                a.win.redraw = true;
            }
        }
        mark_poll(&a);
        want_poll(&a);
        passcmd_poll(&a);
        oauth_tick(&a);
        if (a.edit_pending >= 0) {
            int i = a.edit_pending;
            a.edit_pending = -1;
            if (i != a.acur)
                switch_account(&a, i);
            open_account_card(&a, true);
            a.f_tab = a.edit_tab;
            card_focus_enter(&a);
            a.win.redraw = true;
        }
        card_tick(&a);
        watch_connection(&a);
        compose_poll(&a);
        autosave_tick(&a);
        detect_poll(&a);
        if (mh_poll(&a.mh))
            a.win.redraw = true;
        if (a.msg[0] && now_ms() - a.msg_ms >= 4000 && now_ms() - a.msg_ms < 4300)
            a.win.redraw = true;
        struct wlrail R;
        rails(&a, &R);
        int timeout = wlrail_loop(&a.win, &a.ran, &R, a.rail_hover, -1);
        int want = a.phase == PH_PASSCMD || (a.phase == PH_CONNECTING || a.phase == PH_ONLINE) ? (imap_busy(&a.im) ? 50 : 1000) : 1000;
        if (a.msg[0] && now_ms() - a.msg_ms < 4300)
            want = LM_MIN(want, 300);
        if (a.read_uid)
            want = LM_MIN(want, (int)LM_CLAMP(a.read_at - now_ms(), 10, 1000));
        if (a.bon || a.phase == PH_PASSCMD || a.oa.state != OAUTH_IDLE || a.sending || a.au.pid || mh_busy(&a.mh) || feeds_busy(&a.feeds))
            want = 50;
        if (timeout < 0 || timeout > want)
            timeout = want;
        if ((a.sending && a.sm.wlen) || a.im.wlen)              /* a big message goes out: the pipe is filled again soon */
            timeout = 2;
        int fd = a.sending ? smtp_fd(&a.sm) : a.phase == PH_CONNECTING || a.phase == PH_ONLINE ? imap_fd(&a.im) : -1;
        if (!wlwin_step_fd(&a.win, timeout, fd))
            break;
    }
    mailauto_cancel(&a.au);
    oauth_wipe(&a.oa);
    if (a.sending)
        smtp_close(&a.sm);
    mh_close(&a.mh);
    compose_free(&a);
    feeds_free(&a.feeds);
    wlarea_free(&a.f_sig);
    wlarea_free(&a.c_srca);
    wlarea_free(&a.b_note);
    wlpicker_free(&a.pk);
    free(a.out_msg);
    bg_stop(&a);
    explicit_bzero(a.accts_pass, sizeof(a.accts_pass));
    if (a.phase == PH_CONNECTING || a.phase == PH_ONLINE)
        imap_close(&a.im);
    reset_account_data(&a);
    wlwin_destroy(&a.win);
    return 0;
}
