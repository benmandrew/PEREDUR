# Notes

Fixed raw-LTL entries (no weakenable pattern/sentence form). Atoms are the readable names of `atoms.json`.

- guarantee[19] `G((extclock_high) -> ((extclock_high) U (extclock_low)))` — G(c -> temporal consequent) with no single timing or Dwyer pattern
- guarantee[23] `G((coordx_inc_x_coordx) -> (X(X(X(X(X(coordx_inc_x_coordx)))))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- guarantee[27] `G((coordx_inc_x_coordx) -> (X((extclock_high) R (!(coordx_inc_x_coordx)))))` — G(c -> X(temporal)): a weak-until or release one tick after the condition; only a multi-requirement After-scope combination states it as sentences
- guarantee[31] `G((buffer_pin_high) <-> ((X(coordx_inc_x_coordx)) & (eq_coordx_dec_sizex)))` — G(non-propositional body) with no pattern form
