// sample-mutants: draw random mutation chains from a FRETISH or PSP
// specification with the search's own mutation operator, and write the
// distinct results with how often each was drawn at each depth.
//
// The seeded corpus (experiments/2026-11-13-seeded-corpus) uses it to
// estimate how likely one or two undirected mutations of a seeded mutant are
// to land on a repair at least as strong as its base, which would make the
// subject a trivial reversion. A .psp input is drawn from the same way, with
// psp::mutate_specification, for the same estimate on the PSP seeded corpus.
//
// With --psp-seeded it instead writes every single-slot fault of a realisable
// PSP specification (psp::seeded_edits): the candidates of the PSP seeded
// corpus, which scripts/seed_corpus.py filters. With --tlsf-seeded it writes
// faults of a realisable TLSF specification (tlsf::seeded_edits), alone or
// composed, for scripts/seed_corpus.py, and --spectra-seeded does the same
// for a Spectra file (spectra::seeded_edits), writing Spectra; with
// --assumptions-only its composed faults edit assumptions alone. A .tlsf or
// .spectra input is drawn from with tlsf_mutate for the reversion probe, and
// its samples are written as TLSF.

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "config.hpp"
#include "config_io.hpp"
#include "driver_support.hpp"
#include "genetic/mutation.hpp"
#include "genetic/random_source.hpp"
#include "psp/mutation.hpp"
#include "psp/requirement.hpp"
#include "psp/seeding.hpp"
#include "psp/specification.hpp"
#include "requirement.hpp"
#include "serialisation.hpp"
#include "spec_format.hpp"
#include "spectra/reader.hpp"
#include "spectra/seeding.hpp"
#include "tlsf/mutation.hpp"
#include "tlsf/seeding.hpp"
#include "tlsf/specification.hpp"
#include "tlsf/writer.hpp"

