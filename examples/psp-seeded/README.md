# PSP seeded corpus

Each subject is an unrealisable PSP specification made from a realisable base by composing 2 to 4 faults, so the base is a known repair of it and the subject records it as its one ideal. The corpus is seeded and selected as the FRETISH sideways corpus (`experiments/2026-11-18-seeded-corpus-sideways`) and the TLSF seeded corpus are. `scripts/seed_corpus.py --lang psp` writes it, and its docstring gives the filters.

## Fault classes

`psp::seeded_edits` lists every single edit of a specification (`docs/dev/psp.md`, "Seeded corpus"). `pattern-step`, `scope-step` and `count-step` go up the pattern, scope or count order, and `narrow-field` adds a literal to a formula field against its polarity. The sideways classes are `pattern-swap` and `scope-swap` (to an incomparable pattern or scope), `swap-delimiters`, `flip-literal` and `swap-signal`. `drop-assumption` tombstones one assumption.

## Bases

`bases.tsv` names 31 bases: the fixes of the 5 hand-written subjects, and 26 realisable SYNTECH17 imports from `examples/psp-syntech/`. Each base has a *cluster*: the hand-written example, or the SYNTECH17 project, with `AirportShuttleProject` folded into `AirportShuttle` and `SimpleVehicle2` into `SimpleVehicle`. A base is seeded when it has 3 to 20 live guarantees, as in the FRETISH corpus: 22 of the 31, in 7 of the 9 clusters. `psp-arbiter` and the `AirportShuttle` imports have 2 guarantees or fewer.

## Seeding

`sample-mutants --psp-seeded --edit-sizes 2,3,4 --max 75` draws 75 candidates from each base with seed `(20261120 ^ crc32(id)) & 0x7FFFFFFF`, so the 22 bases give 1,650 candidates, about the 1,680 of the FRETISH corpus. Each candidate takes a size uniformly from 2, 3 and 4. Each step drops an assumption with odds 0.1, or else draws a guarantee uniformly among those with a fault, then a fault class, then a fault, and edits can stack on one guarantee. The runs were on av2 and av3 on 2026-12-05.

A candidate passes the filters when `compare` finds it strictly stronger than its base or incomparable with it under the pair order, it is unrealisable, each of its live guarantees is realisable alone, and its requirements are satisfiable together. Of the 1,186 rejections, the relation dropped 11, `realize` 498, the single-guarantee check 496 and satisfiability 181. Every candidate of `roboticarm_Robot_74`, `roboticarm_Robot_234` and `roboticarm_Robot_227` was realisable or failed the single-guarantee check, so those 3 bases give no subject.

## Trivial reversion and selection

`scripts/probe_seeded.py` estimates p1 and p2, the share of depth-1 and depth-2 mutation chains from the mutant that end realisable and imply the base, with 5,000 draws for each depth, under the FRETISH probe's `base` arm (`sweep_O_base.toml`, from the `gen_configs.py` command in `experiments/2026-11-13-seeded-corpus/PLAN.md`). Each subject had a budget of 3,600 s. A subject with p1 or p2 at 0.01 or above is *trivial*, and the rest are *headline*.

2 of the 464 subjects that passed the filters are trivial, both at depth 1, and 1 (`SimpleVehicle_VehicleSpec_33__m33`) ran out of budget. Of the 461 headline subjects, 393 have p1 and p2 both at 0.

`selected.txt` follows the FRETISH `choose.py`, with the seeding seed 20261120. Each cluster's headline subjects are capped at 40 and drawn round-robin over its bases in a shuffled order, and the clusters then take turns until 120 are chosen. The 2 trivial subjects join as controls, short of the 10 the script asks for. Each selected subject's `seed.json` records its stratum, p1 and p2.

| | Bases seeded | Candidates | Pass the filters | Trivial | Unprobed | Headline | Selected headline | Selected trivial |
|---|---|---|---|---|---|---|---|---|
| Hand-written bases | 4 | 300 | 157 | 1 | 0 | 156 | 74 | 1 |
| SYNTECH17 bases | 18 | 1,350 | 307 | 1 | 1 | 305 | 46 | 1 |
| All | 22 | 1,650 | 464 | 2 | 1 | 461 | 120 | 2 |

The 7 clusters give 18 to 20 selected subjects each, apart from `ParkingModule`, whose one base has 8 headline subjects. Of the 461 headline subjects, 68 are strictly stronger than their base and 393 incomparable with it; of the 122 selected, 20 and 102. The selected subjects have 2, 3 and 4 edits in 40, 44 and 38 cases.

The table counts edits, so a subject with two `swap-signal` steps counts twice.

| Fault class | In candidates | In passing subjects | In headline subjects | In selected subjects |
|---|---|---|---|---|
| `count-step` | 9 | 6 | 6 | 1 |
| `drop-assumption` | 476 | 174 | 173 | 38 |
| `flip-literal` | 1,247 | 352 | 352 | 67 |
| `narrow-field` | 1,258 | 152 | 151 | 46 |
| `pattern-step` | 175 | 54 | 51 | 11 |
| `pattern-swap` | 184 | 41 | 41 | 20 |
| `scope-step` | 84 | 48 | 48 | 21 |
| `scope-swap` | 248 | 113 | 112 | 40 |
| `swap-delimiters` | 66 | 42 | 42 | 23 |
| `swap-signal` | 1,277 | 395 | 393 | 97 |

`scripts/run_experiments.py` registers the selected subjects as `PSP_SEEDED_SPECS`. Each has a directory under `subjects/` with `spec.psp`, `fixes/base.psp` and `seed.json`, which records the edits.

## Files and regeneration

`mutants.csv.gz` has one row per candidate and the stage that dropped it, with the `before` and `after` columns clipped to 200 characters; each selected subject's `seed.json` holds them whole. Only the selected subjects are tracked under `subjects/`.

To regenerate the corpus, generate the probe config on each host, then run `scripts/seed_corpus.py --lang psp --only <half of the bases> --out <run dir>` and `scripts/probe_seeded.py --corpus <run dir> --config sweep_O_base.toml --budget 3600` there. Join the outputs with `scripts/seed_corpus.py --lang psp --merge <run dirs> --probe <probe CSVs>`.
