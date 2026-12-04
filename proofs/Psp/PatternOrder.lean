import Psp.Scopes

/-!
# The PSP pattern order

`patLe c a b` is the pattern order of scope class `c`, the three classes of
`pattern_order_classes` in `docs/dev/psp-orders.json`. Every edge holds for
every count, as an implication between bodies: with no boundary for the
unbounded class, and at a point inside the scope (where the boundary does not
hold) for the other two. `pattern_sound` lifts each edge through the scope
wrappers to whole requirements under every scope of the class.

Bounded existence's count chain (`atMost_mono`) is by induction over the
count, in `Psp.Bodies`.
-/

namespace Psp

open Fretish

/-- The scopes that share a pattern order: `ScopeClass` in `include/psp/implication.hpp`. -/
inductive Cls where
  | unbounded
  | bounded
  | before
  deriving DecidableEq, Repr

/-- `scope_class` -/
def Scope.cls : Scope → Cls
  | .globally | .after => .unbounded
  | .between | .afterUntil => .bounded
  | .before => .before

/-- The pattern order of each class. -/
def patLe (c : Cls) : Pat → Pat → Prop
  | .absence, .absence | .absence, .precedence | .absence, .response
  | .absence, .bresp _ | .absence, .binv _ | .absence, .bexist _
  | .absence, .mindur _ | .absence, .maxdur _ => True
  | .universality, .universality | .universality, .precedence
  | .universality, .response | .universality, .bresp _
  | .universality, .brec _ => True
  | .universality, .binv _ => c = .unbounded
  | .universality, .existence => c ≠ .before
  | .existence, .existence | .precedence, .precedence | .response, .response => True
  | .bresp _, .response => True
  | .bresp n, .bresp m => n ≤ m
  | .binv _, .precedence | .binv _, .response | .binv _, .bresp _ => True
  | .binv n, .binv m => m ≤ n
  | .bexist n, .bexist m => n ≤ m
  | .brec n, .brec m => n ≤ m
  | .brec n, .bresp m => c = .unbounded ∧ n ≤ m
  | .brec _, .existence | .brec _, .response => c = .unbounded
  | .mindur n, .mindur m => m ≤ n
  | .maxdur n, .maxdur m => n ≤ m
  | .absence, .pc21 | .absence, .pc12 | .absence, .rc12 | .absence, .rc21
  | .absence, .cc => True
  | .universality, .pc12 | .universality, .rc21 => True
  | .binv _, .pc12 | .binv _, .rc21 | .bresp _, .rc21 => True
  | .brec _, .rc21 => c = .unbounded
  | .precedence, .pc12 | .response, .rc21 => True
  | .pc21, .pc21 | .pc12, .pc12 | .rc12, .rc12 | .rc21, .rc21 | .cc, .cc => True
  | .pc21, .precedence | .pc21, .pc12 => True
  | .rc12, .response | .rc12, .rc21 => True
  | .cc, .rc12 | .cc, .response | .cc, .rc21 => True
  | _, _ => False

/-! ## Edges between bodies -/

variable {B P S T Z : Pred} {t : Nat}

/-- Where P never holds before the boundary, it has no rising edge to constrain. -/
theorem absence_dur {X : Pred} (h : W (neg P) B t) :
    W (fun u => P u ∨ W (neg P) (fun v => B v ∨ X v) u) B t :=
  W_mono (fun _ h => Or.inr (W_mono (fun _ => id) (fun _ => Or.inl) h)) (fun _ => id) (W_suffix h)

theorem absence_to (b : Pat) (hb : b = .precedence ∨ b = .response ∨ (∃ n, b = .bresp n) ∨
    (∃ n, b = .binv n) ∨ (∃ n, b = .bexist n) ∨ (∃ n, b = .mindur n) ∨ ∃ n, b = .maxdur n)
    (h : body .absence B P S T Z t) : body b B P S T Z t := by
  rcases hb with rfl | rfl | ⟨n, rfl⟩ | ⟨n, rfl⟩ | ⟨n, rfl⟩ | ⟨n, rfl⟩ | ⟨n, rfl⟩
  · exact W_mono (fun _ => id) (fun _ h => Or.inr h) h
  · exact W_mono (fun _ hp hP => absurd hP hp) (fun _ => id) h
  · exact W_mono (fun _ hp hP => absurd hP hp) (fun _ => id) h
  · exact W_mono (fun _ hp hP => absurd hP hp) (fun _ => id) h
  · exact atMost_mono (Nat.zero_le n) h
  · exact absence_dur h
  · exact absence_dur h

