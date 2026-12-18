#!/usr/bin/env python3
"""Tests for build_registry.py over a small synthetic examples tree, and for
the registry selection in run_experiments.py.

No pytest dependency: run it directly (``python3 scripts/test_build_registry.py``)
and it exits non-zero on a failure. pytest also collects the ``test_``
functions. The last test holds the committed registry current.
"""

import csv
import json
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_registry as B  # noqa: E402

RELEASE_FIELDS = ("id,file,family,stem,status_tag,semantics,lowercased,"
                  "verdict,seconds,guarantee_conjuncts,"
                  "live_guarantee_conjuncts,assumption_conjuncts,n_in,n_out,"
                  "lowered_path").split(",")


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)


def release_row(id_, tag, verdict="", seconds="", live="3", family="fam",
                lowered=""):
    return {"id": id_, "file": id_ + ".tlsf", "family": family, "stem": id_,
            "status_tag": tag, "verdict": verdict, "seconds": seconds,
            "live_guarantee_conjuncts": live, "lowered_path": lowered}


def tree(root):
    """A repository with a few rows from every kind of source."""
    ex = root / "examples"
    rows = [
        release_row("un-a", "unrealizable", "not-run", live="4",
                    lowered="examples/syntcomp-unreal/un-a/spec.tlsf"),
        release_row("un-b", "unrealizable", "not-run", live="1",
                    lowered="examples/syntcomp-unreal/un-b/spec.tlsf"),
        release_row("lilydemo02", "unrealizable", "not-run", family="lily",
                    lowered="examples/syntcomp-unreal/lilydemo02/spec.tlsf"),
        release_row("base-a", "realizable", "REALIZABLE", "0.5",
                    lowered="lowered/base-a.tlsf"),
        release_row("base-b", "realizable", "REALIZABLE", "0.5", live="1",
                    lowered="lowered/base-b.tlsf"),
        release_row("slow", "realizable", "REALIZABLE", "12",
                    lowered="lowered/slow.tlsf"),
        release_row("hung", "realizable", "timeout",
                    lowered="lowered/hung.tlsf"),
        release_row("loose", "", "UNREALIZABLE", "1"),
        release_row("unk", "unknown", "REALIZABLE", "1"),
        release_row("jarvis-x", "unrealizable", "not-run",
                    family="tsl_smart_home_jarvis", live="2"),
    ]
    rows[-1]["stem"] = "checklight2"
    (ex / "syntcomp26").mkdir(parents=True)
    with (ex / "syntcomp26" / "release.csv").open("w", newline="") as fh:
        w = csv.DictWriter(fh, RELEASE_FIELDS, restval="")
        w.writeheader()
        w.writerows(rows)
    for r in rows:
        if r["lowered_path"]:
            p = r["lowered_path"]
            write(root / (p if p.startswith("examples/")
                          else "examples/syntcomp26/" + p), "spec\n")
    # The AuRUS copy of lilydemo02, a FRET case study, a project spec, and a
    # directory no table names. The AuRUS corpus is not a source.
    write(ex / "lily02" / "spec.tlsf", "spec\n")
    write(ex / "fsm-lmcps" / "spec.json", "{}\n")
    write(ex / "fsm" / "spec.json", "{}\n")
    write(ex / "mystery" / "spec.tlsf", "spec\n")
    write(ex / "humanoid-741" / "spec.tlsf", "spec\n")
    write(ex / "humanoid-458" / "spec.tlsf", "spec\n")
    # A FRETISH translation corpus: one checked, one unrepresentable, one
    # unchecked, and one of a base.
    fret = ex / "syntcomp-unreal-fret"
    write(fret / "un-a" / "spec.json", "{}\n")
    write(fret / "un-b" / "unrepresentable.json", "{}\n")
    write(fret / "lilydemo02" / "spec.json", "{}\n")
    write(fret / "base-a" / "spec.json", "{}\n")
    write(fret / "checks.csv", "spec,class\nun-a,equivalent\n"
          "un-b,unrepresentable\nlilydemo02,\nbase-a,equivalent-by-parts\n")
    # Spectra imports in PSP and FRETISH, from one manifest.
    write(ex / "psp-syntech" / "manifest.csv",
          "spec,folder,expected,status,reason,verdict,ltlsynt_seconds,"
          "guarantees_weakenable,guarantees_fixed,"
          "fretish_guarantees_weakenable\n"
          "Car_Spec_1,S17/all_unrealizable,unrealizable,imported,,"
          "unrealizable,1.0,3,1,2\n"
          "Car_Spec_2,S17/all_realizable,realizable,imported,,"
          "realizable,1.0,1,2,1\n"
          "Car_Spec_3,S17/all_realizable,realizable,excluded,"
          "ltlsynt timeout,timeout,300,,,\n")
    write(ex / "psp-syntech" / "specs" / "Car_Spec_1.psp", "{}\n")
    write(ex / "psp-syntech" / "specs" / "Car_Spec_2.psp", "{}\n")
    write(ex / "fretish-syntech" / "specs" / "Car_Spec_1" / "spec.json",
          "{}\n")
    # A seeded corpus: one mutant of a seeded base, one of a project spec.
    seeded = ex / "psp-seeded"
    write(seeded / "selected.txt", "# header\nm-good\nm-own\n")
    for name, base in (("m-good", "examples/psp-syntech/specs/Car_Spec_2.psp"),
                       ("m-own", "examples/psp-crossing/fixes/x.psp")):
        write(seeded / "subjects" / name / "spec.psp", "{}\n")
        write(seeded / "subjects" / name / "seed.json",
              json.dumps({"base_path": base, "cluster": "c"}))


