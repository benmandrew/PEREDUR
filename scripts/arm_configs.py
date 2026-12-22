#!/usr/bin/env python3
"""Write, check and verify a campaign's configs from its declared arms.

A campaign that declares its arms keeps `arms.toml` in its directory: a
`[shared]` table of keys and one `[arms.<name>]` table per arm, each key a
TOML path such as `"genetic.novelty"`. Every config the campaign runs is
written from that file and from `example-config.toml`, which holds every key
the binary reads at its built-in default, so each config states every key and
none inherits a default a later commit may move. The configs are tracked under
`configs/` beside the declaration, at the path `run_experiments.py` reads the
selection scheme from: `configs/<scheme>/wkoff/log/sweep_<S>_<arm>.toml`.

    python3 scripts/arm_configs.py write  experiments/2026-12-journal
    python3 scripts/arm_configs.py check  experiments/2026-12-journal [--final]
    python3 scripts/arm_configs.py verify experiments/2026-12-journal \\
        --results experiments/results-journal-subject [...]

A `[lists.<file>]` table declares a subject list for a phase that runs no
profile, such as an aurus phase: `role` and `languages` select registry
entries as `run_experiments.registry_role` does, and `write` puts their input
paths, one per line, in `lists/<file>` beside the declaration. `check` treats
a list like a config, so a registry change that moves an entry's role is
caught at every stage until the list is rewritten.

`check` exits 1 when `configs/` differs from what `write` would produce, so a
hand edit, a stale tree or a moved default is caught before any run. It is the
campaign's `configs` line, which `stage` and each tick run. With `--final` it
also refuses a registry that still has `candidate` entries, a journal
profile with no subject, or a measure of campaign.toml's `[measures]` table
with no producing phase, so the final campaign cannot launch on a partial
subject list or with a measure nothing computes. `--campaign DIR` reads the
measures of the campaign.toml in DIR instead, for a campaign such as the
pilot that runs another declaration's arms.

`verify` reads each run directory under the result trees. A run's
`config.toml` (the arm's file with the `parallel` line the runner adds) must
be one of the declared configs byte for byte, and its `run.json` must record
every declared key at the declared value: null only where the key is unread on
that repair path and the arm leaves it at its default. It also refuses a run
that stopped on a budget other than `stopped_by_expected` (the declaration's
top-level key, default `individuals`), and runs from more than one commit or
from a dirty build. Runs without `run.json` (failed, or killed at the
harness cap before it could write one) are listed and do not fail the check.
A run killed at the cap that wrote its stats-only `run.json` (`stopped_by`
`killed`) has its config and commit checked like any other, is exempt from
the `stopped_by` check, and is listed too. It exits 1 on any mismatch.

An `[accepted_commits."<full hash>"]` table lets runs come from more than one
commit, after an engine fix that only some runs had to be repeated for. Each
table states a `reason`, and may limit the commit to some `arms` and
`languages`. Once the declaration has one such table, every run's commit must
be listed and must cover the run's arm and language, so a run the fix made
stale is refused under its old commit. The checkout's own commit, the one
`verify` runs from, counts as listed for every arm and language unless a table
names it: a commit cannot state its own hash, and a campaign entry pinned to
it builds the engine from it.

`--max-failed F` also refuses the trees when more than the share F of the runs
that ended, by their harness.json, crashed or stopped on a tooling error. The
campaign's verify phases pass it, so that a block of failed runs stops the
queue: the runner itself exits 0 whatever its runs did.
"""

from __future__ import annotations

import argparse
import json
import math
import re
import subprocess
import sys
from pathlib import Path

from common import KILLED, finished

try:
    import tomllib
except ModuleNotFoundError:  # Python 3.10
    import tomli as tomllib

REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULTS_PATH = REPO_ROOT / "example-config.toml"
WEAKENING_DIR = "wkoff"
METRIC_DIR = "log"
# Added by run_experiments.derive_config to size each run's thread pool; it is
# not part of the design, so the runner's line is stripped before comparing.
RUNNER_KEYS = {"runtime.parallel"}
PARALLEL_LINE = re.compile(r"(?m)^parallel = \d+\n")
PARALLEL_TABLE = re.compile(r"\n\n\[runtime\]\nparallel = \d+\n\Z")


