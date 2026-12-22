#!/usr/bin/env python3
"""Run parameter sweep experiments and collect metrics to a results CSV.

A profile selects which (sweep, level, spec, seed) combinations run and which
CSV they land in (see PROFILES below and scripts/README.md). --profile is
required: there is no default campaign.

Usage:
    python scripts/run_experiments.py --profile journal-subject              # one profile
    python scripts/run_experiments.py --profile journal-subject --jobs 8     # 8 parallel runs
    python scripts/run_experiments.py --profile journal-subject --sweeps J   # specific sweeps
    python scripts/run_experiments.py --profile journal-subject --specs fsm  # specific specs
    python scripts/run_experiments.py --profile journal-subject --registry tlsf/subject  # from examples/registry/
    python scripts/run_experiments.py --profile journal-subject --seeds 0 1  # specific seeds
    python scripts/run_experiments.py --profile journal-subject --dry-run    # print plan only
    python scripts/run_experiments.py --profile journal-subject --no-resume  # ignore results

Every row records the commit the PEREDUR binary was built from, read once at
startup from `peredur --version` rather than from the working tree — the two
diverge whenever a fix lands without a rebuild. A launch whose binary does not
match HEAD, or was built dirty, is refused; --allow-stale-binary downgrades
that to a warning. A per-host manifest lands beside the results CSV with the
branch, describe, binary commits and the sweep the launch asked for.
"""

import argparse
import hashlib
import csv
import json
import math
import os
import re
import signal
import socket
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

REPO_ROOT = Path(__file__).parent.parent
EXPERIMENTS_DIR = REPO_ROOT / "experiments"
CONFIGS_DIR = EXPERIMENTS_DIR / "configs"

# Overridable so a checkout without a release build (e.g. a worktree) can
# point at another checkout's binaries.
PEREDUR_BIN = Path(os.environ.get("PEREDUR_BIN",
                                  REPO_ROOT / "build-release" / "peredur"))
COMPARE_BIN = Path(os.environ.get("COMPARE_BIN",
                                  REPO_ROOT / "build-release" / "compare"))

EXAMPLES_DIR = REPO_ROOT / "examples"


def _spec(name: str, ext: str) -> dict[str, Path]:
    return {"input": EXAMPLES_DIR / name / f"spec.{ext}",
            "ideals_dir": EXAMPLES_DIR / name / "fixes"}


# FRETISH (JSON) specs: the original repair benchmark.
# mode-arbiter is the one scoped family, and the only run that exercises the
# scope machinery at all: every other example here is global-scoped and declares
# no modes. Its single ideal, fixes/guard-maintenance.json, is out of reach of
# the search -- the fix guards a condition with the mode `maintenance`, and the
# mutation atom pool is m_in_atoms + m_out_atoms, with m_modes reaching
# mutate_requirement only as the scope arm's mode_pool -- so it contributes
# implies_ideal = 0 by construction and is carried for found_repair and
# n_repairs rather than for the quality endpoint. lint-ideals reports
# `reachable ok` here, which is not evidence: check_fretish_reachable compares
# list lengths only, and its comment predates m_scope.
FRETISH_SPECS: dict[str, dict[str, Path]] = {
    "takeoff": _spec("takeoff", "json"),
    "fsm": _spec("fsm", "json"),
    "fsm-timing": _spec("fsm-timing", "json"),
    "fsm-combined": _spec("fsm-combined", "json"),
    "mode-arbiter": _spec("mode-arbiter", "json"),
    # The rest of the bundled FRETISH examples, added for the order-search
    # evaluation. rad, valu3s-uc6 and ventilator-controller have no fixes/
    # directory, so their rows carry best_relation = "no-ideals".
    "fsm-lmcps": _spec("fsm-lmcps", "json"),
    "liquid-mixer": _spec("liquid-mixer", "json"),
    "valu3s-uc6": _spec("valu3s-uc6", "json"),
    "lift-plus-cruise-mini": _spec("lift-plus-cruise-mini", "json"),
    "lift-plus-cruise-full": _spec("lift-plus-cruise-full", "json"),
    "rad": _spec("rad", "json"),
    "ventilator-controller": _spec("ventilator-controller", "json"),
    # The ten unrealisable cores of rad, each as its own spec; written by
    # scripts/make_core_specs.py. No fixes/, so no ideals.
    **{name: _spec(name, "json") for name in (
        "rad-core-1-18", "rad-core-10", "rad-core-12-18", "rad-core-17-18",
        "rad-core-33", "rad-core-45", "rad-core-55", "rad-core-61",
        "rad-core-65", "rad-core-68",
    )},
}

# Basic-TLSF specs with ideal fixes. PEREDUR infers the TLSF format from the
# .tlsf extension, and compare reads the .tlsf ideals the same way. The first
# .tlsf extension, and compare reads the .tlsf ideals the same way.
# takeoff-tlsf is the AuRUS takeoff case study as TLSF — a separate family
# from the FRETISH examples/takeoff/ that FRETISH_SPECS names. It is inert: no
# profile runs it, since both upstream "genuine" fixes are invalid, leaving it
# without ideals.
TLSF_SPECS: dict[str, dict[str, Path]] = {
    "arbiter": _spec("arbiter", "tlsf"),
    "gyro-var1": _spec("gyro-var1", "tlsf"),
    "humanoid-531": _spec("humanoid-531", "tlsf"),
    "lift": _spec("lift", "tlsf"),
    "lily02": _spec("lily02", "tlsf"),
    "minepump": _spec("minepump", "tlsf"),
    "gyro-var2": _spec("gyro-var2", "tlsf"),
    "humanoid-458": _spec("humanoid-458", "tlsf"),
    "amba": _spec("amba", "tlsf"),
    "codesample-un1": _spec("codesample-un1", "tlsf"),
    "codesample-un2": _spec("codesample-un2", "tlsf"),
    "rg1": _spec("rg1", "tlsf"),
    "rg2": _spec("rg2", "tlsf"),
    "takeoff-tlsf": _spec("takeoff-tlsf", "tlsf"),
    "arbiter-aurus": _spec("arbiter-aurus", "tlsf"),
    # SYNTCOMP arbiter family. Its ideals are hand-written system weakenings.
    "arbiter-handshake": _spec("arbiter-handshake", "tlsf"),
    "detector": _spec("detector", "tlsf"),
    "full-arbiter": _spec("full-arbiter", "tlsf"),
    "load-balancer": _spec("load-balancer", "tlsf"),
    "prioritized-arbiter": _spec("prioritized-arbiter", "tlsf"),
    "round-robin-arbiter": _spec("round-robin-arbiter", "tlsf"),
    "simple-arbiter": _spec("simple-arbiter", "tlsf"),
    # Imported from AuRUS's case-studies/syntcomp-unreal/. Its upstream
    # "genuine" repairs are other Acacia+ instances rather than weakenings of
    # it, so the ideal beside it is hand-written.
    "ltl2dba27": _spec("ltl2dba27", "tlsf"),
    # The full-TLSF half of the AuRUS corpus. PEREDUR's parser rejects the
    # GLOBAL block these carry, so each spec.tlsf is the `syfco -f basic`
    # lowering of its source rather than a copy of it. Six take their ideal
    # from the upstream genuine/ directory; ltl2dba-r-2 and ltl2dba-theta-2
    # have no upstream reference and their ideals are hand-written. The -aurus
    # suffix is load-bearing: this project already has same-named families at
    # different SYNTCOMP parameter instances, and they are not these.
    "detector-aurus": _spec("detector-aurus", "tlsf"),
    "full-arbiter-aurus": _spec("full-arbiter-aurus", "tlsf"),
    "load-balancer-aurus": _spec("load-balancer-aurus", "tlsf"),
    "prioritized-arbiter-aurus": _spec("prioritized-arbiter-aurus", "tlsf"),
    "round-robin-arbiter-aurus": _spec("round-robin-arbiter-aurus", "tlsf"),
    "simple-arbiter-aurus": _spec("simple-arbiter-aurus", "tlsf"),
    "ltl2dba-r-2": _spec("ltl2dba-r-2", "tlsf"),
    "ltl2dba-theta-2": _spec("ltl2dba-theta-2", "tlsf"),
    # The basic-TLSF half of the same corpus, byte-identical to its AuRUS
    # source. None has an upstream reference repair, so every ideal here is
    # hand-written. humanoid-741 is imported but absent from this table and
    # has no fixes/ dir: its input is ill-separated (the robot can force both
    # ASSUME conjuncts false), and no descendant the operators reach is
    # well-separated, so no valid ideal exists.
    "lily11": _spec("lily11", "tlsf"),
    "lily15": _spec("lily15", "tlsf"),
    "lily16": _spec("lily16", "tlsf"),
    "humanoid-503": _spec("humanoid-503", "tlsf"),
    "humanoid-742": _spec("humanoid-742", "tlsf"),
    "pcar-v2-888": _spec("pcar-v2-888", "tlsf"),
}

# The seeded mutant corpus (experiments/2026-11-13-seeded-corpus): each
# subject is a realisable base strengthened by a compound seed, with the base
# as its one ideal. The campaign's scripts/ writes them under subjects/, and
# selected.txt names the ones the campaign runs, one per line.
SEEDED_DIR = EXPERIMENTS_DIR / "2026-11-13-seeded-corpus"


