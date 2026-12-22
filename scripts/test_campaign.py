#!/usr/bin/env python3
"""Tests for campaign.py: parsing, process detection, collect, stage and queue.

No pytest dependency, matching test_experiment_paths.py: run it directly
(``python scripts/test_campaign.py``). Unlike that suite, this one records
every failure and reports them together at the end, exiting non-zero once the
whole run is done — see ``fail`` for why. Read the closing summary rather than
the first FAIL line. Nothing here touches a lab machine — the remote protocol is exercised
against captured marker output, and ``collect`` is exercised against two
throwaway checkouts under a temporary directory, so the merge, the natural key
and the verification all run for real without a 29GB transfer.

The failure modes worth guarding are the silent ones. Process detection keyed
on the whole command line would match this tool's own ssh command and report a
finished campaign as running; a plan line read positionally would start
reporting the aliasing count as the row total; and a collect that loses rows or
duplicates keys looks exactly like a collect that worked. Two hosts declaring
overlapping seed ranges is the same shape of failure one level up: both run the
overlap, the merge keeps one row per key, and the campaign costs more and
yields less than it says while every table reads normal.

The stage and queue tests run against throwaway git checkouts under a temporary
directory, with PEREDUR_RUNNER_CMD pointed at a stub that records its arguments
instead of running a campaign. No lab machine is touched and no run is launched.
"""

import argparse
import contextlib
import csv
import importlib
import io
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from dataclasses import replace
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))

# The hosts campaign.py knows come from a hosts file outside the repository.
# The suite writes its own, so that it never reads the developer's and never
# depends on which lab hosts that file happens to list this week.
HOSTS_DIR = Path(tempfile.mkdtemp(prefix="campaign-hosts-"))
LAB_HOSTS = """
[av1]
root = "/home/benandrew/projects/counter"

[av2]
root = "/home/benandrew/projects/counter"

[av3]
ssh = "av3"
root = "/home/benandrew/projects/counter"
"""


def use_hosts(text: str) -> Path:
    """Point PEREDUR_HOSTS_FILE at a fresh file holding ``text``."""
    path = HOSTS_DIR / f"hosts-{len(list(HOSTS_DIR.iterdir()))}.toml"
    path.write_text(text)
    os.environ["PEREDUR_HOSTS_FILE"] = str(path)
    return path


use_hosts(LAB_HOSTS)

import campaign as C  # noqa: E402
import merge_experiments as merge  # noqa: E402

# The script under test, as a path rather than through the module's __file__,
# which is typed as optional and is not a path the moment a module is built
# some other way.
CAMPAIGN_PY = Path(__file__).resolve().parent / "campaign.py"


FAILURES: list = []


def fail(msg):
    """Record a failure and carry on to the rest of the suite.

    Exiting on the first one hid whatever came after it, which is how an
    ambient-state dependency in the stage fixtures went unnoticed on a busy
    machine: 79 of the 227 assertions here sat behind the one that failed.
    """
    print(f"FAIL: {msg}")
    FAILURES.append(msg)


def check(got, want, msg):
    if got != want:
        fail(f"{msg}\n  got:  {got!r}\n  want: {want!r}")


def check_true(cond, msg):
    if not cond:
        fail(msg)


# ── The runner's Plan line ────────────────────────────────────────────────────

PLAN = "400 result rows (0 via aliasing), 400 already done; 0 runs to execute"

check(C.parse_plan_line(PLAN),
      {"rows_planned": 400, "rows_done_plan": 400, "runs_left": 0},
      "plan line as run_experiments.py prints it")

check(C.parse_plan_line(
    "7600 result rows (1520 via aliasing), 42 already done; 7558 runs to execute"),
    {"rows_planned": 7600, "rows_done_plan": 42, "runs_left": 7558},
    "aliasing count must not be read as the row total")

# Each number is read from the phrase naming it, so a clause inserted ahead of
# one does not reassign the others.
check(C.parse_plan_line(
    "Plan: 12 skipped, 100 result rows (0 via aliasing), 5 already done; "
    "95 runs to execute")["rows_planned"],
    100, "an added leading clause must not shift rows_planned")

check(C.parse_plan_line("nothing resembling a plan"), {},
      "a non-plan line yields no counts rather than a wrong one")


# ── Inventory and detail parsing ──────────────────────────────────────────────

MANIFEST = """{
  "profile": "journal-subject",
  "hostname": "av3",
  "started": "2026-08-11T12:53:14+0100",
  "git": {"branch": "feat/journal-subject", "describe": "x",
          "head": "b093374f0a0d8e83d0a9fe3412e6935bffc5b078"},
  "binaries": {"peredur": {"commit_short": "b093374", "dirty": "0"}},
  "sweep": {"sweeps": ["R"], "specs": ["amba"], "seeds": [20, 21], "jobs": 1,
            "results_csv": "experiments/results-journal-subject.csv",
            "results_dir": "experiments/results-journal-subject"}
}"""

INVENTORY = f"""##PS
zsh -zsh
python3 python3 scripts/run_experiments.py --profile journal-subject --jobs 1
##HOST
av3
1786460000
##GIT
feat/journal-subject
b093374
0
##MANIFESTS
##FILE experiments/results-journal-subject-manifest-av3.json
{MANIFEST}
##ENDFILE
##END
"""

inv = C.parse_inventory(INVENTORY)
check(inv["hostname"], "av3", "hostname section")
check(inv["epoch"], 1786460000, "host clock sampled in the same call")
check(inv["branch"], "feat/journal-subject", "checkout branch")
check(inv["head"], "b093374", "checkout head")
check(inv["dirty"], False, "clean checkout")
check(len(inv["manifests"]), 1, "one manifest parsed")
check(inv["error"], None, "no error on a good inventory")

check(C.parse_inventory("##ERR not a directory: /nope")["error"],
      "not a directory: /nope", "a missing checkout reports rather than raises")

# A manifest that is not valid JSON is skipped, not fatal: a launch killed
# mid-write leaves one, and it must not take the whole poll down.
broken = C.parse_inventory("##MANIFESTS\n##FILE x\n{not json\n##ENDFILE\n##END\n")
check(broken["manifests"], [], "an unparseable manifest is skipped")

campaigns = C.campaigns_from_manifests(inv["manifests"])
check(len(campaigns), 1, "one campaign per manifest")
c = campaigns[0]
check(c["profile"], "journal-subject", "profile from the manifest")
check(c["branch"], "feat/journal-subject", "launch branch from the manifest")
check(c["binary_commit"], "b093374", "binary commit from the manifest")
check(c["results_csv"], "experiments/results-journal-subject.csv", "csv path")

legacy = C.campaigns_from_manifests([{
    **inv["manifests"][0],
    "binaries": {"counter": {"commit_short": "0129e6c", "dirty": "1"}}}])
check(legacy[0]["binary_commit"], "0129e6c",
      "a manifest from before the rename keys the engine as counter")
check(legacy[0]["dirty_binary"], True, "and its dirty flag reads the same key")

check(C.plan_args(c),
      "--profile journal-subject --dry-run --sweeps R --specs amba --seeds 20 21",
      "plan args replay the manifest's own selection")

no_sweeps = dict(c, sweeps=None)
check_true("--sweeps" not in C.plan_args(no_sweeps),
           "a manifest recording every sweep must not pin one")

DETAIL = """##CAMPAIGN journal-subject
##CSVROWS 401
##CSVMTIME 1786455660
##LOGMTIME 1786455673.4823
##RUNDIRS 400
##PLAN 400 result rows (0 via aliasing), 400 already done; 0 runs to execute
##CAMPAIGN empty-one
##CSVROWS 1
##END
"""
detail = C.parse_detail(DETAIL)
check(detail["journal-subject"]["rows_done"], 400, "done rows from the plan")
check(detail["journal-subject"]["rows_planned"], 400, "planned rows from the plan")
check(detail["journal-subject"]["csv_rows"], 400, "wc -l counts the header too")
check(detail["journal-subject"]["log_mtime"], 1786455673, "fractional mtime")
check_true("rows_from_csv" not in detail["journal-subject"],
           "a campaign with a plan is not on the fallback")
check(detail["empty-one"]["rows_done"], 0, "a header-only CSV has zero rows")
check_true("rows_planned" not in detail["empty-one"],
           "a profile the checkout no longer defines reports no plan")
check(detail["empty-one"]["rows_from_csv"], True,
      "and falls back to the file's length, marked as such")

# The CSV's length is not this launch's progress. Profiles may share a CSV, and
# a top-up relaunch rewrites the manifest to a couple of seeds while the file
# keeps every earlier row. Reading the file's length as done would report 400/40 here and, worse,
# call a campaign that started minutes ago finished.
TOPUP = """##CAMPAIGN replicate
##CSVROWS 401
##PLAN 40 result rows (0 via aliasing), 0 already done; 40 runs to execute
##END
"""
topup = C.parse_detail(TOPUP)["replicate"]
check(topup["rows_done"], 0, "a top-up reads its own share, not the whole file")
check(topup["rows_planned"], 40, "against its own plan")
shared = dict(topup, profile="replicate", branch="b", started=None)
C.annotate(shared, {"epoch": 1786460000, "processes": []})
check(shared["state"], "stalled",
      "a just-relaunched campaign must not be reported done")


# ── Process detection ─────────────────────────────────────────────────────────

# The last line is this tool's own ssh command as the remote ps sees it: its
# text names run_experiments.py, and matching on the command line rather than
# on comm would report an idle machine as running.
PS = [
    "zsh -zsh",
    "sshd sshd: benandrew@notty",
    "zsh zsh -c cd /home/benandrew/projects/counter && python3 "
    "scripts/run_experiments.py --profile journal-subject --dry-run",
    "python3 python3 scripts/run_experiments.py --profile journal-pilot-subject --jobs 4",
    "peredur /home/benandrew/projects/counter/build-release/peredur --input x",
]
procs = C.live_processes(PS)
check([p["comm"] for p in procs], ["python3", "peredur"],
      "only the runner and the engine, never the shell that names them")
check([p["comm"] for p in C.live_processes([
    "counter /home/benandrew/projects/counter/build-release/counter --input x"])],
    ["counter"], "an engine binary built before the rename is still an engine")
check(procs[0]["profile"], "journal-pilot-subject", "the runner's profile is read off its args")

check(C.live_processes([
    "python3 python3 scripts/run_experiments.py --profile journal-subject --dry-run"]),
    [], "a --dry-run runner is a status probe, not a campaign")

check(C.profile_of_args("python3 scripts/run_experiments.py --jobs 4"), None,
      "an unflagged runner names no profile, the flag having no default")
check(C.profile_of_args("python3 x.py --profile=journal-pilot-subject"), "journal-pilot-subject", "--profile=VALUE")


# ── The remote scripts must survive the lab's login shell ─────────────────────

# The lab shell is zsh, whose default NOMATCH aborts the script where a glob
# matches nothing — so on a host with no top-level manifest a globbed sweep
# takes every later section with it, silently. Run the real inventory script
# under zsh against a checkout that has none and require the closing marker.
empty = Path(tempfile.mkdtemp(prefix="campaign-noglob-"))
try:
    (empty / "experiments").mkdir()
    (empty / ".git").mkdir()
    for shell in ("sh", "zsh"):
        if shutil.which(shell) is None:
            continue
        proc = subprocess.run([shell, "-c", C.inventory_script(str(empty))],
                              capture_output=True, text=True, timeout=60)
        check_true("##END" in proc.stdout,
                   f"the inventory script must reach ##END under {shell} "
                   f"with no manifest present")
        check_true("##MANIFESTS" in proc.stdout
                   and "##PHASEMANIFESTS" in proc.stdout,
                   f"and still emit every section under {shell}")
finally:
    shutil.rmtree(empty, ignore_errors=True)


# ── A timed-out probe keeps what arrived ──────────────────────────────────────

# Sections stream out in order, so a probe cut short still holds every record
# that got its turn. Discarding them flips a finished campaign to "stalled"
# purely because the poll was slow.
slow = "printf '##CAMPAIGN p\\n##CSVROWS 401\\n'; sleep 30"
partial, error = C.run_shell(C.LOCAL, slow, timeout=2)
check_true(C.is_timeout(error), "the slow probe did time out")
check(C.parse_detail(partial or "")["p"]["csv_rows"], 400,
      "and its completed records are still parsed")


# ── Derived state ─────────────────────────────────────────────────────────────

def annotated(rows_done, rows_planned, log_mtime, procs, epoch=1786460000,
              started="2026-08-11T12:53:14+0100"):
    campaign = {"profile": "p", "branch": "b", "started": started,
                "rows_done": rows_done, "rows_planned": rows_planned,
                "log_mtime": log_mtime}
    C.annotate(campaign, {"epoch": epoch, "processes": procs})
    return campaign


done = annotated(400, 400, 1786455673, [])
check(done["state"], "done", "complete and idle reads as done")
check(round(done["pct"]), 100, "percent complete")
check(done["eta_s"], None, "a finished campaign has no ETA")

stalled = annotated(797, 800, 1786455673, [])
check(stalled["state"], "stalled", "incomplete with no live process is stalled")
check(int(stalled["pct"]), 99, "797/800 must not read as 100%")

running = annotated(200, 400, 1786459000,
                    [{"comm": "python3", "profile": "p"}])
check(running["state"], "running", "a runner on this profile means running")
check_true(running["eta_s"] is not None, "a running campaign gets an ETA")
# Half the rows in the elapsed time implies roughly that much again.
check(running["eta_s"], running["elapsed_s"], "ETA extrapolates the row rate")

# Staleness is differenced against the host's own clock, sampled in the same
# call, because av3 runs minutes away from av2 whenever NTP is off.
check(annotated(1, 2, 1786459940, [])["stale_s"], 60,
      "staleness uses the host clock, not this machine's")

other = annotated(1, 2, 1786459940, [{"comm": "python3", "profile": "other"}])
check(other["state"], "stalled", "a runner on another profile is not this one")

# An unattributable process must match no campaign. One unrelated `peredur` on
# av2 otherwise reported all six of its archived campaigns as running, while
# idle av3 reported the same six from the same data as stalled -- the same
# campaign in two states, decided by a process belonging to neither.
engine = annotated(1, 2, 1786459940, [{"comm": "peredur", "profile": None}])
check(engine["state"], "stalled",
      "a process that names no profile must claim no campaign")
check(engine["running"], False, "and must not read as running")

both_hosts = [annotated(1, 2, 1786459940, procs) for procs in
              ([], [{"comm": "peredur", "profile": None}])]
check(both_hosts[0]["state"], both_hosts[1]["state"],
      "an idle host and a host busy on other work must agree about the same "
      "archived campaign")

# A matched process is not evidence on its own. Nine days without a run.log is
# far past any single run's timeout, and "running" beside that is the reading
# that stops someone investigating a dead run.
nine_days = 1786460000 - 9 * 86400
stuck = annotated(1, 2, nine_days, [{"comm": "python3", "profile": "p"}])
check(stuck["state"], "stuck",
      "a live runner over a long-dead log must not read as running")
check(stuck["eta_s"], None, "and must not offer an ETA")
check_true(stuck["running"], "though the process is still recorded as matched")

host = {"host": "av2", "reachable": True, "hostname": "av2", "branch": "b",
        "head": "abc1234", "dirty": False, "hidden": 0,
        "processes": [{"comm": "python3", "profile": "p"}],
        "campaigns": [dict(stuck, profile="p", branch="b",
                           binary_commit="abc1234")]}
check_true(any("producing nothing" in n for n in C.status_notes([host])),
           "and says so distinctly rather than collapsing to stalled")

# The boundary is the harness's own bound on one run's silence, so a campaign
# inside it is still running on the same evidence.
fresh = annotated(1, 2, 1786460000 - C.STALE_RUN_S + 60,
                  [{"comm": "python3", "profile": "p"}])
check(fresh["state"], "running", "a log inside the threshold still corroborates")
just_past = annotated(1, 2, 1786460000 - C.STALE_RUN_S - 60,
                      [{"comm": "python3", "profile": "p"}])
check(just_past["state"], "stuck", "and one outside it does not")

# No log at all is a campaign whose first run directory does not exist yet.
no_log = annotated(0, 400, None, [{"comm": "python3", "profile": "p"}])
check(no_log["state"], "running",
      "a just-launched campaign with no run.log yet is not stuck")

check(C.human_duration(None), "-", "unknown duration")
check(C.human_duration(45), "45s", "seconds")
check(C.human_duration(3900), "1h05m", "hours and minutes")
check(C.human_duration(300000), "3d11h", "days and hours")
check(C.human_bytes(0), "0B", "zero bytes")
check(C.human_bytes(3774873), "3.6MB", "megabytes")


# ── The status table ──────────────────────────────────────────────────────────

unreachable = {"host": "av2", "reachable": False,
               "error": "ssh: connect to host av2 port 22: No route to host",
               "campaigns": [], "processes": []}
rows = C.status_rows([unreachable])
check(len(rows), 1, "an unreachable host costs one row, not the run")
check_true(rows[0][1].startswith("(unreachable: ssh: connect"),
           "and says why")
check_true(len(rows[0][1]) <= 60,
           "a paragraph-long ssh error must not widen the whole column")

timed_out = dict(unreachable, error="timed out after 45s")
check_true(C.status_rows([timed_out])[0][1].startswith("(no answer:"),
           "a deadline is reported as a deadline, not as a dead host")
check(C.is_timeout("timed out after 45s"), True, "timeout recognised")
check(C.is_timeout("ssh: no route to host"), False, "an ssh failure is not one")
check(C.is_timeout(None), False, "no error is not a timeout")

fallback = {"host": "av2", "reachable": True, "hostname": "av2",
            "branch": "b", "head": "abc1234", "dirty": False, "hidden": 0,
            "processes": [],
            "campaigns": [dict(topup, rows_done=401, rows_planned=None,
                               rows_from_csv=True, profile="replicate",
                               branch="b", binary_commit="abc1234",
                               state="stalled", pct=None)]}
check(C.status_rows([fallback])[0][2], "~401/?",
      "a whole-CSV count is marked in the table, never passed off as progress")
check_true(any("whole CSV" in n for n in C.status_notes([fallback])),
           "and explained in a note")

check(C.checkout_rows([unreachable])[0][5], "unreachable",
      "the checkout table degrades too")

live = {"host": "av3", "reachable": True, "hostname": "av3",
        "branch": "feat/x", "head": "abc1234", "dirty": True, "hidden": 0,
        "processes": [{"comm": "peredur", "profile": None},
                      {"comm": "peredur", "profile": None}],
        "campaigns": [dict(done, branch="feat/other", binary_commit="b093374",
                           dirty_binary=True)]}
check(C.checkout_rows([live])[0],
      ["av3", "av3", "feat/x", "abc1234", "dirty", "peredur"],
      "the checkout table names the branch a resumed run would use")
check(C.status_rows([live])[0][7], "feat/other!",
      "a campaign launched on a branch the checkout has left is flagged")
check(C.status_rows([live])[0][8], "b093374*",
      "a campaign launched off a dirty binary is flagged")
check_true(any("dirty" in n for n in C.status_notes([live])),
           "and the flag is explained in a note")


# ── status for a fingerprint phase ────────────────────────────────────────────
#
# fingerprint_members.py writes its manifest under one fixed directory, and the
# detail probe counts rows in the progress CSV it names; the planned count is
# the subject list's length from the manifest.

FPRINT_MANIFEST = """{
  "kind": "fingerprint",
  "hostname": "av1",
  "started": "2026-10-06T10:00:00+0100",
  "finished": null,
  "out": "experiments/fp/done-s-av1.csv",
  "planned": 50,
  "git": {"branch": "campaign/pooled", "head": "abc1234def"},
  "binaries": {"peredur": {"commit_short": "abc1234", "dirty": "0"}}
}"""

FPRINT_INVENTORY = f"""##PS
python3 python3 scripts/fingerprint_members.py s-av1.txt m w experiments/fp --manifest experiments/compare-manifests/fp.draw.json
##HOST
av1
1786460000
##GIT
campaign/pooled
abc1234
0
##MANIFESTS
##PHASEMANIFESTS
##CFILE experiments/compare-manifests/fp.draw.json
{FPRINT_MANIFEST}
##ENDCFILE
##END
"""

check_true("experiments/compare-manifests -maxdepth 1" in
           C.inventory_script("/r") and "*.json" in C.inventory_script("/r"),
           "the inventory sweeps the phase manifest directory with find")
cinv = C.parse_inventory(FPRINT_INVENTORY)
check(len(cinv["phase_manifests"]), 1, "a phase manifest is parsed")
check(cinv["manifests"], [], "and is not mistaken for a run manifest")
cprocs = C.live_processes(cinv["ps"])
check((cprocs[0].get("kind"), cprocs[0].get("manifest")),
      ("fingerprint", "experiments/compare-manifests/fp.draw.json"),
      "fingerprint_members.py is read as a fingerprint pass naming its "
      "manifest")
crec = C.campaigns_from_phase_manifests(cinv["phase_manifests"])
cr = crec[0]
check((cr["kind"], cr["label"], cr["out"], cr["rows_planned"],
       cr["binary_commit"]),
      ("fingerprint", "fingerprint:fp.draw", "experiments/fp/done-s-av1.csv",
       50, "abc1234"),
      "one record per manifest, planned from the subject count")
cdetail = C.detail_script("/r", crec)
check_true("##CAMPAIGN fingerprint:fp.draw" in cdetail
           and "wc -l < experiments/fp/done-s-av1.csv" in cdetail
           and "run_experiments.py" not in cdetail,
           f"the detail probe counts the progress rows: {cdetail}")
cparsed = C.parse_detail("##CAMPAIGN fingerprint:fp.draw\n##CSVROWS 21\n"
                         "##OUTMTIME 1786459940\n##END\n")[
    "fingerprint:fp.draw"]
check((cparsed["rows_done"], cparsed.get("rows_from_csv")), (20, None),
      "the header is not a row, and the count is not marked as a fallback")
cann = dict(cr, **cparsed)
C.annotate(cann, {"epoch": 1786460000, "processes": cprocs})
check(cann["state"], "running", "the pass naming the manifest claims it")
crow = C.status_rows([{"host": "av1", "reachable": True,
                       "branch": "campaign/pooled", "processes": cprocs,
                       "campaigns": [cann]}])[0]
check(crow[1:5], ["fingerprint:fp.draw", "20/50", "40%", "running"],
      "and status reports subjects done against subjects planned")
cdone = dict(cr, rows_done=50, log_mtime=1786459940)
C.annotate(cdone, {"epoch": 1786460000, "processes": []})
check(cdone["state"], "done", "every subject with a row is done")
check_true(any(kind == "busy" for kind, _ in C.stage_refusals(
    C.HostProbe(branch="b", head="h", binary={"commit": "h", "dirty": "0"},
                processes=cprocs), "b")),
           "and a live fingerprint pass blocks a stage")

# A pool pass reports as the other unseeded kinds do: subjects finished, from
# its progress CSV, against the subject list's length in its manifest.
pprocs = C.live_processes([
    "python3 python3 scripts/pool_members.py d.toml experiments/pm "
    "--subjects-file s-av2.txt --manifest experiments/compare-manifests/"
    "pooled.pool.json"])
check((pprocs[0].get("kind"), pprocs[0].get("manifest")),
      ("pool", "experiments/compare-manifests/pooled.pool.json"),
      "pool_members.py is read as a pool pass naming its manifest")
prec = C.campaigns_from_phase_manifests([{
    "kind": "pool", "file": "experiments/compare-manifests/pooled.pool.json",
    "hostname": "av2", "started": "2026-11-09T10:00:00+0000",
    "out": "experiments/pm/done-s-av2.csv", "planned": 9,
    "git": {"branch": "b", "head": "abc1234def"}}])[0]
check((prec["kind"], prec["label"], prec["out"], prec["rows_planned"]),
      ("pool", "pool:pooled.pool", "experiments/pm/done-s-av2.csv", 9),
      "a pool manifest is one record, planned from its subject count")
pann = dict(prec, rows_done=4, log_mtime=1786459940)
C.annotate(pann, {"epoch": 1786460000, "processes": pprocs})
check(pann["state"], "running", "and the pool pass naming it claims it")

# A reduce pass reports steps done (gather, reduce) from its progress CSV.
# The reduction takes no manifest, so a live one is matched by the output
# directory it writes, and the gather's rsync by its destination.
rprocs = C.live_processes([
    "python3 python3 scripts/pooled_reduce.py d.toml m "
    "experiments/x-collected /home/u/c/experiments/x-reduced --jobs 4 "
    "--pooled-balls",
    "rsync rsync -a --delete -e ssh av3:/c/experiments/x/ "
    "/home/u/c/experiments/x-collected/av3/",
    "python3 python3 scripts/pooled_reduce.py d.toml m experiments/x-collected "
    "experiments/other"])
check([(p.get("kind"), p.get("out")) for p in rprocs],
      [("reduce", "/home/u/c/experiments/x-reduced"), ("gather", None),
       ("reduce", "experiments/other")],
      "pooled_reduce.py is a reduction naming OUT_DIR, and rsync a gather")
rrec = C.campaigns_from_phase_manifests([{
    "kind": "reduce", "file": "experiments/compare-manifests/pooled.reduce.json",
    "hostname": "av2", "started": "2026-11-20T10:00:00+0000",
    "out": "experiments/x-reduced/done.csv", "planned": 2,
    "reduce_out": "experiments/x-reduced",
    "collected": "experiments/x-collected",
    "log": "experiments/queue/004-pooled.log",
    "git": {"branch": "b", "head": "abc1234def"}}])[0]
check((rrec["kind"], rrec["label"], rrec["out"], rrec["rows_planned"]),
      ("reduce", "reduce:pooled.reduce", "experiments/x-reduced/done.csv", 2),
      "a reduce manifest is one record, planned from its step count")
rdetail = C.detail_script("/r", [rrec])
check_true("wc -l < experiments/x-reduced/done.csv" in rdetail
           and "stat -c %Y experiments/queue/004-pooled.log" in rdetail,
           f"its probe counts finished steps and reads the log's age: {rdetail}")
for procs, want, why in (
        ([rprocs[0]], "running", "the reduction writing its out claims it"),
        ([rprocs[1]], "running", "so does the gather into its tree"),
        ([rprocs[2]], "stalled", "a reduction writing elsewhere does not")):
    rann = dict(rrec, rows_done=1, log_mtime=1786459940)
    C.annotate(rann, {"epoch": 1786460000, "processes": procs})
    check(rann["state"], want, why)
rann = dict(rrec, rows_done=2, log_mtime=1786459940)
C.annotate(rann, {"epoch": 1786460000, "processes": []})
check(rann["state"], "done", "every step recorded is done")


# ── collect: merge and verification against local fixtures ────────────────────

