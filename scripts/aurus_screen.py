#!/usr/bin/env python3
"""Screen AuRUS's TLSF repairs for well-separation and assumption vacuity.

usage: aurus_screen.py --ltl LTL --ltlsynt LTLSYNT --ltlfilt LTLFILT
           --out DIR [--peredur DIR] [--jobs N] RESULTS_CSV...

Each RESULTS_CSV is the aurus_results.csv that PEREDUR's
scripts/aurus_campaign.py (the campaign's aurus phase) writes: one row per
(subject, seed), whose out_dir, relative to the CSV, holds AuRUS's
solutions spec<i>.tlsf, and whose input is the file AuRUS ran (the subject,
or its aurus.tlsf rewrite). Every spec<i>.tlsf in the directory is screened
whatever the row's outcome, since a killed run keeps the solutions it found.
Each distinct input is screened once as the baseline (tool `original`). An
input path that is not a file on this host is looked up under --peredur from
its examples/ component; one still missing stops the script.

Writes DIR/screen.tsv, the format journal_reduce.py --validity reads, one
row per repair and per input, sorted: tool (aurus or original), id (the subject),
seed, repair (i of spec<i>.tlsf), status (screened or unreadable), wellsep
and vacuous (yes, no or undecided), dropped, seconds and reason. It also
writes DIR/wellsep.txt, the path of every well-separated repair, one per
line, the --keep list of closeness.py.

The definitions are those of the paper repository's
data/gr1-screen-2026-12/screen.py, which screens the GR(1) tools' Spectra
repairs; only the input side differs. Each file is read
by PEREDUR's TLSF reader through its `ltl` driver, which prints the live
conjuncts of each section. The inputs are the file's INPUTS declaration,
and an atom declared in neither INPUTS nor OUTPUTS makes a file unreadable.

Well-separation (def:wellsep): A is INITIALLY & G(REQUIRE) & ASSUME. One
`ltlsynt --realizability` query on `(A) -> (false)` with the inputs as --ins.
REALIZABLE means the system can force A to fail: not well-separated.
UNREALIZABLE means well-separated. A timeout or any other answer is
undecided. With no assumption, A is true and the file is well-separated.

Assumption vacuity (def:repair): a guarantee-side conjunct is vacuous when
its context in the strict lowering makes it hold on every trace: a PRESET
conjunct p under INITIALLY; an ASSERT conjunct a as `(a) W !(REQUIRE)` under
INITIALLY; a GUARANTEE conjunct g under INITIALLY & G(REQUIRE) & ASSUME. Each
is one `ltlfilt --satisfiable` query on `context & !term`: no output means
unsatisfiable, so the conjunct is vacuous. The screen stops at the first
vacuous conjunct. A repair is vacuous if one query is unsatisfiable, not
vacuous if all are satisfiable, and undecided otherwise.

A repair is valid, in journal_reduce.py's validity.csv, when it is well-separated
and has no assumption-vacuous conjunct.
"""
import argparse
import concurrent.futures as cf
import csv
import hashlib
import re
import subprocess
import sys
import time
from pathlib import Path

SECTIONS = ("INITIALLY", "PRESET", "REQUIRE", "ASSUME", "ASSERT", "GUARANTEE")
ATOM = re.compile(r"\b[A-Za-z_][A-Za-z0-9_]*\b")
# Spot's operators and constants, which the `ltl` driver prints.
KEYWORDS = {"true", "false", "G", "F", "X", "U", "R", "W", "M"}
SOLUTION = re.compile(r"^spec(\d+)\.tlsf$")


def declared(path, block):
    """The signals of a TLSF file's INPUTS or OUTPUTS block."""
    text = re.sub(r"//[^\n]*|/\*.*?\*/", "", Path(path).read_text(), flags=re.S)
    m = re.search(rf"\b{block}\s*\{{(.*?)\}}", text, re.S)
    if m is None:
        return []
    return [s.strip() for s in m.group(1).split(";") if s.strip()]


def capped(cmd, mem_gib=None):
    """CMD under an address-space cap of MEM_GIB GiB (`ulimit -v`), or CMD
    alone. A shell sets the cap and execs CMD, since `preexec_fn` is unsafe
    in a thread pool. A process over its cap fails its allocation, and dies
    of a signal or exits with an error."""
    if not mem_gib:
        return [str(c) for c in cmd]
    return ["sh", "-c", 'ulimit -v "$0" && exec "$@"',
            str(int(mem_gib * 1024 * 1024))] + [str(c) for c in cmd]


