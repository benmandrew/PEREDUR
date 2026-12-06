// Differential fuzzer for the symbolic realizability backend (tools/symgame).
//
// Each input decodes into a small query: a partition of atoms into inputs and
// outputs, and a handful of conjuncts, each with a role. The game decides it
// in several variants, which must agree with one another and with Spot's own
// synthesis (ltl_to_game and solve_game, the code ltlsynt runs) on the whole
// formula  !(&H) | ((&O) & ((&A) -> (&G))). A variant may decline, since the
// simplifier changes which conjuncts the game can take; a decided variant
// that disagrees aborts, and libFuzzer keeps the input.
//
//   variants  as generated, always; then one more, drawn from the input:
//             without the simplifier; conjuncts reordered, which changes the
//             variable order and the quantification schedule; atoms renamed
//             within each side of the partition; one conjunct duplicated; or
//             the query as generated again, which must repeat itself in the
//             same process.
//
// One extra variant per case, not all five: a decide call is 93% of a case's
// time, so this runs about twice as many queries per second, and each variant
// still runs on a fifth of them.
//
// The game is compiled into this binary with coverage, so libFuzzer steers the
// inputs towards its rarer branches. Spot is linked uninstrumented.
#include <fuzzer/FuzzedDataProvider.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <spot/tl/formula.hh>
#include <spot/tl/print.hh>
#include <spot/twaalgos/game.hh>
#include <spot/twaalgos/synthesis.hh>

#include "fuzz_check.hpp"
#include "symgame.hpp"

extern "C" const char* __asan_default_options() {  // NOLINT
    // Spot keeps caches for the life of the process, and libc++'s container
    // annotations misfire across the instrumented/uninstrumented boundary.
    return "detect_leaks=0:detect_container_overflow=0";
}

namespace {

constexpr std::size_t k_max_conjuncts = 6;
constexpr char k_roles[] = {'H', 'O', 'A', 'G'};

struct Conjunct {
    char m_role = 'G';
    spot::formula m_formula;
};

struct Case {
    std::vector<std::string> m_inputs;
    std::vector<std::string> m_outputs;
    bool m_declare_inputs = true;
    std::vector<Conjunct> m_conjuncts;
};

class Generator {
   public:
    Generator(FuzzedDataProvider& data, std::vector<std::string> atoms)
        : m_data(data), m_atoms(std::move(atoms)) {}

    spot::formula atom() {
        const auto pick =
            m_data.ConsumeIntegralInRange<std::size_t>(0, m_atoms.size() + 1);
        if (pick == m_atoms.size()) {
            return spot::formula::tt();
        }
        if (pick > m_atoms.size()) {
            return spot::formula::ff();
        }
        return spot::formula::ap(m_atoms[pick]);
    }

    spot::formula boolean(int depth) {
        if (depth <= 0 || m_data.ConsumeIntegralInRange<int>(0, 2) == 0) {
            const spot::formula leaf = atom();
            return m_data.ConsumeBool() ? spot::formula::Not(leaf) : leaf;
        }
        const spot::formula left = boolean(depth - 1);
        const spot::formula right = boolean(depth - 1);
        switch (m_data.ConsumeIntegralInRange<int>(0, 4)) {
            case 0:
                return spot::formula::And({left, right});
            case 1:
                return spot::formula::Or({left, right});
            case 2:
                return spot::formula::Implies(left, right);
            case 3:
                return spot::formula::Equiv(left, right);
            default:
                return spot::formula::Not(left);
        }
    }

    // Any LTL formula, without regard to the fragment.
    spot::formula temporal(int depth) {
        if (depth <= 0 || m_data.ConsumeIntegralInRange<int>(0, 3) == 0) {
            return boolean(1);
        }
        const spot::formula left = temporal(depth - 1);
        switch (m_data.ConsumeIntegralInRange<int>(0, 10)) {
            case 0:
                return spot::formula::X(left);
            case 1:
                return spot::formula::F(left);
            case 2:
                return spot::formula::G(left);
            case 3:
                return spot::formula::U(left, temporal(depth - 1));
            case 4:
                return spot::formula::W(left, temporal(depth - 1));
            case 5:
                return spot::formula::R(left, temporal(depth - 1));
            case 6:
                return spot::formula::M(left, temporal(depth - 1));
            case 7:
                return spot::formula::And({left, temporal(depth - 1)});
            case 8:
                return spot::formula::Or({left, temporal(depth - 1)});
            case 9:
                return spot::formula::Implies(left, temporal(depth - 1));
            default:
                return spot::formula::Not(left);
        }
    }

