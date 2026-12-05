import Repair.Semantics
import Repair.Lowering

/-!
# Lowerings and Proposition `prop:closure`

Definition `def:lowering` asks two things of a lowering `⟦·⟧`:

* (L1) `S ⇒ S'` in the pair order gives `⟦S⟧ ⇒ ⟦S'⟧`;
* (L2) `⟦S⟧ ∧ ⋀A ⇒ ⋀G`.

`Lowering` packages a lowering with its pair order, its two sides and both
properties. `Lowering.plain` is Eq. (1) over plain pairs, and
`Lowering.standard` and `Lowering.strict` are the two TLSF lowerings over the
pair order section by section; each is proved to have (L1) and (L2). The
proposition then holds of every lowering, as the paper states it.

A TLSF section is compared by `Entails`, implication at every position of every
trace. For LTL formulae this is `Implies`, since every suffix of a trace is a
trace; the model's formulae are arbitrary trace properties, so the stronger
form is the one the sections under `□` need.
-/

namespace Repair

variable {I O : Type}

/-- `φ` implies `ψ` at every position of every trace. -/
def Entails (φ ψ : Formula I O) : Prop := ∀ t n, φ t n → ψ t n

theorem Entails.implies {φ ψ : Formula I O} (h : Entails φ ψ) : Implies φ ψ := fun t => h t 0

