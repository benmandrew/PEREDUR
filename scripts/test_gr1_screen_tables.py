#!/usr/bin/env python3
"""Check gr1_screen_tables.py: the macros it counts from a summary.tsv, and
that it refuses a summary that disagrees with the outcomes or the readable
files."""
from __future__ import annotations

import contextlib
import io
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gr1_screen_tables as T  # noqa: E402

CHECKS = 0
COLS = ["repairs", "unreadable", "wellsep_yes", "wellsep_no",
        "wellsep_undecided", "vacuous_yes", "vacuous_no", "vacuous_undecided",
        "valid", "undecided"]


def ok(cond, what):
    global CHECKS
    CHECKS += 1
    if not cond:
        raise SystemExit(f"FAIL: {what}")


def tsv(path: Path, header, rows):
    path.write_text("\t".join(header) + "\n" + "".join(
        "\t".join(map(str, r)) + "\n" for r in rows))


def main():
    summary = [
        # tool, id, then COLS
        ("original", "a", 1, 0, 0, 1, 0, 0, 1, 0, 0, 0),
        ("original", "b", 1, 0, 1, 0, 0, 1, 0, 0, 0, 0),
        ("GLASS", "a", 3, 1, 1, 1, 0, 0, 2, 0, 1, 0),
        ("JVTS-Repair", "b", 2, 0, 1, 0, 1, 0, 2, 0, 1, 1),
    ]
    outcomes = [("GLASS", "a", "x/a.spectra", "repair", 3, "", 1, ""),
                ("GLASS", "b", "x/b.spectra", "no-repair", 0, "", 1, ""),
                ("JVTS-Repair", "b", "x/b.spectra", "repair", 2, "", 1, ""),
                ("AMT13", "a", "x/a.spectra", "timeout", 0, "", 1, "")]
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        tsv(tmp / "summary.tsv", ["tool", "id"] + COLS, summary)
        tsv(tmp / "outcomes.tsv", ["tool", "id", "file", "outcome",
                                   "distinct", "raw", "wall_s", "note"],
            outcomes)
        (tmp / "readable.txt").write_text("x/a.spectra\nx/b.spectra\n")
        out = tmp / "tables" / "numbers-gr1-screen.tex"
        argv = ["--summary", str(tmp / "summary.tsv"),
                "--outcomes", str(tmp / "outcomes.tsv"),
                "--readable", str(tmp / "readable.txt"), "--out", str(out)]
        with contextlib.redirect_stdout(io.StringIO()):
            ok(T.main(argv) == 0, "a consistent summary is written")
        text = out.read_text()
        for macro, value in (("GlassRepairs", 3), ("GlassUnreadable", 1),
                             ("GlassWellSep", 1), ("GlassNonVacuous", 2),
                             ("GlassValid", 1), ("GlassFilesValid", 1),
                             ("JvtsUndecided", 1), ("JvtsFiles", 1),
                             ("AmtRepairs", 0), ("AmtFiles", 0),
                             ("OriginalNotWellSep", 1),
                             ("OriginalVacuous", 1),
                             ("OriginalUnreadable", 0)):
            line = f"\\newcommand{{\\GroneScreen{macro}}}{{{value}}}"
            ok(line in text, f"{line} in {text!r}")
        ok(text.count("\\newcommand") == 27, "27 macros")

        # A repair count that differs from the outcomes stops it.
        tsv(tmp / "outcomes.tsv", ["tool", "id", "file", "outcome",
                                   "distinct", "raw", "wall_s", "note"],
            [o if o[:2] != ("GLASS", "a") else o[:4] + (4,) + o[5:]
             for o in outcomes])
        with contextlib.redirect_stderr(io.StringIO()) as err:
            ok(T.main(argv) == 1, "a count mismatch exits 1")
        ok("GLASS a: 3 screened, 4 in the outcomes" in err.getvalue(),
           err.getvalue())

        # So does a readable file with no original row.
        tsv(tmp / "outcomes.tsv", ["tool", "id", "file", "outcome",
                                   "distinct", "raw", "wall_s", "note"],
            outcomes)
        (tmp / "readable.txt").write_text("x/a.spectra\nx/b.spectra\n"
                                          "x/c.spectra\n")
        with contextlib.redirect_stderr(io.StringIO()) as err:
            ok(T.main(argv) == 1, "a missing original exits 1")
        ok("2 originals screened, 3 readable" in err.getvalue(),
           err.getvalue())
    print(f"ok: {CHECKS} checks")


if __name__ == "__main__":
    main()
