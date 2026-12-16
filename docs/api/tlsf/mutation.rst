tlsf/mutation.hpp
=================

The mutation operator for ``tlsf::Specification``. It rewrites exactly one section formula, either at its propositional subtrees, keeping its temporal skeleton, or, under ``p_temporal``, at one uniformly drawn node of any kind, choosing an assumption- or guarantee-side section by a fixed probability and drawing replacement atoms from the inputs (assumption side) or inputs and outputs (guarantee side).

.. doxygenfile:: tlsf/mutation.hpp
