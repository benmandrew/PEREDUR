runner/breach.hpp
=================

Runs ``tools/breach`` on one lowered specification. The tool answers with the realizability verdict and the *play*: the chance that uniformly random inputs reach, within ``k_breach_depth`` rounds and against the best system, a state in which the guarantees can no longer be met and the environment still wins. ``breach_refined_statuses`` (``genetic/breach_tiebreak.hpp``) is the one caller.

``run_breach``
  Answers a query from the memo, or runs the tool. A timeout or a tool failure is memoised as undecided.

``breach_key``
  The memo's key: the formula and the guarantees together, with the atoms renamed within each side.

``BreachStats``
  Execs, memo answers, timeouts, errors, and time, written to ``run.json`` under ``tool_calls.breach`` and ``status_tiebreak.errors``.

.. doxygenfile:: runner/breach.hpp
