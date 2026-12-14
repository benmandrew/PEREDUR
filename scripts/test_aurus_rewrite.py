#!/usr/bin/env python3
"""Tests for the text rules of aurus_rewrite.py and of
import_tlsf_bases.py --release. Runs no binary; exits non-zero on a
failure."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))

import aurus_rewrite as A  # noqa: E402
import import_tlsf_bases as I  # noqa: E402

SPEC = """INFO {
  TITLE: "t"
  SEMANTICS: Mealy
  TARGET: Mealy
}

MAIN {
  INPUTS {
    r;
  }
  OUTPUTS {
    g;
  }
  REQUIRE {
    (r) -> (X (! (r)));
  }
  ASSERT {
    (r) -> (g);
    (g) -> (r);
  }
  GUARANTEE {
    G (F (g));
  }
}
"""

WANT = """INFO {
  TITLE: "t"
  SEMANTICS: Mealy
  TARGET: Mealy
}

MAIN {
  INPUTS {
    r;
  }
  OUTPUTS {
    g;
  }
  GUARANTEE {
    G (F (g));
    G ((r) -> (g));
    G ((g) -> (r));
  }
  ASSUME {
    G ((r) -> (X (! (r))));
  }
}
"""


def check(got, want, msg):
    if got != want:
        print(f"FAIL: {msg}\n  got:  {got!r}\n  want: {want!r}")
        sys.exit(1)


def main() -> int:
    check(A.rewrite(SPEC), (WANT, True), "ASSERT and REQUIRE move")
    check(A.rewrite(WANT), (WANT, False), "no ASSERT or REQUIRE: unchanged")
    check(A.fault_sections("GUARANTEE[2] ;; ASSUME[0] ;; GUARANTEE[1]"),
          ["ASSUME", "GUARANTEE"], "fault sections in TLSF order")
    check(A.fault_sections("PRESET[0]"), ["PRESET"], "one section")

    def row(family, stem):
        return {"family": family, "stem": stem}
    check(I.release_cluster(row("amba/amba_decomposed", "x")),
          "amba/amba_decomposed", "a plain directory is the cluster")
    check(I.release_cluster(row("tsl_smart_home_jarvis/extracted",
                                "checklampcontroller")),
          "tsl_smart_home_jarvis/light", "prefix and alias")
    check(I.release_cluster(row("tsl_paper/x", "twocounters2")),
          "tsl_paper/twocounters", "stem prefix")
    check(I.release_cluster(row("tsl_paper/x", "radarboard")),
          "tsl_paper/radarboard", "an unlisted stem is its own cluster")
    print("ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
