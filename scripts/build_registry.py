#!/usr/bin/env python3
"""Write the corpus registry, `examples/registry/<language>.csv`: every
specification of the evaluation, in every language, with its role. One file
per language keeps each under the 500 KiB blob limit as corpora land.

The registry is derived from the files in the repository, never edited by
hand (EVALUATION.md, Rule 5), so a corpus that lands later appears in it the
next time this script runs. It reads:

- `examples/syntcomp26/release.csv`: the SYNTCOMP 2026 v2 release, one row
  per file, with the tag, our `realize` verdict and the conjunct counts.
- `examples/*/checks.csv`: a translation corpus. Each row names a source id
  (`spec`) and the class of its equivalence check (`class`, or the PSP
  corpus's `mechanism`: `strict` is `equivalent` and `lift` is
  `equivalent-after-lift`); the translation is
  `<corpus>/<id>/spec.{json,psp,tlsf}`, or `unrepresentable.json` when no form
  was found. A corpus without a `checks.csv` is not read, since Rule 4 admits
  only checked translations.
- `examples/**/manifest.csv` with the `spec,folder,expected,status` columns of
  `import_spectra.py`: Spectra imports. An import is found by its stem in any
  `examples/*/specs/` directory, as `<stem>.psp`, `<stem>.tlsf` or
  `<stem>/spec.{json,tlsf}`, so one Spectra file has one id in every language.
- `examples/*-seeded/selected.txt` and each subject's `seed.json`: the seeded
  mutants, with the path of their base.
- `examples/*-seeded/bases.tsv`, its `.spectra` rows alone: the Spectra
  seeded bases, with the label and `realize` verdict of
  `examples/spectra-syntech/manifest.csv` and their `gar` constraints. A
  TLSF, FRETISH or PSP base enters from its own source instead.
- `examples/spectra-syntech/manifest.csv`, its other rows: the native
  SYNTECH files. One labelled and confirmed unrealisable in a SYNTECH folder
  is a `subject` of the comparison with the GR(1) tools; the rest are
  excluded.
- The other directories under `examples/` that hold a `spec.*`, classed by the
  tables below (the AuRUS corpus, the FRET case studies, and the
  specifications written for this project). A directory none of them names is
  listed as excluded, so a new one is never dropped in silence.
- `examples/registry-probe.csv`, when present: the registry probe's results,
  written by `registry_probe.py`, one row per registry path, with columns
  `path`, `verdict`, `base_seconds`, `full_seconds` and `guarantee_slots`. A value there replaces the one the
  sources give.

Roles (EVALUATION.md, "Roles"):

- `subject`: an unrealisable entry with at least two weakenable guarantee
  slots whose `base` and `full` runs at seed 0 both finish under the 7,200 s
  cap. Until the probe has timed an entry it is a `candidate`. An
  unrealisable entry with fewer than two slots, or one the probe times at the
  cap or over, is excluded. On TLSF the AuRUS entries are subjects whatever
  the probe says.
- `seeded-base`: a realisable entry that `realize` decides within 10 s, with
  2 to 20 live guarantee-side conjuncts; a checked translation of one is a
  seeded base in its own language when it too has 2 to 20 guarantees that are
  neither fixed nor unweakenable and its `checks.csv` verdict, if any, is
  realizable. A Spectra seeded base is a SYNTECH17 file labelled and found
  realisable, with 2 to 20 `gar` constraints, whatever its time. A native
  Spectra subject is a SYNTECH file labelled and found unrealisable, whatever
  its time; only the Spectra profile reads it.
- `seeded-mutant`: a selected subject of a seeded corpus whose base is a
  seeded base.
- At most 2 instances of a SYNTCOMP parameterised family
  (`<family>-pb-<n>-...-pe`) are subjects in a language: its AuRUS subjects
  first, then the smallest instances the probe passes. Every larger
  instance, and every instance larger than one the probe finds over the
  cap, is excluded without a probe. A candidate past the smallest ones that
  could still fill its family waits, with the reason
  "waits for its family's smaller instances", and the probe leaves it out.
- `excluded`, with the reason in `reason`. A TLSF, FRETISH or PSP file that
  declares no output is excluded whatever its other role: the system
  controls nothing, so no repair exists.

When two files share an id and a language (the AuRUS copies of SYNTCOMP
files), the AuRUS file keeps the role and the other is excluded as a
duplicate.

    python3 scripts/build_registry.py            # write and print counts
    python3 scripts/build_registry.py --check    # exit 1 if a CSV is stale
"""

import argparse
import csv
import hashlib
import io
import json
import re
import sys
from collections import Counter, defaultdict
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent

FIELDS = [
    "id", "language", "path", "source", "source_file", "cluster", "tag",
    "verdict", "seconds", "guarantee_slots", "base_seconds", "full_seconds",
    "translation_of", "check", "base", "translate", "role", "reason",
]
LANGUAGE_OF = {".tlsf": "tlsf", ".json": "fretish", ".psp": "psp",
               ".spectra": "spectra"}
ROLES = ("subject", "candidate", "seeded-base", "seeded-mutant", "excluded")

