# full-arbiter-unreal1-pb-2-22-pe — fixed entries

7 weakenable guarantee(s); 3 fixed guarantee(s), 0 fixed assumption(s).

1. (guarantee) `G((!(!(grant_0)) & X(!(grant_0))) -> X(((request_0) R (!(grant_0))))) & ((!(grant_0)) -> ((request_0) R (!(grant_0))))`
   — a binary temporal (U/R/W) over a temporal operand, not a propositional-stop timing body.

2. (guarantee) `G((!(!(grant_1)) & X(!(grant_1))) -> X(((request_1) R (!(grant_1))))) & ((!(grant_1)) -> ((request_1) R (!(grant_1))))`
   — a binary temporal (U/R/W) over a temporal operand, not a propositional-stop timing body.

3. (guarantee) `G((request_0) -> X(!(request_1)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

## Check

black-only, per Ben's decision (matching the FRETISH corpus). black reports every one of the 10 source parts equivalent to its PSP counterpart (UNSAT on `!(src <-> psp)`), with no part `different`. ltlfilt confirms 9 of them and times out on the 1 part(s) that carry a chain of X operators as deep as the arbiter's latency bound, so ltlfilt alone cannot settle the spec.
