"""Syntactic and semantic similarity of two LTL formulae, as the paper defines them.

synsim is Eq. (synsim) of the paper's repair section, semsim is Eq. (semsim)
with the count of Eq. (count) and the edge cases stated after it. Formulae are parsed by
this module's own parser (for sub-formulae) and translated by Spot's ltlf2dfa,
which reads them over finite traces, to a deterministic automaton with
accepting transitions. Nothing here calls the PEREDUR engine.
"""
from __future__ import annotations

import functools
import math
import os
import re
import subprocess

LTLF2DFA = os.environ.get("LTLF2DFA", "ltlf2dfa")
K = 20  # the bound of the paper's worked example, and PEREDUR's
# Seconds each ltlf2dfa translation may take, or None for no limit. A
# formula that ran out is remembered, so a later count of it fails at once.
TIMEOUT: float | None = None
_TIMED_OUT: set[str] = set()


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


_NODE = re.compile(r'^\s*(B\d+) \[shape=(\w+),.*?label="((?:[^"\\]|\\.)*)"'
                   r'.*?tooltip="([^"]*)"')
_EDGE = re.compile(r'^\s*([SB]\d+) -> (B\d+) \[(?:style=(\w+), )?tooltip')
_TERM = re.compile(r"term\((\d+)\)")
_SINK = -1  # the state after the constant true: every trace from it accepts


def _dot_string(text: str) -> str:
    return re.sub(r"\\(.)", r"\1", text)


def _atom_name(label: str) -> str:
    """An atom as Spot prints it, quoted when its name needs it, unquoted."""
    name = _dot_string(label)
    if len(name) >= 2 and name[0] == name[-1] == '"':
        name = _dot_string(name[1:-1])
    return name


def _mtdfa(phi: str):
    """ltlf2dfa's automaton for phi, as Spot builds it: an MTDFA, one BDD per
    state over the letter's atoms, whose terminals name the successor and
    whether the transition accepts. A trace of length k is accepted when its
    k-th transition accepts; the constant true leads to a state from which
    every trace accepts, and the constant false rejects.

    Spot's HOA printer writes each edge label as a sum of products, which on
    the smart-home specifications took a hundred times as long as the
    translation, so the automaton is read from --mtdfa-dot instead.
    Returns (atoms, roots, nodes): roots[s] is state s's node, and nodes maps
    a node to ("var", atom, lo, hi), ("term", dst, acc) or ("const", bool).
    """
    if phi in _TIMED_OUT:
        raise subprocess.TimeoutExpired(LTLF2DFA, TIMEOUT)
    try:
        dot = subprocess.run([LTLF2DFA, "--mtdfa-dot", "-f", phi], check=True,
                             capture_output=True, text=True,
                             timeout=TIMEOUT).stdout
    except subprocess.TimeoutExpired:
        _TIMED_OUT.add(phi)
        raise
    shape, label, tip, roots, lo, hi = {}, {}, {}, {}, {}, {}
    for line in dot.splitlines():
        m = _NODE.match(line)
        if m:
            shape[m[1]], label[m[1]], tip[m[1]] = m[2], m[3], m[4]
            continue
        m = _EDGE.match(line)
        if m and m[1].startswith("S"):
            roots[int(m[1][1:])] = m[2]
        elif m:
            (lo if m[3] == "dotted" else hi)[m[1]] = m[2]
    assert dot.rstrip().endswith("}") and 0 in roots, (phi, dot[:200])
    nodes, atoms_ = {}, set()
    for b, sh in shape.items():
        if sh == "circle":
            atom = _atom_name(label[b])
            atoms_.add(atom)
            nodes[b] = ("var", atom, lo[b], hi[b])
        elif sh == "square":
            nodes[b] = ("const", label[b] == "1")
        else:
            term = int(_TERM.search(tip[b])[1])
            nodes[b] = ("term", term >> 1, bool(term & 1))
    return frozenset(atoms_), roots, nodes


def _successors(roots, nodes, n: int) -> dict:
    """For each state, its successors as (dst, letters, acc): the letters
    over n atoms whose path through the state's BDD ends at that terminal.

    A node's count for a terminal halves its children's sum: each test
    splits the letters in two, whichever atoms the path skips.
    """
    memo: dict = {}

    def reach(b):
        if b not in memo:
            node = nodes[b]
            if node[0] == "term":
                memo[b] = {(node[1], node[2]): 1 << n}
            elif node[0] == "const":
                memo[b] = {(_SINK, True): 1 << n} if node[1] else {}
            else:
                low, high = reach(node[2]), reach(node[3])
                memo[b] = {t: (low.get(t, 0) + high.get(t, 0)) >> 1
                           for t in low.keys() | high.keys()}
        return memo[b]

    out = {s: [(d, c, acc) for (d, acc), c in reach(b).items()]
           for s, b in roots.items()}
    out[_SINK] = [(_SINK, 1 << n, True)]
    return out


def _paths(start, out: dict, k: int) -> int:
    """Length-k traces whose k-th transition accepts, in a deterministic
    automaton whose out[state] lists (dst, letters, acc)."""
    if k < 1:
        return 0  # LTLf has no empty trace
    vec = {start: 1}
    for _ in range(k - 1):
        nxt: dict = {}
        for src, n in vec.items():
            for dst, letters, _acc in out[src]:
                nxt[dst] = nxt.get(dst, 0) + n * letters
        vec = nxt
    return sum(n * letters for src, n in vec.items()
               for _dst, letters, acc in out[src] if acc)


@functools.lru_cache(maxsize=None)
def _own_count(phi: str, k: int) -> tuple[frozenset, int]:
    """The atoms phi's automaton tests, and its count over them alone."""
    atoms_, roots, nodes = _mtdfa(phi)
    return atoms_, _paths(0, _successors(roots, nodes, len(atoms_)), k)


@functools.lru_cache(maxsize=None)
def count(phi: str, alphabet: frozenset[str], k: int = K) -> int:
    """Eq. (count): traces of length k over 2^alphabet that satisfy phi in LTLf.

    The automaton is deterministic, so the count is exact and a conjunction
    never counts more than either conjunct, which keeps semsim in [0, 1]. An
    atom of alphabet that the automaton does not test doubles the count at
    each step, so the automaton and its count depend on phi alone.
    """
    aps, n = _own_count(phi, k)
    assert aps <= alphabet, (phi, aps, alphabet)
    return n << (k * (len(alphabet) - len(aps)))


@functools.lru_cache(maxsize=None)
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
