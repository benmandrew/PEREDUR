spectra/seeding.hpp
===================

The faults of the SYNTECH seeded corpus. ``seeded_edits`` lists every single-constraint edit of a realisable Spectra file: a ``gar`` strengthened by its polarity or moved sideways, or an ``asm`` dropped. The classes and polarity rules mirror ``tlsf::seeded_edits``, without those that change a temporal operator, plus ``change-value``, ``drop-next`` and ``justice-to-safety``. ``apply_seeded_edit`` splices the edited body into the source, so the mutant stays a GR(1) Spectra file with its comments and imports. ``sample-mutants --spectra-seeded`` composes them, and ``scripts/seed_corpus.py --lang spectra`` keeps the unrealisable ones. "Seeded faults" in ``docs/dev/spectra.md`` gives the details.

.. doxygenfile:: spectra/seeding.hpp
