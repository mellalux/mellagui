# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Commands

    make                 # build/mellagui (compositor), build/mellagui-term, build/mellagui-calc, build/mellagui-run, build/mellagui-settings, build/mellagui-view, build/mellagui-record, build/mellagui-paint, build/mellagui-draw (vector graphics, SVG), build/mellagui-solitaire, build/mellagui-mahjong, build/mellagui-sokoban, build/mellagui-reversi, build/mellagui-tetris, build/mellagui-hop (Nine Lives, the platform game), build/mellagui-rooftop (Rooftop Tom, ladders and rolling Filips), build/mellagui-blocks, build/mellagui-cellar (Tom's Cellar, a first person game with a level editor, --edit), build/mellagui-calendar, build/mellagui-smart, build/mellagui-cctv, build/mellagui-gadget, build/mellagui-face (the camera looks who is at a locked screen; Settings > User), build/mellagui-gadgets (every desktop card with its switch), build/mellagui-tom (the cat on the desktop), build/mellagui-mouse (the mice of its hunt), build/mellagui-tv (TV and radio from the internet), build/mellagui-weather (the weather of a place in Estonia; its card is mellagui-gadget weather), build/mellagui-stocks (shares, funds and crypto from Yahoo Finance; its card is mellagui-gadget stocks), build/mellagui-mail (an IMAP mail client: reading), build/mellagui-music (the music of this computer's folders, SMB and SSH ones too; its card is mellagui-gadget music), build/mellagui-photos (the photos of this computer's folders: days, albums, people by their faces, a map), build/mellagui-draughts (draughts, the Estonian kabe, against the computer), build/mellagui-gomoku (five in a row against the computer), build/mellagui-synth (a keyboard instrument with MIDI), build/mellagui-equalizer (the equalizer of the whole computer: ten bands, presets, a PipeWire filter chain), build/mellagui-pdf (the PDF viewer, through poppler's tools), build/mellagui-scan (scanning with SANE's scanimage, to PDF or JPEG), build/mellagui-disco (the equalizer's disco ball on the screen, a pet-kind window), build/mellagui-newyear (the New Year countdown and fireworks, docs/claude/apps.md), build/mellagui-server, build/mellagui-server-helper (the part of mellagui-server that runs as root through sudo), build/fuzz-server (the fuzzer, so TestFuzz is not skipped)
    make run             # build + start mellagui on a real VT (EXEC=, TIMEOUT=, HEADLESS=1)
    make asan            # build/mellagui-asan (ASan + UBSan)
    make fuzz-run        # coverage-guided fuzzer of the whole compositor, FUZZ_TIME=60 s (tests/fuzz_server.c, see docs/FUZZING.md)
    build/hwprobe        # read-only look at the DRM card (connectors, DPMS, gamma table); docs/HARDWARE.md is the checklist for trying MellaGUI on a real screen
    build/keymap-test    # layout tables / keymap generator unit test (also run by tests/run.sh)
    build/cellar-test    # Tom's Cellar: the sector map, the movement, the picture (client/cellar.c, cellarview.c): checks; --shot FILE.ppm WxH, --bench WxH [N] (tests: TestCellar)
    build/chess-test     # the chess rules engine (client/chess.c): perft, FEN / SAN / UCI, draws; --deep = billions of nodes, --divide FEN N = per move (tests: TestChessRules)
    build/blocks-test    # the block world (client/blocks.c) and its picture (client/blocksview.c): checks; --bench WxH [N] (ms a frame), --shot FILE.ppm WxH [seed= ex= ey= ez= yaw= pitch= time= ...] (a picture to look at), --info [seed] (what a world holds) (tests: TestBlocksEngine)
    build/chessai-test   # the chess search and evaluation (client/chessai.c): tests; --match A B N (self play: dN depth, mN ms a move, LN level), --bench (tests: TestChessAI)
    build/mellagui-chess # the chess window (client/mellagui-chess.c); --selftest, --sheet FILE.ppm (the pieces); tests TestChess
    build/draughts-test  # draughts (kabe) rules and search (client/draughts.c, draughtsai.c): checks; --perft FEN|start D, --moves FEN, --random N SEED, --match A B N, --bench (tests: TestDraughtsRules, second engine tests/draughts_ref.py)
    build/mellagui-draughts # the draughts window (client/mellagui-draughts.c); --selftest, --sheet FILE.ppm (the pieces); tests TestDraughts
    build/gomoku-test    # gomoku (five in a row) rules and computer (client/gomoku.c): checks; --match A B N (dN, mN ms, LN level), --bench (tests: TestGomokuRules)
    build/mellagui-gomoku # the gomoku window (client/mellagui-gomoku.c); --selftest, --sheet FILE.ppm (the stones); tests TestGomoku
    make install         # build as you, then sudo: programs (not the tests) in /usr/local/bin, greetd unit, PAM files, greeter user (sysusers + tmpfiles), wayland-sessions entry, docs; PREFIX= DESTDIR= FORCE_PAM=1 PAM_STYLE=; does NOT enable the login screen: `sudo make enable-greeter` / `disable-greeter`, `sudo make uninstall`; a new program goes into TARGETS (it is installed by default)
    tests/run.sh         # all end-to-end tests (needs a built build/mellagui; plus mellagui-term etc. for TestClients)
    MELLAGUI_BIN=build/mellagui-asan tests/run.sh      # same under the sanitizers (exit code 77 / "Sanitizer" in output = failure)
    python3 -I tests/test_mellagui.py TestWindows.test_move_with_titlebar     # a single test
    build/mellagui --backend headless --size 1024x600 --socket t0 --control /tmp/ctl      # manual headless run
    python3 tools/ppm2png.py frame.ppm frame.png                  # to look at a `dump` from the control socket
    tools/demo/make.sh   # the demo video from the real compositor, headless (build/demo/mellagui-demo-en|et.mp4, ~7 min; tools/demo/README.md, docs/claude/media.md)

