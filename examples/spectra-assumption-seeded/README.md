# Spectra seeded corpus, assumption stratum

Each subject is an unrealisable Spectra specification, made from a realisable base B by composing 2 to 4 faults, every one of them on an assumption. B is the subject's one *ideal*, and the subject records it as its `fixes`. The stratum exists for the Generalised Reactivity(1) (GR(1)) repair tools, which only add assumptions: the guarantee stratum in `../spectra-seeded` puts nearly every fault in a guarantee, out of their reach. `scripts/seed_corpus.py --lang spectra --assumptions-only` writes it, and its docstring gives the filters. `PROVENANCE.txt` records the runs.

## Fault classes

`spectra::assumption_edits` lists every fault of one `asm` constraint: its body is seeded as a guarantee's is (`../spectra-seeded/README.md`, "Fault classes"), but with its root in negative position, so each class either weakens the assumption, which makes the specification stronger, or moves it sideways; `drop-assumption` removes it. A class that only strengthens an assumption, such as `justice-to-safety`, cannot make a realisable base unrealisable and is not offered. The `m` of `widen-literal` and `narrow-literal` is a literal over an `env` variable. Each step draws an assumption uniformly and then a fault; a slot edited in place is never dropped, and each step names its slot in the base.

## Bases and seeding

The bases are those of the guarantee stratum, `../spectra-seeded/bases.tsv`: 28 realisable SYNTECH17 files in 5 clusters, each with an `asm` constraint. Run A drew 15 candidates from each of the 15 bases outside `AirportShuttle`, `ConvoyCar` and `roboticarm`. Run B drew 100 from each of the 13 bases in those three clusters, since 15 gave them few candidates that passed the filters; `ConvoyCar_ConvoyCarSpec_85` and `V0_ConvoyCar_ConvoyCarSpec_293` gave none, and `roboticarm_Robot_225` 20. The seed is 20261211, so the two strata draw independently. Each tool run had 1,800 s.

A candidate passes the filters when `compare` finds it strictly stronger than B or incomparable with it, `realize` finds it unrealisable, each `gar` constraint is realisable alone under its assumptions, and its sections are satisfiable together. 195 of the 1,245 candidates pass. Of the 1,050 rejections, the relation dropped 329, `realize` 716 (the candidate was still realisable) and the single-constraint check 5. `ConvoyCar` gave no candidate that passed.

## Trivial reversion and selection

`scripts/probe_seeded.py` estimated p1 and p2 for every one of the 195, under the `base` arm with 5,000 draws for each depth and a budget of 3,600 s a subject. 16 are trivial (p1 or p2 at 0.01 or above) and 9 ran out of budget and are in the stage `unprobed`; the other 170 are headline, 139 incomparable with their base and 31 strictly stronger.

`selected.txt` comes from `scripts/seed_corpus.py --lang spectra --merge` with `--cap 5 --target 0 --trivial 0`, as for the guarantee stratum. Each of the four clusters with headline subjects gives 5. The 20 selected subjects come from 10 bases. 14 are incomparable with their base and 6 strictly stronger. They have 2, 3 and 4 edits in 4, 5 and 11 cases.

| Cluster | Bases | Candidates | Pass the filters | Trivial | Unprobed | Headline | Selected |
|---|---|---|---|---|---|---|---|
| `AirportShuttle` | 3 | 300 | 56 | 12 | 2 | 42 | 5 |
| `ConvoyCar` | 6 | 400 | 0 | 0 | 0 | 0 | 0 |
| `ParkingModule` | 2 | 30 | 15 | 0 | 1 | 14 | 5 |
| `SimpleVehicle` | 13 | 195 | 109 | 4 | 3 | 102 | 5 |
| `roboticarm` | 4 | 320 | 15 | 0 | 3 | 12 | 5 |
| All | 28 | 1,245 | 195 | 16 | 9 | 170 | 20 |

The fault-class table counts edits in the selected subjects. Classes absent from the table occur in no selected subject.

| Fault class | In selected subjects |
|---|---|
| `change-value` | 14 |
| `drop-assumption` | 17 |
| `drop-conjunct` | 1 |
| `drop-next` | 2 |
| `flip-literal` | 12 |
| `narrow-literal` | 6 |
| `reverse-implication` | 2 |
| `swap-signal` | 4 |
| `widen-literal` | 9 |

`scripts/run_experiments.py` registers the selected subjects as `SPECTRA_ASSUMPTION_SEEDED_SPECS`, with the prefix `sa-`. Each has a directory under `subjects/` with `spec.spectra`, `fixes/base.spectra` and `seed.json`, which records the edits, its stratum, p1 and p2. Imports are rewritten as in the guarantee stratum (its README, "Imports"), and `scripts/test_seed_corpus.py` checks them.

## Files and regeneration

`mutants.csv.gz` has one row per candidate and the stage that dropped it. Only the selected subjects are tracked under `subjects/`.

To regenerate the stratum, run `scripts/seed_corpus.py --lang spectra --assumptions-only --bases examples/spectra-seeded/bases.tsv --timeout 1800` over the two sets of bases (`--only`, with `--per-base 100` for run B), probe each run with `scripts/probe_seeded.py --config sweep_O_base.toml --budget 3600`, and write the tracked form with `scripts/seed_corpus.py --lang spectra --assumptions-only --merge <run A> <run B> --probe <probe CSVs> --cap 5 --target 0 --trivial 0`. The probe's samples are not reproducible run to run, so a new probe can move a subject across the reversion limit.
