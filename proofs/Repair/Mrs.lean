import Repair.Walk
import Repair.Lowering
import Repair.Closure

/-!
# The MRS status score, `f_rws`

The engine's `status_score_mrs` (`src/fitness/status.cpp`) scores a candidate
`S' = (A', G')` with `n` guarantee parts as follows.

1. If a component formula is unsatisfiable, the score is 0.
2. Otherwise, if `n = 0`, the score is 1.
3. Otherwise, if the whole specification is unsatisfiable, the score is 0.
4. Otherwise the walk of `Repair/Walk.lean` runs over the parts in the
   admission order, with the oracle `wsreal(S'[K])`, and the score is
   `|K_n| / n`.

`score` returns that fraction as (numerator, denominator). The model reads
every query as decided. The engine reads an undecided component query as
unsatisfiable and an undecided realisability query as unrealisable, and lets
an undecided whole-specification query pass; under timeouts the theorems
describe the scores the engine would give with a longer budget.

The two screens enter as propositions `compFail` and `wholeFail`, with the one
fact the proofs need: each fails only when the assumptions and the whole
specification have no trace in common.
-/

namespace Repair

attribute [local instance] Classical.propDecidable

variable {I O P : Type}

/-- The specifications `S'[K]` that keep a list `K` of the guarantee parts.
The assumption side is fixed, and keeping fewer parts weakens the
specification. `guar K` is the conjunction of the parts in `K` as the
paper's `⋀G` reads them, and `l2` is property (L2) of the lowering. -/
structure Family (I O P : Type) where
  asm : Formula I O
  spec : List P → Formula I O
  guar : List P → Formula I O
  anti : ∀ X Y, Subset X Y → Implies (spec Y) (spec X)
  l2 : ∀ K t, asm t 0 → spec K t 0 → guar K t 0

/-- The walk's oracle: `wsreal(S'[K])`. -/
def Family.ok (F : Family I O P) (K : List P) : Prop := WsReal F.asm (F.spec K)

/-- Lemma `lem:mrs`, part 1: the accepted sets are closed downwards. -/
theorem Family.mono (F : Family I O P) : Mono F.ok := by
  intro X Y hXY ⟨hr, hws⟩
  exact ⟨hr.mono (F.anti X Y hXY), hws⟩

/-- Eq. (1) as a family whose parts are the guarantee formulae. -/
def Family.eq1 (A : List (Formula I O)) : Family I O (Formula I O) where
  asm := conj A
  spec := Repair.eq1 A
  guar := conj
  anti := fun _ _ h => eq1_anti A h
  l2 := fun _ _ ha hs => hs ha

/-! ## TLSF families

A part of a TLSF specification is a formula of one of its system sections. -/

inductive SysSection | preset | assert | guarantee
  deriving DecidableEq

/-- The formulae of section `s` among the parts `K`. -/
def pick (s : SysSection) (K : List (SysSection × Formula I O)) : List (Formula I O) :=
  K.filterMap fun p => if p.1 = s then some p.2 else none

theorem pick_sub (s : SysSection) {X Y : List (SysSection × Formula I O)}
    (h : Subset X Y) : Subset (pick s X) (pick s Y) := by
  intro φ hφ
  simp only [pick, List.mem_filterMap] at hφ ⊢
  obtain ⟨p, hp, hq⟩ := hφ
  exact ⟨p, h p hp, hq⟩

/-- `S` with its system sections replaced by the parts `K`. -/
def Tlsf.keep (S : Tlsf I O) (K : List (SysSection × Formula I O)) : Tlsf I O :=
  { S with θs := pick .preset K, ψs := pick .assert K, φs := pick .guarantee K }

theorem Tlsf.keep_weakens (S : Tlsf I O) {X Y : List (SysSection × Formula I O)}
    (h : Subset X Y) : (S.keep X).Weakens (S.keep Y) :=
  ⟨rfl, rfl, rfl, pick_sub _ h, pick_sub _ h, pick_sub _ h⟩

/-- The environment side: `θe ∧ □ψe ∧ φe`. -/
def Tlsf.asm (S : Tlsf I O) : Formula I O :=
  (conj S.θe).and ((always (conj S.ψe)).and (conj S.φe))

def Family.standard (S : Tlsf I O) : Family I O (SysSection × Formula I O) where
  asm := S.asm
  spec := fun K => (S.keep K).standard
  guar := fun K => (S.keep K).guar
  anti := fun _ _ h => Tlsf.standard_anti (S.keep_weakens h)
  l2 := fun K t ha hs => Tlsf.standard_l2 (S.keep K) t ha hs

def Family.strict (S : Tlsf I O) : Family I O (SysSection × Formula I O) where
  asm := S.asm
  spec := fun K => (S.keep K).strict
  guar := fun K => (S.keep K).guar
  anti := fun _ _ h => Tlsf.strict_anti (S.keep_weakens h)
  l2 := fun K t ha hs => Tlsf.strict_l2 (S.keep K) t ha hs

/-! ## The score -/

/-- `f_rws` as (numerator, denominator). -/
noncomputable def score (F : Family I O P) (compFail wholeFail : Prop)
    (G ord : List P) : Nat × Nat :=
  if compFail then (0, max 1 G.length)
  else if G = [] then (1, 1)
  else if wholeFail then (0, G.length)
  else ((walk F.ok ord).length, G.length)

/-- The screens fail only on a specification with no trace that satisfies
both the assumptions and the specification. -/
def Sound (F : Family I O P) (G : List P) (fail : Prop) : Prop :=
  fail → ¬ Satisfiable (F.asm.and (F.spec G))

/-- Lemma `lem:mrs`, part 2: if `S'[∅]` is well-separated and realisable,
then `K_n` is accepted and adding any part it rejected is not. -/
theorem walk_maximal (F : Family I O P) (ord : List P) (h0 : F.ok []) :
    F.ok (walk F.ok ord) ∧
      ∀ p ∈ ord, p ∉ walk F.ok ord → ¬ F.ok (walk F.ok ord ++ [p]) :=
  ⟨walkFrom_ok ord h0, fun p hp hn => walkFrom_maximal F.mono [] ord p hp hn⟩

