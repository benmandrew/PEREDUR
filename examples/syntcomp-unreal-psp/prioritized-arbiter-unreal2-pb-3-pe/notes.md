# prioritized-arbiter-unreal2-pb-3-pe — fixed entries

7 weakenable guarantee(s); 4 fixed guarantee(s), 0 fixed assumption(s).

1. (guarantee) `G((request_0) -> X(!(request_1)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

2. (guarantee) `G((request_0) -> X(!(request_2)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

3. (guarantee) `G((request_1) -> X(!(request_2)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

4. (guarantee) `(G ((request_m) -> (X ((((! (grant_0)) & (! (grant_1))) & (! (grant_2))) U (grant_m)))))`
   — a nested-temporal structure with no single-pattern PSP body.

## Check

black and ltlfilt both report 12 source parts equivalent to the PSP counterpart. Accepted under the strict rule (both solvers agree).
