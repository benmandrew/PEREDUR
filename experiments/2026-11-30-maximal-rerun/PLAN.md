# 2026-11-30-maximal-rerun

Every arm the NFM 2027 paper reports, rerun on the maximal-output engine (PR #274) with the symbolic realizability backend (PR #275), at one commit off main and one host layout (user, 2026-11-30 and 2026-12-01).

## Why

PR #274 makes a run's output the maximal set of the accumulator M and climbs only those members. Before, the climb ran on every realisable accumulated repair. The output of an arm with the climb on can change, and so can its wall time, so the paper's numbers no longer describe the engine. On the smoke test (`2026-11-30-maximal-output-smoke`) `full` recovered on the same 45 of 130 seeded mutants at 0.84× the old wall time.

The arms with the climb off (`base`, `random`, `no-climb`, `only-remove`, `only-novelty`) choose the same output as before. They are rerun anyway, so that every arm comes from one campaign. The paper's arms now come from five sweeps (F, T, W, C and R in the paper's `scripts/import_data.py`), which ran at different loads, and the wall-time contrasts had to pair across them with care. Here every arm of a (subject, seed) runs on one host in one phase.

Main's engine also differs from sweep F's by #271 (a FRET mode formula kept in the scope). It changes only formula-mode scopes, which only `ventilator-controller` has, and that subject is not run.

PR #275 adds `tools/symgame`, a symbolic safety and GR(1) game solver, as a realizability backend. Under `realizability_backend = "symbolic"` a query goes to symgame first and falls back to ltlsynt where symgame declines, times out or fails, so verdicts should not change but every arm's query times can. The user chose it for every subject (2026-11-30). The campaign runs on main plus two local commits that main does not have on origin yet: symgame timeouts are remembered, so a query holding every conjunct of a timed-out one skips symgame (42d5febb, run.json schema 80), and a note on why symgame goes before the controller store (6c123bb8). Before the relaunch, `symgame_fuzzer` ran 10 minutes on each host with 32 workers: 693,993 cases against Spot's `ltl_to_game` and `solve_game`, no mismatch, timeout or out-of-memory kill.

## Design

The configs are the ones the paper's arms ran, byte for byte, plus `realizability_backend = "symbolic"` in `[runtime]` (`gen_configs.py --realizability-backend symbolic`): sweep F's `base`, `only-climb`, `only-remove` and `only-novelty`, sweep F's `base` under `random`, and sweep T's `full`, `no-climb`, `no-remove` and `no-novelty` (sweep T's `full` is sweep F's `no-gate`). Sweep T is ported to main's `scripts/gen_configs.py` from `campaign/final-engine` unchanged.

| Phase | Subjects | Arms | Seeds | Runs |
|---|---|---|---|---|
| lpc | lift-plus-cruise-full | full, base, random | av2 0-4, av3 15-19 | 30 |
| rad | rad | 9 | av2 0-4, av3 15-19 | 90 |
| small | the 9 smaller specifications and rad's 10 cores | 9 | av2 0-14, av3 15-29 | 5,130 |
| seeded | the 130 sideways seeded mutants | 9 | av2 0-2, av3 3-4 | 5,850 |
| lmcps | fsm-lmcps | 9 | av2 30-179, av3 180-329 | 2,700 |
| seeded-extra | seeded fsm-lmcps m01, m02, m06, m07, m09 | 9 | av3 5-29 | 1,125 |

The last two phases feed the pooled passes alone, as `2026-11-26-extra-seeds` and `2026-11-27-seeded-random-extra` did. Here `random` runs every extra seed beside the Pareto arms, so random's seeded pool covers the same mutants without a top-up.

Every phase but lpc and rad runs 15 jobs × 2 threads on CPUs 0-29. lpc runs 3 jobs × 10 threads, and rad 7 jobs × 4 threads. CPUs 30-31 stay free for the Ollama server.

## Cost

From sweeps F and T's mean run times per arm, under ltlsynt; the symbolic backend can move them either way. Sweep F's small set and cores ran 7 jobs a host, where every tool call took 29-39% less time than at 15 jobs, so its means are scaled by 1.35. The climbing arms should run faster than these figures.

| Phase | Slot-h (2 threads) | av2 | av3 |
|---|---|---|---|
| lpc | – | 3-4 h | 3-4 h |
| rad | – | 0.3 h | 0.3 h |
| small | 151 | 5.0 h | 5.0 h |
| seeded | 196 | 7.8 h | 5.2 h |
| lmcps | 34 | 1.1 h | 1.1 h |
| seeded-extra | 27 | – | 1.8 h |
| Total | | about 17.5 h | about 17 h |

## Before enqueueing

1. The user approves the compute.
2. Ask the GAWAIN session in the mailbox before queueing on av2 and av3.
3. Stage, then enqueue on both hosts.

## After the runs

1. Collect every profile and check the row counts.
2. Check the non-climbing arms' repair sets against sweeps F and T (as `2026-11-26-one-way-wall/scripts/check_repairs.py` did): they should match wherever no tool call timed out.
3. The pooled passes, as their own campaigns over the collected run directories: the 8 Pareto arms on the specifications and on the seeded corpus, and `random` against `base` on each, all with the extra seeds joined. Each is pooled locally, then rsynced, fingerprinted and compared on the hosts, and reduced on av2 (`pooled_reduce.py --pooled-balls --ball-k 3`, `joint_measures.py --half-control`). The two-arm passes reuse their 8-arm pass's word sample. About 6-8 h.
4. Score the seeded runs' recovery against time (`score_seeded.py` on both hosts, as for `curves-seeded`), for the paper's `fig:recovery`. About 1 h.
5. Import into the paper (`import_data.py`, `import_curves.py`). Both can then read this campaign in place of sweeps F, T, W, C and R.

