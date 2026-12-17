#include "fitness/transfer_matrix.hpp"

#include <algorithm>
#include <cassert>
#include <cctype>
#include <cstddef>
#include <iomanip>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "dnf_count.hpp"
#include "exhaustive_count.hpp"
#include "profile.hpp"
#include "prop_formula.hpp"
#include "requirement.hpp"
#include "runner/ganak.hpp"
#include "runner/process.hpp"
#include "runner/spot.hpp"

namespace {

// Collects all atom names from a propositional formula tree.
std::set<std::string> collect_formula_atoms(const Formula& formula) {
    std::set<std::string> atoms;
    formula.visit_post_order(
        [&atoms](Formula::Kind, const std::string* atom_name) {
            if (atom_name != nullptr && *atom_name != "true" &&
                *atom_name != "false") {
                atoms.insert(*atom_name);
            }
        });
    return atoms;
}

}  // namespace

std::size_t count_joint_atoms(const Requirement& req1,
                              const Requirement& req2) {
    std::set<std::string> atoms = collect_formula_atoms(req1.m_condition);
    auto ins = [&](const Formula& sub_formula) {
        const auto sub_atoms = collect_formula_atoms(sub_formula);
        atoms.insert(sub_atoms.begin(), sub_atoms.end());
    };
    ins(req1.m_response);
    ins(req2.m_condition);
    ins(req2.m_response);
    // A stop condition's atoms reach the lowered formula from the timing, the
    // same way a mode's do from the scope below.
    for (const Requirement* req : {&req1, &req2}) {
        if (const Formula* stop = timing_stop(req->m_timing)) {
            ins(*stop);
        }
    }
    // A scope's mode is an atom of the lowered formula but sits in no Formula
    // field, so it has to be added by hand. Leaving it out is not a rounding
    // error in the count: the mode still reaches the automaton's atomic
    // propositions, so n_mentioned in count_guard_models exceeds n_total_atoms
    // and its unsigned subtraction wraps.
    // A formula mode adds each of its atoms, which is what reaches the
    // automaton, rather than its spelling.
    const auto add_mode = [&atoms](const Requirement& req) {
        for (const std::string& atom : scope_mode_atoms(req.m_scope)) {
            atoms.insert(atom);
        }
    };
    add_mode(req1);
    add_mode(req2);
    // A fixed requirement's atoms are all in its formula.
    for (const Requirement* req : {&req1, &req2}) {
        if (req->m_fixed) {
            ins(*req->m_fixed);
        }
    }
    return atoms.size();
}

