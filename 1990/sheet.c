/*
 * sheet.c - cell storage, entry classification, recalculation, display.
 */
#define _POSIX_C_SOURCE 200809L

#include "sheet.h"
#include "formula.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The workbook: sheet A always exists; the others are allocated as they
 * are made. The code below works on "cells", the current sheet. */
typedef struct cell grid[SHEET_ROWS][SHEET_COLS];
static grid sheet0;
static grid *book[SHEET_MAX] = { &sheet0 };
int sheet_count = 1;
int sheet_cur;
#define cells (*book[sheet_cur])

/* Every cell of the workbook has a number: sheet, then row, then column. */
#define NCELLS (SHEET_ROWS * SHEET_COLS)
#define IDX(s, r, c) ((s) * NCELLS + (r) * SHEET_COLS + (c))
#define CELL_AT(x) (&(*book[(x) / NCELLS])[(x) % NCELLS / SHEET_COLS][(x) % SHEET_COLS])

static void graph_free(void);

int sheet_order = 'C';
int sheet_prec = 'L';
int sheet_colw = 9;
int sheet_gfmt = 'G';
int sheet_dirty;

/* ---- coordinates ----------------------------------------------------- */

const char *col_name(int col, char *out)
{
    if (col < 26) {
        out[0] = (char)('A' + col);
        out[1] = '\0';
    } else {
        out[0] = (char)('A' + col / 26 - 1);
        out[1] = (char)('A' + col % 26);
        out[2] = '\0';
    }
    return out;
}

int parse_coord(const char *s, int *row, int *col)
{
    int c = 0, r = 0, letters = 0, digits = 0;

    while (*s == ' ')
        s++;
    while (isalpha((unsigned char)*s) && letters < 3) {
        c = c * 26 + (toupper((unsigned char)*s) - 'A' + 1);
        s++;
        letters++;
    }
    while (isdigit((unsigned char)*s) && digits < 4) {
        r = r * 10 + (*s - '0');
        s++;
        digits++;
    }
    while (*s == ' ')
        s++;
    if (*s != '\0' || letters == 0 || digits == 0)
        return -1;
    if (c < 1 || c > SHEET_COLS || r < 1 || r > SHEET_ROWS)
        return -1;
    *col = c - 1;
    *row = r - 1;
    return 0;
}

/* ---- cells ----------------------------------------------------------- */

const struct cell *sheet_cell(int row, int col)
{
    return &cells[row][col];
}

/* ---- sheets ---------------------------------------------------------- */

const char *sheet_name(int s)
{
    static char names[SHEET_MAX][3];

    if (s < 0 || s >= SHEET_MAX)
        return "?:";
    names[s][0] = (char)('A' + s);
    names[s][1] = ':';
    return names[s];
}

const struct cell *sheet_cell_on(int s, int row, int col)
{
    if (s < 0 || s >= sheet_count)
        return NULL;
    return &(*book[s])[row][col];
}

int sheet_select(int s)
{
    if (s < 0 || s >= sheet_count)
        return -1;
    sheet_cur = s;
    return 0;
}

static void free_grid(grid *g)
{
    int r, c;

    for (r = 0; r < SHEET_ROWS; r++)
        for (c = 0; c < SHEET_COLS; c++)
            free((*g)[r][c].text);
    if (g == &sheet0)
        memset(&sheet0, 0, sizeof sheet0);
    else
        free(g);
}

int sheet_ensure(int s)
{
    if (s < 0 || s >= SHEET_MAX)
        return -1;
    while (sheet_count <= s) {
        if ((book[sheet_count] = calloc(1, sizeof(grid))) == NULL)
            return -1;
        graph_free();           /* the new sheet has no lists yet */
        sheet_count++;
        sheet_dirty = 1;
    }
    return 0;
}

int sheet_is_value_start(int ch)
{
    return ch != '\0' && (isdigit(ch) || strchr("+-.(@#$", ch) != NULL);
}

int sheet_valid_format(int f)
{
    return f != '\0' && strchr(FORMATS, f) != NULL;
}

void sheet_set_format(int row, int col, int fmt)
{
    cells[row][col].fmt = (char)(sheet_valid_format(fmt) ? fmt : 0);
    sheet_dirty = 1;
}

/* ---- the dependency graph ------------------------------------------- */

/*
 * Minimal recalculation, as Excel made it: the workbook keeps, for every
 * cell, the list of formulas that read it (its dependents). The lists are
 * built by a full recalculation in natural order and then kept up to date
 * one cell at a time as cells change, and every changed cell is noted as
 * a seed. The next recalculation computes only the seeds and what they
 * reach (see recalc_natural).
 *
 * Anything that moves cells (/I, /D, /WI, /WD, loading) or changes how
 * every formula reads (/GO, /GP, /GI) drops the graph, and the next
 * recalculation is a full one that builds it again.
 */
struct deps {
    int *v;                 /* the formulas that read this cell, by number */
    int n, cap;             /* a formula is listed once per time it reads it */
};
static struct deps *dep[SHEET_MAX];     /* NCELLS lists per sheet */
static int graph_ok;        /* dep[] matches every formula in the workbook */
static int *seed;           /* cells changed since the last recalculation,
                               as 2 * number + 1 if a formula kept its value */
static size_t nseed, seedcap;

int sheet_formulas;
int sheet_evaluated;

