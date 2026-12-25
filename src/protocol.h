#ifndef MELLAGUI_PROTOCOL_H
#define MELLAGUI_PROTOCOL_H

/*
 * Hand-written interface descriptors for every supported Wayland interface,
 * plus opcode and enum constants. Owner: protocol.c (descriptor tables only;
 * no dependency on server.c so clients can link it too).
 *
 * protocol.c MUST define every `extern const struct lm_interface` below with
 * message tables exactly matching the signature comments in the opcode
 * enums. All modules use the opcode names here, never raw numbers.
 *
 * Naming: LM_<INTERFACE>_REQ_<NAME> (client->server request opcodes),
 *         LM_<INTERFACE>_EVT_<NAME> (server->client event opcodes),
 *         LM_<INTERFACE>_ERR_<NAME> / LM_<ENUM>_<NAME> (protocol enum values).
 * The trailing comments give the wire signature and the `since` version
 * when > 1. '?' = nullable.
 *
 * ---------------------------------------------------------------------------
 * RESOURCE DATA CONTRACT: what struct->data points to, per interface
 * (the struct is defined in the named header; the *only* module allowed to
 * create such resources is the owner)
 *   wl_display, wl_registry, wl_callback .... server.c internal
 *   wl_compositor / wl_subcompositor ....... surface.c (global data only)
 *   wl_surface ............................. struct lm_surface   (surface.h)
 *   wl_region .............................. surface.c internal
 *   wl_subsurface .......................... surface.c internal
 *   wl_shm / wl_shm_pool ................... shm.c internal
 *   wl_buffer .............................. struct lm_buffer    (shm.h)
 *   wl_output .............................. struct lm_output    (backend.h);
 *                                            NULL after the output is removed
 *   wl_seat, wl_pointer, wl_keyboard,
 *   wl_touch, wl_data_* .................... seat.c internal
 *   xdg_*, zxdg_* .......................... xdg.c internal
 * A typed 'o' request argument is resolved by the server to a
 * struct lm_resource * whose iface was verified to equal the one in the
 * message's `types[]`; handlers may then trust res->data's type per this table.
 * ---------------------------------------------------------------------------
 */

#include <stdint.h>
#include "wire.h"

struct lm_interface;

struct lm_message {
    const char *name;
    const char *signature;                 /* see wire.h */
    uint32_t since;                        /* interface version that introduced it */
    /*
     * One entry per argument (letters only, '?' not counted): the interface
     * expected for 'o'/'n' args, NULL for every other arg and for untyped
     * object args. May itself be NULL when no argument needs a type.
     */
    const struct lm_interface *const *types;
};

struct lm_interface {
    const char *name;
    uint32_t version;                      /* highest version we implement */
    int n_requests;
    const struct lm_message *requests;     /* indexed by opcode */
    int n_events;
    const struct lm_message *events;
};

/* ---- interfaces ------------------------------------------------------------ */

extern const struct lm_interface lm_wl_display_interface;
extern const struct lm_interface lm_wl_registry_interface;
extern const struct lm_interface lm_wl_callback_interface;
extern const struct lm_interface lm_wl_compositor_interface;
extern const struct lm_interface lm_wl_shm_pool_interface;
extern const struct lm_interface lm_wl_shm_interface;
extern const struct lm_interface lm_wl_buffer_interface;
extern const struct lm_interface lm_wl_data_offer_interface;
extern const struct lm_interface lm_wl_data_source_interface;
extern const struct lm_interface lm_wl_data_device_interface;
extern const struct lm_interface lm_wl_data_device_manager_interface;
extern const struct lm_interface lm_wl_surface_interface;
extern const struct lm_interface lm_wl_seat_interface;
extern const struct lm_interface lm_wl_pointer_interface;
extern const struct lm_interface lm_wl_keyboard_interface;
extern const struct lm_interface lm_wl_touch_interface;
extern const struct lm_interface lm_wl_output_interface;
extern const struct lm_interface lm_wl_region_interface;
extern const struct lm_interface lm_wl_subcompositor_interface;
extern const struct lm_interface lm_wl_subsurface_interface;
extern const struct lm_interface lm_xdg_wm_base_interface;
extern const struct lm_interface lm_xdg_positioner_interface;
extern const struct lm_interface lm_xdg_surface_interface;
extern const struct lm_interface lm_xdg_toplevel_interface;
extern const struct lm_interface lm_xdg_popup_interface;
extern const struct lm_interface lm_zxdg_decoration_manager_v1_interface;
extern const struct lm_interface lm_zxdg_toplevel_decoration_v1_interface;
extern const struct lm_interface lm_zwp_idle_inhibit_manager_v1_interface;   /* idleinhibit.c */
extern const struct lm_interface lm_zwp_idle_inhibitor_v1_interface;
extern const struct lm_interface lm_zxdg_output_manager_v1_interface;  /* output.c */
extern const struct lm_interface lm_zxdg_output_v1_interface;
extern const struct lm_interface lm_xdg_activation_v1_interface;       /* activation.c */
extern const struct lm_interface lm_xdg_activation_token_v1_interface;
extern const struct lm_interface lm_zwlr_screencopy_manager_v1_interface;   /* screencopy.c */
extern const struct lm_interface lm_zwlr_screencopy_frame_v1_interface;
extern const struct lm_interface lm_zwp_relative_pointer_manager_v1_interface;   /* pointerconstraints.c */
extern const struct lm_interface lm_zwp_relative_pointer_v1_interface;
extern const struct lm_interface lm_zwp_pointer_constraints_v1_interface;
extern const struct lm_interface lm_zwp_locked_pointer_v1_interface;
extern const struct lm_interface lm_zwp_confined_pointer_v1_interface;
extern const struct lm_interface lm_zwp_linux_dmabuf_v1_interface;     /* dmabuf.c */
extern const struct lm_interface lm_zwp_linux_buffer_params_v1_interface;
extern const struct lm_interface lm_zwp_linux_dmabuf_feedback_v1_interface;
extern const struct lm_interface lm_mellagui_settings_v1_interface;     /* MellaGUI private: settings.c */
extern const struct lm_interface lm_mellagui_capture_v1_interface;      /* MellaGUI private: capture.c */
extern const struct lm_interface lm_mellagui_menu_v1_interface;         /* MellaGUI private: menu.c */
extern const struct lm_interface lm_mellagui_tray_v1_interface;         /* MellaGUI private: tray.c */
extern const struct lm_interface lm_mellagui_tray_item_v1_interface;

