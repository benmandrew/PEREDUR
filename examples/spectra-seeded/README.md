# Spectra seeded corpus

Each subject is an unrealisable Spectra specification, made from a realisable base B by composing 2 to 4 faults. B is the subject's one *ideal*, and the subject records it as its `fixes`. The mutants stay `.spectra` files inside Generalised Reactivity(1) (GR(1)), because the GR(1) repair tools read Spectra. The corpus is seeded and selected as the TLSF and FRETISH seeded corpora are, so the three languages' seeded corpora share one design. `scripts/seed_corpus.py --lang spectra` writes it, and its docstring gives the filters.

## Fault classes

A *fault class* names the kind of edit, and `spectra::seeded_edits` lists every single edit of a specification. The classes mirror `tlsf::seeded_edits` on the Spectra syntax tree, with the same names and polarity rules. A slot is a `gar` constraint, and each `asm` takes only `drop-assumption`. At a node in positive position, three classes strengthen a guarantee: `drop-disjunct`, `drop-antecedent` and `narrow-literal` (`l` to `l & m`). At the root of a `GF p` guarantee, `justice-to-safety` turns it into `G p`. In negative position, `drop-conjunct` and `widen-literal` (`l` to `l | m`) strengthen. The sideways classes are `flip-literal`, `swap-signal` (to a variable of the same kind and type), `reverse-implication`, `change-value` (`x = V` to `x = W`, also under `!=`) and `drop-next` (`next(e)` to `e`). No class adds `next`, so an `ini` or `GF` body stays free of it. Monitors, defines, predicate and pattern bodies, and domain constraints are never edited. "Seeded faults" in `docs/dev/spectra.md` gives the full rules.

## Bases

`bases.tsv` names 28 bases, all realisable SYNTECH17 specifications from `examples/spectra-syntech/SYNTECH17/all_realizable`, with source `spectra-specs-aa9ddb4` and ids `st-<stem>`. The vendored files come from the spectra-specs repository at commit aa9ddb4. The corpus tracks no base files of its own; `fixes/base.spectra` in each subject is a copy, with its import rewritten (see "Imports").

Each base has a *cluster*, the system it belongs to, since the bases of one system are not independent. The cluster is the system that the stem names, so `V0_ConvoyCar_…` and `v1_ConvoyCar_…` join `ConvoyCar`, and `SimpleVehicle2_…` joins `SimpleVehicle`. The 28 bases fall in 5 clusters. Every base is seeded.

## Seeding

`sample-mutants --spectra-seeded --edit-sizes 2,3,4` draws 15 candidates from each base with seed 20261210. Each candidate takes a size uniformly from 2, 3 and 4, the same distribution as the other seeded corpora. Each step drops an assumption with odds 0.1, or else draws one guarantee's faults. A step reads the specification as the earlier steps left it, so edits can stack on one constraint.

A candidate passes the filters when `compare` finds it strictly stronger than B or incomparable with it, `realize` finds it unrealisable, each `gar` constraint is realisable alone under its assumptions, and its sections are satisfiable together. The filters run in that order. 131 of the 420 candidates pass. Of the 289 rejections, the relation dropped 6, `realize` 145 (the candidate was still realisable), the single-constraint check 75 and satisfiability 63.

## Trivial reversion and selection

`scripts/probe_seeded.py` estimates p1 and p2, the share of depth-1 and depth-2 mutation chains from the mutant that end realisable and imply B, with 5,000 draws for each depth. It draws each chain under the `base` arm, `sweep_O_base.toml`, as the TLSF probe does. Each subject had a budget of 3,600 s. The probe ran on av2 on 2026-12-10, with 12 jobs. A subject with p1 or p2 at 0.01 or above is *trivial*, and the rest are *headline*.

None of the 131 subjects that passed the filters is trivial. 20 ran out of budget and are in the stage `unprobed`: 11 in `ConvoyCar` and 9 in `SimpleVehicle`. The other 111 are headline.

`selected.txt` comes from `scripts/seed_corpus.py --lang spectra --merge` with `--cap 5 --target 0 --trivial 0`. Each cluster gives at most 5 headline subjects, the clusters take turns with no overall target, and no trivial controls join. The cap binds in `ConvoyCar` and `SimpleVehicle` only; the other three clusters give every headline subject they have. The 21 selected subjects come from 14 bases. 19 are incomparable with their base and 2 strictly stronger. They have 2, 3 and 4 edits in 2, 9 and 10 cases.

| Cluster | Bases | Candidates | Pass the filters | Trivial | Unprobed | Headline | Selected |
|---|---|---|---|---|---|---|---|
| `AirportShuttle` | 3 | 45 | 2 | 0 | 0 | 2 | 2 |
| `ConvoyCar` | 6 | 90 | 53 | 0 | 11 | 42 | 5 |
| `ParkingModule` | 2 | 30 | 5 | 0 | 0 | 5 | 5 |
| `SimpleVehicle` | 13 | 195 | 67 | 0 | 9 | 58 | 5 |
| `roboticarm` | 4 | 60 | 4 | 0 | 0 | 4 | 4 |
| All | 28 | 420 | 131 | 0 | 20 | 111 | 21 |

The fault-class table counts edits in the selected subjects, so a subject with two `flip-literal` steps counts twice. Classes absent from the table occur in no selected subject.

| Fault class | In selected subjects |
|---|---|
| `change-value` | 12 |
| `drop-antecedent` | 2 |
| `drop-assumption` | 13 |
| `drop-conjunct` | 1 |
| `drop-next` | 6 |
| `flip-literal` | 13 |
| `narrow-literal` | 11 |
| `reverse-implication` | 5 |
| `swap-signal` | 4 |
| `widen-literal` | 4 |

`scripts/run_experiments.py` registers the selected subjects as `SPECTRA_SEEDED_SPECS`, with the prefix `ss-`, and joins them into `SPECS`. Each has a directory under `subjects/` with `spec.spectra`, `fixes/base.spectra` and `seed.json`, which records the edits.

## Imports

The SYNTECH17 files import `DwyerPatterns.spectra` by a relative path, which breaks once a file moves. PEREDUR's reader checks only the import's name, but the GR(1) tools open the file. So `scripts/seed_corpus.py` rewrites each import of a subject to name, from the subject's own directory, the file its base imports. It does so when it writes a subject and again when `--merge` copies one in, resolving from the base that `seed.json` records, so a run written on another host merges correctly. `spec.spectra` imports `../../../spectra-syntech/SYNTECH17/patterns/DwyerPatterns.spectra`, and `fixes/base.spectra`, one directory deeper, imports `../../../../spectra-syntech/SYNTECH17/patterns/DwyerPatterns.spectra`. `scripts/test_seed_corpus.py` checks that every tracked subject's imports are the ones the merge writes.

## Files and regeneration

`mutants.csv.gz` has one row per candidate and the stage that dropped it. Only the selected subjects are tracked under `subjects/`.

To regenerate the corpus, generate the probe config, then run `scripts/seed_corpus.py --lang spectra --out <run dir>` and `scripts/probe_seeded.py --corpus <run dir> --config sweep_O_base.toml --budget 3600`. Write the tracked form with `scripts/seed_corpus.py --lang spectra --merge <run dirs> --probe <probe CSVs> --cap 5 --target 0 --trivial 0`.

Five clusters is a narrow base for a corpus. The cap of 5 holds `ConvoyCar` and `SimpleVehicle`, with 42 and 58 headline subjects, to 5 each, so neither outweighs the other three clusters, which offer 2, 5 and 4.
