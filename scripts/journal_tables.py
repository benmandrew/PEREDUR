#!/usr/bin/env python3
"""Write the pre-registered contrasts of RQ2-RQ4 from journal_reduce.py's tables.

usage: journal_tables.py --in DIR --out DIR

Reads runs.csv, and strength.csv and diversity.csv when present, from --in
(journal_reduce.py's --out), and writes into --out (the paper's
paper/generated/ when the tables are copied there):

  journal-rq2.csv        one row per contrast: base against ladder,
                         scalarised and random
  journal-rq3.csv        one row per factorial effect: the three main
                         effects with tests, the four interactions without
  journal-rq3-cells.csv  one row per cell of the 2x2x2 factorial
  journal-rq4.csv        one row per language: reach of full
  journal-rq4-failures.csv  why each run of full with no repair ended
  journal-rq4-shared.csv one row per registry id run in several languages
  numbers-journal.tex    one \\newcommand per number (README.txt)

The rules are EVALUATION.md's "Statistics". The unit is the subject. A
subject's value in a cell is the mean of a measure over its seeds, taken
over the seeds every compared cell has, and a run that crashed or ended on
a tooling error counts in no cell. Each contrast reports the
Hodges-Lehmann shift of the paired per-subject differences with the exact
Wilcoxon signed-rank interval (paired_stats.py), and Holm's correction runs
over the contrasts of one research question, measure, language, corpus and
origin (native or translated): 3 in RQ2, the 3 main effects in RQ3. Wall
time is paired by subject and seed, tested on the log ratio and reported as
a ratio. Seeded corpora also count the clusters whose mean difference is
positive, negative or zero.

RQ2 reads base without the climb, since ladder, scalarised and random run
without it and the climb is RQ3's. RQ3's cells are base, plus-novelty,
plus-remove and full, each read with and without the climb. With each
factor coded -1 (off) and +1 (on), an effect over a set of factors is the
sum over the eight cells of the product of their codes times the cell's
value, over 4: for one factor, the mean of the four cells with it on less
the mean of the four with it off.

Diversity is pairwise, so a contrast reads the pooled pass's row for its two
arms: the net containment share b_in_a - a_in_b at K = 3 less its
seed-half control, (b_in_a - ctrl_a) - (a_in_b - ctrl_b), oriented so that
a positive value means the arm under test spreads wider. A factorial main
effect on diversity is the mean of its four simple effects, and a subject
lacking one of them is left out.
"""
from __future__ import annotations

import argparse
import csv
import math
import statistics
import sys
from collections import defaultdict
from itertools import product
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from paired_stats import hl_str, hodges_lehmann, wilcoxon_exact_p  # noqa: E402,E501

LANGS = {"tlsf": "Tlsf", "fretish": "Fret", "psp": "Psp",
         "spectra": "Spectra"}
CORPORA = {"subject": "Subj", "seeded": "Seed", "reach": "Reach",
           "spectra": "Subj", "spectra-seeded": "Seed"}
ORIGINS = {"native": "Nat", "translated": "Trans"}
EXCLUDED = {"crash", "tooling-error", "unknown"}
# measure: (runs.csv column with the climb, without it, macro name, kind)
MEASURES = {
    "found_10s": ("found_10s", "found_10s", "FoundTen", "share"),
    "found_100s": ("found_100s", "found_100s", "FoundHundred", "share"),
    "found_end": ("found_end", "found_end", "FoundEnd", "share"),
    "size": ("n_out", "n_out_noclimb", "Size", "count"),
    "hv": ("hv", "hv_noclimb", "HV", "share"),
    "recovery": ("recovered", "recovered_noclimb", "Recov", "share"),
    "wall": ("wall_s", "wall_noclimb_s", "Wall", "ratio"),
}
SEEDED_ONLY = {"recovery"}
RQ2_ONLY = {"hv"}
RQ2 = (("ladder", "Ladder"), ("scalarised", "Scal"), ("random", "Random"))
BASE = ("base", "noclimb")
FACTORS = ("novelty", "removal", "climb")
FACTOR_NAMES = {"novelty": "Nov", "removal": "Rem", "climb": "Climb"}
CELL_ARMS = {(0, 0): "base", (1, 0): "plus-novelty", (0, 1): "plus-remove",
             (1, 1): "full"}
