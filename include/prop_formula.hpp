#pragma once

/// @file prop_formula.hpp
/// @brief Propositional formula AST with parsing, simplification, DIMACS
///        conversion, and syntactic similarity.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace prop_formula_internal {
struct Node;
}  // namespace prop_formula_internal

/// A propositional formula represented as a parse tree. Supports standard
/// boolean operators (¬, ∧, ∨, →, ↔) and variable atoms. Formulae can be
/// converted to DIMACS CNF format for SAT/model counting, and their syntactic
/// structure can be analyzed for similarity metrics in repair algorithms.
///
/// Uses the PImpl pattern to hide implementation details (internal AST node
/// representation) from the public interface.
class Formula {
   public:
    /// Node kind. The trailing six are temporal operators (LTL), only produced
    /// by the temporal construction path (make_unary/make_binary with a
    /// temporal Kind) and the TLSF front end; the propositional parser never
    /// emits them, so FRETISH formulae stay propositional. New values are
    /// appended so the NodeType/Kind ordinals of the propositional kinds — and
    /// therefore every existing formula hash and ordering — are unchanged.
    /// Also the type of each node in a formula's arena. The temporal kinds are
    /// appended after the propositional ones, whose ordinals formula hashes
    /// and orderings depend on, so a new kind goes at the end.
    enum class Kind : std::uint8_t {
        Atom,
        Not,
        And,
        Or,
        Implies,
        Iff,
        Next,        ///< X phi
        Eventually,  ///< F phi
        Globally,    ///< G phi
        Until,       ///< phi U psi
        Release,     ///< phi R psi
        WeakUntil,   ///< phi W psi
    };

    using RewriteCallback =
        std::function<std::optional<Formula>(const Formula&)>;
    using VisitCallback =
        std::function<void(Kind kind, const std::string* atom_name)>;

    /// Default constructor creates a formula representing the logical constant
    /// "true" (implemented as a single atom named "true"). The parser gives
    /// "true" and "false" no special treatment — both parse as ordinary atoms.
    /// They are reserved by convention and recognised downstream instead; see
    /// is_constant_atom in src/prop_formula/atoms.hpp.
    Formula();

    /// Static instance of the logical constant "true" for convenience.
    static Formula true_formula;

    /// Constructs a Formula by parsing a string representation.
    /// Supports operators: ! or ~ (negation), & (and), | (or), -> (implies),
    /// <-> (iff). Variables are alphanumeric identifiers (including _).
    /// It asserts that @p formula parses and never throws on a malformed one;
    /// a string from outside goes through try_parse.
    /// @param formula A string representation of the propositional formula
    explicit Formula(const std::string& formula);

    /// Parses @p formula, reporting a string it cannot read rather than
    /// asserting on one. The constructor above asserts, which is right for
    /// every caller that built its own input; this is for the ones handed a
    /// string from outside -- a cache key derived from a tool's output, say --
    /// where a spelling this parser does not accept is a missed collapse
    /// rather than a defect. Under NDEBUG the asserts are gone and the walk
    /// used to run past the end of the text, so this is also the only safe
    /// entry point for an untrusted string in a release build.
    [[nodiscard]] static std::optional<Formula> try_parse(
        const std::string& formula);

    Formula(const Formula& other);
    Formula(Formula&& other) noexcept;
    Formula& operator=(const Formula& other);
    Formula& operator=(Formula&& other) noexcept;
    ~Formula();

    /// Creates an atomic formula from an identifier.
    /// @param atom The atom name
    /// @return     A formula containing a single atom
    static Formula make_atom(const std::string& atom);

    /// Creates a unary formula.
    /// @param kind  Unary operator kind: Kind::Not, or a temporal unary kind
    ///              (Kind::Next, Kind::Eventually, Kind::Globally)
    /// @param child Operand formula
    /// @return      A formula of the form op(child)
    static Formula make_unary(Kind kind, const Formula& child);

    /// Creates a binary formula.
    /// @param kind  Binary operator kind
    /// @param left  Left operand
    /// @param right Right operand
    /// @return      A formula of the form left op right
    static Formula make_binary(Kind kind, const Formula& left,
                               const Formula& right);

