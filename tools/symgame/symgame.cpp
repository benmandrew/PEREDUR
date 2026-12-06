// The symbolic game behind tools/symgame: decides the realizability of one
// specification over BuDDy BDDs, for queries whose conjuncts each translate to
// a small deterministic automaton. The design and its measurements are in
// "Symbolic realizability backend" in docs/dev/performance.md.
//
// Query, on stdin:
//   line 1  the inputs, comma-separated, possibly none;
//   line 2  the outputs, comma-separated;
//   then    one conjunct per line, "<role> <ltl>".
// Atoms are partitioned as ltlsynt partitions them: with inputs declared, every
// other atom is an output, and with none, every atom that is not a declared
// output is an input.
//
// The query is  !(&H) | ((&O) & ((&A) -> (&G))),  played Mealy: each step the
// environment picks the inputs and then the system picks the outputs.
//   H  a Boolean formula over the first step (TLSF INITIALLY); breaking it
//      wins for the system.
//   O  a safety formula (TLSF PRESET and the Strict weak-until term).
//   A  an assumption with a deterministic Büchi automaton.
//   G  a guarantee with a deterministic Büchi automaton.
//
// decide() returns the verdict, or the index of the conjunct the game cannot
// take; main.cpp turns that into the tool's output and exit code.
#include "symgame.hpp"

#include <bddx.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <spot/tl/apcollect.hh>
#include <spot/tl/parse.hh>
#include <spot/twa/bdddict.hh>
#include <spot/twaalgos/isdet.hh>
#include <spot/twaalgos/postproc.hh>
#include <spot/twaalgos/translate.hh>

