# TLSF seeded corpus

Each subject is an unrealisable specification in the Temporal Logic Synthesis Format (TLSF), made from a realisable base B by composing 2 to 4 faults. B is the subject's one *ideal*, and the subject records it as its `fixes`. The corpus is seeded and selected as the FRETISH sideways corpus (`experiments/2026-11-18-seeded-corpus-sideways`) is, so the three languages' seeded corpora share one design. `scripts/seed_corpus.py --lang tlsf` writes it, and its docstring gives the filters.

## Fault classes

A *fault class* names the kind of edit, and `tlsf::seeded_edits` lists every single edit of a specification. At a node in positive position, six classes strengthen a guarantee-side conjunct: `drop-disjunct`, `drop-antecedent`, `tighten-eventually` (`F` to `X`), `eventually-to-always` (`F` to `G`), `strong-until` (`W` to `U`) and `narrow-literal` (`l` to `l & m`). In negative position (an assumption, an antecedent, or under a negation), five classes strengthen: `drop-conjunct`, `always-to-eventually`, `next-to-eventually`, `weak-until` and `widen-literal`. The sideways classes are `flip-literal`, `swap-signal` (to a signal on the same side) and `reverse-implication`. `drop-assumption` removes one INITIALLY, REQUIRE or ASSUME conjunct. A node under a biconditional takes only the sideways classes, and a PRESET literal draws its replacement from the outputs alone.

## Bases

`bases.tsv` names 236 bases, all from the 2026 v2 release of the Reactive Synthesis Competition (SYNTCOMP) under `examples/syntcomp26`, with source `syntcomp2026` and ids `sc26-<stem>`. They are the release's files tagged realizable, found REALIZABLE within 10 s, and with 2 to 20 live guarantee-side conjuncts (PRESET, ASSERT and GUARANTEE), from 15 source directories. The minimum is 2, the least that can pass the single-conjunct filter; the corpus before 2026-12-07 used 3 and took its bases from the TLSF ideals under `examples/` and from SYNTCOMP 2019. `scripts/import_tlsf_bases.py --release` reproduces the selection. Each base's file is the release's lowered TLSF, so the corpus tracks no base files of its own; `fixes/base.tlsf` in each subject is a copy.

Each base has a *cluster*, the system it belongs to, since the bases of one system are not independent. The cluster is the release's source directory, except in `tsl_smart_home_jarvis` and `tsl_paper`, which mix unrelated systems: there it is the device or application that the stem names. The 236 bases fall in 47 clusters. Every base is seeded.

## Seeding

`sample-mutants --tlsf-seeded --edit-sizes 2,3,4 --max 15` draws 15 candidates from each base with seed `(20261204 ^ crc32(id)) & 0x7FFFFFFF`. Each candidate takes a size uniformly from 2, 3 and 4. Each step drops an assumption with odds 0.1, or else draws a conjunct uniformly among those with a fault, then a fault class, then a fault. A step reads the specification as the earlier steps left it, so edits can stack on one conjunct. A candidate whose text matches the base or an earlier candidate is drawn again. The run was on av3 on 2026-12-07, 16 jobs, from 19:26 to 19:38.

A candidate passes the filters when `compare --order pair` finds it strictly stronger than B or incomparable with it, it is unrealisable, each live guarantee-side conjunct is realisable alone under its assumptions, and its sections are satisfiable together. The satisfiability check runs `ltlfilt --satisfiable` from the build's own Spot. 1,434 of the 3,540 candidates pass. Of the 2,106 rejections, the relation dropped 79, `realize` 1,095, the single-conjunct check 854 and satisfiability 78.

## Trivial reversion and selection

