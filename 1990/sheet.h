/*
 * sheet.h - cells, coordinates and recalculation.
 *
 * A workbook of up to SHEET_MAX sheets, A to Z, as in Lotus 1-2-3
 * Release 3. Most calls work on the current sheet, sheet_cur; formulas
 * reach the others with references such as B:C4.
 */
#ifndef KALK_SHEET_H
#define KALK_SHEET_H

#include <stddef.h>

#define SHEET_COLS 63       /* A .. BK, as in the original */
#define SHEET_ROWS 254
#define SHEET_MAX  26       /* sheets A .. Z */

enum val_kind { VAL_NUM, VAL_NA, VAL_ERR };

struct val {
    enum val_kind kind;
    double num;             /* meaningful when kind == VAL_NUM */
};

enum cell_type { CELL_EMPTY, CELL_LABEL, CELL_VALUE };

struct cell {
    enum cell_type type;
    char fmt;               /* display format, 0 = global (see below) */
    char *text;             /* label text, or the formula as entered */
    struct val v;           /* last computed value */
};

/*
 * Display formats, as in VisiCalc's /F:
 *   G general   I integer   $ two decimals   L left   R right   * bar graph
 * A cell with fmt 0 ("D", default) uses the global format (/GF).
 */
#define FORMATS "GI$LR*"
int  sheet_valid_format(int f);
void sheet_set_format(int row, int col, int fmt);

extern int sheet_colw;      /* global column width (/GC), VisiCalc style */
extern int sheet_gfmt;      /* global format (/GF) */
extern int sheet_dirty;     /* changed since last save/load */
#define COLW_MIN 3
#define COLW_MAX 40

/* Column index -> "A".."BK". out must hold at least 3 chars + NUL. */
const char *col_name(int col, char *out);

/* Parse "B12" (case-insensitive) into 0-based row/col. Returns 0 on success. */
int parse_coord(const char *s, int *row, int *col);

const struct cell *sheet_cell(int row, int col);

/* ---- sheets ---------------------------------------------------------- */

extern int sheet_count;     /* sheets in the workbook, 1 .. SHEET_MAX */
extern int sheet_cur;       /* the one being worked on, 0 .. count-1 */

/* "A:", "B:" ... the prefix a reference to sheet s carries. */
const char *sheet_name(int s);

/* A cell on any sheet, or NULL if there is no sheet s. */
const struct cell *sheet_cell_on(int s, int row, int col);

/* Make sheet s current. Returns 0, or -1 if there is no such sheet. */
int sheet_select(int s);

/* Insert an empty sheet before sheet at (at == sheet_count appends), or
 * delete sheet at, as 1-2-3's /Worksheet Insert Sheet and Delete Sheet.
 * References that name a sheet move with it; one to a deleted sheet
 * becomes @ERROR; references without a sheet are not touched. The new
 * sheet becomes current. Return 0, or -1 with a message. The caller
 * recalculates. */
int sheet_insert_sheet(int at, const char **msg);
int sheet_delete_sheet(int at, const char **msg);

/* Make sure sheets up to s exist, appending empty ones without moving any
 * reference (for loading). Returns 0, or -1 if s is out of range. */
int sheet_ensure(int s);

/* Does a typed entry starting with ch become a value (else a label)? */
int sheet_is_value_start(int ch);

/* Store an entry. A leading '"' forces a label. On a syntax error returns
 * -1 and sets *msg and *pos (offset into input); the cell is unchanged. */
int sheet_enter(int row, int col, const char *input, const char **msg, int *pos);

void sheet_blank(int row, int col);
void sheet_clear(void);

/* Insert an empty row (axis 'R') or column ('C') before index at, or
 * delete the one at index at, as VisiCalc's /I and /D. Formulas are
 * rewritten so they still read the same cells (see formula_shift).
 * Insert refuses if the last row or column has contents, which would be
 * pushed off the sheet. Return 0, or -1 with a message. The caller
 * recalculates. */
int sheet_insert(int axis, int at, const char **msg);
int sheet_delete(int axis, int at, const char **msg);

/* Copy the block r1,c1 .. r2,c2 (/R, Replicate) into the target range
 * tr1,tc1 .. tr2,tc2: as many copies as fit, side by side, and at least
 * one, with its top-left corner at tr1,tc1. A single cell fills the whole
 * target; a column fills a row of copies. Formulas are rewritten with
 * formula_move, formats come along, and empty cells blank their target.
 * Returns the number of cells written, or -1 with a message. The caller
 * recalculates. */
int sheet_copy(int r1, int c1, int r2, int c2,
               int tr1, int tc1, int tr2, int tc2, const char **msg);

