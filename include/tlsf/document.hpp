#pragma once

/// @file document.hpp
/// @brief The TLSF front end's input: a basic-TLSF file or a Spectra file,
///        chosen by extension.

#include <filesystem>
#include <string>

#include "tlsf/specification.hpp"

namespace tlsf {

/// Whether @p path names a file the TLSF front end reads: `.tlsf`, or
/// `.spectra`, which spectra::read lowers to the same sections.
bool is_document(const std::filesystem::path& path);

/// Parses @p text, read from @p path: as Spectra when the extension is
/// `.spectra`, as basic TLSF otherwise. A Spectra conjunct valid on its own is
/// dropped (spectra::drop_valid, asking `ltlfilt`), and each one dropped is
/// named on stderr.
///
/// @throws std::invalid_argument on text the chosen reader rejects.
Specification parse_document(const std::string& text,
                             const std::filesystem::path& path);

}  // namespace tlsf
