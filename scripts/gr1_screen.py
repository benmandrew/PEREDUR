#!/usr/bin/env python3
"""Screen the GR(1) repair tools' repairs for well-separation and vacuity.

usage: gr1_screen.py --tools DIR --specs DIR --ltl LTL --ltlsynt LTLSYNT
           --vacuity GR1_VACUITY --out DIR [--jobs N]

--tools is the GR(1) tools' run on the SYNTECH files
(experiments/2026-12-journal/gr1/tools/): its out.tar.xz holds every job's
.out, and its readable.txt the files the tools ran on, relative to --specs
(PEREDUR's examples/spectra-syntech, byte for byte the files the tools read).
The screen is the one of the paper repository's data/gr1-screen-2026-12,
ported as one declared step; only paths and the binaries' commit differ.

1. Split. Each repair a tool printed, a block from `@@REPAIR n` to `@@END`
   in <alg>.<id>.out, becomes OUT/repairs/<tool>/<id>/repair_<n>.spectra:
   the file's text with the repair's assumption lines appended at the end of
   the module. GLASS prints value sets, on v or next(v), that Spectra has no
   expression for: v={A, B} becomes (v=A | v=B), v!={A, B} becomes
   (v!=A & v!=B), and an empty set makes v!={} true and v={} false. A block
   that the cap cut before its @@END is not a repair and is not written.
   OUT/repairs.tsv lists them (tool, id, repair, lines).

2. Well-separation (def:wellsep), of each repair and of each file as the
   baseline (tool `original`). The file is read into TLSF by PEREDUR's
   native Spectra reader through its `ltl` driver, which prints the live
   conjuncts of each section; a file the reader refuses is `unreadable`, with
   the reader's message as its reason. Inputs and outputs come from the atom
   names, which the reader prefixes by kind (docs/dev/spectra.md): e_ and the
   past atoms p_prev<k> and p_since<k> are inputs, s_, a_ and m_ outputs, and
   any other prefix makes the file unreadable. A is INITIALLY & G(REQUIRE) &
   ASSUME; one `ltlsynt --realizability` query on `(A) -> (false)` with the
   inputs as --ins. REALIZABLE is not well-separated, UNREALIZABLE is, and a
   timeout or any other answer is undecided. With no assumption the file is
   well-separated.

3. Vacuity (def:repair), by PEREDUR's own check: the gr1-vacuity tool
   (scripts/gr1_vacuity.cpp), one process per file, which reads the file as
   `ltl` does and asks tlsf_has_valid_guarantee, then
   tlsf_has_guarantee_valid_under_assumptions. Both judge the parts of a
   PREV-split constraint as one conjunct. A file found not vacuous after a
   query timed out, or kept an unresolved weak operator, is undecided.

Writes OUT/screen.tsv (tool, id, repair, status, wellsep, vacuous, dropped,
seconds, reason; one row per repair and per original, sorted), the format
journal_reduce.py --validity and gr1_construction.py compare read;
OUT/vacuity.tsv, the tool's verdict, seconds and reason per row; and
OUT/summary.tsv, one row per tool and file with repairs and per original:
the repairs, the unreadable ones, the count of each verdict, valid
(well-separated and not vacuous) and undecided (neither check failed, one
undecided). Every step runs again on a rerun; nothing is resumed.

With --mem-gib, every process the screen starts runs under that
address-space cap, so JOBS processes together stay under JOBS times the
cap. A process over its cap fails, and its verdict is undecided with the
failure as its reason, as for a timeout.
"""
from __future__ import annotations

import argparse
import concurrent.futures as cf
import csv
import re
import shutil
import subprocess
import sys
import tarfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import aurus_screen as aurus  # noqa: E402

TOOLS = {"UF": "GLASS", "BFS": "JVTS-Repair", "ALUR": "AMT13"}
SET = re.compile(r"(next\([A-Za-z_][A-Za-z_0-9]*\)|[A-Za-z_][A-Za-z_0-9]*)"
                 r"\s*(!=|=)\s*\{([^}]*)\}")
INPUT = re.compile(r"^(e_|p_prev\d+$|p_since\d+$)")
OUTPUT = re.compile(r"^(s_|a_|m_)")
ATOM = re.compile(r"\b[a-z_][a-z0-9_]*\b")
KEYWORDS = {"true", "false"}
COLUMNS = ("tool", "id", "repair", "status", "wellsep", "vacuous",
           "dropped", "seconds", "reason")
VACUITY_COLUMNS = ("tool", "id", "repair", "vacuous", "seconds", "reason")
SUMMARY_COLUMNS = ["repairs", "unreadable", "wellsep_yes", "wellsep_no",
                   "wellsep_undecided", "vacuous_yes", "vacuous_no",
                   "vacuous_undecided", "valid", "undecided"]


def unset(m):
    var, op, body = m.group(1), m.group(2), m.group(3)
    vals = [v.strip() for v in body.split(",") if v.strip()]
    if not vals:
        return "true" if op == "!=" else "false"
    join = " | " if op == "=" else " & "
    return "(" + join.join(f"{var}{op}{v}" for v in vals) + ")"


