# prioritized-arbiter-unreal1-pb-6-32-pe — fixed entries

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

black-only, per Ben's decision (matching the FRETISH corpus). black reports every one of the 30 source parts equivalent to its PSP counterpart (UNSAT on `!(src <-> psp)`), with no part `different`. ltlfilt confirms 15 of them and times out on the 15 part(s) that carry a chain of X operators as deep as the arbiter's latency bound, so ltlfilt alone cannot settle the spec.