Only gcc, make, pkg-config and the libdrm headers exist on the dev machine (no libwayland, xkbcommon, libinput,
wlroots, meson ...); nothing may depend on them. No X11 anywhere. Tests need `XDG_RUNTIME_DIR` (the harness sets one).

## Architecture

Single-process, single-threaded epoll loop (`src/loop.c`); a from-scratch Wayland server (no libwayland).
`docs/ARCHITECTURE.md` and the header comments in `src/*.h` are the module contracts; read the header before a `.c`.

Data flow:
* **input**: `input_evdev.c` (or `lm_input_inject` from the headless control socket) → `seat.c`
  (`lm_seat_handle_input`) → `wm.c` first (`lm_wm_key` shortcuts, `lm_wm_pick`/`pointer_button` for frames and panel) →
  only if the wm declines, `wl_keyboard`/`wl_pointer` events to the focused client.
* **output**: client `wl_surface.commit` → `surface.c` copies the shm buffer into the surface's own texture and calls the
  role's `damage` hook → `xdg.c` forwards to `lm_wm_surface_damage` → `render.c` accumulates per-output damage →
  `backend_*.c` `get_framebuffer`/`present` → `output_ready` (page-flip event or 60 Hz timer) → frame callbacks.
* **windows**: `xdg.c` is only a protocol adapter; all policy (placement, focus, maximize, move/resize grabs, workspaces,
  decorations geometry, panel layout with the round logo button that opens the About dialog, the dock, shortcuts) lives in `wm.c`, which also exposes the scene (`lm_wm_scene_for_each`)
  that `render.c` paints bottom-to-top. The wm talks back to clients only through `struct lm_window_ops`.
* **request dispatch** (`server.c`): object table per client, handlers get already-validated/resolved args; protocol
  violations → `wl_display.error` + disconnect. Interface signature tables are hand-written in `protocol.c`
  (opcodes are named in `protocol.h`); `wire.c` is shared with the clients.

## Where the rest is: `docs/claude/`