CSV_HEADER = ["sweep", "level_name", "selection", "weakening", "metric",
              "repair_mode", "spec", "seed", "commit", "dirty", "wall_time_s"]


def write_csv(path: Path, rows: list[dict]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, "w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=CSV_HEADER)
        writer.writeheader()
        for row in rows:
            writer.writerow(row)


def row(seed, spec="amba", selection="nsga2-apportion", commit="aaaaaaa"):
    return {"sweep": "R", "level_name": "elit0.1", "selection": selection,
            "weakening": "wkoff", "metric": "log", "repair_mode": "mono",
            "spec": spec, "seed": seed, "commit": commit, "dirty": "0",
            "wall_time_s": "1.0"}


def make_checkout(root: Path, rows: list[dict], seeds: list[int]) -> None:
    write_csv(root / "experiments" / "results-fixture.csv", rows)
    for seed in seeds:
        run = root / "experiments" / "results-fixture" / f"run_seed{seed:02d}"
        run.mkdir(parents=True, exist_ok=True)
        (run / "run.log").write_text(f"seed {seed}\n")


def collect_args(**kwargs) -> argparse.Namespace:
    base = {"profile": "fixture", "host": None, "dry_run": False,
            "no_results": False, "csv": "results-fixture.csv",
            "results_dir": "results-fixture"}
    base.update(kwargs)
    return argparse.Namespace(**base)


tmp = Path(tempfile.mkdtemp(prefix="campaign-test-"))
real_merge_root = merge.REPO_ROOT
try:
    hosts = {"h1": tmp / "h1", "h2": tmp / "h2"}
    make_checkout(hosts["h1"], [row(s) for s in (0, 1)], [0, 1])
    make_checkout(hosts["h2"], [row(s) for s in (2, 3)], [2, 3])
    dest = tmp / "dest"
    (dest / "experiments").mkdir(parents=True)

    C.REPO_ROOT = dest
    use_hosts('[h1]\nroot = "/x"\n[h2]\nroot = "/x"\n')
    C.source_root = lambda host: str(hosts[host])
    # pull_source resolves the per-run destination against merge's own repo
    # root, which is the real checkout. Both have to point at the fixture or
    # the test writes result trees into the working tree.
    merge.REPO_ROOT = dest

    merged = dest / "experiments" / "results-fixture.csv"
    check(C.cmd_collect(collect_args()), 0, "a clean two-host collect verifies")
    check(len(merge.read_rows(merged)[1]), 4, "both halves land in the merge")
    check_true((dest / "experiments" / "results-fixture" /
                "run_seed03" / "run.log").exists(),
               "the per-run trees come across too")

    # Idempotent: re-collecting an already merged campaign overlaps on every
    # key, which the union arithmetic must read as "already here" rather than
    # as a duplicate.
    check(C.cmd_collect(collect_args()), 0, "re-collecting still verifies")
    check(len(merge.read_rows(merged)[1]), 4, "and adds no rows")

    # A host whose CSV records the same runs under a different binary must not
    # split the key: `commit` is not a key field, and a collect that made it
    # one would double every row.
    check_true("commit" not in merge.KEY_FIELDS,
               "commit must never join the natural key")
    write_csv(hosts["h2"] / "experiments" / "results-fixture.csv",
              [row(s, commit="bbbbbbb") for s in (2, 3)])
    check(C.cmd_collect(collect_args()), 0, "a rebuilt binary re-collects clean")
    check(len(merge.read_rows(merged)[1]), 4, "and still yields four rows")

    # A host asked for that contributes nothing is the silent-loss case the
    # union check cannot see: computed over the survivors alone it agrees with
    # itself perfectly and would print OK over half a campaign. Both ways a
    # host can drop out are covered -- a transfer that raises, and one that
    # returns no CSV.
    for label, sabotage in (
        ("rsync fails", lambda: shutil.rmtree(hosts["h2"])),
        ("no CSV", lambda: (hosts["h2"] / "experiments"
                            / "results-fixture.csv").unlink()),
    ):
        make_checkout(hosts["h2"], [row(s) for s in (2, 3)], [2, 3])
        sabotage()
        buffer = io.StringIO()
        with contextlib.redirect_stdout(buffer):
            code = C.cmd_collect(collect_args())
        printed = buffer.getvalue()
        check(code, 1, f"a collect losing a host must exit non-zero ({label})")
        check_true("OK: every source row" not in printed,
                   f"and must not print the OK line ({label})")
        check_true("INCOMPLETE" in printed and "h2" in printed,
                   f"and must name the host it lost ({label})")

    # What did arrive is still merged, because the merge is keyed and
    # idempotent: a later run against the recovered host completes the file.
    check(len(merge.read_rows(merged)[1]), 4, "the surviving rows are kept")

    make_checkout(hosts["h2"], [row(s) for s in (2, 3)], [2, 3])
    check(C.cmd_collect(collect_args()), 0,
          "and the recovered host collects clean afterwards")

    # Verification has to be able to fail: a merged file holding one key twice
    # is exactly what a broken merge produces, and it must say so.
    doubled = dest / "experiments" / "doubled.csv"
    write_csv(doubled, [row(0), row(0)])
    check(C.verify_merge(doubled, set(), {}), False,
          "a duplicated key must fail verification")

    lossy = dest / "experiments" / "lossy.csv"
    write_csv(lossy, [row(0)])
    check(C.verify_merge(lossy, {merge.key_of(row(9))}, {}), False,
          "a row present before the merge and absent after must fail")

    # ── collect --outputs ─────────────────────────────────────────────────────
    #
    # A fingerprint or aurus pass leaves a tree, not one CSV per run: each host's directory comes across whole and nothing is
    # joined. A host with nothing there is INCOMPLETE.
    for h in ("h1", "h2"):
        tree = hosts[h] / "experiments" / "analysis-fixture" / "fp" / f"s-{h}"
        tree.mkdir(parents=True)
        (tree / "fp.tsv").write_text("x\t0f\n")
        (hosts[h] / "experiments" / "analysis-fixture"
         / f"subsumption-{h}.csv").write_text("id,relation\n")
    buffer = io.StringIO()
    with contextlib.redirect_stdout(buffer):
        code = C.cmd_collect(collect_args(outputs="analysis-fixture"))
    check(code, 0, f"an outputs collect from two hosts exits 0: "
                   f"{buffer.getvalue()}")
    got_out = dest / "experiments" / "analysis-fixture"
    check_true((got_out / "h1" / "fp" / "s-h1" / "fp.tsv").is_file()
               and (got_out / "h2" / "subsumption-h2.csv").is_file(),
               "each host's tree lands under <out>/<host>/")
    check_true(not (dest / "experiments" / "analysis-fixture.csv").exists(),
               "and nothing is joined")
    shutil.rmtree(hosts["h2"] / "experiments" / "analysis-fixture")
    shutil.rmtree(got_out / "h2")
    buffer = io.StringIO()
    with contextlib.redirect_stdout(buffer):
        code = C.cmd_collect(collect_args(outputs="analysis-fixture"))
    check((code, "INCOMPLETE" in buffer.getvalue() and "h2" in buffer.getvalue()),
          (1, True), "a host with no outputs makes the collect INCOMPLETE")
finally:
    merge.REPO_ROOT = real_merge_root
    use_hosts(LAB_HOSTS)
    shutil.rmtree(tmp, ignore_errors=True)

# ── TOML ──────────────────────────────────────────────────────────────────────

importlib.reload(C)

DECLARATION = """
# The campaign this file declares.
name = "journal-subject"
branch = "feat/journal-subject"
profile = "journal-subject"
seeds = "0-199"
phases = [ { profile = "journal-subject", jobs = 4 } ]
"""

HEADER_FORM = """
name = "two-phase"
branch = "feat/two-phase"
seeds = "0-9"

[[phases]]
name = "warm"
profile = "journal-pilot-subject"
jobs = 2
specs = ["amba", "lily02"]

[[phases]]
profile = "journal-pilot-subject"
jobs = 4
"""

check(C.parse_toml(DECLARATION)["phases"],
      [{"profile": "journal-subject", "jobs": 4}],
      "an inline array of inline tables")
check(C.parse_toml(HEADER_FORM)["phases"][0]["specs"], ["amba", "lily02"],
      "[[phases]] headers are the same thing as the inline array")

roundtrip = {"campaign": "x", "seeds": "0-99", "phase": 2, "state": "failed",
             "log": ['said "no"', "line\ttwo"], "flag": False}
check(C.parse_toml(C.dump_toml(roundtrip)), roundtrip,
      "an entry survives being written and read back")

for bad, why in (
    ('a = { b = 1,\n c = 2 }', "a newline inside an inline table"),
    ('a = 1\na = 2', "a duplicate key"),
    ('a = "unterminated', "an unterminated string"),
    ("[t]\n[t]", "a duplicate table"),
):
    try:
        C.parse_toml(bad)
        check_true(False, f"{why} must be rejected")
    except C.TomlError:
        pass


# ── The campaign declaration ──────────────────────────────────────────────────

def write_declaration(root: Path, name: str, text: str) -> Path:
    path = root / "experiments" / name / "campaign.toml"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)
    return path


def declaration_error(root: Path, name: str, text: str) -> str:
    write_declaration(root, name, text)
    try:
        C.load_campaign(name, root)
    except C.CampaignError as exc:
        return str(exc)
    return ""


decl_root = Path(tempfile.mkdtemp(prefix="campaign-decl-"))
try:
    # The same shape as DECLARATION above, on a profile this checkout defines:
    # journal-subject's own profile lives on its branch, which is the normal case
    # and is why load_campaign checks against the runner rather than a list.
    write_declaration(decl_root, "probe", DECLARATION
                      .replace("journal-subject", "probe")
                      .replace('profile = "probe"', 'profile = "journal-pilot-subject"'))
    campaign = C.load_campaign("probe", decl_root)
    check(campaign["branch"], "feat/probe", "branch from the file")
    check(campaign["seeds"], list(range(200)), "a range expands")
    check(campaign["phases"][0]["seeds"], list(range(200)),
          "and a phase with no seeds of its own takes the top-level ones")
    check(campaign["phases"][0]["profile"], "journal-pilot-subject", "the phase profile")
    check(campaign["build"], C.DEFAULT_BUILD_CMD, "the build command defaults")

    # `configs` is optional and has no default: there is no command that is
    # right for every campaign, and gen_configs.py run with the wrong flags is
    # worse than not run at all. The check that follows it is not optional,
    # which is the half that covers the declarations written before the key.
    check(campaign["configs"], None, "and configs defaults to no command")
    check(campaign["config_dirs"],
          [C.profile_configs_dir("journal-pilot-subject")],
          "with the phase's own configs directory derived for the check")
    check_true(not Path(campaign["config_dirs"][0]).is_absolute(),
               "relative, since the absolute form names this machine's home "
               "directory and the check runs on somebody else's")

    write_declaration(decl_root, "gen", DECLARATION
                      .replace("journal-subject", "gen")
                      .replace('profile = "gen"', 'profile = "journal-pilot-subject"')
                      + '\nconfigs = "python3 scripts/gen_configs.py --x"\n')
    check(C.load_campaign("gen", decl_root)["configs"],
          "python3 scripts/gen_configs.py --x",
          "a declared configs command is carried through")

    for bad, why in (('configs = ""', "an empty configs command"),
                     ("configs = 3", "a configs key that is not a string"),
                     ("configs = true", "a configs key that is a flag")):
        got = declaration_error(decl_root, "badconfigs", f"""
name = "badconfigs"
branch = "feat/x"
seeds = "0-1"
phases = [ {{ profile = "journal-subject", jobs = 1 }} ]
{bad}
""")
        check_true("configs must be a non-empty string" in got,
                   f"{why} must be refused ({got!r})")

    # ── confine: a CPU set and a memory cap on a run phase ───────────────────
    #
    # A campaign sharing a host with other users' jobs. The unconfined launch
    # must stay byte for byte what it was, since every archived campaign's
    # queue log records it. A host's confine lives in the hosts file; the
    # line appended to LAB_HOSTS here lands in av3's table, the last one.
    def confined(confine: str, phase_extra: str = "") -> dict:
        use_hosts(LAB_HOSTS + (f"confine = {confine}\n" if confine else ""))
        write_declaration(decl_root, "confined", f"""
name = "confined"
branch = "feat/x"
seeds = "0-3"
phases = [ {{ profile = "journal-subject", jobs = 2 {phase_extra}}} ]
""")
        try:
            return C.load_campaign("confined", decl_root)["phases"][0]
        finally:
            use_hosts(LAB_HOSTS)

    base_cmd = C.phase_command(confined(""), [0, 1], "av3")
    plain = confined("")
    check(C.confine_prefix(plain, "av3", "u"), [],
          "no confine key gives no prefix")
    check(C.phase_command(plain, [0, 1], "av3",
                          prefix=C.confine_prefix(plain, "av3", "u")),
          base_cmd, "and the launch command is unchanged")
    check(base_cmd, " ".join([C.RUNNER_CMD, "--profile", "journal-subject",
                              "--jobs", "2", "--seeds", "0", "1"]),
          "which is the runner and its arguments alone")
    unit = C.confine_unit({"file": "007-confined.toml"}, 1)
    check(unit, "peredur-007-confined-p1", "the scope is named by entry and phase")
    only_cpus = confined('{ cpus = "0-15" }')
    check(C.confine_prefix(only_cpus, "av3", unit), ["taskset", "-c", "0-15"],
          "cpus alone is taskset alone, with no scope")
    check(C.confine_prefix(only_cpus, "av2", unit), [],
          "and confines only the host whose entry has it")
    only_mem = confined('{ memory_max = "24G" }')
    check(C.confine_prefix(only_mem, "av3", unit),
          ["systemd-run", "--user", "--scope", "-q", "--collect", "--unit",
           unit, "-p", "MemoryMax=24G", "-p", "MemorySwapMax=0"],
          "memory_max alone is a scope with no swap, and no taskset")
    both = confined('{ cpus = "0-15", memory_max = "24G" }')
    check(C.phase_command(both, [0, 1], "av3",
                          prefix=C.confine_prefix(both, "av3", unit)),
          "systemd-run --user --scope -q --collect --unit "
          "peredur-007-confined-p1 -p MemoryMax=24G -p MemorySwapMax=0 "
          "taskset -c 0-15 " + base_cmd,
          "both keys wrap the scope around taskset around the runner")
    over = confined('{ cpus = "0-15", memory_max = "24G" }',
                    ', confine = { cpus = "0-7" }')
    check((C.confine_prefix(over, "av3", unit), C.confine_prefix(over, "av2", unit)),
          (["taskset", "-c", "0-7"], ["taskset", "-c", "0-7"]),
          "a phase's flat confine replaces the hosts file's on every host")
    freed = confined('{ cpus = "0-15" }', ", confine = {}")
    check(C.confine_prefix(freed, "av3", unit), [],
          "and an empty one runs the phase unconfined")
    check(C.confine_prefix(confined('{ cpus = "0-3,8,10-11" }'),
                           "av3", unit)[-1], "0-3,8,10-11",
          "a comma-separated CPU list is passed through as written")
    check(C.confine_prefix(confined('{ memory_max = "50%" }'),
                           "av3", unit)[-3], "MemoryMax=50%",
          "a percentage cap is accepted")

    for bad, want in (
            ('{ cpus = "0-15:2" }', "not a CPU or a LOW-HIGH range"),
            ('{ cpus = "0 - 15" }', "not a CPU or a LOW-HIGH range"),
            ('{ cpus = "" }', "cpus must be a non-empty string"),
            ('{ cpus = 15 }', "cpus must be a non-empty string"),
            ('{ cpus = "15-0" }', "counts backwards"),
            ('{ cpus = "0-7,4-9" }', "names a CPU twice"),
            ('{ memory_max = "24GB" }', "memory_max must be a string"),
            ('{ memory_max = "1.5G" }', "memory_max must be a string"),
            ('{ memory_max = 24 }', "memory_max must be a string"),
            ('{ memory_max = "0G" }', "is zero"),
            ('{ memory_max = "150%" }', "not a percentage"),
            ('{ allowed_cpus = "0-15" }', "unknown key(s) allowed_cpus"),
            ('"0-15"', "must be a table with")):
        got = declaration_error(decl_root, "confined", f"""
name = "confined"
branch = "feat/x"
seeds = "0-1"
phases = [ {{ profile = "journal-subject", jobs = 1, confine = {bad} }} ]
""")
        check_true(want in got, f"confine = {bad} must be refused with "
                                f"{want!r} ({got!r})")
    # The unseeded kinds take confine too, so a fingerprint pass can share a
    # host.
    write_declaration(decl_root, "confunseeded", """
name = "confunseeded"
branch = "feat/x"

[[phases]]
kind = "pool"
design = "d.toml"
subjects = "s-{host}.txt"
out = "m"

[[phases]]
kind = "fingerprint"
subjects = "s-{host}.txt"
members = "m"
work = "w"
out = "o"
confine = { cpus = "16-23" }

[[phases]]
kind = "fingerprint"
name = "again"
subjects = "s-{host}.txt"
members = "m"
work = "w2"
out = "o2"
confine = {}
""")
    use_hosts(LAB_HOSTS + 'confine = { cpus = "16-31", memory_max = "24G" }\n')
    try:
        pool_p, fp_p, cmp_p = C.load_campaign("confunseeded", decl_root)["phases"]
    finally:
        use_hosts(LAB_HOSTS)
    check(C.confine_prefix(pool_p, "av3", unit),
          ["systemd-run", "--user", "--scope", "-q", "--collect", "--unit",
           unit, "-p", "MemoryMax=24G", "-p", "MemorySwapMax=0",
           "taskset", "-c", "16-31"],
          "a pool phase takes the hosts file's confine")
    check(C.confine_prefix(pool_p, "av2", unit), [],
          "and only on the host whose entry has it")
    check(C.confine_prefix(fp_p, "av3", unit), ["taskset", "-c", "16-23"],
          "a fingerprint phase's own confine replaces the hosts file's")
    check(C.confine_prefix(cmp_p, "av3", unit), [],
          "and an empty one frees the host")
    check(C.phase_command(fp_p, [], "av3", prefix=C.confine_prefix(fp_p, "av3", unit))
          .startswith("taskset -c 16-23 " + C.phase_launcher(fp_p)),
          True, "and the launch starts with the prefix")

    # Every profile the phases name, not only the campaign-level default: the
    # second phase's configs directory is the one nothing else would check.
    write_declaration(decl_root, "twoprofiles", """
name = "twoprofiles"
branch = "feat/x"
seeds = "0-1"
phases = [ { profile = "journal-subject", jobs = 1 }, { profile = "journal-pilot-subject", jobs = 1 } ]
""")
    two = C.load_campaign("twoprofiles", decl_root)
    check(two["config_dirs"],
          sorted({C.profile_configs_dir("journal-subject"), C.profile_configs_dir("journal-pilot-subject")}),
          "a campaign straddling two profiles checks both configs directories")

    for text, expect_in, why in (
        ('seeds = "0-"', "not a seed", "an open-ended range"),
        ('seeds = "9-0"', "backwards", "a range counting backwards"),
        ('seeds = "amba"', "not a seed", "a non-numeric range"),
        ('seeds = ""', "non-empty string", "an empty range"),
        ('seeds = "0-2,1-3"', "repeats", "a range repeating itself"),
    ):
        got = declaration_error(decl_root, "malformed", f"""
name = "malformed"
branch = "feat/x"
{text}
phases = [ {{ profile = "journal-subject", jobs = 1 }} ]
""")
        check_true(expect_in in got, f"{why} must be refused ({got!r})")

    unknown = declaration_error(decl_root, "unknown-profile", """
name = "unknown-profile"
branch = "feat/x"
seeds = "0-1"
phases = [ { profile = "no-such-profile", jobs = 1 } ]
""")
    check_true("defines no profile" in unknown,
               "a profile the runner does not define must be refused")
    check_true("journal-pilot-subject" in unknown, "and the known ones listed")

    # campaign.toml names a profile; it never redefines one. Eighteen archived
    # campaigns vendor their own copy of run_experiments.py, so a second copy
    # of that table here would be the nineteenth to keep in step.
    check(C.known_profiles(), set(__import__("run_experiments").PROFILES),
          "the profile list comes from the runner, not from a copy")

    for text, expect_in, why in (
        ('name = "wrong"\nbranch = "b"\nseeds = "0"\n'
         'phases = [ { profile = "journal-subject" } ]', "directory is",
         "a name that disagrees with its directory"),
        ('name = "decl"\nbranch = "b"\nseeds = "0"\n'
         'phases = []', "non-empty array", "no phases"),
        ('name = "decl"\nbranch = "b"\nseed_range = "0-9"\nseeds = "0"\n'
         'phases = [ { profile = "journal-subject" } ]', "unknown key",
         "a key nobody reads"),
        ('name = "decl"\nbranch = "b"\nseeds = "0"\n'
         'phases = [ { profile = "journal-subject", jobs = 0 } ]', "positive integer",
         "a job count of zero"),
    ):
        got = declaration_error(decl_root, "decl", text)
        check_true(expect_in in got, f"{why} must be refused ({got!r})")

    check_true("name = None" in declaration_error(decl_root, "absent", ""),
               "an empty file is not a valid declaration")
    missing = ""
    try:
        C.load_campaign("never-declared", decl_root)
    except C.CampaignError as exc:
        missing = str(exc)
    check_true("no campaign declaration" in missing,
               "and a campaign with no declaration at all names the path")

    # ── a fingerprint phase ───────────────────────────────────────────────────
    #
    # Not seed-split: each host runs its own subject list, named by a path
    # with {host} in it, and budgets default to fingerprint_members.py's.
    write_declaration(decl_root, "fprint", """
name = "fprint"
branch = "campaign/fp"

[[phases]]
name = "draw"
kind = "fingerprint"
subjects = "experiments/fprint/subjects-{host}.txt"
members = "experiments/fprint/members"
work = "experiments/fp-work"
out = "experiments/fp-out/fp"
workers = 4
""")
    fprint = C.load_campaign("fprint", decl_root)
    fp_phase = fprint["phases"][0]
    check((fp_phase["kind"], fp_phase["name"], fp_phase["words"],
           fp_phase["seed"], fp_phase["workers"], fp_phase["black_timeout"],
           fp_phase["hosts"]),
          ("fingerprint", "draw", 32768, 3, 4, 30, None),
          "a fingerprint phase parses, its budgets defaulting to "
          "fingerprint_members.py's")
    check(fprint["config_dirs"], [], "and reads no configs directory")
    check(C.phase_args(fp_phase, [], "av2"),
          ["experiments/fprint/subjects-av2.txt", "experiments/fprint/members",
           "experiments/fp-work", "experiments/fp-out/fp",
           "--words", "32768", "--seed", "3", "--workers", "4",
           "--black-timeout", "30",
           "--manifest", "experiments/compare-manifests/fprint.draw.json"],
          "{host} is expanded per host, and every budget is stated")
    check_true(C.phase_command(fp_phase, [], "av1").startswith(
        C.FINGERPRINT_CMD + " experiments/fprint/subjects-av1.txt "),
               "and its command is fingerprint_members.py's")
    check(all(C.phase_runs_on(fp_phase, h, []) for h in C.host_names()),
          True, "it runs on every host in the hosts file")
    check(C.new_entry(fprint, "av3", 4, "b" * 40,
                      C.plan_split(fprint, ["av3"]))["phase_seeds"], [""],
          "and an entry for it freezes no seeds")

    write_declaration(decl_root, "fpnarrow", """
name = "fpnarrow"
branch = "b"
phases = [ { kind = "fingerprint", subjects = "s.txt", members = "m", work = "w", out = "o", hosts = ["av2"], seed = 0 } ]
""")
    nop = C.load_campaign("fpnarrow", decl_root)["phases"][0]
    check((nop["seed"], nop["name"], C.phase_runs_on(nop, "av1", []),
           C.phase_runs_on(nop, "av2", [])),
          (0, "fingerprint", False, True),
          "seed may be 0, the name defaults, and hosts narrows the list")

    paths = 'subjects = "s.txt", members = "m", work = "w", out = "o"'
    for body, expect_in, why in (
        (paths + ", bogus = 1", "unknown key(s) bogus", "an unknown key"),
        (paths + ', profile = "full"', "unknown key(s) profile", "a profile"),
        (paths + ', sweeps = ["A"], specs = ["x"]',
         "unknown key(s) specs, sweeps", "selection keys"),
        (paths + ', pairs = "p.csv"', "unknown key(s) pairs", "a pair list"),
        ('members = "m", work = "w", out = "o"', "needs subjects",
         "a missing subject list"),
        ('subjects = "s-{seed}.txt", members = "m", work = "w", out = "o"',
         "only {host}", "a placeholder other than {host}"),
        (paths + ", workers = 0", "at least 1", "a worker count of zero"),
        (paths + ', hosts = { av1 = "0-1" }', "array of host names",
         "a seed table for hosts"),
        (paths + ', hosts = ["av7"]', "unknown host(s) av7",
         "a host the hosts file lacks"),
    ):
        got = declaration_error(decl_root, "badfp", f"""
name = "badfp"
branch = "b"
phases = [ {{ kind = "fingerprint", {body} }} ]
""")
        check_true(expect_in in got, f"{why} must be refused ({got!r})")

    write_declaration(decl_root, "pooling", """
    name = "pooling"
    branch = "b"

    [[phases]]
    kind = "pool"
    design = "x/design.toml"
    subjects = "x/subjects-{host}.txt"
    copy_from = "x/members"
    out = "pm"

    [[phases]]
    kind = "pool"
    name = "fresh"
    design = "x/design.toml"
    subjects = "x/s.txt"
    out = "pm2"
    hosts = ["av2"]
    """)
    pooling = C.load_campaign("pooling", decl_root)
    pool_ph, fresh = pooling["phases"]
    check((pool_ph["kind"], pool_ph["name"], pool_ph["hosts"],
           fresh["copy_from"], fresh["hosts"]),
          ("pool", "pool", None, None, ["av2"]),
          "a pool phase parses, copy_from is optional and hosts narrows it")
    check(C.phase_args(pool_ph, [], "av1"),
          ["x/design.toml", "pm", "--subjects-file", "x/subjects-av1.txt",
           "--copy-from", "x/members",
           "--manifest", "experiments/compare-manifests/pooling.pool.json"],
          "its arguments expand {host}, and no --allow-missing is ever passed")
    check_true(C.phase_command(pool_ph, [], "av1").startswith(C.POOL_CMD + " "),
               "and its command is pool_members.py's")
    check(C.phase_runs_on(fresh, "av1", []), False,
          "it runs only where hosts says")
    for body, expect_in, why in (
        ('design = "d", subjects = "s", out = "m", copy_from = "m/"',
         "copy_from and out name one directory", "writing into the committed pool"),
        ('design = "d", out = "m"', "needs subjects", "a missing subject list"),
        ('design = "d", subjects = "s", out = "m", words = 3',
         "unknown key(s) words", "a fingerprint budget"),
    ):
        write_declaration(decl_root, "poolbad", f"""
    name = "poolbad"
    branch = "b"
    phases = [ {{ kind = "pool", {body} }} ]
    """)
        try:
            C.load_campaign("poolbad", decl_root)
            got = "accepted"
        except C.CampaignError as exc:
            got = str(exc)
        check_true(expect_in in got, f"{why} must be refused ({got!r})")
    pool_root = Path(tempfile.mkdtemp(prefix="pool-inputs-"))
    try:
        (pool_root / "x").mkdir()
        check_true("no design at" in (C.pool_inputs_missing(
            pool_root, pool_ph, "av1") or ""),
                   "a pool phase without its design is refused before an attempt")
        (pool_root / "x" / "design.toml").write_text("# design\n")
        check_true("no subject list at" in (C.pool_inputs_missing(
            pool_root, pool_ph, "av1") or "")
                   and "subjects-av1.txt" in C.pool_inputs_missing(
                       pool_root, pool_ph, "av1"),
                   "as is one without the host's subject list")
        (pool_root / "x" / "subjects-av1.txt").write_text("fsm\n")
        check_true("no committed pool at" in (C.pool_inputs_missing(
            pool_root, pool_ph, "av1") or ""),
                   "and one whose committed pool is missing")
        (pool_root / "x" / "members").mkdir()
        check((C.pool_inputs_missing(pool_root, pool_ph, "av1"),
               C.phase_inputs_missing(pool_root, pool_ph, "av1")), (None, None),
              "which its inputs in place satisfy")
    finally:
        shutil.rmtree(pool_root, ignore_errors=True)

    # A reduce phase runs on the one host it names, over every host's outputs.
    write_declaration(decl_root, "reducing", """
    name = "reducing"
    branch = "b"

    [[phases]]
    kind = "fingerprint"
    subjects = "s-{host}.txt"
    members = "x/members"
    work = "w"
    out = "experiments/x/fp"

    [[phases]]
    kind = "reduce"
    host = "av2"
    design = "x/design.toml"
    members = "x/members"
    outputs = "experiments/x"
    collected = "experiments/x-collected"
    out = "experiments/x-reduced-{host}/"
    jobs = 4
    pooled_balls = true
    ball_k = [3]
    """)
    use_hosts(LAB_HOSTS.replace(
        "[av3]", 'confine = { cpus = "0-13", memory_max = "28G" }\n\n[av3]'))
    try:
        reducing = C.load_campaign("reducing", decl_root)
    finally:
        use_hosts(LAB_HOSTS)
    red = reducing["phases"][1]
    check((red["kind"], red["name"], red["host"], red["hosts"], red["sources"],
           red["out"], red["jobs"], red["pooled_draws"]),
          ("reduce", "reduce", "av2", ["av2"], None,
           "experiments/x-reduced-av2", 4, None),
          "a reduce phase parses: one host, no sources until it is enqueued, "
          "{host} expanded to its host and a trailing slash dropped")
    red_run = C.entry_phase(reducing, red, {"host": "av2",
                                            "hosts": ["av2", "av3"]})
    check(red_run["sources"], ["av2", "av3"],
          "an entry gives it every host the campaign was enqueued on as a source")
    check((C.phase_runs_on(red, "av2", []), C.phase_runs_on(red, "av3", [])),
          (True, False), "it runs on its host alone")
    check([(step, launcher, args) for step, launcher, args in C.reduce_steps(red)],
          [("reduce", C.REDUCE_CMD,
            ["x/design.toml", "x/members", "experiments/x-collected",
             "experiments/x-reduced-av2", "--jobs", "4", "--pooled-balls",
             "--ball-k", "3"])],
          "pooled_reduce.py on one gathered tree, every option stated")
    check_true(C.phase_command(red, [], "av2").startswith(C.REDUCE_CMD + " "),
               "and its command is pooled_reduce.py's")
    check(C.confine_prefix(red, "av2", "u"),
          ["systemd-run", "--user", "--scope", "-q", "--collect", "--unit", "u",
           "-p", "MemoryMax=28G", "-p", "MemorySwapMax=0", "taskset", "-c",
           "0-13"], "it takes its host's confine from the hosts file")
    check(C.gather_command(red, "av3", "av2", Path("/r")),
          ["rsync", "-a", "--delete", "-e", " ".join(["ssh", *C.SSH_OPTS]),
           f"{C.source_root('av3')}/experiments/x/",
           "/r/experiments/x-collected/av3/"],
          "another host's outputs come over the route collect --outputs uses")
    check(C.gather_command(red, "av2", "av2", Path("/r"))[-2:],
          ["/r/experiments/x/", "/r/experiments/x-collected/av2/"],
          "and its own host's are copied locally")
    for body, expect_in, why in (
        ('design = "d", members = "m", outputs = "experiments/o", '
         'collected = "experiments/c", out = "experiments/r"',
         "needs host", "a missing host"),
        ('host = "av7", design = "d", members = "m", outputs = "experiments/o", '
         'collected = "experiments/c", out = "experiments/r"',
         "unknown host(s) av7", "a host the hosts file lacks"),
        ('host = "av2", members = "m", outputs = "experiments/o", '
         'collected = "experiments/c", out = "experiments/r"',
         "needs design", "a missing design"),
        ('host = "av2", design = "d", outputs = "experiments/o", '
         'collected = "experiments/c", out = "experiments/r"',
         "needs members", "missing members"),
        ('host = "av2", design = "d", members = "m", outputs = "experiments/o", '
         'collected = "experiments/c", out = "experiments/r", hosts = ["av2"]',
         "unknown key(s) hosts", "a hosts array, where host names the one"),
        ('host = "av2", design = "d", members = "m", outputs = "experiments/o", '
         'collected = "experiments/c", out = "experiments/r", words = 3',
         "unknown key(s) words", "a fingerprint budget"),
        ('host = "av2", design = "d", members = "m", outputs = "experiments/o", '
         'collected = "experiments/c", out = "experiments/r", sources = ["av7"]',
         "unknown host(s) av7", "a source the hosts file lacks"),
        ('host = "av2", design = "d", members = "m", outputs = "experiments/o", '
         'collected = "experiments/o/all", out = "experiments/r"',
         "lies in outputs", "a gathered tree inside the output set"),
        ('host = "av2", design = "d", members = "m", outputs = "experiments/o", '
         'collected = "experiments/c", out = "r"',
         "must lie under experiments/", "an out collect cannot reach"),
        ('host = "av2", design = "d", members = "m", outputs = "/abs/o", '
         'collected = "experiments/c", out = "experiments/r"',
         "must be relative", "an absolute outputs"),
        ('host = "av2", design = "d", members = "m", outputs = "experiments/o", '
         'collected = "experiments/c", out = "experiments/r", '
         'pooled_balls = true, pooled_only = true',
         "exclusive", "pooled_balls with pooled_only"),
        ('host = "av2", design = "d", members = "m", outputs = "experiments/o", '
         'collected = "experiments/c", out = "experiments/r", joint = true',
         "unknown key(s) joint", "a joint pass"),
        ('host = "av2", design = "d", members = "m", outputs = "experiments/o", '
         'collected = "experiments/c", out = "experiments/r", jobs = 0',
         "jobs must be a positive integer", "zero jobs"),
        ('host = "av2", design = "d", members = "m", outputs = "experiments/o", '
         'collected = "experiments/c", out = "experiments/r", jobs = 8, '
         'confine = { cpus = "0-3" }',
         "more than the 4 CPU(s)", "more jobs than confined CPUs"),
    ):
        write_declaration(decl_root, "reducebad", f"""
    name = "reducebad"
    branch = "b"
    phases = [ {{ kind = "reduce", {body} }} ]
    """)
        try:
            C.load_campaign("reducebad", decl_root)
            got = "accepted"
        except C.CampaignError as exc:
            got = str(exc)
        check_true(expect_in in got, f"{why} must be refused ({got!r})")
    red_root = Path(tempfile.mkdtemp(prefix="reduce-inputs-"))
    try:
        check_true("no design at" in (C.reduce_inputs_missing(
            red_root, red_run, "av2") or ""),
                   "a reduce phase without its design is refused before an "
                   "attempt")
        (red_root / "x").mkdir()
        (red_root / "x" / "design.toml").write_text("# design\n")
        check_true("no members directory" in (C.reduce_inputs_missing(
            red_root, red_run, "av2") or ""), "as is one without its members")
        (red_root / "x" / "members").mkdir()
        check_true("no output set at" in (C.reduce_inputs_missing(
            red_root, red_run, "av2") or ""),
                   "and one whose own host never wrote its output set")
        (red_root / "experiments" / "x").mkdir(parents=True)
        check(C.phase_inputs_missing(red_root, red_run, "av2"), None,
              "which its inputs in place satisfy")
    finally:
        shutil.rmtree(red_root, ignore_errors=True)

    for body, expect_in, why in (
        ('members = "m", work = "w", out = "o"', "needs subjects",
         "a missing subject list"),
        ('subjects = "s", members = "m", out = "o"', "needs work",
         "a missing work directory"),
        ('subjects = "s", members = "m", work = "w", out = "o", jobs = 2',
         "unknown key(s) jobs", "another kind's budget"),
        ('subjects = "s", members = "m", work = "w", out = "o", profile = "x"',
         "unknown key(s) profile", "a profile"),
        ('subjects = "s-{seed}", members = "m", work = "w", out = "o"',
         "only {host}", "a placeholder other than {host}"),
        ('subjects = "s", members = "m", work = "w", out = "o", words = 0',
         "at least 1", "zero words"),
        ('subjects = "s", members = "m", work = "w", out = "o", seed = -1',
         "at least 0", "a negative seed"),
        ('subjects = "s", members = "m", work = "w", out = "o", '
         'hosts = { av1 = "0" }', "array of host names", "a seed table"),
    ):
        got = declaration_error(decl_root, "badfp", f"""
name = "badfp"
branch = "b"
phases = [ {{ kind = "fingerprint", {body} }} ]
""")
        check_true(expect_in in got, f"{why} must be refused ({got!r})")

    check(two["phases"][0]["kind"], "run",
          "a phase that names no kind is a run phase")
