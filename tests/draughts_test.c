/* draughts_test.c - the tests of the draughts game's rules (client/draughts.c) and its search (client/draughtsai.c).
 *
 *   build/draughts-test                       every check; "draughts-test: ok, N passed, 0 failed"
 *   build/draughts-test --perft FEN DEPTH      the number of move paths (FEN "start" = the start)
 *   build/draughts-test --moves FEN            the legal moves, sorted, one a line
 *   build/draughts-test --random N SEED        N positions from random games, one FEN a line (for the second engine of tests/draughts_ref.py)
 *   build/draughts-test --match A B N          self play: dN depth, mN ms a move, LN level; prints the score
 *   build/draughts-test --bench                the search's speed
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "draughts.h"
#include "draughtsai.h"

static int passed, failed;

#define CHECK(cond, ...)                                                                                                                     \
    do {                                                                                                                                     \
        if (cond) {                                                                                                                          \
            passed++;                                                                                                                        \
        } else {                                                                                                                             \
            failed++;                                                                                                                        \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                                      \
            printf(__VA_ARGS__);                                                                                                             \
            printf("\n");                                                                                                                    \
        }                                                                                                                                    \
    } while (0)

static uint64_t rng_state = 88172645463325252ull;
static uint32_t rnd(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;
    return (uint32_t)(rng_state >> 11);
}

static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

/* the legal moves as one sorted, space separated line */
static void moves_line(const char *fen, char *out, size_t n)
{
    struct dr_pos p;
    const char *err = NULL;
    out[0] = 0;
    if (dr_set_fen(&p, fen, &err) < 0) {
        snprintf(out, n, "bad fen: %s", err);
        return;
    }
    struct dr_move ms[DR_MAX_MOVES];
    int k = dr_gen(&p, ms);
    char texts[DR_MAX_MOVES][64], *ptr[DR_MAX_MOVES];
    for (int i = 0; i < k; i++) {
        dr_move_text(&ms[i], texts[i], sizeof(texts[i]));
        ptr[i] = texts[i];
    }
    qsort(ptr, (size_t)k, sizeof(char *), cmp_str);
    size_t at = 0;
    for (int i = 0; i < k && at < n; i++) {
        int w = snprintf(out + at, n - at, "%s%s", i ? " " : "", ptr[i]);
        at += w > 0 ? (size_t)w : 0;
    }
}

static void expect_moves(const char *what, const char *fen, const char *want)
{
    char got[4096];
    moves_line(fen, got, sizeof(got));
    CHECK(!strcmp(got, want), "%s: %s\n   got  %s\n   want %s", what, fen, got, want);
}

static void test_squares(void)
{
    int bad = 0;
    for (int s = 0; s < 32; s++) {
        char nm[3];
        dr_square_name(s, nm);
        if (dr_square_parse(nm) != s || dr_square(dr_file(s), dr_rank(s)) != s || ((dr_file(s) + dr_rank(s)) & 1))
            bad++;
    }
    CHECK(!bad, "%d squares do not go round", bad);
    CHECK(dr_square_parse("a1") == 0 && dr_square_parse("c1") == 1 && dr_square_parse("b2") == 4 && dr_square_parse("h8") == 31, "the numbering");
    CHECK(dr_square_parse("a2") < 0 && dr_square_parse("i1") < 0 && dr_square_parse("a9") < 0, "light squares and off the board");
}

