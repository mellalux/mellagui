# Mail (mellagui-mail): an IMAP client

Asked for on 12.12.2026 ("alusta imap mailikliendiga"; then "stiil ikka meie oma", "tilganupud jne": the look is MellaGUI's own - drops of water on a rail, `wlcard` cards,
`wlsbar` scroll bars, the theme's colours). **Stage 1: reading. Stage 2: the launcher entry, remembered passwords, writing and sending (SMTP), draggable column widths. Stage 3 (14.12): attachments, drafts, signature. Stage 4 (14.12): HTML mail.** Later the same day: fonts and tables, replies that keep the letter's looks,
search, a cache, contacts, news feeds, invitations. Not done: IDLE, offline reading, threads, the card on the desktop.

## Files

* `client/mailmsg.[ch]` - a message as text: headers (folded lines, RFC 2047 words), dates, addresses, the MIME tree (multipart, base64, quoted-printable, charsets), HTML as
  text, modified UTF-7 (folder names). libc only. Character sets: UTF-8 / US-ASCII, ISO-8859-1 / 2 / 4 / 5 / 9 / 13 / 15, windows-1250 / 1251 / 1252 / 1253 / 1254 / 1257, KOI8-R
  (tables of `cptables.h` and `mailcp.h` - the second generated from Python's codecs like the first, no iconv); an unknown one is read as windows-1252, a stray 8-bit byte in "UTF-8"
  text as windows-1252 too (a mislabelled message), what is undefined is `?`. `mm_selftest()` has 400 damaged copies of a message that must not crash.
* `client/imap.[ch]` - IMAP4rev1, no library: one connection, ONE command in flight, the loop never waits. `imap_open` / `imap_pump` / `imap_cmd(done)` / `imap_close`; the reader cuts the
  bytes into responses (a line and the literals it announces with `{N}`, a literal may hold CRLF and `{3}`), `imap_parse` makes a tree (atoms, strings / literals, lists; `BODY[HEADER.FIELDS (..)]`
  and `[UIDNEXT 4]` stay one atom), the tag ends the command. The login is the engine's: `CAPABILITY`, then `AUTHENTICATE PLAIN` (the secret goes after the `+`, so any UTF-8 password
  works) or `LOGIN` when PLAIN is not offered, refused when the server says `LOGINDISABLED`, then `CAPABILITY` again. A command that gets no word for 90 s kills the line (a stalled
  network); the login has 40 s. Readers: `imap_folder_from` (LIST: `\Noselect`, special use `\Sent \Trash \Drafts \Junk \Archive`), `imap_msg_from` (a FETCH with UID FLAGS INTERNALDATE
  RFC822.SIZE and the header fields), `imap_status_from`, `imap_body_from`, `imap_reply_exists`, `imap_reply_code`. `imap_quote` / `imap_folder_arg` write the arguments (CR / LF / NUL refused).
* `client/mellagui-mail.c` - the window. `MELLAGUI_MAIL_DUMP=FILE` writes `state`, `layout`, `folder`, `msg`, `cur`, `att`, `text` lines after every paint (tests).
* `tests/fake_imap.py` - a small IMAP server on 127.0.0.1 (see its header: `FAKE_IMAP_USER / PASS / LOG / COUNT / NOMOVE / LOGINONLY / CHUNK / DROP_AFTER`).
* Tests: `TestMail` (11): `--selftest`, the folders / list / reading, trash + star + unread, a server without MOVE (COPY + flag + EXPUNGE), LOGIN fallback, a wrong password, a server that is not
  there, no account, saving an attachment, answers cut in 13-byte pieces, a connection that dies. Run alone: `python3 -I tests/test_mellagui.py TestMail`.

## The line

`security=ssl` (default, port 993) and `starttls` (143) run `openssl s_client -quiet -connect HOST:PORT -verify_return_error -verify_hostname HOST -servername HOST` (`-verify_ip` for an
address; `-starttls imap` for STARTTLS) as a child with three pipes - the same kind of helper as curl, ssh and ffmpeg elsewhere. **The certificate IS checked**: a refusal is explained in
words (`explain_child`: not trusted + the reason, wrong host name, refused, cannot find the server, not TLS on that port). The greeting is not waited for: CAPABILITY goes out at once (it
waits in the pipe through the handshake). `security=plain` is a non-blocking TCP socket, no encryption (the window says "Not encrypted!" in the status bar and on the card); the tests use it.
`$MELLAGUI_IMAP_OPENSSL` names another program. Tried 12.12.2026 against Google's server with a made-up login: the handshake and the certificate check went through, the login was refused
and shown as "The server refused the login: [AUTHENTICATIONFAILED] Invalid credentials". Never tried against a real account with a real password.

## The account

`$XDG_CONFIG_HOME/mellagui/mail.conf` (0600), `KEY=VALUE`: `host`, `port`, `security` (ssl | starttls | plain), `user`, `pass-cmd`. **The password is written only if the user ticks "Remember the password" (stage 2, see below).** Without `pass-cmd` or a kept one it is asked at
every start (the account card, stars); `pass-cmd=COMMAND` is run with `sh -c` (non-blocking, a child polled by the loop) and its first output line is the password (`pass show mail`, `secret-tool
lookup service mail`), the way mutt and isync do it. F5 / the first rail button after a failure runs it again. The card (rail, person button at the bottom): server (`name` or `name:port`), user,
password, SSL/TLS | STARTTLS | None; editing the server or user forgets `pass-cmd`. Not tried: OAuth2 (Gmail with a normal password does not work: it needs an app password).

### Stage 2: the password file, sending, launcher, widths

* **Kept password** (user asked "paroolid ka meelde"): the card's check box writes `mail-password` beside `mail.conf` (0600, temp file `O_EXCL` + rename, plain text like `cctv.conf`) - **only after the login
  has worked** (`pend_save` is done in `watch_connection` at READY; a refused password is never kept). Start order: `pass-cmd` > the file > the card. The file is used only when it is a regular file, owned by the user,
  with no group / other bits (`O_NOFOLLOW`); otherwise the card opens and says why. An empty password field with an unchanged account means "the kept one". A stale kept password gives "refused the login" and the
  file stays. Unticking the box deletes the file. `pass-cmd` stays the safer way (the Account help page says so). The session password is also in `app.sess_pass` (memory only, wiped at exit) for SMTP.
* **Writing**: rail pencil (Ctrl+N), reply (R; Shift+R or Shift+click = reply to all), forward (F). `compose_open` fills To / Cc / Subject / the quoted body (`mm_quote_reply`, `mm_prefix_subject`,
  `mm_reply_all`); a reply puts the caret ABOVE the quote; `In-Reply-To` and `References` are the original's `Message-ID` (the original's own References are not read). The card is `P_COMPOSE` (fields: wltext
  for To / Cc / Subject, `wlarea` - client/wlarea.[ch], a multi-line text area with wrapping, caret, scroll, clipboard (no selection) - for the text; a `wlsbar`); Tab / Shift+Tab move, Ctrl+Enter or Send sends,
  Esc / Cancel closes (a card that was typed into asks once more: "Cancel again to throw it away"). (Attachments, drafts and the signature: stage 3 below.)
* **Sending**: `client/smtp.[ch]` (one message, one connection, non-blocking; EHLO, `AUTH PLAIN` or `AUTH LOGIN`, MAIL FROM, RCPT TO each, DATA with dot stuffing, QUIT; any refusal fails the whole send with the server's
  words) over `client/mailnet.[ch]` (the TLS child `openssl s_client`, the plain socket and the explanation of openssl's complaints, now shared with imap.c; `$MELLAGUI_MAIL_OPENSSL`, or the old
  `$MELLAGUI_IMAP_OPENSSL`). STARTTLS uses `-starttls smtp` (openssl does the greeting; EHLO goes first on the clean stream - verified against a Python TLS server). The message is built by `mm_build`
  (`mailmsg.c`: CRLF, folded headers, RFC 2047 words for non-ASCII subject / names, quoted-printable UTF-8 body when needed, Message-ID from the From domain). Settings in `mail.conf`: `smtp=host[:port]`
  (default: `imap.X` -> `smtp.X`, else the same name), `smtp-port`, `smtp-security` (default SSL/TLS = 465, STARTTLS = 587, plain = 25), `name=` (the From name), `address=` (default: the user name when it has an `@`),
  `save-sent=0|1` (default 1, except hosts with "gmail" in the name: Gmail keeps sent mail itself). Same user and password as IMAP. After DONE the message is `APPEND`ed to the Sent folder
  (`imap_cmd_cont`, `\Seen`). The loop polls at 50 ms and waits on the SMTP fd while sending (wlwin_step_fd takes one fd). Not tried: a real provider (Gmail needs an app password; its SMTP is smtp.gmail.com:465).