namespace {

void print_usage(const char* prog) {
    std::cerr
        << "Usage: " << prog
        << " <spec.json|spec.psp|spec.tlsf|spec.spectra> --config <cfg.toml>\n"
        << "       --out <dir>\n"
        << "       [--draws N] [--depth D] [--seed S] [--unrealizable-parent "
           "S]\n"
        << "       " << prog << " <base.psp> --psp-seeded --out <dir>\n"
        << "       " << prog
        << " <base.tlsf> --tlsf-seeded --out <dir> [--max N] [--edits K]\n"
        << "       [--seed S]\n"
        << "       " << prog << " <base.spectra> --spectra-seeded --out <dir>\n"
        << "       " << prog << " <base.tlsf|base.psp|base.spectra>\n"
        << "       --tlsf-seeded|--psp-seeded|--spectra-seeded --out <dir>\n"
        << "       --edit-sizes K1,K2,... --max N [--seed S]\n"
        << "       " << prog
        << " <base.spectra> --spectra-seeded "
           "--assumptions-only\n"
        << "       --out <dir> --edit-sizes K1,K2,... --max N [--seed S]\n"
        << "\n"
        << "Draws N chains of D mutations (defaults 20000 and 2) from the\n"
        << "specification with mutate_specification under the config's\n"
        << "mutation keys, with no parent context unless one is given. Writes "
           "each distinct\n"
        << "result once as <dir>/s<k>.json (s<k>.psp for a .psp input, "
           "s<k>.tlsf\n"
        << "for a .tlsf or .spectra input) and\n"
        << "<dir>/index.tsv with "
        << "columns file, depth, count.\n"
        << "\n"
        << "  --unrealizable-parent S  Give every mutation the parent context\n"
        << "             of an unrealizable parent with status S and no "
           "refused\n"
        << "             slots, so that direction_gated and step_scaling act "
           "as\n"
        << "             they would on the specification's own offspring. The\n"
        << "             second mutation of a chain sees the same context.\n"
        << "\n"
        << "  --psp-seeded  Write every single-slot fault of the PSP\n"
        << "             specification that the implication rule does not "
           "prove\n"
        << "             weaker (psp::seeded_edits) as <dir>/m<k>.psp, and\n"
        << "             <dir>/index.tsv with columns file, slot, edit, "
           "field,\n"
        << "             rule (stronger or sideways), before and after.\n"
        << "\n"
        << "  --tlsf-seeded  Write faults of the TLSF specification\n"
        << "             (tlsf::seeded_edits) as <dir>/m<k>.tlsf, and\n"
        << "             <dir>/index.tsv with columns file, slots, edits,\n"
        << "             rule, before and after. With --max N, at most N\n"
        << "             candidates are drawn with --seed, each fault class\n"
        << "             equally likely; with --edits K each candidate\n"
        << "             composes K faults on distinct conjuncts.\n"
        << "\n"
        << "  --spectra-seeded  Write every single-constraint fault of the\n"
        << "             Spectra file (spectra::seeded_edits) as\n"
        << "             <dir>/m<k>.spectra, and <dir>/index.tsv with the\n"
        << "             --tlsf-seeded columns.\n"
        << "\n"
        << "  --edit-sizes K1,K2,...  With --tlsf-seeded, --psp-seeded or\n"
        << "             --spectra-seeded,\n"
        << "             draw up to N distinct candidates (--max N) as the\n"
        << "             FRETISH sideways corpus does: each composes a size\n"
        << "             drawn uniformly from the list, and each step drops\n"
        << "             an assumption with odds 0.1 or edits a uniformly\n"
        << "             drawn slot, so edits can stack on one slot.\n"
        << "             index.tsv has the --tlsf-seeded columns.\n"
        << "\n"
        << "  --assumptions-only  With --spectra-seeded and --edit-sizes,\n"
        << "             make each step edit a uniformly drawn assumption\n"
        << "             (spectra::assumption_edits: weakened, moved\n"
        << "             sideways or dropped), and never a guarantee.\n"
        << "             A slot edited in place is never dropped, and each\n"
        << "             step names its assumption's slot in the base.\n"
        << "\n"
        << "  --version  Print the git commit this binary was built from.\n";
}

// The command line, once parsed.
struct Options {
    std::string spec_path;
    std::string config_path;
    std::string out_dir;
    std::size_t draws = 20000;
    std::size_t depth = 2;
    std::size_t seed = 1;
    std::optional<double> parent_status;
    bool psp_seeded = false;
    bool tlsf_seeded = false;
    bool spectra_seeded = false;
    // --assumptions-only: the Spectra draw edits assumptions alone.
    bool assumptions_only = false;
    // --max: 0 writes every single fault.
    std::size_t max_candidates = 0;
    std::size_t edits = 1;
    // --edit-sizes: when set, the sideways draw of seed_once.
    std::vector<std::size_t> edit_sizes;
};

// Parses one seeded-corpus flag at argv[@p index] into @p opts, advancing @p
// index past its value; false when argv[@p index] is not one.
bool parse_seeded_option(int argc, const char* const* argv, int& index,
                         Options& opts) {
    const std::string arg = argv[index];
    const bool has_value = index + 1 < argc;
    if (arg == "--psp-seeded") {
        opts.psp_seeded = true;
    } else if (arg == "--tlsf-seeded") {
        opts.tlsf_seeded = true;
    } else if (arg == "--spectra-seeded") {
        opts.spectra_seeded = true;
    } else if (arg == "--assumptions-only") {
        opts.assumptions_only = true;
    } else if (arg == "--max" && has_value) {
        opts.max_candidates = std::stoul(argv[++index]);
    } else if (arg == "--edits" && has_value) {
        opts.edits = std::stoul(argv[++index]);
    } else if (arg == "--edit-sizes" && has_value) {
        std::stringstream sizes(argv[++index]);
        std::string size;
        while (std::getline(sizes, size, ',')) {
            opts.edit_sizes.push_back(std::stoul(size));
        }
    } else {
        return false;
    }
    return true;
}

// Whether the options of a seeded run are complete. --spectra-seeded writes
// every single fault, or draws with --edit-sizes; it takes no --edits or
// --max alone. --assumptions-only needs --spectra-seeded and --edit-sizes.
bool seeded_options_ok(const Options& opts) {
    const bool sizes_ok =
        opts.edit_sizes.empty() ||
        (opts.max_candidates != 0 &&
         std::none_of(opts.edit_sizes.begin(), opts.edit_sizes.end(),
                      [](std::size_t size) { return size == 0; }));
    const bool spectra_ok = !opts.spectra_seeded || !opts.edit_sizes.empty() ||
                            (opts.edits == 1 && opts.max_candidates == 0);
    const bool assumptions_ok =
        !opts.assumptions_only ||
        (opts.spectra_seeded && !opts.edit_sizes.empty());
    return !opts.spec_path.empty() && !opts.out_dir.empty() &&
           opts.edits != 0 && sizes_ok && spectra_ok && assumptions_ok;
}

// Parses argv into @p opts, false on an unknown flag, a missing value or a
// missing required argument.
bool parse_options(int argc, const char* const* argv, Options& opts) {
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        const bool has_value = i + 1 < argc;
        if (parse_seeded_option(argc, argv, i, opts)) {
            continue;
        }
        if (arg == "--config" && has_value) {
            opts.config_path = argv[++i];
        } else if (arg == "--out" && has_value) {
            opts.out_dir = argv[++i];
        } else if (arg == "--draws" && has_value) {
            opts.draws = std::stoul(argv[++i]);
        } else if (arg == "--depth" && has_value) {
            opts.depth = std::stoul(argv[++i]);
        } else if (arg == "--seed" && has_value) {
            opts.seed = std::stoul(argv[++i]);
        } else if (arg == "--unrealizable-parent" && has_value) {
            opts.parent_status = std::stod(argv[++i]);
        } else if (opts.spec_path.empty() && arg.rfind("--", 0) != 0) {
            opts.spec_path = arg;
        } else {
            return false;
        }
    }
    if (opts.psp_seeded || opts.tlsf_seeded || opts.spectra_seeded ||
        opts.assumptions_only) {
        return seeded_options_ok(opts);
    }
    return !opts.spec_path.empty() && !opts.config_path.empty() &&
           !opts.out_dir.empty() && opts.depth != 0;
}

