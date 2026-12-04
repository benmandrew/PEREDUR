#!/usr/bin/env python3
"""Measure candidate lowerings for the PSP chain and duration patterns.

A research entry point beside psp_field_orders.py. It reuses that script's
bodies, wrappers and order computation, adds bodies for the patterns the PSP
front end leaves out, and measures them with ltlfilt. It writes nothing that a
test reads; docs/research/psp-chain-duration.md reports what it prints.

Field roles follow the base patterns, so that the orders can compare a chain
with the pattern it refines: S is the cause in precedence and P the trigger in
response. T is the second element of a chain, and Z the constrained chain's
forbidden proposition. Dwyer's letters map to these as DWYER_RENAMING gives.

Chain patterns (Dwyer et al. 1999, web table):
  precedence-chain-21   S then T precede P         (Dwyer: S, T precedes P)
  precedence-chain-12   S precedes P then T        (Dwyer: P precedes S, T)
  response-chain-12     P is answered by S then T  (Dwyer: S, T responds to P)
  response-chain-21     T then P is answered by S  (Dwyer: P responds to S, T)
  constrained-chain     P is answered by S then T, with no Z in between

Duration patterns (Konrad and Cheng 2005; MTL templates from the wikidot
catalogue of Autili et al., ps-patterns.wikidot.com/minimum-duration and
/maximum-duration), each with a count t:
  min-duration t      the wikidot body, which the report adopts: every
                      rising edge of P inside the scope starts a stretch of
                      at least t+1 points, and B may not cut it
  min-duration-cut t  a right-open body, for comparison: B cuts the
                      stretch, as a right-open bounded invariance would
  max-duration t      the wikidot body: every rising edge of P starts a
                      stretch of at most t points, and B may cut it

In both templates P at the scope's first point is not a rising edge, and a
stretch of k points lasts k-1 time units, so minimum duration t asks for at
least t units and maximum duration t allows fewer than t.
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
from collections import defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import psp_field_orders as pfo  # noqa: E402
from field_orders import covers, decide, default_spot_bin_dir  # noqa: E402

SCOPES = pfo.SCOPES
CHAINS = (
    "precedence-chain-21",
    "precedence-chain-12",
    "response-chain-12",
    "response-chain-21",
    "constrained-chain",
)
DURATIONS = ("min-duration", "min-duration-cut", "max-duration")
PATTERN_FIELDS = dict(pfo.PATTERN_FIELDS)
PATTERN_FIELDS.update(
    {
        "precedence-chain-21": "PST",
        "precedence-chain-12": "PST",
        "response-chain-12": "PST",
        "response-chain-21": "PST",
        "constrained-chain": "PSTZ",
        "min-duration": "P",
        "min-duration-cut": "P",
        "max-duration": "P",
    }
)
ATOMS = {"P": "p", "S": "s", "T": "t", "Z": "z", "Q": "q", "R": "r"}


def x(i: int, f: str) -> str:
    return pfo.x(i, f)


def held(n: int, p: str, b: str) -> str:
    """p at each of the next n points, up to and excluding the first b."""
    return pfo.conj(
        [pfo.disj([x(j, p)] + [x(i, b) for i in range(j + 1)]) for j in range(n + 1)]
    )


def body(pat: tuple, b: str | None, f: dict) -> str:
    """The body at the scope's first point, with boundary b or none."""
    kind = pat[0]
    p, s, t, z = f["p"], f["s"], f["t"], f["z"]
    if kind in pfo.PATTERN_FIELDS:
        return pfo.body(pat, b, p, s, t, z)
    if kind == "precedence-chain-21":
        if b is None:
            return f"(!{p} W ({s} & !{p} & X(!{p} W {t})))"
        return f"(!{p} W ({b} | ({s} & !{p} & X(!{p} W ({t} | {b})))))"
    if kind == "precedence-chain-12":
        if b is None:
            return f"(!({p} & X(F({t}))) W {s})"
        return f"(!({p} & !{b} & X(!{b} U ({t} & !{b}))) W ({s} | {b}))"
    if kind == "response-chain-12":
        if b is None:
            return f"G({p} -> F({s} & X(F({t}))))"
        return f"(({p} -> (!{b} U ({s} & !{b} & X(!{b} U ({t} & !{b}))))) W {b})"
    if kind == "response-chain-21":
        if b is None:
            return f"G(({t} & X(F({p}))) -> X(F({p} & F({s}))))"
        return (
            f"((({t} & X(!{b} U ({p} & !{b}))) -> "
            f"X(!{b} U ({p} & !{b} & (!{b} U ({s} & !{b}))))) W {b})"
        )
    if kind == "constrained-chain":
        if b is None:
            return f"G({p} -> F({s} & !{z} & X(!{z} U {t})))"
        return (
            f"(({p} -> (!{b} U ({s} & !{b} & !{z} & "
            f"X((!{b} & !{z}) U ({t} & !{b}))))) W {b})"
        )
    n = pat[1]
    if kind in ("min-duration", "min-duration-cut"):
        if b is None:
            return f"G({p} | (!{p} W {pfo.throughout(n, p)}))"
        if kind == "min-duration":
            stretch = pfo.throughout(n, f"{p} & !{b}")
        else:
            stretch = held(n, p, b)
        return f"(({p} | (!{p} W ({b} | {stretch}))) W {b})"
    if kind == "max-duration":
        if b is None:
            return f"G({p} | (!{p} W ({p} & {pfo.within(n, '!' + p)})))"
        ends = pfo.within(n, f"!{p} | {b}")
        return f"(({p} | (!{p} W ({b} | ({p} & {ends})))) W {b})"
    raise ValueError(pat)