* **Launcher / dock**: `Mail = [mail] mellagui-mail` in `src/dock.c`, `LM_DOCKICON_MAIL` (an envelope drawn with SDFs), name hints (mail, email, imap, thunderbird, evolution ...), theme colour `icon-mail`.
* **Widths**: the gaps between the three parts can be dragged (a 2 px accent line shows on hover); the widths are saved in mail.conf as `folders-width=` / `list-width=` when the button is released; the reading
  part keeps at least 200 px (`layout()` clamps).
* Tests (TestMail, 20): + sending (`tests/fake_smtp.py`: AUTH PLAIN / LOGIN, FAKE_SMTP_REJECT, writes N.eml / N.env), the Sent copy (`APPEND` in `tests/fake_imap.py`), reply with the quote and thread headers,
  a refused receiver, no address, the dragged widths. `mm_selftest` checks `mm_build` read back by `mm_parse`; `smtp_selftest` the dot stuffing and address checks.

### Several accounts (13.12, "kontode nimed" = mitut kontot)

* Up to `MAXACC` 8. `mail.conf`: global keys `folders-width`, `list-width`, `last` (the account opened at the start), then one `[Name]` section per account with the keys above; `id=` names its password file
  `mail-password.ID` (the first account of an older one-section file has no id and keeps `mail-password`; keys before any section are read as that account).
* One connection at a time: `switch_account` closes it and runs `begin_account` (session password in `accts_pass[]`, memory only > `pass-cmd` > the kept file > the card). A refused login forgets the session one.
* UI: the folder pane is an accordion (`acc_y`, `acc_at`, `acc_shut`): a header per account, the folders under the one in use (a click on its header folds them,
  the unread number stays on it; a click on another header goes there), then "Add account..."; dump `head` = the header of the account in use, `accadd`; Ctrl+1..9; the card (person button) edits the one in use: name, server, user, password, Remove (asked twice, deletes its
  password file, not the mail). The card is tighter on a low window (`acct_pitch`). Only the account in use is watched for new mail; no unified inbox.
* Tests: `TestMail` (22): + switching and `last=`, adding from the list and removing.

### The Outgoing page of the account card (13.12)

Two pills at the right of the card's title ("Incoming" / "Outgoing", PageUp / PageDown or Ctrl+Tab): `f_tab`. Outgoing: server[:port] (empty: derived, the label shows it: `card_target` -> `smtp_target` on the card's
values), user name (`smtp-user=`, empty: the IMAP one; **the password is always the incoming one**, a separate SMTP password is not supported), your name (`name=`), e-mail address (`address=`), SSL/TLS | STARTTLS |
None (`smtp-security=`, only written when clicked), "Keep a copy of sent mail" (`save-sent=`, only when clicked). Connect saves both pages and reconnects; a wrong address / server name or a missing password
is said on the card (`f_err`). Tests: `TestMail` (23).

### Autodetection and the card's field order (13.12, "kuidas google kontot lisada")

* The card's fields: address / user name, password, server (**empty = found**), account name. New account: type address + password, Connect. `client/mailauto.[ch]`: a child process (fork; the pipe is polled by
  `detect_poll`): the built-in providers (Gmail, iCloud, Outlook, Yahoo, Fastmail, Zoho, Zone) > `autoconfig.DOMAIN` / `.well-known` / `autoconfig.thunderbird.net` (curl, HTTPS only) > MX (Google, Outlook,
  zonemx.eu, else the list for the MX host's domain) > SRV > guess `imap.`/`mail.` on 993. Only the domain leaves the computer; unencrypted answers are refused; an untrusted find (SRV / MX pointing outside the
  domain) fills the card and waits for another Connect. Needs `-lresolv`. `address=` is set to the typed address; a `%EMAILLOCALPART%` user name is cut; spaces of a Gmail app password are removed.
* **Google**: 2-Step Verification + app password (myaccount.google.com/apppasswords); Outlook / Hotmail go through OAuth2 (the Outlook pill of the Add card, see "A Microsoft account" below). `mailauto_note()` says this on the card and after a refused login.
* The card's page tabs, security choice and the attachment chips are drop buttons (`wlcard_drop` / `wlwin_drop`), asked "ja tilganupud".
* Test env: `MELLAGUI_MAIL_CURL`, `MELLAGUI_MAIL_NODNS=1`, `MELLAGUI_MAIL_AUTO_PLAIN=1`. Tests: `TestMail` (24). Tried by hand against the real list: gmail.com, posteo.de, mail.ee, online.ee, hot.ee.

### The simple card for a new account (13.12)

"Add account..." (and the first start, and Settings > "Account..." with no account) opens `P_ADD`: drop buttons "Gmail" / "Other" (PageUp / PageDown), address, password, "Remember", buttons "By hand", "Cancel", "Add".
Add looks for the servers (Gmail: a name without "@" gets "@gmail.com"; the Gmail page tells how to make an app password). Not found, or an untrusted find, or "By hand": the whole card (`P_ACCOUNT`) with what was
typed. The whole card is also what Settings > "Account..." opens for an existing account. Tests: `TestMail` (25).

### Stage 3 (14.12): attachments, drafts, signature

* **Attachments**: "Attach" / Ctrl+O in the writing card shows the shared folder list (`wlpicker.h`, `multi`: Ctrl / Shift click marks several); chips under the text, the x takes one off.
  `MAX_ATT` 12 files, `ATT_BYTES` 20 MB together (`MAX_SHOW` is 32 MB now, so such a draft can be opened again). A forward takes the original's parts along. `mm_build` writes `multipart/mixed`
  (base64; a non-ASCII or long name as RFC 2231 `filename*0*=`, pieces cut between characters; `multipart/*` and `message/*` go as `application/octet-stream`). No drag and drop of files.
* **Drafts**: "Save draft" / Ctrl+S appends `(\Draft \Seen)` to the Drafts folder; the card stays until the server's answer (a refusal is shown on it). A message shown in Drafts has
  "Edit draft" (also Enter): To, Cc, Subject, text, files, In-Reply-To and References come back (`mm_edit_addresses`, `m.irt`, `m.refs`). When it is sent or saved again the old one is
  deleted (`drop_old_draft`, after the new one is safe). A draft that cannot be carried whole (HTML, too many / too big files) keeps its original. No autosave. Never tried with drafts of
  other programs or a real server. A server without a Drafts folder: said, nothing is created.
* **Quit / close** with an unsent, typed-into message asks once (`may_close`).
* **Signature**: per account, `signature=` in mail.conf (`\n`, `\\` escaped, `SIG_MAX` 1000), written on the third page of the account card ("Signature"; Connect saves it); put under a new
  message, above the quote of a reply / forward, after a `-- ` line. Not added to a draft that is edited.
* At most `MAX_RCPT` 50 receivers (before, those past 20 were dropped without a word). A big message: the send buffers no longer move on every write, a write counts as life for
  the idle timeouts, and the loop polls at 2 ms while bytes wait.
* Tests: `TestMail` (29), all passed 14.12.

### Stage 4 (14.12): HTML mail
* `client/htmlview.[ch]`: our own small HTML + CSS engine (tags that letters use, `<style>` with tag / .class / #id / descendant selectors, inline style, blocks, inline-block, tables with
  colspan / rowspan / % / px widths, lists, links, pictures). No scripts, no `@media`, no floats / positioning / web fonts; italic is a sheared upright face. Bounded everywhere (the input is hostile).
  `hv_selftest` (run by `mellagui-mail --selftest`) has a damaged-input loop.
* `client/mailhtml.[ch]`: the letter's page: `cid:` and `data:` pictures at once; net pictures **only after "Load pictures" (I)** - `curl` children (`$MELLAGUI_MAIL_CURL`), http / https only,
  no cookies or referrer, agent "mellagui-mail", 4 at a time, 5 MB / 20 s each, only PNG / JPEG / GIF / WebP, pixel caps. The choice is per opening of a letter, not remembered.
* `mailmsg`: `m->html` (also from a multipart/alternative whose plain part is the text), `part->cid`, `part->embedded` (shown by the page: no attachment chip, not forwarded), `mm_entity`.
* Window: a letter with HTML opens as a page (white, scaled to the reading column); a row under the date has "Text"/"HTML" (H) and "Load pictures". Hover shows the link's address in the bottom bar;
  click: http / https through `$MELLAGUI_XDG_OPEN` or `xdg-open` (no shell), mailto to the writing card. Replying and forwarding quote the plain text. A draft with HTML keeps its original.