/-- Definition `def:lowering`, with the pair order `le` and the two sides. -/
structure Lowering (I O Spec : Type) where
  asm : Spec → Formula I O
  guar : Spec → Formula I O
  sem : Spec → Formula I O
  le : Spec → Spec → Prop
  l1 : ∀ S S', le S S' → Implies (sem S) (sem S')
  l2 : ∀ S t, asm S t 0 → sem S t 0 → guar S t 0

/-! ## Proposition `prop:closure` -/

variable {Spec : Type} (L : Lowering I O Spec) {S S' : Spec}

/-- Part 1. -/
theorem Lowering.realisable_closed (h : L.le S S') (hr : Realisable (L.sem S)) :
    Realisable (L.sem S') :=
  hr.mono (L.l1 S S' h)

/-- Part 2. -/
theorem Lowering.wellSeparated_closed (h : Implies (L.asm S) (L.asm S'))
    (hws : WellSeparated (L.asm S)) : WellSeparated (L.asm S') :=
  hws.mono h

/-- Part 3: `⋀(A ∪ G)` is satisfiable. -/
theorem Lowering.wsreal_satisfiable (h : WsReal (L.asm S) (L.sem S)) :
    Satisfiable ((L.asm S).and (L.guar S)) := by
  obtain ⟨t, ha, hs⟩ := h.satisfiable
  exact ⟨t, ha, L.l2 S t ha hs⟩

/-- The output climb (`sec:climb`): a step refused as unrealisable rules out
everything that implies it, so no specification stronger than a refused step
is realisable. -/
theorem Lowering.refused_closed {X Y : Spec} (h : L.le Y X) (hX : ¬ Realisable (L.sem X)) :
    ¬ Realisable (L.sem Y) :=
  fun hY => hX (L.realisable_closed h hY)

/-! ## Eq. (1) over plain pairs -/

/-- A plain pair: the assumptions and the guarantees. -/
abbrev Plain (I O : Type) := List (Formula I O) × List (Formula I O)

/-- Eq. (1) has (L1) and (L2) under the pair order of plain pairs:
`⋀A' ⇒ ⋀A` and `⋀G ⇒ ⋀G'`. -/
def Lowering.plain : Lowering I O (Plain I O) where
  asm S := conj S.1
  guar S := conj S.2
  sem S := eq1 S.1 S.2
  le S S' := Implies (conj S'.1) (conj S.1) ∧ Implies (conj S.2) (conj S'.2)
  l1 := fun _ _ ⟨ha, hg⟩ t hS hA' => hg t (hS (ha t hA'))
  l2 := fun _ _ ha hS => hS ha

/-! ## The two TLSF lowerings -/

/-- The system side: `θs ∧ □ψs ∧ φs`. -/
def Tlsf.guar (S : Tlsf I O) : Formula I O :=
  (conj S.θs).and ((always (conj S.ψs)).and (conj S.φs))

/-- The environment side: `θe ∧ □ψe ∧ φe`. -/
def Tlsf.env (S : Tlsf I O) : Formula I O :=
  (conj S.θe).and ((always (conj S.ψe)).and (conj S.φe))

/-- The pair order on TLSF specifications: each system section of `S` implies
the same section of `S'`, and each environment section of `S'` the same
section of `S`. -/
def Tlsf.PairLe (S S' : Tlsf I O) : Prop :=
  Entails (conj S'.θe) (conj S.θe) ∧ Entails (conj S'.ψe) (conj S.ψe) ∧
    Entails (conj S'.φe) (conj S.φe) ∧ Entails (conj S.θs) (conj S'.θs) ∧
    Entails (conj S.ψs) (conj S'.ψs) ∧ Entails (conj S.φs) (conj S'.φs)

theorem always_entails {φ ψ : Formula I O} (h : Entails φ ψ) : Entails (always φ) (always ψ) :=
  fun t _ hφ m hm => h t m (hφ m hm)

theorem Tlsf.standard_l1 {S S' : Tlsf I O} (h : S.PairLe S') : Implies S.standard S'.standard := by
  obtain ⟨hθe, hψe, hφe, hθs, hψs, hφs⟩ := h
  intro t hS h0
  obtain ⟨hθ, hrest⟩ := hS (hθe t 0 h0)
  refine ⟨hθs t 0 hθ, fun ⟨hre, hae⟩ => ?_⟩
  obtain ⟨hψ, hφ⟩ := hrest ⟨always_entails hψe t 0 hre, hφe t 0 hae⟩
  exact ⟨always_entails hψs t 0 hψ, hφs t 0 hφ⟩

theorem Tlsf.strict_l1 {S S' : Tlsf I O} (h : S.PairLe S') : Implies S.strict S'.strict := by
  obtain ⟨hθe, hψe, hφe, hθs, hψs, hφs⟩ := h
  intro t hS h0
  obtain ⟨hθ, hw, hrest⟩ := hS (hθe t 0 h0)
  refine ⟨hθs t 0 hθ, ?_, fun ⟨hre, hae⟩ =>
    hφs t 0 (hrest ⟨always_entails hψe t 0 hre, hφe t 0 hae⟩)⟩
  rcases hw with hall | ⟨m, hm, hstop, hbefore⟩
  · exact Or.inl fun m hm => hψs t m (hall m hm)
  · exact Or.inr ⟨m, hm, fun h => hstop (hψe t m h), fun k hk hkm => hψs t k (hbefore k hk hkm)⟩

theorem Tlsf.standard_l2 (S : Tlsf I O) (t : Trace I O) (ha : S.env t 0)
    (hS : S.standard t 0) : S.guar t 0 := by
  obtain ⟨hθe, hψe, hφe⟩ := ha
  obtain ⟨hθs, hrest⟩ := hS hθe
  exact ⟨hθs, hrest ⟨hψe, hφe⟩⟩

theorem Tlsf.strict_l2 (S : Tlsf I O) (t : Trace I O) (ha : S.env t 0)
    (hS : S.strict t 0) : S.guar t 0 := by
  obtain ⟨hθe, hψe, hφe⟩ := ha
  obtain ⟨hθs, hw, hrest⟩ := hS hθe
  refine ⟨hθs, ?_, hrest ⟨hψe, hφe⟩⟩
  rcases hw with hall | ⟨m, hm, hstop, _⟩
  · exact hall
  · exact (hstop (hψe m hm)).elim

def Lowering.standard : Lowering I O (Tlsf I O) where
  asm := Tlsf.env
  guar := Tlsf.guar
  sem := Tlsf.standard
  le := Tlsf.PairLe
  l1 := fun _ _ => Tlsf.standard_l1
  l2 := Tlsf.standard_l2

def Lowering.strict : Lowering I O (Tlsf I O) where
  asm := Tlsf.env
  guar := Tlsf.guar
  sem := Tlsf.strict
  le := Tlsf.PairLe
  l1 := fun _ _ => Tlsf.strict_l1
  l2 := Tlsf.strict_l2

end Repair
