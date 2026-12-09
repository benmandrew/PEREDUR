# Spectra specifications imported as TLSF

These are specifications from [SpectraSynthesizer/spectra-specs](https://github.com/SpectraSynthesizer/spectra-specs), at commit aa9ddb4, converted from Spectra to TLSF by `scripts/import_spectra.py`. Each file uses `SEMANTICS: Mealy,Strict`, the strict GR(1) semantics that Spectra decides. The importer's docstring gives the subset of Spectra it reads and the TLSF section each construct goes in.

`manifest.csv` has one row for each of the 183 files in these folders: `SYNTECH15/unrealizable` (17), `SYNTECH17/all_realizable` (123), `SYNTECH17/all_unrealizable` (26), `SYNTECH20/unrealizable` (3), `forklift/unrealizable` (4) and `cimattiAnalyzing/realizable` (10).

The `status` column says what became of each file:

- `imported`: ltlsynt gave the specification the verdict of the folder it came from. Only these are in `specs/`.
- `unchecked`: the specification was lowered, but has no strict verdict yet.
- `excluded`: the file uses a construct the importer does not read, fails to parse, or has a verdict that differs from Spectra's or none (an ltlsynt timeout or error). The `reason` column says which.

`tlsf_sha256` names the document each verdict was decided on, so `--reuse-verdicts` reuses a verdict only for the same document.