// The distinct results, each with its file index, and how often each was
// drawn at each depth.
struct Samples {
    std::map<std::string, std::size_t> file_of;
    // Key: (depth, serialised result) -> count.
    std::map<std::pair<std::size_t, std::string>, std::size_t> counts;
    // The extension each result is written with: .json or .psp.
    std::string extension;
};

std::string serialise(const Specification& spec) {
    const nlohmann::json jobj = spec;
    return jobj.dump(2) + "\n";
}

std::string serialise(const psp::Specification& spec) {
    return psp::write_specification(spec);
}

std::string serialise(const tlsf::Specification& spec) {
    return tlsf::write(spec);
}

// A Spectra file, kept as its source text: a mutant is the base with its
// edited constraints spliced in (spectra::apply_seeded_edit).
// m_assumptions_only: whether the draw edits assumptions alone. With it,
// m_base_slots maps each assumption slot of m_text to its slot in the base,
// and m_edited holds the base slots the draw has edited in place.
struct SpectraSource {
    std::string m_text;
    bool m_assumptions_only = false;
    std::vector<std::size_t> m_base_slots;
    std::set<std::size_t> m_edited;
};

std::string serialise(const SpectraSource& spec) { return spec.m_text; }

// Reads a Spectra base, refusing one the reader cannot read.
SpectraSource load_spectra(const std::string& path) {
    const std::ifstream input(path);
    if (!input) {
        throw std::runtime_error("cannot read " + path);
    }
    std::stringstream text;
    text << input.rdbuf();
    spectra::read(text.str(), std::filesystem::path(path).stem().string());
    return {text.str(), false, {}, {}};
}

Specification mutate(const Specification& spec,
                     const RandomSource& random_source, const Config& cfg,
                     const ParentContextT<Specification>* context) {
    return mutate_specification(spec, random_source, cfg, context);
}

psp::Specification mutate(const psp::Specification& spec,
                          const RandomSource& random_source, const Config& cfg,
                          const ParentContextT<psp::Specification>* context) {
    return psp::mutate_specification(spec, random_source, cfg, context);
}

// TLSF breeding passes no parent context to its mutation.
tlsf::Specification mutate(
    const tlsf::Specification& spec, const RandomSource& random_source,
    const Config& cfg, const ParentContextT<tlsf::Specification>* /*context*/) {
    return tlsf_mutate(spec, random_source, cfg);
}

// Draws the chains from @p original, FRETISH, PSP or TLSF, with that language's
// whole-specification mutation.
template <typename Spec>
Samples draw_samples(const Options& opts, const Spec& original,
                     const Config& cfg, const std::string& extension) {
    const RandomSource random_source = make_random_source_from_seed(opts.seed);
    ParentContextT<Spec> parent;
    parent.status = opts.parent_status;
    parent.realizable = false;
    parent.original = &original;
    const ParentContextT<Spec>* context =
        opts.parent_status ? &parent : nullptr;
    Samples samples;
    samples.extension = extension;
    for (std::size_t draw = 0; draw < opts.draws; ++draw) {
        Spec current = original;
        for (std::size_t step = 1; step <= opts.depth; ++step) {
            current = mutate(current, random_source, cfg, context);
            const std::string text = serialise(current);
            if (samples.file_of.find(text) == samples.file_of.end()) {
                const std::size_t index = samples.file_of.size();
                samples.file_of.emplace(text, index);
            }
            ++samples.counts[{step, text}];
        }
    }
    return samples;
}

void write_samples(const std::string& out_dir, const Samples& samples) {
    std::filesystem::create_directories(out_dir);
    for (const auto& [text, index] : samples.file_of) {
        std::ofstream out(std::filesystem::path(out_dir) /
                          ("s" + std::to_string(index) + samples.extension));
        out << text;
    }
    std::ofstream index_out(std::filesystem::path(out_dir) / "index.tsv");
    index_out << "file\tdepth\tcount\n";
    for (const auto& [key, count] : samples.counts) {
        index_out << "s" << samples.file_of.at(key.second) << samples.extension
                  << "\t" << key.first << "\t" << count << "\n";
    }
}

