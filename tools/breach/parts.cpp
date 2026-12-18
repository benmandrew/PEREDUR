#include "parts.hpp"

#include <bddx.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <spot/twa/acc.hh>
#include <spot/twaalgos/degen.hh>
#include <spot/twaalgos/isdet.hh>
#include <spot/twaalgos/minimize.hh>
#include <spot/twaalgos/parity.hh>
#include <spot/twaalgos/product.hh>
#include <spot/twaalgos/remfin.hh>
#include <spot/twaalgos/sccfilter.hh>
#include <spot/twaalgos/sccinfo.hh>
#include <spot/twaalgos/toparity.hh>
#include <spot/twaalgos/translate.hh>

namespace {

// A product keeps both operands' acceptance sets, of which Spot allows 32.
constexpr unsigned k_max_sets = 8;
// A safety product is minimised once it is larger than this.
constexpr unsigned k_minimise_above = 8;

bool is_deterministic_buchi(const spot::const_twa_graph_ptr& automaton) {
    return spot::is_deterministic(automaton) &&
           automaton->acc().is_generalized_buchi();
}

spot::twa_graph_ptr translate_as(const spot::formula& conjunct,
                                 const spot::bdd_dict_ptr& dict,
                                 spot::postprocessor::output_type type) {
    spot::translator translate(dict);
    translate.set_type(type);
    translate.set_pref(spot::postprocessor::Deterministic);
    return translate.run(conjunct);
}

bool has_no_edge(const spot::twa_graph_ptr& automaton, unsigned state) {
    const auto edges = automaton->out(state);
    return edges.begin() == edges.end();
}

// One conjunction's complete deterministic automaton. m_sink holds exactly the
// prefixes no continuation of which meets the conjunction, and is empty when
// there are none.
struct Conjunction {
    spot::twa_graph_ptr m_automaton;
    std::optional<unsigned> m_sink;
};

// The product of @p operands, smallest first, reduced after every step.
spot::twa_graph_ptr product_of(std::vector<spot::twa_graph_ptr> operands) {
    std::ranges::stable_sort(operands, [](const auto& lhs, const auto& rhs) {
        return lhs->num_states() < rhs->num_states();
    });
    spot::twa_graph_ptr product =
        spot::make_twa_graph(operands.front(), spot::twa::prop_set::all());
    for (std::size_t i = 1; i < operands.size(); ++i) {
        product = spot::product(product, operands[i]);
        product->merge_edges();
        product = spot::scc_filter(product, true);
        if (product->acc().is_t()) {
            if (product->num_states() > k_minimise_above) {
                product = spot::minimize_monitor(product);
            }
        } else if (product->num_sets() > k_max_sets) {
            product = is_deterministic_buchi(product)
                          ? spot::degeneralize_tba(product)
                          : spot::to_parity(product);
        }
    }
    return product;
}

// The states from which some word is accepted.
std::vector<bool> live_states(const spot::twa_graph_ptr& automaton) {
    spot::scc_info info(automaton);
    info.determine_unknown_acceptance();
    std::vector<bool> live(automaton->num_states(), false);
    for (unsigned state = 0; state < automaton->num_states(); ++state) {
        live[state] =
            info.reachable_state(state) && info.is_useful_state(state);
    }
    return live;
}

// Drops the states no run reaches, on which spot::to_parity crashes, and
// returns what becomes of @p state.
std::optional<unsigned> purge_and_follow(const spot::twa_graph_ptr& automaton,
                                         unsigned state) {
    spot::twa_graph::shift_action follow =
        [](const std::vector<unsigned>& renumbered, void* data) {
            auto& followed = *static_cast<unsigned*>(data);
            followed = renumbered[followed];
        };
    unsigned followed = state;
    automaton->purge_unreachable_states(&follow, &followed);
    return followed == -1U ? std::nullopt : std::optional(followed);
}

// Sends every dead state's incoming edges, and every uncovered letter, to a
// new rejecting sink, and returns the sink where some run reaches it.
std::optional<unsigned> complete_with_sink(
    const spot::twa_graph_ptr& automaton) {
    const std::vector<bool> live = live_states(automaton);
    const unsigned n_states = automaton->num_states();
    const unsigned sink = automaton->new_state();
    const unsigned initial = automaton->get_init_state_number();
    if (!live[initial] || has_no_edge(automaton, initial)) {
        automaton->set_init_state(sink);
    }
    for (auto& edge : automaton->edges()) {
        if (edge.dst != sink && !live[edge.dst]) {
            edge.dst = sink;
            edge.acc = {};
        }
    }
    for (unsigned state = 0; state < n_states; ++state) {
        bdd covered = bddfalse;
        for (const auto& edge : automaton->out(state)) {
            covered |= edge.cond;
        }
        if ((covered != bddtrue) != 0) {
            automaton->new_edge(state, sink, !covered);
        }
    }
    automaton->new_edge(sink, sink, bddtrue);
    automaton->prop_universal(true);
    automaton->prop_complete(true);
    return purge_and_follow(automaton, sink);
}

Conjunction conjunction_of(const std::vector<spot::twa_graph_ptr>& operands) {
    spot::twa_graph_ptr product = product_of(operands);
    if (is_deterministic_buchi(product) && product->num_sets() > 1) {
        product = spot::degeneralize_tba(product);
    }
    if (product->acc().is_t()) {
        product = spot::minimize_monitor(product);
        product->set_buchi();
        for (auto& edge : product->edges()) {
            edge.acc = {0};
        }
    }
    // The edits below break what the automaton says of itself.
    product = spot::make_twa_graph(product, spot::twa::prop_set{});
    if (!product->acc().is_buchi()) {
        // The sink must reject, so every other edge gains a set that an
        // accepting word sees infinitely often.
        const unsigned mark = product->num_sets();
        product->set_acceptance(
            mark + 1,
            product->get_acceptance() & spot::acc_cond::acc_code::inf({mark}));
        for (auto& edge : product->edges()) {
            edge.acc.set(mark);
        }
    }
    const std::optional<unsigned> sink = complete_with_sink(product);
    return {.m_automaton = product, .m_sink = sink};
}

// The automaton of the words @p automaton rejects. It is complete and
// deterministic, so only the acceptance changes.
spot::twa_graph_ptr complement_of(const spot::twa_graph_ptr& automaton) {
    spot::twa_graph_ptr complement =
        spot::make_twa_graph(automaton, spot::twa::prop_set{});
    complement->set_acceptance(complement->num_sets(),
                               complement->get_acceptance().complement());
    return complement;
}

// An arena in construction. m_graph is null for the constant true.
struct Operand {
    spot::twa_graph_ptr m_graph;
    std::vector<bool> m_dead;
};

enum class Join : std::uint8_t { And, Or };

Operand join(const Operand& lhs, const Operand& rhs, Join how) {
    Operand out;
    out.m_graph = how == Join::And ? spot::product(lhs.m_graph, rhs.m_graph)
                                   : spot::product_or(lhs.m_graph, rhs.m_graph);
    const auto* pairs =
        out.m_graph->get_named_prop<spot::product_states>("product-states");
    for (const auto& [left, right] : *pairs) {
        out.m_dead.push_back(lhs.m_dead[left] || rhs.m_dead[right]);
    }
    return out;
}

Operand operand_of(const spot::twa_graph_ptr& graph,
                   std::optional<unsigned> dead_state) {
    Operand out{.m_graph = graph,
                .m_dead = std::vector<bool>(graph->num_states(), false)};
    if (dead_state.has_value()) {
        out.m_dead[*dead_state] = true;
    }
    return out;
}

std::vector<spot::twa_graph_ptr> with_role(const std::vector<Part>& parts,
                                           char role) {
    std::vector<spot::twa_graph_ptr> found;
    for (const Part& part : parts) {
        if (part.m_roles.find(role) != std::string::npos) {
            found.push_back(part.m_automaton);
        }
    }
    return found;
}

// Whether the guarantees are exactly the conjuncts of role G, so that one
// automaton serves both.
bool guarantees_are_consequent(const std::vector<Part>& parts) {
    return std::ranges::all_of(parts, [](const Part& part) {
        return (part.m_roles.find('G') == std::string::npos) ==
               (part.m_roles.find('D') == std::string::npos);
    });
}

Operand constant(bool value, const spot::bdd_dict_ptr& dict) {
    const spot::twa_graph_ptr graph = spot::make_twa_graph(dict);
    graph->set_buchi();
    graph->set_init_state(graph->new_state());
    graph->new_edge(
        0, 0, bddtrue,
        value ? spot::acc_cond::mark_t({0}) : spot::acc_cond::mark_t{});
    graph->prop_universal(true);
    graph->prop_complete(true);
    return operand_of(graph, std::nullopt);
}

// !(&role) | rest
Operand unless(const std::vector<Part>& parts, char role, const Operand& rest) {
    const std::vector<spot::twa_graph_ptr> operands = with_role(parts, role);
    if (operands.empty()) {
        return rest;
    }
    return join(operand_of(complement_of(conjunction_of(operands).m_automaton),
                           std::nullopt),
                rest, Join::Or);
}

// The same language under parity max odd, with one colour on every edge.
Arena to_coloured_parity(const Operand& joined) {
    Arena arena;
    const auto& acc = joined.m_graph->acc();
    const bool one_pair =
        joined.m_graph->num_sets() == 2 &&
        acc.get_acceptance() == (spot::acc_cond::acc_code::fin({0}) |
                                 spot::acc_cond::acc_code::inf({1}));
    if (one_pair || acc.is_buchi()) {
        arena = {.m_graph = joined.m_graph, .m_dead = joined.m_dead};
        if (one_pair) {
            arena.m_graph->set_acceptance(
                2, spot::acc_cond::acc_code::parity_max_odd(2));
        }
    } else {
        arena.m_graph = spot::to_parity(joined.m_graph);
        const auto* origins =
            arena.m_graph->get_named_prop<std::vector<unsigned>>(
                "original-states");
        if (origins == nullptr) {
            throw std::runtime_error("to_parity lost the states");
        }
        for (const unsigned origin : *origins) {
            arena.m_dead.push_back(joined.m_dead[origin]);
        }
    }
    if (!spot::is_deterministic(arena.m_graph) ||
        arena.m_dead.size() != arena.m_graph->num_states()) {
        throw std::runtime_error("no deterministic game from the parts");
    }
    spot::change_parity_here(arena.m_graph, spot::parity_kind_max,
                             spot::parity_style_odd);
    spot::colorize_parity_here(arena.m_graph, true);
    return arena;
}

}  // namespace

