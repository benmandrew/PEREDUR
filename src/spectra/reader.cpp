// Reads a Spectra file into the six TLSF sections under the strict GR(1)
// semantics. Ported from the Python importer of #358; docs/dev/spectra.md
// gives the mapping and its justification.

#include "spectra/reader.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "spectra/ast.hpp"
#include "spectra/edits.hpp"
#include "spectra/formulas.hpp"
#include "spectra/lowering.hpp"

namespace spectra {

namespace {

using internal::ConstraintKind;
using internal::Expr;
using internal::Fid;
using internal::Lowering;

// A PREV nested deeper than this is refused.
constexpr int k_max_prev_depth = 4;

enum SectionIndex : std::uint8_t {
    k_initially,
    k_preset,
    k_require,
    k_assume,
    k_assert,
    k_guarantee,
};

constexpr std::array<const char*, k_n_sections> k_section_names = {
    "initially", "preset", "require", "assume", "assert", "guarantee"};

std::array<tlsf::Section*, k_n_sections> sections_of(
    tlsf::Specification& spec) {
    return {&spec.m_initially, &spec.m_preset, &spec.m_require,
            &spec.m_assume,    &spec.m_assert, &spec.m_guarantee};
}

enum class Class : std::uint8_t { Initial, Safety, Liveness };

std::size_t section_for(bool assumption, Class cls) {
    switch (cls) {
        case Class::Initial:
            return assumption ? k_initially : k_preset;
        case Class::Safety:
            return assumption ? k_require : k_assert;
        case Class::Liveness:
            break;
    }
    return assumption ? k_assume : k_guarantee;
}

struct Part {
    Class m_class = Class::Safety;
    Formula m_formula;
};

Formula globally(const Formula& arg) {
    return Formula::make_unary(Formula::Kind::Globally, arg);
}

Formula eventually(const Formula& arg) {
    return Formula::make_unary(Formula::Kind::Eventually, arg);
}

Formula negation(const Formula& arg) {
    return Formula::make_unary(Formula::Kind::Not, arg);
}

Formula both(const Formula& lhs, const Formula& rhs) {
    return Formula::make_binary(Formula::Kind::And, lhs, rhs);
}

// The library patterns the reader lowers, with the LTL each one's doc comment
// in SYNTECH17/patterns/DwyerPatterns.spectra gives, arguments in call order.
// The monitor of each accepts exactly that LTL (checked with
// `autfilt --equivalent-to` when the Python importer was written). The name
// pRespondsToS reads backwards: s responds to p.
struct LibraryPattern {
    const char* m_name;
    std::size_t m_arity;
    Formula (*m_ltl)(const std::vector<Formula>& args);
};

const std::array<LibraryPattern, 5>& library() {
    static const std::array<LibraryPattern, 5> k_library = {{
        {"pRespondsToS", 2,
         [](const std::vector<Formula>& args) {
             return globally(Formula::make_binary(
                 Formula::Kind::Implies, args[0], eventually(args[1])));
         }},
        {"pHolds_afterQuntilR", 3,
         [](const std::vector<Formula>& args) {
             return globally(Formula::make_binary(
                 Formula::Kind::Implies, both(args[1], negation(args[2])),
                 Formula::make_binary(Formula::Kind::WeakUntil, args[0],
                                      args[2])));
         }},
        {"pBecomesTrue_betweenQandR", 3,
         [](const std::vector<Formula>& args) {
             const Formula not_r = negation(args[2]);
             return globally(Formula::make_binary(
                 Formula::Kind::Implies,
                 both(both(args[1], not_r), eventually(args[2])),
                 Formula::make_binary(Formula::Kind::Until, not_r,
                                      both(args[0], not_r))));
         }},
        {"notP_globally", 1,
         [](const std::vector<Formula>& args) {
             return globally(negation(args[0]));
         }},
        {"notP_beforeR", 2,
         [](const std::vector<Formula>& args) {
             return Formula::make_binary(
                 Formula::Kind::Or,
                 Formula::make_binary(Formula::Kind::Until, negation(args[0]),
                                      args[1]),
                 negation(eventually(args[1])));
         }},
    }};
    return k_library;
}

const LibraryPattern* library_pattern(const std::string& name) {
    for (const LibraryPattern& pattern : library()) {
        if (name == pattern.m_name) {
            return &pattern;
        }
    }
    return nullptr;
}

// The one local pattern read, declared verbatim by 14 SYNTECH15 files and
// three forklift files. Its body equals `G(trigger -> F response)`:
// `responded` starts true, falls on a trigger without a response, and rises
// on a response, so it holds infinitely often exactly when every trigger is
// answered then or later (checked with Spot when the Python importer was
// written).
constexpr const char* k_responds_to_text = R"(
pattern respondsTo(trigger, response) {
  var boolean responded;
  responded;
  G (next(responded) iff (response or responded and !trigger));
  GF (responded);
}
)";

// Each local pattern as the library pattern it equals.
internal::PatternTable local_patterns(const internal::File& file) {
    static const internal::Pattern k_responds_to =
        internal::parse_file(k_responds_to_text).m_patterns.front();
    internal::PatternTable out;
    for (const internal::Pattern& pattern : file.m_patterns) {
        if (!internal::same_pattern_shape(pattern, k_responds_to)) {
            throw Unsupported("local pattern " + pattern.m_name);
        }
        out.emplace(pattern.m_name, "pRespondsToS");
    }
    return out;
}

class Importer {
   public:
    Importer(const internal::File& file, Lowering& low)
        : m_file(file), m_low(low), m_f(low.m_f) {}

