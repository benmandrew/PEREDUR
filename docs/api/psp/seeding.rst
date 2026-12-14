psp/seeding.hpp
===============

The faults of a PSP seeded corpus. ``seeded_edits`` lists every single-slot edit of a realisable specification that the implication rule does not prove weaker: a step up the pattern, scope or count order, a move to an incomparable pattern or scope, a narrowed formula field, a flipped literal, a swapped signal, or a dropped assumption. ``sample-mutants --psp-seeded`` writes them, alone or composed with ``--edit-sizes``, and ``scripts/seed_corpus.py --lang psp --bases TSV`` keeps the unrealisable ones.

.. doxygenfile:: psp/seeding.hpp
