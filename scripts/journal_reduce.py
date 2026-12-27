#!/usr/bin/env python3
"""Reduce the journal campaign's run directories to one row per run.

usage: journal_reduce.py --out DIR [options] TREE...
       journal_reduce.py --check-inputs [options] TREE...

Each TREE is a collected results directory of one journal profile,
experiments/results-journal-<tag>/ in PEREDUR, holding one directory per
(arm, specification, seed) named as run_experiments.py names it
(sweep_J_<arm>_<scheme>_wkoff_log_<spec>_seed<NN>). The corpus of a run is
the tree's <tag> (subject, seeded, spectra, spectra-seeded, pilot).
The harness CSV of the tree, results-journal-<tag>.csv beside it, is read
when present; --results-csv names it elsewhere, under the same file name, since
the name gives the corpus its rows belong to.

What each column of runs.csv reads (EVALUATION.md "Arms" and "Measures"):

  found_10s, found_100s
      accumulated/index.tsv: a row (a gate-passing candidate) with elapsed_s
      at most 10 or 100. The climb cannot add the first repair, so the
      climb-free reading is the same.
  found_end
      run.json n_repairs > 0. A run the harness killed at the cap has no
      run.json, or a stats-only one (stopped_by killed) read as none, and
      counts by what its accumulator held when killed, the rule AuRUS's
      killed runs are counted by too.
  n_out, n_out_noclimb
      run.json n_repairs (accumulated/maximal.tsv for a killed run), and the
      rows of accumulated/maximal-preclimb.tsv, the climb-free output. An
      arm with the climb off reads the same in both, and so does a run
      killed in its search, which wrote no pre-climb listing.
  wall_s, wall_noclimb_s
      run.json wall_s (the harness's wall_time_s for a killed run), and
      wall_s - climb.wall_s - finish_wait_post_climb_s (schema 91). A run
      killed in its climb reads the end of its search, from the time it
      wrote its pre-climb listing (common.search_end_s), empty when that
      cannot be read; one killed in its search reads its wall_s.
  n_gated, n_gated_climb
      index.tsv rows of the search (generation <= generations_run, from the
      stats-only run.json of a run killed in its climb) and all rows: the output before
      the maximality filter.
  stream_cpu_s, comparisons
      implication.stream_cpu_s (schema 92) and implication.comparisons: the
      maximality filter's cost.
  front_realizable, front_gutted
      run.json final_front: the weaker-copies count of RQ3's removal
      paragraph is gutted over realizable, on the arms without removal.
  status, end_reason
      status is done, cap, tooling-error, crash or unknown (no run.json,
      and neither harness.json nor a harness row to tell a cap from a
      crash). host is harness.json's, empty for a tree from before it. end_reason is empty for a
      run that found a repair, and otherwise status, or for a finished run
      budget (no realisable member on the final front), budget-gated
      (realisable members, none through the output gate) or stopped-<x> for
      any stopped_by other than individuals.
  syn_median, sem_median, hv (and *_noclimb)
      scripts/closeness.py's scores, given by --closeness.
      PEREDUR's run files carry no closeness score. hv is the area of the
      unit square the run's output dominates in (synsim, semsim) from
      (0, 0); 0 for a run with no repair, empty while any output repair is
      unscored. The climb-free reading scores maximal-preclimb.tsv's files;
      closeness.py reads only maximal.tsv, so run it also on each run's
      scripts/climb_free.py rebuild, under the run's own directory name.
  recovered, recovered_noclimb, first_ideal_s, first_ideal_noclimb_s
      --curves: the recovery-curves.csv that scripts/journal_recovery.py
      writes (language, arm, spec, seed, search_s, wall_s, first_search_s,
      first_s), built from score_curves.py --summary's
      time_to_first_ideal_repair on each run (first_s) and on its
      climb_free.py rebuild (first_search_s). implies_ideal is the
      harness's own compare of the climbed output, kept as a cross-check.

Per-subject measures, written beside runs.csv when their inputs are given:

  strength.csv   --pooled CORPUS=DIR: DIR/strength/accepted-share.csv,
                 written by pooled_reduce.py --strength in a reduce phase
                 (subject, arm, frontier, words, accepted_share: the median
                 accepted-trace share over the arm's frontier, the union of
                 its runs' maximal sets; lower is stronger).
  diversity.csv  the same DIR/ball-radii-pooled/pooled.csv, written by
                 pooled_reduce.py --pooled-balls, with --design naming each
                 contrast's arms a and b (pooled_design.py's design.toml;
                 one per corpus, as they share contrast names).
  validity.csv   --validity: a screen.tsv (tool, id, repair, status,
                 wellsep, vacuous), as scripts/aurus_screen.py writes it for
                 AuRUS and the GR(1) tools' screen writes it for theirs.

An arm level ending in -preclimb in a pooled pass is the climb-free reading
of the arm it names, pooled from climb_free.py rebuilds.

--check-inputs lists every measure and the share of runs whose inputs are
present, and exits 1 when any measure lacks an input.
"""
from __future__ import annotations

