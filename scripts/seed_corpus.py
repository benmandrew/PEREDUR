#!/usr/bin/env python3
"""Seed unrealisable TLSF, FRETISH, PSP or Spectra mutants from realisable
bases.

The corpora follow the FRETISH sideways corpus
(``experiments/2026-11-13-seeded-corpus``: ``seed.py --sideways``,
``probe.py`` and ``choose.py``). Each mutant O is a base B with 2 to 4 faults
composed by ``sample-mutants --edit-sizes``: each step drops an assumption
with odds 0.1, or else edits a guarantee slot drawn uniformly, and edits can
stack on one slot. With ``--assumptions-only`` (Spectra alone) every step
instead edits an assumption slot drawn uniformly (``spectra::assumption_edits``:
weakened, moved sideways or dropped), for the GR(1) repair tools, which only
add assumptions; a base then needs one ``asm`` or more, and the default
``--seed`` is ``ASSUMPTIONS_ONLY_SEED``, so this stratum's draws are
independent of the guarantee stratum's. Its default ``--out`` and ``--work``
are ``examples/spectra-assumption-seeded`` and
``build-spectra-assumption-seeded``, so it never overwrites the guarantee
stratum's corpus. A step is labelled by its slot in the base, even after an
earlier step dropped an assumption. The faults are
``tlsf::seeded_edits`` for ``--lang tlsf``,
``psp::seeded_edits`` for ``--lang psp``, ``spectra::seeded_edits`` for
``--lang spectra``, whose mutants stay GR(1) ``.spectra`` files so that the
GR(1) repair tools can read them, and for ``--lang fretish`` the FRETISH
sideways corpus's classes, which ``scripts/fretish_seeding.py`` draws by the
same rule in place of ``sample-mutants``. The filters run cheapest first:
``compare`` finds O strictly stronger than B or incomparable with it under the
pair order (``--order pair``, the ``filters.implication_order`` default); O is
unrealisable; every live guarantee-side conjunct of O is realisable alone
under O's assumptions, so the conflict needs two or more; and the conjunction
of O's sections or requirements is satisfiable. B is then O's known repair.
For Spectra a guarantee is a ``gar`` constraint, not a TLSF conjunct of the
lowering: a single keeps one ``gar`` and every ``asm``, monitor and define,
so the entries the reader locks survive, and the conjunction is of the
sections ``ltl`` lowers O to.

The bases are the lines of ``--bases``, by default ``bases.tsv`` in the
corpus, ``examples/<lang>-seeded`` (``examples/spectra-seeded`` with
``--assumptions-only``): id, path, cluster and source. A cluster is a system,
whose bases are not independent. A base is seeded when it has
``--min-guarantees`` (TLSF 2, FRETISH 2, PSP 3 as in the first FRETISH
corpus, Spectra 2) to 20 live guarantee-side conjuncts (``gar`` constraints
for Spectra; guarantees neither fixed nor unweakenable for FRETISH and PSP),
and gets
``--per-base`` candidates, each drawn with a seed derived from ``--seed`` and
its id.

A run writes, under ``--out``, ``subjects/<id>/{spec.<ext>,fixes/base.<ext>,
seed.json}`` for every kept mutant and ``mutants.csv`` (every candidate and
the stage that dropped it). Candidates and scratch files go under ``--work``.

    python3 scripts/seed_corpus.py --lang tlsf --out RUN --jobs 8 --only ...

``--merge DIR...`` joins the outputs of runs over disjoint ``--only`` sets
into ``--out``. With ``--probe CSV...``, the results of
``scripts/probe_seeded.py`` over every kept subject, it also selects, as
``choose.py`` does: a kept subject whose p1 or p2 is at or above
``--max-reversion`` moves to the stage ``reverts``. The *headline* subjects,
the rest, are capped at ``--cap`` per cluster, drawn round-robin over the
cluster's bases in a random order; clusters then take turns, one subject at a
time, up to ``--target``. ``--trivial`` subjects drawn from ``reverts`` join
as a control stratum. The merge then writes the tracked form:
``mutants.csv.gz`` with the ``before`` and ``after`` columns clipped to 200
characters, the selected subjects alone under ``subjects/`` with their
stratum, p1 and p2 in ``seed.json``, and ``selected.txt``.

Every filter runs ``realize`` or ``compare``, so run it on a host built for
solving. The filters batch: one ``compare`` per base, split so every CPU has
work; ``realize`` verdicts cached by file content; and one ``ltlfilt`` per
CPU from the build's Spot. Each tool run is pinned to one CPU.
"""

from __future__ import annotations

