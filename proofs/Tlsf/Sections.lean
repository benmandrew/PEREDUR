/-!
# TLSF section order

The model of `tlsf::Specification::to_ltl_formula` (`src/tlsf/specification.cpp`)
and a section table, a standalone result about whole-formula implication of
the lowerings. The C++ mechanisms do not use the table: they decide the pair
order, which compares section by section (`src/tlsf/implication.cpp`). Each section is the conjunction of its live entries, an arbitrary
predicate on positions, and an absent section is `True`:

  standard: `θe → (θs ∧ ((G ψe ∧ φe) → (G ψs ∧ φs)))`
  strict:   `θe → (θs ∧ (ψs W ¬ψe) ∧ ((G ψe ∧ φe) → φs))`

with θe = INITIALLY, θs = PRESET, ψe = REQUIRE, φe = ASSUME, ψs = ASSERT and
φs = GUARANTEE. INITIALLY and PRESET are propositional in the format; the
edges below hold for any predicate there, and the format only rules some
wraps out of the non-edges (a `G` formula cannot sit in either section).

`Edge sem σ τ w` says that moving one conjunct from section σ to section τ,
wrapped in `G` (`box`) or unwrapped from it (`unbox`) on the way, weakens the
specification whatever the other conjuncts are. `edges` lists the table.
-/

namespace Tlsf

abbrev Pred := Nat → Prop

def G (p : Pred) : Pred := fun n => ∀ m, n ≤ m → p m

def W (a b : Pred) : Pred := fun n =>
  (∀ m, n ≤ m → a m) ∨ ∃ k, n ≤ k ∧ b k ∧ ∀ m, n ≤ m → m < k → a m

def conj (p q : Pred) : Pred := fun n => p n ∧ q n

def Entails (p q : Pred) : Prop := ∀ n, p n → q n

def tt : Pred := fun _ => True

structure Spec where
  ie : Pred
  ps : Pred
  rq : Pred
  as : Pred
  ar : Pred
  gu : Pred

inductive Sem where
  | standard
  | strict
  deriving DecidableEq, Repr

def holds : Sem → Spec → Prop
  | .standard, s => s.ie 0 → (s.ps 0 ∧ ((G s.rq 0 ∧ s.as 0) → (G s.ar 0 ∧ s.gu 0)))
  | .strict, s =>
      s.ie 0 → (s.ps 0 ∧ W s.ar (fun n => ¬ s.rq n) 0 ∧ ((G s.rq 0 ∧ s.as 0) → s.gu 0))

inductive Section where
  | initially
  | preset
  | require
  | assume
  | assert
  | guarantee
  deriving DecidableEq, Repr

/-- PRESET, ASSERT and GUARANTEE occur positively, the rest negatively. -/
def Section.guarantee? : Section → Bool
  | .preset | .assert | .guarantee => true
  | _ => false

/-- INITIALLY and PRESET hold propositional formulae alone. -/
def Section.initial? : Section → Bool
  | .initially | .preset => true
  | _ => false

/-- Conjoins `x` into section `σ` of `s`. -/
def add (s : Spec) : Section → Pred → Spec
  | .initially, x => { s with ie := conj s.ie x }
  | .preset, x => { s with ps := conj s.ps x }
  | .require, x => { s with rq := conj s.rq x }
  | .assume, x => { s with as := conj s.as x }
  | .assert, x => { s with ar := conj s.ar x }
  | .guarantee, x => { s with gu := conj s.gu x }

inductive Wrap where
  | none
  | box
  | unbox
  deriving DecidableEq, Repr

/-- The conjunct before the move. -/
def Wrap.src : Wrap → Pred → Pred
  | .unbox, x => G x
  | _, x => x

/-- The conjunct after the move. -/
def Wrap.dst : Wrap → Pred → Pred
  | .box, x => G x
  | _, x => x

def Edge (sem : Sem) (σ τ : Section) (w : Wrap) : Prop :=
  ∀ s x, holds sem (add s σ (w.src x)) → holds sem (add s τ (w.dst x))

/-- The table, as `tlsf_section_table_holds_in_spot` reads it back. -/
def edges : Sem → List (Section × Section × Wrap)
  | .standard =>
      [(.preset, .guarantee, .none), (.assume, .initially, .none),
       (.assert, .guarantee, .box), (.guarantee, .assert, .unbox),
       (.require, .assume, .box), (.assume, .require, .unbox)]
  | .strict =>
      [(.preset, .guarantee, .none), (.assume, .initially, .none),
       (.assert, .guarantee, .box), (.assume, .require, .unbox)]