    // The shapes specifications are made of, most inside the fragment.
    spot::formula shaped() {
        const spot::formula first = boolean(2);
        const spot::formula second = boolean(2);
        const spot::formula third = boolean(1);
        using F = spot::formula;
        switch (m_data.ConsumeIntegralInRange<int>(0, 13)) {
            case 0:
                return F::G(F::Implies(first, F::X(second)));
            case 1:
                return F::G(F::Implies(first, F::F(second)));
            case 2:
                return F::G(F::F(first));
            case 3:
                return F::G(F::Implies(first, F::U(second, third)));
            case 4:
                return F::G(F::Implies(first, F::W(second, third)));
            case 5:
                return F::G(first);
            case 6:
                return F::W(first, second);
            case 7:
                return F::G(F::Implies(first, F::X(F::X(second))));
            case 8:
                return F::F(first);
            case 9:
                return F::U(first, second);
            case 10:
                return F::F(F::G(first));
            case 11:
                return F::G(F::Implies(F::F(first), F::F(second)));
            case 12:
                return F::G(F::Equiv(first, F::X(second)));
            default:
                return first;
        }
    }

    spot::formula for_role(char role) {
        const int kind = m_data.ConsumeIntegralInRange<int>(0, 7);
        if (role == 'H' && kind != 0) {
            return boolean(2);
        }
        if (kind <= 1) {
            return temporal(3);
        }
        return shaped();
    }

