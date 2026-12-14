#!/usr/bin/env python3
"""Seeded faults of a realisable FRETISH specification, for
``scripts/seed_corpus.py --lang fretish``.

The fault classes are those of the FRETISH sideways corpus
(``experiments/2026-11-13-seeded-corpus/scripts/seed.py --sideways``). Nine
model a strengthening of one guarantee:

* ``tighten-within``: ``within n`` to ``within k``, ``k <= n - 2``, or to
  ``immediately``;
* ``bound-eventually``: ``eventually`` to ``within k`` (1 to 6) or
  ``immediately``;
* ``lengthen-for``: ``for n`` to ``for m``, ``n + 2 <= m <= 2n + 3``, or to
  ``always``;
* ``continual``: a trigger made continual (``upon c`` to ``whenever c``);
* ``widen-condition``: a conjunct dropped from the condition, or a continual
  condition with one conjunct set true;
* ``drop-guard``: a conjunct dropped from the antecedent of a response
  ``p -> r``;
* ``conjoin-output``: an output literal absent from the response conjoined to
  it (to the consequent of ``p -> r``);
* ``drop-disjunct``: a disjunct dropped from the response (from the
  consequent of ``p -> r``);
* ``conflict-output``: the negation of an output literal that another
  guarantee's consequent asserts conjoined to the response.

Three move a guarantee sideways: ``swap-signal`` (an atom occurrence in the
condition or response replaced by another atom of the same kind),
``flip-literal`` (an atom occurrence negated, or its negation removed) and
``reverse-implication`` (``p -> q`` to ``q -> p``). ``drop-assumption``
removes one assumption. A fixed or unweakenable requirement is never edited,
and an edit that leaves the requirement as it was is not a fault.

Unlike ``seed.py``, which drew a class and then applied it at random, each
class here lists every fault it makes, so that a step is drawn by the rule of
``sample-mutants --edit-sizes`` for the other languages: an assumption drop
with odds 0.1 when the specification has one, and otherwise a slot uniformly
among those with a fault, a class uniformly among the slot's, and a fault of
that class uniformly. Each step reads the specification as the earlier steps
left it, so edits can stack on one slot, and is labelled by its slot in the
base. ``write_candidates`` writes what ``sample-mutants`` writes:
``m<k>.json`` and ``index.tsv``.
"""

from __future__ import annotations

import copy
import json
import random
import re
from dataclasses import dataclass
from pathlib import Path

# The odds that a step drops an assumption, when there is one: the FRETISH
# sideways corpus's, and sample-mutants's for the other languages.
DROP_ASSUMPTION_ODDS = 0.1
# Draws made per candidate wanted before giving up, as sample-mutants makes.
DRAWS_PER_CANDIDATE = 20

# --- Propositional formulas: atoms, true, false, !, &, |, ->, <-> ----------

TOKEN = re.compile(r"\s*(<->|->|[()!&|]|[A-Za-z_][A-Za-z0-9_]*)")


@dataclass(frozen=True)
class F:
    op: str  # atom, not, and, or, imp, iff, true, false
    args: tuple = ()
    name: str = ""


def tokens(text: str) -> list[str]:
    pos, out = 0, []
    text = text.strip()
    while pos < len(text):
        m = TOKEN.match(text, pos)
        if not m:
            raise ValueError(f"bad token at {text[pos:]!r}")
        out.append(m.group(1))
        pos = m.end()
        while pos < len(text) and text[pos].isspace():
            pos += 1
    return out


def parse(text: str) -> F:
    toks = tokens(text)
    i = 0

    def peek() -> str | None:
        return toks[i] if i < len(toks) else None

    def take() -> str:
        nonlocal i
        i += 1
        return toks[i - 1]

    def iff() -> F:
        left = imp()
        while peek() == "<->":
            take()
            left = F("iff", (left, imp()))
        return left

    def imp() -> F:
        left = disj()
        if peek() == "->":
            take()
            return F("imp", (left, imp()))
        return left

    def disj() -> F:
        left = conj()
        while peek() == "|":
            take()
            left = F("or", (left, conj()))
        return left

    def conj() -> F:
        left = unary()
        while peek() == "&":
            take()
            left = F("and", (left, unary()))
        return left

    def unary() -> F:
        t = take()
        if t == "!":
            return F("not", (unary(),))
        if t == "(":
            inner = iff()
            if take() != ")":
                raise ValueError("unbalanced")
            return inner
        if t in ("true", "false"):
            return F(t)
        if re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", t):
            return F("atom", name=t)
        raise ValueError(f"unexpected {t!r}")

    f = iff()
    if i != len(toks):
        raise ValueError("trailing tokens")
    return f