## Log
- 2026-11-30: enqueued 19:57Z (av2 128, av3 121); started with lift-plus-cruise-full. Cancelled 23:20Z on both hosts at 12 and 11 of 15 lpc runs: #273 (symbolic realisability backend, for every subject) changes every arm, so the campaign restarts on main once it merges (user, 2026-11-30).
- 2026-12-01: #275 merged (1da1e423). Fuzzed 23:57Z-00:07Z on both hosts (no mismatch). Configs gain the symbolic backend; relaunched on main.
- 2026-12-01: cancelled again before it started (av2 129, av3 122), for two wall-time issues an independent review found in #275: symgame timeouts were not remembered, and a symgame verdict stores no controller for reuse. The first is fixed (42d5febb). For the second, `full` on lift-plus-cruise-full, seed 0, ran on av2 under both backends side by side: symbolic 1,845 s wall against ltlsynt with the controller store 2,647 s; symgame decided a query in 0.26 s against 0.30 s per reuse attempt, so the order stays (6c123bb8). Rebased onto both and relaunched.
- 2026-12-01: all phases done (av3 17:44Z, av2 18:35Z) and collected: 5,130 small-set and cores rows, 90 rad, 30 lift-plus-cruise-full, 5,850 seeded, 2,700 fsm-lmcps and 1,125 seeded-extra. Step 3: four pooled passes written by `2026-12-01-maximal-pooled/scripts/make_design.py` (aea3c833) and pooled locally under MemoryMax=20G: specifications 19 subjects with fsm-lmcps at seeds 0-329, 242,232 nodes; seeded 129 subjects (m06 out, 2 members an arm), 144,184 nodes; random on the specifications 75,877 nodes; random on the seeded corpus 128 subjects (m02 also out, random 1 member), 47,434 nodes. Inputs rsynced to both hosts and checked against INPUTS.sha256. Step 4: `score_seeded.py` started 19:17Z on both hosts over results-maximal-rerun-seeded (seeds 0-4), into experiments/curves-maximal-rerun-seeded/<host>.csv.
- 2026-12-01 19:40Z: the pooled passes' first entries (av2 131, av3 124) failed three times at staging, refused because score_seeded's compare and black processes were live in the host checkouts. Killed score_seeded on both hosts and requeued 131 and 124 (132 and 125 each spent one attempt meanwhile). score_seeded restarts once pass 1 has staged; all four passes share commit aba0b35, so nothing restages after that.
- 2026-12-01 20:00Z: 131 and 124 staged at aba0b35 and running; score_seeded restarted on both hosts (JOBS=5, CPUs 0-27, over results-maximal-rerun-seeded).
- 2026-12-01: av3 word copy for maximal-pooled-random done after 124 passed its fingerprint phase (3 of 3 subjects, words identical).
- 2026-12-01: av2 word copy for maximal-pooled-random done after 131 passed its fingerprint phase.
- 2026-12-01 22:00Z: score_seeded finished on both hosts (av3 20:29Z, av2 20:40Z) and was collected to experiments/curves-maximal-rerun-seeded/ (ignored): 3,510 runs from av2 and 2,340 from av3, 5,850 in all.
- 2026-12-01 23:09Z: av3 word copy for maximal-seeded-pooled-random done after 125 passed its fingerprint phase (63 of 63 subjects, words identical).
- 2026-12-02 02:09Z: av2 word copy for maximal-seeded-pooled-random done after 132 passed its fingerprint phase (65 of 65 subjects, words identical).
- 2026-12-02 03:40Z: all four pooled passes done. av3 (124-127, compare only) ended 01:20Z. On av2, with reduce: maximal-pooled 19:45-00:32Z, maximal-seeded-pooled 00:35-02:44Z, maximal-pooled-random 02:45-03:09Z, maximal-seeded-pooled-random 03:10-03:30Z. The four <pass>-reduced directories (strength, ball-radii, ball-radii-pooled, joint; 11 files each) were rsynced from av2 to experiments/ (ignored) and match the host's file counts. Posted done av2 and done av3. Not yet imported into the paper.
- 2026-12-02: step 2, `scripts/check_repairs.py` against the final-engine checkout's local twins (4,440 pairs of the non-climbing arms; rad, lift-plus-cruise-full, fsm-lmcps seeds 30-329 and 1,935 seeded runs have no local twin). 2,683 pairs differ byte for byte, but 2,567 of them hold the same repairs, fitness included, under different repair_N numbers. Of the 116 with a different repair set, 113 had a tool timeout in one run or both. The other 3 (fsm-combined random seed 28; seeded fsm-combined add-not-limits-extend-within m01 base seed 1; seeded fsm-timing extend-within m13 random seed 3) replay deterministically on 6c123bb8 and stop in shadow mode where symgame answers REALIZABLE and ltlsynt UNREALIZABLE. In each, ltlsynt (Spot 2.16.1) is wrong: it answers REALIZABLE with `--decompose=no`. See `ltlsynt-decompose/`: on a minimal case ltlsynt verifies a controller for two guarantees and then calls the same guarantees under an added assumption unrealisable. Sweeps F, T, W, C and R ran on ltlsynt alone, so their verdicts carry this error wherever decomposition applied; the rerun keeps it only where symgame declines or times out and ltlsynt decides.
- 2026-12-02: step 4 completed for the seeded-extra runs: scored locally (score_seeded.py with SUBJECTS pointed at the corpus worktree, compare and maximal from 6c123bb8, the rerun's engine code) into experiments/curves-maximal-rerun-seeded/extra.csv, 1,125 runs. Rescoring 40 of av3's scored runs locally reproduced av3.csv's times and ideal counts exactly.
