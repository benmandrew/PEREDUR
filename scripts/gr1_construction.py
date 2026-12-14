#!/usr/bin/env python3
"""tab:construction: the GR(1) repair tools' outcomes, and their screened
repairs against full's.

usage: gr1_construction.py outcomes --outcomes OUTCOMES.tsv
           --status STATUS.csv --out DIR
       gr1_construction.py compare --screen SCREEN.tsv --repairs DIR
           --compare BIN --out DIR [--prefix st-] TREE...

outcomes is a pure reduction. It reads the tool run's outcomes.tsv (tool,
id, file, outcome, distinct, ...: one row per tool and SYNTECH file, from
the GR(1) tools' summarise.py) and STATUS.csv (spec, folder, status,
reason, verdict: the rows of PEREDUR's examples/psp-syntech/manifest.csv
the run covers, in table order). It writes DIR/gr1-grid.csv, one row per
file with PEREDUR's import status and each tool's outcome and count of
distinct repairs (the supplementary per-file table), and
DIR/numbers-gr1.tex, the Outcome columns of tab:construction and the counts
of PEREDUR's import status.

compare is not a pure reduction: it runs PEREDUR's compare. Its inputs are
the screen's screen.tsv (tool, id, repair, status, wellsep, vacuous, ...),
the screen's repairs directory (<tool>/<id>/repair_<n>.spectra) and the
trees of full's Spectra runs. For each file and tool it keeps the repairs
the screen passes (well-separated, not vacuous), then the maximal ones: a
repair is dropped when another kept repair of the tool strictly implies it
(at least as strong and not equivalent), and of equivalent repairs the
first by number stays. full's repairs for the file are the union over its
runs' accumulated/maximal.tsv; a run's spec is the file's id with --prefix
(default st-, as examples/spectra-syntech names its entries). One compare of
the tool's maximal repairs against full's gives both directions (stderr's
DIR rows: fwd is the tool repair implies full's). It writes
DIR/construction.csv, per tool: files with a screened repair, n (maximal
repairs), k (of them, those no full repair implies), full (full's repairs on
those files) and full_unmatched (full's repairs no tool repair implies),
with undecided pairs counted in *_undecided columns and not as a match; and
DIR/construction-pairs.csv, every pair's verdict, for audit; and
DIR/numbers-gr1-construction.tex. A file full has no repair for counts its
tool repairs in k. A compare that fails stops the script.
"""
from __future__ import annotations

import argparse
import csv
import re
import shutil
import subprocess
import sys
import tempfile
from collections import defaultdict
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import journal_reduce as red  # noqa: E402

TOOLS = {"GLASS": "glass", "JVTS-Repair": "jvts", "AMT13": "amt"}
MACRO_TOOLS = {"glass": "Glass", "jvts": "Jvts", "amt": "Amt"}
MACRO_STATUS = {"entry": "Imported", "pattern": "Pattern", "since": "Since",
                "ltlsynt": "Ltlsynt", "verdict": "Verdict",
                "unreadable": "Unreadable"}
OUTCOMES = {"repair", "cap", "timeout", "no-repair", "out-of-memory",
            "crash", "unreadable"}
REASONS = {
    "unsupported: pattern": "pattern",
    "unsupported: SINCE": "since",
    "ltlsynt timeout": "ltlsynt",
    "verdict differs from Spectra": "verdict",
}
FAMILIES = [
    ("ColorSort", "ColorSort"), ("Gyro", "Gyro"), ("Humanoid", "Humanoid"),
    ("PCar", "PCar"), ("Pcar", "PCar"), ("SelfParking", "SelfParking"),
    ("AirportShuttle", "Shuttle"), ("ConvoyCar", "Convoy"),
    ("Elevator", "Elevator"), ("SimpleVehicle", "Vehicle"),
    ("moveAndScan", "MoveScan"), ("roboticarm", "RoboticArm"),
    ("SmartNeighborhood", "Neighbourhood"),
]
# Files whose family and first number do not tell them apart.
OVERRIDES = {
    "GyroUnrealizable_Var1_710_GyroAspect_unrealizable": "Gyro-710-1",
    "GyroUnrealizable_Var2_710_GyroAspect_unrealizable": "Gyro-710-2",
    "SimpleVehicle_VehicleSpecNoManualWithButtonUnealizable_286":
        "Vehicle-286-1",
    "SimpleVehicle_VehicleSpecNoManualWithOutButtonUnealizable_286":
        "Vehicle-286-2",
    "Elevator_unrealizable_ver1": "Elevator-v1",
    "Elevator_unrealizable_ver2": "Elevator-v2",
    "SmartNeighborhood_sprint01_ver1": "Neighbourhood-v1",
}
REPAIR = re.compile(r"^repair_(\d+)\.spectra$")


# outcomes --------------------------------------------------------------------

def short(spec):
    if spec in OVERRIDES:
        return OVERRIDES[spec]
    family = next(f for key, f in FAMILIES if key in spec)
    number = re.search(r"_(\d{2,3})(?:_|$)", spec).group(1)
    return f"{family}-{number}"


