#!/usr/bin/env python3
"""Tests for seed_corpus.py's Spectra pieces.

No pytest dependency: run it directly (``python3 scripts/test_seed_corpus.py``)
and it exits non-zero on the first failure. It needs no build: the guarantee
count and the singles work on the source text, and ``ltl`` is not run.
"""

import json
import os
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))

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
    # Every tracked subject's imports resolve, and match what the merge
    # would write.
    root = REPO / "examples" / "spectra-seeded" / "subjects"
    if not root.is_dir():
        return
    for d in sorted(root.iterdir()):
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


def main():
    test_blank_keeps_offsets()
    test_count_and_singles()
    test_ltl_sections()
    test_vendored_bases()
    test_lang_row()
    test_rehome_imports()
    test_tracked_imports()
    print("seed_corpus: all tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
