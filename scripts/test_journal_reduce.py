#!/usr/bin/env python3
"""Check journal_reduce.py and journal_tables.py on the fixture and on
synthetic data.

usage: python3 scripts/test_journal_reduce.py

Runs both scripts on fixtures/journal/ (README.txt there says what is real
and what is synthetic) and on a synthetic runs.csv whose contrasts have known
answers, writing only into a temporary directory. Exits 1 on the first
failed check.
"""
import contextlib
import csv
import io
import json
import os
import re
import shutil
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import journal_reduce as red  # noqa: E402
import journal_tables as tables  # noqa: E402

FIXTURE = HERE / "fixtures" / "journal"
TREE = "results-journal-pilot"
CHECKS = 0


def ok(cond, what):
    global CHECKS
    CHECKS += 1
    if not cond:
        sys.exit(f"FAIL: {what}")


def close(a, b, tol=1e-6):
    return a is not None and b is not None and abs(float(a) - float(b)) < tol


def read(path):
    with open(path, newline="") as handle:
        return list(csv.DictReader(handle))


def quiet(fn, *args):
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        rc = fn(*args)
    return rc, out.getvalue()


def test_statistics():
    # Ten positive differences: every sign-flip subset but the two extremes
    # is less extreme, so p = 2 / 2^10.
    est, lo, hi, p, note = tables.shift(list(range(1, 11)))
    ok(close(est, 5.5) and close(p, 2 / 1024) and lo > 0 and hi <= 10,
       f"shift of 1..10: {est, lo, hi, p}")
    # Fewer than 6 non-zero differences admit no 95% interval.
    est, lo, hi, p, note = tables.shift([1, 2, 3, 0, 0])
    ok(close(est, 2) and lo is None and note == "n<6", "shift below n = 6")
    ok(tables.shift([0, 0, 0])[:4] == (0.0, 0.0, 0.0, 1.0), "all-zero shift")
    adj = tables.holm({"a": 0.01, "b": 0.04, "c": 0.03})
    ok(close(adj["a"], 0.03) and close(adj["c"], 0.06)
       and close(adj["b"], 0.06), f"holm {adj}")
    ok(tables.cluster_signs([1, 1, -2, 0, 0.5, -0.5],
                            list("AABCDD")) == (1, 1, 2), "cluster signs")
    ok(close(red.hypervolume([(0.5, 0.5)]), 0.25), "hv of one point")
    ok(close(red.hypervolume([(1, 0.2), (0.5, 0.6)]), 0.4), "hv of two")
    ok(red.hypervolume([]) == 0, "hv of none")


def synthetic_runs(path):
    """8 TLSF subjects over 2 seeds with known effects.

    RQ2: ladder finds a repair where base never does, and takes twice its
    climb-free wall time; scalarised and random equal base. RQ3: output
    size is 10 + (3 + s/10) novelty + 2 removal + 1 climb on subject s,
    so the novelty effect is 3.0..3.7 (HL 3.35), removal 2 and climb 1,
    every interaction 0. On the seeded corpus ladder's found-rate gain is
    +1 in cluster A, -1 in B and 0 in C.
    """
    rows = []
    clusters = "AAAABBCC"
    for corpus in ("subject", "seeded"):
        for s in range(8):
            for seed in (0, 1):
                for arm in red.ARMS:
                    nov = arm in ("plus-novelty", "full")
                    rem = arm in ("plus-remove", "full")
                    climb = arm not in red.NO_CLIMB
                    size = 10 + (3 + s / 10) * nov + 2 * rem
                    wall = 100.0 + s + seed
                    found = 0
                    if arm == "ladder":
                        wall *= 2
                        if corpus == "subject" or clusters[s] == "A":
                            found = 1
                    if corpus == "seeded" and clusters[s] == "B" and \
                            arm == "base":
                        found = 1
                    rows.append({
                        "language": "tlsf", "corpus": corpus,
                        "origin": "native", "spec": f"{corpus}-s{s}",
                        "id": f"s{s}", "cluster": clusters[s], "arm": arm,
                        "seed": seed, "status": "done", "climb": int(climb),
                        "found_10s": found, "found_100s": found,
                        "found_end": found,
                        "n_out": size + 1 if climb else size,
                        "n_out_noclimb": size,
                        "wall_s": wall + 5 if climb else wall,
                        "wall_noclimb_s": wall,
                        "hv": 0.5, "hv_noclimb": 0.5,
                        "recovered": 1, "recovered_noclimb": 1,
                        "end_reason": "" if found else "budget",
                        "front_realizable": 10, "front_gutted": 3})
    # A crashed run counts in no cell.
    rows.append({**rows[0], "seed": 9, "status": "crash", "found_end": 1})
    red.write_csv(path, red.FIELDS, rows)


