# Notes

Fixed raw-LTL entries (no weakenable pattern/sentence form). Atoms are the readable names of `atoms.json`.

- assumption[0] `in_range_counter` — a non-propositional / disjunctive conjunct with no pattern form
- assumption[1] `!(button_pressed_up)` — a non-propositional / disjunctive conjunct with no pattern form
- assumption[2] `!(button_pressed_down)` — a non-propositional / disjunctive conjunct with no pattern form
- assumption[4] `G((button_up_disable) -> (X((button_up_enable) R (!(button_pressed_up)))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- assumption[5] `G((button_down_disable) -> (X((button_down_enable) R (!(button_pressed_down)))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- assumption[6] `G(((in_range_counter) & (counter_counter)) -> (X(in_range_counter)))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- assumption[7] `G(((in_range_inc_counter) & (counter_counter)) -> (X(in_range_inc_counter)))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- assumption[8] `G(((in_range_dec_counter) & (counter_counter)) -> (X(in_range_dec_counter)))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- assumption[9] `G(((in_range_inc_counter) & (counter_inc_counter)) -> (X(in_range_counter)))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- assumption[10] `G(((in_range_dec_counter) & (counter_dec_counter)) -> (X(in_range_counter)))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- assumption[11] `G(((in_range_inc_inc_counter) & (counter_inc_counter)) -> (X(in_range_inc_counter)))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- assumption[12] `G(((in_range_dec_inc_counter) & (counter_dec_counter)) -> (X(in_range_inc_counter)))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- assumption[13] `G(((in_range_inc_dec_counter) & (counter_inc_counter)) -> (X(in_range_dec_counter)))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- assumption[14] `G(((in_range_dec_dec_counter) & (counter_dec_counter)) -> (X(in_range_dec_counter)))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
