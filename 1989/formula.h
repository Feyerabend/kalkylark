/*
 * formula.h - the formula language, VisiCalc's with 1-2-3's additions.
 *
 * Operators + - * / ^ run strictly left to right (2+3*4 is 20), as in
 * VisiCalc, unless the sheet has /GPA: then * and / bind tighter than
 * + and -, and ^ tighter still (2+3*4 is 14), as in Lotus 1-2-3.
 * Comparisons = <> < > <= >= give 1 or 0; #NOT#, #AND#, #OR# combine them.
 * References: A1 .. BK254, with $ for absolute ($A$1, $A1, A$1), and a
 * sheet in front for another sheet of the workbook (C:A1, C:$A$1).
 * Ranges: A1...A9 (also A1.A9, A1..A9, A1:A9); A:B3...D:B3 spans sheets.
 * Functions: @SUM @MIN @MAX @COUNT @AVERAGE @NPV @LOOKUP @ABS @INT @SQRT
 *            @EXP @LN @LOG10 @SIN @COS @TAN @ASIN @ACOS @ATAN @PI @NA @ERROR
 *            @IF @TRUE @FALSE @ISNA @ISERR @MOD @ROUND
 */
#ifndef KALK_FORMULA_H
#define KALK_FORMULA_H

#include "sheet.h"

/* Syntax check. Returns 0, or -1 with a message and the error offset. */
int formula_check(const char *s, const char **msg, int *pos);

/* Evaluate against the current cell values (no recursion into cells). */
struct val formula_eval(const char *s);

/* Call fn for every cell the formula may read, with its sheet: single
 * references, every cell of a range, and for @LOOKUP the row/column its
 * result comes from. Cells can be reported more than once. A formula
 * without sheet names reads sheet_cur. */
typedef void (*formula_ref_fn)(int sheet, int row, int col, void *ctx);
void formula_refs(const char *s, formula_ref_fn fn, void *ctx);

/* The formula rewritten for rows (axis 'R') or columns ('C') inserted or
 * deleted: n > 0 inserts n before index at, n < 0 deletes -n from at on.
 * References past the change move with their cells; a range grows or
 * shrinks; a reference to a deleted cell becomes @ERROR. Returns a new
 * string to free, or NULL if out of memory.
 * formula_shift_on is for a formula on sheet_cur when the rows or columns
 * of another sheet change; formula_shift when those of sheet_cur do.
 * Axis 'S' inserts or deletes sheets: only references that name a sheet
 * move, and the sheet argument is not used. */
char *formula_shift(const char *s, int axis, int at, int n);
char *formula_shift_on(const char *s, int sheet, int axis, int at, int n);

/* The formula as copied dr rows down and dc columns right: relative
 * references move with it, absolute parts ($) stay. A reference that
 * would leave the sheet becomes @ERROR. Returns a new string to free,
 * or NULL if out of memory. */
char *formula_move(const char *s, int dr, int dc);

#endif
