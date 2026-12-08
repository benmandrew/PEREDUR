# light-aeb1d897

Auto-translated under the fixed-entry rule: each source conjunct is a
weakenable PSP pattern where its lowering matches, else a `fixed`
entry. Atoms are the identity map (readable = original TLSF atom).

Weakenable guarantee slots: 1. Fixed entries: 1.

Fixed entries (no PSP pattern form):
- [guarantee] `(((((((G(!((p0b02roomlight29on) <-> (p0b02roomlight29off)))) & (G(((u02roomlight29light0f1d2roomlight29turn2on1b) | ((u02roomlight29light0f1d2roomlight29toggle1b) & (p0b02roomlight29off))) -> (X(F(((u02roomlight29light0f1d2roomlight29turn2off1b) | (u02roomlight29light0f1d2roomlight29toggle1b)) R (p0b02roomlight29on))))))) & (G(((u02roomlight29light0f1d2roomlight29turn2off1b) | ((u02roomlight29light0f1d2roomlight29toggle1b) & (p0b02roomlight29on))) -> (X(F(((u02roomlight29light0f1d2roomlight29turn2on1b) | (u02roomlight29light0f1d2roomlight29toggle1b)) R (p0b02roomlight29off))))))) & (G(((p0p0on02roomlight29intent) | (p0p0off02roomlight29intent)) | (p0p0toggle02roomlight29intent)))) & (G((p0p0on02roomlight29intent) -> (!((p0p0off02roomlight29intent) | (p0p0toggle02roomlight29intent)))))) & (G((p0p0off02roomlight29intent) -> (!((p0p0on02roomlight29intent) | (p0p0toggle02roomlight29intent)))))) & (G((p0p0toggle02roomlight29intent) -> (!((p0p0on02roomlight29intent) | (p0p0off02roomlight29intent)))))) -> ((((G((p0p0on02roomlight29intent) -> (F((p0b02roomlight29on) W (!(p0p0on02roomlight29intent)))))) & (G((p0p0off02roomlight29intent) -> (F((!(p0b02roomlight29on)) W (!(p0p0off02roomlight29intent))))))) & (G(((p0p0toggle02roomlight29intent) & (p0b02roomlight29on)) -> (F((!(p0b02roomlight29on)) W (!(p0p0toggle02roomlight29intent))))))) & (G(((p0p0toggle02roomlight29intent) & (!(p0b02roomlight29on))) -> (F((p0b02roomlight29on) W (!(p0p0toggle02roomlight29intent)))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
