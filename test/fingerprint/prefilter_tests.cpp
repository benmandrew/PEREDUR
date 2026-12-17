#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "filter/implication_check.hpp"
#include "fingerprint/lasso.hpp"
#include "fingerprint/prefilter.hpp"
#include "requirement.hpp"
#include "runner/black.hpp"
#include "runner/ltlfilt.hpp"
#include "runner/process.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"
#include "tlsf/filter.hpp"
#include "tlsf/specification.hpp"
#include "tlsf_fixtures.hpp"

namespace {

constexpr std::string_view k_test_suite = "fingerprint_prefilter";

using fingerprint::LassoWord;
using fingerprint::PackedFingerprint;
namespace prefilter = fingerprint::prefilter;

// A budget no model in this suite comes near, so black's cold start on a slow
// runner cannot decide a result.
constexpr std::chrono::milliseconds k_budget{10000};

// "G a".
Requirement g_req(const std::string& atom) {
    return Requirement(Formula("true"), Formula(atom), timing::immediately());
}

// "G F a".
Requirement f_req(const std::string& atom) {
    return Requirement(Formula("true"), Formula(atom), timing::eventually());
}

// The word in the syntax `ltlfilt --accept-word` reads, over every atom the
// word names.
std::string spot_word(const LassoWord& word) {
    std::vector<std::string> names;
    names.reserve(word.m_signal_masks.size());
    for (const auto& entry : word.m_signal_masks) {
        names.push_back(entry.first);
    }
    std::sort(names.begin(), names.end());
    std::string text;
    for (std::size_t pos = 0; pos < word.m_n_positions; ++pos) {
        if (pos > 0) {
            text += "; ";
        }
        if (pos == word.m_loop_start) {
            text += "cycle{";
        }
        for (std::size_t idx = 0; idx < names.size(); ++idx) {
            const std::uint64_t mask = word.m_signal_masks.at(names[idx]);
            text += (idx == 0 ? "" : " & ");
            text += ((mask >> pos) & std::uint64_t{1}) != 0 ? "" : "!";
            text += names[idx];
        }
    }
    return text + "}";
}

bool spot_accepts(const std::string& formula, const LassoWord& word) {
    const ProcessResult result = execute_and_capture_with_input(
        {ltlfilt_path(), "-F", "-", "--accept-word=" + spot_word(word)},
        formula + "\n", std::chrono::seconds(30));
    if (result.m_timed_out || result.m_exit_code > 1) {
        fail("ltlfilt failed on " + formula + ": " + result.m_output);
    }
    return !result.m_output.empty();
}

TEST(test_parse_reads_loop_and_leaves_undef_unconstrained) {
    const std::optional<LassoModel> model = parse_black_model(
        R"({"result": "SAT", "k": 2, "model": {"size": 3, "loop": 1,
            "states": [{"a": "true", "b": "undef"},
                       {"a": "false", "b": "true"},
                       {"a": "true"}]}})");
    if (!model.has_value()) {
        fail("parse: a SAT model should parse");
    }
    expect(model->m_loop == 1, "parse: the loop index is black's own");
    expect(model->m_states.size() == 3, "parse: one entry per state");
    expect(model->m_states[0].count("b") == 0,
           "parse: undef leaves the atom unconstrained");
    expect(model->m_states[0].at("a") && !model->m_states[1].at("a") &&
               model->m_states[1].at("b"),
           "parse: true and false are read as written");

    // A loop at the model's size is a model with nothing left open, which
    // the last state repeated continues.
    const std::optional<LassoModel> open = parse_black_model(
        R"({"result": "SAT", "model": {"size": 1, "loop": 1,
            "states": [{"b": "true", "a": "undef"}]}})");
    expect(open.has_value() && open->m_loop == 0,
           "parse: a loop at the size repeats the last state");

    expect(!parse_black_model(R"({"result": "UNSAT", "k": 0})").has_value(),
           "parse: UNSAT has no model");
    expect(!parse_black_model("UNKNOWN (stopped at k = 4)").has_value(),
           "parse: non-JSON output has no model");
    expect(!parse_black_model(
                R"({"result": "SAT", "model": {"size": 1, "states": [{}]}})")
                .has_value(),
           "parse: a finite model has no lasso");
    expect(!parse_black_model(
                R"({"result": "SAT", "model": {"size": 1, "loop": 2,
                    "states": [{}]}})")
                .has_value(),
           "parse: a loop past the size is malformed");
}

