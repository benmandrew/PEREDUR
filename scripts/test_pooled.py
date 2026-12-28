#!/usr/bin/env python3
"""Tests for the pooled pass's scripts: fingerprint_members.py,
pool_members.py, pooled_design.py and pooled_reduce.py.

No pytest dependency: run it directly (``python scripts/test_pooled.py``). Like
test_campaign.py, it records every failure and reports them together at the
end, exiting non-zero once the whole run is done. Nothing here touches a lab
machine: the tools the scripts call are stubs.
"""

import csv
import json
import os
import random
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))


FAILURES: list = []


def fail(msg):
    """Record a failure and carry on, as test_campaign.py's fail does."""
    print(f"FAIL: {msg}")
    FAILURES.append(msg)


def check(got, want, msg):
    if got != want:
        fail(f"{msg}\n  got:  {got!r}\n  want: {want!r}")


def check_true(cond, msg):
    if not cond:
        fail(msg)


# ── fingerprint_members.py ────────────────────────────────────────────────────
#
# The driver against a stub fpdraw and a stub draw script: what is checked is
# the bookkeeping (resume, progress) and the fingerprints it writes.

FINGERPRINT_MEMBERS_PY = Path(__file__).resolve().parent / "fingerprint_members.py"
STUB_FPDRAW = """#!/usr/bin/env python3
import json, os, sys
here = os.path.dirname(os.path.abspath(__file__))
with open(os.path.join(here, "fpdraw-calls.txt"), "a") as h:
    h.write(sys.argv[1] + " " + os.environ.get("FPDRAW_UNGLUE", "-") + "\\n")
if sys.argv[1] == "ltl":
    print("signals\\ta ")
    for p in open(sys.argv[3]).read().split():
        print(p + "\\tA\\tG\\tG")
else:
    for p in open(sys.argv[3]).read().split():
        print(p + "\\t" + json.load(open(p))["fp"])
"""
STUB_DRAW = """#!/usr/bin/env python3
import os, sys
ltl, n, seed, out = sys.argv[1:5]
rows = open(ltl).read().splitlines()[1:]
open(out, "w").write("0 1 a=1\\n" * int(n))
open(out + ".meta", "w").write("".join(
    f"{i}\\t{rows[i % len(rows)].split()[0]}\\t0\\t"
    + os.environ.get("STUB_RESULT", "SAT") + "\\t1\\tNone\\n"
    for i in range(int(n))))
"""

