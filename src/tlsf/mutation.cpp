#include "tlsf/mutation.hpp"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "config.hpp"
#include "genetic/monotone.hpp"
#include "genetic/mutation.hpp"
#include "prop_formula.hpp"
#include "slots.hpp"

namespace {

using tlsf::Section;

// The four unary operators Brizzio's mutation may introduce, o1 ∈ {¬, X, F, G}.
Formula::Kind pick_unary_kind(const RandomSource& random_source) {
    switch (random_source.next_index(4)) {
        case 0:
            return Formula::Kind::Not;
        case 1:
            return Formula::Kind::Next;
        case 2:
            return Formula::Kind::Eventually;
        case 3:
            return Formula::Kind::Globally;
        default:
            assert(false);
            __builtin_unreachable();
    }
}

// Replacement binary operator for case (3), o2' ∈ {∨, ∧, →, U, R, W}. Brizzio's
// fragment is Owl's negation normal form, where `a -> b` is stored as a
// disjunction and there is no implication to re-emit; PEREDUR keeps Implies as
// a first-class node, so excluding it here made a biconditional reachable only
// to be destroyed. Three subjects are the whole ideal for that one
// substitution: ltl2dba-r-2's sole ideal is its input with the root `<->`
// replaced by `->`, and ltl2dba-theta-2 and ltl2dba27 are the same shape. The
// FRETISH twins in genetic/mutation.cpp and genetic/crossover.cpp already draw
// Implies, so the gap was TLSF-only.
//
// Iff stays out. The defect is that a biconditional could not be weakened, not
// that one could not be built, and the paper's fragment has no biconditional
// for the same reason it has no implication.
Formula::Kind pick_binary_kind(const RandomSource& random_source) {
    switch (random_source.next_index(6)) {
        case 0:
            return Formula::Kind::And;
        case 1:
            return Formula::Kind::Or;
        case 2:
            return Formula::Kind::Until;
        case 3:
            return Formula::Kind::Release;
        case 4:
            return Formula::Kind::WeakUntil;
        case 5:
            return Formula::Kind::Implies;
        default:
            assert(false);
            __builtin_unreachable();
    }
}

// Connective used in case (2d), o2' ∈ {U, W, ∧, ∨, →}, to graft a fresh atom
// onto the mutated child.
//
// → is here because this is the arm that fires at an atom or a unary node, the
// nodes where a guard has to be introduced, so `p → X φ` -- the shape of every
// minimal guarantee weakening and the shape tlsf_add_assumption hard-codes --
// is one draw away. The caller passes the drawn anchor first, so → yields
// `anchor → inner`, the guard-implies-response direction. Release stays out:
// it is already in pick_binary_kind and there is nothing behind adding it here.
Formula::Kind pick_connective_kind(const RandomSource& random_source) {
    switch (random_source.next_index(5)) {
        case 0:
            return Formula::Kind::Until;
        case 1:
            return Formula::Kind::WeakUntil;
        case 2:
            return Formula::Kind::And;
        case 3:
            return Formula::Kind::Or;
        case 4:
            return Formula::Kind::Implies;
        default:
            assert(false);
            __builtin_unreachable();
    }
}

// Case (1a)/(1b): a boolean constant is flipped; any other atom is replaced by
// a pool atom, preferring a distinct one (Brizzio's q ≠ p) when the pool
// allows.
std::string flip_or_replace_atom(const std::string& atom,
                                 const std::vector<std::string>& atoms,
                                 const RandomSource& random_source) {
    if (atom == "true") {
        return "false";
    }
    if (atom == "false") {
        return "true";
    }
    assert(!atoms.empty());
    std::size_t index = random_source.next_index(atoms.size());
    if (atoms[index] == atom && atoms.size() > 1) {
        index = (index + 1) % atoms.size();
    }
    return atoms[index];
}

// A re-implementation of the mutation operator from Brizzio et al.,
// "Automated Repair of Unrealisable LTL Specifications Guided by Model
// Counting". Unlike mutate_propositional_parts it may add, remove, or swap
// temporal operators, so it changes a formula's temporal skeleton. At each node
// one rewrite rule is drawn uniformly and applied, recursing into children; the
// three top-level cases mirror the paper's (1) atom/constant, (2) unary
// operator, (3) binary operator. @p atoms is the section-appropriate atom pool
// (inputs ∪ outputs outside an initial condition), assumed non-empty.
//
// The recursion runs on an explicit stack, since a formula can be as deep as
// it is long, and builds on one Assembler, since joining copies of the
// mutated children at every level cost O(n * d). A frame comes back to its
// node after each child, so every draw happens where the recursive version
// made it: a binary node draws its case, then its new operators, then its
// children left to right; a unary node draws after its child.
class TemporalMutator {
   public:
    TemporalMutator(const std::vector<std::string>& atoms,
                    const RandomSource& random_source)
        : m_atoms(atoms), m_random(random_source) {}

