#!/usr/bin/env python3
"""Check gr1_seeded.py against a stub compare.

usage: python3 scripts/test_gr1_seeded.py

The fixture is two strata. In `gar`, mutant m1 has a GLASS repair (asm
G(e_v={P, Q}), rewritten to a disjunction) and two JVTS-Repair repairs, one
cut by the cap before its @@END; mutant m2 has an AMT13 repair whose text
holds STRONG. In `asm`, mutant m3 has a GLASS repair. The stub compare checks
that --ideals holds base.spectra and prints compare's Summary line, counting
a repair whose text holds STRONG as strictly stronger and any other as
incomparable.

`tables` is checked twice. On a fixture of one mutant per group, it counts
repairs, recoveries and repairs that do not imply the target, and refuses a
recovered sideways mutant. On the tracked tool runs (gr1/seeded,
gr1/asm-seeded) and corpora, with the recovery.tsv the paper repository's
compare produced (every repair incomparable with its base but GLASS's
strictly stronger one on three ParkingSpec mutants, rebuilt from
outcomes.tsv), it writes the paper repository's macros (PAPER) exactly.
Writes only into a temporary directory. Exits 1 on the first failed check.
"""
import contextlib
import csv
import io
import json
import sys
import tarfile
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path.insert(0, str(HERE))
import gr1_seeded as seeded  # noqa: E402

CHECKS = 0

SPEC = """import "../../../spectra-syntech/SYNTECH17/patterns/DwyerPatterns.spectra"
module X
env boolean e_a;
sys boolean s_b;
gar G(s_b);
"""

COMPARE = """#!/usr/bin/env python3
import sys
from pathlib import Path
args = dict(zip(sys.argv[1::2], sys.argv[2::2]))
if not (Path(args["--ideals"]) / "base.spectra").is_file():
    sys.exit("no base")
n = {"s": 0, "i": 0}
for f in sorted(Path(args["--repairs"]).glob("*.spectra")):
    n["s" if "STRONG" in f.read_text() else "i"] += 1
print("pair verdicts...")
print(f"Summary: 0 equivalent, {n['s']} strictly stronger, "
      f"0 strictly weaker, {n['i']} incomparable, 0 timeout")
"""

OUTS = {
    "gar": {
        "UF.m1.out": "@@REPAIR 1\nasm G(e_v={P, Q});\n@@END\n",
        "BFS.m1.out": ("@@REPAIR 1\nasm G(e_a);\n@@END\n@@REPAIR 2\n"
                       "asm G(!e_a);\n@@END\n@@REPAIR 3\nasm G(e_a);\n"),
        "ALUR.m1.out": "no repair\n",
        "ALUR.m2.out": "@@REPAIR 1\nasm G(e_a); // STRONG\n@@END\n",
    },
    "asm": {
        "UF.m3.out": "@@REPAIR 1\nasm G(e_a);\n@@END\n",
    },
}


