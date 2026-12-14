spectra/reader.hpp
==================

``spectra::read`` reads a Spectra specification into a ``tlsf::Specification`` with ``Mealy,Strict`` semantics, the TLSF reading of GR(1). Each ``env`` variable becomes inputs and every other variable outputs, bit-blasted with a log encoding; each constraint goes into the TLSF section its side and kind give it; ``PREV`` and the past operators read fresh input atoms. Every conjunct the reader adds to define its encoding is locked, so no repair operator edits it.

``spectra::drop_valid`` removes the conjuncts that are valid on their own, which the vacuity filter would otherwise hold against every candidate. ``docs/dev/spectra.md`` gives the mapping and the reasons for it.

.. doxygenfile:: reader.hpp
