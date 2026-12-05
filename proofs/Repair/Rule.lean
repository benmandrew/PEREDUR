import Repair.Closure

/-!
# The TLSF pair-order rule is sound

The model of `tlsf::spec_implies_by_rule` (`src/tlsf/implication.cpp`). A
section is the list of its live entries, so a tombstone or an empty section is
`true`. The rule proves a section implication `X ⇒ Y` one entry `y` of `Y` at a
time (`section_proves`): by an entry of `X` with the same key, by one entry of
`X` that `imp` proves implies `y`, or by `X`'s conjunction, which `conjImp`
proves implies `y`. The two oracles stand for `requirement_implies` and
`formula_implies_syntactically`, Spot's syntactic implication, which is sound
by Spot's own account: they enter as hypotheses.

A system section of `S` proves the same section of `S'`, and an environment
section of `S'` the same section of `S`. `rule_sound` shows that this gives
the pair order, and with (L1) the implication of the lowerings.
-/

namespace Repair

variable {I O : Type}

/-- `section_proves` for every entry of `Y`. -/
def SectionProves (imp : Formula I O → Formula I O → Prop)
    (conjImp : List (Formula I O) → Formula I O → Prop) (X Y : List (Formula I O)) : Prop :=
  ∀ y ∈ Y, y ∈ X ∨ (∃ x ∈ X, imp x y) ∨ conjImp X y

/-- The oracles are sound. -/
structure Oracles (imp : Formula I O → Formula I O → Prop)
    (conjImp : List (Formula I O) → Formula I O → Prop) : Prop where
  imp_sound : ∀ x y, imp x y → Entails x y
  conj_sound : ∀ X y, conjImp X y → Entails (conj X) y

variable {imp : Formula I O → Formula I O → Prop}
  {conjImp : List (Formula I O) → Formula I O → Prop}

/-- Each way of proving an entry shows that `X` implies it, so `X` implies
the conjunction of `Y`. -/
theorem sectionProves_sound (ho : Oracles imp conjImp) {X Y : List (Formula I O)}
    (h : SectionProves imp conjImp X Y) : Entails (conj X) (conj Y) := by
  intro t n hX y hy
  rcases h y hy with hmem | ⟨x, hx, hxy⟩ | hc
  · exact hX y hmem
  · exact ho.imp_sound x y hxy t n (hX x hx)
  · exact ho.conj_sound X y hc t n hX

/-- `spec_implies_by_rule`: every system section of `S` proves the same
section of `S'`, and every environment section of `S'` the same section of
`S`. -/
def RuleProves (imp : Formula I O → Formula I O → Prop)
    (conjImp : List (Formula I O) → Formula I O → Prop) (S S' : Tlsf I O) : Prop :=
  SectionProves imp conjImp S'.θe S.θe ∧ SectionProves imp conjImp S'.ψe S.ψe ∧
    SectionProves imp conjImp S'.φe S.φe ∧ SectionProves imp conjImp S.θs S'.θs ∧
    SectionProves imp conjImp S.ψs S'.ψs ∧ SectionProves imp conjImp S.φs S'.φs

/-- The rule proves the pair order. -/
theorem rule_sound (ho : Oracles imp conjImp) {S S' : Tlsf I O}
    (h : RuleProves imp conjImp S S') : S.PairLe S' := by
  obtain ⟨h1, h2, h3, h4, h5, h6⟩ := h
  exact ⟨sectionProves_sound ho h1, sectionProves_sound ho h2, sectionProves_sound ho h3,
    sectionProves_sound ho h4, sectionProves_sound ho h5, sectionProves_sound ho h6⟩

/-- Under either lowering, the rule proves the implication of the lowered
formulae. -/
theorem rule_standard (ho : Oracles imp conjImp) {S S' : Tlsf I O}
    (h : RuleProves imp conjImp S S') : Implies S.standard S'.standard :=
  Tlsf.standard_l1 (rule_sound ho h)

theorem rule_strict (ho : Oracles imp conjImp) {S S' : Tlsf I O}
    (h : RuleProves imp conjImp S S') : Implies S.strict S'.strict :=
  Tlsf.strict_l1 (rule_sound ho h)

end Repair