The detailed notes on every feature (contracts, files, settings, control socket commands, tests, what was never tried) are in
the files below. **They are not loaded by themselves: before changing or answering about a feature, read its file** (or
`grep -rn NAME docs/claude/` for a function, setting or test). **A new feature or a changed behaviour is written into the
matching file, not here** (a new file gets a line in this list); this file stays short (well under 150k characters).

* `docs/claude/translation.md` - Translation of the on-screen texts (src/lang.c, data/lang/<code>/*.lang, tools/i18n.py)
  (every text for the screen goes through tr(); what is translated so far; adding a language or a program; where texts are translated)
* `docs/claude/settings-themes.md` - Configuration, the settings panel, themes, fonts, scale
  (user configuration; settings panel tabs; button shape and colours; themes; double-click time; the default config names every program; buttons as drops of water; the pointer follows a text size button; fonts; output scale (HiDPI))
* `docs/claude/window-manager.md` - Window manager: animations, tiling, overview, cards, monitors
  (window animations; window tiling and snapping; desktop overview; monitor that goes away and comes back; the list of resolutions; dialog cards are windows of their own; dialogs can be moved; output layout; windows open where they were; wm.c is split into files; workspace switch animation)
* `docs/claude/panel.md` - Top panel, tray, quick settings, notifications, session dialog, accessibility
  (quick settings; top panel tooltips; battery and network in the panel; clock, date and calendar; panel tray; panel shadow; panel logo / About dialog; panel button order and the layout button's styles; layout badges in the panel; session dialog; sticky keys on the screen, the panel's three accessibility buttons; screen magnifier; Bluetooth in the panel; notification history and do not disturb; notifications)
* `docs/claude/dock-launcher.md` - Dock and launcher (Launchpad)
  (dock; icons of installed programs; launcher dialog; launcher search; the launcher has pages, like the macOS Launchpad; launcher: frosted glass and cheap hover; launcher: its own order and icons that make room; what the launcher lists; dock: the Launcher button is pinned, the Overview button; the launcher's bubble; dock animations)
* `docs/claude/lock-screensaver.md` - Screensaver, screen lock, idle, night light, system sounds
  (screensaver; idle inhibit; lock screen input; the lock screen's keyboard and trying the secret as it is typed; screen lock; start-up chime and the dock click sound; night light; sound card profile)
* `docs/claude/matrix-room.md` - The Matrix screensaver's room: sky, weather, Tom the cat, Filip the turtle
  (the Matrix room's sky; the weather behind the window; Tom, the cat in the Matrix room; Filip, the map turtle that swims in the Matrix room)
* `docs/claude/system.md` - Input, menus, renderers, backends, protocols, the loop, drag and drop, security
  (menus and the clipboard in text fields; shortcut list; on-screen keyboard; renderers; protocols for other programs; wallpaper; screenshots; nested backend; the loop must never wait; drag and drop between programs; opening a folder for other programs; security audit hardening)
* `docs/claude/clients.md` - The client programs' overview (run, files, editor, viewer, camera, calculator, settings, terminal), terminal and editor
  (clients; process and service manager; server settings; Markdown in the editor; tabs in the terminal and the editor, and the terminal's status bar; syntax colours in the editor)
* `docs/claude/files.md` - File manager, network drives, archiver, disk usage, Open dialog
  (disk usage; network drives (SMB); SSH servers (SFTP); the Open / Save as list is ONE piece of code; sorting the file manager's columns; replacing files in the file manager; the archiver; the file manager watches its folders; the file manager remembers its panes)
* `docs/claude/files-preview.md` - File previews: media, tables, documents, archives, certificates, fonts, pictures, EXIF
  (sound files in the viewer and the file manager; old Office documents, RTF and RAR in the file manager's preview; EXIF in the preview and the viewer)
* `docs/claude/media.md` - Screen recorder, sound, H.264, screenshots with marks, viewer
  (screen recorder; sound in recordings and clips; H.264 (own encoder and decoder); screenshot of an area with marks; the viewer: one window, a strip of small pictures, another folder)
* `docs/claude/camera-cctv.md` - Webcam (Photo Booth), network cameras, streaming from network drives
  (the camera as a Photo Booth; network cameras; video and sound files of a network drive play from the server)
* `docs/claude/gadgets-smarthome.md` - Desktop gadgets and the smart home
  (desktop gadgets; GPU in the System card; glued gadget cards and a scalable content; smart home (Smart Life / Tuya); Smart home card; the electricity price: its card and the cheapest hours in the timetable)
* `docs/claude/tv.md` - Television and radio from the internet (mellagui-tv)
  (ERR's channels, the iptv-org and radio-browser.info lists, favourites, logos, the programme guide (EPG), reminders and subtitles; one ffmpeg per stream, the sound as the clock; the cache; tests)
* `docs/claude/weather.md` - The weather (mellagui-weather) and its desktop card
  (the Estonian Weather Service's observations, hours, days and warnings; the cache shared with the card; the rain radar over an L-EST97 map; the place; the card on the desktop; tests)
* `docs/claude/stocks.md` - Stocks (mellagui-stocks) and its desktop card
  (Yahoo Finance's spark / chart / search endpoints without a key; the list and holdings in stocks.conf; rates to euros; the cache shared with the card; the chart and its ranges; the holdings view; tests)
* `docs/claude/mail.md` - The mail client (mellagui-mail): IMAP, reading
  (imap.c and mailmsg.c without libraries; TLS through openssl s_client with the certificate checked; the password never written, `pass-cmd`; folders, messages, attachments, trash; tests with tests/fake_imap.py; what is not done: sending, search, IDLE, cache, launcher entry)
* `docs/claude/music.md` - The music player (mellagui-music)
  (the tags read without ffmpeg; the library of folders and its cache; SMB and SSH folders; albums, artists, songs, the queue, playlists; playing through tvplay, without a gap; one player and the media keys through the compositor; the card on the desktop; tests)
* `docs/claude/pdf.md` - The PDF viewer (mellagui-pdf)
  (pdfinfo / pdftoppm / pdftotext as children; pages, small pages, zoom, search; who opens it; tests)
* `docs/claude/scan.md` - Scanning (mellagui-scan)
  (scanimage as a child; pages, turning, PDF / JPEG; tests)
* `docs/claude/equalizer.md` - The equalizer of the whole computer (mellagui-equalizer)
  (PipeWire filter chain as a smart filter; ten bands and a preamp; balance, stereo width and mono; the volume slider; fireworks; the disco ball; built-in and own presets; live changes with pw-cli; on / off and the start-up; tests with fakes)
* `docs/claude/photos.md` - The photo album (mellagui-photos)
  (the library and its EXIF dates; the squares and the EXIF thumbnail; days, albums, people, places, favourites; the viewer and its details; faces found and grouped, names; OpenStreetMap tiles; tests)
* `docs/claude/eyes.md` - The Tobii eye tracker (client/tobii.c) and the Eyes card
  (access by a udev rule; what the card shows; gaze on the screen was only tried with scripts)
* `docs/claude/apps.md` - Login screen, timer and sticky notes, desktop icons, Tom on the desktop
  (the login screen; timer and sticky notes; desktop icons; Tom on the desktop)
* `docs/claude/games.md` - Solitaire, mahjong, sokoban, reversi, tetris, Nine Lives, Rooftop Tom, chess, draughts, gomoku
  (solitaire; Nine Lives; Rooftop Tom; mahjong solitaire; sokoban; reversi; tetris; chess, stage 1: the rules; chess, stage 2: the search; chess, stage 3: the window; the chess clock; the chess opening book; draughts (kabe): rules, search, window; gomoku: rules, computer, window)
* `docs/claude/cellar.md` - Tom's Cellar (mellagui-cellar), a first person game
  (sector map and renderer, the cat's movement, the level and how to author it, stages, tests)
* `docs/claude/synth.md` - The keyboard instrument (mellagui-synth)
  (three sounds made by the program; computer keys, pointer, MIDI keyboards; the audio thread; tests; what comes next: teaching songs)
* `docs/claude/paint.md` - Picture editor (mellagui-paint)
  (the picture editor; the picture editor, the second round; layer groups and rulers with units; the picture editor's help; Paint: several pictures in tabs, and windows of their own; Paint's effect panels float; the scroll bar is ONE thing; Paint's Hand tool; Paint's gradient and fill; more fonts for Paint's text tool)
* `docs/claude/draw.md` - The vector graphics program (mellagui-draw)
  (objects as Bezier paths; tools, nodes, groups, undo; own painter; the SVG subset read and written; PNG export; tests; what is not done)
* `docs/claude/blocks-engine.md` - Blocks, stages 1-8: world, window, light, pets, goblins, survival, workers, soldiers
  (blocks, stage 1: the world, the player and the picture; blocks, stage 2: the window and the pointer lock; blocks, stage 3: light, flowing water, a palette, the real sun, sounds; blocks, stage 4: Tom and Filip in the world, as bodies; blocks, stage 5: goblins and the sword (the first step of the "hero + base" plan: creatures and combat; next steps would be resources and building, workers, troops); blocks, stage 6: survival - breaking takes time, what you have, making things, the keep; blocks, stage 7: workers and the command view; blocks, stage 8: barracks, soldiers, waves, and a help of pages)
* `docs/claude/blocks-game.md` - Blocks, stages 9-21: brutes, building, sounds, worlds, the rival clan, the game as it is now
  (blocks, stage 9: brutes and the tribute of the dawn; blocks, stage 10: building; blocks, stage 11: the player's body; blocks, stage 12: the game's own sounds; blocks, stage 13: the window like the other programs', worlds as files (Save as / Open), one block a click; blocks, stage 14: trees from above, units go through leaves, what you have; blocks, stage 15: goblins go for your people, the stock list in creative; blocks, stage 16: finding a way; blocks, stage 17: the Red Banner - the rival clan's camp, guards and winning; blocks, stage 18: the Red Banner raids; blocks, stage 19: the Red Banner gathers and builds; blocks, stage 20: the text in a panel; blocks, stage 21: a game with a name, gold, two castles, weapons and the Red Captain; blocks: the rail's info panel button; blocks, difficulty levels and deleting games)

Gotchas:
* **Tests run inside a MellaGUI session pick up its exported environment** (`MELLAGUI_FONT`, `MELLAGUI_FONT_UI`, `MELLAGUI_CONFIG` are set for every program the compositor starts): the harness sets `MELLAGUI_FONT=bitmap` and now removes `MELLAGUI_FONT_UI` and `MELLAGUI_CONFIG` at start-up; without that three `TestFont` tests failed (the labels stayed proportional, a hand-started program read the real config). A new `MELLAGUI_*` variable that a program exports for the ones it starts must be cleared there too.
* wm coordinates: `lm_window.{x,y,width,height}` is the *window geometry* (client area); the frame is drawn around it
  (see `wm.h`). Workspaces are 0-based in the control socket output.
* Sub-surface position and `set_window_geometry` take effect on the *parent's* commit (protocol-correct; tests rely on it).
* The headless backend's `windows`/`dump`/`sync` commands are the test oracle; add a test in `tests/test_mellagui.py`
  (helpers: `Window`, `Ctl`, `Ppm` in `tests/wlclient.py`) when changing behaviour.
* The XKB keymap text is generated (`lm_keymap_build`) and cannot be compiled here (no libxkbcommon): real xkbcommon clients (VS Code) are the only way to verify it.
* Devices: with a usable logind session (`--logind auto`, default) `src/logind.c` (a from-scratch D-Bus client, `docs/ARCHITECTURE.md`) hands out the DRM and evdev fds and does VT switching (`PauseDevice` → ack, `ResumeDevice`, `Seat.SwitchTo`); otherwise plain `open(2)` + VT_PROCESS, which needs groups `video`+`input`. Backends call `lm_dev_open` / `lm_dev_close` so both paths share the code. Tested only against `tests/fake_logind.py` (`TestLogind`, `build/logind-test`) and by hand up to `TakeControl` on the real logind.