SUBJECT_CAP_S = 7200
BASE_REALISE_S = 10
BASE_CONJUNCTS = (2, 20)
CHECKED = {"equivalent", "equivalent-after-lift", "equivalent-by-parts"}

RULE1 = "written for this project (rule 1)"
UNLISTED = "not in a listed source"
FEW_SLOTS = "fewer than 2 guarantee slots"
OVER_CAP = "over the cap"
# The reasons that exclude an unrealisable entry by its slots or its probe
# times. Such an entry still holds back the larger instances of its family,
# and gives way to a file with no output or to a duplicate, as a live one does.
UNFIT = (FEW_SLOTS, OVER_CAP)

# --- SYNTCOMP clusters ------------------------------------------------------

# In the two TSL directories, which mix unrelated systems, the cluster is the
# device or application a stem names: the longest of these prefixes, after a
# leading check/all/moddified/lazy- is removed, else the stem itself.
TSL_PREFIXES = {
    "tsl_smart_home_jarvis": (
        "alarm coff heating light shades window door morning warnlight time "
        "room felixspec core test jarvis").split(),
    "tsl_paper": (
        "automata escalator game kitchentimer ledmatrix musicapp onecounter "
        "sensor slider spi torcs twocounters underapprox zoo").split(),
}
TSL_ALIASES = {"lampcontroller": "light"}


def syntcomp_cluster(family, stem):
    """The cluster of a SYNTCOMP 2026 file: its directory in the release's
    structure.json, or a stem prefix in the TSL directories."""
    top = family.split("/")[0]
    if top not in TSL_PREFIXES:
        return family
    s = re.sub(r"^(check|all|moddified|lazy-)", "", stem)
    s = TSL_ALIASES.get(s, s)
    hits = [p for p in TSL_PREFIXES[top] if s.startswith(p)]
    return top + "/" + (max(hits, key=len) if hits else stem)


def pick_translated(bases):
    """Up to 2 bases per cluster to translate into FRETISH and PSP: in order
    of the SHA-256 of the file name, the first, then the first from another
    stem, else the second. `bases` are release rows; returns their ids."""
    by = defaultdict(list)
    for b in bases:
        by[b["_cluster"]].append(b)
    picked = set()
    for xs in by.values():
        xs.sort(key=lambda x: hashlib.sha256(x["file"].encode()).hexdigest())
        rest = [y for y in xs[1:] if y["stem"] != xs[0]["stem"]] + xs[1:]
        picked.update(x["id"] for x in xs[:1] + rest[:1])
    return picked


def spectra_cluster(stem):
    """The project of a Spectra file. A SYNTECH15 name has the system after
    its numeric part (`HumanoidLTL_458_Humanoid_fixed_unrealizable`); a
    SYNTECH17 name starts with it (`SimpleVehicle2_VehicleSpec_103`), less a
    version prefix, trailing digits and a `Project` suffix."""
    parts = stem.split("_")
    inner = [i for i, p in enumerate(parts[:-1]) if p.isdigit()]
    if inner:
        return parts[inner[-1] + 1]
    s = re.sub(r"^([Vv]\d+_|trunk_spectraExperiments_)", "", stem)
    return re.sub(r"(Project)?\d*$", "", s.split("_")[0]) or s.split("_")[0]


# --- Example directories ----------------------------------------------------

WRITTEN_HERE = {
    "fsm", "fsm-timing", "fsm-combined", "takeoff", "mode-arbiter",
    "psp-arbiter", "psp-crossing", "psp-cruise", "psp-minepump", "psp-patrol",
    "arbiter", "arbiter-handshake", "paper-running-example",
}
# takeoff-tlsf is the TLSF form of takeoff, so it shares takeoff's id.
SAME_ID = {"takeoff-tlsf": "takeoff"}

# The AuRUS corpus (Brizzio et al. 2023). Copies of SYNTCOMP files take the
# competition id, and the SYNTECH15 files their Spectra stem, so that a later
# import of the same file shares the id.
AURUS_SYNTCOMP = {
    "detector-aurus": "ltl2dba-c2-unreal-pb-2-pe",
    "full-arbiter-aurus": "full-arbiter-unreal1-pb-3-2-pe",
    "lily02": "lilydemo02",
    "lily11": "lilydemo11",
    "load-balancer-aurus": "load-balancer-unreal1-pb-2-3-pe",
    "ltl2dba-r-2": "ltl2dba-r-pb-2-pe",
    "ltl2dba-theta-2": "ltl2dba-theta-pb-2-pe",
    "ltl2dba27": "ltl2dba27",
    "prioritized-arbiter-aurus": "prioritized-arbiter-unreal1-pb-3-4-pe",
    "round-robin-arbiter-aurus": "round-robin-arbiter-unreal1-pb-2-3-pe",
    "simple-arbiter-aurus": "simple-arbiter-unreal1-pb-2-12-pe",
}
# Edited, unrealisable variants of realisable lilydemo files: their own
# entries, in the cluster of the file they edit.
AURUS_EDITED = {"lily15": "lilydemo15", "lily16": "lilydemo16"}
AURUS_SYNTECH15 = {
    "gyro-var1": "GyroUnrealizable_Var1_710_GyroAspect_unrealizable",
    "gyro-var2": "GyroUnrealizable_Var2_710_GyroAspect_unrealizable",
    "humanoid-458": "HumanoidLTL_458_Humanoid_fixed_unrealizable",
    "humanoid-503": "HumanoidLTL_503_Humanoid_fixed_unrealizable",
    "humanoid-531": "HumanoidLTL_531_Humanoid_unrealizable",
    "humanoid-742": "HumanoidLTL_742_Humanoid_unrealizable",
    "pcar-v2-888": "PCarLTL_Unrealizable_V_2_unrealizable.0_888_PCar_fixed_"
                   "unrealizable",
}
AURUS_LITERATURE = {"arbiter-aurus", "lift", "minepump", "rg1", "rg2"}
# SYNTECH15 files bundled outside the AuRUS corpus, read by the general
# rules as tagged-unrealisable competition files.
SYNTECH15_EXAMPLES = {"humanoid-741": "HumanoidLTL_741_Humanoid_unrealizable"}
SYNTECH15_FOLDER = "SYNTECH15/unrealizable"

