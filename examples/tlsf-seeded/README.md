# TLSF seeded corpus

Each subject is an unrealisable specification in the Temporal Logic Synthesis Format (TLSF), made from a realisable base B by composing 2 to 4 faults. B is the subject's one *ideal*, and the subject records it as its `fixes`. The corpus is seeded and selected as the FRETISH sideways corpus (`experiments/2026-11-18-seeded-corpus-sideways`) is, so the three languages' seeded corpora share one design. `scripts/seed_corpus.py --lang tlsf` writes it, and its docstring gives the filters.

## Fault classes

A *fault class* names the kind of edit, and `tlsf::seeded_edits` lists every single edit of a specification. At a node in positive position, six classes strengthen a guarantee-side conjunct: `drop-disjunct`, `drop-antecedent`, `tighten-eventually` (`F` to `X`), `eventually-to-always` (`F` to `G`), `strong-until` (`W` to `U`) and `narrow-literal` (`l` to `l & m`). In negative position (an assumption, an antecedent, or under a negation), five classes strengthen: `drop-conjunct`, `always-to-eventually`, `next-to-eventually`, `weak-until` and `widen-literal`. The sideways classes are `flip-literal`, `swap-signal` (to a signal on the same side) and `reverse-implication`. `drop-assumption` removes one INITIALLY, REQUIRE or ASSUME conjunct. A node under a biconditional takes only the sideways classes, and a PRESET literal draws its replacement from the outputs alone.

## Bases

`bases.tsv` names 180 bases, each with a *cluster*: the system it belongs to, since the bases of one system are not independent. Variants of one benchmark share a cluster (the SYNTCOMP `amba` and `collector` families, for instance, and the Syntroids modules). 51 bases are the TLSF ideals already under `examples/` (source `ideal`). The other 129 are linear temporal logic (LTL) realisability instances from the 2019 Reactive Synthesis Competition (SYNTCOMP), with source `syntcomp2019`, ids `sc19-<name>` and files under `bases/sc19/`. Of the 346 SYNTCOMP files, all were lowered with `syfco -f basic -m fully`, and 48 had their signals lower-cased, because `ltlsynt --ins` never matches an uppercase input. 270 were realisable within 10 s. The corpus keeps those realisable within 3 s, the 2 smallest instances of each parameterised family, and every 4th instance of `ltl2dba`, `ltl2dpa` and `lilydemo`. `scripts/import_tlsf_bases.py` reproduces this selection.

As in the FRETISH corpus, a base is seeded when it has 3 to 20 guarantee-side conjuncts (PRESET, ASSERT and GUARANTEE): 109 of the 180, in 33 clusters.

## Seeding

`sample-mutants --tlsf-seeded --edit-sizes 2,3,4 --max 15` draws 15 candidates from each base with seed `(20261204 ^ crc32(id)) & 0x7FFFFFFF`. Each candidate takes a size uniformly from 2, 3 and 4. Each step drops an assumption with odds 0.1, or else draws a conjunct uniformly among those with a fault, then a fault class, then a fault. A step reads the specification as the earlier steps left it, so edits can stack on one conjunct. A candidate whose text matches the base or an earlier candidate is drawn again. The runs were on av2 and av3 on 2026-12-05.

A candidate passes the filters when `compare --order pair` finds it strictly stronger than B or incomparable with it, it is unrealisable, each live guarantee-side conjunct is realisable alone under its assumptions, and its sections are satisfiable together. The satisfiability check runs `ltlfilt --satisfiable` from the build's own Spot, since the hosts' Spot 2.14.5 lacks the flag. Of the 812 rejections, the relation dropped 11, `realize` 301, the single-conjunct check 386 and satisfiability 114.

## Trivial reversion and selection

`scripts/probe_seeded.py` estimates p1 and p2, the share of depth-1 and depth-2 mutation chains from the mutant that end realisable and imply B, with 5,000 draws for each depth. It draws each chain with the search's own operator under the FRETISH probe's `base` arm, `sweep_O_base.toml` from the `gen_configs.py` command in `experiments/2026-11-13-seeded-corpus/PLAN.md`. Each subject had a budget of 3,600 s. A subject with p1 or p2 at 0.01 or above is *trivial*, and the rest are *headline*, as in the FRETISH corpus.

