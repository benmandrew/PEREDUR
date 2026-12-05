import Psp.ChainSep

/-!
# The pattern order is exact

`pattern_exact`: under every scope, for patterns with counts of at least 1,
one pattern implies another over every P, S, T, Z, Q and R exactly when `patLe`
of the scope's class relates them. This holds for every count, not only for
the counts 1 to 4 that `scripts/psp_field_orders.py` measures.

For each target pattern there is one trace (two for bounded response under a
boundary) on which the target fails and every pattern the order does not put
above it holds. The traces are bodies at position 0: with no boundary for the
unbounded class (`SepU`), and with a boundary that does not hold at 0 and
holds later for the others (`SepB`). The sources are shown to hold through
one or two strongest patterns and the edges of `Psp.PatternOrder`.
A duration source gets traces of its own: P true throughout against the
patterns that P alone refutes, and stretches of P against bounded existence.
A chain source, or a chain target, gets the traces of `Psp.ChainSep`.
`not_implies_U` and `not_implies_B` turn a body trace into a refutation of
whole requirements, with Q true at position 0 alone.
-/

namespace Psp

open Fretish

set_option linter.unusedSimpArgs false

/-- Two bodies told apart with no boundary. -/
def SepU (a b : Pat) : Prop :=
  ∃ P S T Z : Pred, body a ff P S T Z 0 ∧ ¬ body b ff P S T Z 0

/-- Two bodies told apart under a boundary that closes the scope after 0. -/
def SepB (a b : Pat) : Prop :=
  ∃ B P S T Z : Pred, ¬ B 0 ∧ F B 0 ∧ body a B P S T Z 0 ∧ ¬ body b B P S T Z 0

/-- Two bodies told apart under a boundary that holds somewhere. -/
def SepF (a b : Pat) : Prop :=
  ∃ B P S T Z : Pred, F B 0 ∧ body a B P S T Z 0 ∧ ¬ body b B P S T Z 0

/-- An edge read from a body that holds on the trace. -/
macro "srcU " h:term : tactic => `(tactic| (refine edge_unbounded ?_ $h; simp [patLe] <;> omega))

macro "srcB " hb:term:max h:term : tactic =>
  `(tactic| (refine edge_bounded ?_ $hb $h; simp [patLe] <;> omega))


variable {a b : Pat}

/-- The duration patterns, whose sources need traces of their own. -/
def Pat.dur : Pat → Bool
  | .mindur _ | .maxdur _ => true
  | _ => false

/-! ## The duration patterns -/

/-- A duration pattern holds where P always holds, and these targets fail there. -/
theorem sepU_dur (hd : a.dur = true) (hb : b = .absence ∨ b = .precedence ∨ b = .response ∨
    (∃ m, b = .bresp m) ∨ ∃ m, b = .binv m) : SepU a b := by
  refine ⟨tt, ff, ff, ff, ?_, ?_⟩
  · cases a <;> (try simp [Pat.dur] at hd) <;> exact W_all (fun _ => Or.inl trivial)
  · rcases hb with rfl | rfl | rfl | ⟨m, rfl⟩ | ⟨m, rfl⟩
    · exact not_W 0 (fun h => h trivial) (fun _ _ h => h)
    · exact not_W 0 (fun h => h trivial) (fun _ _ h => h.elim id id)
    · exact not_W 0 (fun h => let ⟨_, ⟨h, _⟩, _⟩ := h trivial; h) (fun _ _ h => h)
    · exact not_W 0 (fun h => let ⟨_, _, ⟨h, _⟩, _⟩ := h trivial; h) (fun _ _ h => h)
    · exact not_W 0 (fun h => (h trivial 0 (Nat.zero_le _)).1) (fun _ _ h => h)

/-- Each duration pattern against bounded existence: `m + 1` stretches long
enough for minimum duration, or of one point each for maximum duration. -/
theorem sepU_dur_bexist {m : Nat} (hd : a.dur = true) (ha : a.Valid) : SepU a (.bexist m) := by
  cases a <;> simp [Pat.dur] at hd
  case mindur n =>
    obtain ⟨h1, h2⟩ := gapsP_sep (n := n) (m := m) (S := tt) (B := ff) (fun _ _ h => h)
    exact ⟨gapsP n m, tt, ff, ff, h1, h2⟩
  case maxdur n =>
    have hn : 0 < n := ha
    refine ⟨alt 0 (m + 1), tt, ff, ff, maxdur_of (fun u _ hp => ⟨1, hn, Or.inl (by ar)⟩), ?_⟩
    have := not_atMost_alt (B := ff) (o := 0) (N := m + 1) (fun _ _ _ h => h) m 0 (by omega)
    rwa [Nat.mul_zero, Nat.add_zero] at this

theorem sepU_mindur {m : Nat} (hm : 0 < m) (ha : a.Valid) (hch : a.chain = false)
    (hna : ¬ patLe .unbounded a (.mindur m)) : SepU a (.mindur m) := by
  by_cases hx : ∃ n, a = .maxdur n
  · obtain ⟨n, rfl⟩ := hx
    have hn : 0 < n := ha
    exact ⟨pt 1, tt, ff, ff, maxdur_of (fun u _ hp => ⟨1, hn, Or.inl (by ar)⟩),
      not_mindur (by ar) rfl (by ar) (fun _ _ h => h)⟩
  · have hU : body .universality ff (blk m) tt ff ff 0 := W_all (fun _ => trivial)
    have hE : body (.bexist 1) ff (blk m) tt ff ff 0 :=
      W_at 1 (Or.inr (W_at m (Or.inr (W_all (fun j => by ar))) (fun i hi => by ar)))
        (fun i hi => by ar)
    have hD : ∀ n, n < m → body (.mindur n) ff (blk m) tt ff ff 0 :=
      fun n hn => mindur_of (fun u hu hp k hk => ⟨by ar, id⟩)
    refine ⟨blk m, tt, ff, ff, ?_, not_mindur (by ar) (by ar) (by ar) (fun _ _ h => h)⟩
    cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
      first | srcU hU | srcU hE | (refine hD _ ?_; omega) | exact absurd ⟨_, rfl⟩ hx |
        exact absurd hch (by decide)

