#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "prop_formula.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"

namespace {

constexpr std::string_view k_test_suite = "prop_formula_rewrite";

TEST(test_rewrite_post_order_identity) {
    const Formula formula = Formula::make_binary(
        Formula::Kind::And, Formula::make_atom("P"), Formula::make_atom("Q"));
    const Formula rewritten = formula.rewrite_post_order(
        [](const Formula&) -> std::optional<Formula> { return std::nullopt; });
    expect(rewritten.to_string() == "(P) & (Q)",
           "prop-formula-rewrite: identity rewrite should preserve formula");
}

TEST(test_rewrite_post_order_rewrites_children_before_parent) {
    const Formula formula = Formula::make_binary(
        Formula::Kind::And, Formula::make_atom("P"), Formula::make_atom("Q"));
    const Formula rewritten = formula.rewrite_post_order(
        [](const Formula& subtree) -> std::optional<Formula> {
            if (subtree.atom_name().has_value() &&
                subtree.atom_name().value() == "P") {
                return Formula::make_atom("R");
            }
            if (subtree.atom_name().has_value() &&
                subtree.atom_name().value() == "Q") {
                return Formula::make_atom("S");
            }
            if (subtree.to_string() == "(R) & (S)") {
                return Formula::make_atom("T");
            }
            return std::nullopt;
        });
    expect(
        rewritten.to_string() == "T",
        "prop-formula-rewrite: parent callback should see rewritten children");
}

// A flat disjunction parses into a left-deep chain without recursion, so a
// deep formula costs linear time to build.
Formula deep_disjunction(std::size_t depth, std::size_t n_atoms) {
    std::string text = "a0";
    for (std::size_t index = 1; index <= depth; ++index) {
        text += " | a" + std::to_string(index % n_atoms);
    }
    return Formula(text);
}

constexpr std::size_t k_small_stack = std::size_t{256} * 1024;

// The recursive walk overflowed a 16 MiB worker stack on a 105,000-deep guard
// label from ltl2tgba. A 256 KiB stack makes a few thousand levels enough to
// catch a return to recursion; the identity rewrite's per-subtree copies are
// quadratic, which is what keeps the depth this low.
TEST(test_rewrite_post_order_survives_deep_formula) {
    const Formula deep = deep_disjunction(5000, 7);
    run_on_small_stack(k_small_stack, [&deep] {
        std::size_t calls = 0;
        const Formula rewritten = deep.rewrite_post_order(
            [&calls](const Formula&) -> std::optional<Formula> {
                ++calls;
                return std::nullopt;
            });
        expect(rewritten == deep,
               "prop-formula-rewrite: identity rewrite of a deep formula "
               "should preserve it");
        expect(calls == deep.n_subformulae(),
               "prop-formula-rewrite: callback should run once per node");
    });
}

TEST(test_visit_post_order_survives_deep_formula) {
    const Formula deep = deep_disjunction(200000, 7);
    run_on_small_stack(k_small_stack, [&deep] {
        std::size_t atoms = 0;
        std::size_t ors = 0;
        deep.visit_post_order(
            [&](Formula::Kind kind, const std::string* atom_name) {
                expect((kind == Formula::Kind::Atom) == (atom_name != nullptr),
                       "prop-formula-visit: atom name iff atom");
                atoms += kind == Formula::Kind::Atom ? 1 : 0;
                ors += kind == Formula::Kind::Or ? 1 : 0;
            });
        expect(atoms == 200001 && ors == 200000,
               "prop-formula-visit: every node of a deep formula visited");
    });
}

// The visitor promises rewrite_post_order's order, which the RandomSource
// draws of a mutation callback depend on.
TEST(test_visit_post_order_matches_rewrite_order) {
    const Formula formula("((a) & (!(b))) | ((c) -> (X(d)))");
    std::vector<std::string> rewrite_order;
    (void)formula.rewrite_post_order(
        [&rewrite_order](const Formula& sub) -> std::optional<Formula> {
            rewrite_order.push_back(
                std::to_string(static_cast<int>(sub.kind())) + ":" +
                sub.atom_name().value_or(""));
            return std::nullopt;
        });
    std::vector<std::string> visit_order;
    formula.visit_post_order(
        [&visit_order](Formula::Kind kind, const std::string* atom_name) {
            visit_order.push_back(std::to_string(static_cast<int>(kind)) + ":" +
                                  (atom_name ? *atom_name : ""));
        });
    expect(visit_order == rewrite_order,
           "prop-formula-visit: order should match rewrite_post_order");
}

TEST(test_simplify_idempotence) {
    Formula fml = Formula::make_binary(
        Formula::Kind::And, Formula::make_atom("A"), Formula::make_atom("A"));
    fml.simplify();
    expect(fml.to_string() == "A", "simplify: A & A -> A");

    fml = Formula::make_binary(Formula::Kind::Or, Formula::make_atom("A"),
                               Formula::make_atom("A"));
    fml.simplify();
    expect(fml.to_string() == "A", "simplify: A | A -> A");
}

TEST(test_simplify_tautology) {
    Formula fml =
        Formula::make_binary(Formula::Kind::Implies, Formula::make_atom("A"),
                             Formula::make_atom("A"));
    fml.simplify();
    expect(fml.to_string() == "true", "simplify: A -> A -> true");

    fml = Formula::make_binary(Formula::Kind::Iff, Formula::make_atom("A"),
                               Formula::make_atom("A"));
    fml.simplify();
    expect(fml.to_string() == "true", "simplify: A <-> A -> true");
}

TEST(test_simplify_excluded_middle) {
    Formula fml = Formula::make_binary(
        Formula::Kind::Or, Formula::make_atom("A"),
        Formula::make_unary(Formula::Kind::Not, Formula::make_atom("A")));
    fml.simplify();
    expect(fml.to_string() == "true", "simplify: A | !A -> true");

    fml = Formula::make_binary(
        Formula::Kind::Or,
        Formula::make_unary(Formula::Kind::Not, Formula::make_atom("A")),
        Formula::make_atom("A"));
    fml.simplify();
    expect(fml.to_string() == "true", "simplify: !A | A -> true");
}

TEST(test_simplify_with_true) {
    const Formula tru;

    Formula fml =
        Formula::make_binary(Formula::Kind::And, Formula::make_atom("A"), tru);
    fml.simplify();
    expect(fml.to_string() == "A", "simplify: A & true -> A");

    fml =
        Formula::make_binary(Formula::Kind::And, tru, Formula::make_atom("A"));
    fml.simplify();
    expect(fml.to_string() == "A", "simplify: true & A -> A");

    fml = Formula::make_binary(Formula::Kind::Or, Formula::make_atom("A"), tru);
    fml.simplify();
    expect(fml.to_string() == "true", "simplify: A | true -> true");

    fml = Formula::make_binary(Formula::Kind::Implies, tru,
                               Formula::make_atom("A"));
    fml.simplify();
    expect(fml.to_string() == "A", "simplify: true -> A -> A");

    fml = Formula::make_binary(Formula::Kind::Implies, Formula::make_atom("A"),
                               tru);
    fml.simplify();
    expect(fml.to_string() == "true", "simplify: A -> true -> true");

    fml =
        Formula::make_binary(Formula::Kind::Iff, Formula::make_atom("A"), tru);
    fml.simplify();
    expect(fml.to_string() == "A", "simplify: A <-> true -> A");
}

TEST(test_simplify_double_negation) {
    Formula fml = Formula::make_unary(
        Formula::Kind::Not,
        Formula::make_unary(Formula::Kind::Not, Formula::make_atom("A")));
    fml.simplify();
    expect(fml.to_string() == "A", "simplify: !!A -> A");
}

TEST(test_simplify_negated_constants) {
    Formula fml = Formula::make_unary(Formula::Kind::Not, Formula{});
    fml.simplify();
    expect(fml.to_string() == "false", "simplify: !true -> false");

    fml = Formula::make_unary(Formula::Kind::Not, Formula::make_atom("false"));
    fml.simplify();
    expect(fml.to_string() == "true", "simplify: !false -> true");
}

TEST(test_simplify_compound) {
    // (A & A) -> A  =>  A -> A  =>  true
    const Formula inner = Formula::make_binary(
        Formula::Kind::And, Formula::make_atom("A"), Formula::make_atom("A"));
    Formula fml = Formula::make_binary(Formula::Kind::Implies, inner,
                                       Formula::make_atom("A"));
    fml.simplify();
    expect(fml.to_string() == "true", "simplify: (A & A) -> A -> true");
}

TEST(test_simplify_contradiction) {
    Formula fml = Formula::make_binary(
        Formula::Kind::And, Formula::make_atom("A"),
        Formula::make_unary(Formula::Kind::Not, Formula::make_atom("A")));
    fml.simplify();
    expect(fml.to_string() == "false", "simplify: A & !A -> false");

    fml = Formula::make_binary(
        Formula::Kind::And,
        Formula::make_unary(Formula::Kind::Not, Formula::make_atom("A")),
        Formula::make_atom("A"));
    fml.simplify();
    expect(fml.to_string() == "false", "simplify: !A & A -> false");

    fml = Formula::make_binary(
        Formula::Kind::Iff, Formula::make_atom("A"),
        Formula::make_unary(Formula::Kind::Not, Formula::make_atom("A")));
    fml.simplify();
    expect(fml.to_string() == "false", "simplify: A <-> !A -> false");
}

TEST(test_simplify_with_false) {
    const Formula fls("false");

    Formula fml =
        Formula::make_binary(Formula::Kind::And, Formula::make_atom("A"), fls);
    fml.simplify();
    expect(fml.to_string() == "false", "simplify: A & false -> false");

    fml = Formula::make_binary(Formula::Kind::Or, Formula::make_atom("A"), fls);
    fml.simplify();
    expect(fml.to_string() == "A", "simplify: A | false -> A");

    fml = Formula::make_binary(Formula::Kind::Or, fls, Formula::make_atom("A"));
    fml.simplify();
    expect(fml.to_string() == "A", "simplify: false | A -> A");

    fml = Formula::make_binary(Formula::Kind::Implies, fls,
                               Formula::make_atom("A"));
    fml.simplify();
    expect(fml.to_string() == "true", "simplify: false -> A -> true");

    fml = Formula::make_binary(Formula::Kind::Implies, Formula::make_atom("A"),
                               fls);
    fml.simplify();
    expect(fml.to_string() == "!(A)", "simplify: A -> false -> !A");

    fml =
        Formula::make_binary(Formula::Kind::Iff, Formula::make_atom("A"), fls);
    fml.simplify();
    expect(fml.to_string() == "!(A)", "simplify: A <-> false -> !A");
}

TEST(test_simplify_pointless_weakening) {
    // A guarantee p weakened to !(!p <-> p) is semantically true, a pointless
    // weakening that the simplifier must fold to the literal true.
    const Formula iff = Formula::make_binary(
        Formula::Kind::Iff,
        Formula::make_unary(Formula::Kind::Not, Formula::make_atom("p")),
        Formula::make_atom("p"));
    Formula fml = Formula::make_unary(Formula::Kind::Not, iff);
    fml.simplify();
    expect(fml.to_string() == "true", "simplify: !(!p <-> p) -> true");
}

TEST(test_simplify_cascade) {
    // A single post-order pass collapses a subformula to a constant and lets
    // that constant ripple through every ancestor: (A & !A) reduces to false
    // and (B | !B) to true, so (false <-> true) is false and the outer negation
    // is true.
    const Formula contradiction = Formula::make_binary(
        Formula::Kind::And, Formula::make_atom("A"),
        Formula::make_unary(Formula::Kind::Not, Formula::make_atom("A")));
    const Formula tautology = Formula::make_binary(
        Formula::Kind::Or, Formula::make_atom("B"),
        Formula::make_unary(Formula::Kind::Not, Formula::make_atom("B")));
    Formula fml = Formula::make_unary(
        Formula::Kind::Not,
        Formula::make_binary(Formula::Kind::Iff, contradiction, tautology));
    fml.simplify();
    expect(fml.to_string() == "true",
           "simplify: !((A & !A) <-> (B | !B)) -> true");

    // A rule whose output is itself reducible (A -> false yields !A) must not
    // leave a residual double negation: ((A -> false) -> false) is A.
    const Formula inner = Formula::make_binary(
        Formula::Kind::Implies, Formula::make_atom("A"), Formula("false"));
    Formula outer =
        Formula::make_binary(Formula::Kind::Implies, inner, Formula("false"));
    outer.simplify();
    expect(outer.to_string() == "A", "simplify: (A -> false) -> false -> A");
}

// --- views, rewrite_subtrees, replace and Assembler ---

using Kind = Formula::Kind;

Formula atom(const std::string& name) { return Formula::make_atom(name); }

// `(!(a) & (b U c)) -> X((a) | (b))`: every arity, temporal and boolean.
Formula mixed_formula() {
    return Formula::make_binary(
        Kind::Implies,
        Formula::make_binary(
            Kind::And, Formula::make_unary(Kind::Not, atom("a")),
            Formula::make_binary(Kind::Until, atom("b"), atom("c"))),
        Formula::make_unary(
            Kind::Next, Formula::make_binary(Kind::Or, atom("a"), atom("b"))));
}

// Every node of @p formula as a view, in post-order.
std::vector<Formula::Subtree> post_order_views(const Formula& formula) {
    std::vector<Formula::Subtree> out;
    std::vector<std::pair<Formula::Subtree, bool>> stack{
        {formula.root(), false}};
    while (!stack.empty()) {
        const auto [node, children_done] = stack.back();
        stack.pop_back();
        if (children_done || node.kind() == Kind::Atom) {
            out.push_back(node);
        } else if (node.kind() == Kind::Not || node.kind() == Kind::Next ||
                   node.kind() == Kind::Eventually ||
                   node.kind() == Kind::Globally) {
            stack.emplace_back(node, true);
            stack.emplace_back(node.child(), false);
        } else {
            stack.emplace_back(node, true);
            stack.emplace_back(node.right(), false);
            stack.emplace_back(node.left(), false);
        }
    }
    return out;
}

// A view's children copy out as unary_child() and binary_children() give
// them, arena for arena.
TEST(test_subtree_views_match_extracted_children) {
    const Formula formula = mixed_formula();
    const std::vector<Formula::Subtree> views = post_order_views(formula);
    expect(views.size() == formula.n_subformulae(),
           "subtree: one view per node");
    std::vector<bool> seen(formula.n_subformulae(), false);
    for (const Formula::Subtree& view : views) {
        expect(view.index() < seen.size() && !seen[view.index()],
               "subtree: index is distinct and in range");
        seen[view.index()] = true;
        const Formula copy = view.formula();
        expect(copy.n_subformulae() == view.size(),
               "subtree: size counts the subtree's nodes");
        expect(view.equals(copy), "subtree: a view equals its own copy");
        expect(copy.kind() == view.kind(), "subtree: kind");
        if (const std::string* name = view.atom_name()) {
            expect(copy.atom_name() == *name, "subtree: atom name");
        } else if (const auto child = copy.unary_child()) {
            const Formula from_view = view.child().formula();
            expect(from_view == *child && from_view.hash() == child->hash(),
                   "subtree: child() copies out as unary_child()");
        } else if (const auto children = copy.binary_children()) {
            const Formula left = view.left().formula();
            const Formula right = view.right().formula();
            expect(left == children->first &&
                       left.hash() == children->first.hash() &&
                       right == children->second &&
                       right.hash() == children->second.hash(),
                   "subtree: left() and right() copy out as "
                   "binary_children()");
            expect(!view.left().equals(children->second) ||
                       children->first == children->second,
                   "subtree: equals tells operands apart");
        }
    }
    expect(formula.root().formula() == formula,
           "subtree: the root's copy is the formula");
}

// rewrite_subtrees gives what rewrite_post_order gives, calling back in the
// same order on the same subtrees.
TEST(test_rewrite_subtrees_matches_rewrite_post_order) {
    const Formula formula = mixed_formula();
    for (std::size_t period = 1; period <= 4; ++period) {
        std::vector<std::string> seen_by_copy;
        std::size_t calls = 0;
        const Formula by_copy = formula.rewrite_post_order(
            [&](const Formula& sub) -> std::optional<Formula> {
                seen_by_copy.push_back(sub.to_string());
                if (calls++ % period != 0) {
                    return std::nullopt;
                }
                return Formula::make_binary(Kind::WeakUntil, sub, atom("z"));
            });
        std::vector<std::string> seen_by_view;
        calls = 0;
        const Formula by_view = formula.rewrite_subtrees(
            [&](const Formula::Subtree& sub) -> std::optional<Formula> {
                seen_by_view.push_back(sub.formula().to_string());
                if (calls++ % period != 0) {
                    return std::nullopt;
                }
                return Formula::make_binary(Kind::WeakUntil, sub.formula(),
                                            atom("z"));
            });
        expect(by_view == by_copy && by_view.hash() == by_copy.hash(),
               "rewrite_subtrees: same result as rewrite_post_order");
        expect(seen_by_view == seen_by_copy,
               "rewrite_subtrees: same callbacks on the same subtrees");
    }
}

// replace() at each node gives the arena that rebuilding every ancestor
// with make_unary and make_binary gives.
TEST(test_replace_matches_rebuild) {
    const Formula formula = mixed_formula();
    const Formula replacement = Formula::make_unary(
        Kind::Globally,
        Formula::make_binary(Kind::Release, atom("p"), atom("q")));
    const std::vector<Formula::Subtree> views = post_order_views(formula);
    for (std::size_t site = 0; site < views.size(); ++site) {
        std::size_t visited = 0;
        const Formula rebuilt = formula.rewrite_post_order(
            [&](const Formula&) -> std::optional<Formula> {
                if (visited++ != site) {
                    return std::nullopt;
                }
                return replacement;
            });
        const Formula replaced = formula.replace(views[site], replacement);
        expect(replaced == rebuilt && replaced.hash() == rebuilt.hash(),
               "replace: same arena as the rebuild at site " +
                   std::to_string(site));
    }
}

// An Assembler joins operands added out of order, and lays the result out as
// make_unary and make_binary do.
TEST(test_assembler_matches_make) {
    const Formula formula = mixed_formula();
    Formula::Assembler out;
    const Formula::Assembler::Id next =
        out.unary(Kind::Next,
                  out.binary(Kind::Or, out.add(atom("a")),
                             out.add(formula.root().right().child().right())));
    const Formula::Assembler::Id until = out.add(formula.root().left().right());
    const Formula::Assembler::Id negation =
        out.unary(Kind::Not, out.add(atom("a")));
    const Formula::Assembler::Id root =
        out.binary(Kind::Implies, out.binary(Kind::And, negation, until), next);
    const Formula built = out.build(root);
    expect(built == formula && built.hash() == formula.hash(),
           "assembler: same arena as make_unary/make_binary");
    expect(out.build(until) ==
               Formula::make_binary(Kind::Until, atom("b"), atom("c")),
           "assembler: builds any node it holds");
}

// A right-leaning chain `a0 & (a1 & (... & aN))`, which parsing would recurse
// on, built bottom-up on a Builder.
Formula right_chain(std::size_t depth, Kind kind) {
    Formula::Builder out;
    for (std::size_t index = 0; index <= depth; ++index) {
        out.push(atom("a" + std::to_string(index % 7)));
    }
    for (std::size_t index = 0; index < depth; ++index) {
        out.binary(kind);
    }
    return out.pop();
}

// `op op ... op a`, @p depth deep.
Formula unary_chain(std::size_t depth, Kind kind, const Formula& body) {
    Formula::Builder out;
    out.push(body);
    for (std::size_t index = 0; index < depth; ++index) {
        out.unary(kind);
    }
    return out.pop();
}

constexpr std::size_t k_deep = 20000;

// Each of these used to copy every subtree at every level, quadratic in the
// depth; the depth here took minutes then and takes milliseconds now. The
// small stack catches a return to recursion.
TEST(test_rewrite_subtrees_is_linear_on_deep_formulae) {
    for (const Formula& deep :
         {deep_disjunction(k_deep, 7), right_chain(k_deep, Kind::And)}) {
        run_on_small_stack(k_small_stack, [&deep] {
            std::size_t calls = 0;
            const Formula same = deep.rewrite_subtrees(
                [&calls](const Formula::Subtree&) -> std::optional<Formula> {
                    ++calls;
                    return std::nullopt;
                });
            expect(same == deep && same.hash() == deep.hash(),
                   "rewrite_subtrees: identity on a deep formula");
            expect(calls == deep.n_subformulae(),
                   "rewrite_subtrees: one call per node");
            const Formula renamed = deep.rewrite_subtrees(
                [](const Formula::Subtree& sub) -> std::optional<Formula> {
                    const std::string* name = sub.atom_name();
                    if (name == nullptr || *name != "a3") {
                        return std::nullopt;
                    }
                    return Formula::make_unary(Kind::Not, atom("b"));
                });
            std::size_t occurrences = 0;
            deep.visit_post_order(
                [&occurrences](Kind, const std::string* name) {
                    occurrences += name != nullptr && *name == "a3" ? 1U : 0U;
                });
            expect(occurrences > 0 && renamed.n_subformulae() ==
                                          deep.n_subformulae() + occurrences,
                   "rewrite_subtrees: every a3 replaced");
        });
    }
}

TEST(test_simplify_is_linear_on_deep_formulae) {
    run_on_small_stack(k_small_stack, [] {
        for (const Formula& deep :
             {deep_disjunction(k_deep, 7), right_chain(k_deep, Kind::And),
              right_chain(k_deep, Kind::Until)}) {
            Formula simplified = deep;
            simplified.simplify();
            expect(simplified == deep && simplified.hash() == deep.hash(),
                   "simplify: nothing folds in a chain of distinct operands");
            Formula stripped = deep;
            stripped.remove_double_negation();
            expect(stripped == deep,
                   "remove_double_negation: nothing to strip");
        }
        const Formula body =
            Formula::make_binary(Kind::And, atom("a"), atom("b"));
        Formula negations = unary_chain(k_deep, Kind::Not, body);
        negations.remove_double_negation();
        expect(negations == body && negations.hash() == body.hash(),
               "remove_double_negation: an even run of ! strips to its body");
        negations = unary_chain(k_deep + 1, Kind::Not, body);
        negations.simplify();
        expect(negations == Formula::make_unary(Kind::Not, body),
               "simplify: an odd run of ! strips to one");
        Formula globally = unary_chain(k_deep, Kind::Globally, body);
        globally.simplify();
        expect(globally == Formula::make_unary(Kind::Globally, body),
               "simplify: a run of G folds to one");
        // `true & (true & (... & a))`: each level keeps its right operand.
        Formula::Builder out;
        for (std::size_t index = 0; index < k_deep; ++index) {
            out.push(Formula::true_formula);
        }
        out.push(atom("a"));
        for (std::size_t index = 0; index < k_deep; ++index) {
            out.binary(Kind::And);
        }
        Formula identities = out.pop();
        identities.simplify();
        expect(identities == atom("a"), "simplify: true & ... & a folds to a");
    });
}

TEST(test_replace_is_linear_on_deep_formulae) {
    const Formula deep = right_chain(k_deep, Kind::Or);
    run_on_small_stack(k_small_stack, [&deep] {
        Formula::Subtree innermost = deep.root();
        while (innermost.kind() == Kind::Or) {
            innermost = innermost.right();
        }
        const Formula replaced = deep.replace(innermost, atom("zz"));
        expect(replaced.n_subformulae() == deep.n_subformulae() &&
                   replaced.to_string().size() == deep.to_string().size(),
               "replace: one atom swapped at the bottom of a deep chain");
        expect(!(replaced == deep), "replace: the result differs");
    });
}

}  // namespace
