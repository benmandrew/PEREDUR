import Fretish.TimingLift

/-!
# The stop polarities are exact between whole requirements

`until_stop_exact` and `before_stop_exact` (`Fretish.Exact`) compare bodies.
This file lifts them to whole requirements under the global and after scopes,
for a condition other than the literal `true`.

A stop is a state formula: a predicate `s` on states, read along a trace `σ`
as `fun t => s (σ t)`. The polarity compares two stops as state formulae, so
its exactness quantifies over every trace as well as over the other fields.
The mode, condition and response are arbitrary predicates on positions, as in
`TimingReq`.
-/

namespace Fretish

variable {St : Type} {ct : CondType}

/-- The stop `s` read along the trace `σ`. -/
abbrev along (σ : Nat → St) (s : St → Prop) : Pred := fun t => s (σ t)

/-- Under scope `k`, the requirement with timing `K s` implies the one with
`K s'` on every trace, at every mode, condition and response. -/
def StopReq (k : ScopeKind) (ct : CondType) (K : Pred → Timing) (s s' : St → Prop) : Prop :=
  ∀ (σ : Nat → St) m c r,
    Entails (lower k ct false (K (along σ s)) m c r) (lower k ct false (K (along σ s')) m c r)

/-- Global and after reduce, at some mode and condition, to the body at one
position `j`. -/
theorem stop_reduce {k : ScopeKind} (hk : k = .global ∨ k = .afterMode) :
    ∃ m c j, ∀ T r, lower k ct false T m c r 0 ↔ body T ff r j := by
  rcases hk with rfl | rfl
  · exact ⟨ff, pt 0, 0, fun _ _ => req_P_ff rfl⟩
  · exact ⟨upto 0, pt 1, 1, fun _ _ => req_after⟩

theorem until_stop_exact_req {k : ScopeKind} (hk : k = .global ∨ k = .afterMode)
    (s s' : St → Prop) : StopReq k ct .untilStop s s' ↔ ∀ x, s x → s' x := by
  constructor
  · intro h x hs
    obtain ⟨m, c, j, hred⟩ := stop_reduce (ct := ct) hk
    -- On the constant trace at `x`, a response that never holds leaves the
    -- stop as the only way to meet `until`.
    have h1 : body (.untilStop (along (fun _ => x) s)) ff ff j :=
      Or.inl (Or.inl ⟨0, hs, fun _ hi => absurd hi (Nat.not_lt_zero _)⟩)
    have h2 := (hred _ _).mp (h (fun _ => x) m c ff 0 ((hred _ _).mpr h1))
    rcases h2 with (⟨i, hi, _⟩ | hg) | hr
    · exact hi
    · exact (hg 0).elim
    · rcases hr 0 with h0 | ⟨_, hi, _⟩
      · exact h0.elim
      · exact absurd hi (Nat.not_lt_zero _)
  · intro h σ m c r
    exact lower_unbounded k hk (fun p => until_stop_mono (fun t => h (σ t)))

theorem before_stop_exact_req {k : ScopeKind} (hk : k = .global ∨ k = .afterMode)
    (s s' : St → Prop) : StopReq k ct .beforeStop s s' ↔ ∀ x, s' x → s x := by
  constructor
  · intro h x hs'
    obtain ⟨m, c, j, hred⟩ := stop_reduce (ct := ct) hk
    apply Classical.byContradiction
    intro hns
    -- On the constant trace at `x`, a response at `j` alone meets `before s`,
    -- since `s` fails at `j`, and fails `before s'`, since `s'` holds there.
    have h1 : body (.beforeStop (along (fun _ => x) s)) ff (pt j) j := by
      intro i
      rcases Nat.eq_zero_or_pos i with h0 | hpos
      · subst h0; exact Or.inl hns
      · exact Or.inr ⟨0, hpos, Or.inl (by simp)⟩
    have h2 := (hred _ _).mp (h (fun _ => x) m c (pt j) 0 ((hred _ _).mpr h1))
    rcases h2 0 with h0 | ⟨_, hi, _⟩
    · exact h0 hs'
    · exact absurd hi (Nat.not_lt_zero _)
  · intro h σ m c r
    exact lower_unbounded k hk (fun p => before_stop_anti (fun t => h (σ t)))

end Fretish
