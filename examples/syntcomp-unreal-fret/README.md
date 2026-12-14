# SYNTCOMP unrealisable specifications in FRETISH

Translations into FRETISH of the unrealisable specifications from the 2026 Synthesis Competition (SYNTCOMP) in `examples/syntcomp-unreal/`. Each directory has the name of its Temporal Logic Synthesis Format (TLSF) source there. Of the 413 sources, 387 have a translation here and 26 have a record of why none was found. 141 of the 387 are equivalent only by parts and are marked unverified (see "Unverified translations"), so 246 enter the corpus. 279 are hand translations (described below); 91 are of the half-a list (`~/translate/psp-a.txt`) and 17 of the half-b list, both translated under the fixed-entry addendum (the "Half a" and "Half b" sections).

- `spec.json` is the translation, with readable `lower_snake_case` atom names.
- `atoms.json` maps each readable name to the atom of the `syfco -f basic` lowering of the source, one to one. Each atom stays on its source side, so inputs stay inputs.
- `lift.json`, in 53 directories, holds the source split as `g0 & (assume -> g1)` in its own atoms, with the same meaning as in the PSP corpus.
- `combos.json` appears when one source conjunct needed several FRETISH requirements together, such as an After-scope construction. It names their indices, the source conjunct verbatim, and a case-by-case justification.
- `parts.json`, in 220 directories, pairs each source conjunct with the requirements that translate it, for the by-parts check.
- `notes.md` is optional and holds one note per rewrite that is not obvious from the source.
- `unverified.json`, in 141 directories, marks a translation whose whole-formula query neither solver settled. `run_experiments.py` leaves it out.
- `unrepresentable.json`, in 26 directories, is the only file there. It holds the blocking conjunct verbatim and why no FRETISH form was found.
- `checks.csv` has one row per source, with its class (`unverified` for the translations above) and the verdict of each query.
- `TRANSLATING.md` is the method: what FRETISH can say, the identities used, and how a translation is checked.

`scripts/syntcomp_fret_check.py` writes and answers the queries, and `scripts/syntcomp_fret_arbiters.py` and `scripts/syntcomp_fret_parts.py` regenerate the 212 arbiter translations and their parts exactly. `scripts/run_experiments.py` registers each translation as `scf-<name>`.

Each query was checked with two solvers, black and `ltlfilt --equivalent-to` (SPOT), with a limit of 900 s per query per tool. A query counts as settled when either solver proves it and neither refutes it. The two never disagreed. Every hand-translated source falls into one class:

- **Equivalent (126).** The lowering of `spec.json` (`ltl`), with the atoms renamed by `atoms.json`, is equivalent to the source.
- **Equivalent after lift (48).** The source has the shape `g0 & (assume -> g1)`, which FRETISH cannot state, because a FRETISH spec lowers as assumptions -> guarantees. Each of `assume`, `g0 & g1` and the whole split is equivalent to its counterpart, as in the PSP corpus.
- **Equivalent by parts (105).** These are 103 arbiter instances (simple, round-robin, full and prioritized) and 2 lift specifications, whose whole-formula check timed out. The source is `A -> (G(asserts) & guarantees)`, a conjunction under the assumptions, and each part is checked as `(context -> source conjunct) == (context -> requirements)`. The checker also confirms that the source conjuncts rebuild the `ltl` lowering exactly, that every conjunct and requirement is in exactly one part, and that each context names only earlier parts or assumptions, because a circular context is unsound. The contexts used are the mutual-exclusion ASSERT for the paired-request rule, the release guarantee `r_i R !g_i` for the full arbiter's falling-edge rule, and the assumption `G F !r_m` for the prioritized arbiter's `X(p U g_m)`. For `jarvis-philippe-484face8` and `twocounters5`, the lift query that timed out (`g0 & g1`, or `assume`) is split the same way: both sides are conjunctions, `G` is distributed over `&`, and each source conjunct pairs with one requirement or combination, with no context.

Every combination is minimal, since dropping any one member gives a formula that the solvers find different from the source. The paired-request ASSERT `(r_i & X r_j) -> X^k(g_i & g_j)`, or its `F(...)` form, has a conclusion that the mutual-exclusion ASSERT makes false at every tick, so the rule forbids its trigger. For `k >= 2` it therefore becomes `G(r_i -> X !r_j)`, and the by-parts check proves this per instance.

`moddifiedledmatrix4x`'s formulas exceed SPOT's limit of 32 acceptance sets, so black alone settled it, at 7200 s per query. Its first translation was not minimal: black showed that four members of two combinations could be dropped together, because the rest of the formula implies what they say, so they were removed. The PSP translations in `../syntcomp-unreal-psp/` were drafted from an earlier pass of these.

