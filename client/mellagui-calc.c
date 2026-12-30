/*
 * mellagui-calc: desktop calculator, scientific and programmer's calculator and unit converter (wl_shm + xdg-shell, bitmap font).
 * The modes are on a rail of round drops at the left like the other programs' (wlrail.h: Calculator, Scientific, Programmer, Convert, the Tape,
 * Copy, Paste; Ctrl+1 .. 4, Tab goes round them); with MELLAGUI_RAILS=0 or MELLAGUI_CALC_RAIL=0 they are a row of tabs at the top instead (the tests' layout).
 * Calculator: mouse buttons or keyboard: digits . + - * / % Enter/= Backspace, Esc/c clear.
 * Operators are evaluated left to right, like a pocket calculator (5 + = gives 10); the line above the result shows the sum so far.
 * Round colourful keys like the other MellaGUI programs. Besides the four operations and %:
 *   r  square root      q  square      i  1/x      n  +/-
 *   memory: p = M+, o = M-, m = MR (recall), z = MC (clear); the display shows "M" while something is stored
 *   Ctrl+C copies the number on the display, Ctrl+V pastes a number (the first one found in the clipboard text)
 * Scientific (the window grows to 476 + rail): a whole expression with precedence and brackets, evaluated at = (struct sci, sp_* parser): sin cos tan
 *   and their inverses (2nd), ln log e^x 10^x, x^2 x^3 x^y x^(1/y), sqrt cbrt, 1/x, n!, mod, EE, pi, e, Ans, %; degrees or radians (Deg);
 *   side by side multiplies (2pi, 3(4)); an open bracket closes at the end; the answer shows as it is typed. Keys: digits + - * / ^ ( ) ! %,
 *   s c t = sin cos tan, l = ln, g = log, r = sqrt, q = square, p = pi, e, a = Ans, m = mod, E = EE, i = 1/x, n = minus, d = Deg / Rad.
 * Programmer (520 x 540 + rail): whole numbers of 64 / 32 / 16 / 8 bits (QWORD ...), signed or not, typed in hex, decimal, octal or binary
 *   (F5 .. F8, the HEX DEC OCT BIN keys or a click on a row; the number typed goes with the base); an expression with C's precedence:
 *   | NOR < XOR < & NAND < << >> RoL RoR < + - < * / mod < - NOT; the number in all four bases at once, and its 64 bits, of which a click turns
 *   one over. Keys: 0-9 a-f, + - * / % ( ) & | ^ ~ < (<<) > (>>), n = minus.
 * Convert (client/convert.c): 15 categories (currencies first, length, area, volume, mass, temperature, speed, time, data, energy, power,
 *   pressure, angle, frequency, fuel economy); the category and the two units are chosen in a grid of buttons over the converter (the wheel
 *   over their button steps through them), the From number is typed (and may be a sum), s / the Swap button turns it round, Copy / Ctrl+C
 *   copies the answer. The currencies are the ECB's daily reference rates and BTC / ETH from CoinGecko, fetched with curl in the background
 *   while the currencies are shown and older than an hour (Refresh: now), kept in ~/.cache/mellagui/rates.txt for when there is no network.
 * Tape: every sum ended with = (also the scientific ones and the conversions) is a line; a click on one types its answer again; Clear empties it.
 * Remembered in ~/.config/mellagui/calc.conf (mode, category, units, degrees, tape shown) and calc-tape.txt (the last 200 lines).
 * `mellagui-calc --selftest` runs the engine checks without a display; `--convert VALUE FROM TO` converts on the command line
 * (`--convert 20 EUR USD`), `--rates` fetches the rates now and lists them.
 */
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <inttypes.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "theme.h"
#include "font.h"
#include "keymap.h"
#include "uikit.h"
#include "util.h"
#include "wlclip.h"
#include "wlwin.h"
#include "convert.h"
#include "wlrail.h"
#include "../src/lang.h"

/* ---- engine ---------------------------------------------------------------------------- */

#define ENTRY_MAX 15
#define EXPR_MAX 96

struct calc {
    double acc;
    char op;                    /* pending operator or 0 */
    char entry[ENTRY_MAX + 2];  /* number being typed, valid if have_entry */
    bool have_entry;
    bool error;
    double mem;                 /* the memory (M+ / M- / MR / MC) ... */
    bool has_mem;               /* ... and whether anything is stored */
    char expr[EXPR_MAX];        /* the sum so far, "2 + 3 x " or "2 + 3 =" */
    bool done;                  /* the sum ended with = (or a one-number function): the next digit starts a new one */
};

/* Clears the sum, not the memory. */
static void calc_clear(struct calc *c)
{
    double mem = c->mem;
    bool has = c->has_mem;
    memset(c, 0, sizeof(*c));
    c->mem = mem;
    c->has_mem = has;
}

static void calc_fmt(double v, char *out, size_t n)
{
    snprintf(out, n, "%.10g", v == 0 ? 0.0 : v); /* no "-0" */
}

static void calc_display(const struct calc *c, char *out, size_t n)
{
    if (c->error)
        snprintf(out, n, "Error");
    else if (c->have_entry)
        snprintf(out, n, "%s", c->entry[0] ? c->entry : "0");
    else
        calc_fmt(c->acc, out, n);
}

static double calc_value(const struct calc *c)
{
    return c->have_entry ? atof(c->entry) : c->acc;
}

static void expr_add(struct calc *c, const char *s)
{
    size_t len = strlen(c->expr), add = strlen(s);
    if (len + add >= sizeof(c->expr)) {                                 /* too long: the oldest part goes */
        size_t drop = len + add - (sizeof(c->expr) - 1);
        if (drop > len)
            drop = len;
        memmove(c->expr, c->expr + drop, len - drop + 1);
        len -= drop;
        if (add >= sizeof(c->expr))
            add = sizeof(c->expr) - 1;
    }
    memcpy(c->expr + len, s, add);
    c->expr[len + add] = 0;
}

static void calc_digit(struct calc *c, char ch)
{
    if (c->error)
        calc_clear(c);
    if (c->done) {                                                      /* a new sum */
        c->expr[0] = 0;
        c->done = false;
    }
    if (!c->have_entry) {
        c->entry[0] = 0;
        c->have_entry = true;
    }
    size_t len = strlen(c->entry);
    if (ch == '.') {
        if (strchr(c->entry, '.'))
            return;
        if (len == 0 || (len == 1 && c->entry[0] == '-')) {
            if (len + 1 >= ENTRY_MAX)
                return;
            c->entry[len++] = '0';
        }
    }
    if (len >= ENTRY_MAX)
        return;
    if (ch != '.' && !strcmp(c->entry, "0"))
        len = 0; /* no leading zeros */
    else if (ch != '.' && !strcmp(c->entry, "-0"))
        len = 1;
    c->entry[len] = ch;
    c->entry[len + 1] = 0;
}

static void calc_apply(struct calc *c, double rhs)
{
    switch (c->op) {
    case '+': c->acc += rhs; break;
    case '-': c->acc -= rhs; break;
    case '*': c->acc *= rhs; break;
    case '/':
        if (rhs == 0)
            c->error = true;
        else
            c->acc /= rhs;
        break;
    default: c->acc = rhs;
    }
    if (!isfinite(c->acc))
        c->error = true;
}

static char op_char(char op)
{
    return op == '*' ? 'x' : op;
}

static void calc_operator(struct calc *c, char op)
{
    if (c->error)
        return;
    if (c->done) {                                                      /* carry on from the result */
        c->expr[0] = 0;
        c->done = false;
    }
    char sym[8], num[ENTRY_MAX + 4];
    if (c->have_entry) {
        snprintf(num, sizeof(num), "%s", c->entry[0] ? c->entry : "0");
        calc_apply(c, atof(c->entry));
        c->have_entry = false;
        expr_add(c, num);
    } else if (c->op && c->expr[0]) {                                   /* a second operator replaces the first */
        size_t len = strlen(c->expr);
        if (len >= 2)
            c->expr[len - 2] = op_char(op);
        c->op = op;
        return;
    } else {
        calc_fmt(c->acc, num, sizeof(num));
        expr_add(c, num);
    }
    snprintf(sym, sizeof(sym), " %c ", op_char(op));
    expr_add(c, sym);
    c->op = op;
}

static void calc_equals(struct calc *c)
{
    if (c->error)
        return;
    if (c->have_entry) {
        char num[ENTRY_MAX + 4];
        snprintf(num, sizeof(num), "%s", c->entry[0] ? c->entry : "0");
        calc_apply(c, atof(c->entry));
        c->have_entry = false;
        if (!c->error) {
            expr_add(c, num);
            expr_add(c, " =");
            c->done = true;
        }
    } else if (c->op) {                                                 /* "5 + =": the number on the display is used twice, like a pocket calculator: 10 */
        char num[ENTRY_MAX + 4];
        calc_fmt(c->acc, num, sizeof(num));
        calc_apply(c, c->acc);
        if (!c->error) {
            expr_add(c, num);
            expr_add(c, " =");
            c->done = true;
        }
    }
    c->op = 0;
}

static void calc_negate(struct calc *c)
{
    if (c->error)
        return;
    if (!c->have_entry) {
        c->acc = -c->acc;
    } else if (c->entry[0] == '-') {
        memmove(c->entry, c->entry + 1, strlen(c->entry));
    } else if (strlen(c->entry) < ENTRY_MAX) {
        memmove(c->entry + 1, c->entry, strlen(c->entry) + 1);
        c->entry[0] = '-';
    }
}

static void calc_percent(struct calc *c)
{
    if (c->error)
        return;
    double v = calc_value(c) / 100.0;
    if (c->have_entry) {
        calc_fmt(v, c->entry, sizeof(c->entry));
    } else {
        c->acc = v;
    }
}

/* A function of the number on the display: r = square root, s = square, i = 1/x. */
static void calc_unary(struct calc *c, char fn)
{
    if (c->error)
        return;
    double v = calc_value(c), r = 0;
    const char *name = "";
    switch (fn) {
    case 'r':
        name = "sqrt";
        if (v < 0) {
            c->error = true;
            return;
        }
        r = sqrt(v);
        break;
    case 's':
        name = "sqr";
        r = v * v;
        break;
    default:
        name = "1/";
        if (v == 0) {
            c->error = true;
            return;
        }
        r = 1.0 / v;
        break;
    }
    if (!isfinite(r)) {
        c->error = true;
        return;
    }
    if (!c->op) {                                                       /* alone: the line above shows what was done */
        char num[ENTRY_MAX + 4], line[EXPR_MAX];
        calc_fmt(v, num, sizeof(num));
        if (fn == 'i')
            snprintf(line, sizeof(line), "1/(%s) =", num);
        else
            snprintf(line, sizeof(line), "%s(%s) =", name, num);
        c->expr[0] = 0;
        expr_add(c, line);
        c->done = true;
    }
    if (c->have_entry)
        calc_fmt(r, c->entry, sizeof(c->entry));
    else
        c->acc = r;
}

/* The memory keys: Q = MC, R = MR, M = M+, N = M-. */
static void calc_memory(struct calc *c, char key)
{
    if (c->error)
        return;
    switch (key) {
    case 'Q':
        c->mem = 0;
        c->has_mem = false;
        break;
    case 'R':
        if (c->done) {
            c->expr[0] = 0;
            c->done = false;
        }
        calc_fmt(c->mem, c->entry, sizeof(c->entry));
        c->have_entry = true;
        break;
    default: {
        double v = calc_value(c);
        c->mem += key == 'M' ? v : -v;
        c->has_mem = true;
        if (!c->op && c->have_entry) {                                  /* the next digit starts a new number */
            c->acc = v;
            c->have_entry = false;
        }
        break;
    }
    }
}

static void calc_backspace(struct calc *c)
{
    if (c->error) {
        calc_clear(c);
        return;
    }
    if (!c->have_entry)
        return;
    size_t len = strlen(c->entry);
    if (len)
        c->entry[len - 1] = 0;
    if (!strcmp(c->entry, "-"))
        c->entry[0] = 0;
}

/* Puts the first number found in `text` on the display as if it had been typed. */
static bool calc_paste(struct calc *c, const char *text)
{
    char num[ENTRY_MAX + 2];
    size_t n = 0;
    bool dot = false;
    for (const char *p = text; *p && n == 0; p++) {
        if (!(isdigit((unsigned char)*p) || ((*p == '-' || *p == '.' || *p == ',') && (isdigit((unsigned char)p[1]) || p[1] == '.' || p[1] == ','))))
            continue;
        for (; *p && n < ENTRY_MAX; p++) {
            if (isdigit((unsigned char)*p) || (n == 0 && *p == '-')) {
                num[n++] = *p;
            } else if ((*p == '.' || *p == ',') && !dot) {
                dot = true;
                if (n == 0 || (n == 1 && num[0] == '-'))
                    num[n++] = '0';
                num[n++] = '.';
            } else {
                break;
            }
        }
    }
    if (n == 0)
        return false;
    num[n] = 0;
    if (c->error)
        calc_clear(c);
    if (c->done) {
        c->expr[0] = 0;
        c->done = false;
    }
    snprintf(c->entry, sizeof(c->entry), "%s", num);
    c->have_entry = true;
    return true;
}

/* Feed one key label of the button grid / keyboard ("0".."9", ".", "+", "-", "*", "/", "=", "%", "n"=negate, "<"=backspace, "C",
 * "r" "s" "i" = sqrt, square, 1/x; "Q" "R" "M" "N" = MC, MR, M+, M-). */
static void calc_press(struct calc *c, char key)
{
    switch (key) {
    case '0': case '1': case '2': case '3': case '4': case '5': case '6': case '7': case '8': case '9': case '.':
        calc_digit(c, key);
        break;
    case '+': case '-': case '*': case '/': calc_operator(c, key); break;
    case '=': calc_equals(c); break;
    case '%': calc_percent(c); break;
    case 'n': calc_negate(c); break;
    case '<': calc_backspace(c); break;
    case 'C': calc_clear(c); break;
    case 'r': case 's': case 'i': calc_unary(c, key); break;
    case 'Q': case 'R': case 'M': case 'N': calc_memory(c, key); break;
    }
}

static int selftest_fail;

static void expect(const char *keys, const char *want)
{
    struct calc c;
    char got[64];
    memset(&c, 0, sizeof(c));
    for (const char *k = keys; *k; k++)
        calc_press(&c, *k);
    calc_display(&c, got, sizeof(got));
    if (strcmp(got, want)) {
        fprintf(stderr, "selftest: %s -> '%s', expected '%s'\n", keys, got, want);
        selftest_fail++;
    }
}

static void expect_expr(const char *keys, const char *want)
{
    struct calc c;
    memset(&c, 0, sizeof(c));
    for (const char *k = keys; *k; k++)
        calc_press(&c, *k);
    if (strcmp(c.expr, want)) {
        fprintf(stderr, "selftest: %s -> sum '%s', expected '%s'\n", keys, c.expr, want);
        selftest_fail++;
    }
}

static void expect_paste(const char *text, const char *want)
{
    struct calc c;
    char got[64];
    memset(&c, 0, sizeof(c));
    bool ok = calc_paste(&c, text);
    if (!ok)
        snprintf(got, sizeof(got), "(none)");
    else
        calc_display(&c, got, sizeof(got));
    if (strcmp(got, want)) {
        fprintf(stderr, "selftest: paste '%s' -> '%s', expected '%s'\n", text, got, want);
        selftest_fail++;
    }
}

static int selftest(void)
{
    expect("", "0");
    expect("123", "123");
    expect("007", "7");
    expect("2+3=", "5");
    expect("2+3*4=", "20");            /* left to right */
    expect("9-10=", "-1");
    expect("1/0=", "Error");
    expect("1/0=5", "5");               /* typing clears the error */
    expect("0.1+0.2=", "0.3");
    expect("1.5.5", "1.55");           /* second dot ignored */
    expect(".5", "0.5");
    expect("12<", "1");
    expect("1<<", "0");
    expect("5n", "-5");
    expect("5nn", "5");
    expect("5=n", "-5");                /* negate the result */
    expect("50%", "0.5");
    expect("200+10%=", "200.1");
    expect("2*3=+4=", "10");            /* continue from the result */
    expect("2*3=7", "7");               /* a new number after = starts fresh */
    expect("2+*3=", "6");               /* a second operator replaces the first */
    expect("5+=", "10");                /* "=" right after an operator uses the displayed number twice */
    expect("6*=", "36");
    expect("5-=", "0");
    expect("5/=", "1");
    expect("0/=", "Error");
    expect("12C", "0");
    expect("1234567890123456789", "123456789012345");

    expect("9r", "3");                  /* square root, square, 1/x */
    expect("2r", "1.414213562");
    expect("9nr", "Error");
    expect("5s", "25");
    expect("0.5s", "0.25");
    expect("4i", "0.25");
    expect("0i", "Error");
    expect("0i7", "7");
    expect("16r+4=", "8");              /* a function result goes on in a sum */
    expect("2+9r=", "5");               /* ... or is the second number of one */
    expect("3s*2=", "18");
    expect("5M", "5");                  /* memory: M+ keeps the number on the display */
    expect("5MCR", "5");
    expect("5M3MCR", "8");
    expect("9M5NCR", "4");
    expect("5MQCR", "0");               /* MC forgets it */
    expect("5M7R", "5");                /* MR types the memory */
    expect("5M7+R=", "12");
    expect("5MC7R", "5");               /* C does not clear the memory */
    expect("5M2=R", "5");

    expect_expr("", "");
    expect_expr("2+3=", "2 + 3 =");
    expect_expr("2+3*", "2 + 3 x ");
    expect_expr("2+*3=", "2 x 3 =");
    expect_expr("5=", "5 =");
    expect_expr("5+=", "5 + 5 =");
    expect_expr("2*3=+4=", "6 + 4 =");
    expect_expr("2*3=7", "");           /* a new number: a new sum */
    expect_expr("9r", "sqrt(9) =");
    expect_expr("4i", "1/(4) =");
    expect_expr("2+9r", "2 + ");
    expect_expr("1/0=", "1 / ");
    expect_expr("12C", "");

    expect_paste("42", "42");
    expect_paste("  total: -3.5 EUR", "-3.5");
    expect_paste("1,25", "1.25");
    expect_paste(".5 and 7", "0.5");
    expect_paste("no digits", "(none)");
    expect_paste("1234567890123456789", "123456789012345");
    if (selftest_fail)
        return 1;
    puts("mellagui-calc selftest ok");
    return 0;
}


/* ---- the tape: the sums done, like the paper roll of a printing calculator --------------------------------------------------- */

#define TAPE_MAX 200

struct tape {
    int n;
    char expr[TAPE_MAX][EXPR_MAX];      /* "2 + 3 =", "100 km =" */
    char result[TAPE_MAX][48];          /* "5", "62.14 mi" */
};