def strip_runner_lines(text: str) -> str:
    """A run's config.toml less what derive_config added: a `parallel` line
    under [runtime], or a [runtime] table of that line alone at the end."""
    if PARALLEL_TABLE.search(text):
        return PARALLEL_TABLE.sub("\n", text)
    return PARALLEL_LINE.sub("", text, 1)
STOPPED_BY_DEFAULT = "individuals"


class DeclarationError(Exception):
    pass


def flatten(table: dict, prefix: str = "") -> dict:
    """{"genetic": {"novelty": false}} -> {"genetic.novelty": false}."""
    out = {}
    for k, v in table.items():
        path = f"{prefix}{k}"
        if isinstance(v, dict):
            out.update(flatten(v, f"{path}."))
        else:
            out[path] = v
    return out


def load_defaults(path: Path = DEFAULTS_PATH) -> dict:
    """Every key the binary reads, in template order, at its default."""
    with path.open("rb") as fh:
        return flatten(tomllib.load(fh))


def _coerce(key: str, value, default):
    """The declared value, held to the type of the binary's default."""
    if isinstance(default, bool):
        if not isinstance(value, bool):
            raise DeclarationError(f"{key}: expected true or false, "
                                   f"not {value!r}")
        return value
    if isinstance(default, int):
        if isinstance(value, bool) or not isinstance(value, int):
            raise DeclarationError(f"{key}: expected an integer, not {value!r}")
        return value
    if isinstance(default, float):
        if isinstance(value, bool) or not isinstance(value, (int, float)):
            raise DeclarationError(f"{key}: expected a number, not {value!r}")
        return float(value)
    if isinstance(default, str):
        if not isinstance(value, str):
            raise DeclarationError(f"{key}: expected a string, not {value!r}")
        return value
    raise DeclarationError(f"{key}: unsupported default type {default!r}")


def load_declaration(campaign: Path, defaults: dict) -> dict:
    """{"sweep", "stopped_by", "arms": {name: flat config}} from arms.toml."""
    path = campaign / "arms.toml"
    if not path.exists():
        raise DeclarationError(f"{path}: no arms.toml")
    with path.open("rb") as fh:
        decl = tomllib.load(fh)
    unknown_top = set(decl) - {"sweep", "shared", "arms", "lists",
                               "designs", "stopped_by_expected",
                               "accepted_commits"}
    if unknown_top:
        raise DeclarationError(f"{path}: unknown top-level key(s) "
                               f"{', '.join(sorted(unknown_top))}")
    sweep = decl.get("sweep")
    if not isinstance(sweep, str) or not re.fullmatch(r"[A-Z]", sweep):
        raise DeclarationError(f"{path}: sweep must be one capital letter")
    arms = decl.get("arms")
    if not isinstance(arms, dict) or not arms:
        raise DeclarationError(f"{path}: no [arms.<name>] table")

    def overrides(table: dict, where: str) -> dict:
        out = {}
        for key, value in table.items():
            if isinstance(value, dict):
                raise DeclarationError(
                    f"{path}: {where}: write keys as quoted TOML paths "
                    f"(\"{key}.<key>\" = ...), not as a nested table")
            if key in RUNNER_KEYS:
                raise DeclarationError(f"{path}: {where}: {key} is set by "
                                       f"the runner, not the declaration")
            if key not in defaults:
                raise DeclarationError(f"{path}: {where}: unknown key {key}")
            out[key] = _coerce(key, value, defaults[key])
        return out

    shared = overrides(decl.get("shared", {}), "[shared]")
    configs = {}
    for name, table in arms.items():
        if not re.fullmatch(r"[a-z0-9][a-z0-9-]*", name):
            raise DeclarationError(f"{path}: arm name {name!r}: use lowercase "
                                   f"letters, digits and hyphens")
        if not isinstance(table, dict):
            raise DeclarationError(f"{path}: arms.{name} is not a table")
        configs[name] = {**defaults, **shared,
                         **overrides(table, f"[arms.{name}]")}
    stopped_by = decl.get("stopped_by_expected", STOPPED_BY_DEFAULT)
    lists = {}
    for name, table in (decl.get("lists") or {}).items():
        if not re.fullmatch(r"[a-z0-9][a-z0-9-]*\.txt", name):
            raise DeclarationError(f"{path}: list name {name!r}: use "
                                   f"lowercase letters, digits, hyphens "
                                   f"and .txt")
        if not isinstance(table, dict) or set(table) != {"role",
                                                          "languages"}:
            raise DeclarationError(f"{path}: lists.{name} takes exactly "
                                   f"role and languages")
        languages = table["languages"]
        if not isinstance(table["role"], str) or \
                not isinstance(languages, list) or not languages:
            raise DeclarationError(f"{path}: lists.{name}: role is a string "
                                   f"and languages a non-empty list")
        lists[name] = (table["role"], tuple(languages))
    designs = {}
    for name, table in (decl.get("designs") or {}).items():
        where = f"{path}: designs.{name}"
        if not re.fullmatch(r"[a-z0-9][a-z0-9-]*\.toml", name):
            raise DeclarationError(f"{where}: use lowercase letters, digits, "
                                   f"hyphens and .toml")
        if not isinstance(table, dict) or not DESIGN_REQUIRED <= set(
                table) <= DESIGN_KEYS:
            raise DeclarationError(
                f"{where} takes {', '.join(sorted(DESIGN_REQUIRED))} and "
                f"optionally {', '.join(sorted(DESIGN_KEYS - DESIGN_REQUIRED))}")
        if ("aurus_out" in table) != ("aurus_list" in table):
            raise DeclarationError(f"{where}: aurus_out and aurus_list go "
                                   f"together")
        if not all(isinstance(v, str) and v for v in table.values()):
            raise DeclarationError(f"{where}: every value is a string")
        designs[name] = dict(table)
    return {"sweep": sweep, "arms": configs, "stopped_by": stopped_by,
            "lists": lists, "designs": designs,
            "accepted_commits": load_accepted_commits(
                path, decl.get("accepted_commits", {}), configs)}