// Writes each fault of psp::seeded_edits as <dir>/m<k>.psp, with index.tsv.
std::size_t write_psp_seeded(const std::string& spec_path,
                             const std::string& out_dir) {
    const psp::Specification base = psp::load_specification(spec_path);
    const std::vector<psp::SeededEdit> edits = psp::seeded_edits(base);
    std::filesystem::create_directories(out_dir);
    std::ofstream index_out(std::filesystem::path(out_dir) / "index.tsv");
    index_out << "file\tslot\tedit\tfield\trule\tbefore\tafter\n";
    for (std::size_t k = 0; k < edits.size(); ++k) {
        const psp::SeededEdit& edit = edits[k];
        const std::string name = "m" + std::to_string(k) + ".psp";
        std::ofstream out(std::filesystem::path(out_dir) / name);
        out << psp::write_specification(psp::apply_seeded_edit(base, edit));
        index_out << name << "\t" << edit.m_slot << "\t" << edit.m_edit << "\t"
                  << edit.m_field << "\t"
                  << psp::seed_relation_name(edit.m_relation) << "\t"
                  << (edit.m_assumption ? base.m_assumptions
                                        : base.m_guarantees)[edit.m_slot]
                         .to_string()
                  << "\t" << edit.m_requirement.to_string() << "\n";
    }
    return edits.size();
}

// Draws one fault: a class uniformly among those with a fault left in
// @p by_class, then a fault of it uniformly. With @p remove the fault is not
// drawn again.
std::size_t draw_fault(
    std::map<std::string, std::vector<std::size_t>>& by_class,
    const RandomSource& random_source, bool remove) {
    std::vector<std::vector<std::size_t>*> open;
    for (auto& entry : by_class) {
        if (!entry.second.empty()) {
            open.push_back(&entry.second);
        }
    }
    assert(!open.empty());
    std::vector<std::size_t>& faults =
        *open[random_source.next_index(open.size())];
    const std::size_t pick = random_source.next_index(faults.size());
    const std::size_t fault = faults[pick];
    if (remove) {
        faults.erase(faults.begin() + static_cast<std::ptrdiff_t>(pick));
    }
    return fault;
}

// The candidates of --tlsf-seeded, each a list of indices into the faults.
std::vector<std::vector<std::size_t>> tlsf_candidates(
    const std::vector<tlsf::SeededEdit>& faults, const Options& opts) {
    std::vector<std::vector<std::size_t>> candidates;
    if (opts.edits == 1 && opts.max_candidates == 0) {
        for (std::size_t k = 0; k < faults.size(); ++k) {
            candidates.push_back({k});
        }
        return candidates;
    }
    std::map<std::string, std::vector<std::size_t>> by_class;
    for (std::size_t k = 0; k < faults.size(); ++k) {
        by_class[faults[k].m_edit].push_back(k);
    }
    const RandomSource random_source = make_random_source_from_seed(opts.seed);
    if (opts.edits == 1) {
        const std::size_t wanted = std::min(opts.max_candidates, faults.size());
        while (candidates.size() < wanted) {
            const std::size_t fault = draw_fault(by_class, random_source, true);
            candidates.push_back({fault});
        }
        return candidates;
    }
    std::set<std::vector<std::size_t>> seen;
    const std::size_t wanted =
        opts.max_candidates == 0 ? std::size_t{100} : opts.max_candidates;
    for (std::size_t attempt = 0;
         attempt < wanted * 50 && candidates.size() < wanted; ++attempt) {
        std::vector<std::size_t> picked;
        std::set<std::pair<tlsf::SectionKind, std::size_t>> slots;
        for (std::size_t edit = 0; edit < opts.edits; ++edit) {
            const std::size_t fault =
                draw_fault(by_class, random_source, false);
            if (!slots.insert({faults[fault].m_section, faults[fault].m_index})
                     .second) {
                break;
            }
            picked.push_back(fault);
        }
        if (picked.size() != opts.edits) {
            continue;
        }
        std::sort(picked.begin(), picked.end());
        if (seen.insert(picked).second) {
            candidates.push_back(picked);
        }
    }
    return candidates;
}

// The conjunct @p edit replaces, as written in @p base.
std::string edit_before(const tlsf::Specification& base,
                        const tlsf::SeededEdit& edit) {
    return tlsf::sections_of(base)[static_cast<std::size_t>(edit.m_section)]
        ->at(edit.m_index)
        .m_formula.to_string();
}

std::string slot_name(const tlsf::SeededEdit& edit) {
    return std::string(tlsf::section_name(edit.m_section)) + "[" +
           std::to_string(edit.m_index) + "]";
}

// Writes the --tlsf-seeded candidates as <dir>/m<k>.tlsf, with index.tsv.
std::size_t write_tlsf_seeded(const Options& opts) {
    const tlsf::Specification base =
        SpecFormat<tlsf::Specification>::load(opts.spec_path, "cannot read");
    const std::vector<tlsf::SeededEdit> faults = tlsf::seeded_edits(base);
    const std::vector<std::vector<std::size_t>> candidates =
        tlsf_candidates(faults, opts);
    std::filesystem::create_directories(opts.out_dir);
    std::ofstream index_out(std::filesystem::path(opts.out_dir) / "index.tsv");
    index_out << "file\tslots\tedits\trule\tbefore\tafter\n";
    for (std::size_t k = 0; k < candidates.size(); ++k) {
        tlsf::Specification mutant = base;
        std::string slots;
        std::string edits;
        std::string before;
        std::string after;
        bool stronger = true;
        for (const std::size_t fault : candidates[k]) {
            const tlsf::SeededEdit& edit = faults[fault];
            mutant = tlsf::apply_seeded_edit(mutant, edit);
            const std::string sep = slots.empty() ? "" : " ;; ";
            slots += sep + slot_name(edit);
            edits += (edits.empty() ? "" : ",") + edit.m_edit;
            before += sep + edit_before(base, edit);
            after += sep + (edit.m_drop ? std::string("(dropped)")
                                        : edit.m_formula.to_string());
            stronger =
                stronger && edit.m_relation == tlsf::SeedRelation::Stronger;
        }
        const std::string name = "m" + std::to_string(k) + ".tlsf";
        std::ofstream out(std::filesystem::path(opts.out_dir) / name);
        out << tlsf::write(mutant);
        index_out << name << "\t" << slots << "\t" << edits << "\t"
                  << (stronger ? "stronger" : "sideways") << "\t" << before
                  << "\t" << after << "\n";
    }
    return candidates.size();
}