/* The same value, to the bit: a dependent of a cell whose value is
 * identical would compute what it already holds. */
static int identical(struct val a, struct val b)
{
    return a.kind == b.kind
        && (a.kind != VAL_NUM || memcmp(&a.num, &b.num, sizeof a.num) == 0);
}

static void graph_free(void)
{
    int s, i;

    for (s = 0; s < SHEET_MAX; s++) {
        if (dep[s] == NULL)
            continue;
        for (i = 0; i < NCELLS; i++)
            free(dep[s][i].v);
        free(dep[s]);
        dep[s] = NULL;
    }
    graph_ok = 0;
    nseed = 0;
}

/* The number of a cell given by its address, or -1. */
static int index_of(const struct cell *p)
{
    int s;

    for (s = 0; s < sheet_count; s++)
        if (p >= &(*book[s])[0][0] && p < &(*book[s])[0][0] + NCELLS)
            return s * NCELLS + (int)(p - &(*book[s])[0][0]);
    return -1;
}

struct link {
    int x;                  /* the formula */
    int add;                /* 1: list it as a dependent, 0: unlist it */
    int fail;
};

static void link_ref(int s, int r, int c, void *ctx)
{
    struct link *l = ctx;
    struct deps *d;
    int i, *nv, ncap;

    if (s < 0 || s >= sheet_count || dep[s] == NULL) {
        l->fail = 1;
        return;
    }
    d = &dep[s][r * SHEET_COLS + c];
    if (!l->add) {
        for (i = 0; i < d->n; i++)
            if (d->v[i] == l->x) {
                d->v[i] = d->v[--d->n];
                return;
            }
        l->fail = 1;        /* not there: the graph is wrong, rebuild it */
        return;
    }
    if (d->n == d->cap) {
        ncap = d->cap ? d->cap * 2 : 4;
        if ((nv = realloc(d->v, (size_t)ncap * sizeof *nv)) == NULL) {
            l->fail = 1;
            return;
        }
        d->v = nv;
        d->cap = ncap;
    }
    d->v[d->n++] = l->x;
}

/* List (add) or unlist (!add) formula x among the dependents of every
 * cell it reads. Anything that goes wrong drops the graph. */
static void graph_link(int x, int add)
{
    struct link l = { x, add, 0 };
    int cur = sheet_cur;
    const struct cell *cl;

    if (!graph_ok)
        return;
    if (x < 0) {
        graph_free();
        return;
    }
    cl = CELL_AT(x);
    if (cl->type != CELL_VALUE)
        return;
    sheet_cur = x / NCELLS;     /* references without a sheet read its own */
    formula_refs(cl->text, link_ref, &l);
    sheet_cur = cur;
    if (l.fail)
        graph_free();
}

/* Note that cell x has changed. kept: it was a formula and still is, and
 * holds its old value, so the recalc can tell whether it really changed. */
static void touch(int x, int kept)
{
    int *ns;
    size_t ncap;

    if (!graph_ok)
        return;
    if (nseed == seedcap) {
        ncap = seedcap ? seedcap * 2 : 64;
        if ((ns = realloc(seed, ncap * sizeof *ns)) == NULL) {
            graph_free();
            return;
        }
        seed = ns;
        seedcap = ncap;
    }
    seed[nseed++] = 2 * x + kept;
}

/* Build the graph from scratch. Returns 0, or -1 if out of memory. */
static int graph_build(void)
{
    int s, r, c;

    graph_free();
    for (s = 0; s < sheet_count; s++)
        if ((dep[s] = calloc(NCELLS, sizeof *dep[s])) == NULL) {
            graph_free();
            return -1;
        }
    graph_ok = 1;
    sheet_formulas = 0;
    for (s = 0; s < sheet_count; s++)
        for (r = 0; r < SHEET_ROWS; r++)
            for (c = 0; c < SHEET_COLS; c++)
                if ((*book[s])[r][c].type == CELL_VALUE) {
                    sheet_formulas++;
                    graph_link(IDX(s, r, c), 1);
                }
    return graph_ok ? 0 : -1;
}

/* Replace contents; the cell keeps its format, as in VisiCalc. The graph
 * follows: the old formula's references go, the new one's come, and the
 * cell is a seed for the next recalculation. A formula replacing a formula
 * keeps the old value until then, to compare with. */
static void set_cell(struct cell *c, enum cell_type type, char *text)
{
    int x = index_of(c);
    int kept = graph_ok && x >= 0 && c->type == CELL_VALUE && type == CELL_VALUE;
    struct val old = c->v;

    graph_link(x, 0);
    if (c->type == CELL_VALUE)
        sheet_formulas--;
    free(c->text);
    c->type = type;
    c->text = text;
    c->v.kind = VAL_NUM;
    c->v.num = 0;
    if (type == CELL_VALUE)
        sheet_formulas++;
    if (kept)
        c->v = old;
    graph_link(x, 1);
    touch(x, kept && graph_ok);
    sheet_dirty = 1;
}