16 of the 823 subjects that passed the filters are trivial, 14 of them at depth 1. The largest is a 2-edit mutant (`eventually-to-always,flip-literal`) with p1 = 0.042. Among the 801 headline subjects, the median of the larger of p1 and p2 is 0, and 634 have both at 0. 6 subjects ran out of budget and are in the stage `unprobed`: 3 of `sc19-generalized_buffer_2`, 2 of `sc19-amba_decomposed_arbiter_4` and 1 of `sc19-genbuf2`. Five 4-edit subjects had no sample implying B in the host run; a local rerun confirmed `compare` finished on each, and all five have p1 = p2 = 0.

`selected.txt` follows the FRETISH `choose.py`, with the seeding seed 20261204. Each cluster's headline subjects are capped at 40 and drawn round-robin over its bases in a shuffled order. The clusters then take turns, in a shuffled order, until 120 are chosen. 10 trivial subjects join as controls. Each selected subject's `seed.json` records its stratum, p1 and p2.

| | Bases seeded | Candidates | Pass the filters | Trivial | Unprobed | Headline | Selected headline | Selected trivial | Bases with a headline subject |
|---|---|---|---|---|---|---|---|---|---|
| Ideal bases | 38 | 570 | 205 | 2 | 0 | 203 | 47 | 1 | 35 |
| SYNTCOMP 2019 bases | 71 | 1,065 | 618 | 14 | 6 | 598 | 73 | 9 | 71 |
| All | 109 | 1,635 | 823 | 16 | 6 | 801 | 120 | 10 | 106 |

Every one of the 33 clusters has a selected subject. Most give 4; `mux` gives 8 and `lilydemo03` 1, since a cluster with few headline subjects drops out of the turns early. Of the 801 headline subjects, 218 are strictly stronger than their base and 583 incomparable with it; of the 130 selected, 44 and 86. The selected subjects have 2, 3 and 4 edits in 48, 44 and 38 cases.

The table counts edits, so a subject with two `flip-literal` steps counts twice.

| Fault class | In candidates | In passing subjects | In headline subjects | In selected subjects |
|---|---|---|---|---|
| `always-to-eventually` | 48 | 32 | 29 | 3 |
| `drop-antecedent` | 323 | 128 | 119 | 22 |
| `drop-assumption` | 228 | 102 | 101 | 15 |
| `drop-conjunct` | 122 | 68 | 67 | 13 |
| `drop-disjunct` | 225 | 85 | 82 | 18 |
| `eventually-to-always` | 134 | 71 | 68 | 14 |
| `flip-literal` | 1,098 | 585 | 575 | 92 |
| `narrow-literal` | 603 | 233 | 227 | 43 |
| `next-to-eventually` | 74 | 44 | 41 | 8 |
| `reverse-implication` | 295 | 134 | 127 | 21 |
| `strong-until` | 51 | 24 | 22 | 5 |
| `swap-signal` | 1,105 | 620 | 613 | 82 |
| `tighten-eventually` | 145 | 77 | 77 | 14 |
| `weak-until` | 2 | 0 | 0 | 0 |
| `widen-literal` | 401 | 214 | 206 | 30 |

`scripts/run_experiments.py` registers the selected subjects as `TLSF_SEEDED_SPECS`, with the prefix `ts-`. Each has a directory under `subjects/` with `spec.tlsf`, `fixes/base.tlsf` and `seed.json`, which records the edits.

## Files and regeneration

`mutants.csv.gz` has one row per candidate and the stage that dropped it. Its `before` and `after` columns are clipped to 200 characters to keep it under the repository's 500 KiB blob limit. Only the selected subjects are tracked under `subjects/`.

To regenerate the corpus, generate the probe config on each host, then run `scripts/seed_corpus.py --lang tlsf --only <half of the bases> --out <run dir>` and `scripts/probe_seeded.py --corpus <run dir> --config sweep_O_base.toml --budget 3600` there. Join the outputs with `scripts/seed_corpus.py --lang tlsf --merge <run dirs> --probe <probe CSVs>`.