std::string slot_name(const spectra::SeededEdit& edit) {
    return std::string(edit.m_assumption ? "asm[" : "gar[") +
           std::to_string(edit.m_slot) + "]";
}

std::string edit_after(const spectra::SeededEdit& edit) {
    return edit.m_drop ? std::string("(dropped)") : edit.m_after;
}

// Writes each fault of spectra::seeded_edits as <dir>/m<k>.spectra, with
// index.tsv.
std::size_t write_spectra_seeded(const Options& opts) {
    const SpectraSource base = load_spectra(opts.spec_path);
    const std::vector<spectra::SeededEdit> faults =
        spectra::seeded_edits(base.m_text);
    std::filesystem::create_directories(opts.out_dir);
    std::ofstream index_out(std::filesystem::path(opts.out_dir) / "index.tsv");
    index_out << "file\tslots\tedits\trule\tbefore\tafter\n";
    for (std::size_t k = 0; k < faults.size(); ++k) {
        const spectra::SeededEdit& edit = faults[k];
        const std::string name = "m" + std::to_string(k) + ".spectra";
        std::ofstream out(std::filesystem::path(opts.out_dir) / name);
        out << spectra::apply_seeded_edit(base.m_text, edit);
        index_out << name << "\t" << slot_name(edit) << "\t" << edit.m_edit
                  << "\t" << tlsf::seed_relation_name(edit.m_relation) << "\t"
                  << edit.m_before << "\t" << edit_after(edit) << "\n";
    }
    return faults.size();
}

// The per-language pieces of the sideways draw below.
bool is_drop(const tlsf::SeededEdit& edit) { return edit.m_drop; }

std::string slot_name(const psp::SeededEdit& edit) {
    return std::string(edit.m_assumption ? "assumption[" : "guarantee[") +
           std::to_string(edit.m_slot) + "]";
}

std::string edit_before(const psp::Specification& spec,
                        const psp::SeededEdit& edit) {
    const std::vector<psp::Requirement>& pool =
        edit.m_assumption ? spec.m_assumptions : spec.m_guarantees;
    return pool.at(edit.m_slot).to_string();
}

std::string edit_after(const tlsf::SeededEdit& edit) {
    return edit.m_drop ? std::string("(dropped)") : edit.m_formula.to_string();
}

std::string edit_after(const psp::SeededEdit& edit) {
    return edit.m_assumption ? std::string("(dropped)")
                             : edit.m_requirement.to_string();
}

bool is_stronger(const tlsf::SeededEdit& edit) {
    return edit.m_relation == tlsf::SeedRelation::Stronger;
}

bool is_stronger(const psp::SeededEdit& edit) {
    return edit.m_relation == psp::SeedRelation::Stronger;
}

std::string edit_before(const SpectraSource& /*spec*/,
                        const spectra::SeededEdit& edit) {
    return edit.m_before;
}

bool is_stronger(const spectra::SeededEdit& edit) {
    return edit.m_relation == tlsf::SeedRelation::Stronger;
}

SpectraSource apply_fault(const SpectraSource& spec,
                          const spectra::SeededEdit& edit) {
    SpectraSource out{spectra::apply_seeded_edit(spec.m_text, edit),
                      spec.m_assumptions_only, spec.m_base_slots,
                      spec.m_edited};
    if (!out.m_assumptions_only) {
        return out;
    }
    assert(edit.m_assumption && edit.m_slot < out.m_base_slots.size());
    const std::size_t base_slot = out.m_base_slots[edit.m_slot];
    if (edit.m_drop) {
        // The later assumptions move down a slot.
        assert(out.m_edited.count(base_slot) == 0);
        out.m_base_slots.erase(out.m_base_slots.begin() +
                               static_cast<std::ptrdiff_t>(edit.m_slot));
    } else {
        out.m_edited.insert(base_slot);
    }
    return out;
}

// The slot a step of @p spec's draw is labelled by in index.tsv: an
// --assumptions-only step names the assumption's slot in the base, so a
// drop leaves the later steps' labels as they were.
template <typename Spec, typename Edit>
std::string step_slot(const Spec& /*spec*/, const Edit& edit) {
    return slot_name(edit);
}

