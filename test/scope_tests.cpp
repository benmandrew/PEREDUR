#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <functional>
#include <future>
#include <iostream>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "filter/implication_check.hpp"
#include "genetic/mutation.hpp"
#include "genetic/random_source.hpp"
#include "ltl_oracle.hpp"
#include "requirement.hpp"
#include "runner/formaliser.hpp"
#include "runner/ltlfilt.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"

namespace {

constexpr std::string_view k_test_suite = "scope";

// Every scope kind, paired with the FRETish clause Requirement::to_string emits
// for it, so a rejected sentence names the scope that produced it.
struct ScopeCase {
    ScopeKind m_kind = ScopeKind::Global;
    const char* m_name = "";
};

const std::vector<ScopeCase>& scope_cases() {
    static const std::vector<ScopeCase> cases = {
        {ScopeKind::Global, "Global"},
        {ScopeKind::In, "In"},
        {ScopeKind::NotIn, "NotIn"},
        {ScopeKind::Before, "Before"},
        {ScopeKind::After, "After"},
        {ScopeKind::OnlyIn, "OnlyIn"},
        {ScopeKind::OnlyBefore, "OnlyBefore"},
        {ScopeKind::OnlyAfter, "OnlyAfter"}};
    return cases;
}

// Tick counts stay at 2. At zero ticks FRET's own output contains the
// degenerate `F[0,-1] ...`, which SPOT will not parse, so those rows cannot be
// cross-checked against the CLI at all; test_scope_zero_ticks_is_unrelaxed
// pins them directly instead.
const std::vector<Timing>& timing_cases() {
    static const std::vector<Timing> timings = {timing::immediately(),
                                                timing::next_timepoint(),
                                                timing::within_ticks(2),
                                                timing::for_ticks(2),
                                                timing::after_ticks(2),
                                                timing::eventually(),
                                                timing::always(),
                                                timing::until(Formula("s")),
                                                timing::before(Formula("s"))};
    return timings;
}

Requirement scoped(const Scope& scope, const Timing& tim,
                   ConditionType condition_type) {
    return Requirement(Formula("c"), Formula("r"), tim, condition_type,
                       /*weakenable=*/true, /*removed=*/false, scope);
}

// A source answering @p draw, reduced modulo each bound, at every call.
RandomSource constant_source(std::size_t draw) {
    return RandomSource(
        [draw](std::size_t upper_bound) { return draw % upper_bound; });
}

Scope make_scope(ScopeKind kind) {
    return kind == ScopeKind::Global ? Scope{} : Scope{kind, "m"};
}

// True when `lhs` implies `rhs`, expressed through ltl_equivalent so this needs
// no second ltlfilt wrapper: a -> b is valid exactly when a & b is equivalent
// to a.
bool ltl_implies(const std::string& lhs, const std::string& rhs) {
    return ltl_equivalent("(" + lhs + ") & (" + rhs + ")", "(" + lhs + ")");
}

// --- The ltlfilt oracle is live --------------------------------------------

// ltl_equivalent reads any ltlfilt failure, a missing binary included, as
// "equivalent", and ltl_implies inherits that, so an equivalence-only
// assertion below would pass vacuously. First in the suite, so a filtered run
// that keeps it fails loudly instead.
TEST(test_oracle_is_live) {
    expect(ltl_equivalent("a", "a"), "oracle: a is equivalent to itself");
    expect(!ltl_equivalent("a", "X(a)"), "oracle: a is not equivalent to X a");
    expect(ltl_implies("G(a)", "a") && !ltl_implies("a", "G(a)"),
           "oracle: G a implies a, and not the converse");
}

// --- The lowering against the vendored FRET formaliser --------------------

// --- Global scope is byte-identical to the pre-scope lowering -------------

// Not merely equivalent: every archived run, every memoisation key and the
// determinism goldens were recorded against these exact strings, so a
// reformatting of the Global path would invalidate all of them at once.
TEST(test_global_scope_lowering_is_unchanged) {
    struct Row {
        Timing m_timing = timing::immediately();
        ConditionType m_type = ConditionType::Continual;
        const char* m_expected = "";
    };
    const std::vector<Row> rows = {
        {timing::immediately(), ConditionType::Continual, "G((c) -> (r))"},
        {timing::next_timepoint(), ConditionType::Continual, "G((c) -> X(r))"},
        {timing::eventually(), ConditionType::Continual, "G((c) -> F(r))"},
        {timing::always(), ConditionType::Continual, "G((c) -> G(r))"},
        {timing::within_ticks(1), ConditionType::Continual,
         "G((c) -> ((r) | X((r))))"},
        {timing::for_ticks(1), ConditionType::Continual,
         "G((c) -> ((r) & X((r))))"},
        {timing::after_ticks(0), ConditionType::Continual,
         "G((c) -> (!(r) & X((r))))"},
        {timing::always(), ConditionType::Trigger,
         "G((!(c) & X(c)) -> X(G(r))) & ((c) -> G(r))"},
        {timing::until(Formula("s")), ConditionType::Continual,
         "G((c) -> ((r) W (s)))"},
        {timing::before(Formula("s")), ConditionType::Continual,
         "G((c) -> ((r) R (!(s))))"},
    };
    for (const Row& row : rows) {
        const Requirement req = scoped(Scope{}, row.m_timing, row.m_type);
        expect(req.m_ltl == row.m_expected,
               std::string("scope: Global lowering moved at ") +
                   to_string(row.m_timing) + "\n  expected: " + row.m_expected +
                   "\n  got:      " + req.m_ltl);
    }
}

TEST(test_global_scope_fretish_is_unchanged) {
    const Requirement req =
        scoped(Scope{}, timing::always(), ConditionType::Continual);
    expect(req.to_string() == "whenever c C shall always satisfy r",
           "scope: Global FRETish moved, got \"" + req.to_string() + "\"");
}

// A bounded obligation falling due at the very timepoint the scope is entered
// has no room to be pre-empted by the boundary, so it is not relaxed. FRET
// agrees but prints the empty range as `F[0,-1] ...`, which SPOT rejects, so
// this is the one family the formaliser cannot arbitrate and it is pinned by
// hand. The fuzzer folds the empty range to false and compares these rows.
TEST(test_scope_zero_ticks_is_unrelaxed) {
    const Requirement within =
        scoped(Scope{ScopeKind::In, "m"}, timing::within_ticks(0),
               ConditionType::Continual);
    const Requirement global_within =
        scoped(Scope{}, timing::within_ticks(0), ConditionType::Continual);
    expect(within.m_ltl.find("R (r)") == std::string::npos,
           "scope: `within 0` under a scope must carry no boundary disjunct");
    expect(global_within.m_ltl == "G((c) -> ((r)))",
           "scope: Global `within 0` must be unchanged, got " +
               global_within.m_ltl);
}

// --- The mutation order table --------------------------------------------

// Re-derives every edge scope_edges claims, so a wrong entry fails here rather
// than surfacing later as a directional mutation that moved the wrong way. The
// non-edges are checked too: a missing edge that actually holds costs the
// search reach, and an edge that does not hold is unsound.
struct Edge {
    ScopeKind m_stronger;
    ScopeKind m_weaker;
};

// The table in src/requirement.cpp, restated independently so that a
// single edit cannot move both.
std::vector<Edge> expected_edges(const Timing& tim, ConditionType ctype) {
    const Edge notin_before{ScopeKind::NotIn, ScopeKind::Before};
    std::vector<Edge> from_global{{ScopeKind::Global, ScopeKind::In},
                                  {ScopeKind::Global, ScopeKind::NotIn},
                                  {ScopeKind::Global, ScopeKind::Before},
                                  {ScopeKind::Global, ScopeKind::After},
                                  notin_before};
    if (std::holds_alternative<timing::Eventually>(tim)) {
        if (ctype == ConditionType::Continual) {
            return {{ScopeKind::Global, ScopeKind::After}, notin_before};
        }
        return {notin_before};
    }
    if (ctype == ConditionType::Continual ||
        std::holds_alternative<timing::Always>(tim)) {
        return from_global;
    }
    return {{ScopeKind::Global, ScopeKind::Before}, notin_before};
}

// One ordered pair of scopes at one (timing, condition type) cell, and whether
// scope_edges claims the edge between them.
struct OrderQuery {
    Implication m_implication;
    std::string m_where;
    bool m_claimed = false;
};

// Queues every ordered pair of scopes at one (timing, condition type) cell, to
// be checked against what scope_edges claims for it. The non-edges are checked
// too: a missing edge that actually holds costs the search reach, and a
// claimed edge that does not hold is unsound.
void collect_order_cell(const Timing& tim, ConditionType ctype,
                        std::vector<OrderQuery>& queries) {
    const std::vector<Edge> edges = expected_edges(tim, ctype);
    const auto claimed = [&edges](ScopeKind from, ScopeKind target) {
        return std::any_of(
            edges.begin(), edges.end(), [from, target](const Edge& edge) {
                return edge.m_stronger == from && edge.m_weaker == target;
            });
    };
    for (const ScopeCase& lhs : scope_cases()) {
        for (const ScopeCase& rhs : scope_cases()) {
            if (lhs.m_kind == rhs.m_kind) {
                continue;
            }
            std::string where(lhs.m_name);
            where += " => ";
            where += rhs.m_name;
            where += " at ";
            where += to_string(tim);
            where +=
                ctype == ConditionType::Trigger ? " / trigger" : " / continual";
            queries.push_back(
                {{scoped(make_scope(lhs.m_kind), tim, ctype).m_ltl,
                  scoped(make_scope(rhs.m_kind), tim, ctype).m_ltl},
                 where,
                 claimed(lhs.m_kind, rhs.m_kind)});
        }
    }
}

// --- Identity ------------------------------------------------------------

TEST(test_scope_is_part_of_requirement_identity) {
    const Requirement global =
        scoped(Scope{}, timing::always(), ConditionType::Continual);
    const Requirement in_mode = scoped(
        Scope{ScopeKind::In, "m"}, timing::always(), ConditionType::Continual);
    const Requirement other_mode = scoped(
        Scope{ScopeKind::In, "n"}, timing::always(), ConditionType::Continual);
    expect(!(global == in_mode),
           "scope: a scoped requirement must not equal an unscoped one");
    expect(!(in_mode == other_mode),
           "scope: two scopes over different modes must not be equal");
    // The fitness cache keys on the specification's hash, so two requirements
    // that differ only in scope must not collide and inherit each other's
    // score.
    expect(
        std::hash<Requirement>{}(global) != std::hash<Requirement>{}(in_mode),
        "scope: the hash must separate a scoped requirement from a global "
        "one");
    expect(std::hash<Requirement>{}(in_mode) !=
               std::hash<Requirement>{}(other_mode),
           "scope: the hash must separate two scopes over different modes");
}

TEST(test_atom_prefix_tags_the_mode) {
    const Requirement req = scoped(Scope{ScopeKind::In, "m"}, timing::always(),
                                   ConditionType::Continual);
    const Requirement tagged = add_atom_prefix(req);
    expect(tagged.m_scope.m_mode == std::string(k_atom_prefix) + "m",
           "scope: add_atom_prefix must tag the mode, got " +
               tagged.m_scope.m_mode);
    expect(tagged.m_ltl.find(std::string(k_atom_prefix) + "m") !=
               std::string::npos,
           "scope: the tagged mode must reach the lowered formula");
    const Requirement stripped = strip_atom_prefix(tagged);
    expect(stripped == req, "scope: strip_atom_prefix must invert the tagging");
}

TEST(test_environment_signals_appends_modes) {
    const Specification without({}, {}, {"a"}, {"b"});
    expect(environment_signals(without) == std::vector<std::string>{"a"},
           "scope: a specification with no modes must keep its input list");
    const Specification with({}, {}, {"a"}, {"b"}, {"m"});
    const std::vector<std::string> expected = {"a", "m"};
    expect(environment_signals(with) == expected,
           "scope: modes must join the environment side of the partition");
    const Specification as_output({}, {}, {"a"}, {"b", "m"}, {"m"});
    expect(environment_signals(as_output) == std::vector<std::string>{"a"},
           "scope: a mode declared as an output must stay off the environment "
           "side");
    const Specification as_input({}, {}, {"a", "m"}, {"b"}, {"m"});
    expect(environment_signals(as_input) == std::vector<std::string>{"a", "m"},
           "scope: a mode declared as an input must appear once");
}

// The load-bearing test for scopes. requirement_to_ltl reimplements FRET's
// scope semantics rather than shelling out to the formaliser per requirement,
// so nothing but a differential check establishes that the reimplementation is
// right. Equivalence rather than string equality, because FRET special-cases
// several rows -- `in m ... always` prints as G(m -> r) where the general form
// expands far larger.
TEST(test_scope_agrees_with_formaliser) {
    RequirementFormaliser formaliser(formaliser_command());
    // Equivalence as an implication each way, so one ltlfilt run decides all.
    std::vector<Implication> implications;
    std::vector<std::string> messages;
    for (const ScopeCase& scope_case : scope_cases()) {
        for (const ConditionType ctype :
             {ConditionType::Trigger, ConditionType::Continual}) {
            for (const Timing& tim : timing_cases()) {
                const Requirement req =
                    scoped(make_scope(scope_case.m_kind), tim, ctype);
                const std::string fretish = req.to_string();
                const std::string cli = formaliser.formalise(fretish);
                std::string where(scope_case.m_name);
                where += " / ";
                where +=
                    ctype == ConditionType::Trigger ? "trigger" : "continual";
                where += " / ";
                where += to_string(tim);
                if (cli.empty()) {
                    std::string rejected = "scope: formaliser CLI rejected \"";
                    rejected += fretish;
                    rejected += "\" (";
                    rejected += where;
                    rejected += ")";
                    fail(rejected);
                }
                std::string message =
                    "scope: lowering disagrees with the FRET formaliser at ";
                message += where;
                message += "\n  FRETish: " + fretish;
                message += "\n  ours:    " + req.m_ltl;
                message += "\n  CLI:     " + cli;
                implications.push_back({req.m_ltl, cli});
                implications.push_back({cli, req.m_ltl});
                messages.push_back(message);
            }
        }
    }
    const std::vector<bool> holds = ltl_implications(implications);
    for (std::size_t idx = 0; idx < messages.size(); ++idx) {
        expect(holds[2 * idx] && holds[(2 * idx) + 1], messages[idx]);
    }
}

// FRET's `never r` loads as `always !r` (test_never_loads_as_always_over_a_
// negated_response), and the paper reads it so under every scope and condition.
// That is a claim about FRET's templates, so only the formaliser can check it:
// its `never` sentence must be equivalent to our `always !r` lowering, which
// test_scope_agrees_with_formaliser ties to FRET's `always`.
TEST(test_never_agrees_with_formaliser) {
    RequirementFormaliser formaliser(formaliser_command());
    std::vector<Implication> implications;
    std::vector<std::string> messages;
    struct ConditionCase {
        ConditionType m_type{};
        const char* m_condition = nullptr;
        const char* m_name = nullptr;
    };
    const std::array<ConditionCase, 3> conditions = {
        ConditionCase{ConditionType::Trigger, "c", "trigger"},
        ConditionCase{ConditionType::Continual, "c", "continual"},
        ConditionCase{ConditionType::Trigger, "true", "no condition"}};
    const std::string always_clause = "shall always satisfy";
    for (const ScopeCase& scope_case : scope_cases()) {
        for (const ConditionCase& cond : conditions) {
            const Scope scope = make_scope(scope_case.m_kind);
            const Requirement positive(Formula(cond.m_condition), Formula("r"),
                                       timing::always(), cond.m_type,
                                       /*weakenable=*/true, /*removed=*/false,
                                       scope);
            const Requirement negated(Formula(cond.m_condition), Formula("!r"),
                                      timing::always(), cond.m_type,
                                      /*weakenable=*/true,
                                      /*removed=*/false, scope);
            std::string fretish = positive.to_string();
            const std::size_t clause_at = fretish.find(always_clause);
            if (clause_at == std::string::npos) {
                fail("scope: no always clause in \"" + fretish + "\"");
            }
            fretish.replace(clause_at, always_clause.size(),
                            "shall never satisfy");
            const std::string cli = formaliser.formalise(fretish);
            std::string where(scope_case.m_name);
            where += " / ";
            where += cond.m_name;
            if (cli.empty()) {
                std::string rejected = "scope: formaliser CLI rejected \"";
                rejected += fretish;
                rejected += "\" (";
                rejected += where;
                rejected += ")";
                fail(rejected);
            }
            std::string message =
                "scope: never r is not always !r in FRET at " + where;
            message += "\n  FRETish: " + fretish;
            message += "\n  ours:    " + negated.m_ltl;
            message += "\n  CLI:     " + cli;
            implications.push_back({negated.m_ltl, cli});
            implications.push_back({cli, negated.m_ltl});
            messages.push_back(message);
        }
    }
    const std::vector<bool> holds = ltl_implications(implications);
    for (std::size_t idx = 0; idx < messages.size(); ++idx) {
        expect(holds[2 * idx] && holds[(2 * idx) + 1], messages[idx]);
    }
}

// SPOT, which the formaliser check above goes through, reads `Xm` as X(m). Our
// own parser, which the fingerprint prefilter evaluates, and black both read it
// as one atom `Xm`, so the lowering must read the same to all of them. The
// atoms our parser finds are the check: anything beyond c, r, s and m is a
// glued operator.
void collect_atoms(const Formula& formula, std::set<std::string>& atoms) {
    if (const std::optional<std::string> name = formula.atom_name()) {
        atoms.insert(*name);
    } else if (const std::optional<Formula> child = formula.unary_child()) {
        collect_atoms(*child, atoms);
    } else if (const auto children = formula.binary_children()) {
        collect_atoms(children->first, atoms);
        collect_atoms(children->second, atoms);
    }
}

TEST(test_scope_lowering_parses_to_its_own_atoms) {
    const std::set<std::string> allowed = {"c", "r", "s", "m", "true"};
    for (const ScopeCase& scope_case : scope_cases()) {
        for (const ConditionType ctype :
             {ConditionType::Trigger, ConditionType::Continual}) {
            for (const Timing& tim : timing_cases()) {
                const Requirement req =
                    scoped(make_scope(scope_case.m_kind), tim, ctype);
                const std::optional<Formula> parsed =
                    Formula::try_parse(req.m_ltl);
                if (!parsed.has_value()) {
                    fail("scope: cannot parse the " +
                         std::string(scope_case.m_name) +
                         " lowering: " + req.m_ltl);
                }
                std::set<std::string> atoms;
                collect_atoms(*parsed, atoms);
                for (const std::string& atom : atoms) {
                    expect(allowed.count(atom) == 1,
                           "scope: the " + std::string(scope_case.m_name) +
                               " lowering parses to a stray atom `" + atom +
                               "`: " + req.m_ltl);
                }
            }
        }
    }
}

// Continual implies Trigger everywhere, which is what makes the condition-type
// arm directional. The converse holds only where the two coincide: at `always`
// under a plain scope, and at `eventually` under an `only` scope, whose
// lowering applies the dual wrapper to the negated body and so moves the
// coinciding cell to the dual timing. The converse is checked too, since a
// cell that stopped being strict would make the arm a no-op there.
TEST(test_condition_type_order_is_pinned) {
    // Per cell, continual => trigger then trigger => continual.
    std::vector<Implication> implications;
    std::vector<std::string> wheres;
    std::vector<bool> coincides;
    for (const ScopeCase& scope_case : scope_cases()) {
        for (const Timing& tim : timing_cases()) {
            const Scope scope = make_scope(scope_case.m_kind);
            const std::string continual =
                scoped(scope, tim, ConditionType::Continual).m_ltl;
            const std::string trigger =
                scoped(scope, tim, ConditionType::Trigger).m_ltl;
            implications.push_back({continual, trigger});
            implications.push_back({trigger, continual});
            wheres.push_back(std::string(scope_case.m_name) + " / " +
                             to_string(tim));
            coincides.push_back(
                is_only_scope(scope_case.m_kind)
                    ? std::holds_alternative<timing::Eventually>(tim)
                    : std::holds_alternative<timing::Always>(tim));
        }
    }
    const std::vector<bool> holds = ltl_implications(implications);
    for (std::size_t idx = 0; idx < wheres.size(); ++idx) {
        expect(
            holds[2 * idx],
            "condition type: continual must imply trigger at " + wheres[idx]);
        expect(holds[(2 * idx) + 1] == coincides[idx],
               std::string("condition type: trigger ") +
                   (coincides[idx] ? "must" : "must not") +
                   " imply continual at " + wheres[idx]);
    }
}

TEST(test_scope_order_is_pinned) {
    // A conjunction stop alongside timing_cases()' atom, since scope_edges
    // reads only the timing's kind and so claims its cells for every stop.
    std::vector<Timing> timings = timing_cases();
    timings.push_back(timing::until(Formula("s & t")));
    timings.push_back(timing::before(Formula("s & t")));
    std::vector<OrderQuery> queries;
    for (const ConditionType ctype :
         {ConditionType::Trigger, ConditionType::Continual}) {
        for (const Timing& tim : timings) {
            collect_order_cell(tim, ctype, queries);
        }
    }
    std::vector<Implication> implications;
    implications.reserve(queries.size());
    for (const OrderQuery& query : queries) {
        implications.push_back(query.m_implication);
    }
    const std::vector<bool> holds = ltl_implications(implications);
    for (std::size_t idx = 0; idx < queries.size(); ++idx) {
        if (queries[idx].m_claimed) {
            expect(holds[idx],
                   "scope_edges claims an edge that does not hold: " +
                       queries[idx].m_where);
        } else {
            expect(!holds[idx], "scope_edges is missing an edge that holds: " +
                                    queries[idx].m_where);
        }
    }
}

// Where the stop timings sit in the timing order, which the timing arm and the
// timing similarity term both rely on. Over the Global continual lowering,
// `until s` has one edge into the other kinds, from Always above it, and
// `before s` has none. Each moves only along its stop, positively in `until`
// and negatively in `before`, and FRET's pairing of the two is not an order
// between them.
TEST(test_stop_timing_order_is_pinned) {
    const auto ltl = [](const Timing& tim) {
        return scoped(Scope{}, tim, ConditionType::Continual).m_ltl;
    };
    const Timing until_s = timing::until(Formula("s"));
    const Timing before_s = timing::before(Formula("s"));
    for (const Timing& tim : timing_cases()) {
        if (timing_stop(tim) != nullptr) {
            continue;
        }
        const std::string where = to_string(tim);
        const bool is_always = std::holds_alternative<timing::Always>(tim);
        expect(ltl_implies(ltl(tim), ltl(until_s)) == is_always,
               "stop order: " + where + (is_always ? " must" : " must not") +
                   " imply until s");
        expect(!ltl_implies(ltl(until_s), ltl(tim)),
               "stop order: until s must not imply " + where);
        expect(!ltl_implies(ltl(tim), ltl(before_s)) &&
                   !ltl_implies(ltl(before_s), ltl(tim)),
               "stop order: before s must be incomparable with " + where);
    }
    const Timing until_either = timing::until(Formula("s | t"));
    const Timing before_either = timing::before(Formula("s | t"));
    expect(ltl_implies(ltl(until_s), ltl(until_either)) &&
               !ltl_implies(ltl(until_either), ltl(until_s)),
           "stop order: until must weaken strictly as its stop weakens");
    expect(ltl_implies(ltl(before_either), ltl(before_s)) &&
               !ltl_implies(ltl(before_s), ltl(before_either)),
           "stop order: before must strengthen strictly as its stop weakens");
    expect(!ltl_implies(ltl(until_s), ltl(before_s)) &&
               !ltl_implies(ltl(before_s), ltl(until_s)),
           "stop order: until s and before s must be incomparable");
    expect(ltl_equivalent(ltl(timing::until(Formula("false"))),
                          ltl(timing::always())),
           "stop order: until false must be equivalent to always");
    expect(ltl_equivalent(ltl(timing::before(Formula("false"))), "true"),
           "stop order: before false must be valid");
}

// Re-derives every edge and non-edge timing_implies claims, in every cell. The
// tick counts reach past the 1 to 3 the order was measured on, since the
// predicate generalises them. One stop throughout: across different stops the
// predicate claims no edge, and some hold.
TEST(test_timing_order_is_pinned) {
    const std::vector<Timing> timings = {timing::immediately(),
                                         timing::next_timepoint(),
                                         timing::within_ticks(1),
                                         timing::within_ticks(2),
                                         timing::within_ticks(4),
                                         timing::for_ticks(1),
                                         timing::for_ticks(2),
                                         timing::for_ticks(4),
                                         timing::after_ticks(0),
                                         timing::after_ticks(1),
                                         timing::after_ticks(3),
                                         timing::eventually(),
                                         timing::always(),
                                         timing::until(Formula("s")),
                                         timing::before(Formula("s"))};
    std::vector<OrderQuery> queries;
    for (const ScopeCase& scope_case : scope_cases()) {
        const Scope scope = make_scope(scope_case.m_kind);
        for (const ConditionType ctype :
             {ConditionType::Trigger, ConditionType::Continual}) {
            for (const Timing& lhs : timings) {
                for (const Timing& rhs : timings) {
                    if (lhs == rhs) {
                        continue;
                    }
                    std::string where = to_string(lhs) + " => ";
                    where += to_string(rhs) + " under ";
                    where += scope_case.m_name;
                    where += ctype == ConditionType::Trigger ? " / trigger"
                                                             : " / continual";
                    queries.push_back(
                        {{scoped(scope, lhs, ctype).m_ltl,
                          scoped(scope, rhs, ctype).m_ltl},
                         where,
                         timing_implies(lhs, rhs, scope_case.m_kind)});
                }
            }
        }
    }
    std::vector<Implication> implications;
    implications.reserve(queries.size());
    for (const OrderQuery& query : queries) {
        implications.push_back(query.m_implication);
    }
    const std::vector<bool> holds = ltl_implications(implications);
    for (std::size_t idx = 0; idx < queries.size(); ++idx) {
        if (queries[idx].m_claimed) {
            expect(holds[idx],
                   "timing_implies claims an edge that does not hold: " +
                       queries[idx].m_where);
        } else {
            expect(!holds[idx],
                   "timing_implies is missing an edge that holds: " +
                       queries[idx].m_where);
        }
    }
}

// Queues, for each start and direction under @p scope_case, the implication
// every move of the timing arm away from that start claims.
void collect_timing_moves(const ScopeCase& scope_case,
                          const std::vector<Timing>& starts,
                          const std::vector<Timing>& pool,
                          std::vector<Implication>& implications,
                          std::vector<std::string>& wheres) {
    const Scope scope = make_scope(scope_case.m_kind);
    for (const Timing& start : starts) {
        for (const Direction direction :
             {Direction::Weaken, Direction::Strengthen}) {
            for (std::size_t draw = 0; draw < 6; ++draw) {
                const Timing mutated =
                    mutate_timing(start, direction, scope_case.m_kind, pool,
                                  constant_source(draw));
                if (mutated == start) {
                    continue;
                }
                const std::string from =
                    scoped(scope, start, ConditionType::Continual).m_ltl;
                const std::string into =
                    scoped(scope, mutated, ConditionType::Continual).m_ltl;
                const bool weaken = direction == Direction::Weaken;
                implications.push_back(weaken ? Implication{from, into}
                                              : Implication{into, from});
                std::string where = weaken ? "weakening " : "strengthening ";
                where += to_string(start) + " to " + to_string(mutated);
                where += " under ";
                where += scope_case.m_name;
                wheres.push_back(where);
            }
        }
    }
}

// The timing arm moves in its direction under every scope, which before the
// scope reached it held only under Global and After. Each fallback draw from
// 0 to 5 reaches every branch of the two operators, and the pool donates to
// both extremes.
TEST(test_timing_mutation_moves_in_direction_under_every_scope) {
    const std::vector<Timing> pool = {
        timing::within_ticks(3), timing::after_ticks(2), timing::immediately(),
        timing::next_timepoint(), timing::until(Formula("s"))};
    std::vector<Timing> starts = timing_cases();
    starts.push_back(timing::within_ticks(1));
    starts.push_back(timing::for_ticks(1));
    std::vector<Implication> implications;
    std::vector<std::string> wheres;
    for (const ScopeCase& scope_case : scope_cases()) {
        collect_timing_moves(scope_case, starts, pool, implications, wheres);
    }
    const std::vector<bool> holds = ltl_implications(implications);
    for (std::size_t idx = 0; idx < wheres.size(); ++idx) {
        expect(holds[idx],
               "timing mutation moved the wrong way: " + wheres[idx]);
    }
    // Without this the loop above passes on an arm that never moves.
    expect(!wheres.empty(), "timing mutation: no draw moved any timing");
}

// --- Structural requirement implication -----------------------------------

// The pools a requirement_implies sweep combines, one per field.
struct ImpliesPools {
    std::vector<Formula> m_conditions;
    std::vector<Formula> m_responses;
    std::vector<Timing> m_timings;
    std::vector<Scope> m_scopes;
};

// What a sweep found: the pairs asked, the implications SPOT finds among
// them, the pairs the rules prove, and each pair on which the two disagree.
struct ImpliesSweep {
    std::size_t m_asked = 0;
    std::size_t m_spot = 0;
    std::size_t m_proved = 0;
    std::vector<std::string> m_unsound;
    std::vector<std::string> m_missed;
};

// ltl_implications over @p queries in batches across threads, since one
// ltlfilt run is capped at a minute.
std::vector<bool> ltl_implications_batched(
    const std::vector<Implication>& queries) {
    constexpr std::size_t k_batch = 4000;
    std::vector<std::future<std::vector<bool>>> batches;
    for (std::size_t start = 0; start < queries.size(); start += k_batch) {
        const std::size_t end = std::min(start + k_batch, queries.size());
        std::vector<Implication> batch(
            queries.begin() + static_cast<std::ptrdiff_t>(start),
            queries.begin() + static_cast<std::ptrdiff_t>(end));
        batches.push_back(
            std::async(std::launch::async, ltl_implications, std::move(batch)));
    }
    std::vector<bool> holds;
    holds.reserve(queries.size());
    for (auto& batch : batches) {
        const std::vector<bool> part = batch.get();
        holds.insert(holds.end(), part.begin(), part.end());
    }
    return holds;
}

// Every `stride`th requirement of the pools' product against every
// requirement at most `max_apart` fields away, each pair sent to SPOT.
ImpliesSweep sweep_requirement_implies(const ImpliesPools& pools,
                                       std::size_t stride, int max_apart) {
    using Index = std::array<std::size_t, 5>;
    const std::array<std::size_t, 5> radix = {
        pools.m_conditions.size(), pools.m_responses.size(),
        pools.m_timings.size(), 2, pools.m_scopes.size()};
    std::size_t n_combinations = 1;
    for (const std::size_t size : radix) {
        n_combinations *= size;
    }
    std::vector<Index> all;
    std::vector<Requirement> requirements;
    for (std::size_t code = 0; code < n_combinations; ++code) {
        std::size_t rest = code;
        Index idx{};
        for (std::size_t field = radix.size(); field-- > 0;) {
            idx[field] = rest % radix[field];
            rest /= radix[field];
        }
        all.push_back(idx);
        requirements.emplace_back(
            pools.m_conditions[idx[0]], pools.m_responses[idx[1]],
            pools.m_timings[idx[2]],
            idx[3] == 0 ? ConditionType::Continual : ConditionType::Trigger,
            /*weakenable=*/true, /*removed=*/false, pools.m_scopes[idx[4]]);
    }
    std::vector<std::pair<std::size_t, std::size_t>> pairs;
    for (std::size_t i = 0; i < all.size(); i += stride) {
        for (std::size_t j = 0; j < all.size(); ++j) {
            int apart = 0;
            for (std::size_t field = 0; field < radix.size(); ++field) {
                apart += static_cast<int>(all[i][field] != all[j][field]);
            }
            if (apart != 0 && apart <= max_apart) {
                pairs.emplace_back(i, j);
            }
        }
    }
    std::vector<Implication> queries;
    queries.reserve(pairs.size());
    for (const auto& pair : pairs) {
        queries.push_back(
            {requirements[pair.first].m_ltl, requirements[pair.second].m_ltl});
    }
    const std::vector<bool> holds = ltl_implications_batched(queries);
    ImpliesSweep result;
    result.m_asked = pairs.size();
    for (std::size_t k = 0; k < pairs.size(); ++k) {
        const Requirement& stronger = requirements[pairs[k].first];
        const Requirement& weaker = requirements[pairs[k].second];
        const bool proved = requirement_implies(stronger, weaker);
        result.m_spot += static_cast<std::size_t>(holds[k]);
        result.m_proved += static_cast<std::size_t>(proved);
        if (proved != holds[k]) {
            (proved ? result.m_unsound : result.m_missed)
                .push_back(stronger.to_string() + " => " + weaker.to_string());
        }
    }
    return result;
}

std::string first_of(const std::vector<std::string>& pairs) {
    return pairs.empty() ? std::string("none") : pairs.front();
}

// Every pair requirement_implies proves must hold under SPOT, and every
// implication SPOT finds the rules must prove. The pools give each field an
// implication chain and an incomparable value, and a second mode so that
// scope edges must keep theirs. A sample of requirements is paired with every
// requirement one or two fields away, which is where a rule chain has the
// most room to go wrong while staying short.
TEST(test_requirement_implies_is_sound) {
    const ImpliesPools pools = {
        {Formula("a"), Formula("a & b"), Formula("a | b")},
        {Formula("x"), Formula("x | y"), Formula("x & y")},
        {timing::immediately(), timing::next_timepoint(),
         timing::within_ticks(2), timing::within_ticks(3), timing::for_ticks(2),
         timing::after_ticks(1), timing::eventually(), timing::always(),
         timing::until(Formula("s")), timing::until(Formula("s | t")),
         timing::before(Formula("s")), timing::before(Formula("s | t"))},
        {Scope{}, Scope{ScopeKind::In, "m"}, Scope{ScopeKind::NotIn, "m"},
         Scope{ScopeKind::Before, "m"}, Scope{ScopeKind::After, "m"},
         Scope{ScopeKind::OnlyIn, "m"}, Scope{ScopeKind::OnlyAfter, "m"},
         Scope{ScopeKind::In, "n"}}};
    const ImpliesSweep result = sweep_requirement_implies(pools, 11, 2);
    expect(result.m_unsound.empty(),
           "requirement_implies proved " +
               std::to_string(result.m_unsound.size()) +
               " non-implications, first " + first_of(result.m_unsound));
    expect(result.m_missed.empty(), "requirement_implies missed " +
                                        std::to_string(result.m_missed.size()) +
                                        " implications, first " +
                                        first_of(result.m_missed));
    expect(result.m_proved > 0 && result.m_proved < result.m_asked,
           "requirement_implies: the sample must prove some pairs, not all");
}

// Opt-in, since it takes minutes: `peredur_tests requirement_implies_sweep`.
// Wider pools than the test above, with an unrelated atom in each
// propositional field, every timing kind at several tick counts, every scope
// kind at two modes, and pairs up to three fields apart. The misses it
// records are the rules' known incompleteness.
TEST_IN("requirement_implies_sweep", test_requirement_implies_wide_sweep) {
    ImpliesPools pools = {
        {Formula("a"), Formula("a & b"), Formula("a | b"), Formula("c")},
        {Formula("x"), Formula("x | y"), Formula("x & y"), Formula("z")},
        {timing::immediately(), timing::next_timepoint(),
         timing::within_ticks(1), timing::within_ticks(2),
         timing::within_ticks(3), timing::for_ticks(1), timing::for_ticks(2),
         timing::for_ticks(3), timing::after_ticks(0), timing::after_ticks(1),
         timing::after_ticks(2), timing::eventually(), timing::always(),
         timing::until(Formula("s")), timing::until(Formula("s | t")),
         timing::before(Formula("s")), timing::before(Formula("s | t"))},
        {Scope{}}};
    for (const ScopeKind kind :
         {ScopeKind::In, ScopeKind::NotIn, ScopeKind::Before, ScopeKind::After,
          ScopeKind::OnlyIn, ScopeKind::OnlyBefore, ScopeKind::OnlyAfter}) {
        pools.m_scopes.push_back(Scope{kind, "m"});
        pools.m_scopes.push_back(Scope{kind, "n"});
    }
    const ImpliesSweep result = sweep_requirement_implies(pools, 97, 3);
    std::cerr << "requirement_implies sweep: " << result.m_asked << " asked, "
              << result.m_spot << " SPOT implications, " << result.m_proved
              << " proved, " << result.m_missed.size() << " missed\n";
    if (std::getenv("PEREDUR_SWEEP_MISSES") != nullptr) {
        for (const std::string& miss : result.m_missed) {
            std::cerr << "missed: " << miss << '\n';
        }
    }
    expect(result.m_unsound.empty(),
           "requirement_implies proved " +
               std::to_string(result.m_unsound.size()) +
               " non-implications, first " + first_of(result.m_unsound));
    // Each known miss moves the response with a cross step between two
    // `after` timings, where the response alone moves at neither end. A change
    // in the count means the rules changed: update it and the figures in
    // docs/dev/performance.md.
    expect(result.m_missed.size() == 6,
           "requirement_implies sweep: expected 6 misses, found " +
               std::to_string(result.m_missed.size()) + ", first " +
               first_of(result.m_missed));
}

// One pair that moves every field at once, and needs its scope moved before
// its condition type: Global to In holds for a continual `within`, and not
// for a triggered one.
TEST(test_requirement_implies_chains_every_field) {
    const Requirement tight(Formula("a"), Formula("x"), timing::within_ticks(2),
                            ConditionType::Continual);
    const Requirement loose(Formula("a & b"), Formula("x | y"),
                            timing::within_ticks(3), ConditionType::Trigger,
                            /*weakenable=*/true, /*removed=*/false,
                            Scope{ScopeKind::In, "m"});
    expect(requirement_implies(tight, loose),
           "requirement_implies: the five-field chain must be proved");
    expect(ltl_implications({{tight.m_ltl, loose.m_ltl}}).front(),
           "requirement_implies: the five-field chain must hold");
    expect(!requirement_implies(loose, tight),
           "requirement_implies: the converse must not be proved");
}

// A plain timing whose pattern clashes with an only timing's implies it,
// though neither one-field middle state does: `immediately` against `after 1`
// from global into only in, and `after 1` against `always` from not in into
// only in at one mode. Global into only in under a trigger is refused, since
// only in reads the body at later entries the trigger does not reach.
TEST(test_requirement_implies_crosses_into_an_only_scope) {
    const auto make = [](Timing timing, ConditionType ctype, Scope scope) {
        return Requirement(Formula("a"), Formula("x"), std::move(timing), ctype,
                           /*weakenable=*/true, /*removed=*/false,
                           std::move(scope));
    };
    const Scope only_in_m{ScopeKind::OnlyIn, "m"};
    const std::vector<std::pair<Requirement, Requirement>> proved = {
        {make(timing::immediately(), ConditionType::Continual, Scope{}),
         make(timing::after_ticks(1), ConditionType::Continual, only_in_m)},
        {make(timing::after_ticks(1), ConditionType::Trigger, Scope{}),
         make(timing::always(), ConditionType::Trigger,
              Scope{ScopeKind::OnlyAfter, "m"})},
        {make(timing::after_ticks(1), ConditionType::Trigger,
              Scope{ScopeKind::NotIn, "m"}),
         make(timing::always(), ConditionType::Trigger, only_in_m)}};
    std::vector<Implication> queries;
    for (const auto& [stronger, weaker] : proved) {
        expect(requirement_implies(stronger, weaker),
               "requirement_implies: a clash into an only scope: " +
                   stronger.to_string() + " => " + weaker.to_string());
        queries.push_back({stronger.m_ltl, weaker.m_ltl});
    }
    for (const bool holds : ltl_implications(queries)) {
        expect(holds, "requirement_implies: a clash pair must hold");
    }
    const Requirement trigger =
        make(timing::immediately(), ConditionType::Trigger, Scope{});
    const Requirement only =
        make(timing::after_ticks(1), ConditionType::Trigger, only_in_m);
    expect(!requirement_implies(trigger, only),
           "requirement_implies: a global trigger must not cross into only in");
    expect(!ltl_implications({{trigger.m_ltl, only.m_ltl}}).front(),
           "requirement_implies: a global trigger into only in must fail");
}

// Where a trigger coincides with its continual form, `always` under a plain
// scope and `eventually` under an only one, its condition is antitone. Away
// from those cells only an equivalent condition is proved.
TEST(test_requirement_implies_trigger_condition_at_coincidence) {
    const auto upon = [](const char* condition, Timing timing, Scope scope) {
        return Requirement(Formula(condition), Formula("x"), std::move(timing),
                           ConditionType::Trigger, /*weakenable=*/true,
                           /*removed=*/false, std::move(scope));
    };
    const Scope in_m{ScopeKind::In, "m"};
    const Scope only_after_m{ScopeKind::OnlyAfter, "m"};
    const std::vector<std::pair<Requirement, Requirement>> proved = {
        {upon("a", timing::always(), in_m),
         upon("a & b", timing::always(), in_m)},
        {upon("a", timing::eventually(), only_after_m),
         upon("a & b", timing::eventually(), only_after_m)},
        {upon("a", timing::eventually(), only_after_m),
         upon("a & b", timing::immediately(), only_after_m)}};
    std::vector<Implication> queries;
    for (const auto& [stronger, weaker] : proved) {
        expect(requirement_implies(stronger, weaker),
               "requirement_implies: trigger condition at a coincidence: " +
                   stronger.to_string() + " => " + weaker.to_string());
        queries.push_back({stronger.m_ltl, weaker.m_ltl});
    }
    for (const bool holds : ltl_implications(queries)) {
        expect(holds, "requirement_implies: a coincidence pair must hold");
    }
    expect(!requirement_implies(upon("a", timing::eventually(), in_m),
                                upon("a & b", timing::eventually(), in_m)),
           "requirement_implies: a trigger condition away from a "
           "coincidence must stay unproved");
}

// Replaces every occurrence of @p target in @p text with @p replacement.
std::string replace_all(std::string text, const std::string& target,
                        const std::string& replacement) {
    for (std::size_t at = text.find(target); at != std::string::npos;
         at = text.find(target, at + replacement.size())) {
        text.replace(at, target.size(), replacement);
    }
    return text;
}

// A formula mode lowers to the bare-mode lowering with the formula, bracketed,
// in place of the mode. The bare mode `zmode` occurs in no other atom, so a
// plain text replacement is exact.
TEST(test_formula_mode_lowering_substitutes_the_formula) {
    const std::string formula = canonical_mode("p | (q & !r)");
    for (const ScopeCase& scope_case : scope_cases()) {
        if (scope_case.m_kind == ScopeKind::Global) {
            continue;
        }
        for (const Timing& timing : timing_cases()) {
            for (const ConditionType ctype :
                 {ConditionType::Trigger, ConditionType::Continual}) {
                const auto lower = [&](const std::string& mode) {
                    return Requirement(Formula("c"), Formula("x"), timing,
                                       ctype, /*weakenable=*/true,
                                       /*removed=*/false,
                                       Scope{scope_case.m_kind, mode});
                };
                const Requirement bare = lower("zmode");
                const Requirement over_formula = lower(formula);
                expect(over_formula.m_ltl == replace_all(bare.m_ltl, "zmode",
                                                         "(" + formula + ")"),
                       std::string("scope: a formula mode must lower as the "
                                   "bare mode with the formula substituted, "
                                   "under ") +
                           scope_case.m_name + ": " + over_formula.m_ltl);
            }
        }
    }
}

// FRET's grammar takes only a name after `in`, and spells the scope over a
// condition with `while`. A formula mode therefore prints with `while` under
// In, NotIn and OnlyIn, and the formaliser must read every sentence and agree
// with the lowering, as test_scope_agrees_with_formaliser checks bare modes.
TEST(test_formula_mode_agrees_with_formaliser) {
    const std::string formula = canonical_mode("p | (q & !r)");
    const Requirement in_scope(Formula("c"), Formula("x"), timing::always(),
                               ConditionType::Continual, /*weakenable=*/true,
                               /*removed=*/false,
                               Scope{ScopeKind::In, formula});
    expect(in_scope.to_string().rfind("while ((p) | ", 0) == 0,
           "scope: a formula mode under In must print with `while`, got " +
               in_scope.to_string());
    RequirementFormaliser formaliser(formaliser_command());
    std::vector<Implication> implications;
    std::vector<std::string> messages;
    for (const ScopeCase& scope_case : scope_cases()) {
        if (scope_case.m_kind == ScopeKind::Global) {
            continue;
        }
        for (const ConditionType ctype :
             {ConditionType::Trigger, ConditionType::Continual}) {
            for (const Timing& tim : timing_cases()) {
                const Requirement req =
                    scoped(Scope{scope_case.m_kind, formula}, tim, ctype);
                const std::string fretish = req.to_string();
                const std::string cli = formaliser.formalise(fretish);
                if (cli.empty()) {
                    fail("scope: formaliser CLI rejected \"" + fretish + "\"");
                }
                implications.push_back({req.m_ltl, cli});
                implications.push_back({cli, req.m_ltl});
                std::string message =
                    "scope: a formula-mode lowering disagrees with the FRET "
                    "formaliser";
                message += "\n  FRETish: " + fretish;
                message += "\n  ours:    " + req.m_ltl;
                message += "\n  CLI:     " + cli;
                messages.push_back(message);
            }
        }
    }
    const std::vector<bool> holds = ltl_implications(implications);
    for (std::size_t idx = 0; idx < messages.size(); ++idx) {
        expect(holds[2 * idx] && holds[(2 * idx) + 1], messages[idx]);
    }
}

TEST(test_atom_prefix_reaches_formula_mode_atoms) {
    const Requirement req(Formula("c"), Formula("x"), timing::always(),
                          ConditionType::Continual, /*weakenable=*/true,
                          /*removed=*/false,
                          Scope{ScopeKind::In, canonical_mode("p | !q")});
    const Requirement tagged = add_atom_prefix(req);
    const std::string prefix(k_atom_prefix);
    expect(
        tagged.m_scope.m_mode == "(" + prefix + "p) | (!(" + prefix + "q))",
        "scope: add_atom_prefix must tag every atom of a formula mode, got " +
            tagged.m_scope.m_mode);
    expect(scope_mode_atoms(tagged.m_scope) ==
               std::vector<std::string>{prefix + "p", prefix + "q"},
           "scope: the tagged formula mode must name the tagged atoms");
    expect(strip_atom_prefix(tagged) == req,
           "scope: strip_atom_prefix must invert the tagging of a formula "
           "mode");
}

TEST(test_bare_mode_is_unchanged_by_canonical_mode) {
    for (const char* mode : {"m", "standby_mode", "Grant"}) {
        expect(
            is_bare_mode(mode) && canonical_mode(mode) == mode,
            std::string("scope: a bare mode must keep its spelling: ") + mode);
        expect(scope_mode_atoms(Scope{ScopeKind::In, mode}) ==
                   std::vector<std::string>{mode},
               std::string("scope: a bare mode is its own one atom: ") + mode);
    }
    expect(!is_bare_mode("a | b") && !is_bare_mode(""),
           "scope: a formula and the empty string are not bare modes");
}
}  // namespace
