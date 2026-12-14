#!/usr/bin/env python3
"""Write the checks and the seeded bases of the FRETISH and PSP translations
of the SYNTCOMP 2026 realisable bases.

``examples/syntcomp-real-fret`` and ``examples/syntcomp-real-psp`` hold one
directory per TLSF base chosen for translation. The class of each, as their
README.md states it, follows from the files there: ``unrepresentable.json``
marks no translation, ``unverified.json`` one equivalent only by parts,
``lift.json`` one checked after the lift, and the rest are equivalent. This
script writes that class to the corpus's ``checks.csv`` (columns ``spec``,
``class``, ``verdict`` and ``detail``), which ``build_registry.py`` reads.
``verdict`` is ``realize --timeout 10`` on a checked translation:
``realizable``, ``unrealizable`` or ``timeout``.

It also writes ``examples/<lang>-seeded/bases.tsv``, the bases
``seed_corpus.py --lang <lang>`` seeds: each checked translation found
realisable, with ``--min-guarantees`` (FRETISH 2, PSP 3, the seeding
script's defaults) to 20 guarantees that are neither fixed nor unweakenable.
Its id, cluster and source are those of its TLSF base in
``examples/tlsf-seeded/bases.tsv``.

    python3 scripts/import_translated_bases.py
"""

from __future__ import annotations

import argparse
import csv
import json
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]

# (language, corpus, spec extension, display name)
CORPORA = (("fretish", "syntcomp-real-fret", "json", "FRETISH"),
           ("psp", "syntcomp-real-psp", "psp", "PSP"))
MIN_GUARANTEES = {"fretish": 2, "psp": 3}
MAX_GUARANTEES = 20
REALIZE_S = 10
CHECKED = ("equivalent", "equivalent-after-lift")
DETAIL = {
    "equivalent": "Lowering equivalent to the source (black or ltlfilt at "
                  "300 s).",
    "equivalent-after-lift": "Each part of the g0 & (assume -> g1) split in "
                             "lift.json equivalent to its counterpart (black "
                             "or ltlfilt at 300 s).",
    "unverified": "Equivalent only by parts (parts.json); unverified.json.",
    "unrepresentable": "No weakenable guarantee; unrepresentable.json.",
}


def check_class(d: Path) -> str:
    if (d / "unrepresentable.json").exists():
        return "unrepresentable"
    if (d / "unverified.json").exists():
        return "unverified"
    if (d / "lift.json").exists():
        return "equivalent-after-lift"
    return "equivalent"


def live_guarantees(spec: dict) -> int:
    return sum("fixed" not in g and g.get("weakenable", True) is not False
               for g in spec["guarantees"])


def verdict(realize: Path, path: Path) -> str:
    try:
        out = subprocess.run([realize, "--timeout", str(REALIZE_S), path],
                             capture_output=True, text=True,
                             timeout=REALIZE_S * 6, check=False).stdout.split()
    except subprocess.TimeoutExpired:
        return "timeout"
    return {"REALIZABLE": "realizable",
            "UNREALIZABLE": "unrealizable"}.get(out[-1] if out else "",
                                                "timeout")


def tlsf_bases(root: Path) -> dict[str, dict]:
    lines = [ln for ln in (root / "examples" / "tlsf-seeded" / "bases.tsv")
             .read_text().splitlines() if ln and not ln.startswith("#")]
    return {r["id"]: r for r in csv.DictReader(lines, delimiter="\t")}


def header(lang: str, corpus: str, name: str) -> str:
    return (f"# The realisable bases of the {name} seeded corpus, one per "
            "line: id, path from\n# the repository root, cluster and source. "
            f"The bases are the checked {name}\n# translations in "
            f"examples/{corpus} (class equivalent or\n# equivalent-after-lift "
            "in its checks.csv) of the SYNTCOMP 2026 v2 bases chosen\n# for "
            f"translation, found REALIZABLE within {REALIZE_S} s, and with "
            f"{MIN_GUARANTEES[lang]} to {MAX_GUARANTEES} guarantees\n# that "
            "are neither fixed nor unweakenable. The id, cluster and source "
            "are those\n# of the TLSF base the translation is of "
            "(examples/tlsf-seeded/bases.tsv).\n# "
            "scripts/import_translated_bases.py writes this file.\n")


def run(root: Path, realize: Path) -> None:
    tlsf = tlsf_bases(root)
    for lang, corpus, ext, name in CORPORA:
        src = root / "examples" / corpus
        rows, bases = [], []
        for d in sorted(p for p in src.iterdir() if p.is_dir()):
            klass = check_class(d)
            row = {"spec": d.name, "class": klass, "verdict": "",
                   "detail": DETAIL[klass]}
            if klass in CHECKED:
                path = d / f"spec.{ext}"
                row["verdict"] = verdict(realize, path)
                n = live_guarantees(json.loads(path.read_text()))
                if row["verdict"] == "realizable" and \
                        MIN_GUARANTEES[lang] <= n <= MAX_GUARANTEES:
                    t = tlsf[f"sc26-{d.name}"]
                    bases.append((t["id"], path.relative_to(root).as_posix(),
                                  t["cluster"], t["source"]))
            rows.append(row)
        with (src / "checks.csv").open("w", newline="") as fh:
            w = csv.DictWriter(fh, ["spec", "class", "verdict", "detail"],
                               lineterminator="\n")
            w.writeheader()
            w.writerows(rows)
        out = root / "examples" / f"{lang}-seeded"
        out.mkdir(exist_ok=True)
        (out / "bases.tsv").write_text(
            header(lang, corpus, name) + "id\tpath\tcluster\tsource\n"
            + "".join("\t".join(b) + "\n" for b in bases))
        print(f"{lang}: {sum(r['class'] in CHECKED for r in rows)} checked, "
              f"{len(bases)} bases in {len({b[2] for b in bases})} clusters",
              file=sys.stderr)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--bin", type=Path, default=REPO / "build-release",
                    help="build directory holding realize")
    args = ap.parse_args()
    realize = args.bin / "realize"
    if not realize.is_file():
        print(f"{realize} is not built", file=sys.stderr)
        return 1
    run(REPO, realize)
    return 0


if __name__ == "__main__":
    sys.exit(main())
