/*
 * formula.c - recursive-descent parser that evaluates as it parses.
 *
 *   expr    := not { (#AND# | #OR#) not }          left to right
 *   not     := #NOT# not | compare
 *   compare := arith { (= <> < > <= >=) arith }    1 for true, 0 for false
 *   arith   := with /GPL, VisiCalc's flat chain, left to right:
 *                  unary { (+ - * / ^) unary }
 *              with /GPA, algebraic precedence, as in Lotus 1-2-3:
 *                  sum    := term { (+ | -) term }
 *                  term   := signed { (* | /) signed }
 *                  signed := '-' signed | '+' signed | power
 *                  power  := primary { '^' ['-' | '+'] primary }
 *              so 2+3*4 is 14 and -2^2 is -4 (^ binds tighter than -).
 *   unary   := '-' unary | '+' unary | primary
 *   primary := number | ref | '(' expr ')' | '@' function
 *   ref     := [sheet ':'] ['$'] column ['$'] row  $ = absolute, for /R
 *   range   := ref (... | .. | . | :) ref
 *
 * As in Lotus 1-2-3 Release 3, a workbook has sheets A, B, C ... and a
 * reference may name one: B:C4. Without a sheet it means the sheet the
 * formula is on, so it follows the formula when it is copied to another
 * sheet; with one it stays. A range whose corners are on different
 * sheets, A:B3...D:B3, is three-dimensional: the same cells on every sheet
 * from A to D. A reference to a sheet that does not exist is ERROR.
 *
 * A referenced cell contributes its last computed value; empty cells and
 * labels count as 0. ERROR beats NA, and both propagate through arithmetic,
 * comparisons and logic.
 */
#define _POSIX_C_SOURCE 200809L

#include "formula.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct parser {
    const char *s;          /* current position */
    const char *start;
    const char *err;        /* first syntax error, if any */
    const char *err_at;
    formula_ref_fn on_ref;  /* if set: report every cell the formula reads */
    void *ctx;
    struct shift *sh;       /* if set: rewrite references (formula_shift) */
};

/* Corners with their sheets resolved: s1 <= s2, r1 <= r2, c1 <= c2. */
struct range { int s1, r1, c1, s2, r2, c2; };

/* The sheet a reference reads: its own, or the formula's (-1). */
static int on_sheet(int s)
{
    return s < 0 ? sheet_cur : s;
}

static void report_range(struct parser *p, int s1, int r1, int c1,
                         int s2, int r2, int c2)
{
    int s, r, c;

    if (p->on_ref == NULL)
        return;
    if (s2 >= sheet_count) s2 = sheet_count - 1;
    if (r2 >= SHEET_ROWS) r2 = SHEET_ROWS - 1;
    if (c2 >= SHEET_COLS) c2 = SHEET_COLS - 1;
    for (s = s1; s <= s2; s++)
        for (r = r1; r <= r2; r++)
            for (c = c1; c <= c2; c++)
                p->on_ref(s, r, c, p->ctx);
}

/* ---- rewriting references for inserted or deleted rows/columns -------- */

/*
 * The parser reports where each reference is written in the source, and
 * the rewriter copies the formula through, replacing only the references
 * that move. Going through the parser means numbers such as 1E5 and
 * function names such as @LOG10 are never mistaken for cells.
 */
struct shift {
    int axis, at, n;        /* as for formula_shift */
    int sheet;              /* for 'R' and 'C': the sheet that changes */
    int move, dr, dc;       /* if move: formula_move, by dr rows, dc cols */
    const char *copied;     /* source copied to out up to here */
    char *out;
    size_t len;
    int lost;               /* a reference pointed into deleted cells */
};

static void sh_copy(struct shift *sh, const char *upto)
{
    size_t k = (size_t)(upto - sh->copied);

    memcpy(sh->out + sh->len, sh->copied, k);
    sh->len += k;
    sh->copied = upto;
}

static void sh_put(struct shift *sh, const char *s)
{
    size_t k = strlen(s);

    memcpy(sh->out + sh->len, s, k);
    sh->len += k;
}

/* s: the sheet, or -1 for none written.
 * abs: bit 1 = column is absolute ($A1), bit 2 = row is ($A$1, A$1) */
