import Psp.Witness

/-!
# Separating traces for the chain patterns

The traces `Psp.Exact` uses wherever a chain pattern is the source or the
target of a non-edge. Each is stated under every boundary that holds nowhere
up to some point `N` (`SepG`), so one trace serves both the unbounded class,
at `B = ff`, and the classes under a boundary, at `B` true at `N + 1` alone.

A chain source against a target outside the chains reads T as `a.tsel` and Z
as `ff`: with T true, precedence chain 2-1 asks only for S without P before
the first P, and response chain 1-2 and the constrained chain ask only for
S, one point clear of the boundary, after each P; with T false, precedence
chain 1-2 and response chain 2-1 hold on every trace (`chain_holds`). A chain
target gets one trace for every source, and a second for precedence chain
2-1 or minimum duration where the first cannot hold them.
-/

namespace Psp

open Fretish

set_option linter.unusedSimpArgs false

variable {a b : Pat}

/-- The chain patterns, which read T. -/
def Pat.chain : Pat → Bool
  | .pc21 | .pc12 | .rc12 | .rc21 | .cc => true
  | _ => false

/-- The T a chain source reads on the trace of a target outside the chains. -/
def Pat.tsel : Pat → Pred
  | .pc12 | .rc21 => ff
  | _ => tt

/-- Two bodies told apart under every boundary that holds nowhere up to `N`. -/
def SepG (N : Nat) (a b : Pat) : Prop :=
  ∃ P S T Z : Pred, ∀ B : Pred, (∀ x, x ≤ N → ¬ B x) →
    body a B P S T Z 0 ∧ ¬ body b B P S T Z 0

set_option hygiene false in
/-- Closes `¬ B x` from `hB : ∀ x, x ≤ N → ¬ B x`. -/
macro "nb" : tactic => `(tactic| (refine hB _ ?_; ar))

set_option hygiene false in
/-- An edge of the bounded order read from a body that holds on the trace. -/
macro "srcG " h:term : tactic =>
  `(tactic| (refine edge_bounded ?_ (hB 0 (Nat.zero_le _)) $h; simp [patLe] <;> omega))

variable {B P S T Z : Pred} {t : Nat}

/-! ## Chain sources -/

theorem rc12_tt (h : W (fun u => P u → evB B (fun v => S v ∧ ¬ B (v + 1)) u) B t) :
    body .rc12 B P S tt Z t :=
  W_mono (fun _ h hP =>
    let ⟨j, ⟨⟨hs, hb1⟩, hb⟩, hi⟩ := h hP
    ⟨j, ⟨hs, hb, 0, ⟨trivial, by simpa using hb1⟩, fun _ h => absurd h (Nat.not_lt_zero _)⟩, hi⟩)
    (fun _ => id) h