CELLS = [(n, r, c) for n, r, c in product((0, 1), repeat=3)]
EFFECTS = [("novelty",), ("removal",), ("climb",), ("novelty", "removal"),
           ("novelty", "climb"), ("removal", "climb"),
           ("novelty", "removal", "climb")]
REACH_SEEDS = 3


def cell_reading(cell):
    n, r, c = cell
    return CELL_ARMS[n, r], "climb" if c else "noclimb"


def code(cell, effect):
    return math.prod(1 if cell[FACTORS.index(f)] else -1 for f in effect)


# Statistics -----------------------------------------------------------------

def walsh_median(nonzero):
    n = len(nonzero)
    return statistics.median((nonzero[i] + nonzero[j]) / 2
                             for i in range(n) for j in range(i, n))


def shift(diffs):
    """(est, lo, hi, p, note) for paired differences.

    paired_stats.py's hodges_lehmann needs 6 non-zero differences for a 95%
    interval to exist, and asserts its duality with the test, which tied
    magnitudes can break; below 6 the interval is unbounded (None), and a
    tie that breaks the duality is noted rather than fatal.
    """
    diffs = [round(d, 12) for d in diffs]
    p = wilcoxon_exact_p(diffs)
    nonzero = [d for d in diffs if d != 0]
    if not nonzero:
        return 0.0, 0.0, 0.0, p, ""
    if len(nonzero) < 6:
        return walsh_median(nonzero), None, None, p, "n<6"
    try:
        est, lo, hi = hodges_lehmann(diffs)
        return est, lo, hi, p, ""
    except AssertionError:
        n = len(nonzero)
        walsh = sorted((nonzero[i] + nonzero[j]) / 2
                       for i in range(n) for j in range(i, n))
        top = n * (n + 1) // 2
        counts = [1] + [0] * top
        for rank in range(1, n + 1):
            for value in range(top, rank - 1, -1):
                counts[value] += counts[value - rank]
        k, tail = 0, counts[0]
        while tail / 2 ** n <= 0.025:
            k += 1
            tail += counts[k]
        return statistics.median(walsh), walsh[k], walsh[-1 - k], p, "ties"


def holm(ps):
    """Holm-adjusted p for a {key: p} family."""
    order = sorted(ps, key=lambda k: ps[k])
    out, running = {}, 0.0
    for i, key in enumerate(order):
        running = max(running, min(1.0, (len(order) - i) * ps[key]))
        out[key] = running
    return out


def cluster_signs(diffs, clusters):
    """(up, down, zero) over clusters of the mean difference."""
    by = defaultdict(list)
    for d, c in zip(diffs, clusters):
        by[c].append(d)
    means = [round(statistics.fmean(v), 12) for v in by.values()]
    return (sum(m > 0 for m in means), sum(m < 0 for m in means),
            sum(m == 0 for m in means))


# Per-subject values ---------------------------------------------------------

def number(text):
    return None if text in ("", None) else float(text)


def load_runs(path):
    with open(path, newline="") as handle:
        return [r for r in csv.DictReader(handle)]


def group_key(r):
    return r["language"], r["corpus"], r["origin"]


def per_seed(runs):
    """{group: {spec: {(arm, seed): row}}} over the runs that count."""
    out = defaultdict(lambda: defaultdict(dict))
    for r in runs:
        if r["status"] in EXCLUDED:
            continue
        out[group_key(r)][r["spec"]][r["arm"], int(r["seed"])] = r
    return out


