# FRETISH seeded corpus

Each subject is an unrealisable FRETISH specification made from a realisable base B by composing 2 to 4 faults. B is the subject's one *ideal*, and the subject records it as its `fixes`. The corpus is seeded, filtered and selected by the rules of the TLSF seeded corpus (`examples/tlsf-seeded`), so the languages' seeded corpora share one design. `scripts/seed_corpus.py --lang fretish` writes it, and its docstring gives the filters.

## Fault classes

The engine has no FRETISH seeding, so `scripts/fretish_seeding.py` lists every single fault of a specification, with the classes of the FRETISH sideways corpus (`experiments/2026-11-13-seeded-corpus`). Nine strengthen one guarantee: `tighten-within`, `bound-eventually`, `lengthen-for`, `continual`, `widen-condition`, `drop-guard`, `conjoin-output`, `drop-disjunct` and `conflict-output`. Three move a guarantee sideways: `swap-signal`, `flip-literal` and `reverse-implication`. `drop-assumption` removes one assumption. The module's docstring defines each class. A fixed or unweakenable requirement is never edited.

## Bases

`bases.tsv` names 58 bases, the FRETISH translations in `examples/syntcomp-real-fret` whose check in its `checks.csv` is `equivalent` or `equivalent-after-lift`, that `realize` finds REALIZABLE within 10 s, and that have 2 to 20 guarantees that are neither fixed nor unweakenable. Each base takes the id, cluster and source of the TLSF base it translates (`examples/tlsf-seeded/bases.tsv`), so the two corpora's clusters are the same. `scripts/import_translated_bases.py` writes `checks.csv` and `bases.tsv`. The 58 bases fall in 39 clusters. Every base is seeded.

## Seeding

`scripts/fretish_seeding.py` draws 15 candidates from each base with seed `(20261214 ^ crc32(id)) & 0x7FFFFFFF`, by the rule of `sample-mutants --edit-sizes 2,3,4`. Each candidate takes a size uniformly from 2, 3 and 4. Each step drops an assumption with odds 0.1, or else draws a guarantee uniformly among those with a fault, then a fault class, then a fault. A step reads the specification as the earlier steps left it, so edits can stack on one guarantee. A candidate whose text matches the base or an earlier candidate is drawn again.

A candidate passes the filters when `compare --order pair` finds it strictly stronger than B or incomparable with it, it is unrealisable, each live guarantee is realisable alone under its assumptions, and its requirements are satisfiable together (`ltlfilt --satisfiable`). 375 of the 870 candidates pass. Of the 495 rejections, the relation dropped 19, `realize` 247, the single-guarantee check 79 and satisfiability 150. 146 of the 150 satisfiability rejections hold a `conflict-output` or `conjoin-output` fault, which can make two guarantees require an output and its negation at once.

## Trivial reversion and selection

`scripts/probe_seeded.py` estimates p1 and p2, the share of depth-1 and depth-2 mutation chains from the mutant that end realisable and imply B, with 5,000 draws for each depth, under the `base` arm's `sweep_O_base.toml` and a budget of 3,600 s for each subject. A subject with p1 or p2 at 0.01 or above is *trivial*, and the rest are *headline*. `PROVENANCE.txt` gives the host, commits and command lines.

8 of the 375 subjects that passed the filters are trivial, 7 of them at depth 1. The largest is `sc26-timer-a50cadd7__m12` (`swap-signal,swap-signal,conjoin-output`) with p1 = 0.111. Among the 367 headline subjects, the median of the larger of p1 and p2 is 0, and 295 have both at 0. No subject ran out of budget.

`selected.txt` caps each cluster's headline subjects at 40, drawn round-robin over its bases in a shuffled order, and the clusters take turns, in a shuffled order, until 120 are chosen. The trivial subjects join as controls: there are 8, fewer than the 10 asked for, so all join. Each selected subject's `seed.json` records its stratum, p1 and p2.

The cap of 40 never binds: each of 33 clusters gives 1 to 4 headline subjects. 4 clusters (`tsl_paper/zoo`, `tsl_smart_home_jarvis/alarm`, `shades` and `warnlight`) give no subject that passes the filters, and 2 (`simple_arbiter_log` and `tsl_smart_home_jarvis/time`) give only a trivial one. The 128 selected subjects come from 49 bases. Of the 367 headline subjects, 104 are strictly stronger than their base and 263 incomparable with it; of the 120 selected headline subjects, 36 and 84. The selected subjects have 2, 3 and 4 edits in 47, 51 and 30 cases.

