/*
 * test_core.c - tests for the formula engine and number formatting.
 * Run with: make check
 */
#define _POSIX_C_SOURCE 200809L

#include "formula.h"
#include "sheet.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures, total;

static void put(const char *coord, const char *text)
{
    const char *msg;
    int r, c, pos;

    if (parse_coord(coord, &r, &c) != 0 || sheet_enter(r, c, text, &msg, &pos) != 0) {
        printf("FAIL  setup %s = %s\n", coord, text);
        failures++;
    }
}

static const struct cell *at(const char *coord)
{
    int r, c;
    parse_coord(coord, &r, &c);
    return sheet_cell(r, c);
}

static void num(const char *f, double want)
{
    struct val v = formula_eval(f);
    total++;
    if (v.kind != VAL_NUM || fabs(v.num - want) > 1e-9 * (fabs(want) + 1)) {
        printf("FAIL  %-28s want %g, got %s %g\n", f, want,
               v.kind == VAL_NUM ? "" : v.kind == VAL_NA ? "NA" : "ERROR", v.num);
        failures++;
    }
}

static void kind(const char *f, enum val_kind want)
{
    struct val v = formula_eval(f);
    total++;
    if (v.kind != want) {
        printf("FAIL  %-28s want kind %d, got %d\n", f, want, v.kind);
        failures++;
    }
}

static void syntax_error(const char *f)
{
    const char *msg;
    int pos;
    total++;
    if (formula_check(f, &msg, &pos) == 0) {
        printf("FAIL  %-28s should be a syntax error\n", f);
        failures++;
    }
}

static void fmt(double v, int width, const char *want)
{
    char out[64];
    format_number(v, width, out, sizeof out);
    total++;
    if (strcmp(out, want) != 0) {
        printf("FAIL  format(%g, %d) want \"%s\", got \"%s\"\n", v, width, want, out);
        failures++;
    }
}

/* Set a cell's format (0 = leave as is) and compare what it displays. */
static void shown(const char *coord, int fmt, const char *want, int want_right)
{
    char out[64];
    int r, c, right;

    parse_coord(coord, &r, &c);
    if (fmt)
        sheet_set_format(r, c, fmt);
    cell_display(sheet_cell(r, c), 8, out, sizeof out, &right);
    total++;
    if (strcmp(out, want) != 0 || right != want_right) {
        printf("FAIL  %s /F%c shows \"%s\"%s, want \"%s\"%s\n", coord, fmt ? fmt : 'D',
               out, right ? " (right)" : "", want, want_right ? " (right)" : "");
        failures++;
    }
}

static void check(int cond, const char *what)
{
    total++;
    if (!cond) {
        printf("FAIL  %s\n", what);
        failures++;
    }
}

static void roundtrip(void)
{
    char path[] = "/tmp/kalkylark-test-XXXXXX", err[256];
    const struct cell *c;
    FILE *f;
    int fd;

    fd = mkstemp(path);
    check(fd >= 0, "mkstemp");
    if (fd < 0)
        return;
    close(fd);

    sheet_clear();
    put("A1", "\"Price: \"quoted\"");     /* colon and quotes in a label */
    put("B1", "19.95");
    sheet_set_format(0, 1, '$');
    put("B2", "+B1*2");
    put("BK254", "@SUM(B1...B2)");
    sheet_set_format(5, 5, 'R');            /* format on an empty cell */
    sheet_colw = 12;
    sheet_gfmt = 'I';
    sheet_order = 'R';
    sheet_recalc();
    check(sheet_save(path, err, sizeof err) == 0, "save");
    check(sheet_dirty == 0, "save clears dirty flag");

    sheet_clear();
    check(sheet_load(path, err, sizeof err) == 0, "load");
    c = at("A1");
    check(c->type == CELL_LABEL && strcmp(c->text, "Price: \"quoted\"") == 0, "label survives");
    check(at("B1")->fmt == '$' && at("B1")->v.num == 19.95, "B1 value and format");
    check(at("B2")->type == CELL_VALUE && strcmp(at("B2")->text, "+B1*2") == 0, "B2 formula");
    check(fabs(at("BK254")->v.num - 59.85) < 1e-9, "BK254 recalculated after load");
    check(sheet_cell(5, 5)->fmt == 'R' && sheet_cell(5, 5)->type == CELL_EMPTY, "format-only cell");
    check(sheet_colw == 12 && sheet_gfmt == 'I' && sheet_order == 'R', "globals");
    check(sheet_dirty == 0, "load clears dirty flag");

    /* a broken file is reported with its line number */
    f = fopen(path, "w");
    fputs("# kalkylark 1\n>A1:10\n>A2:1+\n", f);
    fclose(f);
    check(sheet_load(path, err, sizeof err) != 0 && strncmp(err, "line 3:", 7) == 0,
          "error reports line number");
    check(sheet_load("/nonexistent/x.kalk", err, sizeof err) != 0, "missing file fails");
    remove(path);
}

static double numat(const char *coord)
{
    return at(coord)->v.num;
}

static void natural_order(void)
{
    char coord[8], text[16];
    int r;

    /* forward references: entered so that A1 and A2 are stale */
    sheet_clear();
    put("A1", "+A2*2");
    put("A2", "+A3+1");
    put("A3", "5");
    sheet_order = 'C';
    sheet_recalc();
    check(numat("A1") == 2, "column order: A1 still stale after one pass");
    sheet_order = 'N';
    put("A3", "5");                 /* re-enter to reset */
    sheet_blank(0, 0); put("A1", "+A2*2");
    sheet_recalc();
    check(numat("A1") == 12 && numat("A2") == 6, "natural: one recalc is enough");
    check(sheet_circular == 0, "natural: no false CIRC");

    /* dependencies that run against column order */
    sheet_clear();
    sheet_order = 'N';
    put("A1", "+C9");
    put("C9", "+B5*10");
    put("B5", "+A20");
    put("A20", "3");
    sheet_recalc();
    check(numat("A1") == 30, "natural: zig-zag chain");

    /* ranges and @LOOKUP pick up their dependencies */
    sheet_clear();
    sheet_order = 'N';
    put("A1", "@SUM(B1...B3)");
    put("B1", "+C1"); put("B2", "+C2"); put("B3", "+C3");
    put("C1", "1"); put("C2", "2"); put("C3", "3");
    put("A2", "@LOOKUP(2,D1...D2)");
    put("D1", "1"); put("E1", "+F1");
    put("D2", "2"); put("E2", "+F2");
    put("F1", "10"); put("F2", "20");
    sheet_recalc();
    check(numat("A1") == 6, "natural: range dependencies");
    check(numat("A2") == 20, "natural: @LOOKUP result column is a dependency");

    /* circular references: flagged, still computed, no hang */
    sheet_clear();
    sheet_order = 'N';
    put("A1", "+B1+1");
    put("B1", "+A1");
    put("C1", "+B1*2");             /* downstream of the cycle */
    put("D1", "7");
    put("E1", "+D1");               /* unrelated, must be exact */
    sheet_recalc();
    check(sheet_circular == 1, "natural: cycle sets CIRC");
    check(numat("E1") == 7, "natural: cells outside the cycle are fine");
    sheet_clear();
    sheet_order = 'N';
    put("A1", "+A1+1");
    sheet_recalc();
    check(sheet_circular == 1, "natural: self-reference sets CIRC");
    sheet_blank(0, 0);
    sheet_recalc();
    check(sheet_circular == 0, "natural: CIRC clears when the cycle goes");

    /* the longest possible chain: every cell, column by column, reads
     * the next one; computed in one recalc without recursion */
    sheet_clear();
    sheet_order = 'N';
    for (r = 0; r < SHEET_ROWS * SHEET_COLS - 1; r++) {
        int row = r % SHEET_ROWS, col = r / SHEET_ROWS;
        int nrow = (r + 1) % SHEET_ROWS, ncol = (r + 1) / SHEET_ROWS;
        char a[4], b[4];
        snprintf(coord, sizeof coord, "%s%d", col_name(col, a), row + 1);
        snprintf(text, sizeof text, "+%s%d+1", col_name(ncol, b), nrow + 1);
        put(coord, text);
    }
    put("BK254", "0");
    sheet_recalc();
    check(numat("A1") == SHEET_ROWS * SHEET_COLS - 1, "natural: 16001-cell chain");
    sheet_clear();
}