def value(row, measure, reading):
    col = MEASURES[measure][0 if reading == "climb" else 1]
    v = number(row[col])
    if v is not None and MEASURES[measure][3] == "ratio":
        return math.log(v) if v > 0 else None
    return v


def subject_values(seeds_of, cells, measure):
    """{cell: mean over the seeds every cell has} for one subject, or None.

    cells are (arm, reading); seeds_of maps (arm, seed) to a run row.
    """
    seeds = None
    for arm, read in cells:
        have = {s for (a, s), row in seeds_of.items()
                if a == arm and value(row, measure, read) is not None}
        seeds = have if seeds is None else seeds & have
    if not seeds:
        return None
    return {(arm, read): statistics.fmean(
        value(seeds_of[arm, s], measure, read) for s in sorted(seeds))
        for arm, read in cells}


def pooled_values(strength, group_specs, cells):
    """{spec: {cell: accepted_share}} from strength.csv rows."""
    out = {}
    by = defaultdict(dict)
    for r in strength:
        if r["accepted_share"] != "":
            by[r["corpus"], r["spec"]][r["arm"], r["reading"]] = \
                float(r["accepted_share"])
    for corpus, spec in group_specs:
        got = by.get((corpus, spec), {})
        if all(c in got for c in cells):
            out[spec] = {c: got[c] for c in cells}
    return out


def diversity_pair(div, corpus, spec, test, ref):
    """The oriented net-against-control share of test over ref, or None."""
    for r in div:
        if r["corpus"] != corpus or r["spec"] != spec or r["k"] != "3":
            continue
        a, b = (r["a"], r["a_reading"]), (r["b"], r["b_reading"])
        if {a, b} != {test, ref}:
            continue
        vals = [number(r[k]) for k in ("b_in_a", "a_in_b", "ctrl_a",
                                       "ctrl_b")]
        if None in vals:
            return None
        b_in_a, a_in_b, ctrl_a, ctrl_b = vals
        net = (b_in_a - ctrl_a) - (a_in_b - ctrl_b)
        return net if a == test else -net
    return None


# Rows ------------------------------------------------------------------------

def contrast_row(rq, group, name, measure, diffs, clusters, means, test=True):
    lang, corpus, origin = group
    est, lo, hi, p, note = shift(diffs) if diffs else (None,) * 4 + ("",)
    up = down = zero = None
    if diffs and corpus.endswith("seeded"):
        up, down, zero = cluster_signs(diffs, clusters)
    ratio = MEASURES.get(measure, (None,) * 3 + ("",))[3] == "ratio"
    tr = (lambda v: None if v is None else math.exp(v)) if ratio \
        else (lambda v: v)
    return {"rq": rq, "language": lang, "corpus": corpus, "origin": origin,
            "contrast": name, "measure": measure, "n": len(diffs),
            "mean_test": tr(means[0]), "mean_ref": tr(means[1]),
            "est": tr(est), "lo": tr(lo), "hi": tr(hi),
            "p": p if test and diffs else None, "holm": None,
            "note": note, "clusters_up": up, "clusters_down": down,
            "clusters_zero": zero, "ratio": int(ratio)}


def subjects_meta(runs):
    """{(group, spec): cluster}."""
    return {(group_key(r), r["spec"]): r["cluster"] for r in runs}


def measures_for(corpus, rq):
    out = [m for m in MEASURES if m not in SEEDED_ONLY
           or corpus.endswith("seeded")]
    return [m for m in out if rq == 2 or m not in RQ2_ONLY]


