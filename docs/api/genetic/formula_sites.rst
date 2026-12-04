genetic/formula_sites.hpp
=========================

The finer formula steps of the output climb under ``[filters] climb_formula_sites``. ``formula_site_candidates`` walks a formula field beside the original's and builds replacements that move the field part of the way towards the original: a differing subformula reverted, an added operand dropped, a subformula combined with the original's, or one of the original's operands joined to it. An implication oracle proves each candidate strictly between the field and the whole-field step. FRETISH and PSP pass the propositional ``formula_implies``, and TLSF passes an LTL check through the satisfiability checker.

.. doxygenfile:: genetic/formula_sites.hpp