# The paper repository's paper/generated/numbers-gr1-seeded.tex and
# numbers-gr1-asm-seeded.tex, as macro name and value, in file order.
PAPER = {
    "numbers-gr1-seeded.tex": """
        GroneSeededMutants 21 GroneSeededBases 14 GroneSeededClusters 5
        GroneSeededRepairs 1052 GroneSeededAsmMutants 1
        GroneSeededGarMutants 20 GroneSeededAsmWeakMutants 1
        GroneSeededAsmSideMutants 0
        GroneSeededGlassAsmRepair 1 GroneSeededGlassAsmRecovered 1
        GroneSeededGlassAsmWeakRepair 1 GroneSeededGlassAsmWeakRecovered 1
        GroneSeededGlassAsmSideRepair 0 GroneSeededGlassAsmSideRecovered 0
        GroneSeededGlassGarRepair 15 GroneSeededGlassGarRecovered 0
        GroneSeededJvtsAsmRepair 0 GroneSeededJvtsAsmRecovered 0
        GroneSeededJvtsAsmWeakRepair 0 GroneSeededJvtsAsmWeakRecovered 0
        GroneSeededJvtsAsmSideRepair 0 GroneSeededJvtsAsmSideRecovered 0
        GroneSeededJvtsGarRepair 8 GroneSeededJvtsGarRecovered 0
        GroneSeededAmtAsmRepair 0 GroneSeededAmtAsmRecovered 0
        GroneSeededAmtAsmWeakRepair 0 GroneSeededAmtAsmWeakRecovered 0
        GroneSeededAmtAsmSideRepair 0 GroneSeededAmtAsmSideRecovered 0
        GroneSeededAmtGarRepair 2 GroneSeededAmtGarRecovered 0""",
    "numbers-gr1-asm-seeded.tex": """
        GroneAsmSeededMutants 20 GroneAsmSeededBases 10
        GroneAsmSeededClusters 4 GroneAsmSeededRepairs 4035
        GroneAsmSeededWeakMutants 6 GroneAsmSeededSideMutants 14
        GroneAsmSeededGlassRepair 20 GroneAsmSeededGlassRecovered 2
        GroneAsmSeededGlassWeakRepair 6 GroneAsmSeededGlassWeakRecovered 2
        GroneAsmSeededGlassSideRepair 14 GroneAsmSeededGlassSideRecovered 0
        GroneAsmSeededJvtsRepair 10 GroneAsmSeededJvtsRecovered 0
        GroneAsmSeededJvtsWeakRepair 4 GroneAsmSeededJvtsWeakRecovered 0
        GroneAsmSeededJvtsSideRepair 6 GroneAsmSeededJvtsSideRecovered 0
        GroneAsmSeededAmtRepair 0 GroneAsmSeededAmtRecovered 0
        GroneAsmSeededAmtWeakRepair 0 GroneAsmSeededAmtWeakRecovered 0
        GroneAsmSeededAmtSideRepair 0 GroneAsmSeededAmtSideRecovered 0""",
}
# The tool repairs compare found strictly stronger than the base.
STRONGER = {("guarantee", "GLASS", "st-ParkingModule_ParkingSpec_168__m5"),
            ("assumption", "GLASS", "st-ParkingModule_ParkingSpec_168__m12"),
            ("assumption", "GLASS", "st-ParkingModule_ParkingSpec_168__m7")}
RECOVERY = ("stratum", "tool", "id", "repairs", "equivalent", "stronger",
            "weaker", "incomparable", "timeout")
OUTCOMES = ("tool", "id", "file", "outcome", "distinct", "raw", "wall_s",
            "note")


def ok(cond, what):
    global CHECKS
    CHECKS += 1
    if not cond:
        sys.exit(f"FAIL: {what}")


def rows(path: Path) -> list:
    with open(path, newline="") as handle:
        return list(csv.DictReader(handle, delimiter="\t"))


def stratum(tmp: Path, name: str, outs: dict) -> list:
    """The --stratum arguments of a fixture run and its corpus."""
    subjects = tmp / name / "subjects"
    run = tmp / name / "run"
    raw = tmp / name / "raw" / "out"
    raw.mkdir(parents=True)
    run.mkdir()
    ids = sorted({f.split(".")[1] for f in outs})
    for sid in ids:
        (subjects / sid / "fixes").mkdir(parents=True)
        (subjects / sid / "spec.spectra").write_text(SPEC)
        (subjects / sid / "fixes" / "base.spectra").write_text(SPEC)
    (run / "readable.txt").write_text(
        "".join(f"seeded/{sid}.spectra\n" for sid in ids))
    for fname, text in outs.items():
        (raw / fname).write_text(text)
    with tarfile.open(run / "out.tar.xz", "w:xz") as tar:
        tar.add(raw, arcname="out")
    return ["--stratum", name, str(run), str(subjects)]


def write_tsv(path: Path, columns, rows) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("".join("\t".join(map(str, r)) + "\n"
                            for r in [columns] + rows))


def run_tables(argv) -> str:
    with contextlib.redirect_stdout(io.StringIO()) as log:
        rc = seeded.main(["tables"] + argv)
    ok(rc == 0, f"tables exits 0, not {rc}")
    return log.getvalue()


