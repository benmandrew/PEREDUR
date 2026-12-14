#!/usr/bin/env python3
"""Round-trip tests for the factor-directory parsing in run_experiments.py.

No pytest dependency: run it directly (``python scripts/test_experiment_paths.py``)
and it exits non-zero on the first failure. The one thing worth guarding is that
``scheme_of`` / ``weakening_of`` / ``metric_of`` recover the right factor from a
path regardless of how deep the factors nest — a config that lands one level
deeper than a parser expects is silently mis-attributed to the wrong cell and
its rows key wrong.

The second half guards the commit-provenance columns, whose failure mode is the
mirror image: a column that joins the resume or merge key makes every archived
row miss and re-runs campaigns that are already finished.
"""

import csv
import json
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))

import run_experiments as R  # noqa: E402
import gen_configs as G  # noqa: E402


def check(got, want, msg):
    if got != want:
        print(f"FAIL: {msg}\n  got:  {got!r}\n  want: {want!r}")
        sys.exit(1)


def factors(path_str):
    p = Path(path_str)
    return R.scheme_of(p), R.weakening_of(p), R.metric_of(p)


BASE = "experiments/configs/{}/sweep_C_default.toml"

# (layout, expected (scheme, weakening, metric)). LEGACY_WEAKENING/METRIC fill
# in for any factor segment the layout omits. The scheme component is the
# canonical name: the directories gen_configs.py writes today carry it already,
# and a directory named with a pre-rename spelling resolves through
# SCHEME_ALIASES to the same value, so the two layouts land on one resume key.
CASES = [
    # flat: predates both factors
    ("nsga2-truncate", ("nsga2-truncate", R.LEGACY_WEAKENING, R.LEGACY_METRIC)),
    # weakening only
    ("nsga2-truncate/wkon", ("nsga2-truncate", "wkon", R.LEGACY_METRIC)),
    ("weighted/wkoff", ("weighted", "wkoff", R.LEGACY_METRIC)),
    # metric only (weakening absent)
    ("nsga2-truncate/direct", ("nsga2-truncate", R.LEGACY_WEAKENING, "direct")),
    ("nsga2-apportion/log", ("nsga2-apportion", R.LEGACY_WEAKENING, "log")),
    # three deep: both factors, canonical <scheme>/<weakening>/<metric> order
    ("nsga2-truncate/wkon/direct", ("nsga2-truncate", "wkon", "direct")),
    ("nsga2-apportion/wkoff/log", ("nsga2-apportion", "wkoff", "log")),
    ("weighted/wkon/log", ("weighted", "wkon", "log")),
    # the same layouts under the pre-rename directory names, as every archived
    # config tree carries them
    ("nsga2", ("nsga2-truncate", R.LEGACY_WEAKENING, R.LEGACY_METRIC)),
    ("nsga2/wkon", ("nsga2-truncate", "wkon", R.LEGACY_METRIC)),
    ("nsga2/direct", ("nsga2-truncate", R.LEGACY_WEAKENING, "direct")),
    ("nsga2/log", ("nsga2-truncate", R.LEGACY_WEAKENING, "log")),
    ("nsga2/wkon/direct", ("nsga2-truncate", "wkon", "direct")),
    ("nsga2/wkoff/log", ("nsga2-truncate", "wkoff", "log")),
    ("nsga2-replicate/wkon/log", ("nsga2-apportion", "wkon", "log")),
]

for layout, want in CASES:
    check(factors(BASE.format(layout)), want, f"factors of <{layout}>")

# The scan is order-independent, so a swapped nesting still resolves — the
# guarantee the ancestor-scan buys over a fixed parent/parent.parent walk.
check(factors(BASE.format("nsga2-truncate/log/wkoff")),
      ("nsga2-truncate", "wkoff", "log"), "swapped metric/weakening nesting")
check(factors(BASE.format("nsga2/log/wkoff")),
      ("nsga2-truncate", "wkoff", "log"),
      "swapped nesting under the pre-rename scheme name")

# A name outside the mapping passes through untouched, so a scheme added later
# needs no entry.
check(R.canonical_scheme("weighted"), "weighted", "unmapped scheme unchanged")
check(R.canonical_scheme("nsga2-truncate"), "nsga2-truncate",
      "canonical_scheme is idempotent")

