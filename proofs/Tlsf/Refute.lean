import Tlsf.Sections

/-!
# TLSF section order: the non-edges

Each ordered pair of distinct sections on one side that the table leaves
without an edge (`nonEdges`), refuted for every wrap the format allows, by a
context and a formula: no `G` formula may sit in INITIALLY or PRESET, so a wrap
that would put one there is left out. With the edges in `edges`, this covers
every ordered pair of distinct same-side sections at the identity wrap, and
every wrap of every pair without an edge.

The refutations of `(guarantee, preset)` and `(initially, assume)`, and under
strict semantics of `(guarantee, assert)` and `(require, assume)`, are the
converses of edges, so those edges are strict. Under standard semantics the
table has edges both ways between ASSERT and GUARANTEE and between REQUIRE and
ASSUME, so those sections are equivalent through the wrap.

`assume_initially_equiv` proves that ASSUME θ and INITIALLY θ are equivalent
under standard semantics when PRESET is empty, and `strict_needs_assert` that
strict semantics also needs ASSERT empty.
-/

namespace Tlsf

def ff : Pred := fun _ => False

def at0 : Pred := fun n => n = 0

/-- A context: INITIALLY true, and the given sections. -/
def ctx (ps rq as ar gu : Pred) : Spec := { ie := tt, ps, rq, as, ar, gu }

theorem refute {sem : Sem} {σ τ : Section} {w : Wrap} (s : Spec) (x : Pred)
    (h : holds sem (add s σ (w.src x))) (hn : ¬ holds sem (add s τ (w.dst x))) :
    ¬ Edge sem σ τ w :=
  fun e => hn (e s x h)