// The conversion's one choice, undef read as false, is checked against SPOT
// rather than against this codebase's evaluator alone, and the formulae are
// picked so black leaves atoms undef: a prefix X skips, an atom only one
// branch reads, a weak until that has to be rewritten first.
TEST(test_model_words_satisfy_their_formula) {
    const std::vector<std::string> formulae{
        "X(X(X((a) & (b))))",
        "(G((a) -> (X(b)))) & (F(c)) & (G(F(!(a))))",
        "(!(a)) & (X(a)) & (X(X(!(a)))) & (X(X(X(G((!(a)) & (b))))))",
        "((a) W (b)) & (G(!(b)))",
        "(G(a)) | (F(b))",
        "(a) & (G((a) -> (X(!(a))))) & (G((!(a)) -> (X(a))))",
        "true",
    };
    const std::vector<std::string> signals{"a", "b", "c"};
    std::size_t undef_seen = 0;
    for (const std::string& formula : formulae) {
        const std::optional<LassoModel> model = black_model(formula, k_budget);
        if (!model.has_value()) {
            fail("model: black found none for " + formula);
        }
        // An atom of the formula a state does not name is one black left
        // undef there. The signals are single letters `true` does not hold.
        for (const auto& state : model->m_states) {
            for (const std::string& atom : signals) {
                undef_seen += static_cast<std::size_t>(formula.find(atom) !=
                                                           std::string::npos &&
                                                       state.count(atom) == 0);
            }
        }
        const std::optional<LassoWord> word =
            prefilter::word_of_model(*model, signals);
        if (!word.has_value()) {
            fail("model: no word for " + formula);
        }
        expect(fingerprint::fingerprint_of(formula, {*word}).front(),
               "model: the evaluator rejects the model word of " + formula);
        expect(spot_accepts(formula, *word),
               "model: SPOT rejects the model word of " + formula);
    }
    expect(undef_seen > 0,
           "model: no atom was left undef, so the choice of "
           "false was never exercised");
    expect(!black_model("(a) & (!(a))", k_budget).has_value(),
           "model: an unsatisfiable formula has none");
}

// Eight outputs held at every step: a random word keeps all eight on at every
// position with odds of 2^-8 per position, so no sampled word is accepted by
// any of these and the sampled bits refute nothing.
std::vector<Requirement> frame() {
    std::vector<Requirement> reqs;
    reqs.reserve(8);
    for (int idx = 0; idx < 8; ++idx) {
        reqs.push_back(g_req("o" + std::to_string(idx)));
    }
    return reqs;
}

std::vector<std::string> frame_outputs() {
    std::vector<std::string> outs{"p", "q"};
    for (int idx = 0; idx < 8; ++idx) {
        outs.push_back("o" + std::to_string(idx));
    }
    return outs;
}

Specification framed(const std::vector<Requirement>& extra) {
    std::vector<Requirement> reqs = frame();
    reqs.insert(reqs.end(), extra.begin(), extra.end());
    return Specification({}, reqs, {"i"}, frame_outputs());
}

bool sampled_refutes(const PackedFingerprint& lhs,
                     const PackedFingerprint& rhs) {
    const PackedFingerprint lhs_sampled(
        lhs.begin(), lhs.begin() + prefilter::k_sampled_elements);
    const PackedFingerprint rhs_sampled(
        rhs.begin(), rhs.begin() + prefilter::k_sampled_elements);
    return fingerprint::refutes_implication(lhs_sampled, rhs_sampled);
}

