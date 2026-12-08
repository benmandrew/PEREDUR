# 2026-12-07-slow-probe

Declared on 2026-12-07 for the journal paper's evaluation redesign (`peredur-journal/EVALUATION.md`). Every earlier campaign left some subjects out of budget. The question is whether they now fit the 7,200 s cap at 2 threads a run, after the engine changes since (among them #337 and #338, which cut formula-building and allocation costs).

## Subjects (159)

- FRETISH: `ventilator-controller` (no realisability check on the original finished in 7,200 s), `lift-plus-cruise-full` (about 8.4 slot-h a run in `final-engine-lpc`), and whole `rad` (no arm found a repair).
- PSP SYNTECH17 imports that reached the 1,200 s smoke cap in `2026-11-22-psp-syntech`: AirportShuttle 176, 182 and 183, and `Elevator_cmp_Elevator_88`.
- The 19 PSP seeded subjects on `roboticarm_Robot_82` and `roboticarm_Robot_87` in the current corpus (#310). Six subjects on these bases were out of budget in the corpus before #304's reseed.
- `SLOW_PROBE_SYNTCOMP`: the 133 SYNTCOMP specs whose seed-0 run in `2026-12-01-syntcomp-unreal` (engine 953732b, sweep G `mrs`, 1 thread) reached the cap (89) or ended in a tooling error (44).

## Arms and budget

Sweep F's `base` and `no-gate` (the paper's `full`), under `nsga2-apportion`, at seed 0: 1,000 individuals, population 100, weights 0.1 0.2 0.7, weakening off, `--pin-vintage`, 2 threads a run, cap 7,200 s. That makes 318 runs. Blame-targeted slots are on in both arms and are ignored on TLSF (the engine warns).

The SYNTCOMP rows are not a like-for-like timing comparison with 953732b, since the config differs (sweep F against sweep G, 2 threads against 1). They answer whether these subjects fit the planned campaign's configuration.

## Hosts

Specs split by expected cost between av2 and av3, 16 jobs on CPUs 0-31 under 100G each (Ollama, for which earlier campaigns kept CPUs 30-31 free, is inactive on both hosts). At the old wall times the worst case is about 126 run-hours a host per arm, so about 16 h a host if nothing got faster.

On 7 Dec at about 16:00Z av3 was freed (user's request). It had finished 53 of its 158 rows. Those rows and their run directories were copied into av2's results, and the 16 runs it had in progress were stopped. `probe-av3` now runs on av2 after `probe-av2`, resuming past the copied rows, so av3's rows at d7cb44e4 sit beside av2's rows at the commit that moved the phase. The two commits differ only in this campaign's `campaign.toml` and `PLAN.md`.

Each row records `cpu_time_s`, so CPU over wall time shows how much of its 2 threads a run uses. The rows at d7cb44e4 and 2a93fa4e took it from wait4 on PEREDUR, which misses the tools the Spot server's zygote runs: their median CPU over wall time is 0.08 on a host with a load average near 30. Rows from later commits take it from a cgroup per run, which counts every process the run started (see "The declaration" in `docs/dev/campaigns.md`). Two 3-minute local runs used 1.69 and 0.89 cores. The read-out decides the threads per run of the main campaign.

## Read-out

For each subject and arm: wall time, timed out, tooling error, found repair. Report which subjects now finish under the cap, and for the SYNTCOMP subjects, which errors persist on the current engine.
