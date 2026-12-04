// The lasso behind Spot 2.16.1's `ltlfilt --satisfiable`.
//
// spot::ltl_satisfiable (spot/tl/sat.cc) simplifies the formula, splits a
// conjunction into parts over disjoint atoms and a disjunction into its
// disjuncts, and runs an on-the-fly emptiness check over Couvreur's FM
// translation on what is left. That check stops at the first accepting SCC and
// keeps no word. This file repeats the same steps and reads a word back out:
// the DFS stack to the SCC's root is the prefix, and a cycle through the SCC
// that lacks every colour at least once is the loop. Each step's letter comes
// from the explorer's labelled successors.
//
// One step differs: sat.cc hands the explorer a tl_simplifier, and this file
// does not. With one, the explorer rewrites a successor into an equivalent
// formula that can fold a pending eventuality under X: from
// `!p3 & G(Fp3 & F(...))` the successor becomes `XX(!p3 & G(Fp3 & F(...)))`,
// whose edges carry no mark for `Fp3`, so a cycle that puts the promise off
// forever counts as accepting. That is how sat.cc calls
// `G(b -> XXd) & Gb & FG!d` satisfiable, and how it finds a wrong cycle on
// formulae that are satisfiable for other reasons. Without the simplifier the
// explorer finds no cycle on the first and a real model on the second. Spot
// issue #663 is this bug; 2.16.2 fixes it the same way, by having the argument
// simplify only the input formula.
//
// Nothing here is trusted all the same: PEREDUR evaluates every word against
// the formula it sent before it believes one.
#include "witness.hpp"

#include <bddx.h>

#include <algorithm>
#include <cstddef>
#include <deque>
#include <iterator>
#include <numeric>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <spot/tl/apcollect.hh>
#include <spot/tl/simplify.hh>
#include <spot/twa/bdddict.hh>
#include <spot/twa/twagraph.hh>
#include <spot/twaalgos/ltl2tgba_fm.hh>

namespace symgame {

namespace {

using Mark = spot::acc_cond::mark_t;

// One transition of the run: source, destination and its marks.
struct Step {
    spot::formula m_src;
    spot::formula m_dst;
    Mark m_acc;
};

// The atoms one satisfying assignment of `cond` makes true.
std::optional<std::set<std::string>> letter_of(const bdd& cond,
                                               const spot::bdd_dict_ptr& dict) {
    if (cond == bddfalse) {
        return std::nullopt;
    }
    bdd cube = bdd_satone(cond);
    std::set<std::string> letter;
    while (cube != bddtrue) {
        const spot::formula atom = dict->bdd_map[bdd_var(cube)].f;
        if (bdd_low(cube) == bddfalse) {
            letter.insert(atom.ap_name());
            cube = bdd_high(cube);
        } else {
            cube = bdd_low(cube);
        }
    }
    return letter;
}

// spot/tl/sat.cc's otf_satisfiable without its simplifier, with the stacks
// kept as vectors so the accepting run can be read off them. The acceptance is
// Inf(!0)&...&Inf(!N-1): an SCC accepts when no colour sits on all of its
// edges.
class Explorer {
   public:
    explicit Explorer(const spot::formula& formula)
        : m_dict(spot::make_bdd_dict()),
          m_aut(spot::make_twa_graph(m_dict)),
          m_explorer(formula, m_aut, spot::ltl_to_tgba_fm_otf::options()) {}

    std::optional<Lasso> run() {
        if (!find_accepting_scc()) {
            return std::nullopt;
        }
        std::vector<Step> path;
        std::optional<spot::formula> scc_root = prefix(path);
        if (!scc_root || !cycle(*scc_root, path)) {
            return std::nullopt;
        }
        if (path.size() > k_max_witness_positions) {
            return std::nullopt;
        }
        Lasso lasso;
        lasso.m_loop = m_prefix_steps;
        for (const Step& step : path) {
            std::optional<std::set<std::string>> letter = label(step);
            if (!letter) {
                return std::nullopt;
            }
            lasso.m_letters.push_back(std::move(*letter));
        }
        return lasso;
    }

   private:
    struct SccEntry {
        int m_index = 0;
        Mark m_acc;
    };
    struct Frame {
        spot::formula m_state;
        unsigned m_next = 0;
    };

