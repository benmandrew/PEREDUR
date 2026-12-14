genetic/mutation.hpp
=====================

Mutation operators for genetic search over the space of FRETISH requirements. ``mutate_formula`` rewrites one node of the formula, drawn uniformly over its non-temporal nodes: it renames, negates or guards an atom, strips or guards a negation, or keeps one operand of a connective or rebuilds it, and the formula always changes. ``mutate_timing`` replaces the timing variant or adjusts tick counts. ``mutate_requirement`` rewrites one field, drawn among those the requirement has with the weights in ``Config``. ``mutate_specification`` selects one requirement at random and replaces it with a mutated version.

.. doxygenfile:: genetic/mutation.hpp
