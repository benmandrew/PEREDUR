# 2026-12-01-syntcomp-unreal

Rebuttal run for the TACAS 2027 submission. Reviewer 1 asked how many of the unrealisable SYNTCOMP specifications PEREDUR can repair. The paper's default arm (nsga2-apportion, MRS, 1000 individuals, 7200 s cap) runs once, at seed 0, on each of the 413 SYNTCOMP 2026 (v2) TLSF files tagged UNREALIZABLE. `campaign.toml` holds the configuration and the split between av2 (203 specs) and av3 (210 specs).

## Results

| Outcome | Runs | Repair found |
|---|---|---|
| Finished | 280 | 266 |
| Hit the 7200 s cap (`timed_out = 1`) | 89 | 0 |
| Tooling error (`tooling_error = 1`) | 44 | 0 |

Of the 44 tooling errors, 41 stopped because more than 7 of 50 candidates in a generation hit the 60 s `ltl2tgba` limit. Most of these are the `ltl2dba` parametric families, whose automata grow exponentially, and the rest are the smart-home specifications. Two stopped when `ltl2tgba` exited with code 2 (`ltl2dba-c2-unreal-pb-16-pe`, `ltl2dba-r-pb-6-pe`), and one (`pb-4-16-pe`) was killed by the OOM killer on av3. The 14 finished runs without a repair are 12 load-balancer and arbiter instances, coffemachine and time.

## Log

- 2026-12-02: the 43 runs that aborted with "scoring failed" were given tooling-error rows by hand on both hosts, with backups beside each CSV (`.bak-20261202T190145` on av2, `.bak-20261202T183144` on av3). Later runs write these rows themselves (peredur PR #276).
- 2026-12-02: `pb-4-16-pe` was left out of the runs after the OOM kill and given a tooling-error row (wall time 5833 s; backup `.bak-20261202T203528` on av3).
- 2026-12-02: `jarvis-gideon-a02758ea` had crashed on a stack overflow in guard counting. It was rerun on av2 from `campaign/syntcomp-unreal-jarvis` at 2d4a8f24, which carries the fixes from PRs #276 and #277. It finished in 1127 s with 9 repairs.
- 2026-12-03: both hosts done and collected with `campaign.py collect --csv results-syntcomp-unreal.csv` into `experiments/results-syntcomp-unreal.csv` and `experiments/results-syntcomp-unreal/` (ignored): 203 rows from av2 and 210 from av3, 413 in all, with no duplicate keys. The run directory also holds three `seed01` directories left from before the campaign was narrowed to one seed. They have no rows. Rows come from commits 3bdef803 (380, including all 44 tooling-error rows), 1beee5f7 (32) and 2d4a8f24 (jarvis-gideon).