def show(f: F) -> str:
    if f.op == "atom":
        return f.name
    if f.op in ("true", "false"):
        return f.op
    if f.op == "not":
        return f"!({show(f.args[0])})"
    sym = {"and": "&", "or": "|", "imp": "->", "iff": "<->"}[f.op]
    return f"({show(f.args[0])}) {sym} ({show(f.args[1])})"


def flatten(f: F, op: str) -> list[F]:
    if f.op == op:
        return flatten(f.args[0], op) + flatten(f.args[1], op)
    return [f]


def rebuild(parts: list[F], op: str) -> F:
    out = parts[0]
    for p in parts[1:]:
        out = F(op, (out, p))
    return out


def atoms(f: F) -> set[str]:
    if f.op == "atom":
        return {f.name}
    return set().union(*(atoms(a) for a in f.args)) if f.args else set()


def atom_paths(f: F, path: tuple = ()) -> list[tuple]:
    """Paths (child indices from the root) of every atom occurrence."""
    if f.op == "atom":
        return [path]
    return [q for k, a in enumerate(f.args)
            for q in atom_paths(a, path + (k,))]


def node_at(f: F, path: tuple) -> F:
    for k in path:
        f = f.args[k]
    return f


def replace_at(f: F, path: tuple, new: F) -> F:
    if not path:
        return new
    args = list(f.args)
    args[path[0]] = replace_at(args[path[0]], path[1:], new)
    return F(f.op, tuple(args), f.name)


def without(parts: list[F], k: int) -> list[F]:
    return parts[:k] + parts[k + 1:]


# --- Fault classes ------------------------------------------------------------
#
# Each takes the specification and one guarantee, and returns every
# requirement the class makes of it, in a fixed order.


def f_tighten_within(spec, g):
    t = g["timing"]
    if t.get("type") != "WithinTicks":
        return []
    n = t["ticks"]
    return ([{**g, "timing": {"type": "WithinTicks", "ticks": k}}
             for k in range(1, n - 1)]
            + [{**g, "timing": {"type": "Immediately"}}])


def f_bound_eventually(spec, g):
    if g["timing"].get("type") != "Eventually":
        return []
    return ([{**g, "timing": {"type": "Immediately"}}]
            + [{**g, "timing": {"type": "WithinTicks", "ticks": k}}
               for k in range(1, 7)])


def f_lengthen_for(spec, g):
    t = g["timing"]
    if t.get("type") != "ForTicks":
        return []
    n = t["ticks"]
    return ([{**g, "timing": {"type": "ForTicks", "ticks": m}}
             for m in range(n + 2, 2 * n + 4)]
            + [{**g, "timing": {"type": "Always"}}])


def f_continual(spec, g):
    if g.get("condition-type") != "trigger" or \
            g.get("condition", "true") == "true":
        return []
    return [{**g, "condition-type": "continual"}]


def f_widen_condition(spec, g):
    c = g.get("condition", "true")
    if c == "true":
        return []
    parts = flatten(parse(c), "and")
    if len(parts) > 1:
        return [{**g, "condition": show(rebuild(without(parts, k), "and"))}
                for k in range(len(parts))]
    if g.get("condition-type") == "continual":
        return [{**g, "condition": "true"}]
    return []


def f_drop_guard(spec, g):
    f = parse(g["response"])
    if f.op != "imp":
        return []
    ante = flatten(f.args[0], "and")
    if len(ante) < 2:
        return []
    return [{**g, "response": show(F("imp", (rebuild(without(ante, k), "and"),
                                             f.args[1])))}
            for k in range(len(ante))]


