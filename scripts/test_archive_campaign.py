#!/usr/bin/env python3
"""Tests for archive_campaign.py: backup snapshots and closing an archive.

No pytest; run it directly (``python3 scripts/test_archive_campaign.py``).
Like test_campaign.py it records every failure and reports them together at the
end, so read the closing summary rather than the first FAIL line.

Nothing here touches a lab machine. Backups copy between temporary
directories, and the one `host:path` source goes through a stub remote shell
that runs rsync's server end locally. Closing runs against a throwaway git
repository whose scripts/ holds stand-ins for the real scripts, with a
campaign, a results CSV, run directories and a launch manifest written by hand.
"""

import contextlib
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))

import archive_campaign as A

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


def run(argv) -> tuple:
    """(exit status, stdout + stderr) of archive_campaign.main(argv)."""
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf), contextlib.redirect_stderr(buf):
        status = A.main([str(a) for a in argv])
    return status, buf.getvalue()


def git(repo, *args):
    return subprocess.run(["git", "-C", str(repo), *args], check=True,
                          capture_output=True, text=True).stdout.strip()


TMP = Path(tempfile.mkdtemp(prefix="test-archive-"))


# ── Pure helpers ─────────────────────────────────────────────────────────────

check(A.format_seeds([0, 1, 2, 5, 7, 8]), "0-2,5,7-8", "seed ranges compress")
check(A.parse_source("av3:projects/x/results-a/")["label"], "av3/results-a",
      "a remote source lands under its host and basename")
check(A.parse_source("av3:projects/x/results-a")["rsync_src"],
      "av3:projects/x/results-a", "a remote source keeps host:path for rsync")
check(A.parse_source(str(TMP) + "/a:b")["group"], "local",
      "a colon after a slash is a local path, as rsync reads it")
plan = A.parse_plan(
    "Plan: 4 result rows (0 via aliasing), 0 already done; 4 runs to execute\n"
    "  nsga2-apportion/sweep_O_directed  spec=fsm  seed=00\n"
    "  nsga2-apportion/sweep_O_uniform  spec=fsm  seed=01  (skip)\n"
    "  nsga2-apportion/wkoff/sweep_O_base_x  spec=fsm  seed=02\n")
check(plan[0], (("nsga2-apportion",), "O", "directed", "fsm", 0),
      "a plan line reads factors, sweep, level, spec and seed")
check(plan[2][:3], (("nsga2-apportion", "wkoff"), "O", "base_x"),
      "a level name keeps its underscores and the factor path splits")
check(len(plan), 3, "the Plan: summary line is not a planned row")
plan_csv = A.parse_plan(
    "sweep,level_name,selection,weakening,metric,repair_mode,spec,seed\n"
    "J,base,weighted,wkoff,log,base,fsm,3\n"
    "J,base,weighted,wkoff,log,base,fsm,3\n")
check(plan_csv, [(("weighted", "wkoff", "log", "base"), "J", "base", "fsm", 3)],
      "a launch's plan CSV reads every factor and drops a repeated row")
check(A.row_matches_plan({"sweep": "J", "level_name": "base", "spec": "fsm",
                          "seed": "3", "selection": "weighted",
                          "weakening": "wkoff", "metric": "log",
                          "repair_mode": "base"}, plan_csv[0]),
      True, "a collected row matches its plan-CSV row")


check(A.wanted_scripts({"phases": [{"kind": "aurus"}]})[-2:],
      ["aurus_campaign.py", "aurus_rewrite.py"],
      "an aurus phase vendors its driver and the rewrite it reads")
check(A.wanted_scripts({"phases": [
          {"kind": "analysis", "script": "scripts/journal_reduce.py"},
          {"kind": "analysis", "script": "scripts/journal_reduce.py"}]})[-1:],
      ["journal_reduce.py"],
      "an analysis phase vendors the script it declares, once")


# ── backup ───────────────────────────────────────────────────────────────────

def make_campaign(root: Path, name: str) -> Path:
    d = root / "experiments" / name
    d.mkdir(parents=True)
    (d / "campaign.toml").write_text(
        f'name = "{name}"\nbranch = "campaign/x"\nprofile = "x"\n'
        f'seeds = "0-1"\n'
        f'phases = [ {{ profile = "x", jobs = 1 }},\n'
        f'           {{ kind = "reduce", out = "reduced-x" }} ]\n')
    return d


def snapshots(store: Path, name: str) -> list:
    return sorted(p for p in (store / name).iterdir()
                  if A.STAMP_RE.match(p.name))


