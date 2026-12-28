# Journal evaluation campaign

The campaign behind every number in §5 of the journal paper. It runs once, at the tagged engine commit and at the later commits `arms.toml` accepts after an engine fix ("When a bug is found"). The design, with its research questions, roles, measures and statistics, is pre-registered in the paper repository's `EVALUATION.md`, and this file does not restate it.

## Declaration

- `arms.toml` holds the seven configurations of the paper's `tab:arms`. `configs/` holds the configs that `scripts/arm_configs.py write` makes from it, with every key stated.
- The `journal-*` profiles in `scripts/run_experiments.py` name the arms and take their subjects from the registry (`examples/registry/`) by role, so no subject is chosen by hand.
- `arms.toml` also declares the AuRUS phases' subject lists, which `arm_configs.py write` puts in `lists/` from the registry: the TLSF subjects and the TLSF seeded mutants.
- `campaign.toml` names the phases and each phase's seeds, and no host. The hosts are named at `enqueue`, which freezes the split of seeds into each host's queue entry and records it in `assignment.toml`.

| Profile | Arms | Specifications | Seeds |
|---|---|---|---|
| `journal-subject-quick` | all seven | registry `subject`, probe mean under 300 s | 0–9 |
| `journal-subject-slow` | all seven | the other registry `subject` entries | 0–9 |
| `journal-seeded` | all seven | registry `seeded-mutant` | 0–4 |
| `journal-spectra` | `base`, `full` | SYNTECH files that `realize` confirms unrealisable | 0–9 |
| `journal-spectra-seeded` | `base`, `full` | both Spectra seeded strata | 0–4 |
| aurus phase `aurus-subject` | AuRUS | `lists/aurus-subjects.txt` (TLSF subjects) | 0–9 |
| aurus phase `aurus-seeded` | AuRUS | `lists/aurus-seeded.txt` (TLSF seeded mutants) | 0–4 |

## Run order

Runs that no engine change can invalidate go first, and then the cheap blocks before the expensive ones. The engine freezes as late as possible, and the slowest runs start last.

| Step | Campaign and phases | Runs | Estimated time on the busiest host | Engine |
|---|---|---|---|---|
| 1. AuRUS | `2026-12-journal-aurus` | 81 TLSF subjects × 10 seeds, 130 TLSF mutants × 5 | 30 h | open |
| 2. Canary | `2026-12-journal-canary` | 3,354 at seeds 100 and 101 | 5 h for the subjects; samples not timed | open |
| 3. Tag | `provenance/2026-12-journal` | | | frozen |
| 4. Quick subjects | `2026-12-journal`, `subject-quick` | 202 subjects × 7 arms × 10 seeds | 5.3 h | bug fixes only |
| 5. Spectra | `spectra`, `spectra-seeded` | 480 and 410 | not timed | bug fixes only |
| 6. Seeded mutants | `seeded` | 13,510 | not timed | bug fixes only |
| 7. Slow subjects | `subject-slow` | 33 subjects × 7 arms × 10 seeds | 74 h | bug fixes only |
| 8. Analysis | the analysis phases | | 62–94 h on each host, then 10–13 h with the fingerprints split over the three hosts | scripts can change |

