#!/usr/bin/env python3
"""Tests for import_spectra.py over small inline Spectra snippets.

No pytest dependency: run it directly (``python3 scripts/test_import_spectra.py``)
and it exits non-zero on a failure. pytest also collects the ``test_``
functions. Nothing here reads the spectra-specs checkout or runs ltlsynt; the
one Spot check is skipped when ``ltlfilt`` is not on the path.
"""

import itertools
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import import_spectra as I  # noqa: E402

HEADER = """import "../patterns/DwyerPatterns.spectra"
module Snippet
"""


def spec(body):
    return I.import_spec(HEADER + body, "snippet.spectra", "c0ffee")


def entries(s, section):
    return [e for e in s[section] if e.get("kind") != "domain"]


def ltls(s, section):
    return [e["ltl"] for e in entries(s, section)]


def raises(body, cls, text):
    try:
        spec(body)
    except cls as exc:
        assert text in str(exc), f"{text!r} not in {exc!r}"
        return
    raise AssertionError(f"no {cls.__name__} for {body!r}")


def lowering(body):
    return I.Lowering(I.parse(HEADER + body))


def evaluate(low, expr):
    node = I.Parser(I.tokenize(expr)).expr()
    return low.eval(node, 0, {})


def truth(f, a, env):
    """The value of formula a under env, a map from atom to bool."""
    node = f.nodes[a]
    op = node[0]
    if op == "T":
        return True
    if op == "F":
        return False
    if op == "ap":
        assert node[2] == 0, "a temporal atom in a propositional check"
        return env[node[1]]
    if op == "not":
        return not truth(f, node[1], env)
    if op == "and":
        return all(truth(f, b, env) for b in node[1])
    if op == "or":
        return any(truth(f, b, env) for b in node[1])
    if op == "iff":
        return truth(f, node[1], env) == truth(f, node[2], env)
    return (not truth(f, node[1], env)) or truth(f, node[2], env)


def assignments(low, names):
    """Every value of the named integer variables, with the atom env that
    encodes it."""
    domains = []
    for name in names:
        var = low.vars[name]
        atoms, values = var.cells[()]
        domains.append([(v, {a: bool((code >> j) & 1)
                             for j, a in enumerate(atoms)})
                        for code, v in enumerate(values)])
    for combo in itertools.product(*domains):
        env = {}
        for _, bits in combo:
            env.update(bits)
        yield [v for v, _ in combo], env


def test_comments_are_stripped():
    text = "a /* b\n c */ d // e\n f -- g\n h"
    assert I.strip_comments(text).split() == ["a", "d", "f", "h"]
    assert I.strip_comments("x /*\n\n*/ y").count("\n") == 2


def test_declarations_and_kinds():
    s = spec("""
type Mode = {IDLE, RUN, STOP};
env boolean req;
env Int(0..5) level;
sys Mode mode;
sys boolean[2] grant;
aux boolean busy;
define on := mode = RUN;
asm named: G (req -> next(!req));
asm req = false;
gar GF on;
gar alwEv busy;
gar G grant[0] -> on;
weight w: -3 next(on);
""")
    assert s["in_atoms"] == ["e_req", "e_level__b0", "e_level__b1",
                             "e_level__b2"]
    assert s["out_atoms"] == ["s_mode__b0", "s_mode__b1", "s_grant__i0",
                              "s_grant__i1", "a_busy"]
    doms = [e for e in s["require"] if e["kind"] == "domain"]
    assert [(e["name"], e["ltl"]) for e in doms] == [
        ("domain:level", "!e_level__b2 | !e_level__b1")], doms
    sys_doms = [e for e in s["assert"] if e["kind"] == "domain"]
    assert [e["name"] for e in sys_doms] == ["domain:mode"]
    r = entries(s, "require")
    assert [(e["name"], e["kind"], e["ltl"]) for e in r] == [
        ("named", "safety", "e_req -> !X(e_req)")], r
    assert ltls(s, "initially") == ["!e_req"]
    assert ltls(s, "guarantee") == ["G(F(s_mode__b0 & !s_mode__b1))",
                                    "G(F(a_busy))"]
    assert ltls(s, "assert") == ["s_grant__i0 -> s_mode__b0 & !s_mode__b1"]
    assert s["preset"] == [] and s["assume"] == []
    assert s["commit"] == "c0ffee" and s["source"] == "snippet.spectra"


