#!/usr/bin/env python3
"""Check journal_recovery.py on fixtures/journal/, then journal_reduce.py
--curves on its output.

usage: python3 scripts/test_journal_recovery.py [PEREDUR]

PEREDUR (default: this checkout) is a checkout with build-release/compare
built; COMPARE_BIN names the binary elsewhere, as run_experiments.py reads
it. Without the binary the fixture test is skipped and only the target
lookup runs, as in CI. Its scripts/score_curves.py and climb_free.py are the
ones journal_recovery.py calls. The
fixture's runs are not seeded mutants, so the test writes a registry whose
base column gives each fixture input a target:

  simple-arbiter-aurus  gen03_0009.tlsf of the full run, a result of its
                        climb: the full run recovers it only with the climb
  fsm                   gen02_0002.json of the base run at seed 0, whose
                        copy the killed run at seed 1 holds at 150 s
  psp-arbiter           its own unrealisable input, which no repair implies
  ColorSort (Spectra)   its own input; the run accumulated nothing

Writes only into a temporary directory. Exits 1 on the first failed check.
"""
import contextlib
import csv
import io
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import journal_recovery as rec  # noqa: E402
import journal_reduce as red  # noqa: E402

FIXTURE = HERE / "fixtures" / "journal"
TREE = FIXTURE / "results-journal-pilot"
SPECTRA = ("examples/spectra-syntech/SYNTECH15/unrealizable/"
           "ColorSortLTLUnrealizable1_790_ColorSort_unrealizable.spectra")
CHECKS = 0


def ok(cond, what):
    global CHECKS
    CHECKS += 1
    if not cond:
        sys.exit(f"FAIL: {what}")


def read(path):
    with open(path, newline="") as handle:
        return list(csv.DictReader(handle))


def quiet(fn, *args):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        rc = fn(*args)
    return rc, out.getvalue() + err.getvalue()


def run_dir(arm, scheme, spec, seed=0):
    return TREE / f"sweep_J_{arm}_{scheme}_wkoff_log_{spec}_seed{seed:02d}"


def registry(tmp, targets):
    """fixture/registry with each row's base set, plus a Spectra row."""
    out = tmp / "registry"
    out.mkdir()
    for lang, base in targets.items():
        rows = read(FIXTURE / "registry" / f"{lang}.csv")
        for r in rows:
            r["base"] = base
        red.write_csv(out / f"{lang}.csv", list(rows[0]), rows)
    fields = list(read(FIXTURE / "registry" / "psp.csv")[0])
    red.write_csv(out / "spectra.csv", fields, [dict(
        dict.fromkeys(fields, ""),
        id="st-ColorSortLTLUnrealizable1_790_ColorSort_unrealizable",
        language="spectra", path=SPECTRA, base=SPECTRA, role="subject")])
    return out


def test_targets(tmp):
    """seed.json's base_path, else its base in bases.tsv; else an error."""
    root = tmp / "root"
    subject = root / "examples" / "corpus" / "subjects" / "m1"
    subject.mkdir(parents=True)
    (root / "examples" / "b.spectra").write_text("")
    (root / "examples" / "corpus" / "bases.tsv").write_text(
        "# comment\nid\tpath\tcluster\tsource\n"
        "st-b\texamples/b.spectra\tB\tx\n")
    inp = "examples/corpus/subjects/m1/spec.spectra"
    seed = subject / "seed.json"
    seed.write_text(json.dumps({"base": "st-b",
                                "base_path": "examples/b.spectra"}))
    ok(rec.target_of(root, None, inp) == "examples/b.spectra",
       "target from seed.json's base_path")
    ok(rec.is_mutant(root, None, inp) and rec.is_mutant(
        root, {"base": "examples/b.spectra"}, None)
       and not rec.is_mutant(root, {"base": ""}, "examples/x/spec.tlsf")
       and not rec.is_mutant(root, None, None),
       "a mutant has a registry base or a seed.json")
    ok(rec.target_of(root, {"base": "examples/b.spectra"}, None)
       == "examples/b.spectra", "target from the registry's base")
    seed.write_text(json.dumps({"base": "st-b"}))
    ok(rec.target_of(root, {"base": ""}, inp) == "examples/b.spectra",
       "target from bases.tsv by seed.json's base")
    for content, why in (({"base": "st-none"}, "a base bases.tsv lacks"),
                         ({"base_path": "examples/gone.spectra"},
                          "a target that is not a file"),
                         (None, "no seed.json")):
        if content is None:
            seed.unlink()
        else:
            seed.write_text(json.dumps(content))
        try:
            rec.target_of(root, None, inp)
        except rec.TargetError:
            pass
        else:
            ok(False, f"{why} raises TargetError")


