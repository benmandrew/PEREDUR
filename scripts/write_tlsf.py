#!/usr/bin/env python3
"""Write a FRETISH (`spec.json`) or PSP (`spec.psp`) specification as basic
TLSF, so that a native FRETISH or PSP specification can join the TLSF pool.

    python3 scripts/write_tlsf.py examples/rad/spec.json            # stdout
    python3 scripts/write_tlsf.py --beside examples/rad/spec.json   # rad/tlsf/spec.tlsf
    python3 scripts/write_tlsf.py --check --jobs 4 SPEC...          # lab host

The lowering is the engine's own: the script runs the build's `ltl` on the
source and reads each requirement's `LTL:` line, so a sentence lowers here
exactly as `realize` and `peredur` lower it. The file it writes says the same
thing in TLSF:

- `INPUTS` are the source's environment signals (`in_atoms`, then each FRETISH
  mode that is not an atom, as `environment_signals` in src/requirement.cpp
  gives `ltlsynt`), and `OUTPUTS` its `out_atoms`.
- Each requirement is one item, in source order: assumptions under `ASSUME`
  and guarantees under `GUARANTEE`, so the TLSF arm and `seed_corpus.py` see
  one slot per source requirement. The engine's loader drops a requirement
  equal to an earlier one, and so does the writer. A `fixed` entry (PSP or FRETISH) is an item
  like any other. Nothing goes under `ASSERT`: an invariant lowering is kept
  whole, `G(...)` and all, because stripping its `G` would change the slot's
  text and its syntactic distance, and a Strict reader lowers `ASSERT` under a
  weak until instead.
- `SEMANTICS` and `TARGET` are Mealy, which is how `realize` reads both
  source languages, so the standard TLSF lowering of the file is
  `(A1 & ... & An) -> (G1 & ... & Gm)`, or the guarantees alone when there
  are no assumptions: the source's own combined formula.

The `weakenable` flag and the PSP and FRETISH structure do not survive: a TLSF
item is a formula.

Atom names are renamed where TLSF or SPOT would misread them, and the map is
written in a comment at the head of the file:

- an input with an uppercase letter is lower-cased, since `ltlsynt --ins`
  never matches such a name and the input would silently become an output;
- a name that is a TLSF keyword or LTL operator (`X`, `F`, `G`, `U`, `R`, `W`,
  `M`, `true`, `false`, a section name, ...) or that begins with `F`, `G` or
  `X` followed by a letter or `_` (SPOT reads `Fail` as `F(ail)`) gains the
  prefix `a_`;
- a renamed name that would clash with another atom gains `_` until it does
  not.

`--check` asks, for each source, whether the written file's combined LTL (from
`ltl` on the TLSF) is the source's lowering, first by Spot's normal form and
then with `ltlfilt --equivalent-to`, and whether `realize` gives both the same
verdict. It solves, so run it on a lab host. It prints one TSV row per source.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
import tempfile
from dataclasses import dataclass, field
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from common import REPO_ROOT  # noqa: E402

# Operators the engine's printer (Formula::to_string) writes, unary and binary.
UNARY_OPS = {"X", "F", "G"}
BINARY_OPS = {"U", "R", "W"}
CONSTANTS = {"true", "false"}

# Names an atom may not take in the written file: the LTL operators and
# constants, and the words basic and full TLSF (syfco) reserve.
RESERVED = UNARY_OPS | BINARY_OPS | CONSTANTS | {
    "M", "INFO", "MAIN", "GLOBAL", "PARAMETERS", "DEFINITIONS", "TITLE",
    "DESCRIPTION", "SEMANTICS", "TARGET", "TAGS", "INPUTS", "OUTPUTS",
    "INITIALLY", "PRESET", "REQUIRE", "REQUIREMENTS", "ASSUME",
    "ASSUMPTIONS", "ASSERT", "INVARIANTS", "GUARANTEE", "GUARANTEES",
    "Mealy", "Moore", "Strict", "Finite", "enum", "if", "otherwise", "SUM",
    "PROD", "IN", "SIZE", "MIN", "MAX", "MOD", "MUL", "DIV", "PLUS", "MINUS",
    "AND", "OR", "NOT", "IMPLIES", "EQUIV", "NEXT", "UNTIL", "RELEASE",
    "WEAK", "GLOBALLY", "FINALLY", "CAP", "CUP", "ELEM", "SUBSETEQ",
    "SIZEOF", "X_", "NULL",
}

TOKEN = re.compile(r"\s*(?:(?P<ident>[A-Za-z_][A-Za-z0-9_]*)|"
                   r"(?P<op><->|->|&&|\|\||[&|!()\[\]]|\d+))")

WORD = re.compile(r"[A-Za-z0-9_]")
HEAD = re.compile(r"^  \[(assumption|guarantee)\] (.*)$")
LTL_LINE = re.compile(r"^    LTL: (.*)$")
COMBINED = re.compile(r"^  combined LTL: (.*)$")


class WriteError(ValueError):
    """A source the writer cannot express faithfully."""


@dataclass
class Lowered:
    """One requirement: its sentence as `ltl` prints it, and its LTL."""
    sentence: str
    ltl: str


@dataclass
class Source:
    """What the writer reads of a specification."""
    path: Path
    inputs: list[str]
    outputs: list[str]
    assumptions: list[Lowered] = field(default_factory=list)
    guarantees: list[Lowered] = field(default_factory=list)


def parse_ltl_output(text: str) -> tuple[list[Lowered], list[Lowered]]:
    """The assumptions and guarantees of a FRETISH or PSP `ltl` listing, in
    order."""
    sides: dict[str, list[Lowered]] = {"assumption": [], "guarantee": []}
    pending: tuple[str, str] | None = None
    for line in text.splitlines():
        head = HEAD.match(line)
        if head:
            if pending:
                raise WriteError(f"no LTL line after: {line!r}")
            pending = (head.group(1), head.group(2))
            continue
        ltl = LTL_LINE.match(line)
        if ltl:
            if not pending:
                raise WriteError(f"LTL line with no requirement: {line!r}")
            sides[pending[0]].append(Lowered(pending[1], ltl.group(1)))
            pending = None
        elif line.strip():
            raise WriteError(f"unexpected line in ltl output: {line!r}")
    if pending:
        raise WriteError("ltl output ends inside a requirement")
    return sides["assumption"], sides["guarantee"]


def environment_signals(doc: dict) -> list[str]:
    """`in_atoms`, then each mode that is neither an input nor an output, as
    `environment_signals` in src/requirement.cpp gives them to ltlsynt."""
    atoms = set(doc.get("in_atoms", [])) | set(doc.get("out_atoms", []))
    signals = list(doc.get("in_atoms", []))
    signals += [m for m in doc.get("modes", []) if m not in atoms]
    return signals


def unsafe(name: str) -> bool:
    """Whether TLSF or SPOT would misread @p name as written."""
    return name in RESERVED or re.match(r"[FGX][A-Za-z_]", name) is not None


def tlsf_names(inputs: list[str], outputs: list[str]) -> dict[str, str]:
    """The renaming of the atoms of a specification that needs one. Names
    that need none keep their spelling and are claimed first, so a renamed
    atom never takes the name of another."""
    wanted: dict[str, str] = {}
    for name in inputs + outputs:
        new = name.lower() if name in inputs else name
        if unsafe(new):
            new = "a_" + new
        wanted[name] = new
    taken = {n for n, w in wanted.items() if n == w}
    renames: dict[str, str] = {}
    for name, new in wanted.items():
        if new == name:
            continue
        while new in taken:
            new += "_"
        taken.add(new)
        renames[name] = new
    return renames


def tokens(ltl: str) -> list[tuple[str, str]]:
    """The tokens of a formula as the engine prints it, as (kind, text)."""
    out, pos = [], 0
    ltl = ltl.rstrip()
    while pos < len(ltl):
        match = TOKEN.match(ltl, pos)
        if not match or match.end() == pos:
            raise WriteError(f"cannot read {ltl[pos:pos + 20]!r} in {ltl!r}")
        kind = "ident" if match.group("ident") else "op"
        out.append((kind, match.group(kind)))
        pos = match.end()
    return out


def rewrite(ltl: str, atoms: set[str], renames: dict[str, str],
            tlsf: bool) -> str:
    """@p ltl with its atoms renamed, in TLSF syntax (`&&`, `||`) when @p tlsf
    and in Spot's otherwise. An identifier that spells an operator is read as
    the operator where the grammar allows one there, and as an atom
    elsewhere: a unary operator is followed by an operand, which an atom never
    is, and a binary one follows an operand, which an atom never does."""
    toks = tokens(ltl)
    out: list[str] = []
    after_operand = False  # the last token ended an operand
    for i, (kind, text) in enumerate(toks):
        nxt = toks[i + 1] if i + 1 < len(toks) else None
        if kind == "op":
            if text in ("&", "&&"):
                out.append("&&" if tlsf else "&")
            elif text in ("|", "||"):
                out.append("||" if tlsf else "|")
            elif text in ("[", "]") or text.isdigit():
                raise WriteError(f"bounded operator in {ltl!r}")
            else:
                out.append(text)
            after_operand = text == ")"
            continue
        if (text in UNARY_OPS and not after_operand and nxt is not None
                and (nxt[1] in ("(", "!", "[") or nxt[0] == "ident")):
            out.append(text)
            after_operand = False
        elif text in BINARY_OPS and after_operand:
            out.append(text)
            after_operand = False
        elif text in atoms:
            out.append(renames.get(text, text))
            after_operand = True
        elif text in CONSTANTS:
            out.append(text)
            after_operand = True
        else:
            raise WriteError(f"undeclared name {text!r} in {ltl!r}")
    return spaced(out)


def spaced(parts: list[str]) -> str:
    """Joins tokens with the engine's spacing: binary connectives spaced, the
    rest tight."""
    text = ""
    for part in parts:
        if part in ("&&", "||", "&", "|", "->", "<->", "U", "R", "W"):
            text += f" {part} "
        else:
            if text and WORD.match(text[-1]) and WORD.match(part[0]):
                text += " "
            text += part
    return text


def combined(assumptions: list[str], guarantees: list[str]) -> str:
    """`(A1 & ... & An) -> (G1 & ... & Gm)`, as both languages conjoin a
    specification (Specification::to_ltl), in Spot syntax."""
    g = " & ".join(f"({f})" for f in guarantees) or "true"
    if not assumptions:
        return g
    return "(" + " & ".join(f"({f})" for f in assumptions) + f") -> ({g})"


def load_source(path: Path, ltl_text: str) -> Source:
    doc = json.loads(path.read_text())
    assumptions, guarantees = parse_ltl_output(ltl_text)
    for side, lowered in (("assumptions", assumptions),
                          ("guarantees", guarantees)):
        # The loader keeps the first of equal requirements (Specification's
        # constructor, in both languages), so ltl may list fewer than the
        # file holds, but never more, and none only when the file has none.
        if len(lowered) > len(doc.get(side, [])) or (
                doc.get(side) and not lowered):
            raise WriteError(f"{path}: {len(doc.get(side, []))} {side} in "
                             f"the file but {len(lowered)} in ltl's output")
        if any(r.get("removed") for r in doc.get(side, [])):
            raise WriteError(f"{path}: a removed requirement in {side}")
    return Source(path, environment_signals(doc), list(doc["out_atoms"]),
                  assumptions, guarantees)


def source_ltl(source: Source) -> tuple[str, dict[str, str]]:
    """The source's combined lowering over the written file's names."""
    renames = tlsf_names(source.inputs, source.outputs)
    atoms = set(source.inputs) | set(source.outputs)
    return combined(
        [rewrite(r.ltl, atoms, renames, False) for r in source.assumptions],
        [rewrite(r.ltl, atoms, renames, False) for r in source.guarantees],
    ), renames


def escape(text: str) -> str:
    return text.replace("\\", "\\\\").replace('"', '\\"')


def write_tlsf(source: Source, title: str) -> str:
    """The TLSF text of @p source. Comments stay outside the sections, whose
    every line is one item, as `seed_corpus.py` reads them."""
    renames = tlsf_names(source.inputs, source.outputs)
    atoms = set(source.inputs) | set(source.outputs)
    try:
        shown = source.path.resolve().relative_to(REPO_ROOT)
    except ValueError:
        shown = source.path
    lines = [f"// Written by scripts/write_tlsf.py from {shown}.",
             "// ASSUME item i is source assumption i, and GUARANTEE item j "
             "source guarantee j."]
    for old, new in renames.items():
        lines.append(f"// Renamed: {old} -> {new}")
    lines += [
        "INFO {",
        f'  TITLE:       "{escape(title)}"',
        f'  DESCRIPTION: "{escape(f"Written from {shown}")}"',
        "  SEMANTICS:   Mealy",
        "  TARGET:      Mealy",
        "}",
        "",
        "MAIN {",
    ]
    for name, signals in (("INPUTS", source.inputs),
                          ("OUTPUTS", source.outputs)):
        lines.append(f"  {name} {{")
        lines += [f"    {renames.get(s, s)};" for s in signals]
        lines.append("  }")
    for name, reqs in (("ASSUME", source.assumptions),
                       ("GUARANTEE", source.guarantees)):
        if not reqs:
            continue
        lines.append(f"  {name} {{")
        lines += [f"    {rewrite(r.ltl, atoms, renames, True)};"
                  for r in reqs]
        lines.append("  }")
    lines.append("}")
    return "\n".join(lines) + "\n"


def beside(path: Path) -> Path:
    """Where `--beside` writes @p path's TLSF: `tlsf/spec.tlsf` in a subject's
    directory, since a `spec.tlsf` beside `spec.json` would take its place for
    `lint-ideals` (which prefers TLSF and would read the FRETISH ideals in
    `fixes/` against it) and join the TLSF corpus of the symbolic suite; and
    `<name>.tlsf` beside a `<name>.psp` in a flat directory."""
    if path.stem == "spec":
        return path.parent / "tlsf" / "spec.tlsf"
    return path.with_suffix(".tlsf")


def title_of(path: Path) -> str:
    return path.parent.name if path.stem == "spec" else path.stem


# --- the tools --------------------------------------------------------------

def lower(tools, path: Path, pin=()) -> str:
    from tool_runner import run
    out = run([tools.driver("ltl"), path], 600, pin=pin)
    if out is None or out.returncode != 0:
        raise WriteError(f"{path}: ltl failed: "
                         f"{out.stderr.strip() if out else 'timed out'}")
    return out.stdout


def convert(tools, path: Path, pin=()) -> tuple[Source, str]:
    source = load_source(path, lower(tools, path, pin))
    return source, write_tlsf(source, title_of(path))


def verdict(tools, path: Path, timeout: float, pin) -> str:
    from tool_runner import run
    out = run([tools.driver("realize"), "--timeout", str(int(timeout)), path],
              timeout + 60, pin=pin)
    if out is None:
        return "timeout"
    text = out.stdout.strip()
    if out.returncode == 0 and text in ("REALIZABLE", "UNREALIZABLE"):
        return text.lower()
    return "timeout" if "timed out" in out.stderr else "error"


def equivalence(tools, a: str, b: str, timeout: float, pin) -> str:
    """`identical` when Spot reads both as one formula, else `equivalent`,
    `different` or `timeout` from `ltlfilt --equivalent-to`."""
    from tool_runner import run
    ltlfilt = tools.spot("ltlfilt")
    out = run([ltlfilt, "-F", "-"], timeout, stdin=f"{a}\n{b}\n", pin=pin)
    if out is not None and out.returncode == 0:
        norm = out.stdout.splitlines()
        if len(norm) == 2 and norm[0] == norm[1]:
            return "identical"
    out = run([ltlfilt, "-F", "-", "--equivalent-to", b], timeout,
              stdin=a + "\n", pin=pin)
    if out is None:
        return "timeout"
    if out.returncode not in (0, 1):
        return "error"
    return "equivalent" if out.stdout.strip() else "different"


def check(tools, path: Path, out_dir: Path, timeout: float, pin) -> dict:
    row = {"spec": str(path), "assume": "", "guarantee": "", "renamed": "",
           "ltl": "", "source": "", "tlsf": "", "agree": ""}
    try:
        source, text = convert(tools, path, pin)
    except WriteError as exc:
        row["ltl"] = f"error: {exc}"
        return row
    written = out_dir / (re.sub(r"[^A-Za-z0-9_.-]", "_", str(path)) +
                         ".tlsf")
    written.write_text(text)
    want, renames = source_ltl(source)
    row.update(assume=len(source.assumptions),
               guarantee=len(source.guarantees),
               renamed=" ".join(f"{o}->{n}" for o, n in renames.items()))
    got = [m.group(1) for m in map(COMBINED.match,
                                   lower(tools, written, pin).splitlines())
           if m]
    row["ltl"] = (equivalence(tools, want, got[0], timeout, pin)
                  if len(got) == 1 else "error: no combined LTL")
    row["source"] = verdict(tools, path, timeout, pin)
    row["tlsf"] = verdict(tools, written, timeout, pin)
    row["agree"] = str(row["source"] == row["tlsf"]
                       and row["source"] in ("realizable", "unrealizable"))
    return row


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description=__doc__.split("\n\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("specs", nargs="+", type=Path,
                        help="spec.json (FRETISH) or .psp (PSP) files")
    parser.add_argument("--bin", type=Path, default=REPO_ROOT /
                        "build-release",
                        help="the build whose ltl and realize to run "
                        "(default build-release)")
    where = parser.add_mutually_exclusive_group()
    where.add_argument("-o", "--out", type=Path,
                       help="write the one source's TLSF here")
    where.add_argument("--beside", action="store_true",
                       help="write each source's TLSF to tlsf/spec.tlsf in "
                       "its directory (<name>.tlsf beside a <name>.psp)")
    where.add_argument("--check", action="store_true",
                       help="check each conversion and print TSV; solves")
    parser.add_argument("--jobs", type=int, default=1,
                        help="sources checked at once, one CPU each")
    parser.add_argument("--timeout", type=float, default=600,
                        help="seconds per realize or ltlfilt call")
    parser.add_argument("--keep", type=Path,
                        help="with --check, keep the written files here")
    args = parser.parse_args(argv)

    from tool_runner import CpuPool, Tools
    tools = Tools(args.bin)

    if args.check:
        pool = CpuPool(args.jobs)
        fields = ["spec", "assume", "guarantee", "renamed", "ltl", "source",
                  "tlsf", "agree"]
        print("\t".join(fields), flush=True)
        failed = 0
        with tempfile.TemporaryDirectory() as tmp:
            out_dir = args.keep or Path(tmp)
            out_dir.mkdir(parents=True, exist_ok=True)
            for row in pool.imap(
                    lambda p, pin: check(tools, p, out_dir, args.timeout,
                                         pin), args.specs):
                failed += not (row["ltl"] in ("identical", "equivalent")
                               and row["agree"] == "True")
                print("\t".join(str(row[f]) for f in fields), flush=True)
        print(f"{len(args.specs) - failed} of {len(args.specs)} pass",
              file=sys.stderr)
        return 1 if failed else 0

    if args.out and len(args.specs) != 1:
        parser.error("--out takes one source")
    status = 0
    for path in args.specs:
        try:
            source, text = convert(tools, path)
        except WriteError as exc:
            print(exc, file=sys.stderr)
            status = 1
            continue
        renames = tlsf_names(source.inputs, source.outputs)
        if renames:
            print(f"{path}: renamed " + ", ".join(
                f"{o} -> {n}" for o, n in renames.items()), file=sys.stderr)
        if args.out:
            args.out.write_text(text)
        elif args.beside:
            out = beside(path)
            out.parent.mkdir(exist_ok=True)
            out.write_text(text)
        else:
            sys.stdout.write(text)
    return status


if __name__ == "__main__":
    sys.exit(main())
