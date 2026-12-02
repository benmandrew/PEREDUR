#include "dnf_count.hpp"

#include <algorithm>
#include <cassert>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

// A cube as signed literals, +(i + 1) for AP i and -(i + 1) for its negation,
// ordered by AP.
using Cube = std::vector<int>;

struct DnfLabel {
    std::vector<Cube> m_cubes;      // Satisfiable cubes, distinct.
    std::size_t m_n_mentioned = 0;  // APs anywhere in the label.
};

bool is_blank(char character) { return character == ' ' || character == '\t'; }

// Parses one literal, `N` or `!N` with blanks around either, from
// [begin, end). Returns the signed literal, or 0 when it is not one.
int parse_literal(const std::string& label, std::size_t begin,
                  std::size_t end) {
    while (begin < end && is_blank(label[begin])) {
        ++begin;
    }
    while (end > begin && is_blank(label[end - 1])) {
        --end;
    }
    int sign = 1;
    if (begin < end && label[begin] == '!') {
        sign = -1;
        ++begin;
    }
    if (begin == end) {
        return 0;
    }
    std::size_t index = 0;
    for (std::size_t pos = begin; pos < end; ++pos) {
        if (std::isdigit(static_cast<unsigned char>(label[pos])) == 0) {
            return 0;
        }
        index = (index * 10) + static_cast<std::size_t>(label[pos] - '0');
        if (index > 1'000'000) {
            return 0;
        }
    }
    return sign * static_cast<int>(index + 1);
}

// Parses one cube from [begin, end) into @p literals. Returns false when the
// text is not a conjunction of literals.
bool parse_cube(const std::string& label, std::size_t begin, std::size_t end,
                std::vector<int>& literals) {
    literals.clear();
    std::size_t start = begin;
    for (std::size_t pos = begin; pos <= end; ++pos) {
        if (pos == end || label[pos] == '&') {
            const int literal = parse_literal(label, start, pos);
            if (literal == 0) {
                return false;
            }
            literals.push_back(literal);
            start = pos + 1;
        }
    }
    return true;
}

// Orders and deduplicates a cube's literals. Returns false when it holds a
// literal and its negation, so that no assignment satisfies it.
bool normalise_cube(Cube& cube) {
    std::sort(cube.begin(), cube.end(), [](int lhs, int rhs) {
        return std::abs(lhs) != std::abs(rhs) ? std::abs(lhs) < std::abs(rhs)
                                              : lhs < rhs;
    });
    cube.erase(std::unique(cube.begin(), cube.end()), cube.end());
    for (std::size_t i = 1; i < cube.size(); ++i) {
        if (std::abs(cube[i]) == std::abs(cube[i - 1])) {
            return false;
        }
    }
    return true;
}

std::optional<DnfLabel> parse_dnf_label(const std::string& label) {
    DnfLabel dnf;
    std::set<int> mentioned;
    std::size_t start = 0;
    Cube cube;
    for (std::size_t pos = 0; pos <= label.size(); ++pos) {
        if (pos != label.size() && label[pos] != '|') {
            continue;
        }
        if (!parse_cube(label, start, pos, cube)) {
            return std::nullopt;
        }
        for (const int literal : cube) {
            mentioned.insert(std::abs(literal));
        }
        if (normalise_cube(cube)) {
            dnf.m_cubes.push_back(cube);
        }
        start = pos + 1;
    }
    std::sort(dnf.m_cubes.begin(), dnf.m_cubes.end());
    dnf.m_cubes.erase(std::unique(dnf.m_cubes.begin(), dnf.m_cubes.end()),
                      dnf.m_cubes.end());
    dnf.m_n_mentioned = mentioned.size();
    return dnf;
}

// The DIMACS text of the label's negation over its used APs, renumbered from
// 1: one clause per cube, each literal negated.
std::string negation_dimacs(const std::vector<Cube>& cubes,
                            const std::map<int, int>& renumbered) {
    std::ostringstream stream;
    stream << "p cnf " << renumbered.size() << ' ' << cubes.size() << '\n';
    for (const Cube& cube : cubes) {
        for (const int literal : cube) {
            const int variable = renumbered.at(std::abs(literal));
            stream << (literal > 0 ? -variable : variable) << ' ';
        }
        stream << "0\n";
    }
    return stream.str();
}

// Counts the assignments the cubes cover by listing each one as a bit mask
// over the renumbered APs, or gives no answer when the list would pass
// @p expansion_limit or the APs do not fit a 64-bit mask. A cube of k
// literals over n APs covers 2^(n - k) assignments.
std::optional<std::size_t> count_by_expansion(
    const std::vector<Cube>& cubes, const std::map<int, int>& renumbered,
    std::size_t expansion_limit) {
    const std::size_t n_used = renumbered.size();
    if (n_used > 63) {
        return std::nullopt;
    }
    std::size_t n_covered = 0;
    for (const Cube& cube : cubes) {
        const std::size_t width = n_used - cube.size();
        if (width >= 63 || (std::size_t{1} << width) > expansion_limit ||
            n_covered + (std::size_t{1} << width) > expansion_limit) {
            return std::nullopt;
        }
        n_covered += std::size_t{1} << width;
    }
    std::vector<std::uint64_t> assignments;
    assignments.reserve(n_covered);
    for (const Cube& cube : cubes) {
        std::uint64_t fixed_mask = 0;
        std::uint64_t fixed_bits = 0;
        for (const int literal : cube) {
            const std::uint64_t bit = std::uint64_t{1} << static_cast<unsigned>(
                                          renumbered.at(std::abs(literal)) - 1);
            fixed_mask |= bit;
            if (literal > 0) {
                fixed_bits |= bit;
            }
        }
        const std::uint64_t free_mask =
            ~fixed_mask & ((std::uint64_t{1} << n_used) - 1);
        // Steps through every subset of free_mask, the empty one last.
        std::uint64_t subset = free_mask;
        while (true) {
            assignments.push_back(fixed_bits | subset);
            if (subset == 0) {
                break;
            }
            subset = (subset - 1) & free_mask;
        }
    }
    std::sort(assignments.begin(), assignments.end());
    return static_cast<std::size_t>(
        std::unique(assignments.begin(), assignments.end()) -
        assignments.begin());
}

}  // namespace

std::optional<Count> count_dnf_label(
    const std::string& label,
    const std::function<Count(const std::string&)>& count_cnf,
    std::size_t expansion_limit) {
    const std::optional<DnfLabel> dnf = parse_dnf_label(label);
    if (!dnf) {
        return std::nullopt;
    }
    if (dnf->m_cubes.empty()) {
        return 0;
    }
    std::map<int, int> renumbered;
    for (const Cube& cube : dnf->m_cubes) {
        for (const int literal : cube) {
            renumbered.emplace(std::abs(literal), 0);
        }
    }
    int next = 1;
    for (auto& [ap_literal, variable] : renumbered) {
        variable = next++;
    }
    const std::size_t n_used = renumbered.size();
    // An AP that only a contradictory cube names is free.
    assert(n_used <= dnf->m_n_mentioned);
    const auto n_free = static_cast<int>(dnf->m_n_mentioned - n_used);
    if (const std::optional<std::size_t> n_covered =
            count_by_expansion(dnf->m_cubes, renumbered, expansion_limit)) {
        return std::ldexp(static_cast<Count>(*n_covered), n_free);
    }
    const Count blocked = count_cnf(negation_dimacs(dnf->m_cubes, renumbered));
    const Count total = std::ldexp(Count{1}, static_cast<int>(n_used));
    assert(blocked <= total);
    return std::ldexp(total - blocked, n_free);
}
