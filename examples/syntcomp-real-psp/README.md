# SYNTCOMP realisable specifications in PSP

Hand translations into PSP of 42 realisable specifications from the 2026 Synthesis Competition (SYNTCOMP), the half listed as `bases-a`. Each directory is named for its lowered Temporal Logic Synthesis Format (TLSF) source under `examples/syntcomp26/lowered/<name>.tlsf`. Of the 42, 39 have a translation and 3 have a record of why none was found. They were drafted from the checked FRETISH translations in `../syntcomp-real-fret/`.

- `spec.psp` is the translation, with readable atom names. A requirement is either a pattern (with its propositional fields) or a `{"fixed": "<LTL>"}` entry, whose raw LTL is its whole lowering and which repair never weakens.
- `atoms.json` maps each readable name to the atom of the `ltl` lowering of the source, one to one.
- `lift.json`, in 16 directories, holds the source split as `g0 & (assume -> g1)` in its own atoms, for a source that states part of its guarantees outside the implication.
- `parts.json`, in 2 directories, pairs each source conjunct with the requirements that translate it, for the by-parts check.
- `notes.md`, in 26 directories, lists each fixed entry and the operator that blocks a pattern form.
- `unrepresentable.json`, in 3 directories, is the only file there. It holds the blocking conjunct verbatim and the reason.

Each query was checked with two solvers, black and `ltlfilt --equivalent-to` (SPOT), at 300 s per query per tool. A query counts as settled when either solver proves it and neither refutes it; the two never disagreed. Every source falls into one class:

- **Equivalent (23).** The lowering of `spec.psp` (`ltl`), with the atoms renamed by `atoms.json`, is equivalent to the source.
- **Equivalent after lift (14).** The source has the shape `g0 & (assume -> g1)`, which PSP cannot state, because PSP has no guarantee outside the implication. Each of `assume`, `g0 & g1` and the whole split is equivalent to its counterpart in `lift.json`.
- **Equivalent by parts (2).** The two `felixspecfixed` lift specifications, whose whole `g0 & g1` check timed out at 300 s. Both sides are conjunctions, so each source conjunct pairs with its requirements and is checked alone, and every part is equivalent.
- **Unrepresentable (3).** `amba-decomposed-encode-pb-10-pe`, `amba-decomposed-tburst4` and `generalized-buffer-pb-2-pe` have no weakenable guarantee. PSP has no next-step and no initial pattern, so a source whose every guarantee conjunct is a next-step biconditional (amba-encode), a next-step obligation with a tick-0 guarantee (amba-tburst4), or a per-conjunct environment implication (generalized-buffer) can only be stated as fixed entries, and a specification with no weakenable guarantee cannot be repaired.

A requirement, weakenable or fixed, translates one live guarantee-side conjunct throughout. The conjuncts with no PSP pattern form are the fixed entries: anything needing a next step (`X`) or a tick-0-only constraint, which PSP has no pattern for.
