# 2026-12-07-tlsf-seeded-corpus-26: plan

Working plan, kept up to date as the work runs. Branch `corpus/tlsf-seeded-26`, worktree `.claude/worktrees/tlsf-seeded-26`, off `corpus/syntcomp26v2` (`7c405c09`, which holds `origin/main` at `20977208`). Signed commits, pushed to `origin/corpus/tlsf-seeded-26` only.

## Question

The journal's evaluation takes every subject and seeded base from external specifications (its `EVALUATION.md`). The TLSF seeded corpus of `2026-12-04-tlsf-seeded-corpus` took its bases from the TLSF ideals under `examples/`, many written for this project, and from 129 SYNTCOMP 2019 instances. Rebuild it from the SYNTCOMP 2026 v2 release alone, with the method unchanged, and give AuRUS an input it can edit for every selected subject.

## Design

- **Bases.** The rows of `examples/syntcomp26/release.csv` tagged realizable, REALIZABLE within 10 s, with 2 to 20 live guarantee-side conjuncts: 236 files in 15 source directories (`scripts/import_tlsf_bases.py --release`). The ideal bases and the 2019 bases are dropped.
- **Clusters.** The source directory, except in `tsl_smart_home_jarvis` and `tsl_paper`, where the stem prefix names the system: 47 clusters.
- **Seeding, probe and selection.** As `2026-12-04-tlsf-seeded-corpus` left them: 15 candidates a base, 2 to 4 edits, seed 20261204, the four filters, the probe under `sweep_O_base.toml` with 5,000 draws a depth and a 3,600 s budget a subject, 120 headline subjects at most 40 a cluster with clusters taking turns, and 10 trivial controls. The only change to the method is the minimum of 2 guarantee-side conjuncts, which the base rule sets (it was 3).
- **AuRUS input.** `scripts/aurus_rewrite.py` writes `subjects/<id>/aurus.tlsf` (`ASSERT φ` as `GUARANTEE G (φ)`, `REQUIRE ψ` as `ASSUME G (ψ)`) and checks it against the subject with `ltl` and `ltlfilt --equivalent-to`. `aurus.tsv` records the verdict and the sections that hold the faults.

## Host

av3 only (32 cores, shared with other work), a fresh clone at `~/seeded26/peredur`, release build inside `nix develop`, 16 jobs at most. `~/seeded26/run.sh` runs every step in the tmux session `seeded26`, logging to `~/seeded26/run.log`. An earlier attempt was planned for av1 and stopped before seeding; nothing of it is used.

## Log

- 2026-12-07 19:38. Seeded on av3, 16 jobs, 19:26 to 19:38: 1,434 of 3,540 candidates kept. Rejected at relation 79, realize 1,095, singles 854, satisfiable 78. `tsl_smart_home_jarvis/felixspec` (4 bases) kept none.
- 2026-12-08 01:36. Probe done: 1,434 rows. 10 ran out of the 3,600 s budget and are marked `unfinished` in `probe.csv` (4 `sc26-amba-decomposed-arbiter-pb-4-pe`, 2 `sc26-kitchentimerv9`, 1 each of `sc26-generalized-buffer-pb-2-pe`, `sc26-kitchentimerv8`, `sc26-spi`, `sc26-window2-54e1f7d2`). `apply_probe` reads such a row as unprobed, so the merge needed no `--unfinished` file.
- 2026-12-08. Merged on av3 (`seed_corpus.py --lang tlsf --merge ~/seeded26/run --probe ~/seeded26/run/probe.csv --out examples/tlsf-seeded`): 21 revert (17 at depth 1), 10 unprobed, 1,403 headline; 120 headline from 46 clusters (2 or 3 each, 1 from `time`; the cap of 40 never binds) and 10 trivial controls, from 91 bases.
- 2026-12-08. `aurus_rewrite.py --corpus examples/tlsf-seeded --jobs 16` on av3: all 130 rewrites exact, longest check 32 s. 37 subjects had ASSERT or REQUIRE moved. Faults in GUARANTEE only 96, ASSERT only 22, ASSERT and GUARANTEE 8, and one each of ASSUME+ASSERT, ASSUME+GUARANTEE, ASSUME+ASSERT+GUARANTEE and INITIALLY+ASSERT. 129 have every fault in AuRUS's reach; `sc26-collector-v3-pb-5-pe__m2` drops an INITIALLY assumption.
- 2026-12-08. Corpus, `aurus.tsv`, READMEs and the `run_experiments.py` comment committed; tracked files under the 500 KiB limit (largest `mutants.csv.gz`, 104 KB).