/*
 * ---- COPY-PASTE LIST OF ADVERTISED GLOBALS (interface, version) -------------
 *   wl_compositor                 4    created by surface.c
 *   wl_subcompositor              1    surface.c
 *   wl_shm                        1    shm.c      (formats ARGB8888, XRGB8888)
 *   wl_output                     3    output.c   (one per output)
 *   wl_seat                       5    seat.c
 *   wl_data_device_manager        3    seat.c
 *   xdg_wm_base                   3    xdg.c
 *   zxdg_decoration_manager_v1    1    xdg.c      (always answers server_side)
 *   zwp_linux_dmabuf_v1           4    dmabuf.c   (linear ARGB8888 / XRGB8888 only; the pixels are read with mmap)
 *   zwp_idle_inhibit_manager_v1   1    idleinhibit.c (a visible surface keeps the screensaver and the auto lock away)
 *   zxdg_output_manager_v1        3    output.c   (logical position / size, name, description; wl_output.done ends an update from version 3)
 *   xdg_activation_v1             1    activation.c (a token from a program with a recent input serial lets another program's window come forward)
 *   zwlr_screencopy_manager_v1    3    screencopy.c (grim, OBS: an output or a part of it into a wl_shm buffer; no dmabuf)
 *   zwp_relative_pointer_manager_v1 1  pointerconstraints.c
 *   zwp_pointer_constraints_v1    1    pointerconstraints.c (lock / confine the pointer to a surface)
 *   mellagui_settings_v1             1    settings.c (MellaGUI private: read/change the user settings)
 *   mellagui_capture_v1              1    capture.c  (MellaGUI private: the screen into a wl_shm buffer, for mellagui-record)
 *   mellagui_tray_v1                 3    tray.c     (MellaGUI private: icons / buttons of programs in the top bar)
 *   mellagui_menu_v1                 1    menu.c     (MellaGUI private: a menu at the pointer, e.g. the actions of a text field)
 */
#define LM_WL_COMPOSITOR_VERSION            4
#define LM_WL_SUBCOMPOSITOR_VERSION         1
#define LM_WL_SHM_VERSION                   1
#define LM_WL_OUTPUT_VERSION                3
#define LM_WL_SEAT_VERSION                  5
#define LM_WL_DATA_DEVICE_MANAGER_VERSION   3
#define LM_XDG_WM_BASE_VERSION              3
#define LM_ZXDG_DECORATION_MANAGER_V1_VERSION 1
#define LM_ZWP_LINUX_DMABUF_V1_VERSION      4
#define LM_ZWP_IDLE_INHIBIT_MANAGER_V1_VERSION 1
#define LM_ZXDG_OUTPUT_MANAGER_V1_VERSION   3
#define LM_XDG_ACTIVATION_V1_VERSION        1
#define LM_ZWLR_SCREENCOPY_MANAGER_V1_VERSION 3
#define LM_ZWP_RELATIVE_POINTER_MANAGER_V1_VERSION 1
#define LM_ZWP_POINTER_CONSTRAINTS_V1_VERSION 1
#define LM_MELLAGUI_SETTINGS_V1_VERSION        1
#define LM_MELLAGUI_CAPTURE_V1_VERSION         1
#define LM_MELLAGUI_TRAY_V1_VERSION            5
#define LM_MELLAGUI_MENU_V1_VERSION            9

/* ---- wl_display (version 1) ------------------------------------------------- */
enum {
    LM_WL_DISPLAY_REQ_SYNC = 0,         /* "n"  callback:new_id(wl_callback) */
    LM_WL_DISPLAY_REQ_GET_REGISTRY = 1, /* "n"  registry:new_id(wl_registry) */
    LM_WL_DISPLAY_EVT_ERROR = 0,        /* "ous" object_id, code, message */
    LM_WL_DISPLAY_EVT_DELETE_ID = 1,    /* "u" */
};
enum {
    LM_WL_DISPLAY_ERR_INVALID_OBJECT = 0,
    LM_WL_DISPLAY_ERR_INVALID_METHOD = 1,
    LM_WL_DISPLAY_ERR_NO_MEMORY = 2,
    LM_WL_DISPLAY_ERR_IMPLEMENTATION = 3,
};

/* ---- wl_registry ------------------------------------------------------------- */
enum {
    LM_WL_REGISTRY_REQ_BIND = 0,        /* "usun" name, interface, version, id (see wire.h) */
    LM_WL_REGISTRY_EVT_GLOBAL = 0,      /* "usu" name, interface, version */
    LM_WL_REGISTRY_EVT_GLOBAL_REMOVE = 1, /* "u" */
};

/* ---- wl_callback --------------------------------------------------------------- */
enum {
    LM_WL_CALLBACK_EVT_DONE = 0,        /* "u" callback_data */
};

/* ---- wl_compositor (v4) -------------------------------------------------------- */
enum {
    LM_WL_COMPOSITOR_REQ_CREATE_SURFACE = 0, /* "n" id(wl_surface) */
    LM_WL_COMPOSITOR_REQ_CREATE_REGION = 1,  /* "n" id(wl_region) */
};

/* ---- wl_shm_pool --------------------------------------------------------------- */
enum {
    LM_WL_SHM_POOL_REQ_CREATE_BUFFER = 0, /* "niiiiu" id(wl_buffer), offset, width, height, stride, format */
    LM_WL_SHM_POOL_REQ_DESTROY = 1,       /* "" */
    LM_WL_SHM_POOL_REQ_RESIZE = 2,        /* "i" size */
};

/* ---- wl_shm (v1) --------------------------------------------------------------- */
enum {
    LM_WL_SHM_REQ_CREATE_POOL = 0,      /* "nhi" id(wl_shm_pool), fd, size */
    LM_WL_SHM_EVT_FORMAT = 0,           /* "u" */
};
enum {
    LM_WL_SHM_ERR_INVALID_FORMAT = 0,
    LM_WL_SHM_ERR_INVALID_STRIDE = 1,
    LM_WL_SHM_ERR_INVALID_FD = 2,
};
enum {
    LM_WL_SHM_FORMAT_ARGB8888 = 0,
    LM_WL_SHM_FORMAT_XRGB8888 = 1,
};

/* ---- wl_buffer ----------------------------------------------------------------- */
enum {
    LM_WL_BUFFER_REQ_DESTROY = 0,       /* "" */
    LM_WL_BUFFER_EVT_RELEASE = 0,       /* "" */
};

/* ---- wl_data_offer (v3) -------------------------------------------------------- */
enum {
    LM_WL_DATA_OFFER_REQ_ACCEPT = 0,      /* "u?s" serial, mime_type */
    LM_WL_DATA_OFFER_REQ_RECEIVE = 1,     /* "sh" mime_type, fd */
    LM_WL_DATA_OFFER_REQ_DESTROY = 2,     /* "" */
    LM_WL_DATA_OFFER_REQ_FINISH = 3,      /* "" since 3 */
    LM_WL_DATA_OFFER_REQ_SET_ACTIONS = 4, /* "uu" dnd_actions, preferred_action; since 3 */
    LM_WL_DATA_OFFER_EVT_OFFER = 0,       /* "s" mime_type */
    LM_WL_DATA_OFFER_EVT_SOURCE_ACTIONS = 1, /* "u" since 3 */
    LM_WL_DATA_OFFER_EVT_ACTION = 2,      /* "u" since 3 */
};

/* ---- wl_data_source (v3) ------------------------------------------------------- */
enum {
    LM_WL_DATA_SOURCE_REQ_OFFER = 0,      /* "s" mime_type */
    LM_WL_DATA_SOURCE_REQ_DESTROY = 1,    /* "" */
    LM_WL_DATA_SOURCE_REQ_SET_ACTIONS = 2, /* "u" since 3 */
    LM_WL_DATA_SOURCE_EVT_TARGET = 0,     /* "?s" */
    LM_WL_DATA_SOURCE_EVT_SEND = 1,       /* "sh" mime_type, fd */
    LM_WL_DATA_SOURCE_EVT_CANCELLED = 2,  /* "" */
    LM_WL_DATA_SOURCE_EVT_DND_DROP_PERFORMED = 3, /* "" since 3 */
    LM_WL_DATA_SOURCE_EVT_DND_FINISHED = 4,       /* "" since 3 */
    LM_WL_DATA_SOURCE_EVT_ACTION = 5,     /* "u" since 3 */
};