def _seeded_specs(root: Path = SEEDED_DIR, prefix: str = "",
                  ext: str = "json") -> dict[str, dict[str, Path]]:
    listing = root / "selected.txt"
    if not listing.is_file():
        return {}
    names = [ln.strip() for ln in listing.read_text().splitlines()
             if ln.strip() and not ln.startswith("#")]
    return {prefix + n: {"input": root / "subjects" / n / f"spec.{ext}",
                         "ideals_dir": root / "subjects" / n / "fixes"}
            for n in names}


SEEDED_SPECS: dict[str, dict[str, Path]] = _seeded_specs()

# The sideways seeded corpus (experiments/2026-11-18-seeded-corpus-sideways),
# as campaign/seeded-corpus-sideways registers it: the same bases, with fault
# classes that include incomparable edits. Its subject ids repeat the old
# corpus's, so its spec names carry the prefix "sw-" (the directories under
# subjects/ do not). The corpus is untracked and copied into each checkout.
SIDEWAYS_DIR = EXPERIMENTS_DIR / "2026-11-18-seeded-corpus-sideways"
SIDEWAYS_SPECS: dict[str, dict[str, Path]] = _seeded_specs(SIDEWAYS_DIR, "sw-")

# The SYNTCOMP 2026 (v2) TLSF files tagged UNREALIZABLE: 413 specs, each the
# `syfco -f basic` lowering of its release file (examples/syntcomp-unreal/
# .sources maps name to source). They carry no ideals, so compare fails on
# every run and implies_ideal reads 0. campaign/syntcomp-unreal runs them.
SYNTCOMP_UNREAL_DIR = EXAMPLES_DIR / "syntcomp-unreal"
SYNTCOMP_UNREAL_SPECS: dict[str, dict[str, Path]] = {
    f"sc-{d.name}": {"input": d / "spec.tlsf", "ideals_dir": d / "fixes"}
    for d in sorted(SYNTCOMP_UNREAL_DIR.iterdir()) if d.is_dir()
} if SYNTCOMP_UNREAL_DIR.is_dir() else {}

# The FRETISH translations of those specs (examples/syntcomp-unreal-fret,
# README.md there), each named as its TLSF source with the prefix "scf-". A
# directory holding only unrepresentable.json has no translation, and one with
# unverified.json is equivalent to its source only by parts; both are left out.
# The equivalent-after-lift translations state A -> (g0 & g1), which is weaker
# than the source's g0 & (A -> g1), so they need not be unrealisable: realize
# finds scf-checkdoor-c2b9e44d realisable. Like the TLSF specs, none has an
# ideal.
SYNTCOMP_FRET_DIR = EXAMPLES_DIR / "syntcomp-unreal-fret"
SYNTCOMP_FRET_SPECS: dict[str, dict[str, Path]] = {
    f"scf-{d.name}": {"input": d / "spec.json", "ideals_dir": d / "fixes"}
    for d in sorted(SYNTCOMP_FRET_DIR.iterdir())
    if (d / "spec.json").is_file() and not (d / "unverified.json").exists()
} if SYNTCOMP_FRET_DIR.is_dir() else {}

# PSP specifications (.psp). The hand-written subjects come from the PSP
# case-study literature and use the event-delimited scopes on purpose; each is
# unrealisable with a known repair under fixes/. The count is of guarantee
# slots under before, after, between or after-until:
#   psp-arbiter   two bounded responses that conflict      2 of 2
#   psp-cruise    cruise control (Konrad and Cheng)        3 of 4
#   psp-crossing  railway level crossing                   3 of 4
#   psp-patrol    robot mission (Menghi et al.)            2 of 4
#   psp-minepump  mine pump                                2 of 3
# psp-arbiter's and psp-minepump's fixes are incomparable with the
# specification rather than weaker, so lint-ideals fails their weakening
# column by design.
PSP_SPECS: dict[str, dict[str, Path]] = {
    name: _spec(name, "psp") for name in (
        "psp-arbiter", "psp-cruise", "psp-crossing", "psp-patrol",
        "psp-minepump",
    )
}

# The TLSF seeded corpus (examples/tlsf-seeded, written by
# scripts/seed_corpus.py): each subject is a realisable base (a SYNTCOMP 2026
# v2 instance with 2 to 20 live guarantee-side conjuncts) with 2 to 4 composed
# faults (sample-mutants --tlsf-seeded --edit-sizes), with the base as its one
# ideal. Tracked; selected.txt names the subjects to run. Names carry the prefix
# "ts-", so that none clashes with a name in another table.
TLSF_SEEDED_DIR = EXAMPLES_DIR / "tlsf-seeded"
TLSF_SEEDED_SPECS: dict[str, dict[str, Path]] = _seeded_specs(
    TLSF_SEEDED_DIR, prefix="ts-", ext="tlsf")

# The Spectra seeded corpus (examples/spectra-seeded, written by
# scripts/seed_corpus.py --lang spectra): each subject is a realisable SYNTECH
# specification with 2 to 4 composed faults that keep it in GR(1)
# (sample-mutants --spectra-seeded --edit-sizes), with the base as its one
# ideal. Tracked; selected.txt names the subjects to run. Names carry the
# prefix "ss-", so that none clashes with a name in another table.
SPECTRA_SEEDED_DIR = EXAMPLES_DIR / "spectra-seeded"
SPECTRA_SEEDED_SPECS: dict[str, dict[str, Path]] = _seeded_specs(
    SPECTRA_SEEDED_DIR, prefix="ss-", ext="spectra")

# The SYNTECH specifications (examples/spectra-syntech, vendored from
# spectra-specs), read natively from .spectra. They serve only to compare the
# GR(1) repair tools with PEREDUR, so only the unrealisable ones are subjects:
# each row of manifest.csv there whose folder label and `realize` verdict are
# both "unrealizable". Names carry the prefix "st-". None has an ideal.
SYNTECH_DIR = EXAMPLES_DIR / "spectra-syntech"


def _syntech_specs() -> dict[str, dict[str, Path]]:
    manifest = SYNTECH_DIR / "manifest.csv"
    if not manifest.is_file():
        return {}
    with manifest.open(newline="") as handle:
        rows = list(csv.DictReader(handle))
    return {
        f"st-{Path(row['file']).stem}": {
            "input": SYNTECH_DIR / row["file"],
            "ideals_dir": SYNTECH_DIR / "fixes" / Path(row["file"]).stem}
        for row in rows
        if row["label"] == "unrealizable" and row["verdict"] == "unrealizable"
    }


SYNTECH_SPECS: dict[str, dict[str, Path]] = _syntech_specs()

SPECS: dict[str, dict[str, Path]] = {**FRETISH_SPECS, **SEEDED_SPECS,
                                     **SIDEWAYS_SPECS, **TLSF_SPECS,
                                     **SYNTCOMP_UNREAL_SPECS,
                                     **SYNTCOMP_FRET_SPECS, **PSP_SPECS,
                                     **TLSF_SEEDED_SPECS, **SYNTECH_SPECS,
                                     **SPECTRA_SEEDED_SPECS}

# The corpus registry (examples/registry/<language>.csv, written by
# scripts/build_registry.py): every specification of the evaluation with its
# language and role. Each row that is not excluded joins SPECS under the name
# a table above already gives its file, or else as "reg-<language>-<id>", so
# --registry can select subjects by language and role.
REGISTRY_DIR = EXAMPLES_DIR / "registry"


def _relative(path: Path) -> str:
    try:
        return path.relative_to(REPO_ROOT).as_posix()
    except ValueError:
        return path.as_posix()


def _mean_seconds(*cells: str | None) -> float | None:
    """The mean of the registry's timing cells, or None when one is blank."""
    if not all(cells):
        return None
    return sum(float(c) for c in cells) / len(cells)


def _registry_specs(known: dict[str, dict[str, Path]]) -> tuple[
        dict[str, dict[str, Path]], list[tuple[str, str, str]]]:
    """The registry's runnable rows as SPECS entries, and (name, language,
    role) for each, in registry order."""
    by_input = {_relative(s["input"]): name for name, s in known.items()}
    specs: dict[str, dict[str, Path]] = {}
    roles: list[tuple[str, str, str]] = []
    listings = sorted(REGISTRY_DIR.glob("*.csv")) \
        if REGISTRY_DIR.is_dir() else []
    for listing in listings:
        with listing.open(newline="") as fh:
            for row in csv.DictReader(fh):
                if not row["path"]:
                    continue
                if row["role"] == "excluded" and row["reason"] != OVER_CAP:
                    continue
                path = REPO_ROOT / row["path"]
                name = by_input.get(row["path"])
                if name is None:
                    name = f"reg-{row['language']}-{row['id']}"
                    ideals = (path.parent / "fixes" if path.stem == "spec"
                              else path.parent.parent / "fixes" / path.stem)
                    specs[name] = {"input": path, "ideals_dir": ideals}
                REGISTRY_SECONDS[name] = _mean_seconds(
                    row.get("base_seconds"), row.get("full_seconds"))
                if row["role"] == "excluded":
                    REGISTRY_OVER_CAP.append(name)
                    continue
                roles.append((name, row["language"], row["role"]))
                if row["role"] == "candidate" and row["reason"]:
                    REGISTRY_WAITING.add(name)
    return specs, roles


