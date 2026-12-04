import Psp.ScopeOrder

/-!
# Counterexample traces

The pieces the refutations of `Psp.Exact` and `Psp.ScopeExact` share.

* `W_at`, `W_all` and `not_W` decide a weak until on an explicit trace from
  the positions where its operands hold.
* `alt o N` holds P at every other point from `o` below `o + 2 N`: `N`
  stretches of P. It
  meets bounded existence `k` exactly when `N ≤ k` (`atMost_alt`,
  `not_atMost_alt`), by induction over the count, whatever the boundary
  does after `2 N`.
* `atMost_pt` gives bounded existence 1 on a trace where P holds at one
  point.
* `mindur_of` and `maxdur_of` give the duration patterns from what follows
  each rising edge of P, and `not_mindur` and `not_maxdur` refute them.
* `not_atMost_seq` refutes bounded existence `k` from any `k + 1` stretches
  of P, and `gapsP n m` has `m + 1` stretches of at least `n + 1` points.
-/

namespace Psp

open Fretish

/-- The constant `true`. -/
abbrev tt : Pred := fun _ => True

/-- True from position 1 on. -/
abbrev from1 : Pred := fun t => 1 ≤ t

/-- True at 0 and from `m + 2` on: a gap of `m + 1` points after 0. -/
abbrev gap (m : Nat) : Pred := fun t => t = 0 ∨ m + 2 ≤ t

/-- True everywhere but at `m`. -/
abbrev skip (m : Nat) : Pred := fun t => t ≠ m

/-- True at 0 and at `m + 2`. -/
abbrev two (m : Nat) : Pred := fun t => t = 0 ∨ t = m + 2

/-- True from 1 to `m`: one stretch of `m` points after a rising edge. -/
abbrev blk (m : Nat) : Pred := fun t => 1 ≤ t ∧ t ≤ m