/* formula_shift(f, axis, at, n) should give want */
static void shifted(const char *f, int axis, int at, int n, const char *want)
{
    char *got = formula_shift(f, axis, at, n);

    total++;
    if (got == NULL || strcmp(got, want) != 0) {
        printf("FAIL  shift %-22s %c%+d at %d: want %s, got %s\n",
               f, axis, n, at, want, got ? got : "(null)");
        failures++;
    }
    free(got);
}

static int text_is(const char *coord, const char *want)
{
    const struct cell *c = at(coord);
    return c->text != NULL && strcmp(c->text, want) == 0;
}

static void insert_delete(void)
{
    const char *msg;
    int r;

    /* the rewriter on its own: rows are 0-based, so row 3 is index 2 */
    shifted("+A1+A5", 'R', 2, 1, "+A1+A6");
    shifted("+A3", 'R', 2, 1, "+A4");           /* at the insert: moves */
    shifted("+B2*2", 'C', 0, 1, "+C2*2");
    shifted("@SUM(B3...B6)", 'R', 3, 1, "@SUM(B3...B7)");   /* grows */
    shifted("@SUM(B3...B6)", 'R', 2, 1, "@SUM(B4...B7)");   /* moves */
    shifted("@SUM(B3...B6)", 'R', 6, 1, "@SUM(B3...B6)");   /* unaffected */
    shifted("@SUM(B6...B3)", 'R', 3, 1, "@SUM(B7...B3)");   /* reversed */
    shifted("@SUM(B3:B6)", 'R', 3, 1, "@SUM(B3:B7)");       /* separator kept */
    shifted("+A5", 'R', 2, -1, "+A4");
    shifted("+A3+1", 'R', 2, -1, "+@ERROR+1");  /* deleted cell */
    shifted("@SUM(B3...B6)", 'R', 3, -1, "@SUM(B3...B5)");  /* shrinks */
    shifted("@SUM(B3...B6)", 'R', 2, -1, "@SUM(B3...B5)");  /* first deleted */
    shifted("@SUM(B3...B6)", 'R', 5, -1, "@SUM(B3...B5)");  /* last deleted */
    shifted("@SUM(B3...B3,1)", 'R', 2, -1, "@SUM(@ERROR,1)");
    shifted("@NPV(.1,C3...C3)", 'R', 2, -1, "@ERROR");     /* needs a range */
    shifted("+A254", 'R', 0, 1, "+@ERROR");     /* pushed off the sheet */
    shifted("@SUM(A1...A254)", 'R', 0, 1, "@SUM(A2...A254)");
    shifted("1E5+@LOG10(A2)", 'R', 0, 1, "1E5+@LOG10(A3)");
    shifted("+A1+Z1+AA1", 'C', 25, 1, "+A1+AA1+AB1");

    /* the sheet: insert a row inside a total */
    sheet_clear();
    sheet_order = 'N';
    put("A1", "Rent");  put("B1", "100");
    put("A2", "Food");  put("B2", "50");
    put("B3", "@SUM(B1...B2)");
    put("C3", "+B3*2");
    sheet_set_format(1, 1, '$');
    sheet_recalc();
    check(sheet_insert('R', 1, &msg) == 0, "insert row 2");
    sheet_recalc();
    check(at("A2")->type == CELL_EMPTY && at("B2")->type == CELL_EMPTY
          && at("B2")->fmt == 0, "insert: new row is empty");
    check(text_is("A3", "Food") && numat("B3") == 50 && at("B3")->fmt == '$',
          "insert: row moved down with its format");
    check(text_is("B4", "@SUM(B1...B3)") && numat("B4") == 150, "insert: total grows");
    check(text_is("C4", "+B4*2") && numat("C4") == 300, "insert: reference follows");
    put("B2", "25");
    sheet_recalc();
    check(numat("B4") == 175, "insert: new row counts in the total");

    /* and delete it again */
    check(sheet_delete('R', 1, &msg) == 0, "delete row 2");
    sheet_recalc();
    check(text_is("A2", "Food") && text_is("B3", "@SUM(B1...B2)")
          && numat("B3") == 150 && text_is("C3", "+B3*2"), "delete: back as before");
    check(sheet_delete('R', 0, &msg) == 0, "delete row 1");
    sheet_recalc();
    check(text_is("B2", "@SUM(B1...B1)") && numat("B2") == 50, "delete: total shrinks");

    /* columns */
    sheet_clear();
    put("A1", "1");
    put("B1", "2");
    put("C1", "+A1+B1");
    sheet_recalc();
    check(sheet_insert('C', 1, &msg) == 0, "insert column B");
    sheet_recalc();
    check(text_is("D1", "+A1+C1") && numat("D1") == 3, "insert column: references follow");
    check(sheet_delete('C', 0, &msg) == 0, "delete column A");
    sheet_recalc();
    check(text_is("C1", "+@ERROR+B1") && at("C1")->v.kind == VAL_ERR,
          "delete column: reference to it is ERROR");

    /* insert refuses to push contents off the sheet */
    sheet_clear();
    put("A254", "1");
    check(sheet_insert('R', 0, &msg) != 0, "insert refuses when row 254 is used");
    check(numat("A254") == 1, "refused insert changes nothing");
    put("BK1", "1");
    check(sheet_insert('C', 0, &msg) != 0, "insert refuses when column BK is used");

    /* the edges: delete the last row, insert before it */
    sheet_clear();
    put("A253", "7");
    put("A1", "+A253");
    check(sheet_insert('R', 252, &msg) == 0 && text_is("A254", "7")
          && text_is("A1", "+A254"), "insert before row 253");
    check(sheet_delete('R', SHEET_ROWS - 1, &msg) == 0
          && at("A254")->type == CELL_EMPTY && text_is("A1", "+@ERROR"),
          "delete the last row");
    for (r = 0; r < 300; r++)               /* more deletes than rows */
        sheet_delete('R', 0, &msg);
    check(at("A1")->type == CELL_EMPTY, "repeated deletes empty the sheet");
    sheet_clear();
}

