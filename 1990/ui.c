/*
 * ui.c - screen layout and key handling, modelled on VisiCalc:
 *
 *   line 1  status:  current cell (with its sheet, A:B3) and contents
 *   line 2  prompt:  command menus, "Label"/"Value", messages
 *   line 3  entry:   the line being typed
 *   line 4  inverse-video column border
 *   rest    inverse-video row numbers + the grid; the corner shows
 *           the sheet, which Tab and Shift-Tab (or Ctrl-PgDn, Ctrl-PgUp)
 *           change, as in Lotus 1-2-3 Release 3
 *
 * In natural order the status line also shows how many formulas the last
 * recalculation computed, of how many there are: an edit computes only
 * what it reaches. '!' computes them all.
 *
 * The whole screen is rebuilt into one buffer and written with a single
 * write(), which is cheap at terminal sizes and never flickers.
 */
#define _POSIX_C_SOURCE 200809L

#include "ui.h"
#include "sheet.h"
#include "term.h"
#include "theme.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define TOP_LINES    4      /* status, prompt, entry, column border */
#define GUTTER       4      /* row-number column: "254 " */
#define ENTRY_MAX    250

static int cur_row, cur_col;        /* cell cursor */
static int top_row, left_col;       /* first visible row/column */
static int scr_rows, scr_cols;

static int pointing;                /* pointer replaces the cursor while */
static int ptr_row, ptr_col;        /* building a formula with arrow keys */
static int ptr_sheet;               /* ... possibly on another sheet */

static char msg[160];               /* prompt line */
static const char *entry;           /* entry line, NULL when idle */

static void set_msg(const char *s)
{
    snprintf(msg, sizeof msg, "%s", s);
}

/* Write s into a field of the given width: align 0 left, 1 centre, 2 right. */
static void put_field(const char *s, int width, int align)
{
    int len = (int)strlen(s), pad, i;

    if (width <= 0)
        return;
    if (len > width)
        len = width;
    pad = width - len;
    if (align == 1)
        pad /= 2;
    else if (align == 0)
        pad = 0;
    for (i = 0; i < pad; i++)
        term_putc(' ');
    term_write(s, (size_t)len);
    for (i = pad + len; i < width; i++)
        term_putc(' ');
}

static int visible_cols(void)
{
    int n = (scr_cols - GUTTER) / sheet_colw;
    return n < 1 ? 1 : n;
}

static int visible_rows(void)
{
    int n = scr_rows - TOP_LINES;
    return n < 1 ? 1 : n;
}

/* The highlighted cell: the pointer while pointing, else the cursor. */
static int hl_row(void) { return pointing ? ptr_row : cur_row; }
static int hl_col(void) { return pointing ? ptr_col : cur_col; }

/* The sheet on screen: the pointer's while pointing, else the current. */
static int view_sheet(void) { return pointing ? ptr_sheet : sheet_cur; }

/* Tab and Ctrl-PgDn go to the next sheet, Shift-Tab and Ctrl-PgUp back. */
static int sheet_key(int k)
{
    if (k == '\t' || k == KEY_CPGDN)
        return 1;
    if (k == KEY_BTAB || k == KEY_CPGUP)
        return -1;
    return 0;
}

static void scroll_into_view(void)
{
    int nc = visible_cols(), nr = visible_rows();
    int r = hl_row(), c = hl_col();

    if (c < left_col)
        left_col = c;
    if (c >= left_col + nc)
        left_col = c - nc + 1;
    if (r < top_row)
        top_row = r;
    if (r >= top_row + nr)
        top_row = r - nr + 1;
}

