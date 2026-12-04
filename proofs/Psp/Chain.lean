import Psp.Polarity

/-!
# The PSP chain search

`Search.reach` transcribes `RuleSearch` in `src/psp/implication.cpp`, which
`requirement_implies` runs when two lowerings differ. A state is the set of
fields already moved from `src`'s value to `dst`'s, over the eight fields
pattern, scope, P, S, Q, R, T and Z. A step moves one more field if
`stepHolds` accepts it in the context of the current state: the pattern along
`pattern_implies` at the state's scope class, the scope along `scope_implies`
in the state's pattern cell, and a formula field along `field_polarity` at the
state's pattern and scope. One joint step moves the pattern and T together,
where neither has moved and `implies_without_t` holds: the pattern edge passes
through precedence or response, which read no T, so the two T values need not
be related. A second joint step moves the pattern and the scope together, where
neither has moved and `implies_through_open_invariance` holds: bounded
invariance under globally or after implies, under a scope with a boundary,
every pattern but bounded invariance that it implies in that scope's class. A
third moves the pattern and R together under after-until, where `onward`
holds for R, from bounded invariance to the same patterns. Both pass through
the right-open bounded invariance, which the lowering no longer uses: it is in
the invariant cell, and R is monotone in it under after-until.

A requirement here has all six formulas. Where the C++ requirement has no
value for a field, `RuleSearch` gives it the other side's value, or `true`,
and `Psp.Polarity` proves that a requirement which does not read a field does
not depend on it, so the choice changes no lowering.

The propositional checks are not transcribed. `formula_implies` decides them
with SPOT, and here they are twelve answers that `Search.Sound` assumes
correct.

`RuleSearch` memoises visited states. Each step sets a new bit, so no state is
its own descendant, a visited state has already failed, and a search of depth
eight reaches every state. `reach` leaves the memo out.

`reach_sound` proves that every accepted pair implies: each step is one of the
proved orders or polarities at the state's other fields, the joint step is
two pattern edges through a pattern that does not read T, and implication is
transitive.
-/

namespace Psp

open Fretish

inductive Fld where
  | pattern
  | scope
  | P
  | S
  | Q
  | R
  | T
  | Z
  deriving DecidableEq

def Fld.all : List Fld := [.pattern, .scope, .P, .S, .Q, .R, .T, .Z]

/-- The fields already moved to `dst`'s value. -/
abbrev Moved := Fld → Bool

def Moved.set (mv : Moved) (f : Fld) : Moved := fun g => if g = f then true else mv g

/-- A requirement with a value for every formula field. -/
structure Req where
  pat : Pat
  scope : Scope
  P : Pred
  S : Pred
  Q : Pred
  R : Pred
  T : Pred
  Z : Pred

def Req.sem (q : Req) : Pred := lower q.scope q.pat q.P q.S q.T q.Z q.Q q.R

def Req.get (q : Req) : FField → Pred
  | .P => q.P
  | .S => q.S
  | .Q => q.Q
  | .R => q.R
  | .T => q.T
  | .Z => q.Z

