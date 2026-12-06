#include "fingerprint/prefilter.hpp"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "bounded_async.hpp"
#include "filter/implication.hpp"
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

std::vector<PackedFingerprint> fingerprints_of(
    const std::vector<tlsf::Specification>& specs, ImplicationOrder order,
    TaskPriority priority, const std::vector<bool>& model_of) {
    return fingerprints_over(
        specs,
        [](const tlsf::Specification& spec) {
            std::vector<std::string> signals = spec.m_inputs;
            signals.insert(signals.end(), spec.m_outputs.begin(),
                           spec.m_outputs.end());
            return signals;
        },
        order, priority, model_of);
}

std::vector<PackedFingerprint> fingerprints_of(
    const std::vector<Specification>& specs, ImplicationOrder order,
    TaskPriority priority, const std::vector<bool>& model_of) {
    return fingerprints_over(
        specs,
        [](const Specification& spec) {
            std::vector<std::string> signals = environment_signals(spec);
            signals.insert(signals.end(), spec.m_out_atoms.begin(),
                           spec.m_out_atoms.end());
            return signals;
        },
        order, priority, model_of);
}

std::vector<PackedFingerprint> fingerprints_of(
    const std::vector<psp::Specification>& specs, ImplicationOrder order,
    TaskPriority priority, const std::vector<bool>& model_of) {
    return fingerprints_over(
        specs,
        [](const psp::Specification& spec) {
            std::vector<std::string> signals = spec.m_in_atoms;
            signals.insert(signals.end(), spec.m_out_atoms.begin(),
                           spec.m_out_atoms.end());
            return signals;
        },
        order, priority, model_of);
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