theorem sepU_maxdur {m : Nat} (ha : a.Valid) (hch : a.chain = false)
    (hna : ¬ patLe .unbounded a (.maxdur m)) :
    SepU a (.maxdur m) := by
  by_cases hx : ∃ n, a = .maxdur n
  · obtain ⟨n, rfl⟩ := hx
    have hn : m < n := by simp [patLe] at hna; omega
    exact ⟨blk (m + 1), tt, ff, ff, maxdur_of (fun u hu hp => ⟨m + 1, by omega, Or.inl (by ar)⟩),
      not_maxdur (by ar) (fun k _ _ => by ar) (fun _ _ h => h)⟩
  · have hU : body .universality ff from1 tt ff ff 0 := W_all (fun _ => trivial)
    have hE : body (.bexist 1) ff from1 tt ff ff 0 :=
      W_at 1 (Or.inr (W_all (fun j => by ar))) (fun i hi => by ar)
    have hD : ∀ n, body (.mindur n) ff from1 tt ff ff 0 :=
      fun n => mindur_of (fun u hu hp k hk => ⟨by ar, id⟩)
    refine ⟨from1, tt, ff, ff, ?_, not_maxdur (by ar) (fun k _ _ => by ar) (fun _ _ h => h)⟩
    cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
      first | srcU hU | srcU hE | exact hD _ | exact absurd ⟨_, rfl⟩ hx |
        exact absurd hch (by decide)

/-- Under a boundary at 1, a duration pattern holds where P always holds, and
these targets fail at 0. -/
theorem sepB_dur (hd : a.dur = true) (hb : b = .absence ∨ b = .precedence ∨ b = .response ∨
    (∃ m, b = .bresp m) ∨ ∃ m, b = .binv m) : SepB a b := by
  have hB0 : ¬ pt 1 0 := by ar
  refine ⟨pt 1, tt, ff, ff, ff, hB0, ⟨1, rfl⟩, ?_, ?_⟩
  · cases a <;> (try simp [Pat.dur] at hd) <;> exact W_all (fun _ => Or.inl trivial)
  · rcases hb with rfl | rfl | rfl | ⟨m, rfl⟩ | ⟨m, rfl⟩
    · exact not_W 0 (fun h => h trivial) (fun _ _ h => by ar)
    · exact not_W 0 (fun h => h trivial) (fun _ _ h => h.elim id (by ar))
    · exact not_W 0 (fun h => let ⟨_, ⟨h, _⟩, _⟩ := h trivial; h) (fun _ _ h => by ar)
    · exact not_W 0 (fun h => let ⟨_, _, ⟨h, _⟩, _⟩ := h trivial; h) (fun _ _ h => by ar)
    · exact not_W 0 (fun h => (h trivial 0 (Nat.zero_le _)).1) (fun _ _ h => by ar)

theorem sepB_dur_bexist {m : Nat} (hd : a.dur = true) (ha : a.Valid) : SepB a (.bexist m) := by
  cases a <;> simp [Pat.dur] at hd
  case mindur n =>
    have hp := gapAt_pos (n := n) m
    obtain ⟨h1, h2⟩ := gapsP_sep (n := n) (m := m) (S := tt) (B := pt (gapAt n m))
      (fun x hx h => by ar)
    exact ⟨pt (gapAt n m), gapsP n m, tt, ff, ff, by ar, ⟨gapAt n m, by ar⟩, h1, h2⟩
  case maxdur n =>
    have hn : 0 < n := ha
    refine ⟨pt (2 * m + 3), alt 0 (m + 1), tt, ff, ff, by ar, ⟨2 * m + 3, by ar⟩,
      maxdur_of (fun u _ hp => ⟨1, hn, Or.inl (by ar)⟩), ?_⟩
    have := not_atMost_alt (B := pt (2 * m + 3)) (o := 0) (N := m + 1) (fun _ _ _ h => by ar) m 0
      (by omega)
    rwa [Nat.mul_zero, Nat.add_zero] at this

theorem sepB_mindur {m : Nat} (hm : 0 < m) (ha : a.Valid) (hch : a.chain = false)
    (hna : ¬ patLe .bounded a (.mindur m)) : SepB a (.mindur m) := by
  by_cases hv : ∃ n, a = .binv n
  · obtain ⟨n, rfl⟩ := hv
    exact ⟨pt (n + 3), pt 1, tt, ff, ff, by ar, ⟨n + 3, by ar⟩,
      W_all (fun u hP k hk => ⟨trivial, by ar⟩), not_mindur (by ar) rfl (by ar) (fun _ _ h => by ar)⟩
  by_cases hx : ∃ n, a = .maxdur n
  · obtain ⟨n, rfl⟩ := hx
    have hn : 0 < n := ha
    exact ⟨pt 3, pt 1, tt, ff, ff, by ar, ⟨3, rfl⟩, maxdur_of (fun u _ hp => ⟨1, hn,
        Or.inl (by ar)⟩),
      not_mindur (by ar) rfl (by ar) (fun _ _ h => by ar)⟩
  · have hB0 : ¬ pt (m + 2) 0 := by ar
    have hU : body .universality (pt (m + 2)) (blk m) tt ff ff 0 := W_all (fun _ => trivial)
    have hE : body (.bexist 1) (pt (m + 2)) (blk m) tt ff ff 0 :=
      W_at 1 (Or.inr (W_at m (Or.inr (W_at 1 (by ar) (fun i hi => by ar)))
        (fun i hi => by ar))) (fun i hi => by ar)
    have hD : ∀ n, n < m → body (.mindur n) (pt (m + 2)) (blk m) tt ff ff 0 :=
      fun n hn => mindur_of (fun u hu hp k hk => ⟨by ar, by ar⟩)
    refine ⟨pt (m + 2), blk m, tt, ff, ff, hB0, ⟨m + 2, by ar⟩, ?_,
      not_mindur (by ar) (by ar) (by ar) (fun _ _ h => by ar)⟩
    cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
      first | srcB hB0 hU | srcB hB0 hE | (refine hD _ ?_; omega) | exact absurd ⟨_, rfl⟩ hx |
        exact absurd ⟨_, rfl⟩ hv | exact absurd hch (by decide)

