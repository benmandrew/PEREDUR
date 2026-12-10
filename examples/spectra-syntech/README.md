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
