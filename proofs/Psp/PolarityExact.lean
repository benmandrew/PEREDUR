import Psp.Polarity

/-!
# The neither polarities are exact

`Psp.Polarity` proves every answer of `fieldPolarity` sound, but its answer
`Pol.none` claims nothing. `polarity_none_exact` proves that each such answer
is never too cautious: for every pattern the C++ accepts, at every count, the
requirement is neither monotone nor antitone in that field. With
`polarity_sound` this gives `polarity_exact`: the field has a polarity exactly
when the table names one.

Each refutation is a sandwich (`Sandwich`): three values `Lo ⊆ Y ⊆ Hi` of the
field, where the requirement holds at `Lo` and at `Hi` and fails at `Y`. The
pair `Lo, Y` refutes monotone, and the pair `Hi, Y` refutes antitone.

* P (bounded existence, minimum and maximum duration, response chain 2-1):
  the body holds at `Lo` and `Hi` and fails at `Y` whatever the boundary
  does after the trace's last event, and `lower_read` lifts this to every
  scope with Q at 0 and R after that event.
* Q under after (existence and precedence cells): Q never holds, Q
  everywhere, and Q at 1 alone, on the `ga` traces of `Psp.ScopeExact`,
  where the body holds at 0 and fails at 1.
* R under before and between: R never holds (the scope never closes, so the
  wrapper is vacuous), R everywhere, and R at one point after the
  `falsifier` trace. Before reads the body with R at 0, where every body but
  existence holds; between never opens where R holds.
* R under after-until (existence and response cells): R never holds, which
  leaves the unbounded body; R everywhere, which never opens the scope; and
  R at a point that cuts the obligation, on the `wx` and `wd` traces.
-/

namespace Psp

open Fretish

set_option linter.unusedSimpArgs false

variable {a : Pat} {P S T Z : Pred}

/-- Three values `Lo ⊆ Y ⊆ Hi` of field `f`: the requirement holds at `Lo`
and `Hi` and fails at `Y`, at position 0, with the other fields fixed. -/
def Sandwich (f : FField) (k : Scope) (a : Pat) : Prop :=
  ∃ P S T Z Q R Lo Y Hi : Pred, (∀ u, Lo u → Y u) ∧ (∀ u, Y u → Hi u) ∧
    lowerF f k a P S T Z Q R Lo 0 ∧ lowerF f k a P S T Z Q R Hi 0 ∧
    ¬ lowerF f k a P S T Z Q R Y 0

/-- A sandwich refutes both polarities. -/
theorem neither_of_sandwich {f : FField} {k : Scope} (h : Sandwich f k a) :
    ¬ PolSound f k a (some .monotone) ∧ ¬ PolSound f k a (some .antitone) := by
  obtain ⟨P, S, T, Z, Q, R, Lo, Y, Hi, h1, h2, hlo, hhi, hy⟩ := h
  exact ⟨fun hm => hy (hm P S T Z Q R Lo Y h1 0 hlo),
    fun ha => hy (ha P S T Z Q R Hi Y h2 0 hhi)⟩

/-! ## P -/

/-- The boundary each scope gives its body with Q at 0 and R at `N`. -/
abbrev bnd (k : Scope) (N : Nat) : Pred :=
  match k with
  | .globally | .after => ff
  | _ => pt N

/-- With Q at 0 and R at `N`, every scope reads one body at 0. -/
theorem lower_read (k : Scope) {N : Nat} (hN : 0 < N) :
    lower k a P S T Z (pt 0) (pt N) 0 ↔ body a (bnd k N) P S T Z 0 := by
  cases k with
  | globally => exact Iff.rfl
  | before => exact ⟨fun h => h ⟨N, by ar⟩, fun h _ => h⟩
  | after => exact lower_after_pt0
  | between =>
    rw [lower_between_pt0]
    exact ⟨fun h => h (by ar) ⟨N, by ar⟩, fun h _ _ => h⟩
  | afterUntil =>
    rw [lower_afterUntil_pt0]
    exact ⟨fun h => h (by ar), fun h _ => h⟩