static void sh_put_ref(struct shift *sh, int s, int r, int c, int abs)
{
    char b[20], name[4];

    snprintf(b, sizeof b, "%s%s%s%s%d", s >= 0 ? sheet_name(s) : "",
             abs & 1 ? "$" : "", col_name(c, name), abs & 2 ? "$" : "", r + 1);
    sh_put(sh, b);
}

static void sh_lost(struct shift *sh, const char *a, const char *b)
{
    sh_copy(sh, a);
    sh_put(sh, "@ERROR");
    sh->lost = 1;
    sh->copied = b;
}

/* Copying: a relative row or column moves with the copy, an absolute one
 * stays. Returns 0 if the result falls off the sheet. */
static int mv(const struct shift *sh, int *r, int *c, int abs)
{
    if (!(abs & 2)) *r += sh->dr;
    if (!(abs & 1)) *c += sh->dc;
    return *r >= 0 && *r < SHEET_ROWS && *c >= 0 && *c < SHEET_COLS;
}

static void move_ref(struct parser *p, const char *a, const char *b,
                     int s, int r, int c, int abs)
{
    struct shift *sh = p->sh;
    int r0 = r, c0 = c;

    if (!mv(sh, &r, &c, abs)) {
        sh_lost(sh, a, b);
        return;
    }
    if (r == r0 && c == c0)
        return;
    sh_copy(sh, a);
    sh_put_ref(sh, s, r, c, abs);
    sh->copied = b;
}

static void move_range(struct parser *p,
                       const char *a1, const char *b1, int s1, int r1, int c1, int abs1,
                       const char *a2, const char *b2, int s2, int r2, int c2, int abs2)
{
    struct shift *sh = p->sh;

    if (!mv(sh, &r1, &c1, abs1) || !mv(sh, &r2, &c2, abs2)) {
        sh_lost(sh, a1, b2);
        return;
    }
    sh_copy(sh, a1);
    sh_put_ref(sh, s1, r1, c1, abs1);
    sh->copied = b1;
    sh_copy(sh, a2);
    sh_put_ref(sh, s2, r2, c2, abs2);
    sh->copied = b2;
}

static int sh_limit(const struct shift *sh)
{
    return sh->axis == 'R' ? SHEET_ROWS : sh->axis == 'C' ? SHEET_COLS : SHEET_MAX;
}

/* Where index i goes: -1 if it was deleted; >= sh_limit if pushed off. */
static int sh_map(const struct shift *sh, int i)
{
    if (i < sh->at)
        return i;
    if (sh->n > 0)
        return i + sh->n;
    if (i < sh->at - sh->n)
        return -1;
    return i + sh->n;
}

/* Does a reference written with sheet s (-1: none) see the change? Rows
 * and columns change on one sheet; sheets move only in references that
 * name them. */
static int sh_affects(const struct shift *sh, int s)
{
    return sh->axis == 'S' ? s >= 0 : on_sheet(s) == sh->sheet;
}

static int *sh_index(const struct shift *sh, int *s, int *r, int *c)
{
    return sh->axis == 'R' ? r : sh->axis == 'C' ? c : s;
}

/* A single reference, written at [a, b). */
static void shift_ref(struct parser *p, const char *a, const char *b,
                      int s, int r, int c, int abs)
{
    struct shift *sh = p->sh;
    int *i = sh_index(sh, &s, &r, &c), m;

    if (sh->move) {
        move_ref(p, a, b, s, r, c, abs);
        return;
    }
    if (!sh_affects(sh, s))
        return;
    m = sh_map(sh, *i);
    if (m == *i)
        return;
    if (m < 0 || m >= sh_limit(sh)) {
        sh_lost(sh, a, b);
        return;
    }
    sh_copy(sh, a);
    *i = m;
    sh_put_ref(sh, s, r, c, abs);
    sh->copied = b;
}

/* A range, its two corners written at [a1, b1) and [a2, b2). Deleting
 * cells inside it shrinks it, inserting inside it grows it; only when
 * every cell is deleted does it become @ERROR. */
