#pragma once

// The seeded faults of include/spectra/seeding.hpp over the parsed form, the
// printer that writes an edited constraint back as Spectra, and the reader's
// entry point for a file already parsed. Private to src/spectra; the tests
// use them to check that a spliced mutant reads as the edit made in memory.

#include <cstddef>
#include <string>
#include <vector>

#include "spectra/ast.hpp"
#include "spectra/reader.hpp"
#include "tlsf/seeding.hpp"

namespace spectra::internal {

/// One seeded fault of a parsed file.
struct AstEdit {
    /// The constraint's position in File::m_constraints.
    std::size_t m_constraint = 0;
    std::string m_edit;
    /// The new body; unused by a drop.
    KindedExpr m_body;
    bool m_drop = false;
    tlsf::SeedRelation m_relation = tlsf::SeedRelation::Sideways;
};

/// The faults of the guarantee at m_constraints[@p constraint] of @p file.
std::vector<AstEdit> guarantee_ast_edits(const File& file,
                                         std::size_t constraint);

/// @p file with @p edit applied: the body replaced, or the constraint
/// erased.
File apply_ast_edit(File file, const AstEdit& edit);

/// @p expr in Spectra syntax, every binary operator parenthesised, so that
/// parsing the text gives @p expr back.
std::string print_expr(const Expr& expr);

/// A constraint body: its kind word (none, `G` or `GF`) and its expression.
std::string print_body(const KindedExpr& body);

/// Whether @p body is a GR(1) constraint of its kind: no `next` in an
/// initial or justice one, and no `next` under `next` in a safety one.
bool is_gr1(const KindedExpr& body);

/// spectra::read over a file already parsed.
Reading read_parsed(const File& file, const std::string& title);

}  // namespace spectra::internal