import argparse
from collections import defaultdict
import csv
import json
import re
import statistics
import sys
from pathlib import Path

from common import finished_manifest, killed_manifest, search_end_s

ARMS = ("plus-novelty", "plus-remove", "scalarised", "ladder", "random",
        "base", "full")
# The arms with the climb off in arms.toml; a run without run.json reads its
# climb from here.
NO_CLIMB = {"ladder", "scalarised", "random"}
SCHEMES = ("nsga2-apportion", "weighted", "random")
RUN_DIR = re.compile(
    r"^sweep_(?P<sweep>[A-Z]+)_(?P<arm>%s)_(?P<scheme>%s)(?:_wkoff)?(?:_log)?"
    r"_(?P<spec>.+)_seed(?P<seed>\d+)$"
    % ("|".join(map(re.escape, ARMS)), "|".join(map(re.escape, SCHEMES))))
TREE = re.compile(r"^results-journal-(?P<tag>.+)$")
# run_experiments.py's: a fatal scoring failure, and the dropped count.
TOOLING_ERROR = re.compile(
    r"^fatal: scoring failed for \d+ of \d+ individuals", re.MULTILINE)
DROPPED = re.compile(r"^(\d+) individual\(s\) dropped", re.MULTILINE)
EXTENSIONS = {".tlsf": "tlsf", ".json": "fretish", ".psp": "psp",
              ".spectra": "spectra"}
BUDGETS = (10, 100)
CAP_S = 7200
WAIT_SCHEMA = 91
CPU_SCHEMA = 92
# pooled_reduce.py --strength's table, under a pooled pass's output.
STRENGTH_CSV = Path("strength") / "accepted-share.csv"
# The recovery CSV's arm names for the factorial (plot_recovery.py's).
CURVE_ARMS = {"+novelty": "plus-novelty", "+remove": "plus-remove"}

FIELDS = [
    "language", "corpus", "origin", "spec", "id", "cluster", "arm", "scheme",
    "seed", "run_dir", "schema", "commit", "climb", "status", "stopped_by",
    "timed_out", "host", "tooling_error", "n_dropped", "input_screen", "end_reason",
    "found_10s", "found_100s", "found_end", "first_repair_s",
    "n_out", "n_out_noclimb", "n_gated", "n_gated_climb",
    "wall_s", "wall_noclimb_s", "climb_wall_s", "stream_cpu_s", "comparisons",
    "front_realizable", "front_gutted",
    "n_scored", "syn_median", "sem_median", "hv",
    "n_scored_noclimb", "syn_median_noclimb", "sem_median_noclimb",
    "hv_noclimb",
    "implies_ideal", "recovered", "recovered_noclimb", "first_ideal_s",
    "first_ideal_noclimb_s",
]


def hypervolume(points):
    """Area of [0, 1]^2 dominated by points from the reference (0, 0)."""
    pts = sorted(((min(max(x, 0.0), 1.0), min(max(y, 0.0), 1.0))
                  for x, y in points), reverse=True)
    area, top = 0.0, 0.0
    for i, (x, y) in enumerate(pts):
        top = max(top, y)
        area += (x - (pts[i + 1][0] if i + 1 < len(pts) else 0.0)) * top
    return area


def read_listing(path):
    if not path.exists():
        return None
    return [ln for ln in path.read_text().splitlines() if ln and ln != "file"]


def read_index(path):
    if not path.exists():
        return None
    rows = []
    for line in path.read_text().splitlines():
        parts = line.split("\t")
        if len(parts) == 3 and parts[0] != "file":
            rows.append((parts[0], int(parts[1]), float(parts[2])))
    return rows


def stem(name):
    for ext in (".tlsf", ".json", ".psp", ".spectra"):
        if name.endswith(ext):
            return name[:-len(ext)]
    return name


def dig(d, *keys):
    for k in keys:
        if not isinstance(d, dict) or k not in d:
            return None
        d = d[k]
    return d


def fmt(v):
    if v is None:
        return ""
    if isinstance(v, bool):
        return int(v)
    if isinstance(v, float):
        return round(v, 6)
    return v


