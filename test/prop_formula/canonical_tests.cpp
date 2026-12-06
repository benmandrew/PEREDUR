#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "formula_key.hpp"
#include "prop_formula.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"

namespace {

constexpr std::string_view k_test_suite = "prop_formula_canonical";

// The asserting constructor is right for a caller that built its own input.
// try_parse is for a string from outside, and under NDEBUG the asserts are
// gone -- the walk used to run past the end of the text and throw out of
// std::string::compare, which is what this pins.
TEST(test_try_parse_reports_a_malformed_string) {
    const std::vector<std::string> malformed = {
        "G(", "(p", "p)", "", "&", "G(p", "(p) & ",
    };
    for (const std::string& text : malformed) {
        expect(!Formula::try_parse(text).has_value(),
               "prop-formula-canonical: try_parse should report \"" + text +
                   "\" as malformed rather than assert on it");
    }
}

TEST(test_try_parse_accepts_what_the_renderer_emits) {
    const std::vector<std::string> valid = {
        "p", "!(p)", "(p) & (q)", "G((p) -> (X(q)))", "(p) W (q)",
    };
    for (const std::string& text : valid) {
        const auto parsed = Formula::try_parse(text);
        expect(parsed.has_value() && parsed->to_string() == text,
               "prop-formula-canonical: try_parse should round-trip " + text);
    }
}

// The renderer emitted the temporal operators long before the parser could
// read them back, so every cache key built from a rendered formula was a
// string nothing in-process could reparse. Canonicalisation depends on that
// round trip, so it is pinned first.
TEST(test_parser_round_trips_temporal_operators) {
    const std::vector<std::string> formulae = {
        "G(p)",
        "F(X(p))",
        "(p) U (q)",
        "(p) R (q)",
        "(p) W (q)",
        "G((p) -> (X(F(q))))",
        "((p) U (q)) & (G(!(r)))",
        "(G(p)) <-> (F((q) W (r)))",
    };
    for (const std::string& text : formulae) {
        const Formula parsed(text);
        expect(parsed.to_string() == text, "prop-formula-canonical: " + text +
                                               " should round-trip, got " +
                                               parsed.to_string());
    }
}

// An operator spelled as a letter is only an operator when what follows cannot
// continue an identifier, or every atom beginning with G, F, X, U, R or W
// lexes as an operator applied to its own tail.
TEST(test_operator_letters_do_not_eat_identifiers) {
    const Formula grant("Grant");
    expect(grant.kind() == Formula::Kind::Atom &&
               grant.atom_name().value_or("") == "Grant",
           "prop-formula-canonical: Grant should lex as one atom");
    const Formula globally("G(rant)");
    expect(globally.kind() == Formula::Kind::Globally,
           "prop-formula-canonical: G(rant) should lex as the operator");
    const Formula until("(Until) & (Water)");
    expect(until.kind() == Formula::Kind::And,
           "prop-formula-canonical: atoms named for operators should lex");
}

TEST(test_commutative_operands_are_ordered) {
    const std::string left =
        Formula("(a) & ((b) & (c))").canonical().to_string();
    const std::string right =
        Formula("((c) & (b)) & (a)").canonical().to_string();
    expect(left == right,
           "prop-formula-canonical: & should flatten and order, "
           "got " +
               left + " against " + right);
    const std::string disjunction_a =
        Formula("(q) | (p)").canonical().to_string();
    const std::string disjunction_b =
        Formula("(p) | (q)").canonical().to_string();
    expect(disjunction_a == disjunction_b,
           "prop-formula-canonical: | should order its operands");
}

TEST(test_repeated_operands_are_dropped) {
    const std::string once = Formula("(a) & (b)").canonical().to_string();
    const std::string twice =
        Formula("((a) & (b)) & (a)").canonical().to_string();
    expect(once == twice, "prop-formula-canonical: & is idempotent, got " +
                              once + " against " + twice);
}

TEST(test_double_negation_is_dropped) {
    const std::string plain = Formula("p").canonical().to_string();
    const std::string negated = Formula("!(!(p))").canonical().to_string();
    expect(
        plain == negated,
        "prop-formula-canonical: !!p should canonicalise to p, got " + negated);
}

// A chain operand that canonicalises to the chain's own kind joins the chain:
// `!!(a & c)` becomes a conjunction, so its operands sort among the others.
TEST(test_double_negated_operand_joins_the_chain) {
    const std::string flat =
        Formula("((a) & (b)) & (c)").canonical().to_string();
    const std::string nested =
        Formula("(b) & (!(!((c) & (a))))").canonical().to_string();
    expect(flat == nested,
           "prop-formula-canonical: !!(c & a) inside a conjunction should "
           "flatten into it, got " +
               nested + " against " + flat);
}

// Iff is commutative and associative but not idempotent: `a <-> a` is the
// constant true, so deduplicating its operands would change what it says.
TEST(test_iff_is_ordered_but_not_deduplicated) {
    const std::string forward = Formula("(a) <-> (b)").canonical().to_string();
    const std::string backward = Formula("(b) <-> (a)").canonical().to_string();
    expect(forward == backward,
           "prop-formula-canonical: <-> should order its operands");
    const Formula self = Formula("(a) <-> (a)").canonical();
    expect(self.kind() == Formula::Kind::Iff,
           "prop-formula-canonical: a <-> a must stay a biconditional");
}

TEST(test_non_commutative_operators_keep_their_order) {
    const std::vector<std::string> kinds = {"U", "R", "W", "->"};
    for (const std::string& kind : kinds) {
        const std::string forward =
            Formula("(a) " + kind + " (b)").canonical().to_string();
        const std::string backward =
            Formula("(b) " + kind + " (a)").canonical().to_string();
        expect(forward != backward,
               "prop-formula-canonical: " + kind +
                   " must not have its operands reordered");
    }
}

TEST(test_canonical_form_is_idempotent) {
    const Formula once =
        Formula("((c) & (b)) & ((a) | ((b) | (a)))").canonical();
    const Formula twice = once.canonical();
    expect(once.to_string() == twice.to_string(),
           "prop-formula-canonical: canonical() should be idempotent, got " +
               once.to_string() + " against " + twice.to_string());
    // The rebuilt chain must also survive the parser it is rendered for, or a
    // key computed from a key would differ from the key.
    const Formula reparsed(once.to_string());
    expect(reparsed.canonical().to_string() == once.to_string(),
           "prop-formula-canonical: a canonical rendering should reparse to "
           "itself");
}

TEST(test_renaming_collapses_alpha_equivalent_formulae) {
    expect(formula_key::renamed("G((p) -> (X(q)))") ==
               formula_key::renamed("G((r) -> (X(s)))"),
           "formula-key: alpha-equivalent formulae should share a key, got " +
               formula_key::renamed("G((p) -> (X(q)))") + " against " +
               formula_key::renamed("G((r) -> (X(s)))"));
    expect(formula_key::renamed("G((p) -> (X(p)))") !=
               formula_key::renamed("G((p) -> (X(q)))"),
           "formula-key: a formula reusing one atom is not alpha-equivalent to "
           "one using two");
}

// canonical() sorts operands by atom name, so numbering the atoms in the
// canonical form's order gave `w & !p` and `a0 & !fk0` different keys: the
// renaming reorders the operands. The numbering follows the shape instead.
TEST(test_renaming_ignores_the_order_names_sort_in) {
    const std::vector<std::pair<std::string, std::string>> pairs = {
        {"(w) & (!(p))", "(a0) & (!(fk0))"},
        {"(w) | (false)", "(a0) | (false)"},
        {"((p) | (r)) & ((q) | (r))", "((z) | (a)) & ((b) | (a))"},
        {"G((b) -> (X((a) & (!(c)))))", "G((c) -> (X((z) & (!(a)))))"},
        {"(p) U ((q) & ((r) | (!(p))))", "(z) U ((y) & ((a) | (!(z))))"},
    };
    for (const auto& [lhs, rhs] : pairs) {
        std::string message = "formula-key: ";
        message += lhs;
        message += " and ";
        message += rhs;
        message += " differ only in their atom names, got ";
        message += formula_key::renamed(lhs);
        message += " against ";
        message += formula_key::renamed(rhs);
        expect(formula_key::renamed(lhs) == formula_key::renamed(rhs), message);
    }
    expect(formula_key::realizability("(w) & (!(p))", {"w"}, {"p"}) ==
               formula_key::realizability("(a0) & (!(fk0))", {"a0"}, {"fk0"}),
           "formula-key: renaming within each side must keep the "
           "realizability key");
}

// The formula with its atoms a, b, c and d renamed by every permutation of
// those letters, each moved to a fresh name.
std::vector<std::string> permuted_renamings(const std::string& formula) {
    constexpr std::string_view k_atoms = "abcd";
    std::string letters(k_atoms);
    std::vector<std::string> out;
    do {
        std::string renamed;
        for (const char each : formula) {
            const std::size_t slot = k_atoms.find(each);
            if (slot == std::string_view::npos) {
                renamed += each;
            } else {
                renamed += "v_";
                renamed += letters[slot];
            }
        }
        out.push_back(renamed);
    } while (std::next_permutation(letters.begin(), letters.end()));
    return out;
}

// Fuzzer finds: in each, an automorphism swaps two pairs of atoms, so
// refinement stops with classes tied, and breaking every tie by name made the
// key depend on the names. Breaking one tie at a time and keeping the
// smallest leaf gives every renaming one key.
TEST(test_renaming_breaks_symmetric_ties_without_names) {
    const std::vector<std::string> formulae = {
        "((a) U (b)) & ((c) U (d))",
        "((a) | (b)) <-> ((c) | (d))",
        "((((a) -> (b)) <-> ((c) -> (d))) & (d)) & (b)",
        "(!((a) <-> (b))) & (!((c) <-> (d)))",
        "((((a) <-> (b)) <-> ((c) <-> (d))) | (d)) | (b)",
        "(((!((a) & (b))) & (!((c) & (d)))) & (c)) & (b)",
        "(a <-> (b <-> a)) | !(b <-> c) | ((c <-> d) <-> d)",
    };
    for (const std::string& formula : formulae) {
        const std::string& key = formula_key::renamed(formula);
        for (const std::string& renamed : permuted_renamings(formula)) {
            std::string message = "formula-key: ";
            message += renamed;
            message += " renames ";
            message += formula;
            message += " but keys ";
            message += formula_key::renamed(renamed);
            message += " against ";
            message += key;
            expect(formula_key::renamed(renamed) == key, message);
        }
    }
}

TEST(test_realizability_key_breaks_symmetric_ties_without_names) {
    const std::string& key = formula_key::realizability(
        "((a) U (b)) & ((c) U (d))", {"a", "c"}, {"b", "d"});
    for (const std::string& renamed :
         {formula_key::realizability("((c) U (d)) & ((a) U (b))", {"c", "a"},
                                     {"d", "b"}),
          formula_key::realizability("((x) U (q)) & ((y) U (p))", {"x", "y"},
                                     {"q", "p"}),
          formula_key::realizability("((y) U (p)) & ((x) U (q))", {"x", "y"},
                                     {"q", "p"})}) {
        std::string message = "formula-key: realizability keys differ: ";
        message += renamed;
        message += " against ";
        message += key;
        expect(renamed == key, message);
    }
}

// Every atom of a flat chain is interchangeable, the most symmetry a search
// can meet, and pruning against the first leaf keeps it to about n^2 / 2
// leaves.
TEST(test_renaming_a_symmetric_chain_agrees) {
    constexpr std::size_t k_atoms = 16;
    std::string forward = "a0";
    std::string backward = "b" + std::to_string(k_atoms - 1);
    for (std::size_t i = 1; i < k_atoms; ++i) {
        forward += " & a" + std::to_string(i);
        backward += " & b" + std::to_string(k_atoms - 1 - i);
    }
    expect(formula_key::renamed(forward) == formula_key::renamed(backward),
           "formula-key: two spellings of a 16-atom chain should share a key");
}

// The renamed key is unusable wherever the cached value names atoms, because
// reading it back would mean renaming inside a tool's own output and SPOT
// prints a unary operator hard against its operand. The canonical key exists
// for those caches, so it must leave the atom names alone.
TEST(test_canonical_key_preserves_atom_names) {
    const std::string key = formula_key::canonical("G((high_water) -> (pump))");
    expect(key.find("high_water") != std::string::npos &&
               key.find("pump") != std::string::npos,
           "formula-key: canonical() must keep the caller's atom names, got " +
               key);
}

TEST(test_constants_are_never_renamed) {
    const std::string key = formula_key::renamed("(true) & ((p) | (false))");
    expect(key.find("true") != std::string::npos &&
               key.find("false") != std::string::npos,
           "formula-key: the boolean constants are atoms by convention and "
           "renaming one makes it a free variable, got " +
               key);
}

// Realizability is invariant under a bijection on the atoms only when that
// bijection preserves the input/output partition, so an input and an output
// must never collapse onto one another.
TEST(test_realizability_key_preserves_the_partition) {
    const std::vector<std::string> inputs = {"req"};
    const std::vector<std::string> outputs = {"grant"};
    const std::string forward =
        formula_key::realizability("G((req) -> (X(grant)))", inputs, outputs);
    const std::string swapped =
        formula_key::realizability("G((grant) -> (X(req)))", inputs, outputs);
    expect(forward != swapped,
           "formula-key: swapping an input for an output must change the key");
    const std::vector<std::string> two_inputs = {"req", "cancel"};
    const std::string renamed_input = formula_key::realizability(
        "G((cancel) -> (X(grant)))", two_inputs, outputs);
    const std::string first_input = formula_key::realizability(
        "G((req) -> (X(grant)))", two_inputs, outputs);
    expect(renamed_input == first_input,
           "formula-key: two inputs in the same position should share a key");
}

// A declared signal the formula never mentions is still part of the alphabet
// the synthesiser plays over, so the key has to count them.
TEST(test_realizability_key_counts_unmentioned_signals) {
    const std::vector<std::string> outputs = {"grant"};
    const std::string narrow =
        formula_key::realizability("G(grant)", {"req"}, outputs);
    const std::string wide =
        formula_key::realizability("G(grant)", {"req", "cancel"}, outputs);
    expect(narrow != wide,
           "formula-key: an unmentioned input widens the alphabet and must "
           "change the key");
}

// The renaming runs on the rendering, where an atom named like an operator
// must still be told from the operator.
TEST(test_renamed_key_tells_atoms_from_operator_letters) {
    expect(formula_key::renamed("U & X(W)") == "(fk0) & (X(fk1))",
           "formula-key: atoms named U and W should be renamed and the X "
           "operator kept, got " +
               formula_key::renamed("U & X(W)"));
}

// A guard label from ltl2tgba once arrived as a flat disjunction 10^5
// operators long; the recursive walks behind these keys overflowed on it.
TEST(test_keys_of_a_deep_chain_do_not_recurse) {
    constexpr std::size_t k_deep = 20000;
    std::string chain = "a0";
    for (std::size_t i = 1; i < k_deep; ++i) {
        chain += " | a" + std::to_string(i);
    }
    run_on_small_stack(std::size_t{256} * 1024, [&chain] {
        const std::string& canonical = formula_key::canonical(chain);
        const std::string& renamed = formula_key::renamed(chain);
        expect(canonical.rfind(std::string(k_deep - 1, '(') + "a0)", 0) == 0,
               "formula-key: a deep chain's canonical key should lean left");
        expect(renamed.rfind(std::string(k_deep - 1, '(') + "fk0)", 0) == 0,
               "formula-key: a deep chain's renamed key should lean left");
        expect(renamed.find('a') == std::string::npos,
               "formula-key: every atom of a deep chain should be renamed");
    });
}

// The `r | X(r | X(...))` nesting a FRETISH `within n` lowers to. Each
// level's canonical form was once an arena of its own, so a level whose long
// operand sorted second copied it: 15 s at this depth under ASan, against
// 0.03 s now.
TEST(test_canonical_of_a_long_tick_chain_is_linear) {
    constexpr std::size_t k_depth = 8000;
    // @p atom_first puts the atom on the left of every disjunction.
    const auto nested = [](bool atom_first) {
        Formula::Builder builder;
        if (atom_first) {
            for (std::size_t i = 0; i <= k_depth; ++i) {
                builder.push(Formula::make_atom("r"));
            }
            for (std::size_t i = 0; i < k_depth; ++i) {
                builder.unary(Formula::Kind::Next);
                builder.binary(Formula::Kind::Or);
            }
        } else {
            builder.push(Formula::make_atom("r"));
            for (std::size_t i = 0; i < k_depth; ++i) {
                builder.unary(Formula::Kind::Next);
                builder.push(Formula::make_atom("r"));
                builder.binary(Formula::Kind::Or);
            }
        }
        return builder.pop();
    };
    const Formula atom_first = nested(true);
    const Formula atom_last = nested(false);
    expect(atom_first.canonical() == atom_first,
           "canonical: a tick chain with each atom first is already canonical");
    expect(atom_last.canonical() == atom_first,
           "canonical: a tick chain should sort each atom before its X");
}

}  // namespace
