# checklight-aeb1d897

Auto-translated under the fixed-entry rule: each source conjunct is a
weakenable PSP pattern where its lowering matches, else a `fixed`
entry. Atoms are the identity map (readable = original TLSF atom).

Weakenable guarantee slots: 1. Fixed entries: 1.

Fixed entries (no PSP pattern form):
- [guarantee] `(((G(!((p0b02device29on) <-> (p0b02device29off)))) & (G(((u02device29light0f1d2device29turn2on1b) | ((u02device29light0f1d2device29toggle1b) & (p0b02device29off))) -> (X(F(((u02device29light0f1d2device29turn2off1b) | (u02device29light0f1d2device29toggle1b)) R (p0b02device29on))))))) & (G(((u02device29light0f1d2device29turn2off1b) | ((u02device29light0f1d2device29toggle1b) & (p0b02device29on))) -> (X(F(((u02device29light0f1d2device29turn2on1b) | (u02device29light0f1d2device29toggle1b)) R (p0b02device29off))))))) -> (false)` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
