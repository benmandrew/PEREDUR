The guarantee is `g0 & (A -> G1)`. g0 is one weakenable universality. The implication `A -> G1` is a single fixed guarantee.

Fixed guarantee (1):
- `(A) -> (G1)`, where `G1 = G((locked_door_intent) -> F((door_locked) W (!(locked_door_intent)))) & G((unlocked_door_intent) -> F((door_unlocked) W (!(unlocked_door_intent))))`. Blocker: `F(p W q)` — a weak until `W` nested under the eventually `F`, which no PSP pattern expresses. The implication itself also has no pattern (A is a conjunction of temporal formulas, and PSP fields are propositional). Lifting A would not help, since G1 has no pattern form, so the whole `A -> G1` is kept fixed.
