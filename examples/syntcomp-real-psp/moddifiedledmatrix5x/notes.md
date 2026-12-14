# Notes

Fixed raw-LTL entries (no weakenable pattern/sentence form). Atoms are the readable names of `atoms.json`.

- guarantee[10] `!(color_4_ramout)` — a non-propositional / disjunctive conjunct with no pattern form
- guarantee[11] `!(color_5_ramout)` — a non-propositional / disjunctive conjunct with no pattern form
- guarantee[12] `!(color_ramout)` — a non-propositional / disjunctive conjunct with no pattern form
- guarantee[13] `extclock_low` — a non-propositional / disjunctive conjunct with no pattern form
- guarantee[14] `G((X(color_4_ramout)) -> (rampos_rampos_4_coordx_inc_y_coordy))` — G(c -> temporal consequent) with no single timing or Dwyer pattern
- guarantee[15] `G((X(color_5_ramout)) -> (rampos_rampos_5_coordx_inc_y_coordy))` — G(c -> temporal consequent) with no single timing or Dwyer pattern
- guarantee[16] `G((X(color_ramout)) -> (rampos_rampos_r_xcoordinate_ycoordinate))` — G(c -> temporal consequent) with no single timing or Dwyer pattern
- guarantee[19] `G((extclock_high) -> ((extclock_high) U (extclock_low)))` — G(c -> temporal consequent) with no single timing or Dwyer pattern
- guarantee[23] `G((coordx_inc_x_coordx) -> (X(X(X(X(X(coordx_inc_x_coordx)))))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- guarantee[24] `G((extclock_low) -> ((color_4_ramout) R (!(extclock_high))))` — G(c -> temporal consequent) with no single timing or Dwyer pattern
- guarantee[25] `G((extclock_low) -> ((color_5_ramout) R (!(extclock_high))))` — G(c -> temporal consequent) with no single timing or Dwyer pattern
- guarantee[26] `G((extclock_low) -> ((coordx_inc_x_coordx) R (!(((((color_4_ramout) | (color_5_ramout)) | (extclock_high)) | (rampos_rampos_4_coordx_inc_y_coordy)) | (rampos_rampos_5_coordx_inc_y_coordy)))))` — G(c -> temporal consequent) with no single timing or Dwyer pattern
- guarantee[27] `G((coordx_inc_x_coordx) -> (X((extclock_high) R (!(coordx_inc_x_coordx)))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- guarantee[31] `G((buffer_pin_high) <-> ((X(coordx_inc_x_coordx)) & (eq_coordx_dec_sizex)))` — G(non-propositional body) with no pattern form