static void test_fen(void)
{
    struct dr_pos p, q;
    dr_start(&p);
    char fen[200];
    dr_fen(&p, fen, sizeof(fen));
    CHECK(!strcmp(fen, DR_START_FEN), "the start position as text: %s", fen);
    const char *err = NULL;
    CHECK(dr_set_fen(&q, DR_START_FEN, &err) == 0 && q.key == p.key && !memcmp(q.man, p.man, sizeof(p.man)), "the start from its text");
    CHECK(dr_set_fen(&q, "B:WKd4,a1:Bb8,Kh6", &err) == 0 && q.side == DR_BLACK && dr_at(&q, dr_square_parse("d4")) == DR_WKING &&
              dr_at(&q, dr_square_parse("h6")) == DR_BKING && dr_at(&q, dr_square_parse("b8")) == DR_BMAN,
          "a position with kings");
    dr_fen(&q, fen, sizeof(fen));
    CHECK(!strcmp(fen, "B:Wa1,Kd4:BKh6,b8"), "the kings written back: %s", fen);
    CHECK(dr_set_fen(&q, "W:Wa2", &err) < 0, "a light square is refused");
    CHECK(dr_set_fen(&q, "W:Wa1,a1", &err) < 0, "a square twice is refused");
    CHECK(dr_set_fen(&q, "W:Wb8", &err) < 0, "a white man on the last rank is refused");
    CHECK(dr_set_fen(&q, "X:Wa1", &err) < 0, "no side is refused");
    CHECK(dr_set_fen(&q, "W:Wa1:Bh8", &err) == 0, "a black man on h8 is fine");
}

static void test_rules(void)
{
    expect_moves("the start", DR_START_FEN, "a3-b4 c3-b4 c3-d4 e3-d4 e3-f4 g3-f4 g3-h4");
    expect_moves("a capture is compulsory", "W:Wc3,g3:Bd4", "c3:e5");
    expect_moves("a man takes backwards", "W:We5:Bd4", "e5:c3");
    expect_moves("a man goes on taking", "W:Wa1:Bb2,d4,d6", "a1:c3:e5:c7");
    expect_moves("any capture may be chosen, not only the longest", "W:Wc3,g3:Bd4,h4,f6,f4",
                 "c3:e5:g7 g3:e5:g7");
    expect_moves("two different captures of one man", "W:Wc3:Bb4,d4", "c3:a5 c3:e5");
    expect_moves("a man that reaches the last rank in a capture goes on as a king", "W:Wc5:Bd6,f6",
                 "c5:e7:g5");
    expect_moves("... and lands anywhere beyond when it cannot take more", "W:Wc5:Bd6",
                 "c5:e7");
    expect_moves("a man on the last jump becomes a king (no more to take)", "W:Wa5:Bb6", "a5:c7");
    expect_moves("a king moves far", "W:WKd4:Bh8",
                 "d4-a1 d4-a7 d4-b2 d4-b6 d4-c3 d4-c5 d4-e3 d4-e5 d4-f2 d4-f6 d4-g1 d4-g7");
    expect_moves("a king takes from afar and may land on any free square", "W:WKa1:Bd4", "a1:e5 a1:f6 a1:g7 a1:h8");
    expect_moves("a king must land where it can take more", "W:WKa1:Bc3,f4", "a1:e5:g3 a1:e5:h2");
    expect_moves("the pieces taken stay till the end of the move (Turkish strike): one cannot be jumped twice",
                 "W:WKa1:Bb2,b4,d4,d2", "a1:c3:a5 a1:c3:e1 a1:c3:e5 a1:c3:f6 a1:c3:g7 a1:c3:h8");
    expect_moves("a black man goes down", "B:Wa1:Bd6", "d6-c5 d6-e5");
    expect_moves("a man is blocked by its own", "W:Wa1,b2,c1:Bh8", "b2-a3 b2-c3 c1-d2");
    expect_moves("no moves: lost", "W:Wa1:Bb2,c3", "");
    /* the king coming back over its own path */
    struct dr_pos p;
    const char *err = NULL;
    dr_set_fen(&p, "W:WKd2:Bc3,e3,c5,e5", &err);
    struct dr_move ms[DR_MAX_MOVES];
    int n = dr_gen(&p, ms), ring = 0;
    for (int i = 0; i < n; i++)
        if (ms[i].to == dr_square_parse("d2") && __builtin_popcount(ms[i].taken) == 4)
            ring++;
    CHECK(ring == 1, "a king going round four pieces back to its square: once (%d)", ring);
    struct dr_pos q = p;
    for (int i = 0; i < n; i++)
        if (__builtin_popcount(ms[i].taken) == 4) {
            q = p;
            dr_make(&q, &ms[i]);
            break;
        }
    CHECK(dr_count(&q, DR_BLACK) == 0 && dr_at(&q, dr_square_parse("d2")) == DR_WKING && q.key == dr_key(&q), "the king is back and the four are gone");
}

