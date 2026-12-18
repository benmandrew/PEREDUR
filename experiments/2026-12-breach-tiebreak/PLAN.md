# Breach tie-break campaign

The campaign decides whether `fitness.status_tiebreak = "breach"` improves the repairs the search finds. The tie-break separates candidates of equal maximal-realisable-subset (MRS) status by *breach*: the chance that random inputs reach, within 5 rounds and against the best system, a state in which the guarantees can no longer be met. It is off by default.

The rules below were committed before the smoke test ran. The smoke test sets only the numbers in "Size".

## Question and arms

Four arms form a 2×2 factorial: the journal campaign's searches `base` and `full`, each with the tie-break off and on. `arms.toml` declares them, and each `-breach` arm differs from its partner in one key.

- **Two searches.** `full` adds novelty and maximality removal, which also act on selection, so a gain on `base` alone could vanish there. The tie-break's main effect uses the runs of both searches, so the second search costs the main effect no power and adds a test of the interaction.
- **Output climb off.** The climb runs after the search and the tie-break cannot act on it.
- **No random tie-break arm.** Such an arm would show whether the gain comes from breach or from any reordering of ties. That matters only if breach wins, and the arm would take a fifth of the runs from the main comparison.

## Subjects

The subjects are the seeded mutants of the TLSF, FRETISH, and PSP corpora. Each was made by adding faults to a realisable base, so each has a known target, which the external subjects lack. The Spectra mutants are left out: their 41 mutants fall in 5 clusters, too few to carry a claim about the language.

Mutants of one base specification are correlated, so the draw is balanced over the registry's clusters. Within a language it takes the same number from each cluster, fewer where a cluster is smaller, by smallest SHA-256 of the name. No outcome enters the draw.

## Budget of a run

A run has the journal campaign's budget of 1,000 individuals at population 100, so a result carries over to that campaign. Equal individuals test whether the tie-break guides the search better; its cost in time is measured apart. The wall cap is 600 s in place of 7,200 s, because 8 hours on two hosts hold 128 slot-hours and one capped run at 7,200 s would take 2 of them. A run killed at the cap is scored on the repairs it had accumulated.

## Measures

The primary measure is *recovery*: a run recovers when one of its accumulated repairs implies the mutant's target. It is the journal campaign's measure for seeded mutants, and it reads the quality of a repair as well as its existence.

If the smoke test's recovery share, pooled over all four arms, falls outside 10% to 90%, recovery is too near its floor or ceiling to move. The primary measure is then the generation of the first repair, with a run that finds none counted at 100. The pooled share hides which arm did better, so this choice cannot favour either side.

The secondary measures are the share of runs that find a repair, the generation of the first repair and of the first recovery, the seconds to the first recovery (which charge the tie-break for its own time), the number of accumulated repairs, and the wall time.

## Statistics

`scripts/breach_report.py` pairs each breach run with the off run of the same mutant, seed, and search. Both ran on one host, since `enqueue` splits by seed. Differences are averaged over a mutant's seeds and searches, then over mutants. The *p*-value flips the sign of whole clusters, and the 95% confidence interval (CI) resamples whole clusters, so mutants that share a base never count as independent evidence. On 600 simulated campaigns without an effect, at each of four designs, the test rejected in 3.2% to 4.8% and the CI excluded zero in 5.0% to 6.8%, so a decision to turn the tie-break on needs both. The primary measure has one test. The secondary measures are descriptive, and their *p*-values take a Holm correction before any is quoted.

## Decision

The smallest gain worth having is 5 points of recovery, or a tenth of the off arms' mean for the generation of the first repair.

| Result on the primary measure | Decision |
|---|---|
| The CI lies wholly below the smallest worthwhile gain | Leave the tie-break off. |
| The CI lies wholly above zero and reaches the worthwhile gain, and *p* < 0.05 | Turn it on, unless a language's estimate is a loss of 5 points or more, or the median wall time rises by over 25%. Those cases go to the author. |
| Anything else | Unresolved. The report states the CI and the number of mutants that would settle it. |

## Smoke test

`experiments/2026-12-breach-smoke` runs the four arms on one mutant from each of 20 clusters per language, at seeds 0 and 1: 480 runs. It checks the declaration from run to report. It also supplies the two quantities that fix the size, the run times and the variance of the paired difference. Two seeds are the fewest that separate seed noise from differences between mutants.