/-- A sandwich in P of the body, whatever the boundary does after `L`, is a
sandwich of the requirement under every scope. -/
theorem sandwich_P_of {L : Nat} (Lo Y Hi : Pred) (h1 : ∀ u, Lo u → Y u)
    (h2 : ∀ u, Y u → Hi u)
    (hlo : ∀ B : Pred, (∀ u, u ≤ L → ¬ B u) → body a B Lo S T Z 0)
    (hhi : ∀ B : Pred, (∀ u, u ≤ L → ¬ B u) → body a B Hi S T Z 0)
    (hy : ∀ B : Pred, (∀ u, u ≤ L → ¬ B u) → ¬ body a B Y S T Z 0) (k : Scope) :
    Sandwich .P k a := by
  have hB : ∀ u, u ≤ L → ¬ bnd k (L + 1) u := by
    intro u hu
    cases k <;> simp [bnd, ff, pt] <;> omega
  have hr : ∀ P, lower k a P S T Z (pt 0) (pt (L + 1)) 0 ↔ body a (bnd k (L + 1)) P S T Z 0 :=
    fun _ => lower_read k (by omega)
  exact ⟨ff, S, T, Z, pt 0, pt (L + 1), Lo, Y, Hi, h1, h2, (hr Lo).mpr (hlo _ hB),
    (hr Hi).mpr (hhi _ hB), fun h => hy _ hB ((hr Y).mp h)⟩

/-- Bounded existence `k`: no P, and P throughout, are at most one stretch;
`k + 1` stretches are too many. -/
theorem sandwich_P_bexist {k : Nat} (hk : 0 < k) (sc : Scope) : Sandwich .P sc (.bexist k) := by
  refine sandwich_P_of (S := ff) (T := ff) (Z := ff) (L := 2 * (k + 1)) ff (alt 0 (k + 1)) tt
    (fun _ h => h.elim) (fun _ _ => trivial) (fun B _ => ?_) (fun B _ => ?_) (fun B hB => ?_) sc
  · exact atMost_mono (Nat.zero_le k) (W_all (fun _ h => h))
  · cases k with
    | zero => omega
    | succ k => exact W_of_now (Or.inr (W_all (fun _ => trivial)))
  · have := not_atMost_alt (B := B) (o := 0) (N := k + 1)
      (fun u _ hu => hB u (by omega)) k 0 (by omega)
    rwa [Nat.mul_zero, Nat.add_zero] at this

/-- Minimum duration `n`: no P, and P throughout, have no short stretch; P at
1 alone is a stretch of one point. -/
theorem sandwich_P_mindur {n : Nat} (hn : 0 < n) (sc : Scope) : Sandwich .P sc (.mindur n) :=
  sandwich_P_of (S := ff) (T := ff) (Z := ff) (L := 1) ff (pt 1) tt
    (fun _ h => h.elim) (fun _ _ => trivial)
    (fun _ _ => mindur_of (fun _ _ hp => hp.elim))
    (fun _ _ => mindur_of (fun _ hu _ => absurd trivial hu))
    (fun _ hB => not_mindur (by ar) rfl (by ar) hB) sc

/-- Maximum duration `n`: P throughout has no rising edge after 0, and P at 1
alone ends at once; P from 1 on never ends. -/
theorem sandwich_P_maxdur {n : Nat} (hn : 0 < n) (sc : Scope) : Sandwich .P sc (.maxdur n) :=
  sandwich_P_of (S := ff) (T := ff) (Z := ff) (L := n + 1) (pt 1) from1 tt
    (fun _ h => by ar) (fun _ _ => trivial)
    (fun _ _ => maxdur_of (fun _ _ hp => ⟨1, hn, Or.inl (by ar)⟩))
    (fun _ _ => maxdur_of (fun _ hu _ => absurd trivial hu))
    (fun _ hB => not_maxdur (by ar) (fun _ h _ => h) hB) sc