# The FRET case studies. rad enters whole; its ten unrealisable cores
# (rad-core-*) are excluded.
FRET_CASE_STUDIES = {
    "fsm-lmcps": "fsm-lmcps",
    "lift-plus-cruise-mini": "lift-plus-cruise",
    "lift-plus-cruise-full": "lift-plus-cruise",
    "liquid-mixer": "liquid-mixer",
    "valu3s-uc6": "valu3s-uc6",
    "ventilator-controller": "ventilator-controller",
    "rad": "rad",
}
RAD_CORE = "a core of rad, which enters whole"

# Specifications from sources the evaluation does not list.
UNLISTED_NOTE = {
    **{d: "SYNTCOMP 2019 instance" for d in (
        "detector", "full-arbiter", "load-balancer", "prioritized-arbiter",
        "round-robin-arbiter", "simple-arbiter")},
    **{d: "AuRUS case study outside its evaluation" for d in (
        "amba", "codesample-un1", "codesample-un2")},
}


def rel(root, path):
    return path.relative_to(root).as_posix()


def row(**kw):
    r = {k: "" for k in FIELDS}
    r.update(kw)
    return r


# --- Readers ----------------------------------------------------------------

def read_release(root):
    """The SYNTCOMP 2026 rows, and the release rows by id."""
    path = root / "examples" / "syntcomp26" / "release.csv"
    if not path.is_file():
        return [], {}
    with path.open(newline="") as fh:
        release = list(csv.DictReader(fh))
    for r in release:
        r["_cluster"] = syntcomp_cluster(r["family"], r["stem"])
    by_id = {r["id"]: r for r in release}
    picked = pick_translated([r for r in release if is_base(r)])
    out = []
    for r in release:
        tag = r["status_tag"]
        verdict = "" if r["verdict"] == "not-run" else r["verdict"].lower()
        lowered = r["lowered_path"]
        if lowered and not lowered.startswith("examples/"):
            lowered = "examples/syntcomp26/" + lowered
        out.append(row(
            id=r["id"], language="tlsf", path=lowered,
            source="syntcomp26v2", source_file=r["file"],
            cluster=r["_cluster"], tag=tag, verdict=verdict,
            seconds=r["seconds"],
            guarantee_slots=r["live_guarantee_conjuncts"],
            translate="yes" if r["id"] in picked else "",
            _kind={"realizable": "real", "unrealizable": "unreal"}.get(
                tag, "untagged")))
    return out, by_id


def is_base(r):
    """The seeded-base rule on a release row."""
    lo, hi = BASE_CONJUNCTS
    try:
        live = int(r["live_guarantee_conjuncts"])
        secs = float(r["seconds"])
    except ValueError:
        return False
    return (r["status_tag"] == "realizable" and r["verdict"] == "REALIZABLE"
            and secs <= BASE_REALISE_S and lo <= live <= hi)


