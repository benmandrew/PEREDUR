# PSP seeded corpus

Each subject is an unrealisable PSP specification made from a realisable base by editing one guarantee, so the base is a known repair of it. `scripts/seed_psp.py` writes the corpus, and its docstring gives the filters. `sample-mutants --psp-seeded` lists each base's candidate edits (`psp::seeded_edits`): a step up the pattern, scope or count order, a narrowed formula field, or a sideways move.

`bases.tsv` names the 31 bases: the fixes of the 5 hand-written subjects, and 26 realisable SYNTECH17 imports from `examples/psp-syntech/`. On a SYNTECH17 base, 40 candidates are drawn and the rest are not checked.

A candidate is kept when compare finds it strictly stronger than its base or incomparable with it under the pair order, it is unrealisable, each of its live guarantees is realisable alone, and its requirements are satisfiable together. `mutants.csv` records each candidate and the stage that dropped it.

| | Candidates | Kept | In `selected.txt` |
|---|---|---|---|
| Hand-written bases | 337 | 121 | 39 |
| SYNTECH17 bases | 1040 | 199 | 55 |
| All | 1377 | 320 | 94 |

Of the 320 kept, compare finds 97 strictly stronger than their base and 223 incomparable with it, and decides both directions on all 320. Of the 94 in `selected.txt`, 28 are strictly stronger and 66 incomparable. The kept subjects come from 20 of the 31 bases.

The first corpus was seeded under the implication order and relabelled under the pair order on 2026-12-04 with `scripts/seed_psp.py --relabel`, which kept the same 320 subjects. 298 of its 1,372 relations moved. 20 kept subjects went from strictly stronger to incomparable: 17 `ParkingModule_ParkingSpec_168` scope swaps, whose Between-scoped guarantee implies the base's Globally one only under the assumptions, and 3 `roboticarm_Robot_87` signal swaps. 243 candidates the relation had dropped became stronger or incomparable: 159 the implication order found equivalent to their base, 65 weaker, and 19 on which compare had failed. `realize` found all 243 realisable and dropped them. Three rows labelled strictly weaker under the implication order rested on a timed-out direction, which compare reads as no implication; SPOT proves that direction on the one checked, and the pair order decides it.

The corpus was then seeded again on 2026-12-04, with the same two runs, seed and caps, after bounded invariance under a scope boundary took the body of Konrad's thesis, `(P -> G[0,n] (S & !B)) W B`. The orders and polarities of bounded invariance changed, so `psp::seeded_edits` writes 5 more candidates on the hand-written bases: 3 pattern steps to universality (2 on `psp-arbiter`, 1 on `psp-cruise`) and 2 pattern swaps to bounded invariance on `psp-minepump`. Candidate ids on `psp-arbiter`, `psp-cruise` and `psp-minepump` are numbered by position, so ids after an inserted candidate moved up. Two kept subjects left: the `psp-arbiter` pattern steps from bounded response to bounded invariance under after-until (`m0` and `m18` before the reseed). Their R, `stop`, is an input, and the new body makes each strengthened guarantee unrealisable alone, so the singles filter drops them. The two new steps to universality on the same slots took their places, in the corpus and in `selected.txt`. The SYNTECH17 rows are the same, apart from three `realize` errors that are now timeouts. A `--relabel` pass over the reseeded corpus moved none of its 1,377 relations.

Each kept subject has a directory under `subjects/` with `spec.psp`, `fixes/base.psp` and `seed.json`, which records the edit. `selected.txt` names at most 8 kept subjects for each hand-written base and at most 4 for each SYNTECH17 base, drawn with a fixed seed, and `scripts/run_experiments.py` registers those as `PSP_SEEDED_SPECS`.

The corpus comes from two runs of `scripts/seed_psp.py`, merged: one over the hand-written bases with `--cap 8`, and one over the SYNTECH17 bases with `--cap 4`. A single run over every base gives the same candidates but draws a different selection. The SYNTECH17 requirements are long, so `mutants.csv` leaves the `before` and `after` columns empty on the `syntech-lift-` rows. Each kept subject's `seed.json` holds them.