theorem sepB_maxdur {m : Nat} (ha : a.Valid) (hch : a.chain = false)
    (hna : ¬ patLe .bounded a (.maxdur m)) :
    SepB a (.maxdur m) := by
  by_cases hv : ∃ n, a = .binv n
  · obtain ⟨n, rfl⟩ := hv
    exact ⟨pt (m + n + 3), blk (m + 1), tt, ff, ff, by ar, ⟨m + n + 3, by ar⟩,
      W_all (fun u hP k hk => ⟨trivial, by ar⟩),
      not_maxdur (by ar) (fun k _ _ => by ar) (fun _ _ h => by ar)⟩
  by_cases hx : ∃ n, a = .maxdur n
  · obtain ⟨n, rfl⟩ := hx
    have hn : m < n := by simp [patLe] at hna; omega
    exact ⟨pt (m + 3), blk (m + 1), tt, ff, ff, by ar, ⟨m + 3, by ar⟩,
      maxdur_of (fun u hu hp => ⟨m + 1, by omega, Or.inl (by ar)⟩),
      not_maxdur (by ar) (fun k _ _ => by ar) (fun _ _ h => by ar)⟩
  · by_cases hy : ∃ n, a = .mindur n
    · obtain ⟨n, rfl⟩ := hy
      exact ⟨pt (n + m + 3), from1, tt, ff, ff, by ar, ⟨n + m + 3, by ar⟩,
        mindur_of (fun u hu hp k hk => ⟨by ar, by ar⟩),
        not_maxdur (by ar) (fun k _ _ => by ar) (fun _ _ h => by ar)⟩
    · have hB0 : ¬ pt (m + 3) 0 := by ar
      have hU : body .universality (pt (m + 3)) from1 tt ff ff 0 := W_all (fun _ => trivial)
      have hE : body (.bexist 1) (pt (m + 3)) from1 tt ff ff 0 :=
        W_at 1 (Or.inr (W_at (m + 2) (Or.inl (by ar)) (fun i hi => by ar))) (fun i hi => by ar)
      refine ⟨pt (m + 3), from1, tt, ff, ff, hB0, ⟨m + 3, by ar⟩, ?_,
        not_maxdur (by ar) (fun k _ _ => by ar) (fun _ _ h => by ar)⟩
      cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
        first | srcB hB0 hU | srcB hB0 hE | exact absurd ⟨_, rfl⟩ hx | exact absurd ⟨_, rfl⟩ hy |
        exact absurd ⟨_, rfl⟩ hv | exact absurd hch (by decide)


/-! ## No boundary -/

theorem sepU_absence (ha : a.Valid) (hd : a.dur = false) (hch : a.chain = false)
    (hna : ¬ patLe .unbounded a .absence) : SepU a .absence := by
  have hU : body .universality ff tt tt ff ff 0 := W_all (fun _ => trivial)
  have hE : body (.bexist 1) ff tt tt ff ff 0 := W_of_now (Or.inr (W_all (fun _ => trivial)))
  refine ⟨tt, tt, ff, ff, ?_, not_W 0 (fun h => h trivial) (fun _ _ h => h)⟩
  cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
    first | srcU hU | srcU hE | exact absurd hch (by decide) | simp [Pat.dur] at hd

theorem sepU_universality (ha : a.Valid) (hna : ¬ patLe .unbounded a .universality) :
    SepU a .universality := by
  have hA : body .absence ff ff from1 ff ff 0 := W_all (fun _ h => h)
  have hR : body (.brec 1) ff ff from1 ff ff 0 := W_all (fun j => ⟨1, Nat.le_refl _,
      Or.inl (by ar)⟩)
  refine ⟨ff, from1, ff, ff, ?_, not_W 0 (by ar) (fun _ _ h => h)⟩
  cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;> first | srcU hA | srcU hR

theorem sepU_existence (hna : ¬ patLe .unbounded a .existence) : SepU a .existence := by
  have hA : body .absence ff ff ff ff ff 0 := W_all (fun _ h => h)
  refine ⟨ff, ff, ff, ff, ?_, fun ⟨_, ⟨h, _⟩, _⟩ => h⟩
  cases a <;> (try simp [patLe] at hna) <;> first | srcU hA

theorem sepU_precedence (ha : a.Valid) (hd : a.dur = false) (hch : a.chain = false)
    (hna : ¬ patLe .unbounded a .precedence) :
    SepU a .precedence := by
  have hR : body (.brec 1) ff (pt 0) from1 ff ff 0 := W_all (fun j => ⟨1, Nat.le_refl _,
      Or.inl (by ar)⟩)
  have hE : body (.bexist 1) ff (pt 0) from1 ff ff 0 := atMost_pt 0
  refine ⟨pt 0, from1, ff, ff, ?_, not_W 0 (by ar) (fun _ _ h => h.elim (by ar) id)⟩
  cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
      first | srcU hR | srcU hE | exact absurd hch (by decide) | simp [Pat.dur] at hd

