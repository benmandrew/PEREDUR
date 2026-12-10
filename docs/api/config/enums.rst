config/enums.hpp
================

The enum-valued keys of every section, kept apart from the section structs. Many headers name an enum without reading a section (``ImplicationOrder`` in the filters and the ``maximal``, ``compare`` and ``lint-ideals`` tools, ``StatusGrading`` in the fitness code), and here they do not rebuild when a section gains a field. See :doc:`../config`.

.. doxygenfile:: config/enums.hpp