static void shift_range(struct parser *p,
                        const char *a1, const char *b1, int s1, int r1, int c1, int abs1,
                        const char *a2, const char *b2, int s2, int r2, int c2, int abs2)
{
    struct shift *sh = p->sh;
    int *i1, *i2, lo, hi, nlo, nhi, lim = sh_limit(sh);

    if (sh->move) {
        move_range(p, a1, b1, s1, r1, c1, abs1, a2, b2, s2, r2, c2, abs2);
        return;
    }
    if (sh->axis == 'S' && (s1 < 0 || s2 < 0)) {
        /* at most one corner names a sheet: that one moves on its own,
         * and if its sheet is deleted the whole range goes */
        if (s1 < 0 && s2 < 0)
            return;
        nlo = sh_map(sh, s1 >= 0 ? s1 : s2);
        if (nlo < 0 || nlo >= lim)
            sh_lost(sh, a1, b2);
        else if (s1 >= 0)
            shift_ref(p, a1, b1, s1, r1, c1, abs1);
        else if (s2 >= 0)
            shift_ref(p, a2, b2, s2, r2, c2, abs2);
        return;
    }
    /* rows or columns of one sheet: a range on another sheet, or one
     * that spans several (3D), is left as it is */
    if (sh->axis != 'S'
        && (!sh_affects(sh, s1) || on_sheet(s2 >= 0 ? s2 : s1) != sh->sheet))
        return;
    i1 = sh_index(sh, &s1, &r1, &c1);
    i2 = sh_index(sh, &s2, &r2, &c2);
    lo = *i1 < *i2 ? *i1 : *i2;
    hi = *i1 < *i2 ? *i2 : *i1;
    nlo = sh_map(sh, lo);
    nhi = sh_map(sh, hi);

    if (nlo < 0)
        nlo = sh->at;           /* first cells deleted: start after the gap */
    if (nhi < 0)
        nhi = sh->at - 1;       /* last cells deleted: end before the gap */
    if (nhi >= lim)
        nhi = lim - 1;          /* pushed off the edge: stop at the edge */
    if (nlo == lo && nhi == hi)
        return;
    if (nlo > nhi || nlo >= lim) {
        sh_lost(sh, a1, b2);
        return;
    }
    sh_copy(sh, a1);
    if (*i1 <= *i2) {
        *i1 = nlo;
        *i2 = nhi;
    } else {
        *i1 = nhi;
        *i2 = nlo;
    }
    sh_put_ref(sh, s1, r1, c1, abs1);
    sh->copied = b1;
    sh_copy(sh, a2);            /* the dots between the corners */
    sh_put_ref(sh, s2, r2, c2, abs2);
    sh->copied = b2;
}

/* ---- values ---------------------------------------------------------- */

static struct val mk_num(double n)
{
    struct val v;
    if (isfinite(n)) {
        v.kind = VAL_NUM;
        v.num = n;
    } else {
        v.kind = VAL_ERR;
        v.num = 0;
    }
    return v;
}

static struct val mk(enum val_kind k)
{
    struct val v;
    v.kind = k;
    v.num = 0;
    return v;
}

/* Non-number operand wins: ERROR over NA. Returns 1 if it decided r. */
static int propagate(struct val a, struct val b, struct val *r)
{
    if (a.kind == VAL_ERR || b.kind == VAL_ERR) {
        *r = mk(VAL_ERR);
        return 1;
    }
    if (a.kind == VAL_NA || b.kind == VAL_NA) {
        *r = mk(VAL_NA);
        return 1;
    }
    return 0;
}

static struct val binop(struct val a, int op, struct val b)
{
    struct val r;

    if (propagate(a, b, &r))
        return r;
    switch (op) {
    case '+': return mk_num(a.num + b.num);
    case '-': return mk_num(a.num - b.num);
    case '*': return mk_num(a.num * b.num);
    case '/': return b.num == 0 ? mk(VAL_ERR) : mk_num(a.num / b.num);
    case '^': return mk_num(pow(a.num, b.num));
    }
    return mk(VAL_ERR);
}

static struct val compare(struct val a, const char *op, struct val b)
{
    struct val r;
    int t;

    if (propagate(a, b, &r))
        return r;
    if (strcmp(op, "=") == 0)       t = a.num == b.num;
    else if (strcmp(op, "<>") == 0) t = a.num != b.num;
    else if (strcmp(op, "<=") == 0) t = a.num <= b.num;
    else if (strcmp(op, ">=") == 0) t = a.num >= b.num;
    else if (strcmp(op, "<") == 0)  t = a.num < b.num;
    else                            t = a.num > b.num;
    return mk_num(t);
}

static struct val cell_val(int s, int r, int c)
{
    const struct cell *cl = sheet_cell_on(s, r, c);

    if (cl == NULL)
        return mk(VAL_ERR);         /* no such sheet */
    return cl->type == CELL_VALUE ? cl->v : mk_num(0);
}

