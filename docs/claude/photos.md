# The photo album (mellagui-photos)

Part of the project instructions (see CLAUDE.md). "above" / "below" may point into another file of this folder: search `docs/claude/`.

* **The photo album** (2026-12-11; `client/mellagui-photos.c` the window, `client/photothumb.[ch]` the squares and the big picture,
  `client/photofaces.[ch]` the faces and the people, `client/osmtiles.[ch]` the map's tiles; app id `mellagui.photos`; launcher button *Photos* =
  `Photos = [photos] mellagui-photos` in `DEFAULT_LAUNCHER` (after Music), icon `LM_DOCKICON_PHOTOS` = a picture's frame with a hill and a sun, another
  frame behind it (drawn at 1/1.3 and scaled up; dock guess words `mellagui-photos`, `photos`, `shotwell`, `digikam`; the older `photo` / `picture` /
  `image` still give `LM_DOCKICON_IMAGES`), palette `icon-photos` (#e0892e, the classic preset #c97a2a);
  `mellagui-photos [--size WxH] [--view photos|albums|people|places|favourites] | --selftest`; window 1120 x 760, at least 640 x 480).
* **The library**: the folders of `$XDG_CONFIG_HOME/mellagui/photos.conf` (`folder = PATH` lines, at most 16 (`MAX_FOLDERS`); `folders = none` = none on
  purpose; none written = `$XDG_PICTURES_DIR`, else `XDG_PICTURES_DIR` of `user-dirs.dirs`, else `~/Pictures`); JPEG, PNG and WebP by extension. Walked a
  little at a time between the frames like the music player's library (a stack of folders, `stat` per file; hidden folders skipped). A file is read
  (`read_photo`) only when it is new or its mtime / size changed: 256 KB of its head, `lm_exif_read_mem` (camera, DateTimeOriginal, GPS, orientation,
  the IFD1 thumbnail's place) and `header_size` (PNG IHDR, JPEG SOF, WebP VP8 / VP8L / VP8X) for the size; orientation 5..8 swaps width and height (the
  size as it is shown). `when` = the picture's own local clock written as if UTC (`timegm` of DateTimeOriginal, no time zone in EXIF), else the file's
  mtime turned into local clock the same way, `dated` 0. The cache `$XDG_CACHE_HOME/mellagui/photos/photos.tsv` (11 fields a line: path mtime size when
  dated w h gps lat lon camera) is written after a scan that changed something: a second start reads no file (`read=0`).
* **src/exif.c**: `struct lm_exif` got `thumb_at`, `thumb_len` (IFD1's JPEGInterchangeFormat / Length, checked to start with FFD8; the JPEG, PNG and WebP
  paths shift them to offsets of the file); `lm_exif_read_file` preads 256 KB first and up to 8 MB only when nothing was found. `src/jpeg.c` exports
  `lm_img_orient(img, orientation)` (the decoder's own `orient()`).
* **The squares** (`photothumb.c`, two worker threads, 700 slots (`SLOTS`), at most 96 MB): a photo's square is 256 px (`PT_SIZE`, the middle of the
  picture), kept on disk at `$XDG_CACHE_HOME/mellagui/photos/thumbs/XX/HASH.jpg` (FNV of path + mtime + size, `pt_hash`; JPEG quality 85). Order: the
  disk; else the EXIF thumbnail at once as a stand-in (`final` false: painted, but a full decode is still wanted), then `lm_img_load` of the whole file.
  The viewer's big picture (`pt_big`, 4 slots `BIGS`, fitted to the window in physical pixels) has priority over the squares; the photos before and after
  the one shown are made ahead. A square that is replaced is retired and freed at the next `pt_frame` (the paint may still hold it). `pt_made` /
  `pt_from_disk` are counted for the dump.
* **The views** (the rail: Photos 1, Albums 2, People 3, Places 4, Favourites 5; then Folders L, Read again F5; Help F1 at the bottom; a search field
  top right, Ctrl+F or `/`):
  - *Photos*: every photo, newest first, in day sections ("Today", "Yesterday", else "Monday, 15 July 2024") with their counts (`layout_days`: squares of
    `TILE` 148 px widened to fill the row, `GAP` 4, a heading `DAY_H` 42); a scroll bar (`wlsbar`) at the right; arrows, PgUp / PgDn, Home / End move the
    selection, Enter opens.
  - *Albums*: a folder with photos is an album (`ATILE` 176: the newest photo's square, the name, the count), newest album first; a click shows its photos
    as days, Esc back.
  - *People*: the groups of faces (round faces `PTILE` 116, the name or "Name...", the count of photos); the groups seen only once are not shown (`singles`
    in the dump). A click shows the person's photos with a heading: the face, the name, "N photos", *Rename...* / *Name...* (`head` in the dump).
  - *Places*: an OpenStreetMap map with the photos that have a place: round pins of the newest photo's square with the count, clustered in 64 px cells;
    the first time fitted to all pins (the largest zoom up to 16 at which they take 70 % of the view; no pins yet: Europe at zoom 4); drag, the wheel, double click, `+` /
    `-` buttons bottom right, the credit "(c) OpenStreetMap contributors" bottom right. A click on a pin shows its photos (Esc back to the map).
  - *Favourites*: the photos with a heart (`photos-favourites` in the config folder, a path a line).
  - The search filters every view: words of the file's name and folder, the camera, the date as words (2024, July, Sunday), the people's names.
* **The viewer** (a click or Enter): the photo fitted on black, a bar `TB_H` 56 at the top (back, slide show, a heart, details, open in the viewer
  (`mellagui-view`), `vbtn` in the dump), Left / Right or the sides step (80 px each side), the wheel / `+` `-` zoom 1..8 about the pointer, drag pans,
  `0` the whole picture, Space a slide show (4 s, goes round), F favourite, I details, O open in mellagui-view, Esc back. *Details* (`INFO_W` 330 px at the
  right): the date (or "the file's time"), the name, the folder, size in pixels / MP / bytes, the EXIF lines (`lm_exif_lines` less Taken / Place / Size),
  the place with *Show on the map* (the map at zoom 15 on it), the people in it ("Ann, Bob and somebody"); its own scroll bar and the wheel (it fits a
  480 px window at the program's 16 px text: the bar is a safety net, `sbar info` in the dump); with details open the faces get boxes with their names.
  Right click on a photo (grid or viewer): Open, Add to / Take out of the favourites, Open in the viewer (`mellagui-view`), Show the folder
  (`mellagui-files`), Show on the map (with a place); on a person: Open, Name...; on an album: Open, Show the folder.
* **The faces** (`photofaces.c`, one thread; on when the models of `client/faceid.h` are there (`faceid_installed`), `MELLAGUI_PHOTOS_FACES=no` turns it
  off): each photo once, the newest first: `lm_img_load`, its square stored too (`pt_store`), fitted to 1600 px (`LOOK_SIDE`), YuNet finds faces (at least
  24 px, at most 12 `PF_MAX`), SFace makes each one's print; a 128 px cut (`PF_CROP`) of every face is kept at `photos/faces/XX/HASH-N.jpg`. Appended to
  `photos/faces.tsv` (`path mtime size n` then per face `x,y,w,h,score,base64 print`; `n` -1 = could not be read): a restart does not look again.
  *Grouping* (`pf_group`): faces in the order of their score, each joins the most alike group whose normalized average is at least `PF_SAME` 0.42 alike
  (faceid's own 0.363 for the cameras joins different people), else starts a group; one more pass moves a face to a group that is 0.02 better. Groups are
  numbered by size. *Names* (`photos-people.tsv` in the config folder: `name\tbase64 average`): naming a group stores its average; at the next grouping
  a group takes the name whose print is the most alike above `PF_SAME`; naming removes the old names close to this group first, so a rename sticks; the
  same name twice joins two groups into one person. The people of the network cameras (`cctv_people_load` of `cctv.conf`'s folder, `client/cctvpeople.h`)
  name a group by majority vote when nobody named it here (`cam` in the dump).
* **The map's tiles** (`osmtiles.c`): `https://tile.openstreetmap.org/z/x/y.png` by `curl` children, at most 2 at a time (`FETCHES`, OSM's tile policy),
  user agent `MellaGUI-Photos/1.0`; kept at `$XDG_CACHE_HOME/mellagui/photos/tiles/z/x/y.png` and fetched again after 30 days (`FRESH_DAYS`), 160 decoded
  in memory (`KEEP`); a tile not there yet is a plain square with grid lines meanwhile. `MELLAGUI_PHOTOS_TILES` = another URL template (`%d/%d/%d`) or
  `none` (a plain grid, no network); `MELLAGUI_PHOTOS_CURL` = another curl.
* **Cards** (each a window of its own, `wlcard`): *Photo folders* (the list with an x to remove, its own scroll bar and wheel when the folders do not
  fit; *Add...* opens the `wlpicker` card *Add a photo folder*; a change reads the folders again), *Who is this?* (the name), the help (`wlhelp`, three
  pages: Photos, Keys, Faces and the map).
* **The dump** (`MELLAGUI_PHOTOS_DUMP`, after every paint): `state view= prompt= photos= albums= people= faces= seen= left= scanning= files= read= rows=
  sel= album= person= place= viewing= info= slide= zoom= made= disk= tiles= models= singles= filter=`; `photo I NAME\tYYYY-mm-dd HH:MM:SS\tdated\tw\th\tgps
  \tlat\tlon\tfav\tfaces (-1 not looked at)\tcamera` in the library's order; `album I NAME\tN`; `person I NAME\tN\tphotos\tcam`; in the viewer `viewer NAME`,
  `vbtn back|slide|fav|info|open|next|prev|map X Y`, `sbar info N VIS TOP X Y H ON`; on the map `map Z CX CY`, `pin K X Y N`, `zoom X YIN YOUT`; in a grid
  `row K X Y NAME` (the ones on screen), `day FIRST N TEXT`, `head X Y`; always `folder PATH`, `btn I X Y`; with a card `card X Y W H`, `fdel K X Y`,
  `sbar folders ...`, `cbtn K X Y`, `field TEXT`, the picker's `clist` / `crow`; `msg TEXT`.
* **Tests**: `TestPhotos` (selftest: orientation, the square cut, EXIF time, the Tallinn tile at z10 (582, 300), grouping, base64 both ways, PNG size; the
  library from ffmpeg-made pictures with EXIF blocks written by the test (`exif()`: IFD0, Exif, GPS, IFD1 thumbnail): day sections, the newest first,
  a phone's picture held on its side, a PNG by its file time, albums, squares on disk, a second start reads nothing and makes nothing; the viewer steps,
  F makes a favourite (the file), details' Show on the map, the favourites view, the search by camera and by year; the folders card's scroll bar in a
  480 px window; the map with a fake curl (each tile fetched once, two pins 2 + 1, a pin's photos); the faces with the real models and OpenCV's
  `lena.jpg` / `messi5.jpg` from `/var/www/html/opencv/opencv-4.x.zip`, skipped when either is missing: Lena and her mirror image are one person, Messi
  alone is not shown, naming writes `photos-people.tsv` and the search finds her two photos). All six also pass with an ASan + UBSan build (the threads
  included).
* **Checked by hand** (2026-12-11, headless): real OpenStreetMap tiles of Estonia with the pins on Tallinn and Tartu (20 tiles fetched and cached); the
  viewer and the details; the faces with the user's own models. **Not tried**: the real screen; a big real photo library (thousands of photos, the
  memory cap); HEIC (not read: no decoder); faces of real family photos and how often `PF_SAME` mixes two people; the network cameras' people naming a
  group.
* **Not done**: photos of a network drive (SMB) straight from the server; editing (rotate, crop); a slide show with music; dates of videos.