/* Each sheet named on the command line must load, and no cell may show
 * ERROR after recalculation (used by `make check` for examples/). */
static void check_example(const char *path)
{
    char err[256], what[512];
    int s, r, c, errors = 0;

    total++;
    if (sheet_load(path, err, sizeof err) != 0) {
        printf("FAIL  %s: %s\n", path, err);
        failures++;
        return;
    }
    sheet_recalc();
    for (s = 0; s < sheet_count; s++)
        for (r = 0; r < SHEET_ROWS; r++)
            for (c = 0; c < SHEET_COLS; c++)
                if (sheet_cell_on(s, r, c)->type == CELL_VALUE
                    && sheet_cell_on(s, r, c)->v.kind == VAL_ERR)
                    errors++;
    if (errors) {
        snprintf(what, sizeof what, "%s: %d cell(s) show ERROR", path, errors);
        printf("FAIL  %s\n", what);
        failures++;
    }
}

/* ---- 1989: several sheets -------------------------------------------- */

/* Enter on another sheet; the current one is put back. */
static void put_on(int sheet, const char *coord, const char *text)
{
    int cur = sheet_cur;

    sheet_select(sheet);
    put(coord, text);
    sheet_select(cur);
}

static const struct cell *at_on(int sheet, const char *coord)
{
    int r, c;

    parse_coord(coord, &r, &c);
    return sheet_cell_on(sheet, r, c);
}

static int text_on(int sheet, const char *coord, const char *want)
{
    const struct cell *c = at_on(sheet, coord);
    return c->text != NULL && strcmp(c->text, want) == 0;
}

static void area(const char *text, int ok, int s1, int r1, int c1, int s2, int r2, int c2)
{
    int a[6], got = sheet_parse_area(text, &a[0], &a[1], &a[2], &a[3], &a[4], &a[5]) == 0;
    char what[80];

    snprintf(what, sizeof what, "area \"%s\"", text);
    check(got == ok && (!ok || (a[0] == s1 && a[1] == r1 && a[2] == c1
                                && a[3] == s2 && a[4] == r2 && a[5] == c2)), what);
}

