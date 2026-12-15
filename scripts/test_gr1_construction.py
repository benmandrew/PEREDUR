#!/usr/bin/env python3
"""Tests for gr1_construction.py on synthetic inputs, with a stub compare.

usage: python3 scripts/test_gr1_construction.py

The stub reads each file's first line, a set of letters, and calls A
stronger than B (A implies B) when A's set contains B's: so "ab" implies
"a", and "a" and "b" are incomparable. A file whose line is "?" is
undecided against everything.
"""
import csv
import os
import stat
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import gr1_construction as g  # noqa: E402

CHECKS = 0
STUB = """#!/usr/bin/env python3
import sys
from pathlib import Path
a = sys.argv
rd, idl = Path(a[a.index("--repairs") + 1]), Path(a[a.index("--ideals") + 1])
def letters(p):
    return p.read_text().split("\\n")[0].strip()
for r in sorted(rd.iterdir()):
    for i in sorted(idl.iterdir()):
        x, y = letters(r), letters(i)
        if "?" in (x, y):
            f = b = "?"
        else:
            f = "1" if set(y) <= set(x) else "0"
            b = "1" if set(x) <= set(y) else "0"
        print(f"DIR\\t{r.name}\\t{i.name}\\t{f}\\t{b}", file=sys.stderr)
"""


def check(cond, what):
    global CHECKS
    CHECKS += 1
    if not cond:
        raise SystemExit(f"FAIL: {what}")


def rows(path):
    with open(path, newline="") as handle:
        return list(csv.DictReader(handle))


def test_outcomes(tmp):
    specs = ["ColorSortLTL3_689_ColorSort_fixed_unrealizable",
             "Elevator_unrealizable_ver1", "PCar_bad_123"]
    (tmp / "status.csv").write_text(
        "spec,folder,status,reason,verdict\n"
        f"{specs[0]},S15,excluded,realize undecided,undecided\n"
        f"{specs[1]},S20,imported,,unrealizable\n"
        f"{specs[2]},S20,excluded,reader refuses the file,refused\n")
    lines = ["tool\tid\tfile\toutcome\tdistinct\traw\twall_s\tnote"]
    for tool, outs in (("GLASS", ("repair", "timeout", "unreadable")),
                       ("JVTS-Repair", ("no-repair", "timeout",
                                        "unreadable")),
                       ("AMT13", ("crash", "repair", "unreadable"))):
        for spec, out, n in zip(specs, outs, ("2", "1", "")):
            lines.append(f"{tool}\t{spec}\tf\t{out}\t{n}\t\t1\t")
    (tmp / "outcomes.tsv").write_text("\n".join(lines) + "\n")
    out = tmp / "out"
    check(g.main(["outcomes", "--outcomes", str(tmp / "outcomes.tsv"),
                  "--status", str(tmp / "status.csv"), "--out",
                  str(out)]) == 0, "outcomes exits 0")
    grid = rows(out / "gr1-grid.csv")
    check([r["spec"] for r in grid] == ["ColorSort-689", "Elevator-v1",
                                        "PCar-123"], "short names")
    check([r["peredur"] for r in grid] == ["undecided", "entry",
                                           "unreadable"], "PEREDUR status")
    tex = (out / "numbers-gr1.tex").read_text()
    # JVTS-Repair timed out on the Elevator file with a repair: Repair.
    for line in ("\\GroneSpecs}{3}", "\\GroneReadable}{2}",
                 "\\GronePeredurImported}{1}", "\\GroneGlassRepair}{2}",
                 "\\GroneJvtsNoRepair}{1}", "\\GroneJvtsRepair}{1}",
                 "\\GroneAmtMemCrash}{1}", "\\GroneAmtRepair}{1}"):
        check(line in tex, f"numbers-gr1.tex has {line}")


def test_status(tmp):
    tools = tmp / "tools"
    tools.mkdir()
    (tools / "readable.txt").write_text("S15/u/A_1.spectra\nS17/u/B_2.spectra\n"
                                        "S17/u/C_3.spectra\n")
    (tools / "unreadable.txt").write_text("S20/u/D_4.spectra\n")
    (tmp / "manifest.csv").write_text(
        "file,label,verdict,seconds\n"
        "S17/u/C_3.spectra,unrealizable,realizable,1.0\n"
        "S15/u/A_1.spectra,unrealizable,unrealizable,2.0\n"
        "S17/r/Z_9.spectra,realizable,realizable,1.0\n"
        "S17/u/B_2.spectra,unrealizable,undecided,\n"
        "S20/u/D_4.spectra,unrealizable,refused,\n")
    out = tmp / "status" / "peredur-status.csv"
    check(g.main(["status", "--manifest", str(tmp / "manifest.csv"),
                  "--tools", str(tools), "--out", str(out)]) == 0,
          "status exits 0")
    got = [(r["spec"], r["folder"], r["status"], r["reason"], r["verdict"])
           for r in rows(out)]
    check(got == [("C_3", "S17/u", "excluded", "verdict differs from Spectra",
                   "realizable"),
                  ("A_1", "S15/u", "imported", "", "unrealizable"),
                  ("B_2", "S17/u", "excluded", "realize undecided",
                   "undecided"),
                  ("D_4", "S20/u", "excluded", "reader refuses the file",
                   "refused")],
          f"one row per covered file from PEREDUR's verdicts, in the "
          f"manifest's order: {got}")
    (tools / "unreadable.txt").write_text("S20/u/E_5.spectra\n")
    try:
        g.main(["status", "--manifest", str(tmp / "manifest.csv"),
                "--tools", str(tools), "--out", str(out)])
        why = "accepted"
    except SystemExit as exc:
        why = str(exc)
    check("not in" in why, f"a covered file the manifest lacks stops it: {why}")


