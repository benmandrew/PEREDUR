#!/usr/bin/env python3
"""Tests for arm_configs.py over a synthetic campaign. No pytest; run it
directly. Every failure is reported together at the end."""

import io
import json
import sys
import tempfile
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import arm_configs as A

DEFAULTS = """\
[genetic]
generations = 10
population_size = 200
selection_scheme = "nsga2-apportion"
novelty = false

[fitness]
weight_status = 0.7
status_grading = "mrs"

[tlsf.mutation]
p_assumption = 0.3
"""

ARMS = """\
sweep = "J"

[shared]
"genetic.population_size" = 100

[arms.base]

[arms.plus-novelty]
"genetic.novelty" = true

[arms.scalarised]
"genetic.selection_scheme" = "weighted"
"""


def campaign(arms: str = ARMS) -> tuple[Path, Path]:
    root = Path(tempfile.mkdtemp())
    (root / "example-config.toml").write_text(DEFAULTS)
    c = root / "experiments" / "2026-12-test"
    c.mkdir(parents=True)
    (c / "arms.toml").write_text(arms)
    return c, root / "example-config.toml"


def quiet(fn, *args, **kw):
    out, err = io.StringIO(), io.StringIO()
    with redirect_stdout(out), redirect_stderr(err):
        rc = fn(*args, **kw)
    return rc, out.getvalue() + err.getvalue()


def test_write_states_every_key_at_its_path():
    c, d = campaign()
    quiet(A.cmd_write, c, d)
    base = c / "configs/nsga2-apportion/wkoff/log/sweep_J_base.toml"
    scal = c / "configs/weighted/wkoff/log/sweep_J_scalarised.toml"
    assert base.exists() and scal.exists()
    text = base.read_text()
    for line in ("generations = 10", "population_size = 100",
                 "novelty = false", "weight_status = 0.7",
                 "[tlsf.mutation]", "p_assumption = 0.3"):
        assert line in text, line
    assert 'selection_scheme = "weighted"' in scal.read_text()


def test_check_passes_then_catches_an_edit_and_a_stray_file():
    c, d = campaign()
    quiet(A.cmd_write, c, d)
    assert quiet(A.cmd_check, c, False, d)[0] == 0
    base = c / "configs/nsga2-apportion/wkoff/log/sweep_J_base.toml"
    base.write_text(base.read_text().replace("novelty = false",
                                             "novelty = true"))
    rc, out = quiet(A.cmd_check, c, False, d)
    assert rc == 1 and "differs from the declaration" in out, out
    quiet(A.cmd_write, c, d)
    (c / "configs/random/wkoff/log").mkdir(parents=True)
    (c / "configs/random/wkoff/log/sweep_J_x.toml").write_text("")
    rc, out = quiet(A.cmd_check, c, False, d)
    assert rc == 1 and "not declared" in out, out


def test_check_catches_a_moved_default():
    c, d = campaign()
    quiet(A.cmd_write, c, d)
    d.write_text(DEFAULTS.replace("p_assumption = 0.3", "p_assumption = 0.4"))
    assert quiet(A.cmd_check, c, False, d)[0] == 1


def test_write_removes_an_arm_no_longer_declared():
    c, d = campaign()
    quiet(A.cmd_write, c, d)
    (c / "arms.toml").write_text(ARMS.replace(
        '[arms.scalarised]\n"genetic.selection_scheme" = "weighted"\n', ""))
    quiet(A.cmd_write, c, d)
    assert not (c / "configs/weighted").exists()
    assert quiet(A.cmd_check, c, False, d)[0] == 0