def read_examples(root, release):
    """The single-specification directories under `examples/`."""
    out = []
    for d in sorted((root / "examples").iterdir()):
        specs = sorted(d.glob("spec.*")) if d.is_dir() else []
        specs = [p for p in specs if p.suffix in LANGUAGE_OF]
        for p in specs:
            name = d.name
            base = dict(language=LANGUAGE_OF[p.suffix], path=rel(root, p))
            if name in WRITTEN_HERE or name in SAME_ID:
                out.append(row(id=SAME_ID.get(name, name), source="project",
                               cluster=SAME_ID.get(name, name),
                               _kind="excluded", reason=RULE1, **base))
            elif name in AURUS_SYNTCOMP:
                rid = AURUS_SYNTCOMP[name]
                src = release.get(rid, {})
                out.append(row(id=rid, source="aurus",
                               source_file=src.get("file", ""),
                               cluster=src.get("_cluster", ""),
                               tag="unrealizable", _kind="unreal",
                               _aurus=True, **base))
            elif name in AURUS_EDITED:
                src = release.get(AURUS_EDITED[name], {})
                out.append(row(id=name, source="aurus",
                               source_file=src.get("file", "") + " (edited)",
                               cluster=src.get("_cluster", ""),
                               tag="unrealizable", _kind="unreal",
                               _aurus=True, **base))
            elif name in AURUS_SYNTECH15:
                stem = AURUS_SYNTECH15[name]
                out.append(row(id=stem, source="aurus",
                               source_file=f"{SYNTECH15_FOLDER}/{stem}.spectra",
                               cluster=spectra_cluster(stem),
                               tag="unrealizable", _kind="unreal",
                               _aurus=True, **base))
            elif name in AURUS_LITERATURE:
                out.append(row(id=name, source="aurus", cluster=name,
                               tag="unrealizable", _kind="unreal",
                               _aurus=True, **base))
            elif name in SYNTECH15_EXAMPLES:
                stem = SYNTECH15_EXAMPLES[name]
                out.append(row(id=stem, source="spectra:SYNTECH15",
                               source_file=f"{SYNTECH15_FOLDER}/{stem}.spectra",
                               cluster=spectra_cluster(stem),
                               tag="unrealizable", _kind="unreal", **base))
            elif name in FRET_CASE_STUDIES:
                out.append(row(id=name, source="fret",
                               cluster=FRET_CASE_STUDIES[name],
                               tag="unrealizable", _kind="unreal", **base))
            elif name.startswith("rad-core-"):
                out.append(row(id=name, source="fret", cluster="rad",
                               tag="unrealizable", _kind="excluded",
                               reason=RAD_CORE, **base))
            else:
                note = UNLISTED_NOTE.get(name)
                out.append(row(id=name, source="other", cluster=name,
                               _kind="excluded",
                               reason=f"{UNLISTED} ({note})" if note
                               else UNLISTED, **base))
    return out


def read_translations(root):
    """The translation corpora: every `examples/*/checks.csv`."""
    out = []
    for checks in sorted((root / "examples").glob("*/checks.csv")):
        corpus = checks.parent
        with checks.open(newline="") as fh:
            for c in csv.DictReader(fh):
                d = corpus / c["spec"]
                specs = [p for p in sorted(d.glob("spec.*"))
                         if p.suffix in LANGUAGE_OF]
                if specs:
                    p = specs[0]
                    lang = LANGUAGE_OF[p.suffix]
                else:
                    p = d / "unrepresentable.json"
                    lang = corpus_language(corpus)
                out.append(row(id=c["spec"], language=lang,
                               path=rel(root, p) if p.exists() else "",
                               check=check_class(c),
                               verdict=c.get("verdict", ""),
                               _kind="translation",
                               _live=live_guarantees(p)))
    return out


FAMILY_SUBJECTS = 2
WAITS = "waits for its family's smaller instances"
FAMILY = re.compile(r"^(?P<family>.+)-pb-(?P<params>\d+(?:-\d+)*)-pe$")


def family_of(rid):
    """(family, parameters) of a SYNTCOMP parameterised instance, such as
    ('simple-arbiter-unreal1', (2, 12)) for
    simple-arbiter-unreal1-pb-2-12-pe; None for any other id."""
    m = FAMILY.match(rid)
    if not m:
        return None
    return m["family"], tuple(int(x) for x in m["params"].split("-"))


def cap_families(rows):
    """At most FAMILY_SUBJECTS subjects per parameterised family and
    language. An AuRUS subject keeps its role and counts first; the others
    are taken in order of their parameters, smallest first, and every
    instance after the last one taken is excluded, whatever the probe says
    or has yet to say. A larger instance is taken to be no quicker than a
    smaller one, so every instance after one the probe finds over the cap is
    excluded too. So the probe need not time the larger instances of a family
    whose smaller ones already fill it or already fail."""
    groups = defaultdict(list)
    for r in rows:
        f = family_of(r["id"])
        if f and in_play(r):
            groups[(r["language"], f[0])].append((f[1], r))
    for (_, family), members in groups.items():
        members.sort(key=lambda m: m[0])
        taken = sum(r["role"] == "subject" and bool(r.get("_aurus"))
                    for _, r in members)
        over = None
        pending = 0
        for _, r in members:
            if r.get("_aurus"):
                continue
            if over is not None:
                if r["role"] in ("subject", "candidate"):
                    r["role"] = "excluded"
                    r["reason"] = f"over the cap, as {over} is"
                continue
            if taken >= FAMILY_SUBJECTS:
                if r["role"] in ("subject", "candidate"):
                    r["role"] = "excluded"
                    r["reason"] = (f"{family} has its {FAMILY_SUBJECTS} "
                                   "subjects")
            elif r["role"] == "subject":
                taken += 1
            elif r["role"] == "candidate":
                # Unknown until the probe times it. The smallest candidates
                # that could still fill the family are probed; the larger
                # ones wait, since these settle them either way.
                if taken + pending < FAMILY_SUBJECTS:
                    pending += 1
                else:
                    r["reason"] = WAITS
            elif pending:
                continue
            elif over_cap(r):
                over = r["id"]


