# Third-party notices

PEREDUR's own source code is under the MIT licence in [`LICENCE`](LICENCE). The binaries that a build produces, and the container image built from them, also contain code from the projects below. The full text of every licence named here is in [`licences/`](licences/), which `cmake --install` copies to `share/doc/peredur/` beside this file.

## The binaries are covered by the GPL

Spot is under the GNU General Public License, version 3 or later (GPLv3). The `peredur_spot_rules` library links Spot's `libspot.a` statically into every PEREDUR binary: `peredur`, `realize`, `compare`, `ltl`, `mucs`, `maximal`, and `lint-ideals`. The `spot-forkserver` and `symgame` helpers link it too. Each of these binaries is therefore a combined work with Spot, and you may copy and distribute it only under the terms of GPLv3 ([`licences/GPL-3.0.txt`](licences/GPL-3.0.txt)). MIT is compatible with GPLv3, so the PEREDUR source files stay under MIT when you take them on their own.

The Spot tools that PEREDUR runs as separate processes (`ltlsynt`, `ltl2tgba`, `ltlf2dfa`, `ltlfilt`, and `autfilt`) are Spot's own programs, also under GPLv3.

The *corresponding source* that GPLv3 requires for a binary is:

- PEREDUR at the commit the binary was built from, at <https://github.com/benmandrew/PEREDUR>. `peredur --version` prints that commit.
- Spot 2.16.3, the release tarball at <https://www.lre.epita.fr/dload/spot/spot-2.16.3.tar.gz>, SHA-256 `c17eb7f3d7634c8b4e1587ab37303a118805bbf5740bdd28e90589db3c7d2034`. `cmake/spot.cmake` pins this hash and builds that tarball without changing its sources. For `spot-forkserver`, `cmake/spot_forkserver_objects.cmake` then renames symbols in the compiled tool objects with `objcopy`; those scripts are part of the PEREDUR source.
- The other dependencies below, at the versions and addresses given, which `cmake/dependencies.cmake`, `cmake/ganak.cmake`, and `cmake/black.cmake` pin.

## Components

| Component | Licence | Where it is | Notice |
|---|---|---|---|
| [Spot](https://spot.lre.epita.fr/) 2.16.3 | GPL-3.0-or-later | linked into every binary; tools in `libexec/peredur/spot/` | [`GPL-3.0.txt`](licences/GPL-3.0.txt) |
| BuDDy (in Spot, as `libbddx`) | BuDDy licence (permissive) | with Spot | [`buddy.txt`](licences/buddy.txt) |
| PicoSAT (in Spot) | MIT | with Spot | [`picosat.txt`](licences/picosat.txt) |
| UTF8-CPP (in Spot) | BSL-1.0 | with Spot | [`utfcpp.txt`](licences/utfcpp.txt) |
| [cpptrace](https://github.com/jeremy-rifkin/cpptrace) 0.7.5 | MIT | linked into every binary | [`cpptrace.txt`](licences/cpptrace.txt) |
| [libdwarf](https://github.com/davea42/libdwarf-code) (fetched by cpptrace) | LGPL-2.1 | linked statically into every binary | [`libdwarf.txt`](licences/libdwarf.txt), [`LGPL-2.1.txt`](licences/LGPL-2.1.txt) |
| [zstd](https://github.com/facebook/zstd) 1.5.6 | BSD-3-Clause (dual with GPL-2.0; taken as BSD) | linked into every binary | [`zstd.txt`](licences/zstd.txt) |
| [nlohmann/json](https://github.com/nlohmann/json) 3.11.3 | MIT | compiled into every binary | [`nlohmann-json.txt`](licences/nlohmann-json.txt) |
| [toml++](https://github.com/marzer/tomlplusplus) 3.4.0 | MIT | compiled into every binary | [`tomlplusplus.txt`](licences/tomlplusplus.txt) |
| [Ganak](https://github.com/meelgroup/ganak) 2.5.3, with CryptoMiniSat, Arjun, ApproxMC, SBVA, CaDiCaL, and CadiBack | MIT; FlowCutter BSD-2-Clause | `libexec/peredur/ganak` | [`ganak.txt`](licences/ganak.txt) |
| [GMP](https://gmplib.org/), [MPFR](https://www.mpfr.org/), and [FLINT](https://flintlib.org/) (in the Ganak release binary) | LGPL-3.0-or-later | linked statically into `ganak` | [`LGPL-3.0.txt`](licences/LGPL-3.0.txt), [`GPL-3.0.txt`](licences/GPL-3.0.txt) |
| [black-sat](https://github.com/black-sat/black) 25.09.0 | MIT | `libexec/peredur/black/` | [`black-sat.txt`](licences/black-sat.txt) |
| [FRET](https://github.com/NASA-SW-VnV/fret) formaliser, from the fork in [`vendor/README.md`](vendor/README.md) | Apache-2.0 | `share/peredur/fretCLI.main.js` | [`fret.txt`](licences/fret.txt), [`Apache-2.0.txt`](licences/Apache-2.0.txt) |
| SYNTECH specifications | BSD-3-Clause | `share/peredur/examples/spectra-syntech/` | [`LICENSE`](examples/spectra-syntech/LICENSE) there |

The libraries linked under the GNU Lesser General Public License (LGPL) are linked statically. The LGPL lets you relink such a binary against a modified copy of the library. For PEREDUR's binaries, build them from the source above against your copy of libdwarf. For `ganak`, rebuild Ganak from its MIT-licensed source against your copies of GMP, MPFR, and FLINT.

The container image also carries packages from its Ubuntu base image, such as `libz3-4`, `libfmt9`, and `libunwind8`. Their licences are in `/usr/share/doc/<package>/copyright` inside the image.
