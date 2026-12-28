# The equalizer (mellagui-equalizer)

2026-12-12, asked: "siis vajaks meie süsteem ekvalaiserit eraldi rakendustena ja presetidega". An equalizer for **all the sound of the computer**, as a program of its
own with presets. Files: `client/eq.[ch]` (the engine: no window), `client/mellagui-equalizer.c` (the window), `tests/fakes/eq-pipewire`, `eq-pw-cli`, `eq-pw-dump`.

* **How the sound is changed**: PipeWire's filter chain, as a **smart filter**. `pipewire -c $XDG_RUNTIME_DIR/mellagui-eq.conf` is a process of its own (not a
  module of the sound server: nothing is restarted, the server's own config is not touched) with `libpipewire-module-filter-chain`; its capture side is an
  `Audio/Sink` named `mellagui_eq` with `filter.smart = true`, `filter.smart.name = mellagui-eq` and `node.link-group`, its playback side `mellagui_eq_out`
  (`node.passive`). WirePlumber (0.5) then puts the filter between every program's stream and the **default output** by itself: the default sink is not
  changed (the volume keys and the quick card still act on the real output) and a speaker that connects later is followed. Streams that name a sink are not
  changed. Tried on a real PipeWire 1.6.2 + WirePlumber 0.5.13 in a private instance (own `XDG_RUNTIME_DIR`, a null sink): the filter showed under "Filters" in
  `wpctl status`, `pw-cat` went through it to the sink, a change of the default sink moved the filter's output, and the gains set live were read back with
  `pw-cli e NODE Props`. The levels of the *sound itself* could not be measured steadily there (the private instance's recordings fluctuated by several dB in
  one state), so the filter's effect was only seen as set values, not heard.
* **The filter's own volume** (2026-12-13, reported: "heli läheb vaikseks"): the filter is an `Audio/Sink`, so it could be chosen as the default output; the volume
  keys then turned IT down (0.55) and WirePlumber saved that by `media.name` (`~/.local/state/wireplumber/stream-properties`), giving a double attenuation after
  every restart. Now both sides have `state.restore-props = false` (starts at 100 %), and `src/mixer.c` / `src/audio.c` leave `mellagui_eq` out of the lists of outputs.
* **The graph** (`eq_conf_write`): `preL` / `preR` (`linear`, `Mult` = the preamp) then ten biquads per channel (`eqL_1..10`, `eqR_1..10`): band 1 `bq_lowshelf`
  (Q 0.707), band 10 `bq_highshelf`, the others `bq_peaking` Q 1.41 (about an octave): 31, 62, 125, 250, 500, 1k, 2k, 4k, 8k, 16k Hz, -12 .. +12 dB in steps of
  0.5. **Prevent clipping** (on by default, `noclip`): the preamp used is the user's less the highest boost of the curve (`eq_effective_preamp`; the curve is
  the cookbook biquads' response, `eq_response_db`, also what the window draws).
* **Live changes**: `pw-cli s NODE Props '{ params = [ "preL:Mult" x "eqL_6:Gain" g ... ] }'` (`eq_engine_apply`), started without waiting (one at a time; the
  newest values follow when it ends, `eq_engine_tick` reaps it). The node id comes from `pw-dump` (the `"id"` before `"node.name": "mellagui_eq"`), cached,
  looked up again when pw-cli fails (a restarted filter has a new id).
* **A Bluetooth output** (2026-12-14, reported: the equalizer did nothing with a speaker): WirePlumber puts its own smart filter, a loopback, in front of a
  Bluetooth device that has a microphone profile (`bluetooth.autoswitch-to-headset-profile`); streams go straight into it and a targetless filter is
  skipped. `mellagui-equalizer --follow` (`client/eqfollow.c`, started by every engine start / sync, one per filter process, ends with it; it hears of a change from `pw-metadata -m`, `client/monitor.h`, and asks every 2 s only when that ended) watches the default
  sink (`pw-metadata`, every 2 s) and, when it is a smart filter, writes into the `filters` metadata: the loopback `filter.smart.after = ["mellagui-eq"]` and
  the equalizer's node `filter.smart.target` = the loopback's own target; otherwise it removes the equalizer's target. (The order works only when written on
  the LOOPBACK: WirePlumber 0.5.13 ignores `before` on the equalizer.) Seen working on the real speaker (`pw-link`: pw-cat -> mellagui_eq -> loopback ->
  speaker). `$MELLAGUI_PWMETADATA`, `$MELLAGUI_EQ_FOLLOW` (`none` = no follower). Test `test_the_filter_goes_in_front_of_a_bluetooth_output` (fake).
