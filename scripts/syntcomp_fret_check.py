#!/usr/bin/env python3
"""Check FRETISH translations of the SYNTCOMP unrealisable corpus.

Layout, as in examples/syntcomp-unreal-fret/ (its TRANSLATING.md is the method):
  <specs>/<name>/spec.json      FRETISH translation, readable atom names
  <specs>/<name>/spec.psp       PSP translation, read the same way when no
                                spec.json is present (examples/syntcomp-real-psp)
  <specs>/<name>/atoms.json     {"readable": "original", ...}, a bijection
  <specs>/<name>/lift.json      optional: {"assume", "g0", "g1"} in original
                                atoms, for specs of shape g0 & (assume -> g1)
  <specs>/<name>/combos.json    optional: requirements that together translate
                                one source conjunct; each gets a drop query
  <specs>/<name>/parts.json     optional: the by-parts check's pairing of
                                source conjuncts with requirements
  <specs>/<name>/unrepresentable.json
                                {"conjunct": ..., "reason": ...} instead of
                                spec.json when no translation exists

Three verbs, so lowering runs locally and solving runs on a lab host
(syntcomp_fret_remote.sh):
  lower  <corpus> <specs> <queries.json> [--ltl BIN] [--only a,b]
  solve  <queries.json> <results.jsonl> [--black BIN] [--jobs N] [--timeout S]
  report <corpus> <specs> <queries.json> <results.jsonl> <out.csv>

A query is "phi xor psi"; UNSAT under black means equivalent. Each query is
also handed to `ltlfilt --equivalent-to`, and the two must agree.

The corpus is read in two layouts (tlsf_src): <corpus>/<name>/spec.tlsf for the
unrealisable corpus, and a flat <corpus>/<name>.tlsf for the SYNTCOMP 2026
lowered corpus (examples/syntcomp26/lowered). The nested layout is unchanged.
"""
from __future__ import annotations

import argparse
import concurrent.futures as cf
import csv
import hashlib
import json
import re
import subprocess
import sys
from pathlib import Path

TOKEN = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
KEYWORDS = {"G", "F", "X", "U", "R", "W", "M", "true", "false"}


def run(cmd: list[str], stdin: str | None = None, timeout: float = 120) -> str:
    out = subprocess.run(cmd, input=stdin, capture_output=True, text=True,
                         timeout=timeout)
    if out.returncode != 0:
        raise RuntimeError(f"{cmd[0]} exit {out.returncode}: {out.stderr.strip()}")
    return out.stdout


def tlsf_lowering(ltl_bin: str, path: Path) -> tuple[str, list[str], list[str]]:
    text = run([ltl_bin, str(path)])
    combined = next(ln.split("combined LTL:", 1)[1].strip()
                    for ln in text.splitlines() if "combined LTL:" in ln)
    src = path.read_text()

    def block(name: str) -> list[str]:
        m = re.search(name + r"\s*\{([^}]*)\}", src)
        return [a.strip() for a in m.group(1).split(";") if a.strip()] if m else []
    return combined, block("INPUTS"), block("OUTPUTS")


def tlsf_sections(ltl_bin: str, path: Path) -> tuple[dict[str, list[str]], str]:
    """The conjuncts `ltl` prints per TLSF section, and its combined LTL."""
    secs: dict[str, list[str]] = {"ASSUME": [], "ASSERT": [], "GUARANTEE": []}
    cur = None
    combined = ""
    for ln in run([ltl_bin, str(path)]).splitlines():
        s = ln.strip()
        if s.startswith("combined LTL:"):
            combined = s.split(":", 1)[1].strip()
        elif s.rstrip(":") in secs and s.endswith(":"):
            cur = secs[s.rstrip(":")]
        elif s and cur is not None and ln.startswith("    "):
            cur.append(s)
    return secs, combined


def rebuild(secs: dict[str, list[str]]) -> str:
    """The combined LTL `ltl` prints, rebuilt from its sections."""
    def fold(xs: list[str]) -> str:
        acc = xs[0]
        for x in xs[1:]:
            acc = f"({acc}) & ({x})"
        return acc
    body = [f"G({fold(secs['ASSERT'])})"] if secs["ASSERT"] else []
    body += [fold(secs["GUARANTEE"])] if secs["GUARANTEE"] else []
    b = f"({body[0]}) & ({body[1]})" if len(body) == 2 else body[0]
    return f"({fold(secs['ASSUME'])}) -> ({b})" if secs["ASSUME"] else b