def test_declaration_errors():
    cases = {
        '[arms.base]\n"genetic.nonsense" = 1\n': "unknown key",
        '[arms.base]\n"genetic.novelty" = 1\n': "true or false",
        '[arms.base]\n"genetic.generations" = 1.5\n': "integer",
        '[arms.base]\n"runtime.parallel" = 4\n': "runner",
        '[arms.base]\n[arms.base.genetic]\nnovelty = true\n': "quoted",
        '[arms.Base]\n': "lowercase",
        'extra = 1\n[arms.base]\n': "unknown top-level",
        '[arms.base]\n[lists."a.txt"]\nrole = "subject"\n': "exactly role",
        '[arms.base]\n[lists."A.txt"]\nrole = "subject"\nlanguages = ["tlsf"]\n':
            "list name",
        '[arms.base]\n[lists."a.txt"]\nrole = "subject"\nlanguages = []\n':
            "non-empty",
        '[arms.base]\n[lists."a.txt"]\nrole = "subject"\nlanguages = ["x"]\n':
            "no registry entry",
    }
    for body, want in cases.items():
        c, d = campaign('sweep = "J"\n' + body)
        rc, out = quiet(A.main, ["check", str(c), "--defaults", str(d)])
        assert rc == 1 and want in out, (body, out)
    c, d = campaign('sweep = "JJ"\n[arms.base]\n')
    rc, out = quiet(A.main, ["check", str(c), "--defaults", str(d)])
    assert rc == 1 and "capital letter" in out, out


def run_dir(results: Path, name: str, config_text: str,
            manifest: dict | None) -> Path:
    d = results / name
    d.mkdir(parents=True)
    # As run_experiments.derive_config writes it: parallel under [runtime],
    # or a new [runtime] table at the end.
    d.joinpath("config.toml").write_text(
        config_text.rstrip("\n") + "\n\n[runtime]\nparallel = 4\n"
        if "[runtime]" not in config_text
        else config_text.replace("[runtime]\n", "[runtime]\nparallel = 4\n"))
    if manifest is not None:
        d.joinpath("run.json").write_text(json.dumps(manifest))
    return d


def good_manifest(novelty=False, scheme="nsga2-apportion") -> dict:
    return {"commit": "abc", "dirty": False, "stopped_by": "individuals",
            "config": {"genetic": {"generations": 10, "population_size": 100,
                                   "selection_scheme": scheme,
                                   "novelty": novelty},
                       "fitness": {"weight_status": 0.7,
                                   "status_grading": "mrs"},
                       "tlsf": {"mutation": {"p_assumption": None}},
                       "runtime": {"parallel": 4}}}


def configured():
    c, d = campaign()
    quiet(A.cmd_write, c, d)
    texts = {p.stem.split("_", 2)[2]: p.read_text()
             for p in (c / "configs").rglob("*.toml")}
    results = c.parent / "results"
    return c, d, texts, results


def test_verify_accepts_matching_runs_and_null_defaults():
    c, d, texts, results = configured()
    run_dir(results, "a", texts["base"], good_manifest())
    run_dir(results, "b", texts["plus-novelty"], good_manifest(novelty=True))
    run_dir(results, "c", texts["base"], None)  # killed at the cap
    rc, out = quiet(A.cmd_verify, c, [results], d)
    assert rc == 0, out
    assert "base 2" in out and "plus-novelty 1" in out, out
    assert "1 run(s) without run.json" in out, out


def test_verify_reads_the_journal_campaign_with_lists_and_designs():
    # lists/ and designs/ sit beside configs/ and name no arm.
    empty = Path(tempfile.mkdtemp()) / "results"
    empty.mkdir()
    quiet(A.cmd_verify, A.REPO_ROOT / "experiments" / "2026-12-journal",
          [empty])