    Formula run(const Formula& formula) {
        m_stack.push_back(Frame{formula.root()});
        while (!m_stack.empty()) {
            const Frame frame = m_stack.back();
            m_stack.pop_back();
            switch (frame.m_stage) {
                case Stage::Enter:
                    enter(frame.m_node);
                    break;
                case Stage::AfterChild:
                    finish_unary(frame.m_node);
                    break;
                case Stage::AfterLeft: {
                    Frame next = frame;
                    next.m_stage = Stage::AfterRight;
                    m_stack.push_back(next);
                    m_stack.push_back(Frame{frame.m_node.right()});
                    break;
                }
                case Stage::AfterRight:
                    finish_binary(frame);
                    break;
            }
        }
        assert(m_done.size() == 1);
        return m_out.build(m_done.back());
    }

   private:
    using Id = Formula::Assembler::Id;
    enum class Stage : std::uint8_t {
        Enter,
        AfterChild,
        AfterLeft,
        AfterRight
    };
    // A binary node's frame also carries its case and the operators drawn
    // for it.
    struct Frame {
        Formula::Subtree m_node;
        Stage m_stage = Stage::Enter;
        std::size_t m_case = 0;
        Formula::Kind m_outer = Formula::Kind::Atom;
        Formula::Kind m_inner = Formula::Kind::Atom;
    };

    Id pop_done() {
        const Id top = m_done.back();
        m_done.pop_back();
        return top;
    }

    void enter(const Formula::Subtree& node) {
        switch (node.kind()) {
            case Formula::Kind::Atom: {
                // Case (1): (a)/(b) replace the atom, or (c) wrap it in a
                // unary op.
                if (m_random.next_index(3) == 0) {
                    const Formula::Kind kind = pick_unary_kind(m_random);
                    m_done.push_back(m_out.unary(kind, m_out.add(node)));
                } else {
                    m_done.push_back(
                        m_out.add(Formula::make_atom(flip_or_replace_atom(
                            *node.atom_name(), m_atoms, m_random))));
                }
                break;
            }
            case Formula::Kind::Not:
            case Formula::Kind::Next:
            case Formula::Kind::Eventually:
            case Formula::Kind::Globally:
                m_stack.push_back(Frame{node, Stage::AfterChild});
                m_stack.push_back(Frame{node.child()});
                break;
            default:
                enter_binary(node);
                break;
        }
    }

    // Case (3): φ = φ1 o2 φ2 (any binary node, temporal or boolean), Iff
    // included, which is what makes `<->` → `->` reachable now that
    // pick_binary_kind draws Implies.
    //
    // Case (d) is PEREDUR's own, not Brizzio's. It preserves the node's own
    // connective, and without it an implication was reachable only to be
    // destroyed: a guarded implication — the shape of every minimal guarantee
    // weakening — survived no arm. It is also this path's only
    // structure-preserving move; every other arm regenerates the conjunct.
    void enter_binary(const Formula::Subtree& node) {
        Frame after{node, Stage::AfterLeft};
        after.m_case = m_random.next_index(4);
        switch (after.m_case) {
            case 3:  // (d) keep o2, mutating both children.
                break;
            case 0: {  // (a) collapse to one mutated child.
                const bool first = m_random.next_bool();
                m_stack.push_back(Frame{first ? node.left() : node.right()});
                return;
            }
            case 1:  // (b) mutate both children under a new binary op.
                after.m_inner = pick_binary_kind(m_random);
                break;
            case 2:  // (c) as (b), then wrap in a unary op.
                after.m_outer = pick_unary_kind(m_random);
                after.m_inner = pick_binary_kind(m_random);
                break;
            default:
                assert(false);
                __builtin_unreachable();
        }
        m_stack.push_back(after);
        m_stack.push_back(Frame{node.left()});
    }

