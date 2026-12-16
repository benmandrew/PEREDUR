#!/usr/bin/env python3
"""Write examples/registry-probe.csv from the registry probe's runs.

The probe (experiments/2026-12-journal-probe-a and -b) runs the journal's
`base` and `full` arms at seed 0 on every registry candidate, under the
journal's configs and 7,200 s cap. build_registry.py reads the file this
script writes and makes a candidate a subject when both runs finish under the
cap, and reach otherwise.

Each run directory
`sweep_J_<arm>_nsga2-apportion_wkoff_log_<spec>_seed00` holds the harness's
`harness.json`. An `exited` run gives its wall time; a `timeout` run gives the
time the harness killed it, which is at least the cap, so build_registry.py
reads it as over. A `crash`, a `tooling-error` or a missing `harness.json`
gives no time: the arm is left blank, the entry stays a candidate, and the run
is listed on stderr to be rerun.

An entry whose source gives no guarantee slot count (every FRETISH and PSP
entry, and a TLSF file from outside SYNTCOMP) takes it from the run's
`original.slots.tsv`: its live GUARANTEE rows. A count the registry already
holds is kept.

Rows already in the file for paths the given trees do not cover are kept, so
both halves of the probe, collected separately, land in one file. A path two
trees time differently is refused.

    python3 scripts/registry_probe.py experiments/results-journal-probe \\
        [more trees...] [--out examples/registry-probe.csv] [--check]

`--check` writes nothing and exits 1 when the file would change.
"""

import argparse
import csv
import io
import json
import re
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
FIELDS = ["path", "verdict", "base_seconds", "full_seconds", "guarantee_slots"]
ARMS = ("base", "full")
# run_experiments.py names a run sweep_J_<arm>_<scheme>_<weakening>_<metric>
# _<spec>_seed00; the journal's probe has one scheme, wkoff and log.
RUN_RE = re.compile(
    r"^sweep_J_(base|full)_nsga2-apportion_wkoff_log_(.+)_seed00$")
TIMED = ("exited", "timeout")


def read_registry(root: Path) -> dict:
    """Registry rows by path, for every language."""
    out = {}
    for f in sorted((root / "examples" / "registry").glob("*.csv")):
        with f.open(newline="") as fh:
            for r in csv.DictReader(fh):
                if r["path"]:
                    out.setdefault(r["path"], r)
    return out


def read_existing(path: Path) -> dict:
    if not path.is_file():
        return {}
    with path.open(newline="") as fh:
        return {r["path"]: {k: r.get(k, "") for k in FIELDS}
                for r in csv.DictReader(fh)}


def live_guarantees(slots: Path) -> int | None:
    if not slots.is_file():
        return None
    with slots.open(newline="") as fh:
        rows = csv.DictReader(fh, delimiter="\t")
        return sum(1 for r in rows
                   if r["section"] == "GUARANTEE" and r["removed"] == "0")


def spec_paths() -> dict:
    """SPECS name -> registry path, as arm_configs.render_list writes it."""
    sys.path.insert(0, str(REPO_ROOT / "scripts"))
    import run_experiments as rx
    out = {}
    for name, spec in rx.SPECS.items():
        p = Path(spec["input"]).resolve()
        try:
            out[name] = p.relative_to(REPO_ROOT).as_posix()
        except ValueError:
            continue
    return out


def collect(trees: list[Path], paths: dict, registry: dict):
    """(measured rows by path, problems). A measured row holds only the
    fields this probe sets."""
    measured: dict[str, dict] = {}
    problems: list[str] = []
    for tree in trees:
        if not tree.is_dir():
            problems.append(f"{tree}: not a directory")
            continue
        for run in sorted(p for p in tree.iterdir() if p.is_dir()):
            m = RUN_RE.match(run.name)
            if not m:
                continue
            arm, spec = m.groups()
            path = paths.get(spec)
            if path is None:
                problems.append(f"{run}: {spec} is not in SPECS")
                continue
            row = measured.setdefault(path, {"path": path})
            harness = run / "harness.json"
            record = (json.loads(harness.read_text())
                      if harness.is_file() else {})
            outcome = record.get("outcome", "no harness.json")
            if outcome in TIMED and record.get("wall_s") is not None:
                secs = f"{float(record['wall_s']):.2f}"
                key = f"{arm}_seconds"
                if row.get(key, secs) != secs:
                    problems.append(f"{path}: {arm} timed twice "
                                    f"({row[key]} s and {secs} s)")
                    continue
                row[key] = secs
            else:
                problems.append(f"{run}: {outcome}; rerun it")
            reg = registry.get(path, {})
            if not reg.get("guarantee_slots"):
                n = live_guarantees(run / "original.slots.tsv")
                if n is not None:
                    row["guarantee_slots"] = str(n)
    return measured, problems


def merge(existing: dict, measured: dict) -> list[dict]:
    rows = {p: dict(r) for p, r in existing.items()}
    for path, m in measured.items():
        row = rows.setdefault(path, {k: "" for k in FIELDS} | {"path": path})
        for k, v in m.items():
            if v:
                row[k] = v
    return [rows[p] for p in sorted(rows)]


def render(rows: list[dict]) -> str:
    buf = io.StringIO()
    w = csv.DictWriter(buf, FIELDS, lineterminator="\n")
    w.writeheader()
    w.writerows(rows)
    return buf.getvalue()


def summary(rows: list[dict], measured: dict, cap: float = 7200) -> str:
    done = under = 0
    for r in rows:
        if r["path"] not in measured:
            continue
        b, f = r["base_seconds"], r["full_seconds"]
        if b and f:
            done += 1
            under += float(b) < cap and float(f) < cap
    return (f"{len(measured)} path(s) probed: {done} with both arms timed, "
            f"{under} of them under {cap:.0f} s on both")


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("trees", nargs="+", type=Path)
    ap.add_argument("--out", type=Path,
                    default=REPO_ROOT / "examples" / "registry-probe.csv")
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args(argv)

    measured, problems = collect(args.trees, spec_paths(),
                                 read_registry(REPO_ROOT))
    for p in problems:
        print(f"registry_probe: {p}", file=sys.stderr)
    if any("timed twice" in p or "not a directory" in p for p in problems):
        return 1
    rows = merge(read_existing(args.out), measured)
    text = render(rows)
    old = args.out.read_text() if args.out.is_file() else ""
    print(summary(rows, measured))
    if args.check:
        if text != old:
            print(f"{args.out} would change", file=sys.stderr)
            return 1
        return 0
    if text != old:
        args.out.write_text(text)
        print(f"wrote {args.out}; rerun scripts/build_registry.py")
    return 0


if __name__ == "__main__":
    sys.exit(main())
