#!/usr/bin/env python3
"""Write the AuRUS input of each subject of the TLSF seeded corpus and check
that it means what the subject means.

AuRUS edits only the ASSUME and GUARANTEE sections. The rewrite moves each
``ASSERT φ`` to ``GUARANTEE G (φ)`` and each ``REQUIRE ψ`` to
``ASSUME G (ψ)`` and leaves every other section as it is. It is *exact* when
the combined LTL of the rewrite (``ltl``) is equivalent to the subject's under
``ltlfilt --equivalent-to`` from the build's Spot. A subject with no ASSERT
or REQUIRE is checked too, though its rewrite is the same text.

Each subject's faults lie in the sections its ``seed.json`` slots name. The
rewrite moves an ASSERT fault to GUARANTEE and a REQUIRE fault to ASSUME, so
a fault is in AuRUS's reach unless it is in PRESET or INITIALLY.

Writes ``subjects/<id>/aurus.tlsf`` for every subject under ``--corpus`` and
``aurus.tsv`` beside them, one row per subject: the fault sections (``+``
between them, in TLSF order), whether every fault is in AuRUS's reach,
whether the rewrite moved anything, the check's verdict (``exact``,
``differs``, ``timeout`` or ``error``) and its seconds. A subject whose
rewrite is not exact keeps its row and file, so the corpus lists it.

    python3 scripts/aurus_rewrite.py --corpus examples/tlsf-seeded --jobs 8
"""

from __future__ import annotations

import argparse
import csv
import json
import re
import sys
import time
from pathlib import Path

from tool_runner import CpuPool, ToolMissing, Tools, run

REPO = Path(__file__).resolve().parents[1]
SECTIONS = ("INITIALLY", "PRESET", "REQUIRE", "ASSUME", "ASSERT", "GUARANTEE")
OUT_OF_REACH = {"INITIALLY", "PRESET"}
MOVED = {"ASSERT": "GUARANTEE", "REQUIRE": "ASSUME"}
FIELDS = ("subject", "fault_sections", "in_reach", "rewritten", "verdict",
          "seconds")
# A section, from its name to the line that closes it.
BLOCK = r"^[ \t]*{}\s*\{{(.*?)\n[ \t]*\}}[ \t]*\n?"


def take(text: str, section: str) -> tuple[list[str], str]:
    """The conjuncts of @p section and @p text without that section."""
    m = re.search(BLOCK.format(section), text, re.S | re.M)
    if not m:
        return [], text
    found = [c.strip() for c in m.group(1).split(";") if c.strip()]
    return found, text[:m.start()] + text[m.end():]


def add(text: str, section: str, conjuncts: list[str]) -> str:
    """@p text with @p conjuncts appended to @p section, which is made at the
    end of MAIN when absent."""
    if not conjuncts:
        return text
    lines = "".join(f"\n    {c};" for c in conjuncts)
    m = re.search(BLOCK.format(section), text, re.S | re.M)
    if m:
        return text[:m.end(1)] + lines + text[m.end(1):]
    end = text.rstrip().rfind("}")
    return text[:end] + f"  {section} {{{lines}\n  }}\n" + text[end:]


def rewrite(text: str) -> tuple[str, bool]:
    """The AuRUS form of @p text, and whether it differs from @p text."""
    asserts, text = take(text, "ASSERT")
    requires, text = take(text, "REQUIRE")
    text = add(text, "GUARANTEE", [f"G ({c})" for c in asserts])
    text = add(text, "ASSUME", [f"G ({c})" for c in requires])
    return text, bool(asserts or requires)


def fault_sections(slots: str) -> list[str]:
    """The sections @p slots (``GUARANTEE[2] ;; ASSUME[0]``) name, in TLSF
    order."""
    named = {s.strip().split("[")[0] for s in slots.split(";;") if s.strip()}
    unknown = named - set(SECTIONS)
    assert not unknown, f"unknown section in {slots!r}"
    return [s for s in SECTIONS if s in named]


def combined(tools: Tools, path: Path, timeout: float,
             pin: list[str]) -> str | None:
    out = run([tools.driver("ltl"), path], timeout, pin=pin)
    if out is None or out.returncode != 0:
        return None
    for ln in out.stdout.splitlines():
        if ln.strip().startswith("combined LTL:"):
            return ln.split(":", 1)[1].strip()
    return None


def equivalent(tools: Tools, a: str, b: str, timeout: float,
               pin: list[str]) -> str:
    """``exact``, ``differs``, ``timeout`` or ``error``. @p a goes on stdin,
    @p b on the command line, which --equivalent-to requires."""
    out = run([tools.spot("ltlfilt"), "-F", "-", "--equivalent-to", b,
               "-c"], timeout, stdin=a + "\n", pin=pin)
    if out is None:
        return "timeout"
    count = out.stdout.strip()
    return {"1": "exact", "0": "differs"}.get(count, "error")


def check(task: tuple[Tools, Path, float], pin: list[str]) -> dict:
    tools, subject, timeout = task
    spec = subject / "spec.tlsf"
    meta = json.loads((subject / "seed.json").read_text())
    sections = fault_sections(meta["slots"])
    text, moved = rewrite(spec.read_text())
    dest = subject / "aurus.tlsf"
    dest.write_text(text)
    start = time.monotonic()
    a = combined(tools, spec, timeout, pin)
    b = combined(tools, dest, timeout, pin)
    verdict = ("error" if a is None or b is None
               else equivalent(tools, a, b, timeout, pin))
    return {"subject": subject.name, "fault_sections": "+".join(sections),
            "in_reach": int(not OUT_OF_REACH & set(sections)),
            "rewritten": int(moved), "verdict": verdict,
            "seconds": f"{time.monotonic() - start:.2f}"}


def main() -> int:
    ap = argparse.ArgumentParser(description=(__doc__ or "").split("\n\n")[0])
    ap.add_argument("--corpus", type=Path,
                    default=REPO / "examples" / "tlsf-seeded")
    ap.add_argument("--bin", type=Path, default=REPO / "build-release",
                    help="build directory holding ltl; ltlfilt comes from "
                         "its Spot")
    ap.add_argument("--jobs", type=int, default=2,
                    help="subjects checked at once, each pinned to one CPU")
    ap.add_argument("--timeout", type=float, default=600,
                    help="seconds for each tool run")
    args = ap.parse_args()
    try:
        tools = Tools(args.bin)
        tools.driver("ltl")
        tools.spot("ltlfilt")
        pool = CpuPool(args.jobs)
    except (ToolMissing, ValueError) as exc:
        print(exc, file=sys.stderr)
        return 1
    subjects = sorted(d for d in (args.corpus / "subjects").iterdir()
                      if (d / "spec.tlsf").is_file())
    rows = pool.map(check, [(tools, s, args.timeout) for s in subjects])
    with (args.corpus / "aurus.tsv").open("w", newline="") as fh:
        w = csv.DictWriter(fh, fieldnames=FIELDS, delimiter="\t",
                           lineterminator="\n")
        w.writeheader()
        w.writerows(rows)
    verdicts: dict[str, int] = {}
    for r in rows:
        verdicts[r["verdict"]] = verdicts.get(r["verdict"], 0) + 1
    print(f"{len(rows)} subjects: " + ", ".join(
        f"{n} {v}" for v, n in sorted(verdicts.items())), file=sys.stderr)
    for r in rows:
        if r["verdict"] != "exact":
            print(f"  {r['subject']}: {r['verdict']}", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
