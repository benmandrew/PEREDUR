#!/usr/bin/env python3
"""Convert Spectra specifications (SYNTECH17) into PEREDUR PSP and FRETISH
specifications.

The input is a checkout of SpectraSynthesizer/spectra-specs. The importer reads
`SYNTECH17/all_realizable` and `SYNTECH17/all_unrealizable` (or the folders
given with `--folder`), and for each `.spectra` file builds an intermediate
specification: the atoms, and each assumption and guarantee as a PSP pattern
or a fixed raw-LTL entry. `--check` lowers each one to LTL and asks ltlsynt
whether it is realisable, so that the verdict can be compared with the folder
the file came from. The checkout is data: nothing in it is executed, and its
commit is read from `.git` without running git.

    python3 -I scripts/import_spectra.py CHECKOUT --check \\
        --manifest examples/psp-syntech/manifest.csv \\
        --psp-dir examples/psp-syntech/specs \\
        --fretish-dir examples/fretish-syntech/specs

`--psp-dir` writes `<name>.psp`, and `--fretish-dir` writes
`<name>/spec.json`, the layout of the FRETISH subjects under `examples/`,
which leaves room for a `fixes/` directory beside each. Both are written from
one intermediate specification, so they share every atom name and every
fixed entry. `fretish_requirement` maps each PSP entry to FRETISH: the three
globally and after-until shapes have an exact FRETISH sentence, and
existence between Q and R, which has none, becomes a fixed entry and stops
being weakenable. The manifest's `fretish_*` columns count the weakenable
slots left in FRETISH.

The subset of Spectra read is what SYNTECH17 uses:

- `env`, `sys` and `aux` variables of type boolean, an enumeration, a bounded
  integer `Int(a..b)` or a `type` alias of one, with array dimensions. `env`
  variables are inputs; `sys`, `aux` and monitor variables are outputs.
- `define`s, which may be Boolean or integer valued, and `predicate`s. Both are
  expanded by name, so `next(m)` inside a predicate reads the argument's
  variable one step on.
- `asm`/`assumption` and `gar`/`guarantee`, each optionally named, as an
  initial constraint (no operator, or `ini`), a safety constraint (`G`, `alw`)
  or a justice constraint (`GF`, `alwEv`). A safety or justice constraint whose
  body reads the current state only (no `next`, no `PREV`) is lifted to the
  PSP pattern it equals (`lift_constraint`): `G phi` to universality globally
  with S = phi, and `G F phi` to response globally with P = true and S = phi.
  Both are weakenable. Every other constraint becomes a fixed entry: the
  initial constraint at time 0, the safety one under `G`, the justice one under
  `G F`.
- `monitor`s: Spectra reads a monitor as neither an assumption nor a guarantee
  but as a value its constraints fix uniquely (user guide, 2021). The monitor
  is an output and its constraints become fixed guarantees, which is exact when
  they fix the value and leave the system no choice.
- `next(e)` and the past operator `PREV(e)` (also `Y`). A constraint holding
  PREV is shifted one step: `G phi` becomes `phi@0 & G(phi@1)`, where `phi@t`
  reads every variable `t` steps on and `PREV` at time 0 is false (Spectra's
  initial value of a PREV auxiliary). A define is expanded with the same
  shift, wherever it is used. The user guide (2021) defines `PREV phi` as
  "phi was true in the previous state" and says nothing of the first state,
  which has none; it notes that a violation of `alw (PREV(speed=0) ->
  speed=1)` "is only detected one step later", that is, on the transition
  into the state. A safety *assumption* drops `phi@0` (every `phi@t` before
  the shift) when it reads a system variable, and keeps `G(phi@1)`. The
  guide lets an initial assumption read environment variables only, so the
  system's first move cannot falsify an assumption in Spectra, and Spectra
  was found to skip that instance. Kept, with `PREV` false at time 0, it
  would let the system meet `A -> G` at once by falsifying `A`. A guarantee
  keeps `phi@0`. The guide holds a safety guarantee in the initial state
  too, over any variable, and the instance can only make the system's task
  harder, never easier; no probe has shown Spectra skipping it.
- The past operators `a SINCE b` (also `S`), `a TRIGGERED b` (`T`),
  `ONCE b` (`O`) and `HISTORICALLY a` (`H`) over the current state. Each
  `a SINCE b` gets a fresh input `p_since<k>` that reads as `PREV(a SINCE b)`:
  false at time 0 and `G(X p <-> (b | (a & p)))`, two fixed assumptions. The
  operator itself is then `b | (a & p)`, so it stays propositional and a
  pattern argument holding it stays weakenable. At time 0 it is b, as the
  Spectra user guide defines it. ONCE, HISTORICALLY and TRIGGERED reduce to
  SINCE (`Lowering.past`). The atom is an input rather than a monitor output
  because the assumptions read it: an output there would let the system
  falsify the assumption by breaking the atom's definition, as the four
  `monitor_in_assumptions` files below do. The environment can always keep
  the definition, since the next value depends on the current state alone.
- Arithmetic (`+ - * / mod`) and comparisons over bounded integers, evaluated
  by cases over the operands' values; a value outside a domain equals nothing,
  as in Spectra.
- `weight` declarations, which only matter to Spectra's quantitative
  synthesis, are dropped.
- Three of the 51 patterns of `SYNTECH17/patterns/DwyerPatterns.spectra`, the
  only three that SYNTECH17 calls. Each is a deterministic Buchi monitor in
  the library; its doc comment gives its LTL, and the monitor accepts exactly
  that LTL (checked with `autfilt --equivalent-to` when this importer was
  written):

  | Spectra call | PSP | LTL |
  |---|---|---|
  | `pRespondsToS(p, s)` | response, globally, P=p, S=s | `G(p -> F s)` |
  | `pHolds_afterQuntilR(p, q, r)` | universality, after Q until R, S=p | `G((q & !r) -> (p W r))` |
  | `pBecomesTrue_betweenQandR(p, q, r)` | existence, between Q and R, S=p | `G((q & !r & F r) -> (!r U (p & !r)))` |

  The name `pRespondsToS` reads backwards: s responds to p. Dwyer's single
  proposition is PSP's S in universality and existence, so `p` of the last two
  calls goes in S. The between monitor's doc comment gives the LTL
  `G((q & !r) -> (!r W (p & !r)))`, which is equivalent to the between row.
  A pattern call whose arguments use `next` is lowered to a fixed entry, since
  PSP's P, S, Q and R are propositional.
- One local `pattern` declaration, `respondsTo(trigger, response)`, which
  SYNTECH15 and forklift files declare with an auxiliary variable. It is
  recognised by its body, up to renaming (`pattern_shape`), and its calls
  are lowered as `pRespondsToS(trigger, response)` (`local_patterns` gives
  the argument).

Unsupported, and the specification is excluded with the reason: `counter`,
`trig`, `regexp`, any other local `pattern` declaration, any other library
pattern, `PREV` inside a pattern argument, a past operator over `next` or
`PREV`, and any import other than the Dwyer library.

Enumerations and bounded integers are bit-blasted with a log encoding, the
code of a value being its index in the domain. When the domain size is not a
power of two, a fixed non-weakenable entry `G(<valid codes>)` restricts the
code: an assumption for an `env` variable and a guarantee otherwise. Atom
names are the variable's name in snake_case behind a prefix for its kind
(`e_` env, `s_` sys, `a_` aux, `m_` monitor), with `__i<k>` for array cell
k and `__b<j>` for code bit j; a SINCE atom is `p_since<k>`. Every name is
lowercase and starts with one of those prefixes, so it passes the atom
screen (`src/runner/atom_names.hpp`) and no two kinds share a name.

Patterns are weakenable; fixed entries never are. Domain and monitor entries
stay fixed, so are never lifted.

An assumption or guarantee that is valid on its own is dropped
(`drop_valid`), and the manifest's `dropped_valid` column names each one
(`asm:` or `gar:` and its Spectra name, or `#` and its position on that side).
SYNTECH17 holds such tautologies, for example SimpleVehicle's
`G(forwarding -> senseMotor=DRIVE)` where `forwarding` already says
`senseMotor=DRIVE`. A valid guarantee makes PEREDUR's vacuity filter discard
every candidate that keeps it, so a run could score only its input. A valid
assumption constrains nothing. Dropping either leaves the specification
equivalent, so an earlier verdict still holds (`--reuse-verdicts`). Validity
is decided by `ltlfilt --equivalent-to=1` (`--ltlfilt`), on a Boolean
abstraction where the formula reads only the current and next states, with a
300 s limit; an undecided entry is kept.

The validation lowers a
specification to `(A1 & ... & An) -> (G1 & ... & Gm)` and calls
`ltlsynt --realizability --decompose=no` with every input and output named.
`--decompose=no` avoids the Spot 2.15.1 bug (Spot issue #651) that answers
UNREALIZABLE for some realisable specifications with a `G F` assumption.
Spectra decides GR(1) under its own semantics, and the LTL implication can
differ from it in edge cases (the system may violate a guarantee once the
environment can no longer meet an assumption), so a specification whose
verdict differs from its folder is excluded, as is one that times out.
On SYNTECH17 at aa9ddb4, 6 differ. Four unrealisable ones come out
realisable, and each has an assumption that reads a monitor
(`monitor_in_assumptions` in the manifest): the system can break the
monitor's guarantees and so falsify the assumption. One realisable
Elevator comes out unrealisable: its monitor constraints contradict each
other between floors, which this lowering reads as a guarantee the system
must keep and Spectra evidently does not. The sixth, an unrealisable
SimpleVehicle, comes out realisable for a reason not found.
"""