macro "settle" : tactic => `(tactic| ((simp [holds, add, conj, ctx, tt, ff, at0,
  Wrap.src, Wrap.dst, G, W]) <;> (first
    | done
    | exact ⟨1, by decide⟩
    | exact ⟨0, 1, Nat.zero_le _, by decide⟩
    | exact ⟨0, 0, Nat.le_refl 0⟩
    | exact ⟨0, fun m => Nat.zero_le m⟩
    | exact ⟨0, ⟨0, Nat.le_refl 0⟩, fun m => Nat.zero_le m⟩
    | exact Or.inr ⟨0, fun m h => absurd h (Nat.not_lt_zero m)⟩)))

/-- The pairs with no edge, and the wraps the format allows for each. -/
def stdNonEdges : List (Section × Section × Wrap) :=
      [(.preset, .assert, .none), (.preset, .assert, .box),
       (.assert, .preset, .none), (.assert, .preset, .unbox),
       (.guarantee, .preset, .none), (.guarantee, .preset, .unbox),
       (.initially, .require, .none), (.initially, .require, .box),
       (.require, .initially, .none), (.require, .initially, .unbox),
       (.initially, .assume, .none), (.initially, .assume, .box)]

def nonEdges : Sem → List (Section × Section × Wrap)
  | .standard => stdNonEdges
  | .strict =>
      stdNonEdges ++
      [(.guarantee, .assert, .none), (.guarantee, .assert, .box),
       (.guarantee, .assert, .unbox),
       (.require, .assume, .none), (.require, .assume, .box),
       (.require, .assume, .unbox)]

section
variable (sem : Sem)

/-- PRESET is unconditional, ASSERT is read at every position. -/
theorem preset_assert (w : Wrap) (hw : w ≠ .unbox) : ¬ Edge sem .preset .assert w := by
  cases w <;> simp only [ne_eq, not_true_eq_false] at hw <;> cases sem <;>
    refine refute (ctx tt tt tt tt tt) at0 ?_ ?_ <;> settle

/-- ASSERT is excused once REQUIRE fails, PRESET never is. -/
theorem assert_preset (w : Wrap) (hw : w ≠ .box) : ¬ Edge sem .assert .preset w := by
  cases w <;> simp only [ne_eq, not_true_eq_false] at hw <;> cases sem <;>
    refine refute (ctx tt ff ff tt tt) ff ?_ ?_ <;> settle

/-- GUARANTEE is excused once ASSUME fails, PRESET never is. -/
theorem guarantee_preset (w : Wrap) (hw : w ≠ .box) :
    ¬ Edge sem .guarantee .preset w := by
  cases w <;> simp only [ne_eq, not_true_eq_false] at hw <;> cases sem <;>
    refine refute (ctx tt tt ff tt tt) ff ?_ ?_ <;> settle

/-- A false INITIALLY excuses everything, a false REQUIRE not PRESET. -/
theorem initially_require (w : Wrap) (hw : w ≠ .unbox) :
    ¬ Edge sem .initially .require w := by
  cases w <;> simp only [ne_eq, not_true_eq_false] at hw <;> cases sem <;>
    refine refute (ctx ff tt tt tt tt) ff ?_ ?_ <;> settle

/-- A REQUIRE that fails later excuses GUARANTEE, an INITIALLY true at 0 does
not. -/
theorem require_initially (w : Wrap) (hw : w ≠ .box) :
    ¬ Edge sem .require .initially w := by
  cases w <;> simp only [ne_eq, not_true_eq_false] at hw <;> cases sem <;>
    refine refute (ctx tt tt tt tt ff) at0 ?_ ?_ <;> settle

/-- A false INITIALLY excuses everything, a false ASSUME not PRESET. -/
theorem initially_assume (w : Wrap) (hw : w ≠ .unbox) :
    ¬ Edge sem .initially .assume w := by
  cases w <;> simp only [ne_eq, not_true_eq_false] at hw <;> cases sem <;>
    refine refute (ctx ff tt tt tt tt) ff ?_ ?_ <;> settle

end

/-- Strict: ASSERT is read while REQUIRE holds, whatever ASSUME says. -/
theorem strict_guarantee_assert (w : Wrap) : ¬ Edge .strict .guarantee .assert w := by
  cases w <;> refine refute (ctx tt tt ff tt tt) ff ?_ ?_ <;> settle

/-- Strict: a REQUIRE conjunct also releases ASSERT, an ASSUME one does not. -/
theorem strict_require_assume (w : Wrap) : ¬ Edge .strict .require .assume w := by
  cases w <;> refine refute (ctx tt tt tt ff tt) ff ?_ ?_ <;> settle

/-- Every listed non-edge is refuted. -/
theorem nonEdges_refuted (sem : Sem) (σ τ : Section) (w : Wrap)
    (h : (σ, τ, w) ∈ nonEdges sem) : ¬ Edge sem σ τ w := by
  have std : ∀ sem', (σ, τ, w) ∈ nonEdges .standard → ¬ Edge sem' σ τ w := by
    intro sem' h
    simp only [nonEdges, stdNonEdges, List.mem_cons, Prod.mk.injEq, List.not_mem_nil,
      or_false] at h
    rcases h with ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩ |
      ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩ |
      ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩ |
      ⟨rfl, rfl, rfl⟩
    · exact preset_assert sem' _ (by decide)
    · exact preset_assert sem' _ (by decide)
    · exact assert_preset sem' _ (by decide)
    · exact assert_preset sem' _ (by decide)
    · exact guarantee_preset sem' _ (by decide)
    · exact guarantee_preset sem' _ (by decide)
    · exact initially_require sem' _ (by decide)
    · exact initially_require sem' _ (by decide)
    · exact require_initially sem' _ (by decide)
    · exact require_initially sem' _ (by decide)
    · exact initially_assume sem' _ (by decide)
    · exact initially_assume sem' _ (by decide)
  cases sem
  · exact std _ h
  · simp only [nonEdges, List.mem_append] at h
    rcases h with h | h
    · exact std _ h
    simp only [List.mem_cons, Prod.mk.injEq, List.not_mem_nil, or_false] at h
    rcases h with ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩ |
      ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩ | ⟨rfl, rfl, rfl⟩
    all_goals first
      | exact strict_guarantee_assert _
      | exact strict_require_assume _

/-- The table and the non-edges cover every ordered pair of distinct sections on
one side at the identity wrap, and never overlap. -/
theorem covers (sem : Sem) (σ τ : Section) (hne : σ ≠ τ)
    (hside : σ.guarantee? = τ.guarantee?) :
    ((σ, τ, Wrap.none) ∈ edges sem ∨ (σ, τ, Wrap.none) ∈ nonEdges sem ∨
      ∃ w, w ≠ .none ∧ (σ, τ, w) ∈ edges sem) := by
  cases sem <;> cases σ <;> cases τ <;> simp_all [edges, nonEdges, stdNonEdges, Section.guarantee?]

/-! ## The equivalence remark -/

theorem assume_initially_equiv (s : Spec) (x : Pred) (hps : ∀ n, s.ps n) :
    holds .standard (add s .initially x) → holds .standard (add s .assume x) := by
  simp only [holds, add, conj]
  intro H hie
  refine ⟨hps 0, fun ⟨hrq, has, hx⟩ => ((H ⟨hie, hx⟩).2 ⟨hrq, has⟩)⟩

theorem strict_needs_assert :
    ¬ ∀ (s : Spec) (x : Pred), (∀ n, s.ps n) →
      holds .strict (add s .initially x) → holds .strict (add s .assume x) := by
  intro h
  have := h (ctx tt tt tt ff tt) ff (fun _ => trivial) (by settle)
  revert this; settle

theorem strict_assume_initially_equiv (s : Spec) (x : Pred) (hps : ∀ n, s.ps n)
    (har : ∀ n, s.ar n) :
    holds .strict (add s .initially x) → holds .strict (add s .assume x) := by
  simp only [holds, add, conj]
  intro H hie
  exact ⟨hps 0, Or.inl fun m _ => har m,
    fun ⟨hrq, has, hx⟩ => (H ⟨hie, hx⟩).2.2 ⟨hrq, has⟩⟩

end Tlsf