int sheet_enter(int row, int col, const char *input, const char **msg, int *pos)
{
    char *text;
    size_t i;
    struct val old;

    if (input[0] == '"' || !sheet_is_value_start((unsigned char)input[0])) {
        text = strdup(input[0] == '"' ? input + 1 : input);
        if (text == NULL) {
            *msg = "out of memory";
            *pos = 0;
            return -1;
        }
        set_cell(&cells[row][col], CELL_LABEL, text);
        return 0;
    }

    text = strdup(input);
    if (text == NULL) {
        *msg = "out of memory";
        *pos = 0;
        return -1;
    }
    for (i = 0; text[i]; i++)
        text[i] = (char)toupper((unsigned char)text[i]);
    if (formula_check(text, msg, pos) < 0) {
        free(text);
        return -1;
    }
    old = cells[row][col].v;
    set_cell(&cells[row][col], CELL_VALUE, text);
    cells[row][col].v = formula_eval(text);
    if (!identical(old, cells[row][col].v))     /* shown at once, so */
        touch(index_of(&cells[row][col]), 0);   /* compare here */
    return 0;
}

void sheet_blank(int row, int col)
{
    set_cell(&cells[row][col], CELL_EMPTY, NULL);
    cells[row][col].fmt = 0;
}

/* Back to a fresh workbook of one sheet, including global settings. */
void sheet_clear(void)
{
    int s;

    graph_free();
    for (s = 0; s < sheet_count; s++)
        free_grid(book[s]);
    book[0] = &sheet0;
    sheet_count = 1;
    sheet_cur = 0;
    sheet_order = 'C';
    sheet_prec = 'L';
    sheet_iter = 1;
    memset(&sheet_tbl, 0, sizeof sheet_tbl);
    sheet_colw = 9;
    sheet_gfmt = 'G';
    sheet_formulas = 0;
    sheet_dirty = 1;
}

/* ---- copying (/R) ----------------------------------------------------- */

int sheet_copy(int r1, int c1, int r2, int c2,
               int tr1, int tc1, int tr2, int tc2, const char **msg)
{
    return sheet_copy_to(r1, c1, r2, c2, sheet_cur, sheet_cur,
                         tr1, tc1, tr2, tc2, msg);
}

int sheet_copy_to(int r1, int c1, int r2, int c2, int ts1, int ts2,
                  int tr1, int tc1, int tr2, int tc2, const char **msg)
{
    int h = r2 - r1 + 1, w = c2 - c1 + 1, n = h * w;
    int nr = (tr2 - tr1) / h + 1, nc = (tc2 - tc1) / w + 1;
    int i, j, k, cr, cc, t, written = 0;
    struct cell *src;

    if (nr < 1) nr = 1;
    if (nc < 1) nc = 1;
    if (tr1 + nr * h > SHEET_ROWS || tc1 + nc * w > SHEET_COLS) {
        *msg = "the copy would run off the sheet";
        return -1;
    }
    if (ts1 > ts2) { t = ts1; ts1 = ts2; ts2 = t; }
    if (ts1 < 0 || ts2 >= sheet_count) {
        *msg = "no such sheet";
        return -1;
    }
    /* take the source first: the target may overlap it */
    src = calloc((size_t)n, sizeof *src);
    if (src == NULL) {
        *msg = "out of memory";
        return -1;
    }
    for (i = 0; i < h; i++)
        for (j = 0; j < w; j++) {
            src[i * w + j] = cells[r1 + i][c1 + j];
            if (src[i * w + j].text)
                src[i * w + j].text = strdup(src[i * w + j].text);
        }
    /* on another sheet the formula is the same text: a reference without
     * a sheet then reads that sheet, one with a sheet still reads its own */
    for (t = ts1; t <= ts2; t++)
    for (cr = 0; cr < nr; cr++)
        for (cc = 0; cc < nc; cc++)
            for (k = 0; k < n; k++) {
                const struct cell *s = &src[k];
                int r = tr1 + cr * h + k / w, c = tc1 + cc * w + k % w;
                struct cell *d = &(*book[t])[r][c];
                char *text = NULL;

                if (s->type == CELL_VALUE)
                    text = formula_move(s->text, r - (r1 + k / w), c - (c1 + k % w));
                else if (s->type == CELL_LABEL)
                    text = strdup(s->text);
                if (s->type != CELL_EMPTY && text == NULL)
                    continue;       /* out of memory: leave the cell */
                set_cell(d, s->type, text);
                d->fmt = s->fmt;
                written++;
            }
    for (k = 0; k < n; k++)
        free(src[k].text);
    free(src);
    return written;
}

/* ---- inserting and deleting rows and columns ------------------------- */

static int is_row(int axis) { return axis == 'R'; }

/* Is row or column i free of contents? */
static int line_empty(int axis, int i)
{
    int k, n = is_row(axis) ? SHEET_COLS : SHEET_ROWS;

    for (k = 0; k < n; k++)
        if ((is_row(axis) ? cells[i][k] : cells[k][i]).type != CELL_EMPTY)
            return 0;
    return 1;
}

/* Rewrite every formula on every sheet for a change to sheet `sheet`
 * (rows or columns), or to the sheets themselves (axis 'S'), all or
 * nothing: if memory runs out, no formula is touched. */