finally:
    shutil.rmtree(decl_root, ignore_errors=True)

# ── analysis phases ───────────────────────────────────────────────────────────

ana_root = Path(tempfile.mkdtemp(prefix="campaign-analysis-"))
REAL_ANALYSIS = {n: getattr(C, n) for n in ("source_readiness", "source_root",
                                            "source_path", "run_shell")}
try:
    (ana_root / "scripts").mkdir()
    # Records its arguments and the first PATH entry, one line each.
    (ana_root / "scripts" / "echo_args.py").write_text(
        "import os, sys\n"
        "with open('calls.txt', 'a') as h:\n"
        "    h.write(' '.join(sys.argv[1:]) + '|'\n"
        "            + os.environ['PATH'].split(os.pathsep)[0] + '\\n')\n"
        "sys.exit(int(os.environ.get('ECHO_EXIT', '0')))\n")
    ANALYSIS_DECL = """
name = "ana"
branch = "b"
seeds = "0-1"

[[phases]]
name = "runs"
profile = "journal-pilot-subject"

[[phases]]
kind = "analysis"
name = "per-host"
scope = "host"
script = "scripts/echo_args.py"
args = ["experiments/out-{host}", "--jobs", "2"]
after = ["runs"]
path = ["tools/bin"]

[[phases]]
kind = "analysis"
name = "across"
scope = "cross"
script = "scripts/echo_args.py"
args = ["experiments/tree", "experiments/gathered/*/experiments/tree"]
after = ["per-host"]
gather = ["experiments/tree", "experiments/tree.csv"]
collected = "experiments/gathered"

[measures.m]
languages = ["tlsf"]
corpora = ["subject"]
phase = "across"
script = "echo_args.py"
"""
    write_declaration(ana_root, "ana", ANALYSIS_DECL)
    loaded = C.load_campaign("ana", ana_root, known=None)
    host_ph, cross_ph = loaded["phases"][1], loaded["phases"][2]
    check((host_ph["scope"], host_ph["after_index"], cross_ph["after_index"],
           cross_ph["gather"], cross_ph["collected"]),
          ("host", 0, 1, ["experiments/tree", "experiments/tree.csv"],
           "experiments/gathered"),
          "analysis phases parse: scope, dependencies and the gather")
    check(C.phase_args(host_ph, [], "h1"),
          ["experiments/out-h1", "--jobs", "2"],
          "an analysis phase's arguments take {host}")
    check(C.phase_launcher(host_ph),
          f"{C.ANALYSIS_PYTHON} scripts/echo_args.py",
          "and its launcher is its declared script")
    check(C.measure_problems(loaded), [],
          "a measure naming an analysis phase has its producer")
    for body, expect_in, why in (
        ('scope = "host", script = "scripts/echo_args.py"', "needs after",
         "no dependencies declared"),
        ('scope = "host", script = "scripts/echo_args.py", after = ["later"]',
         "which no earlier phase is", "a dependency on no earlier phase"),
        ('scope = "both", script = "scripts/echo_args.py", after = []',
         "needs scope", "an unknown scope"),
        ('scope = "host", script = "scripts/none.py", after = []',
         "no script", "a script the checkout lacks"),
        ('scope = "host", script = "tools/x.py", after = []',
         "scripts/*.py", "a script outside scripts/"),
        ('scope = "host", script = "scripts/echo_args.py", after = [], '
         'gather = ["experiments/t"], collected = "experiments/c"',
         "cross phase's", "a host phase that gathers"),
        ('scope = "cross", script = "scripts/echo_args.py", after = [], '
         'gather = ["experiments/t"]', "collected must be",
         "a gather with nowhere to land"),
        ('scope = "cross", script = "scripts/echo_args.py", after = [], '
         'gather = ["../t"], collected = "experiments/c"', "without '..'",
         "a gather outside the checkout"),
        ('scope = "host", script = "scripts/echo_args.py", after = [], '
         'profile = "x"', "unknown key(s) profile", "another kind's key"),
        ('scope = "host", script = "scripts/echo_args.py", after = [], '
         'args = ["{seed}"]', "only {host}", "a placeholder other than {host}"),
    ):
        got = declaration_error(ana_root, "anabad", f"""
name = "anabad"
branch = "b"
phases = [ {{ kind = "analysis", name = "a", {body} }} ]
""")
        check_true(expect_in in got, f"{why} must be refused ({got!r})")
    got = declaration_error(ana_root, "anabad", ANALYSIS_DECL.replace(
        'name = "ana"', 'name = "anabad"').replace(
        'script = "echo_args.py"', 'script = "other.py"'))
    check_true("runs scripts/echo_args.py" in got,
               f"a measure whose script is not its phase's is refused ({got!r})")

    def ana_entry(**kw):
        entry = {"campaign": "ana", "host": "h1", "hosts": ["h1", "h2"],
                 "file": "001-ana.toml", "path": ana_root / "001-ana.toml",
                 "phase": 1, "state": "queued", "attempts": 0,
                 "max_attempts": 3, "last_error": "", "log": [],
                 "commit": "c"}
        entry.update(kw)
        return entry

    def ana_tick(entry, index, dry_run=False):
        buffer = io.StringIO()
        with contextlib.redirect_stdout(buffer):
            code = C.tick_unseeded_phase(
                entry, loaded, loaded["phases"][index], index, ana_root,
                argparse.Namespace(dry_run=dry_run))
        return code, buffer.getvalue()

    calls = ana_root / "calls.txt"
    # A host phase runs on every entry, a reassigned one too, over its trees.
    entry = ana_entry(host="h2", reassigned_from="h1", hosts=["h2"])
    code, printed = ana_tick(entry, 1)
    check((code, entry["phase"], entry["state"]), (0, 2, "queued"),
          f"a host phase runs on a reassigned entry and advances: {printed}")
    check(calls.read_text().splitlines(),
          [f"experiments/out-h2 --jobs 2|{ana_root / 'tools/bin'}"],
          "with {host} expanded and its path first on PATH")
    calls.unlink()
    os.environ["ECHO_EXIT"] = "3"
    entry = ana_entry()
    code, _ = ana_tick(entry, 1)
    check((code, entry["phase"], entry["attempts"]), (1, 1, 1),
          "a script that exits non-zero spends an attempt")
    del os.environ["ECHO_EXIT"]
    calls.unlink()

    # A cross phase runs once, on the first host enqueued.
    entry = ana_entry(host="h2", phase=2)
    code, _ = ana_tick(entry, 2)
    check((code, entry["state"], "runs once, on h1" in entry["log"][-1]),
          (0, "done", True), "a cross phase is skipped on any other host")
    entry = ana_entry(phase=2, reassigned_from="h2", hosts=["h1"])
    ana_tick(entry, 2)
    check(entry["state"], "done", "and on a reassigned entry")

    # On the first host it waits for the others to pass `after`, then
    # gathers their trees and runs over every copy.
    asked = []
    C.source_readiness = lambda e, needed, source, **kw: (
        asked.append((needed, source)) or ("waiting", f"{source} busy"))
    entry = ana_entry(phase=2)
    code, printed = ana_tick(entry, 2)
    check((code, entry["phase"], entry["last_error"], asked),
          (0, 2, "waiting: h2 busy", [(2, "h2")]),
          "a cross phase waits, spending no attempt, until h2 passes its "
          "dependencies")
    other = ana_root / "h2-checkout"
    (other / "experiments" / "tree").mkdir(parents=True)
    (other / "experiments" / "tree" / "run.txt").write_text("h2's run\n")
    (other / "experiments" / "tree.csv").write_text("seed\n1\n")
    (ana_root / "experiments" / "tree").mkdir(parents=True)
    C.source_readiness = lambda e, needed, source, **kw: ("ready", "")
    C.source_root = lambda host: str(ana_root / f"{host}-checkout")
    code, printed = ana_tick(entry, 2, dry_run=True)
    check_true(code == 0 and "would gather" in printed
               and not calls.exists(), f"a dry run runs nothing: {printed}")
    code, printed = ana_tick(entry, 2)
    check((code, entry["state"]), (0, "done"),
          f"then gathers and runs: {printed}")
    check((ana_root / "experiments/gathered/h2/experiments/tree/run.txt")
          .read_text(), "h2's run\n", "h2's tree lands under collected/h2/")
    check((ana_root / "experiments/gathered/h2/experiments/tree.csv")
          .read_text(), "seed\n1\n",
          "and a gathered file, such as the harness CSV beside a tree, too")
    check(calls.read_text().split("|")[0],
          "experiments/tree experiments/gathered/h2/experiments/tree",
          "and a glob argument names every gathered copy")

    # An `@` argument passes its matches as a list file, not on the command
    # line, to a script whose parser reads one.
    (ana_root / "scripts" / "list_args.py").write_text(
        "import argparse\n"
        "ap = argparse.ArgumentParser(fromfile_prefix_chars=\"@\")\n"
        "ap.add_argument('runs', nargs='+')\n"
        "with open('listed.txt', 'w') as h:\n"
        "    h.write(' '.join(ap.parse_args().runs))\n")
    LIST_DECL = """
name = "anlist"
branch = "b"
seeds = "0"

[[phases]]
name = "runs"
profile = "journal-pilot-subject"

[[phases]]
kind = "analysis"
name = "score"
scope = "host"
script = "scripts/@SCRIPT@"
args = ["@experiments/runs/sweep_*", "experiments/runs/other"]
after = ["runs"]
"""
    got = declaration_error(ana_root, "anlist",
                            LIST_DECL.replace("@SCRIPT@", "echo_args.py"))
    check_true("does not read one" in got,
               f"an `@` argument to a script that reads no list file is "
               f"refused ({got!r})")
    write_declaration(ana_root, "anlist",
                      LIST_DECL.replace("@SCRIPT@", "list_args.py"))
    listed = C.load_campaign("anlist", ana_root, known=None)
    for k in range(3):
        (ana_root / "experiments" / "runs" / f"sweep_{k}").mkdir(parents=True)
    got = C.analysis_args(listed["phases"][1], "h1", ana_root)
    listing = C.analysis_list_path(listed["phases"][1], 0)
    check((got, (ana_root / listing).read_text()),
          ([f"@{listing}", "experiments/runs/other"],
           "".join(f"experiments/runs/sweep_{k}\n" for k in range(3))),
          "an `@` argument becomes a list file of its sorted matches")
    entry = ana_entry(campaign="anlist", phase=1, hosts=["h1"])
    code = C.tick_unseeded_phase(entry, listed, listed["phases"][1], 1,
                                 ana_root, argparse.Namespace(dry_run=False))
    check(((ana_root / "listed.txt").read_text(), code),
          (" ".join(f"experiments/runs/sweep_{k}" for k in range(3))
           + " experiments/runs/other", 0),
          "which the script reads back as the same arguments")

    # The cross host is the first by name, whatever order --host gave.
    entry = ana_entry(host="h1", hosts=["h2", "h1"], phase=2)
    check(C.cross_host(entry), "h1", "the cross host is the first by name")
    entry = ana_entry(host="h2", hosts=["h2", "h1"], phase=2)
    code, _ = ana_tick(entry, 2)
    check((code, entry["state"], "runs once, on h1" in entry["log"][-1]),
          (0, "done", True),
          "and a host enqueued first but later by name skips the cross phase")

    # A host whose entry a reassignment cancelled is never waited on: the
    # cross phase fails, saying why.
    C.source_readiness = REAL_ANALYSIS["source_readiness"]
    C.source_path = lambda host: str(ana_root / f"{host}-checkout")
    C.run_shell = lambda host, script, timeout=C.SSH_TIMEOUT_S: \
        REAL_ANALYSIS["run_shell"](C.LOCAL, script, timeout)
    peer_queue = ana_root / "h2-checkout" / C.QUEUE_DIR
    peer_queue.mkdir(parents=True)
    C.write_entry(peer_queue / "004-ana.toml",
                  dict(ana_entry(host="h2", file="004-ana.toml",
                                 path=peer_queue / "004-ana.toml"),
                       state="cancelled"))
    if calls.exists():
        calls.unlink()
    entry = ana_entry(phase=2, max_attempts=1)
    code, printed = ana_tick(entry, 2)
    check((code, entry["state"], calls.exists()), (1, "failed", False),
          f"a cross phase whose peer has only a cancelled entry fails, and "
          f"runs nothing: {printed}")
    check_true("h2 has no live entry for ana" in entry["last_error"]
               and "004-ana.toml cancelled" in entry["last_error"],
               f"naming the cancelled entry: {entry['last_error']!r}")
    (peer_queue / "004-ana.toml").unlink()
    entry = ana_entry(phase=2, max_attempts=1)
    ana_tick(entry, 2)
    check_true(entry["state"] == "failed"
               and "h2 has no live entry" in entry["last_error"],
               f"as does one whose peer has no entry at all: "
               f"{entry['last_error']!r}")
finally:
    C.source_readiness = REAL_ANALYSIS["source_readiness"]
    C.source_root = REAL_ANALYSIS["source_root"]
    C.source_path = REAL_ANALYSIS["source_path"]
    C.run_shell = REAL_ANALYSIS["run_shell"]
    shutil.rmtree(ana_root, ignore_errors=True)

# ── spread analysis phases ───────────────────────────────────────────────────
#
# The other hosts are local trees, <host>-checkout: rsync reaches them through
# source_root, the marker script through run_shell and source_path.

