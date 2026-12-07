# Notes

Fixed raw-LTL entries (no weakenable pattern/sentence form). Atoms are the readable names of `atoms.json`.

- assumption[0] `G((((cm_ctrl_turn_on) & (cm_standby)) -> (X(cm_busy))) U (((cm_ctrl_make_coffee) | (cm_ctrl_turn_off)) R (cm_ready)))` — G(non-propositional body) with no pattern form
- guarantee[5] `G(((wakeup) & (between_t_am5_t_am_4_3)) -> ((cm_ctrl_make_coffee) & (F((cm_ready) & (((((t_saturday) | (t_sunday)) & (radio_ctrl_turn_on)) & ((system_start_new_timer_min_5_3) & (F((timeout) & ((asleep_partner) -> (room_shades_ctrl_move_to_percent_4_3_3)))))) | (((!((t_saturday) | (t_sunday))) & (tv_ctrl_turn_on)) & ((system_start_new_timer_min_5_3) & (F((timeout) & ((asleep_partner) -> (room_shades_ctrl_move_to_percent_4_3_3)))))))))))` — G(c -> temporal consequent) with no single timing or Dwyer pattern
