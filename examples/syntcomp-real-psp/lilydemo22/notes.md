# Notes

Fixed raw-LTL entries (no weakenable pattern/sentence form). Atoms are the readable names of `atoms.json`.

- assumption[0] `!(godown)` — a non-propositional / disjunctive conjunct with no pattern form
- assumption[1] `!(goup)` — a non-propositional / disjunctive conjunct with no pattern form
- assumption[2] `!(ws)` — a non-propositional / disjunctive conjunct with no pattern form
- assumption[5] `G(((!(ws)) & (ss)) -> (X(!(ws))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- assumption[6] `G((ws) -> (X((!(ws)) | (X((!(ws)) | (X((!(ws)) | (X(!(ws))))))))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- guarantee[0] `G(!((ws) & (X(ss))))` — G(non-propositional body) with no pattern form
