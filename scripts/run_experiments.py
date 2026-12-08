#!/usr/bin/env python3
"""Run parameter sweep experiments and collect metrics to a results CSV.

A profile selects which (sweep, level, spec, seed) combinations run and which
CSV they land in (see PROFILES below and scripts/README.md). --profile is
required: there is no default campaign.

Usage:
    python scripts/run_experiments.py --profile fretish-order              # one profile
    python scripts/run_experiments.py --profile fretish-order --jobs 8     # 8 parallel runs
    python scripts/run_experiments.py --profile fretish-order --sweeps O   # specific sweeps
    python scripts/run_experiments.py --profile fretish-order --specs fsm  # specific specs
    python scripts/run_experiments.py --profile fretish-order --seeds 0 1  # specific seeds
    python scripts/run_experiments.py --profile fretish-order --dry-run    # print plan only
    python scripts/run_experiments.py --profile fretish-order --no-resume  # ignore results

Every row records the commit the PEREDUR binary was built from, read once at
startup from `peredur --version` rather than from the working tree — the two
diverge whenever a fix lands without a rebuild. A launch whose binary does not
match HEAD, or was built dirty, is refused; --allow-stale-binary downgrades
that to a warning. A per-host manifest lands beside the results CSV with the
branch, describe, binary commits and the sweep the launch asked for.
"""

import argparse
import csv
import json
import math
import os
import re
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
RESULTS_DIR = EXPERIMENTS_DIR / "results"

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

# The FRETISH order-search evaluation (experiments/2026-11-05-fretish-order).
# The small set runs every arm of sweep O (profile fretish-order); the large
# set runs base, full and the random baseline only (fretish-order-large), at
# fewer jobs and more threads per run.
FRETISH_ORDER_SMALL: tuple[str, ...] = (
    "fsm", "fsm-timing", "fsm-combined", "mode-arbiter", "takeoff",
    "liquid-mixer", "valu3s-uc6", "fsm-lmcps", "lift-plus-cruise-mini",
)
FRETISH_ORDER_LARGE: tuple[str, ...] = (
    "lift-plus-cruise-full", "rad", "ventilator-controller",
)
# rad's cores, run under every arm of the small set
# (experiments/2026-11-09-fretish-order-cores, profile fretish-order-cores).
FRETISH_ORDER_CORES: tuple[str, ...] = tuple(
    s for s in FRETISH_SPECS if s.startswith("rad-core-"))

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
    # has no fixes/ dir: see H2H_UNSCOREABLE for why no valid ideal exists.
    "lily11": _spec("lily11", "tlsf"),
    "lily15": _spec("lily15", "tlsf"),
    "lily16": _spec("lily16", "tlsf"),
    "humanoid-503": _spec("humanoid-503", "tlsf"),
    "humanoid-742": _spec("humanoid-742", "tlsf"),
    "pcar-v2-888": _spec("pcar-v2-888", "tlsf"),
}

# The head-to-head corpus IS the AuRUS paper's evaluation set: the 26
# specifications the paper's tables evaluate. Both arms target all 26, so this
# is the campaign's declared scope rather than whatever PEREDUR happens to be
# able to run today.
#
# amba, codesample-un1 and codesample-un2 are not rows in the paper's tables,
# so they are not in this list. They keep their PEREDUR families and ideals
# for the ablation corpus.
#
# takeoff-tlsf is out because both of its upstream "genuine" fixes are invalid
# (one truncated, one unsatisfiable).
H2H_TLSF_SPECS: list[str] = [
    # Literature (5)
    "arbiter-aurus", "lift", "minepump", "rg1", "rg2",
    # SYNTCOMP (13)
    "detector-aurus", "full-arbiter-aurus", "lily02", "lily11", "lily15",
    "lily16", "load-balancer-aurus", "ltl2dba-r-2", "ltl2dba-theta-2",
    "ltl2dba27", "prioritized-arbiter-aurus", "round-robin-arbiter-aurus",
    "simple-arbiter-aurus",
    # SYNTECH15 (8)
    "gyro-var1", "gyro-var2", "humanoid-458", "humanoid-503", "humanoid-531",
    "humanoid-741", "humanoid-742", "pcar-v2-888",
]

# The gap between the declared scope above and what PEREDUR can currently run,
# named rather than silently subtracted. A family lands here until it has an
# `examples/<name>/` with a spec and at least one lint-clean ideal; the PEREDUR
# arm runs `H2H_TLSF_SPECS` minus this list, and `test_experiment_paths.py`
# asserts the two partition exactly, so importing a family fails that test
# until it is struck off here.
H2H_PENDING_IMPORT: list[str] = []

# Imported, but permanently unscoreable, so held out of the PEREDUR arm rather
# than left pending as though an import would fix it.
#
# humanoid-741's own input is ill-separated: both ASSUME conjuncts constrain
# the environment relative to the robot's own outputs, and the robot can force
# them false (entering move mode 11 once and never returning defeats
# `G(nmm=11 -> F(!obstacle && nmm=11))`). That is unreachable for the operators
# to fix, not merely hard. Well-separation reads the assumption side alone, so
# removing a guarantee cannot affect it, and the only assumption-side move is
# appending an ASSUME conjunct -- which strengthens the conjunction and can
# only make it easier to force false. Every descendant is therefore
# ill-separated too, the output gate rejects all of them, and the family would
# contribute a guaranteed zero to the PEREDUR arm while costing a full seed
# sweep to produce it.
#
# Note this is not the FRETISH input-screen case in docs/dev/algorithm.md, where
# an ill-separated input is warned about rather than rejected because a
# descendant may fix the property. On the TLSF assumption side no descendant
# can. A semantically sound repair does exist -- dropping the `G(!next_head)`
# ASSERT that `mucs` names makes it realizable -- but it is outside the
# operators' image, so no ideal built on it would be a fair target either.
H2H_UNSCOREABLE: list[str] = ["humanoid-741"]

# What the PEREDUR arm can run right now.
H2H_TLSF_READY: list[str] = [
    s for s in H2H_TLSF_SPECS
    if s not in H2H_PENDING_IMPORT and s not in H2H_UNSCOREABLE
]