def test_atom_names_pass_the_screen():
    s = spec("""
env boolean Fail;
env boolean gate;
env Int(0..2) XPos;
sys boolean Go;
gar G (Fail | gate | XPos = 1 | Go);
""")
    unsafe = re.compile(r"^[FGX][A-Za-z_]")
    for a in s["in_atoms"] + s["out_atoms"]:
        assert not unsafe.match(a), a
    for a in s["in_atoms"]:
        assert a == a.lower(), a
    assert "e_fail" in s["in_atoms"] and "e_xpos__b1" in s["in_atoms"]


def test_patterns_are_their_ltl():
    s = spec("""
env boolean a;
env boolean b;
sys boolean c;
gar resp: pRespondsToS(a, c);
gar pHolds_afterQuntilR(c, a, b);
asm pBecomesTrue_betweenQandR(b, a, c);
""")
    g = s["guarantee"]
    assert [(e["ltl"], e["name"], e["kind"]) for e in g] == [
        ("G((e_a) -> F(s_c))", "resp", "pattern:pRespondsToS"),
        ("G(((e_a) & !(e_b)) -> ((s_c) W (e_b)))", None,
         "pattern:pHolds_afterQuntilR")], g
    assert ltls(s, "assume") == [
        "G(((e_a) & !(s_c) & F(s_c)) -> (!(s_c) U ((e_b) & !(s_c))))"]


def test_a_pattern_under_g_is_the_pattern():
    s = spec("""
env boolean a;
sys boolean c;
gar G (pRespondsToS(a, c));
""")
    assert ltls(s, "guarantee") == ["G((e_a) -> F(s_c))"]


def test_a_temporal_pattern_argument_is_kept():
    s = spec("""
env boolean a;
sys boolean c;
gar pRespondsToS(a, next(c));
""")
    assert ltls(s, "guarantee") == ["G((e_a) -> F(X(s_c)))"]


def test_prev_is_shifted_one_step():
    s = spec("""
env boolean a;
sys boolean b;
gar G (PREV(a) -> b);
gar G (PREV(!a) | b);
asm GF PREV(a);
gar PREV(a) | b;
""")
    # PREV is false at time 0, so the first step of the first constraint is
    # vacuous, and of the second and of the initial constraint it is `b`.
    assert ltls(s, "assert") == ["e_a -> X(s_b)", "!e_a | X(s_b)"]
    assert ltls(s, "preset") == ["s_b", "s_b"]
    assert ltls(s, "assume") == ["G(F(e_a))"]


def test_a_define_with_prev_is_shifted_at_every_use():
    """A define read from the cache still marks PREV at time 0, so a second
    constraint using it is shifted like the first."""
    s = spec("""
env boolean a;
sys boolean b;
define was := PREV(a);
gar G (was -> b);
gar G (was -> !b | a);
""")
    assert ltls(s, "assert") == ["e_a -> X(s_b)",
                                 "e_a -> !X(s_b) | X(e_a)"]
    assert s["preset"] == []


def test_an_assumption_drops_a_first_instance_reading_the_system():
    s = spec("""
env boolean e;
sys boolean s;
asm G (PREV(e) | s);
asm G (PREV(e) | e);
gar G (PREV(e) | s);
""")
    # PREV is false at time 0. The first assumption's time-0 instance reads
    # only `s`, which the system could falsify, so it is exempt: p_prev1 is
    # PREV(true), false only at time 0. Shifted, the assumption would read
    # `s` one step on, so it is kept unshifted with PREV(e) as p_prev0. The
    # second reads only the environment, stays shifted and keeps its
    # time-0 instance.
    assert s["in_atoms"] == ["e_e", "p_prev0", "p_prev1"]
    assert ltls(s, "require") == ["p_prev0 | s_s | !p_prev1",
                                  "e_e | X(e_e)",
                                  "X(p_prev0) <-> (e_e)", "X(p_prev1)"]
    assert ltls(s, "initially") == ["e_e", "!p_prev0", "!p_prev1"]
    assert ltls(s, "preset") == ["s_s"]
    assert ltls(s, "assert") == ["e_e | X(s_s)"]