    void run(Reading& out);

   private:
    const internal::File& m_file;
    Lowering& m_low;
    internal::Formulas& m_f;
    Reading* m_out = nullptr;
    std::uint32_t m_last_group = 0;

    void add(bool assumption, Class cls, const Formula& formula,
             const std::string& name, bool locked, std::uint32_t group = 0) {
        const std::size_t section = section_for(assumption, cls);
        tlsf::Section* entries = sections_of(m_out->m_spec)[section];
        entries->emplace_back(formula, false, locked);
        entries->back().m_group = group;
        m_out->m_names[section].push_back(name);
    }

    // Adds the parts of one constraint, under a fresh group when there are
    // several, so that the vacuity checks judge them as the one constraint
    // they came from (tlsf::SectionEntry::m_group).
    void add_parts(bool assumption, const std::vector<Part>& parts,
                   const std::string& name, bool locked) {
        const std::uint32_t group = parts.size() > 1 ? ++m_last_group : 0;
        for (const Part& part : parts) {
            add(assumption, part.m_class, part.m_formula, name, locked, group);
        }
    }

    Fid eval_bool(const Expr& expr, int step) {
        return Lowering::boolean(m_low.eval(expr, step, internal::Env{}));
    }

    std::vector<Part> lower_constraint(ConstraintKind kind, const Expr& expr,
                                       bool assumption);
    std::vector<Part> unshifted_assumption(const Expr& expr,
                                           const std::vector<Fid>& prefix,
                                           const std::set<std::string>& system);
    Formula import_pattern(const Expr& call);
    void add_past_definitions();
};

bool meets(const std::set<std::string>& lhs, const std::set<std::string>& rhs) {
    return std::any_of(lhs.begin(), lhs.end(), [&rhs](const std::string& name) {
        return rhs.count(name) != 0;
    });
}

// An initial, safety or justice constraint as parts, with PREV shifted away.
// A safety constraint `G phi` holding PREV becomes the initial parts `phi@t`
// for t below the PREV depth and the safety part `phi@depth`. Of a safety
// assumption, an initial part that reads a system variable is dropped: an
// initial assumption reads environment variables only, and Spectra skips that
// instance. A safety assumption whose shifted part would read a system
// variable after the current step is not shifted (unshifted_assumption).
std::vector<Part> Importer::lower_constraint(ConstraintKind kind,
                                             const Expr& expr,
                                             bool assumption) {
    if (kind == ConstraintKind::Ini) {
        const Fid body = eval_bool(expr, 0);
        if (body == m_f.top()) {
            return {};
        }
        return {{Class::Initial, m_f.render(body)}};
    }
    int depth = 0;
    Fid body = m_f.top();
    for (;; ++depth) {
        if (depth > k_max_prev_depth) {
            throw Unsupported("PREV nested deeper than " +
                              std::to_string(k_max_prev_depth));
        }
        m_low.m_prev_underflow = false;
        body = eval_bool(expr, depth);
        if (!m_low.m_prev_underflow) {
            break;
        }
    }
    if (kind == ConstraintKind::Justice) {
        if (body == m_f.top()) {
            return {};
        }
        return {{Class::Liveness, globally(eventually(m_f.render(body)))}};
    }
    std::vector<Fid> prefix;
    prefix.reserve(static_cast<std::size_t>(std::max(depth, 0)));
    for (int step = 0; step < depth; ++step) {
        prefix.push_back(eval_bool(expr, step));
    }
    if (assumption) {
        const std::set<std::string> system = m_low.system_atoms();
        const auto timed = m_f.timed_atoms(body);
        const bool reads_system_later = std::any_of(
            timed.begin(), timed.end(), [&system](const auto& atom) {
                return system.count(atom.first) != 0 && atom.second > 0;
            });
        if (depth > 0 && reads_system_later) {
            return unshifted_assumption(expr, prefix, system);
        }
        prefix.erase(std::remove_if(prefix.begin(), prefix.end(),
                                    [this, &system](Fid part) {
                                        return meets(m_f.atoms(part), system);
                                    }),
                     prefix.end());
    }
    std::vector<Part> parts;
    for (const Fid part : prefix) {
        if (part != m_f.top()) {
            parts.push_back({Class::Initial, m_f.render(part)});
        }
    }
    if (body != m_f.top()) {
        parts.push_back({Class::Safety, m_f.render(body)});
    }
    return parts;
}

// A safety assumption holding PREV, as one REQUIRE part with each PREV read
// from a fresh input (Lowering::prev_atom). Shifted, the part would read a
// system variable one step on, so a system move that breaks it would release
// ASSERT one step early: on the move into that state, which Spectra still
// checks. A step t below the PREV depth whose instance `phi@t` reads a system
// variable is still exempt, as when shifted, through the inputs for
// PREV^j(true), which mark step j on.
std::vector<Part> Importer::unshifted_assumption(
    const Expr& expr, const std::vector<Fid>& prefix,
    const std::set<std::string>& system) {
    m_low.m_prev_atoms_mode = true;
    Fid body = m_f.top();
    std::vector<Fid> exempt;
    try {
        body = eval_bool(expr, 0);
        const auto from_step = [this](std::size_t steps) {
            Fid value = m_f.top();
            for (std::size_t j = 0; j < steps; ++j) {
                value = m_f.atom(m_low.prev_atom(value));
            }
            return value;
        };
        for (std::size_t step = 0; step < prefix.size(); ++step) {
            if (meets(m_f.atoms(prefix[step]), system)) {
                exempt.push_back(
                    m_f.conj({from_step(step), m_f.neg(from_step(step + 1))}));
            }
        }
    } catch (...) {
        m_low.m_prev_atoms_mode = false;
        throw;
    }
    m_low.m_prev_atoms_mode = false;
    exempt.insert(exempt.begin(), body);
    body = m_f.disj(exempt);
    if (body == m_f.top()) {
        return {};
    }
    return {{Class::Safety, m_f.render(body)}};
}

// The LTL of a pattern call, read as the library pattern it names or, for a
// local pattern, the one its body equals. PREV in an argument reads a fresh
// input defined as PREV of its operand, false at time 0.
Formula Importer::import_pattern(const Expr& call) {
    const auto local = m_low.m_local_patterns.find(call.m_name);
    const LibraryPattern* pattern = library_pattern(
        local != m_low.m_local_patterns.end() ? local->second : call.m_name);
    if (pattern == nullptr) {
        throw Unsupported("library pattern " + call.m_name);
    }
    if (call.m_args.size() != pattern->m_arity) {
        throw std::invalid_argument(call.m_name + " takes " +
                                    std::to_string(pattern->m_arity) +
                                    " arguments");
    }
    std::vector<Formula> args;
    m_low.m_prev_atoms_mode = true;
    try {
        for (const internal::ExprPtr& arg : call.m_args) {
            args.push_back(m_f.render(eval_bool(*arg, 0)));
        }
    } catch (...) {
        m_low.m_prev_atoms_mode = false;
        throw;
    }
    m_low.m_prev_atoms_mode = false;
    return pattern->m_ltl(args);
}

// The assumptions defining each past atom: INITIALLY `!p`, and REQUIRE
// `X p <-> e` for `PREV(e)` or `X p <-> (b | (a & p))` for `a SINCE b`. The
// atom is an input, so the environment must keep it true to the past to meet
// the assumptions, and always can, since its next value depends on the
// current state alone.
void Importer::add_past_definitions() {
    const auto define = [this](const std::string& name, Fid next_value) {
        const std::string label = "past:" + name;
        add(true, Class::Initial, m_f.render(m_f.neg(m_f.atom(name))), label,
            true);
        add(true, Class::Safety,
            m_f.render(m_f.iff(m_f.atom(name, 1), next_value)), label, true);
    };
    const auto prev_atoms = m_low.m_prev_atoms;
    for (const auto& [at_zero, name] : prev_atoms) {
        define(name, at_zero);
    }
    const auto since_atoms = m_low.m_since_atoms;
    for (const auto& [a_zero, b_zero, name] : since_atoms) {
        define(name, m_f.disj({b_zero, m_f.conj({a_zero, m_f.atom(name)})}));
    }
}

void Importer::run(Reading& out) {
    m_out = &out;
    tlsf::Specification& spec = out.m_spec;
    for (const internal::VarInfo& var : m_low.m_vars) {
        auto& signals = var.m_kind == "env" ? spec.m_inputs : spec.m_outputs;
        for (const auto& atoms : var.m_cells) {
            signals.insert(signals.end(), atoms.begin(), atoms.end());
        }
        // Every code decodes as a value, so no domain constraint is needed.
        // A system variable keeps one in ASSERT all the same: the system can
        // always pick the value's first code, and ltlsynt runs slower without
        // it (ConvoyCar_ConvoyCarSpec_85: 14 s against 21 s). An env one is
        // left out, since an env move to an unused code at t+1 broke REQUIRE
        // only after the guarantees owed at t had read it.
        if (var.m_kind != "env") {
            if (const std::optional<Fid> domain =
                    m_low.domain_constraint(var)) {
                add(false, Class::Safety, m_f.render(*domain),
                    "domain:" + var.m_name, true);
            }
        }
    }
    for (const internal::Monitor& monitor : m_file.m_monitors) {
        for (const internal::KindedExpr& body : monitor.m_constraints) {
            if (body.m_kind == ConstraintKind::Justice) {
                throw std::invalid_argument("justice in monitor " +
                                            monitor.m_name);
            }
            add_parts(false, lower_constraint(body.m_kind, *body.m_expr, false),
                      "monitor:" + monitor.m_name, true);
        }
    }
    for (const internal::Constraint& constraint : m_file.m_constraints) {
        const Expr& expr = *constraint.m_body.m_expr;
        // `G p(...)` occurs on pattern calls in SYNTECH17 and Spectra accepts
        // it; G of a G-formula is the formula itself.
        if (constraint.m_body.m_kind != ConstraintKind::Justice &&
            expr.m_op == Expr::Op::Call && m_low.is_pattern(expr.m_name)) {
            add(constraint.m_assumption, Class::Liveness, import_pattern(expr),
                constraint.m_name, false);
            continue;
        }
        add_parts(constraint.m_assumption,
                  lower_constraint(constraint.m_body.m_kind, expr,
                                   constraint.m_assumption),
                  constraint.m_name, false);
    }
    add_past_definitions();
    for (const auto& [at_zero, name] : m_low.m_prev_atoms) {
        spec.m_inputs.push_back(name);
    }
    for (const auto& [a_zero, b_zero, name] : m_low.m_since_atoms) {
        spec.m_inputs.push_back(name);
    }
}

std::optional<Formula> abstract_state(const Formula::Subtree& node,
                                      std::size_t steps) {
    switch (node.kind()) {
        case Formula::Kind::Atom: {
            const std::string& name = *node.atom_name();
            if (steps == 0 || name == "true" || name == "false") {
                return Formula::make_atom(name);
            }
            return Formula::make_atom(name + "__x" + std::to_string(steps));
        }
        case Formula::Kind::Next:
            return abstract_state(node.child(), steps + 1);
        case Formula::Kind::Not: {
            std::optional<Formula> child = abstract_state(node.child(), steps);
            if (!child.has_value()) {
                return std::nullopt;
            }
            return Formula::make_unary(Formula::Kind::Not, *child);
        }
        case Formula::Kind::And:
        case Formula::Kind::Or:
        case Formula::Kind::Implies:
        case Formula::Kind::Iff: {
            std::optional<Formula> left = abstract_state(node.left(), steps);
            std::optional<Formula> right = abstract_state(node.right(), steps);
            if (!left.has_value() || !right.has_value()) {
                return std::nullopt;
            }
            return Formula::make_binary(node.kind(), *left, *right);
        }
        default:
            return std::nullopt;
    }
}

}  // namespace

