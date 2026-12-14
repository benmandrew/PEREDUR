Translated by the lift class (`lift.json` records A, g0, G1 in the original atom names). A's conjuncts are assumptions, g0's + G1's are guarantees. Every guarantee is a weakenable pattern; the fixed entries are all assumptions that PSP cannot express.

Fixed assumptions:
- `in_range_first_counter` — a tick-0 initial condition (holds at tick 0 only). PSP has no tick-0 pattern.
- `in_range_second_counter` — a tick-0 initial condition. PSP has no tick-0 pattern.
- `G(((first_selected) & (selected_selected)) <-> (X(first_selected)))` — a next-step biconditional (`X`). PSP has no next-step pattern.
- `G(((second_selected) & (selected_selected)) <-> (X(second_selected)))` — next-step biconditional (`X`). No PSP next-step pattern.
- `G(((in_range_first_counter) & (first_counter_first_counter)) <-> (X(in_range_first_counter)))` — next-step biconditional (`X`). No PSP next-step pattern.
- `G(((in_range_second_counter) & (second_counter_second_counter)) <-> (X(in_range_second_counter)))` — next-step biconditional (`X`). No PSP next-step pattern.
- `G(((in_range_increment_first_counter) & (first_counter_increment_first_counter)) <-> (X(in_range_first_counter)))` — next-step biconditional (`X`). No PSP next-step pattern.
- `G(((in_range_decrement_first_counter) & (first_counter_decrement_first_counter)) <-> (X(in_range_first_counter)))` — next-step biconditional (`X`). No PSP next-step pattern.
- `G(((in_range_increment_second_counter) & (second_counter_increment_second_counter)) <-> (X(in_range_second_counter)))` — next-step biconditional (`X`). No PSP next-step pattern.
- `G(((in_range_decrement_second_counter) & (second_counter_decrement_second_counter)) <-> (X(in_range_second_counter)))` — next-step biconditional (`X`). No PSP next-step pattern.
