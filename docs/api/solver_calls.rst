solver_calls.hpp
================

Counts each external solver call against the mechanism that asked for it. A ``SolverCallScope`` tags the calling thread with a ``SolverMechanism``, and every runner that counts a call or a cache hit for a tool also records it in ``SolverCallStats`` under that tag. ``ThreadPool::submit`` carries the tag to the worker, so work fanned out on the global pool counts against the mechanism that queued it.

The run manifest writes the counts as ``solver_calls``. Summed over the mechanisms, each tool's counts equal its ``tool_calls`` row. See "Solver calls by mechanism" in ``docs/dev/performance.md``.

.. doxygenfile:: solver_calls.hpp
