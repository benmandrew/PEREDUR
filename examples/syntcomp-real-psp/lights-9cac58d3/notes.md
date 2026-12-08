# Fixed entries

- (assumption) `G((room_somebody_enters) -> ((!(room_empty)) W (room_somebody_leaves)))` — non-propositional consequent with a temporal operator; no response/universality form
- (assumption) `G(((room_somebody_leaves) & (room_empty)) -> ((room_empty) W (room_somebody_enters)))` — non-propositional consequent with a temporal operator; no response/universality form
- (assumption) `G(((room_light_turn_on) | ((room_light_toggle) & (room_light_off))) -> (X(F(((room_light_turn_off) | (room_light_toggle)) R (room_light_on)))))` — obligation one tick later then eventually (`X F`): a next-then-eventually target has no single response/universality form
- (assumption) `G(((room_light_turn_off) | ((room_light_toggle) & (room_light_on))) -> (X(F(((room_light_turn_on) | (room_light_toggle)) R (room_light_off)))))` — obligation one tick later then eventually (`X F`): a next-then-eventually target has no single response/universality form
- (guarantee) `G((X(room_light_on)) -> (!(room_empty)))` — next-step condition (`X` in the antecedent): the trigger spans the next tick, which no propositional condition captures; PSP also has no next pattern