theorem universality_to (b : Pat) (hb : b = .precedence ∨ b = .response ∨ (∃ n, b = .bresp n) ∨
    (∃ n, b = .brec n) ∨ (b = .existence ∧ ¬ B t))
    (h : body .universality B P S T Z t) : body b B P S T Z t := by
  rcases hb with rfl | rfl | ⟨n, rfl⟩ | ⟨n, rfl⟩ | ⟨rfl, hB⟩
  · rcases W_now h with h | h
    · exact W_of_now (Or.inr h)
    · exact W_of_now (Or.inl h)
  · exact W_mono (fun _ ⟨hs, hb⟩ _ => ⟨0, by simpa using ⟨hs, hb⟩, fun i hi => absurd hi
      (Nat.not_lt_zero i)⟩) (fun _ => id) (W_strict h)
  · exact W_mono (fun _ ⟨hs, hb⟩ _ => ⟨0, Nat.zero_le _, by simpa using ⟨hs, hb⟩,
      fun i hi => absurd hi (Nat.not_lt_zero i)⟩) (fun _ => id) (W_strict h)
  · exact W_mono (fun _ hs => ⟨0, Nat.zero_le _, Or.inl (by simpa using hs)⟩) (fun _ => id) h
  · rcases W_now h with h | h
    · exact absurd h hB
    · exact ⟨0, by simpa using ⟨h, hB⟩, fun i hi => absurd hi (Nat.not_lt_zero i)⟩

theorem bresp_to {n : Nat} (b : Pat) (hb : b = .response ∨ ∃ m, b = .bresp m ∧ n ≤ m)
    (h : body (.bresp n) B P S T Z t) : body b B P S T Z t := by
  rcases hb with rfl | ⟨m, rfl, hm⟩
  · exact W_mono (fun _ h hP => let ⟨k, _, hk, hi⟩ := h hP; ⟨k, hk, hi⟩) (fun _ => id) h
  · exact W_mono (fun _ h hP => let ⟨k, hk, hk', hi⟩ := h hP; ⟨k, by omega, hk', hi⟩)
      (fun _ => id) h

/-- With no boundary, universality implies bounded invariance. Under a
boundary it does not: B may not cut the invariance short. -/
theorem universality_binv_ff {n : Nat} (h : body .universality ff P S T Z t) :
    body (.binv n) ff P S T Z t :=
  W_mono (fun _ hW _ j _ => ⟨W_clear hW (fun _ _ h => h), id⟩) (fun _ => id) (W_suffix h)

/-- The trigger point of a bounded invariance holds S. -/
theorem stretchB_now {n : Nat} {u : Nat} (h : stretchB n B S u) : S u ∧ ¬ B u := by
  simpa using h 0 (Nat.zero_le _)

theorem binv_to {n : Nat} (b : Pat) (hb : b = .precedence ∨ b = .response ∨ (∃ m, b = .bresp m) ∨
    ∃ m, b = .binv m ∧ m ≤ n) (h : body (.binv n) B P S T Z t) : body b B P S T Z t := by
  rcases hb with rfl | rfl | ⟨m, rfl⟩ | ⟨m, rfl, hm⟩
  · exact W_prec (W_mono (fun _ h hP => Or.inl (stretchB_now (h hP)).1) (fun _ => id) h)
  · exact W_mono (fun _ h hP => ⟨0, by simpa using stretchB_now (h hP),
      fun i hi => absurd hi (Nat.not_lt_zero i)⟩) (fun _ => id) h
  · exact W_mono (fun _ h hP => ⟨0, Nat.zero_le _, by simpa using stretchB_now (h hP),
      fun i hi => absurd hi (Nat.not_lt_zero i)⟩) (fun _ => id) h
  · exact W_mono (fun _ h hP j hj => h hP j (by omega)) (fun _ => id) h

theorem brec_to {n m : Nat} (hm : n ≤ m) (h : body (.brec n) B P S T Z t) :
    body (.brec m) B P S T Z t :=
  W_mono (fun _ ⟨k, hk, h⟩ => ⟨k, by omega, h⟩) (fun _ => id) h

/-- Minimum duration strengthens as its count grows. -/
theorem mindur_to {n m : Nat} (hm : m ≤ n) (h : body (.mindur n) B P S T Z t) :
    body (.mindur m) B P S T Z t :=
  W_mono (fun _ h => h.imp id (W_mono (fun _ => id)
    (fun _ h => h.imp id (fun h k hk => h k (by omega))))) (fun _ => id) h

/-- Maximum duration weakens as its count grows. -/
theorem maxdur_to {n m : Nat} (hm : n ≤ m) (h : body (.maxdur n) B P S T Z t) :
    body (.maxdur m) B P S T Z t :=
  W_mono (fun _ h => h.imp id (W_mono (fun _ => id)
    (fun _ h => h.imp id (fun ⟨hp, k, hk, h⟩ => ⟨hp, k, by omega, h⟩)))) (fun _ => id) h

