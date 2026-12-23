#ifndef MELLAGUI_HOPSOUND_H
#define MELLAGUI_HOPSOUND_H

/*
 * The music and the sounds of Nine Lives (mellagui-hop). All of it is made in code: square waves, a triangle and noise, the tunes are strings of notes. A thread mixes
 * the tune and the effects and feeds them to pw-cat (else paplay, else aplay; $MELLAGUI_HOP_PLAYER names another program that reads raw S16_LE mono 22050 Hz on its
 * standard input, "none" = silent). While there is nothing to be heard (switched off, paused) no player runs at all. Without a player the game is silent.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HS_RATE 22050

enum hs_tune { HS_QUIET, HS_MAP, HS_DAY, HS_EVENING, HS_NIGHT, HS_BOSS, HS_ROOFS, HS_WATER_TUNE, HS_CELLAR, HS_TOM,
               HS_CEL1, HS_CEL2, HS_CEL3, HS_TUNES };      /* HS_TOM: mellagui-rooftop's; HS_CEL*: the levels of Tom's Cellar */
enum hs_sfx { HS_JUMP, HS_FISH, HS_BOX, HS_STOMP, HS_HURT, HS_FELL, HS_POWER, HS_SHRINK, HS_POST, HS_KICK, HS_THROW, HS_KING, HS_LIFE, HS_WON, HS_OVER,
              HS_C_CORK, HS_C_DOUBLE, HS_C_CLAW, HS_C_FIZZ, HS_C_BURST, HS_C_DOOR, HS_C_LIFT, HS_C_SQUEAK, HS_C_BREAK, HS_C_NUT, HS_C_BITE, HS_C_ITEM, HS_C_KEY,
              HS_SFX };

/* the mixer alone, without a thread or a player (the selftest) */
struct hs_voice { int sfx; int64_t at; uint32_t phase, noise; };
struct hs_mix {
    bool music, sounds;
    int tune;
    int64_t at;                 /* samples into the tune */
    uint32_t lead_ph, bass_ph, noise;
    struct hs_voice voice[8];
};
void hs_mix_init(struct hs_mix *m);
void hs_mix_tune(struct hs_mix *m, int tune);
void hs_mix_sfx(struct hs_mix *m, int sfx);
void hs_mix_render(struct hs_mix *m, int16_t *out, size_t n);
/* NULL when every tune's notes can be read, else what is wrong */
const char *hs_check(void);

/* the game's sound */
void hs_open(void);
void hs_close(void);
void hs_set(bool music, bool sounds, bool active);
void hs_tune(int tune);
void hs_play(int sfx);

#endif