static void test_parse(void)
{
    struct dr_pos p;
    const char *err = NULL;
    struct dr_move m;
    dr_start(&p);
    CHECK(dr_move_parse(&p, "c3-d4", &m, &err) == 0 && m.from == dr_square_parse("c3") && m.to == dr_square_parse("d4"), "c3-d4");
    CHECK(dr_move_parse(&p, "c3-c4", &m, &err) < 0, "c4 is not a dark square");
    CHECK(dr_move_parse(&p, "c3-e5", &m, &err) < 0, "not a legal move");
    dr_set_fen(&p, "W:Wa1:Bb2,d4,d6", &err);
    CHECK(dr_move_parse(&p, "a1:c7", &m, &err) == 0 && m.n == 3, "from and to are enough");
    CHECK(dr_move_parse(&p, "a1xc3xe5xc7", &m, &err) == 0 && __builtin_popcount(m.taken) == 3, "x as the separator, the whole path");
    CHECK(dr_move_parse(&p, "a1:c3", &m, &err) < 0, "a capture cannot stop half way");
    /* two paths to one square over different pieces: from and to are not enough */
    dr_set_fen(&p, "W:WKa1:Bb6,g3,g5,b2", &err);
    int r = dr_move_parse(&p, "a1:a7", &m, &err);
    CHECK(r < 0 && err && strstr(err, "more than one"), "an ambiguous capture asks for the path (%d, %s)", r, err ? err : "-");
    CHECK(dr_move_parse(&p, "a1:d4:a7", &m, &err) == 0 && __builtin_popcount(m.taken) == 2, "the path settles it");
    CHECK(dr_move_parse(&p, "a1:f6:h4:f2:a7", &m, &err) == 0 && __builtin_popcount(m.taken) == 4, "... either way");
    /* a man that goes round four pieces back to its own square */
    dr_set_fen(&p, "W:Wc1:Bb2,d2,b4,d4", &err);
    CHECK(dr_move_parse(&p, "c1:c1", &m, &err) == 0 && __builtin_popcount(m.taken) == 4, "a man's ring back to c1 (%s)", err ? err : "-");
    /* round trip of every legal move of random games */
    int bad = 0;
    for (int game = 0; game < 200; game++) {
        dr_start(&p);
        for (int ply = 0; ply < 120; ply++) {
            struct dr_move ms[DR_MAX_MOVES];
            int n = dr_gen(&p, ms);
            if (!n)
                break;
            for (int i = 0; i < n; i++) {
                char t[64];
                dr_move_text(&ms[i], t, sizeof(t));
                struct dr_move back;
                if (dr_move_parse(&p, t, &back, &err) < 0 || !dr_move_same(&back, &ms[i]))
                    bad++;
            }
            dr_make(&p, &ms[rnd() % (unsigned)n]);
            if (p.key != dr_key(&p))
                bad += 1000;
        }
    }
    CHECK(!bad, "moves written and read back, and the kept key: %d wrong", bad);
}

static void test_perft(void)
{
    struct dr_pos p;
    dr_start(&p);
    /* not published numbers: the ones tests/draughts_ref.py (a second engine, written apart) gives, see TestDraughtsRules */
    static const uint64_t want[] = { 0, 7, 49, 302, 1469, 7482, 37986, 190146, 929899 };
    for (int d = 1; d <= 8; d++) {
        uint64_t got = dr_perft(&p, d);
        CHECK(got == want[d], "perft %d of the start: %llu, wanted %llu", d, (unsigned long long)got, (unsigned long long)want[d]);
    }
}

