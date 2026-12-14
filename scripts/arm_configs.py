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
subject list or with a measure nothing computes.

`verify` reads each run directory under the result trees. A run's
`config.toml` (the arm's file with the `parallel` line the runner adds) must
be one of the declared configs byte for byte, and its `run.json` must record
every declared key at the declared value: null only where the key is unread on
that repair path and the arm leaves it at its default. It also refuses a run
that stopped on a budget other than `stopped_by_expected` (the declaration's
top-level key, default `individuals`), and runs from more than one commit or
from a dirty build. Runs without `run.json` (killed at the harness cap, or
failed) are listed and do not fail the check. It exits 1 on any mismatch.
"""

from __future__ import annotations

import argparse
import json
import math
import re
import sys
from pathlib import Path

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
                               "stopped_by_expected"}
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
    return {"sweep": sweep, "arms": configs, "stopped_by": stopped_by,
            "lists": lists}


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
    return files


def existing_files(campaign: Path) -> dict[Path, str]:
    out = {}
    for sub, pattern in (("configs", "*.toml"), ("lists", "*.txt")):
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
    for sub in ("configs", "lists"):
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
              defaults_path: Path = DEFAULTS_PATH) -> int:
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
        problems += measure_problems(campaign)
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
    if got != stopped_by:
        problems.append(f"{run_dir}: stopped_by {got!r}, expected "
                        f"{stopped_by!r}")
    return arm, problems, manifest


def cmd_verify(campaign: Path, results: list[Path],
               defaults_path: Path = DEFAULTS_PATH) -> int:
    defaults = load_defaults(defaults_path)
    decl = load_declaration(campaign, defaults)
    have = existing_files(campaign)
    want = expected_files(campaign, defaults_path)
    if have != want:
        print("arm_configs: configs/ differs from the declaration; run "
              "`check` first", file=sys.stderr)
        return 1
    by_text = {text: rel.stem.split("_", 2)[2] for rel, text in want.items()}
    problems: list[str] = []
    no_manifest: list[Path] = []
    per_arm: dict[str, int] = {}
    commits: dict[str, int] = {}
    n = 0
    for root in results:
        if not root.is_dir():
            problems.append(f"{root}: not a directory")
            continue
        for cfg in sorted(root.rglob("config.toml")):
            run_dir = cfg.parent
            n += 1
            arm, found, manifest = check_run(run_dir, by_text, decl["arms"],
                                             defaults, decl["stopped_by"])
            problems += found
            if arm is not None:
                per_arm[arm] = per_arm.get(arm, 0) + 1
            if manifest is None and arm is not None:
                no_manifest.append(run_dir)
            if manifest is not None:
                commit = str(manifest.get("commit"))
                commits[commit] = commits.get(commit, 0) + 1
                if str(manifest.get("dirty", "0")) not in ("0", "False",
                                                           "false"):
                    problems.append(f"{run_dir}: built dirty")
    if len(commits) > 1:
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
        if name == "verify":
            p.add_argument("--results", type=Path, nargs="+", required=True,
                           help="result trees holding the run directories")
    args = parser.parse_args(argv)
    try:
        if args.cmd == "write":
            return cmd_write(args.campaign, args.defaults)
        if args.cmd == "check":
            return cmd_check(args.campaign, args.final, args.defaults)
        return cmd_verify(args.campaign, args.results, args.defaults)
    except DeclarationError as exc:
        print(f"arm_configs: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
