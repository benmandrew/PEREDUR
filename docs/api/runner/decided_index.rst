runner/decided_index.hpp
========================

The index ``RealizabilityChecker`` reads its decided queries through, one per scope, for the subsumption table, the rule pass and ``proved_unrealizable``. Each conjunct id keeps a bit row per side over the entries, so a query rules entries out 64 at a time instead of testing them one by one. The entries it returns are the ones the passes' own tests can accept, in the order they were added, so each pass finds the same first match it did reading every entry. "Cache keys" in ``docs/dev/performance.md`` gives the measured effect.

.. doxygenfile:: decided_index.hpp
