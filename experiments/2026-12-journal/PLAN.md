# Journal evaluation campaign

The campaign behind every number in §5 of the journal paper. It runs once, at one tagged engine commit. The design, with its research questions, roles, measures and statistics, is pre-registered in the paper repository's `EVALUATION.md`, and this file does not restate it.

## Declaration

- `arms.toml` holds the seven configurations of the paper's `tab:arms`. `configs/` holds the configs that `scripts/arm_configs.py write` makes from it, with every key stated.
- The `journal-*` profiles in `scripts/run_experiments.py` name the arms and take their subjects from the registry (`examples/registry/`) by role, so no subject is chosen by hand.
- `arms.toml` also declares the AuRUS phases' subject lists, which `arm_configs.py write` puts in `lists/` from the registry: the TLSF subjects and the TLSF reach entries.
- `campaign.toml` names the phases and each phase's seeds, and no host. The hosts are named at `enqueue`, which freezes the split of seeds into each host's queue entry and records it in `assignment.toml`.

| Profile | Arms | Specifications | Seeds |
|---|---|---|---|
| `journal-subject` | all seven | registry `subject`, TLSF, FRETISH and PSP | 0–9 |
| `journal-seeded` | all seven | registry `seeded-mutant` | 0–4 |
| `journal-reach` | `full` | registry `reach` | 0–2 |
| `journal-spectra` | `base`, `full` | SYNTECH files that `realize` confirms unrealisable | 0–9 |
| `journal-spectra-seeded` | `base`, `full` | both Spectra seeded strata | 0–4 |
| aurus phase `aurus-subject` | AuRUS | `lists/aurus-subjects.txt` (TLSF subjects) | 0–9 |
| aurus phase `aurus-reach` | AuRUS | `lists/aurus-reach.txt` (TLSF reach) | 0–2 |

A subject's reach runs are its seeds 0–2 of `full` in `journal-subject`, so `journal-reach` runs only the `reach` entries.

## Settings decided for this campaign

- **Controller store off** in every arm (`runtime.controller_reuse_min_guarantees = 0`). The store runs only on FRETISH queries and changes no repair. It is gated on the startup screen's ltlsynt time, which in earlier campaigns spread up to 83× for one specification over seeds and hosts; in the final engine's `lift-plus-cruise-full` campaign 7 of 30 runs fell under the 150 ms gate. Any screen threshold lets host load switch the store per run, and wall time is a measure.
- **AuRUS with `-onlyInputsA` on every subject.** §4.1 of the AuRUS paper restricts new assumptions to inputs to prevent trivial solutions; the repository's default is off, and the authors' drivers pass the flag on some families only. AuRUS runs at `e1cfadf`, the fork that writes each solution as it is found, with the flags fixed in `scripts/aurus_campaign.py`.

## Before the final campaign is enqueued

1. The registry probe, `experiments/2026-12-journal-probe-a/` and `-b/`, has run `base` and `full` at seed 0 on every `candidate` under this campaign's configs, `scripts/registry_probe.py` has written `examples/registry-probe.csv` from both halves, and `build_registry.py` has rerun, so the registry has no candidate left. Each half is one seed, so each goes to one host. A crashed run leaves its entry a candidate until it is rerun.
2. The FRETISH and PSP seeded corpora are in the registry, and the Spectra assumption stratum is tracked in `examples/spectra-assumption-seeded`.
3. `python3 scripts/arm_configs.py check experiments/2026-12-journal --final` exits 0. The campaign's `configs` line runs it at every stage and tick.
4. The pilot campaign, `experiments/2026-12-journal-pilot/`, has run every arm on the named specifications of `journal-pilot` and AuRUS on three TLSF entries, at seed 0. `arm_configs.py verify` passes on its runs, and the paper repository's `data/journal-2026-12/reduce.py --check-inputs` finds every measure's inputs, with the pilot tree read as both a subject and a seeded corpus. The pilot's wall times set each phase's `jobs`.
5. The engine commit is tagged `provenance/2026-12-journal` before the branch is enqueued.

## After

`archive_campaign.py backup` copies each host's raw output off the host while the campaign runs, and `archive_campaign.py close` vendors the scripts and writes `PROVENANCE.json` when it ends. `arm_configs.py verify` runs on every collected tree before analysis.
