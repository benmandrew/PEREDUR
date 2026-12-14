#!/usr/bin/env python3
"""Tests for the pooled pass over TLSF, Spectra and AuRUS: pool_members.py's
text nodes and `aurus` arm, aurus_maximal.py, and fingerprint_members.py's
TLSF node files.

No pytest dependency: run it directly (``python3 scripts/test_pooled_tlsf.py``).
Like test_pooled.py it records every failure and reports them together at the
end. The tools are stubs, except in the last section, which runs the built
fpdraw and maximal over small TLSF and Spectra fixtures when it finds them
($FPDRAW and $PEREDUR_MAXIMAL, else build/ or build-release/), and says so
when it skips.
"""

import csv
import gzip
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

SCRIPTS = Path(__file__).resolve().parent
REPO_ROOT = SCRIPTS.parent
sys.path.insert(0, str(SCRIPTS))
import pooled_design as PD  # noqa: E402

POOL_MEMBERS_PY = SCRIPTS / "pool_members.py"
AURUS_MAXIMAL_PY = SCRIPTS / "aurus_maximal.py"
FINGERPRINT_MEMBERS_PY = SCRIPTS / "fingerprint_members.py"

FAILURES: list = []


def fail(msg):
    print(f"FAIL: {msg}")
    FAILURES.append(msg)


def check(got, want, msg):
    if got != want:
        fail(f"{msg}\n  got:  {got!r}\n  want: {want!r}")


def check_true(cond, msg):
    if not cond:
        fail(msg)


def tlsf(assert_: str, guarantee: str = "", tail: str = "") -> str:
    """A one-input, one-output basic-TLSF file."""
    body = f"  ASSERT {{\n    {assert_};\n  }}\n"
    if guarantee:
        body += f"  GUARANTEE {{\n    {guarantee};\n  }}\n"
    return ("INFO {\n  TITLE: \"t\"\n  DESCRIPTION: \"t\"\n"
            "  SEMANTICS: Mealy\n  TARGET: Mealy\n}\n\n"
            "MAIN {\n  INPUTS {\n    r;\n  }\n  OUTPUTS {\n    g;\n  }\n"
            f"{body}}}\n{tail}")


SPECTRA = """module Tiny
  env boolean req;
  sys boolean grant;

assumption
  GF (req);

guarantee
  G (req -> next(grant));

guarantee
  GF (!grant);
"""

# Three repairs. B again in another printer's spacing, with AuRUS's trailing
# comments, is still B.
A = tlsf("r -> X g")
B = tlsf("r -> X g", "G F g")
B_AURUS = B.replace("    G F g;", "     G F g;") + "//fitness: 0.7\n//semantic: 0.0"
C = tlsf("g")
D = tlsf("r -> X !g")


def write_runs(root: Path) -> None:
    """PEREDUR runs (arms x/full and x/base) of a TLSF subject `t` and a
    Spectra subject `sp`, whose repairs are TLSF, at seeds 0 and 1, and AuRUS
    runs of `t`."""
    for subject, level in ((s, lv) for s in ("t", "sp") for lv in ("full", "base")):
        for seed, specs in ((0, [A, B]), (1, [C])):
            run = root / "res" / f"{level}_x_{subject}_seed{seed:02d}"
            (run / "accumulated").mkdir(parents=True)
            (run / "run.json").write_text("{}")
            names = []
            for k, text in enumerate(specs):
                names.append(f"gen01_{k:04d}.tlsf")
                (run / "accumulated" / names[-1]).write_text(text)
            (run / "accumulated" / "maximal.tsv").write_text(
                "file\n" + "".join(f"{n}\n" for n in names))
            (run / "repair_0.tlsf").write_text(specs[0])
            (run / "repair_0.fitness.json").write_text("{}")
    for seed, specs in ((0, [B_AURUS, C]), (1, [])):
        run = root / "aurus" / "t" / f"seed-{seed:02d}"
        run.mkdir(parents=True)
        for k, text in enumerate(specs):
            (run / f"spec{k}.tlsf").write_text(text)
        (run / "out.txt").write_text(f"Num. of Solutions: {len(specs)}\n")


