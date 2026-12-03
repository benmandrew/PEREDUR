# SYNTECH17 imported as PSP

These are the SYNTECH17 specifications from [SpectraSynthesizer/spectra-specs](https://github.com/SpectraSynthesizer/spectra-specs), at commit aa9ddb4, converted from Spectra to PSP by `scripts/import_spectra.py`. The importer's docstring gives the subset of Spectra it reads and how each construct maps to PSP.

`manifest.csv` has one row for each of the 149 files in `SYNTECH17/all_realizable` and `SYNTECH17/all_unrealizable`. `specs/` holds the 60 that were imported: 51 realisable and 9 unrealisable. ltlsynt gave each one the verdict of the folder it came from. The other 89 were excluded, and the `reason` column says why:

| Reason | Files |
|---|---|
| ltlsynt timeout | 78 |
| verdict differs from Spectra | 6 |
| unsupported construct | 4 |
| parse error | 1 |

A pattern entry can be weakened by repair, and a `fixed` entry cannot. `eval_candidate` marks an unrealisable import with at least two weakenable guarantee slots. All 9 unrealisable imports qualify, and `scripts/run_experiments.py` registers them as `PSP_SYNTECH_SPECS`. None has an ideal under `fixes/`.
