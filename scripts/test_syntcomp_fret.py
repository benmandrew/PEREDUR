#!/usr/bin/env python3
"""Tests for the syntcomp_fret_* scripts that check the FRETISH translations
in examples/syntcomp-unreal-fret/.

No pytest dependency: run it directly (``python3 scripts/test_syntcomp_fret.py``)
and it exits non-zero on a failure. pytest also collects the ``test_``
functions. Nothing here runs ``ltl``, black or SPOT: the tests cover the
by-parts soundness rules, the verdict and class logic, and the generators
against the tracked translations.
"""

import json
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import syntcomp_fret_arbiters as A  # noqa: E402
import syntcomp_fret_check as C  # noqa: E402
import syntcomp_fret_parts as P  # noqa: E402
import syntcomp_fret_split as S  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
CORPUS = ROOT / "examples" / "syntcomp-unreal"
SPECS = ROOT / "examples" / "syntcomp-unreal-fret"

# One TLSF of each shape: an assumption, two ASSERT and one GUARANTEE conjunct.
SECS = {"ASSUME": ["G F a"], "ASSERT": ["p", "q"], "GUARANTEE": ["F r"]}
COMBINED = C.rebuild(SECS)
FA, FG = ["G F a"], ["G p", "G q", "F r"]


def part(tlsf, fret, context=()):
    return {"tlsf": tlsf, "fret": list(fret), "context": list(context)}


GOOD = [part("ASSUME 0", ["assumptions 0"]),
        part("ASSERT 0", ["guarantees 0"]),
        part("ASSERT 1", ["guarantees 1"], ["ASSERT 0"]),
        part("GUARANTEE 0", ["guarantees 2"], ["ASSUME 0"])]


def raises(fn, text):
    try:
        fn()
    except ValueError as exc:
        assert text in str(exc), exc
        return
    raise AssertionError(f"no ValueError mentioning {text!r}")


def test_rebuild_folds_like_ltl():
    assert COMBINED == "(G F a) -> ((G((p) & (q))) & (F r))"
    assert C.rebuild({"ASSUME": [], "ASSERT": [], "GUARANTEE": ["x", "y", "z"]}) \
        == "((x) & (y)) & (z)"


def test_part_queries_wrap_asserts_and_contexts():
    q = C.part_queries(SECS, COMBINED, GOOD, FA, FG)
    assert q["part_1"] == ["G(p)", "(G p)"]
    assert q["part_2"] == ["((G(p))) -> (G(q))", "((G(p))) -> ((G q))"]
    assert q["part_3"] == ["((G F a)) -> (F r)", "((G F a)) -> ((F r))"]


def test_part_queries_reject_a_formula_they_do_not_rebuild():
    raises(lambda: C.part_queries(SECS, "G p", GOOD, FA, FG), "rebuild")


def test_part_queries_reject_a_circular_context():
    # phi1 = phi2 = p and psi1 = psi2 = true pass part by part under each
    # other's context, yet p is not true: contexts must name earlier parts.
    circular = [GOOD[0],
                part("ASSERT 0", ["guarantees 0"], ["ASSERT 1"]),
                part("ASSERT 1", ["guarantees 1"], ["ASSERT 0"]),
                GOOD[3]]
    raises(lambda: C.part_queries(SECS, COMBINED, circular, FA, FG),
           "not an earlier part")


def test_part_queries_reject_a_guarantee_context_on_an_assumption():
    bad = [GOOD[1], part("ASSUME 0", ["assumptions 0"], ["ASSERT 0"])] + GOOD[2:]
    raises(lambda: C.part_queries(SECS, COMBINED, bad, FA, FG), "context")


def test_part_queries_reject_mixed_sides():
    bad = [part("ASSUME 0", ["assumptions 0", "guarantees 0"])] + GOOD[2:]
    raises(lambda: C.part_queries(SECS, COMBINED, bad, FA, FG), "mixes")


def test_part_queries_need_exact_cover():
    raises(lambda: C.part_queries(SECS, COMBINED, GOOD[:3], FA, FG),
           "each TLSF conjunct")
    twice = GOOD[:3] + [part("GUARANTEE 0", ["guarantees 2", "guarantees 1"],
                             ["ASSUME 0"])]
    raises(lambda: C.part_queries(SECS, COMBINED, twice, FA, FG),
           "each requirement")