theorem sepU_response (ha : a.Valid) (hd : a.dur = false) (hch : a.chain = false)
    (hna : ¬ patLe .unbounded a .response) : SepU a .response := by
  have hE : body .existence ff (pt 1) (pt 0) ff ff 0 := ⟨0, ⟨rfl, id⟩, fun _ _ h => h⟩
  have hP : body .precedence ff (pt 1) (pt 0) ff ff 0 := W_of_now (Or.inl rfl)
  have hB : body (.bexist 1) ff (pt 1) (pt 0) ff ff 0 := atMost_pt 1
  refine ⟨pt 1, pt 0, ff, ff, ?_, not_W 1 (fun h => ?_) (fun _ _ h => h)⟩
  · cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
      first | srcU hE | srcU hP | srcU hB | exact absurd hch (by decide) | simp [Pat.dur] at hd
  · obtain ⟨j, ⟨hs, _⟩, _⟩ := h rfl
    ar

theorem sepU_bresp {m : Nat} (ha : a.Valid) (hd : a.dur = false) (hch : a.chain = false)
    (hna : ¬ patLe .unbounded a (.bresp m)) :
    SepU a (.bresp m) := by
  have hR : body (.brec (m + 1)) ff (pt 1) (gap m) ff ff 0 := W_all (fun j => by
    by_cases hj : j = 0 ∨ m + 2 ≤ j
    · exact ⟨0, Nat.zero_le _, Or.inl (by ar)⟩
    · exact ⟨m + 2 - j, by omega, Or.inl (by ar)⟩)
  have hP : body .precedence ff (pt 1) (gap m) ff ff 0 := W_of_now (Or.inl (Or.inl rfl))
  have hB : body (.bexist 1) ff (pt 1) (gap m) ff ff 0 := atMost_pt 1
  refine ⟨pt 1, (gap m), ff, ff, ?_, not_W 1 (fun h => ?_) (fun _ _ h => h)⟩
  · cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
      first | srcU hR | srcU hP | srcU hB | exact absurd hch (by decide) | simp [Pat.dur] at hd
  · obtain ⟨k, hk, ⟨hs, _⟩, _⟩ := h rfl
    ar

theorem sepU_binv {m : Nat} (hm : 0 < m) (ha : a.Valid) (hd : a.dur = false)
    (hch : a.chain = false) (hna : ¬ patLe .unbounded a (.binv m)) :
    SepU a (.binv m) := by
  have hI : ∀ n, n < m → body (.binv n) ff (pt 0) (skip m) ff ff 0 :=
    fun n hn => W_all (fun u hP j hj => ⟨by ar, id⟩)
  have hR : body (.brec 1) ff (pt 0) (skip m) ff ff 0 := W_all (fun j => by
    by_cases hj : j = m
    · exact ⟨1, Nat.le_refl _, Or.inl (by ar)⟩
    · exact ⟨0, Nat.zero_le _, Or.inl (by ar)⟩)
  have hP : body .precedence ff (pt 0) (skip m) ff ff 0 := W_of_now (Or.inl (by ar))
  have hB : body (.bexist 1) ff (pt 0) (skip m) ff ff 0 := atMost_pt 0
  refine ⟨pt 0, (skip m), ff, ff, ?_, not_W 0 (fun h => ?_) (fun _ _ h => h)⟩
  · cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
      first | srcU hR | srcU hP | srcU hB | (refine hI _ ?_; omega) | exact absurd hch (by decide)
            | simp [Pat.dur] at hd
  · exact absurd (h rfl m (Nat.le_refl _)).1 (by ar)

theorem sepU_bexist {m : Nat} (ha : a.Valid) (hd : a.dur = false) (hch : a.chain = false)
    (hna : ¬ patLe .unbounded a (.bexist m)) :
    SepU a (.bexist m) := by
  have hU : body .universality ff (alt 0 (m + 1)) tt ff ff 0 := W_all (fun _ => trivial)
  have hB : body (.bexist (m + 1)) ff (alt 0 (m + 1)) tt ff ff 0 := by
    have := atMost_alt (B := ff) (o := 0) (N := m + 1) (m + 1) 0 (by omega) (by omega)
    rwa [Nat.mul_zero, Nat.add_zero] at this
  refine ⟨alt 0 (m + 1), tt, ff, ff, ?_, ?_⟩
  · cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
      first | srcU hU | srcU hB | exact absurd hch (by decide) | simp [Pat.dur] at hd
  · have := not_atMost_alt (B := ff) (o := 0) (N := m + 1) (fun _ _ _ h => h) m 0 (by omega)
    rwa [Nat.mul_zero, Nat.add_zero] at this

theorem sepU_brec {m : Nat} (ha : a.Valid) (hna : ¬ patLe .unbounded a (.brec m)) :
    SepU a (.brec m) := by
  have hA : body .absence ff ff (gap m) ff ff 0 := W_all (fun _ h => h)
  have hE : body .existence ff ff (gap m) ff ff 0 := ⟨0, ⟨Or.inl rfl, id⟩, fun _ _ h => h⟩
  have hR : body (.brec (m + 1)) ff ff (gap m) ff ff 0 := W_all (fun j => by
    by_cases hj : j = 0 ∨ m + 2 ≤ j
    · exact ⟨0, Nat.zero_le _, Or.inl (by ar)⟩
    · exact ⟨m + 2 - j, by omega, Or.inl (by ar)⟩)
  refine ⟨ff, (gap m), ff, ff, ?_, not_W 1 (fun ⟨k, hk, h⟩ => h.elim (by ar) id) (fun _ _ h => h)⟩
  cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;> first | srcU hA | srcU hE | srcU hR

theorem sepU_of (h : ∃ N, SepG N a b) : SepU a b :=
  let ⟨_, P, S, T, Z, h⟩ := h
  ⟨P, S, T, Z, h ff (fun _ _ h => h)⟩

theorem sepB_of (h : ∃ N, SepG N a b) : SepB a b :=
  let ⟨N, P, S, T, Z, h⟩ := h
  ⟨pt (N + 1), P, S, T, Z, by ar, ⟨N + 1, by ar⟩, h _ (fun _ _ => by ar)⟩

