# SYNTCOMP unrealisable specifications in PSP

Hand translations into PSP of 22 of the 413 specifications in `examples/syntcomp-unreal/`. Each directory has the name of its TLSF source there.

- `spec.psp` is the translation, with readable atom names.
- `atoms.json` maps each readable name to the atom of the `syfco -f basic` lowering of the source, one to one.
- `checks.csv` gives each translation's class, `equivalent` or `equivalent-after-lift`, as below, for `scripts/build_registry.py`.
- `lift.json`, in 10 directories, holds the source split as `g0 & (assume -> g1)` in its own atoms, for a source that states part of its guarantees outside the implication. Seven of the checks below use it.

The translations were drafted from checked FRETISH translations of the same sources, and each one was checked against its source with two solvers, black and `ltlfilt --equivalent-to`, which had to agree:

- For 15 specifications, the lowering of `spec.psp` (`ltl`), with the atoms renamed by `atoms.json`, is equivalent to the source.
- For the other 7 (`checktimer-54e1f7d2`, `checktimer-fa8592c8`, `onecounterinrange`, `system-b0840146`, `twocounters`, `twocountersinrange` and `underapproxdemo2`), the source has the shape `g0 & (assume -> g1)` with `g0` over outputs only. PSP has no guarantee outside the implication, so the translation states `g0` as a guarantee, and its lowering is `assume -> (g0 & g1)`, which is not equivalent to the source. Instead, each of `assume`, `g0` and `g1` is equivalent to its counterpart in `lift.json`.

The other 391 SYNTCOMP specifications have no PSP translation here. A 23rd, `jarvis-philippe-484face8`, is left out because the solvers timed out on one of its three parts.
