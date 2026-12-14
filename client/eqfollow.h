#ifndef MELLAGUI_EQFOLLOW_H
#define MELLAGUI_EQFOLLOW_H

/*
 * eqfollow - keeps the equalizer in front of an output that is itself a "smart filter" of WirePlumber: the loopback it puts before a Bluetooth
 * speaker or headset with a microphone (to switch to the headset profile when something records). Streams go straight into such a loopback and the
 * equalizer is left out. The cure is in PipeWire's "filters" metadata: the equalizer gets the loopback's own target and the loopback is told to
 * come after it; for any other output the equalizer's target is taken away again. `mellagui-equalizer --follow` runs eq_follow_run().
 * $MELLAGUI_PWDUMP and $MELLAGUI_PWMETADATA name other programs.
 */

/* Runs for as long as the filter process that runs now does (one follower a filter); returns the exit status. */
int eq_follow_run(void);

#endif
