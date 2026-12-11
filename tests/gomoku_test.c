/* gomoku_test - the rules and the computer player of client/gomoku.c.
 *
 *   build/gomoku-test                     the checks
 *   build/gomoku-test --match A B N       N games of A against B (dN = depth N, mN = N ms a move, LN = level N), sides taken in turn
 *   build/gomoku-test --bench             nodes a second
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "gomoku.h"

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

static uint64_t rng = 0x1234567;
static uint32_t rnd(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return (uint32_t)rng;
}

/* "h8 i9 h9 ..." played in turn (Black first) */
static int play_list(struct gm_game *g, const char *list)
{
    char buf[1024];
    snprintf(buf, sizeof(buf), "%s", list);
    for (char *t = strtok(buf, " "); t; t = strtok(NULL, " "))
        if (gm_play(g, gm_parse(t)) < 0)
            return -1;
    return 0;
}

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* the lines of four of colour c with nothing of the other, counted from the board alone */
static int fours_brute(const struct gm_game *g, int c)
{
    static const int D[4][2] = { { 1, 0 }, { 0, 1 }, { 1, 1 }, { 1, -1 } };
    int n = 0;
    for (int d = 0; d < 4; d++)
        for (int y = 0; y < GM_N; y++)
            for (int x = 0; x < GM_N; x++) {
                if (gm_at(x + 4 * D[d][0], y + 4 * D[d][1]) < 0)
                    continue;
                int m = 0, o = 0;
                for (int k = 0; k < 5; k++) {
                    int v = g->b[gm_at(x + k * D[d][0], y + k * D[d][1])];
                    m += v == c;
                    o += v == 3 - c;
                }
                n += m == 4 && !o;
            }
    return n;
}

static void test_rules(void)
{
    char nm[4];
    gm_name(gm_at(7, 7), nm);
    CHECK(!strcmp(nm, "h8"), "the middle is h8 (%s)", nm);
    gm_name(GM_CELLS - 1, nm);
    CHECK(!strcmp(nm, "o15") && gm_parse("o15") == GM_CELLS - 1 && gm_parse("a1") == 0 && gm_parse("h8") == 112, "names both ways");
    CHECK(gm_parse("p1") < 0 && gm_parse("a16") < 0 && gm_parse("a0") < 0 && gm_parse("a") < 0 && gm_parse("a1x") < 0 && gm_parse("a20") < 0, "not names");

    struct gm_game g;
    gm_init(&g, GM_FREESTYLE);
    CHECK(play_list(&g, "a1 a3 b1 b3 c1 c3 d1 d3") == 0 && !g.winner, "four in a row is not yet a win");
    CHECK(gm_play(&g, gm_parse("e1")) == 0 && g.winner == GM_BLACK && g.win_from == gm_parse("a1") && g.win_to == gm_parse("e1"), "five along the edge (%d %d)",
          g.win_from, g.win_to);
    CHECK(gm_play(&g, gm_parse("o15")) < 0, "no move after the end");
    CHECK(gm_play(&g, gm_parse("a1")) < 0, "a taken point");
    gm_undo(&g);
    CHECK(!g.winner && g.side == GM_BLACK && g.n == 8, "taken back");

    gm_init(&g, GM_FREESTYLE);                                          /* a column for White, a diagonal and the other diagonal */
    play_list(&g, "a1 o1 c1 o2 e1 o3 g1 o4 i1 o5");
    CHECK(g.winner == GM_WHITE && g.win_from == gm_parse("o1") && g.win_to == gm_parse("o5"), "White's column on the right edge");
    gm_init(&g, GM_FREESTYLE);
    play_list(&g, "k11 a15 l12 b15 m13 c15 n14 d15 o15");
    CHECK(g.winner == GM_BLACK, "the diagonal into the corner");
    gm_init(&g, GM_FREESTYLE);
    play_list(&g, "a15 h8 b14 h9 c13 h10 e11 h11 d12");
    CHECK(g.winner == GM_BLACK && g.win_from == gm_parse("a15") && g.win_to == gm_parse("e11"), "the other diagonal, the gap filled last");

    /* six: a win by the free rule, not by the exact one */
    const char *six = "a1 a3 b1 b3 c1 c3 e1 e3 f1 o15 d1";
    gm_init(&g, GM_FREESTYLE);
    play_list(&g, six);
    CHECK(g.winner == GM_BLACK, "six in a row wins freestyle");
    gm_init(&g, GM_EXACT);
    play_list(&g, six);
    CHECK(!g.winner, "six in a row does not win by the exact rule");
    gm_init(&g, GM_EXACT);
    play_list(&g, "a1 a3 b1 b3 c1 c3 d1 o15 e1");
    CHECK(g.winner == GM_BLACK, "exactly five wins by the exact rule");

    /* a full board without five: a draw */
    gm_init(&g, GM_FREESTYLE);
    int bl[GM_CELLS], wh[GM_CELLS], nbl = 0, nwh = 0;
    for (int p = 0; p < GM_CELLS; p++)
        *((gm_x(p) + 2 * gm_y(p)) % 4 < 2 ? &bl[nbl++] : &wh[nwh++]) = p;
    bool ok = nbl == 113 && nwh == 112;
    for (int i = 0; ok && i < GM_CELLS; i++)
        ok = gm_play(&g, i % 2 ? wh[i / 2] : bl[i / 2]) == 0 && (i == GM_CELLS - 1 || !g.winner);
    CHECK(ok && g.winner == GM_DRAW && g.n == GM_CELLS, "a full board is a draw");

    /* random games: the counts kept as stones come and go agree with the board, and taking every stone back gives the empty board */
    struct gm_game empty;
    gm_init(&empty, GM_FREESTYLE);
    int bad = 0;
    for (int game = 0; game < 200; game++) {
        gm_init(&g, GM_FREESTYLE);
        while (!g.winner) {
            int p;
            do
                p = (int)(rnd() % GM_CELLS);
            while (g.b[p]);
            gm_play(&g, p);
            if (g.fours[1] != fours_brute(&g, 1) || g.fours[2] != fours_brute(&g, 2))
                bad++;
        }
        while (g.n)
            gm_undo(&g);
        memset(g.moves, 0, sizeof(g.moves));                            /* (the list of moves keeps what was taken back) */
        if (memcmp(&g, &empty, sizeof(g)))
            bad++;
    }
    CHECK(!bad, "200 random games kept their counts and came back to the empty board (%d wrong)", bad);
}