class Registry:
    """examples/registry/*.csv, matched by input path, then by name."""

    def __init__(self, directory, peredur=None):
        self.by_path, self.by_id = {}, {}
        self.rows = []
        for listing in sorted(Path(directory).glob("*.csv")) if directory \
                else []:
            with open(listing, newline="") as handle:
                self.rows += list(csv.DictReader(handle))
        for r in self.rows:
            # A path can carry an excluded duplicate; the live row wins.
            if r["path"] and (r["path"] not in self.by_path
                              or r["role"] != "excluded"):
                self.by_path[r["path"]] = r
            self.by_id.setdefault((r["language"], r["id"]), r)
        self.peredur = Path(peredur) if peredur else None
        self._specs = None

    def spec_input(self, spec):
        """The input path run_experiments.py gives spec, relative to the
        PEREDUR root, or None without --peredur."""
        if self.peredur is None:
            return None
        if self._specs is None:
            sys.path.insert(0, str(self.peredur / "scripts"))
            import run_experiments  # noqa: E402
            self._specs = {n: s["input"] for n, s in
                           run_experiments.SPECS.items()}
        path = self._specs.get(spec)
        if path is None:
            return None
        try:
            return Path(path).resolve().relative_to(
                self.peredur.resolve()).as_posix()
        except ValueError:
            return str(path)

    def relative(self, input_path):
        """A run's input path as the registry keys it: relative to the
        PEREDUR root. run.json records it absolute, under the root of the
        host that ran it; a gathered run's root is another host's, so a path
        outside this root keeps its part from the last examples/ on."""
        path = Path(input_path)
        if not path.is_absolute():
            return path.as_posix()
        if self.peredur is not None:
            try:
                return path.resolve().relative_to(
                    self.peredur.resolve()).as_posix()
            except ValueError:
                pass
        parts = path.parts
        if "examples" in parts:
            last = len(parts) - 1 - parts[::-1].index("examples")
            return Path(*parts[last:]).as_posix()
        return path.as_posix()

    def lookup(self, spec, input_path):
        """(registry row or None, input path or None)."""
        if input_path is None:
            input_path = self.spec_input(spec)
        if input_path is not None:
            input_path = self.relative(input_path)
        if input_path is not None and input_path in self.by_path:
            return self.by_path[input_path], input_path
        m = re.match(r"^reg-([a-z]+)-(.+)$", spec)
        if m and (m.group(1), m.group(2)) in self.by_id:
            return self.by_id[m.group(1), m.group(2)], input_path
        hits = [r for (lang, i), r in self.by_id.items() if i == spec]
        return (hits[0] if len(hits) == 1 else None), input_path

    def seed_cluster(self, input_path):
        """A seeded mutant's cluster from seed.json beside its input."""
        if self.peredur is None or input_path is None:
            return None
        seed = self.peredur / Path(input_path).parent / "seed.json"
        if seed.exists():
            return json.loads(seed.read_text()).get("cluster")
        return None

    def origin(self, row):
        """native or translated; a seeded mutant takes its base's."""
        if row is None:
            return ""
        if row["translation_of"]:
            return "translated"
        if row["base"]:
            base = self.by_path.get(row["base"])
            if base is not None and base["translation_of"]:
                return "translated"
            if base is None and row["language"] != "tlsf":
                return ""
        return "native"


def read_harness(paths):
    """Harness rows keyed by (corpus, arm, scheme, spec, seed). The corpus
    is the CSV's <tag> in results-journal-<tag>.csv, as corpus_of reads a
    tree's, so two corpora that share a subject id keep their own rows."""
    rows = {}
    for path in paths:
        corpus = corpus_of(Path(path).with_suffix(""))
        with open(path, newline="") as handle:
            for r in csv.DictReader(handle):
                key = (corpus, r["level_name"], r["selection"], r["spec"],
                       int(r["seed"]))
                rows[key] = r
    return rows


def read_closeness(paths):
    """closeness.py rows keyed by (run directory name, repair stem)."""
    scores = {}
    for path in paths:
        with open(path, newline="") as handle:
            for r in csv.DictReader(handle):
                if r["tool"] != "peredur":
                    continue
                key = (Path(r["run"].rstrip("/")).name, r["repair"])
                scores[key] = (None if r["error"] else
                               (float(r["f_synsim"]), float(r["f_semsim"])))
    return scores


