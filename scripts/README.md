# Experiment Scripts

Scripts for running, scoring and analysing campaigns, and the helpers that CI, the Docker image and the proofs use. Analysis that a campaign phase runs, or that more than one campaign reads, is kept here. An analysis written for one campaign alone is kept in that campaign's `experiments/<campaign>/scripts/`.

## What is in here

The sections below cover the harness in depth. This table is the index, so that a script with no section is still findable and its absence from one is not read as disuse.

| Script | Role |
|---|---|
| `campaign.py` | The operating surface for a campaign: `stage`, `enqueue`, `tick`, `status`, `queue`, `collect`. Everything that acts on a campaign goes through it. See `docs/dev/campaigns.md` for the state each verb leaves behind. |
| `archive_campaign.py` | Backs up a live campaign's raw outputs into dated, hard-linked snapshots with `SHA256SUMS` (`backup`), and closes a finished one (`close`): vendors the scripts that ran it at the commit its rows name and writes `PROVENANCE.json`. `close --check` re-verifies an archive. See "Backing up and closing an archive" below. |
| `run_experiments.py` | Runs one phase of a sweep on one host and appends rows to the results CSV. Vendored into every campaign archive. |
| `score_campaign.py` | The runner's scoring twin: one `score_curves.py --maximality` per run directory over one host's seeds, under a pinned worker pool, with a manifest of the budgets and binaries. What a `kind = "score"` phase runs. |
| `score_curves.py` | Scores one finished run's accumulated repairs as curves over time (solutions, ideal, maximal and maximal-ideal, plus time to first repair). `score_campaign.py` runs it once per run directory. |
| `climb_free.py` | Rebuilds the run a run with `[filters] climb_output` on would have been with the climb off: its output from `accumulated/maximal-preclimb.tsv`, its index without the climb's rows, and its wall time and `ltlsynt` execs from `run.json` (schema 88 and later), so `score_curves.py` reads the climb-free curves. `--against` compares the rebuild with a real climb-free run. |
| `compare_pairs.py` | Runs `compare` once per row of a planned pair list, under a memory and wall cap. What a `kind = "compare"` phase runs. |
| `pool_members.py` | Pools each subject's repairs over its seeds and arms into distinct nodes. Run locally after `collect`, or on a host by a `kind = "pool"` phase. |
| `fingerprint_members.py` | Fingerprints pooled nodes on drawn lasso words and plans the pairs a compare phase decides. What a `kind = "fingerprint"` phase runs. |
| `draw_black.py` | Draws lasso words that satisfy random repairs through `black`. `fingerprint_members.py` calls it. |
| `fpdraw.cpp` | Source of the `fpdraw` tool that `fingerprint_members.py` calls to write and evaluate words. It is outside the default build: `cmake --build build-release --target fpdraw`. |
| `catalogue.py` | Checks and renders `experiments/catalogue.toml`, which records what each result set under `experiments/` is: the paper it serves, the question, whether it is cited or superseded, and where it lives. `check` fails on an uncatalogued entry; `render` writes `experiments/CATALOGUE.md`. |
| `pooled_design.py` | Reads the TOML design of a pooled pass (arms, seeds, contrasts) that `pool_members.py`, `fingerprint_members.py` and `pooled_reduce.py` share. |
| `pooled_reduce.py` | Reduces a pooled pass's collected fingerprints and verdicts to strength and ball-radii tables, with Holm-corrected signed-rank tests. Run locally, or on a host by a `kind = "reduce"` phase. |
| `joint_measures.py` | Computes accepted-trace share and joint-front reach from the same inputs as `pooled_reduce.py`, with signed-rank tests and Hodges–Lehmann shifts, and with `--half-control` each arm's odd-against-even seed-half reach control. Run locally, or on a host by a `kind = "reduce"` phase with `joint = true`. |
| `gen_configs.py` | Writes the config tree a sweep runs over. Vendored likewise. |
| `merge_experiments.py` | Joins per-host CSVs on `KEY_FIELDS`, keeping one row per key. Vendored likewise. |
| `common.py` | Helpers several scripts share: `write_manifest`, `git_field`, `load_nodes` and `lean_output`. A script vendored into a campaign archive takes it along. |
| `check_config_schema.py` | Lint, wired into CI and the pre-commit hook. Holds `gen_configs.DEFAULTS` against the defaults in the generated `example-config.toml`. |
| `check_solver_entry.py` | Lint and the `solver_entry` test. Fails when a source file applies a solver setting or builds a `RealizabilityChecker` outside the shared layer (`start_solvers` in `src/driver_support.hpp`). |
| `fuzz.py` | Runs `fretish_sweep` and then every libFuzzer target of the `fuzz` preset's build to a deadline on one host, sharing the cores by weight, and reports the crash inputs. Not a campaign; "Fuzzing" in `docs/dev/testing.md` says how to run it on a lab host. |
| `coverage_badge.py` | Measures coverage and writes `docs/coverage.svg`. `--check` fails on drift; CI rewrites and commits the badge when it does. |
| `check_blob_size.sh` | Rejects a blob over 500 KiB, on staged files from the pre-commit hook and over a pull request's range in CI. |
| `check_lean_lowering.py` | Checks that the Lean model of the lowering in `proofs/` agrees with the C++ `ltl` driver, formula by formula, through SPOT. |
| `check_lean_psp_lowering.py` | Checks that the Lean model of the PSP lowering in `proofs/Psp/` agrees with the C++ `ltl` driver on `.psp` files, through SPOT. |
| `check_lean_psp_orders.py` | Checks the Lean PSP pattern order, scope order and polarities against the C++ tables and the SPOT measurements in `docs/dev/psp-orders.json`. |
| `check_lean_scope_order.py` | Checks the Lean `scopeImplies` table against the C++ `scope_implies`, cell by cell. |
| `check_lean_timing_order.py` | Checks the Lean `timingImplies` table against the C++ `timing_implies`, cell by cell. |
| `lean_rule_diagrams.py` | Checks that each Lean timing table in `proofs/Fretish/Rules.lean` is a preorder on a grid of tick counts 0 to 4, and prints its covering pairs, the edges the paper's timing figure draws. |
| `field_orders.py` | Measures the FRETISH timing, scope and condition-type orders and field polarities from the engine's lowering and Spot. |
| `psp_field_orders.py` | Measures the PSP pattern and scope orders, the polarities of P, S, Q and R, the joint steps and the count chains from the body-and-wrapper lowering and Spot, checks it against the Dwyer table, and writes `docs/dev/psp-orders.json`. `docs/dev/psp.md` gives the results. |
| `psp_chain_duration.py` | Research tool: lowers the PSP chain and duration patterns that the front end leaves out, checks them against the Dwyer and wikidot rows, and measures their orders against the current patterns with Spot. It writes nothing that a test reads; `docs/research/psp-chain-duration.md` gives the results. |
| `docker_build.sh` | Builds the PEREDUR Docker image, stamped with the commit and whether the tree is dirty. |
| `docker_smoke.sh` | Runs a built image through one short call per tool it carries. CI's Docker job runs it. |
| `build_vm_image.sh` | Builds a VirtualBox appliance (`.ova`) from a PEREDUR Docker image. |
| `prune_third_party.sh` | Deletes what nothing reads from an installed third-party tree, before CI caches it. |
| `import_fret.py` | Converts FRET project exports into a FRETISH `spec.json` for `examples/`. Its docstring lists every conversion rule, and its stderr summary names each requirement a lossy rule touched. Comparisons over several variables or arithmetic need z3's Python bindings, which `nix develop` provides. |
| `write_tlsf.py` | Writes a FRETISH `spec.json` or a PSP `.psp` as basic TLSF, so that a native FRETISH or PSP specification can join the TLSF pool. It reads each requirement's lowering from the build's `ltl` and writes it as one `ASSUME` or `GUARANTEE` item, in source order, under Mealy semantics (a requirement equal to an earlier one is dropped, as the loader drops it), so the file lowers to the source's `(A1 & ... & An) -> (G1 & ... & Gm)`. A `fixed` entry is an item like any other, and nothing goes under `ASSERT`. Atom names that `ltlsynt` or SPOT would misread (an uppercase input, an operator, a name such as `Fail`) are renamed, and the map is a comment at the head of the file. `--beside` writes `tlsf/spec.tlsf` in each subject's directory, out of the way of `lint-ideals`, which would read the FRETISH ideals in `fixes/` against a `spec.tlsf` beside `spec.json`. `--check` asks whether each written file's lowering is the source's (Spot's normal form, then `ltlfilt --equivalent-to`) and whether `realize` gives both the same verdict; it solves, so run it on a lab host. The FRET case studies' files and their check are in `examples/README.md`. |
| `seed_corpus.py` | Writes the TLSF, PSP or Spectra seeded corpus (`--lang tlsf`, `--lang psp` or `--lang spectra`) in `--out`, by default `examples/<lang>-seeded/`, as the FRETISH sideways corpus was written: runs `sample-mutants --<lang>-seeded --edit-sizes 2,3,4` on each base in `--bases` (by default `examples/tlsf-seeded/bases.tsv`; required for PSP and Spectra, which have no tracked corpus) with 2 to 20 live guarantee-side conjuncts for TLSF, 3 to 20 live guarantees for PSP and 2 to 20 `gar` constraints for Spectra (`--min-guarantees` overrides the minimum), `--per-base` candidates each (TLSF 15, PSP 75, Spectra 15), and keeps the candidates that pass the filters in its docstring. With `--lang spectra --assumptions-only` every fault edits an assumption (`sample-mutants --assumptions-only`), a base without an `asm` is skipped, and the defaults are `--seed` 20261211 rather than 20261210, so the assumption stratum draws independently, and `--out examples/spectra-assumption-seeded` and `--work build-spectra-assumption-seeded`, so it never overwrites the guarantee corpus. A Spectra subject's imports are rewritten to name, from its own directory, the files its base imports, both when it is written and when `--merge` copies it. `--only` seeds a subset of the bases, so two hosts can split the work, and `--merge DIR...` joins their outputs into `--out`. With `--probe CSV...`, the `probe_seeded.py` results over every kept subject, the merge also selects: subjects whose p1 or p2 reaches `--max-reversion` (0.01) become trivial, the headline subjects are capped at `--cap` (40) per cluster and drawn with clusters taking turns up to `--target` (120), `--trivial` (10) trivial subjects join as controls, and the tracked form is written. `--unfinished FILE` names subjects whose probe was stopped. `--jobs` tool runs go at once, each pinned to one CPU, and `ltlfilt` comes from the build's Spot. Run it on a host built for solving. |
| `arm_configs.py` | Writes a campaign's configs from its declared arms (`experiments/<name>/arms.toml`) with every key the binary reads stated, checks that the tracked `configs/` matches the declaration (`check`, the campaign's `configs` line; `--final` also refuses a registry with candidates), and holds each run's `run.json` to its arm (`verify`). "Declared arms" in `docs/dev/campaigns.md`. |
| `build_registry.py` | Writes the corpus registry, `examples/registry/<language>.csv`: one row per specification and language, from every source the evaluation lists (`examples/syntcomp26/release.csv`, the translation corpora with a `checks.csv`, the `import_spectra.py` manifests, the seeded corpora, and the AuRUS, FRET and project examples), with its id, cluster, tag, verdict, translation check and role (`subject`, `candidate`, `reach`, `seeded-base`, `seeded-mutant` or `excluded`, with the reason). Roles follow from the data, never from choice by hand; its docstring gives the rules. An unrealisable entry is a `candidate` until `examples/registry-probe.csv` (written by `registry_probe.py`, with `path`, `verdict`, `base_seconds`, `full_seconds` and `guarantee_slots`) times it, and then becomes a `subject` or `reach`. Rerun it whenever a corpus changes; `--check` exits 1 if a file is stale, and `test_build_registry.py` fails while one is. `run_experiments.py --registry` reads it. |
| `import_tlsf_bases.py` | Lowers SYNTCOMP TLSF instances with `syfco`, keeps the small realisable ones as bases of the TLSF seeded corpus, and prints their `bases.tsv` lines. With `--release CSV` it lowers and solves nothing: it reads a release table that is already decided (`examples/syntcomp26/release.csv` for SYNTCOMP 2026 v2) and prints a line for each file tagged realizable, found REALIZABLE within `--max-seconds` and with `--min-live` (2) to `--max-live` (20) live guarantee-side conjuncts, clustered by source directory (by stem prefix in the two TSL directories). |
| `aurus_campaign.py` | What a `kind = "aurus"` phase runs: AuRUS once per (subject, seed) over a committed list of TLSF paths (`--subjects`), into `--out`. AuRUS comes from `--aurus-root` or `$PEREDUR_AURUS_ROOT`, and its version from `COMMIT.txt` or git; it refuses to start without both, or when `--aurus-commit` disagrees. The `aurus_rewrite.py` rewrite is run only where `aurus.tsv` records it exact. Writes one row per run to `aurus_results.csv` (commit, rewrite, outcome, wall time, output directory), keeps every run's output, resumes by (subject, seed), and writes `aurus-manifest-<host>.json`. `--gato` (7200), `--jobs` (10), `--only-inputs-a`, `--spot-bin`, `--manifest`, `--dry-run`. |
| `aurus_rewrite.py` | Writes `subjects/<id>/aurus.tlsf` for each subject of a TLSF seeded corpus (`--corpus`), the input AuRUS can edit: `ASSERT φ` becomes `GUARANTEE G (φ)` and `REQUIRE ψ` becomes `ASSUME G (ψ)`. It checks each rewrite against the subject with `ltl` and `ltlfilt --equivalent-to` and writes `aurus.tsv`: the sections that hold the faults, whether AuRUS can reach them, and the verdict. A subject whose rewrite is not exact is listed, not dropped. |
| `registry_probe.py` | Writes `examples/registry-probe.csv` from the registry probe's run trees (`experiments/2026-12-journal-probe-a` and `-b`, profiles `registry-probe-a` and `-b`: the journal's `base` and `full` at seed 0 on alternate registry candidates). Each run's `harness.json` gives its time: an `exited` run its wall time, a `timeout` run the time it was killed, which `build_registry.py` reads as over the cap. A crash, a tooling error or a missing `harness.json` leaves the arm blank and is listed on stderr, so the entry stays a candidate until the run is redone. A FRETISH or PSP entry with no slot count takes its live GUARANTEE rows from the run's `original.slots.tsv`. Rows for paths the given trees do not cover are kept, and a path timed differently by two trees is refused. `--check` exits 1 when the file would change. Rerun `build_registry.py` after it. |
| `probe_seeded.py` | Estimates the trivial-reversion probability (p1, p2) of each subject of a seeded TLSF, PSP or Spectra corpus (a Spectra subject's samples are TLSF), as the FRETISH seeded corpus's probe does, and writes `probe.csv` beside the corpus a row at a time. `--config` should be the FRETISH probe's `base` arm, `sweep_O_base.toml` from the `gen_configs.py` command in `experiments/2026-11-13-seeded-corpus/PLAN.md`. `--budget` bounds each subject's wall seconds; a subject that runs out, or whose `compare` over the samples does not finish, is marked `unfinished` and becomes unprobed. `--shard K/N` splits the subjects across hosts, and `--only-selected` probes only `selected.txt`. Each of the `--jobs` subjects runs its tools pinned to one CPU. A finished subject leaves `<work>/<subject>/row.json`, which a rerun reuses. `seed_corpus.py --merge` reads its results through `--probe`. |
| `tool_runner.py` | Runs the build's tools for `seed_corpus.py` and `probe_seeded.py`: resolves the drivers in `--bin` and the Spot tools of the Spot that build compiled in (`SPOT_BIN_DIR` in its `CMakeCache.txt`, or `$PEREDUR_SPOT_BIN_DIR`), never PATH; pins each job to one CPU with `taskset` and refuses more jobs than usable CPUs; and batches `compare` over a directory of candidates, `ltlfilt --satisfiable` over many formulas, and `realize` through a cache keyed by file content. A batch that fails or times out asks each item alone, so its answers match one run per item. |
| `syntcomp_fret_check.py` | Checks the FRETISH translations in `examples/syntcomp-unreal-fret/` against their TLSF sources: `lower` writes the equivalence queries (whole, lift, by-parts and drop), `solve` answers them with black and SPOT, and `report` classes each source. Solve only on a lab host. `examples/syntcomp-unreal-fret/TRANSLATING.md` is the method. |
| `syntcomp_fret_remote.sh` | Runs `syntcomp_fret_check.py solve` on a lab host, in the foreground or the background, and copies the results back. |
| `syntcomp_fret_split.py` | Splits a large queries file across lab hosts, reusing every decisive verdict and 900 s timeout already beside it. |
| `syntcomp_fret_arbiters.py` | Writes the translations of the simple, round-robin, full and prioritized arbiter instances by template. |
| `syntcomp_fret_parts.py` | Writes `parts.json` for the arbiter instances, for the by-parts check. |
| `test_syntcomp_fret.py` | Covers the `syntcomp_fret_*` scripts: the by-parts soundness rules, the report classes, and the generators against the tracked translations. |
| `test_aurus_campaign.py` | Covers `aurus_campaign.py` against a stub AuRUS checkout. |
| `test_campaign.py` | Covers `campaign.py`. No pytest; run it directly. CI's `python-tests` job runs every `test_*.py` here. |
| `test_archive_campaign.py` | Covers `archive_campaign.py` against temporary stores and a throwaway git repository, with one `host:path` source through a stub remote shell. |
| `test_catalogue.py` | Covers `catalogue.py` against temporary trees, and holds the committed catalogue valid and `CATALOGUE.md` current. |
| `test_score_campaign.py` | Covers `score_campaign.py` against a fake results tree and stub binaries. |
| `test_pooled.py` | Covers the pooled pass: `compare_pairs.py`, `fingerprint_members.py`, `pool_members.py`, `pooled_design.py` and `pooled_reduce.py`, against stub tools. |
| `test_score_curves.py` | Covers `score_curves.py`'s reading of a run directory, with `compare` and `maximal` stubbed. |
| `test_climb_free.py` | Covers `climb_free.py` against hand-written climbed and climb-free run directories. |
| `test_experiment_paths.py` | Covers the factor-path parsers and the resume-key invariants in `run_experiments.py` and `gen_configs.py`. |
| `make_core_specs.py` | Writes each unrealisable core of the large FRETISH examples as its own example. `--check` exits 1 if one is stale. |
| `test_import_fret.py` | Covers `import_fret.py` over a synthetic export, including property tests of its domain constraints. No pytest; run it directly inside `nix develop`, which provides z3's Python bindings. |
| `test_registry_probe.py` | Covers `registry_probe.py` over synthetic run trees: times from `exited` and `timeout` runs, blank arms for a crash or a missing `harness.json`, slot counts only where the registry has none, kept rows, and a conflicting time refused. |
| `test_probe_seeded.py` | Covers `probe_seeded.py` on a Spectra subject: the spec extension it detects, and, with `sample-mutants` and `compare` built (`python3 scripts/test_probe_seeded.py [BUILD]`, default `build`), that a `.spectra` input draws `.tlsf` samples and that `compare` proves a TLSF sample implies a Spectra ideal. Without the build it runs only the first. |
| `test_seed_corpus.py` | Covers `seed_corpus.py`'s Spectra pieces without a build: the comment blanking, the `gar` count, the singles (one `gar` kept, every `asm`, monitor and define kept) over a synthetic file and three vendored SYNTECH17 bases, the reading of `ltl`'s sections, the `spectra` row, and `--assumptions-only`: the `asm` count, the skip of a base without one, the flag passed to `sample-mutants`, its own seed and directories, and its refusal for another language; with `sample-mutants` built (`[BUILD]`, default `build`), that the draw never drops an assumption it has edited and labels each step by its base slot. |
| `test_tool_runner.py` | Covers `tool_runner.py` against stub tools: binary resolution refusing PATH, the `ltlfilt` batch mapping and its fallback on an unparsable line, `compare`'s report, the `realize` cache and the CPU refusal. Also checks the `ltlfilt` mapping on the Spot of `build-release` when that build exists. |
| `test_write_tlsf.py` | Covers `write_tlsf.py` over synthetic `ltl` listings: the renaming, operator-named atoms, and the sections `seed_corpus.py` reads. No pytest; run it directly. It reads the written files back through `build-release/ltl` when that is built. |
| `test_arm_configs.py` | Covers `arm_configs.py` over a synthetic campaign: the written configs, the drift `check` catches, the declaration's refusals and each mismatch `verify` reports; and holds the committed journal configs current. No pytest; run it directly. |
| `test_build_registry.py` | Covers `build_registry.py` over a synthetic examples tree, and `run_experiments.py --registry`'s selection. Holds the committed registry current. No pytest; run it directly. |

A campaign's own `experiments/<campaign>/scripts/` holds verbatim copies of the scripts that ran it, so the archive reproduces without the git history. Those copies are frozen at the commit named in the campaign's `PROVENANCE.json`; the versions here are the maintained ones, and the two are expected to diverge.

## Prerequisites

- Python 3.11+, because `check_config_schema.py` imports stdlib `tomllib` with no fallback. `campaign.py` also runs on 3.10 where the `tomli` package is installed.
- The `peredur` and `compare` binaries built in release mode (see below)

## 1. Build the project

From the repo root:

```sh
cmake --workflow --preset release
```

This produces `build-release/peredur` and `build-release/compare`, which the
runner script expects at those exact paths.

## 2. Generate experiment configs

```sh
python scripts/gen_configs.py
```

Writes one TOML file per (scheme, sweep, level) to
`experiments/configs/<scheme>/[wkoff/]log/`. Safe to re-run — existing files
are overwritten, and regenerating reproduces them byte-for-byte.

The whole grid is generated once per selection scheme, so `selection_scheme` is
a factor of the design rather than a constant. The scheme lives in the
directory because `run_experiments.py` parses (sweep, level) out of the
filename and reads the scheme back off the parent directory.

Every generated config pins `selection_scheme` explicitly, so a change of the
`config.hpp` default cannot move an archived grid onto another scheme. The
schemes offered are `nsga2-apportion` and `weighted`; `nsga2-truncate` is no
longer generated because the binary is retiring it. Check with
`grep -rc selection_scheme experiments/configs/` if a run's results look
unexpectedly poor.

Sweeps generated, each holding every other parameter at its default:

| Sweep | Parameter varied | Levels |
|---|---|---|
| A | Generations | 5, 10, 15, 20, 30, 40, 60, 80 — `population_size=200` |
| B | Population size | 50, 75, 100, 150, 200, 300, 500, 750, 1000, 1500 — `generations=10` |
| C | Fitness weight presets | default, syntactic-heavy, semantic-heavy, status-only |
| R | `elitism_rate` | 0.0, 0.1 |

These are the sweeps a kept profile reads. A sweep no profile reads is removed
rather than kept for a later campaign; an archived campaign regenerates its
own grid from the `gen_configs.py` vendored beside it.

`--weakening off` nests configs under `<scheme>/wkoff/` and writes no key, the
weakening screen having been removed. It is the only value the flag accepts.
The directory stays because `weakening` is one of `KEY_FIELDS`, and a flat
config is attributed to the legacy `wkon`, so a new campaign should pass
`--weakening off` to keep its rows from reading as the screen being on.

Every config runs `model_counting.metric = "logarithmic"` and sits under a
`log/` directory, because `metric` is a `KEY_FIELDS` column read back off the
path and a config without the directory is attributed to the legacy `direct`.
No repair-mode directory or `[tlsf] repair_mode` key is written: monolithic
repair is the only mode left, and a config without the directory reads as
`mono`. The `--metric` and `--repair` flags that crossed these factors went
with the values the binary is retiring.

`--weights SYNTACTIC SEMANTIC STATUS` moves the baseline aggregate-fitness
weights for one campaign. They are the one part of `DEFAULTS` deliberately not
the binary's — 0.33 each against `config.hpp`'s 0.1 / 0.2 / 0.7, pinned so every
archived grid states the same triple — and the flag changes the baseline without
touching that pin, so a run that omits it is byte-identical to what it always
was. Sweep `C` still overrides them per level, exactly as `A` and `B` override
`--generations` and `--population-size`. The weights reach the `weighted`
selection scheme alone: under either NSGA-II scheme, ranking, elitism and the
output gate all read the per-objective vector, and the scalar decides only the
order repairs are written in and the reported `best_fitness`.

## 3. Run the experiments

```sh
python scripts/run_experiments.py --profile fretish-order            # one profile
python scripts/run_experiments.py --profile fretish-order --jobs 4   # four runs at a time
```

Runs the selected combinations of (sweep, level, spec, seed) and appends
results to the profile's results CSV. Runs are skipped automatically if they
already appear in the CSV, so the script is safe to interrupt and resume.
`--profile` is required; there is no default campaign. A campaign runs it
through `campaign.py`, which passes the profile its declaration names.

### Profiles

A profile names one (schemes, sweeps, levels, specs, seeds) selection, the
per-spec wall-clock caps, and the CSV it writes. `PROFILES` in
`run_experiments.py` is the only list; `merge_experiments.py` and `campaign.py`
read it from there.

| Profile | Schemes | Sweeps / levels | Specs | Seeds | Results CSV |
|---|---|---|---|---|---|
| `aurus-h2h` | nsga2-apportion, `log` metric | C/default | `H2H_TLSF_READY` | 0–19 | `results-aurus-h2h.csv` |
| `fretish-order` | nsga2-apportion, random, `log` metric | O (random: base, only-climb) | `FRETISH_ORDER_SMALL` | 0–29 | `results-fretish-order.csv` |
| `fretish-order-large` | nsga2-apportion, random, `log` metric | O/base, O/full | `FRETISH_ORDER_LARGE` | 0–29 | `results-fretish-order-large.csv` |

The `tlsf`, `h2h-tlsf` and `arbiter-probe` profiles were retired on 2026-11-18,
since each read `nsga2-truncate` configs and the binary has rejected that
scheme since 2026-10-30. Every campaign that ran them vendors the
`run_experiments.py` that defines them.

On the lab machines, declare the campaign in `campaign.toml` and let
`campaign.py` give each host its seed range (section 4). The seed count is a
ceiling, not a commitment: ordering is seed-major, so a machine killed at its
deadline leaves a balanced design at whatever seed depth it reached, and
disjoint seed ranges merge to one balanced dataset whether or not either
finishes.

The TLSF profile `aurus-h2h` runs at `--jobs 1`, unlike the FRETISH profiles, for two
reasons. First, `ltlsynt` turns multi-gigabyte resident on these specs, and
nothing caps its concurrency except the PEREDUR process's `runtime.parallel`, so
one process per machine keeps that the machine-wide limit — on the 128 GB
av2/av3 grid, 32 cores × ~2.7 GB peaks near 86 GB, and a smaller-RAM box should
lower `runtime.parallel`. (`runtime.max_concurrent_realizability` and
`--max-realizability`, which capped it separately, were removed on 2026-09-11.)
Second, `ltlsynt` has
no internal timeout and the genetic search occasionally generates a synthesis
query that runs for minutes; the campaign sets `runtime.ltlsynt_timeout_ms`
(500 ms — call durations are sharply bimodal, 95% finishing under 50 ms with an
almost-empty 0.5-1 s band) so such a query is killed and reported as undecided
rather than stalling the run: it admits no repair, and the well-separation
check at the output gate refuses its candidate — the count of these appears as `(N timeouts)` in
each run's `ltlsynt` timing row. `compare` decides implies-ideal on TLSF the
same way it does on FRETISH, via the whole-formula implication check, so a
TLSF results CSV carries the same columns.

`--sweeps`, `--specs`, and `--seeds` narrow a profile without defining a new
one: `--specs` and `--seeds` replace the profile's set (so `--specs fsm` runs
that spec alone), and `--sweeps` selects which sweeps run (so `--sweeps O`
runs the O levels).

