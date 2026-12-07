# Notes

Fixed raw-LTL entries (no weakenable pattern/sentence form). Atoms are the readable names of `atoms.json`.

- assumption[0] `G((window_opened) -> ((!(window_all_windows_closed_window_room)) W (window_closed)))` — G(c -> temporal consequent) with no single timing or Dwyer pattern
- assumption[2] `G((heating_ctrl_heating_turn_on) -> (F((heating_ctrl_heating_turn_off) R (heating_on))))` — G(c -> F(x R y)): a release under F, equal to an F G disjunction, which no timing or pattern states
- assumption[3] `G((heating_ctrl_heating_turn_off) -> (F((heating_ctrl_heating_turn_on) R (heating_off))))` — G(c -> F(x R y)): a release under F, equal to an F G disjunction, which no timing or pattern states
- guarantee[3] `G((window_opened) -> ((music_ctrl_play_overture) & (F((heating_off) W ((window_closed) & (window_all_windows_closed_window_room))))))` — G(c -> temporal consequent) with no single timing or Dwyer pattern