def test_verify_refuses_each_kind_of_mismatch():
    def bad(texts_key, manifest, want):
        c, d, texts, results = configured()
        run_dir(results, "x", texts[texts_key], manifest)
        rc, out = quiet(A.cmd_verify, c, [results], d)
        assert rc == 1 and want in out, (want, out)

    m = good_manifest()
    m["config"]["genetic"]["novelty"] = True
    bad("base", m, "declared False, ran True")
    m = good_manifest()
    m["stopped_by"] = "generations"
    bad("base", m, "stopped_by 'generations'")
    m = good_manifest()
    m["config"]["genetic"]["extra_key"] = 1
    bad("base", m, "does not state")
    m = good_manifest()
    del m["config"]["fitness"]["status_grading"]
    bad("base", m, "has no fitness.status_grading")
    m = good_manifest()
    m["dirty"] = True
    bad("base", m, "built dirty")
    # A config edited by hand matches no declared arm.
    c, d, texts, results = configured()
    run_dir(results, "x", texts["base"].replace("generations = 10",
                                                "generations = 11"),
            good_manifest())
    rc, out = quiet(A.cmd_verify, c, [results], d)
    assert rc == 1 and "not a declared config" in out, out


def test_verify_refuses_a_null_on_a_changed_key():
    arms = ARMS + '\n[arms.assume]\n"tlsf.mutation.p_assumption" = 0.5\n'
    c, d = campaign(arms)
    quiet(A.cmd_write, c, d)
    text = (c / "configs/nsga2-apportion/wkoff/log/sweep_J_assume.toml"
            ).read_text()
    results = c.parent / "results"
    run_dir(results, "x", text, good_manifest())
    rc, out = quiet(A.cmd_verify, c, [results], d)
    assert rc == 1 and "unread on this path" in out, out


def test_verify_refuses_mixed_commits():
    c, d, texts, results = configured()
    run_dir(results, "a", texts["base"], good_manifest())
    m = good_manifest()
    m["commit"] = "def"
    run_dir(results, "b", texts["base"], m)
    rc, out = quiet(A.cmd_verify, c, [results], d)
    assert rc == 1 and "more than one commit" in out, out


OLD, NEW = "a" * 40, "b" * 40
TLSF_RUN = "sweep_J_{}_nsga2-apportion_wkoff_log_{}_seed00"


def accepted_campaign(tables: str):
    c, d = campaign(ARMS + tables)
    quiet(A.cmd_write, c, d)
    texts = {p.stem.split("_", 2)[2]: p.read_text()
             for p in (c / "configs").rglob("*.toml")}
    return c, d, texts, c.parent / "results"


def at(commit: str, **kw) -> dict:
    return {**good_manifest(**kw), "commit": commit}


def test_verify_accepts_the_declared_commits_only():
    tables = (f'[accepted_commits."{OLD}"]\nreason = "before the fix"\n'
              f'arms = ["base"]\n'
              f'[accepted_commits."{NEW}"]\nreason = "the fix"\n')
    c, d, texts, results = accepted_campaign(tables)
    run_dir(results, "a", texts["base"], at(OLD))
    run_dir(results, "b", texts["plus-novelty"], at(NEW, novelty=True))
    rc, out = quiet(A.cmd_verify, c, [results], d)
    assert rc == 0, out
    # A run the fix made stale, kept by a resume that ignores the commit.
    run_dir(results, "c", texts["plus-novelty"], at(OLD, novelty=True))
    rc, out = quiet(A.cmd_verify, c, [results], d)
    assert rc == 1 and "not accepted for arm plus-novelty" in out, out
    # An undeclared commit is refused even when every run shares it.
    c, d, texts, results = accepted_campaign(tables)
    run_dir(results, "a", texts["base"], at("c" * 40))
    rc, out = quiet(A.cmd_verify, c, [results], d)
    assert rc == 1 and "is not an accepted commit" in out, out


