import Fretish.TimingLift
import Fretish.CondOrder

/-!
# The neither polarities are exact

`Fretish.Chain` proves the positive and negative polarities of the response
and the condition. This file proves the cells the paper calls neither: there
no direction holds in general.

* The response under `after n`, under every scope and condition type and for
  every `n`, at a condition other than the literal `true`. The body asks for
  `!r` over `[0, n]` and `r` at `n + 1`, so a weaker response can break the
  first half and a stronger one the second (`after_response_neither`).
* The condition under `upon`, at every scope and timing kind where
  `conditionTypeStep .trigger` rejects the step, at every tick count
  (`upon_condition_neither`). A stronger condition can have a rising edge
  where the weaker has none, and the never-true condition never fires.

The second argument also shows that no condition, of either type and at any
scope or timing, is monotone (`condition_not_mono`), so the antitone
`whenever` condition is exactly antitone.

No count is degenerate: every refutation holds at every tick count,
`within 0`, `for 0` and `after 0` included.

Every refutation goes through `reduce`: at a chosen mode, each scope asks for
the condition over the boundary-free body at one position `j`.
-/

namespace Fretish

variable {ct : CondType} {c x : Pred} {j : Nat}

/-! ## Each scope at one position -/

/-- The boundary-free body that a scope with `isOnly k = o` reads. -/
def bodyAt : Bool → Timing → Pred → Pred
  | true, T, r => onlyBody T ff r
  | false, T, r => body T ff r

/-- At a chosen mode, each scope asks for the condition over its body at one
position, 1 for after and 0 for the others. -/
theorem reduce (k : ScopeKind) : ∃ M j, (isOnly k = true → j = 0) ∧
    ∀ ct c T r, lower k ct false T M c r 0 ↔ inner none ct false c (bodyAt (isOnly k) T r) j := by
  cases k
  · exact ⟨ff, 0, fun _ => rfl, fun _ _ _ _ => lower_ff .global⟩
  · exact ⟨tt, 0, fun _ => rfl, fun _ _ _ _ => lower_tt .inMode⟩
  · exact ⟨ff, 0, fun _ => rfl, fun _ _ _ _ => lower_ff .notInMode⟩
  · exact ⟨ff, 0, fun _ => rfl, fun _ _ _ _ => lower_ff .beforeMode⟩
  · refine ⟨upto 0, 1, fun h => absurd h (by decide), fun ct c T r => ?_⟩
    rw [lower_after]
    exact ⟨fun h => firstEntry_now eom_upto0 h,
      fun h => Or.inl ⟨0, ⟨eom_upto0, h⟩, fun _ hi => absurd hi (Nat.not_lt_zero _)⟩⟩
  · exact ⟨ff, 0, fun _ => rfl, fun _ _ _ _ => lower_ff .onlyIn⟩
  · exact ⟨tt, 0, fun _ => rfl, fun _ _ _ _ => lower_tt .onlyBefore⟩
  · exact ⟨ff, 0, fun _ => rfl, fun _ _ _ _ => lower_ff .onlyAfter⟩

/-! ## The condition on chosen traces -/

/-- A condition that never holds leaves nothing to check. -/
theorem inner_ff_cond : inner none ct false ff x j := by
  cases ct
  · exact fun _ h => h.elim
  · exact ⟨fun _ ⟨_, h⟩ => h.elim, fun h => h.elim⟩