def conjoined(f: F, lit: F) -> F:
    """@p lit conjoined to @p f, or to its consequent when @p f is an
    implication, so the guard stays."""
    if f.op == "imp":
        return F("imp", (f.args[0], F("and", (f.args[1], lit))))
    return F("and", (f, lit))


def f_conjoin_output(spec, g):
    f = parse(g["response"])
    outs = sorted(set(spec["out_atoms"]) - atoms(f))
    out = []
    for name in outs:
        a = F("atom", name=name)
        out += [{**g, "response": show(conjoined(f, a))},
                {**g, "response": show(conjoined(f, F("not", (a,))))}]
    return out


def f_drop_disjunct(spec, g):
    f = parse(g["response"])
    target = f.args[1] if f.op == "imp" else f
    parts = flatten(target, "or")
    if len(parts) < 2:
        return []
    out = []
    for k in range(len(parts)):
        new_t = rebuild(without(parts, k), "or")
        new = F("imp", (f.args[0], new_t)) if f.op == "imp" else new_t
        out.append({**g, "response": show(new)})
    return out


def consequent_literals(f: F, outs: set[str]) -> list[F]:
    """Output literals asserted at the top of a response's consequent."""
    target = f.args[1] if f.op == "imp" else f
    lits = []
    for part in flatten(target, "and"):
        atom = part.args[0] if part.op == "not" else part
        if atom.op == "atom" and atom.name in outs:
            lits.append(part)
    return lits


def f_conflict_output(spec, g):
    outs = set(spec["out_atoms"])
    lits: list[F] = []
    for h in spec["guarantees"]:
        if h is g or "fixed" in h:
            continue
        for lit in consequent_literals(parse(h["response"]), outs):
            if lit not in lits:
                lits.append(lit)
    f = parse(g["response"])
    return [{**g, "response": show(conjoined(
        f, lit.args[0] if lit.op == "not" else F("not", (lit,))))}
        for lit in lits]


def formula_fields(g) -> list[str]:
    return [k for k in ("condition", "response")
            if g.get(k, "true") != "true"]


def f_swap_signal(spec, g):
    ins, outs = set(spec["in_atoms"]), set(spec["out_atoms"])
    out = []
    for key in formula_fields(g):
        f = parse(g[key])
        for path in atom_paths(f):
            name = node_at(f, path).name
            pool = sorted((ins if name in ins else outs if name in outs
                           else set()) - {name})
            out += [{**g, key: show(replace_at(f, path, F("atom", name=n)))}
                    for n in pool]
    return out


def f_flip_literal(spec, g):
    out = []
    for key in formula_fields(g):
        f = parse(g[key])
        for path in atom_paths(f):
            atom = node_at(f, path)
            if path and node_at(f, path[:-1]).op == "not":
                new = replace_at(f, path[:-1], atom)
            else:
                new = replace_at(f, path, F("not", (atom,)))
            out.append({**g, key: show(new)})
    return out


def f_reverse_implication(spec, g):
    f = parse(g["response"])
    if f.op != "imp":
        return []
    return [{**g, "response": show(F("imp", (f.args[1], f.args[0])))}]


STRONGER = {
    "tighten-within": f_tighten_within,
    "bound-eventually": f_bound_eventually,
    "lengthen-for": f_lengthen_for,
    "continual": f_continual,
    "widen-condition": f_widen_condition,
    "drop-guard": f_drop_guard,
    "conjoin-output": f_conjoin_output,
    "drop-disjunct": f_drop_disjunct,
    "conflict-output": f_conflict_output,
}
SIDEWAYS = {
    "swap-signal": f_swap_signal,
    "flip-literal": f_flip_literal,
    "reverse-implication": f_reverse_implication,
}
CLASSES = {**STRONGER, **SIDEWAYS}


def editable(g: dict) -> bool:
    return "fixed" not in g and g.get("weakenable", True) is not False


def live_guarantees(spec: dict) -> int:
    """The guarantees a fault can edit: neither fixed nor unweakenable."""
    return sum(editable(g) for g in spec["guarantees"])