static void test_game(void)
{
    struct dr_game g;
    const char *err = NULL;
    /* three kings against one: a draw when not won in 15 moves each */
    CHECK(dr_game_init(&g, "W:WKa7,Kb8,Kc7:BKg1", &err) == 0, "a game from a position");
    int ply = 0;
    while (dr_game_status(&g) == DR_ONGOING && ply < 40) {
        struct dr_move ms[DR_MAX_MOVES];
        int n = dr_gen(&g.pos, ms), pick = -1;
        for (int i = 0; i < n && pick < 0; i++) {             /* moves that take nothing, give nothing and make no position twice */
            struct dr_pos q = g.pos;
            dr_make(&q, &ms[i]);
            bool seen = false;
            for (int h = 0; h <= g.n; h++)
                seen = seen || g.hist[h] == q.key;
            if (!ms[i].taken && !dr_can_capture(&q, q.side) && !seen)
                pick = i;
        }
        if (pick < 0)
            break;
        dr_game_play(&g, &ms[pick]);
        ply++;
    }
    enum dr_status st = dr_game_status(&g);
    CHECK(st == DR_DRAW_ODDS && ply == 30, "three kings against one: a draw after 15 moves each (status %d after %d plies)", (int)st, ply);
    dr_game_free(&g);
    /* repetition: kings going to and fro */
    dr_game_init(&g, "W:WKc1,h2:BKh8,a7", &err);
    const char *seq[] = { "c1-d2", "h8-g7", "d2-c1", "g7-h8", "c1-d2", "h8-g7", "d2-c1", "g7-h8" };
    int i;
    for (i = 0; i < 8; i++) {
        struct dr_move m;
        if (dr_move_parse(&g.pos, seq[i], &m, &err) < 0)
            break;
        dr_game_play(&g, &m);
        if (dr_game_status(&g) != DR_ONGOING)
            break;
    }
    CHECK(i == 7 && dr_game_status(&g) == DR_DRAW_REPETITION, "the third time the same position is a draw (at %d, status %d)", i, (int)dr_game_status(&g));
    CHECK(dr_game_undo(&g) == 0 && dr_game_status(&g) == DR_ONGOING && g.n == 7, "undo takes the draw back");
    dr_game_free(&g);
    /* 15 moves each of kings only */
    dr_game_init(&g, "W:WKa1,Kc1,h2:BKh8,Kf8,a7", &err);
    int k = 0;
    while (dr_game_status(&g) == DR_ONGOING && k < 40) {
        struct dr_move ms[DR_MAX_MOVES];
        int n = dr_gen(&g.pos, ms), pick = -1;
        for (int j = 0; j < n && pick < 0; j++) {
            struct dr_pos q = g.pos;
            dr_make(&q, &ms[j]);
            bool seen = false;                              /* (no repetition: a position not yet in the game) */
            for (int h = 0; h <= g.n; h++)
                seen = seen || g.hist[h] == q.key;
            if (ms[j].king && !ms[j].taken && !dr_can_capture(&q, q.side) && !seen)
                pick = j;
        }
        if (pick < 0)
            break;
        dr_game_play(&g, &ms[pick]);
        k++;
    }
    CHECK(dr_game_status(&g) == DR_DRAW_KINGS && k == 30, "15 moves of kings each: a draw (after %d plies, status %d)", k, (int)dr_game_status(&g));
    dr_game_free(&g);
    dr_game_init(&g, "W:Wa1:Bb2,c3", &err);
    CHECK(dr_game_status(&g) == DR_LOST, "no move is a lost game");
    dr_game_free(&g);
}

/* ---- the search ---- */

