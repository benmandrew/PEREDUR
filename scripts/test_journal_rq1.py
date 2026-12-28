#!/usr/bin/env python3
"""Tests for journal_rq1.py on the journal fixture and small synthetic trees.

usage: python3 scripts/test_journal_rq1.py
"""
import csv
import json
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import journal_reduce as red  # noqa: E402
import journal_rq1 as rq  # noqa: E402

FIXTURE = HERE / "fixtures" / "journal"
CHECKS = 0


def check(cond, what):
    global CHECKS
    CHECKS += 1
    if not cond:
        raise SystemExit(f"FAIL: {what}")


def rows(path):
    with open(path, newline="") as handle:
        return list(csv.DictReader(handle))


def by(rs, *keys):
    return {tuple(r[k] for k in keys) if len(keys) > 1 else r[keys[0]]: r
            for r in rs}


def test_instant():
    check(abs(rq.instant_s("1970-01-01T00:00:01.5Z") - 1.5) < 1e-9,
          "instant_s reads a java Instant")
    check(rq.examples_relative("/srv/peredur/examples/a/aurus.tlsf")
          == "examples/a/spec.tlsf", "aurus.tlsf maps to spec.tlsf")
    check(rq.examples_relative("/tmp/x.tlsf") is None, "no examples/")


def test_aurus_runs_clock_aurus(out):
    code = rq.main(["aurus-runs", "--corpus", "subject", "--clock", "aurus",
                    "--registry", str(FIXTURE / "registry"), "--out",
                    str(out), str(FIXTURE / "aurus" / "aurus_results.csv")])
    check(code == 0, f"aurus-runs exits 0, got {code}")
    runs = by(rows(out / "aurus-runs.csv"), "seed")
    one, two = runs["0"], runs["1"]
    check(one["id"] == "simple-arbiter-unreal1-pb-2-12-pe",
          "the run takes the registry id of its input")
    check(one["input"] == "examples/simple-arbiter-aurus/spec.tlsf",
          "the input is relative to examples/")
    check(one["n_solutions"] == "4" and one["first_s"] == "0.35",
          f"four solutions, the first at 0.35 s: {one}")
    check((one["found_10s"], one["found_100s"], one["found_end"])
          == ("1", "1", "1"), "found at every budget")
    check(one["offset_s"] == "" and one["clock"] == "aurus",
          "AuRUS's clock has no offset")
    check(two["n_solutions"] == "0" and two["found_end"] == "0",
          "seed 1 found none")
    check(two["capped"] == "1" and two["killed"] == "0",
          "a run at the cap is capped though not killed")
    sols = by(rows(out / "aurus-solutions.csv"), "repair")
    check(sols["3"]["dated_by"] == "end" and sols["3"]["elapsed_s"] == "4.2",
          "an undated solution sits at the run's wall time")
    check(sols["2"]["dated_by"] == "solution-times"
          and sols["2"]["elapsed_s"] == "4.2",
          "a dated solution after the wall time is clamped to it")
    check(sols["0"]["valid"] == "", "no screen, no validity")


def test_launch_offset():
    """The launch clock adds the gap between run.log's birth and AuRUS's
    clock zero."""
    class Args:
        corpus, clock, compare = "subject", "launch", None
        peredur = HERE.parent
    registry = red.Registry(FIXTURE / "registry")
    listing = FIXTURE / "aurus" / "aurus_results.csv"
    row = rows(listing)[0]
    zero = rq.instant_s("2026-09-22T10:00:00Z")
    run, sols, err = rq.reduce_aurus_run(row, listing, Args, registry, {},
                                         birth=lambda p: zero - 0.25)
    check(err is None, f"no error: {err}")
    check(abs(float(run["offset_s"]) - 0.25) < 1e-6, "offset is 0.25 s")
    check(abs(sols[0]["elapsed_s"] - 0.6) < 1e-6, "first solution at 0.6 s")
    run, _, err = rq.reduce_aurus_run(row, listing, Args, registry, {},
                                      birth=lambda p: None)
    check(err and err.startswith("no birth time"),
          "no birth time stops the launch clock")