# gen_configs emits directory names, so it must emit canonical ones only: a
# pre-rename name here would write a config the binary refuses to load.
for s in G.SCHEMES:
    check(R.canonical_scheme(s), s, f"gen_configs SCHEMES entry <{s}> is current")
check(G.DEFAULTS["selection_scheme"],
      R.canonical_scheme(G.DEFAULTS["selection_scheme"]),
      "gen_configs DEFAULTS pins a current selection_scheme")


def repair(path_str):
    return R.repair_mode_of(Path(path_str))


# repair_mode nests deepest; its presence must not disturb the other factors,
# and scheme_of must still skip a repair segment to find the scheme.
REPAIR_CASES = [
    ("nsga2", R.LEGACY_REPAIR),                     # flat: predates the factor
    ("nsga2/mono", "mono"),
    ("nsga2/muc", "muc"),
    ("nsga2/wkon/direct/muc", "muc"),               # four deep, canonical order
    ("nsga2/muc/wkon", "muc"),                       # order-independent scan
]
for layout, want in REPAIR_CASES:
    check(repair(BASE.format(layout)), want, f"repair_mode of <{layout}>")

# A repair segment must not be mistaken for the scheme or any other factor.
check(factors(BASE.format("nsga2/wkon/direct/muc")),
      ("nsga2-truncate", "wkon", "direct"), "factors ignore the repair segment")
check(repair(BASE.format("nsga2/wkon/direct")), R.LEGACY_REPAIR,
      "repair_mode falls back to LEGACY_REPAIR when absent")

# extract_metadata is unaffected by the extra depth.
p = Path(BASE.format("nsga2/wkon/direct"))
check(R.extract_metadata(p)[:2], ("C", "default"), "extract_metadata three-deep")

# gen_configs nests every config under the log metric directory and leaves the
# retired key out of the TOML; metric_of must key on the directory label.
assert G.METRIC_DIR in R.METRIC_DIRS, f"{G.METRIC_DIR} not in METRIC_DIRS"
check("metric" in G.DEFAULTS, False, "gen_configs writes no metric key")
check(R.metric_of(Path(BASE.format(f"nsga2-apportion/{G.METRIC_DIR}"))), "log",
      "a generated config reads back as the log metric")

# None of the values the binary is retiring may reach a generated config.
toml = G.make_toml({})
for retired in ('repair_mode', '"direct"', 'nsga2-truncate', 'accumulate_repairs',
                'keyword_similarity', 'semantic_trace_weight',
                'max_assumption_width', 'p_bare_assumption', '"tiered"'):
    assert retired not in toml, f"make_toml still writes {retired}"

# The merge key must carry every crossed factor, or crossed rows collapse.
import merge_experiments as M  # noqa: E402
for f in ("selection", "weakening", "metric", "repair_mode"):
    assert f in M.KEY_FIELDS, f"{f} missing from merge KEY_FIELDS"
    assert f in R.CSV_FIELDS, f"{f} missing from CSV_FIELDS"


# ── Head-to-head profile invariants ──────────────────────────────────────────

P = R.PROFILES

# The profiles that read nsga2-truncate configs were retired once the binary
# rejected the scheme. Their names stay unused, so an archived campaign's
# vendored definition is the only one.
for retired in ("tlsf", "h2h-tlsf", "arbiter-probe"):
    assert retired not in P, f"{retired} is a retired profile name"
# No live profile may read a scheme the binary rejects.
for name, prof in P.items():
    assert "nsga2-truncate" not in prof["schemes"], \
        f"{name} reads nsga2-truncate, which the binary rejects"

check(P["aurus-h2h"]["specs"], R.H2H_TLSF_READY, "aurus-h2h corpus")
# aurus-h2h differs from the retired h2h-tlsf in the two things the resume key
# does not carry, so it must never share that profile's results CSV: a 600s
# row and a 7200s row would land under one key and the merge would keep
# whichever arrived first.
check(P["aurus-h2h"]["results_csv"].name != "results-ablate-tlsf.csv", True,
      "aurus-h2h must not share h2h-tlsf's results CSV")
check(sorted(set(P["aurus-h2h"]["timeout_caps"].values())), [7200],
      "aurus-h2h wall cap matches AuRUS's published 2h GATO")

