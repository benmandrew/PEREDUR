# PSP seeded corpus

Each subject is an unrealisable specification of property specification patterns (PSP) made from a realisable base B by composing 2 to 4 faults. B is the subject's one *ideal*, and the subject records it as its `fixes`. The corpus is seeded, filtered and selected by the rules of the TLSF seeded corpus (`examples/tlsf-seeded`), so the languages' seeded corpora share one design. `scripts/seed_corpus.py --lang psp` writes it, and its docstring gives the filters.

## Fault classes

`psp::seeded_edits` lists every single fault of a specification, and `include/psp/seeding.hpp` defines each class: `pattern-step`, `pattern-swap`, `scope-step`, `scope-swap`, `swap-delimiters`, `count-step`, `narrow-field`, `flip-literal`, `swap-signal` and `drop-assumption`.

## Bases

`bases.tsv` names 47 bases, the PSP translations in `examples/syntcomp-real-psp` whose check in its `checks.csv` is `equivalent` or `equivalent-after-lift`, that `realize` finds REALIZABLE within 10 s, and that have 3 to 20 guarantees that are neither fixed nor unweakenable. Each base takes the id, cluster and source of the TLSF base it translates (`examples/tlsf-seeded/bases.tsv`), so the two corpora's clusters are the same. `scripts/import_translated_bases.py` writes `checks.csv` and `bases.tsv`. The 47 bases fall in 34 clusters. Every base is seeded.

The minimum of 3 guarantees is that of the first FRETISH corpus; the other languages use 2, the least that can pass the single-guarantee filter. 8 translations with exactly 2 such guarantees are therefore not seeded, although `examples/registry` lists them as `seeded-base`. Whether to lower the PSP minimum to 2 or to state it is an open question of the journal evaluation design.

## Seeding

`sample-mutants --psp-seeded --edit-sizes 2,3,4 --max 15` draws 15 candidates from each base with seed `(20261120 ^ crc32(id)) & 0x7FFFFFFF`. Each candidate takes a size uniformly from 2, 3 and 4. Each step drops an assumption with odds 0.1, or else draws a guarantee uniformly among those with a fault, then a fault class, then a fault. A step reads the specification as the earlier steps left it, so edits can stack on one guarantee. A candidate whose text matches the base or an earlier candidate is drawn again.

A candidate passes the filters when `compare --order pair` finds it strictly stronger than B or incomparable with it, it is unrealisable, each live guarantee is realisable alone under its assumptions, and its requirements are satisfiable together (`ltlfilt --satisfiable`). 248 of the 705 candidates pass. Of the 457 rejections, the relation dropped 6, `realize` 144, the single-guarantee check 239 and satisfiability 68.

## Trivial reversion and selection

`scripts/probe_seeded.py` estimates p1 and p2, the share of depth-1 and depth-2 mutation chains from the mutant that end realisable and imply B, with 5,000 draws for each depth, under the `base` arm's `sweep_O_base.toml` and a budget of 3,600 s for each subject. A subject with p1 or p2 at 0.01 or above is *trivial*, and the rest are *headline*. `PROVENANCE.txt` gives the host, commits and command lines.

8 of the 248 subjects that passed the filters are trivial, all at depth 1. The largest is `sc26-musicappfeedback__m2` (`swap-signal,narrow-field,narrow-field`) with p1 = 0.040. Among the 240 headline subjects, the median of the larger of p1 and p2 is 0, and 192 have both at 0. No subject ran out of budget.

`selected.txt` caps each cluster's headline subjects at 40, drawn round-robin over its bases in a shuffled order, and the clusters take turns, in a shuffled order, until 120 are chosen. The trivial subjects join as controls: there are 8, fewer than the 10 asked for, so all join. Each selected subject's `seed.json` records its stratum, p1 and p2.

The cap of 40 never binds: each of 33 clusters gives 1 to 4 headline subjects. `tsl_paper/escalator` gives no subject that passes the filters. The 128 selected subjects come from 45 bases. Of the 240 headline subjects, 42 are strictly stronger than their base and 198 incomparable with it; of the 120 selected headline subjects, 26 and 94. The selected subjects have 2, 3 and 4 edits in 49, 38 and 41 cases.

