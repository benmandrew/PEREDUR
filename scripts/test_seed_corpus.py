#!/usr/bin/env python3
"""Tests for seed_corpus.py's Spectra and FRETISH pieces, and for the FRETISH
faults of fretish_seeding.py.

No pytest dependency: run it directly (``python3 scripts/test_seed_corpus.py``)
and it exits non-zero on the first failure. It needs no build: the guarantee
count and the singles work on the source text, the FRETISH faults are drawn
in Python, and ``ltl`` is not run. With
``sample-mutants`` built (``python3 scripts/test_seed_corpus.py [BUILD]``,
default ``build``) it also checks that an ``--assumptions-only`` draw never
drops an assumption it has edited.
"""

import argparse
import csv
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))

import fretish_seeding as FS  # noqa: E402
import seed_corpus as S  # noqa: E402

REPO = Path(__file__).resolve().parents[1]

SPEC = """import "../patterns/DwyerPatterns.spectra"
module m
env boolean req; // a gar; in a comment
sys boolean grant;
define busy := grant;
monitor boolean seen { !seen; G next(seen) <-> (seen | req); }
/* gar G req; is commented out */
asm ini !req;
gar first: ini !grant;
-- gar G grant; also a comment
guarantee G req -> next(grant);
asm GF !req;
gar GF busy;
"""


def check(got, want, msg):
    if got != want:
        print(f"FAIL: {msg}\n  got:  {got!r}\n  want: {want!r}")
        sys.exit(1)


def test_blank_keeps_offsets():
    blank = S.spectra_blank(SPEC)
    check(len(blank), len(SPEC), "blank: offsets kept")
    check(blank.count("\n"), SPEC.count("\n"), "blank: line breaks kept")
    check("in a comment" in blank, False, "blank: // comment")
    check("commented out" in blank, False, "blank: /* */ comment")
    check("also a comment" in blank, False, "blank: -- comment")
    check("DwyerPatterns" in blank, False, "blank: strings")


def test_count_and_singles():
    kinds = [g for g, _, _ in S.spectra_constraints(SPEC)]
    check(kinds, [False, True, True, False, True], "constraints: asm and gar")
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "spec.spectra"
        path.write_text(SPEC)
        check(S.spectra_guarantees(path, None, 0, []), 3, "count: gar only")
        singles = S.spectra_singles(path, Path(tmp))
        check(len(singles), 3, "singles: one a guarantee")
        kept = ["gar first: ini !grant;", "guarantee G req -> next(grant);",
                "gar GF busy;"]
        for single, gar in zip(singles, kept):
            text = single.read_text()
            others = [g for g in kept if g != gar]
            check(gar in text and not any(g in text for g in others), True,
                  f"singles: {single.name} keeps {gar} alone")
            for keep in ("asm ini !req;", "asm GF !req;", "monitor boolean",
                         "define busy", "/* gar G req;", "import"):
                check(keep in text, True, f"singles: {keep} kept")
            check(S.spectra_guarantees(single, None, 0, []), 1,
                  "singles: one guarantee left")


def test_ltl_sections():
    out = ("  INITIALLY:\n    !e_req\n  ASSERT:\n    e_req -> X s_grant\n"
           "  GUARANTEE:\n    G F s_grant\n  combined LTL: x\n")
    secs = S.ltl_sections(out)
    check(secs["ASSERT"], ["e_req -> X s_grant"], "sections: ASSERT")
    check(secs["GUARANTEE"], ["G F s_grant"], "sections: GUARANTEE")
    check(secs["REQUIRE"], [], "sections: an absent one")


def test_vendored_bases():
    # Each vendored realisable base reads, and its singles hold one gar each.
    root = REPO / "examples" / "spectra-syntech" / "SYNTECH17" / \
        "all_realizable"
    for name in ("SimpleVehicle_VehicleSpec_21", "roboticarm_Robot_225",
                 "ParkingModule_ParkingSpec_168"):
        path = root / f"{name}.spectra"
        n = S.spectra_guarantees(path, None, 0, [])
        check(n >= 2, True, f"vendored: {name} has guarantees")
        with tempfile.TemporaryDirectory() as tmp:
            for single in S.spectra_singles(path, Path(tmp)):
                check(S.spectra_guarantees(single, None, 0, []), 1,
                      f"vendored: {single.name} of {name}")