/-- With no boundary, bounded recurrence implies the responses and existence. -/
theorem brec_to_ff {n : Nat} (b : Pat) (hb : b = .existence ∨ b = .response ∨
    ∃ m, b = .bresp m ∧ n ≤ m) (h : body (.brec n) ff P S T Z t) : body b ff P S T Z t := by
  rcases hb with rfl | rfl | ⟨m, rfl, hm⟩
  · rcases W_now h with h | ⟨k, _, h⟩
    · exact h.elim
    · exact ⟨k, ⟨h.resolve_right id, id⟩, fun _ _ => id⟩
  · exact W_mono (fun _ ⟨k, _, h⟩ _ => ⟨k, ⟨h.resolve_right id, id⟩, fun _ _ => id⟩)
      (fun _ => id) h
  · exact W_mono (fun _ ⟨k, hk, h⟩ _ => ⟨k, by omega, ⟨h.resolve_right id, id⟩, fun _ _ => id⟩)
      (fun _ => id) h

/-! ## The chain patterns -/

/-- A weak until whose boundary does not hold now, nor up to a point that an
`evB` one step on reaches, holds at that point. -/
theorem W_at_evB {p : Pred} {u j : Nat} (h : W p B u) (hb : ¬ B u)
    (hbj : ¬ B (u + 1 + j)) (hi : ∀ i, i < j → ¬ B (u + 1 + i)) : p (u + 1 + j) := by
  have := W_clear (j := j + 1) h (fun i hi' => by
    cases i with
    | zero => simpa using hb
    | succ i =>
      rcases Nat.lt_or_ge i j with h' | h'
      · rw [show u + (i + 1) = u + 1 + i by omega]; exact hi i h'
      · rw [show u + (i + 1) = u + 1 + j by omega]; exact hbj)
  rwa [show u + (j + 1) = u + 1 + j by omega] at this

theorem absence_pc21 (h : body .absence B P S T Z t) : body .pc21 B P S T Z t :=
  W_mono (fun _ => id) (fun _ => Or.inl) h

theorem absence_pc12 (h : body .absence B P S T Z t) : body .pc12 B P S T Z t :=
  W_mono (fun _ hp ⟨hP, _⟩ => hp hP) (fun _ => Or.inr) h

theorem absence_rc12 (h : body .absence B P S T Z t) : body .rc12 B P S T Z t :=
  W_mono (fun _ hp hP => absurd hP hp) (fun _ => id) h

theorem absence_cc (h : body .absence B P S T Z t) : body .cc B P S T Z t :=
  W_mono (fun _ hp hP => absurd hP hp) (fun _ => id) h

/-- Response chain 2-1 holds where every P before the boundary has S after it. -/
theorem rc21_of (h : body .response B P S T Z t) : body .rc21 B P S T Z t :=
  W_mono (fun _ ⟨hW, hb⟩ ⟨_, ⟨j, ⟨hp, hbj⟩, hi⟩⟩ => ⟨j, ⟨hp, hbj, W_at_evB hW hb hbj hi hp⟩, hi⟩)
    (fun _ => id) (W_strict (W_suffix h))

theorem pc12_of_prec (h : body .precedence B P S T Z t) : body .pc12 B P S T Z t :=
  W_mono (fun _ hp ⟨hP, _⟩ => hp hP) (fun _ => id) h

theorem prec_of_pc21 (h : body .pc21 B P S T Z t) : body .precedence B P S T Z t :=
  W_mono (fun _ => id) (fun _ h => h.elim Or.inr (fun ⟨hs, _⟩ => Or.inl hs)) h

theorem resp_of_rc12 (h : body .rc12 B P S T Z t) : body .response B P S T Z t :=
  W_mono (fun _ h hP => let ⟨j, ⟨hs, hb, _⟩, hi⟩ := h hP; ⟨j, ⟨hs, hb⟩, hi⟩) (fun _ => id) h