def rq2(runs, strength, div):
    rows = []
    meta = subjects_meta(runs)
    for group, specs in sorted(per_seed(runs).items()):
        if group[0] not in ("tlsf", "fretish", "psp") or \
                group[1] not in ("subject", "seeded"):
            continue
        for measure in measures_for(group[1], 2):
            for arm, _ in RQ2:
                cells = [(arm, "noclimb"), BASE]
                diffs, clusters, a, b = [], [], [], []
                for spec, seeds_of in sorted(specs.items()):
                    v = subject_values(seeds_of, cells, measure)
                    if v is None:
                        continue
                    diffs.append(v[cells[0]] - v[cells[1]])
                    a.append(v[cells[0]])
                    b.append(v[cells[1]])
                    clusters.append(meta[group, spec])
                rows.append(contrast_row(
                    2, group, arm, measure, diffs, clusters,
                    (statistics.fmean(a) if a else None,
                     statistics.fmean(b) if b else None)))
        for measure in ("strength", "diversity"):
            for arm, _ in RQ2:
                test = (arm, "noclimb")
                diffs, clusters, a, b = [], [], [], []
                for spec in sorted(specs):
                    if measure == "strength":
                        v = pooled_values(strength, [(group[1], spec)],
                                          [test, BASE]).get(spec)
                        if v is None:
                            continue
                        d = v[test] - v[BASE]
                        a.append(v[test])
                        b.append(v[BASE])
                    else:
                        d = diversity_pair(div, group[1], spec, test, BASE)
                        if d is None:
                            continue
                    diffs.append(d)
                    clusters.append(meta[group, spec])
                rows.append(contrast_row(
                    2, group, arm, measure, diffs, clusters,
                    (statistics.fmean(a) if a else None,
                     statistics.fmean(b) if b else None)))
    return finish(rows)


def effect_of(values, effect):
    return sum(code(c, effect) * values[cell_reading(c)] for c in CELLS) / 4


def rq3(runs, strength, div):
    rows, cells_rows = [], []
    meta = subjects_meta(runs)
    cells = [cell_reading(c) for c in CELLS]
    for group, specs in sorted(per_seed(runs).items()):
        if group[0] not in ("tlsf", "fretish", "psp") or \
                group[1] not in ("subject", "seeded"):
            continue
        for measure in measures_for(group[1], 3) + ["strength"]:
            per_subject = {}
            for spec, seeds_of in sorted(specs.items()):
                if measure == "strength":
                    v = pooled_values(strength, [(group[1], spec)],
                                      cells).get(spec)
                else:
                    v = subject_values(seeds_of, cells, measure)
                if v is not None:
                    per_subject[spec] = v
            ratio = MEASURES.get(measure, (0,) * 3 + ("",))[3] == "ratio"
            for c in CELLS:
                vals = [v[cell_reading(c)] for v in per_subject.values()]
                mean = statistics.fmean(vals) if vals else None
                cells_rows.append({
                    "language": group[0], "corpus": group[1],
                    "origin": group[2], "measure": measure,
                    "novelty": c[0], "removal": c[1], "climb": c[2],
                    "arm": cell_reading(c)[0], "reading": cell_reading(c)[1],
                    "n": len(vals), "ratio": int(ratio),
                    "mean": math.exp(mean) if ratio and mean is not None
                    else mean})
            for effect in EFFECTS:
                diffs = [effect_of(v, effect) for v in per_subject.values()]
                clusters = [meta[group, s] for s in per_subject]
                rows.append(contrast_row(
                    3, group, "x".join(effect), measure, diffs, clusters,
                    (None, None), test=len(effect) == 1))
        for factor in FACTORS:
            diffs, clusters = [], []
            for spec in sorted(specs):
                simple = []
                for c in CELLS:
                    if c[FACTORS.index(factor)]:
                        off = tuple(0 if f == factor else c[i]
                                    for i, f in enumerate(FACTORS))
                        simple.append(diversity_pair(
                            div, group[1], spec, cell_reading(c),
                            cell_reading(off)))
                if None in simple:
                    continue
                diffs.append(statistics.fmean(simple))
                clusters.append(meta[group, spec])
            rows.append(contrast_row(3, group, factor, "diversity", diffs,
                                     clusters, (None, None)))
    return finish(rows), cells_rows