def lower(scope: str, pat: tuple, **atoms: str) -> str:
    """The scope's wrapper around the body, as psp_field_orders.lower."""
    f = {k.lower(): atoms.get(k.lower(), v) for k, v in ATOMS.items()}
    q, r = f["q"], f["r"]
    if scope == "globally":
        return body(pat, None, f)
    if scope == "before":
        return f"(F({r}) -> {body(pat, r, f)})"
    if scope == "after":
        return f"(!{q} W ({q} & {body(pat, None, f)}))"
    if scope == "between":
        return f"G(({q} & !{r} & F({r})) -> {body(pat, r, f)})"
    if scope == "afteruntil":
        return f"G(({q} & !{r}) -> {body(pat, r, f)})"
    raise ValueError(scope)


# The Dwyer web-table chain rows (psp-literature.md:74-110 in the paper
# repository), in Dwyer's letters, with Spot's spelling (o is X, <> is F,
# [] is G) and parentheses balanced. Where a row's published parentheses
# leave its meaning open, the intended reading is taken and DWYER_NOTES says
# so.
DWYER_CHAIN = {
    "precedence-chain-21": {
        "globally": "F P -> (!P U (S & !P & X(!P U T)))",
        "before": "F R -> (!P U (R | (S & !P & X(!P U T))))",
        "after": "G(!Q) | (!Q U (Q & (F P -> (!P U (S & !P & X(!P U T))))))",
        "between": "G((Q & F R) -> (!P U (R | (S & !P & X(!P U T)))))",
        "afteruntil": "G(Q -> (F P -> (!P U (R | (S & !P & X(!P U T))))))",
    },
    "precedence-chain-12": {
        "globally": "F(S & X(F T)) -> (!S U P)",
        "before": "F R -> (!(S & !R & X(!R U (T & !R))) U (R | P))",
        "after": "G(!Q) | (!Q U (Q & (F(S & X(F T)) -> (!S U P))))",
        "between": "G((Q & F R) -> (!(S & !R & X(!R U (T & !R))) U (R | P)))",
        "afteruntil": (
            "G(Q -> ((!(S & !R & X(!R U (T & !R))) U (R | P)) | G(!(S & X(F T)))))"
        ),
    },
    "response-chain-21": {
        "globally": "G((S & X(F T)) -> X(F(T & F P)))",
        "before": "F R -> (((S & X(!R U T)) -> X(!R U (T & F P))) U R)",
        "after": "G(Q -> G((S & X(F T)) -> X(!T U (T & F P))))",
        "between": "G((Q & F R) -> (((S & X(!R U T)) -> X(!R U (T & F P))) U R))",
        "afteruntil": (
            "G(Q -> (((S & X(!R U T)) -> X(!R U (T & F P))) U "
            "(R | G((S & X(!R U T)) -> X(!R U (T & F P))))))"
        ),
    },
    "response-chain-12": {
        "globally": "G(P -> F(S & X(F T)))",
        "before": "F R -> ((P -> (!R U (S & !R & X(!R U T)))) U R)",
        "after": "G(Q -> G(P -> (S & X(F T))))",
        "between": "G((Q & F R) -> ((P -> (!R U (S & !R & X(!R U T)))) U R))",
        "afteruntil": (
            "G(Q -> ((P -> (!R U (S & !R & X(!R U T)))) U (R | G(P -> (S & X(F T))))))"
        ),
    },
    "constrained-chain": {
        "globally": "G(P -> F(S & !Z & X(!Z U T)))",
        "before": "F R -> ((P -> (!R U (S & !R & !Z & X((!R & !Z) U T)))) U R)",
        "after": "G(Q -> G(P -> (S & !Z & X(!Z U T))))",
        "between": (
            "G((Q & F R) -> ((P -> (!R U (S & !R & !Z & X((!R & !Z) U T)))) U R))"
        ),
        "afteruntil": (
            "G(Q -> ((P -> (!R U (S & !R & !Z & X((!R & !Z) U T)))) U "
            "(R | G(P -> (S & !Z & X(!Z U T))))))"
        ),
    },
}
# The published after-Q rows of response chain 1-2 and the constrained chain
# drop the F before the chain ("P -> (S & o<>T)"), as does the G-part of
# their after-until rows. These are the rows with the F restored.
DWYER_CHAIN_F_RESTORED = {
    ("response-chain-12", "after"): "G(Q -> G(P -> F(S & X(F T))))",
    ("response-chain-12", "afteruntil"): (
        "G(Q -> ((P -> (!R U (S & !R & X(!R U T)))) U (R | G(P -> F(S & X(F T))))))"
    ),
    ("constrained-chain", "after"): "G(Q -> G(P -> F(S & !Z & X(!Z U T))))",
    ("constrained-chain", "afteruntil"): (
        "G(Q -> ((P -> (!R U (S & !R & !Z & X((!R & !Z) U T)))) U "
        "(R | G(P -> F(S & !Z & X(!Z U T))))))"
    ),
}
# Dwyer's letter -> this script's atom, per pattern.
DWYER_RENAMING = {
    "precedence-chain-21": {"P": "p", "S": "s", "T": "t"},
    "precedence-chain-12": {"P": "s", "S": "p", "T": "t"},
    "response-chain-21": {"S": "t", "T": "p", "P": "s"},
    "response-chain-12": {"P": "p", "S": "s", "T": "t"},
    "constrained-chain": {"P": "p", "S": "s", "T": "t", "Z": "z"},
}


