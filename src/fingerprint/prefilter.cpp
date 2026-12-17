#include "fingerprint/prefilter.hpp"

#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "bounded_async.hpp"
#include "filter/implication.hpp"
#include "filter/implication_check.hpp"
#include "formula_key.hpp"
#include "profile.hpp"
#include "runner/black.hpp"
#include "thread_pool.hpp"

namespace fingerprint::prefilter {

namespace {

// Process-wide, so the streaming filter, which redraws its table over the
// maximal set at every batch, asks black once per specification. A timeout
// is remembered as no model, or every batch would spend the budget again.
class ModelMemo {
   public:
    std::optional<std::optional<LassoModel>> find(const std::string& key) {
        const std::scoped_lock lock(m_mutex);
        const auto found = m_models.find(key);
        if (found == m_models.end()) {
            return std::nullopt;
        }
        return found->second;
    }

    // The first insertion under a key wins and is returned, so two spellings
    // of one formula read one model whichever black answered first.
    std::optional<LassoModel> insert(const std::string& key,
                                     const std::optional<LassoModel>& model) {
        const std::scoped_lock lock(m_mutex);
        return m_models.try_emplace(key, model).first->second;
    }

    // Every entry, ordered by key, so a saved file does not depend on the
    // order the calls finished in.
    std::map<std::string, std::optional<LassoModel>> snapshot() {
        const std::scoped_lock lock(m_mutex);
        return {m_models.begin(), m_models.end()};
    }

   private:
    std::mutex m_mutex;
    std::unordered_map<std::string, std::optional<LassoModel>> m_models;
};

ModelMemo& model_memo() {
    static ModelMemo memo;
    return memo;
}

// One model per lowering, in order. The misses are solved in parallel and
// stored in index order, so which spelling's model a shared key keeps does not
// depend on which black call finished first. No `RandomSource` is touched.
std::vector<std::optional<LassoModel>> models_of(
    const std::vector<std::string>& lowerings, TaskPriority priority) {
    std::vector<std::optional<LassoModel>> models(lowerings.size());
    std::vector<std::size_t> misses;
    for (std::size_t idx = 0; idx < lowerings.size(); ++idx) {
        std::optional<std::optional<LassoModel>> known =
            model_memo().find(formula_key::canonical(lowerings[idx]));
        if (known.has_value()) {
            models[idx] = std::move(*known);
        } else {
            misses.push_back(idx);
        }
    }
    std::vector<std::optional<LassoModel>> solved(misses.size());
    run_bounded_async(
        misses.size(), dispatch_window(),
        [&lowerings, &misses](std::size_t slot) {
            return [&formula = lowerings[misses[slot]]] {
                return black_model(formula, k_model_budget);
            };
        },
        [&solved](std::size_t slot, std::optional<LassoModel> model) {
            solved[slot] = std::move(model);
        },
        {}, priority);
    for (std::size_t slot = 0; slot < misses.size(); ++slot) {
        const std::size_t idx = misses[slot];
        models[idx] = model_memo().insert(
            formula_key::canonical(lowerings[idx]), solved[slot]);
    }
    return models;
}

// The formulas whose bits make up a fingerprint, per order. Under
// Implication it is the whole lowering, so a word refutes `a -> b` where `a`
// accepts it and `b` does not. Under Pair it is `!A` then `G`: a word in
// `A_b & !A_a` sets a `!A` bit of `a` that `b` lacks, and one in `G_a & !G_b`
// sets a `G` bit of `a` that `b` lacks, so the one test, a bit of `a` absent
// from `b`, refutes either side. The models are of the formulas the refuting
// words satisfy: the whole lowering, or each side.
struct Lowered {
    std::vector<std::string> bits;
    std::vector<std::string> models;
};

template <typename Spec>
Lowered lowered(const Spec& spec, ImplicationOrder order) {
    if (order == ImplicationOrder::Implication) {
        std::string whole = spec.to_ltl();
        return {{whole}, {whole}};
    }
    std::string assumptions = spec.assumption_ltl();
    std::string guarantees = spec.guarantee_ltl();
    return {{"!(" + assumptions + ")", guarantees},
            {std::move(assumptions), std::move(guarantees)}};
}

// The live conjunction of @p section, as `tlsf_spec_implies` phrases each
// section's query.
std::string section_conjunction(const tlsf::Section& section) {
    std::vector<std::string> rendered;
    for (const Formula& formula : tlsf::live_formulae(section)) {
        rendered.push_back(formula.to_string());
    }
    return side_conjunction(rendered);
}

// Under Pair, a bit per section: each assumption section negated, as `!A` is
// above, then each guarantee section. The models stay one per side.
Lowered lowered(const tlsf::Specification& spec, ImplicationOrder order) {
    if (order == ImplicationOrder::Implication) {
        std::string whole = spec.to_ltl();
        return {{whole}, {whole}};
    }
    Lowered out;
    for (const tlsf::Section* section : tlsf::assumption_sections_of(spec)) {
        out.bits.push_back("!(" + section_conjunction(*section) + ")");
    }
    for (const tlsf::Section* section : tlsf::guarantee_sections_of(spec)) {
        out.bits.push_back(section_conjunction(*section));
    }
    out.models = {spec.assumption_ltl(), spec.guarantee_ltl()};
    return out;
}

// The bits each formula has already been given, process-wide. The streaming
// filter redraws its table over the whole maximal set at every batch, and
// without this re-parsed and re-evaluated every member on every word each
// time. A word's bit depends on the formula and the word alone, so a stored
// bit is the one a fresh evaluation would give. The sampled words are fixed by
// the family (the signals and the number of sides); a model word is named by
// its model formula's canonical key, whose stored string lives as long as the
// process, since the model memo gives that key one model and so one word.
class BitsMemo {
   public:
    struct Bits {
        std::optional<std::vector<bool>> sampled;
        std::unordered_map<const std::string*, bool> model;
    };

