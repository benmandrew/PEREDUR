psp/mutation.hpp
================

The PSP operators. ``mutate_requirement`` rewrites one field, drawn with the ``[psp]`` weights: it moves the pattern, the scope or the count along its order, or rewrites one of P, S, Q, R, T and Z by polarity. ``mutate_specification`` is an instance of the template that FRETISH's whole-specification mutation also instantiates, so the structural actions, two-way mutation and blame narrowing are shared. ``crossover_specifications`` crosses one slot pair per side, every field of it, as the FRETISH crossover does.

.. doxygenfile:: psp/mutation.hpp