static void sheets(void)
{
    char path[] = "/tmp/kalkylark-test-XXXXXX", err[256];
    const char *msg;
    int fd, i;

    sheet_clear();
    check(sheet_count == 1 && sheet_cur == 0, "a new workbook has one sheet");
    check(sheet_cell_on(1, 0, 0) == NULL, "no sheet B yet");
    check(sheet_ensure(2) == 0 && sheet_count == 3, "sheets up to C");
    check(sheet_select(3) != 0 && sheet_cur == 0, "can't select a missing sheet");

    /* references between sheets */
    put_on(0, "A1", "10");
    put_on(1, "A1", "+A:A1*2");
    put_on(1, "B2", "+A1+1");               /* B's own A1 */
    sheet_recalc();
    check(at_on(1, "A1")->v.num == 20 && at_on(1, "B2")->v.num == 21,
          "B:A1 reads A:A1; B:B2 reads B:A1");
    num("+B:B2", 21);
    num("+b:b2", 21);                        /* any case */
    num("+B:$B$2", 21);
    kind("+D:A1", VAL_ERR);                  /* no sheet D */
    kind("+Z:A1", VAL_ERR);
    syntax_error("+A:");
    syntax_error("+A:1");
    num("@SUM(A1:A1)", 10);                  /* ':' still a range */

    /* three-dimensional ranges */
    put_on(0, "B3", "1");
    put_on(1, "B3", "2");
    put_on(2, "B3", "3");
    num("@SUM(A:B3...C:B3)", 6);
    num("@SUM(C:B3..A:B3)", 6);              /* corners either way */
    num("@SUM(B:B3.C:B3)", 5);
    num("@SUM(A:B3...B4)", 1);               /* second corner on sheet A */
    num("@SUM(B:B3:B4)", 2);
    num("@COUNT(A:B3...C:B4)", 3);
    num("@MAX(A:B3...C:B3)", 3);
    kind("@SUM(A:B3...E:B3)", VAL_ERR);      /* runs past the last sheet */
    kind("@NPV(.1,A:B3...C:B3)", VAL_ERR);   /* one sheet only */
    kind("@LOOKUP(1,A:B3...C:B3)", VAL_ERR);
    sheet_select(1);
    num("@SUM(B3...C:B3)", 5);               /* from this sheet to C */
    sheet_select(0);

    /* recalculation: natural order follows references across sheets */
    sheet_clear();
    sheet_ensure(1);
    put_on(0, "A1", "+B:A1+1");              /* reads a later sheet */
    put_on(1, "A1", "+B:A2*2");
    put_on(1, "A2", "5");
    sheet_order = 'C';
    sheet_recalc();
    check(at_on(0, "A1")->v.num != 11, "column order: a later sheet is not ready yet");
    sheet_recalc();
    check(at_on(0, "A1")->v.num == 11, "column order: the second pass is");
    put_on(1, "A2", "6");
    sheet_order = 'N';
    sheet_recalc();
    check(at_on(0, "A1")->v.num == 13 && !sheet_circular, "natural order: one recalc");
    check(sheet_cur == 0, "recalc leaves the current sheet as it was");
    put_on(1, "A2", "+A:A1");                /* a cycle through two sheets */
    sheet_recalc();
    check(sheet_circular, "a cycle across sheets is circular");
    sheet_order = 'C';

    /* rows and columns: only the sheet they belong to */
    sheet_clear();
    sheet_ensure(1);
    put_on(0, "A1", "+B:A5");
    put_on(0, "A2", "+A5");
    put_on(0, "A3", "@SUM(A:A5...B:A5)");    /* 3D: left alone */
    put_on(0, "A4", "@SUM(B:A5...A9)");
    put_on(1, "A1", "+A5+A:A5");
    sheet_select(1);
    check(sheet_insert('R', 2, &msg) == 0, "insert a row on sheet B");
    check(text_on(0, "A1", "+B:A6") && text_on(0, "A2", "+A5")
          && text_on(0, "A3", "@SUM(A:A5...B:A5)") && text_on(0, "A4", "@SUM(B:A6...A10)"),
          "insert row on B: only references to B move");
    check(text_on(1, "A1", "+A6+A:A5"), "insert row on B: B's own formulas too");
    check(sheet_delete('C', 0, &msg) == 0, "delete column A on sheet B");
    check(text_on(0, "A1", "+@ERROR") && text_on(0, "A2", "+A5"),
          "delete column on B: references to it are ERROR, A's own stay");
    sheet_select(0);

    /* inserting and deleting sheets */
    shifted("+A1+B:A1", 'S', 1, 1, "+A1+C:A1");
    shifted("+A:A1+B:$A$1", 'S', 0, 1, "+B:A1+C:$A$1");
    shifted("+B:A1", 'S', 1, -1, "+@ERROR");
    shifted("+C:A1", 'S', 1, -1, "+B:A1");
    shifted("@SUM(A:B3...C:B3)", 'S', 1, -1, "@SUM(A:B3...B:B3)");
    shifted("@SUM(A:B3...C:B3)", 'S', 3, 1, "@SUM(A:B3...C:B3)");
    shifted("@SUM(A:B3...C:B3)", 'S', 1, 1, "@SUM(A:B3...D:B3)");
    shifted("@SUM(B:B3...B9)", 'S', 1, -1, "@SUM(@ERROR)");
    shifted("@SUM(B:B3...B9)", 'S', 0, 1, "@SUM(C:B3...B9)");
    shifted("+Z:A1", 'S', 0, 1, "+@ERROR");  /* pushed past Z */
    shifted("+A5", 'S', 0, 1, "+A5");        /* no sheet: never moves */

    sheet_clear();
    sheet_ensure(1);
    put_on(0, "A1", "+B:A1");
    put_on(1, "A1", "7");
    put_on(1, "A2", "+A1*2");
    check(sheet_insert_sheet(1, &msg) == 0 && sheet_count == 3 && sheet_cur == 1,
          "insert a sheet before B, which becomes current");
    sheet_recalc();
    check(text_on(0, "A1", "+C:A1") && at_on(0, "A1")->v.num == 7,
          "insert sheet: A still reads the sheet it did");
    check(text_on(2, "A2", "+A1*2") && at_on(2, "A2")->v.num == 14,
          "insert sheet: references without a sheet stay");
    check(sheet_delete_sheet(1, &msg) == 0 && text_on(0, "A1", "+B:A1"),
          "delete the new sheet: back as it was");
    check(sheet_delete_sheet(1, &msg) == 0 && sheet_count == 1, "delete sheet B");
    sheet_recalc();
    check(text_on(0, "A1", "+@ERROR") && at_on(0, "A1")->v.kind == VAL_ERR,
          "delete sheet: a reference to it is ERROR");
    check(sheet_delete_sheet(0, &msg) != 0, "the only sheet can't be deleted");
    for (i = 1; i < SHEET_MAX; i++)
        sheet_insert_sheet(sheet_count, &msg);
    check(sheet_count == SHEET_MAX && sheet_insert_sheet(0, &msg) != 0, "26 sheets at most");
    check(sheet_delete_sheet(0, &msg) == 0 && sheet_count == SHEET_MAX - 1,
          "delete sheet A (the static one)");
    sheet_clear();
    check(sheet_count == 1 && at("A1")->type == CELL_EMPTY, "clear: one empty sheet again");
    put("A1", "1");
    check(at_on(0, "A1")->v.num == 1, "sheet A works after clear");

    /* copying onto other sheets */
    sheet_clear();
    sheet_ensure(3);
    put_on(0, "A1", "1");
    put_on(0, "B1", "+A1*2");
    put_on(0, "C1", "+A:A1+B1");
    put_on(2, "A1", "5");
    check(sheet_copy_to(0, 1, 0, 2, 1, 3, 0, 1, 0, 1, &msg) == 6,
          "copy B1...C1 onto sheets B to D");
    sheet_recalc();
    check(text_on(2, "B1", "+A1*2") && at_on(2, "B1")->v.num == 10,
          "copied: a reference without a sheet reads the new sheet");
    check(text_on(3, "C1", "+A:A1+B1") && at_on(3, "C1")->v.num == 1,
          "copied: a reference with a sheet still reads A");
    check(sheet_copy_to(0, 0, 0, 0, 2, 9, 0, 0, 0, 0, &msg) < 0, "no such target sheet");

    /* areas, as typed at /R and > */
    sheet_select(1);
    area("B3", 1, 1, 2, 1, 1, 2, 1);
    area("A:B3", 1, 0, 2, 1, 0, 2, 1);
    area("c:b3...a:a1", 1, 0, 0, 0, 2, 2, 1);
    area("A:B3..C10", 1, 0, 2, 1, 0, 9, 2);
    area("A1:B2", 1, 1, 0, 0, 1, 1, 1);
    area("A:A1:D:A1", 1, 0, 0, 0, 3, 0, 0);
    area("E:A1", 0, 0, 0, 0, 0, 0, 0);
    area("A1;B2", 0, 0, 0, 0, 0, 0, 0);
    sheet_select(0);

    /* save and load: every sheet, empty ones too, and the table's */
    fd = mkstemp(path);
    check(fd >= 0, "mkstemp");
    if (fd < 0)
        return;
    close(fd);
    sheet_clear();
    sheet_ensure(2);
    put_on(0, "A1", "+C:A1+1");             /* forward: loaded before C */
    put_on(2, "A1", "41");
    sheet_tbl.kind = '1';
    sheet_tbl.sheet = 2;
    strcpy(sheet_tbl.range, "B1...C3");
    strcpy(sheet_tbl.in1, "A1");
    sheet_select(2);
    check(sheet_save(path, err, sizeof err) == 0, "save a workbook");
    sheet_clear();
    check(sheet_load(path, err, sizeof err) == 0, "load a workbook");
    check(sheet_count == 3 && sheet_cur == 0, "three sheets, A current");
    check(at_on(1, "A1")->type == CELL_EMPTY, "the empty sheet B is kept");
    check(at_on(0, "A1")->v.num == 42, "a forward reference across sheets");
    check(sheet_tbl.kind == '1' && sheet_tbl.sheet == 2, "the table stays on sheet C");
    remove(path);
    sheet_clear();
}

/* ---- 1983: iteration and what-if tables ------------------------------ */

static int near(double a, double b)
{
    return fabs(a - b) <= 1e-9 * (fabs(b) + 1);
}