/-! ## Trace lemmas -/

theorem G_conj {p q : Pred} {n : Nat} : G (conj p q) n ↔ G p n ∧ G q n :=
  ⟨fun h => ⟨fun m hm => (h m hm).1, fun m hm => (h m hm).2⟩,
   fun ⟨hp, hq⟩ m hm => ⟨hp m hm, hq m hm⟩⟩

theorem G_G {p : Pred} {n : Nat} : G (G p) n ↔ G p n :=
  ⟨fun h m hm => h m hm m (Nat.le_refl m),
   fun h _ hm k hk => h k (Nat.le_trans hm hk)⟩

theorem G_mono {p q : Pred} (h : Entails p q) : Entails (G p) (G q) :=
  fun _ hp m hm => h m (hp m hm)

theorem W_mono {a a' b b' : Pred} (ha : Entails a a') (hb : Entails b b') :
    Entails (W a b) (W a' b') := by
  intro n h
  rcases h with h | ⟨k, hk, hbk, ha'⟩
  · exact Or.inl fun m hm => ha m (h m hm)
  · exact Or.inr ⟨k, hk, hb k hbk, fun m hm hmk => ha m (ha' m hm hmk)⟩

/-- Under `G b'`, `a W ¬b'` is `G a`. -/
theorem W_of_G {a b : Pred} {n : Nat} (hb : G b n) (h : W a (fun m => ¬ b m) n) :
    G a n := by
  rcases h with h | ⟨k, hk, hnb, _⟩
  · exact h
  · exact absurd (hb k hk) hnb

/-! ## Polarity: each section is monotone or antitone -/

theorem polarity (sem : Sem) (σ : Section) {x y : Pred} (s : Spec)
    (h : if σ.guarantee? then Entails x y else Entails y x) :
    holds sem (add s σ x) → holds sem (add s σ y) := by
  cases sem <;> cases σ <;> simp only [Section.guarantee?, if_true, if_false,
    Bool.false_eq_true] at h <;> simp only [holds, add, conj] <;> intro H
  -- standard
  · intro ⟨hie, hy⟩; exact H ⟨hie, h 0 hy⟩
  · intro hie; obtain ⟨⟨hps, hx⟩, hr⟩ := H hie; exact ⟨⟨hps, h 0 hx⟩, hr⟩
  · intro hie; obtain ⟨hps, hr⟩ := H hie
    refine ⟨hps, fun ⟨hrq, has⟩ => hr ⟨fun m hm => ⟨(hrq m hm).1, h m (hrq m hm).2⟩, has⟩⟩
  · intro hie; obtain ⟨hps, hr⟩ := H hie
    exact ⟨hps, fun ⟨hrq, has, hy⟩ => hr ⟨hrq, has, h 0 hy⟩⟩
  · intro hie; obtain ⟨hps, hr⟩ := H hie
    refine ⟨hps, fun ha => ?_⟩
    obtain ⟨har, hgu⟩ := hr ha
    exact ⟨fun m hm => ⟨(har m hm).1, h m (har m hm).2⟩, hgu⟩
  · intro hie; obtain ⟨hps, hr⟩ := H hie
    exact ⟨hps, fun ha => ⟨(hr ha).1, (hr ha).2.1, h 0 (hr ha).2.2⟩⟩
  -- strict
  · intro ⟨hie, hy⟩; exact H ⟨hie, h 0 hy⟩
  · intro hie; obtain ⟨⟨hps, hx⟩, hw, hr⟩ := H hie; exact ⟨⟨hps, h 0 hx⟩, hw, hr⟩
  · intro hie; obtain ⟨hps, hw, hr⟩ := H hie
    refine ⟨hps, W_mono (fun _ => id)
      (fun m (hn : ¬ (s.rq m ∧ x m)) (hc : s.rq m ∧ y m) => hn ⟨hc.1, h m hc.2⟩) 0 hw,
      fun ⟨hrq, has⟩ => hr ⟨fun m hm => ⟨(hrq m hm).1, h m (hrq m hm).2⟩, has⟩⟩
  · intro hie; obtain ⟨hps, hw, hr⟩ := H hie
    exact ⟨hps, hw, fun ⟨hrq, has, hy⟩ => hr ⟨hrq, has, h 0 hy⟩⟩
  · intro hie; obtain ⟨hps, hw, hr⟩ := H hie
    exact ⟨hps, W_mono (fun m hc => ⟨hc.1, h m hc.2⟩) (fun _ => id) 0 hw, hr⟩
  · intro hie; obtain ⟨hps, hw, hr⟩ := H hie
    exact ⟨hps, hw, fun ha => ⟨(hr ha).1, h 0 (hr ha).2⟩⟩

/-! ## Each edge of the table is sound -/

section edges
variable (s : Spec) (x : Pred)

theorem std_preset_guarantee :
    holds .standard (add s .preset x) → holds .standard (add s .guarantee x) := by
  simp only [holds, add, conj]; intro H hie; obtain ⟨⟨hps, hx⟩, hr⟩ := H hie
  exact ⟨hps, fun ha => ⟨(hr ha).1, (hr ha).2, hx⟩⟩

theorem std_assume_initially :
    holds .standard (add s .assume x) → holds .standard (add s .initially x) := by
  simp only [holds, add, conj]; intro H ⟨hie, hx⟩; obtain ⟨hps, hr⟩ := H hie
  exact ⟨hps, fun ⟨hrq, has⟩ => hr ⟨hrq, has, hx⟩⟩

theorem std_assert_guarantee :
    holds .standard (add s .assert x) → holds .standard (add s .guarantee (G x)) := by
  simp only [holds, add]; intro H hie; obtain ⟨hps, hr⟩ := H hie
  refine ⟨hps, fun ha => ?_⟩
  have := G_conj.mp (hr ha).1
  exact ⟨this.1, (hr ha).2, this.2⟩

theorem std_guarantee_assert :
    holds .standard (add s .guarantee (G x)) → holds .standard (add s .assert x) := by
  simp only [holds, add]; intro H hie; obtain ⟨hps, hr⟩ := H hie
  exact ⟨hps, fun ha => ⟨G_conj.mpr ⟨(hr ha).1, (hr ha).2.2⟩, (hr ha).2.1⟩⟩

theorem std_require_assume :
    holds .standard (add s .require x) → holds .standard (add s .assume (G x)) := by
  simp only [holds, add]; intro H hie; obtain ⟨hps, hr⟩ := H hie
  exact ⟨hps, fun ⟨hrq, has, hx⟩ => hr ⟨G_conj.mpr ⟨hrq, hx⟩, has⟩⟩

theorem std_assume_require :
    holds .standard (add s .assume (G x)) → holds .standard (add s .require x) := by
  simp only [holds, add]; intro H hie; obtain ⟨hps, hr⟩ := H hie
  exact ⟨hps, fun ⟨hrq, has⟩ => hr ⟨(G_conj.mp hrq).1, has, (G_conj.mp hrq).2⟩⟩

theorem strict_preset_guarantee :
    holds .strict (add s .preset x) → holds .strict (add s .guarantee x) := by
  simp only [holds, add, conj]; intro H hie; obtain ⟨⟨hps, hx⟩, hw, hr⟩ := H hie
  exact ⟨hps, hw, fun ha => ⟨hr ha, hx⟩⟩

theorem strict_assume_initially :
    holds .strict (add s .assume x) → holds .strict (add s .initially x) := by
  simp only [holds, add, conj]; intro H ⟨hie, hx⟩; obtain ⟨hps, hw, hr⟩ := H hie
  exact ⟨hps, hw, fun ⟨hrq, has⟩ => hr ⟨hrq, has, hx⟩⟩

theorem strict_assert_guarantee :
    holds .strict (add s .assert x) → holds .strict (add s .guarantee (G x)) := by
  simp only [holds, add]; intro H hie; obtain ⟨hps, hw, hr⟩ := H hie
  refine ⟨hps, W_mono (fun _ h => h.1) (fun _ => id) 0 hw,
    fun ⟨hrq, has⟩ => ⟨hr ⟨hrq, has⟩, fun m hm => (W_of_G hrq hw m hm).2⟩⟩

theorem strict_assume_require :
    holds .strict (add s .assume (G x)) → holds .strict (add s .require x) := by
  simp only [holds, add]; intro H hie; obtain ⟨hps, hw, hr⟩ := H hie
  refine ⟨hps, W_mono (fun _ => id)
    (fun m (hn : ¬ s.rq m) (hc : conj s.rq x m) => hn hc.1) 0 hw,
    fun ⟨hrq, has⟩ => hr ⟨(G_conj.mp hrq).1, has, (G_conj.mp hrq).2⟩⟩

end edges

theorem edges_sound (sem : Sem) (σ τ : Section) (w : Wrap)
    (h : (σ, τ, w) ∈ edges sem) : Edge sem σ τ w := by
  intro s x
  cases sem <;> simp only [edges, List.mem_cons, Prod.mk.injEq,
    List.not_mem_nil, or_false] at h
  · rcases h with ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩ |
      ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩
    · exact std_preset_guarantee s x
    · exact std_assume_initially s x
    · exact std_assert_guarantee s x
    · exact std_guarantee_assert s x
    · exact std_require_assume s x
    · exact std_assume_require s x
  · rcases h with ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩ |
      ⟨rfl, rfl, rfl⟩
    · exact strict_preset_guarantee s x
    · exact strict_assume_initially s x
    · exact strict_assert_guarantee s x
    · exact strict_assume_require s x

/-! ## The slot rule

`slotRule sem σ f τ g` holds when one slot (σ, f) is proved to make a
specification at least as strong as the slot (τ, g) in its place, with
`Entails` standing for a sound formula implication such as Spot's syntactic
implication. The same
section compares the formulae along the section's polarity; a table edge
compares them through its wrap.
-/

/-- The formula condition for moving along edge `w` between `f` and `g`, on
the guarantee side (`pos`) or the assumption side. -/
def cond (pos : Bool) (w : Wrap) (f g : Pred) : Prop :=
  match pos, w with
  | true, .none => Entails f g
  | true, .box => Entails (G f) g
  | true, .unbox => Entails f (G g)
  | false, .none => Entails g f
  | false, .box => Entails g (G f)
  | false, .unbox => Entails (G g) f

def slotRule (sem : Sem) (σ : Section) (f : Pred) (τ : Section) (g : Pred) : Prop :=
  (σ = τ ∧ (if σ.guarantee? then Entails f g else Entails g f)) ∨
  ∃ w, (σ, τ, w) ∈ edges sem ∧ cond σ.guarantee? w f g

theorem edges_same_side (sem : Sem) (σ τ : Section) (w : Wrap)
    (h : (σ, τ, w) ∈ edges sem) : σ.guarantee? = τ.guarantee? := by
  cases sem <;> simp only [edges, List.mem_cons, Prod.mk.injEq,
    List.not_mem_nil, or_false] at h
  · rcases h with ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩ |
      ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩ <;> rfl
  · rcases h with ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩ |
      ⟨rfl, rfl, rfl⟩ <;> rfl

theorem polarity_pos (sem : Sem) {σ : Section} (hσ : σ.guarantee? = true)
    {x y : Pred} (s : Spec) (h : Entails x y) :
    holds sem (add s σ x) → holds sem (add s σ y) :=
  polarity sem σ s (by simp [hσ, h])

theorem polarity_neg (sem : Sem) {σ : Section} (hσ : σ.guarantee? = false)
    {x y : Pred} (s : Spec) (h : Entails y x) :
    holds sem (add s σ x) → holds sem (add s σ y) :=
  polarity sem σ s (by simp [hσ, h])

theorem slotRule_sound (sem : Sem) (σ τ : Section) (f g : Pred)
    (h : slotRule sem σ f τ g) (s : Spec) :
    holds sem (add s σ f) → holds sem (add s τ g) := by
  rcases h with ⟨rfl, hfg⟩ | ⟨w, hw, hc⟩
  · exact polarity sem σ s hfg
  have hside := edges_same_side sem σ τ w hw
  have he := edges_sound sem σ τ w hw s
  intro H
  cases hpos : σ.guarantee? with
  | false =>
    have hτ : τ.guarantee? = false := hside ▸ hpos
    rw [hpos] at hc
    cases w with
    | none => exact polarity_neg sem hτ s hc (he f H)
    | box => exact polarity_neg sem hτ s hc (he f H)
    | unbox => exact he g (polarity_neg sem hpos s hc H)
  | true =>
    have hτ : τ.guarantee? = true := hside ▸ hpos
    rw [hpos] at hc
    cases w with
    | none => exact polarity_pos sem hτ s hc (he f H)
    | box => exact polarity_pos sem hτ s hc (he f H)
    | unbox => exact he g (polarity_pos sem hpos s hc H)

end Tlsf