def part_queries(secs: dict[str, list[str]], combined: str, parts: list[dict],
                 fa: list[str], fg: list[str]) -> dict[str, list[str]]:
    """By-parts check. Orig is A -> (G(asserts) & guarantees), and G
    distributes over &, so the formula is a conjunction of G(assert_i) and
    guarantee_j under the assumptions. A part pairs one TLSF conjunct t with
    FRETISH requirements f and is checked as (ctx -> t) == (ctx -> f), that
    is, ctx entails t <-> f. The whole is equivalent when every conjunct and
    every requirement is in exactly one part, each part's context is earlier
    parts' TLSF conjuncts or assumptions (acyclic: circular contexts are
    unsound), and assumption parts use only earlier assumption parts."""
    if rebuild(secs) != combined:
        raise ValueError("TLSF sections do not rebuild the combined LTL")

    def tlsf(ref: str) -> str:
        sec, i = ref.split()
        f = secs[sec][int(i)]
        return f"G({f})" if sec == "ASSERT" else f

    def fret(ref: str) -> str:
        sec, i = ref.split()
        return {"assumptions": fa, "guarantees": fg}[sec][int(i)]
    want_t = {f"{s} {i}" for s, xs in secs.items() for i in range(len(xs))}
    want_f = {f"assumptions {i}" for i in range(len(fa))} | \
        {f"guarantees {i}" for i in range(len(fg))}
    seen_t: list[str] = []
    seen_f: list[str] = []
    out = {}
    for k, p in enumerate(parts):
        t, fs, ctx = p["tlsf"], p["fret"], p["context"]
        on_assume = t.startswith("ASSUME")
        if any(f.startswith("assumptions") != on_assume for f in fs):
            raise ValueError(f"part {k} mixes assumptions and guarantees")
        for c in ctx:
            if c not in seen_t and not (c.startswith("ASSUME") and not on_assume):
                raise ValueError(f"part {k}: context {c} is not an earlier part")
            if on_assume and not c.startswith("ASSUME"):
                raise ValueError(f"part {k}: assumption context {c}")
        seen_t.append(t)
        seen_f += fs
        lhs, rhs = tlsf(t), conj([fret(f) for f in fs])
        if ctx:
            c = conj([tlsf(x) for x in ctx])
            lhs, rhs = f"({c}) -> ({lhs})", f"({c}) -> ({rhs})"
        out[f"part_{k}"] = [lhs, rhs]
    if sorted(seen_t) != sorted(want_t) or len(seen_t) != len(set(seen_t)):
        raise ValueError("parts do not cover each TLSF conjunct exactly once")
    if sorted(seen_f) != sorted(want_f) or len(seen_f) != len(set(seen_f)):
        raise ValueError("parts do not cover each requirement exactly once")
    return out


def _close(f: str, i: int) -> int:
    depth = 0
    for j in range(i, len(f)):
        depth += (f[j] == "(") - (f[j] == ")")
        if depth == 0:
            return j
    raise ValueError(f"unbalanced parentheses: {f}")


def _strip(f: str) -> str:
    f = f.strip()
    while f.startswith("(") and _close(f, 0) == len(f) - 1:
        f = f[1:-1].strip()
    return f


def _top_and(f: str) -> list[str]:
    parts, depth, start, i = [], 0, 0, 0
    while i < len(f):
        c = f[i]
        if c in "()":
            depth += 1 if c == "(" else -1
        elif depth == 0 and c == "&":
            parts.append(f[start:i])
            i += 2 if f.startswith("&&", i) else 1
            start = i
            continue
        i += 1
    parts.append(f[start:])
    return [_strip(x) for x in parts]


def split_conjuncts(f: str) -> list[str]:
    """The conjuncts of f, flattening & and && and distributing G over a
    conjunction: G(a & b) is G a & G b. Both steps are identities, so the
    conjunction of the result is equivalent to f."""
    f = _strip(f)
    ps = _top_and(f)
    if len(ps) > 1:
        return [c for x in ps for c in split_conjuncts(x)]
    if f[:1] == "G" and f[1:2] in (" ", "("):
        body = _strip(f[1:])
        if len(_top_and(body)) > 1:
            return [f"G({c})" for c in split_conjuncts(body)]
    return [f]


