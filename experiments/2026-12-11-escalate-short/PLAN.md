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