    // Case (2): φ = o1 φ1, with φ1 mutated.
    void finish_unary(const Formula::Subtree& node) {
        const Id mutated_child = pop_done();
        switch (m_random.next_index(4)) {
            case 0:  // (a) drop o1.
                m_done.push_back(mutated_child);
                break;
            case 1:  // (b) replace o1.
                m_done.push_back(
                    m_out.unary(pick_unary_kind(m_random), mutated_child));
                break;
            case 2: {  // (c) prepend a unary op, keeping o1.
                const Formula::Kind outer = pick_unary_kind(m_random);
                m_done.push_back(m_out.unary(
                    outer, m_out.unary(node.kind(), mutated_child)));
                break;
            }
            case 3: {  // (d) p o2' (o1' mutate(φ1)).
                const Id anchor = m_out.add(Formula::make_atom(
                    m_atoms[m_random.next_index(m_atoms.size())]));
                const Id inner =
                    m_out.unary(pick_unary_kind(m_random), mutated_child);
                m_done.push_back(m_out.binary(pick_connective_kind(m_random),
                                              anchor, inner));
                break;
            }
            default:
                assert(false);
                __builtin_unreachable();
        }
    }

    void finish_binary(const Frame& frame) {
        const Id right = pop_done();
        const Id left = pop_done();
        const Formula::Kind kind =
            frame.m_case == 3 ? frame.m_node.kind() : frame.m_inner;
        const Id joined = m_out.binary(kind, left, right);
        m_done.push_back(frame.m_case == 2 ? m_out.unary(frame.m_outer, joined)
                                           : joined);
    }