/-- Closes an arithmetic goal about an explicit trace. -/
macro "ar" : tactic =>
  `(tactic| ((try simp only [pt, alt, tt, ff, neg, from1, gap, skip, two, blk, Nat.zero_add,
    Nat.add_zero] at *) <;> omega))

variable {p s b P B : Pred} {t : Nat}

theorem W_at (j : Nat) (hs : s (t + j)) (hp : ∀ i, i < j → p (t + i)) : W p s t :=
  Or.inl ⟨j, hs, hp⟩

theorem W_all (hp : ∀ j, p (t + j)) : W p s t := Or.inr hp

/-- `p W s` fails where `p` fails before any `s`. -/
theorem not_W (i : Nat) (hp : ¬ p (t + i)) (hs : ∀ j, j ≤ i → ¬ s (t + j)) : ¬ W p s t := by
  intro h
  rcases W_reach h i with h | ⟨j, hj, h⟩
  · exact hp h
  · exact hs j hj h

/-! ## Bounded existence on explicit traces -/

/-- `N` stretches of P from point `o`, one at each other point below `o + 2 N`. -/
abbrev alt (o N : Nat) : Pred := fun t => o ≤ t ∧ t < o + 2 * N ∧ (t - o) % 2 = 0

theorem atMost_cons {k : Nat} (hp : ¬ P t) (h : atMost B P k (t + 1)) : atMost B P k t := by
  cases k with
  | zero => exact W_cons hp h
  | succ k => exact W_cons hp h

theorem atMost_alt {o N : Nat} : ∀ k i, N ≤ i + k → i ≤ N → atMost B (alt o N) k (o + 2 * i)
  | 0, i, h, _ => by
    have : i = N := by omega
    subst this
    exact W_all (fun j ⟨_, hj, _⟩ => by omega)
  | k + 1, i, h, hi => by
    by_cases he : i = N
    · subst he
      exact atMost_succ (atMost_alt k i (by omega) (Nat.le_refl _))
    · refine W_of_now (Or.inr (W_at 1 (Or.inr ?_) (fun j hj => ?_)))
      · refine atMost_cons (by omega) ?_
        have : atMost B (alt o N) k (o + 2 * (i + 1)) := atMost_alt k (i + 1) (by omega) (by omega)
        rwa [show o + 2 * (i + 1) = o + 2 * i + 1 + 1 by omega] at this
      · show o ≤ o + 2 * i + j ∧ o + 2 * i + j < o + 2 * N ∧ (o + 2 * i + j - o) % 2 = 0
        omega

theorem not_atMost_alt {o N : Nat} (hB : ∀ u, o ≤ u → u ≤ o + 2 * N → ¬ B u) :
    ∀ k i, i + k < N → ¬ atMost B (alt o N) k (o + 2 * i)
  | 0, i, h, hm => by
    rcases W_now hm with hb | hp
    · exact hB _ (by omega) (by omega) hb
    · exact hp ⟨by omega, by omega, by omega⟩
  | k + 1, i, h, hm => by
    have hb0 := hB (o + 2 * i) (by omega) (by omega)
    have hb1 := hB (o + 2 * i + 1) (by omega) (by omega)
    have ih := not_atMost_alt hB k (i + 1) (by omega)
    rw [show o + 2 * (i + 1) = o + 2 * i + 1 + 1 by omega] at ih
    simp only [atMost] at hm
    rcases W_now hm with hx | hp
    · rcases hx.resolve_left hb0 with hw
      rcases W_now hw with hy | _
      · exact ih (atMost_step hb1 (atMost_step hb0 (hy.resolve_left hb0)))
      · have hw1 := W_tail hw (fun h => h.elim hb0 (fun h' =>
          ih (atMost_step hb1 (atMost_step hb0 h'))))
        rcases W_now hw1 with hy | hp
        · exact ih (atMost_step hb1 (hy.resolve_left hb1))
        · exact absurd hp.2.2 (by omega)
    · exact hp ⟨by omega, by omega, by omega⟩

/-! ## The duration patterns on explicit traces -/

/-- The first point from `t` on where `P` holds, if any. -/
theorem first_P (t : Nat) : (∀ j, ¬ P (t + j)) ∨ ∃ j, P (t + j) ∧ ∀ i, i < j → ¬ P (t + i) := by
  by_cases h : ∃ j, P (t + j)
  · exact Or.inr (exists_first h)
  · exact Or.inl (fun j hj => h ⟨j, hj⟩)

/-- Minimum duration holds where every rising edge of P starts `n + 1` points of
P before the boundary. -/
theorem mindur_of {n : Nat} {S T Z : Pred}
    (h : ∀ u, ¬ P u → P (u + 1) → ∀ k, k ≤ n → P (u + 1 + k) ∧ ¬ B (u + 1 + k)) :
    body (.mindur n) B P S T Z t := by
  refine W_all (fun u => ?_)
  by_cases hp : P (t + u)
  · exact Or.inl hp
  · refine Or.inr ?_
    rcases first_P (P := P) (t + u) with hn | ⟨j, hj, hmin⟩
    · exact W_all hn
    · cases j with
      | zero => exact absurd hj hp
      | succ j =>
        refine W_at (j + 1) (Or.inr (fun k hk => ?_)) hmin
        have := h (t + u + j) (hmin j (by omega)) hj k hk
        rwa [show t + u + j + 1 + k = t + u + (j + 1) + k by omega] at this

/-- Maximum duration holds where every rising edge of P starts a stretch that
ends, or meets the boundary, within `n` points. -/
theorem maxdur_of {n : Nat} {S T Z : Pred}
    (h : ∀ u, ¬ P u → P (u + 1) → ∃ k, k ≤ n ∧ (¬ P (u + 1 + k) ∨ B (u + 1 + k))) :
    body (.maxdur n) B P S T Z t := by
  refine W_all (fun u => ?_)
  by_cases hp : P (t + u)
  · exact Or.inl hp
  · refine Or.inr ?_
    rcases first_P (P := P) (t + u) with hn | ⟨j, hj, hmin⟩
    · exact W_all hn
    · cases j with
      | zero => exact absurd hj hp
      | succ j =>
        obtain ⟨k, hk, hx⟩ := h (t + u + j) (hmin j (by omega)) hj
        refine W_at (j + 1) (Or.inr ⟨hj, k, hk, ?_⟩) hmin
        rwa [show t + u + j + 1 + k = t + u + (j + 1) + k by omega] at hx

/-! ## Bounded existence against a sequence of stretches -/

/-- Bounded existence holds again at every later point before the boundary. -/
theorem atMost_forward {k : Nat} : ∀ (d w : Nat), atMost B P k w →
    (∀ x, w ≤ x → x < w + d → ¬ B x) → atMost B P k (w + d)
  | 0, _, h, _ => h
  | d + 1, w, h, hB => by
    have := atMost_forward d (w + 1) (atMost_step (hB w (Nat.le_refl _) (by omega)) h)
      (fun x h1 h2 => hB x (by omega) (by omega))
    rwa [show w + 1 + d = w + (d + 1) by omega] at this

/-- A stretch of P from `u` to before `v` uses up one stretch of the count. -/
theorem atMost_drop {k t u v : Nat} (h : atMost B P (k + 1) t) (hu : P u) (htu : t ≤ u)
    (hv : ¬ P v) (huv : u ≤ v) (hB : ∀ x, t ≤ x → x ≤ v → ¬ B x) : atMost B P k v := by
  simp only [atMost] at h
  rcases W_reach h (u - t) with h1 | ⟨i, hi, h1⟩
  · exact absurd (by rwa [show t + (u - t) = u by omega]) h1
  · have h2 := h1.resolve_left (hB _ (by omega) (by omega))
    rcases W_reach h2 (v - (t + i)) with h3 | ⟨j, hj, h3⟩
    · exact absurd (by rwa [show t + i + (v - (t + i)) = v by omega] at h3) hv
    · have h4 := h3.resolve_left (hB _ (by omega) (by omega))
      have := atMost_forward (v - (t + i + j)) _ h4 (fun x h1 h2 => hB x (by omega) (by omega))
      rwa [show t + i + j + (v - (t + i + j)) = v by omega] at this

/-- Bounded existence `k` fails from `t` where P holds at `u 0, ..., u k` and
fails at `v i` between `u i` and `u (i + 1)`, with no boundary up to `N`. -/
theorem not_atMost_seq {N : Nat} (hB : ∀ x, x ≤ N → ¬ B x) :
    ∀ (k : Nat) (u v : Nat → Nat) (t : Nat), (∀ i, i ≤ k → P (u i) ∧ u i ≤ N) →
    (∀ i, i < k → ¬ P (v i) ∧ u i ≤ v i ∧ v i ≤ u (i + 1)) → t ≤ u 0 → ¬ atMost B P k t
  | 0, u, _, t, hu, _, ht, h => by
    rcases W_reach h (u 0 - t) with h1 | ⟨i, hi, h1⟩
    · exact h1 (by rw [show t + (u 0 - t) = u 0 by omega]; exact (hu 0 (Nat.le_refl _)).1)
    · exact hB _ (by have := (hu 0 (Nat.le_refl _)).2; omega) h1
  | k + 1, u, v, t, hu, hv, ht, h => by
    obtain ⟨hp, hN⟩ := hu 0 (by omega)
    obtain ⟨hnp, h0, h1⟩ := hv 0 (by omega)
    have hN1 := (hu 1 (by omega)).2
    have h1' : v 0 ≤ u 1 := h1
    exact not_atMost_seq hB k (fun i => u (i + 1)) (fun i => v (i + 1)) (v 0)
      (fun i hi => hu (i + 1) (by omega)) (fun i hi => hv (i + 1) (by omega)) h1
      (atMost_drop h hp ht hnp h0 (fun x _ hx => hB x (by omega)))

/-- The `i`th point without P in `gapsP n m`, each `n + 1` points after the last. -/
def gapAt (n : Nat) : Nat → Nat
  | 0 => n + 1
  | i + 1 => gapAt n i + n + 2

theorem gapAt_lt {n : Nat} : ∀ {i j : Nat}, i < j → gapAt n i + n + 2 ≤ gapAt n j
  | _, 0, h => absurd h (Nat.not_lt_zero _)
  | i, j + 1, h => by
    show gapAt n i + n + 2 ≤ gapAt n j + n + 2
    rcases Nat.lt_or_ge i j with h' | h'
    · have := gapAt_lt (n := n) h'; omega
    · have : i = j := by omega
      subst this; omega

theorem gapAt_le {n i j : Nat} (h : i ≤ j) : gapAt n i ≤ gapAt n j := by
  rcases Nat.lt_or_ge i j with h' | h'
  · have := gapAt_lt (n := n) h'; omega
  · have : i = j := by omega
    subst this; exact Nat.le_refl _

theorem gapAt_pos {n : Nat} : ∀ i, n + 1 ≤ gapAt n i
  | 0 => Nat.le_refl _
  | i + 1 => by have := gapAt_pos (n := n) i; show n + 1 ≤ gapAt n i + n + 2; omega

/-- P everywhere but at the first `m` gaps: `m + 1` stretches, every one after
the first of at least `n + 1` points. -/
abbrev gapsP (n m : Nat) : Pred := fun t => ∀ i, i < m → t ≠ gapAt n i

/-- The point just after a gap, and the `n` points after it, are not gaps. -/
theorem gapsP_after {n m i k : Nat} (hk : k ≤ n) : gapsP n m (gapAt n i + 1 + k) := by
  intro j _ he
  rcases Nat.lt_or_ge i j with h | h
  · have := gapAt_lt (n := n) h; omega
  · have := gapAt_le (n := n) h; omega

/-- On `gapsP n m`, with no boundary before the last stretch has `n + 1` points,
minimum duration `n` holds and bounded existence `m` fails. -/
theorem gapsP_sep {n m : Nat} {S T Z : Pred} (hB : ∀ x, x < gapAt n m → ¬ B x) :
    body (.mindur n) B (gapsP n m) S T Z 0 ∧ ¬ body (.bexist m) B (gapsP n m) S T Z 0 := by
  refine ⟨mindur_of (fun u hu _ k hk => ?_), ?_⟩
  · obtain ⟨i, hi, rfl⟩ : ∃ i, i < m ∧ u = gapAt n i :=
      Classical.byContradiction fun hc => hu (fun i hi he => hc ⟨i, hi, he⟩)
    refine ⟨gapsP_after hk, hB _ ?_⟩
    have := gapAt_lt (n := n) hi
    omega
  · have hpos := gapAt_pos (n := n) m
    refine not_atMost_seq (N := gapAt n m - 1) (fun x hx => hB x (by omega)) m
      (fun i => match i with | 0 => 0 | i + 1 => gapAt n i + 1) (gapAt n) 0 ?_ ?_ (Nat.le_refl _)
    · intro i hi
      cases i with
      | zero =>
        refine ⟨fun j _ (he : 0 = gapAt n j) => ?_, Nat.zero_le _⟩
        have := gapAt_pos (n := n) j; omega
      | succ i =>
        refine ⟨by simpa using gapsP_after (n := n) (m := m) (i := i) (Nat.zero_le n), ?_⟩
        have := gapAt_lt (n := n) (show i < m by omega)
        show gapAt n i + 1 ≤ gapAt n m - 1
        omega
    · intro i hi
      refine ⟨fun h => h i hi rfl, ?_, ?_⟩
      · cases i with
        | zero => exact Nat.zero_le _
        | succ i =>
          have := gapAt_lt (n := n) (show i < i + 1 by omega)
          show gapAt n i + 1 ≤ gapAt n (i + 1)
          omega
      · show gapAt n i ≤ gapAt n i + 1; omega

/-- P at one point alone is one stretch. -/
theorem atMost_pt (j : Nat) : atMost B (pt j) 1 0 := by
  refine W_at j (Or.inr (W_at 1 (Or.inr (W_all (fun i => ?_))) (fun i hi => ?_))) (fun i hi => ?_)
  · show ¬ (0 + j + 1 + i = j); omega
  · show 0 + j + i = j; omega
  · show ¬ (0 + i = j); omega

/-- Minimum duration `m` fails at 0 where P rises at 1 and fails at `m + 1`,
with no boundary at 0 or 1. -/
theorem not_mindur {m : Nat} {B P S T Z : Pred} (h0 : ¬ P 0) (h1 : P 1)
    (hend : ¬ P (m + 1)) (hB : ∀ k, k ≤ 1 → ¬ B k) : ¬ body (.mindur m) B P S T Z 0 := by
  refine not_W 0 (fun h => ?_) (fun j hj => hB _ (by omega))
  rcases h with h | h
  · exact h0 h
  · refine not_W 1 (fun h => h h1) (fun j hj h => ?_) h
    rcases h with h | hs
    · exact hB _ (by omega) h
    · by_cases hj0 : j = 0
      · subst hj0
        exact h0 (by simpa using (hs 0 (Nat.zero_le _)).1)
      · have : j = 1 := by omega
        subst this
        exact hend (by simpa [Nat.add_comm] using (hs m (Nat.le_refl _)).1)

/-- Maximum duration `m` fails at 0 where P rises at 1 and holds to `m + 1`,
with no boundary up to `m + 1`. -/
theorem not_maxdur {m : Nat} {B P S T Z : Pred} (h0 : ¬ P 0) (h1 : ∀ k, 1 ≤ k → k ≤ m + 1 → P k)
    (hB : ∀ k, k ≤ m + 1 → ¬ B k) : ¬ body (.maxdur m) B P S T Z 0 := by
  refine not_W 0 (fun h => ?_) (fun j hj => hB _ (by omega))
  rcases h with h | h
  · exact h0 h
  · refine not_W 1 (fun h => h (h1 _ (by omega) (by omega))) (fun j hj h => ?_) h
    rcases h with h | ⟨hp, k, hk, h⟩
    · exact hB _ (by omega) h
    · by_cases hj0 : j = 0
      · subst hj0
        exact h0 (by simpa using hp)
      · rcases h with h | h
        · exact h (h1 _ (by omega) (by omega))
        · exact hB _ (by omega) h

end Psp