def read_curves(paths):
    """recovery-curves.csv rows keyed by (arm, spec, seed)."""
    rows = {}
    for path in paths:
        with open(path, newline="") as handle:
            for r in csv.DictReader(handle):
                arm = CURVE_ARMS.get(r["arm"], r["arm"])
                rows[arm, r["spec"], int(r["seed"])] = r
    return rows


def closeness_of(run_name, listing, scores):
    """(n scored, syn median, sem median, hv) over a listing's repairs."""
    if listing is None or scores is None:
        return None, None, None, None
    if not listing:
        return 0, None, None, 0.0
    got = [scores.get((run_name, stem(f))) for f in listing]
    ok = [g for g in got if g is not None]
    if not ok:
        return 0, None, None, None
    syn = statistics.median(s for s, _ in ok)
    sem = statistics.median(s for _, s in ok)
    hv = hypervolume(ok) if len(ok) == len(listing) else None
    return len(ok), syn, sem, hv


def reduce_run(run, corpus, registry, harness, scores, curves):
    m = RUN_DIR.match(run.name)
    arm, scheme, spec, seed = (m.group("arm"), m.group("scheme"),
                               m.group("spec"), int(m.group("seed")))
    # A run killed at the cap is read as one with no run.json, its stats-only
    # manifest unread.
    manifest = finished_manifest(run)
    stats = killed_manifest(run)
    log = (run / "run.log").read_text(errors="replace") \
        if (run / "run.log").exists() else ""
    hrow = (harness.get((corpus, arm, scheme, spec, seed))
            if harness else None)
    # harness.json is the run directory's own record of how the harness saw
    # the run end and on which host; older trees lack it.
    hjson = (json.loads((run / "harness.json").read_text())
             if (run / "harness.json").exists() else None)
    houtcome = hjson.get("outcome") if hjson else None
    index = read_index(run / "accumulated" / "index.tsv")
    maximal = read_listing(run / "accumulated" / "maximal.tsv")
    preclimb = read_listing(run / "accumulated" / "maximal-preclimb.tsv")

    input_path = manifest.get("input") if manifest else None
    reg, input_path = registry.lookup(spec, input_path)
    language = reg["language"] if reg else ""
    if not language and input_path:
        language = EXTENSIONS.get(Path(input_path).suffix, "")
    cluster = (reg["cluster"] if reg else None) or \
        registry.seed_cluster(input_path) or ""

    climb = (bool(dig(manifest, "config", "filters", "climb_output"))
             if manifest else arm not in NO_CLIMB)
    tooling = bool(TOOLING_ERROR.search(log)) or \
        (hrow is not None and hrow.get("tooling_error") == "1")
    timed_out = (hrow is not None and hrow.get("timed_out") == "1") or \
        houtcome == "timeout"
    tooling = tooling or houtcome == "tooling-error"
    if manifest is not None:
        status = "done"
    elif tooling:
        status = "tooling-error"
    elif timed_out:
        status = "cap"
    elif houtcome == "crash":
        status = "crash"
    elif harness and hrow is None:
        status = "crash"
    else:
        status = "unknown"

    rows = index or []
    # A run killed in its search may have rows of a generation it did not
    # finish, so only one killed in its climb splits its rows.
    gens = (manifest or (stats if preclimb is not None else None)
            or {}).get("generations_run")
    search = [r for r in rows if gens is None or r[1] <= gens]
    first = min((r[2] for r in rows), default=None)
    found = {t: int(first is not None and first <= t) for t in BUDGETS}
    if manifest is not None:
        found_end = int(manifest["n_repairs"] > 0)
        n_out = manifest["n_repairs"]
    else:
        found_end = int(bool(rows))
        n_out = len(maximal) if maximal is not None else (0 if not rows
                                                         else None)
    # A run killed in its search wrote no pre-climb listing, and one killed
    # in its climb did.
    if not climb:
        n_out_noclimb = n_out
    elif preclimb is not None:
        n_out_noclimb = len(preclimb)
    elif manifest is None or n_out == 0:
        n_out_noclimb = n_out
    else:
        n_out_noclimb = None

    if manifest is not None:
        wall = manifest["wall_s"]
    elif hrow is not None and hrow.get("wall_time_s"):
        wall = float(hrow["wall_time_s"])
    else:
        wall = None
    climb_wall = dig(manifest, "climb", "wall_s")
    if not climb or (manifest is None and preclimb is None):
        wall_noclimb = wall
    elif manifest is None:
        wall_noclimb = search_end_s(run)
    elif manifest.get("schema_version", 0) >= WAIT_SCHEMA:
        wall_noclimb = (wall - (climb_wall or 0.0)
                        - manifest["finish_wait_post_climb_s"])
    else:
        wall_noclimb = None

    end_reason = ""
    if not found_end:
        if status != "done":
            end_reason = status
        elif manifest.get("stopped_by") != "individuals":
            end_reason = f"stopped-{manifest.get('stopped_by')}"
        elif (dig(manifest, "final_front", "realizable") or 0) > 0:
            end_reason = "budget-gated"
        else:
            end_reason = "budget"

    with_climb = closeness_of(run.name, maximal if manifest is None or
                              n_out else [], scores)
    no_climb = closeness_of(run.name, (preclimb if climb and preclimb
                                       is not None else maximal)
                            if n_out_noclimb else
                            ([] if n_out_noclimb == 0 else None), scores)

    crow = curves.get((arm, spec, seed)) if curves is not None else None
    seeded = corpus.endswith("seeded")

    def rec(field):
        if crow is None:
            return None
        return int(crow[field] != "")

    row = {
        "language": language, "corpus": corpus,
        "origin": registry.origin(reg) if language not in ("spectra", "")
        else ("native" if language == "spectra" else ""),
        "spec": spec, "id": reg["id"] if reg else "", "cluster": cluster,
        "arm": arm, "scheme": scheme, "seed": seed, "run_dir": run.name,
        "schema": manifest.get("schema_version") if manifest else None,
        "commit": manifest.get("commit_short") if manifest else None,
        "climb": int(climb), "status": status,
        "stopped_by": manifest.get("stopped_by") if manifest else None,
        "timed_out": (int(timed_out) if hrow is not None or hjson
                      else None),
        "host": hjson.get("host") if hjson else None,
        "tooling_error": int(tooling),
        "n_dropped": (int(DROPPED.search(log).group(1))
                      if DROPPED.search(log) else 0),
        "input_screen": manifest.get("input_screen") if manifest else None,
        "end_reason": end_reason,
        "found_10s": found[10], "found_100s": found[100],
        "found_end": found_end, "first_repair_s": first,
        "n_out": n_out, "n_out_noclimb": n_out_noclimb,
        "n_gated": len(search), "n_gated_climb": len(rows),
        "wall_s": wall, "wall_noclimb_s": wall_noclimb,
        "climb_wall_s": climb_wall,
        "stream_cpu_s": dig(manifest, "implication", "stream_cpu_s"),
        "comparisons": dig(manifest, "implication", "comparisons"),
        "front_realizable": dig(manifest, "final_front", "realizable"),
        "front_gutted": dig(manifest, "final_front", "gutted"),
        "n_scored": with_climb[0], "syn_median": with_climb[1],
        "sem_median": with_climb[2], "hv": with_climb[3],
        "n_scored_noclimb": no_climb[0], "syn_median_noclimb": no_climb[1],
        "sem_median_noclimb": no_climb[2], "hv_noclimb": no_climb[3],
        "implies_ideal": (int(hrow["implies_ideal"]) if seeded and hrow and
                          hrow.get("compare_timed_out") != "1" and
                          not tooling else None),
        "recovered": rec("first_s") if seeded else None,
        "recovered_noclimb": rec("first_search_s") if seeded else None,
        "first_ideal_s": (float(crow["first_s"]) if seeded and crow and
                          crow["first_s"] else None),
        "first_ideal_noclimb_s": (float(crow["first_search_s"])
                                  if seeded and crow and
                                  crow["first_search_s"] else None),
    }
    return row, {"manifest": manifest, "index": index, "maximal": maximal,
                 "preclimb": preclimb, "hrow": hrow, "crow": crow,
                 "run": run, "reg": reg}


