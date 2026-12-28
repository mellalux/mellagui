# The weather (mellagui-weather) and its desktop card

Part of the project instructions (see CLAUDE.md). "above" / "below" may point into another file of this folder: search `docs/claude/`.

* **What it is** (2026-12-11): `client/mellagui-weather.c` (the window), `client/weather.[ch]` (fetching, the cache, the parsers, the icons; shared with the card),
  the card `mellagui-gadget weather` (`G_WEATHER` in `client/mellagui-gadget.c`). Launcher button *Weather*, icon `weather` (`LM_DOCKICON_WEATHER`: a sun
  half behind a cloud; theme colour `icon-weather`). UI text in English.
* **Sources** (the Estonian Weather Service, www.ilmateenistus.ee, no key; `weather.h` lists them): `ilma_andmed/xml/observations.php` (every station's
  last measurement: the nearest station **with a temperature** is the place's, and the nearest one within 60 km that says the weather in words gives
  the words), `forecast.php?lang=eng` (four days, night and day, min .. max and the forecaster's English text), `hoiatus.php` (warnings by area, in
  English; `sea` = an area whose name says gulf / sea / lake / bay / strait / Moonsund ...: land warnings first), and the service's own page's
  `wp-content/themes/ilm2020/meteogram.php?coordinates=LAT;LON` (hour by hour for ~75 hours at ANY place in Estonia, English words of the weather,
  and `warningsByDate` = the warning level of each day at that place, a JSON string inside the JSON). A place outside Estonia gets `{"error":...}`:
  no hours (`hours_failed`; asked again only every 6 hours), the rest still shows. The meteogram's times are Estonian local time, taken as the
  computer's (`mktime`): a computer in another time zone would shift the hours.
* **Fetching and the cache**: `wx_tick` (never waits) starts `curl -s -f -L --compressed -A MellaGUI-weather/1.0 -o FILE.part -- URL` children and renames
  the file when curl ends well; `$XDG_CACHE_HOME/mellagui/weather/`: `observations.xml` (fresh 10 min), `hours-LAT-LON.json` (30), `forecast.xml` (60),
  `warnings.xml` (15); a failed fetch waits 5 minutes. **A file whose mtime changed is read again**, whoever fetched it: the window and the card share
  the cache. `now.txt` there is a summary for other programs (`place= time= temp= phen= icon= strength= wind= gust= warn=`), written after every change; the Matrix screensaver's room reads it (`--weather auto`, docs/claude/matrix-room.md).
  `wx_fetch_poll` also accepts a finished curl whose status is lost because the program ignores SIGCHLD (`ECHILD`: the file says it); the card
  sets `SIGCHLD` to `SIG_DFL` for the weather kind anyway (the other kinds keep `SIG_IGN`).
