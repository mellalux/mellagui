/*
 * mellagui-files - a two-pane file manager for MellaGUI, in the spirit of Norton / Midnight Commander.
 *
 *   mellagui-files [DIR]          two panes, both starting in DIR (default: the home directory)
 *   mellagui-files --selftest     listing, sorting, classification, copy / move / delete and the preview without a display
 *
 * Each pane lists a folder: folders first, then files, sorted by name without regard to case (click the Name / Size / Modified label in the pane's
 * header, or Ctrl+1 / Ctrl+2 / Ctrl+3, to sort by that column; the same again turns the order round); ".." goes up. The pane with the
 * highlighted bar is the active one. One of the two panes can show a preview of the file under the cursor of the other (F3, Ctrl+Q or
 * the Preview button): text, a hex dump of binary files, a picture, or the inside of a folder.
 * Above the panes: Back and Forward (Alt+Left / Right, the mouse's side buttons), the path of the active pane as buttons (a click on its empty
 * part asks for a path), Places (Ctrl+G: the sidebar with the user's folders, the trash, the disks and the network servers) and Split (Ctrl+S:
 * one pane or two). Places of one's own: Ctrl+D (this folder), a folder's right-click menu, or a folder dragged onto the sidebar; a right
 * click on a place takes it out, and brings back what was taken out. Icons (Ctrl+I) shows the active pane as a grid of icons with small copies of the pictures; their size: the slider in
 * the status line, Ctrl+plus / minus / 0 or Ctrl+wheel. There the arrows move in the grid (Enter opens, Backspace goes up).
 * Each pane has tabs: Ctrl+Shift+T (the same folder), a middle click or "Open in new tab" on a folder or a place, Ctrl+W or a tab's x closes,
 * Ctrl+Tab / Ctrl+PageUp / Down / Alt+1..9 switch; a tab can be dragged along its bar, to the other pane, or out of the window (a window of its own).
 * With the navigation bar the function key buttons are right under the two panes and show only while Split is on (the keys work always).
 * F12 or the bar's Terminal button: a terminal under the panes (termpanel.h) that follows the active pane's folder; while it has the keyboard
 * every key but F12 / Shift+F12 is the shell's (Ctrl+Shift+C / V copy and paste, Ctrl+plus / minus / 0 the text's size). A press elsewhere gives
 * the keyboard back; its title is dragged to make it taller; `exit` closes it.
 * Ctrl+F or the bar's magnifier: search the active pane's folder and below (fsearch.h). A line over the pane takes a part of a name (* and ?: a
 * pattern), with switches "Contents" (inside the files too) and "Home" (the whole home folder; the magnifier again ends it); what is found fills the pane as it comes, and F3 /
 * F4 / F5 / F6 / F8, marks and drags work on it. Enter or Down: the keyboard to the list; Enter opens, Ctrl+Enter shows a hit in its folder, Esc
 * or Backspace ends the search.
 *
 * Keys: Tab switches the active pane; Up / Down / PageUp / PageDown / Home / End move; Enter or Right opens (a folder: goes in; png / jpg /
 * ppm and mp4 videos: mellagui-view; text: mellagui-edit; a program (an ELF file you may execute): it is started in this folder; other binary files are not opened); Backspace / Left / Alt+Up goes to the parent folder;
 * Insert or Space marks the file and moves down; F1 help, F2 rename, F3 preview, F4 edit, F5 copy, F6 move, F7 new folder,
 * F8 (or Delete) delete into the trash (Shift+F8 / Shift+Delete: for good; Ctrl+B opens the trash, Alt+R puts the marked files in it back, Ctrl+E empties it), F9 terminal here, F10 quit; copy / move / delete work on the marked
 * files, else on the one under the cursor, copy and move go to the folder shown in the other pane (editable first, Tab completes names) and
 * ask before they replace an existing file (Enter replaces, S skips the ones that exist, Esc cancels; folders are never replaced), delete asks first. They run in a thread: the window stays alive, the status line shows the progress and Esc
 * cancels. Ctrl+Z (the Undo button, or Undo in the menu of the list's empty part) takes back the last copy, move, rename, new folder, delete to the
 * trash or put back, Ctrl+Shift+Z / Ctrl+Y does it again (see enum ukind); a delete for good cannot be undone.
 * Network drives: the Network button / Ctrl+N shows "smb://" (the servers you connected to, the router when there is one, and
 * "Connect to a server..."; Ctrl+K asks for a name, user@name or "name legacy"). A server's shares are folders, and everything works there as on
 * a local disk (F2 / F5 / F6 / F7 / F8, a file opens as a copy) through smbclient: nothing is mounted, no root is needed. Servers are kept in
 * network.conf (never the password); a login is asked for when the guest is refused. Delete in the list of servers forgets one.
 * Ctrl+H hidden files, Ctrl+R reread, Ctrl+T terminal here, Ctrl+L type a path, Shift+Up / Down scroll the preview, a letter jumps
 * to the next name starting with it, Esc clears the message. Mouse: click selects (and activates the pane), double click opens, wheel
 * scrolls the pane under the pointer, the round buttons at the top and bottom do what their names say.
 */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <linux/input-event-codes.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "labelwrap.h"
#include "img.h"
#include "ffaudio.h"
#include "ffdec.h"
#include "ffpipe.h"
#include "mdview.h"
#include "sftp.h"
#include "smb.h"
#include "netstream.h"
#include "netstream_url.h"
#include "videoname.h"
#include "metrics.h"
#include "pathcomp.h"
#include "theme.h"
#include "font.h"
#include "keymap.h"
#include "protocol.h"
#include "uikit.h"
#include "wlc.h"
#include "util.h"
#include "archread.h"
#include "certread.h"
#include "elfread.h"
#include "dataread.h"
#include "../src/exif.h"
#include "fontread.h"
#include "pdfread.h"
#include "initree.h"
#include "json.h"
#include "parquet.h"
#include "zstddec.h"
#include "sqliteread.h"
#include "syntax.h"
#include "tomltree.h"
#include "xlsxread.h"
#include "xmltree.h"
#include "yamltree.h"
#include "mediakeys.h"
#include "fplaces.h"
#include "ficons.h"
#include "fthumbs.h"
#include "wlpop.h"
#include "fsearch.h"
#include "termpanel.h"
#include "wlcard.h"
#include "wlrail.h"
#include "wlclip.h"
#include "wltext.h"
#include "wltabs.h"
#include "wlwin.h"
#include "../src/lang.h"

#define MAX_ENTRIES 100000
#define ROW_H 18
#define NAV_H 34                           /* the navigation bar above the panes (rail layout) */
#define TOOL_H (g_rails ? (g_nav ? NAV_H : 0) : 30)
#define PLACES_W 156                       /* the Places sidebar ... */
#define PLACES_MIN_WIN 700                 /* ... which a narrower window leaves out */
#define PLACES_MAX 48
#define HIST_MAX 64                        /* the folders a pane can go back through */
#define ISIZE_MIN 32                       /* the icon view's sizes, in steps of 8 */
#define ISIZE_MAX 128
#define ISIZE_DEF 64
#define ZOOM_W 96                          /* the size slider at the right end of the status line */
#define TAB_MAX 10                         /* the tabs of one pane */
#define FIND_H 28                          /* the line of a search, over a pane */
#define FIND_WAIT 300                      /* ms after the last letter the search starts */
#define TERM_MIN_H 90                      /* the terminal panel under the panes: its least height, the height it starts with */
#define TERM_DEF_H 190
#define HEAD_H 22
#define NET_PREFIX "smb://"                /* the list of servers; a Windows share is smb://SERVER/SHARE/..., an SSH server sftp://SERVER/abs/path */
#define SFTP_PREFIX "sftp://"
#define SFTP_TAG " (sftp)"                 /* how the list of servers marks an SSH server (a name may be both) */
#define STATUS_H 20
#define FKEY_H 30
#define COL_BG (lm_theme.background)
#define COL_FG (lm_theme.text_soft)
#define COL_DIM (lm_theme.text_dim)
#define COL_DIR (lm_theme.accent)
#define COL_SEL (lm_theme.button_hover)
#define COL_SEL_IDLE (lm_theme.bar)
#define COL_BAR (lm_theme.bar)
#define COL_BTN (lm_theme.control)
#define COL_BTN_ON (lm_theme.button_hover)
#define COL_WARN (lm_theme.caution)
#define COL_MARK (lm_theme.warn)
#define COL_EXEC (lm_theme.ok)
#define COL_PIC (lm_theme.picture)
#define COL_ERR (lm_theme.error)

#define PREVIEW_MAX_BYTES (2 * 1024 * 1024)               /* a text is read up to this much; the preview scrolls over all of it */
#define PREVIEW_MAX_LINES 40000
#define PREVIEW_MAX_IMAGE (40u << 20)
#define HEX_BYTES (16 * 1024)

struct entry {
    char *name;
    bool dir;
    bool broken;                        /* a link to nothing */
    bool hidden;
    bool exec;                          /* a file somebody may run */
    bool marked;                        /* Insert / Space: the file takes part in copy, move and delete */
    off_t size;
    time_t mtime;
    char *note;                         /* a search hit in a file's contents: the line (else NULL) */
};

/* A pane that shows what a search found: its entries are paths below `cwd`. */
struct found {
    char query[200];                    /* the field of the bar */
    bool contents, home;                /* look inside the files too; search the home folder instead of `origin` */
    char origin[PATH_MAX];              /* where the pane was: it goes back there ... */
    char origin_sel[NAME_MAX + 1];      /* ... with the cursor on this */
    struct fsearch *run;                /* the walk, NULL when none runs */
    struct fsearch_stats st;
    int64_t due;                        /* the field changed: search at this time (0 = nothing waits) */
    int64_t painted;
};

enum sortkey { SORT_NAME, SORT_SIZE, SORT_TIME };
enum { VIEW_LIST, VIEW_ICONS };

/* One folder listing with its cursor. */
struct pane {
    char cwd[PATH_MAX];
    int view;                           /* VIEW_LIST (rows with size and date) or VIEW_ICONS (a grid); `top` is the first visible row, in the grid the first of a line */
    int sort;                           /* enum sortkey: the column the list is sorted by ... */
    bool sort_desc;                     /* ... and the order is turned round */
    struct entry *e;
    int n, cap;
    struct found *found;                /* NULL: a folder; else search results below cwd */
    int sel, top;
    bool sb_drag;                       /* the scroll bar's thumb is being dragged ... */
    int sb_grab;                        /* ... held this many pixels below its top */
    uint32_t last_click_ms;
    int last_click_row;
    int range_from, range_end;          /* Shift: the row a run of marks starts at, and where the cursor was left by it */
};

enum pv_kind { PV_NONE, PV_TEXT, PV_HEX, PV_IMAGE, PV_DIR, PV_ERROR, PV_VIDEO_WAIT, PV_VIDEO, PV_MARKDOWN, PV_AUDIO, PV_TABLE, PV_JSON, PV_FONT };     /* PV_VIDEO: a picture out of a video (img), PV_VIDEO_WAIT: it is on its way */

/* One node of a JSON tree, flat in document order: `end` = the index after its last descendant, `open` = its children are shown. */
struct jrow {
    const struct json *n;
    int depth, end, aidx;               /* aidx: the position in an array (-1: a member of an object, or the root) */
    bool open;
};

/* What the preview pane shows: the file under the cursor of the active pane. */
struct preview {
    char want[PATH_MAX];                /* the path asked for ("" = nothing) */
    bool loaded;                        /* `kind` and the rest belong to `want` */
    int64_t due;                        /* a picture is decoded only when the cursor has rested for a moment */
    enum pv_kind kind;
    char title[NAME_MAX + 1];
    char info[160];
    char **lines;                       /* PV_TEXT / PV_HEX / PV_DIR / PV_ERROR / PV_FONT */
    int imgrows;                        /* PV_FONT: the first lines are blank: the sample picture (`img`) lies over them */
    int nlines;
    char **dbname;                      /* PV_TABLE of a SQLite file: the tables, the one shown (`dbtab`), and the strip of names above it (`tabrows` lines) */
    uint32_t *dbroot;
    char **dbsql;
    int ndb, dbtab, tabrows;
    int dbkind;                         /* what the strip names: 0 the tables of a SQLite file, 1 the sheets of an Excel workbook */
    struct json *jroot;                 /* PV_JSON: the tree, its nodes in document order (`jr`) and the rows shown (`jvis`: indexes into `jr`, one per line) */
    struct jrow *jr;
    int njr;
    int *jvis;
    int left;                           /* PV_TABLE: characters scrolled out at the left */
    int tcols, trows;                   /* PV_TABLE: the table's columns and data rows (the header not counted); `lines` are its rows, ready to paint */
    const struct syn_lang *lang;        /* PV_TEXT: the syntax colours of the file (NULL: none) ... */
    uint8_t *hl_st;                     /* ... and the lexer's state at the start of every line (nlines + 1 of them) */
    int top;                            /* first visible line (PV_MARKDOWN: pixels scrolled down) */
    struct md_doc *md;                  /* PV_MARKDOWN: the page */
    struct ffaudio_info ai;             /* PV_AUDIO: what the file says (its picture is `img`) */
    uint64_t vdur;                      /* PV_VIDEO: its length in ms (0 = unknown) and whether it has a sound track */
    bool vaudio;
    long long net_size;                 /* a file of a network place: its size as the list says (set before preview_load) */
    char url[1200];                     /* ... a video there: the address it is read from (netstream.h), "" = `want` itself is read */
    int hold;                           /* ... and the connection that keeps the helper of that address running (when url is set) */
    char exif[8][200];                  /* PV_IMAGE: the lines of the picture's EXIF data (camera, exposure, time, place) shown under it */
    int nexif;
    struct lm_image img;                /* PV_IMAGE: the decoded picture ... */
    uint32_t *scaled;                   /* ... and a copy that fits the pane (rebuilt when the pane size changes) */
    int sw, sh;                         /* its size in the buffer's own pixels, made for the buffer scale scale_k */
    int scale_k;
};

/* The toolbar's buttons are a rail of round drops at the left (the function keys stay in their bar below, Norton style) and the questions of the file operations
 * are a modal card; `--bars` / MELLAGUI_FILES_RAIL=0 bring back the toolbar above and the line at the bottom, MELLAGUI_FILES_CARD=0 only the line. */
static bool g_rails = true;
static bool g_card = true;
#define RAILS_W (g_rails ? WLRAIL_W : 0)
/* With the rail come a navigation bar (back, forward, the path as buttons, Places, Split) and the Places sidebar; MELLAGUI_FILES_NAV=0 leaves them out. */
static bool g_nav = false;
static int g_tabs_h;                       /* the height of the strip of tabs over the panes: 0 while no pane that shows has two (tabs_sync) */
static int g_find_h;                       /* ... and of the line of a search: 0 while no pane that shows searches */

/* The folders a pane has shown, for Back and Forward: at[pos] is where it is. */
struct history {
    char *at[HIST_MAX];
    int n, pos;
};

/* The tabs of a pane. The one that shows (`cur`) lives in app.pane[] and app.hist[], its slot here is empty; switching swaps. */
struct tabset {
    int n, cur;                         /* (n = 0 counts as 1: just the pane) */
    struct pane saved[TAB_MAX];
    struct history hist[TAB_MAX];
};
enum prompt { P_NONE, P_GOTO, P_COPY, P_MOVE, P_MKDIR, P_RENAME, P_DELETE, P_DELETE_HARD, P_EMPTY, P_CONNECT, P_NETUSER, P_NETPASS, P_REPLACE };
enum replace_mode { REP_ASK, REP_REPLACE, REP_SKIP };                  /* what a copy / move does with files that exist at the destination */

/* The prompts that are a yes / no question (no text field). */
static bool prompt_is_question(enum prompt k)
{
    return k == P_DELETE || k == P_DELETE_HARD || k == P_EMPTY || k == P_REPLACE;
}

enum job_kind { J_COPY, J_MOVE, J_DELETE, J_TRASH, J_RESTORE };

struct job_item {
    char src[PATH_MAX];
    char dst[PATH_MAX];                 /* copy / move: where it goes */
    bool replace;                       /* copy / move: dst is a file that exists and the user said it may be replaced */
    bool ok;                            /* set by the thread: this one was done (J_TRASH: dst is then the name it got in the trash) */
    int ref;                            /* an undo / redo: the pair of the action (struct uact) this item is for */
};

/* What Ctrl+Z can take back. Every action is a list of pairs: `to` is where things are after it, `from` where they were before it.
 *   U_COPY     from = the original, to = the copy           undo: the copy goes to the trash (it may have been changed); redo: copied again
 *   U_MOVE     from = the old place, to = the new place     (also F2's rename, U_RENAME) undo / redo: moved back / again
 *   U_MKDIR    to = a folder that was made (from = NULL)    undo: removed when it is still empty (the deepest first); redo: made again
 *   U_TRASH    from = the old place, to = the trashed file  undo: put back from the trash; redo: into the trash again (to is the new name)
 *   U_RESTORE  from = the trashed file, to = the old place  undo: into the trash again (from is the new name); redo: put back again
 * A delete for good, emptying the trash, a replaced file and the network cannot be taken back and are not recorded. Undo never replaces
 * anything: a name that is taken again is left as it is and said. */
enum ukind { U_COPY, U_MOVE, U_RENAME, U_MKDIR, U_TRASH, U_RESTORE };
#define UNDO_MAX 64                     /* actions kept on each side */

struct upair { char *from, *to; };
struct uact {
    enum ukind kind;
    int n, cap;
    struct upair *it;
};

/* A copy, move or delete that runs in its own thread while the window keeps going. The thread works through `items`; the window
 * reads the counters to draw the progress and sets `cancel` when Esc is pressed. `units` are bytes for copy, move and trash, and files
 * and folders for a real delete. */
struct job {
    enum job_kind kind;
    struct job_item *items;
    int n;
    char trash[PATH_MAX];               /* J_TRASH: the Trash folder */
    _Atomic long long total, done;      /* units */
    _Atomic int items_done;
    _Atomic bool cancel, finished;
    pthread_mutex_t mu;                 /* guards current and first_err */
    char current[NAME_MAX + 1];
    char first_err[PATH_MAX + 200];
    int ok, failed;                     /* set by the thread before `finished` */
    int pane;                           /* the pane the names came from (its marks are cleared when the job is over) */
    bool emptying;                      /* "Empty": a J_DELETE of everything in the trash (its info files included) */
    int nfiles;                         /* ... and how many of the items are trashed files (what the message counts) */
    int requested;                      /* how many things were asked for */
    int planned_skips;                  /* items left out while planning (they exist, are the same, ...) */
    char first_skip[PATH_MAX + 200];
    char target[PATH_MAX];              /* for the message */
    int hist;                           /* 0 an operation of the user (recorded for undo), 1 an undo, 2 a redo */
    struct uact *hact;                  /* an undo / redo: the action it works on (taken off its list while the job runs) */
    pthread_t thread;
    bool threaded;
};

/* A video that plays in the preview pane: ffmpeg delivers pictures of the size the pane shows (`fd`), the clock is the sound file's (`snd_*` of struct app). */
struct vplay {
    struct ffdec *fd;
    uint32_t *fbuf;                     /* the picture being collected (fw x fh) */
    uint32_t *cur;                      /* the picture shown (cw x ch); `shown` says it belongs to the playing video */
    int fw, fh, cw, ch;
    int tw, th;                         /* the size the pane wants, in the buffer's own pixels (set by painting) */
    size_t fhave;
    bool fready, wait_first, shown;     /* wait_first: the clock stands still until the first picture is there */
    uint64_t fbase, fidx;               /* the picture number fidx is due at fbase + fidx * 1000 / VP_FPS ms */
    int64_t started, last_clock;
    char err[120];
};

struct app {
    struct wlwin win;
    struct vplay vp;
    int split;                          /* per mille of the width the left pane has (the divider can be dragged) */
    bool split_drag;
    uint32_t div_click_ms;              /* the last press on the divider (a double click resets it) */
    bool pv_selecting;                  /* the button is down on a Markdown page: the pointer extends the selection */
    uint32_t pv_click_ms;               /* the last press on the page and the number of presses in a row (2: a word, 3: a line) */
    int pv_clicks;
    int pv_idx;                         /* the pane that shows the page */
    int cbtn_down;                      /* the card: the button held down, -1 = none */
    struct wlrail_anim ran[1];          /* the springs of the rail */
    bool pv_sb_drag;                    /* the preview's scroll bar thumb is held ... */
    int pv_sb_grab;                     /* ... this many pixels below its top */
    struct ffaudio *snd;                /* the sound of the previewed file (a sound file's preview has Play) */
    char snd_path[PATH_MAX];            /* the file it belongs to ("" = none) */
    uint64_t snd_len, snd_pos, snd_t0;  /* ms: its length, where it is (paused) or was (playing), when it (re)started */
    bool snd_playing, snd_dead;
    bool snd_chain;                     /* a player key moved the cursor while a sound played: the next sound file starts when its preview is there */
    int snd_player;                     /* an index of ffaudio_player_name */
    struct pane pane[2];
    int act;                            /* the active pane */
    bool dual;                          /* two panes (always) */
    bool one;                           /* ... of which only the active one is shown (Split off) ... */
    bool no_places;                     /* ... and whether the Places sidebar was switched off */
    int places_top;                     /* pixels the sidebar is scrolled */
    char menu_place[PATH_MAX];          /* the place the sidebar's right-click menu is about */
    bool drop_places;                   /* something is dragged over the sidebar */
    int64_t places_ms;                  /* when the list of places was made */
    int isize;                          /* the icon view's icons, in pixels (both panes) */
    bool zoom_drag;                     /* the size slider is held */
    struct history hist[2];
    struct tabset tabs[2];
    struct termpanel *tp;               /* the terminal under the panes (NULL until it is first opened) */
    bool term_on, term_focus;           /* the panel shows; it has the keyboard */
    int term_want_h, term_zoom;         /* the height asked for; the size of its text */
    bool term_resize, term_wait;        /* its title is dragged; a cd is waiting for its moment */
    int term_grab;
    bool kbd_out;                       /* the window does not have the keyboard */
    bool find_focus;                    /* the field of the active pane's search has the keyboard */
    struct wltabs_drag tdrag;           /* a tab is being dragged ... */
    int tdrag_pane;                     /* ... of this pane */
    bool hist_moving;                   /* go_to is Back / Forward: nothing is added to the history */
    bool preview;                       /* the pane that is not active shows a preview */
    bool show_hidden;
    int rep_mode;                       /* enum replace_mode: do_copy_move asks (REP_ASK) when files exist, else does what the answer said */
    bool rep_move;                      /* the copy / move that is waiting for the answer of P_REPLACE ... */
    char rep_where[PATH_MAX];           /* ... its destination ... */
    int rep_count;                      /* ... how many files exist there ... */
    char rep_first[NAME_MAX + 1];       /* ... and the first one's name */
    bool rep_drop;                      /* ... it is a drop of files from another program (rep_paths into rep_target, the pane rep_pane), not a copy of the marked ones */
    char **rep_paths;
    int rep_npaths, rep_pane;
    char rep_target[PATH_MAX];
    bool help;
    struct {                            /* the selection frame: a press beside the names, then a drag (band_*) */
        bool armed, on;                 /* the button is down there / the pointer has moved: the frame is up */
        bool *base;                     /* the marks the frame is added to (Ctrl or Shift held at the press; NULL: none) */
        int pane, n;                    /* ... its pane and how many entries that had */
        int x, y;                       /* where it started; y counts from the top of the whole list, so it stays when the list scrolls */
    } band;
    struct wlpop pop;                   /* the pointer resting on a picture shows it big */
    enum prompt prompt;
    int menu_kind;                      /* the right-click menu that is showing: 0 none / the prompt's field, 1 a file's, 2 an empty place's, 3 a Markdown page's */
    char pbuf[PATH_MAX];
    char net_pending[PATH_MAX];         /* the network place that wants a login (P_NETUSER / P_NETPASS) ... */
    char net_user[64];                  /* ... the user name typed so far ... */
    int net_pane;                       /* ... and the pane that asked */
    struct wlclip clip;                 /* the clipboard of the text prompts (Ctrl+V / C / X, the right-click menu), and the drag of files out */
    int drag_pane_clicked;              /* (the pane of that click) */
    bool click_unmarks;                 /* a plain click on a marked row: the marks go when the button is let go, unless it became a drag */
    bool drag_armed;                    /* a button went down on a file row: moving 6 pixels with it held starts a drag of the files ... */
    int drag_pane, drag_row, drag_x, drag_y;    /* ... of this pane's row, pressed at this place */
    int ino_fd;                         /* inotify: the folders of the two panes are watched, so what other programs do to them shows (-1 none) ... */
    int ino_wd[2];
    char ino_dir[2][PATH_MAX];          /* ... the folder each watch is on ("" none) ... */
    int64_t ino_due;                    /* ... and when the folders are read again after a change (0 = nothing waits) */
    bool drag_live;                     /* our files are in a drag to another program: when it ends (they may have been MOVED there, by that program, a moment later) the folders are read again ... */
    int64_t reread_at;                  /* ... at this time, and once more later (0 = none) */
    int reread_n;
    bool drop_on;                       /* files from another program (the desktop, a browser) are dragged over the window: the pane / folder row they would go to is lit */
    int drop_pane, drop_row;            /* ... that pane, and the row of a folder in it (-1: the pane's own folder) */
    char msg[300];
    int64_t msg_until;
    int rows_visible;
    struct preview pv;
    struct job *job;                    /* the running copy / move / delete, or NULL */
    struct uact *undo[2][UNDO_MAX];     /* [0] what Ctrl+Z takes back, [1] what Ctrl+Shift+Z / Ctrl+Y does again; the newest last */
    int nundo[2];
    bool sync_jobs;                     /* the selftest: do the work in the calling thread */
    double px, py;
    int hover;                          /* round button under the pointer: 0..N_TOOL-1 toolbar, 100 + n function key bar */
    uint32_t rep_code;
    int64_t rep_next;
    int rep_rate, rep_delay;
};

static bool is_net(const char *path);
static int net_list(struct pane *p, const char *dir, bool hidden, char *err, size_t errsz);
static void net_join(const char *dir, const char *name, char *out, size_t n);

static struct pane *cur(struct app *a)
{
    return &a->pane[a->act];
}

static struct pane *other(struct app *a)
{
    return &a->pane[a->dual ? 1 - a->act : 0];
}

/* ---- listing ------------------------------------------------------------------------------------------------------------ */

static void entries_free(struct pane *p)
{
    for (int i = 0; i < p->n; i++) {
        free(p->e[i].name);
        free(p->e[i].note);
    }
    p->n = 0;
}

static int g_sort_key = SORT_NAME;              /* what entry_cmp sorts by (set around a qsort by entries_sort) */
static bool g_sort_desc;
static bool g_sort_base;                        /* the names are paths (search results): the last part counts */

static const char *base_of(const char *name)
{
    const char *s = strrchr(name, '/');
    return s && s[1] ? s + 1 : name;
}

static int name_cmp(const struct entry *x, const struct entry *y)
{
    int c = g_sort_base ? strcasecmp(base_of(x->name), base_of(y->name)) : 0;
    if (!c)
        c = strcasecmp(x->name, y->name);
    return c ? c : strcmp(x->name, y->name);
}

/* Folders always come first. Within a group the column decides (a folder has no size: folders go by name then), the name breaks ties;
 * "turned round" reverses the column's order only, not the folders-first rule. */
static int entry_cmp(const void *pa, const void *pb)
{
    const struct entry *x = pa, *y = pb;
    if (x->dir != y->dir)
        return x->dir ? -1 : 1;
    int c = 0;
    if (g_sort_key == SORT_SIZE && !x->dir)
        c = x->size < y->size ? -1 : x->size > y->size;
    else if (g_sort_key == SORT_TIME)
        c = x->mtime < y->mtime ? -1 : x->mtime > y->mtime;
    if (g_sort_key == SORT_NAME)
        return g_sort_desc ? name_cmp(y, x) : name_cmp(x, y);
    if (c)
        return g_sort_desc ? -c : c;
    return name_cmp(x, y);
}

static void entries_sort(struct entry *e, int n, int key, bool desc)
{
    g_sort_key = key;
    g_sort_desc = desc;
    if (n)                                                              /* (an empty folder has no array at all) */
        qsort(e, (size_t)n, sizeof(e[0]), entry_cmp);
    g_sort_key = SORT_NAME;
    g_sort_desc = false;
}

static bool add_entry(struct pane *p, const char *name, bool dir, bool broken, bool exec, off_t size, time_t mtime)
{
    if (p->n >= MAX_ENTRIES)
        return false;
    if (p->n == p->cap) {
        int nc = p->cap ? p->cap * 2 : 64;
        struct entry *t = realloc(p->e, (size_t)nc * sizeof(*t));
        if (!t)
            return false;
        p->e = t;
        p->cap = nc;
    }
    char *d = strdup(name);
    if (!d)
        return false;
    p->e[p->n++] = (struct entry){ .name = d, .dir = dir, .broken = broken, .hidden = name[0] == '.', .exec = exec, .size = size, .mtime = mtime };
    return true;
}

/* Reads `dir` into the list (hidden files only when `hidden`). 0, or -1 with the reason in err; the old list stays then. */
static int list_dir(struct pane *p, const char *dir, bool hidden, char *err, size_t errsz)
{
    if (is_net(dir))
        return net_list(p, dir, hidden, err, errsz);
    DIR *d = opendir(dir);
    if (!d) {
        snprintf(err, errsz, tr("cannot open %s: %s"), dir, strerror(errno));
        return -1;
    }
    struct pane tmp = { 0 };
    struct dirent *de;
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
            continue;
        if (de->d_name[0] == '.' && !hidden)
            continue;
        char path[PATH_MAX + 1];
        if (snprintf(path, sizeof(path), "%s/%s", dir, de->d_name) >= (int)sizeof(path))
            continue;
        struct stat st;
        bool broken = false;
        if (stat(path, &st) < 0) {
            if (lstat(path, &st) < 0)
                continue;
            broken = true;
        }
        bool isdir = !broken && S_ISDIR(st.st_mode);
        add_entry(&tmp, de->d_name, isdir, broken, !isdir && !broken && (st.st_mode & 0111), st.st_size, st.st_mtime);
    }
    closedir(d);
    entries_sort(tmp.e, tmp.n, p->sort, p->sort_desc);
    entries_free(p);
    free(p->e);
    p->e = tmp.e;
    p->n = tmp.n;
    p->cap = tmp.cap;
    return 0;
}

static void pane_sort(struct pane *p)
{
    g_sort_base = p->found != NULL;
    entries_sort(p->e, p->n, p->sort, p->sort_desc);
    g_sort_base = false;
}

/* The folder a pane stands for (a search: where it was started). */
static const char *pane_dir(const struct pane *p)
{
    return p->found ? p->found->origin : p->cwd;
}

/* Row 0 is ".." (except in "/" and in search results), the rest are the entries. */
static bool has_up(const struct pane *p)
{
    return !p->found && strcmp(p->cwd, "/") != 0 && strcmp(p->cwd, NET_PREFIX) != 0;
}

static int rows(const struct pane *p)
{
    return p->n + (has_up(p) ? 1 : 0);
}

static const struct entry *row_entry(const struct pane *p, int row)
{
    int i = row - (has_up(p) ? 1 : 0);
    return i >= 0 && i < p->n ? &p->e[i] : NULL;
}

static struct entry *row_entry_rw(struct pane *p, int row)
{
    return (struct entry *)row_entry(p, row);
}

static const char *row_name(const struct pane *p, int row)
{
    const struct entry *e = row_entry(p, row);
    return e ? e->name : "..";
}

static int count_marked(const struct pane *p)
{
    int k = 0;
    for (int i = 0; i < p->n; i++)
        k += p->e[i].marked;
    return k;
}

/* ---- paths -------------------------------------------------------------------------------------------------------------- */

/* Collapses ., .. and repeated slashes of an absolute path (without touching the file system). */
static void normalize(const char *in, char *out, size_t outsz)
{
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", in);
    size_t len = 0;
    char *save = NULL;
    out[0] = 0;
    for (char *tok = strtok_r(tmp, "/", &save); tok; tok = strtok_r(NULL, "/", &save)) {
        if (!strcmp(tok, ".") || !*tok)
            continue;
        if (!strcmp(tok, "..")) {
            while (len > 0 && out[len - 1] != '/')
                len--;
            if (len > 0)
                len--;
            out[len] = 0;
            continue;
        }
        size_t tl = strlen(tok);
        if (len + 1 + tl + 1 > outsz)
            break;
        out[len++] = '/';
        memcpy(out + len, tok, tl + 1);
        len += tl;
    }
    if (!out[0])
        snprintf(out, outsz, "/");
}

static void join_path(const char *dir, const char *name, char *out, size_t outsz)
{
    char raw[PATH_MAX * 2];
    if (is_net(name) || (name[0] != '/' && is_net(dir))) {              /* a network place: no normalizing of "smb://" */
        net_join(dir, name, out, outsz);
        return;
    }
    if (name[0] == '/')
        snprintf(raw, sizeof(raw), "%s", name);
    else
        snprintf(raw, sizeof(raw), "%s/%s", dir, name);
    normalize(raw, out, outsz);
}

/* ---- what a file is ------------------------------------------------------------------------------------------------------- */

enum kind { K_IMAGE, K_VIDEO, K_AUDIO, K_ARCHIVE, K_PROGRAM, K_TEXT, K_BINARY, K_UNREADABLE };

static bool ext_is(const char *name, const char *ext)
{
    const char *dot = strrchr(name, '.');
    return dot && dot != name && !strcasecmp(dot + 1, ext);
}

/* The picture formats lm_img_load reads (PNG, JPEG, PPM / PNM, GIF (the first picture), BMP, ICO / CUR). */
static bool is_picture_name(const char *name)
{
    static const char *const exts[] = { "png", "jpg", "jpeg", "ppm", "pgm", "pbm", "pnm", "gif", "bmp", "ico", "cur", "svg", "tif", "tiff", "tga", "webp" };
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++)
        if (ext_is(name, exts[i]))
            return true;
    return false;
}

/* The archives the archiver (mellagui-archive) opens: they open there on Enter. */
static bool is_archive_name(const char *name)
{
    static const char *const exts[] = { "zip", "tar", "tgz", "gz", "xz", "txz", "bz2", "tbz2", "zst", "7z", "rar", "deb", "rpm", "a" };
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++)
        if (ext_is(name, exts[i]))
            return true;
    return false;
}

/* Images and videos by extension; everything else by looking at the first 4 KB: an ELF file that may be executed is a program, a NUL
 * byte means binary (an executable script stays text: it opens in the editor). */
static enum kind classify(const char *path)
{
    if (is_picture_name(path))
        return K_IMAGE;
    if (lm_video_name(path))
        return K_VIDEO;
    if (ffaudio_name_is_audio(path))
        return K_AUDIO;
    if (is_archive_name(path))
        return K_ARCHIVE;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return K_UNREADABLE;
    unsigned char buf[4096];
    ssize_t n = read(fd, buf, sizeof(buf));
    close(fd);
    if (n < 0)
        return K_UNREADABLE;
    if (n >= 4 && !memcmp(buf, "\x7f" "ELF", 4) && access(path, X_OK) == 0)
        return K_PROGRAM;
    if (lm_video_maybe(path) && lm_video_head(buf, (size_t)n))
        return K_VIDEO;
    return memchr(buf, 0, (size_t)n) ? K_BINARY : K_TEXT;
}

static void human_size(off_t size, char *out, size_t n)
{
    static const char *const unit[] = { "B", "KB", "MB", "GB", "TB" };
    double v = (double)size;
    int u = 0;
    while (v >= 1024.0 && u < 4) {
        v /= 1024.0;
        u++;
    }
    if (u == 0)
        snprintf(out, n, "%lld B", (long long)size);
    else
        snprintf(out, n, v < 10 ? "%.1f %s" : "%.0f %s", v, unit[u]);
}

/* ---- starting other programs ---------------------------------------------------------------------------------------------- */

/* The program `name` next to this binary when it exists, else whatever PATH has. */
static void sibling(const char *name, char *out, size_t outsz)
{
    char exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n > 0) {
        exe[n] = 0;
        char *slash = strrchr(exe, '/');
        if (slash) {
            snprintf(slash + 1, sizeof(exe) - (size_t)(slash + 1 - exe), "%s", name);
            if (access(exe, X_OK) == 0) {
                snprintf(out, outsz, "%s", exe);
                return;
            }
        }
    }
    snprintf(out, outsz, "%s", name);
}

/* Starts `prog [arg]` in `cwd`: a name is looked for next to this binary, then in PATH; a path (starts with "/") is run as it is, with
 * its output thrown away (it is somebody's program, not ours). false when it could not be executed (reported through a close-on-exec pipe). */
static bool launch(const char *prog, const char *arg, const char *cwd, char *err, size_t errsz)
{
    char path[PATH_MAX];
    bool foreign = prog[0] == '/';
    if (foreign)
        snprintf(path, sizeof(path), "%s", prog);
    else
        sibling(prog, path, sizeof(path));
    int pf[2];
    if (pipe2(pf, O_CLOEXEC) < 0) {
        snprintf(err, errsz, "pipe: %s", strerror(errno));
        return false;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(pf[0]);
        close(pf[1]);
        snprintf(err, errsz, "fork: %s", strerror(errno));
        return false;
    }
    if (pid == 0) {
        setsid();
        signal(SIGCHLD, SIG_DFL);                                       /* (ignored here, and exec would hand that on: a program that waits for its own children would get no status) */
        if (cwd && chdir(cwd) < 0) {
            int e = errno;
            if (write(pf[1], &e, sizeof(e)) < 0) {}
            _exit(127);
        }
        if (foreign) {
            int nul = open("/dev/null", O_RDWR);
            if (nul >= 0) {
                dup2(nul, 0);
                dup2(nul, 1);
                dup2(nul, 2);
                if (nul > 2)
                    close(nul);
            }
        }
        char *argv[3] = { path, (char *)arg, NULL };
        execvp(path, argv);
        int e = errno;
        if (write(pf[1], &e, sizeof(e)) < 0) {}
        _exit(127);
    }
    close(pf[1]);
    int e = 0;
    ssize_t k = read(pf[0], &e, sizeof(e));
    close(pf[0]);
    if (k == (ssize_t)sizeof(e)) {
        waitpid(pid, NULL, 0);
        snprintf(err, errsz, tr("cannot start %s: %s"), prog, strerror(e));
        return false;
    }
    return true;
}

/* ---- copy, move, delete ------------------------------------------------------------------------------------------------ */

#define MAX_DEPTH 64

static __thread struct job *tl_job;                                    /* the job the calling thread works for (NULL: none) */

static bool job_cancelled(void)
{
    return tl_job && atomic_load(&tl_job->cancel);
}

static void job_add(long long units)
{
    if (tl_job)
        atomic_fetch_add(&tl_job->done, units);
}

static bool path_inside(const char *path, const char *dir)            /* is `path` the folder `dir` or below it? */
{
    size_t n = strlen(dir);
    return strncmp(path, dir, n) == 0 && (path[n] == 0 || path[n] == '/' || (n > 0 && dir[n - 1] == '/'));
}

static int copy_node(const char *src, const char *dst, int depth, char *err, size_t errsz);

static int copy_file(const char *src, const char *dst, const struct stat *st, char *err, size_t errsz)
{
    int in = open(src, O_RDONLY | O_CLOEXEC);
    if (in < 0) {
        snprintf(err, errsz, tr("cannot read %s: %s"), src, strerror(errno));
        return -1;
    }
    int out = open(dst, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, st->st_mode & 0777);
    if (out < 0) {
        snprintf(err, errsz, tr("cannot create %s: %s"), dst, strerror(errno));
        close(in);
        return -1;
    }
    char buf[65536];
    int rc = 0;
    for (;;) {
        if (job_cancelled()) {
            snprintf(err, errsz, "%s", tr("cancelled"));
            rc = -1;
            break;
        }
        ssize_t n = read(in, buf, sizeof(buf));
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            if (n < 0) {
                snprintf(err, errsz, tr("cannot read %s: %s"), src, strerror(errno));
                rc = -1;
            }
            break;
        }
        for (ssize_t off = 0; off < n;) {
            ssize_t k = write(out, buf + off, (size_t)(n - off));
            if (k < 0 && errno == EINTR)
                continue;
            if (k < 0) {
                snprintf(err, errsz, tr("cannot write %s: %s"), dst, strerror(errno));
                rc = -1;
                break;
            }
            off += k;
        }
        if (rc)
            break;
        job_add(n);
    }
    struct timespec ts[2] = { st->st_atim, st->st_mtim };
    if (rc == 0)
        futimens(out, ts);
    if (close(out) < 0 && rc == 0) {
        snprintf(err, errsz, tr("cannot write %s: %s"), dst, strerror(errno));
        rc = -1;
    }
    close(in);
    if (rc)
        unlink(dst);
    return rc;
}

static int remove_tree(const char *path, int depth, char *err, size_t errsz);

/* May `dst` (which exists) be replaced by `src`? Only a file or a link by a file or a link, on this computer, and not by itself under another name. */
static bool replaceable(const char *src, const char *dst)
{
    struct stat s, d;
    if (is_net(src) || is_net(dst) || lstat(src, &s) < 0 || lstat(dst, &d) < 0)
        return false;
    if (S_ISDIR(s.st_mode) || S_ISDIR(d.st_mode))
        return false;
    return !(s.st_dev == d.st_dev && s.st_ino == d.st_ino);
}

/* Puts `src` in the place of the file `dst`: a copy next to it that is renamed over it when it is whole (a failure leaves the old file), a move is
 * a rename when it can be. */
static int replace_node(const char *src, const char *dst, bool move, char *err, size_t errsz)
{
    if (move) {
        if (rename(src, dst) == 0)
            return 0;
        if (errno != EXDEV) {
            snprintf(err, errsz, tr("cannot move %s: %s"), src, strerror(errno));
            return -1;
        }
    }
    char tmp[PATH_MAX + 24];
    if (snprintf(tmp, sizeof(tmp), "%s.mellagui-new", dst) >= (int)sizeof(tmp) - 1) {
        snprintf(err, errsz, tr("the name %s is too long"), dst);
        return -1;
    }
    unlink(tmp);
    if (copy_node(src, tmp, 0, err, errsz) < 0) {
        unlink(tmp);
        return -1;
    }
    if (rename(tmp, dst) < 0) {
        snprintf(err, errsz, tr("cannot replace %s: %s"), dst, strerror(errno));
        unlink(tmp);
        return -1;
    }
    return move ? remove_tree(src, 0, err, errsz) : 0;
}

/* Copies a file, a link or a whole folder tree to `dst`, which must not exist. Links are copied as links. */
static int copy_node(const char *src, const char *dst, int depth, char *err, size_t errsz)
{
    struct stat st;
    if (lstat(src, &st) < 0) {
        snprintf(err, errsz, "%s: %s", src, strerror(errno));
        return -1;
    }
    if (depth > MAX_DEPTH) {
        snprintf(err, errsz, tr("%s is nested too deeply"), src);
        return -1;
    }
    if (job_cancelled()) {
        snprintf(err, errsz, "%s", tr("cancelled"));
        return -1;
    }
    if (S_ISLNK(st.st_mode)) {
        char target[PATH_MAX];
        ssize_t n = readlink(src, target, sizeof(target) - 1);
        if (n < 0 || (target[n] = 0, symlink(target, dst) < 0)) {
            snprintf(err, errsz, tr("cannot copy the link %s: %s"), src, strerror(errno));
            return -1;
        }
        return 0;
    }
    if (S_ISREG(st.st_mode))
        return copy_file(src, dst, &st, err, errsz);
    if (!S_ISDIR(st.st_mode)) {
        snprintf(err, errsz, tr("%s is not a plain file or folder: not copied"), src);
        return -1;
    }
    if (mkdir(dst, (st.st_mode & 0777) | 0700) < 0) {
        snprintf(err, errsz, tr("cannot create %s: %s"), dst, strerror(errno));
        return -1;
    }
    DIR *d = opendir(src);
    if (!d) {
        snprintf(err, errsz, tr("cannot open %s: %s"), src, strerror(errno));
        return -1;
    }
    int rc = 0;
    struct dirent *de;
    while (rc == 0 && (de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
            continue;
        char s2[PATH_MAX], d2[PATH_MAX];
        if (snprintf(s2, sizeof(s2), "%s/%s", src, de->d_name) >= (int)sizeof(s2) ||
            snprintf(d2, sizeof(d2), "%s/%s", dst, de->d_name) >= (int)sizeof(d2)) {
            snprintf(err, errsz, tr("a path in %s is too long"), src);
            rc = -1;
            break;
        }
        rc = copy_node(s2, d2, depth + 1, err, errsz);
    }
    closedir(d);
    if (rc == 0) {
        chmod(dst, st.st_mode & 0777);
        struct timespec ts[2] = { st.st_atim, st.st_mtim };
        utimensat(AT_FDCWD, dst, ts, 0);
    }
    return rc;
}

/* Deletes a file, a link or a folder with everything in it (links are not followed). */
static int remove_tree(const char *path, int depth, char *err, size_t errsz)
{
    struct stat st;
    if (strcmp(path, "/") == 0 || !path[0]) {
        snprintf(err, errsz, tr("will not delete the root folder"));
        return -1;
    }
    if (lstat(path, &st) < 0) {
        snprintf(err, errsz, "%s: %s", path, strerror(errno));
        return -1;
    }
    if (job_cancelled()) {
        snprintf(err, errsz, "%s", tr("cancelled"));
        return -1;
    }
    if (!S_ISDIR(st.st_mode)) {
        if (unlink(path) < 0) {
            snprintf(err, errsz, tr("cannot delete %s: %s"), path, strerror(errno));
            return -1;
        }
        if (tl_job && tl_job->kind == J_DELETE)
            job_add(1);
        return 0;
    }
    if (depth > MAX_DEPTH) {
        snprintf(err, errsz, tr("%s is nested too deeply"), path);
        return -1;
    }
    DIR *d = opendir(path);
    if (!d) {
        snprintf(err, errsz, tr("cannot open %s: %s"), path, strerror(errno));
        return -1;
    }
    int rc = 0;
    struct dirent *de;
    while (rc == 0 && (de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
            continue;
        char p2[PATH_MAX];
        if (snprintf(p2, sizeof(p2), "%s/%s", path, de->d_name) >= (int)sizeof(p2)) {
            snprintf(err, errsz, tr("a path in %s is too long"), path);
            rc = -1;
            break;
        }
        rc = remove_tree(p2, depth + 1, err, errsz);
    }
    closedir(d);
    if (rc == 0 && rmdir(path) < 0) {
        snprintf(err, errsz, tr("cannot delete %s: %s"), path, strerror(errno));
        rc = -1;
    } else if (rc == 0 && tl_job && tl_job->kind == J_DELETE) {
        job_add(1);
    }
    return rc;
}

/* Moves `src` to `dst` (which must not exist): a rename, or a copy and delete across file systems. */
static int move_node(const char *src, const char *dst, char *err, size_t errsz)
{
    if (rename(src, dst) == 0)
        return 0;
    if (errno != EXDEV) {
        snprintf(err, errsz, tr("cannot move %s: %s"), src, strerror(errno));
        return -1;
    }
    if (copy_node(src, dst, 0, err, errsz) < 0) {
        char ignore[64];
        remove_tree(dst, 0, ignore, sizeof(ignore));                   /* no half a copy is left behind */
        return -1;
    }
    return remove_tree(src, 0, err, errsz);
}

static bool exists_any(const char *path)
{
    struct stat st;
    return lstat(path, &st) == 0;
}

/* ---- the trash --------------------------------------------------------------------------------------------------------- */

/* The Trash folder of the user ($XDG_DATA_HOME/Trash, else ~/.local/share/Trash, FreeDesktop layout: files/ and info/). */
static bool trash_dir(char *out, size_t n)
{
    const char *xdg = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
    int w;
    if (xdg && *xdg)
        w = snprintf(out, n, "%s/Trash", xdg);
    else if (home && *home)
        w = snprintf(out, n, "%s/.local/share/Trash", home);
    else
        return false;
    return w > 0 && (size_t)w < n;
}

static bool in_trash(const char *path)
{
    char t[PATH_MAX];
    return trash_dir(t, sizeof(t)) && path_inside(path, t);
}

static int mkdir_p(const char *path, mode_t mode)
{
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p != '/')
            continue;
        *p = 0;
        if (mkdir(tmp, mode) < 0 && errno != EEXIST)
            return -1;
        *p = '/';
    }
    return mkdir(tmp, mode) < 0 && errno != EEXIST ? -1 : 0;
}

static void url_encode(const char *in, char *out, size_t n)
{
    size_t k = 0;
    for (; *in && k + 4 < n; in++) {
        unsigned char c = (unsigned char)*in;
        if (isalnum(c) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~')
            out[k++] = (char)c;
        else
            k += (size_t)snprintf(out + k, n - k, "%%%02X", c);
    }
    out[k] = 0;
}

/* Moves `src` (an absolute path) into the trash and writes its .trashinfo so that it can be put back. A name that is taken there
 * gets ".2", ".3" ...; the path it got is written to `out` (when given). */
static int trash_item(const char *trash, const char *src, char *out, size_t outsz, char *err, size_t errsz)
{
    char files[PATH_MAX + 16], info[PATH_MAX + 16];
    snprintf(files, sizeof(files), "%s/files", trash);
    snprintf(info, sizeof(info), "%s/info", trash);
    if (mkdir_p(files, 0700) < 0 || mkdir_p(info, 0700) < 0) {
        snprintf(err, errsz, tr("cannot make the trash folder %s: %s"), trash, strerror(errno));
        return -1;
    }
    const char *base = strrchr(src, '/');
    base = base ? base + 1 : src;
    char name[NAME_MAX + 16], dst[PATH_MAX * 2], ipath[PATH_MAX * 2];
    int fd = -1;
    for (int k = 1; k < 1000 && fd < 0; k++) {
        if (k == 1)
            snprintf(name, sizeof(name), "%.*s", NAME_MAX, base);
        else
            snprintf(name, sizeof(name), "%.*s.%d", NAME_MAX - 5, base, k);
        snprintf(dst, sizeof(dst), "%s/%s", files, name);
        snprintf(ipath, sizeof(ipath), "%s/%s.trashinfo", info, name);
        if (exists_any(dst))
            continue;
        fd = open(ipath, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd < 0 && errno != EEXIST) {
            snprintf(err, errsz, tr("cannot write the trash info: %s"), strerror(errno));
            return -1;
        }
    }
    if (fd < 0) {
        snprintf(err, errsz, tr("no free name in the trash for %s"), base);
        return -1;
    }
    char enc[PATH_MAX * 3], date[32], body[PATH_MAX * 3 + 96];
    url_encode(src, enc, sizeof(enc));
    time_t now = time(NULL);
    struct tm lt;
    localtime_r(&now, &lt);
    strftime(date, sizeof(date), "%Y-%m-%dT%H:%M:%S", &lt);
    int bl = snprintf(body, sizeof(body), "[Trash Info]\nPath=%s\nDeletionDate=%s\n", enc, date);
    bool ok = write(fd, body, (size_t)bl) == bl;
    ok = close(fd) == 0 && ok;
    if (!ok) {
        snprintf(err, errsz, tr("cannot write the trash info"));
        unlink(ipath);
        return -1;
    }
    if (move_node(src, dst, err, errsz) < 0) {
        unlink(ipath);
        return -1;
    }
    if (out && snprintf(out, outsz, "%s", dst) >= (int)outsz)
        out[0] = 0;                                                     /* (a name too long to keep: it cannot be undone) */
    return 0;
}

static bool trash_files_dir(char *out, size_t n)
{
    char t[PATH_MAX];
    return trash_dir(t, sizeof(t)) && snprintf(out, n, "%s/files", t) < (int)n;
}

/* Is `path` the folder of the trashed files or inside it? (Only there a restore makes sense.) */
static bool in_trash_files(const char *path)
{
    char t[PATH_MAX];
    return trash_files_dir(t, sizeof(t)) && path_inside(path, t);
}

static void url_decode(const char *in, char *out, size_t n)
{
    size_t k = 0;
    for (; *in && k + 1 < n; in++) {
        if (*in == '%' && isxdigit((unsigned char)in[1]) && isxdigit((unsigned char)in[2])) {
            char h[3] = { in[1], in[2], 0 };
            out[k++] = (char)strtol(h, NULL, 16);
            in += 2;
        } else {
            out[k++] = *in;
        }
    }
    out[k] = 0;
}

/* Where the trashed file `name` came from, read from its .trashinfo (and when it was deleted). false when there is no usable info. */
static bool trash_origin(const char *name, char *path, size_t pn, char *date, size_t dn)
{
    char t[PATH_MAX], ipath[PATH_MAX * 2 + 32], buf[8192];
    path[0] = date[0] = 0;
    if (!trash_dir(t, sizeof(t)))
        return false;
    snprintf(ipath, sizeof(ipath), "%.*s/info/%.*s.trashinfo", PATH_MAX - 16, t, NAME_MAX, name);
    FILE *f = fopen(ipath, "r");
    if (!f)
        return false;
    size_t k = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[k] = 0;
    for (char *line = strtok(buf, "\n"); line; line = strtok(NULL, "\n")) {
        if (!strncmp(line, "Path=", 5))
            url_decode(line + 5, path, pn);
        else if (!strncmp(line, "DeletionDate=", 13))
            snprintf(date, dn, "%s", line + 13);
    }
    return path[0] == '/';
}

/* Puts `src` (a file in the trash) back at `dst`, makes the folders on the way, never replaces, removes the .trashinfo. */
static int restore_item(const char *src, const char *dst, char *err, size_t errsz)
{
    char parent[PATH_MAX];
    snprintf(parent, sizeof(parent), "%s", dst);
    char *slash = strrchr(parent, '/');
    if (slash && slash != parent) {
        *slash = 0;
        if (mkdir_p(parent, 0755) < 0) {
            snprintf(err, errsz, tr("cannot make the folder %s: %s"), parent, strerror(errno));
            return -1;
        }
    }
    if (exists_any(dst)) {
        snprintf(err, errsz, tr("%s already exists: not replaced"), dst);
        return -1;
    }
    if (move_node(src, dst, err, errsz) < 0)
        return -1;
    char t[PATH_MAX], ipath[PATH_MAX * 2 + 32];
    const char *base = strrchr(src, '/');
    if (trash_dir(t, sizeof(t))) {
        snprintf(ipath, sizeof(ipath), "%.*s/info/%.*s.trashinfo", PATH_MAX - 16, t, NAME_MAX, base ? base + 1 : src);
        unlink(ipath);
    }
    return 0;
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-truncation"            /* names are cut on purpose where a message does not fit */

/* ---- network drives (smb://) ---------------------------------------------------------------------------------------------- */

/* A network place is the path "smb://" (the servers), "smb://SERVER" (its shares), "smb://SERVER/SHARE/folder/...". Everything goes through
 * smbclient (smb.c): nothing is mounted. The servers are in network.conf (host, user, legacy; never a password). */
#define NET_MAX 16
#define NET_ASK tr("Connect to a server...")          /* the first row of "smb://": the name has blanks, so no host can have it */
#define NET_CACHE_MAX (64ll << 20)

struct netconn {
    struct smb_conn c;
    bool saved;                         /* in network.conf */
    bool keep;                          /* the user typed it or logged in: it is saved once it worked */
    char home[256];                     /* an SSH server: its home folder (asked once) */
};

static struct netconn g_net[NET_MAX];
static int g_nnet;
static bool g_net_loaded;
static char g_net_gateway[32];
static bool g_net_need_login;           /* set by net_list when the server wants a user and password */
static char g_net_login_dir[PATH_MAX];  /* ... and the place that was asked for */

static bool is_net(const char *path)
{
    return !strncmp(path, NET_PREFIX, strlen(NET_PREFIX)) || !strncmp(path, SFTP_PREFIX, strlen(SFTP_PREFIX));
}

static bool net_conf_path(char *out, size_t n)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    if (x && *x)
        snprintf(out, n, "%s/mellagui/network.conf", x);
    else if (h && *h)
        snprintf(out, n, "%s/.config/mellagui/network.conf", h);
    else
        return false;
    return true;
}

static struct netconn *net_find_kind(const char *name, bool sftp)
{
    for (int i = 0; i < g_nnet; i++)
        if (g_net[i].c.sftp == sftp && !strcasecmp(g_net[i].c.name, name))
            return &g_net[i];
    return NULL;
}

static struct netconn *net_find(const char *name)                       /* a Windows share's server */
{
    return net_find_kind(name, false);
}

/* An SSH server: `host` (the name in paths is host, or host:port for another port). */
static struct netconn *net_add_sftp(const char *host, const char *user, int port)
{
    char name[48];
    if (!sftp_target_ok(user, host))
        return NULL;
    if (port > 0 && port != 22)
        snprintf(name, sizeof(name), "%.40s:%d", host, port);
    else
        snprintf(name, sizeof(name), "%.47s", host);
    struct netconn *n = net_find_kind(name, true);
    if (!n) {
        if (g_nnet >= NET_MAX)
            return NULL;
        n = &g_net[g_nnet++];
        memset(n, 0, sizeof(*n));
        snprintf(n->c.name, sizeof(n->c.name), "%s", name);
        snprintf(n->c.host, sizeof(n->c.host), "%s", host);
        n->c.sftp = true;
        n->c.port = port > 0 && port != 22 ? port : 0;
    }
    if (user)
        snprintf(n->c.user, sizeof(n->c.user), "%s", user);
    return n;
}

static struct netconn *net_add(const char *host, const char *user, bool legacy)
{
    struct netconn *n = net_find(host);
    if (!n) {
        if (g_nnet >= NET_MAX)
            return NULL;
        n = &g_net[g_nnet++];
        memset(n, 0, sizeof(*n));
        snprintf(n->c.name, sizeof(n->c.name), "%s", host);
        snprintf(n->c.host, sizeof(n->c.host), "%s", host);
    }
    if (user)
        snprintf(n->c.user, sizeof(n->c.user), "%s", user);
    n->c.legacy = legacy;
    return n;
}

static void net_load(void)
{
    if (g_net_loaded)
        return;
    g_net_loaded = true;
    char path[PATH_MAX];
    if (net_conf_path(path, sizeof(path))) {
        FILE *f = fopen(path, "r");
        char line[400];
        while (f && fgets(line, sizeof(line), f)) {
            char host[128], user[64] = "", flag[16] = "";
            line[strcspn(line, "\r\n")] = 0;
            if (line[0] == '#' || sscanf(line, "%127s %63s %15s", host, user, flag) < 1)
                continue;
            struct netconn *n;
            if (!strncmp(host, SFTP_PREFIX, strlen(SFTP_PREFIX))) {         /* "sftp://host[:port] user" */
                char *hp = host + strlen(SFTP_PREFIX), *colon = strrchr(hp, ':');
                int port = 0;
                if (colon) {
                    port = atoi(colon + 1);
                    *colon = 0;
                }
                n = net_add_sftp(hp, !strcmp(user, "-") ? "" : user, port);
            } else {
                n = net_add(host, !strcmp(user, "-") ? "" : user, !strcmp(flag, "legacy"));
            }
            if (n)
                n->saved = true;
        }
        if (f)
            fclose(f);
    }
    smb_default_gateway(g_net_gateway, sizeof(g_net_gateway));
}

static void net_save(void)
{
    char path[PATH_MAX], dir[PATH_MAX];
    if (!net_conf_path(path, sizeof(path)))
        return;
    snprintf(dir, sizeof(dir), "%s", path);
    *strrchr(dir, '/') = 0;
    mkdir_p(dir, 0700);
    FILE *f = fopen(path, "w");
    if (!f)
        return;
    fchmod(fileno(f), 0600);
    fprintf(f, "# MellaGUI file manager: network servers (host user [legacy] for a Windows share, sftp://host[:port] user for an SSH server); no passwords are kept\n");
    for (int i = 0; i < g_nnet; i++) {
        if (!g_net[i].saved)
            continue;
        const struct smb_conn *c = &g_net[i].c;
        if (c->sftp)
            fprintf(f, SFTP_PREFIX "%s%s%.0d %s\n", c->host, c->port ? ":" : "", c->port, c->user[0] ? c->user : "-");
        else
            fprintf(f, "%s %s%s\n", c->host, c->user[0] ? c->user : "-", c->legacy ? " legacy" : "");
    }
    fclose(f);
}

static void net_forget(const char *shown)                               /* the name as the list of servers shows it ("nas" or "nas (sftp)") */
{
    char name[64];
    snprintf(name, sizeof(name), "%s", shown);
    size_t tl = strlen(SFTP_TAG), nl = strlen(name);
    bool sftp = nl > tl && !strcmp(name + nl - tl, SFTP_TAG);
    if (sftp)
        name[nl - tl] = 0;
    for (int i = 0; i < g_nnet; i++)
        if (g_net[i].c.sftp == sftp && !strcasecmp(g_net[i].c.name, name)) {
            memmove(&g_net[i], &g_net[i + 1], (size_t)(g_nnet - i - 1) * sizeof(g_net[0]));
            g_nnet--;
            break;
        }
    net_save();
}

/* "smb://SERVER/SHARE/a/b" -> conn "SERVER", share "SHARE", dir "a/b". `level`: 0 servers, 1 shares, 2 inside a share. */
struct netpath {
    int level;
    bool sftp;                          /* an SSH server: level 1 is its home folder, level 2 any folder (`dir` is the absolute path without the first slash, "" = /) */
    char conn[48], share[64], dir[PATH_MAX];
};

static bool net_parse(const char *path, struct netpath *np)
{
    memset(np, 0, sizeof(*np));
    if (!is_net(path))
        return false;
    if (!strncmp(path, SFTP_PREFIX, strlen(SFTP_PREFIX))) {
        const char *q = path + strlen(SFTP_PREFIX);
        size_t cl = strcspn(q, "/");
        if (!cl || cl >= sizeof(np->conn))
            return false;
        np->sftp = true;
        snprintf(np->conn, sizeof(np->conn), "%.*s", (int)cl, q);
        if (!q[cl]) {
            np->level = 1;
            return true;
        }
        np->level = 2;
        snprintf(np->dir, sizeof(np->dir), "%s", q + cl + 1);
        size_t dl = strlen(np->dir);
        while (dl && np->dir[dl - 1] == '/')
            np->dir[--dl] = 0;
        return true;
    }
    const char *s = path + strlen(NET_PREFIX);
    size_t l = strcspn(s, "/");
    if (!l) {
        np->level = 0;
        return true;
    }
    if (l >= sizeof(np->conn))
        return false;
    snprintf(np->conn, sizeof(np->conn), "%.*s", (int)l, s);
    np->level = 1;
    s += l + (s[l] ? 1 : 0);
    l = strcspn(s, "/");
    if (!l)
        return true;
    if (l >= sizeof(np->share))
        return false;
    snprintf(np->share, sizeof(np->share), "%.*s", (int)l, s);
    np->level = 2;
    s += l + (s[l] ? 1 : 0);
    snprintf(np->dir, sizeof(np->dir), "%s", s);
    size_t dl = strlen(np->dir);
    while (dl && np->dir[dl - 1] == '/')
        np->dir[--dl] = 0;
    return true;
}

static void net_make(const struct netpath *np, char *out, size_t n)
{
    if (np->sftp) {
        if (np->level == 1)
            snprintf(out, n, SFTP_PREFIX "%s", np->conn);
        else
            snprintf(out, n, SFTP_PREFIX "%s/%s", np->conn, np->dir);
        return;
    }
    if (np->level == 0)
        snprintf(out, n, NET_PREFIX);
    else if (np->level == 1)
        snprintf(out, n, NET_PREFIX "%s", np->conn);
    else if (np->dir[0])
        snprintf(out, n, NET_PREFIX "%s/%s/%s", np->conn, np->share, np->dir);
    else
        snprintf(out, n, NET_PREFIX "%s/%s", np->conn, np->share);
}

static void net_parent(const char *path, char *out, size_t n)
{
    struct netpath np;
    if (!net_parse(path, &np) || np.level == 0) {
        snprintf(out, n, NET_PREFIX);
        return;
    }
    if (np.sftp) {                                                      /* up from a folder; from "/" to the list of servers */
        char *slash = strrchr(np.dir, '/');
        if (np.level == 2 && np.dir[0]) {
            if (slash)
                *slash = 0;
            else
                np.dir[0] = 0;
            net_make(&np, out, n);
        } else {
            snprintf(out, n, NET_PREFIX);
        }
        return;
    }
    char *sl = strrchr(np.dir, '/');
    if (np.level == 2 && np.dir[0]) {
        if (sl)
            *sl = 0;
        else
            np.dir[0] = 0;
    } else {
        np.level--;
    }
    net_make(&np, out, n);
}

/* `join_path` for network places: a name goes after a slash, ".." goes up, "smb://..." and absolute local paths replace everything. */
static void net_join(const char *dir, const char *name, char *out, size_t n)
{
    if (!strcmp(name, ".."))
        return net_parent(dir, out, n);
    if (is_net(name)) {
        struct netpath np;
        if (net_parse(name, &np))
            return net_make(&np, out, n);
    }
    if (!strcmp(dir, NET_PREFIX)) {
        size_t tl = strlen(SFTP_TAG), nl = strlen(name);
        if (nl > tl && !strcmp(name + nl - tl, SFTP_TAG))               /* an SSH server of the list */
            snprintf(out, n, SFTP_PREFIX "%.*s", (int)(nl - tl), name);
        else
            snprintf(out, n, NET_PREFIX "%s", name);
    } else {
        size_t dl = strlen(dir);
        snprintf(out, n, "%s%s%s", dir, dl && dir[dl - 1] == '/' ? "" : "/", name);
    }
}

static bool net_poll_cancel(void *data)
{
    (void)data;
    return !job_cancelled();
}

/* Progress of a transfer: a download is the size of the file being written, an upload is how far smbclient has read the local file (its
 * position in /proc/PID/fdinfo). Called by smb.c about every 50 ms in the job's thread; the bytes seen so far are added to the job. */
struct net_prog {
    char path[PATH_MAX];                /* the file that grows (download) or is read (upload) */
    bool upload;
    long long seen;
};

static long long net_progress_now(const struct net_prog *np)
{
    if (!np->upload) {
        struct stat st;
        return stat(np->path, &st) == 0 ? (long long)st.st_size : 0;
    }
    pid_t pid = smb_child_pid();
    if (pid <= 0)
        return 0;
    char dir[64], link[96], target[PATH_MAX];
    snprintf(dir, sizeof(dir), "/proc/%d/fd", (int)pid);
    DIR *d = opendir(dir);
    long long pos = 0;
    struct dirent *de;
    while (d && (de = readdir(d))) {
        snprintf(link, sizeof(link), "%s/%s", dir, de->d_name);
        ssize_t l = readlink(link, target, sizeof(target) - 1);
        if (l <= 0)
            continue;
        target[l] = 0;
        if (strcmp(target, np->path) != 0)
            continue;
        snprintf(link, sizeof(link), "/proc/%d/fdinfo/%s", (int)pid, de->d_name);
        FILE *f = fopen(link, "r");
        char line[128];
        while (f && fgets(line, sizeof(line), f))
            if (!strncmp(line, "pos:", 4))
                pos = atoll(line + 4);
        if (f)
            fclose(f);
        break;
    }
    if (d)
        closedir(d);
    return pos;
}

static bool net_poll_progress(void *data)
{
    struct net_prog *np = data;
    if (job_cancelled())
        return false;
    long long now = net_progress_now(np);
    if (now > np->seen && tl_job) {
        atomic_fetch_add(&tl_job->done, now - np->seen);
        np->seen = now;
    }
    return true;
}

static const struct smb_conn *net_conn(const struct netpath *np, char *err, size_t errsz)
{
    net_load();
    struct netconn *c = np->conn[0] ? net_find_kind(np->conn, np->sftp) : NULL;
    if (!c)
        snprintf(err, errsz, tr("No server called %s"), np->conn);
    return c ? &c->c : NULL;
}

/* The calls that differ between the two kinds of server (a Windows share / an SSH server); `rel` is a path inside the share, or the absolute path
 * below "/" of an SSH server. Same contracts as smb.h / sftp.h. */
static void rf_abs(const struct netpath *np, const char *rel, char *out, size_t n)
{
    (void)np;
    snprintf(out, n, "/%s", rel);
}

static int rf_ls(const struct smb_conn *c, const struct netpath *np, const char *rel, struct smb_item **it, int *n, char *err, size_t errsz, bool *need_login,
                 smb_poll_fn poll)
{
    if (need_login)
        *need_login = false;
    if (np->sftp) {
        char abs[PATH_MAX];
        rf_abs(np, rel, abs, sizeof(abs));
        return sftp_ls(c, abs, it, n, err, errsz, need_login, poll, NULL);
    }
    return smb_ls(c, np->share, rel, it, n, err, errsz, poll, NULL);
}

static int rf_get(const struct smb_conn *c, const struct netpath *np, const char *rel, const char *local, bool dir, char *err, size_t errsz, smb_poll_fn poll,
                  void *pd)
{
    if (np->sftp) {
        char abs[PATH_MAX];
        rf_abs(np, rel, abs, sizeof(abs));
        return sftp_get(c, abs, local, dir, err, errsz, poll, pd);
    }
    return smb_get(c, np->share, rel, local, err, errsz, poll, pd);
}

static int rf_put(const struct smb_conn *c, const struct netpath *np, const char *local, const char *rel, bool dir, char *err, size_t errsz,
                  smb_poll_fn poll, void *pd)
{
    if (np->sftp) {
        char abs[PATH_MAX];
        rf_abs(np, rel, abs, sizeof(abs));
        return sftp_put(c, local, abs, dir, err, errsz, poll, pd);
    }
    return smb_put(c, np->share, local, rel, err, errsz, poll, pd);
}

static int rf_del(const struct smb_conn *c, const struct netpath *np, const char *rel, bool dir, char *err, size_t errsz, smb_poll_fn poll)
{
    if (np->sftp) {
        char abs[PATH_MAX];
        rf_abs(np, rel, abs, sizeof(abs));
        return sftp_del(c, abs, dir, err, errsz, poll, NULL);
    }
    return smb_del(c, np->share, rel, dir, err, errsz, poll, NULL);
}

static int rf_mkdir(const struct smb_conn *c, const struct netpath *np, const char *rel, char *err, size_t errsz, smb_poll_fn poll)
{
    if (np->sftp) {
        char abs[PATH_MAX];
        rf_abs(np, rel, abs, sizeof(abs));
        return sftp_mkdir(c, abs, err, errsz, poll, NULL);
    }
    return smb_mkdir(c, np->share, rel, err, errsz, poll, NULL);
}

static int rf_rename(const struct smb_conn *c, const struct netpath *np, const char *from, const char *to, char *err, size_t errsz, smb_poll_fn poll)
{
    if (np->sftp) {
        char a[PATH_MAX], b[PATH_MAX];
        rf_abs(np, from, a, sizeof(a));
        rf_abs(np, to, b, sizeof(b));
        return sftp_rename(c, a, b, err, errsz, poll, NULL);
    }
    return smb_rename(c, np->share, from, to, err, errsz, poll, NULL);
}

/* A failed call that means "log in": the user is asked. */
static void net_note_error(const char *reason, const char *place)
{
    if (!strcmp(reason, "Wrong user name or password") || !strcmp(reason, "Access denied")) {
        g_net_need_login = true;
        snprintf(g_net_login_dir, sizeof(g_net_login_dir), "%s", place);
    }
}

static bool net_conn_used(const struct netpath *np)
{
    struct netconn *c = net_find_kind(np->conn, np->sftp);
    if (c && !c->saved && c->keep) {                                    /* a server the user typed or logged in to is kept */
        c->saved = true;
        net_save();
    }
    return c != NULL;
}

/* "sftp://SERVER" is the server's home folder: its real path comes from the server (asked once). Other paths stay as they are. */
static bool net_resolve(const char *path, char *out, size_t n, char *err, size_t errsz)
{
    net_load();
    struct netpath np;
    snprintf(out, n, "%s", path);
    if (!net_parse(path, &np) || !np.sftp || np.level != 1)
        return true;
    struct netconn *c = net_find_kind(np.conn, true);
    if (!c) {
        snprintf(err, errsz, tr("No server called %s"), np.conn);
        return false;
    }
    if (!c->home[0]) {
        bool login = false;
        char why[SMB_ERR];
        if (sftp_pwd(&c->c, c->home, sizeof(c->home), why, sizeof(why), &login, NULL, NULL) < 0) {
            c->home[0] = 0;
            snprintf(err, errsz, "%s: %s", np.conn, why);
            if (login) {
                g_net_need_login = true;
                snprintf(g_net_login_dir, sizeof(g_net_login_dir), "%s", path);
            }
            return false;
        }
    }
    snprintf(out, n, SFTP_PREFIX "%s%s", np.conn, c->home);
    size_t l = strlen(out);
    while (l > strlen(SFTP_PREFIX) + strlen(np.conn) + 1 && out[l - 1] == '/')
        out[--l] = 0;
    return true;
}

/* Lists a network place into `p` (same contract as list_dir: 0, or -1 with the reason in err). */
static int net_list(struct pane *p, const char *dir, bool hidden, char *err, size_t errsz)
{
    net_load();
    struct netpath np;
    if (!net_parse(dir, &np)) {
        snprintf(err, errsz, tr("bad network address %s"), dir);
        return -1;
    }
    struct pane tmp = { 0 };
    if (np.level == 0) {
        for (int i = 0; i < g_nnet; i++) {
            char shown[64];
            snprintf(shown, sizeof(shown), "%s%s", g_net[i].c.name, g_net[i].c.sftp ? SFTP_TAG : "");
            add_entry(&tmp, shown, true, false, false, 0, 0);
        }
        if (g_net_gateway[0] && !net_find(g_net_gateway))
            net_add(g_net_gateway, "", false), add_entry(&tmp, g_net_gateway, true, false, false, 0, 0);
        if (tmp.n)
            qsort(tmp.e, (size_t)tmp.n, sizeof(tmp.e[0]), entry_cmp);
        add_entry(&tmp, NET_ASK, false, false, false, 0, 0);
        if (tmp.n > 1) {                                                /* the question goes first */
            struct entry q = tmp.e[tmp.n - 1];
            memmove(&tmp.e[1], &tmp.e[0], (size_t)(tmp.n - 1) * sizeof(tmp.e[0]));
            tmp.e[0] = q;
        }
    } else {
        const struct smb_conn *c = net_conn(&np, err, errsz);
        if (!c)
            return -1;
        char why[SMB_ERR];
        if (np.level == 1 && !np.sftp) {
            char (*sh)[64] = NULL;
            int n = 0;
            if (smb_shares(c, &sh, &n, why, sizeof(why), NULL, NULL) < 0) {
                snprintf(err, errsz, "%s: %s", np.conn, why);
                net_note_error(why, dir);
                return -1;
            }
            for (int i = 0; i < n; i++)
                add_entry(&tmp, sh[i], true, false, false, 0, 0);
            free(sh);
        } else {
            struct smb_item *it = NULL;
            int n = 0;
            bool login = false;
            if (np.sftp && np.level == 1) {                             /* the home folder is listed as the place it is (go_to resolves it first) */
                snprintf(err, errsz, tr("%s: open its folders from the path"), np.conn);
                return -1;
            }
            if (rf_ls(c, &np, np.dir, &it, &n, why, sizeof(why), &login, NULL) < 0) {
                snprintf(err, errsz, "%s: %s", dir, why);
                if (login) {
                    g_net_need_login = true;
                    snprintf(g_net_login_dir, sizeof(g_net_login_dir), "%s", dir);
                } else {
                    net_note_error(why, dir);
                }
                return -1;
            }
            for (int i = 0; i < n; i++)
                if (hidden || it[i].name[0] != '.')
                    add_entry(&tmp, it[i].name, it[i].dir, false, false, (off_t)it[i].size, it[i].mtime);
            free(it);
        }
        net_conn_used(&np);
        entries_sort(tmp.e, tmp.n, p->sort, p->sort_desc);
    }
    entries_free(p);
    free(p->e);
    p->e = tmp.e;
    p->n = tmp.n;
    p->cap = tmp.cap;
    return 0;
}

/* Is there something called like this, and is it a folder? 0, or -1 with the reason. Servers, shares and the top of a share count as folders. */
static int net_stat(const char *path, bool *isdir, long long *size, char *err, size_t errsz)
{
    struct netpath np;
    if (!net_parse(path, &np)) {
        snprintf(err, errsz, tr("bad network address"));
        return -1;
    }
    *size = 0;
    if (np.level < 2 || !np.dir[0]) {
        *isdir = true;
        return 0;
    }
    const struct smb_conn *c = net_conn(&np, err, errsz);
    if (!c)
        return -1;
    char parent[PATH_MAX], base[NAME_MAX + 1], why[SMB_ERR];
    snprintf(parent, sizeof(parent), "%s", np.dir);
    char *sl = strrchr(parent, '/');
    snprintf(base, sizeof(base), "%s", sl ? sl + 1 : parent);
    if (sl)
        *sl = 0;
    else
        parent[0] = 0;
    struct smb_item *it = NULL;
    int n = 0;
    if (rf_ls(c, &np, parent, &it, &n, why, sizeof(why), NULL, net_poll_cancel) < 0) {
        snprintf(err, errsz, "%s", why);
        return -1;
    }
    int rc = -1;
    for (int i = 0; i < n; i++)
        if (!strcmp(it[i].name, base)) {
            *isdir = it[i].dir;
            *size = it[i].size;
            rc = 0;
        }
    free(it);
    if (rc < 0)
        snprintf(err, errsz, tr("%s does not exist"), base);
    return rc;
}

/* The same for any path: a local one (stat) or a network one. */
static int stat_any(const char *path, bool *isdir, long long *size, char *err, size_t errsz)
{
    if (is_net(path))
        return net_stat(path, isdir, size, err, errsz);
    struct stat st;
    if (stat(path, &st) < 0) {
        snprintf(err, errsz, "%s", strerror(errno));
        return -1;
    }
    *isdir = S_ISDIR(st.st_mode);
    *size = (long long)st.st_size;
    return 0;
}

static bool exists_net_or_local(const char *path)
{
    if (!is_net(path))
        return exists_any(path);
    bool d;
    long long sz;
    char e[200];
    return net_stat(path, &d, &sz, e, sizeof(e)) == 0;
}

/* ---- copying to and from a network place (in a job's thread) ----- */

static int net_get_node(const struct smb_conn *c, const struct netpath *np, const char *dst, bool isdir, int depth, char *err, size_t errsz)
{
    char why[SMB_ERR];
    if (depth > MAX_DEPTH || job_cancelled()) {
        snprintf(err, errsz, "%s", tr("cancelled"));
        return -1;
    }
    if (!isdir) {
        char part[PATH_MAX + 8];
        snprintf(part, sizeof(part), "%s.part", dst);
        char rp[PATH_MAX];
        snprintf(rp, sizeof(rp), "%s", np->dir);
        struct net_prog pr = { .upload = false };
        snprintf(pr.path, sizeof(pr.path), "%s", part);
        if (rf_get(c, np, rp, part, false, why, sizeof(why), net_poll_progress, &pr) < 0) {
            unlink(part);
            snprintf(err, errsz, "%s: %s", np->dir, why);
            return -1;
        }
        struct stat st;
        if (stat(part, &st) == 0 && tl_job && (long long)st.st_size > pr.seen)
            atomic_fetch_add(&tl_job->done, (long long)st.st_size - pr.seen);
        if (rename(part, dst) < 0) {
            snprintf(err, errsz, tr("cannot write %s: %s"), dst, strerror(errno));
            unlink(part);
            return -1;
        }
        return 0;
    }
    if (np->sftp) {                                                     /* sftp copies a folder with what is in it in one go */
        if (rf_get(c, np, np->dir, dst, true, why, sizeof(why), net_poll_cancel, NULL) < 0) {
            snprintf(err, errsz, "%s: %s", np->dir, why);
            return -1;
        }
        return 0;
    }
    if (mkdir(dst, 0755) < 0 && errno != EEXIST) {
        snprintf(err, errsz, tr("cannot create %s: %s"), dst, strerror(errno));
        return -1;
    }
    struct smb_item *it = NULL;
    int n = 0;
    if (rf_ls(c, np, np->dir, &it, &n, why, sizeof(why), NULL, net_poll_cancel) < 0) {
        snprintf(err, errsz, "%s: %s", np->dir, why);
        return -1;
    }
    int rc = 0;
    for (int i = 0; i < n && rc == 0; i++) {
        struct netpath sub = *np;
        char d2[PATH_MAX];
        snprintf(sub.dir, sizeof(sub.dir), "%s%s%s", np->dir, np->dir[0] ? "/" : "", it[i].name);
        if (snprintf(d2, sizeof(d2), "%s/%s", dst, it[i].name) >= (int)sizeof(d2) || !strcmp(it[i].name, ".."))
            continue;
        rc = net_get_node(c, &sub, d2, it[i].dir, depth + 1, err, errsz);
    }
    free(it);
    return rc;
}

static int net_put_node(const struct smb_conn *c, const struct netpath *np, const char *src, int depth, char *err, size_t errsz)
{
    char why[SMB_ERR];
    struct stat st;
    if (depth > MAX_DEPTH || job_cancelled()) {
        snprintf(err, errsz, "%s", tr("cancelled"));
        return -1;
    }
    if (lstat(src, &st) < 0) {
        snprintf(err, errsz, "%s: %s", src, strerror(errno));
        return -1;
    }
    if (S_ISREG(st.st_mode)) {
        struct net_prog pr = { .upload = true };
        if (!realpath(src, pr.path))
            snprintf(pr.path, sizeof(pr.path), "%s", src);
        if (rf_put(c, np, src, np->dir, false, why, sizeof(why), net_poll_progress, &pr) < 0) {
            snprintf(err, errsz, "%s: %s", np->dir, why);
            return -1;
        }
        if (tl_job && (long long)st.st_size > pr.seen)
            atomic_fetch_add(&tl_job->done, (long long)st.st_size - pr.seen);
        return 0;
    }
    if (!S_ISDIR(st.st_mode)) {
        snprintf(err, errsz, tr("%s is not a plain file or folder: left out"), src);
        return -1;
    }
    if (np->sftp) {                                                     /* a folder goes up with what is in it in one go */
        if (rf_put(c, np, src, np->dir, true, why, sizeof(why), net_poll_cancel, NULL) < 0) {
            snprintf(err, errsz, "%s: %s", np->dir, why);
            return -1;
        }
        return 0;
    }
    if (rf_mkdir(c, np, np->dir, why, sizeof(why), net_poll_cancel) < 0 && strcmp(why, "It exists already") != 0) {
        snprintf(err, errsz, "%s: %s", np->dir, why);
        return -1;
    }
    DIR *d = opendir(src);
    if (!d) {
        snprintf(err, errsz, tr("cannot read %s: %s"), src, strerror(errno));
        return -1;
    }
    int rc = 0;
    struct dirent *de;
    while (rc == 0 && (de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
            continue;
        struct netpath sub = *np;
        char s2[PATH_MAX];
        snprintf(sub.dir, sizeof(sub.dir), "%s/%s", np->dir, de->d_name);
        if (snprintf(s2, sizeof(s2), "%s/%s", src, de->d_name) >= (int)sizeof(s2))
            continue;
        rc = net_put_node(c, &sub, s2, depth + 1, err, errsz);
    }
    closedir(d);
    return rc;
}

static int net_remove_node(const char *path, char *err, size_t errsz)
{
    struct netpath np;
    char why[SMB_ERR];
    if (!net_parse(path, &np) || np.level < 2 || !np.dir[0]) {
        snprintf(err, errsz, tr("Servers and shares cannot be deleted here"));
        return -1;
    }
    const struct smb_conn *c = net_conn(&np, err, errsz);
    if (!c)
        return -1;
    bool isdir;
    long long sz;
    if (net_stat(path, &isdir, &sz, err, errsz) < 0)
        return -1;
    if (rf_del(c, &np, np.dir, isdir, why, sizeof(why), net_poll_cancel) < 0) {
        snprintf(err, errsz, "%s: %s", path, why);
        return -1;
    }
    return 0;
}

/* Copies src to dst when at least one of them is a network place. A move is the copy and then removing the source. */
static int net_copy_node(const char *src, const char *dst, bool move, char *err, size_t errsz)
{
    struct netpath s, d;
    bool sn = is_net(src), dn = is_net(dst);
    if (sn && dn) {
        if (net_parse(src, &s) && net_parse(dst, &d) && move && s.level == 2 && d.level == 2 && s.sftp == d.sftp && !strcmp(s.conn, d.conn) && !strcmp(s.share, d.share)) {
            const struct smb_conn *c = net_conn(&s, err, errsz);          /* inside one share a move is a rename */
            char why[SMB_ERR];
            if (!c)
                return -1;
            if (rf_rename(c, &s, s.dir, d.dir, why, sizeof(why), net_poll_cancel) < 0) {
                snprintf(err, errsz, "%s: %s", src, why);
                return -1;
            }
            return 0;
        }
        snprintf(err, errsz, tr("Copying from one network place to another is not possible yet: copy to this computer first"));
        return -1;
    }
    int rc;
    if (sn) {
        bool isdir;
        long long sz;
        const struct smb_conn *c;
        if (!net_parse(src, &s) || s.level < 2 || !s.dir[0]) {
            snprintf(err, errsz, tr("Only files and folders inside a share can be copied"));
            return -1;
        }
        if (!(c = net_conn(&s, err, errsz)) || net_stat(src, &isdir, &sz, err, errsz) < 0)
            return -1;
        rc = net_get_node(c, &s, dst, isdir, 0, err, errsz);
    } else {
        const struct smb_conn *c;
        if (!net_parse(dst, &d) || d.level < 2 || !d.dir[0]) {
            snprintf(err, errsz, tr("Files go into a folder of a share, not into a server"));
            return -1;
        }
        if (!(c = net_conn(&d, err, errsz)))
            return -1;
        rc = net_put_node(c, &d, src, 0, err, errsz);
    }
    if (rc == 0 && move) {
        if (sn)
            rc = net_remove_node(src, err, errsz);
        else
            rc = remove_tree(src, 0, err, errsz);
    }
    return rc;
}

/* Opening a file: a copy goes to the cache folder and is opened from there (edits are not sent back). */
static bool net_poll_slow(void *data)
{
    return lm_mono_ms() - *(int64_t *)data < 60000;
}

static bool net_fetch(const char *path, char *local, size_t lsz, char *err, size_t errsz)
{
    struct netpath np;
    bool isdir;
    long long size;
    if (net_stat(path, &isdir, &size, err, errsz) < 0)
        return false;
    if (isdir || !net_parse(path, &np))
        return false;
    if (size > NET_CACHE_MAX) {
        snprintf(err, errsz, tr("%s is too big to open from the network (%lld MB): copy it with F5"), strrchr(path, '/') + 1, size >> 20);
        return false;
    }
    const struct smb_conn *c = net_conn(&np, err, errsz);
    if (!c)
        return false;
    const char *x = getenv("XDG_CACHE_HOME"), *h = getenv("HOME");
    char dir[PATH_MAX];
    if (x && *x)
        snprintf(dir, sizeof(dir), "%s/mellagui/network/%s/%s", x, np.conn, np.share);
    else if (h && *h)
        snprintf(dir, sizeof(dir), "%s/.cache/mellagui/network/%s/%s", h, np.conn, np.share);
    else {
        snprintf(err, errsz, tr("There is no place for a copy (HOME is not set)"));
        return false;
    }
    char sub[PATH_MAX];
    snprintf(sub, sizeof(sub), "%s", np.dir);
    char *sl = strrchr(sub, '/');
    if (sl) {
        *sl = 0;
        size_t dl = strlen(dir);
        snprintf(dir + dl, sizeof(dir) - dl, "/%s", sub);
    }
    mkdir_p(dir, 0700);
    snprintf(local, lsz, "%s/%s", dir, strrchr(np.dir, '/') ? strrchr(np.dir, '/') + 1 : np.dir);
    unlink(local);
    char why[SMB_ERR];
    int64_t t0 = lm_mono_ms();
    if (rf_get(c, &np, np.dir, local, false, why, sizeof(why), net_poll_slow, &t0) < 0) {
        snprintf(err, errsz, "%s", why);
        return false;
    }
    chmod(local, 0600);
    return true;
}

#pragma GCC diagnostic pop

/* ---- running a job -------------------------------------------------------------------------------------------------------- */

/* The number of units (bytes, or files and folders when `nodes`) below `path`. */
static long long scan_units(const char *path, bool nodes, int depth)
{
    struct stat st;
    if (depth > MAX_DEPTH || job_cancelled() || lstat(path, &st) < 0)
        return 0;
    long long total = nodes ? 1 : (S_ISREG(st.st_mode) ? (long long)st.st_size : 0);
    if (!S_ISDIR(st.st_mode))
        return total;
    DIR *d = opendir(path);
    if (!d)
        return total;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
            continue;
        char p2[PATH_MAX];
        if (snprintf(p2, sizeof(p2), "%s/%s", path, de->d_name) < (int)sizeof(p2))
            total += scan_units(p2, nodes, depth + 1);
    }
    closedir(d);
    return total;
}

static void job_note_error(struct job *j, const char *err)
{
    pthread_mutex_lock(&j->mu);
    if (!j->first_err[0])
        snprintf(j->first_err, sizeof(j->first_err), "%s", err);
    pthread_mutex_unlock(&j->mu);
}

/* The work itself (in the job's thread, or in the caller's with sync_jobs). */
static void job_execute(struct job *j)
{
    tl_job = j;
    bool nodes = j->kind == J_DELETE;
    long long total = 0;
    long long *sizes = calloc((size_t)LM_MAX(j->n, 1), sizeof(long long));
    for (int i = 0; i < j->n && !job_cancelled(); i++) {
        if (is_net(j->items[i].src)) {                                   /* a network file: its size is one question to the server */
            bool d;
            long long sz;
            char e[200];
            sizes[i] = nodes ? 1 : (net_stat(j->items[i].src, &d, &sz, e, sizeof(e)) == 0 && !d ? sz : 0);
        } else {
            sizes[i] = scan_units(j->items[i].src, nodes, 0);
        }
        total += sizes[i];
    }
    atomic_store(&j->total, total);
    for (int i = 0; i < j->n && !job_cancelled(); i++) {
        const char *src = j->items[i].src, *dst = j->items[i].dst;
        const char *base = strrchr(src, '/');
        pthread_mutex_lock(&j->mu);
        snprintf(j->current, sizeof(j->current), "%.*s", NAME_MAX, base ? base + 1 : src);
        pthread_mutex_unlock(&j->mu);
        char err[PATH_MAX + 200] = "";
        long long before = atomic_load(&j->done);
        int rc;
        switch (j->kind) {
        case J_COPY:
            rc = j->items[i].replace ? replace_node(src, dst, false, err, sizeof(err)) :
                 is_net(src) || is_net(dst) ? net_copy_node(src, dst, false, err, sizeof(err)) : copy_node(src, dst, 0, err, sizeof(err));
            break;
        case J_MOVE:
            rc = j->items[i].replace ? replace_node(src, dst, true, err, sizeof(err)) :
                 is_net(src) || is_net(dst) ? net_copy_node(src, dst, true, err, sizeof(err)) : move_node(src, dst, err, sizeof(err));
            break;
        case J_TRASH: rc = trash_item(j->trash, src, j->items[i].dst, sizeof(j->items[i].dst), err, sizeof(err)); break;
        case J_RESTORE: rc = restore_item(src, dst, err, sizeof(err)); break;
        default: rc = is_net(src) ? net_remove_node(src, err, sizeof(err)) : remove_tree(src, 0, err, sizeof(err)); break;
        }
        if (rc < 0) {
            j->failed++;
            job_note_error(j, err);
            if (job_cancelled())
                break;
            continue;
        }
        j->ok++;
        j->items[i].ok = true;
        atomic_fetch_add(&j->items_done, 1);
        if (atomic_load(&j->done) == before)                              /* a rename or a rename into the trash: no bytes were copied */
            atomic_fetch_add(&j->done, sizes[i]);
    }
    free(sizes);
    tl_job = NULL;
}

static void *job_thread(void *arg)
{
    struct job *j = arg;
    job_execute(j);
    atomic_store(&j->finished, true);
    return NULL;
}

static void uact_free(struct uact *u);

static void job_free(struct job *j)
{
    if (!j)
        return;
    uact_free(j->hact);
    pthread_mutex_destroy(&j->mu);
    free(j->items);
    free(j);
}

static struct job *job_new(enum job_kind kind, int max_items)
{
    struct job *j = calloc(1, sizeof(*j));
    if (!j)
        return NULL;
    j->items = calloc((size_t)LM_MAX(max_items, 1), sizeof(struct job_item));
    if (!j->items) {
        free(j);
        return NULL;
    }
    j->kind = kind;
    pthread_mutex_init(&j->mu, NULL);
    return j;
}

/* ---- the preview -------------------------------------------------------------------------------------------------------- */

static void db_forget(struct preview *pv);

static void preview_clear(struct preview *pv)
{
    for (int i = 0; i < pv->nlines; i++)
        free(pv->lines[i]);
    free(pv->lines);
    pv->lines = NULL;
    pv->nlines = 0;
    free(pv->hl_st);
    pv->hl_st = NULL;
    pv->lang = NULL;
    pv->tcols = pv->trows = 0;
    pv->imgrows = 0;
    pv->nexif = 0;
    pv->left = 0;
    json_free(pv->jroot);
    pv->jroot = NULL;
    db_forget(pv);
    free(pv->jr);
    pv->jr = NULL;
    pv->njr = 0;
    free(pv->jvis);
    pv->jvis = NULL;
    lm_img_free(&pv->img);
    free(pv->scaled);
    pv->scaled = NULL;
    pv->sw = pv->sh = 0;
    md_free(pv->md);
    pv->md = NULL;
    memset(&pv->ai, 0, sizeof(pv->ai));
    if (pv->url[0] && pv->hold >= 0)
        close(pv->hold);
    pv->url[0] = 0;
    pv->kind = PV_NONE;
    pv->top = 0;
    pv->title[0] = pv->info[0] = 0;
}

static void pv_line(struct preview *pv, int *cap, const char *s, size_t n)
{
    if (pv->nlines >= PREVIEW_MAX_LINES)
        return;
    if (pv->nlines == *cap) {
        int nc = *cap ? *cap * 2 : 64;
        char **t = realloc(pv->lines, (size_t)nc * sizeof(char *));
        if (!t)
            return;
        pv->lines = t;
        *cap = nc;
    }
    char *d = malloc(n + 1);
    if (!d)
        return;
    memcpy(d, s, n);
    d[n] = 0;
    pv->lines[pv->nlines++] = d;
}

static void pv_linef(struct preview *pv, int *cap, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void pv_linef(struct preview *pv, int *cap, const char *fmt, ...)
{
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    pv_line(pv, cap, b, strlen(b));
}

/* Text: tabs become spaces, CR is dropped, a line is cut at 500 bytes (or at the end of the 128 KB that are read). */
static void pv_text(struct preview *pv, const unsigned char *buf, size_t n)
{
    int cap = 0;
    char line[600];
    size_t len = 0;
    for (size_t i = 0; i <= n; i++) {
        unsigned char c = i < n ? buf[i] : '\n';
        if (c == '\n') {
            if (i < n || len > 0)
                pv_line(pv, &cap, line, len);
            len = 0;
            continue;
        }
        if (c == '\r')
            continue;
        if (c == '\t') {
            do {
                if (len < 500)
                    line[len++] = ' ';
            } while (len % 4);
            continue;
        }
        if (c < 0x20 && c != 0x1b)
            c = '?';
        if (len < 500)
            line[len++] = (char)c;
    }
}

/* The separator of a .csv: the one of , ; | that the first line has most of outside quotes (a tab counts too: a "csv" that is tab separated). */
static char csv_delim(const unsigned char *buf, size_t n)
{
    static const char cand[] = { ',', ';', '\t', '|' };
    int cnt[4] = { 0 };
    bool q = false;
    for (size_t i = 0; i < n && buf[i] != '\n'; i++) {
        if (buf[i] == '"')
            q = !q;
        else if (!q)
            for (int k = 0; k < 4; k++)
                cnt[k] += buf[i] == (unsigned char)cand[k];
    }
    int best = 0;
    for (int k = 1; k < 4; k++)
        if (cnt[k] > cnt[best])
            best = k;
    return cand[best];
}

/* ---- CSV / TSV as a table ---- */
#define CSV_MAX_COLS 40
#define CSV_MAX_ROWS 20000
#define CSV_CELL_MAX 24                                                  /* a column is at most this many characters wide */
static int g_cell_max = CSV_CELL_MAX;                                    /* ... or this many while an archive's list is built (names are long) */

struct csv {
    char ***row;                        /* row[r][c] */
    int *ncol;
    int nrow, cap;
};

static void csv_free(struct csv *t)
{
    for (int r = 0; r < t->nrow; r++) {
        for (int c = 0; c < t->ncol[r]; c++)
            free(t->row[r][c]);
        free(t->row[r]);
    }
    free(t->row);
    free(t->ncol);
    memset(t, 0, sizeof(*t));
}

static int utf8_len(const char *s)
{
    int n = 0;
    for (; *s; s++)
        n += ((unsigned char)*s & 0xc0) != 0x80;
    return n;
}

/* Splits the text into records and fields (RFC 4180: quotes, doubled quotes, line breaks inside quotes). A last record that the 128 KB cut in half is dropped. */
static bool csv_parse(struct csv *t, const unsigned char *buf, size_t n, char delim, bool cut)
{
    memset(t, 0, sizeof(*t));
    char *f = malloc(n + 1);
    char **fields = malloc(CSV_MAX_COLS * sizeof(char *));
    if (!f || !fields) {
        free(f);
        free(fields);
        return false;
    }
    int nf = 0;
    size_t fl = 0;
    bool quoted = false, in_q = false, any = false;
    for (size_t i = 0; i <= n; i++) {
        int c = i < n ? buf[i] : -1;
        bool end_rec = false, end_field = false;
        if (in_q) {
            if (c < 0) {
                break;
            } else if (c == '"') {
                if (i + 1 < n && buf[i + 1] == '"') { f[fl++] = '"'; i++; }
                else in_q = false;
            } else {
                f[fl++] = c == '\n' || c == '\r' || c == '\t' ? ' ' : (char)(c < 0x20 ? '?' : c);
            }
            continue;
        }
        if (c == '"' && fl == 0 && !quoted) { in_q = quoted = true; any = true; continue; }
        if (c == delim) end_field = true;
        else if (c == '\n' || c < 0) end_rec = true;
        else if (c == '\r') continue;
        else { f[fl++] = c == '\t' ? ' ' : (char)(c < 0x20 ? '?' : c); any = true; continue; }
        if (end_field || end_rec) {
            if (nf < CSV_MAX_COLS) {
                f[fl] = 0;
                fields[nf++] = strdup(f);
            }
            fl = 0;
            quoted = false;
            if (end_rec) {
                bool empty = nf == 1 && !fields[0][0] && !any;           /* a blank line is no record */
                if (!empty && !(c < 0 && cut)) {
                    if (t->nrow == t->cap) {
                        t->cap = t->cap ? t->cap * 2 : 64;
                        t->row = realloc(t->row, (size_t)t->cap * sizeof(*t->row));
                        t->ncol = realloc(t->ncol, (size_t)t->cap * sizeof(int));
                    }
                    t->row[t->nrow] = malloc((size_t)nf * sizeof(char *));
                    memcpy(t->row[t->nrow], fields, (size_t)nf * sizeof(char *));
                    t->ncol[t->nrow++] = nf;
                } else {
                    for (int k = 0; k < nf; k++) free(fields[k]);
                }
                nf = 0;
                any = false;
                if (t->nrow >= CSV_MAX_ROWS)
                    break;
            }
        }
    }
    for (int k = 0; k < nf; k++)
        free(fields[k]);
    free(f);
    free(fields);
    return t->nrow > 0;
}

static bool csv_is_number(const char *s)
{
    while (*s == ' ') s++;
    if (!*s)
        return false;
    if (!(isdigit((unsigned char)*s) || ((*s == '-' || *s == '+' || *s == '.') && s[1])))
        return false;
    char *end;
    strtod(s, &end);
    while (*end == ' ') end++;
    return *end == 0;
}

struct str_buf { char *s; size_t n, cap; };
static void sb_add(struct str_buf *o, const char *s, size_t n)
{
    if (o->n + n + 1 > o->cap) {
        o->cap = (o->n + n + 1) * 2;
        o->s = realloc(o->s, o->cap);
    }
    memcpy(o->s + o->n, s, n);
    o->n += n;
    o->s[o->n] = 0;
}
/* Cell text cut to `w` characters (a cut one ends in "…"), written padded to `w` (right aligned for numbers). */
static void csv_put_cell(struct str_buf *o, const char *s, int w, bool right)
{
    int len = utf8_len(s), shown = len > w ? w : len;
    size_t bytes = 0;
    for (int k = 0; k < shown - (len > w ? 1 : 0); k++) {                /* whole characters */
        bytes++;
        while (((unsigned char)s[bytes] & 0xc0) == 0x80)
            bytes++;
    }
    int pad = w - shown;
    for (int k = 0; right && k < pad; k++) sb_add(o, " ", 1);
    sb_add(o, s, bytes);
    if (len > w)
        sb_add(o, "\xe2\x80\xa6", 3);
    for (int k = 0; !right && k < pad; k++) sb_add(o, " ", 1);
}

/* The rows as lines of text: columns padded to their widest cell, a bar between them, a rule under the header. The paint draws the header and the bars in
 * their own colours. False when it is no table (one column: a file that only has the extension). */
static bool pv_table_build(struct preview *pv, const struct csv *tp, int min_cols, int *capp)
{
    const struct csv t = *tp;
    int nc = 0;
    for (int r = 0; r < t.nrow; r++)
        nc = LM_MAX(nc, t.ncol[r]);
    if (nc < min_cols)
        return false;
    int w[CSV_MAX_COLS] = { 0 };
    bool num[CSV_MAX_COLS];
    for (int c = 0; c < nc; c++) {
        num[c] = t.nrow > 1;
        for (int r = 0; r < t.nrow; r++) {
            const char *cell = c < t.ncol[r] ? t.row[r][c] : "";
            w[c] = LM_MAX(w[c], LM_MIN(utf8_len(cell), g_cell_max));
            if (r > 0 && cell[0] && !csv_is_number(cell))
                num[c] = false;
        }
        w[c] = LM_MAX(w[c], 1);
    }
    for (int r = 0; r < t.nrow; r++) {
        struct str_buf o = { 0 };
        for (int c = 0; c < nc; c++) {
            if (c)
                sb_add(&o, "\xe2\x94\x82", 3);                          /* │ */
            sb_add(&o, " ", 1);
            csv_put_cell(&o, c < t.ncol[r] ? t.row[r][c] : "", w[c], num[c] && r > 0);
            sb_add(&o, " ", 1);
        }
        pv_line(pv, capp, o.s ? o.s : "", o.n);
        free(o.s);
        if (r == 0 && t.nrow > 1) {                                       /* the rule: ───┼─── */
            struct str_buf o2 = { 0 };
            for (int c = 0; c < nc; c++) {
                if (c)
                    sb_add(&o2, "\xe2\x94\xbc", 3);                    /* ┼ */
                for (int k = 0; k < w[c] + 2; k++)
                    sb_add(&o2, "\xe2\x94\x80", 3);                    /* ─ */
            }
            pv_line(pv, capp, o2.s, o2.n);
            free(o2.s);
        }
    }
    pv->tcols = nc;
    pv->trows = t.nrow - 1;
    return true;
}

static bool pv_table(struct preview *pv, const unsigned char *buf, size_t n, char delim, bool cut)
{
    struct csv t;
    if (!csv_parse(&t, buf, n, delim, cut))
        return false;
    int cap = 0;
    bool ok = pv_table_build(pv, &t, 2, &cap);
    csv_free(&t);
    return ok;
}

/* ---- a SQLite database: its tables, the rows of one as a table ---- */
#define DB_MAX_TABLES 64
#define DB_MAX_ROWS 2000

static void db_forget(struct preview *pv)
{
    for (int i = 0; i < pv->ndb; i++) {
        free(pv->dbname[i]);
        free(pv->dbsql[i]);
    }
    free(pv->dbname);
    free(pv->dbsql);
    free(pv->dbroot);
    pv->dbname = NULL;
    pv->dbsql = NULL;
    pv->dbroot = NULL;
    pv->ndb = 0;
    pv->tabrows = 0;
}

static bool db_schema_cb(void *u, int64_t rid, const uint8_t *rec, size_t len)
{
    (void)rid;
    struct preview *pv = u;
    struct sq_val v[5];
    if (pv->ndb >= DB_MAX_TABLES || sq_record(rec, len, v, 5) < 5)
        return true;
    if (v[0].type != SQ_TEXT || v[0].n != 5 || memcmp(v[0].p, "table", 5) || v[1].type != SQ_TEXT || v[3].type != SQ_INT || v[3].i < 1)
        return true;
    if (v[1].n >= 7 && !memcmp(v[1].p, "sqlite_", 7))
        return true;
    pv->dbname = realloc(pv->dbname, (size_t)(pv->ndb + 1) * sizeof(char *));
    pv->dbsql = realloc(pv->dbsql, (size_t)(pv->ndb + 1) * sizeof(char *));
    pv->dbroot = realloc(pv->dbroot, (size_t)(pv->ndb + 1) * sizeof(uint32_t));
    pv->dbname[pv->ndb] = strndup((const char *)v[1].p, v[1].n);
    pv->dbsql[pv->ndb] = v[4].type == SQ_TEXT ? strndup((const char *)v[4].p, v[4].n) : strdup("");
    pv->dbroot[pv->ndb] = (uint32_t)v[3].i;
    pv->ndb++;
    return true;
}

/* The column names of a CREATE TABLE statement (the first words of the definitions between the outer brackets), and which one is an INTEGER PRIMARY KEY
 * (its value is the rowid, the record holds NULL there). Returns the number of names. */
static int db_columns(const char *sql, char names[][64], int max, int *ipk)
{
    *ipk = -1;
    const char *p = strchr(sql, '(');
    if (!p)
        return 0;
    p++;
    int n = 0;
    while (*p && n < max) {
        while (*p == ' ' || *p == '\n' || *p == '\t' || *p == '\r') p++;
        const char *ds = p;
        int depth = 0;
        char q = 0;
        for (; *p; p++) {                                               /* up to the comma that ends this definition */
            if (q) { if (*p == q) q = 0; continue; }
            if (*p == '"' || *p == '\'' || *p == '`') q = *p;
            else if (*p == '[') q = ']';
            else if (*p == '(') depth++;
            else if (*p == ')') { if (depth == 0) break; depth--; }
            else if (*p == ',' && depth == 0) break;
        }
        const char *de = p;
        if (de == ds)
            break;
        static const char *const stop[] = { "constraint", "primary", "unique", "check", "foreign" };
        bool is_con = false;
        for (size_t k = 0; k < sizeof(stop) / sizeof(stop[0]); k++)
            if (!strncasecmp(ds, stop[k], strlen(stop[k])) && !isalnum((unsigned char)ds[strlen(stop[k])]))
                is_con = true;
        if (is_con)
            break;
        const char *ns = ds, *ne;
        if (*ds == '"' || *ds == '`' || *ds == '\'' || *ds == '[') {
            char cl = *ds == '[' ? ']' : *ds;
            ns = ds + 1;
            ne = memchr(ns, cl, (size_t)(de - ns));
            if (!ne) ne = de;
            ds = ne < de ? ne + 1 : de;
        } else {
            ne = ns;
            while (ne < de && *ne != ' ' && *ne != '\t' && *ne != '\n') ne++;
            ds = ne;
        }
        snprintf(names[n], 64, "%.*s", (int)(ne - ns < 63 ? ne - ns : 63), ns);
        while (ds < de && (*ds == ' ' || *ds == '\t' || *ds == '\n')) ds++;
        if (de - ds >= 7 && !strncasecmp(ds, "integer", 7) && (ds[7] == ' ' || ds + 7 >= de || ds[7] == '\n')) {
            for (const char *k = ds; k + 11 <= de; k++)
                if (!strncasecmp(k, "primary key", 11)) {
                    *ipk = n;
                    break;
                }
        }
        n++;
        if (*p == ',') p++;
        else break;
    }
    return n;
}

struct dbrows {
    struct csv *t;
    int ncols, ipk;
};

static void csv_push(struct csv *t, char **f, int n)
{
    if (t->nrow == t->cap) {
        t->cap = t->cap ? t->cap * 2 : 64;
        t->row = realloc(t->row, (size_t)t->cap * sizeof(*t->row));
        t->ncol = realloc(t->ncol, (size_t)t->cap * sizeof(int));
    }
    t->row[t->nrow] = f;
    t->ncol[t->nrow++] = n;
}

static bool db_rows_cb(void *u, int64_t rid, const uint8_t *rec, size_t len)
{
    struct dbrows *d = u;
    struct sq_val v[CSV_MAX_COLS];
    int n = sq_record(rec, len, v, CSV_MAX_COLS);
    if (n < 0)
        return true;
    int nc = d->ncols;
    char **f = calloc((size_t)nc, sizeof(char *));
    if (!f)
        return false;
    for (int c = 0; c < nc; c++) {
        char b[256];
        if (c == d->ipk) {
            snprintf(b, sizeof(b), "%lld", (long long)rid);
        } else if (c >= n || c >= CSV_MAX_COLS) {
            b[0] = 0;
        } else if (v[c].type == SQ_INT) {
            snprintf(b, sizeof(b), "%lld", (long long)v[c].i);
        } else if (v[c].type == SQ_FLOAT) {
            snprintf(b, sizeof(b), "%.15g", v[c].f);
        } else if (v[c].type == SQ_BLOB) {
            snprintf(b, sizeof(b), "<blob %zu>", v[c].n);
        } else if (v[c].type == SQ_TEXT) {
            size_t k = v[c].n < 200 ? v[c].n : 200;
            memcpy(b, v[c].p, k);
            b[k] = 0;
            for (size_t i = 0; i < k; i++)
                if ((unsigned char)b[i] < 0x20) b[i] = ' ';
        } else {
            b[0] = 0;                                                   /* NULL: an empty cell */
        }
        f[c] = strdup(b);
    }
    csv_push(d->t, f, nc);
    return true;
}

/* A SQLite file: the strip of table names (one line) and the first rows of table `tab` as a table. True when the file was a SQLite file (then `kind` is set:
 * a table, or an error line for text this reader cannot read). */
static bool pv_sqlite(struct preview *pv, const char *path, int tab)
{
    struct sq q;
    int r = sq_open(&q, path);
    if (r == -1)
        return false;
    int cap = 0;
    for (int i = 0; i < pv->nlines; i++)
        free(pv->lines[i]);
    pv->nlines = 0;
    free(pv->lines);
    pv->lines = NULL;
    db_forget(pv);
    pv->dbkind = 0;
    pv->top = pv->left = 0;
    if (r == -2) {
        pv->kind = PV_ERROR;
        pv_linef(pv, &cap, tr("A SQLite database with UTF-16 text: not shown."));
        return true;
    }
    sq_scan(&q, 1, 500, db_schema_cb, pv);
    if (pv->ndb == 0) {
        sq_close(&q);
        pv->kind = PV_ERROR;
        pv_linef(pv, &cap, tr("A SQLite database with no tables."));
        return true;
    }
    pv->dbtab = LM_CLAMP(tab, 0, pv->ndb - 1);
    char names[CSV_MAX_COLS][64];
    int ipk, nc = db_columns(pv->dbsql[pv->dbtab], names, CSV_MAX_COLS, &ipk);
    struct csv t = { 0 };
    char **hdr = calloc((size_t)(nc > 0 ? nc : 1), sizeof(char *));
    for (int c = 0; c < nc; c++)
        hdr[c] = strdup(names[c]);
    struct dbrows d = { &t, nc, ipk };
    if (nc > 0)
        csv_push(&t, hdr, nc);
    else
        free(hdr);
    int rows = nc > 0 ? sq_scan(&q, pv->dbroot[pv->dbtab], DB_MAX_ROWS, db_rows_cb, &d) : 0;
    sq_close(&q);
    struct str_buf strip = { 0 };                                       /* the line of table names (it is painted from the names; the text is for the dump) */
    for (int i = 0; i < pv->ndb; i++) {
        sb_add(&strip, " ", 1);
        sb_add(&strip, pv->dbname[i], strlen(pv->dbname[i]));
        sb_add(&strip, " ", 1);
    }
    pv_line(pv, &cap, strip.s, strip.n);
    free(strip.s);
    pv->tabrows = 1;
    pv->kind = PV_TABLE;
    if (nc < 1 || !pv_table_build(pv, &t, 1, &cap)) {
        pv_linef(pv, &cap, tr("(a table this reader cannot show: WITHOUT ROWID, virtual)"));
        pv->tcols = pv->trows = 0;
    } else if (rows == 0) {
        pv_linef(pv, &cap, tr("(no rows)"));
    } else if (rows >= DB_MAX_ROWS) {
        pv_linef(pv, &cap, tr("... the first %d rows"), DB_MAX_ROWS);
    }
    csv_free(&t);
    snprintf(pv->info, sizeof(pv->info), trn("SQLite, %d table, table %d: %s", "SQLite, %d tables, table %d: %s", pv->ndb), pv->ndb, pv->dbtab + 1, pv->dbname[pv->dbtab]);
    return true;
}

/* ---- a spreadsheet (Excel, OpenDocument): its sheets, the first rows of one as a table ---- */
#define XL_MAX_ROWS 2000

/* A workbook (.xlsx / .xlsm / .xltx / .xltm): the strip of sheet names and the first rows of sheet `sheet`, the row numbers in the first column and the
 * letters A, B, C ... as the header. True when the file was a workbook (then `kind` is a table, or an error line for one that cannot be read). */
static bool pv_xlsx(struct preview *pv, const char *path, int sheet)
{
    struct xl_book b;
    char err[200] = "";
    int r = xl_read(path, sheet, XL_MAX_ROWS, CSV_MAX_COLS - 1, &b, err, sizeof(err));
    if (r == -1)
        return false;
    int cap = 0;
    for (int i = 0; i < pv->nlines; i++)
        free(pv->lines[i]);
    pv->nlines = 0;
    free(pv->lines);
    pv->lines = NULL;
    db_forget(pv);
    pv->dbkind = 1;
    pv->top = pv->left = 0;
    if (r < 0) {
        size_t tl = 0;
        unsigned char *thumb = ext_is(path, "numbers") ? xl_thumbnail(path, &tl) : NULL;
        char ierr[100];
        if (thumb && lm_img_decode(thumb, tl, &pv->img, ierr, sizeof(ierr)) == 0) {       /* a Numbers file that could not be read: its own picture of the first sheet */
            free(thumb);
            pv->kind = PV_IMAGE;
            snprintf(pv->info, sizeof(pv->info), tr("Numbers: the table could not be read (%s) - the document's own picture, %dx%d"), err, pv->img.w, pv->img.h);
            return true;
        }
        free(thumb);
        pv->kind = PV_ERROR;
        pv_linef(pv, &cap, tr("A workbook that cannot be shown:"));
        pv_linef(pv, &cap, "%s", err);
        return true;
    }
    pv->ndb = b.nsheets;
    pv->dbname = calloc((size_t)b.nsheets, sizeof(char *));
    pv->dbsql = calloc((size_t)b.nsheets, sizeof(char *));
    pv->dbroot = calloc((size_t)b.nsheets, sizeof(uint32_t));
    pv->dbtab = b.sheet;
    struct str_buf strip = { 0 };
    for (int i = 0; i < b.nsheets; i++) {
        pv->dbname[i] = strdup(b.sheet_name[i]);
        sb_add(&strip, " ", 1);
        sb_add(&strip, b.sheet_name[i], strlen(b.sheet_name[i]));
        sb_add(&strip, " ", 1);
    }
    pv_line(pv, &cap, strip.s ? strip.s : "", strip.n);
    free(strip.s);
    pv->tabrows = 1;
    pv->kind = PV_TABLE;
    struct csv t = { 0 };
    if (b.nrows > 0) {
        char **hdr = calloc((size_t)b.ncols, sizeof(char *));
        for (int c = 0; c < b.ncols; c++)
            hdr[c] = strdup(b.head[c]);
        csv_push(&t, hdr, b.ncols);
        for (int i = 0; i < b.nrows; i++)
            csv_push(&t, b.cell[i], b.ncols);                          /* the cells change hands */
        int nrows = b.nrows;
        b.nrows = 0;                                                    /* (the rows now belong to `t`) */
        if (!pv_table_build(pv, &t, 1, &cap))
            pv_linef(pv, &cap, tr("(no columns)"));
        else if (b.more_rows && b.last_row > 0)
            pv_linef(pv, &cap, tr("... the first %d rows (the sheet goes down to row %d)"), nrows, b.last_row);
        else if (b.more_rows)
            pv_linef(pv, &cap, tr("... the first %d rows"), nrows);
        if (b.more_cols)
            pv_linef(pv, &cap, tr("... the first %d columns"), CSV_MAX_COLS - 1);
        int o = snprintf(pv->info, sizeof(pv->info), "%s, ", b.kind ? b.kind : tr("Excel"));
        o += snprintf(pv->info + o, sizeof(pv->info) - (size_t)o, trn("%d sheet, sheet %d: %s, ", "%d sheets, sheet %d: %s, ", b.nsheets), b.nsheets, b.sheet + 1, pv->dbname[pv->dbtab]);
        if (o < (int)sizeof(pv->info))
            snprintf(pv->info + o, sizeof(pv->info) - (size_t)o, trn("%d row", "%d rows", nrows), nrows);
    } else {
        pv_linef(pv, &cap, tr("(an empty sheet)"));
        {
        int o = snprintf(pv->info, sizeof(pv->info), "%s, ", b.kind ? b.kind : tr("Excel"));
        snprintf(pv->info + o, sizeof(pv->info) - (size_t)o, trn("%d sheet, sheet %d: %s, empty", "%d sheets, sheet %d: %s, empty", b.nsheets), b.nsheets, b.sheet + 1, pv->dbname[pv->dbtab]);
        }
    }
    csv_free(&t);
    xl_free(&b);
    return true;
}

/* ---- a word processor document or a presentation: its text as a Markdown page ---- */
static bool is_office_doc_path(const char *path)
{
    static const char *const exts[] = { "docx", "docm", "dotx", "dotm", "odt", "ott", "pptx", "pptm", "potx", "ppsx", "odp", "otp", "epub", "doc", "dot", "ppt", "pps", "pot", "rtf" };
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++)
        if (ext_is(path, exts[i]))
            return true;
    return false;
}

static bool pv_document(struct preview *pv, const char *path)
{
    char *md = NULL, info[120] = "", err[160] = "";
    size_t mn = 0;
    int r = xl_document(path, &md, &mn, info, sizeof(info), err, sizeof(err));
    if (r == -1)
        return false;
    int cap = 0;
    if (r < 0) {
        pv->kind = PV_ERROR;
        pv_linef(pv, &cap, tr("A document that cannot be shown:"));
        pv_linef(pv, &cap, "%s", err);
        return true;
    }
    pv->kind = PV_MARKDOWN;
    pv->md = md_parse(md, mn);
    pv->top = 0;
    snprintf(pv->info, sizeof(pv->info), "%s", info);
    free(md);
    return true;
}

/* ---- an archive: the entries as a table (names, sizes, times; never the contents) ---- */
#define ARC_MAX_ENTRIES 5000

static bool pv_archive(struct preview *pv, const char *path)
{
    struct arc_list a;
    char err[160] = "";
    int r = arc_read(path, ARC_MAX_ENTRIES, &a, err, sizeof(err));
    if (r == -1)
        return false;
    int cap = 0;
    if (r < 0) {
        pv->kind = PV_ERROR;
        pv_linef(pv, &cap, tr("An archive that cannot be listed:"));
        pv_linef(pv, &cap, "%s", err);
        return true;
    }
    bool times = false;
    for (int i = 0; i < a.n; i++)
        times |= a.mtime[i][0] != 0;
    int nc = 2 + (a.has_packed ? 1 : 0) + (times ? 1 : 0);
    struct csv t = { 0 };
    char **hdr = calloc((size_t)nc, sizeof(char *));
    int c = 0;
    hdr[c++] = strdup(tr("Name"));
    hdr[c++] = strdup(tr("Size"));
    if (a.has_packed)
        hdr[c++] = strdup(tr("Packed"));
    if (times)
        hdr[c++] = strdup(tr("Modified"));
    csv_push(&t, hdr, nc);
    for (int i = 0; i < a.n; i++) {
        char **row = calloc((size_t)nc, sizeof(char *));
        char num[32];
        c = 0;
        row[c++] = strdup(a.name[i]);
        snprintf(num, sizeof(num), a.size[i] >= 0 ? "%lld" : "", a.size[i]);
        row[c++] = strdup(num);
        if (a.has_packed) {
            snprintf(num, sizeof(num), a.packed[i] >= 0 ? "%lld" : "", a.packed[i]);
            row[c++] = strdup(num);
        }
        if (times)
            row[c++] = strdup(a.mtime[i]);
        csv_push(&t, row, nc);
    }
    pv->kind = PV_TABLE;
    pv->top = pv->left = 0;
    g_cell_max = 48;
    if (!pv_table_build(pv, &t, 1, &cap))
        pv_linef(pv, &cap, tr("(no entries)"));
    g_cell_max = CSV_CELL_MAX;
    if (a.total == 0)
        pv_linef(pv, &cap, tr("(an empty archive)"));
    else if (a.total > a.n)
        pv_linef(pv, &cap, tr("... the first %d of %lld entries"), a.n, a.total);
    if (a.note[0])
        pv_linef(pv, &cap, "%s", a.note);
    char us[32], ps[32];
    human_size((off_t)a.total_size, us, sizeof(us));
    human_size((off_t)a.total_packed, ps, sizeof(ps));
    {
        int o = snprintf(pv->info, sizeof(pv->info), trn("%s, %lld entry, %s unpacked", "%s, %lld entries, %s unpacked", (long)a.total), a.kind, a.total, us);
        if (a.has_packed && o < (int)sizeof(pv->info))
            snprintf(pv->info + o, sizeof(pv->info) - (size_t)o, tr(", %s packed"), ps);
    }
    csv_free(&t);
    arc_free(&a);
    return true;
}

/* ---- Parquet: the first rows as a table ---- */
#define PQ_MAX_ROWS 2000

static bool pv_parquet(struct preview *pv, const char *path)
{
    struct pq_table t;
    char err[200];
    int r = pq_read(path, PQ_MAX_ROWS, &t, err, sizeof(err));
    if (r == -1)
        return false;
    int cap = 0;
    if (r < 0) {
        pv->kind = PV_ERROR;
        pv_linef(pv, &cap, tr("A Parquet file that cannot be shown:"));
        pv_linef(pv, &cap, "%s", err);
        return true;
    }
    struct csv c = { 0 };
    char **hdr = calloc((size_t)t.ncols, sizeof(char *));
    for (int i = 0; i < t.ncols; i++)
        hdr[i] = strdup(t.name[i]);
    csv_push(&c, hdr, t.ncols);
    for (int i = 0; i < t.nrows; i++) {
        csv_push(&c, t.cell[i], t.ncols);                                  /* the cells change hands */
        t.cell[i] = NULL;
    }
    pv->kind = PV_TABLE;
    if (!pv_table_build(pv, &c, 1, &cap))
        pv_linef(pv, &cap, tr("(no columns)"));
    else if (t.total_rows > t.nrows)
        pv_linef(pv, &cap, tr("... the first %d of %lld rows"), t.nrows, t.total_rows);
    snprintf(pv->info, sizeof(pv->info), trn("Parquet, %lld rows, %d columns, %d row group", "Parquet, %lld rows, %d columns, %d row groups", t.row_groups), t.total_rows, t.ncols, t.row_groups);
    csv_free(&c);
    t.nrows = 0;                                                        /* (the rows now belong to `c`, freed above) */
    pq_free(&t);
    return true;
}

/* ---- JSON as a tree ---- */
#define JSON_MAX_NODES 60000
enum { FMT_JSON, FMT_YAML, FMT_XML, FMT_TOML, FMT_INI };                                    /* what pv_json reads into the tree */

static bool json_container(const struct json *n)
{
    return n->type == JSON_ARR || n->type == JSON_OBJ;
}

static int json_count(const struct json *n)
{
    int c = 0;
    for (const struct json *k = n->child; k; k = k->next)
        c++;
    return c;
}

static void json_flatten(struct preview *pv, const struct json *n, int depth, int aidx)
{
    if (pv->njr >= JSON_MAX_NODES)
        return;
    int me = pv->njr++;
    pv->jr[me] = (struct jrow){ n, depth, 0, aidx, json_container(n) && depth < 2 };      /* the root and its children are open, deeper ones closed */
    int i = 0;
    for (const struct json *k = n->child; k; k = k->next)
        json_flatten(pv, k, depth + 1, n->type == JSON_ARR ? i++ : -1);
    pv->jr[me].end = pv->njr;
}

/* The pieces of a row's text: the key (or [i]) and the value (a summary for an object / array). */
static void json_parts(const struct jrow *r, char *key, size_t kn, char *val, size_t vn)
{
    const struct json *n = r->n;
    if (r->aidx >= 0)
        snprintf(key, kn, "[%d]", r->aidx);
    else
        snprintf(key, kn, "%s", n->key ? n->key : "");
    char tmp[240];
    switch (n->type) {
    case JSON_OBJ: snprintf(val, vn, json_count(n) ? "{%d}" : "{}", json_count(n)); return;
    case JSON_ARR: snprintf(val, vn, json_count(n) ? "[%d]" : "[]", json_count(n)); return;
    case JSON_BOOL: snprintf(val, vn, "%s", n->b ? "true" : "false"); return;
    case JSON_NULL: snprintf(val, vn, "null"); return;
    case JSON_NUM: snprintf(val, vn, "%s", n->str ? n->str : ""); return;
    default: break;
    }
    size_t k = 0;
    const char *s = n->str ? n->str : "";
    tmp[k++] = '"';
    int chars = 0;
    for (; *s && k < sizeof(tmp) - 8 && chars < 160; s++) {                /* one line, 160 characters */
        unsigned char c = (unsigned char)*s;
        chars += (c & 0xc0) != 0x80;
        tmp[k++] = c < 0x20 ? ' ' : (char)c;
    }
    if (*s) {
        while (k > 0 && ((unsigned char)tmp[k - 1] & 0xc0) == 0x80)
            k--;
        if (k > 0 && ((unsigned char)tmp[k - 1] & 0x80))
            k--;
        memcpy(tmp + k, "\xe2\x80\xa6", 3);
        k += 3;
    }
    tmp[k++] = '"';
    tmp[k] = 0;
    snprintf(val, vn, "%s", tmp);
}

/* The rows that show (a closed node hides everything below it) as lines of text. */
static void json_rebuild(struct preview *pv)
{
    for (int i = 0; i < pv->nlines; i++)
        free(pv->lines[i]);
    pv->nlines = 0;
    free(pv->jvis);
    pv->jvis = malloc((size_t)(pv->njr + 1) * sizeof(int));
    if (!pv->jvis)
        return;
    free(pv->lines);
    pv->lines = NULL;
    int cap = 0;
    for (int i = 0; i < pv->njr;) {
        const struct jrow *r = &pv->jr[i];
        char key[300], val[300], line[700];
        json_parts(r, key, sizeof(key), val, sizeof(val));
        int k = snprintf(line, sizeof(line), "%*s%s %s%s%s", r->depth * 2, "", json_container(r->n) && r->n->child ? (r->open ? "\xe2\x96\xbe" : "\xe2\x96\xb8") : " ",
                         key, key[0] ? ": " : "", val);
        pv->jvis[pv->nlines] = i;
        pv_line(pv, &cap, line, (size_t)(k < (int)sizeof(line) ? k : (int)sizeof(line) - 1));
        i = r->open || !json_container(r->n) ? i + 1 : r->end;
    }
}

/* A .json (or, as `fmt` says, a .yaml / .xml / .toml / .ini) file whole in the buffer: a tree, the first levels open. False when it is no such file, or only a scalar (then it is plain text). */
static bool pv_json(struct preview *pv, const unsigned char *buf, size_t n, int fmt)
{
    char *text = malloc(n + 1);
    if (!text)
        return false;
    memcpy(text, buf, n);
    text[n] = 0;
    struct json *root = fmt == FMT_YAML ? yaml_parse(text) : fmt == FMT_XML ? xml_parse(text) : fmt == FMT_TOML ? toml_parse(text) : fmt == FMT_INI ? ini_parse(text) : json_parse(text);
    free(text);
    if (!root || !json_container(root)) {
        json_free(root);
        return false;
    }
    pv->jr = calloc(JSON_MAX_NODES, sizeof(struct jrow));
    if (!pv->jr) {
        json_free(root);
        return false;
    }
    pv->jroot = root;
    pv->njr = 0;
    json_flatten(pv, root, 0, -1);
    json_rebuild(pv);
    return true;
}

/* A click on a row (line index) opens or closes it; Shift+Right opens every node, Shift+Left closes all but the root. */
static void json_toggle(struct preview *pv, int line)
{
    if (line < 0 || line >= pv->nlines || !pv->jvis)
        return;
    struct jrow *r = &pv->jr[pv->jvis[line]];
    if (json_container(r->n) && r->n->child) {
        r->open = !r->open;
        json_rebuild(pv);
    }
}

static void json_all(struct preview *pv, bool open)
{
    for (int i = 0; i < pv->njr; i++)
        pv->jr[i].open = json_container(pv->jr[i].n) && (open || i == 0);
    json_rebuild(pv);
}

static void pv_hex(struct preview *pv, const unsigned char *buf, size_t n)
{
    int cap = 0;
    for (size_t off = 0; off < n; off += 8) {                            /* 8 bytes a line: it fits half a window */
        char b[96], asc[12];
        int k = snprintf(b, sizeof(b), "%08zx ", off);
        for (size_t j = 0; j < 8; j++) {
            if (off + j < n) {
                k += snprintf(b + k, sizeof(b) - (size_t)k, " %02x", buf[off + j]);
                asc[j] = buf[off + j] >= 0x20 && buf[off + j] < 0x7f ? (char)buf[off + j] : '.';
            } else {
                k += snprintf(b + k, sizeof(b) - (size_t)k, "   ");
                asc[j] = ' ';
            }
        }
        asc[8] = 0;
        snprintf(b + k, sizeof(b) - (size_t)k, "  |%s|", asc);
        pv_line(pv, &cap, b, strlen(b));
    }
}

/* Loads what the preview pane will show for `path` (a file, a folder, or an error text). Always sets some kind. */
static bool is_markdown_path(const char *p)
{
    return ext_is(p, "md") || ext_is(p, "markdown") || ext_is(p, "mdown") || ext_is(p, "mkd");
}

static bool is_ini_path(const char *p)
{
    static const char *const ext[] = { "ini", "conf", "cfg", "desktop", "service", "timer", "socket", "mount", "properties", "editorconfig" };
    for (size_t i = 0; i < sizeof(ext) / sizeof(ext[0]); i++)
        if (ext_is(p, ext[i]))
            return true;
    return false;
}

static bool is_xml_path(const char *p)
{
    static const char *const ext[] = { "xml", "svg", "xhtml", "plist", "rss", "atom", "gpx", "kml", "xsd", "xsl", "xslt", "csproj", "pom", "xaml", "ui" };
    for (size_t i = 0; i < sizeof(ext) / sizeof(ext[0]); i++)
        if (ext_is(p, ext[i]))
            return true;
    return false;
}

/* ---- certificates, requests, revocation lists and keys: described as JSON text and shown in the tree ---- */
static bool is_cert_path(const char *path)
{
    static const char *const exts[] = { "pem", "crt", "cer", "der", "csr", "crl", "key", "pub" };
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++)
        if (ext_is(path, exts[i]))
            return true;
    return false;
}

static bool pv_cert(struct preview *pv, const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    enum { CERT_MAX = 4 << 20 };
    unsigned char *buf = malloc(CERT_MAX + 1);
    ssize_t n = buf ? read(fd, buf, CERT_MAX) : -1;
    close(fd);
    char info[160] = "";
    char *js = n > 0 ? cert_json(buf, (size_t)n, info, sizeof(info)) : NULL;
    free(buf);
    if (!js)
        return false;
    bool ok = pv_json(pv, (const unsigned char *)js, strlen(js), FMT_JSON);
    free(js);
    if (ok)
        snprintf(pv->info, sizeof(pv->info), "%s", info);
    return ok;
}

/* ---- an executable, a library, an object file: what the file says about itself, as a JSON tree ---- */
static bool pv_exe(struct preview *pv, const char *path)
{
    char info[200] = "";
    char *js = exe_json(path, info, sizeof(info));
    if (!js)
        return false;
    bool ok = pv_json(pv, (const unsigned char *)js, strlen(js), FMT_JSON);
    free(js);
    if (ok)
        snprintf(pv->info, sizeof(pv->info), "%s", info);
    return ok;
}

/* ---- a binary property list, a torrent file, a Jupyter notebook ---- */
static bool pv_data(struct preview *pv, const char *path, int what)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    enum { DATA_MAX = 16 << 20 };
    unsigned char *buf = malloc(DATA_MAX + 1);
    ssize_t n = buf ? read(fd, buf, DATA_MAX) : -1;
    close(fd);
    char info[200] = "";
    bool ok = false;
    if (n > 0 && what == 2) {
        size_t ml = 0;
        char *md = ipynb_markdown((const char *)buf, (size_t)n, &ml, info, sizeof(info));
        if (md) {
            pv->kind = PV_MARKDOWN;
            pv->md = md_parse(md, ml);
            pv->top = 0;
            snprintf(pv->info, sizeof(pv->info), "%s", info);
            free(md);
            ok = true;
        }
    } else if (n > 0) {
        char *js = what == 0 ? bplist_json(buf, (size_t)n, info, sizeof(info)) : torrent_json(buf, (size_t)n, info, sizeof(info));
        if (js) {
            ok = pv_json(pv, (const unsigned char *)js, strlen(js), FMT_JSON);
            if (ok)
                snprintf(pv->info, sizeof(pv->info), "%s", info);
            free(js);
        }
    }
    free(buf);
    return ok;
}

/* ---- a font: a sample of text in the font itself, and what the file says about it ---- */
static void pv_field(struct preview *pv, int *cap, const char *label, const char *text)
{
    if (!text[0])
        return;
    size_t ll = strlen(label), width = 60, n = strlen(text), i = 0;
    int lines = 0;
    while (i < n && lines < 8) {
        size_t take = n - i < width - ll ? n - i : width - ll;
        if (i + take < n) {                                             /* cut at a blank when there is one */
            size_t k = take;
            while (k > 10 && text[i + k] != ' ')
                k--;
            if (k > 10)
                take = k;
        }
        pv_linef(pv, cap, "%s%.*s", lines ? "" : label, (int)take, text + i);
        if (lines == 0 && ll > 0) {
            /* the next lines are indented under the text */
        }
        i += take;
        while (i < n && text[i] == ' ')
            i++;
        lines++;
        if (lines == 1)
            label = "";
    }
}

static bool pv_font(struct preview *pv, const char *path)
{
    struct font_info fi;
    char err[160] = "";
    int r = font_read(path, &fi, err, sizeof(err));
    if (r == -1)
        return false;
    int cap = 0;
    if (r < 0) {
        pv->kind = PV_ERROR;
        pv_linef(pv, &cap, tr("A font that cannot be shown:"));
        pv_linef(pv, &cap, "%s", err);
        return true;
    }
    pv->kind = PV_FONT;
    pv->top = 0;
    if (fi.alpha && fi.w > 0 && fi.h > 0) {                             /* the coverage -> pixels: the text colour over the pane's own */
        uint32_t fg = COL_FG, bg = COL_BG;
        pv->img.w = fi.w;
        pv->img.h = fi.h;
        pv->img.px = malloc((size_t)fi.w * (size_t)fi.h * sizeof(uint32_t));
        for (size_t i = 0; pv->img.px && i < (size_t)fi.w * (size_t)fi.h; i++) {
            unsigned a = fi.alpha[i], ia = 255 - a;
            uint32_t rr = (((fg >> 16) & 255) * a + ((bg >> 16) & 255) * ia) / 255, gg = (((fg >> 8) & 255) * a + ((bg >> 8) & 255) * ia) / 255,
                     bb = ((fg & 255) * a + (bg & 255) * ia) / 255;
            pv->img.px[i] = rr << 16 | gg << 8 | bb;
        }
        pv->imgrows = (fi.h / 2 + LM_FONT_H - 1) / LM_FONT_H + 1;
        for (int i = 0; i < pv->imgrows; i++)
            pv_linef(pv, &cap, "%s", "");
    }
    char name[300];
    snprintf(name, sizeof(name), "%s%s%s", fi.family, fi.style[0] ? " " : "", fi.style);
    pv_field(pv, &cap, tr("Name: "), fi.full[0] ? fi.full : name);
    pv_field(pv, &cap, tr("Family: "), fi.family);
    pv_field(pv, &cap, tr("Style: "), fi.style);
    pv_field(pv, &cap, tr("Version: "), fi.version);
    pv_field(pv, &cap, tr("PostScript: "), fi.psname);
    char t[200];
    snprintf(t, sizeof(t), tr("%d glyphs, %d units per em, weight %d%s%s%s"), fi.glyphs, fi.units, fi.weight, fi.italic ? tr(", italic") : "", fi.monospace ? tr(", monospaced") : "",
             fi.cff ? tr(", CFF outlines (no sample: only TrueType outlines are drawn)") : "");
    pv_field(pv, &cap, tr("Glyphs: "), t);
    pv_field(pv, &cap, tr("Scripts: "), fi.scripts);
    pv_field(pv, &cap, tr("Designer: "), fi.designer);
    pv_field(pv, &cap, tr("Made by: "), fi.manufacturer);
    pv_field(pv, &cap, tr("Copyright: "), fi.copyright);
    pv_field(pv, &cap, tr("License: "), fi.license);
    pv_field(pv, &cap, tr("License URL: "), fi.license_url);
    pv_field(pv, &cap, tr("About: "), fi.description);
    snprintf(pv->info, sizeof(pv->info), tr("Font%s, %.100s, %d glyphs"), fi.woff ? " (WOFF)" : "", name[0] ? name : tr("unnamed"), fi.glyphs);
    font_free(&fi);
    return true;
}

/* ---- a PDF: its text (and what it says about itself) as plain lines ---- */
static bool pv_pdf(struct preview *pv, const char *path)
{
    struct pdf_info pi;
    char *text = NULL, err[160] = "";
    int r = pdf_text(path, 40, 150000, &pi, &text, err, sizeof(err));
    if (r == -1)
        return false;
    int cap = 0;
    if (r < 0) {
        pv->kind = PV_ERROR;
        pv_linef(pv, &cap, tr("A PDF whose text cannot be shown:"));
        pv_linef(pv, &cap, "%s", err);
        return true;
    }
    pv->kind = PV_TEXT;
    pv->top = 0;
    if (pi.title[0])
        pv_linef(pv, &cap, tr("Title:    %s"), pi.title);
    if (pi.author[0])
        pv_linef(pv, &cap, tr("Author:   %s"), pi.author);
    if (pi.subject[0])
        pv_linef(pv, &cap, tr("Subject:  %s"), pi.subject);
    if (pi.created[0])
        pv_linef(pv, &cap, tr("Created:  %s"), pi.created);
    if (pi.producer[0])
        pv_linef(pv, &cap, tr("Made by:  %s"), pi.producer);
    pv_linef(pv, &cap, tr("Pages:    %d%s"), pi.pages, pi.pages_read < pi.pages ? tr(" (the text of the first ones follows)") : "");
    pv_linef(pv, &cap, "%s", "");
    for (const char *p = text; *p;) {
        const char *e = strchr(p, '\n');
        size_t l = e ? (size_t)(e - p) : strlen(p);
        if (l == 0)
            pv_line(pv, &cap, "", 0);
        while (l > 0) {                                                 /* long lines are broken at a blank, about 60 characters in */
            size_t cut = 0, chars = 0, lastsp = 0;
            while (cut < l && chars < 60) {
                if (p[cut] == ' ')
                    lastsp = cut;
                cut++;
                while (cut < l && ((unsigned char)p[cut] & 0xc0) == 0x80)
                    cut++;
                chars++;
            }
            if (cut < l && lastsp > 20)
                cut = lastsp;
            size_t ll = cut;
            while (ll > 0 && p[ll - 1] == ' ')
                ll--;
            pv_line(pv, &cap, p, ll);
            p += cut;
            l -= cut;
            while (l > 0 && *p == ' ') {
                p++;
                l--;
            }
        }
        p += (e ? 1 : 0);
    }
    snprintf(pv->info, sizeof(pv->info), trn("PDF %s, %d page%s%s", "PDF %s, %d pages%s%s", pi.pages), pi.version, pi.pages, pi.producer[0] ? ", " : "", pi.producer);
    free(text);
    return true;
}

/* Is a file of a network place, of that size, a video (by its name: it is not read for this)? */
static bool net_video(const char *path, long long size)
{
    return lm_video_name(path) || (lm_video_maybe(path) && size >= LM_VIDEO_MAYBE_MIN);
}

static void preview_load(struct preview *pv, const char *path, bool hidden)
{
    preview_clear(pv);
    const char *base = strrchr(path, '/');
    snprintf(pv->title, sizeof(pv->title), "%s", base ? base + 1 : path);
    int cap = 0;
    struct stat st;
    if (is_net(path) && net_video(path, pv->net_size) && ffpipe_ffmpeg_path()) {     /* a video is read from the server as far as the picture needs */
        char nsz[32];
        human_size((off_t)pv->net_size, nsz, sizeof(nsz));
        snprintf(pv->info, sizeof(pv->info), "%s", nsz);
        pv->kind = PV_VIDEO_WAIT;
        return;
    }
    if (is_net(path)) {                                                  /* nothing else is read from the network just for a look */
        pv->kind = PV_ERROR;
        pv_linef(pv, &cap, tr("No preview of a network place: copy the file first (F5)"));
        return;
    }
    if (stat(path, &st) < 0) {
        pv->kind = PV_ERROR;
        pv_linef(pv, &cap, "%s", strerror(errno));
        return;
    }
    if (S_ISDIR(st.st_mode)) {
        struct pane tmp = { 0 };
        char err[200];
        pv->kind = PV_DIR;
        if (list_dir(&tmp, path, hidden, err, sizeof(err)) < 0) {
            pv->kind = PV_ERROR;
            pv_linef(pv, &cap, "%s", err);
            return;
        }
        snprintf(pv->info, sizeof(pv->info), trn("folder, %d item", "folder, %d items", tmp.n), tmp.n);
        for (int i = 0; i < tmp.n; i++)
            pv_linef(pv, &cap, "%s%s", tmp.e[i].name, tmp.e[i].dir ? "/" : "");
        entries_free(&tmp);
        free(tmp.e);
        return;
    }
    char sz[32];
    human_size(st.st_size, sz, sizeof(sz));
    snprintf(pv->info, sizeof(pv->info), "%s", sz);
    if (!S_ISREG(st.st_mode)) {
        pv->kind = PV_ERROR;
        pv_linef(pv, &cap, tr("not a plain file"));
        return;
    }
    if (classify(path) == K_VIDEO) {                                     /* a picture of the video comes from mellagui-view (video_poll below) */
        pv->kind = PV_VIDEO_WAIT;
        return;
    }
    if (classify(path) == K_IMAGE) {
        if ((unsigned long long)st.st_size > PREVIEW_MAX_IMAGE) {
            pv->kind = PV_ERROR;
            pv_linef(pv, &cap, tr("the picture is too big to preview (%s)"), sz);
            return;
        }
        char err[200];
        if (lm_img_load(path, &pv->img, err, sizeof(err)) < 0) {
            pv->kind = PV_ERROR;
            pv_linef(pv, &cap, "%s", err);
            return;
        }
        pv->kind = PV_IMAGE;
        snprintf(pv->info, sizeof(pv->info), "%s, %dx%d", sz, pv->img.w, pv->img.h);
        struct lm_exif ex;
        if (lm_exif_read_file(path, &ex))
            pv->nexif = lm_exif_lines(&ex, pv->exif, 8);
        return;
    }
    if (ffaudio_name_is_audio(path)) {                                   /* a sound file: its picture and tags, and a way to play it (paint_audio) */
        char err[200];
        if (!ffaudio_probe(path, &pv->ai, err, sizeof(err))) {
            pv->kind = PV_ERROR;
            pv_linef(pv, &cap, "%s", err);
            return;
        }
        if (pv->ai.cover && !ffaudio_cover(path, &pv->img))
            pv->img.px = NULL;
        pv->kind = PV_AUDIO;
        unsigned secs = (unsigned)(pv->ai.duration_ms / 1000);
        snprintf(pv->info, sizeof(pv->info), "%s, %u:%02u, %s", sz, secs / 60, secs % 60, pv->ai.codec);
        return;
    }
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        pv->kind = PV_ERROR;
        pv_linef(pv, &cap, tr("cannot read: %s"), strerror(errno));
        return;
    }
    unsigned char *buf = malloc(PREVIEW_MAX_BYTES + 1);
    ssize_t n = buf ? read(fd, buf, PREVIEW_MAX_BYTES) : -1;
    close(fd);
    if (n < 0) {
        free(buf);
        pv->kind = PV_ERROR;
        pv_linef(pv, &cap, tr("cannot read: %s"), strerror(errno));
        return;
    }
    if (n >= 100 && !memcmp(buf, "SQLite format 3\0", 16) && (pv_sqlite(pv, path, 0), pv->kind == PV_TABLE || pv->kind == PV_ERROR)) {
        /* a SQLite database: the strip of tables and the rows of the first one */
    } else if (n >= 12 && !memcmp(buf, "PAR1", 4) && (pv_parquet(pv, path), pv->kind == PV_TABLE || pv->kind == PV_ERROR)) {
        /* a Parquet file: its first rows as a table */
    } else if (n >= 30 && (!memcmp(buf, "PK\3\4", 4) || !memcmp(buf, "\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1", 8)) &&
               (ext_is(path, "xlsx") || ext_is(path, "xlsm") || ext_is(path, "xltx") || ext_is(path, "xltm") || ext_is(path, "xls") || ext_is(path, "xlt") || ext_is(path, "ods") || ext_is(path, "ots") || ext_is(path, "numbers")) &&
               (pv_xlsx(pv, path, 0), pv->kind == PV_TABLE || pv->kind == PV_ERROR || pv->kind == PV_IMAGE)) {
        /* a workbook (Excel .xlsx / .xls, OpenDocument .ods): the strip of sheets and the rows of the first one */
    } else if ((ext_is(path, "pdf") || (n >= 5 && !memcmp(buf, "%PDF-", 5))) && (pv_pdf(pv, path), pv->kind == PV_TEXT || pv->kind == PV_ERROR)) {
        /* a PDF: the text of its first pages */
    } else if ((is_cert_path(path) || (n >= 11 && !memcmp(buf, "-----BEGIN ", 11))) && pv_cert(pv, path)) {
        pv->kind = PV_JSON;                                              /* a certificate, a key ...: its facts as a tree */
    } else if (n >= 64 && ((!memcmp(buf, "\x7f" "ELF", 4)) || (buf[0] == 'M' && buf[1] == 'Z')) && pv_exe(pv, path)) {
        pv->kind = PV_JSON;                                              /* an ELF or PE file: its facts as a tree */
    } else if (n >= 40 && !memcmp(buf, "bplist", 6) && pv_data(pv, path, 0)) {
        pv->kind = PV_JSON;                                              /* a binary property list: as a tree */
    } else if (ext_is(path, "torrent") && n >= 20 && buf[0] == 'd' && pv_data(pv, path, 1)) {
        pv->kind = PV_JSON;                                              /* a torrent file: name, size, files, trackers, info hash */
    } else if (ext_is(path, "ipynb") && pv_data(pv, path, 2)) {
        /* a Jupyter notebook: the cells as a page */
    } else if ((ext_is(path, "ttf") || ext_is(path, "otf") || ext_is(path, "ttc") || ext_is(path, "woff") || ext_is(path, "woff2")) && (pv_font(pv, path), pv->kind == PV_FONT || pv->kind == PV_ERROR)) {
        /* a font: a sample in the font itself and its facts */
    } else if (n >= 8 && (!memcmp(buf, "PK\3\4", 4) || !memcmp(buf, "\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1", 8) || !memcmp(buf, "{\\rtf", 5)) && is_office_doc_path(path) &&
               (pv_document(pv, path), pv->kind == PV_MARKDOWN || pv->kind == PV_ERROR)) {
        /* a Word / OpenDocument text or a presentation: its text as a page */
    } else if (((n >= 4 && (!memcmp(buf, "PK\3\4", 4) || !memcmp(buf, "PK\5\6", 4))) || (n >= 2 && buf[0] == 0x1f && buf[1] == 0x8b) ||
                (n >= 6 && !memcmp(buf, "\xfd" "7zXZ\0", 6)) || (n >= 10 && !memcmp(buf, "BZh", 3) && buf[3] >= '1' && buf[3] <= '9' && (!memcmp(buf + 4, "\x31\x41\x59\x26\x53\x59", 6) || !memcmp(buf + 4, "\x17\x72\x45\x38\x50\x90", 6))) ||
                (n >= 4 && !memcmp(buf, "\x28\xb5\x2f\xfd", 4)) || (n >= 8 && !memcmp(buf, "!<arch>\n", 8)) || (n >= 4 && !memcmp(buf, "\xed\xab\xee\xdb", 4)) || (n >= 6 && !memcmp(buf, "7z\xbc\xaf\x27\x1c", 6)) || (n >= 8 && !memcmp(buf, "Rar!\x1a\x07", 6)) ||
                (n >= 512 && (!memcmp(buf + 257, "ustar", 5) || ext_is(path, "tar")))) &&
               (pv_archive(pv, path), pv->kind == PV_TABLE || pv->kind == PV_ERROR)) {
        /* an archive (ZIP and its relatives, TAR, gzip): the list of what is in it */
    } else if (memchr(buf, 0, (size_t)n < 4096 ? (size_t)n : 4096)) {
        pv->kind = PV_HEX;
        pv_hex(pv, buf, (size_t)n < HEX_BYTES ? (size_t)n : HEX_BYTES);
    } else if (is_markdown_path(path) && (off_t)n >= st.st_size) {         /* a Markdown file is shown as a page (the whole file, up to what the preview reads) */
        pv->kind = PV_MARKDOWN;
        pv->md = md_parse((const char *)buf, (size_t)n);
        pv->top = 0;
    } else if ((ext_is(path, "json") || ext_is(path, "geojson") || ext_is(path, "webmanifest")) && (off_t)n >= st.st_size && pv_json(pv, buf, (size_t)n, FMT_JSON)) {
        pv->kind = PV_JSON;                                              /* a tree: click a row to open or close it */
    } else if ((ext_is(path, "yaml") || ext_is(path, "yml")) && (off_t)n >= st.st_size && pv_json(pv, buf, (size_t)n, FMT_YAML)) {
        pv->kind = PV_JSON;                                              /* YAML is read into the same kind of tree */
    } else if (ext_is(path, "toml") && (off_t)n >= st.st_size && pv_json(pv, buf, (size_t)n, FMT_TOML)) {
        pv->kind = PV_JSON;                                              /* TOML too */
    } else if (is_ini_path(path) && (off_t)n >= st.st_size && pv_json(pv, buf, (size_t)n, FMT_INI)) {
        pv->kind = PV_JSON;                                              /* an INI file: its sections */
    } else if (is_xml_path(path) && (off_t)n >= st.st_size && pv_json(pv, buf, (size_t)n, FMT_XML)) {
        pv->kind = PV_JSON;                                              /* and XML */
    } else if ((ext_is(path, "csv") || ext_is(path, "tsv")) && pv_table(pv, buf, (size_t)n, ext_is(path, "tsv") ? '\t' : csv_delim(buf, (size_t)n), (off_t)n < st.st_size)) {
        pv->kind = PV_TABLE;                                             /* a table: the rows, ready to paint */
        if ((off_t)n < st.st_size)
            pv_linef(pv, &cap, "...");
    } else {
        pv->kind = PV_TEXT;
        pv_text(pv, buf, (size_t)n);
        if ((off_t)n < st.st_size)
            pv_linef(pv, &cap, "...");
        pv->lang = syn_find(path, pv->nlines > 0 ? pv->lines[0] : NULL);          /* code is shown in colours, like the editor does */
        if (pv->lang && pv->nlines > 0) {
            pv->hl_st = calloc((size_t)pv->nlines + 1, 1);
            for (int i = 0; pv->hl_st && i < pv->nlines; i++)
                pv->hl_st[i + 1] = (uint8_t)syn_line(pv->lang, pv->lines[i], strlen(pv->lines[i]), pv->hl_st[i], NULL);
        }
    }
    free(buf);
}

/* The picture scaled down to fit w x h (never up beyond 8 times), by averaging the source pixels under each target pixel. */
static void preview_scale(struct preview *pv, int w, int h, int k)
{
    free(pv->scaled);
    pv->scaled = NULL;
    pv->sw = pv->sh = 0;
    if ((pv->kind != PV_IMAGE && pv->kind != PV_VIDEO && pv->kind != PV_AUDIO && pv->kind != PV_FONT) || w < 4 || h < 4 || pv->img.w < 1 || pv->img.h < 1)
        return;
    double s = LM_MIN((double)w / pv->img.w, (double)h / pv->img.h);
    if (s > 8.0)
        s = 8.0;
    int tw = LM_MAX((int)(pv->img.w * s), 1), th = LM_MAX((int)(pv->img.h * s), 1);
    uint32_t *out = malloc((size_t)tw * (size_t)th * 4);
    if (!out)
        return;
    for (int y = 0; y < th; y++) {
        int y0 = (int)((int64_t)y * pv->img.h / th), y1 = LM_MAX((int)((int64_t)(y + 1) * pv->img.h / th), y0 + 1);
        for (int x = 0; x < tw; x++) {
            int x0 = (int)((int64_t)x * pv->img.w / tw), x1 = LM_MAX((int)((int64_t)(x + 1) * pv->img.w / tw), x0 + 1);
            uint64_t r = 0, g = 0, b = 0, cnt = 0;
            for (int yy = y0; yy < y1 && yy < pv->img.h; yy++)
                for (int xx = x0; xx < x1 && xx < pv->img.w; xx++) {
                    uint32_t c = pv->img.px[(size_t)yy * (size_t)pv->img.w + (size_t)xx];
                    r += (c >> 16) & 255;
                    g += (c >> 8) & 255;
                    b += c & 255;
                    cnt++;
                }
            out[(size_t)y * (size_t)tw + (size_t)x] = cnt ? (uint32_t)((r / cnt) << 16 | (g / cnt) << 8 | (b / cnt)) : 0;
        }
    }
    pv->scaled = out;
    pv->scale_k = k;
    pv->sw = tw;
    pv->sh = th;
}

/* ---- the window state ---------------------------------------------------------------------------------------------------- */

static void msg(struct app *a, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void msg(struct app *a, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(a->msg, sizeof(a->msg), fmt, ap);
    va_end(ap);
    a->msg_until = lm_mono_ms() + 6000;
    a->win.redraw = true;
}

static void set_title(struct app *a)
{
    if (!a->win.toplevel)
        return;
    const char *dir = cur(a)->found ? tr("/Search") : cur(a)->cwd;
    const char *base = strrchr(dir, '/') ? strrchr(dir, '/') + 1 : dir;
    char t[PATH_MAX + 32];
    struct netpath tnp;
    if (!*base && net_parse(dir, &tnp) && tnp.sftp)                     /* "sftp://nas/": the server's name */
        base = tnp.conn;
    snprintf(t, sizeof(t), "%s - %s", !strcmp(dir, NET_PREFIX) ? tr("Network") : *base ? base : "/", tr("Files"));
    WLC_SEND(a->win.c, a->win.toplevel, LM_XDG_TOPLEVEL_REQ_SET_TITLE, { .s = t });
}

static void prompt_start(struct app *a, enum prompt kind, const char *initial);
static void go_network(struct app *a);
static void search_drop(struct pane *p);
static void search_close(struct app *a, int i);
static void found_prune(struct app *a, struct pane *p);
static void pane_resort(struct pane *p);

/* ---- back and forward --------------------------------------------------------------------------------------------------- */

/* The pane shows `dir` now: what was ahead is forgotten, the oldest goes when the list is full. */
static void history_add(struct history *h, const char *dir)
{
    if (h->n && !strcmp(h->at[h->pos], dir))
        return;
    char *d = strdup(dir);
    if (!d)
        return;
    while (h->n > (h->n ? h->pos + 1 : 0))
        free(h->at[--h->n]);
    if (h->n == HIST_MAX) {
        free(h->at[0]);
        memmove(h->at, h->at + 1, (HIST_MAX - 1) * sizeof(h->at[0]));
        h->n--;
    }
    h->at[h->n] = d;
    h->pos = h->n++;
}

static void history_drop(struct history *h, int i)
{
    free(h->at[i]);
    memmove(h->at + i, h->at + i + 1, (size_t)(h->n - i - 1) * sizeof(h->at[0]));
    h->n--;
    if (h->pos > i)
        h->pos--;
}

/* Shows `dir` (an absolute, normalized path) in pane p, selecting the row called `select` when there is one, else the first entry. */
static bool go_to(struct app *a, struct pane *p, const char *dir, const char *select)
{
    char err[PATH_MAX + 80], rdir[PATH_MAX];
    g_net_need_login = false;
    bool listed = false;
    if (is_net(dir)) {                                                  /* an SSH server's home folder has its real path first */
        if (net_resolve(dir, rdir, sizeof(rdir), err, sizeof(err))) {
            dir = rdir;
            listed = list_dir(p, dir, a->show_hidden, err, sizeof(err)) == 0;
        }
    } else {
        listed = list_dir(p, dir, a->show_hidden, err, sizeof(err)) == 0;
    }
    if (!listed) {
        msg(a, "%s", err);
        if (g_net_need_login) {                                         /* the server wants a user name and a password */
            struct netpath np;
            net_parse(g_net_login_dir, &np);
            struct netconn *c = net_find_kind(np.conn, np.sftp);
            g_net_need_login = false;
            snprintf(a->net_pending, sizeof(a->net_pending), "%s", g_net_login_dir);
            a->net_pane = (int)(p - a->pane);
            prompt_start(a, P_NETUSER, c ? c->c.user : "");
        }
        return false;
    }
    snprintf(p->cwd, sizeof(p->cwd), "%s", dir);
    search_drop(p);                                                     /* (a folder is shown: what a search found is gone) */
    if (!a->hist_moving)
        history_add(&a->hist[p - a->pane], p->cwd);
    p->sel = rows(p) > (has_up(p) ? 1 : 0) ? (has_up(p) ? 1 : 0) : 0;
    p->top = 0;
    if (select)
        for (int r = 0; r < rows(p); r++)
            if (!strcmp(row_name(p, r), select)) {
                p->sel = r;
                break;
            }
    a->msg[0] = 0;
    set_title(a);
    a->pv.want[0] = 0;
    a->pv.loaded = false;
    a->win.redraw = true;
    return true;
}

/* Reads the folder again, keeping the cursor, the scroll position and the marks. */
static void reread_pane(struct app *a, struct pane *p)
{
    if (p->found) {
        found_prune(a, p);
        return;
    }
    char keep[NAME_MAX + 1];
    snprintf(keep, sizeof(keep), "%s", row_name(p, p->sel));
    int top = p->top, sel = p->sel;
    int nm = count_marked(p);
    char **marked = nm ? calloc((size_t)nm, sizeof(char *)) : NULL;
    for (int i = 0, k = 0; marked && i < p->n && k < nm; i++)
        if (p->e[i].marked)
            marked[k++] = strdup(p->e[i].name);
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", p->cwd);
    bool ok = go_to(a, p, dir, keep);
    if (ok) {
        p->top = top;
        if (strcmp(row_name(p, p->sel), keep) != 0)                     /* the file is gone: stay near where it was */
            p->sel = LM_CLAMP(sel, 0, LM_MAX(rows(p) - 1, 0));
        for (int k = 0; marked && k < nm; k++)
            for (int i = 0; i < p->n; i++)
                if (marked[k] && !strcmp(p->e[i].name, marked[k]))
                    p->e[i].marked = true;
    } else if (!go_to(a, p, "/", NULL)) {
        /* nothing to show */
    }
    for (int k = 0; marked && k < nm; k++)
        free(marked[k]);
    free(marked);
}

static void sort_by(struct app *a, struct pane *p, int key);

static void reread(struct app *a)
{
    reread_pane(a, cur(a));
    if (a->dual)
        reread_pane(a, other(a));
}

static void go_up(struct app *a)
{
    struct pane *p = cur(a);
    if (p->found) {
        search_close(a, a->act);
        return;
    }
    if (!has_up(p))
        return;
    char parent[PATH_MAX];
    join_path(p->cwd, "..", parent, sizeof(parent));
    const char *base = strrchr(p->cwd, '/');
    char from[NAME_MAX + 1];
    snprintf(from, sizeof(from), "%s", base ? base + 1 : "");
    go_to(a, p, parent, from);
}

/* The name in `from` to put the cursor on when the pane goes to `to`, a folder above it ("" = none). */
static void child_towards(const char *to, const char *from, char *out, size_t n)
{
    out[0] = 0;
    size_t l = strlen(to);
    while (l && to[l - 1] == '/')
        l--;
    if (strncmp(from, to, l) || from[l] != '/')
        return;
    const char *c = from + l;
    while (*c == '/')
        c++;
    snprintf(out, n, "%.*s", (int)strcspn(c, "/"), c);
}

/* Back (-1) or Forward (+1) in the active pane. A folder that cannot be shown any more leaves the list. */
static void history_go(struct app *a, int delta)
{
    struct pane *p = cur(a);
    struct history *h = &a->hist[a->act];
    if (p->found && delta < 0) {                                        /* back from a search: to where it began */
        search_close(a, a->act);
        return;
    }
    int t = h->pos + delta;
    if (t < 0 || t >= h->n) {
        msg(a, delta < 0 ? tr("Nothing to go back to") : tr("Nothing to go forward to"));
        return;
    }
    char dir[PATH_MAX], from[NAME_MAX + 1];
    snprintf(dir, sizeof(dir), "%s", h->at[t]);
    child_towards(dir, p->cwd, from, sizeof(from));
    a->hist_moving = true;
    bool ok = go_to(a, p, dir, from[0] ? from : NULL);
    a->hist_moving = false;
    if (ok)
        h->pos = t;
    else if (a->prompt == P_NONE)
        history_drop(h, t);
    a->win.redraw = true;
}

/* ---- searching ------------------------------------------------------------------------------------------------------------ */

static void tabs_sync(struct app *a);
static void select_row(struct app *a, int row);

static void search_drop(struct pane *p)
{
    if (!p->found)
        return;
    fsearch_stop(p->found->run);
    free(p->found);
    p->found = NULL;
}

/* Starts (again) what the line over pane p asks for; the list fills as things are found. */
static void search_run(struct app *a, struct pane *p)
{
    struct found *f = p->found;
    fsearch_stop(f->run);
    f->run = NULL;
    f->due = 0;
    memset(&f->st, 0, sizeof(f->st));
    entries_free(p);
    p->sel = p->top = 0;
    const char *home = getenv("HOME");
    if (f->home && home && *home)
        normalize(home, p->cwd, sizeof(p->cwd));
    else
        snprintf(p->cwd, sizeof(p->cwd), "%s", f->origin);
    if (f->query[0] && !(f->run = fsearch_start(p->cwd, f->query, f->contents, a->show_hidden)))
        msg(a, tr("The search cannot be started"));
    set_title(a);
    a->pv.want[0] = 0;
    a->pv.loaded = false;
    a->win.redraw = true;
}

/* Ctrl+F: a search line over the active pane, or the keyboard back to it. */
static void search_open(struct app *a)
{
    if (!a->dual)
        return;
    struct pane *p = cur(a);
    if (is_net(p->cwd)) {
        msg(a, tr("Searching works on folders of this computer"));
        return;
    }
    if (!p->found) {
        struct found *f = calloc(1, sizeof(*f));
        if (!f)
            return;
        snprintf(f->origin, sizeof(f->origin), "%s", p->cwd);
        snprintf(f->origin_sel, sizeof(f->origin_sel), "%s", row_name(p, p->sel));
        entries_free(p);
        p->sel = p->top = 0;
        p->sb_drag = false;
        p->found = f;
        set_title(a);
    } else {
        wltext_select_all(p->found->query);
    }
    a->find_focus = true;
    a->term_focus = false;
    a->msg[0] = 0;
    a->pv.want[0] = 0;
    a->pv.loaded = false;
    tabs_sync(a);
    a->win.redraw = true;
}

/* Pane i goes back to the folder its search was started in. */
static void search_close(struct app *a, int i)
{
    struct pane *p = &a->pane[i];
    if (!p->found)
        return;
    char back[PATH_MAX], sel[NAME_MAX + 1];
    snprintf(back, sizeof(back), "%s", p->found->origin);
    snprintf(sel, sizeof(sel), "%s", p->found->origin_sel);
    a->find_focus = false;
    if (!go_to(a, p, back, sel))
        go_to(a, p, "/", NULL);
    tabs_sync(a);
    if (i == a->act)
        select_row(a, p->sel);
}

/* The folder a hit lies in, with the cursor on it. */
static void search_show(struct app *a)
{
    struct pane *p = cur(a);
    const struct entry *e = row_entry(p, p->sel);
    if (!p->found || !e)
        return;
    char dir[PATH_MAX], name[NAME_MAX + 1];
    join_path(p->cwd, e->name, dir, sizeof(dir));
    char *slash = strrchr(dir, '/');
    if (!slash)
        return;
    snprintf(name, sizeof(name), "%s", slash + 1);
    slash[slash == dir] = 0;
    a->find_focus = false;
    if (go_to(a, p, dir, name)) {
        tabs_sync(a);
        select_row(a, p->sel);
    }
}

/* What the walk of pane p has found since the last look; true when the picture changes. */
static bool search_take(struct pane *p)
{
    struct found *f = p->found;
    if (!f->run)
        return false;
    struct fsearch_hit h[128];
    char keep[PATH_MAX] = "";
    int got = 0, k, was = p->sel;
    for (int turn = 0; turn < 8 && (k = fsearch_take(f->run, h, 128)) > 0; turn++) {
        if (!got && (p->sel || p->top))                                 /* the user has moved: the cursor stays on its file */
            snprintf(keep, sizeof(keep), "%s", row_name(p, p->sel));
        for (int i = 0; i < k; i++) {
            if (add_entry(p, h[i].name, h[i].dir, h[i].broken, h[i].exec, h[i].size, h[i].mtime)) {
                p->e[p->n - 1].hidden = base_of(h[i].name)[0] == '.';
                p->e[p->n - 1].note = h[i].note;
                h[i].note = NULL;
            }
            free(h[i].name);
            free(h[i].note);
        }
        got += k;
    }
    if (got) {
        pane_sort(p);
        for (int r = 0; keep[0] && r < rows(p); r++)
            if (!strcmp(row_name(p, r), keep)) {
                p->sel = r;
                p->top = LM_MAX(p->top + r - was, 0);
                break;
            }
    }
    fsearch_stats(f->run, &f->st);
    bool over = fsearch_done(f->run);
    if (over) {
        fsearch_stop(f->run);
        f->run = NULL;
    }
    if (got || over || lm_mono_ms() - f->painted > 300) {
        f->painted = lm_mono_ms();
        return true;
    }
    return false;
}

/* Once a turn of the loop. */
static void search_tick(struct app *a)
{
    for (int i = 0; i < 2; i++) {
        struct pane *p = &a->pane[i];
        if (!p->found)
            continue;
        if (p->found->due && lm_mono_ms() >= p->found->due)
            search_run(a, p);
        if (search_take(p))
            a->win.redraw = true;
    }
}

static bool entry_moved(const struct pane *p, const struct entry *e, struct stat *st, bool *broken)
{
    char path[PATH_MAX];
    join_path(p->cwd, e->name, path, sizeof(path));
    struct stat ls;
    if (lstat(path, &ls) < 0)
        return true;
    *broken = false;
    if (stat(path, st) < 0) {
        *st = ls;
        *broken = true;
    }
    return false;
}

/* Instead of reading a folder again: the hits that are gone leave the list, the others show what they are now. */
static void found_prune(struct app *a, struct pane *p)
{
    char keep[PATH_MAX];
    snprintf(keep, sizeof(keep), "%s", row_name(p, p->sel));
    int n = 0;
    for (int i = 0; i < p->n; i++) {
        struct entry e = p->e[i];
        struct stat st;
        bool broken;
        if (entry_moved(p, &e, &st, &broken)) {
            free(e.name);
            free(e.note);
            continue;
        }
        e.broken = broken;
        e.dir = !broken && S_ISDIR(st.st_mode);
        e.size = st.st_size;
        e.mtime = st.st_mtime;
        p->e[n++] = e;
    }
    p->n = n;
    p->sel = LM_CLAMP(p->sel, 0, LM_MAX(rows(p) - 1, 0));
    for (int r = 0; r < rows(p); r++)
        if (!strcmp(row_name(p, r), keep)) {
            p->sel = r;
            break;
        }
    a->pv.want[0] = 0;
    a->pv.loaded = false;
    a->win.redraw = true;
}

static bool found_unchanged(const struct pane *p)
{
    for (int i = 0; i < p->n; i++) {
        struct stat st;
        bool broken;
        if (entry_moved(p, &p->e[i], &st, &broken) || broken != p->e[i].broken || st.st_size != p->e[i].size || st.st_mtime != p->e[i].mtime)
            return false;
    }
    return true;
}

static bool find_keys(const struct app *a)
{
    return a->find_focus && a->pane[a->act].found && a->prompt == P_NONE && !a->help;
}

/* A key while the field of a search has the keyboard; false: it is one of the program's. */
static bool find_key(struct app *a, uint32_t ks)
{
    struct found *f = cur(a)->found;
    uint32_t mods = a->win.mods;
    if (mods & (LM_MOD_ALT | LM_MOD_SUPER))
        return false;
    bool ctrl = mods & LM_MOD_CTRL;
    if (ks == LM_KS_Escape) {
        search_close(a, a->act);
        return true;
    }
    bool away = ks == LM_KS_Return || ks == LM_KS_KP_Enter || ks == LM_KS_Tab || ks == LM_KS_Up || ks == LM_KS_Down || ks == LM_KS_Page_Up || ks == LM_KS_Page_Down;
    if (away) {
        if (ctrl)
            return false;
        if (f->due)                                                     /* (not waiting any longer) */
            search_run(a, cur(a));
        a->find_focus = false;                                          /* the keyboard to the list */
        return true;
    }
    if (ks >= LM_KS_F1 && ks <= LM_KS_F1 + 11)
        return false;
    char txt[8];
    if (ctrl && lm_keysym_to_utf8(ks, txt) == 1 && !strchr("acvxACVX", txt[0]))
        return false;
    char was[sizeof(f->query)];
    snprintf(was, sizeof(was), "%s", f->query);
    wltext_edit(&a->clip, f->query, sizeof(f->query), ks, mods);
    if (strcmp(was, f->query))
        f->due = lm_mono_ms() + FIND_WAIT;
    return true;
}

static void global_event(struct wlwin *w, uint32_t name, const char *iface, uint32_t ver)
{
    struct app *a = w->data;
    wlclip_global(&a->clip, w, name, iface, ver);
}

/* Where a started program runs: the folder of the pane, or the home folder when that is a network place. */
static const char *workdir(const struct app *a);
static bool pane_is_preview(const struct app *a, int i);
static bool two_columns(const struct app *a);
static void pane_rect(const struct app *a, int i, int *x, int *w);

/* ---- tabs ----------------------------------------------------------------------------------------------------------------- */

static int tab_count(const struct app *a, int i)
{
    return LM_MAX(a->tabs[i].n, 1);
}

/* The folder of tab k of pane i. */
static const char *tab_dir(const struct app *a, int i, int k)
{
    return pane_dir(k == a->tabs[i].cur ? &a->pane[i] : &a->tabs[i].saved[k]);
}

/* A fresh tab (at the end) showing `dir`; nothing is read until it is shown. -1 = no room. */
static int tab_add(struct app *a, int i, const char *dir)
{
    struct tabset *t = &a->tabs[i];
    t->n = tab_count(a, i);
    if (t->n >= TAB_MAX) {
        msg(a, tr("A pane holds %d tabs"), TAB_MAX);
        return -1;
    }
    int k = t->n++;
    struct pane *p = &t->saved[k];
    memset(p, 0, sizeof(*p));
    memset(&t->hist[k], 0, sizeof(t->hist[k]));
    p->sort = a->pane[i].sort;
    p->sort_desc = a->pane[i].sort_desc;
    p->view = a->pane[i].view;
    p->last_click_row = -1;
    snprintf(p->cwd, sizeof(p->cwd), "%s", dir);
    tabs_sync(a);
    a->win.redraw = true;
    return k;
}

/* Pane i shows its tab k; the folder is read again (nothing watched it while it was away). */
static void tab_switch(struct app *a, int i, int k)
{
    struct tabset *t = &a->tabs[i];
    if (k < 0 || k >= tab_count(a, i) || k == t->cur)
        return;
    t->saved[t->cur] = a->pane[i];
    t->hist[t->cur] = a->hist[i];
    a->pane[i] = t->saved[k];
    a->hist[i] = t->hist[k];
    memset(&t->saved[k], 0, sizeof(t->saved[k]));
    memset(&t->hist[k], 0, sizeof(t->hist[k]));
    t->cur = k;
    struct pane *p = &a->pane[i];
    p->sb_drag = false;
    tabs_sync(a);
    if (!is_net(p->cwd) || !p->n)
        reread_pane(a, p);
    set_title(a);
    a->pv.want[0] = 0;
    a->pv.loaded = false;
    a->win.redraw = true;
}

/* Takes tab k (not the one that shows) out of the row; what it held is the caller's. */
static void tab_unlink(struct app *a, int i, int k)
{
    struct tabset *t = &a->tabs[i];
    int n = tab_count(a, i);
    memmove(&t->saved[k], &t->saved[k + 1], (size_t)(n - k - 1) * sizeof(t->saved[0]));
    memmove(&t->hist[k], &t->hist[k + 1], (size_t)(n - k - 1) * sizeof(t->hist[0]));
    memset(&t->saved[n - 1], 0, sizeof(t->saved[0]));
    memset(&t->hist[n - 1], 0, sizeof(t->hist[0]));
    t->n = n - 1;
    if (t->cur > k)
        t->cur--;
    tabs_sync(a);
    a->win.redraw = true;
}

static void tab_close(struct app *a, int i, int k)
{
    struct tabset *t = &a->tabs[i];
    if (tab_count(a, i) < 2) {
        msg(a, tr("This pane has one tab only"));
        return;
    }
    if (k == t->cur)
        tab_switch(a, i, k + 1 < t->n ? k + 1 : k - 1);
    entries_free(&t->saved[k]);
    free(t->saved[k].e);
    search_drop(&t->saved[k]);
    for (int h = 0; h < t->hist[k].n; h++)
        free(t->hist[k].at[h]);
    tab_unlink(a, i, k);
}

/* The tab at `from` goes to place `to`; the others close up. */
static void tab_move(struct app *a, int i, int from, int to)
{
    struct tabset *t = &a->tabs[i];
    int n = tab_count(a, i);
    if (from == to || from < 0 || to < 0 || from >= n || to >= n)
        return;
    struct pane p = t->saved[from];
    struct history h = t->hist[from];
    int step = to > from ? 1 : -1;
    for (int k = from; k != to; k += step) {
        t->saved[k] = t->saved[k + step];
        t->hist[k] = t->hist[k + step];
    }
    t->saved[to] = p;
    t->hist[to] = h;
    if (t->cur == from)
        t->cur = to;
    else if (from < t->cur && t->cur <= to)
        t->cur--;
    else if (to <= t->cur && t->cur < from)
        t->cur++;
    a->win.redraw = true;
}

/* A tab dragged onto the other pane moves there and shows. */
static void tab_to_other(struct app *a, int i, int k)
{
    int o = 1 - i;
    struct tabset *t = &a->tabs[i], *u = &a->tabs[o];
    if (tab_count(a, i) < 2)
        return;
    if (tab_count(a, o) >= TAB_MAX) {
        msg(a, tr("A pane holds %d tabs"), TAB_MAX);
        return;
    }
    if (k == t->cur)
        tab_switch(a, i, k + 1 < t->n ? k + 1 : k - 1);
    u->n = tab_count(a, o);
    int to = u->n++;
    u->saved[to] = t->saved[k];
    u->hist[to] = t->hist[k];
    tab_unlink(a, i, k);
    a->act = o;
    tab_switch(a, o, to);
}

/* A tab pulled out of the bar: a window of its own. */
static void tab_detach(struct app *a, int i, int k)
{
    if (tab_count(a, i) < 2)
        return;
    char dir[PATH_MAX], err[PATH_MAX + 80];
    snprintf(dir, sizeof(dir), "%s", tab_dir(a, i, k));
    if (!launch("mellagui-files", dir, workdir(a), err, sizeof(err))) {
        msg(a, "%s", err);
        return;
    }
    tab_close(a, i, k);
}

/* A new tab of the active pane with the same folder, shown at once. */
static void tab_new_here(struct app *a)
{
    if (!a->dual)
        return;
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", pane_dir(cur(a)));
    int k = tab_add(a, a->act, dir);
    if (k >= 0)
        tab_switch(a, a->act, k);
}

/* `dir` in a new tab of the active pane, behind the one that shows. */
static void tab_behind(struct app *a, const char *dir)
{
    char copy[PATH_MAX];
    snprintf(copy, sizeof(copy), "%s", dir);
    if (a->dual && tab_add(a, a->act, copy) >= 0)
        msg(a, tr("In a new tab: %s"), copy);
}

static void tab_step(struct app *a, int delta)
{
    int n = tab_count(a, a->act);
    if (n > 1)
        tab_switch(a, a->act, (a->tabs[a->act].cur + delta + n) % n);
}

static const char *workdir(const struct app *a)
{
    const char *c = a->pane[a->act].cwd;
    if (!is_net(c))
        return c;
    const char *h = getenv("HOME");
    return h && *h ? h : "/";
}

/* A video or a sound file of a network place plays straight from the server (netstream.h); false = it is to be fetched like other files. */
static bool open_streamed(struct app *a, const char *path, long long size, char *why, size_t whysz)
{
    why[0] = 0;
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    if (!(net_video(name, size) || ffaudio_name_is_audio(name)) || !ffpipe_ffmpeg_path())
        return false;
    struct netpath np;
    if (!net_parse(path, &np))
        return false;
    const struct smb_conn *c = net_conn(&np, why, whysz);
    if (!c)
        return false;
    char url[1200], err[PATH_MAX + 80];
    if (!netstream_start(c, np.sftp ? "" : np.share, np.dir, url, sizeof(url), why, whysz))
        return false;
    if (!launch("mellagui-view", url, workdir(a), err, sizeof(err)))
        msg(a, "%s", err);
    else
        msg(a, tr("Playing %s from the server"), name);
    return true;
}

static void open_path(struct app *a, const char *path)
{
    struct stat st;
    if (is_net(path)) {
        bool isdir;
        long long size;
        char err[300], local[PATH_MAX], why[SMB_ERR];
        if (stat_any(path, &isdir, &size, err, sizeof(err)) < 0) {
            msg(a, "%s", err);
        } else if (isdir) {
            go_to(a, cur(a), path, NULL);
        } else if (open_streamed(a, path, size, why, sizeof(why))) {
            return;
        } else if (net_fetch(path, local, sizeof(local), err, sizeof(err))) {
            open_path(a, local);
            if (a->msg[0] == 0)
                msg(a, tr("Opened a copy of %s (changes are not sent back)"), strrchr(path, '/') + 1);
        } else {
            msg(a, "%s", why[0] ? why : err);                        /* (why it could not be played says more than why it was not copied) */
        }
        return;
    }
    if (stat(path, &st) < 0) {
        msg(a, "%s: %s", path, strerror(errno));
        return;
    }
    if (S_ISDIR(st.st_mode)) {
        go_to(a, cur(a), path, NULL);
        return;
    }
    char err[PATH_MAX + 80];
    if (ext_is(path, "svgz") && S_ISREG(st.st_mode)) {                  /* (the viewer cannot read a compressed one) */
        if (!launch("mellagui-draw", path, workdir(a), err, sizeof(err)))
            msg(a, "%s", err);
        return;
    }
    if ((ext_is(path, "pdf") || ext_is(path, "ai")) && S_ISREG(st.st_mode)) {
        if (!launch("mellagui-pdf", path, workdir(a), err, sizeof(err)))
            msg(a, "%s", err);
        return;
    }
    switch (classify(path)) {
    case K_IMAGE:
    case K_VIDEO:
    case K_AUDIO:
        if (!launch("mellagui-view", path, workdir(a), err, sizeof(err)))
            msg(a, "%s", err);
        break;
    case K_ARCHIVE:
        if (!launch("mellagui-archive", path, workdir(a), err, sizeof(err)))
            msg(a, "%s", err);
        break;
    case K_PROGRAM: {
        char full[PATH_MAX];
        join_path(cur(a)->cwd, path, full, sizeof(full));
        if (!launch(full, NULL, workdir(a), err, sizeof(err)))
            msg(a, "%s", err);
        break;
    }
    case K_TEXT:
        if (!launch("mellagui-edit", path, workdir(a), err, sizeof(err)))
            msg(a, "%s", err);
        break;
    case K_BINARY: msg(a, tr("%s looks like a binary file: not opened (F3 shows it)"), strrchr(path, '/') + 1); break;
    case K_UNREADABLE: msg(a, tr("cannot read %s: %s"), path, strerror(errno)); break;
    }
}

static void open_selected(struct app *a)
{
    struct pane *p = cur(a);
    if (p->sel == 0 && has_up(p)) {
        go_up(a);
        return;
    }
    const struct entry *e = row_entry(p, p->sel);
    if (!e)
        return;
    if (!strcmp(p->cwd, NET_PREFIX) && !strcmp(e->name, NET_ASK)) {
        prompt_start(a, P_CONNECT, "");
        return;
    }
    char path[PATH_MAX];
    join_path(p->cwd, e->name, path, sizeof(path));
    if (e->broken) {
        msg(a, tr("%s is a link to nothing"), e->name);
        return;
    }
    open_path(a, path);
}

/* How a pane lays its rows out: the list is one column of lines ROW_H high, the icon view `cols` cells side by side. */
struct grid {
    int cols, lines;                    /* cells in a line, whole lines that show */
    int cw, ch;                         /* a cell */
    int x, w;                           /* the cells' left edge and the room for them (the scroll bar not counted) */
    bool bar;                           /* there is more than shows: a scroll bar */
};

static struct grid grid_of(const struct app *a, int idx);

/* The lines the whole listing takes, and the last line that can be at the top. */
static int grid_total(const struct pane *p, const struct grid *g)
{
    return (rows(p) + g->cols - 1) / g->cols;
}

static int grid_max_line(const struct pane *p, const struct grid *g)
{
    return LM_MAX(grid_total(p, g) - g->lines, 0);
}

/* Puts line `line` at the top (as far as there is that much). */
static void grid_scroll_to(struct pane *p, const struct grid *g, int line)
{
    p->top = LM_CLAMP(line, 0, grid_max_line(p, g)) * g->cols;
}

static void select_row(struct app *a, int row)
{
    struct pane *p = cur(a);
    p->sel = LM_CLAMP(row, 0, LM_MAX(rows(p) - 1, 0));
    struct grid g = grid_of(a, a->act);
    int line = p->sel / g.cols, top = p->top / g.cols;
    if (line < top)
        top = line;
    if (line >= top + g.lines)
        top = line - g.lines + 1;
    p->top = LM_MAX(top, 0) * g.cols;
    a->win.redraw = true;
}

/* The arrow keys of the icon view: a line up or down (nothing happens beyond the first or the last line). */
static void select_line(struct app *a, int lines)
{
    struct pane *p = cur(a);
    struct grid g = grid_of(a, a->act);
    int to = p->sel + lines * g.cols, n = rows(p);
    if (to < 0)
        to = p->sel % g.cols;
    if (to >= n)
        to = p->sel / g.cols < (n - 1) / g.cols ? n - 1 : p->sel;
    select_row(a, to);
}

static void toggle_view(struct app *a)
{
    if (!a->dual)
        return;
    struct pane *p = cur(a);
    p->view = p->view == VIEW_ICONS ? VIEW_LIST : VIEW_ICONS;
    p->top = 0;
    p->sb_drag = false;
    select_row(a, p->sel);
    msg(a, p->view == VIEW_ICONS ? tr("Icons: Ctrl+plus / minus or Ctrl+wheel change their size") : tr("List"));
}

/* The icons' size (both panes), in steps of 8. */
static void set_isize(struct app *a, int v)
{
    v = LM_CLAMP((v + 4) / 8 * 8, ISIZE_MIN, ISIZE_MAX);
    if (v == a->isize)
        return;
    a->isize = v;
    if (cur(a)->view == VIEW_ICONS)
        select_row(a, cur(a)->sel);                                     /* (the cursor stays in sight) */
    a->win.redraw = true;
}

static void start_terminal(struct app *a)
{
    char err[PATH_MAX + 80];
    if (is_net(cur(a)->cwd)) {
        msg(a, tr("There is no terminal on a network drive"));
        return;
    }
    if (!launch("mellagui-term", NULL, cur(a)->cwd, err, sizeof(err)))
        msg(a, "%s", err);
}

static void toggle_hidden(struct app *a)
{
    a->show_hidden = !a->show_hidden;
    reread(a);
    for (int i = 0; i < 2; i++)
        if (a->pane[i].found)
            search_run(a, &a->pane[i]);
    msg(a, a->show_hidden ? tr("Hidden files shown") : tr("Hidden files hidden"));
}

static void go_home(struct app *a)
{
    const char *home = getenv("HOME");
    char dir[PATH_MAX];
    normalize(home && *home ? home : "/", dir, sizeof(dir));
    go_to(a, cur(a), dir, NULL);
}

static void switch_pane(struct app *a)
{
    if (!a->dual)
        return;
    if (a->one) {
        msg(a, tr("There is one pane: Ctrl+S or Split shows two"));
        return;
    }
    a->act = 1 - a->act;
    set_title(a);
    a->win.redraw = true;
}

static void toggle_preview(struct app *a)
{
    if (!a->dual) {
        msg(a, tr("No preview here"));
        return;
    }
    a->preview = !a->preview;
    a->pv.want[0] = 0;
    a->pv.loaded = false;
    if (!a->preview)
        preview_clear(&a->pv);
    a->win.redraw = true;
}

/* Split: one pane (the active one stays) or two. */
static void toggle_split(struct app *a)
{
    if (!a->dual)
        return;
    a->one = !a->one;
    a->pane[0].sb_drag = a->pane[1].sb_drag = false;
    a->win.redraw = true;
}

static void toggle_places(struct app *a)
{
    if (!g_nav) {
        msg(a, tr("The Places sidebar comes with the rail layout"));
        return;
    }
    a->no_places = !a->no_places;
    if (!a->no_places && a->win.bw < PLACES_MIN_WIN)
        msg(a, tr("The window is too narrow for the Places sidebar"));
    a->win.redraw = true;
}

/* Insert / Space: mark or unmark the file under the cursor and move down. */
static void marks_clear(struct pane *p)
{
    for (int i = 0; i < p->n; i++)
        p->e[i].marked = false;
}

/* The rows from the range's start to `to` are the marked ones (`keep`: added to those marked already); the cursor goes to `to`. */
static void mark_range(struct app *a, int to, bool keep)
{
    struct pane *p = cur(a);
    to = LM_CLAMP(to, 0, LM_MAX(rows(p) - 1, 0));
    if (p->sel != p->range_end || p->range_from >= rows(p))              /* (the cursor was moved since: a new range starts at it) */
        p->range_from = p->sel;
    if (!keep)
        marks_clear(p);
    for (int r = LM_MIN(p->range_from, to); r <= LM_MAX(p->range_from, to); r++) {
        struct entry *e = row_entry_rw(p, r);
        if (e)
            e->marked = true;
    }
    select_row(a, to);
    p->range_end = p->sel;
}

/* Ctrl+click: the file is marked or unmarked; the one the cursor was on comes along with the first. */
static void mark_click(struct app *a, int row)
{
    struct pane *p = cur(a);
    struct entry *e = row_entry_rw(p, row), *was = row_entry_rw(p, p->sel);
    if (!count_marked(p) && was && row != p->sel)
        was->marked = true;
    if (e)
        e->marked = !e->marked;
    select_row(a, row);
    p->range_from = p->range_end = p->sel;
}

static void mark_all(struct app *a)
{
    struct pane *p = cur(a);
    for (int r = 0; r < rows(p); r++) {
        struct entry *e = row_entry_rw(p, r);
        if (e)
            e->marked = true;
    }
    a->win.redraw = true;
}

static void toggle_mark(struct app *a)
{
    struct pane *p = cur(a);
    struct entry *e = row_entry_rw(p, p->sel);
    if (e)
        e->marked = !e->marked;
    select_row(a, p->sel + 1);
}

/* ---- file operations --------------------------------------------------------------------------------------------------- */

/* The names an operation works on: the marked entries, else the one under the cursor ("..", which is no file, never). Free with
 * free_names. Returns the count. */
static int op_targets(struct app *a, char ***out)
{
    struct pane *p = cur(a);
    int nm = count_marked(p), n = 0;
    char **names = calloc((size_t)LM_MAX(nm, 1), sizeof(char *));
    if (!names) {
        *out = NULL;
        return 0;
    }
    if (nm) {
        for (int i = 0; i < p->n; i++)
            if (p->e[i].marked)
                names[n++] = strdup(p->e[i].name);
    } else {
        const struct entry *e = row_entry(p, p->sel);
        if (e)
            names[n++] = strdup(e->name);
    }
    if (p->found && nm > 1) {                                           /* what lies inside a marked folder goes with it */
        int k = 0;
        for (int i = 0; i < n; i++) {
            bool under = false;
            for (int j = 0; !under && names[i] && j < p->n; j++)
                if (p->e[j].marked && p->e[j].dir) {
                    size_t l = strlen(p->e[j].name);
                    under = !strncmp(names[i], p->e[j].name, l) && names[i][l] == '/';
                }
            if (under)
                free(names[i]);
            else
                names[k++] = names[i];
        }
        n = k;
    }
    *out = names;
    return n;
}

static void free_names(char **names, int n)
{
    for (int i = 0; i < n; i++)
        free(names[i]);
    free(names);
}

static void expand_home(const char *in, char *out, size_t n)
{
    const char *home = getenv("HOME");
    if (in[0] == '~' && (in[1] == '/' || !in[1]) && home && *home)
        snprintf(out, n, "%.*s%s", (int)(n / 2), home, in + 1);
    else
        snprintf(out, n, "%s", in);
}

static void job_finish(struct app *a);
static void hist_finish(struct app *a, struct job *j, bool cancelled);
static void hist_from_job(struct app *a, const struct job *j);

/* Starts the job: in a thread (the window stays alive and shows the progress), or at once in the caller with `sync_jobs`. */
static void job_start(struct app *a, struct job *j)
{
    a->job = j;
    a->msg[0] = 0;                                                      /* the progress line takes the place of the last message */
    if (!a->sync_jobs && pthread_create(&j->thread, NULL, job_thread, j) == 0) {
        j->threaded = true;
        a->win.redraw = true;
        return;
    }
    job_execute(j);
    atomic_store(&j->finished, true);
    job_finish(a);
}

/* The job is over (called from the main loop once `finished` is set): take the thread back, show the result. */
static void job_finish(struct app *a)
{
    struct job *j = a->job;
    if (!j)
        return;
    if (j->threaded)
        pthread_join(j->thread, NULL);
    a->job = NULL;
    struct pane *p = &a->pane[j->pane];
    for (int i = 0; !j->hist && i < p->n; i++)                         /* (an undo leaves the marks alone) */
        p->e[i].marked = false;
    reread(a);
    bool cancelled = atomic_load(&j->cancel);
    if (j->hist) {
        hist_finish(a, j, cancelled);
        job_free(j);
        return;
    }
    hist_from_job(a, j);
    int n = j->requested, bad = n - j->ok;
    const char *first = j->first_skip[0] ? j->first_skip : j->first_err;
    const char *verb = j->kind == J_COPY ? tr("Copied") : j->kind == J_MOVE ? tr("Moved") : j->kind == J_TRASH ? tr("Trashed") : j->kind == J_RESTORE ? tr("Restored") : tr("Deleted");
    if (j->emptying && !cancelled && bad <= 0)
        msg(a, trn("Emptied the trash (%d item)", "Emptied the trash (%d items)", j->nfiles), j->nfiles);
    else if (cancelled)
        msg(a, tr("Cancelled: %s %d of %d"), verb, j->ok, n);
    else if (bad > 0)
        msg(a, "%s %d of %d: %s", verb, j->ok, n, first);
    else if (j->kind == J_TRASH)
        msg(a, trn("Moved %d item to the trash", "Moved %d items to the trash", j->ok), j->ok);
    else if (j->kind == J_RESTORE)
        msg(a, trn("Put back %d item where it came from", "Put back %d items where they came from", j->ok), j->ok);
    else if (j->kind == J_DELETE)
        msg(a, trn("Deleted %d item", "Deleted %d items", j->ok), j->ok);
    else
        msg(a, trn("%s: %d item to %s", "%s: %d items to %s", j->ok), verb, j->ok, j->target);
    job_free(j);
}

static bool job_busy(struct app *a)
{
    if (!a->job)
        return false;
    msg(a, tr("Busy: Esc cancels the running operation first"));
    return true;
}

/* Copy or move to `where` (a folder, or a new name when only one thing is moved or copied). A file that exists there is replaced only when the user
 * said so: the first pass (rep_mode REP_ASK) finds them and asks (P_REPLACE); the answer runs this again with REP_REPLACE or REP_SKIP.
 * Folders are never replaced or merged. */
static void rep_drop_free(struct app *a);
static void do_copy_move(struct app *a, const char *where, bool move)
{
    char **names;
    int n = op_targets(a, &names);
    if (n == 0) {
        msg(a, "%s", move ? tr("Nothing to move") : tr("Nothing to copy"));
        free_names(names, n);
        return;
    }
    struct pane *p = cur(a);
    char t0[PATH_MAX], target[PATH_MAX];
    expand_home(where, t0, sizeof(t0));
    join_path(p->cwd, t0, target, sizeof(target));
    bool into = false;
    {
        bool isdir;
        long long sz;
        char e[200];
        into = stat_any(target, &isdir, &sz, e, sizeof(e)) == 0 && isdir;
    }
    if (!into && n > 1) {
        msg(a, tr("%s is not a folder: several files can only go into a folder"), target);
        free_names(names, n);
        return;
    }
    struct job *j = job_new(move ? J_MOVE : J_COPY, n);
    if (!j) {
        free_names(names, n);
        return;
    }
    j->pane = a->act;
    j->requested = n;
    snprintf(j->target, sizeof(j->target), "%s", target);
    int nrepl = 0;
    char first_repl[NAME_MAX + 1] = "";
    for (int i = 0; i < n; i++) {
        struct job_item *it = &j->items[j->n];
        char err[PATH_MAX + 120] = "";
        join_path(p->cwd, names[i], it->src, sizeof(it->src));
        if (into)
            join_path(target, base_of(names[i]), it->dst, sizeof(it->dst));       /* (a search hit is a path: its last part arrives) */
        else
            snprintf(it->dst, sizeof(it->dst), "%s", target);
        bool twice = false;
        for (int k = 0; p->found && k < j->n; k++)
            twice = twice || !strcmp(j->items[k].dst, it->dst);
        if (twice)
            snprintf(err, sizeof(err), tr("%s: another one of this name goes there"), names[i]);
        else if (!strcmp(it->src, it->dst))
            snprintf(err, sizeof(err), tr("%s is already there"), names[i]);
        else if (path_inside(it->dst, it->src))
            snprintf(err, sizeof(err), tr("cannot put %s into itself"), names[i]);
        else if (exists_net_or_local(it->dst)) {
            if (replaceable(it->src, it->dst)) {
                if (a->rep_mode == REP_REPLACE) {
                    it->replace = true;
                    j->n++;
                    continue;
                }
                if (a->rep_mode == REP_ASK) {
                    nrepl++;
                    if (!first_repl[0])
                        snprintf(first_repl, sizeof(first_repl), "%s", names[i]);
                }
            }
            snprintf(err, sizeof(err), tr("%s already exists: not replaced"), it->dst);
        } else {
            j->n++;
            continue;
        }
        j->planned_skips++;
        if (!j->first_skip[0])
            snprintf(j->first_skip, sizeof(j->first_skip), "%s", err);
    }
    free_names(names, n);
    if (nrepl > 0) {                                                    /* some files are there already: ask before anything is done */
        job_free(j);
        rep_drop_free(a);                                               /* (a drop that was cancelled with the card's button must not answer for this one) */
        a->rep_move = move;
        a->rep_count = nrepl;
        snprintf(a->rep_where, sizeof(a->rep_where), "%s", where);
        snprintf(a->rep_first, sizeof(a->rep_first), "%s", first_repl);
        prompt_start(a, P_REPLACE, "");
        return;
    }
    if (j->n == 0) {                                                    /* nothing left to do: say why */
        char why[sizeof(j->first_skip)];
        snprintf(why, sizeof(why), "%s", j->first_skip);
        for (int i = 0; i < p->n; i++)
            p->e[i].marked = false;
        job_free(j);
        msg(a, "%s 0 of %d: %s", move ? tr("Moved") : tr("Copied"), n, why);
        return;
    }
    job_start(a, j);
}

static void rep_drop_free(struct app *a)
{
    for (int i = 0; i < a->rep_npaths; i++)
        free(a->rep_paths[i]);
    free(a->rep_paths);
    a->rep_paths = NULL;
    a->rep_npaths = 0;
    a->rep_drop = false;
}

/* Files from another program (the desktop, a browser) are MOVED (or copied: `move` false, Ctrl held or a source that allows nothing else) into the folder `target` of pane `pane` as a job. Like do_copy_move it asks first when
 * files exist there (rep_mode REP_ASK -> P_REPLACE with rep_drop set; Enter / S run this again with REP_REPLACE / REP_SKIP). Files already in that folder
 * are left out, folders are never replaced. */
static void do_drop(struct app *a, char **paths, int n, int pane, const char *target, bool move)
{
    struct job *j = job_new(move ? J_MOVE : J_COPY, n);
    if (!j)
        return;
    j->pane = pane;
    j->requested = n;
    snprintf(j->target, sizeof(j->target), "%s", target);
    int nrepl = 0;
    char first_repl[NAME_MAX + 1] = "";
    for (int i = 0; i < n; i++) {
        struct job_item *it = &j->items[j->n];
        const char *base = strrchr(paths[i], '/');
        base = base ? base + 1 : paths[i];
        char err[PATH_MAX + 120] = "";
        if (!*base || paths[i][0] != '/')
            snprintf(err, sizeof(err), tr("%s: not a file name"), paths[i]);
        else {
            snprintf(it->src, sizeof(it->src), "%s", paths[i]);
            join_path(target, base, it->dst, sizeof(it->dst));
            if (!strcmp(it->src, it->dst))
                snprintf(err, sizeof(err), tr("%s is there already"), base);
            else if (path_inside(it->dst, it->src))
                snprintf(err, sizeof(err), tr("cannot put %s into itself"), base);
            else if (access(it->src, R_OK) != 0)
                snprintf(err, sizeof(err), tr("%s cannot be read"), base);
            else if (exists_net_or_local(it->dst)) {
                if (replaceable(it->src, it->dst)) {
                    if (a->rep_mode == REP_REPLACE) {
                        it->replace = true;
                        j->n++;
                        continue;
                    }
                    if (a->rep_mode == REP_ASK) {
                        nrepl++;
                        if (!first_repl[0])
                            snprintf(first_repl, sizeof(first_repl), "%s", base);
                    }
                }
                snprintf(err, sizeof(err), tr("%s already exists: not replaced"), it->dst);
            }
        }
        if (!err[0]) {
            j->n++;
            continue;
        }
        j->planned_skips++;
        if (!j->first_skip[0])
            snprintf(j->first_skip, sizeof(j->first_skip), "%s", err);
    }
    if (nrepl > 0) {                                                    /* some files are there already: ask before anything is done */
        job_free(j);
        rep_drop_free(a);
        a->rep_paths = calloc((size_t)n, sizeof(*a->rep_paths));
        if (!a->rep_paths)
            return;
        for (int i = 0; i < n; i++)
            if ((a->rep_paths[a->rep_npaths] = strdup(paths[i])))
                a->rep_npaths++;
        a->rep_drop = true;
        a->rep_move = move;
        a->rep_pane = pane;
        snprintf(a->rep_target, sizeof(a->rep_target), "%s", target);
        a->rep_count = nrepl;
        snprintf(a->rep_first, sizeof(a->rep_first), "%s", first_repl);
        prompt_start(a, P_REPLACE, "");
        wlwin_raise(&a->win);                                           /* (the files came from another window: the question needs the keyboard) */
        return;
    }
    if (j->n == 0) {
        char why[sizeof(j->first_skip)];
        snprintf(why, sizeof(why), "%s", j->first_skip);
        job_free(j);
        msg(a, "%s 0 of %d: %s", move ? tr("Moved") : tr("Copied"), n, why);
        return;
    }
    job_start(a, j);
}

/* The answer of P_REPLACE: Enter (mode REP_REPLACE) or S (REP_SKIP) for the copy / move or the drop that was waiting. */
static void replace_answer(struct app *a, int mode)
{
    a->rep_mode = mode;
    if (a->rep_drop) {
        char **paths = a->rep_paths;                                    /* (do_drop may ask again and make a new list: this one is ours now) */
        int n = a->rep_npaths;
        a->rep_paths = NULL;
        a->rep_npaths = 0;
        a->rep_drop = false;
        do_drop(a, paths, n, a->rep_pane, a->rep_target, a->rep_move);
        for (int i = 0; i < n; i++)
            free(paths[i]);
        free(paths);
    } else {
        do_copy_move(a, a->rep_where, a->rep_move);
    }
    a->rep_mode = REP_ASK;
}

/* Delete: into the trash, or for good when `hard` (or when the folder is the trash itself). */
static void do_delete(struct app *a, bool hard)
{
    char **names;
    int n = op_targets(a, &names);
    struct pane *p = cur(a);
    hard = hard || in_trash(p->cwd) || is_net(p->cwd);
    struct job *j = job_new(hard ? J_DELETE : J_TRASH, n);
    if (!j) {
        free_names(names, n);
        return;
    }
    if (!hard && !trash_dir(j->trash, sizeof(j->trash))) {
        msg(a, tr("There is no place for a trash folder (HOME is not set): use Shift+F8 to delete for good"));
        free_names(names, n);
        job_free(j);
        return;
    }
    j->pane = a->act;
    j->requested = n;
    for (int i = 0; i < n; i++)
        join_path(p->cwd, names[i], j->items[j->n++].src, sizeof(j->items[0].src));
    free_names(names, n);
    if (j->n == 0) {
        job_free(j);
        return;
    }
    job_start(a, j);
}

/* Puts the marked (or the one under the cursor) trashed files back where they were deleted from. */
static void do_restore(struct app *a)
{
    struct pane *p = cur(a);
    if (job_busy(a))
        return;
    if (!in_trash_files(p->cwd) || p->found) {
        msg(a, tr("Open the trash first (the Trash button or Ctrl+B), then pick what to put back"));
        return;
    }
    char **names;
    int n = op_targets(a, &names);
    struct job *j = job_new(J_RESTORE, n);
    if (!j) {
        free_names(names, n);
        return;
    }
    j->pane = a->act;
    j->requested = n;
    for (int i = 0; i < n; i++) {
        struct job_item *it = &j->items[j->n];
        char date[40], err[PATH_MAX + 160] = "";
        join_path(p->cwd, names[i], it->src, sizeof(it->src));
        if (!trash_origin(names[i], it->dst, sizeof(it->dst), date, sizeof(date)))
            snprintf(err, sizeof(err), tr("%s: no record of where it came from (use F6 to move it)"), names[i]);
        else if (exists_any(it->dst))
            snprintf(err, sizeof(err), tr("%s already exists: not replaced"), it->dst);
        else {
            j->n++;
            continue;
        }
        j->planned_skips++;
        if (!j->first_skip[0])
            snprintf(j->first_skip, sizeof(j->first_skip), "%s", err);
    }
    free_names(names, n);
    if (j->n == 0) {
        char why[sizeof(j->first_skip)];
        snprintf(why, sizeof(why), "%s", j->first_skip);
        job_free(j);
        msg(a, tr("Restored 0 of %d: %s"), n, why);
        return;
    }
    job_start(a, j);
}

/* The top-level entries of a folder (not . and ..). */
static int count_dir(const char *path)
{
    DIR *d = opendir(path);
    int n = 0;
    struct dirent *de;
    while (d && (de = readdir(d)))
        n += strcmp(de->d_name, ".") && strcmp(de->d_name, "..");
    if (d)
        closedir(d);
    return n;
}

static void cmd_empty_trash(struct app *a)
{
    if (job_busy(a))
        return;
    char t[PATH_MAX];
    if (!trash_files_dir(t, sizeof(t))) {
        msg(a, tr("There is no trash folder (HOME is not set)"));
        return;
    }
    if (count_dir(t) == 0) {
        msg(a, tr("The trash is already empty"));
        return;
    }
    prompt_start(a, P_EMPTY, "");
}

/* Deletes everything that is in the trash for good: the trashed files and their info files. The folders themselves stay. */
static void do_empty_trash(struct app *a)
{
    char files[PATH_MAX], info[PATH_MAX + 16];
    if (!trash_files_dir(files, sizeof(files)))
        return;
    snprintf(info, sizeof(info), "%.*s", PATH_MAX - 1, files);
    char *slash = strrchr(info, '/');
    if (slash)
        snprintf(slash + 1, sizeof(info) - (size_t)(slash + 1 - info), "info");
    int nf = count_dir(files), ni = count_dir(info);
    struct job *j = job_new(J_DELETE, nf + ni);
    if (!j)
        return;
    j->pane = a->act;
    j->emptying = true;
    j->nfiles = nf;
    for (int pass = 0; pass < 2; pass++) {
        const char *dir = pass == 0 ? files : info;
        DIR *d = opendir(dir);
        struct dirent *de;
        while (d && (de = readdir(d)) && j->n < nf + ni) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
                continue;
            snprintf(j->items[j->n++].src, sizeof(j->items[0].src), "%.*s/%.*s", PATH_MAX / 2, dir, NAME_MAX, de->d_name);
        }
        if (d)
            closedir(d);
    }
    j->requested = j->n;
    if (j->n == 0) {
        job_free(j);
        msg(a, tr("The trash is already empty"));
        return;
    }
    job_start(a, j);
}

static void go_trash(struct app *a)
{
    char t[PATH_MAX];
    if (!trash_files_dir(t, sizeof(t))) {
        msg(a, tr("There is no trash folder (HOME is not set)"));
        return;
    }
    mkdir_p(t, 0700);
    char info[PATH_MAX + 8];
    snprintf(info, sizeof(info), "%.*s/../info", PATH_MAX - 8, t);
    char norm[PATH_MAX];
    normalize(info, norm, sizeof(norm));
    mkdir_p(norm, 0700);
    go_to(a, cur(a), t, NULL);
}

/* ---- undo and redo (Ctrl+Z, Ctrl+Shift+Z / Ctrl+Y) -------------------------------------------------------------------------------- */

static void uact_free(struct uact *u)
{
    if (!u)
        return;
    for (int i = 0; i < u->n; i++) {
        free(u->it[i].from);
        free(u->it[i].to);
    }
    free(u->it);
    free(u);
}

static struct uact *uact_new(enum ukind kind)
{
    struct uact *u = calloc(1, sizeof(*u));
    if (u)
        u->kind = kind;
    return u;
}

/* Adds a pair (copies of the names; `from` may be NULL). false when there is no memory. */
static bool uact_add(struct uact *u, const char *from, const char *to)
{
    if (!u)
        return false;
    if (u->n == u->cap) {
        int cap = u->cap ? u->cap * 2 : 8;
        struct upair *it = realloc(u->it, (size_t)cap * sizeof(*it));
        if (!it)
            return false;
        u->it = it;
        u->cap = cap;
    }
    char *f = from ? strdup(from) : NULL, *t = strdup(to);
    if ((from && !f) || !t) {
        free(f);
        free(t);
        return false;
    }
    u->it[u->n++] = (struct upair){ f, t };
    return true;
}

/* Puts `u` at the end of list `side` (0 undo, 1 redo); a full list forgets its oldest. An empty action is only freed. */
static void hist_push(struct app *a, int side, struct uact *u)
{
    if (!u || u->n == 0) {
        uact_free(u);
        return;
    }
    if (a->nundo[side] == UNDO_MAX) {
        uact_free(a->undo[side][0]);
        memmove(&a->undo[side][0], &a->undo[side][1], (UNDO_MAX - 1) * sizeof(a->undo[side][0]));
        a->nundo[side]--;
    }
    a->undo[side][a->nundo[side]++] = u;
}

static void hist_clear(struct app *a, int side)
{
    while (a->nundo[side] > 0)
        uact_free(a->undo[side][--a->nundo[side]]);
}

/* A new operation of the user: it can be undone, and what was undone before cannot be redone any more. */
static void hist_record(struct app *a, struct uact *u)
{
    if (!u || u->n == 0) {
        uact_free(u);
        return;
    }
    hist_clear(a, 1);
    hist_push(a, 0, u);
}

/* "move of a.txt", "copy of 3 items", "new folder x" ... (for the messages, the menu and the buttons' names). */
static void uact_label(const struct uact *u, char *out, size_t n)
{
    static const char *const what[] = { N_("copy"), N_("move"), N_("rename"), N_("new folder"), N_("delete"), N_("put back") };
    if (!u || u->n == 0) {
        snprintf(out, n, "%s", tr("nothing"));
        return;
    }
    const char *name = u->kind == U_MKDIR ? u->it[u->n - 1].to : u->kind == U_RESTORE ? u->it[0].to : u->it[0].from;
    const char *b = strrchr(name, '/');
    b = b && b[1] ? b + 1 : name;
    if (u->kind == U_MKDIR)
        snprintf(out, n, tr("new folder %.*s"), NAME_MAX, b);
    else if (u->n == 1)
        snprintf(out, n, tr("%s of %.*s"), tr(what[u->kind]), NAME_MAX, b);
    else
        snprintf(out, n, tr("%s of %d items"), tr(what[u->kind]), u->n);
}

/* The parent folder of `path` is the active pane's: put the cursor on it there. */
static void hist_select(struct app *a, const char *path)
{
    struct pane *p = cur(a);
    const char *slash = strrchr(path, '/');
    if (!slash || p->found || is_net(p->cwd))
        return;
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%.*s", slash == path ? 1 : (int)(slash - path), path);
    if (strcmp(dir, p->cwd) != 0)
        return;
    for (int r = 0; r < rows(p); r++)
        if (!strcmp(row_name(p, r), slash + 1)) {
            select_row(a, r);
            return;
        }
}

/* A copy / move / trash / put back of the user is over: what was done goes on the undo list. A replaced file and the network are left out
 * (what was replaced cannot be brought back), and so is everything a delete for good did. */
static void hist_from_job(struct app *a, const struct job *j)
{
    enum ukind k;
    switch (j->kind) {
    case J_COPY: k = U_COPY; break;
    case J_MOVE: k = U_MOVE; break;
    case J_TRASH: k = U_TRASH; break;
    case J_RESTORE: k = U_RESTORE; break;
    default: return;
    }
    struct uact *u = uact_new(k);
    for (int i = 0; u && i < j->n; i++) {
        const struct job_item *it = &j->items[i];
        if (it->ok && !it->replace && it->dst[0] && !is_net(it->src) && !is_net(it->dst))
            uact_add(u, it->src, it->dst);
    }
    hist_record(a, u);
}

/* Undo (or redo) of a new folder: the folders that were made are removed while they are empty, the deepest first (redo: made again). */
static void hist_mkdir(struct app *a, struct uact *u, bool redo)
{
    struct uact *done = uact_new(U_MKDIR);
    char err[PATH_MAX + 120] = "", lab[NAME_MAX + 40];
    uact_label(u, lab, sizeof(lab));
    if (!redo) {
        int k = u->n - 1;
        for (; k >= 0; k--)
            if (rmdir(u->it[k].to) < 0) {
                if (errno == ENOTEMPTY || errno == EEXIST)
                    snprintf(err, sizeof(err), tr("%s is not empty: left as it is"), u->it[k].to);
                else
                    snprintf(err, sizeof(err), tr("cannot remove %s: %s"), u->it[k].to, strerror(errno));
                break;
            }
        for (int i = k + 1; i < u->n; i++)                            /* (the ones that went, from the top down, as redo makes them) */
            uact_add(done, NULL, u->it[i].to);
    } else {
        for (int i = 0; i < u->n; i++) {
            if (mkdir(u->it[i].to, 0755) == 0) {
                uact_add(done, NULL, u->it[i].to);
                continue;
            }
            if (errno == EEXIST && i < u->n - 1)                       /* a folder on the way is there again: not ours to remove later */
                continue;
            if (errno == EEXIST)
                snprintf(err, sizeof(err), tr("%s already exists"), u->it[i].to);
            else
                snprintf(err, sizeof(err), tr("cannot create %s: %s"), u->it[i].to, strerror(errno));
            break;
        }
    }
    int got = done ? done->n : 0;
    hist_push(a, redo ? 0 : 1, done);
    reread(a);
    if (redo && got && !err[0])
        hist_select(a, u->it[u->n - 1].to);
    if (!err[0])
        msg(a, "%s %s", redo ? tr("Redone:") : tr("Undone:"), lab);
    else if (got == 0)
        msg(a, redo ? tr("Cannot redo the %s: %s") : tr("Cannot undo the %s: %s"), lab, err);
    else
        msg(a, redo ? tr("Redid a part of the %s: %s") : tr("Undid a part of the %s: %s"), lab, err);
    uact_free(u);
}

/* Ctrl+Z (redo false) takes back the newest action of the undo list, Ctrl+Shift+Z / Ctrl+Y does again what was taken back. Files are moved by
 * a job like any copy or move (Esc cancels); nothing that exists is ever replaced. What cannot be done is said and forgotten. */
static void do_undo(struct app *a, bool redo)
{
    int side = redo ? 1 : 0;
    if (job_busy(a))
        return;
    if (a->nundo[side] == 0) {
        msg(a, redo ? tr("Nothing to redo") : tr("Nothing to undo"));
        return;
    }
    struct uact *u = a->undo[side][--a->nundo[side]];
    if (u->kind == U_MKDIR) {
        hist_mkdir(a, u, redo);
        return;
    }
    enum job_kind k;
    switch (u->kind) {
    case U_COPY: k = redo ? J_COPY : J_TRASH; break;                   /* (an undone copy goes to the trash: it may have been changed since) */
    case U_TRASH: k = redo ? J_TRASH : J_RESTORE; break;
    case U_RESTORE: k = redo ? J_RESTORE : J_TRASH; break;
    default: k = J_MOVE; break;
    }
    char lab[NAME_MAX + 40];
    uact_label(u, lab, sizeof(lab));
    struct job *j = job_new(k, u->n);
    if (!j) {
        a->nundo[side]++;
        return;
    }
    j->hist = redo ? 2 : 1;
    j->hact = u;
    j->pane = a->act;
    j->requested = u->n;
    if (k == J_TRASH && !trash_dir(j->trash, sizeof(j->trash))) {
        j->hact = NULL;
        a->nundo[side]++;
        job_free(j);
        msg(a, redo ? tr("There is no trash folder (HOME is not set): cannot redo the %s") : tr("There is no trash folder (HOME is not set): cannot undo the %s"), lab);
        return;
    }
    for (int i = 0; i < u->n; i++) {
        const char *src = redo ? u->it[i].from : u->it[i].to;           /* what is there now ... */
        const char *dst = redo ? u->it[i].to : u->it[i].from;           /* ... and where it goes (not for the trash, which names it itself) */
        char err[PATH_MAX + 120] = "";
        if (!exists_any(src))
            snprintf(err, sizeof(err), tr("%s is not there any more"), src);
        else if (k != J_TRASH && exists_any(dst))
            snprintf(err, sizeof(err), tr("%s already exists: not replaced"), dst);
        else if (k != J_TRASH && path_inside(dst, src))
            snprintf(err, sizeof(err), tr("cannot put %s into itself"), src);
        else {
            struct job_item *it = &j->items[j->n++];
            snprintf(it->src, sizeof(it->src), "%s", src);
            if (k != J_TRASH)
                snprintf(it->dst, sizeof(it->dst), "%s", dst);
            it->ref = i;
            continue;
        }
        j->planned_skips++;
        if (!j->first_skip[0])
            snprintf(j->first_skip, sizeof(j->first_skip), "%s", err);
    }
    if (j->n == 0) {                                                    /* nothing can be done: say why and forget it */
        msg(a, redo ? tr("Cannot redo the %s: %s") : tr("Cannot undo the %s: %s"), lab, j->first_skip);
        job_free(j);
        return;
    }
    job_start(a, j);
}

/* An undo / redo job is over: what was done goes to the other list (with the new names in the trash); what could not be done is forgotten,
 * what a cancel left undone stays where it was. */
static void hist_finish(struct app *a, struct job *j, bool cancelled)
{
    struct uact *u = j->hact;
    j->hact = NULL;
    if (!u)
        return;
    bool redo = j->hist == 2;
    char lab[NAME_MAX + 40];
    uact_label(u, lab, sizeof(lab));
    struct uact *done = uact_new(u->kind), *rest = cancelled ? uact_new(u->kind) : NULL;
    bool *used = calloc((size_t)LM_MAX(u->n, 1), sizeof(bool));
    const char *show = NULL;                                            /* (one thing came back where the cursor can go to it) */
    for (int i = 0; used && i < j->n; i++) {
        const struct job_item *it = &j->items[i];
        if (!it->ok || it->ref < 0 || it->ref >= u->n)
            continue;
        const struct upair *pr = &u->it[it->ref];
        used[it->ref] = true;
        if (u->kind == U_TRASH && redo)                                 /* into the trash again: under the name it got there now */
            uact_add(done, pr->from, it->dst);
        else if (u->kind == U_RESTORE && !redo)
            uact_add(done, it->dst, pr->to);
        else
            uact_add(done, pr->from, pr->to);
        show = j->kind == J_TRASH ? NULL : redo ? pr->to : pr->from;
    }
    for (int i = 0; rest && used && i < u->n; i++)
        if (!used[i])
            uact_add(rest, u->it[i].from, u->it[i].to);
    free(used);
    hist_push(a, redo ? 0 : 1, done);
    hist_push(a, redo ? 1 : 0, rest);                                    /* (a cancel: the rest can still be undone) */
    if (show && j->ok == 1 && j->requested == 1)
        hist_select(a, show);
    const char *first = j->first_skip[0] ? j->first_skip : j->first_err;
    if (cancelled)
        msg(a, tr("Cancelled: %s %d of %d (%s)"), redo ? tr("Redid") : tr("Undid"), j->ok, j->requested, lab);
    else if (j->ok < j->requested)
        msg(a, tr("%s %d of %d (%s): %s"), redo ? tr("Redid") : tr("Undid"), j->ok, j->requested, lab, first);
    else
        msg(a, "%s %s%s", redo ? tr("Redone:") : tr("Undone:"), lab, u->kind == U_COPY && !redo ? (j->ok == 1 ? tr(" (the copy is in the trash)") : tr(" (the copies are in the trash)")) : "");
    uact_free(u);
}

/* The server and share of the pane's network place for an operation in it (NULL with a message when it cannot be one). */
static const struct smb_conn *net_pane_conn(struct app *a, struct netpath *np)
{
    char err[200];
    if (!net_parse(cur(a)->cwd, np) || np->level < 2) {
        msg(a, tr("This works inside a share, not in the list of servers or shares"));
        return NULL;
    }
    const struct smb_conn *c = net_conn(np, err, sizeof(err));
    if (!c)
        msg(a, "%s", err);
    return c;
}

static void net_join_dir(const struct netpath *np, const char *name, char *out, size_t n)
{
    int w = snprintf(out, n, "%.2000s%s%.1000s", np->dir, np->dir[0] ? "/" : "", name);
    (void)w;
}

static void do_net_mkdir(struct app *a, const char *name)
{
    struct netpath np;
    const struct smb_conn *c = net_pane_conn(a, &np);
    char rp[PATH_MAX], why[SMB_ERR];
    if (!c)
        return;
    if (strchr(name, '/')) {
        msg(a, tr("A name has no slash here"));
        return;
    }
    net_join_dir(&np, name, rp, sizeof(rp));
    if (rf_mkdir(c, &np, rp, why, sizeof(why), NULL) < 0) {
        msg(a, tr("cannot create %s: %s"), name, why);
        return;
    }
    reread(a);
    for (int r = 0; r < rows(cur(a)); r++)
        if (!strcmp(row_name(cur(a), r), name))
            select_row(a, r);
    msg(a, tr("Created %s"), name);
}

static void do_net_rename(struct app *a, const char *old, const char *new_name)
{
    struct netpath np;
    const struct smb_conn *c = net_pane_conn(a, &np);
    char from[PATH_MAX], to[PATH_MAX], why[SMB_ERR];
    if (!c)
        return;
    net_join_dir(&np, old, from, sizeof(from));
    net_join_dir(&np, new_name, to, sizeof(to));
    if (rf_rename(c, &np, from, to, why, sizeof(why), NULL) < 0) {
        msg(a, tr("cannot rename %s: %s"), old, why);
        return;
    }
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", cur(a)->cwd);
    reread_pane(a, other(a));
    go_to(a, cur(a), dir, new_name);
    msg(a, tr("Renamed to %s"), new_name);
}

static void do_mkdir(struct app *a, const char *name)
{
    struct pane *p = cur(a);
    char full[PATH_MAX], t0[PATH_MAX];
    if (p->found)
        return;
    if (is_net(p->cwd)) {
        do_net_mkdir(a, name);
        return;
    }
    expand_home(name, t0, sizeof(t0));
    join_path(p->cwd, t0, full, sizeof(full));
    if (exists_any(full)) {
        msg(a, tr("%s already exists"), full);
        return;
    }
    struct uact *u = uact_new(U_MKDIR);                                 /* (what was made, from the top down: Ctrl+Z removes it again) */
    for (char *s = full + 1; *s; s++) {                                 /* "a/b/c" makes the folders in between, too */
        if (*s != '/')
            continue;
        *s = 0;
        if (mkdir(full, 0755) == 0)
            uact_add(u, NULL, full);
        else if (errno != EEXIST) {
            msg(a, tr("cannot create %s: %s"), full, strerror(errno));
            hist_record(a, u);                                          /* (the ones on the way that were made) */
            return;
        }
        *s = '/';
    }
    if (mkdir(full, 0755) < 0) {
        msg(a, tr("cannot create %s: %s"), full, strerror(errno));
        hist_record(a, u);
        return;
    }
    uact_add(u, NULL, full);
    hist_record(a, u);
    char dir[PATH_MAX];
    join_path(full, "..", dir, sizeof(dir));
    if (!strcmp(dir, p->cwd)) {
        reread(a);
        for (int r = 0; r < rows(p); r++)
            if (!strcmp(row_name(p, r), strrchr(full, '/') + 1))
                select_row(a, r);
    } else {
        reread(a);
    }
    msg(a, tr("Created %s"), full);
}

static void do_rename(struct app *a, const char *new_name)
{
    struct pane *p = cur(a);
    const struct entry *e = row_entry(p, p->sel);
    if (!e || !new_name[0])
        return;
    if (strchr(new_name, '/')) {
        msg(a, tr("A name has no slash: use F6 to move a file somewhere else"));
        return;
    }
    if (is_net(p->cwd)) {
        if (strcmp(e->name, new_name) != 0)
            do_net_rename(a, e->name, new_name);
        return;
    }
    char src[PATH_MAX], dst[PATH_MAX], rel[PATH_MAX], nrel[PATH_MAX];
    snprintf(rel, sizeof(rel), "%s", e->name);
    if (snprintf(nrel, sizeof(nrel), "%.*s%s", p->found ? (int)(base_of(rel) - rel) : 0, rel, new_name) >= (int)sizeof(nrel)) {
        msg(a, tr("The name is too long"));
        return;
    }
    join_path(p->cwd, rel, src, sizeof(src));
    join_path(p->cwd, nrel, dst, sizeof(dst));
    if (!strcmp(src, dst))
        return;
    if (exists_any(dst)) {
        msg(a, tr("%s already exists: not replaced"), new_name);
        return;
    }
    if (rename(src, dst) < 0) {
        msg(a, tr("cannot rename %s: %s"), e->name, strerror(errno));
        return;
    }
    struct uact *u = uact_new(U_RENAME);                                /* Ctrl+Z gives the old name back */
    uact_add(u, src, dst);
    hist_record(a, u);
    if (p->found) {                                                     /* the hit, and what was found inside it, get the new path */
        size_t l = strlen(rel);
        for (int i = 0; i < p->n; i++) {
            const char *n = p->e[i].name;
            if (strncmp(n, rel, l) || (n[l] && n[l] != '/'))
                continue;
            char moved[PATH_MAX];
            snprintf(moved, sizeof(moved), "%s%s", nrel, n + l);
            char *d = strdup(moved);
            if (d) {
                free(p->e[i].name);
                p->e[i].name = d;
            }
        }
        reread_pane(a, other(a));
        pane_resort(p);
        for (int r = 0; r < rows(p); r++)
            if (!strcmp(row_name(p, r), nrel))
                select_row(a, r);
    } else {
        char keep[NAME_MAX + 1];
        snprintf(keep, sizeof(keep), "%s", new_name);
        char dir[PATH_MAX];
        snprintf(dir, sizeof(dir), "%s", p->cwd);
        reread_pane(a, other(a));
        go_to(a, p, dir, keep);
    }
    msg(a, tr("Renamed to %s"), new_name);
}

static void prompt_start(struct app *a, enum prompt kind, const char *initial)
{
    a->prompt = kind;
    snprintf(a->pbuf, sizeof(a->pbuf), "%.*s", (int)sizeof(a->pbuf) - 1, initial);
    wltext_end(a->pbuf);                                                /* the caret at the end of what is suggested */
    if (g_card)
        a->msg[0] = 0;                                                  /* (the card shows only what is said while it is open) */
    a->win.redraw = true;
}

static void cmd_copy_move(struct app *a, bool move)
{
    if (job_busy(a))
        return;
    char **names;
    int n = op_targets(a, &names);
    free_names(names, n);
    if (!a->dual || n == 0) {
        msg(a, "%s", move ? tr("Nothing to move") : tr("Nothing to copy"));
        return;
    }
    char init[PATH_MAX + 2];
    const char *to = a->one ? cur(a)->cwd : other(a)->cwd;               /* (one pane: there is no other folder to be seen) */
    snprintf(init, sizeof(init), "%s%s", to, to[strlen(to) - 1] != '/' ? "/" : "");
    prompt_start(a, move ? P_MOVE : P_COPY, init);
}

static void cmd_delete(struct app *a, bool hard)
{
    if (job_busy(a))
        return;
    if (!strcmp(cur(a)->cwd, NET_PREFIX)) {                             /* in the list of servers a delete forgets one */
        const struct entry *e = row_entry(cur(a), cur(a)->sel);
        if (!e || !strcmp(e->name, NET_ASK)) {
            msg(a, tr("Select a server to remove it from the list"));
            return;
        }
        char nm[64];
        snprintf(nm, sizeof(nm), "%s", e->name);
        net_forget(nm);
        reread(a);
        msg(a, tr("%s is not in the list any more"), nm);
        return;
    }
    if (is_net(cur(a)->cwd)) {
        struct netpath np;
        if (net_parse(cur(a)->cwd, &np) && np.level < 2) {
            msg(a, tr("Shares cannot be deleted here"));
            return;
        }
    }
    char **names;
    int n = op_targets(a, &names);
    free_names(names, n);
    if (!a->dual || n == 0) {
        msg(a, tr("Nothing to delete"));
        return;
    }
    prompt_start(a, hard || in_trash(cur(a)->cwd) || is_net(cur(a)->cwd) ? P_DELETE_HARD : P_DELETE, "");
}

static void cmd_mkdir(struct app *a)
{
    if (cur(a)->found)
        msg(a, tr("These are search results: Esc goes back to the folder"));
    else if (a->dual && !job_busy(a))
        prompt_start(a, P_MKDIR, "");
}

static void cmd_rename(struct app *a)
{
    struct pane *p = cur(a);
    const struct entry *e = row_entry(p, p->sel);
    if (job_busy(a))
        return;
    if (!a->dual || !e) {
        msg(a, tr("Nothing to rename"));
        return;
    }
    prompt_start(a, P_RENAME, p->found ? base_of(e->name) : e->name);
}

static void cmd_edit(struct app *a)
{
    struct pane *p = cur(a);
    const struct entry *e = row_entry(p, p->sel);
    if (!e || e->dir) {
        msg(a, tr("Select a file to edit"));
        return;
    }
    char path[PATH_MAX], err[PATH_MAX + 80];
    join_path(p->cwd, e->name, path, sizeof(path));
    if (is_net(path)) {                                                 /* edit a copy of it */
        char local[PATH_MAX];
        if (!net_fetch(path, local, sizeof(local), err, sizeof(err))) {
            msg(a, "%s", err);
            return;
        }
        snprintf(path, sizeof(path), "%s", local);
        msg(a, tr("Editing a copy of %s: it is not sent back, copy it over with F5"), e->name);
    }
    if (ext_is(e->name, "svg") || ext_is(e->name, "svgz") || ext_is(e->name, "ai")) {   /* a vector drawing stays one: the drawing program */
        if (!launch("mellagui-draw", path, workdir(a), err, sizeof(err)))
            msg(a, "%s", err);
        return;
    }
    if (is_picture_name(e->name)) {                                     /* a picture: the picture editor (Enter still opens the viewer) */
        if (!launch("mellagui-paint", path, workdir(a), err, sizeof(err)))
            msg(a, "%s", err);
        return;
    }
    if (classify(path) != K_TEXT) {
        msg(a, tr("%s is not a text file (Enter opens pictures)"), e->name);
        return;
    }
    if (!launch("mellagui-edit", path, workdir(a), err, sizeof(err)))
        msg(a, "%s", err);
}

/* ---- round buttons ------------------------------------------------------------------------------------------------------- */

struct rbtn {
    const char *label;
    uint32_t base, hover;
    int x, w;
};

enum { B_UP, B_HOME, B_HIDDEN, B_TERM, B_PREVIEW, B_TRASH, B_RESTORE, B_EMPTY, B_NET, B_UNDO, B_REDO, N_TOOL };

/* The buttons of the two-pane manager. */
static bool tool_visible(const struct app *a, int i)
{
    if (i == B_RESTORE)                                                 /* only inside the trashed files */
        return a->dual && in_trash_files(a->pane[a->act].cwd);
    if (i == B_EMPTY)                                                   /* only while looking at the trash */
        return a->dual && in_trash(a->pane[a->act].cwd);
    if (i == B_UNDO || i == B_REDO)
        return a->dual;
    return a->dual || (i != B_PREVIEW && i != B_TRASH && i != B_NET);
}
enum { F_HELP, F_RENAME, F_VIEW, F_EDIT, F_COPY, F_MOVE, F_MKDIR, F_DELETE, F_TERM, F_QUIT, N_FKEY };
#define N_RBTN ((int)N_TOOL > (int)N_FKEY ? (int)N_TOOL : (int)N_FKEY)                    /* room for the buttons of either bar */

static void toolbar(const struct app *a, struct rbtn *b)
{
    static const char *const labels[N_TOOL] = { N_("Up"), N_("Home"), N_("Hidden"), N_("Terminal"), N_("Preview"), N_("Trash"), N_("Restore"), N_("Empty"), N_("Network"), N_("Undo"), N_("Redo") };
    const uint32_t base[N_TOOL] = { lm_theme.btn_blue, lm_theme.btn_green, lm_theme.btn_purple, lm_theme.btn_teal, lm_theme.btn_amber, lm_theme.btn_red, lm_theme.btn_olive, lm_theme.btn_maroon, lm_theme.btn_deep_teal,
                                    lm_theme.btn_slate, lm_theme.btn_slate };
    const uint32_t hover[N_TOOL] = { lm_theme.btn_blue_lit, lm_theme.btn_green_lit, lm_theme.btn_purple_lit, lm_theme.btn_teal_lit, lm_theme.btn_amber_lit, lm_theme.btn_red_lit, lm_theme.btn_olive_lit, lm_theme.btn_maroon_lit, lm_theme.btn_deep_teal_lit,
                                     lm_theme.btn_slate_lit, lm_theme.btn_slate_lit };
    int x = 8;
    for (int i = 0; i < N_TOOL; i++) {
        b[i].label = tr(labels[i]);
        b[i].base = base[i];
        b[i].hover = hover[i];
        bool on = (i == B_HIDDEN && a->show_hidden) || (i == B_PREVIEW && a->preview) ||
                  (i == B_TRASH && a->dual && in_trash(a->pane[a->act].cwd)) || (i == B_NET && is_net(a->pane[a->act].cwd));
        if (on) {                                                       /* a switch that is on is lighter */
            b[i].base = hover[i];
            b[i].hover = lm_mix_rgb(hover[i], 0xffffff, 0.25);
        }
        b[i].w = lm_font_text_width(tr(labels[i])) + 20;
        b[i].x = x;
        if (tool_visible(a, i))                                         /* hidden buttons take no room */
            x += b[i].w + 6;
    }
}

static int body_x(const struct app *a);

/* The function key bar: ten buttons side by side, over the whole width at the bottom of the window, or over the panes under their tabs. */
static void fkeybar(const struct app *a, struct rbtn *b)
{
    static const char *const labels[N_FKEY] = { N_("Help"), N_("Rename"), N_("Preview"), N_("Edit"), N_("Copy"), N_("Move"), N_("Mkdir"), N_("Delete"), N_("Term"), N_("Quit") };
    const uint32_t base[N_FKEY] = { lm_theme.btn_slate, lm_theme.btn_amber, lm_theme.btn_purple, lm_theme.btn_teal, lm_theme.btn_green, lm_theme.btn_orange, lm_theme.btn_blue, lm_theme.btn_red, lm_theme.btn_deep_teal, lm_theme.btn_grey };
    const uint32_t hover[N_FKEY] = { lm_theme.btn_slate_lit, lm_theme.btn_amber_lit, lm_theme.btn_purple_lit, lm_theme.btn_teal_lit, lm_theme.btn_green_lit, lm_theme.btn_orange_lit, lm_theme.btn_blue_lit, lm_theme.btn_red_lit, lm_theme.btn_deep_teal_lit, lm_theme.btn_grey_lit };
    int gap = 4, left = g_nav ? body_x(a) : 0, width = a->win.bw - left - 12;
    int bw = (width - gap * (N_FKEY - 1)) / N_FKEY;
    for (int i = 0; i < N_FKEY; i++) {
        b[i].label = i == F_RENAME ? trc("fkey", "Rename") : tr(labels[i]);        /* (a tenth of the width: a shorter word) */
        b[i].base = (i == F_VIEW && a->preview) ? hover[i] : base[i];
        b[i].hover = hover[i];
        b[i].x = left + 6 + i * (bw + gap);
        b[i].w = bw;
    }
}

static void draw_rbtn(struct wlwin *w, const struct rbtn *b, int y, int h, bool hot, int num)
{
    wlwin_drop(w, b->x, y, b->w, h, lm_button_radius(h / 2), hot ? b->hover : b->base);
    char t[48];
    if (num > 0)
        snprintf(t, sizeof(t), "%d%s", num, b->label);
    else
        snprintf(t, sizeof(t), "%s", b->label);
    int tw = lm_font_text_width(t);
    int tx = b->x + LM_MAX((b->w - tw) / 2, 4);
    if (num > 0) {                                                      /* the key number a little dimmer than the name */
        char ns[8];
        snprintf(ns, sizeof(ns), "%d", num);
        int nw = lm_font_text_width(ns);
        wlwin_text(w, tx, y + (h - LM_FONT_H) / 2, ns, 1, lm_mix_rgb(lm_theme.on_colour, b->base, 0.45), 0);
        wlwin_text(w, tx + nw, y + (h - LM_FONT_H) / 2, b->label, 1, lm_theme.on_colour, b->w - 8 - nw);
    } else {
        wlwin_text(w, tx, y + (h - LM_FONT_H) / 2, t, 1, lm_theme.on_colour, b->w - 8);
    }
}

static void press_tool(struct app *a, int i)
{
    switch (i) {
    case B_UP: go_up(a); break;
    case B_HOME: go_home(a); break;
    case B_HIDDEN: toggle_hidden(a); break;
    case B_TERM: start_terminal(a); break;
    case B_PREVIEW: toggle_preview(a); break;
    case B_TRASH: go_trash(a); break;
    case B_RESTORE: do_restore(a); break;
    case B_EMPTY: cmd_empty_trash(a); break;
    case B_NET: go_network(a); break;
    case B_UNDO: do_undo(a, false); break;
    case B_REDO: do_undo(a, true); break;
    }
}

static void press_fkey(struct app *a, int i)
{
    switch (i) {
    case F_HELP: a->help = true; break;
    case F_RENAME: cmd_rename(a); break;
    case F_VIEW: toggle_preview(a); break;
    case F_EDIT: cmd_edit(a); break;
    case F_COPY: cmd_copy_move(a, false); break;
    case F_MOVE: cmd_copy_move(a, true); break;
    case F_MKDIR: cmd_mkdir(a); break;
    case F_DELETE: cmd_delete(a, (a->win.mods & LM_MOD_SHIFT) != 0); break;
    case F_TERM: start_terminal(a); break;
    case F_QUIT: a->win.running = false; break;
    }
    a->win.redraw = true;
}

/* ---- keys ---------------------------------------------------------------------------------------------------------------- */

static void jump_to_letter(struct app *a, char ch)
{
    struct pane *p = cur(a);
    int n = rows(p);
    for (int k = 1; k <= n; k++) {
        int r = (p->sel + k) % n;
        const char *nm = p->found ? base_of(row_name(p, r)) : row_name(p, r);
        if (r == 0 && has_up(p))
            continue;
        if (tolower((unsigned char)nm[0]) == tolower((unsigned char)ch)) {
            select_row(a, r);
            return;
        }
    }
}

/* "host", "user@host", "host legacy": adds the server and goes in. */
static void net_connect(struct app *a, const char *text)
{
    net_load();
    char host[128] = "", user[64] = "", flag[16] = "";
    if (sscanf(text, "%127s %15s", host, flag) < 1)
        return;
    bool legacy = !strcmp(flag, "legacy");
    bool sftp = false;
    int port = 0;
    if (!strncmp(host, SFTP_PREFIX, strlen(SFTP_PREFIX)) || !strncmp(host, "ssh://", 6)) {          /* an SSH server: sftp://[user@]host[:port] */
        memmove(host, strstr(host, "://") + 3, strlen(strstr(host, "://") + 3) + 1);
        sftp = true;
    }
    char *at = strchr(host, '@');
    if (at) {
        *at = 0;
        snprintf(user, sizeof(user), "%s", host);
        memmove(host, at + 1, strlen(at + 1) + 1);
    }
    if (sftp) {
        char *colon = strrchr(host, ':');
        if (colon && colon != host && atoi(colon + 1) > 0) {
            port = atoi(colon + 1);
            *colon = 0;
        }
        if (!sftp_available()) {
            msg(a, tr("SSH servers need sftp (package openssh-client)"));
            return;
        }
    }
    if (!host[0] || strchr(host, '/') || strchr(host, '\\') || !smb_name_ok(host)) {
        msg(a, tr("That is not a server name"));
        return;
    }
    if (sftp && !sftp_target_ok(user, host)) {
        msg(a, tr("That is not a server name"));
        return;
    }
    struct netconn *c = sftp ? net_add_sftp(host, user, port) : net_add(host, user, legacy);
    if (!c) {
        msg(a, tr("Too many servers: remove one first (Delete in the list of servers)"));
        return;
    }
    c->keep = true;
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s%s", c->c.sftp ? SFTP_PREFIX : NET_PREFIX, c->c.name);
    go_to(a, cur(a), dir, NULL);
}

static void go_network(struct app *a)
{
    if (!smb_available() && !sftp_available()) {
        msg(a, tr("Network drives need smbclient (package smbclient) or sftp (package openssh-client)"));
        return;
    }
    go_to(a, cur(a), NET_PREFIX, NULL);
}

static void prompt_accept(struct app *a)
{
    enum prompt kind = a->prompt;
    char text[PATH_MAX], full[PATH_MAX];
    snprintf(text, sizeof(text), "%s", a->pbuf);
    a->prompt = P_NONE;
    a->win.redraw = true;
    switch (kind) {
    case P_DELETE: do_delete(a, false); return;
    case P_DELETE_HARD: do_delete(a, true); return;
    case P_EMPTY: do_empty_trash(a); return;
    case P_REPLACE: replace_answer(a, REP_REPLACE); return;
    case P_COPY: if (text[0]) do_copy_move(a, text, false); return;
    case P_MOVE: if (text[0]) do_copy_move(a, text, true); return;
    case P_MKDIR: if (text[0]) do_mkdir(a, text); return;
    case P_RENAME: do_rename(a, text); return;
    case P_CONNECT: if (text[0]) net_connect(a, text); return;
    case P_NETUSER:
        snprintf(a->net_user, sizeof(a->net_user), "%.63s", text);
        prompt_start(a, P_NETPASS, "");
        return;
    case P_NETPASS: {
        struct netpath np;
        struct netconn *c = net_parse(a->net_pending, &np) ? net_find_kind(np.conn, np.sftp) : NULL;
        if (c) {
            snprintf(c->c.user, sizeof(c->c.user), "%s", a->net_user);
            snprintf(c->c.pass, sizeof(c->c.pass), "%.127s", text);
            c->keep = true;
            go_to(a, &a->pane[a->net_pane], a->net_pending, NULL);
        }
        explicit_bzero(text, sizeof(text));
        explicit_bzero(a->pbuf, sizeof(a->pbuf));
        return;
    }
    default: break;
    }
    if (!text[0])
        return;
    char t2[PATH_MAX];
    expand_home(text, t2, sizeof(t2));
    struct pane *p = cur(a);
    join_path(p->cwd, t2, full, sizeof(full));
    bool isdir;
    long long fsize;
    char serr[300];
    if (stat_any(full, &isdir, &fsize, serr, sizeof(serr)) < 0) {
        msg(a, "%s: %s", full, serr);
        return;
    }
    if (isdir) {
        go_to(a, p, full, NULL);
    } else {                                                           /* a file: show its folder with it selected, and open it */
        char dir[PATH_MAX];
        join_path(full, "..", dir, sizeof(dir));
        go_to(a, p, dir, strrchr(full, '/') + 1);
        open_path(a, full);
    }
}

static const char *prompt_label(enum prompt k)
{
    switch (k) {
    case P_GOTO: return tr("Go to: ");
    case P_COPY: return tr("Copy to: ");
    case P_MOVE: return tr("Move to: ");
    case P_MKDIR: return tr("New folder: ");
    case P_RENAME: return tr("Rename to: ");
    case P_CONNECT: return tr("Server (name, user@name, sftp://user@name): ");
    case P_NETUSER: return tr("User name (empty = guest): ");
    case P_NETPASS: return tr("Password: ");
    case P_DELETE:
    case P_DELETE_HARD:
    case P_REPLACE:
    case P_EMPTY: return "";
    default: return "";
    }
}

static int list_top(void);
static int head_top(void);
static int fkeys_h(const struct app *a);
static int term_h(const struct app *a);
static int fkeys_below(const struct app *a);
static int fkeys_y(const struct app *a);
static int side_bottom(const struct app *a);
static int bottom_h(const struct app *a);
static bool md_copy_selection(struct app *a);
enum place_change { PC_ADD, PC_REMOVE, PC_RESTORE };
static void places_change(struct app *a, enum place_change what, const char *path);
static void term_toggle(struct app *a);
static bool card_on(const struct app *a);
static void files_rail(const struct app *a, struct wlrail *L);
static void snd_toggle(struct app *a);
static void snd_stop(struct app *a);
static void vp_free(struct app *a);
static void vp_restart(struct app *a, uint64_t ms);
static void vid_play(struct app *a, uint64_t ms);

/* The part of a preview that scrolls: how much there is, how much shows, where it is (lines; pixels for a Markdown page). */
static bool pv_scrolls(const struct app *a, int body_h, int *total, int *view, int *pos)
{
    const struct preview *pv = &a->pv;
    if (!pv->loaded)
        return false;
    if (pv->kind == PV_MARKDOWN && pv->md) {
        *total = md_height(pv->md);
        *view = body_h;
    } else if (pv->kind == PV_TEXT || pv->kind == PV_TABLE || pv->kind == PV_JSON || pv->kind == PV_HEX || pv->kind == PV_DIR || pv->kind == PV_ERROR || pv->kind == PV_FONT) {
        *total = pv->nlines;
        *view = LM_MAX(body_h / LM_FONT_H, 1);
    } else {
        return false;
    }
    *pos = pv->top;
    return true;
}

static int pv_max_top(const struct app *a)
{
    int total, view, pos;
    int body_h = a->win.bh - list_top() - bottom_h(a);
    return pv_scrolls(a, body_h, &total, &view, &pos) ? LM_MAX(total - view, 0) : 0;
}

static void pv_thumb(int track, int total, int view, int pos, int *ty, int *th)
{
    *th = LM_CLAMP(track * view / LM_MAX(total, 1), LM_MIN(28, track), track);
    *ty = (track - *th) * pos / LM_MAX(total - view, 1);
}

/* The thumb follows the pointer (held pv_sb_grab pixels below its top). */
static void pv_sb_drag_to(struct app *a, double py)
{
    int total, view, pos, body_h = a->win.bh - list_top() - bottom_h(a), ty, th;
    if (!pv_scrolls(a, body_h, &total, &view, &pos))
        return;
    pv_thumb(body_h, total, view, pos, &ty, &th);
    int room = LM_MAX(body_h - th, 1), maxtop = LM_MAX(total - view, 0);
    int at = LM_CLAMP((int)py - a->pv_sb_grab - list_top(), 0, room);
    a->pv.top = LM_CLAMP(at * maxtop / room, 0, maxtop);
}

static void scroll_preview(struct app *a, int lines)
{
    struct preview *pv = &a->pv;
    if (pv->kind == PV_MARKDOWN && pv->md)                                /* a page scrolls by pixels */
        pv->top = LM_CLAMP(pv->top + lines * 22, 0, pv_max_top(a));
    else
        pv->top = LM_CLAMP(pv->top + lines, 0, pv_max_top(a));
    a->win.redraw = true;
}

/* Which name of the strip of SQLite tables lies at `px` (counted from the pane's text start); -1 for none. */
static int db_tab_at(const struct preview *pv, int px, int *x0, int *w0)
{
    int x = 0;
    for (int i = 0; i < pv->ndb; i++) {
        int w = (utf8_len(pv->dbname[i]) + 2) * LM_FONT_W;
        if (px >= x && px < x + w) {
            if (x0) *x0 = x;
            if (w0) *w0 = w;
            return i;
        }
        x += w;
    }
    return -1;
}

/* Another table of the SQLite file (Ctrl+Left / Right, a click on its name): its rows are read again. */
static void db_switch_to(struct app *a, int tab)
{
    struct preview *pv = &a->pv;
    if (tab < 0 || tab >= pv->ndb || tab == pv->dbtab)
        return;
    if (pv->dbkind == 1)
        pv_xlsx(pv, pv->want, tab);
    else
        pv_sqlite(pv, pv->want, tab);
    a->win.redraw = true;
}

/* A wide table: `dx` characters sideways (never beyond its widest row). */
static void scroll_table_x(struct app *a, int dx)
{
    struct preview *pv = &a->pv;
    int widest = 0;
    for (int i = 0; i < pv->nlines; i++)
        widest = LM_MAX(widest, utf8_len(pv->lines[i]));
    pv->left = LM_CLAMP(pv->left + dx, 0, LM_MAX(widest - 8, 0));
    a->win.redraw = true;
}

static void handle_key(struct app *a, uint32_t ks)
{
    bool ctrl = (a->win.mods & LM_MOD_CTRL) != 0, alt = (a->win.mods & LM_MOD_ALT) != 0;
    bool super = (a->win.mods & LM_MOD_SUPER) != 0, shift = (a->win.mods & LM_MOD_SHIFT) != 0;
    char txt[8];
    int tl = lm_keysym_to_utf8(ks, txt);
    if (a->help) {                                                      /* any key closes the key list (but not a bare modifier) */
        if (ks < 0xffe1 || ks > 0xffee)
            a->help = false;
        a->win.redraw = true;
        return;
    }
    if (ctrl && a->preview && a->pv.kind == PV_TABLE && a->pv.ndb > 1 && (ks == LM_KS_Left || ks == LM_KS_Right)) {      /* a SQLite file: the next / the previous table */
        db_switch_to(a, a->pv.dbtab + (ks == LM_KS_Right ? 1 : -1));
        return;
    }
    if (a->prompt == P_NONE && ks == LM_KS_Escape && a->job) {          /* Esc stops a running copy / move / delete */
        atomic_store(&a->job->cancel, true);
        msg(a, tr("Cancelling..."));
        return;
    }
    if (a->prompt != P_NONE) {
        if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
            prompt_accept(a);
        } else if (ks == LM_KS_Escape) {
            if (a->prompt == P_NETPASS)
                explicit_bzero(a->pbuf, sizeof(a->pbuf));
            a->prompt = P_NONE;
            if (a->rep_drop)
                rep_drop_free(a);
        } else if (a->prompt == P_REPLACE && (ks == 's' || ks == 'S')) {          /* S: copy / move only what does not exist yet */
            a->prompt = P_NONE;
            replace_answer(a, REP_SKIP);
        } else if (prompt_is_question(a->prompt)) {
            /* a question: only Enter and Esc answer it (and S the question of existing files) */
        } else if (ks == LM_KS_Tab) {                                   /* complete a name (not for the new folder / rename fields) */
            if ((a->prompt == P_GOTO || a->prompt == P_COPY || a->prompt == P_MOVE) && !is_net(cur(a)->cwd) && !is_net(a->pbuf)) {
                char list[200];
                int cn = lm_complete_path(cur(a)->cwd, a->pbuf, sizeof(a->pbuf), true, list, sizeof(list));
                if (cn == 0)
                    msg(a, tr("Nothing here starts like that"));
                else if (cn > 1)
                    msg(a, "%d matches: %s", cn, list);
            }
        } else if (a->prompt == P_NETPASS && (((a->win.mods & LM_MOD_CTRL) && ks != 'v' && ks != 'V' && ks != 'a' && ks != 'A') ||
                                              (ks == LM_KS_Delete && (a->win.mods & LM_MOD_SHIFT)))) {
            /* a password is never copied or cut to the clipboard */
        } else {
            wltext_edit(&a->clip, a->pbuf, sizeof(a->pbuf), ks, a->win.mods);      /* a caret, a selection, the clipboard (wltext.h) */
        }
        a->win.redraw = true;
        return;
    }
    if (a->dual && ctrl && !alt && !super && tl == 1 && (txt[0] | 0x20) == 'f') {
        search_open(a);
        return;
    }
    if (find_keys(a) && find_key(a, ks)) {
        a->win.redraw = true;
        return;
    }
    if (ctrl && !alt && !super && (ks == LM_KS_Page_Up || ks == LM_KS_Page_Down || ks == LM_KS_Tab || ks == 0xfe20)) {   /* the tabs (0xfe20: Shift+Tab) */
        tab_step(a, ks == LM_KS_Page_Up || ks == 0xfe20 || (ks == LM_KS_Tab && shift) ? -1 : 1);
        return;
    }
    if (alt && !ctrl && !super && tl == 1 && txt[0] >= '1' && txt[0] <= '9') {
        tab_switch(a, a->act, txt[0] - '1');
        return;
    }
    if (alt && !ctrl && !super && tl == 1 && (txt[0] | 0x20) == 'r') {   /* Alt+R: in the trash, put the marked files back */
        if (a->dual)
            do_restore(a);
        return;
    }
    if (tl == 1 && ctrl && !alt && !super) {
        switch (txt[0] | 0x20) {
        case 'a': if (a->dual) mark_all(a); return;
        case 'h': toggle_hidden(a); return;
        case '1': sort_by(a, cur(a), SORT_NAME); return;                 /* Ctrl+1 / 2 / 3: sort the pane by name / size / date */
        case '2': sort_by(a, cur(a), SORT_SIZE); return;
        case '3': sort_by(a, cur(a), SORT_TIME); return;
        case 'r':
            if (cur(a)->found)
                search_run(a, cur(a));                                  /* search again */
            else
                reread(a);
            return;
        case 's': toggle_split(a); return;
        case 'i': toggle_view(a); return;
        case 'd': if (g_nav) places_change(a, PC_ADD, cur(a)->cwd); return;
        case '+': case '=': set_isize(a, a->isize + 8); return;
        case '-': set_isize(a, a->isize - 8); return;
        case '0': set_isize(a, ISIZE_DEF); return;
        case 'g': toggle_places(a); return;
        case 't':
            if (shift)
                tab_new_here(a);
            else
                start_terminal(a);
            return;
        case 'w': tab_close(a, a->act, a->tabs[a->act].cur); return;
        case 'q': toggle_preview(a); return;
        case 'c': md_copy_selection(a); return;                          /* the selected text of a Markdown page */
        case 'p': snd_toggle(a); return;                                 /* play / pause the sound file in the preview */
        case 'b': if (a->dual) go_trash(a); return;
        case 'z': if (a->dual) do_undo(a, shift); return;              /* Ctrl+Z undo, Ctrl+Shift+Z redo */
        case 'y': if (a->dual) do_undo(a, true); return;
        case 'e': if (a->dual) cmd_empty_trash(a); return;
        case 'n': if (a->dual) go_network(a); return;
        case 'u': {                                                     /* what eats the disk in this folder */
            if (is_net(cur(a)->cwd)) {
                msg(a, tr("Disk usage is for folders on this computer"));
                return;
            }
            char err[PATH_MAX + 80];
            if (!launch("mellagui-du", cur(a)->cwd, cur(a)->cwd, err, sizeof(err)))
                msg(a, "%s", err);
            return;
        }
        case 'k':
            if (a->dual) {
                if (smb_available() || sftp_available())
                    prompt_start(a, P_CONNECT, "");
                else
                    go_network(a);
            }
            return;
        case 'l':
            prompt_start(a, P_GOTO, "");
            snprintf(a->pbuf, sizeof(a->pbuf), "%.*s%s", (int)sizeof(a->pbuf) - 2, cur(a)->cwd, cur(a)->cwd[strlen(cur(a)->cwd) - 1] != '/' ? "/" : "");
            return;
        default: return;
        }
    }
    struct pane *p = cur(a);
    if (shift && !ctrl && !alt && !super && a->dual) {                  /* Shift+a key that moves the cursor: the files it passes are marked */
        struct grid g = grid_of(a, a->act);
        bool icons = p->view == VIEW_ICONS, up_down = !a->preview;      /* (with the preview shown Shift+Up / Down scroll it) */
        int page = LM_MAX(g.lines - 1, 1) * g.cols, to = -1;
        if (up_down && ks == LM_KS_Up)
            to = LM_MAX(p->sel - g.cols, 0);
        else if (up_down && ks == LM_KS_Down)
            to = p->sel + g.cols;
        else if (up_down && ks == LM_KS_Page_Up)
            to = LM_MAX(p->sel - page, 0);
        else if (up_down && ks == LM_KS_Page_Down)
            to = p->sel + page;
        else if (ks == LM_KS_Home)
            to = 0;
        else if (ks == LM_KS_End)
            to = rows(p) - 1;
        else if (icons && !a->preview && ks == LM_KS_Left)
            to = LM_MAX(p->sel - 1, 0);
        else if (icons && !a->preview && ks == LM_KS_Right)
            to = p->sel + 1;
        if (to >= 0) {
            mark_range(a, to, false);
            return;
        }
    }
    switch (ks) {
    case LM_KS_Up:
        if (alt)
            go_up(a);
        else if (shift && a->preview)
            scroll_preview(a, -1);
        else
            select_line(a, -1);
        return;
    case LM_KS_Down:
        if (shift && a->preview)
            scroll_preview(a, 1);
        else
            select_line(a, 1);
        return;
    case LM_KS_Page_Up:
    case LM_KS_Page_Down: {
        int dir = ks == LM_KS_Page_Up ? -1 : 1;
        struct grid g = grid_of(a, a->act);
        if (shift && a->preview)
            scroll_preview(a, dir * LM_MAX(a->rows_visible - 1, 1));
        else
            select_row(a, p->sel + dir * LM_MAX(g.lines - 1, 1) * g.cols);
        return;
    }
    case LM_KS_Home: select_row(a, 0); return;
    case LM_KS_End: select_row(a, rows(p) - 1); return;
    case LM_KS_Return:
    case LM_KS_KP_Enter:
    case LM_KS_Right:
        if (ctrl && p->found && ks != LM_KS_Right)
            search_show(a);
        else if (alt && ks == LM_KS_Right)
            history_go(a, 1);
        else if (ks == LM_KS_Right && !shift && p->view == VIEW_ICONS)      /* in the grid the arrows move; Enter opens */
            select_row(a, p->sel + 1);
        else if (shift && a->preview && a->pv.kind == PV_TABLE)                /* Shift+Left / Right: a wide table moves sideways */
            scroll_table_x(a, 4);
        else if (shift && a->preview && a->pv.kind == PV_JSON) {          /* ... a JSON tree opens / closes everything */
            json_all(&a->pv, true);
            a->win.redraw = true;
        } else
            open_selected(a);
        return;
    case LM_KS_Left:
        if (alt) {
            history_go(a, -1);
            return;
        }
        if (shift && a->preview && a->pv.kind == PV_TABLE) {
            scroll_table_x(a, -4);
            return;
        }
        if (shift && a->preview && a->pv.kind == PV_JSON) {
            json_all(&a->pv, false);
            a->pv.top = 0;
            a->win.redraw = true;
            return;
        }
        if (p->view == VIEW_ICONS)                                          /* (up is Backspace or Alt+Up there) */
            select_row(a, p->sel - 1);
        else
            go_up(a);
        return;
    case LM_KS_BackSpace: go_up(a); return;
    case LM_KS_Tab: switch_pane(a); return;
    case LM_KS_Insert: if (a->dual) toggle_mark(a); return;
    case LM_KS_Delete: cmd_delete(a, shift); return;
    case LM_KS_F1: if (a->dual) a->help = true; return;
    case LM_KS_F1 + 1: if (a->dual) cmd_rename(a); return;
    case LM_KS_F1 + 2: if (a->dual) toggle_preview(a); return;
    case LM_KS_F1 + 3: if (a->dual) cmd_edit(a); return;
    case LM_KS_F1 + 4:                                                  /* F5: copy */
        if (a->dual)
            cmd_copy_move(a, false);
        else
            reread(a);
        return;
    case LM_KS_F1 + 5: if (a->dual) cmd_copy_move(a, true); return;
    case LM_KS_F1 + 6: if (a->dual) cmd_mkdir(a); return;
    case LM_KS_F1 + 7: if (a->dual) cmd_delete(a, shift); return;
    case LM_KS_F1 + 8: if (a->dual) start_terminal(a); return;
    case LM_KS_F1 + 9: if (a->dual) a->win.running = false; return;
    case LM_KS_Escape:
        if (count_marked(p))                                            /* first the marks go, then a search */
            marks_clear(p);
        else if (p->found)
            search_close(a, a->act);
        a->msg[0] = 0;
        a->win.redraw = true;
        return;
    default: break;
    }
    if (!ctrl && !alt && !super && tl == 1 && txt[0] == ' ' && a->dual) {
        toggle_mark(a);
        return;
    }
    if (!ctrl && !alt && !super && tl == 1 && isalnum((unsigned char)txt[0]))
        jump_to_letter(a, txt[0]);
}

/* ---- layout -------------------------------------------------------------------------------------------------------------- */

static int bottom_h(const struct app *a)
{
    return STATUS_H + fkeys_h(a) + term_h(a) + (a->prompt != P_NONE && !g_card ? STATUS_H : 0);
}

static int head_top(void)
{
    return TOOL_H + g_tabs_h + g_find_h;
}

/* The height of the function key bar. With the navigation bar it belongs to the two panes: it is there only while Split is on, right under them
 * (the status line comes below it, and the sidebar and the rail run past it). Without, it is always the window's last line. */
static int fkeys_h(const struct app *a)
{
    return a->dual && !(g_nav && a->one) ? FKEY_H : 0;
}

/* How much of it is under the status line. */
static int fkeys_below(const struct app *a)
{
    return g_nav ? 0 : fkeys_h(a);
}

/* Where it starts; -1 while it does not show. */
static int fkeys_y(const struct app *a)
{
    if (!fkeys_h(a))
        return -1;
    return g_nav ? a->win.bh - bottom_h(a) : a->win.bh - FKEY_H;
}

/* Where the sidebar and the rail end. */
static int side_bottom(const struct app *a)
{
    return a->win.bh - bottom_h(a) + (g_nav ? fkeys_h(a) + term_h(a) : 0);
}

/* The terminal panel: under the panes (and their function keys), as wide as they are, with the navigation bar only. 0 while it is not shown. */
static int term_h(const struct app *a)
{
    if (!g_nav || !a->dual || !a->term_on)
        return 0;
    int most = a->win.bh - TOOL_H - g_tabs_h - g_find_h - HEAD_H - fkeys_h(a) - STATUS_H - 3 * ROW_H;        /* (the panes keep a few rows) */
    return LM_CLAMP(a->term_want_h, TERM_MIN_H, LM_MAX(most, TERM_MIN_H));
}

static int term_y(const struct app *a)
{
    return a->win.bh - bottom_h(a) + fkeys_h(a);
}

static int list_top(void)
{
    return head_top() + HEAD_H;
}

/* A pane's column: x and width. */
#define SPLIT_MIN 160                                                    /* a pane is never narrower than this */
#define DIVIDER_GRAB 3

/* The width of the Places sidebar now (0 = not shown), and where the panes begin. */
static int places_w(const struct app *a)
{
    return g_nav && a->dual && !a->no_places && a->win.bw >= PLACES_MIN_WIN ? PLACES_W : 0;
}

static int body_x(const struct app *a)
{
    return RAILS_W + places_w(a);
}

/* Two columns are shown: two panes, or one pane and its preview. */
static bool two_columns(const struct app *a)
{
    return a->dual && (!a->one || a->preview);
}

/* Where the left pane ends (the divider): `split` per mille of the width, each pane at least SPLIT_MIN wide. */
static int split_x(const struct app *a)
{
    int bw = a->win.bw, l = body_x(a), r = bw, ew = r - l;
    int x = l + ew * (a->split > 0 ? a->split : 500) / 1000;
    if (ew < 2 * SPLIT_MIN)
        return l + ew / 2;
    return LM_CLAMP(x, l + SPLIT_MIN, r - SPLIT_MIN);
}

/* files.conf keeps what the program looked like when it was left: where the divider was (`split=PER MILLE`, 150..850), the folder of each pane
 * (`left=` / `right=`, only folders on this computer), which pane was active, whether the preview was on, the hidden files shown, and each
 * pane's sort column (`sort0=` / `sort1=`: 0 name, 1 size, 2 date; `desc0=` / `desc1=`). A start without a folder on the command line comes back
 * to it; `mellagui-files DIR` shows DIR but remembers what it looks like afterwards just the same. */
struct fstate {
    int split, act, preview, hidden, one, no_places, isize, view[2];
    int ntab[2], tabat[2], tabview[2][TAB_MAX];          /* the tabs of a pane, when it had more than one */
    int term, termh, termzoom;                           /* the terminal panel */
    char tabdir[2][TAB_MAX][PATH_MAX];
    char dir[2][PATH_MAX];
    int sort[2], desc[2];
};

static void state_load(struct fstate *st)
{
    char path[1024], line[PATH_MAX + 16];
    int pane, view;
    memset(st, 0, sizeof(*st));
    if (!lm_zoom_conf_path("files", path, sizeof(path)))
        return;
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\n")] = 0;
        int n;
        if (sscanf(line, "split=%d", &n) == 1 && n >= 150 && n <= 850)
            st->split = n;
        else if (!strncmp(line, "left=/", 6))
            snprintf(st->dir[0], sizeof(st->dir[0]), "%.*s", (int)sizeof(st->dir[0]) - 1, line + 5);
        else if (!strncmp(line, "right=/", 7))
            snprintf(st->dir[1], sizeof(st->dir[1]), "%.*s", (int)sizeof(st->dir[1]) - 1, line + 6);
        else if (sscanf(line, "active=%d", &n) == 1)
            st->act = n == 1;
        else if (sscanf(line, "preview=%d", &n) == 1)
            st->preview = n == 1;
        else if (sscanf(line, "hidden=%d", &n) == 1)
            st->hidden = n == 1;
        else if (sscanf(line, "one=%d", &n) == 1)
            st->one = n == 1;
        else if (sscanf(line, "places=%d", &n) == 1)
            st->no_places = n == 0;
        else if (sscanf(line, "isize=%d", &n) == 1 && n >= ISIZE_MIN && n <= ISIZE_MAX)
            st->isize = n;
        else if (sscanf(line, "view0=%d", &n) == 1)
            st->view[0] = n == 1;
        else if (sscanf(line, "view1=%d", &n) == 1)
            st->view[1] = n == 1;
        else if (sscanf(line, "terminal=%d", &n) == 1)
            st->term = n == 1;
        else if (sscanf(line, "terminal-height=%d", &n) == 1)
            st->termh = LM_CLAMP(n, TERM_MIN_H, 2000);
        else if (sscanf(line, "terminal-zoom=%d", &n) == 1)
            st->termzoom = LM_CLAMP(n, 60, 300);
        else if (sscanf(line, "tab%d=%d %n", &pane, &view, &n) == 2 && pane >= 0 && pane < 2 && line[n] == '/' && st->ntab[pane] < TAB_MAX) {
            st->tabview[pane][st->ntab[pane]] = view == 1;
            snprintf(st->tabdir[pane][st->ntab[pane]++], PATH_MAX, "%.*s", PATH_MAX - 1, line + n);
        } else if (sscanf(line, "tabat%d=%d", &pane, &n) == 2 && pane >= 0 && pane < 2)
            st->tabat[pane] = n;
        else if (sscanf(line, "sort0=%d", &n) == 1 && n >= 0 && n <= SORT_TIME)
            st->sort[0] = n;
        else if (sscanf(line, "sort1=%d", &n) == 1 && n >= 0 && n <= SORT_TIME)
            st->sort[1] = n;
        else if (sscanf(line, "desc0=%d", &n) == 1)
            st->desc[0] = n == 1;
        else if (sscanf(line, "desc1=%d", &n) == 1)
            st->desc[1] = n == 1;
    }
    fclose(f);
}

/* The file's text for the program's state now. */

static void state_text(const struct app *a, char *out, size_t n)
{
    int k = snprintf(out, n, "# mellagui-files: written by the program itself\n");
    if (a->split > 0 && (size_t)k < n)
        k += snprintf(out + k, n - (size_t)k, "split=%d\n", a->split);
    if (a->one && (size_t)k < n)
        k += snprintf(out + k, n - (size_t)k, "one=1\n");
    if (a->no_places && (size_t)k < n)
        k += snprintf(out + k, n - (size_t)k, "places=0\n");
    if (a->isize && a->isize != ISIZE_DEF && (size_t)k < n)
        k += snprintf(out + k, n - (size_t)k, "isize=%d\n", a->isize);
    for (int i = 0; i < 2 && (size_t)k < n; i++)
        if (a->pane[i].view == VIEW_ICONS)
            k += snprintf(out + k, n - (size_t)k, "view%d=1\n", i);
    if (!a->dual)
        return;
    if (a->term_on && (size_t)k < n)
        k += snprintf(out + k, n - (size_t)k, "terminal=1\n");
    if (a->term_want_h && a->term_want_h != TERM_DEF_H && (size_t)k < n)
        k += snprintf(out + k, n - (size_t)k, "terminal-height=%d\n", a->term_want_h);
    if (a->term_zoom && (size_t)k < n)
        k += snprintf(out + k, n - (size_t)k, "terminal-zoom=%d\n", a->term_zoom);
    for (int i = 0; i < 2; i++) {                                       /* (network tabs are left out, like a network pane) */
        if (tab_count(a, i) < 2)
            continue;
        int at = 0, put = 0;
        for (int t = 0; t < tab_count(a, i) && (size_t)k < n; t++) {
            if (is_net(tab_dir(a, i, t)))
                continue;
            if (t == a->tabs[i].cur)
                at = put;
            k += snprintf(out + k, n - (size_t)k, "tab%d=%d %s\n", i, (t == a->tabs[i].cur ? a->pane[i].view : a->tabs[i].saved[t].view) == VIEW_ICONS, tab_dir(a, i, t));
            put++;
        }
        if ((size_t)k < n)
            k += snprintf(out + k, n - (size_t)k, "tabat%d=%d\n", i, at);
    }
    for (int i = 0; i < 2 && (size_t)k < n; i++)
        if (!is_net(a->pane[i].cwd))
            k += snprintf(out + k, n - (size_t)k, "%s=%s\n", i == 0 ? "left" : "right", pane_dir(&a->pane[i]));
    if ((size_t)k < n)
        snprintf(out + k, n - (size_t)k, "active=%d\npreview=%d\nhidden=%d\nsort0=%d\ndesc0=%d\nsort1=%d\ndesc1=%d\n", a->act, a->preview ? 1 : 0,
                 a->show_hidden ? 1 : 0, a->pane[0].sort, a->pane[0].sort_desc ? 1 : 0, a->pane[1].sort, a->pane[1].sort_desc ? 1 : 0);
}

static void state_write(const char *text)
{
    char path[1024], tmp[1100];
    if (!lm_zoom_conf_path("files", path, sizeof(path)))
        return;
    snprintf(tmp, sizeof(tmp), "%s.%d.tmp", path, (int)getpid());
    for (char *p = path + 1; *p; p++) {
        if (*p != '/')
            continue;
        *p = 0;
        mkdir(path, 0755);
        *p = '/';
    }
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    fputs(text, f);
    if (fclose(f) != 0 || rename(tmp, path) < 0)
        unlink(tmp);
}

static char g_state_last[(2 + 2 * TAB_MAX) * PATH_MAX + 1024];                            /* what the file holds now: it is written again only when this changes */

static void state_save(const struct app *a)
{
    static char text[sizeof(g_state_last)];
    state_text(a, text, sizeof(text));
    if (!strcmp(text, g_state_last))
        return;
    state_write(text);
    snprintf(g_state_last, sizeof(g_state_last), "%s", text);
}

static void pane_rect(const struct app *a, int i, int *x, int *w)
{
    if (!a->dual) {
        *x = 0;
        *w = a->win.bw;
        return;
    }
    int l = body_x(a);
    if (!two_columns(a)) {                                              /* one pane: the active one has all the room, the other none */
        *x = l;
        *w = i == a->act ? a->win.bw - l : 0;
        return;
    }
    int half = split_x(a);
    int slot = a->one ? i != a->act : i;                                /* one pane with its preview: the list is at the left */
    *x = slot == 0 ? l : half;
    *w = slot == 0 ? half - l : a->win.bw - half;
}

static bool pane_is_preview(const struct app *a, int i)
{
    return a->dual && a->preview && i != a->act;
}

static struct grid grid_of(const struct app *a, int idx)
{
    const struct pane *p = &a->pane[idx];
    int x0, pw, sbw = lm_metrics.scrollbar_width;
    pane_rect(a, idx, &x0, &pw);
    struct grid g = { .cols = 1, .lines = LM_MAX(a->rows_visible, 1), .ch = ROW_H, .x = x0 };
    if (p->view != VIEW_ICONS) {
        g.bar = rows(p) > g.lines;
        g.w = g.cw = pw - (g.bar ? sbw : 0);
        return g;
    }
    int isz = a->isize ? a->isize : ISIZE_DEF;
    g.ch = isz + 46;
    g.lines = LM_MAX((a->win.bh - list_top() - bottom_h(a)) / g.ch, 1);
    g.x = x0 + 2;
    for (int bar = 0; bar < 2; bar++) {                                 /* the scroll bar takes room, which may take a column */
        g.bar = bar;
        g.w = LM_MAX(pw - 4 - (bar ? sbw : 0), 1);
        g.cols = LM_MAX(g.w / LM_MAX(isz + 36, 96), 1);
        if (grid_total(p, &g) <= g.lines)
            break;
    }
    g.cw = g.w / g.cols;
    return g;
}

/* Where row `row` of pane `idx` is on the screen; false when it is scrolled away. */
static bool item_rect(const struct app *a, int idx, int row, struct lm_rect *r)
{
    struct grid g = grid_of(a, idx);
    int i = row - a->pane[idx].top;
    if (row < 0 || row >= rows(&a->pane[idx]) || i < 0 || i >= g.lines * g.cols)
        return false;
    *r = (struct lm_rect){ .x = g.x + (i % g.cols) * g.cw, .y = list_top() + (i / g.cols) * g.ch, .w = g.cw, .h = g.ch };
    return true;
}

/* ---- the selection frame ---- */

/* How far pane idx is scrolled, in pixels. */
static int band_scroll(const struct app *a, int idx, const struct grid *g)
{
    return a->pane[idx].top / LM_MAX(g->cols, 1) * g->ch;
}

/* Is (x, y) on the row's picture or name (what is carried by a drag), rather than on the empty room of the row or the cell? */
static bool band_on_name(const struct app *a, int idx, int row, int x)
{
    struct grid g = grid_of(a, idx);
    struct lm_rect r;
    if (!item_rect(a, idx, row, &r))
        return false;
    if (a->pane[idx].view == VIEW_ICONS)
        return x >= r.x + 10 && x < r.x + r.w - 10;
    const struct entry *e = row_entry(&a->pane[idx], row);
    int text = e ? lm_font_text_width(a->pane[idx].found ? base_of(e->name) : e->name) + 34 : 0;
    return x < g.x + LM_MAX(text, 120);                                 /* (a short name still has room to be taken hold of) */
}

static void band_arm(struct app *a, int idx, int x, int y)
{
    struct pane *p = &a->pane[idx];
    struct grid g = grid_of(a, idx);
    free(a->band.base);
    a->band.base = NULL;
    a->band.armed = true;
    a->band.on = false;
    a->band.pane = idx;
    a->band.n = p->n;
    a->band.x = x;
    a->band.y = y + band_scroll(a, idx, &g);
    if ((a->win.mods & (LM_MOD_CTRL | LM_MOD_SHIFT)) && (a->band.base = calloc((size_t)LM_MAX(p->n, 1), sizeof(bool))))
        for (int i = 0; i < p->n; i++)
            a->band.base[i] = p->e[i].marked;
}

static void band_end(struct app *a)
{
    free(a->band.base);
    a->band.base = NULL;
    a->band.armed = a->band.on = false;
}

/* The files the frame touches are the marked ones (and those marked before it, with Ctrl or Shift). */
static void band_update(struct app *a)
{
    if (!a->band.on)
        return;
    int idx = a->band.pane;
    struct pane *p = &a->pane[idx];
    if (p->n != a->band.n || a->prompt != P_NONE) {                     /* (the folder was read again under it) */
        band_end(a);
        return;
    }
    struct grid g = grid_of(a, idx);
    int sc = band_scroll(a, idx, &g), top = list_top();
    int x0 = LM_MIN(a->band.x, (int)a->px), x1 = LM_MAX(a->band.x, (int)a->px);
    int y0 = LM_MIN(a->band.y, (int)a->py + sc), y1 = LM_MAX(a->band.y, (int)a->py + sc);
    int inset = p->view == VIEW_ICONS ? 6 : 0;                          /* (a cell's edge is not yet the file) */
    for (int i = 0; i < p->n; i++)
        p->e[i].marked = a->band.base && a->band.base[i];
    for (int r = 0; r < rows(p); r++) {
        struct entry *e = row_entry_rw(p, r);
        int cx = g.x + r % g.cols * g.cw, cy = top + r / g.cols * g.ch;
        if (e && x1 >= cx + inset && x0 < cx + g.cw - inset && y1 >= cy + inset && y0 < cy + g.ch - inset)
            e->marked = true;
    }
}

/* The pointer moved with the button down. */
static void band_motion(struct app *a)
{
    int idx = a->band.pane;
    struct pane *p = &a->pane[idx];
    struct grid g = grid_of(a, idx);
    int dx = (int)a->px - a->band.x, dy = (int)a->py + band_scroll(a, idx, &g) - a->band.y;
    if (!a->band.on && dx * dx + dy * dy < 36)
        return;
    a->band.on = true;
    if (a->py < list_top() && p->top > 0)                               /* past the list's edge: it scrolls a line */
        grid_scroll_to(p, &g, p->top / g.cols - 1);
    else if (a->py >= a->win.bh - bottom_h(a))
        grid_scroll_to(p, &g, p->top / g.cols + 1);
    band_update(a);
}

static void band_paint(struct wlwin *w, struct app *a)
{
    if (!a->band.on)
        return;
    band_update(a);                                                     /* (the wheel may have scrolled the list) */
    if (!a->band.on)
        return;
    int idx = a->band.pane, px0, pw;
    struct grid g = grid_of(a, idx);
    pane_rect(a, idx, &px0, &pw);
    int top = list_top(), bottom = w->bh - bottom_h(a), sy = a->band.y - band_scroll(a, idx, &g);
    int x0 = LM_CLAMP(LM_MIN(a->band.x, (int)a->px), px0, px0 + pw - 1), x1 = LM_CLAMP(LM_MAX(a->band.x, (int)a->px), px0, px0 + pw - 1);
    int y0 = LM_CLAMP(LM_MIN(sy, (int)a->py), top, bottom - 1), y1 = LM_CLAMP(LM_MAX(sy, (int)a->py), top, bottom - 1);
    wlwin_fill(w, x0, y0, x1 - x0 + 1, 1, lm_theme.accent);
    wlwin_fill(w, x0, y1, x1 - x0 + 1, 1, lm_theme.accent);
    wlwin_fill(w, x0, y0, 1, y1 - y0 + 1, lm_theme.accent);
    wlwin_fill(w, x1, y0, 1, y1 - y0 + 1, lm_theme.accent);
}

/* The row of pane `idx` at (x, y), -1 for none. */
static int row_at(const struct app *a, int idx, int x, int y)
{
    struct grid g = grid_of(a, idx);
    if (y < list_top() || y >= list_top() + g.lines * g.ch || y >= a->win.bh - bottom_h(a) || x < g.x || x >= g.x + g.cols * g.cw)
        return -1;
    int row = a->pane[idx].top + (y - list_top()) / g.ch * g.cols + (x - g.x) / g.cw;
    return row < rows(&a->pane[idx]) ? row : -1;
}

/* Does pane i have a column of its own that lists files (and so a place for its tabs)? */
static bool pane_listed(const struct app *a, int i)
{
    return a->dual && (two_columns(a) ? !pane_is_preview(a, i) : i == a->act);
}

static void tabs_sync(struct app *a)
{
    int h = 0, fh = 0;
    for (int i = 0; i < 2; i++) {
        if (pane_listed(a, i) && tab_count(a, i) > 1)
            h = WLTABS_H;
        if (pane_listed(a, i) && a->pane[i].found)
            fh = FIND_H;
    }
    g_tabs_h = h;
    g_find_h = fh;
}

/* What a tab is called: the folder's name. */
static void tab_title(const char *dir, char *out, size_t n)
{
    const char *h = getenv("HOME");
    char trash[PATH_MAX];
    if (h && !strcmp(dir, h)) {
        snprintf(out, n, tr("Home"));
    } else if (!strcmp(dir, NET_PREFIX)) {
        snprintf(out, n, tr("Network"));
    } else if (trash_files_dir(trash, sizeof(trash)) && !strcmp(dir, trash)) {
        snprintf(out, n, tr("Trash"));
    } else {
        size_t l = strlen(dir);
        while (l > 1 && dir[l - 1] == '/')
            l--;
        size_t b = l;
        while (b > 0 && dir[b - 1] != '/')
            b--;
        if (b == l)
            snprintf(out, n, "/");
        else
            snprintf(out, n, "%.*s", (int)(l - b), dir + b);
    }
}

static void draw_tab(struct wlwin *w, const struct app *a, int i, int k, int x, int y, int tw, bool hot, bool hot_x, bool lifted)
{
    bool on = k == a->tabs[i].cur, lit = on && i == a->act;
    uint32_t bg = on ? lm_theme.terminal_button_on : hot ? lm_theme.control_hot : lm_theme.control;
    wlwin_round_fill(w, x, y + 3, tw, WLTABS_H - 3, 8, lifted ? lm_theme.button_hover : bg);
    if (on)
        wlwin_fill(w, x + 8, y + WLTABS_H - 3, tw - 16, 2, lit ? lm_theme.accent : COL_DIM);
    bool close = tw >= 60 && (on || hot || lifted);
    char name[NAME_MAX + 4], shown[NAME_MAX + 4];
    tab_title(tab_dir(a, i, k), name, sizeof(name));
    int room = LM_MAX(tw - 14 - (close ? WLTABS_CLOSE_W - 4 : 0), 8);
    if (lm_font_fit(name, room) >= (int)strlen(name))
        snprintf(shown, sizeof(shown), "%s", name);
    else
        snprintf(shown, sizeof(shown), "%.*s..", lm_font_fit(name, room - lm_font_text_width("..")), name);
    int ty = y + 3 + (WLTABS_H - 3 - LM_FONT_H) / 2;
    wlwin_text(w, x + 8, ty, shown, 1, on ? lm_theme.bar_text_bright : lm_theme.bar_text, room);
    if (close)
        wlwin_text(w, x + tw - WLTABS_CLOSE_W + 3, ty, "x", 1, hot_x ? lm_theme.error : lm_theme.muted, 0);
}

/* The strip over pane i (called for the panes that show while g_tabs_h). */
static void paint_tabs(struct wlwin *w, struct app *a, int i)
{
    int x0, pw, y = TOOL_H;
    pane_rect(a, i, &x0, &pw);
    wlwin_fill(w, x0, y, pw, WLTABS_H, COL_BAR);
    if (!pane_listed(a, i))
        return;
    int n = tab_count(a, i), tw = wltabs_tw(pw, n);
    bool on_x = false, drag = a->tdrag.active && a->tdrag.moved && a->tdrag_pane == i;
    int hot = a->tdrag.active ? WLTABS_NONE : wltabs_hit(a->px, a->py, x0, y, pw, n, &on_x);
    for (int k = 0; k < n; k++) {
        if (!(drag && k == a->tdrag.idx))
            draw_tab(w, a, i, k, wltabs_x(x0, tw, k), y, tw, hot == k, hot == k && on_x, false);
        else if (a->tdrag.out)
            wlwin_round_fill(w, wltabs_x(x0, tw, k), y + 3, tw, WLTABS_H - 3, 8, lm_theme.control);    /* the empty slot */
    }
    int plus = wltabs_plus_x(x0, tw, n);
    if (plus + WLTABS_PLUS_W <= x0 + pw) {
        wlwin_drop(w, plus + 2, y + 3, WLTABS_PLUS_W - 4, WLTABS_H - 6, lm_button_radius((WLTABS_H - 6) / 2), hot == WLTABS_PLUS ? lm_theme.btn_green_lit : lm_theme.btn_green);
        wlwin_text(w, plus + (WLTABS_PLUS_W - LM_FONT_W) / 2, y + (WLTABS_H - LM_FONT_H) / 2, "+", 1, lm_theme.on_colour, 0);
    }
    if (drag && !a->tdrag.out)
        draw_tab(w, a, i, a->tdrag.idx, LM_CLAMP((int)(a->tdrag.x - a->tdrag.grab), x0, LM_MAX(x0 + pw - tw, x0)), y, tw, false, false, true);
}

/* Where a tab that is held away from its bar would go: the other pane (1) or a window of its own (0). */
static bool tab_drag_to_other(const struct app *a)
{
    int o = 1 - a->tdrag_pane, x0, pw;
    pane_rect(a, o, &x0, &pw);
    return two_columns(a) && pane_listed(a, o) && a->tdrag.x >= x0 && a->tdrag.x < x0 + pw && a->tdrag.y >= TOOL_H && a->tdrag.y < a->win.bh - bottom_h(a);
}

static void paint_tab_hint(struct wlwin *w, const struct app *a)
{
    if (!a->tdrag.active || !a->tdrag.moved || !a->tdrag.out)
        return;
    const char *hint = tab_drag_to_other(a) ? tr("Let go: move to this pane") : tr("Let go: open in a new window");
    int hw = lm_font_text_width(hint) + 20, hx = LM_CLAMP((int)a->tdrag.x - hw / 2, 2, LM_MAX(w->bw - hw - 2, 2)), hy = LM_CLAMP((int)a->tdrag.y + 14, 2, LM_MAX(w->bh - 26, 2));
    wlwin_round_fill(w, hx, hy, hw, 22, 11, lm_theme.accent);
    wlwin_text(w, hx + 10, hy + 3, hint, 1, lm_theme.ink, 0);
}

/* A button on the strip of pane i: left shows / closes / drags a tab or adds one, middle closes. */
static void tab_press(struct app *a, int i, uint32_t button)
{
    if (!pane_listed(a, i) || a->prompt != P_NONE)
        return;
    int x0, pw, n = tab_count(a, i);
    pane_rect(a, i, &x0, &pw);
    bool on_x = false;
    int k = wltabs_hit(a->px, a->py, x0, TOOL_H, pw, n, &on_x);
    if (a->act != i) {
        a->act = i;
        set_title(a);
    }
    if (k == WLTABS_PLUS && button == 272) {
        tab_new_here(a);
    } else if (k >= 0 && (button == 274 || on_x)) {
        tab_close(a, i, k);
    } else if (k >= 0 && button == 272) {
        tab_switch(a, i, k);
        a->tdrag_pane = i;
        wltabs_press(&a->tdrag, k, a->px, a->py, x0, pw, n);
    }
    a->win.redraw = true;
}

static void tab_drag_motion(struct app *a)
{
    int x0, pw, from = a->tdrag.idx;
    pane_rect(a, a->tdrag_pane, &x0, &pw);
    int to = wltabs_motion(&a->tdrag, a->px, a->py, x0, TOOL_H, pw, tab_count(a, a->tdrag_pane));
    if (to >= 0)
        tab_move(a, a->tdrag_pane, from, to);
    a->win.redraw = true;
}

static void tab_drag_release(struct app *a)
{
    bool other_pane = tab_drag_to_other(a);
    int i = a->tdrag_pane, k = a->tdrag.idx;
    if (wltabs_release(&a->tdrag) == WLTABS_DETACH) {
        if (other_pane)
            tab_to_other(a, i, k);
        else
            tab_detach(a, i, k);
    }
    a->win.redraw = true;
}

/* The scroll bar's track runs from the top of the list to the bottom bars; the thumb is as long as the visible part of the list. */
static int sb_track_h(const struct app *a)
{
    return a->win.bh - list_top() - bottom_h(a);
}

static void scrollbar_thumb(const struct app *a, const struct pane *p, int *ty, int *th)
{
    struct grid g = grid_of(a, (int)(p - a->pane));
    int total = LM_MAX(grid_total(p, &g), 1), track = LM_MAX(sb_track_h(a), 1);
    *th = LM_CLAMP(track * g.lines / total, LM_MIN(28, track), track);
    *ty = list_top() + (track - *th) * (p->top / g.cols) / LM_MAX(total - g.lines, 1);
}

/* The thumb follows the pointer (grabbed `sb_grab` pixels below its top). */
static void scrollbar_drag(struct app *a, struct pane *p, double py)
{
    int ty, th, span = LM_MAX(sb_track_h(a), 1);
    struct grid g = grid_of(a, (int)(p - a->pane));
    scrollbar_thumb(a, p, &ty, &th);
    int room = LM_MAX(span - th, 1);
    int pos = LM_CLAMP((int)py - p->sb_grab - list_top(), 0, room);
    grid_scroll_to(p, &g, pos * grid_max_line(p, &g) / room);
}

/* ---- sorting by a column ------------------------------------------------------------------------------------------------- */

/* Sorts the pane's list again by its own key; the cursor stays on the same file (marks live in the entries and move with them). */
static void pane_resort(struct pane *p)
{
    char keep[PATH_MAX];
    snprintf(keep, sizeof(keep), "%s", row_name(p, p->sel));
    pane_sort(p);
    for (int r = 0; r < rows(p); r++)
        if (!strcmp(row_name(p, r), keep)) {
            p->sel = r;
            break;
        }
}

/* A click on a column's name: that column, biggest / newest first (name: A to Z first); the same again turns the order round. */
static void sort_by(struct app *a, struct pane *p, int key)
{
    if (p->sort == key) {
        p->sort_desc = !p->sort_desc;
    } else {
        p->sort = key;
        p->sort_desc = key != SORT_NAME;
    }
    pane_resort(p);
    msg(a, tr("Sorted by %s, %s"), key == SORT_NAME ? tr("name") : key == SORT_SIZE ? tr("size") : tr("date"),
        key == SORT_NAME ? (p->sort_desc ? tr("Z to A") : tr("A to Z")) : key == SORT_SIZE ? (p->sort_desc ? tr("biggest first") : tr("smallest first")) :
                                                                            (p->sort_desc ? tr("newest first") : tr("oldest first")));
    a->win.redraw = true;
}

/* Where the header row's column labels are (pane_rect's x0, pw): the same columns the rows use. cols = 1..3 as in paint_pane. */
struct colhead {
    int cols, right, name_x, size_x, time_x;
};

static struct colhead colhead_of(const struct pane *p, int x0, int pw, bool scrollbar)
{
    struct colhead h;
    h.right = x0 + pw - (scrollbar ? lm_metrics.scrollbar_width : 0);
    h.cols = pw >= 440 ? 3 : pw >= 260 ? 2 : 1;
    h.time_x = h.right - 140;
    h.size_x = h.cols == 3 ? h.right - 250 : h.right - 86;
    h.name_x = h.size_x - 12 - lm_font_text_width(tr("Name")) - 14;      /* (room for the arrow) */
    (void)p;
    return h;
}

/* A column's label, and when it is the one sorted by, a small triangle after it: up = smallest / oldest / A first, down = the other way round. */
static void paint_sort_label(struct wlwin *w, const struct pane *p, int key, int x, int y, uint32_t col)
{
    static const char *const names[3] = { N_("Name"), N_("Size"), N_("Modified") };
    wlwin_text(w, x, y, tr(names[key]), 1, col, 0);
    if (p->sort != key)
        return;
    int ax = x + lm_font_text_width(tr(names[key])) + 5, ay = y + (LM_FONT_H - 4) / 2;
    for (int r = 0; r < 4; r++)                                         /* rows 1, 3, 5 and 7 px wide */
        wlwin_fill(w, ax + (p->sort_desc ? r : 3 - r), ay + (p->sort_desc ? r : r), p->sort_desc ? 7 - 2 * r : 1 + 2 * r, 1, col);
}

/* Which column label (SORT_*) is at x in the header row, -1 for none. */
static int colhead_at(const struct pane *p, const struct colhead *h, int x)
{
    if (h->cols < 2 || is_net(p->cwd))
        return -1;
    if (x >= h->name_x && x < h->size_x - 6)
        return SORT_NAME;
    if (x >= h->size_x - 6 && x < (h->cols == 3 ? h->time_x - 6 : h->right))
        return SORT_SIZE;
    if (h->cols == 3 && x >= h->time_x - 6 && x < h->right)
        return SORT_TIME;
    return -1;
}

/* ---- drawing ------------------------------------------------------------------------------------------------------------- */

static uint32_t entry_color(const struct entry *e)
{
    if (!e || e->dir)
        return COL_DIR;
    if (e->marked)
        return COL_MARK;
    if (e->broken)
        return COL_DIM;
    if (is_picture_name(e->name) || ext_is(e->name, "mp4") || ext_is(e->name, "m4v"))
        return COL_PIC;
    return e->exec ? COL_EXEC : COL_FG;
}

/* The path over a pane when the navigation bar has the whole one: "~" for the home folder, and the END of a path that does not fit. */
static void head_path(const char *dir, int room, char *out, size_t n)
{
    const char *h = getenv("HOME");
    size_t hl = h ? strlen(h) : 0;
    char full[PATH_MAX + 2];
    if (hl > 1 && !strncmp(dir, h, hl) && (!dir[hl] || dir[hl] == '/'))
        snprintf(full, sizeof(full), "~%s", dir + hl);
    else
        snprintf(full, sizeof(full), "%s", dir);
    const char *from = full;
    snprintf(out, n, "%s", from);
    while (from[0] && lm_font_text_width(out) > room) {
        const char *next = strchr(from + 1, '/');
        if (!next)
            break;
        from = next;
        snprintf(out, n, "..%s", from);
    }
}

/* ---- the icon view ------------------------------------------------------------------------------------------------------ */

static enum fic entry_fic(const struct entry *e)
{
    static const char *const code[] = { "c", "h", "cc", "cpp", "hpp", "cs", "java", "py", "js", "ts", "sh", "rs", "go", "php", "rb", "lua", "html", "css", "json", "xml",
                                        "yaml", "yml", "toml", "mk", "sql" };
    static const char *const text[] = { "txt", "md", "log", "conf", "ini", "cfg", "csv", "rtf", "doc", "docx", "odt", "xls", "xlsx", "ods", "ppt", "pptx" };
    if (is_picture_name(e->name))
        return FIC_IMAGE;
    if (lm_video_name(e->name))
        return FIC_VIDEO;
    if (ffaudio_name_is_audio(e->name))
        return FIC_AUDIO;
    if (is_archive_name(e->name))
        return FIC_ARCHIVE;
    if (ext_is(e->name, "pdf") || ext_is(e->name, "ai"))
        return FIC_PDF;
    for (size_t i = 0; i < sizeof(code) / sizeof(code[0]); i++)
        if (ext_is(e->name, code[i]))
            return FIC_CODE;
    for (size_t i = 0; i < sizeof(text) / sizeof(text[0]); i++)
        if (ext_is(e->name, text[i]))
            return FIC_TEXT;
    return FIC_OTHER;
}

/* The pictures that are the same for many files (a folder, a page of each kind), made once for the size in use. */
enum { ART_FOLDER, ART_PAGE, ART_BROKEN = ART_PAGE + FIC_OTHER + 1, ART_N };

static const uint32_t *icon_art(int which, int P)
{
    static uint32_t *art[ART_N];
    static int size[ART_N];
    static uint32_t made_with, made_gen;                                /* the folder's colour and the palette they were made with (the theme can change) */
    if ((which == ART_FOLDER && made_with != COL_DIR) || made_gen != lm_theme_generation()) {
        if (made_gen != lm_theme_generation())
            memset(size, 0, sizeof(size));
        made_gen = lm_theme_generation();
        size[which] = 0;
    }
    if (size[which] != P) {
        free(art[which]);
        art[which] = calloc((size_t)P * (size_t)P, 4);
        if (!art[which]) {
            size[which] = 0;
            return NULL;
        }
        if (which == ART_FOLDER) {
            ficon_folder(art[which], P, COL_DIR);
            made_with = COL_DIR;
        } else {
            bool broken = which == ART_BROKEN;
            ficon_page(art[which], P, ficon_colour(broken ? FIC_OTHER : (enum fic)(which - ART_PAGE)), broken);
        }
        size[which] = P;
    }
    return art[which];
}

static void paint_icons(struct wlwin *w, struct app *a, int idx, const struct grid *g)
{
    struct pane *p = &a->pane[idx];
    bool active = idx == a->act;
    int isz = a->isize, P = isz * wlwin_scale(w);
    for (int row = p->top; row < p->top + g->lines * g->cols && row < rows(p); row++) {
        struct lm_rect r;
        if (!item_rect(a, idx, row, &r))
            continue;
        const struct entry *e = row_entry(p, row);
        bool dir = !e || e->dir, sel = row == p->sel, marked = e && e->marked;
        if (sel || marked) {
            uint32_t bg = sel ? (active ? COL_SEL : COL_SEL_IDLE) : COL_BG;
            if (marked)
                bg = lm_mix_rgb(bg, COL_MARK, 0.28);
            wlwin_round_fill(w, r.x + 2, r.y + 1, r.w - 4, r.h - 3, 8, bg);
        }
        int ix = r.x + (r.w - isz) / 2, iy = r.y + 4;
        const uint32_t *pic = NULL;
        bool thumb = false;
        enum fic kind = FIC_OTHER;
        if (!dir) {
            kind = entry_fic(e);
            if (kind == FIC_IMAGE && !e->broken && !is_net(p->cwd)) {
                char path[PATH_MAX];
                join_path(p->cwd, e->name, path, sizeof(path));
                pic = fthumb_get(path, e->mtime, e->size, P);
                thumb = pic != NULL;
            }
        }
        if (!pic)
            pic = icon_art(dir ? ART_FOLDER : e->broken ? ART_BROKEN : ART_PAGE + (int)kind, P);
        if (pic)
            wlwin_blit_px_over(w, ix, iy, pic, P, P, P);
        if (!e) {                                                       /* "..": an arrow on the folder */
            wlrail_ic_up(w, ix + isz / 2, iy + isz * 6 / 10, lm_theme.on_colour, COL_DIR);
        } else if (!dir && !thumb && isz >= 48) {                       /* the letters on the page's band */
            const char *dot = strrchr(e->name, '.');
            char ext[8] = "";
            if (dot && dot != e->name && strlen(dot + 1) <= 4)
                for (int i = 0; dot[1 + i]; i++)
                    ext[i] = (char)toupper((unsigned char)dot[1 + i]);
            else if (e->exec)
                snprintf(ext, sizeof(ext), "RUN");
            if (ext[0]) {
                double sz = LM_CLAMP(0.62 * isz / 48.0, 0.5, 1.0);
                int tw = (int)(lm_font_text_width(ext) * sz);
                wlwin_text_small(w, ix + isz / 2 - tw / 2, iy + (int)(isz * 0.7) - (int)(LM_FONT_H * sz / 2), ext, sz, 0xffffff, 0);
            }
        }
        char lines[2][NAME_MAX + 4], name[NAME_MAX + 4];
        snprintf(name, sizeof(name), "%s%s", marked ? "* " : "", !e ? ".." : p->found ? base_of(e->name) : e->name);
        int nl = label_wrap(name, r.w - 8, lines[0], lines[1], sizeof(lines[0]));
        uint32_t col = marked ? COL_MARK : e && e->broken ? COL_DIM : sel && active ? lm_theme.text_bright : COL_FG;
        for (int l = 0; l < nl; l++) {
            int tw = lm_font_text_width(lines[l]);
            wlwin_text(w, r.x + LM_MAX((r.w - tw) / 2, 4), iy + isz + 3 + l * 15, lines[l], 1, col, r.w - 8);
        }
    }
}

static void paint_pane(struct wlwin *w, struct app *a, int idx)
{
    struct pane *p = &a->pane[idx];
    int x0, pw;
    pane_rect(a, idx, &x0, &pw);
    bool active = idx == a->act;
    int list_y = list_top(), total = rows(p), sbw = lm_metrics.scrollbar_width;
    struct grid g = grid_of(a, idx);
    grid_scroll_to(p, &g, p->top / g.cols);                              /* (the wheel and the scroll bar may leave the selection off screen) */
    bool bar = g.bar;
    int right = x0 + pw - (bar ? sbw : 0);                                    /* the list ends where the scroll bar begins */

    int hy = head_top();                                                      /* the header: the path, lit when the pane is active, and the column labels */
    struct colhead ch = colhead_of(p, x0, pw, bar);
    bool labels = ch.cols > 1 && !is_net(p->cwd);
    int nm = count_marked(p);
    wlwin_fill(w, x0, hy, pw, HEAD_H, active && a->dual ? COL_SEL : COL_BG);
    int room = (labels ? ch.name_x - x0 - 16 : pw - 16) - (nm && !labels ? 80 : 0);
    char shown[PATH_MAX + 4];
    if (g_nav)
        head_path(p->cwd, p->found ? room - lm_font_text_width(tr("Found in ")) : room, shown, sizeof(shown));
    else
        snprintf(shown, sizeof(shown), "%s", p->cwd);
    if (p->found) {
        char t[PATH_MAX + 4];
        snprintf(t, sizeof(t), "%s", shown);
        snprintf(shown, sizeof(shown), tr("Found in %.*s"), PATH_MAX - 16, t);
    }
    wlwin_text(w, x0 + 8, hy + 3, shown, 1, active && a->dual ? lm_theme.text_bright : COL_DIM, g_nav ? room : room + (labels ? 8 : 0));
    if (labels) {
        uint32_t on = active ? lm_theme.text_bright : COL_FG;
        paint_sort_label(w, p, SORT_NAME, ch.name_x, hy + 3, p->sort == SORT_NAME ? on : COL_DIM);
        paint_sort_label(w, p, SORT_SIZE, ch.size_x, hy + 3, p->sort == SORT_SIZE ? on : COL_DIM);
        if (ch.cols == 3)
            paint_sort_label(w, p, SORT_TIME, ch.time_x, hy + 3, p->sort == SORT_TIME ? on : COL_DIM);
    }
    if (nm && !labels) {
        char mk[32];
        snprintf(mk, sizeof(mk), tr("%d marked"), nm);
        wlwin_text(w, x0 + pw - 8 - lm_font_text_width(mk), hy + 3, mk, 1, COL_MARK, 0);
    }
    wlwin_fill(w, x0, list_y - 1, pw, 1, COL_BAR);

    int cols = pw >= 440 ? 3 : pw >= 260 ? 2 : 1;
    int time_x = right - 140, size_x = cols == 3 ? right - 250 : right - 86;
    if (p->view == VIEW_ICONS)
        paint_icons(w, a, idx, &g);
    for (int r = 0; p->view == VIEW_LIST && r < a->rows_visible; r++) {
        int row = p->top + r;
        if (row >= total)
            break;
        const struct entry *e = row_entry(p, row);
        int y = list_y + r * ROW_H;
        if (row == p->sel)
            wlwin_fill(w, x0, y, right - x0, ROW_H, active ? COL_SEL : COL_SEL_IDLE);
        bool dir = !e || e->dir;
        char name[NAME_MAX + 4];
        snprintf(name, sizeof(name), "%s%.*s%s", e && e->marked ? "* " : "", NAME_MAX, !e ? ".." : p->found ? base_of(e->name) : e->name, dir ? "/" : "");
        int name_room = (cols > 1 ? size_x : right) - x0 - 20;
        wlwin_text(w, x0 + 10, y + 1, name, 1, entry_color(e), name_room);
        if (p->found && e && base_of(e->name) != e->name) {             /* a hit further down: where it lies */
            int used = lm_font_text_width(name) + 14;
            if (name_room - used > 40) {
                char in[PATH_MAX];
                snprintf(in, sizeof(in), "%.*s", (int)(base_of(e->name) - e->name - 1), e->name);
                wlwin_text(w, x0 + 10 + used, y + 1, in, 1, COL_DIM, name_room - used);
            }
        }
        if (cols > 1 && e && !e->dir && !e->broken && !(is_net(p->cwd) && !e->mtime)) {
            char sz[32];
            human_size(e->size, sz, sizeof(sz));
            wlwin_text(w, size_x, y + 1, sz, 1, COL_DIM, 0);
        }
        if (cols > 2 && e && !(is_net(p->cwd) && !e->mtime)) {
            char tm[32];
            struct tm lt;
            localtime_r(&e->mtime, &lt);
            strftime(tm, sizeof(tm), "%Y-%m-%d %H:%M", &lt);
            wlwin_text(w, time_x, y + 1, tm, 1, COL_DIM, 0);
        }
    }
    if (p->found && !p->n) {                                            /* nothing in the list: why */
        const struct found *f = p->found;
        const char *t = f->due || f->run ? tr("Searching...") : !f->query[0] ? tr("Type a part of a name (* and ?: a pattern)") : tr("Nothing found");
        int tw = lm_font_text_width(t);
        wlwin_text(w, x0 + LM_MAX((pw - tw) / 2, 8), list_y + 30, t, 1, COL_DIM, pw - 16);
    }
    if (bar) {
        int ty, th;
        scrollbar_thumb(a, p, &ty, &th);
        bool hot = p->sb_drag || (a->px >= right && a->px < x0 + pw && a->py >= ty && a->py < ty + th);
        wlwin_fill(w, right, list_y, sbw, w->bh - list_y - bottom_h(a), COL_BAR);
        wlwin_fill(w, right + 2, ty + 1, sbw - 4, th - 2, hot ? COL_BTN_ON : COL_BTN);
    }
    if (a->drop_on && a->drop_pane == idx) {                                  /* files are dragged over: the folder that would take them is framed */
        uint32_t ac = lm_theme.accent;
        int bt = head_top(), bh = w->bh - bottom_h(a) - bt;
        struct lm_rect dr;
        if (a->drop_row >= 0 && item_rect(a, idx, a->drop_row, &dr)) {
            wlwin_fill(w, dr.x, dr.y, dr.w, 2, ac);
            wlwin_fill(w, dr.x, dr.y + dr.h - 2, dr.w, 2, ac);
            wlwin_fill(w, dr.x, dr.y, 2, dr.h, ac);
            wlwin_fill(w, dr.x + dr.w - 2, dr.y, 2, dr.h, ac);
        } else {
            wlwin_fill(w, x0, bt, pw, 2, ac);
            wlwin_fill(w, x0, bt + bh - 2, pw, 2, ac);
            wlwin_fill(w, x0, bt, 2, bh, ac);
            wlwin_fill(w, x0 + pw - 2, bt, 2, bh, ac);
        }
    }
}

/* The path the preview wants: the file under the cursor of the active pane ("" for "..", or an empty folder). */
static void preview_target(struct app *a, char *out, size_t n)
{
    struct pane *p = cur(a);
    const struct entry *e = row_entry(p, p->sel);
    if (!e)
        out[0] = 0;
    else
        join_path(p->cwd, e->name, out, n);
}

/* Called while painting: notices a new cursor position and loads for it (a picture only once the cursor has rested). */
/* ---- a picture of a video for the preview: `mellagui-view --poster FILE OUT.ppm` in a thread (one at a time; it can take a moment) -------------------- */

static struct vjob {
    pthread_t th;
    bool started;                       /* a thread was made and not joined yet */
    atomic_int done;                    /* the thread has finished (0 / 1) */
    char path[PATH_MAX];                /* the video it works on */
    char out[PATH_MAX];                 /* the picture it writes (PPM) */
    char info[200];                     /* the info line mellagui-view printed, "" when it failed */
    char err[200];
    bool net;                           /* it is on a server: the thread asks for an address first (netstream_start) ... */
    struct smb_conn conn;
    char share[256], rel[PATH_MAX];
    char url[1200];                     /* ... which is this one ("" = none was made) */
} g_vj;

static void *vjob_main(void *arg)
{
    struct vjob *j = arg;
    char prog[PATH_MAX];
    sibling("mellagui-view", prog, sizeof(prog));
    int pf[2], ef[2];
    j->info[0] = j->err[0] = j->url[0] = 0;
    const char *from = j->path;
    int64_t patience = 8000;
    if (j->net) {
        char why[SMB_ERR];
        bool ok = netstream_start(&j->conn, j->share, j->rel, j->url, sizeof(j->url), why, sizeof(why));
        explicit_bzero(j->conn.pass, sizeof(j->conn.pass));
        if (!ok) {
            j->url[0] = 0;
            snprintf(j->err, sizeof(j->err), "%.199s", why);
            atomic_store(&j->done, 1);
            return NULL;
        }
        from = j->url;
        patience = 30000;                                    /* (a big file on a slow network) */
    }
    if (pipe2(pf, O_CLOEXEC) == 0 && pipe2(ef, O_CLOEXEC) == 0) {
        pid_t pid = fork();
        if (pid == 0) {
            setsid();
            signal(SIGCHLD, SIG_DFL);
            int nul = open("/dev/null", O_RDONLY);
            if (nul >= 0)
                dup2(nul, 0);
            dup2(pf[1], 1);
            dup2(ef[1], 2);
            execl(prog, prog, "--poster", from, j->out, (char *)NULL);
            _exit(127);
        }
        close(pf[1]);
        close(ef[1]);
        if (pid > 0) {
            char *dst[2] = { j->info, j->err };
            size_t cap[2] = { sizeof(j->info), sizeof(j->err) }, len[2] = { 0, 0 };
            int fds[2] = { pf[0], ef[0] };
            int64_t end = lm_mono_ms() + patience;
            bool open_[2] = { true, true };
            while ((open_[0] || open_[1]) && lm_mono_ms() < end) {
                struct pollfd p[2] = { { .fd = fds[0], .events = POLLIN }, { .fd = fds[1], .events = POLLIN } };
                if (!open_[0]) p[0].fd = -1;
                if (!open_[1]) p[1].fd = -1;
                if (poll(p, 2, 100) <= 0)
                    continue;
                for (int k = 0; k < 2; k++)
                    if (open_[k] && (p[k].revents & (POLLIN | POLLHUP))) {
                        ssize_t n = read(fds[k], dst[k] + len[k], cap[k] - 1 - len[k]);
                        if (n <= 0)
                            open_[k] = false;
                        else
                            len[k] += (size_t)n;
                    }
            }
            if (open_[0] || open_[1]) {                                  /* too slow: give up (SIGCHLD is ignored here, the child goes away by itself) */
                kill(-pid, SIGKILL);
                kill(pid, SIGKILL);
                snprintf(j->err, sizeof(j->err), tr("no preview: it took too long"));
                j->info[0] = 0;
            }
            dst[0][len[0]] = 0;
            dst[1][len[1]] = 0;
        }
        close(pf[0]);
        close(ef[0]);
    }
    for (char *c = j->info; *c; c++)
        if (*c == '\n') { *c = 0; break; }
    for (char *c = j->err; *c; c++)
        if (*c == '\n') { *c = 0; break; }
    atomic_store(&j->done, 1);
    return NULL;
}

/* Starts / collects the thread for `pv`'s video; true while a picture is still being waited for. */
static bool video_poll(struct preview *pv)
{
    if (pv->kind != PV_VIDEO_WAIT)
        return false;
    if (g_vj.started && atomic_load(&g_vj.done)) {
        pthread_join(g_vj.th, NULL);
        g_vj.started = false;
        if (!strcmp(g_vj.path, pv->want)) {                                   /* it is the one that is asked for now */
            char sz[32] = "";
            struct stat st;
            if (g_vj.net)
                human_size((off_t)pv->net_size, sz, sizeof(sz));
            else if (stat(pv->want, &st) == 0)
                human_size(st.st_size, sz, sizeof(sz));
            if (g_vj.url[0]) {                                                  /* it stays readable while it shows: Play uses it */
                snprintf(pv->url, sizeof(pv->url), "%s", g_vj.url);
                pv->hold = netstream_hold(pv->url);
            }
            struct lm_image img = { 0 };
            char err[160];
            if (g_vj.info[0] && lm_img_load(g_vj.out, &img, err, sizeof(err)) == 0) {
                int w = 0, h = 0, audio = 0;
                char codec[32] = "";
                unsigned long long ms = 0;
                sscanf(g_vj.info, "%dx%d codec=%31s duration_ms=%llu audio=%d", &w, &h, codec, &ms, &audio);
                int secs = (int)(ms / 1000);
                char dur[24] = "";
                if (secs >= 3600)
                    snprintf(dur, sizeof(dur), ", %d:%02d:%02d", secs / 3600, secs / 60 % 60, secs % 60);
                else if (ms)
                    snprintf(dur, sizeof(dur), ", %d:%02d", secs / 60, secs % 60);
                snprintf(pv->info, sizeof(pv->info), "%s, %dx%d%s, %s%s", sz, w, h, dur, codec, audio ? ", sound" : "");
                pv->vdur = ms;
                pv->vaudio = audio != 0;
                pv->img = img;
                pv->kind = PV_VIDEO;
            } else {
                int cap = 0;
                pv->kind = PV_ERROR;
                pv_linef(pv, &cap, "%s", g_vj.err[0] ? g_vj.err : tr("no preview of this video"));
            }
        }
        unlink(g_vj.out);
        return pv->kind == PV_VIDEO_WAIT;                                     /* (the cursor moved on meanwhile: the next one starts below) */
    }
    if (!g_vj.started) {
        snprintf(g_vj.path, sizeof(g_vj.path), "%s", pv->want);
        const char *rt = getenv("XDG_RUNTIME_DIR");
        snprintf(g_vj.out, sizeof(g_vj.out), "%s/mellagui-files-poster-%d.ppm", rt && *rt ? rt : "/tmp", (int)getpid());
        g_vj.net = is_net(pv->want);
        if (g_vj.net) {                                                       /* the thread gets its own copy of what it needs */
            struct netpath np;
            char why[SMB_ERR];
            snprintf(why, sizeof(why), "%s", tr("bad network address"));
            const struct smb_conn *c = net_parse(pv->want, &np) ? net_conn(&np, why, sizeof(why)) : NULL;
            if (!c) {
                int cap = 0;
                pv->kind = PV_ERROR;
                pv_linef(pv, &cap, "%s", why);
                return false;
            }
            g_vj.conn = *c;
            snprintf(g_vj.share, sizeof(g_vj.share), "%s", np.sftp ? "" : np.share);
            snprintf(g_vj.rel, sizeof(g_vj.rel), "%s", np.dir);
        }
        atomic_store(&g_vj.done, 0);
        if (pthread_create(&g_vj.th, NULL, vjob_main, &g_vj) == 0)
            g_vj.started = true;
        else {
            int cap = 0;
            pv->kind = PV_ERROR;
            pv_linef(pv, &cap, tr("no preview: cannot start a thread"));
            return false;
        }
    }
    return true;
}

static void preview_update(struct app *a)
{
    struct preview *pv = &a->pv;
    char want[PATH_MAX];
    preview_target(a, want, sizeof(want));
    if (strcmp(want, pv->want) != 0) {
        if (a->snd_path[0] && strcmp(a->snd_path, want) != 0)
            snd_stop(a);                                                 /* the cursor moved on: the sound of the other file ends */
        snprintf(pv->want, sizeof(pv->want), "%s", want);
        pv->loaded = false;
        bool pic = want[0] && (is_picture_name(want) || ffaudio_name_is_audio(want));
        /* (a video of a server asks for a connection of its own: the cursor is to rest longer first) */
        pv->due = lm_mono_ms() + (want[0] && is_net(want) ? 400 : pic ? 150 : 0);
    }
    if (!pv->loaded && lm_mono_ms() >= pv->due) {
        const struct entry *e = row_entry(cur(a), cur(a)->sel);
        pv->net_size = e && !e->dir ? (long long)e->size : -1;
        if (want[0] && !(is_net(want) && e && e->dir))
            preview_load(pv, want, a->show_hidden);
        else if (want[0]) {
            preview_load(pv, NET_PREFIX, a->show_hidden);                 /* (a folder there: the same word as for what cannot be shown) */
            const char *base = strrchr(want, '/');
            snprintf(pv->title, sizeof(pv->title), "%.*s", NAME_MAX, base ? base + 1 : want);
        }
        else
            preview_clear(pv);
        pv->loaded = true;
        if (a->snd_chain && (pv->kind == PV_AUDIO || pv->kind == PV_VIDEO))
            snd_toggle(a);                                               /* a next / previous key while a sound played: this one goes on */
        a->snd_chain = false;
    }
    video_poll(pv);
}

/* ---- the sound of a sound file's preview ------------------------------------------------------------------------------------------ */

static void snd_stop(struct app *a)
{
    if (a->snd) {
        ffaudio_close(a->snd);
        a->snd = NULL;
    }
    a->snd_playing = false;
    a->snd_path[0] = 0;
    a->snd_pos = 0;
    a->snd_dead = false;
    vp_free(a);
}

static uint64_t snd_pos(const struct app *a)
{
    uint64_t p = a->snd_playing ? a->snd_pos + (uint64_t)(lm_mono_ms() - (int64_t)a->snd_t0) : a->snd_pos;
    return a->snd_len && p > a->snd_len ? a->snd_len : p;
}

/* What ffmpeg and the sound player read for the file `path`: the file, or for a video of a server the address the preview has for it. */
static const char *pv_source(const struct app *a, const char *path)
{
    return a->pv.url[0] && !strcmp(path, a->pv.want) ? a->pv.url : path;
}

static void snd_start_at(struct app *a, const char *path, uint64_t len, uint64_t ms)
{
    if (a->snd) {
        ffaudio_close(a->snd);
        a->snd = NULL;
    }
    if (path != a->snd_path)                 /* (the next player after one that gave up is started with it: copied onto itself it would be emptied) */
        snprintf(a->snd_path, sizeof(a->snd_path), "%s", path);
    path = a->snd_path;
    a->snd_len = len;
    a->snd_pos = ms;
    a->snd_t0 = (uint64_t)lm_mono_ms();
    char err[120];
    a->snd = ffaudio_players() > 0 && !a->snd_dead ? ffaudio_start(pv_source(a, path), ms, a->snd_player, err, sizeof(err)) : NULL;
    a->snd_playing = true;                                               /* (the clock runs even when nothing can be heard: the bar says "no sound player") */
    if (!a->snd)
        a->snd_dead = true;
    a->win.redraw = true;
}

static void snd_toggle(struct app *a)
{
    struct preview *pv = &a->pv;
    if ((pv->kind != PV_AUDIO && pv->kind != PV_VIDEO) || !pv->loaded)
        return;
    bool vid = pv->kind == PV_VIDEO;
    uint64_t dur = vid ? pv->vdur : pv->ai.duration_ms;
    if (a->snd_playing && !strcmp(a->snd_path, pv->want)) {              /* a pause is silence at once; on again the sound starts afresh where it was */
        a->snd_pos = snd_pos(a);
        a->snd_playing = false;
        if (a->snd) {
            ffaudio_close(a->snd);
            a->snd = NULL;
        }
    } else {
        uint64_t at = !strcmp(a->snd_path, pv->want) ? a->snd_pos : 0;
        if (dur && at >= dur)
            at = 0;
        if (vid)
            vid_play(a, at);
        else
            snd_start_at(a, pv->want, dur, at);
    }
    a->win.redraw = true;
}

static void snd_seek(struct app *a, uint64_t ms)
{
    struct preview *pv = &a->pv;
    if ((pv->kind != PV_AUDIO && pv->kind != PV_VIDEO) || !pv->loaded)
        return;
    bool vid = pv->kind == PV_VIDEO;
    uint64_t dur = vid ? pv->vdur : pv->ai.duration_ms;
    if (strcmp(a->snd_path, pv->want) != 0 || !a->snd_playing) {         /* not playing: only the place changes, the next Play starts there */
        snprintf(a->snd_path, sizeof(a->snd_path), "%s", pv->want);
        a->snd_len = dur;
        a->snd_pos = ms;
        a->snd_playing = false;
        if (vid)
            vp_restart(a, ms);                                           /* the picture of that place shows */
        a->win.redraw = true;
        return;
    }
    if (vid)
        vid_play(a, ms);
    else
        snd_start_at(a, pv->want, dur, ms);
}

/* Every loop turn: the clock moves, a track that is over stops, a player that cannot reach a sound server gives way to the next one. */
static void snd_tick(struct app *a)
{
    if (!a->snd_playing)
        return;
    if (a->snd) {
        bool quick;
        if (!ffaudio_alive(a->snd, &quick)) {
            ffaudio_close(a->snd);
            a->snd = NULL;
            if (quick && a->snd_player + 1 < ffaudio_players()) {
                a->snd_player++;
                snd_start_at(a, a->snd_path, a->snd_len, snd_pos(a));
            } else if (quick) {
                a->snd_dead = true;
            }
        }
    }
    if (a->snd_len && snd_pos(a) >= a->snd_len) {                       /* the end: a video goes back to its first picture */
        a->snd_pos = 0;
        a->snd_playing = false;
        if (a->snd) {
            ffaudio_close(a->snd);
            a->snd = NULL;
        }
        vp_free(a);
        a->win.redraw = true;
    }
    if (a->pv.kind != PV_VIDEO || lm_mono_ms() - a->vp.last_clock >= 250) {  /* (a video repaints when a picture comes; the clock needs only a few a second) */
        a->vp.last_clock = lm_mono_ms();
        a->win.redraw = true;
    }
}

/* ---- a video that plays in the preview ---------------------------------------------------------------------------------------- */

#define VP_FPS 30
#define VP_LEAD_MS 190                  /* the sound is started this much early: ffmpeg and the player need that long to be heard */

static void vp_free(struct app *a)
{
    struct vplay *v = &a->vp;
    ffdec_close(v->fd);
    v->fd = NULL;
    free(v->fbuf);
    free(v->cur);
    v->fbuf = v->cur = NULL;
    v->fw = v->fh = v->cw = v->ch = 0;
    v->fhave = 0;
    v->fready = v->wait_first = v->shown = false;
    v->err[0] = 0;
}

/* (Re)starts the pictures at `ms`; the first one shows even while paused. */
static bool vp_start(struct app *a, uint64_t ms)
{
    struct vplay *v = &a->vp;
    ffdec_close(v->fd);
    v->fd = NULL;
    int w = LM_MAX(v->tw, 16), h = LM_MAX(v->th, 16);
    if (w != v->fw || h != v->fh) {
        free(v->fbuf);
        v->fbuf = malloc((size_t)w * (size_t)h * 4);
        v->fw = w;
        v->fh = h;
    }
    if (!v->fbuf) {
        v->fw = v->fh = 0;
        snprintf(v->err, sizeof(v->err), tr("out of memory"));
        return false;
    }
    v->err[0] = 0;
    v->fd = ffdec_open(pv_source(a, a->pv.want), w, h, 0, 0, VP_FPS, ms, v->err, sizeof(v->err));
    v->started = lm_mono_ms();
    v->fbase = ms;
    v->fidx = 0;
    v->fhave = 0;
    v->fready = false;
    v->wait_first = v->fd != NULL;
    return v->fd != NULL;
}

/* The sound of the video, from `at` (called when the first picture is there, so that both start together). */
static void vp_audio(struct app *a, uint64_t at)
{
    if (a->snd) {
        ffaudio_close(a->snd);
        a->snd = NULL;
    }
    if (!a->pv.vaudio || a->snd_dead || ffaudio_players() == 0)
        return;
    char err[120];
    a->snd = ffaudio_start(pv_source(a, a->snd_path), at + VP_LEAD_MS, a->snd_player, err, sizeof(err));
    if (!a->snd)
        a->snd_dead = true;
}

/* Pictures (and, if it plays, the sound) from `ms` again, e.g. after a seek or when the pane changed size. */
static void vp_restart(struct app *a, uint64_t ms)
{
    if (a->snd) {
        ffaudio_close(a->snd);
        a->snd = NULL;
    }
    a->snd_pos = ms;
    a->snd_t0 = (uint64_t)lm_mono_ms();
    if (!vp_start(a, ms))
        a->snd_playing = false;
}

static void vid_play(struct app *a, uint64_t ms)
{
    struct preview *pv = &a->pv;
    if (a->snd) {
        ffaudio_close(a->snd);
        a->snd = NULL;
    }
    snprintf(a->snd_path, sizeof(a->snd_path), "%s", pv->want);
    a->snd_len = pv->vdur;
    a->snd_playing = true;
    vp_restart(a, ms);                                                   /* (the clock starts with the first picture; vp_tick) */
    a->win.redraw = true;
}

/* Every loop turn while a video is open: takes ffmpeg's pictures, the one that is due is shown and late ones are dropped. */
static void vp_tick(struct app *a)
{
    struct vplay *v = &a->vp;
    if (!v->fd || a->pv.kind != PV_VIDEO || strcmp(a->snd_path, a->pv.want) != 0)
        return;
    if (!a->snd_playing && !v->wait_first)
        return;
    if (v->wait_first && a->snd_playing)
        a->snd_t0 = (uint64_t)lm_mono_ms();                                  /* the clock stands still until there is a picture */
    if ((abs(v->tw - v->fw) > 8 || abs(v->th - v->fh) > 8) && lm_mono_ms() - v->started > 400) {      /* the pane changed size: pictures of the new size */
        bool pl = a->snd_playing;
        vp_restart(a, v->wait_first ? v->fbase : snd_pos(a));
        a->snd_playing = pl && v->fd;
        return;
    }
    uint64_t pos = v->wait_first ? v->fbase : snd_pos(a);
    for (int guard = 0; guard < 4; guard++) {
        if (!v->fready) {
            int r, waits = 0;
            for (;;) {                                                   /* a picture that is nearly due is waited for on the pipe */
                r = ffdec_read(v->fd, v->fbuf, &v->fhave);
                if (r != 0)
                    break;
                uint64_t due_now = v->fbase + v->fidx * 1000 / VP_FPS;
                if (!(v->wait_first || pos + 20 >= due_now) || waits++ >= 6)
                    break;
                ffdec_wait(v->fd, 5);
            }
            if (r < 0) {                                                 /* ffmpeg has no more: the end (or it could not read the place) */
                bool none = !v->shown;
                if (none && !v->err[0])
                    snprintf(v->err, sizeof(v->err), tr("ffmpeg could not decode it"));
                ffdec_close(v->fd);
                v->fd = NULL;
                v->wait_first = false;
                if (a->snd_playing) {
                    a->snd_playing = false;
                    a->snd_pos = 0;
                    if (a->snd) {
                        ffaudio_close(a->snd);
                        a->snd = NULL;
                    }
                    v->shown = false;
                }
                a->win.redraw = true;
                return;
            }
            if (r == 0)
                return;
            v->fready = true;
        }
        uint64_t due = v->fbase + v->fidx * 1000 / VP_FPS;
        if (!v->wait_first && pos < due)
            return;                                                      /* not yet */
        if (v->cw != v->fw || v->ch != v->fh) {
            free(v->cur);
            v->cur = malloc((size_t)v->fw * (size_t)v->fh * 4);
            v->cw = v->cur ? v->fw : 0;
            v->ch = v->cur ? v->fh : 0;
        }
        if (v->cur)
            memcpy(v->cur, v->fbuf, (size_t)v->fw * (size_t)v->fh * 4);
        v->shown = v->cur != NULL;
        v->fidx++;
        v->fready = false;
        a->win.redraw = true;
        if (v->wait_first) {                                             /* the clock begins here, together with the sound */
            v->wait_first = false;
            if (a->snd_playing) {
                a->snd_pos = due;
                a->snd_t0 = (uint64_t)lm_mono_ms();
                vp_audio(a, due);
            }
            return;
        }
        if (pos < v->fbase + v->fidx * 1000 / VP_FPS)                    /* the next one is not due: this one stays */
            return;
    }
}

struct snd_ui {
    int cover_x, cover_y, side;
    int title_y, who_y, tech_y, time_y;
    struct lm_rect play, bar;
};

static void snd_layout(int x0, int pw, int y0, int bh, struct snd_ui *u)
{
    int side = LM_CLAMP(LM_MIN(pw - 40, bh - 190), 48, 220);
    u->side = side;
    u->cover_x = x0 + (pw - side) / 2;
    u->cover_y = y0 + 14;
    int y = u->cover_y + side + 14;
    u->title_y = y;
    y += LM_FONT_H + 6;
    u->who_y = y;
    y += LM_FONT_H + 4;
    u->tech_y = y;
    y += LM_FONT_H + 14;
    u->play = lm_rect_make(x0 + 14, y, 78, 28);
    u->time_y = y + (28 - LM_FONT_H) / 2;
    u->bar = lm_rect_make(x0 + 14, y + 38, pw - 28, 10);
}

static void snd_text_c(struct wlwin *w, int x0, int pw, int y, const char *s, bool bold, uint32_t col)
{
    int tw = bold ? lm_font_text_width_bold(s) : lm_font_text_width(s);
    int x = x0 + (pw - tw) / 2;
    if (x < x0 + 8)
        x = x0 + 8;
    if (bold)
        wlwin_text_bold(w, x, y, s, 1, col, pw - 16);
    else
        wlwin_text(w, x, y, s, 1, col, pw - 16);
}

static void fmt_clock(char *out, size_t n, uint64_t ms)
{
    unsigned s = (unsigned)(ms / 1000);
    if (s >= 3600)
        snprintf(out, n, "%u:%02u:%02u", s / 3600, s / 60 % 60, s % 60);
    else
        snprintf(out, n, "%u:%02u", s / 60, s % 60);
}

/* The Play / Pause button, the clock and the bar of a sound file's or a video's preview. */
static void paint_transport(struct wlwin *w, struct app *a, int x0, int pw, struct lm_rect play, struct lm_rect bar, int time_y, bool mine, uint64_t len)
{
    (void)x0;
    bool playing = mine && a->snd_playing;
    wlwin_drop(w, play.x, play.y, play.w, play.h, lm_button_radius(play.h / 2), playing ? lm_theme.btn_amber : lm_theme.btn_green);
    const char *lab = playing ? tr("Pause") : tr("Play");
    wlwin_text(w, play.x + (play.w - lm_font_text_width(lab)) / 2, play.y + (play.h - LM_FONT_H) / 2, lab, 1, lm_theme.on_colour, 0);
    uint64_t pos = mine ? snd_pos(a) : 0;
    char t1[16], t2[16], clk[80];
    fmt_clock(t1, sizeof(t1), pos);
    fmt_clock(t2, sizeof(t2), len);
    snprintf(clk, sizeof(clk), "%s / %s%s", t1, t2, playing && (a->snd_dead || ffaudio_players() == 0) ? tr("   (no sound player)") : "");
    wlwin_text(w, play.x + play.w + 12, time_y, clk, 1, COL_FG, pw - play.w - 40);
    wlwin_round_fill(w, bar.x, bar.y, bar.w, bar.h, bar.h / 2, lm_theme.divider);
    if (len && pos)
        wlwin_round_fill(w, bar.x, bar.y, LM_MAX((int)((uint64_t)bar.w * pos / len), bar.h), bar.h, bar.h / 2, lm_theme.accent);
}

static void paint_audio(struct wlwin *w, struct app *a, int x0, int pw, int list_y, int body_h)
{
    struct preview *pv = &a->pv;
    struct snd_ui u;
    snd_layout(x0, pw, list_y, body_h, &u);
    int k = wlwin_scale(w);
    if (pv->img.px) {
        if (!pv->scaled || pv->sw > u.side * k || pv->sh > u.side * k || (pv->sw < u.side * k && pv->sh < u.side * k) || pv->scale_k != k)
            preview_scale(pv, u.side * k, u.side * k, k);
        if (pv->scaled) {
            int lw = (pv->sw + k - 1) / k, lh = (pv->sh + k - 1) / k;
            wlwin_blit_px(w, u.cover_x + (u.side - lw) / 2, u.cover_y + (u.side - lh) / 2, pv->scaled, pv->sw, pv->sh, pv->sw, x0, list_y, pw, body_h);
        }
    } else {                                                             /* no picture in the file: a pair of notes on a card */
        int s = u.side, x = u.cover_x, y = u.cover_y, un = s / 8;
        uint32_t fg = COL_DIM;
        wlwin_round_fill(w, x, y, s, s, s / 8, lm_theme.control);
        int cx = x + s / 2, cy = y + s / 2;
        wlwin_fill(w, cx - un * 2, cy - un * 2, un / 2 + 1, un * 3 + un / 2, fg);
        wlwin_fill(w, cx + un, cy - un * 2 - un / 2, un / 2 + 1, un * 3 + un / 2, fg);
        wlwin_fill(w, cx - un * 2, cy - un * 2 - un / 2, un * 3 + un / 2 + 1, un / 2 + 1, fg);
        wlwin_round_fill(w, cx - un * 3, cy + un, un * 2, un * 3 / 2, un * 3 / 4, fg);
        wlwin_round_fill(w, cx, cy + un * 2 - un / 2, un * 2, un * 3 / 2, un * 3 / 4, fg);
    }
    char title[200];
    if (pv->ai.title[0]) {
        snprintf(title, sizeof(title), "%s", pv->ai.title);
    } else {
        snprintf(title, sizeof(title), "%.199s", pv->title);
        char *dot = strrchr(title, '.');
        if (dot)
            *dot = 0;
    }
    snd_text_c(w, x0, pw, u.title_y, title, true, COL_FG);
    char who[220] = "";
    if (pv->ai.artist[0] && pv->ai.album[0])
        snprintf(who, sizeof(who), "%s  -  %s", pv->ai.artist, pv->ai.album);
    else if (pv->ai.artist[0] || pv->ai.album[0])
        snprintf(who, sizeof(who), "%s", pv->ai.artist[0] ? pv->ai.artist : pv->ai.album);
    if (who[0])
        snd_text_c(w, x0, pw, u.who_y, who, false, COL_FG);
    char tech[120], rate[24] = "", ch[24] = "", kb[24] = "";
    if (pv->ai.rate)
        snprintf(rate, sizeof(rate), tr("  %d Hz"), pv->ai.rate);
    if (pv->ai.channels[0])
        snprintf(ch, sizeof(ch), "  %s", pv->ai.channels);
    if (pv->ai.kbps)
        snprintf(kb, sizeof(kb), "  %d kb/s", pv->ai.kbps);
    snprintf(tech, sizeof(tech), "%s%s%s%s", pv->ai.codec, rate, ch, kb);
    snd_text_c(w, x0, pw, u.tech_y, tech, false, COL_DIM);
    bool mine = !strcmp(a->snd_path, pv->want);
    paint_transport(w, a, x0, pw, u.play, u.bar, u.time_y, mine, pv->ai.duration_ms);
    if (ffaudio_players() == 0)
        wlwin_text(w, x0 + 14, u.bar.y + 22, tr("No sound player found (pw-cat, paplay or aplay) or no ffmpeg"), 1, COL_DIM, pw - 28);
    else
        wlwin_text(w, x0 + 14, u.bar.y + 22, tr("Click the cover or Ctrl+P to play, click the bar to seek, Enter opens the player"), 1, COL_DIM, pw - 28);
}

struct vid_ui {
    int px, py, pw, ph;                 /* where the picture goes */
    int hint_y, time_y;
    struct lm_rect play, bar;
};

static void vid_layout(int x0, int pw, int y0, int bh, struct vid_ui *u)
{
    u->hint_y = y0 + bh - LM_FONT_H - 4;
    u->bar = lm_rect_make(x0 + 14, u->hint_y - 8 - 10, pw - 28, 10);
    u->play = lm_rect_make(x0 + 14, u->bar.y - 8 - 28, 78, 28);
    u->time_y = u->play.y + (28 - LM_FONT_H) / 2;
    u->px = x0 + 8;
    u->py = y0 + 8;
    u->pw = pw - 16;
    u->ph = LM_MAX(u->play.y - 8 - u->py, 16);
}

/* The picture of a video (the first one, or what plays) with Play / Pause, the clock and a bar to seek under it. */
static void paint_video(struct wlwin *w, struct app *a, int x0, int pw, int list_y, int body_h)
{
    struct preview *pv = &a->pv;
    struct vplay *v = &a->vp;
    struct vid_ui u;
    vid_layout(x0, pw, list_y, body_h, &u);
    int k = wlwin_scale(w);
    bool mine = !strcmp(a->snd_path, pv->want);
    int aw = u.pw * k, ah = u.ph * k;
    double z = LM_MIN((double)aw / LM_MAX(pv->img.w, 1), (double)ah / LM_MAX(pv->img.h, 1));
    v->tw = LM_MAX((int)(pv->img.w * z + 0.5), 16);                       /* the size ffmpeg is asked for: the picture fits the pane exactly */
    v->th = LM_MAX((int)(pv->img.h * z + 0.5), 16);
    if (mine && v->shown && v->cur) {
        int lw = (v->cw + k - 1) / k, lh = (v->ch + k - 1) / k;
        wlwin_blit_px(w, u.px + (u.pw - lw) / 2, u.py + (u.ph - lh) / 2, v->cur, v->cw, v->ch, v->cw, u.px, u.py, u.pw, u.ph);
    } else {
        if (!pv->scaled || pv->sw > aw || pv->sh > ah || (pv->sw < aw && pv->sh < ah && pv->sw < pv->img.w * 8) || pv->scale_k != k)
            preview_scale(pv, aw, ah, k);
        if (pv->scaled) {
            int lw = (pv->sw + k - 1) / k, lh = (pv->sh + k - 1) / k;
            wlwin_blit_px(w, u.px + (u.pw - lw) / 2, u.py + (u.ph - lh) / 2, pv->scaled, pv->sw, pv->sh, pv->sw, u.px, u.py, u.pw, u.ph);
        }
    }
    paint_transport(w, a, x0, pw, u.play, u.bar, u.time_y, mine, pv->vdur);
    if (mine && v->err[0] && !a->snd_playing)
        wlwin_text(w, x0 + 14, u.hint_y, v->err, 1, COL_ERR, pw - 28);
    else
        wlwin_text(w, x0 + 14, u.hint_y, tr("Click the picture or Ctrl+P to play, click the bar to seek, Enter opens the viewer"), 1, COL_DIM, pw - 28);
}

/* Where the Markdown page of the preview pane starts: page position = window position - (ox, oy). */
static void md_origin(struct app *a, int idx, int *ox, int *oy)
{
    int x0, pw;
    pane_rect(a, idx, &x0, &pw);
    *ox = x0 + (pw - lm_metrics.scrollbar_width - md_width(a->pv.md)) / 2;
    *oy = list_top() - a->pv.top;
}

/* A press on the page: the caret (a double click: a word, a triple click: a line). */
static void md_press(struct app *a, int idx, int x, int y, uint32_t time_ms)
{
    int ox, oy;
    md_origin(a, idx, &ox, &oy);
    a->pv_clicks = time_ms - a->pv_click_ms < (uint32_t)lm_metrics.double_click_ms ? a->pv_clicks + 1 : 1;
    a->pv_click_ms = time_ms;
    if (a->pv_clicks == 2)
        md_sel_word(a->pv.md, x - ox, y - oy);
    else if (a->pv_clicks >= 3)
        md_sel_line(a->pv.md, x - ox, y - oy);
    else
        md_sel_begin(a->pv.md, x - ox, y - oy);
    a->pv_selecting = a->pv_clicks == 1;
    a->pv_idx = idx;
}

/* Copy the selected text of the page to the clipboard; false when nothing is selected. */
static bool md_copy_selection(struct app *a)
{
    if (a->pv.kind != PV_MARKDOWN || !a->pv.md || !md_sel_active(a->pv.md))
        return false;
    char *t = md_sel_text(a->pv.md);
    if (t && *t)
        wlclip_copy(&a->clip, t);
    free(t);
    return true;
}

/* A click in a preview pane: Play / Pause and the bar of a sound file. */
static void preview_click(struct app *a, int idx, int x, int y, uint32_t time_ms)
{
    struct preview *pv = &a->pv;
    int x0, pw;
    pane_rect(a, idx, &x0, &pw);
    int total, view, pos, body_h = a->win.bh - list_top() - bottom_h(a);
    if (pv_scrolls(a, body_h, &total, &view, &pos) && x >= x0 + pw - lm_metrics.scrollbar_width && y >= list_top()) {     /* the scroll bar */
        int ty, th;
        pv_thumb(body_h, total, view, pos, &ty, &th);
        ty += list_top();
        int maxtop = LM_MAX(total - view, 0);
        if (y >= ty && y < ty + th) {
            a->pv_sb_drag = true;
            a->pv_sb_grab = y - ty;
        } else {
            pv->top = LM_CLAMP(pv->top + (y < ty ? -1 : 1) * LM_MAX(view - (pv->kind == PV_MARKDOWN ? 44 : 1), 1), 0, maxtop);
        }
        a->win.redraw = true;
        return;
    }
    if (pv->kind == PV_MARKDOWN && pv->md && y >= list_top() && x < x0 + pw - lm_metrics.scrollbar_width) {
        md_press(a, idx, x, y, time_ms);
        a->win.redraw = true;
        return;
    }
    if (pv->kind == PV_TABLE && pv->tabrows && pv->top == 0 && y >= list_top() + 2 && y < list_top() + 2 + LM_FONT_H && x < x0 + pw - lm_metrics.scrollbar_width) {
        db_switch_to(a, db_tab_at(pv, x - (x0 + 8), NULL, NULL));                  /* a name in the strip of tables */
        return;
    }
    if (pv->kind == PV_JSON && y >= list_top() + 2 && x < x0 + pw - lm_metrics.scrollbar_width) {        /* a row of the tree opens or closes */
        json_toggle(pv, pv->top + (y - list_top() - 2) / LM_FONT_H);
        a->win.redraw = true;
        return;
    }
    if (pv->kind == PV_VIDEO && pv->loaded) {                                  /* Play / Pause, the bar, or the picture itself */
        struct vid_ui vu;
        vid_layout(x0, pw, list_top(), a->win.bh - list_top() - bottom_h(a), &vu);
        if (x >= vu.play.x && x < vu.play.x + vu.play.w && y >= vu.play.y && y < vu.play.y + vu.play.h) {
            snd_toggle(a);
        } else if (x >= vu.bar.x - 4 && x < vu.bar.x + vu.bar.w + 4 && y >= vu.bar.y - 8 && y < vu.bar.y + vu.bar.h + 8 && pv->vdur) {
            double f = LM_CLAMP((double)(x - vu.bar.x) / vu.bar.w, 0.0, 1.0);
            snd_seek(a, (uint64_t)(f * (double)pv->vdur));
        } else if (x >= vu.px && x < vu.px + vu.pw && y >= vu.py && y < vu.py + vu.ph) {
            snd_toggle(a);
        }
        return;
    }
    if (pv->kind != PV_AUDIO || !pv->loaded)
        return;
    struct snd_ui u;
    snd_layout(x0, pw, list_top(), a->win.bh - list_top() - bottom_h(a), &u);
    if (x >= u.play.x && x < u.play.x + u.play.w && y >= u.play.y && y < u.play.y + u.play.h) {
        snd_toggle(a);
    } else if (x >= u.cover_x && x < u.cover_x + u.side && y >= u.cover_y && y < u.cover_y + u.side) {      /* the cover: like a video's picture */
        snd_toggle(a);
    } else if (x >= u.bar.x - 4 && x < u.bar.x + u.bar.w + 4 && y >= u.bar.y - 8 && y < u.bar.y + u.bar.h + 8 && pv->ai.duration_ms) {
        double f = LM_CLAMP((double)(x - u.bar.x) / u.bar.w, 0.0, 1.0);
        snd_seek(a, (uint64_t)(f * (double)pv->ai.duration_ms));
    }
}

static void pv_header(struct wlwin *w, struct app *a, int x0, int pw, int list_y)
{
    struct preview *pv = &a->pv;
    wlwin_fill(w, x0, head_top(), pw, HEAD_H, COL_BG);
    char head[NAME_MAX + 200];
    if (pv->kind != PV_NONE && pv->loaded)
        snprintf(head, sizeof(head), "%s  -  %s", pv->title, pv->info);
    else
        snprintf(head, sizeof(head), tr("Preview"));
    wlwin_text(w, x0 + 8, head_top() + 3, head, 1, COL_DIM, pw - 16);
    wlwin_fill(w, x0, list_y - 1, pw, 1, COL_BAR);
}

/* ---- the Places sidebar ------------------------------------------------------------------------------------------------- */

static struct fplace g_places[PLACES_MAX];
static int g_nplaces;

static struct fplace *place_add(int kind, const char *label, const char *path)
{
    if (g_nplaces >= PLACES_MAX)
        return NULL;
    struct fplace *p = &g_places[g_nplaces++];
    memset(p, 0, sizeof(*p));
    p->kind = kind;
    snprintf(p->label, sizeof(p->label), "%.63s", label);
    snprintf(p->path, sizeof(p->path), "%s", path);
    return p;
}

static struct fplaces_prefs g_prefs;                                    /* what the user added and took out (places.conf), as last read */

static bool prefs_path(char *out, size_t n)
{
    const char *xc = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    int w = xc && *xc ? snprintf(out, n, "%s/mellagui/places.conf", xc) : h && *h ? snprintf(out, n, "%s/.config/mellagui/places.conf", h) : -1;
    return w > 0 && (size_t)w < n;
}

static void prefs_read(void)
{
    char file[PATH_MAX];
    if (prefs_path(file, sizeof(file)))
        fplaces_prefs_load(file, &g_prefs);
}

/* A place of the list's own: left out when the user took it out. */
static void place_own(const struct fplace *p)
{
    if (!fplaces_prefs_hidden(&g_prefs, p->path) && g_nplaces < PLACES_MAX)
        g_places[g_nplaces++] = *p;
}

static void place_listed(int kind, const char *label, const char *path)
{
    if (!fplaces_prefs_hidden(&g_prefs, path))
        place_add(kind, label, path);
}

/* A heading that got nothing under it goes again. */
static void place_heading_done(int at)
{
    if (g_nplaces == at + 1)
        g_nplaces = at;
}

/* Makes the list again; true when something that shows has changed. */
static bool places_refresh(struct app *a)
{
    static uint64_t last;
    static struct fplace found[16];
    g_nplaces = 0;
    prefs_read();
    const char *h = getenv("HOME"), *xc = getenv("XDG_CONFIG_HOME");
    char home[PATH_MAX], conf[PATH_MAX + 16], trash[PATH_MAX];
    normalize(h && *h ? h : "/", home, sizeof(home));
    if (xc && *xc)
        snprintf(conf, sizeof(conf), "%s", xc);
    else
        snprintf(conf, sizeof(conf), "%s/.config", home);
    int head = g_nplaces;
    place_add(FP_HEAD, tr("Places"), "");
    place_listed(FP_HOME, tr("Home"), home);
    int n = fplaces_user_dirs(home, conf, found, 16);
    for (int i = 0; i < n; i++)
        place_own(&found[i]);
    if (trash_files_dir(trash, sizeof(trash)))
        place_listed(FP_TRASH, tr("Trash"), trash);
    for (int i = 0; i < g_prefs.nadd; i++) {                            /* the user's own */
        const char *path = g_prefs.add[i], *base = strrchr(path, '/');
        size_t len = strlen(path);
        while (base && !base[1] && base > path) {                       /* a trailing slash: the name before it */
            len = (size_t)(base - path);
            do
                base--;
            while (base > path && *base != '/');
        }
        char label[64];
        if (!strcmp(path, "/"))
            snprintf(label, sizeof(label), "/");
        else
            snprintf(label, sizeof(label), "%.*s", (int)LM_MIN(len - (size_t)(base ? base + 1 - path : 0), sizeof(label) - 1), base ? base + 1 : path);
        place_add(FP_USER, label, path);
    }
    place_heading_done(head);
    head = g_nplaces;
    place_add(FP_HEAD, tr("MellaGUI"), "");                                 /* the folders the programs fill */
    n = fplaces_app_dirs(home, found, 16);
    for (int i = 0; i < n; i++)
        place_own(&found[i]);
    place_heading_done(head);
    const char *mounts = getenv("MELLAGUI_FILES_MOUNTS");
    head = g_nplaces;
    place_add(FP_HEAD, tr("Devices"), "");
    n = fplaces_disks(mounts && *mounts ? mounts : "/proc/self/mounts", found, 16);
    for (int i = 0; i < n; i++)
        place_own(&found[i]);
    place_heading_done(head);
    head = g_nplaces;
    place_add(FP_HEAD, tr("Network"), "");
    place_listed(FP_NETWORK, tr("Network"), NET_PREFIX);
    net_load();
    for (int i = 0; i < g_nnet; i++) {
        if (!g_net[i].saved)
            continue;
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s%.255s", g_net[i].c.sftp ? SFTP_PREFIX : NET_PREFIX, g_net[i].c.name);
        place_listed(FP_SERVER, g_net[i].c.name, path);
    }
    place_heading_done(head);
    a->places_ms = lm_mono_ms();
    uint64_t sum = 1469598103934665603ull;
    for (int i = 0; i < g_nplaces; i++) {
        const struct fplace *p = &g_places[i];
        for (const char *c = p->path; *c; c++)
            sum = (sum ^ (unsigned char)*c) * 1099511628211ull;
        for (const char *c = p->label; *c; c++)
            sum = (sum ^ (unsigned char)*c) * 1099511628211ull;
        sum = (sum ^ (uint64_t)(p->total ? (p->total - p->avail) * 200 / p->total : 0)) * 1099511628211ull;
    }
    bool changed = sum != last;
    last = sum;
    return changed;
}

static int place_h(const struct fplace *p)
{
    return p->kind == FP_HEAD ? 22 : p->kind == FP_DISK ? 30 : 22;
}

static int places_height(void)
{
    int h = 8;
    for (int i = 0; i < g_nplaces; i++)
        h += place_h(&g_places[i]);
    return h;
}

static int places_max_top(const struct app *a)
{
    return LM_MAX(places_height() - (side_bottom(a) - TOOL_H), 0);
}

/* Where place i is; false when it is scrolled out of the sidebar (wholly or in part). */
static bool place_rect(const struct app *a, int i, struct lm_rect *r)
{
    if (!places_w(a))
        return false;
    int y = TOOL_H + 4 - LM_MIN(a->places_top, places_max_top(a));
    for (int k = 0; k < i; k++)
        y += place_h(&g_places[k]);
    *r = (struct lm_rect){ .x = RAILS_W + 4, .y = y, .w = PLACES_W - 8, .h = place_h(&g_places[i]) };
    return y >= TOOL_H && y + r->h <= side_bottom(a);
}

static int place_at(const struct app *a, int x, int y)
{
    for (int i = 0; places_w(a) && i < g_nplaces; i++) {
        struct lm_rect r;
        if (g_places[i].kind != FP_HEAD && place_rect(a, i, &r) && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h)
            return i;
    }
    return -1;
}

static bool place_is_here(const struct app *a, const struct fplace *p)
{
    const char *c = a->pane[a->act].cwd;
    if (p->kind == FP_HEAD)
        return false;
    if (p->kind == FP_TRASH)
        return in_trash(c);
    return !strcmp(c, p->path);
}

static void press_place(struct app *a, int i)
{
    if (i < 0 || i >= g_nplaces)
        return;
    const struct fplace *p = &g_places[i];
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s", p->path);                        /* (going there may make the list again) */
    if (p->kind == FP_TRASH)
        go_trash(a);
    else if (p->kind == FP_NETWORK)
        go_network(a);
    else if (p->kind != FP_HEAD)
        go_to(a, cur(a), path, NULL);
    a->win.redraw = true;
}

/* Adds a folder to the sidebar, takes a place out of it, or brings back what was taken out; says what happened. */
static void places_change(struct app *a, enum place_change what, const char *path)
{
    char file[PATH_MAX], shown[PATH_MAX];
    if (!prefs_path(file, sizeof(file))) {
        msg(a, tr("There is no place to keep this (HOME is not set)"));
        return;
    }
    snprintf(shown, sizeof(shown), "%s", path);                         /* (`path` may point into the list that is made again) */
    places_refresh(a);
    if (what == PC_ADD)
        for (int i = 0; i < g_nplaces; i++)
            if (g_places[i].kind != FP_HEAD && !strcmp(g_places[i].path, shown)) {
                msg(a, tr("%s is in Places already"), g_places[i].label);
                return;
            }
    enum fplaces_result r = FPL_OK;
    if (what == PC_ADD)
        r = fplaces_prefs_add(&g_prefs, shown);
    else if (what == PC_REMOVE)
        r = fplaces_prefs_remove(&g_prefs, shown);
    else
        fplaces_prefs_restore(&g_prefs);
    if (r == FPL_FULL)
        msg(a, tr("Places is full: take something out first"));
    else if (r == FPL_BAD)
        msg(a, tr("That cannot be a place"));
    else if (fplaces_prefs_save(file, &g_prefs) < 0)
        msg(a, tr("Cannot write %s: %s"), file, strerror(errno));
    else if (what == PC_ADD)
        msg(a, tr("Added to Places: %s (a right click there takes it out)"), shown);
    else if (what == PC_REMOVE)
        msg(a, tr("Taken out of Places: %s"), shown);
    else
        msg(a, tr("What was taken out of Places is back"));
    places_refresh(a);
    a->win.redraw = true;
}

/* Is (x, y) in the sidebar? */
static bool in_places(const struct app *a, int x, int y)
{
    return places_w(a) && x >= RAILS_W && x < body_x(a) && y >= TOOL_H && y < side_bottom(a);
}

/* The sidebar's right-click menu: for a place, or for its empty part. */
static void places_menu(struct app *a, int x, int y)
{
    prefs_read();
    int i = place_at(a, x, y);
    const char *back = g_prefs.nhide ? tr("Show removed places") : tr("~Show removed places");
    char entries[200];
    if (i >= 0) {
        snprintf(a->menu_place, sizeof(a->menu_place), "%s", g_places[i].path);
        a->menu_kind = 4;
        bool pluggable = g_places[i].kind == FP_DISK && (!strncmp(g_places[i].path, "/media/", 7) || !strncmp(g_places[i].path, "/run/media/", 11));
        snprintf(entries, sizeof(entries), tr("Open\nRemove from Places\nAdd this folder to Places\n%s\nOpen in new tab%s"), back, pluggable ? tr("\nSafely remove") : "");
    } else {
        a->menu_kind = 5;
        snprintf(entries, sizeof(entries), tr("Add this folder to Places\n%s"), back);
    }
    wlwin_menu(&a->win, entries);
    a->win.redraw = true;
}

/* Takes a USB drive out safely (mellagui-status does it and tells how it went); the panes leave it first. */
static void place_eject(struct app *a, const char *dir)
{
    char mount[PATH_MAX], prog[PATH_MAX];
    snprintf(mount, sizeof(mount), "%s", dir);
    size_t n = strlen(mount);
    const char *home = getenv("HOME");
    for (int i = 0; i < 2; i++) {
        struct pane *p = &a->pane[i];
        if (!strncmp(p->cwd, mount, n) && (!p->cwd[n] || p->cwd[n] == '/'))
            go_to(a, p, home && *home ? home : "/", NULL);
    }
    sibling("mellagui-status", prog, sizeof(prog));
    const char *argv[] = { prog, "--eject", mount, NULL };
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) {
            setsid();
            signal(SIGCHLD, SIG_DFL);
            execvp(argv[0], (char *const *)argv);
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
}

static void places_menu_do(struct app *a, int kind, int index)
{
    if (kind == 5)
        index += 2;
    if (index == 0) {
        for (int i = 0; i < g_nplaces; i++)
            if (g_places[i].kind != FP_HEAD && !strcmp(g_places[i].path, a->menu_place)) {
                press_place(a, i);
                break;
            }
    } else if (index == 1) {
        places_change(a, PC_REMOVE, a->menu_place);
    } else if (index == 2) {
        places_change(a, PC_ADD, cur(a)->cwd);
    } else if (index == 3) {
        places_change(a, PC_RESTORE, "");
    } else if (index == 5) {
        place_eject(a, a->menu_place);
    } else {
        tab_behind(a, a->menu_place);
    }
}

static void paint_places(struct wlwin *w, struct app *a)
{
    int pw = places_w(a);
    if (!pw)
        return;
    if (!g_nplaces || lm_mono_ms() - a->places_ms > 3000)
        places_refresh(a);
    a->places_top = LM_CLAMP(a->places_top, 0, places_max_top(a));
    wlwin_fill(w, RAILS_W, TOOL_H, pw, side_bottom(a) - TOOL_H, COL_BAR);
    wlwin_fill(w, RAILS_W + pw - 1, TOOL_H, 1, side_bottom(a) - TOOL_H, COL_BTN);
    if (a->drop_places) {                                               /* folders are dragged over it: let go and they are places */
        int h = side_bottom(a) - TOOL_H;
        wlwin_fill(w, RAILS_W, TOOL_H, pw - 1, 2, lm_theme.accent);
        wlwin_fill(w, RAILS_W, TOOL_H + h - 2, pw - 1, 2, lm_theme.accent);
        wlwin_fill(w, RAILS_W, TOOL_H, 2, h, lm_theme.accent);
        wlwin_fill(w, RAILS_W + pw - 3, TOOL_H, 2, h, lm_theme.accent);
    }
    for (int i = 0; i < g_nplaces; i++) {
        const struct fplace *p = &g_places[i];
        struct lm_rect r;
        if (!place_rect(a, i, &r))
            continue;
        if (p->kind == FP_HEAD) {
            wlwin_text(w, r.x + 4, r.y + 5, p->label, 1, COL_DIM, r.w - 8);
            continue;
        }
        bool here = place_is_here(a, p), hot = a->hover == 300 + i;
        uint32_t bg = here ? COL_SEL : hot ? lm_mix_rgb(COL_BAR, COL_SEL, 0.45) : COL_BAR;
        if (here || hot)
            wlwin_round_fill(w, r.x, r.y, r.w, r.h - 1, 6, bg);
        int cx = r.x + 13, cy = r.y + 11;
        uint32_t ink = here ? lm_theme.text_bright : COL_DIR;
        if (p->kind == FP_HOME) {
            wlrail_ic_home(w, cx, cy, ink, bg);
        } else if (p->kind == FP_TRASH) {
            wlrail_ic_trash(w, cx, cy, ink, bg);
        } else if (p->kind == FP_NETWORK || p->kind == FP_SERVER) {
            wlrail_ic_net(w, cx, cy, ink, bg);
        } else if (p->kind == FP_CAMERA) {
            wlrail_ic_camera(w, cx, cy, ink, bg);
        } else if (p->kind == FP_CCTV) {
            wlrail_ic_eye(w, cx, cy, ink, bg);
        } else if (p->kind == FP_DISK) {
            wlwin_round_fill(w, cx - 7, cy - 4, 14, 9, 2, ink);
            wlwin_fill(w, cx + 2, cy + 1, 3, 2, bg);
        } else {                                                        /* a folder */
            wlwin_round_fill(w, cx - 7, cy - 6, 7, 5, 2, ink);
            wlwin_round_fill(w, cx - 7, cy - 4, 15, 10, 2, ink);
        }
        wlwin_text(w, r.x + 28, r.y + 3, p->label, 1, here ? lm_theme.text_bright : COL_FG, r.w - 32);
        if (p->kind == FP_DISK && p->total > 0) {                       /* how full it is */
            int bw = r.w - 34, used = (int)((double)(p->total - p->avail) / (double)p->total * bw);
            wlwin_fill(w, r.x + 28, r.y + 22, bw, 3, COL_BTN);
            wlwin_fill(w, r.x + 28, r.y + 22, LM_CLAMP(used, 1, bw), 3, p->avail * 10 < p->total ? COL_ERR : COL_DIR);
        }
    }
}

/* ---- the navigation bar -------------------------------------------------------------------------------------------------- */

#define CRUMB_MAX 24
/* ---- the terminal under the panes ------------------------------------------------------------------------------------------ */

/* Do the keys go to the shell now? (A question, a name being typed or the help take them back.) */
static bool term_keys(const struct app *a)
{
    return term_h(a) && a->term_focus && a->prompt == P_NONE && !a->help && !card_on(a) && tp_running(a->tp);
}

/* The folder the terminal goes to: the active pane's, when it is on this computer. */
static const char *term_dir(const struct app *a)
{
    const char *d = a->pane[a->act].cwd;
    return a->dual && !is_net(d) ? d : NULL;
}

static void term_hide(struct app *a)
{
    a->term_on = a->term_focus = a->term_resize = false;
    a->win.redraw = true;
}

static void term_show(struct app *a, bool focus)
{
    if (!g_nav || !a->dual) {
        msg(a, tr("The terminal panel comes with the rail layout"));
        return;
    }
    if (!a->tp && !(a->tp = tp_new())) {
        msg(a, tr("Out of memory"));
        return;
    }
    if (a->term_zoom)
        tp_set_zoom(a->tp, a->term_zoom);
    a->term_on = true;
    const char *dir = term_dir(a), *home = getenv("HOME");
    tp_place(a->tp, body_x(a), term_y(a) + 0, a->win.bw - body_x(a), term_h(a));
    if (!tp_start(a->tp, dir ? dir : home)) {
        term_hide(a);
        msg(a, tr("Cannot start a shell: %s"), strerror(errno));
        return;
    }
    a->term_focus = focus;
    if (focus)
        a->find_focus = false;
    a->win.redraw = true;
}

static void term_toggle(struct app *a)
{
    if (a->term_on)
        term_hide(a);
    else
        term_show(a, true);
}

static void term_zoom_step(struct app *a, int step)
{
    int z = step ? tp_zoom(a->tp) + 10 * step : 100;
    tp_set_zoom(a->tp, z);
    a->term_zoom = tp_zoom(a->tp) == 100 ? 0 : tp_zoom(a->tp);
    msg(a, tr("Terminal text %d %%"), tp_zoom(a->tp));
}

static void term_copy(struct app *a)
{
    char *s = tp_selection(a->tp);
    if (s && *s)
        wlclip_copy(&a->clip, s);
    free(s);
}

static void term_paste_clip(struct app *a)
{
    size_t len = 0;
    char *s = wlclip_paste(&a->clip, &len);
    if (s)
        tp_paste(a->tp, s, len);
    free(s);
}

/* A key while the terminal has the keyboard. */
static void term_key_press(struct app *a, uint32_t code)
{
    uint32_t mods = a->win.mods;
    bool shift = mods & LM_MOD_SHIFT, ctrl = mods & LM_MOD_CTRL, alt = mods & LM_MOD_ALT;
    if (ctrl && shift && code == KEY_C)
        term_copy(a);
    else if ((ctrl && shift && code == KEY_V) || (shift && code == KEY_INSERT))
        term_paste_clip(a);
    else if (ctrl && !alt && (code == KEY_EQUAL || code == KEY_KPPLUS))
        term_zoom_step(a, 1);
    else if (ctrl && !alt && (code == KEY_MINUS || code == KEY_KPMINUS))
        term_zoom_step(a, -1);
    else if (ctrl && !alt && (code == KEY_0 || code == KEY_KP0))
        term_zoom_step(a, 0);
    else
        tp_key(a->tp, code, mods);
    a->win.redraw = true;
}

/* A button over the panel. True: it was ours. */
static bool term_button(struct app *a, uint32_t button, bool down)
{
    if (a->term_resize && button == 272 && !down) {
        a->term_resize = false;
        return true;
    }
    if (a->tp && tp_dragging(a->tp) && button == 272 && !down) {
        char *s = tp_release(a->tp);
        if (s && *s)
            wlclip_copy(&a->clip, s);                                   /* (as in mellagui-term: selected is copied) */
        free(s);
        a->win.redraw = true;
        return true;
    }
    if (!term_h(a) || !down || a->help || card_on(a))
        return false;
    int x = (int)a->px, y = (int)a->py, h = tp_hit(a->tp, x, y);
    if (h == TP_OUT) {
        a->term_focus = false;                                          /* a press elsewhere takes the keyboard back */
        a->win.redraw = true;
        return false;
    }
    a->find_focus = false;
    if (button == 272 && h == TP_CLOSE) {
        term_hide(a);
    } else if (button == 272 && h == TP_TITLE) {
        a->term_focus = a->term_resize = true;
        a->term_grab = y - term_y(a);
        a->term_want_h = term_h(a);
    } else if (button == 272) {
        a->term_focus = true;
        tp_press(a->tp, x, y);
    } else if (button == 274 && h == TP_GRID) {
        a->term_focus = true;
        term_paste_clip(a);
    } else if (button == 273) {
        a->term_focus = true;
        a->menu_kind = 6;
        wlwin_menu(&a->win, tp_has_selection(a->tp) ? tr("Copy\nPaste\nOpen a terminal window here\nHide the terminal") : tr("~Copy\nPaste\nOpen a terminal window here\nHide the terminal"));
    }
    a->win.redraw = true;
    return true;
}

static void term_menu_do(struct app *a, int index)
{
    if (index == 0)
        term_copy(a);
    else if (index == 1)
        term_paste_clip(a);
    else if (index == 2)
        start_terminal(a);
    else
        term_hide(a);
}

static void term_pointer_moved(struct app *a)
{
    if (a->term_resize) {
        a->term_want_h = a->win.bh - (bottom_h(a) - term_h(a) - fkeys_h(a)) - ((int)a->py - a->term_grab);
        a->term_want_h = LM_MAX(a->term_want_h, TERM_MIN_H);
        a->win.redraw = true;
    } else if (a->tp && tp_dragging(a->tp)) {
        tp_motion(a->tp, (int)a->px, (int)a->py);
        a->win.redraw = true;
    }
}

enum { H_BACK = 200, H_FWD, H_PLACES, H_SPLIT, H_FIELD, H_VIEW, H_TERM, H_SEARCH, H_CRUMB = 210 };

struct crumb {
    char label[64];
    char path[PATH_MAX];
    int x, w;
};

struct navbar {
    struct lm_rect back, fwd, field, view, places, split, term, search;
    struct crumb c[CRUMB_MAX];
    int n, first;                       /* crumbs [first, n) are shown; with first > 0 a ".." before them leads to c[first - 1] */
    int more_x, more_w;
};

static void crumb_add(struct navbar *nb, const char *label, size_t ll, const char *path)
{
    if (nb->n == CRUMB_MAX) {                                           /* a very deep path: the oldest steps go */
        memmove(nb->c, nb->c + 1, (CRUMB_MAX - 1) * sizeof(nb->c[0]));
        nb->n--;
    }
    struct crumb *c = &nb->c[nb->n++];
    snprintf(c->label, sizeof(c->label), "%.*s", (int)LM_MIN(ll, sizeof(c->label) - 1), label);
    snprintf(c->path, sizeof(c->path), "%s", path);
}

/* The path of a folder as steps: Home or / (Trash, Network), then one per folder. */
static void crumbs_of(const char *dir, struct navbar *nb)
{
    nb->n = 0;
    const char *h = getenv("HOME");
    char home[PATH_MAX], trash[PATH_MAX], path[PATH_MAX];
    normalize(h && *h ? h : "/", home, sizeof(home));
    size_t at;
    if (is_net(dir)) {
        const char *prefix = !strncmp(dir, SFTP_PREFIX, strlen(SFTP_PREFIX)) ? SFTP_PREFIX : NET_PREFIX;
        crumb_add(nb, tr("Network"), 7, NET_PREFIX);
        at = strlen(prefix);
    } else if (trash_files_dir(trash, sizeof(trash)) && path_inside(dir, trash)) {
        crumb_add(nb, tr("Trash"), 5, trash);
        at = strlen(trash);
    } else if (strcmp(home, "/") && path_inside(dir, home)) {
        crumb_add(nb, tr("Home"), 4, home);
        at = strlen(home);
    } else {
        crumb_add(nb, "/", 1, "/");
        at = 1;
    }
    size_t len = strlen(dir);
    while (at < len) {
        while (dir[at] == '/')
            at++;
        size_t l = strcspn(dir + at, "/");
        if (!l)
            break;
        snprintf(path, sizeof(path), "%.*s", (int)(at + l), dir);
        crumb_add(nb, dir + at, l, path);
        at += l;
    }
}

static void nav_layout(const struct app *a, struct navbar *nb)
{
    crumbs_of(a->pane[a->act].cwd, nb);
    int x = RAILS_W + 6, y = 5, h = NAV_H - 10;
    nb->back = (struct lm_rect){ .x = x, .y = y, .w = h + 4, .h = h };
    x += nb->back.w + 4;
    nb->fwd = (struct lm_rect){ .x = x, .y = y, .w = h + 4, .h = h };
    x += nb->fwd.w + 8;
    int sw = lm_font_text_width(tr("Split")) + 40, pw = lm_font_text_width(tr("Places")) + 40;
    nb->split = (struct lm_rect){ .x = a->win.bw - 6 - sw, .y = y, .w = sw, .h = h };
    nb->places = (struct lm_rect){ .x = nb->split.x - 6 - pw, .y = y, .w = pw, .h = h };
    int vw = lm_font_text_width(tr("Icons")) + 40;
    nb->view = (struct lm_rect){ .x = nb->places.x - 6 - vw, .y = y, .w = vw, .h = h };
    int tw = lm_font_text_width(tr("Terminal")) + 40;
    nb->term = (struct lm_rect){ .x = nb->view.x - 6 - tw, .y = y, .w = tw, .h = h };
    nb->search = (struct lm_rect){ .x = nb->term.x - 6 - (h + 10), .y = y, .w = h + 10, .h = h };
    nb->field = (struct lm_rect){ .x = x, .y = y - 1, .w = LM_MAX(nb->search.x - 8 - x, 40), .h = h + 2 };
    int room = nb->field.w - 16, used = 0, more = lm_font_text_width("..") + 26;
    nb->first = nb->n - 1;
    for (int i = nb->n - 1; i >= 0; i--) {                              /* as many steps as fit, from the end */
        nb->c[i].w = lm_font_text_width(nb->c[i].label) + 12;
        int need = used + nb->c[i].w + (i < nb->n - 1 ? 12 : 0);
        if (i < nb->n - 1 && need + (i > 0 ? more : 0) > room)
            break;
        used = need;
        nb->first = i;
    }
    nb->first = LM_MAX(nb->first, 0);
    int cx = nb->field.x + 6;
    nb->more_x = cx;
    nb->more_w = nb->first > 0 ? more - 12 : 0;
    if (nb->first > 0)
        cx += more;
    for (int i = nb->first; i < nb->n; i++) {
        nb->c[i].x = cx;
        nb->c[i].w = LM_MIN(nb->c[i].w, LM_MAX(nb->field.x + nb->field.w - 6 - cx, 0));
        cx += nb->c[i].w + 12;
    }
}

static bool in_rect(const struct lm_rect *r, int x, int y)
{
    return x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h;
}

static int nav_at(const struct app *a, int x, int y)
{
    static struct navbar nb;                                            /* (large: not on the stack) */
    nav_layout(a, &nb);
    if (in_rect(&nb.back, x, y))
        return H_BACK;
    if (in_rect(&nb.fwd, x, y))
        return H_FWD;
    if (in_rect(&nb.view, x, y))
        return H_VIEW;
    if (in_rect(&nb.term, x, y))
        return H_TERM;
    if (in_rect(&nb.search, x, y))
        return H_SEARCH;
    if (in_rect(&nb.places, x, y))
        return H_PLACES;
    if (in_rect(&nb.split, x, y))
        return H_SPLIT;
    if (!in_rect(&nb.field, x, y))
        return -1;
    if (nb.first > 0 && x >= nb.more_x && x < nb.more_x + nb.more_w)
        return H_CRUMB + nb.first - 1;
    for (int i = nb.first; i < nb.n; i++)
        if (x >= nb.c[i].x && x < nb.c[i].x + nb.c[i].w)
            return H_CRUMB + i;
    return H_FIELD;
}

static void prompt_goto(struct app *a)
{
    const char *c = cur(a)->cwd;
    prompt_start(a, P_GOTO, "");
    snprintf(a->pbuf, sizeof(a->pbuf), "%.*s%s", (int)sizeof(a->pbuf) - 2, c, c[strlen(c) - 1] != '/' ? "/" : "");
    wltext_end(a->pbuf);
}

static void press_nav(struct app *a, int h)
{
    static struct navbar nb;
    if (a->prompt != P_NONE)
        return;
    if (h == H_BACK) {
        history_go(a, -1);
    } else if (h == H_FWD) {
        history_go(a, 1);
    } else if (h == H_VIEW) {
        toggle_view(a);
    } else if (h == H_TERM) {
        term_toggle(a);
    } else if (h == H_SEARCH) {
        if (cur(a)->found)                                              /* (lit while it searches: the same button ends it) */
            search_close(a, a->act);
        else
            search_open(a);
    } else if (h == H_PLACES) {
        toggle_places(a);
    } else if (h == H_SPLIT) {
        toggle_split(a);
    } else if (h == H_FIELD) {
        prompt_goto(a);
    } else if (h >= H_CRUMB) {
        nav_layout(a, &nb);
        int i = h - H_CRUMB;
        if (i < nb.n) {
            char from[NAME_MAX + 1];
            child_towards(nb.c[i].path, cur(a)->cwd, from, sizeof(from));
            if (cur(a)->found || strcmp(nb.c[i].path, cur(a)->cwd))
                go_to(a, cur(a), nb.c[i].path, from[0] ? from : NULL);
        }
    }
    a->win.redraw = true;
}

static void nav_drop(struct wlwin *w, const struct lm_rect *r, bool hot, bool dim, uint32_t base, uint32_t lite)
{
    uint32_t c = dim ? lm_mix_rgb(base, COL_BAR, 0.6) : hot ? lite : base;
    wlwin_drop(w, r->x, r->y, r->w, r->h, lm_button_radius(r->h / 2), c);
}

/* A small angle: dir -1 points left, +1 right. */
static void chevron(struct wlwin *w, int cx, int cy, int dir, uint32_t col)
{
    wlrail_line(w, cx - 2 * dir, cy - 4, cx + 2 * dir, cy, 2, col);
    wlrail_line(w, cx + 2 * dir, cy, cx - 2 * dir, cy + 4, 2, col);
}

/* A magnifying glass around (x, y), on a ground of colour bg. */
static void magnifier(struct wlwin *w, int x, int y, uint32_t col, uint32_t bg)
{
    wlwin_round_fill(w, x - 5, y - 5, 11, 11, 5, col);
    wlwin_round_fill(w, x - 3, y - 3, 7, 7, 3, bg);
    wlrail_line(w, x + 4, y + 4, x + 8, y + 8, 2, col);
}

static void paint_nav(struct wlwin *w, struct app *a)
{
    if (!g_nav || !a->dual)
        return;
    static struct navbar nb;
    nav_layout(a, &nb);
    const struct history *h = &a->hist[a->act];
    wlwin_fill(w, RAILS_W, 0, w->bw - RAILS_W, NAV_H, COL_BAR);
    bool can_back = h->pos > 0, can_fwd = h->pos + 1 < h->n;
    nav_drop(w, &nb.back, a->hover == H_BACK && can_back, !can_back, lm_theme.btn_blue, lm_theme.btn_blue_lit);
    nav_drop(w, &nb.fwd, a->hover == H_FWD && can_fwd, !can_fwd, lm_theme.btn_blue, lm_theme.btn_blue_lit);
    chevron(w, nb.back.x + nb.back.w / 2, nb.back.y + nb.back.h / 2, -1, can_back ? lm_theme.on_colour : COL_DIM);
    chevron(w, nb.fwd.x + nb.fwd.w / 2, nb.fwd.y + nb.fwd.h / 2, 1, can_fwd ? lm_theme.on_colour : COL_DIM);

    wlwin_round_fill(w, nb.field.x, nb.field.y, nb.field.w, nb.field.h, 8, COL_BG);
    int ty = nb.field.y + (nb.field.h - LM_FONT_H) / 2;
    if (nb.first > 0) {
        bool hot = a->hover == H_CRUMB + nb.first - 1;
        wlwin_text(w, nb.more_x + 6, ty, "..", 1, hot ? lm_theme.text_bright : COL_DIM, 0);
        chevron(w, nb.more_x + nb.more_w + 6, nb.field.y + nb.field.h / 2, 1, COL_DIM);
    }
    for (int i = nb.first; i < nb.n; i++) {
        const struct crumb *c = &nb.c[i];
        if (a->hover == H_CRUMB + i)
            wlwin_round_fill(w, c->x, nb.field.y + 2, c->w, nb.field.h - 4, 6, COL_SEL);
        wlwin_text(w, c->x + 6, ty, c->label, 1, i == nb.n - 1 || a->hover == H_CRUMB + i ? lm_theme.text_bright : COL_FG, c->w - 8);
        if (i < nb.n - 1)
            chevron(w, c->x + c->w + 6, nb.field.y + nb.field.h / 2, 1, COL_DIM);
    }

    bool sidebar = places_w(a) > 0;
    nav_drop(w, &nb.places, a->hover == H_PLACES, false, sidebar ? lm_theme.btn_slate_lit : lm_theme.btn_slate, lm_theme.btn_slate_lit);
    nav_drop(w, &nb.split, a->hover == H_SPLIT, false, a->one ? lm_theme.btn_deep_teal : lm_theme.btn_deep_teal_lit, lm_theme.btn_deep_teal_lit);
    int cy = nb.places.y + nb.places.h / 2;
    wlrail_box(w, nb.places.x + 10, cy - 6, 16, 12, lm_theme.on_colour);
    wlwin_fill(w, nb.places.x + 15, cy - 6, 2, 12, lm_theme.on_colour);
    wlwin_text(w, nb.places.x + 31, nb.places.y + (nb.places.h - LM_FONT_H) / 2, tr("Places"), 1, lm_theme.on_colour, 0);
    wlrail_box(w, nb.split.x + 10, cy - 6, 16, 12, lm_theme.on_colour);
    wlwin_fill(w, nb.split.x + 17, cy - 6, 2, 12, lm_theme.on_colour);
    wlwin_text(w, nb.split.x + 31, nb.split.y + (nb.split.h - LM_FONT_H) / 2, tr("Split"), 1, lm_theme.on_colour, 0);
    bool icons = a->pane[a->act].view == VIEW_ICONS;
    nav_drop(w, &nb.view, a->hover == H_VIEW, false, icons ? lm_theme.btn_purple_lit : lm_theme.btn_purple, lm_theme.btn_purple_lit);
    for (int i = 0; i < 4; i++)                                         /* four small squares */
        wlwin_fill(w, nb.view.x + 11 + (i % 2) * 8, cy - 6 + (i / 2) * 7, 6, 5, lm_theme.on_colour);
    wlwin_text(w, nb.view.x + 31, nb.view.y + (nb.view.h - LM_FONT_H) / 2, tr("Icons"), 1, lm_theme.on_colour, 0);
    nav_drop(w, &nb.term, a->hover == H_TERM, false, a->term_on ? lm_theme.btn_teal_lit : lm_theme.btn_teal, lm_theme.btn_teal_lit);
    wlrail_box(w, nb.term.x + 10, cy - 6, 16, 12, lm_theme.on_colour);
    chevron(w, nb.term.x + 15, cy - 1, 1, lm_theme.on_colour);
    wlwin_fill(w, nb.term.x + 19, cy + 2, 4, 2, lm_theme.on_colour);
    wlwin_text(w, nb.term.x + 31, nb.term.y + (nb.term.h - LM_FONT_H) / 2, tr("Terminal"), 1, lm_theme.on_colour, 0);
    bool looking = a->pane[a->act].found != NULL;
    uint32_t sc = looking ? lm_theme.btn_blue_lit : lm_theme.btn_blue;
    nav_drop(w, &nb.search, a->hover == H_SEARCH, false, sc, lm_theme.btn_blue_lit);
    magnifier(w, nb.search.x + nb.search.w / 2 - 1, cy - 1, lm_theme.on_colour, a->hover == H_SEARCH ? lm_theme.btn_blue_lit : sc);
}

/* For the tests: where the bar's buttons, the path's steps and the places are. */
static void nav_dump(FILE *f, const struct app *a)
{
    if (!g_nav || !a->dual)
        return;
    static struct navbar nb;
    nav_layout(a, &nb);
    const struct history *h = &a->hist[a->act];
    fprintf(f, "nav places=%d one=%d act=%d back=%d fwd=%d\n", places_w(a), a->one ? 1 : 0, a->act, h->pos, h->n - 1 - h->pos);
    fprintf(f, "cwd %s\n", a->pane[a->act].cwd);
    const struct { const char *name; const struct lm_rect *r; } b[] = { { "back", &nb.back }, { "fwd", &nb.fwd }, { "view", &nb.view }, { "places", &nb.places },
                                                                       { "split", &nb.split }, { "field", &nb.field }, { "terminal", &nb.term }, { "search", &nb.search } };
    for (int i = 0; i < 8; i++)
        fprintf(f, "rect %s %d %d %d %d\n", b[i].name, b[i].r->x, b[i].r->y, b[i].r->w, b[i].r->h);
    for (int i = nb.first; i < nb.n; i++)
        fprintf(f, "crumb %d %d %d %d %s\n", nb.c[i].x, nb.field.y, nb.c[i].w, nb.field.h, nb.c[i].path);
    for (int i = 0; places_w(a) && i < g_nplaces; i++) {
        struct lm_rect r;
        if (g_places[i].kind != FP_HEAD && place_rect(a, i, &r))
            fprintf(f, "place %d %d %d %d %d %s\n", g_places[i].kind, r.x, r.y, r.w, r.h, g_places[i].path);
    }
}

/* ---- the line of a search ------------------------------------------------------------------------------------------------ */

#define FIND_TEXT_X 26                  /* the text of the field, past the magnifier */

struct findbar {
    struct lm_rect field, contents, home, close;
    bool narrow;
};

static void find_layout(const struct app *a, int i, struct findbar *fb)
{
    int x0, pw;
    pane_rect(a, i, &x0, &pw);
    int y = TOOL_H + g_tabs_h + 3, h = FIND_H - 6;
    fb->narrow = pw < 330;
    int hw = lm_font_text_width(fb->narrow ? "~" : tr("Home")) + 16, cw = lm_font_text_width(fb->narrow ? tr("Txt") : tr("Contents")) + 16;
    fb->close = (struct lm_rect){ .x = x0 + pw - 5 - h, .y = y, .w = h, .h = h };
    fb->home = (struct lm_rect){ .x = fb->close.x - 4 - hw, .y = y, .w = hw, .h = h };
    fb->contents = (struct lm_rect){ .x = fb->home.x - 4 - cw, .y = y, .w = cw, .h = h };
    fb->field = (struct lm_rect){ .x = x0 + 5, .y = y - 1, .w = LM_MAX(fb->contents.x - 6 - x0 - 5, 30), .h = h + 2 };
}

static void find_button(struct wlwin *w, const struct app *a, const struct lm_rect *r, const char *label, bool on)
{
    bool hot = in_rect(r, (int)a->px, (int)a->py);
    nav_drop(w, r, hot, false, on ? lm_theme.btn_blue_lit : lm_theme.btn_slate, on ? lm_theme.btn_blue_lit : lm_theme.btn_slate_lit);
    wlwin_text(w, r->x + (r->w - lm_font_text_width(label)) / 2, r->y + (r->h - LM_FONT_H) / 2, label, 1, lm_theme.on_colour, 0);
}

/* The strip over column i: the line of the search that pane runs, else empty. */
static void paint_find(struct wlwin *w, struct app *a, int i)
{
    int x0, pw;
    pane_rect(a, i, &x0, &pw);
    wlwin_fill(w, x0, TOOL_H + g_tabs_h, pw, FIND_H, COL_BAR);
    const struct found *f = a->pane[i].found;
    if (!f || pane_is_preview(a, i))
        return;
    struct findbar fb;
    find_layout(a, i, &fb);
    bool focus = a->find_focus && i == a->act && !term_keys(a) && !a->kbd_out && a->prompt == P_NONE && !a->help;
    if (focus)
        wlwin_round_fill(w, fb.field.x - 1, fb.field.y - 1, fb.field.w + 2, fb.field.h + 2, 9, COL_DIR);
    wlwin_round_fill(w, fb.field.x, fb.field.y, fb.field.w, fb.field.h, 8, COL_BG);
    magnifier(w, fb.field.x + 12, fb.field.y + fb.field.h / 2 - 1, COL_DIM, COL_BG);
    int tx = fb.field.x + FIND_TEXT_X, ty = fb.field.y + (fb.field.h - LM_FONT_H) / 2, room = LM_MAX(fb.field.w - FIND_TEXT_X - 6, 1);
    if (!f->query[0] && !focus)
        wlwin_text(w, tx, ty, tr("Search"), 1, COL_DIM, room);
    else
        wltext_paint(w, tx, ty, room, f->query, focus, COL_FG, lm_theme.button_hover, COL_FG);
    find_button(w, a, &fb.contents, fb.narrow ? tr("Txt") : tr("Contents"), f->contents);
    find_button(w, a, &fb.home, fb.narrow ? "~" : tr("Home"), f->home);
    find_button(w, a, &fb.close, "x", false);
}

static int pane_at(const struct app *a, int x);

/* The pane whose search line is at (x, y), -1 for none. */
static int find_pane_at(const struct app *a, int x, int y)
{
    if (!g_find_h || y < TOOL_H + g_tabs_h || y >= head_top() || x < body_x(a))
        return -1;
    int i = pane_at(a, x);
    return a->pane[i].found && !pane_is_preview(a, i) ? i : -1;
}

static void find_press(struct app *a, int x, int y)
{
    int i = find_pane_at(a, x, y);
    if (i < 0)
        return;
    if (i != a->act) {
        a->act = i;
        set_title(a);
    }
    struct found *f = a->pane[i].found;
    struct findbar fb;
    find_layout(a, i, &fb);
    if (in_rect(&fb.close, x, y)) {
        search_close(a, i);
    } else if (in_rect(&fb.contents, x, y) || in_rect(&fb.home, x, y)) {
        if (in_rect(&fb.home, x, y))
            f->home = !f->home;
        else
            f->contents = !f->contents;
        search_run(a, &a->pane[i]);
        a->find_focus = true;
    } else if (in_rect(&fb.field, x, y)) {
        a->find_focus = true;
        wltext_click(f->query, x - fb.field.x - FIND_TEXT_X, (a->win.mods & LM_MOD_SHIFT) != 0);
    }
    a->win.redraw = true;
}

/* For the tests: the searches, where their lines are and the first hits. */
static void find_dump(FILE *f, const struct app *a)
{
    for (int i = 0; i < 2; i++) {
        const struct pane *p = &a->pane[i];
        if (!p->found)
            continue;
        const struct found *s = p->found;
        fprintf(f, "find %d focus=%d running=%d n=%d contents=%d home=%d cut=%d query=%s\n", i, find_keys(a) && i == a->act, s->run || s->due, p->n, s->contents,
                s->home, s->st.cut, s->query);
        if (pane_listed(a, i)) {
            struct findbar fb;
            find_layout(a, i, &fb);
            const struct { const char *name; const struct lm_rect *r; } b[] = { { "field", &fb.field }, { "contents", &fb.contents }, { "home", &fb.home }, { "close", &fb.close } };
            for (int k = 0; k < 4; k++)
                fprintf(f, "findrect %d %s %d %d %d %d\n", i, b[k].name, b[k].r->x, b[k].r->y, b[k].r->w, b[k].r->h);
        }
        for (int r = 0; r < p->n && r < 40; r++)
            fprintf(f, "hit %d %d %s\n", i, r, p->e[r].name);
        const struct entry *e = row_entry(p, p->sel);
        if (e)
            fprintf(f, "hitsel %d %s\nhitnote %d %s\n", i, e->name, i, e->note ? e->note : "-");
    }
}

/* The icons' size slider: at the right end of the status line while the active pane shows icons. */
static bool zoom_rect(const struct app *a, struct lm_rect *r)
{
    if (!a->dual || a->job || a->pane[a->act].view != VIEW_ICONS)
        return false;
    *r = (struct lm_rect){ .x = a->win.bw - ZOOM_W - 8, .y = a->win.bh - fkeys_below(a) - STATUS_H, .w = ZOOM_W, .h = STATUS_H };
    return true;
}

static void zoom_to(struct app *a, double px)
{
    struct lm_rect r;
    if (zoom_rect(a, &r))
        set_isize(a, ISIZE_MIN + (int)((px - r.x - 6) * (ISIZE_MAX - ISIZE_MIN) / LM_MAX(r.w - 12, 1) + 0.5));
}

static void paint_zoom(struct wlwin *w, const struct app *a)
{
    struct lm_rect r;
    if (!zoom_rect(a, &r))
        return;
    int track = r.w - 12, at = r.x + 6 + (a->isize - ISIZE_MIN) * track / (ISIZE_MAX - ISIZE_MIN), cy = r.y + r.h / 2;
    wlwin_round_fill(w, r.x + 6, cy - 2, track, 4, 2, COL_BTN);
    wlwin_round_fill(w, r.x + 6, cy - 2, LM_MAX(at - r.x - 6, 4), 4, 2, COL_DIR);
    wlwin_drop(w, at - 7, cy - 7, 14, 14, 7, a->zoom_drag ? lm_theme.btn_blue_lit : lm_theme.btn_blue);
}

/* The right end of the status line: what is in the folder, what is marked, and the room left on its disk. */
static void status_summary(const struct app *a, char *out, size_t n)
{
    const struct pane *p = &a->pane[a->act];
    int dirs = 0, files = 0, marked = 0;
    long long msize = 0;
    for (int i = 0; i < p->n; i++) {
        const struct entry *e = &p->e[i];
        e->dir ? dirs++ : files++;
        if (e->marked) {
            marked++;
            if (!e->dir)
                msize += e->size;
        }
    }
    int k = snprintf(out, n, trn("%d folder, ", "%d folders, ", dirs), dirs);
    k += snprintf(out + k, n - (size_t)k, trn("%d file", "%d files", files), files);
    if (p->found) {
        const struct found *f = p->found;
        k = snprintf(out, n, tr("%d found%s"), p->n, f->st.cut ? tr(" (it stopped there)") : "");
        if (f->run && k > 0 && (size_t)k < n)
            k += snprintf(out + k, n - (size_t)k, trn("   searching: %ld folder", "   searching: %ld folders", (long)f->st.folders), f->st.folders);
        else if (f->st.unread && k > 0 && (size_t)k < n)
            k += snprintf(out + k, n - (size_t)k, trn("   %ld folder could not be read", "   %ld folders could not be read", (long)f->st.unread), f->st.unread);
    }
    if (marked && k > 0 && (size_t)k < n) {
        char sz[32];
        human_size((off_t)msize, sz, sizeof(sz));
        k += snprintf(out + k, n - (size_t)k, tr(", %d marked (%s)"), marked, sz);
    }
    if (p->found)
        return;
    static char of[PATH_MAX];
    static char free_text[56];
    static int64_t at;
    if (strcmp(of, p->cwd) || lm_mono_ms() - at > 2000) {
        struct statvfs sv;
        free_text[0] = 0;
        if (!is_net(p->cwd) && statvfs(p->cwd, &sv) == 0 && sv.f_blocks) {
            char sz[32];
            human_size((off_t)((long long)sv.f_bavail * (long long)sv.f_frsize), sz, sizeof(sz));
            snprintf(free_text, sizeof(free_text), tr("   |   %s free"), sz);
        }
        snprintf(of, sizeof(of), "%s", p->cwd);
        at = lm_mono_ms();
    }
    if (k > 0 && (size_t)k < n)
        snprintf(out + k, n - (size_t)k, "%s", free_text);
}

/* For the tests: the tabs of both panes and where the ones that show are. */
static void tabs_dump(FILE *f, const struct app *a)
{
    if (!a->dual)
        return;
    fprintf(f, "fkeys %d\n", fkeys_y(a));
    for (int i = 0; i < 2; i++) {
        int n = tab_count(a, i), x0, pw;
        pane_rect(a, i, &x0, &pw);
        fprintf(f, "tabs %d n=%d cur=%d h=%d\n", i, n, a->tabs[i].cur, g_tabs_h);
        for (int k = 0; g_tabs_h && pane_listed(a, i) && k < n; k++)
            fprintf(f, "tab %d %d %d %d %d %d %s\n", i, k, wltabs_x(x0, wltabs_tw(pw, n), k), TOOL_H, wltabs_tw(pw, n), WLTABS_H, tab_dir(a, i, k));
        if (g_tabs_h && pane_listed(a, i))
            fprintf(f, "tabplus %d %d %d %d %d\n", i, wltabs_plus_x(x0, wltabs_tw(pw, n), n), TOOL_H, WLTABS_PLUS_W, WLTABS_H);
    }
}

/* For the tests: the view of the active pane, the size slider and the cells of the panes that show icons. */
static void icons_dump(FILE *f, const struct app *a)
{
    if (!a->dual)
        return;
    const struct pane *p = &a->pane[a->act];
    struct grid g = grid_of(a, a->act);
    fprintf(f, "view icons=%d size=%d cols=%d top=%d sel=%d thumbs=%d busy=%d\n", p->view == VIEW_ICONS, a->isize, g.cols, p->top, p->sel, fthumb_count(), fthumb_busy() ? 1 : 0);
    struct lm_rect r;
    if (zoom_rect(a, &r))
        fprintf(f, "rect zoom %d %d %d %d\n", r.x, r.y, r.w, r.h);
    for (int i = 0; i < 2; i++) {
        if (a->pane[i].view != VIEW_ICONS || pane_is_preview(a, i) || (!two_columns(a) && i != a->act))
            continue;
        for (int row = a->pane[i].top; row < rows(&a->pane[i]); row++) {
            if (!item_rect(a, i, row, &r))
                break;
            fprintf(f, "item %d %d %d %d %d %d %s\n", i, row, r.x, r.y, r.w, r.h, row_name(&a->pane[i], row));
        }
    }
}

/* For the tests: what the preview pane shows, after every paint ($MELLAGUI_FILES_DUMP). */
static void files_dump(struct app *a)
{
    const char *path = getenv("MELLAGUI_FILES_DUMP");
    if (!path || !*path)
        return;
    char tmp[PATH_MAX + 8];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    struct preview *pv = &a->pv;
    static const char *const names[] = { "none", "text", "hex", "image", "dir", "error", "video-wait", "video", "markdown", "audio", "table", "json", "font" };
    int body_h = a->win.bh - list_top() - bottom_h(a);
    int total, view, pos;
    fprintf(f, "kind=%s loaded=%d top=%d body=%d split=%d want=%s entries=%d,%d\n", a->preview ? names[pv->kind] : "none", pv->loaded ? 1 : 0, pv->top, body_h, split_x(a),
            pv->want, a->pane[0].n, a->pane[1].n);
    if (a->preview && pv_scrolls(a, body_h, &total, &view, &pos)) {
        for (int i = 0; i < 2; i++)
            if (pane_is_preview(a, i)) {
                int x0, pw, ty, th;
                pane_rect(a, i, &x0, &pw);
                pv_thumb(body_h, total, view, pos, &ty, &th);
                fprintf(f, "scroll total=%d view=%d pos=%d\n", total, view, pos);
                fprintf(f, "rect pvthumb %d %d %d %d\n", x0 + pw - lm_metrics.scrollbar_width, list_top() + ty, lm_metrics.scrollbar_width, th);
            }
    }
    if (pv->kind == PV_TEXT)
        fprintf(f, "text lang=%s\n", pv->lang ? syn_name(pv->lang) : "-");
    if (pv->kind == PV_JSON) {
        int open = 0;
        for (int i = 0; i < pv->njr; i++)
            open += pv->jr[i].open;
        fprintf(f, "json nodes=%d shown=%d open=%d\n", pv->njr, pv->nlines, open);
    }
    if (pv->kind == PV_TABLE)
        fprintf(f, "table cols=%d rows=%d left=%d\n", pv->tcols, pv->trows, pv->left);
    for (int k = 0; k < 5 && pv->kind == PV_TABLE && pv->tabrows + 2 + k < pv->nlines; k++) {      /* the first data rows, blanks as _ (tests) */
        char sq[400];
        size_t o = 0;
        for (const char *c = pv->lines[pv->tabrows + 2 + k]; *c && o < sizeof(sq) - 2; c++)
            if (*c == ' ') { if (o && sq[o - 1] != '_') sq[o++] = '_'; } else sq[o++] = *c;
        sq[o] = 0;
        fprintf(f, "row%d v=%s\n", k + 1, sq);
    }
    if (pv->kind == PV_TABLE && pv->ndb)
        fprintf(f, "db tables=%d tab=%d name=%s\n", pv->ndb, pv->dbtab, pv->dbname[pv->dbtab]);
    if (pv->kind == PV_MARKDOWN && pv->md)
        fprintf(f, "md height=%d width=%d headings=%d links=%d\n", md_height(pv->md), md_width(pv->md), md_count(pv->md, MD_N_HEADINGS), md_count(pv->md, MD_N_LINKS));
    if (pv->kind == PV_VIDEO) {
        bool mine = !strcmp(a->snd_path, pv->want);
        fprintf(f, "video playing=%d pos=%llu len=%llu shown=%d frames=%llu size=%dx%d\n", mine && a->snd_playing ? 1 : 0, mine ? (unsigned long long)snd_pos(a) : 0ull,
                (unsigned long long)pv->vdur, mine && a->vp.shown ? 1 : 0, (unsigned long long)a->vp.fidx, a->vp.cw, a->vp.ch);
        for (int i = 0; i < 2; i++)
            if (pane_is_preview(a, i)) {
                int x0, pw;
                pane_rect(a, i, &x0, &pw);
                struct vid_ui vu;
                vid_layout(x0, pw, list_top(), body_h, &vu);
                fprintf(f, "rect play %d %d %d %d\n", vu.play.x, vu.play.y, vu.play.w, vu.play.h);
                fprintf(f, "rect bar %d %d %d %d\n", vu.bar.x, vu.bar.y, vu.bar.w, vu.bar.h);
                fprintf(f, "rect pic %d %d %d %d\n", vu.px, vu.py, vu.pw, vu.ph);
            }
    }
    if (pv->kind == PV_AUDIO) {
        bool mine = !strcmp(a->snd_path, pv->want);
        char ti[96], ar[96];
        snprintf(ti, sizeof(ti), "%s", pv->ai.title);
        snprintf(ar, sizeof(ar), "%s", pv->ai.artist);
        for (char *c = ti; *c; c++) if (*c == ' ') *c = '_';
        for (char *c = ar; *c; c++) if (*c == ' ') *c = '_';
        fprintf(f, "audio playing=%d pos=%llu len=%llu title=%s artist=%s cover=%d\n", mine && a->snd_playing ? 1 : 0, mine ? (unsigned long long)snd_pos(a) : 0ull,
                (unsigned long long)pv->ai.duration_ms, ti, ar, pv->img.px ? 1 : 0);
        for (int i = 0; i < 2; i++)
            if (pane_is_preview(a, i)) {
                int x0, pw;
                pane_rect(a, i, &x0, &pw);
                struct snd_ui u;
                snd_layout(x0, pw, list_top(), body_h, &u);
                fprintf(f, "rect play %d %d %d %d\n", u.play.x, u.play.y, u.play.w, u.play.h);
                fprintf(f, "rect bar %d %d %d %d\n", u.bar.x, u.bar.y, u.bar.w, u.bar.h);
            }
    }
    nav_dump(f, a);
    icons_dump(f, a);
    tabs_dump(f, a);
    find_dump(f, a);
    if (term_h(a)) {
        fprintf(f, "termfocus %d\n", a->term_focus ? 1 : 0);
        tp_dump(a->tp, f);
    }
    fprintf(f, "ok\n");
    fclose(f);
    rename(tmp, path);
}

/* The strip at the right edge of a preview that scrolls: a track, and a thumb when there is more than shows. */
static void pv_scrollbar(struct wlwin *w, struct app *a, int x0, int pw, int list_y, int body_h)
{
    int total, view, pos, sbw = lm_metrics.scrollbar_width;
    if (!pv_scrolls(a, body_h, &total, &view, &pos))
        return;
    int x = x0 + pw - sbw;
    wlwin_fill(w, x, list_y, sbw, body_h, COL_BAR);
    if (total <= view)
        return;
    int ty, th;
    pv_thumb(body_h, total, view, pos, &ty, &th);
    ty += list_y;
    bool hot = a->pv_sb_drag || (a->px >= x && a->px < x0 + pw && a->py >= ty && a->py < ty + th);
    wlwin_fill(w, x + 2, ty + 1, sbw - 4, th - 2, hot ? COL_BTN_ON : COL_BTN);
}

/* A Markdown page in the pane: laid out for the pane's width (820 px at most), scrolled by pv->top pixels. Its ends spill over the header, which is
 * painted again after it. */
static void paint_markdown(struct wlwin *w, struct app *a, int x0, int pw, int list_y, int body_h)
{
    struct preview *pv = &a->pv;
    int sbw = lm_metrics.scrollbar_width;
    int cw = LM_CLAMP(pw - 24 - sbw, 120, 820);
    if (md_width(pv->md) != cw || md_height(pv->md) == 0) {
        char dir[PATH_MAX];
        snprintf(dir, sizeof(dir), "%s", pv->want);
        char *sl = strrchr(dir, '/');
        if (sl && sl != dir)
            *sl = 0;
        md_layout(pv->md, cw, dir);
    }
    pv->top = LM_CLAMP(pv->top, 0, LM_MAX(md_height(pv->md) - body_h, 0));
    md_paint(w, pv->md, x0 + (pw - sbw - cw) / 2, list_y, cw, body_h, pv->top);
    pv_header(w, a, x0, pw, list_y);
    pv_scrollbar(w, a, x0, pw, list_y, body_h);
}

/* The strip of table names above a SQLite table: the shown one on a lit drop (paint_db_tabs). */
static void paint_db_tabs(struct wlwin *w, int x, int y, const struct preview *pv, int max_w)
{
    int px = 0;
    for (int i = 0; i < pv->ndb && px < max_w; i++) {
        int tw = (utf8_len(pv->dbname[i]) + 2) * LM_FONT_W;
        if (i == pv->dbtab)
            wlwin_round_fill(w, x + px, y, tw, LM_FONT_H, 6, COL_SEL);
        wlwin_text_cells(w, x + px + LM_FONT_W, y, pv->dbname[i], 1, i == pv->dbtab ? COL_DIR : COL_DIM, max_w - px - LM_FONT_W);
        px += tw;
    }
}

/* One row of a table: the text in cells, the bars and the rule in a dim colour, the header in the accent colour, every other data row on a faint band. */
static void paint_table_row(struct wlwin *w, int x, int y, char *s, int left, bool header, bool band, int max_w)
{
    for (; left > 0 && *s; left--) {                                    /* scrolled out at the left: whole characters */
        s++;
        while (((unsigned char)*s & 0xc0) == 0x80)
            s++;
    }
    if (band)
        wlwin_fill(w, x - 4, y, max_w + 8, LM_FONT_H, lm_mix_rgb(COL_BG, 0xffffff, 0.05));
    int col = 0;
    for (size_t i = 0; s[i];) {
        bool bar = !memcmp(s + i, "\xe2\x94\x82", 3) || !memcmp(s + i, "\xe2\x94\xbc", 3) || !memcmp(s + i, "\xe2\x94\x80", 3);
        size_t j = i;
        int chars = 0;
        do {
            j++;
            while (s[j] && ((unsigned char)s[j] & 0xc0) == 0x80)
                j++;
            chars++;
            if (bar)
                break;                                                  /* one box character at a time (they are 3 bytes) */
        } while (s[j] && memcmp(s + j, "\xe2\x94", 2));
        int px = col * LM_FONT_W;
        if (px >= max_w)
            break;
        char keep = s[j];
        s[j] = 0;
        wlwin_text_cells(w, x + px, y, s + i, 1, bar ? COL_DIM : header ? COL_DIR : COL_FG, max_w - px);
        s[j] = keep;
        col += chars;
        i = j;
    }
}

/* One row of a JSON tree: the open / closed mark, the key in the accent colour, the value in the syntax colours of its type. */
static void paint_json_row(struct wlwin *w, int x, int y, const struct jrow *r, int max_w)
{
    char key[300], val[300];
    json_parts(r, key, sizeof(key), val, sizeof(val));
    int col = r->depth * 2;
    if (json_container(r->n) && r->n->child) {
        wlwin_text_cells(w, x + col * LM_FONT_W, y, r->open ? "\xe2\x96\xbe" : "\xe2\x96\xb8", 1, COL_DIM, max_w - col * LM_FONT_W);
    }
    col += 2;
    if (key[0] && col * LM_FONT_W < max_w) {
        wlwin_text_cells(w, x + col * LM_FONT_W, y, key, 1, r->aidx >= 0 ? COL_DIM : COL_DIR, max_w - col * LM_FONT_W);
        col += utf8_len(key);
        wlwin_text_cells(w, x + col * LM_FONT_W, y, ": ", 1, COL_DIM, max_w - col * LM_FONT_W);
        col += 2;
    }
    if (col * LM_FONT_W >= max_w)
        return;
    uint32_t c = r->n->type == JSON_STR ? lm_theme.syntax_string : r->n->type == JSON_NUM ? lm_theme.syntax_number
               : r->n->type == JSON_BOOL || r->n->type == JSON_NULL ? lm_theme.syntax_keyword : COL_DIM;
    wlwin_text_cells(w, x + col * LM_FONT_W, y, val, 1, c, max_w - col * LM_FONT_W);
}

/* The colour of a syntax class (the same palette entries as the editor's). */
static uint32_t syn_color(int c)
{
    switch (c) {
    case SYN_COMMENT: return lm_theme.syntax_comment;
    case SYN_STRING: return lm_theme.syntax_string;
    case SYN_NUMBER: return lm_theme.syntax_number;
    case SYN_KEYWORD: return lm_theme.syntax_keyword;
    case SYN_TYPE: return lm_theme.syntax_type;
    case SYN_FUNC: return lm_theme.syntax_function;
    case SYN_PREPROC: return lm_theme.syntax_preproc;
    case SYN_ADDED: return lm_theme.ok;
    case SYN_REMOVED: return lm_theme.error;
    default: return lm_theme.text_soft;
    }
}

/* One line of code in cells, a run of one colour at a time (the line is cut into runs by writing a NUL into it for a moment). */
static void paint_code_line(struct wlwin *w, int x, int y, char *s, const struct syn_lang *lang, int state, int max_w)
{
    size_t len = strlen(s);
    uint8_t cls[4000];
    syn_line(lang, s, len, state, cls);
    int col = 0;
    for (size_t i = 0; i < len;) {
        size_t j = i;
        int chars = 0;
        while (j < len && cls[j] == cls[i]) {                           /* a run: same class, whole UTF-8 characters */
            j++;
            while (j < len && ((unsigned char)s[j] & 0xc0) == 0x80)
                j++;
            chars++;
        }
        int px = col * LM_FONT_W;
        if (px >= max_w)
            break;
        char keep = s[j];
        s[j] = 0;
        wlwin_text_cells(w, x + px, y, s + i, 1, syn_color(cls[i]), max_w - px);
        s[j] = keep;
        col += chars;
        i = j;
    }
}

static void paint_preview(struct wlwin *w, struct app *a, int idx)
{
    struct preview *pv = &a->pv;
    int x0, pw;
    pane_rect(a, idx, &x0, &pw);
    int list_y = list_top();
    int body_h = w->bh - list_y - bottom_h(a);
    pv_header(w, a, x0, pw, list_y);
    wlwin_fill(w, x0, list_y, pw, body_h, lm_theme.field);
    if (!pv->loaded) {
        if (pv->want[0])
            wlwin_text(w, x0 + 10, list_y + 6, "...", 1, COL_DIM, 0);
        return;
    }
    if (pv->kind == PV_NONE) {
        wlwin_text(w, x0 + 10, list_y + 6, tr("Nothing to show"), 1, COL_DIM, pw - 20);
        return;
    }
    if (pv->kind == PV_VIDEO_WAIT) {
        wlwin_text(w, x0 + 10, list_y + 6, tr("Reading the video..."), 1, COL_DIM, pw - 20);
        return;
    }
    if (pv->kind == PV_AUDIO) {
        paint_audio(w, a, x0, pw, list_y, body_h);
        return;
    }
    if (pv->kind == PV_MARKDOWN && pv->md) {
        paint_markdown(w, a, x0, pw, list_y, body_h);
        return;
    }
    if (pv->kind == PV_VIDEO) {
        paint_video(w, a, x0, pw, list_y, body_h);
        return;
    }
    if (pv->kind == PV_IMAGE) {
        int k = wlwin_scale(w);                                              /* the picture is made for the buffer's own pixels */
        int exif_h = pv->kind == PV_IMAGE && pv->nexif ? pv->nexif * (LM_FONT_H + 1) + 10 : 0;       /* the EXIF lines under the picture */
        int aw = pw - 16, ah = body_h - 16 - exif_h;
        if (!pv->scaled || pv->sw > aw * k || pv->sh > ah * k || (pv->sw < aw * k && pv->sh < ah * k && pv->sw < pv->img.w * 8) || pv->scale_k != k)
            preview_scale(pv, aw * k, ah * k, k);
        if (pv->scaled) {
            int lw = (pv->sw + k - 1) / k, lh = (pv->sh + k - 1) / k;         /* its logical size */
            int ox = x0 + (pw - lw) / 2, oy = list_y + (body_h - exif_h - lh) / 2;
            wlwin_blit_px(w, ox, oy, pv->scaled, pv->sw, pv->sh, pv->sw, x0, list_y, pw, body_h);
            for (int i = 0; i < pv->nexif; i++)
                wlwin_text(w, x0 + 8, list_y + body_h - exif_h + 4 + i * (LM_FONT_H + 1), pv->exif[i], 1, COL_DIM, pw - 16);
        }
        return;
    }
    int rowsv = LM_MAX(body_h / LM_FONT_H, 1), sbw = lm_metrics.scrollbar_width;
    pv->top = LM_CLAMP(pv->top, 0, LM_MAX(pv->nlines - rowsv, 0));
    pv_scrollbar(w, a, x0, pw, list_y, body_h);
    pw -= sbw;                                                          /* (the text ends where the bar begins) */
    if (pv->kind == PV_FONT && pv->img.px && pv->top < pv->imgrows) {       /* the sample picture lies over the blank first lines and scrolls with them */
        int k = wlwin_scale(w), aw = pw - 16, ah = pv->imgrows * LM_FONT_H;
        if (!pv->scaled || pv->sw > aw * k || pv->sh > ah * k || (pv->sw < aw * k && pv->sh < ah * k && pv->sw < pv->img.w * 8) || pv->scale_k != k)
            preview_scale(pv, aw * k, ah * k, k);
        if (pv->scaled)
            wlwin_blit_px(w, x0 + 8, list_y + 2 - pv->top * LM_FONT_H, pv->scaled, pv->sw, pv->sh, pv->sw, x0, list_y, pw, body_h);
    }
    for (int r = 0; r < rowsv && pv->top + r < pv->nlines; r++) {
        uint32_t col = pv->kind == PV_ERROR ? COL_ERR : pv->kind == PV_DIR ? COL_DIR : pv->kind == PV_HEX ? COL_DIM : COL_FG;
        const char *s = pv->lines[pv->top + r];
        if (pv->kind == PV_DIR && s[0] && s[strlen(s) - 1] != '/')
            col = COL_FG;
        if (pv->kind == PV_DIR || pv->kind == PV_ERROR)
            wlwin_text(w, x0 + 8, list_y + 2 + r * LM_FONT_H, s, 1, col, pw - 16);
        else if (pv->kind == PV_JSON && pv->jvis)
            paint_json_row(w, x0 + 8, list_y + 2 + r * LM_FONT_H, &pv->jr[pv->jvis[pv->top + r]], pw - 16);
        else if (pv->kind == PV_TABLE && pv->top + r < pv->tabrows)
            paint_db_tabs(w, x0 + 8, list_y + 2 + r * LM_FONT_H, pv, pw - 16);
        else if (pv->kind == PV_TABLE && pv->top + r < pv->nlines)
            paint_table_row(w, x0 + 8, list_y + 2 + r * LM_FONT_H, (char *)s, pv->left, pv->top + r == pv->tabrows,
                            pv->top + r - pv->tabrows >= 2 && (pv->top + r - pv->tabrows) % 2 == 1, pw - 16);
        else if (pv->kind == PV_TEXT && pv->lang && pv->hl_st && strlen(s) < 4000)
            paint_code_line(w, x0 + 8, list_y + 2 + r * LM_FONT_H, (char *)s, pv->lang, pv->hl_st[pv->top + r], pw - 16);
        else                                                            /* what is in a file: cells, as an editor shows it */
            wlwin_text_cells(w, x0 + 8, list_y + 2 + r * LM_FONT_H, s, 1, col, pw - 16);
    }
    if (pv->nlines == 0)
        wlwin_text(w, x0 + 10, list_y + 6, pv->kind == PV_DIR ? tr("An empty folder") : tr("An empty file"), 1, COL_DIM, pw - 20);
}

static void paint_help(struct wlwin *w)
{
    static const char *const lines[] = {
        N_("File manager keys"),
        "",
        N_("Tab               the other pane"),
        N_("Enter / Right     open (a folder: go in); Backspace / Left: up"),
        N_("Insert / Space    mark a file, then move down"),
        N_("Ctrl+click        mark or unmark a file"),
        N_("Shift+click       mark a run of files (Shift+arrows too)"),
        N_("Ctrl+A, Esc       mark all, forget the marks"),
        N_("Drag              a frame around files (start beside the names; Ctrl adds)"),
        N_("F2                rename the file under the cursor"),
        N_("F3 / Ctrl+Q       preview of the file under the cursor in the other pane"),
        N_("F4                edit a text file, a picture or a drawing (SVG)"),
        N_("F5 / F6           copy / move to the other pane's folder (the name is editable)"),
        N_("F7                new folder"),
        N_("F8 / Delete       move to the trash (asks first); Shift+F8: delete for good"),
        N_("Ctrl+Z            undo the last copy, move, rename, new folder, delete to the trash or put back"),
        N_("Ctrl+Shift+Z / Ctrl+Y   redo what was undone (a delete for good cannot be undone)"),
        N_("Ctrl+B            open the trash; in it, Alt+R / Restore puts the marked files back"),
        N_("Ctrl+E / Empty    delete everything in the trash for good (asks first)"),
        N_("F9 / Ctrl+T       a terminal in this folder"),
        "F10               quit",
        "",
        N_("Copy, move and delete take the marked files, else the one under the cursor."),
        N_("A file that exists is only replaced after asking (Enter replaces, S skips, Esc cancels). They run in the background: Esc cancels."),
        N_("In the question of F5 / F6 / Ctrl+L, Tab completes the names."),
        N_("Ctrl+H hidden files   Ctrl+R reread   Ctrl+L type a path"),
        N_("Alt+Left / Right  back / forward   Ctrl+S one or two panes   Ctrl+G Places"),
        N_("Ctrl+I            icons or list; their size: Ctrl+plus / minus / 0 or Ctrl+wheel"),
        N_("Ctrl+D            this folder into Places (a right click there takes places out)"),
        N_("F12               the terminal under the panes; Shift+F12 the keyboard to it and back"),
        N_("Ctrl+F            search here and below; Enter / Down: to the list; Ctrl+Enter: its folder; Esc: back"),
        N_("Ctrl+Shift+T      new tab; Ctrl+W close; Ctrl+Tab / Alt+1..9 switch; middle click: a folder in a tab"),
        N_("Ctrl+N / Network  network drives (smb:// and sftp://); Ctrl+K connect to a server"),
        N_("Ctrl+U            disk usage of this folder (mellagui-du)"),
        N_("Shift+Up / Down scrolls the preview   a letter jumps to a name"),
        "",
        N_("Any key or click closes this list"),
    };
    int n = (int)(sizeof(lines) / sizeof(lines[0])), cw = 0;
    for (int i = 0; i < n; i++)
        cw = LM_MAX(cw, (int)strlen(lines[i]));
    int bw = LM_MIN(cw * LM_FONT_W + 32, w->bw - 8), bh = LM_MIN(n * LM_FONT_H + 24, w->bh - 8);
    int x = (w->bw - bw) / 2, y = (w->bh - bh) / 2;
    wlwin_round_fill(w, x - 1, y - 1, bw + 2, bh + 2, 9, COL_DIR);
    wlwin_round_fill(w, x, y, bw, bh, 8, COL_BAR);
    for (int i = 0; i < n && 12 + (i + 1) * LM_FONT_H <= bh; i++)
        wlwin_text_cells(w, x + 16, y + 12 + i * LM_FONT_H, lines[i], 1, i == 0 ? COL_DIR : COL_FG, bw - 24);     /* (two columns made with blanks) */
}

/* ---- the card (prototype): the questions of the file operations as a modal over the panes ---------------------------------------------- */

static bool card_on(const struct app *a)
{
    return g_card && a->prompt != P_NONE;
}

static const char *card_title(enum prompt k)
{
    switch (k) {
    case P_GOTO: return tr("Go to a folder");
    case P_COPY: return tr("Copy to");
    case P_MOVE: return tr("Move to");
    case P_MKDIR: return tr("New folder");
    case P_RENAME: return tr("Rename");
    case P_DELETE: return tr("Move to the trash");
    case P_DELETE_HARD: return tr("Delete for good");
    case P_EMPTY: return tr("Empty the trash");
    case P_REPLACE: return tr("Replace files");
    case P_CONNECT: return tr("Connect to a server");
    case P_NETUSER: return tr("User name");
    case P_NETPASS: return tr("Password");
    default: return "";
    }
}

static bool card_question(const struct app *a)
{
    return prompt_is_question(a->prompt);
}

/* The question of P_REPLACE (the card and the line say the same). */
static void replace_text(const struct app *a, char *out, size_t n)
{
    snprintf(out, n, trn("%d file exists already (%.24s%s). Enter replaces, S skips, Esc cancels", "%d files exist already (%.24s%s). Enter replaces, S skips, Esc cancels", a->rep_count),
             a->rep_count, a->rep_first, a->rep_count > 1 ? ", ..." : "");
}

/* What the card says above its field: the hint of the field, or the question itself. */
static void card_text(struct app *a, char *out, size_t n)
{
    out[0] = 0;
    char **names = NULL;
    int cnt = 0;
    if (a->prompt == P_COPY || a->prompt == P_MOVE || a->prompt == P_DELETE || a->prompt == P_DELETE_HARD) {
        cnt = op_targets(a, &names);
    }
    if (a->prompt == P_COPY || a->prompt == P_MOVE)
        {
        int o = snprintf(out, n, trn("%d item", "%d items", cnt), cnt);
        if (cnt == 1)
            snprintf(out + o, n - (size_t)o, " (%s)", names[0]);
    }
    else if (a->prompt == P_DELETE || a->prompt == P_DELETE_HARD)
    {
        int o = snprintf(out, n, a->prompt == P_DELETE_HARD ? trn("Delete %d item", "Delete %d items", cnt) : trn("Move %d item", "Move %d items", cnt), cnt);
        if (cnt == 1)
            o += snprintf(out + o, n - (size_t)o, " (%s)", names[0]);
        snprintf(out + o, n - (size_t)o, "%s", a->prompt == P_DELETE_HARD ? tr(" for good? This cannot be undone.") : tr(" to the trash?"));
    }
    else if (a->prompt == P_REPLACE)
        replace_text(a, out, n);
    else if (a->prompt == P_EMPTY) {
        char t[PATH_MAX];
        int k = trash_files_dir(t, sizeof(t)) ? count_dir(t) : 0;
        snprintf(out, n, trn("Empty the trash (%d item) for good? This cannot be undone.", "Empty the trash (%d items) for good? This cannot be undone.", k), k);
    } else if (a->prompt == P_CONNECT)
        snprintf(out, n, tr("A name, user@name or sftp://user@name"));
    else if (a->prompt == P_NETUSER)
        snprintf(out, n, tr("Leave it empty to go in as a guest"));
    else if (a->prompt == P_GOTO)
        snprintf(out, n, tr("A folder path (Tab completes)"));
    free_names(names, cnt);
}

static void card_layout(const struct app *a, struct wlcard *c, int *tx, int *ty, int *fy, int *fw)
{
    c->w = LM_CLAMP(a->win.bw - 16, 260, 500);
    c->h = WLCARD_PAD + 24 + 22 + (card_question(a) ? 22 : 38) + 22 + WLCARD_BTN_H + WLCARD_PAD;
    if (c->h > a->win.bh - 16)
        c->h = a->win.bh - 16;
    wlcard_center(&a->win, c);
    *tx = c->x + WLCARD_PAD;
    *ty = c->y + WLCARD_PAD + 24;
    *fy = *ty + 24;
    *fw = c->w - 2 * WLCARD_PAD;
}

static void card_buttons(const struct app *a, const char **labels, uint32_t *cols)
{
    labels[0] = tr("Cancel");
    cols[0] = lm_theme.btn_slate;
    switch (a->prompt) {
    case P_COPY: labels[1] = tr("Copy"); cols[1] = lm_theme.btn_green; break;
    case P_MOVE: labels[1] = tr("Move"); cols[1] = lm_theme.btn_amber; break;
    case P_MKDIR: labels[1] = tr("Create"); cols[1] = lm_theme.btn_teal; break;
    case P_RENAME: labels[1] = tr("Rename"); cols[1] = lm_theme.btn_blue; break;
    case P_DELETE: labels[1] = tr("Trash"); cols[1] = lm_theme.btn_orange; break;
    case P_DELETE_HARD: labels[1] = tr("Delete"); cols[1] = lm_theme.btn_red; break;
    case P_EMPTY: labels[1] = tr("Empty"); cols[1] = lm_theme.btn_red; break;
    case P_REPLACE: labels[1] = tr("Replace"); cols[1] = lm_theme.btn_orange; break;
    case P_CONNECT: labels[1] = tr("Connect"); cols[1] = lm_theme.btn_blue; break;
    case P_NETUSER: labels[1] = tr("Next"); cols[1] = lm_theme.btn_blue; break;
    case P_NETPASS: labels[1] = tr("Log in"); cols[1] = lm_theme.btn_green; break;
    default: labels[1] = tr("Go"); cols[1] = lm_theme.btn_blue; break;
    }
}

static void paint_card(struct wlwin *w, struct app *a)
{
    struct wlcard c;
    int tx, ty, fy, fw;
    card_layout(a, &c, &tx, &ty, &fy, &fw);
    bool bad = a->prompt == P_DELETE_HARD || a->prompt == P_EMPTY;
    wlcard_frame(w, &c, c.w, c.h, card_title(a->prompt), bad ? COL_ERR : COL_DIR, COL_BAR, bad ? COL_ERR : COL_DIR);
    char line[PATH_MAX + 120];
    card_text(a, line, sizeof(line));
    if (card_question(a)) {
        wlwin_text(w, tx, ty, line, 1, a->prompt == P_DELETE || a->prompt == P_REPLACE ? COL_WARN : COL_ERR, fw);
    } else {
        if (line[0])
            wlwin_text(w, tx, ty, line, 1, COL_DIM, fw);
        wlwin_round_fill(w, tx, fy, fw, 28, 14, COL_BG);
        if (a->prompt == P_NETPASS) {                                   /* stars, no caret model: a password is never shown */
            char stars[130];
            int k = 0;
            for (const char *p = a->pbuf; *p && k < 126; p++)
                if (((unsigned char)*p & 0xc0) != 0x80)
                    stars[k++] = '*';
            stars[k++] = '_';
            stars[k] = 0;
            wlwin_text_cells(w, tx + 12, fy + 6, stars, 1, COL_FG, fw - 24);
        } else {
            wltext_paint(w, tx + 12, fy + 6, fw - 24, a->pbuf, true, COL_FG, lm_theme.button_hover, COL_FG);
        }
    }
    if (a->msg[0] && lm_mono_ms() < a->msg_until)
        wlwin_text(w, tx, c.y + c.h - WLCARD_PAD - WLCARD_BTN_H - 22, a->msg, 1, COL_WARN, fw);
    const char *labels[2];
    uint32_t cols[2];
    card_buttons(a, labels, cols);
    wlcard_buttons(w, &c, labels, 2, cols, wlcard_button_at(&c, 2, (int)a->px, (int)a->py), a->cbtn_down, lm_theme.on_colour);
}

static void card_cancel(struct app *a)
{
    if (a->prompt == P_NETPASS)
        explicit_bzero(a->pbuf, sizeof(a->pbuf));
    a->prompt = P_NONE;
}

/* A press on the card (it is modal: everything else is swallowed; a press outside the card cancels). */
static void card_press(struct app *a)
{
    struct wlcard c;
    int tx, ty, fy, fw;
    card_layout(a, &c, &tx, &ty, &fy, &fw);
    int px = (int)a->px, py = (int)a->py;
    if (wlcard_drag_press(&a->win, &c, a->px, a->py))               /* the title: take hold of the card */
        return;
    if (!wlcard_has(&c, px, py)) {
        card_cancel(a);
        return;
    }
    int b = wlcard_button_at(&c, 2, px, py);
    if (b == 0) {
        card_cancel(a);
    } else if (b == 1) {
        a->cbtn_down = 1;
        prompt_accept(a);
    } else if (!card_question(a) && a->prompt != P_NETPASS && px >= tx && px < tx + fw && py >= fy && py < fy + 28) {
        wltext_click(a->pbuf, px - (tx + 12), (a->win.mods & LM_MOD_SHIFT) != 0);
    }
}

/* The picture file of the list or the grid under the pointer is shown big once the pointer rests there (wlpop.h). */
static void pop_aim(struct wlwin *w, struct app *a)
{
    char path[PATH_MAX] = "";
    time_t mtime = 0;
    off_t size = 0;
    int x = (int)a->px, y = (int)a->py;
    if (w->pointer_in && a->prompt == P_NONE && !a->help && !a->drag_armed && !a->band.on && !(term_h(a) && y >= term_y(a))) {
        int i = pane_at(a, x);
        struct pane *p = &a->pane[i];
        int row = (a->dual && !two_columns(a) && i != a->act) || pane_is_preview(a, i) || p->sb_drag || is_net(p->cwd) ? -1 : row_at(a, i, x, y);
        const struct entry *e = row >= 0 ? row_entry(p, row) : NULL;
        if (e && !e->dir && wlpop_picture(e->name)) {
            join_path(p->cwd, e->name, path, sizeof(path));
            mtime = e->mtime;
            size = e->size;
        }
    }
    wlpop_aim(w, &a->pop, path, mtime, size, x, y);
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    tabs_sync(a);
    int list_y = list_top();
    a->rows_visible = LM_MAX((w->bh - list_y - bottom_h(a)) / ROW_H, 1);
    wlwin_fill(w, 0, 0, w->bw, w->bh, COL_BG);

    struct rbtn b[N_RBTN];
    if (!g_rails) {
        wlwin_fill(w, 0, 0, w->bw, TOOL_H, COL_BAR);
        toolbar(a, b);
        for (int i = 0; i < N_TOOL; i++) {
            if (!tool_visible(a, i))
                continue;
            draw_rbtn(w, &b[i], 4, TOOL_H - 8, a->hover == i, 0);
        }
    }
    if (a->preview)
        preview_update(a);
    fthumb_frame();                                                     /* (only what this paint shows is made) */
    for (int i = 0; i < (a->dual ? 2 : 1); i++) {
        if (a->dual && !two_columns(a) && i != a->act)
            continue;
        if (pane_is_preview(a, i))
            paint_preview(w, a, i);
        else
            paint_pane(w, a, i);
    }
    for (int i = 0; i < 2 && g_tabs_h; i++)
        if (two_columns(a) || i == a->act)
            paint_tabs(w, a, i);
    for (int i = 0; i < 2 && g_find_h; i++)
        if (two_columns(a) || i == a->act)
            paint_find(w, a, i);
    band_paint(w, a);
    paint_places(w, a);
    paint_nav(w, a);
    pop_aim(w, a);
    if (term_h(a)) {
        tp_place(a->tp, body_x(a), term_y(a), w->bw - body_x(a), term_h(a));
        tp_paint(a->tp, w, a->term_focus && !a->kbd_out && a->prompt == P_NONE && !a->help);
    }
    if (two_columns(a)) {
        int mid = split_x(a);
        bool hot = a->split_drag || (abs((int)a->px - mid) <= DIVIDER_GRAB && a->py >= TOOL_H && a->py < w->bh - bottom_h(a));
        wlwin_fill(w, mid - 1, TOOL_H, hot ? 3 : 1, w->bh - TOOL_H - bottom_h(a), hot ? lm_theme.accent : COL_BAR);
    }

    int sy = w->bh - STATUS_H - fkeys_below(a);
    wlwin_fill(w, 0, sy, w->bw, STATUS_H, COL_BAR);
    struct pane *p = cur(a);
    bool showing = a->msg[0] && lm_mono_ms() < a->msg_until;
    char status[PATH_MAX + 128];
    const struct entry *e = row_entry(p, p->sel);
    char origin[PATH_MAX], odate[40];
    if (e && a->dual && in_trash_files(p->cwd) && trash_origin(e->name, origin, sizeof(origin), odate, sizeof(odate))) {
        for (char *t = odate; *t; t++)
            if (*t == 'T')
                *t = ' ';
        snprintf(status, sizeof(status), tr("%s  was in %s  (deleted %s)"), e->name, origin, odate);
    } else if (e && e->note) {                                          /* a hit in a file's contents: the line */
        snprintf(status, sizeof(status), "%.*s   %s", PATH_MAX / 2, base_of(e->name), e->note);
    } else if (e && a->dual) {
        char sz[32], tm[32];
        struct tm lt;
        human_size(e->size, sz, sizeof(sz));
        localtime_r(&e->mtime, &lt);
        strftime(tm, sizeof(tm), "%Y-%m-%d %H:%M", &lt);
        if (g_nav)                                                      /* (the numbers are at the right end) */
            snprintf(status, sizeof(status), "%s  %s  %s", e->name, e->dir ? tr("folder") : sz, tm);
        else
            {
            int o = snprintf(status, sizeof(status), "%s  %s  %s   (", e->name, e->dir ? tr("folder") : sz, tm);
            snprintf(status + o, sizeof(status) - (size_t)o, trn("%d item)", "%d items)", p->n), p->n);
        }
    } else {
        {
            int o = snprintf(status, sizeof(status), trn("%d item", "%d items", p->n), p->n);
            snprintf(status + o, sizeof(status) - (size_t)o, "%s", a->show_hidden ? tr("  (hidden files shown)") : "");
        }
    }
    if (a->job) {                                                       /* a copy / move / delete is running: a progress bar */
        struct job *j = a->job;
        long long total = atomic_load(&j->total), done = atomic_load(&j->done);
        int pct = total > 0 ? (int)LM_CLAMP(done * 100 / total, 0, 100) : (j->n ? atomic_load(&j->items_done) * 100 / j->n : 0);
        wlwin_fill(w, 0, sy, w->bw * pct / 100, STATUS_H, lm_theme.progress);
        char cur_name[NAME_MAX + 1], amount[96] = "", line[NAME_MAX + 200];
        pthread_mutex_lock(&j->mu);
        snprintf(cur_name, sizeof(cur_name), "%s", j->current);
        pthread_mutex_unlock(&j->mu);
        if (j->kind != J_DELETE && total > 0) {
            char d1[32], d2[32];
            human_size((off_t)done, d1, sizeof(d1));
            human_size((off_t)total, d2, sizeof(d2));
            snprintf(amount, sizeof(amount), tr("  (%s of %s)"), d1, d2);
        }
        const char *verb = j->kind == J_COPY ? tr("Copying") : j->kind == J_MOVE ? tr("Moving") : j->kind == J_TRASH ? tr("Moving to the trash") : j->kind == J_RESTORE ? tr("Restoring") : tr("Deleting");
        snprintf(line, sizeof(line), tr("%s %s  %d%%%s   -   Esc cancels"), verb, cur_name, pct, amount);
        wlwin_text(w, 6, sy + 2, a->msg[0] && lm_mono_ms() < a->msg_until ? a->msg : line, 1, lm_theme.on_colour, w->bw - 12);
    } else {
        struct lm_rect zr;
        int right = zoom_rect(a, &zr) ? w->bw - zr.x + 6 : 0;
        paint_zoom(w, a);
        if (g_nav && a->dual) {                                         /* the folder in numbers at the right end, when there is room */
            char sum[200];
            status_summary(a, sum, sizeof(sum));
            int sw = lm_font_text_width(sum) + 12;
            if (sw + right < w->bw * 2 / 3) {
                wlwin_text(w, w->bw - right - sw + 4, sy + 2, sum, 1, COL_DIM, 0);
                right += sw;
            }
        }
        wlwin_text(w, 6, sy + 2, showing ? a->msg : status, 1, showing ? COL_WARN : COL_FG, w->bw - 12 - right);
    }
    if (a->prompt != P_NONE && !g_card) {
        int py = sy - STATUS_H;
        wlwin_fill(w, 0, py, w->bw, STATUS_H, COL_BAR);
        wlwin_fill(w, 0, py, w->bw, 1, COL_DIR);
        char line[PATH_MAX + 80];
        if (a->prompt == P_DELETE || a->prompt == P_DELETE_HARD) {
            char **names;
            int n = op_targets(a, &names);
            bool hard = a->prompt == P_DELETE_HARD;
            int o = snprintf(line, sizeof(line), hard ? trn("Delete %d item", "Delete %d items", n) : trn("Move %d item", "Move %d items", n), n);
            if (n == 1)
                o += snprintf(line + o, sizeof(line) - (size_t)o, " (%s)", names[0]);
            snprintf(line + o, sizeof(line) - (size_t)o, " %s", hard ? tr("for good? This cannot be undone: Enter deletes, Esc cancels") : tr("to the trash? Enter moves, Esc cancels"));
            free_names(names, n);
        } else if (a->prompt == P_REPLACE) {
            replace_text(a, line, sizeof(line));
        } else if (a->prompt == P_EMPTY) {
            char t[PATH_MAX];
            int n = trash_files_dir(t, sizeof(t)) ? count_dir(t) : 0;
            snprintf(line, sizeof(line), trn("Empty the trash (%d item) for good? This cannot be undone: Enter empties it, Esc cancels",
                     "Empty the trash (%d items) for good? This cannot be undone: Enter empties it, Esc cancels", n), n);
        } else {
            line[0] = 0;
        }
        if (!prompt_is_question(a->prompt)) {          /* the label, then the field with its caret and selection */
            const char *label = prompt_label(a->prompt);
            wlwin_text(w, 6, py + 2, label, 1, COL_FG, w->bw - 12);
            int lw = lm_font_text_width(label);
            if (a->prompt == P_NETPASS) {                               /* stars, no caret model: a password is never shown */
                char stars[130];
                int k = 0;
                for (const char *c = a->pbuf; *c && k < 126; c++)
                    if (((unsigned char)*c & 0xc0) != 0x80)
                        stars[k++] = '*';
                stars[k++] = '_';
                stars[k] = 0;
                wlwin_text_cells(w, 6 + lw, py + 2, stars, 1, COL_FG, w->bw - 12 - lw);
            } else {
                wltext_paint(w, 6 + lw, py + 2, w->bw - 12 - lw, a->pbuf, true, COL_FG, lm_theme.button_hover, COL_FG);
            }
        } else {
            wlwin_text(w, 6, py + 2, line, 1, a->prompt == P_DELETE_HARD || a->prompt == P_EMPTY ? COL_ERR : a->prompt == P_DELETE || a->prompt == P_REPLACE ? COL_WARN : COL_FG, w->bw - 12);
        }
    }
    int fy = fkeys_y(a);
    if (fy >= 0) {
        struct rbtn f[N_FKEY];
        if (g_nav)                                                      /* (over the divider) */
            wlwin_fill(w, body_x(a), fy, w->bw - body_x(a), FKEY_H, COL_BAR);
        fkeybar(a, f);
        for (int i = 0; i < N_FKEY; i++)
            draw_rbtn(w, &f[i], fy + 3, FKEY_H - 6, a->hover == 100 + i, i + 1);
    }
    if (a->dual && g_rails) {
        struct wlrail L;
        files_rail(a, &L);
        wlrail_paint(w, &L, &a->ran[0], a->hover >= 0 && a->hover < 100 ? a->hover : -1, lm_mono_ms(), COL_BAR, COL_BAR, COL_DIR, COL_FG);
    }
    paint_tab_hint(w, a);
    if (a->help)
        paint_help(w);
    if (card_on(a))
        paint_card(w, a);
    files_dump(a);
}

/* ---- events --------------------------------------------------------------------------------------------------------------- */

/* The rail for the present state: the toolbar's buttons at the left (item i = B_*). */
static void files_rail(const struct app *a, struct wlrail *L)
{
    static const char *ltips[N_TOOL] = { N_("Up one folder"), N_("Home folder"), N_("Hidden files  Ctrl+H"), N_("Terminal here  Ctrl+T"), N_("Preview  F3"), N_("Trash  Ctrl+B"),
                                         N_("Put back  Alt+R"), N_("Empty the trash  Ctrl+E"), N_("Network  Ctrl+N"), N_("Undo  Ctrl+Z"), N_("Redo  Ctrl+Shift+Z") };
    static void (*const licons[N_TOOL])(struct wlwin *, int, int, uint32_t, uint32_t) = { wlrail_ic_up, wlrail_ic_home, wlrail_ic_eye, wlrail_ic_term, wlrail_ic_panes,
                                                                                         wlrail_ic_trash, NULL, NULL, wlrail_ic_net, wlrail_ic_undo, wlrail_ic_redo };
    static const char *const ltext[N_TOOL] = { NULL, NULL, NULL, NULL, NULL, NULL, N_("Re"), N_("Em"), NULL, NULL, NULL };
    static char tip_hist[2][NAME_MAX + 80];                             /* "Undo move of a.txt  Ctrl+Z": the name says what it would do */
    for (int s = 0; s < 2; s++) {
        char lab[NAME_MAX + 40];
        if (a->nundo[s] > 0) {
            uact_label(a->undo[s][a->nundo[s] - 1], lab, sizeof(lab));
            snprintf(tip_hist[s], sizeof(tip_hist[s]), "%s %s  %s", s ? tr("Redo") : tr("Undo"), lab, s ? tr("Ctrl+Shift+Z") : tr("Ctrl+Z"));
        } else {
            snprintf(tip_hist[s], sizeof(tip_hist[s]), "%s", s ? tr("Nothing to redo") : tr("Nothing to undo"));
        }
        ltips[B_UNDO + s] = tip_hist[s];
    }
    struct rbtn tb[N_RBTN];
    toolbar(a, tb);
    memset(L, 0, sizeof(*L));
    L->x = 0;
    L->y0 = 0;
    L->y1 = a->win.bh > 0 ? side_bottom(a) : 400;
    L->n = N_TOOL;
    for (int i = 0; i < N_TOOL; i++)
        L->it[i] = (struct wlrail_item){ .tip = i == B_UNDO || i == B_REDO ? ltips[i] : tr(ltips[i]), .text = ltext[i] ? tr(ltext[i]) : NULL, .icon = licons[i], .base = tb[i].base, .lite = tb[i].hover, .show = tool_visible(a, i),
                                         .gap = i == B_UNDO, .idle = (i == B_UNDO || i == B_REDO) && a->nundo[i - B_UNDO] == 0 };
}

static int hover_at(const struct app *a, double px, double py)
{
    if (g_rails && a->dual) {
        struct wlrail L;
        files_rail(a, &L);
        int k = wlrail_at(&L, px, py);
        if (k >= 0)
            return k;
    }
    int x = (int)px, y = (int)py;
    struct rbtn b[N_RBTN];
    if (g_nav && a->dual) {
        if (y < TOOL_H && x >= RAILS_W)
            return nav_at(a, x, y);
        int i = place_at(a, x, y);
        if (i >= 0)
            return 300 + i;
    }
    if (!g_rails && y >= 4 && y < TOOL_H - 4) {
        toolbar(a, b);
        for (int i = 0; i < N_TOOL; i++)
            if (tool_visible(a, i) && x >= b[i].x && x < b[i].x + b[i].w)
                return i;
    }
    int fy = fkeys_y(a);
    if (fy >= 0 && y >= fy + 3 && y < fy + FKEY_H - 3) {
        fkeybar(a, b);
        for (int i = 0; i < N_FKEY; i++)
            if (x >= b[i].x && x < b[i].x + b[i].w)
                return 100 + i;
    }
    return -1;
}

static int pane_at(const struct app *a, int x)
{
    if (!a->dual)
        return 0;
    if (!two_columns(a))
        return a->act;
    int slot = x < split_x(a) ? 0 : 1;
    return a->one ? (slot ? 1 - a->act : a->act) : slot;
}

static void click(struct app *a, uint32_t time_ms)
{
    a->find_focus = false;                                              /* (a press on a search's field takes it back) */
    int x = (int)a->px, y = (int)a->py;
    int h = hover_at(a, a->px, a->py);
    if (h >= 300) {
        if (a->prompt == P_NONE)
            press_place(a, h - 300);
        return;
    }
    if (h >= 200) {
        press_nav(a, h);
        return;
    }
    if (h >= 100) {
        press_fkey(a, h - 100);
        return;
    }
    struct lm_rect zr;
    if (zoom_rect(a, &zr) && x >= zr.x && x < zr.x + zr.w && y >= zr.y && y < zr.y + zr.h) {
        a->zoom_drag = true;
        zoom_to(a, a->px);
        return;
    }
    if (h >= 0) {
        if (g_rails)
            wlrail_press(&a->ran[0], h, lm_mono_ms());
        press_tool(a, h);
        return;
    }
    if (g_rails && a->dual && x < RAILS_W && y < side_bottom(a))               /* (the rail's empty places) */
        return;
    if (y < TOOL_H || y >= a->win.bh - bottom_h(a) || (places_w(a) && x < body_x(a)))       /* (the bars; the sidebar's empty places) */
        return;
    if (two_columns(a) && abs(x - split_x(a)) <= DIVIDER_GRAB) {                  /* the divider: drag it; a double click puts it back in the middle */
        if (time_ms - a->div_click_ms < (uint32_t)lm_metrics.double_click_ms) {
            a->split = 500;
            a->div_click_ms = 0;
            state_save(a);
        } else {
            a->div_click_ms = time_ms;
            a->split_drag = true;
        }
        a->win.redraw = true;
        return;
    }
    int idx = pane_at(a, x);
    if (g_tabs_h && y < TOOL_H + g_tabs_h) {                              /* the strip of tabs */
        tab_press(a, idx, 272);
        return;
    }
    if (g_find_h && y < head_top()) {
        find_press(a, x, y);
        return;
    }
    if (pane_is_preview(a, idx)) {
        preview_click(a, idx, x, y, time_ms);
        return;
    }
    if (idx != a->act) {
        a->act = idx;
        set_title(a);
        a->win.redraw = true;
    }
    struct pane *p = &a->pane[idx];
    int px0, pw;
    pane_rect(a, idx, &px0, &pw);
    int list_y = list_top();
    if (y < list_y) {
        if (y >= head_top() && y < head_top() + HEAD_H) {               /* a column's name in the header: sort by it */
            struct colhead ch = colhead_of(p, px0, pw, grid_of(a, idx).bar);
            int key = colhead_at(p, &ch, x);
            if (key >= 0)
                sort_by(a, p, key);
        }
        return;
    }
    struct grid g = grid_of(a, idx);
    if (g.bar && x >= px0 + pw - lm_metrics.scrollbar_width) {          /* the scroll bar */
        int ty, th;
        scrollbar_thumb(a, p, &ty, &th);
        int page = LM_MAX(g.lines - 1, 1);
        if (y >= ty && y < ty + th) {
            p->sb_drag = true;
            p->sb_grab = y - ty;
        } else {
            grid_scroll_to(p, &g, p->top / g.cols + (y < ty ? -page : page));
        }
        return;
    }
    int row = row_at(a, idx, x, y);
    if (row < 0) {
        if (a->dual && y < a->win.bh - bottom_h(a)) {                   /* the empty part of the list: the frame starts, the marks go */
            band_arm(a, idx, x, y);
            if (!(a->win.mods & (LM_MOD_CTRL | LM_MOD_SHIFT))) {
                marks_clear(p);
                a->win.redraw = true;
            }
        }
        return;
    }
    bool dbl = row == p->last_click_row && time_ms - p->last_click_ms < (uint32_t)lm_metrics.double_click_ms;
    p->last_click_ms = time_ms;
    p->last_click_row = row;
    a->click_unmarks = false;
    if (a->dual && (a->win.mods & (LM_MOD_CTRL | LM_MOD_SHIFT))) {      /* Ctrl: one file in or out; Shift: a run of them */
        if (a->win.mods & LM_MOD_SHIFT)
            mark_range(a, row, (a->win.mods & LM_MOD_CTRL) != 0);
        else
            mark_click(a, row);
        p->last_click_row = -1;                                         /* (never half of a double click) */
        return;
    }
    const struct entry *hit = row_entry(p, row);
    bool beside = a->dual && !dbl && !band_on_name(a, idx, row, x);
    if (beside)
        band_arm(a, idx, x, y);
    if (hit && hit->marked)
        a->click_unmarks = !dbl, a->drag_pane_clicked = idx;            /* (kept while it may be a drag; forgotten when let go) */
    else
        marks_clear(p);                                                 /* a plain click starts over */
    select_row(a, row);
    p->range_from = p->range_end = p->sel;
    if (!beside && !is_net(p->cwd) && row_entry(p, row)) {               /* a file or folder of this computer can be dragged out to another program */
        a->drag_armed = true;
        a->drag_pane = idx;
        a->drag_row = row;
        a->drag_x = x;
        a->drag_y = y;
    }
    if (dbl) {
        p->last_click_row = -1;
        open_selected(a);
    }
}

/* The middle button: closes a tab; on a folder or a place, opens it in a new tab. */
static void middle_click(struct app *a)
{
    int x = (int)a->px, y = (int)a->py;
    if (!a->dual || a->prompt != P_NONE || a->help)
        return;
    int i = place_at(a, x, y);
    if (i >= 0) {
        if (g_places[i].kind != FP_NETWORK || smb_available() || sftp_available())
            tab_behind(a, g_places[i].path);
        return;
    }
    if (y < TOOL_H || y >= a->win.bh - bottom_h(a) || (places_w(a) && x < body_x(a)) || (g_rails && x < RAILS_W))
        return;
    int idx = pane_at(a, x);
    if (g_tabs_h && y < TOOL_H + g_tabs_h) {
        tab_press(a, idx, 274);
        return;
    }
    if (pane_is_preview(a, idx))
        return;
    int row = row_at(a, idx, x, y);
    const struct entry *e = row >= 0 ? row_entry(&a->pane[idx], row) : NULL;
    if (e && e->dir && !e->broken) {
        char path[PATH_MAX];
        join_path(a->pane[idx].cwd, e->name, path, sizeof(path));
        if (a->act != idx) {
            a->act = idx;
            set_title(a);
        }
        tab_behind(a, path);
    }
}

/* The row of the list under the pointer (making its pane the active one), -1 when the pointer is not on a row; *in_list tells whether it is in a list at all. */
static int row_under_pointer(struct app *a, bool *in_list)
{
    int x = (int)a->px, y = (int)a->py;
    *in_list = false;
    if (hover_at(a, a->px, a->py) >= 0 || y < TOOL_H || y >= a->win.bh - bottom_h(a) || (places_w(a) && x < body_x(a)))
        return -1;
    int idx = pane_at(a, x);
    if (pane_is_preview(a, idx) || y < list_top())
        return -1;
    *in_list = true;
    if (idx != a->act) {
        a->act = idx;
        set_title(a);
    }
    int px0, pw;
    pane_rect(a, idx, &px0, &pw);
    if (grid_of(a, idx).bar && x >= px0 + pw - lm_metrics.scrollbar_width)
        return -1;
    return row_at(a, idx, x, y);
}

/* Appends `path` as a file: URI (percent-encoded) and a CR LF to `*buf`, which stays a string. */
static bool uri_append(char **buf, size_t *len, size_t *cap, const char *path)
{
    size_t need = *len + 7 + strlen(path) * 3 + 3;
    if (need > *cap) {
        size_t ncap = LM_MAX(need, *cap * 2);
        char *nb = realloc(*buf, ncap);
        if (!nb)
            return false;
        *buf = nb;
        *cap = ncap;
    }
    char *o = *buf + *len;
    memcpy(o, "file://", 7);
    o += 7;
    for (const unsigned char *p = (const unsigned char *)path; *p; p++) {
        if (isalnum(*p) || strchr("/-_.~", *p))
            *o++ = (char)*p;
        else
            o += sprintf(o, "%%%02X", *p);
    }
    *o++ = '\r';
    *o++ = '\n';
    *o = 0;
    *len = (size_t)(o - *buf);
    return true;
}

/* A file row was pressed and the pointer moved on with the button held: drag the marked files (if the pressed one is marked) or that one file out of the
 * window - a browser's upload page, another file manager - as a text/uri-list. The compositor ends it with the button. */
static void start_file_drag(struct app *a)
{
    a->drag_armed = false;
    a->click_unmarks = false;
    if (a->prompt != P_NONE || a->job || a->help || a->drag_pane < 0 || a->drag_pane > 1)
        return;
    struct pane *p = &a->pane[a->drag_pane];
    const struct entry *pressed = row_entry(p, a->drag_row);
    if (!pressed || is_net(p->cwd))
        return;
    char *uris = NULL, *text = NULL;
    size_t ulen = 0, ucap = 0, tlen = 0, tcap = 0;
    int count = 0;
    const char *first = NULL;
    bool take_marked = pressed->marked;
    for (int i = 0; i < p->n && count < 500; i++) {
        const struct entry *e = &p->e[i];
        if (take_marked ? !e->marked : e != pressed)
            continue;
        char full[PATH_MAX];
        join_path(p->cwd, e->name, full, sizeof(full));
        if (!uri_append(&uris, &ulen, &ucap, full))
            break;
        size_t fl = strlen(full);
        if (tlen + fl + 2 > tcap) {
            size_t ncap = LM_MAX(tlen + fl + 2, tcap * 2);
            char *nt = realloc(text, ncap);
            if (!nt)
                break;
            text = nt;
            tcap = ncap;
        }
        memcpy(text + tlen, full, fl);
        tlen += fl;
        text[tlen++] = '\n';
        text[tlen] = 0;
        if (!count)
            first = e->name;
        count++;
    }
    if (count > 0 && uris) {
        char label[96];
        if (count == 1)
            snprintf(label, sizeof(label), "%s", base_of(first));
        else
            snprintf(label, sizeof(label), trn("%d file", "%d files", count), count);
        if (!wlclip_drag_files(&a->clip, uris, text, label))
            msg(a, tr("This screen cannot drag files"));
    }
    free(uris);
    free(text);
}

/* Where files let go at (x, y) would land: the pane (the preview pane counts as the active one) and the row of a folder under the pointer, -1 for the pane's own
 * folder. False when the pointer is not over a list (the tool bar, the bottom bars). */
static bool drop_target(const struct app *a, double x, double y, int *pane, int *row)
{
    if (y < TOOL_H || y >= a->win.bh - bottom_h(a) || (places_w(a) && x < body_x(a)))
        return false;
    int idx = pane_at(a, (int)x);
    if (pane_is_preview(a, idx))
        idx = a->act;
    *pane = idx;
    *row = -1;
    const struct pane *p = &a->pane[idx];
    int px0, pw;
    pane_rect(a, idx, &px0, &pw);
    if (y >= list_top() && !(grid_of(a, idx).bar && x >= px0 + pw - lm_metrics.scrollbar_width)) {
        int r = row_at(a, idx, (int)x, (int)y);
        const struct entry *e = r >= 0 ? row_entry(p, r) : NULL;
        if (e && e->dir && !e->broken)
            *row = r;
    }
    return !p->found || *row >= 0;                                      /* (search results are no folder: only their folders take files) */
}

/* Something is dragged over the window (the desktop's icons, a browser's download): light the pane or folder that would take it. */
static void drag_over_event(struct wlclip *c, bool inside, double x, double y, void *data)
{
    (void)c;
    struct app *a = data;
    bool side = inside && in_places(a, (int)x, (int)y);
    if (side != a->drop_places) {
        a->drop_places = side;
        a->win.redraw = true;
    }
    bool on = inside && !side && drop_target(a, x, y, &a->drop_pane, &a->drop_row);
    if (on != a->drop_on || on)
        a->win.redraw = true;
    a->drop_on = on;
}

/* Files from another program were let go on the window: they are COPIED into the folder of the pane (or into the folder row under the pointer), as a
 * job with the progress bar. What is there already is not replaced; the files that are in that folder already are left out. */
static void drop_event(struct wlclip *c, char **paths, int n, double x, double y, void *data)
{
    struct app *a = data;
    a->drop_on = a->drop_places = false;
    a->win.redraw = true;
    if (in_places(a, (int)x, (int)y)) {                                 /* folders let go on the sidebar become places; nothing is copied or moved */
        int added = 0;
        for (int i = 0; i < n; i++) {
            struct stat st;
            if (stat(paths[i], &st) == 0 && S_ISDIR(st.st_mode)) {
                places_change(a, PC_ADD, paths[i]);
                added++;
            }
        }
        if (!added)
            msg(a, tr("Only folders can be places"));
        return;
    }
    int pane, row;
    if (!drop_target(a, x, y, &pane, &row))
        return;
    if (a->prompt != P_NONE || a->help || a->job) {
        msg(a, a->job ? tr("Busy: Esc cancels the running operation first") : tr("Finish the question first, then drop the files"));
        return;
    }
    struct pane *p = &a->pane[pane];
    char target[PATH_MAX];
    if (row >= 0)
        join_path(p->cwd, row_entry(p, row)->name, target, sizeof(target));
    else
        snprintf(target, sizeof(target), "%s", p->cwd);
    if (is_net(target) || in_trash(target)) {
        msg(a, "%s", is_net(target) ? tr("Files cannot be dropped on a network place") : tr("Files cannot be dropped into the trash"));
        return;
    }
    rep_drop_free(a);
    do_drop(a, paths, n, pane, target, c->drop_action != LM_DND_ACTION_COPY);       /* (Ctrl held = the compositor says copy) */
}

static void pointer_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    switch (op) {
    case LM_WL_POINTER_EVT_ENTER:
        a->px = lm_fixed_to_double(args[2].f);
        a->py = lm_fixed_to_double(args[3].f);
        a->hover = hover_at(a, a->px, a->py);
        w->redraw = true;
        break;
    case LM_WL_POINTER_EVT_LEAVE:
        a->drag_armed = false;
        wlrail_release(&a->ran[0]);
        a->hover = -1;
        w->redraw = true;
        break;
    case LM_WL_POINTER_EVT_MOTION:
        a->px = lm_fixed_to_double(args[1].f);
        a->py = lm_fixed_to_double(args[2].f);
        if (card_on(a) && a->win.card_drag) {                           /* the card is held by its title: it follows the pointer */
            struct wlcard c;
            int tx, ty, fy, fw;
            card_layout(a, &c, &tx, &ty, &fy, &fw);
            wlcard_drag_motion(w, &c, a->px, a->py);
            break;
        }
        a->hover = hover_at(a, a->px, a->py);
        term_pointer_moved(a);
        if (a->band.armed) {
            band_motion(a);
            w->redraw = true;
            break;
        }
        if (a->drag_armed) {
            double dx = a->px - a->drag_x, dy = a->py - a->drag_y;
            if (dx * dx + dy * dy >= 36.0) {
                start_file_drag(a);
                w->redraw = true;
                break;
            }
        }
        for (int i = 0; i < 2; i++)
            if (a->pane[i].sb_drag)
                scrollbar_drag(a, &a->pane[i], a->py);
        if (a->split_drag)
            a->split = LM_CLAMP((int)((a->px - body_x(a)) * 1000 / LM_MAX(w->bw - body_x(a), 1)), 150, 850);
        if (a->pv_sb_drag)
            pv_sb_drag_to(a, a->py);
        if (a->zoom_drag)
            zoom_to(a, a->px);
        if (a->tdrag.active)
            tab_drag_motion(a);
        if (a->pv_selecting && a->pv.md) {
            int ox, oy, body_h = w->bh - list_top() - bottom_h(a);
            if (a->py < list_top())                                     /* beyond the page: it scrolls on */
                a->pv.top = LM_CLAMP(a->pv.top - 24, 0, pv_max_top(a));
            else if (a->py >= list_top() + body_h)
                a->pv.top = LM_CLAMP(a->pv.top + 24, 0, pv_max_top(a));
            md_origin(a, a->pv_idx, &ox, &oy);
            md_sel_drag(a->pv.md, (int)a->px - ox, (int)a->py - oy);
        }
        w->redraw = true;                                               /* (the thumb lights up under the pointer) */
        break;
    case LM_WL_POINTER_EVT_BUTTON:
        a->clip.serial = args[0].u;
        a->clip.ptr_serial = args[0].u;
        if (term_button(a, args[2].u, args[3].u == 1)) {
            a->drag_armed = false;
            w->redraw = true;
            break;
        }
        if (args[2].u == 272 && args[3].u == 0) {
            a->drag_armed = false;
            if (a->band.armed) {
                if (a->band.on)
                    a->click_unmarks = false;                           /* (what the frame marked stays) */
                band_end(a);
                w->redraw = true;
            }
            if (a->click_unmarks) {
                a->click_unmarks = false;
                marks_clear(&a->pane[a->drag_pane_clicked]);
                w->redraw = true;
            }
        }
        if (a->tdrag.active && args[2].u == 272 && args[3].u == 0) {    /* a tab is let go */
            tab_drag_release(a);
            w->redraw = true;
            break;
        }
        if (args[2].u == 274 && args[3].u == 1 && !card_on(a)) {        /* BTN_MIDDLE */
            middle_click(a);
            w->redraw = true;
            break;
        }
        if (args[2].u == 275 || args[2].u == 276) {                     /* the mouse's side buttons: back and forward */
            if (args[3].u == 1 && a->prompt == P_NONE && !a->help && a->dual) {
                history_go(a, args[2].u == 275 ? -1 : 1);
                w->redraw = true;
            }
            break;
        }
        if (args[2].u == 273 && args[3].u == 1) {                       /* BTN_RIGHT while a text prompt is asking: Cut / Copy / Paste / Clear */
            if (a->prompt == P_NONE && !a->help && find_pane_at(a, (int)a->px, (int)a->py) >= 0) {      /* a search's field */
                find_press(a, (int)a->px, (int)a->py);
                if (find_keys(a)) {
                    a->menu_kind = 8;
                    wlwin_menu(w, wltext_menu(cur(a)->found->query));
                }
            } else if (a->prompt == P_NONE && !a->help && in_places(a, (int)a->px, (int)a->py)) {
                places_menu(a, (int)a->px, (int)a->py);
            } else if (a->prompt != P_NONE && !prompt_is_question(a->prompt) && a->prompt != P_NETPASS) {
                a->menu_kind = 0;
                wlwin_menu(w, wltext_menu(a->pbuf));
            } else if (a->prompt == P_NONE && !a->help && a->pv.kind == PV_MARKDOWN && a->pv.md && a->dual && pane_is_preview(a, pane_at(a, (int)a->px)) &&
                       a->py >= list_top() && a->py < w->bh - bottom_h(a) && a->px < w->bw - lm_metrics.scrollbar_width) {
                a->menu_kind = 3;                                       /* the page: Copy / Select all */
                wlwin_menu(w, md_sel_active(a->pv.md) ? tr("Copy\nSelect all") : tr("~Copy\nSelect all"));
                w->redraw = true;
            } else if (a->prompt == P_NONE && a->dual && !a->help && !a->job) {      /* a file's menu, or one for the empty part of the list */
                bool in_list;
                int row = row_under_pointer(a, &in_list);
                const struct entry *e = row >= 0 ? row_entry(cur(a), row) : NULL;
                if (in_list)
                    a->find_focus = false;
                if (e && cur(a)->found) {
                    if (!e->marked)
                        marks_clear(cur(a));
                    select_row(a, row);
                    a->menu_kind = 7;
                    wlwin_menu(w, e->dir ? tr("Open\n~Edit\nShow in its folder\nRename...\nCopy...\nMove...\nDelete...\nCompress...\nOpen in new tab") :
                                           tr("Open\nEdit\nShow in its folder\nRename...\nCopy...\nMove...\nDelete...\nCompress..."));
                } else if (in_list && cur(a)->found) {
                    a->menu_kind = 9;
                    wlwin_menu(w, tr("Search again\nIcons or list\nClose the search"));
                } else if (e) {
                    if (!e->marked)
                        marks_clear(cur(a));                            /* (the menu is this file's, not the marked ones') */
                    select_row(a, row);
                    a->menu_kind = 1;
                    wlwin_menu(w, e->dir && g_nav ? tr("Open\n~Edit\nRename...\nCopy...\nMove...\nDelete...\nNew folder...\nTerminal here\nCompress...\nAdd to Places\nOpen in new tab") :
                                  e->dir ? tr("Open\n~Edit\nRename...\nCopy...\nMove...\nDelete...\nNew folder...\nTerminal here\nCompress...") :
                                  lm_video_name(e->name) && !is_net(cur(a)->cwd) ?
                                           tr("Open\nEdit\nRename...\nCopy...\nMove...\nDelete...\nNew folder...\nTerminal here\nCompress...\nShare (H.264)...") :
                                  ext_is(e->name, "svg") || ext_is(e->name, "svgz") || ext_is(e->name, "ai") ?
                                           tr("Open\nEdit in Draw\nRename...\nCopy...\nMove...\nDelete...\nNew folder...\nTerminal here\nCompress...") :
                                           tr("Open\nEdit\nRename...\nCopy...\nMove...\nDelete...\nNew folder...\nTerminal here\nCompress..."));
                } else if (in_list) {
                    a->menu_kind = 2;                                   /* (Undo / Redo last: "~" greys out what there is not) */
                    char items[2 * NAME_MAX + 400], lab[2][NAME_MAX + 40];
                    for (int s = 0; s < 2; s++)
                        uact_label(a->nundo[s] ? a->undo[s][a->nundo[s] - 1] : NULL, lab[s], sizeof(lab[s]));
                    snprintf(items, sizeof(items), tr("%s\n%sUndo%s%s\n%sRedo%s%s"),
                             g_nav ? tr("New folder...\nTerminal here\nRead the folder again\nIcons or list\nAdd this folder to Places\nNew tab") :
                                     tr("New folder...\nTerminal here\nRead the folder again\nIcons or list"),
                             a->nundo[0] ? "" : "~", a->nundo[0] ? " " : "", a->nundo[0] ? lab[0] : "",
                             a->nundo[1] ? "" : "~", a->nundo[1] ? " " : "", a->nundo[1] ? lab[1] : "");
                    wlwin_menu(w, items);
                }
                w->redraw = true;
            }
            break;
        }
        if (card_on(a)) {                                               /* the card is modal: it takes every click */
            if (args[2].u == 272) {
                if (args[3].u == 1)
                    card_press(a);
                else {
                    a->cbtn_down = -1;
                    wlcard_drag_release(w);
                }
            }
            w->redraw = true;
            break;
        }
        if (args[2].u == 272 && args[3].u == 1) {
            if (a->help) {                                              /* a click closes the key list */
                a->help = false;
                w->redraw = true;
                break;
            }
            click(a, args[1].u);
        } else if (args[2].u == 272) {
            a->pane[0].sb_drag = a->pane[1].sb_drag = false;
            a->pv_sb_drag = false;
            a->zoom_drag = false;
            a->pv_selecting = false;
            wlrail_release(&a->ran[0]);
            if (a->split_drag) {
                a->split_drag = false;
                state_save(a);
            }
        }
        w->redraw = true;
        break;
    case LM_WL_POINTER_EVT_AXIS:
        if (args[1].u == 1 && pane_is_preview(a, pane_at(a, (int)a->px)) && a->pv.kind == PV_TABLE) {        /* the sideways wheel */
            scroll_table_x(a, args[2].f > 0 ? 4 : -4);
            break;
        }
        if (args[1].u == 0) {
            int lines = (int)(lm_fixed_to_double(args[2].f) / 15.0 * 3.0);
            if (lines == 0)
                lines = args[2].f > 0 ? 1 : -1;
            if (places_w(a) && a->px >= RAILS_W && a->px < body_x(a) && a->py >= TOOL_H) {
                a->places_top = LM_CLAMP(a->places_top + lines * 18, 0, places_max_top(a));
                w->redraw = true;
                break;
            }
            int idx = pane_at(a, (int)a->px);
            if (pane_is_preview(a, idx))
                scroll_preview(a, lines);
            else {
                struct pane *p = &a->pane[idx];
                struct grid g = grid_of(a, idx);
                if (p->view == VIEW_ICONS && (w->mods & LM_MOD_CTRL))   /* Ctrl+wheel: the icons' size */
                    set_isize(a, a->isize + (lines < 0 ? 8 : -8));
                else                                                    /* (the grid goes a line a notch, the list three) */
                    grid_scroll_to(p, &g, p->top / g.cols + (p->view == VIEW_ICONS ? (lines < 0 ? -1 : 1) : lines));
            }
            w->redraw = true;
        }
        break;
    }
}

/* "Compress...": the archiver in its new-archive mode with the marked files (else the file under the cursor). */
static void compress_selected(struct app *a)
{
    struct pane *p = cur(a);
    if (is_net(p->cwd)) {
        msg(a, tr("Compress works on files of this computer"));
        return;
    }
    char **argv = calloc((size_t)p->n + 4, sizeof(char *));
    char prog[PATH_MAX];
    if (!argv)
        return;
    sibling("mellagui-archive", prog, sizeof(prog));
    int n = 0;
    argv[n++] = prog;
    argv[n++] = "--new";
    int first = n;
    for (int i = 0; i < p->n; i++)
        if (p->e[i].marked) {
            char full[PATH_MAX];
            join_path(p->cwd, p->e[i].name, full, sizeof(full));
            argv[n++] = strdup(full);
        }
    if (n == first) {
        const struct entry *e = row_entry(p, p->sel);
        if (e) {
            char full[PATH_MAX];
            join_path(p->cwd, e->name, full, sizeof(full));
            argv[n++] = strdup(full);
        }
    }
    if (n > first) {
        pid_t pid = fork();
        if (pid == 0) {
            setsid();
            signal(SIGCHLD, SIG_DFL);
            int nul = open("/dev/null", O_RDWR);
            if (nul >= 0) {
                dup2(nul, 0);
                dup2(nul, 1);
                dup2(nul, 2);
            }
            execvp(prog, argv);
            _exit(127);
        }
        msg(a, pid > 0 ? trn("Opened the archiver with %d item", "Opened the archiver with %d items", n - first) : tr("cannot start the archiver"), n - first);
    }
    for (int i = first; i < n; i++)
        free(argv[i]);
    free(argv);
}

/* "Share (H.264)...": `mellagui-view --share FILE` in a child (ffmpeg takes about as long as the video); the copy "NAME-share.mp4" shows up in the
 * folder by itself when it is done (the folder is watched; until then only a hidden `.part` file is there). */
static void share_selected(struct app *a)
{
    const struct entry *e = row_entry(cur(a), cur(a)->sel);
    char full[PATH_MAX], prog[PATH_MAX], out[PATH_MAX];
    if (!e || e->dir || is_net(cur(a)->cwd))
        return;
    if (!ffpipe_available()) {
        msg(a, tr("Share needs ffmpeg with libx264"));
        return;
    }
    join_path(cur(a)->cwd, e->name, full, sizeof(full));
    if (!ffpipe_share_name(full, out, sizeof(out))) {
        msg(a, tr("no name for the copy"));
        return;
    }
    sibling("mellagui-view", prog, sizeof(prog));
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        signal(SIGCHLD, SIG_DFL);
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) {
            dup2(nul, 0);
            dup2(nul, 1);
            dup2(nul, 2);
        }
        execl(prog, prog, "--share", full, out, (char *)NULL);
        _exit(127);
    }
    const char *slash = strrchr(out, '/');
    msg(a, pid > 0 ? tr("Making %s for sharing (H.264) - it appears here when it is ready") : tr("cannot start the converter (%s)"), slash ? slash + 1 : out);
}

static void menu_event(struct wlwin *w, int index)
{
    struct app *a = w->data;
    int kind = a->menu_kind;
    a->menu_kind = 0;
    if (index < 0)
        return;
    if (kind == 1) {                                                    /* a file: the same as its keys */
        static const int fkey[8] = { -1, F_EDIT, F_RENAME, F_COPY, F_MOVE, F_DELETE, F_MKDIR, F_TERM };
        if (index == 0)
            open_selected(a);
        else if (index == 8)
            compress_selected(a);
        else if (index == 9 && row_entry(cur(a), cur(a)->sel) && !row_entry(cur(a), cur(a)->sel)->dir)
            share_selected(a);
        else if (index == 9 || index == 10) {
            const struct entry *e = row_entry(cur(a), cur(a)->sel);
            if (e && e->dir) {
                char path[PATH_MAX];
                join_path(cur(a)->cwd, e->name, path, sizeof(path));
                if (index == 9)
                    places_change(a, PC_ADD, path);
                else
                    tab_behind(a, path);
            }
        } else if (index < 8)
            press_fkey(a, fkey[index]);
    } else if (kind == 7 && cur(a)->found) {                            /* a hit */
        static const int fkey[7] = { -1, F_EDIT, -1, F_RENAME, F_COPY, F_MOVE, F_DELETE };
        const struct entry *e = row_entry(cur(a), cur(a)->sel);
        if (index == 0)
            open_selected(a);
        else if (index == 2)
            search_show(a);
        else if (index == 7)
            compress_selected(a);
        else if (index == 8 && e && e->dir) {
            char path[PATH_MAX];
            join_path(cur(a)->cwd, e->name, path, sizeof(path));
            tab_behind(a, path);
        } else if (index < 7)
            press_fkey(a, fkey[index]);
    } else if (kind == 8 && cur(a)->found) {                            /* a search's field */
        struct found *f = cur(a)->found;
        char was[sizeof(f->query)];
        snprintf(was, sizeof(was), "%s", f->query);
        wltext_menu_do(&a->clip, f->query, sizeof(f->query), index);
        if (strcmp(was, f->query))
            f->due = lm_mono_ms() + FIND_WAIT;
    } else if (kind == 9 && cur(a)->found) {
        if (index == 0)
            search_run(a, cur(a));
        else if (index == 1)
            toggle_view(a);
        else
            search_close(a, a->act);
    } else if (kind == 4 || kind == 5) {
        places_menu_do(a, kind, index);
    } else if (kind == 6) {
        if (a->tp)
            term_menu_do(a, index);
    } else if (kind == 3 && a->pv.md) {
        if (index == 0)
            md_copy_selection(a);
        else if (index == 1)
            md_sel_all(a->pv.md);
    } else if (kind == 2) {
        int nfix = g_nav ? 6 : 4;                                       /* the items before Undo / Redo */
        if (index == nfix || index == nfix + 1)
            do_undo(a, index == nfix + 1);
        else if (index == 0)
            press_fkey(a, F_MKDIR);
        else if (index == 1)
            press_fkey(a, F_TERM);
        else if (index == 2)
            reread(a);
        else if (index == 3)
            toggle_view(a);
        else if (index == 4)
            places_change(a, PC_ADD, cur(a)->cwd);
        else
            tab_new_here(a);
    } else if (a->prompt != P_NONE && !prompt_is_question(a->prompt)) {
        wltext_menu_do(&a->clip, a->pbuf, sizeof(a->pbuf), index);
    }
    w->redraw = true;
}

static bool media_key(uint32_t code)
{
    return code == MK_PLAYPAUSE || code == MK_PLAYCD || code == MK_STOPCD || code == MK_STOP || code == MK_NEXTSONG || code == MK_PREVSONG;
}

static bool modifier_key(uint32_t code)
{
    return code == KEY_LEFTSHIFT || code == KEY_RIGHTSHIFT || code == KEY_LEFTCTRL || code == KEY_RIGHTCTRL || code == KEY_LEFTALT || code == KEY_RIGHTALT ||
           code == KEY_LEFTMETA || code == KEY_RIGHTMETA || code == KEY_CAPSLOCK || code == KEY_NUMLOCK;
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    switch (op) {
    case LM_WL_KEYBOARD_EVT_KEY: {
        a->clip.serial = args[0].u;
        uint32_t code = args[2].u;
        if (args[3].u == 0) {
            if (a->rep_code == code)
                a->rep_code = 0;
            break;
        }
        if (code == KEY_F12 && g_nav && a->dual && a->prompt == P_NONE && !a->help && !card_on(a)) {      /* the terminal panel */
            if ((w->mods & LM_MOD_SHIFT) && a->term_on)
                a->term_focus = !a->term_focus;
            else
                term_toggle(a);
            a->rep_code = 0;
            w->redraw = true;
            return;
        }
        if (term_keys(a) && !media_key(code)) {
            term_key_press(a, code);
            if (a->rep_rate > 0 && !modifier_key(code)) {
                a->rep_code = code;
                a->rep_next = lm_mono_ms() + a->rep_delay;
            } else {
                a->rep_code = 0;
            }
            break;
        }
        switch (code) {                                                  /* the player keys of a multimedia keyboard */
        case MK_PLAYPAUSE: case MK_PLAYCD:
            snd_toggle(a);
            w->redraw = true;
            return;
        case MK_STOPCD: case MK_STOP:
            snd_stop(a);
            w->redraw = true;
            return;
        case MK_NEXTSONG: case MK_PREVSONG:
            a->snd_chain = a->snd_playing;                               /* what plays goes on with the neighbour file */
            handle_key(a, code == MK_NEXTSONG ? LM_KS_Down : LM_KS_Up);
            w->redraw = true;
            return;
        }
        uint32_t ks = lm_keymap_keysym(code, w->mods);
        handle_key(a, ks);
        w->redraw = true;
        bool movement = ks == LM_KS_Up || ks == LM_KS_Down || ks == LM_KS_Page_Up || ks == LM_KS_Page_Down;
        if (movement && a->rep_rate > 0) {
            a->rep_code = code;
            a->rep_next = lm_mono_ms() + a->rep_delay;
        } else {
            a->rep_code = 0;
        }
        break;
    }
    case LM_WL_KEYBOARD_EVT_ENTER:
        a->kbd_out = false;
        w->redraw = true;
        break;
    case LM_WL_KEYBOARD_EVT_LEAVE:
        a->kbd_out = true;
        a->rep_code = 0;
        w->redraw = true;
        break;
    case LM_WL_KEYBOARD_EVT_REPEAT_INFO:
        a->rep_rate = args[0].i;
        a->rep_delay = args[1].i;
        break;
    }
}

/* ---- self test ------------------------------------------------------------------------------------------------------------- */

static int bad;
#define CHECK(c, ...) do { if (!(c)) { fprintf(stderr, "selftest: line %d: ", __LINE__); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); bad++; } } while (0)

static void touch(const char *dir, const char *name, const char *content, size_t n)
{
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s/%s", dir, name);
    FILE *f = fopen(p, "wb");
    if (f) {
        fwrite(content, 1, n, f);
        fclose(f);
    }
}

static void write_file(const char *path, const char *content, size_t n)
{
    FILE *f = fopen(path, "wb");
    if (f) {
        fwrite(content, 1, n, f);
        fclose(f);
    }
}

static bool file_is(const char *path, const char *content)
{
    char buf[256];
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    return !strcmp(buf, content);
}

/* The navigation bar's steps, the history and the Places sidebar's lists. */
static void nav_selftest(void)
{
    static struct navbar nb;
    char *old = getenv("HOME") ? strdup(getenv("HOME")) : NULL;
    setenv("HOME", "/home/u", 1);
    crumbs_of("/home/u/a/b c", &nb);
    CHECK(nb.n == 3 && !strcmp(nb.c[0].label, "Home") && !strcmp(nb.c[2].label, "b c") && !strcmp(nb.c[1].path, "/home/u/a"), "home crumbs %d", nb.n);
    crumbs_of("/etc/x", &nb);
    CHECK(nb.n == 3 && !strcmp(nb.c[0].path, "/") && !strcmp(nb.c[1].path, "/etc") && !strcmp(nb.c[2].path, "/etc/x"), "root crumbs %d", nb.n);
    crumbs_of("/", &nb);
    CHECK(nb.n == 1, "the root alone %d", nb.n);
    crumbs_of("smb://nas/share/d", &nb);
    CHECK(nb.n == 4 && !strcmp(nb.c[0].path, "smb://") && !strcmp(nb.c[1].path, "smb://nas") && !strcmp(nb.c[3].path, "smb://nas/share/d"), "share crumbs %d %s", nb.n, nb.c[nb.n - 1].path);
    char shown[256], from[NAME_MAX + 1];
    head_path("/home/u/docs", 4000, shown, sizeof(shown));
    CHECK(!strcmp(shown, "~/docs"), "head path %s", shown);
    head_path("/home/uu/docs", 4000, shown, sizeof(shown));
    CHECK(!strcmp(shown, "/home/uu/docs"), "not inside home %s", shown);
    child_towards("/a", "/a/b/c", from, sizeof(from));
    CHECK(!strcmp(from, "b"), "child %s", from);
    child_towards("/a/b/c", "/a", from, sizeof(from));
    CHECK(!from[0], "no child downwards %s", from);
    struct history h = { 0 };
    history_add(&h, "/a");
    history_add(&h, "/a");
    history_add(&h, "/b");
    history_add(&h, "/c");
    CHECK(h.n == 3 && h.pos == 2, "history %d %d", h.n, h.pos);
    h.pos = 0;
    history_add(&h, "/d");
    CHECK(h.n == 2 && h.pos == 1 && !strcmp(h.at[1], "/d"), "what was ahead is forgotten %d %d", h.n, h.pos);
    for (int i = 0; i < HIST_MAX + 10; i++) {
        char d[32];
        snprintf(d, sizeof(d), "/n%d", i);
        history_add(&h, d);
    }
    CHECK(h.n == HIST_MAX && h.pos == HIST_MAX - 1, "history is bounded %d %d", h.n, h.pos);
    while (h.n)
        history_drop(&h, 0);

    char dir[] = "/tmp/mellagui-files-places-XXXXXX", path[PATH_MAX];
    if (mkdtemp(dir)) {
        const char *sub[] = { "Desktop", "Pildid", "Music" };
        for (int i = 0; i < 3; i++) {
            snprintf(path, sizeof(path), "%s/%s", dir, sub[i]);
            mkdir(path, 0700);
        }
        snprintf(path, sizeof(path), "%s/user-dirs.dirs", dir);
        FILE *f = fopen(path, "w");
        if (f) {
            fputs("# x\nXDG_PICTURES_DIR=\"$HOME/Pildid\"\nXDG_MUSIC_DIR=\"$HOME/\"\n", f);
            fclose(f);
        }
        struct fplace pl[8];
        int n = fplaces_user_dirs(dir, dir, pl, 8);
        CHECK(n == 2 && !strcmp(pl[0].label, "Desktop") && !strcmp(pl[1].label, "Pildid"), "user folders %d", n);
        snprintf(path, sizeof(path), "%s/mounts", dir);
        f = fopen(path, "w");
        if (f) {
            fprintf(f, "proc /proc proc rw 0 0\n/dev/sda1 / ext4 rw 0 0\n/dev/loop3 /snap/x squashfs ro 0 0\n/dev/sda2 /boot/efi vfat rw 0 0\n"
                       "/dev/sdb1 %s/Pildid ext4 rw 0 0\n/dev/sda1 /mnt/again ext4 rw 0 0\n", dir);
            fclose(f);
        }
        n = fplaces_disks(path, pl, 8);
        CHECK(n == 2 && !strcmp(pl[0].label, "System") && !strcmp(pl[1].label, "Pildid") && pl[0].total > 0, "disks %d", n);
        unlink(path);
        const char *own[] = { "Camera", "CCTV", "Pictures" };
        for (int i = 0; i < 3; i++) {
            snprintf(path, sizeof(path), "%s/%s", dir, own[i]);
            mkdir(path, 0700);
        }
        char pics[PATH_MAX], other[PATH_MAX];
        snprintf(pics, sizeof(pics), "%s/Pictures", dir);
        snprintf(other, sizeof(other), "%s/Music", dir);
        static const char *const vars[] = { "MELLAGUI_CAM_DIR", "MELLAGUI_CAM_VIDEO_DIR", "MELLAGUI_CCTV_DIR", "MELLAGUI_SHOT_DIR", "MELLAGUI_RECORD_DIR" };
        for (int i = 0; i < 5; i++)
            unsetenv(vars[i]);
        setenv("MELLAGUI_SHOT_DIR", pics, 1);                           /* (the usual place: not listed twice) */
        n = fplaces_app_dirs(dir, pl, 8);
        CHECK(n == 2 && pl[0].kind == FP_CAMERA && pl[1].kind == FP_CCTV, "own folders %d", n);
        setenv("MELLAGUI_CCTV_DIR", other, 1);
        n = fplaces_app_dirs(dir, pl, 8);
        CHECK(n == 2 && !strcmp(pl[1].path, other), "a folder named by the environment %d", n);
        unsetenv("MELLAGUI_CCTV_DIR");
        unsetenv("MELLAGUI_SHOT_DIR");
        for (int i = 2; i >= 0; i--) {
            snprintf(path, sizeof(path), "%s/%s", dir, own[i]);
            rmdir(path);
        }
        static struct fplaces_prefs pr, back;
        memset(&pr, 0, sizeof(pr));
        CHECK(fplaces_prefs_add(&pr, "/a b") == FPL_OK && fplaces_prefs_add(&pr, "/a b") == FPL_THERE && fplaces_prefs_add(&pr, "smb://nas/x") == FPL_OK, "adding");
        CHECK(fplaces_prefs_add(&pr, "relative") == FPL_BAD && fplaces_prefs_add(&pr, "/two\nlines") == FPL_BAD, "what cannot be a place");
        CHECK(fplaces_prefs_remove(&pr, "/a b") == FPL_OK && pr.nadd == 1 && pr.nhide == 0, "one of one's own is forgotten %d %d", pr.nadd, pr.nhide);
        CHECK(fplaces_prefs_remove(&pr, "/home") == FPL_OK && fplaces_prefs_hidden(&pr, "/home"), "another is hidden");
        snprintf(path, sizeof(path), "%s/deeper/places.conf", dir);
        CHECK(fplaces_prefs_save(path, &pr) == 0, "saved");
        fplaces_prefs_load(path, &back);
        CHECK(back.nadd == 1 && back.nhide == 1 && !strcmp(back.add[0], "smb://nas/x") && !strcmp(back.hide[0], "/home"), "read back %d %d", back.nadd, back.nhide);
        CHECK(fplaces_prefs_add(&back, "/home") == FPL_OK && back.nhide == 0 && back.nadd == 1, "adding a hidden place brings it back");
        fplaces_prefs_remove(&back, "/usr");
        fplaces_prefs_restore(&back);
        CHECK(back.nhide == 0, "restored");
        for (int i = back.nadd; i < FPLACES_PREF_MAX; i++) {
            char d[32];
            snprintf(d, sizeof(d), "/n%d", i);
            fplaces_prefs_add(&back, d);
        }
        CHECK(fplaces_prefs_add(&back, "/one-more") == FPL_FULL, "full");
        unlink(path);
        snprintf(path, sizeof(path), "%s/deeper", dir);
        rmdir(path);
        snprintf(path, sizeof(path), "%s/user-dirs.dirs", dir);
        unlink(path);
        for (int i = 0; i < 3; i++) {
            snprintf(path, sizeof(path), "%s/%s", dir, sub[i]);
            rmdir(path);
        }
        rmdir(dir);
    }
    if (old)
        setenv("HOME", old, 1);
    free(old);
}

/* The icon view's grid, its keys and its pictures. */
static void icons_selftest(void)
{
    static struct app a;
    memset(&a, 0, sizeof(a));
    a.dual = a.one = true;
    a.isize = 64;
    a.win.bw = 480;
    a.win.bh = list_top() + STATUS_H + FKEY_H + 3 * 110;
    a.rows_visible = 18;
    struct pane *p = &a.pane[0];
    snprintf(p->cwd, sizeof(p->cwd), "/x");
    p->view = VIEW_ICONS;
    for (int i = 0; i < 29; i++) {
        char nm[32];
        snprintf(nm, sizeof(nm), "f%02d.txt", i);
        add_entry(p, nm, false, false, false, 1, 1);
    }
    struct grid g = grid_of(&a, 0);
    CHECK(g.cols == 4 && g.lines == 3 && g.bar && grid_total(p, &g) == 8, "grid %d x %d bar %d", g.cols, g.lines, g.bar);
    select_row(&a, 0);
    select_line(&a, 1);
    CHECK(p->sel == 4 && p->top == 0, "down a line %d %d", p->sel, p->top);
    select_line(&a, -1);
    select_line(&a, -1);
    CHECK(p->sel == 0, "not above the first line %d", p->sel);
    select_row(&a, 29);
    CHECK(p->top == 20, "the last line is in sight %d", p->top);
    select_line(&a, 1);
    CHECK(p->sel == 29, "not below the last line %d", p->sel);
    select_row(&a, 27);
    select_line(&a, 1);
    CHECK(p->sel == 29, "a shorter last line: its last cell %d", p->sel);
    struct lm_rect r;
    CHECK(item_rect(&a, 0, p->top, &r) && row_at(&a, 0, r.x + r.w / 2, r.y + r.h / 2) == p->top, "a cell and back");
    CHECK(!item_rect(&a, 0, 0, &r), "a row that is scrolled away has no place");
    set_isize(&a, 1000);
    CHECK(a.isize == ISIZE_MAX, "size %d", a.isize);
    set_isize(&a, 0);
    CHECK(a.isize == ISIZE_MIN, "size %d", a.isize);
    p->view = VIEW_LIST;
    g = grid_of(&a, 0);
    CHECK(g.cols == 1 && g.lines == 18 && g.ch == ROW_H, "the list %d %d", g.cols, g.lines);
    entries_free(p);
    free(p->e);
    p->e = NULL;
    p->cap = 0;

    char lines[2][NAME_MAX + 4];
    CHECK(label_wrap("a", 80, lines[0], lines[1], sizeof(lines[0])) == 1 && label_wrap("a very long name of a file that cannot fit.txt", 80, lines[0], lines[1], sizeof(lines[0])) == 2 && strstr(lines[1], ".."), "labels %s", lines[1]);
    CHECK(entry_fic(&(struct entry){ .name = "x.PDF" }) == FIC_PDF && entry_fic(&(struct entry){ .name = "x.c" }) == FIC_CODE && entry_fic(&(struct entry){ .name = "x.png" }) == FIC_IMAGE, "kinds");

    char dir[] = "/tmp/mellagui-files-thumbs-XXXXXX", path[PATH_MAX], bad_path[PATH_MAX];
    if (mkdtemp(dir)) {
        snprintf(path, sizeof(path), "%s/p.ppm", dir);
        snprintf(bad_path, sizeof(bad_path), "%s/bad.png", dir);
        FILE *f = fopen(path, "wb");
        if (f) {
            fputs("P6\n2 2\n255\n", f);
            for (int i = 0; i < 4; i++)
                fwrite("\xff\x00\x00", 1, 3, f);
            fclose(f);
        }
        f = fopen(bad_path, "wb");
        if (f) {
            fputs("not a picture", f);
            fclose(f);
        }
        const uint32_t *px = NULL;
        for (int i = 0; i < 500 && !px; i++) {
            fthumb_frame();
            px = fthumb_get(path, 1, 23, 32);
            fthumb_get(bad_path, 1, 13, 32);
            usleep(2000);
        }
        CHECK(px && px[16 * 32 + 16] == 0xffff0000u, "a picture's small copy %08x", px ? px[16 * 32 + 16] : 0);
        for (int i = 0; i < 500; i++) {
            fthumb_frame();
            fthumb_get(bad_path, 1, 13, 32);
            if (!fthumb_busy())
                break;
            usleep(2000);
        }
        CHECK(!fthumb_get(bad_path, 1, 13, 32) && fthumb_count() == 1, "what is no picture has none %d", fthumb_count());
        unlink(path);
        unlink(bad_path);
        rmdir(dir);
    }
}

/* The tabs of a pane: adding, switching, moving, closing, to the other pane. */
static void tabs_selftest(void)
{
    static struct app a;
    memset(&a, 0, sizeof(a));
    a.dual = true;
    a.ino_fd = -1;
    a.win.bw = 800;
    a.win.bh = 400;
    a.rows_visible = 10;
    char dir[] = "/tmp/mellagui-files-tabs-XXXXXX", d[3][PATH_MAX];
    if (!mkdtemp(dir))
        return;
    for (int i = 0; i < 3; i++) {
        snprintf(d[i], sizeof(d[i]), "%s/%c", dir, 'a' + i);
        mkdir(d[i], 0700);
    }
    go_to(&a, &a.pane[0], d[0], NULL);
    go_to(&a, &a.pane[1], dir, NULL);
    CHECK(tab_count(&a, 0) == 1 && g_tabs_h == 0, "one tab, no strip");
    tab_new_here(&a);
    CHECK(tab_count(&a, 0) == 2 && a.tabs[0].cur == 1 && g_tabs_h == WLTABS_H && !strcmp(a.pane[0].cwd, d[0]), "a new tab %d %d", tab_count(&a, 0), a.tabs[0].cur);
    CHECK(fkeys_y(&a) == a.win.bh - FKEY_H && side_bottom(&a) == a.win.bh - STATUS_H - FKEY_H, "without the navigation bar the function keys are the last line %d", fkeys_y(&a));
    g_nav = true;
    CHECK(fkeys_y(&a) == a.win.bh - STATUS_H - FKEY_H && side_bottom(&a) == a.win.bh - STATUS_H && fkeys_below(&a) == 0, "with it they are under the two panes %d", fkeys_y(&a));
    a.one = true;
    CHECK(fkeys_y(&a) == -1 && bottom_h(&a) == STATUS_H, "and only while there are two %d", fkeys_y(&a));
    a.one = false;
    g_nav = false;
    go_to(&a, &a.pane[0], d[1], NULL);
    tab_switch(&a, 0, 0);
    CHECK(!strcmp(a.pane[0].cwd, d[0]) && a.hist[0].n == 1, "each tab has its folder and history %d", a.hist[0].n);
    tab_step(&a, 1);
    CHECK(!strcmp(a.pane[0].cwd, d[1]) && a.hist[0].n == 2, "and keeps them %d", a.hist[0].n);
    tab_behind(&a, d[2]);
    CHECK(tab_count(&a, 0) == 3 && a.tabs[0].cur == 1 && !strcmp(tab_dir(&a, 0, 2), d[2]), "behind");
    tab_move(&a, 0, 2, 0);
    CHECK(a.tabs[0].cur == 2 && !strcmp(tab_dir(&a, 0, 0), d[2]) && !strcmp(tab_dir(&a, 0, 1), d[0]) && !strcmp(tab_dir(&a, 0, 2), d[1]), "moved %d", a.tabs[0].cur);
    tab_move(&a, 0, 2, 0);
    CHECK(a.tabs[0].cur == 0 && !strcmp(tab_dir(&a, 0, 1), d[2]), "the shown one moved %d", a.tabs[0].cur);
    static char text[sizeof(g_state_last)];
    state_text(&a, text, sizeof(text));
    CHECK(strstr(text, "tabat0=0\n") && strstr(text, d[2]), "the tabs are remembered");
    tab_to_other(&a, 0, 1);
    CHECK(tab_count(&a, 0) == 2 && tab_count(&a, 1) == 2 && a.act == 1 && !strcmp(a.pane[1].cwd, d[2]), "to the other pane %d %d", tab_count(&a, 0), tab_count(&a, 1));
    tab_close(&a, 1, a.tabs[1].cur);
    CHECK(tab_count(&a, 1) == 1 && !strcmp(a.pane[1].cwd, dir), "closing the shown one shows a neighbour");
    tab_close(&a, 1, 0);
    CHECK(tab_count(&a, 1) == 1, "the last one stays");
    tab_close(&a, 0, 1);
    CHECK(tab_count(&a, 0) == 1 && g_tabs_h == 0 && !strcmp(a.pane[0].cwd, d[1]), "one again, the strip goes");
    a.act = 0;
    for (int i = 0; i < TAB_MAX + 2; i++)
        tab_behind(&a, d[0]);
    CHECK(tab_count(&a, 0) == TAB_MAX, "at most %d", tab_count(&a, 0));
    while (tab_count(&a, 0) > 1)
        tab_close(&a, 0, tab_count(&a, 0) - 1);
    for (int i = 0; i < 2; i++) {
        entries_free(&a.pane[i]);
        free(a.pane[i].e);
        while (a.hist[i].n)
            history_drop(&a.hist[i], 0);
        rmdir(d[i]);
    }
    rmdir(d[2]);
    rmdir(dir);
    g_tabs_h = 0;
}

/* The walk of pane 0 to its end (the selftest has no loop). */
static void search_wait(struct app *a)
{
    for (int i = 0; i < 500 && (a->pane[0].found->run || a->pane[0].found->due); i++) {
        search_tick(a);
        usleep(10000);
    }
}

static int hit_row(const struct pane *p, const char *name)
{
    for (int r = 0; r < rows(p); r++)
        if (!strcmp(row_name(p, r), name))
            return r;
    return -1;
}

static void find_selftest(void)
{
    CHECK(fsearch_name_fits("\xc3\x9clevaade.txt", "\xc3\xbcleva"), "an Estonian capital");
    CHECK(fsearch_name_fits("\xc5\xa0OKOLAAD", "\xc5\xa1oko") && fsearch_name_fits("\xc3\x95un", "\xc3\xb5UN"), "S with a caron, O with a tilde");
    CHECK(fsearch_name_fits("report-07.TXT", "*.txt") && fsearch_name_fits("report-07.txt", "report-??.t*") && !fsearch_name_fits("report-7.txt", "report-??.*"), "patterns");
    CHECK(fsearch_name_fits("a.\xc3\xb5", "?.?") && !fsearch_name_fits("notes.txt", "*.tx") && !fsearch_name_fits("x", ""), "? is one character, the whole name has to fit");
    static struct app a;
    memset(&a, 0, sizeof(a));
    a.dual = true;
    a.ino_fd = -1;
    a.sync_jobs = true;
    a.win.bw = 800;
    a.win.bh = 400;
    a.rows_visible = 10;
    char dir[] = "/tmp/mellagui-files-find-XXXXXX", path[PATH_MAX];
    if (!mkdtemp(dir))
        return;
    static const char *const folders[] = { "one", "one/two", ".dot", "to" };
    for (int i = 0; i < 4; i++) {
        snprintf(path, sizeof(path), "%s/%s", dir, folders[i]);
        mkdir(path, 0700);
    }
    touch(dir, "zebra.txt", "nothing\n", 8);
    touch(dir, "one/two/Zebra-2.log", "x\n", 2);
    touch(dir, ".dot/zebra.hidden", "x\n", 2);
    touch(dir, "one/notes.md", "first\nthe \xc3\x9cKS word\tis here\n", 28);
    touch(dir, "one/blob.bin", "\xc3\xbcks\0\xc3\xbcks", 9);
    snprintf(path, sizeof(path), "%s/one/loop", dir);
    CHECK(symlink(dir, path) == 0, "a link back up");
    go_to(&a, &a.pane[0], dir, NULL);
    go_to(&a, &a.pane[1], dir, NULL);
    search_open(&a);
    struct pane *p = &a.pane[0];
    CHECK(p->found && find_keys(&a) && p->n == 0 && !has_up(p) && g_find_h == FIND_H, "an empty search");
    snprintf(p->found->query, sizeof(p->found->query), "zebra");
    search_run(&a, p);
    search_wait(&a);
    CHECK(p->n == 2 && hit_row(p, "zebra.txt") >= 0 && hit_row(p, "one/two/Zebra-2.log") >= 0, "by name, below, not in hidden folders: %d", p->n);
    CHECK(!strcmp(row_name(p, 0), "one/two/Zebra-2.log"), "sorted by the last part: %s", row_name(p, 0));
    a.show_hidden = true;
    search_run(&a, p);
    search_wait(&a);
    CHECK(p->n == 3 && hit_row(p, ".dot/zebra.hidden") >= 0, "hidden ones when they are shown: %d", p->n);
    a.show_hidden = false;
    snprintf(p->found->query, sizeof(p->found->query), "\xc3\xbcks");
    search_run(&a, p);
    search_wait(&a);
    CHECK(p->n == 0, "no such name: %d", p->n);
    p->found->contents = true;
    search_run(&a, p);
    search_wait(&a);
    CHECK(p->n == 1 && !strcmp(p->e[0].name, "one/notes.md") && p->e[0].note && !strcmp(p->e[0].note, "line 2: the \xc3\x9cKS word is here"),
          "in the contents, not in a binary file: %d %s", p->n, p->n && p->e[0].note ? p->e[0].note : "-");
    /* operations on hits: a copy arrives under its last part, two of one name do not collide, a renamed folder takes its hits along */
    p->found->contents = false;
    snprintf(p->found->query, sizeof(p->found->query), "t");
    search_run(&a, p);
    search_wait(&a);
    int two = hit_row(p, "one/two");
    CHECK(two >= 0 && hit_row(p, "to") >= 0, "folders are found too");
    for (int i = 0; i < p->n; i++)
        p->e[i].marked = !strcmp(p->e[i].name, "one/two") || !strcmp(p->e[i].name, "zebra.txt");
    snprintf(path, sizeof(path), "%s/to", dir);
    do_copy_move(&a, path, false);
    snprintf(path, sizeof(path), "%s/to/two/Zebra-2.log", dir);
    CHECK(exists_any(path), "a folder further down is copied under its own name");
    snprintf(path, sizeof(path), "%s/to/zebra.txt", dir);
    CHECK(exists_any(path), "and the file beside it");
    p->sel = hit_row(p, "one/two");
    do_rename(&a, "duo");
    snprintf(path, sizeof(path), "%s/one/duo", dir);
    CHECK(exists_any(path) && hit_row(p, "one/duo") == p->sel && p->found, "renamed where it lies: %s", row_name(p, p->sel));
    p->sel = hit_row(p, "one/notes.md");
    search_show(&a);
    CHECK(!p->found && !strcmp(row_name(p, p->sel), "notes.md") && strstr(p->cwd, "/one") && g_find_h == 0, "a hit in its folder: %s %s", p->cwd, row_name(p, p->sel));
    search_open(&a);
    snprintf(p->found->query, sizeof(p->found->query), "notes");
    search_run(&a, p);
    search_wait(&a);
    CHECK(p->n == 1, "again: %d", p->n);
    snprintf(path, sizeof(path), "%s/one/notes.md", dir);
    unlink(path);
    reread(&a);
    CHECK(p->found && p->n == 0, "what is gone leaves the list: %d", p->n);
    go_up(&a);
    CHECK(!p->found && strstr(p->cwd, "/one"), "back where the search began: %s", p->cwd);
    search_open(&a);                                                    /* a search that is walked away from */
    snprintf(p->found->query, sizeof(p->found->query), "e");
    p->found->home = false;
    search_run(&a, p);
    search_close(&a, 0);
    CHECK(!p->found, "left while it runs");
    for (int i = 0; i < 2; i++) {
        entries_free(&a.pane[i]);
        free(a.pane[i].e);
        while (a.hist[i].n)
            history_drop(&a.hist[i], 0);
    }
    remove_tree(dir, 0, path, sizeof(path));
}

/* Puts the cursor of pane `i` on `name` (no marks) and makes it the active pane. */
static void undo_pick(struct app *a, int i, const char *name)
{
    a->act = i;
    for (int k = 0; k < a->pane[i].n; k++)
        a->pane[i].e[k].marked = false;
    int r = hit_row(&a->pane[i], name);
    if (r >= 0)
        a->pane[i].sel = r;
}

static bool exists_at(const char *dir, const char *name)
{
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s/%s", dir, name);
    return access(p, F_OK) == 0;
}

static void undo_selftest(void)
{
    static struct app a;
    memset(&a, 0, sizeof(a));
    a.dual = true;
    a.ino_fd = -1;
    a.sync_jobs = true;
    a.win.bw = 800;
    a.win.bh = 400;
    a.rows_visible = 10;
    char dir[] = "/tmp/mellagui-files-undo-XXXXXX", L[PATH_MAX], R[PATH_MAX], xdg[PATH_MAX], tf[PATH_MAX + 16], p[PATH_MAX + 32];
    if (!mkdtemp(dir))
        return;
    snprintf(L, sizeof(L), "%s/left", dir);
    snprintf(R, sizeof(R), "%s/right", dir);
    snprintf(xdg, sizeof(xdg), "%s/data", dir);
    snprintf(tf, sizeof(tf), "%s/Trash/files", xdg);
    mkdir(L, 0755);
    mkdir(R, 0755);
    setenv("XDG_DATA_HOME", xdg, 1);
    touch(L, "a.txt", "aaa", 3);
    touch(L, "b.txt", "bbb", 3);
    touch(L, "c.txt", "ccc", 3);
    go_to(&a, &a.pane[0], L, NULL);
    go_to(&a, &a.pane[1], R, NULL);

    do_undo(&a, false);
    CHECK(strstr(a.msg, "Nothing to undo"), "an empty history: %s", a.msg);
    do_undo(&a, true);
    CHECK(strstr(a.msg, "Nothing to redo"), "nothing to redo: %s", a.msg);

    /* rename: Ctrl+Z gives the old name back, Ctrl+Y the new one, the cursor follows */
    undo_pick(&a, 0, "a.txt");
    do_rename(&a, "renamed.txt");
    CHECK(exists_at(L, "renamed.txt") && !exists_at(L, "a.txt") && a.nundo[0] == 1, "renamed, one step to undo (%d)", a.nundo[0]);
    do_undo(&a, false);
    CHECK(exists_at(L, "a.txt") && !exists_at(L, "renamed.txt") && strstr(a.msg, "Undone: rename of a.txt") && a.nundo[0] == 0 && a.nundo[1] == 1,
          "rename undone: %s", a.msg);
    CHECK(!strcmp(row_name(&a.pane[0], a.pane[0].sel), "a.txt"), "the cursor is on the old name (%s)", row_name(&a.pane[0], a.pane[0].sel));
    do_undo(&a, true);
    CHECK(exists_at(L, "renamed.txt") && !exists_at(L, "a.txt") && strstr(a.msg, "Redone: rename of a.txt") && a.nundo[0] == 1 && a.nundo[1] == 0,
          "rename redone: %s", a.msg);
    do_undo(&a, false);

    /* a new operation forgets what could be redone */
    undo_pick(&a, 0, "a.txt");
    do_rename(&a, "x.txt");
    do_undo(&a, false);
    CHECK(a.nundo[1] == 1, "one to redo");
    undo_pick(&a, 0, "b.txt");
    do_rename(&a, "y.txt");
    CHECK(a.nundo[1] == 0 && a.nundo[0] == 1, "a new rename empties the redo list (%d %d)", a.nundo[0], a.nundo[1]);
    do_undo(&a, false);

    /* copy: the undo puts the copy in the trash (not deleted), the original stays; redo copies again */
    undo_pick(&a, 0, "a.txt");
    do_copy_move(&a, R, false);
    CHECK(exists_at(R, "a.txt") && exists_at(L, "a.txt"), "copied: %s", a.msg);
    do_undo(&a, false);
    CHECK(!exists_at(R, "a.txt") && exists_at(L, "a.txt") && exists_at(tf, "a.txt") && strstr(a.msg, "Undone: copy of a.txt (the copy is in the trash)"),
          "copy undone: %s", a.msg);
    do_undo(&a, true);
    snprintf(p, sizeof(p), "%s/a.txt", R);
    CHECK(file_is(p, "aaa") && strstr(a.msg, "Redone: copy"), "copy redone: %s", a.msg);
    snprintf(p, sizeof(p), "%s/a.txt", tf);                               /* (the trash is cleaned for the next steps) */
    unlink(p);
    snprintf(p, sizeof(p), "%s/Trash/info/a.txt.trashinfo", xdg);
    unlink(p);
    snprintf(p, sizeof(p), "%s/a.txt", R);
    unlink(p);
    hist_clear(&a, 0);
    reread(&a);

    /* move of two marked files: both go back with one Ctrl+Z, the marks of the pane are left alone by an undo */
    a.act = 0;
    for (int k = 0; k < a.pane[0].n; k++)
        a.pane[0].e[k].marked = !strcmp(a.pane[0].e[k].name, "b.txt") || !strcmp(a.pane[0].e[k].name, "c.txt");
    do_copy_move(&a, R, true);
    CHECK(exists_at(R, "b.txt") && exists_at(R, "c.txt") && !exists_at(L, "b.txt") && !exists_at(L, "c.txt"), "moved two: %s", a.msg);
    a.pane[0].e[0].marked = true;
    do_undo(&a, false);
    CHECK(exists_at(L, "b.txt") && exists_at(L, "c.txt") && !exists_at(R, "b.txt") && strstr(a.msg, "Undone: move of 2 items"), "move undone: %s", a.msg);
    CHECK(count_marked(&a.pane[0]) == 1, "the marks stay (%d)", count_marked(&a.pane[0]));
    do_undo(&a, true);
    CHECK(exists_at(R, "b.txt") && exists_at(R, "c.txt") && !exists_at(L, "c.txt"), "move redone: %s", a.msg);

    /* the old place is taken again: nothing is replaced, the rest is done, the step is forgotten */
    touch(L, "b.txt", "new b", 5);
    do_undo(&a, false);
    snprintf(p, sizeof(p), "%s/b.txt", L);
    CHECK(file_is(p, "new b") && exists_at(R, "b.txt") && exists_at(L, "c.txt") && strstr(a.msg, "Undid 1 of 2") && strstr(a.msg, "not replaced"),
          "a taken name is not replaced: %s", a.msg);
    CHECK(a.nundo[0] == 0 && a.nundo[1] == 1 && a.undo[1][0]->n == 1, "only what was done can be redone");
    hist_clear(&a, 1);

    /* a new folder with folders on the way: undo removes what was made while it is empty */
    a.act = 1;
    do_mkdir(&a, "n1/n2");
    CHECK(exists_at(R, "n1/n2") && a.nundo[0] == 1 && a.undo[0][0]->n == 2, "two folders made");
    do_undo(&a, false);
    CHECK(!exists_at(R, "n1") && strstr(a.msg, "Undone: new folder n2"), "new folder undone: %s", a.msg);
    do_undo(&a, true);
    CHECK(exists_at(R, "n1/n2"), "new folder redone: %s", a.msg);
    touch(R, "n1/n2/keep.txt", "k", 1);
    do_undo(&a, false);
    CHECK(exists_at(R, "n1/n2/keep.txt") && strstr(a.msg, "not empty") && a.nundo[0] == 0 && a.nundo[1] == 0, "a folder with something in it stays: %s", a.msg);
    do_mkdir(&a, "n1/n3");                                                /* (n1 is there: only n3 is ours) */
    CHECK(a.nundo[0] == 1 && a.undo[0][0]->n == 1, "only what was made is recorded");
    do_undo(&a, false);
    CHECK(exists_at(R, "n1") && !exists_at(R, "n1/n3"), "n1 stays");

    /* delete to the trash: Ctrl+Z puts it back (the info file goes), redo trashes it again under a new name */
    go_to(&a, &a.pane[0], L, NULL);
    undo_pick(&a, 0, "c.txt");
    do_delete(&a, false);
    CHECK(!exists_at(L, "c.txt") && exists_at(tf, "c.txt"), "trashed: %s", a.msg);
    do_undo(&a, false);
    snprintf(p, sizeof(p), "%s/Trash/info/c.txt.trashinfo", xdg);
    CHECK(exists_at(L, "c.txt") && !exists_at(tf, "c.txt") && access(p, F_OK) != 0 && strstr(a.msg, "Undone: delete of c.txt"), "trash undone: %s", a.msg);
    CHECK(!strcmp(row_name(&a.pane[0], a.pane[0].sel), "c.txt"), "the cursor is on it (%s)", row_name(&a.pane[0], a.pane[0].sel));
    touch(tf, "c.txt", "squatter", 8);                                    /* the old name in the trash is taken: redo gets another */
    do_undo(&a, true);
    CHECK(!exists_at(L, "c.txt") && exists_at(tf, "c.txt.2") && a.nundo[0] == 1 && strstr(a.undo[0][0]->it[0].to, "c.txt.2"), "trash redone: %s", a.msg);
    do_undo(&a, false);
    snprintf(p, sizeof(p), "%s/c.txt", L);
    CHECK(file_is(p, "ccc") && !exists_at(tf, "c.txt.2"), "and undone under its new name: %s", a.msg);
    snprintf(p, sizeof(p), "%s/c.txt", tf);
    unlink(p);

    /* put back from the trash: undo trashes it again, redo puts it back again */
    undo_pick(&a, 0, "c.txt");
    do_delete(&a, false);
    go_to(&a, &a.pane[0], tf, NULL);
    undo_pick(&a, 0, "c.txt");
    do_restore(&a);
    CHECK(exists_at(L, "c.txt") && !exists_at(tf, "c.txt") && a.nundo[0] == 2 && a.undo[0][1]->kind == U_RESTORE, "put back: %s", a.msg);
    do_undo(&a, false);
    CHECK(!exists_at(L, "c.txt") && exists_at(tf, "c.txt") && strstr(a.msg, "Undone: put back of c.txt"), "put back undone: %s", a.msg);
    do_undo(&a, true);
    CHECK(exists_at(L, "c.txt") && !exists_at(tf, "c.txt") && strstr(a.msg, "Redone: put back"), "put back redone: %s", a.msg);
    hist_clear(&a, 0);
    hist_clear(&a, 1);

    /* a delete for good and a replaced file are not recorded */
    go_to(&a, &a.pane[0], L, NULL);
    undo_pick(&a, 0, "c.txt");
    do_delete(&a, true);
    CHECK(!exists_at(L, "c.txt") && a.nundo[0] == 0, "a delete for good cannot be undone (%d)", a.nundo[0]);
    touch(R, "y.txt", "old", 3);
    touch(L, "y.txt", "new", 3);
    reread(&a);
    undo_pick(&a, 0, "y.txt");
    a.rep_mode = REP_REPLACE;
    do_copy_move(&a, R, false);
    a.rep_mode = REP_ASK;
    snprintf(p, sizeof(p), "%s/y.txt", R);
    CHECK(file_is(p, "new") && a.nundo[0] == 0, "a replace is not recorded (%d)", a.nundo[0]);

    /* the list keeps the newest UNDO_MAX steps */
    undo_pick(&a, 0, "y.txt");
    for (int k = 0; k < UNDO_MAX + 6; k++)
        do_rename(&a, k % 2 ? "y.txt" : "z.txt");
    CHECK(a.nundo[0] == UNDO_MAX, "at most %d steps (%d)", UNDO_MAX, a.nundo[0]);
    char lab[NAME_MAX + 40];
    uact_label(a.undo[0][UNDO_MAX - 1], lab, sizeof(lab));
    CHECK(!strcmp(lab, "rename of z.txt"), "the newest is last: %s", lab);
    while (a.nundo[0])
        do_undo(&a, false);
    CHECK(exists_at(L, "y.txt") && !exists_at(L, "z.txt"), "every step undone in turn");

    hist_clear(&a, 0);
    hist_clear(&a, 1);
    for (int i = 0; i < 2; i++) {
        entries_free(&a.pane[i]);
        free(a.pane[i].e);
        while (a.hist[i].n)
            history_drop(&a.hist[i], 0);
    }
    char cmd[PATH_MAX + 32];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
    if (system(cmd) != 0) {}
}

static int selftest(void)
{
    char out[PATH_MAX];
    {
        struct netpath np;
        CHECK(net_parse("smb://nas/data/a/b", &np) && np.level == 2 && !strcmp(np.conn, "nas") && !strcmp(np.share, "data") && !strcmp(np.dir, "a/b"), "net_parse");
        CHECK(net_parse("smb://", &np) && np.level == 0 && net_parse("smb://nas", &np) && np.level == 1 && net_parse("smb://nas/data/", &np) && np.level == 2 && !np.dir[0], "net_parse levels");
        net_parent("smb://nas/data/a/b", out, sizeof(out));
        CHECK(!strcmp(out, "smb://nas/data/a"), "net_parent: %s", out);
        net_parent("smb://nas/data/a", out, sizeof(out));
        net_parent(out, out, sizeof(out));
        CHECK(!strcmp(out, "smb://nas"), "net_parent to the server: %s", out);
        net_parent("smb://nas", out, sizeof(out));
        CHECK(!strcmp(out, "smb://"), "net_parent to the list: %s", out);
        join_path("smb://", "nas", out, sizeof(out));
        CHECK(!strcmp(out, "smb://nas"), "join in the list: %s", out);
        join_path("smb://nas/data", "x y", out, sizeof(out));
        CHECK(!strcmp(out, "smb://nas/data/x y"), "join in a share: %s", out);
        join_path("smb://nas/data/x", "..", out, sizeof(out));
        CHECK(!strcmp(out, "smb://nas/data"), "join ..: %s", out);
        CHECK(net_parse("sftp://nas", &np) && np.sftp && np.level == 1 && !strcmp(np.conn, "nas"), "sftp level 1");
        CHECK(net_parse("sftp://nas/", &np) && np.sftp && np.level == 2 && !np.dir[0], "sftp root");
        CHECK(net_parse("sftp://nas:2222/home/me/x/", &np) && np.level == 2 && !strcmp(np.conn, "nas:2222") && !strcmp(np.dir, "home/me/x"), "sftp path");
        net_parent("sftp://nas/home/me", out, sizeof(out));
        CHECK(!strcmp(out, "sftp://nas/home"), "sftp parent: %s", out);
        net_parent("sftp://nas/home", out, sizeof(out));
        CHECK(!strcmp(out, "sftp://nas/"), "sftp parent to the root: %s", out);
        net_parent("sftp://nas/", out, sizeof(out));
        CHECK(!strcmp(out, "smb://"), "sftp root to the list: %s", out);
        join_path("sftp://nas/", "etc", out, sizeof(out));
        CHECK(!strcmp(out, "sftp://nas/etc"), "sftp join in the root: %s", out);
        join_path("sftp://nas/etc", "ssh", out, sizeof(out));
        CHECK(!strcmp(out, "sftp://nas/etc/ssh"), "sftp join: %s", out);
        join_path("smb://", "nas" SFTP_TAG, out, sizeof(out));
        CHECK(!strcmp(out, "sftp://nas"), "the list's tagged name opens the SSH server: %s", out);
        join_path("smb://nas/data", "/home", out, sizeof(out));
        CHECK(!strcmp(out, "/home"), "an absolute local path leaves the network: %s", out);
        CHECK(smb_selftest() == 0, "smb selftest");
        CHECK(sftp_selftest() == 0, "sftp selftest");
        char tmpf[] = "/tmp/mellagui-files-prog-XXXXXX";                     /* the progress of a download is the size of the file that grows */
        int tfd = mkstemp(tmpf);
        if (tfd >= 0) {
            struct job pj = { 0 };
            struct net_prog pr = { .upload = false };
            snprintf(pr.path, sizeof(pr.path), "%s", tmpf);
            tl_job = &pj;
            CHECK(write(tfd, "x", 1) == 1 && net_poll_progress(&pr) && atomic_load(&pj.done) == 1, "progress of 1 byte: %lld", (long long)atomic_load(&pj.done));
            char blk[999];
            memset(blk, 'y', sizeof(blk));
            CHECK(write(tfd, blk, sizeof(blk)) == (ssize_t)sizeof(blk) && net_poll_progress(&pr) && atomic_load(&pj.done) == 1000, "progress adds only what is new");
            CHECK(net_poll_progress(&pr) && atomic_load(&pj.done) == 1000, "no growth, no change");
            atomic_store(&pj.cancel, true);
            CHECK(!net_poll_progress(&pr), "a cancelled job stops the transfer");
            tl_job = NULL;
            close(tfd);
            unlink(tmpf);
        }
    }
    normalize("/a/b/../c//d/./", out, sizeof(out));
    CHECK(!strcmp(out, "/a/c/d"), "normalize: %s", out);
    normalize("/..", out, sizeof(out));
    CHECK(!strcmp(out, "/"), "normalize above the root: %s", out);
    normalize("/", out, sizeof(out));
    CHECK(!strcmp(out, "/"), "normalize the root: %s", out);
    join_path("/home/x", "../y", out, sizeof(out));
    CHECK(!strcmp(out, "/home/y"), "join relative: %s", out);
    join_path("/home/x", "/etc", out, sizeof(out));
    CHECK(!strcmp(out, "/etc"), "join absolute: %s", out);

    human_size(0, out, sizeof(out));
    CHECK(!strcmp(out, "0 B"), "size 0: %s", out);
    human_size(1536, out, sizeof(out));
    CHECK(!strcmp(out, "1.5 KB"), "size 1536: %s", out);
    human_size(20 * 1024 * 1024, out, sizeof(out));
    CHECK(!strcmp(out, "20 MB"), "size 20 MB: %s", out);

    CHECK(ext_is("a/b.PNG", "png") && !ext_is(".png", "png") && !ext_is("png", "png"), "extensions");
    CHECK(path_inside("/a/b", "/a") && path_inside("/a", "/a") && !path_inside("/ab", "/a") && path_inside("/x", "/"), "path_inside");

    char dir[] = "/tmp/mellagui-files-selftest-XXXXXX";
    if (!mkdtemp(dir)) {
        fprintf(stderr, "selftest: mkdtemp failed\n");
        return 1;
    }
    char p[PATH_MAX + 32];
    snprintf(p, sizeof(p), "%s/zeta", dir);
    mkdir(p, 0755);
    snprintf(p, sizeof(p), "%s/Alpha", dir);
    mkdir(p, 0755);
    touch(dir, "beta.txt", "hello\n", 6);
    touch(dir, "Apple.txt", "x", 1);
    touch(dir, ".secret", "x", 1);
    touch(dir, "bin.dat", "a\0b", 3);
    touch(dir, "pic.PNG", "", 0);
    snprintf(p, sizeof(p), "%s/dangling", dir);
    if (symlink("/nonexistent-target", p) < 0) {}
    static struct pane lp;
    char err[200];
    CHECK(list_dir(&lp, dir, false, err, sizeof(err)) == 0, "list: %s", err);
    const char *want[] = { "Alpha", "zeta", "Apple.txt", "beta.txt", "bin.dat", "dangling", "pic.PNG" };
    CHECK(lp.n == 7, "%d entries without hidden files", lp.n);
    for (int i = 0; i < lp.n && i < 7; i++)
        CHECK(!strcmp(lp.e[i].name, want[i]), "entry %d is %s, want %s", i, lp.e[i].name, want[i]);
    CHECK(lp.n >= 6 && lp.e[5].broken && !lp.e[5].dir, "a dangling link is marked");
    CHECK(lp.n >= 2 && lp.e[0].dir && lp.e[1].dir && !lp.e[2].dir, "folders first");
    CHECK(list_dir(&lp, dir, true, err, sizeof(err)) == 0 && lp.n == 8 && !strcmp(lp.e[2].name, ".secret"), "hidden files listed and sorted");
    CHECK(list_dir(&lp, "/nonexistent-dir", true, err, sizeof(err)) < 0 && lp.n == 8, "a failed listing keeps the old one");
    lp.sort = SORT_SIZE;                                                /* by size, biggest first: the folders stay in front */
    lp.sort_desc = true;
    pane_resort(&lp);
    CHECK(lp.e[0].dir && lp.e[1].dir && !lp.e[2].dir && lp.e[2].size >= lp.e[3].size && lp.e[3].size >= lp.e[4].size && !strcmp(lp.e[3].name, "beta.txt"),
          "sorted by size, biggest first (got %s, %s)", lp.e[2].name, lp.e[3].name);
    lp.sort_desc = false;
    pane_resort(&lp);
    CHECK(lp.e[0].dir && !lp.e[2].dir && lp.e[2].size <= lp.e[3].size && lp.e[6].size >= lp.e[5].size, "sorted by size, smallest first");
    lp.sort = SORT_NAME;
    lp.sort_desc = true;
    pane_resort(&lp);
    CHECK(lp.e[0].dir && lp.e[1].dir && lp.e[0].name[0] == 'z' && !lp.e[2].dir && !strcmp(lp.e[2].name, "pic.PNG"), "sorted by name, Z to A (got %s)", lp.e[2].name);
    lp.sort = SORT_NAME;
    lp.sort_desc = false;
    CHECK(list_dir(&lp, dir, true, err, sizeof(err)) == 0 && lp.n == 8, "listed again");

    snprintf(p, sizeof(p), "%s/beta.txt", dir);
    CHECK(classify(p) == K_TEXT, "text");
    snprintf(p, sizeof(p), "%s/bin.dat", dir);
    CHECK(classify(p) == K_BINARY, "binary");
    snprintf(p, sizeof(p), "%s/pic.PNG", dir);
    CHECK(classify(p) == K_IMAGE, "image by extension");
    snprintf(p, sizeof(p), "%s/nope", dir);
    CHECK(classify(p) == K_UNREADABLE, "unreadable");
    touch(dir, "clip.MP4", "\0\0\0\x10", 4);
    snprintf(p, sizeof(p), "%s/clip.MP4", dir);
    CHECK(classify(p) == K_VIDEO, "video by extension");
    CHECK(net_video("smb://s/d/a.AVI", 10) && net_video("sftp://s/a.mkv", -1) && !net_video("smb://s/d/a.txt", 1ll << 30), "videos of a server by name");
    CHECK(net_video("smb://s/d/a.ts", LM_VIDEO_MAYBE_MIN) && !net_video("smb://s/d/a.ts", 5000), "a .ts of a server is a video only when it is big");
    {
        char stream[400];
        memset(stream, 0, sizeof(stream));
        stream[0] = stream[188] = 0x47;
        touch(dir, "tv.ts", stream, sizeof(stream));
        snprintf(p, sizeof(p), "%s/tv.ts", dir);
        CHECK(classify(p) == K_VIDEO, "a transport stream");
        unlink(p);
        touch(dir, "code.ts", "export {}\n", 10);
        snprintf(p, sizeof(p), "%s/code.ts", dir);
        CHECK(classify(p) == K_TEXT, "TypeScript stays text");
        unlink(p);
    }
    touch(dir, "prog", "\x7f" "ELF\0\1\2\3", 8);
    snprintf(p, sizeof(p), "%s/prog", dir);
    CHECK(classify(p) == K_BINARY, "an ELF file that cannot be executed is a binary file");
    chmod(p, 0755);
    CHECK(classify(p) == K_PROGRAM, "an executable ELF file is a program");
    touch(dir, "script.sh", "#!/bin/sh\necho hi\n", 18);
    snprintf(p, sizeof(p), "%s/script.sh", dir);
    chmod(p, 0755);
    CHECK(classify(p) == K_TEXT, "an executable script is still text");
    entries_free(&lp);
    free(lp.e);

    /* ---- the preview ---- */
    static struct preview pv;
    snprintf(p, sizeof(p), "%s/beta.txt", dir);
    preview_load(&pv, p, false);
    CHECK(pv.kind == PV_TEXT && pv.nlines == 1 && !strcmp(pv.lines[0], "hello"), "text preview: kind %d, %d lines", pv.kind, pv.nlines);
    touch(dir, "tabs.txt", "a\tb\r\nsecond\n\nlast", 17);
    snprintf(p, sizeof(p), "%s/tabs.txt", dir);
    preview_load(&pv, p, false);
    CHECK(pv.kind == PV_TEXT && pv.nlines == 4 && !strcmp(pv.lines[0], "a   b") && !strcmp(pv.lines[2], "") && !strcmp(pv.lines[3], "last"),
          "tabs and line ends: %d lines, first '%s'", pv.nlines, pv.nlines ? pv.lines[0] : "");
    touch(dir, "t.csv", "a;b\n\"x;y\";2\n\"q\"\"r\";10\n", 22);
    snprintf(p, sizeof(p), "%s/t.csv", dir);
    preview_load(&pv, p, false);
    CHECK(pv.kind == PV_TABLE && pv.tcols == 2 && pv.trows == 2 && pv.nlines == 4 && strstr(pv.lines[2], "x;y") && strstr(pv.lines[3], "q\"r"),
          "csv preview: kind %d, %d cols, %d rows, %d lines", pv.kind, pv.tcols, pv.trows, pv.nlines);
    touch(dir, "one.csv", "just words\nno columns\n", 22);
    snprintf(p, sizeof(p), "%s/one.csv", dir);
    preview_load(&pv, p, false);
    CHECK(pv.kind == PV_TEXT, "a .csv with one column is plain text");
    touch(dir, "t.json", "{\"a\":[1,2,{\"b\":\"x\"}],\"c\":{\"d\":{\"e\":1}},\"f\":null}", 48);
    snprintf(p, sizeof(p), "%s/t.json", dir);
    preview_load(&pv, p, false);
    CHECK(pv.kind == PV_JSON && pv.njr == 10 && pv.nlines == 8, "json preview: kind %d, %d nodes, %d lines", pv.kind, pv.njr, pv.nlines);   /* root, a (1 2 {..}), c (d), f; d and the object inside a are closed */
    json_toggle(&pv, 0);
    CHECK(pv.nlines == 1, "a closed root shows one line (%d)", pv.nlines);
    json_all(&pv, true);
    CHECK(pv.nlines == 10, "everything open: %d lines", pv.nlines);
    touch(dir, "t.yaml", "a:\n  - 1\n  - b: [x, y]\nc:\n  d:\n    e: 1\nf: null\n", 48);
    snprintf(p, sizeof(p), "%s/t.yaml", dir);
    preview_load(&pv, p, false);
    CHECK(pv.kind == PV_JSON && pv.njr == 11 && pv.nlines == 7, "yaml preview: kind %d, %d nodes, %d lines", pv.kind, pv.njr, pv.nlines);
    touch(dir, "plain.yml", "just some words\nand more\n", 25);
    snprintf(p, sizeof(p), "%s/plain.yml", dir);
    preview_load(&pv, p, false);
    CHECK(pv.kind == PV_TEXT, "a .yml that is no mapping or list is plain text");
    touch(dir, "t.xml", "<?xml version=\"1.0\"?><r a=\"1\"><x>t</x><y><z/></y></r>", 53);
    snprintf(p, sizeof(p), "%s/t.xml", dir);
    preview_load(&pv, p, false);
    CHECK(pv.kind == PV_JSON && pv.njr == 5 && pv.nlines == 5, "xml preview: kind %d, %d nodes, %d lines", pv.kind, pv.njr, pv.nlines);      /* r, @a, x, y, z */
    touch(dir, "bad.xml", "<r><x></r>", 10);
    snprintf(p, sizeof(p), "%s/bad.xml", dir);
    preview_load(&pv, p, false);
    CHECK(pv.kind == PV_TEXT, "a broken .xml is plain text");
    touch(dir, "t.toml", "a = 1\n[b]\nc = [1, 2]\n[[d]]\ne = \"x\"\n[[d]]\ne = \"y\"\n", 49);
    snprintf(p, sizeof(p), "%s/t.toml", dir);
    preview_load(&pv, p, false);
    CHECK(pv.kind == PV_JSON && pv.njr == 11 && pv.nlines == 7, "toml preview: kind %d, %d nodes, %d lines", pv.kind, pv.njr, pv.nlines);
    touch(dir, "bad.toml", "a = \nb = 2\n", 11);
    snprintf(p, sizeof(p), "%s/bad.toml", dir);
    preview_load(&pv, p, false);
    CHECK(pv.kind == PV_TEXT, "a broken .toml is plain text");
    touch(dir, "t.ini", "top = 1\n[s]\na = x # c\nb = true\n[t]\nc: 2\n", 40);
    snprintf(p, sizeof(p), "%s/t.ini", dir);
    preview_load(&pv, p, false);
    CHECK(pv.kind == PV_JSON && pv.njr == 7 && pv.nlines == 7, "ini preview: kind %d, %d nodes, %d lines", pv.kind, pv.njr, pv.nlines);
    touch(dir, "nginx.conf", "server {\n listen 80;\n}\n", 23);
    snprintf(p, sizeof(p), "%s/nginx.conf", dir);
    preview_load(&pv, p, false);
    CHECK(pv.kind == PV_TEXT, "a .conf that is no INI is plain text");
    {   /* snappy: a literal, then a copy that overlaps itself (offset 4, length 8) */
        static const unsigned char sn[] = { 12, 0x0c, 'a', 'b', 'c', 'd', 0x11, 0x04 };
        unsigned char o[16] = { 0 };
        CHECK(pq_snappy(sn, sizeof(sn), o, sizeof(o)) == 12 && !memcmp(o, "abcdabcdabcd", 12), "snappy copy: '%.12s'", o);
        static const unsigned char beyond[] = { 12, 0x0c, 'a', 'b', 'c', 'd', 0x11, 0x09 };       /* an offset beyond what is there */
        CHECK(pq_snappy(beyond, sizeof(beyond), o, sizeof(o)) < 0, "snappy: a copy from before the start is refused");
    }
    {   /* a zstd frame made by the zstd program: a raw literal section, one sequence with predefined tables */
        static const unsigned char zf[] = { 0x28, 0xb5, 0x2f, 0xfd, 0x24, 0x1d, 0x8d, 0x00, 0x00, 0x58, 0x68, 0x65, 0x6c, 0x6c, 0x6f, 0x20, 0x77, 0x6f, 0x72, 0x6c,
                                            0x64, 0x01, 0x00, 0xf1, 0x4a, 0x11, 0xd7, 0x5f, 0x93, 0xd4 };
        unsigned char o[64] = { 0 };
        CHECK(lm_zstd_decompress(zf, sizeof(zf), o, sizeof(o)) == 29 && !memcmp(o, "hello hello hello hello world", 29), "zstd frame: '%.29s'", o);
        unsigned char cut[sizeof(zf) - 6];
        memcpy(cut, zf, sizeof(cut));
        CHECK(lm_zstd_decompress(cut, sizeof(cut), o, sizeof(o)) < 0, "zstd: a cut frame is refused");
    }
    touch(dir, "notpq.parquet", "PAR1 just text that only starts like one", 40);
    snprintf(p, sizeof(p), "%s/notpq.parquet", dir);
    preview_load(&pv, p, false);
    CHECK(pv.kind == PV_TEXT, "a text that starts with PAR1 is not a Parquet file (%d)", pv.kind);
    touch(dir, "bad.json", "{\"a\":", 5);
    snprintf(p, sizeof(p), "%s/bad.json", dir);
    preview_load(&pv, p, false);
    CHECK(pv.kind == PV_TEXT, "a broken .json is plain text");
    snprintf(p, sizeof(p), "%s/bin.dat", dir);
    preview_load(&pv, p, false);
    CHECK(pv.kind == PV_HEX && pv.nlines == 1 && strstr(pv.lines[0], "61 00 62") && strstr(pv.lines[0], "|a.b"), "hex dump: '%s'", pv.nlines ? pv.lines[0] : "");
    preview_load(&pv, dir, false);
    CHECK(pv.kind == PV_DIR && pv.nlines >= 7 && !strcmp(pv.lines[0], "Alpha/") && strstr(pv.info, "items"), "folder preview: %d lines '%s'", pv.nlines, pv.info);
    snprintf(p, sizeof(p), "%s/nope", dir);
    preview_load(&pv, p, false);
    CHECK(pv.kind == PV_ERROR, "a missing file is an error");
    touch(dir, "one.ppm", "P6\n2 1\n255\n\xff\x00\x00\x00\x00\xff", 17);
    snprintf(p, sizeof(p), "%s/one.ppm", dir);
    preview_load(&pv, p, false);
    CHECK(pv.kind == PV_IMAGE && pv.img.w == 2 && pv.img.h == 1, "picture preview: kind %d", pv.kind);
    preview_scale(&pv, 100, 100, 1);
    CHECK(pv.scaled && pv.sw == 16 && pv.sh == 8, "scaled up at most 8 times: %dx%d", pv.sw, pv.sh);
    CHECK(pv.scaled && pv.scaled[0] == 0xff0000 && pv.scaled[15] == 0x0000ff, "scaled colours %06x %06x", pv.scaled ? pv.scaled[0] : 0, pv.scaled ? pv.scaled[15] : 0);
    preview_clear(&pv);

    /* ---- copy, move, delete (the app functions, without a window) ---- */
    static struct app a;
    a.dual = true;
    a.sync_jobs = true;                                                   /* the work is done in this thread */
    a.hover = -1;
    char src[PATH_MAX], dst[PATH_MAX];
    snprintf(src, sizeof(src), "%s/left", dir);
    snprintf(dst, sizeof(dst), "%s/right", dir);
    mkdir(src, 0755);
    mkdir(dst, 0755);
    snprintf(p, sizeof(p), "%s/tree", src);
    mkdir(p, 0755);
    snprintf(p, sizeof(p), "%s/tree/deep", src);
    mkdir(p, 0755);
    touch(src, "tree/deep/f.txt", "deep\n", 5);
    touch(src, "one.txt", "one\n", 4);
    touch(src, "two.txt", "two\n", 4);
    snprintf(p, sizeof(p), "%s/link", src);
    if (symlink("one.txt", p) < 0) {}
    CHECK(go_to(&a, &a.pane[0], src, NULL) && go_to(&a, &a.pane[1], dst, NULL), "both panes list");
    CHECK(a.pane[0].n == 4, "left has %d entries", a.pane[0].n);
    a.act = 0;
    int r_one = -1;
    for (int r = 0; r < rows(&a.pane[0]); r++)
        if (!strcmp(row_name(&a.pane[0], r), "one.txt"))
            r_one = r;
    a.pane[0].sel = r_one;
    do_copy_move(&a, dst, false);                                         /* copy one file into the other folder */
    snprintf(p, sizeof(p), "%s/one.txt", dst);
    CHECK(file_is(p, "one\n"), "copied: %s", a.msg);
    CHECK(a.pane[1].n == 1, "the right pane was reread: %d", a.pane[1].n);
    write_file(p, "changed", 7);
    do_copy_move(&a, dst, false);                                         /* the same copy again: it asks before it replaces anything */
    CHECK(a.prompt == P_REPLACE && a.rep_count == 1 && !strcmp(a.rep_first, "one.txt") && file_is(p, "changed"), "an existing file is asked about first: prompt %d", a.prompt);
    a.prompt = P_NONE;
    a.rep_mode = REP_SKIP;                                                /* S: skipped */
    do_copy_move(&a, a.rep_where, a.rep_move);
    a.rep_mode = REP_ASK;
    CHECK(file_is(p, "changed") && strstr(a.msg, "not replaced"), "an existing file stays when skipped: %s", a.msg);
    a.rep_mode = REP_REPLACE;                                             /* Enter: replaced (the old one is gone, no temporary file is left) */
    do_copy_move(&a, dst, false);
    a.rep_mode = REP_ASK;
    char tmpn[PATH_MAX + 64];
    snprintf(tmpn, sizeof(tmpn), "%s.mellagui-new", p);
    CHECK(file_is(p, "one\n") && access(tmpn, F_OK) != 0, "an existing file is replaced after the answer: %s", a.msg);
    write_file(p, "changed", 7);
    a.pane[0].sel = r_one;
    a.rep_mode = REP_REPLACE;                                             /* a move replaces, too, and the source goes */
    do_copy_move(&a, dst, true);
    a.rep_mode = REP_ASK;
    CHECK(file_is(p, "one\n") && access(tmpn, F_OK) != 0, "a move replaces: %s", a.msg);
    touch(src, "one.txt", "one\n", 4);
    go_to(&a, &a.pane[0], src, NULL);
    struct entry *e;
    for (int i = 0; i < a.pane[0].n; i++) {                              /* mark the tree and the link: copy both */
        e = &a.pane[0].e[i];
        e->marked = !strcmp(e->name, "tree") || !strcmp(e->name, "link");
    }
    do_copy_move(&a, dst, false);
    snprintf(p, sizeof(p), "%s/tree/deep/f.txt", dst);
    CHECK(file_is(p, "deep\n"), "a folder is copied with everything in it: %s", a.msg);
    snprintf(p, sizeof(p), "%s/link", dst);
    char tgt[64] = "";
    ssize_t tl = readlink(p, tgt, sizeof(tgt) - 1);
    CHECK(tl > 0 && !strcmp(tgt, "one.txt"), "a link is copied as a link");
    CHECK(count_marked(&a.pane[0]) == 0, "the marks are cleared after the operation");
    char into_self[PATH_MAX + 32];
    snprintf(into_self, sizeof(into_self), "%s/tree/deep", src);
    for (int i = 0; i < a.pane[0].n; i++)
        a.pane[0].e[i].marked = !strcmp(a.pane[0].e[i].name, "tree");
    do_copy_move(&a, into_self, false);                                   /* a folder into itself is refused */
    CHECK(strstr(a.msg, "into itself"), "into itself: %s", a.msg);

    for (int i = 0; i < a.pane[0].n; i++)                                 /* move two.txt under a new name */
        a.pane[0].e[i].marked = false;
    for (int r = 0; r < rows(&a.pane[0]); r++)
        if (!strcmp(row_name(&a.pane[0], r), "two.txt"))
            a.pane[0].sel = r;
    snprintf(p, sizeof(p), "%s/renamed.txt", dst);
    do_copy_move(&a, p, true);
    snprintf(src, sizeof(src), "%s/left/two.txt", dir);
    CHECK(file_is(p, "two\n") && access(src, F_OK) != 0, "moved under a new name: %s", a.msg);
    for (int r = 0; r < rows(&a.pane[0]); r++)                            /* several things need a folder */
        a.pane[0].e[r > 0 ? r - 1 : 0].marked = true;
    snprintf(p, sizeof(p), "%s/renamed.txt", dst);
    do_copy_move(&a, p, false);
    CHECK(strstr(a.msg, "not a folder"), "several files to a file name: %s", a.msg);
    for (int i = 0; i < a.pane[0].n; i++)
        a.pane[0].e[i].marked = false;

    a.act = 1;                                                            /* delete in the right pane: the tree and a file */
    for (int i = 0; i < a.pane[1].n; i++)
        a.pane[1].e[i].marked = !strcmp(a.pane[1].e[i].name, "tree") || !strcmp(a.pane[1].e[i].name, "one.txt");
    do_delete(&a, true);
    snprintf(p, sizeof(p), "%s/right/tree", dir);
    char p2[PATH_MAX + 64];
    snprintf(p2, sizeof(p2), "%s/right/one.txt", dir);
    CHECK(access(p, F_OK) != 0 && access(p2, F_OK) != 0 && strstr(a.msg, "Deleted 2"), "deleted: %s", a.msg);
    snprintf(p, sizeof(p), "%s/left/tree/deep/f.txt", dir);
    CHECK(access(p, F_OK) == 0, "the source of the copy is untouched");

    a.act = 1;                                                            /* rename and mkdir */
    for (int r = 0; r < rows(&a.pane[1]); r++)
        if (!strcmp(row_name(&a.pane[1], r), "renamed.txt"))
            a.pane[1].sel = r;
    do_rename(&a, "final.txt");
    snprintf(p, sizeof(p), "%s/right/final.txt", dir);
    CHECK(file_is(p, "two\n"), "renamed: %s", a.msg);
    do_rename(&a, "a/b");
    CHECK(strstr(a.msg, "no slash"), "a name with a slash: %s", a.msg);
    do_mkdir(&a, "x/y/z");
    snprintf(p, sizeof(p), "%s/right/x/y/z", dir);
    CHECK(access(p, F_OK) == 0, "mkdir makes the folders in between: %s", a.msg);
    do_mkdir(&a, "x");
    CHECK(strstr(a.msg, "already exists"), "mkdir on an existing name: %s", a.msg);
    CHECK(remove_tree("/", 0, err, sizeof(err)) < 0, "the root is never deleted");

    /* the trash: a file goes to XDG_DATA_HOME/Trash with an info file, a second one of the same name gets another name */
    char xdg[PATH_MAX];
    snprintf(xdg, sizeof(xdg), "%s/data", dir);
    setenv("XDG_DATA_HOME", xdg, 1);
    a.act = 1;
    CHECK(go_to(&a, &a.pane[1], dst, NULL), "right pane again");
    for (int i = 0; i < a.pane[1].n; i++)
        a.pane[1].e[i].marked = false;
    for (int r = 0; r < rows(&a.pane[1]); r++)
        if (!strcmp(row_name(&a.pane[1], r), "final.txt"))
            a.pane[1].sel = r;
    do_delete(&a, false);
    snprintf(p, sizeof(p), "%s/Trash/files/final.txt", xdg);
    snprintf(p2, sizeof(p2), "%s/Trash/info/final.txt.trashinfo", xdg);
    char info[512] = "";
    FILE *fi = fopen(p2, "r");
    if (fi) {
        size_t k = fread(info, 1, sizeof(info) - 1, fi);
        info[k] = 0;
        fclose(fi);
    }
    snprintf(src, sizeof(src), "Path=%s/right/final.txt", dir);
    CHECK(file_is(p, "two\n") && strstr(info, "[Trash Info]") && strstr(info, src) && strstr(info, "DeletionDate=") && strstr(a.msg, "trash"),
          "trashed: %s / %s", a.msg, info);
    snprintf(p, sizeof(p), "%s/right/final.txt", dir);
    CHECK(access(p, F_OK) != 0, "and gone from where it was");
    write_file(p, "again", 5);                                            /* a second file of that name */
    CHECK(go_to(&a, &a.pane[1], dst, NULL), "reread");
    for (int r = 0; r < rows(&a.pane[1]); r++)
        if (!strcmp(row_name(&a.pane[1], r), "final.txt"))
            a.pane[1].sel = r;
    do_delete(&a, false);
    snprintf(p, sizeof(p), "%s/Trash/files/final.txt.2", xdg);
    CHECK(file_is(p, "again"), "a taken name in the trash gets a new one");
    CHECK(in_trash(p) && !in_trash("/tmp/elsewhere"), "in_trash");
    CHECK(go_to(&a, &a.pane[0], p2, NULL) == false || true, "(no-op)");
    snprintf(p, sizeof(p), "%s/Trash/files", xdg);                         /* in the trash a delete is for good */
    CHECK(go_to(&a, &a.pane[1], p, NULL), "list the trash");
    a.act = 1;
    for (int i = 0; i < a.pane[1].n; i++)
        a.pane[1].e[i].marked = !strcmp(a.pane[1].e[i].name, "final.txt.2");
    do_delete(&a, false);
    snprintf(p, sizeof(p), "%s/Trash/files/final.txt.2", xdg);
    CHECK(access(p, F_OK) != 0 && strstr(a.msg, "Deleted 1"), "deleting inside the trash is for good: %s", a.msg);

    /* restoring: back to where it was deleted from, the info file goes, nothing is replaced */
    snprintf(p, sizeof(p), "%s/Trash/files", xdg);
    CHECK(go_to(&a, &a.pane[1], p, NULL), "list the trash again");
    a.act = 1;
    for (int i = 0; i < a.pane[1].n; i++)
        a.pane[1].e[i].marked = false;
    CHECK(a.pane[1].n == 1 && !strcmp(a.pane[1].e[0].name, "final.txt"), "the trash holds final.txt (%d entries)", a.pane[1].n);
    char origin[PATH_MAX], odate[40];
    CHECK(trash_origin("final.txt", origin, sizeof(origin), odate, sizeof(odate)) && strstr(origin, "/right/final.txt") && strlen(odate) == 19,
          "origin '%s' date '%s'", origin, odate);
    CHECK(in_trash_files(p) && !in_trash_files(dir), "in_trash_files");
    a.pane[1].sel = 1;                                                    /* (row 0 is "..") */
    do_restore(&a);
    snprintf(p, sizeof(p), "%s/right/final.txt", dir);
    snprintf(p2, sizeof(p2), "%s/Trash/info/final.txt.trashinfo", xdg);
    CHECK(file_is(p, "two\n") && access(p2, F_OK) != 0 && strstr(a.msg, "Put back 1"), "restored: %s", a.msg);
    snprintf(p, sizeof(p), "%s/Trash/files/final.txt", xdg);
    CHECK(access(p, F_OK) != 0, "and gone from the trash");
    snprintf(p, sizeof(p), "%s/right/clash.txt", dir);                     /* the old place is taken again: not replaced */
    write_file(p, "one", 3);
    CHECK(go_to(&a, &a.pane[1], dst, NULL), "right pane");
    for (int r = 0; r < rows(&a.pane[1]); r++)
        if (!strcmp(row_name(&a.pane[1], r), "clash.txt"))
            a.pane[1].sel = r;
    do_delete(&a, false);
    write_file(p, "two", 3);
    snprintf(p, sizeof(p), "%s/Trash/files", xdg);
    CHECK(go_to(&a, &a.pane[1], p, NULL), "trash");
    a.pane[1].sel = 1;
    do_restore(&a);
    snprintf(p, sizeof(p), "%s/right/clash.txt", dir);
    snprintf(p2, sizeof(p2), "%s/Trash/files/clash.txt", xdg);
    CHECK(file_is(p, "two") && access(p2, F_OK) == 0 && strstr(a.msg, "not replaced"), "an existing file stays: %s", a.msg);
    snprintf(p, sizeof(p), "%s/Trash/info/clash.txt.trashinfo", xdg);       /* no record: a clear message, nothing happens */
    unlink(p);
    CHECK(go_to(&a, &a.pane[1], xdg, NULL), "elsewhere");
    do_restore(&a);
    CHECK(strstr(a.msg, "Open the trash first"), "outside the trash: %s", a.msg);
    snprintf(p, sizeof(p), "%s/Trash/files", xdg);
    CHECK(go_to(&a, &a.pane[1], p, NULL), "trash once more");
    a.pane[1].sel = 1;
    do_restore(&a);
    CHECK(strstr(a.msg, "no record") && access(p2, F_OK) == 0, "no info file: %s", a.msg);

    /* emptying the trash: files and their info files go, the folders stay */
    snprintf(p, sizeof(p), "%s/Trash/files", xdg);
    CHECK(count_dir(p) == 1, "the trash still holds clash.txt (%d)", count_dir(p));
    snprintf(src, sizeof(src), "%s/right/more.txt", dir);
    write_file(src, "m", 1);
    CHECK(go_to(&a, &a.pane[1], dst, NULL), "right pane");
    a.act = 1;
    for (int r = 0; r < rows(&a.pane[1]); r++)
        if (!strcmp(row_name(&a.pane[1], r), "more.txt"))
            a.pane[1].sel = r;
    do_delete(&a, false);                                                 /* now two things are in the trash */
    CHECK(count_dir(p) == 2, "two trashed files (%d)", count_dir(p));
    snprintf(p2, sizeof(p2), "%s/Trash/info", xdg);
    do_empty_trash(&a);
    CHECK(count_dir(p) == 0 && count_dir(p2) == 0 && strstr(a.msg, "Emptied the trash (2 items)"), "emptied: %s", a.msg);
    CHECK(access(p, F_OK) == 0 && access(p2, F_OK) == 0, "the folders stay");
    do_empty_trash(&a);
    CHECK(strstr(a.msg, "already empty"), "nothing to empty: %s", a.msg);
    cmd_empty_trash(&a);
    CHECK(a.prompt == P_NONE && strstr(a.msg, "already empty"), "no question for an empty trash");

    /* a cancelled job stops at once and leaves no half-written file behind */
    static struct job *cj;
    cj = job_new(J_COPY, 1);
    snprintf(cj->items[0].src, sizeof(cj->items[0].src), "%s/left/one.txt", dir);
    snprintf(cj->items[0].dst, sizeof(cj->items[0].dst), "%s/cancelled.txt", dir);
    cj->n = 1;
    cj->requested = 1;
    atomic_store(&cj->cancel, true);
    job_execute(cj);                                                      /* cancelled before it began: nothing is done */
    snprintf(p, sizeof(p), "%s/cancelled.txt", dir);
    CHECK(access(p, F_OK) != 0 && cj->ok == 0, "a job cancelled at the start does nothing");
    tl_job = cj;                                                          /* cancelled in the middle of a file: no half file */
    CHECK(copy_node(cj->items[0].src, cj->items[0].dst, 0, err, sizeof(err)) < 0 && !strcmp(err, "cancelled") && access(p, F_OK) != 0,
          "a cancelled copy leaves nothing: '%s'", err);
    tl_job = NULL;
    job_free(cj);

    hist_clear(&a, 0);
    hist_clear(&a, 1);
    entries_free(&a.pane[0]);
    entries_free(&a.pane[1]);
    free(a.pane[0].e);
    free(a.pane[1].e);
    char cmd[PATH_MAX + 32];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
    if (system(cmd) != 0) {}
    nav_selftest();
    icons_selftest();
    tabs_selftest();
    find_selftest();
    undo_selftest();
    puts(bad ? "selftest FAILED" : "selftest ok");
    return bad ? 1 : 0;
}

/* ---- main ----------------------------------------------------------------------------------------------------------------- */

/* "file:///a%20b/c" -> "/a b/c" (a plain path is copied as it is). */
static void uri_to_path(const char *in, char *out, size_t n)
{
    if (strncmp(in, "file://", 7) != 0) {
        snprintf(out, n, "%s", in);
        return;
    }
    in += 7;
    while (*in && *in != '/')                                           /* a host name ("localhost") */
        in++;
    size_t o = 0;
    for (; *in && o + 1 < n; in++) {
        if (in[0] == '%' && isxdigit((unsigned char)in[1]) && isxdigit((unsigned char)in[2])) {
            char hex[3] = { in[1], in[2], 0 };
            out[o++] = (char)strtol(hex, NULL, 16);
            in += 2;
        } else {
            out[o++] = *in;
        }
    }
    out[o] = 0;
}

/* --register-desktop: makes this the program that opens folders for the other programs (a browser's "Show in folder", xdg-open):
 * a .desktop file in the user's applications folder and the default for inode/directory in mimeapps.list (an existing choice is kept). */
static int register_desktop(void)
{
    char exe[PATH_MAX];
    ssize_t k = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (k <= 0) {
        fprintf(stderr, "mellagui-files: cannot tell where this program is\n");
        return 1;
    }
    exe[k] = 0;
    const char *home = getenv("HOME");
    char data[PATH_MAX], conf[PATH_MAX], path[PATH_MAX + 64];
    const char *xd = getenv("XDG_DATA_HOME"), *xc = getenv("XDG_CONFIG_HOME");
    if (xd && *xd)
        snprintf(data, sizeof(data), "%s", xd);
    else
        snprintf(data, sizeof(data), "%s/.local/share", home ? home : "");
    if (xc && *xc)
        snprintf(conf, sizeof(conf), "%s", xc);
    else
        snprintf(conf, sizeof(conf), "%s/.config", home ? home : "");
    snprintf(path, sizeof(path), "%s/applications", data);
    mkdir(data, 0700);
    mkdir(path, 0755);
    snprintf(path, sizeof(path), "%s/applications/mellagui-files.desktop", data);
    FILE *f = fopen(path, "w");
    if (!f) {
        fprintf(stderr, "mellagui-files: cannot write %s: %s\n", path, strerror(errno));
        return 1;
    }
    fprintf(f, "[Desktop Entry]\nType=Application\nName=MellaGUI Files\nComment=Browse folders and files\nExec=%s %%u\nIcon=system-file-manager\n"
               "Terminal=false\nCategories=System;FileManager;\nMimeType=inode/directory;\n", exe);
    fclose(f);
    printf("wrote %s\n", path);
    mkdir(conf, 0700);
    char list[PATH_MAX + 32];
    snprintf(list, sizeof(list), "%s/mimeapps.list", conf);
    char *old = NULL;
    size_t olen = 0;
    FILE *r = fopen(list, "r");
    if (r) {
        fseek(r, 0, SEEK_END);
        long sz = ftell(r);
        fseek(r, 0, SEEK_SET);
        if (sz > 0 && sz < (1 << 20) && (old = malloc((size_t)sz + 1))) {
            olen = fread(old, 1, (size_t)sz, r);
            old[olen] = 0;
        }
        fclose(r);
    }
    if (old && strstr(old, "\ninode/directory=") ) {
        printf("%s already names a folder program: left as it is\n", list);
        free(old);
        return 0;
    }
    char *out = malloc(olen + 128);
    if (!out) {
        free(old);
        return 1;
    }
    out[0] = 0;
    const char *hdr = old ? strstr(old, "[Default Applications]\n") : NULL;
    const char *entry = "inode/directory=mellagui-files.desktop\n";
    if (hdr) {                                                          /* put the line right under the section's header */
        size_t upto = (size_t)(hdr - old) + strlen("[Default Applications]\n");
        memcpy(out, old, upto);
        strcpy(out + upto, entry);
        strcat(out, old + upto);
    } else {
        if (old)
            strcpy(out, old);
        if (olen && old[olen - 1] != '\n')
            strcat(out, "\n");
        strcat(out, "[Default Applications]\n");
        strcat(out, entry);
    }
    FILE *w = fopen(list, "w");
    if (!w) {
        fprintf(stderr, "mellagui-files: cannot write %s: %s\n", list, strerror(errno));
        free(old);
        free(out);
        return 1;
    }
    fputs(out, w);
    fclose(w);
    printf("%s: inode/directory now opens in MellaGUI Files\n", list);
    free(old);
    free(out);
    return 0;
}

/* ---- the folders are watched: files that other programs (the desktop, a terminal, a download) add, remove or change show up by themselves ----------- */

static void watch_sync(struct app *a)
{
    if (a->ino_fd < 0)
        return;
    for (int i = 0; i < (a->dual ? 2 : 1); i++) {
        const char *want = is_net(a->pane[i].cwd) ? "" : a->pane[i].cwd;
        if (!strcmp(want, a->ino_dir[i]))
            continue;
        if (a->ino_wd[i] >= 0) {
            bool shared = false;                                        /* (both panes may show the same folder: one watch) */
            for (int k = 0; k < 2; k++)
                shared = shared || (k != i && a->ino_wd[k] == a->ino_wd[i]);
            if (!shared)
                inotify_rm_watch(a->ino_fd, a->ino_wd[i]);
            a->ino_wd[i] = -1;
        }
        snprintf(a->ino_dir[i], sizeof(a->ino_dir[i]), "%s", want);
        if (want[0])
            a->ino_wd[i] = inotify_add_watch(a->ino_fd, want, IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_ATTRIB | IN_CLOSE_WRITE | IN_MODIFY |
                                                                  IN_DELETE_SELF | IN_MOVE_SELF);
    }
}

/* Whether the folder of `p` lists as it did (names, kinds, sizes, times): reading it again would change nothing, and would only restart the preview. */
static bool pane_unchanged(const struct app *a, const struct pane *p)
{
    if (p->found)
        return found_unchanged(p);
    struct pane tmp = { 0 };
    tmp.sort = p->sort;
    tmp.sort_desc = p->sort_desc;
    char err[200];
    if (list_dir(&tmp, p->cwd, a->show_hidden, err, sizeof(err)) < 0) {
        free(tmp.e);
        return false;                                                   /* (gone or unreadable: read it the usual way, which says so) */
    }
    bool same = tmp.n == p->n;
    for (int i = 0; same && i < tmp.n; i++)
        same = !strcmp(tmp.e[i].name, p->e[i].name) && tmp.e[i].dir == p->e[i].dir && tmp.e[i].broken == p->e[i].broken && tmp.e[i].size == p->e[i].size &&
               tmp.e[i].mtime == p->e[i].mtime;
    entries_free(&tmp);
    free(tmp.e);
    return same;
}

/* Called every turn of the loop: a change starts a short wait (several changes in a row make one reading), then a pane whose listing really differs is read again - not while a copy /
 * move / delete runs (its end reads them) or while the pointer holds a scroll bar. */
static void watch_poll(struct app *a)
{
    if (a->ino_fd < 0)
        return;
    watch_sync(a);
    char buf[4096] __attribute__((aligned(8)));
    ssize_t k;
    bool any = false;
    const char *dump = getenv("MELLAGUI_FILES_DUMP");                   /* (the tests' state file may lie in a watched folder: its own writes are no change) */
    const char *dump_base = dump && *dump ? (strrchr(dump, '/') ? strrchr(dump, '/') + 1 : dump) : NULL;
    size_t dl = dump_base ? strlen(dump_base) : 0;
    while ((k = read(a->ino_fd, buf, sizeof(buf))) > 0)
        for (char *q = buf; q < buf + k;) {
            const struct inotify_event *ev = (const struct inotify_event *)q;
            q += sizeof(*ev) + ev->len;
            if (dump_base && ev->len && !strncmp(ev->name, dump_base, dl) && (!ev->name[dl] || !strcmp(ev->name + dl, ".tmp")))
                continue;
            any = true;
        }
    if (any && !a->ino_due)
        a->ino_due = lm_mono_ms() + 200;
    if (a->ino_due && lm_mono_ms() >= a->ino_due && !a->job) {
        a->ino_due = 0;
        bool held = a->pane[0].sb_drag || a->pane[1].sb_drag;
        if (!held)
            for (int i = 0; i < (a->dual ? 2 : 1); i++)
                if (!pane_unchanged(a, &a->pane[i])) {
                    /* the preview belongs to the file under the cursor: when that file is the same, what is showing (a sound that plays, a video, a scrolled page)
                     * must not start again because something else in the folder changed */
                    const struct entry *was = row_entry(cur(a), cur(a)->sel);
                    char want[sizeof(a->pv.want)];
                    snprintf(want, sizeof(want), "%s", a->pv.want);
                    bool loaded = a->pv.loaded;
                    off_t sz = was ? was->size : 0;
                    time_t mt = was ? was->mtime : 0;
                    char name[PATH_MAX];
                    snprintf(name, sizeof(name), "%s", was ? was->name : "");
                    reread_pane(a, &a->pane[i]);
                    const struct entry *now = row_entry(cur(a), cur(a)->sel);
                    if (was && now && !strcmp(now->name, name) && now->size == sz && now->mtime == mt && loaded) {
                        snprintf(a->pv.want, sizeof(a->pv.want), "%s", want);
                        a->pv.loaded = true;
                    }
                    a->win.redraw = true;
                }
    }
}

/* Once a turn of the loop: what the shell printed; the folder it should be in. (A hidden panel's shell is read too: it must not stand still.) */
static void term_tick(struct app *a)
{
    a->term_wait = false;
    if (!tp_running(a->tp))
        return;
    bool changed = false;
    if (!tp_read(a->tp, &changed)) {                                    /* `exit`: the panel goes with its shell */
        term_hide(a);
        return;
    }
    if (changed && a->term_on)
        a->win.redraw = true;
    if (a->term_on) {
        const char *dir = term_dir(a);
        if (dir)
            tp_follow(a->tp, dir);
        a->term_wait = tp_tick(a->tp, lm_mono_ms());
    }
}

/* The language or the theme changed: the title is made again. */
static void look_event(struct wlwin *w)
{
    reread(w->data);                                                    /* (the "Connect to a server..." row is stored translated) */
    set_title(w->data);
}

int main(int argc, char **argv)
{
    wlwin_hidpi();                      /* draws through the wlwin_* calls only: sharp on a scaled screen */
    if (getenv("MELLAGUI_ASKPASS"))                                     /* ssh asks for a password through SSH_ASKPASS, which names this program (sftp.h) */
        return sftp_askpass_main();
    if (argc == 2 && !strcmp(argv[1], "--stream"))                      /* the helper that gives a network file to the viewer (netstream.h) */
        return netstream_serve_main();
    lm_theme_load_env();
    if (argc > 1 && !strcmp(argv[1], "--register-desktop"))
        return register_desktop();
    if (argc > 1 && !strcmp(argv[1], "--selftest"))
        return selftest();
    if (argc > 2 && !strcmp(argv[1], "--document-md")) {                /* a document / presentation as the Markdown the preview shows (tests, work on the converter) */
        char *md = NULL, info[120] = "", err[160] = "";
        size_t mn = 0;
        int r = xl_document(argv[2], &md, &mn, info, sizeof(info), err, sizeof(err));
        if (r != 0) {
            fprintf(stderr, "%s\n", r == -1 ? "not a document" : err);
            return 1;
        }
        fprintf(stderr, "%s\n", info);
        fwrite(md, 1, mn, stdout);
        free(md);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "--cert-json")) {                  /* a certificate / key file as the JSON the preview shows (tests) */
        FILE *cf = fopen(argv[2], "rb");
        if (!cf)
            return 1;
        unsigned char *cb = malloc((4 << 20) + 1);
        size_t cn = cb ? fread(cb, 1, 4 << 20, cf) : 0;
        fclose(cf);
        char info[160] = "";
        char *js = cert_json(cb, cn, info, sizeof(info));
        free(cb);
        if (!js)
            return 1;
        fprintf(stderr, "%s\n", info);
        puts(js);
        free(js);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "--font-info")) {                  /* what the font preview knows of a file (tests) */
        struct font_info fi;
        char ferr[160] = "";
        int fr = font_read(argv[2], &fi, ferr, sizeof(ferr));
        if (fr != 0) {
            fprintf(stderr, "%s\n", fr == -1 ? "not a font" : ferr);
            return 1;
        }
        printf("family=%s\nstyle=%s\nfull=%s\nversion=%s\npsname=%s\nglyphs=%d\nunits=%d\nweight=%d\nitalic=%d\nmono=%d\ncff=%d\nwoff=%d\nscripts=%s\nsample=%dx%d\n",
               fi.family, fi.style, fi.full, fi.version, fi.psname, fi.glyphs, fi.units, fi.weight, fi.italic, fi.monospace, fi.cff, fi.woff, fi.scripts, fi.alpha ? fi.w : 0, fi.alpha ? fi.h : 0);
        font_free(&fi);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "--pdf-text")) {                   /* the text of a PDF as the preview shows it (tests) */
        struct pdf_info pi;
        char *pt = NULL, perr[160] = "";
        int pr = pdf_text(argv[2], 40, 150000, &pi, &pt, perr, sizeof(perr));
        if (pr != 0) {
            fprintf(stderr, "%s\n", pr == -1 ? "not a PDF" : perr);
            return 1;
        }
        fprintf(stderr, "pages=%d title=%s author=%s created=%s\n", pi.pages, pi.title, pi.author, pi.created);
        fputs(pt, stdout);
        free(pt);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "--exe-json")) {                   /* what the preview shows of an ELF / PE file, as JSON (tests) */
        char einfo[200] = "";
        char *ej = exe_json(argv[2], einfo, sizeof(einfo));
        if (!ej)
            return 1;
        fprintf(stderr, "%s\n", einfo);
        puts(ej);
        free(ej);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "--data-json")) {                  /* a binary plist / torrent as JSON, a notebook as Markdown (tests) */
        FILE *df = fopen(argv[2], "rb");
        if (!df)
            return 1;
        size_t cap = 16u << 20, dn;
        unsigned char *db = malloc(cap + 1);
        dn = db ? fread(db, 1, cap, df) : 0;
        fclose(df);
        char dinfo[200] = "";
        size_t ml = 0;
        char *o = !db ? NULL : dn >= 6 && !memcmp(db, "bplist", 6) ? bplist_json(db, dn, dinfo, sizeof(dinfo)) : dn && db[0] == 'd' ? torrent_json(db, dn, dinfo, sizeof(dinfo)) : ipynb_markdown((char *)db, dn, &ml, dinfo, sizeof(dinfo));
        free(db);
        if (!o)
            return 1;
        fprintf(stderr, "%s\n", dinfo);
        puts(o);
        free(o);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "--arc-list")) {                   /* the entries the preview lists for an archive: kind, note, then name TAB size TAB time (tests) */
        struct arc_list al;
        char aerr[160] = "";
        int ar = arc_read(argv[2], 100000, &al, aerr, sizeof(aerr));
        if (ar < 0) {
            fprintf(stderr, "%s\n", ar == -1 ? "not an archive" : aerr);
            return ar == -1 ? 1 : 2;
        }
        printf("kind=%s total=%lld note=%s\n", al.kind, al.total, al.note);
        for (int i = 0; i < al.n; i++)
            printf("%s\t%lld\t%s\n", al.name[i], al.size[i], al.mtime[i]);
        arc_free(&al);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "--exif")) {                       /* the EXIF lines the preview shows for a picture (tests) */
        struct lm_exif ex;
        if (!lm_exif_read_file(argv[2], &ex))
            return 1;
        char el[12][200];
        int en = lm_exif_lines(&ex, el, 12);
        for (int i = 0; i < en; i++)
            puts(el[i]);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "--numbers-dump"))                 /* the structure of a Numbers file as text (work on the reader) */
        return xl_numbers_dump(argv[2]);
    const char *rail_env = getenv("MELLAGUI_FILES_RAIL"), *card_env = getenv("MELLAGUI_FILES_CARD");
    if (rail_env && !strcmp(rail_env, "0"))
        g_rails = false;
    g_card = g_rails;
    if (card_env && !strcmp(card_env, "0"))
        g_card = false;
    if (argc >= 2 && (!strcmp(argv[1], "--bars") || !strcmp(argv[1], "--card"))) {
        if (argv[1][2] == 'b')                                          /* --bars: the bar above, the key bar below, the line at the bottom */
            g_rails = g_card = false;
        else
            g_card = true;
        argv++;
        argc--;
    }
    const char *nav_env = getenv("MELLAGUI_FILES_NAV");
    g_nav = g_rails && !(nav_env && !strcmp(nav_env, "0"));
    if (argc > 2 || (argc == 2 && argv[1][0] == '-')) {
        fprintf(stderr, "usage: mellagui-files [--bars] [DIR | FILE | file:///URI | --selftest | --register-desktop]\n");
        return 2;
    }
    signal(SIGCHLD, SIG_IGN);                                           /* the programs we start are nobody's business afterwards */
    static struct app a;
    a.rep_rate = 25;
    a.rep_delay = 400;
    a.isize = ISIZE_DEF;
    a.tabs[0].n = a.tabs[1].n = 1;
    a.term_want_h = TERM_DEF_H;
    a.pane[0].last_click_row = a.pane[1].last_click_row = -1;
    a.hover = -1;
    a.cbtn_down = -1;
    wlrail_init(&a.ran[0]);
    a.dual = true;
    a.ino_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    a.ino_wd[0] = a.ino_wd[1] = -1;
    static struct fstate fs;
    state_load(&fs);
    a.split = fs.split;
    a.no_places = fs.no_places;
    if (fs.isize)
        a.isize = fs.isize;
    static const struct wlwin_ops ops = { .paint = paint, .global = global_event, .pointer = pointer_event, .keyboard = keyboard_event, .menu = menu_event, .look = look_event };
    if (wlwin_connect(&a.win, "mellagui-files", &ops, &a) < 0)
        return 1;
    if (wlwin_open(&a.win, N_("Files"), "mellagui.files", g_nav ? 1040 : 880, g_nav ? 560 : 460, 640, 240) < 0)
        return 1;
    wlclip_attach(&a.clip, &a.win);
    wlclip_accept_drops(&a.clip, drop_event, &a);
    wlclip_drag_over(&a.clip, drag_over_event);
    char start[PATH_MAX], cwd[PATH_MAX];
    const char *home = getenv("HOME");
    char select_name[NAME_MAX + 1] = "";
    if (argc == 2) {
        if (!getcwd(cwd, sizeof(cwd)))
            snprintf(cwd, sizeof(cwd), "/");
        char arg[PATH_MAX];
        uri_to_path(argv[1], arg, sizeof(arg));                         /* (a browser's "Show in folder" hands over a file: URI) */
        join_path(cwd, arg, start, sizeof(start));
        struct stat ast;
        if (!is_net(start) && stat(start, &ast) == 0 && !S_ISDIR(ast.st_mode)) {       /* a file: its folder, with the file chosen */
            char *slash = strrchr(start, '/');
            if (slash) {
                snprintf(select_name, sizeof(select_name), "%s", slash + 1);
                if (slash == start)
                    slash[1] = 0;
                else
                    *slash = 0;
            }
        }
    } else {
        normalize(home && *home ? home : "/", start, sizeof(start));
    }
    bool restore = argc < 2;                                 /* no folder asked for: the panes come back as they were left */
    if (restore) {
        a.act = fs.act;
        a.preview = fs.preview;
        a.show_hidden = fs.hidden;
        a.one = fs.one;
        a.pane[0].view = fs.view[0];
        a.pane[1].view = fs.view[1];
        for (int i = 0; i < 2; i++) {
            a.pane[i].sort = fs.sort[i];
            a.pane[i].sort_desc = fs.desc[i];
        }
    }
    struct stat sst;
    if (restore && fs.dir[0][0] && stat(fs.dir[0], &sst) == 0 && S_ISDIR(sst.st_mode))
        snprintf(start, sizeof(start), "%s", fs.dir[0]);
    if (!go_to(&a, &a.pane[0], start, select_name[0] ? select_name : NULL) && !go_to(&a, &a.pane[0], "/", NULL)) {
        fprintf(stderr, "mellagui-files: cannot list %s\n", start);
        return 1;
    }
    if (a.dual) {
        const char *second = a.pane[0].cwd;
        if (restore && fs.dir[1][0] && stat(fs.dir[1], &sst) == 0 && S_ISDIR(sst.st_mode))
            second = fs.dir[1];
        if (!go_to(&a, &a.pane[1], second, NULL) && !go_to(&a, &a.pane[1], a.pane[0].cwd, NULL))
            return 1;
    }
    for (int i = 0; restore && a.dual && i < 2; i++) {                  /* the other tabs, read only when they are shown */
        int at = fs.tabat[i];
        if (fs.ntab[i] < 2 || at < 0 || at >= fs.ntab[i] || strcmp(fs.tabdir[i][at], a.pane[i].cwd))
            continue;
        int before = 0;
        for (int t = 0; t < fs.ntab[i]; t++) {
            struct stat tst;
            if (t == at || stat(fs.tabdir[i][t], &tst) < 0 || !S_ISDIR(tst.st_mode))
                continue;
            int k = tab_add(&a, i, fs.tabdir[i][t]);
            if (k < 0)
                break;
            a.tabs[i].saved[k].view = fs.tabview[i][t];
            if (t < at)                                             /* it stood before the one that shows */
                tab_move(&a, i, k, before++);
        }
    }
    if (fs.termh)
        a.term_want_h = fs.termh;
    a.term_zoom = fs.termzoom;
    if (restore && g_nav && a.dual && fs.term) {                        /* the terminal was open: a new shell in it, the keyboard stays with the panes */
        a.win.bh = a.win.bh > 0 ? a.win.bh : 560;
        a.win.bw = a.win.bw > 0 ? a.win.bw : 1040;
        term_show(&a, false);
    }
    state_save(&a);                                                     /* (what the file holds now: it is only written when this changes) */
    if (strcmp(a.pane[0].cwd, start) != 0)
        msg(&a, "Could not open %s", start);
    else
        msg(&a, "%s", tr("F1 shows the keys: Tab switches panes, F3 previews, F5 copies, F6 moves, F8 deletes"));
    while (a.win.running) {
        int timeout = 250;
        if (a.rep_code) {
            int64_t wait = a.rep_next - lm_mono_ms();
            timeout = (int)LM_CLAMP(wait, 1, 250);
        }
        if (a.job)                                                      /* a copy / move / delete: the progress bar moves */
            timeout = LM_MIN(timeout, 80);
        if (a.snd_playing)                                              /* a sound file plays: the clock */
            timeout = LM_MIN(timeout, 250);
        if (a.preview && a.pv.kind == PV_VIDEO_WAIT)                    /* a video's picture is on its way */
            timeout = LM_MIN(timeout, 80);
        if (a.vp.fd && (a.snd_playing || a.vp.wait_first))              /* a video plays: pictures every 33 ms */
            timeout = LM_MIN(timeout, 8);
        if (fthumb_busy())                                              /* pictures of the icon view are being made */
            timeout = LM_MIN(timeout, 40);
        if (a.reread_at)
            timeout = (int)LM_CLAMP(a.reread_at - lm_mono_ms(), 1, timeout);
        if (a.ino_due)
            timeout = (int)LM_CLAMP(a.ino_due - lm_mono_ms(), 1, timeout);
        if (a.preview && !a.pv.loaded && a.pv.want[0]) {                /* a picture waits for the cursor to rest */
            int64_t wait = a.pv.due - lm_mono_ms();
            timeout = (int)LM_CLAMP(wait, 1, timeout);
            a.win.redraw = a.win.redraw || wait <= 0;
        }
        if (g_rails && a.dual) {                                        /* the drops of the rail are moving: a frame every 16 ms */
            struct wlrail L;
            files_rail(&a, &L);
            if (wlrail_step(&a.ran[0], &L, a.hover >= 0 && a.hover < 100 ? a.hover : -1, lm_mono_ms())) {
                a.win.redraw = true;
                timeout = LM_MIN(timeout, 16);
            }
        }
        if (a.term_wait)
            timeout = (int)LM_CLAMP(timeout, 0, 60);
        for (int i = 0; i < 2; i++) {                                   /* a search waits for the typing to rest, or runs */
            const struct found *f = a.pane[i].found;
            if (f && f->run)
                timeout = LM_MIN(timeout, 60);
            if (f && f->due)
                timeout = (int)LM_CLAMP(f->due - lm_mono_ms(), 1, timeout);
        }
        if (!(tp_running(a.tp) ? wlwin_step_fd(&a.win, timeout, tp_fd(a.tp)) : wlwin_step(&a.win, timeout)))
            break;
        term_tick(&a);
        search_tick(&a);
        if (a.preview && !a.pv.loaded && a.pv.want[0] && lm_mono_ms() >= a.pv.due)
            a.win.redraw = true;
        if (a.preview && a.pv.kind == PV_VIDEO_WAIT)                    /* (preview_update collects the picture when it is painted) */
            a.win.redraw = true;
        vp_tick(&a);
        snd_tick(&a);
        watch_poll(&a);
        if (fthumb_fresh())
            a.win.redraw = true;
        if (places_w(&a) && lm_mono_ms() - a.places_ms > 3000 && places_refresh(&a))          /* a disk was plugged in, or filled up */
            a.win.redraw = true;
        {
            bool live = wlclip_dragging(&a.clip);
            if (a.drag_live && !live) {                                 /* the drag is over: the program that took the files may move them in a moment */
                a.reread_at = lm_mono_ms() + 400;
                a.reread_n = 0;
            }
            a.drag_live = live;
            if (a.reread_at && lm_mono_ms() >= a.reread_at && !a.job) {
                reread(&a);
                a.win.redraw = true;
                a.reread_at = ++a.reread_n < 3 ? lm_mono_ms() + 1200 : 0;
            }
        }
        if (a.job) {
            a.win.redraw = true;
            if (atomic_load(&a.job->finished))
                job_finish(&a);
        }
        if (a.rep_code && lm_mono_ms() >= a.rep_next) {
            if (term_keys(&a))
                term_key_press(&a, a.rep_code);
            else
                handle_key(&a, lm_keymap_keysym(a.rep_code, a.win.mods));
            a.rep_next = lm_mono_ms() + (a.rep_rate > 0 ? 1000 / a.rep_rate : 40);
            a.win.redraw = true;
        }
        if (a.msg[0] && lm_mono_ms() >= a.msg_until) {
            a.msg[0] = 0;
            a.win.redraw = true;
        }
        state_save(&a);                                                 /* a folder, the preview, a sort ... changed: it is remembered */
    }
    g_state_last[0] = 0;                                                /* (the window closed last is the one remembered: another, e.g. a tab pulled out, may have written since) */
    state_save(&a);
    if (a.job) {                                                        /* the window is going: stop the work and wait for it */
        atomic_store(&a.job->cancel, true);
        if (a.job->threaded)
            pthread_join(a.job->thread, NULL);
    }
    snd_stop(&a);
    tp_stop(a.tp);
    wlwin_destroy(&a.win);
    return 0;
}