sp_root = Path(tempfile.mkdtemp(prefix="campaign-spread-"))
try:
    for where in (sp_root, sp_root / "h2-checkout", sp_root / "h3-checkout"):
        (where / "scripts").mkdir(parents=True)
        (where / "scripts" / "echo_args.py").write_text(
            "import os, sys\n"
            "with open('calls.txt', 'a') as h:\n"
            "    h.write(' '.join(sys.argv[1:]) + '\\n')\n"
            "sys.exit(int(os.environ.get('ECHO_EXIT', '0')))\n")
    SPREAD_DECL = """
name = "sp"
branch = "b"
seeds = "0-1"

[[phases]]
name = "runs"
profile = "journal-pilot-subject"

[[phases]]
kind = "analysis"
name = "fp"
scope = "spread"
script = "scripts/echo_args.py"
args = ["experiments/members", "experiments/out/{host}/fp", "--share",
        "{share}"]
after = ["runs"]
push = ["experiments/members"]
returns = ["experiments/out/{host}/fp"]
"""
    write_declaration(sp_root, "sp", SPREAD_DECL)
    spread = C.load_campaign("sp", sp_root, known=None)
    sp_ph = spread["phases"][1]
    check((sp_ph["scope"], sp_ph["push"], sp_ph["returns"]),
          ("spread", ["experiments/members"], ["experiments/out/{host}/fp"]),
          "a spread phase parses with its push and returns")
    check(C.phase_args(sp_ph, [], "h2"),
          ["experiments/members", "experiments/out/h2/fp", "--share",
           "{share}"],
          "phase_args, which has no entry, leaves {share} as written")
    check([C.spread_share({"host": h, "hosts": ["h3", "h1", "h2"]})
           for h in ("h1", "h2", "h3")] + [C.spread_share({"host": "h1"})],
          ["0/3", "1/3", "2/3", "0/1"],
          "{share} is the host's place among the hosts by name, of their "
          "count")
    for body, expect_in, why in (
        ('scope = "host", script = "scripts/echo_args.py", after = [], '
         'push = ["experiments/m"]', "spread phase's",
         "push on a host phase"),
        ('scope = "cross", script = "scripts/echo_args.py", after = [], '
         'returns = ["experiments/r"]', "spread phase's",
         "returns on a cross phase"),
        ('scope = "host", script = "scripts/echo_args.py", after = [], '
         'args = ["{share}"]', "a spread phase's", "{share} on a host phase"),
        ('scope = "spread", script = "scripts/echo_args.py", after = [], '
         'push = ["experiments/{host}"]', "takes no {host}",
         "a push path naming a host"),
        ('scope = "spread", script = "scripts/echo_args.py", after = [], '
         'push = ["build"]', "under experiments/", "a push outside "
         "experiments/"),
        ('scope = "spread", script = "scripts/echo_args.py", after = [], '
         'gather = ["experiments/t"], collected = "experiments/c"',
         "cross phase's", "a spread phase that gathers"),
        ('scope = "spread", script = "scripts/echo_args.py", after = [], '
         'args = ["{seed}"]', "only {host} and {share}",
         "a placeholder a spread phase does not have"),
    ):
        got = declaration_error(sp_root, "spbad", f"""
name = "spbad"
branch = "b"
phases = [ {{ kind = "analysis", name = "a", {body} }} ]
""")
        check_true(expect_in in got, f"{why} must be refused ({got!r})")

    def sp_entry(**kw):
        entry = {"campaign": "sp", "host": "h1", "hosts": ["h1", "h2", "h3"],
                 "file": "001-sp.toml", "path": sp_root / "001-sp.toml",
                 "phase": 1, "state": "queued", "attempts": 0,
                 "max_attempts": 3, "last_error": "", "log": [],
                 "commit": "c0ffee"}
        entry.update(kw)
        return entry

    def sp_tick(entry, root=sp_root, dry_run=False):
        buffer = io.StringIO()
        with contextlib.redirect_stdout(buffer):
            code = C.tick_unseeded_phase(entry, spread, sp_ph, 1, root,
                                         argparse.Namespace(dry_run=dry_run))
        return code, buffer.getvalue()

    C.source_root = lambda host: str(sp_root / f"{host}-checkout")
    C.source_path = lambda host: str(sp_root / f"{host}-checkout")
    C.run_shell = lambda host, script, timeout=C.SSH_TIMEOUT_S: \
        REAL_ANALYSIS["run_shell"](C.LOCAL, script, timeout)
    h2 = sp_root / "h2-checkout"
    marker = C.spread_marker(sp_ph, sp_entry())
    check(marker, f"{C.QUEUE_DIR}/spread/sp.fp.c0ffee",
          "the marker names the campaign, the phase and the commit")

    # Another host waits, spending no attempt, for the cross host's push.
    entry = sp_entry(host="h2", path=h2 / "001-sp.toml")
    code, printed = sp_tick(entry, h2, dry_run=True)
    check_true(code == 0 and "not ready: waiting for h1" in printed
               and "share 1/3" in printed,
               f"a dry run on another host says it waits: {printed}")
    code, printed = sp_tick(entry, h2)
    check((code, entry["phase"], entry["attempts"], entry["state"],
           (h2 / "calls.txt").exists()), (0, 1, 0, "queued", False),
          f"another host waits for the push and runs nothing: {printed}")
    check_true(entry["last_error"].startswith("waiting: h1 has not pushed"),
               f"saying why: {entry['last_error']!r}")

    # The cross host pushes, marks, runs its share and waits for the others.
    (sp_root / "experiments" / "members").mkdir(parents=True)
    (sp_root / "experiments" / "members" / "s.jsonl.gz").write_text("pool\n")
    (h2 / "experiments" / "members").mkdir(parents=True)
    (h2 / "experiments" / "members" / "stale.jsonl.gz").write_text("old\n")
    asked = []
    C.source_readiness = lambda e, needed, source, **kw: (
        asked.append((needed, source, kw.get("absent")))
        or ("waiting", f"{source} busy"))
    entry = sp_entry()
    code, printed = sp_tick(entry, dry_run=True)
    check_true(code == 0 and all(w in printed for w in (
        "would push", "would mark: h2:", "would mark: h3:",
        "would run", "--share 0/3", "would return", "not ready: h2 busy"))
               and not (sp_root / "calls.txt").exists()
               and not (h2 / marker).exists(),
               f"a dry run on the cross host says what it would push, run "
               f"and return, and does none of it: {printed}")
    asked.clear()
    code, printed = sp_tick(entry)
    check((code, entry["phase"], entry["state"], entry["attempts"],
           entry.get("spread_pushed"), entry.get("spread_ran")),
          (0, 1, "queued", 0, 1, 1),
          f"the cross host pushes and runs, then waits: {printed}")
    check(((h2 / "experiments/members/s.jsonl.gz").read_text(),
           (h2 / "experiments/members/stale.jsonl.gz").exists(),
           (sp_root / "h3-checkout/experiments/members/s.jsonl.gz").is_file(),
           (h2 / marker).is_file(),
           (sp_root / "h3-checkout" / marker).is_file()),
          ("pool\n", False, True, True, True),
          "every other host gets an exact copy of the push and its marker")
    check((sp_root / "calls.txt").read_text(),
          "experiments/members experiments/out/h1/fp --share 0/3\n",
          "the cross host runs share 0")
    check(asked, [(2, "h2", "error"), (2, "h3", "error")],
          "and waits for each other host to pass this phase, a missing "
          "entry being an error")
    (h2 / "experiments/members/s.jsonl.gz").unlink()
    code, printed = sp_tick(entry)
    check(((sp_root / "calls.txt").read_text().count("\n"),
           (h2 / "experiments/members/s.jsonl.gz").exists(), entry["phase"]),
          (1, False, 1),
          f"a later tick neither pushes nor runs again while it waits: "
          f"{printed}")
    (h2 / "experiments/members/s.jsonl.gz").write_text("pool\n")

    # With the marker in place, another host runs its share and finishes.
    other = sp_entry(host="h2", path=h2 / "001-sp.toml")
    code, printed = sp_tick(other, h2)
    check((code, other["state"], (h2 / "calls.txt").read_text()),
          (0, "done", "experiments/members experiments/out/h2/fp "
                      "--share 1/3\n"),
          f"another host runs its share once the marker is there: {printed}")
    os.environ["ECHO_EXIT"] = "4"
    other = sp_entry(host="h3", path=sp_root / "h3-checkout" / "001-sp.toml")
    code, _ = sp_tick(other, sp_root / "h3-checkout")
    check((code, other["phase"], other["attempts"]), (1, 1, 1),
          "a share that exits non-zero spends an attempt")
    del os.environ["ECHO_EXIT"]

    # Once every other host has passed the phase, the cross host returns
    # their outputs and finishes.
    for h in ("h2", "h3"):
        out = sp_root / f"{h}-checkout" / "experiments/out" / h / "fp" / "s"
        out.mkdir(parents=True)
        (out / "fp.tsv").write_text(f"{h}\n")
    C.source_readiness = lambda e, needed, source, **kw: ("ready", "")
    code, printed = sp_tick(entry)
    check((code, entry["state"], entry["phase"]), (0, "done", 2),
          f"the cross host returns the others' outputs and finishes: "
          f"{printed}")
    check([(sp_root / f"experiments/out/{h}/fp/s/fp.tsv").read_text()
           for h in ("h2", "h3")], ["h2\n", "h3\n"],
          "each other host's returns land at the same path, {host} its own")
    check((sp_root / "calls.txt").read_text().count("\n"), 1,
          "without running its share again")

    # One host: share 0/1, no push, no wait, no return.
    C.source_root = C.source_readiness = lambda *a, **kw: fail(
        "a single-host spread phase reached another host")
    (sp_root / "calls.txt").unlink()
    entry = sp_entry(hosts=["h1"])
    code, printed = sp_tick(entry)
    check((code, entry["state"], (sp_root / "calls.txt").read_text()),
          (0, "done", "experiments/members experiments/out/h1/fp "
                      "--share 0/1\n"),
          f"an entry enqueued on one host runs every share at once: "
          f"{printed}")

    # A reassigned entry skips the phase, as it skips a cross phase.
    entry = sp_entry(host="h4", hosts=["h4"], reassigned_from="h2")
    code, _ = sp_tick(entry)
    check((code, entry["state"], "reassigned" in entry["log"][-1]),
          (0, "done", True), "a reassigned entry skips a spread phase")
finally:
    C.source_readiness = REAL_ANALYSIS["source_readiness"]
    C.source_root = REAL_ANALYSIS["source_root"]
    C.source_path = REAL_ANALYSIS["source_path"]
    C.run_shell = REAL_ANALYSIS["run_shell"]
    shutil.rmtree(sp_root, ignore_errors=True)

check(C.parse_seed_range("0-9,20", "x"), list(range(10)) + [20],
      "a comma-separated range")
check(C.format_seed_range([0, 1, 2, 5, 9, 10]), "0-2,5,9-10",
      "and the inverse collapses runs")
check(C.format_seed_range(C.parse_seed_range("100-199", "x")), "100-199",
      "a range survives the round trip a queue entry puts it through")

phase = {"name": "p", "profile": "journal-pilot-subject", "jobs": 4, "sweeps": ["R"],
         "specs": None}
check(C.phase_args(phase, [0, 1, 2]),
      ["--profile", "journal-pilot-subject", "--jobs", "4", "--sweeps", "R",
       "--seeds", "0", "1", "2"],
      "a phase becomes runner arguments, seeds last")
check_true(C.phase_command(phase, [0, 1]).startswith(C.RUNNER_CMD + " "),
           "and a run phase's command is the runner's")

check(C.phase_launcher({"profile": "journal-pilot-subject"}), C.RUNNER_CMD,
      "a phase record with no kind at all launches the runner")

# The freeze reaches every phase. Freezing the host's seeds alone would leave
# a phase with fewer seeds free to move under rows already written against
# the split it was enqueued with.
frozen_campaign = {
    "name": "frozen",
    "phases": [
        {"name": "wide", "profile": "journal-pilot-subject", "jobs": 4, "sweeps": None,
         "specs": None, "hosts": None, "seeds": list(range(35))},
        {"name": "narrow", "profile": "journal-pilot-subject", "jobs": 1, "sweeps": None,
         "specs": None, "hosts": None, "seeds": list(range(13))},
        {"name": "elsewhere", "profile": "journal-pilot-subject", "jobs": 1, "sweeps": None,
         "specs": None, "hosts": None, "seeds": list(range(13, 25))},
    ],
    "branch": "feat/x",
    "build": "make",
}
entry = C.new_entry(frozen_campaign, "av2", 3, "c" * 40,
                    C.plan_split(frozen_campaign, ["av2", "av3"],
                                 {"av2": list(range(13)),
                                  "av3": list(range(13, 35))}))
check(entry["seeds"], "0-12", "the entry freezes its host's seeds")
check(entry["phase_seeds"], ["0-12", "0-12", ""],
      "and each phase's own share beside them")
check((entry["commit"], entry["build"]), ("c" * 40, "make"),
      "and the commit and build command a tick stages with, which it cannot "
      "read off a branch it is not standing on")

# The build command reaches the host as a TOML string in the entry, and the
# ones that need `sh -c` carry both quote kinds plus `&&`. weakening-arbiter's
# is the shape in use, and a build that half survives the trip stages a host
# with no configs on it.
compound = ("sh -c 'cmake --build build-release && python3 "
            "scripts/gen_configs.py --sweeps O --weakening off'")
check(C.parse_toml(C.dump_toml({"build": compound}))["build"], compound,
      "a compound build command round-trips through the entry unchanged")

check(C.entry_phase_seeds(entry, 1), "0-12",
      "a tick reads the phase's frozen range")
check(C.entry_phase_seeds(entry, 2), "",
      "and an empty one means the phase is skipped on this host")
check(C.entry_phase_seeds({"seeds": "0-9"}, 3), "0-9",
      "an entry with no phase_seeds runs every phase on its seeds")


# ── stage: the refusals ───────────────────────────────────────────────────────

PROBE = """##GIT
feat/journal-subject
b093374f0a0d8e83d0a9fe3412e6935bffc5b078
##DIRTY
 M src/main.cpp
##PS
zsh -zsh
peredur /home/benandrew/projects/counter/build-release/peredur --input x
##BIN
commit=b093374f0a0d8e83d0a9fe3412e6935bffc5b078
commit_short=b093374
dirty=0
##QUEUE
##QFILE experiments/queue/001-journal-subject.toml
campaign = "journal-subject"
state = "queued"
##ENDQFILE
##END
"""
probe = C.parse_stage_probe(PROBE)
check(probe.branch, "feat/journal-subject", "the probe reads the branch")
check(probe.head[:7], "b093374", "and the full head")
check(probe.dirty, ["M src/main.cpp"], "and the modified files by name")
check([p["comm"] for p in probe.processes], ["peredur"],
      "and the live engine, keyed on comm as everywhere else")
check(probe.binary["commit_short"], "b093374", "and the binary's commit")
check(probe.queue[0]["campaign"], "journal-subject",
      "and the host's queue, in the one round trip")

check(C.parse_stage_probe("##ERR not a directory: /nope").error,
      "not a directory: /nope", "a missing checkout reports rather than raises")
check_true(C.parse_stage_probe("##GIT\nmain\nabc").error,
           "a probe that never reached ##END is not a clean reading")

# A shell that prints nothing and exits zero returns no error either. Every
# field still has to read as absent rather than be missing, because the callers
# read them after the error guard and a KeyError mid-stage is the worst place
# for one.
empty_probe = C.parse_stage_probe("")
check_true(empty_probe.error, "an empty answer is an error, not a clean probe")
check((empty_probe.branch, empty_probe.binary, empty_probe.queue),
      ("?", {}, []), "and every field still answers")

# Each refusal is a way to destroy work that cannot be recovered from this
# side. The hosts sit on someone else's branch with a live run on one of them,
# so every one of these fires on the machines as they are.
def host_probe(**kwargs) -> C.HostProbe:
    base = {"branch": "feat/x", "head": "a" * 40,
            "binary": {"commit": "a" * 40, "commit_short": "aaaaaaa",
                       "dirty": "0"}}
    base.update(kwargs)
    return C.HostProbe(**base)


clean = host_probe()
check(C.stage_refusals(clean, "feat/x"), [],
      "a clean, idle host on the right branch is staged without a fight")
check([k for k, _ in C.stage_refusals(host_probe(dirty=[" M x.cpp"]),
                                      "feat/x")],
      ["dirty"], "a dirty checkout is refused")
check([k for k, _ in C.stage_refusals(
    host_probe(processes=[{"comm": "peredur", "profile": None}]), "feat/x")],
    ["busy"], "a live run is refused")
check([k for k, _ in C.stage_refusals(clean, "feat/other")],
      ["branch"], "a host on another branch is refused")
check(len(C.stage_refusals(host_probe(dirty=[" M x"], processes=[
    {"comm": "peredur", "profile": None}]), "feat/other")), 3,
    "and all three are reported at once, not one per attempt")

apply_forced = C.stage_apply_script("/r", "feat/x", "s" * 40, "make",
                                    "gen --out x", ["experiments/configs"],
                                    True)
apply_plain = C.stage_apply_script("/r", "feat/x", "s" * 40, "make", None,
                                   ["experiments/configs"], False)
check_true("checkout -f" in apply_forced,
           "--force discards tracked modifications")
check_true("checkout -f" not in apply_plain,
           "and nothing else does")
check_true("git clean" not in apply_forced,
           "no git clean, ever: a host's untracked files are its results")
check_true("rev-list --count" in apply_plain,
           "an unforced stage refuses a checkout ahead of the pushed commit")
check_true('if [ "1" = "0" ]' in apply_forced,
           "and a forced one leaves that guard unreachable")
check_true(" -- -B " not in apply_plain,
           "`git checkout -- -B x` would read -B as a path name")
check_true("| tail" not in apply_forced.split("@")[0] + apply_forced,
           "a build piped into tail reports tail's exit status, so a failed "
           "build would read as a staged host")

# The configs step: the declared command reaches the script, runs after the
# build and before the version read, and the check runs either way.
check_true("( gen --out x )" in apply_forced,
           "the declared configs command reaches the apply script, in a "
           "subshell so `! a && b` cannot bind the negation to half a chain")
check_true("gen --out x" not in apply_plain,
           "and a campaign declaring none gets no command")
positions = [apply_forced.index(s)
             for s in ("make", "gen --out x", "--version")]
check(positions, sorted(positions),
      "configs run after the build and before the binary is asked its commit, "
      "so a generator failure reports as itself")
check_true("##CONFIGS" in apply_forced and "##CONFIGS" in apply_plain,
           "and the step has its own marker section on both paths")
for script, why in ((apply_forced, "with a command"),
                    (apply_plain, "and without one")):
    check_true("no config files under" in script,
               f"the configs check runs {why}: a declaration written before "
               f"the key existed is exactly the case that broke")
    check_true("find \"$cfgdir\" -name '*.toml' -print -quit" in script,
               "the check is a find, stopping at the first hit")
    check_true("for cfgdir in experiments/configs" in script,
               "over the profile's own configs directory, named as a path the "
               "host can resolve under its own checkout")
    # zsh's default NOMATCH aborts the whole script where a pattern matches
    # nothing -- which is precisely the state being tested for -- and every
    # section below it then vanishes with no error anybody reads.
    check_true("-name '*.toml'" in script,
               "the glob is quoted, so zsh cannot expand it and abort")
    for line in script.splitlines():
        stripped = line.strip()
        if "*.toml" in stripped:
            check_true("'*.toml'" in stripped or '"*.toml"' in stripped,
                       f"every *.toml is quoted, not just the first: {line!r}")
check_true(C.configs_block(None, ["a b", "c"]).count("'a b'") == 1,
           "a configs directory with a space in it survives the substitution")

# And functionally, under the shell that would break it. ssh hands the script
# to the lab login shell, which is zsh, and zsh's default NOMATCH never lets an
# unquoted `*.toml` mean what it means in sh: with nothing matching it the find
# is skipped outright and the check reads as a missing configs directory, and
# with a stray .toml in the working directory it expands to that name and the
# find searches for the wrong one. Both readings are the same wrong answer.
if shutil.which("zsh"):
    nomatch_root = Path(tempfile.mkdtemp(prefix="campaign-nomatch-"))
    try:
        block = C.configs_block(None, ["cfg"]).replace("@M@", C.MARK)
        script = block + 'echo "##END"\n'
        for made, want_end, why in (
                ([], False, "an absent directory stops at the error"),
                (["cfg/notes.txt"], False, "and so does one with no .toml"),
                (["cfg/a/b.toml"], True, "a .toml anywhere under it passes")):
            shutil.rmtree(nomatch_root / "cfg", ignore_errors=True)
            for rel in made:
                (nomatch_root / rel).parent.mkdir(parents=True, exist_ok=True)
                (nomatch_root / rel).write_text("x\n")
            proc = subprocess.run(["zsh", "-c", script], cwd=nomatch_root,
                                  capture_output=True, text=True)
            check_true(("##END" in proc.stdout) is want_end,
                       f"under zsh, {why}: {proc.stdout!r} {proc.stderr!r}")
            if not want_end:
                check_true("no config files under" in proc.stdout
                           and proc.returncode == 10,
                           f"with the check's own message and status, not a "
                           f"shell abort: {proc.stdout!r} {proc.stderr!r}")

        # The quoting is load-bearing, and zsh says so: the same block with the
        # pattern unquoted refuses a directory that does hold configs, because
        # the stray .toml beside it is what the pattern expanded to.
        (nomatch_root / "stray.toml").write_text("x\n")
        broken = script.replace("-name '*.toml'", "-name *.toml")
        check_true(broken != script, "the unquoted variant differs")
        for variant, want_end, why in ((script, True, "quoted"),
                                       (broken, False, "unquoted")):
            proc = subprocess.run(["zsh", "-c", variant], cwd=nomatch_root,
                                  capture_output=True, text=True)
            check_true(("##END" in proc.stdout) is want_end,
                       f"the {why} pattern reads the directory "
                       f"{'right' if want_end else 'wrong'} under zsh: "
                       f"{proc.stdout!r} {proc.stderr!r}")
    finally:
        shutil.rmtree(nomatch_root, ignore_errors=True)


# ── stage, end to end against a throwaway checkout ────────────────────────────

def git(root: Path, *args: str) -> str:
    """git against a fixture, with the ambient config that could break it off.

    Identity and signing are pinned rather than inherited: a machine whose
    global config sets `commit.gpgsign` cannot commit here without a key, and
    the fixture's whole purpose is to behave the same on every box.
    """
    proc = subprocess.run(
        ["git", "-C", str(root), "-c", "user.email=t@t", "-c", "user.name=t",
         "-c", "commit.gpgsign=false", "-c", "gpg.format=openpgp", *args],
        capture_output=True, text=True)
    if proc.returncode != 0:
        # Fatal, unlike an assertion: the fixture is unusable from here on.
        fail(f"git {' '.join(args)}: {proc.stderr.strip()}")
        raise SystemExit(1)
    return proc.stdout.strip()


def make_repo(root: Path, name: str, declaration: str, branch: str) -> None:
    """A checkout carrying one campaign declaration, on `branch`.

    With an origin to push to, because that is the route by which the branch
    (and the declaration on it) reaches a host: stage pushes here, the host
    fetches from here.
    """
    root.mkdir(parents=True, exist_ok=True)
    git(root, "init", "-q", ".")
    origin = root.with_name(root.name + "-origin.git")
    subprocess.run(["git", "init", "-q", "--bare", str(origin)], check=True)
    git(root, "remote", "add", "origin", str(origin))
    # Generated configs are untracked on a real host, and have to be untracked
    # here too: tracked, a `git add -A` on one branch would take them away
    # again on the next checkout, which is a state no lab machine is ever in.
    (root / ".gitignore").write_text("experiments/configs*/\n")
    write_declaration(root, name, declaration)
    git(root, "add", "-A")
    # --no-verify: a globally configured core.hooksPath would otherwise run
    # this repo's own pre-commit inside a fixture that is not this repo.
    git(root, "commit", "-q", "--no-verify", "-m", "init")
    git(root, "checkout", "-q", "-b", branch)
    git(root, "checkout", "-q", "-")
    # Both branches pushed, which is how a host's checkout comes to be on one:
    # it fetched it. A tick refuses to move off a HEAD no remote branch
    # contains, so a fixture that never pushed would refuse for a reason no
    # lab machine is ever in.
    git(root, "push", "-q", "origin", "--all")


def local_only(host: str, script: str, timeout: int = C.SSH_TIMEOUT_S):
    """Every host is this machine. No ssh, no lab machine, no launch."""
    return REAL_RUN_SHELL(C.LOCAL, script, timeout)


REAL_RUN_SHELL = C.run_shell
REAL_PROBE_PROCESSES = C.probe_processes

# The probe's `ps` is host-wide by design, and stage refuses on any live run
# whether or not it belongs to the checkout being staged, which is the reading
# a shared lab machine needs. A fixture pointed at a local checkout therefore
# inherits this machine's own PEREDUR and ltlsynt processes and refuses for
# reasons that have nothing to do with the fixture: the suite passed on an idle
# box and failed on a busy one. The list is supplied here instead, and both
# directions are asserted below, which makes ambient state a tested input.
FIXTURE_PROCESSES: list = []

FIXTURE_DECL = """
name = "fixture"
branch = "feat/fixture"
build = "true"
seeds = "0-3"
phases = [ { profile = "journal-subject", jobs = 2 } ]
"""

# Stands in for build-release/peredur, reporting the commit the checkout is
# standing on. Untracked, exactly as the real binary is, so it survives the
# checkout the stage script performs.
FAKE_BINARY = """#!/bin/sh
echo "commit=$(git rev-parse HEAD)"
echo "commit_short=$(git rev-parse --short HEAD)"
echo "dirty=0"
"""

