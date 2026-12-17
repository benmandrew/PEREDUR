#pragma once

/// @file prefilter.hpp
/// @brief The sampled-word prefilter every implication sweep uses.
///
/// One definition of the sampling, because two fingerprints are only a test
/// of implication against each other when they were drawn from the same
/// words. The antichain sweep (`src/filter/antichain.hpp`) and
/// `ImplicationRelation` (`src/filter/implication_relation.hpp`) both
/// prefilter through it.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <shared_mutex>
#include <string>
#include <unordered_set>
#include <vector>

#include "config/enums.hpp"
#include "filter/implication_check.hpp"
#include "fingerprint/lasso.hpp"
#include "psp/specification.hpp"
#include "requirement.hpp"
#include "runner/black.hpp"
#include "thread_pool.hpp"
#include "tlsf/specification.hpp"

namespace fingerprint::prefilter {

/// Not a config key, deliberately: the prefilter refutes only pairs that are
/// genuinely non-implications, so the relation it computes is the one the
/// solver would have computed and there is no behaviour to gate. It is the
/// `run_bounded_async` launch-order argument again — a change that moves cost
/// and no output has one code path.
///
/// 256 words at a lasso of at most five positions refuted 95.9% of the ordered
/// pairs of a 421-candidate round-robin-arbiter-aurus set, leaving 4.07% for
/// the solver. Raising the count buys a tighter filter at a cost linear in it
/// and paid once per specification, against a quadratic number of pairs.
constexpr std::size_t k_words = 256;
constexpr std::uint64_t k_seed = 0;
constexpr std::size_t k_max_prefix = 2;
constexpr std::size_t k_max_cycle = 3;

/// The packed elements the sampled words fill. The model words follow them,
/// so the sampled bits of a fingerprint are the ones they were before model
/// words existed, and a whole element is needed for that.
constexpr std::size_t k_sampled_elements = k_words / 64;
static_assert(k_words % 64 == 0, "model words must start a fresh element");

/// black's budget for each specification's model. A model came back in a
/// median 22 ms on lift-plus-cruise-mini, but at a load average of 25 a 500 ms
/// budget lost up to 5 of its 70 models. black's own `-t` rounds up to whole
/// seconds, so this is the shortest budget both deadlines agree on. A model
/// that runs past it costs its word and nothing else, and the calls run in
/// parallel, once per specification.
constexpr std::chrono::milliseconds k_model_budget{1000};

/// @p model as a word over @p signals and the atoms the model names. An atom
/// the model leaves unconstrained at a state, black's `undef`, is false there,
/// as is every signal it never names: the model holds whatever those atoms
/// do, so any choice keeps it a model. Nullopt where the model is longer than
/// a word can be (`k_max_positions`).
std::optional<LassoWord> word_of_model(const LassoModel& model,
                                       const std::vector<std::string>& signals);

/// Reads into the process-wide model memo the models a `save_models` call
/// wrote to @p path, so a process that asks black what an earlier one asked
/// reads the earlier answer. A no-model entry (UNSAT, UNKNOWN or a timeout)
/// is read as no model, as the memo already reads one within a process.
/// Returns the entries read: 0 where the file is missing, does not parse, or
/// was written under another `k_model_budget`. An entry is a formula's model,
/// whatever signals a caller later reads it over, so the key is the formula
/// alone. A model word only refutes non-implications, so a loaded model
/// changes no verdict.
std::size_t load_models(const std::filesystem::path& path);

/// Writes every entry of the model memo to @p path: to a temporary file
/// beside it first, then renamed over it, so a reader never sees half a
/// file. Returns the entries written, or nullopt where the file could not be
/// written.
std::optional<std::size_t> save_models(const std::filesystem::path& path);

/// One fingerprint per entry of @p specs, in order, for the implication test
/// under @p order. Under Pair each word gives a bit for the negated assumption
/// side and one for the guarantee side, and half as many words are sampled.
/// A TLSF specification under Pair gives a bit per section instead, the
/// three assumption sections negated, since its Pair order asks each section
/// on its own (`tlsf_spec_implies`): a word that separates one section of two
/// specifications rarely separates their whole sides. A sixth as many words
/// are sampled there, which keeps the sampled region `k_sampled_elements`
/// long.
///
/// Each fingerprint is the sampled words' bits followed by one bit for each
/// specification black found a model of within `k_model_budget`, in the order
/// of @p specs. Random words violate some guarantee of a specification that
/// constrains most of its signals at every step, so they refute nothing
/// there; a model of one candidate is a word that candidate accepts by
/// construction. Two fingerprints therefore compare only when drawn by one
/// call, over one list of specifications. Models are memoised on
/// `formula_key::canonical`, since a model names atoms, and black is asked in
/// parallel on @p priority's queue.
///
/// @p model_of, where not empty, has one entry per specification, and black
/// is asked only for those it marks. A model refutes only implications from
/// its own specification, so a caller asking few of those from a member
/// saves the call.
///
/// Empty where the specifications declare no signals to sample over, or where
/// one lowering is not a string this codebase's own parser reads back. Losing
/// the whole table costs speed and nothing else, where a partial one would
/// need a per-entry guard at every use.
std::vector<PackedFingerprint> fingerprints_of(
    const std::vector<tlsf::Specification>& specs, ImplicationOrder order,
    TaskPriority priority = TaskPriority::Foreground,
    const std::vector<bool>& model_of = {});

/// The FRETISH twin. Modes join the sampled signals: a scoped requirement's
/// mode is an atom of the lowered formula that may sit in no atom list
/// (`Specification::m_modes`), and a signal no word names is false at every
/// position, so leaving it out would evaluate every scope against a trace
/// where its mode never holds.
std::vector<PackedFingerprint> fingerprints_of(
    const std::vector<Specification>& specs, ImplicationOrder order,
    TaskPriority priority = TaskPriority::Foreground,
    const std::vector<bool>& model_of = {});

/// The PSP twin, over the declared inputs and outputs.
std::vector<PackedFingerprint> fingerprints_of(
    const std::vector<psp::Specification>& specs, ImplicationOrder order,
    TaskPriority priority = TaskPriority::Foreground,
    const std::vector<bool>& model_of = {});

/// True when a model word refutes `lhs -> rhs` and no sampled word does: the
/// pairs the model words alone took from the solver.
bool refuted_by_model_alone(const PackedFingerprint& lhs,
                            const PackedFingerprint& rhs);

/// The shortest query whose counterexample CounterexamplePool asks black for.
/// A model costs a black call of 20-40 ms, so a word pays only where it saves
/// queries dearer than that. On seven probe runs scored with `maximal-curves`,
/// a 10 ms bar kept every word but 1-2% of the slow `twocounters` sweeps',
/// which ran in 55 s and 27 s against 268 s and 75 s with no pool, and asked
/// 0-122 models on the cheap subjects where taking every one had asked
/// 129-787 for nothing. A 30 ms bar lost a tenth of the words and 2-5 s; at
/// 100 ms no query qualified.
constexpr std::chrono::milliseconds k_min_counterexample_query{10};

/// Words gathered during one sweep from the solver's own answers.
///
/// An implication that fails is answered SAT, and a model of that query is a
/// word the stronger side accepts and the weaker side rejects. Installed as
/// the sweep's CounterexampleSink, the pool asks black for that model and
/// keeps it as a word; each later pair is tested on every word kept so far
/// before its query runs.
///
/// A word refutes `lhs -> rhs` only where evaluating the two specifications'
/// own bit formulas on it separates them, as for `fingerprints_of`, so a
/// refutation is exact whichever query the word came from. A word the solver
/// found under one pair settles nothing the solver would not, and the sweep's
/// result is the one it gives without the pool wherever no check times out.
/// Thread-safe.
class CounterexamplePool final : public CounterexampleSink {
   public:
    /// Models are asked only of queries that took @p min_query or longer.
    CounterexamplePool(
        const std::vector<tlsf::Specification>& specs, ImplicationOrder order,
        std::chrono::nanoseconds min_query = k_min_counterexample_query);
    CounterexamplePool(
        const std::vector<Specification>& specs, ImplicationOrder order,
        std::chrono::nanoseconds min_query = k_min_counterexample_query);
    CounterexamplePool(
        const std::vector<psp::Specification>& specs, ImplicationOrder order,
        std::chrono::nanoseconds min_query = k_min_counterexample_query);
    CounterexamplePool(const CounterexamplePool&) = delete;
    CounterexamplePool& operator=(const CounterexamplePool&) = delete;
    CounterexamplePool(CounterexamplePool&&) = delete;
    CounterexamplePool& operator=(CounterexamplePool&&) = delete;
    ~CounterexamplePool() override;