def run_dirs(tree):
    return sorted(d for d in Path(tree).iterdir()
                  if d.is_dir() and RUN_DIR.match(d.name))


def corpus_of(tree):
    """The corpus a results tree holds: results-journal-<corpus>, where the
    pilot's results-journal-pilot-<corpus> trees name the same corpora."""
    m = TREE.match(Path(tree).name)
    tag = m.group("tag") if m else Path(tree).name
    return tag.removeprefix("pilot-")


def harness_csvs(trees, given):
    if given:
        return [Path(p) for p in given]
    found = []
    for tree in trees:
        sibling = Path(tree).parent / f"{Path(tree).name}.csv"
        if sibling.exists():
            found.append(sibling)
    return found


def read_pooled(specs):
    """{corpus: Path} from CORPUS=DIR arguments."""
    out = {}
    for spec in specs or []:
        corpus, _, path = spec.partition("=")
        out[corpus] = Path(path)
    return out


def design_contrasts(paths):
    """{contrast name: (a level, b level)} from pooled design.toml files.
    The designs of several corpora share their contrast names."""
    if isinstance(paths, (str, Path)):
        paths = [paths]
    out = {}
    for path in paths or []:
        out.update(design_contrasts_of(path))
    return out


def design_contrasts_of(path):
    text = Path(path).read_text()
    try:
        import tomllib
    except ModuleNotFoundError:
        try:  # Python 3.10: tomli, which -I hides when it is a user install
            import tomli as tomllib
        except ModuleNotFoundError:
            tomllib = None
    if tomllib is None:
        # The contrasts are inline tables, as pooled_design.py documents.
        found = []
        for table in re.findall(r"\{[^{}]*\bname\s*=[^{}]*\}", text):
            keys = dict(re.findall(r'\b(name|a|b)\s*=\s*"([^"]*)"', table))
            found.append(keys)
    else:
        found = [c for group in tomllib.loads(text).get("groups", [])
                 for c in group.get("contrasts", [])]
    # A level is what follows the scheme; the arm `aurus` has no scheme.
    return {c["name"]: (c["a"].split("/", 1)[-1], c["b"].split("/", 1)[-1])
            for c in found}


