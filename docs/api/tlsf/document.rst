tlsf/document.hpp
=================

``tlsf::parse_document`` is the TLSF front end's entry point for a file. It reads a ``.spectra`` file with ``spectra::read``, drops its valid conjuncts and names each on stderr, and reads anything else as basic TLSF with ``tlsf::parse``. ``tlsf::is_document`` is how the drivers decide that a path belongs to the TLSF front end.

.. doxygenfile:: document.hpp