static void tape_add(struct tape *t, const char *expr, const char *result)
{
    if (t->n == TAPE_MAX) {                                             /* full: the oldest goes */
        memmove(t->expr[0], t->expr[1], sizeof(t->expr[0]) * (TAPE_MAX - 1));
        memmove(t->result[0], t->result[1], sizeof(t->result[0]) * (TAPE_MAX - 1));
        t->n--;
    }
    snprintf(t->expr[t->n], sizeof(t->expr[0]), "%s", expr);
    snprintf(t->result[t->n], sizeof(t->result[0]), "%s", result);
    for (char *p = t->expr[t->n]; *p; p++)                              /* (one line each in the file) */
        if (*p == '\t' || *p == '\n')
            *p = ' ';
    for (char *p = t->result[t->n]; *p; p++)
        if (*p == '\t' || *p == '\n')
            *p = ' ';
    t->n++;
}

/* What a key did to the sum, for the tape: a sum that has just ended ("2 + 3 =", "sqrt(9) =") gives a line; a lone "5 =" does not. */
static bool calc_finished(const struct calc *c, bool was_done, const char *expr_before, char *expr, size_t en, char *result, size_t rn)
{
    if (!c->done || c->error || (was_done && !strcmp(expr_before, c->expr)))
        return false;
    calc_display(c, result, rn);
    char lone[EXPR_MAX];
    snprintf(lone, sizeof(lone), "%s =", result);
    if (!strcmp(c->expr, lone))
        return false;
    snprintf(expr, en, "%s", c->expr);
    return true;
}

/* ---- the scientific calculator: a whole expression, evaluated at = ------------------------------------------------------------ */

/* The expression is kept in an inner spelling (ASCII: digits . + - * / ^ ( ) ! % E, and names: sin( ... pi e ans mod) as the keys typed it;
 * every key press is one token, so Backspace takes back exactly what one key put in. The display spells it with the real signs. */
#define SCI_MAX 192
#define SCI_TOK 96

struct sci {
    char s[SCI_MAX];
    unsigned char len[SCI_TOK];
    int ntok;
    double ans;                 /* the last answer (Ans) */
    bool deg;                   /* angles in degrees (else radians) */
    bool second;                /* 2nd: the keys' other functions */
    bool done;                  /* = was pressed: `shown` is what was evaluated, `result` its value */
    bool error;
    char shown[SCI_MAX];
    double result;
    bool prog_words;            /* the programmer's tokens: ^ is XOR, & AND ... */
};

struct sci_parse {
    const char *p;
    bool err, deg;
    double ans;
};

static double sp_expr(struct sci_parse *ps);
static double sp_unary(struct sci_parse *ps);

static bool sp_eat(struct sci_parse *ps, const char *w)
{
    size_t n = strlen(w);
    if (strncmp(ps->p, w, n))
        return false;
    ps->p += n;
    return true;
}

static double sp_snap(double v)                                         /* sin(180 deg) is 0, not 1.2e-16 */
{
    return fabs(v) < 1e-14 ? 0 : v;
}

static double sp_trig(struct sci_parse *ps, int fn, double x)
{
    if (ps->deg && fn < 3) {                                            /* the exact values of the multiples of 90 degrees */
        double r = fmod(x, 360.0);
        if (r < 0)
            r += 360;
        if (fmod(r, 90.0) == 0) {
            int q = (int)(r / 90.0);
            static const double s4[4] = { 0, 1, 0, -1 }, c4[4] = { 1, 0, -1, 0 };
            if (fn == 0)
                return s4[q];
            if (fn == 1)
                return c4[q];
            if (c4[q] == 0) {
                ps->err = true;
                return 0;
            }
            return s4[q] / c4[q];
        }
        x = x * M_PI / 180.0;
    }
    double v;
    switch (fn) {
    case 0: v = sin(x); break;
    case 1: v = cos(x); break;
    case 2: v = tan(x); break;
    case 3: case 4:
        if (x < -1 || x > 1) {
            ps->err = true;
            return 0;
        }
        v = fn == 3 ? asin(x) : acos(x);
        break;
    default: v = atan(x); break;
    }
    if (fn >= 3 && ps->deg)
        v = v * 180.0 / M_PI;
    return sp_snap(v);
}

static double sp_func(struct sci_parse *ps, const char *name, double x)
{
    static const char *const trig[] = { "sin", "cos", "tan", "asin", "acos", "atan" };
    for (int i = 0; i < 6; i++)
        if (!strcmp(name, trig[i]))
            return sp_trig(ps, i, x);
    if (!strcmp(name, "sinh")) return sinh(x);
    if (!strcmp(name, "cosh")) return cosh(x);
    if (!strcmp(name, "tanh")) return tanh(x);
    if (!strcmp(name, "abs")) return fabs(x);
    if (!strcmp(name, "cbrt")) return cbrt(x);
    if (!strcmp(name, "ln") || !strcmp(name, "log")) {
        if (x <= 0) {
            ps->err = true;
            return 0;
        }
        return name[1] == 'n' ? log(x) : log10(x);
    }
    if (!strcmp(name, "sqrt")) {
        if (x < 0) {
            ps->err = true;
            return 0;
        }
        return sqrt(x);
    }
    ps->err = true;
    return 0;
}

static bool sp_starts_primary(const char *p)
{
    return isdigit((unsigned char)*p) || *p == '.' || *p == '(' || (islower((unsigned char)*p) && strncmp(p, "mod", 3));
}

static double sp_primary(struct sci_parse *ps)
{
    const char *p = ps->p;
    if (isdigit((unsigned char)*p) || *p == '.') {                      /* digits, a point, E and an exponent */
        char num[64];
        size_t n = 0;
        while ((isdigit((unsigned char)*p) || *p == '.') && n < sizeof(num) - 8)
            num[n++] = *p++;
        if (*p == 'E') {
            num[n++] = *p++;
            if (*p == '-' || *p == '+')
                num[n++] = *p++;
            if (!isdigit((unsigned char)*p)) {
                ps->err = true;
                return 0;
            }
            while (isdigit((unsigned char)*p) && n < sizeof(num) - 1)
                num[n++] = *p++;
        }
        num[n] = 0;
        ps->p = p;
        char *end;
        double v = strtod(num, &end);
        if (*end || !strcmp(num, ".")) {                                 /* "1.2.3" */
            ps->err = true;
            return 0;
        }
        return v;
    }
    if (*p == '(') {
        ps->p++;
        double v = sp_expr(ps);
        if (*ps->p == ')')
            ps->p++;
        else if (*ps->p)                                                 /* (a bracket left open at the end closes by itself) */
            ps->err = true;
        return v;
    }
    if (sp_eat(ps, "pi"))
        return M_PI;
    if (sp_eat(ps, "ans"))
        return ps->ans;
    if (islower((unsigned char)*p)) {
        char name[8];
        size_t n = 0;
        while (islower((unsigned char)p[n]) && n < sizeof(name) - 1) {
            name[n] = p[n];
            n++;
        }
        name[n] = 0;
        if (p[n] == '(') {                                               /* a function */
            ps->p = p + n + 1;
            double x = sp_expr(ps);
            if (*ps->p == ')')
                ps->p++;
            else if (*ps->p)
                ps->err = true;
            return sp_func(ps, name, x);
        }
        if (*p == 'e') {                                                 /* Euler's number */
            ps->p = p + 1;
            return M_E;
        }
    }
    ps->err = true;
    return 0;
}

static double sp_postfix(struct sci_parse *ps)
{
    double v = sp_primary(ps);
    for (;;) {
        if (*ps->p == '!') {
            ps->p++;
            if (v < 0 && v == floor(v)) {
                ps->err = true;
                return 0;
            }
            if (v == floor(v) && v <= 170) {
                double f = 1;
                for (int i = 2; i <= (int)v; i++)
                    f *= i;
                v = f;
            } else {
                v = tgamma(v + 1);
            }
        } else if (*ps->p == '%') {
            ps->p++;
            v /= 100;
        } else {
            return v;
        }
    }
}

static double sp_power(struct sci_parse *ps)
{
    double b = sp_postfix(ps);
    if (*ps->p != '^')
        return b;
    ps->p++;
    double e = sp_unary(ps);                                            /* (to the right: 2^3^2 is 2^9) */
    if (b < 0 && e != floor(e)) {
        double q = 1 / e, odd = fmod(fabs(round(q)), 2.0);              /* the odd roots of a negative number: (-8)^(1/3) = -2 */
        if (fabs(q - round(q)) < 1e-9 && odd == 1)
            return -pow(-b, e);
        ps->err = true;
        return 0;
    }
    if (b == 0 && e < 0) {
        ps->err = true;
        return 0;
    }
    return pow(b, e);
}

static double sp_unary(struct sci_parse *ps)
{
    if (*ps->p == '-') {
        ps->p++;
        return -sp_unary(ps);                                            /* (-2^2 is -4) */
    }
    if (*ps->p == '+') {
        ps->p++;
        return sp_unary(ps);
    }
    return sp_power(ps);
}

static double sp_term(struct sci_parse *ps)
{
    double v = sp_unary(ps);
    while (!ps->err) {
        if (*ps->p == '*' || *ps->p == '/') {
            char op = *ps->p++;
            double r = sp_unary(ps);
            if (op == '*')
                v *= r;
            else if (r == 0)
                ps->err = true;
            else
                v /= r;
        } else if (sp_eat(ps, "mod")) {
            double r = sp_unary(ps);
            if (r == 0) {
                ps->err = true;
            } else {
                double m = fmod(v, r);
                v = m != 0 && (m < 0) != (r < 0) ? m + r : m;
            }
        } else if (sp_starts_primary(ps->p)) {                         /* side by side multiplies: 2pi, 3(4), 2sin(30) */
            v *= sp_unary(ps);
        } else {
            break;
        }
    }
    return v;
}

static double sp_expr(struct sci_parse *ps)
{
    double v = sp_term(ps);
    while (!ps->err && (*ps->p == '+' || *ps->p == '-')) {
        char op = *ps->p++;
        double r = sp_term(ps);
        v = op == '+' ? v + r : v - r;
    }
    return v;
}

static bool sci_eval(const char *s, bool deg, double ans, double *out)
{
    if (!*s)
        return false;
    struct sci_parse ps = { s, false, deg, ans };
    double v = sp_expr(&ps);
    while (*ps.p == ')')                                                 /* (a bracket too many at the end is forgiven) */
        ps.p++;
    if (ps.err || *ps.p || !isfinite(v))
        return false;
    *out = v == 0 ? 0 : v;
    return true;
}

static void sci_fmt(double v, char *out, size_t n)
{
    snprintf(out, n, "%.12g", v == 0 ? 0.0 : v);
}

/* The display's spelling of the inner one, token by token. */
static void sci_spell(const struct sci *c, const char *s, const unsigned char *len, int ntok, char *out, size_t n)
{
    static const struct { const char *in, *out; } SP[] = {
        { "*", "\xc3\x97" }, { "/", "\xc3\xb7" }, { "ans", N_("Ans") }, { "^2", "\xc2\xb2" }, { "^3", "\xc2\xb3" },     /* (the bitmap font has no pi, root or superscript minus) */
        { "mod", N_(" mod ") }, { "^(-1)", "^-1" },
    };
    static const struct { const char *in, *out; } PW[] = {
        { "&", N_(" AND ") }, { "|", N_(" OR ") }, { "^", N_(" XOR ") }, { "~", N_("NOT ") }, { "nand", N_(" NAND ") }, { "nor", N_(" NOR ") }, { "<<", " << " },
        { ">>", " >> " }, { "rol", N_(" RoL ") }, { "ror", N_(" RoR ") }, { "%", N_(" mod ") },
    };
    size_t o = 0;
    out[0] = 0;
    const char *p = s;
    for (int t = 0; t < ntok; t++) {
        char tok[32];
        snprintf(tok, sizeof(tok), "%.*s", (int)len[t], p);
        p += len[t];
        const char *show = tok;
        for (size_t k = 0; k < sizeof(SP) / sizeof(SP[0]); k++)
            if (!strcmp(tok, SP[k].in))
                show = SP[k].out;
        for (size_t k = 0; c->prog_words && k < sizeof(PW) / sizeof(PW[0]); k++)
            if (!strcmp(tok, PW[k].in))
                show = PW[k].out;
        int w = snprintf(out + o, n - o, "%s", show == tok ? show : tr(show));
        if (w < 0 || (size_t)w >= n - o)
            break;
        o += (size_t)w;
    }
}

static void sci_clear(struct sci *c)
{
    c->s[0] = 0;
    c->ntok = 0;
    c->done = c->error = false;
}

static void sci_add(struct sci *c, const char *tok)
{
    size_t have = strlen(c->s), n = strlen(tok);
    if (c->ntok >= SCI_TOK || have + n >= SCI_MAX || n == 0 || n > 255)
        return;
    memcpy(c->s + have, tok, n + 1);
    c->len[c->ntok++] = (unsigned char)n;
}

/* A key that puts `tok` in. Right after = an operator goes on from the answer, anything else starts a new expression. */
static void sci_insert(struct sci *c, const char *tok)
{
    c->error = false;
    if (c->done) {
        sci_clear(c);
        if (strchr("+-*/^!%E", tok[0]) || !strcmp(tok, "mod"))
            sci_add(c, "ans");
    }
    sci_add(c, tok);
}

static void sci_back(struct sci *c)
{
    if (c->done || c->error) {
        sci_clear(c);
        return;
    }
    if (c->ntok == 0)
        return;
    c->ntok--;
    c->s[strlen(c->s) - c->len[c->ntok]] = 0;
}

/* = : true when there was an answer (it becomes Ans). */
static bool sci_equals(struct sci *c)
{
    if (c->done || c->ntok == 0)
        return false;
    double v;
    if (!sci_eval(c->s, c->deg, c->ans, &v)) {
        c->error = true;
        return false;
    }
    sci_spell(c, c->s, c->len, c->ntok, c->shown, sizeof(c->shown));
    c->result = c->ans = v;
    c->done = true;
    return true;
}

/* What the display shows: the expression (or the one evaluated, with " ="), and the answer (a preview while it is typed, "" when it has none yet). */
static void sci_display(const struct sci *c, char *expr, size_t en, char *res, size_t rn, bool *final)
{
    double v;
    *final = c->done;
    if (c->done) {
        snprintf(expr, en, "%.180s =", c->shown);
        sci_fmt(c->result, res, rn);
        return;
    }
    sci_spell(c, c->s, c->len, c->ntok, expr, en);
    if (c->error)
        snprintf(res, rn, "Error");
    else if (c->ntok && sci_eval(c->s, c->deg, c->ans, &v))
        sci_fmt(v, res, rn);
    else
        res[0] = 0;
}

/* ---- the programmer's calculator: whole numbers of 8 .. 64 bits in four bases ----------------------------------------------- */

/* The expression has the scientific calculator's tokens (struct sci's buffer: Backspace, the spelling on the screen): digits 0-9 A-F in the base
 * chosen, + - * / % ( ), & | ^ ~ << >> and the words nand nor rol ror ans. Every value is kept as the bits of the word size (two's complement);
 * signed or not matters for the decimal row, division, mod and >>. */
struct prog {
    struct sci e;               /* the tokens, done / error, the expression evaluated */
    int base;                   /* 16, 10, 8 or 2 */
    int bits;                   /* 64, 32, 16 or 8 */
    bool is_signed;
    uint64_t result, ans;
};

struct prog_parse {
    const char *p;
    bool err;
    int base, bits;
    bool is_signed;
    uint64_t ans;
};

static uint64_t pg_mask(int bits, uint64_t v)
{
    return bits >= 64 ? v : v & ((UINT64_C(1) << bits) - 1);
}

static int64_t pg_signed(int bits, uint64_t v)                          /* the bits read as a two's complement number */
{
    v = pg_mask(bits, v);
    if (bits < 64 && (v >> (bits - 1)) & 1)
        v |= ~UINT64_C(0) << bits;
    return (int64_t)v;
}

static int pg_digit(char ch)
{
    if (ch >= '0' && ch <= '9')
        return ch - '0';
    if (ch >= 'A' && ch <= 'F')
        return ch - 'A' + 10;
    return -1;
}

static uint64_t pg_or(struct prog_parse *ps);

static uint64_t pg_primary(struct prog_parse *ps)
{
    if (pg_digit(*ps->p) >= 0) {
        uint64_t v = 0;
        while (pg_digit(*ps->p) >= 0) {
            int d = pg_digit(*ps->p++);
            if (d >= ps->base || v > (UINT64_MAX - (uint64_t)d) / (uint64_t)ps->base) {   /* a digit the base has not, or more than 64 bits */
                ps->err = true;
                return 0;
            }
            v = v * (uint64_t)ps->base + (uint64_t)d;
        }
        return pg_mask(ps->bits, v);
    }
    if (*ps->p == '(') {
        ps->p++;
        uint64_t v = pg_or(ps);
        if (*ps->p == ')')
            ps->p++;
        else if (*ps->p)
            ps->err = true;
        return v;
    }
    if (!strncmp(ps->p, "ans", 3)) {
        ps->p += 3;
        return pg_mask(ps->bits, ps->ans);
    }
    ps->err = true;
    return 0;
}

static uint64_t pg_unary(struct prog_parse *ps)
{
    if (*ps->p == '-') {
        ps->p++;
        return pg_mask(ps->bits, 0 - pg_unary(ps));
    }
    if (*ps->p == '~') {
        ps->p++;
        return pg_mask(ps->bits, ~pg_unary(ps));
    }
    if (*ps->p == '+') {
        ps->p++;
        return pg_unary(ps);
    }
    return pg_primary(ps);
}

static uint64_t pg_mul(struct prog_parse *ps)
{
    uint64_t v = pg_unary(ps);
    while (!ps->err && (*ps->p == '*' || *ps->p == '/' || *ps->p == '%' || *ps->p == '(' || !strncmp(ps->p, "ans", 3) || pg_digit(*ps->p) >= 0)) {
        char op = *ps->p;
        if (op == '*' || op == '/' || op == '%')
            ps->p++;
        else
            op = '*';                                                     /* side by side: 2(3) */
        uint64_t r = pg_unary(ps);
        if (op == '*') {
            v = pg_mask(ps->bits, v * r);
        } else if (r == 0) {
            ps->err = true;
        } else if (ps->is_signed) {
            int64_t a = pg_signed(ps->bits, v), b = pg_signed(ps->bits, r);
            if (b == -1)                                                  /* (INT64_MIN / -1 would trap) */
                v = pg_mask(ps->bits, op == '/' ? 0 - (uint64_t)a : 0);
            else
                v = pg_mask(ps->bits, (uint64_t)(op == '/' ? a / b : a % b));
        } else {
            v = op == '/' ? v / r : v % r;
        }
    }
    return v;
}

static uint64_t pg_add(struct prog_parse *ps)
{
    uint64_t v = pg_mul(ps);
    while (!ps->err && (*ps->p == '+' || *ps->p == '-')) {
        char op = *ps->p++;
        uint64_t r = pg_mul(ps);
        v = pg_mask(ps->bits, op == '+' ? v + r : v - r);
    }
    return v;
}