# The language of a run's specification, by its file's suffix.
LANGUAGE_OF_SUFFIX = {".tlsf": "tlsf", ".json": "fretish", ".psp": "psp",
                      ".spectra": "spectra"}


def load_accepted_commits(path: Path, table, arms: dict) -> dict:
    """{full hash: {"reason", "arms", "languages"}}; None for arms or
    languages means every one."""
    if not isinstance(table, dict):
        raise DeclarationError(f"{path}: accepted_commits is a table of "
                               f"[accepted_commits.\"<full hash>\"] tables")
    out = {}
    for commit, entry in table.items():
        where = f"{path}: accepted_commits.{commit}"
        if not re.fullmatch(r"[0-9a-f]{40}", commit):
            raise DeclarationError(f"{where}: give the full 40-digit hash")
        if not isinstance(entry, dict) or \
                set(entry) - {"reason", "arms", "languages"}:
            raise DeclarationError(f"{where} takes reason, and optionally "
                                   f"arms and languages")
        if not isinstance(entry.get("reason"), str) or not entry["reason"]:
            raise DeclarationError(f"{where}: state the reason")
        for key, known in (("arms", set(arms)),
                           ("languages", set(LANGUAGE_OF_SUFFIX.values()))):
            value = entry.get(key)
            if value is None:
                continue
            if not isinstance(value, list) or not value or \
                    not all(isinstance(v, str) for v in value):
                raise DeclarationError(f"{where}: {key} is a non-empty list "
                                       f"of names")
            if set(value) - known:
                raise DeclarationError(
                    f"{where}: unknown {key} "
                    f"{', '.join(sorted(set(value) - known))}")
        out[commit] = {"reason": entry["reason"], "arms": entry.get("arms"),
                       "languages": entry.get("languages")}
    return out


def run_language(run_dir: Path) -> str | None:
    """The language of a run directory's specification, or None when its name
    holds no specification this checkout knows."""
    m = re.search(r"_wkoff_log_(.+)_seed\d+$", run_dir.name)
    if not m:
        return None
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import run_experiments as rx  # imports the registry
    spec = rx.SPECS.get(m.group(1))
    return LANGUAGE_OF_SUFFIX.get(Path(spec["input"]).suffix) if spec else None


def checkout_commit(path: Path) -> str | None:
    """The full hash of the commit checked out at path, or None outside git."""
    try:
        proc = subprocess.run(["git", "-C", str(path), "rev-parse", "HEAD"],
                              capture_output=True, text=True, check=False)
    except OSError:
        return None
    out = proc.stdout.strip()
    return out if proc.returncode == 0 and re.fullmatch(r"[0-9a-f]{40}", out) \
        else None


def with_own_commit(accepted: dict, own: str | None) -> dict:
    """The declared commits, plus the checkout's own for every arm and
    language when there is any declaration and no table names it."""
    if not accepted or own is None or own in accepted:
        return accepted
    return {**accepted, own: {"reason": "the checkout's own commit",
                              "arms": None, "languages": None}}


