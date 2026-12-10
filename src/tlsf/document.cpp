#include "tlsf/document.hpp"

#include <chrono>
#include <iostream>
#include <string>
#include <vector>

#include "runner/ltlfilt.hpp"
#include "spectra/reader.hpp"
#include "tlsf/parser.hpp"

namespace tlsf {

namespace {

// As the Python importer allowed each validity query. A query that runs out
// reads as undecided, and the conjunct is kept.
constexpr std::chrono::seconds k_validity_timeout{300};

bool is_spectra(const std::filesystem::path& path) {
    return path.extension() == ".spectra";
}

}  // namespace

bool is_document(const std::filesystem::path& path) {
    return path.extension() == ".tlsf" || is_spectra(path);
}

Specification parse_document(const std::string& text,
                             const std::filesystem::path& path) {
    if (!is_spectra(path)) {
        return parse(text);
    }
    spectra::Reading reading = spectra::read(text, path.stem().string());
    const std::vector<std::string> dropped =
        spectra::drop_valid(reading, [](const Formula& formula) {
            return spot_satisfiable(formula.to_string(), k_validity_timeout);
        });
    for (const std::string& label : dropped) {
        std::cerr << path.string() << ": dropped " << label
                  << ", valid on its own\n";
    }
    return reading.m_spec;
}

}  // namespace tlsf