# Candidates that build_registry.py holds back from the probe: the larger
# instances of a parameterised family, which its smaller ones settle.
REGISTRY_WAITING: set[str] = set()
# Entries the probe timed at the cap or over (build_registry.py's reason), by
# SPECS name: the re-probe times them again at the final engine.
OVER_CAP = "over the cap"
REGISTRY_OVER_CAP: list[str] = []
# The probe's time for each runnable entry, by SPECS name: the mean of `base`
# and `full` at seed 0, or None where either is untimed.
REGISTRY_SECONDS: dict[str, float | None] = {}
REGISTRY_SPECS, REGISTRY_ROLES = _registry_specs(SPECS)
SPECS.update(REGISTRY_SPECS)


def registry_selection(selectors: list[str]) -> list[str]:
    """The SPECS names that `--registry LANGUAGE/ROLE ...` selects, in
    registry order."""
    wanted = set()
    for sel in selectors:
        language, _, role = sel.partition("/")
        if not role:
            raise ValueError(f"--registry {sel}: expected LANGUAGE/ROLE")
        wanted.add((language, role))
    names = [n for n, lang, role in REGISTRY_ROLES if (lang, role) in wanted]
    return list(dict.fromkeys(names))

# compare runs n_repairs * n_ideals * 2 implication checks, each with compare's
# own 20s black budget. fsm-timing (bounded-interval operators) is slow, and
# repair counts grow with generations/population, so keep this generous.
# A profile whose arms differ in repair count should raise it via its own
# `compare_timeout` key -- see the compare_timed_out column below.
COMPARE_TIMEOUT_S = 600

CSV_FIELDS = [
    "sweep", "level_name", "level_value", "selection", "weakening", "metric",
    "repair_mode", "spec", "seed", "found_repair", "n_repairs", "best_fitness",
    "best_relation", "implies_ideal", "n_implies", "wall_time_s",
    "timed_out", "n_dropped", "compare_timed_out", "tooling_error", "commit",
    "dirty",
]

def usable_cpus() -> int:
    """The CPUs this process may run on, falling back to the host's count
    where the platform has no affinity call."""
    try:
        return len(os.sched_getaffinity(0)) or 1
    except AttributeError:
        return os.cpu_count() or 1


# Every row records the repair mode as `mono`: monolithic repair is the only
# mode, and the column stays so the resume and merge keys keep their shape.
REPAIR_MODE = "mono"

# What a commit column or manifest records when the commit cannot be read.
# It never joins the resume or merge key.
UNKNOWN_COMMIT = "unknown"

# Higher index = better relation
RELATION_PRIORITY: dict[str, int] = {
    "equivalent":       4,
    "strictly stronger": 3,
    "strictly weaker":  2,
    "incomparable":     1,
    "timeout":          0,
    "none":            -1,
}

SUMMARY_RE = re.compile(
    r"Summary:\s*(\d+) equivalent,\s*(\d+) strictly stronger,"
    r"\s*(\d+) strictly weaker,\s*(\d+) incomparable,\s*(\d+) timeout"
)
PER_REPAIR_RE = re.compile(
    r"^\S.*?\s+:\s+(equivalent|strictly stronger|strictly weaker|incomparable|timeout)"
)
# PEREDUR's scoring report (src/repair/reports.cpp print_scoring_report).
# That report prints unconditionally, unlike the rest of PEREDUR's end-of-run
# counters, precisely because this regex reads it out of the log. Individuals
# whose fitness scoring throws are dropped from their generation rather than
# aborting the run, up to Config::max_scoring_failure_rate. The report is
# silent when nothing was dropped, so an absent match means zero — but a run
# that dropped individuals evolved a thinner population than it asked for, and
# without this column that is indistinguishable from a clean run.
DROPPED_RE = re.compile(r"^(\d+) individual\(s\) dropped", re.MULTILINE)

# A generation whose dropped share exceeds Config::max_scoring_failure_rate
# aborts the run with this line and exit status 1 (include/genetic/generation.hpp).
# The usual cause is an external tool (ltl2tgba, ltlsynt) timing out on large
# formulae, so the run says nothing about the search. It is recorded as a row
# with tooling_error = 1 and best_relation "tooling-error" rather than left
# unrecorded: an unrecorded run is re-run on every resume, fails the same way,
# and keeps the campaign's row count short of its plan forever.
TOOLING_ERROR_RE = re.compile(
    r"^fatal: scoring failed for \d+ of \d+ individuals", re.MULTILINE)
TOOLING_ERROR_RELATION = "tooling-error"


# ── Baseline aliasing ────────────────────────────────────────────────────────

# Each sweep holds every other parameter at its default, so each one's default
# level is byte-identical to the canonical baseline. A canonical run executes at
# most once and emits one CSV row per requested alias — the rows differ only in
# sweep/level_name/level_value.
#
# Aliasing is always within a scheme: one scheme's B/pop200 aliases onto the
# same scheme's A/gen10, never onto another's. The byte-identity check below
# enforces that, since the configs differ on selection_scheme.
#
# The canonical is per-profile: it must be a level the profile actually runs.
# A profile maps (sweep, level) to its canonical in `baseline_aliases`.


# ── Profiles ─────────────────────────────────────────────────────────────────

# Each profile selects a subset of the configs under its `configs_dir`, laid
# out as <configs_dir>/<scheme>/<weakening>/<metric>/sweep_<S>_<level>.toml.
# `schemes`, `weakenings` and `metrics` name the directories read at each
# depth.
# `sweeps` is the set run by default (--sweeps overrides it, so a profile can
# hold back a sweep until asked). `levels` restricts a sweep to named levels;
# sweeps absent from the map keep every level found in `configs_dir`.
# `timeout_caps` is a per-spec cap in seconds, and must name every spec the
# profile runs.
#
# `configs_dir` and `results_dir` are per-profile because run_id names collide
# across profiles: the same (sweep, level, scheme, spec, seed) is one directory
# name regardless of operating point, so two profiles sharing a results_dir
# would have parse_repair_files() read the other's stale repair_*.json.


# The journal evaluation (experiments/2026-12-journal). Its arms are declared
# in that directory's arms.toml and written, every key stated, into its tracked
# configs/ by scripts/arm_configs.py; nothing here names a key. The subjects
# come from the registry (examples/registry/, by language and role), so the
# profiles hold no hand-made list, and `arm_configs.py check --final` refuses
# to stage while the registry still has candidates or a profile is empty.
# Seeds are the declaration's: each phase of campaign.toml states its range.
# The assumption stratum of the Spectra seeded corpus is read from
# examples/spectra-assumption-seeded once it is tracked.
JOURNAL_DIR = EXPERIMENTS_DIR / "2026-12-journal"
JOURNAL_ARMS = ("base", "ladder", "scalarised", "random", "plus-novelty",
                "plus-remove", "full")
JOURNAL_LANGUAGES = ("tlsf", "fretish", "psp")
SPECTRA_ASSUMPTION_SEEDED_DIR = EXAMPLES_DIR / "spectra-assumption-seeded"
SPECTRA_ASSUMPTION_SEEDED_SPECS: dict[str, dict[str, Path]] = _seeded_specs(
    SPECTRA_ASSUMPTION_SEEDED_DIR, prefix="sa-", ext="spectra") \
    if SPECTRA_ASSUMPTION_SEEDED_DIR.is_dir() else {}
SPECS.update(SPECTRA_ASSUMPTION_SEEDED_SPECS)


def registry_role(role: str, languages=JOURNAL_LANGUAGES) -> list[str]:
    """The SPECS names the registry gives this role, in registry order."""
    return [n for n, lang, r in REGISTRY_ROLES
            if r == role and lang in languages]


# The journal runs its subjects in two phases, so that the engine freezes
# before the cheap ones and the dear ones start last. A subject is quick when
# the probe's time (REGISTRY_SECONDS) is under this; one without a time is
# slow.
QUICK_SUBJECT_S = 300


def journal_subjects(quick: bool) -> list[str]:
    """The quick or the slow registry subjects, in registry order. The two
    together are `journal-subject`'s specifications."""
    def is_quick(name: str) -> bool:
        seconds = REGISTRY_SECONDS.get(name)
        return seconds is not None and seconds < QUICK_SUBJECT_S
    return [n for n in registry_role("subject") if is_quick(n) == quick]


def reprobe_over_cap(half: int) -> list[str]:
    """One half, by the same parity as probe_candidates, of the entries the
    probe found over the cap: the probe ran before main's engine work joined
    campaign/journal (#396), so they are timed again at the final engine."""
    return [n for n in REGISTRY_OVER_CAP
            if int(hashlib.sha256(n.encode()).hexdigest(), 16) % 2 == half]


def probe_candidates(half: int) -> list[str]:
    """One half of the candidates the registry probe times, in registry
    order: every candidate but those REGISTRY_WAITING holds back, whose name's
    SHA-256 has the parity `half`."""
    return [n for n in registry_role("candidate")
            if n not in REGISTRY_WAITING
            and int(hashlib.sha256(n.encode()).hexdigest(), 16) % 2 == half]