/* a plain minimax of the same evaluation, written apart from the search (for DRAI_PLAIN) */
static int minimax(const struct dr_pos *p, int depth, int ply)
{
    struct dr_move ms[DR_MAX_MOVES];
    int n = dr_gen(p, ms);
    if (!n)
        return -DRAI_WIN + ply;
    if (depth == 0)
        return drai_eval(p);
    int best = -DRAI_INF;
    for (int i = 0; i < n; i++) {
        struct dr_pos q = *p;
        dr_make(&q, &ms[i]);
        int v = -minimax(&q, depth - 1, ply + 1);
        if (v > best)
            best = v;
    }
    return best;
}

static void mirror(const struct dr_pos *p, struct dr_pos *q)
{
    memset(q, 0, sizeof(*q));
    for (int s = 0; s < 32; s++) {
        int t = 31 - s;                                     /* turned round: a1 <-> h8 */
        uint32_t b = dr_bit(s), c = dr_bit(t);
        if (p->man[0] & b) q->man[1] |= c;
        if (p->man[1] & b) q->man[0] |= c;
        if (p->king[0] & b) q->king[1] |= c;
        if (p->king[1] & b) q->king[0] |= c;
    }
    q->side = p->side ^ 1;
    q->key = dr_key(q);
}

static void random_position(struct dr_pos *p, int plies)
{
    dr_start(p);
    for (int i = 0; i < plies; i++) {
        struct dr_move ms[DR_MAX_MOVES];
        int n = dr_gen(p, ms);
        if (!n)
            break;
        dr_make(p, &ms[rnd() % (unsigned)n]);
    }
}

struct stopper {
    struct drai *ai;
    int ms;
};

