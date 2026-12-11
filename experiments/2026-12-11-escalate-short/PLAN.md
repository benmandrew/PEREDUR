# Escalate backend, short campaign

## Question

Does `runtime.realizability_backend = "escalate"` (PR #372) keep the paper engine's repair quality while cutting its wall time? Escalate gives ltlsynt each realizability query for 250 ms, then hands an undecided query to symgame for up to 2 s, and resumes ltlsynt if symgame does not decide it. It stops escalating for the run once 8 tries have decided fewer than a quarter. A one-run-per-arm validation on av3 ran ventilator at 0.41x and six lift seeds at 0.54x to 1.06x, with identical repairs on 13 of 14 pairs ("Escalate backend" in `docs/dev/performance.md`).

## Design

Sweep E holds two arms of sweep F's no-gate, the paper's full engine: `ltlsynt` and `escalate`, each stating the key. Both run at 1000 bred individuals, population 100, 2 threads a run and a 3600 s cap. Seeds 0 to 4 on 9 subjects make 45 pairs and 90 runs, on av3 at 14 jobs. `run_experiments.py` orders runs by seed, then subject, then arm, so the two arms of a pair run side by side under the same host load.

The subjects are the ones whose queries escalate, plus three where escalation never starts:

- `lift-plus-cruise-full` and `ventilator-controller`, where symgame decided most escalations in the validation.
- `sc-full-arbiter-unreal1-pb-2-26-pe`, where symgame decided none and the stop rule fired.
- `humanoid-503`, `humanoid-742` and `pcar-v2-888`, TLSF subjects with a few slow queries.
- `fsm-lmcps`, `liquid-mixer` and `valu3s-uc6`, whose queries finish in under 250 ms.

## Measures

Per pair, read from `results-escalate-short.csv`: `found_repair`, `n_repairs`, `best_relation`, `implies_ideal` where the subject has ideals, `wall_time_s` and `timed_out`. From each run's `run.json`, the escalations tried and decided, whether the stop rule fired, and ltlsynt's timed-out execs. A pair where both arms hit the cap is compared on repairs alone.

## Decision rule

Recommend `escalate` as the default if all four hold:

1. On every subject, the escalate arm finds a repair on at least as many seeds as the ltlsynt arm, and over all subjects with ideals its `implies_ideal` count is no lower.
2. The escalate arm has no more tooling-error rows than the ltlsynt arm.
3. Over the pairs where neither arm hit the cap, no subject's median wall-time ratio (escalate over ltlsynt) is above 1.10.
4. Lift's median wall-time ratio is at most 0.90.

Otherwise `ltlsynt` stays the default and the backend stays opt-in, with the failing condition recorded. A default change also needs a "Config vintage" entry in `docs/dev/config-and-provenance.md`.

## Amendment after the runs (user, 2026-12-11)

Every ventilator and arbiter run reached the 3600 s cap, so all 20 rows read `found_repair = 0`. A capped run is killed before the output gate writes `repair_N.json`, and the CSV counts only those files. On ventilator this hides the difference between the arms, so rule 1 is read alongside each run's `accumulated/` directory, which keeps the realisable candidates found during the search and survives the kill. The rule itself is not changed. The campaigns this decision feeds cap a run at 7200 s, not 3600 s.

## Outcome

Run on av3 from 19:25 to 22:08 UTC on 2026-12-11 at 409a40b; 90 rows, no tooling errors in either arm. All four conditions hold, so `escalate` is recommended as the default.

| Subject | Found (ltlsynt / escalate) | Median wall ratio, uncapped pairs | Escalations decided | ltlsynt timeouts, 5 seeds |
|---|---|---|---|---|
| `lift-plus-cruise-full` | 5 / 5 | 0.42 (0.35 to 0.82) | 4,396 of 5,000 | 324 to 116 |
| `humanoid-503` | 5 / 5 | 1.01 | 0 of 42, stopped every seed | 214 to 210 |
| `humanoid-742` | 5 / 5 | 1.01 | 0 of 41, stopped every seed | 213 to 219 |
| `pcar-v2-888` | 5 / 5 | 1.00 | 0 of 41, stopped every seed | 78 to 68 |
| `valu3s-uc6` | 5 / 5 | 0.93 | 8 of 8 | 1 to 0 |
| `liquid-mixer` | 5 / 5 | 1.00 | 5 of 5 | 0 to 0 |
| `fsm-lmcps` | 0 / 0 | 0.99 | none tried | 0 to 0 |
| `ventilator-controller` | 0 / 0, all capped | none | not recorded | not recorded |
| `sc-full-arbiter-unreal1-pb-2-26-pe` | 0 / 0, all capped | none | not recorded | not recorded |

1. Found counts are equal on every subject. `implies_ideal` is 9 for escalate against 8 for ltlsynt, from lift (5 against 4) and `humanoid-742` (4 and 4).
2. Neither arm has a tooling error.
3. The highest median ratio is 1.01, on the two humanoids.
4. Lift's median ratio is 0.42.

On ventilator the escalate arm saved 5 to 61 realisable candidates a seed (maximal sets of 3 to 51) and reached generation 9 to 12 of a budget of about 10, its last write coming 3,184 to 3,469 s in. The ltlsynt arm saved none on any seed: its input query ran out the 10 s ltlsynt timeout, and each run's log stops at the start-up warning. At a 7200 s cap the escalate arm would likely finish and write its repairs; that is an expectation from these timings, not a measurement. On the arbiter the arms saved the same candidates on seeds 0, 2, 3 and 4 (6 to 24 a seed), and on seed 1 ltlsynt saved 32 by generation 8 against escalate's 28 by generation 7. A capped run writes no `run.json`, so neither capped subject has escalation counts.

`fsm-lmcps` finds no repair in either arm at this budget, as in the one-run validation, so it tests wall time alone. Lift seed 1 is the one pair of 45 whose `best_relation` differs: "incomparable" under ltlsynt and "strictly stronger" under escalate, which is the extra ideal in condition 1.
