# Fixed entries

- (assumption) `G((light_ctrl_do_turn_on) -> (X(is_on_light_input)))` — next-step obligation (`X`): PSP has no next-step pattern
- (assumption) `G((light_ctrl_do_turn_off) -> (X(is_off_light_input)))` — next-step obligation (`X`): PSP has no next-step pattern
- (assumption) `G((light_ctrl_light_ctrl) -> ((is_on_light_input) <-> (X(is_on_light_input))))` — next-step biconditional (`X` inside `<->`): no response/universality form
- (assumption) `G((light_ctrl_light_ctrl) -> ((is_off_light_input) <-> (X(is_off_light_input))))` — next-step biconditional (`X` inside `<->`): no response/universality form
- (assumption) `G((G(F((shutter_ctrl_do_close) & ((!((shutter_ctrl_do_open) | (shutter_ctrl_do_stop))) W (is_closed_shutter_input))))) -> (F(is_closed_shutter_input)))` — liveness (`G F`) in the antecedent: a temporal trigger has no propositional response/universality condition
- (assumption) `G((G(F((shutter_ctrl_do_open) & ((!((shutter_ctrl_do_close) | (shutter_ctrl_do_stop))) W (is_open_shutter_input))))) -> (F(is_open_shutter_input)))` — liveness (`G F`) in the antecedent: a temporal trigger has no propositional response/universality condition
- (assumption) `G((shutter_ctrl_do_stop) -> ((is_open_shutter_input) <-> (X(is_open_shutter_input))))` — next-step biconditional (`X` inside `<->`): no response/universality form
- (assumption) `G((shutter_ctrl_do_stop) -> ((is_closed_shutter_input) <-> (X(is_closed_shutter_input))))` — next-step biconditional (`X` inside `<->`): no response/universality form
- (assumption) `G((shutter_ctrl_shutter_ctrl) -> ((is_open_shutter_input) <-> (X(is_open_shutter_input))))` — next-step biconditional (`X` inside `<->`): no response/universality form
- (assumption) `G((shutter_ctrl_shutter_ctrl) -> ((is_closed_shutter_input) <-> (X(is_closed_shutter_input))))` — next-step biconditional (`X` inside `<->`): no response/universality form
- (guarantee) `G((user_is_sleeping) -> (F((is_closed_shutter_input) W (!(user_is_sleeping)))))` — the eventually target is itself temporal (a weak-until/eventuality nested inside `F`): FRETISH `Eventually` and PSP `response` take a propositional target only
- (guarantee) `G(((env_outside_is_bright) & (!(user_is_sleeping))) -> (F((is_open_shutter_input) W (!((env_outside_is_bright) & (!(user_is_sleeping)))))))` — the eventually target is itself temporal (a weak-until/eventuality nested inside `F`): FRETISH `Eventually` and PSP `response` take a propositional target only