def test_maximal():
    pairs = {}
    files = {"r1": "a", "r2": "ab", "r3": "ab", "r4": "c"}
    for x, sx in files.items():
        for y, sy in files.items():
            pairs[x, y] = ("1" if set(sy) <= set(sx) else "0",
                           "1" if set(sx) <= set(sy) else "0")
    check(g.maximal(list(files), pairs) == ["r2", "r4"],
          "r1 is dominated, r3 equals r2")


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text + "\n")


def test_compare(tmp):
    stub = tmp / "compare"
    stub.write_text(STUB)
    stub.chmod(stub.stat().st_mode | stat.S_IXUSR)
    repairs = tmp / "repairs"
    # GLASS on X: repair 1 "ab" and 2 "a" (dominated) pass, 3 "abc" fails
    # the screen. On Y: repair 1 "?" (undecided).
    write(repairs / "GLASS" / "X" / "repair_1.spectra", "ab")
    write(repairs / "GLASS" / "X" / "repair_2.spectra", "a")
    write(repairs / "GLASS" / "X" / "repair_3.spectra", "abc")
    write(repairs / "GLASS" / "Y" / "repair_1.spectra", "?")
    # AMT13 on Z, which full has no run for.
    write(repairs / "AMT13" / "Z" / "repair_1.spectra", "a")
    (tmp / "screen.tsv").write_text(
        "tool\tid\trepair\tstatus\twellsep\tvacuous\n"
        "original\tX\t\tscreened\tno\tno\n"
        "GLASS\tX\t1\tscreened\tyes\tno\n"
        "GLASS\tX\t2\tscreened\tyes\tno\n"
        "GLASS\tX\t3\tscreened\tno\tno\n"
        "GLASS\tY\t1\tscreened\tyes\tno\n"
        "AMT13\tZ\t1\tscreened\tyes\tno\n")
    tree = tmp / "results-journal-spectra"
    # full on X: "abc" (implies GLASS's "ab") and "d" (unmatched both ways),
    # over two seeds; full on Y: "b".
    # PEREDUR writes a Spectra run's members as .tlsf.
    for seed, files in ((0, {"gen01_0000.tlsf": "abc"}),
                        (1, {"gen02_0001.tlsf": "d"})):
        acc = tree / (f"sweep_J_full_nsga2-apportion_wkoff_log_st-X_"
                      f"seed{seed:02d}") / "accumulated"
        for name, text in files.items():
            write(acc / name, text)
        write(acc / "maximal.tsv", "file\n" + "\n".join(files))
    acc = tree / "sweep_J_full_nsga2-apportion_wkoff_log_st-Y_seed00" \
        / "accumulated"
    write(acc / "gen01_0000.tlsf", "b")
    write(acc / "maximal.tsv", "file\ngen01_0000.tlsf")
    # base's run is ignored.
    acc = tree / "sweep_J_base_nsga2-apportion_wkoff_log_st-X_seed00" \
        / "accumulated"
    write(acc / "gen01_0000.tlsf", "")
    write(acc / "maximal.tsv", "file\ngen01_0000.tlsf")
    out = tmp / "cmp"
    check(g.main(["compare", str(tree), "--screen", str(tmp / "screen.tsv"),
                  "--repairs", str(repairs), "--compare", str(stub),
                  "--out", str(out)]) == 0, "compare exits 0")
    got = {r["tool"]: r for r in rows(out / "construction.csv")}
    glass = got["GLASS"]
    check(glass["with_repair"] == "2", f"GLASS on X and Y: {glass}")
    check(glass["n"] == "2", "GLASS's maximal: X's repair_1 and Y's")
    check(glass["k"] == "1" and glass["k_undecided"] == "1",
          "X's repair is implied by full's abc; Y's is undecided")
    check(glass["full"] == "3" and glass["full_unmatched"] == "3"
          and glass["full_undecided"] == "1",
          "no GLASS repair implies abc, d or b (b undecided)")
    amt = got["AMT13"]
    check((amt["with_repair"], amt["n"], amt["k"], amt["full"])
          == ("1", "1", "1", "0"), f"AMT13 on Z, no full run: {amt}")
    check(got["JVTS-Repair"]["with_repair"] == "0", "JVTS has none")
    pairs = rows(out / "construction-pairs.csv")
    check(len(pairs) == 3, f"X: 1 x 2 pairs, Y: 1 x 1: {len(pairs)}")
    tex = (out / "numbers-gr1-construction.tex").read_text()
    check("\\GroneGlassCmpK}{1}" in tex, "a construction macro")


def main():
    test_maximal()
    with tempfile.TemporaryDirectory() as t:
        tmp = Path(t)
        test_status(tmp)
        test_outcomes(tmp)
        if os.name == "posix":
            test_compare(tmp)
    print(f"ok: {CHECKS} checks")


if __name__ == "__main__":
    main()
