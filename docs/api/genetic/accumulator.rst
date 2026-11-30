genetic/accumulator.hpp
=======================

Every repair the search passes the output gate with, in any generation, kept for statistics and as the archive the novelty objective reads. Since 2026-11-30 the accumulated repairs do not reach the output: a run writes the maximal gate-passing members of its final population alone (see "Run output" in ``docs/dev/algorithm.md``).

Every run accumulates; see :doc:`../../configuration`.

``RepairAccumulator``
  Collects gate-passing specifications across generations, deduplicated and uncapped, in the order they were first seen. It only ever reads, and never draws from the ``RandomSource``, so it leaves the seed stream as it found it.

``AccumulatedRepairWriter``
  Writes each newly accumulated specification into ``<output-dir>/accumulated/`` the moment it is accumulated, one file per specification, closed on the spot so a killed run keeps what it had already found. It writes the document the accumulator renders through the path's own serialiser — ``to_json`` or ``tlsf::write`` — so an accumulated file is a specification document with its tombstoned guarantees omitted, and the writer itself never sees a specification. These are raw gate-passing candidates; ``repair_N.json`` / ``repair_N.tlsf`` remain the run's only filtered output.

``AccumulatorStats``
  Process-wide count of the accumulated repairs the final population's gated collection did not hold, reported under ``--diagnostics`` and as ``n_accumulated_repairs`` in ``run.json``. A statistic: none of them is written as a repair.

.. doxygenfile:: accumulator.hpp