## Half a: translations under the fixed-entry addendum

The pre-`fixed` FRETISH pass recorded 100 of the half-a names as unrepresentable, because it had no raw-LTL escape. The fixed-entry addendum (2026-12-08) adds one: each source conjunct becomes a weakenable FRETISH sentence whose lowering equals it, or a verbatim `fixed` entry that repair never weakens, so the translation is equivalent to the source by construction. 91 of the 100 now have a translation (`spec.json`, `atoms.json` with the identity map, `notes.md`); the other 9 are excluded. These 91 use no `lift.json` or `combos.json`: a source of the shape `g0 & (assume -> g1)` keeps the whole `assume -> g1` implication as one `fixed` guarantee, so the lowering matches without a lift.

Each translation was checked with black and `ltlfilt --equivalent-to`, which had to agree. 61 are equivalent by the whole-formula query and 30 by parts (each source conjunct maps one to one onto a requirement, so `source_i xor lowering_i` is checked on its own, and every pair was proved by both solvers). None was `different`, and the solvers never disagreed. The by-parts route settles the large load-balancer and `ltl2dba-c2` specifications whose whole-formula query times out or exceeds SPOT's 32-acceptance-set limit.

The 9 excluded are `ltl2dba-r-pb-{2,3,4,5,6,7,8,10,11}`, whose sole guarantee is a temporal biconditional `(conjunction of G F / F G terms) <-> G F acc`: both sides are temporal, so neither implication of the split is a FRETISH sentence and no propositional part can be moved out. Each carries `unrepresentable.json` with reason `no weakenable guarantee` and the per-conjunct blocker.

## Half b: translations under the fixed-entry addendum

The half-b pass, which translated the 228 half-b names into PSP, also replaced 17 FRETISH records with translations under the same rule: `assumptions-a50cadd7`, `checkheating-{2418b67e,3461125b}`, `checkshades-{1a2942e3,3461125b,aeb1d897}`, `coffemachine-a50cadd7`, `felixspecfixed2-2-core-fa8592c8`, `felixspecfixed4guaranteesonly-88f351a6`, `lights2-f1477cc5`, `morning-{14a3b3a2,4b5e6eaa,c92eb242,f1477cc5,f2774e0b}`, `morning2-1cf58fc1` and `singlecontoller-d65ed84e`. The source guarantee is flattened into conjuncts: each propositional `G(x)` is a weakenable universality and each nested-temporal conjunct a `fixed` entry. These directories hold `spec.json`, `atoms.json` with the identity map and `notes.md`, and 6 of them `parts.json`. Each was checked with black and `ltlfilt --equivalent-to` at 300 s per query per tool. 11 are equivalent by the whole-formula query: both solvers proved 8, and `ltlfilt` proved `lights2-f1477cc5`, `morning2-1cf58fc1` and `singlecontoller-d65ed84e` while black timed out. The other 6, `felixspecfixed4guaranteesonly-88f351a6` and the five `morning-*`, are equivalent by parts: the whole query timed out in both solvers or exceeded SPOT's 32-acceptance-set limit. Their `parts.json` pairs the one propositional source guarantee with its universality requirements, and each nested-temporal source guarantee with its verbatim `fixed` entry; both solvers proved all 23 parts.

The same pass rewrote the records of `lilydemo02`, `ltl2dba27` and the 15 `ltl2dba-theta` instances under the fixed-entry rule: each has no weakenable guarantee (a temporal biconditional `phi <-> G F acc`, or only next-step obligations), and `unrepresentable.json` now gives that reason.

## Unverified translations

A translation is used only when one solver settles its whole-formula query, or for a lift specification its three lift queries (decided 2026-12-08). The by-parts check shows that the translation is right, but repair asks whole-specification implication queries of BLACK, and a specification whose whole equivalence query times out gives the same queries little chance. The 141 translations settled only by parts keep their files, with `unverified.json` beside them and class `unverified` in `checks.csv`: the 103 arbiter instances and 2 lift specifications of the hand pass, 30 of half a and 6 of half b. The rule covers every language and corpus: the PSP translations here and the two `felixspecfixed` bases of `../syntcomp-real-fret/` and `../syntcomp-real-psp/` are marked the same way.

## Unrepresentable records

Unrepresentable means that no construction was found, with the attempts listed in the record. It is not a proof that none exists. The 26 records are the 9 `ltl2dba-r` biconditionals above, the 15 `ltl2dba-theta` instances, `ltl2dba27` and `lilydemo02`, each with reason `no weakenable guarantee`.
