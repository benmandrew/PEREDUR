import Repair.Semantics
import Repair.Walk

/-!
# Removing guarantees weakens a specification

A repair that deletes guarantee formulae must leave a specification at least
as easy to realise. That holds for Eq. (1) and for both TLSF lowerings of §2.1,
because guarantees occur only positively in each.
-/

namespace Repair

variable {I O : Type}

theorem conj_anti {P Q : List (Formula I O)} (h : Subset P Q) (t : Trace I O) (n : Nat) :
    conj Q t n → conj P t n :=
  fun hQ φ hφ => hQ φ (h φ hφ)

/-- Eq. (1): `⋀ A → ⋀ G`. -/
def eq1 (A G : List (Formula I O)) : Formula I O := (conj A).imp (conj G)

theorem eq1_anti (A : List (Formula I O)) {G G' : List (Formula I O)}
    (h : Subset G' G) : Implies (eq1 A G) (eq1 A G') :=
  fun t hG ha => conj_anti h t 0 (hG ha)

/-- The six sections of a TLSF specification: `θe` INITIALLY, `ψe` REQUIRE,
`φe` ASSUME on the environment side, and `θs` PRESET, `ψs` ASSERT,
`φs` GUARANTEE on the system side. -/
structure Tlsf (I O : Type) where
  θe : List (Formula I O)
  ψe : List (Formula I O)
  φe : List (Formula I O)
  θs : List (Formula I O)
  ψs : List (Formula I O)
  φs : List (Formula I O)

/-- `S'` keeps a subset of each system section of `S` and the environment
sections whole. -/
def Tlsf.Weakens (S' S : Tlsf I O) : Prop :=
  S'.θe = S.θe ∧ S'.ψe = S.ψe ∧ S'.φe = S.φe ∧
    Subset S'.θs S.θs ∧ Subset S'.ψs S.ψs ∧ Subset S'.φs S.φs

/-- Eq. (tlsf-standard):
`θe → (θs ∧ ((□ψe ∧ φe) → (□ψs ∧ φs)))`. -/
def Tlsf.standard (S : Tlsf I O) : Formula I O :=
  (conj S.θe).imp ((conj S.θs).and
    (((always (conj S.ψe)).and (conj S.φe)).imp
      ((always (conj S.ψs)).and (conj S.φs))))

/-- Eq. (tlsf-strict):
`θe → (θs ∧ (ψs W ¬ψe) ∧ ((□ψe ∧ φe) → φs))`. -/
def Tlsf.strict (S : Tlsf I O) : Formula I O :=
  (conj S.θe).imp ((conj S.θs).and
    ((wuntil (conj S.ψs) (conj S.ψe).not).and
      (((always (conj S.ψe)).and (conj S.φe)).imp (conj S.φs))))

theorem Tlsf.standard_anti {S S' : Tlsf I O} (h : S'.Weakens S) :
    Implies S.standard S'.standard := by
  obtain ⟨he, hr, ha, hθ, hψ, hφ⟩ := h
  intro t hS h0
  rw [he] at h0
  obtain ⟨hθs, hrest⟩ := hS h0
  refine ⟨conj_anti hθ t 0 hθs, fun ⟨hre, hae⟩ => ?_⟩
  rw [hr] at hre; rw [ha] at hae
  obtain ⟨hψs, hφs⟩ := hrest ⟨hre, hae⟩
  exact ⟨fun m hm => conj_anti hψ t m (hψs m hm), conj_anti hφ t 0 hφs⟩

theorem Tlsf.strict_anti {S S' : Tlsf I O} (h : S'.Weakens S) :
    Implies S.strict S'.strict := by
  obtain ⟨he, hr, ha, hθ, hψ, hφ⟩ := h
  intro t hS h0
  rw [he] at h0
  obtain ⟨hθs, hw, hrest⟩ := hS h0
  refine ⟨conj_anti hθ t 0 hθs, ?_, fun ⟨hre, hae⟩ => ?_⟩
  · rw [hr]
    rcases hw with hall | ⟨m, hm, hstop, hbefore⟩
    · exact Or.inl fun m hm => conj_anti hψ t m (hall m hm)
    · exact Or.inr ⟨m, hm, hstop, fun k hk hkm => conj_anti hψ t k (hbefore k hk hkm)⟩
  · rw [hr] at hre; rw [ha] at hae
    exact conj_anti hφ t 0 (hrest ⟨hre, hae⟩)

end Repair