static void draw_status(void)
{
    const struct cell *cl = sheet_cell(cur_row, cur_col);
    char b[ENTRY_MAX + 32], name[4];
    int len;

    term_move(0, 0);
    theme_use(ROLE_BRIGHT);
    len = snprintf(b, sizeof b, " %s%s%d", sheet_name(sheet_cur),
                   col_name(cur_col, name), cur_row + 1);
    if (cl->fmt)
        len += snprintf(b + len, sizeof b - (size_t)len, " /F%c", cl->fmt);
    if (cl->type == CELL_LABEL)
        snprintf(b + len, sizeof b - (size_t)len, " (L) %s", cl->text);
    else if (cl->type == CELL_VALUE)
        snprintf(b + len, sizeof b - (size_t)len, " (V) %s", cl->text);
    put_field(b, scr_cols, 0);
    len = (int)strlen(b);
    /* right side: [CIRC|ITER] order KALKYLARK. CIRC is a circle still
     * moving; ITER one that iteration has settled. */
    if (scr_cols > len + 20) {
        term_move(0, scr_cols - 19);
        theme_use(ROLE_BRIGHT);
        term_puts(!sheet_circular ? "    " : sheet_settled ? "ITER" : "CIRC");
        theme_use(ROLE_DIM);
        term_move(0, scr_cols - 13);
        term_putc(sheet_order);
        term_move(0, scr_cols - 10);
        term_puts("KALKYLARK");
    }
    /* how many formulas the last recalc computed, of how many: in natural
     * order a change computes only what it reaches */
    if (sheet_order == 'N' && scr_cols > len + 32) {
        snprintf(b, sizeof b, "%d/%d", sheet_evaluated, sheet_formulas);
        term_move(0, scr_cols - 31);
        theme_use(ROLE_DIM);
        put_field(b, 11, 2);    /* right-aligned */
    }
}

static void draw_entry(void)
{
    size_t len, room;
    const char *s;

    term_move(2, 0);
    if (entry) {
        /* keep the end of a long entry in view */
        room = scr_cols > 2 ? (size_t)scr_cols - 2 : 1;
        len = strlen(entry);
        s = len > room ? entry + (len - room) : entry;
        theme_use(ROLE_BRIGHT);
        term_puts(s);
        theme_use(ROLE_CURSOR);
        term_putc(' ');
    }
    theme_use(ROLE_NORMAL);
    term_clear_eol();
}

static void draw_grid(void)
{
    char b[64], name[4];
    int nc = visible_cols(), nr = visible_rows(), x, y, r, c, right;

    term_move(3, 0);
    theme_use(ROLE_BORDER);
    snprintf(b, sizeof b, "%c", 'A' + view_sheet());
    put_field(b, GUTTER, 1);
    for (x = 0; x < nc && left_col + x < SHEET_COLS; x++)
        put_field(col_name(left_col + x, name), sheet_colw, 1);
    theme_use(ROLE_NORMAL);
    term_clear_eol();

    for (y = 0; y < nr; y++) {
        r = top_row + y;
        term_move(TOP_LINES + y, 0);
        if (r < SHEET_ROWS) {
            theme_use(ROLE_BORDER);
            snprintf(b, sizeof b, "%d", r + 1);
            put_field(b, GUTTER - 1, 2);
            term_putc(' ');
            for (x = 0; x < nc && left_col + x < SHEET_COLS; x++) {
                c = left_col + x;
                theme_use(r == hl_row() && c == hl_col() ? ROLE_CURSOR : ROLE_NORMAL);
                cell_display(sheet_cell_on(view_sheet(), r, c), sheet_colw - 1,
                             b, sizeof b, &right);
                if (right) {
                    put_field(b, sheet_colw - 1, 2);  /* one space before next column */
                    term_putc(' ');
                } else {
                    put_field(b, sheet_colw, 0);
                }
            }
        }
        theme_use(ROLE_NORMAL);
        term_clear_eol();
    }
}

static void draw(void)
{
    term_size(&scr_rows, &scr_cols);
    scroll_into_view();
    draw_status();

    term_move(1, 0);
    theme_use(ROLE_NORMAL);
    put_field(msg, scr_cols, 0);

    draw_entry();
    draw_grid();
    term_flush();
}

/* Show a prompt and wait for one key (uppercased); redraws on resize. */
static int ask_key(const char *prompt)
{
    int k;

    set_msg(prompt);
    do {
        draw();
        k = term_getkey();
    } while (k == KEY_RESIZE);
    set_msg("");
    return k < 128 ? toupper(k) : k;
}

/* Edit a line on the entry line, starting from buf's current contents:
 * Enter accepts it, typing replaces it, Backspace edits it. A '.' or ':'
 * keeps it and goes on, so a cell is extended into a range: D6...F6.
 * Returns 1 on Enter, 0 if cancelled. */
