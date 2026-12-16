#!/usr/bin/env python3
"""Check gr1_screen.py against stub ltl, ltlsynt and gr1-vacuity tools, then
journal_reduce.py --validity on its screen.tsv.

usage: python3 scripts/test_gr1_screen.py

The fixture is one SYNTECH-like file, A/x.spectra, and a tool run whose
out.tar.xz holds:

  UF.x.out   repair 1: asm G(e_v={P, Q}), a value set rewritten to
             (e_v=P | e_v=Q); inputs only, so well-separated, not vacuous:
             valid. Repair 2: asm G(s_b), on an output, so not
             well-separated. Repair 3: cut by the cap before its @@END, so
             not written.
  BFS.x.out  repair 1: asm G(e_w!={}), true; its text holds VAC, so the
             vacuity stub calls it vacuous. Repair 2: holds BAD, so both
             readers refuse it: unreadable.

The stub ltl prints each `asm` and `gar` line of the file as an ASSUME or
GUARANTEE conjunct, and refuses a file holding BAD. The stub ltlsynt says
REALIZABLE when the formula names an s_ atom (the system can falsify the
assumptions) and UNREALIZABLE otherwise. Writes only into a temporary
directory. Exits 1 on the first failed check.
"""
import contextlib
import csv
import io
import os
import sys
import tarfile
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import gr1_screen as scr  # noqa: E402
import journal_reduce as red  # noqa: E402

CHECKS = 0

SPEC = """module X
env boolean e_a;
sys boolean s_b;
gar G(s_b);
"""

UF = """log
@@REPAIR 1
asm G(e_v={P, Q});
@@END
@@REPAIR 2
asm G(s_b);
@@END
@@REPAIR 3
asm G(e_a);
"""

BFS = """@@REPAIR 1
asm G(e_w!={});
// VAC
@@END
@@REPAIR 2
asm G(e_a); // BAD
@@END
"""

LTL = """#!/usr/bin/env python3
import sys
text = open(sys.argv[1]).read()
if "BAD" in text:
    sys.exit("reader refuses it")
asm = [l[4:].rstrip(";") for l in text.splitlines() if l.startswith("asm ")]
gar = [l[4:].rstrip(";") for l in text.splitlines() if l.startswith("gar ")]
print("spec:")
for name, terms in (("ASSUME", asm), ("GUARANTEE", gar)):
    print("  " + name + ":")
    for t in terms:
        print("    " + t)
"""

LTLSYNT = """#!/usr/bin/env python3
import sys
formula = sys.stdin.read()
print("REALIZABLE" if "s_" in formula else "UNREALIZABLE")
"""

VACUITY = """#!/usr/bin/env python3
import sys
text = open(sys.argv[1]).read()
if "BAD" in text:
    print(sys.argv[1] + "\\tunreadable\\treader refuses it")
elif "VAC" in text:
    print(sys.argv[1] + "\\tyes\\ta guarantee holds under the assumptions")
else:
    print(sys.argv[1] + "\\tno\\t")
"""


def ok(cond, what):
    global CHECKS
    CHECKS += 1
    if not cond:
        sys.exit(f"FAIL: {what}")


def stub(path: Path, text: str) -> str:
    path.write_text(text)
    path.chmod(0o755)
    return str(path)


def rows(path: Path) -> list:
    with open(path, newline="") as handle:
        return list(csv.DictReader(handle, delimiter="\t"))


