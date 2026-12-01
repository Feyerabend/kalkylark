# Kalkylark 1983

The program in the directory above is a spreadsheet as it was in 1979.
This directory holds the **next step**: the same program, copied, with two
ideas that the spreadsheets of the following years (Lotus 1-2-3 was
released in January 1983) brought to *how a sheet is calculated*.

The original stays as it was, so the step itself can be read:

```sh
diff -u ../sheet.c sheet.c      # the engine: iteration and tables
diff -u ../ui.c ui.c            # the new commands /GI and /AT
diff -ru .. . -x 1983 -x docs   # everything, in one go
```

`formula.c`, `term.c`, `theme.c` and `main.c` are unchanged copies. The
formula language is still VisiCalc's. Operators run left to right, and
there are no absolute references. Those are later steps.

```sh
make
./kalkylark examples/iterate.kalk
./kalkylark examples/table.kalk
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

## What is not here (yet)

Other things 1-2-3 changed, and possible next directories:

- operator precedence (`2+3*4` is 14), as an option,
- `@IF`, comparisons and `#AND#` `#OR#` `#NOT#`,
- copying formulas with relative and absolute (`$A$1`) references,
- several sheets in one file (Release 3, 1989).

## Not affiliated

This is an independent implementation of the *ideas*, written from
scratch, with no code or documentation from Lotus 1-2-3. It is not
affiliated with or endorsed by Lotus Development Corporation or IBM.
Lotus and 1-2-3 are trademarks of their respective owners.
