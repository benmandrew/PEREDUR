---
name: fuzzing
description: Build and run PEREDUR's libFuzzer targets (ltl_equivalence, implication, parser, operators, symgame) and triage a crash. Use when fuzzing the FRETISH lowering, the implication rules, the input parsers, the variation operators or the symbolic realizability backend, or when replaying a libFuzzer repro.
---

# Fuzzing

Five targets live in `fuzz/`. "Fuzzing" in `docs/dev/testing.md` says what each one checks and why.

| Target | Binary | Speed | Oracle |
|---|---|---|---|
| `fuzz_ltl_equivalence` | `ltl_equivalence_fuzzer` | ~70 exec/s | FRET formaliser + `ltlfilt` |
| `fuzz_implication` | `implication_fuzzer` | ~70 exec/s | `ltlfilt` |
| `fuzz_parser` | `parser_fuzzer` | ~9,900 exec/s | round trip through the writers |
| `fuzz_counting` | `counting_fuzzer` | ~250 exec/s | truth tables, word enumeration, ganak |
| `fuzz_operators` | `operators_fuzzer` | ~400 exec/s | `ltlfilt` and the operators' documented contracts |
| `fuzz_symgame` | `symgame_fuzzer` | ~90 exec/s | Spot's `ltl_to_game` / `solve_game` |

## Build

The targets need a `clang++` with libFuzzer on `PATH`; the `nix develop` shell provides one. `fuzz/CMakeLists.txt` builds each with a raw `clang++` call. The first three link the `peredur_core`, `peredur_fitness` and `peredur_formaliser` libraries the active preset built, which are GCC-built on Linux; mixing them with the clang object works. `symgame_fuzzer` compiles `tools/symgame/symgame.cpp` in with coverage and links Spot uninstrumented.

```sh
cmake --preset debug -DPEREDUR_FUZZ=ON
nice cmake --build build -j 8 --target fuzz_ltl_equivalence fuzz_implication fuzz_parser fuzz_operators fuzz_symgame
```

`PEREDUR_FUZZ=ON` adds the five targets to `all`, so turn it off again (`cmake --preset debug -DPEREDUR_FUZZ=OFF`) when you are done, or every incremental build relinks them.

## Run

Run from a scratch directory: libFuzzer writes `crash-<hash>` files to the working directory. Run under `nice` on a shared machine.

```sh
nice ./build/fuzz/implication_fuzzer -max_total_time=600 corpus/
nice ./build/fuzz/parser_fuzzer -max_len=65536 -max_total_time=600 corpus/
./build/fuzz/implication_fuzzer crash-<hash>      # replay a repro
```

Give `parser_fuzzer` a large `-max_len`. The default 4096 bytes caps a formula at about 2,000 levels of nesting, and the stack overflows of #276 needed 105,000.

## After a crash

Replay the `crash-<hash>` file; stderr names the check that failed and prints the case.

- `ltl_equivalence_fuzzer`: a mismatch is a bug in `requirement_to_ltl()` or in the fuzzer's folding of FRET's output. Pin the case in `test/scope_tests.cpp`.
- `implication_fuzzer`: an "unsound implication rule" names the rule and the two sides. Fix `timing_implies`, `scope_implies`, `requirement_implies` or the PSP tables (which come from `scripts/psp_field_orders.py`, so regenerate them), and pin the pair in the suite that owns the rule.
- `parser_fuzzer`: an assertion or sanitizer report inside a parser is a missing validation; a round-trip failure is a writer bug. Pin the input in the parser's own suite.
- `operators_fuzzer`: "operator contract broken" names the contract and prints the parents and the offspring. A crash with no such line is an assertion inside an operator or a rule it calls. Fix the operator, not the harness, unless the contract is not one the operator documents. Set `PEREDUR_FUZZ_SKIP` to a check's key (`tlsf-initial`, `zero-tick`, `psp-min-duration`, `slot-merge`) to fuzz past a known failure.
- `symgame_fuzzer`: see "Symbolic realizability backend" in `docs/dev/performance.md`.

A repro outlives the corpus only as a unit test, so always pin it.