`scripts/probe_seeded.py` estimates p1 and p2, the share of depth-1 and depth-2 mutation chains from the mutant that end realisable and imply B, with 5,000 draws for each depth. It draws each chain with the search's own operator under the FRETISH probe's `base` arm, `sweep_O_base.toml` from the `gen_configs.py` command in `experiments/2026-11-13-seeded-corpus/PLAN.md`. Each subject had a budget of 3,600 s. The probe ran on av3 from 19:38 on 2026-12-07 to 01:36 on 2026-12-08, 16 jobs. A subject with p1 or p2 at 0.01 or above is *trivial*, and the rest are *headline*, as in the FRETISH corpus.

21 of the 1,434 subjects that passed the filters are trivial, 17 of them at depth 1. The largest is a 3-edit mutant (`sc26-button__m9`, `flip-literal,flip-literal,narrow-literal`) with p1 = 0.026. Among the 1,403 headline subjects, the median of the larger of p1 and p2 is 0, and 1,170 have both at 0. 10 subjects ran out of budget and are in the stage `unprobed`: 4 of `sc26-amba-decomposed-arbiter-pb-4-pe`, 2 of `sc26-kitchentimerv9`, and 1 each of `sc26-generalized-buffer-pb-2-pe`, `sc26-kitchentimerv8`, `sc26-spi` and `sc26-window2-54e1f7d2`.

`selected.txt` follows the FRETISH `choose.py`, with the seeding seed 20261204. Each cluster's headline subjects are capped at 40 and drawn round-robin over its bases in a shuffled order. The clusters then take turns, in a shuffled order, until 120 are chosen. 10 trivial subjects join as controls. Each selected subject's `seed.json` records its stratum, p1 and p2.

With 46 clusters taking turns, the cap of 40 never binds: each cluster gives 2 or 3 headline subjects, except `tsl_smart_home_jarvis/time`, which has 1. `tsl_smart_home_jarvis/felixspec` (4 bases) gives no subject that passes the filters. The 130 selected subjects come from 91 bases. Of the 1,403 headline subjects, 254 are strictly stronger than their base and 1,149 incomparable with it; of the 130 selected, 28 and 102. The selected subjects have 2, 3 and 4 edits in 48, 40 and 42 cases.