static uint64_t pg_shift(struct prog_parse *ps)
{
    uint64_t v = pg_add(ps);
    for (;;) {
        int op = !strncmp(ps->p, "<<", 2) ? 1 : !strncmp(ps->p, ">>", 2) ? 2 : !strncmp(ps->p, "rol", 3) ? 3 : !strncmp(ps->p, "ror", 3) ? 4 : 0;
        if (!op || ps->err)
            return v;
        ps->p += op <= 2 ? 2 : 3;
        uint64_t n = pg_add(ps);
        int b = ps->bits;
        if (op == 1) {
            v = n >= (uint64_t)b ? 0 : pg_mask(b, v << n);
        } else if (op == 2) {
            if (ps->is_signed) {                                         /* arithmetic: the sign comes in from the left */
                int64_t sv = pg_signed(b, v);
                v = pg_mask(b, (uint64_t)(n >= (uint64_t)b ? (sv < 0 ? -1 : 0) : sv >> n));
            } else {
                v = n >= (uint64_t)b ? 0 : v >> n;
            }
        } else {
            unsigned k = (unsigned)(n % (uint64_t)b);
            if (op == 4)
                k = (b - k) % b;
            v = k ? pg_mask(b, (v << k) | (v >> (b - k))) : v;
        }
    }
}

static uint64_t pg_and(struct prog_parse *ps)
{
    uint64_t v = pg_shift(ps);
    for (;;) {
        bool nand = !strncmp(ps->p, "nand", 4);
        if (ps->err || (*ps->p != '&' && !nand))
            return v;
        ps->p += nand ? 4 : 1;
        uint64_t r = pg_shift(ps);
        v = nand ? pg_mask(ps->bits, ~(v & r)) : v & r;
    }
}

static uint64_t pg_xor(struct prog_parse *ps)
{
    uint64_t v = pg_and(ps);
    while (!ps->err && *ps->p == '^') {
        ps->p++;
        v ^= pg_and(ps);
    }
    return v;
}

static uint64_t pg_or(struct prog_parse *ps)
{
    uint64_t v = pg_xor(ps);
    for (;;) {
        bool nor = !strncmp(ps->p, "nor", 3);
        if (ps->err || (*ps->p != '|' && !nor))
            return v;
        ps->p += nor ? 3 : 1;
        uint64_t r = pg_xor(ps);
        v = nor ? pg_mask(ps->bits, ~(v | r)) : v | r;
    }
}

static bool prog_eval(const struct prog *g, const char *s, uint64_t *out)
{
    if (!*s)
        return false;
    struct prog_parse ps = { s, false, g->base, g->bits, g->is_signed, g->ans };
    uint64_t v = pg_or(&ps);
    while (*ps.p == ')')
        ps.p++;
    if (ps.err || *ps.p)
        return false;
    *out = v;
    return true;
}

/* The value in a base: hex and octal and binary as the word's bits, decimal signed or not; `group` puts a space between groups of 4 (3 for octal). */
static void prog_fmt(const struct prog *g, uint64_t v, int base, bool group, char *out, size_t n)
{
    char tmp[80];
    int k = 0;
    v = pg_mask(g->bits, v);
    bool neg = false;
    if (base == 10 && g->is_signed && pg_signed(g->bits, v) < 0) {
        neg = true;
        v = 0 - (uint64_t)pg_signed(g->bits, v);
    }
    int gs = base == 8 ? 3 : base == 10 ? 3 : 4, cnt = 0;
    do {
        if (group && cnt && cnt % gs == 0)
            tmp[k++] = base == 10 ? ',' : ' ';
        tmp[k++] = "0123456789ABCDEF"[v % (uint64_t)base];
        v /= (uint64_t)base;
        cnt++;
    } while (v && k < (int)sizeof(tmp) - 3);
    if (neg)
        tmp[k++] = '-';
    size_t o = 0;
    while (k > 0 && o + 1 < n)
        out[o++] = tmp[--k];
    out[o] = 0;
}

/* The number shown now: the answer after =, else the expression's value while it has one. */
static bool prog_current(const struct prog *g, uint64_t *v)
{
    if (g->e.done) {
        *v = g->result;
        return true;
    }
    return g->e.ntok && prog_eval(g, g->e.s, v);
}

static void prog_clear(struct prog *g)
{
    sci_clear(&g->e);
}

static void prog_insert(struct prog *g, const char *tok)
{
    g->e.error = false;
    if (g->e.done) {
        sci_clear(&g->e);
        if (strchr("+-*/%&|^", tok[0]) || !strcmp(tok, "<<") || !strcmp(tok, ">>") || !strcmp(tok, "nand") || !strcmp(tok, "nor")
            || !strcmp(tok, "rol") || !strcmp(tok, "ror"))
            sci_add(&g->e, "ans");
    }
    sci_add(&g->e, tok);
}

/* The expression becomes this one number (a base or a bit was changed). */
static void prog_set_value(struct prog *g, uint64_t v)
{
    char d[80];
    prog_fmt(g, v, g->base, false, d, sizeof(d));
    sci_clear(&g->e);
    if (g->base == 10 && d[0] == '-') {                                  /* (a negative decimal is typed as minus and the digits) */
        sci_add(&g->e, "-");
        memmove(d, d + 1, strlen(d));
    }
    for (const char *p = d; *p; p++) {
        char one[2] = { *p, 0 };
        sci_add(&g->e, one);
    }
}

static void prog_set_base(struct prog *g, int base)
{
    uint64_t v;
    bool have = !g->e.done && prog_current(g, &v);
    bool empty = !g->e.done && g->e.ntok == 0;
    g->base = base;
    if (have)
        prog_set_value(g, v);
    else if (!g->e.done && !empty)
        prog_clear(g);                                                   /* (half an expression cannot be spelled in another base) */
}

static void prog_set_bits(struct prog *g, int bits)
{
    g->bits = bits;
    g->result = pg_mask(bits, g->result);
    g->ans = pg_mask(bits, g->ans);
    uint64_t v;
    if (!g->e.done && prog_current(g, &v))
        prog_set_value(g, pg_mask(bits, v));
}

static bool prog_equals(struct prog *g)
{
    if (g->e.done || g->e.ntok == 0)
        return false;
    uint64_t v;
    if (!prog_eval(g, g->e.s, &v)) {
        g->e.error = true;
        return false;
    }
    sci_spell(&g->e, g->e.s, g->e.len, g->e.ntok, g->e.shown, sizeof(g->e.shown));
    g->result = g->ans = v;
    g->e.done = true;
    return true;
}

static void expect_conv(const char *cat, double v, const char *from, const char *to, double want)
{
    int c = cv_find_cat(cat), f = cv_find_unit(c, from), t = cv_find_unit(c, to);
    double got = NAN;
    if (f < 0 || t < 0 || !cv_convert(&cv_cats[c].units[f], &cv_cats[c].units[t], v, &got) || fabs(got - want) > 1e-9 * LM_MAX(1.0, fabs(want))) {
        fprintf(stderr, "selftest: %g %s -> %s = %.12g, expected %.12g\n", v, from, to, got, want);
        selftest_fail++;
    }
}

static void expect_tape(const char *keys, const char *want)
{
    struct calc c;
    memset(&c, 0, sizeof(c));
    char got[256] = "", e[EXPR_MAX], r[64];
    for (const char *k = keys; *k; k++) {
        bool was = c.done;
        char before[EXPR_MAX];
        snprintf(before, sizeof(before), "%s", c.expr);
        calc_press(&c, *k);
        if (calc_finished(&c, was, before, e, sizeof(e), r, sizeof(r)))
            snprintf(got + strlen(got), sizeof(got) - strlen(got), "[%s %s]", e, r);
    }
    if (strcmp(got, want)) {
        fprintf(stderr, "selftest: tape of %s -> '%s', expected '%s'\n", keys, got, want);
        selftest_fail++;
    }
}

static int selftest_convert(void)
{
    expect_conv("Length", 1, "mi", "km", 1.609344);
    expect_conv("Length", 12, "in", "ft", 1);
    expect_conv("Length", 1852, "m", "nmi", 1);
    expect_conv("Temperature", 100, "\xc2\xb0" "C", "\xc2\xb0" "F", 212);
    expect_conv("Temperature", -40, "\xc2\xb0" "F", "\xc2\xb0" "C", -40);
    expect_conv("Temperature", 0, "\xc2\xb0" "C", "K", 273.15);
    expect_conv("Temperature", 32, "\xc2\xb0" "F", "K", 273.15);
    expect_conv("Mass", 1, "lb", "g", 453.59237);
    expect_conv("Volume", 1, "gal US", "L", 3.785411784);
    expect_conv("Area", 1, "ha", "m\xc2\xb2", 10000);
    expect_conv("Speed", 36, "km/h", "m/s", 10);
    expect_conv("Data", 1, "GiB", "MB", 1073.741824);
    expect_conv("Data", 8, "bit", "B", 1);
    expect_conv("Energy", 1, "kWh", "MJ", 3.6);
    expect_conv("Pressure", 1, "atm", "hPa", 1013.25);
    expect_conv("Angle", 180, "deg", "rad", M_PI);
    expect_conv("Time", 1.5, "h", "min", 90);
    expect_conv("Fuel economy", 5, "L/100km", "km/L", 20);
    expect_conv("Fuel economy", 20, "km/L", "L/100km", 5);
    expect_conv("Fuel economy", 10, "L/100km", "mpg US", 10 / (1.609344 / 3.785411784));
    {
        int c = cv_find_cat("Fuel economy");
        double out;
        if (cv_convert(&cv_cats[c].units[0], &cv_cats[c].units[1], 0, &out)) {
            fprintf(stderr, "selftest: 0 L/100km has an answer\n");
            selftest_fail++;
        }
    }

    static const char ecb[] = "<?xml version=\"1.0\"?><gesmes:Envelope><Cube><Cube time='2026-12-09'>"
                              "<Cube currency='USD' rate='1.1000'/><Cube currency='JPY' rate='160.5'/><Cube currency='GBP' rate='0.8'/>"
                              "<Cube currency='bad' rate='x'/></Cube></Cube></gesmes:Envelope>\n"
                              "{\"bitcoin\":{\"eur\":80000},\"ethereum\":{\"eur\":2500.5}}";
    struct cv_rates r = { 0 };
    if (!cv_rates_parse(&r, ecb) || r.n != 5 || strcmp(r.date, "2026-12-09")) {
        fprintf(stderr, "selftest: the ECB / CoinGecko text gave %d rates of '%s'\n", r.n, r.date);
        selftest_fail++;
    }
    cv_rates_apply(&r);
    int cur = cv_currency_cat();
    if (cv_cats[cur].n != 6 || strcmp(cv_cats[cur].units[0].sym, "EUR") || strcmp(cv_cats[cur].units[cv_cats[cur].def_to].sym, "USD")
        || strcmp(cv_cats[cur].units[5].sym, "ETH")) {
        fprintf(stderr, "selftest: the currencies are not EUR, the ECB's, the crypto\n");
        selftest_fail++;
    }
    expect_conv("Currency", 10, "EUR", "USD", 11);
    expect_conv("Currency", 11, "USD", "EUR", 10);
    expect_conv("Currency", 0.8, "GBP", "USD", 1.1);
    expect_conv("Currency", 1, "BTC", "EUR", 80000);
    expect_conv("Currency", 40000, "EUR", "BTC", 0.5);
    char s[64];
    cv_format(cur, &cv_cats[cur].units[1], 92.39582371, s, sizeof(s));
    if (strcmp(s, "92.40")) {
        fprintf(stderr, "selftest: money shows as '%s'\n", s);
        selftest_fail++;
    }
    struct cv_rates none = { 0 };
    if (cv_rates_parse(&none, "<html>Too many requests</html>")) {
        fprintf(stderr, "selftest: rates found in an error page\n");
        selftest_fail++;
    }

    expect_tape("2+3=", "[2 + 3 = 5]");
    expect_tape("2+3==", "[2 + 3 = 5]");                 /* a second = does nothing */
    expect_tape("2+3=*2=", "[2 + 3 = 5][5 x 2 = 10]");
    expect_tape("5=", "");                               /* a lone number is no sum */
    expect_tape("9rr", "[sqrt(9) = 3][sqrt(3) = 1.732050808]");
    expect_tape("1/0=", "");
    if (selftest_fail)
        return 1;
    puts("mellagui-calc convert selftest ok");
    return 0;
}

static void expect_sci(const char *expr, bool deg, const char *want)
{
    double v;
    char got[64];
    if (sci_eval(expr, deg, 7, &v))
        sci_fmt(v, got, sizeof(got));
    else
        snprintf(got, sizeof(got), "Error");
    if (strcmp(got, want)) {
        fprintf(stderr, "selftest: %s (%s) = %s, expected %s\n", expr, deg ? "deg" : "rad", got, want);
        selftest_fail++;
    }
}

static void expect_prog(const char *expr, int base, int bits, bool sgn, int show_base, const char *want)
{
    struct prog g = { .base = base, .bits = bits, .is_signed = sgn, .ans = 5 };
    uint64_t v;
    char got[96];
    if (prog_eval(&g, expr, &v))
        prog_fmt(&g, v, show_base, false, got, sizeof(got));
    else
        snprintf(got, sizeof(got), "Error");
    if (strcmp(got, want)) {
        fprintf(stderr, "selftest: %s (base %d, %d bits%s) = %s, expected %s\n", expr, base, bits, sgn ? " signed" : "", got, want);
        selftest_fail++;
    }
}

static int selftest_more(void)
{
    expect_prog("FF&0F", 16, 64, true, 16, "F");                 /* the programmer's calculator */
    expect_prog("F0|0F", 16, 64, true, 16, "FF");
    expect_prog("FF^0F", 16, 64, true, 16, "F0");
    expect_prog("~0", 16, 8, false, 16, "FF");
    expect_prog("~0", 10, 8, true, 10, "-1");
    expect_prog("~0", 10, 64, false, 10, "18446744073709551615");
    expect_prog("1<<4", 10, 64, true, 10, "16");
    expect_prog("1<<8", 10, 8, false, 10, "0");                  /* out of the byte */
    expect_prog("-16>>2", 10, 32, true, 10, "-4");               /* arithmetic when signed */
    expect_prog("-16>>28", 10, 32, false, 16, "F");              /* logical when not */
    expect_prog("81rol1", 16, 8, false, 16, "3");
    expect_prog("81ror1", 16, 8, false, 16, "C0");
    expect_prog("1+2*3", 10, 64, true, 10, "7");                 /* precedence like C */
    expect_prog("1|2&3", 10, 64, true, 10, "3");
    expect_prog("(1+2)*3", 10, 64, true, 2, "1001");
    expect_prog("-7/2", 10, 64, true, 10, "-3");
    expect_prog("-7%3", 10, 64, true, 10, "-1");
    expect_prog("7/0", 10, 64, true, 10, "Error");
    expect_prog("127+1", 10, 8, true, 10, "-128");               /* the byte wraps round */
    expect_prog("777", 8, 64, true, 10, "511");
    expect_prog("8", 8, 64, true, 10, "Error");                  /* no 8 in octal */
    expect_prog("102", 2, 64, true, 10, "Error");
    expect_prog("FFFFFFFFFFFFFFFFF", 16, 64, true, 16, "Error");  /* more than 64 bits */
    expect_prog("FFnand0F", 16, 8, false, 16, "F0");
    expect_prog("1nor2", 10, 8, false, 2, "11111100");
    expect_prog("ans*2", 10, 64, true, 10, "10");
    expect_prog("2(3)", 10, 64, true, 10, "6");
    expect_prog("(-9223372036854775807-1)/-1", 10, 64, true, 10, "-9223372036854775808");
    {
        struct prog g = { .base = 10, .bits = 64, .is_signed = true, .e = { .prog_words = true } };
        char s[96];
        prog_fmt(&g, 0xDEADBEEFu, 16, true, s, sizeof(s));
        if (strcmp(s, "DEAD BEEF")) {
            fprintf(stderr, "selftest: hex in groups is '%s'\n", s);
            selftest_fail++;
        }
        prog_insert(&g, "2"); prog_insert(&g, "5"); prog_insert(&g, "5");
        prog_set_base(&g, 16);                                    /* the number goes with the base */
        if (strcmp(g.e.s, "FF")) {
            fprintf(stderr, "selftest: 255 in hex became '%s'\n", g.e.s);
            selftest_fail++;
        }
        prog_insert(&g, "&"); prog_insert(&g, "F");
        prog_equals(&g);
        char e[SCI_MAX + 8];
        snprintf(e, sizeof(e), "%s", g.e.shown);
        if (strcmp(e, "FF AND F") || g.result != 15) {
            fprintf(stderr, "selftest: FF AND F shows '%s' = %" PRIu64 "\n", e, g.result);
            selftest_fail++;
        }
        prog_set_bits(&g, 8);
        prog_insert(&g, "~"); prog_insert(&g, "ans");             /* NOT Ans in a byte */
        prog_equals(&g);
        if (g.result != 0xF0) {
            fprintf(stderr, "selftest: NOT Ans in a byte = %" PRIu64 "\n", g.result);
            selftest_fail++;
        }
    }
    expect_sci("2+3*4", true, "14");                     /* the scientific calculator: precedence, not left to right */
    expect_sci("(2+3)*4", true, "20");
    expect_sci("2^3^2", true, "512");
    expect_sci("-2^2", true, "-4");
    expect_sci("2^-1", true, "0.5");
    expect_sci("2pi", false, "6.28318530718");
    expect_sci("3(4+1", true, "15");                     /* an open bracket closes at the end */
    expect_sci("sin(30)", true, "0.5");
    expect_sci("sin(180)", true, "0");
    expect_sci("cos(90)", true, "0");
    expect_sci("tan(45)", true, "1");
    expect_sci("tan(90)", true, "Error");
    expect_sci("sin(pi/2)", false, "1");
    expect_sci("asin(1)", true, "90");
    expect_sci("asin(2)", true, "Error");
    expect_sci("ln(e)", true, "1");
    expect_sci("log(1000)", true, "3");
    expect_sci("log(0)", true, "Error");
    expect_sci("10^(2)", true, "100");
    expect_sci("5!", true, "120");
    expect_sci("0!", true, "1");
    expect_sci("(-1)!", true, "Error");
    expect_sci("sqrt(16)+cbrt(27)", true, "7");
    expect_sci("sqrt(-1)", true, "Error");
    expect_sci("(-8)^(1/3)", true, "-2");
    expect_sci("7mod3", true, "1");
    expect_sci("-7mod3", true, "2");
    expect_sci("1.5E3", true, "1500");
    expect_sci("2E-3", true, "0.002");
    expect_sci("50%", true, "0.5");
    expect_sci("ans*2", true, "14");
    expect_sci("1/0", true, "Error");
    expect_sci("1.2.3", true, "Error");
    expect_sci("2*", true, "Error");
    expect_sci("4^(-1)", true, "0.25");
    expect_sci("2^2^-1", true, "1.41421356237");
    {
        struct sci c = { .deg = true };
        sci_insert(&c, "2"); sci_insert(&c, "+"); sci_insert(&c, "3"); sci_equals(&c);
        sci_insert(&c, "*"); sci_insert(&c, "2"); sci_equals(&c);   /* an operator after = goes on from Ans */
        char e[SCI_MAX], r[64];
        bool fin;
        sci_display(&c, e, sizeof(e), r, sizeof(r), &fin);
        if (strcmp(e, "Ans\xc3\x97" "2 =") || strcmp(r, "10") || !fin) {
            fprintf(stderr, "selftest: Ans x 2 shows '%s' '%s'\n", e, r);
            selftest_fail++;
        }
        sci_insert(&c, "sin("); sci_back(&c);                     /* a new expression; Backspace takes the whole token */
        sci_insert(&c, "9"); sci_insert(&c, "^2");
        sci_display(&c, e, sizeof(e), r, sizeof(r), &fin);
        if (strcmp(e, "9\xc2\xb2") || strcmp(r, "81") || fin) {
            fprintf(stderr, "selftest: 9 squared shows '%s' '%s'\n", e, r);
            selftest_fail++;
        }
    }
    return selftest_convert();
}