def run(cmd, stdin, timeout, mem_gib=None):
    start = time.monotonic()
    try:
        proc = subprocess.run(capped(cmd, mem_gib), input=stdin,
                              capture_output=True, text=True, timeout=timeout)
        err = proc.stderr
        if proc.returncode < 0 and not err.strip():
            err = f"killed by signal {-proc.returncode}"
        return proc.returncode, proc.stdout, err, time.monotonic() - start
    except subprocess.TimeoutExpired:
        return None, "", "timeout", time.monotonic() - start


def read_sections(ltl, path, timeout, mem_gib=None):
    rc, out, err, _ = run([ltl, str(path)], None, timeout, mem_gib)
    if rc != 0:
        msg = " ".join(line for line in err.splitlines()
                       if "dropped" not in line)
        return None, (msg or f"exit {rc}").replace("\t", " ")[:300], 0
    dropped = sum("dropped" in line for line in err.splitlines())
    sections = {s: [] for s in SECTIONS}
    current = None
    for line in out.splitlines():
        head = line.strip().rstrip(":")
        if line.startswith("  ") and not line.startswith("    "):
            current = head if head in SECTIONS else None
        elif line.startswith("    ") and current:
            sections[current].append(line.strip())
    return sections, None, dropped


def conj(terms):
    return " & ".join(f"({t})" for t in terms) if terms else "true"


def assumption(s):
    terms = list(s["INITIALLY"])
    if s["REQUIRE"]:
        terms.append(f"G({conj(s['REQUIRE'])})")
    terms += s["ASSUME"]
    return terms


class Screen:
    def __init__(self, args):
        self.args = args
        self.cache = {}

    def ltlsynt(self, formula, ins):
        key = hashlib.md5((formula + "|" + ",".join(ins)).encode()).hexdigest()
        if key not in self.cache:
            cmd = [self.args.ltlsynt, "--realizability", "-F", "-"]
            if ins:
                cmd.append("--ins=" + ",".join(ins))
            rc, out, err, secs = run(cmd, formula, self.args.synt_timeout,
                                     getattr(self.args, "mem_gib", None))
            first = out.split("\n", 1)[0].strip()
            if rc is None:
                verdict = "timeout"
            elif first in ("REALIZABLE", "UNREALIZABLE"):
                verdict = first
            else:
                verdict = "error: " + (err.strip() or first)[:200]
            self.cache[key] = (verdict, secs)
        return self.cache[key]

    def satisfiable(self, formula):
        key = hashlib.md5(formula.encode()).hexdigest()
        if key not in self.cache:
            rc, out, err, secs = run([self.args.ltlfilt, "--satisfiable",
                                      "-F", "-"], formula,
                                     self.args.sat_timeout)
            if rc is None:
                verdict = None
            elif rc in (0, 1) and not err.strip():
                verdict = bool(out.strip())
            else:
                verdict = None
            self.cache[key] = (verdict, secs)
        return self.cache[key]

    def screen(self, tool, sid, seed, repair, path):
        t0 = time.monotonic()
        row = {"tool": tool, "id": sid, "seed": seed, "repair": repair,
               "path": str(path), "dropped": 0}
        s, why, dropped = read_sections(self.args.ltl, path,
                                        self.args.read_timeout)
        row["dropped"] = dropped
        if s is None:
            row.update(status="unreadable", wellsep="", vacuous="",
                       reason=why)
            return finish(row, t0)
        ins = declared(path, "INPUTS")
        outs = declared(path, "OUTPUTS")
        atoms = set()
        for formulas in s.values():
            for f in formulas:
                atoms |= set(ATOM.findall(f)) - KEYWORDS
        odd = sorted(atoms - set(ins) - set(outs))
        if odd:
            row.update(status="unreadable", wellsep="", vacuous="",
                       reason="undeclared atom: " + ",".join(odd[:3]))
            return finish(row, t0)
        reasons = []
        a_terms = assumption(s)
        if not a_terms:
            row["wellsep"] = "yes"
        else:
            verdict, secs = self.ltlsynt(f"({conj(a_terms)}) -> (false)",
                                         sorted(ins))
            row["wellsep"] = {"REALIZABLE": "no",
                              "UNREALIZABLE": "yes"}.get(verdict, "undecided")
            if row["wellsep"] == "no":
                reasons.append("system can falsify the assumptions")
            elif row["wellsep"] == "undecided":
                reasons.append(f"well-separation {verdict} after {secs:.0f} s")
        queries = []
        for i, p in enumerate(s["PRESET"]):
            queries.append((f"PRESET#{i}", s["INITIALLY"], p))
        for i, a in enumerate(s["ASSERT"]):
            queries.append((f"ASSERT#{i}", s["INITIALLY"],
                            f"({a}) W !({conj(s['REQUIRE'])})"))
        for i, g in enumerate(s["GUARANTEE"]):
            queries.append((f"GUARANTEE#{i}", a_terms, g))
        undecided = []
        row["vacuous"] = "no"
        for name, context, term in queries:
            terms = list(context) + [f"!({term})"]
            verdict, secs = self.satisfiable(conj(terms))
            if verdict is False:
                row["vacuous"] = "yes"
                reasons.append(f"{name} valid under its assumptions")
                break
            if verdict is None:
                undecided.append(name)
        if row["vacuous"] == "no" and undecided:
            row["vacuous"] = "undecided"
            reasons.append(f"{len(undecided)} vacuity queries undecided, "
                           f"first {undecided[0]}")
        row["status"] = "screened"
        row["reason"] = "; ".join(reasons)
        return finish(row, t0)