/* ---- lexing helpers -------------------------------------------------- */

static void fail(struct parser *p, const char *msg)
{
    if (p->err == NULL) {
        p->err = msg;
        p->err_at = p->s;
    }
}

static void skip(struct parser *p)
{
    while (*p->s == ' ')
        p->s++;
}

static int accept(struct parser *p, int ch)
{
    skip(p);
    if (*p->s == ch) {
        p->s++;
        return 1;
    }
    return 0;
}

static void expect(struct parser *p, int ch, const char *msg)
{
    if (!accept(p, ch))
        fail(p, msg);
}

/* A cell reference like A1, BK254, $A$1 or C:B4. Sets *sheet (-1 if none
 * is written) and *abs (see sh_put_ref). Leaves p unchanged if there is
 * none. */
static int parse_ref(struct parser *p, int *sheet, int *row, int *col, int *abs)
{
    const char *s = p->s;
    int c = 0, r = 0, nl = 0, nd = 0, a = 0, sh = -1;

    if (isalpha((unsigned char)s[0]) && s[1] == ':'
        && (s[2] == '$' || isalpha((unsigned char)s[2]))) {
        sh = toupper((unsigned char)s[0]) - 'A';
        s += 2;
    }
    if (*s == '$') { a |= 1; s++; }
    while (isalpha((unsigned char)*s) && nl < 3) {
        c = c * 26 + (toupper((unsigned char)*s) - 'A' + 1);
        s++;
        nl++;
    }
    if (nl > 0 && *s == '$') { a |= 2; s++; }
    while (isdigit((unsigned char)*s) && nd < 4) {
        r = r * 10 + (*s - '0');
        s++;
        nd++;
    }
    if (nl == 0 || nd == 0 || isalnum((unsigned char)*s))
        return 0;
    if (c > SHEET_COLS || r < 1 || r > SHEET_ROWS)
        return 0;
    *sheet = sh;
    *row = r - 1;
    *col = c - 1;
    *abs = a;
    p->s = s;
    return 1;
}

/* ref (...|..|.|:) ref. Leaves p unchanged if this isn't a range. */
static int parse_range(struct parser *p, struct range *rg)
{
    const char *save, *end1, *start2;
    int dots = 0, t, abs1, abs2 = 0, s1, s2 = -1;

    skip(p);
    save = p->s;
    if (!parse_ref(p, &s1, &rg->r1, &rg->c1, &abs1))
        return 0;
    end1 = p->s;
    skip(p);
    if (*p->s == ':') {
        p->s++;
    } else {
        while (*p->s == '.' && dots < 3) {
            p->s++;
            dots++;
        }
        if (dots == 0) {
            p->s = save;
            return 0;
        }
    }
    skip(p);
    start2 = p->s;
    if (!parse_ref(p, &s2, &rg->r2, &rg->c2, &abs2)) {
        fail(p, "expected a cell after the range dots");
        rg->r2 = rg->r1;
        rg->c2 = rg->c1;
    } else if (p->sh) {
        shift_range(p, save, end1, s1, rg->r1, rg->c1, abs1,
                    start2, p->s, s2, rg->r2, rg->c2, abs2);
    }
    /* the second corner is on the first one's sheet unless it says */
    rg->s1 = on_sheet(s1);
    rg->s2 = s2 >= 0 ? s2 : rg->s1;
    if (rg->s1 > rg->s2) { t = rg->s1; rg->s1 = rg->s2; rg->s2 = t; }
    if (rg->r1 > rg->r2) { t = rg->r1; rg->r1 = rg->r2; rg->r2 = t; }
    if (rg->c1 > rg->c2) { t = rg->c1; rg->c1 = rg->c2; rg->c2 = t; }
    report_range(p, rg->s1, rg->r1, rg->c1, rg->s2, rg->r2, rg->c2);
    return 1;
}

/* ---- grammar --------------------------------------------------------- */

static struct val parse_expr(struct parser *p);

static struct val parse_number(struct parser *p)
{
    const char *s = p->s;
    char buf[64];
    size_t n;
    int digits = 0;

