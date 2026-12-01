#!/usr/bin/env python3
"""Write the designs, subject lists and run-directory farms of the four pooled
passes over 2026-11-30-maximal-rerun (its PLAN.md, "After the runs", step 3).

    python3 experiments/2026-12-01-maximal-pooled/scripts/make_design.py count
    python3 experiments/2026-12-01-maximal-pooled/scripts/make_design.py write \
        [--sampled SUBJECT ...]

Run both after `campaign.py collect` of every maximal-rerun profile, so that
experiments/results-maximal-rerun{,-lmcps,-seeded,-seeded-extra} hold both
hosts' runs. `count` prints, for every subject, each arm's members
(repair_N.json files) and the seeds that hold them, and the subjects each rule
leaves out. `write` also builds two farms of symbolic links, so one design
group reads a subject's seeds from two results directories:

- experiments/results-maximal-pooled-lmcps: fsm-lmcps seeds 0-29 from
  results-maximal-rerun and 30-329 from results-maximal-rerun-lmcps;
- experiments/results-maximal-pooled-seeded: the seeded fsm-lmcps mutants m01,
  m02, m06, m07 and m09 at seeds 0-4 from results-maximal-rerun-seeded and
  5-29 from results-maximal-rerun-seeded-extra.

It then writes four passes, each with the parameters of the 2026-11-25 pass
it repeats (one-way-pooled, one-way-seeded-pooled, one-way-pooled-random and
2026-11-27-seeded-random-pooled), with the extra seeds joined in:

- 2026-12-01-maximal-pooled: the paper's 8 nsga2-apportion arms on the 18
  specification subjects at seeds 0-29, and fsm-lmcps at seeds 0-329 if it
  passes the join rule. Host split as before (rad-core-33, valu3s-uc6 and
  lift-plus-cruise-mini on av3, the rest on av2), with the last two sampled
  at 100 draws an arm.
- 2026-12-01-maximal-seeded-pooled: the 8 arms on the sideways seeded corpus
  at seeds 0-4, the five mutants above at seeds 0-29, less any subject where
  an arm holds 3 or fewer members; subjects alternate between the hosts in
  sorted order.
- 2026-12-01-maximal-pooled-random and -maximal-seeded-pooled-random:
  random/base against base on the subjects and host split of the 8-arm pass,
  less any subject where either arm holds 3 or fewer members, to be scored on
  the 8-arm pass's word sample (each host copies it into the random pass's
  fp directory before that pass fingerprints).

Every arm comes from 2026-11-30-maximal-rerun: base, only-<f> and random/base
from sweep F's configs, full and no-<f> from sweep T's (through
[groups.sources]). Families: "base" holds full, every only-<f> and no-climb
against base; "ablation" each no-<f> against full; every other pair of the 8
arms is in "joint", so joint_measures.py can decide the joint front over all 8.

Every output is untracked, like every pooled pass's inputs; this script is the
record.
"""

import argparse
import itertools
import os
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
EXP = ROOT / "experiments"

FEATURES = ["climb", "remove", "novelty"]
LEVELS = (["base", "full"] + [f"no-{f}" for f in FEATURES]
          + [f"only-{f}" for f in FEATURES])
RUN_DIR = "sweep_F_{level}_{scheme}_wkoff_log_{subject}_seed{seed:02d}"
SWEEP_T_RUN_DIR = "sweep_T_{level}_{scheme}_wkoff_log_{subject}_seed{seed:02d}"
T_LEVELS = ["full"] + [f"no-{f}" for f in FEATURES]

SPEC_AV2 = ["fsm", "fsm-timing", "fsm-combined", "mode-arbiter", "takeoff",
            "liquid-mixer", "rad-core-1-18", "rad-core-10", "rad-core-12-18",
            "rad-core-17-18", "rad-core-45", "rad-core-55", "rad-core-61",
            "rad-core-65", "rad-core-68"]
SPEC_AV3 = ["rad-core-33", "valu3s-uc6", "lift-plus-cruise-mini"]
SPEC_SAMPLED = ["valu3s-uc6", "lift-plus-cruise-mini"]
LMCPS = "fsm-lmcps"
EXTRA_MUTANTS = [f"sw-fsm-lmcps__paper-v2__m{m:02d}" for m in (1, 2, 6, 7, 9)]

RESULTS = "results-maximal-rerun"
LMCPS_FARM = "results-maximal-pooled-lmcps"
SEEDED = "results-maximal-rerun-seeded"
SEEDED_FARM = "results-maximal-pooled-seeded"
SPEC_SEEDS, LMCPS_SEEDS = range(30), range(330)
SEEDED_SEEDS, EXTRA_SEEDS = range(5), range(30)