    std::optional<std::vector<bool>> sampled(const std::string& key) {
        const std::scoped_lock lock(m_mutex);
        const auto found = m_bits.find(key);
        return found == m_bits.end() ? std::nullopt : found->second.sampled;
    }

    void store_sampled(const std::string& key, const std::vector<bool>& bits) {
        const std::scoped_lock lock(m_mutex);
        Bits& stored = m_bits[key];
        if (!stored.sampled.has_value()) {
            stored.sampled = bits;
        }
    }

    // The stored bit of each word in @p words, or nullopt where none is.
    std::vector<std::optional<bool>> model(
        const std::string& key, const std::vector<const std::string*>& words) {
        std::vector<std::optional<bool>> bits(words.size());
        const std::scoped_lock lock(m_mutex);
        const auto found = m_bits.find(key);
        if (found == m_bits.end()) {
            return bits;
        }
        for (std::size_t idx = 0; idx < words.size(); ++idx) {
            const auto bit = found->second.model.find(words[idx]);
            if (bit != found->second.model.end()) {
                bits[idx] = bit->second;
            }
        }
        return bits;
    }

    void store_model(const std::string& key,
                     const std::vector<const std::string*>& words,
                     const std::vector<bool>& bits) {
        assert(words.size() == bits.size());
        const std::scoped_lock lock(m_mutex);
        Bits& stored = m_bits[key];
        for (std::size_t idx = 0; idx < words.size(); ++idx) {
            stored.model.emplace(words[idx], bits[idx]);
        }
    }

