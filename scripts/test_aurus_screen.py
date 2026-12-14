#!/usr/bin/env python3
"""Check aurus_screen.py on fixtures/journal/aurus/, then journal_reduce.py
--validity.

usage: nix develop -c python3 scripts/test_aurus_screen.py [PEREDUR]

PEREDUR (default: this checkout) is a checkout with build-release/ltl built,
or LTL_BIN names the binary; ltlsynt and ltlfilt come from PATH (PEREDUR's
dev shell). Without them the test is skipped, as in CI. fixtures/journal/aurus/ is an aurus_results.csv as
aurus_campaign.py writes it, with two runs of simple-arbiter-aurus: seed 0
holds four hand-made solutions, the subject with one change each, and seed 1
found none. Its input path names another host, so the script finds it under
PEREDUR.

  spec0  ASSUME G !(r_0 & r_1): inputs only, so well-separated; no
         guarantee holds under it, so not vacuous: valid
  spec1  ASSUME G F !g_1: the system can falsify it by holding g_1, so not
         well-separated
  spec2  ASSUME G !r_0: well-separated, but G(r_0 -> F g_0) holds under it,
         so vacuous
  spec3  a guarantee on h_1, which is not declared: unreadable

Writes only into a temporary directory. Exits 1 on the first failed check.
"""
import contextlib
import csv
import io
import os
import shutil
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import aurus_screen as scr  # noqa: E402
import journal_reduce as red  # noqa: E402

FIXTURE = HERE / "fixtures" / "journal"
CHECKS = 0


def ok(cond, what):
    global CHECKS
    CHECKS += 1
    if not cond:
        sys.exit(f"FAIL: {what}")


def quiet(fn, *args):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        rc = fn(*args)
    return rc, out.getvalue() + err.getvalue()


def main():
    if len(sys.argv) > 2:
        sys.exit(__doc__.split("\n\n")[1])
    peredur = Path(sys.argv[1] if len(sys.argv) == 2
                   else HERE.parent).resolve()
    ltl = Path(os.environ.get("LTL_BIN", peredur / "build-release" / "ltl"))
    tools = {n: shutil.which(n) for n in ("ltlsynt", "ltlfilt")}
    if not ltl.exists() or not all(tools.values()):
        print(f"skipping: needs {ltl} and ltlsynt and ltlfilt on PATH")
        return
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        out = tmp / "screen"
        base = ["--ltl", str(ltl),
                "--ltlsynt", tools["ltlsynt"], "--ltlfilt", tools["ltlfilt"],
                "--out", str(out), str(FIXTURE / "aurus" /
                                       "aurus_results.csv")]
        rc, text = quiet(scr.main, base)
        ok(rc == 2 and "give --peredur" in text,
           f"an input not on this host stops the script:\n{text}")
        rc, text = quiet(scr.main, base + ["--peredur", str(peredur),
                                           "--jobs", "2"])
        ok(rc == 0, f"aurus_screen.py on the fixture:\n{text}")
        with open(out / "screen.tsv", newline="") as handle:
            rows = list(csv.DictReader(handle, delimiter="\t"))
        ok(list(rows[0]) == list(scr.COLUMNS), "screen.tsv columns")
        got = [(r["tool"], r["seed"], r["repair"], r["status"], r["wellsep"],
                r["vacuous"]) for r in rows]
        want = [("original", "", "", "screened", "yes", "no"),
                ("aurus", "0", "0", "screened", "yes", "no"),
                ("aurus", "0", "1", "screened", "no", "no"),
                ("aurus", "0", "2", "screened", "yes", "yes"),
                ("aurus", "0", "3", "unreadable", "", "")]
        ok(got == want, f"verdicts\n  got:  {got}\n  want: {want}")
        ok("h_1" in rows[4]["reason"] and
           "GUARANTEE#0" in rows[3]["reason"], "reasons")
        keep = (out / "wellsep.txt").read_text().split()
        ok([Path(p).name for p in keep] == ["spec0.tlsf", "spec2.tlsf"]
           and all(Path(p).is_absolute() for p in keep),
           f"wellsep.txt lists the well-separated repairs: {keep}")

        # reduce.py's validity.csv: 1 valid of the 3 screened repairs.
        tree = tmp / "results-journal-pilot"
        tree.mkdir()
        reduced = tmp / "reduced"
        rc, text = quiet(red.main, [str(tree), "--registry",
                                    str(FIXTURE / "registry"), "--validity",
                                    str(out / "screen.tsv"), "--out",
                                    str(reduced)])
        ok(rc == 0, f"reduce.py --validity:\n{text}")
        with open(reduced / "validity.csv", newline="") as handle:
            val = list(csv.DictReader(handle))
        ok(len(val) == 1 and (val[0]["tool"], val[0]["id"], val[0]["repairs"],
                              val[0]["valid"], val[0]["undecided"])
           == ("aurus", "simple-arbiter-aurus", "3", "1", "0")
           and abs(float(val[0]["valid_share"]) - 1 / 3) < 1e-6,
           f"validity.csv {val}")
    print(f"ok: {CHECKS} checks")


if __name__ == "__main__":
    main()
