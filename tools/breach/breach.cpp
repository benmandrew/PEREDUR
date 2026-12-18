// breach: how soon the environment can make a specification's guarantees
// unmeetable. The measure is permissa's `--breach` row `play`
// (https://github.com/benmandrew/permissa); src/runner/breach.cpp is the only
// client. See "Breach tie-break" in docs/dev/performance.md.
//
// Query, on stdin, one item a line:
//   the input names, comma-separated; every other atom is an output
//   the output names, comma-separated
//   the specification's formula, for a Mealy system
//   the conjunction of its guarantees, over the same atoms
// `--depth N` is the number of rounds played, 5 by default.
//
// With `--parts` the game is built from automata made beforehand, and the
// query's last two lines give way to one line a conjunct: its roles (see
// parts.hpp), a space, and its automaton. `breach --part` makes one: it reads
// a conjunct on stdin and prints its automaton, in HOA on one line.
//
// Answer, on stdout with exit 0: "REALIZABLE <play>" or
// "UNREALIZABLE <play>". A state is *breached* when no continuation meets the
// guarantees and the environment wins the formula from it, so the environment
// has not given up its own assumptions to get there. <play> is the chance that
// uniformly random inputs lead to a breached state within N rounds, against
// the system that avoids one best. It is 0 on a realizable specification, and
// can be 0 on an unrealizable one the environment wins later or by liveness.
//
// A malformed query exits 1, a construction that comes out in an unexpected
// shape exits 2, and a BuDDy error exits 3, each with the reason on stderr.
#include "breach.hpp"

#include <bddx.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iomanip>
#include <iostream>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include <spot/parseaut/public.hh>
#include <spot/tl/parse.hh>
#include <spot/twa/bdddict.hh>
#include <spot/twaalgos/game.hh>
#include <spot/twaalgos/hoa.hh>
#include <spot/twaalgos/isdet.hh>
#include <spot/twaalgos/minimize.hh>
#include <spot/twaalgos/parity.hh>
#include <spot/twaalgos/product.hh>
#include <spot/twaalgos/sccfilter.hh>
#include <spot/twaalgos/synthesis.hh>
#include <spot/twaalgos/translate.hh>

#include "parts.hpp"