def reading(level):
    """(arm, reading) of a pooled arm level: -preclimb names the climb-free
    reading."""
    if level.endswith("-preclimb"):
        return level[:-len("-preclimb")], "noclimb"
    return level, ("noclimb" if level in NO_CLIMB else "climb")


def strength_rows(pooled):
    rows = []
    for corpus, directory in pooled.items():
        path = directory / STRENGTH_CSV
        if not path.exists():
            continue
        with open(path, newline="") as handle:
            for r in csv.DictReader(handle):
                arm, read = reading(r["arm"].rsplit("/", 1)[-1])
                rows.append({"corpus": corpus, "spec": r["subject"],
                             "arm": arm, "reading": read,
                             "frontier": r["frontier"], "words": r["words"],
                             "accepted_share": r["accepted_share"]})
    return rows


def diversity_rows(pooled, contrasts):
    rows = []
    for corpus, directory in pooled.items():
        path = directory / "ball-radii-pooled" / "pooled.csv"
        if not path.exists():
            continue
        with open(path, newline="") as handle:
            for r in csv.DictReader(handle):
                if r["contrast"] not in contrasts:
                    continue
                a, b = contrasts[r["contrast"]]
                (arm_a, read_a), (arm_b, read_b) = reading(a), reading(b)
                rows.append({"corpus": corpus, "spec": r["subject"],
                             "contrast": r["contrast"], "a": arm_a,
                             "a_reading": read_a, "b": arm_b,
                             "b_reading": read_b, "k": r["k"], "n": r["n"],
                             "b_in_a": r["b_in_a"], "a_in_b": r["a_in_b"],
                             "ctrl_a": r["ctrl_a"], "ctrl_b": r["ctrl_b"]})
    return rows


def validity_rows(paths):
    by = {}
    for path in paths or []:
        with open(path, newline="") as handle:
            for r in csv.DictReader(handle, delimiter="\t"):
                if r["tool"] == "original" or r["status"] != "screened":
                    continue
                key = (r["tool"], r["id"])
                n, valid, undecided = by.get(key, (0, 0, 0))
                ok = r["wellsep"] == "yes" and r["vacuous"] == "no"
                und = "undecided" in (r["wellsep"], r["vacuous"])
                by[key] = (n + 1, valid + ok, undecided + und)
    return [{"tool": t, "id": i, "repairs": n, "valid": v, "undecided": u,
             "valid_share": round(v / n, 6) if n else ""}
            for (t, i), (n, v, u) in sorted(by.items())]


def write_csv(path, fields, rows):
    with open(path, "w", newline="") as handle:
        writer = csv.DictWriter(handle, fieldnames=fields)
        writer.writeheader()
        for r in rows:
            writer.writerow({k: fmt(r.get(k)) for k in fields})


# --check-inputs ------------------------------------------------------------