def test_verify_accepts_the_checkouts_own_commit():
    tables = (f'[accepted_commits."{OLD}"]\nreason = "before the fix"\n'
              f'arms = ["base"]\n')
    c, d, texts, results = accepted_campaign(tables)
    run_dir(results, "a", texts["base"], at(OLD))
    run_dir(results, "b", texts["plus-novelty"], at(NEW, novelty=True))
    rc, out = quiet(A.cmd_verify, c, [results], d, own_commit=NEW)
    assert rc == 0, out
    rc, out = quiet(A.cmd_verify, c, [results], d, own_commit="c" * 40)
    assert rc == 1 and f"commit {NEW} is not an accepted commit" in out, out
    # A table that names the own commit keeps its limits.
    c, d, texts, results = accepted_campaign(
        tables + f'[accepted_commits."{NEW}"]\nreason = "x"\n'
                 f'arms = ["base"]\n')
    run_dir(results, "b", texts["plus-novelty"], at(NEW, novelty=True))
    rc, out = quiet(A.cmd_verify, c, [results], d, own_commit=NEW)
    assert rc == 1 and "not accepted for arm plus-novelty" in out, out


def test_verify_limits_an_accepted_commit_by_language():
    import run_experiments as rx
    c, d, texts, results = accepted_campaign(
        f'[accepted_commits."{OLD}"]\nreason = "x"\nlanguages = ["tlsf"]\n')
    tlsf, = rx.registry_role("subject", ("tlsf",))[:1]
    psp, = rx.registry_role("subject", ("psp",))[:1]
    run_dir(results, TLSF_RUN.format("base", tlsf), texts["base"], at(OLD))
    rc, out = quiet(A.cmd_verify, c, [results], d)
    assert rc == 0, out
    run_dir(results, TLSF_RUN.format("base", psp), texts["base"], at(OLD))
    rc, out = quiet(A.cmd_verify, c, [results], d)
    assert rc == 1 and "not accepted for psp" in out, out


def test_accepted_commit_declaration_errors():
    for body, want in {
        '[accepted_commits."abc"]\nreason = "x"\n': "full 40-digit",
        f'[accepted_commits."{OLD}"]\n': "state the reason",
        f'[accepted_commits."{OLD}"]\nreason = "x"\nwhy = 1\n': "takes reason",
        f'[accepted_commits."{OLD}"]\nreason = "x"\narms = ["no"]\n':
            "unknown arms",
        f'[accepted_commits."{OLD}"]\nreason = "x"\nlanguages = []\n':
            "non-empty",
    }.items():
        c, d = campaign(ARMS + body)
        rc, out = quiet(A.main, ["check", str(c), "--defaults", str(d)])
        assert rc == 1 and want in out, (body, out)


def test_verify_caps_the_share_of_failed_runs():
    c, d, texts, results = configured()
    for k, outcome in enumerate(["exited"] * 8 + ["timeout", "crash"]):
        run = run_dir(results, f"r{k}", texts["base"],
                      None if outcome == "crash" else good_manifest())
        (run / "harness.json").write_text(json.dumps({"outcome": outcome}))
    # Without the option a crash is listed and passes.
    rc, out = quiet(A.cmd_verify, c, [results], d)
    assert rc == 0 and "1 of 10 ended run(s) crashed" in out, out
    assert quiet(A.cmd_verify, c, [results], d, 0.1)[0] == 0
    rc, out = quiet(A.cmd_verify, c, [results], d, 0.05)
    assert rc == 1 and "over the share 0.05" in out, out


def test_lists_follow_the_registry():
    import run_experiments as rx
    c, d = campaign(ARMS + '[lists."tlsf-subjects.txt"]\nrole = "subject"\n'
                    'languages = ["tlsf"]\n')
    rc, out = quiet(A.main, ["write", str(c), "--defaults", str(d)])
    assert rc == 0, out
    lines = (c / "lists" / "tlsf-subjects.txt").read_text().splitlines()
    want = rx.registry_role("subject", ("tlsf",))
    assert len(lines) == len(want) and all(
        (A.REPO_ROOT / line).resolve() ==
        Path(rx.SPECS[n]["input"]).resolve()
        for line, n in zip(lines, want)), lines[:3]
    # A list edited by hand, or left behind by a registry change, fails.
    (c / "lists" / "tlsf-subjects.txt").write_text("examples/x/spec.tlsf\n")
    rc, out = quiet(A.main, ["check", str(c), "--defaults", str(d)])
    assert rc == 1 and "differs" in out, out
    (c / "lists" / "stray.txt").write_text("")
    rc, out = quiet(A.main, ["check", str(c), "--defaults", str(d)])
    assert "not declared: lists/stray.txt" in out, out


