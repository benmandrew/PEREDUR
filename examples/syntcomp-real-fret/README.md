# SYNTCOMP 2026 realisable bases in FRETISH

Hand translations into FRETISH of the 77 realisable specifications from the 2026 Synthesis Competition (SYNTCOMP) chosen as bases for the seeded corpus, at most 2 per cluster. Each directory is named for its lowered Temporal Logic Synthesis Format (TLSF) source, `examples/syntcomp26/lowered/<name>.tlsf`. Of the 77, 74 have a translation and 3 have a record of why none was found. Each live guarantee conjunct is a separate requirement, in source order, so a mutant can fault one conjunct at a time.

- `spec.json` is the translation, with readable `lower_snake_case` atom names. A requirement is either a FRETISH sentence or a `{"fixed": "<LTL>"}` entry, whose raw LTL is its whole lowering and which repair never weakens.
- `atoms.json` maps each readable name to the atom of the `ltl` lowering of the source, one to one. Each atom stays on its source side, so inputs stay inputs.
- `lift.json`, in 35 directories, holds the source split as `g0 & (assume -> g1)` in its own atoms, for a source that states part of its guarantees outside the implication.
- `combos.json`, in 2 directories, appears when one source conjunct needed several FRETISH requirements together, an After-scope construction for the prioritised arbiter's `X(p U g_m)`. It names their indices, the source conjunct verbatim, and a case-by-case justification.
- `parts.json`, in 2 directories, pairs each source conjunct with the requirements that translate it, for the by-parts check.
- `notes.md`, in 41 directories, lists each fixed entry and the operator that blocks a sentence form.
- `unrepresentable.json`, in 3 directories, is the only file there. It holds the blocking conjunct verbatim and the reason.

The conjuncts with no FRETISH sentence form are the fixed entries: a next-step obligation such as `G(c -> X r)`, a strong until or release under a temporal operator, an `F` whose target is a weak until, an `X F`, a biconditional or disjunction of temporal formulas, or a tick-0-only guarantee.

`checks.csv`, written by `scripts/import_translated_bases.py`, gives each directory's class below, read from these files, and for each checked translation the verdict of `realize --timeout 10`. `spireadmanag`, equivalent after lift, is found unrealizable, though its source is realisable, so it is no seeded base. `scripts/build_registry.py` reads the file, and the FRETISH seeded corpus takes its bases from it.

`scripts/syntcomp_fret_check.py` checked each translation with two solvers, black and `ltlfilt --equivalent-to` (SPOT), at 300 s per query per tool. Neither solver refuted any query, and the two never disagreed. For 35 of the bases both solvers proved every query; for the other 42 a query counted as settled when either solver proved it. Every source falls into one class:

- **Equivalent (39).** The lowering of `spec.json` (`ltl`), with the atoms renamed by `atoms.json`, is equivalent to the source.
- **Equivalent after lift (33).** The source has the shape `g0 & (assume -> g1)`, which FRETISH cannot state, because a FRETISH spec lowers as assumptions -> guarantees. The translation's lowering is `assume -> (g0 & g1)`, so instead each part of the split is checked against its counterpart in `lift.json`.
- **Equivalent by parts (2).** The two `felixspecfixed` lift specifications, whose whole `g0 & g1` check timed out at 300 s. Both sides are conjunctions, so each source conjunct pairs with its requirements and is checked alone, and every part is equivalent. Both are marked unverified (`unverified.json`): a translation is used only when one solver settles its whole-formula or lift queries (decided 2026-12-08), so these two are not seeded.
- **Unrepresentable (3).** `generalized-buffer-pb-2-pe`, `collector-v2-pb-7-pe` and `collector-v3-pb-3-pe` have no weakenable guarantee: every guarantee conjunct can only be a fixed entry, so repair cannot act on them.
