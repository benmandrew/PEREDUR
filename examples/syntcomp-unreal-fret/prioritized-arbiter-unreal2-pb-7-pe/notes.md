G(request_m -> X(none U grant_m)) is X(none W grant_m) & X F grant_m. The weak part is the After-scope pair; X F grant_m holds at each falling edge of request_m (after scope, trigger on !request_m, eventually), and a run of request_m that never ends is excluded by the assumption G F !request_m.

The ASSERT `(r_i & X r_j) -> C` with C = X^k(g_i & g_j) (k >= 2) or F(g_i & g_j) is written as `whenever request_i, at the next timepoint !request_j`: the mutual-exclusion ASSERT makes g_i & g_j false at every tick, so C is false and the conjunct is G(r_i -> X !r_j).
