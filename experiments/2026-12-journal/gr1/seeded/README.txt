GR(1) repair tools (GLASS = UF, JVTS-Repair = BFS, AMT13 = ALUR) from the ICSE 2019
artifact on the 21 subjects of PEREDUR's Spectra seeded corpus
(examples/spectra-seeded, prefix ss-, origin/main 7dfd9c6a): realisable SYNTECH17
files with 2 to 4 seeded edits each, every one unrealisable.

Inputs: specs.tar.xz, laid out as seeded/<id>.spectra beside patterns/, each
file's import rewritten to "../patterns/DwyerPatterns.spectra" so that run.sh
runs unedited. The library is SYNTECH17's DwyerPatterns.spectra, md5
f5a463c9020d65d9b8f9468d1d5d1a4c, the same file the 46-file run used.

All 21 parse in the artifact; unreadable.txt is empty.

run.sh and summarise.py are the 46-file run's (../gr1-tools-2026-12), byte for
byte; summarise.py wrote outcomes.tsv when the jobs finished.
