# Fixed entries

- (assumption) `G(((warnlight_control_warnlight_turn_on) -> (X(warnlight_on))) W (warnlight_control_warnlight_turn_off))` — weak-until (`W`) with a next-step (`X`) response operand: no response/universality form
- (assumption) `G(((warnlight_control_warnlight_turn_off) -> (X(warnlight_off))) W (warnlight_control_warnlight_turn_on))` — weak-until (`W`) with a next-step (`X`) response operand: no response/universality form
- (assumption) `G((window_opened) -> ((!(window_all_windows_closed_window_room)) W (window_closed)))` — non-propositional consequent with a temporal operator; no response/universality form
- (guarantee) `G(((window_closed) & (window_all_windows_closed_window_room)) -> (F((window_opened) | (F((((too_high_room_co_5_level) -> (X(warnlight_on))) & ((!(too_high_room_co_5_level)) -> (X(warnlight_off)))) W (window_opened))))))` — the eventually target is itself temporal (a weak-until/eventuality nested inside `F`): FRETISH `Eventually` and PSP `response` take a propositional target only