std::string step_slot(const SpectraSource& spec,
                      const spectra::SeededEdit& edit) {
    if (!spec.m_assumptions_only) {
        return slot_name(edit);
    }
    return "asm[" + std::to_string(spec.m_base_slots.at(edit.m_slot)) + "]";
}

tlsf::Specification apply_fault(const tlsf::Specification& spec,
                                const tlsf::SeededEdit& edit) {
    return tlsf::apply_seeded_edit(spec, edit);
}

psp::Specification apply_fault(const psp::Specification& spec,
                               const psp::SeededEdit& edit) {
    return psp::apply_seeded_edit(spec, edit);
}

// The odds that a step of the sideways draw drops an assumption, when the
// specification has one: seed.py's for the FRETISH sideways corpus.
constexpr double k_drop_assumption_odds = 0.1;

// The fault type of each language's specification.
template <typename Spec>
struct EditOf;

template <>
struct EditOf<tlsf::Specification> {
    using type = tlsf::SeededEdit;
};

template <>
struct EditOf<psp::Specification> {
    using type = psp::SeededEdit;
};

template <>
struct EditOf<SpectraSource> {
    using type = spectra::SeededEdit;
};

// The faults of each slot of the base drawn so far, kept for the run: every
// candidate's first step reads the base.
template <typename Spec>
using BaseFaults =
    std::map<std::size_t, std::vector<typename EditOf<Spec>::type>>;

// One step's fault of @p spec as seed_once draws it, or nothing when the
// faults have run out: a drop with odds k_drop_assumption_odds when there is
// one, and otherwise a slot uniformly among those with a fault, a fault class
// uniformly among the slot's, and a fault of that class uniformly. This TLSF
// draw lists every fault and groups them, the order of draws the TLSF corpus
// was made with.
std::optional<tlsf::SeededEdit> pick_fault(
    const tlsf::Specification& spec, bool /*at_base*/,
    BaseFaults<tlsf::Specification>& /*base_faults*/,
    const RandomSource& random_source) {
    const auto faults = tlsf::seeded_edits(spec);
    std::vector<std::size_t> drops;
    std::map<std::string, std::map<std::string, std::vector<std::size_t>>>
        by_slot;
    for (std::size_t k = 0; k < faults.size(); ++k) {
        if (is_drop(faults[k])) {
            drops.push_back(k);
        } else {
            by_slot[slot_name(faults[k])][faults[k].m_edit].push_back(k);
        }
    }
    bool dropping = false;
    if (!drops.empty()) {
        const double odds = random_source.next_real();
        dropping = odds < k_drop_assumption_odds;
    }
    if (dropping) {
        return faults[drops[random_source.next_index(drops.size())]];
    }
    if (by_slot.empty()) {
        return std::nullopt;
    }
    auto slot = by_slot.begin();
    std::advance(slot, random_source.next_index(by_slot.size()));
    auto klass = slot->second.begin();
    std::advance(klass, random_source.next_index(slot->second.size()));
    return faults[klass
                      ->second[random_source.next_index(klass->second.size())]];
}

// The PSP draw, with the same odds. A guarantee of a SYNTECH17 import can
// have thousands of faults, so this one builds only the drawn slot's: it
// draws a guarantee uniformly and discards one without a fault until one has
// some. The base's slots are built once, in @p base_faults.
std::optional<psp::SeededEdit> pick_fault(
    const psp::Specification& spec, bool at_base,
    BaseFaults<psp::Specification>& base_faults,
    const RandomSource& random_source) {
    const std::vector<psp::SeededEdit> drops = psp::assumption_drops(spec);
    if (!drops.empty()) {
        const double odds = random_source.next_real();
        if (odds < k_drop_assumption_odds) {
            return drops[random_source.next_index(drops.size())];
        }
    }
    std::vector<std::size_t> slots;
    for (std::size_t slot = 0; slot < spec.m_guarantees.size(); ++slot) {
        const psp::Requirement& req = spec.m_guarantees[slot];
        if (!req.m_removed && !req.is_fixed() && req.m_weakenable) {
            slots.push_back(slot);
        }
    }
    while (!slots.empty()) {
        const std::size_t drawn = random_source.next_index(slots.size());
        const std::size_t slot = slots[drawn];
        std::vector<psp::SeededEdit> fresh;
        if (!at_base) {
            fresh = psp::guarantee_edits(spec, slot);
        } else if (auto [entry, added] = base_faults.try_emplace(slot); added) {
            entry->second = psp::guarantee_edits(spec, slot);
        }
        const std::vector<psp::SeededEdit>& faults =
            at_base ? base_faults.at(slot) : fresh;
        if (faults.empty()) {
            slots.erase(slots.begin() + static_cast<std::ptrdiff_t>(drawn));
            continue;
        }
        std::map<std::string, std::vector<std::size_t>> by_class;
        for (std::size_t k = 0; k < faults.size(); ++k) {
            by_class[faults[k].m_edit].push_back(k);
        }
        auto klass = by_class.begin();
        std::advance(klass, random_source.next_index(by_class.size()));
        const std::size_t pick =
            klass->second[random_source.next_index(klass->second.size())];
        return faults[pick];
    }
    return std::nullopt;
}