static void iteration(void)
{
    char path[] = "/tmp/kalkylark-test-XXXXXX", err[256];
    int fd;

    /* the fee example: B2 = 10% of B3, B3 = B1 + B2 */
    sheet_clear();
    sheet_order = 'N';
    put("B1", "100");
    put("B2", "+B3*.1");
    put("B3", "+B1+B2");
    put("C1", "+B1*2");             /* not on the cycle */
    sheet_recalc();
    check(sheet_circular && !sheet_settled, "iter 1: CIRC, not settled");
    check(sheet_passes == 1, "iter 1: one pass");
    sheet_iter = 50;
    sheet_recalc();
    check(sheet_circular && sheet_settled, "iter 50: circle settles (ITER)");
    check(near(numat("B3"), 1000.0 / 9), "iter 50: B3 = 111.11...");
    check(near(numat("B2"), 100.0 / 9), "iter 50: B2 = 11.11...");
    check(sheet_passes > 1 && sheet_passes < 50, "iter 50: stops when settled");
    check(numat("C1") == 200, "iter 50: cells off the cycle are exact");
    sheet_recalc();
    check(sheet_settled && sheet_passes == 1, "settled sheet: one pass is enough");

    /* a circle that never settles uses every pass and keeps CIRC */
    sheet_clear();
    sheet_order = 'N';
    sheet_iter = 10;
    put("A1", "+A1+1");
    sheet_recalc();
    check(sheet_circular && !sheet_settled && sheet_passes == 10, "diverging: CIRC after 10 passes");
    check(numat("A1") == 11, "diverging: one step per pass");

    /* column order: iteration repairs forward references */
    sheet_clear();
    sheet_order = 'C';
    sheet_iter = 5;
    put("A1", "+A2*2");
    put("A2", "+A3+1");
    put("A3", "5");
    sheet_blank(0, 0);
    put("A1", "+A2*2");
    sheet_recalc();
    check(numat("A1") == 12, "column order + iteration: forward refs settle");
    check(sheet_settled && !sheet_circular, "column order: settled, no CIRC");
    put("B1", "+B1+1");
    sheet_recalc();
    check(sheet_circular && !sheet_settled, "column order: still moving means CIRC");

    /* /GI is saved, and only when it isn't 1 */
    fd = mkstemp(path);
    check(fd >= 0, "mkstemp");
    if (fd < 0)
        return;
    close(fd);
    sheet_clear();
    sheet_iter = 20;
    put("A1", "1");
    check(sheet_save(path, err, sizeof err) == 0, "save with /GI");
    sheet_clear();
    check(sheet_iter == 1, "clear resets /GI");
    check(sheet_load(path, err, sizeof err) == 0 && sheet_iter == 20, "/GI survives save and load");
    sheet_tbl.kind = '2';
    strcpy(sheet_tbl.range, "D1...H6");
    strcpy(sheet_tbl.in1, "B2");
    strcpy(sheet_tbl.in2, "B3");
    check(sheet_save(path, err, sizeof err) == 0, "save with /AT");
    sheet_clear();
    check(sheet_tbl.kind == 0, "clear forgets the table");
    check(sheet_load(path, err, sizeof err) == 0 && sheet_tbl.kind == '2'
          && strcmp(sheet_tbl.range, "D1...H6") == 0 && strcmp(sheet_tbl.in2, "B3") == 0,
          "/AT survives save and load");
    remove(path);
    sheet_clear();
}

static void tables(void)
{
    const char *msg;
    int r1, c1, r2, c2, n;

    check(sheet_parse_range("d1...f4", &r1, &c1, &r2, &c2) == 0
          && r1 == 0 && c1 == 3 && r2 == 3 && c2 == 5, "parse_range A...B");
    check(sheet_parse_range("F4:D1", &r1, &c1, &r2, &c2) == 0
          && r1 == 0 && c1 == 3 && r2 == 3 && c2 == 5, "parse_range reversed, colon");
    check(sheet_parse_range("B2", &r1, &c1, &r2, &c2) == 0 && r1 == r2 && c1 == c2,
          "parse_range single cell");
    check(sheet_parse_range("B2...", &r1, &c1, &r2, &c2) != 0, "parse_range rejects B2...");

    /* one input: B1 feeds B2 and B3; the table watches both */
    sheet_clear();
    sheet_order = 'N';
    put("B1", "2");
    put("B2", "+B1*10");
    put("B3", "+B1+1");
    put("E1", "+B2");
    put("F1", "+B3");
    put("D2", "1"); put("D3", "2"); put("D4", "3");
    n = sheet_table(0, 3, 3, 5, 0, 1, -1, -1, &msg);
    check(n == 6, "table 1: six results");
    check(numat("E2") == 10 && numat("E3") == 20 && numat("E4") == 30, "table 1: first formula");
    check(numat("F2") == 2 && numat("F4") == 4, "table 1: second formula");
    check(strcmp(at("E4")->text, "30") == 0, "table 1: results are plain numbers");
    check(strcmp(at("B1")->text, "2") == 0 && numat("B2") == 20, "table 1: input put back");

    /* a formula in the input cell survives, and so does a blank row */
    put("B1", "+A1+2");
    sheet_blank(2, 3);              /* D3 */
    n = sheet_table(0, 3, 3, 5, 0, 1, -1, -1, &msg);
    check(n == 4, "table 1: a blank input row is skipped");
    check(at("E3")->type == CELL_EMPTY, "table 1: its results are blanked");
    check(strcmp(at("B1")->text, "+A1+2") == 0, "table 1: input formula put back");

    /* two inputs: H1 watches B3 = B1 * B2 */
    sheet_clear();
    sheet_order = 'N';
    put("B1", "1");
    put("B2", "1");
    put("B3", "+B1*B2");
    put("H1", "+B3");
    put("H2", "2"); put("H3", "3");
    put("I1", "10"); put("J1", "100");
    n = sheet_table(0, 7, 2, 9, 0, 1, 1, 1, &msg);
    check(n == 4, "table 2: four results");
    check(numat("I2") == 20 && numat("J2") == 200 && numat("I3") == 30 && numat("J3") == 300,
          "table 2: every combination");
    check(numat("B3") == 1, "table 2: inputs put back");

    /* NA and ERROR are stored as such */
    put("B3", "1/B1");
    put("H2", "0");
    n = sheet_table(0, 7, 2, 9, 0, 1, 1, 1, &msg);
    check(at("I2")->v.kind == VAL_ERR && strcmp(at("I2")->text, "@ERROR") == 0,
          "table 2: ERROR result");

    /* mistakes */
    check(sheet_table(0, 7, 2, 9, 1, 8, -1, -1, &msg) < 0, "input inside the table refused");
    check(sheet_table(0, 7, 2, 7, 0, 1, -1, -1, &msg) < 0, "one-column table refused");
    check(sheet_table(0, 7, 2, 9, 0, 1, 0, 1, &msg) < 0, "same input twice refused");
    put("B1", "Label");
    check(sheet_table(0, 7, 2, 9, 0, 1, 1, 1, &msg) < 0, "label input refused");
    check(at("B1")->type == CELL_LABEL && strcmp(at("B1")->text, "Label") == 0,
          "refused table leaves the input alone");
    sheet_clear();
}

/* formula_move(f, dr, dc) should give want */
static void moved(const char *f, int dr, int dc, const char *want)
{
    char *got = formula_move(f, dr, dc);

    total++;
    if (got == NULL || strcmp(got, want) != 0) {
        printf("FAIL  move %-22s by %+d,%+d: want %s, got %s\n",
               f, dr, dc, want, got ? got : "(null)");
        failures++;
    }
    free(got);
}