def readable_files(path: Path) -> dict:
    """{id: file relative to the specs}, from readable.txt."""
    return {Path(f).stem: f for f in path.read_text().split()}


def split(out_dir: Path, specs: Path, files: dict, dest: Path) -> tuple:
    """Write every finished repair block as a whole .spectra file."""
    rows, cut = [], 0
    for f in sorted(out_dir.glob("*.out")):
        alg, sid = f.stem.split(".", 1)
        tool = TOOLS[alg]
        base = (specs / files[sid]).read_text()
        if not base.endswith("\n"):
            base += "\n"
        block, n = None, None
        for line in f.read_text(errors="replace").splitlines():
            if line.startswith("@@REPAIR"):
                if block is not None:
                    cut += 1
                n, block = line.split()[1], []
            elif line.startswith("@@END") and block is not None:
                d = dest / tool / sid
                d.mkdir(parents=True, exist_ok=True)
                text = SET.sub(unset, "\n".join(block))
                (d / f"repair_{n}.spectra").write_text(
                    base + "\n// added by " + tool + "\n" + text + "\n")
                rows.append((tool, sid, n, str(len(block))))
                block = None
            elif block is not None:
                block.append(line)
        if block is not None:
            cut += 1
    return rows, cut


def units(files: dict, specs: Path, repairs: Path) -> list:
    """(tool, id, repair, path) for each original file and each repair."""
    out = [("original", sid, "", specs / f) for sid, f in sorted(files.items())]
    for tool_dir in sorted(p for p in repairs.iterdir() if p.is_dir()):
        for sid_dir in sorted(tool_dir.iterdir()):
            for path in sorted(sid_dir.glob("repair_*.spectra"),
                               key=lambda p: int(p.stem.split("_")[1])):
                out.append((tool_dir.name, sid_dir.name,
                            path.stem.split("_")[1], path))
    return out


def wellsep(screen, args, unit) -> dict:
    tool, sid, n, path = unit
    t0 = time.monotonic()
    s, why, dropped = aurus.read_sections(args.ltl, path, args.read_timeout,
                                          args.mem_gib)
    row = {"tool": tool, "id": sid, "repair": n, "dropped": dropped,
           "vacuous": "", "reason": ""}
    if s is None:
        row.update(status="unreadable", wellsep="", reason=why)
        return finish(row, t0)
    atoms = set()
    for formulas in s.values():
        for formula in formulas:
            atoms |= set(ATOM.findall(formula)) - KEYWORDS
    odd = sorted(a for a in atoms if not INPUT.match(a) and not OUTPUT.match(a))
    if odd:
        row.update(status="unreadable", wellsep="",
                   reason="unknown atom prefix: " + ",".join(odd[:3]))
        return finish(row, t0)
    ins = sorted(a for a in atoms if INPUT.match(a))
    a_terms = aurus.assumption(s)
    row["status"] = "screened"
    if not a_terms:
        row["wellsep"] = "yes"
        return finish(row, t0)
    verdict, secs = screen.ltlsynt(f"({aurus.conj(a_terms)}) -> (false)", ins)
    row["wellsep"] = {"REALIZABLE": "no",
                      "UNREALIZABLE": "yes"}.get(verdict, "undecided")
    if row["wellsep"] == "no":
        row["reason"] = "system can falsify the assumptions"
    elif row["wellsep"] == "undecided":
        row["reason"] = f"well-separation {verdict} after {secs:.0f} s"
    return finish(row, t0)


def vacuity(args, unit) -> dict:
    tool, sid, n, path = unit
    start = time.monotonic()
    try:
        proc = subprocess.run(aurus.capped([args.vacuity, path],
                                           args.mem_gib),
                              capture_output=True, text=True,
                              timeout=args.vacuity_timeout)
        fields = proc.stdout.rstrip("\n").split("\t")
        if proc.returncode != 0 or len(fields) != 3:
            err = (proc.stderr.strip().splitlines() or [""])[-1]
            verdict = "undecided"
            reason = f"gr1-vacuity exit {proc.returncode}: {err}"[:300]
        else:
            verdict, reason = fields[1], fields[2]
    except subprocess.TimeoutExpired:
        verdict = "undecided"
        reason = f"gr1-vacuity over its {args.vacuity_timeout:.0f} s cap"
    return {"tool": tool, "id": sid, "repair": n, "vacuous": verdict,
            "seconds": f"{time.monotonic() - start:.1f}", "reason": reason}


def finish(row, t0):
    row["seconds"] = f"{time.monotonic() - t0:.1f}"
    return row


def merge(row: dict, vac: dict) -> dict:
    """The well-separation row with the vacuity verdict put in."""
    if row["status"] == "unreadable":
        if vac["vacuous"] != "unreadable":
            raise SystemExit(f"gr1_screen.py: {row['tool']} {row['id']} "
                             f"{row['repair']} is unreadable to ltl only")
        return row
    if vac["vacuous"] not in ("yes", "no", "undecided"):
        raise SystemExit(f"gr1_screen.py: gr1-vacuity said {vac['vacuous']} "
                         f"of {row['tool']} {row['id']} {row['repair']}")
    row["vacuous"] = vac["vacuous"]
    row["reason"] = "; ".join(p for p in (row["reason"], vac["reason"]) if p)
    return row