### Parallel runs (`--jobs`)

`--jobs N` runs N experiments concurrently (every profile defaults to 1). The
`peredur` binary parallelises internally with a thread
pool sized to the machine's core count by default, so when jobs > 1 the
runner caps each run's pool: it writes a derived config
(`<output-dir>/config.toml` — the level's TOML with
`parallel = max(1, cores // jobs)` under `[runtime]`) and passes that to
`peredur`. With jobs = 1 the original config file is used unchanged.

`cores` is the number of CPUs the runner may run on (`os.sched_getaffinity`), not the host's count, so a runner under `taskset -c 0-15` with `--jobs 2` gives each run `parallel = 8`. `os.cpu_count()` is the fallback where the platform has no affinity call.

### Baseline aliasing

Every sweep holds the other parameters at their defaults, so a sweep's default
level can be byte-identical to another sweep's. A profile's `baseline_aliases`
names such pairs: the retired `tlsf` profile mapped `B/pop200` onto the
`A/gen10` baseline (generations 10, population 200), and no current profile
names one. The runner executes the canonical
`A/gen10` run once per (scheme, spec, seed) and emits one CSV row per
requested alias — the rows differ only in `sweep`/`level_name`/`level_value`.
Identity is verified byte-for-byte before aliasing; if the files ever diverge
the runner warns and runs them separately. `--dry-run` tags aliased rows with
`(alias of A/gen10)`.