def main():
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        specs = tmp / "specs"
        (specs / "A").mkdir(parents=True)
        (specs / "A" / "x.spectra").write_text(SPEC)
        tools = tmp / "tools"
        raw = tmp / "raw" / "out"
        raw.mkdir(parents=True)
        tools.mkdir()
        (tools / "readable.txt").write_text("A/x.spectra\n")
        (raw / "UF.x.out").write_text(UF)
        (raw / "BFS.x.out").write_text(BFS)
        (raw / "UF.x.err").write_text("")
        with tarfile.open(tools / "out.tar.xz", "w:xz") as tar:
            tar.add(raw, arcname="out")
        bins = tmp / "bin"
        bins.mkdir()
        out = tmp / "screen"
        argv = ["--tools", str(tools), "--specs", str(specs),
                "--ltl", stub(bins / "ltl", LTL),
                "--ltlsynt", stub(bins / "ltlsynt", LTLSYNT),
                "--vacuity", stub(bins / "gr1-vacuity", VACUITY),
                "--out", str(out), "--jobs", "2"]
        with contextlib.redirect_stdout(io.StringIO()) as log:
            rc = scr.main(argv)
        ok(rc == 0, f"gr1_screen exits 0, not {rc}")
        ok("4 repairs written, 1 unfinished blocks skipped" in log.getvalue(),
           f"the split counts the cut block: {log.getvalue()!r}")
        ok(not (out / "work").exists(), "the unpacked run is removed")

        repair = (out / "repairs" / "GLASS" / "x" / "repair_1.spectra")
        text = repair.read_text()
        ok(text.startswith(SPEC) and "(e_v=P | e_v=Q)" in text,
           f"a value set becomes a disjunction after the file: {text!r}")
        ok("true" in (out / "repairs" / "JVTS-Repair" / "x"
                      / "repair_1.spectra").read_text(),
           "an empty != set becomes true")
        ok(not (out / "repairs" / "GLASS" / "x" / "repair_3.spectra").exists(),
           "a block cut before @@END is not a repair")
        listed = rows(out / "repairs.tsv")
        ok(sorted((r["tool"], r["repair"]) for r in listed)
           == [("GLASS", "1"), ("GLASS", "2"),
               ("JVTS-Repair", "1"), ("JVTS-Repair", "2")],
           f"repairs.tsv lists the four repairs: {listed}")

        got = {(r["tool"], r["repair"]): r for r in rows(out / "screen.tsv")}
        ok(list(got)[0] == ("original", ""), "the original sorts first")
        orig = got[("original", "")]
        ok(orig["status"] == "screened" and orig["wellsep"] == "yes"
           and orig["vacuous"] == "no",
           f"the original, with no assumption, is well-separated: {orig}")
        valid = got[("GLASS", "1")]
        ok(valid["wellsep"] == "yes" and valid["vacuous"] == "no",
           f"an input-only assumption is valid: {valid}")
        falsify = got[("GLASS", "2")]
        ok(falsify["wellsep"] == "no"
           and "falsify" in falsify["reason"],
           f"an assumption on an output is not well-separated: {falsify}")
        vac = got[("JVTS-Repair", "1")]
        ok(vac["wellsep"] == "yes" and vac["vacuous"] == "yes",
           f"the vacuity tool's yes is kept: {vac}")
        bad = got[("JVTS-Repair", "2")]
        ok(bad["status"] == "unreadable" and bad["wellsep"] == ""
           and "refuses" in bad["reason"],
           f"a file the reader refuses is unreadable: {bad}")
        ok(len(rows(out / "vacuity.tsv")) == 5, "one vacuity row per unit")

        summ = {(r["tool"], r["id"]): r for r in rows(out / "summary.tsv")}
        ok(summ[("GLASS", "x")]["repairs"] == "2"
           and summ[("GLASS", "x")]["valid"] == "1"
           and summ[("GLASS", "x")]["wellsep_no"] == "1",
           f"GLASS's summary: {summ[('GLASS', 'x')]}")
        ok(summ[("JVTS-Repair", "x")]["unreadable"] == "1"
           and summ[("JVTS-Repair", "x")]["vacuous_yes"] == "1",
           f"JVTS-Repair's summary: {summ[('JVTS-Repair', 'x')]}")

        validity = {(r["tool"], r["id"]): r
                    for r in red.validity_rows([out / "screen.tsv"])}
        ok(set(validity) == {("GLASS", "x"), ("JVTS-Repair", "x")},
           f"journal_reduce reads the screen: {sorted(validity)}")
        ok(validity[("GLASS", "x")]["repairs"] == 2
           and validity[("GLASS", "x")]["valid"] == 1,
           f"GLASS's validity: {validity[('GLASS', 'x')]}")
        ok(validity[("JVTS-Repair", "x")]["repairs"] == 1
           and validity[("JVTS-Repair", "x")]["valid"] == 0,
           "an unreadable repair is not counted as screened")

        # Under a cap the stubs give the same rows; a process over its cap
        # fails, and its stderr or signal is the reason.
        capped = tmp / "screen-capped"
        argv_cap = [capped.as_posix() if a == str(out) else a for a in argv]
        with contextlib.redirect_stdout(io.StringIO()):
            ok(scr.main(argv_cap + ["--mem-gib", "16"]) == 0,
               "gr1_screen under a cap exits 0")
        strip = (lambda rs: [{k: v for k, v in r.items() if k != "seconds"}
                             for r in rs])
        ok(strip(rows(capped / "screen.tsv")) == strip(rows(out / "screen.tsv")),
           "a cap the stubs stay under changes no row")
        rc, _, err, _ = scr.aurus.run(
            [sys.executable, "-c", "bytearray(400 << 20)"], None, 60, 0.25)
        ok(rc != 0 and err.strip(), f"over its cap a process fails: {rc} {err!r}")

        # A file of readable.txt missing from --specs stops the screen.
        (specs / "A" / "x.spectra").unlink()
        with contextlib.redirect_stderr(io.StringIO()):
            ok(scr.main(argv) == 2, "a missing spec file exits 2")

        # An archive member outside out/ is refused.
        evil = tmp / "evil"
        evil.mkdir()
        with tarfile.open(evil / "out.tar.xz", "w:xz") as tar:
            info = tarfile.TarInfo("../escape")
            tar.addfile(info, io.BytesIO(b""))
        try:
            scr.extract(evil / "out.tar.xz", tmp / "x")
            ok(False, "an escaping member is refused")
        except SystemExit as e:
            ok("not a plain file under out/" in str(e), str(e))
        ok(not (tmp / "escape").exists(), "nothing escapes")
    print(f"ok: {CHECKS} checks")


if __name__ == "__main__":
    os.environ.pop("LTL_BIN", None)
    main()