static int ask_line(const char *prompt, char *buf, size_t size)
{
    size_t n = strlen(buf);
    int k, fresh = n > 0;

    set_msg(prompt);
    entry = buf;
    for (;;) {
        draw();
        k = term_getkey();
        if (k == KEY_ENTER)
            break;
        if (k == KEY_ESC || k == KEY_CTRL('c') || k == KEY_EOF) {
            buf[0] = '\0';
            break;
        }
        if (k == KEY_BACKSPACE) {
            fresh = 0;
            if (n > 0)
                buf[--n] = '\0';
        } else if (k >= 32 && k < 127) {
            if (fresh && k != '.' && k != ':')
                n = 0;
            fresh = 0;
            if (n + 1 < size) {
                buf[n++] = (char)k;
                buf[n] = '\0';
            }
        }
    }
    entry = NULL;
    set_msg("");
    return k == KEY_ENTER;
}

static void clamp(int *row, int *col)
{
    if (*row < 0) *row = 0;
    if (*row >= SHEET_ROWS) *row = SHEET_ROWS - 1;
    if (*col < 0) *col = 0;
    if (*col >= SHEET_COLS) *col = SHEET_COLS - 1;
}

static void move_by(int dr, int dc)
{
    cur_row += dr;
    cur_col += dc;
    clamp(&cur_row, &cur_col);
}

/* Arrow-key deltas; returns 0 if k isn't an arrow. */
static int arrow(int k, int *dr, int *dc)
{
    *dr = *dc = 0;
    switch (k) {
    case KEY_UP:    *dr = -1; return 1;
    case KEY_DOWN:  *dr = 1;  return 1;
    case KEY_LEFT:  *dc = -1; return 1;
    case KEY_RIGHT: *dc = 1;  return 1;
    }
    return 0;
}

static int commit(const char *buf)
{
    const char *err;
    int pos;
    char m[160];

    if (sheet_enter(cur_row, cur_col, buf, &err, &pos) < 0) {
        snprintf(m, sizeof m, "Error: %s (at column %d)", err, pos + 1);
        set_msg(m);
        return 0;
    }
    sheet_recalc();
    return 1;
}

/*
 * Typing into a cell. The first key decides Label or Value. In a value,
 * after an operator, '(' or ',', the arrow keys point at a cell and insert
 * its coordinate; '.' while pointing makes a range (A1...). Tab and
 * Shift-Tab take the pointer to another sheet, and the coordinate gets
 * the sheet (B:A1). Otherwise an arrow enters the cell and moves, like
 * Enter plus a step.
 */
static void cell_entry(int first)
{
    char buf[ENTRY_MAX + 1], name[4];
    size_t n = 0, ref_at = 0;
    int k, dr, dc, ds, value = sheet_is_value_start(first);
    int have_ptr = 0, base = sheet_cur, dots_sheet = sheet_cur;

    buf[n++] = (char)first;
    buf[n] = '\0';
    entry = buf;
    pointing = 0;

    for (;;) {
        if (msg[0] == '\0' || strncmp(msg, "Error", 5) != 0)
            set_msg(pointing ? "Value: point at a cell"
                             : value ? "Value" : "Label");
        draw();
        k = term_getkey();
        if (k != KEY_RESIZE && strncmp(msg, "Error", 5) == 0)
            set_msg("");

        dr = dc = 0;
        if ((ds = sheet_key(k)) != 0 || arrow(k, &dr, &dc)) {
            if (value && (pointing || strchr("+-*/^(,.<>=#", buf[n - 1]))) {
                if (!pointing) {
                    pointing = 1;
                    ref_at = n;
                    /* after "...", a cell without a sheet is on the
                     * first corner's sheet; elsewhere on this one */
                    base = n >= 3 && memcmp(buf + n - 3, "...", 3) == 0
                           ? dots_sheet : sheet_cur;
                    if (!have_ptr) {
                        ptr_row = cur_row;
                        ptr_col = cur_col;
                        ptr_sheet = sheet_cur;
                    }
                }
                have_ptr = 1;
                ptr_row += dr;
                ptr_col += dc;
                clamp(&ptr_row, &ptr_col);
                if (ptr_sheet + ds >= 0 && ptr_sheet + ds < sheet_count)
                    ptr_sheet += ds;
                n = ref_at;
                n += (size_t)snprintf(buf + n, sizeof buf - n, "%s%s%d",
                                      ptr_sheet != base ? sheet_name(ptr_sheet) : "",
                                      col_name(ptr_col, name), ptr_row + 1);
                if (n > ENTRY_MAX)
                    n = ENTRY_MAX;
                continue;
            }
            if (ds != 0)
                continue;       /* Tab only points */
            pointing = 0;
            if (commit(buf)) {
                move_by(dr, dc);
                break;
            }
            continue;
        }

        switch (k) {
        case KEY_ENTER:
            pointing = 0;
            if (commit(buf))
                goto done;
            break;
        case KEY_ESC:
        case KEY_CTRL('c'):
        case KEY_EOF:
            goto done;
        case KEY_BACKSPACE:
            pointing = 0;
            buf[--n] = '\0';
            if (n == 0)
                goto done;
            break;
        case KEY_RESIZE:
            theme_use(ROLE_NORMAL);
            term_clear();
            break;
        default:
            if (k < 32 || k >= 127)
                break;
            if (pointing && k == '.') {
                if (n + 3 <= ENTRY_MAX) {
                    memcpy(buf + n, "...", 4);
                    n += 3;
                }
                dots_sheet = ptr_sheet;
                pointing = 0;
                break;
            }
            dots_sheet = sheet_cur;
            pointing = 0;
            if (n < ENTRY_MAX) {
                buf[n++] = (char)k;
                buf[n] = '\0';
            }
            break;
        }
    }
done:
    pointing = 0;
    entry = NULL;
    if (strncmp(msg, "Error", 5) != 0)
        set_msg("");
}