/* ---- UI --------------------------------------------------------------------------------- */

enum kind { K_DIGIT, K_OP, K_EQUALS, K_CLEAR, K_BACK, K_FUNC, K_MEM, K_UNARY };

struct keydef {
    char key;
    const char *label;
    int row, col, rspan;
    enum kind kind;
};

#define ROWS 7
#define COLS 4
#define PAD 8
#define TAB_H 26
#define TAPE_W 210                      /* the tape at the right, when it is shown */
#define DEFAULT_W 280                   /* the calculator and the converter are this wide (without the rail) */
#define SCI_W 476                       /* the scientific calculator */
#define DEFAULT_H 440                   /* (with the tab row instead of the rail: 34 more) */
#define BOX_H 62                        /* the converter's From and To boxes */
#define MAX_CATS 24

static const struct keydef KEYS[] = {
    { 'Q', "MC", 0, 0, 1, K_MEM },   { 'R', "MR", 0, 1, 1, K_MEM },   { 'M', "M+", 0, 2, 1, K_MEM },  { 'N', "M-", 0, 3, 1, K_MEM },
    { 'r', "sqrt", 1, 0, 1, K_UNARY }, { 's', "x\xc2\xb2", 1, 1, 1, K_UNARY }, { 'i', "1/x", 1, 2, 1, K_UNARY }, { '/', "\xc3\xb7", 1, 3, 1, K_OP },
    { 'C', "C", 2, 0, 1, K_CLEAR },  { '<', "<-", 2, 1, 1, K_BACK },  { '%', "%", 2, 2, 1, K_FUNC },    { '*', "\xc3\x97", 2, 3, 1, K_OP },
    { '7', "7", 3, 0, 1, K_DIGIT },  { '8', "8", 3, 1, 1, K_DIGIT },  { '9', "9", 3, 2, 1, K_DIGIT },   { '-', "-", 3, 3, 1, K_OP },
    { '4', "4", 4, 0, 1, K_DIGIT },  { '5', "5", 4, 1, 1, K_DIGIT },  { '6', "6", 4, 2, 1, K_DIGIT },   { '+', "+", 4, 3, 1, K_OP },
    { '1', "1", 5, 0, 1, K_DIGIT },  { '2', "2", 5, 1, 1, K_DIGIT },  { '3', "3", 5, 2, 1, K_DIGIT },   { '=', "=", 5, 3, 2, K_EQUALS },
    { 'n', "+/-", 6, 0, 1, K_FUNC }, { '0', "0", 6, 1, 1, K_DIGIT },  { '.', ".", 6, 2, 1, K_DIGIT },
};
#define N_KEYS ((int)(sizeof(KEYS) / sizeof(KEYS[0])))

/* The converter's keys: the number in the From box is typed (and may be a sum: 12 x 3). 'y' copies the answer. */
#define CROWS 5
static const struct keydef CKEYS[] = {
    { '7', "7", 0, 0, 1, K_DIGIT },  { '8', "8", 0, 1, 1, K_DIGIT },  { '9', "9", 0, 2, 1, K_DIGIT },   { '/', "\xc3\xb7", 0, 3, 1, K_OP },
    { '4', "4", 1, 0, 1, K_DIGIT },  { '5', "5", 1, 1, 1, K_DIGIT },  { '6', "6", 1, 2, 1, K_DIGIT },   { '*', "\xc3\x97", 1, 3, 1, K_OP },
    { '1', "1", 2, 0, 1, K_DIGIT },  { '2', "2", 2, 1, 1, K_DIGIT },  { '3', "3", 2, 2, 1, K_DIGIT },   { '-', "-", 2, 3, 1, K_OP },
    { '0', "0", 3, 0, 1, K_DIGIT },  { '.', ".", 3, 1, 1, K_DIGIT },  { '=', "=", 3, 2, 1, K_EQUALS },  { '+', "+", 3, 3, 1, K_OP },
    { 'C', "C", 4, 0, 1, K_CLEAR },  { '<', "<-", 4, 1, 1, K_BACK },  { 'n', "+/-", 4, 2, 1, K_FUNC },  { 'y', N_("Copy"), 4, 3, 1, K_MEM },
};
#define N_CKEYS ((int)(sizeof(CKEYS) / sizeof(CKEYS[0])))

/* The scientific keys: three columns of functions at the left, the number keys at the right. A key puts `ins` into the expression (`ins2` with 2nd),
 * or does `act`: '2' 2nd, 'D' degrees / radians, 'C' clear, '<' back, '=' evaluate, 'n' minus. */
#define SROWS 6
#define SCOLS 7
struct skeydef {
    const char *label, *label2;
    const char *ins, *ins2;
    char act;
    int row, col, cspan;
    enum kind kind;
    int rspan;                  /* (0 = 1) */
};
static const struct skeydef SKEYS[] = {
    { "2nd", NULL, NULL, NULL, '2', 0, 0, 1, K_UNARY, 0 },       { N_("Deg"), NULL, NULL, NULL, 'D', 0, 1, 1, K_MEM, 0 },
    { "pi", NULL, "pi", NULL, 0, 0, 2, 1, K_FUNC, 0 },
    { "sin", "asin", "sin(", "asin(", 0, 1, 0, 1, K_FUNC, 0 },  { "cos", "acos", "cos(", "acos(", 0, 1, 1, 1, K_FUNC, 0 },
    { "tan", "atan", "tan(", "atan(", 0, 1, 2, 1, K_FUNC, 0 },
    { "ln", "e^x", "ln(", "e^(", 0, 2, 0, 1, K_FUNC, 0 },       { "log", "10^x", "log(", "10^(", 0, 2, 1, 1, K_FUNC, 0 },
    { "e", NULL, "e", NULL, 0, 2, 2, 1, K_FUNC, 0 },
    { "x\xc2\xb2", "x\xc2\xb3", "^2", "^3", 0, 3, 0, 1, K_FUNC, 0 },  { "x^y", "x^1/y", "^", "^(1/", 0, 3, 1, 1, K_FUNC, 0 },
    { "sqrt", "cbrt", "sqrt(", "cbrt(", 0, 3, 2, 1, K_FUNC, 0 },
    { "1/x", NULL, "^(-1)", NULL, 0, 4, 0, 1, K_FUNC, 0 },      { "n!", NULL, "!", NULL, 0, 4, 1, 1, K_FUNC, 0 },
    { "+/-", NULL, NULL, NULL, 'n', 4, 2, 1, K_FUNC, 0 },
    { N_("Ans"), NULL, "ans", NULL, 0, 5, 0, 1, K_MEM, 0 },         { "EE", NULL, "E", NULL, 0, 5, 1, 1, K_FUNC, 0 },
    { "mod", NULL, "mod", NULL, 0, 5, 2, 1, K_OP, 0 },
    { "C", NULL, NULL, NULL, 'C', 0, 3, 1, K_CLEAR, 0 },        { "<-", NULL, NULL, NULL, '<', 0, 4, 1, K_BACK, 0 },
    { "(", NULL, "(", NULL, 0, 0, 5, 1, K_FUNC, 0 },            { ")", NULL, ")", NULL, 0, 0, 6, 1, K_FUNC, 0 },
    { "7", NULL, "7", NULL, 0, 1, 3, 1, K_DIGIT, 0 },  { "8", NULL, "8", NULL, 0, 1, 4, 1, K_DIGIT, 0 },  { "9", NULL, "9", NULL, 0, 1, 5, 1, K_DIGIT, 0 },
    { "\xc3\xb7", NULL, "/", NULL, 0, 1, 6, 1, K_OP, 0 },
    { "4", NULL, "4", NULL, 0, 2, 3, 1, K_DIGIT, 0 },  { "5", NULL, "5", NULL, 0, 2, 4, 1, K_DIGIT, 0 },  { "6", NULL, "6", NULL, 0, 2, 5, 1, K_DIGIT, 0 },
    { "\xc3\x97", NULL, "*", NULL, 0, 2, 6, 1, K_OP, 0 },
    { "1", NULL, "1", NULL, 0, 3, 3, 1, K_DIGIT, 0 },  { "2", NULL, "2", NULL, 0, 3, 4, 1, K_DIGIT, 0 },  { "3", NULL, "3", NULL, 0, 3, 5, 1, K_DIGIT, 0 },
    { "-", NULL, "-", NULL, 0, 3, 6, 1, K_OP, 0 },
    { "0", NULL, "0", NULL, 0, 4, 3, 1, K_DIGIT, 0 },  { ".", NULL, ".", NULL, 0, 4, 4, 1, K_DIGIT, 0 },  { "%", NULL, "%", NULL, 0, 4, 5, 1, K_FUNC, 0 },
    { "+", NULL, "+", NULL, 0, 4, 6, 1, K_OP, 0 },
    { "=", NULL, NULL, NULL, '=', 5, 3, 4, K_EQUALS, 0 },
};
#define N_SKEYS ((int)(sizeof(SKEYS) / sizeof(SKEYS[0])))

/* The programmer's keys: the logic at the left, the sixteen digits at the right. act: 'C' 'n' '<' '=' as above, 'W' the word size, 'S' signed or
 * not, 'H' 'D' 'O' 'B' the base. A digit the base has not is dimmed. */
#define PROWS 6
#define PCOLS 8
#define PROG_W 520
#define PROG_H 540
static const struct skeydef PKEYS[] = {
    { "AC", NULL, NULL, NULL, 'C', 0, 0, 1, K_CLEAR, 0 },   { "<-", NULL, NULL, NULL, '<', 0, 1, 1, K_BACK, 0 },
    { "(", NULL, "(", NULL, 0, 0, 2, 1, K_FUNC, 0 },        { ")", NULL, ")", NULL, 0, 0, 3, 1, K_FUNC, 0 },
    { "AND", NULL, "&", NULL, 0, 1, 0, 1, K_OP, 0 },        { "OR", NULL, "|", NULL, 0, 1, 1, 1, K_OP, 0 },
    { "XOR", NULL, "^", NULL, 0, 1, 2, 1, K_OP, 0 },        { "NOT", NULL, "~", NULL, 0, 1, 3, 1, K_OP, 0 },
    { "NAND", NULL, "nand", NULL, 0, 2, 0, 1, K_OP, 0 },    { "NOR", NULL, "nor", NULL, 0, 2, 1, 1, K_OP, 0 },
    { "<<", NULL, "<<", NULL, 0, 2, 2, 1, K_UNARY, 0 },     { ">>", NULL, ">>", NULL, 0, 2, 3, 1, K_UNARY, 0 },
    { "mod", NULL, "%", NULL, 0, 3, 0, 1, K_OP, 0 },        { N_("RoL"), NULL, "rol", NULL, 0, 3, 1, 1, K_UNARY, 0 },
    { N_("RoR"), NULL, "ror", NULL, 0, 3, 2, 1, K_UNARY, 0 },   { N_("Ans"), NULL, "ans", NULL, 0, 3, 3, 1, K_MEM, 0 },
    { "QWORD", NULL, NULL, NULL, 'W', 4, 0, 2, K_FUNC, 0 }, { N_("Signed"), NULL, NULL, NULL, 'S', 4, 2, 2, K_FUNC, 0 },
    { "HEX", NULL, NULL, NULL, 'H', 5, 0, 1, K_FUNC, 0 },   { "DEC", NULL, NULL, NULL, 'D', 5, 1, 1, K_FUNC, 0 },
    { "OCT", NULL, NULL, NULL, 'O', 5, 2, 1, K_FUNC, 0 },   { "BIN", NULL, NULL, NULL, 'B', 5, 3, 1, K_FUNC, 0 },
    { "D", NULL, "D", NULL, 0, 0, 4, 1, K_DIGIT, 0 }, { "E", NULL, "E", NULL, 0, 0, 5, 1, K_DIGIT, 0 }, { "F", NULL, "F", NULL, 0, 0, 6, 1, K_DIGIT, 0 },
    { "\xc3\xb7", NULL, "/", NULL, 0, 0, 7, 1, K_OP, 0 },
    { "A", NULL, "A", NULL, 0, 1, 4, 1, K_DIGIT, 0 }, { "B", NULL, "B", NULL, 0, 1, 5, 1, K_DIGIT, 0 }, { "C", NULL, "C", NULL, 0, 1, 6, 1, K_DIGIT, 0 },
    { "\xc3\x97", NULL, "*", NULL, 0, 1, 7, 1, K_OP, 0 },
    { "7", NULL, "7", NULL, 0, 2, 4, 1, K_DIGIT, 0 }, { "8", NULL, "8", NULL, 0, 2, 5, 1, K_DIGIT, 0 }, { "9", NULL, "9", NULL, 0, 2, 6, 1, K_DIGIT, 0 },
    { "-", NULL, "-", NULL, 0, 2, 7, 1, K_OP, 0 },
    { "4", NULL, "4", NULL, 0, 3, 4, 1, K_DIGIT, 0 }, { "5", NULL, "5", NULL, 0, 3, 5, 1, K_DIGIT, 0 }, { "6", NULL, "6", NULL, 0, 3, 6, 1, K_DIGIT, 0 },
    { "+", NULL, "+", NULL, 0, 3, 7, 1, K_OP, 0 },
    { "1", NULL, "1", NULL, 0, 4, 4, 1, K_DIGIT, 0 }, { "2", NULL, "2", NULL, 0, 4, 5, 1, K_DIGIT, 0 }, { "3", NULL, "3", NULL, 0, 4, 6, 1, K_DIGIT, 0 },
    { "=", NULL, NULL, NULL, '=', 4, 7, 1, K_EQUALS, 2 },
    { "0", NULL, "0", NULL, 0, 5, 4, 2, K_DIGIT, 0 },        { "+/-", NULL, NULL, NULL, 'n', 5, 6, 1, K_FUNC, 0 },
};
#define N_PKEYS ((int)(sizeof(PKEYS) / sizeof(PKEYS[0])))

/* What the pointer can be on: the ids of the layout. */
enum {
    HIT_KEY = 0,                /* + index into KEYS */
    HIT_CKEY = 100,             /* + index into CKEYS */
    HIT_SKEY = 200,             /* + index into SKEYS */
    HIT_PKEY = 300,             /* + index into PKEYS */
    HIT_BASE = 400,             /* + 0..3: the programmer's rows HEX DEC OCT BIN */
    HIT_BIT = 500,              /* + 0..63: a bit */
    HIT_TAB_CALC = 1000, HIT_TAB_SCI, HIT_TAB_CONV, HIT_TAB_PROG, HIT_TAB_TAPE,     /* (the tab row, when there is no rail: + the mode) */
    HIT_CAT = 2000, HIT_FROM_UNIT, HIT_TO_UNIT, HIT_SWAP, HIT_REFRESH,
    HIT_PICK_CLOSE = 2999,
    HIT_PICK = 3000,            /* + index of the category / unit */
    HIT_TAPE_CLEAR = 4000,
    HIT_TAPE = 5000,            /* + index into the tape */
};

enum { MODE_CALC, MODE_SCI, MODE_CONV, MODE_PROG, N_MODES };
static const char *const MODE_NAME[N_MODES] = { "calc", "scientific", "convert", "programmer" };
static const int MODE_ORDER[N_MODES] = { MODE_CALC, MODE_SCI, MODE_PROG, MODE_CONV };   /* on the rail, for Tab and Ctrl+1..4 */
static const int BASES[4] = { 16, 10, 8, 2 };
static const char *const BASE_NAME[4] = { N_("HEX"), N_("DEC"), N_("OCT"), N_("BIN") };

/* The rail: the four modes, the tape, and copy / paste. */
enum { R_CALC, R_SCI, R_PROG, R_CONV, R_TAPE, R_COPY, R_PASTE, R_COUNT };
enum { PICK_NONE = -1, PICK_CAT, PICK_FROM, PICK_TO };

/* One colour for each sort of key, a lighter one under the pointer (the palette of the other round buttons). */
static void key_colors(enum kind k, uint32_t *base, uint32_t *hover)
{
    const uint32_t b[] = { lm_theme.calc_key, lm_theme.btn_blue, lm_theme.btn_green, lm_theme.btn_red, lm_theme.btn_amber, lm_theme.btn_slate, lm_theme.btn_teal, lm_theme.btn_purple };
    const uint32_t h[] = { lm_theme.calc_key_lit, lm_theme.btn_blue_lit, lm_theme.btn_green_lit, lm_theme.btn_red_lit, lm_theme.btn_amber_lit, lm_theme.btn_slate_lit, lm_theme.btn_teal_lit, lm_theme.btn_purple_lit };
    *base = b[k];
    *hover = h[k];
}

#define COL_BG      (lm_theme.background)
#define COL_DISPLAY (lm_theme.field)
#define COL_ACCENT  (lm_theme.accent)
#define COL_TEXT    (lm_theme.text)
#define COL_DIM     (lm_theme.text_dim)

struct app {
    struct wlwin win;
    struct wlclip clip;
    double px, py;
    bool has_pointer;
    int press;                  /* the id pressed with the pointer, -1 none */
    struct calc calc;
    struct sci sci;             /* the scientific calculator */
    struct prog prog;           /* the programmer's */
    int mode;
    bool rail;                  /* the buttons of the modes are a rail at the left (else a row of tabs at the top) */
    struct wlrail_anim ran;
    int rail_hover;             /* the rail button under the pointer, -1 none */
    /* the converter */
    struct calc conv;           /* the number in the From box */
    int cat;
    char from_sym[MAX_CATS][12], to_sym[MAX_CATS][12];  /* the units chosen in each category ("" = its defaults) */
    int pick, pick_top;         /* the chooser that is open over the converter, and its first row shown */
    struct cv_rates rates;
    struct cv_fetch fetch;
    char rate_err[160];         /* why the last fetch failed, "" when it did not */
    time_t tried;               /* when a fetch was last started */
    /* the tape */
    bool tape_on;
    struct tape tape;
    int tape_scroll;            /* how many of the newest lines are scrolled away above */
};