def test_screen(tmp):
    screen = tmp / "screen.tsv"
    screen.write_text(
        "tool\tid\tseed\trepair\tstatus\twellsep\tvacuous\n"
        "aurus\tsimple-arbiter-aurus\t0\t0\tscreened\tyes\tno\n"
        "aurus\tsimple-arbiter-aurus\t0\t1\tscreened\tno\tno\n"
        "aurus\tsimple-arbiter-aurus\t0\t2\tscreened\tundecided\tno\n"
        "aurus\tsimple-arbiter-aurus\t0\t3\terror\t\t\n")
    got = rq.read_screen([screen])
    check(got == {("simple-arbiter-aurus", 0, 0): 1,
                  ("simple-arbiter-aurus", 0, 1): 0,
                  ("simple-arbiter-aurus", 0, 2): None,
                  ("simple-arbiter-aurus", 0, 3): 0}, f"screen: {got}")
    return screen


def test_groups():
    check(rq.tlsf_group({"slots": "GUARANTEE[1] ;; ASSUME[0]"}) == "ag",
          "ASSUME and GUARANTEE only is ag")
    check(rq.tlsf_group({"slots": "GUARANTEE[1] ;; ASSERT[0]"}) == "other",
          "an ASSERT fault is other")
    check(rq.spectra_group({"slots": "asm[0]",
                            "relation": "strictly stronger than"}) == "weak",
          "assumption only, stronger: weak")
    check(rq.spectra_group({"slots": "asm[0] ;; asm[2]",
                            "relation": "incomparable"}) == "side",
          "assumption only, incomparable: side")
    check(rq.spectra_group({"slots": "asm[0] ;; gar[1]",
                            "relation": "incomparable"}) == "gar",
          "a guarantee fault: gar")


def run_row(**kw):
    r = {k: "" for k in red.FIELDS}
    r.update(kw)
    return r