# The head-to-head corpus is the AuRUS paper's evaluation set, all 26 rows.
check(len(R.H2H_TLSF_SPECS), 26, "h2h TLSF corpus size")
# codesample-un1, codesample-un2 and amba are not rows in the paper's tables.
for dropped in ("codesample-un1", "codesample-un2", "amba"):
    assert dropped not in R.H2H_TLSF_SPECS, \
        f"{dropped} is not a row in the AuRUS paper's tables"
# PEREDUR's own arbiter, detector, full-arbiter and the rest are different
# parameter instances from AuRUS's, which is why the imports carry an -aurus
# suffix. The bare names must never appear, or the corpus would assert a
# correspondence that does not hold.
for excluded in ("arbiter", "takeoff-tlsf", "arbiter-handshake",
                 "detector", "full-arbiter", "load-balancer",
                 "prioritized-arbiter", "round-robin-arbiter",
                 "simple-arbiter"):
    assert excluded not in R.H2H_TLSF_SPECS, \
        f"{excluded} must not be in the head-to-head corpus"

# The declared scope partitions exactly into what PEREDUR can run, what is
# still to be imported, and what is imported but can never be scored. A family
# imported without being struck off H2H_PENDING_IMPORT fails here rather than
# silently staying out of the arm, and a holdout dropped from every list fails
# here rather than vanishing from the corpus.
check(sorted(R.H2H_TLSF_READY + R.H2H_PENDING_IMPORT + R.H2H_UNSCOREABLE),
      sorted(R.H2H_TLSF_SPECS),
      "h2h ready/pending/unscoreable partition the corpus")
assert not set(R.H2H_TLSF_READY) & set(R.H2H_PENDING_IMPORT), \
    "a family cannot be both ready and pending import"
for spec in R.H2H_PENDING_IMPORT:
    assert spec not in R.TLSF_SPECS, \
        f"{spec} has a PEREDUR family now; strike it off H2H_PENDING_IMPORT"

# Every family the PEREDUR arm scores is held against examples/<spec>/fixes, so
# each must exist and hold .tlsf ideals: a missing or empty fixes dir silently
# records "unknown" for the whole family rather than erroring. The scorable set
# is H2H_TLSF_READY, not the whole corpus, since the pending imports have no
# PEREDUR family to score against yet, which is what H2H_PENDING_IMPORT records.
for spec in R.H2H_TLSF_READY:
    fixes = R.EXAMPLES_DIR / spec / "fixes"
    assert any(fixes.glob("*.tlsf")), f"no .tlsf ideals in {fixes}"
for spec in R.H2H_PENDING_IMPORT:
    assert not (R.EXAMPLES_DIR / spec).is_dir(), \
        f"examples/{spec}/ exists; strike it off H2H_PENDING_IMPORT"
# The unscoreable ones are the opposite shape: imported, so the spec is there,
# but deliberately without ideals. Asserting the absence of fixes/ is what
# stops one being quietly authored later and the family staying held out
# anyway -- if an ideal ever becomes possible, this fails and forces the
# holdout to be revisited rather than silently outliving its reason.
for spec in R.H2H_UNSCOREABLE:
    assert (R.EXAMPLES_DIR / spec / "spec.tlsf").is_file(), \
        f"examples/{spec}/spec.tlsf missing; H2H_UNSCOREABLE is for " \
        f"imported families, not pending ones"
    assert not any((R.EXAMPLES_DIR / spec / "fixes").glob("*.tlsf")), \
        f"examples/{spec}/fixes/ has ideals; if one is valid, move {spec} " \
        f"out of H2H_UNSCOREABLE"
assert not (set(R.H2H_PENDING_IMPORT) & set(R.H2H_UNSCOREABLE)), \
    "a family cannot be both pending and unscoreable"
for spec in R.H2H_UNSCOREABLE + R.H2H_PENDING_IMPORT:
    assert spec in R.H2H_TLSF_SPECS, \
        f"{spec} is held out of a corpus it is not in"
    assert spec not in R.H2H_TLSF_READY, f"{spec} is both held out and ready"

# merge_experiments derives its per-profile CSV and result-directory names from
# the basenames alone, and pull_source() rebuilds each path as
# experiments/<name> on the host. A profile writing anywhere deeper would be
# collected from the wrong place.
for name, prof in P.items():
    for key in ("results_csv", "results_dir"):
        check(prof[key].parent, R.EXPERIMENTS_DIR,
              f"{name}: {key} sits directly under experiments/")
