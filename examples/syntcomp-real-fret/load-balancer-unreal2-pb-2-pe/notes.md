# Notes

Fixed raw-LTL entries (no weakenable pattern/sentence form). Atoms are the readable names of `atoms.json`.

- assumption[2] `G((X(!(grant))) | (X(((!(request)) & (!(idle))) U ((!(request)) & (idle)))))` — G(non-propositional body) with no pattern form
- guarantee[0] `G(X(((!(grant)) & (true)) | ((true) & (!(grant_1)))))` — G(non-propositional body) with no pattern form
- guarantee[5] `G(((request) & (X(request_1))) -> (F((grant) & (grant_1))))` — G(c -> temporal consequent) with no single timing or Dwyer pattern
- guarantee[6] `!(F(G((request) & (X(!(grant))))))` — a non-propositional / disjunctive conjunct with no pattern form
- guarantee[7] `!(F(G((request_1) & (X(!(grant_1))))))` — a non-propositional / disjunctive conjunct with no pattern form
