"""Syntactic and semantic similarity of two LTL formulae, as the paper defines them.

synsim is Eq. (synsim) of the paper's repair section, semsim is Eq. (semsim)
with the count of Eq. (count) and the edge cases stated after it. Formulae are parsed by
this module's own parser (for sub-formulae) and translated by Spot's ltlf2dfa,
which reads them over finite traces, to a deterministic automaton with
accepting transitions. Nothing here calls the PEREDUR engine.
"""
from __future__ import annotations

import functools
import itertools
import math
import os
import re
import subprocess

LTLF2DFA = os.environ.get("LTLF2DFA", "ltlf2dfa")
K = 20  # the bound of the paper's worked example, and PEREDUR's


# Sub-formulae come from the formula's own syntax tree, as written, so that
# the set is the paper's SF(phi). Spot is not used for this, because its
# parser flattens and sorts the operands of & and |, which drops sub-formulae
# such as (a & b) in ((a & b) & c).
_TOKEN = re.compile(r'\s*(<->|->|&&|\|\||[!&|()]|"[^"]*"|[A-Za-z_][A-Za-z0-9_.\']*)')
_UNARY = {"!", "X", "F", "G"}
_BINARY = {"<->": (1, "right"), "->": (2, "right"), "|": (3, "left"),
           "||": (3, "left"), "&": (4, "left"), "&&": (4, "left"),
           "U": (5, "right"), "R": (5, "right"), "W": (5, "right"),
           "M": (5, "right")}
_CANON = {"||": "|", "&&": "&"}


def _tokens(text: str) -> list[str]:
    out, i, text = [], 0, text.strip()
    while i < len(text):
        m = _TOKEN.match(text, i)
        if not m or not m.group(1):
            raise ValueError(f"cannot tokenise {text[i:]!r}")
        out.append(m.group(1))
        i = m.end()
    return out


@functools.lru_cache(maxsize=None)
def parse(text: str):
    """The syntax tree of an LTL formula: an atom string or (op, *children)."""
    toks, pos = _tokens(text), 0

    def peek():
        return toks[pos] if pos < len(toks) else None

    def primary():
        nonlocal pos
        t = peek()
        pos += 1
        if t == "(":
            node = expr(0)
            if peek() != ")":
                raise ValueError(f"unbalanced parentheses in {text!r}")
            pos += 1
            return node
        if t in _UNARY:
            return (t, primary())
        if t in ("true", "1"):
            return "true"
        if t in ("false", "0"):
            return "false"
        if t is None or t in _BINARY or t == ")":
            raise ValueError(f"unexpected {t!r} in {text!r}")
        return t.strip('"')

    def expr(min_prec):
        nonlocal pos
        left = primary()
        while peek() in _BINARY and _BINARY[peek()][0] >= min_prec:
            op = peek()
            prec, assoc = _BINARY[op]
            pos += 1
            right = expr(prec + 1 if assoc == "left" else prec)
            left = (_CANON.get(op, op), left, right)
        return left

    tree = expr(0)
    if pos != len(toks):
        raise ValueError(f"trailing input in {text!r}")
    return tree


def _show(node) -> str:
    if isinstance(node, str):
        return node
    if len(node) == 2:
        return f"{node[0]}({_show(node[1])})"
    return f"({_show(node[1])} {node[0]} {_show(node[2])})"


def _collect(node, out: set) -> None:
    out.add(_show(node))
    if not isinstance(node, str):
        for child in node[1:]:
            _collect(child, out)


@functools.lru_cache(maxsize=None)
def subformulae(phi: str) -> frozenset[str]:
    """SF(phi): every sub-tree of phi's syntax tree, phi included."""
    out: set[str] = set()
    _collect(parse(phi), out)
    return frozenset(out)


def synsim(phi: str, psi: str) -> float:
    """Eq. (synsim)."""
    a, b = subformulae(phi), subformulae(psi)
    return 2 * len(a & b) / (len(a) + len(b))