stage_root = Path(tempfile.mkdtemp(prefix="campaign-stage-"))
try:
    repo = stage_root / "checkout"
    make_repo(repo, "fixture", FIXTURE_DECL, "feat/fixture")
    C.REPO_ROOT = repo
    C.run_shell = local_only
    C.source_path = lambda host: str(repo)
    C.probe_processes = lambda _lines: FIXTURE_PROCESSES

    def stage_args(**kwargs) -> argparse.Namespace:
        base = {"campaign": "fixture", "host": ["av2"], "force": False,
                "dry_run": True, "build_timeout": 60}
        base.update(kwargs)
        return argparse.Namespace(**base)

    # The checkout is on master/main, not on the campaign's branch, which is
    # the position both lab machines are in right now.
    buffer = io.StringIO()
    with contextlib.redirect_stdout(buffer):
        code = C.cmd_stage(stage_args())
    check(code, 1, "a host on another branch is not staged")
    check_true("REFUSED" in buffer.getvalue(), "and says so")
    check_true("--force" in buffer.getvalue(), "and names the way past it")

    git(repo, "checkout", "-q", "feat/fixture")
    buffer = io.StringIO()
    with contextlib.redirect_stdout(buffer):
        code = C.cmd_stage(stage_args())
    check(code, 0, "an idle host on the right branch stages")
    check_true("would stage" in buffer.getvalue(), "dry run, so nothing ran")

    # The other direction, from the same fixture: a run in flight refuses,
    # whether or not it belongs to this checkout. Resetting a shared machine
    # under somebody's run is what the refusal exists to prevent.
    FIXTURE_PROCESSES = [{"comm": "peredur", "profile": None}]
    buffer = io.StringIO()
    with contextlib.redirect_stdout(buffer):
        code = C.cmd_stage(stage_args())
    check(code, 1, "a host with a live PEREDUR is not staged")
    check_true("busy" in buffer.getvalue(), "and busy is the reason given")
    FIXTURE_PROCESSES = []

    (repo / "experiments" / "fixture" / "campaign.toml").write_text(
        FIXTURE_DECL + "\n# touched\n")
    buffer = io.StringIO()
    with contextlib.redirect_stdout(buffer):
        code = C.cmd_stage(stage_args())
    check(code, 1, "a dirty host is not staged even on the right branch")
    check_true("campaign.toml" in buffer.getvalue(),
               "and the file it would discard is named")

    # --force without a terminal cannot confirm, so it refuses. That is what
    # keeps a scripted or cron-driven stage from resetting a host.
    stdin = sys.stdin
    sys.stdin = io.StringIO("av2\n")
    try:
        buffer = io.StringIO()
        with contextlib.redirect_stdout(buffer):
            code = C.cmd_stage(stage_args(force=True, dry_run=False))
        check(code, 1, "--force with nothing to confirm on must refuse")
        check_true("needs a terminal" in buffer.getvalue(),
                   "and say why, rather than proceeding")
        check_true("modified tracked file" in buffer.getvalue(),
                   "having first named what it would have discarded")
    finally:
        sys.stdin = stdin
    check(git(repo, "rev-parse", "--abbrev-ref", "HEAD"), "feat/fixture",
          "and the checkout is untouched")
    git(repo, "checkout", "-q", "--", ".")

    # A host that is clean, idle and on the campaign's own branch yields no
    # refusal from the probe, and --force must still take effect on it. The
    # apply script declines a fourth thing the probe cannot see -- a checkout
    # ahead of the target commit, which needs the fetch to detect -- so a
    # --force that only engaged when a probe-level refusal existed was inert
    # for exactly this host, and skipped the confirmation with it. That is the
    # state a rebased branch leaves every staged machine in.
    buffer = io.StringIO()
    with contextlib.redirect_stdout(buffer):
        code = C.cmd_stage(stage_args(force=True, dry_run=False))
    check(code, 1, "--force on an unrefused host still needs confirming")
    check_true("needs a terminal" in buffer.getvalue(),
               "so it refuses without a terminal rather than staging quietly")
    buffer = io.StringIO()
    with contextlib.redirect_stdout(buffer):
        code = C.cmd_stage(stage_args(force=True))
    check_true("(--force)" in buffer.getvalue(),
               "and a forced dry run says so even with nothing to refuse")

    # The whole apply path, against a stub binary that reports the commit its
    # checkout is on: push, fetch, checkout, build, and the version read back.
    # The last step is the one that matters -- a campaign whose binary predates
    # its branch produces rows that look valid and name the wrong commit.
    binary = repo / C.PEREDUR_BINARY
    binary.parent.mkdir(parents=True, exist_ok=True)
    binary.write_text(FAKE_BINARY)
    binary.chmod(0o755)

    # The failure this exists for. run_experiments.py exits 1 on a configs
    # directory with nothing in it, and a queued campaign spends its attempts
    # discovering that one tick at a time; the stage is where it is cheap.
    configs_dir = repo / C.profile_configs_dir("journal-subject")
    buffer = io.StringIO()
    with contextlib.redirect_stdout(buffer):
        code = C.cmd_stage(stage_args(dry_run=False))
    check(code, 1, "a host whose configs directory does not exist is refused")
    check_true("no config files under" in buffer.getvalue()
               and str(configs_dir) in buffer.getvalue(),
               f"and the directory is named: {buffer.getvalue()!r}")
    configs_dir.mkdir(parents=True, exist_ok=True)
    (configs_dir / "notes.txt").write_text("not a config\n")
    buffer = io.StringIO()
    with contextlib.redirect_stdout(buffer):
        code = C.cmd_stage(stage_args(dry_run=False))
    check(code, 1, "an empty configs directory is refused the same way")
    (configs_dir / "default" / "x.toml").parent.mkdir(exist_ok=True)
    (configs_dir / "default" / "x.toml").write_text("generations = 1\n")

    # A declared command runs on the host, after the build. This one writes
    # the file the check then finds, which is the whole sequence in order.
    generated = repo / C.profile_configs_dir("journal-subject") / "gen" / "made.toml"
    # Two commands joined with && , which is what a campaign generating for
    # two profiles writes, and which `! a && b` would mis-bind outside the
    # subshell the step wraps it in.
    with_cmd = FIXTURE_DECL + (
        f'configs = "mkdir -p {generated.parent} && touch {generated}"\n')
    write_declaration(repo, "fixture", with_cmd)
    git(repo, "add", "experiments/fixture/campaign.toml")
    git(repo, "commit", "-q", "--no-verify", "-m", "configs")
    buffer = io.StringIO()
    with contextlib.redirect_stdout(buffer):
        code = C.cmd_stage(stage_args(dry_run=False))
    check(code, 0, f"the configs command runs and stages: {buffer.getvalue()}")
    check_true(generated.exists(),
               "and the command it declared actually ran on the host")
    generated.unlink()

    # A configs command that fails is its own error, not a build failure and
    # not a bad binary -- which is why it sits between the two.
    write_declaration(repo, "fixture", FIXTURE_DECL + 'configs = "false"\n')
    git(repo, "add", "experiments/fixture/campaign.toml")
    git(repo, "commit", "-q", "--no-verify", "-m", "bad configs")
    buffer = io.StringIO()
    with contextlib.redirect_stdout(buffer):
        code = C.cmd_stage(stage_args(dry_run=False))
    check(code, 1, "a failing configs command fails the stage")
    check_true("configs command failed" in buffer.getvalue(),
               f"naming itself, not the build: {buffer.getvalue()!r}")

    # `if ! false && true` is true, so an unwrapped chain would stage a host
    # whose first generator never produced a file.
    write_declaration(repo, "fixture", FIXTURE_DECL + 'configs = "false && '
                                                      'true"\n')
    git(repo, "add", "experiments/fixture/campaign.toml")
    git(repo, "commit", "-q", "--no-verify", "-m", "bad chain")
    buffer = io.StringIO()
    with contextlib.redirect_stdout(buffer):
        code = C.cmd_stage(stage_args(dry_run=False))
    check(code, 1, "a chain whose first command fails fails the stage too")

    write_declaration(repo, "fixture", FIXTURE_DECL)
    git(repo, "add", "experiments/fixture/campaign.toml")
    git(repo, "commit", "-q", "--no-verify", "-m", "restore")

    buffer = io.StringIO()
    with contextlib.redirect_stdout(buffer):
        code = C.cmd_stage(stage_args(dry_run=False))
    check(code, 0, f"a clean host stages for real: {buffer.getvalue()}")
    check_true("staged" in buffer.getvalue()
               and "MISMATCH" not in buffer.getvalue(),
               "with the binary's commit matching the branch it was staged to")

    # A binary left behind by an earlier campaign must fail the same check.
    binary.write_text("#!/bin/sh\necho commit=deadbee\necho commit_short="
                      "deadbee\necho dirty=0\n")
    binary.chmod(0o755)
    buffer = io.StringIO()
    with contextlib.redirect_stdout(buffer):
        code = C.cmd_stage(stage_args(dry_run=False))
    check(code, 1, "a stale binary fails the stage")
    check_true("BINARY MISMATCH" in buffer.getvalue(),
               f"and says which check: {buffer.getvalue()!r}")
    binary.write_text(FAKE_BINARY)
    binary.chmod(0o755)

finally:
    C.run_shell = REAL_RUN_SHELL
    C.probe_processes = REAL_PROBE_PROCESSES
    shutil.rmtree(stage_root, ignore_errors=True)


# ── The queue ─────────────────────────────────────────────────────────────────

STUB_RUNNER = '''#!/usr/bin/env python3
"""Stands in for run_experiments.py: records its arguments, never runs one."""
import os, sys, time
here = os.path.dirname(os.path.abspath(__file__))


def control(name):
    path = os.path.join(here, name)
    return open(path).read().strip() if os.path.exists(path) else None


with open(os.path.join(here, "calls.txt"), "a") as handle:
    handle.write(" ".join(sys.argv[1:]) + "\\n")
with open(os.path.join(here, "runner.pid"), "w") as handle:
    handle.write(str(os.getpid()))
if control("sleep"):
    time.sleep(float(control("sleep")))
sys.exit(int(control("exit-code") or 0))
'''

TWO_PHASE_DECL = """
name = "queued"
branch = "feat/queued"
build = "true"
seeds = "0-3"
phases = [ { profile = "journal-subject", jobs = 1 }, { profile = "journal-pilot-subject", jobs = 2 } ]
"""

OTHER_DECL = """
name = "other"
branch = "feat/other"
build = "true"
seeds = "4-5"
phases = [ { profile = "journal-subject", jobs = 1 } ]
"""

