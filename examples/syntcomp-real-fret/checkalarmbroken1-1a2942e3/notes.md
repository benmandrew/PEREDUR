Guarantee 2 is `(G((on->off) R alarm) & G((off->on) R !alarm)) -> false`.
`G(x R y) == G y`, so the antecedent is `G alarm & G !alarm`, which is
unsatisfiable, so the whole implication is valid. It is written as a guarantee
equivalent to true (`continual true, Immediately true`). The spec therefore
reduces to the mutual-exclusion guarantee. `ltlfilt --equivalent-to=1`
confirms guarantee 2 is a tautology.