def test_synthetic(tmp):
    src = tmp / "synthetic"
    src.mkdir()
    synthetic_runs(src / "runs.csv")
    out = tmp / "synthetic-out"
    rc, _ = quiet(tables.main, ["--in", str(src), "--out", str(out),
                                "--stratum", "all"])
    ok(rc == 0, "tables.py on synthetic data")
    rq2 = {(r["corpus"], r["contrast"], r["measure"]): r
           for r in read(out / "journal-rq2.csv")}
    r = rq2["subject", "ladder", "found_end"]
    ok(r["n"] == "8" and close(r["est"], 1) and close(r["p"], 2 / 256)
       and close(r["holm"], 3 * 2 / 256), f"RQ2 ladder found {r}")
    r = rq2["subject", "scalarised", "found_end"]
    ok(close(r["est"], 0) and close(r["holm"], 1), f"RQ2 scalarised {r}")
    r = rq2["subject", "ladder", "wall"]
    ok(close(r["est"], 2) and r["ratio"] == "1", f"RQ2 wall ratio {r}")
    r = rq2["seeded", "ladder", "found_end"]
    ok((r["clusters_up"], r["clusters_down"], r["clusters_zero"])
       == ("1", "1", "1"), f"RQ2 seeded clusters {r}")
    ok(("seeded", "ladder", "recovery") in rq2
       and ("subject", "ladder", "recovery") not in rq2,
       "recovery on seeded corpora only")
    rq3 = {(r["corpus"], r["contrast"], r["measure"]): r
           for r in read(out / "journal-rq3.csv")}
    r = rq3["subject", "novelty", "size"]
    ok(close(r["est"], 3.35) and close(r["p"], 2 / 256), f"RQ3 nov {r}")
    ok(close(rq3["subject", "removal", "size"]["est"], 2), "RQ3 removal")
    ok(close(rq3["subject", "climb", "size"]["est"], 1), "RQ3 climb")
    r = rq3["subject", "novelty", "wall"]
    ok(close(r["est"], 1), f"RQ3 novelty wall ratio {r}")
    for effect in ("noveltyxremoval", "noveltyxremovalxclimb"):
        r = rq3["subject", effect, "size"]
        ok(close(r["est"], 0) and r["p"] == "", f"interaction {effect}")
    ok(("subject", "ladder", "hv") in rq2
       and ("subject", "novelty", "hv") not in rq3, "hv in RQ2 only")
    cells = read(out / "journal-rq3-cells.csv")
    full = [c for c in cells if c["corpus"] == "subject" and c["measure"]
            == "size" and c["arm"] == "full" and c["reading"] == "climb"]
    ok(len(cells) and close(full[0]["mean"], 10 + 3.35 + 2 + 1),
       f"RQ3 cell mean {full}")
    tex = (out / "numbers-journal.tex").read_text()
    ok("\\newcommand{\\JnlTwoTlsfSubjLadderFoundEndHL}{$+1.000$ "
       "[$+1.000$, $+1.000$]}" in tex, "RQ2 macro")
    ok("\\newcommand{\\JnlThreeTlsfSubjWeakerCopies}{30.0}" in tex,
       "weaker-copies macro")
    ok("\\newcommand{\\JnlTwoTlsfSeedLadderFoundEndUp}{1}" in tex,
       "cluster macro")
    names = [line.split("}")[0] for line in tex.splitlines()]
    ok(len(names) == len(set(names)), "no synthetic macro is defined twice")