/* ---- wl_data_device (v3) ------------------------------------------------------- */
enum {
    LM_WL_DATA_DEVICE_REQ_START_DRAG = 0,    /* "?oo?ou" source, origin, icon, serial */
    LM_WL_DATA_DEVICE_REQ_SET_SELECTION = 1, /* "?ou" source, serial */
    LM_WL_DATA_DEVICE_REQ_RELEASE = 2,       /* "" since 2 */
    LM_WL_DATA_DEVICE_EVT_DATA_OFFER = 0,    /* "n" id(wl_data_offer) */
    LM_WL_DATA_DEVICE_EVT_ENTER = 1,         /* "uoff?o" serial, surface, x, y, id */
    LM_WL_DATA_DEVICE_EVT_LEAVE = 2,         /* "" */
    LM_WL_DATA_DEVICE_EVT_MOTION = 3,        /* "uff" time, x, y */
    LM_WL_DATA_DEVICE_EVT_DROP = 4,          /* "" */
    LM_WL_DATA_DEVICE_EVT_SELECTION = 5,     /* "?o" id */
};
enum { LM_WL_DATA_DEVICE_ERR_ROLE = 0 };
enum {
    LM_WL_DATA_OFFER_ERR_INVALID_FINISH = 0,
    LM_WL_DATA_OFFER_ERR_INVALID_ACTION_MASK = 1,
    LM_WL_DATA_OFFER_ERR_INVALID_ACTION = 2,
    LM_WL_DATA_OFFER_ERR_INVALID_OFFER = 3,
};
enum {
    LM_WL_DATA_SOURCE_ERR_INVALID_ACTION_MASK = 0,
    LM_WL_DATA_SOURCE_ERR_INVALID_SOURCE = 1,
};
enum {
    LM_DND_ACTION_NONE = 0,
    LM_DND_ACTION_COPY = 1,
    LM_DND_ACTION_MOVE = 2,
    LM_DND_ACTION_ASK = 4,
};

/* ---- wl_data_device_manager (v3) ----------------------------------------------- */
enum {
    LM_WL_DATA_DEVICE_MANAGER_REQ_CREATE_DATA_SOURCE = 0, /* "n" */
    LM_WL_DATA_DEVICE_MANAGER_REQ_GET_DATA_DEVICE = 1,    /* "no" id, seat(wl_seat) */
};

/* ---- wl_surface (v4) ----------------------------------------------------------- */
enum {
    LM_WL_SURFACE_REQ_DESTROY = 0,            /* "" */
    LM_WL_SURFACE_REQ_ATTACH = 1,             /* "?oii" buffer(wl_buffer), x, y */
    LM_WL_SURFACE_REQ_DAMAGE = 2,             /* "iiii" */
    LM_WL_SURFACE_REQ_FRAME = 3,              /* "n" callback(wl_callback) */
    LM_WL_SURFACE_REQ_SET_OPAQUE_REGION = 4,  /* "?o" region(wl_region) */
    LM_WL_SURFACE_REQ_SET_INPUT_REGION = 5,   /* "?o" region(wl_region) */
    LM_WL_SURFACE_REQ_COMMIT = 6,             /* "" */
    LM_WL_SURFACE_REQ_SET_BUFFER_TRANSFORM = 7, /* "i" since 2 */
    LM_WL_SURFACE_REQ_SET_BUFFER_SCALE = 8,   /* "i" since 3 */
    LM_WL_SURFACE_REQ_DAMAGE_BUFFER = 9,      /* "iiii" since 4 */
    LM_WL_SURFACE_EVT_ENTER = 0,              /* "o" output(wl_output) */
    LM_WL_SURFACE_EVT_LEAVE = 1,              /* "o" */
};
enum {
    LM_WL_SURFACE_ERR_INVALID_SCALE = 0,
    LM_WL_SURFACE_ERR_INVALID_TRANSFORM = 1,
    LM_WL_SURFACE_ERR_INVALID_SIZE = 2,
    LM_WL_SURFACE_ERR_INVALID_OFFSET = 3,
};

/* ---- wl_seat (v5) -------------------------------------------------------------- */
enum {
    LM_WL_SEAT_REQ_GET_POINTER = 0,    /* "n" */
    LM_WL_SEAT_REQ_GET_KEYBOARD = 1,   /* "n" */
    LM_WL_SEAT_REQ_GET_TOUCH = 2,      /* "n" */
    LM_WL_SEAT_REQ_RELEASE = 3,        /* "" since 5 */
    LM_WL_SEAT_EVT_CAPABILITIES = 0,   /* "u" */
    LM_WL_SEAT_EVT_NAME = 1,           /* "s" since 2 */
};
enum {
    LM_SEAT_CAP_POINTER = 1,
    LM_SEAT_CAP_KEYBOARD = 2,
    LM_SEAT_CAP_TOUCH = 4,
};

/* ---- wl_pointer (v5) ----------------------------------------------------------- */
enum {
    LM_WL_POINTER_REQ_SET_CURSOR = 0,  /* "u?oii" serial, surface, hotspot_x, hotspot_y */
    LM_WL_POINTER_REQ_RELEASE = 1,     /* "" since 3 */
    LM_WL_POINTER_EVT_ENTER = 0,       /* "uoff" serial, surface, x, y */
    LM_WL_POINTER_EVT_LEAVE = 1,       /* "uo" serial, surface */
    LM_WL_POINTER_EVT_MOTION = 2,      /* "uff" time, x, y */
    LM_WL_POINTER_EVT_BUTTON = 3,      /* "uuuu" serial, time, button, state */
    LM_WL_POINTER_EVT_AXIS = 4,        /* "uuf" time, axis, value */
    LM_WL_POINTER_EVT_FRAME = 5,       /* "" since 5 */
    LM_WL_POINTER_EVT_AXIS_SOURCE = 6, /* "u" since 5 */
    LM_WL_POINTER_EVT_AXIS_STOP = 7,   /* "uu" time, axis; since 5 */
    LM_WL_POINTER_EVT_AXIS_DISCRETE = 8, /* "ui" axis, discrete; since 5 */
};
enum { LM_WL_POINTER_ERR_ROLE = 0 };
enum { LM_POINTER_BUTTON_RELEASED = 0, LM_POINTER_BUTTON_PRESSED = 1 };
enum { LM_POINTER_AXIS_VERTICAL = 0, LM_POINTER_AXIS_HORIZONTAL = 1 };
enum {
    LM_POINTER_AXIS_SOURCE_WHEEL = 0,
    LM_POINTER_AXIS_SOURCE_FINGER = 1,
    LM_POINTER_AXIS_SOURCE_CONTINUOUS = 2,
    LM_POINTER_AXIS_SOURCE_WHEEL_TILT = 3,
};