fm_root = Path(tempfile.mkdtemp(prefix="fingerprint-members-"))
try:
    import gzip as _gzip
    fpdraw = fm_root / "fpdraw"
    fpdraw.write_text(STUB_FPDRAW)
    fpdraw.chmod(0o755)
    draw = fm_root / "draw.py"
    draw.write_text(STUB_DRAW)
    members = fm_root / "members"
    members.mkdir()
    nodes = [("03", [["directed", 0, "a.json"], ["uniform", 1, "b.json"]]),
             ("01", [["directed", 2, "c.json"]]),
             ("03", [["uniform", 3, "d.json"]]),
             ("04", [["uniform", 4, "e.json"]])]
    with _gzip.open(members / "fsm.jsonl.gz", "wt") as handle:
        for i, (fp, mem) in enumerate(nodes):
            handle.write(json.dumps({"node": i, "members": mem,
                                     "spec": {"fp": fp, "i": i}}) + "\n")
    with _gzip.open(members / "rad-core-1.jsonl.gz", "wt") as handle:
        handle.write(json.dumps({"node": 0, "members": [["directed", 0, "x"]],
                                 "spec": {"fp": "01"}}) + "\n")
    # A subject no run kept a repair of: its pool is empty.
    with _gzip.open(members / "empty.jsonl.gz", "wt") as handle:
        pass
    subjects = fm_root / "subjects-h.txt"
    subjects.write_text("fsm\nrad-core-1\nempty\n")
    work, out = fm_root / "work", fm_root / "out"
    manifest = fm_root / "m.json"

    def run_fm(**env) -> subprocess.CompletedProcess:
        return subprocess.run(
            [sys.executable, str(FINGERPRINT_MEMBERS_PY), str(subjects),
             str(members), str(work), str(out),
             "--words", "5", "--workers", "1", "--fpdraw", str(fpdraw),
             "--draw-script", str(draw), "--manifest", str(manifest)],
            capture_output=True, text=True, env=dict(os.environ, **env))

    proc = run_fm(STUB_RESULT="ERROR")
    check(proc.returncode, 1, f"a draw black answered ERROR on fails: "
                              f"{proc.stdout}")
    check_true("ERROR on 5 of 5" in proc.stdout,
               "naming the count")
    check_true(not (out / "fsm" / "words").exists(),
               "and leaving no words behind to resume from")

    proc = run_fm()
    check(proc.returncode, 0, f"a clean pass exits 0: {proc.stdout} {proc.stderr}")
    fp_rows = (out / "fsm" / "fp.tsv").read_text().splitlines()
    check([r.split("\t") for r in fp_rows],
          [[str(work / "fsm" / "nodes" / f"{i:05d}.json"), fp]
           for i, (fp, _) in enumerate(nodes)],
          "fp.tsv holds each node file's fingerprint")
    check(len((work / "fsm" / "members.list").read_text().split()), 5,
          "a node is drawn once per member that holds it")
    check(json.loads((work / "fsm" / "nodes" / "00002.json").read_text()),
          {"fp": "03", "i": 2}, "the node file is the pooled spec")
    calls = (fm_root / "fpdraw-calls.txt").read_text().split("\n")
    check([c for c in calls if c.startswith("eval")], ["eval 0", "eval 1"],
          "FPDRAW_UNGLUE is set on rad-core-* alone")
    done_rows = list(csv.DictReader(open(out / "done-subjects-h.csv")))
    check([(r["subject"], r["nodes"]) for r in done_rows],
          [("empty", "0"), ("fsm", "4"), ("rad-core-1", "1")],
          "each finished subject appends one progress row, the empty pool "
          "in the failed pass, as it draws nothing")
    check(((out / "empty" / "fp.tsv").read_text(),
           (out / "empty" / "words").read_text()), ("", ""),
          "an empty pool is done with no draw: empty words and fp.tsv")
    meta = json.loads(manifest.read_text())
    check((meta["kind"], meta["planned"], meta["missing"], meta["out"]),
          ("fingerprint", 3, 0, str(out / "done-subjects-h.csv")),
          "the manifest names the progress file status counts")

    (fm_root / "fpdraw-calls.txt").unlink()
    proc = run_fm()
    check((proc.returncode, (fm_root / "fpdraw-calls.txt").exists()),
          (0, False), "a rerun skips every finished subject")
    check(len(list(csv.DictReader(open(out / "done-subjects-h.csv")))), 3,
          "and appends no progress row")
    (out / "fsm" / "fp.tsv").unlink()
    proc = run_fm()
    calls = (fm_root / "fpdraw-calls.txt").read_text().split("\n")
    check((proc.returncode, [c.split()[0] for c in calls if c]),
          (0, ["eval"]), "a subject missing only its fp.tsv is evaluated "
                         "again without re-drawing")

    # A subject records the pool it was drawn from, and is drawn again,
    # its progress row replaced, once that pool changes.
    import hashlib as _hashlib
    pool = members / "fsm.jsonl.gz"
    check((out / "fsm" / "members.sha256").read_text().strip(),
          _hashlib.sha256(pool.read_bytes()).hexdigest(),
          "a finished subject stamps the pool it was drawn from")
    with _gzip.open(pool, "wt") as handle:
        for i, (fp, mem) in enumerate(nodes[:3]):
            handle.write(json.dumps({"node": i, "members": mem,
                                     "spec": {"fp": fp, "i": i}}) + "\n")
    (fm_root / "fpdraw-calls.txt").unlink()
    proc = run_fm()
    calls = (fm_root / "fpdraw-calls.txt").read_text().split()
    check((proc.returncode, [c for c in calls if c in ("ltl", "eval")]),
          (0, ["ltl", "eval"]), f"a changed pool is drawn again: {proc.stdout}")
    check(len((out / "fsm" / "fp.tsv").read_text().splitlines()), 3,
          "from its new nodes")
    rows = list(csv.DictReader(open(out / "done-subjects-h.csv")))
    check(sorted((r["subject"], r["nodes"]) for r in rows),
          [("empty", "0"), ("fsm", "3"), ("rad-core-1", "1")],
          "with one progress row a subject")
    # Drawn before the stamp existed: the pool's time decides.
    (out / "fsm" / "members.sha256").unlink()
    (fm_root / "fpdraw-calls.txt").unlink()
    fp_time = (out / "fsm" / "fp.tsv").stat().st_mtime
    os.utime(pool, (fp_time - 60, fp_time - 60))
    proc = run_fm()
    check((proc.returncode, (fm_root / "fpdraw-calls.txt").exists()),
          (0, False), "an unstamped subject older than its pool is kept")
    os.utime(pool, (fp_time + 60, fp_time + 60))
    proc = run_fm()
    calls = (fm_root / "fpdraw-calls.txt").read_text().split()
    check((proc.returncode, [c for c in calls if c in ("ltl", "eval")]),
          (0, ["ltl", "eval"]),
          "an unstamped subject whose pool is newer is drawn again")

    # --share K/N keeps the subjects at positions i % N == K, in file order.
    for share, want in (("0/2", ["empty", "fsm"]), ("1/2", ["rad-core-1"])):
        out = fm_root / f"out-{share.replace('/', '-')}"
        proc = subprocess.run(
            [sys.executable, str(FINGERPRINT_MEMBERS_PY), str(subjects),
             str(members), str(work), str(out), "--words", "5",
             "--workers", "1", "--fpdraw", str(fpdraw), "--draw-script",
             str(draw), "--share", share],
            capture_output=True, text=True)
        check((proc.returncode, sorted(r["subject"] for r in csv.DictReader(
            open(out / "done-subjects-h.csv")))), (0, want),
            f"--share {share} fingerprints only its subjects: {proc.stderr}")
    for bad in ("2/2", "1", "a/b", "-1/2"):
        proc = subprocess.run(
            [sys.executable, str(FINGERPRINT_MEMBERS_PY), str(subjects),
             str(members), str(work), str(fm_root / "out-bad"),
             "--share", bad], capture_output=True, text=True)
        check_true(proc.returncode == 2 and "K/N" in proc.stderr,
                   f"--share {bad} is refused: {proc.stderr}")