    const std::vector<spot::fm_simple_edge>& edges_of(
        const spot::formula& state) {
        auto found = m_edges.find(state);
        if (found != m_edges.end()) {
            return found->second;
        }
        return m_edges.emplace(state, m_explorer.succ_as_acc_and_dest(state))
            .first->second;
    }

    bool find_accepting_scc() {
        const spot::formula init = m_explorer.init_state();
        int num = 1;
        m_order[init] = num;
        m_root.push_back({.m_index = num, .m_acc = Mark::all()});
        m_arc.emplace_back();
        m_todo.push_back({.m_state = init, .m_next = 0U});
        m_live.push_back(init);
        while (!m_todo.empty()) {
            Frame& top = m_todo.back();
            const spot::formula curr = top.m_state;
            const std::vector<spot::fm_simple_edge>& edges = edges_of(curr);
            if (top.m_next >= edges.size()) {
                if (m_root.back().m_index == m_order[curr]) {
                    if (!m_root.back().m_acc) {
                        return true;
                    }
                    auto rpos =
                        std::ranges::find(m_live.rbegin(), m_live.rend(), curr);
                    ++rpos;
                    for (auto it = rpos.base(); it != m_live.end(); ++it) {
                        m_order[*it] = -1;
                    }
                    m_live.erase(rpos.base(), m_live.end());
                    m_arc.pop_back();
                    m_root.pop_back();
                }
                m_todo.pop_back();
                continue;
            }
            const spot::fm_simple_edge edge = edges[top.m_next];
            ++top.m_next;
            const auto found = m_order.find(edge.dst);
            if (found == m_order.end()) {
                ++num;
                m_order[edge.dst] = num;
                m_root.push_back({.m_index = num, .m_acc = Mark::all()});
                m_arc.push_back(edge.acc);
                m_todo.push_back({.m_state = edge.dst, .m_next = 0U});
                m_live.push_back(edge.dst);
                continue;
            }
            if (found->second == -1) {
                continue;
            }
            Mark acc = edge.acc;
            while (found->second < m_root.back().m_index) {
                acc &= m_root.back().m_acc;
                acc &= m_arc.back();
                m_arc.pop_back();
                m_root.pop_back();
            }
            m_root.back().m_acc &= acc;
            if (!m_root.back().m_acc) {
                return true;
            }
        }
        return false;
    }

    bool in_scc(const spot::formula& state) const {
        const auto found = m_order.find(state);
        return found != m_order.end() && found->second >= m_root.back().m_index;
    }

    // The DFS stack up to the SCC's root, which an SCC's root always is on.
    std::optional<spot::formula> prefix(std::vector<Step>& path) {
        const int scc_index = m_root.back().m_index;
        for (const Frame& frame : m_todo) {
            if (m_order[frame.m_state] == scc_index) {
                m_prefix_steps = path.size();
                return frame.m_state;
            }
            const spot::fm_simple_edge& edge =
                edges_of(frame.m_state).at(frame.m_next - 1);
            path.push_back(
                {.m_src = frame.m_state, .m_dst = edge.dst, .m_acc = edge.acc});
        }
        return std::nullopt;
    }

    // Breadth-first inside the SCC from `from` to the first edge `goal`
    // accepts, appending the steps; returns where they end.
    template <typename Goal>
    std::optional<spot::formula> reach(const spot::formula& from, Goal goal,
                                       std::vector<Step>& path) {
        std::unordered_map<spot::formula, Step> parent;
        std::unordered_set<spot::formula> seen{from};
        std::deque<spot::formula> queue{from};
        while (!queue.empty()) {
            const spot::formula state = queue.front();
            queue.pop_front();
            // Copied: edges_of may rehash the cache while this loop runs.
            const std::vector<spot::fm_simple_edge> edges = edges_of(state);
            for (const spot::fm_simple_edge& edge : edges) {
                if (!in_scc(edge.dst)) {
                    continue;
                }
                if (goal(edge)) {
                    std::vector<Step> reversed{
                        {.m_src = state, .m_dst = edge.dst, .m_acc = edge.acc}};
                    for (spot::formula back = state; back != from;) {
                        const Step& step = parent.at(back);
                        reversed.push_back(step);
                        back = step.m_src;
                    }
                    path.insert(path.end(), reversed.rbegin(), reversed.rend());
                    return edge.dst;
                }
                if (seen.insert(edge.dst).second) {
                    parent.emplace(edge.dst, Step{.m_src = state,
                                                  .m_dst = edge.dst,
                                                  .m_acc = edge.acc});
                    queue.push_back(edge.dst);
                }
            }
        }
        return std::nullopt;
    }