static int shift_formulas(int sheet, int axis, int at, int n)
{
    char **shifted = calloc((size_t)sheet_count * NCELLS, sizeof *shifted);
    int s, r, c, ok = shifted != NULL, cur = sheet_cur;
    struct cell *cl;
    char **out;

    graph_free();               /* cells move: the next recalc is a full one */
    for (s = 0; ok && s < sheet_count; s++) {
        sheet_cur = s;          /* the sheet references without one read */
        for (r = 0; ok && r < SHEET_ROWS; r++)
            for (c = 0; ok && c < SHEET_COLS; c++) {
                cl = &cells[r][c];
                out = &shifted[(size_t)s * NCELLS + r * SHEET_COLS + c];
                if (cl->type == CELL_VALUE
                    && (*out = formula_shift_on(cl->text, sheet, axis, at, n)) == NULL)
                    ok = 0;
            }
    }
    sheet_cur = cur;
    if (shifted == NULL)
        return -1;
    for (s = 0; s < sheet_count; s++)
        for (r = 0; r < SHEET_ROWS; r++)
            for (c = 0; c < SHEET_COLS; c++) {
                out = &shifted[(size_t)s * NCELLS + r * SHEET_COLS + c];
                cl = &(*book[s])[r][c];
                if (*out == NULL)
                    continue;
                if (ok) {
                    free(cl->text);
                    cl->text = *out;
                } else {
                    free(*out);
                }
            }
    free(shifted);
    return ok ? 0 : -1;
}

int sheet_insert(int axis, int at, const char **msg)
{
    int r;

    if (!line_empty(axis, is_row(axis) ? SHEET_ROWS - 1 : SHEET_COLS - 1)) {
        *msg = is_row(axis) ? "the last row (254) is not empty"
                            : "the last column (BK) is not empty";
        return -1;
    }
    if (shift_formulas(sheet_cur, axis, at, 1) < 0) {
        *msg = "out of memory";
        return -1;
    }
    if (is_row(axis)) {
        memmove(&cells[at + 1], &cells[at],
                (size_t)(SHEET_ROWS - 1 - at) * sizeof cells[0]);
        memset(&cells[at], 0, sizeof cells[0]);
    } else {
        for (r = 0; r < SHEET_ROWS; r++) {
            memmove(&cells[r][at + 1], &cells[r][at],
                    (size_t)(SHEET_COLS - 1 - at) * sizeof cells[r][0]);
            memset(&cells[r][at], 0, sizeof cells[r][0]);
        }
    }
    sheet_dirty = 1;
    return 0;
}

int sheet_delete(int axis, int at, const char **msg)
{
    int r, c;

    if (shift_formulas(sheet_cur, axis, at, -1) < 0) {
        *msg = "out of memory";
        return -1;
    }
    if (is_row(axis)) {
        for (c = 0; c < SHEET_COLS; c++)
            free(cells[at][c].text);
        memmove(&cells[at], &cells[at + 1],
                (size_t)(SHEET_ROWS - 1 - at) * sizeof cells[0]);
        memset(&cells[SHEET_ROWS - 1], 0, sizeof cells[0]);
    } else {
        for (r = 0; r < SHEET_ROWS; r++) {
            free(cells[r][at].text);
            memmove(&cells[r][at], &cells[r][at + 1],
                    (size_t)(SHEET_COLS - 1 - at) * sizeof cells[r][0]);
            memset(&cells[r][SHEET_COLS - 1], 0, sizeof cells[r][0]);
        }
    }
    sheet_dirty = 1;
    return 0;
}

/* ---- inserting and deleting sheets ----------------------------------- */

int sheet_insert_sheet(int at, const char **msg)
{
    grid *g;

    if (sheet_count >= SHEET_MAX) {
        *msg = "the workbook already has 26 sheets";
        return -1;
    }
    if (at < 0 || at > sheet_count) {
        *msg = "no such sheet";
        return -1;
    }
    if ((g = calloc(1, sizeof *g)) == NULL || shift_formulas(0, 'S', at, 1) < 0) {
        free(g);
        *msg = "out of memory";
        return -1;
    }
    memmove(&book[at + 1], &book[at], (size_t)(sheet_count - at) * sizeof book[0]);
    book[at] = g;
    sheet_count++;
    sheet_cur = at;
    if (sheet_tbl.kind && sheet_tbl.sheet >= at)
        sheet_tbl.sheet++;
    sheet_dirty = 1;
    return 0;
}

int sheet_delete_sheet(int at, const char **msg)
{
    if (sheet_count == 1) {
        *msg = "the only sheet can't be deleted";
        return -1;
    }
    if (at < 0 || at >= sheet_count) {
        *msg = "no such sheet";
        return -1;
    }
    if (shift_formulas(0, 'S', at, -1) < 0) {
        *msg = "out of memory";
        return -1;
    }
    free_grid(book[at]);        /* sheet0 is only emptied, for sheet_clear */
    memmove(&book[at], &book[at + 1], (size_t)(sheet_count - 1 - at) * sizeof book[0]);
    book[--sheet_count] = NULL;
    if (sheet_cur > at || sheet_cur >= sheet_count)
        sheet_cur--;
    if (sheet_tbl.kind && sheet_tbl.sheet == at)
        memset(&sheet_tbl, 0, sizeof sheet_tbl);
    else if (sheet_tbl.kind && sheet_tbl.sheet > at)
        sheet_tbl.sheet--;
    sheet_dirty = 1;
    return 0;
}

/* ---- recalculation -------------------------------------------------- */

int sheet_iter = 1;
struct table_spec sheet_tbl;
int sheet_settled = 1;
int sheet_passes = 1;

