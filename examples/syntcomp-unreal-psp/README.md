# SYNTCOMP unrealisable specifications in PSP

Hand translations into PSP of 22 of the 413 specifications in `examples/syntcomp-unreal/`. Each directory has the name of its TLSF source there.

- `spec.psp` is the translation, with readable atom names.
- `atoms.json` maps each readable name to the atom of the `syfco -f basic` lowering of the source, one to one.
- `lift.json`, in 10 directories, holds the source split as `g0 & (assume -> g1)` in its own atoms, for a source that states part of its guarantees outside the implication. Seven of the checks below use it.

The translations were drafted from checked FRETISH translations of the same sources, and each one was checked against its source with two solvers, black and `ltlfilt --equivalent-to`, which had to agree:

- For 15 specifications, the lowering of `spec.psp` (`ltl`), with the atoms renamed by `atoms.json`, is equivalent to the source.
- For the other 7 (`checktimer-54e1f7d2`, `checktimer-fa8592c8`, `onecounterinrange`, `system-b0840146`, `twocounters`, `twocountersinrange` and `underapproxdemo2`), the source has the shape `g0 & (assume -> g1)` with `g0` over outputs only. PSP has no guarantee outside the implication, so the translation states `g0` as a guarantee, and its lowering is `assume -> (g0 & g1)`, which is not equivalent to the source. Instead, each of `assume`, `g0` and `g1` is equivalent to its counterpart in `lift.json`.

The other 391 SYNTCOMP specifications have no PSP translation here. A 23rd, `jarvis-philippe-484face8`, is left out because the solvers timed out on one of its three parts.

## Unrepresentable records

Where no PSP translation exists, `<name>/unrepresentable.json` records the verbatim blocking TLSF conjunct and why no PSP form exists, in the format of the FRETISH pass (`examples/syntcomp-unreal-fret/TRANSLATING.md`). One half of the SYNTCOMP list (163 names, `~/translate/psp-a.txt`) carries these records, and all 163 are unrepresentable, with none translated and none left out for a solver timeout. The dominant blockers:

- **The benchmark families (125).** The 45 round-robin-arbiter and 54 load-balancer instances carry `X` (next) in their ASSUME/ASSERT conjuncts — request stability `G(... (r & !g) -> X r ...)`, an X-guarded until, or `!(F G ...)` — and the 26 ltl2dba instances guarantee a biconditional `phi <-> G F acc` between temporal formulas. PSP has no next operator, no `F G`, and no biconditional between temporal formulas.
- **The next-step TSL specs (18).** The 11 onecounter variants and 7 further TSL specs (`checkdoor`, `core-66f450a4`, `lilydemo04-modified`, `test8`, `test9`, `twocountersgui`, `twocountersrefined`) each rest on a next-step obligation `G(C -> X ...)` — stability one tick later, an X-release, or a shifted window `[t+1, t+n]`. FRETISH translated these with NextTimepoint, which PSP lacks; PSP's after-Q scope opens only at the first Q and cannot replicate it.
- **The recurrence-class TSL specs (20).** The remaining TSL specs (`alllights`, `allshades`, `checkcoffemachine`, `checklight`, `coffee`, `core-4b5a2bad`, `core-fa4d4ce3`, `devicebehaviorchec`, `felixspecfixed3-core`, `intenddemo`, `light`, `lightstotal`, `window2`) need an `F G`, a temporal disjunction, or a strong until / release nested under a temporal operator. PSP, like FRETISH, is a recurrence-class language, and its event-delimited scopes add only bounded or first-occurrence bodies, so they do not help.

PSP's lack of a next operator is the single most pervasive gap across the half: `X` appears in every round-robin (45), every load-balancer (54) and every next-step TSL spec (18), so 117 of the 163 contain a next obligation that PSP cannot state. The other 46 are the 26 ltl2dba biconditionals and the 20 recurrence-class TSL specs that need an `F G` or a nested until / release.
