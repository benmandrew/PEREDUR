import Psp.Exact

/-!
# The scope order is exact

`scope_exact`: for every pattern with counts of at least 1, one scope implies
another over every P, S, T, Z, Q and R exactly when `scopeLe` of the pattern's
cell relates them. This holds for every count.

Most non-edges are refuted by one pattern-independent recipe: Q or R chosen
so that the stronger scope never opens (`vacuous_*`), and a trace on which the
pattern's body fails at the point where the weaker scope reads it
(`falsifier`). The rest are refuted by small traces: `wx` for existence and
the response cell's other patterns, `wd` for minimum duration, `wp` for the
precedence cell, and `ga` for globally into after in the existence and
precedence cells. The chain patterns get a trace each for every recipe their
cell uses.
-/

namespace Psp

open Fretish

set_option linter.unusedSimpArgs false

variable {a : Pat} {P S T Z Q R : Pred}

/-- Every pattern's body fails at point `o` on some trace, whatever the
boundary does outside `[o, o + L]`. Minimum duration needs its count of at
least 1. -/
theorem falsifier (a : Pat) (ha : a.Valid) (o : Nat) :
    ∃ P S T Z : Pred, ∃ L : Nat, ∀ B : Pred, (∀ u, o ≤ u → u ≤ o + L → ¬ B u) →
      ¬ body a B P S T Z o := by
  cases a with
  | absence => exact ⟨tt, tt, ff, ff, 0, fun B hB => not_W 0 (fun h => h trivial)
      (fun j hj => hB _ (by omega) (by omega))⟩
  | universality => exact ⟨tt, ff, ff, ff, 0, fun B hB => not_W 0 id
      (fun j hj => hB _ (by omega) (by omega))⟩
  | existence => exact ⟨tt, ff, ff, ff, 0, fun B _ ⟨_, ⟨h, _⟩, _⟩ => h⟩
  | precedence => exact ⟨tt, ff, ff, ff, 0, fun B hB => not_W 0 (fun h => h trivial)
      (fun j hj h => h.elim id (hB _ (by omega) (by omega)))⟩
  | response => exact ⟨tt, ff, ff, ff, 0, fun B hB => not_W 0 (fun h => (h trivial).elim
      (fun _ ⟨⟨h, _⟩, _⟩ => h)) (fun j hj => hB _ (by omega) (by omega))⟩
  | bresp n => exact ⟨tt, ff, ff, ff, 0, fun B hB => not_W 0 (fun h => (h trivial).elim
      (fun _ ⟨_, ⟨h, _⟩, _⟩ => h)) (fun j hj => hB _ (by omega) (by omega))⟩
  | binv n => exact ⟨tt, ff, ff, ff, 0, fun B hB => not_W 0 (fun h =>
      (h trivial 0 (Nat.zero_le _)).1) (fun j hj => hB _ (by omega) (by omega))⟩
  | bexist k => exact ⟨alt o (k + 1), tt, ff, ff, 2 * (k + 1), fun B hB => by
      have := not_atMost_alt (B := B) (o := o) (N := k + 1) hB k 0 (by omega)
      rwa [Nat.mul_zero, Nat.add_zero] at this⟩
  | brec c => exact ⟨tt, ff, ff, ff, c, fun B hB => not_W 0
      (fun ⟨i, hi, h⟩ => h.elim id (hB _ (by omega) (by omega)))
      (fun j hj => hB _ (by omega) (by omega))⟩
  | mindur n =>
    have hn : 0 < n := ha
    refine ⟨pt (o + 1), ff, ff, ff, 1, fun B hB => not_W 0 (fun h => ?_)
      (fun j hj => hB _ (by omega) (by omega))⟩
    rcases h with h | h
    · ar
    · refine not_W 1 (fun h => h (by ar)) (fun j hj h => ?_) h
      rcases h with h | hs
      · exact hB _ (by omega) (by omega) h
      · have h0 := (hs 0 (Nat.zero_le _)).1
        have h1 := (hs n (Nat.le_refl _)).1
        ar
  | maxdur n =>
    refine ⟨fun t => o + 1 ≤ t, ff, ff, ff, n + 1, fun B hB => not_W 0 (fun h => ?_)
      (fun j hj => hB _ (by omega) (by omega))⟩
    rcases h with h | h
    · exact absurd h (by show ¬ (_ ≤ _); omega)
    · refine not_W 1 (fun h => h (by show _ ≤ _; omega)) (fun j hj h => ?_) h
      rcases h with h | ⟨hp, k, hk, h⟩
      · exact hB _ (by omega) (by omega) h
      · by_cases hj0 : j = 0
        · subst hj0
          exact absurd hp (by show ¬ (_ ≤ _); omega)
        · rcases h with h | h
          · exact h (by show _ ≤ _; omega)
          · exact hB _ (by omega) (by omega) h
  | pc21 => exact ⟨tt, ff, ff, ff, 0, fun B hB => not_W 0 (fun h => h trivial)
      (fun j hj h => h.elim (hB _ (by omega) (by omega)) (fun ⟨_, h, _⟩ => h trivial))⟩
  | pc12 => exact ⟨tt, ff, tt, ff, 1, fun B hB => not_W 0
      (fun h => h ⟨trivial, hB _ (by omega) (by omega), 0, ⟨trivial, hB _ (by omega) (by omega)⟩,
        fun i hi => absurd hi (Nat.not_lt_zero i)⟩)
      (fun j hj h => h.elim id (hB _ (by omega) (by omega)))⟩
  | rc12 => exact ⟨tt, ff, ff, ff, 0, fun B hB => not_W 0
      (fun h => let ⟨_, ⟨h, _⟩, _⟩ := h trivial; h) (fun j hj => hB _ (by omega) (by omega))⟩
  | rc21 => exact ⟨tt, ff, tt, ff, 1, fun B hB => not_W 0
      (fun h => let ⟨_, ⟨_, _, _, ⟨h, _⟩, _⟩, _⟩ := h ⟨trivial, 0,
        ⟨trivial, hB _ (by omega) (by omega)⟩, fun i hi => absurd hi (Nat.not_lt_zero i)⟩; h)
      (fun j hj => hB _ (by omega) (by omega))⟩
  | cc => exact ⟨tt, ff, ff, ff, 0, fun B hB => not_W 0
      (fun h => let ⟨_, ⟨h, _⟩, _⟩ := h trivial; h) (fun j hj => hB _ (by omega) (by omega))⟩