Its effect estimates are reported as they stand. They do not enter the campaign's analysis, which uses seeds from 2 upwards.

## Size

The grid is 1, 2, 3, or all mutants per cluster, by an even number of seeds from 2 to 12, half on each host. A design is affordable when its predicted run time is at most 6.5 hours a host, which leaves 1.5 hours for scoring, the queue's five-minute gaps, and error in the prediction. Among the affordable designs, the campaign takes the one with the smallest predicted standard error on the primary measure, from the smoke test's between-mutant and between-seed variances. `breach_report.py size` computes the table. It sets the correlation between two mutants of one cluster at 0.5, the middle of its range, because the smoke test has too few such pairs to estimate it.

## Size, as set by the smoke test

The smoke test ran on 2026-12-18 at `4165c9fc`: 480 runs, no errors, 17 runs killed at the cap. This section was written after it and before the campaign.

- **Primary measure.** Recovery was 5.0% over all four arms, below the 10% floor, so the primary measure is the generation of the first repair. A gain is a decrease. The off arms' mean was 4.04 generations, so the smallest gain worth having is a tenth of the campaign's own off mean, about 0.4 generations, and the same amount replaces the 5 points in the rule on a language's loss.
- **Size.** The sizing rule gives 2 mutants per cluster (222 mutants) at 4 seeds, 2 to 5: 3,552 runs, a predicted 4.85 hours a host, and a predicted CI of ±0.08 generations. The overhead factor of 1.05 is the smoke test's slot time over its runs' wall time. Recovery has a predicted CI of ±0.9 points.
- **An added secondary analysis.** In 94 of the 120 `base` runs without the tie-break the first repair came in generation 1, which leaves the tie-break little to improve. The report therefore repeats every measure on the pairs in which either arm's first repair came after generation 1 (the subset `late`). The condition treats the two arms alike. The subset is secondary, and the decision stays with all pairs.

The smoke test's own estimates were no change in recovery (95% CI −2.2 to +1.7 points) or in the first repair's generation (−0.09 to +0.14). With the tie-break on, runs accumulated fewer repairs, by a factor of 0.77 on the geometric mean, and took longer, by a factor of 1.31 on the geometric mean and 1.13 on the median pair.

## Result

The campaign ran on 2026-12-18 at `f3bb6ef1`: 3,552 runs, no errors, 223 runs killed at the cap (110 off, 113 on). The decision is to **leave the tie-break off**.

| Measure, all pairs | Off | On | Difference (95% CI) |
|---|---|---|---|
| Generation of the first repair (primary) | 3.411 | 3.417 | +0.006 (−0.316 to +0.341), *p* = 0.92 |
| Runs that find a repair | 98.3% | 98.3% | 0 (−0.3 to +0.3 points) |
| Recovery | 8.8% | 8.3% | −0.6 points (−1.5 to +0.3) |
| Accumulated repairs, geometric mean | 110 | 87 | ×0.79 (0.75 to 0.83) |
| Wall time, geometric mean | 15.3 s | 20.7 s | ×1.35 (1.22 to 1.54) |

A gain on the primary measure is a decrease, and the smallest one worth having was 0.341 generations. The CI allows a gain of at most 0.316, so it lies wholly short of that and the first row of the decision table applies. The margin is narrow, and five repeats of the bootstrap at other random seeds gave the same verdict. The last two rows keep *p* < 0.001 after the Holm correction. The median pair took 1.15 times as long with the tie-break on.

Two limits apply to the result.

- **Precision.** The CI is four times wider than the predicted ±0.08. Two PSP mutants at seed 3 moved by 97 generations one way and 74 the other. At one seed, `base` and `full` also reach their first repair at nearly the same generation, so the second search added little evidence on this measure. Resampling whole clusters allows for that, but the sizing rule did not.
- **Easy subjects.** In 73% of pairs the run without the tie-break found a repair in generation 1. On the subset `late` the difference was −0.02 generations (−0.84 to +0.86), which is too wide to exclude a useful gain on specifications that are hard to repair.

`breach_report.py report` wrote the full tables to `experiments/breach-tiebreak/report/` on av2.