check(M.PROFILE_CSVS["aurus-h2h"], "results-aurus-h2h.csv",
      "merge CSV for aurus-h2h")

# Every spec a profile names must resolve to an on-disk input, and every
# profile must cap every spec it runs (execute() indexes caps[spec]).
for name, prof in P.items():
    # A profile's schemes are directory names under configs_dir, and
    # gen_configs.py writes only the current spelling, so a pre-rename name here
    # would silently select nothing and exit "No configs found".
    for scheme in prof["schemes"]:
        assert R.canonical_scheme(scheme) == scheme, \
            f"{name}: schemes names the pre-rename scheme {scheme}"
    for s in prof["specs"]:
        assert R.SPECS[s]["input"].exists(), \
            f"{name}: missing input for spec {s}"
        assert s in prof["timeout_caps"], f"{name}: no timeout cap for {s}"

# Every SYNTECH subject is a vendored .spectra file the manifest finds
# unrealisable, as its folder says, under a name no other table uses.
assert R.SYNTECH_SPECS, "SYNTECH: no subject read from manifest.csv"
for s, spec in R.SYNTECH_SPECS.items():
    assert s.startswith("st-"), f"SYNTECH: {s} lacks the st- prefix"
    assert spec["input"].suffix == ".spectra" and spec["input"].is_file(), \
        f"SYNTECH: missing input for {s}"
    assert "unrealizable" in spec["input"].parent.name, \
        f"SYNTECH: {s} is not in an unrealisable folder"
assert R.SPECTRA_SEEDED_SPECS, "Spectra seeded: no subject in selected.txt"
for s, spec in R.SPECTRA_SEEDED_SPECS.items():
    assert s.startswith("ss-"), f"Spectra seeded: {s} lacks the ss- prefix"
    assert spec["input"].is_file(), f"Spectra seeded: missing input for {s}"
    assert (spec["ideals_dir"] / "base.spectra").is_file(), \
        f"Spectra seeded: missing ideal for {s}"
check(len(R.SPECS), sum(len(t) for t in (
    R.FRETISH_SPECS, R.SEEDED_SPECS, R.SIDEWAYS_SPECS, R.TLSF_SPECS,
    R.SYNTCOMP_UNREAL_SPECS, R.SYNTCOMP_FRET_SPECS, R.PSP_SPECS,
    R.TLSF_SEEDED_SPECS, R.SYNTECH_SPECS, R.SPECTRA_SEEDED_SPECS,
    R.REGISTRY_SPECS, R.SPECTRA_ASSUMPTION_SEEDED_SPECS)),
    "no subject name clashes")


# ── Commit provenance ────────────────────────────────────────────────────────

# The output format of `peredur --version` (src/version.cpp). Parsing must
# survive a line that is not a key=value pair, so a future banner cannot break
# a campaign launch.
check(R.parse_version_output(
          "commit=c38f582109c1c3ea7fa9b935a9a37f40f0fbba99\n"
          "commit_short=c38f582\n"
          "dirty=0\n"),
      {"commit": "c38f582109c1c3ea7fa9b935a9a37f40f0fbba99",
       "commit_short": "c38f582", "dirty": "0"},
      "parse_version_output on the shipped format")
check(R.parse_version_output("peredur 0.1.0\ncommit=abc\n"),
      {"commit": "abc"}, "parse_version_output ignores non-key=value lines")

# A binary that predates --version exits non-zero rather than printing; so does
# a path that is not a binary at all. Both must read as LEGACY_COMMIT rather
# than raising, since the staleness check is what turns that into a refusal.
missing = R.binary_version(Path("/nonexistent/peredur"))
check(missing["commit"], R.LEGACY_COMMIT, "absent binary reads as unknown")

# The provenance columns are recorded but never keyed on. `commit` in
# CSV_FIELDS and out of KEY_FIELDS is the whole backward-compatibility
# contract: archived rows have no commit, and must still match on resume.
for f in ("commit", "dirty"):
    assert f in R.CSV_FIELDS, f"{f} missing from CSV_FIELDS"
    assert f not in M.KEY_FIELDS, \
        f"{f} must not be a merge key field: archived rows have no commit"

# ... and the merge key must be blind to it: the same run recorded by two
# binaries is one row, not two.
legacy_row = {"sweep": "C", "level_name": "default", "selection": "nsga2",
              "weakening": "wkon", "metric": "log", "repair_mode": "mono",
              "spec": "lift", "seed": "3"}
