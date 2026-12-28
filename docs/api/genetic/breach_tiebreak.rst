genetic/breach_tiebreak.hpp
===========================

The selection rule behind ``fitness.status_tiebreak = "breach"``, for every input language. Candidates that the MRS status scores alike are ordered by the play that ``run_breach`` (``runner/breach.hpp``) measures. See "Breach tie-break" in ``docs/dev/performance.md``.

``breach_refined_statuses``
  The status column that ``nsga2_sort`` ranks on in place of the stored one. Only candidates that share a status strictly between 0 and 1 with another query are measured.

``refined_statuses``
  The arithmetic alone: each play moves its status by less than half the smallest gap between two statuses, so candidates with unequal statuses keep their order.

``BreachTiebreakStats``
  What the rule did over a run, written to ``run.json`` as ``status_tiebreak``.

.. doxygenfile:: breach_tiebreak.hpp