def lift_part_queries(side: str, target: str, reqs: list[str], sec: str,
                      parts: list[dict]) -> dict[str, list[str]]:
    """By-parts check of one lift query, conj(reqs) == target, which has no
    implication: both sides are conjunctions. A part pairs source conjuncts
    (indices into split_conjuncts(target)) with requirements of section sec,
    checked as (ctx -> conj(source)) == (ctx -> conj(fret)), where ctx is
    source conjuncts of earlier parts. Every conjunct and requirement must
    be in exactly one part."""
    src = split_conjuncts(target)
    seen_s: list[int] = []
    seen_f: list[int] = []
    out = {}
    for k, p in enumerate(parts):
        for c in p["context"]:
            if c not in seen_s:
                raise ValueError(f"lift part {k}: context {c} is not an earlier part")
        fs = []
        for ref in p["fret"]:
            rsec, i = ref.split()
            if rsec != sec:
                raise ValueError(f"lift part {k}: {ref} is not in {sec}")
            fs.append(int(i))
        seen_s += p["source"]
        seen_f += fs
        lhs = conj([src[i] for i in p["source"]])
        rhs = conj([reqs[i] for i in fs])
        if p["context"]:
            c = conj([src[i] for i in p["context"]])
            lhs, rhs = f"({c}) -> ({lhs})", f"({c}) -> ({rhs})"
        out[f"liftpart_{side}_{k}"] = [lhs, rhs]
    if sorted(seen_s) != list(range(len(src))):
        raise ValueError(f"lift parts do not cover each {side} conjunct exactly once")
    if sorted(seen_f) != list(range(len(reqs))):
        raise ValueError(f"lift parts do not cover each {sec} requirement exactly once")
    return out


def fret_lowering(ltl_bin: str, path: Path) -> tuple[list[str], list[str]]:
    lines = run([ltl_bin, str(path)]).splitlines()
    assumptions: list[str] = []
    guarantees: list[str] = []
    kind = None
    for ln in lines:
        s = ln.strip()
        if s.startswith("[assumption]"):
            kind = assumptions
        elif s.startswith("[guarantee]"):
            kind = guarantees
        elif s.startswith("LTL:"):
            assert kind is not None, path
            kind.append(s[4:].strip())
    return assumptions, guarantees


def conj(parts: list[str]) -> str:
    return " & ".join(f"({p})" for p in parts) if parts else "true"


def rename(formula: str, mapping: dict[str, str]) -> str:
    return TOKEN.sub(lambda m: mapping.get(m.group(0), m.group(0)), formula)


def atoms_of(formula: str) -> set[str]:
    return {t for t in TOKEN.findall(formula) if t not in KEYWORDS}


def tlsf_src(corpus: Path, name: str) -> Path:
    """The TLSF source for a spec. Two layouts: the unrealisable corpus keeps
    <corpus>/<name>/spec.tlsf; the SYNTCOMP 2026 lowered corpus keeps a flat
    <corpus>/<name>.tlsf. The flat path is tried only when the nested one is
    absent, so the nested corpus reads exactly as before."""
    nested = corpus / name / "spec.tlsf"
    return nested if nested.is_file() else corpus / f"{name}.tlsf"


def spec_file(d: Path) -> Path | None:
    """The translation file in a spec directory: spec.json for FRETISH,
    spec.psp for PSP. `ltl` lowers both to the same [assumption]/[guarantee]
    LTL lines, so the equivalence check reads them the same way."""
    for base in ("spec.json", "spec.psp"):
        if (d / base).is_file():
            return d / base
    return None