    while (isdigit((unsigned char)*s)) { s++; digits++; }
    if (*s == '.') {
        s++;
        while (isdigit((unsigned char)*s)) { s++; digits++; }
    }
    if (digits == 0) {
        fail(p, "expected a number");
        return mk(VAL_ERR);
    }
    if ((*s == 'E' || *s == 'e')
        && (isdigit((unsigned char)s[1])
            || ((s[1] == '+' || s[1] == '-') && isdigit((unsigned char)s[2])))) {
        s += 2;
        while (isdigit((unsigned char)*s))
            s++;
    }
    n = (size_t)(s - p->s);
    if (n >= sizeof buf) {
        fail(p, "number too long");
        return mk(VAL_ERR);
    }
    memcpy(buf, p->s, n);
    buf[n] = '\0';
    p->s = s;
    return mk_num(strtod(buf, NULL));
}

/* Running totals for the list functions. */
struct agg {
    double sum, min, max;
    int n, na, err;
};

static void agg_add(struct agg *a, struct val v)
{
    if (v.kind == VAL_ERR) { a->err = 1; return; }
    if (v.kind == VAL_NA)  { a->na = 1;  return; }
    if (a->n == 0 || v.num < a->min) a->min = v.num;
    if (a->n == 0 || v.num > a->max) a->max = v.num;
    a->sum += v.num;
    a->n++;
}

/* (item, item, ...) where each item is a range or an expression.
 * Only value cells in a range take part (blanks and labels are skipped).
 * A 3D range adds up the same cells on every sheet it spans. */
static void parse_list(struct parser *p, struct agg *a)
{
    const struct cell *cl;
    struct range rg;
    int s, r, c;

    memset(a, 0, sizeof *a);
    expect(p, '(', "expected '('");
    if (accept(p, ')'))
        return;
    do {
        if (parse_range(p, &rg)) {
            for (s = rg.s1; s <= rg.s2; s++) {
                if (s >= sheet_count) {
                    agg_add(a, mk(VAL_ERR));    /* no such sheet */
                    break;
                }
                for (r = rg.r1; r <= rg.r2; r++)
                    for (c = rg.c1; c <= rg.c2; c++)
                        if ((cl = sheet_cell_on(s, r, c))->type == CELL_VALUE)
                            agg_add(a, cl->v);
            }
        } else {
            agg_add(a, parse_expr(p));
        }
    } while (accept(p, ',') && p->err == NULL);
    expect(p, ')', "expected ')'");
}

static struct val fn_list(struct parser *p, const char *name)
{
    struct agg a;

    parse_list(p, &a);
    if (a.err) return mk(VAL_ERR);
    if (a.na)  return mk(VAL_NA);
    if (strcmp(name, "SUM") == 0)   return mk_num(a.sum);
    if (strcmp(name, "COUNT") == 0) return mk_num(a.n);
    if (a.n == 0)                   return mk(VAL_ERR);
    if (strcmp(name, "MIN") == 0)   return mk_num(a.min);
    if (strcmp(name, "MAX") == 0)   return mk_num(a.max);
    return mk_num(a.sum / a.n);     /* AVERAGE */
}

/* @NPV(rate, range): sum of v[i] / (1+rate)^i, i = 1.. */
static struct val fn_npv(struct parser *p)
{
    struct val rate, v, r = mk_num(0);
    struct range rg;
    int i = 1, row, col;
    double total = 0;

    expect(p, '(', "expected '('");
    rate = parse_expr(p);
    expect(p, ',', "expected ','");
    if (!parse_range(p, &rg))
        fail(p, "expected a range");
    expect(p, ')', "expected ')'");
    if (p->err || rg.s1 != rg.s2)
        return mk(VAL_ERR);         /* one sheet only */

    for (row = rg.r1; row <= rg.r2; row++)
        for (col = rg.c1; col <= rg.c2; col++, i++) {
            v = cell_val(rg.s1, row, col);
            if (propagate(rate, v, &r))
                return r;
            total += v.num / pow(1 + rate.num, i);
        }
    return mk_num(total);
}

/* @LOOKUP(x, range): range is one row or column in ascending order; find
 * the last entry <= x and return the cell beside it (right of a column,
 * below a row). */
static struct val fn_lookup(struct parser *p)
{
    struct val x, v, r;
    struct range rg;
    int vertical, i, n, row, col, hit = -1;

    expect(p, '(', "expected '('");
    x = parse_expr(p);
    expect(p, ',', "expected ','");
    if (!parse_range(p, &rg))
        fail(p, "expected a range");
    expect(p, ')', "expected ')'");
    if (p->err || rg.s1 != rg.s2)
        return mk(VAL_ERR);
    if (rg.r1 != rg.r2 && rg.c1 != rg.c2)
        return mk(VAL_ERR);         /* must be a single row or column */