def test_an_assumption_on_the_system_does_not_release_a_step_early():
    """Shifted, `asm G (PREV(e) -> s)` is REQUIRE `e -> X s`. The system
    breaks it on the move into a state where `!s`, and the strict semantics
    then releases ASSERT at the step before, so that move escapes `gar G
    next(s)`. Spectra checks that move, and so does the unshifted lowering:
    the system can never break the assumption, so `GF false` makes the
    specification unrealisable."""
    ltlsynt = shutil.which("ltlsynt")
    if ltlsynt is None:
        return
    s = spec("""
env boolean e;
sys boolean s;
asm G (PREV(e) -> s);
asm GF e;
gar G next(s);
gar GF false;
""")
    assert ltls(s, "require") == ["p_prev0 -> s_s",
                                  "X(p_prev0) <-> (e_e)"]
    shifted = dict(s, initially=[], in_atoms=["e_e"],
                   require=[{"ltl": "e_e -> X(s_s)", "name": None,
                             "kind": "safety"}])

    def verdict(x):
        res = subprocess.run(
            [ltlsynt, "--realizability", "--decompose=no",
             "-f", I.strict_ltl(x), "--ins=" + ",".join(x["in_atoms"]),
             "--outs=" + ",".join(x["out_atoms"])],
            capture_output=True, text=True, check=False)
        return res.stdout.strip()
    assert verdict(shifted) == "REALIZABLE"
    assert verdict(s) == "UNREALIZABLE"


def test_monitors_are_outputs_in_preset_and_assert():
    s = spec("""
env boolean sound;
monitor boolean clapped {
  !clapped;
  G sound <-> next(clapped) = !clapped;
}
""")
    assert s["out_atoms"] == ["m_clapped"]
    assert ltls(s, "preset") == ["!m_clapped"]
    assert ltls(s, "assert") == [
        "e_sound <-> (X(m_clapped) <-> !m_clapped)"]
    assert {e["kind"] for e in s["preset"] + s["assert"]} == {"monitor"}


def test_predicates_expand_by_name():
    s = spec("""
sys Int(0..3) m;
sys boolean up;
predicate step(boolean cond, Int(0..3) x, Int(0..2) d):
  cond <-> (next(x) = x + d - 1);
predicate stay(boolean cond) { cond -> next(m) = m }
gar G step(up, m, 2);
gar G stay(!up);
""")
    low = lowering("""
sys Int(0..3) m;
sys boolean up;
""")
    assert len(entries(s, "assert")) == 2
    assert "X(s_m__b0)" in s["assert"][0]["ltl"]
    assert low.vars["m"].cells[()][0] == ["s_m__b0", "s_m__b1"]


def test_integer_comparisons_match_python():
    low = lowering("""
env Int(0..5) x;
env Int(0..5) y;
env Int(2..4) z;
define k := 3;
""")
    f = low.f
    exprs = {
        "x < y": lambda x, y, z: x < y,
        "x >= y": lambda x, y, z: x >= y,
        "x = y": lambda x, y, z: x == y,
        "x != 3": lambda x, y, z: x != 3,
        "x <= k": lambda x, y, z: x <= 3,
        "x + 1 = y": lambda x, y, z: x + 1 == y,
        "y - x = 1": lambda x, y, z: y - x == 1,
        "-1 <= y - x & y - x <= 1": lambda x, y, z: abs(y - x) <= 1,
        "z > x": lambda x, y, z: z > x,
        "z = x - 1": lambda x, y, z: z == x - 1,
        "x * 2 = z + 2": lambda x, y, z: x * 2 == z + 2,
        "!(x < z | x > z)": lambda x, y, z: x == z,
    }
    for expr, expect in exprs.items():
        a = evaluate(low, expr)
        for (x, y, z), env in assignments(low, ["x", "y", "z"]):
            assert truth(f, a, env) == expect(x, y, z), (expr, x, y, z)