def built(extra=None):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        tree(root)
        if extra:
            extra(root)
        rows = B.build(root)
    return {(r["language"], r["path"] or r["source_file"]): r for r in rows}


def get(rows, lang, key):
    return rows[(lang, key)]


def test_syntcomp_roles():
    rows = built()
    un_a = get(rows, "tlsf", "examples/syntcomp-unreal/un-a/spec.tlsf")
    assert (un_a["role"], un_a["cluster"]) == ("candidate", "fam")
    un_b = get(rows, "tlsf", "examples/syntcomp-unreal/un-b/spec.tlsf")
    assert (un_b["role"], un_b["reason"]) == ("excluded", B.FEW_SLOTS)
    base = get(rows, "tlsf", "examples/syntcomp26/lowered/base-a.tlsf")
    assert base["role"] == "seeded-base" and base["translate"] == "yes"
    for path, reason in (("base-b", "fewer than 2"), ("slow", "more than 10"),
                         ("hung", "timeout")):
        r = get(rows, "tlsf", f"examples/syntcomp26/lowered/{path}.tlsf")
        assert r["role"] == "excluded" and reason in r["reason"], r
    assert get(rows, "tlsf", "loose.tlsf")["reason"] == "untagged"
    assert get(rows, "tlsf", "unk.tlsf")["reason"] == "tagged unknown"


def test_tsl_cluster_is_the_device():
    rows = built()
    assert get(rows, "tlsf", "jarvis-x.tlsf")["cluster"] == \
        "tsl_smart_home_jarvis/light"
    assert B.syntcomp_cluster("tsl_paper", "lazy-twocounters3") == \
        "tsl_paper/twocounters"


def test_aurus_corpus_is_not_a_source():
    rows = built()
    aurus = get(rows, "tlsf", "examples/lily02/spec.tlsf")
    sc = get(rows, "tlsf", "examples/syntcomp-unreal/lilydemo02/spec.tlsf")
    assert aurus["id"] == "lily02" and aurus["role"] == "excluded"
    assert aurus["reason"] == f"{B.UNLISTED} (AuRUS corpus)"
    assert (sc["id"], sc["role"], sc["cluster"]) == ("lilydemo02",
                                                     "candidate", "lily")


def test_example_tables():
    rows = built()
    assert get(rows, "fretish", "examples/fsm-lmcps/spec.json")["role"] == \
        "candidate"
    assert get(rows, "fretish", "examples/fsm/spec.json")["reason"] == B.RULE1
    assert get(rows, "tlsf", "examples/mystery/spec.tlsf")["reason"] == \
        B.UNLISTED
    # A SYNTECH15 file outside the AuRUS corpus is a competition file.
    held = get(rows, "tlsf", "examples/humanoid-741/spec.tlsf")
    assert (held["source"], held["role"]) == ("spectra:SYNTECH15",
                                              "candidate")
    assert held["source_file"].startswith("SYNTECH15/unrealizable/")
    aurus = get(rows, "tlsf", "examples/humanoid-458/spec.tlsf")
    assert (aurus["source"], aurus["role"]) == ("other", "excluded")


