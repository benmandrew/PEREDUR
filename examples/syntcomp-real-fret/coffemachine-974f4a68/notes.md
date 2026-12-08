The guarantee is `g0 & (A -> G1)`. g0 is one weakenable universality. The implication `A -> G1` is a single fixed guarantee.

Fixed guarantee (1):
- `(A) -> (G1)`, where `G1 = G((ready_c_m_intend) -> F((c_m_ready) W (!(ready_c_m_intend)))) & G((standby_c_m_intend) -> F((c_m_standby) W (!(standby_c_m_intend))))`. Blocker: `F(p W q)` — a weak until `W` nested under the eventually `F`, which no FRETISH timing expresses. The implication itself has no condition form either (A is a conjunction of temporal formulas plus the justice term `F(c_m_standby | c_m_ready)`). Lifting A to assumptions would not help, since G1 has no pattern form, so the whole `A -> G1` is kept fixed.
