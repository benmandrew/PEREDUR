# SYNTCOMP unrealisable specifications in FRETISH

Hand translations into FRETISH of the unrealisable specifications from the 2026 Synthesis Competition (SYNTCOMP) in `examples/syntcomp-unreal/`. Each directory has the name of its Temporal Logic Synthesis Format (TLSF) source there. Of the 413 sources, 276 have a translation here, 134 have a record of why none was found, and 3 are left out.

- `spec.json` is the translation, with readable `lower_snake_case` atom names.
- `atoms.json` maps each readable name to the atom of the `syfco -f basic` lowering of the source, one to one. Each atom stays on its source side, so inputs stay inputs.
- `lift.json`, in 47 directories, holds the source split as `g0 & (assume -> g1)` in its own atoms, with the same meaning as in the PSP corpus.
- `combos.json` appears when one source conjunct needed several FRETISH requirements together, such as an After-scope construction. It names their indices, the source conjunct verbatim, and a case-by-case justification.
- `parts.json`, in 212 arbiter-family directories, pairs each source conjunct with the requirements that translate it, for the by-parts check.
- `notes.md` is optional and holds one note per rewrite that is not obvious from the source.
- `unrepresentable.json`, in 134 directories, is the only file there. It holds the blocking conjunct verbatim and why no FRETISH form was found.
- `checks.csv` has one row per source, with its class and the verdict of each query.
- `TRANSLATING.md` is the method: what FRETISH can say, the identities used, and how a translation is checked.

`scripts/syntcomp_fret_check.py` writes and answers the queries, and `scripts/syntcomp_fret_arbiters.py` and `scripts/syntcomp_fret_parts.py` regenerate the 212 arbiter translations and their parts exactly. `scripts/run_experiments.py` registers each translation as `scf-<name>`.

Each query was checked with two solvers, black and `ltlfilt --equivalent-to` (SPOT), with a limit of 900 s per query per tool. A query counts as settled when either solver proves it and neither refutes it. The two never disagreed. Every source falls into one class:

- **Equivalent (126).** The lowering of `spec.json` (`ltl`), with the atoms renamed by `atoms.json`, is equivalent to the source.
- **Equivalent after lift (47).** The source has the shape `g0 & (assume -> g1)`, which FRETISH cannot state, because a FRETISH spec lowers as assumptions -> guarantees. Each of `assume`, `g0 & g1` and the whole split is equivalent to its counterpart, as in the PSP corpus.
- **Equivalent by parts (103).** These are arbiter instances (simple, round-robin, full and prioritized) whose whole-formula check timed out. The source is `A -> (G(asserts) & guarantees)`, a conjunction under the assumptions, and each part is checked as `(context -> source conjunct) == (context -> requirements)`. The checker also confirms that the source conjuncts rebuild the `ltl` lowering exactly, that every conjunct and requirement is in exactly one part, and that each context names only earlier parts or assumptions, because a circular context is unsound. The contexts used are the mutual-exclusion ASSERT for the paired-request rule, the release guarantee `r_i R !g_i` for the full arbiter's falling-edge rule, and the assumption `G F !r_m` for the prioritized arbiter's `X(p U g_m)`.

Every combination is minimal, since dropping any one member gives a formula that the solvers find different from the source. The paired-request ASSERT `(r_i & X r_j) -> X^k(g_i & g_j)`, or its `F(...)` form, has a conclusion that the mutual-exclusion ASSERT makes false at every tick, so the rule forbids its trigger. For `k >= 2` it therefore becomes `G(r_i -> X !r_j)`, and the by-parts check proves this per instance.

Unrepresentable means that no construction was found, with the attempts listed in the record. It is not a proof that none exists. The main groups are 54 load balancers, 42 `ltl2dba` specifications and 38 others, mostly needing `F G`.

`jarvis-philippe-484face8`, `moddifiedledmatrix4x` and `twocounters5` have translations whose checks timed out, so they are not here. The formulas of `moddifiedledmatrix4x` also exceed SPOT's limit of 32 acceptance sets. The PSP translations in `../syntcomp-unreal-psp/` were drafted from an earlier pass of these.