def arm(level: str) -> str:
    return level if "/" in level else f"nsga2-apportion/{level}"


PARETO = [arm(lv) for lv in LEVELS]
RANDOM = "random/base"
BASE = arm("base")


def run_name(a: str, subject: str, seed: int) -> str:
    scheme, level = a.split("/")
    template = SWEEP_T_RUN_DIR if level in T_LEVELS else RUN_DIR
    return template.format(scheme=scheme, level=level, subject=subject, seed=seed)


def source(a: str, subject: str, seed: int) -> Path:
    """The collected run directory of one arm, subject and seed."""
    if subject == LMCPS:
        results = RESULTS if seed < 30 else "results-maximal-rerun-lmcps"
    elif subject.startswith("sw-"):
        results = SEEDED if seed < 5 else "results-maximal-rerun-seeded-extra"
    else:
        results = RESULTS
    return EXP / results / run_name(a, subject, seed)


def seeds_of(subject: str) -> range:
    if subject == LMCPS:
        return LMCPS_SEEDS
    if subject in EXTRA_MUTANTS:
        return EXTRA_SEEDS
    return SEEDED_SEEDS if subject.startswith("sw-") else SPEC_SEEDS


def members(run: Path) -> int:
    if not (run / "run.json").is_file():
        sys.exit(f"make_design: {run} is missing or unfinished")
    return sum(1 for _ in run.glob("repair_*.json"))


def tally(subject: str) -> dict:
    """arm -> (members, seeds holding at least one) over the subject's seeds."""
    out = {}
    for a in PARETO + [RANDOM]:
        counts = [members(source(a, subject, s)) for s in seeds_of(subject)]
        out[a] = (sum(counts), sum(1 for c in counts if c))
    return out


def keeps(subject: str, counts: dict, arms: list) -> bool:
    """The join rule: no arm at 3 or fewer members; fsm-lmcps also needs every
    arm's members from at least 2 seeds (2026-11-26-extra-seeds PLAN.md)."""
    if any(counts[a][0] <= 3 for a in arms):
        return False
    return subject != LMCPS or all(counts[a][1] >= 2 for a in arms)


def seeded_names() -> list:
    listing = EXP / "2026-11-18-seeded-corpus-sideways" / "selected.txt"
    if not listing.is_file():
        sys.exit(f"make_design: no {listing}; copy it from a host")
    return sorted("sw-" + ln.strip() for ln in listing.read_text().splitlines()
                  if ln.strip() and not ln.startswith("#"))


def contrasts(random: bool) -> list:
    if random:
        return [("random", RANDOM, BASE, "base")]
    out = [("full", "full", "base", "base")]
    out += [(f"only-{f}", f"only-{f}", "base", "base") for f in FEATURES]
    out += [("no-climb-over-base", "no-climb", "base", "base")]
    out += [(f"no-{f}", f"no-{f}", "full", "ablation") for f in FEATURES]
    named = {frozenset((a, b)) for _, a, b, _ in out}
    for a, b in itertools.combinations(LEVELS, 2):
        if frozenset((a, b)) not in named:
            out.append((f"{a}-over-{b}", a, b, "joint"))
    return [(n, arm(a), arm(b), fam) for n, a, b, fam in out]


def group(results: str, seeds: str, subjects: list, sampled: list,
          random: bool) -> list:
    lines = ["", "[[groups]]", f'results = "experiments/{results}"',
             f'run_dir = "{RUN_DIR}"', f'seeds = "{seeds}"', 'members = "output"',
             "subjects = ["]
    lines += [f'  "{s}",' for s in subjects]
    lines += ["]", "sampled = [" + ", ".join(f'"{s}"' for s in sampled) + "]",
              "contrasts = ["]
    lines += [f'  {{ name = "{n}", a = "{a}", b = "{b}", family = "{fam}" }},'
              for n, a, b, fam in contrasts(random)]
    lines += ["]"]
    if not random:
        lines += ["", "[groups.sources]"]
        lines += [f'"{arm(lv)}" = {{ results = "experiments/{results}", '
                  f'run_dir = "{SWEEP_T_RUN_DIR}", seeds = "{seeds}", members = "output" }}'
                  for lv in T_LEVELS]
    return lines


def write_pass(name: str, header: str, groups: list, av2: list, av3: list) -> None:
    out = EXP / name
    out.mkdir(parents=True, exist_ok=True)
    text = [f"# {line}".rstrip() for line in header.splitlines()] + ["", "draws = 100"]
    for g in groups:
        text += g
    (out / "design.toml").write_text("\n".join(text) + "\n")
    (out / "subjects-av2.txt").write_text("".join(f"{s}\n" for s in av2))
    (out / "subjects-av3.txt").write_text("".join(f"{s}\n" for s in av3))
    print(f"{out}: {len(av2)} + {len(av3)} subjects")


