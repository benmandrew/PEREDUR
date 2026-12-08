# full-arbiter-unreal1-pb-2-1-pe — fixed entries

7 weakenable guarantee(s); 3 fixed guarantee(s), 0 fixed assumption(s).

1. (guarantee) `G((!(!(grant_0)) & X(!(grant_0))) -> X(((request_0) R (!(grant_0))))) & ((!(grant_0)) -> ((request_0) R (!(grant_0))))`
   — a binary temporal (U/R/W) over a temporal operand, not a propositional-stop timing body.

2. (guarantee) `G((!(!(grant_1)) & X(!(grant_1))) -> X(((request_1) R (!(grant_1))))) & ((!(grant_1)) -> ((request_1) R (!(grant_1))))`
   — a binary temporal (U/R/W) over a temporal operand, not a propositional-stop timing body.

3. (guarantee) `G((request_0) -> X((request_1) -> ((grant_0) & (grant_1))))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

