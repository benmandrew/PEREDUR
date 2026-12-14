GR(1) repair tools (GLASS = UF, JVTS-Repair = BFS, AMT13 = ALUR) from the ICSE 2019 artifact on the 20 subjects of the assumption-only stratum of PEREDUR's Spectra seeded corpus: realisable SYNTECH17 files with 2 to 4 seeded edits each, every edit on an assumption, every mutant unrealisable. The stratum was seeded, probed and selected at PEREDUR d0af8329. It is not yet tracked in PEREDUR; selected.txt, mutants.csv.gz and the probe-*.csv files here record the selection.

Inputs: specs.tar.xz, laid out as seeded/<id>.spectra beside patterns/, each file's import rewritten to "../patterns/DwyerPatterns.spectra" so that run.sh runs unedited. The library is SYNTECH17's DwyerPatterns.spectra, md5 f5a463c9020d65d9b8f9468d1d5d1a4c, the same file the earlier runs used.

All 20 parse in the artifact; unreadable.txt is empty. run.sh and summarise.py are the 46-file run's (../gr1-tools-2026-12), byte for byte; summarise.py wrote outcomes.tsv when the jobs finished. The jobs of the 4 subjects in reused.txt come from an earlier run on the same files (PROVENANCE.txt).

tables.py writes paper/generated/numbers-gr1-asm-seeded.tex, the tools' counts in the assumption-only rows of tab:gr1-seeded (weakened and sideways, by the mutant's relation to its base). main.tex adds the guarantee stratum's one all-assumption mutant (../gr1-seeded-2026-12) to them.