check(M.key_of({**legacy_row, "commit": "c38f582", "dirty": "0"}),
      M.key_of(legacy_row), "merge key ignores the commit columns")


# ── Selection-scheme rename ──────────────────────────────────────────────────

check(R.canonical_scheme(R.LEGACY_SELECTION), "nsga2-truncate",
      "the legacy selection default canonicalises")

# The scheme was renamed, not changed: a row saying "nsga2" and a row saying
# "nsga2-truncate" are one cell, and merging the two copies must not produce two
# rows.
check(M.key_of(legacy_row),
      M.key_of({**legacy_row, "selection": "nsga2-truncate"}),
      "merge key joins nsga2 with nsga2-truncate")
check(M.key_of({**legacy_row, "selection": "nsga2-replicate"}),
      M.key_of({**legacy_row, "selection": "nsga2-apportion"}),
      "merge key joins nsga2-replicate with nsga2-apportion")
# ... and the two schemes still key apart, or the rename would collapse the
# arms of the replicate campaign onto each other.
assert (M.key_of({**legacy_row, "selection": "nsga2"})
        != M.key_of({**legacy_row, "selection": "nsga2-replicate"})), \
    "the two NSGA-II schemes must stay distinct cells"

# A header that predates the provenance columns. Resuming against it must find
# its rows, and appending to it must drop the new columns rather than widening
# a closed campaign's CSV.
LEGACY_HEADER = [
    "sweep", "level_name", "level_value", "selection", "weakening", "metric",
    "repair_mode", "spec", "seed", "found_repair", "n_repairs", "best_fitness",
    "best_relation", "implies_ideal", "n_implies", "wall_time_s", "timed_out",
    "n_dropped",
]
check(R.CSV_FIELDS[:len(LEGACY_HEADER)], LEGACY_HEADER,
      "CSV_FIELDS extends the archived header rather than reordering it")

with tempfile.TemporaryDirectory() as tmp:
    legacy_csv = Path(tmp) / "results-legacy.csv"
    with open(legacy_csv, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=LEGACY_HEADER)
        w.writeheader()
        w.writerow({**legacy_row, "level_value": "default",
                    "found_repair": "1", "n_repairs": "2",
                    "best_fitness": "0.9", "best_relation": "equivalent",
                    "implies_ideal": "1", "n_implies": "1",
                    "wall_time_s": "12.0", "timed_out": "0", "n_dropped": "0"})

    # The archived row says selection = "nsga2"; the plan is keyed off
    # scheme_of(), which canonicalises. Resume only skips the row if both sides
    # agree, so the key here must be the canonical name — otherwise archived
    # rows miss and re-run.
    done = R.load_done_set(legacy_csv)
    check(done,
          {("C", "default", "nsga2-truncate", "wkon", "log", "mono", "lift", 3)},
          "load_done_set canonicalises an archived CSV's scheme name")
    cfg = Path("experiments/configs/nsga2/wkon/log/mono/sweep_C_default.toml")
    assert ("C", "default", R.scheme_of(cfg), R.weakening_of(cfg),
            R.metric_of(cfg), R.repair_mode_of(cfg), "lift", 3) in done, \
        "an old-name config tree resolves onto the archived CSV's resume key"

    # A new-format row appended to that CSV keeps its header: extrasaction
    # ignores the columns it predates.
    fieldnames = R.existing_fieldnames(legacy_csv)
    check(fieldnames, LEGACY_HEADER, "archived header is read back unchanged")
    R.append_row(legacy_csv, {**legacy_row, "level_value": "default",
                              "found_repair": "0", "n_repairs": "0",
                              "best_fitness": "", "best_relation": "none",
                              "implies_ideal": "0", "n_implies": "0",
                              "wall_time_s": "1.0", "timed_out": "0",
                              "n_dropped": "0", "seed": "4",
                              "commit": "c38f582", "dirty": "0"},
                 fieldnames)
    check(R.existing_fieldnames(legacy_csv), LEGACY_HEADER,
          "appending a provenance row does not widen an archived CSV")
    check(len(R.load_done_set(legacy_csv)), 2, "the appended row resumes too")