/* Equal, or as near as makes no difference to an iteration. */
static int same_val(struct val a, struct val b)
{
    if (a.kind != b.kind)
        return 0;
    if (a.kind != VAL_NUM || a.num == b.num)
        return 1;
    return fabs(a.num - b.num) <= 1e-12 * fmax(fabs(a.num), fabs(b.num));
}

/* Recompute one formula; returns 1 if its value changed. */
static int eval_cell(int r, int c)
{
    struct val old;

    if (cells[r][c].type != CELL_VALUE)
        return 0;
    old = cells[r][c].v;
    cells[r][c].v = formula_eval(cells[r][c].text);
    return !same_val(old, cells[r][c].v);
}

/* Recompute one formula by its index. */
static int eval_at(int x)
{
    sheet_cur = x / NCELLS;
    return eval_cell(x % NCELLS / SHEET_COLS, x % SHEET_COLS);
}

/* ---- natural order --------------------------------------------------- */

int sheet_circular;

/* Cycle cells are repeated in the order of the full recalculation:
 * sheet, then column, then row. */
static int column_order(const void *pa, const void *pb)
{
    int a = *(const int *)pa, b = *(const int *)pb;
    int ka = a / NCELLS * NCELLS + a % SHEET_COLS * SHEET_ROWS + a % NCELLS / SHEET_COLS;
    int kb = b / NCELLS * NCELLS + b % SHEET_COLS * SHEET_ROWS + b % NCELLS / SHEET_COLS;

    return (ka > kb) - (ka < kb);
}

/*
 * Lotus 1-2-3 style: every formula is computed after the formulas it reads,
 * whichever sheet they are on. Kahn's algorithm, so a long chain can't
 * overflow the stack: start with formulas that read no other formula, and
 * release each dependent once all its precedents are done. Whatever is
 * left is on (or downstream of) a cycle: compute it in column order and
 * raise the CIRC flag.
 *
 * full: every formula. Otherwise only the seeds and what they reach in
 * the graph, and of those only what needs it: a formula is computed when
 * it is a seed or a formula it reads came out different. A chain whose
 * value doesn't change stops there (an "early cutoff").
 * Returns -1 if out of memory (the caller falls back to a full sweep).
 */
static int recalc_natural(int full)
{
    int total = sheet_count * NCELLS;
    unsigned char *in = calloc((size_t)total, 1);       /* in the set */
    unsigned char *stale = calloc((size_t)total, 1);    /* 2 seed, 1 compute */
    unsigned char *done = calloc((size_t)total, 1);
    int *indeg = calloc((size_t)total, sizeof *indeg);
    int *list = malloc((size_t)total * sizeof *list);
    int *queue = malloc((size_t)total * sizeof *queue);
    int *left = queue;      /* reused once the queue is spent */
    int s, r, c, x, w, n = 0, head = 0, tail = 0, m, pass, changed, prop, rc = -1;
    size_t i;
    const struct deps *d;
    struct cell *cl;
    struct val old;

    if (!in || !stale || !done || !indeg || !list || !queue)
        goto out;
    sheet_evaluated = 0;

    /* 1. the set: every formula, or the seeds and all they reach */
    if (full) {
        for (s = 0; s < sheet_count; s++)
            for (c = 0; c < SHEET_COLS; c++)
                for (r = 0; r < SHEET_ROWS; r++)
                    if ((*book[s])[r][c].type == CELL_VALUE) {
                        x = IDX(s, r, c);
                        in[x] = stale[x] = 1;
                        list[n++] = x;
                    }
    } else {
        for (i = 0; i < nseed; i++) {
            x = seed[i] / 2;
            if (!in[x])
                list[n++] = x;
            in[x] = 1;
            if (stale[x] < 2)   /* kept its value: 1, compare; else 2 */
                stale[x] = seed[i] % 2 ? 1 : 2;
        }
        for (r = 0; r < n; r++) {
            d = &dep[list[r] / NCELLS][list[r] % NCELLS];
            for (c = 0; c < d->n; c++)
                if (!in[d->v[c]]) {
                    in[d->v[c]] = 1;
                    list[n++] = d->v[c];
                }
        }
    }

    /* 2. how many formulas in the set each one waits for */
    for (r = 0; r < n; r++)
        if (CELL_AT(list[r])->type == CELL_VALUE) {
            d = &dep[list[r] / NCELLS][list[r] % NCELLS];
            for (c = 0; c < d->n; c++)
                indeg[d->v[c]]++;
        }

    /* 3. evaluate in dependency order */
    for (r = 0; r < n; r++)
        if (indeg[list[r]] == 0)
            queue[tail++] = list[r];
    while (head < tail) {
        x = queue[head++];
        cl = CELL_AT(x);
        done[x] = 1;
        prop = stale[x] == 2;   /* changed for sure: its readers recompute */
        if (cl->type == CELL_VALUE && stale[x]) {
            sheet_cur = x / NCELLS;
            old = cl->v;
            cl->v = formula_eval(cl->text);
            sheet_evaluated++;
            prop |= !identical(old, cl->v);
        }
        d = &dep[x / NCELLS][x % NCELLS];
        for (c = 0; c < d->n; c++) {
            w = d->v[c];
            if (prop && !stale[w])
                stale[w] = 1;
            if (cl->type == CELL_VALUE && --indeg[w] == 0)
                queue[tail++] = w;
        }
    }

    /* 4. cycles: what's left is repeated, VisiCalc style, in column
     *    order, up to sheet_iter passes or until a pass changes nothing */
    m = 0;
    for (r = 0; r < n; r++)
        if (CELL_AT(list[r])->type == CELL_VALUE && !done[list[r]])
            left[m++] = list[r];
    if (!full)
        qsort(left, (size_t)m, sizeof *left, column_order);
    sheet_circular = m > 0;
    sheet_settled = !sheet_circular;
    sheet_passes = 1;
    for (pass = 1; pass <= sheet_iter && m > 0; pass++) {
        changed = 0;
        for (x = 0; x < m; x++)
            changed |= eval_at(left[x]);
        sheet_evaluated += m;
        sheet_passes = pass;
        if (!changed) {
            sheet_settled = 1;
            break;
        }
    }
    nseed = 0;
    rc = 0;

out:
    free(in);
    free(stale);
    free(done);
    free(indeg);
    free(list);
    free(queue);
    return rc;
}