/* ---- wl_keyboard (v5) ---------------------------------------------------------- */
enum {
    LM_WL_KEYBOARD_REQ_RELEASE = 0,    /* "" since 3 */
    LM_WL_KEYBOARD_EVT_KEYMAP = 0,     /* "uhu" format, fd, size */
    LM_WL_KEYBOARD_EVT_ENTER = 1,      /* "uoa" serial, surface, keys(array of u32) */
    LM_WL_KEYBOARD_EVT_LEAVE = 2,      /* "uo" serial, surface */
    LM_WL_KEYBOARD_EVT_KEY = 3,        /* "uuuu" serial, time, key, state */
    LM_WL_KEYBOARD_EVT_MODIFIERS = 4,  /* "uuuuu" serial, depressed, latched, locked, group */
    LM_WL_KEYBOARD_EVT_REPEAT_INFO = 5, /* "ii" rate, delay; since 4 */
};
enum { LM_KEYBOARD_KEYMAP_NONE = 0, LM_KEYBOARD_KEYMAP_XKB_V1 = 1 };
enum { LM_KEYBOARD_KEY_RELEASED = 0, LM_KEYBOARD_KEY_PRESSED = 1 };

/* ---- wl_touch (v5) ------------------------------------------------------------- */
enum {
    LM_WL_TOUCH_REQ_RELEASE = 0,       /* "" since 3 */
    LM_WL_TOUCH_EVT_DOWN = 0,          /* "uuoiff" serial, time, surface, id, x, y */
    LM_WL_TOUCH_EVT_UP = 1,            /* "uui" serial, time, id */
    LM_WL_TOUCH_EVT_MOTION = 2,        /* "uiff" time, id, x, y */
    LM_WL_TOUCH_EVT_FRAME = 3,         /* "" */
    LM_WL_TOUCH_EVT_CANCEL = 4,        /* "" */
};

/* ---- wl_output (v3) ------------------------------------------------------------ */
enum {
    LM_WL_OUTPUT_REQ_RELEASE = 0,      /* "" since 3 */
    LM_WL_OUTPUT_EVT_GEOMETRY = 0,     /* "iiiiissi" x, y, phys_w, phys_h, subpixel, make, model, transform */
    LM_WL_OUTPUT_EVT_MODE = 1,         /* "uiii" flags, width, height, refresh(mHz) */
    LM_WL_OUTPUT_EVT_DONE = 2,         /* "" since 2 */
    LM_WL_OUTPUT_EVT_SCALE = 3,        /* "i" since 2 */
};
enum { LM_OUTPUT_MODE_CURRENT = 1, LM_OUTPUT_MODE_PREFERRED = 2 };
enum { LM_OUTPUT_SUBPIXEL_UNKNOWN = 0, LM_OUTPUT_SUBPIXEL_NONE = 1 };
/* wl_output.transform / wl_surface.set_buffer_transform values */
enum {
    LM_TRANSFORM_NORMAL = 0,
    LM_TRANSFORM_90 = 1,
    LM_TRANSFORM_180 = 2,
    LM_TRANSFORM_270 = 3,
    LM_TRANSFORM_FLIPPED = 4,
    LM_TRANSFORM_FLIPPED_90 = 5,
    LM_TRANSFORM_FLIPPED_180 = 6,
    LM_TRANSFORM_FLIPPED_270 = 7,
};

/* ---- wl_region ----------------------------------------------------------------- */
enum {
    LM_WL_REGION_REQ_DESTROY = 0,      /* "" */
    LM_WL_REGION_REQ_ADD = 1,          /* "iiii" */
    LM_WL_REGION_REQ_SUBTRACT = 2,     /* "iiii" */
};

/* ---- wl_subcompositor / wl_subsurface ------------------------------------------ */
enum {
    LM_WL_SUBCOMPOSITOR_REQ_DESTROY = 0,        /* "" */
    LM_WL_SUBCOMPOSITOR_REQ_GET_SUBSURFACE = 1, /* "noo" id, surface, parent */
};
enum { LM_WL_SUBCOMPOSITOR_ERR_BAD_SURFACE = 0 };
enum {
    LM_WL_SUBSURFACE_REQ_DESTROY = 0,      /* "" */
    LM_WL_SUBSURFACE_REQ_SET_POSITION = 1, /* "ii" */
    LM_WL_SUBSURFACE_REQ_PLACE_ABOVE = 2,  /* "o" sibling(wl_surface) */
    LM_WL_SUBSURFACE_REQ_PLACE_BELOW = 3,  /* "o" sibling(wl_surface) */
    LM_WL_SUBSURFACE_REQ_SET_SYNC = 4,     /* "" */
    LM_WL_SUBSURFACE_REQ_SET_DESYNC = 5,   /* "" */
};
enum { LM_WL_SUBSURFACE_ERR_BAD_SURFACE = 0 };

/* ---- xdg_wm_base (v3) ---------------------------------------------------------- */
enum {
    LM_XDG_WM_BASE_REQ_DESTROY = 0,           /* "" */
    LM_XDG_WM_BASE_REQ_CREATE_POSITIONER = 1, /* "n" id(xdg_positioner) */
    LM_XDG_WM_BASE_REQ_GET_XDG_SURFACE = 2,   /* "no" id(xdg_surface), surface(wl_surface) */
    LM_XDG_WM_BASE_REQ_PONG = 3,              /* "u" serial */
    LM_XDG_WM_BASE_EVT_PING = 0,              /* "u" serial */
};
enum {
    LM_XDG_WM_BASE_ERR_ROLE = 0,
    LM_XDG_WM_BASE_ERR_DEFUNCT_SURFACES = 1,
    LM_XDG_WM_BASE_ERR_NOT_THE_TOPMOST_POPUP = 2,
    LM_XDG_WM_BASE_ERR_INVALID_POPUP_PARENT = 3,
    LM_XDG_WM_BASE_ERR_INVALID_SURFACE_STATE = 4,
    LM_XDG_WM_BASE_ERR_INVALID_POSITIONER = 5,
};

/* ---- xdg_positioner ------------------------------------------------------------ */
enum {
    LM_XDG_POSITIONER_REQ_DESTROY = 0,                  /* "" */
    LM_XDG_POSITIONER_REQ_SET_SIZE = 1,                 /* "ii" */
    LM_XDG_POSITIONER_REQ_SET_ANCHOR_RECT = 2,          /* "iiii" */
    LM_XDG_POSITIONER_REQ_SET_ANCHOR = 3,               /* "u" */
    LM_XDG_POSITIONER_REQ_SET_GRAVITY = 4,              /* "u" */
    LM_XDG_POSITIONER_REQ_SET_CONSTRAINT_ADJUSTMENT = 5, /* "u" */
    LM_XDG_POSITIONER_REQ_SET_OFFSET = 6,               /* "ii" */
    LM_XDG_POSITIONER_REQ_SET_REACTIVE = 7,             /* "" since 3 */
    LM_XDG_POSITIONER_REQ_SET_PARENT_SIZE = 8,          /* "ii" since 3 */
    LM_XDG_POSITIONER_REQ_SET_PARENT_CONFIGURE = 9,     /* "u" since 3 */
};
enum { LM_XDG_POSITIONER_ERR_INVALID_INPUT = 0 };
enum {
    LM_XDG_ANCHOR_NONE = 0,
    LM_XDG_ANCHOR_TOP = 1,
    LM_XDG_ANCHOR_BOTTOM = 2,
    LM_XDG_ANCHOR_LEFT = 3,
    LM_XDG_ANCHOR_RIGHT = 4,
    LM_XDG_ANCHOR_TOP_LEFT = 5,
    LM_XDG_ANCHOR_BOTTOM_LEFT = 6,
    LM_XDG_ANCHOR_TOP_RIGHT = 7,
    LM_XDG_ANCHOR_BOTTOM_RIGHT = 8,
};
/* xdg_positioner.gravity uses the same numeric values as anchor. */
enum {
    LM_XDG_CA_NONE = 0,
    LM_XDG_CA_SLIDE_X = 1,
    LM_XDG_CA_SLIDE_Y = 2,
    LM_XDG_CA_FLIP_X = 4,
    LM_XDG_CA_FLIP_Y = 8,
    LM_XDG_CA_RESIZE_X = 16,
    LM_XDG_CA_RESIZE_Y = 32,
};

