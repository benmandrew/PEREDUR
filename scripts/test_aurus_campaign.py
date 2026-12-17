#!/usr/bin/env python3
"""Tests for aurus_campaign.py against a stub AuRUS checkout. Runs no JVM and
touches no lab host; exits non-zero on a failure."""

import contextlib
import csv
import io
import json
import os
import shutil
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))

import aurus_campaign as A  # noqa: E402

FAILURES = []


def check(got, want, msg):
    if got != want:
        FAILURES.append(f"{msg}\n  got:  {got!r}\n  want: {want!r}")


def check_true(cond, msg):
    if not cond:
        FAILURES.append(msg)


# Stands in for AuRUS's unreal-repair.sh: writes an out.txt into -out=DIR the
# way AuRUS does, with as many solutions as the input's `SOLUTIONS n` comment
# says, and records the arguments. `FAIL` in the input exits 1 with no output.
STUB = """#!/bin/sh
for a in "$@"; do last="$a"; case "$a" in -out=*) out="${a#-out=}";; esac; done
echo "$@" >> "$(dirname "$0")/calls.txt"
if grep -q FAIL "$last"; then exit 1; fi
if grep -q SOLVERR "$last"; then echo 'ERR: lib/new_strix/strix: 2: Syntax error: "(" unexpected'; fi
n=$(sed -n 's/.*SOLUTIONS \\([0-9]*\\).*/\\1/p' "$last" | head -1)
mkdir -p "$out"
printf 'Settings{stub}\\nNum. of Solutions: %s\\nTime: 3\\n' "${n:-0}" > "$out/out.txt"
"""

SPEC = "// SOLUTIONS {n}\nINFO {{ }}\nMAIN {{ }}\n"

