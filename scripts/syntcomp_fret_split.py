#!/usr/bin/env python3
"""Split a queries file across lab hosts, solving at a 900 s limit.

    split.py <queries.json> <out-prefix> <host>:<weight> [<host>:<weight> ...]

Every earlier results file beside the queries file is read. A query whose (spec, kind,
hash) already has a decisive verdict is seeded into the part's results file,
so `syntcomp_fret_check.py solve` skips it. So is a timeout from a run whose limit was at
least 900 s: the user takes 900 s as final (2026-12-03), and the report counts
such a query as timed out. Every other query is solved at 900 s. Specs stay
whole within a part, and parts are balanced by unsolved query count.

Writes <out-prefix>-<host>-<tier>.json (and a seeded .results.jsonl) and
prints one `syntcomp_fret_remote.sh push` line per part.
"""
import glob
import json
import os
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from syntcomp_fret_check import qhash  # noqa: E402

LIMIT = 900
# Runs from before results recorded timeout_s, whose limit was >= 900 s.
FINAL_FILES = ("arb2.", "arb3-", "prio-", "ra-long.")


def final(r):
    return r is not None and (
        {r["black"], r["spot"]} & {"equivalent", "different"}
        or r.get("timeout_s", 0) >= LIMIT)


def main():
    src, prefix = Path(sys.argv[1]), sys.argv[2]
    hosts = [(h, float(w)) for h, w in (a.split(":") for a in sys.argv[3:])]
    queries = json.loads(src.read_text())

    prior: dict = {}
    for f in sorted(glob.glob(str(src.parent / "*.results.jsonl")), key=os.path.getmtime):
        if f.startswith(prefix):
            continue
        for line in open(f):
            try:
                r = json.loads(line)
            except json.JSONDecodeError:
                continue
            if "timeout_s" not in r and Path(f).name.startswith(FINAL_FILES):
                r["timeout_s"] = LIMIT
            prior[(r["spec"], r["kind"], r["hash"])] = r

    seed: dict = {}
    tiers: dict = {"short": {}}
    for spec, entry in queries.items():
        for tier in tiers:
            tiers[tier][spec] = dict(entry, queries={})
        for kind, (phi, psi) in entry["queries"].items():
            r = prior.get((spec, kind, qhash(phi, psi)))
            if final(r):
                seed.setdefault(spec, []).append(r)
            tiers["short"][spec]["queries"][kind] = [phi, psi]

    total_w = sum(w for _, w in hosts)
    for tier, timeout in (("short", LIMIT),):
        specs = {s: e for s, e in tiers[tier].items() if e["queries"]}

        def unsolved(s):
            done = {r["kind"] for r in seed.get(s, [])}
            return sum(k not in done for k in specs[s]["queries"])

        load = {h: 0.0 for h, _ in hosts}
        parts: dict = {h: {} for h, _ in hosts}
        for s in sorted(specs, key=unsolved, reverse=True):
            h = min(hosts, key=lambda hw: (load[hw[0]] + unsolved(s)) / hw[1])[0]
            parts[h][s] = specs[s]
            load[h] += unsolved(s)
        for h, w in hosts:
            if not parts[h]:
                continue
            out = Path(f"{prefix}-{h}-{tier}.json")
            out.write_text(json.dumps(parts[h]))
            with open(out.with_suffix("").as_posix() + ".results.jsonl", "w") as f:
                for s in parts[h]:
                    for r in seed.get(s, []):
                        if r["kind"] in parts[h][s]["queries"]:
                            f.write(json.dumps(r) + "\n")
            jobs = max(1, round(24 * w / total_w))
            print(f"# {int(load[h])} to solve")
            print(f"scripts/syntcomp_fret_remote.sh push {out} {h} {jobs} {timeout}")


if __name__ == "__main__":
    main()