    vertical = rg.c1 == rg.c2;
    /* The result comes from the cells beside the range; which one depends
     * on the data, so report them all (like Excel's dynamic dependencies). */
    if (vertical)
        report_range(p, rg.s1, rg.r1, rg.c1 + 1, rg.s1, rg.r2, rg.c1 + 1);
    else
        report_range(p, rg.s1, rg.r1 + 1, rg.c1, rg.s1, rg.r1 + 1, rg.c2);
    n = vertical ? rg.r2 - rg.r1 + 1 : rg.c2 - rg.c1 + 1;
    for (i = 0; i < n; i++) {
        row = vertical ? rg.r1 + i : rg.r1;
        col = vertical ? rg.c1 : rg.c1 + i;
        v = cell_val(rg.s1, row, col);
        if (propagate(x, v, &r))
            return r;
        if (v.num > x.num)
            break;
        hit = i;
    }
    if (hit < 0)
        return mk(VAL_NA);
    row = vertical ? rg.r1 + hit : rg.r1 + 1;
    col = vertical ? rg.c1 + 1 : rg.c1 + hit;
    if (row >= SHEET_ROWS || col >= SHEET_COLS)
        return mk(VAL_ERR);
    return cell_val(rg.s1, row, col);
}

static double fn_int(double x) { return x < 0 ? ceil(x) : floor(x); }

/* @IF(cond, then, else): any number but 0 is true. Both branches are
 * parsed (and evaluated, as everything here); only one is returned. */
static struct val fn_if(struct parser *p)
{
    struct val c, a, b;

    expect(p, '(', "expected '('");
    c = parse_expr(p);
    expect(p, ',', "expected ','");
    a = parse_expr(p);
    expect(p, ',', "expected ','");
    b = parse_expr(p);
    expect(p, ')', "expected ')'");
    if (c.kind != VAL_NUM)
        return c;
    return c.num != 0 ? a : b;
}

/* @MOD(x, y) and @ROUND(x, n): two arguments. */
static struct val fn_two(struct parser *p, int mod)
{
    struct val x, y, r;
    double k;

    expect(p, '(', "expected '('");
    x = parse_expr(p);
    expect(p, ',', "expected ','");
    y = parse_expr(p);
    expect(p, ')', "expected ')'");
    if (propagate(x, y, &r))
        return r;
    if (mod)
        return y.num == 0 ? mk(VAL_ERR) : mk_num(fmod(x.num, y.num));
    if (fabs(y.num) > 15)
        return mk(VAL_ERR);
    k = pow(10, fn_int(y.num));
    return mk_num(round(x.num * k) / k);
}

static const struct {
    const char *name;
    double (*f)(double);
} math1[] = {
    { "ABS", fabs }, { "INT", fn_int }, { "SQRT", sqrt }, { "EXP", exp },
    { "LN", log }, { "LOG10", log10 }, { "SIN", sin }, { "COS", cos },
    { "TAN", tan }, { "ASIN", asin }, { "ACOS", acos }, { "ATAN", atan },
};

static struct val parse_function(struct parser *p)
{
    char name[16];
    size_t n = 0, i;
    struct val x;

    while (isalnum((unsigned char)*p->s)) {
        if (n + 1 < sizeof name)
            name[n++] = (char)toupper((unsigned char)*p->s);
        p->s++;
    }
    name[n] = '\0';

    if (strcmp(name, "PI") == 0)    return mk_num(3.14159265358979323846);
    if (strcmp(name, "NA") == 0)    return mk(VAL_NA);
    if (strcmp(name, "ERROR") == 0) return mk(VAL_ERR);
    if (strcmp(name, "SUM") == 0 || strcmp(name, "MIN") == 0
        || strcmp(name, "MAX") == 0 || strcmp(name, "COUNT") == 0
        || strcmp(name, "AVERAGE") == 0)
        return fn_list(p, name);
    if (strcmp(name, "TRUE") == 0)  return mk_num(1);
    if (strcmp(name, "FALSE") == 0) return mk_num(0);
    if (strcmp(name, "IF") == 0)    return fn_if(p);
    if (strcmp(name, "MOD") == 0)   return fn_two(p, 1);
    if (strcmp(name, "ROUND") == 0) return fn_two(p, 0);
    if (strcmp(name, "ISNA") == 0 || strcmp(name, "ISERR") == 0) {
        expect(p, '(', "expected '('");
        x = parse_expr(p);
        expect(p, ')', "expected ')'");
        return mk_num(x.kind == (name[2] == 'N' ? VAL_NA : VAL_ERR));
    }
    if (strcmp(name, "NPV") == 0)    return fn_npv(p);
    if (strcmp(name, "LOOKUP") == 0) return fn_lookup(p);