def commit_problem(run_dir: Path, arm: str | None, commit: str,
                   accepted: dict) -> str | None:
    """Why the declared commits do not cover this run, or None."""
    entry = accepted.get(commit)
    if entry is None:
        return f"{run_dir}: commit {commit} is not an accepted commit"
    if entry["arms"] is not None and arm is not None and \
            arm not in entry["arms"]:
        return (f"{run_dir}: commit {commit} is not accepted for arm {arm}; "
                f"rerun it")
    if entry["languages"] is not None:
        language = run_language(run_dir)
        if language not in entry["languages"]:
            return (f"{run_dir}: commit {commit} is not accepted for "
                    f"{language or 'an unknown language'}; rerun it")
    return None


# A `[designs.<file>]` table declares the pooled design of one profile's
# runs (scripts/pooled_design.py): `write` puts it in designs/<file>, with its
# subjects, one a line, in designs/<stem>-subjects.txt for the fingerprint
# step. `profile` gives the subjects, the arms and the results tree; `seeds`
# the seeds pooled; `rebuilds` the directory under which a host analysis
# phase writes climb_free.py's rebuilds, `<rebuilds>/<results tree>/<run>`,
# read as the -preclimb arms; `aurus_out` and `aurus_list` an aurus phase's
# output and subject list, read as the arm `aurus` on the TLSF subjects it
# ran.
DESIGN_REQUIRED = {"profile", "seeds", "rebuilds"}
DESIGN_KEYS = DESIGN_REQUIRED | {"aurus_out", "aurus_list"}
# The pre-registered pairwise contrasts (EVALUATION.md, "Statistics"; read
# by journal_tables.py): RQ2 sets each comparison arm against base without
# the climb; RQ3 takes each factor's simple effects, novelty and removal in
# both readings and the climb in each cell; a profile of base and full alone
# compares the two in both readings. AuRUS is compared with full.
RQ2_ARMS = ("ladder", "scalarised", "random")
RQ3_CELLS = ("base", "plus-novelty", "plus-remove", "full")
RQ3_SIMPLE = {"novelty": (("plus-novelty", "base"), ("full", "plus-remove")),
              "removal": (("plus-remove", "base"), ("full", "plus-novelty"))}
PRECLIMB = "-preclimb"


def design_contrasts(levels: list, climbs: set) -> list:
    """(name, a, b, family) of the contrasts a profile's levels support."""
    out = []
    if set(RQ2_ARMS) <= set(levels) and "base" in levels:
        out += [(f"rq2-{arm}", arm, "base" + PRECLIMB, "rq2")
                for arm in RQ2_ARMS]
    if set(RQ3_CELLS) <= set(levels):
        for factor, pairs in RQ3_SIMPLE.items():
            for on, off in pairs:
                out.append((f"{factor}-{off}", on, off, factor))
                out.append((f"{factor}-{off}{PRECLIMB}", on + PRECLIMB,
                            off + PRECLIMB, factor))
        out += [(f"climb-{cell}", cell, cell + PRECLIMB, "climb")
                for cell in RQ3_CELLS]
    elif set(levels) == {"base", "full"}:
        out += [("full-base", "full", "base", "full"),
                (f"full-base{PRECLIMB}", "full" + PRECLIMB,
                 "base" + PRECLIMB, "full")]
        out += [(f"climb-{cell}", cell, cell + PRECLIMB, "climb")
                for cell in ("base", "full")]
    return [c for c in out
            if all(x[:-len(PRECLIMB)] in climbs for x in c[1:3]
                   if x.endswith(PRECLIMB))]


def _toml_str(v: str) -> str:
    return json.dumps(v)