/* One VisiCalc sweep, sheet by sheet; returns 1 if any value changed. */
static int sweep(void)
{
    int s, r, c, changed = 0;

    for (s = 0; s < sheet_count; s++) {
        sheet_cur = s;
        if (sheet_order == 'R') {
            for (r = 0; r < SHEET_ROWS; r++)
                for (c = 0; c < SHEET_COLS; c++)
                    changed |= eval_cell(r, c);
        } else {
            for (c = 0; c < SHEET_COLS; c++)
                for (r = 0; r < SHEET_ROWS; r++)
                    changed |= eval_cell(r, c);
        }
    }
    return changed;
}

/* What the graph and the values were last computed under: a change to
 * any of these means everything must be computed afresh. */
static int last_order, last_prec, last_iter, last_circ = 1;

static void recalc(int full)
{
    int pass, s, r, c, cur = sheet_cur;

    if (sheet_order == 'N') {
        if (!graph_ok || last_order != 'N' || last_prec != sheet_prec
            || last_iter != sheet_iter || last_circ)
            full = 1;
        if (!full || graph_build() == 0) {
            if (recalc_natural(full) == 0)
                goto done;
        }
        graph_free();           /* out of memory: sweep instead */
    } else
        graph_free();           /* row and column order keep no graph */

    /* Row and column order can't see a cycle. With iteration, though, a
     * sheet still moving after every pass is most likely circular. */
    sheet_formulas = 0;
    for (s = 0; s < sheet_count; s++)
        for (r = 0; r < SHEET_ROWS; r++)
            for (c = 0; c < SHEET_COLS; c++)
                sheet_formulas += (*book[s])[r][c].type == CELL_VALUE;
    sheet_settled = 0;
    for (pass = 1; pass <= sheet_iter; pass++) {
        sheet_passes = pass;
        if (!sweep()) {
            sheet_settled = 1;
            break;
        }
    }
    sheet_evaluated = sheet_formulas * sheet_passes;
    sheet_circular = sheet_iter > 1 && !sheet_settled;
done:
    sheet_cur = cur;
    last_order = sheet_order;
    last_prec = sheet_prec;
    last_iter = sheet_iter;
    last_circ = sheet_circular;
}

void sheet_recalc(void)
{
    recalc(0);
}

void sheet_recalc_all(void)
{
    recalc(1);
}

/* ---- what-if tables ------------------------------------------------ */

int sheet_parse_range(const char *s, int *r1, int *c1, int *r2, int *c2)
{
    char a[16], b[16];
    size_t n = strcspn(s, ".:");
    const char *rest = s + n;
    int t;

    if (n >= sizeof a)
        return -1;
    memcpy(a, s, n);
    a[n] = '\0';
    if (*rest == '\0') {
        if (parse_coord(a, r1, c1) != 0)
            return -1;
        *r2 = *r1;
        *c2 = *c1;
        return 0;
    }
    if (*rest == ':')
        rest++;
    else
        for (t = 0; t < 3 && *rest == '.'; t++)
            rest++;
    if (strlen(rest) >= sizeof b)
        return -1;
    snprintf(b, sizeof b, "%s", rest);
    if (parse_coord(a, r1, c1) != 0 || parse_coord(b, r2, c2) != 0)
        return -1;
    if (*r1 > *r2) { t = *r1; *r1 = *r2; *r2 = t; }
    if (*c1 > *c2) { t = *c1; *c1 = *c2; *c2 = t; }
    return 0;
}

/* One corner of an area: [sheet ':'] cell. The sheet is left alone if
 * none is written. Returns the rest of s, or NULL. */
static const char *area_corner(const char *s, int *sh, int *r, int *c)
{
    char b[8];
    size_t n = 0;

    while (*s == ' ')
        s++;
    if (isalpha((unsigned char)s[0]) && s[1] == ':') {
        *sh = toupper((unsigned char)s[0]) - 'A';
        s += 2;
    }
    while (isalnum((unsigned char)*s) && n + 1 < sizeof b)
        b[n++] = *s++;
    b[n] = '\0';
    while (*s == ' ')
        s++;
    return parse_coord(b, r, c) == 0 ? s : NULL;
}