/* After an explicit recalc, say how the iteration went. */
static void report_passes(void)
{
    char m[80];

    if (sheet_iter <= 1)
        return;
    if (sheet_settled)
        snprintf(m, sizeof m, "Settled after %d pass%s", sheet_passes,
                 sheet_passes == 1 ? "" : "es");
    else
        snprintf(m, sizeof m, "Still changing after %d passes", sheet_passes);
    set_msg(m);
}

static int is_cancel(int k)
{
    return k == KEY_ESC || k == KEY_BACKSPACE || k == KEY_CTRL('c');
}

static void cmd_goto(void)
{
    char buf[16];
    int s1, r1, c1, s2, r2, c2;

    buf[0] = '\0';
    if (!ask_line("Go to: Coordinate", buf, sizeof buf) || buf[0] == '\0')
        return;
    if (sheet_parse_area(buf, &s1, &r1, &c1, &s2, &r2, &c2) == 0
        && s1 == s2 && r1 == r2 && c1 == c2) {
        sheet_select(s1);
        cur_row = r1;
        cur_col = c1;
    } else {
        set_msg("Error: not a coordinate (A1 .. BK254, or C:A1 on sheet C)");
    }
}

/* To the next or previous sheet, at the same cell. */
static void go_sheet(int ds)
{
    if (sheet_select(sheet_cur + ds) != 0)
        set_msg(ds > 0 ? "Last sheet: /WI inserts one" : "First sheet");
}

/* /W: Worksheet, 1-2-3's name for the sheets of a workbook. */
static void cmd_worksheet(void)
{
    char m[80];
    const char *err;
    int k = ask_key("Worksheet: I (insert sheet) D (delete sheet)");

    if (k == 'I') {
        k = ask_key("Insert sheet: B (before this one) A (after it)");
        if (k != 'B' && k != 'A')
            return;
        if (sheet_insert_sheet(sheet_cur + (k == 'A'), &err) < 0) {
            snprintf(m, sizeof m, "Error: %s", err);
            set_msg(m);
            return;
        }
        sheet_recalc();
        snprintf(m, sizeof m, "Inserted sheet %c", 'A' + sheet_cur);
        set_msg(m);
    } else if (k == 'D') {
        snprintf(m, sizeof m, "Delete sheet %c: Hit ENTER to delete it", 'A' + sheet_cur);
        if (ask_key(m) != KEY_ENTER)
            return;
        if (sheet_delete_sheet(sheet_cur, &err) < 0) {
            snprintf(m, sizeof m, "Error: %s", err);
            set_msg(m);
            return;
        }
        sheet_recalc();
    } else if (!is_cancel(k)) {
        set_msg("Not implemented yet");
    }
}

static char filename[1024];         /* last file saved or loaded */

static int ask_filename(const char *prompt)
{
    return ask_line(prompt, filename, sizeof filename) && filename[0] != '\0';
}

static void cmd_save(void)
{
    char err[256], m[160];

    if (!ask_filename("Storage: Save file name"))
        return;
    if (access(filename, F_OK) == 0
        && ask_key("File exists: Type Y to overwrite") != 'Y')
        return;
    if (sheet_save(filename, err, sizeof err) == 0)
        snprintf(m, sizeof m, "Saved %s", filename);
    else
        snprintf(m, sizeof m, "Error: cannot save: %s", err);
    set_msg(m);
}

