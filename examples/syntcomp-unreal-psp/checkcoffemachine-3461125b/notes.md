# checkcoffemachine-3461125b

Auto-translated under the fixed-entry rule: each source conjunct is a
weakenable PSP pattern where its lowering matches, else a `fixed`
entry. Atoms are the identity map (readable = original TLSF atom).

Weakenable guarantee slots: 1. Fixed entries: 1.

Fixed entries (no PSP pattern form):
- [guarantee] `(((((((G(((p0b0cm29ready) | (p0b0cm29standby)) | (p0b0cm29busy))) & (G((p0b0cm29ready) -> ((!(p0b0cm29standby)) & (!(p0b0cm29busy)))))) & (G((p0b0cm29standby) -> ((!(p0b0cm29busy)) & (!(p0b0cm29ready)))))) & (G((p0b0cm29busy) -> ((!(p0b0cm29ready)) & (!(p0b0cm29standby)))))) & (G(((u0cm29ctrl0f1dturn2on1b) & (p0b0cm29standby)) -> (X((p0b0cm29busy) U (((u0cm29ctrl0f1dmake2coffee1b) | (u0cm29ctrl0f1dturn2off1b)) R (p0b0cm29ready))))))) & (G(((u0cm29ctrl0f1dturn2off1b) & (p0b0cm29ready)) -> (X((p0b0cm29busy) U ((u0cm29ctrl0f1dturn2on1b) R (p0b0cm29standby))))))) & (G(((u0cm29ctrl0f1dmake2coffee1b) & (p0b0cm29ready)) -> (X((p0b0cm29busy) U ((p0b0cm29finished) & (((u0cm29ctrl0f1dmake2coffee1b) | (u0cm29ctrl0f1dturn2off1b)) R (p0b0cm29ready)))))))) -> (false)` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
