"""Write outcomes.tsv: one row per (tool, file) over all 46 files.

outcome is one of: repair, no-repair (search ended with none), cap (stopped at
1000 distinct repairs), timeout (7200 s, repairs printed before it kept),
already-realisable, out-of-memory, crash, or unreadable (the file does not
parse in the artifact; not run).
"""
import os, re, sys
here = sys.argv[1]
TOOLS = {"UF": "GLASS", "BFS": "JVTS-Repair", "ALUR": "AMT13"}
rows = []
for f in open(os.path.join(here, "unreadable.txt")).read().split():
    for alg in TOOLS:
        rows.append((TOOLS[alg], os.path.basename(f)[:-8], f, "unreadable", "", "", "", "parse error in the artifact and in import_spectra.py"))
for f in open(os.path.join(here, "readable.txt")).read().split():
    id = os.path.basename(f)[:-8]
    for alg in TOOLS:
        base = os.path.join(here, "out", f"{alg}.{id}")
        if not os.path.exists(base + ".done"):
            rows.append((TOOLS[alg], id, f, "not-run", "", "", "", "")); continue
        _, _, _, rc, wall = open(base + ".done").read().rstrip("\n").split("\t")
        out = open(base + ".out", errors="replace").read()
        err = open(base + ".err", errors="replace").read()
        distinct = len(re.findall(r"^@@REPAIR ", out, re.M))
        end = re.search(r"^@@(DONE|CAP) (\d+) (\d+) (\d+)$", out, re.M)
        raw = end.group(3) if end else ""
        if "@@REALIZABLE" in out: k = "already-realisable"
        elif "java.lang.OutOfMemoryError" in err: k = "out-of-memory"
        elif end and end.group(1) == "CAP": k = "cap"
        elif end: k = "repair" if distinct else "no-repair"
        elif rc in ("124", "137"): k = "timeout"
        else: k = "crash"
        note = ""
        if k == "crash":
            m = re.search(r"^\S*(Exception|Error)[^\n]*", err, re.M)
            note = m.group(0)[:200] if m else f"exit {rc}"
        rows.append((TOOLS[alg], id, f, k, str(distinct), raw, wall, note))
with open(os.path.join(here, "outcomes.tsv"), "w") as o:
    o.write("tool\tid\tfile\toutcome\tdistinct\traw\twall_s\tnote\n")
    for r in sorted(rows): o.write("\t".join(r) + "\n")
print(f"outcomes.tsv: {len(rows)} rows")