| Cluster | Bases | Candidates | Pass the filters | Trivial | Headline | Selected headline | Selected trivial |
|---|---|---|---|---|---|---|---|
| `lily` | 1 | 15 | 9 | 1 | 8 | 4 | 1 |
| `load_balancer` | 2 | 30 | 22 | 0 | 22 | 4 | 0 |
| `mux` | 2 | 30 | 9 | 0 | 9 | 4 | 0 |
| `prioritized_arbiter` | 1 | 15 | 7 | 0 | 7 | 4 | 0 |
| `prioritized_arbiter_log` | 1 | 15 | 7 | 0 | 7 | 4 | 0 |
| `round_robin_arbiter` | 2 | 30 | 5 | 0 | 5 | 4 | 0 |
| `shift` | 2 | 30 | 13 | 0 | 13 | 4 | 0 |
| `simple_arbiter_log` | 1 | 15 | 4 | 0 | 4 | 4 | 0 |
| `tsl_paper/automata` | 1 | 15 | 10 | 0 | 10 | 4 | 0 |
| `tsl_paper/button` | 1 | 15 | 7 | 1 | 6 | 4 | 1 |
| `tsl_paper/enemeymodule` | 1 | 15 | 11 | 0 | 11 | 4 | 0 |
| `tsl_paper/escalator` | 1 | 15 | 0 | 0 | 0 | 0 | 0 |
| `tsl_paper/game` | 1 | 15 | 6 | 0 | 6 | 3 | 0 |
| `tsl_paper/kitchentimer` | 1 | 15 | 3 | 0 | 3 | 3 | 0 |
| `tsl_paper/ledmatrix` | 1 | 15 | 1 | 0 | 1 | 1 | 0 |
| `tsl_paper/musicapp` | 2 | 30 | 9 | 2 | 7 | 4 | 2 |
| `tsl_paper/onecounter` | 2 | 30 | 6 | 0 | 6 | 4 | 0 |
| `tsl_paper/radarboard` | 1 | 15 | 9 | 0 | 9 | 4 | 0 |
| `tsl_paper/regmanager` | 1 | 15 | 7 | 0 | 7 | 4 | 0 |
| `tsl_paper/sensor` | 2 | 30 | 7 | 0 | 7 | 4 | 0 |
| `tsl_paper/slider` | 2 | 30 | 15 | 0 | 15 | 4 | 0 |
| `tsl_paper/spi` | 1 | 15 | 7 | 0 | 7 | 4 | 0 |
| `tsl_paper/torcs` | 2 | 30 | 13 | 0 | 13 | 4 | 0 |
| `tsl_paper/twocounters` | 2 | 30 | 12 | 0 | 12 | 4 | 0 |
| `tsl_paper/zoo` | 2 | 30 | 5 | 1 | 4 | 4 | 1 |
| `tsl_smart_home_jarvis/cockpitboard` | 1 | 15 | 9 | 0 | 9 | 4 | 0 |
| `tsl_smart_home_jarvis/core` | 1 | 15 | 2 | 0 | 2 | 2 | 0 |
| `tsl_smart_home_jarvis/example1` | 1 | 15 | 3 | 0 | 3 | 3 | 0 |
| `tsl_smart_home_jarvis/heating` | 1 | 15 | 4 | 0 | 4 | 4 | 0 |
| `tsl_smart_home_jarvis/morning` | 1 | 15 | 4 | 1 | 3 | 3 | 1 |
| `tsl_smart_home_jarvis/test` | 2 | 30 | 9 | 1 | 8 | 4 | 1 |
| `tsl_smart_home_jarvis/time` | 1 | 15 | 1 | 0 | 1 | 1 | 0 |
| `tsl_smart_home_jarvis/tmp` | 1 | 15 | 5 | 1 | 4 | 4 | 1 |
| `tsl_smart_home_jarvis/window` | 2 | 30 | 7 | 0 | 7 | 4 | 0 |
| All | 47 | 705 | 248 | 8 | 240 | 120 | 8 |

The fault-class table counts edits, so a subject with two `swap-signal` steps counts twice. No candidate drew `count-step`.

| Fault class | In candidates | In passing subjects | In headline subjects | In selected subjects |
|---|---|---|---|---|
| `drop-assumption` | 110 | 40 | 37 | 22 |
| `flip-literal` | 601 | 215 | 212 | 107 |
| `narrow-field` | 595 | 145 | 132 | 80 |
| `pattern-step` | 71 | 30 | 29 | 17 |
| `pattern-swap` | 86 | 32 | 32 | 19 |
| `scope-step` | 4 | 2 | 2 | 0 |
| `scope-swap` | 36 | 14 | 14 | 4 |
| `swap-delimiters` | 4 | 1 | 1 | 0 |
| `swap-signal` | 619 | 252 | 250 | 127 |

## Files and regeneration

`mutants.csv.gz` has one row per candidate and the stage that dropped it. Only the selected subjects are tracked under `subjects/`, each with `spec.psp`, `fixes/base.psp` and `seed.json`, which records the edits. `examples/registry` lists them as `seeded-mutant`.

To regenerate the corpus, generate the probe config, then run `scripts/seed_corpus.py --lang psp --out <run dir>` and `scripts/probe_seeded.py --corpus <run dir> --config sweep_O_base.toml --budget 3600`, and write the tracked form with `scripts/seed_corpus.py --lang psp --merge <run dir> --probe <probe CSV>`.
