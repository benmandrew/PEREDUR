# Spectra specifications imported as PSP

These are specifications from [SpectraSynthesizer/spectra-specs](https://github.com/SpectraSynthesizer/spectra-specs), at commit aa9ddb4, converted from Spectra to PSP by `scripts/import_spectra.py`. The importer's docstring gives the subset of Spectra it reads and how each construct maps to PSP. The same run writes the FRETish forms to `../fretish-syntech/`.

`manifest.csv` has one row for each of the 183 files in these folders:

| Folder | Files | Imported |
|---|---|---|
| `SYNTECH15/unrealizable` | 17 | 3 |
| `SYNTECH17/all_realizable` | 123 | 51 |
| `SYNTECH17/all_unrealizable` | 26 | 9 |
| `SYNTECH20/unrealizable` | 3 | 0 |
| `forklift/unrealizable` | 4 | 1 |
| `cimattiAnalyzing/realizable` | 10 | 2 |

`specs/` holds the 66 that were imported: 53 realisable and 13 unrealisable. ltlsynt gave each one the verdict of the folder it came from. The other 117 were excluded, and the `reason` column says why:

| Reason | Files |
|---|---|
| ltlsynt timeout (300 s) | 85 |
| unsupported construct (pattern 17, `SINCE` 4) | 21 |
| verdict differs from Spectra | 6 |
| parse error | 4 |
| ltlsynt error (out of memory) | 1 |

A pattern entry can be weakened by repair, and a `fixed` entry cannot. `eval_candidate` marks an unrealisable import with at least two weakenable guarantee slots. All 13 unrealisable imports qualify.