def synthetic(tmp):
    """A PEREDUR tree with two seeded TLSF mutants and one Spectra mutant,
    and a runs.csv over them and two subjects."""
    peredur = tmp / "peredur"
    metas = {
        "examples/seeded/m1/spec.tlsf": {"slots": "GUARANTEE[0]",
                                         "stratum": "headline"},
        "examples/seeded/m2/spec.tlsf": {"slots": "ASSERT[1]",
                                         "stratum": "headline"},
        "examples/seeded/m3/spec.tlsf": {"slots": "GUARANTEE[0]",
                                         "stratum": "trivial"},
        "examples/gr1/m4/spec.spectra": {"slots": "asm[0]",
                                         "relation": "incomparable",
                                         "stratum": "headline"},
    }
    for path, meta in metas.items():
        (peredur / path).parent.mkdir(parents=True)
        (peredur / path).parent.joinpath("seed.json").write_text(
            json.dumps(meta))
    (peredur / "examples" / "registry").mkdir(parents=True)
    reg = peredur / "examples" / "registry"
    head = ("id,language,path,source,source_file,cluster,tag,verdict,seconds,"
            "guarantee_slots,base_seconds,full_seconds,translation_of,check,"
            "base,translate,role,reason\n")
    (reg / "tlsf.csv").write_text(
        head + "s1,tlsf,examples/s1/spec.tlsf,,,c1,,,,,,,,,,,subject,\n"
        "s2,tlsf,examples/s2/spec.tlsf,,,c2,,,,,,,,,,,subject,\n")
    (reg / "fretish.csv").write_text(
        head + "s1,fretish,examples/f1/spec.json,,,c1,,,,,,,"
        "examples/s1/spec.tlsf,,,,subject,\n"
        "s2,fretish,examples/f2/spec.json,,,c2,,,,,,,"
        "examples/s2/spec.tlsf,,,,subject,\n")
    runs = []
    for spec, first in (("s1", "0.4"), ("s2", "")):
        for arm in ("full", "base"):
            for seed in range(4):
                runs.append(run_row(
                    language="tlsf", corpus="subject", spec=spec, id=spec,
                    cluster="c" + spec[1], arm=arm, seed=str(seed),
                    run_dir=f"sweep_J_{arm}_{spec}_seed{seed:02d}",
                    status="done" if first else "cap",
                    found_end="1" if first else "0", first_repair_s=first,
                    n_out="5" if first else "0",
                    n_out_noclimb="3" if first else "0",
                    wall_s="20" if first else "7200",
                    wall_noclimb_s="15" if first else "7200",
                    syn_median="0.8" if arm == "full" else "",
                    syn_median_noclimb="0.7", sem_median="0.5",
                    sem_median_noclimb="0.4"))
    # f1 finds a repair on one of its two runs, f2 on none.
    for spec, seed, found in (("f1", 0, "0"), ("f1", 1, "1"), ("f2", 0, "0")):
        runs.append(run_row(language="fretish", corpus="subject", spec=spec,
                            id="s" + spec[1], arm="full", seed=str(seed),
                            status="done", found_end=found, wall_s="30"))
    recovery = []
    for m, spec, ok in (("m1", "g1", True), ("m2", "g2", False),
                        ("m3", "g3", True)):
        for arm in ("full", "base"):
            for seed in range(2):
                runs.append(run_row(
                    language="tlsf", corpus="seeded", spec=spec, id=spec,
                    arm=arm, seed=str(seed), status="done", found_end="1",
                    first_repair_s="1", wall_s="10", wall_noclimb_s="9"))
                good = ok and (arm == "full" or seed == 0)
                recovery.append({
                    "language": "tlsf", "arm": arm, "spec": spec,
                    "seed": str(seed), "corpus": "seeded",
                    "first_s": "2" if good else "",
                    "first_search_s": "3" if good else "",
                    "input": f"examples/seeded/{m}/spec.tlsf"})
    runs.append(run_row(language="spectra", corpus="spectra-seeded",
                        spec="g4", id="g4", arm="full", seed="0",
                        status="done", found_end="1", first_repair_s="1"))
    recovery.append({"language": "spectra", "arm": "full", "spec": "g4",
                     "seed": "0", "corpus": "spectra-seeded", "first_s": "",
                     "first_search_s": "",
                     "input": "examples/gr1/m4/spec.spectra"})
    runs_csv = tmp / "runs.csv"
    rq.write(runs_csv, red.FIELDS, runs)
    rec_csv = tmp / "recovery.csv"
    rq.write(rec_csv, list(recovery[0]), recovery)
    aurus = tmp / "aurus"
    aurus.mkdir()
    rq.write(aurus / "aurus-runs.csv", rq.AURUS_RUN_FIELDS, [
        {"corpus": "subject", "subject": "s1-a", "id": "s1", "seed": 0,
         "outcome": "repaired", "killed": 0, "capped": 0, "wall_s": 50.0,
         "n_solutions": 2, "first_s": 0.35, "found_10s": 1, "found_100s": 1,
         "found_end": 1},
        {"corpus": "subject", "subject": "s2-a", "id": "s2", "seed": 0,
         "outcome": "killed", "killed": 1, "capped": 1, "wall_s": 7200.0,
         "n_solutions": 0, "found_10s": 0, "found_100s": 0, "found_end": 0},
        {"corpus": "seeded", "subject": "m1", "id": "g1", "seed": 0,
         "input": "examples/seeded/m1/spec.tlsf", "outcome": "repaired",
         "killed": 0, "capped": 0, "wall_s": 9.0, "n_solutions": 1,
         "first_s": 5.0, "found_10s": 1, "found_100s": 1, "found_end": 1,
         "recovered": 1, "first_ideal_s": 5.0},
        {"corpus": "seeded", "subject": "m2", "id": "g2", "seed": 0,
         "input": "examples/seeded/m2/spec.tlsf", "outcome": "none",
         "killed": 0, "capped": 0, "wall_s": 9.0, "n_solutions": 0,
         "found_10s": 0, "found_100s": 0, "found_end": 0, "recovered": 0}])
    rq.write(aurus / "aurus-solutions.csv", rq.AURUS_SOLUTION_FIELDS, [
        {"corpus": "subject", "subject": "s1-a", "id": "s1", "seed": 0,
         "repair": 0, "elapsed_s": 0.35, "dated_by": "solution-times",
         "valid": 1},
        {"corpus": "subject", "subject": "s1-a", "id": "s1", "seed": 0,
         "repair": 1, "elapsed_s": 3.0, "dated_by": "solution-times",
         "valid": 0},
        {"corpus": "seeded", "subject": "m1", "id": "g1", "seed": 0,
         "repair": 0, "elapsed_s": 5.0, "dated_by": "solution-times",
         "valid": 1, "implies_target": 1}])
    closeness = tmp / "closeness.csv"
    closeness.write_text(
        "tool,run,repair,slots,f_synsim,f_semsim,error\n"
        "aurus,aurus/s1-a/seed-00,spec0.tlsf,1,0.6,0.3,\n"
        "aurus,aurus/s1-a/seed-00,spec1.tlsf,1,0.7,0.2,\n")
    return peredur, runs_csv, rec_csv, aurus, closeness