    const std::vector<std::string>& m_atoms;
    const RandomSource& m_random;
    Formula::Assembler m_out;
    // The mutated subtrees finished so far, a right child above its left.
    std::vector<Id> m_done;
    std::vector<Frame> m_stack;
};

Formula mutate_temporal(const Formula& formula,
                        const std::vector<std::string>& atoms,
                        const RandomSource& random_source) {
    return TemporalMutator(atoms, random_source).run(formula);
}

// The three section vectors on one side of the specification, paired so a
// chosen formula can be located and rewritten in place.
std::vector<Section*> side_sections(tlsf::Specification& spec,
                                    bool assumption_side) {
    if (assumption_side) {
        const auto sections = tlsf::mutable_assumption_sections_of(spec);
        return {sections[0], sections[1], sections[2]};
    }
    const auto sections = tlsf::mutable_guarantee_sections_of(spec);
    return {sections[0], sections[1], sections[2]};
}

// The section index of a Slot is what makes a rewrite section-aware. Index 0 is
// the initial-condition section — INITIALLY on the assumption side, PRESET on
// the guarantee one — and basic TLSF requires both to be propositional, over
// the inputs and the outputs respectively. One pool and one
// temporal/propositional draw for the whole side ignored that, and the
// 2026-08-14-aurus-h2h corpus shows the result: 15 INITIALLY entries carrying a
// temporal operator and 8 PRESET entries carrying an input, against none in any
// of the 25 inputs. Those repairs are outside the format they are written in.
using tlsf::internal::editable_slots;
using tlsf::internal::Slot;

// The initial-condition section admits neither a temporal operator nor a
// signal from the other side.
bool is_initial_condition_section(std::size_t section_index) {
    return section_index == 0;
}

bool is_unary_kind(Formula::Kind kind) {
    return kind == Formula::Kind::Not || kind == Formula::Kind::Next ||
           kind == Formula::Kind::Eventually || kind == Formula::Kind::Globally;
}

// Whether each node of @p formula roots a subtree with no temporal operator,
// by Subtree::index(). One pass bottom-up, where asking is_propositional() of
// every node on the way down cost O(n * d).
std::vector<bool> propositional_subtrees(const Formula& formula) {
    std::vector<bool> propositional(formula.n_subformulae(), false);
    std::vector<std::pair<Formula::Subtree, bool>> stack{
        {formula.root(), false}};
    while (!stack.empty()) {
        const auto [node, children_done] = stack.back();
        stack.pop_back();
        const Formula::Kind kind = node.kind();
        if (kind == Formula::Kind::Atom) {
            propositional[node.index()] = true;
        } else if (!children_done) {
            stack.emplace_back(node, true);
            if (is_unary_kind(kind)) {
                stack.emplace_back(node.child(), false);
            } else {
                stack.emplace_back(node.right(), false);
                stack.emplace_back(node.left(), false);
            }
        } else if (kind == Formula::Kind::Not) {
            propositional[node.index()] = propositional[node.child().index()];
        } else if (kind == Formula::Kind::And || kind == Formula::Kind::Or ||
                   kind == Formula::Kind::Implies ||
                   kind == Formula::Kind::Iff) {
            propositional[node.index()] = propositional[node.left().index()] &&
                                          propositional[node.right().index()];
        }
    }
    return propositional;
}

// Mutates only the maximal propositional subtrees of @p formula, treating every
// temporal node as a fixed boundary that is reconstructed verbatim around its
// (recursively mutated) children. This preserves the temporal skeleton exactly:
// mutate_formula is only ever applied to a subtree with no temporal operators,
// so it can neither introduce nor drop an X/F/G/U/R/W node. Applying
// mutate_formula to the whole formula would not be safe — its propositional
// rewrites can discard a child, which would delete a nested temporal subtree.
//
// Walked on an explicit stack, left before right as the recursion was, so the
// mutate_formula calls draw in the same order.
Formula mutate_propositional_parts(const Formula& formula,
                                   const std::vector<std::string>& atoms,
                                   const RandomSource& random_source) {
    using Id = Formula::Assembler::Id;
    const std::vector<bool> propositional = propositional_subtrees(formula);
    Formula::Assembler out;
    std::vector<Id> done;
    std::vector<std::pair<Formula::Subtree, bool>> stack{
        {formula.root(), false}};
    while (!stack.empty()) {
        const auto [node, children_done] = stack.back();
        stack.pop_back();
        const Formula::Kind kind = node.kind();
        if (!children_done && propositional[node.index()]) {
            done.push_back(
                out.add(mutate_formula(node.formula(), atoms, random_source)));
        } else if (!children_done) {
            stack.emplace_back(node, true);
            if (is_unary_kind(kind)) {
                stack.emplace_back(node.child(), false);
            } else {
                stack.emplace_back(node.right(), false);
                stack.emplace_back(node.left(), false);
            }
        } else if (is_unary_kind(kind)) {
            const Id child = done.back();
            done.pop_back();
            done.push_back(out.unary(kind, child));
        } else {
            const Id right = done.back();
            done.pop_back();
            const Id left = done.back();
            done.pop_back();
            done.push_back(out.binary(kind, left, right));
        }
    }
    assert(done.size() == 1);
    return out.build(done.back());
}

// Modality of a conditional assumption's consequent, o ∈ {F, X, nothing}.
// `F` was hard-wired here until 2026-08-19, which put two whole families of
// ideal beyond the operator: rg1's `G(!valid -> X !cancel)` and minepump's
// `G(high_water -> !methane)`. Neither was reachable afterwards either, since
// mutate_propositional_parts reconstructs every temporal node verbatim and
// mutate_temporal destroys the implication it would have to keep. Of the
// 2026-08-14-aurus-h2h corpus's 783 appended assumptions, 742 still carried
// the template's F and one reached an X.
Formula apply_consequent_modality(const Formula& body,
                                  const RandomSource& random_source) {
    switch (random_source.next_index(3)) {
        case 0:
            return Formula::make_unary(Formula::Kind::Eventually, body);
        case 1:
            return Formula::make_unary(Formula::Kind::Next, body);
        default:
            return body;
    }
}

// Appends a new environment assumption to the ASSUME section. Strengthening the
// environment this way is how the algorithm repairs unrealizability the
// rewrite-only mutation cannot reach (e.g. the missing request-fairness of an
// unrealizable GR(1) arbiter).
//
// The unconditional form is a fairness property `G F <input>`; under
// p_conditional_assumption a guarded form `G(<guard> -> o <input>)` is drawn
// instead, o coming from apply_consequent_modality.
//
// The obliged literal is always an *input*, though the guard may be an output.
// An assumption that obliges an output is one the system can defeat by
// withholding its own signal, which discharges every guarantee at a stroke.
// Well-separation was documented as the safeguard against that, and it only
// half is: it catches the unconditional `G F <output>`, of which the
// 2026-08-14-aurus-h2h corpus contains none, and it passes the guarded
// `G(<lit> -> F <output>)`, of which that corpus contains 180 across 175
// repairs. The check asks whether the environment *can* satisfy the
// assumptions, and an environment that never raises the guard can. Drawing the
// consequent from the inputs closes the gap without a new solver query.
//
// The guard draws from inputs ∪ outputs, which is the reactive shape output
// assumptions exist for: conditioning on system behaviour adds no obligation
// the system can dodge. `G(<output> -> F <input>)` stays reachable, and
// `G(<input> -> F <output>)` does not.
tlsf::Specification tlsf_add_assumption(const tlsf::Specification& spec,
                                        const RandomSource& random_source,
                                        const Config& cfg) {
    // Clone-and-perturb, ahead of the template. The template emits at most
    // seven nodes and the assumption-shaped ideals are far larger: gyro-var2's
    // single ideal is roughly a 29-node assumption, the polarity mirror of the
    // specification's own third assumption, and over 112 emitted gyro-var2
    // repairs PEREDUR appended only 6 assumptions, every one template-shaped.
    // Appending a copy puts a formula of the right size and vocabulary in the
    // population for ordinary mutation to edit on later generations, which is
    // how AuRUS reaches a near-duplicate assumption -- through its level-1
    // crossover, which unions conjunct subsets. PEREDUR's crossover draws one
    // conjunct per side and cannot, so the move is mutation's here.
    //
    // Only ASSUME is drawn from, not the whole assumption side: an INITIALLY
    // entry is an initial condition and a REQUIRE entry is lowered under an
    // implicit G, so copying either into ASSUME would change what it says
    // rather than duplicate it. Tombstones are skipped, a deleted conjunct
    // not being part of what the specification asserts.
    //
    // The probability is read before the RandomSource is touched, so at 0 the
    // clone costs no draw and the stream is what it was before it existed.
    if (cfg.tlsf.mutation.p_clone_assumption > 0.0) {
        std::vector<std::size_t> live;
        for (std::size_t index = 0; index < spec.m_assume.size(); ++index) {
            if (!spec.m_assume[index].m_removed) {
                live.push_back(index);
            }
        }
        if (!live.empty() &&
            random_source.next_real() < cfg.tlsf.mutation.p_clone_assumption) {
            tlsf::Specification cloned = spec;
            const std::size_t choice = random_source.next_index(live.size());
            cloned.m_assume.push_back(spec.m_assume[live[choice]]);
            return cloned;
        }
    }
    if (spec.m_inputs.empty()) {
        // With no input there is nothing the environment alone can be obliged
        // to do, and every assumption expressible here would be one the system
        // could defeat.
        return spec;
    }
    tlsf::Specification mutated = spec;
    const Formula body = draw_literal(spec.m_inputs, random_source);
    if (random_source.next_real() >= cfg.mutation.p_conditional_assumption) {
        mutated.m_assume.emplace_back(Formula::make_unary(
            Formula::Kind::Globally,
            Formula::make_unary(Formula::Kind::Eventually, body)));
        return mutated;
    }
    std::vector<std::string> guard_pool = spec.m_inputs;
    guard_pool.insert(guard_pool.end(), spec.m_outputs.begin(),
                      spec.m_outputs.end());
    Formula guard = draw_literal(guard_pool, random_source);
    const Formula consequent = apply_consequent_modality(body, random_source);
    // `G(l -> F l)` and `G(l -> l)` are tautologies, and 30 of the corpus's
    // appended assumptions were one, the guard and the body being drawn
    // independently from overlapping pools. Flipping the guard's polarity
    // costs no draw and yields an assumption that says something. Under X no
    // flip is needed: `G(l -> X l)` is a persistence property, not a tautology.
    if (guard == consequent) {
        guard = Formula::make_unary(Formula::Kind::Not, guard);
        guard.remove_double_negation();
    }
    mutated.m_assume.emplace_back(Formula::make_unary(
        Formula::Kind::Globally,
        Formula::make_binary(Formula::Kind::Implies, guard, consequent)));
    return mutated;
}

// Deletes one live ASSUME conjunct, the mirror of tlsf_add_assumption.
//
// PEREDUR could append an assumption and clone one and never delete one, while
// p_remove_guarantee has done the mirror job on the other side since
// 2026-08-13. The asymmetry looks unintended rather than argued: five of the
// corpus's ideals replace an assumption rather than adding beside it, and a
// specification whose ASSUME section is wrong cannot be repaired by growing it.
//
// Deleting an assumption *strengthens* what the system must achieve, so this
// is the one assumption-side operator that can make a candidate less
// realizable. That is the point of having it -- an assumption the search added
// and then needs gone is otherwise permanent -- but it is why the probability
// defaults low.
//
// Deletes one guarantee-side conjunct (PRESET, ASSERT or GUARANTEE) by
// tombstoning it in place. The slot stays so that crossover still sees a
// matching shape and the similarity objectives keep pairing the same conjuncts;
// erasing it would shift the rest and start comparing unrelated formulae
// against the original.
//
// The mirror of tlsf_add_assumption: that one strengthens the environment, this
// one drops a system obligation. Some repairs are reachable no other way —
// every `drop-*` ideal in examples/ deletes an ASSERT conjunct, and for five
// TLSF subjects that is the only ideal there is.
tlsf::Specification tlsf_remove_guarantee(const tlsf::Specification& spec,
                                          const RandomSource& random_source) {
    tlsf::Specification mutated = spec;
    const auto sections = tlsf::mutable_guarantee_sections_of(mutated);
    const std::vector<Slot> slots = editable_slots(sections);
    assert(!slots.empty());
    const Slot& slot = slots[random_source.next_index(slots.size())];
    (*slot.m_section)[slot.m_index].m_removed = true;
    return mutated;
}

// Both sides take inputs ∪ outputs, so an assumption-side rewrite can keep or
// introduce an output atom (letting a guard drawn by tlsf_add_assumption be
// reshaped rather than overwritten).
std::size_t count_editable_guarantees(const tlsf::Specification& spec) {
    std::size_t total = 0;
    for (const Section* section : tlsf::guarantee_sections_of(spec)) {
        for (const tlsf::SectionEntry& entry : *section) {
            total += entry.m_removed || entry.m_locked ? 0 : 1;
        }
    }
    return total;
}

std::vector<std::string> side_atom_pool(const tlsf::Specification& spec) {
    std::vector<std::string> pool = spec.m_inputs;
    pool.insert(pool.end(), spec.m_outputs.begin(), spec.m_outputs.end());
    return pool;
}

// The atom pool follows the section, not just the side. An initial condition
// is over one side's own signals alone: INITIALLY over the inputs, PRESET over
// the outputs. Every other section keeps the side pool above.
std::vector<std::string> section_atom_pool(const tlsf::Specification& spec,
                                           bool assumption_side,
                                           std::size_t section_index) {
    if (is_initial_condition_section(section_index)) {
        return assumption_side ? spec.m_inputs : spec.m_outputs;
    }
    return side_atom_pool(spec);
}

// The index of @p slot in its side's slot list, which reads the side's three
// sections in order with tombstones included: the numbering of
// tlsf::assumption_slots, tlsf::guarantee_slots and the refused set.
std::size_t flat_index(const std::vector<Section*>& sections,
                       const Slot& slot) {
    std::size_t offset = slot.m_index;
    for (std::size_t i = 0; i < slot.m_section_index; ++i) {
        offset += sections[i]->size();
    }
    return offset;
}

// The slots of @p slots whose conjunct differs from the one at the
// same section and position of @p original, or has none there: the pairing
// tlsf::steps_towards reads.
std::vector<Slot> slots_differing(const std::vector<Slot>& slots,
                                  const std::vector<const Section*>& original) {
    std::vector<Slot> differing;
    for (const Slot& slot : slots) {
        const Section& theirs = *original[slot.m_section_index];
        if (slot.m_index >= theirs.size() || theirs[slot.m_index].m_removed ||
            !((*slot.m_section)[slot.m_index].m_formula ==
              theirs[slot.m_index].m_formula)) {
            differing.push_back(slot);
        }
    }
    return differing;
}

std::vector<const Section*> original_side(const tlsf::Specification& original,
                                          bool assumption_side) {
    if (assumption_side) {
        const auto sections = tlsf::assumption_sections_of(original);
        return {sections[0], sections[1], sections[2]};
    }
    const auto sections = tlsf::guarantee_sections_of(original);
    return {sections[0], sections[1], sections[2]};
}

// Under blame_targeted_slots, narrows @p slots, the live slots of the side
// @p assumption_side names, to those the parent's status aims at, switching
// the side where only the other one has any. Draws nothing.
void narrow_by_blame(tlsf::Specification& mutated,
                     const ParentContextT<tlsf::Specification>* parent,
                     const Config& cfg, bool& assumption_side,
                     std::vector<Section*>& sections,
                     std::vector<Slot>& slots) {
    if (!cfg.mutation.blame_targeted_slots || parent == nullptr ||
        !parent->status.has_value()) {
        return;
    }
    if (!parent->realizable) {
        // Strengthening any assumption can help, so the assumption side keeps
        // every slot. An empty refused set means the walk never graded the
        // parent, so it says nothing about where the conflict lies.
        if (assumption_side || parent->refused_guarantees.empty()) {
            return;
        }
        std::vector<Slot> refused;
        for (const Slot& slot : slots) {
            if (std::binary_search(parent->refused_guarantees.begin(),
                                   parent->refused_guarantees.end(),
                                   flat_index(sections, slot))) {
                refused.push_back(slot);
            }
        }
        if (!refused.empty() && refused.size() < slots.size()) {
            SlotTargetingStats::n_targeted++;
            slots = std::move(refused);
        }
        return;
    }
    if (!cfg.mutation.blame_realizable || parent->original == nullptr) {
        return;
    }
    const tlsf::Specification& original = *parent->original;
    std::vector<Slot> differing =
        slots_differing(slots, original_side(original, assumption_side));
    if (!differing.empty()) {
        if (differing.size() < slots.size()) {
            SlotTargetingStats::n_targeted++;
            slots = std::move(differing);
        }
        return;
    }
    // Only a slot that differs can step back towards the original, so the
    // other side is taken where it holds one and the drawn side does not.
    std::vector<Section*> other = side_sections(mutated, !assumption_side);
    differing = slots_differing(editable_slots(other),
                                original_side(original, !assumption_side));
    if (differing.empty()) {
        return;
    }
    SlotTargetingStats::n_targeted++;
    assumption_side = !assumption_side;
    sections = std::move(other);
    slots = std::move(differing);
}

}  // namespace