/-- Response chain 2-1 with T at 0 and S at 2: no P never fires the trigger,
and P throughout answers it at 1; P at 3 alone fires it with no S after. -/
theorem sandwich_P_rc21 (sc : Scope) : Sandwich .P sc .rc21 := by
  refine sandwich_P_of (S := pt 2) (T := pt 0) (Z := ff) (L := 3) ff (pt 3) tt
    (fun _ h => h.elim) (fun _ _ => trivial) (fun B _ => ?_) (fun B hB => ?_) (fun B hB => ?_) sc
  · exact W_all (fun _ ⟨_, _, ⟨hp, _⟩, _⟩ => hp.elim)
  · refine W_all (fun u ⟨hT, _⟩ => ?_)
    obtain rfl : u = 0 := by ar
    exact ⟨0, ⟨trivial, hB _ (by omega), 1, ⟨rfl, hB _ (by omega)⟩,
      fun _ _ => hB _ (by omega)⟩, fun _ h => absurd h (Nat.not_lt_zero _)⟩
  · refine not_W 0 (fun h => ?_) (fun _ _ => hB _ (by omega))
    obtain ⟨j, ⟨hp, _, m, ⟨hs, _⟩, _⟩, _⟩ :=
      h ⟨rfl, 2, ⟨rfl, hB _ (by omega)⟩, fun _ _ => hB _ (by omega)⟩
    ar

/-! ## Q under after -/

/-- After reads the body at the first Q: never (vacuous), at 0 (holds) or at
1 (fails). -/
theorem sandwich_Q_after_of (h0 : body a ff P S T Z 0) (h1 : ¬ body a ff P S T Z 1) :
    Sandwich .Q .after a := by
  refine ⟨P, S, T, Z, ff, ff, ff, pt 1, tt, fun _ h => h.elim, fun _ _ => trivial,
    W_all (fun _ h => h), W_of_now ⟨trivial, h0⟩, fun hl => h1 ?_⟩
  rcases W_reach hl 1 with h | ⟨i, hi, hq, hx⟩
  · exact absurd rfl h
  · have : i = 1 := by ar
    subst this
    exact hx

/-- The `ga` traces of `ref_globally_after`. -/
theorem sandwich_Q_after (ha : a = .existence ∨ a = .precedence ∨ a = .pc21 ∨ a = .pc12) :
    Sandwich .Q .after a := by
  rcases ha with rfl | rfl | rfl | rfl
  · exact sandwich_Q_after_of (a := .existence) (P := ff) (S := pt 0) (T := ff) (Z := ff)
      ⟨0, ⟨rfl, id⟩, fun _ _ h => h⟩ (fun ⟨j, ⟨hs, _⟩, _⟩ => by ar)
  · exact sandwich_Q_after_of (a := .precedence) (P := pt 2) (S := pt 0) (T := ff) (Z := ff)
      (W_of_now (Or.inl rfl))
      (not_W 1 (fun h => h rfl) (fun _ _ h => h.elim (by ar) id))
  · exact sandwich_Q_after_of (a := .pc21) (P := pt 2) (S := pt 0) (T := pt 1) (Z := ff)
      (W_of_now (Or.inr ⟨rfl, by ar, W_of_now (Or.inl rfl)⟩))
      (not_W 1 (fun h => h rfl) (fun _ _ h => h.elim id (fun ⟨hs, _⟩ => by ar)))
  · exact sandwich_Q_after_of (a := .pc12) (P := pt 1) (S := pt 0) (T := pt 2) (Z := ff)
      (W_of_now (Or.inl rfl))
      (not_W 0 (fun h => h ⟨rfl, id, 0, ⟨rfl, id⟩, fun _ h => absurd h (Nat.not_lt_zero _)⟩)
        (fun _ _ h => h.elim (by ar) id))

/-! ## R under before and between -/

/-- Before: R never (vacuous), R everywhere (the body holds at a boundary),
and R after the `falsifier` trace. -/
theorem sandwich_R_before (hv : a.Valid) (ha : a ≠ .existence) : Sandwich .R .before a := by
  obtain ⟨P, S, T, Z, L, h⟩ := falsifier a hv 0
  exact ⟨P, S, T, Z, ff, ff, ff, pt (L + 1), tt, fun _ h => h.elim, fun _ _ => trivial,
    vacuous_Rff (Q := ff) (.inl rfl), fun _ => body_now trivial ha,
    fun hl => h _ (fun _ _ _ => by ar) (hl ⟨L + 1, by ar⟩)⟩

