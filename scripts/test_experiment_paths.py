#!/usr/bin/env python3
"""Tests for run_experiments.py's profiles, resume key and provenance.

No pytest dependency: run it directly (``python scripts/test_experiment_paths.py``)
and it exits non-zero on the first failure. The commit-provenance columns are
the part worth guarding: a column that joins the resume or merge key makes
every finished row miss and re-runs a campaign that is already done.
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


# ── Profile invariants ───────────────────────────────────────────────────────

P = R.PROFILES

# No profile may read a scheme the binary rejects.
for name, prof in P.items():
    assert "nsga2-truncate" not in prof["schemes"], \
        f"{name} reads nsga2-truncate, which the binary rejects"

# merge_experiments derives its per-profile CSV and result-directory names from
# the basenames alone, and pull_source() rebuilds each path as
# experiments/<name> on the host. A profile writing anywhere deeper would be
# collected from the wrong place.
for name, prof in P.items():
    for key in ("results_csv", "results_dir"):
        check(prof[key].parent, R.EXPERIMENTS_DIR,
              f"{name}: {key} sits directly under experiments/")
check(M.PROFILE_CSVS["journal-subject"], "results-journal-subject.csv",
      "merge CSV for journal-subject")

# Every spec a profile names must resolve to an on-disk input, and every
# profile must cap every spec it runs (execute() indexes caps[spec]).
for name, prof in P.items():
    # A profile's schemes, weakenings and metrics name the directories it
    # reads, so one with no config there would exit "No configs found".
    for cell in ((sc, w, m) for sc in prof["schemes"]
                 for w in prof["weakenings"] for m in prof["metrics"]):
        assert any(prof["configs_dir"].joinpath(*cell).glob("sweep_*.toml")), \
            f"{name}: no configs under {'/'.join(cell)}"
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
# The GR(1) set is the SYNTECH folders alone: no forklift file runs in it.
for s in R.PROFILES["journal-spectra"]["specs"]:
    assert R.SPECS[s]["input"].relative_to(R.SYNTECH_DIR).parts[0] \
        .startswith("SYNTECH"), f"journal-spectra: {s} is not a SYNTECH file"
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
# a path that is not a binary at all. Both must read as UNKNOWN_COMMIT rather
# than raising, since the staleness check is what turns that into a refusal.
missing = R.binary_version(Path("/nonexistent/peredur"))
check(missing["commit"], R.UNKNOWN_COMMIT, "absent binary reads as unknown")

# The provenance columns are recorded but never keyed on: the same run
# recorded by two binaries is one cell.
for f in ("commit", "dirty"):
    assert f in R.CSV_FIELDS, f"{f} missing from CSV_FIELDS"
    assert f not in M.KEY_FIELDS, f"{f} must not be a merge key field"

# ... and the merge key must be blind to it: the same run recorded by two
# binaries is one row, not two.
row = {"sweep": "C", "level_name": "default", "selection": "nsga2-apportion",
       "weakening": "wkoff", "metric": "log", "repair_mode": "mono",
       "spec": "lift", "seed": "3"}
check(M.key_of({**row, "commit": "c38f582", "dirty": "0"}),
      M.key_of(row), "merge key ignores the commit columns")


# A row appended with CSV_FIELDS resumes: load_done_set keys it as the
# runner's row_key does, with the repair mode every row records.
with tempfile.TemporaryDirectory() as tmp:
    results_csv = Path(tmp) / "results.csv"
    R.append_row(results_csv, {**row, "level_value": "default",
                               "found_repair": "0", "n_repairs": "0",
                               "best_fitness": "", "best_relation": "none",
                               "implies_ideal": "0", "n_implies": "0",
                               "wall_time_s": "1.0", "timed_out": "0",
                               "n_dropped": "0", "compare_timed_out": "0",
                               "tooling_error": "0", "commit": "c38f582",
                               "dirty": "0"},
                 R.CSV_FIELDS)
    with open(results_csv, newline="") as f:
        check(next(csv.reader(f)), R.CSV_FIELDS, "the CSV header is CSV_FIELDS")
    check(R.load_done_set(results_csv),
          {("C", "default", "nsga2-apportion", "wkoff", "log", R.REPAIR_MODE,
            "lift", 3)},
          "load_done_set keys a row by every factor column")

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
          {"peredur": {"commit": R.UNKNOWN_COMMIT,
                       "commit_short": R.UNKNOWN_COMMIT, "dirty": ""}}, HEAD)),
      1, "a binary that cannot report a commit is stale")
# Outside a git work tree there is nothing to compare against, so only the
# binary's own dirty/unknown state can condemn it.
check(R.staleness_problems({"peredur": FRESH}, None), [],
      "no working-tree HEAD means no mismatch to report")

# The manifest is per host: campaigns run on av2 and av3 at once and merge into
# one CSV, so a shared manifest name would have them overwrite each other.
mp = R.manifest_path(Path("experiments/results-ablate-tlsf.csv"))
assert mp.name.startswith("results-ablate-tlsf-manifest-"), mp
# Two profiles that append to one CSV keep a manifest and a plan each.
mp = R.manifest_path(Path("experiments/results-ablate-tlsf.csv"), "slow")
assert mp.name.startswith("results-ablate-tlsf-slow-manifest-"), mp

# The journal's quick and slow subjects split its subjects, into one tree and
# CSV, and no canary profile shares a tree with the evaluation.
P = R.PROFILES
quick, slow = P["journal-subject-quick"], P["journal-subject-slow"]
assert sorted(quick["specs"] + slow["specs"]) == sorted(
    P["journal-subject"]["specs"])
assert not set(quick["specs"]) & set(slow["specs"])
for key in ("results_dir", "results_csv", "configs_dir", "levels"):
    assert quick[key] == slow[key] == P["journal-subject"][key], key
assert quick["launch"] != slow["launch"]
assert all(R.REGISTRY_SECONDS[n] < R.QUICK_SUBJECT_S for n in quick["specs"])
saved, R.REGISTRY_SECONDS[quick["specs"][0]] = (
    R.REGISTRY_SECONDS[quick["specs"][0]], None)
assert quick["specs"][0] in R.journal_subjects(quick=False), (
    "a subject the probe has not timed is slow")
R.REGISTRY_SECONDS[quick["specs"][0]] = saved
assert R.canary_sample(["a", "b", "c"], 2) == R.canary_sample(
    ["c", "b", "a"], 2)
canary = {n: p for n, p in P.items() if n.startswith("journal-canary-")}
assert len(canary) == 5 and all(p["specs"] for p in canary.values())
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

print("ok: all run_experiments checks pass")