def render_design(campaign: Path, decl: dict, name: str, table: dict
                  ) -> tuple[str, str]:
    """(design.toml, subject list) for one [designs.<file>] table."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import run_experiments as rx  # imports the registry
    from aurus_campaign import subject_name
    profile = rx.PROFILES.get(table["profile"])
    if profile is None:
        raise DeclarationError(f"designs.{name}: no profile "
                               f"{table['profile']!r}")
    sweep = decl["sweep"]
    levels = [lv for lv in profile["levels"][sweep] if lv in decl["arms"]]
    scheme = {lv: decl["arms"][lv]["genetic.selection_scheme"]
              for lv in levels}
    climbs = {lv for lv in levels if decl["arms"][lv]["filters.climb_output"]}
    contrasts = design_contrasts(levels, climbs)
    if not contrasts:
        raise DeclarationError(f"designs.{name}: profile {table['profile']} "
                               f"has no pre-registered contrast")
    results = Path(profile["results_dir"]).resolve().relative_to(REPO_ROOT)
    run_dir = f"sweep_{sweep}_{{level}}_{{scheme}}_wkoff_log_{{subject}}_seed{{seed:02d}}"

    def arm(level: str) -> str:
        base = level[:-len(PRECLIMB)] if level.endswith(PRECLIMB) else level
        return "aurus" if level == "aurus" else f"{scheme[base]}/{level}"

    def sources(with_aurus: str | None) -> list[str]:
        lines = []
        for lv in sorted(climbs):
            lines.append(
                f'"{arm(lv + PRECLIMB)}" = {{ results = '
                f'{_toml_str(table["rebuilds"] + "/" + results.name)}, '
                f'run_dir = {_toml_str(run_dir.replace("{level}", lv))} }}')
        if with_aurus is not None:
            lines.append(
                f'"aurus" = {{ results = {_toml_str(table["aurus_out"])}, '
                f'run_dir = {_toml_str(with_aurus + "/seed-{seed:02d}")}, '
                f'members = "aurus" }}')
        return lines

    def group(subjects: list, with_aurus: str | None, note: str) -> str:
        cs = contrasts + ([("aurus", "aurus", "full", "aurus")]
                          if with_aurus is not None else [])
        body = [f"# {note}", "[[groups]]",
                f"results = {_toml_str(str(results))}",
                f"run_dir = {_toml_str(run_dir)}",
                f"seeds = {_toml_str(table['seeds'])}",
                "subjects = [" + ", ".join(_toml_str(x) for x in subjects)
                + "]", "contrasts = ["]
        body += [f"  {{ name = {_toml_str(n)}, a = {_toml_str(arm(a))}, "
                 f"b = {_toml_str(arm(b))}, family = {_toml_str(f)} }},"
                 for n, a, b, f in cs]
        body += ["]", "[groups.sources]", *sources(with_aurus)]
        return "\n".join(body) + "\n"

    aurus_names = {}
    if "aurus_out" in table:
        listing = REPO_ROOT / table["aurus_list"]
        if not listing.is_file():
            raise DeclarationError(f"designs.{name}: no aurus_list "
                                   f"{table['aurus_list']}")
        ran = {line.strip() for line in listing.read_text().splitlines()
               if line.strip() and not line.startswith("#")}
        for spec in profile["specs"]:
            path = Path(rx.SPECS[spec]["input"]).resolve()
            rel = str(path.relative_to(REPO_ROOT))
            if rel in ran:
                aurus_names[spec] = subject_name(path)
    plain = [x for x in profile["specs"] if x not in aurus_names]
    same = [x for x in profile["specs"] if aurus_names.get(x) == x]
    other = [x for x in profile["specs"]
             if x in aurus_names and aurus_names[x] != x]
    parts = [f"# Written by scripts/arm_configs.py from "
             f"experiments/{campaign.resolve().name}/arms.toml, design "
             f"{name}.", "# Do not edit: change arms.toml and run "
             "`arm_configs.py write`.", ""]
    if plain:
        parts.append(group(plain, None, f"{table['profile']}: every arm."))
    if same:
        parts.append(group(same, "{subject}",
                           f"{table['profile']}: TLSF subjects AuRUS ran."))
    for x in other:
        parts.append(group([x], aurus_names[x],
                           f"{table['profile']}: AuRUS names {x} "
                           f"{aurus_names[x]}."))
    subjects = "".join(f"{x}\n" for x in profile["specs"])
    return "\n".join(parts), subjects


def render_list(role: str, languages: tuple) -> str:
    """The registry's entries of `role` in `languages`, one input path per
    line, relative to the repository root, in registry order."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import run_experiments as rx  # imports the registry
    unknown = set(languages) - {lang for _, lang, _ in rx.REGISTRY_ROLES}
    if unknown:
        raise DeclarationError(f"no registry entry is in language(s) "
                               f"{', '.join(sorted(unknown))}")
    lines = []
    for name in rx.registry_role(role, languages):
        path = Path(rx.SPECS[name]["input"]).resolve()
        lines.append(str(path.relative_to(REPO_ROOT)))
    return "".join(f"{line}\n" for line in lines)


