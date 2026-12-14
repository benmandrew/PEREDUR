# load-balancer-unreal1-pb-2-16-pe

Auto-translated under the fixed-entry rule: each source conjunct is a
weakenable PSP pattern where its lowering matches, else a `fixed`
entry. Atoms are the identity map (readable = original TLSF atom).

Weakenable guarantee slots: 1. Fixed entries: 9.

Fixed entries (no PSP pattern form):
- [assumption] `G(((idle) & (X((!(grant_0)) & (!(grant_1))))) -> (X(idle)))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [assumption] `G((X(!(grant_0))) | (X(((!(request_0)) & (!(idle))) U ((!(request_0)) & (idle)))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(X(((!(grant_0)) & (true)) | ((true) & (!(grant_1)))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G((X(grant_0)) -> (request_0))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G((X(grant_1)) -> (request_1))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G((!(idle)) -> (X((!(grant_0)) & (!(grant_1)))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((request_0) & (X(request_1))) -> (X(X(X(X(X(X(X(X(X(X(X(X(X(X(X(X((grant_0) & (grant_1)))))))))))))))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `!(F(G((request_0) & (X(!(grant_0))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `!(F(G((request_1) & (X(!(grant_1))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
