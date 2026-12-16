# SYNTCOMP 2026 realisable bases in PSP

Hand translations into PSP of the 77 realisable specifications from the 2026 Synthesis Competition (SYNTCOMP) chosen as bases for the seeded corpus, at most 2 per cluster. Each directory is named for its lowered Temporal Logic Synthesis Format (TLSF) source, `examples/syntcomp26/lowered/<name>.tlsf`. Of the 77, 72 have a translation and 5 have a record of why none was found. Each live guarantee conjunct is a separate requirement, in source order, so a mutant can fault one conjunct at a time. The FRETISH translations in `../syntcomp-real-fret/` use the same atom names.

- `spec.psp` is the translation, with readable atom names. A requirement is either a pattern (with its propositional fields) or a `{"fixed": "<LTL>"}` entry, whose raw LTL is its whole lowering and which repair never weakens.
- `atoms.json` maps each readable name to the atom of the `ltl` lowering of the source, one to one. Each atom stays on its source side, so inputs stay inputs.
- `lift.json`, in 35 directories, holds the source split as `g0 & (assume -> g1)` in its own atoms, for a source that states part of its guarantees outside the implication.
- `parts.json`, in 2 directories, pairs each source conjunct with the requirements that translate it, for the by-parts check.
- `notes.md`, in 48 directories, lists each fixed entry and the operator that blocks a pattern form.
- `unrepresentable.json`, in 5 directories, is the only file there. It holds the blocking conjunct verbatim and the reason.

The conjuncts with no PSP pattern form are the fixed entries. PSP has no next-step and no initial pattern, so these include anything that needs `X` or constrains tick 0 alone, as well as a release or until under a temporal operator and a biconditional or disjunction of temporal formulas.

`checks.csv`, written by `scripts/import_translated_bases.py`, gives each directory's class below, read from these files, and for each checked translation the verdict of `realize --timeout 10`. `spireadmanag`, equivalent after lift, is found unrealizable, though its source is realisable, so it is no seeded base. `scripts/build_registry.py` reads the file, and the PSP seeded corpus takes its bases from it.

`scripts/syntcomp_fret_check.py` checked each translation with two solvers, black and `ltlfilt --equivalent-to` (SPOT), at 300 s per query per tool. Neither solver refuted any query, and the two never disagreed. For 35 of the bases both solvers proved every query; for the other 42 a query counted as settled when either solver proved it. Every source falls into one class:

- **Equivalent (37).** The lowering of `spec.psp` (`ltl`), with the atoms renamed by `atoms.json`, is equivalent to the source.
- **Equivalent after lift (33).** The source has the shape `g0 & (assume -> g1)`, which PSP cannot state, because PSP has no guarantee outside the implication. The translation's lowering is `assume -> (g0 & g1)`, so instead each part of the split is checked against its counterpart in `lift.json`.
- **Equivalent by parts (2).** The two `felixspecfixed` lift specifications, whose whole `g0 & g1` check timed out at 300 s. Both sides are conjunctions, so each source conjunct pairs with its requirements and is checked alone, and every part is equivalent. Both are marked unverified (`unverified.json`): a translation is used only when one solver settles its whole-formula or lift queries (decided 2026-12-08), so these two are not seeded.
- **Unrepresentable (5).** `amba-decomposed-encode-pb-10-pe` (every guarantee conjunct is a next-step biconditional), `amba-decomposed-tburst4` (a next-step obligation with a tick-0 guarantee), and `generalized-buffer-pb-2-pe`, `collector-v2-pb-7-pe` and `collector-v3-pb-3-pe` (as in FRETISH) have no weakenable guarantee, so repair cannot act on them.