static int think(struct gmai *ai, const struct gm_game *g, int level, struct gmai_result *r)
{
    struct gmai_limits lim;
    gmai_level(level, &lim);
    gmai_search(ai, g, &lim, r, NULL, NULL);
    return r->move;
}

struct stopper {
    struct gmai *ai;
    int ms;
};
static void *stop_later(void *ud)
{
    struct stopper *s = ud;
    usleep((useconds_t)s->ms * 1000);
    gmai_stop(s->ai);
    return NULL;
}

static void test_ai(void)
{
    struct gmai *ai = gmai_new();
    struct gm_game g;
    struct gmai_result r;
    char nm[4];

    gm_init(&g, GM_FREESTYLE);
    CHECK(think(ai, &g, 6, &r) == gm_parse("h8"), "the first stone in the middle");

    gm_init(&g, GM_FREESTYLE);                                          /* Black: four with one end open -> five */
    play_list(&g, "h8 a1 i8 a2 j8 a4 k8 g8 o15 a3");
    for (int level = 1; level <= gmai_level_count(); level++)
        CHECK(think(ai, &g, level, &r) == gm_parse("l8"), "level %d takes the five", level);

    gm_init(&g, GM_FREESTYLE);                                          /* White has four: Black blocks, at every level */
    play_list(&g, "a1 h8 a3 i8 a5 j8 o15 k8");
    for (int level = 1; level <= gmai_level_count(); level++) {
        int m = think(ai, &g, level, &r);
        CHECK(m == gm_parse("g8") || m == gm_parse("l8"), "level %d blocks a four", level);
    }
    (void)nm;

    gm_init(&g, GM_FREESTYLE);                                          /* an open three of White: Black closes one end from level 3 on */
    play_list(&g, "a1 h8 b3 i8 o15 j8");
    for (int level = 3; level <= gmai_level_count(); level++) {
        int m = think(ai, &g, level, &r);
        CHECK(m == gm_parse("g8") || m == gm_parse("k8") || m == gm_parse("f8") || m == gm_parse("l8"), "level %d stops an open three (played %d)", level, m);
    }

    gm_init(&g, GM_FREESTYLE);                                          /* Black's open three: a win by fours (an open four next) */
    play_list(&g, "h8 a1 i8 a3 j8 o15");
    int v = gmai_vcf(&g, 20000);
    CHECK(v == gm_parse("g8") || v == gm_parse("k8"), "an open three of the side to move is a win by fours (%d)", v);
    gm_init(&g, GM_FREESTYLE);
    play_list(&g, "h8 a1 i8 a3 o15 o14");
    CHECK(gmai_vcf(&g, 20000) < 0, "two stones are no win by fours");

    /* a win by fours that is not an open four: two closed threes that cross on k8 (a double four) */
    gm_init(&g, GM_FREESTYLE);
    play_list(&g, "h8 g8 i8 k12 j8 a1 k9 a3 k10 a5 k11 a7");
    v = gmai_vcf(&g, 50000);
    CHECK(v == gm_parse("k8"), "the double four on k8 is found (%d)", v);
    if (v >= 0) {                                                       /* and it wins against the best defence */
        int moves = 0;
        while (!g.winner && moves < 30) {
            int m = g.side == GM_BLACK ? gmai_vcf(&g, 50000) : think(ai, &g, 6, &r);
            if (m < 0)
                break;
            gm_play(&g, m);
            moves++;
        }
        CHECK(g.winner == GM_BLACK, "the win by fours is played out (%d moves, winner %d)", moves, g.winner);
    }

    /* the search repeats itself, a time limit holds, stop works from a thread */
    gm_init(&g, GM_FREESTYLE);
    play_list(&g, "h8 i9 h9 h10 i8 g8");
    struct gmai_limits lim = { .depth = 4 };
    struct gmai_result r1, r2;
    gmai_clear(ai);
    gmai_search(ai, &g, &lim, &r1, NULL, NULL);
    gmai_clear(ai);
    gmai_search(ai, &g, &lim, &r2, NULL, NULL);
    CHECK(r1.move == r2.move && r1.score == r2.score && r1.nodes == r2.nodes, "a search repeats itself");
    lim = (struct gmai_limits){ .time_ms = 150 };
    int64_t t0 = now_ms();
    gmai_search(ai, &g, &lim, &r, NULL, NULL);
    int64_t took = now_ms() - t0;
    CHECK(r.has && r.move >= 0 && !g.b[r.move] && took < 600, "150 ms took %lld ms", (long long)took);
    lim = (struct gmai_limits){ 0 };
    struct stopper st = { ai, 120 };
    pthread_t th;
    pthread_create(&th, NULL, stop_later, &st);
    t0 = now_ms();
    gmai_search(ai, &g, &lim, &r, NULL, NULL);
    took = now_ms() - t0;
    pthread_join(th, NULL);
    CHECK(r.has && r.move >= 0 && took < 1000, "stopped from a thread after %lld ms", (long long)took);

    /* games of the engine against itself end with legal moves */
    int ends = 0;
    for (int game = 0; game < 4; game++) {
        gm_init(&g, game % 2 ? GM_EXACT : GM_FREESTYLE);
        while (!g.winner) {
            struct gmai_limits l2;
            gmai_level(1 + (g.n + game) % 3, &l2);
            l2.seed = (uint32_t)game;
            gmai_search(ai, &g, &l2, &r, NULL, NULL);
            if (!r.has || gm_play(&g, r.move) < 0)
                break;
        }
        ends += g.winner != 0;
    }
    CHECK(ends == 4, "four games of the engine end (%d)", ends);
    gmai_free(ai);
}

