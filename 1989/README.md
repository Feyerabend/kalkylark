# Kalkylark 1989

The next step after [`../1983/`](../1983/): the same program, copied, with
the idea that Lotus 1-2-3 Release 3 (1989) brought to the spreadsheet,
**several sheets in one file**. A reference gains a third coordinate.

The 1983 directory stays as it was, so the step itself can be read:

```sh
diff -u ../1983/formula.c formula.c   # references and ranges with a sheet
diff -u ../1983/sheet.c sheet.c       # the workbook, recalc over all sheets
diff -u ../1983/ui.c ui.c             # Tab between sheets, /WI /WD
diff -u ../1983/storage.c storage.c   # the /WS record
diff -ru ../1983 . -x '*.o' -x kalkylark -x test_core   # everything
```

`theme.c` and `main.c` are unchanged copies. `term.c` learns Shift-Tab and
Ctrl-PgUp/PgDn.

```sh
make
./kalkylark examples/quarters.kalk
make check
```

## 1. Sheets A to Z

A workbook holds up to 26 sheets. The letter in the top-left corner of
the grid is the sheet shown, and the status line names the cell with its
sheet (`B:C4`).

- **Tab** / **Ctrl-PgDn**: next sheet. **Shift-Tab** / **Ctrl-PgUp**:
  previous sheet.
- **`/WI`**: insert a sheet, before (`B`) or after (`A`) this one.
- **`/WD`**: delete this sheet (Enter confirms).
- **`>`** goes to `C:A1` as well as `A1`.

## 2. References with a sheet

`C:B4` is B4 on sheet C. A reference *without* a sheet means the
formula's own sheet. That choice carries the design:

- A quarter written once on sheet B and copied onto C, D and E with
  `/R A1...B6` Enter `C:A1...E:A1` reads its own quarter on every sheet,
  because its references name no sheet.
- A summary names the sheets it reads (`+E:B3`), and those references
  never move with a copy.

While pointing, Tab and Shift-Tab move the pointer to another sheet, and
the coordinate gets the sheet's name when it is not the formula's own.

## 3. Three-dimensional ranges

A range whose corners are on different sheets is the same block on every
sheet in between:

```
 A:B3 /F$ (V) @SUM(B:B3...E:B3)                          N  KALKYLARK

 A      A         B         C         D         E         F
  1 Year      Summary
  2
  3 Sales       5700.00
  4 Costs       4050.00
  5 Profit      1650.00
```

`@SUM`, `@MIN`, `@MAX`, `@COUNT` and `@AVERAGE` take such ranges.
`@NPV` and `@LOOKUP` need a line of cells and give `ERROR`. A second
corner without a sheet is on the first corner's (`A:B3...B9`).

## 4. Calculation across sheets

Natural order builds one graph whose nodes are (sheet, row, column). A
formula on A that reads E waits for it, and a cycle through two sheets
is `CIRC` like any other. Iteration (`/GI`) works on it too. The
VisiCalc orders sweep the sheets one after the other, so a reference to
a later sheet is a forward reference, just as a reference further down
was in 1979.

## 5. Moving things: the rewriter's third axis

- **`/WI` and `/WD`** move every reference that names a sheet behind the
  change. A reference to a deleted sheet becomes `@ERROR`, and a
  three-dimensional range shrinks. References without a sheet never need
  to move.
- **`/I` and `/D`** act on the current sheet. References to it from other
  sheets (`B:A5` written on A) follow; three-dimensional ranges stay.

## 6. The file

One new record, `/WS B`: the cells that follow are on sheet B. It is
written only for a workbook of more than one sheet, for every sheet,
empty ones too. A file without it is all sheet A, so every older file
still loads.

## What is not here (yet)

- Minimal recalculation: computing only what a change reaches, instead
  of the whole workbook. That is the next step,
  [`../1990/`](../1990/).
- Release 3 had 256 sheets and several files open at once. Here there
  are 26 sheets in one file.

## Not affiliated

This is an independent implementation of the *ideas*, written from
scratch, with no code or documentation from Lotus 1-2-3. It is not
affiliated with or endorsed by Lotus Development Corporation or IBM.
Lotus and 1-2-3 are trademarks of their respective owners.