/* ---- xdg_surface --------------------------------------------------------------- */
enum {
    LM_XDG_SURFACE_REQ_DESTROY = 0,             /* "" */
    LM_XDG_SURFACE_REQ_GET_TOPLEVEL = 1,        /* "n" id(xdg_toplevel) */
    LM_XDG_SURFACE_REQ_GET_POPUP = 2,           /* "n?oo" id(xdg_popup), parent(xdg_surface), positioner */
    LM_XDG_SURFACE_REQ_SET_WINDOW_GEOMETRY = 3, /* "iiii" */
    LM_XDG_SURFACE_REQ_ACK_CONFIGURE = 4,       /* "u" serial */
    LM_XDG_SURFACE_EVT_CONFIGURE = 0,           /* "u" serial */
};
enum {
    LM_XDG_SURFACE_ERR_NOT_CONSTRUCTED = 1,
    LM_XDG_SURFACE_ERR_ALREADY_CONSTRUCTED = 2,
    LM_XDG_SURFACE_ERR_UNCONFIGURED_BUFFER = 3,
    LM_XDG_SURFACE_ERR_INVALID_SERIAL = 4,
    LM_XDG_SURFACE_ERR_INVALID_SIZE = 5,
    LM_XDG_SURFACE_ERR_DEFUNCT_ROLE_OBJECT = 6,
};

/* ---- xdg_toplevel (we implement the v3 subset; configure_bounds etc. are v4+) --- */
enum {
    LM_XDG_TOPLEVEL_REQ_DESTROY = 0,           /* "" */
    LM_XDG_TOPLEVEL_REQ_SET_PARENT = 1,        /* "?o" parent(xdg_toplevel) */
    LM_XDG_TOPLEVEL_REQ_SET_TITLE = 2,         /* "s" */
    LM_XDG_TOPLEVEL_REQ_SET_APP_ID = 3,        /* "s" */
    LM_XDG_TOPLEVEL_REQ_SHOW_WINDOW_MENU = 4,  /* "ouii" seat, serial, x, y */
    LM_XDG_TOPLEVEL_REQ_MOVE = 5,              /* "ou" seat, serial */
    LM_XDG_TOPLEVEL_REQ_RESIZE = 6,            /* "ouu" seat, serial, edges */
    LM_XDG_TOPLEVEL_REQ_SET_MAX_SIZE = 7,      /* "ii" */
    LM_XDG_TOPLEVEL_REQ_SET_MIN_SIZE = 8,      /* "ii" */
    LM_XDG_TOPLEVEL_REQ_SET_MAXIMIZED = 9,     /* "" */
    LM_XDG_TOPLEVEL_REQ_UNSET_MAXIMIZED = 10,  /* "" */
    LM_XDG_TOPLEVEL_REQ_SET_FULLSCREEN = 11,   /* "?o" output(wl_output) */
    LM_XDG_TOPLEVEL_REQ_UNSET_FULLSCREEN = 12, /* "" */
    LM_XDG_TOPLEVEL_REQ_SET_MINIMIZED = 13,    /* "" */
    LM_XDG_TOPLEVEL_EVT_CONFIGURE = 0,         /* "iia" width, height, states(array of u32) */
    LM_XDG_TOPLEVEL_EVT_CLOSE = 1,             /* "" */
};
enum {
    LM_XDG_TOPLEVEL_ERR_INVALID_RESIZE_EDGE = 0,
    LM_XDG_TOPLEVEL_ERR_INVALID_PARENT = 1,
    LM_XDG_TOPLEVEL_ERR_INVALID_SIZE = 2,
};
/* xdg_toplevel.state values placed in the configure `states` array */
enum {
    LM_XDG_TOPLEVEL_STATE_MAXIMIZED = 1,
    LM_XDG_TOPLEVEL_STATE_FULLSCREEN = 2,
    LM_XDG_TOPLEVEL_STATE_RESIZING = 3,
    LM_XDG_TOPLEVEL_STATE_ACTIVATED = 4,
};

/* ---- xdg_popup (v3) ------------------------------------------------------------ */
enum {
    LM_XDG_POPUP_REQ_DESTROY = 0,      /* "" */
    LM_XDG_POPUP_REQ_GRAB = 1,         /* "ou" seat, serial */
    LM_XDG_POPUP_REQ_REPOSITION = 2,   /* "ou" positioner(xdg_positioner), token; since 3 */
    LM_XDG_POPUP_EVT_CONFIGURE = 0,    /* "iiii" x, y, width, height */
    LM_XDG_POPUP_EVT_POPUP_DONE = 1,   /* "" */
    LM_XDG_POPUP_EVT_REPOSITIONED = 2, /* "u" token */
};
enum { LM_XDG_POPUP_ERR_INVALID_GRAB = 0 };

/* ---- zwp_idle_inhibit_manager_v1 / zwp_idle_inhibitor_v1 ----------------------- */
enum {
    LM_ZWP_IDLE_INHIBIT_MANAGER_V1_REQ_DESTROY = 0,           /* "" */
    LM_ZWP_IDLE_INHIBIT_MANAGER_V1_REQ_CREATE_INHIBITOR = 1,  /* "no" id, surface(wl_surface) */
    LM_ZWP_IDLE_INHIBITOR_V1_REQ_DESTROY = 0,                 /* "" */
};

/* ---- zxdg_output_manager_v1 / zxdg_output_v1 (xdg-output-unstable-v1, version 3) ---------------------------- */
enum {
    LM_ZXDG_OUTPUT_MANAGER_V1_REQ_DESTROY = 0,         /* "" */
    LM_ZXDG_OUTPUT_MANAGER_V1_REQ_GET_XDG_OUTPUT = 1,  /* "no" id, output(wl_output) */
    LM_ZXDG_OUTPUT_V1_REQ_DESTROY = 0,                 /* "" */
    LM_ZXDG_OUTPUT_V1_EVT_LOGICAL_POSITION = 0,        /* "ii" x, y */
    LM_ZXDG_OUTPUT_V1_EVT_LOGICAL_SIZE = 1,            /* "ii" width, height (logical) */
    LM_ZXDG_OUTPUT_V1_EVT_DONE = 2,                    /* "" (versions 1 and 2 only; from 3 on wl_output.done ends the update) */
    LM_ZXDG_OUTPUT_V1_EVT_NAME = 3,                    /* "s" since 2 */
    LM_ZXDG_OUTPUT_V1_EVT_DESCRIPTION = 4,             /* "s" since 2 */
};

