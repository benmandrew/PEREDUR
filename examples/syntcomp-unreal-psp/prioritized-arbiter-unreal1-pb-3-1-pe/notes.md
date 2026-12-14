# prioritized-arbiter-unreal1-pb-3-1-pe — fixed entries

7 weakenable guarantee(s); 4 fixed guarantee(s), 0 fixed assumption(s).

1. (guarantee) `G((request_0) -> X((request_1) -> ((grant_0) & (grant_1))))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

2. (guarantee) `G((request_0) -> X((request_2) -> ((grant_0) & (grant_2))))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

3. (guarantee) `G((request_1) -> X((request_2) -> ((grant_1) & (grant_2))))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

4. (guarantee) `(G ((request_m) -> (X ((((! (grant_0)) & (! (grant_1))) & (! (grant_2))) U (grant_m)))))`
   — a nested-temporal structure with no single-pattern PSP body.