* Tests: `test_an_html_letter_is_a_page` (`FAKE_IMAP_EXTRA=file.eml` adds a message to the fake server). Never tried with real newsletters.

### Stage 5 (14.12): writing with looks
* `client/mailedit.[ch]` replaces the plain `wlarea` of the writing card (the signature box is still a `wlarea`): an array of characters with style bits (bold / italic / underline), link and
  picture numbers; the paragraph kind (text, Title, List, 1. 2., Quote) sits on the `\n` that ends it (`last_para` for the last). Selection (Shift+arrows, drag, double / triple click, Ctrl+A),
  undo / redo (snapshots; a word of typing is one step), copy / paste (our own copy keeps its looks; an image/png or jpeg on the clipboard becomes a picture). Painted as a white page.
* Buttons act on the **release** (on the press, the release would land in the folder list that "Picture" opens). Ctrl+B / I / U / K / Z / Y. "Size" appears for a selected picture (150 / 300 / full, at most 600).
* Sending: only when there is any look or picture (`me_formatted`) is it multipart/alternative (plain text with `- `, `1. `, `> `, `<url>`, `[picture name]`) + HTML, the pictures in a
  multipart/related by Content-ID; else a plain message as before. Pictures count into the 20 MB. JPEG photos over 1600 px are made 1600 and re-encoded (quality 86, EXIF gone; `add_image`), PNG / GIF / WebP go as they are.
* Drafts: our HTML has `<meta name="generator" content="mellagui-rich">` and is read back by `me_set_html` (only what `me_html` writes); other HTML drafts keep their original as before.
  Reply and forward still quote plain text.
* The account card's green button is "Save" (an account that exists) or "Add".
* Tests: `me_selftest` (in `--selftest`), `test_words_with_looks_and_a_picture`. Never tried with a real receiver.
* Later the same day: text colour (8 of `me_color_rgb`, a swatch row), size (A- / A+: 12 / 14 / 18 / 24 px), alignment (Left / Centre / Right, in the high bits of the paragraph byte) as
  `<span style>` / `text-align`; files dropped on the card (`wlclip_accept_drops`; a picture over the words goes into them, else attached); the buttons are coloured drops
  (`paint_drop`, `tool_colour`; `paint_pill` colours a choice by its label, the ones not chosen darker). (Fonts, tables and quoting with looks came after: below.)

**Drafts / Sent folders (14.12):** by the server's `\Drafts` / `\Sent` mark, else by the last part of the name (Drafts, Draft, Mustandid; Sent, Sent Items, Sent Mail, Sent Messages, Saadetud ...).
No Drafts folder: "Save draft" sends `CREATE` first (`INBOX.Drafts` when all folders are under INBOX). A missing Sent folder is made the same way when the first copy is kept (`on_folder_made`).
Test: `test_a_missing_drafts_folder_is_made` (`FAKE_IMAP_NO_DRAFTS`).

## The window

Rail (drops): look for new mail (F5), new / reply / forward, delete (Del), read / unread (U), star (S) - dim while no message is chosen; at the bottom the account and help (F1, 3 pages). Three columns: folders
(INBOX, Drafts, Sent, Archive, Junk, Trash by special use, the rest by name; nested names indented; unread counts from `STATUS` for every folder, again on F5 and every 2 minutes), messages (newest
first by UID; the unread have a dot and a bold sender; a star `*` for flagged; the Sent / Drafts folders show the recipient; 100 at a time, "Load older messages" at the end), the message (subject,
sender, To, date, the attachments as chips - a click saves into `$XDG_DOWNLOAD_DIR` or `~/Downloads`, never over a file that is there: `name (1).ext` - then the text, wrapped, a scroll bar; "HTML
as text" when only HTML was sent). Choosing a message fetches `BODY.PEEK[]` (so the server does not mark it) and then sets `\Seen` itself; over 16 MB it is not fetched. Up / Down choose, Ctrl+Up /
Down the folder, PageUp / PageDown / Space the text. A choice of another folder bumps `gen`: the answers of the earlier one are thrown away (every callback carries a `struct ctx`).
Delete moves to the trash (`UID MOVE`, else `UID COPY` + `\Deleted` + `UID EXPUNGE`, else `EXPUNGE`); a message in the trash, or an account with no trash, asks first ("Delete for ever?") and expunges.
A `NOOP` every 30 s (when nothing else is going) brings `* N EXISTS`: more = fetch just the new ones, fewer = read the folder again. A dead connection: "The connection was lost" / "Could not connect" with
the reason, the status bar too; no reconnect by itself.

## Not done, and things to know

* Next: search (`UID SEARCH`); IDLE instead of the NOOP poll; a cache so that a start is not a full fetch; new mail of the other accounts; notifications through `mellagui-notify`; the desktop card; 
* A message is fetched whole; attachments are not fetched on demand (`BODYSTRUCTURE` would do it). HTML: no text selection or search in the page, pictures of a letter cannot be saved, no "always load from this sender", no dark version of a page.
* Sorting is by UID (the order of arrival), not by the Date header; no threads.
* After a delete the next message is chosen AND marked read (like choosing it); a "mark read after a pause" is not done.
* Everything is typed UI text in English (a rule of this project).

## Fonts, tables, quoting with looks (2026-12-14)

* **Fonts**: button Sans / Serif / Mono in the writing card (`me_font`, `me_elem.face`); `mailface.[ch]` draws serif and monospace from the system's DejaVu / Liberation files (none there: the labels' font).
  Written as `font-family` in the span; `htmlview` reads `font-family`, `<font face>`, `<code> <tt> <kbd> <samp> <pre>` too, so received letters show them.
* **Tables**: button Table (2 x 3, `me_insert_table`), Tab / Shift+Tab between cells (past the last: a new row), Enter / Down, Up, Esc leaves; +Row -Row +Col -Col show while a cell is open.
  A table is one 0xfffc element with `tab` pointing into `struct me_table`; a change makes a new state (undo). Cells are plain text (under 200 bytes, at most 20 x 8), no looks inside.
  Plain part: "a | b" lines. Read back from a draft (`me_set_html`).
* **Reply / forward of an HTML letter**: the letter goes below with its looks (`mh_quotable` in mailhtml.c: no scripts, forms, frames, event attributes, javascript: addresses, meta, comments;
  <style> kept), its cid pictures with it (`c_orig`, `c_inl`). A chip "The original letter goes below, with its looks / Edit as text x" turns it into a plain quote in the words. In the draft it sits
  between `<!--mg-quote-->` and `<!--/mg-quote-->` and comes apart again on reopening. Pictures on the net that the original names travel along (as in other clients). Plain letters as before.

## Search and the cache (2026-12-14)

* **Search**: the magnifier in the list's header (Ctrl+F or /), Enter runs `UID SEARCH CHARSET UTF-8 TEXT {n}` on the folder shown, the newest 200 hits are listed; x / Esc shows the folder again.
  Only the folder shown; the server does the looking.
* **Cache** (`mailcache.[ch]`, `$XDG_CACHE_HOME/mellagui/mail/`, 0700 / 0600, 200 MB, oldest go): the headers of up to 200 newest per folder (shown at once while the server is asked: `stale`,
  nothing is changed or deleted until then) and every letter that was read (not fetched again). UIDVALIDITY is checked. `cache=no` in an account's part of mail.conf keeps nothing (and removes
  what was kept); removing an account removes it. Not done: reading without a connection.
* Tests: TestMail `test_a_family_of_letters_and_a_table`, `test_an_html_letter_goes_along_with_its_looks`, `test_the_quoted_letter_can_be_taken_into_the_words`, `test_searching_a_folder`,
  `test_what_was_read_is_kept_on_this_computer` (the launcher sets XDG_CACHE_HOME); selftests of mailhtml and mailcache; fake_imap.py answers SEARCH.


## Contacts (2026-12-14)

* `mailbook.[ch]`: names and addresses in `$XDG_DATA_HOME/mellagui/contacts.vcf` (vCard 3.0, 0600; only FN and EMAIL are kept). Those a letter is sent to are added by themselves.
* Rail button Contacts (Ctrl+B): the card with the list, Name / E-mail, Keep (add or change), Remove, Write, Import (.vcf, 2.1 quoted-printable too); with a letter open its sender is ready in the fields.
* To / Cc offer up to six as a name or address is typed (start of any word of the name, or of the address; case and õäöü šž do not matter): Up / Down, Enter / Tab or a click; Esc closes.
* Tests: `test_contacts_are_remembered_offered_and_imported` (XDG_DATA_HOME is the test's own; the window is small so that the dock does not cover the card's buttons), mailbook selftest.