static void load_file(void)
{
    char err[256], m[160];

    if (sheet_load(filename, err, sizeof err) == 0) {
        snprintf(m, sizeof m, "Loaded %s", filename);
        cur_row = cur_col = top_row = left_col = 0;
    } else {
        snprintf(m, sizeof m, "Error: %s: %s", filename, err);
    }
    set_msg(m);
}

static void cmd_load(void)
{
    if (sheet_dirty && ask_key("Load: changes not saved. Type Y to continue") != 'Y')
        return;
    if (ask_filename("Storage: Load file name"))
        load_file();
}

static void cmd_format(int global)
{
    int k = ask_key(global ? "Global format: G I $ L R *"
                           : "Format: D G I $ L R *");

    if (is_cancel(k))
        return;
    if (!global && k == 'D')
        sheet_set_format(cur_row, cur_col, 0);
    else if (!sheet_valid_format(k))
        set_msg("Error: not a format");
    else if (global) {
        sheet_gfmt = k;
        sheet_dirty = 1;
    } else
        sheet_set_format(cur_row, cur_col, k);
}

static void cmd_colwidth(void)
{
    char buf[8], m[80];
    int w;

    snprintf(buf, sizeof buf, "%d", sheet_colw);
    snprintf(m, sizeof m, "Column width (%d..%d)", COLW_MIN, COLW_MAX);
    if (!ask_line(m, buf, sizeof buf))
        return;
    w = atoi(buf);
    if (w < COLW_MIN || w > COLW_MAX) {
        snprintf(m, sizeof m, "Error: width must be %d..%d", COLW_MIN, COLW_MAX);
        set_msg(m);
        return;
    }
    sheet_colw = w;
    sheet_dirty = 1;
    left_col = cur_col;     /* let scrolling settle from the cursor */
}

/* /GI: how many passes a recalculation may make (1 = no iteration). */
static void cmd_iterations(void)
{
    char buf[8], m[80];
    int n;

    snprintf(buf, sizeof buf, "%d", sheet_iter);
    snprintf(m, sizeof m, "Iterations per recalc (1..%d)", ITER_MAX);
    if (!ask_line(m, buf, sizeof buf))
        return;
    n = atoi(buf);
    if (n < 1 || n > ITER_MAX) {
        snprintf(m, sizeof m, "Error: iterations must be 1..%d", ITER_MAX);
        set_msg(m);
        return;
    }
    sheet_iter = n;
    sheet_dirty = 1;
    sheet_recalc();
    report_passes();
}

/* /GP: operator precedence, VisiCalc's left to right or 1-2-3's. */
static void cmd_precedence(void)
{
    int k = ask_key(sheet_prec == 'A'
        ? "Precedence: L (left to right, 2+3*4 is 20) A (algebraic, now)"
        : "Precedence: L (left to right, now) A (algebraic, 2+3*4 is 14)");

    if (k != 'L' && k != 'A') {
        if (!is_cancel(k))
            set_msg("Error: type L or A");
        return;
    }
    if (k != sheet_prec) {
        sheet_prec = k;
        sheet_dirty = 1;
    }
    sheet_recalc();
}

static void cmd_global(void)
{
    int k = ask_key("Global: C (width) F (format) I (iterations) O (order) P (precedence)");

    switch (k) {
    case 'C':
        cmd_colwidth();
        break;
    case 'F':
        cmd_format(1);
        break;
    case 'I':
        cmd_iterations();
        break;
    case 'P':
        cmd_precedence();
        break;
    case 'O':
        k = ask_key("Recalc order: R (by row) C (by column) N (natural)");
        if (k == 'R' || k == 'C' || k == 'N') {
            sheet_order = k;
            sheet_dirty = 1;
            sheet_recalc();
        }
        break;
    }
}

/* /I and /D: insert or delete the row or column at the cursor. Formulas
 * elsewhere are rewritten to follow the cells they read. */