theorem sepU (ha : a.Valid) (hb : b.Valid) (hna : ¬ patLe .unbounded a b) : SepU a b := by
  have hnb : ¬ patLe .bounded a b := fun h => hna (patLe_bounded_unbounded h)
  cases b with
  | absence =>
    cases hch : a.chain
    · cases hd : a.dur
      · exact sepU_absence ha hd hch hna
      · exact sepU_dur hd (.inl rfl)
    · exact sepU_of ⟨_, sepG_chain_absence hch⟩
  | universality => exact sepU_universality ha hna
  | existence => exact sepU_existence hna
  | precedence =>
    cases hch : a.chain
    · cases hd : a.dur
      · exact sepU_precedence ha hd hch hna
      · exact sepU_dur hd (.inr (.inl rfl))
    · exact sepU_of ⟨_, sepG_chain_precedence hch hnb⟩
  | response =>
    cases hch : a.chain
    · cases hd : a.dur
      · exact sepU_response ha hd hch hna
      · exact sepU_dur hd (.inr (.inr (.inl rfl)))
    · exact sepU_of ⟨_, sepG_chain_response hch hnb⟩
  | bresp m =>
    cases hch : a.chain
    · cases hd : a.dur
      · exact sepU_bresp ha hd hch hna
      · exact sepU_dur hd (.inr (.inr (.inr (.inl ⟨m, rfl⟩))))
    · exact sepU_of ⟨_, sepG_chain_bresp hch⟩
  | binv m =>
    cases hch : a.chain
    · cases hd : a.dur
      · exact sepU_binv hb ha hd hch hna
      · exact sepU_dur hd (.inr (.inr (.inr (.inr ⟨m, rfl⟩))))
    · exact sepU_of ⟨_, sepG_chain_binv hb hch⟩
  | bexist m =>
    cases hch : a.chain
    · cases hd : a.dur
      · exact sepU_bexist ha hd hch hna
      · exact sepU_dur_bexist hd ha
    · exact sepU_of ⟨_, sepG_chain_bexist hch⟩
  | brec m => exact sepU_brec ha hna
  | mindur m =>
    cases hch : a.chain
    · exact sepU_mindur hb ha hch hna
    · exact sepU_of ⟨_, sepG_chain_mindur hb hch⟩
  | maxdur m =>
    cases hch : a.chain
    · exact sepU_maxdur ha hch hna
    · exact sepU_of ⟨_, sepG_chain_maxdur hch⟩
  | pc21 => exact sepU_of (sepG_pc21 ha hnb)
  | pc12 => exact sepU_of ⟨_, sepG_pc12 ha hnb⟩
  | rc12 => exact sepU_of (sepG_rc12 ha hnb)
  | rc21 => exact sepU_of (sepG_rc21 ha hnb (fun c h => hna (by subst h; simp [patLe])))
  | cc => exact sepU_of (sepG_cc ha hnb)

/-! ## Under a boundary -/

theorem sepB_absence (ha : a.Valid) (hd : a.dur = false) (hch : a.chain = false)
    (hna : ¬ patLe .bounded a .absence) : SepB a .absence := by
  by_cases hv : ∃ n, a = .binv n
  · obtain ⟨n, rfl⟩ := hv
    exact ⟨pt (n + 2), pt 0, tt, ff, ff, by ar, ⟨n + 2, by ar⟩,
      W_all (fun u hP k hk => ⟨trivial, by ar⟩), not_W 0 (fun h => h rfl) (fun _ _ h => by ar)⟩
  have hB0 : ¬ pt 1 0 := by ar
  have hU : body .universality (pt 1) tt tt ff ff 0 := W_all (fun _ => trivial)
  have hE : body (.bexist 1) (pt 1) tt tt ff ff 0 := W_of_now (Or.inr (W_all (fun _ => trivial)))
  refine ⟨pt 1, tt, tt, ff, ff, hB0, ⟨1, rfl⟩, ?_,
      not_W 0 (fun h => h trivial) (fun _ _ h => by ar)⟩
  cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
    first | srcB hB0 hU | srcB hB0 hE | exact absurd ⟨_, rfl⟩ hv | exact absurd hch (by decide)
          | simp [Pat.dur] at hd

theorem sepB_universality (ha : a.Valid) (hna : ¬ patLe .bounded a .universality) :
    SepB a .universality := by
  have hB0 : ¬ pt 2 0 := by ar
  have hA : body .absence (pt 2) ff from1 ff ff 0 := W_all (fun _ h => h)
  have hE : body .existence (pt 2) ff from1 ff ff 0 :=
    ⟨1, ⟨by ar, by ar⟩, fun _ _ h => by ar⟩
  have hR : body (.brec 1) (pt 2) ff from1 ff ff 0 :=
    W_all (fun j => ⟨1, Nat.le_refl _, Or.inl (by ar)⟩)
  refine ⟨pt 2, ff, from1, ff, ff, hB0, ⟨2, rfl⟩, ?_, not_W 0 (by ar) (fun _ _ h => by ar)⟩
  cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
    first | exact hE | srcB hB0 hA | srcB hB0 hR

theorem sepB_existence (ha : a.Valid) (hna : ¬ patLe .bounded a .existence) :
    SepB a .existence := by
  have hB0 : ¬ pt 1 0 := by ar
  have hA : body .absence (pt 1) ff ff ff ff 0 := W_all (fun _ h => h)
  have hR : body (.brec 1) (pt 1) ff ff ff ff 0 :=
    W_at 1 rfl (fun i hi => ⟨1, Nat.le_refl _, Or.inr (by ar)⟩)
  refine ⟨pt 1, ff, ff, ff, ff, hB0, ⟨1, rfl⟩, ?_, fun ⟨_, ⟨h, _⟩, _⟩ => h⟩
  cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
    first | srcB hB0 hA | srcB hB0 hR