# Merging a provenance-carrying CSV into an archived one widens the header and
# fills the archived rows with the legacy default, rather than dropping the new
# columns or writing them blank.
new_header = LEGACY_HEADER + ["commit", "dirty"]
check(M.fill_defaults(legacy_row, new_header)["commit"], M.LEGACY_COMMIT,
      "an archived row fills commit with the legacy default")
check(M.fill_defaults(legacy_row, new_header)["dirty"], "",
      "dirty has no legacy value and stays blank")

# ── Sweep F, the final engine ────────────────────────────────────────────────

F = dict(G.SWEEP_F)
check(sorted(F), sorted(["base", "full"] + [f"{d}-{n}" for d in ("no", "only")
                                           for n, _ in G.FINAL_FEATURES]),
      "sweep F holds base, full and every no-<f> and only-<f>")
check({frozenset(lv) for lv in F.values()}, {frozenset(F["full"])},
      "every sweep F arm states the same keys")
check({(lv["blame_targeted_slots"], lv["controller_reuse_min_guarantees"],
        lv["controller_reuse_min_screen_ms"]) for lv in F.values()},
      {(True, 10, 150)},
      "every sweep F arm has blame on and the store's screen gate at 150 ms")
check(F["full"], {**F["full"], **dict(G.SWEEP_K)["full-k1"], "novelty": True},
      "sweep F's full is full-k1 plus novelty")
for _n, _keys in G.FINAL_FEATURES:
    check({k: F[f"only-{_n}"][k] for k in _keys}, _keys, f"only-{_n} has {_n} on")
    check({k: F[f"no-{_n}"][k] for k in _keys}, {k: F["base"][k] for k in _keys},
          f"no-{_n} has {_n} at base's values")
    check({k: v for k, v in F[f"only-{_n}"].items() if F["base"][k] != v},
          {k: v for k, v in _keys.items() if F["base"][k] != v},
          f"only-{_n} differs from base in {_n}'s keys alone")
_toml = G.make_toml(F["base"])
check(("controller_reuse_min_guarantees = 10" in _toml,
       "controller_reuse_min_screen_ms = 150" in _toml), (True, True),
      "a sweep F config writes both store gates")
check("controller_reuse" in G.make_toml({}), False,
      "a config not overriding the store keys leaves them out")

# A default moved to on leaves the ablation arms that turn its feature off
# off: base, and the no-<f> arm of that feature.
O = dict(G.SWEEP_O)
check((O["base"]["blame_targeted_slots"], O["no-blame"]["blame_targeted_slots"],
       O["base"]["climb_output"], O["no-climb"]["climb_output"],
       F["base"]["climb_output"], F["no-climb"]["climb_output"]),
      (False,) * 6,
      "sweeps O and F turn blame and climb off in base and no-<f>")
check("blame_targeted_slots = false" in G.make_toml(O["no-blame"]), True,
      "sweep O's no-blame config writes blame off")

# A PSP run writes repair_N.psp beside a repair_N.fitness.json sidecar; the
# sidecars are not repairs, and the best total is read from them.
with tempfile.TemporaryDirectory() as tmp:
    _out = Path(tmp)
    for _k, _total in ((1, 0.5), (2, 0.75)):
        (_out / f"repair_{_k}.psp").write_text("{}\n")
        (_out / f"repair_{_k}.fitness.json").write_text(
            f'{{"total": {_total}}}\n')
    (_out / "run.json").write_text("{}\n")
    check(R.parse_repair_files(_out), (2, 0.75),
          "PSP repairs are counted by .psp file, best total from the sidecar")

# ── Staleness check ──────────────────────────────────────────────────────────

HEAD = "c38f582109c1c3ea7fa9b935a9a37f40f0fbba99"
FRESH = {"commit": HEAD, "commit_short": "c38f582", "dirty": "0"}

check(R.staleness_problems({"peredur": FRESH}, HEAD), [],
      "a clean binary at HEAD is not stale")
check(len(R.staleness_problems({"peredur": {**FRESH, "dirty": "1"}}, HEAD)), 1,
      "a dirty binary is stale")
check(len(R.staleness_problems(
          {"peredur": {"commit": "0" * 40, "commit_short": "0000000",
                       "dirty": "0"}}, HEAD)), 1,
      "a binary built from another commit is stale")
check(len(R.staleness_problems(
          {"peredur": {"commit": R.LEGACY_COMMIT,
                       "commit_short": R.LEGACY_COMMIT, "dirty": ""}}, HEAD)),
      1, "a binary that cannot report a commit is stale")