| Cluster | Bases | Candidates | Pass the filters | Trivial | Unprobed | Headline | Selected headline | Selected trivial |
|---|---|---|---|---|---|---|---|---|
| `amba/amba_decomposed` | 24 | 360 | 283 | 0 | 4 | 279 | 3 | 0 |
| `collector` | 9 | 135 | 97 | 2 | 0 | 95 | 3 | 1 |
| `generalized_buffer` | 1 | 15 | 5 | 0 | 1 | 4 | 2 | 0 |
| `lily` | 16 | 240 | 74 | 5 | 0 | 69 | 2 | 2 |
| `load_balancer` | 5 | 75 | 34 | 0 | 0 | 34 | 2 | 0 |
| `load_balancer_unreal` | 1 | 15 | 6 | 0 | 0 | 6 | 2 | 0 |
| `ltl2dpa` | 21 | 315 | 68 | 0 | 0 | 68 | 3 | 0 |
| `mux` | 4 | 60 | 58 | 0 | 0 | 58 | 3 | 0 |
| `prioritized_arbiter` | 8 | 120 | 85 | 1 | 0 | 84 | 2 | 1 |
| `prioritized_arbiter_log` | 1 | 15 | 9 | 0 | 0 | 9 | 3 | 0 |
| `round_robin_arbiter` | 4 | 60 | 26 | 0 | 0 | 26 | 2 | 0 |
| `shift` | 4 | 60 | 32 | 0 | 0 | 32 | 3 | 0 |
| `simple_arbiter_log` | 1 | 15 | 9 | 0 | 0 | 9 | 3 | 0 |
| `tsl_paper/automata` | 1 | 15 | 7 | 0 | 0 | 7 | 3 | 0 |
| `tsl_paper/button` | 1 | 15 | 9 | 1 | 0 | 8 | 3 | 0 |
| `tsl_paper/enemeymodule` | 1 | 15 | 8 | 1 | 0 | 7 | 2 | 1 |
| `tsl_paper/escalator` | 6 | 90 | 43 | 0 | 0 | 43 | 2 | 0 |
| `tsl_paper/game` | 1 | 15 | 10 | 0 | 0 | 10 | 3 | 0 |
| `tsl_paper/kitchentimer` | 10 | 150 | 94 | 0 | 3 | 91 | 3 | 0 |
| `tsl_paper/ledmatrix` | 1 | 15 | 13 | 0 | 0 | 13 | 2 | 0 |
| `tsl_paper/musicapp` | 3 | 45 | 26 | 2 | 0 | 24 | 3 | 1 |
| `tsl_paper/onecounter` | 2 | 30 | 17 | 0 | 0 | 17 | 3 | 0 |
| `tsl_paper/radarboard` | 1 | 15 | 7 | 0 | 0 | 7 | 3 | 0 |
| `tsl_paper/regmanager` | 1 | 15 | 9 | 0 | 0 | 9 | 2 | 0 |
| `tsl_paper/sensor` | 5 | 75 | 55 | 1 | 0 | 54 | 3 | 0 |
| `tsl_paper/slider` | 3 | 45 | 15 | 1 | 0 | 14 | 3 | 0 |
| `tsl_paper/spi` | 4 | 60 | 33 | 0 | 1 | 32 | 3 | 0 |
| `tsl_paper/torcs` | 5 | 75 | 39 | 0 | 0 | 39 | 3 | 0 |
| `tsl_paper/twocounters` | 3 | 45 | 14 | 0 | 0 | 14 | 3 | 0 |
| `tsl_paper/zoo` | 2 | 30 | 9 | 0 | 0 | 9 | 3 | 0 |
| `tsl_smart_home_jarvis/alarm` | 5 | 75 | 7 | 0 | 0 | 7 | 3 | 0 |
| `tsl_smart_home_jarvis/cockpitboard` | 1 | 15 | 11 | 0 | 0 | 11 | 3 | 0 |
| `tsl_smart_home_jarvis/coff` | 9 | 135 | 22 | 0 | 0 | 22 | 2 | 0 |
| `tsl_smart_home_jarvis/core` | 1 | 15 | 3 | 0 | 0 | 3 | 2 | 0 |
| `tsl_smart_home_jarvis/door` | 2 | 30 | 14 | 0 | 0 | 14 | 3 | 0 |
| `tsl_smart_home_jarvis/example1` | 1 | 15 | 3 | 0 | 0 | 3 | 2 | 0 |
| `tsl_smart_home_jarvis/felixspec` | 4 | 60 | 0 | 0 | 0 | 0 | 0 | 0 |
| `tsl_smart_home_jarvis/heating` | 6 | 90 | 15 | 3 | 0 | 12 | 2 | 2 |
| `tsl_smart_home_jarvis/light` | 23 | 345 | 67 | 0 | 0 | 67 | 3 | 0 |
| `tsl_smart_home_jarvis/morning` | 4 | 60 | 4 | 0 | 0 | 4 | 3 | 0 |
| `tsl_smart_home_jarvis/plugcontroller` | 1 | 15 | 10 | 0 | 0 | 10 | 3 | 0 |
| `tsl_smart_home_jarvis/shades` | 11 | 165 | 27 | 3 | 0 | 24 | 2 | 1 |
| `tsl_smart_home_jarvis/test` | 6 | 90 | 26 | 0 | 0 | 26 | 3 | 0 |
| `tsl_smart_home_jarvis/time` | 1 | 15 | 1 | 0 | 0 | 1 | 1 | 0 |
| `tsl_smart_home_jarvis/tmp` | 1 | 15 | 4 | 0 | 0 | 4 | 3 | 0 |
| `tsl_smart_home_jarvis/warnlight` | 2 | 30 | 4 | 1 | 0 | 3 | 2 | 1 |
| `tsl_smart_home_jarvis/window` | 9 | 135 | 22 | 0 | 1 | 21 | 3 | 0 |
| All | 236 | 3,540 | 1,434 | 21 | 10 | 1,403 | 120 | 10 |