// A fault of one of @p n_slots slots, drawn as the PSP draw does: a slot
// drawn uniformly, one without a fault discarded until one has some, then a
// fault class uniformly and a fault of it uniformly. @p faults_of gives a
// slot's faults; the base's are built once, in @p base_faults.
template <typename FaultsOf>
std::optional<spectra::SeededEdit> pick_slot_fault(
    std::size_t n_slots, bool at_base, BaseFaults<SpectraSource>& base_faults,
    const RandomSource& random_source, const FaultsOf& faults_of) {
    std::vector<std::size_t> slots(n_slots);
    for (std::size_t slot = 0; slot < slots.size(); ++slot) {
        slots[slot] = slot;
    }
    while (!slots.empty()) {
        const std::size_t drawn = random_source.next_index(slots.size());
        const std::size_t slot = slots[drawn];
        std::vector<spectra::SeededEdit> fresh;
        if (!at_base) {
            fresh = faults_of(slot);
        } else if (auto [entry, added] = base_faults.try_emplace(slot); added) {
            entry->second = faults_of(slot);
        }
        const std::vector<spectra::SeededEdit>& faults =
            at_base ? base_faults.at(slot) : fresh;
        if (faults.empty()) {
            slots.erase(slots.begin() + static_cast<std::ptrdiff_t>(drawn));
            continue;
        }
        std::map<std::string, std::vector<std::size_t>> by_class;
        for (std::size_t k = 0; k < faults.size(); ++k) {
            by_class[faults[k].m_edit].push_back(k);
        }
        auto klass = by_class.begin();
        std::advance(klass, random_source.next_index(by_class.size()));
        const std::size_t pick =
            klass->second[random_source.next_index(klass->second.size())];
        return faults[pick];
    }
    return std::nullopt;
}

// The Spectra draw, with the same odds, built slot by slot as the PSP one
// is. With --assumptions-only it draws an assumption slot every step, with
// no drop odds: its faults include its drop, so a dropped assumption is
// gone from the specification the next step reads. A slot already edited
// in place loses its drop, which would discard the edit.
std::optional<spectra::SeededEdit> pick_fault(
    const SpectraSource& spec, bool at_base,
    BaseFaults<SpectraSource>& base_faults, const RandomSource& random_source) {
    if (spec.m_assumptions_only) {
        return pick_slot_fault(
            spectra::assumption_count(spec.m_text), at_base, base_faults,
            random_source, [&spec](std::size_t slot) {
                std::vector<spectra::SeededEdit> faults =
                    spectra::assumption_edits(spec.m_text, slot);
                if (spec.m_edited.count(spec.m_base_slots.at(slot)) != 0) {
                    faults.erase(
                        std::remove_if(faults.begin(), faults.end(),
                                       [](const spectra::SeededEdit& edit) {
                                           return edit.m_drop;
                                       }),
                        faults.end());
                }
                return faults;
            });
    }
    const std::vector<spectra::SeededEdit> drops =
        spectra::assumption_drops(spec.m_text);
    if (!drops.empty()) {
        const double odds = random_source.next_real();
        if (odds < k_drop_assumption_odds) {
            return drops[random_source.next_index(drops.size())];
        }
    }
    return pick_slot_fault(
        spectra::guarantee_count(spec.m_text), at_base, base_faults,
        random_source, [&spec](std::size_t slot) {
            return spectra::guarantee_edits(spec.m_text, slot);
        });
}

// One step of a sideways candidate, as index.tsv reports it.
struct SidewaysStep {
    std::string slot;
    std::string edit;
    std::string before;
    std::string after;
    bool stronger = false;
};

// Composes @p n_edits faults onto @p base as seed.py's seed_once does for
// the FRETISH sideways corpus, each step drawn by pick_fault. Each step reads
// the faults of the specification as the earlier steps left it, so edits can
// stack on one slot. Empty when the faults run out first.
template <typename Spec>
std::optional<std::pair<Spec, std::vector<SidewaysStep>>> seed_once(
    const Spec& base, std::size_t n_edits, BaseFaults<Spec>& base_faults,
    const RandomSource& random_source) {
    Spec spec = base;
    std::vector<SidewaysStep> steps;
    while (steps.size() < n_edits) {
        const auto edit =
            pick_fault(spec, steps.empty(), base_faults, random_source);
        if (!edit) {
            return std::nullopt;
        }
        steps.push_back({step_slot(spec, *edit), edit->m_edit,
                         edit_before(spec, *edit), edit_after(*edit),
                         is_stronger(*edit)});
        spec = apply_fault(spec, *edit);
    }
    return std::make_pair(std::move(spec), std::move(steps));
}