// The family carries implications in both directions, G p & G q above G p
// above G F p, and incomparable pairs. Every pair a model word refutes goes
// to SPOT, which must read it as a non-implication; every implication SPOT
// finds must be unrefuted; and the model words must refute pairs the sampled
// words could not, or the check above would pass on an empty tail.
TEST(test_model_words_refute_only_non_implications) {
    const std::vector<Specification> specs{
        framed({g_req("p")}),
        framed({g_req("q")}),
        framed({g_req("p"), g_req("q")}),
        framed({f_req("p")}),
        framed({g_req("!p")}),
        framed({}),
    };
    const std::vector<PackedFingerprint> prints =
        prefilter::fingerprints_of(specs, ImplicationOrder::Implication);
    expect(prints.size() == specs.size(), "prefilter: no table was drawn");

    SatisfiabilityChecker checker;
    checker.set_timeout(k_budget);
    checker.set_spot_budget(k_budget);
    std::size_t model_refuted = 0;
    std::size_t implications = 0;
    for (std::size_t i = 0; i < specs.size(); ++i) {
        expect(prints[i].size() > prefilter::k_sampled_elements,
               "prefilter: no model word joined the table");
        for (std::size_t j = 0; j < specs.size(); ++j) {
            if (i == j) {
                continue;
            }
            expect(!sampled_refutes(prints[i], prints[j]),
                   "prefilter: a sampled word was accepted under the frame");
            const bool refuted =
                fingerprint::refutes_implication(prints[i], prints[j]);
            const std::optional<bool> implies =
                spec_implies(specs[i], specs[j], checker);
            if (!implies.has_value()) {
                fail("prefilter: SPOT left a pair open");
            }
            if (refuted) {
                ++model_refuted;
                expect(!*implies,
                       "prefilter: a model word refuted an implication");
                expect(prefilter::refuted_by_model_alone(prints[i], prints[j]),
                       "prefilter: a model refutation was not attributed");
            }
            if (*implies) {
                ++implications;
                expect(!refuted, "prefilter: an implication was refuted");
            }
        }
    }
    expect(implications >= 4, "prefilter: the family lost its implications");
    // Whatever black picks for the atoms a model leaves free, the model of
    // G !p refutes G !p into G p, G p & G q and G F p, and each of theirs
    // refutes the converse.
    expect(model_refuted >= 6, "prefilter: the model words refuted too few");
}

// Model words are appended after the sampled ones, so the sampled bits read
// exactly what the prefilter computed before model words existed.
TEST(test_sampled_bits_are_unchanged) {
    const std::vector<std::string> ins{"a", "b"};
    const std::vector<std::string> outs{"c"};
    const std::vector<Specification> specs{
        Specification({}, {g_req("c")}, ins, outs),
        Specification({}, {f_req("c")}, ins, outs),
        Specification({g_req("a")}, {g_req("c"), f_req("b")}, ins, outs),
    };
    const std::vector<PackedFingerprint> prints =
        prefilter::fingerprints_of(specs, ImplicationOrder::Implication);
    std::vector<std::string> signals = ins;
    signals.insert(signals.end(), outs.begin(), outs.end());
    const std::vector<LassoWord> words = fingerprint::sample_words(
        signals, prefilter::k_words, prefilter::k_seed, prefilter::k_max_prefix,
        prefilter::k_max_cycle);
    expect(prints.size() == specs.size(), "prefilter: no table was drawn");
    for (std::size_t idx = 0; idx < specs.size(); ++idx) {
        const PackedFingerprint sampled = fingerprint::pack(
            fingerprint::fingerprint_of(specs[idx].to_ltl(), words));
        expect(sampled.size() == prefilter::k_sampled_elements,
               "prefilter: the sampled words fill whole elements");
        expect(std::equal(sampled.begin(), sampled.end(), prints[idx].begin()),
               "prefilter: model words moved a sampled bit");
        expect(prints[idx].size() == sampled.size() + 1,
               "prefilter: three model words take one element");
    }
}