def test_rehome_imports():
    # A copy's import names the base's library from the copy's directory,
    # and an import inside a comment is left alone.
    base = REPO / "examples" / "spectra-syntech" / "SYNTECH17" / \
        "all_realizable" / "SimpleVehicle_VehicleSpec_21.spectra"
    library = (REPO / "examples" / "spectra-syntech" / "SYNTECH17" /
               "patterns" / "DwyerPatterns.spectra").resolve()
    with tempfile.TemporaryDirectory() as tmp:
        copy = Path(tmp) / "a" / "b" / "spec.spectra"
        copy.parent.mkdir(parents=True)
        copy.write_text("// import \"x.spectra\"\n" + base.read_text())
        S.spectra_rehome_imports(copy, base)
        text = copy.read_text()
        check(text.startswith('// import "x.spectra"\n'), True,
              "rehome: a commented import is kept")
        paths = [p for _, _, p in S.spectra_imports(text)]
        check(len(paths), 1, "rehome: one import")
        check((copy.parent / paths[0]).resolve(), library,
              "rehome: the import names the library")
        before = text
        S.spectra_rehome_imports(copy, base)
        check(copy.read_text(), before, "rehome: a second pass is a no-op")


def test_tracked_imports():
    # Every tracked subject's imports, in both Spectra strata, resolve and
    # match what the merge would write.
    dirs = []
    for stratum in ("spectra-seeded", "spectra-assumption-seeded"):
        root = REPO / "examples" / stratum / "subjects"
        if root.is_dir():
            dirs += sorted(root.iterdir())
    for d in dirs:
        root = d.parent
        base = REPO / json.loads((d / "seed.json").read_text())["base_path"]
        for f in (d / "spec.spectra", d / "fixes" / "base.spectra"):
            want = [os.path.relpath((base.parent / p).resolve(), f.parent)
                    for _, _, p in S.spectra_imports(base.read_text())]
            got = [p for _, _, p in S.spectra_imports(f.read_text())]
            check(got, want, f"tracked: {f.relative_to(root)}'s imports")
            for p in got:
                check((f.parent / p).is_file(), True,
                      f"tracked: {f.relative_to(root)} imports {p}")


def test_lang_row():
    lang = S.LANGS["spectra"]
    check((lang.ext, lang.per_base, lang.min_guarantees, lang.atom_prefix),
          ("spectra", 15, 2, ""), "lang: the Spectra row")
    check(len({row.seed for row in S.LANGS.values()}), len(S.LANGS),
          "lang: each language its own seed")
    check(S.ASSUMPTIONS_ONLY_SEED in {row.seed for row in S.LANGS.values()},
          False, "lang: the assumption stratum its own seed")


def test_assumptions_only():
    lang = S.LANGS["spectra"]
    args = argparse.Namespace(assumptions_only=True, edit_sizes="2,3,4",
                              per_base=15)
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "spec.spectra"
        path.write_text(SPEC)
        check(S.spectra_assumptions(path), 2, "assumptions: asm counted")
        check(S.assumption_skip(args, "b", path), None,
              "assumptions: a base with an asm is seeded")
        bare = Path(tmp) / "bare.spectra"
        bare.write_text("\n".join(ln for ln in SPEC.splitlines()
                                  if not ln.startswith("asm")) + "\n")
        check(S.spectra_assumptions(bare), 0, "assumptions: none left")
        check(S.assumption_skip(args, "b", bare), "b: no assumptions, skipped",
              "assumptions: a base without an asm is skipped")
        cmd = S.sampler_command(args, lang, Path("sm"), path, Path("c"), 7)
        check(cmd[:4], [Path("sm"), path, "--spectra-seeded",
                        "--assumptions-only"],
              "assumptions: the flag reaches sample-mutants")
        args.assumptions_only = False
        check(S.assumption_skip(args, "b", bare), None,
              "assumptions: no skip without the flag")
        check(S.sampler_command(args, lang, Path("sm"), path, Path("c"), 7),
              [Path("sm"), path, "--spectra-seeded", "--out", Path("c"),
               "--edit-sizes", "2,3,4", "--max", "15", "--seed", "7"],
              "assumptions: the guarantee run is unchanged")
    out = subprocess.run([sys.executable, str(Path(__file__).parent /
                                              "seed_corpus.py"),
                          "--lang", "tlsf", "--assumptions-only"],
                         capture_output=True, text=True, timeout=60,
                         check=False)
    check((out.returncode, "needs --lang spectra" in out.stderr), (2, True),
          "assumptions: refused for another language")
    out, work = S.default_dirs("spectra", False)
    a_out, a_work = S.default_dirs("spectra", True)
    check((out.name, work.name), ("spectra-seeded", "build-spectra-seeded"),
          "assumptions: the guarantee stratum's directories")
    check((a_out.name, a_work.name),
          ("spectra-assumption-seeded", "build-spectra-assumption-seeded"),
          "assumptions: the stratum's own directories")
    check(a_out.parent, out.parent, "assumptions: --out beside the corpus")


