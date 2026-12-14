# round-robin-arbiter-unreal2-pb-5-pe

Auto-translated under the fixed-entry rule: each source conjunct is a
weakenable PSP pattern where its lowering matches, else a `fixed`
entry. Atoms are the identity map (readable = original TLSF atom).

Weakenable guarantee slots: 6. Fixed entries: 20.

Fixed entries (no PSP pattern form):
- [assumption] `G(((r_0) & (!(g_0))) -> (X(r_0)))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [assumption] `G(((!(r_0)) & (g_0)) -> (X(!(r_0))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [assumption] `G(((r_1) & (!(g_1))) -> (X(r_1)))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [assumption] `G(((!(r_1)) & (g_1)) -> (X(!(r_1))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [assumption] `G(((r_2) & (!(g_2))) -> (X(r_2)))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [assumption] `G(((!(r_2)) & (g_2)) -> (X(!(r_2))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [assumption] `G(((r_3) & (!(g_3))) -> (X(r_3)))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [assumption] `G(((!(r_3)) & (g_3)) -> (X(!(r_3))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [assumption] `G(((r_4) & (!(g_4))) -> (X(r_4)))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [assumption] `G(((!(r_4)) & (g_4)) -> (X(!(r_4))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((r_0) & (X(r_1))) -> (F((g_0) & (g_1))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((r_0) & (X(r_2))) -> (F((g_0) & (g_2))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((r_0) & (X(r_3))) -> (F((g_0) & (g_3))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((r_0) & (X(r_4))) -> (F((g_0) & (g_4))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((r_1) & (X(r_2))) -> (F((g_1) & (g_2))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((r_1) & (X(r_3))) -> (F((g_1) & (g_3))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((r_1) & (X(r_4))) -> (F((g_1) & (g_4))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((r_2) & (X(r_3))) -> (F((g_2) & (g_3))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((r_2) & (X(r_4))) -> (F((g_2) & (g_4))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((r_3) & (X(r_4))) -> (F((g_3) & (g_4))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
