# round-robin-arbiter-unreal1-pb-4-7-pe

Auto-translated under the fixed-entry rule: each source conjunct is a
weakenable PSP pattern where its lowering matches, else a `fixed`
entry. Atoms are the identity map (readable = original TLSF atom).

Weakenable guarantee slots: 5. Fixed entries: 14.

Fixed entries (no PSP pattern form):
- [assumption] `G(((r_0) & (!(g_0))) -> (X(r_0)))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [assumption] `G(((!(r_0)) & (g_0)) -> (X(!(r_0))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [assumption] `G(((r_1) & (!(g_1))) -> (X(r_1)))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [assumption] `G(((!(r_1)) & (g_1)) -> (X(!(r_1))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [assumption] `G(((r_2) & (!(g_2))) -> (X(r_2)))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [assumption] `G(((!(r_2)) & (g_2)) -> (X(!(r_2))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [assumption] `G(((r_3) & (!(g_3))) -> (X(r_3)))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [assumption] `G(((!(r_3)) & (g_3)) -> (X(!(r_3))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((r_0) & (X(r_1))) -> (X(X(X(X(X(X(X((g_0) & (g_1))))))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((r_0) & (X(r_2))) -> (X(X(X(X(X(X(X((g_0) & (g_2))))))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((r_0) & (X(r_3))) -> (X(X(X(X(X(X(X((g_0) & (g_3))))))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((r_1) & (X(r_2))) -> (X(X(X(X(X(X(X((g_1) & (g_2))))))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((r_1) & (X(r_3))) -> (X(X(X(X(X(X(X((g_1) & (g_3))))))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((r_2) & (X(r_3))) -> (X(X(X(X(X(X(X((g_2) & (g_3))))))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