finally:
    shutil.rmtree(fm_root, ignore_errors=True)

# ── pooled design: pool_members.py, fingerprint_members.py, pooled_reduce.py ──
#
# One design read by the pool and the reduction. Arms x/full, x/base and
# x/only, contrasts full and only against base. Each subject's runs hold, at
# seed 0:
#   full: n0 = {fp 01, i 0}
#   base: n1 = {fp 03, i 1}
#   only: n1 again (one node, two arms), n2 = {fp 01, i 3}, n3 = {fp 07, i 4}

SCRIPTS = Path(__file__).resolve().parent
POOL_MEMBERS_PY = SCRIPTS / "pool_members.py"
POOLED_REDUCE_PY = SCRIPTS / "pooled_reduce.py"
sys.path.insert(0, str(SCRIPTS))
import pooled_design as PD  # noqa: E402
import pooled_reduce as PR  # noqa: E402

pd_root = Path(tempfile.mkdtemp(prefix="pooled-design-"))
try:
    import gzip as _gzip
    design = pd_root / "design.toml"

    def write_design(seeds: str, extra: str = "") -> None:
        design.write_text(f"""
[[groups]]
results = "res"
run_dir = "{{level}}_{{scheme}}_{{subject}}_seed{{seed:02d}}"
seeds = "{seeds}"
subjects = ["fsm", "big"]
contrasts = [
  {{ name = "full", a = "x/full", b = "x/base" }},
  {{ name = "only-a", a = "x/only", b = "x/base", family = "only" }},
]
{extra}""")

    write_design("0-1")
    rec = PD.load_design(str(design))["subjects"]
    check((rec["fsm"]["arms"], rec["fsm"]["seeds"],
           [c["family"] for c in rec["fsm"]["contrasts"]]),
          (["x/full", "x/base", "x/only"], [0, 1], ["full", "only"]),
          "a design gives each subject its arms in contrast order and its "
          "seeds, and a contrast its own family by default")
    check(PD.parse_seeds("0-2,15-16", "s"), [0, 1, 2, 15, 16],
          "seeds take ranges and lists")
    for body, expect_in, why in (
        ({"groups": [{"results": "r", "run_dir": "{x}", "seeds": "0",
                      "subjects": ["s"], "contrasts": [
                          {"name": "c", "a": "s/a", "b": "s/b"}]}]},
         "run_dir may use only", "a run_dir naming an unknown field"),
        ({"groups": [{"results": "r", "run_dir": "d", "seeds": "0",
                      "subjects": ["s"], "sampled": ["s"], "contrasts": [
                          {"name": "c", "a": "s/a", "b": "s/b"}]}]},
         "unknown key(s) sampled", "a key the design does not read"),
        ({"groups": [{"results": "r", "run_dir": "d", "seeds": "0",
                      "subjects": ["s"], "contrasts": [
                          {"name": "c", "a": "base", "b": "s/b"}]}]},
         "is not <scheme>/<level>", "an arm without its scheme"),
        ({"groups": [{"results": "r", "run_dir": "d", "seeds": "0-1,1",
                      "subjects": ["s"], "contrasts": [
                          {"name": "c", "a": "s/a", "b": "s/b"}]}]},
         "repeats a seed", "a repeated seed"),
        ({"groups": [{"results": "r", "run_dir": "d", "seeds": "0",
                      "subjects": ["s"], "contrasts": [
                          {"name": "c", "a": "s/a", "b": "s/a"}]}]},
         "the same arm", "a contrast of an arm with itself"),
    ):
        try:
            PD.parse_design(body)
            got = "accepted"
        except PD.DesignError as exc:
            got = str(exc)
        check_true(expect_in in got, f"{why} must be refused ({got!r})")
    src = PD.parse_design({"groups": [{
        "results": "r", "run_dir": "d", "seeds": "0-3", "members": "output",
        "subjects": ["s"],
        "contrasts": [{"name": "c", "a": "s/a", "b": "s/b"}],
        "sources": {"s/b": {"results": "r2", "seeds": "0-1,5"}}}]})["subjects"]["s"]
    check((src["sources"]["s/a"], src["sources"]["s/b"], src["seeds"]),
          ({"results": "r", "run_dir": "d", "seeds": [0, 1, 2, 3],
            "members": "output"},
           {"results": "r2", "run_dir": "d", "seeds": [0, 1, 5],
            "members": "output"}, [0, 1, 2, 3, 5]),
          "a sources entry replaces only the keys it names, for its arm alone, "
          "and the subject's seeds are the union over its arms")
    for sources, expect_in, why in (
        ({"s/z": {"results": "r2"}}, "which no contrast names",
         "a source for an arm no contrast names"),
        ({"s/b": {"subjects": ["s"]}}, "unknown key(s) subjects",
         "a source key that is not results, run_dir, seeds or members"),
    ):
        try:
            PD.parse_design({"groups": [{
                "results": "r", "run_dir": "d", "seeds": "0", "subjects": ["s"],
                "contrasts": [{"name": "c", "a": "s/a", "b": "s/b"}],
                "sources": sources}]})
            got = "accepted"
        except PD.DesignError as exc:
            got = str(exc)
        check_true(expect_in in got, f"{why} must be refused ({got!r})")

    def put_run(subject: str, arm: str, seed: int, specs) -> None:
        scheme, level = arm.split("/")
        run = pd_root / "res" / f"{level}_{scheme}_{subject}_seed{seed:02d}"
        (run / "accumulated").mkdir(parents=True)
        (run / "run.json").write_text("{}")
        if specs is None:
            return
        names = []
        for k, spec in enumerate(specs):
            names.append(f"gen01_{k:04d}.json")
            # Key order differs from run to run; identity is on sorted JSON.
            body = dict(reversed(list(spec.items()))) if k % 2 else spec
            (run / "accumulated" / names[-1]).write_text(json.dumps(body))
        (run / "accumulated" / "maximal.tsv").write_text(
            "file\n" + "".join(f"{n}\n" for n in names))
        (run / "repair_0.json").write_text(json.dumps(dict(specs[0], fitness=1)))

    for subject in ("fsm", "big"):
        put_run(subject, "x/full", 0, [{"fp": "01", "i": 0}])
        put_run(subject, "x/base", 0, [{"fp": "03", "i": 1}])
        put_run(subject, "x/only", 0, [{"i": 1, "fp": "03"},
                                       {"fp": "01", "i": 3},
                                       {"fp": "07", "i": 4}])
    pmembers = pd_root / "members"

    def run_pool(*extra) -> subprocess.CompletedProcess:
        return subprocess.run(
            [sys.executable, str(POOL_MEMBERS_PY), str(design), str(pmembers),
             "--root", str(pd_root), *extra],
            capture_output=True, text=True)

    proc = run_pool()
    check((proc.returncode,
           "fsm: 3 run director(ies) missing or unfinished" in proc.stderr,
           (pmembers / "fsm.jsonl.gz").exists()), (1, True, False),
          f"a pool missing a seed's runs is refused: {proc.stderr}")
    for subject in ("fsm", "big"):
        for arm in ("x/full", "x/base", "x/only"):
            put_run(subject, arm, 1, None)
    proc = run_pool()
    check(proc.returncode, 0, f"a complete pool exits 0: {proc.stderr}")
    with _gzip.open(pmembers / "fsm.jsonl.gz", "rt") as handle:
        pooled = [json.loads(line) for line in handle]
    check([(n["node"], n["arms"], n["spec"]["i"]) for n in pooled],
          [(0, ["x/full"], 0), (1, ["x/base", "x/only"], 1),
           (2, ["x/only"], 3), (3, ["x/only"], 4)],
          "identical sorted JSON is one node, numbered in design-arm order")
    check(pooled[1]["members"],
          [["x/base", 0, "accumulated/gen01_0000.json"],
           ["x/only", 0, "accumulated/gen01_0000.json"]],
          "and a node lists every member holding it")
    index = list(csv.DictReader(open(pmembers / "index.csv", newline="")))
    check([(r["subject"], r["arm"], r["runs"], r["runs_empty"], r["nodes"])
           for r in index if r["subject"] == "fsm"],
          [("fsm", "x/base", "2", "1", "1"), ("fsm", "x/full", "2", "1", "1"),
           ("fsm", "x/only", "2", "1", "3")],
          "the index counts runs, empty runs and nodes per arm")
    first = (pmembers / "fsm.jsonl.gz").read_bytes()
    run_pool("--subjects", "fsm")
    check(((pmembers / "fsm.jsonl.gz").read_bytes() == first,
           len(list(csv.DictReader(open(pmembers / "index.csv"))))),
          (True, 6), "a re-pool gives the same bytes and keeps other "
                     "subjects' index rows")
    # A subject whose seeds two hosts split pools whole from two roots.
    other = pd_root / "other"
    for arm in ("full_x", "base_x", "only_x"):
        shutil.move(str(pd_root / "res" / f"{arm}_fsm_seed01"),
                    str(other / "res" / f"{arm}_fsm_seed01"))
    proc = run_pool("--subjects", "fsm")
    check(proc.returncode, 1, "with seed 1 on another root, one root fails")
    proc = run_pool("--subjects", "fsm", "--root", str(other))
    check((proc.returncode, (pmembers / "fsm.jsonl.gz").read_bytes() == first),
          (0, True), f"and two roots pool the same bytes: {proc.stderr}")
    for arm in ("full_x", "base_x", "only_x"):
        shutil.move(str(other / "res" / f"{arm}_fsm_seed01"),
                    str(pd_root / "res" / f"{arm}_fsm_seed01"))
    write_design("0-1", "members = \"output\"")
    # members = "output" is a group key; the extra line lands in the group.
    run_pool("--subjects", "fsm")
    with _gzip.open(pmembers / "fsm.jsonl.gz", "rt") as handle:
        outs = [json.loads(line) for line in handle]
    check([(n["spec"], n["members"][0][2]) for n in outs],
          [({"fp": "01", "i": 0}, "repair_0.json"),
           ({"fp": "03", "i": 1}, "repair_0.json")],
          "members = \"output\" pools repair files without their fitness")
    # x/only read from another results tree at seed 0 alone.
    shutil.copytree(pd_root / "res" / "only_x_fsm_seed00",
                    pd_root / "res2" / "only_x_fsm_seed00")
    write_design("0-1", '[groups.sources]\n'
                        '"x/only" = { results = "res2", seeds = "0" }')
    proc = run_pool("--subjects", "fsm")
    with _gzip.open(pmembers / "fsm.jsonl.gz", "rt") as handle:
        srcd = [json.loads(line) for line in handle]
    check((proc.returncode, [n["node"] for n in srcd] == [n["node"] for n in pooled],
           [r["runs"] for r in csv.DictReader(open(pmembers / "index.csv"))
            if r["subject"] == "fsm" and r["arm"] == "x/only"]),
          (0, True, ["1"]), f"an arm with a sources entry is pooled from its "
                            f"own tree and seeds: {proc.stderr}")
    write_design("0-1")
    run_pool()

    # A host's pool phase: fsm is in the committed pool and copied, big is
    # pooled from results.
    committed, host_out = pd_root / "committed", pd_root / "host-members"
    committed.mkdir()
    shutil.copy(pmembers / "fsm.jsonl.gz", committed / "fsm.jsonl.gz")
    with open(pmembers / "index.csv", newline="") as handle:
        crow = [r for r in csv.DictReader(handle) if r["subject"] == "fsm"]
    with open(committed / "index.csv", "w", newline="") as handle:
        w = csv.DictWriter(handle, list(crow[0]))
        w.writeheader()
        w.writerows(crow)
    host_subjects = pd_root / "subjects-h.txt"
    host_subjects.write_text("fsm\nbig\n")
    # The committed copy has a seed the results lack, so a copy is visible.
    shutil.rmtree(pd_root / "res" / "full_x_fsm_seed01")
    host_manifest = pd_root / "pool.json"

    def run_host_pool() -> subprocess.CompletedProcess:
        return subprocess.run(
            [sys.executable, str(POOL_MEMBERS_PY), str(design), str(host_out),
             "--root", str(pd_root), "--subjects-file", str(host_subjects),
             "--copy-from", str(committed), "--manifest", str(host_manifest)],
            capture_output=True, text=True)

    proc = run_host_pool()
    check(proc.returncode, 0, f"a host pool copies and pools: {proc.stderr}")
    check(((host_out / "fsm.jsonl.gz").read_bytes()
           == (committed / "fsm.jsonl.gz").read_bytes(),
           (host_out / "big.jsonl.gz").read_bytes()
           == (pmembers / "big.jsonl.gz").read_bytes()), (True, True),
          "the committed subject is copied byte for byte, the other pooled")
    hrows = list(csv.DictReader(open(host_out / "index.csv", newline="")))
    check(([r for r in hrows if r["subject"] == "fsm"] == crow,
           len([r for r in hrows if r["subject"] == "big"])), (True, 3),
          "and the copied subject's index rows are carried over unchanged")
    done = list(csv.DictReader(open(host_out / "done-subjects-h.csv")))
    hman = json.loads(host_manifest.read_text())
    check(([(r["subject"], r["source"]) for r in done], hman["kind"],
           hman["planned"], hman["out"], hman["missing"]),
          ([("fsm", "copied"), ("big", "pooled")], "pool", 2,
           str(host_out / "done-subjects-h.csv"), 0),
          "one progress row per subject, which the manifest names for status")
    (pd_root / "res" / "only_x_big_seed01" / "run.json").unlink()
    proc = run_host_pool()
    check((proc.returncode, "big: 1 run director(ies) missing or unfinished"
           in proc.stderr), (1, True),
          f"a run without run.json fails its subject: {proc.stderr}")
    check([r["subject"] for r in csv.DictReader(
        open(host_out / "done-subjects-h.csv"))], ["fsm"],
          "and the progress file holds only what this pass finished")
    # A run the harness killed at the cap has no run.json, and its
    # accumulator's maximal set is its output.
    capped_run = pd_root / "res" / "only_x_big_seed01"
    (capped_run / "harness.json").write_text(json.dumps(
        {"outcome": "crash", "returncode": -11}))
    proc = run_host_pool()
    check(proc.returncode, 1, f"a crashed run still fails its subject: "
                              f"{proc.stderr}")
    (capped_run / "harness.json").write_text(json.dumps(
        {"outcome": "timeout", "wall_s": 7200.4, "timeout_s": 7200}))
    (capped_run / "accumulated" / "gen02_0000.json").write_text(
        json.dumps({"fp": "09", "i": 9}))
    (capped_run / "accumulated" / "maximal.tsv").write_text(
        "file\ngen02_0000.json\n")
    proc = run_host_pool()
    check(proc.returncode, 0, f"a capped run is pooled: {proc.stderr}")
    with _gzip.open(host_out / "big.jsonl.gz", "rt") as handle:
        capped_nodes = [json.loads(line) for line in handle]
    check([n["members"] for n in capped_nodes if n["spec"].get("i") == 9],
          [[["x/only", 1, "accumulated/gen02_0000.json"]]],
          "with its accumulated maximal set as its members")
    capped_rows = {r["arm"]: r for r in csv.DictReader(
        open(host_out / "index.csv", newline="")) if r["subject"] == "big"}
    check((capped_rows["x/only"]["runs"], capped_rows["x/only"]["runs_capped"],
           capped_rows["x/only"]["runs_missing"],
           capped_rows["x/full"]["runs_capped"]), ("2", "1", "0", "0"),
          "and the index counts it as a run and as capped")
    # The stats-only run.json a run writes on SIGTERM at the cap leaves it
    # capped, not done.
    (capped_run / "run.json").write_text(json.dumps(
        {"stopped_by": "killed", "n_repairs": None, "final_front": None}))
    proc = run_host_pool()
    capped_rows = {r["arm"]: r for r in csv.DictReader(
        open(host_out / "index.csv", newline="")) if r["subject"] == "big"}
    check((proc.returncode, capped_rows["x/only"]["runs_capped"]), (0, "1"),
          f"a run with a stats-only run.json is pooled as capped: "
          f"{proc.stderr}")
    (capped_run / "run.json").unlink()
    (capped_run / "harness.json").unlink()
    (capped_run / "accumulated" / "gen02_0000.json").unlink()
    (capped_run / "accumulated" / "maximal.tsv").unlink()
    (pd_root / "res" / "only_x_big_seed01" / "run.json").write_text("{}")
    with _gzip.open(committed / "fsm.jsonl.gz", "wt") as handle:
        handle.write("{}\n")
    proc = run_host_pool()
    check((proc.returncode, "does not match the checksum" in proc.stderr),
          (1, True), "a committed pool its index does not describe is refused")
    shutil.copy(pmembers / "fsm.jsonl.gz", committed / "fsm.jsonl.gz")
    proc = subprocess.run(
        [sys.executable, str(POOL_MEMBERS_PY), str(design), str(committed),
         "--subjects-file", str(host_subjects), "--copy-from", str(committed)],
        capture_output=True, text=True)
    check((proc.returncode, "one directory" in proc.stderr), (2, True),
          "and so is a pool written over the committed one")
    put_run("fsm", "x/full", 1, None)

    pwork, pout = pd_root / "work", pd_root / "out"
    psubjects = pd_root / "subjects.txt"
    psubjects.write_text("fsm\nbig\n")
    fpdraw = pd_root / "fpdraw"
    fpdraw.write_text(STUB_FPDRAW)
    fpdraw.chmod(0o755)
    draw = pd_root / "draw.py"
    draw.write_text(STUB_DRAW)

    proc = subprocess.run(
        [sys.executable, str(FINGERPRINT_MEMBERS_PY), str(psubjects),
         str(pmembers), str(pwork), str(pout), "--words", "5",
         "--workers", "1", "--fpdraw", str(fpdraw), "--draw-script",
         str(draw)], capture_output=True, text=True)
    check(proc.returncode, 0, f"fingerprints are drawn over a pool: "
                              f"{proc.stderr}")
    collected = pd_root / "collected"
    hfp = collected / "h" / "fp"
    hfp.mkdir(parents=True)
    for subject in ("fsm", "big"):
        shutil.copytree(pout / subject, hfp / subject)

    rout = pd_root / "reduced"
    proc = subprocess.run(
        [sys.executable, str(POOLED_REDUCE_PY), str(design), str(pmembers),
         str(collected), str(rout)], capture_output=True, text=True)
    check(proc.returncode, 0, f"a reduction exits 0: {proc.stderr}")
    check_true((rout / "ball-radii" / "report-k1.txt").exists()
               and not (rout / "ball-radii-pooled").exists(),
               "and writes the per-run ball radii alone by default")

    check(PR.wilcoxon_p([1, 2, 3, 4, 5]), 0.0625,
          "the exact signed-rank p of five positive differences is 2/32")
    check(round(PR.wilcoxon_p([1, -1, 2, 2]), 4), round(2 * 3 / 16, 4),
          "and ties take their average rank")
    check({k: round(v, 6) for k, v in
           PR.holm({"a": 0.01, "b": 0.04, "c": 0.03}).items()},
          {"a": 0.03, "c": 0.06, "b": 0.06},
          "Holm's adjustment is monotone in the sorted p")
    check(round(PR.jaccard(0b0110, 0b0011), 4), round(2 / 3, 4),
          "Jaccard distance is the symmetric difference over the union")

    # a's two members sit 0.5 apart, b's 1.0 apart. b's 0b0111 is within
    # a's radius of 0b0011 (1/3), b's 0b1000 is 1.0 from both; b's radius
    # of 1.0 holds every point that shares a word with its member, which is
    # all of a.
    hand = [0b0011, 0b0001, 0b0111, 0b1000]
    got = PR.pooled_draw(PR.Dist([0, 1, 2, 3], hand), [0, 1], [2, 3], [1])
    check(got, {1: (0.5, 1.0)},
          "pooled containment: half of b in a's region, all of a in b's")
    # Every pair shares no word, so every radius is 1.0; no ball holds a
    # point it shares nothing with (a ball of radius 1.0 once held all).
    apart = [0b0001, 0b0010, 0b0100, 0b1000]
    got = PR.pooled_draw(PR.Dist([0, 1, 2, 3], apart), [0, 1], [2, 3], [1])
    check(got, {1: (0.0, 0.0)},
          "a point sharing no word lies in no ball, even of radius 1.0")
    check_true(PR.inside(0.5, 0.5) and not PR.inside(1.0, 1.0),
               "a ball holds its boundary except at distance 1.0")
    rng = random.Random(7)
    same = True
    for _ in range(50):
        prints = [rng.getrandbits(48) | 1 for _ in range(20)]
        ga = rng.sample(range(20), 6)
        gb = rng.sample(range(20), 6)
        dist = PR.Dist(sorted(set(ga) | set(gb)), prints)
        for k in (1, 3):
            x, y = PR.pooled_draw(dist, ga, gb, [k])[k]
            unit = PR.unit_row({"d": ga, "u": gb}, prints, k, None)
            same &= (round(x, 4) == unit[3 + PR.PAIRS.index("du")]
                     and round(y, 4) == unit[3 + PR.PAIRS.index("ud")])
    check_true(same, "pooled containment agrees with the per-run unit_row")
    # Arm b repeats arm a run for run (one RNG stream, a feature that never
    # fires): with seed-disjoint halves the contrast reads as the control,
    # not as full overlap.
    twin_bits = [rng.getrandbits(48) | 1 for _ in range(16)]
    twin = [{"node": i, "arms": ["x/a", "x/b"],
             "members": [["x/a", i % 8, "f"], ["x/b", i % 8, "f"]]}
            for i in range(16)]
    trows = PR.pooled_task(("s", {"name": "c", "a": "x/a", "b": "x/b"},
                            twin, twin_bits, [1], 1, "0"))
    check((trows[0]["b_in_a"], trows[0]["a_in_b"]),
          (trows[0]["ctrl_a"], trows[0]["ctrl_b"]),
          "an arm identical to base run for run reads as base's own control")
    check_true(trows[0]["b_in_a"] < 1.0,
               "and the shared seeds do not count as overlap")
    proc = subprocess.run(
        [sys.executable, str(POOLED_REDUCE_PY), str(design), str(pmembers),
         str(collected), str(rout), "--pooled-only", "--pooled-draws", "2"],
        capture_output=True, text=True)
    check(proc.returncode, 0, f"a pooled-only reduction exits 0: {proc.stderr}")
    prow = list(csv.DictReader(open(rout / "ball-radii-pooled" / "pooled.csv",
                                    newline="")))
    check_true(prow and all(r["b_in_a"] == "" for r in prow)
               and (rout / "ball-radii-pooled" / "report-k1.txt").exists(),
               "a pool no larger than K leaves its pooled cells blank")
