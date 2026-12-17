"""Syntactic and semantic similarity of two LTL formulae, as the paper defines them.

synsim is Eq. (synsim) of the paper's repair section, semsim is Eq. (semsim)
with the count of Eq. (count) and the edge cases stated after it. Formulae are parsed by
this module's own parser (for sub-formulae) and translated by Spot's ltlf2dfa,
which reads them over finite traces, to a deterministic automaton with
accepting transitions. Nothing here calls the PEREDUR engine.
"""
from __future__ import annotations

import atexit
import functools
import json
import math
import multiprocessing.util
import os
import re
import subprocess
import tempfile
import threading
from array import array

LTLF2DFA = os.environ.get("LTLF2DFA", "ltlf2dfa")
K = 20  # the bound of the paper's worked example, and PEREDUR's
# Seconds each ltlf2dfa translation may take, or None for no limit. A
# formula that ran out is remembered, so a later count of it fails at once.
TIMEOUT: float | None = None
_TIMED_OUT: set[str] = set()
# PEREDUR's mtcount (tools/mtcount), which counts on Spot's automaton in
# process; None reads ltlf2dfa's --mtdfa-dot output here instead. Both give
# the same counts; mtcount skips writing and parsing an output that reaches
# gigabytes on the smart-home specifications.
MTCOUNT: str | None = os.environ.get("MTCOUNT") or None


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


_NODE = re.compile(r'(B\d+) \[shape=(\w+),.*?label="((?:[^"\\]|\\.)*)"'
                   r'.*?tooltip="([^"]*)"')