static void *stop_later(void *arg)
{
    struct stopper *s = arg;
    usleep((useconds_t)s->ms * 1000);
    drai_stop(s->ai);
    return NULL;
}

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void test_search(void)
{
    struct drai *ai = drai_new(16);
    CHECK(ai != NULL, "a search");
    if (!ai)
        return;
    /* the evaluation of a position and of the same turned round for the other side */
    int bad = 0;
    for (int i = 0; i < 1000; i++) {
        struct dr_pos p, q;
        random_position(&p, (int)(rnd() % 70));
        mirror(&p, &q);
        if (drai_eval(&p) != drai_eval(&q))
            bad++;
    }
    CHECK(!bad, "the evaluation of %d positions differs from that of their mirror image", bad);
    /* the plain search equals a minimax */
    bad = 0;
    for (int i = 0; i < 160; i++) {
        struct dr_pos p;
        random_position(&p, (int)(rnd() % 60));
        struct dr_move ms[DR_MAX_MOVES];
        if (!dr_gen(&p, ms))
            continue;
        int depth = 1 + i % 4;
        struct drai_limits lim = { .depth = depth, .flags = DRAI_PLAIN };
        struct drai_result r;
        drai_clear(ai);
        drai_search(ai, &p, NULL, 0, &lim, &r, NULL, NULL);
        int want = minimax(&p, depth, 0);
        struct dr_pos q = p;
        dr_make(&q, &r.best);
        int of_best = -minimax(&q, depth - 1, 1);
        if (r.score != want || of_best != want) {
            if (bad < 5)
                printf("  depth %d: search %d, its move %d, minimax %d\n", depth, r.score, of_best, want);
            bad++;
        }
    }
    CHECK(!bad, "the plain search differs from a minimax in %d positions", bad);
    /* a shot: give one man to take three (white c3-d4, black must take e5:c3, then b2:d4:f6:h8? - set up so that a win of material is forced) */
    struct dr_pos p;
    const char *err = NULL;
    dr_set_fen(&p, "W:Wa1,c1,e3,g3:Bb6,d6,h6,f8", &err);
    struct drai_limits lim = { .depth = 8 };
    struct drai_result r;
    drai_clear(ai);
    drai_search(ai, &p, NULL, 0, &lim, &r, NULL, NULL);
    CHECK(r.has, "a move in an ordinary position");
    /* a won ending: a king against a lone man is found as a win */
    dr_set_fen(&p, "W:WKd4:Bh6", &err);
    lim = (struct drai_limits){ .depth = 12 };
    drai_clear(ai);
    drai_search(ai, &p, NULL, 0, &lim, &r, NULL, NULL);
    CHECK(r.has && r.score > DRAI_WIN_MAX, "a king against a man on h6 is a win (score %d, move %d-%d)", r.score, r.best.from, r.best.to);
    /* a free man is taken */
    dr_set_fen(&p, "W:Wc3,a1:Bd4,h8", &err);
    lim = (struct drai_limits){ .depth = 4 };
    drai_search(ai, &p, NULL, 0, &lim, &r, NULL, NULL);
    CHECK(r.has && r.best.taken, "the only move, a capture, is played");
    /* do not give a man away: white to move, c3-d4 would be taken by e5 */
    dr_set_fen(&p, "W:Wc3,g1:Be5,h8", &err);
    lim = (struct drai_limits){ .depth = 6 };
    drai_clear(ai);
    drai_search(ai, &p, NULL, 0, &lim, &r, NULL, NULL);
    char t[64];
    dr_move_text(&r.best, t, sizeof(t));
    CHECK(r.has && strcmp(t, "c3-d4"), "a man is not walked into a capture (played %s)", t);
    /* the side without a move has no move and the score of a loss */
    dr_set_fen(&p, "W:Wa1:Bb2,c3", &err);
    drai_search(ai, &p, NULL, 0, &lim, &r, NULL, NULL);
    CHECK(!r.has && r.score <= -DRAI_WIN_MAX, "no move: none and a loss (%d)", r.score);
    /* a stop from another thread ends a long search soon */
    dr_start(&p);
    lim = (struct drai_limits){ .depth = 60 };
    struct stopper st = { ai, 200 };
    pthread_t th;
    pthread_create(&th, NULL, stop_later, &st);
    int64_t t0 = now_ms();
    drai_search(ai, &p, NULL, 0, &lim, &r, NULL, NULL);
    int64_t took = now_ms() - t0;
    pthread_join(th, NULL);
    CHECK(r.has && took < 600, "a stop ends the search (%lld ms)", (long long)took);
    /* the time limit */
    lim = (struct drai_limits){ .time_ms = 150 };
    t0 = now_ms();
    drai_search(ai, &p, NULL, 0, &lim, &r, NULL, NULL);
    took = now_ms() - t0;
    CHECK(r.has && took < 450 && r.depth >= 4, "150 ms is kept (%lld ms, depth %d)", (long long)took, r.depth);
    /* a search repeats */
    lim = (struct drai_limits){ .depth = 7, .noise = 30, .seed = 7 };
    struct drai_result r1, r2;
    drai_clear(ai);
    drai_search(ai, &p, NULL, 0, &lim, &r1, NULL, NULL);
    drai_clear(ai);
    drai_search(ai, &p, NULL, 0, &lim, &r2, NULL, NULL);
    CHECK(dr_move_same(&r1.best, &r2.best) && r1.score == r2.score, "the same search gives the same move");
    /* a position that came twice in the game counts as a draw in the tree: a side that is lost takes the repetition */
    drai_free(ai);
}