def test_translations():
    rows = built()
    fret = "examples/syntcomp-unreal-fret/"
    r = get(rows, "fretish", fret + "un-a/spec.json")
    assert r["role"] == "candidate" and r["cluster"] == "fam"
    assert r["translation_of"] == "examples/syntcomp-unreal/un-a/spec.tlsf"
    assert get(rows, "fretish", fret + "un-b/unrepresentable.json")[
        "reason"] == "no fretish form found"
    assert get(rows, "fretish", fret + "lilydemo02/spec.json")[
        "reason"] == "translation check: none"
    assert get(rows, "fretish", fret + "base-a/spec.json")["role"] == \
        "seeded-base"


def test_spectra_shares_one_id_across_languages():
    rows = built()
    psp = get(rows, "psp", "examples/psp-syntech/specs/Car_Spec_1.psp")
    fret = get(rows, "fretish",
               "examples/fretish-syntech/specs/Car_Spec_1/spec.json")
    assert psp["id"] == fret["id"] == "Car_Spec_1"
    assert psp["cluster"] == fret["cluster"] == "Car"
    assert psp["role"] == fret["role"] == "candidate"
    assert (psp["guarantee_slots"], fret["guarantee_slots"]) == ("3", "2")
    assert get(rows, "psp", "examples/psp-syntech/specs/Car_Spec_2.psp")[
        "role"] == "seeded-base"
    # Imported, but with no FRETISH file: listed and excluded.
    assert get(rows, "fretish", "S17/all_realizable/Car_Spec_2.spectra")[
        "reason"] == "no fretish file for this import"
    assert get(rows, "psp", "S17/all_realizable/Car_Spec_3.spectra")[
        "reason"] == "ltlsynt timeout"


def test_spectra_clusters():
    assert B.spectra_cluster(
        "HumanoidLTL_458_Humanoid_fixed_unrealizable") == "Humanoid"
    assert B.spectra_cluster(
        "AirportShuttleProject_AirportShuttle1_AirportShuttle_177") == \
        "AirportShuttle"
    assert B.spectra_cluster("V3_ConvoyCar_ConvoyCarSpec_2") == "ConvoyCar"


def test_seeded_mutants_follow_their_base():
    rows = built()
    good = get(rows, "psp", "examples/psp-seeded/subjects/m-good/spec.psp")
    own = get(rows, "psp", "examples/psp-seeded/subjects/m-own/spec.psp")
    assert good["role"] == "seeded-mutant" and good["cluster"] == "Car"
    assert own["reason"] == B.RULE1


def translated_bases(root):
    """A realisable-base translation corpus: one in range, and one of a base
    too slow to be seeded."""
    ex = root / "examples"
    real = ex / "syntcomp-real-fret"
    two = {"guarantees": [{"response": "a"}, {"response": "b"},
                          {"fixed": "G a"}]}
    write(real / "base-a" / "spec.json", json.dumps(two))
    write(real / "slow" / "spec.json", json.dumps(two))
    write(real / "checks.csv", "spec,class,verdict,detail\n"
          "base-a,equivalent,realizable,\nslow,equivalent,realizable,\n")
    write(ex / "syntcomp26" / "lowered" / "base-c.tlsf", "spec\n")
    write(ex / "syntcomp26" / "lowered" / "base-d.tlsf", "spec\n")


def test_translated_bases():
    def extra(root):
        translated_bases(root)
        ex = root / "examples"
        rel = ex / "syntcomp26" / "release.csv"
        with rel.open("a", newline="") as fh:
            w = csv.DictWriter(fh, RELEASE_FIELDS, restval="")
            for id_ in ("base-c", "base-d"):
                w.writerow(release_row(id_, "realizable", "REALIZABLE", "0.5",
                                       lowered=f"lowered/{id_}.tlsf"))
        real = ex / "syntcomp-real-fret"
        write(real / "base-c" / "spec.json", json.dumps(
            {"guarantees": [{"response": "a"}, {"fixed": "G a"}]}))
        write(real / "base-d" / "spec.json", json.dumps(
            {"guarantees": [{"response": "a"}, {"response": "b"}]}))
        with (real / "checks.csv").open("a") as fh:
            fh.write("base-c,equivalent,realizable,\n"
                     "base-d,equivalent-after-lift,unrealizable,\n")
    rows = built(extra)
    real = "examples/syntcomp-real-fret/"
    assert get(rows, "fretish", real + "base-a/spec.json")["role"] == \
        "seeded-base"
    assert get(rows, "fretish", real + "slow/spec.json")["reason"] == \
        "source: realisable in more than 10 s"
    assert get(rows, "fretish", real + "base-c/spec.json")["reason"] == \
        "fewer than 2 weakenable fretish guarantees"
    d = get(rows, "fretish", real + "base-d/spec.json")
    assert (d["role"], d["reason"], d["verdict"]) == \
        ("excluded", "translation: unrealizable", "unrealizable")


