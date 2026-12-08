# core-4b5a2bad

Auto-translated under the fixed-entry rule: each source conjunct is a
weakenable PSP pattern where its lowering matches, else a `fixed`
entry. Atoms are the identity map (readable = original TLSF atom).

Weakenable guarantee slots: 3. Fixed entries: 1.

Fixed entries (no PSP pattern form):
- [guarantee] `(((((G((p0b02room29somebody2enters) -> ((!(p0b02room29empty)) W ((p0b02room29somebody2leaves) & (p0b02room29empty))))) & (G(((p0b02room29somebody2leaves) & (p0b02room29empty)) -> ((p0b02room29empty) W (p0b02room29somebody2enters))))) & (((!(p0b02room29empty)) W ((p0b02room29somebody2leaves) & (p0b02room29empty))) | ((p0b02room29empty) W (p0b02room29somebody2enters)))) & (G((p0b0bed29occupied) -> (!(p0b02room29empty))))) & (G((u02timer2429start2new2timer0f1d2timer2429hour251b) -> (X(F(p0b02timer2429timeout)))))) -> ((G(((p0b02room29somebody2leaves) & (p0b02room29empty)) -> ((u02timer2429start2new2timer0f1d2timer2429hour251b) & (F((p0b02room29somebody2enters) | ((p0b02timer2429timeout) & (X((u02roomlight29intend0f1doff1b) W (p0b02room29somebody2enters))))))))) & (G((((p0b02time29am6323) & (!((p0b02time29saturday) | (p0b02time29sunday)))) & (p0b0bed29occupied)) -> (X(((((u02roomlight29intend0f1doff1b) <-> (p0p0bright0outside29brightness)) & ((p0p0bright0outside29brightness) -> (u02shades29intend0f1dopen1b))) & ((!(p0p0bright0outside29brightness)) -> (u02shades29intend0f1dclosed1b))) W (p0b0bed29exit))))))` -- contains a next step, a nested temporal operator, a disjunction/biconditional between temporal formulas, or an F G; no PSP pattern lowers to it.