def in_play(r):
    """Whether a row still takes part in the duplicate and family rules: it
    has a role, or only its slots or probe times exclude it."""
    return r["role"] != "excluded" or r["reason"] in UNFIT


def over_cap(r):
    """Whether the probe timed `base` or `full` at the cap or over."""
    times = [number(r["base_seconds"]), number(r["full_seconds"])]
    return any(t is not None and t >= SUBJECT_CAP_S for t in times)


NO_OUTPUTS = "no outputs: the system controls nothing"
TLSF_OUTPUTS = re.compile(r"\bOUTPUTS\s*\{([^}]*)\}")


def has_outputs(path):
    """False when a TLSF, FRETISH or PSP file declares no output, True when
    it declares one, and None when it is unreadable or declares none of
    either kind. A specification with no output is unrealisable exactly when
    the environment can meet its assumptions and break its guarantees, and
    the only repairs that make it realisable make the guarantees hold on
    every input: none is a repair (EVALUATION.md, "Roles")."""
    try:
        text = path.read_text()
    except OSError:
        return None
    if path.suffix == ".tlsf":
        blocks = TLSF_OUTPUTS.findall(re.sub(r"//[^\n]*", "", text))
        if not blocks:
            return None
        return any(re.search(r"\w", b) for b in blocks)
    if path.suffix in (".json", ".psp"):
        try:
            spec = json.loads(text)
        except ValueError:
            return None
        if not isinstance(spec, dict) or "out_atoms" not in spec:
            return None
        return bool(spec["out_atoms"])
    return None


def live_guarantees(path):
    """The guarantees of a FRETISH or PSP file that are neither fixed nor
    unweakenable; None when it has no list of guarantees."""
    try:
        spec = json.loads(path.read_text())
    except (OSError, ValueError):
        return None
    if not isinstance(spec, dict) or "guarantees" not in spec:
        return None
    return sum("fixed" not in g and g.get("weakenable", True) is not False
               for g in spec["guarantees"])


# A PSP `checks.csv` names its check mechanism where the FRETISH one names a
# class; both spell the same outcomes.
MECHANISM_CLASS = {"strict": "equivalent", "lift": "equivalent-after-lift",
                   "unverified": "unverified",
                   "unrepresentable": "unrepresentable"}


def check_class(c):
    """The check class of a `checks.csv` row, from `class` or `mechanism`."""
    if "class" in c:
        return c["class"]
    mechanism = c.get("mechanism", "")
    if mechanism not in MECHANISM_CLASS:
        raise SystemExit(f"checks.csv: {c.get('spec')}: unknown mechanism "
                         f"{mechanism!r}")
    return MECHANISM_CLASS[mechanism]


def corpus_language(corpus):
    for p in corpus.glob("*/spec.*"):
        if p.suffix in LANGUAGE_OF:
            return LANGUAGE_OF[p.suffix]
    return "unknown"


def spectra_files(root):
    """Every Spectra import in an `examples/*/specs/` directory, by stem:
    {stem: {language: path}}."""
    found = defaultdict(dict)
    for specs in sorted((root / "examples").glob("*/specs")):
        for p in sorted(specs.iterdir()):
            if p.is_file() and p.suffix in (".psp", ".tlsf"):
                found[p.stem][LANGUAGE_OF[p.suffix]] = rel(root, p)
            elif p.is_dir():
                for q in sorted(p.glob("spec.*")):
                    if q.suffix in (".json", ".tlsf"):
                        found[p.name][LANGUAGE_OF[q.suffix]] = rel(root, q)
    return found


def read_spectra(root):
    """Spectra imports, from every manifest `import_spectra.py` wrote. A
    manifest covers the languages any of its imports was written in."""
    files = spectra_files(root)
    out = []
    for manifest in sorted((root / "examples").glob("**/manifest.csv")):
        with manifest.open(newline="") as fh:
            rows = list(csv.DictReader(fh))
        if not rows or not {"spec", "folder", "expected",
                            "status"} <= rows[0].keys():
            continue
        langs = sorted({lang for r in rows
                        for lang in files.get(r["spec"], {})})
        for r in rows:
            for lang in langs:
                path = files.get(r["spec"], {}).get(lang, "")
                slots = r.get("fretish_guarantees_weakenable" if
                              lang == "fretish" else "guarantees_weakenable",
                              "")
                total = ""
                if r.get("guarantees_weakenable") and \
                        r.get("guarantees_fixed"):
                    total = str(int(r["guarantees_weakenable"]) +
                                int(r["guarantees_fixed"]))
                reason = ""
                if r["status"] != "imported":
                    reason = r["reason"] or r["status"]
                elif not path:
                    reason = f"no {lang} file for this import"
                out.append(row(
                    id=r["spec"], language=lang, path=path,
                    source="spectra:" + r["folder"].split("/")[0],
                    source_file=f"{r['folder']}/{r['spec']}.spectra",
                    cluster=spectra_cluster(r["spec"]), tag=r["expected"],
                    verdict=r.get("verdict", ""),
                    seconds=r.get("ltlsynt_seconds", ""),
                    guarantee_slots=slots, reason=reason,
                    _kind="excluded" if reason else
                    {"realizable": "real", "unrealizable": "unreal"}.get(
                        r["expected"], "untagged"),
                    _conjuncts=total))
    return out