int sheet_parse_area(const char *s, int *s1, int *r1, int *c1,
                     int *s2, int *r2, int *c2)
{
    int t;

    *s1 = sheet_cur;
    if ((s = area_corner(s, s1, r1, c1)) == NULL)
        return -1;
    *s2 = *s1;
    *r2 = *r1;
    *c2 = *c1;
    if (*s != '\0') {
        if (*s == ':')
            s++;
        else if (*s == '.')
            for (t = 0; t < 3 && *s == '.'; t++)
                s++;
        else
            return -1;
        if ((s = area_corner(s, s2, r2, c2)) == NULL || *s != '\0')
            return -1;
    }
    if (*s1 > *s2) { t = *s1; *s1 = *s2; *s2 = t; }
    if (*r1 > *r2) { t = *r1; *r1 = *r2; *r2 = t; }
    if (*c1 > *c2) { t = *c1; *c1 = *c2; *c2 = t; }
    return *s2 < sheet_count ? 0 : -1;
}

/* Store v in a cell as a constant, keeping its format. The text is
 * written so that it reads back as exactly the same number. */
static int put_val(int r, int c, struct val v)
{
    char buf[40], *text;
    int d;

    if (v.kind == VAL_NA)
        snprintf(buf, sizeof buf, "@NA");
    else if (v.kind == VAL_ERR)
        snprintf(buf, sizeof buf, "@ERROR");
    else
        for (d = 15; d <= 17; d++) {
            snprintf(buf, sizeof buf, "%.*G", d, v.num == 0 ? 0.0 : v.num);
            if (strtod(buf, NULL) == v.num)
                break;
        }
    if ((text = strdup(buf)) == NULL)
        return -1;
    set_cell(&cells[r][c], CELL_VALUE, text);
    cells[r][c].v = v;
    touch(index_of(&cells[r][c]), 0);   /* a new value: its readers follow */
    return 0;
}

static int inside(int r, int c, int r1, int c1, int r2, int c2)
{
    return r >= r1 && r <= r2 && c >= c1 && c <= c2;
}

/* A table input: the cell's original contents, put back afterwards. */
struct input {
    int r, c;
    struct cell saved;
};

static int input_take(struct input *in, int r, int c, const char **msg)
{
    in->r = r;
    in->c = c;
    in->saved = cells[r][c];
    if (in->saved.type == CELL_LABEL) {
        *msg = "an input cell holds a label";
        return -1;
    }
    /* own a copy of the text: put_val() frees the cell's */
    if (in->saved.text && (in->saved.text = strdup(in->saved.text)) == NULL) {
        *msg = "out of memory";
        return -1;
    }
    return 0;
}

static void input_restore(struct input *in)
{
    struct cell *cl = &cells[in->r][in->c];

    set_cell(cl, in->saved.type, in->saved.text);
    cl->v = in->saved.v;
    touch(index_of(cl), 0);
}

/* A number to feed an input, or not (blank, label, NA, ERROR). */
static int table_number(int r, int c, double *x)
{
    const struct cell *cl = &cells[r][c];

    if (cl->type != CELL_VALUE || cl->v.kind != VAL_NUM)
        return 0;
    *x = cl->v.num;
    return 1;
}

int sheet_table(int r1, int c1, int r2, int c2,
                int in1r, int in1c, int in2r, int in2c, const char **msg)
{
    int two = in2r >= 0, nr = r2 - r1, nc = c2 - c1, i, j, rc = -1, count = 0;
    double *down = NULL, *across = NULL;
    unsigned char *okd = NULL, *oka = NULL;
    struct val *res = NULL, v;
    struct input in1, in2;
    int have1 = 0, have2 = 0;

    if (nr < 1 || nc < 1) {
        *msg = "the table needs at least two rows and two columns";
        return -1;
    }
    if (inside(in1r, in1c, r1, c1, r2, c2) || (two && inside(in2r, in2c, r1, c1, r2, c2))) {
        *msg = "an input cell is inside the table";
        return -1;
    }
    if (two && in1r == in2r && in1c == in2c) {
        *msg = "the two input cells are the same";
        return -1;
    }

    down = malloc((size_t)nr * sizeof *down);
    okd = malloc((size_t)nr);
    across = malloc((size_t)nc * sizeof *across);
    oka = malloc((size_t)nc);
    res = malloc((size_t)nr * (size_t)nc * sizeof *res);
    if (!down || !okd || !across || !oka || !res) {
        *msg = "out of memory";
        goto out;
    }

    /* the input values, read before anything changes */
    for (i = 0; i < nr; i++)
        okd[i] = (unsigned char)table_number(r1 + 1 + i, c1, &down[i]);
    for (j = 0; j < nc; j++)
        oka[j] = (unsigned char)(two ? table_number(r1, c1 + 1 + j, &across[j]) : 1);

    if (input_take(&in1, in1r, in1c, msg) < 0)
        goto out;
    have1 = 1;
    if (two) {
        if (input_take(&in2, in2r, in2c, msg) < 0)
            goto out;
        have2 = 1;
    }

    /* one full recalculation per case: per row with one input (every
     * formula in the top row is read from it), per cell with two */
    for (i = 0; i < nr; i++) {
        if (!okd[i])
            continue;
        if (put_val(in1r, in1c, (struct val){ VAL_NUM, down[i] }) < 0)
            goto oom;
        if (!two) {
            sheet_recalc();
            for (j = 0; j < nc; j++) {
                const struct cell *f = &cells[r1][c1 + 1 + j];
                res[i * nc + j] = f->type == CELL_VALUE ? f->v
                                                        : (struct val){ VAL_NUM, 0 };
            }
            count += nc;
            continue;
        }
        for (j = 0; j < nc; j++) {
            if (!oka[j])
                continue;
            if (put_val(in2r, in2c, (struct val){ VAL_NUM, across[j] }) < 0)
                goto oom;
            sheet_recalc();
            v = cells[r1][c1].type == CELL_VALUE ? cells[r1][c1].v
                                                 : (struct val){ VAL_NUM, 0 };
            res[i * nc + j] = v;
            count++;
        }
    }

    /* put the inputs back, then write the results */
    if (have2) { input_restore(&in2); have2 = 0; }
    input_restore(&in1);
    have1 = 0;
    for (i = 0; i < nr; i++)
        for (j = 0; j < nc; j++) {
            if (okd[i] && oka[j]) {
                if (put_val(r1 + 1 + i, c1 + 1 + j, res[i * nc + j]) < 0)
                    goto oom;
            } else {
                sheet_blank(r1 + 1 + i, c1 + 1 + j);
            }
        }
    rc = count;
    goto out;

oom:
    *msg = "out of memory";
out:
    if (have2) input_restore(&in2);
    if (have1) input_restore(&in1);
    sheet_recalc();
    sheet_dirty = 1;
    free(down);
    free(okd);
    free(across);
    free(oka);
    free(res);
    return rc;
}

