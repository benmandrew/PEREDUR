# checkdoor-c2b9e44d

Auto-translated under the fixed-entry rule: each source conjunct is a
weakenable PSP pattern where its lowering matches, else a `fixed`
entry. Atoms are the identity map (readable = original TLSF atom).

Weakenable guarantee slots: 1. Fixed entries: 1.

Fixed entries (no PSP pattern form):
- [guarantee] `(((G(!((p0b02device29locked) <-> (p0b02device29unlocked)))) & (G((u02device29door0f1d2device29lock1b) -> (X((p0b02device29locked) W (u02device29door0f1d2device29unlock1b)))))) & (G((u02device29door0f1d2device29unlock1b) -> (X((p0b02device29unlocked) W (u02device29door0f1d2device29lock1b)))))) -> (false)` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