/-- The score past the screens is the walk's. -/
theorem score_walk (F : Family I O P) {compFail wholeFail : Prop} {G ord : List P}
    (hc : ¬ compFail) (hG : G ≠ []) (hw : ¬ wholeFail) :
    score F compFail wholeFail G ord = ((walk F.ok ord).length, G.length) := by
  simp [score, hc, hG, hw]

/-- Lemma `lem:mrs`, part 3: for `n ≥ 1`, the score is 1 exactly when
`S'` is well-separated and realisable. -/
theorem score_one_iff (F : Family I O P) {compFail wholeFail : Prop}
    {G ord : List P} (hG : G ≠ []) (hord : ord.Perm G)
    (hc : Sound F G compFail) (hw : Sound F G wholeFail) :
    (score F compFail wholeFail G ord).1 = (score F compFail wholeFail G ord).2 ↔
      F.ok G := by
  have hsub : Subset ord G := fun x hx => hord.mem_iff.mp hx
  have hsub' : Subset G ord := fun x hx => hord.mem_iff.mpr hx
  have hlen : ord.length = G.length := hord.length_eq
  have hne : ord ≠ [] := by
    intro h; subst h; exact hG (List.Perm.nil_eq hord).symm
  constructor
  · intro h
    by_cases hcf : compFail
    · simp only [score, hcf, if_true] at h; omega
    by_cases hwf : wholeFail
    · have hpos : 0 < G.length := List.length_pos_iff.mpr hG
      simp only [score, hcf, hG, hwf, if_true, if_false] at h; omega
    rw [score_walk F hcf hG hwf] at h
    have heq := walk_eq_of_length (ok := F.ok) ord (by simp only at h; omega)
    exact (F.mono.congr hsub hsub').mp (ok_of_walk_eq ord hne heq)
  · intro hok
    have hsat := hok.satisfiable
    have hcf : ¬ compFail := fun h => hc h hsat
    have hwf : ¬ wholeFail := fun h => hw h hsat
    rw [score_walk F hcf hG hwf]
    have hord_ok : F.ok ord := (F.mono.congr hsub hsub').mpr hok
    simp only [walk_full F.mono ord hord_ok, hlen]

/-- Lemma `lem:mrs`, part 4: for `n ≥ 1`, a specification that is not
well-separated scores 0. -/
theorem score_zero_of_not_ws (F : Family I O P) {compFail wholeFail : Prop}
    {G ord : List P} (hG : G ≠ []) (hws : ¬ WellSeparated F.asm) :
    (score F compFail wholeFail G ord).1 = 0 := by
  by_cases hcf : compFail
  · simp [score, hcf]
  by_cases hwf : wholeFail
  · simp [score, hcf, hG, hwf]
  rw [score_walk F hcf hG hwf]
  have hnone : ∀ K, ¬ F.ok K := fun _ h => hws h.2
  simp [walk, walkFrom_none hnone]

/-- With no guarantee parts the engine scores 1, whatever the assumptions:
the implication has a `true` consequent. Part 3 therefore needs `n ≥ 1`. -/
theorem score_nil (F : Family I O P) {compFail wholeFail : Prop} (ord : List P)
    (hc : ¬ compFail) : score F compFail wholeFail [] ord = (1, 1) := by
  simp [score, hc]

/-! ## The score as the paper defines it

Eq. (status) has one screen, that `⋀(A' ∪ G')` is unsatisfiable, and no
component screen. By (L2) that screen meets `Sound`, so `score_one_iff`
holds of it with no further hypothesis. -/

/-- The paper's screen meets `Sound`. -/
theorem Family.sound_screen (F : Family I O P) (G : List P) :
    Sound F G (¬ Satisfiable (F.asm.and (F.guar G))) :=
  fun hf ⟨t, ha, hs⟩ => hf ⟨t, ha, F.l2 G t ha hs⟩

/-- Eq. (status): the score with the paper's one screen. -/
noncomputable def paperScore (F : Family I O P) (G ord : List P) : Nat × Nat :=
  score F False (¬ Satisfiable (F.asm.and (F.guar G))) G ord

/-- Lemma `lem:mrs`, part 3, for Eq. (status): with one part or more, the
score is 1 exactly when the specification is well-separated and realisable. -/
theorem paperScore_one_iff (F : Family I O P) {G ord : List P} (hG : G ≠ [])
    (hord : ord.Perm G) :
    (paperScore F G ord).1 = (paperScore F G ord).2 ↔ F.ok G :=
  score_one_iff F hG hord (fun h => h.elim) (F.sound_screen G)

/-- Lemma `lem:mrs`, part 4, for Eq. (status). -/
theorem paperScore_zero_of_not_ws (F : Family I O P) {G ord : List P} (hG : G ≠ [])
    (hws : ¬ WellSeparated F.asm) : (paperScore F G ord).1 = 0 :=
  score_zero_of_not_ws F hG hws

end Repair