def test_enumerations_and_variable_indices():
    low = lowering("""
type Color = {RED, GREEN, BLUE};
env Color c;
env Color d;
env Int(0..2) i;
env boolean[3] lit;
""")
    f = low.f
    colors = ["RED", "GREEN", "BLUE"]
    for ci, di, ii in itertools.product(range(3), range(3), range(3)):
        env = {}
        for name, code in (("c", ci), ("d", di), ("i", ii)):
            atoms = low.vars[name].cells[()][0]
            env.update({a: bool((code >> j) & 1)
                        for j, a in enumerate(atoms)})
        lit = [True, False, True]
        env.update({f"e_lit__i{j}": lit[j] for j in range(3)})
        assert truth(f, evaluate(low, "c = d"), env) == (ci == di)
        assert truth(f, evaluate(low, "c != GREEN"), env) == \
            (colors[ci] != "GREEN")
        assert truth(f, evaluate(low, "lit[i]"), env) == lit[ii]
        # Enumerations are ordered by declaration, not by name.
        assert truth(f, evaluate(low, "c <= d"), env) == (ci <= di)
        assert truth(f, evaluate(low, "c > BLUE"), env) is False
        assert truth(f, evaluate(low, "GREEN < c"), env) == (ci == 2)
        assert truth(f, evaluate(low, "lit[2] & !lit[1]"), env)


def test_precedence_follows_spectra():
    low = lowering("""
env boolean a;
env boolean b;
env boolean c;
env Int(0..3) x;
""")
    f = low.f
    imp_iff = evaluate(low, "a -> b <-> c")
    for va, vb, vc in itertools.product([False, True], repeat=3):
        env = {"e_a": va, "e_b": vb, "e_c": vc}
        assert truth(f, imp_iff, env) == ((not va) or (vb == vc))
    assert f.show(evaluate(low, "a | b & c")) == "e_a | e_b & e_c"
    assert f.show(evaluate(low, "(a | b) & c")) == "(e_a | e_b) & e_c"
    assert f.show(evaluate(low, "a -> b -> c")) == "e_a -> (e_b -> e_c)"


def test_unsupported_constructs_are_named():
    raises("env boolean a;\nenv boolean b;\ngar G (next(a) SINCE b);",
           I.Unsupported, "SINCE over next or PREV")
    raises("env boolean a;\nenv boolean b;\ngar G (a SINCE PREV(b));",
           I.Unsupported, "SINCE over next or PREV")
    raises("env boolean a;\ncounter n(0..3) { n = 0; inc: a; }",
           I.Unsupported, "counter")
    raises("env boolean a;\ngar pattern05(a, a);", I.Unsupported,
           "library pattern pattern05")
    raises("env boolean a;\nsys boolean c;\ngar pRespondsToS(PREV(a), c);",
           I.Unsupported, "PREV inside a pattern argument")
    raises("env boolean a;\ngar G ONCE(next(a));", I.Unsupported, "ONCE")
    raises("env boolean a;\ngar G b;", I.SpectraError, "unknown name b")
    try:
        I.import_spec('import "Other.spectra"\nmodule M\nenv boolean a;')
    except I.Unsupported as exc:
        assert "Other.spectra" in str(exc)
    else:
        raise AssertionError("another import is accepted")


RESPONDS_TO = """
// a counter in a comment is not a counter
pattern answers(ask, reply) {
  var boolean done;
  done;
  G (next(done) iff (reply or done and !ask));
  GF (done);
}
"""


def test_local_responds_to_is_the_response_row():
    s = spec(RESPONDS_TO + """
env boolean a;
sys boolean c;
asm answers(a, !c);
gar named: answers(a, c);
gar G answers(a, next(c));
""")
    assert ltls(s, "assume") == ["G((e_a) -> F(!s_c))"]
    g = s["guarantee"]
    assert [(e["ltl"], e["name"], e["kind"]) for e in g] == [
        ("G((e_a) -> F(s_c))", "named", "pattern:answers"),
        ("G((e_a) -> F(X(s_c)))", None, "pattern:answers")], g
    assert s["out_atoms"] == ["s_c"]
    assert I.local_patterns(I.parse(I.RESPONDS_TO_TEXT)) == {
        "respondsTo": I.PATTERNS["pRespondsToS"]}


def test_other_local_patterns_are_unsupported():
    for change in [("GF (done);", ""),
                   ("  done;\n", "  !done;\n"),
                   ("done and !ask", "done and ask"),
                   ("(ask, reply)", "(ask, reply, more)")]:
        body = RESPONDS_TO.replace(*change)
        assert body != RESPONDS_TO, change
        raises(body + "env boolean a;\nsys boolean c;\n"
               "gar answers(a, c);", I.Unsupported, "local pattern answers")
    raises(RESPONDS_TO + "env boolean a;\nsys boolean c;\n"
           "gar G (answers(a, c) | c);", I.SpectraError,
           "pattern answers inside an expression")


