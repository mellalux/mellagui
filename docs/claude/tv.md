# Television and radio (mellagui-tv)

Part of the project instructions (see CLAUDE.md). "above" / "below" may point into another file of this folder: search `docs/claude/`.

* **television and radio** (2026-12-10; `client/mellagui-tv.c` the window, `client/tvplay.[ch]` one stream, `client/tvlist.[ch]` the channels and fetching;
  app id `mellagui.tv`; launcher button *Television* = `Television = [tv] mellagui-tv` in `DEFAULT_LAUNCHER`, icon `LM_DOCKICON_TV` = a TV set with
  its antenna (dock guess words `television`, `radio`, `iptv`), palette `icon-tv`; `mellagui-tv [URL] [--size WxH] | --selftest`; a URL that one of the
  lists has keeps its name). Four lists on the left rail (Ctrl+1..4): **Estonia** (built in, `tvlist_estonia`: ETV / ETV2 / ETV+ as
  `https://sb.err.ee/live/NAME.m3u8`, the ERR radios as `https://icecast.err.ee/*.mp3|opus`; all were checked by hand 2026-12-10), **Favourites**
  (starred), **World TV** (the iptv-org list `https://iptv-org.github.io/iptv/index.country.m3u`, ~13 000 lines, cached as
  `$XDG_CACHE_HOME/mellagui/tv/iptv-countries.m3u` for a week; one stream listed under several countries is ONE entry whose group is all of them: 11 400
  entries; `$MELLAGUI_TV_WORLD=FILE` is read instead and never fetched), **World radio** (radio-browser.info's JSON API through
  `all.api.radio-browser.info`: at first the 400 most voted stations, cached a day as `radio-top.json`; Enter in the search asks three questions at once,
  `search?name=` / `tag=` / `country=`, merged without duplicates and ordered by votes; the list then shows them unfiltered). The search field filters
  the list as it is typed (`tvlist_match`: every word in name, group or note, case and accents ignored, Cyrillic lowered); Esc empties it (also when the
  field has no focus).
  **Playing** (`tvplay.c`): ONE ffmpeg per stream, `-re -i URL`, the picture as raw `bgr0` on fd 1 (scaled and padded to a fixed 1280 x 720 canvas, 1920 x
  1080 when the view is wider than 1300 buffer pixels; `-fps_mode passthrough`), the sound as s16le 48 kHz stereo on fd 3, its messages (`-loglevel
  info -nostats`) on fd 2, parsed by `tvplay_parse_line` (codecs, size, fps, `icy-*`, `StreamTitle`, errors, and "no such stream": ffmpeg 8 says
  `Failed to set value '0:v:0' for option 'map'`). A stream without a picture (a radio played as TV) or without sound is started again without that
  output. The sound passes through the program (8 KB buffer; the volume 0..150 % and the level are applied there, `tvplay_scale`) to the player of
  `ffaudio.h` (new `ffaudio_exec_player`); the pipes on both sides are shrunk to 16 KB. **The sound is the clock**: nothing is read from ffmpeg while the
  player's pipe is full. The pictures wait in a queue (`NBUF` 18) for the measured sound delay (FIONREAD of both pipes + the buffer + 100 ms of the
  player, smoothed), so lips and words meet. HLS: the master playlist is fetched first (`tvlist_hls_variant`: the highest BANDWIDTH, or the lowest with
  *Quality: lightest* of the right-click menu, `quality = low`) and only that variant is given to ffmpeg; a master with a separate audio rendition is
  given whole. HTTP options only for http(s): `-user_agent` / `-referer` from the M3U's `#EXTVLCOPT`, `-rw_timeout` 20 s, `-reconnect*` for non-HLS.
  No data for 30 s = failed, none for 15 s while playing = ended; an ended stream (or one that played and failed) is opened again up to 5 times, 1.5 s
  x try apart (`RETRIES`; counting starts again after 30 s of playing). An Icecast radio is asked every 25 s what plays now (`tvfetch_icy_start`: curl 4 s
  with `Icy-MetaData: 1`, exit 28 counts as done; `tvlist_icy_title`, a Latin-1 title becomes UTF-8). The idle inhibitor is held while a picture plays
  (not for a radio).
  **Window**: rail (Estonia, Favourites, World TV, World radio | Stop/Play, Sound off, Full screen | Help), the list (330 px: search, a line of news,
  rows of 44 px with a number, a TV / radio mark, the name, group · note, a star at the right: a click on it toggles the favourite), the picture (16:9,
  black bars) or for a radio the name, the title, the description and a 64 step level history; a status line with the codecs and a volume slider
  (100 % snaps). Keys: Up / Down / PgUp / PgDn / Home / End choose, Enter plays, digits type a channel number (1.3 s), Space stop / play, M, + / -, wheel
  over the picture = volume, F / F11 / double click = full screen (there Up / Down / PgUp / PgDn zap; Esc leaves), S stars what plays, / or Ctrl+F the
  search, F1 help (`wlhelp.h`, three pages), Ctrl+Q; media keys play/pause, next / previous. Right click on a row or the picture: Play/Stop, favourite,
  Copy the address, Quality, Full screen. **The rail and the list are repainted only when `side_signature` changes** (between pictures their pixels are
  copied back): with ETV2 playing the program went from 46 % to 21 % of a core; drawing only for a new picture (the sound's movement does not ask for a
  picture; the level does, for a radio) was the other half of that. ffmpeg itself takes ~60 % (H.264 720p on the dev machine; VAAPI does not start
  there).
  **Files**: `$XDG_CONFIG_HOME/mellagui/tv.conf` (`volume`, `quality`, `tab`, `last`, `fav = kind<TAB>name<TAB>url<TAB>group<TAB>logo<TAB>ua<TAB>ref<TAB>note<TAB>guide id<TAB>favourite group`, `panel`, `list`, `closed`);
  the cache `$XDG_CACHE_HOME/mellagui/tv/` (the lists, `master.m3u8`, `icy.bin`). Fetching is curl in a child (`tvfetch_*`, `$MELLAGUI_TV_CURL`,
  User-Agent `MellaGUI-TV/1.0`), polled, through `FILE.part`.
  **Logos** (2026-12-10, `client/tvlogo.[ch]`): the M3U's `tvg-logo`, radio-browser's `favicon`, for ERR's built-in channels fixed addresses in
  `tvlist_estonia` (ETV / ETV2 / ETV+ from iptv-org's logo database, the radios ERR's own `s.err.ee/www/images/favicon/*@2x.png`; Klassikaraadio and KlaRa
  have the ERR logo; a favourite starred before had none and gets it from the built-in list at start-up). A row is: number, a 52 x 30 tile with the logo
  (light tile, a dark one for a light logo on a see-through ground, `tvlogo_is_light`: a tenth see-through and the seen pixels lighter than 0.82), the
  name; without a logo the tile has the TV / radio mark. The radio view and the "Connecting..." screen show a big one (220 x 100) above the name.
  `tvlogo_get` answers at once: a logo on disk is decoded then (`lm_img_load_alpha`: PNG, JPEG, GIF, WebP, ICO, BMP, SVG; files over 2 MB or a PNG over
  4096 x 4096 are not), kept at most 256 px, fitted to the box (area average / bilinear over premultiplied colours; two sizes kept); one not on disk is
  queued, and `tvlogo_poll` (every tick) fetches the newest asked for, 4 at a time (curl, 15 s); a queued one not painted for 5 s is let go (scrolled
  away). Files: `$XDG_CACHE_HOME/mellagui/tv/logos/<fnv64 of the address>.img` (`$MELLAGUI_TV_LOGOS` = another folder); an empty file = no logo there
  (HTTP error, not a picture), asked again after a day; a logo is fetched again after 60 days. Only http(s) is fetched; a local path is read in place
  (regular files only). `tvlogo_gen` is in the rail and list's signature, so the cached list is painted again when a logo comes. Dump: `row ... logo=0|1`.
  **Programme guide (EPG)** (2026-12-10, `client/tvepg.[ch]`): ERR's TV channels from ERR's own API
  `https://services.err.ee/api/v2/schedule/getSchedule?channel=etv|etv2|etvpluss` (today's programmes, `startTime` / `endTime` / `programName` / `lead`;
  a `*` after a title is ERR's mark of a repeat; no date parameter works), kept as `err-NAME.json` and fetched again after 3 hours (20 minutes when its
  last programme ends within 2 hours). **ERR's radios** (2026-12-10; found in Jupiter's script): `https://services.err.ee/api/radioSchedule/
  getTimelineSchedule?day=D&month=M&year=Y&channel=vikerraadio|raadio2|klassikaraadio|raadio4|raadiotallinn` answers a JSON array (not `{data}`) of
  the local day 00-24 (`programName`, `contents[0].heading` = the episode, `contents[0].lead` in HTML: block tags become blanks, inline ones go,
  `&nbsp;`); a radio is ERR's by its `icecast.err.ee/NAME*` address (`tvepg_err_radio_name`, radio-browser's `.opus` ones too); kept as
  `err-radio-NAME.json`, fetched again on another day or after 3 hours (so after midnight the guide is empty until the new day is fetched: the minute
  repaint asks). The R2 / KlaRa web channels have only one all-day entry: not used. The description of an ERR programme is "heading - lead" when the
  heading is the episode's own. `$MELLAGUI_TV_EPG_ERR_RADIO` = a pattern with one `%s` (tests). World radio has no guide (epgshare01 has a few radios
  in UK1 and the AUDACY1 file, but their names do not match radio-browser's); instead **"Played lately"**: the titles a playing station sends (the
  ICY poll and ffmpeg's `StreamTitle` / `title`, `icy_remember`, 24 kept, reset by `play()`, not by a retry) are listed newest first in its guide panel;
  the radio view shows "HH:MM - HH:MM title" of the programme on the air between the name and the song. A channel is ERR's by its address `sb.err.ee/live/NAME.m3u8` or its tvg-id `ETV.ee` / `ETV2.ee` /
  `ETVPlus.ee`. The world: epgshare01.online's XMLTV files, one or more a country (`epg_ripper_DE1.xml.gz`, 0.5-4 MB packed, ~20 MB XML; none for
  Estonia; iptv-org's own hosted guides are gone since 2023); which there are is read from the folder's index page (`index.html`, a week). A channel needs
  the M3U's `tvg-id` (now kept: `tv_channel.id`, the 9th field of a favourite in tv.conf, older lines without it still load), its country is the id's
  suffix; it is found in that country's files by the id without `@SD` (case ignored), by the id or name+country without dots and case
  (`tvepg_norm`), or by the name = the display name (about 55 of Germany's channels; few of Latvia's). The file is unpacked (`tvepg_gunzip`, own inflate
  of img.c) and read in a **forked child** (nice 10) that writes only the programmes from 4 hours ago to 36 hours ahead as `NAME.txt`
  (`C\tid\tname`, `P\tid\tstart\tstop\ttitle\tdesc`; Germany: 11 700 programmes, 0.4 s in the child, 3.8 MB), kept 12 hours; the window reads that
  (the sound's pipes hold only ~0.2 s: the window must never parse the big file itself). Descriptions are cut at 600 bytes; `\n` written out in a text
  becomes a blank. A failed fetch is tried again after 10 minutes. Fetching: one small slot (the index, ERR) and one big slot (a country) at a time; a
  queued country not asked for again within 3 s is let go (typing a search moves the guide through many channels).
  `tvepg_get(.., fetch)` answers at once; fetch is true for the guide's channel, the channel played, and the rows of Estonia and Favourites (World TV's
  rows only show what is loaded already). **Window**: a row shows `HH:MM title` of the programme on the air and a 120 px progress line under it; the
  status line `name · title · codecs`; **G** or the rail button *Programme guide* (`RB_GUIDE`, `ic_guide`) opens a 400 px panel at the right of the view
  (the picture makes room): the channel chosen in the list (follows the cursor; in full screen the one that plays), the programme before the one on the
  air and the rest, day separators, the one on the air with its progress, "N min left" and its description (7 lines), a click opens another one's
  description (and its time span), the wheel scrolls, Esc closes it first. Every list repaint includes the minute (`time / 60`) in the side signature
  and the loop wakes on the minute. Dump: `row ... now=TITLE`, `guide open= state=(0 none 1 loading 2 ready 3 failed) n= top= pick= channel= now=`,
  `gprog i y h` (the programmes' rows in the panel). `$MELLAGUI_TV_EPG_ERR` (URL prefix + channel name) and `$MELLAGUI_TV_EPG_XMLTV` (the folder, its
  index = the folder's own listing) for the tests.
  **Reminders** (2026-12-10, `client/tvremind.[ch]`): a programme to come, opened in the guide, has a button *Remind me* / *Reminder on, N min
  before* (`guide_bell`, dump `gbell x y w h i`); R toggles the opened one; a bell marks reminded rows (`gprog i y h remind`). Kept in
  `$XDG_CONFIG_HOME/mellagui/tv-reminders` (`lead = MINUTES`, default 5, 0..120, chosen in Settings, see below; `r = start<TAB>end<TAB>fired<TAB>tv|radio<TAB>channel<TAB>
  address<TAB>title`). A reminder fires `lead` minutes before the start, or at once when found later while the programme still runs ("... started at
  HH:MM."); the card is the settings key `notify` (`ETV2 at 20:00` / `Film starts in 5 minutes.`, 20 s; the window binds `mellagui_settings_v1`) plus
  the OSD; the loop wakes for the next one; ended ones are pruned. **Without a window**: a window that quits (Ctrl+Q, the close button) with one waiting
  starts `mellagui-tv --reminders` (`tvremind_spawn_daemon`: /proc/self/exe, setsid, double fork, fds closed), which writes its pid to
  `$XDG_RUNTIME_DIR/mellagui-tv-reminders.pid`, re-reads the file every <= 20 s, fires through `mellagui-notify -t 20000` beside it (MellaGUI's own
  program, so the compositor takes the card), marks `fired` BEFORE showing, and quits when none waits, on SIGTERM, when the pid file is not its own or
  when `$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY` is gone (the session ended). A window that starts stops it (`tvremind_stop_daemon`: only a process whose
  cmdline has `mellagui-tv` and `--reminders`, waits up to 0.5 s while it is not a zombie), so a reminder is never shown twice. A window killed by a
  signal does not start it. Not tried: a reminder across a suspend, or when the session ends and starts again (the process quits, the next window
  takes the reminders over and fires the missed ones that still run).
  **Settings** (2026-12-10): a card (`set_open`/`set_paint`/`set_pointer`/`set_key`), opened by the gear at the bottom of the rail (`RB_SET`, above
  Help) or the list's menu (*Settings...*, `M_SET`). Pill choices (`set_pills`, measured with `small_w`, wrapped to more lines in a narrow window):
  the reminders' time *At the start*, 1, 2, 5, 10, 15, 30, 60 min (a time written by hand in the file is a pill of its own between them) and the
  picture quality *The best* / *The lightest* (the same `quality` as the menu's toggle, `set_quality`: an HLS channel that plays restarts). A choice
  takes effect and is saved at once. Under the minutes, **the reminders' list** (`set_reminders`): all of them by their start (`set_order`),
  5 rows at once (`SET_ROWS`, the card grows by them; the wheel over the list scrolls, a thin bar shows where), each "Today 20:00" / "Tomorrow
  06:30" / "Sat 12.12. 21:00", the channel, the title ("(on now)" when it runs, "(told)" when fired, dimmed) and a round x that deletes it
  (`tvremind_remove`, saved at once; dump `spill ... value` = -100 - its index in the file). The card only has Close (Esc / Enter; a click outside closes too). Left / Right step the minutes, Up / Down the
  quality. A longer time makes a waiting reminder that is now due fire at once. Dump: `settings open= lead= high=`, `spill x y w h value`
  (value = minutes, -1 best, -2 lightest).
  **Subtitles** (2026-12-10, `client/tvsubs.[ch]`): found 10.12. that ERR's web player (jupiter.err.ee, `services.err.ee/api/v2/category/
  getByUrl?url=etv&domain=jupiter.err.ee` -> `liveMedia.src`) plays `live.err.ee/live/etv.m3u8` (etv2, etvpluss): a Broadpeak master with the
  sound as renditions of its own (et, zxx, ru on ETV2), WebVTT subtitle renditions (`est`, `rus`, and ETV / ETV2 one without a language `und`;
  ETV+ also `dut`) and pictures 320x180 .. 1920x1080 in fMP4, a two hour DVR window. The old `sb.err.ee` master (704x396 at most) has no subtitles
  (`CLOSED-CAPTIONS=NONE`, no teletext or CEA-608 in its TS either). On ERR, `est` carries the made subtitles of foreign programmes (on ETV+ the
  Estonian ones of its Russian programmes) and `und` the words of its own programmes written live (with "-" and broken words); `rus` was empty for
  two hours on all three. Each segment is 1.92 s; the numbers in the segment names are the same on every rendition; the fMP4 timestamps are Unix
  time (ffmpeg's `start:` = the wall clock of the first sample), so a cue is placed by its segment's #EXT-X-PROGRAM-DATE-TIME.
  **Why not ffmpeg**: with the subtitle renditions mapped, ffmpeg's HLS reader fetched every segment of every rendition in turn and fell behind
  (19 pictures a second of 25). So: `tvlist_hls_cut` writes `$XDG_CACHE_HOME/mellagui/tv/play.m3u8` (the best / lightest picture and its group's
  DEFAULT sound, absolute URIs) and tvplay gives ffmpeg `-protocol_whitelist file,http,https,tcp,tls,crypto` for a local .m3u8; `tvlist_hls_subs`
  lists the subtitle renditions; tvsubs fetches the chosen ones with curl. ERR's subtitle playlists hold 3750 segments (~300 KB): read once (and
  every 30 s), the following segments are asked for by number (`tvsubs_guess_uri`) when their time has come (PDT + 1.92 s + 0.4 s); a playlist
  without a number in its segment names is read every target duration. The first segments read are those from 4 s before what is shown
  (`tvsubs_poll` gets `tvplay_position`); far from it (a new start) -> from the playlist again; more than 20 s ahead -> it waits.
  **Time**: `tvplay_position` = ffmpeg's input `start:` + the sound sent to the player (since this ffmpeg) - the player's delay (or pictures / fps
  without sound); within a day of the wall clock -> cues by their PDT time, else by X-TIMESTAMP-MAP MPEGTS (the 90 kHz clock, mod 2^33).
  A cue that goes on over segments comes in pieces with the same id and text: pieces of one text that touch are one cue (`tvsubs_merge`); the same
  text from two renditions is one (it keeps the first rendition's number). Shown: the cues of the first followed rendition that had one within
  8 s (so on ERR `est` wins and `und` shows when it is silent); cues of only dashes / dots are left out. Language: `sub_lang` - "est"/"et-EE" ->
  "et" (`tvlist_same_lang`), ERR's renditions without a language -> "et"; the chosen language's renditions are followed in the master's order.
  **Painted** (`paint_subs`) over the bottom of the stream's own picture (the canvas' black bars left out), white bold text at 1/19 of the
  picture's height (`wlwin_text_sized`, any size; `wlwin_shade` for the box, alpha 175), wrapped at words to 90 % of the width, the block 1/14 of
  the height above the bottom; `line:` only orders the cues. **Choosing**: C (off -> each language the channel has -> off; on a channel
  without any: "This channel has no subtitles"), the list's menu *Subtitles: X (click: next)*, Settings *Subtitles* Off / Estonian / Russian /
  English (spill values -10 .. -13). Kept as `subtitles = et|ru|en|off` in tv.conf (default off; nothing is fetched while off). **ERR's
  addresses** moved to `live.err.ee`: `tvlist_err_new_url` rewrites an old sb.err.ee ETV / ETV2 / ETV+ address at start-up in the
  favourites, `last` and the reminders; `tvepg_err_name` knows both. Dump: `subs lang= langs=et,ru tracks= cues= segs= pos= on=TEXT|TEXT`.
  `$MELLAGUI_TV_SUBS_DIR`: where the segments are fetched (default the cache's `subs/`).
  **No web rights** (seen 10.12. 20:05 on ETV2, "Doksari", drm=1 in `services.err.ee/api/tvSchedule/getExactSchedules?type=player&channel=etv2`;
  the guide API `v2/schedule/getSchedule` has no such field): live.err.ee keeps its playlists but answers the segments with 403; the old
  sb.err.ee stream then shows ERR's own picture "Hetkel eetris oleval saatel puuduvad veebis näitamise õigused - Vabandame!" (1280x720). So:
  tvplay counts ffmpeg's "HTTP error 403" lines (`info.forbidden`); for an ERR channel on live.err.ee, two of them (or a failure / end) ->
  `no_web_rights`, `start_stream` opens `tvlist_err_old_url` (sb.err.ee: ~4 s from Enter to ERR's picture); when `on_air` shows another
  programme (or after 15 min without a guide) -> live.err.ee again. Dump `subs ... norights=0|1`. Not in the automated tests (it needs ERR's
  hosts); tried by hand on ETV2 10.12. **Quality**: "the best" is now ERR's 1920x1080 (3.3 Mbit/s; it was 704x396 on sb.err.ee), "the lightest"
  320x180.
  **Tests** (`TestTv`, never the network): `--selftest` (M3U with attributes / options / duplicates, radio-browser JSON, search, HLS variants, URL encoding,
  ffmpeg's lines, the volume, ICY, tv.conf, and with ffmpeg three real streams made on the spot: picture + sound in step and at its own pace, a sound file
  as TV, a missing file); the window through `$MELLAGUI_TV_DUMP` (`state` ... `name=` `query=`, `info`, `error`, `view`, `searchbox`, `rail i x y w h`,
  `row k x y w h star=x,y fav= name=`, the help's lines) with local `.ts` / `.mp2` files as favourites and a fake player that takes the sound at a sound
  card's pace: picture + sound in step and a test picture on the screen, a radio with mute (silence reaches the player) and volume, the search and a star,
  the world list from a file, full screen + Down, a missing stream's message, the programme guide (ERR's JSON and a gzipped XMLTV of a made-up country
  "zz" and a Vikerraadio day from a local HTTP server: the rows' programmes (TV and radio, none for R2 Eesti), the panel with the programme before,
  a click opening one, World TV's channel found by its tvg-id, one without an id having none, Esc, each file fetched once, the packed file not kept),
  a radio without a guide listing the title it sent (an MP3's ID3 title; `guide ... played=N`), Settings (the gear, 15 min clicked and saved,
  Right / Left, the lightest picture, Esc; a hand-written 20 shown as its own pill; 7 reminders: 5 shown by their start, one deleted from
  the file, the wheel shows the last), subtitles (ffmpeg makes a 30 s fMP4 HLS, picture and sound apart, at `-output_ts_offset` an hour ago;
  WebVTT segments with PDT, "Line number K" in segment K; a local HTTP server: off at first and nothing fetched, C -> Estonian and the line shown
  is the picture's (within 1.6 s), C -> Russian (empty), C -> off), reminders (lead 20 from the file, the button on a
  programme 20 minutes ahead: the card in the compositor's `notes` at once, `fired` in the file; R on another; Ctrl+Q starts `--reminders`, a new window
  stops it) and `--reminders` alone (one due in 2 s fires through mellagui-notify, a fired and an ended one do not, it quits by itself), logos (a local file and one from a local HTTP server through the real curl:
  their colours in the rows, a missing one kept as an empty file, nothing fetched again by the next start). The selftest checks the fitting, light / dark,
  a local, a broken and a missing file, that only http(s) is fetched and that a logo no longer shown is let go.
  NOT tried: on the real screen and loudspeakers (only headless, with a fake player; ETV2, ETV, Vikerraadio, Raadio 2 and radio-browser stations played
  there from the network), a slow connection, 1920 x 1080 canvases, geo-blocked channels from outside Estonia.

## On a TV of the home network (Google Cast)

2026-12-16, `client/tvcast.[ch]` (also used by mellagui-cctv, docs/claude/camera-cctv.md). Rail button *Play on* (`RB_CAST`, **index 13**: last in the
enum so the older indexes stay, painted under Subtitles) opens a menu: *This computer*, the TVs found, *Search again*.
* **Finding**: a forked child connects to port 8009 of the /24 of each private IPv4 address and asks `http://IP:8008/setup/eureka_info` for the name
  (HTTP/1.1: the box tried answers 1.0 with nothing). mDNS got no answer on the network tried. `mellagui-tv --cast-find` prints them.
  `$MELLAGUI_TV_CAST_DEVICES` = a file of `ip<TAB>port<TAB>name` instead.
* **Protocol**: CASTV2 through `openssl s_client -quiet` as a child (self-signed, not checked; `$MELLAGUI_TV_CAST_OPENSSL`), Default Media Receiver
  `CC1AD845`: LAUNCH when it is not up, LOAD with the channel's address (live.err.ee: `hlsSegmentFormat fmp4`), STOP of the session. A new channel is a
  new LOAD in the same session. A TV busy with another app is taken over.
* **A radio's logo** (2026-12-17): `tvcast_set_image` puts the station's `logo` (http(s) only) into the LOAD's `metadata.images`; the TV fetches it itself. Radios only; SVG / ICO logos may not show. Not yet seen on the real TV.
* **Window**: `a->cast` != NULL = the TV is the output, `PS_CAST` = a channel is there; `start_stream` branches into `cast_start` (no ffmpeg, no master
  fetch). Volume slider / wheel / + - / M are the TV's own volume (0..100). Sound language and subtitles are not offered. An ERR channel that fails is
  tried once with its sb.err.ee address. Closing the window stops the TV and sets `resume = no`; the choice of a TV is not remembered.
* Dump: `cast state= volume= muted= name=` (state = `enum tvcast_state`). Test `TestTv.test_a_channel_plays_on_a_tv_of_the_home_network`
  (`tests/fake_cast.py`, plain TCP behind a relay in openssl's place).
* Tried on the real box (an Android TV) only with a Python prototype of the same messages: ETV played with picture and sound.

## Channels that did not play (hidden)

Many of iptv-org's and radio-browser's addresses are dead (radio-browser is already asked with `hidebroken=true`, which is its own last check).
What did not play here is remembered and hidden in the two world tabs:
* `tvlist.h` `struct tv_broken`: a 64-bit FNV hash of the address, times, last Unix time; file `$XDG_CACHE_HOME/mellagui/tv/broken`
  (`$MELLAGUI_TV_BROKEN` = another file), one `%016llx\t%d\t%lld` line each; entries older than `TVBROKEN_DAYS` (14) count as gone and
  are not saved again. `tvbroken_failed` / `tvbroken_played` / `tvbroken_when` / `tvbroken_count`.
* mellagui-tv: a channel is **marked** when its last try fails and it never reached TVP_PLAYING in any of its tries (`ever_played`, reset
  in `play`), and not when ffmpeg said the computer is off the net (`tvplay_info.offline`: "Temporary failure in name resolution",
  "Network is unreachable", "No route to host"). It is **forgotten** after 5 s of playing (`played_on`). ERR's live.err.ee refusal goes
  to the sb.err.ee fallback before, so ERR's channels are never marked for that.
* `refilter` hides marked ones only in TAB_WTV / TAB_WRADIO (never favourites, never ERR's tab), not the one just tried (it stays until
  another plays: `play` refilters, the chosen row follows the new channel). Rows of marked ones are dimmed and their second line starts
  "Did not play ·" (everywhere, also favourites). Under the search: "N hidden: did not play. Show" (accent colour) - a click shows them
  (`set_show_broken`, the chosen row stays). Settings card: "Channels that did not play" Hide them / Show them (`SET_HIDE -3`,
  `SET_SHOW -4`), tv.conf `broken = hide|show` (default hide).
* **The rail's eye** (`RB_HIDDEN`, index 4, right under World radio; Settings is rail 11, Help 12 - the tests name them `HIDDEN`, `SOUND`,
  `SUBS`, `GEAR`, `HELP`) and the key **H**: `toggle_hidden` -> `set_show_broken`. Struck-through eye
  (`ic_eye_off`) = hidden, an open lit eye (`ic_eye`) = shown; its tip tells how many ("Channels that did not play: hidden (2)  H");
  dimmed with nothing to hide ("No channel is hidden"). OSD on each change.
* Dump: `broken n= hidden= show= hit=x,y,w,h`, rows end with `broken=0|1`. Test `test_a_channel_that_did_not_play_is_hidden_in_the_world_list`
  (a missing file and a good one in the world list); selftest checks the memory (fresh / old / saved / loaded / forgotten) and `offline`.

## The window opens playing what played

tv.conf keeps the channel played last whole (`now = kind<TAB>name<TAB>url<TAB>group<TAB>logo<TAB>ua<TAB>ref<TAB>note<TAB>guide id`, the
fields of a `fav =` line; `tvconf_load(c, fav, now)` / `tvconf_save(c, fav, now)`, `put_channel` / `get_channel` in tvlist.c), so a
channel of a world list or of a radio-browser search plays before those lists are here, and with its name, logo, user agent and referer.
`resume = yes|no`: `play` sets yes; a stop by hand (Space, the Stop button, the media keys: `stop_or_play`) sets no, and its play again
yes. At start, without a URL on the command line, `resume` + `last` -> `play` of the `now` channel (ERR's old address moved to live.err.ee
first). A file of before this (no `resume` line) counts as yes when `last` is set; then without a `now` line the channel is looked for
in ERR's tab and the favourites. A failure does not clear `resume` (it is tried again next time). Test
`test_the_window_opens_playing_what_played_when_it_closed` (the favourite deleted from the file: still played whole; Space -> `resume = no`
-> the window opens quiet); selftest: `now` and `resume` saved and read.

## More than one sound

Two kinds, one list in the window (`a->snd[8]`, `nsnd`, `snd_cur`):
* **renditions of a master** (`snd_hls`; ERR's live.err.ee 10.12.: ETV et (DEFAULT) + zxx "No linguistic content", ETV2 et + zxx + ru, ETV+ ru
  (DEFAULT) + et): `tvlist_hls_sounds(master, best, out, max)` lists the AUDIO group of the picture `tvlist_hls_cut` takes (lang, NAME,
  DEFAULT); `tvlist_sound_pick` (the language, else DEFAULT, else the first); `tvlist_hls_cut_k` cuts with the k-th (out of range = as
  before). All three share `hls_cut` in tvlist.c. A change = `start_stream` again (the master again, a new play.m3u8; a live channel goes on
  where it is).
* **the stream's own** (a TS / a variant with several audio PIDs, many of iptv-org's): tvplay lists the input's sounds from ffmpeg's
  "Stream #0:N[..](lang): Audio:" lines (`info.naudio`, `info.alang[8][8]`, reset each launch); `tvplay_req.audio` = N -> `-map 0:a:N`.
  `sound_stream_check` (tick, once playing, only when the master gave none) fills the list; a language chosen for the channel is looked
  for there and ffmpeg starts again with it (once a play: `snd_switched`).
* **per channel** (ETV2's Russian must not make ETV+ Estonian ...): tv.conf `sound = LANG<TAB>URL` lines (64, the oldest goes;
  `tvconf_sound` / `tvconf_set_sound`); LANG is the rendition's / stream's language, or `#N` when it has none or two have the same.
  `play` takes `#N` as the stream's N at once.
* A (key) / the menu's "Sound: X (click: next of N)" (greyed with one sound) -> `cycle_sound`; OSD "Sound: Russian"; status line
  "· sound: Russian" when there are two or more. Names: `sound_name` (zxx -> "No speech", known languages by `tvlist_same_lang`, else the
  NAME / the code / "Sound N").
* Dump: `sound n= cur= langs=ru,et hls=0|1 stream=N pref=LANG|-`. Tests: `test_a_channel_with_sounds_of_its_own_switches_them` (fMP4
  HLS with ru 440 Hz / et 1000 Hz renditions, the pitch of the player's PCM checked by zero crossings: `pcm_hz` / `wait_hz`; A -> et,
  tv.conf, again after a relaunch), `test_a_stream_with_two_sounds_in_it_switches_them` (a TS with est 440 / rus 1000: `0:a:1`, `sound = rus`,
  after a relaunch the language is found and ffmpeg starts again with it). Tried by hand headless on ETV+ (ru -> et -> ru) 10.12.

## The favourites' order

The favourites are kept in tv.conf in their order (the `fav =` lines), and that is the order of the tab. Two ways to change it:
* **drag** (favourites tab only): a press on a row (not its star) no longer plays at once - `a->fdrag` holds the row; past 6 px of
  movement it is dragged (`fav_drag_to`: the row under the pointer, clamped to the rows shown; `fav_move(a, from, to)` moves the entry
  of `list[TAB_FAV]` and refilters, so it works under a search too); held at the list's top / bottom edge (half a row) the list
  scrolls a row every 90 ms (tick). Let go: moved -> `conf_save`; not moved -> the click plays it (on the release). The row being moved
  is drawn lifted: an accent edge around the chosen colour. The other tabs still play on the press.
* **Ctrl+Up / Ctrl+Down** (favourites tab, not full screen): the chosen favourite moves one row, saved at once. In the Keys page of the help.
* Test `test_favourites_are_put_in_order_by_dragging_and_by_ctrl_and_the_arrows` (a drag of two rows, no play; Ctrl+Down, Ctrl+Up twice;
  a click without moving plays). The tests' `settled()` waits until the window's size stays and the rail is laid out for it (a new
  window is made smaller right after it maps: a click computed before that lands elsewhere); `click_gear` uses it.

## The rail's sound and subtitles buttons

Under the guide button, after a gap: `RB_SOUND` (rail 9, a speech bubble, `ic_speech`) and `RB_SUBS` (rail 10, a picture with two lines,
`ic_subs`; lit while subtitles are on). A click opens the compositor's menu (`wlwin_menu`) of the choices, "* " marking the one in use
(the mellagui-cctv / -term way): "~Sound of NAME" + each sound (`sound_menu`); "~Subtitles" + Off + each language (`subs_menu`; the
languages it offered are kept in `menu_langs` for the answer). `menu_kind` (MK_CHANNEL / MK_SOUND / MK_SUBS) says whose menu
`menu_event` answers (reset at every answer, -1 included). Without the compositor's menu: the next one (A / C). Dimmed when there is
nothing to choose; tips "Sound: Russian (1 of 2)  A", "Subtitles: off (3 languages)  C", none while their menu is open. A and C still
take the next one. `set_sound(a, k)` (cycle_sound is set_sound of the next). Tests: the menus' entries read from the compositor
(`dockmenu`; `rail_menu`, `pick`) in `test_a_channel_with_sounds_of_its_own_switches_them` (Russian picked: 440 Hz again) and
`test_subtitles_of_a_channel_with_its_sound_apart` (Estonian, then Off).

## The programme guide's scroll bar

The guide scrolls by programmes (`guide_top`: the wheel, one a notch); it has the toolkit's scroll bar (`wlsbar`, `a->guide_sb`, in
programmes: `vis` = how many were drawn, less one cut at the bottom, so the thumb is near enough with programmes of several heights), at the
guide's right edge (the titles and the reminder bell end before it). A press on it: the thumb is taken (`guide_grab`, dragged in the motion
handler) or a page; hot under the pointer. Dump `guide ... sb=x,y,w,h,vis` (vis 0 = no bar). Test `test_the_programme_guide_has_a_scroll_bar`
(40 programmes: a click low on the track pages, the thumb dragged to the bottom shows the last ones).
* **tvplay for the music player** (2026-12-11, `mellagui-music`, docs/claude/music.md): `tvplay_req.seek` (> 0: `-ss SECONDS` before `-i`, a file is
  played from there), `tvplay_req.drain` (when ffmpeg ends, the player's input is closed once all the sound went to it and `TVP_ENDED` comes when the
  player has ended, at most 3 s later; without it - the TV - the player is killed at once as before), `tvplay_heard()` (seconds that left the loudspeaker
  since tvplay_open: the bytes given to the player less what the pipes and the player still hold; while draining it goes on by the clock). The TV does
  not use them.