def tables_fixture(tmp: Path) -> None:
    """One mutant per group in `guarantee`, one weak one in `assumption`."""
    seeds = {"guarantee": {
        "w": ("b1", "c1", "asm[0] ;; asm[2]", "strictly stronger than"),
        "s": ("b1", "c1", "asm[1]", "incomparable"),
        "g": ("b2", "c2", "gar[0] ;; asm[1]", "incomparable")},
        "assumption": {"a": ("b3", "c1", "asm[0]",
                             "strictly stronger than")}}
    # (tool, id): (outcome, distinct, recovery counts or None)
    runs = {"guarantee": {
        ("GLASS", "w"): ("repair", 2, (2, 0, 1, 0, 1, 0)),
        ("JVTS-Repair", "w"): ("timeout", 3, (3, 0, 0, 1, 1, 1)),
        ("AMT13", "w"): ("timeout", 0, None),
        ("GLASS", "s"): ("cap", 4, (4, 0, 0, 0, 4, 0)),
        ("JVTS-Repair", "s"): ("out-of-memory", 0, None),
        ("AMT13", "s"): ("crash", 0, None),
        ("GLASS", "g"): ("repair", 1, (1, 0, 0, 0, 1, 0)),
        ("JVTS-Repair", "g"): ("repair", 2, (2, 1, 0, 0, 1, 0)),
        ("AMT13", "g"): ("timeout", 0, None)},
        "assumption": {
        ("GLASS", "a"): ("repair", 1, (1, 1, 0, 0, 0, 0)),
        ("JVTS-Repair", "a"): ("timeout", 0, None),
        ("AMT13", "a"): ("timeout", 0, None)}}
    argv, recovery = [], []
    for name in seeds:
        subjects, run = tmp / name / "subjects", tmp / name / "run"
        for sid, (base, cluster, slots, relation) in seeds[name].items():
            (subjects / sid).mkdir(parents=True)
            (subjects / sid / "seed.json").write_text(json.dumps(
                {"base": base, "cluster": cluster, "slots": slots,
                 "relation": relation}))
        write_tsv(run / "outcomes.tsv", OUTCOMES,
                  [(t, i, f"seeded/{i}.spectra", o, d, "", 1.0, "")
                   for (t, i), (o, d, _) in runs[name].items()])
        recovery += [(name, t, i) + c for (t, i), (_, _, c)
                     in runs[name].items() if c]
        argv += ["--stratum", name, str(run), str(subjects)]
    write_tsv(tmp / "recovery.tsv", RECOVERY, recovery)
    argv = ["--recovery", str(tmp / "recovery.tsv")] + argv
    out = tmp / "tables"
    run_tables(argv + ["--out", str(out)])
    got = {(r["stratum"], r["group"], r["tool"]):
           tuple(int(r[c]) for c in seeded.TABLE_COLUMNS[3:])
           for r in csv.DictReader(
               (out / "gr1-seeded-tools.csv").read_text().splitlines())}
    ok(len(got) == 18, f"a row per stratum, group and tool: {len(got)}")
    for key, want, what in (
            (("guarantee", "weak", "GLASS"), (1, 1, 1, 2, 1, 1, 0),
             "a stronger repair recovers"),
            (("guarantee", "weak", "JVTS-Repair"), (1, 1, 0, 3, 0, 2, 1),
             "a timeout that printed repairs counts as a repair; weaker "
             "and incomparable do not imply"),
            (("guarantee", "side", "GLASS"), (1, 1, 0, 4, 0, 4, 0),
             "cap counts as a repair"),
            (("guarantee", "gar", "JVTS-Repair"), (1, 1, 1, 2, 1, 1, 0),
             "a fault on a guarantee is gar"),
            (("guarantee", "gar", "AMT13"), (1, 0, 0, 0, 0, 0, 0),
             "a timeout with no repair is not a repair")):
        ok(got[key] == want, f"{what}: {key} {got[key]}")
    tex = (out / "numbers-gr1-seeded.tex").read_text()
    for line in ("GroneSeededAsmMutants}{2}", "GroneSeededGarMutants}{1}",
                 "GroneSeededRepairs}{12}", "GroneSeededGlassAsmRepair}{2}",
                 "GroneSeededGlassAsmRecovered}{1}",
                 "GroneSeededJvtsGarRecovered}{1}"):
        ok(line in tex, f"numbers-gr1-seeded.tex holds {line}")
    tex = (out / "numbers-gr1-asm-seeded.tex").read_text()
    ok("GroneAsmSeededGlassWeakRecovered}{1}" in tex
       and "GroneAsmSeededSideMutants}{0}" in tex,
       f"numbers-gr1-asm-seeded.tex counts its stratum: {tex}")

    # A recovered sideways mutant stops the step.
    write_tsv(tmp / "recovery.tsv", RECOVERY,
              [r if r[2] != "s" or r[1] != "GLASS"
               else r[:4] + (1,) + r[5:] for r in recovery])
    try:
        run_tables(argv + ["--out", str(out)])
        ok(False, "a recovered sideways mutant is refused")
    except SystemExit as e:
        ok("sideways" in str(e), str(e))

    # A repair with no recovery row stops the step.
    write_tsv(tmp / "recovery.tsv", RECOVERY, recovery[1:])
    try:
        run_tables(argv + ["--out", str(out)])
        ok(False, "a repair with no recovery row is refused")
    except SystemExit as e:
        ok("no recovery row" in str(e), str(e))


