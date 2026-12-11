/* draughts.h - the rules of the draughts game (Estonian "kabe": the 64-square game, played by the rules of Russian draughts).
 *
 * The board is the 32 dark squares, numbered 0 .. 31 from a1: square s is on rank s / 4 (0 = rank 1, White's side) and file
 * 2 * (s % 4) + (rank & 1), so a1 = 0, c1 = 1, ... b2 = 4, ... h8 = 31.  A position is four 32-bit sets (men and kings of each
 * side), the side to move and a Zobrist key.  White starts with 12 men on ranks 1-3 and moves first.
 *
 * The rules (Russian draughts, as the Estonian Draughts Federation plays the 64-square game):
 *  - a man moves one square diagonally forward; a king ("tamm") moves any distance along a free diagonal;
 *  - capturing is compulsory, but among the captures ANY may be chosen (not necessarily the one taking the most), and a
 *    capture that has begun must be carried on while the piece can take more;
 *  - a man captures forward and backward, over an adjacent piece to the empty square just behind it;
 *  - a king captures from afar: over one enemy piece with only empty squares between, landing on any empty square
 *    beyond it - but when it can take more from some of those squares it must land on one of them;
 *  - the pieces taken are removed only when the move is over ("Turkish strike"): a piece cannot be jumped twice, and the
 *    ones already jumped block the way;
 *  - a man that reaches the far rank becomes a king at once, also in the middle of a capture, which it then goes on with
 *    as a king;
 *  - the side to move that has no move (no pieces, or all blocked) has lost;
 *  - draws: the same position with the same side to move for the third time; 15 moves of each side in which only kings
 *    moved and nothing was taken; three kings (or more) against a lone king that is not won within 15 moves of each side.
 *    (Not done: the federation's counts by the number of pieces left for longer endings.)
 *
 * Moves are written as in Russian draughts: "c3-d4", a capture with every square it lands on, "c3:e5:g3".
 * A position as text (PDN style): "W:Wa1,c1,Kd4:Bb8,Kh6" - the side to move, then the white and the black pieces, K = a king.
 */
#ifndef MELLAGUI_DRAUGHTS_H
#define MELLAGUI_DRAUGHTS_H

#include <stdbool.h>
#include <stdint.h>

#define DR_WHITE 0
#define DR_BLACK 1
#define DR_MAX_MOVES 256
#define DR_MAX_PATH 16

#define DR_START_FEN "W:Wa1,c1,e1,g1,b2,d2,f2,h2,a3,c3,e3,g3:Bb6,d6,f6,h6,a7,c7,e7,g7,b8,d8,f8,h8"

/* what stands on a square (dr_at) */
enum { DR_EMPTY, DR_WMAN, DR_WKING, DR_BMAN, DR_BKING };

struct dr_pos {
    uint32_t man[2], king[2];
    int side;
    uint64_t key;
};

struct dr_move {
    uint8_t from, to;
    uint8_t n;                          /* the squares it lands on, path[n - 1] == to (1 for a plain move) */
    uint8_t promote;                    /* a man that becomes a king (also when it happened in the middle of a capture) */
    uint8_t king;                       /* the piece that moves is a king */
    uint8_t path[DR_MAX_PATH];
    uint32_t taken;                     /* the squares of the pieces taken (0 = a plain move) */
};

enum dr_status { DR_ONGOING, DR_LOST, DR_DRAW_REPETITION, DR_DRAW_KINGS, DR_DRAW_ODDS };

/* the squares */
static inline uint32_t dr_bit(int s) { return 1u << s; }
int  dr_rank(int s);
int  dr_file(int s);
int  dr_square(int file, int rank);     /* -1 for a light square or off the board */
void dr_square_name(int s, char out[3]);
int  dr_square_parse(const char *t);    /* "c3" -> its number, -1 when not a dark square */

/* positions */
void dr_start(struct dr_pos *p);
int  dr_set_fen(struct dr_pos *p, const char *fen, const char **err);  /* 0, or -1 with *err set */
void dr_fen(const struct dr_pos *p, char *out, int n);
int  dr_at(const struct dr_pos *p, int s);
uint64_t dr_key(const struct dr_pos *p);  /* the key computed from scratch (p->key is kept up to date by dr_make) */
int  dr_count(const struct dr_pos *p, int side);

/* the legal moves: only captures when there is one; returns how many */
int  dr_gen(const struct dr_pos *p, struct dr_move *out);
bool dr_can_capture(const struct dr_pos *p, int side);
void dr_make(struct dr_pos *p, const struct dr_move *m);
bool dr_move_same(const struct dr_move *a, const struct dr_move *b);  /* the same from, path and taken */

/* "c3-d4" / "c3:e5:g3" */
void dr_move_text(const struct dr_move *m, char *out, int n);
/* finds the legal move a text means: the full path, or only from and to ("c3:g3") when that is enough; 0, or -1 with *err */
int  dr_move_parse(const struct dr_pos *p, const char *text, struct dr_move *out, const char **err);

uint64_t dr_perft(const struct dr_pos *p, int depth);

/* A game: the positions, the moves and the draw rules. */
struct dr_ply {
    struct dr_move m;
    char text[64];
};
struct dr_game {
    struct dr_pos start, pos;
    struct dr_ply *ply;                 /* ply[i] was played in pos_at[i] */
    struct dr_pos *pos_at;              /* pos_at[0] = start ... pos_at[n] = pos */
    uint64_t *hist;                     /* the keys of pos_at */
    int n, cap;
};
int  dr_game_init(struct dr_game *g, const char *fen, const char **err);
void dr_game_free(struct dr_game *g);
int  dr_game_play(struct dr_game *g, const struct dr_move *m);   /* the move must be legal (from dr_gen); 0 or -1 */
int  dr_game_undo(struct dr_game *g);
enum dr_status dr_game_status(const struct dr_game *g);
int  dr_game_quiet_kings(const struct dr_game *g);                /* plies at the end with only king moves and no capture */
int  dr_game_odds_plies(const struct dr_game *g);                 /* plies since three kings or more stood against a lone king, -1 = not so */

#endif
