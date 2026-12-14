# Notes

Fixed raw-LTL entries (no weakenable pattern/sentence form). Atoms are the readable names of `atoms.json`.

- assumption[1] `G((heating_ctrl_heating_turn_on) -> (F((heating_ctrl_heating_turn_off) R (heating_on))))` — G(c -> F(x R y)): a release under F, equal to an F G disjunction, which no timing or pattern states
- assumption[2] `G((heating_ctrl_heating_turn_off) -> (F((heating_ctrl_heating_turn_on) R (heating_off))))` — G(c -> F(x R y)): a release under F, equal to an F G disjunction, which no timing or pattern states
