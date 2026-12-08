# twocounters5 — fixed entries

11 weakenable guarantee(s); 0 fixed guarantee(s), 18 fixed assumption(s).

1. (assumption) `G((window_disable_button_up) -> X((window_disable_button_up) -> (!(button_pressed_up))))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

2. (assumption) `(((!(window_disable_button_up & X(!window_disable_button_up))) U ((window_disable_button_up & X(!window_disable_button_up)) & X(G((!(!(window_disable_button_up)) & X(!(window_disable_button_up))) -> X(((window_enable_button_up) R (!(button_pressed_up))))) & ((!(window_disable_button_up)) -> ((window_enable_button_up) R (!(button_pressed_up))))))) | G(!(window_disable_button_up & X(!window_disable_button_up))))`
   — a binary temporal (U/R/W) over a temporal operand, not a propositional-stop timing body.

3. (assumption) `G((window_disable_button_down) -> X((window_disable_button_down) -> (!(button_pressed_down))))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

4. (assumption) `(((!(window_disable_button_down & X(!window_disable_button_down))) U ((window_disable_button_down & X(!window_disable_button_down)) & X(G((!(!(window_disable_button_down)) & X(!(window_disable_button_down))) -> X(((window_enable_button_down) R (!(button_pressed_down))))) & ((!(window_disable_button_down)) -> ((window_enable_button_down) R (!(button_pressed_down))))))) | G(!(window_disable_button_down & X(!window_disable_button_down))))`
   — a binary temporal (U/R/W) over a temporal operand, not a propositional-stop timing body.

5. (assumption) `G(((in_range_first_counter) & (first_counter_keep)) -> X(in_range_first_counter))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

6. (assumption) `G(((in_range_second_counter) & (second_counter_keep)) -> X(in_range_second_counter))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

7. (assumption) `G(((in_range_increment_first_counter) & (first_counter_increment)) -> X(in_range_first_counter))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

8. (assumption) `G(((in_range_decrement_first_counter) & (first_counter_decrement)) -> X(in_range_first_counter))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

9. (assumption) `G(((in_range_increment_second_counter) & (second_counter_increment)) -> X(in_range_second_counter))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

10. (assumption) `G(((in_range_decrement_second_counter) & (second_counter_decrement)) -> X(in_range_second_counter))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

11. (assumption) `G(((in_range_increment_increment_first_counter) & (first_counter_increment)) -> X(in_range_increment_first_counter))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

12. (assumption) `G(((in_range_increment_decrement_first_counter) & (first_counter_increment)) -> X(in_range_decrement_first_counter))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

13. (assumption) `G(((in_range_decrement_decrement_first_counter) & (first_counter_decrement)) -> X(in_range_decrement_first_counter))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

14. (assumption) `G(((in_range_decrement_increment_first_counter) & (first_counter_decrement)) -> X(in_range_increment_first_counter))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

15. (assumption) `G(((in_range_increment_increment_second_counter) & (second_counter_increment)) -> X(in_range_increment_second_counter))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

16. (assumption) `G(((in_range_increment_decrement_second_counter) & (second_counter_increment)) -> X(in_range_decrement_second_counter))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

17. (assumption) `G(((in_range_decrement_decrement_second_counter) & (second_counter_decrement)) -> X(in_range_decrement_second_counter))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

18. (assumption) `G(((in_range_decrement_increment_second_counter) & (second_counter_decrement)) -> X(in_range_increment_second_counter))`
   — a next-step/bounded-window obligation (bare X), which no PSP timing writes.

