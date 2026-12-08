# checkshades-aeb1d897 — fixed entries

1 weakenable guarantee(s) (universality over the source's propositional safety conjuncts); 1 fixed entry.

1. `(((((G(!((p0b02device29open) & (p0b02device29closed)))) & (G((u02device29ctrl0f1d2device29move2to0f1d2device29percent2423231b1b) -> (F(((!(u02device29ctrl0f1d2device29move2to0f1d2device29percent2423231b1b)) & (!(u02device29ctrl02device29ctrl))) R (p0b02device29open)))))) & (G((u02device29ctrl0f1d2device29move2to0f1d2device29percent231b1b) -> (F(((!(u02device29ctrl0f1d2device29move2to0f1d2device29percent231b1b)) & (!(u02device29ctrl02device29ctrl))) R (p0b02device29closed)))))) & (G(((p0b02device29closed) & (!(u02device29ctrl0f1d2device29move2to0f1d2device29percent2423231b1b))) -> (X(p0b02device29closed))))) & (G(((p0b02device29open) & (!(u02device29ctrl0f1d2device29move2to0f1d2device29percent231b1b))) -> (X(p0b02device29open))))) -> (false)`
   — a persistence/response disjunction: F(a R b) == F(a & b) | F G b, nesting G under F, which no pattern writes.

