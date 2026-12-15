import Repair.Rule

/-!
# Lemma `lem:spec-order`: a rule proof gives the implication order

The model of `spec_implies_by_rule` and `rule_cover`
(`src/filter/implication_check.cpp`). A specification holds its assumptions and
its guarantees in slots, and an emptied slot (`m_removed`) is `none`. A
requirement `r` in slot `i` is covered by the slots `X` when a live entry of
`X` has the same lowering as `r`, or the entry in slot `i` of `X` is live and
the rule proves that it implies `r` (`Covered`). `S'` is proved to imply `S''`
when every live assumption of `S'` is covered by the assumptions of `S''`, and
every live guarantee of `S''` by the guarantees of `S'` (`SlotProves`).

The requirement type `R` and its lowering `low` are arbitrary, so this holds of
FRETish, where `requirement_implies` is the rule and `Fretish.reach_sound`
proves its chain search sound. The rule enters as the hypothesis `RuleSound`,
as the lemma states it. `slotProves_sound` gives the pair order of plain pairs
and `slotProves_implies` the implication of Eq. (1). The TLSF case of the lemma
is `rule_sound`, `rule_standard` and `rule_strict` (`Repair/Rule.lean`).
-/

namespace Repair

variable {I O R : Type}

/-- A specification in slots; `none` is an emptied slot. -/
structure Slotted (R : Type) where
  asm : List (Option R)
  guar : List (Option R)

/-- The live entries of a list of slots. -/
def live (X : List (Option R)) : List R := X.filterMap id

theorem mem_live {X : List (Option R)} {x : R} : x ∈ live X ↔ some x ∈ X := by
  simp [live]

/-- `rule_cover`: `r` in slot `i` is covered by the slots `X`. -/
def Covered (low : R → Formula I O) (imp : R → R → Prop) (X : List (Option R))
    (i : Nat) (r : R) : Prop :=
  (∃ x ∈ live X, low x = low r) ∨ (∃ x, X[i]? = some (some x) ∧ imp x r)

/-- `spec_implies_by_rule`: `S'` is proved to imply `S''`. -/
def SlotProves (low : R → Formula I O) (imp : R → R → Prop) (S' S'' : Slotted R) : Prop :=
  (∀ i a, S'.asm[i]? = some (some a) → Covered low imp S''.asm i a) ∧
    (∀ i g, S''.guar[i]? = some (some g) → Covered low imp S'.guar i g)

/-- The rule is sound: what it proves, the lowerings imply. -/
def RuleSound (low : R → Formula I O) (imp : R → R → Prop) : Prop :=
  ∀ x r, imp x r → Implies (low x) (low r)

/-- The lowered plain pair: the lowerings of the live assumptions and of the
live guarantees. -/
def Slotted.lower (low : R → Formula I O) (S : Slotted R) : Plain I O :=
  ((live S.asm).map low, (live S.guar).map low)

variable {low : R → Formula I O} {imp : R → R → Prop}

/-- If every live entry of `Y` is covered by the slots `X`, then the
conjunction of `X`'s live lowerings implies that of `Y`'s. -/
theorem covered_conj (hr : RuleSound low imp) {X Y : List (Option R)}
    (h : ∀ i y, Y[i]? = some (some y) → Covered low imp X i y) :
    Implies (conj ((live X).map low)) (conj ((live Y).map low)) := by
  intro t hX φ hφ
  obtain ⟨y, hy, rfl⟩ := List.mem_map.mp hφ
  obtain ⟨i, hi⟩ := List.mem_iff_getElem?.mp (mem_live.mp hy)
  have hXat : ∀ x ∈ live X, low x t 0 := fun x hx => hX (low x) (List.mem_map_of_mem hx)
  rcases h i y hi with ⟨x, hx, heq⟩ | ⟨x, hxi, himp⟩
  · exact heq ▸ hXat x hx
  · have hx : x ∈ live X := mem_live.mpr (List.mem_of_getElem? hxi)
    exact hr x y himp t (hXat x hx)

/-- Lemma `lem:spec-order` for slotted specifications: if `S' ⊑ S''`, then
`S'` precedes `S''` in the pair order, `⋀A'' ⇒ ⋀A'` and `⋀G' ⇒ ⋀G''`. -/
theorem slotProves_sound (hr : RuleSound low imp) {S' S'' : Slotted R}
    (h : SlotProves low imp S' S'') :
    Lowering.plain.le (S'.lower low) (S''.lower low) :=
  ⟨covered_conj hr h.1, covered_conj hr h.2⟩

/-- With (L1), the lowering of `S'` by Eq. (1) implies that of `S''`. -/
theorem slotProves_implies (hr : RuleSound low imp) {S' S'' : Slotted R}
    (h : SlotProves low imp S' S'') :
    Implies (Lowering.plain.sem (S'.lower low)) (Lowering.plain.sem (S''.lower low)) :=
  Lowering.plain.l1 _ _ (slotProves_sound hr h)

end Repair