The fault-class table counts edits, so a subject with two `flip-literal` steps counts twice.

| Fault class | In candidates | In passing subjects | In headline subjects | In selected subjects |
|---|---|---|---|---|
| `always-to-eventually` | 242 | 60 | 56 | 3 |
| `drop-antecedent` | 670 | 319 | 312 | 21 |
| `drop-assumption` | 241 | 151 | 150 | 4 |
| `drop-conjunct` | 394 | 159 | 156 | 12 |
| `drop-disjunct` | 230 | 119 | 116 | 12 |
| `eventually-to-always` | 200 | 86 | 85 | 13 |
| `flip-literal` | 2,999 | 1,149 | 1,127 | 122 |
| `narrow-literal` | 688 | 264 | 257 | 25 |
| `next-to-eventually` | 176 | 54 | 54 | 4 |
| `reverse-implication` | 679 | 322 | 319 | 21 |
| `strong-until` | 205 | 68 | 66 | 5 |
| `swap-signal` | 3,019 | 1,126 | 1,112 | 113 |
| `tighten-eventually` | 230 | 58 | 58 | 2 |
| `weak-until` | 26 | 5 | 5 | 0 |
| `widen-literal` | 744 | 394 | 379 | 27 |

`scripts/run_experiments.py` registers the selected subjects as `TLSF_SEEDED_SPECS`, with the prefix `ts-`. Each has a directory under `subjects/` with `spec.tlsf`, `fixes/base.tlsf`, `aurus.tlsf` and `seed.json`, which records the edits.

## AuRUS input

AuRUS edits only the ASSUME and GUARANTEE sections. `scripts/aurus_rewrite.py` writes each subject's `aurus.tlsf`, which moves each `ASSERT φ` to `GUARANTEE G (φ)` and each `REQUIRE ψ` to `ASSUME G (ψ)`, and checks with `ltl` and `ltlfilt --equivalent-to` that the rewrite means what the subject means. `aurus.tsv` records, for each selected subject, the sections that hold its faults, whether AuRUS can reach every fault (it cannot reach PRESET or INITIALLY), whether the rewrite moved anything, the verdict and the seconds. A subject whose rewrite is not exact would be listed there, not dropped. The check ran on av3 on 2026-12-08, 16 jobs.

All 130 rewrites are exact. 37 subjects have an ASSERT or REQUIRE section that the rewrite moved; the other 93 are unchanged. The faults lie in these sections:

| Fault sections | Subjects |
|---|---|
| GUARANTEE | 96 |
| ASSERT | 22 |
| ASSERT and GUARANTEE | 8 |
| ASSUME and ASSERT | 1 |
| ASSUME and GUARANTEE | 1 |
| ASSUME, ASSERT and GUARANTEE | 1 |
| INITIALLY and ASSERT | 1 |

129 subjects have every fault in AuRUS's reach. The exception is `sc26-collector-v3-pb-5-pe__m2`, a headline subject whose fourth fault drops an INITIALLY assumption.

## Files and regeneration

`mutants.csv.gz` has one row per candidate and the stage that dropped it. Its `before` and `after` columns are clipped to 200 characters to keep it under the repository's 500 KiB blob limit. Only the selected subjects are tracked under `subjects/`; `aurus.tsv` covers the same subjects.

To regenerate the corpus, generate the probe config, then run `scripts/seed_corpus.py --lang tlsf --out <run dir>` and `scripts/probe_seeded.py --corpus <run dir> --config sweep_O_base.toml --budget 3600`. Two hosts can split the bases with `--only` and the probe with `--shard`. Write the tracked form with `scripts/seed_corpus.py --lang tlsf --merge <run dirs> --probe <probe CSVs>`, which reads a probe row marked `unfinished` as unprobed, and then run `scripts/aurus_rewrite.py --corpus examples/tlsf-seeded`.
