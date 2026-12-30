# Translation of the on-screen texts

`src/lang.h` is the contract: `tr("Save")`, `trc("power", "Restart")` (the same English word, another meaning),
`trn(one, many, n)`, `N_("...")` for static tables (then `tr()` where it is shown). The English text is the key; what a
file does not hold stays English. `data/lang/<code>.lang` (format in `lang.h`, `@name = Eesti` is the name shown in the
settings), found in `$MELLAGUI_LANG_DIR`, `~/.config/mellagui/lang`, next to the build or in `share/mellagui/lang`.

**Which language**: `[language] name = et` in `mellagui.conf`, set by Settings > Clock > Language (the bottom of the page;
settings keys `language`, `languages`). The compositor reads the file again and the running programs hear `look`, as for a
theme. `$MELLAGUI_LANG` wins over the file (the test harness clears it); `xx` puts every translated text in [brackets].

**Rule**: a new text for the screen in a translated source is marked and gets a line in every `.lang` file.
`tools/i18n.py` checks it (`TestLang`), `--candidates` lists unmarked literals that look like text, `--keys` the marked ones.
A literal that looks so and is not for the screen goes to `tools/i18n-notext.txt`. The check is a heuristic: a single
lower-case or all-capitals word that is not passed straight to a drawing function is not seen, so read the screen too.

**Translated so far**: the compositor (`src/`) and the calculator (`SCOPE` in `tools/i18n.py`; add a program there once
its texts are marked). The other programs are English, except the Language row of the settings panel. Left English on
purpose: logs, `--help` and other command line output, the control socket, protocol errors, comments written into
configuration files; also not marked: the error texts of the file format readers (`NOT_GUI` in `tools/i18n.py`; they are
for when the programs that show them are translated). Shortcut names and descriptions (`keys.c`) belong to
`mellagui-keys`, not yet translated.

**Width**: a translated text is often longer. Where a button or a column has a fixed width, measure the text
(`pill_w` in the calculator, the label column of About, the session dialog's names).

A program that keeps a translated string of its own (a window title) sends it again in `wlwin_ops.look`.