finally:
    shutil.rmtree(pd_root, ignore_errors=True)


# ── PSP members ──────────────────────────────────────────────────────────────

# A PSP run writes repair_N.psp beside a repair_N.fitness.json sidecar: the
# repairs are members, in index order, and the sidecars are not.
import fingerprint_members as FMP  # noqa: E402
import pool_members as PMP  # noqa: E402
import run_experiments as REX  # noqa: E402

# An unchanged pool leaves its file untouched, so its time says so; a
# changed one is rewritten.
wj_root = Path(tempfile.mkdtemp(prefix="pool-write-"))
try:
    target = str(wj_root / "s.jsonl.gz")
    sha = PMP.write_jsonl_gz(target, [{"node": 0, "spec": {"a": 1}}])
    os.utime(target, (1000, 1000))
    check(PMP.write_jsonl_gz(target, [{"node": 0, "spec": {"a": 1}}]), sha,
          "the same nodes give the same digest")
    check(os.path.getmtime(target), 1000, "and leave the file untouched")
    PMP.write_jsonl_gz(target, [{"node": 0, "spec": {"a": 2}}])
    check_true(os.path.getmtime(target) > 1000, "other nodes rewrite it")
finally:
    shutil.rmtree(wj_root, ignore_errors=True)

psp_run = Path(tempfile.mkdtemp(prefix="pooled-psp-"))
try:
    for k in (10, 2):
        (psp_run / f"repair_{k}.psp").write_text(json.dumps({"guarantees": [k]}))
        (psp_run / f"repair_{k}.fitness.json").write_text('{"total": 0.5}')
    (psp_run / "run.json").write_text("{}")
    check(PMP.run_members(str(psp_run), "output"),
          [("repair_2.psp", {"guarantees": [2]}),
           ("repair_10.psp", {"guarantees": [10]})],
          "a PSP run's members are its repair_N.psp files, sidecars left out")
