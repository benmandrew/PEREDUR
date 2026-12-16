#!/usr/bin/env python3
"""Tests for probe_seeded.py on a Spectra subject.

No pytest dependency: run it directly (``python3 scripts/test_probe_seeded.py
[BUILD]``) and it exits non-zero on the first failure. The extension test
needs no build. The draw and the implication test run ``sample-mutants`` and
``compare`` from BUILD (default ``build``) and are skipped when it lacks them.
"""

import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))

import probe_seeded as P  # noqa: E402
from tool_runner import Tools, ToolMissing, run  # noqa: E402

REPO = Path(__file__).resolve().parents[1]

SPECTRA = """module m
env boolean req;
sys boolean grant;
asm GF req;
gar G grant;
"""

TLSF = """INFO {
  TITLE:       "m"
  DESCRIPTION: "the module above, named as the Spectra reader names it"
  SEMANTICS:   Mealy,Strict
  TARGET:      Mealy
}
MAIN {
  INPUTS { e_req; }
  OUTPUTS { s_grant; }
  ASSUMPTIONS { G F e_req; }
  ASSERT { s_grant; }
}
"""


def check(got, want, msg):
    if got != want:
        print(f"FAIL: {msg}\n  got:  {got!r}\n  want: {want!r}")
        sys.exit(1)


def test_spec_extension():
    with tempfile.TemporaryDirectory() as tmp:
        for ext in (".tlsf", ".spectra", ".json", ".psp"):
            subject = Path(tmp) / ext[1:]
            subject.mkdir()
            (subject / f"spec{ext}").write_text("")
            check(P.spec_extension(subject), ext, f"spec{ext}")


def test_spectra_draw_and_implies(tools: Tools):
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        spec = work / "spec.spectra"
        spec.write_text(SPECTRA)
        samples = work / "samples"
        out = run([tools.driver("sample-mutants"), spec, "--config",
                   REPO / "example-config.toml", "--out", samples,
                   "--draws", "20", "--depth", "2", "--seed", "1"], 120)
        check(out is not None and out.returncode, 0, "sample-mutants exit")
        drawn = {p.suffix for p in samples.iterdir() if p.name != "index.tsv"}
        check(drawn, {".tlsf"}, "a Spectra input draws TLSF samples")
        # compare reads a directory of TLSF samples against a Spectra ideal.
        (samples / "same.tlsf").write_text(TLSF)
        above = P.implies(tools, samples, spec, work, P.Budget(0, 60), [])
        check("same.tlsf" in above, True, "the TLSF copy implies the ideal")


def main():
    test_spec_extension()
    tools = Tools(REPO / (sys.argv[1] if len(sys.argv) > 1 else "build"))
    try:
        for name in ("sample-mutants", "compare"):
            tools.driver(name)
    except ToolMissing as exc:
        print(f"skipping the build tests: {exc}")
    else:
        test_spectra_draw_and_implies(tools)
    print("ok")


if __name__ == "__main__":
    main()