tlsf::Specification tlsf_mutate(
    const tlsf::Specification& spec, const RandomSource& random_source,
    const Config& cfg, const ParentContextT<tlsf::Specification>* parent) {
    // Low-probability structural action: add a new environment assumption.
    // Available whenever the assumption atom pool (inputs ∪ outputs) is
    // non-empty, so a spec with outputs but no inputs can still gain one.
    const bool have_assumption_pool =
        !spec.m_inputs.empty() || !spec.m_outputs.empty();
    if (have_assumption_pool &&
        random_source.next_real() < cfg.mutation.p_add_assumption) {
        return tlsf_add_assumption(spec, random_source, cfg);
    }
    // The mirror action: delete a guarantee-side conjunct. Never the last
    // unlocked live one, since a specification with nothing left to guarantee
    // but the locked definitions of its encoding is realizable by doing
    // nothing and is no repair. Without locks this counts the live ones. The
    // probability is read before the draw so that a zero costs no draw at all,
    // which is what lets a config set it to 0 and reproduce a run from before
    // the operator existed.
    if (cfg.mutation.p_remove_guarantee > 0.0 &&
        count_editable_guarantees(spec) > 1 &&
        random_source.next_real() < cfg.mutation.p_remove_guarantee) {
        return tlsf_remove_guarantee(spec, random_source);
    }
    tlsf::Specification mutated = spec;

    // The draw is unconditional and sequenced into its own local so the number
    // of RandomSource draws does not depend on the config -- the determinism
    // goldens pin that stream.
    const double side_draw = random_source.next_real();
    bool assumption_side = side_draw < cfg.tlsf.mutation.p_assumption;
    std::vector<Section*> sections = side_sections(mutated, assumption_side);
    std::vector<Slot> slots = editable_slots(sections);
    if (slots.empty()) {
        // Fall back to the other side when the chosen one has nothing left to
        // rewrite, whether because it is absent or because every conjunct on it
        // has been deleted.
        assumption_side = !assumption_side;
        sections = side_sections(mutated, assumption_side);
        slots = editable_slots(sections);
    }
    if (slots.empty()) {
        return spec;
    }
    narrow_by_blame(mutated, parent, cfg, assumption_side, sections, slots);

    // The atom pool follows the *section*, so the slot is drawn before the
    // pool can be built.
    const std::size_t slot_index = random_source.next_index(slots.size());
    const std::vector<std::string> pool = section_atom_pool(
        mutated, assumption_side, slots[slot_index].m_section_index);
    if (pool.empty()) {
        // Without atoms, mutate_formula's structural rewrites cannot draw a
        // replacement atom; leave the specification unchanged.
        return spec;
    }
    const Slot& slot = slots[slot_index];

    tlsf::SectionEntry& entry = (*slot.m_section)[slot.m_index];
    // The monotone arm is offered before the temporal draw and short-circuits
    // past it, so at p = 0 it costs no draw at all and the breeding stream is
    // byte-identical to what it was before the arm existed -- the same
    // discipline p_remove_guarantee follows above.
    //
    // It is safe in an initial condition without a special case: the rules
    // that introduce a temporal operator fire only at a node that already
    // carries one, and an initial condition has none.
    if (cfg.mutation.p_monotone > 0.0 &&
        random_source.next_real() < cfg.mutation.p_monotone) {
        // A fair coin rather than a side-aligned direction. Repairing
        // unrealizability does mean weakening the guarantee side and
        // strengthening the assumption side, but a search that can only move
        // that way cannot recover from an ancestor that weakened past the
        // ideal, and implies_ideal is lost by overshooting as surely as by
        // never arriving. What this arm is for is comparability -- the
        // 2026-08-14 audit read best_relation as incomparable on 47.7% of
        // PEREDUR's runs against AuRUS's 2.6% -- and both directions deliver
        // that equally, leaving the fitness function to pick between them.
        // AuRUS draws its two monotone visitors with equal probability for
        // the same reason, which is why this arm does not align its direction
        // with the side the way the FRETISH timing rewrite does.
        const bool weaken = random_source.next_bool();
        entry.m_formula = monotone_rewrite(
            entry.m_formula,
            weaken ? MonotoneDirection::Weaken : MonotoneDirection::Strengthen,
            pool, random_source);
        return mutated;
    }
    // An initial condition must stay propositional, so it takes the rewrite
    // that preserves the temporal skeleton — of which it has none — rather
    // than the one that introduces operators. The short circuit is deliberate:
    // an initial condition costs no temporal draw at all.
    const bool initial_condition =
        is_initial_condition_section(slot.m_section_index);
    const bool temporal =
        !initial_condition &&
        random_source.next_real() < cfg.tlsf.mutation.p_temporal;
    entry.m_formula =
        temporal
            ? mutate_temporal(entry.m_formula, pool, random_source)
            : mutate_propositional_parts(entry.m_formula, pool, random_source);
    return mutated;
}

tlsf::Specification tlsf_simplify(tlsf::Specification spec) {
    for (tlsf::Section* section : tlsf::mutable_sections_of(spec)) {
        for (tlsf::SectionEntry& entry : *section) {
            // Deleted conjuncts are left as they are. Nothing reads their
            // content again, so rewriting it buys nothing. Locked ones keep
            // the form their reader wrote.
            if (entry.m_removed || entry.m_locked) {
                continue;
            }
            entry.m_formula.simplify();
        }
    }
    return spec;
}
