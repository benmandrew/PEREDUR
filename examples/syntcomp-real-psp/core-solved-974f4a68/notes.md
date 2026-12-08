# Notes

Fixed raw-LTL entries (no weakenable pattern/sentence form). Atoms are the readable names of `atoms.json`.

- assumption[0] `G((room_somebody_enters) -> ((!(room_empty)) W ((room_somebody_leaves) & (room_empty))))` — G(c -> temporal consequent) with no single timing or Dwyer pattern
- assumption[1] `G(((room_somebody_leaves) & (room_empty)) -> ((room_empty) W (room_somebody_enters)))` — G(c -> temporal consequent) with no single timing or Dwyer pattern
- assumption[2] `((!(room_empty)) W ((room_somebody_leaves) & (room_empty))) | ((room_empty) W (room_somebody_enters))` — a non-propositional / disjunctive conjunct with no pattern form
- assumption[3] `G((timer_4_start_new_timer_timer_4_hour_5) -> (X(F(timer_4_timeout))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- assumption[4] `G((bed_occupied) -> ((!(room_empty)) & (X((!(room_empty)) W (bed_exit)))))` — G(c -> temporal consequent) with no single timing or Dwyer pattern
- assumption[5] `G((room_empty) -> ((!(bed_occupied)) & (X((!(bed_occupied)) W (room_somebody_enters)))))` — G(c -> temporal consequent) with no single timing or Dwyer pattern
- guarantee[3] `G(((room_somebody_leaves) & (room_empty)) -> ((timer_4_start_new_timer_timer_4_hour_5) & (F((room_somebody_enters) | ((timer_4_timeout) & (X((roomlight_intend_off) W (room_somebody_enters))))))))` — G(c -> temporal consequent) with no single timing or Dwyer pattern
- guarantee[4] `G((((time_am63_3) & (!((time_saturday) | (time_sunday)))) & (bed_occupied)) -> (X(((((roomlight_intend_off) <-> (bright_outside_brightness)) & ((bright_outside_brightness) -> (shades_intend_open))) & ((!(bright_outside_brightness)) -> (shades_intend_closed))) W (bed_exit))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
