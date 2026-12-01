# Kalkylark 1990

The next step after [`../1989/`](../1989/): the same program, copied,
with one more idea, **minimal recalculation**. When a cell changes, the
program computes only what that change reaches, instead of the whole
workbook.

The idea is from the late 1980s. Excel had it from the start (1985), and
Lotus 1-2-3 Release 3 (1989) advertised it as "minimal recalc". As the
workbook grew to 26 sheets it went from a nicety to a necessity. "1990"
is the name of the step here, not the year it was invented.

The 1989 directory stays as it was, so the step itself can be read:

```sh
diff -u ../1989/sheet.c sheet.c       # the graph, seeds, early cutoff
diff -u ../1989/sheet.h sheet.h       # sheet_recalc_all, the counters
diff -u ../1989/ui.c ui.c             # the counter, '!' recalculates all
diff -ru ../1989 . -x '*.o' -x kalkylark -x test_core   # everything
```

`formula.c`, `storage.c`, `term.c`, `theme.c` and `main.c` are unchanged
copies. The parser already reported every cell a formula reads
(`formula_refs`), and that is all the graph needs.

```sh
make
./kalkylark examples/quarters.kalk
make check
```

## 1. A graph that stays

In 1989, natural order built the dependency graph afresh at every recalc,
used it once, and threw it away. Now the graph stays between recalcs.
For each cell it keeps a list of the formulas that read it. An edit
updates the graph: the old formula's references go, the new one's come.

## 2. Seeds and what they reach

An edit marks its cell as a *seed*. The next recalc:

1. Collects the seeds and everything reachable from them in the graph,
   following the lists of readers.
2. Sorts that set in natural order (Kahn's algorithm, as before), now
   over this set rather than the whole workbook.
3. Computes each formula in order, but only if it needs it.

## 3. Early cutoff

A formula needs computing if it is a seed, or if a formula it reads
came out *different*. If a value comes out bit for bit the same as
before, its readers are left alone. In the example, a rewritten formula
with the same result, or a `@MAX` the change doesn't affect, stops the
recalculation right there. (The build-system literature calls this
"early cutoff".)

The comparison is exact rather than "close enough", so the results are
those of a full recalculation exactly. The tests check this by making
thousands of random edits across three sheets and, after each minimal
recalc, comparing every value with a full one.

## 4. On the screen

In natural order the status line shows how many values the last recalc
computed, of how many there are (numbers count too: each is computed
from its text):

```
 B:B3 /F$ (V) 1500                              9/23        N  KALKYLARK
```

Here new sales for Q1 on sheet B computed 9 of 23: three cells on B and
six on the summary. Sheets C, D and E were not touched.

**`!`** recalculates everything and rebuilds the graph, as a safety
valve.

## 5. When everything is computed anyway

- **Insert or delete** a row, column or sheet: cells move, so the graph
  is rebuilt and the next recalc is a full one.
- **A changed setting** (`/GO`, `/GP`, `/GI`), or **a circular
  workbook**: the same. A cycle is repeated as a whole, and the gain
  would be small.
- **Column and row order** keep no graph. They sweep, as in VisiCalc.

`/AT` simply benefits: each case changes only its input cells, so only
what they reach is computed.

## What is not here (yet)

- **Volatile** functions (a clock, a random number) would always have to
  be seeds. Kalkylark has none.
- A recalculation **in the background**, while the user types, as in
  1-2-3 Release 3. Here a recalc is fast enough to wait for.

## Not affiliated

This is an independent implementation of the *ideas*, written from
scratch, with no code or documentation from Lotus 1-2-3 or Excel. It is
not affiliated with or endorsed by Lotus Development Corporation, IBM or
Microsoft. Lotus, 1-2-3 and Excel are trademarks of their respective
owners.
