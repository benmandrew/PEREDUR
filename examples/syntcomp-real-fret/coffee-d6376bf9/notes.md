The guarantee is `g0 & (A -> G1)`. g0 is one weakenable universality. The implication `A -> G1` is a single fixed guarantee.

Fixed guarantee (1):
- `(A) -> (G1)`, where `G1 = G((room_somebody_enters) -> F((c_m_ready) W ((room_somebody_leaves) & (room_empty))))`. Blocker: `F(p W q)` — a weak until `W` nested under the eventually `F`, which no FRETISH timing expresses. The implication itself also has no condition form (A is a conjunction of temporal formulas: machine-state `G(...)` constraints and a `W`-disjunction over room occupancy). Lifting A to assumptions would not help, since G1 has no pattern form, so the whole `A -> G1` is kept fixed.
