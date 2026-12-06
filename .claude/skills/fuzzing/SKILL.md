---
name: fuzzing
description: Build and run PEREDUR's libFuzzer targets (ltl_equivalence, implication, parser, formula, counting, operators, symgame) and the fretish_sweep, and triage a crash. Use when fuzzing the FRETISH lowering, the implication rules, the input parsers, the formula layer and cache keys, model counting, the variation operators or the symbolic realizability backend, or when replaying a libFuzzer repro.
---

# Fuzzing

Seven libFuzzer targets and one exhaustive sweep live in `fuzz/`. "Fuzzing" in `docs/dev/testing.md` says what each one checks and why, and how their input sizes were chosen.

| Target | Binary | Oracle |
|---|---|---|
| `fuzz_ltl_equivalence` | `ltl_equivalence_fuzzer` | FRET formaliser + `ltlfilt` |
| `fuzz_implication` | `implication_fuzzer` | `ltlfilt` |
| `fuzz_parser` | `parser_fuzzer` | round trip through the writers |
| `fuzz_formula` | `formula_fuzzer` | truth tables, `ltlfilt` on one temporal case in eight |
| `fuzz_counting` | `counting_fuzzer` | truth tables, LTLf word enumeration, ganak |
| `fuzz_operators` | `operators_fuzzer` | `ltlfilt` and the operators' documented contracts |
| `fuzz_symgame` | `symgame_fuzzer` | Spot's `ltl_to_game` / `solve_game` |

`fretish_sweep` is no fuzzer. It checks all 188,928 structural cases of the FRETISH lowering against FRET and ends, which took 1 min 54 s on 12 av2 cores.

## Build

Use the `fuzz` preset. It compiles the whole project with clang, ASan, UBSan and `-fsanitize=fuzzer-no-link`, so libFuzzer gets coverage from PEREDUR's own code. The `nix develop` shell provides the clang.

```sh
cmake --preset fuzz && nice cmake --build build-fuzz -j 8
```

The binaries land in `build-fuzz/fuzz/`. The older `cmake --preset debug -DPEREDUR_FUZZ=ON` build still works, but it gets no coverage from the library, so prefer the preset.

## Run

For anything longer than a quick check, use `scripts/fuzz.py`. It runs the sweep sharded over every core, then one long-lived worker per core on each target's shared corpus, and, when a worker crashes on a keyed check, skips that key for the rest of the run.

```sh
nice scripts/fuzz.py run --out ~/fuzz-run --seconds 3600 [--cores N] [--only parser,formula] [--no-sweep]
scripts/fuzz.py report --out ~/fuzz-run
```

`--until 2026-12-07T09:00` replaces `--seconds` to stop at a local time. A second run on the same `--out` resumes the corpus. Crash inputs land in `<out>/crashes/<target>/`.

To run one target or one sweep shard by hand, start from a scratch directory, since libFuzzer writes `crash-<hash>` files to the working directory. Run under `nice` on a shared machine.

```sh
nice ./build-fuzz/fuzz/implication_fuzzer -max_total_time=600 corpus/
nice ./build-fuzz/fuzz/parser_fuzzer -max_len=65536 -dict=fuzz/dict/parser.dict -max_total_time=600 corpus/
nice ./build-fuzz/fuzz/fretish_sweep 0 4     # shard 0 of 4
```

Give `parser_fuzzer` a large `-max_len`. The default 4096 bytes caps a formula at about 2,000 levels of nesting, and the stack overflows of #276 needed 105,000.

## Skip variable

`PEREDUR_FUZZ_SKIP` is a comma-separated list of check keys, and every target reads it. A check reports through `fuzz::fail(key, report)` in `fuzz/fuzz_check.hpp`, which prints `fuzz check failed: <key>` on its own line ahead of the report and aborts. With the key in the list, `fail` throws `fuzz::Skipped` and the input is dropped. Formula keys are the check names, the first argument of `violation()`. Implication and operators key a refuted claim by the claim's name, with `-undecided` appended when Spot could not decide.

`fuzz.py run` adds the key of each crashed check to that target's list, records the crash in `<out>/crashes.jsonl` and keeps the lists in `<out>/skips.json`. `--reset-skips` clears them. `KNOWN_DEFECTS` in the script lists the keys skipped from the start, empty while no defect is open; remove an entry when its defect is fixed. A crash inside the library has no key and cannot be skipped. A skipped check stays off for the rest of the run, so a second bug that fails the same check stays hidden until the key is cleared.

`PEREDUR_FUZZ_SPOT_SERVER=0` makes the targets exec Spot instead of using the fork server.

## After a crash

Replay the input with `build-fuzz/fuzz/<target>_fuzzer <file>`. Every case draws its sizes from its own bytes, so the input reproduces alone. Stderr names the check that failed and prints the case.

- `fretish_sweep`: a failing shard aborts with the case printed in `logs/sweep-<i>.log`. Fix it as for `ltl_equivalence_fuzzer`.
- `ltl_equivalence_fuzzer`: a mismatch is a bug in `requirement_to_ltl()` or in the fuzzer's folding of FRET's output. Pin the case in `test/scope_tests.cpp`.
- `implication_fuzzer`: an "unsound implication rule" names the rule and the two sides. Fix `timing_implies`, `scope_implies`, `requirement_implies` or the PSP tables (which come from `scripts/psp_field_orders.py`, so regenerate them), and pin the pair in the suite that owns the rule.
- `parser_fuzzer`: an assertion or sanitiser report inside a parser is a missing validation; a round-trip failure is a writer bug. Pin the input in the parser's own suite.
- `formula_fuzzer`: the violation names the check from the header comment of `fuzz/formula_fuzzer.cpp`. A `canonical_complete` or `renamed_invariant` failure costs cache hits only; any other is an unsound rewrite or key.
- `counting_fuzzer`: pin the case in the counting suite.
- `operators_fuzzer`: "operator contract broken" names the contract and prints the parents and the offspring. A crash with no such line is an assertion inside an operator or a rule it calls. Fix the operator, not the harness, unless the contract is not one the operator documents.
- `symgame_fuzzer`: see "Symbolic realizability backend" in `docs/dev/performance.md`.

A repro outlives the corpus only as a unit test, so always pin it.
