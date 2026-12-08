# Fixed entries

- (assumption) `G((G(F((shutter_ctrl_do_close) & ((!((shutter_ctrl_do_open) | (shutter_ctrl_do_stop))) W (is_closed_shutter_input))))) -> (F(is_closed_shutter_input)))` — liveness (`G F`) in the antecedent: a temporal trigger has no propositional response/universality condition
- (assumption) `G((G(F((shutter_ctrl_do_open) & ((!((shutter_ctrl_do_close) | (shutter_ctrl_do_stop))) W (is_open_shutter_input))))) -> (F(is_open_shutter_input)))` — liveness (`G F`) in the antecedent: a temporal trigger has no propositional response/universality condition
- (guarantee) `G((user_is_sleeping) -> (F((is_closed_shutter_input) W (!(user_is_sleeping)))))` — the eventually target is itself temporal (a weak-until/eventuality nested inside `F`): FRETISH `Eventually` and PSP `response` take a propositional target only
- (guarantee) `G(((env_outside_is_bright) & (!(user_is_sleeping))) -> (F((is_open_shutter_input) W (!((env_outside_is_bright) & (!(user_is_sleeping)))))))` — the eventually target is itself temporal (a weak-until/eventuality nested inside `F`): FRETISH `Eventually` and PSP `response` take a propositional target only