static void cmd_rowcol(int del)
{
    char m[80], name[4];
    const char *err;
    int k = ask_key(del ? "Delete: R (row) C (column)"
                        : "Insert: R (row) C (column)");
    int at, rc;

    if (k != 'R' && k != 'C') {
        if (!is_cancel(k))
            set_msg("Error: type R or C");
        return;
    }
    at = k == 'R' ? cur_row : cur_col;
    if (del) {
        if (k == 'R')
            snprintf(m, sizeof m, "Delete row %d: Hit ENTER to confirm", cur_row + 1);
        else
            snprintf(m, sizeof m, "Delete column %s: Hit ENTER to confirm",
                     col_name(cur_col, name));
        if (ask_key(m) != KEY_ENTER)
            return;
    }
    rc = del ? sheet_delete(k, at, &err) : sheet_insert(k, at, &err);
    if (rc < 0) {
        snprintf(m, sizeof m, "Error: %s", err);
        set_msg(m);
        return;
    }
    sheet_recalc();
}

/*
 * /AT: a what-if table, after Lotus 1-2-3's /Data Table. The prompts
 * start from the last table (sheet_tbl, saved with the sheet), so
 * /AT and Enter, Enter, Enter compute it again after the model changed.
 */

static int ask_coord(const char *prompt, char *buf, size_t size, int *r, int *c)
{
    if (!ask_line(prompt, buf, size) || buf[0] == '\0')
        return 0;
    if (parse_coord(buf, r, c) != 0) {
        set_msg("Error: not a coordinate (A1 .. BK254)");
        return 0;
    }
    return 1;
}

static void cmd_table(void)
{
    char m[120];
    const char *err;
    int k, r1, c1, r2, c2, i1r, i1c, i2r = -1, i2c = -1, n;

    struct table_spec t = sheet_tbl;

    if (t.kind)
        snprintf(m, sizeof m, "Table: 1 (one input) 2 (two inputs)   Enter: %c again",
                 t.kind);
    else
        snprintf(m, sizeof m, "Table: 1 (one input) 2 (two inputs)");
    k = ask_key(m);
    if (k == KEY_ENTER && t.kind)
        k = t.kind;
    if (k != '1' && k != '2') {
        if (!is_cancel(k))
            set_msg("Error: type 1 or 2");
        return;
    }
    if (!ask_line(k == '1' ? "Table range: inputs down the left, formulas across the top"
                           : "Table range: formula in the corner, inputs down and across",
                  t.range, sizeof t.range) || t.range[0] == '\0')
        return;
    if (sheet_parse_range(t.range, &r1, &c1, &r2, &c2) != 0) {
        set_msg("Error: not a range (such as A5...C10)");
        return;
    }
    if (!ask_coord(k == '1' ? "Input cell" : "Input cell 1 (values down the left)",
                   t.in1, sizeof t.in1, &i1r, &i1c))
        return;
    if (k == '2' && !ask_coord("Input cell 2 (values across the top)",
                               t.in2, sizeof t.in2, &i2r, &i2c))
        return;
    t.kind = k;
    if (k == '1')
        t.in2[0] = '\0';
    if (memcmp(&t, &sheet_tbl, sizeof t) != 0) {
        sheet_tbl = t;
        sheet_dirty = 1;
    }
    set_msg("Table: computing...");
    draw();
    n = sheet_table(r1, c1, r2, c2, i1r, i1c, i2r, i2c, &err);
    if (n < 0)
        snprintf(m, sizeof m, "Error: %s", err);
    else
        snprintf(m, sizeof m, "Table: %d case%s, one recalculation each",
                 n, n == 1 ? "" : "s");
    set_msg(m);
}

/*
 * /R: Replicate, VisiCalc's name for copying, with 1-2-3's rule for
 * references: a relative reference moves with the copy, a $ part stays.
 * Either range may name a sheet; a target such as B:C3...D:C3 copies onto
 * every sheet from B to D, as 1-2-3 Release 3 did.
 */