/-! ## Scopes that never open -/

theorem vacuous_Qff {k : Scope} (hk : k = .after ∨ k = .between ∨ k = .afterUntil) :
    lower k a P S T Z ff R 0 := by
  rcases hk with rfl | rfl | rfl
  · exact W_all (fun _ h => h)
  · exact fun _ ⟨h, _⟩ => h.elim
  · exact fun _ ⟨h, _⟩ => h.elim

theorem vacuous_Rff {k : Scope} (hk : k = .before ∨ k = .between) : lower k a P S T Z Q ff 0 := by
  rcases hk with rfl | rfl
  · exact fun ⟨_, h⟩ => h.elim
  · exact fun _ ⟨_, _, ⟨_, h⟩⟩ => h.elim

theorem vacuous_Rtt : lower .afterUntil a P S T Z Q tt 0 := fun _ ⟨_, h⟩ => absurd trivial h

/-- A refutation of `(k, a) ⇒ (k', a)` at position 0. -/
def Ref (k k' : Scope) (a : Pat) : Prop :=
  ∃ P S T Z Q R : Pred, lower k a P S T Z Q R 0 ∧ ¬ lower k' a P S T Z Q R 0

/-! ## The pattern-independent refutations -/

theorem ref_globally (ha : a.Valid) {k : Scope} (hk : k ≠ .globally) : Ref k .globally a := by
  obtain ⟨P, S, T, Z, L, h⟩ := falsifier a ha 0
  refine ⟨P, S, T, Z, ff, ff, ?_, h ff (fun _ _ _ h => h)⟩
  cases k with
  | globally => exact absurd rfl hk
  | before => exact vacuous_Rff (.inl rfl)
  | after => exact vacuous_Qff (.inl rfl)
  | between => exact vacuous_Qff (.inr (.inl rfl))
  | afterUntil => exact vacuous_Qff (.inr (.inr rfl))

theorem ref_after (ha : a.Valid) {k : Scope} (hk : k = .before ∨ k = .between ∨ k = .afterUntil) :
    Ref k .after a := by
  obtain ⟨P, S, T, Z, L, h⟩ := falsifier a ha 0
  have hn : ∀ R, ¬ lower .after a P S T Z (pt 0) R 0 :=
    fun _ hl => h ff (fun _ _ _ h => h) (lower_after_pt0.mp hl)
  rcases hk with rfl | rfl | rfl
  · exact ⟨P, S, T, Z, pt 0, ff, vacuous_Rff (.inl rfl), hn _⟩
  · exact ⟨P, S, T, Z, pt 0, ff, vacuous_Rff (.inr rfl), hn _⟩
  · exact ⟨P, S, T, Z, pt 0, tt, vacuous_Rtt, hn _⟩

theorem ref_before (ha : a.Valid) {k : Scope} (hk : k = .after ∨ k = .between ∨ k = .afterUntil) :
    Ref k .before a := by
  obtain ⟨P, S, T, Z, L, h⟩ := falsifier a ha 0
  exact ⟨P, S, T, Z, ff, pt (L + 1), vacuous_Qff hk,
    fun hl => h _ (fun _ _ _ => by ar) (hl ⟨L + 1, by ar⟩)⟩

theorem ref_afterUntil (ha : a.Valid) {k : Scope} (hk : k = .before ∨ k = .between) : Ref k .afterUntil a := by
  obtain ⟨P, S, T, Z, L, h⟩ := falsifier a ha 0
  exact ⟨P, S, T, Z, pt 0, ff, vacuous_Rff hk,
    fun hl => h ff (fun _ _ _ h => h) (lower_afterUntil_pt0.mp hl id)⟩

/-- Before reads its body with R at 0, where every body but existence holds;
between reads it again at 1. -/
theorem ref_before_between (hv : a.Valid) (ha : a ≠ .existence) : Ref .before .between a := by
  obtain ⟨P, S, T, Z, L, h⟩ := falsifier a hv 1
  let R : Pred := fun t => t = 0 ∨ t = L + 2
  refine ⟨P, S, T, Z, pt 1, R, fun _ => body_now (Or.inl rfl) ha, fun hl => ?_⟩
  exact h R (fun u _ _ => by simp only [R]; omega) (hl 1 ⟨rfl, by simp only [R]; omega,
    ⟨L + 1, by simp only [R]; omega⟩⟩)

/-! ## The pattern-specific refutations -/

theorem ref_before_between_existence : Ref .before .between .existence :=
  ⟨ff, pt 0, ff, ff, pt 1, pt 2, fun _ => ⟨0, ⟨rfl, by ar⟩, fun _ _ h => by ar⟩,
    fun hl => by
      obtain ⟨j, ⟨hs, _⟩, _⟩ := hl 1 ⟨rfl, by ar, ⟨1, rfl⟩⟩
      ar⟩

/-- `wx`: Q at 0 and R at `N`. A body that holds with no boundary and fails with
R as the boundary refutes globally and after into the scopes R closes. -/
theorem ref_wx_of {N : Nat} (hN : 0 < N) (h0 : body a ff P S T Z 0)
    (h1 : ¬ body a (pt N) P S T Z 0) {k k' : Scope} (hk : k = .globally ∨ k = .after)
    (hk' : k' = .before ∨ k' = .between ∨ k' = .afterUntil) : Ref k k' a := by
  refine ⟨P, S, T, Z, pt 0, pt N, ?_, ?_⟩
  · rcases hk with rfl | rfl
    · exact h0
    · exact lower_after_pt0.mpr h0
  · rcases hk' with rfl | rfl | rfl
    · exact fun hl => h1 (hl ⟨N, by ar⟩)
    · exact fun hl => h1 (lower_between_pt0.mp hl (by ar) ⟨N, by ar⟩)
    · exact fun hl => h1 (lower_afterUntil_pt0.mp hl (by ar))

/-- The `wx` traces: P at 0 and S at 1, with T at 2 for the chains that read it,
and R at 1; response chain 2-1 has T at 0, P at 1, S and R at 2. Each pattern
holds with no boundary, and fails with R as the boundary. -/
theorem ref_wx (ha : a = .existence ∨ a = .response ∨ (∃ n, a = .bresp n ∧ 0 < n) ∨
    a = .rc12 ∨ a = .rc21 ∨ a = .cc)
    {k k' : Scope} (hk : k = .globally ∨ k = .after)
    (hk' : k' = .before ∨ k' = .between ∨ k' = .afterUntil) : Ref k k' a := by
  rcases ha with rfl | rfl | ⟨n, rfl, hn⟩ | rfl | rfl | rfl
  · exact ref_wx_of (a := .existence) (P := pt 0) (S := pt 1) (T := ff) (Z := ff) Nat.one_pos
      ⟨1, ⟨rfl, id⟩, fun _ _ h => h⟩ (fun ⟨j, ⟨hs, hr⟩, _⟩ => by ar) hk hk'
  · exact ref_wx_of (a := .response) (P := pt 0) (S := pt 1) (T := ff) (Z := ff) Nat.one_pos
      (W_all (fun u hP => ⟨1 - u, ⟨by ar, id⟩, fun _ _ h => h⟩))
      (not_W 0 (fun h => let ⟨j, ⟨hs, hr⟩, _⟩ := h rfl; by ar) (fun _ _ => by ar)) hk hk'
  · exact ref_wx_of (a := (.bresp n)) (P := pt 0) (S := pt 1) (T := ff) (Z := ff) Nat.one_pos
      (W_all (fun u hP => ⟨1 - u, by ar, ⟨by ar, id⟩, fun _ _ h => h⟩))
      (not_W 0 (fun h => let ⟨j, _, ⟨hs, hr⟩, _⟩ := h rfl; by ar) (fun _ _ => by ar)) hk hk'
  · exact ref_wx_of (a := .rc12) (P := pt 0) (S := pt 1) (T := pt 2) (Z := ff) Nat.one_pos
      (W_all (fun u hP => ⟨1, ⟨by ar, id, 0, ⟨by ar, id⟩, fun _ _ h => h⟩, fun _ _ h => h⟩))
      (not_W 0 (fun h => let ⟨j, ⟨hs, hr, _⟩, _⟩ := h rfl; by ar) (fun _ _ => by ar)) hk hk'
  · exact ref_wx_of (a := .rc21) (P := pt 1) (S := pt 2) (T := pt 0) (Z := ff) (N := 2) (by omega)
      (W_all (fun u ⟨hT, _⟩ => ⟨0, ⟨by ar, id, 1, ⟨by ar, id⟩, fun _ _ h => h⟩, fun _ _ h => h⟩))
      (not_W 0 (fun h =>
        let ⟨j, ⟨hp, _, k, ⟨hs, hr⟩, _⟩, _⟩ :=
          h ⟨rfl, 0, ⟨by ar, by ar⟩, fun _ h => absurd h (Nat.not_lt_zero _)⟩
        by ar) (fun _ _ => by ar)) hk hk'
  · exact ref_wx_of (a := .cc) (P := pt 0) (S := pt 1) (T := pt 2) (Z := ff) Nat.one_pos
      (W_all (fun u hP => ⟨1, ⟨by ar, id, id, 0, ⟨by ar, id⟩, fun _ _ => ⟨id, id⟩⟩,
        fun _ _ h => h⟩))
      (not_W 0 (fun h => let ⟨j, ⟨hs, hr, _⟩, _⟩ := h rfl; by ar) (fun _ _ => by ar)) hk hk'

/-- The `wx` trace for bounded invariance: P at 0, S throughout, and R at 1,
which the invariance may not meet. -/
theorem ref_wx_binv {n : Nat} (hn : 0 < n) {k k' : Scope} (hk : k = .globally ∨ k = .after)
    (hk' : k' = .before ∨ k' = .between ∨ k' = .afterUntil) : Ref k k' (.binv n) :=
  ref_wx_of (a := .binv n) (P := pt 0) (S := tt) (T := ff) (Z := ff) Nat.one_pos
    (W_all (fun _ _ _ _ => ⟨trivial, id⟩))
    (not_W 0 (fun h => (h rfl 1 hn).2 rfl) (fun _ _ => by ar)) hk hk'

/-- `wd`: P from 1 on, Q at 0, R at 2. Minimum duration holds with no
boundary, and fails where R cuts the stretch. -/
theorem ref_wd {n : Nat} (hn : 0 < n) {k k' : Scope} (hk : k = .globally ∨ k = .after)
    (hk' : k' = .before ∨ k' = .between ∨ k' = .afterUntil) : Ref k k' (.mindur n) := by
  have h0 : body (.mindur n) ff from1 ff ff ff 0 := mindur_of (fun u hu hp k hk => ⟨by ar, id⟩)
  have h1 : ¬ body (.mindur n) (pt 2) from1 ff ff ff 0 := by
    refine not_W 0 (fun h => ?_) (fun _ _ => by ar)
    rcases h with h | h
    · ar
    · refine not_W 1 (fun h => h (by ar)) (fun j hj h => ?_) h
      rcases h with h | hs
      · ar
      · have h2 := hs 0 (Nat.zero_le _)
        have h3 := hs 1 hn
        ar
  refine ⟨from1, ff, ff, ff, pt 0, pt 2, ?_, ?_⟩
  · rcases hk with rfl | rfl
    · exact h0
    · exact lower_after_pt0.mpr h0
  · rcases hk' with rfl | rfl | rfl
    · exact fun hl => h1 (hl ⟨2, rfl⟩)
    · exact fun hl => h1 (lower_between_pt0.mp hl (by ar) ⟨2, rfl⟩)
    · exact fun hl => h1 (lower_afterUntil_pt0.mp hl (by ar))

/-- `wp`: Q at 0 and 2, R at 4. A body that holds with no boundary at 0 and
fails at 2 under R refutes globally and after into between and after-until. -/
theorem ref_wp_of (h0 : body a ff P S T Z 0) (h2 : ¬ body a (pt 4) P S T Z 2) {k k' : Scope}
    (hk : k = .globally ∨ k = .after) (hk' : k' = .between ∨ k' = .afterUntil) : Ref k k' a := by
  let Q : Pred := fun t => t = 0 ∨ t = 2
  refine ⟨P, S, T, Z, Q, pt 4, ?_, ?_⟩
  · rcases hk with rfl | rfl
    · exact h0
    · exact W_of_now ⟨Or.inl rfl, h0⟩
  · rcases hk' with rfl | rfl
    · exact fun hl => h2 (hl 2 ⟨Or.inr rfl, by ar, ⟨2, rfl⟩⟩)
    · exact fun hl => h2 (hl 2 ⟨Or.inr rfl, by ar⟩)

/-- The `wp` traces: S at 1 and P at 3 for precedence, with T at 2 for
precedence chain 2-1; S at 1, P at 2 and T at 3 for precedence chain 1-2. Each
holds from the first Q, and fails from the second, where P comes before S or R. -/
theorem ref_wp (ha : a = .precedence ∨ a = .pc21 ∨ a = .pc12) {k k' : Scope}
    (hk : k = .globally ∨ k = .after) (hk' : k' = .between ∨ k' = .afterUntil) : Ref k k' a := by
  rcases ha with rfl | rfl | rfl
  · exact ref_wp_of (a := .precedence) (P := pt 3) (S := pt 1) (T := ff) (Z := ff)
      (W_at 1 (Or.inl rfl) (fun _ _ => by ar))
      (not_W 1 (fun h => h rfl) (fun _ _ h => h.elim (by ar) (by ar))) hk hk'
  · exact ref_wp_of (a := .pc21) (P := pt 3) (S := pt 1) (T := pt 2) (Z := ff)
      (W_at 1 (Or.inr ⟨rfl, by ar, W_of_now (Or.inl rfl)⟩) (fun _ _ => by ar))
      (not_W 1 (fun h => h rfl) (fun _ _ h => h.elim (by ar) (fun ⟨hs, _⟩ => by ar))) hk hk'
  · exact ref_wp_of (a := .pc12) (P := pt 2) (S := pt 1) (T := pt 3) (Z := ff)
      (W_at 1 (Or.inl rfl) (fun _ _ ⟨hp, _⟩ => by ar))
      (not_W 0 (fun h => h ⟨rfl, by ar, 0, ⟨rfl, by ar⟩, fun _ h => absurd h (Nat.not_lt_zero _)⟩)
        (fun _ _ h => h.elim (by ar) (by ar))) hk hk'

/-- `ga`: Q at 1 alone. After reads its body from 1; globally reads it at 0. -/
theorem ref_ga_of (h0 : body a ff P S T Z 0) (h1 : ¬ body a ff P S T Z 1) :
    Ref .globally .after a := by
  refine ⟨P, S, T, Z, pt 1, ff, h0, fun hl => h1 ?_⟩
  rcases W_reach hl 1 with h | ⟨i, hi, hq, hx⟩
  · exact absurd rfl h
  · have : i = 1 := by ar
    subst this
    exact hx

/-- The `ga` traces: S at 0, with P at 2 for precedence, and T at 1 for
precedence chain 2-1; S at 0, P at 1 and T at 2 for precedence chain 1-2. -/
theorem ref_globally_after (ha : a = .existence ∨ a = .precedence ∨ a = .pc21 ∨ a = .pc12) :
    Ref .globally .after a := by
  rcases ha with rfl | rfl | rfl | rfl
  · exact ref_ga_of (a := .existence) (P := ff) (S := pt 0) (T := ff) (Z := ff) ⟨0, ⟨rfl, id⟩,
      fun _ _ h => h⟩
      (fun ⟨j, ⟨hs, _⟩, _⟩ => by ar)
  · exact ref_ga_of (a := .precedence) (P := pt 2) (S := pt 0) (T := ff) (Z := ff)
      (W_of_now (Or.inl rfl))
      (not_W 1 (fun h => h rfl) (fun _ _ h => h.elim (by ar) id))
  · exact ref_ga_of (a := .pc21) (P := pt 2) (S := pt 0) (T := pt 1) (Z := ff)
      (W_of_now (Or.inr ⟨rfl, by ar, W_of_now (Or.inl rfl)⟩))
      (not_W 1 (fun h => h rfl) (fun _ _ h => h.elim id (fun ⟨hs, _⟩ => by ar)))
  · exact ref_ga_of (a := .pc12) (P := pt 1) (S := pt 0) (T := pt 2) (Z := ff)
      (W_of_now (Or.inl rfl))
      (not_W 0 (fun h => h ⟨rfl, id, 0, ⟨rfl, id⟩, fun _ h => absurd h (Nat.not_lt_zero _)⟩)
        (fun _ _ h => h.elim (by ar) id))

/-- Every non-edge of a cell has a refutation. -/
theorem refute {k k' : Scope} (ha : a.Valid) (hn : ¬ scopeLe a.cell k k') : Ref k k' a := by
  have hv := ha
  cases a <;> cases k <;> cases k' <;> simp [scopeLe, Pat.cell, Pat.Valid] at hn ha <;>
  first
  | (refine ref_globally hv ?_; decide)
  | (refine ref_after hv ?_; decide)
  | (refine ref_before hv ?_; decide)
  | (refine ref_afterUntil hv ?_; decide)
  | exact ref_before_between_existence
  | (refine ref_before_between hv ?_; intro h; cases h; done)
  | (refine ref_wd ha ?_ ?_ <;> decide)
  | (refine ref_wx_binv ha ?_ ?_ <;> decide)
  | (refine ref_globally_after ?_; decide)
  | (refine ref_wp ?_ ?_ ?_ <;> decide)
  | (refine ref_wx (.inl rfl) ?_ ?_ <;> decide)
  | (refine ref_wx (.inr (.inl rfl)) ?_ ?_ <;> decide)
  | (refine ref_wx (.inr (.inr (.inl ⟨_, rfl, ha⟩))) ?_ ?_ <;> decide)
  | (refine ref_wx (.inr (.inr (.inr (.inl rfl)))) ?_ ?_ <;> decide)
  | (refine ref_wx (.inr (.inr (.inr (.inr (.inl rfl))))) ?_ ?_ <;> decide)
  | (refine ref_wx (.inr (.inr (.inr (.inr (.inr rfl))))) ?_ ?_ <;> decide)

/-- For every pattern the C++ accepts, one scope implies another over every
P, S, T, Z, Q and R exactly when the pattern's cell says so. -/
theorem scope_exact (ha : a.Valid) (k k' : Scope) : Implies k a k' a ↔ scopeLe a.cell k k' := by
  refine ⟨fun h => ?_, scope_sound⟩
  apply Classical.byContradiction
  intro hn
  obtain ⟨P, S, T, Z, Q, R, h1, h2⟩ := refute ha hn
  exact h2 (h P S T Z Q R 0 h1)

end Psp