def test_verdict_needs_a_proof_and_no_refutation():
    def r(b, s):
        return {"black": b, "spot": s}
    assert C.verdict(r("timeout", "equivalent")) == "equivalent"
    assert C.verdict(r("different", "timeout")) == "different"
    assert C.verdict(r("equivalent", "different")) == "DISAGREE"
    assert C.verdict(r("timeout", "timeout")).startswith("undecided")
    assert C.verdict(None) == "unsolved"


def test_rename_touches_whole_atoms_only():
    m = {"go": "g_0", "g": "x"}
    assert C.rename("G(go -> F g) & go_on", m) == "G(g_0 -> F x) & go_on"
    assert C.atoms_of("G(a U b) & X true") == {"a", "b"}


def test_split_counts_a_900s_timeout_as_final():
    assert S.final({"black": "timeout", "spot": "equivalent"})
    assert S.final({"black": "timeout", "spot": "timeout", "timeout_s": 900})
    assert not S.final({"black": "timeout", "spot": "timeout", "timeout_s": 300})
    assert not S.final(None)


def write_report(tmp, queries, results):
    (tmp / "q.json").write_text(json.dumps(queries))
    (tmp / "r.jsonl").write_text("".join(json.dumps(r) + "\n" for r in results))


def result(spec, kind, pair, black, spot):
    return {"spec": spec, "kind": kind, "hash": C.qhash(*pair),
            "black": black, "spot": spot}


def test_report_classes():
    with tempfile.TemporaryDirectory() as t:
        tmp = Path(t)
        corpus, specs = tmp / "corpus", tmp / "specs"
        q = {}
        res = []
        # name: (queries with verdicts as (black, spot))
        cases = {
            "eq": {"strict": ("equivalent", "timeout")},
            "byparts": {"strict": ("timeout", "timeout"),
                        "part_0": ("timeout", "equivalent"),
                        "part_1": ("equivalent", "equivalent")},
            "badpart": {"strict": ("timeout", "timeout"),
                        "part_0": ("timeout", "timeout")},
            "notmin": {"strict": ("equivalent", "equivalent"),
                       "drop_guarantees_0": ("equivalent", "timeout")},
            "dropopen": {"strict": ("equivalent", "equivalent"),
                         "drop_guarantees_0": ("timeout", "timeout")},
            "failed": {"strict": ("different", "timeout")},
        }
        for name, kinds in cases.items():
            (corpus / name).mkdir(parents=True)
            q[name] = {"queries": {}, "combos": [{}]}
            for kind, (b, s) in kinds.items():
                pair = [f"{name}-{kind}", "x"]
                q[name]["queries"][kind] = pair
                res.append(result(name, kind, pair, b, s))
        (corpus / "unrep").mkdir()
        (specs / "unrep").mkdir(parents=True)
        (specs / "unrep" / "unrepresentable.json").write_text(
            json.dumps({"conjunct": "GUARANTEE x", "reason": "r"}))
        write_report(tmp, q, res)
        args = type("Args", (), {"corpus": corpus, "specs": specs,
                                 "queries": tmp / "q.json",
                                 "results": tmp / "r.jsonl",
                                 "out": tmp / "out.csv"})
        C.report(args)
        rows = {ln.split(",")[0]: ln.split(",")[1]
                for ln in (tmp / "out.csv").read_text().splitlines()[1:]}
        assert rows == {"eq": "equivalent", "byparts": "equivalent-by-parts",
                        "badpart": "timed-out", "notmin": "not-minimal",
                        "dropopen": "timed-out", "failed": "failed",
                        "unrep": "unrepresentable"}, rows


def test_split_conjuncts_flattens_and_distributes_g():
    f = "((a) && (G ((b) && ((c) & (d))))) && (G ((e) -> (X (f && g))))"
    assert C.split_conjuncts(f) == ["a", "G(b)", "G(c)", "G(d)",
                                    "G ((e) -> (X (f && g)))"]
    assert C.split_conjuncts("(G F a)") == ["G F a"]