def check(reduced, args, pooled, contrasts):
    """One line per measure: which runs have its inputs."""
    runs = [extra for _, extra in reduced]
    rows = [row for row, _ in reduced]
    total = len(runs)
    lines = []

    def line(measure, need, have, applicable, note=""):
        if applicable == 0:
            state = "n/a"
        elif have == applicable:
            state = "OK"
        elif have == 0:
            state = "MISSING"
        else:
            state = "PARTIAL"
        lines.append((state, measure, f"{have}/{applicable}", need, note))

    done = [e for e in runs if e["manifest"] is not None]
    nomani = [e for e in runs if e["manifest"] is None]
    # A run without run.json never reached the climb.
    climbing = [e for e, r in zip(runs, rows)
                if r["climb"] and e["manifest"] is not None]
    killed = [e for e in nomani if e["index"]]
    seeded = [r for r in rows if r["corpus"].endswith("seeded")]
    schema = lambda e: (e["manifest"] or {}).get("schema_version", 0)  # noqa

    line("run directories parsed", "sweep_J_<arm>_<scheme>_..._seedNN",
         total, total)
    line("language and cluster", "registry row (or seed.json)",
         sum(1 for r in rows if r["language"] and r["cluster"]), total,
         "SYNTECH files have no cluster in the registry"
         if any(r["language"] == "spectra" and not r["cluster"]
                for r in rows) else "")
    line("origin (native/translated)", "registry translation_of, base",
         sum(1 for r in rows if r["origin"]), total)
    line("harness row", "results-journal-<tag>.csv",
         sum(1 for e in runs if e["hrow"] is not None), total,
         "tells a cap from a crash, and gives timed_out, tooling_error")
    hosts = defaultdict(set)
    for r in rows:
        if r["host"]:
            hosts[(r["language"], r["corpus"], r["spec"], r["seed"])].add(
                r["host"])
    line("host (harness.json)", "<run>/harness.json",
         sum(1 for r in rows if r["host"]), total,
         f"{sum(1 for h in hosts.values() if len(h) > 1)} (subject, seed) "
         "pair(s) ran on more than one host, which breaks the wall-time "
         "pairing" if any(len(h) > 1 for h in hosts.values()) else "")
    line("found-repair at 10 s, 100 s", "accumulated/index.tsv",
         sum(1 for e, r in zip(runs, rows)
             if e["index"] is not None or r["n_out"] == 0), total)
    line("found-repair at the end", "run.json n_repairs, or index.tsv "
         "for a killed run", sum(1 for r in rows if r["status"] != "unknown"),
         total, "a run with neither run.json nor a harness row may still "
         "be running, or crashed before the CSV existed")
    line("end reason of a run with no repair", "run.json stopped_by, "
         "final_front; harness row for runs without run.json",
         sum(1 for r in rows if r["found_end"] or r["end_reason"]
             not in ("", "unknown")), total)
    line("output size with the climb", "run.json n_repairs",
         sum(1 for r in rows if r["n_out"] is not None), total,
         f"{len(killed)} run(s) without run.json read maximal.tsv "
         "as it stood when killed" if killed else "")
    line("output size without the climb",
         "accumulated/maximal-preclimb.tsv (schema 91)",
         sum(1 for e in climbing if e["preclimb"] is not None
             or (e["manifest"] or {}).get("n_repairs") == 0), len(climbing))
    line("wall time", "run.json wall_s, or harness wall_time_s",
         sum(1 for r in rows if r["wall_s"] is not None), total)
    line("climb-free wall time", "climb.wall_s, finish_wait_post_climb_s "
         "(schema 91)", sum(1 for e in climbing if schema(e) >= WAIT_SCHEMA),
         len(climbing))
    line("maximality filter cost", "implication.stream_cpu_s (schema 92)",
         sum(1 for e in done if schema(e) >= CPU_SCHEMA), len(done))
    line("weaker copies", "run.json final_front",
         sum(1 for e in done if dig(e["manifest"], "final_front",
                                    "realizable") is not None), len(done))
    # Every language writes the sidecars: tlsf::write_slots for TLSF and
    # Spectra, write_structured_slots for FRETish and PSP.
    def sidecars(languages):
        have = [e for e, r in zip(runs, rows)
                if r["language"] in languages and r["n_out"]]
        return sum(1 for e in have
                   if (e["run"] / "original.slots.tsv").exists()
                   and all((e["run"] / "accumulated" /
                            (stem(f) + ".slots.tsv")).exists()
                           for f in (e["maximal"] or []))), len(have)

    line("closeness sidecars (TLSF, Spectra)", "accumulated/<repair>"
         ".slots.tsv, original.slots.tsv", *sidecars(("tlsf", "spectra")))
    line("closeness sidecars (FRETish, PSP)", "the same",
         *sidecars(("fretish", "psp")))
    line("closeness and hypervolume (climb)", "--closeness "
         "(closeness.py on the run directories)",
         sum(1 for r in rows if r["hv"] is not None), total)
    line("closeness and hypervolume (no climb)", "--closeness "
         "(closeness.py on the climb_free.py rebuilds)",
         sum(1 for r in rows if r["hv_noclimb"] is not None), total)
    line("recovery", "--curves (journal_recovery.py's CSV)",
         sum(1 for r in seeded if r["recovered"] is not None), len(seeded),
         "the harness's implies_ideal covers the climbed output only"
         if seeded else "")
    corpora = sorted({r["corpus"] for r in rows})
    line("strength", f"--pooled CORPUS=DIR: {STRENGTH_CSV.as_posix()}",
         sum(1 for c in corpora if c in pooled and
             (pooled[c] / STRENGTH_CSV).exists()),
         len(corpora))
    line("diversity", "--pooled DIR: ball-radii-pooled/pooled.csv, "
         "--design", sum(1 for c in corpora if c in pooled and contrasts and
                         (pooled[c] / "ball-radii-pooled" / "pooled.csv")
                         .exists()), len(corpora))
    line("AuRUS validity", "--validity screen.tsv",
         len(args.validity or []), 1)
    width = max(len(m) for _, m, _, _, _ in lines)
    for state, measure, count, need, note in lines:
        print(f"{state:8} {measure:{width}}  {count:>9}  {need}"
              + (f"\n{'':8} {'':{width}}  {'':>9}  note: {note}"
                 if note else ""))
    return 1 if any(s in ("MISSING", "PARTIAL") for s, *_ in lines) else 0


