# light-a50cadd7

Auto-translated under the fixed-entry rule: each source conjunct is a
weakenable PSP pattern where its lowering matches, else a `fixed`
entry. Atoms are the identity map (readable = original TLSF atom).

Weakenable guarantee slots: 2. Fixed entries: 2.

Fixed entries (no PSP pattern form):
- [guarantee] `G(((u0room29light0f1dturn2on1b) | ((u0room29light0f1dtoggle1b) & (p0b0room29light29off))) -> (X(F(((u0room29light0f1dturn2off1b) | (u0room29light0f1dtoggle1b)) R (p0b0room29light29on)))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((u0room29light0f1dturn2off1b) | ((u0room29light0f1dtoggle1b) & (p0b0room29light29on))) -> (X(F(((u0room29light0f1dturn2on1b) | (u0room29light0f1dtoggle1b)) R (p0b0room29light29off)))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