/* ---- xdg_activation_v1 / xdg_activation_token_v1 -------------------------------------------------------------- */
enum {
    LM_XDG_ACTIVATION_V1_REQ_DESTROY = 0,              /* "" */
    LM_XDG_ACTIVATION_V1_REQ_GET_ACTIVATION_TOKEN = 1, /* "n" id(xdg_activation_token_v1) */
    LM_XDG_ACTIVATION_V1_REQ_ACTIVATE = 2,             /* "so" token, surface */
    LM_XDG_ACTIVATION_TOKEN_V1_REQ_SET_SERIAL = 0,     /* "uo" serial, seat(wl_seat) */
    LM_XDG_ACTIVATION_TOKEN_V1_REQ_SET_APP_ID = 1,     /* "s" */
    LM_XDG_ACTIVATION_TOKEN_V1_REQ_SET_SURFACE = 2,    /* "o" surface */
    LM_XDG_ACTIVATION_TOKEN_V1_REQ_COMMIT = 3,         /* "" the answer is `done` */
    LM_XDG_ACTIVATION_TOKEN_V1_REQ_DESTROY = 4,        /* "" */
    LM_XDG_ACTIVATION_TOKEN_V1_EVT_DONE = 0,           /* "s" the token */
};
enum { LM_XDG_ACTIVATION_TOKEN_ERR_ALREADY_USED = 0 };

/* ---- zwlr_screencopy_manager_v1 / zwlr_screencopy_frame_v1 (wlr-screencopy-unstable-v1, version 3) ------------ */
enum {
    LM_ZWLR_SCREENCOPY_MANAGER_V1_REQ_CAPTURE_OUTPUT = 0,         /* "nio" frame, overlay_cursor, output */
    LM_ZWLR_SCREENCOPY_MANAGER_V1_REQ_CAPTURE_OUTPUT_REGION = 1,  /* "nioiiii" frame, overlay_cursor, output, x, y, width, height (logical) */
    LM_ZWLR_SCREENCOPY_MANAGER_V1_REQ_DESTROY = 2,                /* "" */
    LM_ZWLR_SCREENCOPY_FRAME_V1_REQ_COPY = 0,                     /* "o" buffer */
    LM_ZWLR_SCREENCOPY_FRAME_V1_REQ_DESTROY = 1,                  /* "" */
    LM_ZWLR_SCREENCOPY_FRAME_V1_REQ_COPY_WITH_DAMAGE = 2,         /* "o" buffer; since 2 */
    LM_ZWLR_SCREENCOPY_FRAME_V1_EVT_BUFFER = 0,                   /* "uiiu" format, width, height, stride */
    LM_ZWLR_SCREENCOPY_FRAME_V1_EVT_FLAGS = 1,                    /* "u" */
    LM_ZWLR_SCREENCOPY_FRAME_V1_EVT_READY = 2,                    /* "uuu" tv_sec_hi, tv_sec_lo, tv_nsec */
    LM_ZWLR_SCREENCOPY_FRAME_V1_EVT_FAILED = 3,                   /* "" */
    LM_ZWLR_SCREENCOPY_FRAME_V1_EVT_DAMAGE = 4,                   /* "uuuu" x, y, width, height; since 2 */
    LM_ZWLR_SCREENCOPY_FRAME_V1_EVT_LINUX_DMABUF = 5,             /* "uuu" format, width, height; since 3 (never sent) */
    LM_ZWLR_SCREENCOPY_FRAME_V1_EVT_BUFFER_DONE = 6,              /* "" since 3 */
};
enum {
    LM_ZWLR_SCREENCOPY_FRAME_ERR_ALREADY_USED = 0,
    LM_ZWLR_SCREENCOPY_FRAME_ERR_INVALID_BUFFER = 1,
};

/* ---- zwp_relative_pointer_manager_v1 / zwp_relative_pointer_v1 ------------------------------------------------ */
enum {
    LM_ZWP_RELATIVE_POINTER_MANAGER_V1_REQ_DESTROY = 0,           /* "" */
    LM_ZWP_RELATIVE_POINTER_MANAGER_V1_REQ_GET_RELATIVE_POINTER = 1, /* "no" id, pointer(wl_pointer) */
    LM_ZWP_RELATIVE_POINTER_V1_REQ_DESTROY = 0,                   /* "" */
    LM_ZWP_RELATIVE_POINTER_V1_EVT_RELATIVE_MOTION = 0,           /* "uuffff" utime_hi, utime_lo, dx, dy, dx_unaccel, dy_unaccel */
};

/* ---- zwp_pointer_constraints_v1 / zwp_locked_pointer_v1 / zwp_confined_pointer_v1 ----------------------------- */
enum {
    LM_ZWP_POINTER_CONSTRAINTS_V1_REQ_DESTROY = 0,                /* "" */
    LM_ZWP_POINTER_CONSTRAINTS_V1_REQ_LOCK_POINTER = 1,           /* "noo?ou" id, surface, pointer, region, lifetime */
    LM_ZWP_POINTER_CONSTRAINTS_V1_REQ_CONFINE_POINTER = 2,        /* "noo?ou" id, surface, pointer, region, lifetime */
    LM_ZWP_LOCKED_POINTER_V1_REQ_DESTROY = 0,                     /* "" */
    LM_ZWP_LOCKED_POINTER_V1_REQ_SET_CURSOR_POSITION_HINT = 1,    /* "ff" surface_x, surface_y */
    LM_ZWP_LOCKED_POINTER_V1_REQ_SET_REGION = 2,                  /* "?o" */
    LM_ZWP_LOCKED_POINTER_V1_EVT_LOCKED = 0,                      /* "" */
    LM_ZWP_LOCKED_POINTER_V1_EVT_UNLOCKED = 1,                    /* "" */
    LM_ZWP_CONFINED_POINTER_V1_REQ_DESTROY = 0,                   /* "" */
    LM_ZWP_CONFINED_POINTER_V1_REQ_SET_REGION = 1,                /* "?o" */
    LM_ZWP_CONFINED_POINTER_V1_EVT_CONFINED = 0,                  /* "" */
    LM_ZWP_CONFINED_POINTER_V1_EVT_UNCONFINED = 1,                /* "" */
};
enum { LM_ZWP_POINTER_CONSTRAINTS_ERR_ALREADY_CONSTRAINED = 1 };
enum { LM_ZWP_POINTER_CONSTRAINTS_LIFETIME_ONESHOT = 1, LM_ZWP_POINTER_CONSTRAINTS_LIFETIME_PERSISTENT = 2 };