# Unified lookup for run_one()/--specs; each profile picks its own subset.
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
# README.md there): 279 of the 413, each named as its TLSF source with the
# prefix "scf-". A directory holding only unrepresentable.json has no
# translation and is left out. The 47 equivalent-after-lift translations state
# A -> (g0 & g1), which is weaker than the source's g0 & (A -> g1), so they
# need not be unrealisable: realize finds scf-checkdoor-c2b9e44d realisable.
# Like the TLSF specs, none has an ideal.
SYNTCOMP_FRET_DIR = EXAMPLES_DIR / "syntcomp-unreal-fret"
SYNTCOMP_FRET_SPECS: dict[str, dict[str, Path]] = {
    f"scf-{d.name}": {"input": d / "spec.json", "ideals_dir": d / "fixes"}
    for d in sorted(SYNTCOMP_FRET_DIR.iterdir()) if (d / "spec.json").is_file()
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

# The unrealisable SYNTECH17 imports (examples/psp-syntech, written by
# scripts/import_spectra.py; manifest.csv). None has an ideal, and none uses
# an event-delimited scope.
SYNTECH_DIR = EXAMPLES_DIR / "psp-syntech"
PSP_SYNTECH_UNREALISABLE: tuple[str, ...] = (
    "SimpleVehicle_VehicleSpec_79",
    "AirportShuttleProject_AirportShuttle1_AirportShuttle_177",
    "SimpleVehicle_VehicleSpec_31",
    "SimpleVehicle_VehicleSpec_78",
    "AirportShuttleProject_AirportShuttle1_AirportShuttle_182",
    "Elevator_cmp_Elevator_88",
    "SimpleVehicle_VehicleSpec_134",
    "AirportShuttleProject_AirportShuttle1_AirportShuttle_183",
    "AirportShuttleProject_AirportShuttle1_AirportShuttle_176",
)
PSP_SYNTECH_SPECS: dict[str, dict[str, Path]] = {
    "syntech-" + name: {"input": SYNTECH_DIR / "specs" / f"{name}.psp",
                        "ideals_dir": SYNTECH_DIR / "fixes" / name}
    for name in PSP_SYNTECH_UNREALISABLE
}
# An import with fewer than two weakenable guarantee slots gives repair too
# little to choose between, so import_spectra.py marks only the rest
# eval_candidate. Since the importer lifts state constraints to patterns, all
# 9 unrealisable imports qualify.
with (SYNTECH_DIR / "manifest.csv").open(newline="") as _f:
    PSP_SYNTECH_EVAL: tuple[str, ...] = tuple(
        "syntech-" + r["spec"] for r in csv.DictReader(_f)
        if r["eval_candidate"] == "True"
        and "syntech-" + r["spec"] in PSP_SYNTECH_SPECS)

# The PSP seeded corpus (examples/psp-seeded, written by scripts/seed_corpus.py):
# each subject is a realisable base with 2 to 4 composed faults
# (sample-mutants --psp-seeded --edit-sizes), with the base as its one ideal,
# as in the FRETISH sideways corpus. Unlike the FRETISH corpora it is tracked;
# selected.txt names the subjects to run, the headline ones and 10 trivially
# reverted controls, as the FRETISH choose.py selects them.
PSP_SEEDED_DIR = EXAMPLES_DIR / "psp-seeded"
PSP_SEEDED_SPECS: dict[str, dict[str, Path]] = _seeded_specs(
    PSP_SEEDED_DIR, ext="psp")

# The TLSF seeded corpus (examples/tlsf-seeded, written by
# scripts/seed_corpus.py): each subject is a realisable base (a TLSF ideal or a
# SYNTCOMP 2019 realisable instance) with 2 to 4 composed faults
# (sample-mutants --tlsf-seeded --edit-sizes), with the base as its one ideal.
# Tracked and selected like the PSP corpus. Names carry the prefix "ts-",
# since a base id repeats a TLSF family's name.
TLSF_SEEDED_DIR = EXAMPLES_DIR / "tlsf-seeded"
TLSF_SEEDED_SPECS: dict[str, dict[str, Path]] = _seeded_specs(
    TLSF_SEEDED_DIR, prefix="ts-", ext="tlsf")

SPECS: dict[str, dict[str, Path]] = {**FRETISH_SPECS, **SEEDED_SPECS,
                                     **SIDEWAYS_SPECS, **TLSF_SPECS,
                                     **SYNTCOMP_UNREAL_SPECS,
                                     **SYNTCOMP_FRET_SPECS, **PSP_SPECS,
                                     **PSP_SYNTECH_SPECS, **PSP_SEEDED_SPECS,
                                     **TLSF_SEEDED_SPECS}

# The SYNTCOMP subjects whose seed-0 run in campaign/syntcomp-unreal (engine
# 953732b) reached the 7200 s cap (89) or ended in a tooling error (44).
SLOW_PROBE_SYNTCOMP: tuple[str, ...] = (
    "sc-alllights-06e9cad4",
    "sc-alllights-2c5b09da",
    "sc-alllights-63831f8c",
    "sc-alllights-aeb1d897",
    "sc-alllights-b209ff21",
    "sc-allshades-66f450a4",
    "sc-assumptions-a50cadd7",
    "sc-checktime-3916ec59",
    "sc-core-4b5a2bad",
    "sc-core-fa4d4ce3",
    "sc-felixspecfixed3-core-b209ff21",
    "sc-felixspecfixed4guaranteesonly-88f351a6",
    "sc-full-arbiter-unreal1-pb-2-24-pe",
    "sc-full-arbiter-unreal1-pb-3-10-pe",
    "sc-full-arbiter-unreal1-pb-3-7-pe",
    "sc-full-arbiter-unreal1-pb-3-8-pe",
    "sc-full-arbiter-unreal1-pb-3-9-pe",
    "sc-full-arbiter-unreal1-pb-4-4-pe",
    "sc-full-arbiter-unreal1-pb-4-5-pe",
    "sc-full-arbiter-unreal2-pb-4-pe",
    "sc-intenddemo-42dc4fff",
    "sc-jarvis-philippe-484face8",
    "sc-lights2-f1477cc5",
    "sc-lightstotal-2c5b09da",
    "sc-load-balancer-unreal1-pb-4-10-pe",
    "sc-load-balancer-unreal1-pb-4-11-pe",
    "sc-load-balancer-unreal1-pb-4-12-pe",
    "sc-load-balancer-unreal1-pb-4-8-pe",
    "sc-load-balancer-unreal1-pb-4-9-pe",
    "sc-load-balancer-unreal1-pb-5-4-pe",
    "sc-load-balancer-unreal1-pb-5-5-pe",
    "sc-load-balancer-unreal1-pb-5-6-pe",
    "sc-load-balancer-unreal1-pb-5-7-pe",
    "sc-load-balancer-unreal2-pb-4-pe",
    "sc-load-balancer-unreal2-pb-5-pe",
    "sc-load-balancer-unreal2-pb-6-pe",
    "sc-ltl2dba-c2-unreal-pb-10-pe",
    "sc-ltl2dba-c2-unreal-pb-11-pe",
    "sc-ltl2dba-c2-unreal-pb-12-pe",
    "sc-ltl2dba-c2-unreal-pb-13-pe",
    "sc-ltl2dba-c2-unreal-pb-14-pe",
    "sc-ltl2dba-c2-unreal-pb-15-pe",
    "sc-ltl2dba-c2-unreal-pb-16-pe",
    "sc-ltl2dba-c2-unreal-pb-25-pe",
    "sc-ltl2dba-c2-unreal-pb-50-pe",
    "sc-ltl2dba-c2-unreal-pb-7-pe",
    "sc-ltl2dba-c2-unreal-pb-8-pe",
    "sc-ltl2dba-c2-unreal-pb-9-pe",
    "sc-ltl2dba-r-pb-10-pe",
    "sc-ltl2dba-r-pb-11-pe",
    "sc-ltl2dba-r-pb-4-pe",
    "sc-ltl2dba-r-pb-5-pe",
    "sc-ltl2dba-r-pb-6-pe",
    "sc-ltl2dba-r-pb-7-pe",
    "sc-ltl2dba-r-pb-8-pe",
    "sc-ltl2dba-theta-pb-10-pe",
    "sc-ltl2dba-theta-pb-100-pe",
    "sc-ltl2dba-theta-pb-12-pe",
    "sc-ltl2dba-theta-pb-14-pe",
    "sc-ltl2dba-theta-pb-16-pe",
    "sc-ltl2dba-theta-pb-25-pe",
    "sc-ltl2dba-theta-pb-50-pe",
    "sc-ltl2dba-theta-pb-6-pe",
    "sc-ltl2dba-theta-pb-7-pe",
    "sc-ltl2dba-theta-pb-8-pe",
    "sc-morning-14a3b3a2",
    "sc-morning-4b5e6eaa",
    "sc-morning-c92eb242",
    "sc-morning-f1477cc5",
    "sc-morning-f2774e0b",
    "sc-morning2-1cf58fc1",
    "sc-onecountergui",
    "sc-onecounterguia1",
    "sc-onecounterguia2",
    "sc-onecounterguia3",
    "sc-onecounterguia4",
    "sc-onecounterguia5",
    "sc-onecounterguia6",
    "sc-onecounterguia7",
    "sc-onecounterguia8",
    "sc-prioritized-arbiter-unreal1-pb-3-16-pe",
    "sc-prioritized-arbiter-unreal1-pb-4-13-pe",
    "sc-prioritized-arbiter-unreal1-pb-4-15-pe",
    "sc-prioritized-arbiter-unreal1-pb-4-16-pe",
    "sc-prioritized-arbiter-unreal1-pb-5-16-pe",
    "sc-prioritized-arbiter-unreal1-pb-5-32-pe",
    "sc-prioritized-arbiter-unreal1-pb-6-16-pe",
    "sc-prioritized-arbiter-unreal1-pb-6-32-pe",
    "sc-prioritized-arbiter-unreal2-pb-10-pe",
    "sc-prioritized-arbiter-unreal2-pb-30-pe",
    "sc-prioritized-arbiter-unreal2-pb-7-pe",
    "sc-prioritized-arbiter-unreal2-pb-8-pe",
    "sc-round-robin-arbiter-unreal1-pb-2-15-pe",
    "sc-round-robin-arbiter-unreal1-pb-3-10-pe",
    "sc-round-robin-arbiter-unreal1-pb-3-12-pe",
    "sc-round-robin-arbiter-unreal1-pb-3-13-pe",
    "sc-round-robin-arbiter-unreal1-pb-3-14-pe",
    "sc-round-robin-arbiter-unreal1-pb-3-15-pe",
    "sc-round-robin-arbiter-unreal1-pb-3-16-pe",
    "sc-round-robin-arbiter-unreal1-pb-3-20-pe",
    "sc-round-robin-arbiter-unreal1-pb-3-22-pe",
    "sc-round-robin-arbiter-unreal1-pb-4-3-pe",
    "sc-round-robin-arbiter-unreal1-pb-4-4-pe",
    "sc-round-robin-arbiter-unreal1-pb-4-5-pe",
    "sc-round-robin-arbiter-unreal1-pb-4-6-pe",
    "sc-round-robin-arbiter-unreal1-pb-4-7-pe",
    "sc-round-robin-arbiter-unreal2-pb-4-pe",
    "sc-round-robin-arbiter-unreal2-pb-5-pe",
    "sc-simple-arbiter-unreal1-pb-16-2-pe",
    "sc-simple-arbiter-unreal1-pb-16-4-pe",
    "sc-simple-arbiter-unreal1-pb-16-5-pe",
    "sc-simple-arbiter-unreal2-pb-25-pe",
    "sc-simple-arbiter-unreal2-pb-50-pe",
    "sc-singlecontoller-d65ed84e",
    "sc-twocounters5",
    "sc-twocountersdisbuta0",
    "sc-twocountersdisbuta1",
    "sc-twocountersdisbuta2",
    "sc-twocountersdisbuta3",
    "sc-twocountersdisbuta4",
    "sc-twocountersdisbuta5",
    "sc-twocountersdisbuta6",
    "sc-twocountersdisbuta7",
    "sc-twocountersdisbuta8",
    "sc-twocountersdisbuta9",
    "sc-twocountersdisbutac",
    "sc-twocountersgui",
    "sc-twocountersinrangea2",
    "sc-twocountersinrangea3",
    "sc-twocountersinrangea4",
    "sc-twocountersinrangea5",
    "sc-twocountersinrangem0",
    "sc-window2-f1477cc5",
)
SLOW_PROBE_SPECS: tuple[str, ...] = (
    "ventilator-controller", "lift-plus-cruise-full", "rad",
    "syntech-AirportShuttleProject_AirportShuttle1_AirportShuttle_176",
    "syntech-AirportShuttleProject_AirportShuttle1_AirportShuttle_182",
    "syntech-AirportShuttleProject_AirportShuttle1_AirportShuttle_183",
    "syntech-Elevator_cmp_Elevator_88",
    *sorted(s for s in PSP_SEEDED_SPECS
            if "Robot_82__" in s or "Robot_87__" in s),
    *SLOW_PROBE_SYNTCOMP,
)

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
    "dirty", "cpu_time_s",
]