bk = TMP / "backup"
bk_campaign = make_campaign(bk, "2026-12-01-bk")
src = bk / "host-checkout" / "results-x"
(src / "run-a").mkdir(parents=True)
(src / "run-a" / "run.json").write_text('{"a": 1}\n')
(src / "run-a" / "run.log").write_text("log a\n")
(src / "keep.txt").write_text("unchanged\n")
(src / "gone.txt").write_text("deleted later\n")
csv_src = bk / "host-checkout" / "results-x.csv"
csv_src.write_text("spec,seed\nfsm,0\n")
store = bk / "store"

status, out = run(["backup", bk_campaign, "--from", src, "--from", csv_src,
                   "--store", store])
check(status, 0, f"a first backup succeeds\n{out}")
snaps = snapshots(store, "2026-12-01-bk")
check(len(snaps), 1, "one snapshot after one backup")
first = snaps[0]
check_true((first / "local" / "results-x" / "run-a" / "run.json").is_file(),
           "a directory source lands at local/<basename>/")
check_true((first / "local" / "results-x.csv").is_file(),
           "a file source lands at local/<basename>")
sums = A.read_sums(first / A.SUMS)
check(sums.get("local/results-x/keep.txt"),
      A.sha256_file(src / "keep.txt"), "SHA256SUMS holds each file's sum")
check(len(sums), 5, "SHA256SUMS lists every file and nothing else")
check(run(["backup", "--verify", first])[0], 0, "a fresh snapshot verifies")
check(subprocess.run(["sha256sum", "--quiet", "-c", A.SUMS], cwd=first,
                     capture_output=True).returncode, 0,
      "SHA256SUMS is in sha256sum -c format")

# The campaign moves on: one file grows, one appears, one disappears.
(src / "run-a" / "run.log").write_text("log a\nmore\n")
(src / "run-b").mkdir()
(src / "run-b" / "run.json").write_text('{"b": 2}\n')
(src / "gone.txt").unlink()
os.rename(first, first.with_name("2000-01-01T000000Z"))  # distinct stamps
first = first.with_name("2000-01-01T000000Z")
status, out = run(["backup", bk_campaign, "--from", src, "--from", csv_src,
                   "--store", store])
check(status, 0, f"a second backup succeeds\n{out}")
snaps = snapshots(store, "2026-12-01-bk")
check(len(snaps), 2, "a second backup makes a second snapshot")
second = snaps[-1]
check(os.stat(first / "local/results-x/keep.txt").st_ino,
      os.stat(second / "local/results-x/keep.txt").st_ino,
      "an unchanged file is hard-linked to the previous snapshot")
check((first / "local/results-x/run-a/run.log").read_text(), "log a\n",
      "the earlier snapshot keeps the earlier content of a changed file")
check_true((first / "local/results-x/gone.txt").is_file(),
           "a file deleted at the source stays in the earlier snapshot")
check_true(not (second / "local/results-x/gone.txt").exists(),
           "the new snapshot mirrors the source")
check(run(["backup", "--verify", first])[0], 0,
      "the earlier snapshot still verifies after a second backup")
check(run(["backup", "--verify", second])[0], 0, "the second verifies")
meta = json.loads((second / A.SNAPSHOT_META).read_text())
check(meta["previous"], first.name, "SNAPSHOT.json names its link-dest base")

# Tampering, loss and additions all fail verification, together.
(second / "local/results-x/run-b/run.json").write_text("tampered\n")
(second / "local/results-x.csv").unlink()
(second / "local/extra.txt").write_text("x\n")
status, out = run(["backup", "--verify", second])
check(status, 1, "a damaged snapshot fails verification")
for word, path in (("MISMATCH", "run-b/run.json"), ("MISSING", "results-x.csv"),
                   ("UNLISTED", "extra.txt")):
    check_true(any(word in ln and path in ln for ln in out.splitlines()),
               f"verify reports {word} {path}\n{out}")
check(run(["backup", "--verify", bk / "store"])[0], 1,
      "verifying a directory with no SHA256SUMS fails")

# A host:path source, through a remote shell that runs the server end here.
fake_ssh = bk / "fake-ssh"
fake_ssh.write_text('#!/bin/sh\n# drop the host, run the rest locally\n'
                    'shift\nexec sh -c "$*"\n')
fake_ssh.chmod(0o755)
status, out = run(["backup", bk_campaign, "--from", f"h9:{src}",
                   "--from", f"h9:{bk}/no-such-dir", "--from", csv_src,
                   "--store", store, "--rsh", fake_ssh])
