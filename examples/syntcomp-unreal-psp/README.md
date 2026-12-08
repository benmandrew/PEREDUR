# SYNTCOMP unrealisable specifications in PSP

PSP translations of the unrealisable specifications in `examples/syntcomp-unreal/`. Each directory has the name of its TLSF source there. There are two groups: 22 hand translations (described first), and the 163-name "half a" list (`~/translate/psp-a.txt`), translated mechanically under the fixed-entry addendum (the "Half a" section below).

The 22 hand translations are of 22 of the 413 specifications.

- `spec.psp` is the translation, with readable atom names.
- `atoms.json` maps each readable name to the atom of the `syfco -f basic` lowering of the source, one to one.
- `lift.json`, in 10 directories, holds the source split as `g0 & (assume -> g1)` in its own atoms, for a source that states part of its guarantees outside the implication. Seven of the checks below use it.

The translations were drafted from checked FRETISH translations of the same sources, and each one was checked against its source with two solvers, black and `ltlfilt --equivalent-to`, which had to agree:

- For 15 specifications, the lowering of `spec.psp` (`ltl`), with the atoms renamed by `atoms.json`, is equivalent to the source.
- For the other 7 (`checktimer-54e1f7d2`, `checktimer-fa8592c8`, `onecounterinrange`, `system-b0840146`, `twocounters`, `twocountersinrange` and `underapproxdemo2`), the source has the shape `g0 & (assume -> g1)` with `g0` over outputs only. PSP has no guarantee outside the implication, so the translation states `g0` as a guarantee, and its lowering is `assume -> (g0 & g1)`, which is not equivalent to the source. Instead, each of `assume`, `g0` and `g1` is equivalent to its counterpart in `lift.json`.

The other 391 SYNTCOMP specifications have no hand translation here. A 23rd, `jarvis-philippe-484face8`, is left out because the solvers timed out on one of its three parts.

## Half a: translations under the fixed-entry addendum

The 163-name half-a list carries a mechanical translation of each specification, built under the fixed-entry addendum (2026-12-08). Each source conjunct becomes a weakenable PSP pattern whose lowering equals it, or a verbatim `fixed` raw-LTL entry that repair never weakens. The translation is then equivalent to the source by construction. The patterns used are universality globally (`G phi`), response globally (`G(P -> F S)` and `G F phi`), and precedence with `p = true` for a tick-0 propositional; every other conjunct is `fixed`. Atoms are the identity map (readable name = original TLSF atom); every atom on this half is lowercase and passes the atom screen, so the map is a one-to-one bijection with input and output sides preserved. These directories hold `spec.psp`, `atoms.json` and `notes.md`, and no `lift.json`.

Of the 163, **153 have a translation and 10 are excluded**. Each translation was checked against its source with black and `ltlfilt --equivalent-to`, which had to agree; nothing is accepted on argument alone. 107 are equivalent by the whole-formula query, and 46 by parts: the translator maps each source conjunct one to one onto a requirement, so each conjunct-pair (`source_i xor lowering_i`) is checked on its own, and every pair was proved by both solvers. The by-parts route settles the large load-balancer, round-robin and `ltl2dba-c2` specifications whose whole-formula query times out or exceeds SPOT's 32-acceptance-set limit. No translation was `different`, and the solvers never disagreed. The weakenable-guarantee count per translated spec ranges 1 to 7 (distribution 1:42, 2:25, 3:43, 4:26, 5:14, 6:2, 7:1). `notes.md` lists each `fixed` entry and why no pattern states it.

## Unrepresentable records

A specification is excluded only when every guarantee conjunct must be `fixed`: then no pattern slot can be weakened and the specification cannot be repaired. `<name>/unrepresentable.json` records the reason `no weakenable guarantee` and, for each guarantee conjunct, its precise blocker. The 10 excluded on half a:

- **`ltl2dba-r-pb-{2,3,4,5,6,7,8,10,11}` (9).** The sole guarantee is a temporal biconditional `(conjunction of G F / F G terms) <-> G F acc`. Both sides are temporal, so neither implication of the split is a pattern and no propositional part can be moved out. The blocker is the biconditional, not the `F G` alone.
- **`lilydemo04-modified` (1).** Its three guarantees are next-step and until obligations (`G(req -> X(...))`, `G(grant -> X !grant)`, `G(cancel -> (!grant U go))`). PSP has no next operator. FRETISH states the next-step ones with NextTimepoint, so this specification is translated in the FRETISH corpus and excluded only here.
