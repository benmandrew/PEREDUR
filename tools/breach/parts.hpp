#pragma once

// The breach game built from one automaton per conjunct, where breach.cpp
// otherwise translates the whole formula at once. See "Conjunct automata"
// under "Breach tie-break" in docs/dev/performance.md.

#include <string>
#include <vector>

#include <spot/tl/formula.hh>
#include <spot/twa/twagraph.hh>

// A deterministic automaton of one conjunct: generalised Büchi where a
// translation or the removal of Fin gives one, and parity otherwise.
spot::twa_graph_ptr translate_part(const spot::formula& conjunct);

// One conjunct's automaton and its roles, letters of "HOAGD". The formula is
// !(&H) | ((&O) & ((&A) -> (&G))), and the guarantees are &D.
struct Part {
    std::string m_roles;
    spot::twa_graph_ptr m_automaton;
};

// A complete, deterministic parity automaton (max odd, coloured) of the
// formula, and for each state whether no continuation from it meets the
// guarantees.
struct Arena {
    spot::twa_graph_ptr m_graph;
    std::vector<bool> m_dead;
};

// The automata must share one dictionary.
Arena assemble(const std::vector<Part>& parts, const spot::bdd_dict_ptr& dict);