## The channel list: its width, hiding

* `list_w(a)` replaces the fixed `LIST_W` (330, now only the usual width): 0 when hidden, else `conf.panel` (0 = usual), at least `LIST_MIN`
  (220), at most the window less the rail and 320 for the picture (a narrower window shrinks what is shown, not what is kept).
* The **right edge is dragged** (`on_split`, a few pixels wide, lit accent under the pointer and held; `split_off` keeps it from jumping). Left
  of `LIST_MIN / 2` the list is hidden; hidden, the rail's right edge brings it back. Saved when the button is let go.
* **L**, or the rail button of the tab already shown, hides / shows it (`toggle_panel`); another tab's button, Ctrl+1..4, Ctrl+F and `/` bring
  it back (`show_panel`). Full screen is as before.
* tv.conf `panel = N`, `list = hidden|shown`. Dump: `side w= hidden= naming=`.
* Test `test_the_list_is_dragged_wider_and_hidden`.

## Favourites in groups

* `tv_channel.folder` (the 10th field of a `fav =` line; `group` is what the M3U / radio list said). "" = no group. A group exists only while a
  channel is in it. The favourites are kept **in the order shown** (`tvlist_group_sort`: each group's channels together, groups in the order they
  first come, the loose ones last, headed "Other"); so the groups' order needs no list of its own. `tvlist_group_rename` / `_move`, TV_GROUP 48.
