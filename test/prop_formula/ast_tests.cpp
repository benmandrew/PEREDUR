#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "prop_formula.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"

namespace {

constexpr std::string_view k_test_suite = "prop_formula_ast";

constexpr std::size_t k_small_stack = std::size_t{256} * 1024;

TEST(test_make_atom_and_inspect) {
    const Formula formula = Formula::make_atom("P");
    expect(formula.kind() == Formula::Kind::Atom,
           "prop-formula-ast: atom should report Kind::Atom");
    const auto name = formula.atom_name();
    expect(name.has_value(), "prop-formula-ast: atom should expose its name");
    expect(name.has_value() && *name == "P",
           "prop-formula-ast: atom name should round-trip");
    expect(formula.to_string() == "P",
           "prop-formula-ast: atom should stringify to itself");
}

TEST(test_make_unary_and_inspect) {
    const Formula child = Formula::make_atom("P");
    const Formula formula = Formula::make_unary(Formula::Kind::Not, child);
    expect(formula.kind() == Formula::Kind::Not,
           "prop-formula-ast: unary should report Kind::Not");
    const auto unary_child = formula.unary_child();
    expect(unary_child.has_value(),
           "prop-formula-ast: unary should expose its child");
    expect(unary_child.has_value() && unary_child->to_string() == "P",
           "prop-formula-ast: unary child should round-trip");
    expect(formula.to_string() == "!(P)",
           "prop-formula-ast: unary should stringify canonically");
}

TEST(test_make_binary_and_inspect) {
    const Formula left = Formula::make_atom("P");
    const Formula right = Formula::make_atom("Q");
    const Formula formula =
        Formula::make_binary(Formula::Kind::And, left, right);
    expect(formula.kind() == Formula::Kind::And,
           "prop-formula-ast: binary should report Kind::And");
    const auto children = formula.binary_children();
    expect(children.has_value(),
           "prop-formula-ast: binary should expose its children");
    expect(children.has_value() && children->first.to_string() == "P",
           "prop-formula-ast: left child should round-trip");
    expect(children.has_value() && children->second.to_string() == "Q",
           "prop-formula-ast: right child should round-trip");
    expect(formula.to_string() == "(P) & (Q)",
           "prop-formula-ast: binary should stringify canonically");
}

// Deep enough that the recursive parser, renderer, canonicaliser, Tseitin
// encoder and subtree extraction each overflowed k_small_stack. A guard label
// from ltl2tgba once arrived as a flat disjunction 10^5 operators long and
// overflowed a worker's 16 MiB stack the same way.
constexpr std::size_t k_deep = 20000;

std::string flat_chain(const std::string& connective) {
    std::string text = "a0";
    for (std::size_t i = 1; i < k_deep; ++i) {
        text += " " + connective + " a" + std::to_string(i);
    }
    return text;
}

TEST(test_deep_disjunction_round_trips_without_recursing) {
    run_on_small_stack(k_small_stack, [] {
        const Formula chain(flat_chain("|"));
        expect(chain.n_subformulae() == (2 * k_deep) - 1,
               "prop-formula-ast: a flat chain of n atoms has 2n - 1 nodes");
        // Rendering parenthesises every operand, so the text read back nests
        // as deep as the chain is long.
        const std::string rendered = chain.to_string();
        const std::optional<Formula> reparsed = Formula::try_parse(rendered);
        expect(
            reparsed.has_value() && *reparsed == chain,
            "prop-formula-ast: a deep chain should survive render and parse");
        const auto children = chain.binary_children();
        expect(children.has_value() &&
                   children->first.n_subformulae() == (2 * k_deep) - 3,
               "prop-formula-ast: the left operand of a deep chain should "
               "extract whole");
        expect(chain.canonical().to_string() ==
                   Formula(chain.canonical().to_string()).to_string(),
               "prop-formula-ast: a deep chain's canonical form should "
               "round-trip");
        // n atoms and n - 1 auxiliaries; three clauses per Or and the root.
        const std::string dimacs = chain.to_dimacs();
        const std::string header = "p cnf " + std::to_string((2 * k_deep) - 1) +
                                   " " + std::to_string((3 * (k_deep - 1)) + 1);
        expect(dimacs.rfind(header, 0) == 0,
               "prop-formula-ast: a deep chain should encode to " + header);
    });
}

// The two shapes a flat chain does not exercise: a right-associative
// implication and a run of prefix operators, each recursing in the parser on
// its own.
TEST(test_deep_implication_and_negation_parse_without_recursing) {
    run_on_small_stack(k_small_stack, [] {
        const Formula implication(flat_chain("->"));
        expect(implication.kind() == Formula::Kind::Implies &&
                   implication.n_subformulae() == (2 * k_deep) - 1,
               "prop-formula-ast: a deep implication should parse whole");
        expect(Formula(implication.to_string()) == implication,
               "prop-formula-ast: a deep implication should round-trip");
        const Formula negation(std::string(k_deep, '!') + "a");
        expect(negation.n_subformulae() == k_deep + 1,
               "prop-formula-ast: a deep negation should parse whole");
        // An even run of negations cancels.
        expect(negation.canonical().to_string() == "a",
               "prop-formula-ast: an even run of negations should cancel");
        expect(Formula(negation.to_string()) == negation,
               "prop-formula-ast: a deep negation should round-trip");
    });
}

}  // namespace
