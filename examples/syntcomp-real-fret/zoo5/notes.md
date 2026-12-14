# Notes

Fixed raw-LTL entries (no weakenable pattern/sentence form). Atoms are the readable names of `atoms.json`.

- assumption[2] `G((toggle_on) -> (X((activated_toggle) W (toggle_off))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- assumption[3] `G((toggle_off) -> (X((!(activated_toggle)) W (toggle_on))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- guarantee[5] `G((clicked_toggle_button) <-> ((activated_toggle) <-> (X(!(activated_toggle)))))` — G(non-propositional body) with no pattern form
