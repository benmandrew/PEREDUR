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


@functools.lru_cache(maxsize=1 << 12)
def _dfa(phi: str):
    """ltlf2dfa's automaton for phi, as (aps, start, out).

    out maps each state to its edges (label, dst, acc), each label a DNF:
    a frozenset of cubes, as _cubes reads them.
    ltlf2dfa marks acceptance on transitions, so a trace of length k is
    accepted when the k-th transition of its one path carries the mark.
    """
    if phi in _TIMED_OUT:
        raise subprocess.TimeoutExpired(LTLF2DFA, TIMEOUT)
    try:
        hoa = subprocess.run([LTLF2DFA, "-H", "-f", phi], check=True,
                             capture_output=True, text=True,
                             timeout=TIMEOUT).stdout
    except subprocess.TimeoutExpired:
        _TIMED_OUT.add(phi)
        raise
    aps, start, out, state = [], None, {}, None
    for line in hoa.splitlines():
        if line.startswith("AP:"):
            aps = re.findall(r'"([^"]*)"', line)
        elif line.startswith("Start:"):
            start = int(line.split()[1])
        elif line.startswith("State:"):
            state = int(line.split()[1])
        elif line.startswith("["):
            m = re.match(r"\[(.*)\]\s*(\d+)\s*(\{[^}]*\})?", line)
            out.setdefault(state, []).append(
                (_cubes(m.group(1), aps), int(m.group(2)), m.group(3) is not None))
    assert "--END--" in hoa and start is not None, (phi, hoa)
    return frozenset(aps), start, out


_LITERAL = re.compile(r"(!?)(\d+)")
_BIT: dict[str, int] = {}  # each atom's bit in a cube's masks, per process


def _bit(atom: str) -> int:
    return _BIT.setdefault(atom, 1 << len(_BIT))


def _cubes(label: str, aps: list[str]) -> frozenset:
    """A HOA label, which Spot writes as a sum of products, as a set of cubes.

    A cube is a pair of masks (pos, neg) over the atoms' bits: the atoms it
    requires true and those it requires false.
    """
    out = set()
    for cube in label.split("|"):
        pos = neg = 0
        for lit in cube.split("&"):
            lit = lit.strip()
            if lit == "t":
                continue
            if lit == "f":
                break
            m = _LITERAL.fullmatch(lit)
            if not m:
                raise ValueError(f"label {label!r} is not a sum of products")
            if m.group(1):
                neg |= _bit(aps[int(m.group(2))])
            else:
                pos |= _bit(aps[int(m.group(2))])
        else:
            if not pos & neg:
                out.add((pos, neg))
    return frozenset(out)


_TRUE = frozenset({(0, 0)})


def _assign(cubes: frozenset, pos: int, neg: int) -> frozenset:
    """cubes with the atoms of pos set true and those of neg false."""
    fixed = ~(pos | neg)
    return frozenset((p & fixed, q & fixed) for p, q in cubes
                     if not (p & neg or q & pos))


@functools.lru_cache(maxsize=1 << 18)
def _letters(a: frozenset, n: int, b: frozenset = _TRUE) -> int:
    """Assignments to n atoms, those of a and b among them, that satisfy both
    the DNF a and the DNF b.

    Shannon expansion on the lowest atom either mentions, memoised, so the
    cost follows the labels' structure, not 2^n, and a conjunction of two
    labels is counted without multiplying out their cubes.
    """
    if not a or not b:
        return 0
    if (0, 0) in a:  # a cube with no literal makes the label true
        a = _TRUE
    if (0, 0) in b:
        b = _TRUE
    if a == _TRUE:
        a, b = b, a
    if a == _TRUE:
        return 1 << n
    if b != _TRUE and len(b) < len(a):
        a, b = b, a
    if len(a) == 1:  # fix the one cube's atoms, then count b on the rest
        ((pos, neg),) = a
        rest = n - (pos | neg).bit_count()
        return 1 << rest if b == _TRUE else _letters(_assign(b, pos, neg), rest)
    used = 0
    for p, q in a:
        used |= p | q
    for p, q in b:
        used |= p | q
    x = used & -used
    return (_letters(_assign(a, x, 0), n - 1, _assign(b, x, 0))
            + _letters(_assign(a, 0, x), n - 1, _assign(b, 0, x)))


def _paths(start, step, k: int) -> int:
    """Length-k traces whose k-th transition is accepting, in a deterministic
    automaton whose step(state) lists (dst, letters, acc)."""
    if k < 1:
        return 0  # LTLf has no empty trace
    vec = {start: 1}
    for _ in range(k - 1):
        nxt: dict = {}
        for src, n in vec.items():
            for dst, letters, _acc in step(src):
                nxt[dst] = nxt.get(dst, 0) + n * letters
        vec = nxt
    return sum(n * letters for src, n in vec.items()
               for _dst, letters, acc in step(src) if acc)


@functools.lru_cache(maxsize=None)
def _own_count(phi: str, k: int) -> tuple[frozenset, int]:
    """The atoms of phi's automaton, and its count over them alone."""
    aps, start, out = _dfa(phi)
    n = len(aps)
    return aps, _paths(start, lambda s: [(d, _letters(c, n), acc)
                                         for c, d, acc in out.get(s, ())], k)


@functools.lru_cache(maxsize=None)
def count(phi: str, alphabet: frozenset[str], k: int = K) -> int:
    """Eq. (count): traces of length k over 2^alphabet that satisfy phi in LTLf.

    The automaton is deterministic, so the count is exact and a conjunction
    never counts more than either conjunct, which keeps semsim in [0, 1]. An
    atom of alphabet outside phi's automaton doubles the count at each step,
    so the automaton and its count depend on phi alone.
    """
    aps, n = _own_count(phi, k)
    assert aps <= alphabet, (phi, aps, alphabet)
    return n << (k * (len(alphabet) - len(aps)))


@functools.lru_cache(maxsize=None)
def count_and(phi: str, psi: str, alphabet: frozenset[str], k: int = K) -> int:
    """count(phi & psi), on the product of phi's and psi's automata.

    The product of two deterministic automata is the deterministic automaton
    of the conjunction, with an accepting transition where both are accepting,
    so this equals count over ltlf2dfa's own automaton for the conjunction
    without translating it.
    """
    aps1, s1, out1 = _dfa(phi)
    aps2, s2, out2 = _dfa(psi)
    aps = aps1 | aps2
    assert aps <= alphabet, (phi, psi, aps, alphabet)
    n = len(aps)
    memo: dict = {}

    def step(pair):
        if pair not in memo:
            edges = []
            for c1, d1, acc1 in out1.get(pair[0], ()):
                for c2, d2, acc2 in out2.get(pair[1], ()):
                    letters = _letters(c1, n, c2)
                    if letters:
                        edges.append(((d1, d2), letters, acc1 and acc2))
            memo[pair] = edges
        return memo[pair]

    return _paths((s1, s2), step, k) << (k * (len(alphabet) - n))


@functools.lru_cache(maxsize=None)
def semsim(phi: str, psi: str, k: int = K) -> float:
    """Eq. (semsim), with the edge cases the paper states after it."""
    if phi == psi:
        return 1.0
    sigma = atoms(phi) | atoms(psi)
    a, b = count(phi, sigma, k), count(psi, sigma, k)
    if a == 0 or b == 0:
        return 1.0 if a == b else 0.0
    both = count_and(phi, psi, sigma, k)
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