std::optional<Formula> state_abstraction(const Formula& formula) {
    const Formula::Subtree root = formula.root();
    if (root.kind() == Formula::Kind::Globally) {
        return abstract_state(root.child(), 0);
    }
    return abstract_state(root, 0);
}

Reading read(const std::string& text, const std::string& title) {
    return internal::read_parsed(internal::parse_file(text), title);
}

Reading internal::read_parsed(const internal::File& file,
                              const std::string& title) {
    for (const std::string& path : file.m_imports) {
        const std::string library = "DwyerPatterns.spectra";
        if (path.size() < library.size() ||
            path.compare(path.size() - library.size(), library.size(),
                         library) != 0) {
            throw Unsupported("import " + path);
        }
    }
    Lowering low(file);
    low.m_local_patterns = local_patterns(file);
    Reading out;
    out.m_spec.m_title = title;
    out.m_spec.m_description = "Spectra module " +
                               (file.m_name.empty() ? title : file.m_name) +
                               ", read by PEREDUR's Spectra reader";
    out.m_spec.m_semantics = tlsf::Semantics::MealyStrict;
    out.m_spec.m_target = "Mealy";
    Importer(file, low).run(out);
    return out;
}

std::vector<std::string> drop_valid(Reading& reading,
                                    const SatisfiabilityOracle& satisfiable) {
    std::vector<std::string> dropped;
    const auto sections = sections_of(reading.m_spec);
    for (std::size_t section = 0; section < k_n_sections; ++section) {
        tlsf::Section& entries = *sections[section];
        std::vector<std::string>& names = reading.m_names[section];
        tlsf::Section kept_entries;
        std::vector<std::string> kept_names;
        for (std::size_t i = 0; i < entries.size(); ++i) {
            const Formula& formula = entries[i].m_formula;
            const bool invariant = section == k_require || section == k_assert;
            std::optional<Formula> query = state_abstraction(formula);
            if (!query.has_value()) {
                query = invariant ? globally(formula) : formula;
            }
            if (satisfiable(negation(*query)) == std::optional<bool>(false)) {
                dropped.push_back(std::string(k_section_names[section]) + ":" +
                                  (names[i].empty()
                                       ? "#" + std::to_string(i + 1)
                                       : names[i]));
                continue;
            }
            kept_entries.push_back(entries[i]);
            kept_names.push_back(names[i]);
        }
        entries = std::move(kept_entries);
        names = std::move(kept_names);
    }
    return dropped;
}

}  // namespace spectra