/* ---- display --------------------------------------------------------- */

/* Strip trailing zeros (and a trailing '.') from a fixed-point string. */
static void trim_zeros(char *s)
{
    char *e;

    if (strchr(s, '.') == NULL)
        return;
    e = s + strlen(s) - 1;
    while (*e == '0')
        *e-- = '\0';
    if (*e == '.')
        *e = '\0';
}

/* "1.50000e+07" -> "1.5e7" */
static void tidy_exponent(char *s)
{
    char mant[64], *e = strchr(s, 'e');
    int ex;

    if (e == NULL)
        return;
    ex = atoi(e + 1);
    *e = '\0';
    snprintf(mant, sizeof mant, "%s", s);
    trim_zeros(mant);
    sprintf(s, "%se%d", mant, ex);
}

void format_number(double v, int width, char *out, size_t size)
{
    char b[96];
    int d;

    if (v == 0)
        v = 0;                  /* no "-0" */
    if (width < 1) {
        out[0] = '\0';
        return;
    }

    /* fixed point, as many decimals as fit; never round a non-zero to 0 */
    for (d = 10; d >= 0; d--) {
        snprintf(b, sizeof b, "%.*f", d, v);
        trim_zeros(b);
        if ((int)strlen(b) <= width) {
            if (v != 0 && (strcmp(b, "0") == 0 || strcmp(b, "-0") == 0))
                break;
            snprintf(out, size, "%s", b);
            return;
        }
    }

    /* scientific */
    for (d = 8; d >= 0; d--) {
        snprintf(b, sizeof b, "%.*e", d, v);
        tidy_exponent(b);
        if ((int)strlen(b) <= width) {
            snprintf(out, size, "%s", b);
            return;
        }
    }

    /* doesn't fit at all */
    if ((size_t)width >= size)
        width = (int)size - 1;
    memset(out, '>', (size_t)width);
    out[width] = '\0';
}

static void overflow(int width, char *out, size_t size)
{
    if (width < 0)
        width = 0;
    if ((size_t)width >= size)
        width = (int)size - 1;
    memset(out, '>', (size_t)width);
    out[width] = '\0';
}

static void format_value(double v, int fmt, int width, char *out, size_t size)
{
    int n;

    switch (fmt) {
    case 'I':
        n = snprintf(out, size, "%.0f", v == 0 ? 0.0 : v);
        if (strcmp(out, "-0") == 0)
            n = snprintf(out, size, "0");
        if (n > width)
            overflow(width, out, size);
        break;
    case '$':
        n = snprintf(out, size, "%.2f", v);
        if (strcmp(out, "-0.00") == 0)
            n = snprintf(out, size, "0.00");
        if (n > width)
            overflow(width, out, size);
        break;
    case '*':                   /* bar graph: one star per unit */
        n = v < 0 ? 0 : v > width ? width : (int)v;
        if ((size_t)n >= size)
            n = (int)size - 1;
        memset(out, '*', (size_t)n);
        out[n] = '\0';
        break;
    default:                    /* G, L, R */
        format_number(v, width, out, size);
        break;
    }
}

void cell_display(const struct cell *c, int width, char *out, size_t size, int *right)
{
    int fmt = c->fmt ? c->fmt : sheet_gfmt;

    *right = 0;
    switch (c->type) {
    case CELL_EMPTY:
        out[0] = '\0';
        break;
    case CELL_LABEL:
        snprintf(out, size, "%s", c->text);
        *right = fmt == 'R';
        break;
    case CELL_VALUE:
        *right = fmt != 'L' && fmt != '*';
        if (c->v.kind == VAL_ERR)
            snprintf(out, size, "ERROR");
        else if (c->v.kind == VAL_NA)
            snprintf(out, size, "NA");
        else
            format_value(c->v.num, fmt, width, out, size);
        break;
    }
}
