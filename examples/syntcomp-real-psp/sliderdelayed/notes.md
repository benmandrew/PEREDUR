# Notes

Fixed raw-LTL entries (no weakenable pattern/sentence form). Atoms are the readable names of `atoms.json`.

- assumption[0] `G((pos_add_pos_vel) -> (X(!(left_most_pos))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- assumption[1] `G((pos_sub_pos_vel) -> (X(!(right_most_pos))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- guarantee[6] `G((left_most_pos) -> ((!(pos_sub_pos_vel)) W (right_most_pos)))` — G(c -> temporal consequent) with no single timing or Dwyer pattern
- guarantee[7] `G((right_most_pos) -> ((!(pos_add_pos_vel)) W (left_most_pos)))` — G(c -> temporal consequent) with no single timing or Dwyer pattern
- guarantee[8] `G(((X(center_pos)) & (clicked_button)) <-> (X((score_add_score_one) & (vel_add_vel_one))))` — G(non-propositional body) with no pattern form
- guarantee[9] `G(((X(!(center_pos))) & (clicked_button)) <-> (X((score_zero) & (vel_one))))` — G(non-propositional body) with no pattern form