def test_stratum(tmp):
    """The seeded contrasts leave out the controls, here cluster A."""
    src, peredur = tmp / "stratum", tmp / "stratum-peredur"
    src.mkdir()
    synthetic_runs(src / "runs.csv")
    curves = []
    for s in range(8):
        d = peredur / "examples" / f"m{s}"
        d.mkdir(parents=True)
        (d / "seed.json").write_text(json.dumps(
            {"stratum": "trivial" if s < 4 else "headline"}))
        curves.append({"corpus": "seeded", "spec": f"seeded-s{s}",
                       "input": f"examples/m{s}/spec.tlsf"})
    red.write_csv(src / "curves.csv", list(curves[0]), curves)
    call = ["--in", str(src), "--out", str(src / "out"),
            "--peredur", str(peredur)]
    rc, _ = quiet(tables.main, call + ["--recovery", str(src / "curves.csv")])
    ok(rc == 0, "tables.py with strata")
    rq2 = {(r["corpus"], r["contrast"], r["measure"]): r
           for r in read(src / "out" / "journal-rq2.csv")}
    r = rq2["seeded", "ladder", "found_end"]
    ok(r["n"] == "4" and (r["clusters_up"], r["clusters_down"],
                          r["clusters_zero"]) == ("0", "1", "1"),
       f"the controls' cluster A is left out: {r}")
    ok(rq2["subject", "ladder", "found_end"]["n"] == "8",
       "subjects have no stratum")
    try:
        quiet(tables.main, call)
        ok(False, "a mutant of unknown stratum stops the script")
    except SystemExit as e:
        ok("no stratum for 8" in str(e), f"unknown strata: {e}")


