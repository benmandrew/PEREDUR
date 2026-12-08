# round-robin-arbiter-unreal1-pb-2-16-pe

Auto-translated under the fixed-entry rule: each source conjunct is a
weakenable PSP pattern where its lowering matches, else a `fixed`
entry. Atoms are the identity map (readable = original TLSF atom).

Weakenable guarantee slots: 3. Fixed entries: 5.

Fixed entries (no PSP pattern form):
- [assumption] `G(((r_0) & (!(g_0))) -> (X(r_0)))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [assumption] `G(((!(r_0)) & (g_0)) -> (X(!(r_0))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [assumption] `G(((r_1) & (!(g_1))) -> (X(r_1)))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [assumption] `G(((!(r_1)) & (g_1)) -> (X(!(r_1))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((r_0) & (X(r_1))) -> (X(X(X(X(X(X(X(X(X(X(X(X(X(X(X(X((g_0) & (g_1)))))))))))))))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