import argparse
import csv
import gzip
import io
import json
import os
import random
import re
import shutil
import sys
import zlib
from collections import defaultdict
from dataclasses import dataclass
from pathlib import Path
from typing import Callable

import fretish_seeding
import probe_seeded
from tool_runner import (KILLED, CpuPool, RealizeCache, ToolMissing, Tools,
                         compare_relations, ltlfilt_satisfiable,
                         realize_verdict, run)

REPO = Path(__file__).resolve().parents[1]
ADMIT = {"strictly stronger than", "incomparable"}
ORDER = "pair"
# The longest before or after column a tracked mutants.csv.gz keeps; seed.json
# keeps the whole text.
CLIP = 200
# Seconds for one base's sample-mutants run: each step of a PSP draw builds
# the faults of one guarantee again, and 75 candidates of
# syntech-lift-roboticarm_Robot_74 take about 25 minutes alone.
SAMPLER_TIMEOUT = 4 * 3600
FIELDS = ("id", "base", "cluster", "source", "slots", "edits", "rule",
          "relation", "realize", "satisfiable", "stage", "n_guarantees", "p1",
          "p2", "before", "after")
SEED_JSON = ("base", "cluster", "source", "slots", "edits", "rule",
             "relation", "before", "after")

# --- TLSF -------------------------------------------------------------------

GUARANTEE_SECTIONS = ("PRESET", "ASSERT", "GUARANTEE")
SECTIONS = ("INITIALLY", "PRESET", "REQUIRE", "ASSUME", "ASSERT", "GUARANTEE")


def tlsf_sections(text: str) -> dict[str, list[str]]:
    """The conjuncts of each section of a file ``tlsf::write`` wrote, one
    per line."""
    out: dict[str, list[str]] = {s: [] for s in SECTIONS}
    current = None
    for ln in text.splitlines():
        head = re.match(r"\s*(\w+)\s*\{\s*$", ln)
        if head and head.group(1) in out:
            current = head.group(1)
        elif ln.strip() == "}":
            current = None
        elif current and ln.strip():
            out[current].append(ln.strip().rstrip(";"))
    return out


def tlsf_with_guarantee(text: str, keep: tuple[str, int]) -> str:
    """@p text with every guarantee-side conjunct dropped but @p keep, the
    section and position of the one kept."""
    current, k, out = None, 0, []
    for ln in text.splitlines():
        head = re.match(r"\s*(\w+)\s*\{\s*$", ln)
        if head and head.group(1) in SECTIONS:
            current, k = head.group(1), 0
        elif ln.strip() == "}":
            current = None
        elif current in GUARANTEE_SECTIONS and ln.strip():
            k += 1
            if (current, k - 1) != keep:
                continue
        out.append(ln)
    return "\n".join(out) + "\n"


def tlsf_singles(mutant: Path, work: Path) -> list[Path]:
    text = mutant.read_text()
    secs = tlsf_sections(text)
    paths = []
    for s in GUARANTEE_SECTIONS:
        for j in range(len(secs[s])):
            p = work / f"single-{s}-{j}.tlsf"
            p.write_text(tlsf_with_guarantee(text, (s, j)))
            paths.append(p)
    return paths


def tlsf_conjunction(mutant: Path, tools: Tools, timeout: int,
                     pin: list[str]) -> str | bool:
    """The conjunction of @p mutant's sections; True when it has none."""
    secs = tlsf_sections(mutant.read_text())
    parts = [f"G({f})" if s in ("REQUIRE", "ASSERT") else f"({f})"
             for s in SECTIONS for f in secs[s]]
    return " & ".join(parts) if parts else True


def tlsf_guarantees(path: Path, tools: Tools, timeout: int,
                    pin: list[str]) -> int | None:
    """The live guarantee-side conjuncts of @p path, from the sections ``ltl``
    prints; None when ``ltl`` fails."""
    out = run([tools.driver("ltl"), path], timeout, pin=pin)
    if out is None or out.returncode != 0:
        return None
    section, n = None, 0
    for ln in out.stdout.splitlines():
        if ln.startswith("    "):
            n += section in GUARANTEE_SECTIONS
        elif ln.startswith("  "):
            section = ln.strip().rstrip(":")
    return n


# --- PSP --------------------------------------------------------------------

def psp_live(spec: dict) -> list[int]:
    return [i for i, g in enumerate(spec["guarantees"])
            if "fixed" not in g and not g.get("removed")]