def _value(v) -> str:
    if isinstance(v, bool):
        return "true" if v else "false"
    if isinstance(v, str):
        return json.dumps(v)
    if isinstance(v, float):
        text = repr(v)
        return text if ("." in text or "e" in text) else f"{text}.0"
    return str(v)


def render(campaign_name: str, arm: str, config: dict) -> str:
    """One arm's config as TOML, every key in template order."""
    lines = [(f"# Written by scripts/arm_configs.py from "
              f"experiments/{campaign_name}/arms.toml, arm {arm}."),
             ("# Do not edit: change arms.toml and run "
              "`arm_configs.py write`.")]
    section = None
    for key, value in config.items():
        head, _, name = key.rpartition(".")
        if head != section:
            lines += ["", f"[{head}]"]
            section = head
        lines.append(f"{name} = {_value(value)}")
    return "\n".join(lines) + "\n"


def config_path(sweep: str, arm: str, config: dict) -> Path:
    scheme = config["genetic.selection_scheme"]
    return (Path("configs") / scheme / WEAKENING_DIR / METRIC_DIR
            / f"sweep_{sweep}_{arm}.toml")


def expected_files(campaign: Path, defaults_path: Path = DEFAULTS_PATH
                   ) -> dict[Path, str]:
    defaults = load_defaults(defaults_path)
    decl = load_declaration(campaign, defaults)
    files = {config_path(decl["sweep"], arm, cfg):
             render(campaign.resolve().name, arm, cfg)
             for arm, cfg in decl["arms"].items()}
    for name, (role, languages) in decl["lists"].items():
        files[Path("lists") / name] = render_list(role, languages)
    for name, table in decl["designs"].items():
        design, subjects = render_design(campaign, decl, name, table)
        files[Path("designs") / name] = design
        files[Path("designs") / (name[:-len(".toml")] + "-subjects.txt")] = \
            subjects
    return files


def existing_files(campaign: Path) -> dict[Path, str]:
    out = {}
    for sub, pattern in (("configs", "*.toml"), ("lists", "*.txt"),
                         ("designs", "*.toml"), ("designs", "*.txt")):
        root = campaign / sub
        if root.is_dir():
            out.update({p.relative_to(campaign): p.read_text()
                        for p in sorted(root.rglob(pattern))})
    return out


def cmd_write(campaign: Path, defaults_path: Path = DEFAULTS_PATH) -> int:
    want = expected_files(campaign, defaults_path)
    for rel in existing_files(campaign):
        if rel not in want:
            (campaign / rel).unlink()
    for rel, text in want.items():
        path = campaign / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
    for sub in ("configs", "lists", "designs"):
        root = campaign / sub
        dirs = sorted(root.rglob("*"), reverse=True) if root.is_dir() else []
        for d in [*dirs, root]:
            if d.is_dir() and not any(d.iterdir()):
                d.rmdir()
    print(f"wrote {len(want)} file(s) under {campaign}")
    return 0


def registry_problems() -> list[str]:
    """Why the registry cannot yet give the final campaign its subjects."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import run_experiments as rx  # imports the registry
    problems = []
    candidates: dict[str, int] = {}
    for _, language, role in rx.REGISTRY_ROLES:
        if role == "candidate":
            candidates[language] = candidates.get(language, 0) + 1
    for language, n in sorted(candidates.items()):
        problems.append(f"registry: {n} {language} candidate(s) not yet "
                        f"timed by the slow probe (examples/"
                        f"registry-probe.csv)")
    for name, profile in sorted(rx.PROFILES.items()):
        if name.startswith("journal-") and not profile["specs"]:
            problems.append(f"profile {name}: no specification")
        for missing in profile.get("requires", ()):
            problems.append(f"profile {name}: {missing}")
    return problems


def measure_problems(campaign: Path) -> list[str]:
    """Why the campaign's declared measures cannot all be produced: its
    campaign.toml has no [measures] table, or a measure has no producing
    phase (campaign.measure_problems)."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import campaign as cp
    root = campaign.resolve()
    try:
        loaded = cp.load_campaign(root.name, root.parent.parent, known=None)
    except cp.CampaignError as exc:
        return [str(exc)]
    return cp.measure_problems(loaded)