// The bits are memoised per formula and word, as the streaming filter redraws
// its table over its members at every batch. Signals no other test uses, so
// the first call evaluates every bit, and the later calls must read back what
// it computed: the same table over the same set, and over a subset the
// sampled bits and the subset's own model words' bits.
TEST(test_memoised_bits_match_a_fresh_evaluation) {
    const std::vector<std::string> ins{"memo_a", "memo_b"};
    const std::vector<std::string> outs{"memo_c"};
    const std::vector<Specification> specs{
        Specification({}, {g_req("memo_c")}, ins, outs),
        Specification({}, {f_req("memo_c")}, ins, outs),
        Specification({g_req("memo_a")}, {g_req("memo_c"), f_req("memo_b")},
                      ins, outs),
    };
    const std::vector<PackedFingerprint> fresh =
        prefilter::fingerprints_of(specs, ImplicationOrder::Implication);
    expect(fresh.size() == specs.size() &&
               fresh.front().size() == prefilter::k_sampled_elements + 1,
           "prefilter memo: three model words follow the sampled ones");
    expect(prefilter::fingerprints_of(specs, ImplicationOrder::Implication) ==
               fresh,
           "prefilter memo: a redrawn table reads the same bits");
    const std::vector<Specification> subset{specs[0], specs[1]};
    const std::vector<PackedFingerprint> partial =
        prefilter::fingerprints_of(subset, ImplicationOrder::Implication);
    expect(partial.size() == subset.size(), "prefilter memo: no table");
    for (std::size_t idx = 0; idx < subset.size(); ++idx) {
        expect(
            partial[idx].size() == fresh[idx].size() &&
                std::equal(fresh[idx].begin(),
                           fresh[idx].begin() + prefilter::k_sampled_elements,
                           partial[idx].begin()),
            "prefilter memo: the sampled bits are unchanged");
        // The subset's two model words are the first two of the full set.
        const std::uint64_t first_two = 0b11;
        expect((partial[idx].back() & first_two) ==
                   (fresh[idx].back() & first_two),
               "prefilter memo: the model-word bits are unchanged");
        expect((partial[idx].back() & ~first_two) == 0,
               "prefilter memo: no third model word");
    }
}

// The TLSF route, under strict semantics so the ASSERT section lowers to a W
// and the model comes back through the weak-operator rewrite. No ASSUME
// section, whose violation would hand every candidate the same vacuous model.
TEST(test_tlsf_model_words_refute_only_non_implications) {
    std::string frame_body = "  INPUTS { i; }\n  OUTPUTS { p; q;";
    std::string held;
    for (int idx = 0; idx < 8; ++idx) {
        frame_body += " o" + std::to_string(idx) + ";";
        held += "    G o" + std::to_string(idx) + ";\n";
    }
    frame_body += " }\n";
    const auto spec_with = [&](const std::string& extra) {
        return parse_main(frame_body +
                              "  ASSERT { G (i -> X i); }\n  GUARANTEE {\n" +
                              held + extra + "  }\n",
                          "Mealy,Strict");
    };
    const std::vector<tlsf::Specification> specs{
        spec_with("    G p;\n"),
        spec_with("    G q;\n"),
        spec_with("    G p;\n    G q;\n"),
        spec_with("    G !p;\n"),
    };
    expect(specs.front().to_ltl().find('W') != std::string::npos,
           "tlsf prefilter: the strict lowering should carry a weak until");
    const std::vector<PackedFingerprint> prints =
        prefilter::fingerprints_of(specs, ImplicationOrder::Implication);
    expect(prints.size() == specs.size(), "tlsf prefilter: no table");

    SatisfiabilityChecker checker;
    checker.set_timeout(k_budget);
    checker.set_spot_budget(k_budget);
    std::size_t refuted = 0;
    for (std::size_t i = 0; i < specs.size(); ++i) {
        for (std::size_t j = 0; j < specs.size(); ++j) {
            if (i == j ||
                !fingerprint::refutes_implication(prints[i], prints[j])) {
                continue;
            }
            ++refuted;
            const std::optional<bool> implies =
                tlsf_spec_implies(specs[i], specs[j], checker);
            expect(implies.has_value() && !*implies,
                   "tlsf prefilter: refuted a pair SPOT reads as implying");
        }
    }
    // G p and G !p against each other, and G p & G q into G !p and back.
    expect(refuted >= 4, "tlsf prefilter: the model words refuted too few");
}