    for (i = 0; i < sizeof math1 / sizeof math1[0]; i++) {
        if (strcmp(name, math1[i].name) == 0) {
            expect(p, '(', "expected '('");
            x = parse_expr(p);
            expect(p, ')', "expected ')'");
            if (x.kind != VAL_NUM)
                return x;
            return mk_num(math1[i].f(x.num));
        }
    }
    fail(p, "unknown function");
    return mk(VAL_ERR);
}

static struct val parse_primary(struct parser *p)
{
    struct val v;
    int s, r, c;

    skip(p);
    if (*p->s == '(') {
        p->s++;
        v = parse_expr(p);
        expect(p, ')', "expected ')'");
        return v;
    }
    if (isdigit((unsigned char)*p->s) || *p->s == '.')
        return parse_number(p);
    if (*p->s == '@') {
        p->s++;
        return parse_function(p);
    }
    if (isalpha((unsigned char)*p->s) || *p->s == '$') {
        const char *a = p->s;
        int abs;
        if (parse_ref(p, &s, &r, &c, &abs)) {
            if (p->sh)
                shift_ref(p, a, p->s, s, r, c, abs);
            s = on_sheet(s);
            report_range(p, s, r, c, s, r, c);
            return cell_val(s, r, c);
        }
        fail(p, "not a cell (A1 .. BK254, or C:A1 on sheet C)");
        return mk(VAL_ERR);
    }
    fail(p, *p->s ? "unexpected character" : "incomplete formula");
    return mk(VAL_ERR);
}

static struct val parse_unary(struct parser *p)
{
    struct val v;

    skip(p);
    if (*p->s == '-') {
        p->s++;
        v = parse_unary(p);
        if (v.kind == VAL_NUM)
            v.num = -v.num;
        return v;
    }
    if (*p->s == '+') {
        p->s++;
        return parse_unary(p);
    }
    return parse_primary(p);
}

/* ---- arithmetic: VisiCalc's flat chain, or algebraic precedence ------- */

static int arith_op(struct parser *p, const char *ops)
{
    int op;

    skip(p);
    op = *p->s;
    if (op == '\0' || strchr(ops, op) == NULL || p->err)
        return 0;
    p->s++;
    return op;
}

static struct val parse_flat(struct parser *p)
{
    struct val a = parse_unary(p);
    int op;

    while ((op = arith_op(p, "+-*/^")) != 0)
        a = binop(a, op, parse_unary(p));
    return a;
}

static struct val parse_power(struct parser *p)
{
    struct val a = parse_primary(p), b;
    int neg;

    while (arith_op(p, "^")) {
        skip(p);
        neg = *p->s == '-';
        if (neg || *p->s == '+')
            p->s++;
        b = parse_primary(p);
        if (neg && b.kind == VAL_NUM)
            b.num = -b.num;
        a = binop(a, '^', b);
    }
    return a;
}

static struct val parse_signed(struct parser *p)
{
    struct val v;

    skip(p);
    if (*p->s == '-' || *p->s == '+') {
        int neg = *p->s++ == '-';
        v = parse_signed(p);
        if (neg && v.kind == VAL_NUM)
            v.num = -v.num;
        return v;
    }
    return parse_power(p);
}

static struct val parse_term(struct parser *p)
{
    struct val a = parse_signed(p);
    int op;

    while ((op = arith_op(p, "*/")) != 0)
        a = binop(a, op, parse_signed(p));
    return a;
}

static struct val parse_sum(struct parser *p)
{
    struct val a = parse_term(p);
    int op;

    while ((op = arith_op(p, "+-")) != 0)
        a = binop(a, op, parse_term(p));
    return a;
}

static struct val parse_arith(struct parser *p)
{
    return sheet_prec == 'A' ? parse_sum(p) : parse_flat(p);
}

/* ---- comparisons and logic, the same under both settings ------------- */