import argparse
import concurrent.futures
import csv
import json
import math
import re
import subprocess
import sys
import time
from pathlib import Path

DEFAULT_FOLDERS = ("SYNTECH17/all_realizable", "SYNTECH17/all_unrealizable")
# Spectra call -> (PSP pattern, scope, PSP field of each argument).
PATTERNS = {
    "pRespondsToS": ("response", "globally", ("p", "s")),
    "pHolds_afterQuntilR": ("universality", "afteruntil", ("s", "q", "r")),
    "pBecomesTrue_betweenQandR": ("existence", "between", ("s", "q", "r")),
}
EVENT_SCOPES = {"before", "after", "between", "afteruntil"}
LIBRARY_PATTERN_NAME = re.compile(r"^(pattern\d+|notP_globally|notP_beforeR|"
                                  r"pBecomesTrue_betweenQandR|"
                                  r"pHolds_afterQuntilR|pRespondsToS)$")
PREFIX = {"env": "e_", "sys": "s_", "aux": "a_", "monitor": "m_"}
CONSTRAINT_KINDS = {"G": "safety", "alw": "safety", "always": "safety",
                    "GF": "justice", "alwEv": "justice",
                    "alwaysEventually": "justice", "ini": "ini",
                    "initially": "ini"}
UNSUPPORTED_KEYWORDS = {"counter", "trig", "regexp"}
PAST_BINARY = {"SINCE": "SINCE", "S": "SINCE", "TRIGGERED": "TRIGGERED",
               "T": "TRIGGERED"}
PAST_UNARY = {"ONCE": "ONCE", "O": "ONCE", "HISTORICALLY": "HISTORICALLY",
              "H": "HISTORICALLY"}
# The one local pattern read, declared verbatim by 14 SYNTECH15 files and
# three forklift files. A local pattern is recognised by its body, up to the
# names of its parameters and variable (`pattern_shape`), not by its name.
RESPONDS_TO_TEXT = """
pattern respondsTo(trigger, response) {
  var boolean responded;
  responded;
  G (next(responded) iff (response or responded and !trigger));
  GF (responded);
}
"""
MAX_PREV_DEPTH = 4


class SpectraError(Exception):
    """A file this importer cannot read."""


class Unsupported(SpectraError):
    """A file using a Spectra construct this importer does not lower."""


# ---------------------------------------------------------------- lexing


def strip_comments(text):
    """Remove `/* */`, `//` and `--` comments, keeping line breaks."""
    text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group().count("\n"),
                  text, flags=re.S)
    text = re.sub(r"//[^\n]*", "", text)
    return re.sub(r"--[^\n]*", "", text)


TOKEN = re.compile(r"\s*(?:(?P<num>\d+)|(?P<id>[A-Za-z_][A-Za-z0-9_]*)|"
                   r"(?P<str>\"[^\"]*\")|"
                   r"(?P<op><->|->|!=|<=|>=|:=|\.\.|[=<>!&|+\-*/%()\[\]{},;:]))")


def tokenize(text):
    tokens, pos, text = [], 0, strip_comments(text)
    while True:
        m = TOKEN.match(text, pos)
        if not m:
            rest = text[pos:].strip()
            if not rest:
                return tokens
            raise SpectraError(f"cannot read {rest[:20]!r}")
        pos = m.end()
        kind = m.lastgroup
        tokens.append((kind, m.group(kind)))


# ---------------------------------------------------------------- parsing
#
# Expression nodes are tuples: ("num", n), ("bool", b), ("id", name),
# ("index", base, idx), ("call", name, args), ("not", e), ("neg", e),
# ("next", e), ("prev", e), ("bin", op, a, b), and ("past", op, ...) for
# SINCE, TRIGGERED, ONCE and HISTORICALLY.


class Parser:
    def __init__(self, tokens):
        self.toks = tokens
        self.i = 0

    def peek(self, k=0):
        j = self.i + k
        return self.toks[j] if j < len(self.toks) else (None, None)

    def at(self, value, k=0):
        return self.peek(k)[1] == value

    def take(self, value=None, kind=None):
        tok = self.peek()
        if tok[0] is None:
            raise SpectraError("unexpected end of file")
        if (value is not None and tok[1] != value) or \
                (kind is not None and tok[0] != kind):
            raise SpectraError(f"expected {value or kind}, found {tok[1]!r}")
        self.i += 1
        return tok[1]

    def accept(self, value):
        if self.at(value):
            self.i += 1
            return True
        return False

    # Precedence, lowest first, as in Spectra's grammar: -> (right
    # associative), <->, | and xor, &, relations, mod, + -, * /, the binary
    # past operators, then the unary operators.
    def expr(self):
        left = self.iff()
        if self.accept("->") or self.accept("implies"):
            return ("bin", "->", left, self.expr())
        return left

    def iff(self):
        left = self.disj()
        while self.accept("<->") or self.accept("iff"):
            left = ("bin", "<->", left, self.disj())
        return left

    def disj(self):
        left = self.conj()
        while True:
            if self.accept("|") or self.accept("or"):
                left = ("bin", "|", left, self.conj())
            elif self.accept("xor"):
                left = ("bin", "xor", left, self.conj())
            else:
                return left

    def conj(self):
        left = self.rel()
        while self.accept("&") or self.accept("and"):
            left = ("bin", "&", left, self.rel())
        return left

    def rel(self):
        left = self.remainder()
        for op in ("=", "!=", "<=", ">=", "<", ">"):
            if self.accept(op):
                return ("bin", op, left, self.remainder())
        return left

    def remainder(self):
        left = self.additive()
        if self.accept("mod") or self.accept("%"):
            return ("bin", "mod", left, self.additive())
        return left

    def additive(self):
        left = self.mult()
        while self.at("+") or self.at("-"):
            op = self.take()
            left = ("bin", op, left, self.mult())
        return left

    def mult(self):
        left = self.past_binary()
        while self.at("*") or self.at("/"):
            op = self.take()
            left = ("bin", op, left, self.past_binary())
        return left

    def past_binary(self):
        left = self.unary()
        while self.peek()[1] in PAST_BINARY and self.peek()[0] == "id":
            op = PAST_BINARY[self.take()]
            left = ("past", op, left, self.unary())
        return left

    def unary(self):
        if self.accept("!") or self.accept("not"):
            return ("not", self.unary())
        if self.accept("-"):
            return ("neg", self.unary())
        if self.at("PREV") or self.at("Y"):
            self.take()
            return ("prev", self.unary())
        if self.peek()[1] in PAST_UNARY:
            return ("past", PAST_UNARY[self.take()], self.unary())
        return self.primary()

    def primary(self):
        kind, value = self.peek()
        if kind == "num":
            self.take()
            return ("num", int(value))
        if self.accept("("):
            e = self.expr()
            self.take(")")
            return e
        if kind != "id":
            raise SpectraError(f"unexpected {value!r} in an expression")
        self.take()
        if value in ("TRUE", "true"):
            return ("bool", True)
        if value in ("FALSE", "false"):
            return ("bool", False)
        if value == "next":
            self.take("(")
            e = self.expr()
            self.take(")")
            return ("next", e)
        if value == "regexp":
            raise Unsupported("regexp")
        if self.accept("("):
            args = []
            if not self.at(")"):
                args.append(self.expr())
                while self.accept(","):
                    args.append(self.expr())
            self.take(")")
            return ("call", value, tuple(args))
        node = ("id", value)
        while self.accept("["):
            node = ("index", node, self.expr())
            self.take("]")
        return node

    # Types: boolean, Int(a..b), {A, B}, or an alias; then [n] dimensions.
    def type_expr(self):
        if self.accept("boolean"):
            base = ("bool",)
        elif self.accept("Int"):
            self.take("(")
            lo = self.signed_int()
            self.take("..")
            hi = self.signed_int()
            self.take(")")
            base = ("int", lo, hi)
        elif self.accept("{"):
            values = [self.take(kind="id")]
            while self.accept(","):
                values.append(self.take(kind="id"))
            self.take("}")
            base = ("enum", tuple(values))
        else:
            base = ("alias", self.take(kind="id"))
        dims = []
        while self.accept("["):
            dims.append(int(self.take(kind="num")))
            self.take("]")
        return base, tuple(dims)

    def signed_int(self):
        neg = self.accept("-")
        n = int(self.take(kind="num"))
        return -n if neg else n


