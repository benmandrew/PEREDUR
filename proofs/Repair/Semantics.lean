/-!
# Strategies, realisability and well-separation

The model of §2.3. A letter is a pair of an input valuation `I` and an output
valuation `O`; the types are abstract, so `2^I` and `2^O` of the paper are any
instance. A formula is modelled by its meaning: a predicate on a trace and a
position. Every LTL formula denotes one, and nothing below depends on the
syntax, so the results hold for LTL and for any other trace property.

A system strategy reads the inputs so far, the current one included, and
returns an output (a Mealy strategy). An environment strategy reads the
outputs so far and returns the next input. Together they fix one trace.
-/

namespace Repair

variable {I O : Type}

abbrev Trace (I O : Type) := Nat → I × O

/-- A formula, by its meaning: whether it holds of a trace at a position. -/
abbrev Formula (I O : Type) := Trace I O → Nat → Prop

/-- `σ : (2^I)^+ → 2^O`: the argument ends with the current input. -/
abbrev SysStrategy (I O : Type) := List I → O

/-- `τ : (2^O)^* → 2^I`. -/
abbrev EnvStrategy (I O : Type) := List O → I

/-- The inputs and outputs of the first `n` steps of the play. -/
def history (σ : SysStrategy I O) (τ : EnvStrategy I O) : Nat → List I × List O
  | 0 => ([], [])
  | n + 1 =>
    let h := history σ τ n
    let i := τ h.2
    (h.1 ++ [i], h.2 ++ [σ (h.1 ++ [i])])

/-- `π(σ, τ)`: at step `n` the environment moves on the outputs so far, then
the system answers on the inputs so far and the new one. -/
def play (σ : SysStrategy I O) (τ : EnvStrategy I O) : Trace I O := fun n =>
  let h := history σ τ n
  let i := τ h.2
  (i, σ (h.1 ++ [i]))

/-! ## Connectives and temporal operators -/

def Formula.and (φ ψ : Formula I O) : Formula I O := fun t n => φ t n ∧ ψ t n
def Formula.imp (φ ψ : Formula I O) : Formula I O := fun t n => φ t n → ψ t n
def Formula.not (φ : Formula I O) : Formula I O := fun t n => ¬ φ t n

/-- `⋀ l`, with `⋀ [] = true`. -/
def conj (l : List (Formula I O)) : Formula I O := fun t n => ∀ φ ∈ l, φ t n

/-- `□ φ`. -/
def always (φ : Formula I O) : Formula I O := fun t n => ∀ m, n ≤ m → φ t m

/-- `φ W ψ`: `φ` holds until `ψ` does, or forever. -/
def wuntil (φ ψ : Formula I O) : Formula I O := fun t n =>
  (∀ m, n ≤ m → φ t m) ∨
    ∃ m, n ≤ m ∧ ψ t m ∧ ∀ k, n ≤ k → k < m → φ t k

/-! ## Satisfaction, implication and the two games -/

/-- `φ` holds of some trace. -/
def Satisfiable (φ : Formula I O) : Prop := ∃ t, φ t 0

/-- `φ ⇒ ψ`: every trace that satisfies `φ` satisfies `ψ`. -/
def Implies (φ ψ : Formula I O) : Prop := ∀ t, φ t 0 → ψ t 0

/-- Definition `def:realisable`: some system strategy wins against every
environment strategy. -/
def Realisable (φ : Formula I O) : Prop :=
  ∃ σ : SysStrategy I O, ∀ τ : EnvStrategy I O, φ (play σ τ) 0

/-- Definition `def:wellsep`, given the conjunction of the assumptions: the
system cannot force their violation, as every system strategy meets some
environment strategy that keeps them. -/
def WellSeparated (asm : Formula I O) : Prop :=
  ∀ σ : SysStrategy I O, ∃ τ : EnvStrategy I O, asm (play σ τ) 0

/-- `wsreal`: realisable and well-separated. -/
def WsReal (asm φ : Formula I O) : Prop := Realisable φ ∧ WellSeparated asm

/-! ## Proposition `prop:closure` -/

/-- Part 1: realisability is closed under weakening. -/
theorem Realisable.mono {φ ψ : Formula I O} (h : Implies φ ψ)
    (hφ : Realisable φ) : Realisable ψ := by
  obtain ⟨σ, hσ⟩ := hφ
  exact ⟨σ, fun τ => h _ (hσ τ)⟩

/-- Part 2: well-separation survives weakening the assumptions. -/
theorem WellSeparated.mono {a b : Formula I O} (h : Implies a b)
    (ha : WellSeparated a) : WellSeparated b := by
  intro σ
  obtain ⟨τ, hτ⟩ := ha σ
  exact ⟨τ, h _ hτ⟩

/-- Part 3: a well-separated realisable specification has a trace on which
the assumptions and the specification both hold. No determinacy is needed. -/
theorem WsReal.satisfiable {asm φ : Formula I O} (h : WsReal asm φ) :
    Satisfiable (asm.and φ) := by
  obtain ⟨⟨σ, hσ⟩, hws⟩ := h
  obtain ⟨τ, hτ⟩ := hws σ
  exact ⟨play σ τ, hτ, hσ τ⟩

end Repair