    /// Asks black for a model of @p counterexample within `k_model_budget`
    /// and keeps it as a word, unless the pool already holds that word or
    /// the query took under `k_min_counterexample_query`.
    void satisfiable(const std::string& counterexample,
                     std::chrono::nanoseconds elapsed) override;

    /// True when a kept word refutes `specs[lhs] -> specs[rhs]`.
    bool refutes(std::size_t lhs, std::size_t rhs);

   private:
    struct BitFormula;

    void index(const std::vector<std::vector<std::string>>& bit_formulas);
    std::size_t word_count() const;
    void extend(BitFormula& formula, std::size_t n_words);

    std::vector<std::string> m_signals;
    std::chrono::nanoseconds m_min_query;
    /// Each distinct bit formula once: sections recur across specifications,
    /// and a formula is evaluated on each word once however many share it.
    std::vector<std::unique_ptr<BitFormula>> m_formulas;
    /// Per specification, the index into m_formulas of each of its bits.
    std::vector<std::vector<std::size_t>> m_slots;
    mutable std::shared_mutex m_words_mutex;
    /// Never shrinks, so a word's address outlives any reader.
    std::vector<std::unique_ptr<const LassoWord>> m_words;
    std::unordered_set<std::string> m_word_keys;
};

}  // namespace fingerprint::prefilter