# Rows written before `selection` existed are all NSGA-II. Defaulting them to
# "nsga2" keeps resume working against those CSVs instead of re-running them.
LEGACY_SELECTION = "nsga2"

# The two NSGA-II schemes were renamed -- "nsga2" -> "nsga2-truncate" and
# "nsga2-replicate" -> "nsga2-apportion" -- and the binary rejects the old
# spellings outright. Only the name moved: the scheme each one selects is
# unchanged, so a row recorded under either spelling names the same cell of the
# design. Canonicalising every `selection` value as it is read back -- from an
# archived CSV on resume, or from a config directory name -- is what keeps old
# rows matching the plan instead of missing it and re-running finished
# campaigns.
# gen_configs.py emits the new names only; this mapping is read-side alone.
SCHEME_ALIASES: dict[str, str] = {
    "nsga2": "nsga2-truncate",
    "nsga2-replicate": "nsga2-apportion",
}


def usable_cpus() -> int:
    """The CPUs this process may run on, falling back to the host's count
    where the platform has no affinity call."""
    try:
        return len(os.sched_getaffinity(0)) or 1
    except AttributeError:
        return os.cpu_count() or 1


def canonical_scheme(name: str) -> str:
    """Current spelling of a selection scheme; any other name passes through."""
    return SCHEME_ALIASES.get(name, name)


# Rows written before `weakening` existed ran configs with run_weakening = true
# (the DEFAULTS value). Same purpose as LEGACY_SELECTION: keep resume matching
# those rows rather than re-running them.
LEGACY_WEAKENING = "wkon"

# Directory names gen_configs.py --weakening emits. A config directly under
# <scheme>/ predates the factor and is read as LEGACY_WEAKENING.
WEAKENING_DIRS: tuple[str, ...] = ("wkon", "wkoff")

# Rows written before `metric` existed ran the direct similarity metric (the
# config.hpp / DEFAULTS value; model_counting.metric did not yet exist, so the
# binary always scored directly). Same purpose as LEGACY_SELECTION: keep resume
# and merge matching those rows rather than re-running them.
LEGACY_METRIC = "direct"

# Metric directory names (the short label, not the TOML value "logarithmic").
# gen_configs.py now writes log/ under every config; direct/ survives in archived
# grids. A config with no such ancestor predates the factor and is read as
# LEGACY_METRIC.
METRIC_DIRS: tuple[str, ...] = ("direct", "log")

# Rows written before `repair_mode` existed ran monolithic repair (the
# config.hpp / DEFAULTS value; tlsf.repair_mode did not yet exist, so the binary
# always evolved the whole spec). Same purpose as LEGACY_SELECTION: keep resume
# and merge matching those rows rather than re-running them.
LEGACY_REPAIR = "mono"

# Repair-mode directory names (the short label, not the TOML value
# "monolithic"). Only archived grids carry one; gen_configs.py writes none, since
# monolithic repair is the only mode left, and a config with no such ancestor is
# read as LEGACY_REPAIR.
REPAIR_DIRS: tuple[str, ...] = ("mono", "muc")

# Rows written before `commit` existed have no recorded commit at all, and a
# binary's commit is not recoverable after the fact. Unlike LEGACY_SELECTION
# this is an admission of ignorance rather than a known value, so it must never
# join the resume or merge key: keying on it would make every archived row miss
# and re-run whole campaigns.
LEGACY_COMMIT = "unknown"

# Every factor directory name, so scheme_of can tell a scheme segment apart
# from a factor segment regardless of nesting order or depth.
FACTOR_DIRS: frozenset[str] = (frozenset(WEAKENING_DIRS) | frozenset(METRIC_DIRS)
                               | frozenset(REPAIR_DIRS))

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

