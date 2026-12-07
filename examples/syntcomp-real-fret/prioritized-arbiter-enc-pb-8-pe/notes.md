# Notes

Fixed raw-LTL entries (no weakenable pattern/sentence form). Atoms are the readable names of `atoms.json`.

- guarantee[7] `G(G(((((true) & (!(request_2))) & (!(request_1))) & (!(request))) -> (X((((((((!(((((true) & (!(grant_3))) & (!(grant_2))) & (!(grant_1))) & (grant))) & (!(((((true) & (!(grant_3))) & (!(grant_2))) & (grant_1)) & (!(grant))))) & (!(((((true) & (!(grant_3))) & (!(grant_2))) & (grant_1)) & (grant)))) & (!(((((true) & (!(grant_3))) & (grant_2)) & (!(grant_1))) & (!(grant))))) & (!(((((true) & (!(grant_3))) & (grant_2)) & (!(grant_1))) & (grant)))) & (!(((((true) & (!(grant_3))) & (grant_2)) & (grant_1)) & (!(grant))))) & (!(((((true) & (!(grant_3))) & (grant_2)) & (grant_1)) & (grant)))) U (((((true) & (!(grant_3))) & (!(grant_2))) & (!(grant_1))) & (!(grant)))))))` — G(G ...): a nested always with no pattern form
- guarantee[8] `G(F((((grant) <-> (X(grant))) & ((grant_1) <-> (X(grant_1)))) & ((grant_2) <-> (X(grant_2)))))` — G(F ...): a recurrence whose body is not propositional
