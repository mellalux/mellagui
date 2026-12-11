/*
 * osmtiles.h - the map of mellagui-photos: OpenStreetMap's tiles (256 x 256 PNG, Web Mercator) fetched by curl in a child, two at a time at most (the
 * tile servers' rule), with the program's name as the user agent; kept in $XDG_CACHE_HOME/mellagui/photos/tiles/Z/X/Y.png (a tile older than 30 days
 * is shown and fetched again) and the ones drawn lately in memory. The map must say "(c) OpenStreetMap contributors".
 *
 * $MELLAGUI_PHOTOS_TILES = a URL with %d %d %d for z x y instead of https://tile.openstreetmap.org/%d/%d/%d.png, or "none" (no tiles: a plain map);
 * $MELLAGUI_PHOTOS_CURL = the program to run instead of curl (tests). For the window's thread only.
 */
#ifndef LM_OSMTILES_H
#define LM_OSMTILES_H

#include <stdbool.h>
#include <stdint.h>

#define OSM_TILE 256
#define OSM_MAX_Z 18

/* The tile's 256 x 256 XRGB, or NULL (not here yet: it is fetched; osm_poll says when one came). */
const uint32_t *osm_tile(int z, int x, int y);
/* Children that ended: true when a tile came (repaint). Call it in the loop while osm_busy(). */
bool osm_poll(void);
bool osm_busy(void);
int osm_fetched(void);                  /* tiles fetched since the start (tests) */
bool osm_enabled(void);
void osm_frame(void);                   /* at the start of a paint: what is not asked for again is let go first */

/* Web Mercator at zoom z, in pixels of the whole world (256 << z wide). */
double osm_px(double lon, int z);
double osm_py(double lat, int z);
double osm_lon(double px, int z);
double osm_lat(double py, int z);

#endif