def psp_singles(mutant: Path, work: Path) -> list[Path]:
    spec = json.loads(mutant.read_text())
    paths = []
    for j in psp_live(spec):
        s = dict(spec)
        s["guarantees"] = [spec["guarantees"][j]]
        p = work / f"single{j}.psp"
        p.write_text(json.dumps(s))
        paths.append(p)
    return paths


def psp_conjunction(mutant: Path, tools: Tools, timeout: int,
                    pin: list[str]) -> str | bool:
    """The conjunction of the requirements ``ltl`` lowers @p mutant (PSP or
    FRETISH) to; False when it lowers to none or fails."""
    out = run([tools.driver("ltl"), mutant], timeout, pin=pin)
    if out is None or out.returncode != 0:
        return False
    parts = [ln.split("LTL:", 1)[1].strip() for ln in out.stdout.splitlines()
             if "LTL:" in ln]
    return " & ".join(f"({p})" for p in parts) if parts else False


def psp_guarantees(path: Path, tools: Tools, timeout: int,
                   pin: list[str]) -> int | None:
    return len(psp_live(json.loads(path.read_text())))


# --- FRETISH ----------------------------------------------------------------

def fretish_singles(mutant: Path, work: Path) -> list[Path]:
    spec = json.loads(mutant.read_text())
    paths = []
    for j, g in enumerate(spec["guarantees"]):
        if not fretish_seeding.editable(g):
            continue
        p = work / f"single{j}.json"
        p.write_text(json.dumps({**spec, "guarantees": [g]}))
        paths.append(p)
    return paths


def fretish_guarantees(path: Path, tools: Tools, timeout: int,
                       pin: list[str]) -> int | None:
    return fretish_seeding.live_guarantees(json.loads(path.read_text()))


# --- Spectra ----------------------------------------------------------------

GAR = re.compile(r"\b(?:asm|assumption|gar|guarantee)\b[^;]*;")


def spectra_blank(text: str) -> str:
    """@p text with its comments and strings blanked to spaces, line breaks
    kept, so that offsets still index @p text. The comments are those
    ``src/spectra/parser.cpp`` removes, in its order: ``/* */``, then ``//``
    and ``--`` to the end of the line."""
    out = list(text)

    def blank(start: int, end: int) -> None:
        for k in range(start, end):
            if out[k] != "\n":
                out[k] = " "

    pos = 0
    while (start := text.find("/*", pos)) != -1:
        end = text.find("*/", start + 2)
        if end == -1:
            break
        blank(start, end + 2)
        pos = end + 2
    for marker in ("//", "--"):
        line = "".join(out)
        for m in re.finditer(re.escape(marker) + r"[^\n]*", line):
            blank(m.start(), m.end())
    for m in re.finditer(r'"[^"\n]*"', "".join(out)):
        blank(m.start(), m.end())
    return "".join(out)


def spectra_imports(text: str) -> list[tuple[int, int, str]]:
    """Each ``import "path"`` of @p text outside a comment: the span of the
    quoted path, quotes included, and the path."""
    out = []
    path = re.compile(r'\s*"([^"\n]*)"')
    for m in re.finditer(r"\bimport\b", spectra_blank(text)):
        q = path.match(text, m.end())
        if q:
            out.append((q.start(1) - 1, q.end(), q.group(1)))
    return out


def spectra_rehome_imports(path: Path, base: Path) -> None:
    """Points each import of @p path at the file the same import of @p base
    names. SYNTECH files import their pattern library by a path relative to
    their own directory, which a copy elsewhere would break: the Spectra
    tools resolve it, though PEREDUR's reader only checks its name."""
    targets = [(base.parent / p).resolve()
               for _, _, p in spectra_imports(base.read_text())]
    for t in targets:
        if not t.is_file():
            raise FileNotFoundError(f"{base} imports {t}, which is missing")
    text = path.read_text()
    spans = spectra_imports(text)
    if len(spans) != len(targets):
        raise ValueError(f"{path} has {len(spans)} imports, its base "
                         f"{base} {len(targets)}")
    for (a, b, _), t in reversed(list(zip(spans, targets))):
        text = text[:a] + f'"{os.path.relpath(t, path.parent)}"' + text[b:]
    path.write_text(text)


def spectra_constraints(text: str) -> list[tuple[bool, int, int]]:
    """Each ``asm`` or ``gar`` constraint of @p text: whether it is a
    guarantee, and its span from the keyword to the closing ``;``."""
    return [(m.group(0).split(None, 1)[0].startswith("g"), m.start(), m.end())
            for m in GAR.finditer(spectra_blank(text))]


