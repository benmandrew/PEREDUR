GR(1) repair tools (GLASS = UF, JVTS-Repair = BFS, AMT13 = ALUR) from the ICSE 2019
artifact on the 46 tagged-unrealisable SYNTECH files of EVALUATION.md (RQ1):
rows of PEREDUR examples/psp-syntech/manifest.csv with expected = unrealizable
and a folder under SYNTECH15, SYNTECH17 or SYNTECH20, from spectra-specs aa9ddb4.

Inputs: ../specs, unedited, with DwyerPatterns.spectra beside them where the
files import it. SYNTECH20/unrealizable/patterns/ does not exist in
spectra-specs; the copy there is SYNTECH20/GROUP9Elevator/patterns/
DwyerPatterns.spectra, md5 f5a463c9020d65d9b8f9468d1d5d1a4c, identical to
SYNTECH17's.

Unreadable: the 3 files of unreadable.txt (all SYNTECH20) fail to parse in the
artifact ("no viable alternative at input '('", GLASS check of 2026-12-08 in
../out) and in import_spectra.py. They are not run, and outcomes.tsv lists
them as unreadable for every tool.

run.sh runs the jobs; summarise.py writes outcomes.tsv when they finish.