def test_fixture(tmp, peredur):
    targets = tmp / "targets"
    targets.mkdir()
    arbiter = targets / "arbiter.tlsf"
    arbiter.write_bytes((run_dir("full", "nsga2-apportion",
                                 "simple-arbiter-aurus") / "accumulated" /
                         "gen03_0009.tlsf").read_bytes())
    fsm = targets / "fsm.json"
    fsm.write_bytes((run_dir("base", "nsga2-apportion", "fsm") /
                     "accumulated" / "gen02_0002.json").read_bytes())
    reg = registry(tmp, {"tlsf": str(arbiter), "fretish": str(fsm),
                         "psp": "examples/psp-arbiter/spec.psp"})
    work = tmp / "trees"
    work.mkdir()
    tree = work / "results-journal-seeded"
    tree.symlink_to(TREE)
    (work / "results-journal-seeded.csv").write_bytes(
        (FIXTURE / "results-journal-pilot.csv").read_bytes())
    curves = tmp / "recovery-curves.csv"
    scratch = tmp / "scratch"
    common = ["--peredur", str(peredur), "--registry", str(reg),
              str(tree)]
    rc, text = quiet(rec.main, common + ["--out", str(curves), "--jobs", "4",
                                         "--scratch", str(scratch)])
    ok(rc == 0, f"recovery.py on the fixture:\n{text}")
    rows = read(curves)
    ok(len(rows) == 25 and list(rows[0]) == rec.FIELDS,
       f"{len(rows)} rows, columns {list(rows[0])}")
    by = {(r["arm"], r["spec"], r["seed"]): r for r in rows}
    full = by["full", "simple-arbiter-aurus", "0"]
    ok(full["input"] == "examples/simple-arbiter-aurus/spec.tlsf",
       f"the mutant's input, for its seed.json {full['input']}")
    ok(full["first_s"] == "0.322018" and full["first_search_s"] == "",
       f"the full run recovers its climbed target only with the climb {full}")
    ok(float(full["search_s"]) == round(0.361167578 - 0.009006915
                                        - 0.037851325, 6)
       and full["wall_s"] == "0.361168", f"full run's wall times {full}")
    ok((scratch / "rebuilds" / "seeded" / full["run_dir"] / "run.json")
       .exists() and not any((TREE / full["run_dir"]).glob("repair_*")),
       "the rebuild is in the scratch directory, not the run")
    lad = by["ladder", "fsm", "0"]
    ok(lad["first_s"] == lad["first_search_s"] != ""
       and lad["search_s"] == lad["wall_s"], f"a climb-free arm {lad}")
    cap = by["base", "fsm", "1"]
    ok(cap["first_s"] == cap["first_search_s"] == "150.0"
       and cap["wall_s"] == "7200.41", f"killed run, wall from harness {cap}")
    ok(by["base", "fsm", "3"]["wall_s"] == "1.2",
       "a crash's wall time from harness.json")
    ok(all(r["first_s"] == r["first_search_s"] == "" for r in rows
           if r["language"] in ("psp", "spectra")),
       "no repair implies an unrealisable target")
    ok(by["+novelty", "fsm", "0"]["arm"] == "+novelty",
       "arms in plot_recovery.py's names")

    # reduce.py reads the file back as the recovered columns.
    out = tmp / "reduced"
    rc, text = quiet(red.main, [str(tree), "--registry", str(reg),
                                "--curves", str(curves), "--out", str(out)])
    ok(rc == 0, f"reduce.py --curves:\n{text}")
    runs = {(r["arm"], r["spec"], r["seed"]): r for r in read(out / "runs.csv")}
    r = runs["full", "simple-arbiter-aurus", "0"]
    ok((r["recovered"], r["recovered_noclimb"], r["first_ideal_s"],
        r["first_ideal_noclimb_s"]) == ("1", "0", "0.322018", ""),
       f"reduce.py's full TLSF run {r}")
    r = runs["plus-novelty", "fsm", "0"]
    ok((r["recovered"], r["recovered_noclimb"]) == ("1", "1"),
       f"+novelty maps back to plus-novelty {r}")
    r = runs["base", "psp-arbiter", "0"]
    ok((r["recovered"], r["recovered_noclimb"]) == ("0", "0"),
       f"unrecovered PSP run {r}")
    rc, text = quiet(red.main, [str(tree), "--registry", str(reg),
                                "--curves", str(curves), "--check-inputs"])
    ok("OK       recovery" in text, f"check mode reads recovery:\n{text}")

    # A missing target stops the script before any scoring.
    bare = tmp / "bare"
    bare.mkdir()
    for lang in ("tlsf", "fretish", "psp"):
        (bare / f"{lang}.csv").write_bytes(
            (reg / f"{lang}.csv").read_bytes())
    rc, text = quiet(rec.main, ["--peredur", str(peredur), "--registry",
                                str(bare), str(tree), "--out",
                                str(tmp / "none.csv")])
    ok(rc == 2 and "ColorSort" in text and not (tmp / "none.csv").exists(),
       f"a run without a target fails the script:\n{text}")

    # A failed compare leaves its runs out and exits 1. Run apart, since
    # run_experiments reads COMPARE_BIN when it is first imported.
    proc = subprocess.run(
        [sys.executable, "-I", str(HERE / "journal_recovery.py"), *common,
         "--compare-timeout", "60", "--out", str(tmp / "failed.csv")],
        env={**os.environ, "COMPARE_BIN": "/bin/false"},
        capture_output=True, text=True)
    left = read(tmp / "failed.csv")
    ok(proc.returncode == 1 and len(left) == 3 and
       all(r["first_s"] == "" for r in left),
       f"failed compares: exit {proc.returncode}, rows "
       f"{[r['run_dir'] for r in left]}")


def main():
    if len(sys.argv) > 2:
        sys.exit(__doc__.split("\n\n")[1])
    peredur = Path(sys.argv[1] if len(sys.argv) == 2
                   else HERE.parent).resolve()
    compare = Path(os.environ.get("COMPARE_BIN",
                                  peredur / "build-release" / "compare"))
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        test_targets(tmp)
        if compare.exists():
            test_fixture(tmp, peredur)
        else:
            print(f"skipping the fixture test: no {compare}")
    print(f"ok: {CHECKS} checks")


if __name__ == "__main__":
    main()