/* ---- zxdg_decoration_manager_v1 / zxdg_toplevel_decoration_v1 ------------------ */
enum {
    LM_ZXDG_DECORATION_MANAGER_V1_REQ_DESTROY = 0,               /* "" */
    LM_ZXDG_DECORATION_MANAGER_V1_REQ_GET_TOPLEVEL_DECORATION = 1, /* "no" id, toplevel(xdg_toplevel) */
    LM_ZXDG_TOPLEVEL_DECORATION_V1_REQ_DESTROY = 0,   /* "" */
    LM_ZXDG_TOPLEVEL_DECORATION_V1_REQ_SET_MODE = 1,  /* "u" */
    LM_ZXDG_TOPLEVEL_DECORATION_V1_REQ_UNSET_MODE = 2, /* "" */
    LM_ZXDG_TOPLEVEL_DECORATION_V1_EVT_CONFIGURE = 0, /* "u" mode */
};
enum {
    LM_ZXDG_DECORATION_MODE_CLIENT_SIDE = 1,
    LM_ZXDG_DECORATION_MODE_SERVER_SIDE = 2,
};
enum {
    LM_ZXDG_DECORATION_ERR_UNCONFIGURED_BUFFER = 0,
    LM_ZXDG_DECORATION_ERR_ALREADY_CONSTRUCTED = 1,
    LM_ZXDG_DECORATION_ERR_ORPHANED = 2,
};

/* ---- zwp_linux_dmabuf_v1 (linux-dmabuf-unstable-v1, version 4) ---------------------------------------------- */
enum {
    LM_ZWP_LINUX_DMABUF_V1_REQ_DESTROY = 0,             /* "" */
    LM_ZWP_LINUX_DMABUF_V1_REQ_CREATE_PARAMS = 1,       /* "n" params(zwp_linux_buffer_params_v1) */
    LM_ZWP_LINUX_DMABUF_V1_REQ_GET_DEFAULT_FEEDBACK = 2,/* "n" feedback (since 4) */
    LM_ZWP_LINUX_DMABUF_V1_REQ_GET_SURFACE_FEEDBACK = 3,/* "no" feedback, surface (since 4) */
    LM_ZWP_LINUX_DMABUF_V1_EVT_FORMAT = 0,              /* "u" fourcc (versions 1..3; deprecated) */
    LM_ZWP_LINUX_DMABUF_V1_EVT_MODIFIER = 1,            /* "uuu" fourcc, modifier hi, lo (since 3; versions 3 only) */
};
enum {
    LM_ZWP_LINUX_BUFFER_PARAMS_V1_REQ_DESTROY = 0,      /* "" */
    LM_ZWP_LINUX_BUFFER_PARAMS_V1_REQ_ADD = 1,          /* "huuuuu" fd, plane, offset, stride, modifier hi, lo */
    LM_ZWP_LINUX_BUFFER_PARAMS_V1_REQ_CREATE = 2,       /* "iiuu" width, height, format, flags (answer: created / failed) */
    LM_ZWP_LINUX_BUFFER_PARAMS_V1_REQ_CREATE_IMMED = 3, /* "niiuu" buffer(wl_buffer), width, height, format, flags (since 2) */
    LM_ZWP_LINUX_BUFFER_PARAMS_V1_EVT_CREATED = 0,      /* "n" buffer */
    LM_ZWP_LINUX_BUFFER_PARAMS_V1_EVT_FAILED = 1,       /* "" */
};
enum {
    LM_ZWP_LINUX_BUFFER_PARAMS_ERR_ALREADY_USED = 0,
    LM_ZWP_LINUX_BUFFER_PARAMS_ERR_PLANE_IDX = 1,
    LM_ZWP_LINUX_BUFFER_PARAMS_ERR_PLANE_SET = 2,
    LM_ZWP_LINUX_BUFFER_PARAMS_ERR_INCOMPLETE = 3,
    LM_ZWP_LINUX_BUFFER_PARAMS_ERR_INVALID_FORMAT = 4,
    LM_ZWP_LINUX_BUFFER_PARAMS_ERR_INVALID_DIMENSIONS = 5,
    LM_ZWP_LINUX_BUFFER_PARAMS_ERR_OUT_OF_BOUNDS = 6,
    LM_ZWP_LINUX_BUFFER_PARAMS_ERR_INVALID_WL_BUFFER = 7,
};
enum {
    LM_ZWP_LINUX_DMABUF_FEEDBACK_V1_REQ_DESTROY = 0,    /* "" */
    LM_ZWP_LINUX_DMABUF_FEEDBACK_V1_EVT_DONE = 0,       /* "" */
    LM_ZWP_LINUX_DMABUF_FEEDBACK_V1_EVT_FORMAT_TABLE = 1,   /* "hu" fd, size: array of { u32 fourcc, u32 pad, u64 modifier } */
    LM_ZWP_LINUX_DMABUF_FEEDBACK_V1_EVT_MAIN_DEVICE = 2,    /* "a" dev_t */
    LM_ZWP_LINUX_DMABUF_FEEDBACK_V1_EVT_TRANCHE_DONE = 3,   /* "" */
    LM_ZWP_LINUX_DMABUF_FEEDBACK_V1_EVT_TRANCHE_TARGET_DEVICE = 4,  /* "a" dev_t */
    LM_ZWP_LINUX_DMABUF_FEEDBACK_V1_EVT_TRANCHE_FORMATS = 5,        /* "a" array of u16 indices into the format table */
    LM_ZWP_LINUX_DMABUF_FEEDBACK_V1_EVT_TRANCHE_FLAGS = 6,          /* "u" */
};
/* DRM fourcc codes (drm_fourcc.h) */
#define LM_DRM_FORMAT_ARGB8888 0x34325241u      /* 'A' 'R' '2' '4' */
#define LM_DRM_FORMAT_XRGB8888 0x34325258u      /* 'X' 'R' '2' '4' */
#define LM_DRM_FORMAT_MOD_LINEAR 0ull

/* ---- mellagui_settings_v1 (MellaGUI's own protocol, see settings.h for the keys) ----------------------------------- */
enum {
    LM_MELLAGUI_SETTINGS_V1_REQ_DESTROY = 0,   /* "" */
    LM_MELLAGUI_SETTINGS_V1_REQ_SET = 1,       /* "ss" key, value: change one setting (the answer is a value burst + done) */
    LM_MELLAGUI_SETTINGS_V1_EVT_VALUE = 0,     /* "ss" key, value: current value of one setting */
    LM_MELLAGUI_SETTINGS_V1_EVT_DONE = 1,      /* "" end of a burst of value events */
};

/* ---- mellagui_capture_v1 (see capture.h) --------------------------------------------------------------------------- */
enum {
    LM_MELLAGUI_CAPTURE_V1_REQ_DESTROY = 0,    /* "" */
    LM_MELLAGUI_CAPTURE_V1_REQ_LIST = 1,       /* "" the answer is one `output` event per output, then `done` */
    LM_MELLAGUI_CAPTURE_V1_REQ_GRAB = 2,       /* "io" output index, wl_shm buffer of exactly the output's size: paint the output into it */
    LM_MELLAGUI_CAPTURE_V1_EVT_OUTPUT = 0,     /* "isiiii" index, name, x, y, width, height */
    LM_MELLAGUI_CAPTURE_V1_EVT_DONE = 1,       /* "" */
    LM_MELLAGUI_CAPTURE_V1_EVT_READY = 2,      /* "iii" output index, width, height: the buffer holds the picture (XRGB8888 content) */
    LM_MELLAGUI_CAPTURE_V1_EVT_FAILED = 3,     /* "is" output index, reason: "no-output" "buffer" "size" "locked" "capture" */
};