// Under Pair a TLSF word gives a bit per section. `p` in ASSERT and `G p` in
// GUARANTEE lower to the same guarantee side, so no word separates the
// sides, but the sections separate on words where p fails, and the Pair
// order, which asks each section on its own, holds in neither direction.
TEST(test_tlsf_pair_bits_separate_sections) {
    const std::string header = "  INPUTS { i; }\n  OUTPUTS { p; q; }\n";
    const std::vector<tlsf::Specification> specs{
        parse_main(header + "  ASSERT { p; }\n  GUARANTEE { q; }\n", "Mealy"),
        parse_main(header + "  GUARANTEE { q; G p; }\n", "Mealy"),
    };
    const std::vector<PackedFingerprint> prints =
        prefilter::fingerprints_of(specs, ImplicationOrder::Pair);
    expect(prints.size() == specs.size(), "tlsf pair bits: no table");
    expect(prints.front().size() >= prefilter::k_sampled_elements,
           "tlsf pair bits: the sampled region shrank");
    SatisfiabilityChecker checker;
    checker.set_timeout(k_budget);
    checker.set_spot_budget(k_budget);
    for (std::size_t i = 0; i < specs.size(); ++i) {
        const std::size_t other = 1 - i;
        expect(sampled_refutes(prints[i], prints[other]),
               "tlsf pair bits: no sampled word separated the sections");
        const std::optional<bool> implies = tlsf_spec_implies(
            specs[i], specs[other], checker, ImplicationOrder::Pair);
        expect(implies.has_value() && !*implies,
               "tlsf pair bits: the pair should hold in neither direction");
    }
}

// Every failed implication's own counterexample word refutes that pair once
// the pool holds it, and no word refutes an implication that holds.
TEST(test_counterexample_words_refute_only_non_implications) {
    const std::string header = "  INPUTS { i; }\n  OUTPUTS { p; q; }\n";
    const auto spec_with = [&header](const std::string& guarantees) {
        return parse_main(header + "  GUARANTEE {\n" + guarantees + "  }\n",
                          "Mealy");
    };
    const std::vector<tlsf::Specification> specs{
        spec_with("    G p;\n"),           spec_with("    G q;\n"),
        spec_with("    G p;\n    G q;\n"), spec_with("    G !p;\n"),
        spec_with("    F p;\n"),
    };
    // Every query of so small a family is quicker than the default bar.
    prefilter::CounterexamplePool pool(specs, ImplicationOrder::Pair,
                                       std::chrono::nanoseconds{0});
    SatisfiabilityChecker checker;
    checker.set_timeout(k_budget);
    checker.set_spot_budget(k_budget);
    const std::size_t n_specs = specs.size();
    std::vector<std::vector<bool>> holds(n_specs,
                                         std::vector<bool>(n_specs, true));
    std::size_t failed = 0;
    for (std::size_t i = 0; i < n_specs; ++i) {
        for (std::size_t j = 0; j < n_specs; ++j) {
            if (i == j) {
                continue;
            }
            const CounterexampleScope scope(&pool);
            const std::optional<bool> implies = tlsf_spec_implies(
                specs[i], specs[j], checker, ImplicationOrder::Pair);
            if (!implies.has_value()) {
                fail("counterexample words: SPOT left a pair open");
            }
            holds[i][j] = *implies;
            if (!*implies) {
                ++failed;
            }
        }
    }
    std::size_t refuted = 0;
    for (std::size_t i = 0; i < n_specs; ++i) {
        for (std::size_t j = 0; j < n_specs; ++j) {
            if (i == j || !pool.refutes(i, j)) {
                continue;
            }
            ++refuted;
            expect(!holds[i][j],
                   "counterexample words: refuted an implication that holds");
        }
    }
    expect(failed >= 10, "counterexample words: the family lost its pairs");
    expect(refuted == failed,
           "counterexample words: a failed pair's own word did not refute it");
}

