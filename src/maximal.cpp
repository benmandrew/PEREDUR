#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "config/filters.hpp"
#include "driver_support.hpp"
#include "filter/antichain.hpp"
#include "filter/implication.hpp"
#include "filter/implication_relation.hpp"
#include "fingerprint/prefilter.hpp"
#include "psp/specification.hpp"
#include "repair/manifest.hpp"
#include "requirement.hpp"
#include "runner/black.hpp"
#include "spec_format.hpp"
#include "status_line.hpp"
#include "thread_pool.hpp"
#include "tlsf/specification.hpp"

// Runs PEREDUR's maximality filter over a directory of specifications that
// PEREDUR did not produce, so a foreign tool's output can be measured for
// semantic diversity on the same definition PEREDUR applies to its own. Both
// front ends are here: basic-TLSF text and FRETISH JSON, selected by extension
// the way `compare` selects, since a maximality curve over a FRETISH campaign
// reads the same accumulated candidates a TLSF one does.
//
// Two numbers, because they answer different questions and AuRUS's own
// MaximalSolutions filter conflates them. "maximal" is the filter PEREDUR runs:
// keep every spec no other spec strictly dominates, so a whole equivalence
// class survives together. "classes" quotients those survivors by mutual
// implication, which is the count of genuinely distinct strongest repairs. A
// filter that keeps one arbitrary member per class reports the second number
// while looking like the first.
//
// The two implication oracles ask the same question, so the numbers are
// comparable across the formats: each lowers a whole specification to one LTL
// formula and asks a complete query. `spec_implies` decomposed per requirement
// until 2026-09-11, which missed every implication holding only via several
// requirements together, so a FRETISH corpus reported more maximal members
// than the same corpus under the TLSF oracle.