static const char *rel_op(struct parser *p)
{
    static const char *ops[] = { "<=", ">=", "<>", "=", "<", ">" };
    size_t i, n;

    skip(p);
    if (p->err)
        return NULL;
    for (i = 0; i < sizeof ops / sizeof ops[0]; i++) {
        n = strlen(ops[i]);
        if (strncmp(p->s, ops[i], n) == 0) {
            p->s += n;
            return ops[i];
        }
    }
    return NULL;
}

static struct val parse_compare(struct parser *p)
{
    struct val a = parse_arith(p);
    const char *op;

    while ((op = rel_op(p)) != NULL)
        a = compare(a, op, parse_arith(p));
    return a;
}

/* #AND#, #OR#, #NOT# (any case). */
static int word(struct parser *p, const char *w)
{
    size_t n = strlen(w), i;

    skip(p);
    if (p->err)
        return 0;
    for (i = 0; i < n; i++)
        if (toupper((unsigned char)p->s[i]) != w[i])
            return 0;
    p->s += n;
    return 1;
}

static struct val parse_not(struct parser *p)
{
    struct val v;

    if (word(p, "#NOT#")) {
        v = parse_not(p);
        return v.kind == VAL_NUM ? mk_num(v.num == 0) : v;
    }
    return parse_compare(p);
}

static struct val parse_expr(struct parser *p)
{
    struct val a = parse_not(p), b, r;
    int is_and;

    for (;;) {
        if (word(p, "#AND#"))
            is_and = 1;
        else if (word(p, "#OR#"))
            is_and = 0;
        else
            return a;
        b = parse_not(p);
        if (propagate(a, b, &r))
            a = r;
        else
            a = mk_num(is_and ? (a.num != 0 && b.num != 0) : (a.num != 0 || b.num != 0));
    }
}

static struct val run(const char *s, struct parser *p)
{
    struct val v;

    p->s = p->start = s;
    p->err = p->err_at = NULL;
    if (p->on_ref == NULL)
        p->ctx = NULL;
    v = parse_expr(p);
    skip(p);
    if (*p->s != '\0')
        fail(p, *p->s == ')' ? "unbalanced ')'" : "unexpected character");
    return p->err ? mk(VAL_ERR) : v;
}

int formula_check(const char *s, const char **msg, int *pos)
{
    struct parser p;

    p.on_ref = NULL;
    p.sh = NULL;
    run(s, &p);
    if (p.err == NULL)
        return 0;
    *msg = p.err;
    *pos = (int)(p.err_at - p.start);
    return -1;
}

struct val formula_eval(const char *s)
{
    struct parser p;

    p.on_ref = NULL;
    p.sh = NULL;
    return run(s, &p);
}

void formula_refs(const char *s, formula_ref_fn fn, void *ctx)
{
    struct parser p;

    p.on_ref = fn;
    p.sh = NULL;
    p.ctx = ctx;
    run(s, &p);
}

static char *rewrite(const char *s, int axis, int sheet, int at, int n,
                     int move, int dr, int dc)
{
    struct parser p;
    struct shift sh;
    const char *msg;
    int pos;
    size_t len = strlen(s);

    /* a reference is at least 2 characters, its replacement at most 9
     * ("Z:$BK$254"), so 5 times the length is always enough */
    sh.out = malloc(5 * len + 8);
    if (sh.out == NULL)
        return NULL;
    sh.axis = axis;
    sh.sheet = sheet;
    sh.at = at;
    sh.n = n;
    sh.move = move;
    sh.dr = dr;
    sh.dc = dc;
    sh.copied = s;
    sh.len = 0;
    sh.lost = 0;
    p.on_ref = NULL;
    p.sh = &sh;
    run(s, &p);
    sh_copy(&sh, s + len);
    sh.out[sh.len] = '\0';
    /* @ERROR where @NPV or @LOOKUP need a range: the whole formula is lost */
    if (sh.lost && formula_check(sh.out, &msg, &pos) < 0)
        strcpy(sh.out, "@ERROR");
    return sh.out;
}

char *formula_shift(const char *s, int axis, int at, int n)
{
    return formula_shift_on(s, sheet_cur, axis, at, n);
}

char *formula_shift_on(const char *s, int sheet, int axis, int at, int n)
{
    return rewrite(s, axis, sheet, at, n, 0, 0, 0);
}

char *formula_move(const char *s, int dr, int dc)
{
    return rewrite(s, 'R', 0, 0, 0, 1, dr, dc);
}
