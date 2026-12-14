config.hpp
==========

Runtime algorithm parameters for the genetic repair loop. ``Config`` holds one struct per TOML section, each in its own header under ``include/config/``, and a field is named as its key. All members have default values and can be overridden at runtime via a TOML configuration file (see :doc:`config_io`). Code that reads one section takes that section's struct alone.

.. doxygenfile:: config.hpp