    // A cycle from `scc_root` that, for every colour on the SCC's edges, takes
    // at least one edge without it.
    bool cycle(const spot::formula& scc_root, std::vector<Step>& path) {
        Mark remaining{};
        for (const spot::formula& state : m_live) {
            if (!in_scc(state)) {
                continue;
            }
            for (const spot::fm_simple_edge& edge : edges_of(state)) {
                if (in_scc(edge.dst)) {
                    remaining |= edge.acc;
                }
            }
        }
        spot::formula current = scc_root;
        while (remaining) {
            const std::size_t before = path.size();
            const std::optional<spot::formula> reached = reach(
                current,
                [&](const spot::fm_simple_edge& edge) {
                    return static_cast<bool>(remaining - edge.acc);
                },
                path);
            if (!reached) {
                return false;
            }
            for (std::size_t i = before; i < path.size(); ++i) {
                remaining &= path[i].m_acc;
            }
            current = *reached;
        }
        if (path.size() > m_prefix_steps && current == scc_root) {
            return true;
        }
        return reach(
                   current,
                   [&](const spot::fm_simple_edge& edge) {
                       return edge.dst == scc_root;
                   },
                   path)
            .has_value();
    }

    // A letter for `step`: a labelled successor with its destination and no
    // colour it lacks, so the run stays accepting.
    std::optional<std::set<std::string>> label(const Step& step) {
        for (const spot::fm_edge& edge : m_explorer.succ_as_edges(step.m_src)) {
            if (edge.dst == step.m_dst && !(edge.acc - step.m_acc)) {
                if (auto letter = letter_of(edge.cond, m_dict)) {
                    return letter;
                }
            }
        }
        return std::nullopt;
    }