def test_fixture(tmp):
    # The fixture tree serves as the subject corpus and, for recovery, as
    # the seeded one.
    work = tmp / "fixture"
    work.mkdir()
    for corpus in ("subject", "seeded"):
        (work / f"results-journal-{corpus}").symlink_to(FIXTURE / TREE)
        shutil.copy(FIXTURE / f"{TREE}.csv",
                    work / f"results-journal-{corpus}.csv")
    base = ["--registry", str(FIXTURE / "registry"),
            "--closeness", str(FIXTURE / "closeness.csv"),
            "--curves", str(FIXTURE / "recovery-curves.csv"),
            "--pooled", f"subject={FIXTURE / 'pooled'}",
            "--design", str(FIXTURE / "design.toml")]
    trees = [str(work / "results-journal-subject"),
             str(work / "results-journal-seeded")]
    out = tmp / "reduced"
    rc, _ = quiet(red.main, trees + base + ["--out", str(out)])
    ok(rc == 0, "reduce.py on the fixture")
    runs = read(out / "runs.csv")
    ok(len(runs) == 50, f"{len(runs)} runs, not 2 x 25")
    ok(list(runs[0]) == red.FIELDS, "runs.csv columns")
    by = {(r["corpus"], r["arm"], r["spec"], r["seed"]): r for r in runs}
    tl = by["subject", "full", "simple-arbiter-aurus", "0"]
    ok(tl["language"] == "tlsf" and tl["cluster"] == "simple_arbiter_unreal"
       and tl["id"] == "simple-arbiter-unreal1-pb-2-12-pe"
       and tl["origin"] == "native", f"registry match {tl}")
    ok(tl["n_out"] == "8" and tl["n_out_noclimb"] == "8"
       and tl["n_gated"] == "8" and tl["n_gated_climb"] == "10",
       "output sizes of the climbed TLSF run")
    # wall_s - climb.wall_s - finish_wait_post_climb_s, from its run.json.
    ok(close(tl["wall_noclimb_s"], 0.361167578 - 0.009006915 - 0.037851325),
       f"climb-free wall {tl['wall_noclimb_s']}")
    ok(close(tl["hv"], 0.45) and close(tl["hv_noclimb"], 0.33)
       and close(tl["syn_median"], 0.25) and close(tl["sem_median"], 0.2),
       f"closeness of the climbed TLSF run {tl}")
    errored = by["subject", "base", "simple-arbiter-aurus", "0"]
    ok(errored["hv"] == "" and errored["n_scored"] == "0",
       "hv stays empty while a repair is unscored")
    ok(by["subject", "full", "fsm", "0"]["hv"] == "", "no closeness input")
    cap = by["subject", "base", "fsm", "1"]
    ok(cap["status"] == "cap" and cap["found_10s"] == "1"
       and cap["found_end"] == "1" and cap["n_out"] == "2"
       and cap["n_out_noclimb"] == "2" and close(cap["wall_s"], 7200.41)
       and cap["end_reason"] == "", f"killed run {cap}")
    tool = by["subject", "base", "fsm", "2"]
    ok(tool["status"] == "tooling-error" and tool["n_dropped"] == "60"
       and tool["end_reason"] == "tooling-error", f"tooling error {tool}")
    ok(by["subject", "base", "fsm", "3"]["end_reason"] == "crash", "crash")
    # The tree serves both corpora, so its psp-arbiter split counts twice.
    ok(by["subject", "base", "fsm", "3"]["host"] == "av3"
       and by["subject", "base", "fsm", "0"]["host"] == "",
       "host from harness.json, empty without it")
    sp = by["subject", "base", "st-ColorSortLTLUnrealizable1_790_ColorSort_"
            "unrealizable", "0"]
    ok(sp["language"] == "spectra" and sp["end_reason"] == "budget"
       and sp["input_screen"] == "not-well-separated", f"spectra {sp}")
    lad = by["subject", "ladder", "psp-arbiter", "0"]
    ok(lad["climb"] == "0" and lad["n_out"] == lad["n_out_noclimb"] == "9"
       and lad["wall_s"] == lad["wall_noclimb_s"], "climb-free arm")
    rec = {a: by["seeded", a, "fsm", "0"] for a in
           ("base", "full", "plus-novelty", "ladder")}
    ok((rec["base"]["recovered"], rec["base"]["recovered_noclimb"]) ==
       ("1", "1") and (rec["full"]["recovered"],
                       rec["full"]["recovered_noclimb"]) == ("1", "0")
       and rec["plus-novelty"]["recovered"] == "0"
       and rec["ladder"]["recovered"] == "", f"recovery {rec}")
    ok(by["subject", "base", "fsm", "0"]["recovered"] == "",
       "no recovery outside the seeded corpora")
    strength = {(r["arm"], r["reading"]): r for r in
                read(out / "strength.csv")}
    # strength/accepted-share.csv as pooled_reduce.py --strength writes it:
    # the design's arm names, and an empty share for an empty frontier.
    ok(set(strength) == {("base", "climb"), ("base", "noclimb"),
                         ("ladder", "noclimb"), ("random", "noclimb")}
       and strength["random", "noclimb"]["accepted_share"] == ""
       and strength["ladder", "noclimb"]["words"] == "32768",
       f"strength {strength}")
    div = read(out / "diversity.csv")
    ok(len(div) == 2 and div[0]["a"] == "ladder" and div[0]["b"] == "base"
       and div[0]["b_reading"] == "noclimb", f"diversity {div}")

    rc, text = quiet(red.main, trees + base + ["--check-inputs"])
    ok(rc == 1, "check mode exits 1 with inputs missing")
    for want in ("MISSING  closeness sidecars (FRETish, PSP)",
                 "OK       climb-free wall time",
                 "PARTIAL  strength", "MISSING  AuRUS validity",
                 "PARTIAL  recovery",
                 "2 (subject, seed) pair(s) ran on more than one host"):
        ok(want in text, f"check mode reports {want!r}:\n{text}")

    gen = tmp / "generated"
    rc, _ = quiet(tables.main, ["--in", str(out), "--out", str(gen),
                                "--stratum", "all"])
    ok(rc == 0, "tables.py on the fixture")
    rq2 = read(gen / "journal-rq2.csv")
    langs = {(r["language"], r["corpus"]) for r in rq2}
    ok(langs == {(lang, c) for lang in ("tlsf", "fretish", "psp")
                 for c in ("subject", "seeded")}, f"RQ2 groups {langs}")
    r = [r for r in rq2 if r["language"] == "tlsf" and r["corpus"] ==
         "subject" and r["contrast"] == "ladder" and r["measure"] == "size"]
    ok(r and r[0]["n"] == "1" and close(r[0]["est"], 7 - 8)
       and r[0]["note"] == "n<6", f"RQ2 TLSF ladder size {r}")
    pooled = {r["measure"]: r for r in rq2 if r["language"] == "tlsf"
              and r["corpus"] == "subject" and r["contrast"] == "ladder"}
    # Ladder's accepted share less base's without the climb; the net
    # containment (0.8 - 0.7) - (0.6 - 0.65) at K = 3, ladder as a.
    ok(close(pooled["strength"]["est"], 0.30 - 0.45)
       and close(pooled["diversity"]["est"], 0.15), f"pooled {pooled}")
    tex = (gen / "numbers-journal.tex").read_text()
    names = [line.split("}")[0][len("\\newcommand{\\"):]
             for line in tex.splitlines() if not line.startswith("%")]
    ok(all(n.startswith("Jnl") and n.isalpha() for n in names),
       "macro names are letters only")
    ok(len(names) == len(set(names)), "no macro is defined twice")