def write_design(path: Path, members: str = "maximal", aurus: bool = True) -> None:
    contrasts = ['{ name = "c", a = "x/full", b = "aurus" }' if aurus else
                 '{ name = "c", a = "x/full", b = "x/base" }']
    text = f"""
[[groups]]
results = "res"
run_dir = "{{level}}_{{scheme}}_{{subject}}_seed{{seed:02d}}"
seeds = "0-1"
members = "{members}"
subjects = ["t"]
contrasts = [ {contrasts[0]} ]
"""
    if aurus:
        text += """[groups.sources]
"aurus" = { results = "aurus", run_dir = "{subject}/seed-{seed:02d}", members = "aurus" }
"""
    text += """
[[groups]]
results = "res"
run_dir = "{level}_{scheme}_{subject}_seed{seed:02d}"
seeds = "0-1"
subjects = ["sp"]
contrasts = [ { name = "c", a = "x/full", b = "x/base" } ]
[groups.sources]
"x/base" = { seeds = "0-1" }
"""
    path.write_text(text)


def read_pool(path: Path) -> list:
    with gzip.open(path, "rt") as handle:
        return [json.loads(line) for line in handle]


def run_py(*argv, env=None) -> subprocess.CompletedProcess:
    return subprocess.run([sys.executable, *map(str, argv)], capture_output=True,
                          text=True, env=dict(os.environ, **(env or {})))


# ── pooled_design.py: the aurus arm ───────────────────────────────────────────

def design_body(arm: str, members: str) -> dict:
    return {"groups": [{"results": "r", "run_dir": "d", "seeds": "0",
                        "subjects": ["s"],
                        "contrasts": [{"name": "c", "a": "s/a", "b": arm}],
                        "sources": {arm: {"members": members}}}]}


rec = PD.parse_design(design_body("aurus", "aurus"))["subjects"]["s"]
check((rec["arms"], rec["sources"]["aurus"]["members"]), (["s/a", "aurus"], "aurus"),
      "the bare arm aurus is accepted with members = \"aurus\"")
for arm, members in (("aurus", "maximal"), ("s/b", "aurus")):
    try:
        PD.parse_design(design_body(arm, members))
        got = "accepted"
    except PD.DesignError as exc:
        got = str(exc)
    check_true("goes with the arm 'aurus'" in got,
               f"arm {arm} with members {members} must be refused ({got!r})")
try:
    PD.parse_design({"groups": [{"results": "r", "run_dir": "d", "seeds": "0",
                                 "subjects": ["s"], "contrasts": [
                                     {"name": "c", "a": "s/a", "b": "other"}]}]})
    got = "accepted"
except PD.DesignError as exc:
    got = str(exc)
check_true("is not <scheme>/<level>" in got,
           f"a bare arm other than aurus is still refused ({got!r})")

# ── pool_members.py over TLSF, Spectra and AuRUS ──────────────────────────────