GAR_SPEC = """module m
env boolean req; // gar G req; in a comment
sys boolean grant;
asm GF req;
gar G req -> next(grant);
/* gar G grant; */
guarantee GF grant;
"""


def test_spectra_seeded():
    def extra(root):
        ex = root / "examples"
        syntech = ex / "spectra-syntech"
        write(syntech / "manifest.csv", "file,label,verdict,seconds\n"
              "SYNTECH17/all_realizable/Car_1.spectra,realizable,"
              "realizable,50\n"
              "SYNTECH17/all_realizable/Car_2.spectra,realizable,"
              "undecided,\n")
        for name in ("Car_1", "Car_2"):
            write(syntech / "SYNTECH17" / "all_realizable" /
                  f"{name}.spectra", GAR_SPEC)
        lines = "id\tpath\tcluster\tsource\n" + "".join(
            f"st-{n}\texamples/spectra-syntech/SYNTECH17/all_realizable/"
            f"{n}.spectra\tCar\tspecs\n" for n in ("Car_1", "Car_2"))
        write(ex / "spectra-seeded" / "bases.tsv", "# bases\n" + lines)
        for stratum, base in (("spectra-seeded", "Car_1"),
                              ("spectra-assumption-seeded", "Car_2")):
            d = ex / stratum / "subjects" / f"st-{base}__m0"
            write(d / "spec.spectra", GAR_SPEC)
            write(d / "seed.json", json.dumps(
                {"base_path": "examples/spectra-syntech/SYNTECH17/"
                 f"all_realizable/{base}.spectra", "cluster": "Car"}))
            write(ex / stratum / "selected.txt", f"st-{base}__m0\n")
    rows = built(extra)
    base = get(rows, "spectra", "examples/spectra-syntech/SYNTECH17/"
               "all_realizable/Car_1.spectra")
    assert (base["role"], base["guarantee_slots"], base["source"]) == \
        ("seeded-base", "2", "spectra:SYNTECH17"), base
    assert get(rows, "spectra", "examples/spectra-syntech/SYNTECH17/"
               "all_realizable/Car_2.spectra")["reason"] == \
        "realize: undecided"
    good = get(rows, "spectra", "examples/spectra-seeded/subjects/"
               "st-Car_1__m0/spec.spectra")
    assert (good["role"], good["source"]) == \
        ("seeded-mutant", "seeded:spectra-seeded")
    assert get(rows, "spectra", "examples/spectra-assumption-seeded/"
               "subjects/st-Car_2__m0/spec.spectra")["reason"] == \
        "base is not a seeded base"


def test_spectra_native_subjects():
    def extra(root):
        syntech = root / "examples" / "spectra-syntech"
        write(syntech / "manifest.csv", "file,label,verdict,seconds\n"
              "SYNTECH15/unrealizable/GyroLTL_710_Gyro_unrealizable.spectra,"
              "unrealizable,unrealizable,60\n"
              "SYNTECH15/unrealizable/GyroLTL_711_Gyro_unrealizable.spectra,"
              "unrealizable,undecided,\n"
              "SYNTECH17/all_realizable/Car_1.spectra,realizable,"
              "realizable,50\n"
              "forklift/Lift_1.spectra,unrealizable,unrealizable,3\n")
        write(root / "examples" / "spectra-seeded" / "bases.tsv",
              "# bases\nid\tpath\tcluster\tsource\nst-Car_1\t"
              "examples/spectra-syntech/SYNTECH17/all_realizable/"
              "Car_1.spectra\tCar\tspecs\n")
    rows = built(extra)
    pre = "examples/spectra-syntech/"
    good = get(rows, "spectra",
               pre + "SYNTECH15/unrealizable/GyroLTL_710_Gyro_unrealizable"
               ".spectra")
    assert (good["role"], good["id"], good["cluster"], good["source"]) == \
        ("subject", "GyroLTL_710_Gyro_unrealizable", "Gyro",
         "spectra:SYNTECH15"), good
    assert get(rows, "spectra",
               pre + "SYNTECH15/unrealizable/GyroLTL_711_Gyro_unrealizable"
               ".spectra")["reason"] == "realize: undecided"
    assert get(rows, "spectra", pre + "forklift/Lift_1.spectra")[
        "reason"] == "not in a SYNTECH folder"
    # A seeded base is read once, as a base.
    car = get(rows, "spectra", pre + "SYNTECH17/all_realizable/Car_1.spectra")
    assert car["id"] == "st-Car_1", car