def test_structured_sidecars(tmp):
    """FRETish and PSP runs write .slots.tsv sidecars too, and check mode
    counts them as it counts TLSF's."""
    tree = tmp / "sidecars" / "results-journal-subject"
    run = tree / "sweep_J_base_nsga2-apportion_wkoff_log_fsm_seed00"
    shutil.copytree(FIXTURE / TREE / run.name, run)
    reg = ["--registry", str(FIXTURE / "registry")]
    rc, text = quiet(red.main, [str(tree), "--check-inputs"] + reg)
    ok(re.search(r"^MISSING  closeness sidecars \(FRETish, PSP\) +0/1", text,
                 re.M),
       f"a FRETish run without sidecars:\n{text}")
    (run / "original.slots.tsv").write_text(
        "section\tindex\tremoved\tformula\nGUARANTEE\t0\t0\tG iap_a\n")
    for name in red.read_listing(run / "accumulated" / "maximal.tsv"):
        (run / "accumulated" / (red.stem(name) + ".slots.tsv")).write_text(
            (run / "original.slots.tsv").read_text())
    rc, text = quiet(red.main, [str(tree), "--check-inputs"] + reg)
    ok(re.search(r"^OK       closeness sidecars \(FRETish, PSP\) +1/1", text,
                 re.M),
       f"a FRETish run with sidecars:\n{text}")


def test_design_contrasts(tmp):
    design = tmp / "design.toml"
    design.write_text(
        '[[groups]]\nresults = "r"\nrun_dir = "d"\nseeds = "0"\n'
        'subjects = ["s"]\ncontrasts = [\n'
        '  { name = "climb-base", a = "nsga2-apportion/base", '
        'b = "nsga2-apportion/base-preclimb" },\n'
        '  { name = "aurus", a = "aurus", b = "nsga2-apportion/full" },\n]\n')
    got = red.design_contrasts(design)
    ok(got == {"climb-base": ("base", "base-preclimb"),
               "aurus": ("aurus", "full")},
       f"a design's contrasts read as levels, the arm aurus whole: {got}")
    other = tmp / "other.toml"
    other.write_text(design.read_text().replace('"climb-base"', '"full-base"')
                     .replace("base-preclimb", "base"))
    got = red.design_contrasts([design, other])
    ok(set(got) == {"climb-base", "aurus", "full-base"},
       f"several designs' contrasts merge: {got}")