/-- A condition that holds at one position from `j` on asks for the body there. -/
theorem inner_pt_iff (i : Nat) : inner none ct false (pt (j + i)) x j ↔ x (j + i) := by
  cases ct
  · exact ⟨fun h => h i rfl, fun hx l (hl : j + l = j + i) => by rw [hl]; exact hx⟩
  · cases i with
    | zero => exact ⟨fun h => h.2 rfl,
        fun hx => ⟨fun _ ⟨_, (h : _ = j + 0)⟩ => absurd h (by omega), fun _ => hx⟩⟩
    | succ i =>
      refine ⟨fun h => h.1 i ⟨fun (h' : j + i = j + (i + 1)) => by omega, rfl⟩,
        fun hx => ⟨fun l ⟨_, (hl : j + l + 1 = j + (i + 1))⟩ => ?_,
          fun (h : j = j + (i + 1)) => absurd h (by omega)⟩⟩
      show x (j + l + 1)
      rw [hl]
      exact hx

/-! ## The response under after n -/

/-- Under scope `k`, a weaker response gives a weaker requirement, at every
mode and condition. -/
def RespMono (k : ScopeKind) (ct : CondType) (T : Timing) : Prop :=
  ∀ m c r r', Entails r r' → Entails (lower k ct false T m c r) (lower k ct false T m c r')

/-- Under scope `k`, a weaker response gives a stronger requirement, at every
mode and condition. -/
def RespAnti (k : ScopeKind) (ct : CondType) (T : Timing) : Prop :=
  ∀ m c r r', Entails r' r → Entails (lower k ct false T m c r) (lower k ct false T m c r')

/-- `after n` read from `j` fails at a response true at `j + n + 1` alone. -/
theorem only_after_pt {n : Nat} : ¬ onlyBody (.afterTicks n) ff (pt (j + (n + 1))) j := by
  rintro ((⟨k, hk, h⟩ | ⟨_, _, h⟩) | (h | h))
  · exact absurd (h : j + k = j + (n + 1)) (by omega)
  · exact h
  · exact h (n + 1) (Nat.le_refl _) rfl
  · rcases h (n + 1) with h | ⟨_, _, h⟩
    · exact h rfl
    · exact h

/-- At every position, `after n` loses a weaker response and gains a stronger
one. -/
theorem after_wit (o : Bool) (n j : Nat) :
    (∃ r r', Entails r r' ∧ bodyAt o (.afterTicks n) r j ∧ ¬ bodyAt o (.afterTicks n) r' j) ∧
    (∃ r r', Entails r' r ∧ bodyAt o (.afterTicks n) r j ∧
      ¬ bodyAt o (.afterTicks n) r' j) := by
  cases o
  · refine ⟨⟨pt (j + (n + 1)), tt, fun _ _ => trivial, ?_, ?_⟩,
      ⟨pt (j + (n + 1)), ff, fun _ h => h.elim, ?_, ?_⟩⟩
    · exact (body_ff (.afterTicks n) _ j).mpr ⟨fun k _ (h : j + k = j + (n + 1)) => by omega, rfl⟩
    · exact fun h => ((body_ff (.afterTicks n) tt j).mp h).1 0 (Nat.zero_le _) trivial
    · exact (body_ff (.afterTicks n) _ j).mpr ⟨fun k _ (h : j + k = j + (n + 1)) => by omega, rfl⟩
    · exact fun h => ((body_ff (.afterTicks n) ff j).mp h).2
  · refine ⟨⟨ff, pt (j + (n + 1)), fun _ h => h.elim, ?_, only_after_pt⟩,
      ⟨tt, pt (j + (n + 1)), fun _ _ => trivial, ?_, only_after_pt⟩⟩
    · exact Or.inr (Or.inl (fun _ _ h => h))
    · exact Or.inl (Or.inl ⟨0, Nat.zero_le _, trivial⟩)

/-- The response under `after n` is not monotone, under any scope or condition
type, for any `n`. -/
theorem after_response_not_mono (k : ScopeKind) (ct : CondType) (n : Nat) :
    ¬ RespMono k ct (.afterTicks n) := by
  intro hm
  obtain ⟨M, j, -, hred⟩ := reduce k
  obtain ⟨r, r', hrr, h1, h2⟩ := (after_wit (isOnly k) n j).1
  have := hm M (pt (j + 0)) r r' hrr 0 ((hred _ _ _ _).mpr ((inner_pt_iff 0).mpr h1))
  exact h2 ((inner_pt_iff 0).mp ((hred _ _ _ _).mp this))

/-- The response under `after n` is not antitone, under any scope or condition
type, for any `n`. -/
theorem after_response_not_anti (k : ScopeKind) (ct : CondType) (n : Nat) :
    ¬ RespAnti k ct (.afterTicks n) := by
  intro ha
  obtain ⟨M, j, -, hred⟩ := reduce k
  obtain ⟨r, r', hrr, h1, h2⟩ := (after_wit (isOnly k) n j).2
  have := ha M (pt (j + 0)) r r' hrr 0 ((hred _ _ _ _).mpr ((inner_pt_iff 0).mpr h1))
  exact h2 ((inner_pt_iff 0).mp ((hred _ _ _ _).mp this))

/-- The response under `after n` has no polarity, under any scope or condition
type, for any `n`, at a condition other than the literal `true`. -/
theorem after_response_neither (k : ScopeKind) (ct : CondType) (n : Nat) :
    ¬ RespMono k ct (.afterTicks n) ∧ ¬ RespAnti k ct (.afterTicks n) :=
  ⟨after_response_not_mono k ct n, after_response_not_anti k ct n⟩

/-! ## The condition -/

/-- Under scope `k` and timing kind `K`, a weaker condition gives a weaker
requirement, at every stop, mode and response. -/
def CondMono (k : ScopeKind) (ct : CondType) (K : Kind) : Prop :=
  ∀ s m c c' r, Entails c c' →
    Entails (lower k ct false (K.at s) m c r) (lower k ct false (K.at s) m c' r)

/-- Under scope `k` and timing kind `K`, a weaker condition gives a stronger
requirement, at every stop, mode and response. -/
def CondAnti (k : ScopeKind) (ct : CondType) (K : Kind) : Prop :=
  ∀ s m c c' r, Entails c' c →
    Entails (lower k ct false (K.at s) m c r) (lower k ct false (K.at s) m c' r)

/-- Every body fails somewhere. -/
theorem body_fails (o : Bool) (K : Kind) (j : Nat) : ∃ s r, ¬ bodyAt o (K.at s) r j := by
  cases o
  · obtain ⟨s, h, -⟩ := wBot K
    exact ⟨s, ff, fun h' => h j ((body_ff _ _ _).mp h')⟩
  · obtain ⟨s, r, -, h⟩ := wTop j K
    exact ⟨s, r, h⟩

/-- No condition is monotone, of either type, under any scope or timing: the
condition that never holds makes every requirement true. -/
theorem condition_not_mono (k : ScopeKind) (ct : CondType) (K : Kind) : ¬ CondMono k ct K := by
  intro hm
  obtain ⟨M, j, -, hred⟩ := reduce k
  obtain ⟨s, r, h⟩ := body_fails (isOnly k) K (j + 1)
  have := hm s M ff (pt (j + 1)) r (fun _ h => h.elim) 0 ((hred _ _ _ _).mpr inner_ff_cond)
  exact h ((inner_pt_iff 1).mp ((hred _ _ _ _).mp this))

/-- Outside the cells where it coincides with `whenever`, the body holds at `j`
and fails at `j + 1`. -/
theorem upon_wit {k : ScopeKind} {K : Kind} (h : conditionTypeStep .trigger k K = false)
    (j : Nat) (hj : isOnly k = true → j = 0) :
    ∃ s r, bodyAt (isOnly k) (K.at s) r j ∧ ¬ bodyAt (isOnly k) (K.at s) r (j + 1) := by
  simp only [conditionTypeStep] at h
  cases ho : isOnly k <;> simp only [ho] at h hj ⊢
  · have hK : K ≠ .basic .alw := fun e => by subst e; simp [Kind.isAlw] at h
    obtain ⟨s, r, h1, h2⟩ := wD j K hK
    exact ⟨s, r, (body_ff _ _ _).mpr h1, fun h' => h2 ((body_ff _ _ _).mp h')⟩
  · have hK : K ≠ .basic .ev := fun e => by subst e; simp [Kind.isEv] at h
    rw [hj trivial]
    exact wDN K hK

/-- The condition under `upon` is not antitone at any scope and timing where
`conditionTypeStep .trigger` rejects the step, at every tick count. -/
theorem upon_condition_not_anti {k : ScopeKind} {K : Kind}
    (h : conditionTypeStep .trigger k K = false) : ¬ CondAnti k .trigger K := by
  intro ha
  obtain ⟨M, j, hj, hred⟩ := reduce k
  obtain ⟨s, r, h1, h2⟩ := upon_wit h j hj
  have := ha s M tt (pt (j + 1)) r (fun _ _ => trivial) 0
    ((hred _ _ _ _).mpr ((inner_tt_trig none).mpr h1))
  exact h2 ((inner_pt_iff 1).mp ((hred _ _ _ _).mp this))

/-- The condition under `upon` has no polarity at any scope and timing where
`conditionTypeStep .trigger` rejects the step (every timing but `always` under
a plain scope, every timing but `eventually` under an only scope), at every
tick count, at a condition other than the literal `true`. -/
theorem upon_condition_neither {k : ScopeKind} {K : Kind}
    (h : conditionTypeStep .trigger k K = false) :
    ¬ CondMono k .trigger K ∧ ¬ CondAnti k .trigger K :=
  ⟨condition_not_mono k .trigger K, upon_condition_not_anti h⟩

/-- The condition under `whenever` is not monotone at any scope or timing, so
its negative polarity is exact. -/
theorem whenever_condition_not_mono (k : ScopeKind) (K : Kind) : ¬ CondMono k .continual K :=
  condition_not_mono k .continual K

end Fretish