def test_probe_settles_candidates():
    def probe(root):
        write(root / "examples" / "registry-probe.csv",
              "path,verdict,base_seconds,full_seconds,guarantee_slots\n"
              "examples/syntcomp-unreal/un-a/spec.tlsf,unrealizable,"
              "100,200,4\n"
              "examples/syntcomp-unreal-fret/un-a/spec.json,unrealizable,"
              "100,9000,4\n"
              "examples/fsm-lmcps/spec.json,realizable,,,\n")
    rows = built(probe)
    assert get(rows, "tlsf", "examples/syntcomp-unreal/un-a/spec.tlsf")[
        "role"] == "subject"
    over = get(rows, "fretish", "examples/syntcomp-unreal-fret/un-a/"
               "spec.json")
    assert (over["role"], over["reason"]) == ("excluded", B.OVER_CAP)
    r = get(rows, "fretish", "examples/fsm-lmcps/spec.json")
    assert r["role"] == "excluded" and "contradicts" in r["reason"]


def test_no_outputs_is_excluded():
    """A file with no output is excluded in every language; an unreadable
    file, or one without an output list, keeps its role."""
    def outputless(root):
        ex = root / "examples"
        write(ex / "syntcomp-unreal" / "un-a" / "spec.tlsf",
              "MAIN {\n  INPUTS { a; }\n  OUTPUTS {\n  }\n"
              "  GUARANTEE { G a -> false; }\n}\n")
        write(ex / "syntcomp-unreal-fret" / "un-a" / "spec.json",
              json.dumps({"guarantees": [], "in_atoms": ["a"],
                          "out_atoms": []}))
        write(ex / "syntcomp-unreal" / "un-b" / "spec.tlsf",
              "MAIN {\n  INPUTS { a; }\n  OUTPUTS { // none\n x; }\n}\n")
    rows = built(outputless)
    for lang, path in (("tlsf", "examples/syntcomp-unreal/un-a/spec.tlsf"),
                       ("fretish",
                        "examples/syntcomp-unreal-fret/un-a/spec.json")):
        r = get(rows, lang, path)
        assert (r["role"], r["reason"]) == ("excluded", B.NO_OUTPUTS), r
    assert get(rows, "tlsf", "examples/syntcomp-unreal/un-b/spec.tlsf")[
        "reason"] == B.FEW_SLOTS
    assert get(rows, "tlsf", "examples/syntcomp26/lowered/base-a.tlsf")[
        "role"] == "seeded-base"
    assert B.has_outputs(Path("/nonexistent.tlsf")) is None


def test_family_cap():
    """Two subjects per family and language, smallest first; instances
    after the cap, or after one over the cap, are excluded unprobed; an unprobed candidate holds the larger ones."""
    def fam(rid, base="", full="", role="candidate"):
        return {"id": rid, "language": "tlsf", "role": role, "reason": "",
                "base_seconds": base, "full_seconds": full}
    f = "arb-unreal1-pb-2-{}-pe".format
    rows = [fam(f(10), base="9", full="9", role="subject"),
            fam(f(2), base="1", full="1", role="subject"),
            fam(f(3), base="1", full="2", role="subject"),
            fam(f(4)), fam(f(12), role="subject"),
            fam("other-1")]
    B.cap_families(rows)
    roles = {r["id"]: (r["role"], r["reason"]) for r in rows}
    # 2-2 and 2-3 fill the family; the rest is excluded.
    assert roles[f(2)] == roles[f(3)] == ("subject", "")
    assert all(roles[f(n)][0] == "excluded" for n in (4, 10, 12))
    assert "has its 2 subjects" in roles[f(4)][1]
    assert roles["other-1"] == ("candidate", "")
    # An unprobed instance holds the larger ones; one over the cap ends it.
    g = "lb-unreal1-pb-{}-pe".format
    rows = [fam(g(2), base="1", full="1", role="subject"), fam(g(3)),
            fam(g(4)), fam(g(5))]
    B.cap_families(rows)
    assert [r["role"] for r in rows] == ["subject"] + ["candidate"] * 3
    assert [r["reason"] for r in rows] == ["", "", B.WAITS, B.WAITS]
    rows = [fam(g(2)), fam(g(3)), fam(g(4))]
    B.cap_families(rows)
    assert [r["reason"] for r in rows] == ["", "", B.WAITS]
    rows = [fam(g(2), base="1", full="7300", role="excluded"), fam(g(3)),
            fam(g(4), base="1", full="1", role="subject")]
    rows[0]["reason"] = B.OVER_CAP
    B.cap_families(rows)
    assert [r["role"] for r in rows] == ["excluded"] * 3
    assert rows[1]["reason"] == f"over the cap, as {g(2)} is"
    assert B.family_of(f(12)) == ("arb-unreal1", (2, 12))
    assert B.family_of("ltl2dba-r-3") is None