def _atoms_of(node, out: set) -> None:
    if isinstance(node, str):
        if node not in ("true", "false"):
            out.add(node)
    else:
        for child in node[1:]:
            _atoms_of(child, out)


@functools.lru_cache(maxsize=None)
def atoms(phi: str) -> frozenset[str]:
    """The atomic propositions of phi."""
    out: set[str] = set()
    _atoms_of(parse(phi), out)
    return frozenset(out)


@functools.lru_cache(maxsize=None)
def count(phi: str, alphabet: frozenset[str], k: int = K) -> int:
    """Eq. (count): traces of length k over 2^alphabet that satisfy phi in LTLf.

    ltlf2dfa marks acceptance on transitions, so a trace is accepted when the
    k-th transition of its one path carries the mark. The automaton is
    deterministic, so the count is exact and a conjunction never counts more
    than either conjunct, which keeps semsim in [0, 1].
    """
    hoa = subprocess.run([LTLF2DFA, "-H", "-f", phi], check=True,
                         capture_output=True, text=True).stdout
    aps, start, edges, state = [], None, [], None
    for line in hoa.splitlines():
        if line.startswith("AP:"):
            aps = re.findall(r'"([^"]*)"', line)
        elif line.startswith("Start:"):
            start = int(line.split()[1])
        elif line.startswith("State:"):
            state = int(line.split()[1])
        elif line.startswith("["):
            m = re.match(r"\[(.*)\]\s*(\d+)\s*(\{[^}]*\})?", line)
            edges.append((state, _letters(m.group(1), len(aps)),
                          int(m.group(2)), m.group(3) is not None))
    assert "--END--" in hoa and start is not None, (phi, hoa)
    assert set(aps) <= alphabet, (phi, aps, alphabet)
    if k < 1:
        return 0  # LTLf has no empty trace
    scale = 2 ** (len(alphabet) - len(aps))
    vec = {start: 1}
    for _ in range(k - 1):
        nxt: dict[int, int] = {}
        for src, letters, dst, _acc in edges:
            if src in vec:
                nxt[dst] = nxt.get(dst, 0) + vec[src] * letters * scale
        vec = nxt
    return sum(vec[src] * letters * scale
               for src, letters, _dst, acc in edges if acc and src in vec)


@functools.lru_cache(maxsize=None)
def _letters(label: str, n: int) -> int:
    expr = re.sub(r"\d+", lambda m: f"v[{m.group(0)}]", label)
    expr = expr.replace("!", " not ").replace("&", " and ").replace("|", " or ")
    expr = re.sub(r"\bt\b", "True", expr)
    expr = re.sub(r"\bf\b", "False", expr)
    code = compile(expr.strip(), "<label>", "eval")
    return sum(1 for v in itertools.product((False, True), repeat=n)
               if eval(code, {"v": v}))


def semsim(phi: str, psi: str, k: int = K) -> float:
    """Eq. (semsim), with the edge cases the paper states after it."""
    if phi == psi:
        return 1.0
    sigma = atoms(phi) | atoms(psi)
    a, b = count(phi, sigma, k), count(psi, sigma, k)
    if a == 0 or b == 0:
        return 1.0 if a == b else 0.0
    both = count(f"({phi}) & ({psi})", sigma, k)
    assert both <= min(a, b), (phi, psi, both, a, b)
    if both == 0:
        return 0.0

    def ratio(n):  # log both / log n, with log 1 = 0 in the denominator
        if n == 1:
            return 1.0 if both == 1 else 0.0
        return math.log(both) / math.log(n)

    ra, rb = ratio(a), ratio(b)
    if ra == 0 and rb == 0:
        return 0.0
    return 2 * ra * rb / (ra + rb)


def lift(sim, pairs) -> float:
    """Eq. (lift): mean over slots, 0 for a slot with one side absent."""
    return sum(sim(p, q) if p is not None and q is not None else 0.0
               for p, q in pairs) / len(pairs)