// A model file stands in for black: a loaded model is read where black would
// be asked, a loaded no-model gives no word and asks nothing, and a save
// writes both back. Each query below is spelled so no other test asks it.
TEST(test_model_file_answers_for_black) {
    const TempDir dir("prefilter_model_file");
    const std::string header = "  INPUTS { i; }\n  OUTPUTS { p; q; }\n";
    const std::vector<tlsf::Specification> specs{
        parse_main(header + "  GUARANTEE {\n    G p;\n  }\n", "Mealy"),
        parse_main(header + "  GUARANTEE {\n    G q;\n  }\n", "Mealy"),
    };
    const std::string modelled = "(G(q)) & (F(!(p))) & (X(X(i)))";
    const std::string unmodelled = "(G(q)) & (F(p)) & (G(!(p))) & (X(i))";
    const nlohmann::json model = {
        {"loop", 0},
        {"states",
         nlohmann::json::array({{{"i", true}, {"p", false}, {"q", true}}})}};
    const auto write_file = [&](const std::filesystem::path& path,
                                std::int64_t budget_ms) {
        const nlohmann::json document = {
            {"format", 1},
            {"budget_ms", budget_ms},
            {"models", nlohmann::json::array(
                           {nlohmann::json::array({modelled, model}),
                            nlohmann::json::array({unmodelled, nullptr})})}};
        return write_text(path, document.dump());
    };
    expect(prefilter::load_models(dir.path() / "missing.json") == 0,
           "model file: a missing file loads nothing");
    expect(prefilter::load_models(
               write_file(dir.path() / "other.json",
                          prefilter::k_model_budget.count() + 1)) == 0,
           "model file: a file written under another budget loads nothing");
    expect(prefilter::load_models(
               write_file(dir.path() / "models.json",
                          prefilter::k_model_budget.count())) == 2,
           "model file: both entries load");

    prefilter::CounterexamplePool pool(specs, ImplicationOrder::Pair,
                                       std::chrono::nanoseconds{0});
    const std::size_t calls = SatisfiabilityChecker::n_black_calls;
    pool.satisfiable(unmodelled, std::chrono::seconds{1});
    expect(!pool.refutes(1, 0), "model file: a no-model entry gave a word");
    pool.satisfiable(modelled, std::chrono::seconds{1});
    expect(pool.refutes(1, 0),
           "model file: the loaded model's word does not refute G q -> G p");
    expect(!pool.refutes(0, 1), "model file: the word refutes G p -> G q");
    expect(SatisfiabilityChecker::n_black_calls == calls,
           "model file: black was asked a query the file answers");

    const std::filesystem::path saved = dir.path() / "saved.json";
    const std::optional<std::size_t> n_saved = prefilter::save_models(saved);
    expect(n_saved.has_value() && *n_saved >= 2,
           "model file: the save wrote too few entries");
    const nlohmann::json document = nlohmann::json::parse(read_text(saved));
    std::size_t found = 0;
    for (const nlohmann::json& entry : document.at("models")) {
        if (entry.at(0) == modelled) {
            expect(entry.at(1) == model, "model file: the model changed");
            ++found;
        } else if (entry.at(0) == unmodelled) {
            expect(entry.at(1).is_null(), "model file: no-model became one");
            ++found;
        }
    }
    expect(found == 2, "model file: the save lost a loaded entry");
    expect(!std::filesystem::exists(saved.string() + ".tmp." +
                                    std::to_string(getpid())),
           "model file: the temporary file was left behind");
}

}  // namespace