def lower(args: argparse.Namespace) -> None:
    corpus, specs = Path(args.corpus), Path(args.specs)
    only = set(args.only.split(",")) if args.only else None
    queries: dict[str, dict] = {}
    for d in sorted(p for p in specs.iterdir() if p.is_dir()):
        if only and d.name not in only:
            continue
        sf = spec_file(d)
        if sf is None:
            continue
        entry: dict = {"queries": {}}
        try:
            orig, ins, outs = tlsf_lowering(args.ltl, tlsf_src(corpus, d.name))
            mapping = json.loads((d / "atoms.json").read_text())
            if len(set(mapping.values())) != len(mapping):
                raise ValueError("atoms.json is not a bijection")
            spec = json.loads(sf.read_text())
            declared = set(spec["in_atoms"]) | set(spec["out_atoms"])
            if set(mapping) != declared:
                raise ValueError(f"atoms.json keys differ from declared atoms: "
                                 f"{sorted(set(mapping) ^ declared)}")
            if {mapping[a] for a in spec["in_atoms"]} != set(ins) or \
               {mapping[a] for a in spec["out_atoms"]} != set(outs):
                raise ValueError("atom sides differ from the TLSF INPUTS/OUTPUTS")
            fa, fg = fret_lowering(args.ltl, sf)
            fa = [rename(f, mapping) for f in fa]
            fg = [rename(f, mapping) for f in fg]
            fret = f"({conj(fa)}) -> ({conj(fg)})" if fa else conj(fg)
            entry["queries"]["strict"] = [orig, fret]
            lift = d / "lift.json"
            lj: dict = {}
            if lift.is_file():
                lj = json.loads(lift.read_text())
                entry["queries"]["lift_orig"] = [
                    orig, f"({lj['g0']}) & (({lj['assume']}) -> ({lj['g1']}))"]
                entry["queries"]["lift_assume"] = [conj(fa), lj["assume"]]
                entry["queries"]["lift_guarantee"] = [
                    conj(fg), f"({lj['g0']}) & ({lj['g1']})"]
                entry["g0_output_only"] = atoms_of(lj["g0"]) <= set(outs)
            pj = d / "parts.json"
            pjs = json.loads(pj.read_text()) if pj.is_file() else {}
            if "parts" in pjs:
                secs, combined = tlsf_sections(args.ltl, tlsf_src(corpus, d.name))
                if combined != orig:
                    raise ValueError("ltl printed two different lowerings")
                entry["queries"].update(part_queries(
                    secs, combined, pjs["parts"], fa, fg))
            for side, sec in (("assume", "assumptions"), ("guarantee", "guarantees")):
                if f"lift_{side}" not in pjs:
                    continue
                if not lj:
                    raise ValueError(f"parts.json has lift_{side} but no lift.json")
                target = lj["assume"] if side == "assume" else \
                    f"({lj['g0']}) & ({lj['g1']})"
                entry["queries"].update(lift_part_queries(
                    side, target, fa if side == "assume" else fg, sec,
                    pjs[f"lift_{side}"]))
            # A combination replaces one source conjunct with several
            # requirements. It must be minimal in context: dropping any one
            # member has to change the meaning, so each drop query must come
            # back "different".
            combos = d / "combos.json"
            if combos.is_file():
                cj = json.loads(combos.read_text())["combos"]
                entry["combos"] = []
                for n, combo in enumerate(cj):
                    for key in ("section", "indices", "source", "justification"):
                        if not combo.get(key):
                            raise ValueError(f"combos.json entry {n} lacks {key}")
                    if len(combo["indices"]) < 2:
                        raise ValueError(f"combos.json entry {n} has one member")
                    sec = combo["section"]
                    reqs = {"assumptions": fa, "guarantees": fg}[sec]
                    for i in combo["indices"]:
                        if not 0 <= i < len(reqs):
                            raise ValueError(f"combos.json entry {n}: no {sec}[{i}]")
                        kept = [f for j, f in enumerate(reqs) if j != i]
                        da, dg = (kept, fg) if sec == "assumptions" else (fa, kept)
                        if lift.is_file():
                            target = (lj["assume"] if sec == "assumptions"
                                      else f"({lj['g0']}) & ({lj['g1']})")
                            entry["queries"][f"drop_{sec}_{i}"] = [
                                conj(kept), target]
                        else:
                            dropped = f"({conj(da)}) -> ({conj(dg)})" if da \
                                else conj(dg)
                            entry["queries"][f"drop_{sec}_{i}"] = [orig, dropped]
                    entry["combos"].append(combo)
        except Exception as exc:  # noqa: BLE001 -- recorded per spec
            entry["error"] = str(exc)
        queries[d.name] = entry
    Path(args.queries).write_text(json.dumps(queries, indent=1))
    print(f"lowered {len(queries)} specs, "
          f"{sum('error' in e for e in queries.values())} with errors")


def qhash(phi: str, psi: str) -> str:
    return hashlib.sha1((phi + "\0" + psi).encode()).hexdigest()[:12]


