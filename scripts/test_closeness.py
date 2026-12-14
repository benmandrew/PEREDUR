#!/usr/bin/env python3
"""Check similarity.py, closeness.py and closeness_tables.py.

usage: python3 scripts/test_closeness.py

The syntactic measure, the lift, the sidecar reading and the tables run on
small synthetic inputs with known answers. The semantic measure and the run
of closeness.py on the fixture's full TLSF run need Spot's ltl2tgba on PATH
(or LTL2TGBA), and are skipped without it, as in CI. Writes only into a
temporary directory; reports every failure at the end.
"""
import csv
import os
import shutil
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import closeness  # noqa: E402
import closeness_tables  # noqa: E402
import similarity as sim  # noqa: E402

FIXTURE = HERE / "fixtures" / "journal"
FULL = (FIXTURE / "results-journal-pilot" /
        "sweep_J_full_nsga2-apportion_wkoff_log_simple-arbiter-aurus_seed00")
FAILURES: list = []


def check(cond, msg):
    if not cond:
        print(f"FAIL: {msg}")
        FAILURES.append(msg)


def close(a, b, tol=1e-6):
    return abs(a - b) < tol


def test_synsim():
    # SF(G(a -> F b)) = {G(a -> F b), a -> F b, a, F b, b}: 5; SF(G a) = 2.
    check(sim.subformulae("G(a -> F b)") == frozenset(
        {"G((a -> F(b)))", "(a -> F(b))", "a", "F(b)", "b"}),
        f"subformulae {sim.subformulae('G(a -> F b)')}")
    check(close(sim.synsim("G(a -> F b)", "G(a -> F b)"), 1.0), "synsim self")
    # Shared {a}: 2 * 1 / (5 + 2).
    check(close(sim.synsim("G(a -> F b)", "G a"), 2 / 7), "synsim shared")
    # (a & b) & c keeps (a & b) as written, where Spot would flatten it.
    check("(a & b)" in sim.subformulae("(a & b) & c"), "no flattening")
    check(close(sim.lift(sim.synsim, [("a", "a"), ("a", None)]), 0.5),
          "lift scores an absent side 0")


def test_sidecars(tmp):
    check(closeness.to_spot("G(Fa -> X1)") == 'G("Fa" -> "X1")',
          f"to_spot quotes signals {closeness.to_spot('G(Fa -> X1)')}")
    orig = tmp / "o.slots.tsv"
    rep = tmp / "r.slots.tsv"
    orig.write_text("section\tindex\tremoved\tformula\n"
                    "GUARANTEE\t0\t0\tG a\nGUARANTEE\t1\t0\tG b\n")
    # Slot 1 tombstoned, slot 2 new, and AuRUS's two candidates for slot 0.
    rep.write_text("section\tslot\tremoved\tformula\n"
                   "GUARANTEE\t0\t0\tG c\nGUARANTEE\t0\t0\tG a\n"
                   "GUARANTEE\t1\t1\tG b\nASSUME\t2\t0\tF d\n")
    ps = closeness.pairs(closeness.read_slots(orig),
                         closeness.read_slots(rep))
    check(len(ps) == 3, f"three slots {ps}")
    # Slot 0 scores 1 by its closer candidate; slots 1 and 2 score 0.
    check(close(closeness.lifted(sim.synsim, ps), 1 / 3),
          f"lifted synsim {closeness.lifted(sim.synsim, ps)}")


def test_tables(tmp):
    scores = tmp / "scores.csv"
    rows = []
    run = "sweep_J_{}_nsga2-apportion_wkoff_log_{}_seed00"
    for s in range(8):
        name = f"st-sub_{s}"  # an underscore the old regex split on
        rows.append(["peredur", f"x/{run.format('full', name)}", "g", 1,
                     0.5 + s / 100, 0.6, ""])
        rows.append(["peredur", f"x/{run.format('base', name)}", "g", 1,
                     0.0, 0.0, ""])
        rows.append(["aurus", f"x/{name}/seed-00", "spec0", 1, 0.4, 0.6, ""])
    rows.append(["aurus", "x/st-sub_0/seed-01", "spec1", 1, "", "",
                 "RuntimeError"])
    with open(scores, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["tool", "run", "repair", "slots", "f_synsim", "f_semsim",
                    "error"])
        w.writerows(rows)
    out = tmp / "numbers-closeness.tex"
    rc = closeness_tables.main([str(scores), "--out", str(out)])
    tex = out.read_text()
    check(rc == 0 and "\\newcommand{\\CloseFamilies}{8}" in tex
          and "\\newcommand{\\CloseErrors}{1}" in tex, f"counts\n{tex}")
    # full only: medians 0.535 against 0.4; base's zeros are not read.
    check("\\newcommand{\\CloseSynMine}{0.535}" in tex
          and "\\newcommand{\\CloseSynTheirs}{0.400}" in tex
          and "CloseSynHLCI" in tex, f"syn\n{tex}")
    check("CloseSemHLCI" not in tex, "no interval with every difference 0")
    # Split over two hosts' CSVs, the same rows give the same numbers.
    halves = [tmp / "av2.csv", tmp / "av3.csv"]
    for half, part in zip(halves, (rows[::2], rows[1::2])):
        with open(half, "w", newline="") as f:
            w = csv.writer(f)
            w.writerow(["tool", "run", "repair", "slots", "f_synsim",
                        "f_semsim", "error"])
            w.writerows(part)
    split = tmp / "numbers-split.tex"
    closeness_tables.main([*map(str, halves), "--out", str(split)])
    check(split.read_text() == tex, "several CSVs read as their union")


def test_semantic(tmp):
    tool = os.environ.get("LTL2TGBA", "ltl2tgba")
    if shutil.which(tool) is None:
        print(f"skipping the semantic checks: no {tool}")
        return
    check(sim.semsim("G a", "G a") == 1.0, "semsim self")
    check(sim.semsim("G a", "G !a") == 0.0, "semsim disjoint")
    s = sim.semsim("G a", "G (a | b)")
    check(0 < s < 1, f"semsim of a weakening {s}")
    out = tmp / "full.csv"
    rc = closeness.main([str(out), str(FULL), "--jobs", "2"])
    with open(out, newline="") as f:
        got = list(csv.DictReader(f))
    listed = (FULL / "accumulated" / "maximal.tsv").read_text().split()[1:]
    check(rc == 0 and len(got) == len(listed)
          and all(r["tool"] == "peredur" and not r["error"] for r in got),
          f"closeness.py scores every maximal repair {got}")
    # semsim is not bounded by 1: Eq. (count) counts length-k paths that end
    # in an accepting state of a deterministic Buchi automaton, which is not
    # monotone under conjunction. On gen01_0001's GUARANTEE 2 the
    # conjunction counts 9.95e24 against 4.30e24 for each side, so its
    # semsim is 1.015. The count #319 replaced in the engine had the same
    # defect ("counting_fuzzer" in docs/dev/testing.md).
    check(all(0 <= float(r["f_synsim"]) <= 1 and float(r["f_semsim"]) >= 0
              for r in got), "synsim in [0, 1], semsim non-negative")


def main():
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        test_synsim()
        test_sidecars(tmp)
        test_tables(tmp)
        test_semantic(tmp)
    if FAILURES:
        print(f"{len(FAILURES)} failure(s)")
        return 1
    print("ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