def main(argv=None):
    ap = argparse.ArgumentParser(
        description=__doc__.split("\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("trees", nargs="+", type=Path)
    ap.add_argument("--out", type=Path, help="directory for runs.csv")
    ap.add_argument("--check-inputs", action="store_true")
    ap.add_argument("--registry", type=Path,
                    help="examples/registry (default: PEREDUR's)")
    ap.add_argument("--peredur", type=Path,
                    help="the PEREDUR checkout the campaign ran from "
                         "(default: this script's)")
    ap.add_argument("--results-csv", nargs="*", default=None)
    ap.add_argument("--closeness", nargs="*", default=[])
    ap.add_argument("--curves", nargs="*", default=[])
    ap.add_argument("--pooled", nargs="*", default=[])
    ap.add_argument("--design", nargs="*", default=[], type=Path)
    ap.add_argument("--validity", nargs="*", default=[])
    args = ap.parse_args(argv)
    if not args.check_inputs and args.out is None:
        ap.error("give --out or --check-inputs")
    # The checkout this script runs from is the one the campaign ran from,
    # so it is the default for both: without them id, cluster and origin
    # would be empty on every row.
    peredur = args.peredur or Path(__file__).resolve().parent.parent
    registry_dir = args.registry or peredur / "examples" / "registry"
    registry = Registry(registry_dir, peredur)
    harness = read_harness(harness_csvs(args.trees, args.results_csv))
    scores = read_closeness(args.closeness) if args.closeness else None
    curves = read_curves(args.curves) if args.curves else None
    pooled = read_pooled(args.pooled)
    contrasts = design_contrasts(args.design)

    reduced = [reduce_run(run, corpus_of(tree), registry, harness, scores,
                          curves)
               for tree in args.trees for run in run_dirs(tree)]
    if args.check_inputs:
        return check(reduced, args, pooled, contrasts)

    args.out.mkdir(parents=True, exist_ok=True)
    write_csv(args.out / "runs.csv", FIELDS, [r for r, _ in reduced])
    print(f"runs.csv: {len(reduced)} runs")
    missing = []
    for name, rows, fields in (
            ("strength.csv", strength_rows(pooled),
             ["corpus", "spec", "arm", "reading", "frontier", "words",
              "accepted_share"]),
            ("diversity.csv", diversity_rows(pooled, contrasts),
             ["corpus", "spec", "contrast", "a", "a_reading", "b",
              "b_reading", "k", "n", "b_in_a", "a_in_b", "ctrl_a", "ctrl_b"]),
            ("validity.csv", validity_rows(args.validity),
             ["tool", "id", "repairs", "valid", "undecided",
              "valid_share"])):
        if rows:
            write_csv(args.out / name, fields, rows)
            print(f"{name}: {len(rows)} rows")
        else:
            missing.append(name)
    for label, present in (("closeness/hypervolume (--closeness)", scores),
                           ("recovery (--curves)", curves)):
        if not present:
            missing.append(label)
    if missing:
        print("missing inputs: " + ", ".join(missing))
    return 0


if __name__ == "__main__":
    sys.exit(main())