def parse(text):
    """The declarations and constraints of a Spectra file, as a dict."""
    p = Parser(tokenize(text))
    out = {"imports": [], "types": {}, "vars": [], "defines": {},
           "predicates": {}, "monitors": [], "constraints": [],
           "patterns": {}, "dropped": []}

    def constraint_body():
        kind_tok = p.peek()[1]
        if kind_tok == "trig":
            raise Unsupported("trig")
        if kind_tok == "G" and p.at("F", 1):
            p.i += 2
            kind = "justice"
        elif kind_tok in CONSTRAINT_KINDS and p.peek()[0] == "id":
            p.take()
            kind = CONSTRAINT_KINDS[kind_tok]
        else:
            kind = "ini"
        e = p.expr()
        p.take(";")
        return kind, e

    while p.peek()[0] is not None:
        kw = p.take()
        if kw == "import":
            out["imports"].append(p.take(kind="str").strip('"'))
        elif kw in ("module", "spec"):
            out["name"] = p.take(kind="id")
            p.accept(";")
        elif kw == "type":
            name = p.take(kind="id")
            p.take("=")
            out["types"][name] = p.type_expr()
            p.accept(";")
        elif kw in ("env", "sys", "aux"):
            p.accept("keep")
            typ = p.type_expr()
            name = p.take(kind="id")
            p.take(";")
            out["vars"].append((kw, name, typ))
        elif kw == "define":
            while p.peek()[0] == "id" and p.at(":=", 1):
                name = p.take()
                p.take(":=")
                out["defines"][name] = p.expr()
                p.take(";")
        elif kw == "predicate":
            name = p.take(kind="id")
            p.take("(")
            params = []
            while not p.at(")"):
                typ = p.type_expr()
                params.append((p.take(kind="id"), typ))
                p.accept(",")
            p.take(")")
            if p.accept("{"):
                body = p.expr()
                p.accept(";")
                p.take("}")
            else:
                p.take(":")
                body = p.expr()
                p.take(";")
            out["predicates"][name] = (tuple(n for n, _ in params), body)
        elif kw == "monitor":
            typ = p.type_expr()
            name = p.take(kind="id")
            p.take("{")
            cons = []
            while not p.accept("}"):
                cons.append(constraint_body())
            out["monitors"].append((name, typ, cons))
        elif kw == "pattern":
            name = p.take(kind="id")
            p.take("(")
            params = []
            while not p.at(")"):
                params.append(p.take(kind="id"))
                p.accept(",")
            p.take(")")
            p.take("{")
            pvars, cons = [], []
            while not p.accept("}"):
                if p.accept("var"):
                    typ = p.type_expr()
                    pvars.append((p.take(kind="id"), typ))
                    p.take(";")
                else:
                    cons.append(constraint_body())
            out["patterns"][name] = (tuple(params), tuple(pvars),
                                     tuple(cons))
        elif kw == "weight":
            if p.peek()[0] == "id" and p.at(":", 1):
                p.i += 2
            p.accept("-")
            p.take(kind="num")
            p.expr()
            p.take(";")
            out["dropped"].append("weight")
        elif kw in ("asm", "assumption", "gar", "guarantee"):
            side = "assumption" if kw in ("asm", "assumption") \
                else "guarantee"
            name = None
            if p.peek()[0] == "id" and p.at(":", 1):
                name = p.take()
                p.take(":")
            kind, e = constraint_body()
            out["constraints"].append((side, name, kind, e))
        elif kw in UNSUPPORTED_KEYWORDS:
            raise Unsupported(kw)
        else:
            raise SpectraError(f"unexpected {kw!r} at the top level")
    return out


def pattern_shape(decl):
    """A local pattern's declaration with its parameters and variables
    renamed by position, so that two declarations with the same body up to
    those names compare equal."""
    params, pvars, cons = decl
    names = {n: ("param", i) for i, n in enumerate(params)}
    names.update({n: ("var", j) for j, (n, _) in enumerate(pvars)})

    def walk(node):
        if not isinstance(node, tuple):
            return node
        if node and node[0] == "id" and node[1] in names:
            return ("id", names[node[1]])
        return tuple(walk(x) for x in node)
    return (len(params), tuple(t for _, t in pvars),
            tuple((kind, walk(e)) for kind, e in cons))


RESPONDS_TO_SHAPE = pattern_shape(
    parse(RESPONDS_TO_TEXT)["patterns"]["respondsTo"])


def local_patterns(parsed):
    """Each local pattern as the library pattern it equals. `respondsTo`'s
    body equals `G(trigger -> F response)`: `responded` starts true, falls on
    a trigger without a response, and rises on a response, so it holds
    infinitely often exactly when every trigger is answered then or later
    (checked with Spot when this importer was written: the body's automaton,
    with `responded` projected away by `autfilt --remove-ap`, is equivalent
    to the response row). Any other local pattern is unsupported."""
    out = {}
    for name, decl in parsed["patterns"].items():
        if pattern_shape(decl) != RESPONDS_TO_SHAPE:
            raise Unsupported(f"local pattern {name}")
        out[name] = PATTERNS["pRespondsToS"]
    return out


# ---------------------------------------------------------------- formulas
#
# Propositional formulas are hash-consed: an id indexes FORMULAS, whose
# entries are ("T",), ("F",), ("ap", name, k) for the atom name read k steps
# on (k nested X), ("not", a), ("and", ids), ("or", ids), ("iff", a, b) and
# ("imp", a, b).


class FormulaId(int):
    """A formula id, kept apart from integer constants."""


class Formulas:
    def __init__(self):
        self.nodes, self.index = [], {}
        self.T = self._make(("T",))
        self.F = self._make(("F",))

    def _make(self, key):
        found = self.index.get(key)
        if found is None:
            found = FormulaId(len(self.nodes))
            self.nodes.append(key)
            self.index[key] = found
        return found

    def ap(self, name, k=0):
        return self._make(("ap", name, k))

    def neg(self, a):
        node = self.nodes[a]
        if a == self.T:
            return self.F
        if a == self.F:
            return self.T
        if node[0] == "not":
            return node[1]
        return self._make(("not", a))

    def _nary(self, op, items):
        unit, zero = (self.T, self.F) if op == "and" else (self.F, self.T)
        flat, seen = [], set()
        for a in items:
            parts = self.nodes[a][1] if self.nodes[a][0] == op else (a,)
            for b in parts:
                if b == zero:
                    return zero
                if b == unit or b in seen:
                    continue
                seen.add(b)
                flat.append(b)
        for b in flat:
            if self.neg(b) in seen:
                return zero
        if not flat:
            return unit
        if len(flat) == 1:
            return flat[0]
        return self._make((op, tuple(flat)))

    def conj(self, items):
        return self._nary("and", items)

    def disj(self, items):
        return self._nary("or", items)

    def iff(self, a, b):
        if a == b:
            return self.T
        if a == self.T:
            return b
        if b == self.T:
            return a
        if a == self.F:
            return self.neg(b)
        if b == self.F:
            return self.neg(a)
        if self.neg(a) == b:
            return self.F
        return self._make(("iff", a, b))

    def imp(self, a, b):
        if a == self.F or b == self.T or a == b:
            return self.T
        if a == self.T:
            return b
        if b == self.F:
            return self.neg(a)
        return self._make(("imp", a, b))

    def is_temporal(self, a, memo=None):
        memo = {} if memo is None else memo
        if a in memo:
            return memo[a]
        node = self.nodes[a]
        if node[0] == "ap":
            out = node[2] > 0
        elif node[0] in ("T", "F"):
            out = False
        elif node[0] in ("and", "or"):
            out = any(self.is_temporal(b, memo) for b in node[1])
        else:
            out = any(self.is_temporal(b, memo) for b in node[1:])
        memo[a] = out
        return out

    def atoms(self, a, out=None, memo=None):
        out = set() if out is None else out
        memo = set() if memo is None else memo
        if a in memo:
            return out
        memo.add(a)
        node = self.nodes[a]
        if node[0] == "ap":
            out.add(node[1])
        elif node[0] in ("and", "or"):
            for b in node[1]:
                self.atoms(b, out, memo)
        elif node[0] in ("not", "iff", "imp"):
            for b in node[1:]:
                self.atoms(b, out, memo)
        return out

    # Spot syntax. Binding strength: ! > & > | > -> and <->, so a child
    # is parenthesised when it binds no tighter than its parent.
    RANK = {"T": 9, "F": 9, "ap": 9, "not": 8, "and": 6, "or": 5,
            "imp": 3, "iff": 3}

    def show(self, a):
        node = self.nodes[a]
        op = node[0]
        if op == "T":
            return "true"
        if op == "F":
            return "false"
        if op == "ap":
            return "X(" * node[2] + node[1] + ")" * node[2]

        def child(b, strict=True):
            text = self.show(b)
            r = self.RANK[self.nodes[b][0]]
            mine = self.RANK[op]
            return f"({text})" if r < mine or (strict and r == mine and
                                                op in ("imp", "iff")) \
                else text
        if op == "not":
            return "!" + child(node[1])
        if op == "and":
            return " & ".join(child(b) for b in node[1])
        if op == "or":
            return " | ".join(child(b) for b in node[1])
        sym = "->" if op == "imp" else "<->"
        return f"{child(node[1])} {sym} {child(node[2])}"


