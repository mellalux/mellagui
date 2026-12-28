# The music player (mellagui-music)

Part of the project instructions (see CLAUDE.md). "above" / "below" may point into another file of this folder: search `docs/claude/`.

* **The music player** (2026-12-11; `client/mellagui-music.c` the window, `client/musictags.[ch]` the tags; app id `mellagui.music`; launcher button
  *Music* = `Music = [music] mellagui-music` in `DEFAULT_LAUNCHER` (after Weather), icon `LM_DOCKICON_MUSIC` = two eighth notes joined by a beam (dock
  guess words `mellagui-music`, `music`, `audio player`, `rhythmbox`, `audacious`, `clementine`, `strawberry`), palette `icon-music` (#d2456b, the classic
  preset #c4566f); `mellagui-music [--size WxH] [--view albums|artists|songs|queue|playlists] [FILE ...] | --remote CMD | --selftest`).
* **The tags** (`musictags.c`, no ffmpeg: a library of thousands of files is read in seconds, `ffaudio_probe` would start a process a file): MP3 (ID3v2.2 /
  2.3 / 2.4 with Latin-1, UTF-16 with or without BOM and UTF-8 text, unsynchronisation, APIC / PIC; ID3v1 at the end when there is no v2 field; the length
  from the Xing / Info / VBRI frame count less the LAME / Lavc tag's encoder delay and padding, else size / bit rate), FLAC (STREAMINFO, VORBIS_COMMENT,
  PICTURE; an ID3v2 tag before `fLaC` is skipped), Ogg Vorbis / Opus / FLAC-in-Ogg (the comment packet over several pages, METADATA_BLOCK_PICTURE /
  COVERART in base64; the length from the last page's granule less Opus's pre-skip), MP4 / M4A (moov/mvhd, moov/udta/meta/ilst: (c)nam (c)ART aART
  (c)alb (c)day trkn disk (c)gen gnre covr), WAV (fmt + data, LIST/INFO, an `id3 ` chunk). `(17)` and ID3v1 genre numbers become names. Text that is
  declared Latin-1 but is valid UTF-8 is taken as UTF-8 (taggers that lie). `mtags_cover` decodes the stored picture (the front cover first).
  Checked against ffmpeg-made files of every kind (title, artist, album, album artist, track/total, disc, year, genre, the length to the millisecond,
  the cover decoded): `mtags_selftest` writes small files of every kind itself.
* **The library**: the folders of `$XDG_CONFIG_HOME/mellagui/music.conf` (`folder = PATH` lines, at most 16; `folders = none` = none on purpose; none
  written = `$XDG_MUSIC_DIR`, else `XDG_MUSIC_DIR` of `user-dirs.dirs`, else `~/Music`); the same file keeps `volume`, `shuffle`, `repeat`. Walked a little
  at a time between the frames (`scan_step`, 12 ms a turn, a stack of folders, `stat` per file, names by extension `mtags_name_ok`): the window never waits
  for a disk. What was read is kept in `$XDG_CACHE_HOME/mellagui/music/library.tsv` (one line a file, tab separated); a file whose size and mtime match
  the cache is not opened again (the second start of the test library: `read=0`). The cache is the library until the folders are read (the albums show at
  once); the first time ever, what was found shows every second while reading goes on. F5 / the rail's button reads again (the library that is shown is the
  cache then). **Albums** = the songs with the same album name in the same folder (a record whose songs have different artists stays one album, its artist
  "Various artists" unless an album artist tag says otherwise; songs without an album name make an album of their folder, named after it), in disc /
  track order; the albums sorted by artist, year, name. **Artists** = every song's artist and album artist (a hash of the names: quick for a big library),
  with their counts. **Covers**: the stored picture of one of the album's first three songs, else `cover|folder|front|album|AlbumArt.jpg|jpeg|png` in the
  folder, else any picture there; cut to the middle square and made 192 px (`THUMB`), made only as the tiles come into view (25 ms of them a frame).
  An album without one gets a note on a colour of its name (`no_cover`).
* **The window**: the rail (Albums 1, Artists 2, Songs 3, Queue 4, Playlists 5; Folders L, Read the folders again F5; Help F1), a title row with the
  search field at the right (Ctrl+F or `/`; it filters albums, artists, songs or playlists as typed - in an album, the queue or a playlist it switches to
  Songs; Esc empties it), the player bar at the bottom (the cover, the title, the artist and album; shuffle, previous, play / pause, next, repeat off / all
  / one; the place in the song, a click or a drag on it seeks; the volume 0 .. 150 %, the wheel over it, with the level under it). Albums: a grid of
  covers; a click opens one (a big cover, the name, artist, year, songs and length, **Play** and **Add**, the songs). Artists: a click shows that artist's
  albums (Esc: all). Songs: every song, sorted by a click on a column's name (again: the other way). Queue: what plays, the song playing at the top with
  its cover, **Play/Pause** and **Clear**. Playlists: the saved ones; a click opens one (Play, Add, its songs). A double click or Enter plays the list it
  is in from that song (the queue becomes that list); the right button gives Play / Play next / Add to the queue (the queue: Play / Remove; a playlist:
  Open / Delete...). Keys: Space, Ctrl+Left / Right the song before / the next (before: back to the start when more than 3 s have played), Left / Right
  10 s (in the albums' grid they move the chosen tile, Shift+Left / Right seek), + / -, S, R, Delete, Home / End, PgUp / PgDn, Esc / BackSpace back,
  Ctrl+S save the queue as a playlist, Ctrl+Q. The media keys when the window has the focus (the codes of `mediakeys.h`) and, through the compositor,
  when it has not (below). Cards: Folders (the list with an x each, its own scroll bar and wheel when the 16 do not fit (`folders_sbar`, `sbar folders N VIS TOP X Y H ON` in the dump; the same code as the photo album's, tested there), *Add...*), the Open dialog's folder list (`wlpicker.h`, folders only) for *Add*,
  Save as a playlist (a name, today's date offered), Delete the playlist (asks), Help (`wlhelp.h`, three pages).
* **Network folders** (2026-12-11; `client/smbfs.[ch]` + the "network folders" part of `mellagui-music.c`): a folder of `music.conf` may be
  `smb://[user@]host[:port]/share/dir` (Folders card: **Network...** or N, a field that starts with `smb://`; `smbfs_split` checks it, "Write it as
  smb://server/share/folder" otherwise). **No mounting, no smbclient process a file**: `smbfs.c` loads **libsmbclient** (dlopen, `$MELLAGUI_SMBLIB`
  names another; the simple calls `smbc_opendir/readdir/closedir/stat/open/lseek/read/close`, our own copy of `struct smbc_dirent`) and reads a file
  in pieces (two 64 KB blocks kept: the tags' many small reads); names are percent-encoded, the user goes through the auth callback (empty = guest),
  passwords live in a table for this run (`smbfs_password`, never written). **A thread reads them** (`net_thread`, one `struct netjob` at a time:
  a new reading while one runs tells it to stop and starts after it, `nj_restart`): it lists the folders (a stat a file for size and time), takes a
  song from the cache when they match (the cache array is read only while a job runs: `scan_done` waits for it), else reads the tags through
  `mtags_read_io` (musictags.h: a `pread` function instead of a file). It also **makes the covers**: an album's stored picture (`mtags_cover_io`) or
  the folder's picture (cover / folder / front / album / albumart .jpg .jpeg .png, else any), cut to THUMB and written as
  `$XDG_CACHE_HOME/mellagui/music/covers/FNV64(folder[\talbum]).jpg` (`lm_jpeg_encode_xrgb`; an empty file = there is none, not looked for again), so
  the albums' grid only ever reads local files (`net_cover`; network albums with no cover yet are tried again after a reading). The window takes what
  was found every turn (`net_drain`), `scan_step` waits (50 ms polls) until the job ends (`net_busy`). **A folder that could not be read keeps the songs
  of the cache** under it (a server that is off does not empty the library); its reason shows in red in the Folders card (`fnote CODE FOLDER\tWHY` in
  the dump). **A login**: a refused guest asks for a user name (P_NETUSER: the folder becomes `smb://NAME@host/...` in music.conf), then the password
  (P_PASS, stars, never copied to the clipboard, "Wrong user name or password" when one given was refused); Cancel = not asked again this run (F5 or
  Network... again). **Playing**: `start_at` of a network song asks for a helper in a thread (`stream_want` -> `netstream_start`, which runs this
  program as `mellagui-music --stream` = `netstream_serve_main`, the file manager's helper: the file on `http://127.0.0.1:PORT/TOKEN/f/NAME` with byte
  ranges, through its own libsmbclient connection), plays the address when it comes (`stream_tick`) and holds the helper (`netstream_hold`) while the song
  is the current one, so a seek or a pause / play goes to the same one; a failed helper = the song failed (the next after 1.2 s). Playlists keep
  `smb://` lines as they are. Dump: `net reading= stream= wait= url= for=`, `cerr`. Tests (TestMusic, `tests/fake_smblib.c` now with opendir / readdir /
  closedir / stat and `$FAKE_SMB_DOWN`): `test_a_folder_of_a_network_drive_is_read_kept_and_played` (7 songs, 3 albums, the two covers made, playing
  through the helper, a seek, the next song, a second start reads nothing), `test_a_network_drive_that_is_off_keeps_its_songs`,
  `test_a_network_folder_asks_for_a_login` (guest refused -> user name -> a wrong password -> the right one; the password in no file),
  `test_a_network_folder_is_added_in_the_folders_card`. All 9 TestMusic also with an ASan + UBSan build. **Tried against a real `smbd`** (Samba 4.23,
  a private one on port 4450 as the user, the real libsmbclient): a guest share (names with spaces and ä/õ, 3 songs, 2 covers, the lengths to the ms,
  playing and a 10 s seek) and a share with a password (the user name and password cards, a wrong and then the right password). **Not tried**: the
  a real NAS / router, SMB1-only servers (no `legacy` switch here, unlike the file manager), a big library over Wi-Fi (a stat a file).
* **SSH folders** (2026-12-11, in `smbfs.c` too: `sftp://[user@]host[:port]/path`, the same `smbfs_*` calls, `struct smbfs_where.sftp`): no
  libsmbclient, no mounting: **one kept `ssh -s -- TARGET sftp` process** (`$MELLAGUI_SSH` names another, the tests' `tests/fake_ssh.py`) that speaks
  SFTP v3 itself (INIT, OPENDIR / READDIR / CLOSE, STAT for links, OPEN / FSTAT / READ pipelined 8 x 32 KB / CLOSE; messages up to 4 MB). Another host,
  user or port ends it and starts the next. BatchMode (keys / an agent) first; a known password (`smbfs_password`) goes in through askpass: this
  program is `SSH_ASKPASS` (`MELLAGUI_ASKPASS` in the child's environment, `sftp_askpass_main` of `sftp.c` at the very start of `main`) and the
  password is in the child's environment only (`MELLAGUI_SFTP_PASS`), never in a file. ssh's stderr is read for the reason (`sftp_explain`: a refused
  login = AUTH, so the same user name / password cards as SMB; "No route" etc. = NET, the songs of the cache stay). Dot names and what is not a regular
  file are skipped; links are followed by a STAT. The Folders card's hint says `smb://server/share/folder or sftp://server/path - user@server to log in`;
  "Write it as smb://server/share/folder or sftp://server/folder" otherwise. Playing an `sftp://` song: the same helper (`stream_begin` sets
  `conn.sftp`). Tests: `test_a_folder_of_an_ssh_server_is_read_and_played` (7 songs, 3 albums, covers, the library's sftp paths, one ssh start, playing,
  `FAKE_SSH_DOWN` keeps the songs with "No route to the server" in red), `test_an_ssh_server_asks_for_a_login` (user name -> `sftp://USER@host/...` ->
  password -> read; the password in no file). **Tried against the real OpenSSH `sftp-server`** (through a wrapper as the stand-in ssh): 18 songs / 3
  albums, READDIR answers with many names, names with ä/ü, a folder that is a link. **Not tried**: a real `ssh` login to another machine (keys, a
  password through askpass, host key questions - BatchMode refuses an unknown host key: it has to be known first, e.g. from a terminal).
* **Without a gap** (2026-12-11, `tvplay_append` / `tvplay_segment` in `tvplay.[ch]`): 8 s before the end of a local song the
  next song of the play order (`next_song`: repeat one = the same, wrap only with repeat all and no shuffle) is given to the player, which starts its
  ffmpeg at once; that ffmpeg blocks on its full pipe until the current one ends, then its fds are swapped in and its sound follows in the same audio
  stream (one player process, no drain, no new sound device). The boundary is `audio_bytes` at the swap; `tvplay_segment` counts up when
  `tvplay_heard()` passes it, and `gapless_tick` (in `player_tick`) moves `qcur` there with `base = -start` so the place counts from the new song's start.
  A change of the next song (queue edited, shuffle, repeat) cancels the appended one (`tvplay_append(pl, NULL)`); network songs, a paused player or a
  seek go the old way (ffmpeg again). Test `test_an_album_plays_without_a_gap_between_its_songs` (two 2 s songs: one player start, 4.0 s of sound
  +- 0.15, the place under 1.5 s when the second shows).
* **The card on the desktop** (2026-12-11, `mellagui-gadget music`, G_MUSIC in `client/mellagui-gadget.c`, app id `mellagui.gadget.music`, 300 x 128,
  smallest 220 x 100): the cover, the title (bold), artist - album, a time bar (a click or a drag seeks: `seek\0SECONDS` to the socket), the time
  played and the length beside the three round buttons previous / play-pause / next (datagrams to `mellagui-music.sock` like `--remote`). No player:
  "The music player is closed" and **Open Music**; a player with nothing: "Nothing is playing". A double click on the body shows the player (`show` ->
  `wlwin_raise`) or starts it; a drag on the body carries the card. **What plays** comes from `$XDG_RUNTIME_DIR/mellagui-music.now` (`now_write`,
  key=value lines: `pid state title artist album length pos at cover shuffle repeat queue`; written by the player that has the socket via tmp +
  rename only when something changes or the place is not where the last line says it would be by now (`at` is CLOCK_REALTIME ms), so the card
  counts the time itself) and the cover from `mellagui-music.cover.ppm` (P6 of the THUMB cover, the card needs no decoder; `cover=N` counts up when it
  changes). The card reads the file when its mtime / size changes (every 400 ms), and a dead `pid` (`kill 0`) = closed. The player takes both files away
  when it ends (Ctrl+Q, and now SIGTERM / SIGHUP too: `g_term`). **On and off**: the rail's *Card on the desktop* button (C) writes
  `gadgets/music.conf` (`command = mellagui-gadget music`, autostart, `size = 300x128`; `$MELLAGUI_GADGET_DIR` or `$XDG_CONFIG_HOME/mellagui/gadgets`)
  and starts the card at once (the program beside this one first); again: the file deleted, the card's process (`mellagui-music-card.pid` in the
  runtime folder, checked to be `mellagui-gadget music` in /proc; the toggle is `client/deskcard.[ch]`, shared with the price card) gets SIGTERM; the card takes its pid file away when it ends (its own SIGTERM handler,
  the weather card's too). The button is lit while the card runs (looked at every 3 s). Dump: the card's `music have= state= pos= length= cover=
  covered=WxH w= h= zoom=`, `now TITLE\tARTIST\tALBUM`, `mbtn prev|play|next|bar|open X Y W H`; the player's `deskcard on=`. Test
  `test_the_card_on_the_desktop_shows_what_plays_and_drives_the_player` (the card in a private compositor reading a `gadgets` folder, the player in the
  shared one: the title, artist, album and cover show, the bar seeks to 75 % of a 30 s song, play-pause pauses, next goes on, Ctrl+Q = "have=0" and no
  `.now` file; then C on and C off with the file written and removed).
* **The session: what was playing, and no window** (2026-12-12, `session_save` / `session_restore`, `win_close`, `bg_loop` in `client/mellagui-music.c`): when the
  player that has the socket ends, it writes `$XDG_CONFIG_HOME/mellagui/music-session` (`state=paused queue= current= pos= length= title= artist= album=`
  like the `.now` file, then one `song=PATH TAB TITLE TAB ARTIST TAB ALBUM TAB MS` line per song, at most 10000, a path with a tab / line break left out;
  no queue = the file is deleted). The next player (a start with no files, not a second window) puts the queue back and the song at its place,
  **paused**. **The window's X button** (`wlwin_ops.close` -> `win_close`; Ctrl+Q is still a real end): when a song plays and the card is on the desktop
  (`card_pid()`), the player does not end: the window is destroyed (`window_drop`) and the process goes on without one (`bg_loop`: `player_tick`,
  `now_write`, the socket; no library scanning). The card drives it as before; its double click / *Open Music* sends `show` and the window is opened
  again in the same process (`window_open`). A pause (the card's Play, a media key, the end of the queue) ends the windowless player, with the session
  saved. **The card with no player** reads the session file (`music_saved_read`; `saved=1` in its dump line): the remembered song, its cover (the
  cover file is left in the runtime folder when a song is remembered), the place, the three buttons; Play / Previous / Next start
  `mellagui-music --background play|next|previous` (no window; it sends the word to a player that runs already). The compositor's media keys also go to
  `mellagui-music --remote` when the `.now` file names a live process (a player without a window; `LM_ACT_MEDIA` in wm.c). Test
  `test_closing_the_window_leaves_the_music_to_the_card_and_the_session_is_remembered` (the player the card starts is the card compositor's child, so the
  test passes it `self.env`). **Not tried**: a real desktop; a session of a library on a network drive that is off when the card's Play is pressed.
* **Playing**: `tvplay.c` without a picture (`video = false`): one ffmpeg, the sound through this program to the player of `ffaudio.c`, so the volume
  changes at once and the level shows. Seeking = ffmpeg again with `-ss` before `-i` (`tvplay_req.seek`); pausing stops ffmpeg and keeps the place,
  playing again starts at it; the place in the song is `seek + tvplay_heard()` (what left the loudspeaker). `tvplay_req.drain`: at a song's end the
  player is given the end of its input and heard out before `TVP_ENDED`, so no last tenths of a second are cut off; then the next song in the play
  order (`order[]`: the queue's order, or shuffled with the song playing first; Play next goes right after it in the shuffled order too). Repeat one
  plays it again; repeat off stops at the end with the first song waiting (paused at 0). A song that fails: its message, the next one after 1.2 s, and
  after as many failures in a row as there are songs it stops. Tom on the desktop dances to it like to any sound (`tombeat.h` listens to the system).
* **One player** (`$XDG_RUNTIME_DIR/mellagui-music.sock`, a datagram socket, 0600): `mellagui-music FILE ...` while one runs sends `files\0PATH\0...`
  (absolute paths) and ends: the first adds them to the queue, plays the first of them and shows the queue. The card also sends `seek\0SECONDS` and
  `show`. `--remote play-pause|play|pause|next|previous|stop` sends the word (exit 0 when a player took it, 1 when none runs). A start without files while one runs opens a second window that does
  not take the socket (a `ping` is answered: a socket file left by a player that crashed is refused and taken over). **The compositor's media keys**
  (`LM_ACT_MEDIA`, wm.c `run_keybind`): when a window with app id `mellagui.music` exists, the key runs `mellagui-music --remote WORD` (through
  `lm_launch_expand`: the program beside the compositor first) instead of the MPRIS call, whichever window has the focus; the viewer and the file
  manager still get the key themselves when they have the focus.
* **Playlists**: `$XDG_CONFIG_HOME/mellagui/playlists/NAME.m3u`, extended M3U (`#EXTINF:SECONDS,ARTIST - TITLE` and the absolute path), so other players
  read them; a `/` in the name becomes `-`. Read back with the `#EXTINF` title and length (relative paths are from the playlist's folder).
* **The dump** (`$MELLAGUI_MUSIC_DUMP=FILE`, after every paint): `state view= prompt= songs= albums= artists= scanning= files= read= rows= sel= album=
  list= filter= artist=`, `player queue= cur= playing= paused= pos= vol= shuffle= repeat= state= heard=`, `now TITLE\tARTIST\tALBUM`, `q I ORDER TITLE`,
  `album I NAME\tARTIST\tSONGS\tCOVER` (cover 0 not tried, 1 there, 2 none), `row K X Y NAME` (the rows / tiles in view, window coordinates of their
  middle), `playlist NAME`, `folder PATH`, `bar ...` (the player's buttons), `head X Y X2` (Play and the second button under a big head), `btn I X Y`
  (the rail), on a card `card X Y W H` (the card is a window of its own: tests click it where the compositor put it, `TestMusic.card_click`), `fdel K X Y`,
  `cbtn K X Y`, `field TEXT`, the picker's `clist` / `crow`; `msg`.
* **Tests** `TestMusic`: `test_selftest` (the tags of every format, the albums of a folder with two artists and of a folder without album names);
  `test_the_library_is_read_into_albums_and_kept` (ffmpeg makes 7 songs in 3 folders: MP3 with a cover inside, FLAC with folder.jpg, Opus + Vorbis of two
  artists; 3 albums, 4 artists, the covers, library.tsv, the search, a second start reads nothing); `test_an_album_plays_and_the_next_song_follows` (Play
  on the album, the sound reaches the fake player, Right seeks, Space pauses and the place stays, Ctrl+Right, the songs follow by themselves, the end);
  `test_the_remote_the_media_key_and_a_second_start` (--remote, the compositor's key 164 while the window has the focus goes through `--remote` too, a
  second start hands over its file and no second window opens); `launch` deletes the dump first and waits up to 3 s for a killed player's window to go
  (under ASan a second start used to read the first one's dump); `test_folders_and_playlists` (Add... through the folder list, the x, the queue saved as
  a playlist with 7 `#EXTINF`, opened, deleted). The player in the tests is a script that takes the sound at a sound card's pace (as in `TestTv`).
* **Not tried**: real speakers (only the fake player and a headless compositor), a big real library (speed of the reading and of the album grid), a
  real SSH server on another machine (see SSH folders), real multimedia keys on a keyboard (only the evdev code through the control socket), the card
  on a real desktop (only headless pictures). **Not done**: gapless playing of network songs (they still start a new ffmpeg), crossfade, ReplayGain,
  editing tags, lyrics, MPRIS (other programs cannot see or drive it, the compositor's keys can), watching the folders for changes (F5), the file manager's
  "open with" for sound files (it plays them in its own preview).
