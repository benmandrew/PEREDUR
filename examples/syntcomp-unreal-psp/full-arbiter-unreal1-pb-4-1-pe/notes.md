# full-arbiter-unreal1-pb-4-1-pe — fixed entries

13 weakenable guarantee(s); 10 fixed guarantee(s), 0 fixed assumption(s).

1. (guarantee) `G((!(!(grant_0)) & X(!(grant_0))) -> X(((request_0) R (!(grant_0))))) & ((!(grant_0)) -> ((request_0) R (!(grant_0))))`
   — a binary temporal (U/R/W) over a temporal operand, not a propositional-stop timing body.

2. (guarantee) `G((!(!(grant_1)) & X(!(grant_1))) -> X(((request_1) R (!(grant_1))))) & ((!(grant_1)) -> ((request_1) R (!(grant_1))))`
   — a binary temporal (U/R/W) over a temporal operand, not a propositional-stop timing body.

3. (guarantee) `G((!(!(grant_2)) & X(!(grant_2))) -> X(((request_2) R (!(grant_2))))) & ((!(grant_2)) -> ((request_2) R (!(grant_2))))`
   — a binary temporal (U/R/W) over a temporal operand, not a propositional-stop timing body.

4. (guarantee) `G((!(!(grant_3)) & X(!(grant_3))) -> X(((request_3) R (!(grant_3))))) & ((!(grant_3)) -> ((request_3) R (!(grant_3))))`
   — a binary temporal (U/R/W) over a temporal operand, not a propositional-stop timing body.

5. (guarantee) `G((request_0) -> X((request_1) -> ((grant_0) & (grant_1))))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

6. (guarantee) `G((request_0) -> X((request_2) -> ((grant_0) & (grant_2))))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

7. (guarantee) `G((request_0) -> X((request_3) -> ((grant_0) & (grant_3))))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

8. (guarantee) `G((request_1) -> X((request_2) -> ((grant_1) & (grant_2))))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

9. (guarantee) `G((request_1) -> X((request_3) -> ((grant_1) & (grant_3))))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

10. (guarantee) `G((request_2) -> X((request_3) -> ((grant_2) & (grant_3))))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