## News feeds (2026-12-14)

* `feeds.[ch]`: RSS 2.0, RSS 1.0, Atom; curl as for the letters' pictures (`MELLAGUI_MAIL_CURL`), 5 MB, 30 s. List `$XDG_CONFIG_HOME/mellagui/feeds`, read ids `$XDG_DATA_HOME/mellagui/feeds.read`,
  the last answers `$XDG_CACHE_HOME/mellagui/feeds/`. Fetched at the start, every 15 minutes while Mail is open, and with F5.
* In a box of its own at the bottom of the folder column (`news_box`: at most half of it, scrolls by itself): "News" with "+" (the card asks the address), each feed with its unread count; the shown one has "x" (asks). An item is read like a letter (HTML, links, "Read it on the
  site"; pictures only with "Load pictures"); U, Forward work, Reply / Delete / Star / search do not. Needs no working mail connection. Not done: folders of feeds, OPML, notifications.
* Tests: `test_news_feeds_are_added_read_and_removed` (`launch(feeds=True)` gives a curl of its own, nothing comes from the net), feeds selftest.

## Invitations (2026-12-14)

* A calendar file in a letter (`text/calendar`, `.ics`; also an alternative of the body, then named `invite.ics`) has a green chip "Add to calendar: name". A click puts its events into the
  calendar (`events.[ch]`, shared with mellagui-calendar; same UID replaces, a cancellation removes); Shift + click saves the file. No answer (accept / decline) is sent.
* Test: `test_an_invitation_goes_into_the_calendar`, events selftest.

## Contacts: more fields, from a letter (2026-12-14)

* A contact: name, e-mail, phone, company, address, birthday (free text), web, note; in contacts.vcf as FN, EMAIL, TEL, ORG, ADR, BDAY, URL, NOTE (the first of each on import; photos and the rest
  are dropped; a card without an e-mail address is not taken). The card: the list on the left, the fields on the right, Tab / Shift+Tab walk them.
* The letter's header has "Add contact" / "Contact" on the date's row (in a letter of one's own: the first receiver); it opens the card with that person. A `.vcf` / `text/vcard` attachment has a
  chip "Add to contacts: name" (Shift + click saves the file).
* Tests: `test_the_sender_of_a_letter_is_kept_with_more_than_an_address`, `test_a_vcard_in_a_letter_goes_into_the_contacts`, mailbook selftest.

## Field menus, the note, emptying the trash (2026-12-14)

* Right click on a text field (contacts, writing card To / Cc / Subject / link, account cards, feed address, search): wltext's menu (`field_menu`); a password field offers only Paste and Clear.
  The note of a contact and the signature are areas (Cut all / Copy all / Paste / Clear).
* The note is several lines (a `wlarea` with a scroll bar, up to 1199 bytes; `\n` in the vCard). In it Enter is a new line, Ctrl+Enter keeps.
* The trash's list has "Empty" in its head (not while searching or before the server answered): a card asks, then `STORE 1:* +FLAGS (\Deleted)` + `EXPUNGE` (every message of the folder, those
  not loaded too), and the folder's cache is dropped. Test `test_the_trash_is_emptied_after_asking`.

## New mail notifications (2026-12-14)

* `mailwatch.[ch]`, `mellagui-mail --watch`: a process without a window, one a session (flock `$XDG_RUNTIME_DIR/mellagui-mail-watch.lock`, its pid inside). Started by the compositor at login (not
  headless, not kiosk) and by the Mail window (at start, after a login, by the notification switch). It ends when the session's socket or mail.conf goes, with nothing to watch or `notify=no`.
* Every account with a remembered password or `pass-cmd`: `EXAMINE INBOX`; where the server has IDLE it rings at once (`imap_idle` / `imap_idle_done`, ended every 5 min), else every 60 s NOOP + `UID FETCH next:*` headers; unread ones are told by `mellagui-notify` ("New mail from X" / "N new
  messages", the account's name first when there are several). What was seen is in `$XDG_STATE_HOME/mellagui/mail-watch`, so mail that came while the computer was off is told at the next start
  (at most the newest 100); the first time nothing is. A lost line: again in 30 s; a refused login: in 10 minutes. Only INBOX; a click on the card does not open the letter.
* The bell on Mail's rail switches it (`notify=no` in mail.conf). Env for tests: `MELLAGUI_MAIL_WATCH=0` (start none), `MELLAGUI_MAIL_WATCH_MS`, `MELLAGUI_MAIL_NOTIFY`; fake_imap.py
  `FAKE_IMAP_DELIVER`, `FAKE_IMAP_NOIDLE`. Tests `test_new_mail_is_told_of_without_a_window`, `test_the_bell_switches_the_notifications`. Never tried against a real server.

## Conversations (2026-12-14)

* `mailthread.[ch]` (`mt_rows`, `mt_selftest`): Message-ID / References / In-Reply-To (union-find), and a subject with Re:/Fwd:/Vs:... joins the letter of the same base subject before it. Only the
  messages of the shown folder (not Sent), not feeds. The list header's button, `threads=yes` in mail.conf. `a->mtop` is a row; `rows_build` before every use of `a->rows`. Click = open and unfold,
  the number / Left folds, Delete takes one letter. `struct imap_msg.ref`; list cache format 2 (older kept lists are dropped). Dump `tbtn`, `thr`. Test `test_conversations_are_one_row`.

## A sender's pictures always (2026-12-14)

* "Always" beside "Load pictures" adds the From address to `mail-pictures` beside mail.conf (0600); such letters load their pictures when opened; "Ask for pictures" takes it back. A From line can be
  forged. Dump `tpbtn`. Test `test_the_pictures_of_a_sender_can_be_loaded_always`.

## Marking text in a letter (2026-12-14)

* Drag over the letter; Ctrl+A all, Esc none, Ctrl+C or the right-button menu copies. Plain text by letters (byte offsets into `cur.text`, so no wrap newlines), an HTML page by words (`hv_text_at`,
  `hv_select`, `hv_selection`; a new layout, e.g. a resized window, forgets it). A link opens on release when the pointer did not move. Not in the header lines (From, Subject). Dump `seltext`,
  `tbox`. Test `test_text_of_a_letter_is_marked_and_copied` and part of `test_an_html_letter_is_a_page`.

## A click on the notification (2026-12-14)

* `mellagui-notify -a mail/ACCOUNT/UID` (4th field of the `notify` settings key; only this form is taken) -> `lm_wm_notify_mail`; a left click on the card (`note_open`) brings the Mail window forward
  and starts `mellagui-mail --open ACCOUNT UID`. A window holds `$XDG_RUNTIME_DIR/mellagui-mail-DISPLAY.lock`, so a second start only leaves `...open` there and ends; the window reads it every turn
  (`want_poll`): account, INBOX, NOOP, the letter; gives up after 20 s, waits while a card is open. With several new letters the newest is opened. The compositor's part works after a new login.
  Tests `test_a_click_on_a_notification_opens_the_letter`, `test_a_start_for_a_notification_opens_that_letter`.

## Answering an invitation (2026-12-14)

* A letter with a `METHOD:REQUEST` calendar part whose ORGANIZER is someone else gets "Answer ADDRESS:" with Accept / Maybe / Decline (`ev_reply` in events.c, `invite_part` / `invite_answer`): the
  METHOD:REPLY goes as `invite.ics` (`MM_REPLY_TYPE`, the one attachment type with parameters) through the writing card, so it is kept in Sent and errors show there; Accept / Maybe also put the event
  into the calendar, Decline removes it by UID. The organizer's address comes from the file, not from From - that is why it is shown. Which button was pressed is remembered only while the window
  runs. No answer to one occurrence of a series beyond RECURRENCE-ID copied; never tried against Outlook or Google. Dump `ivbtn`; test `test_an_invitation_is_answered`.

## The desktop card (mellagui-gadget mail)

The unread mail on the desktop. Settings > "Card on the desktop" (`card_toggle`, `deskcard_toggle("mail", "300x240", ...)` writes `gadgets/mail.conf`; the card's pid file is
`$XDG_RUNTIME_DIR/mellagui-mail-card.pid`). The card never talks to a server: the watcher (`mellagui-mail --watch`, mailwatch.c) sees the card
(`deskcard_pid("mail")`, or `MELLAGUI_MAIL_CARD=1`) and writes `$XDG_RUNTIME_DIR/mellagui-mail-card` (0600: `a INDEX UNSEEN NAME`, then
`m INDEX UID<TAB>FROM<TAB>SUBJECT`, newest first, 12 per account, INBOX only). With the card there it looks even when `notify=no`, and follows letters read or
removed elsewhere (EXPUNGE / FETCH while idling). The card starts the watcher itself once a minute (a second one ends at once; `MELLAGUI_MAIL_WATCH=0` stops
that, for tests). A click on a letter runs `mellagui-mail --open INDEX UID`; the list scrolls (wheel, wlsbar). Only accounts with a remembered password or pass-cmd.
Test: `TestMail.test_the_desktop_card_lists_the_unread_and_a_click_opens_the_letter` (fake_imap answers `UID SEARCH UNSEEN`).

## Settings (rail gear, Ctrl+,)

`P_SETTINGS` (`paint_settings`, `settings_geo`, `settings_switch`): On / Off for new mail notifications (`notify`), the desktop card, conversations
(`threads`), keeping mail on this computer for the account in use (`cache=no`; switching off forgets the kept copy at once); the list of senders whose pictures
are always loaded (`mail-pictures`) with an x to take one off (wlsbar); "Account..." opens the account card. The rail has no bell, card or account button: they are here.
Test: `TestMail.test_the_settings_card_switches_and_forgets_trusted_senders`.

## Finding words in the open letter (Ctrl+G)

Ctrl+F stays the folder's search. Ctrl+G or the letter's right-button menu (`find_begin`) puts a field over the letter (`paint_find`; at the bottom when the found
place is at the very top); typing finds at once, Enter / Ctrl+G goes on, Shift back, Esc or x ends; another letter or "Text"/"HTML" closes it. `find_show` folds
case (ASCII, Latin-1, Š Ž) and runs of blanks, and marks the place with the text marking (so Ctrl+C copies it): in the HTML page through `hv_flat` /
`hv_item_span` (whole words are marked), in plain text by bytes. Test: `TestMail.test_words_are_found_in_the_open_letter` (dump `lfind`).

## When an opened letter becomes read

`mark-read=` in mail.conf: absent / 0 = at once, seconds (Settings cycles 3 and 10), `never` = only by hand (`mark_opened`, `mark_poll`; leaving the letter or the
Read / unread button ends the wait; feed items are read at once). Test: `TestMail.test_an_opened_letter_is_marked_read_later_or_by_hand`.

## Moving letters to another folder

Drag a row onto a folder (`dg_uid`, the folder under it is framed), M or "Move to..." of the row's right-button menu (`P_MOVE`, `paint_move`, scrolls; dump
`mv`); the menu also has Open, Read / unread, Star, Delete (the row's letter, without opening it). `move_message` = UID MOVE, or COPY + expunge; Delete uses it
too. Moving a letter that is not the open one leaves the open one alone. Not for feeds, a kept (stale) list, one letter at a time.
Test: `TestMail.test_letters_are_moved_by_the_menu_the_key_and_by_dragging`.

## Several letters at once

Ctrl+click (the open letter is in from the start) and Shift+click (from the last click) fill `mark[]` (uids; a folded conversation goes as a whole); the header
says "N chosen" (dump `mk=1`). Delete, moving (M, card, drag of a chosen row), Read / unread, Star and the row menu then act on all (`move_letters`,
`flag_letters`; the open letter goes last, `marked_in_order`). A plain click, Up / Down, Esc or another folder let go. Not for feeds; Ctrl+A stays the letter's
text. Test: `TestMail.test_several_letters_are_chosen_moved_flagged_and_deleted`.

## Folders: new, renamed, deleted

The right button on a folder ("New folder inside...", "Rename...", "Delete...", "New folder...") or on the header of the account in use ("New folder...")
(`m_dir`, `folder_card`, `P_FOLDER`; dump `fncard`). CREATE / RENAME / DELETE with `imap_folder_arg` (modified UTF-7), then LIST again (`on_list` with aux 1
keeps the shown folder; renaming it follows, deleting it goes to INBOX first). Special folders cannot be renamed or deleted, a folder with subfolders cannot be
deleted; Enter does not confirm a deletion. Test: `TestMail.test_folders_are_made_renamed_and_deleted` (fake_imap knows RENAME and DELETE).

"Mark all as read" in the folder's right-button menu (only the folder shown): `read_all`, one `STORE 1:* +FLAGS.SILENT (\\Seen)` (the older letters too).

The "Empty" button over the list is for the junk folder too (`can_empty`).

"Save as file" in a row's menu (only for the open letter): `save_letter` writes the raw letter (`a->raw`, kept by `show_letter`) as `<subject>.eml` into Downloads (`save_download`, shared with the attachments). Test: `test_a_letter_is_saved_as_an_eml_file`.

Unread only: the round button left of the conversations button in the list header, or O (`unread_only`, `unread_toggle`; `rows_build` drops the read rows, the open and chosen ones stay; not kept between runs; dump `ubtn2`). Test: `test_only_the_unread_letters_can_be_listed`.

Bcc: a "Bcc" chip at the right of the Cc field opens a row of its own (focus 4; Tab order To, Cc, Bcc, Subject, text: `c_step`); `c_bcc` goes to the server as RCPT only, the message has no such header, a draft keeps it (`c_draft_hdr`, `mm_out.bcc`, `mm_msg.bcc`). Test: `test_a_blind_copy_is_sent_but_not_written_in_the_message`.

## News: folders, OPML, new items

* Feeds have a folder: the third column of `$XDG_CONFIG_HOME/mellagui/feeds` (`address<TAB>title<TAB>group`, `fd_feed.group`). The News box lists the feeds of no folder first, then each folder
  (in the order of its first feed) with its feeds under it (`news_list`, `news_n`; a row is a feed >= 0 or a folder heading < 0; `gshut[]` = the folded ones, not kept). A click on a heading folds it;
  a folded one shows the sum of the unread. The right button on a feed: Refresh, Folder... (the card of `P_FOLDER` with mode `FN_GROUP`, `feeds_set_group`), Remove...; on the heading: Add a feed..., Refresh all.
* OPML: the Add card takes a file name (starting with / or ~) instead of an address: `feeds_import_opml` (outlines with `xmlUrl`; an outline with others in it is a folder, one level of names kept; the title
  from `title` / `text`; the feeds that were there stay). The News heading's menu has "Save the list (OPML)" (`feeds_export_opml`, to Downloads). Not done: nested folders (the innermost one's name is used).
* New items: `feeds_poll` counts what the fetch brought that was not in the feed before and is not read (`fd_feed.fresh`; a feed that was empty tells nothing, so a new feed does not flood); `feeds_tell`
  shows one card per feed with `mellagui-notify` (`$MELLAGUI_MAIL_NOTIFY` names another program) unless the notices are off. Only while the window is open (the watcher knows of mail only).
* Test: `test_an_opml_list_makes_folders_of_feeds_that_tell_of_new_items` (`typex` knows / and ~).

## Big letters, and the looks of a table's cells

* A letter bigger than `big_letter()` (1 MB; `$MELLAGUI_MAIL_LARGE` / `_FIRST` for tests) is fetched in part first: `BODY.PEEK[]<0.N>` (N = 128 kB). Its words come at once, `a->partial` is set (never cached), a green chip "Load the whole letter  N MB"
  (`attpart = -1`, dump `attrest`) and a click on any attachment chip fetch the rest (`load_whole`, `on_body` aux 2; the clicked file is saved when it is there: `pend_att`). Forward, editing a draft and "Save as file" wait for the whole
  letter. A letter over `MAX_SHOW` (32 MB) shows its words but cannot be loaded whole. Not done: fetching one MIME part (BODYSTRUCTURE), so the whole letter comes even when one file is asked for.
  Test: `test_a_big_letter_comes_in_part_and_its_attachment_when_asked_for` (fake_imap cuts `<0.N>`).
* Cells of a table: `me_table.fmt[]` (`ME_CF_*`: bold, italic, alignment, one of 5 tints). While a cell is open the buttons B, I and the alignment one work on the cell, and "Shade" (only in a table) goes through the tints
  (`me_cell_format`, a new table state so undo works). They are written as the `style` of the `<td>` and read back from a draft written here. Test: `test_the_cells_of_a_table_have_looks_of_their_own`.

## Buttons over the letter (reply, all, forward, delete, move)

* A row of five pills over the letter's subject (`a->abtn[]`, painted at the start of `paint_reading`, `head_height` grew by 34): Reply, All (reply to all), Forward, Delete, Move (the "Move to" card). In a
  News item only Forward. Hover id 30030+k; dump `hact K X Y`. Test: `test_the_letter_has_its_buttons_over_it`.

## Search in every folder (Ctrl+Enter in the search line)

* `global_search` opens the card `P_GLOBAL`: it goes through the selectable folders one at a time (`g_step`: `EXAMINE`, `UID SEARCH CHARSET UTF-8 TEXT {n}`, headers of the newest `GS_EACH` = 15 of the hits),
  at most `GS_MAX` = 300 rows; the answers carry `g_gen` so a closed card ignores the late ones. A click on a hit (`g_choose`) shows the folder it is in and opens the letter (`pend_uid`, done in `on_headers`);
  at the end (or on Close) the folder that was shown is selected again (the server's EXAMINE must not stay). Dump `gsearch run= n= found=`, `gs X Y FOLDER|SUBJECT`.
  Test: `test_every_folder_is_searched_and_a_hit_is_opened_in_its_folder`. The search line also takes `from:` `to:` `cc:` `subject:` (a value with spaces in quotes), `since:YYYY-MM-DD`, `before:YYYY-MM-DD`, `is:unread` / `is:read` / `is:starred` (`search_build`: an ASCII value is a quoted string, the one value that is not becomes the literal and goes last), for one folder and for all folders; test `test_a_search_can_name_the_sender_the_day_and_the_state`. In a news feed the search line filters its items by title, author and text (`feed_list`).

## Rules (Settings, "Rules...") and "Block sender"

* `$XDG_CONFIG_HOME/mellagui/mail-rules` (0600), a line per rule: `account<TAB>field<TAB>text<TAB>action<TAB>folder` (field 0 From, 1 To, 2 Subject; "has" = a part of it, any case; action 0 move to the folder,
  1 mark read, 2 star, 3 delete (to Trash), 4 junk (to the junk folder, else Trash)). The first rule that fits a letter is the only one done. `rules_run` goes through the INBOX when it is shown and online:
  the letters whose uid is above the one of the last run (`$XDG_DATA_HOME/mellagui/mail-rules-seen`, per account); the first run only notes where the INBOX ends, so old mail is left alone. The card's
  "Run on INBOX" does every letter. The rules work while the window is open (not in the background watcher). The card is `P_RULES` (`rules_geo`, `rules_act`, `rules_pointer`); a dropdown pill
  turns by a click; "x" at a row removes the rule. A row's right-button menu has "Block sender" (a From rule to the junk folder, run at once). Dump `rules n= mine= field= act= fo= text=`, `rlf/rla/rlo/rlb`.
  Test: `test_rules_deal_with_letters_and_a_sender_can_be_blocked`. Not done: several conditions in one rule, rules on other folders, a spam score.

## Reading with no connection

* The folders are kept (`folders_keep`, in the cache as the pseudo-folder ".folders", validity 1) each time the server lists them; when the connection is not there at the start, or is lost (`PH_FAILED`),
  `offline_enter` brings them back (`folders_kept`), sets `a->offline` and shows the INBOX from the kept list; the folders switch (`select_folder` works with `offline` and `PH_FAILED`: only the kept list) and a letter that was
  read before opens from its kept copy (`open_message`); one that was never read says "not kept" in the status line. The reading part says "No connection" when nothing is open; Refresh tries again.
  Nothing is kept for an account with "cache=no". Test: `test_without_a_connection_what_is_kept_can_be_read` (the test's `launch(again=True)` starts again on the same directories with the server gone).

## A Microsoft account (OAuth2, device code)

* `client/mailoauth.[ch]`: the sign-in of Outlook.com / Hotmail / Microsoft 365. The person needs an app registered at Microsoft (Entra: public client, "Allow public client flows", delegated permissions
  `IMAP.AccessAsUser.All`, `SMTP.Send`, `offline_access`); its Application (client) ID is what this program asks for - no secret. In the account card: the pill "Outlook" (the second field is then that ID), "Add".
  The account is then `auth=oauth2`, `oauth-client=ID`, optional `oauth-tenant=` (default "common") in mail.conf, host outlook.office365.com:993 SSL and smtp.office365.com:587 STARTTLS.
* The flow (`oauth_begin` / `oauth_tick` in mellagui-mail.c): a kept refresh token (the file `mail-oauth[.ID]` beside mail.conf, 0600, written only when "Remember the sign-in" is ticked) is exchanged for a new
  access token at every start and Refresh; without one the card `P_OAUTH` shows the page and the code ("Open this page ... type ABCD-EFGH") and polls the token endpoint (curl, `interval` seconds) until Microsoft
  is said yes to. A refused refresh token (`invalid_grant`) is deleted and the code card comes. The access token is never written; it is given to `imap_open` / `smtp_start` as the "password"
  `OAUTH_PFX` + token and `imap.c` / `smtp.c` log in with `AUTHENTICATE XOAUTH2` / `AUTH XOAUTH2` (a server without it: "does not take a sign-in with a Microsoft account"). `f_pass`/`accts_pass` are
  `OAUTH_TOK + 64` bytes for it.
* curl gets its body on stdin (`--data-binary @-`): no code or token is ever on a command line. Only the client id, the scope and the codes go to login.microsoftonline.com (or `$MELLAGUI_MAIL_OAUTH_URL`);
  `$MELLAGUI_MAIL_CURL` is another curl; `$MELLAGUI_MAIL_OUTLOOK_TEST=imaphost:port,smtphost:port` makes the Outlook pill use those plain servers (tests).
* The access token is renewed by itself after about 50 minutes (`oauth_tick`: the refresh token of the session, `oa_rt`, `oa_when`, `$MELLAGUI_MAIL_OAUTH_AGE` seconds for tests; a renewal that fails is tried again in 5 minutes and the old token is used until then). Not done: the background new-mail watcher for such an account (it needs a password file), other providers' OAuth
  (Gmail with its own app), a device code in the About / Help text. Tests: `test_a_microsoft_account_signs_in_with_a_code_and_keeps_the_login_only_when_asked` (`fake_microsoft`: a curl script; fake_imap
  `FAKE_IMAP_OAUTH`, fake_smtp `FAKE_SMTP_OAUTH`), `oauth_selftest`.

## "All Accounts": the folders of every account in one list

* The first group of the accounts pane (only with two or more accounts): the header "All Accounts" (a click unfolds it, the first time it shows Inbox) and under it Inbox, Sent, Drafts, Junk, Trash
  (`UNI_N`, `acc_all`, `all_y`; `acc_at` gives `ACC_ALL` for the header and `ACC_ALL - 1 - r` for a folder; dump `allrow`, `unirow R X Y W H`). A folder shows the newest 60 letters of that kind
  from every account (`uni_select`: what each account keeps on this computer, `role_folder` finds the folder by its attribute from the kept ".folders" list; the account in use is saved first), newest
  first, the sender (for Sent and Drafts: the receiver) written as `[account] name`. `a->uni` is the role shown (-1: a folder of the account in use), `a->ms_acct[]` the account of every row.
  Only the kept lists: an account never opened (or with `cache=no`) is not in it, and Refresh reads the kept lists again.
* The list is read only: Reply, Delete, Move, flags, the row's menu and dragging do nothing there. A click on a row (`uni_go`, through `open_message`) does what a notice's click does: `want_set` with
  `want_role` switches to the account, selects the folder of that kind and opens the letter. Ctrl+I opens the Inbox of "All Accounts". "Add account..." is not in the pane any more: Settings has it.
  Test: `test_all_accounts_has_the_folders_of_every_account_in_one_list`.

## Sending from another account

* Settings, "New messages go out through": a click goes round the open one (empty) and every account (`send-from=NAME`, a global line of mail.conf). A new message starts with that account when its password is
  known in this session (it has been opened once; `sender_ok`), else with the one in use; an answer, forward or draft always starts with the one in use.
* The writing card has a "From" row (with two or more accounts; `cgeo.from`, dump `cfromb`, `compose ... from=N`): a click opens a menu of the accounts (those that cannot send yet are grey: "open it once");
  `a->c_acct` is the choice. `sender()` is the conf used for the From name and address, the SMTP server and user (`smtp_target`) and the password (`accts_pass[c_acct]`). The signature is the one of the account
  the card was opened with (it does not change when another is chosen). A copy in Sent is kept only when the sending account is the open one (the IMAP connection is its); otherwise the status line says so.
  A draft is saved in the open account's Drafts. Test: `test_a_message_goes_out_through_the_account_that_is_chosen`.

## The HTML of a message that is written

* The writing card's tool row ends with "HTML" (`T_SOURCE`, `src_toggle`): the body turns into the code the message goes out as (`me_html`, the pictures kept in `c_srcimg` so that "cid:" still finds them),
  a plain text area (`c_srca`, a `wlarea` with a scroll bar); the other tools are hidden, the button now reads "Editor". Typing, selecting, copying and pasting are the area's.
* Back to the editor: `me_set_html` reads the code; if it cannot (tags the editor does not know), the card says so and stays as code. Sending (or saving a draft) while it is code sends the text as it is as the
  HTML part (the plain part is made of it with `mm_html_text`); the quoted original is put in before `</body>` as always.
* Test: `test_the_code_of_a_message_can_be_edited_as_html` (tool 23). The Settings card's buttons are Add... / Edit... / Rules... / Close with tips; Edit opens the card of the account in use (another account is chosen on the card).

## Rules with two conditions, in any folder (Settings, "Rules...")

* A rule has a first condition (From / To / Subject + words) and an optional second one (`rl_field2` 0 = none, `rl_text2`; Tab goes between the text fields); both must hold (`rule_matches`).
  A rule also has a folder it works in (`where`, "" = the INBOX, where it works by itself for new letters; another folder works only through the button "Run here" of the card: `rules_run(a, all)`).
  The file `mail-rules` has `account\tfield\ttext\taction\tfolder\tfield2\ttext2\twhere` per line (the old six columns still read). Dump `rules ... field2= where= focus=`, `rlf2 rlw rlt2`.
  Test: `test_a_rule_can_have_two_conditions_and_work_in_another_folder`.

## A page's picture, and pages in dark colours

* The right button on an HTML letter's picture: "Save picture" (`a->m_pic`, `hv_image_at` / `mh_image_at`; `save_picture` puts the picture on white and writes a PNG through `lm_png_encode_xrgb` into Downloads).
  Settings, "HTML letters in dark colours" (`dark-pages=yes`, `ST_DARK`): `mh_paint` turns the page's colours round (`c' = 255 - 2Y + c`: the light becomes dark, the hues stay) when `mh.dark`.
  Test: `test_a_picture_of_a_page_is_saved_and_a_page_can_be_dark`.

## A Google account (Gmail, its own sign-in)

* The Add card's fourth choice "Gmail login" (`f_google`). Google wants an app of the user's own (Google Cloud, a "Desktop app" OAuth client): its ID and secret are typed in the second field with
  a space between (`oauth-provider=google`, `oauth-client=`, `oauth-secret=` in mail.conf; a desktop app's secret is no real secret). Hosts: imap.gmail.com:993 SSL, smtp.gmail.com:587 STARTTLS
  (`MELLAGUI_MAIL_OUTLOOK_TEST` swaps them for the tests); IMAP and SMTP use XOAUTH2 as for Microsoft.
* mailoauth.c `oauth_google_start`: PKCE (S256, `lm_sha256`), a listener on 127.0.0.1 with a port the system chooses, the page's URL in `oauth.url` ("Open page" opens it in the browser, the card shows no
  code). The browser comes back to the listener with `?code=&state=`; an answer with another `state` (or none) is ignored; then the code is exchanged through curl for the access and refresh tokens
  (`oauth_google_refresh` renews). Silent renewal, "Remember the sign-in" (`mail-oauth[.ID]`) and the forgetting work as for Microsoft. Test: `test_a_google_account_signs_in_through_the_browser_and_the_loopback_address`.
  Never tried with the real Google (only the fake token endpoint: `MELLAGUI_MAIL_OAUTH_URL` + `MELLAGUI_MAIL_CURL`).

## New mail of a Microsoft or Google account without the window

* The watcher (`mellagui-mail --watch`, mailwatch.c) now also looks at accounts with `auth=oauth2`: it reads the kept refresh token (`mail-oauth[.ID]`, only if it is the user's own and 0600), asks for
  an access token (`oauth_sync_token`, up to 25 s, once per login) and logs in with it; a refresh token that comes back is kept in its place (written to a new file and renamed). An account whose sign-in
  was not remembered has no file and is not watched. Test: `test_new_mail_of_a_microsoft_account_is_told_of_by_the_watcher_with_a_token_of_its_own`.

## Folders of feeds inside folders

* A feed's group is a path: "Outer/Inner" (`fd_feed.group[160]`; `feeds_set_group` tidies it: no empty names, no blanks round a name). The News box shows a heading for every level (`news_level`;
  a heading entry is `-(first feed * 8 + depth) - 1`, `head_feed`, `head_depth`, `head_path`), indented by depth; folding a folder (`gshut` holds the whole path) hides what is inside it; the number
  on a folded folder counts the unread ones of everything inside. The "Folder..." menu of a feed takes the path with "/". OPML import keeps the whole way (a "/" inside a name becomes "-"), export writes
  folders in folders (`opml_level`). Test: `test_folders_of_feeds_can_hold_folders`.

## Printing (Ctrl+P, "Print...")

* The open letter (not a feed's item) goes to CUPS: `print_letter` writes the headers (From, To, Cc, Date, Subject, the names of the attachments) and the letter's text to a 0600 file in XDG_RUNTIME_DIR and runs
  `lp -t SUBJECT FILE` (the default printer; `pr_run` of printers.c, no shell, 15 s), then deletes the file. The line under the list says what CUPS answered ("Sent to the printer: request id is ...") or why not.
  In the letter's right-button menu ("Print...  Ctrl+P" in the body's, "Print..." in the row's). Printers are added in Settings, Printers. Only the text is printed (no HTML layout, no pictures).
  Test: `test_a_letter_goes_to_the_printer_with_ctrl_p_and_the_menu` (a fake `lp` first on PATH).

## A message that was not sent comes back (autosave)

* While a message is being written (and has been touched: `c_dirty`) it is kept every 8 s (`MELLAGUI_MAIL_AUTOSAVE_MS` for tests) in `mail-compose` beside mail.conf (0600, plain text:
  `to= cc= bcc= subject= acct=` lines, an empty line, the text; `autosave_write`, written to a `.new` file and renamed). `compose_free` (sent, saved as a draft, thrown away) removes it. At the first look
  online with no card open `autosave_tick` reads a file that is the user's own and 0600 and opens a new message with it ("This message was not sent when the window closed ..."). The looks (bold, links)
  and the files are not kept. Test: `test_a_message_that_was_not_sent_comes_back_after_the_window_was_closed`.

## One file of a big letter alone (BODYSTRUCTURE)

* A letter bigger than the first part (`MELLAGUI_MAIL_FIRST`, 128 kB) is opened in part; at once `UID FETCH uid (UID BODYSTRUCTURE)` (`on_structure`, `bs_walk`: the leaves with a name, `a->bs[16]`: name, section
  "2.1", transfer encoding, size) makes the file chips (`attpart = -2 - k`, dump `bsatt K X Y W H name= sect=`). A click fetches only `BODY.PEEK[section]` (`fetch_section`, `on_section`), decodes base64 /
  quoted-printable and saves it into Downloads; the whole letter does not come (its chip "Load the whole letter" is still there). Tests: `test_one_file_of_a_big_letter_is_fetched_alone_by_its_section`,
  `test_a_big_letter_comes_in_part_and_its_attachment_when_asked_for` (tests/fake_imap.py now has BODYSTRUCTURE and numbered sections). Not done: messages inside a message (message/rfc822) are not listed.

## Printing: which printer

* "Print..." / Ctrl+P asks CUPS (`lpstat -p`, `-d`; `pr_parse`) which printers there are: with two or more a menu of them opens (the default says so, disabled ones are grey; `m_dir` 6, `pr_name[]`)
  and `lp -d NAME` is used; with one or none `lp` takes the default. Test: `test_a_letter_goes_to_the_printer_with_ctrl_p_and_the_menu` (fake `lp` and `lpstat`).
* A letter shown as a page (HTML, not "Text") is printed as it looks (`print_page`): the page is laid out for 760 logical pixels at scale 2, `hv_paint` fills 1520x2150 pieces (A4's shape, at most 30) that
  are written as PNG files into a 0700 directory in XDG_RUNTIME_DIR, and `lp -t SUBJECT [-d P] -o fit-to-page page-01.png ...` prints them (the files and the directory go afterwards; the window's own layout is
  set again). Always on white (never the dark colours), with the pictures that are loaded; a line of text can be cut between two pages; the headers (From, Subject) are not printed on it. Test:
  `test_a_letter_that_is_a_page_is_printed_as_it_looks`.

## "Remind me if there is no answer"

* The writing card's tool "Remind: off / 1 day / 3 days / 7 days" (`T_REMIND`, `c_remind`). When the message has gone, `followup_add` appends `due<TAB>user@host:port<TAB>Message-ID<TAB>subject` to
  `$XDG_DATA_HOME/mellagui/mail-followups` (0600; `MELLAGUI_MAIL_REMIND_UNIT` = seconds in a "day", for tests). The watcher (`mellagui-mail --watch`, mailwatch.c `fu_start` at the end of every look) asks
  the INBOX of that account `UID SEARCH OR HEADER IN-REPLY-TO "id" HEADER REFERENCES "id"` for a message that is due; none = a notice "No answer yet" with the subject; the line goes either way.
  Only the INBOX is looked at (an answer a rule moved elsewhere counts as none); only accounts the watcher has a password / token for. Tests: `test_a_sent_message_can_ask_to_be_told_of_when_no_answer_comes`,
  `test_a_message_with_no_answer_is_told_of_by_the_watcher_when_it_is_due` (fake_imap now knows `OR HEADER`).
* Not done: sending at a chosen time (it needs something that holds the SMTP login while Mail is closed).

## Junk from the row's menu, ready texts

* The row's menu ends with "Junk" (moves the letter to the account's junk folder; in the junk folder it reads "Not junk" and moves it to the INBOX). No score or learning: a filter needs a trusted corpus.
  Test: `test_a_letter_goes_to_the_junk_folder_from_its_menu`.
* The writing card's tool "Template" (`T_TEMPLATE`): a menu of the kept texts (up to 8, file `mail-templates` beside mail.conf, 0600, "@@ name" lines), "Keep this text as a template" (named by the first line)
  and "Forget a template..." (`template_menu`, `template_event`, `m_dir` 7 / 8). A template is typed into the message at the caret (`tpl_insert`, plain text). Test: `test_a_text_is_kept_as_a_template_and_put_into_another_message`.

### The account card's automatic fields, folded folders, moving accounts and folders (15.12)
* **Automatic fields** (`card_auto`, `AF_*`): the Incoming page has a *Port* field beside the server (default 993 for SSL/TLS, else 143); the Outgoing page has server, *Port* (465 / 587 / 25 by the chosen security), user name, your name and address - none is empty. A field that follows is grey; typing replaces it (the caret enters it with the text selected), emptying it makes it follow again. `app.f_auto[]` is what the card last put in, `f_own` bit i = the user's own value. Saved: what follows is NOT written (`smtp=`, `smtp-port=`, `smtp-user=` stay absent; the address only when it is not the user name), a server and port of the user's own as `smtp=host:port`; the name is written as shown (a guess from the part before the @: "jaan.tamm" -> "Jaan Tamm"). `host:port` typed in a server field goes to the port field when the caret leaves (`card_split`). Tab order: incoming user, password, server, port, account name, box; outgoing server, port, user, name, address, box (Shift+Tab goes back).
* **Folded folders**: a folder with folders inside has a triangle (`folder_toggle`, `app.fshut`, session only, this account); `folder_hidden` / `folder_row` map the list to its rows (`frow_y`, `acc_folders`); a folded folder shows the unread count of what is inside; Ctrl+Up / Down skip them.
* **Moving**: a press on an account header or a folder, then the pointer going 8 px, carries it (a line shows where it goes and its name follows the pointer); a press that does not move is a click as before (`account_row_click`). Accounts: `account_move` (mail.conf's order). Folders: only among their brothers (`folder_drop`, `folder_reorder`); the order is `mail-folder-order` next to mail.conf ("account TAB path" lines), used by `folder_cmp` (`g_ord`; a folder it does not name comes after, in the usual order). Tests: `test_accounts_are_put_in_another_order_with_the_mouse`, `test_folders_with_folders_inside_fold_*`, `FAKE_IMAP_FOLDERS`.

## Opening a big mailbox fast (2026-12-16)

* **INBOX first**: `on_list` selects the INBOX and only sets `counts_due`; the `STATUS` of every folder is asked from `watch_connection` once nothing else waits (before, 40 folders = 40 round trips ahead of the SELECT).
* **Kept mail during the login** (`a->early`): `start_connect` shows the kept folders and the INBOX's kept list at once (`stale`, so nothing is changed by it); `on_list` keeps that folder and the open letter and only sends the SELECT. A failed login: `offline_enter` takes it over.
* **Only what is new**: with a kept list of the same UIDVALIDITY, `on_select` asks `FETCH lo:exists (UID FLAGS)` (the newest 100..200); `on_sync` drops what is gone, takes the flags, and `on_missing` fetches the headers of the unknown UIDs alone (more than 100 unknown: the whole page as before).
* Measured against fake_imap.py with `FAKE_IMAP_DELAY_MS=60`, 40 folders, 300 letters, kept list: letters on screen 0.38 s -> 0.03 s, list up to date 2.95 s -> 0.49 s. Not measured against a real server.
* Tests: `TestMail.test_the_inbox_comes_first_and_only_what_is_new_is_fetched`, `test_the_kept_letters_are_up_before_the_login_is_over`.

### The account card: another account, and the port (16.12)
* With two or more accounts the card's title is a button (`acct_pick`, dump `acctpick`) that lists them (`m_dir` 10); a choice goes through `edit_pending` and opens at the same page (`edit_tab`). Unsaved incoming settings are asked about once: choosing the same account again leaves them. Test `test_another_account_is_chosen_on_the_account_card`.
* A security button takes a usual port with it (`card_set_sec`: 993 / 143, 465 / 587 / 25), also one that was saved with the account (`smtp=host:587` loads as the user's own); any other port stays. Test `test_the_usual_port_follows_the_security_buttons`.
* **An existing account's card saves by itself** (`card_autosave`): account name, the Outgoing page, signature, colour and the Sent copy - when the caret leaves a field, at a click on a button (`card_tick` in the loop) and when the card or the window closes. Incoming server, port, security, user name, password and Remember (`card_hard`) only with Save: a new connection is made, and a half typed server must not be sent the kept password. Test `test_the_account_card_saves_without_the_save_button`.

### System folders (16.12)
* Some servers mark no folder `\\Sent` / `\\Trash` / `\\Drafts` / `\\Junk`: `folder_roles` gives a part nobody has to the folder called so at the top or right under INBOX, wherever a folder list comes in (LIST, the kept `.folders`, the background LIST). Empty, delete / rename being off and the bold names all read `attr`. INBOX, Sent, Drafts, Junk, Trash are drawn bold. Test `test_system_folders_are_known_by_their_names` (`FAKE_IMAP_NO_SPECIAL=1`).
* In `folder_cmp` the system folders are first (INBOX, Drafts, Sent, Junk, Trash) before the dragged order (`mail-folder-order`) is looked at. Test `test_system_folders_stay_first_in_an_order_of_the_users`.

### The writing card's buttons, plain text (16.12)
* `TOOL_ORDER` is rows of groups (-1 a group, -2 a row, -3 what stands at the right edge); widths are of the longest label (`tool_w`), what shows is `tool_shown`.
* "Plain text" (`T_PLAIN`, `c_plain`, kept as `plain-text=yes`): no looks buttons or shortcuts, the letter goes as text/plain. Over formatting it asks once, pictures of the words become attachments, a quoted letter becomes words. A draft with looks opens formatted. Test `test_a_letter_can_be_written_as_plain_text`.

### Kept folder order, reconnecting (16.12)
* `folders_kept` sorts what it reads: `on_bg_list` keeps another account's folders in the server's order.
* `retry_connection`: `PH_FAILED` is tried again after 5 / 15 / 30 / 60 s (`MELLAGUI_MAIL_RETRY_MS` in tests), with the kept view left up (`early`), not after a refused login, not for OAuth. Before this only Refresh connected again and the kept view looked nearly normal, without "Empty". Tests `test_kept_folders_are_shown_in_order_however_they_were_kept`, `test_a_lost_connection_comes_back_by_itself`.
* A new letter, a reply and a forward are written and sent without the IMAP connection (SMTP); no Sent copy then, and it is said. Why a connection died goes to stderr (the session's `mellagui.log`). Test `test_a_message_is_written_and_sent_without_the_imap_connection`.
