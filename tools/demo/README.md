# The demo video

`tools/demo/make.sh` makes a video of MellaGUI (about 5 min 40 s, 1280 x 720, H.264 + AAC) from the **real compositor
running headless**, recorded by MellaGUI's own `mellagui-record`. Two files come out, the same pictures and sound with
English or Estonian text: `build/demo/mellagui-demo-en.mp4` and `build/demo/mellagui-demo-et.mp4`
(the folder is `$MELLAGUI_DEMO_DIR` when that is set). It takes about 7 minutes; build everything with `make` first.

Needs `ffmpeg`, `ffprobe`, `pactl` (PipeWire or PulseAudio), Python 3 with PIL and the DejaVu fonts.

## What it does

| step | script | what |
|---|---|---|
| 1 | `intro.py OUT [et]` | the title card: why the project was made, what it is (24 s, no sound) |
| 2 | `phase1.py` | the login screen: a kiosk compositor with `mellagui-greeter --demo` (user Mella, password `demo`) |
| 3 | `saverclip.py` | the screensaver's room: `mellagui-matrix --seed 1 --at 0` full screen, so Tom and Filip are in view (the real saver starts at a random moment) |
| 4 | `phase2.py` | the desktop, with sound: dock, launcher, Files, cameras, smart home, server settings, Tetris, chess, Mahjong, Solitaire, Settings, Tom (stroked, lifted by the scruff, the mice), themes, the screensaver, the on-screen keyboard, the overview; then the lock screen as `dump` frames (the recorder never gets the picture of a locked screen, so this part has no sound) |
| 5 | `splice.py` | puts the saver clip of step 3 where the saver was shown in step 4 (between the marks `_saver_on` and `_saver_off`) |
| 6 | `assemble.py` | joins it all with fades and the captions (one per scene, from the marks of step 4; `captions-et.json` translates them) |

`demolib.py` holds the helpers: `Session` (an isolated headless compositor: its own `HOME`, `XDG_*` folders and
socket, driven through the control socket) and the made-up content: pictures and documents for Files, two stand-in
cameras (`tests/fake_dvrip.py`), a stand-in Smart Life cloud with four invented devices (`tests/fake_tuya.py`) and the
tests' stand-ins for `systemctl`, `sudo` and the machine's files for `mellagui-server` (nothing real is read or changed).

## Sound

The programs' sounds (dock clicks, games, Tom's purr, the mice) are played into a **null sink `mgdemo`** that
`make.sh` makes for the desktop part and removes again (only the module it loaded), and recorded from its monitor:
nothing is heard from the speakers and nothing else playing on the machine gets into the video. `make.sh` stops
if the sink is not there; `phase2.py` must not be run by itself without it (then `PULSE_SINK=mgdemo` falls back on the
speakers). `MELLAGUI_SOUND_FORCE=1` makes the headless compositor play its interface sounds.

## Changing it

* A scene is a block of `phase2.py` that starts with `sec('caption')`; the time of each caption goes to `p2.mp4.marks`.
  A caption that is new must be added to `captions-et.json` (the English text is the key).
* Coordinates come from the control socket (`windows`, `dock`, `launcher`, `osk`) and the programs' dump files
  (`MELLAGUI_SMART_DUMP`, `MELLAGUI_CHESS_DUMP`, `MELLAGUI_TOM_DUMP`), not from guesses, except a few places inside
  windows (the Settings tabs and checkbox, the Themes buttons, the server window) that move if those windows change.
* Every step can be run again by itself; the files are in the work folder (`p1.mp4`, `sv.mp4`, `p2.mp4` + `.marks`,
  `p2s.mp4`, `p3.mp4`, `intro-*.mp4`).

## What shows that is not real

The cameras, the smart home devices and the server are the tests' stand-ins (the title card says so). The login
screen's host name (bottom left) is covered by a box; the terminal's prompt shows the real user and host name.

## The video of Tom da Cat ("GUI for kids")

`python3 tools/demo/tom.py` (build with `make` first) records every scene in a headless session of its own and joins them into
`build/demo/gui-for-kids-en.mp4` and `-et.mp4` (about 8 min). `tom.py SCENE...` records only those scenes again, `tom.py join [en|et]`
only joins. Weather, date, feeder, vacuum, mail and camera are stand-ins. Some scenes wait for what the cat decides to do, so their length
varies; look at the clip after recording.

## The video of the synth

`python3 tools/demo/synth.py` (build with `make` first; `ffmpeg`, `pactl` as above) records five scenes of `mellagui-synth` in headless sessions of their own, with the program's real sound
(from a null sink of its own, `$SYNTH_SINK`, default `mgdemo_synth`), and joins them with captions into `build/demo/mellagui-synth-demo-en.mp4` and `-et.mp4` (about 6 min, 1280 x 720).
Scenes: `play` (keys, mouse, sound groups, octaves, volume, reverb, sustain), `lab` (the Sound Lab), `learn` (a song: LISTEN, WAIT, PLAY, staff, hands, tempo, loop, metronome, help),
`write` (the note writer: lengths, key, dynamics, triplets, staccato, fermata / trill / mordent / grace, repeats, meter and tempo changes, D.C. / Fine, slurs and hairpins, transpose,
voices, parts and sounds, a drum kit, mix, a sound change, the pedal staff, lyrics, playing it with BAND, saving MIDI and MusicXML), `record` (playing notes in with a count-in).
`synth.py SCENE...` records only those, `synth.py join [en|et]` only joins, `synth.py --shots SCENE` makes no video, only a picture at every caption (`build/demo/synth-shots/`).
The program's own dump (`MELLAGUI_SYNTH_DUMP`) gives the coordinates; the Write card is a window of its own that the compositor moves, so `Scene.card_delta` adds how far it was dragged
(the card is dragged down over the keyboard so that the staff stays in sight, and shows 5 rows through `writer_rows = 5` in a synth.conf of the run's own). The dock is switched off
(a `--config` with `[dock] enabled = false`) because it would cover the keys. The sound of the written piece depends on a SoundFont (FluidR3_GM is looked for in the usual places).