def spectra_with_guarantee(text: str, keep: int) -> str:
    """@p text with every ``gar`` dropped but the @p keep-th."""
    gars = [(a, b) for g, a, b in spectra_constraints(text) if g]
    out, pos = [], 0
    for j, (a, b) in enumerate(gars):
        if j != keep:
            out.append(text[pos:a])
            pos = b
    out.append(text[pos:])
    return "".join(out)


def spectra_singles(mutant: Path, work: Path) -> list[Path]:
    text = mutant.read_text()
    paths = []
    for j in range(sum(g for g, _, _ in spectra_constraints(text))):
        p = work / f"single{j}.spectra"
        p.write_text(spectra_with_guarantee(text, j))
        paths.append(p)
    return paths


def ltl_sections(out: str) -> dict[str, list[str]]:
    """The conjuncts of each section, as ``ltl`` prints a TLSF or Spectra
    file."""
    secs: dict[str, list[str]] = {s: [] for s in SECTIONS}
    section = None
    for ln in out.splitlines():
        if ln.startswith("    ") and section in secs:
            secs[section].append(ln.strip())
        elif ln.startswith("  "):
            section = ln.strip().rstrip(":")
    return secs


def spectra_conjunction(mutant: Path, tools: Tools, timeout: int,
                        pin: list[str]) -> str | bool:
    """The conjunction of the sections ``ltl`` lowers @p mutant to; True
    when it has none, False when ``ltl`` fails."""
    out = run([tools.driver("ltl"), mutant], timeout, pin=pin)
    if out is None or out.returncode != 0:
        return False
    secs = ltl_sections(out.stdout)
    parts = [f"G({f})" if s in ("REQUIRE", "ASSERT") else f"({f})"
             for s in SECTIONS for f in secs[s]]
    return " & ".join(parts) if parts else True


def spectra_guarantees(path: Path, tools: Tools, timeout: int,
                       pin: list[str]) -> int | None:
    return sum(g for g, _, _ in spectra_constraints(path.read_text()))


def spectra_assumptions(path: Path) -> int:
    return sum(not g for g, _, _ in spectra_constraints(path.read_text()))


# --- The languages -----------------------------------------------------------

@dataclass(frozen=True)
class Lang:
    ext: str
    seed: int
    per_base: int
    # The fewest guarantee-side conjuncts of a seeded base. Two is the least
    # that can pass the single-conjunct filter.
    min_guarantees: int
    singles: Callable[[Path, Path], list[Path]]
    conjunction: Callable[..., str | bool]
    guarantees: Callable[..., int | None]
    # The prefix the loader gives every atom, which the corpus shows bare.
    atom_prefix: str


# per_base: 15 candidates a base in every language, as in the FRETISH sideways
# corpus (112 bases at 15).
LANGS = {
    "tlsf": Lang(ext="tlsf", seed=20261204, per_base=15, min_guarantees=2,
                 singles=tlsf_singles, conjunction=tlsf_conjunction,
                 guarantees=tlsf_guarantees, atom_prefix=""),
    "fretish": Lang(ext="json", seed=20261214, per_base=15, min_guarantees=2,
                    singles=fretish_singles, conjunction=psp_conjunction,
                    guarantees=fretish_guarantees, atom_prefix=""),
    "psp": Lang(ext="psp", seed=20261120, per_base=15, min_guarantees=3,
                singles=psp_singles, conjunction=psp_conjunction,
                guarantees=psp_guarantees, atom_prefix="iap_"),
    "spectra": Lang(ext="spectra", seed=20261210, per_base=15,
                    min_guarantees=2, singles=spectra_singles,
                    conjunction=spectra_conjunction,
                    guarantees=spectra_guarantees, atom_prefix=""),
}
# The default --seed of a Spectra run with --assumptions-only: not the
# guarantee stratum's, so the two strata draw independently.
ASSUMPTIONS_ONLY_SEED = 20261211


def default_dirs(lang: str, assumptions_only: bool) -> tuple[Path, Path]:
    """The default --out and --work: the assumption stratum has its own, so
    that a run of it never overwrites the guarantee stratum's corpus."""
    name = (f"{lang}-assumption-seeded" if assumptions_only
            else f"{lang}-seeded")
    return REPO / "examples" / name, REPO / f"build-{name}"


def sampler_command(args, lang: Lang, sampler: Path, base_path: Path,
                    cand: Path, seed: int) -> list:
    """The ``sample-mutants`` run that draws one base's candidates."""
    return ([sampler, base_path, f"--{lang.ext}-seeded"]
            + (["--assumptions-only"] if args.assumptions_only else [])
            + ["--out", cand, "--edit-sizes", args.edit_sizes, "--max",
               str(args.per_base), "--seed", str(seed)])


