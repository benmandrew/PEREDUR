# prioritized-arbiter-unreal2-pb-2-pe — fixed entries

5 weakenable guarantee(s); 2 fixed guarantee(s), 0 fixed assumption(s).

1. (guarantee) `G((request_0) -> X(!(request_1)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

2. (guarantee) `(G ((request_m) -> (X (((! (grant_0)) & (! (grant_1))) U (grant_m)))))`
   — a nested-temporal structure with no single-pattern PSP body.

## Check

black and ltlfilt both report 8 source parts equivalent to the PSP counterpart. Accepted under the strict rule (both solvers agree).
