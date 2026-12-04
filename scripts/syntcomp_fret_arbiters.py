#!/usr/bin/env python3
"""Generate the FRETISH translations of the arbiter-family instances:
simple, round-robin, full and prioritized arbiters.

    syntcomp_fret_arbiters.py <corpus> <specs> <name>...

The load balancers have no translation, and their unrepresentable.json
records are kept by hand.

One FRETISH requirement per source conjunct, in source order, so a repair's
slot i stays comparable with the TLSF run's conjunct i.
"""
import json
import re
import sys
from pathlib import Path

def req(cond, ctype, resp, timing, **extra):
    t = {"type": timing}
    t.update(extra)
    return {"condition": cond, "condition-type": ctype, "response": resp,
            "timing": t}


def always(resp):
    return req("true", "trigger", resp, "Always")


def mutex(n):
    pairs = [f"!(grant_{i} & grant_{j})" for i in range(n) for j in range(i + 1, n)]
    return always(" & ".join(pairs))


PAIR = re.compile(r"\(\(\(r_(\d+)\) && \(X \(r_(\d+)\)\)\) -> (.*)\);$")
PAIR_X1 = re.compile(r"\(X \(\(g_\d+\) && \(g_\d+\)\)\)")


def pair_asserts(text, notes):
    """(r_i & X r_j) -> C, one requirement each. With C = X(g_i & g_j) it is
    G(r_i -> X(r_j -> (g_i & g_j))). With C = X^k(g_i & g_j), k >= 2, or
    F(g_i & g_j), C is false under the family's mutual-exclusion ASSERT, so
    the conjunct is G(r_i -> X !r_j)."""
    out = []
    for ln in text.splitlines():
        m = PAIR.match(ln.strip())
        if not m:
            continue
        i, j, cons = m.groups()
        if PAIR_X1.fullmatch(cons):
            out.append(req(f"request_{i}", "continual",
                           f"request_{j} -> (grant_{i} & grant_{j})",
                           "NextTimepoint"))
        else:
            out.append(req(f"request_{i}", "continual", f"!request_{j}",
                           "NextTimepoint"))
            notes.add("The ASSERT `(r_i & X r_j) -> C` with C = X^k(g_i & g_j) "
                      "(k >= 2) or F(g_i & g_j) is written as `whenever "
                      "request_i, at the next timepoint !request_j`: the "
                      "mutual-exclusion ASSERT makes g_i & g_j false at every "
                      "tick, so C is false and the conjunct is G(r_i -> X !r_j).")
    return out


def response(i):
    return req(f"request_{i}", "continual", f"grant_{i}", "Eventually")


def write(specs, name, spec, n, notes=(), master=False, combos=None):
    d = specs / name
    d.mkdir(parents=True, exist_ok=True)
    (d / "unrepresentable.json").unlink(missing_ok=True)
    if notes:
        (d / "notes.md").write_text("\n\n".join(sorted(notes)) + "\n")
    if combos:
        (d / "combos.json").write_text(json.dumps({"combos": combos}, indent=1) + "\n")
    ids = (["m"] if master else []) + list(range(n))
    spec["in_atoms"] = [f"request_{i}" for i in ids]
    spec["out_atoms"] = [f"grant_{i}" for i in ids]
    (d / "spec.json").write_text(json.dumps(spec, indent=2) + "\n")
    mapping = {f"request_{i}": f"r_{i}" for i in ids}
    mapping |= {f"grant_{i}": f"g_{i}" for i in ids}
    (d / "atoms.json").write_text(json.dumps(mapping, indent=2) + "\n")


PRIORITY_NOTE = ("G(request_m -> X(none U grant_m)) is X(none W grant_m) & X F grant_m. "
                 "The weak part is the After-scope pair; X F grant_m holds at each falling "
                 "edge of request_m (after scope, trigger on !request_m, eventually), and a run "
                 "of request_m that never ends is excluded by the assumption G F !request_m.")
PRIORITY_WHY = ("G(c -> X(r U s)), c = request_m, is G(c -> X(r W s)) & G(c -> X F s). "
                "Weak part: inside a run of c, the first member (continual c, next (c -> r | s)) "
                "gives the one-step part, and at the tick after a run's last c, the second "
                "member (after c, trigger !c, r until s) gives r W s; the After scope's tick-0 "
                "clause lands on the first falling edge of c, never before a c. Eventuality: "
                "within a run of c, X F s at one tick follows from X F s at the next; after a "
                "run's last c, the third member (after c, trigger !c, eventually s) gives F s; a "
                "run of c that never ends falsifies the assumption G F !c, so no requirement "
                "is needed for it.")