_EDGE = re.compile(r'([SB])(\d+) -> B(\d+) \[(?:style=(\w+), )?tooltip')
_TERM = re.compile(r"term\((\d+)\)")
_SINK = -1  # the state after the constant true: every trace from it accepts
_VAR, _TO, _FALSE = 0, 1, 2  # node kinds: a test, a transition, a rejection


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
    translation, so the automaton is read from --mtdfa-dot instead. That
    output runs to gigabytes, so it is read line by line into flat arrays,
    about 30 bytes a node. Spot declares every node before any edge, one
    variable level at a time from the top and the terminals last, so the
    declaration order puts each node before its children; each edge checks
    this.

    Returns (atoms, roots, kind, a, b): roots[s] is state s's node, and node
    i is a test of atom a[i] with children b[i] >> 32 (atom false) and
    b[i] & 0xFFFFFFFF (true), a transition to a[i] that accepts if b[i], or
    a rejection, as kind[i] is _VAR, _TO or _FALSE.
    """
    if phi in _TIMED_OUT:
        raise subprocess.TimeoutExpired(LTLF2DFA, TIMEOUT)
    with tempfile.TemporaryFile() as err, subprocess.Popen(
            [LTLF2DFA, "--mtdfa-dot", "-f", phi], stdout=subprocess.PIPE,
            stderr=err, text=True) as proc:
        expired = threading.Event()

        def expire():
            expired.set()
            proc.kill()

        timer = threading.Timer(TIMEOUT, expire) if TIMEOUT else None
        if timer:
            timer.start()
        try:
            parsed = _read_mtdfa(proc.stdout)
            proc.wait()
        finally:
            if timer:
                timer.cancel()
        if expired.is_set():
            _TIMED_OUT.add(phi)
            raise subprocess.TimeoutExpired(LTLF2DFA, TIMEOUT)
        if proc.returncode:
            err.seek(0)
            raise subprocess.CalledProcessError(
                proc.returncode, proc.args, stderr=err.read().decode())
    atoms_, roots, kind, a, b, closed = parsed
    assert closed and 0 in roots, (phi, "incomplete ltlf2dfa output")
    return atoms_, roots, kind, a, b


def _read_mtdfa(lines):
    """Parse --mtdfa-dot from an iterable of lines; see _mtdfa."""
    index = array("q")  # Spot's node number -> our index, -1 if none
    kind, a, b = array("b"), array("q"), array("q")
    names: dict[str, int] = {}
    roots: dict[int, int] = {}
    closed = False

    def at(number: int) -> int:
        return index[number] if number < len(index) else -1

    for line in lines:
        if line.rstrip() == "}":  # the graph's end; groups' ends are indented
            closed = True
            continue
        line = line.lstrip()
        if line.startswith("B") and " [shape=" in line:
            m = _NODE.match(line)
            number = int(m[1][1:])
            if number >= len(index):
                index.extend([-1] * (number + 1 - len(index)))
            index[number] = len(kind)
            if m[2] == "circle":
                atom = _atom_name(m[3])
                kind.append(_VAR)
                a.append(names.setdefault(atom, len(names)))
                b.append(-1)
            elif m[2] == "square":
                kind.append(_TO if m[3] == "1" else _FALSE)
                a.append(_SINK)
                b.append(1)
            else:
                term = int(_TERM.search(m[4])[1])
                kind.append(_TO)
                a.append(term >> 1)
                b.append(term & 1)
        elif " -> B" in line:
            m = _EDGE.match(line)
            child = at(int(m[3]))
            assert child >= 0, ("edge to an undeclared node", line)
            if m[1] == "S":
                roots[int(m[2])] = child
                continue
            parent = at(int(m[2]))
            assert 0 <= parent < child, ("node after its child", line)
            if b[parent] < 0:
                b[parent] = 0
            if m[4] == "dotted":
                b[parent] |= child << 32
            else:
                b[parent] |= child
    atoms_ = frozenset(names)
    assert len(atoms_) == len(names)
    return atoms_, roots, kind, a, b, closed


def _accepted(roots, kind, a, b, n: int, k: int) -> int:
    """Length-k traces over n atoms whose k-th transition accepts.

    Each step pushes the traces that reach each state down its BDD: a state
    with v traces puts v << n on its root, each test passes half its weight
    to either child, whichever atoms the path skips, and a transition hands
    its weight to its successor. Every path tests at most n atoms, so the
    halving is exact. Nodes are in declaration order, parents first.
    """
    if k < 1:
        return 0  # LTLf has no empty trace
    vec, full, size = {0: 1}, 1 << n, len(kind)
    for step in range(k):
        weight = [0] * size
        nxt: dict = {}
        accepted = 0
        for s, v in vec.items():
            if s == _SINK:
                nxt[_SINK] = nxt.get(_SINK, 0) + v * full
                accepted += v * full
            else:
                weight[roots[s]] += v << n
        for i in range(size):
            w = weight[i]
            if not w:
                continue
            op = kind[i]
            if op == _VAR:
                half, kids = w >> 1, b[i]
                weight[kids >> 32] += half
                weight[kids & 0xFFFFFFFF] += half
            elif op == _TO:
                nxt[a[i]] = nxt.get(a[i], 0) + w
                if b[i]:
                    accepted += w
        if step == k - 1:
            return accepted
        vec = nxt
    raise AssertionError("unreachable")


# Each process's mtcount --serve, as [k, Popen], started at its first count.
# Its cache keeps the automata of the formulae counted, so a run's original
# is translated once and a conjunction is a product of cached automata.
_SERVER: list = []
# A server whose memory passes this many bytes is restarted before its next
# request: Spot's BDD table never shrinks, so one large automaton would
# otherwise hold its memory for the rest of the worker's jobs.
SERVER_RSS = 4 << 30


def _stop_server() -> None:
    if _SERVER:
        _, proc = _SERVER.pop()
        proc.stdin.close()
        proc.kill()
        proc.wait()


def _rss(pid: int) -> int:
    try:
        with open(f"/proc/{pid}/statm") as f:
            return int(f.read().split()[1]) * os.sysconf("SC_PAGE_SIZE")
    except OSError:
        return 0


def _server(k: int):
    if _SERVER and (_SERVER[0][0] != k or _SERVER[0][1].poll() is not None
                    or _rss(_SERVER[0][1].pid) > SERVER_RSS):
        _stop_server()
    if not _SERVER:
        _SERVER.append([k, subprocess.Popen(
            [MTCOUNT, "-k", str(k), "--serve"], stdin=subprocess.PIPE,
            stdout=subprocess.PIPE, text=True, encoding="utf-8")])
    return _SERVER[0][1]


# A pool worker leaves by os._exit, which skips atexit but runs
# multiprocessing's finalizers.
atexit.register(_stop_server)
multiprocessing.util.Finalize(None, _stop_server, exitpriority=0)


def _request(request: list[str], key: str, k: int) -> dict:
    """mtcount's answer to one request, under the same timeout as ltlf2dfa.

    A request that runs out kills the server, its cache with it, and key
    is remembered as timed out, as _mtdfa does.
    """
    if key in _TIMED_OUT:
        raise subprocess.TimeoutExpired(MTCOUNT, TIMEOUT)
    proc = _server(k)
    expired = threading.Event()

    def expire():
        expired.set()
        proc.kill()

    timer = threading.Timer(TIMEOUT, expire) if TIMEOUT else None
    if timer:
        timer.start()
    try:
        proc.stdin.write(json.dumps(request, ensure_ascii=False) + "\n")
        proc.stdin.flush()
        line = proc.stdout.readline()
    except BrokenPipeError:
        line = ""
    finally:
        if timer:
            timer.cancel()
    if not line:
        _stop_server()
        if expired.is_set():
            _TIMED_OUT.add(key)
            raise subprocess.TimeoutExpired(MTCOUNT, TIMEOUT)
        raise subprocess.CalledProcessError(1, [MTCOUNT, "--serve"],
                                            stderr="mtcount stopped")
    result = json.loads(line)
    if "error" in result:
        raise subprocess.CalledProcessError(1, [MTCOUNT, key],
                                            stderr=result["error"])
    return result


def _mtcount(phi: str, k: int) -> tuple[frozenset, int]:
    """_own_count by mtcount."""
    result = _request(["count", phi], phi, k)
    return frozenset(result["atoms"]), int(result["count"])


def _conjunction(phi: str, psi: str) -> str:
    return f"({phi}) & ({psi})"


def _mtcount_and(phi: str, psi: str, k: int) -> tuple[frozenset, int]:
    """_own_count_and by mtcount: the product of phi's and psi's automata.

    An operand the server's cache has dropped is counted again first, each
    under its own timeout; if the two still do not fit together, the
    conjunction is translated whole, as without a server.
    """
    key = _conjunction(phi, psi)
    for _ in range(2):
        result = _request(["and", phi, psi], key, k)
        if "missing" not in result:
            return frozenset(result["atoms"]), int(result["count"])
        for operand in result["missing"]:
            _request(["count", operand], operand, k)
    return _mtcount(key, k)


@functools.lru_cache(maxsize=None)
def _own_count_and(phi: str, psi: str, k: int) -> tuple[frozenset, int]:
    """_own_count of the conjunction of phi and psi, with the atoms its
    automaton tests: by product under mtcount, else translated whole. The
    product's atoms can be more than the minimal automaton's, its count
    larger by the same factor, so count() scales both to one alphabet."""
    if MTCOUNT:
        return _mtcount_and(phi, psi, k)
    return _own_count(_conjunction(phi, psi), k)


@functools.lru_cache(maxsize=None)
def _own_count(phi: str, k: int) -> tuple[frozenset, int]:
    """The atoms phi's automaton tests, and its count over them alone."""
    if MTCOUNT:
        return _mtcount(phi, k)
    atoms_, roots, kind, a, b = _mtdfa(phi)
    return atoms_, _accepted(roots, kind, a, b, len(atoms_), k)


@functools.lru_cache(maxsize=None)
def count(phi: str, alphabet: frozenset[str], k: int = K) -> int:
    """Eq. (count): traces of length k over 2^alphabet that satisfy phi in LTLf.

    The automaton is deterministic, so the count is exact and a conjunction
    never counts more than either conjunct, which keeps semsim in [0, 1]. An
    atom of alphabet that the automaton does not test doubles the count at
    each step, so the automaton and its count depend on phi alone.
    """
    return _scaled(_own_count(phi, k), alphabet, k)


def _scaled(own: tuple[frozenset, int], alphabet: frozenset[str],
            k: int) -> int:
    aps, n = own
    assert aps <= alphabet, (aps, alphabet)
    return n << (k * (len(alphabet) - len(aps)))


@functools.lru_cache(maxsize=None)
def count_and(phi: str, psi: str, alphabet: frozenset[str], k: int = K) -> int:
    """count of the conjunction (phi) & (psi)."""
    return _scaled(_own_count_and(phi, psi, k), alphabet, k)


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