    /// Builds formulae bottom-up on one node arena, as a stack machine:
    /// push() places an operand on the stack, unary() and binary() replace
    /// the top one or two with a new node over them. Each call costs the
    /// nodes it adds. make_unary() and make_binary() instead copy their
    /// operands, so nesting a formula d deep with them costs O(d^2).
    ///
    /// The arena comes out as make_unary() and make_binary() would lay it
    /// out, so the result hashes and compares the same.
    class Builder {
       public:
        Builder();
        ~Builder();
        Builder(const Builder&) = delete;
        Builder& operator=(const Builder&) = delete;
        Builder(Builder&&) noexcept;
        Builder& operator=(Builder&&) noexcept;

        /// Makes room for @p n_nodes nodes in all, so that pushing up to that
        /// many allocates once.
        void reserve(std::size_t n_nodes);
        /// Pushes a copy of @p formula; costs its size.
        void push(const Formula& formula);
        /// Replaces the top operand with op(top).
        /// @param kind A unary kind, as for make_unary()
        void unary(Kind kind);
        /// Replaces the top two operands, `lhs` below `rhs`, with
        /// `lhs` op `rhs`.
        /// @param kind A binary kind, as for make_binary()
        void binary(Kind kind);
        /// Removes the top operand and returns it.
        Formula pop();
        /// Number of operands on the stack.
        [[nodiscard]] std::size_t size() const noexcept;

       private:
        // Post-order, so each operand on the stack is a contiguous run and
        // the top one is the arena's tail.
        std::vector<prop_formula_internal::Node> m_nodes;
        // Index in m_nodes where each operand on the stack starts.
        std::vector<std::size_t> m_starts;
    };

    /// A read-only view of one node of a formula and the subtree under it.
    /// Moving to a child costs O(1), where unary_child() and
    /// binary_children() copy the child out, so a walk over views is linear
    /// in the formula's size. A view is valid while the formula it came from
    /// is alive, or, in a rewrite_subtrees() callback, until the callback
    /// returns.
    class Subtree {
       public:
        /// The kind of this node.
        [[nodiscard]] Kind kind() const;
        /// The atom's name, or null where this node is not an atom.
        [[nodiscard]] const std::string* atom_name() const;
        /// The operand of a unary node.
        [[nodiscard]] Subtree child() const;
        /// The left operand of a binary node.
        [[nodiscard]] Subtree left() const;
        /// The right operand of a binary node.
        [[nodiscard]] Subtree right() const;
        /// The number of nodes in this subtree.
        [[nodiscard]] std::size_t size() const;
        /// This node's position in the arena it views: distinct for distinct
        /// nodes of one formula, and less than its n_subformulae().
        [[nodiscard]] std::size_t index() const;
        /// A copy of this subtree, as unary_child() and binary_children()
        /// give it. Costs its size.
        [[nodiscard]] Formula formula() const;
        /// Whether formula() would equal @p other, without the copy. A size
        /// mismatch costs O(1); otherwise at most the size.
        [[nodiscard]] bool equals(const Formula& other) const;

       private:
        friend class Formula;
        friend class Assembler;
        Subtree(const std::vector<prop_formula_internal::Node>* nodes,
                std::size_t start, std::size_t root)
            : m_nodes(nodes), m_start(start), m_root(root) {}

        // Every arena is in post-order, so a subtree is the contiguous run
        // [m_start, m_root] with its root last.
        const std::vector<prop_formula_internal::Node>* m_nodes;
        std::size_t m_start;
        std::size_t m_root;
    };

    /// A view of this formula's root.
    [[nodiscard]] Subtree root() const;

    /// Builds a formula from nodes added in any order, each named by the Id
    /// that adding it returns. Unlike Builder, an operand need not be on top
    /// of a stack, so a parent can join operands built in a different order
    /// from the one they appear in. build() lays the result out as
    /// make_unary() and make_binary() would, so it hashes and compares the
    /// same.
    class Assembler {
       public:
        using Id = std::size_t;

        Assembler();
        ~Assembler();
        Assembler(const Assembler&) = delete;
        Assembler& operator=(const Assembler&) = delete;
        Assembler(Assembler&&) noexcept;
        Assembler& operator=(Assembler&&) noexcept;

