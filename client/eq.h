#ifndef MELLAGUI_EQ_H
#define MELLAGUI_EQ_H

/*
 * The equalizer of the whole computer (mellagui-equalizer).
 *
 * Ten bands (31 Hz .. 16 kHz, -12 .. +12 dB) and a preamp. The sound goes through PipeWire's filter chain: `pipewire -c $XDG_RUNTIME_DIR/mellagui-eq.conf`
 * is a process of its own (it keeps running when the window is closed) that makes a "smart filter" (WirePlumber puts it between every program's stream
 * and the default output, so the default output is not changed and a speaker that connects later is followed). The gains are changed live with
 * `pw-cli s NODE Props '{ params = [ "eqL_1:Gain" 3.0 ... ] }'`; switching the equalizer off ends the process (the sound goes straight to the output).
 *
 * The state is in $XDG_CONFIG_HOME/mellagui/equalizer.conf, the presets of the user in .../equalizer/NAME.eq (the built-in ones are in the code).
 * $MELLAGUI_PIPEWIRE, $MELLAGUI_PWCLI and $MELLAGUI_PWDUMP name the three programs (tests: fakes); "none" = not there.
 */

#include <stdbool.h>
#include <stddef.h>

#define EQ_BANDS 10
#define EQ_NAME 48
#define EQ_MAX_DB 12.0
#define EQ_USER_MAX 64

struct eq {
    bool enabled;                       /* the filter runs and every sound goes through it */
    bool noclip;                        /* the preamp is lowered by the highest boost (a boosted sound that is too loud would clip) */
    double preamp;                      /* dB */
    double gain[EQ_BANDS];              /* dB */
    int balance;                        /* -100 (left only) .. 100 (right only), 0 = the middle; not a part of a preset */
    int width;                          /* the stereo width, 0 .. 200 %: 100 = as it is, 0 = both sides the same (= mono), more = the sides further apart; not a part of a preset */
    int colors;                         /* the disco ball's colours: 0 the equalizer's (a hue for each band), 1 the theme's, 2 the screen's, 3 silver, 4 gold */
    int spin;                           /* how fast the disco ball turns: 0 slowly, 1 normal, 2 fast */
    bool disco;                         /* the disco ball (mellagui-disco) is wanted on the screen */
    bool mono;                          /* both channels play what the two have together (the speakers' / the ears' own choice, not a part of a preset) */
    char preset[EQ_NAME];               /* the preset the gains came from ("" = none, the gains are the user's own) */
};

extern const int eq_freq[EQ_BANDS];     /* Hz */

void eq_default(struct eq *e);
bool eq_load(struct eq *e);
bool eq_save(const struct eq *e);
/* A number that changes when equalizer.conf was written (by this program or another: the window and the desktop card both change it); 0 = no file. */
long long eq_conf_stamp(void);

/* ---- presets ------------------------------------------------------------------------------------------------------------------ */
int eq_builtin_count(void);
const char *eq_builtin_name(int i);
/* The gains of a preset by name (built-in or the user's, case does not matter); false when there is none. `user` says it is one of the user's. */
bool eq_preset_find(const char *name, double gain[EQ_BANDS], double *preamp, bool *user);
/* The names of the user's presets, sorted; how many (at most max). */
int eq_user_list(char names[][EQ_NAME], int max);
/* Saves the gains (and the preamp) as a preset of the user. The name is cleaned (no '/', trimmed); true and the name as it was saved in `clean`, or
 * false with the reason in err (an empty name, a built-in one's name, no room). */
bool eq_user_save(const char *name, const double gain[EQ_BANDS], double preamp, char *clean, char *err, size_t errsz);
bool eq_user_delete(const char *name);
/* Do the gains and the preamp equal those of the preset the state names? (false when it names none) */
bool eq_matches_preset(const struct eq *e);

/* ---- the curve ---------------------------------------------------------------------------------------------------------------- */
/* The response of all ten filters at `hz`, in dB (the preamp is not in it). */
double eq_response_db(const struct eq *e, double hz);
/* The highest boost of the curve (0 or more). */
double eq_peak_db(const struct eq *e);
/* How much of the channels the filter's gains are: the balance's gain of the left and right (1 = as it is, down to 0). */
void eq_balance_gains(const struct eq *e, double *left, double *right);
/* The width as a factor of the sides' (S) part in M/S: 0 = mono (or mono is on), 1 = as it is, 2 = twice the sides. */
double eq_width_factor(const struct eq *e);
/* The preamp that is really used: the user's, less the highest boost when noclip is on. */
double eq_effective_preamp(const struct eq *e);

/* ---- the engine --------------------------------------------------------------------------------------------------------------- */
/* Can it run here? (pipewire and pw-cli are installed) False with the reason in why. */
bool eq_engine_available(char *why, size_t n);
/* The pid of the filter process that is running (0 = none); found through $XDG_RUNTIME_DIR/mellagui-eq.pid and /proc. */
int eq_engine_pid(void);
/* Writes the filter's configuration (path = NULL: $XDG_RUNTIME_DIR/mellagui-eq.conf) with the state's values. */
bool eq_conf_write(const struct eq *e, const char *path);
/* Starts the filter process (when none runs); false with the reason in err. */
bool eq_engine_start(const struct eq *e, char *err, size_t errsz);
void eq_engine_stop(void);
/* Gives the running filter the state's values (a pw-cli started without waiting; one at a time, the newest values follow when it ends). False when
 * no filter runs. Call eq_engine_tick from the loop so the finished pw-cli is reaped and the newest values are sent. */
bool eq_engine_apply(const struct eq *e);
void eq_engine_tick(void);
/* What the last apply did: the node's id (0 = not found yet), how many pw-cli were started. */
int eq_engine_node(void);
int eq_engine_sent(void);
/* The disco ball (mellagui-disco): the pid of the one that runs (0 = none; $XDG_RUNTIME_DIR/mellagui-disco.pid and /proc), start it (next to this program, else
 * from PATH; $MELLAGUI_DISCO names another; detached) and end it. */
int eq_disco_pid(void);
bool eq_disco_start(void);
void eq_disco_stop(void);
/* The state made real: enabled -> a running filter with these values, not enabled -> none. False with the reason in err. */
bool eq_engine_sync(const struct eq *e, char *err, size_t errsz);

int eq_selftest(void);

#endif