def read_seeded(root):
    """The selected subjects of every seeded corpus `examples/*-seeded/`."""
    out = []
    for listing in sorted((root / "examples").glob("*-seeded/selected.txt")):
        corpus = listing.parent
        for name in listing.read_text().splitlines():
            name = name.strip()
            if not name or name.startswith("#"):
                continue
            d = corpus / "subjects" / name
            specs = [p for p in sorted(d.glob("spec.*"))
                     if p.suffix in LANGUAGE_OF]
            seed = d / "seed.json"
            meta = json.loads(seed.read_text()) if seed.is_file() else {}
            out.append(row(
                id=name,
                language=LANGUAGE_OF[specs[0].suffix] if specs else "unknown",
                path=rel(root, specs[0]) if specs else "",
                source="seeded:" + corpus.name, cluster=meta.get("cluster", ""),
                base=meta.get("base_path", ""), _kind="mutant"))
    return out


GAR = re.compile(r"\b(?:gar|guarantee)\b[^;]*;")


def spectra_gars(text):
    """The `gar` constraints of a Spectra file, outside comments and
    strings (scripts/seed_corpus.py's count)."""
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    text = re.sub(r"(//|--)[^\n]*", " ", text)
    text = re.sub(r'"[^"\n]*"', " ", text)
    return len(GAR.findall(text))


def read_spectra_bases(root):
    """The Spectra seeded bases: the `.spectra` rows of every
    `examples/*-seeded/bases.tsv`, once each."""
    syntech = root / "examples" / "spectra-syntech"
    manifest = {}
    if (syntech / "manifest.csv").is_file():
        with (syntech / "manifest.csv").open(newline="") as fh:
            manifest = {r["file"]: r for r in csv.DictReader(fh)}
    out, seen = [], set()
    for listing in sorted((root / "examples").glob("*-seeded/bases.tsv")):
        lines = [ln for ln in listing.read_text().splitlines()
                 if ln.strip() and not ln.startswith("#")]
        for b in csv.DictReader(lines, delimiter="\t"):
            if not b["path"].endswith(".spectra") or b["path"] in seen:
                continue
            seen.add(b["path"])
            path = root / b["path"]
            key = path.relative_to(syntech).as_posix() \
                if path.is_relative_to(syntech) else ""
            m = manifest.get(key, {})
            out.append(row(
                id=b["id"], language="spectra", path=b["path"],
                source="spectra:" + key.split("/")[0] if key else b["source"],
                source_file=key, cluster=b["cluster"],
                tag=m.get("label", ""), verdict=m.get("verdict", ""),
                seconds=m.get("seconds", ""),
                guarantee_slots=str(spectra_gars(path.read_text()))
                if path.is_file() else "",
                _kind="spectra-base"))
    return out


def read_syntech(root):
    """The native SYNTECH files of `examples/spectra-syntech/manifest.csv`,
    with its label and `realize` verdict, less those a seeded corpus reads
    as a base. They are the subjects of the comparison with the GR(1)
    tools."""
    syntech = root / "examples" / "spectra-syntech"
    if not (syntech / "manifest.csv").is_file():
        return []
    bases = {r["path"] for r in read_spectra_bases(root)}
    out = []
    with (syntech / "manifest.csv").open(newline="") as fh:
        for m in csv.DictReader(fh):
            path = (syntech / m["file"]).relative_to(root).as_posix()
            if path in bases:
                continue
            stem = Path(m["file"]).stem
            out.append(row(
                id=stem, language="spectra", path=path,
                source="spectra:" + m["file"].split("/")[0],
                source_file=m["file"], cluster=spectra_cluster(stem),
                tag=m["label"], verdict=m["verdict"], seconds=m["seconds"],
                _kind="spectra-native"))
    return out


def spectra_native_role(r):
    if not r["source_file"].startswith("SYNTECH"):
        return "excluded", "not in a SYNTECH folder"
    if r["tag"] != "unrealizable":
        return "excluded", f"labelled {r['tag'] or 'nothing'}"
    if r["verdict"] != "unrealizable":
        return "excluded", f"realize: {r['verdict'] or 'no verdict'}"
    return "subject", ""


def spectra_base_role(r):
    if not r["source_file"].startswith("SYNTECH17/"):
        return "excluded", "not a SYNTECH17 file"
    if r["tag"] != "realizable":
        return "excluded", f"labelled {r['tag'] or 'nothing'}"
    if r["verdict"] != "realizable":
        return "excluded", f"realize: {r['verdict'] or 'no verdict'}"
    n = number(r["guarantee_slots"])
    lo, hi = BASE_CONJUNCTS
    if n is None or not lo <= n <= hi:
        return "excluded", f"not {lo} to {hi} gar constraints"
    return "seeded-base", ""


