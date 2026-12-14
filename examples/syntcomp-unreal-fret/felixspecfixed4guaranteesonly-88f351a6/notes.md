# felixspecfixed4guaranteesonly-88f351a6 — fixed entries

6 weakenable guarantee(s) (universality over the source's propositional safety conjuncts); 12 fixed entries.

1. `G((p0b0room29somebody2enters) -> (F((p0b0cm29ready) W ((p0b0room29somebody2leaves) & (p0b0room29empty)))))`
   — a binary temporal (U/R/W) over a temporal operand, not a propositional-stop timing body.

2. `G((X(p0b0room29light29on)) -> (!(p0b0room29empty)))`
   — a next-step/bounded-window obligation (bare X), which FRETISH lowers to no timing operator.

3. `G(((p0b0room29somebody2leaves) & (p0b0room29empty)) -> ((u0system29start2new2timer0f1dhour251b) & (F((p0b0room29somebody2enters) | ((p0b0timeout) & (F((p0b0room29light29off) W (p0b0room29somebody2enters))))))))`
   — a binary temporal (U/R/W) over a temporal operand, not a propositional-stop timing body.

4. `G((p0p0bright0outside29brightness) -> (F(p0b0room29shades29closed)))`
   — a nested-temporal structure with no single-timing FRETISH body.

5. `G(((p0b0room29screen29lowered) & (p0p0bright0outside29brightness)) -> (F(p0b0room29shades29closed)))`
   — a nested-temporal structure with no single-timing FRETISH body.

6. `G((p0b0room29window29opened) -> ((u0music29ctrl0f1dplay0f1doverture1b1b) & (F((p0b0room29heating29off) W ((p0b0room29window29closed) & (p0p0all2windows2closed0room))))))`
   — a binary temporal (U/R/W) over a temporal operand, not a propositional-stop timing body.

7. `G((p0p0gt0outside29temperature0room29temperature) -> (F(p0b0room29heating29off)))`
   — a nested-temporal structure with no single-timing FRETISH body.

8. `G(((p0b0room29window29closed) & (p0p0all2windows2closed0room)) -> ((u0system29start2new2timer0f1dhour241b) & (F((p0b0room29window29opened) | (F((((p0p0too2high0room29co252level) -> (p0b0room29warnlight29on)) & ((!(p0p0too2high0room29co252level)) -> (p0b0room29warnlight29off))) W (p0b0room29window29opened)))))))`
   — a binary temporal (U/R/W) over a temporal operand, not a propositional-stop timing body.

9. `G(((p0b0wakeup) & (p0p0between0t29am50t29am2423)) -> ((u0cm29ctrl0f1dmake2coffee1b) & (F((p0b0cm29ready) & (((((p0b0t29saturday) | (p0b0t29sunday)) & (u0radio29ctrl0f1dturn2on1b)) & ((u0system29start2new2timer0f1dmin25231b) & (F((p0b0timeout) & ((p0p0asleep0partner) -> (u0room29shades29ctrl0f1dmove2to0f1dpercent2423231b1b)))))) | (((!((p0b0t29saturday) | (p0b0t29sunday))) & (u0tv29ctrl0f1dturn2on1b)) & ((u0system29start2new2timer0f1dmin25231b) & (F((p0b0timeout) & ((p0p0asleep0partner) -> (u0room29shades29ctrl0f1dmove2to0f1dpercent2423231b1b)))))))))))`
   — a nested-temporal structure with no single-timing FRETISH body.

10. `G((p0b0bed29enter) -> (F(((p0p0between0t29pm70t29pm8) -> (p0b0room29shades29closed)) W ((p0b0alarm) & (F(((!(p0p0bright0outside29brightness)) -> (p0b0room29shades29closed)) W (p0b0bed29exit)))))))`
   — a binary temporal (U/R/W) over a temporal operand, not a propositional-stop timing body.

11. `G((((p0b0t29am6323) & (!((p0b0t29saturday) | (p0b0t29sunday)))) & (p0b0bed29occupied)) -> ((F((((p0b0room29shades29open) <-> (p0p0bright0outside29brightness)) & ((p0b0room29light29on) <-> (!(p0p0bright0outside29brightness)))) W ((p0b0room29somebody2leaves) & (p0b0room29empty)))) & (F((p0b0bed29exit) | ((p0b0t29am7) & (F((p0b0alarm) W (p0b0bed29exit))))))))`
   — a biconditional between temporal formulas.

12. `G((p0p0bright0outside29brightness) -> (((p0b0switch29toggled) & (p0b0room29light29off)) -> (X(F((p0b0room29light29on) W ((p0b0switch29toggled) | (p0b0room29empty)))))))`
   — a binary temporal (U/R/W) over a temporal operand, not a propositional-stop timing body.