static void cmd_replicate(void)
{
    char from[32], to[32], m[80], name[4];
    const char *err;
    int s1, r1, c1, s2, r2, c2, ts1, t1, u1, ts2, t2, u2, n, cur = sheet_cur;

    snprintf(from, sizeof from, "%s%d", col_name(cur_col, name), cur_row + 1);
    if (!ask_line("Replicate: source range", from, sizeof from) || from[0] == '\0')
        return;
    if (sheet_parse_area(from, &s1, &r1, &c1, &s2, &r2, &c2) != 0 || s1 != s2) {
        set_msg("Error: not a range on one sheet (such as B3, B3...B9 or B:B3)");
        return;
    }
    to[0] = '\0';
    if (!ask_line("Replicate: target range (top-left cell, or where to fill)",
                  to, sizeof to) || to[0] == '\0')
        return;
    if (sheet_parse_area(to, &ts1, &t1, &u1, &ts2, &t2, &u2) != 0) {
        set_msg("Error: not a range (such as C3, C3...H3 or B:C3...D:C3)");
        return;
    }
    sheet_select(s1);           /* the copy is made from the current sheet */
    n = sheet_copy_to(r1, c1, r2, c2, ts1, ts2, t1, u1, t2, u2, &err);
    sheet_select(cur);
    if (n < 0) {
        snprintf(m, sizeof m, "Error: %s", err);
        set_msg(m);
        return;
    }
    sheet_recalc();
    snprintf(m, sizeof m, "Replicated: %d cell%s", n, n == 1 ? "" : "s");
    set_msg(m);
}

static void cmd_analyse(void)
{
    int k = ask_key("Analyse: T (what-if table)");

    if (k == 'T')
        cmd_table();
    else if (!is_cancel(k))
        set_msg("Not implemented yet");
}

/* The slash-command tree. Returns 1 to quit. */
static int cmd_slash(void)
{
    int k = ask_key("Command: A B C D E F G I M P R S T V W -");

    switch (k) {
    case KEY_ESC:
    case KEY_BACKSPACE:
    case KEY_CTRL('c'):
        break;
    case 'A':
        cmd_analyse();
        break;
    case 'B':
        if (ask_key("Blank: Hit ENTER to blank this cell") == KEY_ENTER) {
            sheet_blank(cur_row, cur_col);
            sheet_recalc();
        }
        break;
    case 'C':
        if (ask_key("Clear: Type Y to confirm") == 'Y') {
            sheet_clear();
            cur_row = cur_col = top_row = left_col = 0;
        }
        break;
    case 'D':
        cmd_rowcol(1);
        break;
    case 'F':
        cmd_format(0);
        break;
    case 'G':
        cmd_global();
        break;
    case 'I':
        cmd_rowcol(0);
        break;
    case 'R':
        cmd_replicate();
        break;
    case 'S':
        k = ask_key("Storage: L (load) S (save) Q (quit)");
        if (k == 'L')
            cmd_load();
        else if (k == 'S')
            cmd_save();
        else if (k == 'Q')
            return ask_key(sheet_dirty ? "Quit: changes not saved. Type Y to quit anyway"
                                       : "Quit: Type Y to confirm") == 'Y';
        else if (!is_cancel(k))
            set_msg("Not implemented yet");
        break;
    case 'W':
        cmd_worksheet();
        break;
    case 'V':
        set_msg("Kalkylark " KALK_VERSION
                "  (c) Set Lonnert and the Kalkylark authors");
        break;
    default:
        set_msg("Not implemented yet");
        break;
    }
    return 0;
}

void ui_run(const char *path)
{
    int k, dr, dc, quit = 0;

    set_msg("Type to enter   > go to   / commands   ! recalc   /SQ quit");
    if (path) {
        snprintf(filename, sizeof filename, "%s", path);
        if (access(filename, F_OK) == 0) {
            load_file();
        } else {
            set_msg("New file: /SS saves it");
            sheet_dirty = 0;
        }
    }
    while (!quit) {
        draw();
        k = term_getkey();
        if (k != KEY_RESIZE)
            set_msg("");

        if (arrow(k, &dr, &dc)) {
            move_by(dr, dc);
            continue;
        }
        if (sheet_key(k)) {
            go_sheet(sheet_key(k));
            continue;
        }
        switch (k) {
        case KEY_PGUP:  move_by(-visible_rows(), 0); break;
        case KEY_PGDN:  move_by(visible_rows(), 0);  break;
        case KEY_HOME:  cur_row = cur_col = 0; break;
        case '>':       cmd_goto(); break;
        case '/':       quit = cmd_slash(); break;
        case '!':       sheet_recalc_all(); report_passes(); break;
        case KEY_RESIZE:
        case KEY_CTRL('l'):
            theme_use(ROLE_NORMAL);
            term_clear();
            break;
        case KEY_CTRL('c'):
        case KEY_EOF:
            quit = 1;
            break;
        default:
            if (k >= 32 && k < 127)
                cell_entry(k);
            break;
        }
    }
}