root = Path(tempfile.mkdtemp(prefix="pooled-tlsf-"))
try:
    write_runs(root)
    design = root / "design.toml"
    write_design(design)
    members = root / "members"
    proc = run_py(POOL_MEMBERS_PY, design, members, "--root", root)
    check((proc.returncode, "t: 2 run director(ies) missing or unfinished"
           in proc.stderr), (1, True),
          f"an AuRUS run with no maximal.tsv is unfinished: {proc.stderr}")
    # aurus_maximal.py's output, written by hand here.
    (root / "aurus" / "t" / "seed-00" / "maximal.tsv").write_text(
        "file\tclass\nspec0.tlsf\t0\nspec1.tlsf\t1\n")
    (root / "aurus" / "t" / "seed-01" / "maximal.tsv").write_text("file\tclass\n")
    proc = run_py(POOL_MEMBERS_PY, design, members, "--root", root)
    check(proc.returncode, 0, f"a TLSF, Spectra and AuRUS pool exits 0: "
                              f"{proc.stderr}")
    pooled = read_pool(members / "t.jsonl.gz")
    check([(n["node"], n["arms"], n["n"], n["ext"]) for n in pooled],
          [(0, ["x/full"], {"x/full": 1}, ".tlsf"),
           (1, ["aurus", "x/full"], {"x/full": 1, "aurus": 1}, ".tlsf"),
           (2, ["aurus", "x/full"], {"x/full": 1, "aurus": 1}, ".tlsf")],
          "TLSF text identical but for comments and spacing is one node, "
          "across PEREDUR and AuRUS")
    check((pooled[0]["spec"], pooled[1]["spec"]), (A, B),
          "a text node keeps its first member's text whole")
    check(pooled[1]["members"],
          [["x/full", 0, "accumulated/gen01_0001.tlsf"],
           ["aurus", 0, "spec0.tlsf"]],
          "an AuRUS member is named relative to its run directory")
    index = {(r["subject"], r["arm"]): r for r in csv.DictReader(
        open(members / "index.csv", newline=""))}
    check((index[("t", "aurus")]["runs"], index[("t", "aurus")]["runs_empty"],
           index[("t", "aurus")]["nodes"]), ("2", "1", "2"),
          "an AuRUS run with no solutions is a finished, empty run")
    sp = read_pool(members / "sp.jsonl.gz")
    check(([n["arms"] for n in sp], [n["ext"] for n in sp]),
          ([["x/base", "x/full"]] * 3, [".tlsf"] * 3),
          "a Spectra run's .tlsf repairs pool as TLSF nodes")
    first = (members / "t.jsonl.gz").read_bytes()
    run_py(POOL_MEMBERS_PY, design, members, "--root", root, "--subjects", "t")
    check((members / "t.jsonl.gz").read_bytes(), first,
          "a re-pool of text nodes gives the same bytes")

    write_design(design, members="output", aurus=False)
    proc = run_py(POOL_MEMBERS_PY, design, members, "--root", root,
                  "--subjects", "t")
    out = read_pool(members / "t.jsonl.gz")
    check((proc.returncode, [(n["spec"], n["members"][0][2]) for n in out]),
          (0, [(A, "repair_0.tlsf"), (C, "repair_0.tlsf")]),
          f"members = \"output\" pools repair_N.tlsf and skips the fitness "
          f"sidecar: {proc.stderr}")
finally:
    shutil.rmtree(root, ignore_errors=True)

# ── aurus_maximal.py against a stub maximal ───────────────────────────────────

STUB_MAXIMAL = """#!/usr/bin/env python3
import os, sys
files = [a for a in sys.argv[1:] if a.endswith(".tlsf")]
with open(os.path.join(os.path.dirname(os.path.abspath(__file__)),
                       "maximal-calls.txt"), "a") as h:
    h.write(" ".join(sys.argv[1:]) + "\\n")
texts = [open(f).read() for f in files]
if any("unparsable" in t for t in texts):
    print(f"files      {len(files)}\\ndistinct   0\\nmaximal    0\\n"
          f"classes    0\\nunparsed   1\\n")
    sys.exit(0)
# Every distinct text survives in its own class, the first file of each.
seen = {}
for f, t in zip(files, texts):
    seen.setdefault(t, []).append(f)
print(f"files      {len(files)}\\ndistinct   {len(seen)}\\n"
      f"maximal    {len(seen)}\\nclasses    {len(seen)}\\n")
for k, fs in enumerate(seen.values()):
    extra = f"  (+{len(fs) - 1} identical)" if len(fs) > 1 else ""
    print(f"class {k}  {fs[0]}{extra}")
"""