struct rect { int x, y, w, h; };

struct item {
    int id;
    struct rect r;
};
#define MAX_ITEMS 320

/* ---- remembering: the mode, the units, the tape -------------------------------------------------------------------------- */

static void make_parents(char *path)
{
    for (char *p = path + 1; *p; p++) {
        if (*p != '/')
            continue;
        *p = 0;
        mkdir(path, 0755);
        *p = '/';
    }
}

static void conf_save(const struct app *a)
{
    char path[1024], tmp[1100];
    if (!lm_zoom_conf_path("calc", path, sizeof(path)))
        return;
    snprintf(tmp, sizeof(tmp), "%s.%d.tmp", path, (int)getpid());
    make_parents(path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    fprintf(f, "# mellagui-calc: written by the program itself\nmode=%s\ncategory=%s\ntape=%d\nangle=%s\nbase=%d\nbits=%d\nsigned=%d\n", MODE_NAME[a->mode],
            cv_cats[a->cat].name, a->tape_on ? 1 : 0, a->sci.deg ? "deg" : "rad", a->prog.base, a->prog.bits, a->prog.is_signed ? 1 : 0);
    for (int c = 0; c < cv_ncats && c < MAX_CATS; c++)
        if (a->from_sym[c][0] || a->to_sym[c][0])
            fprintf(f, "units.%s=%s>%s\n", cv_cats[c].name, a->from_sym[c], a->to_sym[c]);
    if (fclose(f) != 0 || rename(tmp, path) < 0)
        unlink(tmp);
}

static void conf_load(struct app *a)
{
    char path[1024], line[256];
    if (!lm_zoom_conf_path("calc", path, sizeof(path)))
        return;
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *eq = strchr(line, '=');
        if (line[0] == '#' || !eq)
            continue;
        *eq = 0;
        const char *v = eq + 1;
        if (!strcmp(line, "mode")) {
            for (int m = 0; m < N_MODES; m++)
                if (!strcmp(v, MODE_NAME[m]))
                    a->mode = m;
        } else if (!strcmp(line, "angle")) {
            a->sci.deg = strcmp(v, "rad") != 0;
        } else if (!strcmp(line, "base")) {
            int b = atoi(v);
            if (b == 16 || b == 10 || b == 8 || b == 2)
                a->prog.base = b;
        } else if (!strcmp(line, "bits")) {
            int b = atoi(v);
            if (b == 64 || b == 32 || b == 16 || b == 8)
                a->prog.bits = b;
        } else if (!strcmp(line, "signed")) {
            a->prog.is_signed = atoi(v) != 0;
        } else if (!strcmp(line, "category")) {
            int c = cv_find_cat(v);
            if (c >= 0 && c < MAX_CATS)
                a->cat = c;
        } else if (!strcmp(line, "tape")) {
            a->tape_on = atoi(v) != 0;
        } else if (!strncmp(line, "units.", 6)) {
            int c = cv_find_cat(line + 6);
            const char *gt = strchr(v, '>');
            if (c < 0 || c >= MAX_CATS || !gt)
                continue;
            snprintf(a->from_sym[c], sizeof(a->from_sym[c]), "%.*s", (int)LM_MIN((size_t)(gt - v), sizeof(a->from_sym[c]) - 1), v);
            snprintf(a->to_sym[c], sizeof(a->to_sym[c]), "%s", gt + 1);
        }
    }
    fclose(f);
}

static bool tape_path(char *out, size_t n)
{
    char conf[1024];
    if (!lm_zoom_conf_path("calc", conf, sizeof(conf)))
        return false;
    char *dot = strrchr(conf, '.');
    if (dot)
        *dot = 0;
    int w = snprintf(out, n, "%s-tape.txt", conf);                       /* .../mellagui/calc-tape.txt */
    return w > 0 && (size_t)w < n;
}

static void tape_save(const struct tape *t)
{
    char path[1024], tmp[1100];
    if (!tape_path(path, sizeof(path)))
        return;
    snprintf(tmp, sizeof(tmp), "%s.%d.tmp", path, (int)getpid());
    make_parents(path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    for (int i = 0; i < t->n; i++)
        fprintf(f, "%s\t%s\n", t->expr[i], t->result[i]);
    if (fclose(f) != 0 || rename(tmp, path) < 0)
        unlink(tmp);
}

static void tape_load(struct tape *t)
{
    char path[1024], line[EXPR_MAX + 64];
    if (!tape_path(path, sizeof(path)))
        return;
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *tab = strchr(line, '\t');
        if (!tab)
            continue;
        *tab = 0;
        tape_add(t, line, tab + 1);
    }
    fclose(f);
}

/* ---- the converter's state ---------------------------------------------------------------------------------------------- */

static int unit_index(const struct app *a, bool to)
{
    const struct cv_cat *c = &cv_cats[a->cat];
    const char *s = to ? a->to_sym[a->cat] : a->from_sym[a->cat];
    int i = s[0] ? cv_find_unit(a->cat, s) : -1;
    if (i < 0)
        i = to ? c->def_to : c->def_from;
    return LM_CLAMP(i, 0, LM_MAX(c->n - 1, 0));
}

static const struct cv_unit *unit_of(const struct app *a, bool to)
{
    return &cv_cats[a->cat].units[unit_index(a, to)];
}

static bool currency_shown(const struct app *a)
{
    return a->mode == MODE_CONV && a->cat == cv_currency_cat();
}

/* The answer in the To box; false (and a dash) when there is none. */
static bool conv_result(const struct app *a, char *out, size_t n)
{
    double r;
    if (a->conv.error || (a->cat == cv_currency_cat() && a->rates.n == 0)
        || !cv_convert(unit_of(a, false), unit_of(a, true), calc_value(&a->conv), &r)) {
        snprintf(out, n, "%s", "\xe2\x80\x94");
        return false;
    }
    cv_format(a->cat, unit_of(a, true), r, out, n);
    return true;
}

/* Fetches the rates when the currencies are on the screen and they are older than an hour (a failure is tried again after five minutes);
 * `force`: the Refresh button. */
static void maybe_fetch(struct app *a, bool force)
{
    if (!currency_shown(a) || a->fetch.pid > 0)
        return;
    time_t now = time(NULL);
    bool stale = a->rates.n == 0 || now - a->rates.fetched > 3600 || now < a->rates.fetched;
    if (!force && (!stale || (a->tried && now - a->tried < 300)))
        return;
    a->tried = now;
    if (!cv_fetch_start(&a->fetch))
        snprintf(a->rate_err, sizeof(a->rate_err), "%s", tr("curl could not be started"));
    a->win.redraw = true;
}

static void fetch_poll(struct app *a)
{
    bool ok;
    char err[160];
    if (!cv_fetch_poll(&a->fetch, &a->rates, &ok, err, sizeof(err)))
        return;
    if (ok) {
        a->rate_err[0] = 0;
        cv_rates_apply(&a->rates);
        cv_rates_save(&a->rates);
    } else {
        snprintf(a->rate_err, sizeof(a->rate_err), "%s", err);
    }
    a->win.redraw = true;
}

/* The status line under the currencies: where the rates are from and how old they are. */
static void rates_status(const struct app *a, char *out, size_t n, bool *bad)
{
    *bad = false;
    char when[32] = "";
    if (a->rates.fetched) {
        struct tm tm;
        time_t t = a->rates.fetched;
        localtime_r(&t, &tm);
        if (time(NULL) - t < 20 * 3600)
            strftime(when, sizeof(when), " \xc2\xb7 %H:%M", &tm);
        else
            strftime(when, sizeof(when), " \xc2\xb7 got %d.%m.", &tm);
    }
    if (a->fetch.pid > 0)
        snprintf(out, n, "%s", tr("Fetching the rates..."));
    else if (a->rates.n == 0) {
        *bad = a->rate_err[0] != 0;
        snprintf(out, n, "%s", a->rate_err[0] ? a->rate_err : tr("No rates yet"));
    } else if (a->rate_err[0]) {
        *bad = true;
        snprintf(out, n, tr("Offline: ECB %s%s"), a->rates.date[0] ? a->rates.date : "?", when);
    } else {
        snprintf(out, n, "ECB %s%s", a->rates.date[0] ? a->rates.date : "?", when);
    }
}

/* ---- layout ------------------------------------------------------------------------------------------------------------- */

static int content_w(const struct app *a)
{
    return a->tape_on ? LM_MAX(a->win.bw - TAPE_W - PAD, 200) : a->win.bw;
}

/* Where the content starts: under the tab row, or at the top when the modes are on the rail. */
static int top_y(const struct app *a)
{
    return a->rail ? PAD : PAD + TAB_H + PAD;
}

static struct rect display_rect(const struct app *a)
{
    int dh = LM_CLAMP((a->win.bh - top_y(a) + PAD) / 6, 56, 140);
    if (a->mode == MODE_SCI)
        dh = LM_CLAMP((a->win.bh - top_y(a)) / 5, 64, 150);
    return (struct rect){ PAD, top_y(a), content_w(a) - 2 * PAD, dh };
}

/* The programmer's parts: the display, the rows of the four bases, the 64 bits, then the keys. */
struct prog_layout {
    struct rect display, bases, bits;
    int keys_top;
};

static struct prog_layout prog_layout(const struct app *a)
{
    struct prog_layout l;
    int w = content_w(a) - 2 * PAD, y = top_y(a);
    l.display = (struct rect){ PAD, y, w, 62 };
    y += 62 + 6;
    l.bases = (struct rect){ PAD, y, w, 4 * 20 };
    y += 4 * 20 + 6;
    l.bits = (struct rect){ PAD, y, w, 2 * 32 + 2 };
    l.keys_top = y + l.bits.h + 8;
    return l;
}

/* Where bit k (0 = the lowest) is: two rows of 32, in groups of four. */
static struct rect bit_rect(const struct app *a, int k)
{
    struct prog_layout l = prog_layout(a);
    int gap = 6, cw = (l.bits.w - 16 - 7 * gap) / 32;
    int row = k >= 32 ? 0 : 1, pos = 31 - (k % 32);                     /* (bit 63 at the top left, bit 0 at the bottom right) */
    int x0 = l.bits.x + (l.bits.w - (32 * cw + 7 * gap)) / 2;
    return (struct rect){ x0 + pos * cw + (pos / 4) * gap, l.bits.y + 2 + row * 32, cw, 16 };
}

static struct rect pkey_rect(const struct app *a, const struct skeydef *k, int top)
{
    int cw = (content_w(a) - 2 * PAD - (PCOLS - 1) * PAD - 4) / PCOLS;
    int ch = (a->win.bh - top - PAD - (PROWS - 1) * PAD) / PROWS;
    int rs = k->rspan > 1 ? k->rspan : 1;
    int x = PAD + k->col * (cw + PAD) + (k->col >= 4 ? 4 : 0);
    return (struct rect){ x, top + k->row * (ch + PAD), cw * k->cspan + (k->cspan - 1) * PAD, ch * rs + (rs - 1) * PAD };
}

static struct rect skey_rect(const struct app *a, const struct skeydef *k, int top)
{
    int cw = (content_w(a) - 2 * PAD - (SCOLS - 1) * PAD) / SCOLS;
    int ch = (a->win.bh - top - PAD - (SROWS - 1) * PAD) / SROWS;
    int x = PAD + k->col * (cw + PAD) + (k->col >= 3 ? 4 : 0);         /* (a little more room between the functions and the numbers) */
    return (struct rect){ x, top + k->row * (ch + PAD), cw * k->cspan + (k->cspan - 1) * PAD, ch };
}

static struct rect key_rect(const struct app *a, const struct keydef *k, int rows, int top)
{
    int cw = (content_w(a) - 2 * PAD - (COLS - 1) * PAD) / COLS;
    int ch = (a->win.bh - top - PAD - (rows - 1) * PAD) / rows;
    return (struct rect){ PAD + k->col * (cw + PAD), top + k->row * (ch + PAD), cw, ch * k->rspan + (k->rspan - 1) * PAD };
}

/* The converter's parts, from the top. */
struct conv_layout {
    struct rect cat, from, from_unit, swap, to, to_unit, status, refresh, picker;
    int keys_top;
};

/* A small button's width: what it is in English, or more when its (translated) text needs it. */
static int pill_w(const char *text, int usual) { return LM_MAX(usual, lm_font_text_width(tr(text)) + 16); }

static struct conv_layout conv_layout(const struct app *a)
{
    struct conv_layout l;
    int w = content_w(a) - 2 * PAD, y = top_y(a);
    l.cat = (struct rect){ PAD, y, w, 28 };
    y += 28 + PAD;
    l.from = (struct rect){ PAD, y, w, BOX_H };
    l.from_unit = (struct rect){ PAD + 8, y + BOX_H - 8 - 24, LM_MIN(96, w / 2 - 8), 24 };
    y += BOX_H + 6;
    l.swap = (struct rect){ PAD, y, pill_w(N_("\xe2\x86\x91\xe2\x86\x93 Swap"), 76), 24 };
    y += 24 + 6;
    l.to = (struct rect){ PAD, y, w, BOX_H };
    l.to_unit = (struct rect){ PAD + 8, y + BOX_H - 8 - 24, LM_MIN(96, w / 2 - 8), 24 };
    y += BOX_H + 6;
    l.status = (struct rect){ PAD, y, w, 0 };
    int rw = pill_w(N_("Refresh"), 76);
    l.refresh = (struct rect){ PAD + w - rw, y, rw, 0 };
    if (a->cat == cv_currency_cat()) {
        l.status.h = l.refresh.h = 24;
        y += 24 + 6;
    }
    l.keys_top = y + 2;
    l.picker = (struct rect){ PAD, top_y(a), w, a->win.bh - top_y(a) - PAD };
    return l;
}

/* The chooser over the converter: a grid of buttons, three a row (two for the categories). */
static int pick_count(const struct app *a)
{
    return a->pick == PICK_CAT ? cv_ncats : cv_cats[a->cat].n;
}

static int pick_cols(const struct app *a)
{
    return a->pick == PICK_CAT ? 2 : 3;
}

static int pick_rows_shown(const struct app *a)
{
    struct conv_layout l = conv_layout(a);
    return LM_MAX((l.picker.h - 36 - 8 + 6) / 32, 1);
}

static int pick_max_top(const struct app *a)
{
    int rows = (pick_count(a) + pick_cols(a) - 1) / pick_cols(a);
    return LM_MAX(rows - pick_rows_shown(a), 0);
}

static struct rect tape_rect(const struct app *a)
{
    int x = content_w(a);
    return (struct rect){ x, PAD, a->win.bw - x - PAD, a->win.bh - 2 * PAD };
}

#define TAPE_LINE 20

static int tape_rows_shown(const struct app *a)
{
    struct rect t = tape_rect(a);
    return LM_MAX((t.h - 36 - 8) / TAPE_LINE, 1);
}

static int layout(const struct app *a, struct item *it)
{
    int n = 0;
    if (!a->rail) {                                                      /* the tab row: Basic, Sci, Prog, Conv and the tape's switch */
        int w = content_w(a) - 2 * PAD, tw = (w - 4 * 6) / 5;
        for (int i = 0; i < 5; i++)
            it[n++] = (struct item){ i < 4 ? HIT_TAB_CALC + MODE_ORDER[i] : HIT_TAB_TAPE, { PAD + i * (tw + 6), PAD, i == 4 ? w - 4 * (tw + 6) : tw, TAB_H } };
    }
    if (a->mode == MODE_CALC) {
        struct rect d = display_rect(a);
        for (int i = 0; i < N_KEYS; i++)
            it[n++] = (struct item){ HIT_KEY + i, key_rect(a, &KEYS[i], ROWS, d.y + d.h + PAD) };
    } else if (a->mode == MODE_SCI) {
        struct rect d = display_rect(a);
        for (int i = 0; i < N_SKEYS; i++)
            it[n++] = (struct item){ HIT_SKEY + i, skey_rect(a, &SKEYS[i], d.y + d.h + PAD) };
    } else if (a->mode == MODE_PROG) {
        struct prog_layout l = prog_layout(a);
        for (int i = 0; i < 4; i++)
            it[n++] = (struct item){ HIT_BASE + i, { l.bases.x, l.bases.y + i * 20, l.bases.w, 20 } };
        for (int k = 0; k < a->prog.bits; k++)
            it[n++] = (struct item){ HIT_BIT + k, bit_rect(a, k) };
        for (int i = 0; i < N_PKEYS; i++)
            it[n++] = (struct item){ HIT_PKEY + i, pkey_rect(a, &PKEYS[i], l.keys_top) };
    } else if (a->pick != PICK_NONE) {
        struct conv_layout l = conv_layout(a);
        struct rect p = l.picker;
        it[n++] = (struct item){ HIT_PICK_CLOSE, { p.x + p.w - 8 - 28, p.y + 6, 28, 24 } };
        int cols = pick_cols(a), gap = 6, cw = (p.w - 16 - (cols - 1) * gap) / cols, rows = pick_rows_shown(a);
        for (int i = 0; i < pick_count(a) && n < MAX_ITEMS - 40; i++) {
            int row = i / cols - a->pick_top;
            if (row < 0 || row >= rows)
                continue;
            it[n++] = (struct item){ HIT_PICK + i, { p.x + 8 + (i % cols) * (cw + gap), p.y + 36 + row * 32, cw, 26 } };
        }
    } else {
        struct conv_layout l = conv_layout(a);
        it[n++] = (struct item){ HIT_CAT, l.cat };
        it[n++] = (struct item){ HIT_FROM_UNIT, l.from_unit };
        it[n++] = (struct item){ HIT_SWAP, l.swap };
        it[n++] = (struct item){ HIT_TO_UNIT, l.to_unit };
        if (l.refresh.h)
            it[n++] = (struct item){ HIT_REFRESH, l.refresh };
        for (int i = 0; i < N_CKEYS; i++)
            it[n++] = (struct item){ HIT_CKEY + i, key_rect(a, &CKEYS[i], CROWS, l.keys_top) };
    }
    if (a->tape_on) {
        struct rect t = tape_rect(a);
        int cw = pill_w(N_("Clear"), 56);
        it[n++] = (struct item){ HIT_TAPE_CLEAR, { t.x + t.w - 8 - cw, t.y + 6, cw, 24 } };
        int rows = tape_rows_shown(a), top = t.y + 36;
        for (int k = 0; k < rows && n < MAX_ITEMS; k++) {             /* the newest at the top, the older ones under it (the wheel goes down to them) */
            int i = a->tape.n - 1 - a->tape_scroll - k;
            if (i < 0)
                break;
            it[n++] = (struct item){ HIT_TAPE + i, { t.x + 4, top + k * TAPE_LINE, t.w - 8, TAPE_LINE } };
        }
    }
    return n;
}