def assumption_skip(args, base_id: str, base_path: Path) -> str | None:
    """Why a base cannot be seeded with ``--assumptions-only``, or None."""
    if args.assumptions_only and spectra_assumptions(base_path) == 0:
        return f"{base_id}: no assumptions, skipped"
    return None


# --- Shared -----------------------------------------------------------------

def read_bases(path: Path) -> list[dict]:
    lines = [ln for ln in path.read_text().splitlines()
             if ln.strip() and not ln.startswith("#")]
    return list(csv.DictReader(lines, delimiter="\t"))


def relation_of(answer: tuple[str, str | None], base: Path) -> str:
    """The relation column for one of compare_relations' answers."""
    rel, ideal = answer
    if rel == KILLED:
        return "timeout"
    if rel == "incomparable":
        return rel
    # compare's own "timeout" names no ideal, and reads as an error.
    return rel if ideal == base.name else "error"


def chunked(items: list, size: int) -> list[list]:
    return [items[k:k + size] for k in range(0, len(items), size)]


def relate_all(tasks: list[dict], tools: Tools, pool: CpuPool,
               timeout: int) -> None:
    """Sets each task's relation from one compare per base, split so that
    every CPU has work."""
    compare = tools.driver("compare")
    by_base: dict[Path, list[dict]] = {}
    for t in tasks:
        by_base.setdefault(t["base_path"], []).append(t)
    size = max(1, -(-len(tasks) // pool.jobs))
    chunks = [(base, c) for base, ts in by_base.items()
              for c in chunked(ts, size)]

    def relate(chunk, pin):
        base, ts = chunk
        answers = compare_relations(
            compare, [t["mutant"] for t in ts], base, order=ORDER,
            call_timeout=60, timeout=timeout, pin=pin)
        for t, a in zip(ts, answers):
            t["row"]["relation"] = relation_of(a, base)
    pool.map(relate, chunks)


def after_relation(lang: Lang, tasks: list[dict], tools: Tools,
                   pool: CpuPool, timeout: int) -> None:
    """The filters after the relation, cheapest first, over @p tasks: a
    realize cache keyed by file content, then one ltlfilt per CPU over the
    survivors."""
    cache = RealizeCache(tools.driver("realize"))
    ltlfilt = tools.spot("ltlfilt")

    def realisable(t, pin):
        row, mutant = t["row"], t["mutant"]
        t["work"].mkdir(parents=True, exist_ok=True)
        v = cache.verdict(mutant, timeout, pin)
        row["realize"] = v
        if v != "UNREALIZABLE":
            row["stage"] = "realize"
            return None
        if any(cache.verdict(p, timeout, pin) != "REALIZABLE"
               for p in lang.singles(mutant, t["work"])):
            row["stage"] = "singles"
            return None
        phi = lang.conjunction(mutant, tools, timeout, pin)
        if phi is True:
            row["satisfiable"], row["stage"] = True, "kept"
        elif phi is False:
            row["satisfiable"], row["stage"] = None, "satisfiable"
        else:
            return phi
        return None

    phis = pool.map(realisable, tasks)
    print(f"realize: {cache.runs} runs, {cache.hits} answered from the "
          "cache", file=sys.stderr)
    asked = [(t, phi) for t, phi in zip(tasks, phis) if phi is not None]

    def sat(chunk, pin):
        answers = ltlfilt_satisfiable(ltlfilt, [phi for _, phi in chunk],
                                      timeout, pin)
        for (t, _), a in zip(chunk, answers):
            t["row"]["satisfiable"] = a
            t["row"]["stage"] = ("kept" if a else
                                 "satisfiable" if a is False else
                                 "satisfiable-error")
    pool.map(sat, chunked(asked, max(1, -(-len(asked) // pool.jobs))))


def write_mutants(path: Path, rows: list[dict]) -> None:
    if path.suffix == ".gz":
        rows = [{**r, "before": r["before"][:CLIP],
                 "after": r["after"][:CLIP]} for r in rows]
        # mtime=0, so a merge that changes no row leaves the file as it was.
        with gzip.GzipFile(path, "wb", mtime=0) as gz, \
                io.TextIOWrapper(gz, newline="") as fh:
            w = csv.DictWriter(fh, fieldnames=FIELDS, extrasaction="ignore")
            w.writeheader()
            w.writerows(rows)
        return
    with path.open("w", newline="") as fh:
        w = csv.DictWriter(fh, fieldnames=FIELDS, extrasaction="ignore")
        w.writeheader()
        w.writerows(rows)


def select(args, rows: list[dict]) -> tuple[list[str], list[str]]:
    """The headline and trivial subjects ``selected.txt`` lists, as
    ``choose.py`` draws them, with clusters taking turns up to
    ``--target``."""
    rng = random.Random(args.seed)
    by_cluster: dict[str, dict[str, list[str]]] = defaultdict(
        lambda: defaultdict(list))
    for r in rows:
        if r["stage"] == "kept":
            by_cluster[r["cluster"]][r["base"]].append(r["id"])
    drawn = {}
    for cluster, bases in sorted(by_cluster.items()):
        queues = {b: rng.sample(s, len(s)) for b, s in sorted(bases.items())}
        order = rng.sample(sorted(queues), len(queues))
        taken: list[str] = []
        while len(taken) < args.cap and any(queues.values()):
            for b in order:
                if queues[b] and len(taken) < args.cap:
                    taken.append(queues[b].pop())
        drawn[cluster] = taken
    target = args.target or sum(map(len, drawn.values()))
    turns = rng.sample(sorted(drawn), len(drawn))
    headline: list[str] = []
    while len(headline) < target and any(drawn.values()):
        for c in turns:
            if drawn[c] and len(headline) < target:
                headline.append(drawn[c].pop(0))
    trivial = sorted(r["id"] for r in rows if r["stage"] == "reverts")
    return (sorted(headline),
            sorted(rng.sample(trivial, min(args.trivial, len(trivial)))))


def prepare_tasks(args, lang: Lang, bases: list[dict], tools: Tools,
                  pool: CpuPool) -> list[dict] | None:
    """Draws every base's candidates; None when the run must stop."""
    sampler = (None if args.lang == "fretish"
               else tools.driver("sample-mutants"))
    realize = tools.driver("realize")

    def prepare(b, pin):
        """One base's candidates: the error that stops the run, or the
        candidates' index rows."""
        base_path = REPO / b["path"]
        if not base_path.is_file():
            print(f"{b['id']}: {b['path']} absent, skipped", file=sys.stderr)
            return None, []
        n = lang.guarantees(base_path, tools, args.timeout, pin)
        if n is None:
            return f"{b['id']}: cannot count its guarantees", []
        if not args.min_guarantees <= n <= args.max_guarantees:
            print(f"{b['id']}: {n} guarantees, skipped", file=sys.stderr)
            return None, []
        skip = assumption_skip(args, b["id"], base_path)
        if skip:
            print(skip, file=sys.stderr)
            return None, []
        cand = args.work / b["id"] / "candidates"
        shutil.rmtree(cand, ignore_errors=True)
        seed = (args.seed ^ zlib.crc32(b["id"].encode())) & 0x7FFFFFFF
        if args.lang == "fretish":
            fretish_seeding.write_candidates(
                base_path, cand, [int(k) for k in args.edit_sizes.split(",")],
                args.per_base, seed)
        else:
            out = run(sampler_command(args, lang, sampler, base_path, cand,
                                      seed), SAMPLER_TIMEOUT, pin=pin)
            if out is None or out.returncode != 0:
                return f"{b['id']}: sample-mutants failed", []
        rows = list(csv.DictReader((cand / "index.tsv").open(),
                                   delimiter="\t"))
        if not rows:
            print(f"{b['id']}: no candidates", file=sys.stderr)
            return None, []
        if realize_verdict(realize, base_path, args.timeout,
                           pin) != "REALIZABLE":
            return f"{b['id']}: the base is not realisable", []
        print(f"{b['id']}: {len(rows)} candidates", file=sys.stderr)
        return None, rows

    tasks = []
    for b, (error, rows) in zip(bases, pool.map(prepare, bases)):
        if error:
            print(error, file=sys.stderr)
            return None
        base_path = REPO / b["path"]
        cand = args.work / b["id"] / "candidates"
        for r in rows:
            mid = f"{b['id']}__{Path(r['file']).stem}"
            bare = {k: r[k].replace(lang.atom_prefix, "") if lang.atom_prefix
                    else r[k] for k in ("before", "after")}
            row = {"id": mid, "base": b["id"], "cluster": b["cluster"],
                   "source": b["source"], "slots": r["slots"],
                   "edits": r["edits"], "rule": r["rule"], **bare,
                   "stage": ""}
            tasks.append({"row": row, "mutant": cand / r["file"],
                          "base_path": base_path,
                          "work": args.work / b["id"] / mid})
    return tasks


def seed(args, lang: Lang, tasks: list[dict], tools: Tools,
         pool: CpuPool) -> int:
    relate_all(tasks, tools, pool, args.timeout)
    for t in tasks:
        if t["row"]["relation"] not in ADMIT:
            t["row"]["stage"] = "relation"
    after_relation(lang, [t for t in tasks if not t["row"]["stage"]], tools,
                   pool, args.timeout)

    rows = []
    subjects = args.out / "subjects"
    shutil.rmtree(subjects, ignore_errors=True)
    for t in tasks:
        row, mutant, base_path = t["row"], t["mutant"], t["base_path"]
        rows.append(row)
        if row["stage"] != "kept":
            continue
        row["n_guarantees"] = lang.guarantees(mutant, tools, args.timeout, [])
        d = subjects / row["id"]
        (d / "fixes").mkdir(parents=True, exist_ok=True)
        shutil.copy(mutant, d / f"spec.{lang.ext}")
        shutil.copy(base_path, d / "fixes" / f"base.{lang.ext}")
        if lang.ext == "spectra":
            for f in (d / "spec.spectra", d / "fixes" / "base.spectra"):
                spectra_rehome_imports(f, base_path)
        meta = {k: row[k] for k in SEED_JSON}
        meta["base_path"] = str(base_path.relative_to(REPO))
        (d / "seed.json").write_text(json.dumps(meta, indent=2) + "\n")
    args.out.mkdir(parents=True, exist_ok=True)
    write_mutants(args.out / "mutants.csv", rows)
    print(f"{sum(r['stage'] == 'kept' for r in rows)} of {len(rows)} "
          "candidates kept", file=sys.stderr)
    return 0


def merge(args) -> int:
    """Merges the runs in --merge into --out, in bases.tsv order, and with
    --probe selects and writes the tracked form."""
    bases = read_bases(args.bases)
    order = {b["id"]: k for k, b in enumerate(bases)}
    rows = []
    subjects = args.out / "subjects"
    shutil.rmtree(subjects, ignore_errors=True)
    subjects.mkdir(parents=True)
    for run_dir in args.merge:
        with (run_dir / "mutants.csv").open(newline="") as fh:
            rows += list(csv.DictReader(fh))
        for d in sorted((run_dir / "subjects").iterdir()):
            shutil.copytree(d, subjects / d.name)
            if args.lang == "spectra":
                # A run directory may have been written on another host, or
                # moved: resolve each import afresh from the base in-tree.
                base = REPO / json.loads(
                    (d / "seed.json").read_text())["base_path"]
                copy = subjects / d.name
                for f in (copy / "spec.spectra",
                          copy / "fixes" / "base.spectra"):
                    spectra_rehome_imports(f, base)
    ids = [r["id"] for r in rows]
    if len(ids) != len(set(ids)):
        print("merge: the runs share candidates", file=sys.stderr)
        return 1
    rows.sort(key=lambda r: (order[r["base"]],
                             int(r["id"].rsplit("__m", 1)[1])))
    kept_n = sum(r["stage"] == "kept" for r in rows)
    if not args.probe:
        write_mutants(args.out / "mutants.csv", rows)
        print(f"{kept_n} of {len(rows)} candidates kept; probe them, then "
              "merge again with --probe to select", file=sys.stderr)
        return 0
    if not probe_seeded.apply_probe(rows, args.probe, args.max_reversion,
                                    args.unfinished):
        return 1
    headline, trivial = select(args, rows)
    by_id = {r["id"]: r for r in rows}
    stratum = {**{i: "headline" for i in headline},
               **{i: "trivial" for i in trivial}}
    for d in subjects.iterdir():
        if d.name not in stratum:
            shutil.rmtree(d)
            continue
        meta = json.loads((d / "seed.json").read_text())
        r = by_id[d.name]
        meta.update(stratum=stratum[d.name], p1=float(r["p1"]),
                    p2=float(r["p2"]))
        (d / "seed.json").write_text(json.dumps(meta, indent=2) + "\n")
    (args.out / "mutants.csv").unlink(missing_ok=True)
    write_mutants(args.out / "mutants.csv.gz", rows)
    (args.out / "selected.txt").write_text(
        f"# Written by scripts/seed_corpus.py --lang {args.lang}: "
        f"{len(headline)} headline subjects (p1 and p2 below "
        f"{args.max_reversion}, at most {args.cap} a cluster, clusters taking "
        f"turns up to {args.target}) and {len(trivial)} trivial controls.\n"
        + "".join(f"{s}\n" for s in sorted(headline + trivial)))
    counts: dict[str, list[int]] = defaultdict(lambda: [0, 0])
    for r in rows:
        if r["stage"] == "kept":
            counts[r["cluster"]][1] += 1
            counts[r["cluster"]][0] += r["id"] in stratum
    for c, (sel, tot) in sorted(counts.items()):
        print(f"{c:40} {sel:4} of {tot} headline", file=sys.stderr)
    print(f"{len(rows)} candidates, {kept_n} passed the filters, "
          f"{sum(r['stage'] == 'kept' for r in rows)} headline; "
          f"{len(headline)} + {len(trivial)} selected", file=sys.stderr)
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=(__doc__ or "").split("\n\n")[0])
    ap.add_argument("--lang", choices=sorted(LANGS), required=True)
    ap.add_argument("--bases", type=Path, default=None,
                    help="default: examples/<lang>-seeded/bases.tsv")
    ap.add_argument("--out", type=Path, default=None,
                    help="default: examples/<lang>-seeded, or "
                         "examples/spectra-assumption-seeded with "
                         "--assumptions-only")
    ap.add_argument("--bin", type=Path, default=REPO / "build-release",
                    help="build directory holding realize, compare, ltl "
                         "and sample-mutants; ltlfilt comes from its Spot")
    ap.add_argument("--edit-sizes", default="2,3,4",
                    help="faults composed into a candidate, one size drawn "
                         "uniformly per candidate")
    ap.add_argument("--per-base", type=int, default=None,
                    help="candidates drawn per base (15)")
    ap.add_argument("--min-guarantees", type=int, default=None,
                    help="default: TLSF 2, FRETISH 2, PSP 3, Spectra 2")
    ap.add_argument("--max-guarantees", type=int, default=20)
    ap.add_argument("--cap", type=int, default=40,
                    help="headline subjects per cluster")
    ap.add_argument("--target", type=int, default=120,
                    help="headline subjects in all; 0 for every capped one")
    ap.add_argument("--trivial", type=int, default=10,
                    help="trivially reverted subjects kept as controls")
    ap.add_argument("--assumptions-only", action="store_true",
                    help="--lang spectra: compose faults of assumptions "
                         "alone, and skip a base without one")
    ap.add_argument("--seed", type=int, default=None,
                    help="default: TLSF 20261204, FRETISH 20261214, "
                         "PSP 20261120, Spectra 20261210, Spectra "
                         "--assumptions-only "
                         f"{ASSUMPTIONS_ONLY_SEED}")
    ap.add_argument("--jobs", type=int, default=2,
                    help="concurrent tool runs, each pinned to one CPU")
    ap.add_argument("--timeout", type=int, default=300,
                    help="seconds for each candidate's run of each tool")
    ap.add_argument("--only", nargs="*", default=None,
                    help="seed only these base ids")
    ap.add_argument("--work", type=Path, default=None,
                    help="directory for candidates and scratch files "
                         "(default: build-<lang>-seeded, or "
                         "build-spectra-assumption-seeded with "
                         "--assumptions-only)")
    ap.add_argument("--merge", type=Path, nargs="+", default=None,
                    metavar="DIR",
                    help="merge the outputs of runs over disjoint --only "
                         "sets into --out; seeds nothing")
    probe_seeded.add_probe_arguments(ap, "with --merge, ")
    args = ap.parse_args()

    lang = LANGS[args.lang]
    if args.assumptions_only and args.lang != "spectra":
        ap.error("--assumptions-only needs --lang spectra")
    out, work = default_dirs(args.lang, args.assumptions_only)
    args.out = args.out or out
    args.bases = args.bases or \
        REPO / "examples" / f"{args.lang}-seeded" / "bases.tsv"
    args.work = args.work or work
    if args.seed is None:
        args.seed = (ASSUMPTIONS_ONLY_SEED if args.assumptions_only
                     else lang.seed)
    args.per_base = args.per_base or lang.per_base
    if args.min_guarantees is None:
        args.min_guarantees = lang.min_guarantees

    if args.merge:
        return merge(args)
    if args.probe:
        print("--probe needs --merge", file=sys.stderr)
        return 1

    try:
        tools = Tools(args.bin)
        for name in ("realize", "compare", "ltl") + (
                () if args.lang == "fretish" else ("sample-mutants",)):
            tools.driver(name)
        tools.spot("ltlfilt")
        pool = CpuPool(args.jobs)
    except (ToolMissing, ValueError) as exc:
        print(exc, file=sys.stderr)
        return 1

    bases = read_bases(args.bases)
    if args.only is not None:
        bases = [b for b in bases if b["id"] in set(args.only)]
    tasks = prepare_tasks(args, lang, bases, tools, pool)
    if tasks is None:
        return 1
    return seed(args, lang, tasks, tools, pool)


if __name__ == "__main__":
    sys.exit(main())