Aliasing never crosses schemes: one scheme's `B/pop200` aliases onto the same
scheme's `A/gen10`, never onto another's. The byte-identity check enforces
that on its own, since the two configs differ on `selection_scheme`.

### The `n_dropped` column

`peredur` drops an individual whose fitness scoring throws — in practice an
external tool failing on one evolved formula — rather than aborting the whole
run, up to `max_scoring_failure_rate` (5%) of a generation. It prints a scoring
report naming the count and reasons, and stays silent when nothing was dropped.

The runner parses that count into `n_dropped`. A run with drops evolved a
thinner population than it asked for, so without the column it is
indistinguishable from a clean one — which is the mistake the report exists to
prevent. Filter on `n_dropped == 0` for a strictly clean dataset.

### The `timed_out` column

Each row records `timed_out` (0/1) so the analysis can distinguish
timeout-censored runs from genuine failures to find a repair. When appending
to a CSV written before this column existed, the runner keeps the file's
original header and drops the column, so legacy files stay consistent.

### The `commit` and `dirty` columns

Each row records the git commit the `peredur` binary was built from, read once
at startup from `peredur --version` — not from the working tree. The two
diverge every time a fix lands without a rebuild, and the binary is what
produced the numbers. The column holds the abbreviated hash; the manifest below
keeps the full one. `dirty` is 1 when that binary was built from a modified
tracked tree, which means its commit does not identify the code that ran.