static int hit_at(const struct app *a, double x, double y)
{
    struct item it[MAX_ITEMS];
    int n = layout(a, it);
    for (int i = n - 1; i >= 0; i--) {
        struct rect r = it[i].r;
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h)
            return it[i].id;
    }
    return -1;
}

/* ---- painting ----------------------------------------------------------------------------------------------------------- */

static void round_rect(struct app *a, struct rect r, int radius, uint32_t color)
{
    wlwin_round_fill(&a->win, r.x, r.y, r.w, r.h, radius, color);
}

static void draw_text_in(struct app *a, struct rect r, const char *s, int scale, uint32_t color, bool right)
{
    int tw = lm_font_text_width(s) * scale;
    int x = right ? r.x + r.w - tw - 12 : r.x + (r.w - tw) / 2;
    if (x < r.x)
        x = r.x;
    wlwin_text(&a->win, x, r.y + (r.h - LM_FONT_H * scale) / 2, s, scale, color, 0);
}

/* A value on the display: the word it shows instead of a number is kept in English inside (the tests, the clipboard) and translated here. */
static const char *shown_value(const char *s) { return strcmp(s, "Error") ? s : tr("Error"); }

/* The end of a text that does not fit in `room` pixels. */
static const char *tail_fit(const char *s, int room)
{
    while (*s && lm_font_text_width(s) > room) {
        s++;
        while ((*s & 0xc0) == 0x80)
            s++;
    }
    return s;
}

/* A round coloured button like every other one: a drop of the kind's colour, lighter under the pointer, darker while pressed. */
enum { B_KEY, B_PILL, B_SMALL_KEY };     /* a key (label as big as fits), a pill (small label), a key with a small label */

static void drop_button(struct app *a, struct rect r, const char *label, uint32_t base, uint32_t lit, int id, int hover, int style)
{
    bool pill = style == B_PILL;
    label = tr(label);                                                  /* every button's text can have a translation */
    uint32_t bg = base;
    if (id == hover)
        bg = a->press == id ? lm_mix_rgb(base, 0x000000, 0.25) : lit;
    wlwin_drop(&a->win, r.x, r.y, r.w, r.h, lm_button_radius(pill ? r.h / 2 : LM_MIN(r.w, r.h) / 3), bg);
    int ls = style == B_KEY && r.h >= 36 && r.w >= 44 ? 2 : 1;          /* as big as fits */
    if (lm_font_text_width(label) * ls > r.w - 14)
        ls = 1;
    int tw = lm_font_text_width(label) * ls;
    int x = r.x + (r.w - tw) / 2;
    if (tw > r.w - 12 && !pill) {                                        /* a long (translated) text on a key of fixed size: in smaller letters */
        double size = LM_CLAMP((double)(r.w - 8) / tw, 0.7, 1.0);
        int sw = wlwin_text_sized_w(&a->win, label, size, false);
        wlwin_text_sized(&a->win, r.x + LM_MAX((r.w - sw) / 2, 3), r.y + (r.h - (int)(LM_FONT_H * size + 0.5)) / 2, label, size, false, lm_theme.on_colour, r.w - 6);
        return;
    }
    wlwin_text(&a->win, LM_MAX(x, r.x + 6), r.y + (r.h - LM_FONT_H * ls) / 2, label, ls, lm_theme.on_colour, r.w - 12);
}

static void paint_calc(struct app *a, int hover, const struct item *it, int n)
{
    struct wlwin *w = &a->win;
    struct rect d = display_rect(a);
    round_rect(a, d, 12, COL_DISPLAY);
    char text[64];
    calc_display(&a->calc, text, sizeof(text));
    int line_h = LM_FONT_H + 6;                                          /* the sum so far runs along the top of the display */
    struct rect res = { d.x, d.y + line_h, d.w, d.h - line_h - 2 };
    int scale = res.h >= LM_FONT_H * 3 + 4 ? 3 : res.h >= LM_FONT_H * 2 ? 2 : 1;
    while (scale > 1 && lm_font_text_width(text) * scale > d.w - 24)
        scale--;
    if (a->calc.has_mem)
        wlwin_text(w, d.x + 12, d.y + 5, "M", 1, COL_ACCENT, 0);
    if (a->calc.expr[0] && !a->calc.error) {
        const char *e = tail_fit(a->calc.expr, d.w - 24 - (a->calc.has_mem ? 20 : 0));   /* too long: show the end of it */
        struct rect er = { d.x, d.y + 3, d.w, line_h };
        draw_text_in(a, er, e, 1, COL_DIM, true);
    }
    draw_text_in(a, res, text, scale, a->calc.error ? lm_theme.error : COL_TEXT, true);
    for (int i = 0; i < n; i++) {
        if (it[i].id < HIT_KEY || it[i].id >= HIT_KEY + N_KEYS)
            continue;
        const struct keydef *k = &KEYS[it[i].id - HIT_KEY];
        uint32_t base, lite;
        key_colors(k->kind, &base, &lite);
        drop_button(a, it[i].r, k->label, base, lite, it[i].id, hover, B_KEY);
    }
}

static void paint_sci(struct app *a, int hover, const struct item *it, int n)
{
    struct wlwin *w = &a->win;
    struct rect d = display_rect(a);
    round_rect(a, d, 12, COL_DISPLAY);
    char expr[SCI_MAX + 8], res[64];
    bool final;
    sci_display(&a->sci, expr, sizeof(expr), res, sizeof(res), &final);
    wlwin_text(w, d.x + 12, d.y + 6, a->sci.deg ? tr("DEG") : tr("RAD"), 1, COL_DIM, 0);    /* what the angles are, and 2nd while it is on */
    if (a->sci.second)
        wlwin_text(w, d.x + 12 + lm_font_text_width(a->sci.deg ? tr("DEG") : tr("RAD")) + 10, d.y + 6, tr("2nd"), 1, COL_ACCENT, 0);
    int room = d.w - 24 - 80;
    int escale = !final && lm_font_text_width(expr) * 2 <= d.w - 24 && d.h >= 90 ? 2 : 1;    /* the expression big while it is typed */
    const char *e = tail_fit(expr, escale == 2 ? d.w - 24 : room + 70);
    struct rect er = { d.x, d.y + 4, d.w, LM_FONT_H * escale + 4 };
    if (escale == 2)
        er.y = d.y + 22;
    draw_text_in(a, er, e[0] ? e : (final ? "" : "0"), escale, final ? COL_DIM : COL_TEXT, true);
    int scale = d.h >= LM_FONT_H * 3 + 52 ? 3 : 2;
    if (!final)
        scale = 2;
    while (scale > 1 && lm_font_text_width(res) * scale > d.w - 24)
        scale--;
    struct rect rr = { d.x, d.y + d.h - LM_FONT_H * scale - 8, d.w, LM_FONT_H * scale + 4 };
    bool err = a->sci.error;
    char shown[72];
    snprintf(shown, sizeof(shown), "%s%s", !final && !err && res[0] ? "= " : "", res);
    draw_text_in(a, rr, tail_fit(shown, d.w - 24), scale, err ? lm_theme.error : final ? COL_TEXT : COL_DIM, true);
    for (int i = 0; i < n; i++) {
        if (it[i].id < HIT_SKEY || it[i].id >= HIT_SKEY + N_SKEYS)
            continue;
        const struct skeydef *k = &SKEYS[it[i].id - HIT_SKEY];
        uint32_t base, lite;
        key_colors(k->kind, &base, &lite);
        const char *label = a->sci.second && k->label2 ? k->label2 : k->label;
        if (k->act == 'D')
            label = a->sci.deg ? tr("Deg") : tr("Rad");
        if ((k->act == '2' && a->sci.second) || (a->sci.second && k->label2))
            base = lm_theme.btn_purple, lite = lm_theme.btn_purple_lit;  /* 2nd is on: it, and the keys it changed, in its colour */
        drop_button(a, it[i].r, label, base, lite, it[i].id, hover, k->col < 3 ? B_SMALL_KEY : B_KEY);
    }
}

static bool pkey_idle(const struct app *a, const struct skeydef *k)  /* a digit the base has not */
{
    return k->kind == K_DIGIT && k->ins && pg_digit(k->ins[0]) >= a->prog.base;
}

static void paint_prog(struct app *a, int hover, const struct item *it, int n)
{
    struct wlwin *w = &a->win;
    const struct prog *g = &a->prog;
    struct prog_layout l = prog_layout(a);
    struct rect d = l.display;
    round_rect(a, d, 12, COL_DISPLAY);
    static const char *const words[] = { N_("BYTE"), N_("WORD"), N_("DWORD"), N_("QWORD") };
    int wi = g->bits == 8 ? 0 : g->bits == 16 ? 1 : g->bits == 32 ? 2 : 3;
    char tag[48];
    snprintf(tag, sizeof(tag), "%s  %s  %s", tr(BASE_NAME[g->base == 16 ? 0 : g->base == 10 ? 1 : g->base == 8 ? 2 : 3]), tr(words[wi]), g->is_signed ? tr("signed") : tr("unsigned"));
    wlwin_text(w, d.x + 12, d.y + 6, tag, 1, COL_DIM, 0);
    char expr[SCI_MAX + 8];
    if (g->e.done)
        snprintf(expr, sizeof(expr), "%.190s =", g->e.shown);
    else
        sci_spell(&g->e, g->e.s, g->e.len, g->e.ntok, expr, sizeof(expr));
    int tagw = lm_font_text_width(tag) + 24;
    const char *e = tail_fit(expr, d.w - 24 - tagw);
    wlwin_text(w, d.x + d.w - 12 - lm_font_text_width(e), d.y + 6, e, 1, g->e.done ? COL_DIM : COL_TEXT, 0);
    uint64_t v = 0;
    bool have = prog_current(g, &v);
    char big[96];
    if (g->e.error)
        snprintf(big, sizeof(big), tr("Error"));
    else if (have)
        prog_fmt(g, v, g->base, true, big, sizeof(big));
    else
        snprintf(big, sizeof(big), "%s", g->e.ntok ? "" : "0");
    int scale = lm_font_text_width(big) * 2 <= d.w - 24 ? 2 : 1;
    struct rect rr = { d.x, d.y + d.h - LM_FONT_H * scale - 6, d.w, LM_FONT_H * scale + 2 };
    draw_text_in(a, rr, tail_fit(big, d.w - 24), scale, g->e.error ? lm_theme.error : g->e.done || !g->e.ntok ? COL_TEXT : COL_DIM, true);

    for (int i = 0; i < 4; i++) {                                        /* the same number in the four bases; a click types in that one */
        struct rect r = { l.bases.x, l.bases.y + i * 20, l.bases.w, 20 };
        bool on = BASES[i] == g->base;
        if (on || HIT_BASE + i == hover)
            wlwin_round_fill(w, r.x, r.y + 1, r.w, r.h - 2, 9, on ? lm_mix_rgb(COL_DISPLAY, COL_ACCENT, 0.25) : lm_mix_rgb(COL_DISPLAY, COL_TEXT, 0.08));
        int ty = r.y + (r.h - LM_FONT_H) / 2;
        wlwin_text(w, r.x + 10, ty, tr(BASE_NAME[i]), 1, on ? COL_ACCENT : COL_DIM, 0);
        if (have) {
            char t[96];
            prog_fmt(g, v, BASES[i], true, t, sizeof(t));
            const char *f = tail_fit(t, r.w - 70);
            wlwin_text(w, r.x + r.w - 10 - lm_font_text_width(f), ty, f, 1, on ? COL_TEXT : lm_theme.text_soft, 0);
        }
    }

    round_rect(a, l.bits, 10, COL_DISPLAY);                             /* the bits: a click turns one over */
    for (int k = 63; k >= 0; k--) {
        struct rect r = bit_rect(a, k);
        bool in = k < g->bits, one = in && have && ((v >> k) & 1);
        if (HIT_BIT + k == hover)
            wlwin_round_fill(w, r.x - 1, r.y, r.w + 1, r.h, 4, lm_mix_rgb(COL_DISPLAY, COL_TEXT, 0.15));
        char b[2] = { one ? '1' : '0', 0 };
        wlwin_text(w, r.x + (r.w - lm_font_text_width(b)) / 2, r.y, b, 1, !in ? lm_theme.control_idle : one ? COL_ACCENT : COL_DIM, 0);
        if (k % 16 == 15) {                                              /* the numbers of the bits under the groups of sixteen */
            char num[4];
            snprintf(num, sizeof(num), "%d", k);
            wlwin_text_small(w, r.x, r.y + 15, num, 0.75, lm_theme.text_dim, 0);
        }
    }

    for (int i = 0; i < n; i++) {
        if (it[i].id < HIT_PKEY || it[i].id >= HIT_PKEY + N_PKEYS)
            continue;
        const struct skeydef *k = &PKEYS[it[i].id - HIT_PKEY];
        uint32_t base, lite;
        key_colors(k->kind, &base, &lite);
        const char *label = k->label;
        if (k->act == 'W')
            label = words[wi];
        else if (k->act == 'S')
            label = g->is_signed ? tr("Signed") : tr("Unsigned");
        bool on = (k->act == 'H' && g->base == 16) || (k->act == 'D' && g->base == 10) || (k->act == 'O' && g->base == 8) || (k->act == 'B' && g->base == 2);
        if (on)
            base = lm_theme.btn_blue, lite = lm_theme.btn_blue_lit;
        if (pkey_idle(a, k))
            base = lite = lm_theme.control_idle;
        drop_button(a, it[i].r, label, base, lite, pkey_idle(a, k) ? -1 : it[i].id, hover, k->col < 4 ? B_SMALL_KEY : B_KEY);
    }
}

/* A From / To box: the number at the top right, the unit's button at the bottom left with its long name beside it. */
static void paint_box(struct app *a, struct rect box, struct rect ub, const struct cv_unit *u, const char *value, const char *sum, bool error,
                      int id, int hover)
{
    round_rect(a, box, 12, COL_DISPLAY);
    int room = box.w - 24;
    int scale = lm_font_text_width(value) * 2 <= room ? 2 : 1;
    const char *v = scale == 1 ? tail_fit(shown_value(value), room) : shown_value(value);
    struct rect top = { box.x, box.y + 4, box.w, LM_FONT_H * 2 + 2 };
    draw_text_in(a, top, v, scale, error ? lm_theme.error : COL_TEXT, true);
    char label[24];
    snprintf(label, sizeof(label), "%s \xe2\x96\xbe", tr(u->sym));
    drop_button(a, ub, label, lm_theme.btn_teal, lm_theme.btn_teal_lit, id, hover, B_PILL);
    int nx = ub.x + ub.w + 8, nroom = box.x + box.w - 12 - nx;
    int ny = ub.y + (ub.h - LM_FONT_H) / 2;
    if (sum && sum[0]) {                                                 /* the From box: a sum being typed shows instead of the name */
        const char *s = tail_fit(sum, nroom);
        wlwin_text(&a->win, box.x + box.w - 12 - lm_font_text_width(s), ny, s, 1, COL_DIM, 0);
    } else {
        wlwin_text(&a->win, nx, ny, tr(u->name), 1, COL_DIM, nroom);
    }
}

static void paint_conv(struct app *a, int hover, const struct item *it, int n)
{
    struct wlwin *w = &a->win;
    struct conv_layout l = conv_layout(a);
    if (a->pick != PICK_NONE) {
        round_rect(a, l.picker, 12, COL_DISPLAY);
        const char *title = a->pick == PICK_CAT ? tr("Convert what?") : a->pick == PICK_FROM ? tr("From") : tr("To");
        wlwin_text_bold(w, l.picker.x + 12, l.picker.y + 10, title, 1, COL_TEXT, l.picker.w - 60);
        int cur = a->pick == PICK_CAT ? a->cat : unit_index(a, a->pick == PICK_TO);
        for (int i = 0; i < n; i++) {
            int id = it[i].id;
            if (id == HIT_PICK_CLOSE) {
                drop_button(a, it[i].r, "x", lm_theme.btn_red, lm_theme.btn_red_lit, id, hover, B_PILL);
            } else if (id >= HIT_PICK && id < HIT_TAPE_CLEAR) {
                int k = id - HIT_PICK;
                const char *label = a->pick == PICK_CAT ? cv_cats[k].name : cv_cats[a->cat].units[k].sym;
                bool on = k == cur;
                drop_button(a, it[i].r, label, on ? lm_theme.btn_blue : lm_theme.calc_key, on ? lm_theme.btn_blue_lit : lm_theme.calc_key_lit, id, hover, B_PILL);
            }
        }
        int max = pick_max_top(a);
        if (max > 0) {                                                   /* more than fits: a thin bar says where the rows shown are */
            int top = l.picker.y + 36, h = l.picker.h - 44, rows = max + pick_rows_shown(a);
            int th = LM_MAX(h * pick_rows_shown(a) / rows, 16), ty = top + (h - th) * a->pick_top / max;
            wlwin_round_fill(w, l.picker.x + l.picker.w - 5, ty, 3, th, 1, COL_DIM);
        }
        return;
    }
    char label[48];
    snprintf(label, sizeof(label), "%s \xe2\x96\xbe", tr(cv_cats[a->cat].name));
    drop_button(a, l.cat, label, lm_theme.btn_slate, lm_theme.btn_slate_lit, HIT_CAT, hover, B_PILL);

    char value[64], result[64];
    calc_display(&a->conv, value, sizeof(value));
    conv_result(a, result, sizeof(result));
    const char *sum = a->conv.expr[0] && !a->conv.done && !a->conv.error ? a->conv.expr : NULL;
    paint_box(a, l.from, l.from_unit, unit_of(a, false), value, sum, a->conv.error, HIT_FROM_UNIT, hover);
    drop_button(a, l.swap, tr("\xe2\x86\x91\xe2\x86\x93 Swap"), lm_theme.btn_purple, lm_theme.btn_purple_lit, HIT_SWAP, hover, B_PILL);
    double one;
    if (cv_convert(unit_of(a, false), unit_of(a, true), 1, &one) && !(a->cat == cv_currency_cat() && a->rates.n == 0)) {
        char rate[96];                                                   /* what one of it is */
        snprintf(rate, sizeof(rate), "1 %s = %.6g %s", tr(unit_of(a, false)->sym), one, tr(unit_of(a, true)->sym));
        int x0 = l.swap.x + l.swap.w + 8, room = l.from.x + l.from.w - x0;
        const char *r = tail_fit(rate, room);
        wlwin_text(w, l.from.x + l.from.w - lm_font_text_width(r), l.swap.y + (l.swap.h - LM_FONT_H) / 2, r, 1, COL_DIM, 0);
    }
    paint_box(a, l.to, l.to_unit, unit_of(a, true), result, NULL, false, HIT_TO_UNIT, hover);
    if (l.status.h) {
        char st[160];
        bool bad;
        rates_status(a, st, sizeof(st), &bad);
        wlwin_text(w, l.status.x + 4, l.status.y + (l.status.h - LM_FONT_H) / 2, st, 1, bad ? lm_theme.error : COL_DIM, l.refresh.x - l.status.x - 12);
        drop_button(a, l.refresh, a->fetch.pid > 0 ? "..." : tr("Refresh"), lm_theme.btn_green, lm_theme.btn_green_lit, HIT_REFRESH, hover, B_PILL);
    }
    for (int i = 0; i < n; i++) {
        if (it[i].id < HIT_CKEY || it[i].id >= HIT_CKEY + N_CKEYS)
            continue;
        const struct keydef *k = &CKEYS[it[i].id - HIT_CKEY];
        uint32_t base, lite;
        key_colors(k->kind, &base, &lite);
        if (k->key == 'y')
            base = lm_theme.btn_teal, lite = lm_theme.btn_teal_lit;
        drop_button(a, it[i].r, k->label, base, lite, it[i].id, hover, B_KEY);
    }
}