TWO_ASM = """module two
env boolean req;
env boolean cancel;
sys boolean grant;
asm G req -> next(!req | cancel);
asm GF req | cancel;
gar G req -> next(grant);
gar GF grant;
"""


def test_no_drop_after_an_edit(build: Path):
    """In an --assumptions-only draw over two assumptions, no candidate
    edits a base slot in place and then drops it, and once a base slot is
    dropped no later step names it: each step is labelled by its slot in
    the base."""
    sampler = build / "sample-mutants"
    if not sampler.is_file():
        print(f"seed_corpus: {sampler} not built, edit-then-drop skipped")
        return
    drops = 0
    with tempfile.TemporaryDirectory() as tmp:
        base = Path(tmp) / "two.spectra"
        base.write_text(TWO_ASM)
        for seed in range(1, 4):
            out = Path(tmp) / f"s{seed}"
            run = subprocess.run(
                [sampler, base, "--spectra-seeded", "--assumptions-only",
                 "--out", out, "--edit-sizes", "2,3,4", "--max", "40",
                 "--seed", str(seed)],
                capture_output=True, text=True, timeout=600, check=False)
            check(run.returncode, 0, f"no drop: sample-mutants seed {seed}")
            with (out / "index.tsv").open() as fh:
                rows = list(csv.DictReader(fh, delimiter="\t"))
            check(bool(rows), True, f"no drop: seed {seed} draws candidates")
            for r in rows:
                steps = list(zip(r["slots"].split(" ;; "),
                                 r["edits"].split(",")))
                edited, dropped = set(), set()
                for slot, edit in steps:
                    check(slot in dropped, False,
                          f"base slots: {r['file']} {r['slots']}")
                    if edit == "drop-assumption":
                        drops += 1
                        check(slot in edited, False,
                              f"no drop: {r['file']} {r['slots']} "
                              f"{r['edits']}")
                        dropped.add(slot)
                    else:
                        edited.add(slot)
    check(drops > 0, True, "no drop: the draw does drop unedited slots")


FRET = {
    "in_atoms": ["req", "cancel"],
    "out_atoms": ["grant", "busy"],
    "assumptions": [
        {"condition": "true", "condition-type": "continual",
         "response": "!(req & cancel)", "timing": {"type": "Immediately"}},
        {"condition": "req", "condition-type": "continual",
         "response": "!cancel", "timing": {"type": "Immediately"}},
    ],
    "guarantees": [
        {"condition": "req & !cancel", "condition-type": "trigger",
         "response": "grant", "timing": {"type": "WithinTicks", "ticks": 4}},
        {"condition": "true", "condition-type": "continual",
         "response": "busy -> (grant | !req)",
         "timing": {"type": "Immediately"}},
        {"fixed": "G(grant -> X !grant)"},
        {"condition": "cancel", "condition-type": "continual",
         "response": "!busy", "timing": {"type": "Eventually"},
         "weakenable": False},
    ],
}


def test_fretish_faults():
    spec = json.loads(json.dumps(FRET))
    check(FS.live_guarantees(spec), 2, "fretish: fixed and unweakenable "
          "guarantees do not count")
    check(FS.guarantee_faults(spec, 2), {}, "fretish: a fixed guarantee has "
          "no fault")
    check(FS.guarantee_faults(spec, 3), {}, "fretish: an unweakenable "
          "guarantee has no fault")
    g0 = FS.guarantee_faults(spec, 0)
    check(sorted(g0), sorted(["tighten-within", "continual",
                              "widen-condition", "conjoin-output",
                              "conflict-output", "swap-signal",
                              "flip-literal"]), "fretish: slot 0's classes")
    check([f["timing"] for f in g0["tighten-within"]],
          [{"type": "WithinTicks", "ticks": 1},
           {"type": "WithinTicks", "ticks": 2}, {"type": "Immediately"}],
          "fretish: within 4 tightens to 1, 2 or immediately")
    check(len(g0["flip-literal"]), 3, "fretish: one flip per atom "
          "occurrence")
    check([f["response"] for f in g0["conflict-output"]],
          ["(grant) & (busy)"], "fretish: conflict-output negates another "
          "guarantee's output literal")
    g1 = FS.guarantee_faults(spec, 1)
    check(g1["reverse-implication"][0]["response"],
          "((grant) | (!(req))) -> (busy)", "fretish: reverse-implication")
    check(sorted(f["response"] for f in g1["drop-disjunct"]),
          ["(busy) -> (!(req))", "(busy) -> (grant)"],
          "fretish: drop-disjunct keeps the guard")
    for faults in list(g0.values()) + list(g1.values()):
        keys = [json.dumps(f, sort_keys=True) for f in faults]
        check(len(keys), len(set(keys)), "fretish: faults are distinct")
    check(spec, FRET, "fretish: listing faults leaves the spec alone")