def finish(row, t0):
    row["seconds"] = f"{time.monotonic() - t0:.1f}"
    return row


COLUMNS = ("tool", "id", "seed", "repair", "status", "wellsep", "vacuous",
           "dropped", "seconds", "reason")


class InputError(Exception):
    pass


def locate(text, peredur):
    """The input AuRUS ran, on this host."""
    path = Path(text)
    if path.is_file():
        return path
    parts = path.parts
    if peredur is not None and "examples" in parts:
        moved = Path(peredur).joinpath(*parts[parts.index("examples"):])
        if moved.is_file():
            return moved
    raise InputError(f"input {text} is not a file here"
                     + ("" if peredur else "; give --peredur"))


def units(csvs, peredur):
    """(tool, id, seed, repair, path) for every input and solution."""
    originals, repairs = {}, []
    for listing in csvs:
        listing = Path(listing)
        with open(listing, newline="") as handle:
            for r in csv.DictReader(handle):
                sid, seed = r["subject"], int(r["seed"])
                original = locate(r["input"], peredur)
                if originals.setdefault(sid, original) != original:
                    raise InputError(f"{sid} ran on {originals[sid]} and "
                                     f"{original}")
                out_dir = listing.resolve().parent / r["out_dir"]
                if not out_dir.is_dir():
                    raise InputError(f"{listing}: no run directory {out_dir}")
                for path in out_dir.iterdir():
                    m = SOLUTION.match(path.name)
                    if m:
                        repairs.append(("aurus", sid, seed,
                                        int(m.group(1)), path))
    return ([("original", sid, "", "", path)
             for sid, path in sorted(originals.items())]
            + sorted(repairs, key=lambda u: u[:4]))


def main(argv=None):
    ap = argparse.ArgumentParser(
        description=__doc__.split("\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("results", nargs="+", type=Path)
    for name in ("ltl", "ltlsynt", "ltlfilt", "out"):
        ap.add_argument("--" + name, required=True)
    ap.add_argument("--peredur", type=Path)
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--synt-timeout", type=float, default=7200)
    ap.add_argument("--sat-timeout", type=float, default=3600)
    ap.add_argument("--read-timeout", type=float, default=900)
    args = ap.parse_args(argv)
    try:
        todo = units(args.results, args.peredur)
    except InputError as exc:
        print(f"aurus_screen.py: {exc}", file=sys.stderr)
        return 2
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    # One cache for all units; a query two threads race to is asked twice.
    screen = Screen(args)
    with cf.ThreadPoolExecutor(args.jobs) as pool:
        rows = list(pool.map(lambda u: screen.screen(*u), todo))
    with open(out / "screen.tsv", "w", newline="") as handle:
        writer = csv.DictWriter(handle, COLUMNS, delimiter="\t",
                                lineterminator="\n", extrasaction="ignore")
        writer.writeheader()
        writer.writerows(rows)
    (out / "wellsep.txt").write_text("".join(
        f"{r['path']}\n" for r in rows
        if r["tool"] == "aurus" and r.get("wellsep") == "yes"))
    counts = {}
    for r in rows:
        key = r["status"] if r["status"] != "screened" else \
            ("valid" if r["wellsep"] == "yes" and r["vacuous"] == "no"
             else "screened, not valid")
        counts[r["tool"], key] = counts.get((r["tool"], key), 0) + 1
    print(f"{out / 'screen.tsv'}: {len(rows)} rows; " + ", ".join(
        f"{tool} {key} {n}" for (tool, key), n in sorted(counts.items())))
    return 0


if __name__ == "__main__":
    sys.exit(main())
