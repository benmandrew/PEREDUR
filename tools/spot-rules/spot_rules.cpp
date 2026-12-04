#include "spot_rules.hpp"

#include <mutex>
#include <optional>
#include <string>

#include <spot/tl/formula.hh>
#include <spot/tl/nenoform.hh>
#include <spot/tl/parse.hh>
#include <spot/tl/simplify.hh>
#include <spot/tl/unabbrev.hh>

namespace spot_rules {

namespace {

std::mutex& spot_lock() {
    static std::mutex lock;
    return lock;
}

// Created under the lock on first use and never destroyed: its caches hold
// formulae, and Spot's formula store would be torn down around them at exit.
spot::tl_simplifier& simplifier() {
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory): deliberately leaked
    static auto* simp = new spot::tl_simplifier();
    return *simp;
}

}  // namespace

std::optional<bool> syntactic_implication(const std::string& lhs,
                                          const std::string& rhs) {
    const std::scoped_lock guard(spot_lock());
    const spot::parsed_formula left = spot::parse_infix_psl(lhs);
    const spot::parsed_formula right = spot::parse_infix_psl(rhs);
    if (!left.errors.empty() || !right.errors.empty()) {
        return std::nullopt;
    }
    const spot::formula lhs_nnf =
        spot::negative_normal_form(spot::unabbreviate(left.f, "ie"));
    const spot::formula rhs_nnf =
        spot::negative_normal_form(spot::unabbreviate(right.f, "ie"));
    return simplifier().syntactic_implication(lhs_nnf, rhs_nnf);
}

}  // namespace spot_rules
