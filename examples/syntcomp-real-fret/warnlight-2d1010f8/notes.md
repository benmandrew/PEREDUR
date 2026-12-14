# Notes

Fixed raw-LTL entries (no weakenable pattern/sentence form). Atoms are the readable names of `atoms.json`.

- assumption[1] `G(((warnlight_control_warnlight_turn_on) -> (X(warnlight_on))) W (warnlight_control_warnlight_turn_off))` — G(non-propositional body) with no pattern form
- assumption[2] `G(((warnlight_control_warnlight_turn_off) -> (X(warnlight_off))) W (warnlight_control_warnlight_turn_on))` — G(non-propositional body) with no pattern form
- guarantee[1] `G((on_warnlight_intent) -> (F((warnlight_on) W (!(on_warnlight_intent)))))` — G(c -> F(x R y)): a release under F, equal to an F G disjunction, which no timing or pattern states
- guarantee[2] `G((off_warnlight_intent) -> (F((warnlight_off) W (!(off_warnlight_intent)))))` — G(c -> F(x R y)): a release under F, equal to an F G disjunction, which no timing or pattern states
