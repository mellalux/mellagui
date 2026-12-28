# Vector graphics program (mellagui-draw)

Part of the project instructions (see CLAUDE.md). Files: `client/mellagui-draw.c` (window, tools, cards), `client/vecdoc.c/.h` (the drawing:
model, geometry, painter, SVG). Launcher entry "Draw" (`[paint]` icon).

## Model
Every object is a path: sub-paths of anchors with an in and an out handle (absolute page pixels), plus fill, stroke (0xAARRGGBB, alpha 0 =
none), width, opacity, round or mitre joins, fill rule, group number. Rectangle, ellipse, polygon / star, line and freehand are only ways of
MAKING a path (no live shape parameters). Groups are one level (a number); members lie together in the order so the file can say `<g>`.

## Text (tool T; `client/vectext.c`)
A text object is a path (the letters' outlines, `lm_ttf_outline` in src/ttf.c) that also keeps `struct vd_text` (string, family, size, bold,
italic, align, matrix); `vt_build` makes the path again from it, `vd_transform` turns the matrix too. Typed on the page: click a place or a
text, Enter = new line, Esc / another tool = done; Ctrl+V pastes (one line). Double click with Select edits. The strip over the picture: font
(card with a scroll bar), size, B, I, alignment. A new text takes its own colour (black at first), no stroke. Ctrl+Shift+P = text to path (the
node tool does not touch letters). Fonts: the .ttf families of the usual font folders or `$MELLAGUI_FONT_DIRS` (only the plain styles; italic
is slanted by hand when missing, bold is not made). No kerning, no selection of letters inside a text.

## Window
Tools on the left rail: Select V, Nodes A, Pen P, Pencil B, Line L, Rectangle R, Ellipse E, Polygon G (`[` `]` corners, `*` star), Hand H.
Right rail: New, Open, Save, Save as, Export PNG, Undo, Redo, Help. Bottom bar: fill / stroke swatches (click = colour card), "x" = no fill,
palette (left = fill, right = stroke; right click on the stroke swatch = no stroke), width, opacity, Round / Sharp, Grid (snap), zoom = fit.
Wheel zooms about the pointer, middle button or Space+drag pans, `0` fit, `1` 100 %. Style buttons change the selection and the next objects.
Undo is whole-drawing snapshots (200). Unsaved drawing: New / Open / close ask first.