def test_cluster_cap():
    """At most 5 subjects per cluster and language; ids that are subjects in
    more languages come first, then SHA-256 order; Spectra is not capped."""
    import hashlib

    def sub(rid, language, cluster="c"):
        return {"id": rid, "language": language, "cluster": cluster,
                "role": "subject", "reason": ""}
    ids = [f"s{i}" for i in range(8)]
    rows = [sub(i, "fretish") for i in ids]
    # s6 and s7 are TLSF subjects too, so they stay whatever their hash.
    rows += [sub("s6", "tlsf"), sub("s7", "tlsf")]
    rows += [sub(f"g{i}", "spectra") for i in range(7)]
    rows += [sub("lone", "fretish", cluster="d")]
    B.cap_clusters(rows)
    kept = [r["id"] for r in rows
            if r["language"] == "fretish" and r["cluster"] == "c"
            and r["role"] == "subject"]
    by_hash = sorted(ids[:6],
                     key=lambda i: hashlib.sha256(i.encode()).hexdigest())
    assert sorted(kept) == sorted(["s6", "s7"] + by_hash[:3])
    dropped = [r for r in rows if r["role"] == "excluded"]
    assert len(dropped) == 3
    assert all(r["reason"] == "c has its 5 subjects" for r in dropped)
    assert all(r["role"] == "subject" for r in rows
               if r["language"] in ("spectra", "tlsf") or r["id"] == "lone")


def test_write_and_check():
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        tree(root)
        rows = B.build(root)
        assert B.write_registry(root, rows, check=True)
        B.write_registry(root, rows)
        names = sorted(p.name for p in (root / "examples" /
                                        "registry").iterdir())
        assert names == ["fretish.csv", "psp.csv", "tlsf.csv"], names
        assert B.write_registry(root, rows, check=True) == []
        (root / "examples" / "registry" / "old.csv").write_text("x\n")
        assert B.write_registry(root, rows, check=True)


def test_psp_mechanism_reads_as_class():
    assert B.check_class({"spec": "a", "class": ""}) == ""
    assert B.check_class({"spec": "a", "mechanism": "strict"}) == "equivalent"
    assert B.check_class({"spec": "a", "mechanism": "lift"}) == \
        "equivalent-after-lift"
    assert B.check_class({"spec": "a", "mechanism": "unverified"}) == \
        "unverified"
    try:
        B.check_class({"spec": "a", "mechanism": "maybe"})
    except SystemExit:
        return
    raise AssertionError("an unknown mechanism was accepted")


def test_run_experiments_selection():
    import run_experiments as R
    saved = R.REGISTRY_ROLES
    try:
        R.REGISTRY_ROLES = [("a", "tlsf", "subject"),
                            ("c", "tlsf", "candidate"),
                            ("d", "psp", "subject"),
                            ("e", "tlsf", "seeded-base")]
        assert R.registry_selection(["tlsf/subject"]) == ["a"]
        assert R.registry_selection(["tlsf/candidate"]) == ["c"]
        assert R.registry_selection(["tlsf/subject", "psp/subject"]) == \
            ["a", "d"]
        try:
            R.registry_selection(["tlsf"])
        except ValueError:
            pass
        else:
            raise AssertionError("a selector without a role passed")
    finally:
        R.REGISTRY_ROLES = saved
    for name, _, _ in R.REGISTRY_ROLES:
        assert name in R.SPECS, name


def test_committed_registry_is_current():
    assert B.write_registry(B.REPO_ROOT, B.build(B.REPO_ROOT),
                            check=True) == [], \
        "examples/registry/ is stale: run scripts/build_registry.py"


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
