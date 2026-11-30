#pragma once

// The game behind the symgame tool, as a library: main.cpp is the tool, and
// fuzz/symgame_fuzzer.cpp drives it in-process against Spot's own synthesis.
// The query format is described at the top of symgame.cpp.

#include <cstdint>
#include <istream>
#include <stdexcept>
#include <string>

namespace symgame {

enum class Verdict : std::uint8_t { Realizable, Unrealizable, Unsupported };

struct Answer {
    Verdict m_verdict = Verdict::Unsupported;
    /// The 0-based conjunct the game cannot take, or -1 when no one conjunct
    /// is to blame. Meaningful only for Verdict::Unsupported.
    int m_index = -1;
    std::string m_reason;
};

struct Options {
    /// Spot's realizability simplifier first, as ltlsynt runs it.
    bool m_simplify = true;
    /// Sizes and timings on stderr.
    bool m_verbose = false;
};

class MalformedQuery : public std::runtime_error {
   public:
    using std::runtime_error::runtime_error;
};

/// Decides the query read from @p query_text. Throws MalformedQuery on a query
/// that does not parse. Every BDD variable it registers is released before it
/// returns, so it can be called again in the same process.
Answer decide(std::istream& query_text, const Options& options);

}  // namespace symgame