def guarantee_faults(spec: dict, slot: int) -> dict[str, list[dict]]:
    """Every fault of guarantee @p slot, by class: the classes with none are
    left out."""
    g = spec["guarantees"][slot]
    if not editable(g):
        return {}
    out = {}
    for name, make in CLASSES.items():
        seen, faults = set(), []
        for new in make(spec, g):
            key = json.dumps(new, sort_keys=True)
            if new != g and key not in seen:
                seen.add(key)
                faults.append(new)
        if faults:
            out[name] = faults
    return out


def describe(req: dict) -> str:
    """One requirement on one line, for the before and after columns."""
    if "fixed" in req:
        return req["fixed"]
    return json.dumps(req, sort_keys=True)


@dataclass
class Step:
    slot: str
    edit: str
    before: str
    after: str
    stronger: bool


def seed_once(base: dict, n_edits: int, rng: random.Random):
    """@p base with @p n_edits faults composed, and the steps; None when the
    faults run out first."""
    spec = copy.deepcopy(base)
    # The base slot of each assumption still in the specification.
    asm_slots = list(range(len(spec.get("assumptions", []))))
    steps: list[Step] = []
    while len(steps) < n_edits:
        drops = [k for k, a in enumerate(spec.get("assumptions", []))
                 if editable(a)]
        if drops and rng.random() < DROP_ASSUMPTION_ODDS:
            k = drops[rng.randrange(len(drops))]
            steps.append(Step(f"assumption[{asm_slots[k]}]",
                              "drop-assumption",
                              describe(spec["assumptions"][k]), "(dropped)",
                              True))
            del spec["assumptions"][k]
            del asm_slots[k]
            continue
        slots = [k for k, g in enumerate(spec["guarantees"]) if editable(g)]
        while slots:
            k = slots[rng.randrange(len(slots))]
            faults = guarantee_faults(spec, k)
            if faults:
                break
            slots.remove(k)
        else:
            return None
        name = sorted(faults)[rng.randrange(len(faults))]
        new = faults[name][rng.randrange(len(faults[name]))]
        steps.append(Step(f"guarantee[{k}]", name,
                          describe(spec["guarantees"][k]), describe(new),
                          name in STRONGER))
        spec["guarantees"][k] = new
    return spec, steps


def serialise(spec: dict) -> str:
    return json.dumps(spec, indent=2) + "\n"


def write_candidates(base_path: Path, out: Path, edit_sizes: list[int],
                     max_candidates: int, seed: int) -> int:
    """Writes up to @p max_candidates candidates of the base as
    ``<out>/m<k>.json`` and ``<out>/index.tsv`` (file, slots, edits, rule,
    before, after), as ``sample-mutants --edit-sizes`` does: each takes a
    size uniformly from @p edit_sizes, and one whose text the base or an
    earlier candidate has is drawn again. Returns the count written."""
    base = json.loads(base_path.read_text())
    rng = random.Random(seed)
    out.mkdir(parents=True, exist_ok=True)
    seen = {json.dumps(base, sort_keys=True)}
    lines = ["file\tslots\tedits\trule\tbefore\tafter"]
    written = 0
    for _ in range(max_candidates * DRAWS_PER_CANDIDATE):
        if written >= max_candidates:
            break
        drawn = seed_once(base, edit_sizes[rng.randrange(len(edit_sizes))],
                          rng)
        if drawn is None:
            continue
        spec, steps = drawn
        key = json.dumps(spec, sort_keys=True)
        if key in seen:
            continue
        seen.add(key)
        name = f"m{written}.json"
        (out / name).write_text(serialise(spec))
        rule = "stronger" if all(s.stronger for s in steps) else "sideways"
        lines.append("\t".join([
            name, " ;; ".join(s.slot for s in steps),
            ",".join(s.edit for s in steps), rule,
            " ;; ".join(s.before for s in steps),
            " ;; ".join(s.after for s in steps)]))
        written += 1
    (out / "index.tsv").write_text("\n".join(lines) + "\n")
    return written