namespace {

constexpr int k_exit_malformed = 1;
constexpr int k_exit_shape = 2;
constexpr int k_exit_bdd_error = 3;
constexpr unsigned k_default_depth = 5;

void on_bdd_error(int code) {
    std::cerr << "breach: BuDDy error: " << bdd_errstring(code) << "\n";
    std::_Exit(k_exit_bdd_error);
}

struct MalformedQuery : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct Game {
    spot::twa_graph_ptr m_graph;
    std::vector<bool> m_breached;
};

// Completes the monitor with a sink that collects the words no continuation of
// which meets the guarantees, and returns the sink.
unsigned add_sink(const spot::twa_graph_ptr& monitor) {
    const unsigned n_states = monitor->num_states();
    const unsigned sink = monitor->new_state();
    const unsigned initial = monitor->get_init_state_number();
    const auto edges = monitor->out(initial);
    // No edge at all: the guarantees contradict each other from the start.
    if (edges.begin() == edges.end()) {
        monitor->set_init_state(sink);
    }
    for (unsigned state = 0; state < n_states; ++state) {
        bdd covered = bddfalse;
        for (const auto& edge : monitor->out(state)) {
            covered |= edge.cond;
        }
        if ((covered != bddtrue) != 0) {
            monitor->new_edge(state, sink, !covered);
        }
    }
    monitor->new_edge(sink, sink, bddtrue);
    monitor->prop_complete(true);
    return sink;
}

// Splits the arena's moves into the environment's and the system's.
Game split(const Arena& arena, const std::set<std::string>& inputs) {
    const spot::bdd_dict_ptr dict = arena.m_graph->get_dict();
    bdd outputs = bddtrue;
    for (const spot::formula& atom : arena.m_graph->ap()) {
        if (!inputs.contains(atom.ap_name())) {
            outputs &= bdd_ithvar(dict->varnum(atom));
        }
    }
    const unsigned n_arena = arena.m_graph->num_states();
    Game game{.m_graph = spot::split_2step(arena.m_graph, outputs, true),
              .m_breached = arena.m_dead};
    // m_breached is indexed by the arena's states, which the split keeps. It
    // adds system states after them and, where the arena has no edge, a sink
    // of its own. No continuation from that sink meets the formula, so none
    // meets the guarantees, which imply it.
    const spot::region_t players = spot::get_state_players(game.m_graph);
    for (unsigned state = 0; state < n_arena; ++state) {
        if (players[state]) {
            throw std::runtime_error("the split renumbered the game");
        }
    }
    for (std::size_t state = n_arena; state < players.size(); ++state) {
        game.m_breached.push_back(!players[state]);
    }
    return game;
}

// The parity game of @p formula, split into input and output moves, in
// product with the monitor of @p guarantees.
Game build_game(const spot::formula& formula, const spot::formula& guarantees,
                const std::set<std::string>& inputs) {
    const spot::bdd_dict_ptr dict = spot::make_bdd_dict();
    spot::translator to_parity(dict);
    to_parity.set_type(spot::postprocessor::Parity);
    to_parity.set_pref(spot::postprocessor::Deterministic |
                       spot::postprocessor::Complete);
    const spot::twa_graph_ptr specification = to_parity.run(formula);

    // Asking the translator for a monitor is not enough: for some liveness
    // formulas it returns a Büchi automaton, whose acceptance would then leak
    // into the game and favour the environment.
    const spot::twa_graph_ptr monitor = spot::minimize_monitor(
        spot::scc_filter(spot::translator(dict).run(guarantees)));
    if (!spot::is_deterministic(specification) ||
        !spot::is_deterministic(monitor) || !monitor->acc().is_t()) {
        throw std::runtime_error("no deterministic game");
    }
    const unsigned sink = add_sink(monitor);

    Arena arena;
    arena.m_graph = spot::product(specification, monitor);
    const auto* pairs =
        arena.m_graph->get_named_prop<spot::product_states>("product-states");
    for (const auto& pair : *pairs) {
        arena.m_dead.push_back(pair.second == sink);
    }
    spot::change_parity_here(arena.m_graph, spot::parity_kind_max,
                             spot::parity_style_odd);
    spot::colorize_parity_here(arena.m_graph, true);
    return split(arena, inputs);
}

// The share of valuations satisfying @p label. An edge label keeps its nodes
// alive, so node ids are unique while the game lives.
double density(const bdd& label, std::unordered_map<int, double>& memo) {
    if ((label == bddtrue) != 0) {
        return 1.0;
    }
    if ((label == bddfalse) != 0) {
        return 0.0;
    }
    const auto found = memo.find(label.id());
    if (found != memo.end()) {
        return found->second;
    }
    const double share =
        (density(bdd_low(label), memo) + density(bdd_high(label), memo)) / 2;
    memo.emplace(label.id(), share);
    return share;
}

// The system moves to the edge that most likely avoids a breach.
double system_value(const spot::twa_graph_ptr& graph, unsigned state,
                    const std::vector<double>& value) {
    double best = 1.0;
    for (const auto& edge : graph->out(state)) {
        if ((edge.cond != bddfalse) != 0) {
            best = std::min(best, value[edge.dst]);
        }
    }
    return best;
}

// The environment draws its move uniformly. An input with no edge violates the
// formula, which is a breach.
double environment_value(const spot::twa_graph_ptr& graph, unsigned state,
                         const std::vector<double>& share,
                         const std::vector<double>& value) {
    double covered = 0.0;
    double total = 0.0;
    for (const auto& edge : graph->out(state)) {
        const double weight = share[graph->edge_number(edge)];
        covered += weight;
        total += weight * value[edge.dst];
    }
    return total + std::max(0.0, 1.0 - covered);
}

double play_value(const Game& game, unsigned depth) {
    const auto& graph = game.m_graph;
    const spot::region_t players = spot::get_state_players(graph);
    const spot::region_t winners = spot::get_state_winners(graph);
    const unsigned n_states = graph->num_states();
    std::unordered_map<int, double> memo;
    std::vector<double> share(graph->edge_vector().size(), 0.0);
    for (const auto& edge : graph->edges()) {
        share[graph->edge_number(edge)] = density(edge.cond, memo);
    }
    std::vector<double> value(n_states, 0.0);
    std::vector<bool> done(n_states, false);
    for (unsigned state = 0; state < n_states; ++state) {
        done[state] =
            !players[state] && !winners[state] && game.m_breached[state];
        value[state] = done[state] ? 1.0 : 0.0;
    }
    for (unsigned round = 0; round < depth; ++round) {
        for (unsigned state = 0; state < n_states; ++state) {
            if (players[state]) {
                value[state] = system_value(graph, state, value);
            }
        }
        for (unsigned state = 0; state < n_states; ++state) {
            if (!players[state] && !done[state]) {
                value[state] = environment_value(graph, state, share, value);
            }
        }
    }
    return std::min(1.0, value[graph->get_init_state_number()]);
}

std::set<std::string> read_names() {
    std::string line;
    if (!std::getline(std::cin, line)) {
        throw MalformedQuery("a line of names is missing");
    }
    std::set<std::string> names;
    std::istringstream items(line);
    for (std::string name; std::getline(items, name, ',');) {
        names.insert(name);
    }
    return names;
}

spot::formula read_formula() {
    std::string line;
    if (!std::getline(std::cin, line)) {
        throw MalformedQuery("a formula is missing");
    }
    const spot::parsed_formula parsed = spot::parse_infix_psl(line);
    if (!parsed.errors.empty() || !parsed.f) {
        throw MalformedQuery("a formula does not parse");
    }
    return parsed.f;
}

// The conjuncts' automata, one a line to the end of the input.
std::vector<Part> read_parts(const spot::bdd_dict_ptr& dict) {
    std::vector<Part> parts;
    for (std::string line; std::getline(std::cin, line);) {
        const std::size_t space = line.find(' ');
        if (space == std::string::npos || space == 0 ||
            line.find_first_not_of("HOAGD") != space) {
            throw MalformedQuery("a conjunct has no roles");
        }
        const std::string text = line.substr(space + 1);
        spot::automaton_stream_parser parser(text.c_str(), "conjunct");
        const spot::parsed_aut_ptr parsed = parser.parse(dict);
        if (!parsed->errors.empty() || parsed->aborted ||
            parsed->aut == nullptr) {
            throw MalformedQuery("a conjunct's automaton does not parse");
        }
        parts.push_back(
            {.m_roles = line.substr(0, space), .m_automaton = parsed->aut});
    }
    return parts;
}

enum class Mode : std::uint8_t { Whole, FromParts, OnePart };

struct Options {
    Mode m_mode = Mode::Whole;
    unsigned m_depth = k_default_depth;
};

unsigned parse_depth(const std::string& text) {
    if (text.empty() || text.size() > 4 ||
        text.find_first_not_of("0123456789") != std::string::npos ||
        std::stoul(text) == 0) {
        throw MalformedQuery("--depth takes a number from 1 to 9999");
    }
    return static_cast<unsigned>(std::stoul(text));
}

Options parse_options(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string option = argv[i];
        if (option == "--part") {
            options.m_mode = Mode::OnePart;
        } else if (option == "--parts") {
            options.m_mode = Mode::FromParts;
        } else if (option == "--depth" && i + 1 < argc) {
            options.m_depth = parse_depth(argv[++i]);
        } else {
            throw MalformedQuery(
                "usage: breach [--depth N] [--parts] < query\n"
                "       breach --part < conjunct");
        }
    }
    return options;
}