# ---------------------------------------------------------------- semantics


class EnumLit(str):
    """An enumeration value. A value of a declared type carries its
    position in the type, which orders the values as Spectra does; a bare
    literal takes the position of the value it is compared with."""

    ordinal = None


class Var:
    def __init__(self, kind, name, base, dims, atom_base):
        self.kind, self.name, self.base, self.dims = kind, name, base, dims
        self.cells = {}  # index tuple -> (atom names, domain values)
        values = domain_values(base)
        nbits = max(1, math.ceil(math.log2(len(values)))) \
            if base[0] != "bool" else 0
        for idx in cell_indices(dims):
            name_ = atom_base + "".join(f"__i{i}" for i in idx)
            if base[0] == "bool":
                self.cells[idx] = ([name_], None)
            else:
                self.cells[idx] = ([f"{name_}__b{j}" for j in range(nbits)],
                                   values)


def domain_values(base):
    if base[0] == "bool":
        return (False, True)
    if base[0] == "int":
        return tuple(range(base[1], base[2] + 1))
    out = []
    for i, v in enumerate(base[1]):
        lit = EnumLit(v)
        lit.ordinal = i
        out.append(lit)
    return tuple(out)


def cell_indices(dims):
    if not dims:
        return [()]
    return [(i,) + rest for i in range(dims[0]) for rest in
            cell_indices(dims[1:])]


def snake(name):
    return re.sub(r"(?<=[a-z0-9])(?=[A-Z])", "_", name).lower()


class Lowering:
    """Evaluates parsed expressions to formulas over bit-blasted atoms."""

    def __init__(self, parsed):
        self.f = Formulas()
        self.parsed = parsed
        self.types = parsed["types"]
        self.defines = parsed["defines"]
        self.predicates = parsed["predicates"]
        self.vars = {}
        self.enum_values = set()
        self.prev_underflow = False
        self.define_cache = {}
        self.expanding = set()
        self.local_patterns = local_patterns(parsed)
        # (a, b) at time 0 -> the atom of `Y(a SINCE b)`, in creation order.
        self.since_atoms = {}
        decls = list(parsed["vars"]) + [("monitor", n, t)
                                        for n, t, _ in parsed["monitors"]]
        seen_atoms = {}
        for kind, name, (base, dims) in decls:
            base, dims = self.resolve(base, dims)
            if base[0] == "enum":
                self.enum_values.update(base[1])
            if name in self.vars:
                raise SpectraError(f"variable {name} declared twice")
            var = Var(kind, name, base, dims, PREFIX[kind] + snake(name))
            for atoms, _ in var.cells.values():
                for atom in atoms:
                    if atom in seen_atoms:
                        raise SpectraError(f"atom {atom} names both "
                                           f"{seen_atoms[atom]} and {name}")
                    seen_atoms[atom] = name
            self.vars[name] = var
        for base, _ in self.types.values():
            if base[0] == "enum":
                self.enum_values.update(base[1])

    def resolve(self, base, dims):
        seen = set()
        while base[0] == "alias":
            if base[1] not in self.types or base[1] in seen:
                raise SpectraError(f"unknown type {base[1]}")
            seen.add(base[1])
            inner, inner_dims = self.types[base[1]]
            base, dims = inner, inner_dims + dims
        return base, dims

    # A value is a formula id (Boolean), a Python int, an EnumLit, or a
    # dict from domain values to formula ids (one case per value, the cases
    # disjoint), and a list for an array.

    def cell_value(self, var, idx, k):
        atoms, values = var.cells[idx]
        if values is None:
            return self.f.ap(atoms[0], k)
        bits = [self.f.ap(a, k) for a in atoms]
        if isinstance(values[0], EnumLit):
            return {v: code_eq(self.f, bits, code)
                    for code, v in enumerate(values)}
        return BV(bits, values[0], len(values))

    def domain_constraint(self, var):
        """The formula restricting every cell's code to the domain, or None
        when every code is a value."""
        parts = []
        for idx, (atoms, values) in var.cells.items():
            if values is None or len(values) == 2 ** len(atoms):
                continue
            bits = [self.f.ap(a) for a in atoms]
            parts.append(code_lt(self.f, bits, len(values)))
        return self.f.conj(parts) if parts else None

    def eval(self, node, k, env):
        op = node[0]
        if op == "num":
            return node[1]
        if op == "bool":
            return self.f.T if node[1] else self.f.F
        if op == "id":
            return self.lookup(node[1], k, env)
        if op == "index":
            return self.index(node, k, env)
        if op == "call":
            return self.call(node, k, env)
        if op == "not":
            return self.f.neg(self.boolean(self.eval(node[1], k, env)))
        if op == "neg":
            return self.arith("-", 0, self.eval(node[1], k, env))
        if op == "next":
            return self.eval(node[1], k + 1, env)
        if op == "prev":
            if k == 0:
                self.prev_underflow = True
                return self.f.F
            return self.boolean(self.eval(node[1], k - 1, env))
        if op == "past":
            return self.past(node, k, env)
        if op == "bin":
            return self.binary(node[1], self.eval(node[2], k, env),
                               self.eval(node[3], k, env))
        raise SpectraError(f"cannot evaluate {op}")

    def past(self, node, k, env):
        """SINCE, TRIGGERED, ONCE and HISTORICALLY at time k. `a SINCE b`
        holds when b holds now, or held at some past state and a has held at
        every state after it up to now (Spectra user guide); at time 0 it is
        b. With y a fresh atom for `PREV(a SINCE b)`, false at time 0 and
        `G(X y <-> (b | (a & y)))`, it is `b | (a & y)`, which reads the
        current state only. The others reduce to it: `ONCE b` is
        `true SINCE b`, `HISTORICALLY a` is `!ONCE !a`, and `a TRIGGERED b`
        is `!(!a SINCE !b)`, as in NuSMV."""
        f = self.f
        op = node[1]
        left, right = (node[2], node[3]) if len(node) == 4 else (None,
                                                                   node[2])
        negate = op in ("TRIGGERED", "HISTORICALLY")

        def operand(e, t):
            if e is None:
                return f.T
            v = self.boolean(self.eval(e, t, env))
            return f.neg(v) if negate else v

        def a(t):
            return operand(left, t)

        def b(t):
            return operand(right, t)

        saved, self.prev_underflow = self.prev_underflow, False
        a0, b0 = a(0), b(0)
        if self.prev_underflow or f.is_temporal(a0) or f.is_temporal(b0):
            raise Unsupported(f"{op} over next or PREV")
        self.prev_underflow = saved
        name = self.since_atoms.setdefault(
            (a0, b0), f"p_since{len(self.since_atoms)}")
        out = f.disj([b(k), f.conj([a(k), f.ap(name, k)])])
        return f.neg(out) if negate else out

    def system_atoms(self):
        """The atoms of every variable the system controls."""
        return {atom for var in self.vars.values() if var.kind != "env"
                for atoms, _ in var.cells.values() for atom in atoms}

    def since_assumptions(self):
        """The fixed assumptions that define each SINCE atom. The atom is an
        input, so the environment must keep it true to the past to meet the
        assumptions, and always can, since its next value depends on the
        current state alone. As an output read by an assumption, the system
        could break its definition to falsify that assumption."""
        f = self.f
        out = []
        for (a0, b0), name in self.since_atoms.items():
            y = f.ap(name)
            out.append((name, f"!{name}"))
            out.append((name, f"G(X({name}) <-> "
                              f"({f.show(f.disj([b0, f.conj([a0, y])]))}))"))
        return out

    def lookup(self, name, k, env):
        if name in env:
            arg, arg_env = env[name]
            return self.eval(arg, k, arg_env)
        if name in self.defines:
            # The cache keeps whether the value read PREV at time 0, so that
            # a define reused from it still marks the underflow.
            key = (name, k)
            if key not in self.define_cache:
                if name in self.expanding:
                    raise SpectraError(f"define {name} is recursive")
                self.expanding.add(name)
                saved, self.prev_underflow = self.prev_underflow, False
                try:
                    value = self.eval(self.defines[name], k, {})
                    self.define_cache[key] = (value, self.prev_underflow)
                finally:
                    self.expanding.discard(name)
                    self.prev_underflow = saved
            value, underflow = self.define_cache[key]
            self.prev_underflow = self.prev_underflow or underflow
            return value
        if name in self.vars:
            var = self.vars[name]
            if var.dims:
                return [self.cell_value(var, idx, k) for idx in
                        cell_indices(var.dims)] if len(var.dims) == 1 \
                    else ArrayRef(self, var, (), k)
            return self.cell_value(var, (), k)
        if name in self.enum_values:
            return EnumLit(name)
        if self.is_pattern(name):
            raise SpectraError(f"pattern {name} inside an expression")
        raise SpectraError(f"unknown name {name}")

    def is_pattern(self, name):
        return name in PATTERNS or name in self.local_patterns or \
            bool(LIBRARY_PATTERN_NAME.match(name))

    def index(self, node, k, env):
        base = self.eval(node[1], k, env)
        idx = self.eval(node[2], k, env)
        if isinstance(base, ArrayRef):
            return base.at(idx)
        if not isinstance(base, list):
            raise SpectraError("indexing something that is not an array")
        return select(self, base, idx)

    def call(self, node, k, env):
        name, args = node[1], node[2]
        if name not in self.predicates:
            if self.is_pattern(name):
                raise SpectraError(f"pattern {name} inside an expression")
            raise SpectraError(f"unknown predicate {name}")
        params, body = self.predicates[name]
        if len(params) != len(args):
            raise SpectraError(f"{name} takes {len(params)} arguments")
        inner = {p: (a, env) for p, a in zip(params, args)}
        return self.boolean(self.eval(body, k, inner))

    def boolean(self, v):
        if not is_formula(v):
            raise SpectraError("a value that is not Boolean where a "
                               "Boolean is needed")
        return v

    def cases(self, v, limit=None):
        """A value as disjoint cases, one per value it can take."""
        if isinstance(v, dict):
            return v
        if isinstance(v, EnumLit) or is_const(v):
            return {v: self.f.T}
        if isinstance(v, BV):
            if limit is not None and v.n > limit:
                raise Unsupported("arithmetic over domains too large to "
                                  "enumerate")
            return {v.off + i: code_eq(self.f, v.bits, i)
                    for i in range(v.n)}
        raise SpectraError("a Boolean where a value is needed")

    def compare(self, op, a, b):
        """a op b over integers or enumerations, through the bit-vector
        comparators where one side is a variable."""
        f = self.f
        if isinstance(b, BV) and not isinstance(a, BV):
            a, b, op = b, a, FLIP[op]
        if isinstance(a, BV):
            if isinstance(b, BV) and b.off == a.off:
                return bv_compare(f, op, a.bits, b.bits)
            cb = self.cases(b, CASE_LIMIT)
            return f.disj([f.conj([g, const_compare(f, op, a, v)])
                           for v, g in cb.items()])
        ca, cb = self.cases(a), self.cases(b)
        if op not in ("=", "!=") and any(isinstance(v, EnumLit)
                                         for v in list(ca) + list(cb)):
            ca, cb = enum_ordinals(ca, cb)
        if len(ca) * len(cb) > CASE_LIMIT ** 2:
            raise Unsupported("a comparison over domains too large to "
                              "enumerate")
        return f.disj([f.conj([ca[x], cb[y]]) for x in ca for y in cb
                       if TESTS[op](x, y)])

    def binary(self, op, a, b):
        f = self.f
        if op in ("&", "|", "->", "<->", "xor"):
            a, b = self.boolean(a), self.boolean(b)
            if op == "&":
                return f.conj([a, b])
            if op == "|":
                return f.disj([a, b])
            if op == "->":
                return f.imp(a, b)
            if op == "<->":
                return f.iff(a, b)
            return f.neg(f.iff(a, b))
        if op in ("=", "!=") and is_formula(a) and is_formula(b):
            eq = f.iff(a, b)
            return eq if op == "=" else f.neg(eq)
        if is_formula(a) or is_formula(b):
            raise SpectraError(f"a Boolean operand of {op}")
        if op in TESTS:
            return self.compare(op, a, b)
        return self.arith(op, a, b)

    def arith(self, op, a, b):
        if is_const(a) and is_const(b):
            return int_op(op, a, b)
        if op in ("+", "-") and isinstance(a, BV) and is_const(b):
            return BV(a.bits, a.off + (b if op == "+" else -b), a.n)
        if op == "+" and isinstance(b, BV) and is_const(a):
            return BV(b.bits, b.off + a, b.n)
        ca, cb = self.cases(a, CASE_LIMIT), self.cases(b, CASE_LIMIT)
        groups = {}
        for x, fx in ca.items():
            for y, fy in cb.items():
                v = int_op(op, x, y)
                if v is not None:
                    groups.setdefault(v, []).append(self.f.conj([fx, fy]))
        return {v: self.f.disj(fs) for v, fs in groups.items()}