def test_strength_stratum(tmp):
    """The seeded strength shift leaves out the control g3."""
    peredur, runs_csv, rec_csv, aurus, _ = synthetic(tmp)
    strength = tmp / "strength.csv"
    shares = {"g1": 0.1, "g2": 0.1, "g3": 0.9}
    rq.write(strength, ["corpus", "spec", "arm", "reading",
                        "accepted_share"],
             [{"corpus": "seeded", "spec": spec, "arm": arm,
               "reading": "climb", "accepted_share": share}
              for spec, gain in shares.items()
              for arm, share in (("aurus", 0.95), ("full", 0.95 - gain))])
    out = tmp / "strength-tables"
    rq.main(["tables", "--runs", str(runs_csv), "--out", str(out),
             "--aurus", str(aurus), "--recovery", str(rec_csv),
             "--strength", str(strength), "--peredur", str(peredur)])
    full = by(rows(out / "rq1.csv"), "corpus", "tool")["seeded", "full"]
    check(full["str_n"] == "2" and abs(float(full["str_shift"]) - 0.1) < 1e-9,
          f"headline strength only: {full}")


def test_tables(tmp):
    peredur, runs_csv, rec_csv, aurus, closeness = synthetic(tmp)
    out = tmp / "tables"
    code = rq.main(["tables", "--runs", str(runs_csv), "--out", str(out),
                    "--aurus", str(aurus), "--recovery", str(rec_csv),
                    "--closeness", str(closeness), "--peredur", str(peredur)])
    check(code == 0, "tables exits 0")
    one = by(rows(out / "rq1.csv"), "corpus", "tool")
    full = one["subject", "full"]
    check(full["runs"] == "8" and full["subjects"] == "2",
          f"full on the subjects: {full}")
    check(full["found_end"] == "0.5" and full["rep_median"] == "5.0",
          "half found, a median of 5 repairs, climbed")
    check(one["subject", "base"]["rep_median"] == "3.0",
          "base reads the climb-free size")
    check(one["subject", "base"]["wall_median"] == "3607.5",
          "base reads the climb-free wall time")
    check(full["syn_shift"] == "0.15" and full["syn_n"] == "1",
          f"synsim shift 0.8 - 0.65: {full['syn_shift']}")
    au = one["subject", "aurus"]
    check(au["found_end"] == "0.5" and au["valid"] == "0.5",
          f"AuRUS: half found, half valid: {au}")
    seeded_full = one["seeded", "full"]
    check(seeded_full["runs"] == "4" and seeded_full["recovery"] == "0.5",
          f"headline only, m1 recovered and m2 not: {seeded_full}")
    check(one["seeded", "base"]["recovery"] == "0.25",
          "base recovers m1 on one of two seeds")
    check(one["seeded", "aurus"]["recovery"] == "0.5", "AuRUS recovers m1")

    sec = by(rows(out / "rq1-sections.csv"), "group")
    check(set(sec) == {"ag", "other", "all"}, f"section groups: {set(sec)}")
    check(sec["ag"]["mutants"] == "1" and sec["ag"]["full"] == "1.0"
          and sec["ag"]["aurus"] == "1.0", f"ag: {sec['ag']}")
    check(sec["other"]["full"] == "0.0", "other: none recovered")
    check(sec["all"]["mutants"] == "2", "all: the two headline mutants")

    gr1 = by(rows(out / "gr1-seeded.csv"), "group")
    check(set(gr1) == {"side"} and gr1["side"]["full"] == "0.0",
          f"Spectra groups: {gr1}")

    nota = {r["found_in"]: r["entries"]
            for r in rows(out / "notations.csv")}
    check(nota == {"both": "1", "tlsf": "0", "fretish": "0", "neither": "1"},
          f"notations: {nota}")

    corp = by(rows(out / "corpora.csv"), "language", "corpus")
    check(corp["tlsf", "subject"]["clusters"] == "2", "two clusters")

    top = by(rows(out / "anytime-tlsf.csv"), "cut")
    check(top["0.3"]["full_found"] == "0.0" and
          top["0.5"]["full_found"] == "0.5", "full's first repair at 0.4 s")
    check(top["0.5"]["aurus_found"] == "0.5" and
          top["0.5"]["aurus_size"] == "0.5", "AuRUS's at 0.35 s")
    check(top["5"]["aurus_recovery"] == "0.5", "AuRUS recovers by 5 s")
    check(top["2"]["full_recovery"] == "0.5" and
          top["2"]["base_recovery"] == "0.0",
          "full recovers at 2 s, base at 3 s")
    check(top["0.3"]["full_size"] == "", "no maximal curves, no size")

    specs = rows(out / "walltime-tlsf-specs.csv")
    check([r["family"] for r in specs] == ["s1", "s2"]
          and specs[1]["full_capped"] == "4"
          and specs[1]["aurus_capped"] == "1", f"walltime specs: {specs}")
    tex = (out / "numbers-rq1.tex").read_text()
    check("\\newcommand{\\JnlRqOneSubjectFullFoundEnd}{50}" in tex,
          "a percentage macro")
    check("\\newcommand{\\JnlNotationsBothEntries}{1}" in tex
          and "\\newcommand{\\JnlNotationsSharedEntries}{2}" in tex,
          "the notation counts have macros")