queue_root = Path(tempfile.mkdtemp(prefix="campaign-queue-"))
try:
    repo = queue_root / "checkout"
    make_repo(repo, "queued", TWO_PHASE_DECL, "feat/queued")
    default_branch = git(repo, "rev-parse", "--abbrev-ref", "HEAD")
    git(repo, "checkout", "-q", "feat/queued")
    # A tick stages before it runs, and staging reads the binary back the way
    # run_experiments.py does. Untracked, so the checkout it performs leaves it
    # alone, exactly as the real build-release/peredur is untracked.
    binary = repo / C.PEREDUR_BINARY
    binary.parent.mkdir(parents=True, exist_ok=True)
    binary.write_text(FAKE_BINARY)
    binary.chmod(0o755)
    # The configs a staged host already has. A tick checks them before it
    # runs a phase, so a fixture with none would be testing the empty-configs
    # refusal on every tick rather than the phase it queued.
    def put_config(profile: str) -> Path:
        path = (repo / C.profile_configs_dir(profile) / "default" / "x.toml")
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("generations = 1\n")
        return path

    for profile in ("journal-subject", "journal-pilot-subject"):
        put_config(profile)
    control_dir = queue_root / "stub"
    control_dir.mkdir()
    stub = control_dir / "stub_runner.py"
    stub.write_text(STUB_RUNNER)
    calls = control_dir / "calls.txt"
    lock = queue_root / "queue.lock"

    C.REPO_ROOT = repo
    C.RUNNER_CMD = f"{sys.executable} {stub}"
    C.run_shell = local_only
    C.source_path = lambda host: str(repo)
    # Machine-wide by design, so a fixture would otherwise refuse to stage
    # whenever this box happened to be running a campaign of its own. Supplied
    # here instead, and asserted in both directions below.
    C.local_processes = lambda: FIXTURE_PROCESSES
    FIXTURE_PROCESSES = []
    campaign = C.load_campaign("queued", repo)

    def tick_args(**kwargs) -> argparse.Namespace:
        base = {"host": "local", "root": str(repo), "lock": str(lock),
                "dry_run": False, "no_stage": False}
        base.update(kwargs)
        return argparse.Namespace(**base)

    def tick(**kwargs) -> tuple:
        buffer = io.StringIO()
        with contextlib.redirect_stdout(buffer):
            code = C.cmd_tick(tick_args(**kwargs))
        return code, buffer.getvalue()

    def only_entry() -> dict:
        entries = C.queue_entries(repo)
        check(len(entries), 1, "exactly one queue entry")
        return entries[0]

    buffer = io.StringIO()
    with contextlib.redirect_stdout(buffer):
        code = C.cmd_enqueue(argparse.Namespace(
            campaign="queued", host=["local"], max_attempts=2, again=False,
            dry_run=False))
    check(code, 0, "enqueue writes an entry")
    entry = only_entry()
    check(entry["file"], "001-queued.toml", "numbered from one")
    check(entry["state"], "queued", "and starts queued")
    check(entry["seeds"], "0-3", "carrying the host's share of the seeds")
    check(entry["phases"], 2, "and the phase count it was declared with")

    # A campaign already queued is not queued twice by accident: two entries
    # for one campaign is two runners on one results CSV.
    with contextlib.redirect_stdout(io.StringIO()):
        code = C.cmd_enqueue(argparse.Namespace(
            campaign="queued", host=["local"], max_attempts=2, again=False,
            dry_run=False))
    check(code, 1, "a second enqueue is refused")
    check(len(C.queue_entries(repo)), 1, "and writes nothing")

    # Lock contention. acquire_lock is the only guard on the queue, and what
    # stops a tick typed by hand racing the cron tick into a second runner over
    # the same CSV. The second acquire below is denied inside a single process,
    # because flock attaches to the open file description rather than the
    # process -- which is also why the crontab must not wrap the tick in flock
    # on this file. See the cron_line check further down.
    held = C.acquire_lock(lock)
    check_true(held is not None, "the lock is free to start with")
    check_true(C.acquire_lock(lock) is None, "and exclusive once taken")
    code, printed = tick()
    check(code, 0, "a tick that cannot take the lock exits quietly")
    check_true("is held" in printed, "saying that another tick has it")
    check(only_entry()["state"], "queued", "and changes nothing")
    check_true(not calls.exists(), "and runs nothing")
    assert held is not None  # checked above; narrows for the type checker
    held.close()

    code, printed = tick()
    check(code, 0, "the first real tick runs phase 0")
    entry = only_entry()
    check(entry["state"], "queued", "and requeues for the second phase")
    check(entry["phase"], 1, "having advanced the phase index")
    check(calls.read_text().count("\n"), 1, "one runner invocation")
    check_true("--profile journal-subject --jobs 1 --seeds 0 1 2 3"
               in calls.read_text(), "on the declared profile and seeds")

    code, printed = tick()
    check(code, 0, "the second tick runs the last phase")
    entry = only_entry()
    check(entry["state"], "done", "which finishes the entry")
    check_true("--profile journal-pilot-subject --jobs 2" in calls.read_text(),
               "having run the second phase, not the first again")

    code, printed = tick()
    check_true("nothing queued" in printed, "a done entry is not run again")
    check(calls.read_text().count("\n"), 2, "and no third invocation")

    # A tick killed mid-phase must cost nothing. The entry is left `running`,
    # and the next tick puts it back in the queue and runs the same phase over
    # the same seeds -- run_experiments.py resumes off the results CSV, so the
    # work already done is not repeated.
    calls.unlink()
    (control_dir / "sleep").write_text("30")
    entry = only_entry()
    entry.update({"state": "queued", "phase": 0, "attempts": 0})
    C.write_entry(entry["path"], entry)

    env = dict(os.environ, PEREDUR_RUNNER_CMD=f"{sys.executable} {stub}")
    child = subprocess.Popen(
        [sys.executable, str(CAMPAIGN_PY), "tick",
         "--root", str(repo), "--lock", str(lock), "--host", "local"],
        env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    # Wait for the stub to record its call, not for the entry to read
    # `running`: the tick writes `running` before it spawns the runner (and
    # also while it stages), so a kill on that alone can land before any
    # attempt exists, leaving one invocation where the check below wants two.
    deadline = time.time() + 60
    while time.time() < deadline and not (
            calls.exists() and calls.read_text().count("\n") >= 1):
        time.sleep(0.1)
    check(only_entry()["state"], "running", "the tick marks the entry running")
    child.send_signal(signal.SIGKILL)
    child.wait(timeout=30)
    # The stub outlives the tick that spawned it; stop it so it does not sleep
    # on into the checks below.
    with contextlib.suppress(ProcessLookupError, ValueError):
        os.kill(int((control_dir / "runner.pid").read_text()), signal.SIGKILL)
    check(only_entry()["state"], "running",
          "and a killed tick leaves it that way")

    (control_dir / "sleep").unlink()
    code, printed = tick()
    check_true("was left running" in printed,
               "the next tick recovers the interrupted entry")
    entry = only_entry()
    check(entry["phase"], 1, "and the recovered phase ran to completion")
    check(entry["state"], "queued", "leaving the second phase to run")
    invocations = [ln for ln in calls.read_text().splitlines() if ln]
    check(len(invocations), 2, "the interrupted phase was attempted twice")
    check(invocations[0], invocations[1],
          "over exactly the same selection, so the runner resumes it")

    # A failing phase is visible rather than retried for ever.
    calls.unlink()
    (control_dir / "exit-code").write_text("3")
    entry = only_entry()
    entry.update({"state": "queued", "phase": 0, "attempts": 0,
                  "max_attempts": 2})
    C.write_entry(entry["path"], entry)
    code, printed = tick()
    check(code, 1, "a failed phase fails the tick")
    entry = only_entry()
    check(entry["state"], "queued", "the first failure is retried")
    check(entry["attempts"], 1, "with the attempt counted")
    code, printed = tick()
    entry = only_entry()
    check(entry["state"], "failed", "the cap stops it")
    check_true("exited 3" in entry["last_error"], "and records why")
    code, printed = tick()
    check_true("nothing queued" in printed, "a failed entry stops moving")
    check(len(calls.read_text().splitlines()), 2,
          "so the machine is not spent re-running it")

    with contextlib.redirect_stdout(io.StringIO()):
        check(C.cmd_requeue(argparse.Namespace(host=C.LOCAL,
                                               entry="001-queued.toml")), 0,
              "requeue clears a failed entry by hand")
    entry = only_entry()
    check((entry["state"], entry["attempts"]), ("queued", 0),
          "which is the only way out of failed")

    # ── dequeue stops a live phase ────────────────────────────────────────────
    #
    # The whole point of the verb is the `running` case, and the ordering it
    # depends on is invisible in the entry afterwards: the tick has to die
    # before the entry is rewritten, or it writes its own copy back at the end
    # of the phase and the cancellation disappears hours later. The runner is
    # killed too -- it is what actually spends the machine, and it outlives the
    # tick that started it.
    calls.unlink() if calls.exists() else None
    runner_pid_file = control_dir / "runner.pid"
    runner_pid_file.unlink() if runner_pid_file.exists() else None
    (control_dir / "sleep").write_text("120")
    entry = only_entry()
    entry.update({"state": "queued", "phase": 0, "attempts": 0,
                  "max_attempts": 2, "last_error": ""})
    C.write_entry(entry["path"], entry)
    child = subprocess.Popen(
        [sys.executable, str(CAMPAIGN_PY), "tick",
         "--root", str(repo), "--lock", str(lock), "--host", "local"],
        env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    deadline = time.time() + 60
    while time.time() < deadline and not runner_pid_file.exists():
        time.sleep(0.1)
    check(only_entry()["state"], "running", "the tick holds the entry")
    runner_pid = int(runner_pid_file.read_text())

    def alive(pid: int) -> bool:
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return False
        except PermissionError:
            return True
        return True

    def dequeue(**kwargs) -> tuple:
        base = {"host": C.LOCAL, "entry": "001-queued.toml", "reason": "",
                "dry_run": False}
        base.update(kwargs)
        buffer = io.StringIO()
        with contextlib.redirect_stdout(buffer):
            code = C.cmd_dequeue(argparse.Namespace(**base))
        return code, buffer.getvalue()

    code, printed = dequeue(dry_run=True)
    check(code, 0, "a dry-run dequeue succeeds")
    check_true(str(child.pid) in printed and str(runner_pid) in printed,
               "naming the tick and the runner under it")
    check(only_entry()["state"], "running", "and changes nothing")
    check_true(alive(child.pid) and alive(runner_pid),
               "leaving both processes alone")

    code, printed = dequeue(reason="audit says stop")
    check(code, 0, "dequeue succeeds")
    check_true(str(child.pid) in printed, "reporting what it killed")
    child.wait(timeout=30)
    deadline = time.time() + 30
    while time.time() < deadline and alive(runner_pid):
        time.sleep(0.1)
    check_true(not alive(runner_pid),
               "the runner dies with the tick that started it")
    entry = only_entry()
    check(entry["state"], "cancelled", "and the entry is out of the queue")
    check(entry["last_error"], "audit says stop", "carrying the reason given")
    check_true(any("cancelled while running" in line
                   for line in entry.get("log", [])),
               "and the log says what state it was taken out of")
    code, printed = tick()
    check_true("nothing queued" in printed, "no tick picks a cancelled entry")

    code, printed = dequeue()
    check(code, 0, "dequeuing it again is not an error")
    check_true("already cancelled" in printed, "and says so")

    with contextlib.redirect_stdout(io.StringIO()):
        check(C.cmd_requeue(argparse.Namespace(host=C.LOCAL,
                                               entry="001-queued.toml")), 0,
              "requeue is the way back")
    check(only_entry()["state"], "queued", "which is a stop, not a withdrawal")
    (control_dir / "sleep").unlink()
    calls.unlink() if calls.exists() else None

    # ── a confined phase: launched through the wrapper, stopped through it ────
    #
    # Stub systemd-run and taskset on PATH record their arguments and exec the
    # rest of the line, as the real ones do (a scope execs its command in
    # place). The runner is then still the tick's child, so dequeue's process
    # tree reaches it and status still reads it as a runner by its profile.
    # The tick runs with neither XDG_RUNTIME_DIR nor DBUS_SESSION_BUS_ADDRESS,
    # as under cron, where `systemd-run --user` cannot find the bus without one.
    confine_root = queue_root / "confine"
    confine_repo = confine_root / "checkout"
    make_repo(confine_repo, "confined", """
name = "confined"
branch = "feat/confined"
build = "true"
seeds = "0-1"
phases = [ { profile = "journal-subject", jobs = 1, confine = { cpus = "0", memory_max = "1G" } } ]
""", "feat/confined")
    git(confine_repo, "checkout", "-q", "feat/confined")
    confine_bin = confine_repo / C.PEREDUR_BINARY
    confine_bin.parent.mkdir(parents=True, exist_ok=True)
    confine_bin.write_text(FAKE_BINARY)
    confine_bin.chmod(0o755)
    confine_cfg = (confine_repo / C.profile_configs_dir("journal-subject")
                   / "default" / "x.toml")
    confine_cfg.parent.mkdir(parents=True, exist_ok=True)
    confine_cfg.write_text("generations = 1\n")
    wrap_dir = confine_root / "bin"
    wrap_dir.mkdir()
    wrapped = confine_root / "wrapped.txt"
    wrapper_stub = f'''#!{sys.executable}
import os, sys
name = os.path.basename(sys.argv[0])
args = sys.argv[1:]
with open({str(wrapped)!r}, "a") as handle:
    handle.write(name + " " + " ".join(args) + " XDG="
                 + os.environ.get("XDG_RUNTIME_DIR", "") + "\\n")
i = 0
if name == "systemd-run":
    while args[i].startswith("-"):
        i += 2 if args[i] in ("--unit", "-p") else 1
else:
    i = 2
os.execvp(args[i], args[i:])
'''
    for tool in ("systemd-run", "taskset"):
        (wrap_dir / tool).write_text(wrapper_stub)
        (wrap_dir / tool).chmod(0o755)
    runner_pid_file.unlink() if runner_pid_file.exists() else None
    (control_dir / "sleep").write_text("120")
    confine_campaign = C.load_campaign("confined", confine_repo)
    confine_entry = C.new_entry(confine_campaign, "local", 2,
                                git(confine_repo, "rev-parse", "HEAD").strip(),
                                C.plan_split(confine_campaign, ["local"]))
    confine_entry["file"] = "001-confined.toml"
    confine_entry["path"] = C.queue_dir(confine_repo) / confine_entry["file"]
    confine_entry["path"].parent.mkdir(parents=True, exist_ok=True)
    C.write_entry(confine_entry["path"], confine_entry)
    confine_env = {k: v for k, v in env.items()
                   if k not in ("XDG_RUNTIME_DIR", "DBUS_SESSION_BUS_ADDRESS")}
    confine_env["PATH"] = f"{wrap_dir}{os.pathsep}{env.get('PATH', '')}"
    child = subprocess.Popen(
        [sys.executable, str(CAMPAIGN_PY), "tick", "--root", str(confine_repo),
         "--lock", str(confine_root / "queue.lock"), "--host", "local"],
        env=confine_env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        text=True)
    deadline = time.time() + 60
    while time.time() < deadline and not runner_pid_file.exists():
        time.sleep(0.1)
    check_true(runner_pid_file.exists(), "the confined runner starts")
    runner_pid = int(runner_pid_file.read_text() or 0)
    check(wrapped.read_text().splitlines(),
          ["systemd-run --user --scope -q --collect --unit "
           "peredur-001-confined-p0 -p MemoryMax=1G -p MemorySwapMax=0 "
           f"taskset -c 0 {sys.executable} {stub} --profile journal-subject "
           f"--jobs 1 --seeds 0 1 XDG=/run/user/{os.getuid()}",
           f"taskset -c 0 {sys.executable} {stub} --profile journal-subject "
           f"--jobs 1 --seeds 0 1 XDG=/run/user/{os.getuid()}"],
          "the tick launches the runner through the scope and taskset, "
          "giving systemd-run the user bus cron does not")
    # live_processes keys on comm and --profile. The stub is not named
    # run_experiments.py, so the two are read off ps directly: the wrapper
    # has exec'd away and left the runner's own comm and arguments.
    comm, _, ps_args = subprocess.run(
        ["ps", "-o", "comm=,args=", "-p", str(runner_pid)],
        capture_output=True, text=True).stdout.strip().partition(" ")
    check((comm.startswith("python"), C.profile_of_args(ps_args)),
          (True, "journal-subject"),
          f"status reads the wrapped runner by its profile ({comm} {ps_args})")
    ppid = subprocess.run(["ps", "-o", "ppid=", "-p", str(runner_pid)],
                          capture_output=True, text=True).stdout.strip()
    check(ppid, str(child.pid), "and the runner is still the tick's child")
    saved_repo_root = C.REPO_ROOT
    C.REPO_ROOT = confine_repo
    try:
        code, printed = dequeue(entry="001-confined.toml")
    finally:
        C.REPO_ROOT = saved_repo_root
        if child.poll() is None and code != 0:
            child.kill()
    check(code, 0, "dequeue stops a confined phase")
    check_true(str(runner_pid) in printed,
               f"killing the runner under the wrapper ({printed!r})")
    child.wait(timeout=30)
    deadline = time.time() + 30
    while time.time() < deadline and alive(runner_pid):
        time.sleep(0.1)
    check_true(not alive(runner_pid), "which dies with the tick")
    (control_dir / "sleep").unlink()
    calls.unlink() if calls.exists() else None

    # ── the tick generates the configs its phase needs ────────────────────────
    #
    # run_experiments.py exits 1 on a configs directory holding no .toml, and
    # the attended stage path has checked for that since journal-pilot spent two of
    # its three attempts on it. The tick had no such check at all, so the same
    # failure reached the path with nobody watching.
    calls.unlink() if calls.exists() else None
    generated = repo / C.profile_configs_dir("journal-subject") / "default" / "x.toml"
    generated.unlink()
    entry = only_entry()
    entry.update({"state": "queued", "phase": 0, "attempts": 0,
                  "max_attempts": 3})
    C.write_entry(entry["path"], entry)
    code, printed = tick()
    check(code, 1, "a tick whose configs directory is empty runs no phase")
    check_true("no config files under" in only_entry()["last_error"],
               "and the entry names the directory, in the stage path's words")
    check_true("campaign.toml" in only_entry()["last_error"],
               "and says the declaration is where the command belongs")
    check_true(not calls.exists(),
               "with the runner never reached, so the attempts are not spent "
               "one tick at a time on a directory the tick can see is empty")
    generated.write_text("generations = 1\n")
    entry = only_entry()
    entry.update({"state": "queued", "attempts": 0})
    C.write_entry(entry["path"], entry)

    # ── the tick stages the checkout it needs ─────────────────────────────────
    #
    # An entry whose branch the checkout has left must not run its phase there:
    # the rows would come from code the campaign never declared. Until the tick
    # could stage, that meant burning attempts until somebody staged it by
    # hand, which is unusable for a queue holding two campaigns on two
    # branches. It now moves the checkout itself.
    (control_dir / "exit-code").unlink()
    calls.unlink() if calls.exists() else None
    git(repo, "checkout", "-q", default_branch)

    # Not while somebody's edits are in the tree. This is one of the two
    # refusals the tick keeps, because a reset here destroys work that no
    # fetch brings back.
    (repo / "dirty.txt").write_text("x")
    git(repo, "add", "dirty.txt")
    git(repo, "commit", "-q", "--no-verify", "-m", "tracked")
    git(repo, "push", "-q", "origin", "HEAD")
    (repo / "dirty.txt").write_text("edited")
    code, printed = tick()
    check(code, 1, "a dirty checkout is not staged out from under its edits")
    check_true("modified tracked file" in only_entry()["last_error"],
               "and the entry names what stopped it")
    check(C.checkout_branch(repo)[0], default_branch, "the branch did not move")
    check_true(not calls.exists(), "and nothing was run")
    git(repo, "checkout", "-q", "--", "dirty.txt")

    # Nor under a live run. Swapping the binary mid-campaign would leave every
    # row after it naming a commit it did not come from.
    FIXTURE_PROCESSES = [{"comm": "peredur", "profile": None}]
    entry = only_entry()
    entry.update({"state": "queued", "attempts": 0})
    C.write_entry(entry["path"], entry)
    code, printed = tick()
    check(code, 1, "a live run stops the staging too")
    check_true("live process" in only_entry()["last_error"], "and says which")
    check(C.checkout_branch(repo)[0], default_branch, "branch still not moved")
    FIXTURE_PROCESSES = []

    # --no-stage puts the old refusal back, for a host driven by hand.
    entry = only_entry()
    entry.update({"state": "queued", "attempts": 0})
    C.write_entry(entry["path"], entry)
    code, printed = tick(no_stage=True)
    check(code, 1, "--no-stage never moves the checkout")
    check_true("stage it first" in only_entry()["last_error"],
               "and says so in the words the tick used before it could stage")

    # Clean, idle, and the branch is the only thing in the way: it stages.
    entry = only_entry()
    entry.update({"state": "queued", "attempts": 0})
    C.write_entry(entry["path"], entry)
    code, printed = tick()
    check(code, 0, "an idle, clean checkout is staged onto the entry's branch")
    check(C.checkout_branch(repo)[0], "feat/queued", "which is where it lands")
    check(git(repo, "rev-parse", "HEAD"), only_entry()["commit"],
          "at the commit the entry froze, not wherever the branch now points")
    check_true("staging feat/queued" in printed, "and the tick says it did")
    check_true("--profile journal-subject" in calls.read_text(),
               "then runs the phase it was staged for")

    # ── a stage that moves the tick's own sources restarts the tick ───────────
    # The tick reads the declaration only after staging, and the running
    # process keeps the campaign.py it imported before the checkout moved: a
    # declaration using keys that older revision does not define fails to
    # parse, which reads as a bad declaration rather than as a stale parser.
    # aurus-curves spent an attempt on exactly that. The phase does not run in
    # the staging tick any more, the restarted one runs it.
    calls.unlink()
    git(repo, "checkout", "-q", "feat/queued")
    moved = repo / "scripts" / "campaign.py"
    moved.parent.mkdir(parents=True, exist_ok=True)
    moved.write_text("# a revision this tick has not read\n")
    git(repo, "add", "scripts/campaign.py")
    git(repo, "-c", "user.email=t@t", "-c", "user.name=t",
        "commit", "-q", "-m", "scripts move")
    moved_sha = git(repo, "rev-parse", "HEAD")
    git(repo, "checkout", "-q", default_branch)
    entry = only_entry()
    entry.update({"state": "queued", "phase": 0, "attempts": 0,
                  "commit": moved_sha})
    C.write_entry(entry["path"], entry)

    execs = []
    real_execve = os.execve
    os.execve = lambda path, argv, env: execs.append((path, argv, env))
    try:
        code, printed = tick()
    finally:
        os.execve = real_execve
    check(code, 0, "a restart is not a failure")
    check(len(execs), 1, "the tick re-execs itself once")
    check(execs[0][0], sys.executable, "through this interpreter")
    check(Path(execs[0][1][1]).name, "campaign.py",
          "running campaign.py from the staged checkout's own path")
    check(execs[0][2].get(C.TICK_RESTART_ENV), "1",
          "the restart marks itself, so it cannot loop")
    check_true(execs[0][2].get(C.TICK_LOCK_FD_ENV, "").isdigit(),
               "and hands the queue lock's descriptor on rather than "
               "dropping it for the length of the exec")
    check(calls.exists(), False,
          "the staging tick runs no phase: its own code is the stale half")
    entry = only_entry()
    check(entry["state"], "queued",
          "the entry is back in the queue for the restarted tick")
    check(entry["attempts"], 0, "and the restart spends no attempt")

    # Restarted once and the scripts moved again: it runs on what it has
    # rather than exec'ing a second time.
    git(repo, "checkout", "-q", default_branch)
    entry.update({"state": "queued", "phase": 0, "attempts": 0})
    C.write_entry(entry["path"], entry)
    execs.clear()
    os.environ[C.TICK_RESTART_ENV] = "1"
    os.execve = lambda path, argv, env: execs.append((path, argv, env))
    try:
        code, printed = tick()
    finally:
        os.execve = real_execve
        os.environ.pop(C.TICK_RESTART_ENV, None)
    check(len(execs), 0, "a tick that has already restarted does not again")
    check(code, 0, "and runs the phase on the sources it has")
    check_true("--profile journal-subject" in calls.read_text(),
               "which is the old behaviour, not a refusal")

    # The lock is adopted from the descriptor rather than taken again.
    check(C.adopted_lock(), None, "no descriptor named, no lock adopted")
    handle = C.acquire_lock(lock)
    # Duplicated, standing in for the descriptor a real restart inherits: the
    # exec'd process is new and owns the one it is handed, where here both
    # objects live in this process and would close the same descriptor twice.
    os.environ[C.TICK_LOCK_FD_ENV] = str(os.dup(handle.fileno()))
    adopted = C.adopted_lock()
    check_true(adopted is not None, "a named descriptor is adopted")
    check(os.environ.get(C.TICK_LOCK_FD_ENV), None,
          "and the variable is consumed, so a child cannot adopt it twice")
    adopted.close()
    handle.close()

    # A staging that cannot finish costs an attempt and holds the reason,
    # exactly as a failed phase does. A build that half ran is the case worth
    # catching: it leaves the previous commit's binary in place, and every row
    # the phase went on to write would name a commit it did not come from.
    calls.unlink()
    git(repo, "checkout", "-q", default_branch)
    entry = only_entry()
    entry.update({"state": "queued", "phase": 0, "attempts": 0,
                  "max_attempts": 3, "build": "false"})
    C.write_entry(entry["path"], entry)
    code, printed = tick()
    check(code, 1, "a build that fails fails the staging")
    check_true("build command failed" in only_entry()["last_error"],
               "and the entry holds the reason")
    check(only_entry()["attempts"], 1, "one attempt spent")
    check_true(not calls.exists(), "and the phase never ran")

    # The checkout landed before the build failed, so HEAD is already at the
    # entry's commit and only the binaries are stale. The next tick must still
    # build rather than take HEAD as proof: av3 ran a whole campaign's phase on
    # the previous commit's compare after exactly this.
    check(git(repo, "rev-parse", "HEAD"), only_entry()["commit"],
          "the failed staging left HEAD at the entry's commit")
    code, printed = tick()
    check(code, 1, "and the next tick rebuilds, which fails again")
    check_true("rebuilding feat/queued" in only_entry()["last_error"],
               "naming the rebuild as the step that failed")
    check(only_entry()["attempts"], 2, "spending a second attempt")
    check_true(not calls.exists(), "and still running no phase")

    entry = only_entry()
    entry.update({"state": "queued", "attempts": 0, "build": "true"})
    C.write_entry(entry["path"], entry)
    code, printed = tick()
    check(code, 0, "once the build passes, the phase runs")
    check_true("--profile journal-subject" in calls.read_text(), "on the rebuilt binary")
    calls.unlink()

    entry = only_entry()
    entry.update({"state": "queued", "attempts": 0, "build": "true",
                  "commit": "0" * 40})
    C.write_entry(entry["path"], entry)
    code, printed = tick()
    check(code, 1, "so does a commit no fetch can produce")
    check_true(not calls.exists(), "with nothing run")

    # ── two campaigns, two branches, one queue ────────────────────────────────
    #
    # The case the whole thing is for: a second campaign on a second branch,
    # queued behind the first, staged by the tick when its turn comes.
    entry = only_entry()
    entry.update({"state": "done", "commit": git(repo, "rev-parse",
                                                 "feat/queued")})
    C.write_entry(entry["path"], entry)
    calls.unlink() if calls.exists() else None

    git(repo, "checkout", "-q", "-b", "feat/other")
    write_declaration(repo, "other", OTHER_DECL)
    git(repo, "add", "-A")
    git(repo, "commit", "-q", "--no-verify", "-m", "other campaign")
    with contextlib.redirect_stdout(io.StringIO()):
        code = C.cmd_enqueue(argparse.Namespace(
            campaign="other", host=["local"], max_attempts=2, again=False,
            dry_run=False))
    check(code, 0, "the second campaign is enqueued from its own branch")
    other_sha = git(repo, "rev-parse", "feat/other")
    # And the host goes back to where the first campaign left it, which is the
    # position that used to need `stage --force` and a human.
    git(repo, "checkout", "-q", "feat/queued")

    code, printed = tick()
    check(code, 0, "the tick takes the next entry and stages its branch")
    check(C.checkout_branch(repo)[0], "feat/other", "moving to it unattended")
    check(git(repo, "rev-parse", "HEAD"), other_sha, "at its frozen commit")
    entries = C.queue_entries(repo)
    check(len(entries), 2, "both entries are still on the host")
    check(entries[1]["state"], "done", "the second campaign ran to completion")
    check_true("--seeds 4 5" in calls.read_text(),
               "over the seeds its own declaration gives this host")

    rows = C.queue_rows([{"host": "local",
                          "queue": [C.entry_body(entries[1])]}])
    check(rows[0][3], f"feat/other@{other_sha[:7]}",
          "the queue table names the branch each entry needs")
    check(rows[0][4], "done", "beside its state")
    check(rows[0][5], "1/1", "and the next phase against the total")

    def last_entry() -> dict:
        return C.queue_entries(repo)[-1]

    # ── a fingerprint phase in the queue ──────────────────────────────────────
    #
    # Not seed-split: the host's own subject list, {host} expanded to the
    # entry's host, refused by name where a committed input is missing.
    fp_dir = queue_root / "fingerprinter"
    fp_dir.mkdir()
    stub_fp = fp_dir / "stub_fingerprint_members.py"
    stub_fp.write_text(STUB_RUNNER)
    fp_calls = fp_dir / "calls.txt"
    C.FINGERPRINT_CMD = f"{sys.executable} {stub_fp}"
    git(repo, "checkout", "-q", "-b", "feat/fingerprinted")
    write_declaration(repo, "fingerprinted", """
name = "fingerprinted"
branch = "feat/fingerprinted"
build = "true"

[[phases]]
kind = "fingerprint"
name = "draw"
subjects = "experiments/fingerprinted/subjects-{host}.txt"
members = "experiments/fingerprinted/members"
work = "experiments/fpw"
out = "experiments/fpo"
words = 64
""")
    git(repo, "add", "experiments/fingerprinted/campaign.toml")
    git(repo, "commit", "-q", "--no-verify", "-m", "fingerprinted campaign")
    enqueued = io.StringIO()
    with contextlib.redirect_stdout(enqueued):
        code = C.cmd_enqueue(argparse.Namespace(
            campaign="fingerprinted", host=["local"], max_attempts=3,
            again=False, dry_run=False))
    check(code, 0, f"a campaign of a fingerprint phase alone is enqueued: "
                   f"{enqueued.getvalue()}")
    check((last_entry()["seeds"], last_entry()["phase_seeds"]), ("", [""]),
          "with no seeds frozen")

    want_args = ("experiments/fingerprinted/subjects-local.txt "
                 "experiments/fingerprinted/members experiments/fpw "
                 "experiments/fpo --words 64 --seed 3 --workers 8 "
                 "--black-timeout 30 "
                 "--manifest experiments/compare-manifests/"
                 "fingerprinted.draw.json")
    code, printed = tick(dry_run=True)
    check(code, 0, f"a dry run of the fingerprint phase exits 0: {printed}")
    check_true(f"would run: {C.FINGERPRINT_CMD} {want_args}" in printed,
               f"printing the command it would run: {printed!r}")
    check_true("blocked: no subject list" in printed,
               "and the missing subject list that blocks it")
    check((last_entry()["state"], last_entry()["attempts"]), ("queued", 0),
          "without spending an attempt")

    code, printed = tick()
    check(code, 1, "a fingerprint phase with no subject list fails fast")
    entry = last_entry()
    check_true("no subject list" in entry["last_error"]
               and "subjects-local.txt" in entry["last_error"],
               f"naming the expanded path: {entry['last_error']!r}")
    check((entry["state"], entry["attempts"], entry["phase"]),
          ("queued", 1, 0), "costing an attempt")
    check_true(not fp_calls.exists(), "with the driver never reached")

    (repo / "experiments" / "fingerprinted" / "members").mkdir(parents=True)
    (repo / "experiments" / "fingerprinted" / "subjects-local.txt").write_text(
        "fsm\n")
    code, printed = tick()
    check(code, 0, f"with its inputs in place the fingerprint phase runs: "
                   f"{printed}")
    check(last_entry()["state"], "done", "and finishes the entry")
    check(fp_calls.read_text().strip(), want_args,
          "the driver got the host's paths and every budget")

    (fp_dir / "exit-code").write_text("1")
    entry = last_entry()
    entry.update({"state": "queued", "phase": 0, "attempts": 0})
    C.write_entry(entry["path"], entry)
    code, printed = tick()
    check((code, last_entry()["state"], last_entry()["phase"]),
          (1, "queued", 0),
          "a pass that exits non-zero, as a partial one does, is not done")
    (fp_dir / "exit-code").unlink()

    pool_dir = queue_root / "pooler"
    pool_dir.mkdir()
    stub_pool = pool_dir / "stub_pool_members.py"
    stub_pool.write_text(STUB_RUNNER)
    pool_calls = pool_dir / "calls.txt"
    C.POOL_CMD = f"{sys.executable} {stub_pool}"
    entry = last_entry()
    entry.update({"state": "done"})
    C.write_entry(entry["path"], entry)
    git(repo, "checkout", "-q", "-b", "feat/pooled")
    write_declaration(repo, "pooled", """
name = "pooled"
branch = "feat/pooled"
build = "true"

[[phases]]
kind = "pool"
design = "experiments/pooled/design.toml"
subjects = "experiments/pooled/subjects-{host}.txt"
copy_from = "experiments/pooled/members"
out = "experiments/pooled-members"
""")
    git(repo, "add", "experiments/pooled/campaign.toml")
    git(repo, "commit", "-q", "--no-verify", "-m", "pooled campaign")
    enqueued = io.StringIO()
    with contextlib.redirect_stdout(enqueued):
        code = C.cmd_enqueue(argparse.Namespace(
            campaign="pooled", host=["local"], max_attempts=3, again=False,
            dry_run=False))
    check(code, 0, f"a pool campaign is enqueued: {enqueued.getvalue()}")
    code, printed = tick()
    check((code, "no design at" in last_entry()["last_error"],
           pool_calls.exists()), (1, True, False),
          "a pool phase without its design fails fast, the driver unreached")
    (repo / "experiments" / "pooled" / "members").mkdir(parents=True)
    (repo / "experiments" / "pooled" / "design.toml").write_text("# design\n")
    (repo / "experiments" / "pooled" / "subjects-local.txt").write_text("fsm\n")
    code, printed = tick()
    check((code, last_entry()["state"]), (0, "done"),
          f"with its inputs in place the pool phase runs: {printed}")
    check(pool_calls.read_text().strip(),
          "experiments/pooled/design.toml experiments/pooled-members "
          "--subjects-file experiments/pooled/subjects-local.txt "
          "--copy-from experiments/pooled/members "
          "--manifest experiments/compare-manifests/pooled.pool.json",
          "the driver got the host's paths and the manifest")

    # A reduce phase: waits for the other host, gathers both output sets into
    # <collected>/<host>/, runs the reduction, and repeats nothing on rerun.
    # The peer is a second local tree: its queue is read through run_shell and
    # its outputs pulled through source_root, the two seams to a lab host.
    red_dir = queue_root / "reducer"
    red_dir.mkdir()
    (red_dir / "stub_reduce.py").write_text(STUB_RUNNER)
    red_calls = red_dir / "calls.txt"
    C.REDUCE_CMD = f"{sys.executable} {red_dir / 'stub_reduce.py'}"
    peer = queue_root / "peer"
    (peer / "experiments" / "rx" / "fp" / "s2").mkdir(parents=True)
    (peer / "experiments" / "rx" / "fp" / "s2" / "fp.tsv").write_text("1\n")
    saved_seams = (C.source_path, C.source_root)
    C.source_path = lambda host: str(peer if host == "av2" else repo)
    C.source_root = lambda host: str(peer if host == "av2" else repo)
    try:
        entry = last_entry()
        entry.update({"state": "done"})
        C.write_entry(entry["path"], entry)
        git(repo, "checkout", "-q", "-b", "feat/reduced")
        write_declaration(repo, "reduced", """
name = "reduced"
branch = "feat/reduced"
build = "true"

[[phases]]
kind = "pool"
design = "experiments/reduced/design.toml"
subjects = "experiments/reduced/subjects-{host}.txt"
out = "experiments/rx-members"
hosts = ["av2"]

[[phases]]
kind = "reduce"
host = "local"
sources = ["local", "av2"]
design = "experiments/reduced/design.toml"
members = "experiments/reduced/members"
outputs = "experiments/rx"
collected = "experiments/rx-collected"
out = "experiments/rx-reduced"
jobs = 2
pooled_balls = true
""")
        git(repo, "add", "experiments/reduced/campaign.toml")
        git(repo, "commit", "-q", "--no-verify", "-m", "reduced campaign")
        enqueued = io.StringIO()
        with contextlib.redirect_stdout(enqueued):
            code = C.cmd_enqueue(argparse.Namespace(
                campaign="reduced", host=["local"], max_attempts=3,
                again=False, dry_run=False))
        check(code, 0, f"a reduce campaign is enqueued: {enqueued.getvalue()}")
        (repo / "experiments" / "reduced" / "members").mkdir(parents=True)
        (repo / "experiments" / "reduced" / "design.toml").write_text(
            "# design\n")
        (repo / "experiments" / "rx" / "fp" / "s1").mkdir(parents=True)
        (repo / "experiments" / "rx" / "fp" / "s1" / "fp.tsv").write_text("1\n")
        code, printed = tick()
        check((code, last_entry()["phase"]), (0, 1),
              f"the pool phase, narrowed to the peer, is skipped here: {printed}")

        code, printed = tick()
        entry = last_entry()
        check((code, entry["state"], entry["attempts"]), (0, "queued", 0),
              f"with no peer entry the reduce waits, spending nothing: {printed}")
        check_true(entry["last_error"].startswith("waiting: av2 has no entry"),
                   f"and says what it waits for: {entry['last_error']!r}")
        check_true(not red_calls.exists(), "with no reduction run")
        code, printed = tick(dry_run=True)
        check_true(code == 0 and "not ready: av2 has no entry" in printed
                   and "would gather: rsync -a --delete" in printed
                   and "would run: " + C.REDUCE_CMD in printed
                   and not red_calls.exists(),
                   f"a dry run names the wait, the gathers and the reduction, "
                   f"and runs none: {printed}")

        reduced = C.load_campaign("reduced", repo)
        peer_entry = C.new_entry(reduced, "av2", 3, entry["commit"],
                                 C.plan_split(reduced, ["local", "av2"]))
        peer_queue = peer / C.QUEUE_DIR
        peer_queue.mkdir(parents=True)
        peer_path = peer_queue / "001-reduced.toml"
        C.write_entry(peer_path, peer_entry)
        code, printed = tick()
        check_true("av2 001-reduced.toml is queued at phase 0/2"
                   in last_entry()["last_error"],
                   f"a peer short of the reduce is waited on: "
                   f"{last_entry()['last_error']!r}")
        waits = [line for line in last_entry()["log"] if "waiting" in line]
        code, printed = tick()
        check(len([line for line in last_entry()["log"] if "waiting" in line]),
              len(waits), "and a repeated wait adds no log line")

        peer_entry.update({"state": "done", "phase": 2})
        C.write_entry(peer_path, peer_entry)
        code, printed = tick()
        entry = last_entry()
        check((code, entry["state"], entry["last_error"]), (0, "done", ""),
              f"once the peer is past it the reduce runs to the end: {printed}")
        collected = repo / "experiments" / "rx-collected"
        check(sorted(str(f.relative_to(collected))
                     for f in collected.rglob("*") if f.is_file()),
              ["av2/fp/s2/fp.tsv", "local/fp/s1/fp.tsv"],
              "both output sets land under <collected>/<host>/")
        check(red_calls.read_text().strip(),
              "experiments/reduced/design.toml experiments/reduced/members "
              "experiments/rx-collected experiments/rx-reduced --jobs 2 "
              "--pooled-balls",
              "pooled_reduce.py reads the gathered tree")
        progress = C.read_reduce_progress(
            repo / "experiments" / "rx-reduced" / "done.csv")
        check(sorted(progress), ["gather", "reduce"],
              "each finished step has a progress row")
        manifest = json.loads((repo / C.PHASE_MANIFEST_DIR
                               / "reduced.reduce.json").read_text())
        check((manifest["kind"], manifest["planned"], manifest["out"],
               bool(manifest["finished"])),
              ("reduce", 2, "experiments/rx-reduced/done.csv", True),
              "and the manifest status reads plans two steps")

        def rerun() -> tuple:
            again = last_entry()
            again.update({"state": "queued", "phase": 1})
            C.write_entry(again["path"], again)
            return tick()

        code, printed = rerun()
        check((code, last_entry()["state"],
               len(red_calls.read_text().splitlines())), (0, "done", 1),
              f"a rerun over unchanged inputs repeats no reduction: {printed}")

        (peer / "experiments" / "rx" / "fp" / "s2" / "more.tsv").write_text("2\n")
        (red_dir / "exit-code").write_text("3")
        code, printed = rerun()
        entry = last_entry()
        check((code, entry["state"], entry["attempts"]), (1, "queued", 1),
              f"a failing reduction spends an attempt: {printed}")
        check_true("reduce exited 3" in entry["last_error"],
                   f"naming the step: {entry['last_error']!r}")
        check(len(red_calls.read_text().splitlines()), 2,
              "new peer output reran the reduction")
        (red_dir / "exit-code").unlink()
        code, printed = tick()
        check((code, last_entry()["state"],
               len(red_calls.read_text().splitlines())), (0, "done", 3),
              f"the retry reduces the new inputs: {printed}")
        check_true((collected / "av2" / "fp" / "s2" / "more.tsv").is_file(),
                   "with the peer's new file gathered")

        C.source_path = lambda host: str(queue_root / "absent"
                                         if host == "av2" else repo)
        code, printed = rerun()
        entry = last_entry()
        check((code, entry["attempts"]), (1, 1),
              f"an unreadable peer spends an attempt: {printed}")
        check_true("cannot read av2's queue" in entry["last_error"],
                   f"and says so: {entry['last_error']!r}")
    finally:
        C.source_path, C.source_root = saved_seams

    check_true("tick --host av1" in C.cron_line("av1", "/x"),
               "av1 gets a crontab line like the others")

    line = C.cron_line("av2", "/home/benandrew/projects/counter")
    check_true("tick --host av2" in line, "the crontab line names its host")
    # Regression: the line carried `flock -n` on the queue lock until
    # 2026-08-13, which deadlocked every tick against its own wrapper -- the
    # inherited descriptor denies acquire_lock's second open of the same path.
    # Both exit 0, so the only symptom was a queue that never started a phase.
    check_true("flock" not in line,
               "and does not wrap the tick in flock on its own lock file")
    check_true("*/5 * * * *" in line, "every five minutes")
    check_true("python3" in line,
               "with python3: av2's shell has no `python` at all")
finally:
    C.run_shell = REAL_RUN_SHELL
    shutil.rmtree(queue_root, ignore_errors=True)


# ── The configs check, locally ────────────────────────────────────────────────
#
# config_dirs_missing is the local twin of the CONFIGS_CHECK shell snippet the
# ssh stage path runs on the host, and has to answer the same question the same
# way. Both halves are load-bearing: gen_configs.py writes a directory per
# factor level and nothing at the top, so a check that did not recurse would
# call a full tree empty; and a directory that is not there at all is the state
# a host is in before anything generated anything, not an error.

configs_root = Path(tempfile.mkdtemp(prefix="campaign-configs-"))
try:
    nested = configs_root / "cfg" / "level" / "one.toml"
    nested.parent.mkdir(parents=True)
    nested.write_text("generations = 1\n")
    check(C.config_dirs_missing(configs_root, ["cfg"]), [],
          "a .toml under a subdirectory counts, as `find` counts it")
    check(C.config_dirs_missing(configs_root, ["absent"]), ["absent"],
          "a configs directory that does not exist is missing")
    empty = configs_root / "empty"
    empty.mkdir()
    (empty / "notes.txt").write_text("not a config\n")
    check(C.config_dirs_missing(configs_root, ["empty", "cfg"]), ["empty"],
          "and one holding no .toml is missing however much else is in it")

    log = configs_root / "configs.log"
    marker = configs_root / "ran"
    check(C.ensure_configs({"config_dirs": ["cfg"],
                            "configs": f"touch {marker}"},
                           configs_root, log), None,
          "configs already on the host need nothing generating")
    check_true(not marker.exists(),
               "and the command is not run: the check comes first, so a host "
               "staged by hand pays one directory scan and no generator")

    made = configs_root / "made" / "gen" / "config.toml"
    check(C.ensure_configs(
        {"config_dirs": ["made"],
         "configs": f"mkdir -p {made.parent} && touch {made} && "
                    f"touch {marker}"}, configs_root, log), None,
        "an empty directory is filled by the declared command")
    check_true(marker.exists() and made.is_file(),
               "which really ran, in a subshell, so both halves of an && line "
               "are watched")

    why = C.ensure_configs({"config_dirs": ["empty"], "configs": None},
                           configs_root, log)
    check_true(why is not None and "empty" in why and "campaign.toml" in why,
               "a campaign declaring no configs command fails naming the "
               "directory, in the words the stage path uses")

    why = C.ensure_configs({"config_dirs": ["nothing"], "configs": "false"},
                           configs_root, log)
    check_true(why is not None and "configs command failed" in why,
               "a generator that fails reports as itself")

    why = C.ensure_configs({"config_dirs": ["nothing"], "configs": "true"},
                           configs_root, log)
    check_true(why is not None and "left no config files" in why,
               "and one that exits 0 without writing a config is caught by "
               "the re-check, rather than by run_experiments.py an hour later")
finally:
    shutil.rmtree(configs_root, ignore_errors=True)


# ── Colour ────────────────────────────────────────────────────────────────────
#
# Two failures are worth guarding, and only one of them is visible. Escapes in
# a redirected stream are the loud one: `tick` runs from cron into
# $HOME/.peredur-queue.log and `status` is piped and captured, and the C++ side
# already carries a note about a status line that logged 59KB of escapes for
# 1.2KB of content. The silent one is alignment -- column widths come from
# len(cell), so an escape counted into a width shifts every column right of it
# and the table still looks like a table. Both are tested against the real
# rows, since a painter is only wrong on the cells it fires for.

ANSI_RE = re.compile(r"\x1b\[[0-9;]*m")


def strip_ansi(text: str) -> str:
    return ANSI_RE.sub("", text)


class FakeStream(io.StringIO):
    """A stream that answers isatty() however it was told to."""

    def __init__(self, tty: bool):
        super().__init__()
        self.tty = tty

    def isatty(self) -> bool:
        return self.tty


TTY, PIPE = FakeStream(True), FakeStream(False)

check(C.colour_enabled(stream=TTY, env={}), True, "a terminal is coloured")
check(C.colour_enabled(stream=PIPE, env={}), False,
      "a redirected stream is not: this is what keeps the cron tick's log and "
      "every captured status readable")
check(C.colour_enabled(stream=PIPE, env={"CLICOLOR_FORCE": "1"}), True,
      "CLICOLOR_FORCE forces it back on down a pipe, for `less -R`")
check(C.colour_enabled(stream=PIPE, env={"CLICOLOR_FORCE": "0"}), False,
      "and 0 forces nothing")
check(C.colour_enabled(stream=TTY,
                       env={"NO_COLOR": "1", "CLICOLOR_FORCE": "1"}), False,
      "NO_COLOR wins over the terminal and over the force alike")
check(C.colour_enabled(stream=TTY, env={"NO_COLOR": ""}), True,
      "an empty NO_COLOR is an unset one, per no-color.org")
check(C.colour_enabled(no_color=True, stream=TTY,
                       env={"CLICOLOR_FORCE": "1"}), False,
      "--no-color beats everything, being the one thing typed on purpose")
check(C.colour_enabled(env={}), sys.stdout.isatty(),
      "and the stream defaults to stdout")

closed = open(os.devnull)
closed.close()
check(C.colour_enabled(stream=closed, env={}), False,
      "a closed stream raises rather than answering, and is not a terminal")
check(C.colour_enabled(stream=object(), env={}), False,
      "nor is a stream with no isatty at all")

# Fixtures chosen to fire every branch of every painter: a reachable host, an
# unreachable one, and one campaign per STATE.
COLOUR_REPORTS = [
    {"host": "av2", "reachable": True, "hostname": "av2", "branch": "feat/x",
     "head": "abc1234", "dirty": False, "hidden": 0,
     "processes": [{"comm": "peredur", "profile": "journal-pilot-subject"}],
     "campaigns": [dict(done, profile="journal-pilot-subject", state="running",
                        branch="feat/x", binary_commit="abc1234")],
     "queue": [
         {"file": "001-journal-pilot-subject.toml", "campaign": "journal-pilot-subject", "state": "running",
          "phase": 1, "phases": 2, "attempts": 1, "max_attempts": 3,
          "seeds": "0-99", "updated": "2026-08-17T10:00:00"},
         {"file": "002-x.toml", "campaign": "x", "state": "queued", "phase": 0,
          "phases": 1, "attempts": 0, "max_attempts": 3, "seeds": "0-9",
          "updated": "2026-08-17T09:00:00"},
         {"file": "003-y.toml", "campaign": "y", "state": "failed", "phase": 0,
          "phases": 1, "attempts": 3, "max_attempts": 3, "seeds": "0-9",
          "updated": "2026-08-17T09:00:00", "last_error": "phase exited 3"},
         {"file": "004-z.toml", "error": "unknown key `job`"}]},
    {"host": "av3", "reachable": True, "hostname": "av3", "branch": "main",
     "head": "deadbee", "dirty": True, "hidden": 0, "processes": [],
     "campaigns": [
         dict(done, profile="probe", state="stuck", branch="feat/other",
              binary_commit="b093374", dirty_binary=True, rows_from_csv=True),
         dict(done, profile="muc", state="done", branch="main",
              binary_commit="deadbee"),
         dict(done, profile="wellsep", state="stalled", branch="main",
              binary_commit="deadbee")],
     "queue": []},
    dict(unreachable, host="av4"),
    dict(unreachable, host="av5", error="timed out after 45s"),
]

STAGE_ROWS = [["av2", "feat/x", "abc1234", "abc1234", "staged"],
              ["av3", "?", "?", "?", "stage failed"],
              ["av4", "feat/x", "abc1234", "abc1234", "refused"],
              ["av5", "feat/x", "abc1234", "abc1234", "not confirmed"],
              ["av6", "feat/x", "abc1234", "abc1234", "BINARY MISMATCH"],
              ["av7", "main", "deadbee", "deadbee", "would stage (--force)"]]

COLOUR_TABLES = [
    ("checkout", C.CHECKOUT_HEADERS, C.checkout_rows(COLOUR_REPORTS),
     C.checkout_paint),
    ("campaign", C.HEADERS, C.status_rows(COLOUR_REPORTS), C.status_paint),
    ("queue", C.QUEUE_HEADERS, C.queue_rows(COLOUR_REPORTS), C.queue_paint),
    ("stage", C.STAGE_HEADERS, STAGE_ROWS, C.stage_paint),
]

try:
    for name, headers, rows, paint in COLOUR_TABLES:
        C.set_colour(False)
        plain = C.render_table(rows, headers, paint)
        check_true("\x1b" not in plain,
                   f"the {name} table carries no escape with colour off")
        C.set_colour(True)
        painted = C.render_table(rows, headers, paint)
        check_true("\x1b" in painted,
                   f"the {name} table is actually coloured with colour on, so "
                   f"the comparison below is not vacuous")
        # The property that breaks: colour is decoration over a fixed layout,
        # so removing it must give back the layout unchanged -- padding,
        # rstripped line ends and all.
        check(strip_ansi(painted), plain,
              f"the {name} table's columns must not move when it is coloured")

    # Every state the two STATE columns can hold is painted, or the colour is
    # saying nothing about the reading it is meant to make findable.
    C.set_colour(True)
    for state in ("done", "running", "stuck", "stalled"):
        check_true("\x1b" in C.status_paint(0, C.HEADERS.index("STATE"),
                                            state, C.STYLE),
                   f"campaign STATE {state} is coloured")
    for state in C.QUEUE_STATES:
        check_true("\x1b" in C.queue_paint(0, C.QUEUE_HEADERS.index("STATE"),
                                           state, C.STYLE),
                   f"queue STATE {state} is coloured")
    # The two marks the legend explains are warnings, and only the mark is
    # painted: the branch name beside it is not the warning.
    branch = C.status_paint(0, C.HEADERS.index("BRANCH"), "feat/x!", C.STYLE)
    check(strip_ansi(branch), "feat/x!", "the ! keeps its cell's width")
    check_true(branch.startswith("feat/x\x1b"), "and only the ! is painted")
    binary = C.status_paint(0, C.HEADERS.index("BINARY"), "b093374*", C.STYLE)
    check_true(binary.startswith("b093374\x1b"), "same for the * on BINARY")

    # A painter is not called at all with colour off, so a table pays nothing
    # for having one.
    def loud(row, col, cell, style):
        raise AssertionError("painter called with colour off")

    C.set_colour(False)
    check(C.render_table([["a", "b"]], ["H1", "H2"], loud), "H1  H2\na   b",
          "a painter is skipped entirely when colour is off")

    # print_status is the whole of `status`, three tables and the notes, and
    # the same property has to hold over the lot of it.
    def status_text() -> str:
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            C.print_status(COLOUR_REPORTS)
        return buf.getvalue()

    C.set_colour(False)
    plain_status = status_text()
    C.set_colour(True)
    painted_status = status_text()
    check_true("\x1b" in painted_status, "print_status colours its tables")
    check(strip_ansi(painted_status), plain_status,
          "and the whole of `status` strips back to the uncoloured output")
finally:
    C.set_colour(False)

parser = C.build_parser()
for argv in (["status"], ["queue"], ["collect"], ["stage", "c"]):
    check(parser.parse_args(argv).no_color, False,
          f"`{argv[0]}` prints a table, so it takes --no-color")
    check(parser.parse_args(argv + ["--no-color"]).no_color, True,
          f"`{argv[0]} --no-color` turns it off by hand")
check_true(not hasattr(parser.parse_args(["tick", "--host", "av2"]),
                       "no_color"),
           "a verb that prints no table takes no such flag, and main() reads "
           "the flag with a default rather than assuming one")

# The wiring itself, through main(), which is the only thing that decides
# whether a real run is coloured. A stubbed verb reports what main set.
REAL_CMD_QUEUE = C.cmd_queue
SEEN: list = []


def colour_probe(args) -> int:
    SEEN.append(C.STYLE.enabled)
    return 0


C.cmd_queue = colour_probe
SAVED_ENV = {k: os.environ.pop(k) for k in ("NO_COLOR", "CLICOLOR_FORCE")
             if k in os.environ}
try:
    for argv, tty, want, why in [
            (["queue"], False, False,
             "a redirected `queue` is never coloured, whatever the terminal "
             "the run was started from"),
            (["queue"], True, True, "a terminal is"),
            (["queue", "--no-color"], True, False, "--no-color reaches main"),
            (["queue", "--json"], True, False,
             "and --json is never coloured, being parsed rather than read")]:
        SEEN.clear()
        old_argv, sys.argv = sys.argv, ["campaign.py", *argv]
        try:
            with contextlib.redirect_stdout(FakeStream(tty)):
                with contextlib.suppress(SystemExit):
                    C.main()
        finally:
            sys.argv = old_argv
        check(SEEN, [want], why)
finally:
    C.cmd_queue = REAL_CMD_QUEUE
    os.environ.update(SAVED_ENV)
    C.set_colour(False)


# ── The hosts file ────────────────────────────────────────────────────────────
#
# No host is named in code. The hosts on offer, how ssh reaches them and where
# their checkouts sit come from one file per machine, so a week with two lab
# hosts instead of three changes that file and nothing else.

importlib.reload(C)
use_hosts(LAB_HOSTS)

check_true(not hasattr(C, "HOSTS"), "campaign.py keeps no built-in host list")
check_true(not hasattr(merge, "REMOTE_ROOT"),
           "nor a hard-coded checkout path in merge_experiments.py")
check(C.host_names(), ["av1", "av2", "av3"], "the hosts come from the file")
check(C.source_root("av2"), "av2:/home/benandrew/projects/counter",
      "a host's ssh alias defaults to its table name")
check(C.source_path("av3"), "/home/benandrew/projects/counter",
      "and its checkout is the file's root")
check(C.source_root(C.LOCAL), str(C.REPO_ROOT),
      "the local checkout needs no table")
use_hosts('[lab-a]\nssh = "lab-a.example"\nroot = "/srv/peredur/"\n'
          'confine = { cpus = "0-7", memory_max = "8G" }\n')
check(C.source_root("lab-a"), "lab-a.example:/srv/peredur",
      "an explicit ssh alias and root are used as written, less a trailing /")
check(C.ssh_alias("lab-a"), "lab-a.example", "and ssh is handed the alias")
check(C.load_hosts()["lab-a"]["confine"], {"cpus": "0-7", "memory_max": "8G"},
      "a host's confine is part of its table")

missing_file = HOSTS_DIR / "absent.toml"
os.environ["PEREDUR_HOSTS_FILE"] = str(missing_file)
got = ""
try:
    C.host_names()
except C.HostsError as exc:
    got = str(exc)
check_true(str(missing_file) in got and "[av2]" in got and "root =" in got,
           f"a missing hosts file names its path and shows an example: {got!r}")
check_true(isinstance(C.HostsError("x"), C.CampaignError),
           "and is a CampaignError, so every verb reports it as one")
buffer = io.StringIO()
with contextlib.redirect_stdout(buffer):
    code = C.cmd_status(argparse.Namespace(host=None, campaign=None,
                                           no_plan=True, all=False,
                                           json=False))
check((code, "no hosts file" in buffer.getvalue()), (2, True),
      "status with no hosts file stops and says why")
os.environ.pop("PEREDUR_HOSTS_FILE")
check(C.hosts_file(), Path("~/.config/peredur/hosts.toml").expanduser(),
      "without the variable the file is ~/.config/peredur/hosts.toml")

for text, want, why in (
        ('[av2]\nroot = "relative/path"\n', "absolute path", "a relative root"),
        ('[av2]\nssh = "av2"\n', "root must be", "a host with no root"),
        ('[av2]\nroot = "/x"\nuser = "me"\n', "unknown key(s) user",
         "an unknown key"),
        ('[av2]\nroot = "/x"\nconfine = { cpus = "0-15:2" }\n',
         "not a CPU or a LOW-HIGH range", "a confine the declaration refuses"),
        ('[av2]\nroot = "/x"\nconfine = { memory_max = "0G" }\n', "is zero",
         "a zero memory cap"),
        ('[local]\nroot = "/x"\n', "this checkout", "the reserved name local"),
        ('', "declares no host", "an empty file"),
        ('av2 = "/x"\n', "must be a table", "a host that is not a table")):
    use_hosts(text)
    got = ""
    try:
        C.load_hosts()
    except C.HostsError as exc:
        got = str(exc)
    check_true(want in got, f"{why} is refused with {want!r} ({got!r})")
use_hosts(LAB_HOSTS)

# --host is checked against the file, not against a list in the parser.
parser = C.build_parser()
check(parser.parse_args(["queue", "--host", "av1"]).host, "av1",
      "a host in the file is accepted")
check(parser.parse_args(["queue", "--host", "local"]).host, "local",
      "and so is the local checkout")
with contextlib.redirect_stderr(io.StringIO()) as err_buffer:
    with contextlib.suppress(SystemExit):
        parser.parse_args(["queue", "--host", "av9"])
check_true("unknown host 'av9'" in err_buffer.getvalue()
           and "av1, av2, av3" in err_buffer.getvalue(),
           f"an unknown host is refused, naming the file's: "
           f"{err_buffer.getvalue()!r}")
use_hosts('[av2]\nroot = "/x"\n')
with contextlib.redirect_stderr(io.StringIO()) as err_buffer:
    with contextlib.suppress(SystemExit):
        C.build_parser().parse_args(["queue", "--host", "av1"])
check_true("unknown host 'av1'" in err_buffer.getvalue(),
           "and a host is known only while the file lists it")
check(C.hosts_or_all(None), ["av2"],
      "status, queue and collect with no --host take every host in the file")
use_hosts(LAB_HOSTS)
check_true(C.build_parser().parse_args(
    ["tick", "--host", "nowhere"]).host == "nowhere",
    "tick --host is not checked: a lab host need not have a hosts file")

# ── Archived declarations ─────────────────────────────────────────────────────
#
# The journal campaign's declarations must load from the current code. An
# older declaration loads only from the commit its provenance records.
archived = sorted((C.REPO_ROOT / "experiments").glob("*journal*/campaign.toml"))
check_true(len(archived) >= 4, "the journal declarations are found")
for path in archived:
    try:
        C.load_campaign(path.parent.name)
    except C.CampaignError as exc:
        # A profile defined only on the campaign's own branch is not this
        # test's business; a host the file lacks would be.
        if "defines no profile" not in str(exc):
            fail(f"archived declaration {path.parent.name} no longer loads: "
                 f"{exc}")

# ── Declarations that name no host ────────────────────────────────────────────

seeds_root = Path(tempfile.mkdtemp(prefix="campaign-seeds-"))
try:
    SEEDS_DECL = """
name = "split"
branch = "feat/split"
build = "true"
seeds = "0-9"

[[phases]]
name = "small"
profile = "journal-subject"
jobs = 2

[[phases]]
name = "large"
profile = "journal-pilot-subject"
seeds = "0-3"
jobs = 1
confine = { cpus = "0-3" }

[[phases]]
name = "again"
profile = "journal-subject"
jobs = 1
"""
    write_declaration(seeds_root, "split", SEEDS_DECL)
    use_hosts(LAB_HOSTS + 'confine = { cpus = "0-15", memory_max = "24G" }\n')
    split_campaign = C.load_campaign("split", seeds_root)
    check([p["seeds"] for p in split_campaign["phases"]],
          [list(range(10)), [0, 1, 2, 3], list(range(10))],
          "each phase states its seeds, the top-level seeds being the default")
    check(C.confine_prefix(split_campaign["phases"][0], "av3", "u")[-3:],
          ["taskset", "-c", "0-15"], "confine comes from the hosts file")
    check(C.confine_prefix(split_campaign["phases"][0], "av2", "u"), [],
          "for the host it names only")
    check(C.confine_prefix(split_campaign["phases"][1], "av3", "u"),
          ["taskset", "-c", "0-3"],
          "and a phase's flat confine replaces it on whichever host runs it")

    for extra, want, why in (
            ('hosts = { av2 = "0-9" }\n', "unknown key(s) hosts",
             "a top-level hosts table"),
            ('confine = { av2 = { cpus = "0-3" } }\n', "unknown key(s) confine",
             "a top-level confine, which lives in the hosts file")):
        got = declaration_error(seeds_root, "split", extra + SEEDS_DECL)
        check_true(want in got, f"{why} is refused by name ({got!r})")
    got = declaration_error(seeds_root, "split", SEEDS_DECL.replace(
        'seeds = "0-9"\n', ""))
    check_true("needs seeds" in got,
               f"a run phase with no seeds and no default is refused ({got!r})")
    got = declaration_error(seeds_root, "split", SEEDS_DECL.replace(
        'seeds = "0-3"', 'hosts = { av2 = "0-3" }'))
    check_true("names no host" in got,
               f"a seeded phase naming a host is refused ({got!r})")
    got = declaration_error(seeds_root, "split", SEEDS_DECL.replace(
        'seeds = "0-3"', 'seeds = "3-0"'))
    check_true("backwards" in got, f"a phase's seeds are checked ({got!r})")

    # The unseeded kinds keep their host-keyed keys, checked against the file.
    got = declaration_error(seeds_root, "split", """
name = "split"
branch = "feat/split"
[[phases]]
kind = "fingerprint"
subjects = "s-{host}.txt"
members = "m"
work = "w"
out = "o-{host}"
hosts = ["av2", "av7"]
""")
    check_true("unknown host(s) av7" in got,
               f"a fingerprint phase's hosts are checked against the file ({got!r})")
    write_declaration(seeds_root, "split", """
name = "split"
branch = "feat/split"
[[phases]]
kind = "fingerprint"
subjects = "s-{host}.txt"
members = "m"
work = "w"
out = "o-{host}"
hosts = ["av2"]
""")
    check(C.load_campaign("split", seeds_root)["phases"][0]["hosts"], ["av2"],
          "and kept as written when they are known")
    check(C.load_campaign("split", seeds_root, known=None)["phases"][0]["hosts"],
          ["av2"], "a tick, which checks no name, reads the same phase")

    # ── The split ─────────────────────────────────────────────────────────────
    write_declaration(seeds_root, "split", SEEDS_DECL)
    split_campaign = C.load_campaign("split", seeds_root)
    two = C.plan_split(split_campaign, ["av3", "av2"])
    check(two["av3"], [[0, 1, 2, 3, 4], [0, 1, 2, 3], [0, 1, 2, 3, 4]],
          "the default split is contiguous, in the order the hosts are given")
    check(two["av2"], [[5, 6, 7, 8, 9], [], [5, 6, 7, 8, 9]],
          "and one seed -> host map serves every phase, so a seed runs on one "
          "host")
    three = C.plan_split(split_campaign, ["av1", "av2", "av3"])
    check([len(three[h][0]) for h in ("av1", "av2", "av3")], [4, 3, 3],
          "near-equal blocks, the first hosts taking the remainder")
    every = sorted(s for h in three for s in three[h][0])
    check(every, list(range(10)), "and every seed goes to exactly one host")
    given = C.plan_split(split_campaign, ["av2", "av3"],
                         C.parse_split_arg("av2=0-2,8,av3=3-7,9"))
    check((given["av2"][0], given["av3"][0]), ([0, 1, 2, 8], [3, 4, 5, 6, 7, 9]),
          "--split states the map, a host taking a comma-separated range")
    for text, want in (("av2=0-5,av3=5-9", "to both av2 and av3"),
                       ("av2=0-4,av3=6-9", "on no host (5)"),
                       ("av2=0-4,av3=5-10", "no phase of split declares"),
                       ("av2=0-9,av1=", "non-empty string")):
        got = ""
        try:
            C.plan_split(split_campaign, ["av2", "av3"]
                         if "av1" not in text else ["av2", "av1"],
                         C.parse_split_arg(text))
        except C.CampaignError as exc:
            got = str(exc)
        check_true(want in got, f"--split {text} is refused ({got!r})")
    got = ""
    try:
        C.plan_split(split_campaign, ["av2"], C.parse_split_arg("av2=0-9,av3=")
                     if False else {"av2": list(range(10)), "av3": []})
    except C.CampaignError as exc:
        got = str(exc)
    check_true("must name the same hosts" in got,
               f"--split and --host must agree ({got!r})")
    tiny = dict(split_campaign, phases=[dict(split_campaign["phases"][0],
                                             seeds=[0])])
    got = ""
    try:
        C.plan_split(tiny, ["av2", "av3"])
    except C.CampaignError as exc:
        got = str(exc)
    check_true("av3 would take no seed" in got,
               f"more hosts than seeds is refused ({got!r})")
    got = ""
    try:
        C.campaign_hosts(split_campaign, [])
    except C.CampaignError as exc:
        got = str(exc)
    check_true("names no host; pass --host" in got,
               f"enqueue and stage need at least one --host ({got!r})")
    check(C.campaign_hosts(split_campaign, ["av3", "av2", "av3"]),
          ["av3", "av2"], "in the order given, each once")

    entry = C.new_entry(split_campaign, "av3", 3, "c" * 40, two)
    check((entry["seeds"], entry["phase_seeds"], entry["hosts"]),
          ("0-4", ["0-4", "0-3", "0-4"], ["av3", "av2"]),
          "the entry freezes its host's share phase by phase")
    check(entry["confine"], {"cpus": "0-15", "memory_max": "24G"},
          "with the host's confine from the hosts file")
    check(entry["remotes"]["av2"]["root"], "/home/benandrew/projects/counter",
          "and every named host's address, for a tick with no hosts file")
    check(C.parse_toml(C.dump_toml(C.entry_body(entry)))["remotes"],
          entry["remotes"], "all of which survive the entry's TOML")
    ran = C.entry_phase(split_campaign, split_campaign["phases"][0],
                        {"host": "av3", "confine": {"cpus": "8-9"}})
    check(C.confine_prefix(ran, "av3", "u"), ["taskset", "-c", "8-9"],
          "a tick takes the confine the entry froze, not the file's")
    ran = C.entry_phase(split_campaign, split_campaign["phases"][1],
                        {"host": "av3", "confine": {"cpus": "8-9"}})
    check(C.confine_prefix(ran, "av3", "u"), ["taskset", "-c", "0-3"],
          "unless the phase overrides it")
finally:
    use_hosts(LAB_HOSTS)
    shutil.rmtree(seeds_root, ignore_errors=True)


# ── enqueue, tick, reassign and collect, end to end ───────────────────────────

flow_root = Path(tempfile.mkdtemp(prefix="campaign-flow-"))
REAL = {name: getattr(C, name) for name in (
    "run_shell", "source_path", "local_processes", "REPO_ROOT", "RUNNER_CMD")}
try:
    FLOW_DECL = """
name = "flow"
branch = "feat/flow"
build = "true"
seeds = "0-5"
phases = [ { profile = "journal-subject", jobs = 1 } ]
"""
    repo = flow_root / "checkout"
    make_repo(repo, "flow", FLOW_DECL, "feat/flow")
    git(repo, "checkout", "-q", "feat/flow")
    binary = repo / C.PEREDUR_BINARY
    binary.parent.mkdir(parents=True, exist_ok=True)
    binary.write_text(FAKE_BINARY)
    binary.chmod(0o755)
    cfg = repo / C.profile_configs_dir("journal-subject") / "d" / "x.toml"
    cfg.parent.mkdir(parents=True, exist_ok=True)
    cfg.write_text("generations = 1\n")
    stub_dir = flow_root / "stub"
    stub_dir.mkdir()
    (stub_dir / "stub_runner.py").write_text(STUB_RUNNER)
    flow_calls = stub_dir / "calls.txt"
    # Two hosts, both this machine's one checkout and one queue.
    use_hosts(f'[h1]\nroot = "{repo}"\n[h2]\nroot = "{repo}"\n'
              f'confine = {{ cpus = "0" }}\n')
    C.REPO_ROOT = repo
    C.RUNNER_CMD = f"{sys.executable} {stub_dir / 'stub_runner.py'}"
    C.source_path = lambda host: str(repo)
    C.local_processes = lambda: []
    DOWN: set = set()

    def flow_shell(host, script, timeout=C.SSH_TIMEOUT_S):
        if host in DOWN:
            return None, "ssh: connect to host h1: No route to host"
        return REAL["run_shell"](C.LOCAL, script, timeout)

    C.run_shell = flow_shell

    def enqueue(**kwargs):
        base = {"campaign": "flow", "host": ["h1", "h2"], "split": None,
                "max_attempts": 3, "again": False, "dry_run": False}
        base.update(kwargs)
        buffer = io.StringIO()
        with contextlib.redirect_stdout(buffer):
            code = C.cmd_enqueue(argparse.Namespace(**base))
        return code, buffer.getvalue()

    code, printed = enqueue(host=None)
    check((code, "names no host" in printed), (2, True),
          "enqueue needs at least one --host")
    code, printed = enqueue(dry_run=True)
    check(code, 0, f"a dry-run enqueue plans the split: {printed}")
    check_true("h1" in printed and "0-2" in printed and "3-5" in printed,
               "and prints it")
    check_true(not C.queue_entries(repo)
               and not C.assignment_path("flow").exists(),
               "writing no entry and no record")
    # Both stub hosts share one queue, so the second entry needs --again.
    code, printed = enqueue(again=True)
    check(code, 0, f"enqueue over two hosts: {printed}")
    entries = {e["host"]: e for e in C.queue_entries(repo)}
    check((entries["h1"]["phase_seeds"], entries["h2"]["phase_seeds"]),
          (["0-2"], ["3-5"]), "each entry freezes its host's block")
    check(entries["h2"]["confine"], {"cpus": "0"},
          "and its host's confine from the file")
    record = C.read_assignment("flow")
    check(record["enqueue"][0]["phase_seeds"], {"h1": ["0-2"], "h2": ["3-5"]},
          "the split is recorded beside campaign.toml")
    check(set(record["enqueue"][0]["entries"]), {"h1", "h2"},
          "with the entry each host was given")

    # A tick on a host with no hosts file runs its entry off the frozen facts.
    os.environ["PEREDUR_HOSTS_FILE"] = str(HOSTS_DIR / "absent.toml")
    buffer = io.StringIO()
    with contextlib.redirect_stdout(buffer):
        code = C.cmd_tick(argparse.Namespace(
            host="h1", root=str(repo), lock=str(flow_root / "lock"),
            dry_run=False, no_stage=False))
    check(code, 0, f"a tick needs no hosts file: {buffer.getvalue()}")
    check_true("--seeds 0 1 2" in flow_calls.read_text(),
               "and runs its host's frozen seeds")
    use_hosts(f'[h1]\nroot = "{repo}"\n[h2]\nroot = "{repo}"\n')

    def reassign(**kwargs):
        base = {"campaign": "flow", "source": "h1", "target": "h2",
                "max_attempts": 3, "dry_run": False}
        base.update(kwargs)
        buffer = io.StringIO()
        with contextlib.redirect_stdout(buffer):
            code = C.cmd_reassign(argparse.Namespace(**base))
        return code, buffer.getvalue()

    # h1 answers: its entry is cancelled and its progress read. The progress
    # probe is the runner's own plan per seed, stubbed here: seed 0 is done.
    def progress_shell(host, script, timeout=C.SSH_TIMEOUT_S):
        if "##SEED" in script:
            return ("##SEED 0\n##PLAN 4 result rows, 4 already done; 0 runs\n"
                    "##SEED 1\n##PLAN 4 result rows, 1 already done; 3 runs\n"
                    "##SEED 2\n##END\n"), None
        return flow_shell(host, script, timeout)

    C.run_shell = progress_shell
    h1_entry = entries["h1"]["file"]
    # The entry ran phase 0 above, so reset it to be mid-phase.
    e = [x for x in C.queue_entries(repo) if x["file"] == h1_entry][0]
    e.update({"state": "queued", "phase": 0})
    C.write_entry(e["path"], e)
    code, printed = reassign(dry_run=True)
    check(code, 0, f"a dry-run reassign reads and reports: {printed}")
    check_true("1-2" in printed and "would queue" in printed,
               "the seeds h1 had not finished")
    check(len(C.queue_entries(repo)), 2, "and writes nothing")
    code, printed = reassign()
    check(code, 0, f"reassign from a host that answers: {printed}")
    after = {x["file"]: x for x in C.queue_entries(repo)}
    check(after[h1_entry]["state"], "cancelled", "the old entry is cancelled")
    moved = [x for x in after.values() if x.get("reassigned_from")]
    check(len(moved), 1, "one new entry")
    check((moved[0]["host"], moved[0]["phase_seeds"], moved[0]["commit"],
           moved[0]["reassigned_progress"]),
          ("h2", ["1-2"], entries["h1"]["commit"], "read"),
          "on h2, with the unfinished seeds, at the old entry's commit")
    move = C.read_assignment("flow")["reassign"][0]
    check((move["from"], move["to"], move["seeds"], move["targets"]),
          ("h1", "h2", "1-2",
           [{"csv": C.Path(C.R.PROFILES["journal-subject"]["results_csv"])
             .name, "seeds": "1-2"}]),
          "and the move is recorded with the CSV collect must filter")

    # h2 has gone away now: its seeds cannot be read, so every one moves,
    # from the record of the enqueue and the move it received.
    C.run_shell = flow_shell
    DOWN.add("h2")
    code, printed = reassign(source="h2", target="h1")
    check(code, 0, f"reassign from a host that cannot be reached: {printed}")
    check_true("cannot be reached" in printed and "every seed" in printed,
               "says it moves every seed, and why")
    moved = [x for x in C.queue_entries(repo)
             if x.get("reassigned_from") == "h2"]
    check(moved[0]["phase_seeds"] if moved else None, ["1-5"],
          "its enqueued block plus the seeds moved to it")
    check(moved[0]["reassigned_progress"] if moved else None, "unreachable",
          "and the entry says the progress was not read")
    DOWN.clear()

    # A reassigned entry skips a phase that is not split by seed.
    skip = {"reassigned_from": "h1", "host": "h2", "phase": 0, "file": "x.toml",
            "path": flow_root / "x.toml", "state": "queued"}
    cmp_phase = {"kind": "compare", "name": "cmp", "hosts": None}
    with contextlib.redirect_stdout(io.StringIO()):
        C.tick_unseeded_phase(skip, {"phases": [cmp_phase]}, cmp_phase, 0,
                             repo, argparse.Namespace(dry_run=False))
    check((skip["state"], "reassigned entry" in skip["log"][-1]),
          ("done", True), "a reassigned entry skips an unseeded phase")

    # A seed moves with every seeded phase it is held in. h1 finished its
    # run phase on seeds 0-2 and is on the aurus phase, where seed 1 is
    # unfinished: seed 1 moves in both phases, so its AuRUS run and its
    # PEREDUR runs stay on one host, and seeds 0 and 2 stay in both.
    pair = {"phases": [{"kind": "run", "name": "subject"},
                       {"kind": "aurus", "name": "aurus-subject",
                        "subjects": "s.txt", "out": "o"},
                       {"kind": "analysis", "name": "screen"}]}
    check(C.seeds_to_move(pair, [{0, 1, 2}, {0, 1, 2}, set()], {1}),
          [[1], [1], []],
          "reassign moves a seed's phases together, finished ones too")
    pair_entry = {"file": "p.toml", "state": "running", "phase": 1,
                  "phase_seeds": ["0-2", "0-2", ""]}
    real_shell = C.run_shell
    C.run_shell = lambda host, script, timeout=0: (
        "##SEED 0\n##RUNS 2\n##CURVES 2\n##SEED 1\n##RUNS 2\n##CURVES 1\n"
        "##SEED 2\n##RUNS 2\n##CURVES 2\n##END\n", None)
    try:
        left = C.unfinished_seeds("h1", "/x", pair, [pair_entry])
    finally:
        C.run_shell = real_shell
    check((left, C.seeds_to_move(pair, [{0, 1, 2}, {0, 1, 2}, set()], left)),
          ({1}, [[1], [1], []]),
          "a seed unfinished in the aurus phase alone leaves with its runs")

    # collect keeps h2's rows of the moved seeds and drops h1's.
    dest = flow_root / "dest"
    for name in ("h1", "h2"):
        (flow_root / name / "experiments").mkdir(parents=True)
    write_csv(flow_root / "h1" / "experiments" / "results-fixture.csv",
              [row(0), row(1, commit="old")])
    write_csv(flow_root / "h2" / "experiments" / "results-fixture.csv",
              [row(1, commit="new"), row(3)])
    (dest / "experiments" / "flow").mkdir(parents=True)
    C.REPO_ROOT = dest
    C.source_root = lambda host: str(flow_root / host)
    real_merge_root = merge.REPO_ROOT
    merge.REPO_ROOT = dest
    merged = dest / "experiments" / "results-fixture.csv"
    try:
        # A collect before the move was recorded took h1's row for seed 1.
        with contextlib.redirect_stdout(io.StringIO()):
            C.cmd_collect(collect_args(no_results=True, results_dir=None))
        check({r["seed"]: r["commit"] for r in merge.read_rows(merged)[1]}
              ["1"], "old", "without the record, the first copy wins")
        C.append_assignment("flow", "reassign", {
            "from": "h1", "to": "h2", "seeds": "1",
            "targets": [{"csv": "results-fixture.csv", "seeds": "1"}]})
        buffer = io.StringIO()
        with contextlib.redirect_stdout(buffer):
            code = C.cmd_collect(collect_args(no_results=True,
                                              results_dir=None))
        printed = buffer.getvalue()
        check(code, 0, f"a collect over a recorded move verifies: {printed}")
        check({r["seed"]: r["commit"] for r in merge.read_rows(merged)[1]},
              {"0": "aaaaaaa", "1": "new", "3": "aaaaaaa"},
              "the moved seed's row is h2's, local copy included")
        check_true("dropped 1 row(s) of h1's" in printed
                   and "1 local row(s) replaced by h2's" in printed,
                   "and collect says what it dropped")
        check_true("overlap" not in printed, "so the hosts no longer overlap")

    finally:
        merge.REPO_ROOT = real_merge_root
finally:
    for name, value in REAL.items():
        setattr(C, name, value)
    importlib.reload(C)
    use_hosts(LAB_HOSTS)
    shutil.rmtree(flow_root, ignore_errors=True)
    shutil.rmtree(HOSTS_DIR, ignore_errors=True)


# ── aurus phases ──────────────────────────────────────────────────────────────
#
# AuRUS over a committed subject list, split by seed like a run phase, with
# the AuRUS checkout taken from the hosts file. PEREDUR_AURUS_CMD's stand-in,
# C.AURUS_CMD here, records its arguments and runs nothing.

aurus_root_dir = Path(tempfile.mkdtemp(prefix="campaign-aurus-"))
HOSTS_DIR.mkdir(exist_ok=True)
REAL = {name: getattr(C, name) for name in (
    "run_shell", "source_path", "local_processes", "REPO_ROOT", "AURUS_CMD")}
try:
    AURUS_DECL = """
name = "aurus-x"
branch = "feat/aurus-x"
build = "true"
seeds = "0-3"

[[phases]]
kind = "aurus"
name = "baseline"
subjects = "experiments/aurus-x/subjects.txt"
out = "experiments/aurus-x-out"
only_inputs_a = false
aurus_commit = "e1cfadf"
gato = 60
"""
    use_hosts('[h1]\nroot = "/x"\naurus = "~/tools/aurus"\n'
              'confine = { cpus = "0-3" }\n[h2]\nroot = "/x"\n')
    write_declaration(aurus_root_dir, "aurus-x", AURUS_DECL)
    loaded = C.load_campaign("aurus-x", aurus_root_dir)
    phase = loaded["phases"][0]
    check((phase["kind"], phase["seeds"], phase["gato"], phase["jobs"],
           phase["only_inputs_a"]), ("aurus", [0, 1, 2, 3], 60, 10, False),
          "an aurus phase loads with its seeds, budgets and defaults")
    got = declaration_error(aurus_root_dir, "aurus-x", AURUS_DECL.replace(
        "only_inputs_a = false\n", ""))
    check_true("only_inputs_a = true or false" in got,
               f"an aurus phase must state only_inputs_a ({got!r})")
    got = declaration_error(aurus_root_dir, "aurus-x", AURUS_DECL.replace(
        'subjects = "experiments/aurus-x/subjects.txt"\n', ""))
    check_true("needs subjects" in got, f"and its subject list ({got!r})")
    got = declaration_error(aurus_root_dir, "aurus-x", AURUS_DECL.replace(
        "gato = 60", "aurus_root = \"/x\""))
    check_true("unknown key(s) aurus_root" in got,
               f"the AuRUS checkout is not the declaration's ({got!r})")
    use_hosts('[h1]\nroot = "/x"\naurus = "tools/aurus"\n')
    got = ""
    try:
        C.load_hosts()
    except C.HostsError as exc:
        got = str(exc)
    check_true("absolute or under ~/" in got,
               f"a relative aurus path in the hosts file is refused ({got!r})")
    use_hosts('[h1]\nroot = "/x"\naurus = "~/tools/aurus"\n'
              'confine = { cpus = "0-3" }\n[h2]\nroot = "/x"\n')

    split = C.plan_split(loaded, ["h1", "h2"])
    check((split["h1"], split["h2"]), ([[0, 1]], [[2, 3]]),
          "its seeds are split like a run phase's")
    entry = C.new_entry(loaded, "h1", 3, "c" * 40, split)
    check(entry["remotes"]["h1"].get("aurus"), "~/tools/aurus",
          "the entry freezes the host's AuRUS checkout")
    ran = C.entry_phase(loaded, phase, entry)
    command = C.phase_command(ran, [0, 1], "h1", C.confine_prefix(
        ran, "h1", "u"))
    check_true(command.startswith("taskset -c 0-3 " + C.AURUS_CMD),
               f"the phase runs aurus_campaign.py under the confine: {command}")
    for want in ("--subjects experiments/aurus-x/subjects.txt",
                 "--out experiments/aurus-x-out", "--gato 60", "--jobs 10",
                 "--aurus-root '~/tools/aurus'", "--aurus-commit e1cfadf",
                 "--manifest experiments/compare-manifests/aurus-x.baseline"
                 ".json", "--seeds 0 1"):
        check_true(want in command, f"with {want}: {command}")
    check_true("--only-inputs-a" not in command,
               "and -onlyInputsA only where the phase asks for it")
    ran = C.entry_phase(loaded, phase, dict(entry, remotes={}))
    check_true("--aurus-root" not in C.phase_command(ran, [0], "h1"),
               "a host with no aurus key leaves it to $PEREDUR_AURUS_ROOT")

    # Status reads the phase from its manifest, like a fingerprint phase.
    record = C.campaigns_from_phase_manifests([{
        "file": "experiments/compare-manifests/aurus-x.baseline.json",
        "kind": "aurus", "out": "experiments/aurus-x-out/aurus_results.csv",
        "planned": 8, "hostname": "h1", "git": {"branch": "b", "head": "h"},
        "started": "2026-12-14T10:00:00+00:00"}])[0]
    check((record["label"], record["rows_planned"]),
          ("aurus:aurus-x.baseline", 8),
          "status shows an aurus phase as aurus:<campaign>.<phase>, against "
          "its planned runs")
    script = C.detail_script("/x", [record])
    check_true("CSVROWS" in script and "aurus_results.csv" in script,
               "and counts its rows from the CSV")
    procs = C.live_processes([
        "python3 scripts/aurus_campaign.py --subjects s --manifest "
        "experiments/compare-manifests/aurus-x.baseline.json"])
    check_true(len(procs) == 1 and C.claims_campaign(procs[0], record),
               f"and a live aurus_campaign.py is the phase's: {procs}")

    # reassign reads an aurus seed as finished when every subject has a row.
    progress_dir = aurus_root_dir / "progress"
    (progress_dir / "experiments/aurus-x").mkdir(parents=True)
    (progress_dir / "experiments/aurus-x/subjects.txt").write_text(
        "# two subjects\na/spec.tlsf\n\nb/spec.tlsf\n")
    (progress_dir / "experiments/aurus-x-out").mkdir(parents=True)
    (progress_dir / "experiments/aurus-x-out/aurus_results.csv").write_text(
        "subject,seed,aurus_commit\na,0,e\nb,0,e\na,1,e\n")
    answer, err = REAL["run_shell"](C.LOCAL, C.seed_progress_script(
        str(progress_dir), phase, [0, 1, 2]))
    check(C.parse_seed_progress(answer or ""), {0: True, 1: False, 2: False},
          f"an aurus seed is done when every subject has its row ({err})")
    check(C.reassign_targets(loaded, [{1, 2}]),
          [{"outputs": "aurus-x-out", "seeds": "1-2"}],
          "and a move records the output tree collect --outputs filters")

    # collect --outputs drops the old host's rows of a moved seed.
    C.REPO_ROOT = aurus_root_dir
    (aurus_root_dir / "experiments/aurus-x/assignment.toml").write_text(
        '[[reassign]]\nfrom = "h1"\nto = "h2"\nseeds = "1"\n'
        'targets = [ { outputs = "aurus-x-out", seeds = "1" } ]\n')
    pulled = aurus_root_dir / "experiments/aurus-x-out/h1"
    pulled.mkdir(parents=True)
    (pulled / "aurus_results.csv").write_text(
        "subject,seed,outcome\na,0,none\na,1,killed\n")
    with contextlib.redirect_stdout(io.StringIO()) as printed:
        C.apply_output_moves("aurus-x-out", ["h1", "h2"])
    check((pulled / "aurus_results.csv").read_text().splitlines(),
          ["subject,seed,outcome", "a,0,none"],
          "collect --outputs drops the old host's rows of a moved aurus seed")
    check_true("dropped 1 row(s)" in printed.getvalue(), "and says so")

    # End to end: enqueue on two hosts, then a tick on one with no hosts file.
    repo = aurus_root_dir / "checkout"
    make_repo(repo, "aurus-x", AURUS_DECL, "feat/aurus-x")
    git(repo, "checkout", "-q", "feat/aurus-x")
    binary = repo / C.PEREDUR_BINARY
    binary.parent.mkdir(parents=True, exist_ok=True)
    binary.write_text(FAKE_BINARY)
    binary.chmod(0o755)
    stub_dir = aurus_root_dir / "stub"
    stub_dir.mkdir()
    (stub_dir / "stub_runner.py").write_text(STUB_RUNNER)
    use_hosts(f'[h1]\nroot = "{repo}"\naurus = "~/tools/aurus"\n'
              f'[h2]\nroot = "{repo}"\n')
    C.REPO_ROOT = repo
    C.AURUS_CMD = f"{sys.executable} {stub_dir / 'stub_runner.py'}"
    C.source_path = lambda host: str(repo)
    C.local_processes = lambda: []
    C.run_shell = lambda host, script, timeout=C.SSH_TIMEOUT_S: REAL[
        "run_shell"](C.LOCAL, script, timeout)
    with contextlib.redirect_stdout(io.StringIO()) as printed:
        code = C.cmd_enqueue(argparse.Namespace(
            campaign="aurus-x", host=["h1", "h2"], split=None,
            max_attempts=1, again=True, dry_run=False))
    check(code, 0, f"an aurus campaign enqueues: {printed.getvalue()}")
    os.environ["PEREDUR_HOSTS_FILE"] = str(HOSTS_DIR / "absent.toml")
    tick = argparse.Namespace(host="h1", root=str(repo),
                              lock=str(aurus_root_dir / "lock"),
                              dry_run=False, no_stage=False)
    with contextlib.redirect_stdout(io.StringIO()) as printed:
        code = C.cmd_tick(tick)
    first = [e for e in C.queue_entries(repo) if e["host"] == "h1"][0]
    check((first["state"], "no subject list" in first["last_error"]),
          ("failed", True),
          f"a tick refuses an aurus phase whose subject list is missing "
          f"({first['last_error']!r})")
    check_true(not (stub_dir / "calls.txt").exists(), "and runs nothing")
    first.update({"state": "queued", "attempts": 0, "last_error": ""})
    C.write_entry(first["path"], first)
    listing = repo / "experiments/aurus-x/subjects.txt"
    listing.write_text("examples/x/spec.tlsf\n")
    git(repo, "add", "-A")
    git(repo, "commit", "-q", "--no-verify", "-m", "subjects")
    git(repo, "push", "-q", "origin", "feat/aurus-x")
    first["commit"] = git(repo, "rev-parse", "HEAD")
    C.write_entry(first["path"], first)
    with contextlib.redirect_stdout(io.StringIO()) as printed:
        code = C.cmd_tick(tick)
    calls = (stub_dir / "calls.txt").read_text() if (
        stub_dir / "calls.txt").exists() else ""
    check(code, 0, f"a tick runs the aurus phase: {printed.getvalue()}")
    check_true("--aurus-root ~/tools/aurus" in calls
               and calls.rstrip().endswith("--seeds 0 1"),
               f"with the host's AuRUS and its seeds, and no hosts file: "
               f"{calls!r}")
finally:
    for name, value in REAL.items():
        setattr(C, name, value)
    use_hosts(LAB_HOSTS)
    shutil.rmtree(aurus_root_dir, ignore_errors=True)
    shutil.rmtree(HOSTS_DIR, ignore_errors=True)


# ── Declared measures ─────────────────────────────────────────────────────────
#
# Every measure the paper reports is declared with what produces it, and
# `arm_configs.py check --final` refuses a measure with no producing phase, so
# the final campaign cannot launch with a table cell nothing fills.

measures_root = Path(tempfile.mkdtemp(prefix="campaign-measures-"))
HOSTS_DIR.mkdir(exist_ok=True)
use_hosts(LAB_HOSTS)
try:
    MEASURES_DECL = """
name = "m-x"
branch = "feat/m-x"
seeds = "0-1"

[[phases]]
kind = "aurus"
name = "aurus-x"
subjects = "s.txt"
out = "o"
only_inputs_a = true

[measures.found-repair-rate]
languages = ["tlsf"]
corpora = ["subject"]
phase = "aurus-x"
script = "reduce.py"
output = "runs.csv"

[measures.strength]
languages = ["tlsf", "spectra"]
corpora = ["subject"]
"""
    write_declaration(measures_root, "m-x", MEASURES_DECL)
    loaded = C.load_campaign("m-x", measures_root, known=None)
    check(loaded["measures"]["found-repair-rate"],
          {"languages": ["tlsf"], "corpora": ["subject"], "phase": "aurus-x",
           "script": "reduce.py", "output": "runs.csv"},
          "a measure loads with its languages, corpora and producer")
    check(loaded["measures"]["strength"]["phase"], None,
          "a measure may name no producer yet")
    check(C.measure_problems(loaded),
          ["measure strength: no producing phase declared"],
          "and --final lists each measure with no producing phase")
    got = declaration_error(measures_root, "m-x", MEASURES_DECL.replace(
        'phase = "aurus-x"', 'phase = "aurus-y"'))
    check_true("phase 'aurus-y' is not a phase" in got,
               f"a measure's phase must be declared ({got!r})")
    got = declaration_error(measures_root, "m-x", MEASURES_DECL.replace(
        'script = "reduce.py"', 'scripts = "reduce.py"'))
    check_true("unknown key(s) scripts" in got,
               f"a measure's keys are checked by name ({got!r})")
    got = declaration_error(measures_root, "m-x", MEASURES_DECL.replace(
        'languages = ["tlsf"]', 'languages = []'))
    check_true("languages must be a non-empty array" in got,
               f"a measure states its languages ({got!r})")
    bare = MEASURES_DECL.split("[measures.")[0]
    write_declaration(measures_root, "m-x", bare)
    check(C.measure_problems(C.load_campaign("m-x", measures_root, known=None)),
          ["m-x: no [measures] table"],
          "--final refuses a declaration with no [measures] table")

    # The journal declares every measure of EVALUATION.md's Measures table,
    # tab:construction's two parts and tab:gr1-seeded's tool columns (the
    # recovery and its counts by stratum and fault group).
    journal = C.load_campaign("2026-12-journal", known=["av2", "av3"])
    check(sorted(journal["measures"]),
          sorted(["found-repair-rate", "output-size", "validity", "strength",
                  "diversity", "closeness", "hypervolume", "recovery",
                  "cost", "gr1-outcomes", "gr1-construction",
                  "gr1-recovery", "gr1-seeded-tools", "gr1-validity"]),
          "the journal declares each measure the paper reports")

    # ── AuRUS and PEREDUR seeds pair by host ──────────────────────────────────
    #
    # Wall time is paired by subject and seed, so an AuRUS phase's seed runs
    # on the host that runs the same seed of the PEREDUR phase it is compared
    # with. One seed -> host map serves every seeded phase, whatever the order
    # of the hosts or an explicit --split.
    names = [p["name"] for p in journal["phases"]]
    pairs = (("subject-quick", "aurus-subject"),
             ("subject-slow", "aurus-subject"), ("seeded", "aurus-seeded"))
    for pair in pairs:
        check_true(all(n in names for n in pair),
                   f"the journal declares {pair[0]} and {pair[1]}: {names}")
    # The default contiguous split leaves av3 without the seeded and AuRUS
    # phases' seeds, which its host phases read; it is refused, with an
    # interleaved split that serves.
    got = ""
    try:
        C.plan_split(journal, ["av2", "av3"])
    except C.CampaignError as exc:
        got = str(exc)
    check_true("av3 with no seed of seeded" in got
               and "--split av2=0,2,4,6,8,av3=1,3,5,7,9" in got,
               f"a split leaving a host without a phase its host phases read "
               f"is refused, with an interleaved one offered ({got!r})")
    for hosts, explicit in ((["av2", "av3"],
                             C.parse_split_arg("av2=0,2,4,6,8,av3=1,3,5,7,9")),
                            (["av3", "av2"],
                             C.parse_split_arg("av2=0,2,4,6,8,av3=1,3,5,7,9")),
                            (["av2", "av3"],
                             C.parse_split_arg("av2=1,3,5,7,9,av3=0,2,4,6,8"))):
        split = C.plan_split(journal, hosts, explicit)
        check(C.host_phase_gaps(journal, split), [],
              f"the interleaved split gives every host a seed of every "
              f"phase ({hosts})")
        owner: dict = {}
        clash = []
        for host, per_phase in split.items():
            for name, seeds in zip(names, per_phase):
                for seed in seeds:
                    if owner.setdefault(seed, host) != host:
                        clash.append((name, seed, host, owner[seed]))
        check(clash, [], f"every phase runs a seed on one host ({hosts})")
        for run, aurus in pairs:
            for host in hosts:
                got = split[host][names.index(aurus)]
                want = split[host][names.index(run)]
                check_true(set(got) <= set(want),
                           f"{aurus} on {host} runs seeds {got}, all of "
                           f"which {run} runs there too ({want})")

    # ── The journal's run order ───────────────────────────────────────────────
    #
    # A block whose runs fail must stop the entry before the next block, so
    # each run phase is followed by a verify phase over its results tree
    # before any dearer corpus starts.
    def unverified(campaign: dict) -> list:
        pending: dict = {}
        early = []
        for phase in campaign["phases"]:
            if C.phase_kind(phase) == "run":
                tree = C.profile_dir(phase["profile"], "results_dir", "runs")
                early += [n for n in pending
                          if n.split("-")[0] != phase["name"].split("-")[0]]
                pending[phase["name"]] = tree
            elif phase.get("script") == "scripts/arm_configs.py":
                for name in phase["after"]:
                    if pending.get(name) in phase["args"]:
                        del pending[name]
        return sorted({*early, *pending})

    canary = C.load_campaign("2026-12-journal-canary", known=["av2", "av3"])
    for declared in (journal, canary):
        check(unverified(declared), [],
              f"{declared['name']} verifies each block before the next")
        check([p["name"] for p in declared["phases"]
               if C.phase_kind(p) == "run"][-1], "subject-slow",
              f"{declared['name']} starts its slow subjects last")
    check(sorted(set(canary["seeds"]) & set(journal["seeds"])), [],
          "the canary's seeds are not the evaluation's")
    trees = {C.profile_dir(p["profile"], "results_dir", "runs")
             for p in journal["phases"] if C.phase_kind(p) == "run"}
    check([p["name"] for p in canary["phases"] if C.phase_kind(p) == "run"
           and C.profile_dir(p["profile"], "results_dir", "runs") in trees],
          [], "no canary phase writes into an evaluation tree")

    # The AuRUS campaign runs ahead, and the journal resumes from its rows, so
    # both must declare the same phases.
    def aurus_phases(campaign: dict) -> list:
        return [{k: v for k, v in p.items() if k != "campaign"}
                for p in campaign["phases"] if C.phase_kind(p) == "aurus"]

    ahead = C.load_campaign("2026-12-journal-aurus", known=["av2", "av3"])
    check(aurus_phases(ahead), aurus_phases(journal),
          "2026-12-journal-aurus declares the journal's AuRUS phases")
    check(len(aurus_phases(ahead)), len(ahead["phases"]),
          "and no other phase")
finally:
    shutil.rmtree(measures_root, ignore_errors=True)
    shutil.rmtree(HOSTS_DIR, ignore_errors=True)


if FAILURES:
    print(f"\n{len(FAILURES)} campaign.py test(s) failed.")
    sys.exit(1)
print("All campaign.py tests passed.")