CASE_LIMIT = 256
TESTS = {"=": lambda x, y: x == y, "!=": lambda x, y: x != y,
         "<": lambda x, y: x < y, "<=": lambda x, y: x <= y,
         ">": lambda x, y: x > y, ">=": lambda x, y: x >= y}
FLIP = {"=": "=", "!=": "!=", "<": ">", "<=": ">=", ">": "<", ">=": "<="}


class BV:
    """A bounded integer: off plus the unsigned code in bits (least
    significant first), the code ranging over 0..n-1."""

    def __init__(self, bits, off, n):
        self.bits, self.off, self.n = bits, off, n


def code_eq(f, bits, code):
    """The code in bits equals code."""
    if not 0 <= code < 2 ** len(bits):
        return f.F
    return f.conj([b if (code >> j) & 1 else f.neg(b)
                   for j, b in enumerate(bits)])


def code_lt(f, bits, bound):
    """The code in bits is below bound, compared from the top bit down."""
    if bound <= 0:
        return f.F
    if bound >= 2 ** len(bits):
        return f.T
    out = f.F
    for j, b in enumerate(bits):
        # out: the code's low j bits are below bound's low j bits.
        out = f.disj([f.neg(b), out]) if (bound >> j) & 1 else \
            f.conj([f.neg(b), out])
    return out


def const_compare(f, op, bv, value):
    """bv op value, value an integer."""
    if isinstance(value, EnumLit):
        raise SpectraError("an integer compared with an enumeration value")
    k = value - bv.off
    if op == "=":
        return code_eq(f, bv.bits, k)
    if op == "!=":
        return f.neg(code_eq(f, bv.bits, k))
    if op == "<":
        return code_lt(f, bv.bits, k)
    if op == "<=":
        return code_lt(f, bv.bits, k + 1)
    if op == ">":
        return f.neg(code_lt(f, bv.bits, k + 1))
    return f.neg(code_lt(f, bv.bits, k))


def bv_compare(f, op, a, b):
    """a op b for two codes, padded with false to one width."""
    width = max(len(a), len(b))
    a = list(a) + [f.F] * (width - len(a))
    b = list(b) + [f.F] * (width - len(b))
    if op in ("=", "!="):
        eq = f.conj([f.iff(x, y) for x, y in zip(a, b)])
        return eq if op == "=" else f.neg(eq)
    if op in (">", ">="):
        a, b, op = b, a, FLIP[op]
    out = f.F if op == "<" else f.T
    for x, y in zip(a, b):
        # out: a's low bits are below (or at most) b's low bits.
        out = f.disj([f.conj([f.neg(x), y]),
                      f.conj([f.iff(x, y), out])])
    return out


class ArrayRef:
    """A multi-dimensional array, indexed one dimension at a time."""

    def __init__(self, low, var, prefix, k):
        self.low, self.var, self.prefix, self.k = low, var, prefix, k

    def at(self, idx):
        depth = len(self.prefix) + 1
        size = self.var.dims[len(self.prefix)]
        if depth == len(self.var.dims):
            cells = [self.low.cell_value(self.var, self.prefix + (i,), self.k)
                     for i in range(size)]
        else:
            cells = [ArrayRef(self.low, self.var, self.prefix + (i,), self.k)
                     for i in range(size)]
        return select(self.low, cells, idx)