        /// Adds a copy of @p formula; costs its size.
        Id add(const Formula& formula);
        /// Adds a copy of @p subtree; costs its size.
        Id add(const Subtree& subtree);
        /// Adds op(@p child).
        /// @param kind  A unary kind, as for make_unary()
        /// @param child The operand
        Id unary(Kind kind, Id child);
        /// Adds @p left op @p right.
        /// @param kind  A binary kind, as for make_binary()
        /// @param left  The left operand
        /// @param right The right operand
        Id binary(Kind kind, Id left, Id right);
        /// The formula rooted at @p root; costs its size.
        [[nodiscard]] Formula build(Id root) const;

       private:
        std::vector<prop_formula_internal::Node> m_nodes;
    };

    /// Removes all double negations (!!A → A) from this formula in-place.
    void remove_double_negation();

    /// Simplifies this formula in-place using boolean identities:
    /// idempotence (A∧A→A, A∨A→A), tautology (A→A→true, A↔A→true),
    /// excluded middle (A∨¬A→true), contradiction (A∧¬A→false, A↔¬A→false),
    /// identity/absorption with the true and false constants, and ¬¬A→A.
    void simplify();

    /// Returns the kind of this formula's root node.
    [[nodiscard]] Kind kind() const;

    /// Returns this formula's atom name if it is atomic.
    /// @return std::nullopt for non-atomic formulae
    [[nodiscard]] std::optional<std::string> atom_name() const;

    /// Returns this formula's unary child if its root is unary.
    /// @return std::nullopt for non-unary formulae
    [[nodiscard]] std::optional<Formula> unary_child() const;

    /// Returns this formula's binary children if its root is binary.
    /// @return std::nullopt for non-binary formulae
    [[nodiscard]] std::optional<std::pair<Formula, Formula>> binary_children()
        const;

    /// Returns the operands of the chain of @p kind nodes at this formula's
    /// root, left to right: `a & (b | c) & d` under Kind::And gives `a`,
    /// `b | c` and `d`. A formula whose root is not @p kind is its own one
    /// operand. Costs time linear in the size of the formula, where walking
    /// the chain with binary_children() costs quadratic time on a deep one.
    /// @param kind A binary kind
    [[nodiscard]] std::vector<Formula> chain_operands(Kind kind) const;

    /// Rewrites this formula using a post-order callback.
    /// Children are rewritten before their parent; if the callback returns a
    /// replacement, that replacement is used for the current subtree.
    /// @param rewrite_callback Callback that can replace a subtree
    /// @return                 The rewritten formula
    [[nodiscard]] Formula rewrite_post_order(
        const RewriteCallback& rewrite_callback) const;

    using SubtreeCallback =
        std::function<std::optional<Formula>(const Subtree&)>;

    /// rewrite_post_order() with the callback given a view of each rewritten
    /// subtree instead of a copy. A node costs O(1) plus what the callback
    /// does, so a callback that copies a subtree only where it replaces one
    /// makes the walk linear, where rewrite_post_order() costs the sum of the
    /// subtree sizes.
    /// @param rewrite_callback Callback that can replace a subtree
    /// @return                 The rewritten formula
    [[nodiscard]] Formula rewrite_subtrees(
        const SubtreeCallback& rewrite_callback) const;

    /// This formula with the subtree at @p site replaced by @p replacement,
    /// as rebuilding each ancestor of the site with make_unary() and
    /// make_binary() would give it. Costs the size of the result.
    /// @param site        A view of this formula, not of a copy
    /// @param replacement The subtree to put in its place
    /// @return            The formula with the site replaced
    [[nodiscard]] Formula replace(const Subtree& site,
                                  const Formula& replacement) const;

    /// Visits every node in the order rewrite_post_order calls its callback
    /// (children before their parent, left before right) without building a
    /// subformula, so it costs time linear in the size of the formula where
    /// rewrite_post_order's per-subtree copies cost quadratic time on a deep
    /// one. Use it for any walk that only reads.
    /// @param visit Called with each node's kind and, for an atom, its name
    ///              (null for any other kind)
    void visit_post_order(const VisitCallback& visit) const;