The subject times come from the seed-0 registry probe of `base` and `full`, and assume that every arm costs the same. A *quick* subject has a mean probe time under 300 s a run; a subject with no probe time counts as slow. `journal_subjects` in `scripts/run_experiments.py` makes both lists from the registry, so they follow a role or a time that changes. The probe ran before the shape trace counter (#380, #385) and the black server (#389) joined this branch, so the split and both subject times can be off at the final engine; the canary times a sample at that engine. The AuRUS time uses a mean of 2,113 s a run from an earlier comparison. The analysis times scale each phase's time on the probe's 550 runs, and the pilot's for the fingerprints (at 24 workers) and the GR(1) screen.

The hosts are av1, av2 and av3, with the same CPU (i9-13900F) and memory. Each takes whole seeds: av1 0, 1 and 5, av2 2, 3 and 6, and av3 4, 7, 8 and 9. av3 has 4 of the 10 seeds of a subject block but 1 of the 5 of a seeded block, so the hosts' totals even out, and each time in the table is the busiest host's. The cross phases run on av1, the first host by name; the fingerprints split their subjects over the three hosts, one in three each.

The canary times the Spectra and seeded corpora. If it shows that the seeded mutants take longer than the slow subjects, swap steps 6 and 7 in `campaign.toml` before the tag.

The three hosts take the same split in step 1 and step 4, so that each AuRUS seed runs on the host of the PEREDUR runs it is compared with. The canary has 2 seeds, so it runs on two hosts:

```sh
python3 scripts/campaign.py enqueue 2026-12-journal-aurus --host av1 --host av2 --host av3 \
    --split av1=0,1,5,av2=2,3,6,av3=4,7,8,9
python3 scripts/campaign.py enqueue 2026-12-journal-canary --host av1 --host av2 \
    --split av1=100,av2=101
python3 scripts/campaign.py enqueue 2026-12-journal --host av1 --host av2 --host av3 \
    --split av1=0,1,5,av2=2,3,6,av3=4,7,8,9
```

The AuRUS campaign writes to the output trees of this campaign's own AuRUS phases, which then run only what is missing, such as a subject added later. Each host resumes from its own rows, and nothing checks that the splits agree. Under a different split, the moved seeds run twice.

A verify phase follows each block of runs. It fails when a run does not match its declared arm, when commits are mixed, or when more than 1% of the block's runs crashed or hit a tooling error. A failed phase stops the queue entry. Check each block's results while the next block runs, with no pause between them: a `dequeue` loses at most the 8 PEREDUR or 10 AuRUS runs in progress on each host.

The canary uses the evaluation's own subjects. Use it to find faults and measure cost. Never tune the engine on its arm contrasts, because that would bias the evaluation.

### When a bug is found

1. In an analysis script: fix it and rerun the analysis. No run is lost.
2. In the engine, during steps 1 and 2: fix it and repeat the canary. The AuRUS runs stay valid.
3. In the engine, during steps 4 and 5: dequeue at once, fix it, tag the new commit, and start again from step 4.
4. In the engine, during steps 6 and 7: rerun only the arms or languages the bug affects. Replay a sample of the others on the fixed engine and compare the output byte for byte, to show that they are unaffected. Then declare the old commit in `arms.toml` as an `[accepted_commits."<full hash>"]` table, with its `reason` and the `arms` or `languages` it covers, and re-enqueue with `--again`. The fixed commit, which the entries are pinned to, is accepted for every arm as the checkout's own ("Declared arms" in `docs/dev/campaigns.md`). Declare the pinned commit too, in a commit after it, so that `verify` run from any later checkout, such as the analysis host's after `collect`, still accepts its runs.

Move the affected CSV rows and run trees aside before a rerun. The resume key ignores the commit, so a row left in place counts as done and the rerun skips it. `verify` refuses a tree that mixes commits with no declared list.

## Settings decided for this campaign

- **Controller store off** in every arm (`runtime.controller_reuse_min_guarantees = 0`). The store runs only on FRETISH queries and changes no repair. It is gated on the startup screen's ltlsynt time, which in earlier campaigns spread up to 83× for one specification over seeds and hosts; in the final engine's `lift-plus-cruise-full` campaign 7 of 30 runs fell under the 150 ms gate. Any screen threshold lets host load switch the store per run, and wall time is a measure.
- **AuRUS with `-onlyInputsA` on every subject.** §4.1 of the AuRUS paper restricts new assumptions to inputs to prevent trivial solutions; the repository's default is off, and the authors' drivers pass the flag on some families only. AuRUS runs at `d06f654` (`feat/slot-output`), the fork that writes each solution as it is found (`e1cfadf`) plus a `.slots.tsv` sidecar per solution for `closeness.py`, proved output-equivalent to `e1cfadf`, with the flags fixed in `scripts/aurus_campaign.py`.

## Before the final campaign is enqueued

1. The registry probe, `experiments/2026-12-journal-probe-a/` and `-b/`, has run `base` and `full` at seed 0 on every `candidate` under this campaign's configs, `scripts/registry_probe.py` has written `examples/registry-probe.csv` from both halves, and `build_registry.py` has rerun, so the registry has no candidate left. Each half is one seed, so each goes to one host. A crashed run leaves its entry a candidate until it is rerun.
2. The FRETISH and PSP seeded corpora are in the registry, and the Spectra assumption stratum is tracked in `examples/spectra-assumption-seeded`.
3. `python3 scripts/arm_configs.py check experiments/2026-12-journal --final` exits 0. The campaign's `configs` line runs it at every stage and tick.
4. The pilot campaign, `experiments/2026-12-journal-pilot/`, has run every phase of this declaration on the `journal-pilot-*` profiles (the quickest entry of each language and source of each profile), with AuRUS on their TLSF entries, at seeds 0 and 1, one a host (`--split av2=0,av3=1`), so the cross phases gather. `arm_configs.py verify` passes on its runs, and `arm_configs.py check --final --campaign experiments/2026-12-journal-pilot` finds a producer for every measure. The pilot's wall times set each phase's `jobs`.
5. The canary has passed its verify phases, and the order of steps 6 and 7 is settled from its times ("Run order").
6. The engine commit is tagged `provenance/2026-12-journal` before the branch is enqueued.

## Work to close before the final campaign

Every number in §5 must come from a phase of this declaration, with every script in this repository. Hosts: av1, av2 and av3. av1 is the analysis host, the first by name, and reaches av2 and av3 over ssh. Nothing here enqueues the final campaign; that is the author's step. Pushes go to `campaign/journal` only.

Done:

- [x] AuRUS slot sidecars: `feat/slot-output` at `d06f654` is output-equivalent to `e1cfadf` and pinned as `aurus_commit`.
- [x] Archived-campaign code removed (score and compare phases, hosts-table declarations, old profiles, catalogue).
- [x] Strength reduced to the accepted-trace share over the union of each run's maximal set (`pooled_reduce.py --strength`); `EVALUATION.md` states it.

In flight:

- [x] Registry probe: half a on av2, half b on av3, split by SHA-256 parity of the name, so a name stays on its host when the list changes. The first round timed 313 paths; the family cap left 178 candidates (90 and 88), run at 3184e07c and finished on 2026-12-16. `registry_probe.py` over both trees timed 492 of 500 paths on both arms, 469 under 7,200 s; the 8 untimed runs are members above the family cap left from the first round, so no current candidate is short of a time. `build_registry.py` left no candidate and no waiting member, so no second round is needed: 326 subjects (TLSF 111, FRETISH 111, PSP 104), 570 reach and 386 seeded mutants.
- [x] Re-probe dropped: the author keeps the subject counts of the registry probe. `experiments/2026-12-journal-reprobe-a/` and `-b/` stay declared and are not run.
- [x] Pilot on av3 (runs, then AuRUS at `e1cfadf`; its `campaign.toml` pins `d06f654`, so av3 is re-staged before a rerun). Then `arm_configs.py verify` on its tree. Verify passed on its 70 runs: 10 per arm, one commit (6f4d207c). The full-chain rerun is item 17.

To do, in order:

1. [x] A `[measures]` table in `campaign.toml`: one entry per measure, with its languages, corpora and producing phase, and `arm_configs.py check --final` refusing a measure of `EVALUATION.md` with no producer. Each measure names its producing phase: `journal-reduce`, or `closeness-tables` for closeness.
2. [x] Move the scorers and reducers here from the paper repository's `data/closeness-2026-12/` and `data/journal-2026-12/`: `closeness.py`, `similarity.py`, `recovery.py`, `aurus_screen.py`, `reduce.py`, `tables.py`, with their tests. Fix the stale "FRETISH and PSP write no sidecars" in `reduce.py --check-inputs`. Now `journal_reduce.py`, `journal_tables.py`, `journal_recovery.py`, `aurus_screen.py`, `closeness.py`, `similarity.py`, `closeness_tables.py` and `paired_stats.py`.
3. [x] A generic analysis phase kind (`kind = "analysis"`: a declared script and arguments, done on exit 0, rerun on the next attempt). Host phases run on each host over its own seeds: climb-free rebuilds, closeness on runs, rebuilds and AuRUS, recovery, the AuRUS screen, `aurus_maximal.py`, `journal_rq1.py aurus-runs` and the maximal curves. Cross phases run on av1, the first host by name, after it copies the other hosts' trees with rsync: pool and `pooled_reduce.py --strength --pooled-balls` per design, then `journal_reduce.py`, `journal_tables.py`, `journal_rq1.py tables` and `closeness_tables.py`. Spread phases split their work over every host: between each pool and reduce, av1 copies the members to av2 and av3, each host fingerprints its share of the subjects, and av1 copies the fingerprints back. `campaign.toml` declares the chain, and the pilot's declares it on the pilot's corpus.
4. [x] Pooling and fingerprinting for TLSF and Spectra (`pool_members.py`, `fpdraw`, `fingerprint_members.py`), and pooling of AuRUS output (`aurus_maximal.py`, then the arm `aurus` with `members = "aurus"`).
5. [x] A journal `design.toml` for the pooled pass, with the `-preclimb` arms read from the rebuilds: `[designs.*]` in `arms.toml`, written to `designs/` by `arm_configs.py write`, one per pooled corpus and one for the pilot.
6. [x] An RQ1 reducer over `aurus_results.csv` and the per-solution times (found at 10 s, 100 s and the end; output size; wall time; recovery). `journal_rq1.py aurus-runs` and `tables`.
7. [x] Figure CSVs: `anytime-tlsf.csv`, `walltime-tlsf-*.csv`. Written by `journal_rq1.py tables`; untested on real data until the pilot.
8. [x] Recovery split by fault section (`tab:rq1-sections`) and by Spectra group (`tab:gr1-seeded`). The GR(1) tools' recovery per seeded mutant is the `gr1-recovery` phase. Done: the pilot (av2 entry 154 at a4c4d76) wrote `tables/rq1/rq1-sections.csv` and, from the `gr1-seeded-tables` phase (61d4edf5), `tables/gr1/gr1-seeded-tools.csv` and `numbers-gr1-seeded.tex`, by stratum and by weakened, sideways or guarantee faults.
9. [x] The GR(1) tools' repairs against `full`'s maximal sets (`tab:construction`): the cross phases `gr1-screen`, `gr1-status`, `gr1-outcomes` and `gr1-compare`, over the tools' runs tracked in `gr1/`.
10. [x] `tab:notations` counts, and the corpus and subject counts. `journal_rq1.py tables`.
11. [x] An AuRUS phase on the TLSF seeded corpus, with its list in `arms.toml`.
12. [x] `journal-spectra` limited to the SYNTECH folders (done); `EVALUATION.md` states the verdict check at 3,600 s; `peredur-status.csv` written from `examples/spectra-syntech/manifest.csv` by the `gr1-status` phase (done).
13. [x] FRETISH and PSP seeded corpora with `seed_corpus.py`, under the TLSF corpus's rules, probed with `probe_seeded.py`, selected and tracked, so the registry has `seeded-mutant` rows for both.
14. [x] The Spectra assumption stratum, from `~/asm-seed-2026-12-12-main-t1800/merged/` on av2, tracked in `examples/spectra-assumption-seeded`.
15. [x] AuRUS and PEREDUR seeds on the same host, so wall time pairs: `enqueue` splits every seeded phase by one seed-to-host map, and `test_campaign.py` holds the journal declaration to it. `reassign` moves an unfinished seed with every seeded phase its host holds it in (`seeds_to_move`), so a reassignment keeps each pair on one host.
16. [x] Stale text: `EVALUATION.md` (native Spectra importer pending, 43 readable files, AuRUS on the seeded corpus); the paper's `setup.tex` strength frontier wording, once the other session's paper edits are committed. Done: `setup.tex` already states the union frontier; `EVALUATION.md` updated in the paper repository.
17. [x] A full-chain pilot rerun (enqueued 2026-12-14 with `--split av2=0,av3=1`, behind the probes) that fills every cell of every table for every language, then `check --final` (`arm_configs.py check experiments/2026-12-journal --final --campaign experiments/2026-12-journal-pilot` for the pilot's measures). Done: av2 entry 159 and av3 entry 148 at c63c4370 ran 41 of 41 phases each, `arm_configs.py verify` passes on all 110 runs, and `check --final` passes at 6d38d0ea. AuRUS repaired on all four of its runs (474-663 solutions), and closeness scored 1,189 and 1,137 of its repairs. The run at 23876d62 before it had found two failures that exit 0: AuRUS's macOS Strix (#397) and `closeness.py --keep` matching nothing (#399).

Open findings for the author:

- The GR(1) screen at the current PEREDUR finds 32 JVTS-Repair repairs of PCar 888 vacuous that the paper's run (at ab2d549b) found not vacuous, after #374 changed how enum comparisons are encoded; all 32 were already not well-separated, so valid counts do not change, and the paper's non-vacuous count is now 310 (was 342), regenerated from the pilot's `gr1-screen` output by `gr1_screen_tables.py`.
- The screens (`gr1_screen.py`, `aurus_screen.py`) give `ltlsynt` 7,200 s per well-separation query and `ltlfilt` 3,600 s per satisfiability query. At the paper's 600 s, Robot_224's original hit the cap under load (load ~30) though it takes 323 s idle; the paper's 600 s run left 3 originals undecided, which the longer cap may decide.
- `tab:construction`'s status reasons are now `Undecided` and `Verdict` (no `Pattern`, `Since`, `Ltlsynt`), over 24 imported files: the paper's macros follow when its tables are regenerated.
- The FRETISH and PSP seeded corpora have 8 trivial controls each against a target of 10; PSP keeps a minimum of 3 guarantees (EVALUATION open item 2), which leaves 8 two-guarantee PSP bases unseeded.
- FRETISH seeded faults are drawn by `scripts/fretish_seeding.py` (the classes of the 2026-11-13 corpus), since the engine has no FRETISH seeded edits; 146 of the 150 satisfiability rejections carry `conflict-output` or `conjoin-output`.
- AuRUS found no repair on any pilot entry, so `tab:rq1` has no AuRUS repairs to compare until the final campaign.
- `humanoid-741`'s TLSF has non-empty `PRESET` and `REQUIRE`, against EVALUATION rule 7; `build_registry.py` does not check the rule.
- `arm_configs.py write` needs two passes to converge on the designs.
- `scripts/test_campaign.py` fails on a machine whose global git config refuses pushes of unsigned commits, because the test pushes unsigned commits between temporary repositories. Run it with `GIT_CONFIG_GLOBAL` set to a file that holds only a user name and email.
- Subject selection (EVALUATION open item 1, round-robin over clusters) is not implemented: the two subject profiles take every subject. The family cap is.

## After

`archive_campaign.py backup` copies each host's raw output off the host while the campaign runs, and `archive_campaign.py close` vendors the scripts and writes `PROVENANCE.json` when it ends. `arm_configs.py verify` runs on every collected tree before analysis.

The campaign was closed on 2026-12-28. `PROVENANCE.json` records its commits and coverage, and where its raw outputs are kept.