# The pilot's specifications (experiments/2026-12-journal-pilot), named
# rather than drawn, so the pilot stays small whatever the registry holds: one
# corpus per journal profile, and in each the quickest entry of every language
# and source that profile reads. The times are the first pilot's
# (results-journal-pilot.csv, seed 0, every arm) where it ran the entry; the
# others were picked as the smallest file of their kind, or by the TLSF
# original's time in results-syntcomp-unreal.csv.
JOURNAL_PILOT = {
    "subject": [
        "sc-underapproxdemo2",               # TLSF subject, 2-10 s
        "liquid-mixer",                      # FRETish native, 5-20 s
        "scf-underapproxdemo2",              # FRETish translated
        "reg-psp-underapproxdemo2",          # PSP translated
    ],
    "seeded": [
        "ts-sc26-alarm-2d1010f8__m11",       # TLSF, 14-166 s
        "reg-fretish-sc26-button__m12",      # FRETish, the smallest kept
        "reg-psp-sc26-button__m3",           # PSP, the smallest kept
    ],
    # The SYNTECH file of gyro-var1 (12-126 s as TLSF), which the GR(1)
    # tools repaired, so tab:construction has a row.
    "spectra": ["st-GyroUnrealizable_Var1_710_GyroAspect_unrealizable"],
    "spectra-seeded": [
        "ss-st-AirportShuttle_AirportShuttle_49__m1",  # guarantee, 207-404 s
        "sa-st-SimpleVehicle_VehicleSpec_6__m7",       # assumption, smallest
    ],
}


def _journal_pilot_specs(corpus: str) -> list[str]:
    """JOURNAL_PILOT's names of one corpus that SPECS knows, in its order; a
    name it does not know is dropped here and refused by `--final`'s profile
    check."""
    return [n for n in JOURNAL_PILOT[corpus] if n in SPECS]


# How many entries the canary (experiments/2026-12-journal-canary) samples from
# each group of the corpora nothing has timed. TLSF takes more seeded mutants
# because its costs vary most: at a 600 s cap, 15% of its runs in the breach
# tie-break campaign were stopped and none of FRETISH's or PSP's.
CANARY_SEEDED = {"tlsf": 20, "fretish": 5, "psp": 5}
CANARY_SPECTRA = 8
CANARY_SPECTRA_STRATUM = 4


def canary_sample(names, size: int) -> list[str]:
    """`size` of `names`, the first by the SHA-256 of each name, so the sample
    is fixed by the corpus and not chosen by hand."""
    return sorted(names, key=lambda n: hashlib.sha256(
        n.encode()).hexdigest())[:size]


def canary_slow_subjects() -> list[str]:
    """The slowest timed slow subject of each language: the runs that press
    hardest on memory and on the cap."""
    slow = [n for n in journal_subjects(quick=False)
            if REGISTRY_SECONDS.get(n) is not None]
    out = []
    for language in JOURNAL_LANGUAGES:
        of_language = set(registry_role("subject", (language,)))
        out += sorted((n for n in slow if n in of_language),
                      key=lambda n: (-REGISTRY_SECONDS[n], n))[:1]
    return out


def _canary_profiles() -> dict[str, dict]:
    """The journal's run phases, on the quick subjects and on samples of the
    rest, writing results-journal-canary-<corpus>."""
    pair = ("base", "full")
    seeded = [n for language, size in CANARY_SEEDED.items()
              for n in canary_sample(
                  registry_role("seeded-mutant", (language,)), size)]
    strata = [n for specs in (SPECTRA_SEEDED_SPECS,
                              SPECTRA_ASSUMPTION_SEEDED_SPECS)
              for n in canary_sample(specs, CANARY_SPECTRA_STRATUM)]
    return {
        "journal-canary-subject-quick": _journal_profile(
            "canary-subject", journal_subjects(quick=True), JOURNAL_ARMS, 8,
            launch="quick"),
        "journal-canary-subject-slow": _journal_profile(
            "canary-subject", canary_slow_subjects(), JOURNAL_ARMS, 8,
            launch="slow"),
        "journal-canary-seeded": _journal_profile(
            "canary-seeded", seeded, JOURNAL_ARMS, 8),
        "journal-canary-spectra": _journal_profile(
            "canary-spectra", canary_sample(
                registry_role("subject", ("spectra",)), CANARY_SPECTRA),
            pair, 8),
        "journal-canary-spectra-seeded": _journal_profile(
            "canary-spectra-seeded", strata, pair, 8),
    }


def _journal_profile(tag: str, specs: list[str], arms: tuple[str, ...],
                     jobs: int, requires: tuple[str, ...] = (),
                     launch: str = "") -> dict:
    """One profile over the journal's configs, writing results-journal-<tag>.
    Profiles that share a tag split one corpus into phases, and `launch` keeps
    their manifests and plans apart."""
    return {
        "schemes": ["nsga2-apportion", "weighted", "random"],
        "weakenings": ["wkoff"],
        "metrics": ["log"],
        "sweeps": ["J"],
        "levels": {"J": list(arms)},
        "specs": specs,
        "seeds": list(range(10)),
        "timeout_caps": {s: 7200 for s in specs},
        "compare_timeout": 1800,
        "baseline_aliases": {},
        "configs_dir": JOURNAL_DIR / "configs",
        "results_dir": EXPERIMENTS_DIR / f"results-journal-{tag}",
        "results_csv": EXPERIMENTS_DIR / f"results-journal-{tag}.csv",
        "default_jobs": jobs,
        "launch": launch,
        # Read by arm_configs.py check --final: what must land before the
        # final campaign may stage.
        "requires": requires,
    }


def _journal_profiles() -> dict[str, dict]:
    seeded_spectra = {**SPECTRA_SEEDED_SPECS, **SPECTRA_ASSUMPTION_SEEDED_SPECS}
    return {
        # Every arm on every specification subject (RQ1-RQ3), 10 seeds.
        "journal-subject": _journal_profile(
            "subject", registry_role("subject"), JOURNAL_ARMS, 8),
        # The same runs in two phases, quick subjects first, in one results
        # tree and CSV: what campaign.toml's phases name. `journal-subject`
        # is their union, which the pooled designs read.
        "journal-subject-quick": _journal_profile(
            "subject", journal_subjects(quick=True), JOURNAL_ARMS, 8,
            launch="quick"),
        "journal-subject-slow": _journal_profile(
            "subject", journal_subjects(quick=False), JOURNAL_ARMS, 8,
            launch="slow"),
        # Every arm on every seeded mutant (RQ2, RQ3, recovery), 5 seeds.
        "journal-seeded": _journal_profile(
            "seeded", registry_role("seeded-mutant"), JOURNAL_ARMS, 8,
            requires=tuple(
                f"no {lang} seeded mutant in the registry"
                for lang in JOURNAL_LANGUAGES
                if not registry_role("seeded-mutant", (lang,)))),
        # `base` and `full` on the registry's native Spectra subjects: the
        # files of the SYNTECH folders labelled and confirmed unrealisable
        # (RQ1 against the GR(1) tools), 10 seeds. The forklift files are
        # not in the GR(1) set.
        "journal-spectra": _journal_profile(
            "spectra", sorted(registry_role("subject", ("spectra",))),
            ("base", "full"), 8),
        # `base` and `full` on both strata of the Spectra seeded corpus, 5
        # seeds.
        "journal-spectra-seeded": _journal_profile(
            "spectra-seeded", sorted(seeded_spectra), ("base", "full"), 8,
            requires=() if SPECTRA_ASSUMPTION_SEEDED_SPECS else (
                "the assumption stratum is not tracked in "
                "examples/spectra-assumption-seeded",)),
        # The pilot: one profile per profile above, on JOURNAL_PILOT's
        # entries, with the same arms, writing results-journal-pilot-<corpus>.
        **{f"journal-pilot-{corpus}": _journal_profile(
            f"pilot-{corpus}", _journal_pilot_specs(corpus), arms, 8,
            requires=tuple(f"pilot specification {n} is not in SPECS"
                           for n in JOURNAL_PILOT[corpus] if n not in SPECS))
           for corpus, arms in (("subject", JOURNAL_ARMS),
                                ("seeded", JOURNAL_ARMS),
                                ("spectra", ("base", "full")),
                                ("spectra-seeded", ("base", "full")))},
        # The canary: every run phase at spare seeds, before the engine is
        # frozen.
        **_canary_profiles(),
        # `base` and `full` at seed 0 on every registry candidate, under the
        # journal's configs and cap: the timings that settle each candidate's
        # role (scripts/registry_probe.py). Two halves, by the parity of the
        # SHA-256 of each name, so two hosts can share a probe of one seed and
        # a candidate stays on its host as the registry changes. The
        # names do not start `journal-`, so `check --final` does not refuse
        # them once the registry has no candidates left.
        "registry-probe-a": _journal_profile(
            "probe", probe_candidates(0), ("base", "full"), 8),
        "registry-probe-b": _journal_profile(
            "probe", probe_candidates(1), ("base", "full"), 8),
        # The same runs on the entries the probe found over the cap, at the
        # final engine (reprobe_over_cap).
        "registry-reprobe-a": _journal_profile(
            "reprobe", reprobe_over_cap(0), ("base", "full"), 8),
        "registry-reprobe-b": _journal_profile(
            "reprobe", reprobe_over_cap(1), ("base", "full"), 8),
    }


# ── The breach tie-break campaign ────────────────────────────────────────────

BREACH_DIR = EXPERIMENTS_DIR / "2026-12-breach-tiebreak"
BREACH_ARMS = ("base", "base-breach", "full", "full-breach")


def seeded_clusters() -> dict[str, str]:
    """Each seeded mutant's registry cluster, by its SPECS name."""
    by_path = {}
    for lang in JOURNAL_LANGUAGES:
        with open(EXAMPLES_DIR / "registry" / f"{lang}.csv", newline="") as fh:
            for row in csv.DictReader(fh):
                by_path[(REPO_ROOT / row["path"]).resolve()] = row["cluster"]
    return {n: by_path[p] for n in registry_role("seeded-mutant")
            if (p := SPECS[n]["input"].resolve()) in by_path}