    /// Converts the formula to DIMACS CNF format for use with SAT/model
    /// counters. Uses Tseitin encoding to transform the formula into CNF.
    /// @return A string in DIMACS format (p cnf &lt;vars&gt; &lt;clauses&gt;
    /// followed by clauses)
    [[nodiscard]] std::string to_dimacs() const;

    /// Computes a symmetric, normalized syntactic similarity score between
    /// this formula and another. With shared = shared_subformulae(other),
    /// f = shared / n_subformulae() and s = shared / other.n_subformulae(),
    /// the score is the harmonic mean 2 * f * s / (f + s); 0.0 when the two
    /// share nothing, and 1.0 when either side has zero subformulae. See
    /// syntactic_similarity in src/prop_formula/similarity.cpp for why the
    /// harmonic mean rather than the arithmetic one.
    ///
    /// The count is over the whole node arena, which is a multiset: there is
    /// no hash-consing, so `(a & a)` has three subformulae rather than two,
    /// and the shared count matches repeats with multiplicity.
    /// @param other The formula to compare with
    /// @return A similarity score in [0, 1]
    [[nodiscard]] double syntactic_similarity(const Formula& other) const;

    /// Returns the total number of subformulae (nodes) in this formula,
    /// including the root and all proper subformulae.
    /// @return The count of all nodes in the AST
    [[nodiscard]] std::size_t n_subformulae() const;

    /// Returns the number of subformulae shared with another formula.
    /// @param other The formula to compare with
    /// @return The number of shared subformulae
    [[nodiscard]] std::size_t shared_subformulae(const Formula& other) const;

    /// Converts the formula back to its string representation.
    /// Returns a string that, when parsed as a new Formula, produces an
    /// equivalent formula (minus whitespace and parentheses variations).
    /// @return A string representation of the formula
    [[nodiscard]] std::string to_string() const;

    /// Returns true if this formula contains no temporal operators, i.e. it is
    /// a purely propositional formula. Used to enforce that FRETISH conditions
    /// and responses never carry temporal structure, and as a precondition
    /// guard on propositional-only operations (to_dimacs, Tseitin CNF).
    [[nodiscard]] bool is_propositional() const;

    /// Semantics-preserving normal form, for use as a cache key. Flattens the
    /// commutative operators, orders and deduplicates their operands, and
    /// drops double negation, so that `a & (b & c)`, `(c & b) & a` and
    /// `!!a & b & c & b` all render identically.
    ///
    /// This exists because a cache key is a string and `Formula` is a binary
    /// tree with no canonical shape, so the search hands the solvers one
    /// formula under many spellings and each spelling buys its own
    /// subprocess. Measured over 14 specifications, ordering alone accounts
    /// for 16.4% of the `ltlfilt --simplify` execs a run then made.
    ///
    /// It is deliberately not a simplifier: no constant is folded and no
    /// tautology recognised, both of which belong to `simplify()`. And it is
    /// deliberately not applied to the stored formula, only to the key --
    /// re-associating a tree changes what `rewrite_post_order` walks, and
    /// with it the RNG draw sequence a seeded run reproduces.
    [[nodiscard]] Formula canonical() const;

    [[nodiscard]] std::size_t hash() const noexcept;

   private:
    struct Impl;
    /// Shared and const, not owned outright: nothing mutates a Formula's node
    /// arena in place -- simplify() and remove_double_negation() reassign the
    /// whole value -- so a copy can alias the arena instead of duplicating it.
    /// That makes Formula an immutable value type whose copies are a refcount
    /// bump, and lets operator< / operator== short-circuit on pointer
    /// identity.
    std::shared_ptr<const Impl> m_impl;

    explicit Formula(std::shared_ptr<const Impl> impl);

    /// Wraps an already-built node arena (root last) in a Formula. Used by the
    /// temporal construction/extraction path in transform.cpp.
    static Formula from_node_arena(
        std::vector<prop_formula_internal::Node> nodes);

    friend bool operator<(const Formula& lhs, const Formula& rhs);
    friend bool operator==(const Formula& lhs, const Formula& rhs);
};

bool operator==(const Formula& lhs, const Formula& rhs);

/// \cond
namespace std {  // NOLINT(build/namespaces)
template <>
struct hash<Formula> {
    std::size_t operator()(const Formula& formula) const noexcept {
        return formula.hash();
    }
};
}  // namespace std
/// \endcond
