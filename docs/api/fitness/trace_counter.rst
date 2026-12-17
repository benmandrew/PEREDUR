fitness/trace_counter.hpp
=========================

The two engines that count a formula's length-k traces for semantic similarity, and the ``runtime.trace_counter`` policy that chooses between them. ``count_traces_dfa`` walks ltlf2dfa's automaton (``fitness/model_counter.hpp``). ``count_traces_unrolled`` unrolls the formula over the k positions into a CNF (``unroll_ltlf``) and counts its models projected on the atom variables with ganak. ``count_traces_by_policy`` runs one engine, races the two, or picks one from the formula's shape (``formula_shape``, ``choose_trace_counter``). See "Trace counter" in ``docs/dev/performance.md``.

.. doxygenfile:: trace_counter.hpp