def test_gathered_harness(tmp):
    # A cross phase gathers another host's tree and the harness CSV beside it
    # to <collected>/<host>/experiments/, so the copy's CSV is found as the
    # local tree's is, and its runs get their harness rows.
    local = tmp / "gh" / "experiments" / "results-journal-subject"
    copy = (tmp / "gh" / "experiments" / "journal-gathered" / "av3"
            / "experiments" / "results-journal-subject")
    for tree in (local, copy):
        tree.mkdir(parents=True)
        tree.with_name(tree.name + ".csv").write_text(
            "level_name,selection,spec,seed\n")
    got = red.harness_csvs([local, copy], None)
    ok(got == [local.with_name("results-journal-subject.csv"),
               copy.with_name("results-journal-subject.csv")],
       f"a gathered tree's harness CSV is read beside it: {got}")


def test_harness_corpus_key(tmp):
    # Two corpora may hold a subject of the same id. Each harness row keeps
    # the corpus of the CSV it came from, so neither overwrites the other.
    rows = []
    for corpus, wall in (("spectra", "11"), ("spectra-seeded", "22")):
        csv_path = tmp / "hk" / f"results-journal-{corpus}.csv"
        csv_path.parent.mkdir(exist_ok=True)
        csv_path.write_text("level_name,selection,spec,seed,wall_time_s\n"
                            f"full,nsga2-apportion,dup,1,{wall}\n")
        rows.append(csv_path)
    got = red.read_harness(rows)
    walls = {k[0]: r["wall_time_s"] for k, r in got.items()}
    ok(walls == {"spectra": "11", "spectra-seeded": "22"},
       f"harness rows of a shared id stay apart by corpus: {walls}")
    ok(("spectra", "full", "nsga2-apportion", "dup", 1) in got,
       f"a harness key starts with the corpus: {sorted(got)}")


def test_absolute_input(tmp):
    # run.json records its input absolute, under the root of the host that
    # ran it; the registry keys paths relative to the PEREDUR root.
    reg = red.Registry(FIXTURE / "registry", tmp)
    rel = "examples/syntcomp-unreal-fret/alllights-06e9cad4/spec.json"
    row, path = reg.lookup("scf-alllights-06e9cad4", str(tmp / rel))
    ok(row is not None and row["id"] == "alllights-06e9cad4" and path == rel,
       f"an input under this root matches by path: {path}")
    row, path = reg.lookup("scf-alllights-06e9cad4",
                           "/elsewhere/counter/" + rel)
    ok(row is not None and path == rel,
       f"a gathered run's input under another root matches too: {path}")


def test_pilot_corpus_names():
    # The pilot's trees name the journal's corpora, so its runs fill the
    # same table cells.
    ok(red.corpus_of("x/results-journal-pilot-seeded") == "seeded", "pilot corpus")
    ok(red.corpus_of("results-journal-spectra-seeded") == "spectra-seeded",
       "journal corpus")


def test_killed_manifest(tmp):
    """A run killed at the cap that wrote its stats-only run.json reduces as
    the fixture's capped run without one does."""
    work = tmp / "killed"
    work.mkdir()
    tree = work / "results-journal-subject"
    shutil.copytree(FIXTURE / TREE, tree)
    shutil.copy(FIXTURE / f"{TREE}.csv", work / "results-journal-subject.csv")
    capped = tree / "sweep_J_base_nsga2-apportion_wkoff_log_fsm_seed01"
    (capped / "run.json").write_text(json.dumps({
        "schema_version": 97, "stopped_by": "killed", "wall_s": 7190.2,
        "generations_run": 3, "n_repairs": None, "final_front": None,
        "n_accumulated_repairs": None, "finish_wall_s": None,
        "input": "examples/fsm/fsm.json", "config": {}}))
    out = tmp / "killed-reduced"
    rc, _ = quiet(red.main, [str(tree), "--registry",
                             str(FIXTURE / "registry"), "--out", str(out)])
    ok(rc == 0, "reduce.py with a killed run.json")
    by = {(r["arm"], r["spec"], r["seed"]): r
          for r in read(out / "runs.csv")}
    cap = by["base", "fsm", "1"]
    ok(cap["status"] == "cap" and cap["found_end"] == "1"
       and cap["n_out"] == "2" and close(cap["wall_s"], 7200.41)
       and cap["stopped_by"] == "" and cap["end_reason"] == "",
       f"a killed run.json reads as none {cap}")
    # Killed in its search, with no pre-climb listing: its climb-free
    # reading is the run itself.
    ok(cap["n_out_noclimb"] == "2" and close(cap["wall_noclimb_s"], 7200.41)
       and cap["n_gated"] == "2", f"a run killed in its search {cap}")


