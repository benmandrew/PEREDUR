"""Syntactic and semantic similarity of two LTL formulae, as the paper defines them.

synsim is Eq. (synsim) of the paper's repair section, semsim is Eq. (semsim)
with the count of Eq. (count) and the edge cases stated after it. Formulae are parsed by
Spot's ltlfilt (for sub-formulae) and translated by ltl2tgba -B -D to a
state-based Büchi automaton. Nothing here calls the PEREDUR engine.
"""
from __future__ import annotations

import functools
import itertools
import math
import os
import re
import subprocess

LTL2TGBA = os.environ.get("LTL2TGBA", "ltl2tgba")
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
    """Eq. (count): paths of length k from the initial state ending in F."""
    hoa = subprocess.run([LTL2TGBA, "-B", "-D", "--hoaf=s", "-f", phi], check=True,
                         capture_output=True, text=True).stdout
    aps, start, acc, edges, state = [], None, set(), [], None
    for line in hoa.splitlines():
        if line.startswith("AP:"):
            aps = re.findall(r'"([^"]*)"', line)
        elif line.startswith("Start:"):
            start = int(line.split()[1])
        elif line.startswith("State:"):
            m = re.match(r"State:\s*(\d+)(?:\s*\"[^\"]*\")?\s*(\{[^}]*\})?", line)
            state = int(m.group(1))
            if m.group(2):
                acc.add(state)
        elif line.startswith("["):
            m = re.match(r"\[(.*)\]\s*(\d+)", line)
            edges.append((state, _letters(m.group(1), len(aps)), int(m.group(2))))
    assert set(aps) <= alphabet, (phi, aps, alphabet)
    scale = 2 ** (len(alphabet) - len(aps))
    vec = {start: 1}
    for _ in range(k):
        nxt: dict[int, int] = {}
        for q, n in vec.items():
            for src, letters, dst in edges:
                if src == q:
                    nxt[dst] = nxt.get(dst, 0) + n * letters * scale
        vec = nxt
    return sum(n for q, n in vec.items() if q in acc)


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
    if phi == psi:
        return 1.0
    sigma = atoms(phi) | atoms(psi)
    both = count(f"({phi}) & ({psi})", sigma, k)
    a, b = count(phi, sigma, k), count(psi, sigma, k)
    if both == 0 or a == 0 or b == 0 or (a <= 1 and b <= 1):
        return 0.0
    return 2 * math.log(both) / (math.log(a) + math.log(b))


def lift(sim, pairs) -> float:
    """Eq. (lift): mean over slots, 0 for a slot with one side absent."""
    return sum(sim(p, q) if p is not None and q is not None else 0.0
               for p, q in pairs) / len(pairs)