work = Path(tempfile.mkdtemp(prefix="aurus-campaign-"))
saved_env = os.environ.pop(A.ROOT_ENV, None)
try:
    aurus = work / "aurus"
    (aurus / "bin" / "main").mkdir(parents=True)
    (aurus / "bin" / "main" / "Main.class").write_text("")
    stub = aurus / "unreal-repair.sh"
    stub.write_text(STUB)
    stub.chmod(0o755)
    (aurus / "COMMIT.txt").write_text("e1cfadf output-on-timeout\n")
    strix = aurus / A.STRIX
    strix.parent.mkdir(parents=True)
    strix.write_text("#!/bin/sh\necho strix\n")
    strix.chmod(0o755)

    # A corpus in the seeded layout, with aurus_rewrite.py's verdicts.
    corpus = work / "corpus"
    for name, n in (("exact", 2), ("same", 0), ("differs", 1),
                    ("unlisted", 1), ("broken", 0)):
        d = corpus / "subjects" / name
        d.mkdir(parents=True)
        (d / "spec.tlsf").write_text(SPEC.format(n=n)
                                     + ("FAIL\n" if name == "broken" else ""))
    (corpus / "subjects/exact/aurus.tlsf").write_text(SPEC.format(n=5))
    (corpus / "aurus.tsv").write_text(
        "subject\tfault_sections\tin_reach\trewritten\tverdict\tseconds\n"
        "exact\tASSERT\t1\t1\texact\t0.1\n"
        "same\tGUARANTEE\t1\t0\texact\t0.1\n"
        "differs\tASSERT\t1\t1\tdiffers\t0.1\n"
        "broken\tGUARANTEE\t1\t0\texact\t0.1\n")
    listing = work / "subjects.txt"
    listing.write_text("# the test corpus\n" + "".join(
        f"{corpus}/subjects/{n}/spec.tlsf\n"
        for n in ("exact", "same", "differs", "unlisted", "broken")))
    out = work / "out"
    manifest = work / "manifests" / "x.aurus.json"
    base = ["--subjects", str(listing), "--out", str(out), "--seeds", "0", "1",
            "--jobs", "2", "--gato", "5"]

    def run(*extra, env_root=None):
        if env_root is not None:
            os.environ[A.ROOT_ENV] = env_root
        else:
            os.environ.pop(A.ROOT_ENV, None)
        buffer = io.StringIO()
        with contextlib.redirect_stdout(buffer), \
                contextlib.redirect_stderr(buffer):
            code = A.main([*base, *extra])
        return code, buffer.getvalue()

    code, text = run()
    check((code, "no AuRUS checkout" in text), (2, True),
          f"no --aurus-root and no {A.ROOT_ENV} is refused: {text}")
    code, text = run("--aurus-root", str(work))
    check((code, "not an AuRUS checkout" in text), (2, True),
          f"a directory without unreal-repair.sh is refused: {text}")
    (aurus / "COMMIT.txt").write_text("")
    code, text = run("--aurus-root", str(aurus))
    check((code, "cannot tell which AuRUS" in text), (2, True),
          f"a checkout with no COMMIT.txt and no git head is refused: {text}")
    (aurus / "COMMIT.txt").write_text("e1cfadf output-on-timeout\n")
    code, text = run("--aurus-root", str(aurus), "--aurus-commit", "3f6f01f")
    check((code, "reports commit e1cfadf" in text), (2, True),
          f"a checkout reporting another commit is refused: {text}")
    check_true(not out.exists(), "and nothing is written before it starts")

    strix.write_bytes(b"\xcf\xfa\xed\xfe\x07\x00\x00\x01")
    code, text = run("--aurus-root", str(aurus))
    check((code, "Strix does not run on this host" in text), (2, True),
          f"a Strix that cannot run here (a Mach-O file) is refused: {text}")
    strix.write_text("#!/bin/sh\nexit 3\n")
    code, text = run("--aurus-root", str(aurus))
    check((code, "--help exits 3" in text), (2, True),
          f"a Strix whose --help fails is refused: {text}")
    strix.write_text("#!/bin/sh\necho strix\n")

    code, text = run("--dry-run", env_root=str(aurus))
    check((code, "10 to run" in text, out.exists()), (0, True, False),
          f"$PEREDUR_AURUS_ROOT is the fallback, and a dry run writes "
          f"nothing: {text}")

    (out / "exact" / "seed-01").mkdir(parents=True)
    (out / "exact" / "seed-01" / "out.txt").write_text("cut short\n")
    code, text = run("--aurus-root", str(aurus), "--aurus-commit", "e1cfadf",
                     "--manifest", str(manifest))
    check(code, 0, f"a full run: {text}")
    with (out / A.RESULTS_CSV).open(newline="") as handle:
        rows = {(r["subject"], int(r["seed"])): r
                for r in csv.DictReader(handle)}
    check(len(rows), 10, "one row per (subject, seed)")
    check(list(next(iter(rows.values()))), A.FIELDS, "with the CSV's columns")
    check({s: rows[(s, 0)]["rewrite"] for s in
           ("exact", "same", "differs", "unlisted", "broken")},
          {"exact": "applied", "same": "unchanged", "differs": "differs",
           "unlisted": "unchecked", "broken": "unchanged"},
          "the rewrite is applied only where aurus.tsv records it exact")
    check(Path(rows[("exact", 0)]["input"]).name, "aurus.tlsf",
          "an applied rewrite runs aurus.tlsf")
    check(Path(rows[("differs", 0)]["input"]).name, "spec.tlsf",
          "anything else runs the subject as written")
    check((rows[("exact", 0)]["n_solutions"], rows[("exact", 0)]["outcome"]),
          ("5", "repaired"), "out.txt is parsed into the row")
    check(rows[("same", 0)]["outcome"], "none", "no solution reads as none")
    check(rows[("broken", 1)]["outcome"], "failed",
          "a run that exits non-zero without output reads as failed")
    check({r["aurus_commit"] for r in rows.values()}, {"e1cfadf"},
          "every row names the AuRUS commit")
    check(rows[("exact", 1)]["out_dir"], "exact/seed-01",
          "and its output directory")
    check_true((out / "exact" / "seed-01.partial-1" / "out.txt").exists(),
               "a run cut short before its row is kept aside, not deleted")
    calls = (aurus / "calls.txt").read_text().splitlines()
    check(len(calls), 10, "AuRUS ran once per pair")
    check_true(all(c.startswith(" ".join(A.BASE_FLAGS) + " -GATO=5 -out=")
                   for c in calls), f"with the base flags: {calls[0]}")
    check_true(not any(A.ONLY_INPUTS_FLAG in c for c in calls),
               "and -onlyInputsA only when asked")
    host = os.uname().nodename
    written = json.loads((out / f"{A.MANIFEST_STEM}-{host}.json").read_text())
    check((written["aurus_root"], written["aurus_commit"],
           written["aurus_commit_from"], written["planned"],
           written["counts"]["done"], written["kind"]),
          (str(aurus.resolve()), "e1cfadf", "COMMIT.txt", 10, 10, "aurus"),
          "the manifest records the AuRUS path and commit and the counts")
    check(json.loads(manifest.read_text()), written,
          "and --manifest gets a copy for status")

    code, text = run("--aurus-root", str(aurus), "--only-inputs-a",
                     "--seeds", "2")
    check(code, 0, f"a second run with one more seed: {text}")
    calls = (aurus / "calls.txt").read_text().splitlines()
    check(len(calls), 15, "resumes by (subject, seed): only seed 2 runs")
    check_true(all(A.ONLY_INPUTS_FLAG in c for c in calls[10:]),
               "with -onlyInputsA when asked")

    dup = work / "dup.txt"
    dup.write_text(f"{corpus}/subjects/same/spec.tlsf\n" * 2)
    code, text = run("--aurus-root", str(aurus), "--subjects", str(dup))
    check((code, "also line 1" in text), (2, True),
          f"a subject listed twice is refused: {text}")
    (corpus / "subjects/exact/aurus.tlsf").unlink()
    code, text = run("--aurus-root", str(aurus))
    check((code, "aurus.tlsf is missing" in text), (2, True),
          f"an exact verdict without its aurus.tlsf is refused: {text}")

    bad = work / "solverr"
    bad.mkdir()
    (bad / "spec.tlsf").write_text(SPEC.format(n=2) + "SOLVERR\n")
    (work / "solverr.txt").write_text(f"{bad}/spec.tlsf\n")
    code, text = run("--aurus-root", str(aurus), "--subjects",
                     str(work / "solverr.txt"), "--out", str(work / "out2"))
    with (work / "out2" / A.RESULTS_CSV).open(newline="") as handle:
        got = [r["outcome"] for r in csv.DictReader(handle)]
    check((code, got, "solver fail to run" in text),
          (1, ["solver-error", "solver-error"], True),
          f"a run whose log shows a solver failing is solver-error, even with "
          f"solutions, and fails the phase: {text}")
finally:
    if saved_env is not None:
        os.environ[A.ROOT_ENV] = saved_env
    shutil.rmtree(work, ignore_errors=True)

if FAILURES:
    for failure in FAILURES:
        print(f"FAIL: {failure}")
    print(f"\n{len(FAILURES)} aurus_campaign.py test(s) failed.")
    sys.exit(1)
print("All aurus_campaign.py tests passed.")