def summary(rows: list) -> dict:
    cells: dict = {}
    for r in rows:
        c = cells.setdefault((r["tool"], r["id"]),
                             dict.fromkeys(SUMMARY_COLUMNS, 0))
        c["repairs"] += 1
        if r["status"] == "unreadable":
            c["unreadable"] += 1
            continue
        c["wellsep_" + r["wellsep"]] += 1
        c["vacuous_" + r["vacuous"]] += 1
        if r["wellsep"] == "yes" and r["vacuous"] == "no":
            c["valid"] += 1
        elif r["wellsep"] != "no" and r["vacuous"] != "yes":
            c["undecided"] += 1
    return cells


def sort_key(r):
    return (r["tool"] != "original", r["tool"], r["id"], int(r["repair"] or 0))


def write_tsv(path: Path, columns, rows) -> None:
    tmp = path.with_name(path.name + ".part")
    with open(tmp, "w", newline="") as handle:
        writer = csv.DictWriter(handle, columns, delimiter="\t",
                                lineterminator="\n", extrasaction="ignore")
        writer.writeheader()
        writer.writerows(rows)
    tmp.replace(path)


def extract(archive: Path, dest: Path) -> Path:
    """The tool run's out/ directory, unpacked under dest."""
    if dest.exists():
        shutil.rmtree(dest)
    dest.mkdir(parents=True)
    with tarfile.open(archive) as tar:
        for member in tar.getmembers():
            name = Path(member.name)
            if name.is_absolute() or ".." in name.parts or not (
                    member.isfile() or member.isdir()):
                raise SystemExit(f"gr1_screen.py: {archive} holds "
                                 f"{member.name}, not a plain file under out/")
        tar.extractall(dest)  # noqa: S202 - members checked above
    out = dest / "out"
    if not out.is_dir():
        raise SystemExit(f"gr1_screen.py: {archive} holds no out/")
    return out


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(
        description=__doc__.split("\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter)
    for name in ("tools", "specs", "ltl", "ltlsynt", "vacuity", "out"):
        ap.add_argument("--" + name, required=True)
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--synt-timeout", type=float, default=7200)
    ap.add_argument("--read-timeout", type=float, default=900)
    ap.add_argument("--vacuity-timeout", type=float, default=3600)
    ap.add_argument("--mem-gib", type=float, default=0,
                    help="address-space cap of each reader, ltlsynt and "
                         "gr1-vacuity process, in GiB (default: none)")
    args = ap.parse_args(argv)
    tools, specs, out = Path(args.tools), Path(args.specs), Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    files = readable_files(tools / "readable.txt")
    missing = [f for f in files.values() if not (specs / f).is_file()]
    if missing:
        print(f"gr1_screen.py: {len(missing)} file(s) of readable.txt are not "
              f"under {specs}, first {missing[0]}", file=sys.stderr)
        return 2
    raw = extract(tools / "out.tar.xz", out / "work")
    repairs = out / "repairs"
    if repairs.exists():
        shutil.rmtree(repairs)
    repairs.mkdir()
    listed, cut = split(raw, specs, files, repairs)
    with open(out / "repairs.tsv", "w") as handle:
        handle.write("tool\tid\trepair\tlines\n")
        for row in listed:
            handle.write("\t".join(row) + "\n")
    print(f"{len(listed)} repairs written, {cut} unfinished blocks skipped",
          flush=True)
    todo = units(files, specs, repairs)
    # aurus_screen's ltlsynt cache, shared by every unit.
    screen = aurus.Screen(args)
    with cf.ThreadPoolExecutor(args.jobs) as pool:
        rows = list(pool.map(lambda u: wellsep(screen, args, u), todo))
        vacs = list(pool.map(lambda u: vacuity(args, u), todo))
    rows = sorted((merge(r, v) for r, v in zip(rows, vacs)), key=sort_key)
    write_tsv(out / "vacuity.tsv", VACUITY_COLUMNS, sorted(vacs, key=sort_key))
    write_tsv(out / "screen.tsv", COLUMNS, rows)
    cells = summary(rows)
    with open(out / "summary.tsv", "w") as handle:
        handle.write("\t".join(["tool", "id"] + SUMMARY_COLUMNS) + "\n")
        for (tool, sid), c in sorted(cells.items(), key=lambda kv: (
                kv[0][0] != "original", kv[0])):
            handle.write("\t".join([tool, sid]
                                   + [str(c[k]) for k in SUMMARY_COLUMNS])
                         + "\n")
    shutil.rmtree(out / "work")
    print(f"{out / 'screen.tsv'}: {len(rows)} rows; summary.tsv: "
          f"{len(cells)} rows")
    return 0


if __name__ == "__main__":
    sys.exit(main())