static void paint_tape(struct app *a, int hover, const struct item *it, int n)
{
    struct wlwin *w = &a->win;
    struct rect t = tape_rect(a);
    round_rect(a, t, 12, COL_DISPLAY);
    wlwin_text_bold(w, t.x + 12, t.y + 10, tr("Tape"), 1, COL_TEXT, 0);
    if (a->tape.n == 0) {
        wlwin_text(w, t.x + 12, t.y + 40, tr("Every sum ended with ="), 1, COL_DIM, t.w - 20);
        wlwin_text(w, t.x + 12, t.y + 40 + LM_FONT_H + 4, tr("is written here."), 1, COL_DIM, t.w - 20);
    }
    for (int i = 0; i < n; i++) {
        int id = it[i].id;
        if (id == HIT_TAPE_CLEAR) {
            drop_button(a, it[i].r, tr("Clear"), lm_theme.btn_red, lm_theme.btn_red_lit, id, hover, B_PILL);
        } else if (id >= HIT_TAPE) {
            int k = id - HIT_TAPE;
            struct rect r = it[i].r;
            if (id == hover)
                wlwin_round_fill(w, r.x, r.y, r.w, r.h, 6, lm_mix_rgb(COL_DISPLAY, COL_TEXT, 0.10));
            const char *res = a->tape.result[k];
            int rw = lm_font_text_width(res), ty = r.y + (r.h - LM_FONT_H) / 2;
            int rx = LM_MAX(r.x + r.w - 8 - rw, r.x + 8);
            wlwin_text(w, rx, ty, res, 1, COL_TEXT, r.x + r.w - 8 - rx);
            int room = rx - 6 - (r.x + 8);
            if (room > 16) {
                const char *e = tail_fit(a->tape.expr[k], room);
                wlwin_text(w, rx - 6 - lm_font_text_width(e), ty, e, 1, COL_DIM, 0);
            }
        }
    }
    if (a->tape.n > tape_rows_shown(a)) {                                /* a thin bar: where the lines shown are in the whole tape */
        int max = a->tape.n - tape_rows_shown(a), top = t.y + 36, h = t.h - 44;
        int th = LM_MAX(h * tape_rows_shown(a) / a->tape.n, 16), ty = top + (h - th) * a->tape_scroll / max;
        wlwin_round_fill(w, t.x + t.w - 5, ty, 3, th, 1, COL_DIM);
    }
}

/* The rail's pictures: a pocket calculator, f(x), a roll of paper. */
static void ic_calc(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlrail_box(w, cx - 6, cy - 8, 12, 16, c);
    wlwin_fill(w, cx - 3, cy - 5, 6, 3, c);
    for (int r = 0; r < 2; r++)
        for (int k = 0; k < 2; k++)
            wlwin_fill(w, cx - 3 + k * 4, cy + r * 3, 2, 2, c);
}

static void ic_tape(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_round_fill(w, cx - 7, cy - 8, 14, 5, 2, c);
    wlrail_box(w, cx - 5, cy - 4, 10, 12, c);
    wlwin_fill(w, cx - 3, cy - 1, 6, 1, c);
    wlwin_fill(w, cx - 3, cy + 2, 6, 1, c);
    wlwin_fill(w, cx - 3, cy + 5, 4, 1, c);
}

static void rails(const struct app *a, struct wlrail *L)
{
    static const char *const tips[R_COUNT] = { N_("Calculator  Ctrl+1"), N_("Scientific  Ctrl+2"), N_("Programmer  Ctrl+3"), N_("Convert units and money  Ctrl+4"),
                                               N_("Tape  Ctrl+T"), N_("Copy the answer  Ctrl+C"), N_("Paste a number  Ctrl+V") };
    static void (*const icons[R_COUNT])(struct wlwin *, int, int, uint32_t, uint32_t) = { ic_calc, NULL, NULL, wlrail_ic_swap, ic_tape, wlrail_ic_copy, wlrail_ic_paste };
    const uint32_t base[R_COUNT] = { lm_theme.btn_blue, lm_theme.btn_purple, lm_theme.btn_green, lm_theme.btn_teal, lm_theme.btn_amber, lm_theme.btn_slate, lm_theme.btn_slate };
    const uint32_t lite[R_COUNT] = { lm_theme.btn_blue_lit, lm_theme.btn_purple_lit, lm_theme.btn_green_lit, lm_theme.btn_teal_lit, lm_theme.btn_amber_lit, lm_theme.btn_slate_lit, lm_theme.btn_slate_lit };
    memset(L, 0, sizeof(*L));
    L->x = 0;
    L->y0 = 0;
    L->y1 = a->win.bh > 0 ? a->win.bh : DEFAULT_H;
    L->n = R_COUNT;
    for (int i = 0; i < R_COUNT; i++) {
        bool lit = i == R_TAPE ? a->tape_on : i <= R_CONV && MODE_ORDER[i] == a->mode;
        L->it[i] = (struct wlrail_item){ .tip = tr(tips[i]), .icon = icons[i], .text = i == R_SCI ? "fx" : i == R_PROG ? "0x" : NULL, .base = base[i], .lite = lite[i], .show = true,
                                         .lit = lit, .gap = i == R_TAPE || i == R_COPY };
    }
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    wlwin_fill(w, 0, 0, w->bw, w->bh, COL_BG);
    struct item it[MAX_ITEMS];
    int n = layout(a, it);
    int hover = a->has_pointer ? hit_at(a, a->px, a->py) : -1;
    for (int i = 0; i < n; i++) {                                        /* the tabs, and the tape's switch (without the rail) */
        int id = it[i].id;
        if (id < HIT_TAB_CALC || id > HIT_TAB_TAPE)
            continue;
        bool on = id == HIT_TAB_TAPE ? a->tape_on : id - HIT_TAB_CALC == a->mode;
        static const char *const names[] = { N_("Basic"), N_("Sci"), N_("Conv"), N_("Prog"), N_("Tape") };
        drop_button(a, it[i].r, names[id - HIT_TAB_CALC], on ? lm_theme.btn_blue : lm_theme.calc_key, on ? lm_theme.btn_blue_lit : lm_theme.calc_key_lit, id, hover, B_PILL);
    }
    if (a->mode == MODE_CALC)
        paint_calc(a, hover, it, n);
    else if (a->mode == MODE_SCI)
        paint_sci(a, hover, it, n);
    else if (a->mode == MODE_PROG)
        paint_prog(a, hover, it, n);
    else
        paint_conv(a, hover, it, n);
    if (a->tape_on)
        paint_tape(a, hover, it, n);
    if (a->rail) {
        struct wlrail L;
        rails(a, &L);
        wlrail_paint(w, &L, &a->ran, a->rail_hover, wlrail_now(), lm_theme.bar, lm_theme.bar, lm_theme.accent, lm_theme.text);
    }
}

/* ---- doing things ------------------------------------------------------------------------------------------------------- */

/* The width the window wants (without the rail): the mode's, and the tape beside it. */
static int want_w(int mode, bool tape)
{
    return (mode == MODE_SCI ? SCI_W : mode == MODE_PROG ? PROG_W : DEFAULT_W) + (tape ? TAPE_W + PAD : 0);
}

static int want_h(int mode)
{
    return mode == MODE_PROG ? PROG_H : DEFAULT_H;
}

/* After a change of the mode or the tape: the window grows or shrinks by the difference (maximized: it stays, the content takes the room). */
static void resize_for(struct app *a, int old_mode, bool old_tape)
{
    int dw = want_w(a->mode, a->tape_on) - want_w(old_mode, old_tape), dh = want_h(a->mode) - want_h(old_mode);
    if ((dw || dh) && !a->win.fixed_size)
        wlwin_request_size(&a->win, a->win.w + dw, a->win.h + dh);
}

static void show_tape(struct app *a, bool on)
{
    if (a->tape_on == on)
        return;
    a->tape_on = on;
    a->tape_scroll = 0;
    resize_for(a, a->mode, !on);
    conf_save(a);
}

static void tape_push(struct app *a, const char *expr, const char *result)
{
    tape_add(&a->tape, expr, result);
    a->tape_scroll = 0;
    tape_save(&a->tape);
}

/* One key of the calculator, and its line on the tape when it ended a sum. */
static void calc_key_press(struct app *a, char key)
{
    bool was = a->calc.done;
    char before[EXPR_MAX], e[EXPR_MAX], r[64];
    snprintf(before, sizeof(before), "%s", a->calc.expr);
    calc_press(&a->calc, key);
    if (calc_finished(&a->calc, was, before, e, sizeof(e), r, sizeof(r)))
        tape_push(a, e, r);
}

static void copy_result(struct app *a)
{
    char text[64];
    if (a->mode == MODE_CALC) {
        calc_display(&a->calc, text, sizeof(text));
        if (!a->calc.error)
            wlclip_copy(&a->clip, text);
    } else if (a->mode == MODE_PROG) {
        uint64_t v;
        if (prog_current(&a->prog, &v) && !a->prog.e.error) {
            prog_fmt(&a->prog, v, a->prog.base, false, text, sizeof(text));
            wlclip_copy(&a->clip, text);
        }
    } else if (a->mode == MODE_SCI) {
        char e[SCI_MAX + 8];
        bool fin;
        sci_display(&a->sci, e, sizeof(e), text, sizeof(text), &fin);
        if (text[0] && !a->sci.error)
            wlclip_copy(&a->clip, text);
    } else if (conv_result(a, text, sizeof(text))) {
        wlclip_copy(&a->clip, text);
    }
}

/* A key of the converter: the From number is typed; = also writes the conversion on the tape. */
static void conv_key_press(struct app *a, char key)
{
    if (key == 'y') {
        copy_result(a);
        return;
    }
    calc_press(&a->conv, key);
    if (key == '=' && !a->conv.error) {
        char v[64], r[64], e[EXPR_MAX + 40], res[96];
        calc_display(&a->conv, v, sizeof(v));
        if (conv_result(a, r, sizeof(r))) {
            snprintf(e, sizeof(e), "%s %s =", v, unit_of(a, false)->sym);
            snprintf(res, sizeof(res), "%s %s", r, unit_of(a, true)->sym);
            tape_push(a, e, res);
        }
    }
}

/* A key of the scientific calculator (`second`: its other function was asked for). */
static void sci_key_press(struct app *a, const struct skeydef *k)
{
    struct sci *c = &a->sci;
    bool second = c->second && k->ins2;
    switch (k->act) {
    case '2': c->second = !c->second; return;
    case 'D': c->deg = !c->deg; conf_save(a); return;
    case 'C': sci_clear(c); break;
    case '<': sci_back(c); break;
    case 'n':
        if (c->done) {                                                   /* minus the answer */
            sci_clear(c);
            sci_add(c, "-");
            sci_add(c, "ans");
        } else {
            sci_insert(c, "-");
        }
        break;
    case '=':
        if (sci_equals(c)) {
            char r[64];
            sci_fmt(c->result, r, sizeof(r));
            char e[SCI_MAX + 4];
            snprintf(e, sizeof(e), "%.190s =", c->shown);
            tape_push(a, e, r);
        }
        break;
    default:
        sci_insert(c, second ? k->ins2 : k->ins);
        break;
    }
    if (k->act != '2' && k->label2)
        c->second = false;                                               /* 2nd is for one key */
}

/* The first number in `text` typed into the mode shown (the clipboard, a line of the tape). */
static void paste_text(struct app *a, const char *text)
{
    if (a->mode == MODE_CALC) {
        calc_paste(&a->calc, text);
    } else if (a->mode == MODE_CONV) {
        calc_paste(&a->conv, text);
    } else if (a->mode == MODE_PROG) {                                   /* the first run of digits of the base (after a 0x / 0b / 0o) */
        int base = a->prog.base;
        for (const char *p = text; *p; p++) {
            int d = pg_digit((char)toupper((unsigned char)*p));
            if (d < 0 || d >= base)
                continue;
            if (*p == '0' && (p[1] == 'x' || p[1] == 'X' || p[1] == 'b' || p[1] == 'o') && pg_digit((char)toupper((unsigned char)p[2])) >= 0)
                p += 2;
            for (; *p; p++) {
                int e = pg_digit((char)toupper((unsigned char)*p));
                if (e < 0 || e >= base)
                    break;
                char one[2] = { (char)toupper((unsigned char)*p), 0 };
                prog_insert(&a->prog, one);
            }
            break;
        }
    } else {
        struct calc t;                                                   /* (the calculator's reader finds the number) */
        memset(&t, 0, sizeof(t));
        if (!calc_paste(&t, text))
            return;
        for (const char *p = t.entry; *p; p++) {
            char one[2] = { *p, 0 };
            sci_insert(&a->sci, one);
        }
    }
}

static void paste_clipboard(struct app *a)
{
    size_t len = 0;
    char *t = wlclip_paste(&a->clip, &len);
    if (t) {
        paste_text(a, t);
        free(t);
    }
}

/* A key of the programmer's calculator. */
static void prog_key_press(struct app *a, const struct skeydef *k)
{
    struct prog *g = &a->prog;
    if (pkey_idle(a, k))
        return;
    switch (k->act) {
    case 'C': prog_clear(g); break;
    case '<': sci_back(&g->e); break;
    case 'n':
        if (g->e.done) {
            sci_clear(&g->e);
            sci_add(&g->e, "-");
            sci_add(&g->e, "ans");
        } else {
            prog_insert(g, "-");
        }
        break;
    case 'W': prog_set_bits(g, g->bits == 64 ? 8 : g->bits * 2); conf_save(a); break;
    case 'S': g->is_signed = !g->is_signed; conf_save(a); break;
    case 'H': case 'D': case 'O': case 'B':
        prog_set_base(g, k->act == 'H' ? 16 : k->act == 'D' ? 10 : k->act == 'O' ? 8 : 2);
        conf_save(a);
        break;
    case '=':
        if (prog_equals(g)) {
            char r[96], e[SCI_MAX + 4];
            prog_fmt(g, g->result, g->base, false, r, sizeof(r));
            int bi = g->base == 16 ? 0 : g->base == 10 ? 1 : g->base == 8 ? 2 : 3;
            snprintf(r + strlen(r), sizeof(r) - strlen(r), " %s", BASE_NAME[bi]);
            snprintf(e, sizeof(e), "%.190s =", g->e.shown);
            tape_push(a, e, r);
        }
        break;
    default:
        prog_insert(g, k->ins);
        break;
    }
}

/* A bit of the number shown turned over: the expression becomes that number. */
static void prog_flip(struct app *a, int k)
{
    struct prog *g = &a->prog;
    uint64_t v = 0;
    if (!prog_current(g, &v))
        v = 0;
    prog_set_value(g, pg_mask(g->bits, v ^ (UINT64_C(1) << k)));
}

static const struct skeydef *pkey_by(char act, const char *ins)
{
    for (int i = 0; i < N_PKEYS; i++)
        if ((act && PKEYS[i].act == act) || (ins && PKEYS[i].ins && !strcmp(PKEYS[i].ins, ins)))
            return &PKEYS[i];
    return NULL;
}

static const struct skeydef *skey_by_act(char act)
{
    for (int i = 0; i < N_SKEYS; i++)
        if (SKEYS[i].act == act)
            return &SKEYS[i];
    return NULL;
}

static void set_mode(struct app *a, int mode)
{
    int old = a->mode;
    a->mode = mode;
    a->pick = PICK_NONE;
    resize_for(a, old, a->tape_on);
    conf_save(a);
    maybe_fetch(a, false);
}

static void open_picker(struct app *a, int which)
{
    a->pick = which;
    int cur = which == PICK_CAT ? a->cat : unit_index(a, which == PICK_TO);
    a->pick_top = LM_CLAMP(cur / pick_cols(a) - pick_rows_shown(a) / 2, 0, pick_max_top(a));   /* the one chosen now is in view */
}

static void choose(struct app *a, int k)
{
    if (a->pick == PICK_CAT) {
        if (k >= 0 && k < cv_ncats && k < MAX_CATS)
            a->cat = k;
    } else if (k >= 0 && k < cv_cats[a->cat].n) {
        char *s = a->pick == PICK_TO ? a->to_sym[a->cat] : a->from_sym[a->cat];
        snprintf(s, sizeof(a->from_sym[0]), "%s", cv_cats[a->cat].units[k].sym);
    }
    a->pick = PICK_NONE;
    conf_save(a);
    maybe_fetch(a, false);
}

static void swap_units(struct app *a)
{
    char f[12], t[12];
    snprintf(f, sizeof(f), "%s", unit_of(a, false)->sym);
    snprintf(t, sizeof(t), "%s", unit_of(a, true)->sym);
    snprintf(a->from_sym[a->cat], sizeof(a->from_sym[0]), "%s", t);
    snprintf(a->to_sym[a->cat], sizeof(a->to_sym[0]), "%s", f);
    conf_save(a);
}

/* The next or the previous unit / category (the wheel over its button). */
static void step_choice(struct app *a, int which, int dir)
{
    if (which == PICK_CAT) {
        a->cat = (a->cat + dir + cv_ncats) % cv_ncats;
        maybe_fetch(a, false);
    } else {
        int n = cv_cats[a->cat].n;
        if (n <= 0)
            return;
        int i = (unit_index(a, which == PICK_TO) + dir + n) % n;
        char *s = which == PICK_TO ? a->to_sym[a->cat] : a->from_sym[a->cat];
        snprintf(s, sizeof(a->from_sym[0]), "%s", cv_cats[a->cat].units[i].sym);
    }
    conf_save(a);
}