/* The same, from the current sheet onto each of the sheets ts1 .. ts2,
 * as 1-2-3's /Copy with a three-dimensional target. References without a
 * sheet follow the copy to its sheet; those with one stay. */
int sheet_copy_to(int r1, int c1, int r2, int c2, int ts1, int ts2,
                  int tr1, int tc1, int tr2, int tc2, const char **msg);

/* Recalculate every formula on every sheet.
 *   'C', 'R'  one pass in column or row order, exactly like VisiCalc,
 *             sheet after sheet: forward references, also to a later
 *             sheet, may need another pass ('!').
 *   'N'       natural order, like Lotus 1-2-3: precedents first, so one
 *             recalc is always enough unless there is a circular reference,
 *             which sets sheet_circular. */
extern int sheet_order;
extern int sheet_circular;

/* Operator precedence (/GP): 'L' left to right, as VisiCalc (the default,
 * so older sheets keep their results), or 'A' algebraic, as 1-2-3. */
extern int sheet_prec;

/* Minimal recalculation (1990). In natural order the workbook keeps a
 * dependency graph: for every cell, the formulas that read it. A change
 * marks the cell, and sheet_recalc() computes only what the marked cells
 * reach, and of that only what needs it: a formula whose inputs all came
 * out identical keeps its value without being computed. The results are
 * exactly those of a full recalculation. sheet_recalc_all() is the full
 * one ('!'): it rebuilds the graph and computes every formula, as does any
 * recalc after an insert, a delete, a new setting or a circular sheet.
 * Column and row order keep no graph and always compute everything.
 * sheet_evaluated is the number of formulas the last recalc computed
 * (each pass counted), sheet_formulas the number there are. */
void sheet_recalc(void);
void sheet_recalc_all(void);
extern int sheet_formulas;
extern int sheet_evaluated;

/* Iteration (/GI), as in Lotus 1-2-3's iteration count: up to sheet_iter
 * passes per recalculation (1 = a single pass, the default). In natural
 * order only the formulas on or downstream of a cycle are repeated; in
 * column or row order the whole sweep is. Either way the passes stop as
 * soon as one changes nothing, and sheet_settled says whether that
 * happened. sheet_passes is the number of passes the last recalc made. */
#define ITER_MAX 99
extern int sheet_iter;
extern int sheet_settled;
extern int sheet_passes;

/* Parse a range such as "A5...C10" (also A5.C10, A5..C10, A5:C10) or a
 * single coordinate into a normalised top-left / bottom-right corner.
 * Returns 0 on success. */
int sheet_parse_range(const char *s, int *r1, int *c1, int *r2, int *c2);

/* The same with sheets: "B:A5...C10", "A:B3..D:B3". A corner without a
 * sheet is on sheet_cur, a second corner without one is on the first
 * corner's sheet. The sheets must exist. Returns 0 on success. */
int sheet_parse_area(const char *s, int *s1, int *r1, int *c1,
                     int *s2, int *r2, int *c2);

/*
 * What-if table, as Lotus 1-2-3's /Data Table. The range r1,c1 .. r2,c2
 * has input values down its left column. With one input cell (in2r < 0)
 * its top row holds the formulas to watch: each body cell gets the value
 * of the formula above it when the input cell holds the value to its
 * left. With two input cells the top row holds values for the second
 * input, and the top-left corner the one formula to watch.
 * Each case is a full recalculation; the results are stored as plain
 * numbers, the input cells are put back, and the sheet is recalculated.
 * Returns the number of results, or -1 with a message.
 */
int sheet_table(int r1, int c1, int r2, int c2,
                int in1r, int in1c, int in2r, int in2c, const char **msg);

/* The last table, as typed, kept with the workbook so /AT can repeat it:
 * kind '1' or '2' (0 = none), the sheet it is on, the range and the input
 * cell(s). Saved as "/AT 2 D1...H6 B2 B3" among its sheet's cells. It is
 * text, so /I and /D don't move it; inserting a sheet before it does. */
struct table_spec {
    int kind, sheet;
    char range[32], in1[8], in2[8];
};
extern struct table_spec sheet_tbl;

/* Text to show for a cell in a column of the given width;
 * *right is set when it should be right-aligned. */
void cell_display(const struct cell *c, int width, char *out, size_t size, int *right);

/* Save to / load from a Kalkylark text file. Return 0, or -1 with a
 * message in err. Loading replaces the whole workbook. */
int sheet_save(const char *path, char *err, size_t errsize);
int sheet_load(const char *path, char *err, size_t errsize);

/* General number format: the most precise form that fits in width. */
void format_number(double v, int width, char *out, size_t size);

#endif