root = Path(tempfile.mkdtemp(prefix="aurus-maximal-"))
try:
    stub = root / "maximal"
    stub.write_text(STUB_MAXIMAL)
    stub.chmod(0o755)
    out = root / "aurus"
    runs = {("t", 0): ["x", "y", "x"] + ["z"] * 9, ("t", 1): [],
            ("u", 0): ["unparsable"], ("t", 2): ["w"]}
    for (subject, seed), texts in runs.items():
        run = out / subject / f"seed-{seed:02d}"
        run.mkdir(parents=True)
        for k, text in enumerate(texts):
            (run / f"spec{k}.tlsf").write_text(text)
    # (t, 2) has no row: it was cut short, so it is no run of the phase.
    with open(out / "aurus_results.csv", "w", newline="") as handle:
        w = csv.writer(handle)
        w.writerow(["subject", "seed", "out_dir"])
        for subject, seed in (("t", 0), ("t", 1), ("u", 0)):
            w.writerow([subject, seed, f"{subject}/seed-{seed:02d}"])

    proc = run_py(AURUS_MAXIMAL_PY, out, "--maximal", stub, "--jobs", "2")
    check((proc.returncode, "could not parse 1 of 1" in proc.stderr),
          (1, True), f"a run with an unparsable solution fails: {proc.stderr}")
    check((out / "t" / "seed-00" / "maximal.tsv").read_text(),
          "file\tclass\nspec0.tlsf\t0\nspec1.tlsf\t1\nspec3.tlsf\t2\n",
          "maximal.tsv lists each survivor once, by its name in the run, in "
          "AuRUS's numeric order (spec3 before spec10)")
    check((out / "t" / "seed-01" / "maximal.tsv").read_text(), "file\tclass\n",
          "a run with no solution gets a header alone, without calling maximal")
    check_true(not (out / "u" / "seed-00" / "maximal.tsv").exists(),
               "a failed run gets no maximal.tsv")
    check_true(not (out / "t" / "seed-02" / "maximal.tsv").exists(),
               "a run aurus_results.csv does not record is left alone")
    calls = (root / "maximal-calls.txt").read_text().splitlines()
    check_true(all("--order pair" in c and "--jobs 2" in c for c in calls),
               f"maximal runs under the pair order with --jobs: {calls}")
    (root / "maximal-calls.txt").unlink()
    (out / "u" / "seed-00" / "spec0.tlsf").write_text("fine")
    proc = run_py(AURUS_MAXIMAL_PY, out, "--maximal", stub)
    calls = (root / "maximal-calls.txt").read_text().splitlines()
    check((proc.returncode, len(calls), "u/seed-00" in calls[0]), (0, 1, True),
          "a rerun reduces only the runs with no maximal.tsv")
finally:
    shutil.rmtree(root, ignore_errors=True)

# ── fingerprint_members.py: TLSF node files ───────────────────────────────────

STUB_FPDRAW = """#!/usr/bin/env python3
import sys
if sys.argv[1] == "ltl":
    print("signals\\tg r ")
    for p in open(sys.argv[3]).read().split():
        print(p + "\\tA\\tG\\tG")
else:
    for k, p in enumerate(open(sys.argv[3]).read().split()):
        print(p + "\\t" + f"{k + 1:016x}")
"""
STUB_DRAW = """#!/usr/bin/env python3
import sys
ltl, n, seed, out = sys.argv[1:5]
open(out, "w").write("0 1 r=1\\n" * int(n))
open(out + ".meta", "w").write("".join(
    f"{i}\\tx\\t0\\tSAT\\t1\\tNone\\n" for i in range(int(n))))
"""

root = Path(tempfile.mkdtemp(prefix="fingerprint-tlsf-"))
try:
    (root / "fpdraw").write_text(STUB_FPDRAW)
    (root / "fpdraw").chmod(0o755)
    (root / "draw.py").write_text(STUB_DRAW)
    (root / "members").mkdir()
    with gzip.open(root / "members" / "minepump.jsonl.gz", "wt") as handle:
        for k, text in enumerate((A, B_AURUS)):
            handle.write(json.dumps({"node": k, "arms": ["aurus"],
                                     "members": [["aurus", 0, f"spec{k}.tlsf"]],
                                     "spec": text, "ext": ".tlsf"}) + "\n")
    (root / "subjects.txt").write_text("minepump\n")
    proc = run_py(FINGERPRINT_MEMBERS_PY, root / "subjects.txt",
                  root / "members", root / "work", root / "out", "--words", "3",
                  "--workers", "1", "--fpdraw", root / "fpdraw",
                  "--draw-script", root / "draw.py")
    nodes = root / "work" / "minepump" / "nodes"
    check((proc.returncode, sorted(p.name for p in nodes.iterdir()),
           (nodes / "00001.tlsf").read_text()),
          (0, ["00000.tlsf", "00001.tlsf"], B_AURUS),
          f"a TLSF node is written as its text under its extension: "
          f"{proc.stdout} {proc.stderr}")
    check((root / "out" / "minepump" / "fp.tsv").read_text().splitlines()[1],
          f"{nodes / '00001.tlsf'}\t{2:016x}", "and fingerprinted by that path")
finally:
    shutil.rmtree(root, ignore_errors=True)

# ── the built fpdraw and maximal over TLSF and Spectra fixtures ───────────────


def built(env_key: str, name: str):
    if os.environ.get(env_key):
        return Path(os.environ[env_key])
    for build in ("build", "build-release"):
        if (REPO_ROOT / build / name).is_file():
            return REPO_ROOT / build / name
    return None