theorem rc12_of_cc (h : body .cc B P S T Z t) : body .rc12 B P S T Z t :=
  W_mono (fun _ h hP =>
    let ⟨j, ⟨hs, hb, _, k, hk, hi'⟩, hi⟩ := h hP
    ⟨j, ⟨hs, hb, k, hk, fun i hi => (hi' i hi).1⟩, hi⟩) (fun _ => id) h

/-- Every edge into or out of a chain, read from the edges it composes. -/
macro "chain_edge " ha:term : tactic => `(tactic| first
  | exact absence_pc21 $ha
  | exact absence_pc12 $ha
  | exact absence_rc12 $ha
  | exact absence_cc $ha
  | exact rc21_of (absence_to .response (by simp) $ha)
  | exact pc12_of_prec (universality_to .precedence (by simp) $ha)
  | exact rc21_of (universality_to .response (by simp) $ha)
  | exact pc12_of_prec (binv_to .precedence (by simp) $ha)
  | exact rc21_of (binv_to .response (by simp) $ha)
  | exact rc21_of (bresp_to .response (by simp) $ha)
  | exact pc12_of_prec $ha
  | exact rc21_of $ha
  | exact prec_of_pc21 $ha
  | exact pc12_of_prec (prec_of_pc21 $ha)
  | exact resp_of_rc12 $ha
  | exact rc21_of (resp_of_rc12 $ha)
  | exact rc12_of_cc $ha
  | exact resp_of_rc12 (rc12_of_cc $ha)
  | exact rc21_of (resp_of_rc12 (rc12_of_cc $ha)))

/-- A body whose boundary holds now holds, except existence. -/
theorem body_now {a : Pat} (hb : B t) (ha : a ≠ .existence) : body a B P S T Z t := by
  cases a with
  | existence => exact absurd rfl ha
  | precedence => exact W_of_now (Or.inr hb)
  | pc21 => exact W_of_now (Or.inl hb)
  | pc12 => exact W_of_now (Or.inr hb)
  | bexist k =>
    cases k with
    | zero => exact W_of_now hb
    | succ k => exact W_of_now (Or.inl hb)
  | _ => exact W_of_now hb

/-- Every edge of the bounded order holds inside the scope. -/
theorem edge_bounded {a b : Pat} (h : patLe .bounded a b) (hB : ¬ B t)
    (ha : body a B P S T Z t) : body b B P S T Z t := by
  cases a <;> cases b <;> simp only [patLe, reduceCtorEq, false_and] at h <;>
  first
  | exact ha
  | chain_edge ha
  | exact absence_to _ (by simp) ha
  | exact universality_to _ (Or.inr (Or.inr (Or.inr (Or.inr ⟨rfl, hB⟩)))) ha
  | exact universality_to _ (by simp) ha
  | exact bresp_to _ (by simp [h]) ha
  | exact binv_to _ (by simp [h]) ha
  | exact atMost_mono h ha
  | exact brec_to h ha
  | exact mindur_to h ha
  | exact maxdur_to h ha
  | (subst_vars; exact ha)

theorem patLe_before {a b : Pat} (h : patLe .before a b) :
    patLe .bounded a b ∧ (b = .existence → a = .existence) := by
  cases a <;> cases b <;> simp_all [patLe]

theorem patLe_bounded_unbounded {a b : Pat} (h : patLe .bounded a b) : patLe .unbounded a b := by
  cases a <;> cases b <;> simp_all [patLe]

/-- Every edge of the unbounded order holds with no boundary. -/
theorem edge_unbounded {a b : Pat} (h : patLe .unbounded a b) (ha : body a ff P S T Z t) :
    body b ff P S T Z t := by
  cases a <;> cases b <;> simp only [patLe] at h <;>
  first
  | exact ha
  | chain_edge ha
  | exact rc21_of (brec_to_ff .response (by simp) ha)
  | exact absence_to _ (by simp) ha
  | exact universality_to _ (Or.inr (Or.inr (Or.inr (Or.inr ⟨rfl, id⟩)))) ha
  | exact universality_binv_ff ha
  | exact universality_to _ (by simp) ha
  | exact bresp_to _ (by simp [h]) ha
  | exact binv_to _ (by simp [h]) ha
  | exact atMost_mono h ha
  | exact brec_to h ha
  | exact mindur_to h ha
  | exact maxdur_to h ha
  | exact brec_to_ff _ (by simp [h]) ha
  | exact brec_to_ff _ (by simp [h.2]) ha

/-- Every edge of a scope's class holds between whole requirements. -/
theorem pattern_sound (k : Scope) {a b : Pat} (h : patLe k.cls a b) : Implies k a k b := by
  intro P S T Z Q R t ht
  cases k with
  | globally => exact edge_unbounded h ht
  | after => exact W_mono (fun _ => id) (fun u ⟨hq, hb⟩ => ⟨hq, edge_unbounded h hb⟩) ht
  | between => exact fun j ⟨hq, hr, hf⟩ => edge_bounded h hr (ht j ⟨hq, hr, hf⟩)
  | afterUntil => exact fun j ⟨hq, hr⟩ => edge_bounded h hr (ht j ⟨hq, hr⟩)
  | before =>
    intro hf
    obtain ⟨hb, he⟩ := patLe_before h
    by_cases hr : R t
    · by_cases hbe : b = .existence
      · rw [he hbe] at ht; rw [hbe]; exact ht hf
      · exact body_now hr hbe
    · exact edge_bounded hb hr (ht hf)

end Psp