theorem sepB_precedence (ha : a.Valid) (hd : a.dur = false) (hch : a.chain = false)
    (hna : ¬ patLe .bounded a .precedence) :
    SepB a .precedence := by
  have hB0 : ¬ pt 2 0 := by ar
  have hR : body (.brec 1) (pt 2) (pt 0) from1 ff ff 0 :=
    W_all (fun j => ⟨1, Nat.le_refl _, Or.inl (by ar)⟩)
  have hB : body (.bexist 1) (pt 2) (pt 0) from1 ff ff 0 := atMost_pt 0
  have hS : body (.bresp 1) (pt 2) (pt 0) from1 ff ff 0 :=
    W_all (fun u hP => ⟨1, Nat.le_refl _, ⟨by ar, by ar⟩, fun _ _ => by ar⟩)
  have hE : body .existence (pt 2) (pt 0) from1 ff ff 0 :=
    ⟨1, ⟨by ar, by ar⟩, fun _ _ h => by ar⟩
  refine ⟨pt 2, pt 0, from1, ff, ff, hB0, ⟨2, rfl⟩, ?_, not_W 0 (by ar) (fun _ _ h => by ar)⟩
  cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
    first | exact hE | srcB hB0 hR | srcB hB0 hB | srcB hB0 hS | exact absurd hch (by decide)
          | simp [Pat.dur] at hd

theorem sepB_response (ha : a.Valid) (hd : a.dur = false) (hch : a.chain = false)
    (hna : ¬ patLe .bounded a .response) :
    SepB a .response := by
  have hB0 : ¬ pt 2 0 := by ar
  have hE : body .existence (pt 2) (pt 1) (pt 0) ff ff 0 := ⟨0, ⟨rfl, by ar⟩, fun _ _ h => by ar⟩
  have hP : body .precedence (pt 2) (pt 1) (pt 0) ff ff 0 := W_of_now (Or.inl rfl)
  have hB : body (.bexist 1) (pt 2) (pt 1) (pt 0) ff ff 0 := atMost_pt 1
  have hR : body (.brec 1) (pt 2) (pt 1) (pt 0) ff ff 0 := W_at 2 rfl (fun i hi => by
    by_cases h : i = 0
    · exact ⟨0, Nat.zero_le _, Or.inl (by ar)⟩
    · exact ⟨1, Nat.le_refl _, Or.inr (by ar)⟩)
  refine ⟨pt 2, pt 1, pt 0, ff, ff, hB0, ⟨2, rfl⟩, ?_, not_W 1 (fun h => ?_) (fun _ _ h => by ar)⟩
  · cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
      first | exact hE | srcB hB0 hP | srcB hB0 hB | srcB hB0 hR | exact absurd hch (by decide)
            | simp [Pat.dur] at hd
  · obtain ⟨j, ⟨hs, _⟩, _⟩ := h rfl
    ar

theorem sepB_bresp {m : Nat} (ha : a.Valid) (hd : a.dur = false) (hch : a.chain = false)
    (hna : ¬ patLe .bounded a (.bresp m)) :
    SepB a (.bresp m) := by
  by_cases hc : ∃ c, a = .brec c
  · obtain ⟨c, rfl⟩ := hc
    have hB0 : ¬ pt 1 0 := by ar
    have hR : body (.brec 1) (pt 1) (pt 0) ff ff ff 0 :=
      W_at 1 rfl (fun i hi => ⟨1, Nat.le_refl _, Or.inr (by ar)⟩)
    refine ⟨pt 1, pt 0, ff, ff, ff, hB0, ⟨1, rfl⟩, ?_, not_W 0 (fun h => ?_) (fun _ _ h => by ar)⟩
    · simp [Pat.Valid] at ha
      srcB hB0 hR
    · obtain ⟨_, _, ⟨hs, _⟩, _⟩ := h rfl
      exact hs
  · have hB0 : ¬ pt (m + 3) 0 := by ar
    have hE : body .existence (pt (m + 3)) (pt 1) (two m) ff ff 0 :=
      ⟨0, ⟨Or.inl rfl, by ar⟩, fun _ _ h => by ar⟩
    have hP : body .precedence (pt (m + 3)) (pt 1) (two m) ff ff 0 := W_of_now (Or.inl (Or.inl rfl))
    have hB : body (.bexist 1) (pt (m + 3)) (pt 1) (two m) ff ff 0 := atMost_pt 1
    have hS : body (.bresp (m + 1)) (pt (m + 3)) (pt 1) (two m) ff ff 0 :=
      W_all (fun u hP => ⟨m + 1, Nat.le_refl _, ⟨by ar, by ar⟩, fun _ _ => by ar⟩)
    refine ⟨pt (m + 3), pt 1, two m, ff, ff, hB0, ⟨m + 3, by ar⟩, ?_,
      not_W 1 (fun h => ?_) (fun _ _ h => by ar)⟩
    · cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
        first | exact hE | srcB hB0 hP | srcB hB0 hB | srcB hB0 hS | exact absurd ⟨_, rfl⟩ hc
              | exact absurd hch (by decide) | simp [Pat.dur] at hd
    · obtain ⟨k, hk, ⟨hs, _⟩, _⟩ := h rfl
      ar

/-- Under a boundary universality does not imply bounded invariance: the
boundary one point after P cuts the invariance short. -/
theorem sepB_universality_binv {m : Nat} (hm : 0 < m) : SepB .universality (.binv m) :=
  ⟨pt 1, pt 0, tt, ff, ff, by ar, ⟨1, rfl⟩, W_all (fun _ => trivial),
    not_W 0 (fun h => (h rfl 1 hm).2 rfl) (fun _ _ h => by ar)⟩