/-- The state: each field from `r'` if moved, else from `r`. -/
def mix (mv : Moved) (r r' : Req) : Req where
  pat := if mv .pattern then r'.pat else r.pat
  scope := if mv .scope then r'.scope else r.scope
  P := if mv .P then r'.P else r.P
  S := if mv .S then r'.S else r.S
  Q := if mv .Q then r'.Q else r.Q
  R := if mv .R then r'.R else r.R
  T := if mv .T then r'.T else r.T
  Z := if mv .Z then r'.Z else r.Z

/-- A search, with `formula_implies`'s answers for each formula field: `fwd`
for `src`'s value implying `dst`'s (`onward`), `back` for the converse. -/
structure Search where
  src : Req
  dst : Req
  fwd : FField → Bool
  back : FField → Bool

/-- The answers are correct. -/
structure Search.Sound (Sr : Search) : Prop where
  fwd : ∀ f, Sr.fwd f = true → Entails (Sr.src.get f) (Sr.dst.get f)
  back : ∀ f, Sr.back f = true → Entails (Sr.dst.get f) (Sr.src.get f)

abbrev Search.state (Sr : Search) (mv : Moved) : Req := mix mv Sr.src Sr.dst

/-- `formula_step` -/
def Search.formulaStep (Sr : Search) (f : FField) (a : Pat) (k : Scope) : Bool :=
  match fieldPolarity f a k with
  | none => true
  | some .monotone => Sr.fwd f
  | some .antitone => Sr.back f
  | some .none => Sr.fwd f && Sr.back f

/-- `step_holds` -/
def Search.stepHolds (Sr : Search) (mv : Moved) : Fld → Bool
  | .pattern => patternImplies Sr.src.pat Sr.dst.pat (Sr.state mv).scope.cls'
  | .scope => scopeImplies Sr.src.scope Sr.dst.scope (Sr.state mv).pat.cell'
  | .P => Sr.formulaStep .P (Sr.state mv).pat (Sr.state mv).scope
  | .S => Sr.formulaStep .S (Sr.state mv).pat (Sr.state mv).scope
  | .Q => Sr.formulaStep .Q (Sr.state mv).pat (Sr.state mv).scope
  | .R => Sr.formulaStep .R (Sr.state mv).pat (Sr.state mv).scope
  | .T => Sr.formulaStep .T (Sr.state mv).pat (Sr.state mv).scope
  | .Z => Sr.formulaStep .Z (Sr.state mv).pat (Sr.state mv).scope

/-- The joint step's guard: neither the pattern nor T has moved, and
`implies_without_t` holds at the state's scope class. -/
def Search.jointHolds (Sr : Search) (mv : Moved) : Bool :=
  !mv .pattern && !mv .T && impliesWithoutT Sr.src.pat Sr.dst.pat (Sr.state mv).scope.cls'

/-- The second joint step's guard: neither the pattern nor the scope has moved,
and `implies_through_open_invariance` holds. -/
def Search.openHolds (Sr : Search) (mv : Moved) : Bool :=
  !mv .pattern && !mv .scope &&
    impliesThroughOpenInvariance Sr.src.pat Sr.src.scope Sr.dst.pat Sr.dst.scope

/-- The third joint step's guard: neither the pattern nor R has moved, the
state's scope is after-until, and R moves onward. -/
def Search.openRHolds (Sr : Search) (mv : Moved) : Bool :=
  !mv .pattern && !mv .R && (Sr.state mv).scope == .afterUntil &&
    openInvarianceImplies Sr.src.pat Sr.dst.pat .bounded && Sr.fwd .R

/-- `reach`, to depth `n`. -/
def Search.reachN (Sr : Search) : Nat → Moved → Bool
  | 0, mv => Fld.all.all mv
  | n + 1, mv =>
    Fld.all.all mv ||
      Fld.all.any (fun f => !mv f && Sr.stepHolds mv f && Sr.reachN n (mv.set f)) ||
      (Sr.jointHolds mv && Sr.reachN n ((mv.set .pattern).set .T)) ||
      (Sr.openHolds mv && Sr.reachN n ((mv.set .pattern).set .scope)) ||
      (Sr.openRHolds mv && Sr.reachN n ((mv.set .pattern).set .R))

/-- `reaches_dest`, from the fields `src` and `dst` already share. -/
def Search.reach (Sr : Search) (start : Moved) : Bool := Sr.reachN 8 start

/-! ## Soundness -/

variable {Sr : Search} {mv : Moved}

theorem eq_of_entails {p q : Pred} (h : Entails p q) (h' : Entails q p) : p = q :=
  funext fun t => propext ⟨h t, h' t⟩

/-- A formula step, at any values of the other fields. -/
theorem formula_sound (hS : Sr.Sound) {f : FField} {a : Pat} {k : Scope}
    (h : Sr.formulaStep f a k = true) (P S T Z Q R : Pred) :
    Entails (lowerF f k a P S T Z Q R (Sr.src.get f))
      (lowerF f k a P S T Z Q R (Sr.dst.get f)) := by
  have hp := polarity_sound f a k
  unfold Search.formulaStep at h
  revert hp h
  cases fieldPolarity f a k with
  | none =>
    intro _ hp
    rw [hp P S T Z Q R (Sr.src.get f) (Sr.dst.get f)]
    exact fun _ => id
  | some p =>
    cases p with
    | monotone => exact fun h hp => hp P S T Z Q R _ _ (hS.fwd f h)
    | antitone => exact fun h hp => hp P S T Z Q R _ _ (hS.back f h)
    | none =>
      intro h _
      simp only [Bool.and_eq_true] at h
      rw [eq_of_entails (hS.fwd f h.1) (hS.back f h.2)]
      exact fun _ => id

theorem step_sound (hS : Sr.Sound) (f : Fld) (hf : mv f = false) (h : Sr.stepHolds mv f = true) :
    Entails (Sr.state mv).sem (Sr.state (mv.set f)).sem := by
  cases f <;>
    simp only [Search.stepHolds, Search.state, mix, Req.sem, Moved.set, hf, reduceCtorEq,
      ↓reduceIte, Bool.false_eq_true] at h ⊢
  · rw [patternImplies_iff, cls_eq] at h
    exact pattern_sound _ h _ _ _ _ _ _
  · rw [scopeImplies_iff, cell_eq] at h
    exact scope_sound h _ _ _ _ _ _
  · exact formula_sound hS h ff _ _ _ _ _
  · exact formula_sound hS h _ ff _ _ _ _
  · exact formula_sound hS h _ _ _ _ ff _
  · exact formula_sound hS h _ _ _ _ _ ff
  · exact formula_sound hS h _ _ ff _ _ _
  · exact formula_sound hS h _ _ _ ff _ _

/-- `implies_without_t`: through a base that reads no T, the T values on the
two sides are unrelated. -/
theorem without_t_sound {a b : Pat} {k : Scope} (h : impliesWithoutT a b k.cls' = true)
    (P S T T' Z Q R : Pred) : Entails (lower k a P S T Z Q R) (lower k b P S T' Z Q R) := by
  simp only [impliesWithoutT, List.any_cons, List.any_nil, Bool.or_false, Bool.and_eq_true,
    Bool.or_eq_true] at h
  obtain ⟨-, hb⟩ := h
  have via : ∀ c : Pat, c.usesT = false → patternImplies a c k.cls' = true →
      patternImplies c b k.cls' = true →
      Entails (lower k a P S T Z Q R) (lower k b P S T' Z Q R) := by
    intro c hc h1 h2 t ht
    rw [patternImplies_iff, cls_eq] at h1 h2
    have := pattern_sound k h1 P S T Z Q R t ht
    rw [show lower k c P S T Z Q R = lower k c P S T' Z Q R from unread_T hc k P S T Z Q R T T']
      at this
    exact pattern_sound k h2 P S T' Z Q R t this
  rcases hb with ⟨h1, h2⟩ | ⟨h1, h2⟩
  · exact via .precedence rfl h1 h2
  · exact via .response rfl h1 h2

theorem joint_sound (h : Sr.jointHolds mv = true) :
    Entails (Sr.state mv).sem (Sr.state ((mv.set .pattern).set .T)).sem := by
  simp only [Search.jointHolds, Bool.and_eq_true, Bool.not_eq_true'] at h
  obtain ⟨⟨hp, ht⟩, h⟩ := h
  simp only [Search.state, mix, Req.sem, Moved.set, hp, ht, reduceCtorEq, ↓reduceIte,
    Bool.false_eq_true] at h ⊢
  exact without_t_sound h _ _ _ _ _ _ _

/-- Where S holds at every P before the boundary, every pattern but bounded
invariance that bounded invariance implies holds. -/
theorem ps_to {b : Pat} {n : Nat} {c : Cls} {B P S T Z : Pred} {t : Nat}
    (hb : patLe c (.binv n) b) (hnb : ∀ m, b ≠ .binv m) (hW : W (fun v => P v → S v) B t) :
    body b B P S T Z t := by
  have hresp : body .response B P S T Z t :=
    W_mono (fun _ ⟨h, hb⟩ hP => ⟨0, by simpa using ⟨h hP, hb⟩,
      fun i hi => absurd hi (Nat.not_lt_zero i)⟩) (fun _ => id) (W_strict hW)
  have hprec : body .precedence B P S T Z t :=
    W_prec (W_mono (fun _ h hP => Or.inl (h hP)) (fun _ => id) hW)
  cases b <;> simp [patLe] at hb
  all_goals first
    | exact absurd rfl (hnb _)
    | exact hresp
    | exact hprec
    | exact pc12_of_prec hprec
    | exact rc21_of hresp
    | exact W_mono (fun _ ⟨h, hb⟩ hP => ⟨0, Nat.zero_le _, by simpa using ⟨h hP, hb⟩,
        fun i hi => absurd hi (Nat.not_lt_zero i)⟩) (fun _ => id) (W_strict hW)

/-- Bounded invariance asks S wherever P holds before the boundary, and the
right-open bounded invariance asks no more of a later boundary. -/
theorem binv_ps {n : Nat} {B B' P S T Z : Pred} {t : Nat} (hbb : ∀ u, B u → B' u)
    (h : body (.binv n) B P S T Z t) : W (fun v => P v → S v) B' t :=
  W_mono (fun _ h hP => (stretchB_now (h hP)).1) hbb h

/-- Bounded invariance under globally or after implies, under each scope with a
boundary that the invariant cell puts below, what the right-open bounded
invariance implies there. -/
theorem through_open {n : Nat} {k k' : Scope} {b : Pat} (hk : k.cls = .unbounded)
    (hk' : k'.cls ≠ .unbounded) (hkk : scopeLe .invariant k k') (hb : patLe k'.cls (.binv n) b)
    (hnb : ∀ m, b ≠ .binv m) : Implies k (.binv n) k' b := by
  intro P S T Z Q R t ht
  have hc : (Pat.binv n).cell = .invariant ∨ (Pat.binv n).cell = .response := Or.inr rfl
  cases k <;> cases k' <;> simp [Scope.cls, scopeLe] at hk hk' hkk <;> simp only [lower] at ht ⊢
  · exact fun _ => ps_to hb hnb (binv_ps (fun _ h => h.elim) ht)
  · exact fun j _ => ps_to hb hnb (binv_ps (fun _ h => h.elim) (body_suffix hc ht j))
  · exact fun j _ => ps_to hb hnb (binv_ps (fun _ h => h.elim) (body_suffix hc ht j))
  · exact fun j ⟨hq, _⟩ => ps_to hb hnb (binv_ps (fun _ h => h.elim) (after_at hc ht hq))
  · exact fun j ⟨hq, _⟩ => ps_to hb hnb (binv_ps (fun _ h => h.elim) (after_at hc ht hq))

/-- Under after-until, bounded invariance implies the same patterns with a
weaker R. -/
theorem through_open_r {n : Nat} {b : Pat} {P S T Z Q R R' : Pred}
    (hb : patLe .bounded (.binv n) b) (hnb : ∀ m, b ≠ .binv m) (hR : Entails R R') :
    Entails (lower .afterUntil (.binv n) P S T Z Q R) (lower .afterUntil b P S T Z Q R') :=
  fun _ ht j ⟨hq, hr'⟩ =>
    ps_to hb hnb (binv_ps hR (ht j ⟨hq, fun h => hr' (hR _ h)⟩))

/-- What `open_invariance_implies` says of two patterns. -/
theorem openInvarianceImplies_spec {a b : Pat} {c : Cls} (h : openInvarianceImplies a b c = true) :
    ∃ n, a = .binv n ∧ patLe c (.binv n) b ∧ ∀ m, b ≠ .binv m := by
  simp only [openInvarianceImplies, Bool.and_eq_true, Bool.not_eq_true'] at h
  obtain ⟨⟨ha, hb⟩, hpi⟩ := h
  rw [patternImplies_iff] at hpi
  cases a <;> simp [Pat.isBinv] at ha
  refine ⟨_, rfl, hpi, fun m he => ?_⟩
  rw [he] at hb
  simp [Pat.isBinv] at hb

theorem open_sound (h : Sr.openHolds mv = true) :
    Entails (Sr.state mv).sem (Sr.state ((mv.set .pattern).set .scope)).sem := by
  simp only [Search.openHolds, Bool.and_eq_true, Bool.not_eq_true'] at h
  obtain ⟨⟨hp, hs⟩, h⟩ := h
  simp only [Search.state, mix, Req.sem, Moved.set, hp, hs, reduceCtorEq, ↓reduceIte,
    Bool.false_eq_true]
  simp only [impliesThroughOpenInvariance, Bool.and_eq_true, beq_iff_eq, bne_iff_ne, ne_eq] at h
  obtain ⟨⟨⟨hk, hk'⟩, hkk⟩, ho⟩ := h
  rw [scopeImplies_iff] at hkk
  rw [cls_eq] at hk hk' ho
  obtain ⟨n, ha, hpi, hnb⟩ := openInvarianceImplies_spec ho
  rw [ha]
  exact through_open hk hk' hkk hpi hnb _ _ _ _ _ _

theorem openR_sound (hS : Sr.Sound) (h : Sr.openRHolds mv = true) :
    Entails (Sr.state mv).sem (Sr.state ((mv.set .pattern).set .R)).sem := by
  simp only [Search.openRHolds, Bool.and_eq_true, Bool.not_eq_true', beq_iff_eq] at h
  obtain ⟨⟨⟨⟨hp, hr⟩, hk⟩, ho⟩, hf⟩ := h
  obtain ⟨n, ha, hpi, hnb⟩ := openInvarianceImplies_spec ho
  have hR := hS.fwd .R hf
  simp only [Search.state, mix, Moved.set, hp, hr, reduceCtorEq, ↓reduceIte,
    Bool.false_eq_true] at hk ⊢
  simp only [Req.sem, hk, ha, reduceCtorEq, ↓reduceIte]
  exact through_open_r hpi hnb hR

theorem state_all (h : Fld.all.all mv = true) : Sr.state mv = Sr.dst := by
  simp only [Fld.all, List.all_cons, List.all_nil, Bool.and_true, Bool.and_eq_true] at h
  simp [Search.state, mix, h]

theorem reachN_sound (hS : Sr.Sound) : ∀ n mv, Sr.reachN n mv = true →
    Entails (Sr.state mv).sem Sr.dst.sem
  | 0, mv, h => by rw [state_all h]; exact fun _ => id
  | n + 1, mv, h => by
    simp only [Search.reachN, Bool.or_eq_true, List.any_eq_true, Bool.and_eq_true,
      Bool.not_eq_true'] at h
    rcases h with (((h | ⟨f, -, ⟨hf, hs⟩, hr⟩) | ⟨hj, hr⟩) | ⟨ho, hr⟩) | ⟨ho, hr⟩
    · rw [state_all h]; exact fun _ => id
    · exact fun t ht => reachN_sound hS n _ hr t (step_sound hS f hf hs t ht)
    · exact fun t ht => reachN_sound hS n _ hr t (joint_sound hj t ht)
    · exact fun t ht => reachN_sound hS n _ hr t (open_sound ho t ht)
    · exact fun t ht => reachN_sound hS n _ hr t (openR_sound hS ho t ht)

/-- Every pair `reach` accepts implies, from a start that marks only fields
the two requirements share. Patterns need not be valid: the orders' edges
hold at every count. -/
theorem reach_sound (hS : Sr.Sound) {start : Moved} (hstart : Sr.state start = Sr.src)
    (h : Sr.reach start = true) : Entails Sr.src.sem Sr.dst.sem :=
  hstart ▸ reachN_sound hS 8 start h

end Psp
