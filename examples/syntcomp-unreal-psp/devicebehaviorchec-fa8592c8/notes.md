# devicebehaviorchec-fa8592c8

Auto-translated under the fixed-entry rule: each source conjunct is a
weakenable PSP pattern where its lowering matches, else a `fixed`
entry. Atoms are the identity map (readable = original TLSF atom).

Weakenable guarantee slots: 2. Fixed entries: 1.

Fixed entries (no PSP pattern form):
- [guarantee] `(((((((G(!((p0b02device29plug29on) <-> (p0b02device29plug29off)))) & (G((u02device29plug29ctrl0f1d2device29on1b) -> (X(F((p0b02device29plug29on) W (u02device29plug29ctrl0f1d2device29off1b))))))) & (G((u02device29plug29ctrl0f1d2device29off1b) -> (X(F((p0b02device29plug29off) W (u02device29plug29ctrl0f1d2device29on1b))))))) & (G(!((p0b02device29lamp29on) <-> (p0b02device29lamp29off))))) & (G((u02device29lamp29ctrl0f1d2device29on1b) -> (X(F((p0b02device29lamp29on) W ((u02device29lamp29ctrl0f1d2device29off1b) | (p0b02device29plug29off)))))))) & (G((u02device29lamp29ctrl0f1d2device29off1b) -> (X(F((p0b02device29lamp29off) W ((u02device29lamp29ctrl0f1d2device29on1b) | (p0b02device29plug29off)))))))) & (G((p0b02device29plug29off) -> (p0b02device29lamp29off)))) -> (false)` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