def test_responds_to_body_equals_the_response_row():
    """The check behind `local_patterns`: the body, with `done` projected
    away, accepts exactly `G(ask -> F reply)`."""
    tools = [shutil.which(t) for t in ("ltl2tgba", "autfilt")]
    if None in tools:
        print("skipped: no ltl2tgba or autfilt")
        return
    ltl2tgba, autfilt = tools
    with tempfile.TemporaryDirectory() as tmp:
        body, row = Path(tmp) / "body.hoa", Path(tmp) / "row.hoa"
        aut = subprocess.run(
            [ltl2tgba, "-f", "d & G(X d <-> (r | (d & !a))) & GF d"],
            capture_output=True, text=True, check=True).stdout
        body.write_text(subprocess.run(
            [autfilt, "--remove-ap=d"], input=aut, capture_output=True,
            text=True, check=True).stdout)
        row.write_text(subprocess.run(
            [ltl2tgba, "-f", "G(a -> F r)"], capture_output=True, text=True,
            check=True).stdout)
        res = subprocess.run([autfilt, str(body), f"--equivalent-to={row}",
                              "-c"], capture_output=True, text=True,
                             check=False)
        assert res.stdout.strip() == "1", res


def test_since_is_an_input_defined_by_assumptions():
    s = spec("""
env boolean a;
env boolean b;
sys boolean c;
asm pRespondsToS(a SINCE b, c);
gar G ((a S b) -> c);
""")
    assert s["in_atoms"] == ["e_a", "e_b", "p_since0"]
    assert ltls(s, "assume") == ["G((e_b | e_a & p_since0) -> F(s_c))"]
    assert ltls(s, "initially") == ["!p_since0"]
    assert ltls(s, "require") == ["X(p_since0) <-> (e_b | e_a & p_since0)"]
    assert {e["kind"] for e in s["initially"] + s["require"]} == {"past"}
    assert ltls(s, "assert") == ["e_b | e_a & p_since0 -> s_c"]


def test_past_operators_follow_their_definitions():
    """Each operator, read through its SINCE atoms run by their definition,
    against the operator's definition over every trace of length 5."""
    low = lowering("env boolean a;\nenv boolean b;")
    f = low.f
    cases = {
        "a SINCE b": lambda a, b, t: any(
            b[s] and all(a[u] for u in range(s + 1, t + 1))
            for s in range(t + 1)),
        "ONCE b": lambda a, b, t: any(b[: t + 1]),
        "HISTORICALLY a": lambda a, b, t: all(a[: t + 1]),
        "a TRIGGERED b": lambda a, b, t: all(
            b[s] or any(a[u] for u in range(s + 1, t + 1))
            for s in range(t + 1)),
    }
    formulas = {text: evaluate(low, text) for text in cases}
    defs = {name: (a0, b0) for (a0, b0), name in low.since_atoms.items()}
    for trace in itertools.product([False, True], repeat=10):
        a, b = trace[:5], trace[5:]
        y = {name: False for name in defs}
        for t in range(5):
            env = {"e_a": a[t], "e_b": b[t]} | y
            for text, want in cases.items():
                got = truth(f, formulas[text], env)
                assert got == want(a, b, t), (text, a, b, t)
            y = {name: truth(f, f.disj([b0, f.conj([a0, f.ap(name)])]),
                             env) for name, (a0, b0) in defs.items()}


TLSF_BODY = """
env boolean a;
env Int(0..2) x;
sys boolean c;
asm !a;
asm G (a -> x = 1);
asm GF a;
gar c;
gar pRespondsToS(a, c);
gar G (c -> !a);
"""


def test_tlsf_document_and_strict_ltl():
    s = spec(TLSF_BODY)
    assert I.to_tlsf(s, "Snippet") == """INFO {
  TITLE:       "Snippet"
  DESCRIPTION: "snippet.spectra at spectra-specs c0ffee, imported by \
scripts/import_spectra.py"
  SEMANTICS:   Mealy,Strict
  TARGET:      Mealy
}

MAIN {
  INPUTS {
    e_a;
    e_x__b0;
    e_x__b1;
  }
  OUTPUTS {
    s_c;
  }
  INITIALLY {
    !e_a;
  }
  PRESET {
    s_c;
  }
  REQUIRE {
    !e_x__b1 || !e_x__b0;
    e_a -> e_x__b0 && !e_x__b1;
  }
  ASSUME {
    G(F(e_a));
  }
  ASSERT {
    s_c -> !e_a;
  }
  GUARANTEE {
    G((e_a) -> F(s_c));
  }
}
"""
    require = "(!e_x__b1 | !e_x__b0) & (e_a -> e_x__b0 & !e_x__b1)"
    assert I.strict_ltl(s) == (
        f"((!e_a)) -> ((s_c) & (((s_c -> !e_a)) W (!({require}))) & "
        f"(((G({require})) & (G(F(e_a)))) -> ((G((e_a) -> F(s_c))))))")


