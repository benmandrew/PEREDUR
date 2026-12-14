# Fixed entries (PSP)

PSP has no next-step pattern, so every conjunct using `X` is fixed.

- `G(X(((((!(grant_0)) & (!(grant_1))) & (!(grant_2))) & (((!(grant_3)) & (true)) | ((true) & (!(grant_4))))) | (((((!(grant_0)) & (!(grant_1))) & (true)) | ((((!(grant_0)) & (true)) | ((true) & (!(grant_1)))) & (!(grant_2)))) & ((!(grant_3)) & (!(grant_4))))))` (guarantee) — the at-most-one-grant constraint holds from the next step (`X`); no propositional pattern form.
- `G((X(grant_0)) -> (request_0))` (guarantee) — relates the next-step grant to the current request through `X`.
- `G((X(grant_1)) -> (request_1))` (guarantee) — relates the next-step grant to the current request through `X`.
- `G((X(grant_2)) -> (request_2))` (guarantee) — relates the next-step grant to the current request through `X`.
- `G((X(grant_3)) -> (request_3))` (guarantee) — relates the next-step grant to the current request through `X`.
- `G((X(grant_4)) -> (request_4))` (guarantee) — relates the next-step grant to the current request through `X`.
- `G((!(idle)) -> (X(((((!(grant_0)) & (!(grant_1))) & (!(grant_2))) & (!(grant_3))) & (!(grant_4)))))` (guarantee) — a next-step (`X`) obligation.
- `G(((idle) & (X(((((!(grant_0)) & (!(grant_1))) & (!(grant_2))) & (!(grant_3))) & (!(grant_4))))) -> (X(idle)))` (assumption) — a next-step (`X`) obligation.
- `G((X(!(grant_0))) | (X(((!(request_0)) & (!(idle))) U ((!(request_0)) & (idle)))))` (assumption) — `X G` with a nested strong until `U`; no propositional pattern form.
