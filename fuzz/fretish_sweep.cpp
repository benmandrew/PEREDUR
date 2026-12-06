// Exhaustive companion to ltl_equivalence_fuzzer. Both lowerings put the
// condition, response, stop and mode into a template chosen by the
// requirement's structure, so the space that matters is finite: every scope
// kind and mode shape, every timing up to k_max_ticks, both condition types,
// and each field's top-level shape (a constant, an atom, a negation, each
// binary connective), with atoms shared between fields. The lowering reads
// content in two places, a condition that is exactly `true` and the rising
// edge's `!` before the condition, and the shapes cover both. This checks
// every case of that product once against FRET, with the fuzzer's check, and
// ends. The fuzzer is then left the content this does not enumerate.
//
// Usage: fretish_sweep [<shard> <shards>]   (default: 0 1, every case)
// Case i is checked by shard i % shards, so shards split the work evenly.

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include "fretish_check.hpp"
#include "requirement.hpp"

namespace {

constexpr std::size_t k_max_ticks = 8;

// "m" is a mode no field mentions, "p" one the condition reads, and the
// formula modes (#271) share atoms with the fields.
const std::vector<std::string> k_modes = {"m", "p", "p & q", "!r", "q | m"};
const std::vector<std::string> k_conditions = {
    "true", "false", "p", "!p", "p & q", "p | q", "p -> q", "p <-> q"};
const std::vector<std::string> k_responses = {
    "true", "false", "q", "!q", "q & r", "q | r", "q -> r", "q <-> p"};
const std::vector<std::string> k_stops = {"true", "false", "r", "!q", "p & r"};
const std::vector<ScopeKind> k_scoped = {
    ScopeKind::In,       ScopeKind::NotIn,  ScopeKind::Before,
    ScopeKind::After,    ScopeKind::OnlyIn, ScopeKind::OnlyBefore,
    ScopeKind::OnlyAfter};

std::vector<Scope> scopes() {
    std::vector<Scope> out = {Scope{}};
    for (const ScopeKind kind : k_scoped) {
        for (const std::string& mode : k_modes) {
            out.push_back(Scope{kind, canonical_mode(mode)});
        }
    }
    return out;
}

std::vector<Timing> timings() {
    std::vector<Timing> out = {timing::immediately(), timing::next_timepoint(),
                               timing::eventually(), timing::always()};
    for (std::size_t ticks = 0; ticks <= k_max_ticks; ++ticks) {
        out.push_back(timing::within_ticks(ticks));
        out.push_back(timing::for_ticks(ticks));
        out.push_back(timing::after_ticks(ticks));
    }
    for (const std::string& stop : k_stops) {
        out.push_back(timing::until(Formula(stop)));
        out.push_back(timing::before(Formula(stop)));
    }
    return out;
}

std::size_t parse_count(const char* text) {
    char* end = nullptr;
    const std::uint64_t value = std::strtoull(text, &end, 10);
    if (end == text || *end != '\0') {
        std::cerr << "fretish_sweep: not a count: " << text << "\n";
        std::exit(2);
    }
    return value;
}

// Checks the cases of shard `shard` of `shards`, and returns how many; `total`
// is set to the number of cases in every shard.
std::size_t sweep(std::size_t shard, std::size_t shards, std::size_t& total) {
    const std::vector<Scope> all_scopes = scopes();
    const std::vector<Timing> all_timings = timings();
    std::size_t index = 0;
    std::size_t checked = 0;
    for (const Scope& scope : all_scopes) {
        for (const Timing& tim : all_timings) {
            for (const ConditionType type :
                 {ConditionType::Continual, ConditionType::Trigger}) {
                for (const std::string& condition : k_conditions) {
                    for (const std::string& response : k_responses) {
                        if (index++ % shards != shard) {
                            continue;
                        }
                        fretish_check::check(Requirement(
                            Formula(condition), Formula(response), tim, type,
                            /*weakenable=*/true, /*removed=*/false, scope));
                        ++checked;
                    }
                }
            }
        }
    }
    total = index;
    return checked;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 1 && argc != 3) {
        std::cerr << "usage: fretish_sweep [<shard> <shards>]\n";
        return 2;
    }
    const std::size_t shard = argc == 3 ? parse_count(argv[1]) : 0;
    const std::size_t shards = argc == 3 ? parse_count(argv[2]) : 1;
    if (shards == 0 || shard >= shards) {
        std::cerr << "fretish_sweep: need 0 <= shard < shards\n";
        return 2;
    }
    std::size_t total = 0;
    const std::size_t checked = sweep(shard, shards, total);
    std::cout << "fretish_sweep: shard " << shard << "/" << shards
              << " checked " << checked << " of " << total
              << " cases, all equivalent\n";
    return 0;
}