`commit` is deliberately absent from the resume key and from
`merge_experiments.py`'s `KEY_FIELDS`. Two rows differing only in the binary
that produced them are the same design cell, and keying on the commit would
make every archived row miss on resume and re-run campaigns that are already
finished. Rows written before the column existed read back as `unknown`, the
same way `selection` and `metric` fall back to their legacy defaults.

### The launch manifest and the staleness check

Alongside the results CSV each launch writes
`<stem>-manifest-<host>.json`: branch, `git describe`, the working tree's HEAD,
the commit and dirty state of both binaries with their paths, and the sweep the
launch asked for (schemes, factors, sweeps, levels, specs, seeds, jobs,
directories). One per host, because av2 and av3 run the same campaign into one
merged CSV and a shared name would have them overwrite each other.

Beside the manifest it writes `<stem>-plan-<host>.csv`, one row per result row
the launch planned, done ones included, under the CSV's own key columns
(`sweep`, `level_name`, the four factors, `spec`, `seed`). A run the harness
killed leaves no row in the results CSV; the plan is what shows it missing.
`archive_campaign.py close --plan` reads it, with no configs tree needed.

Each run's directory gets `harness.json`: how the harness saw the run end
(`exited`, `timeout`, `tooling-error` or `crash`, with the exit code), the
host, the wall time and the cap. A crash writes no results row and a capped
run no `run.json`, so this is the run directory's only record of either.

Before any run starts, the runner compares the binaries' embedded commits
against the working tree's HEAD and refuses to launch when they differ, when a
binary was built dirty, or when a binary is too old to answer `--version` at
all. A campaign run against a binary that predates a fix produces numbers that
look valid and are not, and the PROVENANCE.json files under `experiments/`
record how little of that is recoverable afterwards. `--allow-stale-binary`
downgrades the refusal to a warning for the cases where the mismatch is
deliberate.

### Useful flags

```sh
# Preview what would run without executing anything
python scripts/run_experiments.py --profile fretish-order --dry-run

# Run only specific sweeps
python scripts/run_experiments.py --profile fretish-order --sweeps O

# Run only specific specs
python scripts/run_experiments.py --profile fretish-order --specs fsm

# Run a small set of seeds for a quick check
python scripts/run_experiments.py --profile fretish-order --seeds 0 1 2

# Re-run even if results already exist in the CSV
python scripts/run_experiments.py --profile fretish-order --no-resume

# Launch anyway when the binaries do not match the working tree's HEAD
python scripts/run_experiments.py --profile fretish-order --allow-stale-binary

# Combine flags
python scripts/run_experiments.py --profile fretish-order --sweeps O --specs fsm --seeds 0 1 2
```

Per-run outputs (repair JSON files) land in `experiments/results/<run-id>/`.

## 4. Campaign status and collection

`campaign.py` covers a campaign's whole life on the lab machines: declaring it,
staging the hosts, launching it, polling it and bringing its results home.
The lab hosts come from a hosts file on the machine that drives the campaign: `$PEREDUR_HOSTS_FILE`, or `~/.config/peredur/hosts.toml` when the variable is unset. `scripts/hosts.example.toml` is a copy to start from. Each host is a table with `ssh` (the ssh-config alias, by default the table name), `root` (the absolute path of its checkout), an optional `confine`, and an optional `aurus` (its AuRUS checkout, for an aurus phase). Use the alias, never a fully qualified domain name, which falls through to password auth under `BatchMode=yes`, and a status poll cannot answer a prompt. Every `--host` is checked against the file, and `local` (this checkout) is always accepted. A missing file stops the verb with the path it looked for and an example. A lab host needs no hosts file, since `enqueue` freezes what its tick needs into the entry.

`docs/dev/campaigns.md` is the operating manual for the same tool: which verb to
reach for, what each state means, and how a campaign is closed. This section is
the command surface.

### Declaring a campaign

`experiments/<name>/campaign.toml`, tracked in git through a `.gitignore`
negation because the hosts get it by checking out the campaign's branch:

