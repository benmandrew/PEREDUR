# Fixed entries

- (assumption) `G((plug_ctrl_plug_con) -> (X(F((plug_on) W (plug_ctrl_plug_coff)))))` — obligation one tick later then eventually (`X F`): a next-then-eventually target has no single response/universality form
- (assumption) `G((plug_ctrl_plug_coff) -> (X(F((plug_off) W (plug_ctrl_plug_con)))))` — obligation one tick later then eventually (`X F`): a next-then-eventually target has no single response/universality form
- (guarantee) `G((plug_intent_on) -> (F((plug_on) W (!(plug_intent_on)))))` — the eventually target is itself temporal (a weak-until/eventuality nested inside `F`): FRETISH `Eventually` and PSP `response` take a propositional target only
- (guarantee) `G((plug_intent_off) -> (F((plug_off) W (!(plug_intent_off)))))` — the eventually target is itself temporal (a weak-until/eventuality nested inside `F`): FRETISH `Eventually` and PSP `response` take a propositional target only