check(status, 1, f"a failed source makes the backup exit non-zero\n{out}")
third = snapshots(store, "2026-12-01-bk")[-1]
check_true((third / "h9" / "results-x" / "run-b" / "run.json").is_file(),
           f"a host:path source lands at <host>/<basename>/\n{out}")
check_true((third / "local" / "results-x.csv").is_file(),
           "the sources that answered are kept when another fails")
meta = json.loads((third / A.SNAPSHOT_META).read_text())
check([s["ok"] for s in meta["sources"]], [True, False, True],
      "SNAPSHOT.json records which source failed")
check(run(["backup", "--verify", third])[0], 0,
      "a snapshot with a failed source still verifies what it holds")

# Two sources with one basename on one host would overwrite each other.
other = bk / "elsewhere" / "results-x"
other.mkdir(parents=True)
status, out = run(["backup", bk_campaign, "--from", src, "--from", other,
                   "--store", store])
check(status, 2, f"two sources with one landing place are refused\n{out}")

# A backup running already holds the lock: cron's next round leaves it be.
import fcntl

n_before = len(snapshots(store, "2026-12-01-bk"))
with open(store / "2026-12-01-bk" / ".lock", "w") as held:
    fcntl.flock(held, fcntl.LOCK_EX)
    proc = subprocess.run([sys.executable, A.__file__, "backup", bk_campaign,
                           "--from", src, "--store", store],
                          capture_output=True, text=True)
check(proc.returncode, 0, "a backup finding the lock held exits 0")
check(len(snapshots(store, "2026-12-01-bk")), n_before,
      "a backup finding the lock held writes no snapshot")

# Every source failing leaves no snapshot and no .partial behind.
status, out = run(["backup", bk_campaign, "--from", f"{bk}/missing",
                   "--store", store])
check(status, 1, "a backup whose every source fails exits 1")
check(len(snapshots(store, "2026-12-01-bk")), n_before,
      "a backup whose every source fails writes no snapshot")
check(list((store / "2026-12-01-bk").glob("*.partial")), [],
      "no .partial directory is left behind")


# ── close ────────────────────────────────────────────────────────────────────

repo = TMP / "repo"
(repo / "scripts").mkdir(parents=True)
git(repo, "init", "-q", "-b", "main")
git(repo, "config", "user.email", "t@example.invalid")
git(repo, "config", "user.name", "test")
git(repo, "config", "commit.gpgsign", "false")
git(repo, "config", "tag.gpgsign", "false")
(repo / ".gitignore").write_text(
    "/experiments/*/*\n!/experiments/*/campaign.toml\n"
    "!/experiments/*/PROVENANCE.json\n!/experiments/*/scripts/\n"
    "/experiments/*.csv\n/experiments/*.json\n")
for name in ("arm_configs.py", "merge_experiments.py", "campaign.py",
             "common.py", "notes.py"):
    (repo / "scripts" / name).write_text(f"# {name} v1\n")
(repo / "scripts" / "run_experiments.py").write_text(
    "import os\nfrom common import thing\n")
(repo / "scripts" / "pooled_reduce.py").write_text("import common\n")
camp = make_campaign(repo, "2026-12-01-close")
git(repo, "add", "-A")
git(repo, "commit", "-q", "-m", "one")
c1 = git(repo, "rev-parse", "HEAD")
(repo / "scripts" / "run_experiments.py").write_text(
    "import os\nfrom common import thing\n# v2\n")
git(repo, "commit", "-q", "-am", "two")
c2 = git(repo, "rev-parse", "HEAD")

HEADER = ("sweep,level_name,level_value,selection,weakening,metric,"
          "repair_mode,spec,seed,found_repair,tooling_error,commit,dirty\n")


def write_csv(rows):
    path = repo / "experiments" / "results-x.csv"
    path.write_text(HEADER + "".join(
        f"O,{lv},,nsga2-apportion,wkon,log,none,{spec},{seed},1,0,{c},{d}\n"
        for lv, spec, seed, c, d in rows))
    return path


rows = [(lv, "fsm", s, c1[:7], 0) for lv in ("directed", "uniform")
        for s in (0, 1)]
results_csv = write_csv(rows)
results_dir = repo / "experiments" / "results-x"
for i, (lv, spec, seed, _, _) in enumerate(rows):
    d = results_dir / f"sweep_O_{lv}_{spec}_seed{seed:02d}"
    d.mkdir(parents=True)
    (d / "run.json").write_text(json.dumps(
        {"commit": c1, "dirty": False, "wall_s": 100.0,
         "finished_utc": f"2026-12-02T10:0{i}:00Z"}))
    (d / "run.log").write_text("log\n")