spot::twa_graph_ptr translate_part(const spot::formula& conjunct) {
    const spot::bdd_dict_ptr dict = spot::make_bdd_dict();
    spot::twa_graph_ptr automaton =
        translate_as(conjunct, dict, spot::postprocessor::GeneralizedBuchi);
    if (!is_deterministic_buchi(automaton)) {
        automaton = translate_as(conjunct, dict, spot::postprocessor::Parity);
        const spot::twa_graph_ptr without_fin = spot::remove_fin(automaton);
        if (is_deterministic_buchi(without_fin)) {
            automaton = without_fin;
        }
    }
    automaton = spot::scc_filter(automaton, true);
    if (!spot::is_deterministic(automaton)) {
        throw std::runtime_error("no deterministic automaton of a conjunct");
    }
    return automaton;
}

Arena assemble(const std::vector<Part>& parts, const spot::bdd_dict_ptr& dict) {
    const std::vector<spot::twa_graph_ptr> consequent = with_role(parts, 'G');
    const std::vector<spot::twa_graph_ptr> guarantees = with_role(parts, 'D');
    const bool shared = guarantees_are_consequent(parts);
    Operand joined = constant(true, dict);
    if (!consequent.empty()) {
        const Conjunction built = conjunction_of(consequent);
        joined =
            operand_of(built.m_automaton, shared ? built.m_sink : std::nullopt);
    }
    joined = unless(parts, 'A', joined);
    const std::vector<spot::twa_graph_ptr> outright = with_role(parts, 'O');
    if (!outright.empty()) {
        joined =
            join(operand_of(conjunction_of(outright).m_automaton, std::nullopt),
                 joined, Join::And);
    }
    joined = unless(parts, 'H', joined);
    if (!shared && !guarantees.empty()) {
        // Only the sink matters here, so the acceptance is dropped.
        const Conjunction built = conjunction_of(guarantees);
        built.m_automaton->set_acceptance(0, spot::acc_cond::acc_code::t());
        for (auto& edge : built.m_automaton->edges()) {
            edge.acc = {};
        }
        joined = join(joined, operand_of(built.m_automaton, built.m_sink),
                      Join::And);
    }
    return to_coloured_parity(joined);
}
