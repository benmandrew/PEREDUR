The guarantee is `g0 & (A -> G1)`. g0 is one weakenable universality. The implication `A -> G1` is a single fixed guarantee.

Fixed guarantee (1):
- `(A) -> (G1)`, where `G1 = G((firesensor_fire) -> X((door_reaching_unlocked) U ((door_unlocked) W (firesensor_fire_extinquished))))`. Blocker: the leading `X` makes it a next-step obligation (PSP has no next-step pattern), over a strong until `U` of a weak until `W`. The implication itself also has no pattern (A is a conjunction of temporal formulas, and PSP fields are propositional). Lifting A would not help, since G1 has no pattern form, so the whole `A -> G1` is kept fixed.
