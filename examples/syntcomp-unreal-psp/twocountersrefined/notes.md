# twocountersrefined

Auto-translated under the fixed-entry rule: each source conjunct is a
weakenable PSP pattern where its lowering matches, else a `fixed`
entry. Atoms are the identity map (readable = original TLSF atom).

Weakenable guarantee slots: 3. Fixed entries: 1.

Fixed entries (no PSP pattern form):
- [guarantee] `(((G(!((p0p0first0selected) & (p0p0second0selected)))) & (G(!((p0p0button2pressed0up) & (p0p0button2pressed0down))))) & (G(((p0p0first0selected) & (u0selected0selected)) <-> (X(p0p0first0selected))))) -> (((((G((p0p0first0selected) -> ((((p0p0button2pressed0up) <-> (u0first2counter0f1dincrement0first2counter1b)) & ((p0p0button2pressed0down) <-> (u0first2counter0f1ddecrement0first2counter1b))) W (p0p0botton2pressed0switch)))) & (G((p0p0second0selected) -> ((((p0p0button2pressed0up) <-> (u0second2counter0f1dincrement0second2counter1b)) & ((p0p0button2pressed0down) <-> (u0second2counter0f1ddecrement0second2counter1b))) W (p0p0button2pressed0switch))))) & (G((p0p0button2pressed0switch) <-> (u0selected0f1dtoggle0selected1b)))) & (G(!((u0first2counter0f1dincrement0first2counter1b) & (u0second2counter0f1dincrement0second2counter1b))))) & (G(!((u0first2counter0f1ddecrement0first2counter1b) & (u0second2counter0f1ddecrement0second2counter1b)))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
