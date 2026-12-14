# Notes

Fixed raw-LTL entries (no weakenable pattern/sentence form). Atoms are the readable names of `atoms.json`.

- guarantee[2] `(start) R ((start) -> (out_const_4))` — top-level R with a non-propositional operand
- guarantee[4] `(out_const8) R (finished_p1dbf)` — top-level R with a non-propositional operand
- guarantee[5] `G((out_const_4) -> (X((wait) R (((wait) -> (out_const_5)) & ((!(wait)) -> (out_none))))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- guarantee[6] `G((out_const_5) -> (X((wait) R (((wait) -> (out_const3)) & ((!(wait)) -> (out_none))))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- guarantee[7] `G((out_const3) -> (X((wait) R (((wait) -> (out_const4)) & ((!(wait)) -> (out_none))))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- guarantee[8] `G((out_const4) -> (X((wait) R (((wait) -> (out_const5)) & ((!(wait)) -> (out_none))))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- guarantee[9] `G((out_const5) -> (X((wait) R (((wait) -> (out_const6)) & ((!(wait)) -> (out_none))))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- guarantee[10] `G((out_const6) -> (X((wait) R (((wait) -> (out_const7)) & ((!(wait)) -> (out_none))))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- guarantee[11] `G((out_const7) -> (X((wait) R (((wait) -> (out_const8)) & ((!(wait)) -> (out_none))))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- guarantee[12] `G((out_const8) -> (X((wait) R ((((wait) -> (((start) R ((start) -> (out_const_4))) & ((out_none) W (start)))) & ((!(wait)) -> (out_none))) & ((wait) <-> (finished_p1dbt))))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- guarantee[13] `G((finished_p1dbt) -> (X((out_const8) R (finished_p1dbf))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