namespace {

struct Args {
    std::vector<std::string> paths;
    // Files already known to be an antichain, such as an earlier call's
    // survivors: no pair among them is asked again.
    std::vector<std::string> settled;
    bool quotient = true;
    // Whether the sweep keeps models of its satisfiable queries as words
    // (CounterexamplePool). Off only to measure what the pool saves.
    bool counterexamples = true;
    // Where black's models are kept between calls, such as the cuts of one
    // `score_curves.py --maximality` run. Empty for none.
    std::string model_cache;
    ImplicationOrder order{FilterConfig{}.implication_order};
    OfflineSolvers solvers;
};

constexpr SolverFlags k_flags{SolverFlags::Timeout::Black, true};

void print_usage(const char* prog) {
    std::cerr
        << "Usage: " << prog
        << " <dir-or-file>... [--settled FILE]... [--no-quotient]\n"
        << "       [--no-counterexample-words] [--model-cache FILE]\n"
        << "       [--jobs N] [--timeout S] [--order O] [--no-spot-server]\n"
        << "\n"
        << "Reports the maximal subset of a set of specifications under an\n"
        << "implication order (A dominates B when A implies B and B does not\n"
        << "imply A), then quotients the survivors by mutual implication.\n"
        << "The input format is basic-TLSF (.tlsf), PSP (.psp) or FRETISH\n"
        << "JSON (.json), chosen by the extensions present; they cannot be\n"
        << "mixed. Spectra (.spectra) files are read as TLSF, through the\n"
        << "native importer, and may sit beside .tlsf ones.\n"
        << "Directory arguments contribute every file of the chosen\n"
        << "extension in them, non-recursively.\n"
        << "\n"
        << "  --settled FILE  A file of a known antichain, such as an earlier\n"
        << "               call's survivor. No pair of settled files is "
           "asked,\n"
        << "               so growing a set costs only the new files' pairs.\n"
        << "               Repeatable.\n"
        << "  --no-quotient  Skip the quotient by mutual implication, and "
           "list\n"
        << "               each survivor as `member  FILE` with no class.\n"
        << "  --no-counterexample-words  Do not keep models of failed\n"
        << "               implications as words to test later pairs on.\n"
        << "               The survivors are the same; only the cost\n"
        << "               differs.\n"
        << "  --model-cache FILE  Read black's models from FILE, if it\n"
        << "               exists, and write every model asked, old and new,\n"
        << "               back to it at the end, so a later call over the\n"
        << "               same specifications does not ask black again.\n"
        << "               The survivors are the same; only the cost\n"
        << "               differs.\n"
        << solver_flags_usage(k_flags) << k_order_usage
        << "  --version    Print the git commit this binary was built from.\n";
}

// Hand-rolled rather than through find_unknown_arg and collect_argument_paths,
// which between them assume a driver whose paths are all flag values: the first
// reports every positional as unknown and the second collects the flags as
// paths. This one takes a variable number of positional arguments, so it walks
// argv once and still refuses an unrecognised flag rather than ignoring it.
// Sets the flag @p arg names, where it names one that takes no value.
bool read_switch(const std::string& arg, Args& args) {
    if (arg == "--no-quotient") {
        args.quotient = false;
        return true;
    }
    if (arg == "--no-counterexample-words") {
        args.counterexamples = false;
        return true;
    }
    return false;
}

// Reads the file argv[idx] names, `--settled` or `--model-cache`, into @p args
// and steps @p i past it. False where none follows.
bool read_file_flag(int argc, const char* const* argv, int& idx, Args& args) {
    const std::string flag(argv[idx]);
    if (idx + 1 >= argc || argv[idx + 1] == nullptr) {
        std::cerr << flag << " expects a file\n";
        return false;
    }
    if (flag == "--settled") {
        args.settled.emplace_back(argv[++idx]);
    } else {
        args.model_cache = argv[++idx];
    }
    return true;
}

std::optional<Args> parse_args(int argc, const char* const* argv) {
    Args args;
    for (int i = 1; i < argc; ++i) {
        if (argv[i] == nullptr) {
            continue;
        }
        const std::string arg(argv[i]);
        if (arg == "--settled" || arg == "--model-cache") {
            if (!read_file_flag(argc, argv, i, args)) {
                return std::nullopt;
            }
            continue;
        }
        if (read_switch(arg, args)) {
            continue;
        }
        if (arg == "--order") {
            if (!read_order_flag(argc, argv, i, args.order)) {
                return std::nullopt;
            }
            continue;
        }
        if (const std::optional<bool> read =
                read_solver_flag(argc, argv, i, args.solvers, k_flags)) {
            if (!*read) {
                return std::nullopt;
            }
            continue;
        }
        if (arg.rfind("--", 0) == 0) {
            std::cerr << "unknown argument: " << arg << "\n";
            return std::nullopt;
        }
        args.paths.push_back(arg);
    }
    if (args.paths.empty() && args.settled.empty()) {
        return std::nullopt;
    }
    return args;
}

template <typename Spec>
std::vector<std::string> expand_paths(const std::vector<std::string>& paths) {
    std::vector<std::string> files;
    for (const std::string& path : paths) {
        if (std::filesystem::is_directory(path)) {
            for (const auto& entry :
                 std::filesystem::directory_iterator(path)) {
                if (!SpecFormat<Spec>::accepts(entry.path())) {
                    continue;
                }
                // A FRETISH directory of repairs is a run's output directory,
                // so it also holds the run manifest write_run_manifest left
                // there and the harness record. Reading either as a
                // specification fails validation and
                // is reported as an unparsed file, which would put a number in
                // the report that is about the manifest rather than about the
                // repairs. compare.cpp's FRETISH loader skips it for the same
                // reason; the TLSF path is immune only because repairs are
                // .tlsf there and the manifest is .json.
                if (is_run_record(entry.path().filename().string())) {
                    continue;
                }
                files.push_back(entry.path().string());
            }
        } else {
            files.push_back(path);
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

// Structural duplicates cost nothing to remove and would each pay for a full
// row of the pairwise sweep, so they are collapsed before any solver call.
// The implication filter does this internally too; doing it here as well is
// what lets the report name the files behind each survivor.
template <typename Spec>
struct Corpus {
    std::vector<Spec> m_distinct;
    std::vector<std::vector<std::string>> m_members;
    std::unordered_map<Spec, std::size_t> m_position_of;
    std::size_t m_parse_failures = 0;
};

// Appends @p files to @p corpus. A file whose specification is already there
// joins that entry's members, so the distinct entries keep the order in which
// they were first read.
template <typename Spec>
void load_into(Corpus<Spec>& corpus, const std::vector<std::string>& files) {
    for (const std::string& file : files) {
        const std::optional<std::string> contents = read_file_contents(file);
        if (!contents.has_value()) {
            std::cerr << file << ": cannot read file\n";
            ++corpus.m_parse_failures;
            continue;
        }
        Spec spec;
        try {
            spec = SpecFormat<Spec>::parse(*contents, file);
        } catch (const std::exception& exc) {
            std::cerr << file << ": " << exc.what() << "\n";
            ++corpus.m_parse_failures;
            continue;
        }
        const auto [iter, inserted] =
            corpus.m_position_of.try_emplace(spec, corpus.m_distinct.size());
        if (inserted) {
            corpus.m_distinct.push_back(std::move(spec));
            corpus.m_members.push_back({file});
        } else {
            corpus.m_members[iter->second].push_back(file);
        }
    }
}

// The survivors' partition into mutual-implication classes, and how many there
// are. Separate from `main` because the pairwise sweep is the one part of this
// tool that is an algorithm rather than plumbing.
struct Quotient {
    std::vector<std::size_t> m_class_of;
    std::size_t m_n_classes = 0;
};

// Quotient the survivors. They are pairwise non-dominating by construction, so
// a mutual implication here is an equivalence and nothing else, and the sweep
// is over the survivors alone rather than the whole input. Most pairs are
// mutually non-implying, which a sampled word refutes with no solver call.
template <typename Spec>
Quotient quotient_by_equivalence(const std::vector<Spec>& maximal,
                                 SatisfiabilityChecker& checker,
                                 ImplicationOrder order) {
    std::vector<typename ImplicationRelation<Spec>::Direction> directions;
    for (std::size_t i = 0; i < maximal.size(); ++i) {
        for (std::size_t j = 0; j < i; ++j) {
            directions.emplace_back(i, j);
            directions.emplace_back(j, i);
        }
    }
    const std::vector<std::optional<bool>> verdicts =
        ImplicationRelation<Spec>(maximal, checker, order).implies(directions);
    Quotient out;
    out.m_class_of.assign(maximal.size(), 0);
    std::size_t next = 0;
    for (std::size_t i = 0; i < maximal.size(); ++i) {
        std::optional<std::size_t> same_as;
        for (std::size_t j = 0; j < i; ++j, next += 2) {
            if (!same_as.has_value() && verdicts[next].value_or(false) &&
                verdicts[next + 1].value_or(false)) {
                same_as = j;
            }
        }
        out.m_class_of[i] =
            same_as.has_value() ? out.m_class_of[*same_as] : out.m_n_classes++;
    }
    return out;
}

// `m_members` is indexed by position in the distinct corpus, not by position in
// `maximal`, so every lookup goes through `m_position_of`.
// Without a quotient, the classes line is left out and each survivor is listed
// as a member rather than given a class it was never assigned.
template <typename Spec>
void print_report(const std::vector<Spec>& maximal,
                  const std::optional<Quotient>& quotient,
                  const Corpus<Spec>& corpus) {
    std::size_t n_files = 0;
    for (const std::vector<std::string>& group : corpus.m_members) {
        n_files += group.size();
    }
    std::cout << "files      " << n_files << "\n"
              << "distinct   " << corpus.m_distinct.size() << "\n"
              << "maximal    " << maximal.size() << "\n";
    if (quotient.has_value()) {
        std::cout << "classes    " << quotient->m_n_classes << "\n";
    }
    if (corpus.m_parse_failures > 0) {
        std::cout << "unparsed   " << corpus.m_parse_failures << "\n";
    }
    std::cout << "\n";
    for (std::size_t i = 0; i < maximal.size(); ++i) {
        const std::size_t position = corpus.m_position_of.at(maximal[i]);
        if (quotient.has_value()) {
            std::cout << "class " << quotient->m_class_of[i] << "  ";
        } else {
            std::cout << "member  ";
        }
        std::cout << corpus.m_members[position].front();
        if (corpus.m_members[position].size() > 1) {
            std::cout << "  (+" << corpus.m_members[position].size() - 1
                      << " identical)";
        }
        std::cout << "\n";
    }
}

template <typename Spec>
int run(const Args& args, SatisfiabilityChecker& checker) {
    const std::vector<std::string> settled = expand_paths<Spec>(args.settled);
    const std::unordered_set<std::string> settled_set(settled.begin(),
                                                      settled.end());
    std::vector<std::string> files;
    for (std::string& file : expand_paths<Spec>(args.paths)) {
        if (settled_set.count(file) == 0) {
            files.push_back(std::move(file));
        }
    }
    if (settled.empty() && files.empty()) {
        std::cerr << "no " << SpecFormat<Spec>::k_files << " files found\n";
        return 1;
    }
    // The settled files are read first, so their specifications are a prefix
    // of the distinct corpus, which is what merge_subsumed's n_settled means.
    Corpus<Spec> corpus;
    load_into(corpus, settled);
    const std::size_t n_settled = corpus.m_distinct.size();
    load_into(corpus, files);
    if (corpus.m_distinct.empty()) {
        std::cerr << "no specifications parsed\n";
        return 1;
    }
    // Implication between specs over different alphabets is not the relation
    // this reports, so say so rather than printing a number that means nothing.
    for (const Spec& spec : corpus.m_distinct) {
        if (!SpecFormat<Spec>::same_alphabet(spec, corpus.m_distinct.front())) {
            std::cerr << "warning: the input set mixes "
                      << SpecFormat<Spec>::k_alphabet
                      << "; implication across them is not meaningful\n";
            break;
        }
    }

    std::size_t reported = 0;
    // The implication filter's sweep, called directly so that the settled
    // prefix can be passed: the filter itself always starts from nothing. The
    // corpus is already free of duplicates, which is all the filter adds. No
    // original specification here -- `maximal` takes a bare directory of
    // repairs -- so every key is equal and an equivalence class collapses on
    // operator< with no similarity to rank it.
    antichain::reset_stats();
    const ImplicationOrder order = args.order;
    std::optional<fingerprint::prefilter::CounterexamplePool> counterexamples;
    if (args.counterexamples) {
        counterexamples.emplace(corpus.m_distinct, order);
    }
    const std::vector<std::uint8_t> subsumed = antichain::merge_subsumed(
        corpus.m_distinct, std::vector<double>(corpus.m_distinct.size(), 0.0),
        fingerprint::prefilter::fingerprints_of(corpus.m_distinct, order),
        n_settled,
        [&checker, order](const Spec& lhs, const Spec& rhs) {
            return implication_verdict(lhs, rhs, checker, order)
                .value_or(false);
        },
        TaskPriority::Foreground,
        [&reported](std::size_t done, std::size_t total) {
            reported = done;
            if (stderr_is_tty() && (done % 500 == 0 || done == total)) {
                std::cerr << "\r  pairs " << done << "/" << total << std::flush;
            }
        },
        counterexamples.has_value() ? &*counterexamples : nullptr);
    std::vector<Spec> maximal;
    for (std::size_t i = 0; i < corpus.m_distinct.size(); ++i) {
        if (subsumed[i] == 0U) {
            maximal.push_back(corpus.m_distinct[i]);
        }
    }
    if (reported > 0 && stderr_is_tty()) {
        std::cerr << "\n";
    }
    // The sweep's own counters, on stderr so the report a script parses keeps
    // its shape. Read before the quotient, whose prefilter is not the sweep's.
    std::cerr << "stats comparisons " << ImplicationFilterStats::n_comparisons
              << " skipped " << ImplicationFilterStats::n_skipped
              << " timeouts " << ImplicationFilterStats::n_timeouts
              << " equivalent "
              << ImplicationFilterStats::n_equivalent_collapsed
              << " fingerprint_refuted "
              << ImplicationFilterStats::n_fingerprint_refuted
              << " model_words " << ImplicationFilterStats::n_model_words
              << " model_refuted " << ImplicationFilterStats::n_model_refuted
              << " counterexample_words "
              << ImplicationFilterStats::n_counterexample_words
              << " counterexample_refuted "
              << ImplicationFilterStats::n_counterexample_refuted
              << " residual_queries "
              << ImplicationFilterStats::n_residual_queries << " rule_covered "
              << ImplicationFilterStats::n_rule_covered << "\n";

    const std::optional<Quotient> quotient =
        args.quotient ? std::optional<Quotient>(quotient_by_equivalence<Spec>(
                            maximal, checker, args.order))
                      : std::nullopt;
    print_report(maximal, quotient, corpus);
    return 0;
}

// The format is chosen over every input, settled or not: a call may settle
// all of its files.
int run_format(const Args& args, SatisfiabilityChecker& checker,
               const std::vector<std::string>& inputs) {
    if (selects_psp(inputs)) {
        return run<psp::Specification>(args, checker);
    }
    return selects_tlsf(inputs) ? run<tlsf::Specification>(args, checker)
                                : run<Specification>(args, checker);
}

}  // namespace

// Only libc++'s allocation failures (length_error, bad_array_new_length) can
// escape, and terminating on them is intended.
// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, const char* const argv[]) {
    if (!has_program_name(argc, argv)) {
        return 1;
    }
    if (handle_info_flags(argc, argv, print_usage)) {
        return 0;
    }
    const std::optional<Args> maybe_args = parse_args(argc, argv);
    if (!maybe_args.has_value()) {
        print_usage(argv[0]);
        return 1;
    }
    const Args& args = *maybe_args;

    OfflineSolvers solvers = args.solvers;
    solvers.whole_spec_queries = true;
    SatisfiabilityChecker& checker = start_offline_solvers(solvers);

    std::vector<std::string> inputs = args.paths;
    inputs.insert(inputs.end(), args.settled.begin(), args.settled.end());
    const std::size_t n_loaded =
        args.model_cache.empty()
            ? 0
            : fingerprint::prefilter::load_models(args.model_cache);
    const int status = run_format(args, checker, inputs);
    if (!args.model_cache.empty()) {
        const std::optional<std::size_t> n_saved =
            fingerprint::prefilter::save_models(args.model_cache);
        if (n_saved.has_value()) {
            std::cerr << "model_cache loaded " << n_loaded << " saved "
                      << *n_saved << "\n";
        } else {
            std::cerr << "warning: could not write the model cache "
                      << args.model_cache << "\n";
        }
    }
    return status;
}
