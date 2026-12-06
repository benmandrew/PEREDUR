tlsf/seeding.hpp
================

The faults of the TLSF seeded corpus. ``seeded_edits`` lists every single-conjunct edit of a realisable specification: a guarantee-side node strengthened by its polarity, a flipped literal, a swapped signal, a reversed implication, or a dropped assumption. ``sample-mutants --tlsf-seeded`` writes them, alone or composed (``--edits`` or ``--edit-sizes``), and ``scripts/seed_corpus.py --lang tlsf`` keeps the unrealisable ones.

.. doxygenfile:: tlsf/seeding.hpp