/-- With Z false, the constrained chain is response chain 1-2. -/
theorem cc_of_rc12 (h : body .rc12 B P S T Z t) : body .cc B P S T ff t :=
  W_mono (fun _ h hP =>
    let ⟨j, ⟨hs, hb, k, hk, hi'⟩, hi⟩ := h hP
    ⟨j, ⟨hs, hb, id, k, hk, fun i hi => ⟨hi' i hi, id⟩⟩, hi⟩) (fun _ => id) h

/-- Each chain holds at T `a.tsel` and Z false, from what it asks of P and S there. -/
theorem chain_holds (hc : a.chain = true)
    (hp : a = .pc21 → W (neg P) (fun u => B u ∨ (S u ∧ ¬ P u)) 0)
    (hr : a = .rc12 ∨ a = .cc → W (fun u => P u → evB B (fun v => S v ∧ ¬ B (v + 1)) u) B 0) :
    body a B P S a.tsel ff 0 := by
  cases a <;> simp [Pat.chain] at hc
  · exact W_mono (fun _ => id) (fun _ h => h.imp id (fun ⟨hs, hp⟩ =>
      ⟨hs, hp, W_of_now (Or.inl trivial)⟩)) (hp rfl)
  · exact W_all (fun _ ⟨_, _, _, ⟨h, _⟩, _⟩ => h)
  · exact rc12_tt (hr (.inl rfl))
  · exact W_all (fun _ ⟨h, _⟩ => (h : False).elim)
  · exact cc_of_rc12 (rc12_tt (Z := ff) (hr (.inr rfl)))

/-- P at 1 alone, S up to 1: the chains hold, absence fails. -/
theorem sepG_chain_absence (hc : a.chain = true) : SepG 3 a .absence :=
  ⟨pt 1, fun t => t ≤ 1, a.tsel, ff, fun B hB =>
    ⟨chain_holds hc (fun _ => W_of_now (Or.inr ⟨by ar, by ar⟩))
      (fun _ => W_all (fun u hP => ⟨0, ⟨⟨by ar, by nb⟩, by nb⟩,
        fun i hi => absurd hi (Nat.not_lt_zero i)⟩)),
     not_W 1 (fun h => h rfl) (fun j hj h => hB _ (by omega) h)⟩⟩

theorem sepG_chain_precedence (hc : a.chain = true) (hna : ¬ patLe .bounded a .precedence) :
    SepG 3 a .precedence :=
  ⟨pt 0, from1, a.tsel, ff, fun B hB =>
    ⟨chain_holds hc (fun h => by subst h; simp [patLe] at hna)
      (fun _ => W_all (fun u hP => ⟨1, ⟨⟨by ar, by nb⟩, by nb⟩, fun i hi => by nb⟩)),
     not_W 0 (by ar) (fun j hj h => h.elim (by ar) (hB _ (by omega)))⟩⟩

theorem sepG_chain_response (hc : a.chain = true) (hna : ¬ patLe .bounded a .response) :
    SepG 3 a .response :=
  ⟨pt 1, pt 0, a.tsel, ff, fun B hB =>
    ⟨chain_holds hc (fun _ => W_of_now (Or.inr ⟨rfl, by ar⟩))
      (fun h => by rcases h with rfl | rfl <;> simp [patLe] at hna),
     not_W 1 (fun h => let ⟨j, ⟨hs, _⟩, _⟩ := h rfl; by ar)
      (fun j hj h => hB _ (by omega) h)⟩⟩

theorem sepG_chain_bresp {m : Nat} (hc : a.chain = true) : SepG (m + 3) a (.bresp m) :=
  ⟨pt 1, two m, a.tsel, ff, fun B hB =>
    ⟨chain_holds hc (fun _ => W_of_now (Or.inr ⟨Or.inl rfl, by ar⟩))
      (fun _ => W_all (fun u hP => ⟨m + 2 - u, ⟨⟨by ar, by nb⟩, by nb⟩, fun i hi => by nb⟩)),
     not_W 1 (fun h => let ⟨k, hk, ⟨hs, _⟩, _⟩ := h rfl; by ar)
      (fun j hj h => hB _ (by omega) h)⟩⟩

theorem sepG_chain_binv {m : Nat} (hm : 0 < m) (hc : a.chain = true) :
    SepG (m + 2) a (.binv m) :=
  ⟨pt 1, skip (m + 1), a.tsel, ff, fun B hB =>
    ⟨chain_holds hc (fun _ => W_of_now (Or.inr ⟨by ar, by ar⟩))
      (fun _ => W_all (fun u hP => ⟨0, ⟨⟨by ar, by nb⟩, by nb⟩,
        fun i hi => absurd hi (Nat.not_lt_zero i)⟩)),
     not_W 1 (fun h => absurd (h rfl m (Nat.le_refl _)).1 (by ar))
      (fun j hj h => hB _ (by omega) h)⟩⟩

theorem sepG_chain_bexist {m : Nat} (hc : a.chain = true) : SepG (2 * m + 3) a (.bexist m) := by
  refine ⟨alt 1 (m + 1), tt, a.tsel, ff, fun B hB =>
    ⟨chain_holds hc (fun _ => W_of_now (Or.inr ⟨trivial, by ar⟩))
      (fun _ => W_all (fun u hP => ⟨0, ⟨⟨trivial, by nb⟩, by nb⟩,
        fun i hi => absurd hi (Nat.not_lt_zero i)⟩)), fun h => ?_⟩⟩
  have h1 := atMost_step (hB 0 (Nat.zero_le _)) h
  rw [Nat.zero_add] at h1
  have := not_atMost_alt (B := B) (o := 1) (N := m + 1) (fun u _ hu => hB u (by omega)) m 0
    (by omega)
  rw [Nat.mul_zero, Nat.add_zero] at this
  exact this h1

theorem sepG_chain_mindur {m : Nat} (hm : 0 < m) (hc : a.chain = true) :
    SepG 2 a (.mindur m) :=
  ⟨pt 1, tt, a.tsel, ff, fun B hB =>
    ⟨chain_holds hc (fun _ => W_of_now (Or.inr ⟨trivial, by ar⟩))
      (fun _ => W_all (fun u hP => ⟨0, ⟨⟨trivial, by nb⟩, by nb⟩,
        fun i hi => absurd hi (Nat.not_lt_zero i)⟩)),
     not_mindur (by ar) rfl (by ar) (fun k hk => hB k (by omega))⟩⟩

theorem sepG_chain_maxdur {m : Nat} (hc : a.chain = true) : SepG (m + 2) a (.maxdur m) :=
  ⟨blk (m + 1), tt, a.tsel, ff, fun B hB =>
    ⟨chain_holds hc (fun _ => W_of_now (Or.inr ⟨trivial, by ar⟩))
      (fun _ => W_all (fun u hP => ⟨0, ⟨⟨trivial, by nb⟩, by nb⟩,
        fun i hi => absurd hi (Nat.not_lt_zero i)⟩)),
     not_maxdur (by ar) (fun k _ _ => by ar) (fun k hk => hB k (by omega))⟩⟩

/-! ## Chain targets -/

/-- Precedence chain 2-1 fails where P holds at 1 and neither T nor the boundary does. -/
theorem not_pc21 (hP : P 1) (hT : ¬ T 1) (hB0 : ¬ B 0) (hB1 : ¬ B 1) :
    ¬ body .pc21 B P S T Z 0 := by
  refine not_W 1 (fun h => h hP) (fun j hj h => ?_)
  rcases (show j = 0 ∨ j = 1 by omega) with rfl | rfl
  · rcases h with h | ⟨_, _, hx⟩
    · exact hB0 h
    · rcases W_now hx with h | h
      · exact h.elim hT hB1
      · exact h hP
  · rcases h with h | ⟨_, h, _⟩
    · exact hB1 h
    · exact h hP

/-- P at 1, T from 3: precedence chain 2-1 fails, since T does not follow S
before P, and every other pattern holds but minimum duration, which gets P from
1 on. -/
theorem sepG_pc21 (ha : a.Valid) (hna : ¬ patLe .bounded a .pc21) : ∃ N, SepG N a .pc21 := by
  by_cases hv : ∃ n, a = .binv n
  · obtain ⟨n, rfl⟩ := hv
    exact ⟨n + 4, pt 1, tt, fun t => 3 ≤ t, ff, fun B hB =>
      ⟨W_all (fun u hP k hk => ⟨trivial, by nb⟩),
       not_pc21 rfl (by ar) (hB 0 (by omega)) (hB 1 (by omega))⟩⟩
  by_cases hx : ∃ n, a = .mindur n
  · obtain ⟨n, rfl⟩ := hx
    exact ⟨n + 1, from1, tt, ff, ff, fun B hB =>
      ⟨mindur_of (fun u hu hp k hk => ⟨by ar, by nb⟩),
       not_pc21 (by ar) id (hB 0 (by omega)) (hB 1 (by omega))⟩⟩
  · refine ⟨4, pt 1, tt, fun t => 3 ≤ t, ff, fun B hB =>
      ⟨?_, not_pc21 rfl (by ar) (hB 0 (by omega)) (hB 1 (by omega))⟩⟩
    have hU : body .universality B (pt 1) tt (fun t => 3 ≤ t) ff 0 := W_all (fun _ => trivial)
    have hX : body (.bexist 1) B (pt 1) tt (fun t => 3 ≤ t) ff 0 := atMost_pt 1
    have hM : ∀ n, 0 < n → body (.maxdur n) B (pt 1) tt (fun t => 3 ≤ t) ff 0 :=
      fun n hn => maxdur_of (fun u _ hp => ⟨1, hn, Or.inl (by ar)⟩)
    have hC : body .cc B (pt 1) tt (fun t => 3 ≤ t) ff 0 :=
      W_all (fun u hP => ⟨0, ⟨trivial, by nb, id, 1, ⟨by ar, by nb⟩, fun i hi => ⟨by nb, id⟩⟩,
        fun i hi => absurd hi (Nat.not_lt_zero i)⟩)
    cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
      first | srcG hU | srcG hX | srcG hC | exact hM _ ha | exact absurd ⟨_, rfl⟩ hx | exact absurd ⟨_, rfl⟩ hv

/-- P at 0 and S and T from 1: precedence chain 1-2 fails, since P comes
before S with T after it. -/
theorem sepG_pc12 (ha : a.Valid) (hna : ¬ patLe .bounded a .pc12) : SepG 3 a .pc12 := by
  refine ⟨pt 0, from1, from1, ff, fun B hB => ⟨?_, not_W 0
    (fun h => h ⟨rfl, hB 0 (by omega), 0, ⟨by ar, by nb⟩,
        fun i hi => absurd hi (Nat.not_lt_zero i)⟩)
    (fun j hj h => h.elim (by ar) (hB _ (by omega)))⟩⟩
  have hC : body .cc B (pt 0) from1 from1 ff 0 :=
    W_all (fun u hP => ⟨1, ⟨by ar, by nb, id, 0, ⟨by ar, by nb⟩,
      fun i hi => absurd hi (Nat.not_lt_zero i)⟩, fun i hi => by nb⟩)
  have hS : body (.bresp 1) B (pt 0) from1 from1 ff 0 :=
    W_all (fun u hP => ⟨1, Nat.le_refl _, ⟨by ar, by nb⟩, fun i hi => by nb⟩)
  have hE : body .existence B (pt 0) from1 from1 ff 0 := ⟨1, ⟨by ar, by nb⟩, fun i hi => by nb⟩
  have hR : body (.brec 1) B (pt 0) from1 from1 ff 0 :=
    W_all (fun u => ⟨1, Nat.le_refl _, Or.inl (by ar)⟩)
  have hX : body (.bexist 1) B (pt 0) from1 from1 ff 0 := atMost_pt 0
  have hMin : ∀ n, body (.mindur n) B (pt 0) from1 from1 ff 0 :=
    fun n => mindur_of (fun u hu hp => absurd hp (by ar))
  have hMax : ∀ n, body (.maxdur n) B (pt 0) from1 from1 ff 0 :=
    fun n => maxdur_of (fun u hu hp => absurd hp (by ar))
  cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
    first | srcG hC | srcG hS | srcG hE | srcG hR | srcG hX | exact hMin _ | exact hMax _

/-- P at 1, S at 0 and T at 1, Z throughout: precedence chain 2-1 holds, and
response chain 1-2 and the constrained chain fail, since no S follows P. -/
theorem sepG_pc21_src (hb : b = .rc12 ∨ b = .cc) : SepG 2 .pc21 b :=
  ⟨pt 1, pt 0, pt 1, tt, fun B hB =>
    ⟨W_of_now (Or.inr ⟨rfl, by ar, W_of_now (Or.inl rfl)⟩), by
      rcases hb with rfl | rfl
      · exact not_W 1 (fun h => let ⟨j, ⟨hs, _⟩, _⟩ := h rfl; by ar)
          (fun j hj h => hB _ (by omega) h)
      · exact not_W 1 (fun h => let ⟨j, ⟨hs, _⟩, _⟩ := h rfl; by ar)
          (fun j hj h => hB _ (by omega) h)⟩⟩

/-- P at 0 and T false: response chain 1-2 fails, and every source but
precedence chain 2-1 holds. -/
theorem sepG_rc12 (ha : a.Valid) (hna : ¬ patLe .bounded a .rc12) : ∃ N, SepG N a .rc12 := by
  by_cases hx : a = .pc21
  · subst hx
    exact ⟨_, sepG_pc21_src (.inl rfl)⟩
  by_cases hv : ∃ n, a = .binv n
  · obtain ⟨n, rfl⟩ := hv
    exact ⟨n + 2, pt 0, tt, ff, ff, fun B hB => ⟨W_all (fun u hP k hk => ⟨trivial, by nb⟩),
      not_W 0 (fun h => let ⟨_, ⟨_, _, _, ⟨h, _⟩, _⟩, _⟩ := h rfl; h)
        (fun j hj h => hB _ (by omega) h)⟩⟩
  refine ⟨2, pt 0, tt, ff, ff, fun B hB => ⟨?_, not_W 0
    (fun h => let ⟨_, ⟨_, _, _, ⟨h, _⟩, _⟩, _⟩ := h rfl; h)
    (fun j hj h => hB _ (by omega) h)⟩⟩
  have hU : body .universality B (pt 0) tt ff ff 0 := W_all (fun _ => trivial)
  have hX : body (.bexist 1) B (pt 0) tt ff ff 0 := atMost_pt 0
  have hMin : ∀ n, body (.mindur n) B (pt 0) tt ff ff 0 :=
    fun n => mindur_of (fun u hu hp => absurd hp (by ar))
  have hMax : ∀ n, body (.maxdur n) B (pt 0) tt ff ff 0 :=
    fun n => maxdur_of (fun u hu hp => absurd hp (by ar))
  cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
    first | srcG hU | srcG hX | exact hMin _ | exact hMax _ | exact absurd rfl hx | exact absurd ⟨_, rfl⟩ hv

/-- P at 0 and Z throughout: the constrained chain fails, and every source but
precedence chain 2-1 holds. -/
theorem sepG_cc (ha : a.Valid) (hna : ¬ patLe .bounded a .cc) : ∃ N, SepG N a .cc := by
  by_cases hx : a = .pc21
  · subst hx
    exact ⟨_, sepG_pc21_src (.inr rfl)⟩
  by_cases hv : ∃ n, a = .binv n
  · obtain ⟨n, rfl⟩ := hv
    exact ⟨n + 2, pt 0, tt, tt, tt, fun B hB => ⟨W_all (fun u hP k hk => ⟨trivial, by nb⟩),
      not_W 0 (fun h => let ⟨_, ⟨_, _, hz, _⟩, _⟩ := h rfl; hz trivial)
        (fun j hj h => hB _ (by omega) h)⟩⟩
  refine ⟨2, pt 0, tt, tt, tt, fun B hB => ⟨?_, not_W 0
    (fun h => let ⟨_, ⟨_, _, hz, _⟩, _⟩ := h rfl; hz trivial)
    (fun j hj h => hB _ (by omega) h)⟩⟩
  have hU : body .universality B (pt 0) tt tt tt 0 := W_all (fun _ => trivial)
  have hX : body (.bexist 1) B (pt 0) tt tt tt 0 := atMost_pt 0
  have hMin : ∀ n, body (.mindur n) B (pt 0) tt tt tt 0 :=
    fun n => mindur_of (fun u hu hp => absurd hp (by ar))
  have hMax : ∀ n, body (.maxdur n) B (pt 0) tt tt tt 0 :=
    fun n => maxdur_of (fun u hu hp => absurd hp (by ar))
  have hC : body .rc12 B (pt 0) tt tt tt 0 :=
    W_all (fun u hP => ⟨0, ⟨trivial, by nb, 0, ⟨trivial, by nb⟩,
      fun i hi => absurd hi (Nat.not_lt_zero i)⟩, fun i hi => absurd hi (Nat.not_lt_zero i)⟩)
  cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
    first | srcG hU | srcG hX | srcG hC | exact hMin _ | exact hMax _ | exact absurd rfl hx | exact absurd ⟨_, rfl⟩ hv

/-- Response chain 2-1 fails at 0 where T holds, P follows at 1, and no S follows P. -/
theorem not_rc21 {B P S T Z : Pred} (hT : T 0) (hP : P 1) (hS : ∀ u, 1 ≤ u → ¬ S u)
    (hB0 : ¬ B 0) (hB1 : ¬ B 1) : ¬ body .rc21 B P S T Z 0 :=
  not_W 0 (fun h =>
    let ⟨j, ⟨_, _, k, ⟨hs, _⟩, _⟩, _⟩ := h ⟨hT, 0, ⟨hP, hB1⟩,
        fun i hi => absurd hi (Nat.not_lt_zero i)⟩
    hS _ (by omega) hs)
    (fun j hj h => by rcases (show j = 0 by omega) with rfl; exact hB0 h)

/-- T at 0 and 1, P at 1 and S at 0: response chain 2-1 fails, since no S follows
P, and every source the order allows holds but minimum duration, which gets P
from 1 on, and bounded recurrence, which holds only where the boundary comes
soon. -/
theorem sepG_rc21 (ha : a.Valid) (hna : ¬ patLe .bounded a .rc21) (hr : ∀ c, a ≠ .brec c) :
    ∃ N, SepG N a .rc21 := by
  by_cases hx : ∃ n, a = .mindur n
  · obtain ⟨n, rfl⟩ := hx
    exact ⟨n + 1, from1, pt 0, pt 0, ff, fun B hB =>
      ⟨mindur_of (fun u hu hp k hk => ⟨by ar, by nb⟩),
       not_rc21 rfl (by ar) (fun u hu h => by ar) (hB 0 (by omega)) (hB 1 (by omega))⟩⟩
  · refine ⟨2, pt 1, pt 0, fun t => t ≤ 1, ff, fun B hB =>
      ⟨?_, not_rc21 (by ar) rfl (fun u hu h => by ar) (hB 0 (by omega)) (hB 1 (by omega))⟩⟩
    have hC : body .pc21 B (pt 1) (pt 0) (fun t => t ≤ 1) ff 0 :=
      W_of_now (Or.inr ⟨rfl, by ar, W_of_now (Or.inl (by ar))⟩)
    have hE : body .existence B (pt 1) (pt 0) (fun t => t ≤ 1) ff 0 :=
      ⟨0, ⟨rfl, by nb⟩, fun i hi => absurd hi (Nat.not_lt_zero i)⟩
    have hX : body (.bexist 1) B (pt 1) (pt 0) (fun t => t ≤ 1) ff 0 := atMost_pt 1
    have hM : ∀ n, 0 < n → body (.maxdur n) B (pt 1) (pt 0) (fun t => t ≤ 1) ff 0 :=
      fun n hn => maxdur_of (fun u _ hp => ⟨1, hn, Or.inl (by ar)⟩)
    cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
      first | srcG hC | srcG hE | srcG hX | exact hM _ ha | exact absurd ⟨_, rfl⟩ hx |
        exact absurd rfl (hr _)

/-- Under a boundary at 2, bounded recurrence holds where S holds at 0 alone,
and response chain 2-1 fails. -/
theorem sepG_brec_rc21 {c : Nat} (hc : 0 < c) :
    ∃ B P S T Z : Pred, ¬ B 0 ∧ F B 0 ∧ body (.brec c) B P S T Z 0 ∧ ¬ body .rc21 B P S T Z 0 :=
  ⟨pt 2, pt 1, pt 0, fun t => t ≤ 1, ff, by ar, ⟨2, rfl⟩,
    W_at 2 rfl (fun i hi => by
      rcases (show i = 0 ∨ i = 1 by omega) with rfl | rfl
      · exact ⟨0, Nat.zero_le _, Or.inl rfl⟩
      · exact ⟨1, hc, Or.inr rfl⟩),
    not_rc21 (by ar) rfl (fun u hu h => by ar) (by ar) (by ar)⟩

end Psp
