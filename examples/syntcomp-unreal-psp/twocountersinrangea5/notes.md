# twocountersinrangea5 — fixed entries

8 weakenable guarantee(s); 0 fixed guarantee(s), 5 fixed assumption(s).

1. (assumption) `G(((in_range_first_counter) & (first_counter_keep)) -> X(in_range_first_counter))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

2. (assumption) `G(((in_range_second_counter) & (second_counter_keep)) -> X(in_range_second_counter))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

3. (assumption) `G(((in_range_increment_first_counter) & (first_counter_increment)) -> X(in_range_first_counter))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

4. (assumption) `G(((in_range_decrement_first_counter) & (first_counter_decrement)) -> X(in_range_first_counter))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

5. (assumption) `G(((in_range_increment_second_counter) & (second_counter_increment)) -> X(in_range_second_counter))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

