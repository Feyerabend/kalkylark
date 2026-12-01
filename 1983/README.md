# Kalkylark 1983

The program in the directory above is a spreadsheet as it was in 1979.
This directory holds the **next step**: the same program, copied, with the
ideas that the spreadsheets of the following years (Lotus 1-2-3 was
released in January 1983) brought to *how a sheet is calculated*.

The original stays as it was, so the step itself can be read:

```sh
diff -u ../sheet.c sheet.c      # the engine: iteration, tables, copying
diff -u ../formula.c formula.c  # the language: precedence, logic, $
diff -u ../ui.c ui.c            # the new commands /GI /AT /GP /R
diff -ru .. . -x 1983 -x docs   # everything, in one go
```

`term.c`, `theme.c` and `main.c` are unchanged copies.

```sh
make
./kalkylark examples/iterate.kalk
./kalkylark examples/table.kalk
./kalkylark examples/pricelist.kalk
make check
```

## 1. Iteration: `/GI n`

In 1979 a circular reference was something you pressed `!` for, again and
again, until the numbers stopped moving. Natural order (`/GON`, already in
the original) can *find* a cycle and flag it `CIRC`, but it still makes
only one pass over it.

`/GI n` lets one recalculation make up to *n* passes. 1-2-3 called this the
iteration count. Kalkylark adds two ideas of its own:

- **Only the cycle is repeated.** Natural order computes everything that
  does not depend on a cycle exactly once. Only the formulas that are left
  after Kahn's algorithm, which are those on or downstream of a cycle, are
  iterated.
- **It stops when it has settled.** A pass that changes no value (within
  1e-12, relative) ends the iteration early. The status line then shows
  `ITER` instead of `CIRC`, so you can tell a circle that has converged
  from one that is still moving or never will. The prompt line reports
  `Settled after 12 passes`.

In column or row order, `/GI` repeats the whole VisiCalc sweep. That also
repairs forward references. A sheet that is still changing after *n*
passes is very likely circular, so it is flagged `CIRC`.

```
 A1 (L) Price                                        ITER  N  KALKYLARK
Loaded iterate.kalk

        A         B         C         D         E         F
  1 Price        100.00
  2 Fee 10%       11.11
  3 Total        111.11
```

## 2. What-if tables: `/AT`

The question every budget is built to answer is *what if?* What if the
rate were 5 %, or the loan ran for 15 years? In 1979 you typed in a new
rate, wrote down the payment, and did it again.

`/AT` (Analyse, Table) uses the recalculation engine as a function and
calls it in a loop, as 1-2-3's `/Data Table` did:

- **`/AT1`, one input.** Values go down the left column of the range and
  formulas across its top row. For each value it fills in the input cell,
  recalculates the *whole* sheet, and writes each watched formula's result
  into the table.
- **`/AT2`, two inputs.** One formula goes in the corner, values for input
  1 down the left and values for input 2 across the top. It computes every
  combination.

```
        A         B         C         D         E         F
  1 Loan      200000.00                1056        10        15
  2 Rate/year      0.04                0.02   1840.27   1287.02
  3 Years            25                0.03   1931.21   1381.16
  4                                    0.04   2024.90   1479.38
```

The results are stored as plain numbers, not formulas. The table is a
snapshot of many recalculations, and the input cells get their own
contents back afterwards. The table definition is saved with the sheet
(`/AT 2 D1...H6 B2 B3`), so after a change in the model, `/AT` and
Enter four times computes it again.

The idea is the same one that later became Excel's *Data Table* and,
generalised, the parameter sweep: the spreadsheet as a model you can
*run*, not only a page you can read.

## 3. The formula language: precedence, comparisons, `@IF`

VisiCalc reads `2+3*4` from left to right and gets 20. 1-2-3 read it as
algebra and got 14. A sheet's numbers depend on which reading it was
written for, so here it is a setting of the sheet, `/GP`:

- **`/GPL`, left to right** (the default). Old sheets keep their results.
- **`/GPA`, algebraic.** `^` first, then unary minus (`-2^2` is -4), then
  `*` `/`, then `+` `-`. The file says `/GP A`.

On top of either reading, 1-2-3 let a formula *decide*:

- Comparisons `=` `<>` `<` `>` `<=` `>=` come after the arithmetic and
  give 1 or 0, so `@SUM((C6>=100),(C7>=100))` counts.
- `#NOT#`, then `#AND#` and `#OR#`, read left to right. Any number
  but 0 is true.
- `@IF(cond, a, b)` picks a value. Only the chosen branch's `NA` or
  `ERROR` matters. `@ISNA` and `@ISERR` test for them without passing
  them on. `@TRUE`, `@FALSE`, `@MOD` and `@ROUND` complete the set.

The parser is still the same recursive descent that evaluates as it
reads. Precedence adds levels to it (`parse_sum`, `parse_term`,
`parse_signed`, `parse_power`), and the left-to-right reading keeps the
old single loop (`parse_flat`). One `if` on `sheet_prec` chooses between
them.

## 4. Copying: `/R` and `$A$1`

In VisiCalc, `/R` (Replicate) asked about every reference in turn:
*relative* or *no change*? 1-2-3 moved the question into the formula.
A reference is relative unless a `$` marks it absolute. `$B$1` stays
`$B$1` wherever it is copied, `B6` becomes `B7` one row down, and `$B6`
and `B$6` lock one part each.

```
 E6 /F$ (V) @IF(C6>=$B$3,D6*(1-$B$2),D6)                N  KALKYLARK

        A         B         C         D         E         F
  1 VAT            0.25
  2 Discount        0.1
  3 from qty        100
  4
  5 Item          Price       Qty     Gross       Net  With VAT
  6 Paper          4.50       120    540.00    486.00    607.50
  7 Ink           19.90        12    238.80    238.80    298.50
  8 Pens           1.20       300    360.00    324.00    405.00
  9 Folders        2.75        60    165.00    165.00    206.25
```

Row 6 was written once and copied down with `/R D6...F6` Enter
`D7...D9` Enter. The target gets as many copies of the source as fit, so
one cell fills a range and a row fills a block. The source is read
first, so overlapping copies work. A reference moved off the sheet
becomes `@ERROR` instead of wrapping around.

The same rewriter (`rewrite` in `formula.c`) already moved references
for `/I` and `/D`. A copy is one more way to move them, and the `$`
marks are the only new information it needs.

## What is not here (yet)

- several sheets in one file (Release 3, 1989), where a reference gains
  a third coordinate: that is the next step, [`../1989/`](../1989/),
- minimal recalculation: computing only what a change reaches, instead
  of the whole sheet.

## Not affiliated

This is an independent implementation of the *ideas*, written from
scratch, with no code or documentation from Lotus 1-2-3. It is not
affiliated with or endorsed by Lotus Development Corporation or IBM.
Lotus and 1-2-3 are trademarks of their respective owners.