   private:
    std::mutex m_mutex;
    std::unordered_map<std::string, Bits> m_bits;
};

BitsMemo& bits_memo() {
    static BitsMemo memo;
    return memo;
}

std::string bits_key(const std::string& family, const std::string& formula) {
    return family + "\x1e" + formula;
}

// The bits of each formula in @p formulas over the sampled words, formula by
// formula. @p sampled draws the words, and runs only if a formula is new.
template <typename Draw>
std::vector<bool> sampled_bits(const std::vector<std::string>& formulas,
                               const std::string& family, Draw& sampled) {
    std::vector<bool> bits;
    for (const std::string& formula : formulas) {
        const std::string key = bits_key(family, formula);
        std::optional<std::vector<bool>> part = bits_memo().sampled(key);
        if (!part.has_value()) {
            part = fingerprint_of(formula, sampled());
            bits_memo().store_sampled(key, *part);
        }
        bits.insert(bits.end(), part->begin(), part->end());
    }
    return bits;
}

// The bits of each formula in @p formulas over @p words, formula by formula,
// where @p names names each word for the memo.
std::vector<bool> model_bits(const std::vector<std::string>& formulas,
                             const std::string& family,
                             const std::vector<LassoWord>& words,
                             const std::vector<const std::string*>& names) {
    std::vector<bool> bits;
    for (const std::string& formula : formulas) {
        const std::string key = bits_key(family, formula);
        const std::vector<std::optional<bool>> known =
            bits_memo().model(key, names);
        std::vector<bool> part(words.size(), false);
        std::vector<std::size_t> missing;
        std::vector<LassoWord> missing_words;
        std::vector<const std::string*> missing_names;
        for (std::size_t idx = 0; idx < words.size(); ++idx) {
            const std::optional<bool>& bit = known[idx];
            if (bit.has_value()) {
                part[idx] = *bit;
            } else {
                missing.push_back(idx);
                missing_words.push_back(words[idx]);
                missing_names.push_back(names[idx]);
            }
        }
        if (!missing.empty()) {
            const std::vector<bool> evaluated =
                fingerprint_of(formula, missing_words);
            bits_memo().store_model(key, missing_names, evaluated);
            for (std::size_t slot = 0; slot < missing.size(); ++slot) {
                part[missing[slot]] = evaluated[slot];
            }
        }
        bits.insert(bits.end(), part.begin(), part.end());
    }
    return bits;
}

// The three front ends differ only in where the signals and the lowering come
// from, and all have to draw from one word set, so the walk is written once.
// Under Pair each word yields a bit per side, so half as many words are
// sampled: the sampled region keeps its `k_sampled_elements` and the cost of
// evaluating it stays the same.
template <typename Spec, typename Signals>
std::vector<PackedFingerprint> fingerprints_over(
    const std::vector<Spec>& specs, Signals signals_of, ImplicationOrder order,
    TaskPriority priority, const std::vector<bool>& model_of) {
    PEREDUR_PROFILE_SCOPE("prefilter/fingerprints");
    assert(model_of.empty() || model_of.size() == specs.size());
    if (specs.empty()) {
        return {};
    }
    const std::vector<std::string> signals = signals_of(specs.front());
    if (signals.empty()) {
        return {};
    }
    std::vector<Lowered> lowerings;
    lowerings.reserve(specs.size());
    for (const Spec& spec : specs) {
        lowerings.push_back(lowered(spec, order));
    }
    const std::size_t n_sides = lowerings.front().bits.size();
    std::string family = std::to_string(n_sides);
    for (const std::string& signal : signals) {
        family += "\x1f" + signal;
    }
    // The sampled bits first, which also proves every lowering reparses
    // before black is asked about any of them: a memoised formula parsed when
    // it was stored.
    std::optional<std::vector<LassoWord>> sampled;
    const auto draw = [&]() -> const std::vector<LassoWord>& {
        if (!sampled.has_value()) {
            sampled = sample_words(signals, k_words / n_sides, k_seed,
                                   k_max_prefix, k_max_cycle);
        }
        return *sampled;
    };
    std::vector<PackedFingerprint> prints;
    prints.reserve(specs.size());
    for (const Lowered& lowering : lowerings) {
        try {
            prints.push_back(pack(sampled_bits(lowering.bits, family, draw)));
        } catch (const std::exception&) {
            return {};
        }
    }
    assert(prints.front().size() == k_sampled_elements);

    std::vector<std::string> model_formulas;
    for (std::size_t idx = 0; idx < lowerings.size(); ++idx) {
        if (model_of.empty() || model_of[idx]) {
            model_formulas.insert(model_formulas.end(),
                                  lowerings[idx].models.begin(),
                                  lowerings[idx].models.end());
        }
    }
    std::vector<LassoWord> model_words;
    std::vector<const std::string*> model_names;
    const std::vector<std::optional<LassoModel>> models =
        models_of(model_formulas, priority);
    for (std::size_t idx = 0; idx < models.size(); ++idx) {
        const std::optional<LassoModel>& model = models[idx];
        if (!model.has_value()) {
            continue;
        }
        std::optional<LassoWord> word = word_of_model(*model, signals);
        if (word.has_value()) {
            model_words.push_back(std::move(*word));
            model_names.push_back(&formula_key::canonical(model_formulas[idx]));
        }
    }
    ImplicationFilterStats::n_model_words.fetch_add(model_words.size(),
                                                    std::memory_order_relaxed);
    if (model_words.empty()) {
        return prints;
    }
    for (std::size_t idx = 0; idx < specs.size(); ++idx) {
        // Every lowering already parsed above, so this cannot throw.
        const PackedFingerprint tail = pack(
            model_bits(lowerings[idx].bits, family, model_words, model_names));
        prints[idx].insert(prints[idx].end(), tail.begin(), tail.end());
    }
    return prints;
}

}  // namespace

std::optional<LassoWord> word_of_model(
    const LassoModel& model, const std::vector<std::string>& signals) {
    const std::size_t n_states = model.m_states.size();
    if (n_states == 0 || n_states > k_max_positions ||
        model.m_loop >= n_states) {
        return std::nullopt;
    }
    LassoWord word;
    word.m_loop_start = model.m_loop;
    word.m_n_positions = n_states;
    for (const std::string& signal : signals) {
        word.m_signal_masks.emplace(signal, 0);
    }
    for (std::size_t pos = 0; pos < n_states; ++pos) {
        for (const auto& [atom, holds] : model.m_states[pos]) {
            word.m_signal_masks[atom] |= holds ? std::uint64_t{1} << pos : 0;
        }
    }
    return word;
}

namespace {

std::vector<std::string> signals_of(const tlsf::Specification& spec) {
    std::vector<std::string> signals = spec.m_inputs;
    signals.insert(signals.end(), spec.m_outputs.begin(), spec.m_outputs.end());
    return signals;
}

std::vector<std::string> signals_of(const Specification& spec) {
    std::vector<std::string> signals = environment_signals(spec);
    signals.insert(signals.end(), spec.m_out_atoms.begin(),
                   spec.m_out_atoms.end());
    return signals;
}

std::vector<std::string> signals_of(const psp::Specification& spec) {
    std::vector<std::string> signals = spec.m_in_atoms;
    signals.insert(signals.end(), spec.m_out_atoms.begin(),
                   spec.m_out_atoms.end());
    return signals;
}

template <typename Spec>
std::vector<std::string> pool_signals(const std::vector<Spec>& specs) {
    return specs.empty() ? std::vector<std::string>{}
                         : signals_of(specs.front());
}

template <typename Spec>
std::vector<std::vector<std::string>> bit_formulas_of(
    const std::vector<Spec>& specs, ImplicationOrder order) {
    std::vector<std::vector<std::string>> formulas;
    formulas.reserve(specs.size());
    for (const Spec& spec : specs) {
        formulas.push_back(lowered(spec, order).bits);
    }
    return formulas;
}

// A word's identity, for keeping each word once.
std::string word_key(const LassoWord& word,
                     const std::vector<std::string>& signals) {
    std::string key = std::to_string(word.m_loop_start) + "/" +
                      std::to_string(word.m_n_positions);
    for (const std::string& signal : signals) {
        const auto found = word.m_signal_masks.find(signal);
        key += "/" + std::to_string(found == word.m_signal_masks.end()
                                        ? 0
                                        : found->second);
    }
    return key;
}

}  // namespace

std::vector<PackedFingerprint> fingerprints_of(
    const std::vector<tlsf::Specification>& specs, ImplicationOrder order,
    TaskPriority priority, const std::vector<bool>& model_of) {
    return fingerprints_over(
        specs, [](const tlsf::Specification& spec) { return signals_of(spec); },
        order, priority, model_of);
}

std::vector<PackedFingerprint> fingerprints_of(
    const std::vector<Specification>& specs, ImplicationOrder order,
    TaskPriority priority, const std::vector<bool>& model_of) {
    return fingerprints_over(
        specs, [](const Specification& spec) { return signals_of(spec); },
        order, priority, model_of);
}

std::vector<PackedFingerprint> fingerprints_of(
    const std::vector<psp::Specification>& specs, ImplicationOrder order,
    TaskPriority priority, const std::vector<bool>& model_of) {
    return fingerprints_over(
        specs, [](const psp::Specification& spec) { return signals_of(spec); },
        order, priority, model_of);
}

// One distinct bit formula and its bits on the first `n_words` words, packed
// as a fingerprint is. A formula that does not parse refutes nothing.
struct CounterexamplePool::BitFormula {
    std::optional<ParsedFormula> parsed;
    std::mutex mutex;
    PackedFingerprint bits;
    std::size_t n_words = 0;
};

CounterexamplePool::CounterexamplePool(
    const std::vector<tlsf::Specification>& specs, ImplicationOrder order,
    std::chrono::nanoseconds min_query)
    : m_signals(pool_signals(specs)), m_min_query(min_query) {
    index(bit_formulas_of(specs, order));
}

CounterexamplePool::CounterexamplePool(const std::vector<Specification>& specs,
                                       ImplicationOrder order,
                                       std::chrono::nanoseconds min_query)
    : m_signals(pool_signals(specs)), m_min_query(min_query) {
    index(bit_formulas_of(specs, order));
}

CounterexamplePool::CounterexamplePool(
    const std::vector<psp::Specification>& specs, ImplicationOrder order,
    std::chrono::nanoseconds min_query)
    : m_signals(pool_signals(specs)), m_min_query(min_query) {
    index(bit_formulas_of(specs, order));
}

CounterexamplePool::~CounterexamplePool() = default;

void CounterexamplePool::index(
    const std::vector<std::vector<std::string>>& bit_formulas) {
    std::unordered_map<std::string, std::size_t> position_of;
    m_slots.reserve(bit_formulas.size());
    for (const std::vector<std::string>& formulas : bit_formulas) {
        std::vector<std::size_t> slots;
        slots.reserve(formulas.size());
        for (const std::string& formula : formulas) {
            const auto [found, added] =
                position_of.try_emplace(formula, m_formulas.size());
            if (added) {
                auto entry = std::make_unique<BitFormula>();
                try {
                    entry->parsed.emplace(formula);
                } catch (const std::exception&) {
                    entry->parsed.reset();
                }
                m_formulas.push_back(std::move(entry));
            }
            slots.push_back(found->second);
        }
        m_slots.push_back(std::move(slots));
    }
}

void CounterexamplePool::satisfiable(const std::string& counterexample,
                                     std::chrono::nanoseconds elapsed) {
    if (m_signals.empty() || elapsed < m_min_query) {
        return;
    }
    // Keyed on the exact query: canonicalising a whole implication query
    // costs a parse, and the queries that recur, between the cuts of one
    // `maximal-curves` run through `load_models`, recur spelled the same.
    std::optional<LassoModel> model;
    if (std::optional<std::optional<LassoModel>> known =
            model_memo().find(counterexample)) {
        model = std::move(*known);
    } else {
        try {
            model = model_memo().insert(
                counterexample, black_model(counterexample, k_model_budget));
        } catch (const std::exception&) {
            return;
        }
    }
    if (!model.has_value()) {
        return;
    }
    std::optional<LassoWord> word = word_of_model(*model, m_signals);
    if (!word.has_value()) {
        return;
    }
    std::string key = word_key(*word, m_signals);
    const std::unique_lock lock(m_words_mutex);
    if (m_word_keys.insert(std::move(key)).second) {
        m_words.push_back(std::make_unique<const LassoWord>(std::move(*word)));
        ImplicationFilterStats::n_counterexample_words.fetch_add(
            1, std::memory_order_relaxed);
    }
}

std::size_t CounterexamplePool::word_count() const {
    const std::shared_lock lock(m_words_mutex);
    return m_words.size();
}

// Called with @p formula's mutex held.
void CounterexamplePool::extend(BitFormula& formula, std::size_t n_words) {
    if (formula.n_words >= n_words || !formula.parsed.has_value()) {
        return;
    }
    std::vector<const LassoWord*> fresh;
    {
        const std::shared_lock lock(m_words_mutex);
        fresh.reserve(n_words - formula.n_words);
        for (std::size_t idx = formula.n_words; idx < n_words; ++idx) {
            fresh.push_back(m_words[idx].get());
        }
    }
    const std::vector<bool> bits = formula.parsed->evaluate(fresh);
    formula.bits.resize((n_words + 63) / 64, 0);
    for (std::size_t slot = 0; slot < bits.size(); ++slot) {
        if (bits[slot]) {
            const std::size_t idx = formula.n_words + slot;
            formula.bits[idx / 64] |= std::uint64_t{1} << (idx % 64);
        }
    }
    formula.n_words = n_words;
}

bool CounterexamplePool::refutes(std::size_t lhs, std::size_t rhs) {
    const std::size_t n_kept = word_count();
    if (n_kept == 0 || m_slots.empty()) {
        return false;
    }
    assert(lhs < m_slots.size() && rhs < m_slots.size());
    for (std::size_t bit = 0; bit < m_slots[lhs].size(); ++bit) {
        const std::size_t lhs_formula = m_slots[lhs][bit];
        const std::size_t rhs_formula = m_slots[rhs][bit];
        if (lhs_formula == rhs_formula) {
            continue;
        }
        BitFormula& lhs_bits = *m_formulas[lhs_formula];
        BitFormula& rhs_bits = *m_formulas[rhs_formula];
        const std::scoped_lock lock(lhs_bits.mutex, rhs_bits.mutex);
        extend(lhs_bits, n_kept);
        extend(rhs_bits, n_kept);
        if (!lhs_bits.parsed.has_value() || !rhs_bits.parsed.has_value()) {
            continue;
        }
        // Another task may have extended either past n_kept; the words past
        // it are tested on a later pair.
        const std::size_t elements = (n_kept + 63) / 64;
        for (std::size_t element = 0; element < elements; ++element) {
            const std::uint64_t mask =
                element + 1 < elements || n_kept % 64 == 0
                    ? ~std::uint64_t{0}
                    : (std::uint64_t{1} << (n_kept % 64)) - 1;
            if ((lhs_bits.bits[element] & ~rhs_bits.bits[element] & mask) !=
                0) {
                ImplicationFilterStats::n_counterexample_refuted.fetch_add(
                    1, std::memory_order_relaxed);
                return true;
            }
        }
    }
    return false;
}

namespace {

constexpr int k_model_file_format = 1;

nlohmann::json model_to_json(const LassoModel& model) {
    nlohmann::json states = nlohmann::json::array();
    for (const auto& state : model.m_states) {
        nlohmann::json values = nlohmann::json::object();
        for (const auto& [atom, holds] : state) {
            values[atom] = holds;
        }
        states.push_back(std::move(values));
    }
    return {{"loop", model.m_loop}, {"states", std::move(states)}};
}

// Nullopt where @p entry is not a model `model_to_json` writes.
std::optional<LassoModel> model_from_json(const nlohmann::json& entry) {
    const auto loop = entry.find("loop");
    const auto states = entry.find("states");
    if (loop == entry.end() || !loop->is_number_unsigned() ||
        states == entry.end() || !states->is_array() || states->empty()) {
        return std::nullopt;
    }
    LassoModel model;
    model.m_loop = loop->get<std::size_t>();
    for (const nlohmann::json& state : *states) {
        if (!state.is_object()) {
            return std::nullopt;
        }
        std::unordered_map<std::string, bool> values;
        for (const auto& [atom, holds] : state.items()) {
            if (!holds.is_boolean()) {
                return std::nullopt;
            }
            values.emplace(atom, holds.get<bool>());
        }
        model.m_states.push_back(std::move(values));
    }
    if (model.m_loop >= model.m_states.size()) {
        return std::nullopt;
    }
    return model;
}

}  // namespace

std::size_t load_models(const std::filesystem::path& path) {
    std::ifstream file(path);
    if (!file) {
        return 0;
    }
    const nlohmann::json parsed =
        nlohmann::json::parse(file, nullptr, /*allow_exceptions=*/false);
    if (parsed.is_discarded() || !parsed.is_object() ||
        parsed.value("format", 0) != k_model_file_format ||
        parsed.value("budget_ms", std::int64_t{0}) != k_model_budget.count()) {
        return 0;
    }
    const auto models = parsed.find("models");
    if (models == parsed.end() || !models->is_array()) {
        return 0;
    }
    std::size_t loaded = 0;
    for (const nlohmann::json& entry : *models) {
        if (!entry.is_array() || entry.size() != 2 || !entry[0].is_string()) {
            continue;
        }
        std::optional<LassoModel> model;
        if (!entry[1].is_null()) {
            model = model_from_json(entry[1]);
            if (!model.has_value()) {
                continue;
            }
        }
        model_memo().insert(entry[0].get<std::string>(), model);
        ++loaded;
    }
    return loaded;
}

std::optional<std::size_t> save_models(const std::filesystem::path& path) {
    nlohmann::json models = nlohmann::json::array();
    for (const auto& [key, model] : model_memo().snapshot()) {
        models.push_back(nlohmann::json::array(
            {key, model.has_value() ? model_to_json(*model) : nullptr}));
    }
    const std::size_t n_models = models.size();
    const nlohmann::json document = {{"format", k_model_file_format},
                                     {"budget_ms", k_model_budget.count()},
                                     {"models", std::move(models)}};
    // A name of this process's own, so that a reader, or a second writer,
    // only ever sees a whole file.
    std::filesystem::path temp = path;
    temp += ".tmp." + std::to_string(getpid());
    {
        std::ofstream file(temp, std::ios::trunc);
        file << document.dump() << "\n";
        if (!file.flush()) {
            std::error_code ignored;
            std::filesystem::remove(temp, ignored);
            return std::nullopt;
        }
    }
    std::error_code error;
    std::filesystem::rename(temp, path, error);
    if (error) {
        std::filesystem::remove(temp, error);
        return std::nullopt;
    }
    return n_models;
}

bool refuted_by_model_alone(const PackedFingerprint& lhs,
                            const PackedFingerprint& rhs) {
    assert(lhs.size() == rhs.size());
    const std::size_t sampled = std::min(lhs.size(), k_sampled_elements);
    for (std::size_t element = 0; element < sampled; ++element) {
        if ((lhs[element] & ~rhs[element]) != 0) {
            return false;
        }
    }
    for (std::size_t element = sampled; element < lhs.size(); ++element) {
        if ((lhs[element] & ~rhs[element]) != 0) {
            return true;
        }
    }
    return false;
}

}  // namespace fingerprint::prefilter