```toml
name = "2026-12-15-fretish-order"     # must equal the directory name
branch = "feat/fretish-order-eval"    # the branch every host runs from
profile = "fretish-order"             # default profile for phases that omit one
build = "cmake --build build-release"   # optional; this is the default
configs = "python3 scripts/gen_configs.py --sweeps O --out-dir experiments/configs-fretish-order"   # optional; no default
seeds = "0-199"                       # the default for every run and score phase

[[phases]]
profile = "fretish-order"
jobs = 4

[[phases]]
profile = "fretish-order-large"
seeds = "0-24"                        # this phase alone
jobs = 1
confine = { memory_max = "48G" }      # replaces the host's confine for this phase
```

The declaration names no host. `enqueue --host` splits the seeds (see the queue below).

`configs` is the `gen_configs.py` line this campaign needs. `stage` runs it on
each host after the build and before the version check, and then checks that
every profile the phases name has a configs directory holding at least one
`.toml` — that check runs whether or not the key is declared, because
`run_experiments.py` exits 1 on an empty one and a queued campaign otherwise
spends its attempts finding out.

A phase takes `profile`, `jobs`, and optionally `name`, `seeds`, `sweeps`, `specs` and
`confine`; `[[phases]]` headers mean the same as the inline array. A run or score
phase with no `seeds` takes the top-level `seeds`, and one with neither is refused. Seed ranges are
inclusive and may be comma-separated (`"0-9,20-29"`). Phases run in order and
stop at the first failure.

An `aurus` phase runs `aurus_campaign.py` over a committed subject list, split by seed like a run phase (see "AuRUS phases" in `docs/dev/campaigns.md`). It takes `subjects`, `out`, `seeds`, `only_inputs_a` (required), and optionally `name`, `gato`, `jobs`, `aurus_commit`, `spot_bin` and `confine`. The AuRUS checkout is the host's `aurus` key in the hosts file, or `$PEREDUR_AURUS_ROOT` on the host.

A host shared with other users' jobs is confined by the `confine` table in its entry of the hosts file:

```toml
[av2]
root = "/home/benandrew/projects/counter"
confine = { cpus = "0-15", memory_max = "24G" }
```

`cpus` is a `taskset -c` list (`"0-15"`, `"0-7,16-23"`; no strides) and `memory_max` a systemd size (a whole number with an optional `K`, `M`, `G`, `T`, `P` or `E` suffix, or a percentage such as `"50%"`). Either may be given alone. The tick then launches the runner as `systemd-run --user --scope -q --collect --unit peredur-<entry>-p<phase> -p MemoryMax=24G -p MemorySwapMax=0 taskset -c 0-15 python3 scripts/run_experiments.py …`, with only the parts whose key is set, so the cap covers the runner and every engine process under it with no swap. A host without the key launches exactly as before. Compare, fingerprint, pool and reduce phases are confined the same way, so a compare pass can share a host; their `compare_pairs.py`, `fingerprint_members.py`, `pool_members.py` or, for a reduce phase, its rsync, `pooled_reduce.py` and `joint_measures.py` take the runner's place in the command. Any of these phases may carry its own flat `confine` table, which replaces the host's on whichever host runs it; `confine = {}` runs that phase unconfined. A score phase refuses the key. The load refuses an unknown key and a malformed or zero value. `enqueue` freezes the host's confine into the entry.

The CPU set goes through `taskset`, not `-p AllowedCPUs=`, because the lab hosts' user systemd managers have no cpuset controller: `AllowedCPUs` is accepted and silently ignored there, and the runner still sees every CPU.

A phase's `kind` is `run`, the default, or `score`. A score phase is the
offline maximality pass over a results directory, run after the search that
wrote it, and takes keys of its own in place of `jobs`, `sweeps` and `specs`,
which it refuses by name:

```toml
[[phases]]
kind = "score"
results = "experiments/results-rematch"   # default: the profile's results directory
out = "experiments/curves-rematch"        # default: curves-<stem>, beside it
workers = 8            # scorers in flight, each pinned to `cores` cores
cores = 4              # cores per scorer, also score_curves.py --jobs
cuts = 20
maximal_timeout = 900  # seconds per maximal call, per cut
compare_timeout = 600  # seconds for the compare call
deadline_s = 4500      # score_curves.py stops adding cuts after this
wall_cap_s = 5400      # outer timeout on one scorer; default deadline_s + 900
```

Either `results` or a profile (the phase's own, or the campaign's) must be
present. Every budget defaults to `score_campaign.DEFAULTS` and is stated on
the scorer's command line whatever the declaration said, so the manifest the
host writes records the declaration's values. `hosts` narrows a score phase
as it narrows a run phase in a declaration with a hosts table, and each host
scores its own seeds alone.

A `compare` phase runs `compare` over a pair list planned in advance, through
`compare_pairs.py`. It is not seed-split: each host runs the pair file its own
`pairs` path names, so it refuses `profile`, `sweeps`, `specs` and every other
key not shown here. `{host}` in `pairs` or `out` becomes the host's name, and
either path may be absolute or relative to the checkout:

```toml
[[phases]]
name = "subsumption"                      # default: compare
kind = "compare"
pairs = "experiments/rq2/pairs-{host}.csv"   # id,a_path,b_path
out = "experiments/rq2/subsumption-{host}.csv"
jobs = 28              # pairs in flight
black_timeout = 300    # compare --timeout, per solver call
wall_timeout = 700     # outer timeout per pair
vmem_kb = 8000000      # ulimit -v per pair
hosts = ["av1", "av3"] # optional; an array of host names from the hosts file
```

A campaign of compare phases alone declares no seeds and runs on the hosts
`enqueue --host` names. The budgets default to `compare_pairs.DEFAULTS`
and are stated on the command line, as a score phase's are.

A declaration written before the hosts file binds seeds to hosts by name instead, with `hosts = { av2 = "0-99", av3 = "100-199" }` at the top level, a host-keyed `confine = { av2 = { cpus = "0-15" } }`, and an optional `hosts` table per phase. It loads and runs as before, provided the hosts file names every host it uses; mixing that table with `seeds` keys is refused by name. The rest of this paragraph and the next describe that form.

A phase's own `hosts` table overrides the campaign-level split for that phase
alone, and may only narrow it — every host it names must already be declared at
the top level, since `stage` staged no other one. A host the table omits runs
nothing for that phase: a tick skips it. `enqueue` freezes the per-phase ranges into
the queue entry as `phase_seeds`, for the reason it already freezes the campaign
range, and an entry written before that field existed falls back to the campaign
split. The case for it is a campaign whose paths have different sample sizes,
which cannot share one range because `run_experiments.py --seeds` replaces a
profile's own seed list rather than intersecting with it. Forcing 70 FRETISH
seeds over 4 specs onto TLSF phases sized at 25 over 20 families would run 4,200
TLSF rows where the plan says 1,500.

The file names a profile that `run_experiments.py` defines and never redefines
one, so the load is validated against the current checkout's `PROFILES` and
fails on a name it does not find. It also fails on a `name` that disagrees with
its directory, an unknown key, a malformed range, and two hosts whose ranges
overlap. A phase's table is checked the same way, and fails in addition on a
host the campaign level does not declare. The overlap is the reason the file
exists: it has both hosts run the shared seeds, and the merge keeps one row per
key, so the campaign costs more machine time and returns fewer rows than the
plan says without anything looking wrong.

`campaign.py` reads this TOML through `tomllib`, which the hosts' Python 3.12
provides. On Python 3.10 it falls back to the `tomli` package.

### Staging the hosts

```sh
python scripts/campaign.py stage 2026-11-05-fretish-order --host av2 --host av3 --dry-run   # probe only
python scripts/campaign.py stage 2026-11-05-fretish-order --host av2 --host av3
python scripts/campaign.py stage 2026-11-05-fretish-order --host av2 --force     # asks before it does
```

`--host` may be repeated, and a declaration with no hosts table needs at least one. For a declaration with a hosts table it narrows the hosts the table names.

Pushes the branch, then per host fetches it, checks it out at the pushed commit,
runs the build command, runs the `configs` command and checks the configs
directories, and reads `build-release/peredur --version` back to confirm the
binary carries that commit with `dirty=0`. A score phase's results directory
is checked the same way, unless an earlier run phase of the campaign writes
it, in which case the tick checks it when the phase's turn comes.

It refuses by default on three readings, all three reported at once: a dirty
checkout, a live `peredur` or `run_experiments.py` process, and a checkout on
another branch. `--force` prints the modified files by name and the branch and
head it would leave, then requires the host name typed back at a terminal;
without a terminal it refuses, so no script can stage past a refusal. `git
clean` is never run — a host's untracked files are its results — and an unforced
stage also refuses a checkout ahead of the pushed commit.

### Launching