def test_constraints_go_to_their_sections():
    s = spec("""
env boolean a;
sys boolean b;
gar G (a -> b);
gar GF (b & !a);
gar G (a -> next(b));
gar GF next(b);
gar G (PREV(a) -> b);
gar a -> b;
gar G true;
gar G false;
""")
    assert ltls(s, "assert") == ["e_a -> s_b", "e_a -> X(s_b)",
                                 "e_a -> X(s_b)", "false"]
    assert ltls(s, "guarantee") == ["G(F(s_b & !e_a))", "G(F(X(s_b)))"]
    assert ltls(s, "preset") == ["e_a -> s_b"]


def ltlfilt_or_none():
    return shutil.which("ltlfilt")


def test_valid_constraints_are_dropped():
    ltlfilt = ltlfilt_or_none()
    if ltlfilt is None:
        return
    s = spec("""
type M = {DRIVE, STOP};
env boolean a;
sys M m;
define fwd := a & m = DRIVE;
asm fine: G (next(a) -> (a | next(a)));
asm G (a -> next(a));
gar eyes: G (fwd -> m = DRIVE);
gar G (a -> m = DRIVE);
gar GF (fwd -> a);
gar pRespondsToS(a, true);
""")
    dropped = I.drop_valid(s, ltlfilt)
    assert dropped == ["require:fine", "assert:eyes", "guarantee:#1",
                       "guarantee:#2"], dropped
    assert s["dropped_valid"] == dropped
    assert [e["name"] for e in s["require"]] == [None]
    assert [e["name"] for e in s["assert"]] == [None]
    assert s["guarantee"] == []
    assert not I.is_valid("G(e_a)", ltlfilt, 60)


def test_state_abstraction():
    assert I.unwrap_globally("G(a) & G(b)") is None
    assert I.unwrap_globally("G(a & (b | c))") == "a & (b | c)"
    assert I.state_abstraction("G(e_a -> X(X(s_b)) | X(e_a))") == \
        "e_a -> s_b__x2 | e_a__x1"
    assert I.state_abstraction("e_a & X(s_b)") == "e_a & s_b__x1"
    assert I.state_abstraction("G(F(e_a))") is None
    assert I.state_abstraction("G(e_a) & G(s_b)") is None


def test_spot_parses_the_lowering():
    ltlfilt = shutil.which("ltlfilt")
    if ltlfilt is None:
        return
    s = spec("""
env boolean a;
env Int(0..4) x;
sys boolean c;
asm G (a -> next(x) > x);
asm GF x = 4;
gar pHolds_afterQuntilR(c, a, x = 0);
gar pBecomesTrue_betweenQandR(c, a, next(a));
gar G (PREV(c) -> !c);
""")
    res = subprocess.run([ltlfilt, "-F", "-", "--stats=%x"],
                         input=I.strict_ltl(s), capture_output=True,
                         text=True, check=False)
    assert res.returncode == 0, res.stderr


def engine_ltl():
    """PEREDUR's `ltl` driver: $PEREDUR_LTL, or a build in this checkout."""
    if os.environ.get("PEREDUR_LTL"):
        return Path(os.environ["PEREDUR_LTL"])
    root = Path(__file__).resolve().parent.parent
    for build in ("build", "build-release"):
        path = root / build / "ltl"
        if path.is_file():
            return path
    return None


