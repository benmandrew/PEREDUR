/-!
# The MRS walk over an abstract oracle

`status_score_mrs` (`src/fitness/status.cpp`) visits the guarantee parts in a
fixed order and keeps each part whose addition the oracle accepts. Here the
oracle is any predicate on lists of parts. The theorems need one hypothesis
about it, `Mono`: accepting a set means accepting every subset. The engine's
oracle is "realisable and well-separated", and `Repair/Mrs.lean` proves it
`Mono` from the semantics.

The engine keeps the accepted parts sorted and this model keeps them in
admission order. Under `Mono` the oracle cannot tell the two apart, since it
then depends on membership alone (`Mono.congr`).
-/

namespace Repair

attribute [local instance] Classical.propDecidable

variable {α : Type}

/-- Every member of `P` is a member of `Q`. -/
def Subset (P Q : List α) : Prop := ∀ x, x ∈ P → x ∈ Q

/-- Accepting a list means accepting every list whose members it contains. -/
def Mono (ok : List α → Prop) : Prop :=
  ∀ P Q, Subset P Q → ok Q → ok P

theorem Mono.congr {ok : List α → Prop} (h : Mono ok) {P Q : List α}
    (hPQ : Subset P Q) (hQP : Subset Q P) : ok P ↔ ok Q :=
  ⟨h Q P hQP, h P Q hPQ⟩

/-- One step of the walk: keep `p` when the oracle accepts it with `kept`. -/
noncomputable def step (ok : List α → Prop) (kept : List α) (p : α) : List α :=
  if ok (kept ++ [p]) then kept ++ [p] else kept

/-- The walk from an already-kept list. -/
noncomputable def walkFrom (ok : List α → Prop) (kept ord : List α) : List α :=
  ord.foldl (step ok) kept

/-- The walk of Eq. (mrs-walk): `K_n` for the order `ord`. -/
noncomputable def walk (ok : List α → Prop) (ord : List α) : List α :=
  walkFrom ok [] ord

@[simp] theorem walkFrom_nil (ok : List α → Prop) (k : List α) :
    walkFrom ok k [] = k := rfl

theorem walkFrom_cons (ok : List α → Prop) (k : List α) (p : α) (ps : List α) :
    walkFrom ok k (p :: ps) = walkFrom ok (step ok k p) ps := rfl

/-- The walk only appends, and what it appends is a sublist of the order. -/
theorem walkFrom_extends (ok : List α → Prop) (k ord : List α) :
    ∃ r, walkFrom ok k ord = k ++ r ∧ r.Sublist ord := by
  induction ord generalizing k with
  | nil => exact ⟨[], by simp, List.Sublist.slnil⟩
  | cons p ps ih =>
    rw [walkFrom_cons]
    by_cases h : ok (k ++ [p])
    · obtain ⟨r, hr, hs⟩ := ih (k ++ [p])
      refine ⟨p :: r, ?_, hs.cons_cons p⟩
      simp [step, h, hr]
    · obtain ⟨r, hr, hs⟩ := ih k
      exact ⟨r, by simp [step, h, hr], hs.cons p⟩

theorem walk_sublist (ok : List α → Prop) (ord : List α) :
    (walk ok ord).Sublist ord := by
  obtain ⟨r, hr, hs⟩ := walkFrom_extends ok [] ord
  simpa [walk, hr] using hs

/-- Acceptance is kept along the walk. -/
theorem walkFrom_ok {ok : List α → Prop} {k : List α} (ord : List α)
    (hk : ok k) : ok (walkFrom ok k ord) := by
  induction ord generalizing k with
  | nil => exact hk
  | cons p ps ih =>
    rw [walkFrom_cons]
    by_cases h : ok (k ++ [p])
    · simp only [step, h, if_true]; exact ih h
    · simp only [step, h, if_false]; exact ih hk