def wikidot(kind: str, scope: str, n: int) -> str:
    """The wikidot MTL row, with each bounded operator as an X chain."""
    if kind == "min-duration":
        g = f"(p | (!p W {pfo.throughout(n, 'p')}))"
        inner = f"(p | (!p {{u}} ({pfo.throughout(n, 'p & !r')} | r)))"
    else:
        g = f"(p | (!p W (p & {pfo.within(n, '!p')})))"
        inner = f"(p | (!p {{u}} ((p & {pfo.within(n, '!p | r')}) | r)))"
    strong, weak = inner.format(u="U"), inner.format(u="W")
    return {
        "globally": f"G{g}",
        "before": f"F r -> ({strong} U r)",
        "after": f"G(q -> G{g})",
        "between": f"G((q & !r & F r) -> ({strong} U r))",
        "afteruntil": f"G((q & !r) -> ({weak} W r))",
    }[scope]


def rename(formula: str, mapping: dict) -> str:
    out = []
    for char in formula:
        out.append(mapping.get(char, char.lower()) if char in "PSTZQR" else char)
    return "".join(out)


def name(pat: tuple) -> str:
    return pfo.name(pat)


def node_name(node: tuple) -> str:
    return f"{name(node[0])}/{node[1]}"


def accepts(ltlfilt: Path, formula: str, word: str) -> bool:
    return pfo.accepts(ltlfilt, formula, word)


