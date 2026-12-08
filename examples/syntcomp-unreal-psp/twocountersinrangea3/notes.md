# twocountersinrangea3 — fixed entries

8 weakenable guarantee(s); 0 fixed guarantee(s), 3 fixed assumption(s).

1. (assumption) `G(((in_range_first_counter) & (first_counter_keep)) -> X(in_range_first_counter))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

2. (assumption) `G(((in_range_second_counter) & (second_counter_keep)) -> X(in_range_second_counter))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

3. (assumption) `G(((in_range_increment_first_counter) & (first_counter_increment)) -> X(in_range_first_counter))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