namespace {

// Converts a HOA guard label (AP indices) to a propositional formula string
// using the AP names. Digits become AP name references; operators pass through.
std::string hoa_label_to_formula(const std::string& label,
                                 const std::vector<std::string>& aps) {
    if (label == "t") {
        return "true";
    }
    if (label == "f") {
        return "false";
    }
    std::string result;
    std::size_t pos = 0;
    while (pos < label.size()) {
        const char current_char = label[pos];
        if (current_char == ' ' || current_char == '\t') {
            ++pos;
            continue;
        }
        if (current_char == '!' || current_char == '&' || current_char == '|' ||
            current_char == '(' || current_char == ')') {
            result += current_char;
            ++pos;
            continue;
        }
        if (std::isdigit(static_cast<unsigned char>(current_char)) != 0) {
            std::size_t end_pos = pos;
            while (end_pos < label.size() &&
                   (std::isdigit(static_cast<unsigned char>(label[end_pos])) !=
                    0)) {
                ++end_pos;
            }
            const std::size_t idx =
                std::stoul(label.substr(pos, end_pos - pos));
            result += '(' + aps[idx] + ')';
            pos = end_pos;
            continue;
        }
        ++pos;
    }
    return result;
}

// Returns base * 2^exponent, asserting the multiplication does not overflow.
Count mul_pow2(Count base, std::size_t exponent) {
    Count acc = base;
    for (std::size_t i = 0; i < exponent; ++i) {
        Count product = 0;
        [[maybe_unused]] const bool overflow =
            count_mul_overflow(acc, 2, product);
        assert(!overflow);
        acc = product;
    }
    return acc;
}

// Counts how many distinct AP indices (< n_aps) appear in a HOA guard label,
// e.g. "!0&1" mentions indices 0 and 1.
std::size_t count_mentioned_aps(const std::string& label, std::size_t n_aps) {
    std::vector<bool> mentioned(n_aps, false);
    for (std::size_t scan = 0; scan < label.size();) {
        if (std::isdigit(static_cast<unsigned char>(label[scan])) == 0) {
            ++scan;
            continue;
        }
        std::size_t end_pos = scan;
        while (
            end_pos < label.size() &&
            (std::isdigit(static_cast<unsigned char>(label[end_pos])) != 0)) {
            ++end_pos;
        }
        const std::size_t idx = std::stoul(label.substr(scan, end_pos - scan));
        if (idx < n_aps) {
            mentioned[idx] = true;
        }
        scan = end_pos;
    }
    return static_cast<std::size_t>(
        std::count(mentioned.begin(), mentioned.end(), true));
}

// Counts models of a HOA guard over n_total_atoms variables. SPOT may
// produce automata with fewer APs than the requirement has atoms (e.g., when
// the formula simplifies to a tautology). Ganak only counts over variables
// that appear in the formula, so we multiply by 2 for each free variable.
Count count_guard_models(const std::string& label,
                         const std::vector<std::string>& aps,
                         std::size_t n_total_atoms) {
    PEREDUR_PROFILE_SCOPE("count/guard_models");
    if (label == "f") {
        return 0;
    }
    if (label == "t") {
        return mul_pow2(1, n_total_atoms);
    }

    // Ganak counts over the mentioned vars in the formula; we multiply by
    // 2^(n_total_atoms - n_mentioned) for all remaining free variables.
    const std::size_t n_mentioned = count_mentioned_aps(label, aps.size());
    // n_total_atoms must cover every atom the formula mentions, or this
    // subtraction wraps and mul_pow2 loops on a 64-bit exponent. That is how a
    // Requirement field carrying an atom outside m_condition/m_response shows
    // up -- a scope's mode was the first -- so it is asserted rather than
    // clamped: a silently wrong free count is a silently wrong trace count.
    assert(n_mentioned <= n_total_atoms);
    const std::size_t free_count = n_total_atoms - n_mentioned;
    const std::string guard = hoa_label_to_formula(label, aps);
    // Enumerated in process wherever the guard is narrow enough, which every
    // guard measured is: over the 2,932 distinct guards nine specifications
    // produce, the widest mentions 12 atoms. A guard is a propositional
    // formula over a handful of variables and the model counter is a
    // subprocess costing 11 to 71ms a call, so the truth table is the cheaper
    // answer by orders of magnitude.
    //
    // This multiplication is over the atoms the *label* mentions, so whatever
    // counts the guard must count over that same set. Each path does:
    // count_models_exhaustively counts over the atoms it parses out of the
    // guard, count_dnf_label over the AP indices the label names, and
    // run_ganak_on_formula hands ganak the canonical form, which reorders and
    // deduplicates operands without deleting an atom. Putting
    // `ltlfilt --simplify` in front of either would break it -- that pass
    // eliminates a variable wherever one term subsumes another -- and the
    // resulting undercount by 2^(dropped) would be silent.
    //
    // A label wider than the enumeration accepts skips it without parsing:
    // count_models_exhaustively would decline it only after walking the whole
    // formula, and such a guard can be very large.
    if (n_mentioned <= k_exhaustive_count_max_atoms) {
        if (const std::optional<Count> exact =
                count_models_exhaustively(guard)) {
            return mul_pow2(*exact, free_count);
        }
    }
    // A wider label written as a disjunction of cubes is counted without a
    // Tseitin encoding, which for a label listing 10^5 minterms is a CNF of
    // millions of variables. See count_dnf_label.
    if (const std::optional<Count> dnf_count =
            count_dnf_label(label, [](const std::string& dimacs) {
                return run_ganak_on_dimacs_text(dimacs);
            })) {
        return mul_pow2(*dnf_count, free_count);
    }
    const Count count = run_ganak_on_formula(guard);
    return mul_pow2(count, free_count);
}

struct HoaTransition {
    std::string m_guard_label;  // Boolean formula over AP indices, e.g. "!0&1"
    std::size_t m_destination = 0;  // destination state index in the HOA
    bool m_marked = false;          // carries acceptance set 0
};

// Parsed representation of a HOA v1 automaton as ltlf2dfa -H prints it: a
// deterministic finite automaton whose acceptance set 0 marks the accepting
// transitions (Acceptance: 1 Inf(0), read as acceptance on finite words). The
// substituted universal automaton (Acceptance: 0 t) accepts on every
// transition. A mark on a state marks every transition leaving it, so a
// state-based print counts the same.
struct HoaAutomaton {
    std::size_t m_n_states = 0;
    std::size_t m_initial_state = 0;
    std::vector<std::string> m_aps;     // AP names in index order
    bool m_accept_all = false;          // Acceptance: 0 t
    bool m_deterministic = false;       // the `deterministic` property
    std::vector<bool> m_marked_states;  // indexed by HOA state ID
    std::vector<std::vector<HoaTransition>>
        m_transitions;  // indexed by source state ID
};

// Whether a HOA brace expression like "{0}" or "{0 1}" names set 0.
bool marks_set_zero(const std::string& line, std::size_t brace_open) {
    const std::size_t brace_close = line.find('}', brace_open);
    assert(brace_close != std::string::npos);
    std::istringstream marks(
        line.substr(brace_open + 1, brace_close - brace_open - 1));
    std::size_t mark = 0;
    while (marks >> mark) {
        if (mark == 0) {
            return true;
        }
    }
    return false;
}

// Reads the header fields States, Start, AP, Acceptance and properties. Any
// acceptance condition but `0 t` and `1 Inf(0)` throws: read as a finite-word
// acceptance it would mean nothing.
void parse_hoa_header_line(HoaAutomaton& hoa, const std::string& line,
                           bool& in_body) {
    if (line.rfind("States:", 0) == 0) {
        hoa.m_n_states = std::stoul(line.substr(7));
        hoa.m_marked_states.assign(hoa.m_n_states, false);
        hoa.m_transitions.resize(hoa.m_n_states);
    } else if (line.rfind("Start:", 0) == 0) {
        hoa.m_initial_state = std::stoul(line.substr(6));
    } else if (line.rfind("AP:", 0) == 0) {
        std::istringstream ap_stream(line.substr(3));
        std::size_t ap_count = 0;
        ap_stream >> ap_count;
        hoa.m_aps.resize(ap_count);
        for (std::size_t ap_idx = 0; ap_idx < ap_count; ++ap_idx) {
            ap_stream >> std::quoted(hoa.m_aps[ap_idx]);
        }
    } else if (line.rfind("Acceptance:", 0) == 0) {
        const std::string condition = line.substr(11);
        if (condition == " 0 t") {
            hoa.m_accept_all = true;
        } else if (condition != " 1 Inf(0)") {
            throw std::runtime_error(
                "parse_hoa: unsupported acceptance condition:" + condition);
        }
    } else if (line.rfind("properties:", 0) == 0) {
        std::istringstream properties(line.substr(11));
        std::string property;
        while (properties >> property) {
            hoa.m_deterministic |= property == "deterministic";
        }
    } else if (line == "--BODY--") {
        in_body = true;
    }
}

void parse_hoa_body_line(HoaAutomaton& hoa, const std::string& line,
                         std::size_t& current_state) {
    if (line.rfind("State:", 0) == 0) {
        std::istringstream state_stream(line.substr(6));
        state_stream >> current_state;
        const std::size_t brace_open = line.find('{');
        hoa.m_marked_states[current_state] =
            brace_open != std::string::npos && marks_set_zero(line, brace_open);
    } else if (!line.empty() && line[0] == '[') {
        const std::size_t end_bracket = line.find(']');
        assert(end_bracket != std::string::npos);
        const std::string guard = line.substr(1, end_bracket - 1);
        std::istringstream dest_stream(line.substr(end_bracket + 1));
        std::size_t destination = 0;
        dest_stream >> destination;
        const std::size_t brace_open = line.find('{', end_bracket);
        const bool marked =
            brace_open != std::string::npos && marks_set_zero(line, brace_open);
        hoa.m_transitions[current_state].push_back(
            {guard, destination, marked});
    }
}

HoaAutomaton parse_hoa(const std::string& hoa_text) {
    HoaAutomaton result;
    std::istringstream stream(hoa_text);
    std::string line;
    bool in_body = false;
    std::size_t current_state = 0;

    while (std::getline(stream, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
            line.pop_back();
        }
        if (!in_body) {
            parse_hoa_header_line(result, line, in_body);
        } else if (line == "--END--") {
            break;
        } else {
            parse_hoa_body_line(result, line, current_state);
        }
    }
    return result;
}

// Converts a parsed HOA automaton into a weighted TransferSystem. States are
// permuted so that the HOA initial state lands at index 0, where count_traces
// starts. Each edge weighs count_guard_models of its guard, counted
// over the full n_total_atoms variable universe (not just the HOA APs, since
// SPOT may eliminate atoms when it simplifies a formula to a tautology). The
// accepting weight of a state sums the same counts over its accepting
// transitions.
//
// The automaton must be deterministic: over a nondeterministic one the count
// is of runs, and a trace with two runs would count twice.
TransferSystem build_transfer_system_from_hoa(const HoaAutomaton& hoa,
                                              std::size_t n_total_atoms) {
    PEREDUR_PROFILE_SCOPE("count/build_transfer_from_hoa");
    if (hoa.m_n_states == 0) {
        // A malformed or empty HOA document (e.g. a failed ltlf2dfa
        // invocation) parses to a default-constructed HoaAutomaton with no
        // states; permuting/indexing below requires at least one.
        throw std::runtime_error(
            "build_transfer_system_from_hoa: HOA automaton has zero states");
    }
    if (!hoa.m_deterministic) {
        throw std::runtime_error(
            "build_transfer_system_from_hoa: the automaton is not "
            "deterministic, so its runs are not its traces");
    }
    // Permute states so the initial state maps to index 0.
    std::vector<std::size_t> perm(hoa.m_n_states);
    perm[0] = hoa.m_initial_state;
    std::size_t fill = 1;
    for (std::size_t i = 0; i < hoa.m_n_states; ++i) {
        if (i != hoa.m_initial_state) {
            perm[fill++] = i;
        }
    }
    std::vector<std::size_t> inv_perm(hoa.m_n_states);
    for (std::size_t i = 0; i < hoa.m_n_states; ++i) {
        inv_perm[perm[i]] = i;
    }

    TransferSystem system;
    system.m_n_states = hoa.m_n_states;
    system.m_accepting_weights.assign(hoa.m_n_states, 0);
    for (std::size_t hoa_from = 0; hoa_from < hoa.m_n_states; ++hoa_from) {
        const std::size_t from = inv_perm[hoa_from];
        for (const HoaTransition& trans : hoa.m_transitions[hoa_from]) {
            // A large automaton's guards take minutes to count, in process.
            throw_if_run_cancelled();
            const Count weight = count_guard_models(trans.m_guard_label,
                                                    hoa.m_aps, n_total_atoms);
            system.m_edges.push_back(
                {from, inv_perm[trans.m_destination], weight});
            if (hoa.m_accept_all || trans.m_marked ||
                hoa.m_marked_states[hoa_from]) {
                Count updated = 0;
                [[maybe_unused]] const bool overflow = count_add_overflow(
                    system.m_accepting_weights[from], weight, updated);
                assert(!overflow);
                system.m_accepting_weights[from] = updated;
            }
        }
    }
    return system;
}

}  // namespace

TransferSystem build_transfer_system_from_ltl(const std::string& ltl,
                                              std::size_t n_total_atoms) {
    const std::string hoa_text = run_ltlf2dfa_for_counting(ltl);
    const HoaAutomaton hoa = parse_hoa(hoa_text);
    return build_transfer_system_from_hoa(hoa, n_total_atoms);
}