def read_probe(root):
    path = root / "examples" / "registry-probe.csv"
    if not path.is_file():
        return {}
    with path.open(newline="") as fh:
        return {r["path"]: r for r in csv.DictReader(fh)}


# --- Roles ------------------------------------------------------------------

def number(text):
    try:
        return float(text)
    except (TypeError, ValueError):
        return None


def unrealisable_role(r):
    verdict = r["verdict"].lower()
    if verdict in ("realizable", "realisable"):
        return "excluded", ("verdict contradicts tag" if r["tag"]
                            else "realisable under our check")
    if verdict in ("timeout", "error"):
        return "excluded", verdict
    if r.get("_aurus") and r["language"] == "tlsf":
        return "subject", ""
    slots = number(r["guarantee_slots"])
    base, full = number(r["base_seconds"]), number(r["full_seconds"])
    if slots is not None and slots < 2:
        return "excluded", FEW_SLOTS
    if base is None or full is None or slots is None:
        return "candidate", ""
    if base < SUBJECT_CAP_S and full < SUBJECT_CAP_S:
        return "subject", ""
    return "excluded", OVER_CAP


def base_role(r, conjuncts):
    verdict = r["verdict"].lower()
    if verdict in ("unrealizable", "unrealisable"):
        return "excluded", "verdict contradicts tag"
    if verdict not in ("realizable", "realisable"):
        return "excluded", verdict or "no verdict"
    secs = number(r["seconds"])
    if secs is None or secs > BASE_REALISE_S:
        return "excluded", f"realisable in more than {BASE_REALISE_S} s"
    n = number(conjuncts)
    lo, hi = BASE_CONJUNCTS
    if n is None:
        return "excluded", "guarantee conjuncts not counted"
    if n < lo:
        return "excluded", f"fewer than {lo} live guarantee conjuncts"
    if n > hi:
        return "excluded", f"more than {hi} live guarantee conjuncts"
    return "seeded-base", ""


def translated_base_role(r, src):
    """The role of a checked translation of a realisable source."""
    if src["role"] != "seeded-base":
        return "excluded", f"source: {src['reason']}"
    verdict = r["verdict"].lower()
    if verdict and verdict not in ("realizable", "realisable"):
        return "excluded", f"translation: {verdict}"
    live = r.get("_live")
    lo, hi = BASE_CONJUNCTS
    if live is not None and live < lo:
        return "excluded", (f"fewer than {lo} weakenable "
                            f"{r['language']} guarantees")
    if live is not None and live > hi:
        return "excluded", (f"more than {hi} weakenable "
                            f"{r['language']} guarantees")
    return "seeded-base", ""


def assign_roles(rows):
    tlsf = {}
    for r in rows:
        if r["language"] == "tlsf" and r["_kind"] in ("unreal", "real"):
            tlsf.setdefault(r["id"], r)

    for r in rows:
        kind = r["_kind"]
        if kind == "excluded":
            r["role"] = "excluded"
        elif kind == "untagged":
            r["role"] = "excluded"
            r["reason"] = f"tagged {r['tag']}" if r["tag"] else "untagged"
        elif kind == "unreal":
            r["role"], r["reason"] = unrealisable_role(r)
        elif kind == "real":
            r["role"], r["reason"] = base_role(
                r, r.get("_conjuncts") or r["guarantee_slots"])
        elif kind == "spectra-base":
            r["role"], r["reason"] = spectra_base_role(r)
        elif kind == "spectra-native":
            r["role"], r["reason"] = spectra_native_role(r)

    # A translation takes the cluster, tag and source of its TLSF source, and
    # its role from the source's: an unchecked translation is excluded.
    for r in rows:
        if r["_kind"] != "translation":
            continue
        src = tlsf.get(r["id"])
        if src is None:
            r["role"], r["reason"] = "excluded", "no TLSF source in registry"
            continue
        for k in ("source", "source_file", "cluster", "tag"):
            r[k] = src[k]
        r["translation_of"] = src["path"]
        if r["check"] == "unrepresentable":
            r["role"], r["reason"] = "excluded", f"no {r['language']} form found"
        elif r["check"] not in CHECKED:
            r["role"] = "excluded"
            r["reason"] = f"translation check: {r['check'] or 'none'}"
        elif src["_kind"] == "real":
            r["role"], r["reason"] = translated_base_role(r, src)
        else:
            if r["check"] != "equivalent-after-lift" and not r["verdict"]:
                r["verdict"] = src["verdict"]
            r["role"], r["reason"] = unrealisable_role(r)

    by_path = {r["path"]: r for r in rows if r["path"]}
    for r in rows:
        if r["_kind"] != "mutant":
            continue
        base = by_path.get(r["base"])
        top = r["base"].split("/")[1] if r["base"].count("/") > 1 else ""
        if base is not None and base["role"] == "seeded-base":
            r["role"] = "seeded-mutant"
            r["cluster"] = base["cluster"]
        elif top in WRITTEN_HERE:
            r["role"], r["reason"] = "excluded", RULE1
        else:
            r["role"], r["reason"] = "excluded", "base is not a seeded base"

    # An entry whose file declares no output has no repair, whatever its
    # other sources say.
    for r in rows:
        if in_play(r) and r.get("_outputs") is False:
            r["role"], r["reason"] = "excluded", NO_OUTPUTS

    # One primary row per (id, language): an AuRUS file over a copy.
    # (The family cap runs after this, on the primary rows.)
    groups = defaultdict(list)
    for r in rows:
        if in_play(r):
            groups[(r["id"], r["language"])].append(r)
    for live in groups.values():
        if len(live) < 2:
            continue
        keep = min(live, key=lambda r: (not r.get("_aurus"), r["path"]))
        for r in live:
            if r is not keep:
                r["role"], r["reason"] = "excluded", f"same id as {keep['path']}"

    cap_families([r for r in rows if in_play(r)])


