# coffemachine-a50cadd7 — fixed entries

5 weakenable guarantee(s) (universality over the source's propositional safety conjuncts); 3 fixed entries.

1. `G((((u0cm29ctrl0f1dturn2on1b) & (p0b0cm29standby)) -> (X(p0b0cm29busy))) U (((u0cm29ctrl0f1dmake2coffee1b) | (u0cm29ctrl0f1dturn2off1b)) R (p0b0cm29ready)))`
   — a binary temporal (U/R/W) over a temporal operand, not a propositional-stop timing body.

2. `G((((u0cm29ctrl0f1dturn2off1b) & (p0b0cm29ready)) -> (X(p0b0cm29busy))) U ((u0cm29ctrl0f1dturn2on1b) R (p0b0cm29standby)))`
   — a binary temporal (U/R/W) over a temporal operand, not a propositional-stop timing body.

3. `G((((u0cm29ctrl0f1dmake2coffee1b) & (p0b0cm29ready)) -> (X(p0b0cm29busy))) U ((p0b0cm29finished) & (((u0cm29ctrl0f1dmake2coffee1b) | (u0cm29ctrl0f1dturn2off1b)) R (p0b0cm29ready))))`
   — a binary temporal (U/R/W) over a temporal operand, not a propositional-stop timing body.

