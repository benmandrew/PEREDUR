# Fixed entries

- (assumption) `G((room_heating_ctrl_turn_off) -> (F((room_heating_ctrl_turn_on) R (room_heating_off))))` — the eventually target is itself temporal (a weak-until/eventuality nested inside `F`): FRETISH `Eventually` and PSP `response` take a propositional target only
- (guarantee) `G((room_window_opened) -> (F((room_heating_off) W ((room_window_closed) & (all_windows_closed_room)))))` — the eventually target is itself temporal (a weak-until/eventuality nested inside `F`): FRETISH `Eventually` and PSP `response` take a propositional target only
