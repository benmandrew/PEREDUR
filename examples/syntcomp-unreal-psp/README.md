# SYNTCOMP unrealisable specifications in PSP

PSP translations of the unrealisable specifications from the 2026 Synthesis Competition (SYNTCOMP) in `examples/syntcomp-unreal/`. Each directory has the name of its Temporal Logic Synthesis Format (TLSF) source there. Of the 413 sources, 385 have a translation here and 28 have a record of why none can be repaired. The translations come from three passes: 22 hand translations, the 163-name half-a list (`~/translate/psp-a.txt`) and the 228-name half-b list. Both halves work under the fixed-entry addendum (2026-12-08), described below.

- `spec.psp` is the translation, with readable atom names. A guarantee or assumption is either a PSP pattern or a `{"fixed": "<LTL>"}` entry carrying the source's exact lowering where no pattern applies. Repair never weakens a fixed entry.
- `atoms.json` maps each readable name to the atom of the `syfco -f basic` lowering of the source, one to one. Each atom stays on its source side, so inputs stay inputs. On half a it is the identity map.
- `lift.json`, in 36 directories, holds the source split as `g0 & (assume -> g1)` in its own atoms, for a source that states part of its guarantees outside the implication.
- `parts.json`, in 186 directories, pairs each source conjunct with the requirements that translate it, for the by-parts check.
- `combos.json`, in 13 directories, appears when one source conjunct needed several requirements together; it names their indices, the source conjunct verbatim, and a justification.
- `notes.md` lists each fixed entry and why no pattern states it. For the arbiter and `moddifiedledmatrix4x` translations of half b it also has a `## Check` section with the solver basis.
- `unrepresentable.json`, the only file in 28 directories, holds the reason `no weakenable guarantee` and the blocking conjunct verbatim.
- `checks.csv` has one row per source, with its family, check mechanism (`strict`, `lift`, `parts`, `parts(sh)`, `strict-or-parts` or `unrepresentable`), solver basis and a note.

## Method

Each source conjunct becomes a weakenable PSP pattern whose lowering equals it, or a verbatim `fixed` raw-LTL entry, so the translation is equivalent to the source by construction. The patterns used are universality globally (`G phi`), response globally (`G(P -> F S)` and `G F phi`), and precedence with `p = true` for a tick-0 propositional; every other conjunct is `fixed`. The 22 hand translations and the half-b translations were drafted from the checked FRETISH translations of the same sources in `../syntcomp-unreal-fret/`, one PSP requirement per FRETISH requirement and in the same order, so that the by-parts check carries over. Half a was translated mechanically from the source.

## Checks

Each translation was checked against its source with two solvers, black and `ltlfilt --equivalent-to` (SPOT). A query is `!(phi <-> psi)`: black must return UNSAT and ltlfilt must report equivalence. No translation was `different`, and the solvers never disagreed. Every translation falls into one class:

- **Equivalent (130).** The lowering of `spec.psp` (`ltl`), with the atoms renamed by `atoms.json`, is equivalent to the source by the whole-formula query (`strict`). These are 15 hand translations, 8 of half b and 107 of half a.
- **Equivalent after lift (33).** The source has the shape `g0 & (assume -> g1)`, which PSP cannot state, because a PSP specification lowers as assumptions -> guarantees. The translation states `g0` as a guarantee, so its lowering is `assume -> (g0 & g1)`, and instead each of `assume`, `g0` and `g1` is equivalent to its counterpart in `lift.json`. These are 7 hand translations (`checktimer-54e1f7d2`, `checktimer-fa8592c8`, `onecounterinrange`, `system-b0840146`, `twocounters`, `twocountersinrange` and `underapproxdemo2`) and 26 of half b.
- **Equivalent by parts (222).** The source is `A -> (G(asserts) & guarantees)`, a conjunction under the assumptions, and each part is checked as `(context -> source conjunct) == (context -> requirements)`. On half b, 167 split the TLSF sections (`parts`) and 9 split per requirement (`parts(sh)`) where the whole query times out. On half a, 46 map each source conjunct one to one onto a requirement, so each pair `source_i xor lowering_i` is checked on its own. The by-parts route settles the large arbiter, load-balancer and `ltl2dba-c2` specifications whose whole-formula query times out or exceeds SPOT's limit of 32 acceptance sets.

The half-a pass recorded its route only in aggregate (107 whole, 46 by parts), so its 153 rows in `checks.csv` read `strict-or-parts`. The other counts above are the rows of `checks.csv`.

### Accepted on black alone

Of the 385 translations, 378 pass under both solvers. The other 7, all from half b, rest on black alone: black is equivalent on every query of the accepting mechanism and no query is `different`, but ltlfilt cannot decide the specification. The author decided on 2026-12-08 to accept these on black's check alone, as the FRETISH corpus accepted the same specifications. Each has `black-only` in the `solvers` column of `checks.csv`.

- Six arbiters, `full-arbiter-unreal1-pb-2-{21,22,24,26}-pe`, `prioritized-arbiter-unreal1-pb-5-32-pe` and `prioritized-arbiter-unreal1-pb-6-32-pe`, carry parts with a chain of X operators as deep as the latency bound (X^32 at the `-32` instances). A bounded ltlfilt pass settles 865 of the 894 arbiter parts; the 29 deep parts time out and black carries them.
- `moddifiedledmatrix4x`'s guarantee exceeds SPOT's limit of 32 acceptance sets, so ltlfilt exits before deciding it. black settles the lifted original, assumption and guarantee sides in a few minutes each.

The paired-request ASSERT `(r_i & X r_j) -> X^k(g_i & g_j)` has a conclusion that the mutual-exclusion ASSERT makes false at every tick, so for `k >= 2` the rule becomes `G(r_i -> X !r_j)`; the by-parts check proves this per instance, as in the FRETISH corpus.

## Unrepresentable records

A specification is excluded only when every guarantee conjunct must be `fixed`: then no pattern slot can be weakened and the specification cannot be repaired. `<name>/unrepresentable.json` records the reason `no weakenable guarantee` and the blocking conjunct. The 28 records are:

- **`ltl2dba-r-pb-{2,3,4,5,6,7,8,10,11}-pe` (9), `ltl2dba-theta-pb-*-pe` (15) and `ltl2dba27` (1).** The sole guarantee is a temporal biconditional `phi <-> G F acc` with `phi` temporal. Both sides are temporal, so neither implication of the split is a pattern and no propositional part can be moved out.
- **`lilydemo01`, `lilydemo02` and `lilydemo04-modified` (3).** Every guarantee is a next-step or until obligation, such as `G(req -> X(...))`, `G(grant -> X !grant)` or `G(cancel -> (!grant U go))`, and PSP has no next operator. `lilydemo01` and `lilydemo04-modified` are translated in the FRETISH corpus, which has NextTimepoint, and are excluded only here.

Unrepresentable means that no weakenable form was found. It is not a proof that none exists.
