# Translation of the on-screen texts

`src/lang.h` is the contract: `tr("Save")`, `trc("power", "Restart")` (the same English word, another meaning),
`trn(one, many, n)`, `N_("...")` for static tables (then `tr()` where it is shown). The English text is the key; what a
language does not hold stays English. A language is the folder `data/lang/<code>/` (format in `lang.h`), found in
`$MELLAGUI_LANG_DIR`, `~/.config/mellagui/lang`, next to the build or in `share/mellagui/lang` (the first place that has
it wins). `common.lang` holds `@name = Eesti` (the name shown in the settings) and the texts several programs share;
the other `.lang` files of the folder are one program's each (`files.lang`, `compositor.lang` ...). Every program reads
them all, so where a line stands does not change what it does; a key that stands twice is an error of the check.

**A new language**: `tools/i18n.py --new fi Suomi` writes `data/lang/fi/` (the files of `et`, the translations empty; an
empty one stays English and the check counts it as missing). No code changes: Settings > Language lists it, `make
install` copies it. Plurals have two forms only, and right-to-left writing is not supported.

**Which language**: `[language] name = et` in `mellagui.conf`, set by Settings > Language (a page of its own;
settings keys `language`, `languages`). The compositor reads the file again and the running programs hear `look`, as for a
theme. `$MELLAGUI_LANG` wins over the file (the test harness clears it); `xx` puts every translated text in [brackets].

**Rule**: a new text for the screen in a translated source is marked and gets a line in every language: in the program's file, or `common.lang` if several use it.
`tools/i18n.py` checks it (`TestLang`), `--candidates` lists unmarked literals that look like text, `--keys` the marked ones.
A literal that looks so and is not for the screen goes to `tools/i18n-notext.txt`. The check is a heuristic: a single
lower-case or all-capitals word that is not passed straight to a drawing function is not seen, so read the screen too.

**Translated so far**: the compositor (`src/`), the calculator, Settings (with its help texts and printers) and the
desktop's own programs: quick settings, calendar, notifications, status icons, Run, desktop icons, the gadget cards and
their switches, shortcuts list, timer, screenshot (`SCOPE` in `tools/i18n.py`; add a program there once its texts are
marked). Of the applications: the file manager (with the network drives), editor, viewer, archiver, disk usage, terminal,
and the games solitaire, mahjong, sokoban, reversi, tetris, Nine Lives, Rooftop Tom, chess, draughts, gomoku. Also the PDF viewer, scanning,
screen recorder, camera, Bluetooth, monitor, processes and services, login screen, weather, stocks, music, photos and
equalizer. Then mail, Paint, Draw, the server settings (with its helper), network cameras (cctv), TV, smart home, synth,
Blocks and the cellar (with its editor). What is sent to Claude by the games (the prompts) stays English: not on screen. Left English on
purpose: logs, `--help` and other command line output, the control socket, protocol errors, comments written into
configuration files, and messages that come from other programs (lpstat, CUPS, ffmpeg). The file format readers (the
previews of certificates, programs, fonts, tables, documents), the sound / video / network-file errors, the gaze
calibration's notifications and Tom's presents are translated too; CPU, system and format names are not. A text that the
code compares (`"no sound source"` in `cctvtalk.c`) is compared through `tr()` as well.

**Where a text is translated**: mostly at the literal (`tr()`). The settings panel keeps its widgets' texts English
(its help is found by them) and translates in `draw_text`; a width there is `lm_font_text_width(tr(x))`. Static tables
hold `N_()` and are translated where shown; a name that is also an identifier (equalizer preset, shortcut action,
gaze button label) is stored in English. A plural is `trn()`, never an "%s" for the English "s".

**Width**: a translated text is often longer. Where a button or a column has a fixed width, measure the text
(`pill_w` in the calculator, the label column of About, the session dialog's names).

**A change of language reaches open programs at once** (the `look` event). The title given to `wlwin_open` (English)
follows by itself. A title the program makes (a file's name in it) is set with `wlwin_set_title` and made again in
`wlwin_ops.look`, as is any other kept translated string. A program with a window of its own, not `wlwin` (the terminal),
has to call `lm_lang_reset()` before it loads the config again. Text already written (a status message, a history line)
and a name a program gave something ("Layer 1") keep the language they were written in. `mellagui-server-helper` gets the
language as its argument when it starts (it does not read the user's config) and keeps it. Test: `TestLang`. The program selftests compare English: run them with
`MELLAGUI_LANG=en` inside a session that uses another language.

## Where a table's text gets translated

`wlcard_buttons`, the rail's tooltip (`wlrail.h`) and the help pages (`wlhelp.h`: title and lines) call `tr()` on what
they are given, so a `N_()` table may be passed to them as it is. Everything a program draws itself needs `tr()` where
it is drawn. A program loads the language with the config: `lm_theme_load_env()` in `main` (without it it stays English).
Text that is data is not marked: PDF names, ID3 genres, device option values, what `mellagui-greetd` sends over its
socket (the greeter translates it as it shows it).