def black_ready(formula: str) -> str:
    # black reads lowercase true/false as atoms and rejects 0/1; its constants
    # are True/False (src/runner/black.cpp maps them the same way).
    text = run(["ltlfilt", "--remove-wm", "-p", "-F", "-"], formula, 300).strip()
    consts = {"true": "True", "1": "True", "false": "False", "0": "False"}
    return re.sub(r"(?<![\w])(true|false|1|0)(?![\w])",
                  lambda m: consts[m.group(1)], text)


def solve_one(job: tuple[str, str, str, str, str, float]) -> dict:
    name, kind, phi, psi, black, timeout = job
    res = {"spec": name, "kind": kind}
    try:
        query = black_ready(f"!(({phi}) <-> ({psi}))")
        out = run([black, "solve", "-"], query, timeout).strip().splitlines()
        res["black"] = {"UNSAT": "equivalent", "SAT": "different"}.get(
            out[-1] if out else "", f"unknown:{out[-1:]}")
    except subprocess.TimeoutExpired:
        res["black"] = "timeout"
    except Exception as exc:  # noqa: BLE001
        res["black"] = f"error:{exc}"[:300]
    try:
        p = subprocess.run(["ltlfilt", "-f", phi, "--equivalent-to", psi, "-c"],
                           capture_output=True, text=True, timeout=timeout)
        res["spot"] = {"1": "equivalent", "0": "different"}.get(
            p.stdout.strip(), f"error:{p.stderr.strip()[:200]}")
    except subprocess.TimeoutExpired:
        res["spot"] = "timeout"
    return res


def solve(args: argparse.Namespace) -> None:
    queries = json.loads(Path(args.queries).read_text())
    out = Path(args.results)
    done = set()
    if out.is_file():
        for ln in out.read_text().splitlines():
            r = json.loads(ln)
            done.add((r["spec"], r["kind"], r["hash"]))
    jobs = []
    for name, e in queries.items():
        for kind, (phi, psi) in e.get("queries", {}).items():
            h = qhash(phi, psi)
            if (name, kind, h) not in done:
                jobs.append(((name, kind, phi, psi, args.black, args.timeout), h))
    print(f"{len(jobs)} queries to solve", flush=True)
    with out.open("a") as fh, cf.ProcessPoolExecutor(args.jobs) as pool:
        futs = {pool.submit(solve_one, j): h for j, h in jobs}
        for f in cf.as_completed(futs):
            r = f.result()
            r["hash"] = futs[f]
            r["timeout_s"] = args.timeout
            fh.write(json.dumps(r) + "\n")
            fh.flush()


def verdict(r: dict | None) -> str:
    if r is None:
        return "unsolved"
    b, s = r["black"], r["spot"]
    if "equivalent" in (b, s) and "different" in (b, s):
        return "DISAGREE"
    if "equivalent" in (b, s):
        return "equivalent"
    if "different" in (b, s):
        return "different"
    return f"undecided(black={b},spot={s})"