def verdict(fwd: bool, bwd: bool) -> str:
    """How the lowering compares with a row, from row=>ours and ours=>row."""
    if fwd and bwd:
        return "equivalent"
    return "stronger" if bwd else "weaker" if fwd else "incomparable"


def witness(ltl2tgba: Path, formula: str) -> str:
    """A word that the formula accepts, as Spot prints one."""
    run = subprocess.run(
        [str(ltl2tgba), "--stats=%w", "-F", "-"],
        input=formula + "\n",
        capture_output=True,
        text=True,
        check=True,
    )
    return run.stdout.strip()


def main() -> int:
    parser = argparse.ArgumentParser(description=(__doc__ or "").split("\n")[0])
    parser.add_argument("--spot-bin-dir", type=Path, default=default_spot_bin_dir())
    parser.add_argument("--max-count", type=int, default=4)
    parser.add_argument("--jobs", type=int, default=min(12, os.cpu_count() or 1))
    args = parser.parse_args()
    ltlfilt = args.spot_bin_dir / "ltlfilt"
    version = subprocess.run(
        [str(ltlfilt), "--version"], capture_output=True, text=True, check=True
    ).stdout.splitlines()[0]
    counts = range(1, args.max_count + 1)

    base = [(k,) for k in pfo.BASE] + [(k, n) for k in pfo.BOUNDED for n in counts]
    chains = [(k,) for k in CHAINS]
    durations = [(k, n) for k in DURATIONS for n in counts]
    pats = base + chains + durations
    nodes = [(pat, scope) for pat in pats for scope in SCOPES]
    formula = {node: lower(node[1], node[0]) for node in nodes}

    queries: list[tuple[str, tuple, str, str]] = []
    for a in nodes:
        for b in nodes:
            # Base against base is psp_field_orders.py's; skip it.
            if a != b and not (a[0] in base and b[0] in base):
                queries.append(("node", (a, b), formula[a], formula[b]))
    for kind, published in DWYER_CHAIN.items():
        for scope, row in published.items():
            for tag, text in (("published", row), ("restored", None)):
                text = (
                    DWYER_CHAIN_F_RESTORED.get((kind, scope)) if text is None else text
                )
                if text is None:
                    continue
                row_ = rename(text, DWYER_RENAMING[kind])
                ours = formula[((kind,), scope)]
                cell = (tag, kind, scope)
                queries.append(("row=>ours", cell, row_, ours))
                queries.append(("ours=>row", cell, ours, row_))
    for kind in ("min-duration", "max-duration"):
        for n in counts:
            for scope in SCOPES:
                cell = ("wikidot", kind, scope, n)
                row_, ours = wikidot(kind, scope, n), formula[((kind, n), scope)]
                queries.append(("row=>ours", cell, row_, ours))
                queries.append(("ours=>row", cell, ours, row_))
    # The unbounded duration bodies against a rising-edge form.
    for n in counts:
        edge = f"G((!p & X(p)) -> X{pfo.throughout(n, 'p')})"
        ours = formula[(("min-duration", n), "globally")]
        queries.append(("row=>ours", ("edge", "min", n), edge, ours))
        queries.append(("ours=>row", ("edge", "min", n), ours, edge))
        edge = f"G((!p & X(p)) -> X(p & {pfo.within(n, '!p')}))"
        ours = formula[(("max-duration", n), "globally")]
        queries.append(("row=>ours", ("edge", "max", n), edge, ours))
        queries.append(("ours=>row", ("edge", "max", n), ours, edge))
    polarity: dict[tuple, set] = {}
    for pat, scope in nodes:
        if pat in base:
            continue
        for field in PATTERN_FIELDS[pat[0]] + pfo.SCOPE_FIELDS[scope]:
            atom = ATOMS[field]
            lo = lower(scope, pat, **{atom: f"({atom} & {atom}x)"})
            hi = lower(scope, pat)
            cell = (pat, scope, field)
            polarity[cell] = set()
            queries.append(("polarity+", cell, lo, hi))
            queries.append(("polarity-", cell, hi, lo))
    print(f"{len(nodes)} requirements, {len(queries)} implications, {version}")
    holds = decide(ltlfilt, [(lhs, rhs) for _, _, lhs, rhs in queries], args.jobs)

    imp: set = set()
    rows: dict[tuple, dict] = defaultdict(dict)
    for (family, cell, _, _), ok in zip(queries, holds):
        if family == "node":
            if ok:
                imp.add(cell)
        elif family in ("row=>ours", "ours=>row"):
            rows[cell][family] = ok
        elif ok:
            polarity[cell].add(family[-1])
    # Base against base: decided apart, so the order closure is complete.
    base_nodes = [n for n in nodes if n[0] in base]
    base_pairs = [(a, b) for a in base_nodes for b in base_nodes if a != b]
    base_holds = decide(
        ltlfilt, [(formula[a], formula[b]) for a, b in base_pairs], args.jobs
    )
    imp |= {pair for pair, ok in zip(base_pairs, base_holds) if ok}

    print("\nAgainst the published rows")
    texts = {
        (family, cell): (lhs, rhs)
        for family, cell, lhs, rhs in queries
        if family in ("row=>ours", "ours=>row")
    }
    for cell in sorted(rows):
        r = rows[cell]
        print(
            f"  {' / '.join(map(str, cell))}: {verdict(r['row=>ours'], r['ours=>row'])}"
        )
        # A word in one and not the other, for each direction that fails.
        for family, label in (("row=>ours", "row only"), ("ours=>row", "ours only")):
            if not r[family]:
                lhs, rhs = texts[(family, cell)]
                word = witness(args.spot_bin_dir / "ltl2tgba", f"({lhs}) & !({rhs})")
                print(f"      {label}: {word}")

    print("\nRising edges and counts")
    word = "p; cycle{!p}"
    ours = formula[(("min-duration", 1), "globally")]
    print(f"  {word}: min-duration 1 accepts {accepts(ltlfilt, ours, word)}")
    word = "!p; p; cycle{!p}"
    print(
        f"  {word}: min-duration 1 accepts {accepts(ltlfilt, ours, word)}; "
        f"max-duration 1 accepts "
        f"{accepts(ltlfilt, formula[(('max-duration', 1), 'globally')], word)}"
    )
    for n in counts:
        both = (
            f"{formula[(('min-duration', n), 'globally')]} & "
            f"{formula[(('max-duration', n), 'globally')]} & F(!p & X(p))"
        )
        sat = not decide(ltlfilt, [(both, "0")], 1)[0]
        print(
            f"  min {n} & max {n} with a rising edge: "
            f"{'satisfiable' if sat else 'unsatisfiable'}"
        )

    # Orders with each minimum-duration body in turn.
    for label, keep in (
        ("published min-duration", "min-duration"),
        ("right-open min-duration-cut", "min-duration-cut"),
    ):
        drop = {"min-duration-cut", "min-duration"} - {keep}
        sel = [p for p in pats if p[0] not in drop]
        found = pfo.orders(sel, imp)
        print(f"\n== Orders with the {label} ==")
        print(f"  pattern-order classes: {found.classes}")
        for members in found.classes:
            rel = found.pattern[members[0]]
            new = [
                (a, b) for a, b in covers(sel, rel) if a not in base or b not in base
            ]
            print(
                f"  {', '.join(members)}: {len(rel)} edges; covers touching "
                f"a new pattern:"
            )
            for a, b in new:
                print(f"    {name(a)} -> {name(b)}")
        print("  scope-order cells:")
        for cell in found.cells:
            edges = covers(list(SCOPES), found.scope[cell[0]])
            print(
                f"    {', '.join(name(p) for p in cell)}: "
                + (", ".join(f"{a} -> {b}" for a, b in edges) or "none")
            )
        for scope in SCOPES:
            if not pfo.is_partial_order(found.pattern[scope]):
                print(f"  {scope}: NOT a partial order")
        print(
            f"  {len(found.cross)} implications change both fields, "
            f"{found.one_intermediate} through one intermediate node, "
            f"{len(found.joint)} joint steps"
        )
        for a, b in found.joint[:40]:
            print(f"    joint: {node_name(a)} => {node_name(b)}")

    print("\nEdges between a new pattern and the pattern it refines")
    probes = [
        ("precedence-chain-21",),
        ("precedence",),
        ("precedence",),
        ("precedence-chain-12",),
        ("response-chain-12",),
        ("response",),
        ("constrained-chain",),
        ("response-chain-12",),
        ("response",),
        ("response-chain-21",),
        ("response-chain-21",),
        ("response",),
        ("absence",),
        ("min-duration-cut", 1),
        ("absence",),
        ("max-duration", 1),
        ("absence",),
        ("min-duration", 1),
    ]
    for a, b in zip(probes[::2], probes[1::2]):
        line = ", ".join(
            f"{s} {'yes' if ((a, s), (b, s)) in imp else 'no'}" for s in SCOPES
        )
        print(f"  {name(a)} => {name(b)}: {line}")

    print("\nCount chains")
    for kind, weakens in (
        ("min-duration", False),
        ("min-duration-cut", False),
        ("max-duration", True),
    ):
        for scope in SCOPES:
            order = list(counts) if weakens else list(reversed(counts))
            steps = all(
                (((kind, lo), scope), ((kind, hi), scope)) in imp
                for lo, hi in zip(order, order[1:])
            )
            back = any(
                (((kind, hi), scope), ((kind, lo), scope)) in imp
                for lo, hi in zip(order, order[1:])
            )
            print(
                f"  {scope}/{kind}: "
                f"{'strict chain' if steps and not back else 'NOT a strict chain'}"
                f" ({'weakens' if weakens else 'strengthens'} as t grows)"
            )
    for scope in SCOPES:
        cross = [
            f"min {n} => min-cut {n}: "
            f"{(((DURATIONS[0], n), scope), ((DURATIONS[1], n), scope)) in imp}, "
            f"back {(((DURATIONS[1], n), scope), ((DURATIONS[0], n), scope)) in imp}"
            for n in counts
        ]
        print(f"  {scope}: " + "; ".join(cross))

    print("\nPolarity ('+' monotone, '-' antitone)")
    pol = {cell: "".join(sorted(v)) or "·" for cell, v in polarity.items()}
    for pat in chains + [(k, 1) for k in DURATIONS]:
        cells = []
        for scope in SCOPES:
            fields = PATTERN_FIELDS[pat[0]] + pfo.SCOPE_FIELDS[scope]
            cells.append(" ".join(f"{f}{pol[(pat, scope, f)]}" for f in fields))
        print(f"  {name(pat)}: " + " | ".join(cells))
    for kind in DURATIONS:
        same = all(
            pol[((kind, n), s, f)] == pol[((kind, 1), s, f)]
            for n in counts
            for s in SCOPES
            for f in PATTERN_FIELDS[kind] + pfo.SCOPE_FIELDS[s]
        )
        print(f"  {kind}: same polarities at every count: {same}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