def select(low, cells, idx):
    if is_const(idx):
        if not 0 <= idx < len(cells):
            raise SpectraError(f"index {idx} out of bounds")
        return cells[idx]
    cases = low.cases(idx, CASE_LIMIT)
    picks = [(cases[i], cells[i]) for i in range(len(cells)) if i in cases]
    f = low.f
    if any(isinstance(c, BV) for _, c in picks):
        picks = [(g, low.cases(c, CASE_LIMIT)) for g, c in picks]
    if all(is_formula(c) for _, c in picks):
        return f.disj([f.conj([g, c]) for g, c in picks])
    if all(isinstance(c, dict) for _, c in picks):
        out = {}
        for g, c in picks:
            for v, fv in c.items():
                out.setdefault(v, []).append(f.conj([g, fv]))
        return {v: f.disj(fs) for v, fs in out.items()}
    raise SpectraError("an array of arrays indexed by a variable")


def is_formula(v):
    return type(v) is FormulaId


def is_const(v):
    return type(v) is int


def enum_ordinals(ca, cb):
    """Two enumeration case maps keyed by position in their type."""
    pos = {}
    for v in list(ca) + list(cb):
        if not isinstance(v, EnumLit):
            raise SpectraError("an enumeration compared with an integer")
        if v.ordinal is not None:
            pos.setdefault(str(v), v.ordinal)
    try:
        return ({pos[str(v)]: g for v, g in ca.items()},
                {pos[str(v)]: g for v, g in cb.items()})
    except KeyError as exc:
        raise SpectraError(f"no order for {exc}") from None


def int_op(op, x, y):
    if isinstance(x, EnumLit) or isinstance(y, EnumLit):
        raise SpectraError("arithmetic on an enumeration value")
    if op == "+":
        return x + y
    if op == "-":
        return x - y
    if op == "*":
        return x * y
    if op == "/":
        return None if y == 0 else x // y
    if op == "mod":
        return None if y == 0 else x % y
    raise SpectraError(f"unknown operator {op}")


# ---------------------------------------------------------------- import


def pattern_ltl(pattern, fields, scope=None):
    """The LTL, in Spot syntax, of one of the three library patterns or of
    universality globally (a lifted safety constraint)."""
    g = {k: f"({v})" for k, v in fields.items()}
    if pattern == "response":
        return f"G({g['p']} -> F{g['s']})"
    if pattern == "universality" and scope == "globally":
        return f"G{g['s']}"
    if pattern == "universality":
        return f"G(({g['q']} & !{g['r']}) -> ({g['s']} W {g['r']}))"
    if pattern == "existence":
        return (f"G(({g['q']} & !{g['r']} & F{g['r']}) -> "
                f"(!{g['r']} U ({g['s']} & !{g['r']})))")
    raise ValueError(pattern)


def lower_constraint(low, kind, expr, side="guarantee"):
    """The LTL of an initial, safety or justice constraint, with PREV
    shifted away. Of a safety assumption, an instance before the shift
    (`phi@t` with t below the PREV depth) that reads a system variable is
    dropped, as the module docstring explains."""
    f = low.f
    if kind == "ini":
        return f.show(low.boolean(low.eval(expr, 0, {})))
    for depth in range(MAX_PREV_DEPTH + 1):
        low.prev_underflow = False
        body = low.boolean(low.eval(expr, depth, {}))
        if not low.prev_underflow:
            break
    else:
        raise Unsupported(f"PREV nested deeper than {MAX_PREV_DEPTH}")
    if kind == "justice":
        return f"G(F({f.show(body)}))" if body != f.T else "true"
    prefix = [low.boolean(low.eval(expr, t, {})) for t in range(depth)]
    if side == "assumption":
        system = low.system_atoms()
        prefix = [p for p in prefix if not f.atoms(p) & system]
    parts = [f.show(p) for p in prefix if p != f.T]
    if body != f.T:
        parts.append(f"G({f.show(body)})")
    return " & ".join(f"({p})" for p in parts) if len(parts) > 1 else \
        (parts[0] if parts else "true")


def import_spec(text, source="", commit=""):
    """The intermediate specification for one Spectra file."""
    parsed = parse(text)
    for imp in parsed["imports"]:
        if not imp.endswith("DwyerPatterns.spectra"):
            raise Unsupported(f"import {imp}")
    low = Lowering(parsed)
    f = low.f
    spec = {"source": source, "commit": commit, "in_atoms": [],
            "out_atoms": [], "assumptions": [], "guarantees": []}
    for var in low.vars.values():
        side = "in_atoms" if var.kind == "env" else "out_atoms"
        for atoms, _ in var.cells.values():
            spec[side].extend(atoms)
        dom = low.domain_constraint(var)
        if dom is not None:
            entry = {"fixed": f"G({f.show(dom)})", "name": f"domain:{var.name}",
                     "kind": "domain", "weakenable": False}
            spec["assumptions" if var.kind == "env" else "guarantees"] \
                .append(entry)
    for name, _, cons in parsed["monitors"]:
        for kind, expr in cons:
            if kind == "justice":
                raise SpectraError(f"justice in monitor {name}")
            spec["guarantees"].append({
                "fixed": lower_constraint(low, kind, expr, "guarantee"),
                "name": f"monitor:{name}", "kind": "monitor",
                "weakenable": False})
    for side, name, kind, expr in parsed["constraints"]:
        target = spec["assumptions" if side == "assumption" else "guarantees"]
        # `G p(...)` occurs on pattern calls in SYNTECH17 and Spectra
        # accepts it; G of a G-formula is the formula itself.
        if kind in ("ini", "safety") and expr[0] == "call" and \
                low.is_pattern(expr[1]):
            target.append(import_pattern(low, name, expr))
            continue
        lifted = lift_constraint(low, name, kind, expr)
        if lifted is not None:
            target.append(lifted)
            continue
        ltl = lower_constraint(low, kind, expr, side)
        if ltl == "true":
            continue
        target.append({"fixed": ltl, "name": name, "kind": kind,
                       "weakenable": False})
    for atom, ltl in low.since_assumptions():
        spec["assumptions"].append({"fixed": ltl, "name": f"past:{atom}",
                                    "kind": "past", "weakenable": False})
    spec["in_atoms"].extend(low.since_atoms.values())
    return spec


def lift_constraint(low, name, kind, expr):
    """A safety or justice constraint over the current state only, as the PSP
    pattern it equals: `G phi` is universality globally (S = phi) and `G F phi`
    is response globally (P = true, S = phi). None for anything else: an
    initial constraint, a body that reads `next` or `PREV`, or a constant
    body."""
    if kind not in ("safety", "justice"):
        return None
    f = low.f
    low.prev_underflow = False
    body = low.boolean(low.eval(expr, 0, {}))
    if low.prev_underflow or f.is_temporal(body) or body in (f.T, f.F):
        return None
    if kind == "safety":
        entry = {"pattern": "universality", "scope": "globally",
                 "s": f.show(body)}
    else:
        entry = {"pattern": "response", "scope": "globally", "p": "true",
                 "s": f.show(body)}
    entry.update({"name": name, "kind": f"lifted-{kind}", "weakenable": True})
    return entry


def import_pattern(low, name, expr):
    call, args = expr[1], expr[2]
    shape = low.local_patterns.get(call, PATTERNS.get(call))
    if shape is None:
        raise Unsupported(f"library pattern {call}")
    pattern, scope, fields = shape
    if len(args) != len(fields):
        raise SpectraError(f"{call} takes {len(fields)} arguments")
    f = low.f
    values = {}
    low.prev_underflow = False
    temporal = False
    for field, arg in zip(fields, args):
        v = low.boolean(low.eval(arg, 0, {}))
        if low.prev_underflow:
            raise Unsupported("PREV inside a pattern argument")
        temporal = temporal or f.is_temporal(v)
        values[field] = f.show(v)
    if temporal:
        return {"fixed": pattern_ltl(pattern, values), "name": name,
                "kind": "pattern-temporal-argument", "source_pattern": call,
                "weakenable": False}
    entry = {"pattern": pattern, "scope": scope}
    entry.update(values)
    entry.update({"name": name, "weakenable": True})
    return entry


def entry_ltl(entry):
    if "fixed" in entry:
        return entry["fixed"]
    return pattern_ltl(entry["pattern"],
                       {k: entry[k] for k in "psqr" if k in entry},
                       entry["scope"])


def spec_ltl(spec):
    """The specification as one LTL formula: assumptions imply guarantees."""
    g = " & ".join(f"({entry_ltl(e)})" for e in spec["guarantees"]) or "true"
    if not spec["assumptions"]:
        return g
    a = " & ".join(f"({entry_ltl(e)})" for e in spec["assumptions"])
    return f"({a}) -> ({g})"


def to_psp(spec):
    """The `.psp` document (schemas/psp-specification.schema.json)."""
    def req(e):
        if "fixed" in e:
            return {"fixed": e["fixed"]}
        out = {"pattern": e["pattern"], "scope": e["scope"]}
        out.update({k: e[k] for k in "psqr" if k in e})
        if not e.get("weakenable", True):
            out["weakenable"] = False
        return out
    return {"assumptions": [req(e) for e in spec["assumptions"]],
            "guarantees": [req(e) for e in spec["guarantees"]],
            "in_atoms": spec["in_atoms"], "out_atoms": spec["out_atoms"]}