def cmd_check(campaign: Path, final: bool,
              defaults_path: Path = DEFAULTS_PATH,
              measures_of: Path | None = None) -> int:
    try:
        want = expected_files(campaign, defaults_path)
    except DeclarationError as exc:
        print(f"arm_configs: {exc}", file=sys.stderr)
        return 1
    have = existing_files(campaign)
    problems = []
    for rel in sorted(set(want) | set(have)):
        if rel not in have:
            problems.append(f"missing: {rel}")
        elif rel not in want:
            problems.append(f"not declared: {rel}")
        elif have[rel] != want[rel]:
            problems.append(f"differs from the declaration: {rel}")
    if final:
        problems += registry_problems()
        problems += measure_problems(measures_of or campaign)
        problems += [f"{rel}: no subject" for rel, text in sorted(want.items())
                     if rel.parts[0] == "lists" and not text]
    for p in problems:
        print(f"arm_configs: {p}", file=sys.stderr)
    if problems:
        print(f"arm_configs: {len(problems)} problem(s)", file=sys.stderr)
        if any(p.split(":")[0] in ("missing", "not declared",
                                   "differs from the declaration")
               for p in problems):
            print(f"arm_configs: for config drift, run `arm_configs.py write "
                  f"{campaign}` and commit the result", file=sys.stderr)
        return 1
    print(f"arm_configs: {len(want)} file(s) match {campaign / 'arms.toml'}")
    return 0


def _same(declared, recorded) -> bool:
    if isinstance(declared, bool) or isinstance(recorded, bool):
        return declared is recorded
    if isinstance(declared, (int, float)) and isinstance(recorded, (int, float)):
        return math.isclose(declared, recorded, rel_tol=0, abs_tol=1e-12)
    return declared == recorded


def check_run(run_dir: Path, by_text: dict[str, str], arms: dict,
              defaults: dict, stopped_by: str) -> tuple[str | None, list[str],
                                                         dict | None]:
    """(arm, problems, run.json) for one run directory."""
    text = strip_runner_lines((run_dir / "config.toml").read_text())
    arm = by_text.get(text)
    if arm is None:
        return None, [f"{run_dir}: config.toml is not a declared config"], None
    manifest_path = run_dir / "run.json"
    if not manifest_path.exists():
        return arm, [], None
    manifest = json.loads(manifest_path.read_text())
    recorded = {k: v for k, v in flatten(manifest.get("config", {})).items()
                if k not in RUNNER_KEYS}
    problems = []
    declared = arms[arm]
    for key, value in declared.items():
        if key not in recorded:
            problems.append(f"{run_dir}: run.json has no {key}")
        elif recorded[key] is None:
            if not _same(value, defaults[key]):
                problems.append(f"{run_dir}: {key} declared {value!r} but "
                                f"unread on this path")
        elif not _same(value, recorded[key]):
            problems.append(f"{run_dir}: {key} declared {value!r}, ran "
                            f"{recorded[key]!r}")
    for key in sorted(set(recorded) - set(declared)):
        problems.append(f"{run_dir}: the binary records {key}, which the "
                        f"declaration does not state (example-config.toml "
                        f"is stale)")
    got = manifest.get("stopped_by")
    if got != stopped_by and got != KILLED:
        problems.append(f"{run_dir}: stopped_by {got!r}, expected "
                        f"{stopped_by!r}")
    return arm, problems, manifest


# harness.json outcomes of a run that measured nothing.
FAILED_OUTCOMES = ("crash", "tooling-error")


def harness_outcome(run_dir: Path) -> str | None:
    """How the harness saw a run end, or None where it has not."""
    path = run_dir / "harness.json"
    if not path.is_file():
        return None
    return json.loads(path.read_text()).get("outcome")