* **On / Off**: On writes the configuration and starts the process (`eq_engine_start`: setsid, log in `mellagui-eq.log`, pid in `mellagui-eq.pid`, found again
  through /proc/PID/cmdline naming `mellagui-eq.conf`; a process that ends in 150 ms = "The filter could not start"); Off ends it (SIGTERM), so streams go
  straight to the output. **Closing the window does not change anything** (the process is its own). `mellagui-equalizer --background` (the compositor runs it
  after `ready`, like `mellagui-timer --background`; headless only with `MELLAGUI_EQ_PRELOAD`) starts the filter when the saved state is On and ends at once.
  The window also starts it again, at most every 8 s, when it is On and the process is gone (PipeWire was restarted: the filter dies with the connection).
* **State**: `$XDG_CONFIG_HOME/mellagui/equalizer.conf` (`enabled`, `noclip`, `preamp`, `gains` = ten numbers, `preset`), saved 0.4 s after a change, when a
  drag ends and at the end. **Presets**: 17 built-in (Flat, Bass boost / reducer, Treble boost / reducer, Vocal, Spoken word, Rock, Pop, Jazz, Classical,
  Electronic, Hip-hop, Dance, Loudness, Small speakers, Headphones; `builtin[]` in eq.c, preamp 0) and the user's own in `.../mellagui/equalizer/NAME.eq`
  (`preamp =`, `gains =`; at most 64, a name is cleaned: no `/`, trimmed, 40 characters, a built-in one's name is refused, lookup ignores the case). The
  preset button shows the name, "(changed)" after a touch, "Custom" for none.
* **The window** (app id `mellagui.equalizer`, 900 x 580, min 720 x 480): the On / Off switch, the preset button (a menu of the compositor: `wlwin_menu`; the
  wheel on it and Page Up / Down go through the list: built-in ones, then the user's, round), *Save as...* (a name field at the foot: Enter / Esc, Ctrl+S),
  *Delete* (only for a user's preset; Delete key), *Reset* (= Flat, R), *Prevent clipping* (C), the curve, the preamp and ten sliders. A click or drag on a
  slider sets the level (a click near the middle = 0), a double click levels it, the wheel moves half a dB; keys: Left / Right choose, Up / Down +- 0.5 dB
  (Shift 1.5), 0 levels, Space On / Off, P the preset list, Ctrl+Q / Esc close. The foot says what is going on (or why it cannot: no pipewire / pw-cli).
  Settings, page Sound (Output): *Equalizer...* starts it. Dock / launcher entry `Equalizer = [equalizer] mellagui-equalizer` (`LM_DOCKICON_EQUALIZER`: three
  sliders, theme colour `icon-equalizer`).
* **The card on the desktop** (2026-12-12, `mellagui-gadget equalizer`, G_EQ in `client/mellagui-gadget.c`, app id `mellagui.gadget.equalizer`, 300 x 150,
  smallest 220 x 120; gadget file `gadgets/equalizer.conf`, switched by the window's *Desktop card* button / K through `client/deskcard.[ch]`, pid file
  `mellagui-equalizer-card.pid`): the preset's name (a `*` after it when the gains were touched), the curve, and three buttons: previous preset, On / Off, next
  preset (the same list as Page Up / Down). The card does the work itself (eq.o is linked into mellagui-gadget): it writes equalizer.conf, starts / ends the
  filter (`eq_engine_sync`) and sends live values (`eq_engine_apply`); the window and the card follow each other by `eq_conf_stamp()` (the file's mtime,
  looked at every 0.4 s / 0.7 s; the window does not take it over while a slider is held, a name is typed or its own save is waiting). A double click on the
  card's body opens the window unless one runs (`mellagui-equalizer.pid`), a drag carries the card. Dump `$MELLAGUI_GADGET_DUMP.equalizer`: `eq enabled= changed=
  running= w= h= zoom=`, `preset NAME`, `ebtn prev|onoff|next X Y W H`. Test `test_the_card_on_the_desktop_changes_the_preset_and_switches_it`. The window's
  minimum width is now 900 (the row of buttons needs it).
* **Balance and mono** (2026-12-12): `struct eq` has `balance` (-100 .. 100, + = towards the right) and `mono`; saved in equalizer.conf (`balance =`, `mono =`), NOT part
  of a preset (Reset and the presets leave them). In the filter graph two `copy` nodes take the inputs, two `mixer` nodes (`mixL`, `mixR`: Gain 1 = own side, Gain 2 =
  the other side; 1 / 0, or 0.5 / 0.5 for mono) mix them, then `preL` / `preR` (`linear`) carry the preamp times the balance's gain (the side that is away from the
  balance is turned down linearly: +50 = the left one at 0.5, +100 = the left one silent) and the ten filters follow. All of it changes live (`pw-cli`:
  `preL:Mult`, `mixL:Gain 1` ...). They work only while the equalizer is On (the filter is what does it; the window says so when they are changed Off).
  Window: a row under the buttons: the Balance slider (steps of 5, the middle is a notch, a double click or the wheel / `[` `]` change it), *Mono* (`O`), and
  *Prevent clipping* moved to this row's right. **Measured on a private PipeWire + WirePlumber** (ALSA monitors off, a null sink as the output; a 1 kHz sine in the
  left channel, RMS of the sink's output; NB `pw-record --target SINK` records the smart filter's INPUT monitor, so the recorder must be linked to the sink's
  monitor by hand with pw-link): flat 7071 / 0; preamp -12 dB 1776; band 1 kHz +6 dB 14107; mono 3535 / 3535; balance +50 3536 / 0; mono + balance +50 1768 / 3536;
  balance +100 0 / 0. That is also the first check of the audio itself (the parameters, live and from the configuration, do what they say). The window is
  720 x 560 (smallest 700 x 480). Test `test_the_balance_and_mono_go_to_the_filter`.
* **Stereo width** (2026-12-12): `struct eq.width` 0 .. 200 % (100 = as it is, 0 = mono, saved as `width =`, not a part of a preset; `mono` wins over it). M/S in the filter graph:
  `mid` = (L + R) / 2, `side` = (L - R) / 2 (`invR` = `invert` of R feeds it), `invS` = `invert` of `side`; `mixL` = mid + w * side, `mixR` = mid - w * invS...
  i.e. L' = M + wS, R' = M - wS, w = `eq_width_factor`. All the mixers' gains are >= 0 (THE BUILT-IN `mixer` CLAMPS NEGATIVE GAINS TO 0: the first try with
  `Gain 2 = -0.5` gave a silent side; that is why the inverts are explicit). Live: `mixL:Gain 2` and `mixR:Gain 2` = w. The window's third row: Width slider (the
  middle = 100 % is a notch, steps of 5, wheel, `,` `.`, a double click = 100 %) and Mono. Two clicks close together on one slider are a double click (a reset): tests wait
  0.7 s between them. Measured on a private PipeWire like the balance (left-only 1 kHz, RMS L / R): 100 % 7070 / 0, 50 % 5303 / 1768, 200 % 10605 / 3535,
  0 % 3536 / 3536, mono with 150 % 3535 / 3535, width 200 % + balance 50 5303 / 3535. Test `test_the_stereo_width_goes_to_the_filter`.
* **The disco ball** (2026-12-12, `client/mellagui-disco.c`, `src/wm_pet.c` `win_is_disco`; asked "suur diskoball nagu Tom vilkumas/säramas ekraanil - sisselülitus EQ aknas"): a
  program of its own (app id `mellagui.disco`, 300 x 322, premultiplied ARGB, `wlwin_input_through`). In the compositor it is a *pet window of a third kind*
  (`pet->disco`, like the mouse hole: neither a cat nor a mouse): painted over everything by `pet_scene` - the cats and mice too: `pets()` puts it last, so a cat that walks or is carried there is behind it (asked 2026-12-16; a cat behind it is still stroked) -, on every workspace, never focused, one at a time (a second is
  closed: `count_discos`), not counted in `pet_room`, left alone by "Shut down all cats" (`pet_close_all`) and by the `tom` setting, takes no press (`pet_hit` skips it),
  gets no ledges / crowd / pointer. The compositor alone places it (`pet_put`): the middle of the first output, directly under the panel (`o->y + LM_PANEL_HEIGHT`);
  `placed` is true from the map. The picture (`render`): a string, a sphere of flat mirrors (14 rows, 30 round the equator, fewer towards the poles) that turns
  (0.45 .. 1.35 rad/s, faster when loud), two lamps (white up-left, a second low right) lighting each mirror by its own normal, grooves between the mirrors, a
  glow round the ball that breathes with the sound; every mirror answers to one of the ten bands (hash of its id) and flashes in that band's hue as often and as hard
  as the band is loud (`eqspec_level`, re-rolled 9 times a second), a strong flash burns white, a few stars shine on the brightest; silent: a few twinkle (4 %).
  Switch: the window's third row, *Disco ball* (`D`), `eq_disco_start / stop / pid` in `eq.c` (a detached child next to this program, `$MELLAGUI_DISCO` for tests;
  `$XDG_RUNTIME_DIR/mellagui-disco.pid`), saved as `disco = yes|no` and brought back by `mellagui-equalizer --background` and by the window at start. The program
  ends itself when a ball already runs (one pid file: a second process once overwrote it and then removed it - it removes the file only when it holds its own pid).
  Dump `$MELLAGUI_DISCO_DUMP`: `disco w= h= flashing= energy= spec=`; `--selftest`. Test `test_the_disco_ball_hangs_on_the_screen_while_it_is_switched_on`.
  **Right button** (asked 2026-12-12): the ball's input region is its circle only (`wlwin_input_rects`, strips of 8 px; the string and the corners go through, and a left
  press goes through the ball too: `pet_hit(..., menu)` takes the disco only for the menu). `pet_menu_press` opens `pet_disco_menu_open` (wm_menu.c, owner 5 like the
  cat's; `pet_menu_chosen` sees by `wm->menu_window` that it is the ball's): *Equalizer...*, *Switch the disco ball off*, *Spin slowly / at a normal speed / fast*. The
  compositor only spawns `mellagui-equalizer` / `--disco off` / `--spin slow|normal|fast` (`lm_launch_expand` + `lm_server_spawn`, not under
  `MELLAGUI_NO_GADGET_PROCS`); the program keeps the state (`disco =`, `spin = slow|normal|fast` in equalizer.conf, `struct eq.spin`) and the ball reads the file every
  0.7 s (`eq_conf_stamp`: speed factor 0.45 / 1 / 2.2). `mellagui-equalizer --disco on|off|toggle` and `--spin ...` are also usable from a shell. The menu has no marked
  current entry (the compositor does not read the file). Test `test_the_disco_balls_right_button_menu`.
  **Colour schemes** (asked 2026-12-12: "üks eq-värvides, teine theme värvides, kuva värvides ... hõbe, kuld ... default oleks eq"): `struct eq.colors` 0 equalizer (the default: the hue of each band's bar behind the
  equalizer's sliders, `eqspec_hue_rgb(eqspec_band_hue(band), 0.75, 1.0)`, teal at the low bands to violet at the high ones, exactly as the window and the card paint it), 1 theme (ten colours: the theme's lit button colours, `theme_palette`, rebuilt by the `look` op), 2 screen, 3 silver, 4 gold; saved as `colors = equalizer|theme|
  screen|silver|gold`, chosen from the ball's menu (10 entries now) or `mellagui-equalizer --colors NAME`; the ball reads the file every 0.7 s. A scheme is a `struct look`
  (the flash palette, NULL = the hue per band, and the tints of the metal and of the lamps: gold is a golden metal with a warm lamp). A band picks its place in the palette
  (`band * npal / 10`, a mirror's own jitter of one step). **Screen**: the ball asks the compositor for the screen every 2.5 s through wlr-screencopy (`zwlr_screencopy_manager_v1`
  v3, wl_shm, ARGB / XRGB8888; the first client of it in the suite; `--screencopy own|off` of the compositor would refuse it: then the theme's palette stays), a 12 x 7 grid of
  averaged colours, the cells where the ball hangs left out (so it does not colour itself), the lively ones (saturation > 0.18, value > 0.2) sorted by hue into up to ten
  colours, all made as bright as a flash can be; a grey screen gives its own tone and a few neighbours; the palette is blended towards the new one (15 % a picture). Dump
  has `colors= caps= npal= pal0=`. Test `test_the_disco_balls_colour_schemes`.
  **The two channels behind the volume slider** (asked 2026-12-12): `eqspec_channel(s, 0|1)` / `eqspec_channel_peak` (client/eqspec.c): the largest sample of each channel since the last
  update, -60 dB .. 0 dB = 0 .. 1, fast up (0.7) and slow down (0.15), a peak hold that falls 0.012 a step; `eqspec_alive` counts them. The window paints two 10 px bars behind the volume
  track (left above, right below), lit along the whole track in `meter_colour`: green, yellow from 70 %, red at the end (the usual colours, not the theme's), a lighter tick for the
  peak hold; the volume itself is a thin accent line through the middle and the knob. Without a capture (`MELLAGUI_EQ_SOURCE=none`) the slider is as before. Dump `vol ... left= right=`;
  the fake `parec` takes `tone1000L` / `...R` (one channel only). Test `test_the_volume_slider_shows_the_level_of_the_two_channels`. Not on the card (it has no volume slider).
  NOT done: the coloured light spots over the whole screen (a full-screen click-through ARGB window), the ball doing nothing while a full screen window covers it
  (the compositor does not paint it then, but the program still draws: `tom-hidden` could stop that), a menu / drag on the ball.
* **The fireworks on the card** (2026-12-12): the same `eqspec` (linked into mellagui-gadget with audiocap.o, -pthread) draws ten bars in the curve's box
  behind the curve, with peaks and a few sparks (at most 48). Started by the card itself, stopped while the monitors are in standby (`screen-off`); with no source it is
  asked again every 3 s. It redraws only while something moves. Dump: `spec on= sparks=`, `level I V`. The shared colours are `eqspec_hue_rgb` / `eqspec_band_hue`.
  Test `test_the_card_shows_the_level_of_the_sound_too`.
* **The volume slider** (2026-12-12): in the window's header between the title and the On / Off switch: a *Volume* button (mute; *Muted* in red), a slider and the percent.
  It is the master volume of the default output, through `src/mixer.c` (`lm_mixer`, the Mixer card's code: pactl / wpctl / amixer, one command in flight, polled
  every few seconds, so a change made elsewhere shows); the window runs an `lm_loop` next to `wlwin_step`. Dimmed and inert when there is no sound server. Wheel on it
  = 5 %, keys `+` / `-` = 5 %, `M` = mute. Dump: `vol ok= volume= mute= x= w=` (the track), buttons `volmute`, `volume`. The tests put `tests/fakes` first in PATH with
  `MELLAGUI_FAKE_STATE` (a fake pactl), so they never touch the real volume. Test `test_the_volume_slider_sets_the_volume_of_the_output`.
* **The fireworks** (2026-12-12, `client/eqspec.[ch]`): behind each slider a bar rises with the level of the sound in that band (the Preamp's bar is the whole sound),
  with a peak line that falls slowly and sparks thrown up by a band that jumps. The sound is what is heard: `parec` on `pulse:@DEFAULT_MONITOR@` through
  `audiocap.c` with `audiocap_after_filters` (so it is after the equalizer: a slider moved changes its bar; without `--property=node.dont-move=true` WirePlumber moves
  even a named `SINK.monitor` recording to the smart filter's input, measured 2026-12-13; such a recording does not follow a new default output, so `eqspec`
  opens it again after 10 s of silence; the recorder does the same while the filter runs when a recording starts (`audiocap_after_filters` for parec,
  `ffpipe_after_filters` = `PULSE_PROP` for ffmpeg), so a change of the default output in the middle of such a recording leaves it without the computer's sound;
  Tom still captures before the equalizer), a 4096-point FFT of the last 93 ms every 33 ms, the power of each band (centre
  / sqrt 2 .. centre * sqrt 2), -70 .. -10 dB as 0 .. 1, up fast (0.6) and down slowly (0.12). Only while the window is open; the loop wakes every 33 ms while
  something moves and every 100 ms in silence. Colours: a hue per band (cyan low, violet high). `MELLAGUI_EQ_SOURCE` = another source (`pulse:DEVICE`) or
  `none` (no picture; TestEqualizer sets it, so the tests never open the real sound). Dump: `spec on= sparks=`, `level I V`. `--selftest` also runs
  `eqspec_selftest` (a tone in each band shows in that band). Test `test_the_bands_show_the_level_of_the_sound` (fake parec `tone1000`).
* **Quick settings** (2026-12-12, `client/mellagui-quick.c`, the card is now 302 high): a row under *Do not disturb* / *Night light*: **Equalizer** (a switch like
  Wi-Fi: lit while On, dimmed without PipeWire; reads equalizer.conf each time the card gets the focus, a press flips `enabled`, runs `eq_engine_sync` and saves
  the file, so the window and the desktop card follow) and **Presets...** (hides the card and starts `mellagui-equalizer`). eq.o is linked into mellagui-quick. Test
  `TestQuickSettings.test_the_equalizer_is_switched_from_the_card`.
* **Dump** (`$MELLAGUI_EQ_DUMP=FILE`, after every paint): `state card= enabled= changed= preamp= noclip= running= avail= naming= sel= peak= effective= user=`,
  `current NAME`, `band I HZ DB X Y RX RY RH` (I = 10 is the preamp), `track TOP ZERO BOTTOM`, `btn onoff|preset|save|delete|reset|noclip X Y W H`, `preset NAME`
  (the menu's list), `user NAME`, `engine node= sent=`, `field`, `msg`.
* **Programs by name**: `$MELLAGUI_PIPEWIRE`, `$MELLAGUI_PWCLI`, `$MELLAGUI_PWDUMP` (`none` = not there: the window then says "The equalizer needs PipeWire").
* **Tests** `TestEqualizer` (the fakes keep the configuration the filter got and the pw-cli arguments): `test_selftest` (the curve at each band, the shelves, the
  clipping guard, presets, the files, the configuration text), `test_sliders_presets_and_the_filter` (a click = +6 dB, 0, Page Up / Down, On starts the filter
  with the values, a key sends `s 62 Props` with both channels and the preamp, Off ends it, equalizer.conf), `test_the_users_presets_are_saved_and_deleted`
  (Ctrl+S, a built-in name refused, `mix.eq`, the list, Delete), `test_it_needs_pipewire`, `test_the_filter_comes_back_at_start_up` (`--background`, a
  second one leaves it alone, the window finds it running), `test_a_filter_that_cannot_start_is_said`.
* **Not tried**: listening to it on a real computer (see above), PulseAudio-only machines (the filter chain is PipeWire's: the window says so), a PipeWire older
  than 1.0 or a WirePlumber older than 0.5 without smart filters (the filter would be a plain extra sink then: nothing would go through it), Bluetooth outputs
  and a change of the default output while a stream plays, programs that name their sink, the compositor's own beeps (they are streams too: they go through
  it), `--background` at a real login, a menu (`wlwin_menu`) of the preset list under a real compositor (tests use Page Up / Down).