def fretish_requirement(entry):
    """The FRETISH requirement (schemas/specification.schema.json) for one
    entry, and whether it stays weakenable. Three PSP shapes have an exact
    FRETISH sentence, each continual at Global scope, which lowers to
    `G(c -> body)`:

    - universality globally, S: condition true, `immediately`, response S,
      `G(true -> S)`;
    - response globally, P, S: condition P, `eventually`, response S,
      `G(P -> F S)`;
    - universality after Q until R, S: condition `Q & !R`, `until R`,
      response S, `G((Q & !R) -> (S W R))`.

    Existence between Q and R has none: FRETISH has no scope delimited by
    events, and no timing that is discharged when the interval never closes.
    It becomes a fixed entry carrying `pattern_ltl`, and stops being
    weakenable. A fixed entry keeps its LTL string."""
    if "fixed" in entry:
        return {"fixed": entry["fixed"]}, False
    shape = (entry["pattern"], entry["scope"])
    if shape == ("universality", "globally"):
        req = {"condition": "true", "condition-type": "continual",
               "response": entry["s"], "timing": {"type": "Immediately"}}
    elif shape == ("response", "globally"):
        req = {"condition": entry["p"], "condition-type": "continual",
               "response": entry["s"], "timing": {"type": "Eventually"}}
    elif shape == ("universality", "afteruntil"):
        req = {"condition": f"({entry['q']}) & !({entry['r']})",
               "condition-type": "continual", "response": entry["s"],
               "timing": {"type": "Until", "stop": entry["r"]}}
    else:
        return {"fixed": entry_ltl(entry)}, False
    weakenable = entry.get("weakenable", True)
    if not weakenable:
        req["weakenable"] = False
    return req, weakenable


def to_fretish(spec):
    """The FRETISH `spec.json` document, over the same atoms as `to_psp`, so
    the two languages share every atom name."""
    return {side: [fretish_requirement(e)[0] for e in spec[side]]
            for side in ("assumptions", "guarantees")} | {
        "in_atoms": spec["in_atoms"], "out_atoms": spec["out_atoms"]}


def fretish_ltl(req):
    """The LTL that PEREDUR's FRETISH lowering (`requirement_to_ltl` in
    src/requirement.cpp) gives a requirement `fretish_requirement` writes,
    spelt as it spells it."""
    if "fixed" in req:
        return req["fixed"]
    c, r = f"({req['condition']})", f"({req['response']})"
    timing = req["timing"]["type"]
    if timing == "Immediately":
        return f"G({c} -> ({r}))"
    if timing == "Eventually":
        return f"G({c} -> F{r})"
    if timing == "Until":
        return f"G({c} -> ({r} W ({req['timing']['stop']})))"
    raise ValueError(timing)


def fretish_spec_ltl(doc):
    """A FRETISH document as one LTL formula, as `spec_ltl` reads the
    intermediate specification."""
    g = " & ".join(f"({fretish_ltl(e)})" for e in doc["guarantees"]) or "true"
    if not doc["assumptions"]:
        return g
    a = " & ".join(f"({fretish_ltl(e)})" for e in doc["assumptions"])
    return f"({a}) -> ({g})"


def fretish_counts(spec):
    """Weakenable slots once the specification is written as FRETISH, where
    an existence-between entry is fixed."""
    out = {}
    for side in ("assumptions", "guarantees"):
        out[f"fretish_{side}_weakenable"] = sum(
            1 for e in spec[side] if fretish_requirement(e)[1])
    return out


def slot_counts(spec):
    """Weakenable, fixed and event-delimited slots, per side and in all."""
    out = {}
    for side in ("assumptions", "guarantees"):
        es = spec[side]
        out[f"{side}_weakenable"] = sum(1 for e in es if e["weakenable"])
        out[f"{side}_fixed"] = sum(1 for e in es if not e["weakenable"])
        out[f"{side}_event_scoped"] = sum(
            1 for e in es if e.get("scope") in EVENT_SCOPES)
    return out


def monitor_in_assumptions(spec):
    """Whether an assumption reads a monitor. Under `A -> G` the system can
    then break the monitor's guarantees to falsify the assumption, which
    Spectra, holding monitors outside both, does not allow."""
    names = set()
    for e in spec["assumptions"]:
        for key in ("fixed", "p", "s", "q", "r"):
            names.update(re.findall(r"\bm_\w+", e.get(key, "")))
    return bool(names)


# ---------------------------------------------------------------- checking


def realizable(spec, ltlsynt, timeout):
    """True, False, or the string 'timeout' or 'error: ...'."""
    cmd = [ltlsynt, "--realizability", "--decompose=no", "-F", "-"]
    if spec["in_atoms"]:
        cmd.append("--ins=" + ",".join(spec["in_atoms"]))
    if spec["out_atoms"]:
        cmd.append("--outs=" + ",".join(spec["out_atoms"]))
    try:
        res = subprocess.run(cmd, input=spec_ltl(spec), capture_output=True,
                             text=True, timeout=timeout, check=False)
    except subprocess.TimeoutExpired:
        return "timeout"
    first = res.stdout.strip().splitlines()[:1]
    if first == ["REALIZABLE"]:
        return True
    if first == ["UNREALIZABLE"]:
        return False
    return "error: " + (res.stderr.strip().splitlines() or ["?"])[0][:120]


def unwrap_globally(ltl):
    """`phi` when `ltl` is `G(phi)` as a whole, else None."""
    if not (ltl.startswith("G(") and ltl.endswith(")")):
        return None
    depth = 0
    for i, ch in enumerate(ltl[1:], 1):
        depth += {"(": 1, ")": -1}.get(ch, 0)
        if depth == 0 and i != len(ltl) - 1:
            return None
    return ltl[2:-1]


TEMPORAL_TOKEN = re.compile(r"\b[XFGURWM]\b")


def state_abstraction(ltl):
    """`ltl` as a Boolean formula, when it is `G(phi)` or `phi` with phi a
    Boolean combination of atoms under `X` chains: each `X^k(a)` becomes the
    fresh atom `a__x<k>`. Such an `ltl` is valid exactly when the Boolean
    formula is, since any assignment to the `X^k(a)` is met by some word at
    position 0. None for anything else."""
    body = unwrap_globally(ltl)
    body = ltl if body is None else body
    prev = None
    while prev != body:
        prev = body
        body = re.sub(r"\bX\((\w+)\)", r"\1__x", body)
    body = re.sub(r"(\w+?)((?:__x)+)\b",
                  lambda m: f"{m.group(1)}__x{len(m.group(2)) // 3}", body)
    return None if TEMPORAL_TOKEN.search(body) else body


def is_valid(ltl, ltlfilt, timeout):
    """Whether Spot (`ltlfilt --equivalent-to=1`) finds `ltl` valid. A
    formula over the current and next states is first reduced to a Boolean
    one (`state_abstraction`), which Spot decides in seconds where the LTL
    took minutes on some SYNTECH17 constraints. A timeout or a failure reads
    as not valid, so the entry is kept, as the vacuity filter keeps a
    candidate whose query times out."""
    query = state_abstraction(ltl) or ltl
    try:
        res = subprocess.run([ltlfilt, "--equivalent-to=1", "-f", query],
                             capture_output=True, text=True, timeout=timeout,
                             check=False)
    except subprocess.TimeoutExpired:
        print(f"validity check timed out: {ltl[:80]}", file=sys.stderr)
        return False
    return res.returncode == 0 and bool(res.stdout.strip())


def fretish_mismatches(spec, ltlfilt, timeout=60.0):
    """The labels of the entries whose FRETISH lowering (`fretish_ltl`) Spot
    does not find equivalent to `entry_ltl`. A fixed entry carries its LTL
    unchanged and is not asked about. A timeout counts as a mismatch."""
    bad = []
    for side in ("assumptions", "guarantees"):
        for index, entry in enumerate(spec[side]):
            if "fixed" in entry:
                continue
            want = entry_ltl(entry)
            got = fretish_ltl(fretish_requirement(entry)[0])
            try:
                res = subprocess.run(
                    [ltlfilt, f"--equivalent-to={want}", "-f", got],
                    capture_output=True, text=True, timeout=timeout,
                    check=False)
                same = res.returncode == 0 and bool(res.stdout.strip())
            except subprocess.TimeoutExpired:
                same = False
            if not same:
                bad.append(entry_label(side, index + 1, entry))
    return bad