def test_fretish_candidates():
    with tempfile.TemporaryDirectory() as tmp:
        base = Path(tmp) / "base.json"
        base.write_text(json.dumps(FRET))
        a, b = Path(tmp) / "a", Path(tmp) / "b"
        n = FS.write_candidates(base, a, [2, 3, 4], 40, 7)
        FS.write_candidates(base, b, [2, 3, 4], 40, 7)
        check(n, 40, "fretish: 40 candidates drawn")
        check((a / "index.tsv").read_text(), (b / "index.tsv").read_text(),
              "fretish: one seed, one draw")
        with (a / "index.tsv").open() as fh:
            rows = list(csv.DictReader(fh, delimiter="\t"))
        check(list(rows[0]), ["file", "slots", "edits", "rule", "before",
                              "after"], "fretish: sample-mutants's columns")
        texts = {json.dumps(FRET, sort_keys=True)}
        drops = 0
        for r in rows:
            m = json.loads((a / r["file"]).read_text())
            texts.add(json.dumps(m, sort_keys=True))
            edits = r["edits"].split(",")
            slots = r["slots"].split(" ;; ")
            check(len(edits) in (2, 3, 4) and len(slots) == len(edits), True,
                  f"fretish: {r['file']} has 2 to 4 steps")
            check(m["guarantees"][2:], FRET["guarantees"][2:],
                  f"fretish: {r['file']} keeps the fixed and unweakenable")
            dropped = [s for s, e in zip(slots, edits)
                       if e == "drop-assumption"]
            drops += len(dropped)
            check(len(dropped), len(set(dropped)),
                  f"fretish: {r['file']} drops a base slot once")
            check(len(m["assumptions"]), 2 - len(dropped),
                  f"fretish: {r['file']} drops its assumptions")
            check(all(s.startswith(("guarantee[", "assumption["))
                      for s in slots), True, f"fretish: {r['file']}'s slots")
            check(r["rule"], "stronger" if all(
                e in FS.STRONGER or e == "drop-assumption" for e in edits)
                else "sideways", f"fretish: {r['file']}'s rule")
        check(len(texts), n + 1, "fretish: no candidate repeats the base or "
              "another")
        check(drops > 0, True, "fretish: some step drops an assumption")


def test_fretish_lang():
    lang = S.LANGS["fretish"]
    check((lang.ext, lang.per_base, lang.min_guarantees, lang.atom_prefix),
          ("json", 15, 2, ""), "lang: the FRETISH row")
    check(S.LANGS["psp"].per_base, 15, "lang: PSP takes 15 a base")
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "spec.json"
        path.write_text(json.dumps(FRET))
        check(lang.guarantees(path, None, 0, []), 2,
              "fretish: the live guarantees")
        singles = lang.singles(path, Path(tmp))
        check(len(singles), 2, "fretish: one single a live guarantee")
        for single, want in zip(singles, FRET["guarantees"][:2]):
            got = json.loads(single.read_text())
            check(got["guarantees"], [want], f"fretish: {single.name}")
            check(got["assumptions"], FRET["assumptions"],
                  f"fretish: {single.name} keeps the assumptions")
    out, work = S.default_dirs("fretish", False)
    check((out.name, work.name), ("fretish-seeded", "build-fretish-seeded"),
          "fretish: the corpus's directories")


def test_tracked_bases():
    # Every base of a tracked FRETISH or PSP corpus reads and is in range.
    for lang in ("fretish", "psp"):
        path = REPO / "examples" / f"{lang}-seeded" / "bases.tsv"
        if not path.is_file():
            continue
        row = S.LANGS[lang]
        for b in S.read_bases(path):
            n = FS.live_guarantees(json.loads((REPO / b["path"]).read_text()))
            check(row.min_guarantees <= n <= 20, True,
                  f"bases: {b['id']} has {n} {lang} guarantees")


def main():
    build = Path(sys.argv[1]) if len(sys.argv) > 1 else REPO / "build"
    test_blank_keeps_offsets()
    test_count_and_singles()
    test_ltl_sections()
    test_vendored_bases()
    test_lang_row()
    test_assumptions_only()
    test_no_drop_after_an_edit(build)
    test_rehome_imports()
    test_tracked_imports()
    test_fretish_faults()
    test_fretish_candidates()
    test_fretish_lang()
    test_tracked_bases()
    print("seed_corpus: all tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