def breach_mutants(per_cluster: int, clusters: int | None = None) -> list[str]:
    """Seeded mutants for the breach tie-break campaign: in each language,
    `per_cluster` of each cluster, over `clusters` clusters (None: all).
    Both draws take the smallest SHA-256, so no outcome can steer them."""
    def digest(text: str) -> str:
        return hashlib.sha256(text.encode()).hexdigest()
    cluster_of = seeded_clusters()
    picked = []
    for lang in JOURNAL_LANGUAGES:
        groups: dict[str, list[str]] = {}
        for name in registry_role("seeded-mutant", (lang,)):
            groups.setdefault(cluster_of[name], []).append(name)
        for cluster in sorted(groups, key=digest)[:clusters]:
            picked += sorted(groups[cluster], key=digest)[:per_cluster]
    return picked


def _breach_profile(tag: str, specs: list[str], cap: int) -> dict:
    return {**_journal_profile("unused", specs, (), 8),
            "schemes": ["nsga2-apportion"],
            "sweeps": ["B"],
            "levels": {"B": list(BREACH_ARMS)},
            "timeout_caps": {s: cap for s in specs},
            "configs_dir": BREACH_DIR / "configs",
            "results_dir": EXPERIMENTS_DIR / f"results-{tag}",
            "results_csv": EXPERIMENTS_DIR / f"results-{tag}.csv"}


def _breach_profiles() -> dict[str, dict]:
    return {
        "breach-smoke": _breach_profile(
            "breach-smoke", breach_mutants(1, 20), 600),
        # Sized from the smoke test ("Size" in the campaign's PLAN.md).
        "breach-tiebreak": _breach_profile(
            "breach-tiebreak", breach_mutants(2), 600)}


PROFILES: dict[str, dict] = {**_journal_profiles(), **_breach_profiles()}


def verify_aliases(configs_by_key: dict[tuple[str, str, str, str, str], Path],
                   cell: tuple[str, str, str], aliases: dict) -> dict:
    """Return the alias map restricted to pairs whose files are byte-identical."""
    active: dict[tuple[str, str], tuple[str, str]] = {}
    for alias, canon in aliases.items():
        a_path = configs_by_key.get((*cell, *alias))
        c_path = configs_by_key.get((*cell, *canon))
        if a_path is None:
            continue  # alias config not generated; nothing to alias
        if c_path is None or a_path.read_bytes() != c_path.read_bytes():
            print(f"WARN: {'/'.join(cell)}/{a_path.name} "
                  f"is not byte-identical to canonical "
                  f"sweep_{canon[0]}_{canon[1]}.toml — treating as distinct")
            continue
        active[alias] = canon
    return active


# ── Metadata ─────────────────────────────────────────────────────────────────

def level_value_of(level_name: str) -> int | float | str:
    """Trailing number if present ('gen10' → 10, 'ptrig0.75' → 0.75).

    The fractional form matters: matching only \\d+ would read 'ptrig0.75' as
    75 and sort it above 'ptrig0.5'.
    """
    m = re.search(r"(\d+\.\d+|\d+)$", level_name)
    if not m:
        return level_name
    return float(m.group(1)) if "." in m.group(1) else int(m.group(1))


def extract_metadata(config_path: Path) -> tuple:
    """Return (sweep, level_name, level_value) from a config filename."""
    stem = config_path.stem  # e.g. 'sweep_A_gen10'
    parts = stem.split("_", 2)  # ['sweep', 'A', 'gen10']
    return parts[1], parts[2], level_value_of(parts[2])


# ── Parsing ───────────────────────────────────────────────────────────────────

def parse_repair_files(output_dir: Path) -> tuple[int, float]:
    """Return (n_repairs, best_fitness) from a run's repair files.

    FRETISH runs write repair_N.json with the weighted total nested under a
    "fitness" object. TLSF and PSP runs write repair_N.tlsf or repair_N.psp
    beside a repair_N.fitness.json sidecar carrying the total at top level.
    The sidecar also matches repair_*.json, so TLSF and PSP are detected first
    (by their .tlsf or .psp files) to avoid counting sidecars as repairs and
    reading a missing nested "fitness".
    """
    tlsf_files = (list(output_dir.glob("repair_*.tlsf"))
                  or list(output_dir.glob("repair_*.psp")))
    if tlsf_files:
        best = float("-inf")
        for f in tlsf_files:
            try:
                total = json.loads(
                    f.with_suffix(".fitness.json").read_text()).get("total")
                if total is not None:
                    best = max(best, float(total))
            except Exception:
                pass
        return len(tlsf_files), best if best != float("-inf") else float("nan")

    files = list(output_dir.glob("repair_*.json"))
    if not files:
        return 0, float("nan")
    best = float("-inf")
    for f in files:
        try:
            data = json.loads(f.read_text())
            total = (data.get("fitness") or {}).get("total")
            if total is not None:
                best = max(best, float(total))
        except Exception:
            pass
    return len(files), best if best != float("-inf") else float("nan")


def parse_dropped(log_path: Path) -> int:
    """Individuals PEREDUR dropped after a fitness function threw (0 if none)."""
    try:
        text = log_path.read_text(errors="replace")
    except OSError:
        return 0
    m = DROPPED_RE.search(text)
    return int(m.group(1)) if m else 0


def is_tooling_error(log_path: Path) -> bool:
    """Whether a failed run aborted because its scoring tooling broke."""
    try:
        text = log_path.read_text(errors="replace")
    except OSError:
        return False
    return TOOLING_ERROR_RE.search(text) is not None


def tooling_error_row(spec_name: str, seed: int, wall: float,
                      log_path: Path) -> dict:
    """The metric columns of a run that aborted on a scoring-tooling failure."""
    return {
        "spec": spec_name, "seed": seed, "found_repair": 0, "n_repairs": 0,
        "best_fitness": "", "wall_time_s": wall, "timed_out": 0,
        "compare_timed_out": 0, "n_dropped": parse_dropped(log_path),
        "tooling_error": 1, "best_relation": TOOLING_ERROR_RELATION,
        "implies_ideal": 0, "n_implies": 0,
    }


def tail_line(log_path: Path) -> str:
    """Return the last non-blank line of a log, for console error context.

    PEREDUR draws progress with carriage returns, so a raw line may pack many
    updates; keep only the final segment after the last '\\r'.
    """
    try:
        text = log_path.read_text(errors="replace")
    except OSError:
        return ""
    for raw in reversed(text.splitlines()):
        line = raw.split("\r")[-1].strip()
        if line:
            return line
    return ""


def parse_compare_output(stdout: str) -> tuple[str, int, int]:
    """Return (best_relation, implies_ideal, n_implies) from compare stdout.

    implies_ideal is 1 when at least one repair is equivalent or strictly
    stronger than an ideal (i.e. the repair is at least as strong).
    """
    m = SUMMARY_RE.search(stdout)
    if not m:
        return "unknown", 0, 0

    groups = list(map(int, m.groups()))
    n_equiv, n_stronger = groups[0], groups[1]
    n_implies = n_equiv + n_stronger

    best_priority = -1
    best_relation = "timeout"
    for line in stdout.splitlines():
        lm = PER_REPAIR_RE.match(line.strip())
        if lm:
            rel = lm.group(1)
            if RELATION_PRIORITY.get(rel, -1) > best_priority:
                best_priority = RELATION_PRIORITY[rel]
                best_relation = rel

    return best_relation, int(n_implies > 0), n_implies


# ── Binary provenance ────────────────────────────────────────────────────────

def parse_version_output(text: str) -> dict[str, str]:
    """Parse `<binary> --version` output into its key=value pairs.

    The binary prints one `key=value` line per fact (commit, commit_short,
    dirty). Lines without a `=` are ignored, so a future banner line cannot
    break the parse.
    """
    fields: dict[str, str] = {}
    for line in text.splitlines():
        key, sep, value = line.partition("=")
        if sep:
            fields[key.strip()] = value.strip()
    return fields


def binary_version(bin_path: Path) -> dict[str, str]:
    """Ask a binary what it was built from. Once per campaign, not per run.

    Deliberately not `git rev-parse`: the working tree says what the source is
    now, and the binary says what it was compiled from. Those diverge every
    time a fix lands without a rebuild, and that gap is exactly what a recorded
    commit is for. A binary that predates --version exits non-zero and reads as
    UNKNOWN_COMMIT, which the staleness check then treats as stale — it is, by
    definition, older than this script.
    """
    unknown = {"commit": UNKNOWN_COMMIT, "commit_short": UNKNOWN_COMMIT,
               "dirty": ""}
    try:
        proc = subprocess.run([str(bin_path), "--version"], check=True,
                              timeout=60, capture_output=True, text=True)
    except (OSError, subprocess.SubprocessError):
        return unknown
    fields = parse_version_output(proc.stdout)
    if "commit" not in fields:
        return unknown
    return {**unknown, **fields}


