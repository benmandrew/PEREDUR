# moddifiedledmatrix4x — fixed entries

20 weakenable guarantee(s); 9 fixed guarantee(s), 0 fixed assumption(s).

1. (guarantee) `G((!(ram_pos_4)) -> X(!(color4_ramout)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

2. (guarantee) `G((!(ram_pos_5)) -> X(!(color5_ramout)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

3. (guarantee) `G((!(ram_pos_r)) -> X(!(color_ramout)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

4. (guarantee) `(((!(inc_x & X(!inc_x))) U ((inc_x & X(!inc_x)) & X(G((!(!(inc_x)) & X(!(inc_x))) -> X((!(inc_x) & X(!(inc_x) & X(!(inc_x) & X((inc_x))))))) & ((!(inc_x)) -> (!(inc_x) & X(!(inc_x) & X(!(inc_x) & X((inc_x))))))))) | G(!(inc_x & X(!inc_x))))`
   — a binary temporal (U/R/W) over a temporal operand, not a propositional-stop timing body.

5. (guarantee) `G((clock_low) -> ((color4_ramout) R (!(clock_high))))`
   — a nested-temporal structure with no single-pattern PSP body.

6. (guarantee) `G((clock_low) -> ((color5_ramout) R (!(clock_high))))`
   — a nested-temporal structure with no single-pattern PSP body.

7. (guarantee) `G((clock_low) -> ((inc_x) R (!(((((color4_ramout) | (color5_ramout)) | (clock_high)) | (ram_pos_4)) | (ram_pos_5)))))`
   — a nested-temporal structure with no single-pattern PSP body.

8. (guarantee) `(G ((inc_x) -> (X ((clock_high) R (! (inc_x))))))`
   — a nested-temporal structure with no single-pattern PSP body.

9. (guarantee) `G((buffer_high) -> X(inc_x))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

## Check

black-only, per Ben's decision (matching the FRETISH corpus). Under the lifted assumption, black reports the original, the assumption side and the guarantee side each equivalent to the source (UNSAT on `!(src <-> psp)`). ltlfilt cannot decide the guarantee: it exits "Too many acceptance sets used. The limit is 32". No query is `different`.
