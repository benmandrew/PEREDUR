# onecounterguia6

Auto-translated under the fixed-entry rule: each source conjunct is a
weakenable PSP pattern where its lowering matches, else a `fixed`
entry. Atoms are the identity map (readable = original TLSF atom).

Weakenable guarantee slots: 3. Fixed entries: 1.

Fixed entries (no PSP pattern form):
- [guarantee] `((((((((((((p0p0in2range0counter) & (!(p0p0button2pressed0up))) & (!(p0p0button2pressed0down))) & (G(!((p0p0button2pressed0up) & (p0p0button2pressed0down))))) & (G((u0button2up0f1ddisable1b) -> (X((u0button2up0f1denable1b) R (!(p0p0button2pressed0up))))))) & (G((u0button2down0f1ddisable1b) -> (X((u0button2down0f1denable1b) R (!(p0p0button2pressed0down))))))) & (G(((p0p0in2range0counter) & (u0counter0counter)) -> (X(p0p0in2range0counter))))) & (G(((p0p0in2range0f1dinc0counter1b) & (u0counter0counter)) -> (X(p0p0in2range0f1dinc0counter1b))))) & (G(((p0p0in2range0f1ddec0counter1b) & (u0counter0counter)) -> (X(p0p0in2range0f1ddec0counter1b))))) & (G(((p0p0in2range0f1dinc0counter1b) & (u0counter0f1dinc0counter1b)) -> (X(p0p0in2range0counter))))) & (G(((p0p0in2range0f1ddec0counter1b) & (u0counter0f1ddec0counter1b)) -> (X(p0p0in2range0counter))))) & (G(((p0p0in2range0f1dinc0f1dinc0counter1b1b) & (u0counter0f1dinc0counter1b)) -> (X(p0p0in2range0f1dinc0counter1b))))) -> (((((G((((p0p0in2range0f1dinc0f1dinc0counter1b1b) & (p0p0in2range0f1ddec0f1dinc0counter1b1b)) & (p0p0in2range0f1dinc0counter1b)) -> (u0button2up0f1denable1b))) & (G((((p0p0in2range0f1dinc0f1ddec0counter1b1b) & (p0p0in2range0f1ddec0f1ddec0counter1b1b)) & (p0p0in2range0f1ddec0counter1b)) -> (u0button2down0f1denable1b)))) & (G((p0p0button2pressed0up) <-> (u0counter0f1dinc0counter1b)))) & (G((p0p0button2pressed0down) <-> (u0counter0f1ddec0counter1b)))) & (G(p0p0in2range0counter)))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