def entry_label(side, position, entry):
    """The name of an entry for the manifest, behind its side (`asm:` or
    `gar:`): its Spectra name, or `#` and its 1-based position on that side
    of the intermediate specification when the constraint has none."""
    tag = "asm" if side == "assumptions" else "gar"
    return f"{tag}:{entry.get('name') or f'#{position}'}"


def drop_valid(spec, ltlfilt, timeout=300.0):
    """Remove every assumption and guarantee that is valid on its own, and
    record their labels in `spec["dropped_valid"]`.

    A valid guarantee makes PEREDUR's vacuity filter
    (`psp::specification_is_vacuous`) discard every candidate that keeps it,
    so a run could score nothing but its input. A valid assumption is `true`
    in the antecedent: it constrains nothing, and weakening it changes
    nothing. Dropping either leaves the specification equivalent."""
    dropped = []
    for side in ("assumptions", "guarantees"):
        kept = []
        for index, entry in enumerate(spec[side]):
            if is_valid(entry_ltl(entry), ltlfilt, timeout):
                dropped.append(entry_label(side, index + 1, entry))
            else:
                kept.append(entry)
        spec[side] = kept
    spec["dropped_valid"] = dropped
    return dropped


def read_commit(checkout):
    """The checked-out commit, read from `.git` without running git."""
    git = Path(checkout) / ".git"
    head = (git / "HEAD").read_text().strip()
    if not head.startswith("ref: "):
        return head
    ref = head[5:]
    loose = git / ref
    if loose.is_file():
        return loose.read_text().strip()
    packed = git / "packed-refs"
    if packed.is_file():
        for line in packed.read_text().splitlines():
            parts = line.split()
            if len(parts) == 2 and parts[1] == ref:
                return parts[0]
    raise SpectraError(f"cannot resolve {ref} in {git}")


MANIFEST_FIELDS = [
    "spec", "folder", "expected", "status", "reason", "verdict",
    "verdict_match", "ltlsynt_seconds", "in_atoms", "out_atoms",
    "assumptions_weakenable", "assumptions_fixed",
    "assumptions_event_scoped", "guarantees_weakenable", "guarantees_fixed",
    "guarantees_event_scoped", "weakenable", "event_scoped",
    "monitor_in_assumptions", "eval_candidate", "dropped_valid",
    "fretish_assumptions_weakenable", "fretish_guarantees_weakenable",
    "fretish_eval_candidate"]


def apply_verdict(row, verdict, secs):
    """Record an ltlsynt verdict (True, False, or the failure text) on a
    manifest row, excluding the specification unless it matches."""
    row["ltlsynt_seconds"] = f"{secs:.1f}"
    if verdict is True or verdict is False:
        row["verdict"] = "realizable" if verdict else "unrealizable"
        row["verdict_match"] = row["verdict"] == row["expected"]
        if not row["verdict_match"]:
            row.update(status="excluded",
                       reason="verdict differs from Spectra")
    else:
        row.update(status="excluded", reason=f"ltlsynt {verdict}",
                   verdict=verdict.split(":")[0])


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("checkout", help="spectra-specs checkout")
    ap.add_argument("--folder", action="append",
                    help="folder under the checkout (default: SYNTECH17 "
                         "all_realizable and all_unrealizable)")
    ap.add_argument("--commit", help="commit to record (default: read .git)")
    ap.add_argument("--intermediate-dir", type=Path,
                    help="write each intermediate specification here")
    ap.add_argument("--psp-dir", type=Path,
                    help="write each imported specification's .psp here")
    ap.add_argument("--fretish-dir", type=Path,
                    help="write each imported specification as FRETISH, "
                         "to <dir>/<name>/spec.json")
    ap.add_argument("--manifest", type=Path, help="write the CSV report")
    ap.add_argument("--check", action="store_true",
                    help="check each verdict with ltlsynt")
    ap.add_argument("--ltlsynt", default="ltlsynt")
    ap.add_argument("--ltlfilt", default="ltlfilt",
                    help="Spot's ltlfilt, to find valid constraints")
    ap.add_argument("--timeout", type=float, default=300.0)
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--reuse-verdicts", type=Path, metavar="CSV",
                    help="take the verdicts of an earlier manifest, and "
                         "with --check ask ltlsynt only about the rest")
    args = ap.parse_args(argv)

    checkout = Path(args.checkout)
    commit = args.commit or read_commit(checkout)
    rows, specs = [], {}
    for folder in args.folder or DEFAULT_FOLDERS:
        expected = "unrealizable" if "unrealizable" in folder \
            else "realizable"
        for path in sorted((checkout / folder).glob("*.spectra")):
            stem = path.stem
            row = {"spec": stem, "folder": folder, "expected": expected,
                   "status": "imported", "reason": ""}
            try:
                spec = import_spec(path.read_text(errors="replace"),
                                   f"{folder}/{path.name}", commit)
            except Unsupported as exc:
                row.update(status="excluded", reason=f"unsupported: {exc}")
            except SpectraError as exc:
                row.update(status="excluded", reason=f"parse: {exc}")
            else:
                specs[stem] = spec
            rows.append(row)

    def screen(stem):
        return stem, drop_valid(specs[stem], args.ltlfilt)
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        dropped = dict(pool.map(screen, sorted(specs)))
    for row in rows:
        spec = specs.get(row["spec"])
        if spec is None:
            continue
        row["dropped_valid"] = ";".join(dropped[row["spec"]])
        counts = slot_counts(spec)
        row.update(counts)
        row.update(fretish_counts(spec))
        row.update(in_atoms=len(spec["in_atoms"]),
                   out_atoms=len(spec["out_atoms"]),
                   weakenable=counts["assumptions_weakenable"] +
                   counts["guarantees_weakenable"],
                   event_scoped=counts["assumptions_event_scoped"] +
                   counts["guarantees_event_scoped"],
                   monitor_in_assumptions=monitor_in_assumptions(spec))

    by_stem = {r["spec"]: r for r in rows}
    if args.reuse_verdicts:
        with args.reuse_verdicts.open(newline="") as fh:
            for old in csv.DictReader(fh):
                row = by_stem.get(old["spec"])
                if row is None or old["spec"] not in specs or \
                        not old.get("verdict"):
                    continue
                verdict = {"realizable": True, "unrealizable": False}.get(
                    old["verdict"], old["reason"].removeprefix("ltlsynt "))
                apply_verdict(row, verdict, float(old["ltlsynt_seconds"]))
    if args.check:
        def job(stem):
            start = time.monotonic()
            verdict = realizable(specs[stem], args.ltlsynt, args.timeout)
            return stem, verdict, time.monotonic() - start
        todo = sorted(s for s in specs if "verdict" not in by_stem[s])
        with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
            for stem, verdict, secs in pool.map(job, todo):
                apply_verdict(by_stem[stem], verdict, secs)
                print(f"{stem}: {by_stem[stem].get('verdict')} "
                      f"({secs:.1f} s)", file=sys.stderr, flush=True)

    for row in rows:
        if row["status"] == "imported" and "guarantees_weakenable" in row:
            row["eval_candidate"] = (row["expected"] == "unrealizable" and
                                     row["guarantees_weakenable"] >= 2)
            row["fretish_eval_candidate"] = (
                row["expected"] == "unrealizable" and
                row["fretish_guarantees_weakenable"] >= 2)

    for stem, spec in specs.items():
        if args.intermediate_dir:
            args.intermediate_dir.mkdir(parents=True, exist_ok=True)
            (args.intermediate_dir / f"{stem}.json").write_text(
                json.dumps(spec, indent=1) + "\n")
        row = next(r for r in rows if r["spec"] == stem)
        if args.psp_dir and row["status"] == "imported":
            args.psp_dir.mkdir(parents=True, exist_ok=True)
            (args.psp_dir / f"{stem}.psp").write_text(
                json.dumps(to_psp(spec), indent=1) + "\n")
        if args.fretish_dir and row["status"] == "imported":
            if args.check:
                bad = fretish_mismatches(spec, args.ltlfilt)
                if bad:
                    raise SystemExit(f"{stem}: the FRETISH form of "
                                     f"{', '.join(bad)} differs from its PSP")
            target = args.fretish_dir / stem
            target.mkdir(parents=True, exist_ok=True)
            (target / "spec.json").write_text(
                json.dumps(to_fretish(spec), indent=1) + "\n")

    if args.manifest:
        args.manifest.parent.mkdir(parents=True, exist_ok=True)
        with args.manifest.open("w", newline="") as fh:
            w = csv.DictWriter(fh, MANIFEST_FIELDS, lineterminator="\n")
            w.writeheader()
            for row in rows:
                w.writerow({k: row.get(k, "") for k in MANIFEST_FIELDS})
    imported = sum(1 for r in rows if r["status"] == "imported")
    print(f"commit {commit}: {imported} imported, {len(rows) - imported} "
          f"excluded", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