def tables_tracked(tmp: Path) -> None:
    """The paper repository's numbers, from the tracked inputs."""
    strata = {"guarantee": ("experiments/2026-12-journal/gr1/seeded",
                            "examples/spectra-seeded/subjects"),
              "assumption": ("experiments/2026-12-journal/gr1/asm-seeded",
                             "examples/spectra-assumption-seeded/subjects")}
    recovery, argv = [], []
    for name, (run, subjects) in strata.items():
        for r in rows(ROOT / run / "outcomes.tsv"):
            n = int(r["distinct"] or 0)
            if n:
                up = int((name, r["tool"], r["id"]) in STRONGER)
                recovery.append((name, r["tool"], r["id"], n, 0, up, 0,
                                 n - up, 0))
        argv += ["--stratum", name, str(ROOT / run), str(ROOT / subjects)]
    write_tsv(tmp / "tracked.tsv", RECOVERY, recovery)
    out = tmp / "tracked"
    run_tables(["--recovery", str(tmp / "tracked.tsv"), "--out", str(out)]
               + argv)
    for fname, text in PAPER.items():
        words = text.split()
        want = [f"\\newcommand{{\\{k}}}{{{v}}}"
                for k, v in zip(words[::2], words[1::2])]
        got = (out / fname).read_text().splitlines()
        ok(got[0].startswith("% Generated by"), f"{fname} has a header")
        ok(got[1:] == want, f"{fname} is the paper repository's: "
           f"{[g for g, w in zip(got[1:], want) if g != w]}")


def main():
    with tempfile.TemporaryDirectory() as tmp:
        tables_fixture(Path(tmp))
        tables_tracked(Path(tmp))
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        compare = tmp / "compare"
        compare.write_text(COMPARE)
        compare.chmod(0o755)
        out = tmp / "out"
        argv = (stratum(tmp, "gar", OUTS["gar"])
                + stratum(tmp, "asm", OUTS["asm"])
                + ["--compare", str(compare), "--out", str(out),
                   "--jobs", "1"])
        with contextlib.redirect_stdout(io.StringIO()) as log:
            rc = seeded.main(argv)
        ok(rc == 0, f"gr1_seeded exits 0, not {rc}")
        ok("gar: 4 repairs written, 1 unfinished blocks skipped"
           in log.getvalue(), f"the split counts the cut block: "
           f"{log.getvalue()!r}")
        text = (out / "gar" / "repairs" / "GLASS" / "m1"
                / "repair_1.spectra").read_text()
        ok(text.startswith(SPEC) and "(e_v=P | e_v=Q)" in text,
           f"a repair is the subject's spec with its asm appended: {text!r}")
        ok(not (out / "gar" / "work").exists(), "the unpacked run is removed")

        gar = rows(out / "gar" / "recovery.tsv")
        ok(list(gar[0]) == ["tool", "id", "repairs", "equivalent",
                            "stronger", "weaker", "incomparable", "timeout"],
           f"recovery.tsv keeps the paper's columns: {list(gar[0])}")
        got = [(r["tool"], r["id"], r["repairs"], r["stronger"],
                r["incomparable"]) for r in gar]
        ok(got == [("AMT13", "m2", "1", "1", "0"),
                   ("GLASS", "m1", "1", "0", "1"),
                   ("JVTS-Repair", "m1", "2", "0", "2")],
           f"one sorted row per tool and mutant with a repair: {got}")
        ok((out / "gar" / "compare" / "AMT13.m2.out").read_text()
           .endswith("0 timeout\n"), "compare's output is kept")
        both = rows(out / "recovery.tsv")
        ok([(r["stratum"], r["tool"], r["id"]) for r in both][-1]
           == ("asm", "GLASS", "m3") and len(both) == 4,
           f"the combined table holds every stratum: {both}")

        # A compare that prints no Summary stops the step.
        compare.write_text("#!/bin/sh\necho nothing\n")
        try:
            with contextlib.redirect_stdout(io.StringIO()):
                seeded.main(argv)
            ok(False, "a compare without a Summary is refused")
        except SystemExit as e:
            ok("with no Summary" in str(e), str(e))

        # A subject with no fixes/base.spectra stops the step before any run.
        (tmp / "asm" / "subjects" / "m3" / "fixes" / "base.spectra").unlink()
        try:
            seeded.main(argv)
            ok(False, "a subject without a base is refused")
        except SystemExit as e:
            ok("base.spectra" in str(e), str(e))
    print(f"ok: {CHECKS} checks")


if __name__ == "__main__":
    main()
