genetic/deadline.hpp
====================

The run deadline of ``[genetic] deadline_mode = "finish"``, under which ``max_wall_s`` bounds the whole run rather than the search alone (see "Termination modes" in ``docs/dev/algorithm.md`` and :doc:`../../configuration`).

``RunDeadline``
  Owns a watcher thread that sets two flags, measured from the start of the run. At the *stop time*, ``max_wall_s - end_reserve_s``, it sets the flag ``run_generations`` installs as the search's ``RunCancelScope`` (``runner/process.hpp``), which kills every exec the search has in flight and discards the generation it was in. At the *end time*, shortly before ``max_wall_s``, the implication filter's pending checks read as not implied and climb steps as refused, without a solver call. Inactive, with no thread and no flag ever set, under any other configuration.

``DeadlineStats``
  What the deadline did, written as the ``deadline`` block of ``run.json``.

.. doxygenfile:: genetic/deadline.hpp