# Each profile selects a subset of the configs generated by gen_configs.py.
# `schemes` picks which <configs_dir>/<scheme>/ directories are read.
# `weakenings` picks the <scheme>/<wkon|wkoff>/ directories under those; None
# means the profile predates the factor and reads the flat <scheme>/ layout,
# recording every row as LEGACY_WEAKENING.
# `metrics` picks the <direct|log> directories nested below (after weakening,
# where present); None means the flat layout, recorded as LEGACY_METRIC.
# `repair_modes` picks the <mono|muc> directories nested below the metric one;
# None means the flat layout, recorded as LEGACY_REPAIR.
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
#
# The tlsf, h2h-tlsf and arbiter-probe profiles were retired on 2026-11-18:
# each read nsga2-truncate configs, which the binary has rejected since
# 2026-10-30. Every campaign that ran them vendors the run_experiments.py that
# defines them, so reproduce one from its archive at the revision it names.
# Never reuse those names for a new profile.
PROFILES: dict[str, dict] = {
    # The head-to-head at AuRUS's own budget. Separate from the retired
    # `h2h-tlsf` profile in every path it writes, because it differs from that
    # profile in the two things the resume key does not carry: the corpus and
    # the wall cap. Sharing that profile's CSV would put rows from both caps
    # under one key and let the merge keep whichever arrived first.
    #
    # 7200s matches AuRUS's `--gato 7200`, the published 2 h budget, so
    # neither tool's figure needs a budget caveat.
    "aurus-h2h": {
        # Both of these track the built-in defaults rather than pinning an
        # arm, because a head-to-head has to run PEREDUR as it ships: a
        # baseline comparison against a configuration no user gets by
        # default measures the wrong thing. Re-check both against
        # include/config.hpp whenever a default moves.
        "schemes": ["nsga2-apportion"],
        "weakenings": None,
        "metrics": ["log"],
        "repair_modes": None,
        "sweeps": ["C"],
        "levels": {"C": ["default"]},
        # H2H_TLSF_READY, not H2H_TLSF_SPECS: the campaign's declared scope is
        # all 26, and the PEREDUR arm runs the subset already imported. The
        # remainder is named in H2H_PENDING_IMPORT rather than subtracted
        # silently, and topping up as families land is a resume rather than a
        # re-run, (spec, seed) being in the key.
        "specs": H2H_TLSF_READY,
        "seeds": list(range(20)),
        "timeout_caps": {s: 7200 for s in H2H_TLSF_READY},
        "baseline_aliases": {},
        "configs_dir": EXPERIMENTS_DIR / "configs-aurus-h2h",
        "results_dir": EXPERIMENTS_DIR / "results-aurus-h2h",
        "results_csv": EXPERIMENTS_DIR / "results-aurus-h2h.csv",
        "default_jobs": 1,
    },
    # The FRETISH order-directed search (the keys of 2026-10-31), against an
    # all-off baseline and the random selection scheme, at the paper's budget:
    # 1000 bred individuals at population 100 and a 7200 s cap. Sweep O holds
    # the arms; random/ holds only base and only-climb. See
    # experiments/2026-11-05-fretish-order/PLAN.md. Generate the configs with
    # the `configs` line of that campaign's campaign.toml.
    "fretish-order": {
        "schemes": ["nsga2-apportion", "random"],
        "weakenings": ["wkoff"],
        "metrics": ["log"],
        "repair_modes": None,
        "sweeps": ["O"],
        "levels": {},
        "specs": list(FRETISH_ORDER_SMALL),
        "seeds": list(range(30)),
        "timeout_caps": {s: 7200 for s in FRETISH_ORDER_SMALL},
        # The arms differ in repair count, and the climb in particular moves
        # it, so the default 600 s would censor one arm's comparisons first.
        "compare_timeout": 1800,
        "baseline_aliases": {},
        "configs_dir": EXPERIMENTS_DIR / "configs-fretish-order",
        "results_dir": EXPERIMENTS_DIR / "results-fretish-order",
        "results_csv": EXPERIMENTS_DIR / "results-fretish-order.csv",
        "default_jobs": 16,
    },
    # fretish-order again at be57f58f, which adds run.json counters for the
    # paper (climb wall time, mutation totals, the final front's gutting).
    # The search is unchanged; its own results, so nothing resumes from the
    # first pass (experiments/2026-11-11-fretish-order-counters).
    "fretish-order-counters": {
        "schemes": ["nsga2-apportion", "random"],
        "weakenings": ["wkoff"],
        "metrics": ["log"],
        "repair_modes": None,
        "sweeps": ["O"],
        "levels": {},
        "specs": list(FRETISH_ORDER_SMALL),
        "seeds": list(range(30)),
        "timeout_caps": {s: 7200 for s in FRETISH_ORDER_SMALL},
        # The arms differ in repair count, and the climb in particular moves
        # it, so the default 600 s would censor one arm's comparisons first.
        "compare_timeout": 1800,
        "baseline_aliases": {},
        "configs_dir": EXPERIMENTS_DIR / "configs-fretish-order",
        "results_dir": EXPERIMENTS_DIR / "results-fretish-order-counters",
        "results_csv": EXPERIMENTS_DIR / "results-fretish-order-counters.csv",
        "default_jobs": 16,
    },
    # The large FRETISH specs at the same budget, on the base and full arms and
    # the random baseline alone: a whole-sweep ablation there would cost days.
    # Same config tree as fretish-order, its own results, since it runs a
    # different subset of the tree.
    "fretish-order-large": {
        "schemes": ["nsga2-apportion", "random"],
        "weakenings": ["wkoff"],
        "metrics": ["log"],
        "repair_modes": None,
        "sweeps": ["O"],
        "levels": {"O": ["base", "full"]},
        "specs": list(FRETISH_ORDER_LARGE),
        "seeds": list(range(30)),
        "timeout_caps": {s: 7200 for s in FRETISH_ORDER_LARGE},
        "compare_timeout": 1800,
        "baseline_aliases": {},
        "configs_dir": EXPERIMENTS_DIR / "configs-fretish-order",
        "results_dir": EXPERIMENTS_DIR / "results-fretish-order-large",
        "results_csv": EXPERIMENTS_DIR / "results-fretish-order-large.csv",
        "default_jobs": 4,
    },
    # fretish-order-large's full arm again at a commit whose run.json records
    # the climb's wall time, on the two large specs whose runs finish, seeds
    # 0-9. Own results, so nothing resumes from the first pass
    # (experiments/2026-11-13-fretish-order-large-counters).
    "fretish-order-large-counters": {
        "schemes": ["nsga2-apportion"],
        "weakenings": ["wkoff"],
        "metrics": ["log"],
        "repair_modes": None,
        "sweeps": ["O"],
        "levels": {"O": ["full"]},
        "specs": ["lift-plus-cruise-full", "rad"],
        "seeds": list(range(10)),
        "timeout_caps": {"lift-plus-cruise-full": 7200, "rad": 7200},
        "compare_timeout": 1800,
        "baseline_aliases": {},
        "configs_dir": EXPERIMENTS_DIR / "configs-fretish-order",
        "results_dir": EXPERIMENTS_DIR / "results-fretish-order-large-counters",
        "results_csv": EXPERIMENTS_DIR / "results-fretish-order-large-counters.csv",
        "default_jobs": 2,
    },
    # ventilator-controller's full arm under a 3000 s search deadline, so each
    # run stops itself and writes run.json; in the first pass every run met
    # the 7200 s harness cap and wrote none. Runs overrun the deadline by up to
    # 2.2x (docs/dev/algorithm.md, Termination modes), which stays under the
    # cap. Its own config tree, the first pass's with genetic.max_wall_s.
    # The small set's full arm without each of three feature pairs, for the
    # interactions the one-at-a-time ablation cannot attribute. The configs
    # are the first pass's except for the pair, in their own tree.
    "fretish-order-pairs": {
        "schemes": ["nsga2-apportion"],
        "weakenings": ["wkoff"],
        "metrics": ["log"],
        "repair_modes": None,
        "sweeps": ["O"],
        "levels": {"O": ["no-climb-gate", "no-climb-demote", "no-blame-scale"]},
        "specs": list(FRETISH_ORDER_SMALL),
        "seeds": list(range(30)),
        "timeout_caps": {s: 7200 for s in FRETISH_ORDER_SMALL},
        "compare_timeout": 1800,
        "baseline_aliases": {},
        "configs_dir": EXPERIMENTS_DIR / "configs-fretish-order-pairs",
        "results_dir": EXPERIMENTS_DIR / "results-fretish-order-pairs",
        "results_csv": EXPERIMENTS_DIR / "results-fretish-order-pairs.csv",
        "default_jobs": 16,
    },
    "fretish-order-vent-deadline": {
        "schemes": ["nsga2-apportion"],
        "weakenings": ["wkoff"],
        "metrics": ["log"],
        "repair_modes": None,
        "sweeps": ["O"],
        "levels": {"O": ["full"]},
        "specs": ["ventilator-controller"],
        "seeds": list(range(10)),
        "timeout_caps": {"ventilator-controller": 7200},
        "compare_timeout": 1800,
        "baseline_aliases": {},
        "configs_dir": EXPERIMENTS_DIR / "configs-fretish-order-deadline",
        "results_dir": EXPERIMENTS_DIR / "results-fretish-order-vent-deadline",
        "results_csv": EXPERIMENTS_DIR / "results-fretish-order-vent-deadline.csv",
        "default_jobs": 4,
    },
    # The seeded mutant corpus under every arm of sweep O, at the order
    # campaign's budget, with its own config tree and results. See
    # experiments/2026-11-13-seeded-corpus/PLAN.md.
    "fretish-seeded": {
        "schemes": ["nsga2-apportion"],
        "weakenings": ["wkoff"],
        "metrics": ["log"],
        "repair_modes": None,
        "sweeps": ["O", "P"],
        "levels": {},
        "specs": list(SEEDED_SPECS),
        "seeds": list(range(5)),
        "timeout_caps": {s: 7200 for s in SEEDED_SPECS},
        "compare_timeout": 1800,
        "baseline_aliases": {},
        "configs_dir": EXPERIMENTS_DIR / "configs-fretish-seeded",
        "results_dir": EXPERIMENTS_DIR / "results-fretish-seeded",
        "results_csv": EXPERIMENTS_DIR / "results-fretish-seeded.csv",
        "default_jobs": 8,
    },
    # rad's ten cores under every arm of fretish-order, since whole rad finds
    # nothing at the budget. Same config tree, its own results.
    "fretish-order-cores": {
        "schemes": ["nsga2-apportion", "random"],
        "weakenings": ["wkoff"],
        "metrics": ["log"],
        "repair_modes": None,
        "sweeps": ["O"],
        "levels": {},
        "specs": list(FRETISH_ORDER_CORES),
        "seeds": list(range(30)),
        "timeout_caps": {s: 7200 for s in FRETISH_ORDER_CORES},
        "compare_timeout": 1800,
        "baseline_aliases": {},
        "configs_dir": EXPERIMENTS_DIR / "configs-fretish-order",
        "results_dir": EXPERIMENTS_DIR / "results-fretish-order-cores",
        "results_csv": EXPERIMENTS_DIR / "results-fretish-order-cores.csv",
        "default_jobs": 16,
    },
    # The paper's full (sweep D's remove-no-blame-exchange at e117a76) at one
    # and four climb orders, on the small set and rad's cores at 2 threads a
    # run, as fretish-exchange-rerun ran it. See
    # experiments/2026-11-19-diversity-screen-runs.
    "diversity-climb": {
        "schemes": ["nsga2-apportion"],
        "weakenings": ["wkoff"],
        "metrics": ["log"],
        "repair_modes": None,
        "sweeps": ["K"],
        "levels": {"K": ["full-k1", "full-k4"]},
        "specs": list(FRETISH_ORDER_SMALL + FRETISH_ORDER_CORES),
        "seeds": list(range(30)),
        "timeout_caps": {s: 7200 for s in FRETISH_ORDER_SMALL + FRETISH_ORDER_CORES},
        "compare_timeout": 1800,
        "baseline_aliases": {},
        "configs_dir": EXPERIMENTS_DIR / "configs-diversity-climb",
        "results_dir": EXPERIMENTS_DIR / "results-diversity-climb",
        "results_csv": EXPERIMENTS_DIR / "results-diversity-climb.csv",
        "default_jobs": 14,
    },
    # full-k1 plus one diversity mechanism per arm, on seeds 0-9 so that each
    # pairs with diversity-climb's full-k1. Same config tree, its own results.
    "diversity-screen": {
        "schemes": ["nsga2-apportion"],
        "weakenings": ["wkoff"],
        "metrics": ["log"],
        "repair_modes": None,
        "sweeps": ["K"],
        "levels": {"K": ["crowd-spec", "novelty", "slot-coverage",
                         "spread-init", "flip-tabu", "flip-sideways"]},
        "specs": list(FRETISH_ORDER_SMALL + FRETISH_ORDER_CORES),
        "seeds": list(range(10)),
        "timeout_caps": {s: 7200 for s in FRETISH_ORDER_SMALL + FRETISH_ORDER_CORES},
        "compare_timeout": 1800,
        "baseline_aliases": {},
        "configs_dir": EXPERIMENTS_DIR / "configs-diversity-climb",
        "results_dir": EXPERIMENTS_DIR / "results-diversity-screen",
        "results_csv": EXPERIMENTS_DIR / "results-diversity-screen.csv",
        "default_jobs": 14,
    },
    # The same two profiles after the user kept blame on (19 Nov): sweep K's
    # full is now remove-exchange, so its configs and results get their own
    # directories and never mix with the cancelled no-blame runs above. See
    # experiments/2026-11-19-diversity-screen-blame.
    "diversity-climb-blame": {
        "schemes": ["nsga2-apportion"],
        "weakenings": ["wkoff"],
        "metrics": ["log"],
        "repair_modes": None,
        "sweeps": ["K"],
        "levels": {"K": ["full-k1", "full-k4"]},
        "specs": list(FRETISH_ORDER_SMALL + FRETISH_ORDER_CORES),
        "seeds": list(range(30)),
        "timeout_caps": {s: 7200 for s in FRETISH_ORDER_SMALL + FRETISH_ORDER_CORES},
        "compare_timeout": 1800,
        "baseline_aliases": {},
        "configs_dir": EXPERIMENTS_DIR / "configs-diversity-climb-blame",
        "results_dir": EXPERIMENTS_DIR / "results-diversity-climb-blame",
        "results_csv": EXPERIMENTS_DIR / "results-diversity-climb-blame.csv",
        "default_jobs": 14,
    },
    "diversity-screen-blame": {
        "schemes": ["nsga2-apportion"],
        "weakenings": ["wkoff"],
        "metrics": ["log"],
        "repair_modes": None,
        "sweeps": ["K"],
        "levels": {"K": ["crowd-spec", "novelty", "slot-coverage",
                         "spread-init", "flip-tabu", "flip-sideways"]},
        "specs": list(FRETISH_ORDER_SMALL + FRETISH_ORDER_CORES),
        "seeds": list(range(10)),
        "timeout_caps": {s: 7200 for s in FRETISH_ORDER_SMALL + FRETISH_ORDER_CORES},
        "compare_timeout": 1800,
        "baseline_aliases": {},
        "configs_dir": EXPERIMENTS_DIR / "configs-diversity-climb-blame",
        "results_dir": EXPERIMENTS_DIR / "results-diversity-screen-blame",
        "results_csv": EXPERIMENTS_DIR / "results-diversity-screen-blame.csv",
        "default_jobs": 14,
    },
    # Seeds 10-29 of the four screen arms that passed or were promising
    # (2026-11-19-diversity-screen PLAN.md). They write into
    # diversity-screen-blame's tree and CSV, so each arm has seeds 0-29 in one
    # place for the pooled pass.
    "diversity-followup-blame": {
        "schemes": ["nsga2-apportion"],
        "weakenings": ["wkoff"],
        "metrics": ["log"],
        "repair_modes": None,
        "sweeps": ["K"],
        "levels": {"K": ["novelty", "slot-coverage", "flip-tabu",
                         "flip-sideways"]},
        "specs": list(FRETISH_ORDER_SMALL + FRETISH_ORDER_CORES),
        "seeds": list(range(10, 30)),
        "timeout_caps": {s: 7200 for s in FRETISH_ORDER_SMALL + FRETISH_ORDER_CORES},
        "compare_timeout": 1800,
        "baseline_aliases": {},
        "configs_dir": EXPERIMENTS_DIR / "configs-diversity-climb-blame",
        "results_dir": EXPERIMENTS_DIR / "results-diversity-screen-blame",
        "results_csv": EXPERIMENTS_DIR / "results-diversity-screen-blame.csv",
        "default_jobs": 14,
    },
    # The novelty count as a within-front tie-breaker in place of crowding
    # (experiments/2026-11-20-diversity-tiebreak): full-k1 plus
    # novelty_tiebreak, seeds 0-29, in sweep K's config tree. Its own results
    # tree and CSV, so the arm pools with the diversity-screen-blame arms.
    "diversity-tiebreak-blame": {
        "schemes": ["nsga2-apportion"],
        "weakenings": ["wkoff"],
        "metrics": ["log"],
        "repair_modes": None,
        "sweeps": ["K"],
        "levels": {"K": ["novelty-tiebreak"]},
        "specs": list(FRETISH_ORDER_SMALL + FRETISH_ORDER_CORES),
        "seeds": list(range(0, 30)),
        "timeout_caps": {s: 7200 for s in FRETISH_ORDER_SMALL + FRETISH_ORDER_CORES},
        "compare_timeout": 1800,
        "baseline_aliases": {},
        "configs_dir": EXPERIMENTS_DIR / "configs-diversity-climb-blame",
        "results_dir": EXPERIMENTS_DIR / "results-diversity-tiebreak-blame",
        "results_csv": EXPERIMENTS_DIR / "results-diversity-tiebreak-blame.csv",
        "default_jobs": 15,
    },
    # The final engine (experiments/2026-11-20-final-engine): every paper arm
    # of sweep F at one commit. random/ holds base (the random arm) and
    # only-climb (random+climb). The small set and rad's cores at 2 threads a
    # run, as fretish-exchange-rerun ran them.
    "final-engine": {
        "schemes": ["nsga2-apportion", "random"],
        "weakenings": ["wkoff"],
        "metrics": ["log"],
        "repair_modes": None,
        "sweeps": ["F"],
        "levels": {},
        "specs": list(FRETISH_ORDER_SMALL + FRETISH_ORDER_CORES),
        "seeds": list(range(30)),
        "timeout_caps": {s: 7200 for s in FRETISH_ORDER_SMALL + FRETISH_ORDER_CORES},
        "compare_timeout": 1800,
        "baseline_aliases": {},
        "configs_dir": EXPERIMENTS_DIR / "configs-final-engine",
        "results_dir": EXPERIMENTS_DIR / "results-final-engine",
        "results_csv": EXPERIMENTS_DIR / "results-final-engine.csv",
        "default_jobs": 15,
    },
    # The same arms on whole rad, from a tree with
    # no parallel line, so threads are CPUs over jobs.
    "final-engine-large": {
        "schemes": ["nsga2-apportion", "random"],
        "weakenings": ["wkoff"],
        "metrics": ["log"],
        "repair_modes": None,
        "sweeps": ["F"],
        "levels": {},
        "specs": ["rad"],
        "seeds": list(range(30)),
        "timeout_caps": {"rad": 7200},
        "compare_timeout": 1800,
        "baseline_aliases": {},
        "configs_dir": EXPERIMENTS_DIR / "configs-final-engine-large",
        "results_dir": EXPERIMENTS_DIR / "results-final-engine-large",
        "results_csv": EXPERIMENTS_DIR / "results-final-engine-large.csv",
        "default_jobs": 4,
    },
    # lift-plus-cruise-full under full, base and random alone, at seeds 0-4
    # and 15-19 (user, 20 Nov: option B). A run costs about 8.4 slot-h, so the
    # ablation arms are not run here and the ablation leaves it out.
    "final-engine-lpc": {
        "schemes": ["nsga2-apportion", "random"],
        "weakenings": ["wkoff"],
        "metrics": ["log"],
        "repair_modes": None,
        "sweeps": ["F"],
        "levels": {"F": ["base", "full"]},
        "specs": ["lift-plus-cruise-full"],
        "seeds": list(range(30)),
        "timeout_caps": {"lift-plus-cruise-full": 7200},
        "compare_timeout": 1800,
        "baseline_aliases": {},
        "configs_dir": EXPERIMENTS_DIR / "configs-final-engine-large",
        "results_dir": EXPERIMENTS_DIR / "results-final-engine-lpc",
        "results_csv": EXPERIMENTS_DIR / "results-final-engine-lpc.csv",
        "default_jobs": 3,
    },
    "final-engine-seeded": {
        "schemes": ["nsga2-apportion"],
        "weakenings": ["wkoff"],
        "metrics": ["log"],
        "repair_modes": None,
        "sweeps": ["F"],
        "levels": {},
        "specs": list(SIDEWAYS_SPECS),
        "seeds": list(range(5)),
        "timeout_caps": {s: 7200 for s in SIDEWAYS_SPECS},
        "compare_timeout": 1800,
        "baseline_aliases": {},
        "configs_dir": EXPERIMENTS_DIR / "configs-final-engine",
        "results_dir": EXPERIMENTS_DIR / "results-final-engine-seeded",
        "results_csv": EXPERIMENTS_DIR / "results-final-engine-seeded.csv",
        "default_jobs": 15,
    },
    # Smoke test of engine/maximal-output (experiments/2026-11-30-maximal-
    # output-smoke): sweep F's no-gate (the paper's full) at seed 0 on the
    # sideways seeded corpus, split in two halves by subject name, one per
    # host, capped at 900 s a run so the pass ends in about 20 minutes.
    # The union variant (2026-11-30-maximal-output-smoke-union) screens the
    # final population with the accumulated repairs it lost; the stream
    # variant (2026-11-30-maximal-output-smoke-stream) takes that union's
    # maximal set from the in-search stream instead of screening it again.
    **{f"maximal-output-smoke-{variant}{half}": {
        "schemes": ["nsga2-apportion"],
        "weakenings": ["wkoff"],
        "metrics": ["log"],
        "repair_modes": None,
        "sweeps": ["F"],
        "levels": {"F": ["no-gate"]},
        "specs": specs,
        "seeds": [0],
        "timeout_caps": {s: 900 for s in specs},
        "compare_timeout": 1800,
        "baseline_aliases": {},
        "configs_dir": EXPERIMENTS_DIR / "configs-final-engine",
        "results_dir": EXPERIMENTS_DIR / f"results-maximal-output-smoke{variant and '-' + variant[:-1]}",
        "results_csv": EXPERIMENTS_DIR / f"results-maximal-output-smoke-{variant}{half}.csv",
        "default_jobs": 15,
    } for variant in ("", "union-", "stream-")
      for half, specs in (("a", sorted(SIDEWAYS_SPECS)[:65]),
                          ("b", sorted(SIDEWAYS_SPECS)[65:]))},
    # Probe of the subjects earlier campaigns found too slow
    # (experiments/2026-12-07-slow-probe): sweep F's base and no-gate (the
    # paper's full) at seed 0 under the 7200 s cap, at 2 threads a run, to
    # see whether they now fit the budget. The specs are the FRETISH large
    # subjects, the PSP SYNTECH17 imports and seeded Robot subjects left out
    # of budget, and SLOW_PROBE_SYNTCOMP.
    "slow-probe": {
        "schemes": ["nsga2-apportion"],
        "weakenings": ["wkoff"],
        "metrics": ["log"],
        "repair_modes": None,
        "sweeps": ["F"],
        "levels": {"F": ["base", "no-gate"]},
        "specs": list(SLOW_PROBE_SPECS),
        "seeds": [0],
        "timeout_caps": {s: 7200 for s in SLOW_PROBE_SPECS},
        "compare_timeout": 1800,
        "baseline_aliases": {},
        "configs_dir": EXPERIMENTS_DIR / "configs-slow-probe",
        "results_dir": EXPERIMENTS_DIR / "results-slow-probe",
        "results_csv": EXPERIMENTS_DIR / "results-slow-probe.csv",
        "default_jobs": 15,
    },
}