manifest = repo / "experiments" / "results-x-manifest-h1.json"
manifest.write_text(json.dumps({
    "profile": "x", "started": "2026-12-02T09:30:00+0100",
    "git": {"branch": "campaign/x", "head": c1},
    "binaries": {"peredur": {"commit": c1, "dirty": "0"},
                 "compare": {"commit": c1, "dirty": "0"}},
    "sweep": {"results_csv": "experiments/results-x.csv"}}))
big = camp / "reduced" / "table.csv"
big.parent.mkdir()
big.write_text("a,b\n1,2\n")
plan_file = TMP / "plan-h1.txt"
plan_file.write_text("".join(
    f"  nsga2-apportion/sweep_O_{lv}  spec=fsm  seed={s:02d}\n"
    for lv in ("directed", "uniform") for s in (0, 1, 2)))

collected = ["--collected", results_csv, "--collected", results_dir,
             "--collected", manifest]
status, out = run(["close", camp, *collected, "--plan", plan_file])
check(status, 0, f"close succeeds on a clean single-commit campaign\n{out}")
prov = json.loads((camp / "PROVENANCE.json").read_text())
check(prov["status"], "closed", "status is closed")
check(prov["decision"], None, "close never writes a decision")
check_true("PLAN.md" in prov["decision_note"], "the note points at PLAN.md")
check(prov["binary_commit"]["sha"], c1, "the binary commit is the rows' one")
vend = prov["vendored_scripts"]
check(vend["commit"], c1, "scripts are vendored at the rows' commit, not HEAD")
check(sorted(vend["files"]),
      sorted(["arm_configs.py", "run_experiments.py", "merge_experiments.py",
              "campaign.py", "pooled_reduce.py", "common.py"]),
      "the base scripts, the reduce phase's and their imports are vendored")
check((camp / "scripts" / "run_experiments.py").read_text(),
      "import os\nfrom common import thing\n",
      "a vendored script is its content at the campaign's commit")
check(vend["files"]["run_experiments.py"],
      git(repo, "rev-parse", f"{c1}:scripts/run_experiments.py"),
      "the recorded blob is the commit's blob")
check(prov["run_window"]["started"], "2026-12-02T08:30:00Z",
      "the window starts at the earliest launch or run start, in UTC")
check(prov["run_window"]["finished"], "2026-12-02T10:03:00Z",
      "the window ends at the latest run.json finished_utc")
res = prov["results"]["results-x.csv"]
check((res["rows"], res["distinct_keys"], res["planned"], res["missing"]),
      (4, 4, 6, 2), "rows, keys and coverage against the dry-run plan")
check(res["profile"], "x", "the profile comes from the launch manifest")
check(res["cells"]["sweep_O_directed"]["fsm"], {"rows": 2, "seeds": "0-1"},
      "coverage per arm, spec and seed")
check_true(any("seed=2" in m for m in res["missing_first"]),
           "the missing cells are named")
check(prov["campaign_toml"]["sha256"], A.sha256_file(camp / "campaign.toml"),
      "the declaration's sha256 is recorded")
paths = {f["path"]: f["sha256"] for f in prov["untracked_outputs"]["files"]}
check(paths.get("experiments/2026-12-01-close/reduced/table.csv"),
      A.sha256_file(big), "an untracked file in the campaign is summed")
check_true("experiments/results-x.csv" in paths,
           "a collected file is listed individually")
check(prov["untracked_outputs"]["trees"][0]["files"], 8,
      "a collected directory is summarised as a tree")
check_true(prov["reachability"]["commits"][c1]["reachable_from_main"],
           "a commit on main is reachable")
check(run(["close", "--check", camp])[0], 0, "a fresh archive checks clean")

# A second close refuses; --force rewrites but keeps a person's decision.
status, out = run(["close", camp, *collected])
check(status, 2, f"close refuses to overwrite a closed archive\n{out}")
prov["decision"] = "directed wins"
prov["question"] = "hand-written"
(camp / "PROVENANCE.json").write_text(json.dumps(prov))
status, out = run(["close", camp, *collected, "--planned", "4", "--force"])
check(status, 0, f"--force rewrites a closed archive\n{out}")
prov = json.loads((camp / "PROVENANCE.json").read_text())
check((prov["decision"], prov["question"]), ("directed wins", "hand-written"),
      "--force keeps the decision and other hand-written fields")
check(prov["results"]["results-x.csv"]["missing"], 0,
      "--planned gives the planned count without a plan file")

