#include "dnf_count.hpp"

#include <algorithm>
#include <cassert>
#include <cctype>
#include <cmath>
#include <cstddef>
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

}  // namespace

std::optional<Count> count_dnf_label(
    const std::string& label,
    const std::function<Count(const std::string&)>& count_cnf) {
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
    const bool all_minterms = std::all_of(
        dnf->m_cubes.begin(), dnf->m_cubes.end(),
        [n_used](const Cube& cube) { return cube.size() == n_used; });
    if (all_minterms) {
        return std::ldexp(static_cast<Count>(dnf->m_cubes.size()), n_free);
    }
    const Count blocked = count_cnf(negation_dimacs(dnf->m_cubes, renumbered));
    const Count total = std::ldexp(Count{1}, static_cast<int>(n_used));
    assert(blocked <= total);
    return std::ldexp(total - blocked, n_free);
}
