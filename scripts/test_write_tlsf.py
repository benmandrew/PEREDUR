#!/usr/bin/env python3
"""Tests for write_tlsf.py over synthetic `ltl` listings.

No pytest dependency: run it directly (``python3 scripts/test_write_tlsf.py``)
and it exits non-zero on the first failure. Nothing here needs a build: the
listings below are shaped as `ltl` prints a FRETISH and a PSP specification.
When `build-release/ltl` exists, the written files are also read back through
it, which solves nothing.
"""

import json
import subprocess
import sys
import tempfile
from pathlib import Path

import seed_corpus
import write_tlsf as W  # noqa: E402


def check(got, want, msg):
    if got != want:
        print(f"FAIL: {msg}\n  got:  {got!r}\n  want: {want!r}")
        sys.exit(1)


def rejects(fn, fragment, msg):
    try:
        fn()
    except W.WriteError as e:
        check(fragment in str(e), True, f"{msg}: {e}")
        return
    print(f"FAIL: {msg}: no error")
    sys.exit(1)


FRETISH_LISTING = """\
  [assumption] whenever true C shall eventually satisfy !(Fault)
    LTL: G((true) -> F(!(Fault)))
  [guarantee] whenever req C shall immediately satisfy Busy
    LTL: G((req) -> (Busy))
  [guarantee] Fixed: (a) U (Busy)
    LTL: (a) U (Busy)
"""

PSP_LISTING = """\
  [assumption] Globally, it is always the case that if req holds, then ack \
eventually holds.
    LTL: G(req -> F(ack))
  [guarantee] Globally, it is always the case that false holds.
    LTL: G(false)
  [guarantee] Fixed: G((req) -> (X(ack))).
    LTL: G((req) -> (X(ack)))
"""

# --- reading ltl's listing ---------------------------------------------------

a, g = W.parse_ltl_output(FRETISH_LISTING)
check([r.ltl for r in a], ["G((true) -> F(!(Fault)))"], "one assumption")
check([r.ltl for r in g], ["G((req) -> (Busy))", "(a) U (Busy)"],
      "guarantees in order, the fixed entry among them")
check(g[1].sentence, "Fixed: (a) U (Busy)", "the sentence is kept")
rejects(lambda: W.parse_ltl_output("  [guarantee] x\n"), "ends inside",
        "a requirement with no LTL line is rejected")
rejects(lambda: W.parse_ltl_output("    LTL: a\n"), "no requirement",
        "an LTL line with no requirement is rejected")

# --- environment signals -----------------------------------------------------

check(W.environment_signals({"in_atoms": ["a"], "out_atoms": ["b"],
                             "modes": ["m", "a", "b"]}), ["a", "m"],
      "a mode that is not an atom is an input, after the atoms")
check(W.environment_signals({"in_atoms": ["a"], "out_atoms": []}), ["a"],
      "no modes")

# --- renaming ----------------------------------------------------------------

check(W.tlsf_names(["req", "Fault"], ["Busy", "ok"]), {"Fault": "fault"},
      "an uppercase input is lower-cased; an uppercase output is safe")
check(W.tlsf_names(["a"], ["Fail", "Gate", "X_1", "F1", "Up"]),
      {"Fail": "a_Fail", "Gate": "a_Gate", "X_1": "a_X_1"},
      "F, G or X before a letter or _ is prefixed; before a digit it is safe")
check(W.tlsf_names(["x"], ["F", "U", "W", "true", "MAIN", "GUARANTEE"]),
      {"F": "a_F", "U": "a_U", "W": "a_W", "true": "a_true",
       "MAIN": "a_MAIN", "GUARANTEE": "a_GUARANTEE"},
      "operators, constants and section names are prefixed")
check(W.tlsf_names(["Ab", "ab"], []), {"Ab": "ab_"},
      "a renamed name never takes another atom's")
check(W.tlsf_names(["Ab", "AB"], []), {"Ab": "ab", "AB": "ab_"},
      "nor another renamed atom's")
check(W.tlsf_names([], ["a_F", "F"]), {"F": "a_F_"},
      "nor a name that already has the prefix")

# --- rewriting formulas ------------------------------------------------------

atoms = {"req", "Fault", "Busy", "a"}
names = W.tlsf_names(["req", "Fault"], ["Busy", "a"])
check(W.rewrite("G((true) -> F(!(Fault)))", atoms, names, True),
      "G((true) -> F(!(fault)))", "atoms renamed, operators kept")
check(W.rewrite("((a) & (req)) | (Busy)", atoms, names, True),
      "((a) && (req)) || (Busy)", "TLSF doubles & and |")
check(W.rewrite("((a) & (req)) | (Busy)", atoms, names, False),
      "((a) & (req)) | (Busy)", "Spot keeps them single")
check(W.rewrite("G(req -> F ack)", {"req", "ack"}, {}, True),
      "G(req -> F ack)", "an operator before a bare atom keeps a space")
check(W.rewrite("(a) <-> (X(a))", {"a"}, {}, True), "(a) <-> (X(a))",
      "<-> and X")

# Atoms that spell operators: the grammar tells them apart.
ops = {"F", "U", "X", "a"}
ren = W.tlsf_names([], ["F", "U", "X", "a"])
check(W.rewrite("F(F) U (U)", ops, ren, True), "F(a_F) U (a_U)",
      "F before an operand is the operator, F in an operand the atom")