/* The 1-2-3 additions to the formula language. */
static void language(void)
{
    char path[] = "/tmp/kalkylark-test-XXXXXX", err[256];
    int fd;

    sheet_clear();
    check(sheet_prec == 'L', "precedence: left to right by default");
    num("2+3*4", 20);
    sheet_prec = 'A';
    num("2+3*4", 14);
    num("2*3+4", 10);
    num("10-4-3", 3);               /* still left to right within a level */
    num("12/2/3", 2);
    num("2^3^2", 64);
    num("-2^2", -4);                /* ^ binds tighter than unary minus */
    num("2^-1", 0.5);
    num("2*-3", -6);
    num("(2+3)*4", 20);
    num("1+2*3^2", 19);
    kind("1+2/0", VAL_ERR);
    sheet_prec = 'L';

    /* comparisons: 1 or 0, under both settings */
    num("1<2", 1);
    num("2<=2", 1);
    num("3>=4", 0);
    num("1<>1", 0);
    num("1=1", 1);
    num("1+1=2", 1);                /* arithmetic before comparison */
    num("2*3>5", 1);
    kind("@NA=1", VAL_NA);
    kind("1<@ERROR", VAL_ERR);

    /* logic */
    num("1<2#AND#2<3", 1);
    num("1>2#OR#2<3", 1);
    num("#NOT#1>2", 1);
    num("#not#0", 1);
    num("1#AND#0#OR#1", 1);        /* left to right */
    kind("1#AND#@NA", VAL_NA);
    syntax_error("1#AND#");
    syntax_error("1#XOR#1");
    syntax_error("1<");

    /* functions */
    put("A1", "150");
    num("@IF(A1>=100,A1*.9,A1)", 135);
    num("@IF(A1<100,A1*.9,A1)", 150);
    num("@IF(0,1/0,7)", 7);         /* the other branch's ERROR is ignored */
    kind("@IF(@NA,1,2)", VAL_NA);
    num("@TRUE+@TRUE", 2);
    num("@FALSE", 0);
    num("@ISNA(@NA)", 1);
    num("@ISNA(@ERROR)", 0);
    num("@ISERR(1/0)", 1);
    num("@IF(@ISERR(1/0),0,1)", 0);
    num("@MOD(17,5)", 2);
    kind("@MOD(1,0)", VAL_ERR);
    num("@ROUND(2.345,2)", 2.35);
    num("@ROUND(1234,-2)", 1200);
    num("@ROUND(-2.5,0)", -3);
    syntax_error("@IF(1,2)");

    /* absolute references read like plain ones */
    put("B2", "7");
    num("+$B$2+B$2+$B2", 21);
    num("@SUM($A$1...B$2)", 157);
    syntax_error("+$");
    syntax_error("+$$A1");
    syntax_error("+A$$1");
    check(sheet_is_value_start('$') && sheet_is_value_start('#'), "$ and # start a value");

    /* moving a formula: relative parts follow, $ parts stay */
    moved("+A1", 1, 0, "+A2");
    moved("+A1*$B$1", 2, 1, "+B3*$B$1");
    moved("+$A1+A$1", 3, 2, "+$A4+C$1");
    moved("@SUM(A1...A3)", 0, 1, "@SUM(B1...B3)");
    moved("@SUM($A$1...A3)", 2, 0, "@SUM($A$1...A5)");
    moved("+A1", -1, 0, "+@ERROR");
    moved("+A1+1E5", 1, 0, "+A2+1E5");
    moved("@LOG10(B1)", 0, 1, "@LOG10(C1)");
    moved("@NPV(.1,A1...A2)", 0, -1, "@ERROR");   /* lost range: all lost */

    /* insert/delete keeps the $ markers */
    shifted("+$B$2*C$3", 'R', 0, 1, "+$B$3*C$4");
    shifted("+$B$2", 'C', 0, -1, "+$A$2");

    /* save and load /GP */
    fd = mkstemp(path);
    check(fd >= 0, "mkstemp");
    if (fd < 0)
        return;
    close(fd);
    sheet_clear();
    sheet_prec = 'A';
    put("A1", "2+3*4");
    check(sheet_save(path, err, sizeof err) == 0, "save /GP");
    sheet_clear();
    check(sheet_load(path, err, sizeof err) == 0 && sheet_prec == 'A'
          && numat("A1") == 14, "load /GP A");
    sheet_clear();
    check(sheet_save(path, err, sizeof err) == 0 && sheet_load(path, err, sizeof err) == 0
          && sheet_prec == 'L', "no /GP record means left to right");
    remove(path);
    sheet_prec = 'L';
}

static void replicate(void)
{
    const char *msg;
    int n;

    /* a price list: C = B * (1 + VAT in $B$1), one formula copied down */
    sheet_clear();
    sheet_order = 'N';
    put("B1", ".25");
    put("B3", "100"); put("B4", "200"); put("B5", "40");
    put("C3", "+B3*(1+$B$1)");
    sheet_set_format(2, 2, '$');
    n = sheet_copy(2, 2, 2, 2, 3, 2, 4, 2, &msg);        /* C3 to C4...C5 */
    sheet_recalc();
    check(n == 2, "copy one cell into two");
    check(text_is("C4", "+B4*(1+$B$1)") && text_is("C5", "+B5*(1+$B$1)"),
          "copy: relative moves, absolute stays");
    check(numat("C4") == 250 && numat("C5") == 50, "copy: values");
    check(at("C5")->fmt == '$', "copy: format comes along");

    /* a column copied into a row of columns */
    put("A7", "1"); put("A8", "+A7+1"); put("A9", "Label");
    n = sheet_copy(6, 0, 8, 0, 6, 1, 6, 3, &msg);        /* A7...A9 to B7...D7 */
    check(n == 9, "copy a column three times");
    check(text_is("D8", "+D7+1") && at("D9")->type == CELL_LABEL, "copy: each column rewritten");

    /* the target overlaps the source */
    sheet_clear();
    put("A1", "+A2"); put("A2", "5");
    n = sheet_copy(0, 0, 1, 0, 1, 0, 1, 0, &msg);        /* A1...A2 to A2 */
    check(n == 2 && text_is("A2", "+A3") && text_is("A3", "5"), "copy: overlap uses the source as it was");

    /* an empty source cell blanks its target */
    put("C1", "9");
    n = sheet_copy(0, 1, 0, 1, 0, 2, 0, 2, &msg);        /* B1 (empty) to C1 */
    check(n == 1 && at("C1")->type == CELL_EMPTY, "copy: blanks copy too");

    /* a reference off the sheet, and a copy off the sheet */
    put("B5", "+A4");
    sheet_copy(4, 1, 4, 1, 4, 0, 4, 0, &msg);           /* B5 to A5 */
    check(text_is("A5", "+@ERROR"), "copy: a reference off the sheet is @ERROR");
    check(sheet_copy(0, 0, 1, 0, SHEET_ROWS - 1, 0, SHEET_ROWS - 1, 0, &msg) < 0,
          "copy refuses to run off the sheet");
}

