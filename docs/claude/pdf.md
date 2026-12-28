# The PDF viewer (mellagui-pdf), 2026-12-16

* `client/mellagui-pdf.c`, one file; its header comment is the contract. Poppler's tools as children (`pdfinfo`, `pdftoppm` to stdout, `pdftotext -bbox`), no library; without
  poppler-utils a file "cannot be opened". The Files preview of a PDF is still the text of `pdfread.c` (files-preview.md); this is what a double click opens.
* Opened by Files (`open_path`, by the extension), the desktop icons (`K_PDF`) and the launcher (`PDF` in `DEFAULT_LAUNCHER`, the editor's icon). Not the xdg default for application/pdf.
* Pages one under another, a strip of small pages (Pages), fit to width (0) / whole page (9) / + - / Ctrl+wheel, Ctrl+O the shared Open card, Ctrl+F search (Enter the next, Shift+Enter the previous;
  case-insensitive for Latin, Greek and Cyrillic; matches inside one page).
* Text is marked by dragging from on or near a word (a double click: the word, Ctrl+A: all), Ctrl+C copies; a drag from empty paper or with the middle button carries the pages. Words are `pdftotext -bbox`'s,
  the place inside a word is by the share of its characters.
* Links: `pdftohtml -xml` (text links only, not links on pictures); a page of the file, or http / https / mailto through `xdg-open`.
* Print (Ctrl+P): printers from `lpstat`, sent with `lp`; a locked file goes as an open copy made by `pdftocairo` in `$XDG_RUNTIME_DIR`, removed after. **Tests and tries use `$MELLAGUI_PDF_LP` / `$MELLAGUI_PDF_LPSTAT`: never print for real.**
* A locked file asks for its password (user or owner); poppler's tools get it as an argument (`-upw` / `-opw`: visible in `ps` while they run).
* **Fill** (a second toolbar row): text, today's date (dd.mm.yyyy) and a signature put on the pages, moved, resized, deleted. Ctrl+S / Save runs `gs` with an `EndPage` procedure written for the items
  (`save_start`) into a new `NAME-filled.pdf` (`-filled-2` ...); the opened file is never written to. Letters are Helvetica in Windows-1252 (õäöüšž yes, Cyrillic no). The copy of a locked file is not locked.
  The signature is a 1-bit mask, drawn or cut out of a picture, kept in `~/.config/mellagui/pdf-signature` (0600). Unsaved writing: close / Open asks once. Not a digital signature; AcroForm fields are not filled as fields.
* Tests: `TestPdf` (`MELLAGUI_PDF_DUMP`; makes its PDFs with gs). Pointer coordinates are `lm_fixed_t`: the keyboard-only tests did not see them unconverted.
* Not done: the outline, several files in tabs, reloading a file that changed, forms.
* `.ai` files are shown too (Files, desktop icons, Open card). A PostScript one (`%!PS`) is first made a PDF by gs in `$XDG_RUNTIME_DIR` (`a->file` is what the tools read, removed at close). 2026-12-25.