def cmd_verify(campaign: Path, results: list[Path],
               defaults_path: Path = DEFAULTS_PATH,
               max_failed: float | None = None,
               own_commit: str | None = None) -> int:
    """own_commit is the checkout's commit; None reads it from git."""
    defaults = load_defaults(defaults_path)
    decl = load_declaration(campaign, defaults)
    have = existing_files(campaign)
    want = expected_files(campaign, defaults_path)
    if have != want:
        print("arm_configs: configs/ differs from the declaration; run "
              "`check` first", file=sys.stderr)
        return 1
    # Only the arm configs name an arm; lists/ and designs/ are inputs.
    by_text = {text: rel.stem.split("_", 2)[2] for rel, text in want.items()
               if rel.parts[0] == "configs"}
    problems: list[str] = []
    no_manifest: list[Path] = []
    killed: list[Path] = []
    per_arm: dict[str, int] = {}
    commits: dict[str, int] = {}
    accepted = with_own_commit(
        decl["accepted_commits"],
        own_commit if own_commit is not None else checkout_commit(campaign))
    ended = 0
    failed: list[Path] = []
    n = 0
    for root in results:
        if not root.is_dir():
            problems.append(f"{root}: not a directory")
            continue
        for cfg in sorted(root.rglob("config.toml")):
            run_dir = cfg.parent
            n += 1
            outcome = harness_outcome(run_dir)
            ended += outcome is not None
            if outcome in FAILED_OUTCOMES:
                failed.append(run_dir)
            arm, found, manifest = check_run(run_dir, by_text, decl["arms"],
                                             defaults, decl["stopped_by"])
            problems += found
            if arm is not None:
                per_arm[arm] = per_arm.get(arm, 0) + 1
            if manifest is None and arm is not None:
                no_manifest.append(run_dir)
            if manifest is not None and not finished(manifest):
                killed.append(run_dir)
            if manifest is not None:
                commit = str(manifest.get("commit"))
                commits[commit] = commits.get(commit, 0) + 1
                why = (commit_problem(run_dir, arm, commit, accepted)
                       if accepted else None)
                if why:
                    problems.append(why)
                if str(manifest.get("dirty", "0")) not in ("0", "False",
                                                           "false"):
                    problems.append(f"{run_dir}: built dirty")
    if max_failed is not None and len(failed) > max_failed * ended:
        problems.append(f"{len(failed)} of {ended} ended run(s) crashed or "
                        f"stopped on a tooling error, over the share "
                        f"{max_failed:g} allowed")
    if len(commits) > 1 and not accepted:
        problems.append("runs from more than one commit: " + ", ".join(
            f"{c} ({k})" for c, k in sorted(commits.items())))
    print(f"arm_configs: {n} run(s); " + ", ".join(
        f"{a} {k}" for a, k in sorted(per_arm.items())))
    if commits:
        print(f"arm_configs: commit {', '.join(sorted(commits))}")
    if no_manifest:
        print(f"arm_configs: {len(no_manifest)} run(s) without run.json "
              f"(killed at the cap, failed, or still running):")
        for d in no_manifest:
            print(f"  {d}")
    if failed:
        print(f"arm_configs: {len(failed)} of {ended} ended run(s) crashed "
              f"or stopped on a tooling error:")
        for d in failed:
            print(f"  {d}")
    if killed:
        print(f"arm_configs: {len(killed)} run(s) killed at the cap, with a "
              f"stats-only run.json:")
        for d in killed:
            print(f"  {d}")
    for p in problems:
        print(f"arm_configs: {p}", file=sys.stderr)
    if n == 0:
        print("arm_configs: no run directory found", file=sys.stderr)
        return 1
    return 1 if problems else 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="cmd", required=True)
    for name in ("write", "check", "verify"):
        p = sub.add_parser(name)
        p.add_argument("campaign", type=Path,
                       help="the campaign directory holding arms.toml")
        p.add_argument("--defaults", type=Path, default=DEFAULTS_PATH,
                       help="the template of every key at its default")
        if name == "check":
            p.add_argument("--final", action="store_true",
                           help="also refuse a registry with candidates, "
                                "a journal profile with no subject, or a "
                                "measure with no producing phase")
            p.add_argument("--campaign", type=Path, dest="measures_of",
                           help="with --final, the campaign directory whose "
                                "campaign.toml declares the measures "
                                "(default: the arms.toml directory)")
        if name == "verify":
            p.add_argument("--results", type=Path, nargs="+", required=True,
                           help="result trees holding the run directories")
            p.add_argument("--max-failed", type=float, metavar="F",
                           help="also refuse the trees when more than this "
                                "share of the ended runs crashed or stopped "
                                "on a tooling error (0 to 1)")
    args = parser.parse_args(argv)
    try:
        if args.cmd == "write":
            return cmd_write(args.campaign, args.defaults)
        if args.cmd == "check":
            return cmd_check(args.campaign, args.final, args.defaults,
                             args.measures_of)
        if args.max_failed is not None and not 0 <= args.max_failed <= 1:
            parser.error("--max-failed is a share from 0 to 1")
        return cmd_verify(args.campaign, args.results, args.defaults,
                          args.max_failed)
    except DeclarationError as exc:
        print(f"arm_configs: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