* **The place** (`wx_place_load`): `weather.conf` in the config folder (`place =`, `lat =`, `lon =`; written by the place card), else `sun_place()` of
  `src/smartsun.h` (`$MELLAGUI_SMART_PLACE`, `smart-place.conf`, the time zone's city), else the middle of Tallinn.
* **The window**: a rail (`wlrail.h`) *Now* (N / 1), *Four days* (D / 2), *Rain radar* (R / 3), *Warnings* (W / 4), *Place* (P), *Card on the desktop* (C),
  *Fetch again* (F5, Ctrl+R), *Help* (F1, three `wlhelp.h` pages); a status line (place, station and its distance, when fetched, "Fetching...").
  - *Now*: a warnings strip at the top when there is a land warning or a level for today at the place (yellow / orange / red; a click opens
    *Warnings*), the big icon and temperature (the station's when it is within 25 km, else the forecast hour's), the words, "Feels like" (Environment
    Canada wind chill, only <= 10 C and wind > 1.3 m/s), details (wind + gusts + compass, humidity, pressure, visibility, last hour's precipitation,
    sunrise / sunset from `sun_events`, water temperature when the station has one); the hours card (`COL_W` 48 px a column: hour, icon (moon after
    sunset), a temperature curve (blue below 0, orange, red from 25), precipitation bars in mm, a wind arrow pointing where it blows + m/s, a line and the
    weekday at midnight; Left / Right / the wheel scroll 3 hours; a scroll bar lying down (`wlsbar_h_*`, `a->hsb`) under the hours when they do not all
    fit, the card 16 px taller then); the four days small at the bottom when there is room.
  - *Four days*: per day a heading (with the place's warning level as a pill) and two cards, night and day: icon, min .. max, the words, the text wrapped.
    Up / Down / PageUp / PageDown / the wheel scroll; a scroll bar (`wlsbar`, `page_sbar`) at the window's right edge when the page is longer than the
    window (the cards end `wlsbar_w()` earlier then); the same for *Warnings*.
  - *Warnings*: the place's levels by day, then a card per warning (area, "issued ...", the text), land (yellow bar) before "At sea and on the lakes" (blue bar).
  - *Rain radar*: the service's composite (WMS layer `ilm:cmp_cap` of `ilmgs.envir.ee/geoserver/ilm/wms`, a picture every 5 minutes; the newest time is
    the `default=` of the layer's time `Extent` in GetCapabilities, read every 5 minutes) at 10 minute steps for two hours (`RADAR_FRAMES` 12, newest
    fetched first, one fetch at a time, files `radar-YYYYMMDDHHMM.png`, older than 3 hours deleted), 768 x 653 for the box the service uses in L-EST97
    (EPSG:3301). The map under it is made of three WMS pictures of the same box (kept 30 days): the land (`baasandmed:ehak_maakond`, default style:
    filled counties, islands included) cream on a light blue sea, the counties' borders (style `piirid_tume`), and grey where the radars do not reach
    (`ilm:ilm_alus_radar`). The place is a red dot: latitude / longitude projected to L-EST97 by `lest97()` (Lambert conformal conic 2SP, GRS80;
    the selftest checks the origin and Tallinn). Plays at 450 ms a picture, holds the newest 1.6 s; Space / a click on the map plays or stops,
    Left / Right step; a strip of ticks under the map shows which pictures are there. Only the radar view fetches pictures.
  - *Place* card: "Where the computer's clock is (the time zone)" (deletes weather.conf) and the stations of the observations by name with their
    distance; typing filters (substring, any case), Up / Down / Enter, the wheel, a click; a scroll bar (`place_sbar`) right of the rows when they do
    not fit (the rows end `wlsbar_w()` earlier then).
  - *Card*: writes `gadgets/weather.conf` (`$MELLAGUI_GADGET_DIR` or the config folder's; `command = mellagui-gadget weather`, `autostart = yes`,
    `size = 270x190`, see `docs/GADGETS.md`) and starts the card now (the compositor reads the folder only when it starts; `mellagui-gadget` beside the
    program, else from PATH); pressed again it deletes the file and SIGTERMs the card. Whether a card runs = the pid in `card.pid` of the weather cache (the card
    writes it when it starts and deletes it when it ends) is alive and its command line is `mellagui-gadget weather` (looked for every 3 s; the rail
    button is lit). Not "any process of this user called so": a card of another session of the same user (a headless test beside the real desktop)
    must not count.
* **The card** (`mellagui-gadget weather`, app id `mellagui.gadget.weather`, 270 x 190, min 200 x 110, zoom like the other cards): title *Weather* and the
  place at the right, the icon, the temperature, the words, the wind; every second hour for as many columns as fit (40 px); a warning pill at the bottom
  (the first land warning, else the place's level). A double click on the body opens `mellagui-weather`; a drag on the body carries the card. It looks
  at the cache every 2 s (fetches what is stale itself) and not at all while the monitors sleep.
* **Icons** (`wx_draw_icon`, drawn with round fills and `wlrail_line`): `wx_icon_of` maps the service's English words: thunder, hail, glaze,
  blizzard / snowstorm / blowing / drifting snow, sleet, snow shower, snow, shower, rain / drizzle, fog / mist / haze, "clear spells" / variable =
  partly, few clouds, overcast / cloud, clear; light / moderate / heavy (storm) = 1 / 2 / 3 drops or flakes. Night (`wx_is_night`, the sun's times
  at the place) puts a moon where the sun would be.
* **Environment**: `$MELLAGUI_WEATHER_CURL` (curl's stand-in), `$MELLAGUI_WEATHER_URL` (instead of https://www.ilmateenistus.ee),
  `$MELLAGUI_WEATHER_RADAR_URL`, `$MELLAGUI_WEATHER_MAP_URL` (the two WMS servers), `$MELLAGUI_WEATHER_DUMP` (the state after every paint: `state view=
  place= temp= phen= station= hours= days= warnings= stations= busy= card=`, `radar frames= ready= cur= playing= base= latest=`, `warn SEA AREA`,
  `prow X Y K NAME` of the place card, `btn I X Y` of the rail, `sbar page|places N VIS TOP X Y H ON` (the page's bar in pixels, the place card's in
  rows), `sbar hours N VIS TOP X Y W ON` (in hours; the track from X, W long), `card X Y W H` with the place card open).
* **Tests**: `TestWeather` (selftest; nearest station + hours + days + warnings order + now.txt; choosing a station by typing; a place outside Estonia
  asks the meteogram once; the radar's twelve pictures, the oldest two hours before the newest, Space stops; the card on and off; the hours' bar lying down turns to the next hours; 14 warnings make a page with a bar whose track turns a page, the days fit without one, 34 stations scroll in the place card) with
  `tests/fakes/weather-curl` (copies fixture files by URL, logs the URLs; `meteogram-LAT.json` per latitude, "Query failed" outside 57.3 .. 59.9).
* **Checked against the real service** (2026-12-11, headless with the real network): 154 stations, 4 days, 75 hours, 6 sea warnings, 12 radar
  pictures; the radar map's land, islands and the Tallinn dot line up. **Not tried**: on the real screen; a red or orange warning on land (none
  that day); summer (sun icons, UV); the card started by the compositor from `gadgets/weather.conf` after a restart.
* **Not done** (ideas from the plan): the panel showing the temperature; other programs reading `now.txt` besides the Matrix room (CCTV's snow false alarms, the smart home's blinds).
