# Spectra specifications lowered to strict TLSF

This directory is the reference lowering of Spectra to TLSF under the strict GR(1) semantics, for PEREDUR's native C++ Spectra importer to be checked against. It is not a supported import path, and no experiment registers these specifications. `scripts/import_spectra.py` wrote it from [SpectraSynthesizer/spectra-specs](https://github.com/SpectraSynthesizer/spectra-specs) at commit aa9ddb4. Each file uses `SEMANTICS: Mealy,Strict`, the semantics Spectra decides, and the importer's docstring gives the full subset of Spectra it reads.

## Manifest

`manifest.csv` has one row for each of the 183 files in these folders: `SYNTECH15/unrealizable` (17), `SYNTECH17/all_realizable` (123), `SYNTECH17/all_unrealizable` (26), `SYNTECH20/unrealizable` (3), `forklift/unrealizable` (4) and `cimattiAnalyzing/realizable` (10). The `status` column says what became of each file:

- `imported` (13): ltlsynt gave the specification the verdict of its Spectra folder. Only these are in `specs/`.
- `unchecked` (162): the specification was lowered, but the strict re-check stopped before ltlsynt gave it a verdict.
- `excluded` (8): the file uses a construct the importer does not read, fails to parse, or has a verdict that differs from Spectra's. The `reason` column says which.

`tlsf_sha256` names the document each verdict was decided on, so `--reuse-verdicts` reuses a verdict only for the same document.

## Lowering

| Spectra | assumption | guarantee |
|---|---|---|
| initial constraint | INITIALLY | PRESET |
| safety constraint `G phi`, as `phi` | REQUIRE | ASSERT |
| justice constraint, as `G F phi` | ASSUME | GUARANTEE |
| pattern call, as its LTL | ASSUME | GUARANTEE |

- **Monitors.** A monitor's variable is an output. Its initial constraints go in PRESET and its safety constraints in ASSERT.
- **PREV.** `PREV(e)` is false at time 0. A constraint holding PREV is shifted one step: `G phi` becomes `phi@0`, in INITIALLY or PRESET, and `phi@1`, in REQUIRE or ASSERT, where `phi@t` reads every variable t steps on. An assumption drops its step-0 instance when that instance reads a system variable. A safety assumption whose shifted form would read a system variable after the current step is not shifted, since a system move that broke it would then release the ASSERT entries that govern that move. Each `PREV(e)` in it reads a fresh input `p_prev<k>`, defined by INITIALLY `!p` and REQUIRE `X p <-> e`, and its step-0 instance that reads a system variable is exempt through the input for `PREV(true)`.
- **respondsTo.** The local pattern `respondsTo(trigger, response)` that SYNTECH15 and forklift files declare is recognised by its body, up to renaming, and read as `G(trigger -> F response)`, the library's `pRespondsToS`.
- **Past operators.** Each `a SINCE b` gets a fresh input `p_since<k>`, defined by INITIALLY `!p` and REQUIRE `X p <-> (b | (a & p))`, and the operator reads as `b | (a & p)`. `ONCE b` is `true SINCE b`, `HISTORICALLY a` is `!ONCE !a`, and `a TRIGGERED b` is `!(!a SINCE !b)`. An operand may not hold `next` or `PREV`.
