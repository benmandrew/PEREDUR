# SYNTCOMP realisable specifications in FRETISH

Hand translations into FRETISH of 42 realisable specifications from the 2026 Synthesis Competition (SYNTCOMP), the half listed as `bases-a`. Each directory is named for its lowered Temporal Logic Synthesis Format (TLSF) source under `examples/syntcomp26/lowered/<name>.tlsf`. Of the 42, 41 have a translation and 1 has a record of why none was found.

- `spec.json` is the translation, with readable `lower_snake_case` atom names. A requirement is either a FRETISH sentence or a `{"fixed": "<LTL>"}` entry, whose raw LTL is its whole lowering and which repair never weakens.
- `atoms.json` maps each readable name to the atom of the `ltl` lowering of the source, one to one. Each atom stays on its source side, so inputs stay inputs.
- `lift.json`, in 16 directories, holds the source split as `g0 & (assume -> g1)` in its own atoms, for a source that states part of its guarantees outside the implication.
- `combos.json`, in 2 directories, appears when one source conjunct needed several FRETISH requirements together, an After-scope construction for the prioritised arbiter's `X(p U g_m)`. It names their indices, the source conjunct verbatim, and a case-by-case justification.
- `parts.json`, in 2 directories, pairs each source conjunct with the requirements that translate it, for the by-parts check.
- `notes.md`, in 22 directories, lists each fixed entry and the operator that blocks a sentence form.
- `unrepresentable.json`, in 1 directory, is the only file there. It holds the blocking conjunct verbatim and the reason.

Each query was checked with two solvers, black and `ltlfilt --equivalent-to` (SPOT), at 300 s per query per tool. A query counts as settled when either solver proves it and neither refutes it; the two never disagreed. Every source falls into one class:

- **Equivalent (25).** The lowering of `spec.json` (`ltl`), with the atoms renamed by `atoms.json`, is equivalent to the source.
- **Equivalent after lift (14).** The source has the shape `g0 & (assume -> g1)`, which FRETISH cannot state, because a FRETISH spec lowers as assumptions -> guarantees. Each of `assume`, `g0 & g1` and the whole split is equivalent to its counterpart in `lift.json`.
- **Equivalent by parts (2).** The two `felixspecfixed` lift specifications, whose whole `g0 & g1` check timed out at 300 s. Both sides are conjunctions, so each source conjunct pairs with its requirements and is checked alone, and every part is equivalent.
- **Unrepresentable (1).** `generalized-buffer-pb-2-pe` has no weakenable guarantee: its five guarantee conjuncts are each an implication with a distinct temporal environment antecedent, so each slot can only be a fixed entry, and a specification with no weakenable guarantee cannot be repaired.

A requirement, weakenable or fixed, translates one live guarantee-side conjunct throughout. The conjuncts with no FRETISH sentence form are the fixed entries: a next-step obligation, a strong until or release under `X`, an `F` whose target is a weak-until, an `X F`, or a tick-0-only guarantee.