| Cluster | Bases | Candidates | Pass the filters | Trivial | Headline | Selected headline | Selected trivial |
|---|---|---|---|---|---|---|---|
| `amba/amba_decomposed` | 1 | 15 | 8 | 0 | 8 | 4 | 0 |
| `lily` | 2 | 30 | 13 | 1 | 12 | 3 | 1 |
| `load_balancer` | 2 | 30 | 20 | 0 | 20 | 4 | 0 |
| `load_balancer_unreal` | 1 | 15 | 8 | 1 | 7 | 4 | 1 |
| `mux` | 2 | 30 | 26 | 0 | 26 | 4 | 0 |
| `prioritized_arbiter` | 2 | 30 | 18 | 0 | 18 | 4 | 0 |
| `prioritized_arbiter_log` | 1 | 15 | 3 | 0 | 3 | 3 | 0 |
| `round_robin_arbiter` | 2 | 30 | 12 | 0 | 12 | 4 | 0 |
| `shift` | 2 | 30 | 20 | 0 | 20 | 3 | 0 |
| `simple_arbiter_log` | 1 | 15 | 1 | 1 | 0 | 0 | 1 |
| `tsl_paper/automata` | 1 | 15 | 8 | 0 | 8 | 4 | 0 |
| `tsl_paper/button` | 1 | 15 | 4 | 0 | 4 | 4 | 0 |
| `tsl_paper/enemeymodule` | 1 | 15 | 3 | 0 | 3 | 3 | 0 |
| `tsl_paper/escalator` | 2 | 30 | 5 | 0 | 5 | 4 | 0 |
| `tsl_paper/game` | 1 | 15 | 9 | 0 | 9 | 4 | 0 |
| `tsl_paper/kitchentimer` | 2 | 30 | 16 | 0 | 16 | 4 | 0 |
| `tsl_paper/musicapp` | 2 | 30 | 13 | 1 | 12 | 4 | 1 |
| `tsl_paper/onecounter` | 2 | 30 | 16 | 0 | 16 | 4 | 0 |
| `tsl_paper/radarboard` | 1 | 15 | 4 | 0 | 4 | 4 | 0 |
| `tsl_paper/regmanager` | 1 | 15 | 12 | 0 | 12 | 4 | 0 |
| `tsl_paper/sensor` | 2 | 30 | 9 | 1 | 8 | 3 | 1 |
| `tsl_paper/slider` | 2 | 30 | 23 | 0 | 23 | 4 | 0 |
| `tsl_paper/spi` | 1 | 15 | 12 | 0 | 12 | 4 | 0 |
| `tsl_paper/torcs` | 2 | 30 | 21 | 1 | 20 | 3 | 1 |
| `tsl_paper/twocounters` | 2 | 30 | 14 | 0 | 14 | 4 | 0 |
| `tsl_paper/zoo` | 2 | 30 | 0 | 0 | 0 | 0 | 0 |
| `tsl_smart_home_jarvis/alarm` | 2 | 30 | 0 | 0 | 0 | 0 | 0 |
| `tsl_smart_home_jarvis/cockpitboard` | 1 | 15 | 5 | 0 | 5 | 4 | 0 |
| `tsl_smart_home_jarvis/core` | 1 | 15 | 9 | 0 | 9 | 4 | 0 |
| `tsl_smart_home_jarvis/example1` | 1 | 15 | 7 | 0 | 7 | 3 | 0 |
| `tsl_smart_home_jarvis/heating` | 2 | 30 | 10 | 0 | 10 | 4 | 0 |
| `tsl_smart_home_jarvis/light` | 1 | 15 | 2 | 0 | 2 | 2 | 0 |
| `tsl_smart_home_jarvis/morning` | 1 | 15 | 9 | 0 | 9 | 4 | 0 |
| `tsl_smart_home_jarvis/shades` | 1 | 15 | 0 | 0 | 0 | 0 | 0 |
| `tsl_smart_home_jarvis/test` | 2 | 30 | 19 | 0 | 19 | 4 | 0 |
| `tsl_smart_home_jarvis/time` | 1 | 15 | 1 | 1 | 0 | 0 | 1 |
| `tsl_smart_home_jarvis/tmp` | 1 | 15 | 1 | 0 | 1 | 1 | 0 |
| `tsl_smart_home_jarvis/warnlight` | 1 | 15 | 0 | 0 | 0 | 0 | 0 |
| `tsl_smart_home_jarvis/window` | 2 | 30 | 14 | 1 | 13 | 4 | 1 |
| All | 58 | 870 | 375 | 8 | 367 | 120 | 8 |

The fault-class table counts edits, so a subject with two `swap-signal` steps counts twice.

| Fault class | In candidates | In passing subjects | In headline subjects | In selected subjects |
|---|---|---|---|---|
| `bound-eventually` | 78 | 28 | 26 | 10 |
| `conflict-output` | 366 | 128 | 125 | 45 |
| `conjoin-output` | 493 | 183 | 175 | 57 |
| `continual` | 4 | 3 | 3 | 2 |
| `drop-assumption` | 149 | 76 | 75 | 31 |
| `drop-disjunct` | 30 | 21 | 21 | 6 |
| `drop-guard` | 1 | 0 | 0 | 0 |
| `flip-literal` | 621 | 265 | 262 | 83 |
| `reverse-implication` | 37 | 16 | 16 | 4 |
| `swap-signal` | 642 | 311 | 309 | 109 |
| `tighten-within` | 1 | 0 | 0 | 0 |
| `widen-condition` | 161 | 71 | 70 | 20 |

## Files and regeneration

`mutants.csv.gz` has one row per candidate and the stage that dropped it. Only the selected subjects are tracked under `subjects/`, each with `spec.json`, `fixes/base.json` and `seed.json`, which records the edits. `examples/registry` lists them as `seeded-mutant`.

To regenerate the corpus, generate the probe config, then run `scripts/seed_corpus.py --lang fretish --out <run dir>` and `scripts/probe_seeded.py --corpus <run dir> --config sweep_O_base.toml --budget 3600`, and write the tracked form with `scripts/seed_corpus.py --lang fretish --merge <run dir> --probe <probe CSV>`.