def test_killed_in_climb(tmp):
    """A run killed in its output climb reads its climb-free output from its
    pre-climb listing, and its climb-free wall time from when it wrote it."""
    work = tmp / "killed-climb"
    work.mkdir()
    tree = work / "results-journal-subject"
    shutil.copytree(FIXTURE / TREE, tree)
    shutil.copy(FIXTURE / f"{TREE}.csv", work / "results-journal-subject.csv")
    capped = tree / "sweep_J_base_nsga2-apportion_wkoff_log_fsm_seed01"
    acc = capped / "accumulated"
    # The climb accumulated one repair, which replaced gen01's in maximal.
    shutil.copy(acc / "gen01_0000.json", acc / "gen09_0002.json")
    with open(acc / "index.tsv", "a") as handle:
        handle.write("gen09_0002.json\t9\t4000.000000\n")
    (acc / "maximal.tsv").write_text("file\ngen07_0001.json\ngen09_0002.json\n")
    (acc / "maximal-preclimb.tsv").write_text(
        "file\ngen01_0000.json\ngen07_0001.json\n")
    # Started at 2026-01-01T00:00:00Z, the search ended at 2500 s.
    start = 1767225600.0
    os.utime(acc / "maximal-preclimb.tsv", (start + 2500, start + 2500))
    (capped / "run.json").write_text(json.dumps({
        "schema_version": 98, "stopped_by": "killed", "wall_s": 7190.0,
        "finished_utc": "2026-01-01T01:59:50Z", "generations_run": 8,
        "n_repairs": None, "final_front": None,
        "input": "examples/fsm/fsm.json", "config": {}}))
    out = tmp / "killed-climb-reduced"
    rc, _ = quiet(red.main, [str(tree), "--registry",
                             str(FIXTURE / "registry"), "--out", str(out)])
    ok(rc == 0, "reduce.py with a run killed in its climb")
    by = {(r["arm"], r["spec"], r["seed"]): r
          for r in read(out / "runs.csv")}
    cap = by["base", "fsm", "1"]
    ok(cap["status"] == "cap" and cap["found_end"] == "1"
       and cap["n_out"] == "2" and close(cap["wall_s"], 7200.41),
       f"the climbed reading counts what the accumulator held {cap}")
    ok(cap["n_out_noclimb"] == "2" and close(cap["wall_noclimb_s"], 2500.0)
       and cap["n_gated"] == "2" and cap["n_gated_climb"] == "3",
       f"the climb-free reading ends with the search {cap}")
    # A copy that lost the listing's time cannot say when the search ended.
    os.utime(acc / "maximal-preclimb.tsv", (start + 9000, start + 9000))
    out = tmp / "killed-climb-late"
    rc, _ = quiet(red.main, [str(tree), "--registry",
                             str(FIXTURE / "registry"), "--out", str(out)])
    cap = {(r["arm"], r["spec"], r["seed"]): r
           for r in read(out / "runs.csv")}["base", "fsm", "1"]
    ok(rc == 0 and cap["wall_noclimb_s"] == "",
       f"a listing written after the kill reads as unknown {cap}")


def main():
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        test_statistics()
        test_synthetic(tmp)
        test_stratum(tmp)
        test_fixture(tmp)
        test_killed_manifest(tmp)
        test_killed_in_climb(tmp)
        test_structured_sidecars(tmp)
        test_design_contrasts(tmp)
        test_gathered_harness(tmp)
        test_harness_corpus_key(tmp)
        test_absolute_input(tmp)
        test_pilot_corpus_names()
    print(f"ok: {CHECKS} checks")


if __name__ == "__main__":
    main()