def finish(rows):
    """Holm within each RQ, measure, language, corpus and origin."""
    fams = defaultdict(dict)
    for i, r in enumerate(rows):
        if r["p"] is not None:
            fams[r["rq"], r["measure"], r["language"], r["corpus"],
                 r["origin"]][i] = r["p"]
    for fam in fams.values():
        for i, adj in holm(fam).items():
            rows[i]["holm"] = adj
    return rows


def rq4(runs):
    """Reach of full: the reach tree's runs and the first 3 seeds of full in
    the subject and Spectra trees."""
    reach = [r for r in runs if r["arm"] == "full" and (
        r["corpus"] == "reach" or (r["corpus"] in ("subject", "spectra")
                                   and int(r["seed"]) < REACH_SEEDS))]
    rows, failures, shared = [], [], []
    by = defaultdict(list)
    for r in reach:
        by[r["language"]].append(r)
    for lang, rs in sorted(by.items()):
        entries = sorted({r["spec"] for r in rs})
        found = [r for r in rs if r["found_end"] == "1"]
        sizes = [float(r["n_out"]) for r in found if r["n_out"] != ""]
        walls = [float(r["wall_s"]) for r in rs if r["wall_s"] != ""]
        rows.append({
            "language": lang, "entries": len(entries), "runs": len(rs),
            "entries_found": len({r["spec"] for r in found}),
            "found_10s": sum(r["found_10s"] == "1" for r in rs) / len(rs),
            "found_100s": sum(r["found_100s"] == "1" for r in rs) / len(rs),
            "found_end": len(found) / len(rs),
            "size_median": statistics.median(sizes) if sizes else None,
            "wall_median": statistics.median(walls) if walls else None,
            "tooling_errors": sum(r["status"] == "tooling-error"
                                  for r in rs)})
        reasons = defaultdict(int)
        for r in rs:
            if r["found_end"] != "1":
                reasons[r["end_reason"] or "unknown"] += 1
        for reason, n in sorted(reasons.items()):
            failures.append({"language": lang, "reason": reason, "runs": n})
    by_id = defaultdict(dict)
    for r in reach:
        if r["id"]:
            got = by_id[r["id"]].get(r["language"], 0)
            by_id[r["id"]][r["language"]] = max(got, int(r["found_end"]))
    for i, langs in sorted(by_id.items()):
        if len(langs) > 1:
            shared.append({"id": i, **{f"found_{lang}": langs.get(lang, "")
                                       for lang in LANGS}})
    return rows, failures, shared


# Output ---------------------------------------------------------------------

def fmt(v):
    if v is None:
        return ""
    if isinstance(v, float):
        return round(v, 6)
    return v


def write(path, rows, fields=None):
    fields = fields or (list(rows[0]) if rows else [])
    with open(path, "w", newline="") as handle:
        w = csv.DictWriter(handle, fieldnames=fields)
        w.writeheader()
        for r in rows:
            w.writerow({k: fmt(r.get(k)) for k in fields})


def ratio_str(est, lo, hi):
    if lo is None:
        return f"${est:.2f}\\times$ [--]"
    return f"${est:.2f}\\times$ [${lo:.2f}$, ${hi:.2f}$]"


def shift_str(r):
    if r["est"] is None:
        return "--"
    if r["ratio"]:
        return ratio_str(r["est"], r["lo"], r["hi"])
    if r["lo"] is None:
        return hl_str((r["est"], r["est"], r["est"])).split(" [")[0] + " [--]"
    return hl_str((r["est"], r["lo"], r["hi"]))


def stem_of(r):
    origin = ORIGINS.get(r["origin"], "") if r["language"] in (
        "fretish", "psp") else ""
    return (LANGS[r["language"]] + CORPORA.get(r["corpus"], "X") + origin)


def contrast_name(r):
    if r["rq"] == 2:
        return dict(RQ2)[r["contrast"]]
    return "".join(FACTOR_NAMES[f] for f in r["contrast"].split("x"))


