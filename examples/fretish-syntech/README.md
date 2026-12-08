# Spectra specifications imported as FRETish

These are the FRETish forms of the 66 Spectra specifications in `../psp-syntech/specs/`, written by the same run of `scripts/import_spectra.py`. Each `specs/<name>/spec.json` has the same atoms and the same LTL as `<name>.psp`. The importer's docstring says how each PSP entry maps to a FRETish requirement.

The globally and after-until shapes have an exact FRETish sentence and stay weakenable. Every other entry, including the between-existence pattern, which has no FRETish scope, becomes a `fixed` raw-LTL requirement that repair never weakens. The `fretish_*` columns of `../psp-syntech/manifest.csv` count the weakenable slots left in FRETish. All 13 unrealisable imports have at least two weakenable guarantee slots (`fretish_eval_candidate`).
