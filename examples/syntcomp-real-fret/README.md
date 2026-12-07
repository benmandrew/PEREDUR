# SYNTCOMP 2026 realisable bases in FRETISH

Hand translations into FRETISH of 33 of the 35 realisable SYNTCOMP 2026 bases listed in `bases-b.tsv`. The source of each is the lowered TLSF in `examples/syntcomp26/lowered/<stem>.tlsf`; each directory is named for that stem. These seed the mutant corpus, so each live guarantee conjunct is a separate requirement, in source order.

- `spec.json` is the translation, with readable `lower_snake_case` atom names.
- `atoms.json` maps each readable name to the atom of the lowering of the source, one to one; inputs stay inputs.
- `lift.json`, in 19 directories, holds the source split as `g0 & (assume -> g1)` in its own atoms, for a source that states part of its guarantees outside the implication.
- `notes.md` lists each `fixed` raw-LTL requirement and why the conjunct has no weakenable pattern or sentence form.
- `unrepresentable.json`, in 2 directories, replaces the files above when every guarantee conjunct is fixed, so no weakening can repair the spec.

A conjunct that has a weakenable form is translated as that form (a Dwyer pattern in PSP, a condition-type-and-timing requirement in FRETISH). A conjunct with no such form — a next-step obligation `G(c -> X r)`, a release or until under a temporal operator, a biconditional or disjunction of temporal formulas — is a `fixed` entry that repair never weakens.

Each translation was checked against its source with two solvers, black and `ltlfilt --equivalent-to`, which had to agree, at a limit of 300 s per query per tool:

- For 14 bases, the lowering of `spec.json` (`ltl`), with the atoms renamed by `atoms.json`, is equivalent to the source.
- For 19 bases, the source has the shape `g0 & (assume -> g1)` with `g0` over outputs only. The translation states `g0` as a guarantee, so its lowering is `assume -> (g0 & g1)`, not equivalent to the source; instead each of `assume`, `g0` and `g1` is equivalent to its counterpart in `lift.json`.

No translation exists for `collector-v2-pb-7-pe`, `collector-v3-pb-3-pe`: every guarantee conjunct is a fixed raw-LTL entry, so the spec has no weakenable guarantee and repair cannot act on it.