theorem sepB_binv {m : Nat} (hm : 0 < m) (ha : a.Valid) (hd : a.dur = false)
    (hch : a.chain = false) (hna : ¬ patLe .bounded a (.binv m)) :
    SepB a (.binv m) := by
  by_cases hu : a = .universality
  · subst hu; exact sepB_universality_binv hm
  have hB0 : ¬ pt (m + 1) 0 := by ar
  have hI : ∀ n, n < m → body (.binv n) (pt (m + 1)) (pt 0) (skip m) ff ff 0 :=
    fun n hn => W_all (fun u hP j hj => ⟨by ar, by ar⟩)
  have hR : body (.brec 1) (pt (m + 1)) (pt 0) (skip m) ff ff 0 := W_all (fun j => by
    by_cases hj : j = m
    · exact ⟨1, Nat.le_refl _, Or.inl (by ar)⟩
    · exact ⟨0, Nat.zero_le _, Or.inl (by ar)⟩)
  have hE : body .existence (pt (m + 1)) (pt 0) (skip m) ff ff 0 :=
    ⟨0, ⟨by ar, by ar⟩, fun _ _ h => by ar⟩
  have hP : body .precedence (pt (m + 1)) (pt 0) (skip m) ff ff 0 := W_of_now (Or.inl (by ar))
  have hS : body (.bresp 1) (pt (m + 1)) (pt 0) (skip m) ff ff 0 :=
    W_all (fun u hP => ⟨0, Nat.zero_le _, ⟨by ar, by ar⟩, fun _ _ => by ar⟩)
  have hB : body (.bexist 1) (pt (m + 1)) (pt 0) (skip m) ff ff 0 := atMost_pt 0
  refine ⟨pt (m + 1), pt 0, skip m, ff, ff, hB0, ⟨m + 1, by ar⟩, ?_,
    not_W 0 (fun h => ?_) (fun _ _ h => by ar)⟩
  · cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
      first | exact hE | srcB hB0 hR | srcB hB0 hP | srcB hB0 hB | srcB hB0 hS
            | (refine hI _ ?_; omega) | exact absurd rfl hu | exact absurd hch (by decide)
            | simp [Pat.dur] at hd
  · exact absurd (h rfl m (Nat.le_refl _)).1 (by ar)

theorem sepB_bexist {m : Nat} (ha : a.Valid) (hd : a.dur = false) (hch : a.chain = false)
    (hna : ¬ patLe .bounded a (.bexist m)) :
    SepB a (.bexist m) := by
  by_cases hv : ∃ n, a = .binv n
  · obtain ⟨n, rfl⟩ := hv
    refine ⟨pt (2 * m + n + 3), alt 0 (m + 1), tt, ff, ff, by ar, ⟨2 * m + n + 3, by ar⟩,
      W_all (fun u hP k hk => ⟨trivial, by ar⟩), ?_⟩
    have := not_atMost_alt (B := pt (2 * m + n + 3)) (o := 0) (N := m + 1)
      (fun _ _ _ h => by ar) m 0 (by omega)
    rwa [Nat.mul_zero, Nat.add_zero] at this
  have hB0 : ¬ pt (2 * m + 3) 0 := by ar
  have hU : body .universality (pt (2 * m + 3)) (alt 0 (m + 1)) tt ff ff 0 :=
    W_all (fun _ => trivial)
  have hE : body .existence (pt (2 * m + 3)) (alt 0 (m + 1)) tt ff ff 0 :=
    ⟨0, ⟨trivial, by ar⟩, fun _ _ h => by ar⟩
  have hB : body (.bexist (m + 1)) (pt (2 * m + 3)) (alt 0 (m + 1)) tt ff ff 0 := by
    have := atMost_alt (B := pt (2 * m + 3)) (o := 0) (N := m + 1) (m + 1) 0 (by omega) (by omega)
    rwa [Nat.mul_zero, Nat.add_zero] at this
  refine ⟨pt (2 * m + 3), alt 0 (m + 1), tt, ff, ff, hB0, ⟨2 * m + 3, by ar⟩, ?_, ?_⟩
  · cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
      first | exact hE | srcB hB0 hU | srcB hB0 hB | exact absurd ⟨_, rfl⟩ hv
            | exact absurd hch (by decide) | simp [Pat.dur] at hd
  · have := not_atMost_alt (B := pt (2 * m + 3)) (o := 0) (N := m + 1) (fun _ _ _ h => by ar) m 0
      (by omega)
    rwa [Nat.mul_zero, Nat.add_zero] at this

theorem sepB_brec {m : Nat} (ha : a.Valid) (hna : ¬ patLe .bounded a (.brec m)) :
    SepB a (.brec m) := by
  have hB0 : ¬ pt (m + 3) 0 := by ar
  have hA : body .absence (pt (m + 3)) ff (gap m) ff ff 0 := W_all (fun _ h => h)
  have hE : body .existence (pt (m + 3)) ff (gap m) ff ff 0 :=
    ⟨0, ⟨Or.inl rfl, by ar⟩, fun _ _ h => by ar⟩
  have hR : body (.brec (m + 1)) (pt (m + 3)) ff (gap m) ff ff 0 := W_all (fun j => by
    by_cases hj : j = 0 ∨ m + 2 ≤ j
    · exact ⟨0, Nat.zero_le _, Or.inl (by ar)⟩
    · exact ⟨m + 2 - j, by omega, Or.inl (by ar)⟩)
  refine ⟨pt (m + 3), ff, gap m, ff, ff, hB0, ⟨m + 3, by ar⟩, ?_,
    not_W 1 (fun ⟨k, hk, h⟩ => h.elim (by ar) (by ar)) (fun _ _ h => by ar)⟩
  cases a <;> (try simp [patLe] at hna) <;> (try simp [Pat.Valid] at ha) <;>
    first | exact hE | srcB hB0 hA | srcB hB0 hR