A campaign is launched by `enqueue`, described under the queue below. `enqueue` takes no seed range except through `--split`: it splits the seeds `campaign.toml` declares over the hosts it is given, and records the split in `experiments/<name>/assignment.toml`. A score phase runs like any other phase,
as a `score_campaign.py` command over the same seeds, and a compare phase as a
`compare_pairs.py` command over that host's pair list; `tick --dry-run` prints
both.

### Scoring a finished search

```sh
# What a score phase runs on the host, over that host's seeds
python3 scripts/score_campaign.py --results experiments/results-rematch \
    --out experiments/curves-rematch --seeds 0 1 2 --workers 8 --cores 4 \
    --cuts 20 --maximal-timeout 900 --compare-timeout 600 --deadline-s 4500
python3 scripts/score_campaign.py ... --dry-run   # the queue and the command
```

`score_campaign.py` queues the run directories under `--results` whose name
ends `_seed<N>` with N in `--seeds` (and, with `--specs`, `_<spec>_seed<N>`
for one of those specs), smallest first by the line count of
`accumulated/index.tsv`, and runs one `score_curves.py --maximality` per
directory from `--workers` threads, each pinned with `taskset` to a block of
`--cores` cores and each invocation under coreutils `timeout --wall-cap-s`.
A curve is written to `<out>/<run>.csv.part` and moved into place on a zero
exit with a non-empty file; a failed attempt lands as `rc run` in
`<out>/failures.txt`, every attempt appends its budgets and elapsed time to
`<out>/timings.txt`, and every scorer's output goes to `<out>/warnings.log`.
`<out>/score-manifest-<host>.json` records the seeds, the budgets, the
invocation template, both scoring binaries' commits and the counts, and is
what an archive's `maximality_pass` block is assembled from.

It reads `build-release/maximal --version` and `build-release/compare
--version` before it starts and refuses, as `run_experiments.py` does, a
binary built from another commit, a dirty tree, or none; `--allow-stale-binary`
downgrades that to a warning and is recorded in the manifest. It exits 0
only when every queued run has a curve, and a rerun skips the runs that
already have one, so a requeued phase re-scores only what failed. The three
budgets and the wall cap are the two campaigns' values: 900 s per `maximal`
call, 600 s for `compare`, a 4500 s deadline and a cap 900 s past it.
`PEREDUR_SCORE_CURVES_CMD`, `PEREDUR_BIN_DIR`, `MAXIMAL_BIN` and
`COMPARE_BIN` override what it runs, for a worktree or a test.

### Comparing planned pairs

```sh
# What a compare phase runs on av1
python3 scripts/compare_pairs.py experiments/rq2/pairs-av1.csv \
    experiments/rq2/subsumption-av1.csv --jobs 28 --black-timeout 300 \
    --wall-timeout 700 --vmem-kb 8000000 \
    --manifest experiments/compare-manifests/<campaign>.subsumption.json
```

One `compare --repairs <a> --ideals <b> --timeout <black>` call per pair
(`--timeout` is seconds per solver direction, default 20), each
through two temporary directories of one symlink, under `ulimit -v` and
`timeout <wall>`. It appends `id,relation,rc,secs` per pair, where `relation`
is `a` relative to `b` (`weaker` means `b` strictly implies `a`), `undecided`
for a solver or wall timeout, and `error` where no relation was printed. An id
already in the output is skipped. It exits 0 only when every id in the pair
list has a row, so a killed or partial pass is retried rather than marked done.
`compare` and the black and Spot paths default to this checkout's
`build-release`, which is the build the tick has just verified. A tick refuses
the phase by name where the host's pair list is missing.
`PEREDUR_COMPARE_PAIRS_CMD` overrides the command, for a test.

A fourth pair-list column, `dirs` (`fwd`, `rev` or `both`), is passed to
`compare` as `COMPARE_DIRECTIONS` and adds `a_implies_b,b_implies_a` to the
output: `1` or `0` from compare's `DIR` line, `?` for a queried direction
with no answer, `0` for one not queried.

### Fingerprinting pooled members

```sh
# What a fingerprint phase runs on av2
python3 scripts/fingerprint_members.py experiments/x/subjects-av2.txt \
    experiments/x/members experiments/x-work experiments/x-out/fp \
    --pairs experiments/x-work/pairs-av2.csv --words 32768 --seed 3 \
    --workers 8 --black-timeout 30 --design experiments/x/design.toml \
    --manifest experiments/compare-manifests/<campaign>.fingerprint.json
```

Per subject: node files and the members' LTL go under the work directory,
black's lasso words (`scripts/draw_black.py`, through `build-release/fpdraw ltl`) and
every node's fingerprint (`fpdraw eval`) under the output directory, and the
word-pruned pair list `<work>/<subject>/pairs.csv` with a `dirs` column for
the compare phase after it. Progress is one row per finished subject in
`<out>/done-<subjects stem>.csv`, and a rerun resumes from it. It exits 0 only
when every subject is done. `PEREDUR_FINGERPRINT_CMD` overrides the command,
for a test. The `kind = "fingerprint"` declaration is in
`docs/dev/campaigns.md`.

`--design` reads a pooled design (`scripts/pooled_design.py` documents the
TOML) and narrows each subject's plan to the pairs its contrasts need. A
sampled subject's draw orders are written to
`<out>/<subject>/order-<scheme>__<level>.txt`. Without it, every pair with an
open direction is planned.

### Pooling members and reducing a pooled pass

```sh
# Locally, after collecting every host's runs: one node file per subject
python3 scripts/pool_members.py experiments/x/design.toml experiments/x/members \
    [--root .] [--subjects fsm ... | --subjects-file FILE] [--allow-missing]

# What a pool phase runs on av2: copy the committed pools, pool the rest
python3 scripts/pool_members.py experiments/x/design.toml experiments/x-members \
    --subjects-file experiments/x/subjects-av2.txt \
    --copy-from experiments/x/members \
    --manifest experiments/compare-manifests/<campaign>.pool.json

# Locally, after `collect --outputs x-out`; a `kind = "reduce"` phase runs the
# same on one host over every host's gathered outputs (docs/dev/campaigns.md)
python3 scripts/pooled_reduce.py experiments/x/design.toml experiments/x/members \
    experiments/x-out experiments/x/reduced [--subjects ...] \
    [--ball-k 1 3 5] [--no-balls] [--match 0|none] \
    [--pooled-balls | --pooled-only] [--pooled-draws 20] [--pooled-seed 0] \
    [--jobs N]
```

`pool_members.py` reads every arm a subject's contrasts name at every seed the
design declares, from `<root>/<results>/<run_dir>`. A member is a file named in
`accumulated/maximal.tsv` (`members = "maximal"`) or a `repair_N.json` with its
fitness dropped (`members = "output"`). Identical sorted JSON is one node. A
missing run directory, or one without `run.json`, fails the subject unless
`--allow-missing` is given; a run with no members is counted in `index.csv` as
empty. The gzip output is byte-stable. With `--copy-from DIR`, a subject whose
`DIR/<subject>.jsonl.gz` exists is copied byte for byte and its `DIR/index.csv`
rows carried over, once their arms and checksum match; `DIR` must differ from
the output. Each finished subject appends a row to
`<out>/done-<subjects-file stem>.csv` (`done.csv` without a file), and the
exit is 1 if any subject failed. `PEREDUR_POOL_CMD` overrides the command, for
a test; the `kind = "pool"` declaration is in `docs/dev/campaigns.md`.

`pooled_reduce.py` refuses a subject whose verdict rows differ from the plan it
re-derives from the design and the fingerprints. It writes
`strength/contrasts.csv` (frontier sizes and net subsumption under the
`decided`, `imp` and `non` readings of an undecided direction, or ratio
estimates with 95% half-widths for a sampled subject), `strength/relations.csv`,
`strength/summary.txt` (an exact signed-rank test per contrast over subjects,
Holm-corrected within each `family`) and, unless `--no-balls`,
`ball-radii/prc-k<K>.csv` and `report-k<K>.txt`. `--match` seeds the
subsampling of a ball unit's groups to its smallest one.