/-- Whatever the walk has accepted, the oracle accepts. -/
theorem walkFrom_ok_of_ne {ok : List α → Prop} {k : List α} (ord : List α)
    (hne : walkFrom ok k ord ≠ k) : ok (walkFrom ok k ord) := by
  induction ord generalizing k with
  | nil => exact absurd rfl hne
  | cons p ps ih =>
    rw [walkFrom_cons] at hne ⊢
    by_cases h : ok (k ++ [p])
    · simp only [step, h, if_true] at hne ⊢; exact walkFrom_ok ps h
    · simp only [step, h, if_false] at hne ⊢; exact ih hne

/-- Lemma part 2 (maximality): no rejected part can be added to `K_n`. -/
theorem walkFrom_maximal {ok : List α → Prop} (hmono : Mono ok) (k ord : List α)
    (p : α) (hp : p ∈ ord) (hnot : p ∉ walkFrom ok k ord) :
    ¬ ok (walkFrom ok k ord ++ [p]) := by
  induction ord generalizing k with
  | nil => cases hp
  | cons q ps ih =>
    rw [walkFrom_cons] at hnot ⊢
    by_cases hq : ok (k ++ [q])
    · simp only [step, hq, if_true] at hnot ⊢
      cases List.mem_cons.mp hp with
      | inl hpq =>
        subst hpq
        obtain ⟨r, hr, _⟩ := walkFrom_extends ok (k ++ [p]) ps
        exact absurd (by simp [hr]) hnot
      | inr hps => exact ih _ hps hnot
    · simp only [step, hq, if_false] at hnot ⊢
      cases List.mem_cons.mp hp with
      | inl hpq =>
        subst hpq
        intro hacc
        apply hq
        obtain ⟨r, hr, _⟩ := walkFrom_extends ok k ps
        refine hmono _ _ ?_ hacc
        intro x hx
        rw [hr]
        simp only [List.mem_append, List.mem_singleton] at hx ⊢
        rcases hx with hx | hx
        · exact Or.inl (Or.inl hx)
        · exact Or.inr hx
      | inr hps => exact ih _ hps hnot

/-- When the oracle accepts everything, the walk keeps everything. -/
theorem walkFrom_full {ok : List α → Prop} (hmono : Mono ok) (k ord : List α)
    (hall : ok (k ++ ord)) : walkFrom ok k ord = k ++ ord := by
  induction ord generalizing k with
  | nil => simp
  | cons p ps ih =>
    rw [walkFrom_cons]
    have hp : ok (k ++ [p]) := by
      refine hmono _ _ ?_ hall
      intro x hx
      simp only [List.mem_append, List.mem_cons, List.not_mem_nil, or_false] at hx ⊢
      rcases hx with hx | hx
      · exact Or.inl hx
      · exact Or.inr (Or.inl hx)
    simp only [step, hp, if_true]
    rw [ih (k ++ [p]) (by simpa using hall)]
    simp

/-- When the oracle rejects everything, the walk keeps nothing. -/
theorem walkFrom_none {ok : List α → Prop} (hnone : ∀ P, ¬ ok P) (k ord : List α) :
    walkFrom ok k ord = k := by
  induction ord generalizing k with
  | nil => rfl
  | cons p ps ih =>
    rw [walkFrom_cons]
    simp only [step, hnone, if_false]
    exact ih k

theorem walk_full {ok : List α → Prop} (hmono : Mono ok) (ord : List α)
    (hall : ok ord) : walk ok ord = ord := by
  simpa using walkFrom_full hmono [] ord (by simpa using hall)

/-- The walk keeps every part exactly when its length is the order's. -/
theorem walk_eq_of_length {ok : List α → Prop} (ord : List α)
    (hlen : (walk ok ord).length = ord.length) : walk ok ord = ord :=
  (walk_sublist ok ord).eq_of_length hlen

/-- If the walk keeps a non-empty order whole, the oracle accepts the order. -/
theorem ok_of_walk_eq {ok : List α → Prop} (ord : List α) (hne : ord ≠ [])
    (heq : walk ok ord = ord) : ok ord := by
  have h := walkFrom_ok_of_ne (ok := ok) (k := []) ord (by
    intro h; exact hne (by simpa [walk, h] using heq.symm))
  have hw : walkFrom ok [] ord = ord := heq
  rw [hw] at h
  exact h

end Repair
