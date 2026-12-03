#!/usr/bin/env python3
"""Tests for check_well_separated.py's Moore handling.

No pytest dependency, matching test_aurus_adapt.py: run it directly
(``python3 scripts/test_check_well_separated.py``) and it exits non-zero on
the first failure. ltlsynt is not called; the query text is checked.
"""

from __future__ import annotations

import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import check_well_separated as ws  # noqa: E402

SPEC = """INFO {
  TITLE: "t"
  DESCRIPTION: "t"
  SEMANTICS: %s
  TARGET: Mealy
}
MAIN {
  INPUTS { r; rr; }
  OUTPUTS { g; }
  ASSUME { G (r <-> g) && G (rr | !rr); }
  GUARANTEE { G (r -> F g); }
}
"""


def parse(tmp_path: Path, semantics: str) -> ws.TlsfSpec:
    path = tmp_path / "spec.tlsf"
    path.write_text(SPEC % semantics)
    return ws.parse_tlsf(path)


def test_mealy_assumptions_unchanged(tmp_path: Path) -> None:
    spec = parse(tmp_path, "Mealy")
    assert not spec.moore
    assert spec.assumption_ltl() == "((G (r <-> g) && G (rr | !rr)))"


def test_moore_delays_every_input_atom(tmp_path: Path) -> None:
    spec = parse(tmp_path, "Moore")
    assert spec.moore
    assert spec.assumption_ltl() == (
        "((G (X(r) <-> g) && G (X(rr) | !X(rr))))")


if __name__ == "__main__":
    for test in (test_mealy_assumptions_unchanged,
                 test_moore_delays_every_input_atom):
        with tempfile.TemporaryDirectory() as tmp:
            test(Path(tmp))
    print("ok")