// Reads the rest of the query, after the names.
Game read_game(Mode mode, const std::set<std::string>& inputs) {
    if (mode == Mode::FromParts) {
        const spot::bdd_dict_ptr dict = spot::make_bdd_dict();
        return split(assemble(read_parts(dict), dict), inputs);
    }
    const spot::formula formula = read_formula();
    const spot::formula guarantees = read_formula();
    return build_game(formula, guarantees, inputs);
}

void answer(const Options& options) {
    if (options.m_mode == Mode::OnePart) {
        spot::print_hoa(std::cout, translate_part(read_formula()), "l")
            << "\n"
            << std::flush;
        return;
    }
    const std::set<std::string> inputs = read_names();
    const std::set<std::string> outputs = read_names();
    for (const std::string& name : inputs) {
        if (outputs.contains(name)) {
            throw MalformedQuery(name + " is both an input and an output");
        }
    }
    const Game game = read_game(options.m_mode, inputs);
    const bool realizable = spot::solve_game(game.m_graph);
    std::cout << (realizable ? "REALIZABLE " : "UNREALIZABLE ")
              << std::setprecision(std::numeric_limits<double>::max_digits10)
              << play_value(game, options.m_depth) << "\n"
              << std::flush;
}

}  // namespace

extern "C" int breach_main(int argc, char** argv) {
    bdd_error_hook(on_bdd_error);
    try {
        answer(parse_options(argc, argv));
        // The work is done, and tearing Spot down costs time.
        std::_Exit(0);
    } catch (const MalformedQuery& error) {
        std::cerr << "breach: " << error.what() << "\n";
        return k_exit_malformed;
    } catch (const std::exception& error) {
        std::cerr << "breach: " << error.what() << "\n";
    }
    return k_exit_shape;
}
