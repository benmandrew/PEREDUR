# checkcoffemachine-f3987563

Auto-translated under the fixed-entry rule: each source conjunct is a
weakenable FRETISH sentence where its lowering matches, else a
`fixed` entry. Atoms are the identity map (readable = original).

Weakenable guarantee slots: 1. Fixed entries: 1.

Fixed entries (no FRETISH sentence form):
- [guarantee] `((((((((G(((p0b02device29ready) | (p0b02device29standby)) | (p0b02device29busy))) & (G((p0b02device29ready) -> ((!(p0b02device29standby)) & (!(p0b02device29busy)))))) & (G((p0b02device29standby) -> ((!(p0b02device29busy)) & (!(p0b02device29ready)))))) & (G((p0b02device29busy) -> ((!(p0b02device29ready)) & (!(p0b02device29standby)))))) & (G(((u02device29ctrl0f1d2device29turn2on1b) & (p0b02device29standby)) -> (X((p0b02device29busy) U (((u02device29ctrl0f1d2device29make2coffee1b) | (u02device29ctrl0f1d2device29turn2off1b)) R (p0b02device29ready))))))) & (G(((u02device29ctrl0f1d2device29turn2off1b) & (p0b02device29ready)) -> (X((p0b02device29busy) U ((u02device29ctrl0f1d2device29turn2on1b) R (p0b02device29standby))))))) & (G(((u02device29ctrl0f1d2device29make2coffee1b) & (p0b02device29ready)) -> (X((p0b02device29busy) U ((p0b02device29finished) & (((u02device29ctrl0f1d2device29make2coffee1b) | (u02device29ctrl0f1d2device29turn2off1b)) R (p0b02device29ready)))))))) & (F((p0b02device29standby) | (p0b02device29ready)))) -> (false)` -- nested temporal operator, a strong until/release or X of a non-propositional, an F G, or a temporal disjunction/biconditional; no FRETISH sentence lowers to it.