def git_result(args: list[str], root: Path,
               timeout: float | None = None) -> tuple[str | None, str | None]:
    """``(stripped stdout, None)`` of `git -C root <args>`, or ``(None, why)``.

    `why` is the last line git wrote to stderr, or a note of the exit status
    when it wrote none. The except stays this wide on purpose: narrowing it to
    CalledProcessError turns a box without git into a crash at campaign launch
    rather than an unknown commit. campaign.py shares this for its own calls.
    """
    try:
        proc = subprocess.run(["git", "-C", str(root), *args],
                              timeout=timeout, capture_output=True, text=True)
    except (OSError, subprocess.SubprocessError) as exc:
        return None, f"git {args[0]}: {exc}"
    if proc.returncode != 0:
        tail = [ln.strip() for ln in proc.stderr.splitlines() if ln.strip()]
        return None, (tail[-1] if tail
                      else f"git {args[0]} exit {proc.returncode}")
    return proc.stdout.strip(), None


def git_output(*args: str) -> str | None:
    """Stripped stdout of `git -C REPO_ROOT <args>`, or None if there is none.

    One None covers every way the answer can be absent — git missing from
    PATH, a non-zero exit, a timeout, empty output — because each caller
    substitutes the same fallback for all of them.
    """
    out, _ = git_result(list(args), REPO_ROOT, timeout=60)
    return out or None


def working_tree_head() -> str | None:
    """HEAD of the checkout this script lives in, or None outside a work tree."""
    return git_output("rev-parse", "HEAD")


def git_describe() -> str:
    described = git_output("describe", "--always", "--dirty", "--tags")
    return described or UNKNOWN_COMMIT


def git_branch() -> str:
    branch = git_output("rev-parse", "--abbrev-ref", "HEAD")
    return branch or UNKNOWN_COMMIT


def staleness_problems(versions: dict[str, dict[str, str]],
                       head: str | None) -> list[str]:
    """Reasons the binaries must not be trusted to represent HEAD.

    Empty means every binary reports a clean build of the working tree's HEAD.
    """
    problems: list[str] = []
    for name, version in versions.items():
        if version["commit"] == UNKNOWN_COMMIT:
            problems.append(
                f"{name} does not report a commit: it predates --version, or "
                f"was built outside a git work tree")
            continue
        if version.get("dirty") == "1":
            problems.append(
                f"{name} was built from a modified working tree "
                f"({version['commit_short']}-dirty), so its commit does not "
                f"identify the code that ran")
        if head is not None and version["commit"] != head:
            problems.append(
                f"{name} was built from {version['commit_short']}, but the "
                f"working tree is at {head[:7]}")
    return problems


def enforce_binary_freshness(versions: dict[str, dict[str, str]],
                             head: str | None, allow_stale: bool) -> None:
    problems = staleness_problems(versions, head)
    if not problems:
        return
    bar = "!" * 72
    print(f"\n{bar}")
    print("STALE BINARY: the binaries do not match this working tree.")
    for problem in problems:
        print(f"  - {problem}")
    print("A campaign run against a binary that predates a fix produces "
          "numbers\nthat look valid and are not. Rebuild "
          "(cmake --workflow --preset release)\nor pass --allow-stale-binary "
          "if the mismatch is deliberate.")
    print(f"{bar}\n")
    if not allow_stale:
        sys.exit("Refusing to start with a stale binary.")
    print("Continuing anyway (--allow-stale-binary).\n")


def write_manifest(path: Path, profile_name: str, profile: dict,
                   versions: dict[str, dict[str, str]], head: str | None,
                   jobs: int, specs: list, seeds: list,
                   sweeps: set | None) -> None:
    """Record what this host ran, beside the CSV it appends to.

    The CSV carries the binary commit per row, but nothing else about the
    launch: which branch, which levels, how many workers. Reconstructing that
    afterwards from config mtimes is guesswork; this writes it down at run time
    instead.
    """
    manifest = {
        "profile": profile_name,
        "hostname": socket.gethostname(),
        "started": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
        "git": {
            "branch": git_branch(),
            "describe": git_describe(),
            "head": head or UNKNOWN_COMMIT,
        },
        "binaries": {
            name: {"path": str(bin_path), **versions[name]}
            for name, bin_path in (("peredur", PEREDUR_BIN),
                                   ("compare", COMPARE_BIN))
        },
        "sweep": {
            "schemes": profile["schemes"],
            "weakenings": profile["weakenings"],
            "metrics": profile["metrics"],
            "sweeps": sorted(sweeps) if sweeps is not None else None,
            # Restricted to the sweeps this launch asked for: a profile's level
            # map covers sweeps a --sweeps run never touches, and recording
            # those makes the manifest describe a campaign that did not happen.
            "levels": {k: v for k, v in profile["levels"].items()
                       if sweeps is None or k in sweeps},
            "specs": list(specs),
            "seeds": list(seeds),
            "jobs": jobs,
            "configs_dir": str(profile["configs_dir"]),
            "results_dir": str(profile["results_dir"]),
            "results_csv": str(profile["results_csv"]),
        },
    }
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(manifest, indent=2) + "\n")


PLAN_FIELDS = ["sweep", "level_name", "selection", "weakening", "metric",
               "repair_mode", "spec", "seed"]


def write_plan(manifest: Path, runs: dict, row_key) -> Path:
    """Every result row this launch planned, done or not, beside its manifest.

    The CSV holds only the rows that finished, so a run that never wrote one
    is invisible in it. Written per host and per launch, this file is what a
    close checks the collected rows against (archive_campaign.py close
    --plan), so coverage needs neither the configs nor a binary afterwards.
    """
    path = manifest.with_name(manifest.name.replace("-manifest-", "-plan-")
                              ).with_suffix(".csv")
    rows = sorted(row_key(key, sweep, level)
                  for key, row_list in runs.items()
                  for sweep, level in row_list)
    with path.open("w", newline="") as fh:
        writer = csv.writer(fh)
        writer.writerow(PLAN_FIELDS)
        writer.writerows(rows)
    return path


def manifest_path(results_csv: Path, launch: str = "") -> Path:
    """One manifest per host beside the CSV; campaigns run on av2 and av3 at
    once and merge into one file, so a shared name would have them overwrite
    each other. `launch` sets apart the profiles that append to one CSV, so
    the second phase keeps the first's manifest and plan."""
    host = socket.gethostname().split(".")[0]
    stem = f"{results_csv.stem}-{launch}" if launch else results_csv.stem
    return results_csv.with_name(f"{stem}-manifest-{host}.json")


# ── CSV helpers ───────────────────────────────────────────────────────────────

def load_done_set(csv_path: Path) -> set:
    done: set = set()
    if not csv_path.exists():
        return done
    with open(csv_path, newline="") as f:
        for row in csv.DictReader(f):
            done.add((row["sweep"], row["level_name"], row["selection"],
                      row["weakening"], row["metric"], row["repair_mode"],
                      row["spec"], int(row["seed"])))
    return done


def append_row(csv_path: Path, row: dict, fieldnames: list) -> None:
    write_header = not csv_path.exists() or csv_path.stat().st_size == 0
    with open(csv_path, "a", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=fieldnames, extrasaction="ignore")
        if write_header:
            writer.writeheader()
        writer.writerow(row)


# ── Core runner ───────────────────────────────────────────────────────────────

def derive_config(config_path: Path, output_dir: Path, parallel_k: int) -> Path:
    """Write a copy of the level's TOML with `parallel = k` under [runtime].

    Caps PEREDUR's internal thread pool so that --jobs concurrent runs do not
    oversubscribe the machine (PEREDUR defaults to hardware_concurrency).

    A config that already states `parallel` is copied through unchanged. The cap
    exists to fill in for a config that says nothing, so that jobs * parallel
    stays near the core count; a stated value is the campaign's own claim about
    how each run is meant to execute, and overwriting it silently makes the
    thread pool a function of --jobs rather than of the design. gen_configs.py
    emits the key only under --parallel, which a campaign passes deliberately.
    """
    text = config_path.read_text()
    line = f"parallel = {parallel_k}"
    if not re.search(r"(?m)^\s*parallel\s*=", text):
        if re.search(r"(?m)^\[runtime\]\s*$", text):
            text = re.sub(r"(?m)^\[runtime\]\s*$", f"[runtime]\n{line}",
                          text, count=1)
        else:
            text = text.rstrip("\n") + f"\n\n[runtime]\n{line}\n"
    derived = output_dir / "config.toml"
    derived.write_text(text)
    return derived


# Seconds a run is given, after SIGTERM at the harness cap, to write its
# stats-only run.json (stopped_by "killed") and exit before it is sent SIGKILL.
TERM_GRACE_S = 30


def write_harness_record(output_dir: Path, outcome: str, wall: float,
                         timeout: int, returncode: int | None = None,
                         exited_on_term: bool | None = None) -> None:
    """How the harness saw a run end, in the run's own directory.

    A crash returns no CSV row and a capped run writes no finished run.json, so
    without this a reduction over run directories alone cannot tell the two
    apart, nor name the host a run's wall time was measured on. For a capped
    run (outcome `timeout`), `exited_on_term` says whether it exited within
    `term_grace_s` of SIGTERM, having written its stats-only run.json, or was
    sent SIGKILL; it is null for every other outcome.
    """
    record = {"outcome": outcome, "host": socket.gethostname(),
              "wall_s": wall, "timeout_s": timeout, "returncode": returncode,
              "term_grace_s": TERM_GRACE_S, "exited_on_term": exited_on_term}
    (output_dir / "harness.json").write_text(json.dumps(record, indent=1) + "\n")