* **Rows**: `a->vis[k] >= 0` is a channel, `< 0` a header (`-first - 1`, `first` = the group's first channel); headers only in the favourites
  tab and only when some favourite has a group. **Use `row_ch(a, k)` / `row_head(a, k)`, never `list[tab].v[vis[k]]` directly.** Numbers, digit
  keys and zapping count channels only; a closed group's channels are not rows (zapping passes them by), a search looks into closed groups too.
* **A channel's menu** (right click): "Favourite group: X..." -> a second menu (None, the groups, New group...); choosing a group for a channel
  that is no favourite makes it one. **A header**: a click / Enter opens and closes (`closed = NAME` lines in tv.conf, "" = Other); right click:
  Rename..., Move up, Move down, Remove the group (the channels stay). Renaming into another group's name joins them.
* A **name is asked for on a card** of its own (`name_paint` / `name_pointer` / `name_key`, a `wlcard` like Settings: the field with `wltext` and its
  right-click menu, Cancel and Create / Rename; Enter accepts, Esc or a click outside cancels; an empty name, "Other" and "None" are refused with
  the reason on the card). The user disliked typing it into the search box. Dump: `namecard field= cancel= ok= error= text=`.
* **Groups are dragged by their headers** (`fdrag` on a header row: `group_drag`, which passes a group downwards only when the pointer will
  still be on the moved one, else they would swap back and forth); a header therefore opens / closes on the button's release. Ctrl+Up / Down on a
  chosen header moves it too (`group_step`). "Other" stays last. Test `test_groups_are_dragged_into_order`.
* **Moving**: drag and Ctrl+Up / Down go across groups and the channel takes the group it lands in (`fav_move` returns the new row).
* Tests `test_favourites_in_groups`, `--selftest` (order, rename, move, tv.conf).

## Filters under the search box

* Chips (`a->filter[tab]`, FL_ bits, not kept between runs, each tab its own), offered where they can tell channels apart (`TAB_FILTERS`):
  Estonia: Favourites, TV, Radio, Did not play; Favourites: TV, Radio, Did not play; World TV: Favourites, HD, Did not play; World radio:
  Favourites, Did not play. TV and Radio exclude each other, the others combine (and with the search). Short words when the list is narrow.
* "Did not play" = marked in tv/broken, also the ones the list hides. HD = 720p or more in the note, or "HD" in the name (`is_hd`).
* A filtered favourites list opens its closed groups, as a search does. Esc: first empties the search, then takes the filters off.
* HEAD_H is 102 (the chips have their own line). Dump: `chip i x y w h on= name=`. Test `test_the_list_is_filtered`.