MEASURE_NAMES = {**{m: v[2] for m, v in MEASURES.items()},
                 "strength": "Strength", "diversity": "Div"}
RQ_NAMES = {2: "Two", 3: "Three", 4: "Four"}


def macros(rq2_rows, rq3_rows, rq4_rows, weaker):
    lines = ["% Generated by PEREDUR's scripts/journal_tables.py. Do not edit."]

    def add(name, text):
        lines.append(f"\\newcommand{{\\{name}}}{{{text}}}")

    for r in rq2_rows + rq3_rows:
        if not r["n"]:
            continue
        name = (f"Jnl{RQ_NAMES[r['rq']]}{stem_of(r)}{contrast_name(r)}"
                f"{MEASURE_NAMES[r['measure']]}")
        add(name + "N", r["n"])
        add(name + "HL", shift_str(r))
        if r["holm"] is not None:
            add(name + "P", f"{r['holm']:.3g}")
        if r["clusters_up"] is not None:
            add(name + "Up", r["clusters_up"])
            add(name + "Down", r["clusters_down"])
    for r in rq4_rows:
        name = f"JnlFour{LANGS[r['language']]}"
        add(name + "Entries", r["entries"])
        add(name + "EntriesFound", r["entries_found"])
        for k, macro in (("found_10s", "FoundTen"),
                         ("found_100s", "FoundHundred"),
                         ("found_end", "FoundEnd")):
            add(name + macro, f"{100 * r[k]:.0f}")
        add(name + "ToolingErrors", r["tooling_errors"])
    for (lang, corpus, origin), share in sorted(weaker.items()):
        stem = stem_of({"language": lang, "corpus": corpus,
                        "origin": origin})
        add(f"JnlThree{stem}WeakerCopies", f"{100 * share:.1f}")
    return "\n".join(lines) + "\n"


def weaker_copies(runs):
    """Share of realisable final-front members that are weaker copies, over
    the runs of the arms without removal."""
    by = defaultdict(lambda: [0, 0])
    for r in runs:
        if r["arm"] in ("base", "plus-novelty") and r["front_realizable"] \
                and r["corpus"] in ("subject", "seeded"):
            by[group_key(r)][0] += int(r["front_gutted"] or 0)
            by[group_key(r)][1] += int(r["front_realizable"])
    return {k: g / n for k, (g, n) in by.items() if n and k[0] in LANGS}


def read_optional(path):
    if not path.exists():
        return []
    with open(path, newline="") as handle:
        return list(csv.DictReader(handle))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--in", dest="src", type=Path, required=True,
                    help="journal_reduce.py's output directory")
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args(argv)
    runs = load_runs(args.src / "runs.csv")
    strength = read_optional(args.src / "strength.csv")
    div = read_optional(args.src / "diversity.csv")
    rows2 = rq2(runs, strength, div)
    rows3, cells = rq3(runs, strength, div)
    rows4, failures, shared = rq4(runs)
    args.out.mkdir(parents=True, exist_ok=True)
    write(args.out / "journal-rq2.csv", rows2)
    write(args.out / "journal-rq3.csv", rows3)
    write(args.out / "journal-rq3-cells.csv", cells)
    write(args.out / "journal-rq4.csv", rows4)
    write(args.out / "journal-rq4-failures.csv", failures,
          ["language", "reason", "runs"])
    write(args.out / "journal-rq4-shared.csv", shared,
          ["id"] + [f"found_{lang}" for lang in LANGS])
    tex = macros(rows2, rows3, rows4, weaker_copies(runs))
    (args.out / "numbers-journal.tex").write_text(tex)
    for name, rows in (("rq2", rows2), ("rq3", rows3)):
        empty = sorted({r["measure"] for r in rows if not r["n"]})
        if empty:
            print(f"{name}: no subject with data for: {', '.join(empty)}")
    print(f"wrote {len(tex.splitlines()) - 1} macros and the journal-*.csv "
          f"tables into {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
