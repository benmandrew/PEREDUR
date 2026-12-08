# Notes

Fixed raw-LTL entries (no weakenable pattern/sentence form). Atoms are the readable names of `atoms.json`.

- guarantee[3] `G(((!(x_turning)) & (X(!(clear_road_track)))) -> (X((((x_turning) & (steer_steer_side_track)) W (at_side_track_pos)) & ((F(at_side_track_pos)) -> ((!(at_side_track_pos)) U ((at_side_track_pos) & ((((x_turning) & (steer_straighten_angle)) W (straight_angle)) & ((F(straight_angle)) -> ((!(straight_angle)) U ((straight_angle) & ((((x_turning) & (steer_steer)) W (close_to_bend_track)) & ((F(close_to_bend_track)) -> ((!(close_to_bend_track)) U ((close_to_bend_track) & ((((x_turning) & (steer_turn_mod_track)) W (clear_road_track)) & ((F(clear_road_track)) -> ((!(clear_road_track)) U ((clear_road_track) & ((!(x_turning)) W (!(clear_road_track)))))))))))))))))))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