def verify_aliases(configs_by_key: dict[tuple[str, str, str, str, str, str], Path],
                   scheme: str, weakening: str, metric: str, repair: str,
                   aliases: dict) -> dict:
    """Return the alias map restricted to pairs whose files are byte-identical."""
    active: dict[tuple[str, str], tuple[str, str]] = {}
    for alias, canon in aliases.items():
        a_path = configs_by_key.get((scheme, weakening, metric, repair, *alias))
        c_path = configs_by_key.get((scheme, weakening, metric, repair, *canon))
        if a_path is None:
            continue  # alias config not generated; nothing to alias
        if c_path is None or a_path.read_bytes() != c_path.read_bytes():
            print(f"WARN: {scheme}/{weakening}/{metric}/{repair}/{a_path.name} "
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


def _factor_dir(config_path: Path, known: tuple[str, ...] | frozenset[str]):
    """First ancestor directory whose name is in `known`, or None.

    Scans ancestors rather than assuming a fixed depth, so a factor is found
    wherever it nests. With metric crossed in the layout is up to three deep
    (<scheme>/<weakening>/<metric>/sweep_*.toml), and a parent/parent.parent
    walk would mis-attribute the segments.
    """
    for p in config_path.parents:
        if p.name in known:
            return p.name
    return None


def scheme_of(config_path: Path) -> str:
    """Selection scheme: the first ancestor that is not a factor directory.

    Canonicalised, so a config tree generated under the old scheme names still
    reads back as the name the `selection` column now carries -- the same value
    load_done_set() derives from an archived CSV, which is what lets the two
    meet on the resume key.
    """
    for p in config_path.parents:
        if p.name not in FACTOR_DIRS:
            return canonical_scheme(p.name)
    return canonical_scheme(config_path.parent.name)


def weakening_of(config_path: Path) -> str:
    """Weakening state from the config's ancestor directories."""
    return _factor_dir(config_path, WEAKENING_DIRS) or LEGACY_WEAKENING


def metric_of(config_path: Path) -> str:
    """Similarity metric (short label) from the config's ancestor directories."""
    return _factor_dir(config_path, METRIC_DIRS) or LEGACY_METRIC


def repair_mode_of(config_path: Path) -> str:
    """Repair mode (short label) from the config's ancestor directories."""
    return _factor_dir(config_path, REPAIR_DIRS) or LEGACY_REPAIR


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
                      log_path: Path, cpu: float | str = "") -> dict:
    """The metric columns of a run that aborted on a scoring-tooling failure."""
    return {
        "spec": spec_name, "seed": seed, "found_repair": 0, "n_repairs": 0,
        "best_fitness": "", "wall_time_s": wall, "cpu_time_s": cpu,
        "timed_out": 0,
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
    LEGACY_COMMIT, which the staleness check then treats as stale — it is, by
    definition, older than this script.
    """
    unknown = {"commit": LEGACY_COMMIT, "commit_short": LEGACY_COMMIT,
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
    return described or LEGACY_COMMIT


def git_branch() -> str:
    branch = git_output("rev-parse", "--abbrev-ref", "HEAD")
    return branch or LEGACY_COMMIT


def staleness_problems(versions: dict[str, dict[str, str]],
                       head: str | None) -> list[str]:
    """Reasons the binaries must not be trusted to represent HEAD.

    Empty means every binary reports a clean build of the working tree's HEAD.
    """
    problems: list[str] = []
    for name, version in versions.items():
        if version["commit"] == LEGACY_COMMIT:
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
            "head": head or LEGACY_COMMIT,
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
            "repair_modes": profile["repair_modes"],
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


def manifest_path(results_csv: Path) -> Path:
    """One manifest per host beside the CSV; campaigns run on av2 and av3 at
    once and merge into one file, so a shared name would have them overwrite
    each other."""
    host = socket.gethostname().split(".")[0]
    return results_csv.with_name(f"{results_csv.stem}-manifest-{host}.json")


# ── CSV helpers ───────────────────────────────────────────────────────────────

def load_done_set(csv_path: Path) -> set:
    done: set = set()
    if not csv_path.exists():
        return done
    with open(csv_path, newline="") as f:
        for row in csv.DictReader(f):
            done.add((row["sweep"], row["level_name"],
                      canonical_scheme(row.get("selection")
                                       or LEGACY_SELECTION),
                      row.get("weakening") or LEGACY_WEAKENING,
                      row.get("metric") or LEGACY_METRIC,
                      row.get("repair_mode") or LEGACY_REPAIR,
                      row["spec"], int(row["seed"])))
    return done


def existing_fieldnames(csv_path: Path) -> list | None:
    """Header of an existing results CSV, or None if absent/empty."""
    if not csv_path.exists():
        return None
    with open(csv_path, newline="") as f:
        return next(csv.reader(f), None)


def append_row(csv_path: Path, row: dict, fieldnames: list) -> None:
    write_header = not csv_path.exists() or csv_path.stat().st_size == 0
    with open(csv_path, "a", newline="") as f:
        # extrasaction='ignore' drops columns (e.g. timed_out) that a legacy
        # CSV's header does not have, keeping appends compatible.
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


CGROUP_ROOT = Path("/sys/fs/cgroup")


def delegated_cgroup(proc_cgroup: Path = Path("/proc/self/cgroup"),
                     cgroup_root: Path = CGROUP_ROOT,
                     show=None) -> tuple[Path | None, str]:
    """This runner's cgroup v2 directory if systemd delegated it, and why not.

    Only a delegated unit's cgroup may be split into child cgroups: systemd
    owns every other one and may move or prune what it did not create. The
    campaign's confine scope is started with Delegate=yes, which `show` reads
    back from the user manager. Returns (None, reason) anywhere else, such as
    a run from a shell or under a confine with `cpus` alone.
    """
    try:
        lines = proc_cgroup.read_text().splitlines()
    except OSError as e:
        return None, f"cannot read {proc_cgroup}: {e}"
    unified = [ln[3:] for ln in lines if ln.startswith("0::")]
    if not unified:
        return None, "no cgroup v2 hierarchy"
    path = cgroup_root / unified[0].lstrip("/")
    unit = path.name
    if not unit.endswith((".scope", ".service")):
        return None, f"cgroup {unit} is not a unit's own"
    if show is None:
        def show(name: str) -> str:
            return subprocess.run(
                ["systemctl", "--user", "show", "-p", "Delegate", "--value",
                 name], capture_output=True, text=True, timeout=30,
            ).stdout.strip()
    try:
        delegate = show(unit)
    except (OSError, subprocess.SubprocessError) as e:
        return None, f"cannot ask systemd about {unit}: {e}"
    if delegate != "yes":
        return None, f"{unit} is not delegated"
    if not os.access(path, os.W_OK):
        return None, f"{path} is not writable"
    return path, f"delegated {unit}"


# Puts the shell in the cgroup whose cgroup.procs is $1, then becomes the
# command, so PEREDUR and every process it starts are born inside it. A
# preexec_fn would do the same in the forked child, but is unsafe in a process
# with threads, and the runner's jobs are threads.
CGROUP_ENTER = 'echo $$ > "$1" || exit 125; shift; exec "$@"'


def drain_cgroup(cgroup: Path, timeout: float = 30.0) -> None:
    """Kill whatever is left in `cgroup` and wait until it is empty.

    PEREDUR's tool processes need not be its children: the Spot server's
    zygote is never reaped, by design. cgroup.kill reaches them all.
    """
    (cgroup / "cgroup.kill").write_text("1")
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if "populated 0" in (cgroup / "cgroup.events").read_text():
            return
        time.sleep(0.05)


def cgroup_cpu_seconds(cgroup: Path) -> float:
    """Total CPU time of every process that ever ran in `cgroup`."""
    for line in (cgroup / "cpu.stat").read_text().splitlines():
        name, _, value = line.partition(" ")
        if name == "usage_usec":
            return round(int(value) / 1e6, 2)
    raise ValueError(f"no usage_usec in {cgroup / 'cpu.stat'}")


def run_measured(cmd: list[str], timeout: float, log_file,
                 parent_cgroup: Path | None,
                 name: str) -> tuple[int, bool, float | str]:
    """Run `cmd` with output to `log_file`, killing it after `timeout` s.

    Returns (exit code, timed out, CPU seconds). With a delegated
    `parent_cgroup`, the run gets a child cgroup of its own named `name`, and
    the CPU time is that cgroup's: PEREDUR, its threads and every tool it
    started, reaped or not, and none of the concurrent runs. A killed run's
    CPU time covers the work up to the kill. Without one, the CPU time is
    blank: wait4 on PEREDUR misses the tools the Spot server runs, so it
    would understate the run's CPU many times over.
    """
    cgroup = None
    if parent_cgroup is not None:
        cgroup = parent_cgroup / name
        if cgroup.exists():
            # Left by a runner killed mid-run; this attempt starts afresh.
            drain_cgroup(cgroup)
            cgroup.rmdir()
        cgroup.mkdir()
        cmd = ["sh", "-c", CGROUP_ENTER, "peredur-run",
               str(cgroup / "cgroup.procs"), *cmd]
    cpu: float | str = ""
    try:
        proc = subprocess.Popen(cmd, stdout=log_file,
                                stderr=subprocess.STDOUT)
        timed_out = False
        try:
            proc.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
            timed_out = True
        if cgroup is not None:
            drain_cgroup(cgroup)
            cpu = cgroup_cpu_seconds(cgroup)
    finally:
        if cgroup is not None:
            try:
                cgroup.rmdir()
            except OSError:
                pass
    return proc.returncode, timed_out, cpu


def run_one(config_path: Path, sweep: str, level_name: str, spec_name: str,
            seed: int, timeout: int, results_dir: Path, parallel_k=None,
            run_id: str | None = None,
            compare_timeout: int = COMPARE_TIMEOUT_S,
            cpu_cgroup: Path | None = None) -> dict | None:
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
        returncode, timed_out, cpu = run_measured(
            cmd, timeout, log_file, cpu_cgroup, f"run-{run_id}")
        if timed_out:
            print(f"    [{run_id}] TIMEOUT after {timeout}s  (see {log_path})")
        elif returncode != 0:
            log_file.flush()
            wall = round(time.monotonic() - t_start, 2)
            if returncode == 1 and is_tooling_error(log_path):
                print(f"    [{run_id}] TOOLING ERROR: scoring tooling failed"
                      f" — recorded, not scored  (see {log_path})")
                return tooling_error_row(spec_name, seed, wall, log_path, cpu)
            ctx = tail_line(log_path)
            print(f"    [{run_id}] ERROR: PEREDUR exited {returncode}"
                  f"  (see {log_path})" + (f"\n           {ctx}" if ctx else ""))
            return None
    wall = round(time.monotonic() - t_start, 2)

    n_repairs, best_fitness = parse_repair_files(output_dir)

    base = {
        "spec": spec_name,
        "seed": seed,
        "found_repair": int(n_repairs > 0),
        "n_repairs": n_repairs,
        "best_fitness": "" if math.isnan(best_fitness) else round(best_fitness, 6),
        "wall_time_s": wall,
        "cpu_time_s": cpu,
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
    specs = args.specs or profile["specs"]
    seeds = args.seeds if args.seeds is not None else profile["seeds"]
    results_csv: Path = profile["results_csv"]
    configs_dir: Path = profile["configs_dir"]
    results_dir: Path = profile["results_dir"]

    # Validate binaries (skipped for --dry-run so plans work without a build)
    head = working_tree_head()
    unknown_version = {"commit": LEGACY_COMMIT, "commit_short": LEGACY_COMMIT,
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
    cpu_cgroup, cpu_why = delegated_cgroup()
    print(f"    cpu:     {'one cgroup per run' if cpu_cgroup else 'not measured'}"
          f" ({cpu_why})")
    print(f"    binary:  {version_label('peredur')}, "
          f"{version_label('compare')}")
    print("=" * 64)

    if not args.dry_run:
        enforce_binary_freshness(versions, head, args.allow_stale_binary)

    # Collect config files
    if not configs_dir.exists():
        sys.exit(
            f"No configs found at {configs_dir}\n"
            f"Run: python scripts/gen_configs.py"
        )
    def _config_sort_key(p: Path):
        sweep, _, level_value = extract_metadata(p)
        numeric = isinstance(level_value, (int, float))
        return (scheme_of(p), weakening_of(p), metric_of(p), repair_mode_of(p),
                sweep, 0 if numeric else 1, level_value if numeric else 0,
                str(p))

    wanted_schemes = profile["schemes"]
    wanted_weakenings = profile["weakenings"]
    wanted_metrics = profile["metrics"]
    wanted_repairs = profile["repair_modes"]
    # Build the directory list by nesting each crossed factor a level deeper:
    # <scheme>/[<weakening>/][<metric>/][<repair>/]. A None factor means the
    # profile predates it and its segment is skipped, keeping the flat layout
    # readable.
    config_dirs = []
    for s in wanted_schemes:
        for w in (wanted_weakenings or [None]):
            for m in (wanted_metrics or [None]):
                for r in (wanted_repairs or [None]):
                    d = configs_dir / s
                    for seg in (w, m, r):
                        if seg is not None:
                            d = d / seg
                    config_dirs.append(d)
    all_configs = sorted(
        (c for d in config_dirs for c in d.glob("sweep_*.toml")),
        key=_config_sort_key)
    if not all_configs:
        sys.exit(
            f"No configs found under {configs_dir} for scheme(s) "
            f"{', '.join(wanted_schemes)}\nRun: python scripts/gen_configs.py"
        )
    configs_by_key = {
        (scheme_of(c), weakening_of(c), metric_of(c), repair_mode_of(c),
         *extract_metadata(c)[:2]): c
        for c in all_configs}

    if args.sweeps:
        wanted_sweeps = {s.upper() for s in args.sweeps}
    elif profile["sweeps"] is not None:
        wanted_sweeps = set(profile["sweeps"])
    else:
        wanted_sweeps = None  # every sweep found

    def selected(cfg: Path) -> bool:
        sweep, level_name, _ = extract_metadata(cfg)
        if wanted_sweeps is not None and sweep not in wanted_sweeps:
            return False
        allowed = profile["levels"].get(sweep)
        return allowed is None or level_name in allowed

    selected_configs = [c for c in all_configs if selected(c)]
    if not selected_configs:
        sys.exit("No matching config files found.")

    # Aliasing holds within one (scheme, weakening, metric, repair) cell:
    # wkoff/log's D/ptrig0.5 aliases onto wkoff/log's C/default, never onto
    # another cell's. The byte-identity check enforces it, since the configs
    # differ on the factor keys.
    # canonical_scheme, because configs_by_key is keyed by scheme_of(), which
    # canonicalises: a profile pointed at a config tree with the old directory
    # names would otherwise build its alias table under a key the lookup below
    # never asks for.
    factor_cells = [(canonical_scheme(s), w, m, r) for s in wanted_schemes
                    for w in (wanted_weakenings or [LEGACY_WEAKENING])
                    for m in (wanted_metrics or [LEGACY_METRIC])
                    for r in (wanted_repairs or [LEGACY_REPAIR])]
    active_aliases = {
        (s, w, m, r): verify_aliases(configs_by_key, s, w, m, r,
                                     profile["baseline_aliases"])
        for s, w, m, r in factor_cells}

    done = set() if args.no_resume else load_done_set(results_csv)

    # Build the plan as the set of desired result rows, grouped by the
    # canonical run that produces them: (sweep, level, spec, seed) →
    # list of (sweep, level_name) rows to emit (aliases share one execution).
    runs: dict[tuple, list] = {}
    n_rows = n_aliased = 0
    for cfg in selected_configs:
        scheme, weakening, metric, repair = (
            scheme_of(cfg), weakening_of(cfg), metric_of(cfg),
            repair_mode_of(cfg))
        sweep, level_name, _ = extract_metadata(cfg)
        canon = active_aliases[(scheme, weakening, metric, repair)].get(
            (sweep, level_name), (sweep, level_name))
        for spec_name in specs:
            for seed in seeds:
                n_rows += 1
                if canon != (sweep, level_name):
                    n_aliased += 1
                key = (scheme, weakening, metric, repair, canon[0], canon[1],
                       spec_name, seed)
                runs.setdefault(key, []).append((sweep, level_name))

    def row_key(key: tuple, sweep: str, level_name: str) -> tuple:
        scheme, weakening, metric, repair, _, _, spec_name, seed = key
        return (sweep, level_name, scheme, weakening, metric, repair,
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
        (scheme, weakening, metric, repair, c_sweep, c_level,
         spec_name, seed) = key
        return (seed, spec_name, scheme, weakening, metric, repair,
                c_sweep, c_level)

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
            (scheme, weakening, metric, repair, c_sweep, c_level,
             spec_name, seed) = key
            for sweep, level_name in row_list:
                tags = []
                if (sweep, level_name) != (c_sweep, c_level):
                    tags.append(f"(alias of {c_sweep}/{c_level})")
                if row_key(key, sweep, level_name) in done:
                    tags.append("(skip)")
                # Names the config as it sits on disk, so a flat profile shows
                # no factor segment even though its rows record the defaults.
                cfg_dir = "/".join(
                    p for p in (scheme,
                                None if wanted_weakenings is None else weakening,
                                None if wanted_metrics is None else metric,
                                None if wanted_repairs is None else repair)
                    if p is not None)
                print(f"  {cfg_dir}/sweep_{sweep}_{level_name}"
                      f"  spec={spec_name}  seed={seed:02d}"
                      + ("  " + " ".join(tags) if tags else ""))
        return

    results_dir.mkdir(parents=True, exist_ok=True)
    results_csv.parent.mkdir(parents=True, exist_ok=True)

    manifest = manifest_path(results_csv)
    write_manifest(manifest, args.profile, profile, versions, head, jobs,
                   specs, seeds, wanted_sweeps)
    print(f"Manifest: {manifest}")

    fieldnames = existing_fieldnames(results_csv) or CSV_FIELDS
    for column in ["timed_out", "compare_timed_out", "weakening", "metric",
                   "repair_mode", "tooling_error", "commit", "dirty"]:
        if column not in fieldnames:
            print(f"Note: {results_csv.name} predates the {column} column; "
                  f"appending without it")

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
        (scheme, weakening, metric, repair, c_sweep, c_level,
         spec_name, seed) = key
        cfg = configs_by_key[
            (scheme, weakening, metric, repair, c_sweep, c_level)]
        timeout = profile["timeout_caps"][spec_name]
        # A factor state joins run_id only where the profile crosses it: adding
        # it unconditionally would rename every existing run directory of the
        # profiles that predate the factor, orphaning their results.
        wk_tag = "" if wanted_weakenings is None else f"_{weakening}"
        mx_tag = "" if wanted_metrics is None else f"_{metric}"
        rp_tag = "" if wanted_repairs is None else f"_{repair}"
        run_id = (f"sweep_{c_sweep}_{c_level}_{scheme}{wk_tag}{mx_tag}{rp_tag}"
                  f"_{spec_name}_seed{seed:02d}")
        with lock:
            print(f"[start]      {run_id}  (timeout {timeout}s)", flush=True)

        result = run_one(cfg, c_sweep, c_level, spec_name, seed,
                         timeout, results_dir, parallel_k, run_id,
                         profile.get("compare_timeout", COMPARE_TIMEOUT_S),
                         cpu_cgroup)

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
                       "metric": metric, "repair_mode": repair,
                       # The abbreviated hash, since this is a column a human
                       # reads; the manifest beside the CSV keeps the full one.
                       "commit": versions["peredur"]["commit_short"],
                       "dirty": versions["peredur"].get("dirty", "")}
                append_row(results_csv, row, fieldnames)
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
