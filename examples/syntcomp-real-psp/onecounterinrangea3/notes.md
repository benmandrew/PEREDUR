# Notes

Fixed raw-LTL entries (no weakenable pattern/sentence form). Atoms are the readable names of `atoms.json`.

- assumption[0] `in_range_counter` — a non-propositional / disjunctive conjunct with no pattern form
- assumption[2] `G(((in_range_counter) & (counter_counter)) -> (X(in_range_counter)))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- assumption[3] `G(((in_range_inc_counter) & (counter_inc_counter)) -> (X(in_range_counter)))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- assumption[4] `G(((in_range_dec_counter) & (counter_dec_counter)) -> (X(in_range_counter)))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