static void activate(struct app *a, int id)
{
    if (id >= HIT_KEY && id < HIT_KEY + N_KEYS)
        calc_key_press(a, KEYS[id - HIT_KEY].key);
    else if (id >= HIT_CKEY && id < HIT_CKEY + N_CKEYS)
        conv_key_press(a, CKEYS[id - HIT_CKEY].key);
    else if (id >= HIT_SKEY && id < HIT_SKEY + N_SKEYS)
        sci_key_press(a, &SKEYS[id - HIT_SKEY]);
    else if (id >= HIT_PKEY && id < HIT_PKEY + N_PKEYS)
        prog_key_press(a, &PKEYS[id - HIT_PKEY]);
    else if (id >= HIT_BASE && id < HIT_BASE + 4) {
        prog_set_base(&a->prog, BASES[id - HIT_BASE]);
        conf_save(a);
    } else if (id >= HIT_BIT && id < HIT_BIT + 64)
        prog_flip(a, id - HIT_BIT);
    else if (id >= HIT_TAB_CALC && id < HIT_TAB_TAPE)
        set_mode(a, id - HIT_TAB_CALC);
    else if (id == HIT_TAB_TAPE)
        show_tape(a, !a->tape_on);
    else if (id == HIT_CAT)
        open_picker(a, PICK_CAT);
    else if (id == HIT_FROM_UNIT)
        open_picker(a, PICK_FROM);
    else if (id == HIT_TO_UNIT)
        open_picker(a, PICK_TO);
    else if (id == HIT_SWAP)
        swap_units(a);
    else if (id == HIT_REFRESH)
        maybe_fetch(a, true);
    else if (id == HIT_PICK_CLOSE)
        a->pick = PICK_NONE;
    else if (id >= HIT_PICK && id < HIT_TAPE_CLEAR)
        choose(a, id - HIT_PICK);
    else if (id == HIT_TAPE_CLEAR) {
        a->tape.n = 0;
        a->tape_scroll = 0;
        tape_save(&a->tape);
    } else if (id >= HIT_TAPE && id - HIT_TAPE < a->tape.n) {           /* a line of the tape: its answer is typed again */
        paste_text(a, a->tape.result[id - HIT_TAPE]);
    }
}

static void wheel(struct app *a, int dir)
{
    int id = hit_at(a, a->px, a->py);
    struct rect t = tape_rect(a);
    if (a->tape_on && a->px >= t.x) {
        a->tape_scroll = LM_CLAMP(a->tape_scroll + dir, 0, LM_MAX(a->tape.n - tape_rows_shown(a), 0));   /* (down = older) */
    } else if (a->mode == MODE_CONV && a->pick != PICK_NONE) {
        a->pick_top = LM_CLAMP(a->pick_top + dir, 0, pick_max_top(a));
    } else if (id == HIT_CAT) {
        step_choice(a, PICK_CAT, dir);
    } else if (id == HIT_FROM_UNIT || id == HIT_TO_UNIT) {
        step_choice(a, id == HIT_TO_UNIT ? PICK_TO : PICK_FROM, dir);
    }
}

static void rail_press(struct app *a, int i)
{
    switch (i) {
    case R_CALC: case R_SCI: case R_PROG: case R_CONV: set_mode(a, MODE_ORDER[i - R_CALC]); break;
    case R_TAPE: show_tape(a, !a->tape_on); break;
    case R_COPY: copy_result(a); break;
    case R_PASTE: paste_clipboard(a); break;
    }
}

/* The rail's button under the pointer (window pixels), -1 none. */
static int rail_at(const struct app *a)
{
    if (!a->rail || !a->has_pointer)
        return -1;
    struct wlrail L;
    rails(a, &L);
    return wlrail_at(&L, a->win.rpx, a->win.rpy);
}

static void pointer_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    int before = a->has_pointer ? hit_at(a, a->px, a->py) : -1;
    switch (op) {
    case LM_WL_POINTER_EVT_ENTER:
        a->has_pointer = true;
        a->px = lm_fixed_to_double(args[2].f);
        a->py = lm_fixed_to_double(args[3].f);
        break;
    case LM_WL_POINTER_EVT_LEAVE:
        a->has_pointer = false;
        a->press = -1;
        a->rail_hover = -1;
        wlrail_release(&a->ran);
        break;
    case LM_WL_POINTER_EVT_MOTION:
        a->px = lm_fixed_to_double(args[1].f);
        a->py = lm_fixed_to_double(args[2].f);
        break;
    case LM_WL_POINTER_EVT_AXIS:
        if (args[1].u == 0 && lm_fixed_to_double(args[2].f) != 0) {
            wheel(a, lm_fixed_to_double(args[2].f) > 0 ? 1 : -1);
            a->win.redraw = true;
        }
        break;
    case LM_WL_POINTER_EVT_BUTTON:
        a->clip.serial = args[0].u;
        if (args[2].u != 272) /* BTN_LEFT */
            break;
        if (args[3].u == 1) {
            int r = rail_at(a);
            if (r >= 0) {                                                /* the rail acts at the press, like the other programs' rails */
                wlrail_press(&a->ran, r, wlrail_now());
                rail_press(a, r);
                a->press = -1;
            } else {
                a->press = hit_at(a, a->px, a->py);
            }
        } else {
            wlrail_release(&a->ran);
            int id = hit_at(a, a->px, a->py);
            int pressed = a->press;
            a->press = -1;
            if (id >= 0 && id == pressed)
                activate(a, id);
            a->win.redraw = true;
        }
        break;
    }
    int rh = rail_at(a);
    if (rh != a->rail_hover) {
        a->rail_hover = rh;
        a->win.redraw = true;
    }
    int after = a->has_pointer ? hit_at(a, a->px, a->py) : -1;
    if (op == LM_WL_POINTER_EVT_BUTTON || before != after)
        a->win.redraw = true;
}

/* A typed character in the scientific calculator: false when it means nothing there. */
static bool sci_typed(struct app *a, char ch)
{
    static const struct { char ch; const char *ins; } T[] = {
        { 's', "sin(" }, { 'c', "cos(" }, { 't', "tan(" }, { 'l', "ln(" }, { 'g', "log(" }, { 'r', "sqrt(" }, { 'q', "^2" }, { 'p', "pi" },
        { 'e', "e" }, { 'a', "ans" }, { 'm', "mod" }, { 'E', "E" }, { '!', "!" }, { '^', "^" }, { '(', "(" }, { ')', ")" }, { '%', "%" },
        { 'x', "*" }, { 'X', "*" }, { ',', "." },
    };
    if (strchr("0123456789.+-*/", ch)) {
        char one[2] = { ch, 0 };
        sci_insert(&a->sci, one);
        return true;
    }
    for (size_t i = 0; i < sizeof(T) / sizeof(T[0]); i++)
        if (T[i].ch == ch) {
            sci_insert(&a->sci, T[i].ins);
            return true;
        }
    if (ch == 'n')
        sci_key_press(a, skey_by_act('n'));
    else if (ch == 'd')
        sci_key_press(a, skey_by_act('D'));
    else if (ch == 'i')
        sci_insert(&a->sci, "^(-1)");
    else if (ch == '=')
        sci_key_press(a, skey_by_act('='));
    else
        return false;
    return true;
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op != LM_WL_KEYBOARD_EVT_KEY)
        return;
    a->clip.serial = args[0].u;
    if (args[3].u == 0)
        return;
    uint32_t ks = lm_keymap_keysym(args[2].u, a->win.mods);
    char txt[8];
    char key = 0;
    bool ctrl = (a->win.mods & LM_MOD_CTRL) != 0;
    a->win.redraw = true;
    if (ctrl && lm_keysym_to_utf8(ks, txt) == 1 && !(a->win.mods & (LM_MOD_ALT | LM_MOD_SUPER))) {
        if (txt[0] == 'c' || txt[0] == 'C')                             /* Ctrl+C: the number on the display (the converter: its answer) */
            copy_result(a);
        else if (txt[0] == 'v' || txt[0] == 'V')                        /* Ctrl+V: a number from the clipboard */
            paste_clipboard(a);
        else if (txt[0] == 't' || txt[0] == 'T')                        /* Ctrl+T: the tape */
            show_tape(a, !a->tape_on);
        else if (txt[0] >= '1' && txt[0] <= '4')                        /* Ctrl+1 .. 4: the modes, in the rail's order */
            set_mode(a, MODE_ORDER[txt[0] - '1']);
        return;
    }
    if (ks == LM_KS_Tab) {                                              /* Tab: the next mode on the rail (Shift+Tab the one before) */
        int at = 0;
        for (int i = 0; i < N_MODES; i++)
            if (MODE_ORDER[i] == a->mode)
                at = i;
        set_mode(a, MODE_ORDER[(at + ((a->win.mods & LM_MOD_SHIFT) ? N_MODES - 1 : 1)) % N_MODES]);
        return;
    }
    if (a->mode == MODE_PROG) {
        static const char *const ops[][2] = { { "+", "+" }, { "-", "-" }, { "*", "*" }, { "x", "*" }, { "/", "/" }, { "%", "%" }, { "(", "(" }, { ")", ")" },
                                              { "&", "&" }, { "|", "|" }, { "^", "^" }, { "~", "~" }, { "<", "<<" }, { ">", ">>" } };
        if (ks == LM_KS_Return || ks == LM_KS_KP_Enter || (lm_keysym_to_utf8(ks, txt) == 1 && txt[0] == '='))
            prog_key_press(a, pkey_by('=', NULL));
        else if (ks == LM_KS_BackSpace)
            prog_key_press(a, pkey_by('<', NULL));
        else if (ks == LM_KS_Escape || ks == LM_KS_Delete)
            prog_key_press(a, pkey_by('C', NULL));
        else if (ks >= LM_KS_F1 + 4 && ks <= LM_KS_F1 + 7)               /* F5 .. F8: hex, dec, oct, bin */
            prog_key_press(a, pkey_by("HDOB"[ks - LM_KS_F1 - 4], NULL));
        else if (lm_keysym_to_utf8(ks, txt) == 1 && !(a->win.mods & (LM_MOD_ALT | LM_MOD_SUPER))) {
            char up = (char)toupper((unsigned char)txt[0]);
            if (pg_digit(up) >= 0) {
                if (pg_digit(up) < a->prog.base) {
                    char one[2] = { up, 0 };
                    prog_insert(&a->prog, one);
                }
            } else if (txt[0] == 'n') {
                prog_key_press(a, pkey_by('n', NULL));
            } else {
                for (size_t i = 0; i < sizeof(ops) / sizeof(ops[0]); i++)
                    if (txt[0] == ops[i][0][0])
                        prog_insert(&a->prog, ops[i][1]);
            }
        }
        return;
    }
    if (a->mode == MODE_CONV && a->pick != PICK_NONE) {
        if (ks == LM_KS_Escape)
            a->pick = PICK_NONE;
        return;
    }
    if (a->mode == MODE_SCI) {
        if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
            sci_key_press(a, skey_by_act('='));
        else if (ks == LM_KS_BackSpace)
            sci_key_press(a, skey_by_act('<'));
        else if (ks == LM_KS_Escape || ks == LM_KS_Delete)
            sci_key_press(a, skey_by_act('C'));
        else if (lm_keysym_to_utf8(ks, txt) == 1 && !(a->win.mods & (LM_MOD_ALT | LM_MOD_SUPER)))
            sci_typed(a, txt[0]);
        return;
    }
    if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
        key = '=';
    else if (ks == LM_KS_BackSpace)
        key = '<';
    else if (ks == LM_KS_Escape || ks == LM_KS_Delete)
        key = 'C';
    else if (lm_keysym_to_utf8(ks, txt) == 1 && !(a->win.mods & (LM_MOD_ALT | LM_MOD_SUPER))) {
        if (strchr("0123456789.+-*/%=", txt[0]))
            key = txt[0];
        else if (txt[0] == 'c' || txt[0] == 'C')
            key = 'C';
        else if (txt[0] == ',')
            key = '.';
        else if (txt[0] == 'x' || txt[0] == 'X')
            key = '*';
        else if (txt[0] == 'n')
            key = 'n';
        else if (a->mode == MODE_CONV && txt[0] == 's')
            swap_units(a);
        else if (a->mode == MODE_CALC) {
            if (txt[0] == 'r')
                key = 'r';
            else if (txt[0] == 'q')
                key = 's';
            else if (txt[0] == 'i')
                key = 'i';
            else if (txt[0] == 'm')
                key = 'R';
            else if (txt[0] == 'p')
                key = 'M';
            else if (txt[0] == 'o')
                key = 'N';
            else if (txt[0] == 'z')
                key = 'Q';
        }
    }
    if (key) {
        if (a->mode == MODE_CALC)
            calc_key_press(a, key);
        else
            conv_key_press(a, key);
    }
}

static void global_event(struct wlwin *w, uint32_t name, const char *iface, uint32_t ver)
{
    struct app *a = w->data;
    wlclip_global(&a->clip, w, name, iface, ver);
}

/* ---- without a window: --convert and --rates ---------------------------------------------------------------------------- */

/* The rates, fetched now when the cache has none or they are older than an hour. */
static bool rates_now(struct cv_rates *r, bool force, char *err, size_t en)
{
    bool have = cv_rates_load(r);
    time_t now = time(NULL);
    if (!force && have && now - r->fetched <= 3600 && now >= r->fetched)
        return true;
    struct cv_fetch f = { .fd = -1 };
    if (!cv_fetch_start(&f)) {
        snprintf(err, en, "%s", tr("curl could not be started"));
        return have;
    }
    bool ok = false;
    for (;;) {
        struct pollfd p = { .fd = f.fd, .events = POLLIN };
        poll(&p, 1, 500);
        if (cv_fetch_poll(&f, r, &ok, err, en))
            break;
    }
    if (ok)
        cv_rates_save(r);
    return ok || have;
}

static int convert_cmd(int argc, char **argv)
{
    if (argc < 5) {
        fprintf(stderr, "usage: mellagui-calc --convert VALUE FROM TO   (e.g. 100 km mi, 20 EUR USD, 37 \xc2\xb0" "C \xc2\xb0" "F)\n");
        return 2;
    }
    char *end;
    double v = strtod(argv[2], &end);
    if (end == argv[2] || *end) {
        fprintf(stderr, "mellagui-calc: '%s' is not a number\n", argv[2]);
        return 2;
    }
    struct cv_rates r = { 0 };
    char err[160] = "";
    int cur = cv_currency_cat();
    bool money = strlen(argv[3]) == 3;                                 /* three capital letters: a currency, which needs the rates */
    for (const char *s = argv[3]; *s; s++)
        money = money && *s >= 'A' && *s <= 'Z';
    if (money) {
        if (!rates_now(&r, false, err, sizeof(err))) {
            fprintf(stderr, "mellagui-calc: no exchange rates: %s\n", err);
            return 1;
        }
        cv_rates_apply(&r);
    }
    for (int c = 0; c < cv_ncats; c++) {
        int f = cv_find_unit(c, argv[3]), t = cv_find_unit(c, argv[4]);
        if (f < 0 || t < 0)
            continue;
        double out;
        if (!cv_convert(&cv_cats[c].units[f], &cv_cats[c].units[t], v, &out)) {
            fprintf(stderr, "mellagui-calc: no answer\n");
            return 1;
        }
        char s[64];
        cv_format(c, &cv_cats[c].units[t], out, s, sizeof(s));
        printf("%s %s\n", s, cv_cats[c].units[t].sym);
        if (c == cur)
            printf("(ECB rates of %s)\n", r.date[0] ? r.date : "?");
        return 0;
    }
    fprintf(stderr, "mellagui-calc: cannot convert %s to %s\n", argv[3], argv[4]);
    return 2;
}

static int rates_cmd(void)
{
    struct cv_rates r = { 0 };
    char err[160] = "";
    if (!rates_now(&r, true, err, sizeof(err))) {
        fprintf(stderr, "mellagui-calc: no exchange rates: %s\n", err);
        return 1;
    }
    if (err[0])
        fprintf(stderr, "mellagui-calc: could not fetch new rates (%s): these are the saved ones\n", err);
    printf("ECB rates of %s, one euro buys:\n", r.date[0] ? r.date : "?");
    for (int i = 0; i < r.n; i++)
        printf("  %-4s %-22s %.10g\n", r.code[i], cv_currency_name(r.code[i]), r.per_eur[i]);
    return 0;
}

/* The settings changed, the language perhaps: the window's title is the one text the compositor holds. */
static void look(struct wlwin *w)
{
    WLC_SEND(w->c, w->toplevel, LM_XDG_TOPLEVEL_REQ_SET_TITLE, { .s = tr("Calculator") });
}

int main(int argc, char **argv)
{
    wlwin_hidpi();                      /* draws through the wlwin_* calls only: sharp on a scaled screen */
    lm_theme_load_env();
    signal(SIGCHLD, SIG_DFL);           /* (a program started from Files inherits SIGCHLD ignored: then waitpid would not see curl end) */
    if (argc > 1 && !strcmp(argv[1], "--selftest"))
        return selftest() | selftest_more();
    if (argc > 1 && !strcmp(argv[1], "--convert"))
        return convert_cmd(argc, argv);
    if (argc > 1 && !strcmp(argv[1], "--rates"))
        return rates_cmd();

    static const struct wlwin_ops ops = { .paint = paint, .global = global_event, .pointer = pointer_event, .keyboard = keyboard_event, .look = look };
    static struct app a = { .press = -1, .pick = PICK_NONE, .fetch = { .fd = -1 }, .rail_hover = -1, .sci = { .deg = true },
                            .prog = { .base = 10, .bits = 64, .is_signed = true, .e = { .prog_words = true } } };
    cv_rates_load(&a.rates);
    cv_rates_apply(&a.rates);
    conf_load(&a);
    tape_load(&a.tape);
    a.rail = wlrail_wanted("MELLAGUI_CALC_RAIL");
    wlrail_init(&a.ran);
    if (wlwin_connect(&a.win, "mellagui-calc", &ops, &a) < 0)
        return 1;
    if (a.rail)
        wlwin_set_inset(&a.win, WLRAIL_W);          /* (after the connect, which clears the window; before the open: it makes room) */
    int height = want_h(a.mode) + (a.rail ? 0 : TAB_H + PAD);
    if (wlwin_open(&a.win, tr("Calculator"), "mellagui.calc", want_w(a.mode, a.tape_on), height, 220, 380) < 0)
        return 1;
    wlclip_attach(&a.clip, &a.win);
    maybe_fetch(&a, false);
    for (;;) {
        int timeout = a.fetch.pid > 0 ? 1000 : currency_shown(&a) ? 60000 : -1;
        if (a.rail) {
            struct wlrail L;
            rails(&a, &L);
            timeout = wlrail_loop(&a.win, &a.ran, &L, a.rail_hover, timeout);
        }
        if (!wlwin_step_fd(&a.win, timeout, a.fetch.pid > 0 ? a.fetch.fd : -1))
            break;
        if (a.fetch.pid > 0)
            fetch_poll(&a);
        else
            maybe_fetch(&a, false);
    }
    cv_fetch_stop(&a.fetch);
    wlwin_destroy(&a.win);
    return 0;
}