def build(root):
    syntcomp, release = read_release(root)
    rows = (syntcomp + read_examples(root, release) + read_translations(root)
            + read_spectra(root) + read_seeded(root)
            + read_spectra_bases(root) + read_syntech(root))
    probe = read_probe(root)
    for r in rows:
        p = probe.get(r["path"]) if r["path"] else None
        if p:
            for k in ("verdict", "base_seconds", "full_seconds",
                      "guarantee_slots"):
                if p.get(k):
                    r[k] = p[k]
    for r in rows:
        if r["path"]:
            r["_outputs"] = has_outputs(root / r["path"])
    assign_roles(rows)
    rows.sort(key=lambda r: (r["language"], r["source"], r["id"], r["path"]))
    return [{k: r[k] for k in FIELDS} for r in rows]


def render(rows):
    buf = io.StringIO()
    w = csv.DictWriter(buf, FIELDS, lineterminator="\n")
    w.writeheader()
    w.writerows(rows)
    return buf.getvalue()


def summary(rows):
    """Counts per language and role, per reason, and the totals that
    EVALUATION.md states."""
    lines = []
    langs = sorted({r["language"] for r in rows})
    by = Counter((r["language"], r["role"]) for r in rows)
    lines.append("role".ljust(14) + "".join(l.rjust(9) for l in langs))
    for role in ROLES:
        lines.append(role.ljust(14) + "".join(
            str(by[(l, role)]).rjust(9) for l in langs))
    lines.append("")
    lines.append("excluded, by reason:")
    reasons = Counter((r["language"], re.sub(r"same id as .*", "same id as …",
                                             r["reason"]))
                      for r in rows if r["role"] == "excluded")
    for (lang, reason), n in sorted(reasons.items()):
        lines.append(f"  {lang:8} {n:5}  {reason}")
    sc = [r for r in rows if r["source"] == "syntcomp26v2"
          and r["language"] == "tlsf" and not r["translation_of"]]
    unreal = [r for r in sc if r["tag"] == "unrealizable"]
    bases = [r for r in sc if r["role"] == "seeded-base"]
    lines.append("")
    lines.append(f"SYNTCOMP tagged unrealisable: {len(unreal)} in "
                 f"{len({r['cluster'] for r in unreal})} clusters")
    lines.append(f"SYNTCOMP seeded bases: {len(bases)} in "
                 f"{len({r['cluster'] for r in bases})} clusters; "
                 f"{sum(r['translate'] == 'yes' for r in bases)} to translate")
    for lang in ("fretish", "psp"):
        tr = [r for r in rows if r["language"] == lang and r["check"]]
        done = [r for r in tr if r["check"] in CHECKED]
        lines.append(f"{lang} translations of TLSF: {len(done)} checked, "
                     f"{sum(r['check'] == 'unrepresentable' for r in tr)} "
                     f"unrepresentable")
    aurus = [r for r in rows if r["source"] == "aurus"
             and r["role"] != "excluded"]
    lines.append(f"AuRUS entries: {len(aurus)}")
    return "\n".join(lines)


def write_registry(root, rows, check=False):
    """Write one CSV per language under `examples/registry/`, or with
    `check`, return the paths that differ from what would be written."""
    out = root / "examples" / "registry"
    want = {}
    for lang in sorted({r["language"] for r in rows}):
        want[out / f"{lang}.csv"] = render(
            [r for r in rows if r["language"] == lang])
    have = set(out.glob("*.csv")) if out.is_dir() else set()
    if check:
        return sorted(str(p) for p in have | set(want)
                      if not p.is_file() or p.read_text() != want.get(p))
    out.mkdir(parents=True, exist_ok=True)
    for p in have - set(want):
        p.unlink()
    for p, text in want.items():
        p.write_text(text)
    return []


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--root", type=Path, default=REPO_ROOT)
    ap.add_argument("--check", action="store_true",
                    help="exit 1 if examples/registry/ is stale")
    args = ap.parse_args(argv)
    rows = build(args.root)
    stale = write_registry(args.root, rows, check=args.check)
    if stale:
        print("stale: " + ", ".join(stale) +
              "\nrun: python3 scripts/build_registry.py", file=sys.stderr)
        return 1
    if not args.check:
        print(summary(rows))
    return 0


if __name__ == "__main__":
    sys.exit(main())