/* ---- 1990: minimal recalculation ------------------------------------ */

#define MR 8        /* the random workbooks use rows 1-8, columns A-F */
#define MC 6
#define MS 3        /* on sheets A-C */

static unsigned long rnd_state = 1990;

static int rnd(int n)
{
    rnd_state = rnd_state * 1103515245UL + 12345UL;
    return (int)((rnd_state >> 16) % 0x7fffUL % (unsigned long)n);
}

/* A cell may only read cells of lower rank, so there is never a cycle;
 * the rank runs against column order and across sheets, so natural
 * order matters and references go both ways between sheets. */
static int rank(int s, int r, int c)
{
    return (r * MC + (MC - 1 - c)) * MS + (MS - 1 - s);
}

static void ref_below(int s, int r, int c, char *out, size_t size)
{
    int t, rr, cc, k = rank(s, r, c), tries;
    char name[4];

    for (tries = 0; tries < 50; tries++) {
        t = rnd(MS); rr = rnd(MR); cc = rnd(MC);
        if (rank(t, rr, cc) < k)
            break;
    }
    if (tries == 50) {
        snprintf(out, size, "7");
        return;
    }
    snprintf(out, size, "%s%s%d", t == s ? "" : sheet_name(t),
             col_name(cc, name), rr + 1);
}

/* Something random to type into cell s,r,c. */
static void random_entry(int s, int r, int c, char *out, size_t size)
{
    char a[16], b[16];

    ref_below(s, r, c, a, sizeof a);
    ref_below(s, r, c, b, sizeof b);
    switch (rnd(9)) {
    case 0:  snprintf(out, size, "%d", rnd(5)); break;             /* often equal */
    case 1:  snprintf(out, size, "\"x"); break;                    /* a label */
    case 2:  snprintf(out, size, "+%s+%s", a, b); break;
    case 3:  snprintf(out, size, "+%s*0", a); break;               /* cuts off */
    case 4:  snprintf(out, size, "@IF(%s>2,%s,1)", a, b); break;
    case 5:  snprintf(out, size, "@COUNT(%s)+@SUM(%s)", a, b); break;
    case 6:  snprintf(out, size, "+%s/%s", a, b); break;           /* ERROR at 0 */
    case 7:  snprintf(out, size, "@MAX(%s,%s)-1", a, b); break;
    default: out[0] = '\0'; break;                                  /* blank */
    }
}

static int all_values(struct val *v)
{
    int s, r, c, n = 0;

    for (s = 0; s < sheet_count; s++)
        for (r = 0; r < MR; r++)
            for (c = 0; c < MC; c++)
                v[n++] = sheet_cell_on(s, r, c)->v;
    return n;
}

static int same_values(const struct val *a, const struct val *b, int n)
{
    int i;

    for (i = 0; i < n; i++)
        if (a[i].kind != b[i].kind
            || (a[i].kind == VAL_NUM && memcmp(&a[i].num, &b[i].num, sizeof a[i].num) != 0))
            return 0;
    return 1;
}

static void minimal(void)
{
    static struct val mine[MS * MR * MC], full[MS * MR * MC];
    char text[64], what[96];
    const char *msg;
    int i, s, r, c, n, pos, bad = 0, sum = 0, edits = 0;

    /* 1. random edits: each minimal recalc gives what a full one does */
    sheet_clear();
    sheet_order = 'N';
    sheet_ensure(MS - 1);
    for (i = 0; i < 3000; i++) {
        s = rnd(MS); r = rnd(MR); c = rnd(MC);
        random_entry(s, r, c, text, sizeof text);
        sheet_select(s);
        if (text[0] == '\0')
            sheet_blank(r, c);
        else if (sheet_enter(r, c, text, &msg, &pos) != 0) {
            snprintf(what, sizeof what, "minimal: enter %s", text);
            check(0, what);
            continue;
        }
        if (rnd(4) == 0)                /* sometimes several edits at once */
            continue;
        sheet_recalc();
        edits++;
        sum += sheet_evaluated;
        n = all_values(mine);
        sheet_recalc_all();
        all_values(full);
        if (!same_values(mine, full, n) || sheet_circular)
            bad++;
    }
    sheet_select(0);
    snprintf(what, sizeof what, "minimal: %d recalcs, all as a full one", edits);
    check(bad == 0, what);
    check(sum < edits * sheet_formulas / 2, "minimal: computes far less than everything");

    /* 2. a long chain: a change at the end computes one formula, at the
     *    start all of them; a change to an equal value stops at once */
    sheet_clear();
    sheet_order = 'N';
    put("A1", "1");
    for (i = 2; i <= 200; i++) {
        snprintf(what, sizeof what, "A%d", i);
        snprintf(text, sizeof text, "+A%d+1", i - 1);
        put(what, text);
    }
    put("B1", "+A200*2");
    sheet_recalc();
    check(sheet_formulas == 201 && numat("B1") == 400, "minimal: chain set up");
    put("B1", "+A200*3");
    sheet_recalc();
    check(sheet_evaluated == 1 && numat("B1") == 600, "minimal: the last formula alone");
    put("A1", "2");
    sheet_recalc();
    check(sheet_evaluated == 201 && numat("B1") == 603, "minimal: the whole chain");
    put("A100", "+1+A99");          /* rewritten, same value */
    sheet_recalc();
    check(sheet_evaluated == 1, "minimal: an identical value cuts the chain off");
    sheet_recalc_all();
    check(sheet_evaluated == 201, "minimal: '!' computes everything");

    /* 3. what isn't a formula still counts: a label in a counted range */
    put("C1", "@COUNT(D1...D3)");
    put("D1", "5");
    put("D2", "0");
    sheet_recalc();
    check(numat("C1") == 2, "minimal: @COUNT of numbers");
    put("D2", "\"text");
    sheet_recalc();
    check(numat("C1") == 1, "minimal: a label is noticed");
    sheet_blank(0, 3);
    sheet_recalc();
    check(numat("C1") == 0, "minimal: so is a blanked cell");

    /* 4. references to another sheet */
    sheet_ensure(1);
    put_on(1, "A1", "+A:B1*10");
    sheet_recalc();
    check(at_on(1, "A1")->v.num == 6030, "minimal: another sheet set up");
    put("A1", "1");
    sheet_recalc();
    check(at_on(1, "A1")->v.num == 6000, "minimal: reaches another sheet");

    /* 5. a cycle, and then not: the result is still right */
    sheet_clear();
    sheet_order = 'N';
    put("A1", "+A2");
    put("A2", "+A1+1");
    sheet_recalc();
    check(sheet_circular, "minimal: a new cycle is noticed");
    put("A2", "5");
    sheet_recalc();
    check(!sheet_circular && numat("A1") == 5, "minimal: and its end too");

    /* 6. structure and settings start again from the top */
    put("B1", "+A1*2");
    sheet_recalc();
    sheet_insert('R', 0, &msg);
    sheet_recalc();
    check(sheet_evaluated == sheet_formulas && numat("B2") == 10, "minimal: full after /IR");
    put("A2", "6");
    sheet_recalc();
    check(sheet_evaluated == 2 && numat("B2") == 12, "minimal: and minimal again after");
    sheet_prec = 'A';
    sheet_recalc();
    check(sheet_evaluated == sheet_formulas, "minimal: full after /GP");
    sheet_prec = 'L';
    sheet_order = 'C';
    sheet_recalc();
    check(sheet_evaluated == sheet_formulas, "minimal: column order computes all");
    sheet_order = 'N';

    /* 7. /AT with minimal recalcs gives what it gave before */
    sheet_clear();
    sheet_order = 'N';
    put("B1", "2");
    put("B2", "+B1*10");
    put("B3", "+B2+B1");
    put("C9", "+B3*0+7");           /* not reached by B1 through a value */
    put("E1", "+B3");
    put("D2", "1"); put("D3", "2"); put("D4", "3");
    n = sheet_table(0, 3, 3, 4, 0, 1, -1, -1, &msg);
    check(n == 3 && numat("E2") == 11 && numat("E3") == 22 && numat("E4") == 33,
          "minimal: /AT results");
    check(numat("B3") == 22 && numat("C9") == 7, "minimal: /AT puts the sheet back");
    sheet_recalc_all();
    check(numat("B3") == 22 && numat("E2") == 11, "minimal: and a full recalc agrees");
    sheet_clear();
}