FPDRAW = built("FPDRAW", "fpdraw")
MAXIMAL = built("PEREDUR_MAXIMAL", "maximal")
root = Path(tempfile.mkdtemp(prefix="fpdraw-tlsf-"))
try:
    if FPDRAW is None:
        print("skip: no built fpdraw (cmake --build build --target fpdraw)")
    else:
        w_spec = root / "w.tlsf"
        w_spec.write_text(tlsf("r -> X g", "g W r"))
        spectra = root / "tiny.spectra"
        spectra.write_text(SPECTRA)
        (root / "list").write_text(f"{w_spec}\n")
        proc = subprocess.run([FPDRAW, "ltl", w_spec, root / "list"],
                              capture_output=True, text=True)
        lines = proc.stdout.splitlines()
        row = lines[1].split("\t") if len(lines) > 1 else []
        check((proc.returncode, lines[:1], len(row)),
              (0, ["signals\tg r "], 4),
              f"fpdraw ltl reads a TLSF list: {proc.stderr}")
        check_true(row and " W " not in row[2] and "true" not in row[1],
                   f"its rows are black's text, W rewritten away and the "
                   f"constants respelled: {row}")
        check(row[3].split("\x1f") if row else [],
              ["G((r) -> (X(g)))", "(r) R ((g) | (r))"],
              "each guarantee is one live conjunct, ASSERT under G")
        proc = subprocess.run([FPDRAW, "ltl", spectra, root / "list"],
                              capture_output=True, text=True)
        check((proc.returncode, proc.stdout.splitlines()[0]),
              (0, "signals\te_req g r s_grant "),
              f"a Spectra subject input is read through the importer: "
              f"{proc.stderr}")

        # G(r -> X g), and the Spectra one under GF req.
        words = root / "words"
        words.write_text("0 1 r=0 g=0\n0 1 r=1 g=0\n0 1 r=1 g=1\n")
        (root / "list").write_text(f"{root / 'a.tlsf'}\n")
        (root / "a.tlsf").write_text(A)
        proc = subprocess.run([FPDRAW, "eval", words, root / "list", "1"],
                              capture_output=True, text=True)
        check((proc.returncode, proc.stdout),
              (0, f"{root / 'a.tlsf'}\t{0b101:016x}\n"),
              f"fpdraw eval fingerprints a TLSF repair: {proc.stderr}")
        words.write_text("0 1 e_req=0 s_grant=0\n0 1 e_req=1 s_grant=1\n")
        (root / "list").write_text(f"{spectra}\n")
        proc = subprocess.run([FPDRAW, "eval", words, root / "list", "1"],
                              capture_output=True, text=True)
        check((proc.returncode, proc.stdout),
              (0, f"{spectra}\t{0b01:016x}\n"),
              f"and a Spectra one, lowered as PEREDUR lowers it: {proc.stderr}")
    if MAXIMAL is None:
        print("skip: no built maximal")
    else:
        run = root / "aurus" / "t" / "seed-00"
        run.mkdir(parents=True)
        # The pair order is section by section on TLSF: B_AURUS (B with
        # AuRUS's comments) has A's ASSERT and a GUARANTEE A lacks, so it
        # dominates A. C, B_AURUS and D are pairwise incomparable, C because
        # its GUARANTEE section is empty where B's is not.
        for k, text in enumerate((A, C, B_AURUS, D)):
            (run / f"spec{k}.tlsf").write_text(text)
        (root / "aurus" / "aurus_results.csv").write_text(
            "subject,seed,out_dir\nt,0,t/seed-00\n")
        proc = run_py(AURUS_MAXIMAL_PY, root / "aurus", "--maximal", MAXIMAL,
                      "--jobs", "2")
        check((proc.returncode, (run / "maximal.tsv").read_text()
               if (run / "maximal.tsv").exists() else None),
              (0, "file\tclass\nspec1.tlsf\t0\nspec2.tlsf\t1\n"
                  "spec3.tlsf\t2\n"),
              f"the built maximal keeps an AuRUS run's maximal set, "
              f"comments and all: {proc.stderr}")
finally:
    shutil.rmtree(root, ignore_errors=True)

if FAILURES:
    print(f"\n{len(FAILURES)} TLSF pooled-pass test(s) failed.")
    sys.exit(1)
print("All TLSF pooled-pass tests passed.")