    spot::bdd_dict_ptr m_dict;
    spot::twa_graph_ptr m_aut;
    spot::ltl_to_tgba_fm_otf m_explorer;
    std::unordered_map<spot::formula, std::vector<spot::fm_simple_edge>>
        m_edges;
    std::unordered_map<spot::formula, int> m_order;
    std::vector<SccEntry> m_root;
    std::vector<Mark> m_arc;
    std::vector<Frame> m_todo;
    std::vector<spot::formula> m_live;
    std::size_t m_prefix_steps = 0;
};

// Position `position` of `lasso`, unrolled.
const std::set<std::string>& letter_at(const Lasso& lasso,
                                       std::size_t position) {
    if (position < lasso.m_letters.size()) {
        return lasso.m_letters[position];
    }
    const std::size_t period = lasso.m_letters.size() - lasso.m_loop;
    return lasso.m_letters[lasso.m_loop + ((position - lasso.m_loop) % period)];
}

// One word for two formulae over disjoint atoms: the longer prefix, then the
// least common multiple of the loops.
std::optional<Lasso> merge(const Lasso& lhs, const Lasso& rhs) {
    const std::size_t prefix = std::max(lhs.m_loop, rhs.m_loop);
    const std::size_t period = std::lcm(lhs.m_letters.size() - lhs.m_loop,
                                        rhs.m_letters.size() - rhs.m_loop);
    if (prefix + period > k_max_witness_positions) {
        return std::nullopt;
    }
    Lasso merged;
    merged.m_loop = prefix;
    for (std::size_t i = 0; i < prefix + period; ++i) {
        std::set<std::string> letter = letter_at(lhs, i);
        const std::set<std::string>& other = letter_at(rhs, i);
        letter.insert(other.begin(), other.end());
        merged.m_letters.push_back(std::move(letter));
    }
    return merged;
}

Lasso any_word() {
    Lasso lasso;
    lasso.m_letters.emplace_back();
    return lasso;
}

std::optional<Lasso> solve(const spot::formula& formula);

// sat.cc's split_independent_conjunctions: conjuncts that share an atom,
// transitively, stay together.
std::vector<spot::formula> independent_parts(const spot::formula& formula) {
    const unsigned n_conjuncts = formula.size();
    std::vector<spot::atomic_prop_set> atoms(n_conjuncts);
    for (unsigned i = 0; i < n_conjuncts; ++i) {
        spot::atomic_prop_collect(formula[i], &atoms[i]);
    }
    std::vector<int> part(n_conjuncts, -1);
    int n_parts = 0;
    for (unsigned i = 0; i < n_conjuncts; ++i) {
        if (part[i] != -1) {
            continue;
        }
        part[i] = n_parts;
        std::vector<unsigned> queue{i};
        while (!queue.empty()) {
            const unsigned from = queue.back();
            queue.pop_back();
            for (unsigned other = 0; other < n_conjuncts; ++other) {
                if (part[other] != -1) {
                    continue;
                }
                std::vector<spot::formula> shared;
                std::set_intersection(atoms[from].begin(), atoms[from].end(),
                                      atoms[other].begin(), atoms[other].end(),
                                      std::back_inserter(shared));
                if (!shared.empty()) {
                    part[other] = n_parts;
                    queue.push_back(other);
                }
            }
        }
        ++n_parts;
    }
    std::vector<spot::formula> parts;
    for (int index = 0; index < n_parts; ++index) {
        std::vector<spot::formula> group;
        for (unsigned i = 0; i < n_conjuncts; ++i) {
            if (part[i] == index) {
                group.push_back(formula[i]);
            }
        }
        parts.push_back(spot::formula::And(std::move(group)));
    }
    return parts;
}

std::optional<Lasso> solve(const spot::formula& formula) {
    if (formula.is_tt()) {
        return any_word();
    }
    if (formula.is_ff() || formula.is_quantified()) {
        return std::nullopt;
    }
    if (formula.is(spot::op::And)) {
        const std::vector<spot::formula> parts = independent_parts(formula);
        if (parts.size() > 1) {
            Lasso word = any_word();
            for (const spot::formula& part : parts) {
                const std::optional<Lasso> part_word = solve(part);
                if (!part_word) {
                    return std::nullopt;
                }
                std::optional<Lasso> merged = merge(word, *part_word);
                if (!merged) {
                    return std::nullopt;
                }
                word = std::move(*merged);
            }
            return word;
        }
    }
    if (formula.is(spot::op::Or)) {
        for (const spot::formula& child : formula) {
            if (std::optional<Lasso> word = solve(child)) {
                return word;
            }
        }
        return std::nullopt;
    }
    return Explorer(formula).run();
}

// The value of a propositional formula at one letter, or nullopt on a
// temporal operator.
std::optional<bool> value_at(const spot::formula& formula,
                             const std::set<std::string>& letter) {
    switch (formula.kind()) {
        case spot::op::tt:
            return true;
        case spot::op::ff:
            return false;
        case spot::op::ap:
            return letter.contains(formula.ap_name());
        case spot::op::Not: {
            const std::optional<bool> inner = value_at(formula[0], letter);
            return inner ? std::optional<bool>{!*inner} : std::nullopt;
        }
        case spot::op::And:
        case spot::op::Or: {
            const bool is_and = formula.is(spot::op::And);
            for (const spot::formula& child : formula) {
                const std::optional<bool> value = value_at(child, letter);
                if (!value) {
                    return std::nullopt;
                }
                if (*value != is_and) {
                    return !is_and;
                }
            }
            return is_and;
        }
        default:
            return std::nullopt;
    }
}

}  // namespace

std::optional<Lasso> witness(const spot::formula& formula) {
    // As spot::ltl_satisfiable: atoms of one polarity become constants, and
    // equivalent ones are merged. The mapping says how to put them back.
    const spot::realizability_simplifier removed(formula, {});
    spot::formula simplified = removed.simplified_formula();
    {
        const spot::tl_simplifier_options options(true, false, false);
        spot::tl_simplifier simplifier(options, spot::make_bdd_dict());
        simplified = simplifier.simplify(simplified);
    }
    std::optional<Lasso> word = solve(simplified);
    if (!word) {
        return std::nullopt;
    }
    // A replacement may name an atom another one replaced, so repeat until
    // nothing changes; each round settles at least one more.
    const auto& mapping = removed.get_mapping();
    for (std::set<std::string>& letter : word->m_letters) {
        for (std::size_t round = 0; round <= mapping.size(); ++round) {
            bool changed = false;
            for (const auto& [from, is_input, replacement] : mapping) {
                const std::optional<bool> value = value_at(replacement, letter);
                if (!value) {
                    return std::nullopt;
                }
                const std::string& name = from.ap_name();
                if (*value != letter.contains(name)) {
                    changed = true;
                    if (*value) {
                        letter.insert(name);
                    } else {
                        letter.erase(name);
                    }
                }
            }
            if (!changed) {
                break;
            }
        }
    }
    return word;
}

}  // namespace symgame