/* ---- --match, --bench ---- */

static void limits_of(const char *spec, struct gmai_limits *lim)
{
    memset(lim, 0, sizeof(*lim));
    if (spec[0] == 'd')
        lim->depth = atoi(spec + 1), lim->vcf = true;
    else if (spec[0] == 'm')
        lim->time_ms = atoi(spec + 1), lim->vcf = true;
    else if (spec[0] == 'L')
        gmai_level(atoi(spec + 1), lim);
}

static int match(const char *A, const char *B, int games)
{
    struct gmai *ai = gmai_new();
    int score[3] = { 0 };                                               /* A won, drawn, A lost */
    for (int game = 0; game < games; game++) {
        struct gm_game g;
        gm_init(&g, GM_FREESTYLE);
        int a_side = game % 2 ? GM_WHITE : GM_BLACK;
        gm_play(&g, gm_at(7, 7));                                       /* a few random opening stones near the middle */
        for (int i = 0; i < 2; i++) {
            int p;
            do
                p = gm_at(5 + (int)(rnd() % 5), 5 + (int)(rnd() % 5));
            while (g.b[p]);
            gm_play(&g, p);
        }
        while (!g.winner) {
            struct gmai_limits lim;
            limits_of(g.side == a_side ? A : B, &lim);
            lim.seed = (uint32_t)game * 7919u + (uint32_t)g.n;
            struct gmai_result r;
            gmai_clear(ai);
            gmai_search(ai, &g, &lim, &r, NULL, NULL);
            if (!r.has || gm_play(&g, r.move) < 0) {
                printf("no legal move\n");
                return 1;
            }
        }
        score[g.winner == GM_DRAW ? 1 : g.winner == a_side ? 0 : 2]++;
        printf("game %d: %s (%d stones)\n", game + 1, g.winner == GM_DRAW ? "draw" : g.winner == a_side ? A : B, g.n);
        fflush(stdout);
    }
    printf("%s against %s: %d won, %d drawn, %d lost\n", A, B, score[0], score[1], score[2]);
    gmai_free(ai);
    return 0;
}

static int bench(void)
{
    struct gmai *ai = gmai_new();
    struct gm_game g;
    gm_init(&g, GM_FREESTYLE);
    play_list(&g, "h8 i9 h9 h10 i8 g8 j8 k8 j9 j10");
    struct gmai_limits lim = { .time_ms = 2000 };
    struct gmai_result r;
    gmai_search(ai, &g, &lim, &r, NULL, NULL);
    char nm[4];
    gm_name(r.move, nm);
    printf("depth %d, %lld nodes in %d ms = %.0f k nodes/s, move %s score %d\n", r.depth, (long long)r.nodes, r.time_ms,
           r.time_ms ? (double)r.nodes / r.time_ms : 0.0, nm, r.score);
    gmai_free(ai);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc >= 5 && !strcmp(argv[1], "--match"))
        return match(argv[2], argv[3], atoi(argv[4]));
    if (argc >= 2 && !strcmp(argv[1], "--bench"))
        return bench();
    test_rules();
    test_ai();
    printf("gomoku-test: %s, %d passed, %d failed\n", failed ? "FAILED" : "ok", passed, failed);
    return failed ? 1 : 0;
}