finally:
    shutil.rmtree(psp_run, ignore_errors=True)

# A registered PSP subject writes its nodes as .psp, so fpdraw reads them as
# PSP, and fpdraw ltl reads its registered input; a FRETISH one
# keeps .json and examples/<subject>/spec.json.
if REX.PSP_SPECS:
    psp_subject = next(iter(REX.PSP_SPECS))
    check(Path(FMP.node_path("w", psp_subject, 3)).name, "00003.psp",
          "a PSP subject's nodes are .psp files")
    check(FMP.subject_input(psp_subject), REX.PSP_SPECS[psp_subject]["input"],
          "a PSP subject's input is its registered .psp")
check(Path(FMP.node_path("w", "fsm", 3)).name, "00003.json",
      "a FRETISH subject's nodes stay .json")
check(FMP.subject_input("not-a-subject"),
      FMP.REPO_ROOT / "examples" / "not-a-subject" / "spec.json",
      "an unregistered subject falls back to examples/<subject>/spec.json")

# Strength: each arm's median accepted-trace share over every node it holds,
# the union of its runs' maximal sets with no reduction across runs.
st_root = Path(tempfile.mkdtemp(prefix="pooled-strength-"))
try:
    import gzip as _gzip
    (st_root / "members").mkdir()
    nodes = [{"node": 0, "arms": ["x/base", "x/full"]},
             {"node": 1, "arms": ["x/base"]},
             {"node": 2, "arms": ["x/full"]},
             {"node": 3, "arms": ["x/base"]}]
    with _gzip.open(st_root / "members" / "s.jsonl.gz", "wt") as h:
        h.write("".join(json.dumps(n) + "\n" for n in nodes))
    sdir = st_root / "collected" / "av2" / "fp" / "s"
    sdir.mkdir(parents=True)
    # Four words: node 0 accepts 1, node 1 accepts 4, node 2 accepts 2,
    # node 3 accepts 3.
    (sdir / "fp.tsv").write_text("w/00000.json\t1\nw/00001.json\tf\n"
                                 "w/00002.json\t3\nw/00003.json\t7\n")
    (sdir / "words").write_text("a\nb\nc\nd\n")
    rows = PR.strength_rows(
        {"subjects": {"s": {"arms": ["x/base", "x/full", "x/none"]}}}, ["s"],
        str(st_root / "members"), str(st_root / "collected"))
    check([(r["arm"], r["frontier"], r["accepted_share"]) for r in rows],
          [("x/base", 3, 0.75), ("x/full", 2, 0.375), ("x/none", 0, "")],
          "an arm's strength is the median accepted-trace share over every "
          "node it holds, and an arm with no node has none")
    # An empty pool: no fp.tsv is read, and every arm has an empty frontier.
    with _gzip.open(st_root / "members" / "e.jsonl.gz", "wt") as h:
        pass
    rows = PR.strength_rows(
        {"subjects": {"e": {"arms": ["x/base", "x/full"]}}}, ["e"],
        str(st_root / "members"), str(st_root / "collected"))
    check([(r["arm"], r["frontier"], r["words"], r["accepted_share"])
           for r in rows],
          [("x/base", 0, 0, ""), ("x/full", 0, 0, "")],
          "a subject with an empty pool gives every arm an empty frontier")
finally:
    shutil.rmtree(st_root, ignore_errors=True)

if FAILURES:
    print(f"\n{len(FAILURES)} pooled-pass test(s) failed.")
    sys.exit(1)
print("All pooled-pass tests passed.")