   private:
    FuzzedDataProvider& m_data;
    std::vector<std::string> m_atoms;
};

Case generate(FuzzedDataProvider& data) {
    Case result;
    const auto n_inputs = data.ConsumeIntegralInRange<std::size_t>(0, 3);
    const auto n_outputs = data.ConsumeIntegralInRange<std::size_t>(1, 3);
    std::vector<std::string> atoms;
    for (std::size_t i = 0; i < n_inputs; ++i) {
        result.m_inputs.push_back("i" + std::to_string(i));
        atoms.push_back(result.m_inputs.back());
    }
    for (std::size_t i = 0; i < n_outputs; ++i) {
        result.m_outputs.push_back("o" + std::to_string(i));
        atoms.push_back(result.m_outputs.back());
    }
    // Undeclared inputs exercise the partition ltlsynt reads from --outs.
    result.m_declare_inputs = data.ConsumeIntegralInRange<int>(0, 3) != 0;
    Generator generator(data, atoms);
    const auto n_conjuncts =
        data.ConsumeIntegralInRange<std::size_t>(1, k_max_conjuncts);
    for (std::size_t i = 0; i < n_conjuncts && data.remaining_bytes() > 0;
         ++i) {
        const char role = data.PickValueInArray(k_roles);
        result.m_conjuncts.push_back({role, generator.for_role(role)});
    }
    return result;
}

std::string join(const std::vector<std::string>& names) {
    std::string out;
    for (const std::string& name : names) {
        out += (out.empty() ? "" : ",") + name;
    }
    return out;
}

std::string render(const Case& query) {
    std::ostringstream text;
    text << (query.m_declare_inputs ? join(query.m_inputs) : "") << "\n"
         << join(query.m_outputs) << "\n";
    for (const Conjunct& conjunct : query.m_conjuncts) {
        text << conjunct.m_role << " " << spot::str_psl(conjunct.m_formula)
             << "\n";
    }
    return text.str();
}

spot::formula whole_formula(const Case& query) {
    auto conj = [&query](char role) {
        std::vector<spot::formula> parts;
        for (const Conjunct& conjunct : query.m_conjuncts) {
            if (conjunct.m_role == role) {
                parts.push_back(conjunct.m_formula);
            }
        }
        return spot::formula::And(parts);
    };
    return spot::formula::Or(
        {spot::formula::Not(conj('H')),
         spot::formula::And(
             {conj('O'), spot::formula::Implies(conj('A'), conj('G'))})});
}

// Spot's synthesis on the whole formula: every atom outside the outputs is an
// input, as ltlsynt reads --outs.
bool oracle(const Case& query) {
    spot::synthesis_info info;
    const spot::twa_graph_ptr arena =
        spot::ltl_to_game(whole_formula(query), query.m_outputs, info);
    return spot::solve_game(arena, info);
}

spot::formula rename(spot::formula formula,
                     const std::map<std::string, std::string>& names) {
    if (formula.is(spot::op::ap)) {
        return spot::formula::ap(names.at(formula.ap_name()));
    }
    return formula.map(
        [&names](spot::formula child) { return rename(child, names); });
}

// The same query with the atoms on each side of the partition permuted.
Case renamed(const Case& query, FuzzedDataProvider& data) {
    std::map<std::string, std::string> names;
    for (const std::vector<std::string>* side :
         {&query.m_inputs, &query.m_outputs}) {
        std::vector<std::string> shuffled = *side;
        for (std::size_t i = shuffled.size(); i > 1; --i) {
            std::swap(
                shuffled[i - 1],
                shuffled[data.ConsumeIntegralInRange<std::size_t>(0, i - 1)]);
        }
        for (std::size_t i = 0; i < side->size(); ++i) {
            names[(*side)[i]] = shuffled[i];
        }
    }
    Case result = query;
    for (Conjunct& conjunct : result.m_conjuncts) {
        conjunct.m_formula = rename(conjunct.m_formula, names);
    }
    return result;
}

// The same query with one conjunct appearing twice. A conjunction is
// idempotent, so the verdict must not move.
Case duplicated(const Case& query, FuzzedDataProvider& data) {
    Case result = query;
    const std::size_t idx = data.ConsumeIntegralInRange<std::size_t>(
        0, result.m_conjuncts.size() - 1);
    result.m_conjuncts.push_back(result.m_conjuncts[idx]);
    return result;
}

Case reordered(const Case& query, FuzzedDataProvider& data) {
    Case result = query;
    for (std::size_t i = result.m_conjuncts.size(); i > 1; --i) {
        std::swap(result.m_conjuncts[i - 1],
                  result.m_conjuncts[data.ConsumeIntegralInRange<std::size_t>(
                      0, i - 1)]);
    }
    return result;
}

// How many cases had a decided variant, and of what verdict, printed every
// k_report_every cases so a run shows it is not all declines.
struct Tally {
    std::size_t m_cases = 0;
    std::size_t m_realizable = 0;
    std::size_t m_unrealizable = 0;
};
constexpr std::size_t k_report_every = 10000;

void count(Tally& tally, bool decided, bool realizable) {
    ++tally.m_cases;
    if (decided) {
        ++(realizable ? tally.m_realizable : tally.m_unrealizable);
    }
    if (tally.m_cases % k_report_every == 0) {
        std::cerr << "symgame fuzzer: " << tally.m_cases << " cases, "
                  << tally.m_realizable << " realizable, "
                  << tally.m_unrealizable << " unrealizable, "
                  << tally.m_cases - tally.m_realizable - tally.m_unrealizable
                  << " declined in every variant\n";
    }
}

const char* name_of(symgame::Verdict verdict) {
    switch (verdict) {
        case symgame::Verdict::Realizable:
            return "REALIZABLE";
        case symgame::Verdict::Unrealizable:
            return "UNREALIZABLE";
        default:
            return "UNSUPPORTED";
    }
}

symgame::Answer run(const Case& query, bool simplify) {
    std::istringstream text(render(query));
    symgame::Options options;
    options.m_simplify = simplify;
    return symgame::decide(text, options);
}

void test_one_input(const std::uint8_t* bytes, std::size_t size) {
    FuzzedDataProvider data(bytes, size);
    const Case query = generate(data);
    if (query.m_conjuncts.empty()) {
        return;
    }
    struct Variant {
        const char* m_name = "";
        Case m_query;
        bool m_simplify = true;
    };
    std::vector<Variant> variants = {{"as generated", query, true}};
    switch (data.ConsumeIntegralInRange<int>(0, 4)) {
        case 0:
            variants.push_back({"no simplifier", query, false});
            break;
        case 1:
            variants.push_back({"reordered", reordered(query, data), true});
            break;
        case 2:
            variants.push_back({"renamed", renamed(query, data), true});
            break;
        case 3:
            variants.push_back({"duplicated", duplicated(query, data), true});
            break;
        default:
            variants.push_back({"repeated", query, true});
            break;
    }
    bool decided = false;
    bool expected = false;
    for (const Variant& variant : variants) {
        const symgame::Answer answer = run(variant.m_query, variant.m_simplify);
        if (answer.m_verdict == symgame::Verdict::Unsupported) {
            continue;
        }
        if (!decided) {
            // Spot is asked only once some variant is decided, which is the
            // expensive half of a case.
            try {
                expected = oracle(query);
            } catch (const std::runtime_error& error) {
                // Spot gives no verdict on a formula needing more than its 32
                // acceptance sets, so the case is skipped.
                if (std::string(error.what())
                        .find("Too many acceptance sets used") ==
                    std::string::npos) {
                    throw;
                }
                return 0;
            }
            decided = true;
        }
        const bool realizable =
            answer.m_verdict == symgame::Verdict::Realizable;
        if (realizable != expected) {
            // Keyed by variant and by the backend's answer, so a run that
            // skips one wrong answer still checks the other direction.
            std::ostringstream report;
            report << "symgame fuzzer: variant '" << variant.m_name
                   << "' answered " << name_of(answer.m_verdict)
                   << ", Spot's synthesis "
                   << (expected ? "REALIZABLE" : "UNREALIZABLE") << "\nquery:\n"
                   << render(variant.m_query) << "original:\n"
                   << render(query)
                   << "whole formula: " << spot::str_psl(whole_formula(query))
                   << "\n";
            fuzz::fail(fuzz::key_from(std::string(variant.m_name) + " " +
                                      name_of(answer.m_verdict)),
                       report.str());
        }
    }
    static Tally tally;
    count(tally, decided, expected);
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* bytes,
                                      std::size_t size) {
    return fuzz::run([&] { test_one_input(bytes, size); });
}
