#!/usr/bin/env python3
"""Check similarity.py, closeness.py and closeness_tables.py.

usage: python3 scripts/test_closeness.py

The syntactic measure, the lift, the sidecar reading and the tables run on
small synthetic inputs with known answers. The semantic measure and the run
of closeness.py on the fixture's full TLSF run need Spot's ltlf2dfa on PATH
(or LTLF2DFA), and are skipped without it, as in CI. The in-process counter
is checked against the DOT reading when MTCOUNT names a built mtcount
(tools/mtcount), and skipped otherwise. Writes only into a temporary
directory; reports every failure at the end.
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


def test_keep(tmp):
    # aurus_screen.py writes absolute paths, the campaign passes run
    # directories relative to the checkout: the two must still match.
    run = tmp / "aurus-run" / "seed-00"
    run.mkdir(parents=True)
    for name in ("original", "spec0", "spec1"):
        (run / f"{name}.slots.tsv").write_text(
            "section\tslot\tremoved\tformula\nGUARANTEE\t0\t0\tG a\n")
    keep = {str((run / "spec1.tlsf").resolve())}
    here = os.getcwd()
    os.chdir(tmp)
    try:
        got = [j[2] for j in closeness.jobs_for(Path("aurus-run/seed-00"),
                                                keep)]
        every = [j[2] for j in closeness.jobs_for(Path("aurus-run/seed-00"),
                                                  None)]
    finally:
        os.chdir(here)
    check(got == ["spec1"], f"--keep matches a relative run directory {got}")
    check(every == ["spec0", "spec1"], f"no --keep scores every repair {every}")


def test_reuse(tmp):
    # A second pass keeps the rows OUT.csv holds, scores the repairs it
    # lacks and drops those the runs no longer list. Scoring may fail here
    # without ltlf2dfa: only which rows are kept and which are new is read.
    run = tmp / "reuse-run" / "seed-00"
    run.mkdir(parents=True)
    for name in ("original", "spec0", "spec1"):
        (run / f"{name}.slots.tsv").write_text(
            "section\tslot\tremoved\tformula\nGUARANTEE\t0\t0\tG a\n")
    out = tmp / "reuse.csv"
    check(closeness.main([str(out), str(run), "--jobs", "1"]) == 0,
          "a first pass")
    with open(out, newline="") as f:
        first = list(csv.reader(f))
    check([r[2] for r in first[1:]] == ["spec0", "spec1"],
          f"the first pass scores both repairs {first}")
    # Mark spec0's row, drop spec1's, and add a row for a repair the run
    # no longer holds.
    marked = first[1][:4] + ["0.25", "0.5", ""]
    stale = ["aurus", str(run), "spec9", "1", "0.1", "0.1", ""]
    with open(out, "w", newline="") as f:
        csv.writer(f).writerows([first[0], marked, stale])
    check(closeness.main([str(out), str(run), "--jobs", "1"]) == 0,
          "a second pass")
    with open(out, newline="") as f:
        second = list(csv.reader(f))
    check(second[1] == marked, f"spec0's row is kept as it was {second}")
    check([r[2] for r in second[1:]] == ["spec0", "spec1"],
          f"spec1 is scored again and spec9 dropped {second}")
    check(closeness.main([str(out), str(run), "--jobs", "1", "--fresh"]) == 0
          and next(csv.reader(open(out)))[0] == "tool",
          "--fresh rescores")
    with open(out, newline="") as f:
        third = list(csv.reader(f))
    check(third[1] != marked, f"--fresh keeps no row {third}")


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


def hoa_count(phi, alphabet, k):
    """The count by ltlf2dfa's HOA output, each label's letters enumerated:
    the reference the MTDFA reading must match."""
    import itertools
    import re
    import subprocess
    hoa = subprocess.run([sim.LTLF2DFA, "-H", "-f", phi], check=True,
                         capture_output=True, text=True).stdout
    aps, start, edges, state = [], None, [], None
    for line in hoa.splitlines():
        if line.startswith("AP:"):
            aps = re.findall(r'"((?:[^"\\]|\\.)*)"', line)
        elif line.startswith("Start:"):
            start = int(line.split()[1])
        elif line.startswith("State:"):
            state = int(line.split()[1])
        elif line.startswith("["):
            m = re.match(r"\[(.*)\]\s*(\d+)\s*(\{[^}]*\})?", line)
            expr = re.sub(r"\d+", lambda d: f"v[{d.group(0)}]", m.group(1))
            expr = expr.replace("!", " not ").replace("&", " and ")
            expr = expr.replace("|", " or ")
            expr = re.sub(r"\bt\b", "True", re.sub(r"\bf\b", "False", expr))
            letters = sum(1 for v in itertools.product((False, True),
                                                       repeat=len(aps))
                          if eval(expr, {"v": v}))
            edges.append((state, letters, int(m.group(2)), bool(m.group(3))))
    scale = 2 ** (len(alphabet) - len(aps))
    vec = {start: 1}
    for _ in range(k - 1):
        nxt = {}
        for src, letters, dst, _acc in edges:
            if src in vec:
                nxt[dst] = nxt.get(dst, 0) + vec[src] * letters * scale
        vec = nxt
    return sum(vec[src] * letters * scale
               for src, letters, _dst, acc in edges if acc and src in vec)


# The paper's worked example: G_1 against its one-step-late relaxation.
G1, G1X = "G(r1 -> g1)", "G(r1 -> (g1 | X g1))"
# Regression: gen01_0001's GUARANTEE 2 against the original's scored 1.015
# when count read a Buchi automaton by ltl2tgba -B -D, whose length-k count
# is not monotone under conjunction (9.95e24 for the conjunction against
# 4.30e24 for each side). Over ltlf2dfa's DFA a conjunction never counts more
# than either conjunct.
ORIG = 'G(((("r_0") && (X("r_1"))) -> (F(("g_0") && ("g_1")))) && (true))'
REP = ('G(((!("r_0")) && (X((!("g_0")) <-> ("r_1")))) -> '
       '(F((("g_0") && (!("g_1"))) && (!("g_1")))))')
FORMULAS = [G1, G1X, "G a", "F b", "a U b", "G(a -> X b)", "F(a & X a)",
            "G(b W a)", "X X a", "!a & X b", "true", "false", "a & !a",
            '"a b" | X "X1"', f"({G1}) & ({G1X})", "(G a) & (F b)",
            "(a U b) & (G(a -> X b))", "(X X a) & (!a & X b)", ORIG, REP]


def test_semantic(tmp):
    tool = os.environ.get("LTLF2DFA", "ltlf2dfa")
    if shutil.which(tool) is None:
        print(f"skipping the semantic checks: no {tool}")
        return
    sim.MTCOUNT = None  # these check the DOT reading; test_mtcount the other
    check(sim.semsim("G a", "G a") == 1.0, "semsim self")
    check(sim.semsim("G a", "G !a") == 0.0, "semsim disjoint")
    s = sim.semsim("G a", "G (a | b)")
    check(0 < s < 1, f"semsim of a weakening {s}")
    g1, g1x, orig, rep = G1, G1X, ORIG, REP
    check(sim.count(g1, frozenset({"r1", "g1"}), 20) == 3 ** 20, "count G_1")
    check(round(sim.semsim(g1, g1x), 3) == 0.926, "semsim G_1, G^X_1")
    check(sim.semsim("false", "a & !a") == 1.0, "semsim of two empty counts")
    s = sim.semsim(orig, rep)
    check(0 <= s <= 1, f"semsim of gen01_0001 GUARANTEE 2 in [0, 1]: {s}")
    # The count read from the MTDFA equals the count the earlier code took
    # from ltlf2dfa's HOA output by enumerating each edge label's letters.
    for phi in FORMULAS:
        sigma = sim.atoms(phi)
        for extra in (frozenset(), frozenset({"z"})):
            for k in (1, 2, 7, 20):
                want = hoa_count(phi, frozenset(sigma | extra), k)
                got = sim.count(phi, frozenset(sigma | extra), k)
                check(want == got, f"count {phi}, k={k}: {got} against {want}")
    # A translation that runs out is remembered: the second count of the
    # formula fails at once, without running ltlf2dfa.
    sim.TIMEOUT = 1e-9
    slow = "G(a -> X(b U (c & X d)))"
    for attempt in ("first", "second"):
        try:
            sim.count(slow, frozenset("abcd"), 5)
            check(False, f"{attempt} count under a 1 ns limit returned")
        except sim.subprocess.TimeoutExpired:
            pass
    check(slow in sim._TIMED_OUT, "the timed-out formula is remembered")
    sim.TIMEOUT = None
    # The phase names an output directory no earlier phase made.
    out = tmp / "analysis" / "closeness" / "full.csv"
    rc = closeness.main([str(out), str(FULL), "--jobs", "2"])
    with open(out, newline="") as f:
        got = list(csv.DictReader(f))
    listed = (FULL / "accumulated" / "maximal.tsv").read_text().split()[1:]
    check(rc == 0 and len(got) == len(listed)
          and all(r["tool"] == "peredur" and not r["error"] for r in got),
          f"closeness.py scores every maximal repair {got}")
    check(all(0 <= float(r["f_synsim"]) <= 1 and 0 <= float(r["f_semsim"]) <= 1
              for r in got), "synsim and semsim in [0, 1]")


def test_mtcount(tmp):
    tool = os.environ.get("MTCOUNT")
    if not tool or shutil.which(os.environ.get("LTLF2DFA", "ltlf2dfa")) is None:
        print("skipping the mtcount checks: set MTCOUNT and put ltlf2dfa on PATH")
        return
    sim.MTCOUNT = tool
    for phi in FORMULAS:
        for k in (0, 1, 2, 7, 20):
            sim.MTCOUNT = None
            want = sim._own_count.__wrapped__(phi, k)
            sim.MTCOUNT = tool
            got = sim._mtcount(phi, k)
            check(want == got, f"mtcount {phi}, k={k}: {got} against {want}")
    try:
        sim._mtcount("G(a ->", 20)
        check(False, "mtcount accepted a formula that does not parse")
    except sim.subprocess.CalledProcessError:
        pass
    # The product of two cached automata counts their conjunction as its
    # translation does, once both are scaled to one alphabet.
    for phi in FORMULAS:
        for psi in FORMULAS:
            sigma = sim.atoms(phi) | sim.atoms(psi)
            for k in (1, 2, 7):
                sim.MTCOUNT = None
                want = sim.count(f"({phi}) & ({psi})", sigma, k)
                sim.MTCOUNT = tool
                sim._mtcount(phi, k)
                sim._mtcount(psi, k)
                got = sim._scaled(sim._mtcount_and(phi, psi, k), sigma, k)
                check(want == got, f"product ({phi}) & ({psi}), k={k}: "
                      f"{got} against {want}")
    # An operand missing from the cache is counted again; one that does not
    # fit beside the other falls back to translating the conjunction.
    sim._stop_server()
    got = sim._mtcount_and("G a", "F b", 3)
    check(got == (frozenset("ab"), 7), f"product of operands not cached {got}")
    with sim.subprocess.Popen([tool, "-k", "3", "--serve", "--cache-nodes",
                               "1"], stdin=sim.subprocess.PIPE,
                              stdout=sim.subprocess.PIPE, text=True) as srv:
        out, _ = srv.communicate('["count", "G a"]\n["count", "F b"]\n'
                                 '["and", "G a", "F b"]\n')
    check(out.splitlines()[2] == '{"missing": ["G a"]}',
          f"a cache of one node keeps only the newest automaton: {out}")
    # A product that runs out is a timeout of the conjunction, remembered.
    sim.TIMEOUT = 1e-9
    for attempt in ("first", "second"):
        try:
            sim._mtcount_and("G a", "F b", 4)
            check(False, f"{attempt} product under a 1 ns limit returned")
        except sim.subprocess.TimeoutExpired:
            pass
    check("(G a) & (F b)" in sim._TIMED_OUT, "the timed-out product is "
          "remembered")
    sim.TIMEOUT = None
    # closeness.py writes the same scores with either counter.
    rows = []
    for name, extra in (("dot", []), ("mtcount", ["--mtcount", tool])):
        sim.MTCOUNT = None
        sim._own_count.cache_clear()
        sim.count.cache_clear()
        sim.semsim.cache_clear()
        out = tmp / f"{name}.csv"
        closeness.main([str(out), str(FULL), "--jobs", "2", *extra])
        with open(out, newline="") as f:
            rows.append(list(csv.DictReader(f)))
    check(rows[0] == rows[1], f"closeness.py's scores by counter {rows}")
    sim.MTCOUNT = None


def main():
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        test_synsim()
        test_sidecars(tmp)
        test_keep(tmp)
        test_reuse(tmp)
        test_tables(tmp)
        test_semantic(tmp)
        test_mtcount(tmp)
    if FAILURES:
        print(f"{len(FAILURES)} failure(s)")
        return 1
    print("ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
