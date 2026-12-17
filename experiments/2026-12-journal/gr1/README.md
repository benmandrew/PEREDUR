# The GR(1) repair tools' runs

These are the runs of GLASS, JVTS-Repair and AMT13 (the ICSE 2019 artifact) that the journal campaign's GR(1) phases read. No campaign host reruns them, so they are tracked here whole. Each directory is copied byte for byte from the paper repository (`peredur-journal`) at commit 2825991, and its `PROVENANCE.txt` records how the run was made.

- `tools/`, from `data/gr1-tools-2026-12/`: the 46 SYNTECH files tagged unrealisable, one job per tool and file. `outcomes.tsv` has one row per tool and file; `out.tar.xz` holds every job's output.
- `seeded/`, from `data/gr1-seeded-2026-12/`: the guarantee stratum of the Spectra seeded corpus. `specs.tar.xz` holds the mutants the tools read.
- `asm-seeded/`, from `data/gr1-asm-seeded-2026-12/`: the assumption stratum, with `reused.txt` and `journal.txt` as that run wrote them.

| File | SHA-256 |
|---|---|
| `tools/out.tar.xz` | `3ba94c0eb28a42cb4e47961934f00ccb44a5f9db4da6f9e7ea39b5bf0308fe6d` |
| `seeded/out.tar.xz` | `20ffbb4a405b3091910231d15102bc3170849cae1559e12d9bd02ee8d56bb8b1` |
| `seeded/specs.tar.xz` | `26edf9748902fbeb1df4189561058aa21d5a5a84d94f6dbf97d725961388ca7a` |
| `asm-seeded/out.tar.xz` | `523f67ed3d53e1c23f038e46ca8932537643c1e989a3f3348c7e82cfe2c0be15` |
| `asm-seeded/specs.tar.xz` | `db1024aa2655820cded0dd5a1c8f3dc0998994333c270ad21eb8d1eff8b3c350` |

Only the tools' own output is here. Everything the paper repository derived from it is produced by the campaign's declared phases instead, so it is not copied. `peredur-status.csv` is written by the `gr1-status` phase (`gr1_construction.py status`) from PEREDUR's own Spectra verdicts in `examples/spectra-syntech/manifest.csv`. The screen of `data/gr1-screen-2026-12/` is the `gr1-screen` phase (`gr1_screen.py`, with `gr1-vacuity` built from `scripts/gr1_vacuity.cpp`). `tables.py` and `grid-table.tex` are replaced by the `gr1-outcomes` phase, and the comparison with `full` by the `gr1-compare` phase. The seeded recovery (`split_repairs.py`, `compare_all.sh`, `recovery_tsv.py` and their outputs `recovery.tsv`, `compare.log` and `cmp.tar.xz`) is the `gr1-recovery` phase (`gr1_seeded.py`), which compares the repairs in `seeded/` and `asm-seeded/` with each mutant's `fixes/base.spectra` in `examples/spectra-seeded` and `examples/spectra-assumption-seeded`. Their `tables.py` is the `gr1-seeded-tables` phase (`gr1_seeded.py tables`), which counts `tab:gr1-seeded`'s tool columns from that phase's `recovery.tsv` and writes the same macros as the paper repository's `numbers-gr1-seeded.tex` and `numbers-gr1-asm-seeded.tex`; it reads each mutant's group from its `seed.json`. The probe CSVs, `mutants.csv.gz`, `selected.txt` and `faults.tsv` were left out: the campaign does not read them.
