# Notes

Fixed raw-LTL entries (no weakenable pattern/sentence form). Atoms are the readable names of `atoms.json`.

- guarantee[1] `G((((t_am63_3) & (!((t_saturday) | (t_sunday)))) & (bed_occupied)) -> ((F((((room_shades_open) <-> (bright_outside_brightness)) & ((room_light_on) <-> (!(bright_outside_brightness)))) W ((room_somebody_leaves) & (room_empty)))) & (F((bed_exit) | ((t_am7) & (F((alarm) W (bed_exit))))))))` — G(c -> temporal consequent) with no single timing or Dwyer pattern