def run_capped(cmd: list[str], timeout: float, log_file,
               grace: float = TERM_GRACE_S) -> tuple[int, bool | None]:
    """Run `cmd` under a wall-clock cap; return (returncode, exited_on_term).

    At the cap the run is sent SIGTERM and given `grace` seconds to exit,
    then SIGKILL. exited_on_term is None for a run that ended before the cap,
    and otherwise says whether SIGTERM alone ended it. PEREDUR's tool children
    die with it either way (PR_SET_PDEATHSIG, and end of file on a tool
    server's stdin), as they did when the cap sent SIGKILL at once.
    """
    proc = subprocess.Popen(cmd, stdout=log_file, stderr=subprocess.STDOUT)
    try:
        try:
            return proc.wait(timeout=timeout), None
        except subprocess.TimeoutExpired:
            proc.send_signal(signal.SIGTERM)
        try:
            return proc.wait(timeout=grace), True
        except subprocess.TimeoutExpired:
            proc.kill()
            return proc.wait(), False
    except BaseException:
        proc.kill()
        proc.wait()
        raise


def run_one(config_path: Path, sweep: str, level_name: str, spec_name: str,
            seed: int, timeout: int, results_dir: Path, parallel_k=None,
            run_id: str | None = None,
            compare_timeout: int = COMPARE_TIMEOUT_S) -> dict | None:
    """Execute PEREDUR (+ compare) once; return the metric columns.

    The returned dict carries spec/seed and all metric fields but no
    sweep/level/selection columns — the caller stamps those per emitted
    (alias) row.

    `run_id` names the output directory and must be unique per executed run;
    the caller passes one that includes every crossed factor (selection scheme,
    and weakening state where the profile crosses it), since the same
    (sweep, level, spec, seed) is run once per factor combination and two of
    them would otherwise share a directory and read each other's repair_*.json.
    `run_id` does not encode the operating point, so profiles that differ only
    in that must pass different `results_dir`s for the same reason.
    """
    spec = SPECS[spec_name]

    if run_id is None:
        run_id = f"sweep_{sweep}_{level_name}_{spec_name}_seed{seed:02d}"
    output_dir = results_dir / run_id
    output_dir.mkdir(parents=True, exist_ok=True)

    effective_config = config_path
    if parallel_k is not None:
        effective_config = derive_config(config_path, output_dir, parallel_k)

    cmd = [
        str(PEREDUR_BIN),
        "--input", str(spec["input"]),
        "--output-dir", str(output_dir),
        "--config", str(effective_config),
        "--seed", str(seed),
    ]

    log_path = output_dir / "run.log"

    t_start = time.monotonic()
    with open(log_path, "wb") as log_file:
        returncode, exited_on_term = run_capped(cmd, timeout, log_file)
    wall = round(time.monotonic() - t_start, 2)
    # A run past the cap counts as capped whatever it wrote in the grace: a
    # stats-only run.json, or (signalled as it finished) a finished one.
    timed_out = exited_on_term is not None
    if timed_out:
        write_harness_record(output_dir, "timeout", wall, timeout, returncode,
                             exited_on_term)
        how = ("exited on SIGTERM" if exited_on_term
               else f"SIGKILL after {TERM_GRACE_S}s grace")
        print(f"    [{run_id}] TIMEOUT after {timeout}s, {how}"
              f"  (see {log_path})")
    elif returncode != 0:
        if returncode == 1 and is_tooling_error(log_path):
            write_harness_record(output_dir, "tooling-error", wall,
                                 timeout, returncode)
            print(f"    [{run_id}] TOOLING ERROR: scoring tooling failed"
                  f" — recorded, not scored  (see {log_path})")
            return tooling_error_row(spec_name, seed, wall, log_path)
        write_harness_record(output_dir, "crash", wall, timeout, returncode)
        ctx = tail_line(log_path)
        print(f"    [{run_id}] ERROR: PEREDUR exited {returncode}"
              f"  (see {log_path})" + (f"\n           {ctx}" if ctx else ""))
        return None
    else:
        write_harness_record(output_dir, "exited", wall, timeout, 0)

    n_repairs, best_fitness = parse_repair_files(output_dir)

    base = {
        "spec": spec_name,
        "seed": seed,
        "found_repair": int(n_repairs > 0),
        "n_repairs": n_repairs,
        "best_fitness": "" if math.isnan(best_fitness) else round(best_fitness, 6),
        "wall_time_s": wall,
        "timed_out": int(timed_out),
        "compare_timed_out": 0,
        "n_dropped": parse_dropped(log_path),
        "tooling_error": 0,
    }

    if n_repairs == 0 or timed_out:
        return {**base, "best_relation": "none", "implies_ideal": 0, "n_implies": 0}

    # A spec with no fixes/ has nothing to compare against; compare would exit
    # non-zero and the row would read as a broken run.
    if not Path(spec["ideals_dir"]).is_dir():
        return {**base, "best_relation": "no-ideals", "implies_ideal": 0,
                "n_implies": 0}

    # compare's cost scales with n_repairs * n_ideals, so an arm that produces
    # more repairs hits the timeout more often. Scoring that as implies_ideal = 0
    # would read a *slower* comparison as a *worse* repair and bias the
    # comparison against exactly the arm under test, so the timeout is recorded
    # in its own column for the analysis to exclude rather than folded into the
    # response. A compare that failed for any other reason keeps the old
    # behaviour: it is a broken run, not a censored measurement.
    compare_timed_out = False
    # compare's pool takes the run's share of the CPUs too, or every job's
    # compare sizes its pool to the whole host.
    compare_cmd = [str(COMPARE_BIN), "--repairs", str(output_dir),
                   "--ideals", str(spec["ideals_dir"])]
    if parallel_k is not None:
        compare_cmd += ["--jobs", str(parallel_k)]
    try:
        result = subprocess.run(
            compare_cmd,
            check=True, timeout=compare_timeout, capture_output=True, text=True,
        )
        best_rel, implies_ideal, n_implies = parse_compare_output(result.stdout)
    except subprocess.TimeoutExpired:
        print(f"    [{run_id}] WARN: compare timed out after {compare_timeout}s "
              f"on {n_repairs} repairs — recorded, not scored")
        compare_timed_out = True
        best_rel, implies_ideal, n_implies = "unknown", 0, 0
    except subprocess.CalledProcessError as e:
        print(f"    [{run_id}] WARN: compare failed — {e}")
        best_rel, implies_ideal, n_implies = "unknown", 0, 0

    return {**base, "best_relation": best_rel, "implies_ideal": implies_ideal,
            "n_implies": n_implies, "compare_timed_out": int(compare_timed_out)}


# ── Entry point ───────────────────────────────────────────────────────────────