def column(outcome, n):
    """The column of tab:construction that an outcome and count fall in."""
    if outcome in ("repair", "cap") or (outcome == "timeout" and n > 0):
        return "Repair"
    return {"no-repair": "NoRepair", "timeout": "Timeout",
            "out-of-memory": "MemCrash", "crash": "MemCrash",
            "unreadable": None}[outcome]


def outcome_numbers(rows):
    counts = {}
    for row in rows:
        for i, key in enumerate(TOOLS.values()):
            col = column(row[2 + 2 * i], int(row[3 + 2 * i]))
            if col:
                name = MACRO_TOOLS[key] + col
                counts[name] = counts.get(name, 0) + 1
    lines = ["% Generated by PEREDUR's scripts/gr1_construction.py. "
             "Do not edit.",
             f"\\newcommand{{\\GroneSpecs}}{{{len(rows)}}}",
             "\\newcommand{\\GroneReadable}{%d}"
             % sum(r[1] != "unreadable" for r in rows)]
    for status, name in MACRO_STATUS.items():
        lines.append("\\newcommand{\\GronePeredur%s}{%d}"
                     % (name, sum(r[1] == status for r in rows)))
    for tool in MACRO_TOOLS.values():
        for col in ("Repair", "NoRepair", "Timeout", "MemCrash"):
            name = tool + col
            lines.append("\\newcommand{\\Grone%s}{%d}"
                         % (name, counts.get(name, 0)))
    return "\n".join(lines) + "\n"


def outcomes(args):
    with open(args.status, newline="") as handle:
        status = list(csv.DictReader(handle))
    with open(args.outcomes, newline="") as handle:
        got = {(r["tool"], r["id"]): r
               for r in csv.DictReader(handle, delimiter="\t")}
    if len(got) != len(TOOLS) * len(status):
        raise SystemExit(f"outcomes: {len(got)} rows for {len(status)} "
                         f"files and {len(TOOLS)} tools")
    rows = []
    for s in status:
        if s["status"] == "imported":
            peredur = "entry"
        elif s["reason"].startswith("parse:"):
            peredur = "unreadable"
        else:
            peredur = REASONS[s["reason"]]
        row = [short(s["spec"]), peredur]
        for tool in TOOLS:
            o = got[tool, s["spec"]]
            if o["outcome"] not in OUTCOMES:
                raise SystemExit(f"outcomes: unknown outcome {o}")
            # A file the artifact cannot parse is the one PEREDUR's import
            # cannot read either.
            if (o["outcome"] == "unreadable") != (peredur == "unreadable"):
                raise SystemExit(f"outcomes: {s['spec']} is unreadable to "
                                 "one of the tool and PEREDUR only")
            row += [o["outcome"], o["distinct"] or "0"]
        rows.append(row)
    names = [r[0] for r in rows]
    if len(set(names)) != len(names):
        raise SystemExit("outcomes: two files share a short name")
    args.out.mkdir(parents=True, exist_ok=True)
    with open(args.out / "gr1-grid.csv", "w", newline="") as handle:
        writer = csv.writer(handle, lineterminator="\n")
        writer.writerow(["spec", "peredur"] + [
            f"{key}_{col}" for key in TOOLS.values()
            for col in ("outcome", "n")])
        writer.writerows(rows)
    (args.out / "numbers-gr1.tex").write_text(outcome_numbers(rows))
    print(f"{args.out}: gr1-grid.csv ({len(rows)} rows), numbers-gr1.tex")
    return 0


# compare ---------------------------------------------------------------------

def screened(path):
    """{(tool, id): [repair numbers]} that pass the screen."""
    out = defaultdict(list)
    with open(path, newline="") as handle:
        for r in csv.DictReader(handle, delimiter="\t"):
            if r["tool"] in TOOLS and r["status"] == "screened" and \
                    r["wellsep"] == "yes" and r["vacuous"] == "no":
                out[r["tool"], r["id"]].append(int(r["repair"]))
    return {k: sorted(v) for k, v in out.items()}


def full_repairs(trees, prefix):
    """{spec: [paths]}: the union of full's maximal sets, by spec."""
    out = defaultdict(list)
    for tree in trees:
        for run in sorted(p for p in tree.iterdir() if p.is_dir()):
            m = red.RUN_DIR.match(run.name)
            if not m or m["arm"] != "full":
                continue
            listing = red.read_listing(run / "accumulated" / "maximal.tsv")
            spec = m["spec"]
            if spec.startswith(prefix):
                spec = spec[len(prefix):]
            for name in listing or []:
                if name.endswith(".spectra"):
                    out[spec].append(run / "accumulated" / name)
    return out


