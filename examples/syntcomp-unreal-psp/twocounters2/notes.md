# twocounters2 — fixed entries

10 weakenable guarantee(s); 0 fixed guarantee(s), 4 fixed assumption(s).

1. (assumption) `G(((first_selected) & (selected_keep)) -> X(first_selected))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

2. (assumption) `G((!((first_selected) & (selected_keep))) -> X(!(first_selected)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

3. (assumption) `G(((second_selected) & (selected_keep)) -> X(second_selected))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

4. (assumption) `G((!((second_selected) & (selected_keep))) -> X(!(second_selected)))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

