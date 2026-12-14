# Notes

Fixed raw-LTL entries (no weakenable pattern/sentence form). Atoms are the readable names of `atoms.json`.

- assumption[1] `G((ctrl_move_to_percent_4_3_3) -> (X((reaching_open) U (((!(ctrl_move_to_percent_4_3_3)) & (!(ctrl_ctrl))) R (open)))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- assumption[2] `G((ctrl_move_to_percent_3) -> (X((reaching_closed) U (((!(ctrl_move_to_percent_3)) & (!(ctrl_ctrl))) R (closed)))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- assumption[3] `G(((closed) & (!(ctrl_move_to_percent_4_3_3))) -> (X(closed)))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- assumption[4] `G(((open) & (!(ctrl_move_to_percent_3))) -> (X(open)))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- guarantee[1] `G((time_6am) -> (X(F((open) W (time_4_3pm)))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- guarantee[2] `G((time_6am) -> (X((reaching_open) U ((open) W (time_4_3pm)))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