def test_maximal_at(tmp):
    d = tmp / "curves"
    d.mkdir()
    (d / "run.csv").write_text(
        "spec,seed,metric,elapsed_s,value\n"
        "x,0,maximal_solutions,1,2\nx,0,maximal_solutions,5,4\n"
        "x,0,other,2,9\n")
    other = tmp / "other-host"
    other.mkdir()
    dirs = [other, d]
    check(rq.maximal_at(dirs, "run", 0.5) == 0,
          "nothing before the first point")
    check(rq.maximal_at(dirs, "run", 3) == 2,
          "the set at 3 s, from whichever host's directory holds the run")
    check(rq.maximal_at(dirs, "run", 100) == 4, "the last set")
    check(rq.maximal_at(dirs, "missing", 3) is None, "no file, no value")
    check(rq.maximal_at([], "run", 3) is None, "no directory, no value")


def main():
    test_instant()
    test_groups()
    test_launch_offset()
    with tempfile.TemporaryDirectory() as t:
        tmp = Path(t)
        test_aurus_runs_clock_aurus(tmp / "aurus-out")
        test_screen(tmp)
        test_maximal_at(tmp)
        test_tables(tmp)
        (tmp / "stratum").mkdir()
        test_strength_stratum(tmp / "stratum")
    print(f"ok: {CHECKS} checks")


if __name__ == "__main__":
    main()
