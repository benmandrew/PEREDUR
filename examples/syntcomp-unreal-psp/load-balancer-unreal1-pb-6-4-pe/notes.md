# load-balancer-unreal1-pb-6-4-pe

Auto-translated under the fixed-entry rule: each source conjunct is a
weakenable PSP pattern where its lowering matches, else a `fixed`
entry. Atoms are the identity map (readable = original TLSF atom).

Weakenable guarantee slots: 5. Fixed entries: 31.

Fixed entries (no PSP pattern form):
- [assumption] `G(((idle) & (X((((((!(grant_0)) & (!(grant_1))) & (!(grant_2))) & (!(grant_3))) & (!(grant_4))) & (!(grant_5))))) -> (X(idle)))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [assumption] `G((X(!(grant_0))) | (X(((!(request_0)) & (!(idle))) U ((!(request_0)) & (idle)))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(X(((((!(grant_0)) & (!(grant_1))) & (!(grant_2))) & ((((!(grant_3)) & (!(grant_4))) & (true)) | ((((!(grant_3)) & (true)) | ((true) & (!(grant_4)))) & (!(grant_5))))) | (((((!(grant_0)) & (!(grant_1))) & (true)) | ((((!(grant_0)) & (true)) | ((true) & (!(grant_1)))) & (!(grant_2)))) & (((!(grant_3)) & (!(grant_4))) & (!(grant_5))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G((X(grant_0)) -> (request_0))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G((X(grant_1)) -> (request_1))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G((X(grant_2)) -> (request_2))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G((X(grant_3)) -> (request_3))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G((X(grant_4)) -> (request_4))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G((X(grant_5)) -> (request_5))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G((!(idle)) -> (X((((((!(grant_0)) & (!(grant_1))) & (!(grant_2))) & (!(grant_3))) & (!(grant_4))) & (!(grant_5)))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((request_0) & (X(request_1))) -> (X(X(X(X((grant_0) & (grant_1)))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((request_0) & (X(request_2))) -> (X(X(X(X((grant_0) & (grant_2)))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((request_0) & (X(request_3))) -> (X(X(X(X((grant_0) & (grant_3)))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((request_0) & (X(request_4))) -> (X(X(X(X((grant_0) & (grant_4)))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((request_0) & (X(request_5))) -> (X(X(X(X((grant_0) & (grant_5)))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((request_1) & (X(request_2))) -> (X(X(X(X((grant_1) & (grant_2)))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((request_1) & (X(request_3))) -> (X(X(X(X((grant_1) & (grant_3)))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((request_1) & (X(request_4))) -> (X(X(X(X((grant_1) & (grant_4)))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((request_1) & (X(request_5))) -> (X(X(X(X((grant_1) & (grant_5)))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((request_2) & (X(request_3))) -> (X(X(X(X((grant_2) & (grant_3)))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((request_2) & (X(request_4))) -> (X(X(X(X((grant_2) & (grant_4)))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((request_2) & (X(request_5))) -> (X(X(X(X((grant_2) & (grant_5)))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((request_3) & (X(request_4))) -> (X(X(X(X((grant_3) & (grant_4)))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((request_3) & (X(request_5))) -> (X(X(X(X((grant_3) & (grant_5)))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `G(((request_4) & (X(request_5))) -> (X(X(X(X((grant_4) & (grant_5)))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `!(F(G((request_0) & (X(!(grant_0))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `!(F(G((request_1) & (X(!(grant_1))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `!(F(G((request_2) & (X(!(grant_2))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `!(F(G((request_3) & (X(!(grant_3))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `!(F(G((request_4) & (X(!(grant_4))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
- [guarantee] `!(F(G((request_5) & (X(!(grant_5))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
