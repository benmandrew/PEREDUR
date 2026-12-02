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
#include <utility>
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

// A cube over the renumbered APs: bit i of m_mask is set when it names AP i,
// and bit i of m_bits then gives that AP's value.
struct MaskCube {
    std::uint64_t m_mask = 0;
    std::uint64_t m_bits = 0;
    bool operator<(const MaskCube& other) const {
        return m_mask != other.m_mask ? m_mask < other.m_mask
                                      : m_bits < other.m_bits;
    }
    bool operator==(const MaskCube& other) const {
        return m_mask == other.m_mask && m_bits == other.m_bits;
    }
};

// Counts the assignments a set of cubes covers by splitting on one AP at a
// time, in index order, memoised on the AP and the cubes left. The memo
// makes this a decision-diagram build: ltl2tgba's wide labels are products
// of conditions on groups of APs, so few distinct cube sets recur. Measured
// on two jarvis-gideon labels, 55,296 cubes over 37 APs take 75 splits and
// 604,800 cubes over 36 APs take 64. The recursion is at most one frame per
// AP, so 64 deep.
class SplitCounter {
   public:
    SplitCounter(std::size_t n_variables, std::size_t work_limit)
        : m_n_variables(n_variables), m_work_limit(work_limit) {}

    // Returns no answer once the cubes visited pass the work limit.
    std::optional<Count> count(std::vector<MaskCube> cubes) {
        normalise(cubes);
        return count_from(0, cubes);
    }

   private:
    std::size_t m_n_variables;
    std::size_t m_work_limit;
    std::size_t m_work = 0;
    std::map<std::pair<std::size_t, std::vector<MaskCube>>, Count> m_memo;

    static void normalise(std::vector<MaskCube>& cubes) {
        std::sort(cubes.begin(), cubes.end());
        cubes.erase(std::unique(cubes.begin(), cubes.end()), cubes.end());
    }

    // NOLINTNEXTLINE(misc-no-recursion): one frame per AP, at most 64.
    std::optional<Count> count_from(std::size_t variable,
                                    const std::vector<MaskCube>& cubes) {
        if (cubes.empty()) {
            return Count{0};
        }
        const int n_left = static_cast<int>(m_n_variables - variable);
        if (std::any_of(cubes.begin(), cubes.end(), [](const MaskCube& cube) {
                return cube.m_mask == 0;
            })) {
            return std::ldexp(Count{1}, n_left);
        }
        m_work += cubes.size();
        if (m_work > m_work_limit) {
            return std::nullopt;
        }
        auto key = std::make_pair(variable, cubes);
        const auto found = m_memo.find(key);
        if (found != m_memo.end()) {
            return found->second;
        }
        const std::uint64_t bit = std::uint64_t{1} << variable;
        std::vector<MaskCube> high;
        std::vector<MaskCube> low;
        for (const MaskCube& cube : cubes) {
            if ((cube.m_mask & bit) == 0) {
                high.push_back(cube);
                low.push_back(cube);
                continue;
            }
            const MaskCube rest{cube.m_mask & ~bit, cube.m_bits & ~bit};
            ((cube.m_bits & bit) != 0 ? high : low).push_back(rest);
        }
        normalise(high);
        normalise(low);
        const std::optional<Count> n_high = count_from(variable + 1, high);
        if (!n_high) {
            return std::nullopt;
        }
        const std::optional<Count> n_low = count_from(variable + 1, low);
        if (!n_low) {
            return std::nullopt;
        }
        const Count total = *n_high + *n_low;
        m_memo.emplace(std::move(key), total);
        return total;
    }
};

// Counts the assignments the cubes cover with a SplitCounter, or gives no
// answer when the APs do not fit a 64-bit mask or the count passes
// @p work_limit.
std::optional<Count> count_by_splitting(const std::vector<Cube>& cubes,
                                        const std::map<int, int>& renumbered,
                                        std::size_t work_limit) {
    if (renumbered.size() > 64) {
        return std::nullopt;
    }
    std::vector<MaskCube> masks;
    masks.reserve(cubes.size());
    for (const Cube& cube : cubes) {
        MaskCube mask;
        for (const int literal : cube) {
            const std::uint64_t bit = std::uint64_t{1} << static_cast<unsigned>(
                                          renumbered.at(std::abs(literal)) - 1);
            mask.m_mask |= bit;
            if (literal > 0) {
                mask.m_bits |= bit;
            }
        }
        masks.push_back(mask);
    }
    return SplitCounter(renumbered.size(), work_limit).count(std::move(masks));
}

}  // namespace

std::optional<Count> count_dnf_label(
    const std::string& label,
    const std::function<Count(const std::string&)>& count_cnf,
    std::size_t work_limit) {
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
    if (const std::optional<Count> n_covered =
            count_by_splitting(dnf->m_cubes, renumbered, work_limit)) {
        return std::ldexp(*n_covered, n_free);
    }
    const Count blocked = count_cnf(negation_dimacs(dnf->m_cubes, renumbered));
    const Count total = std::ldexp(Count{1}, static_cast<int>(n_used));
    assert(blocked <= total);
    return std::ldexp(total - blocked, n_free);
}