def translate(specs, name, text):
    """Write the translation of one instance under specs/name."""
    notes: set[str] = set()
    n = len(re.findall(r"^\s*r_\d+;", text, re.M))
    if name.startswith("simple-arbiter"):
        g = [mutex(n)] + pair_asserts(text, notes) + [response(i) for i in range(n)]
        write(specs, name, {"assumptions": [], "guarantees": g}, n, notes)
    elif name.startswith("round-robin-arbiter"):
        a = []
        for i in range(n):
            a += [req(f"request_{i} & !grant_{i}", "continual", f"request_{i}",
                      "NextTimepoint"),
                  req(f"!request_{i} & grant_{i}", "continual", f"!request_{i}",
                      "NextTimepoint"),
                  req("true", "continual", f"!(request_{i} & grant_{i})",
                      "Eventually")]
        g = [mutex(n)] + pair_asserts(text, notes) + [response(i) for i in range(n)]
        write(specs, name, {"assumptions": a, "guarantees": g}, n, notes)
    elif name.startswith("full-arbiter"):
        g = []
        for i in range(n):
            # (g & G !r) -> F !g  ==  g -> F(r | !g)
            g.append(req(f"grant_{i}", "continual", f"request_{i} | !grant_{i}",
                         "Eventually"))
            # (g & X(!r & !g)) -> X(r R !g): a trigger on the falling edge of
            # the grant; at that point r R !g already holds when r does.
            g.append(req(f"!grant_{i}", "trigger", f"request_{i}", "Before",
                         stop=f"grant_{i}"))
        g.append(mutex(n))
        g += pair_asserts(text, notes)
        for i in range(n):
            g.append(req("true", "trigger", f"request_{i}", "Before",
                         stop=f"grant_{i}"))
            g.append(response(i))
        write(specs, name, {"assumptions": [], "guarantees": g}, n, notes)
    elif name.startswith("prioritized-arbiter"):
        # ASSERT lines other than the paired-request ones are propositional:
        # the at-most-one rule over g_0..g_{n-1} and !(g_m & g_i).
        body = text[text.index("ASSERT"):text.index("GUARANTEE")]
        g = []
        for ln in body.splitlines()[1:]:
            ln = ln.strip().rstrip(";")
            if not ln or ln == "}" or PAIR.match(ln + ";"):
                continue
            m = re.fullmatch(r"\(! \(\(g_m\) && \(g_(\d+)\)\)\)", ln)
            if m:
                g.append(always(f"!(grant_m & grant_{m.group(1)})"))
                continue
            # The at-most-one rule over g_0..g_{n-1}, written pairwise.
            assert "g_m" not in ln and "r_" not in ln, ln
            g.append(mutex(n))
            continue
        g += pair_asserts(text, notes)
        g += [response(i) for i in range(n)]
        none = " & ".join(f"!grant_{i}" for i in range(n))
        k = len(g)
        g.append(req("request_m", "continual",
                     f"request_m -> (({none}) | grant_m)", "NextTimepoint"))
        g.append(req("!request_m", "trigger", none, "Until", stop="grant_m")
                 | {"scope": {"type": "After", "mode": "request_m"}})
        g.append(req("!request_m", "trigger", "grant_m", "Eventually")
                 | {"scope": {"type": "After", "mode": "request_m"}})
        a = [req("true", "continual", "!request_m", "Eventually")]
        src = next(l.strip().rstrip(";") for l in text.splitlines()
                   if "(r_m) -> (X" in l)
        notes.add(PRIORITY_NOTE)
        write(specs, name, {"assumptions": a, "guarantees": g, "modes": ["request_m"]},
              n, notes, master=True,
              combos=[{"section": "guarantees", "indices": [k, k + 1, k + 2],
                       "source": src, "justification": PRIORITY_WHY}])
    else:
        raise SystemExit(f"unknown family: {name}")


def main():
    corpus, specs, names = Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3:]
    for name in names:
        translate(specs, name, (corpus / name / "spec.tlsf").read_text())
    print(f"done {len(names)}")


if __name__ == "__main__":
    main()