def test_lift_part_queries_need_exact_cover_and_earlier_contexts():
    target = "(G (a && b)) & (F c)"
    reqs = ["G a", "G b", "F c"]

    def lp(parts):
        return C.lift_part_queries("guarantee", target, reqs, "guarantees", parts)

    def p(src, fret, ctx=()):
        return {"source": src, "fret": [f"guarantees {i}" for i in fret],
                "context": list(ctx)}
    q = lp([p([0], [0]), p([1, 2], [1, 2], [0])])
    assert q["liftpart_guarantee_0"] == ["(G(a))", "(G a)"]
    assert q["liftpart_guarantee_1"] == ["((G(a))) -> ((G(b)) & (F c))",
                                         "((G(a))) -> ((G b) & (F c))"]
    raises(lambda: lp([p([0], [0], [1]), p([1, 2], [1, 2])]), "earlier part")
    raises(lambda: lp([p([0], [0]), p([1], [1, 2])]), "conjunct")
    raises(lambda: lp([p([0], [0]), p([1, 2], [1])]), "requirement")
    bad = [{"source": [0, 1, 2], "fret": ["assumptions 0"], "context": []}]
    raises(lambda: lp(bad), "not in guarantees")


def test_report_settles_a_lift_query_by_parts():
    with tempfile.TemporaryDirectory() as t:
        tmp = Path(t)
        corpus, specs = tmp / "corpus", tmp / "specs"
        verdicts = {
            "lp": {"lift_guarantee": ("timeout", "timeout"),
                   "liftpart_guarantee_0": ("equivalent", "timeout")},
            "lpopen": {"lift_guarantee": ("timeout", "timeout"),
                       "liftpart_guarantee_0": ("timeout", "timeout")},
            "lpwrong": {"lift_guarantee": ("different", "timeout"),
                        "liftpart_guarantee_0": ("equivalent", "timeout")},
        }
        q, res = {}, []
        for name, kinds in verdicts.items():
            (corpus / name).mkdir(parents=True)
            kinds = {"strict": ("different", "different"),
                     "lift_orig": ("equivalent", "equivalent"),
                     "lift_assume": ("equivalent", "equivalent"), **kinds}
            q[name] = {"queries": {}}
            for kind, (b, s) in kinds.items():
                pair = [f"{name}-{kind}", "x"]
                q[name]["queries"][kind] = pair
                res.append(result(name, kind, pair, b, s))
        write_report(tmp, q, res)
        args = type("Args", (), {"corpus": corpus, "specs": specs,
                                 "queries": tmp / "q.json",
                                 "results": tmp / "r.jsonl",
                                 "out": tmp / "out.csv"})
        C.report(args)
        rows = {ln.split(",")[0]: ln.split(",")[1]
                for ln in (tmp / "out.csv").read_text().splitlines()[1:]}
        assert rows == {"lp": "equivalent-by-parts", "lpopen": "timed-out",
                        "lpwrong": "failed"}, rows


# One instance per arbiter family, including the second variants.
FAMILY_SAMPLES = (
    "simple-arbiter-unreal1-pb-2-1-pe", "simple-arbiter-unreal2-pb-2-pe",
    "round-robin-arbiter-unreal1-pb-2-1-pe",
    "full-arbiter-unreal1-pb-2-1-pe", "full-arbiter-unreal2-pb-2-pe",
    "prioritized-arbiter-unreal1-pb-2-10-pe",
)


def test_generators_reproduce_the_tracked_translations():
    files = ("spec.json", "atoms.json", "combos.json", "notes.md", "parts.json")
    with tempfile.TemporaryDirectory() as t:
        out = Path(t)
        for name in FAMILY_SAMPLES:
            text = (CORPUS / name / "spec.tlsf").read_text()
            A.translate(out, name, text)
            spec = json.loads((out / name / "spec.json").read_text())
            parts = P.parts_for(name, text, spec)
            (out / name / "parts.json").write_text(
                json.dumps({"parts": parts}, indent=1) + "\n")
            for f in files:
                tracked, made = SPECS / name / f, out / name / f
                assert tracked.is_file() == made.is_file(), (name, f)
                if tracked.is_file():
                    assert tracked.read_text() == made.read_text(), (name, f)


def test_parts_give_the_pair_rule_the_mutex_context():
    name = "simple-arbiter-unreal2-pb-2-pe"
    spec = json.loads((SPECS / name / "spec.json").read_text())
    parts = P.parts_for(name, (CORPUS / name / "spec.tlsf").read_text(), spec)
    mutex = next(p["tlsf"] for p in parts if p["fret"] == ["guarantees 0"])
    ctx = [p["context"] for p in parts if p["context"]]
    assert ctx and all(c == [mutex] for c in ctx), parts
    # Parts with a context come after the part they name.
    order = [p["tlsf"] for p in parts]
    assert all(order.index(c[0]) < order.index(p["tlsf"])
               for p in parts for c in [p["context"]] if c)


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