# Outside a git work tree there is nothing to compare against, so only the
# binary's own dirty/unknown state can condemn it.
check(R.staleness_problems({"peredur": FRESH}, None), [],
      "no working-tree HEAD means no mismatch to report")

# The manifest is per host: campaigns run on av2 and av3 at once and merge into
# one CSV, so a shared manifest name would have them overwrite each other.
mp = R.manifest_path(Path("experiments/results-ablate-tlsf.csv"))
assert mp.name.startswith("results-ablate-tlsf-manifest-"), mp
assert mp.suffix == ".json", mp
check(mp.parent, Path("experiments"), "manifest sits beside its CSV")

# ── Tooling errors ───────────────────────────────────────────────────────────

# A run that aborts on a scoring-tooling failure gets a row, so a resume does
# not re-run it; any other non-zero exit stays unrecorded, so a resume retries
# it. A stub stands in for the binary.
_STUBS = {
    "tooling": "echo 'fatal: scoring failed for 9 of 50 individuals "
               "(tolerating 7); the fitness tooling is broken' >&2; exit 1",
    "other": "echo 'fatal: cannot open input' >&2; exit 1",
    "segv": "kill -SEGV $$",
}
_spec_name = next(iter(R.SPECS))
_results = {}
_outcomes = {}
with tempfile.TemporaryDirectory() as _tmp:
    _tmp = Path(_tmp)
    _cfg = _tmp / "c.toml"
    _cfg.write_text("")
    _bin = R.PEREDUR_BIN
    try:
        for _name, _body in _STUBS.items():
            _stub = _tmp / f"peredur-{_name}"
            _stub.write_text(f"#!/bin/sh\n{_body}\n")
            _stub.chmod(0o755)
            R.PEREDUR_BIN = _stub
            _results[_name] = R.run_one(_cfg, "G", "mrs", _spec_name, 0, 60,
                                        _tmp, run_id=f"run-{_name}")
            _outcomes[_name] = json.loads(
                (_tmp / f"run-{_name}" / "harness.json").read_text())
    finally:
        R.PEREDUR_BIN = _bin
_row = _results["tooling"] or {}
check(_row.get("tooling_error"), 1,
      "a scoring-tooling abort is recorded with tooling_error = 1")
check(_row.get("best_relation"), R.TOOLING_ERROR_RELATION,
      "a scoring-tooling abort names itself in best_relation")
check((_row.get("found_repair"), _row.get("n_repairs")), (0, 0),
      "a scoring-tooling abort reports no repair")
check(set(_row) | {"sweep", "level_name", "level_value", "selection",
                   "weakening", "metric", "repair_mode", "commit", "dirty"},
      set(R.CSV_FIELDS), "a tooling-error row fills every CSV column")
check(_results["other"], None, "any other exit 1 stays unrecorded")
check(_results["segv"], None, "a crash stays unrecorded")
check({k: (v["outcome"], v["returncode"]) for k, v in _outcomes.items()},
      {"tooling": ("tooling-error", 1), "other": ("crash", 1),
       "segv": ("crash", -11)},
      "every run's directory records how the harness saw it end")

# The plan file lists every planned row, aliased and done ones included, in
# the CSV's own column names, so a close can match it against collected rows.
with tempfile.TemporaryDirectory() as _d:
    _manifest = Path(_d) / "results-manifest-av3.json"
    _runs = {("weighted", "wkoff", "log", "base", "J", "base", "fsm", 3):
             [("J", "base"), ("J", "alias")]}
    _plan = R.write_plan(_manifest, _runs,
                         lambda k, s, lv: (s, lv, *k[:4], k[6], k[7]))
    check(_plan.name, "results-plan-av3.csv", "the plan sits beside its manifest")
    with _plan.open() as _fh:
        _rows = list(csv.DictReader(_fh))
    check([(r["level_name"], r["selection"], r["spec"], r["seed"])
           for r in _rows],
          [("alias", "weighted", "fsm", "3"), ("base", "weighted", "fsm", "3")],
          "the plan holds one row per planned result row")
    check(set(R.PLAN_FIELDS) <= set(R.CSV_FIELDS), True,
          "the plan's columns are result-CSV columns")

print("ok: all factor-path round-trips pass")
