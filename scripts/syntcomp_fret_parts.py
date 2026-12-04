#!/usr/bin/env python3
"""Write parts.json for arbiter-family translations, for the by-parts check.

    syntcomp_fret_parts.py <corpus> <specs> <name>...

Each TLSF conjunct and each FRETISH requirement is classified by its content
(a request/grant pattern with its indices), and a part pairs one conjunct with
the requirements of the same class. `syntcomp_fret_check.py lower` then checks that the
parts cover every conjunct and every requirement exactly once, that each
context names an earlier part or an assumption, and that the conjuncts
rebuild the TLSF lowering exactly.

Contexts, each of which the TLSF formula keeps on both sides:
  pair   (r_i & X r_j) -> X^k(g_i & g_j) or F(g_i & g_j): the at-most-one
         ASSERT, under which g_i & g_j is false at every tick
  fb     the full arbiter's falling-edge ASSERT: the GUARANTEE r_i R !g_i,
         which supplies the trigger's tick-0 clause
  prio   G(r_m -> X(none U g_m)): the ASSUME G F !r_m
"""
import json
import re
import sys
from pathlib import Path

def section(text, name):
    m = re.search(name + r"\s*\{([^}]*)\}", text)
    return [a.strip() for a in m.group(1).split(";") if a.strip()] if m else []


def tlsf_class(sec, ln):
    if sec == "ASSUME":
        return ("gfm",) if "r_m" in ln else ("rrassume",)
    if sec == "GUARANTEE":
        if m := re.fullmatch(r"\(G \(\(r_(\d+)\) -> \(F \(g_\1\)\)\)\)", ln):
            return ("resp", m.group(1))
        if m := re.fullmatch(r"\(\(r_(\d+)\) R \(! \(g_\1\)\)\)", ln):
            return ("rel", m.group(1))
        if "(r_m) -> (X" in ln:
            return ("prio",)
    if sec == "ASSERT":
        if m := re.match(r"\(\(\(r_(\d+)\) && \(X \(r_(\d+)\)\)\) ->", ln):
            return ("pair", m.group(1), m.group(2))
        if m := re.fullmatch(r"\(! \(\(g_m\) && \(g_(\d+)\)\)\)", ln):
            return ("gm", m.group(1))
        if m := re.search(r"\(G \(! \(r_(\d+)\)\)\)", ln):
            return ("fa", m.group(1))
        if m := re.search(r"\(X \(\(! \(r_(\d+)\)\) && \(! \(g_\1\)\)\)\)", ln):
            return ("fb", m.group(1))
        if "r_" not in ln and "g_m" not in ln:
            return ("mutex",)
    raise SystemExit(f"unclassified {sec} conjunct: {ln}")


def fret_class(sec, r):
    c, resp, t = r["condition"], r["response"], r["timing"]["type"]
    if sec == "assumptions":
        return ("gfm",) if "request_m" in resp else ("rrassume",)
    if "request_m" in c or "request_m" in resp or "scope" in r:
        return ("prio",)
    if m := re.fullmatch(r"request_(\d+)", c):
        if t == "Eventually":
            return ("resp", m.group(1))
        if m2 := re.match(r"!?request_(\d+)", resp):
            return ("pair", m.group(1), m2.group(1))
    if m := re.fullmatch(r"grant_(\d+)", c):
        return ("fa", m.group(1))
    if m := re.fullmatch(r"!grant_(\d+)", c):
        return ("fb", m.group(1))
    if c == "true" and t == "Before":
        return ("rel", r["timing"]["stop"].split("_")[1])
    if c == "true" and t == "Always":
        if m := re.fullmatch(r"!\(grant_m & grant_(\d+)\)", resp):
            return ("gm", m.group(1))
        return ("mutex",)
    raise SystemExit(f"unclassified {sec} requirement: {r}")


def parts_for(name, text, spec):
    """The parts of one instance, from its TLSF text and its spec.json."""
    tl = {}
    for sec in ("ASSUME", "ASSERT", "GUARANTEE"):
        for i, ln in enumerate(section(text, sec)):
            key = tlsf_class(sec, ln)
            assert key not in tl, (name, key)
            tl[key] = f"{sec} {i}"
    fr: dict = {}
    for sec in ("assumptions", "guarantees"):
        for i, r in enumerate(spec[sec]):
            fr.setdefault(fret_class(sec, r), []).append(f"{sec} {i}")
    assert set(tl) == set(fr), (name, set(tl) ^ set(fr))
    mutex_ref = tl.get(("mutex",))
    parts = []
    for key in sorted(tl, key=lambda k: k[0] in ("pair", "fb", "prio")):
        ctx = []
        if key[0] == "pair":
            ctx = [mutex_ref]
        elif key[0] == "fb":
            ctx = [tl[("rel", key[1])]]
        elif key[0] == "prio":
            ctx = [tl[("gfm",)]]
        parts.append({"tlsf": tl[key], "fret": fr[key], "context": ctx})
    return parts


def main():
    corpus, specs, names = Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3:]
    for name in names:
        text = (corpus / name / "spec.tlsf").read_text()
        spec = json.loads((specs / name / "spec.json").read_text())
        parts = parts_for(name, text, spec)
        (specs / name / "parts.json").write_text(
            json.dumps({"parts": parts}, indent=1) + "\n")
    print(f"done {len(names)}")


if __name__ == "__main__":
    main()