namespace {

constexpr std::string_view k_roles = "HOAG";

// The one owner of every variable the game registers: Spot hands out
// overlapping anonymous ranges to different owners.
const void* owner() {
    static const int k_owner = 0;
    return &k_owner;
}

// A conjunct the game cannot take, with the index of the line to blame.
struct Unsupported {
    int m_index = -1;  // -1 when no one conjunct is to blame
    std::string m_reason;
};

struct Conjunct {
    char m_role = 'G';
    spot::formula m_formula;
    std::set<std::string> m_atoms;
    unsigned m_states = 0;
    spot::twa_graph_ptr m_automaton;
    bool m_buchi = false;
    std::vector<int> m_current;
    std::vector<int> m_next;
    bdd m_transition;
    bdd m_accepting;
    bdd m_next_set;
    bdd m_enabled;
};

struct Query {
    std::vector<std::string> m_inputs;
    std::vector<std::string> m_outputs;
    std::vector<Conjunct> m_conjuncts;
};

double now_s() {
    return std::chrono::duration<double>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::size_t role_index(char role) { return k_roles.find(role); }

std::vector<std::string> split_comma(const std::string& line) {
    std::vector<std::string> names;
    std::stringstream stream(line);
    std::string name;
    while (std::getline(stream, name, ',')) {
        if (!name.empty()) {
            names.push_back(name);
        }
    }
    return names;
}

Query read_query(std::istream& input) {
    Query query;
    std::string line;
    if (!std::getline(input, line)) {
        throw symgame::MalformedQuery("no inputs line");
    }
    query.m_inputs = split_comma(line);
    if (!std::getline(input, line)) {
        throw symgame::MalformedQuery("no outputs line");
    }
    query.m_outputs = split_comma(line);
    while (std::getline(input, line)) {
        if (line.empty()) {
            continue;
        }
        if (line.size() < 3 || line[1] != ' ' ||
            role_index(line[0]) == std::string_view::npos) {
            throw symgame::MalformedQuery("not a \"<role> <ltl>\" line: " +
                                          line);
        }
        spot::parsed_formula parsed = spot::parse_infix_psl(line.substr(2));
        if (!parsed.errors.empty() || !parsed.f.is_ltl_formula()) {
            throw symgame::MalformedQuery("not an LTL formula: " +
                                          line.substr(2));
        }
        Conjunct conjunct;
        conjunct.m_role = line[0];
        conjunct.m_formula = parsed.f;
        query.m_conjuncts.push_back(std::move(conjunct));
    }
    return query;
}

// The atoms the environment controls, as ltlsynt reads --ins and --outs.
std::set<std::string> input_atoms(const Query& query) {
    if (!query.m_inputs.empty()) {
        return {query.m_inputs.begin(), query.m_inputs.end()};
    }
    const std::set<std::string> outputs(query.m_outputs.begin(),
                                        query.m_outputs.end());
    std::set<std::string> inputs;
    for (const Conjunct& conjunct : query.m_conjuncts) {
        spot::atomic_prop_set atoms;
        spot::atomic_prop_collect(conjunct.m_formula, &atoms);
        for (const spot::formula& atom : atoms) {
            if (!outputs.contains(atom.ap_name())) {
                inputs.insert(atom.ap_name());
            }
        }
    }
    return inputs;
}

spot::formula conjunction_of(const Query& query, char role) {
    std::vector<spot::formula> formulas;
    for (const Conjunct& conjunct : query.m_conjuncts) {
        if (conjunct.m_role == role) {
            formulas.push_back(conjunct.m_formula);
        }
    }
    return spot::formula::And(formulas);
}

// Spot's realizability simplifier, which ltlsynt also runs: an atom one player
// can fix for good is replaced by that value in every conjunct. Without it the
// whole ventilator-controller query took 447 s, and with it 6.6 s.
void simplify(Query& query, const std::set<std::string>& inputs) {
    const spot::formula whole = spot::formula::Or(
        {spot::formula::Not(conjunction_of(query, 'H')),
         spot::formula::And(
             {conjunction_of(query, 'O'),
              spot::formula::Implies(conjunction_of(query, 'A'),
                                     conjunction_of(query, 'G'))})});
    const spot::realizability_simplifier simplifier(
        whole, std::vector<std::string>(inputs.begin(), inputs.end()));
    std::map<spot::formula, spot::formula> substitution;
    for (const auto& [atom, is_input, value] : simplifier.get_mapping()) {
        substitution[atom] = value;
    }
    std::function<spot::formula(spot::formula)> apply =
        [&substitution, &apply](spot::formula formula) -> spot::formula {
        if (formula.is(spot::op::ap)) {
            const auto found = substitution.find(formula);
            return found == substitution.end() ? formula : apply(found->second);
        }
        return formula.map(apply);
    };
    for (Conjunct& conjunct : query.m_conjuncts) {
        conjunct.m_formula = apply(conjunct.m_formula);
    }
}

void configure(spot::translator& translator) {
    translator.set_type(spot::postprocessor::Parity);
    translator.set_pref(spot::postprocessor::Deterministic);
}

// Greedy machine order: next comes the conjunct sharing the most atoms with
// those already placed, the smaller first on a tie. Each conjunct's atoms and
// state bits are then allocated in that order, which keeps the variables a
// factor of the transition relation reads close together. BuDDy's own
// reordering (bdd_setvarorder) crashes under Spot with a bus error. Without the
// order the whole ventilator-controller query took 1,070 s, and with it 6.6 s.
std::vector<std::size_t> machine_order(const std::vector<Conjunct>& conjuncts) {
    std::vector<std::size_t> order;
    std::set<std::string> seen;
    std::vector<bool> used(conjuncts.size(), false);
    for (std::size_t placed = 0; placed < conjuncts.size(); ++placed) {
        std::size_t best = 0;
        std::int64_t best_score = std::numeric_limits<std::int64_t>::min();
        for (std::size_t i = 0; i < conjuncts.size(); ++i) {
            if (used[i]) {
                continue;
            }
            std::int64_t shared = 0;
            for (const std::string& atom : conjuncts[i].m_atoms) {
                shared += static_cast<std::int64_t>(seen.count(atom));
            }
            const std::int64_t score =
                (shared * 1000) -
                static_cast<std::int64_t>(conjuncts[i].m_atoms.size());
            if (score > best_score) {
                best_score = score;
                best = i;
            }
        }
        used[best] = true;
        order.push_back(best);
        seen.insert(conjuncts[best].m_atoms.begin(),
                    conjuncts[best].m_atoms.end());
    }
    return order;
}

int bits_for(unsigned states) {
    return states <= 1 ? 0 : static_cast<int>(std::ceil(std::log2(states)));
}

bdd encode(const std::vector<int>& vars, unsigned state) {
    bdd result = bddtrue;
    for (std::size_t i = 0; i < vars.size(); ++i) {
        result &= ((state >> i) & 1U) != 0 ? bdd_ithvar(vars[i])
                                           : bdd_nithvar(vars[i]);
    }
    return result;
}

bool mentions(const bdd& support, int var) {
    return bdd_implies(support, bdd_ithvar(var)) != 0;
}

// The automaton of @p formula, the conjunct at @p index. Spot throws a
// runtime_error for a formula needing more acceptance sets than its
// compile-time limit of 32; that conjunct is one the game cannot take, so it
// is declined rather than ending the process with no answer.
spot::twa_graph_ptr translate_conjunct(spot::translator& translator,
                                       const spot::formula& formula,
                                       int index) {
    try {
        return translator.run(formula);
    } catch (const std::runtime_error& error) {
        if (std::string_view(error.what())
                .find("Too many acceptance sets used") ==
            std::string_view::npos) {
            throw;
        }
        throw Unsupported{.m_index = index,
                          .m_reason = "too many acceptance sets"};
    }
}

// Checks that a conjunct's automaton is one the game can play in its role, and
// marks a Büchi conjunct whose acceptance is not trivial.
void check_automaton(Conjunct& conjunct, int index) {
    if (!spot::is_deterministic(conjunct.m_automaton)) {
        throw Unsupported{.m_index = index, .m_reason = "non-deterministic"};
    }
    const spot::acc_cond& acceptance = conjunct.m_automaton->acc();
    if (acceptance.is_f()) {
        // Nothing is accepted, so no edge may be taken.
        for (auto& edge : conjunct.m_automaton->edges()) {
            edge.cond = bddfalse;
        }
    } else if (!acceptance.is_t()) {
        if (!acceptance.is_buchi()) {
            throw Unsupported{
                .m_index = index,
                .m_reason = "acceptance is neither safety nor Buchi"};
        }
        conjunct.m_buchi =
            !std::all_of(conjunct.m_automaton->edges().begin(),
                         conjunct.m_automaton->edges().end(),
                         [](const auto& edge) { return edge.acc.has(0); });
    }
    if (conjunct.m_buchi &&
        (conjunct.m_role == 'H' || conjunct.m_role == 'O')) {
        throw Unsupported{.m_index = index,
                          .m_reason = "liveness in an outer role"};
    }
}

// The automata and the BDD variables, allocated in machine order.
struct Arena {
    spot::bdd_dict_ptr m_dict;
    std::vector<std::size_t> m_order;
    std::set<int> m_state_vars;
    int m_state_bits = 0;
};

Arena translate(std::vector<Conjunct>& conjuncts,
                const spot::bdd_dict_ptr& dict) {
    // Pass 1, on a scratch dictionary: atoms and state counts for the order.
    {
        const spot::bdd_dict_ptr scratch = spot::make_bdd_dict();
        spot::translator translator(scratch);
        configure(translator);
        for (std::size_t idx = 0; idx < conjuncts.size(); ++idx) {
            Conjunct& conjunct = conjuncts[idx];
            const spot::twa_graph_ptr automaton = translate_conjunct(
                translator, conjunct.m_formula, static_cast<int>(idx));
            conjunct.m_states = automaton->num_states();
            for (const spot::formula& atom : automaton->ap()) {
                conjunct.m_atoms.insert(atom.ap_name());
            }
        }
    }
    Arena arena;
    arena.m_dict = dict;
    arena.m_order = machine_order(conjuncts);
    for (const std::size_t idx : arena.m_order) {
        Conjunct& conjunct = conjuncts[idx];
        for (const std::string& atom : conjunct.m_atoms) {
            arena.m_dict->register_proposition(spot::formula::ap(atom),
                                               owner());
        }
        const int bits = bits_for(conjunct.m_states);
        arena.m_state_bits += bits;
        if (bits == 0) {
            continue;
        }
        const int base =
            arena.m_dict->register_anonymous_variables(2 * bits, owner());
        for (int i = 0; i < bits; ++i) {
            conjunct.m_current.push_back(base + (2 * i));
            conjunct.m_next.push_back(base + (2 * i) + 1);
        }
        for (int var = base; var < base + (2 * bits); ++var) {
            if (!arena.m_state_vars.insert(var).second) {
                throw Unsupported{.m_index = -1,
                                  .m_reason = "state variable allocated twice"};
            }
        }
    }
    // Pass 2: the automata the game plays, over the variables just allocated.
    spot::translator translator(arena.m_dict);
    configure(translator);
    for (std::size_t idx = 0; idx < conjuncts.size(); ++idx) {
        Conjunct& conjunct = conjuncts[idx];
        const auto index = static_cast<int>(idx);
        conjunct.m_automaton =
            translate_conjunct(translator, conjunct.m_formula, index);
        if (conjunct.m_automaton->num_states() != conjunct.m_states) {
            throw Unsupported{.m_index = index,
                              .m_reason = "translation differs between passes"};
        }
        check_automaton(conjunct, index);
    }
    return arena;
}

struct Stats {
    std::size_t m_cpre_calls = 0;
    std::size_t m_peak_nodes = 0;
};

// One step of the game over a set of roles: their transition relations, each
// followed by the outputs and next-state bits that no later factor reads, so
// those are quantified as early as the product allows.
struct Chain {
    std::vector<bdd> m_factors;
    std::vector<bdd> m_quantify;
};

class Game {
   public:
    Game(std::vector<Conjunct>& conjuncts, const Arena& arena,
         const std::set<std::string>& inputs)
        : m_conjuncts(conjuncts), m_order(arena.m_order) {
        build_alphabet(arena, inputs);
        build_relations();
    }

    Game(const Game&) = delete;
    Game& operator=(const Game&) = delete;
    Game(Game&&) = delete;
    Game& operator=(Game&&) = delete;
    ~Game() { bdd_freepair(m_to_next); }

    bool solve();

    [[nodiscard]] const Stats& stats() const { return m_stats; }

   private:
    void build_alphabet(const Arena& arena,
                        const std::set<std::string>& inputs);
    void build_relations();
    [[nodiscard]] Chain chain_of(std::string_view roles) const;
    bdd image(const Chain& chain, const bdd& pre, const bdd& target);
    bdd cpre(const Chain& chain, const bdd& escape, const bdd& target);
    bdd persist(const Chain& chain, const bdd& escape, const bdd& base,
                const bdd& assumption);
    bdd attract(const Chain& chain, const bdd& escape, const bdd& goal,
                const std::vector<bdd>& assumptions);
    bdd gr1(const Chain& chain, const bdd& escape,
            const std::vector<bdd>& guarantees,
            const std::vector<bdd>& assumptions);
    const bdd& enabled(char role);
    [[nodiscard]] bool has_role(char role) const;

    std::vector<Conjunct>& m_conjuncts;
    const std::vector<std::size_t>& m_order;
    bdd m_inputs = bddtrue;
    bdd m_outputs = bddtrue;
    bdd m_next_vars = bddtrue;
    bdd m_init = bddtrue;
    bddPair* m_to_next = bdd_newpair();
    std::vector<bdd> m_enabled = std::vector<bdd>(k_roles.size(), bddtrue);
    std::vector<bool> m_enabled_built =
        std::vector<bool>(k_roles.size(), false);
    std::vector<bdd> m_buchi_assumptions;
    std::vector<bdd> m_buchi_guarantees;
    bool m_assumption_reads_output = false;
    Stats m_stats;
};

void Game::build_alphabet(const Arena& arena,
                          const std::set<std::string>& inputs) {
    for (const auto& [atom, var] : arena.m_dict->var_map) {
        if (arena.m_state_vars.contains(var)) {
            throw Unsupported{.m_index = -1,
                              .m_reason = "an atom shares a state variable"};
        }
        if (inputs.contains(atom.ap_name())) {
            m_inputs &= bdd_ithvar(var);
        } else {
            m_outputs &= bdd_ithvar(var);
        }
    }
}

void Game::build_relations() {
    for (Conjunct& conjunct : m_conjuncts) {
        conjunct.m_transition = bddfalse;
        conjunct.m_accepting = bddfalse;
        for (const auto& edge : conjunct.m_automaton->edges()) {
            const bdd source = encode(conjunct.m_current, edge.src);
            conjunct.m_transition |=
                source & edge.cond & encode(conjunct.m_next, edge.dst);
            if (conjunct.m_buchi && edge.acc.has(0)) {
                conjunct.m_accepting |= source & edge.cond;
            }
        }
        conjunct.m_next_set = bddtrue;
        for (std::size_t i = 0; i < conjunct.m_current.size(); ++i) {
            conjunct.m_next_set &= bdd_ithvar(conjunct.m_next[i]);
            bdd_setpair(m_to_next, conjunct.m_current[i], conjunct.m_next[i]);
        }
        m_next_vars &= conjunct.m_next_set;
        m_init &= encode(conjunct.m_current,
                         conjunct.m_automaton->get_init_state_number());
        conjunct.m_enabled =
            bdd_exist(conjunct.m_transition, conjunct.m_next_set);
        if (conjunct.m_buchi) {
            (conjunct.m_role == 'A' ? m_buchi_assumptions : m_buchi_guarantees)
                .push_back(conjunct.m_accepting);
        }
        if (conjunct.m_role == 'A') {
            const bdd support = bdd_support(conjunct.m_transition);
            for (bdd var = support; var != bddtrue; var = bdd_high(var)) {
                m_assumption_reads_output |= mentions(m_outputs, bdd_var(var));
            }
        }
    }
}

Chain Game::chain_of(std::string_view roles) const {
    Chain result;
    std::vector<bdd> supports;
    for (const std::size_t idx : m_order) {
        if (roles.find(m_conjuncts[idx].m_role) != std::string_view::npos) {
            result.m_factors.push_back(m_conjuncts[idx].m_transition);
            supports.push_back(bdd_support(m_conjuncts[idx].m_transition));
        }
    }
    result.m_quantify.assign(result.m_factors.size(), bddtrue);
    for (bdd var = m_outputs & m_next_vars; var != bddtrue;
         var = bdd_high(var)) {
        for (std::size_t i = supports.size(); i-- > 0;) {
            if (mentions(supports[i], bdd_var(var))) {
                result.m_quantify[i] &= bdd_ithvar(bdd_var(var));
                break;
            }
        }
    }
    return result;
}

// The states and inputs from which some output leads into @p target along
// @p chain, with @p pre conjoined first.
bdd Game::image(const Chain& chain, const bdd& pre, const bdd& target) {
    bdd result = pre & target;
    for (std::size_t i = 0; i < chain.m_factors.size() && result != bddfalse;
         ++i) {
        result = bdd_appex(result, chain.m_factors[i], bddop_and,
                           chain.m_quantify[i]);
        m_stats.m_peak_nodes =
            std::max(m_stats.m_peak_nodes,
                     static_cast<std::size_t>(bdd_nodecount(result)));
    }
    return bdd_exist(result, m_outputs);
}

// The controllable predecessor: for every input, some output either steps
// into @p target or takes @p escape, a step already known to win.
bdd Game::cpre(const Chain& chain, const bdd& escape, const bdd& target) {
    ++m_stats.m_cpre_calls;
    return bdd_forall(image(chain, bddtrue, target) | escape, m_inputs);
}

// nu X. CPre(base | (!assumption & X')): the system keeps out of the
// assumption's accepting edges for good, or reaches @p base.
bdd Game::persist(const Chain& chain, const bdd& escape, const bdd& base,
                  const bdd& assumption) {
    bdd stay = bddtrue;
    while (true) {
        const bdd next = cpre(
            chain, escape,
            base | bdd_and(bdd_not(assumption), bdd_replace(stay, m_to_next)));
        if (next == stay) {
            return stay;
        }
        stay = next;
    }
}

// mu Y. CPre(goal | Y'), or its disjunction over the Büchi assumptions of
// persist(goal | Y').
bdd Game::attract(const Chain& chain, const bdd& escape, const bdd& goal,
                  const std::vector<bdd>& assumptions) {
    bdd reach = bddfalse;
    while (true) {
        const bdd base = goal | bdd_replace(reach, m_to_next);
        bdd next = reach;
        if (assumptions.empty()) {
            next |= cpre(chain, escape, base);
        }
        for (const bdd& assumption : assumptions) {
            next |= persist(chain, escape, base, assumption);
        }
        if (next == reach) {
            return reach;
        }
        reach = next;
    }
}

// The GR(1) winning set with edge-based acceptance,
//   nu Z. and_j mu Y. or_i nu X. CPre((J_j & Z') | Y' | (!A_i & X')),
// where a guarantee list of the single constant true is the safety game.
bdd Game::gr1(const Chain& chain, const bdd& escape,
              const std::vector<bdd>& guarantees,
              const std::vector<bdd>& assumptions) {
    const bool safety = assumptions.empty() && guarantees.size() == 1 &&
                        guarantees.front() == bddtrue;
    bdd win = bddtrue;
    while (true) {
        const bdd win_next = bdd_replace(win, m_to_next);
        bdd next = bddtrue;
        if (safety) {
            next = cpre(chain, escape, win_next);
        } else {
            for (const bdd& guarantee : guarantees) {
                next &=
                    attract(chain, escape, guarantee & win_next, assumptions);
                if (next == bddfalse) {
                    break;
                }
            }
        }
        next &= win;
        if (next == win || next == bddfalse) {
            return next;
        }
        win = next;
    }
}

// The letters a role's automata can all read from the current state, built in
// variable order and only on first use.
const bdd& Game::enabled(char role) {
    const std::size_t index = role_index(role);
    if (!m_enabled_built[index]) {
        for (const std::size_t idx : m_order) {
            if (m_conjuncts[idx].m_role == role) {
                m_enabled[index] &= m_conjuncts[idx].m_enabled;
            }
        }
        m_enabled_built[index] = true;
    }
    return m_enabled[index];
}

bool Game::has_role(char role) const {
    return std::ranges::any_of(m_conjuncts, [role](const Conjunct& conjunct) {
        return conjunct.m_role == role;
    });
}

// Two sub-games are solved once and folded into the main one as escapes, steps
// that win outright. Once an assumption breaks, the system only has to keep O
// for good. Once a guarantee breaks, it has to keep O and make an assumption
// break, which takes a game of its own only when an assumption is a liveness
// condition or reads an output; otherwise the environment alone decides
// whether an assumption breaks, and a broken guarantee loses.
bool Game::solve() {
    bdd escape_assumption = bddfalse;
    const bool has_assumptions = has_role('A');
    if (has_assumptions) {
        const Chain outer = chain_of("O");
        const bdd keep_outer = gr1(outer, bddfalse, {bddtrue}, {});
        escape_assumption =
            image(outer, !enabled('A'), bdd_replace(keep_outer, m_to_next));
    }
    bdd escape_guarantee = bddfalse;
    if (has_assumptions &&
        (!m_buchi_assumptions.empty() || m_assumption_reads_output)) {
        const Chain environment = chain_of("AO");
        const bdd break_assumption = gr1(environment, escape_assumption,
                                         {bddfalse}, m_buchi_assumptions);
        if (break_assumption != bddfalse) {
            escape_guarantee = image(environment, !enabled('G'),
                                     bdd_replace(break_assumption, m_to_next));
        }
    }
    const bdd escape = bdd_exist(!enabled('H'), m_outputs) | escape_assumption |
                       escape_guarantee;
    std::vector<bdd> guarantees = m_buchi_guarantees;
    if (guarantees.empty()) {
        guarantees.emplace_back(bddtrue);
    }
    const bdd win =
        gr1(chain_of("HOAG"), escape, guarantees, m_buchi_assumptions);
    return (win & m_init) != bddfalse;
}

bool solve_query(Query& query, const symgame::Options& options,
                 const spot::bdd_dict_ptr& dict) {
    const double start = now_s();
    const std::set<std::string> inputs = input_atoms(query);
    if (options.m_simplify) {
        simplify(query, inputs);
    }
    for (std::size_t idx = 0; idx < query.m_conjuncts.size(); ++idx) {
        const Conjunct& conjunct = query.m_conjuncts[idx];
        if (conjunct.m_role == 'H' && !conjunct.m_formula.is_boolean()) {
            throw Unsupported{
                .m_index = static_cast<int>(idx),
                .m_reason = "temporal operator in a first-step role"};
        }
    }
    const Arena arena = translate(query.m_conjuncts, dict);
    const double translated = now_s();
    Game game(query.m_conjuncts, arena, inputs);
    const bool realizable = game.solve();
    if (options.m_verbose) {
        std::cerr << "conjuncts " << query.m_conjuncts.size() << ", state bits "
                  << arena.m_state_bits << ", translate " << translated - start
                  << " s, solve " << now_s() - translated << " s, cpre calls "
                  << game.stats().m_cpre_calls << ", peak nodes "
                  << game.stats().m_peak_nodes << "\n";
    }
    return realizable;
}

// Unregisters every variable this program registered, on the way out of
// decide(): the automata release their own, and the dictionary aborts in its
// destructor if anything is left.
class OwnerRelease {
   public:
    explicit OwnerRelease(spot::bdd_dict_ptr dict) : m_dict(std::move(dict)) {}
    OwnerRelease(const OwnerRelease&) = delete;
    OwnerRelease& operator=(const OwnerRelease&) = delete;
    OwnerRelease(OwnerRelease&&) = delete;
    OwnerRelease& operator=(OwnerRelease&&) = delete;
    ~OwnerRelease() { m_dict->unregister_all_my_variables(owner()); }

   private:
    spot::bdd_dict_ptr m_dict;
};

}  // namespace

namespace symgame {

Answer decide(std::istream& query_text, const Options& options) {
    Query query = read_query(query_text);
    const spot::bdd_dict_ptr dict = spot::make_bdd_dict();
    const OwnerRelease release(dict);
    try {
        return {.m_verdict = solve_query(query, options, dict)
                                 ? Verdict::Realizable
                                 : Verdict::Unrealizable,
                .m_index = -1,
                .m_reason = ""};
    } catch (const Unsupported& unsupported) {
        return {.m_verdict = Verdict::Unsupported,
                .m_index = unsupported.m_index,
                .m_reason = unsupported.m_reason};
    }
}

}  // namespace symgame
