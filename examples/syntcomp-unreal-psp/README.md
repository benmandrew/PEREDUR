# SYNTCOMP unrealisable specifications in PSP

Hand translations into PSP of the unrealisable specifications from the 2026 Synthesis Competition (SYNTCOMP) in `examples/syntcomp-unreal/`. Each directory has the name of its Temporal Logic Synthesis Format (TLSF) source there. The translations were drafted from the checked FRETISH translations of the same sources in `../syntcomp-unreal-fret/`, one PSP requirement per FRETISH requirement.

On this branch the directory holds 250 records: 232 translations and 18 `unrepresentable.json`. Of the 232, 22 are the original hand translations and 210 come from a pass over 228 half-b sources (210 translated, 18 recorded unrepresentable). A parallel half-a pass adds further names to this directory on its own branch, so the committed whole-corpus total is larger than the figures here.

- `spec.psp` is the translation, with readable atom names. A guarantee or assumption is either a PSP pattern or a `{"fixed": "<LTL>"}` entry carrying the source's exact lowering where no pattern applies.
- `atoms.json` maps each readable name to the atom of the `syfco -f basic` lowering of the source, one to one. Each atom stays on its source side, so inputs stay inputs.
- `lift.json`, in 36 directories, holds the source split as `g0 & (assume -> g1)` in its own atoms, for a source that states part of its guarantees outside the implication.
- `parts.json` pairs each source conjunct with the requirements that translate it, for the by-parts check.
- `combos.json` appears when one source conjunct needed several requirements together; it names their indices, the source conjunct verbatim, and a justification.
- `notes.md` lists each fixed entry and why no pattern states it, and, for the arbiter and `moddifiedledmatrix4x` records, a `## Check` section with the solver basis.
- `unrepresentable.json`, the only file in 18 directories, holds the blocking conjunct verbatim and why no PSP form was found.
- `checks.csv` has one row per translated half-b source, with its mechanism and solver basis.

Each query was checked with two solvers, black and `ltlfilt --equivalent-to` (Spot). A query is `!(phi <-> psi)`; black must return UNSAT and ltlfilt must report equivalence. The half-b pass settles into these classes:

- **Equivalent (8).** The lowering of `spec.psp` (`ltl`), with the atoms renamed by `atoms.json`, is equivalent to the source (the `strict` query).
- **Equivalent after lift (26).** The source has the shape `g0 & (assume -> g1)`, which PSP cannot state, because a PSP spec lowers as assumptions -> guarantees. The translation states `g0` as a guarantee, and each of `assume`, `g0` and `g1` is equivalent to its counterpart in `lift.json`.
- **Equivalent by parts (176).** The source is `A -> (G(asserts) & guarantees)`, a conjunction under the assumptions, and each part is checked as `(context -> source conjunct) == (context -> requirements)`. 167 split the TLSF sections; 9 split per requirement (`shpart`) where the whole query times out.

203 of the 210 pass under both solvers. The other 7 are black-only, per Ben's decision, matching the FRETISH corpus: black is equivalent on every query of the accepting mechanism and no query is `different`, but ltlfilt cannot decide the spec.

- Six arbiters — `full-arbiter-unreal1-pb-2-{21,22,24,26}-pe`, `prioritized-arbiter-unreal1-pb-5-32-pe` and `-pb-6-32-pe` — carry parts with a chain of X operators as deep as the latency bound (X^32 at the `-32` instances). A bounded ltlfilt pass settles 865 of the 894 arbiter parts; the 29 deep parts time out and black carries them.
- `moddifiedledmatrix4x`'s guarantee exceeds Spot's limit of 32 acceptance sets, so ltlfilt exits before deciding it. black settles the lifted original, assumption and guarantee sides in a few minutes each.

The paired-request ASSERT `(r_i & X r_j) -> X^k(g_i & g_j)` has a conclusion that the mutual-exclusion ASSERT makes false at every tick, so for `k >= 2` the rule becomes `G(r_i -> X !r_j)`; the by-parts check proves this per instance, as in the FRETISH corpus. `experiments/psp-check/syntcomp_psp_check.py` writes and answers the queries.
