# 2026-12-04-tlsf-seeded-corpus: plan

Working plan, kept up to date as the work runs. Branch `worktree-tlsf-seeded`, worktree `.claude/worktrees/tlsf-seeded`, off `main` at `6fa14c5d`. Signed commits, never pushed.

## Question

The FRETISH evaluation has a seeded corpus (`2026-11-13-seeded-corpus`, `2026-11-18-seeded-corpus-sideways`) and PSP has one under `examples/psp-seeded/`. TLSF has none: its subjects are the 36 families with hand-written ideals. Can a TLSF seeded corpus be built the same way, and how large and how hard is it?

## Design

It follows the PSP corpus (`scripts/seed_psp.py`, `docs/dev/psp.md` "Seeded corpus").

- **Faults.** `tlsf::seeded_edits` (`src/tlsf/seeding.cpp`) lists every single-conjunct fault of a realisable base: a guarantee-side node strengthened by its polarity (drop a disjunct or antecedent, `F` to `X` or `G`, `W` to `U`, narrow a literal; in negative position drop a conjunct, `G` or `X` to `F`, `U` to `W`, widen a literal), the sideways moves of the FRETISH corpus (flip a literal, swap a signal of the same side, reverse an implication), and a dropped assumption. `sample-mutants --tlsf-seeded --max N` draws N of them, each fault class equally likely, since `narrow-literal` and `swap-signal` outnumber the rest by two orders of magnitude on the SYNTECH15 bases.
- **Admission.** As PSP: `compare` finds O strictly stronger than B or incomparable with it under the pair order; O is unrealisable; each live guarantee-side conjunct of O is realisable alone under O's assumptions; O's sections are satisfiable together.
- **Bases.** (1) The 51 TLSF ideals of the 36 families (`examples/*/fixes/*.tlsf`), all realisable. (2) 129 realisable instances of the SYNTCOMP 2019 `LTL-Real` set (AuRUS's `experiments/examples/syntcomp2019/LTL-Real`, copied from av2), lowered with `syfco -f basic -m fully`, their signals lower-cased where any held an uppercase letter (48 files, no collision), realisable in at most 3 s: the two smallest instances of each parameterised family and every fourth formula of the numbered collections `ltl2dba`, `ltl2dpa` and `lilydemo`. They are copied under `examples/tlsf-seeded/bases/sc19/`.
- **Selection.** At most 4 kept mutants per base and 8 per family, the family's bases taking turns.
- **Probe.** `scripts/probe_seeded.py` estimates p1 and p2, as the FRETISH probe does, for both the TLSF and the PSP corpus (PSP had none).

## Steps

- [x] `tlsf::seeded_edits`, `sample-mutants --tlsf-seeded`, `tlsf_seeding` suite.
- [x] `scripts/seed_tlsf.py`, `scripts/probe_seeded.py`.
- [x] Trial on 3 small bases locally: 83 of 148 kept (58 strictly stronger, 25 incomparable).
- [x] Seed all bases on av2 and av3: 7,168 candidates, 2,666 kept, 558 selected (commit `ae4edd46`).
- [x] Probe every kept subject under the default config: 189 revert, 29 unprobed, 2,448 kept, 549 selected.
- [ ] Probe the PSP corpus (requested 2026-12-05). The first probe ran on the corpus from before #304's reseed (9 of 320 reverted) and is superseded; rerun on the regenerated corpus.
- [x] ~~Re-check the PSP corpus under the bounded-invariance change~~: `psp-thesis-bounded-invariance` already reseeds it (`1d4221da`).
- [ ] README, `run_experiments.py` registration (`TLSF_SEEDED_SPECS`), docs.

## Log

- 2026-12-04 21:40. PSP seeded corpus already on `main`; TLSF has none.
- 2026-12-04 22:30. SYNTCOMP 2019 LTL-Real: 346 lowered, 270 realisable within 10 s (42 after lower-casing), 22 time out, 45 unrealisable.
- 2026-12-04 22:00. First host run dropped every candidate at the satisfiability stage: the hosts' `ltlfilt` 2.14.5 has no `--satisfiable`. Fixed in `62989544` (use the build's Spot) and rerun.
- 2026-12-04 22:05. Merged: 7,168 candidates; rejected at relation 834, realize 2,739, singles 740, satisfiable 189; 2,666 kept (1,901 strictly stronger, 765 incomparable); 558 selected (393, 165) from 111 families. Ideals 820 kept of 2,769 (46 of 51 bases), SYNTCOMP 1,846 of 4,399 (101 of 129 bases). Tracked as `mutants.csv.gz` (104 KB, columns clipped) since a full CSV is about 2 MiB.
- 2026-12-04 22:09. Probe launched under `example-config.toml`, 5,000 draws per depth: av2 `--shard 0/2`, av3 `--shard 1/2`.
- 2026-12-05 06:20. Probe rows for 2,658 of 2,666 subjects. 8 subjects (6 `sc19-amba_decomposed_arbiter_4`, `sc19-genbuf2__m20`, `sc19-generalized_buffer_2__m22`) were still calling `realize` in turn on 600 to 2,000 above-base samples each, 3,600 s cap per call, after more than 8 h; merged as `unprobed` through `seed_tlsf.py --unfinished` and left running. 189 revert at p1 or p2 >= 0.01 (188 at depth 1; `narrow-literal` 70, `widen-literal` 56, `flip-literal` 22). The 21 kept `sc19-Automata32S` subjects found no sample implying the base (compare timed out) and are `unprobed`. Selected 549 from 111 families, 146 bases.
- 2026-12-05 07:15. PSP probe launched 06:20 (av2 28 jobs, av3 22, beside the TLSF stragglers); 319 of 320 rows by 07:13. `syntech-lift-roboticarm_Robot_87__m5705` still in compare, merged as unfinished. 9 revert, all at depth 1 (`narrow-field` 5); 4 `scope-swap` subjects got no compare answer and are unprobed. `seed_psp.py --probe` keeps the selected subjects that stay kept and tops up their bases: 5 dropped, 4 replaced, 93 selected.
- 2026-12-05 08:00. #304 (`7c8216a6`) had already reseeded the PSP corpus on `origin/main` for Konrad's bounded invariance. Rebased onto `origin/main` (backup `backup/tlsf-seeded-pre-rebase`) and kept the reseeded corpus; the probe results above describe the old one and are not applied. Next, at the user's request: bring the TLSF and PSP corpora in line with the FRETISH sideways corpus (2 to 4 edits, the same fault categories, probe under `base`, cluster caps and a control stratum), after merging the two seeding scripts.
- 2026-12-05 08:40. Merged `seed_tlsf.py` and `seed_psp.py` into `scripts/seed_corpus.py --lang tlsf|psp` (905 to 749 lines), the per-language rules one row each of `LANGS`. A/B against the old scripts: seeding 3 TLSF bases (155 candidates) and 2 PSP bases (107) gives the same files and selection; the TLSF merge reproduces the committed corpus; the PSP probe pass matches `seed_psp.py --probe` on the pre-reseed corpus byte for byte.
- 2026-12-05 13:10. Aligning both corpora with the FRETISH sideways corpus, on the user's request. `c7a88185`: PSP gains `drop-assumption`, and `sample-mutants --edit-sizes 2,3,4 --max N` composes faults as `seed.py` does for both languages (each step drops an assumption with odds 0.1, or else edits a uniformly drawn slot; edits stack). `174ed493`: `seed_corpus.py` seeds bases with 3 to 20 guarantees (TLSF 109 of 180, PSP 22 of 31), 15 candidates a TLSF base and 75 a PSP base (about the FRETISH 1,680 each), clusters in `bases.tsv`, and the `choose.py` selection (headline under 0.01, cap 40 a cluster, clusters in turns up to 120, 10 trivial controls). `probe_seeded.py --budget` bounds each subject. The probe config is now the FRETISH `base` arm (`sweep_O_base.toml`, generated on each host).
- 2026-12-05 14:00. The hosts' `build-release` trees were configured with Ubuntu's gcc outside nix, and the fork server from `3f0f82dc` segfaults in its link-time round trip there. Built `build-nix` under `nix develop` on both hosts; the runs use it.
- 2026-12-05 14:35. TLSF seeded: 1,635 candidates, 823 kept (av2 414 of 825, av3 409 of 810); probes started at once, 22 jobs a host, `--budget 3600`. PSP stopped: `sample-mutants` outran the 300 s tool timeout on two large SYNTECH17 bases, since every step lists the faults again. `4533fcfd` gives it 3,600 s; PSP relaunched at 14:45, 8 jobs a host.
- 2026-12-05 16:30. PSP stopped again: `sample-mutants` gave `roboticarm_Robot_74` 2 candidates in its hour. The base has 12,386 single faults (6,762 on guarantee 7) and every step rebuilt all of them. `b6c63633` builds only the drawn guarantee's faults (TLSF draw unchanged, byte-identical on an av2 base); Robot_74 then gave 24 candidates in 500 s. `0e1837f4`: `apply_probe` no longer reads "no sample implies the base" as a compare timeout, since 4 composed edits cannot be undone in 2 mutations; a compare that does not finish now marks the subject unfinished. The 5 TLSF subjects it had dropped were re-probed locally: all finished, p1 = p2 = 0.
- 2026-12-05 18:45. Done. TLSF (`31a5395d`): 1,635 candidates, 823 pass, 16 trivial, 6 unprobed, 801 headline; 120 headline from all 33 clusters + 10 trivial selected. PSP (`9c8e3ca6`): 1,650 candidates, 464 pass, 2 trivial, 1 unprobed, 461 headline; 120 headline from 7 clusters + 2 trivial selected. Three roboticarm bases (74, 227, 234) gave no subject.
