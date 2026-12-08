# prioritized-arbiter-unreal1-pb-4-1-pe — fixed entries

9 weakenable guarantee(s); 7 fixed guarantee(s), 0 fixed assumption(s).

1. (guarantee) `G((request_0) -> X((request_1) -> ((grant_0) & (grant_1))))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

2. (guarantee) `G((request_0) -> X((request_2) -> ((grant_0) & (grant_2))))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

3. (guarantee) `G((request_0) -> X((request_3) -> ((grant_0) & (grant_3))))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

4. (guarantee) `G((request_1) -> X((request_2) -> ((grant_1) & (grant_2))))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

5. (guarantee) `G((request_1) -> X((request_3) -> ((grant_1) & (grant_3))))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

6. (guarantee) `G((request_2) -> X((request_3) -> ((grant_2) & (grant_3))))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

7. (guarantee) `(G ((request_m) -> (X (((((! (grant_0)) & (! (grant_1))) & (! (grant_2))) & (! (grant_3))) U (grant_m)))))`
   — a nested-temporal structure with no single-pattern PSP body.