def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--profile", choices=list(PROFILES), required=True,
                        help="Experiment profile")
    parser.add_argument("--jobs", type=int, metavar="N",
                        help="Concurrent runs (default: per profile)")
    parser.add_argument("--sweeps", nargs="+", metavar="SWEEP",
                        help="Sweeps to run (default: per profile)")
    parser.add_argument("--specs", nargs="+", choices=list(SPECS),
                        metavar="SPEC",
                        help="Specs to run (default: per profile)")
    parser.add_argument("--registry", nargs="+", metavar="LANGUAGE/ROLE",
                        help="Specs to run, chosen from examples/registry/ "
                             "by language and role, e.g. tlsf/subject or "
                             "fretish/candidate")
    parser.add_argument("--seeds", nargs="+", type=int, metavar="N",
                        help="Seeds to run (default: per profile)")
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("--no-resume", action="store_true",
                        help="Re-run even if a result already exists in the CSV")
    parser.add_argument("--allow-stale-binary", action="store_true",
                        help="Warn instead of refusing when the binaries were "
                             "not built from the working tree's HEAD")
    args = parser.parse_args()

    profile = PROFILES[args.profile]
    jobs = args.jobs if args.jobs else profile["default_jobs"]
    if jobs < 1:
        sys.exit("--jobs must be >= 1")
    if args.specs and args.registry:
        sys.exit("--specs and --registry are exclusive")
    if args.registry:
        try:
            specs = registry_selection(args.registry)
        except ValueError as exc:
            sys.exit(str(exc))
        if not specs:
            sys.exit(f"--registry {' '.join(args.registry)} selects nothing")
    else:
        specs = args.specs or profile["specs"]
    seeds = args.seeds if args.seeds is not None else profile["seeds"]
    results_csv: Path = profile["results_csv"]
    configs_dir: Path = profile["configs_dir"]
    results_dir: Path = profile["results_dir"]

    # Validate binaries (skipped for --dry-run so plans work without a build)
    head = working_tree_head()
    unknown_version = {"commit": UNKNOWN_COMMIT, "commit_short": UNKNOWN_COMMIT,
                       "dirty": ""}
    versions = {"peredur": dict(unknown_version),
                "compare": dict(unknown_version)}
    if not args.dry_run:
        for bin_path in [PEREDUR_BIN, COMPARE_BIN]:
            if not bin_path.exists():
                sys.exit(
                    f"Binary not found: {bin_path}\n"
                    f"Run: cmake --workflow --preset release"
                )
        # Once, at startup: every run of this campaign uses these binaries, so
        # asking per run would cost thousands of subprocesses to learn one fact.
        versions = {"peredur": binary_version(PEREDUR_BIN),
                    "compare": binary_version(COMPARE_BIN)}

    def version_label(name: str) -> str:
        version = versions[name]
        suffix = "-dirty" if version.get("dirty") == "1" else ""
        return f"{name} {version['commit_short']}{suffix}"

    print("=" * 64)
    print(f"  Profile: {args.profile}")
    print(f"    jobs:    {jobs}")
    print(f"    specs:   {', '.join(specs)}")
    print(f"    seeds:   {min(seeds)}-{max(seeds)} ({len(seeds)} seeds)")
    print(f"    configs: {configs_dir}")
    print(f"    runs:    {results_dir}")
    print(f"    results: {results_csv}")
    print(f"    binary:  {version_label('peredur')}, "
          f"{version_label('compare')}")
    print("=" * 64)

    if not args.dry_run:
        enforce_binary_freshness(versions, head, args.allow_stale_binary)

    # Collect config files
    if not configs_dir.exists():
        sys.exit(
            f"No configs found at {configs_dir}\n"
            f"Run: python3 scripts/arm_configs.py write <campaign directory>"
        )
    def _config_sort_key(item: tuple) -> tuple:
        cell, p = item
        sweep, _, level_value = extract_metadata(p)
        numeric = isinstance(level_value, (int, float))
        return (cell, sweep, 0 if numeric else 1,
                level_value if numeric else 0, str(p))

    wanted_schemes = profile["schemes"]
    # One cell per (scheme, weakening, metric) directory the profile reads.
    cells = [(s, w, m) for s in wanted_schemes
             for w in profile["weakenings"] for m in profile["metrics"]]
    all_configs = sorted(
        ((cell, c) for cell in cells
         for c in configs_dir.joinpath(*cell).glob("sweep_*.toml")),
        key=_config_sort_key)
    if not all_configs:
        sys.exit(
            f"No configs found under {configs_dir} for scheme(s) "
            f"{', '.join(wanted_schemes)}"
        )
    configs_by_key = {(*cell, *extract_metadata(c)[:2]): c
                      for cell, c in all_configs}

    if args.sweeps:
        wanted_sweeps = {s.upper() for s in args.sweeps}
    elif profile["sweeps"] is not None:
        wanted_sweeps = set(profile["sweeps"])
    else:
        wanted_sweeps = None  # every sweep found

    def selected(item: tuple) -> bool:
        sweep, level_name, _ = extract_metadata(item[1])
        if wanted_sweeps is not None and sweep not in wanted_sweeps:
            return False
        allowed = profile["levels"].get(sweep)
        return allowed is None or level_name in allowed

    selected_configs = [c for c in all_configs if selected(c)]
    if not selected_configs:
        sys.exit("No matching config files found.")

    # Aliasing holds within one (scheme, weakening, metric) cell: wkoff/log's
    # D/ptrig0.5 aliases onto wkoff/log's C/default, never onto another
    # cell's. The byte-identity check enforces it, since the configs differ on
    # the factor keys.
    active_aliases = {
        cell: verify_aliases(configs_by_key, cell, profile["baseline_aliases"])
        for cell in cells}

    done = set() if args.no_resume else load_done_set(results_csv)

    # Build the plan as the set of desired result rows, grouped by the
    # canonical run that produces them: (sweep, level, spec, seed) →
    # list of (sweep, level_name) rows to emit (aliases share one execution).
    runs: dict[tuple, list] = {}
    n_rows = n_aliased = 0
    for cell, cfg in selected_configs:
        sweep, level_name, _ = extract_metadata(cfg)
        canon = active_aliases[cell].get(
            (sweep, level_name), (sweep, level_name))
        for spec_name in specs:
            for seed in seeds:
                n_rows += 1
                if canon != (sweep, level_name):
                    n_aliased += 1
                key = (*cell, canon[0], canon[1], spec_name, seed)
                runs.setdefault(key, []).append((sweep, level_name))

    def row_key(key: tuple, sweep: str, level_name: str) -> tuple:
        scheme, weakening, metric, _, _, spec_name, seed = key
        return (sweep, level_name, scheme, weakening, metric, REPAIR_MODE,
                spec_name, seed)

    n_done = sum(
        1
        for key, row_list in runs.items()
        for sweep, level_name in row_list
        if row_key(key, sweep, level_name) in done
    )
    # Seed-major, so that killing the run at a wall-clock deadline leaves a
    # balanced design: every level sampled at the same seeds, just fewer of
    # them. The natural (config-major) order would instead finish the first
    # levels and leave the last ones at zero seeds, which is not analysable.
    #
    # Within a seed the order is spec, then the factor cell, so the arms of a
    # comparison run adjacently: at any kill point two cells of the same spec
    # and seed differ by at most one run. A profile whose factor is the thing
    # under test depends on that ordering for its design to survive an early
    # stop, not merely on its seeds being disjoint across hosts.
    def execution_order(key: tuple) -> tuple:
        (scheme, weakening, metric, c_sweep, c_level, spec_name, seed) = key
        return (seed, spec_name, scheme, weakening, metric, c_sweep, c_level)

    to_execute = sorted(
        (key for key, row_list in runs.items()
         if any(row_key(key, s, l) not in done for s, l in row_list)),
        key=execution_order,
    )
    print(f"Plan: {n_rows} result rows ({n_aliased} via aliasing), "
          f"{n_done} already done; {len(to_execute)} runs to execute")

    if args.dry_run:
        # Same order as `to_execute`. Printing the dict's config-major
        # insertion order instead would show every run of the first factor cell
        # before any of the second, which is what the ordering above exists to
        # avoid -- so the plan a launch is checked against would misreport the
        # one property (balance under an early stop) it is read to confirm.
        for key, row_list in sorted(runs.items(),
                                    key=lambda kv: execution_order(kv[0])):
            (scheme, weakening, metric, c_sweep, c_level,
             spec_name, seed) = key
            for sweep, level_name in row_list:
                tags = []
                if (sweep, level_name) != (c_sweep, c_level):
                    tags.append(f"(alias of {c_sweep}/{c_level})")
                if row_key(key, sweep, level_name) in done:
                    tags.append("(skip)")
                print(f"  {scheme}/{weakening}/{metric}/sweep_{sweep}_{level_name}"
                      f"  spec={spec_name}  seed={seed:02d}"
                      + ("  " + " ".join(tags) if tags else ""))
        return

    results_dir.mkdir(parents=True, exist_ok=True)
    results_csv.parent.mkdir(parents=True, exist_ok=True)

    manifest = manifest_path(results_csv, profile.get("launch", ""))
    write_manifest(manifest, args.profile, profile, versions, head, jobs,
                   specs, seeds, wanted_sweeps)
    print(f"Manifest: {manifest}")
    plan = write_plan(manifest, runs, row_key)
    print(f"Plan: {plan}")

    # Cap each run's internal thread pool so jobs * parallel ≈ core count.
    # The count is the CPUs this process may run on: under a campaign's
    # `confine` taskset, os.cpu_count() still reports the whole host. With one
    # job the engine reads its affinity itself.
    parallel_k = max(1, usable_cpus() // jobs) if jobs > 1 else None
    if parallel_k is not None:
        print(f"Per-run PEREDUR thread pool capped at parallel = {parallel_k}")

    lock = threading.Lock()
    state = {"completed": 0, "errors": 0, "rows_written": 0}
    n_exec = len(to_execute)
    t0 = time.monotonic()

    def execute(key: tuple) -> None:
        (scheme, weakening, metric, c_sweep, c_level, spec_name, seed) = key
        cfg = configs_by_key[(scheme, weakening, metric, c_sweep, c_level)]
        timeout = profile["timeout_caps"][spec_name]
        run_id = (f"sweep_{c_sweep}_{c_level}_{scheme}_{weakening}_{metric}"
                  f"_{spec_name}_seed{seed:02d}")
        with lock:
            print(f"[start]      {run_id}  (timeout {timeout}s)", flush=True)

        result = run_one(cfg, c_sweep, c_level, spec_name, seed,
                         timeout, results_dir, parallel_k, run_id,
                         profile.get("compare_timeout", COMPARE_TIMEOUT_S))

        with lock:
            state["completed"] += 1
            n = state["completed"]
            elapsed = time.monotonic() - t0
            eta = elapsed / n * (n_exec - n)
            if result is None:
                state["errors"] += 1
                print(f"[{n}/{n_exec}]  {run_id}  FAILED"
                      f"  ETA {eta/60:.1f}min", flush=True)
                return
            for sweep, level_name in runs[key]:
                if row_key(key, sweep, level_name) in done:
                    continue
                row = {**result, "sweep": sweep, "level_name": level_name,
                       "level_value": level_value_of(level_name),
                       "selection": scheme, "weakening": weakening,
                       "metric": metric, "repair_mode": REPAIR_MODE,
                       # The abbreviated hash, since this is a column a human
                       # reads; the manifest beside the CSV keeps the full one.
                       "commit": versions["peredur"]["commit_short"],
                       "dirty": versions["peredur"].get("dirty", "")}
                append_row(results_csv, row, CSV_FIELDS)
                done.add(row_key(key, sweep, level_name))
                state["rows_written"] += 1
            what = ("tooling error" if result.get("tooling_error")
                    else "done")
            print(f"[{n}/{n_exec}]  {run_id}  {what} in {result['wall_time_s']}s"
                  f"  ETA {eta/60:.1f}min", flush=True)

    with ThreadPoolExecutor(max_workers=jobs) as pool:
        list(pool.map(execute, to_execute))

    elapsed_total = time.monotonic() - t0
    print(
        f"\nDone. {state['completed']} runs ({state['rows_written']} rows) "
        f"in {elapsed_total/60:.1f} min, {state['errors']} errors."
        f"\nResults: {results_csv}"
    )


if __name__ == "__main__":
    main()
