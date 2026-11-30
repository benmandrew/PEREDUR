genetic/accumulator.hpp
=======================

Repairs found part-way through the search, kept so that a run's output is not restricted to whatever its final population happens to hold. A run's output is the maximal elements of the accumulated repairs and the final population's gated members together, so a candidate that passed the output gate in generation 3 and was not selected into generation 4 can still be written (see "Run output" in ``docs/dev/algorithm.md``). The accumulated set is also the archive the novelty objective reads. Repair quality is judged existentially over the emitted set, so keeping such a candidate can only add to it.

Every run accumulates; see :doc:`../../configuration`.

``RepairAccumulator``
  Collects gate-passing specifications across generations, deduplicated and uncapped, in the order they were first seen. It only ever reads, and never draws from the ``RandomSource``, so it leaves the seed stream as it found it.

``AccumulatedRepairWriter``
  Writes each newly accumulated specification into ``<output-dir>/accumulated/`` the moment it is accumulated, one file per specification, closed on the spot so a killed run keeps what it had already found. It writes the document the accumulator renders through the path's own serialiser — ``to_json`` or ``tlsf::write`` — so an accumulated file is a specification document with its tombstoned guarantees omitted, and the writer itself never sees a specification. These are raw gate-passing candidates; ``repair_N.json`` / ``repair_N.tlsf`` remain the run's only filtered output.

``AccumulatorStats``
  Process-wide count of the distinct accumulated repairs the final population's gated collection did not hold, reported under ``--diagnostics`` and as ``n_accumulated_repairs`` in ``run.json``. They are candidates for the output, which keeps those that are maximal.

.. doxygenfile:: accumulator.hpp