def farm(name: str, links: dict) -> None:
    out = EXP / name
    out.mkdir(exist_ok=True)
    for entry in out.iterdir():
        if entry.is_symlink():
            entry.unlink()
    for run_dir, target in links.items():
        os.symlink(os.path.relpath(target, out), out / run_dir)
    print(f"{out}: {len(links)} links")


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("which", choices=["count", "write"])
    ap.add_argument("--sampled", nargs="*", default=[],
                    help="seeded subjects to sample at 100 draws an arm")
    args = ap.parse_args(argv)

    specs = SPEC_AV2 + [LMCPS] + SPEC_AV3
    seeded = seeded_names()
    unknown = set(args.sampled) - set(seeded)
    if unknown:
        sys.exit(f"make_design: not in the corpus: {sorted(unknown)}")
    counts = {s: tally(s) for s in specs + seeded}
    pareto = {s: keeps(s, counts[s], PARETO) for s in counts}
    random = {s: pareto[s] and keeps(s, counts[s], [RANDOM, BASE]) for s in counts}
    for s in specs:
        print(f"{s}: fewest members in an arm "
              f"{min(n for n, _ in counts[s].values())}")
    for s in [LMCPS] + EXTRA_MUTANTS:
        print(f"{s}: seeds {seeds_of(s).start}-{seeds_of(s).stop - 1}")
        for a, (n, k) in counts[s].items():
            print(f"  {a:30} {n:6} members from {k:3} seeds")
    for label, kept in (("8-arm", pareto), ("random", random)):
        for corpus, names in (("specifications", specs), ("seeded", seeded)):
            out = [s for s in names if not kept[s]]
            print(f"{label} {corpus}: {len(names) - len(out)} kept, out: "
                  + (", ".join(f"{s} ({min(n for n, _ in counts[s].values())})"
                               for s in out) or "none"))
    if args.which == "count":
        return 0

    farm(LMCPS_FARM, {run_name(a, LMCPS, s): source(a, LMCPS, s)
                      for a in PARETO + [RANDOM] for s in LMCPS_SEEDS})
    farm(SEEDED_FARM, {run_name(a, m, s): source(a, m, s)
                       for a in PARETO + [RANDOM] for m in EXTRA_MUTANTS
                       for s in EXTRA_SEEDS})

    for rnd, kept, suffix in ((False, pareto, ""), (True, random, "-random")):
        what = ("random/base against nsga2-apportion/base, on the word sample of\n"
                f"2026-12-01-maximal-pooled{{}}" if rnd else
                "the paper's 8 nsga2-apportion arms")
        av2 = [s for s in SPEC_AV2 + [LMCPS] if kept[s]]
        av3 = [s for s in SPEC_AV3 if kept[s]]
        groups = [group(RESULTS, "0-29", [s for s in SPEC_AV2 + SPEC_AV3 if kept[s]],
                        SPEC_SAMPLED, rnd)]
        if kept[LMCPS]:
            groups.append(group(LMCPS_FARM, "0-329", [LMCPS], [], rnd))
        write_pass(f"2026-12-01-maximal-pooled{suffix}",
                   f"Pooled pass over 2026-11-30-maximal-rerun on {what.format('')}:\n"
                   "the 18 specification subjects at seeds 0-29, and fsm-lmcps at\n"
                   "seeds 0-329 where it passes the join rule (2026-12-01-maximal-pooled\n"
                   "make_design.py).", groups, av2, av3)

        names = [s for s in seeded if kept[s]]
        split = [s for s in seeded if pareto[s]][0::2]
        groups = [group(SEEDED, "0-4", [s for s in names if s not in EXTRA_MUTANTS],
                        sorted(set(args.sampled) & set(names)), rnd)]
        extra = [s for s in EXTRA_MUTANTS if kept[s]]
        if extra:
            groups.append(group(SEEDED_FARM, "0-29", extra,
                                sorted(set(args.sampled) & set(extra)), rnd))
        write_pass(f"2026-12-01-maximal-seeded-pooled{suffix}",
                   f"Pooled pass over 2026-11-30-maximal-rerun on "
                   f"{what.format('-seeded')}:\n"
                   "the sideways seeded corpus at seeds 0-4 and fsm-lmcps mutants m01,\n"
                   "m02, m06, m07 and m09 at seeds 0-29, less any subject where an arm\n"
                   "holds 3 or fewer members (2026-12-01-maximal-pooled make_design.py).",
                   groups, [s for s in names if s in split],
                   [s for s in names if s not in split])
    return 0


if __name__ == "__main__":
    sys.exit(main())