// Writes up to --max sideways candidates of @p base as <dir>/m<k><ext>, with
// index.tsv: each has a size drawn uniformly from --edit-sizes and is built
// by seed_once, and one whose text the base or an earlier candidate already
// has is dropped. At most twenty draws are made per candidate wanted, as in
// seed.py.
template <typename Spec>
std::size_t write_sideways(const Options& opts, const Spec& base,
                           const std::string& extension) {
    const RandomSource random_source = make_random_source_from_seed(opts.seed);
    std::filesystem::create_directories(opts.out_dir);
    std::ofstream index_out(std::filesystem::path(opts.out_dir) / "index.tsv");
    index_out << "file\tslots\tedits\trule\tbefore\tafter\n";
    std::set<std::string> seen{serialise(base)};
    BaseFaults<Spec> base_faults;
    std::size_t written = 0;
    for (std::size_t attempt = 0;
         attempt < opts.max_candidates * 20 && written < opts.max_candidates;
         ++attempt) {
        const std::size_t size =
            opts.edit_sizes[random_source.next_index(opts.edit_sizes.size())];
        const auto drawn = seed_once(base, size, base_faults, random_source);
        if (!drawn) {
            continue;
        }
        const std::string text = serialise(drawn->first);
        if (!seen.insert(text).second) {
            continue;
        }
        std::string slots;
        std::string edits;
        std::string before;
        std::string after;
        bool stronger = true;
        for (const SidewaysStep& step : drawn->second) {
            const std::string sep = slots.empty() ? "" : " ;; ";
            slots += sep + step.slot;
            edits += (edits.empty() ? "" : ",") + step.edit;
            before += sep + step.before;
            after += sep + step.after;
            stronger = stronger && step.stronger;
        }
        const std::string name = "m" + std::to_string(written) + extension;
        std::ofstream out(std::filesystem::path(opts.out_dir) / name);
        out << text;
        index_out << name << "\t" << slots << "\t" << edits << "\t"
                  << (stronger ? "stronger" : "sideways") << "\t" << before
                  << "\t" << after << "\n";
        ++written;
    }
    return written;
}

}  // namespace

int main(int argc, const char* const argv[]) {
    if (!has_program_name(argc, argv)) {
        return 1;
    }
    if (handle_info_flags(argc, argv, print_usage)) {
        return 0;
    }
    Options opts;
    if (!parse_options(argc, argv, opts)) {
        print_usage(argv[0]);
        return 1;
    }
    try {
        if (!opts.edit_sizes.empty() && opts.spectra_seeded) {
            SpectraSource base = load_spectra(opts.spec_path);
            base.m_assumptions_only = opts.assumptions_only;
            if (opts.assumptions_only) {
                base.m_base_slots.resize(
                    spectra::assumption_count(base.m_text));
                for (std::size_t slot = 0; slot < base.m_base_slots.size();
                     ++slot) {
                    base.m_base_slots[slot] = slot;
                }
            }
            const std::size_t written = write_sideways(opts, base, ".spectra");
            std::cout << written << " seeded candidates\n";
            return 0;
        }
        if (opts.spectra_seeded) {
            const std::size_t written = write_spectra_seeded(opts);
            std::cout << written << " seeded faults\n";
            return 0;
        }
        if (!opts.edit_sizes.empty()) {
            const std::size_t written =
                opts.tlsf_seeded
                    ? write_sideways(opts,
                                     SpecFormat<tlsf::Specification>::load(
                                         opts.spec_path, "cannot read"),
                                     ".tlsf")
                    : write_sideways(opts,
                                     psp::load_specification(opts.spec_path),
                                     ".psp");
            std::cout << written << " seeded candidates\n";
            return 0;
        }
        if (opts.tlsf_seeded) {
            const std::size_t written = write_tlsf_seeded(opts);
            std::cout << written << " seeded candidates\n";
            return 0;
        }
        if (opts.psp_seeded) {
            const std::size_t written =
                write_psp_seeded(opts.spec_path, opts.out_dir);
            std::cout << written << " seeded faults\n";
            return 0;
        }
        const Config cfg = config_from_toml(opts.config_path);
        const Samples samples = [&] {
            if (tlsf::is_document(opts.spec_path)) {
                return draw_samples(opts,
                                    SpecFormat<tlsf::Specification>::load(
                                        opts.spec_path, "cannot read"),
                                    cfg, ".tlsf");
            }
            if (selects_psp({opts.spec_path})) {
                return draw_samples(
                    opts, psp::load_specification(opts.spec_path), cfg, ".psp");
            }
            return draw_samples(opts, load_specification(opts.spec_path), cfg,
                                ".json");
        }();
        write_samples(opts.out_dir, samples);
        std::cout << samples.file_of.size() << " distinct specifications from "
                  << opts.draws << " chains of depth " << opts.depth << "\n";
    } catch (const std::exception& exc) {
        std::cerr << exc.what() << "\n";
        return 1;
    }
    return 0;
}
