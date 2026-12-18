runner/breach.hpp
=================

Runs ``tools/breach`` on one lowered specification. The tool answers with the realizability verdict and the *play*: the chance that uniformly random inputs reach, within ``k_breach_depth`` rounds and against the best system, a state in which the guarantees can no longer be met and the environment still wins. ``breach_refined_statuses`` (``genetic/breach_tiebreak.hpp``) is the one caller.

``run_breach``
  Answers a query from the memo, or runs the tool. A timeout or a tool failure is memoised as undecided.

``BreachConjunct``
  One conjunct of the query with its roles. ``symbolic::breach_conjuncts`` (``src/runner/symbolic.hpp``) makes them from a specification's sides. The automaton of each is kept and shared between queries.

``breach_key``
  The memo's key: the formula and the guarantees together, with the atoms renamed within each side.

``BreachStats``
  Execs, memo answers, conjunct lookups, fallbacks, timeouts, errors, and time, written to ``run.json`` under ``tool_calls.breach`` and ``status_tiebreak``.

.. doxygenfile:: runner/breach.hpp