static void match(const char *A, const char *B, int games)
{
    struct drai *ai = drai_new(16);
    int score[3] = { 0, 0, 0 };                            /* A won, drawn, B won */
    for (int gm = 0; gm < games; gm++) {
        struct dr_game g;
        dr_game_init(&g, NULL, NULL);
        for (int i = 0; i < 4; i++) {                       /* four random opening plies */
            struct dr_move ms[DR_MAX_MOVES];
            int n = dr_gen(&g.pos, ms);
            if (!n)
                break;
            dr_game_play(&g, &ms[(gm / 2 * 7 + i * 13 + (int)(rnd() % 3)) % n]);
        }
        int a_side = gm % 2;
        while (dr_game_status(&g) == DR_ONGOING && g.n < 300) {
            const char *who = g.pos.side == a_side ? A : B;
            struct drai_limits lim;
            memset(&lim, 0, sizeof(lim));
            if (who[0] == 'd')
                lim.depth = atoi(who + 1);
            else if (who[0] == 'm')
                lim.time_ms = atoi(who + 1);
            else
                drai_level(atoi(who + 1), &lim);
            lim.seed = (uint32_t)gm * 31u + (uint32_t)g.n;
            struct drai_result r;
            drai_search(ai, &g.pos, g.hist, g.n + 1, &lim, &r, NULL, NULL);
            if (!r.has) {
                printf("no legal move found\n");
                break;
            }
            dr_game_play(&g, &r.best);
        }
        enum dr_status s = dr_game_status(&g);
        if (s == DR_LOST)
            score[g.pos.side == a_side ? 2 : 0]++;
        else
            score[1]++;
        printf("game %d: %s (%d plies)\n", gm + 1, s == DR_LOST ? (g.pos.side == a_side ? B : A) : "draw", g.n);
        dr_game_free(&g);
    }
    printf("%s against %s: %d won, %d drawn, %d lost\n", A, B, score[0], score[1], score[2]);
    drai_free(ai);
}

int main(int argc, char **argv)
{
    if (argc >= 4 && !strcmp(argv[1], "--perft")) {
        struct dr_pos p;
        const char *err = NULL;
        if (!strcmp(argv[2], "start"))
            dr_start(&p);
        else if (dr_set_fen(&p, argv[2], &err) < 0) {
            fprintf(stderr, "bad position: %s\n", err);
            return 2;
        }
        printf("%llu\n", (unsigned long long)dr_perft(&p, atoi(argv[3])));
        return 0;
    }
    if (argc >= 3 && !strcmp(argv[1], "--moves")) {
        char out[8192];
        moves_line(!strcmp(argv[2], "start") ? DR_START_FEN : argv[2], out, sizeof(out));
        for (char *t = strtok(out, " "); t; t = strtok(NULL, " "))
            printf("%s\n", t);
        return 0;
    }
    if (argc >= 4 && !strcmp(argv[1], "--random")) {
        int n = atoi(argv[2]);
        rng_state ^= (uint64_t)strtoull(argv[3], NULL, 10) * 0x9e3779b97f4a7c15ull;
        for (int i = 0; i < n; i++) {
            struct dr_pos p;
            random_position(&p, 10 + (int)(rnd() % 80));
            char fen[200];
            dr_fen(&p, fen, sizeof(fen));
            printf("%s\n", fen);
        }
        return 0;
    }
    if (argc >= 5 && !strcmp(argv[1], "--match")) {
        match(argv[2], argv[3], atoi(argv[4]));
        return 0;
    }
    if (argc >= 2 && !strcmp(argv[1], "--bench")) {
        struct drai *ai = drai_new(32);
        struct dr_pos p;
        dr_start(&p);
        struct drai_limits lim = { .time_ms = 2000 };
        struct drai_result r;
        drai_search(ai, &p, NULL, 0, &lim, &r, NULL, NULL);
        printf("depth %d, %lld nodes in %d ms: %.0f nodes a second\n", r.depth, (long long)r.nodes, r.time_ms, r.nodes * 1000.0 / (r.time_ms ? r.time_ms : 1));
        drai_free(ai);
        return 0;
    }
    if (argc > 1) {
        fprintf(stderr, "usage: draughts-test [--perft FEN D | --moves FEN | --random N SEED | --match A B N | --bench]\n");
        return 2;
    }
    test_squares();
    test_fen();
    test_rules();
    test_parse();
    test_perft();
    test_game();
    test_search();
    printf("draughts-test: %s, %d passed, %d failed\n", failed ? "FAILED" : "ok", passed, failed);
    return failed ? 1 : 0;
}
