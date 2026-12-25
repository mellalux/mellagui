#ifndef MELLAGUI_DOCKICON_H
#define MELLAGUI_DOCKICON_H

/*
 * The dock's built-in icons: a round disc in the icon's colour with a white glyph, all drawn with signed-distance shapes so they are
 * crisp at any size (the dock magnifies them). Pure arithmetic, no state; render.c asks for one pixel at a time.
 */

#include <stdint.h>

enum lm_dockicon {
    LM_DOCKICON_GENERIC,        /* four rounded squares: "an application" */
    LM_DOCKICON_TERMINAL,
    LM_DOCKICON_CALCULATOR,
    LM_DOCKICON_FILES,
    LM_DOCKICON_EDITOR,
    LM_DOCKICON_IMAGES,
    LM_DOCKICON_SETTINGS,
    LM_DOCKICON_CODE,
    LM_DOCKICON_WEB,
    LM_DOCKICON_RUN,
    LM_DOCKICON_LAUNCHER,       /* a grid of nine dots: opens the launcher dialog */
    LM_DOCKICON_CAMERA,         /* the webcam viewer */
    LM_DOCKICON_RECORD,         /* the screen recorder: a record symbol (ring with a dot) */
    LM_DOCKICON_MONITOR,        /* the process manager: a screen with bars */
    LM_DOCKICON_OVERVIEW,       /* four window frames: opens the desktop overview (Super+W) */
    LM_DOCKICON_KEYBOARD,       /* the shortcut list */
    LM_DOCKICON_BELL,           /* the notification history */
    LM_DOCKICON_BLUETOOTH,      /* the Bluetooth rune */
    LM_DOCKICON_SHOT,           /* the screenshot tool: viewfinder corners */
    LM_DOCKICON_DISK,           /* the disk usage tool: a pie with a slice pulled out */
    LM_DOCKICON_TIMER,          /* the timer: a stopwatch */
    LM_DOCKICON_NOTE,           /* the sticky notes: a sheet with lines */
    LM_DOCKICON_HOME,           /* the smart home program: a house */
    LM_DOCKICON_ARCHIVE,        /* the archiver: a box with a lid and a slot */
    LM_DOCKICON_PAINT,          /* the picture editor: a painter's palette */
    LM_DOCKICON_CARDS,          /* the solitaire game: a playing card with a diamond */
    LM_DOCKICON_DISPLAY,        /* the monitor settings: a screen on a stand with a sun in it (brightness) */
    LM_DOCKICON_BLOCKS,         /* the tetris game: four blocks in a T */
    LM_DOCKICON_CHESS,          /* the chess game: a pawn */
    LM_DOCKICON_CUBE,           /* the blocks game: a cube seen from a corner, its three faces apart */
    LM_DOCKICON_CCTV,           /* the network cameras: a surveillance camera on its arm */
    LM_DOCKICON_SERVER,         /* the server settings: two rack units with their lights */
    LM_DOCKICON_CAT,            /* Tom, the cat: a cat's head */
    LM_DOCKICON_MAHJONG,        /* the mahjong game: a thick tile with three dots */
    LM_DOCKICON_CRATE,          /* the sokoban game: a crate with a brace */
    LM_DOCKICON_REVERSI,        /* the reversi game: a ring and a full disc */
    LM_DOCKICON_TV,             /* television and radio: a TV set with its antenna */
    LM_DOCKICON_WEATHER,        /* the weather: a sun behind a cloud */
    LM_DOCKICON_MUSIC,          /* the music player: two eighth notes joined by a beam */
    LM_DOCKICON_PHOTOS,         /* the photo album: a picture's frame with a hill and a sun, another frame behind it */
    LM_DOCKICON_DRAUGHTS,       /* the draughts game: a king from above, a disc with a groove and a crown cut out */
    LM_DOCKICON_EQUALIZER,      /* the equalizer: three vertical sliders with their knobs at different heights */
    LM_DOCKICON_SYNTH,          /* the synthesizer: a piece of a keyboard, three white keys and two black */
    LM_DOCKICON_GOMOKU,         /* the gomoku game: five stones in a row along a diagonal, two rings (the other side) beside them */
    LM_DOCKICON_STOCKS,         /* the stocks: a line that falls and rises to an arrow's head, over three bars */
    LM_DOCKICON_MAIL,           /* the mail client: an envelope, its flap a V cut into it */
    LM_DOCKICON_PAW,            /* Nine Lives, the platform game: a cat's paw print */
    LM_DOCKICON_GADGETS,        /* the Gadgets window: cards of different shapes - a tall one, a round one, a wide one */
    LM_DOCKICON_EYE,            /* the Eyes card: an eye with its iris and a glint */
    LM_DOCKICON_SPEAKER,        /* the mixer card: a loudspeaker with two waves */
    LM_DOCKICON_BOLT,           /* the electricity price card: a flash of lightning */
    LM_DOCKICON_LADDER,         /* Rooftop Tom: a ladder */
    LM_DOCKICON_MOUSE,          /* Tom's Cellar: a mouse's head, two round ears */
    LM_DOCKICON_SCANNER,        /* the scanning program: a flatbed with its lid open */
    LM_DOCKICON_COUNT
};

/* Name of a built-in icon as written in mellagui.conf ("terminal", "calculator" ...), NULL when kind is out of range. */
const char *lm_dockicon_name(int kind);
/* Coverage (0..1) of the icon's shape at (dx, dy) from its centre, R = radius: a circle at [windows] button-roundness 100, a square with rounded corners
 * below (corner radius = roundness % of R). For pictures that fill their square. */
float lm_dockicon_shape_coverage(float dx, float dy, float R);
/* One pixel (premultiplied ARGB) of a plain plate (in the same shape) of colour `rgb` (0xRRGGBB) with the same shadow and top light as the built-in icons, for
 * the logos of installed programs: (dx, dy) from the centre, radius R, lift as in lm_dockicon_pixel. */
uint32_t lm_dockicon_plate_pixel(uint32_t rgb, float dx, float dy, float R, float lift);
/* The kind called `name` (case-insensitive), or -1. */
int lm_dockicon_by_name(const char *name);
/* A kind guessed from an entry's name ("Text Editor" -> editor, "Firefox" -> web ...); LM_DOCKICON_GENERIC when nothing fits. */
int lm_dockicon_guess(const char *entry_name);

/* The icon's pixel at (dx, dy) from its centre, for a disc of radius R (all in pixels, fractional is fine): premultiplied ARGB,
 * 0 outside. The disc has a soft shadow beyond its edge (up to about R * 0.3, shifted down) and a light-to-dark shading; `lift` (0..1)
 * brightens the disc a little (the hovered icon). */
uint32_t lm_dockicon_pixel(int kind, float dx, float dy, float R, float lift);

#endif
