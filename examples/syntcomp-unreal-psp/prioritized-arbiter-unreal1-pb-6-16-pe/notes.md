# prioritized-arbiter-unreal1-pb-6-16-pe — fixed entries

13 weakenable guarantee(s); 16 fixed guarantee(s), 0 fixed assumption(s).

1. (guarantee) `G((request_0) -> X(!(request_1)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

2. (guarantee) `G((request_0) -> X(!(request_2)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

3. (guarantee) `G((request_0) -> X(!(request_3)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

4. (guarantee) `G((request_0) -> X(!(request_4)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

5. (guarantee) `G((request_0) -> X(!(request_5)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

6. (guarantee) `G((request_1) -> X(!(request_2)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

7. (guarantee) `G((request_1) -> X(!(request_3)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

8. (guarantee) `G((request_1) -> X(!(request_4)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

9. (guarantee) `G((request_1) -> X(!(request_5)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

10. (guarantee) `G((request_2) -> X(!(request_3)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

11. (guarantee) `G((request_2) -> X(!(request_4)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

12. (guarantee) `G((request_2) -> X(!(request_5)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

13. (guarantee) `G((request_3) -> X(!(request_4)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

14. (guarantee) `G((request_3) -> X(!(request_5)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

15. (guarantee) `G((request_4) -> X(!(request_5)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

16. (guarantee) `(G ((request_m) -> (X (((((((! (grant_0)) & (! (grant_1))) & (! (grant_2))) & (! (grant_3))) & (! (grant_4))) & (! (grant_5))) U (grant_m)))))`
   — a nested-temporal structure with no single-pattern PSP body.

## Check

black and ltlfilt both report 30 source parts equivalent to the PSP counterpart. Accepted under the strict rule (both solvers agree).