# --check catches a damaged copy and a changed output, together.
(camp / "scripts" / "common.py").write_text("edited\n")
big.write_text("changed\n")
status, out = run(["close", "--check", camp])
check(status, 1, "check fails on a damaged archive")
check_true("MISMATCH scripts/common.py" in out, f"names the script\n{out}")
check_true("reduced/table.csv" in out, f"names the output\n{out}")
check(run(["close", "--check", camp, "--no-outputs"])[0], 1,
      "--no-outputs still checks the scripts")
(camp / "scripts" / "common.py").write_text("# common.py v1\n")
check(run(["close", "--check", camp, "--no-outputs"])[0], 0,
      "--no-outputs skips the outputs once the scripts are whole")
big.write_text("a,b\n1,2\n")
(camp / "PROVENANCE.json").unlink()

# Mixed commits refuse by default, naming each, and record all when allowed.
write_csv(rows + [("directed", "fsm", 2, c2[:7], 0)])
status, out = run(["close", camp, *collected])
check(status, 2, f"rows from two commits refuse\n{out}")
check_true(c1[:12] in out and c2[:12] in out, f"both commits listed\n{out}")
check_true(not (camp / "PROVENANCE.json").exists(),
           "a refused close writes no PROVENANCE.json")
status, out = run(["close", camp, *collected, "--allow-mixed-commits"])
check(status, 0, f"--allow-mixed-commits closes\n{out}")
prov = json.loads((camp / "PROVENANCE.json").read_text())
check(sorted(prov["binary_commit"]["commits"]), sorted([c1, c2]),
      "every commit is recorded")
check(prov["vendored_scripts"]["commit"], c1,
      "the scripts come from the commit with the most rows")
(camp / "PROVENANCE.json").unlink()

# A dirty build refuses the same way.
write_csv(rows[:3] + [(rows[3][0], "fsm", 1, c1[:7], 1)])
status, out = run(["close", camp, *collected])
check(status, 2, f"a dirty row refuses\n{out}")
write_csv(rows)

# A commit off main and untagged: print the tag command, write nothing.
git(repo, "checkout", "-q", "-b", "campaign/x")
(repo / "scripts" / "notes.py").write_text("# side\n")
git(repo, "commit", "-q", "-am", "side")
c3 = git(repo, "rev-parse", "HEAD")
git(repo, "checkout", "-q", "main")
write_csv([(lv, spec, s, c3[:7], d) for lv, spec, s, _, d in rows])
for d in results_dir.iterdir():
    data = json.loads((d / "run.json").read_text())
    data["commit"] = c3
    (d / "run.json").write_text(json.dumps(data))
manifest.write_text(manifest.read_text().replace(c1, c3))
status, out = run(["close", camp, *collected])
check(status, 1, f"an unreachable commit stops the close\n{out}")
check_true(f"git tag -a provenance/2026-12-01-close {c3}" in out,
           f"the exact tag command is printed\n{out}")
check_true(not (camp / "PROVENANCE.json").exists(),
           "an unreachable commit writes no PROVENANCE.json")
check(git(repo, "tag", "-l"), "", "close creates no tag")
git(repo, "tag", "-a", "provenance/2026-12-01-close", c3, "-m", "hold")
status, out = run(["close", camp, *collected, "--force"])
check(status, 0, f"close succeeds once the tag holds the commit\n{out}")
prov = json.loads((camp / "PROVENANCE.json").read_text())
check(prov["reachability"]["commits"][c3]["held_by_tags"],
      ["provenance/2026-12-01-close"], "the holding tag is recorded")
check(run(["close", "--check", camp])[0], 0, "a tagged archive checks clean")
git(repo, "tag", "-d", "provenance/2026-12-01-close")
status, out = run(["close", "--check", camp])
check(status, 1, "check fails once nothing holds a recorded commit")

# A phase script that did not exist at the commit cannot be vendored.
(camp / "campaign.toml").write_text(
    (camp / "campaign.toml").read_text().replace('kind = "reduce"',
                                                 'kind = "pool"'))
git(repo, "tag", "-a", "provenance/2026-12-01-close", c3, "-m", "hold")
status, out = run(["close", camp, *collected, "--force"])
check(status, 2, f"a missing phase script refuses\n{out}")
check_true("pool_members.py" in out, f"and names it\n{out}")


shutil.rmtree(TMP)
print()
if FAILURES:
    print(f"{len(FAILURES)} failure(s):")
    for f in FAILURES:
        print(f"  - {f.splitlines()[0]}")
    sys.exit(1)
print("All archive_campaign tests passed.")