The per-run ball radii read one run's members as a group, and a group with K
or fewer members has no radius, so an arm whose runs return few members loses
most of its units. `--pooled-balls` adds `ball-radii-pooled/`, which pools
each arm's distinct nodes over its odd seeds and over its even seeds. A
contrast pairs a's odd half with b's even half and the reverse, so no pair
shares a seed's RNG stream: an arm whose feature never fires repeats base run
for run, and a shared seed would read that as overlap. Each arm's control
pairs its own two halves. All four half-pools are subsampled to the smallest
one's size, `--pooled-draws` times, with the contrast and controls on the same
samples in each draw. `pooled.csv` holds the mean and SD over draws of `b_in_a` (the share of
b inside a's region), `a_in_b` and both controls, per subject, contrast and K;
`report-k<K>.txt` tests each over subjects, Holm-corrected within a family.
`--pooled-only` writes that directory alone and skips strength and the
per-run radii. `--jobs` runs the (subject, contrast) tasks in parallel.

### The queue

```sh
python scripts/campaign.py enqueue 2026-11-05-fretish-order --host av2 --host av3   # one entry per host
python scripts/campaign.py enqueue 2026-11-05-fretish-order --host av2 --host av3 --split av2=0-49,av3=50-199
python scripts/campaign.py enqueue 2026-11-05-fretish-order --host av2 --host av3 --dry-run   # print the split only
python scripts/campaign.py queue                        # every host in the hosts file, read-only
python scripts/campaign.py cron --host av2 --print      # the crontab line
python scripts/campaign.py requeue --host av2 001-2026-11-05-fretish-order.toml
```

An entry is `experiments/queue/NNN-<name>.toml` on the host that runs it,
untracked because a tick rewrites its state and a tracked file doing that would
leave the checkout dirty. A tick takes `~/.peredur-queue.lock`, recovers any
entry a killed tick left `running`, and runs the next phase of the
lowest-numbered queued entry in the foreground, so the lock is held for the
phase's whole duration and every tick landing during it exits at once. States
are `queued`, `running`, `done` and `failed`; a failed phase costs an attempt
and the entry stops at the cap (`--max-attempts`, three by default) with the
reason in `last_error`, rather than being retried for ever. `cron --print`
prints the line and installs nothing.

`enqueue` cuts the seeds of every run and score phase into contiguous, near-equal blocks, one per `--host` in the order given. `--split HOST=RANGE,...` states the blocks instead; a part with no `=` continues the host before it. One seed goes to one host across every phase, so a seed is run and scored together. Overlaps, gaps, seeds no phase declares, a `--split` naming other hosts than `--host`, and a host left with no seed are refused. `enqueue` prints the split, freezes each host's share into its entry as `phase_seeds` with the host's address and confine, and appends it to `experiments/<name>/assignment.toml`, which is tracked: commit it beside `campaign.toml`. A declaration with a hosts table takes its split from there, and `--host` narrows it.

`enqueue` pushes the campaign's branch to origin and freezes its commit and its
build command into the entry, beside the seed ranges it already froze. A tick
whose entry names a branch the checkout is not on fetches that commit, checks it
out and runs the build, then reads `build-release/peredur --version` back before
it runs a phase, which is `stage` performed by the tick with no terminal to
answer to. It stages for the branch alone: a dirty checkout and a live `peredur`
or `run_experiments.py` each stop it, holding the reason in `last_error`, and so
does a HEAD no remote branch contains. Those are the cases where the checkout
carries something no fetch brings back, and `stage --force` — which names what
it will discard and wants the host name typed back — stays the only way past
them. `tick --no-stage` restores the old refusal for a host driven by hand.

A stage that moves `scripts/` restarts the tick. The declaration is tracked on
the campaign's own branch, so it can only be read after the checkout has moved,
and the running process keeps the `campaign.py` it imported before that: a
declaration using keys the older revision does not define fails to parse, and a
phase kind it does not define cannot be rendered even where it does parse. Both
read as a bad declaration rather than as a stale parser, which sends the reader
to edit a file that is correct. The tick therefore re-execs itself once the
stage lands, carrying the queue lock's descriptor across the exec rather than
dropping it, and the restarted process runs the phase. `ensure_staged` has put
the entry back in `queued` by then, so the restart spends no attempt. It fires
only where the two commits differ under `scripts/`; a campaign that merely sits
on another branch of the same scripts runs its phase in the staging tick as
before.

### Moving seeds to another host

```sh
python scripts/campaign.py reassign 2026-11-05-fretish-order --from av2 --to av3 --dry-run
python scripts/campaign.py reassign 2026-11-05-fretish-order --from av2 --to av3
```

`reassign` puts the seeds `--from` had not finished into a new entry on `--to`, at the old entry's commit. When `--from` answers, its live entries for the campaign are cancelled and each seed of the phase it was on is checked, a run phase by the runner's `--dry-run` plan for that seed and a score phase by its run directories against its curves. When `--from` cannot be reached, every seed of its recorded share moves, and the command says so. `--from` need not be in the hosts file, so a host that has left it can still be moved off. The new entry skips the phases that are not split by seed. The move is appended to `assignment.toml`; commit it, since `collect` reads it. `--max-attempts` sets the new entry's cap, and `--dry-run` prints the move and cancels and writes nothing.

### Polling a running campaign

```sh
python scripts/campaign.py status                   # every host in the hosts file, plus this checkout
python scripts/campaign.py status --host av3        # one host from the hosts file, or local
python scripts/campaign.py status --campaign fretish-order   # one profile
python scripts/campaign.py status --json            # machine-readable
python scripts/campaign.py status --all             # include older manifests
```

A read-only poll of every host in the hosts file and the local checkout, taking about a second. It
prints two tables. The first is the checkout each host is sitting on — branch,
head, whether the working tree is clean, and which runner or engine processes
are alive. The second is one row per campaign: rows done against rows planned,
the percentage, the state (done, running, stuck or stalled), STALE — the age
of the newest `run.log` under that campaign's results directory — a crude ETA,
the
branch the campaign was launched from, and the commit of the `peredur` binary
producing its rows.

```
HOST   MACHINE  BRANCH              HEAD     TREE   PROCESSES
av2    avlab12  feat/arbiter-probe  b093374  clean  idle
av3    av3      feat/arbiter-probe  b093374  clean  idle
local  ben      feat/campaign-cli   972136c  clean  idle

HOST   CAMPAIGN             ROWS     PCT   STATE  STALE  ETA  BRANCH              BINARY
av2    arbiter-probe        400/400  100%  done   1h06m  -    feat/arbiter-probe  b093374
av3    arbiter-probe        400/400  100%  done   53m    -    feat/arbiter-probe  b093374
local  (busy, no manifest)  -        -     -      -      -    -                   -
```

The two branch columns can disagree, which is why both are printed. The
checkout table names the branch a resumed run would use; a campaign row names
the branch its manifest was written on, and so the branch its existing rows
came from.

Neither row count is re-derived here. `campaign.py` reads the per-host launch
manifest for the selection the launch asked for (sweeps, specs, seeds),
replays that selection onto `run_experiments.py --dry-run` on the same host,
and takes both numbers off the `Plan:` line. The runner stays the only thing
that expands a sweep, so a profile edit cannot make the two disagree about the
size of a campaign. `--no-plan` skips the query, and planned totals then read
as unknown.

Rows done is that same plan's already-done count, not the length of the
results CSV, and the two are not interchangeable. Profiles may share a CSV,
and a top-up relaunch rewrites the manifest to a
handful of seeds while the file still holds every earlier row. Reading the
file's length as progress reports 400/40 in that second case and calls a
campaign that started minutes ago finished. Where no plan came back the file's
length is used as a fallback, and the cell is prefixed with `~` and explained
in a note, since that is the one row that can still overstate progress.

Times are differenced against each host's own clock, sampled in the same call.
av3 drifts minutes away from av2 whenever the Network Time Protocol (NTP) is
off, and a staleness measured across that skew is fiction.

Process detection matches on `comm`, never on the whole command line. `pgrep
-f run_experiments.py` would match this script's own ssh command, whose text
names it, and report an idle machine as running.

A process is attributed to a campaign only when it names that campaign's
profile, and a process that names none — a bare `peredur` or `ltlsynt` — is
attributed to no campaign at all. It still appears in the checkout table's
PROCESSES column, which is the honest place for something that cannot be tied
to a campaign. Matching those against every campaign instead had one unrelated
`peredur` on av2 report all six of its archived campaigns as running while
idle av3 reported the same six, from the same data, as stalled.

A matched process is then corroborated against the campaign's own output
before it counts as progress. STATE reads `running` only where the newest
`run.log` is fresher than three hours; where a runner is alive over an older
log it reads `stuck`, with a note. The threshold is the harness's own bound on
how long one run can be silent rather than a guess: the largest per-run
`peredur` timeout any profile allows is 3600s and the largest `compare`
timeout is 1800s, so 90 minutes bounds a single run, doubled for the
granularity of the log writes and for a `--jobs 1` host where the next
`run.log` only appears once the previous run has finished. `running` beside a
nine-day staleness is the reading that stops someone investigating a dead run,
which is the failure this tool exists to prevent, so it is reported as neither
`running` nor plain `stalled`.

Manifests accumulate — a machine keeps one per campaign it has ever launched.
Only those whose branch matches the host's current checkout are shown by
default, since the rest cannot be in flight and their profile is usually no
longer defined; `--all` shows them. A campaign whose launch branch differs
from the checkout's current branch is flagged with `!`, and one launched off a
binary built dirty — which needs `--allow-stale-binary`, so its rows name a
commit they did not come from — is flagged with `*` on BINARY.

A score phase is a `score:<out>` row, read from the `score-manifest-<host>.json`
inside its output directory. ROWS is the count of curve CSVs under that
directory against the queued count the manifest froze, STALE is the age of
the newest file under it, BINARY is `maximal`'s commit (flagged `*` where the
gate was overridden), and STATE follows the same three-hour rule with a
`score_campaign.py` naming that directory in place of a runner naming a
profile. `--campaign <out>` selects it.

