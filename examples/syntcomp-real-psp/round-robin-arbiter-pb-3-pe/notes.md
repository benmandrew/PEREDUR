# Fixed entries (PSP)

PSP has no next-step pattern; the round-robin assumption relates each request to the next step via `X`, so those conjuncts are fixed. The `F(!(req & grant))` fairness conjuncts and all guarantees stay weakenable.

- `G(((r) & (!(g))) -> (X(r)))` (assumption) — relates the current request to the next step via `X`; PSP has no next-step pattern.
- `G(((!(r)) & (g)) -> (X(!(r))))` (assumption) — a next-step (`X`) obligation with no PSP pattern.
- `G(((r_1) & (!(g_1))) -> (X(r_1)))` (assumption) — relates the current request to the next step via `X`; PSP has no next-step pattern.
- `G(((!(r_1)) & (g_1)) -> (X(!(r_1))))` (assumption) — a next-step (`X`) obligation with no PSP pattern.
- `G(((r_2) & (!(g_2))) -> (X(r_2)))` (assumption) — relates the current request to the next step via `X`; PSP has no next-step pattern.
- `G(((!(r_2)) & (g_2)) -> (X(!(r_2))))` (assumption) — a next-step (`X`) obligation with no PSP pattern.