/-- Between with Q at 0: R never and R everywhere never open the scope, and R
after the `falsifier` trace opens it on a failing body. -/
theorem sandwich_R_between (hv : a.Valid) : Sandwich .R .between a := by
  obtain ⟨P, S, T, Z, L, h⟩ := falsifier a hv 0
  exact ⟨P, S, T, Z, pt 0, ff, ff, pt (L + 1), tt, fun _ h => h.elim, fun _ _ => trivial,
    vacuous_Rff (.inr rfl), fun _ ⟨_, hr, _⟩ => (hr trivial).elim,
    fun hl => h _ (fun _ _ _ => by ar) (lower_between_pt0.mp hl (by ar) ⟨L + 1, by ar⟩)⟩

/-! ## R under after-until -/

/-- After-until with Q at 0: R never leaves the unbounded body, which holds;
R everywhere never opens the scope; R at `N` cuts the body, which fails. -/
theorem sandwich_R_afterUntil_of {N : Nat} (hN : 0 < N) (h0 : body a ff P S T Z 0)
    (h1 : ¬ body a (pt N) P S T Z 0) : Sandwich .R .afterUntil a :=
  ⟨P, S, T, Z, pt 0, ff, ff, pt N, tt, fun _ h => h.elim, fun _ _ => trivial,
    lower_afterUntil_pt0.mpr (fun _ => h0), vacuous_Rtt,
    fun hl => h1 (lower_afterUntil_pt0.mp hl (by ar))⟩