def report(args: argparse.Namespace) -> None:
    corpus, specs = Path(args.corpus), Path(args.specs)
    queries = json.loads(Path(args.queries).read_text())
    latest: dict[tuple[str, str, str], dict] = {}
    for ln in Path(args.results).read_text().splitlines():
        r = json.loads(ln)
        latest[(r["spec"], r["kind"], r["hash"])] = r
    rows = []
    nested = sorted(p.name for p in corpus.iterdir() if p.is_dir())
    # A flat corpus (SYNTCOMP 2026 lowered: <corpus>/<name>.tlsf) has no
    # subdirectories, so the specs directory enumerates the names instead.
    names = nested if nested else sorted(
        p.name for p in specs.iterdir() if p.is_dir())
    for name in names:
        sd = specs / name
        row = {"spec": name, "class": "", "strict": "", "lift": "",
               "g0_output_only": "", "combos": "", "detail": ""}
        if (sd / "unrepresentable.json").is_file():
            u = json.loads((sd / "unrepresentable.json").read_text())
            row.update({"class": "unrepresentable",
                        "detail": f"{u['reason']} | {u['conjunct']}"[:500]})
        elif name not in queries:
            row["class"] = "untranslated"
        elif "error" in queries[name]:
            row.update({"class": "error", "detail": queries[name]["error"][:500]})
        else:
            e = queries[name]
            def v(kind: str) -> str:
                phi, psi = e["queries"][kind]
                return verdict(latest.get((name, kind, qhash(phi, psi))))
            row["strict"] = v("strict")
            if row["strict"] == "equivalent":
                row["class"] = "equivalent"
            elif "lift_orig" in e["queries"]:
                lv = [v(k) for k in ("lift_orig", "lift_assume", "lift_guarantee")]
                row["lift"] = "/".join(lv)
                row["g0_output_only"] = e.get("g0_output_only", "")
                # A lift query that times out may be settled by its parts.
                by_parts = []
                for n, side in ((1, "assume"), (2, "guarantee")):
                    ks = [k for k in e["queries"]
                          if k.startswith(f"liftpart_{side}_")]
                    if ks and lv[n] not in ("different", "DISAGREE") and \
                            all(v(k) == "equivalent" for k in ks):
                        if lv[n] != "equivalent":
                            by_parts.append(f"lift_{side}")
                        lv[n] = "equivalent"
                if by_parts:
                    row["detail"] = f"{', '.join(by_parts)} by parts"
                if all(x == "equivalent" for x in lv):
                    row["class"] = ("unverified" if by_parts
                                    else "equivalent-after-lift")
                elif any(x in ("different", "DISAGREE") for x in lv):
                    row["class"] = "failed"
                else:
                    row["class"] = "timed-out"
            elif row["strict"] in ("different", "DISAGREE"):
                row["class"] = "failed"
            else:
                row["class"] = "timed-out"
            drops = sorted(k for k in e["queries"] if k.startswith("drop_"))
            if drops:
                dv = {k: v(k) for k in drops}
                row["combos"] = f"{len(e['combos'])} combo(s), drops: " + \
                    ",".join(f"{k[5:]}={x}" for k, x in dv.items())
                if any(x == "equivalent" for x in dv.values()):
                    row["class"] = "not-minimal"
                elif row["class"].startswith("equivalent") and \
                        any(x != "different" for x in dv.values()):
                    # A drop the solvers cannot settle in 900 s leaves
                    # minimality unproved, which counts as a timeout
                    # (user, 2026-12-03).
                    row["class"] = "timed-out"
            parts = sorted(k for k in e["queries"] if k.startswith("part_"))
            if parts:
                pv = [v(k) for k in parts]
                bad = [k for k, x in zip(parts, pv) if x != "equivalent"]
                row["detail"] = (f"{len(parts)} parts, not equivalent: "
                                 f"{','.join(bad)}" if bad else
                                 f"{len(parts)} parts, all equivalent")
                drops_ok = all(v(k) == "different" for k in e["queries"]
                               if k.startswith("drop_"))
                # Equivalent by parts only: the translation is right, but
                # repair asks whole-specification queries, so a spec whose
                # whole query neither solver settles is left out of every
                # corpus, and its directory holds unverified.json
                # (user, 2026-12-08).
                if row["class"] == "timed-out" and not bad and drops_ok:
                    row["class"] = "unverified"
            if row["class"] == "timed-out" and any(
                    v(k) == "unsolved" for k in e["queries"]):
                row["class"] = "unsolved"
        rows.append(row)
    with open(args.out, "w", newline="") as fh:
        w = csv.DictWriter(fh, fieldnames=list(rows[0]))
        w.writeheader()
        w.writerows(rows)
    counts: dict[str, int] = {}
    for r in rows:
        counts[r["class"]] = counts.get(r["class"], 0) + 1
    print(json.dumps(counts, indent=1))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="verb", required=True)
    lo = sub.add_parser("lower")
    lo.add_argument("corpus")
    lo.add_argument("specs")
    lo.add_argument("queries")
    lo.add_argument("--ltl", default="build/ltl")
    lo.add_argument("--only")
    so = sub.add_parser("solve")
    so.add_argument("queries")
    so.add_argument("results")
    so.add_argument("--black", required=True)
    so.add_argument("--jobs", type=int, default=32)
    so.add_argument("--timeout", type=float, default=600)
    re_ = sub.add_parser("report")
    for a in ("corpus", "specs", "queries", "results", "out"):
        re_.add_argument(a)
    args = ap.parse_args()
    {"lower": lower, "solve": solve, "report": report}[args.verb](args)
    return 0


if __name__ == "__main__":
    sys.exit(main())