A compare phase is a `compare:<campaign>.<phase>` row, read from its manifest
under `experiments/compare-manifests/`. ROWS is the output CSV's rows against
the pair list's length, STALE is the output's age, BINARY is `compare`'s commit,
and a `compare_pairs.py` naming that manifest counts as running.

An unreachable host prints a row saying so rather than aborting the poll, and
sets a non-zero exit status, so a wrapper can tell a full poll from a partial
one.

The tables are coloured on a terminal and plain anywhere else, so a redirected
poll and the cron tick's log stay readable. `--no-color`, on every verb that
prints a table, and a non-empty `NO_COLOR` in the environment both turn it off;
`CLICOLOR_FORCE=1` forces it on down a pipe, which is what `less -R` wants.
`--json` is never coloured.

### Collecting a finished one

```sh
# What would move, without moving any of it
python scripts/campaign.py collect --profile fretish-order --dry-run

# rsync back, merge, verify
python scripts/campaign.py collect --profile fretish-order

# One host, or the CSV without the per-run trees
python scripts/campaign.py collect --profile fretish-order --host av2
python scripts/campaign.py collect --profile fretish-order --no-results

# A score phase's curves
python scripts/campaign.py collect --curves curves-rematch --dry-run
python scripts/campaign.py collect --curves curves-rematch
```

With no `--host`, `collect` pulls from every host in the hosts file. It also applies every move recorded in an `assignment.toml`: from the old host's copy it drops the rows (or, with `--curves`, the curves) of the seeds moved away from it, lets the new host's rows replace local rows of the same keys, and prints both counts.

`collect --curves NAME` is the score phase's half and reads none of
`--profile`, `--csv` or `--results-dir`. It pulls each host's
`experiments/NAME/` whole into `experiments/NAME/<host>/`, so the timings,
failures and warnings files and the host's score manifest stay beside the
curves and apart per host, then joins every per-run CSV into
`experiments/NAME.csv` with the header written once. The verification is the
one below over run names rather than keys: a run on both hosts is written
once where the two copies are byte-identical and reported as MISMATCH where
they differ, a curve whose header comes from another `score_curves.py`
vintage is refused, and a host that answers nothing is INCOMPLETE.

`collect --outputs NAME` pulls each host's `experiments/NAME/` into
`experiments/NAME/<host>/` the same way and joins nothing, for fingerprint
and compare passes whose outputs are a tree. A host with no files is
INCOMPLETE.

`collect` rsyncs each host's per-run tree and results CSV back and merges them
on the natural key through `merge_experiments.py`, then verifies the outcome
against three counts — the merged row count, a duplicate-key scan, and every
source's rows against the merged union.

The key is `KEY_FIELDS` in `merge_experiments.py`, and one row is kept per
key. Local rows win, so a run already in this checkout is never overwritten by
a remote copy of it. Output is sorted by key, which makes the file byte-stable
and the merge idempotent. `selection`, `weakening`, `metric` and `repair_mode`
are in the key because a profile may cross them; without them the crossed rows
collapse onto one key and half are dropped in silence. A row written before a
column existed carries its legacy default (nsga2, wkon, direct, mono), so an
absent value is read as that rather than as empty.

The selection schemes were renamed on 2026-08-06 — `nsga2` to `nsga2-truncate`,
`nsga2-replicate` to `nsga2-apportion`. `canonical_scheme()` maps a retired
spelling onto its replacement wherever the column is read: at `scheme_of()`, at
the resume key in `load_done_set()`, and at `key_of()` in
`merge_experiments.py`. Archived rows therefore still match. Row values are
never rewritten; only the key is canonical. Renaming any other factor
directory needs the same treatment, and skipping it is silent: it shows up as
a finished campaign re-running.

The arithmetic is a union rather than a sum. Two hosts on disjoint seed ranges
overlap on nothing while a re-collect of an already merged campaign overlaps
on everything, and only the union separates either from a silent loss.
Discrepancies print as MISMATCH and set a non-zero exit status.

A host that was asked for and contributed nothing is the one case that
arithmetic cannot see: computed over the hosts that did answer it agrees with
itself perfectly. Such a host is therefore carried into the check explicitly,
printed as INCOMPLETE, and sets a non-zero exit status. What did arrive is
still merged — the merge is keyed and idempotent, so a later run against the
recovered host completes the file rather than redoing it.

`--dry-run` reports what would move — rows on each host, the size and file
count of its results directory, and what `rsync -a --dry-run --stats` says it
would actually transfer. It transfers nothing and writes nothing.

`--csv NAME` and `--results-dir NAME` exist for a campaign whose profile this
checkout does not define, which is the normal case while the campaign is still
on its own branch. `merge_experiments.PROFILE_CSVS`, derived from
`run_experiments.PROFILES`, is the authority and an unmerged or retired profile
is absent from it, so `collect` refuses to guess
`results-<profile>.csv` rather than merge a campaign into a file nobody is
watching.

### Backing up and closing an archive

```sh
# From cron while the campaign runs: one snapshot per call
python3 scripts/archive_campaign.py backup experiments/<campaign> --store /backups \
    --from av2:<checkout>/experiments/results-x --from av2:<checkout>/experiments/results-x.csv
python3 scripts/archive_campaign.py backup --verify /backups/<campaign>/<stamp>

# After collect: vendor the scripts and write PROVENANCE.json
python3 scripts/archive_campaign.py close experiments/<campaign> \
    --collected experiments/results-x.csv --collected experiments/results-x \
    [--plan results-x-plan-av2.csv --plan results-x-plan-av3.csv | --planned 1200] [--allow-mixed-commits] [--force]
python3 scripts/archive_campaign.py close --check experiments/<campaign> [--no-outputs]
```

`backup` copies each `--from` source, a local path or a `host:path` rsync source, into `<store>/<campaign>/<UTC stamp>/<host or local>/<basename>` with `rsync -a --link-dest` against the newest earlier snapshot holding that host, so an unchanged file costs a hard link. It then writes `SHA256SUMS` in `sha256sum -c` format, reusing the earlier sum of a hard-linked file, and renames the snapshot into place. An earlier snapshot is never modified or pruned. A second backup of the same campaign finding the lock held exits 0, rsync's exit 24 (files vanished) counts as success, and a failing source is recorded in `SNAPSHOT.json` and exits 1 while the others are kept. `--rsh` sets rsync's remote shell. `--verify` reports each MISMATCH, MISSING and UNLISTED file and exits 1 on any.

`close` reads the commit and dirty state from the results CSVs, each `run.json` and each launch manifest among `--collected`, and refuses mixed, dirty or unknown commits without `--allow-mixed-commits`. It refuses a commit that neither `main` (`--main`) nor a `provenance/*` tag holds, printing the tag command, and writes nothing until every check passes. It then vendors the base scripts, the scripts the declaration's phase kinds launch and their `scripts/` imports at that commit, writes `OUTPUTS.sha256` (every collected and ignored campaign file), and writes `PROVENANCE.json` with `decision: null`. `--plan` takes saved `run_experiments.py --dry-run` output, one file per host, prefixed `<csv name>=` when several results CSVs are collected; `--planned N` is the fallback. "Collecting and closing" and "Large outputs" in `docs/dev/campaigns.md` say what a person still writes.

### Tests

```sh
python scripts/test_campaign.py
python scripts/test_archive_campaign.py
python scripts/test_score_campaign.py   # the score phase's scorer
python scripts/test_pooled.py           # the pool, fingerprint and compare phases
```

A plain script with no pytest dependency, like `test_experiment_paths.py`. It
diverges from that suite in one way: it records every failure and prints them
together at the end, exiting non-zero after the whole run rather than at the
first one, so read the closing summary rather than the first `FAIL` line.
Exiting early hid 79 of its 227 assertions behind a single ambient-state
failure, which is the reason for the difference. It runs against temporary
fixture checkouts and
never touches a lab machine: the remote protocol is exercised against captured
marker output, `collect` against two throwaway checkouts, and the stage and
queue paths against temporary git repositories with `PEREDUR_RUNNER_CMD`
pointed at a stub that records its arguments instead of running a campaign.

The verification is the half worth having. A merge that quietly drops one
machine's share of a campaign reads the same as a merge that worked, and the
union check is what separates them before any analysis is run on the file.