/* Where the pinched scruff of Tom's picture is in his window while he is held: the compositor keeps that point at the pointer. */
#define LM_PET_SCRUFF_X 118
#define LM_PET_SCRUFF_Y 50
/* ... and where the hand holds his tail when he is taken by it (menu.h `tail`, `grip`): he hangs head down from there. */
#define LM_PET_TAIL_X 120
#define LM_PET_TAIL_Y 10
#define LM_PET_TAIL_MAX 16
enum { LM_PET_MOOD_NONE = 0, LM_PET_MOOD_WATCH = 1, LM_PET_MOOD_LAP = 2 };      /* mellagui_menu_v1 `mood` */
#define LM_PET_HANG 0x4000000            /* `perch` alone: a cat on his way up to the disco ball or hanging from it (no footing: as the floor, but painted over the ball) */
#define LM_PET_LAP 0x2000000             /* ... with this bit: the middle of window id & ~bits, where a cat lies down on the user's work */
#define LM_PET_STATUS 0x1000000          /* a footing's id with this bit (ledges, perch): the window's status bar - the bottom of window id & ~bit, inside it */              /* rectangles of the tail a program may give */
/* ... and the mouse (app id "mellagui.mouse", 96 x 56): the middle of its back, the way a mouse is picked up (the same whichever way it faces). */
#define LM_MOUSE_W 96
#define LM_MOUSE_H 56
#define LM_MOUSE_GONE_X (-90000)         /* a mouse that places itself at x <= this is saying that it got away (into the hole, off the floor): it is counted as one that got away when it ends */
#define LM_MOUSE_SCRUFF_X 48
#define LM_MOUSE_SCRUFF_Y 24

/* ---- mellagui_menu_v1 (see menu.h) --------------------------------------------------------------------------------- */
enum {
    LM_MELLAGUI_MENU_V1_REQ_DESTROY = 0,       /* "" */
    LM_MELLAGUI_MENU_V1_REQ_POPUP = 1,         /* "s" the entries, one per line (a leading '~' = dim, cannot be chosen) */
    LM_MELLAGUI_MENU_V1_REQ_RAISE = 3,         /* "o" a surface of this program: bring its window forward (see menu.h) */
    LM_MELLAGUI_MENU_V1_REQ_WARP = 2,          /* "ii" move the pointer to this place of the surface it is over (surface pixels): see menu.h */
    LM_MELLAGUI_MENU_V1_REQ_PLACE = 4,         /* "oii" since 2: where a card window of this program opens, from its parent's top left corner (see menu.h) */
    LM_MELLAGUI_MENU_V1_REQ_PERCH = 5,         /* "oi" since 3: what Tom's window stands on (see menu.h) */
    LM_MELLAGUI_MENU_V1_REQ_CATCH = 6,         /* "o" since 5: Tom's window says he has pounced: did he get a mouse? (see menu.h) */
    LM_MELLAGUI_MENU_V1_REQ_TAIL = 7,          /* "os" since 7: where Tom's tail is in his window, to be taken by (see menu.h) */
    LM_MELLAGUI_MENU_V1_REQ_ENVELOPE = 8,      /* "oiiii" since 8: where the envelope Tom carries is in his window (see menu.h) */
    LM_MELLAGUI_MENU_V1_EVT_CHOSEN = 0,        /* "i" the entry */
    LM_MELLAGUI_MENU_V1_EVT_CLOSED = 1,        /* "" the menu went away without a choice */
    LM_MELLAGUI_MENU_V1_EVT_LEDGES = 2,        /* "s" since 3: the window tops Tom can stand on (see menu.h) */
    LM_MELLAGUI_MENU_V1_EVT_HELD = 3,          /* "iii" since 3: Tom is carried with the pointer (see menu.h) */
    LM_MELLAGUI_MENU_V1_EVT_POINTER = 4,       /* "iii" since 4: where the pointer is, for Tom (see menu.h) */
    LM_MELLAGUI_MENU_V1_EVT_CROWD = 5,         /* "s" since 5: the cats (to a mouse) or the mice (to a cat) on the screen (see menu.h) */
    LM_MELLAGUI_MENU_V1_EVT_CAUGHT = 6,        /* "i" since 5: Tom caught a mouse; how many he has caught (see menu.h) */
    LM_MELLAGUI_MENU_V1_EVT_LOOK = 7,          /* "u" since 6: the theme or the sizes changed: read [theme] / [windows] again (see menu.h) */
    LM_MELLAGUI_MENU_V1_EVT_MAIL = 9,          /* "i" since 8: Tom carries a letter (0xRRGGBB, its seal) or no longer (-1) (see menu.h) */
    LM_MELLAGUI_MENU_V1_EVT_MOOD = 10,         /* "ii" since 9: Tom watches a camera's alarm or lies on a window (see menu.h) */
    LM_MELLAGUI_MENU_V1_EVT_BALL = 11,         /* "ii" since 9: where the disco ball hangs, for Tom (see menu.h) */
    LM_MELLAGUI_MENU_V1_EVT_GRIP = 8,          /* "i" since 7: how Tom is held, sent before the first `held` of a hold: 0 the scruff, 1 the tail (see menu.h) */
};

/* ---- mellagui_tray_v1 / mellagui_tray_item_v1 (see tray.h) -------------------------------------------------------- */
enum {
    LM_MELLAGUI_TRAY_V1_REQ_DESTROY = 0,       /* "" (the items stay) */
    LM_MELLAGUI_TRAY_V1_REQ_CREATE_ITEM = 1,   /* "n" item:new_id(mellagui_tray_item_v1) */
    LM_MELLAGUI_TRAY_ITEM_V1_REQ_DESTROY = 0,  /* "" the item leaves the bar */
    LM_MELLAGUI_TRAY_ITEM_V1_REQ_SET_ICON = 1, /* "?o" wl_shm buffer (ARGB8888 / XRGB8888, at most 64x64; copied at once, then released); null = no icon */
    LM_MELLAGUI_TRAY_ITEM_V1_REQ_SET_TEXT = 2, /* "s" label right of the icon, at most 31 bytes */
    LM_MELLAGUI_TRAY_ITEM_V1_REQ_SET_COLOR = 3,/* "u" version 2: the colour of the button itself, 0xAARRGGBB (the alpha only says that there is one); 0 = the bar's own */
    LM_MELLAGUI_TRAY_ITEM_V1_REQ_SET_NAME = 4, /* "s" version 3: what the button is ("network"): its place in the user's order of the panel is kept by it */
    LM_MELLAGUI_TRAY_ITEM_V1_REQ_SET_TOOLTIP = 5, /* "s" version 4: what the bar says when the pointer rests on the button (at most 191 bytes, lines split by \n) */
    LM_MELLAGUI_TRAY_ITEM_V1_EVT_SIZE = 0,     /* "i" the icon edge in pixels the bar wants (sent when the item is created) */
    LM_MELLAGUI_TRAY_ITEM_V1_EVT_CLICKED = 1,  /* "u" evdev button (272 left, 273 right, 274 middle): pressed and let go on the item */
};

#endif