check(W.rewrite("(X) & (X(a))", ops, ren, True), "(a_X) && (X(a))",
      "X alone is the atom, X before ( the operator")
check(W.rewrite("U U a", ops, ren, True), "a_U U a",
      "U after an operand is the operator, U at the start the atom")

rejects(lambda: W.rewrite("G(b)", {"a"}, {}, True), "undeclared",
        "an undeclared name is rejected")
rejects(lambda: W.rewrite("X[2](a)", {"a"}, {}, True), "bounded",
        "a bounded operator is rejected")
rejects(lambda: W.rewrite("a ^ b", {"a", "b"}, {}, True), "cannot read",
        "an operator the printer never writes is rejected")

check(W.combined([], ["g1", "g2"]), "(g1) & (g2)",
      "no assumptions: the guarantees alone")
check(W.combined(["a1"], ["g1"]), "((a1)) -> ((g1))",
      "assumptions imply guarantees")
check(W.combined(["a1"], []), "((a1)) -> (true)", "no guarantees")

# --- the written file --------------------------------------------------------

with tempfile.TemporaryDirectory() as d:
    spec = Path(d) / "spec.json"
    spec.write_text(json.dumps({
        "assumptions": [{"condition": "true"}],
        "guarantees": [{"condition": "req"}, {"fixed": "a U Busy"}],
        "in_atoms": ["req", "Fault"], "out_atoms": ["Busy", "a"]}))
    source = W.load_source(spec, FRETISH_LISTING)
    text = W.write_tlsf(source, "demo")
    sections = seed_corpus.tlsf_sections(text)
    check(sections["ASSUME"], ["G((true) -> F(!(fault)))"],
          "each assumption is one ASSUME item")
    check(sections["GUARANTEE"],
          ["G((req) -> (Busy))", "(a) U (Busy)"],
          "each guarantee, the fixed one too, is one GUARANTEE item")
    check([sections[s] for s in ("INITIALLY", "PRESET", "REQUIRE",
                                 "ASSERT")], [[], [], [], []],
          "nothing else is written")
    check("// Renamed: Fault -> fault" in text, True,
          "the renaming is recorded")
    check("SEMANTICS:   Mealy" in text and "TARGET:      Mealy" in text,
          True, "Mealy, as realize reads both languages")
    inputs = text.split("INPUTS {")[1].split("}")[0].split()
    check(inputs, ["req;", "fault;"], "inputs renamed, in source order")
    want, _ = W.source_ltl(source)
    check(want, "((G((true) -> F(!(fault))))) -> ((G((req) -> (Busy))) & "
          "((a) U (Busy)))", "the source's lowering over the new names")

    spec.write_text(json.dumps({"assumptions": [], "guarantees": [{}],
                                "in_atoms": [], "out_atoms": []}))
    rejects(lambda: W.load_source(spec, FRETISH_LISTING), "assumptions",
            "more requirements in ltl's listing than in the file is rejected")
    spec.write_text(json.dumps({
        "assumptions": [{"condition": "true"}, {"condition": "true"}],
        "guarantees": [{"condition": "req"}, {"fixed": "a U Busy"}],
        "in_atoms": ["req", "Fault"], "out_atoms": ["Busy", "a"]}))
    check(len(W.load_source(spec, FRETISH_LISTING).assumptions), 1,
          "a duplicate the loader dropped is not written")

    psp = Path(d) / "demo.psp"
    psp.write_text(json.dumps({
        "assumptions": [{"pattern": "response", "p": "req", "s": "ack"}],
        "guarantees": [{"pattern": "universality", "s": "false"},
                       {"fixed": "G(req -> X ack)"}],
        "in_atoms": ["req"], "out_atoms": ["ack"]}))
    text = W.write_tlsf(W.load_source(psp, PSP_LISTING), W.title_of(psp))
    check(seed_corpus.tlsf_sections(text)["GUARANTEE"],
          ["G(false)", "G((req) -> (X(ack)))"],
          "a PSP guarantee, and a PSP fixed entry as one item")
    check('TITLE:       "demo"' in text, True, "a .psp file's title")
    check(W.beside(Path("examples/rad/spec.json")),
          Path("examples/rad/tlsf/spec.tlsf"),
          "a subject's TLSF goes in tlsf/, out of lint-ideals' way")
    check(W.beside(Path("specs/x.psp")), Path("specs/x.tlsf"),
          "a flat .psp's beside it")
    check(W.title_of(Path("examples/rad/spec.json")), "rad",
          "a spec.json's title is its directory")

    # Read back through the engine's own TLSF parser when it is built.
    ltl = W.REPO_ROOT / "build-release" / "ltl"
    if ltl.exists():
        out = Path(d) / "demo.tlsf"
        out.write_text(text)
        got = subprocess.run([str(ltl), str(out)], capture_output=True,
                             text=True, check=False)
        check(got.returncode, 0, f"ltl reads the written file: {got.stderr}")
        check("combined LTL: (G((req) -> (F(ack)))) -> "
              "((G(false)) & (G((req) -> (X(ack)))))"
              in got.stdout, True, f"and lowers it as the source: {got.stdout}")

print("ok: all TLSF writer checks pass")
