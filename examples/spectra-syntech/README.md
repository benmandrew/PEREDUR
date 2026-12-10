# Spectra specifications

These are 184 Spectra specifications vendored from [SpectraSynthesizer/spectra-specs](https://github.com/SpectraSynthesizer/spectra-specs) at commit aa9ddb4, under that repository's BSD 3-Clause licence (`LICENSE`). PEREDUR reads them natively: every driver that takes a `.tlsf` file also takes a `.spectra` file, and reads it into TLSF under `Mealy,Strict` semantics. `docs/dev/spectra.md` describes the reader.

| Folder | Files | Spectra's verdict |
|---|---|---|
| `SYNTECH15/unrealizable` | 17 | unrealisable |
| `SYNTECH17/all_realizable` | 123 | realisable |
| `SYNTECH17/all_unrealizable` | 26 | unrealisable |
| `SYNTECH20/unrealizable` | 3 | unrealisable |
| `forklift/unrealizable` | 4 | unrealisable |
| `cimattiAnalyzing/realizable` | 10 | realisable |
| `SYNTECH17/patterns` | 1 | the pattern library, `DwyerPatterns.spectra` |

The folder names keep the upstream spelling. These specifications compare the GR(1) tools against PEREDUR; the SYNTCOMP specifications carry the rest of the evaluation.

## Manifest

`manifest.csv` has one row per specification and four columns. `file` is the path relative to this folder. `label` is the verdict the folder name gives. `verdict` is the result of PEREDUR's `realize`: `realizable`, `unrealizable`, `undecided` when it gave no verdict within its budget, or `refused` when the reader refuses the file. `seconds` is the wall time of the deciding run, and is blank unless the file was decided.

The table was made on 2026-12-10 on av2, with Spot 2.16.3 and a release build of commit 8afd7030. Every file got `realize --timeout 300` under an 8 GB memory cap. The files from unrealisable folders that stayed undecided got a second run with `--timeout 3600` and a 16 GB cap, which decided 3 more.

| Folders | realizable | unrealizable | undecided | refused |
|---|---|---|---|---|
| unrealisable | 0 | 27 | 22 | 1 |
| realisable | 43 | 1 | 88 | 1 |

The refused file in the unrealisable folders is `Elevator_unrealizable_ver2`, which uses the `trig` operator. The refused file in the realisable folders is `roboticarm_Robot_304`, which uses an undefined predicate. `SYNTECH_SPECS` in `scripts/run_experiments.py` registers the 27 rows whose label and verdict are both `unrealizable`, under the prefix `st-`. Undecided files stay out, because the realizability of a repair could not be checked either. The strict semantics makes them hard: under the old non-strict lowering `ConvoyCar_250` was decided in 106 s, but strict runs of it went past 7,200 s and 20 GB.

The reader turns the constraints of a *monitor* into *locked guarantees*, so a monitor whose constraints can have no solution makes the system lose. `Elevator_cmp_Elevator_54`, from a realisable folder, is unrealisable for this reason alone: its `currentFloor` monitor has no value between floors. With that unused monitor deleted, the file is realisable in 34 s. Spectra reads such a monitor differently. Three registered files have monitors that the environment may be able to drive into a contradiction (`Elevator_cmp_Elevator_88`, `SimpleVehicle_VehicleSpec_78` and `SimpleVehicle_VehicleSpec_79`), so their unrealisability may have a different cause from the one Spectra found. Those three rows are the ones to check first before reading a repair result as a repair of Spectra's conflict.