int main(int argc, char **argv)
{
    int i;

    /* arithmetic: strictly left to right, like VisiCalc */
    num("1+2", 3);
    num("2+3*4", 20);
    num("2+(3*4)", 14);
    num("-2^2", 4);
    num("10/4", 2.5);
    num("2^10", 1024);
    num("1.5E3", 1500);
    num(".5+.25", 0.75);
    num("  7  -  2 ", 5);
    kind("1/0", VAL_ERR);
    kind("@SQRT(-1)", VAL_ERR);
    kind("@LN(0)", VAL_ERR);

    /* references */
    put("A1", "10");
    put("A2", "20");
    put("A3", "30");
    put("B1", "Hello");             /* label */
    put("B2", "\"123");             /* forced label */
    num("+A1+A2", 30);
    num("A3/A1", 3);
    num("+B1+1", 1);                /* labels count as 0 */
    num("+Z99", 0);                 /* empty counts as 0 */
    num("+a1*2", 20);

    /* list functions */
    num("@SUM(A1...A3)", 60);
    num("@SUM(A1.A3)", 60);
    num("@SUM(A1:A3, 5, A1)", 75);
    num("@SUM(A3...A1)", 60);       /* reversed range */
    num("@MIN(A1...A3)", 10);
    num("@MAX(A1...A3)", 30);
    num("@COUNT(A1...B3)", 3);      /* labels and blanks not counted */
    num("@AVERAGE(A1...A3)", 20);
    kind("@AVERAGE(C1...C9)", VAL_ERR);
    num("@SUM()", 0);

    /* constants, NA and ERROR propagation */
    num("@PI", 3.14159265358979323846);
    num("@ABS(-3)", 3);
    num("@INT(-3.7)", -3);
    num("@INT(3.7)", 3);
    kind("@NA", VAL_NA);
    kind("@NA+1", VAL_NA);
    kind("@ERROR*0", VAL_ERR);
    kind("@NA+@ERROR", VAL_ERR);
    put("A4", "@NA");
    kind("@SUM(A1...A4)", VAL_NA);

    /* NPV: 100/(1.1) + 100/(1.1^2) */
    put("C1", "100");
    put("C2", "100");
    num("@NPV(.1,C1...C2)", 100 / 1.1 + 100 / 1.21);

    /* LOOKUP: thresholds in D, results in E */
    put("D1", "0");    put("E1", "1");
    put("D2", "100");  put("E2", "2");
    put("D3", "500");  put("E3", "3");
    num("@LOOKUP(50,D1...D3)", 1);
    num("@LOOKUP(100,D1...D3)", 2);
    num("@LOOKUP(9999,D1...D3)", 3);
    kind("@LOOKUP(-1,D1...D3)", VAL_NA);
    kind("@LOOKUP(1,D1...E3)", VAL_ERR);   /* 2-D range */

    /* recalculation: A1 was computed while A2 was still empty */
    sheet_clear();
    put("A1", "+A2*2");
    put("A2", "5");
    sheet_recalc();
    total++;
    if (at("A1")->v.num != 10) {
        printf("FAIL  recalc A1 = %g, want 10\n", at("A1")->v.num);
        failures++;
    }

    /* syntax errors */
    syntax_error("1+");
    syntax_error("(1+2");
    syntax_error("1+2)");
    syntax_error("@FOO(1)");
    syntax_error("@SUM(A1...)");
    syntax_error("+BL1");
    syntax_error("+A255");
    syntax_error("1 2");
    syntax_error("@NPV(1,2)");

    /* number formatting */
    fmt(0, 8, "0");
    fmt(42, 8, "42");
    fmt(-42, 8, "-42");
    fmt(1.0 / 3, 8, "0.333333");
    fmt(2.5, 8, "2.5");
    fmt(12345678, 8, "12345678");
    fmt(123456789, 8, "1.2346e8");
    fmt(0.0000001, 8, "1e-7");
    fmt(-0.0, 8, "0");
    fmt(1e300, 3, ">>>");

    /* display formats */
    sheet_clear();
    put("A1", "1234.567");
    put("A2", "Name");
    shown("A1", 0,   "1234.567", 1);
    shown("A1", 'I', "1235", 1);
    shown("A1", '$', "1234.57", 1);
    shown("A1", 'L', "1234.567", 0);
    shown("A2", 'R', "Name", 1);
    put("A3", "3.9");
    shown("A3", '*', "***", 0);
    put("A4", "-0.001");
    shown("A4", '$', "0.00", 1);
    shown("A4", 'I', "0", 1);
    put("A5", "123456789");
    shown("A5", '$', ">>>>>>>>", 1);

    /* global format applies when the cell has none */
    sheet_set_format(0, 0, 0);
    sheet_gfmt = '$';
    shown("A1", 0, "1234.57", 1);
    sheet_gfmt = 'G';

    /* save / load round trip */
    roundtrip();

    natural_order();

    insert_delete();

    iteration();
    tables();
    language();
    replicate();
    sheets();
    minimal();

    for (i = 1; i < argc; i++)
        check_example(argv[i]);

    printf("%d/%d passed\n", total - failures, total);
    return failures != 0;
}