def run_compare(binary, repairs, ideals, timeout):
    """{(repair, ideal): (fwd, rev)}, each '1', '0' or '?'."""
    with tempfile.TemporaryDirectory() as tmp:
        dirs = []
        for side, files in (("r", repairs), ("i", ideals)):
            d = Path(tmp) / side
            d.mkdir()
            for name, path in files.items():
                shutil.copyfile(path, d / name)
            dirs.append(d)
        proc = subprocess.run(
            [str(binary), "--repairs", str(dirs[0]), "--ideals",
             str(dirs[1])], capture_output=True, text=True, timeout=timeout)
    if proc.returncode != 0:
        raise SystemExit(f"compare failed ({proc.returncode}): "
                         f"{proc.stderr.strip()[-500:]}")
    out = {}
    for line in proc.stderr.splitlines():
        parts = line.split("\t")
        if len(parts) == 5 and parts[0] == "DIR":
            out[parts[1], parts[2]] = (parts[3], parts[4])
    missing = [(r, i) for r in repairs for i in ideals if (r, i) not in out]
    if missing:
        raise SystemExit(f"compare gave no verdict for {missing[:3]}")
    return out


def maximal(names, pairs):
    """The names no other strictly implies, one of each equivalence class."""
    keep = []
    for a in names:
        dominated = False
        for b in names:
            if a == b:
                continue
            fwd, rev = pairs[b, a]  # fwd: b implies a
            if fwd == "1" and rev == "0":
                dominated = True
            elif fwd == "1" and rev == "1" and names.index(b) < names.index(a):
                dominated = True
            if dominated:
                break
        if not dominated:
            keep.append(a)
    return keep


CONSTRUCTION_FIELDS = ["tool", "with_repair", "n", "k", "k_undecided",
                       "full", "full_unmatched", "full_undecided"]
PAIR_FIELDS = ["tool", "id", "repair", "full_repair", "fwd", "rev"]


def compare(args):
    passed = screened(args.screen)
    full = full_repairs(args.trees, args.prefix)
    rows, pairs_out = [], []
    for tool in TOOLS:
        ids = sorted(i for t, i in passed if t == tool)
        row = {"tool": tool, "with_repair": len(ids), "n": 0, "k": 0,
               "k_undecided": 0, "full": 0, "full_unmatched": 0,
               "full_undecided": 0}
        for ident in ids:
            mine = {f"repair_{n}.spectra":
                    args.repairs / tool / ident / f"repair_{n}.spectra"
                    for n in passed[tool, ident]}
            names = list(mine)
            if len(names) > 1:
                among = run_compare(args.compare, mine, mine, args.timeout)
                names = maximal(names, among)
            row["n"] += len(names)
            theirs = {f"s{i:03d}_{p.parent.parent.name[-6:]}_{p.name}": p
                      for i, p in enumerate(full.get(ident, []))}
            row["full"] += len(theirs)
            if not theirs:
                row["k"] += len(names)
                continue
            got = run_compare(args.compare, {n: mine[n] for n in names},
                              theirs, args.timeout)
            for (r, f), (fwd, rev) in sorted(got.items()):
                pairs_out.append({"tool": tool, "id": ident, "repair": r,
                                  "full_repair": f, "fwd": fwd, "rev": rev})
            for r in names:
                revs = [got[r, f][1] for f in theirs]
                if "1" not in revs:
                    row["k"] += 1
                    row["k_undecided"] += "?" in revs
            for f in theirs:
                fwds = [got[r, f][0] for r in names]
                if "1" not in fwds:
                    row["full_unmatched"] += 1
                    row["full_undecided"] += "?" in fwds
        rows.append(row)
    args.out.mkdir(parents=True, exist_ok=True)
    for name, fields, data in (
            ("construction.csv", CONSTRUCTION_FIELDS, rows),
            ("construction-pairs.csv", PAIR_FIELDS, pairs_out)):
        with open(args.out / name, "w", newline="") as handle:
            w = csv.DictWriter(handle, fieldnames=fields)
            w.writeheader()
            w.writerows(data)
    lines = ["% Generated by PEREDUR's scripts/gr1_construction.py. "
             "Do not edit."]
    cols = {"with_repair": "WithRepair", "n": "N", "k": "K",
            "full_unmatched": "FullUnmatched"}
    for row in rows:
        tool = MACRO_TOOLS[TOOLS[row["tool"]]]
        for col, name in cols.items():
            lines.append(f"\\newcommand{{\\Grone{tool}Cmp{name}}}"
                         f"{{{row[col]}}}")
    (args.out / "numbers-gr1-construction.tex").write_text(
        "\n".join(lines) + "\n")
    print(f"{args.out}: construction.csv, {len(pairs_out)} pairs")
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(
        description=__doc__.split("\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="command", required=True)
    o = sub.add_parser("outcomes")
    o.add_argument("--outcomes", type=Path, required=True)
    o.add_argument("--status", type=Path, required=True)
    o.add_argument("--out", type=Path, required=True)
    c = sub.add_parser("compare")
    c.add_argument("trees", nargs="+", type=Path)
    c.add_argument("--screen", type=Path, required=True)
    c.add_argument("--repairs", type=Path, required=True)
    c.add_argument("--compare", type=Path, required=True)
    c.add_argument("--out", type=Path, required=True)
    c.add_argument("--prefix", default="st-")
    c.add_argument("--timeout", type=int, default=14400)
    args = ap.parse_args(argv)
    return outcomes(args) if args.command == "outcomes" else compare(args)


if __name__ == "__main__":
    sys.exit(main())