theorem sepB (ha : a.Valid) (hb : b.Valid) (hna : ¬ patLe .bounded a b) : SepB a b := by
  cases b with
  | absence =>
    cases hch : a.chain
    · cases hd : a.dur
      · exact sepB_absence ha hd hch hna
      · exact sepB_dur hd (.inl rfl)
    · exact sepB_of ⟨_, sepG_chain_absence hch⟩
  | universality => exact sepB_universality ha hna
  | existence => exact sepB_existence ha hna
  | precedence =>
    cases hch : a.chain
    · cases hd : a.dur
      · exact sepB_precedence ha hd hch hna
      · exact sepB_dur hd (.inr (.inl rfl))
    · exact sepB_of ⟨_, sepG_chain_precedence hch hna⟩
  | response =>
    cases hch : a.chain
    · cases hd : a.dur
      · exact sepB_response ha hd hch hna
      · exact sepB_dur hd (.inr (.inr (.inl rfl)))
    · exact sepB_of ⟨_, sepG_chain_response hch hna⟩
  | bresp m =>
    cases hch : a.chain
    · cases hd : a.dur
      · exact sepB_bresp ha hd hch hna
      · exact sepB_dur hd (.inr (.inr (.inr (.inl ⟨m, rfl⟩))))
    · exact sepB_of ⟨_, sepG_chain_bresp hch⟩
  | binv m =>
    cases hch : a.chain
    · cases hd : a.dur
      · exact sepB_binv hb ha hd hch hna
      · exact sepB_dur hd (.inr (.inr (.inr (.inr ⟨m, rfl⟩))))
    · exact sepB_of ⟨_, sepG_chain_binv hb hch⟩
  | bexist m =>
    cases hch : a.chain
    · cases hd : a.dur
      · exact sepB_bexist ha hd hch hna
      · exact sepB_dur_bexist hd ha
    · exact sepB_of ⟨_, sepG_chain_bexist hch⟩
  | brec m => exact sepB_brec ha hna
  | mindur m =>
    cases hch : a.chain
    · exact sepB_mindur hb ha hch hna
    · exact sepB_of ⟨_, sepG_chain_mindur hb hch⟩
  | maxdur m =>
    cases hch : a.chain
    · exact sepB_maxdur ha hch hna
    · exact sepB_of ⟨_, sepG_chain_maxdur hch⟩
  | pc21 => exact sepB_of (sepG_pc21 ha hna)
  | pc12 => exact sepB_of ⟨_, sepG_pc12 ha hna⟩
  | rc12 => exact sepB_of (sepG_rc12 ha hna)
  | rc21 =>
    by_cases hr : ∃ c, a = .brec c
    · obtain ⟨c, rfl⟩ := hr
      exact sepG_brec_rc21 ha
    · exact sepB_of (sepG_rc21 ha hna (fun c h => hr ⟨c, h⟩))
  | cc => exact sepB_of (sepG_cc ha hna)

/-- Under before, R at the first point empties the scope: universality holds
and existence fails. -/
theorem sepF_universality_existence : SepF .universality .existence :=
  ⟨pt 0, ff, tt, ff, ff, ⟨0, rfl⟩, W_all (fun _ => trivial), fun ⟨j, ⟨_, hb⟩, hi⟩ => by
    cases j with
    | zero => exact hb rfl
    | succ j => exact hi 0 (by omega) rfl⟩

/-! ## Whole requirements -/

theorem not_implies_U {k : Scope} (hk : k = .globally ∨ k = .after) (h : SepU a b) :
    ¬ Implies k a k b := by
  obtain ⟨P, S, T, Z, ha, hb⟩ := h
  intro hi
  rcases hk with rfl | rfl
  · exact hb (hi P S T Z ff ff 0 ha)
  · exact hb (lower_after_pt0.mp (hi P S T Z (pt 0) ff 0 (lower_after_pt0.mpr ha)))

theorem not_implies_F (h : SepF a b) : ¬ Implies .before a .before b := by
  obtain ⟨B, P, S, T, Z, hf, ha, hb⟩ := h
  exact fun hi => hb (hi P S T Z ff B 0 (fun _ => ha) hf)

theorem not_implies_B {k : Scope} (hk : k = .before ∨ k = .between ∨ k = .afterUntil)
    (h : SepB a b) : ¬ Implies k a k b := by
  obtain ⟨B, P, S, T, Z, h0, hf, ha, hb⟩ := h
  intro hi
  rcases hk with rfl | rfl | rfl
  · exact not_implies_F ⟨B, P, S, T, Z, hf, ha, hb⟩ hi
  · exact hb (lower_between_pt0.mp (hi P S T Z (pt 0) B 0 (lower_between_pt0.mpr (fun _ _ => ha)))
      h0 hf)
  · exact hb (lower_afterUntil_pt0.mp
      (hi P S T Z (pt 0) B 0 (lower_afterUntil_pt0.mpr (fun _ => ha)))
      h0)

/-- Under every scope, for patterns the C++ accepts, one pattern implies
another over every P, S, T, Z, Q and R exactly when the class's order says so. -/
theorem pattern_exact (k : Scope) {a b : Pat} (ha : a.Valid) (hb : b.Valid) :
    Implies k a k b ↔ patLe k.cls a b := by
  refine ⟨fun h => ?_, pattern_sound k⟩
  apply Classical.byContradiction
  intro hn
  cases k with
  | globally => exact not_implies_U (.inl rfl) (sepU ha hb hn) h
  | after => exact not_implies_U (.inr rfl) (sepU ha hb hn) h
  | between => exact not_implies_B (.inr (.inl rfl)) (sepB ha hb hn) h
  | afterUntil => exact not_implies_B (.inr (.inr rfl)) (sepB ha hb hn) h
  | before =>
    by_cases hbd : patLe .bounded a b
    · have : a = .universality ∧ b = .existence := by
        cases a <;> cases b <;> simp_all [patLe, Scope.cls] <;> omega
      obtain ⟨rfl, rfl⟩ := this
      exact not_implies_F sepF_universality_existence h
    · exact not_implies_B (.inl rfl) (sepB ha hb hbd) h

end Psp