def test_engine_lowers_the_tlsf_as_strict_ltl():
    """PEREDUR's `ltl` reads the written file, and its combined LTL is
    equivalent to `strict_ltl`."""
    ltl, ltlfilt = engine_ltl(), shutil.which("ltlfilt")
    if ltl is None or ltlfilt is None:
        print("skipped: no ltl build or ltlfilt")
        return
    s = spec(TLSF_BODY + RESPONDS_TO + """
env boolean b;
sys boolean d;
monitor boolean m { !m; G next(m) = (m | d); }
asm G (PREV(a) | d);
asm G ((a SINCE b) -> next(b));
gar answers(b, d);
gar pHolds_afterQuntilR(d, a, b);
gar G (PREV(d) -> m);
""")
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "spec.tlsf"
        path.write_text(I.to_tlsf(s, "Snippet"))
        res = subprocess.run([str(ltl), str(path)], capture_output=True,
                             text=True, check=False)
    assert res.returncode == 0, res.stdout + res.stderr
    got = [line.strip().removeprefix("combined LTL: ")
           for line in res.stdout.splitlines()
           if line.strip().startswith("combined LTL: ")]
    assert len(got) == 1, res.stdout
    res = subprocess.run(
        [ltlfilt, f"--equivalent-to={I.strict_ltl(s)}", "-f", got[0]],
        capture_output=True, text=True, check=False)
    assert res.stdout.strip(), (I.strict_ltl(s), got[0])


def test_tlsf_dir_and_verdict_reuse():
    if shutil.which("ltlfilt") is None:
        return
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        folder = root / "checkout" / "SYNTECH17" / "all_unrealizable"
        folder.mkdir(parents=True)
        (folder / "Snippet_1.spectra").write_text(HEADER + TLSF_BODY)
        (folder / "Snippet_2.spectra").write_text(HEADER + TLSF_BODY)
        (folder / "Snippet_3.spectra").write_text(HEADER + "gar trig x;")
        out, manifest = root / "tlsf", root / "manifest.csv"
        I.main([str(root / "checkout"), "--commit", "c0ffee",
                "--tlsf-dir", str(out), "--manifest", str(manifest),
                "--only", "Snippet_1", "--only", "Snippet_3"])
        rows = list(I.csv.DictReader(manifest.open()))
        assert list(rows[0]) == I.MANIFEST_FIELDS
        assert [(r["spec"], r["status"]) for r in rows] == [
            ("Snippet_1", "unchecked"), ("Snippet_3", "excluded")]
        assert rows[1]["reason"] == "unsupported: trig"
        assert (rows[0]["require"], rows[0]["assert"]) == ("2", "1")
        assert not out.exists()
        # A verdict is reused only for the document it was decided on, and
        # only a specification whose verdict agrees with Spectra is written.
        old = root / "old.csv"
        rows[0].update(verdict="unrealizable", ltlsynt_seconds="1.0")
        other = dict(rows[0], spec="Snippet_2", tlsf_sha256="0" * 16)
        with old.open("w", newline="") as fh:
            w = I.csv.DictWriter(fh, I.MANIFEST_FIELDS)
            w.writeheader()
            w.writerows([rows[0], other])
        I.main([str(root / "checkout"), "--commit", "c0ffee",
                "--tlsf-dir", str(out), "--manifest", str(manifest),
                "--reuse-verdicts", str(old),
                "--only", "Snippet_1", "--only", "Snippet_2"])
        rows = {r["spec"]: r for r in I.csv.DictReader(manifest.open())}
        assert rows["Snippet_1"]["status"] == "imported"
        assert rows["Snippet_1"]["verdict_match"] == "True"
        assert rows["Snippet_2"]["status"] == "unchecked"
        assert sorted(p.name for p in out.iterdir()) == ["Snippet_1.tlsf"]
        text = (out / "Snippet_1.tlsf").read_text()
        assert text == I.to_tlsf(I.import_spec(
            HEADER + TLSF_BODY, "SYNTECH17/all_unrealizable/"
            "Snippet_1.spectra", "c0ffee"), "Snippet_1")
        assert rows["Snippet_1"]["tlsf_sha256"] == I.tlsf_digest(text)


def test_commit_is_read_without_git():
    with tempfile.TemporaryDirectory() as tmp:
        git = Path(tmp) / ".git"
        (git / "refs" / "heads").mkdir(parents=True)
        (git / "HEAD").write_text("ref: refs/heads/master\n")
        (git / "packed-refs").write_text(
            "# pack-refs\nabc123 refs/heads/master\n")
        assert I.read_commit(tmp) == "abc123"
        (git / "refs" / "heads" / "master").write_text("def456\n")
        assert I.read_commit(tmp) == "def456"
        (git / "HEAD").write_text("0123abcd\n")
        assert I.read_commit(tmp) == "0123abcd"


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
