# assumptions-a50cadd7 — fixed entries

16 weakenable guarantee(s) (universality over the source's propositional safety conjuncts); 27 fixed entries.

1. `G(((u0alarm29control0f1dturn2on1b) -> (u0alarm29control0f1dturn2off1b)) R (p0b0alarm))`
   — a nested-temporal structure with no single-timing FRETISH body.

2. `G(((u0alarm29control0f1dturn2off1b) -> (u0alarm29control0f1dturn2on1b)) R (!(p0b0alarm)))`
   — a nested-temporal structure with no single-timing FRETISH body.

3. `G((((u0cm29ctrl0f1dturn2on1b) & (p0b0cm29standby)) -> (X(p0b0cm29busy))) U (((u0cm29ctrl0f1dmake2coffee1b) | (u0cm29ctrl0f1dturn2off1b)) R (p0b0cm29ready)))`
   — a binary temporal (U/R/W) over a temporal operand, not a propositional-stop timing body.

4. `G((((u0cm29ctrl0f1dturn2off1b) & (p0b0cm29ready)) -> (X(p0b0cm29busy))) U ((u0cm29ctrl0f1dturn2on1b) R (p0b0cm29standby)))`
   — a binary temporal (U/R/W) over a temporal operand, not a propositional-stop timing body.

5. `G((((u0cm29ctrl0f1dmake2coffee1b) & (p0b0cm29ready)) -> (X(p0b0cm29busy))) U ((p0b0cm29finished) & (((u0cm29ctrl0f1dmake2coffee1b) | (u0cm29ctrl0f1dturn2off1b)) R (p0b0cm29ready))))`
   — a binary temporal (U/R/W) over a temporal operand, not a propositional-stop timing body.

6. `G((u0room29heating29ctrl0f1dturn2on1b) -> (F((u0room29heating29ctrl0f1dturn2off1b) R (p0b0room29heating29on))))`
   — a persistence/response disjunction: F(a R b) == F(a & b) | F G b, nesting G under F, which no pattern writes.

7. `G((u0room29heating29ctrl0f1dturn2off1b) -> (F((u0room29heating29ctrl0f1dturn2on1b) R (p0b0room29heating29off))))`
   — a persistence/response disjunction: F(a R b) == F(a & b) | F G b, nesting G under F, which no pattern writes.

8. `G(((u0room29light0f1dturn2on1b) | ((u0room29light0f1dtoggle1b) & (p0b0room29light29off))) -> (X(F(((u0room29light0f1dturn2off1b) | (u0room29light0f1dtoggle1b)) R (p0b0room29light29on)))))`
   — a persistence/response disjunction: F(a R b) == F(a & b) | F G b, nesting G under F, which no pattern writes.

9. `G(((u0room29light0f1dturn2off1b) | ((u0room29light0f1dtoggle1b) & (p0b0room29light29on))) -> (X(F(((u0room29light0f1dturn2on1b) | (u0room29light0f1dtoggle1b)) R (p0b0room29light29off)))))`
   — a persistence/response disjunction: F(a R b) == F(a & b) | F G b, nesting G under F, which no pattern writes.

10. `G((p0b0room29somebody2enters) -> ((!(p0b0room29empty)) W (p0b0room29somebody2leaves)))`
   — a nested-temporal structure with no single-timing FRETISH body.

11. `G(((p0b0room29somebody2leaves) & (p0b0room29empty)) -> ((p0b0room29empty) W (p0b0room29somebody2enters)))`
   — a nested-temporal structure with no single-timing FRETISH body.

12. `G((u0room29shades29ctrl0f1dmove2to0f1dpercent2423231b1b) -> (F(((!(u0room29shades29ctrl0f1dmove2to0f1dpercent2423231b1b)) & (!(u0room29shades29ctrl0room29shades29ctrl))) R (p0b0room29shades29open))))`
   — a persistence/response disjunction: F(a R b) == F(a & b) | F G b, nesting G under F, which no pattern writes.

13. `G((u0room29shades29ctrl0f1dmove2to0f1dpercent231b1b) -> (F(((!(u0room29shades29ctrl0f1dmove2to0f1dpercent231b1b)) & (!(u0room29shades29ctrl0room29shades29ctrl))) R (p0b0room29shades29closed))))`
   — a persistence/response disjunction: F(a R b) == F(a & b) | F G b, nesting G under F, which no pattern writes.

14. `G((u0system29start2new2timer0f1dmin25231b) -> (F(p0b0timeout)))`
   — a nested-temporal structure with no single-timing FRETISH body.

15. `G((u0system29start2new2timer0f1dhour241b) -> (F(p0b0timeout)))`
   — a nested-temporal structure with no single-timing FRETISH body.

16. `G((u0system29start2new2timer0f1dhour251b) -> (F(p0b0timeout)))`
   — a nested-temporal structure with no single-timing FRETISH body.

17. `G(F(p0p0between0t29am50t29am2423))`
   — a nested-temporal structure with no single-timing FRETISH body.

18. `G(F(!(p0p0between0t29am50t29am2423)))`
   — a nested-temporal structure with no single-timing FRETISH body.

19. `G(F(p0b0t29saturday))`
   — a nested-temporal structure with no single-timing FRETISH body.

20. `G(F(!(p0b0t29saturday)))`
   — a nested-temporal structure with no single-timing FRETISH body.

21. `G(F(p0b0t29sunday))`
   — a nested-temporal structure with no single-timing FRETISH body.

22. `G(F(!(p0b0t29sunday)))`
   — a nested-temporal structure with no single-timing FRETISH body.

23. `G(F(p0p0between0t29pm70t29pm8))`
   — a nested-temporal structure with no single-timing FRETISH body.

24. `G(F(!(p0p0between0t29pm70t29pm8)))`
   — a nested-temporal structure with no single-timing FRETISH body.

25. `G(((u0room29warnlight29control0f1dturn2on1b) -> (u0room29warnlight29control0f1dturn2off1b)) R (p0b0room29warnlight29on))`
   — a nested-temporal structure with no single-timing FRETISH body.

26. `G(((u0room29warnlight29control0f1dturn2off1b) -> (u0room29warnlight29control0f1dturn2on1b)) R (p0b0room29warnlight29off))`
   — a nested-temporal structure with no single-timing FRETISH body.

27. `G((p0b0room29window29opened) -> ((!(p0p0all2windows2closed0room)) W (p0b0room29window29closed)))`
   — a nested-temporal structure with no single-timing FRETISH body.