/-- The `wx` and `wd` traces of `Psp.ScopeExact`, for existence and the
response cell. -/
theorem sandwich_R_afterUntil (hv : a.Valid) (ha : a.cell' = .existence ∨ a.cell' = .response) :
    Sandwich .R .afterUntil a := by
  cases a <;> simp [Pat.cell'] at ha
  case existence =>
    exact sandwich_R_afterUntil_of (a := .existence) (P := pt 0) (S := pt 1) (T := ff) (Z := ff)
      Nat.one_pos ⟨1, ⟨rfl, id⟩, fun _ _ h => h⟩ (fun ⟨j, ⟨hs, hr⟩, _⟩ => by ar)
  case response =>
    exact sandwich_R_afterUntil_of (a := .response) (P := pt 0) (S := pt 1) (T := ff) (Z := ff)
      Nat.one_pos (W_all (fun u hP => ⟨1 - u, ⟨by ar, id⟩, fun _ _ h => h⟩))
      (not_W 0 (fun h => let ⟨j, ⟨hs, hr⟩, _⟩ := h rfl; by ar) (fun _ _ => by ar))
  case bresp n =>
    have hn : 0 < n := hv
    exact sandwich_R_afterUntil_of (a := .bresp n) (P := pt 0) (S := pt 1) (T := ff) (Z := ff)
      Nat.one_pos (W_all (fun u hP => ⟨1 - u, by ar, ⟨by ar, id⟩, fun _ _ h => h⟩))
      (not_W 0 (fun h => let ⟨j, _, ⟨hs, hr⟩, _⟩ := h rfl; by ar) (fun _ _ => by ar))
  case binv n =>
    have hn : 0 < n := hv
    exact sandwich_R_afterUntil_of (a := .binv n) (P := pt 0) (S := tt) (T := ff) (Z := ff)
      Nat.one_pos (W_all (fun _ _ _ _ => ⟨trivial, id⟩))
      (not_W 0 (fun h => (h rfl 1 hn).2 rfl) (fun _ _ => by ar))
  case mindur n =>
    have hn : 0 < n := hv
    refine sandwich_R_afterUntil_of (a := .mindur n) (P := from1) (S := ff) (T := ff) (Z := ff)
      (N := 2) (by omega) (mindur_of (fun u hu hp k hk => ⟨by ar, id⟩)) ?_
    refine not_W 0 (fun h => ?_) (fun _ _ => by ar)
    rcases h with h | h
    · ar
    · refine not_W 1 (fun h => h (by ar)) (fun j hj h => ?_) h
      rcases h with h | hs
      · ar
      · have h2 := hs 0 (Nat.zero_le _)
        have h3 := hs 1 hn
        ar
  case rc12 =>
    exact sandwich_R_afterUntil_of (a := .rc12) (P := pt 0) (S := pt 1) (T := pt 2) (Z := ff)
      Nat.one_pos
      (W_all (fun u hP => ⟨1, ⟨by ar, id, 0, ⟨by ar, id⟩, fun _ _ h => h⟩, fun _ _ h => h⟩))
      (not_W 0 (fun h => let ⟨j, ⟨hs, hr, _⟩, _⟩ := h rfl; by ar) (fun _ _ => by ar))
  case rc21 =>
    exact sandwich_R_afterUntil_of (a := .rc21) (P := pt 1) (S := pt 2) (T := pt 0) (Z := ff)
      (N := 2) (by omega)
      (W_all (fun u ⟨hT, _⟩ => ⟨0, ⟨by ar, id, 1, ⟨by ar, id⟩, fun _ _ h => h⟩, fun _ _ h => h⟩))
      (not_W 0 (fun h =>
        let ⟨j, ⟨hp, _, k, ⟨hs, hr⟩, _⟩, _⟩ :=
          h ⟨rfl, 0, ⟨by ar, by ar⟩, fun _ h => absurd h (Nat.not_lt_zero _)⟩
        by ar) (fun _ _ => by ar))
  case cc =>
    exact sandwich_R_afterUntil_of (a := .cc) (P := pt 0) (S := pt 1) (T := pt 2) (Z := ff)
      Nat.one_pos
      (W_all (fun u hP => ⟨1, ⟨by ar, id, id, 0, ⟨by ar, id⟩, fun _ _ => ⟨id, id⟩⟩,
        fun _ _ h => h⟩))
      (not_W 0 (fun h => let ⟨j, ⟨hs, hr, _⟩, _⟩ := h rfl; by ar) (fun _ _ => by ar))

/-! ## Every neither answer -/

/-- Where `fieldPolarity` answers `Pol.none`, the requirement is neither
monotone nor antitone in the field, for every pattern the C++ accepts, at
every count. -/
theorem polarity_none_exact (f : FField) (a : Pat) (k : Scope) (ha : a.Valid)
    (h : fieldPolarity f a k = some .none) :
    ¬ PolSound f k a (some .monotone) ∧ ¬ PolSound f k a (some .antitone) := by
  apply neither_of_sandwich
  cases f <;> cases a <;> cases k <;>
    simp [fieldPolarity, Pat.usesP, Pat.usesS, Pat.usesT, Pat.usesZ, Scope.usesQ,
      Scope.usesR, Pat.cell'] at h <;> simp only [Pat.Valid] at ha
  all_goals first
    | exact sandwich_P_bexist ha _
    | exact sandwich_P_mindur ha _
    | exact sandwich_P_maxdur ha _
    | exact sandwich_P_rc21 _
    | (refine sandwich_Q_after ?_; decide)
    | (refine sandwich_R_before ha ?_; intro h; cases h; done)
    | exact sandwich_R_between ha
    | (refine sandwich_R_afterUntil ha ?_; simp [Pat.cell'])

/-- An unread field is both monotone and antitone. -/
theorem polSound_of_none {f : FField} {k : Scope} (h : PolSound f k a none) (p : Pol) :
    PolSound f k a (some p) := by
  cases p with
  | monotone => exact fun P S T Z Q R X Y _ t hx => (h P S T Z Q R X Y) ▸ hx
  | antitone => exact fun P S T Z Q R X Y _ t hx => (h P S T Z Q R X Y) ▸ hx
  | none => trivial

/-- `fieldPolarity` is exact: for every pattern the C++ accepts, the
requirement has a polarity in the field (it is monotone or antitone in it)
exactly when the table names one, and then it has the one named
(`polarity_sound`). -/
theorem polarity_exact (f : FField) (a : Pat) (k : Scope) (ha : a.Valid) :
    (PolSound f k a (some .monotone) ∨ PolSound f k a (some .antitone)) ↔
      fieldPolarity f a k ≠ some .none := by
  have hs := polarity_sound f a k
  constructor
  · intro hp hn
    have := polarity_none_exact f a k ha hn
    exact hp.elim this.1 this.2
  · intro hn
    revert hs hn
    cases fieldPolarity f a k with
    | none => exact fun hs _ => Or.inl (polSound_of_none hs .monotone)
    | some p =>
      cases p with
      | monotone => exact fun hs _ => Or.inl hs
      | antitone => exact fun hs _ => Or.inr hs
      | none => exact fun _ hn => absurd rfl hn

end Psp
