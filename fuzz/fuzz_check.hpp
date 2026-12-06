// How a fuzz target reports a broken check, and how a run turns one off.
//
// Every check has a key: a short name for the property it tests, fixed at the
// call site, never built from the input. fail() prints the key on a line of
// its own, `fuzz check failed: <key>`, ahead of the report, and aborts.
// scripts/fuzz.py reads that line from the log of a worker that crashed, adds
// the key to the target's PEREDUR_FUZZ_SKIP, and restarts the worker, so an
// unattended run stops on each broken check once and then looks past it.
//
// PEREDUR_FUZZ_SKIP is a comma-separated list of keys. A check in the list
// still runs, but its failure throws Skipped, which run() catches, so the
// input is dropped instead of crashing the process. A check that is cheap to
// leave out tests enabled() first, so the rest of the input is still checked.
#pragma once

#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>

namespace fuzz {

// Thrown by fail() for a key in PEREDUR_FUZZ_SKIP. Not a std::exception, so a
// harness's own handler for library errors does not swallow it.
struct Skipped {};

// Whether PEREDUR_FUZZ_SKIP leaves the check @p key on. Unset skips nothing.
inline bool enabled(std::string_view key) {
    static const std::string k_list = [] {
        const char* env = std::getenv("PEREDUR_FUZZ_SKIP");
        return env == nullptr ? std::string() : "," + std::string(env) + ",";
    }();
    if (k_list.empty()) {
        return true;
    }
    return k_list.find("," + std::string(key) + ",") == std::string::npos;
}

// A key for a check named by free text, such as a claim built from an
// operator's name: every run of characters outside [A-Za-z0-9_:.] becomes one
// `-`, so the key holds no comma and no space.
inline std::string key_from(std::string_view text) {
    std::string key;
    for (const char chr : text) {
        const bool kept = (chr >= 'a' && chr <= 'z') ||
                          (chr >= 'A' && chr <= 'Z') ||
                          (chr >= '0' && chr <= '9') || chr == '_' ||
                          chr == ':' || chr == '.';
        if (kept) {
            key += chr;
        } else if (!key.empty() && key.back() != '-') {
            key += '-';
        }
    }
    while (!key.empty() && key.back() == '-') {
        key.pop_back();
    }
    return key;
}

// Reports that the check @p key failed, with @p report below the key line,
// and aborts; throws Skipped instead when the run has turned the check off.
[[noreturn]] inline void fail(std::string_view key, const std::string& report) {
    if (!enabled(key)) {
        throw Skipped{};
    }
    std::cerr << "fuzz check failed: " << key << "\n" << report;
    if (!report.empty() && report.back() != '\n') {
        std::cerr << "\n";
    }
    std::abort();
}

// Runs one input through @p body, dropping it if a skipped check failed.
template <typename Body>
int run(Body&& body) {
    try {
        body();
    } catch (const Skipped&) {
        return 0;
    }
    return 0;
}

}  // namespace fuzz
