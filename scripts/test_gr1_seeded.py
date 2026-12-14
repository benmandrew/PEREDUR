#!/usr/bin/env python3
"""Check gr1_seeded.py against a stub compare.

usage: python3 scripts/test_gr1_seeded.py

The fixture is two strata. In `gar`, mutant m1 has a GLASS repair (asm
G(e_v={P, Q}), rewritten to a disjunction) and two JVTS-Repair repairs, one
cut by the cap before its @@END; mutant m2 has an AMT13 repair whose text
holds STRONG. In `asm`, mutant m3 has a GLASS repair. The stub compare checks
that --ideals holds base.spectra and prints compare's Summary line, counting
a repair whose text holds STRONG as strictly stronger and any other as
incomparable. Writes only into a temporary directory. Exits 1 on the first
failed check.
"""
import contextlib
import csv
import io
import sys
import tarfile
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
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


def main():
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