def test_committed_journal_configs_are_current():
    repo = Path(__file__).resolve().parent.parent
    journal = repo / "experiments" / "2026-12-journal"
    if not journal.exists():
        return
    rc, out = quiet(A.cmd_check, journal, False)
    assert rc == 0, out


def test_journal_scalarised_uses_the_papers_weights():
    repo = Path(__file__).resolve().parent.parent
    path = (repo / "experiments/2026-12-journal/configs/weighted/wkoff/log/"
            "sweep_J_scalarised.toml")
    if not path.exists():
        return
    text = path.read_text()
    for line in ("weight_syntactic = 0.1", "weight_semantic = 0.2",
                 "weight_status = 0.7"):
        assert line in text, line


def test_final_reads_the_measures_of_the_named_campaign():
    c, d = campaign()
    quiet(A.cmd_write, c, d)
    pilot = c.parent / "2026-12-test-pilot"
    seen = []
    saved = A.measure_problems, A.registry_problems
    A.measure_problems = lambda where: seen.append(where) or []
    A.registry_problems = lambda: []
    try:
        assert quiet(A.main, ["check", str(c), "--defaults", str(d),
                              "--final"])[0] == 0
        assert quiet(A.main, ["check", str(c), "--defaults", str(d),
                              "--final", "--campaign", str(pilot)])[0] == 0
    finally:
        A.measure_problems, A.registry_problems = saved
    assert seen == [c, pilot], seen


def test_design_contrasts_follow_the_profile():
    every = ["base", "plus-novelty", "plus-remove", "full", "ladder",
             "scalarised", "random"]
    names = [c[0] for c in A.design_contrasts(every, set(A.RQ3_CELLS))]
    assert names[:3] == ["rq2-ladder", "rq2-scalarised", "rq2-random"], names
    assert "novelty-plus-remove-preclimb" in names and "climb-full" in names
    assert len(names) == 15, names
    pair = [c[0] for c in A.design_contrasts(["base", "full"],
                                             {"base", "full"})]
    assert pair == ["full-base", "full-base-preclimb", "climb-base",
                    "climb-full"], pair
    # An arm that does not climb has no -preclimb reading to compare.
    assert [c[0] for c in A.design_contrasts(["base", "full"], {"full"})
            ] == ["full-base", "climb-full"]
    assert A.design_contrasts(["base", "ladder"], set()) == []


def test_committed_journal_designs_load():
    import pooled_design as P
    repo = Path(__file__).resolve().parent.parent
    designs = repo / "experiments" / "2026-12-journal" / "designs"
    if not designs.exists():
        return
    for path in sorted(designs.glob("*.toml")):
        design = P.load_design(str(path))
        subjects = (designs / f"{path.stem}-subjects.txt").read_text().split()
        assert subjects, path
        text = path.read_text()
        assert "-preclimb" in text, path
        if path.stem in ("pooled-subject", "pooled-seeded",
                         "pooled-pilot-subject", "pooled-pilot-seeded"):
            assert 'members = "aurus"' in text, path
        assert design, path


if __name__ == "__main__":
    tests = [v for k, v in sorted(globals().items()) if k.startswith("test_")]
    failures = 0
    for t in tests:
        try:
            t()
        except Exception as exc:  # noqa: BLE001
            failures += 1
            print(f"FAIL: {t.__name__}: {exc!r}")
    print(f"{len(tests)} tests, {failures} failure(s)")
    sys.exit(1 if failures else 0)
