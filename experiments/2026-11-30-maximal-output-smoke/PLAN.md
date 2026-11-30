# 2026-11-30-maximal-output-smoke

Three smoke tests of how a run picks its output, on `engine/maximal-output` (user, 2026-11-30). This PLAN covers all three campaigns: this one, `2026-11-30-maximal-output-smoke-union` and `2026-11-30-maximal-output-smoke-stream`.

The final engine (`campaign/final-engine`, 315ceb5f) merges every accumulated repair into the final population, climbs every member of that union, and then reduces it to a maximal set. The user wanted the climb to act on maximal repairs alone. The question was which set to climb, and whether the choice costs recovery on the seeded corpus.

## Design

Every campaign runs sweep F's `no-gate` (the paper's `full`) at seed 0 on the 130 sideways seeded mutants, split by subject name: the first 65 on av3 and the rest on av2, 15 jobs × 2 threads on CPUs 0–29 under 48G, with a 900 s cap a run. The reference is `final-engine-seeded`'s seed 0 of `no-gate` at 8948138, where the engine source differs from 315ceb5f only by the refactor 3f13f457. Two reference runs took over 900 s and count as capped with no recovery.

| Campaign | Commit | Output |
|---|---|---|
| `2026-11-30-maximal-output-smoke` | 4767b0cd (branch `engine/maximal-output-pop`) | the final population's gated members, reduced to a maximal set, climbed, and reduced again |
| `2026-11-30-maximal-output-smoke-union` | 05ba4ca9 (branch `engine/maximal-output-union`) | the same over the final population and the accumulated repairs it lost, screened afresh |
| `2026-11-30-maximal-output-smoke-stream` | bce894c9 | that union's maximal set taken from the in-search implication stream (`snapshot()`), climbed, and the climbed results screened again |

The gated members of the final population are already accumulated, so the union's maximal set is the maximal set of the accumulator, which the stream already holds.

## Results

Recovery is the share of runs with a repair that implies the base. No run's `compare` timed out.

| | Reference | Population only | Union | Stream |
|---|---|---|---|---|
| Recovered | 45 | 33 | 45 | 45 |
| Found a repair | 125 | 124 | 123 | 124 |
| Repairs a run, median (mean) | 17.5 (23.8) | 9 (9.3) | 17 (22.5) | 17 (23.0) |
| Wall time, median | 115 s | 78 s | 120 s | 98 s |
| Wall time over the reference, median (IQR) | 1 | 0.70 (0.61–0.81) | 0.96 (0.85–1.13) | 0.84 (0.71–0.94) |
| Time after the search (`finish_wall_s`), median | – | 12 s | 54 s | 27 s |

- Population only loses recovery on 12 mutants and gains it on none (exact sign test, p = 0.0005). On each of the 12 the reference's best relation was strictly stronger than the base, and this variant's is incomparable. The repairs that recover the base are accumulated and no longer in the final population: the accumulator's maximal set has a median of 31.5 members a run, against 9 in the output.
- The union and the stream recover on the same 45 mutants as the reference: none lost, none gained.
- The climb takes 1–4 s a run on this corpus. The union's extra time is the implication screen over every accumulated repair (52 of 54 s on the median run, sw-fsm-lmcps s3-6-7-13 m02), which the stream avoids.
- The reference ran 10 days earlier, so its wall-time ratios carry host-to-host noise; the three variants ran within 2 hours of each other on the same hosts.

The user kept the stream variant (2026-11-30). The version merged to main pushes the climbed results back into the stream and takes the output from its `finish()`, so the climbed results are not screened a second time; the output set is the same, and the tail is shorter by that screen.

## Log

- 2026-11-30 17:30Z: population-only enqueued (av2 125, av3 118); done 17:50Z; collected.
- 2026-11-30 18:15Z: union enqueued (av2 126, av3 119); done 18:37Z; collected.
- 2026-11-30 18:47Z: stream enqueued (av2 127, av3 120); done 19:10Z; collected. Results directories and CSVs are untracked in the local checkout. Hosts handed to the GAWAIN session's timing pass.