## Gradients (tool D)
Fill only: `struct vd_grad` in every object (type, matrix from the gradient's plane to the page, up to 16 stops); `vd_transform` turns the
matrix too. Drag over an object draws the line (radial: middle to edge), handles move it (radial: two radii). The strip over the picture:
Flat / Linear / Radial, the ramp (click adds a stop, drag moves it), + - Reverse; the palette and the Fill colour card colour the held stop
(`#rrggbbaa` for see-through). A flat fill set with another tool removes the gradient. SVG: written inline with `gradientTransform`; read
with href chains, both units; spread other than pad, an off-middle focus and gradients on a stroke are not kept (counted).

## Joining and cutting (`client/vecbool.c`)
Two or more selected: four more buttons on the strip, the right-click menu, Ctrl+Shift+U join, D cut the upper ones out of the lowest, I keep
what all share, X exclude. Curves stay curves (split where outlines meet; a piece is kept when inside differs on its two sides). The result
has the lowest shape's style; open outlines count as closed, a straight line is refused, text becomes a path. Limits: 6000 segments; a
segment crossing itself is not split.

## Layers (Y, the rail button)
`vd_doc.layer[]` (32 at most, bottom to top) + `active`; `vd_obj.layer`; `obj[]` stays in layer order (`vd_add`, `vd_sort`). A panel at the
right of the picture: rows with eye and lock (hidden: not painted, not exported; either way not pickable, nothing new goes there), click
makes a layer active (selecting an object does too), double click renames; New, Delete, Rename, Up, Down, Merge (down), Move selection here;
scroll bar. PgUp / Home work within a layer; grouping brings the members to the topmost one's layer. SVG: `<g data-layer inkscape:groupmode="layer">`
(none when there is one plain layer); Inkscape's layers are read.

## Stroke gradients, dashes, .svgz
`vd_obj.sgrad` (the gradient strip's Fill / Stroke button chooses which), `vd_obj.dash` in line widths (bar button: Solid, Dashed, Dotted,
Dash-dot; a file's own pattern shows as Custom). `.svgz` is read and written (Save as `name.svgz`); Files opens it in Draw.

## Help (F1, ?)
Ten pages (`HELP` in mellagui-draw.c) in the shared card `client/wlhelp.h` (also Blocks and CCTV). A new feature goes into its page.

## Lining up
With Select and something selected, a strip at the bottom of the picture: left / centres / right, tops / middles / bottoms (Ctrl+Shift+L C R
T M B), equal gaps across / down (Ctrl+Shift+H V, three or more, the outer two stay), "Page". A group moves as one; several line up with the
selection's box, one alone (or "Page" lit) with the page.

## SVG
Written: page rect (`data-page`), `<g data-group>`, `<path>` with plain attributes. Read: path (all commands, arcs as cubics), rect, circle,
ellipse, line, polyline, polygon, `<text>` (set in our fonts, counts as not read), our `data-text` paths back into texts, g / a / svg, transforms, viewBox, fill / stroke / width / opacity / joins / fill-rule from attributes and
`style=`. NOT kept: images, patterns (grey), `<style>` rules, use, clipPath, masks. Each counts as "not read": then Save asks for a new
name (`a->lost`), so the original is not written over unasked. Stroke width under a non-uniform transform is approximated.

## Export
PNG at the page's size (`src/png.c`: stored deflate, big files), see-through page = white.

## Tests
`mellagui-draw --selftest` (colours, painter pixels, SVG round trip, foreign SVG, curve split, freehand). `TestDraw` in
tests/test_mellagui.py drives the window through `$MELLAGUI_DRAW_DUMP` (`state`, `obj`, `path`, `msg`, `cbtn`, `field` lines).

## Not done
Never tried on a real screen.

## From the file manager
*Edit* (F4, the Edit button, the menu's *Edit in Draw*) on a `.svg` starts `mellagui-draw` (`cmd_edit` in mellagui-files.c); Enter / double
click still opens the viewer. Test `TestClients.test_files_edit_opens_a_drawing_in_draw`.

## Pictures, turning, the pipette, corners, rulers, guides, catching

* **Picture** (`Ctrl+I`, rail `A_PLACE`, card `P_PLACE`): PNG / JPEG up to 24 MB. An object with `img` (ref-counted `struct vd_image`, shared by
  copies and the history) and `im` (picture pixels -> page); its outline is the frame. No fill / stroke / node editing / booleans.
  Written as `<image href="data:...">` with `transform`; linked (not embedded) pictures are counted as lost. `src/svg.c` (viewer, file manager) draws
  embedded PNG / JPEG too (`draw_image`; checked by `mellagui-view --selftest`).
* **Turn / mirror**: buttons right of the lining up strip (`tbtnN` in the dump), `Ctrl+[` `Ctrl+]`, `Ctrl+Shift+F` / `J`.
* **Corners**: rectangles are `vd_rrect` (`rr`: w, h, r, matrix), written as `data-rect` / `data-matrix` beside the path. Stretching goes into w / h so
  corners stay round. Node editing, joining and cutting turn it off. Slider at the top for a selected rectangle or the rectangle tool.
* **Pipette** (`I`, `T_PICK`): an object's look to the selection and to new objects (gradients are laid into the other box); picture or paper: one colour.
* **Rulers and guides** (`Ctrl+R`): drag from a ruler; Select tool moves a guide from empty paper; drop on the ruler removes. Guides are in the
  document (undo, `<metadata data-guides="v12 h40">`), not in the export.
* **Catching** (`N`, on by default): points and moved selections catch within 6 screen pixels on the page's and other objects' edges and middles and on
  guides (shown guides only). Comes on top of the grid.

## .ai and .pdf files (2026-12-25)
* Open (and Files' Edit on `.ai`) imports the FIRST page: `%PDF` -> `pdftocairo -svg`, `%!PS` (old Illustrator) -> `gs -dSAFER` to a PDF first (`client/wlconvert.h`, the child is waited for, 60 s at most).
  `a->imported`: the file is never written over, Save asks for `NAME.svg`; the page is white.
* The SVG reader learnt for this: `<use>` / `<symbol>` (the letters of one line become one shape), `clip-path` (filled shapes are cut with vecbool; lines and pictures sticking out stay whole and are counted),
  gradients with hundreds of stops (thinned to VD_STOPS). `mask` is counted, not applied.
* Tried only with files made by gs, never with one from Illustrator. Text arrives as outlines; layers are not kept.
