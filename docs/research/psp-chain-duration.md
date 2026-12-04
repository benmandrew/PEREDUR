# The PSP chain and duration patterns

Research report, 2026-12-04, from the handoff `docs/handoffs/2026-12-04_14-32-51_psp-chain-and-duration-patterns.md`. It asks whether the PSP front end can represent the patterns that `docs/dev/psp.md` ("What the language leaves out") excludes: the *chain patterns* of Dwyer et al. (ICSE 1999) and the *duration patterns* of Konrad and Cheng (ICSE 2005). The probabilistic patterns stay out of scope. Every measurement below comes from `scripts/psp_chain_duration.py`, run as `PEREDUR_SPOT_BIN_DIR=~/usr/bin python3 scripts/psp_chain_duration.py`. It decides 25,628 implications over 190 requirements with `ltlfilt` from Spot 2.15.1, in 1.4 s of wall time, at counts 1 to 4 as the checked-in fixture uses. It reuses the bodies, wrappers and order code of `scripts/psp_field_orders.py` and leaves `docs/dev/psp-orders.json` untouched. Nothing in the engine, the lowering or `docs/dev/psp.md` was changed.

## Verdict

Both groups fit the body-and-wrapper lowering and its orders. Every chain pattern lowers as a body over a boundary B, inside the five wrappers the engine already uses, once each inner eventuality is cut at B. The duration patterns have published MTL templates for all five scopes, and with a constant bound they expand into `X` chains as the bounded patterns do. The lowering adopts those templates as published. Across the new patterns the three pattern-order classes keep their membership, and the scope order keeps its four cells. Of 737 implications that change both pattern and scope, 0 are joint steps.

Response chain 2-1 needs a decision before any C++ work: it has no order edge to response in either direction, and its T field has no polarity in any scope. Under a boundary, the published minimum-duration template does not let R cut a stretch of P. That places minimum duration in the response cell of the scope order, where a right-open body would have joined absence and universality. The report keeps the published template and records the right-open body for comparison. The measurements contradict four of the six reasons that `docs/dev/psp.md:15-21` gives for the exclusion, and a fifth is now out of date ("Against the stated reasons").

## 1. The patterns and their fields

The chain patterns read a third proposition T. The *constrained chain* also reads a fourth, Z, which must not hold between S and T. The field roles below follow the base patterns: S is the cause in precedence, and P is the trigger in response. With these roles, a chain pattern and the base pattern it refines are ordered over the same atoms. Dwyer's letters map to them as the table shows (`DWYER_RENAMING` in the script).

| Name here | Reading | Dwyer's name | Dwyer's letters |
|---|---|---|---|
| precedence chain 2-1 | S and then T precede P | precedence chain, 2 cause 1 effect | same |
| precedence chain 1-2 | S precedes P followed by T | precedence chain, 1 cause 2 effect | P → s, S → p |
| response chain 1-2 | P is answered by S and then T | response chain, 1 stimulus 2 response | same |
| response chain 2-1 | P followed by T is answered by S | response chain, 2 stimulus 1 response | S → p, P → s |
| constrained chain | P is answered by S and then T, with no Z from S to T | constrained chain | same |

The duration patterns read P alone and carry a count t. *Minimum duration* t says that once P becomes true, it holds for at least t time units. *Maximum duration* t says that once P becomes true, it holds for less than t time units. Both read P on its *rising edge*, a point where P holds after a point where it does not.

## 2. Chain lowerings

The bodies are written in the conventions of the existing lowering. With no boundary the body is read over the whole trace. Under a boundary B the point where B holds is outside the scope, so every eventuality inside the body is strict: `!B U (x & !B)`.

| Pattern | No boundary | Boundary B |
|---|---|---|
| precedence chain 2-1 | `!P W (S & !P & X(!P W T))` | `!P W (B \| (S & !P & X(!P W (T \| B))))` |
| precedence chain 1-2 | `!(P & X F T) W S` | `!(P & !B & X(!B U (T & !B))) W (S \| B)` |
| response chain 1-2 | `G(P -> F(S & X F T))` | `(P -> (!B U (S & !B & X(!B U (T & !B))))) W B` |
| response chain 2-1 | `G((P & X F T) -> X F(T & F S))` | `((P & X(!B U (T & !B))) -> X(!B U (T & !B & (!B U (S & !B))))) W B` |
| constrained chain | `G(P -> F(S & !Z & X(!Z U T)))` | `(P -> (!B U (S & !B & !Z & X((!B & !Z) U (T & !B))))) W B` |

The wrappers are the five of `src/psp/lowering.cpp`, unchanged. A chain therefore factors into one body over a boundary in the same way as response, and the body needs no second boundary-relative part.

### Against the Dwyer table

The script checks each body, inside its wrapper, against the 25 chain rows of the Dwyer web table (`psp-literature.md:74-110` in the paper repository). For each row that is not equivalent, `ltl2tgba --stats=%w` gives a separating word.

| Pattern | globally | before | after | between | after-until |
|---|---|---|---|---|---|
| precedence chain 2-1 | equivalent | equivalent | equivalent | equivalent | equivalent |
| precedence chain 1-2 | equivalent | equivalent | equivalent | equivalent | equivalent |
| response chain 1-2 | equivalent | stronger | weaker (typo) | stronger | incomparable (typo) |
| response chain 2-1 | equivalent | incomparable | equivalent | incomparable | incomparable |
| constrained chain | equivalent | stronger | weaker (typo) | stronger | incomparable (typo) |

So 14 of the 25 rows are equivalent. Each other row differs for one of three reasons.

- **A missing F.** The published after-Q rows of response chain 1-2 and the constrained chain read `P -> (S & o<>T)`, which asks for S at the same point as P. The G part of their after-until rows has the same omission. With the F restored, both after-Q rows are equivalent, and both after-until rows become strictly weaker than the lowering. The word `p & q & !s; cycle{p & s & t}` separates the published after-Q row from the lowering.
- **A chain that ends on R.** The rows write the last link as `!R U T`, so T may fall on the point where R holds, which is outside the scope. The lowering asks for `T & !R`, as the base response row asks for `S & !R`. The word `p & !r & s; cycle{r & t}` satisfies the before row of response chain 1-2 and fails the lowering. This makes the lowering strictly stronger under before and between. It also accounts for the after-until rows once their F is restored, where the row's escape `R | G(...)` lets the response run past R.
- **Response chain 2-1 reads R twice.** The rows let the trigger's T fall on R, and they leave the final `F P` uncut, so the response may come after R. The lowering cuts both. Each change goes in the opposite direction, which leaves the rows incomparable with the lowering. The word `p & !r; !p & !r & !s & t; cycle{r & s}` satisfies the before row only, and `p & !r; cycle{r & !s & t}` satisfies the lowering only.

Each difference is a typo or a row that breaks the right-open convention of the base rows. The two precedence chains match all ten of their rows, including after Q, where the chain rows open at the first Q (`G(!Q) | (!Q U (Q & ...))`). The published after-Q row of precedence chain 2-1 also needs parentheses to parse as intended: as printed, `Q & <>P -> ...` binds as `(Q & <>P) -> ...`.

## 3. Duration lowerings

The wikidot catalogue of Autili et al. gives MTL templates for both patterns in all five scopes ([minimum duration](http://ps-patterns.wikidot.com/minimum-duration), [maximum duration](http://ps-patterns.wikidot.com/maximum-duration)), and credits them to Konrad and Cheng. The ICSE 2005 paper itself gives prose only. Globally, the templates read:

- minimum duration: `G(P | (!P W G[0,t] P))`
- maximum duration: `G(P | (!P W (P & F[0,t] !P)))`

Under a boundary the two templates differ. In minimum duration the stretch must hold as `G[0,t](P & !R)`, so R may not arrive within t points of a rising edge. In maximum duration the stretch must end as `F[0,t](!P | R)`, so R may cut it. The lowering follows both templates. The script also measures a right-open minimum duration, which cuts the stretch at R, for comparison only.

| Body | Boundary B |
|---|---|
| minimum duration, published (`min-duration`) | `(P \| (!P W (B \| G[0,t](P & !B)))) W B` |
| minimum duration, right-open (`min-duration-cut`), not adopted | `(P \| (!P W (B \| AND_{j<=t} (X^j P \| OR_{i<=j} X^i B)))) W B` |
| maximum duration, published | `(P \| (!P W (B \| (P & F[0,t](!P \| B))))) W B` |

The right-open stretch is the one bounded invariance uses ("Lowering" in `docs/dev/psp.md`). Each bounded operator expands into an `X` chain. The published minimum and maximum duration bodies, inside the engine's wrappers, are equivalent to the wikidot rows in all 40 cases (two patterns, five scopes, counts 1 to 4). The unbounded bodies are also equivalent to the rising-edge forms `G((!P & X P) -> X G[0,t] P)` and `G((!P & X P) -> X(P & F[0,t] !P))` at each count.

### Rising edges, the boundary and the count

**Rising edges.** Each template reads a point as `P | (!P W ...)`, so a point where P holds is discharged at once, and an obligation starts only after a point where P fails. P at the scope's first point is therefore not a rising edge. The word `p; cycle{!p}` satisfies minimum duration 1, and `!p; p; cycle{!p}` fails it.

**The boundary.** The published minimum-duration body forbids R within t points of a rising edge, so a stretch of P that R would cut short violates the requirement. The right-open body is strictly weaker under before, between and after-until, and equivalent under globally and after, at counts 1 to 4. Against it, the published body costs two things. Minimum duration falls into the response cell of the scope order, which keeps 2 of the invariant cell's 7 edges (globally ⇒ after and after-until ⇒ between). R also has no polarity under after-until, where the right-open body makes it monotone.

**The count.** Time is discrete, and a stretch of k points where P holds lasts k − 1 time units, from its first point to its last. Minimum duration t puts `G[0,t] P` at the rising edge, so P holds at offsets 0 to t: at least t + 1 points, or at least t units. Maximum duration t puts `P & F[0,t] !P` there, so P fails by offset t: at most t points, or fewer than t units. Both templates therefore match their prose exactly, and bounded invariance counts the same way, since `G[0,n]` also covers n + 1 points. Minimum t and maximum t together admit no rising edge, because "at least t" and "less than t" exclude each other: `ltlfilt` finds the conjunction with `F(!p & X p)` unsatisfiable at t = 1 to 4. Count 0 stays refused, as for the bounded patterns: minimum duration 0 is equivalent to `true`, and maximum duration 0 is equivalent to `G(!p -> G !p)`.

## 4. Orders

The measured set has 38 patterns: the 5 unbounded base patterns, the 4 bounded base patterns at counts 1 to 4, the 5 chain patterns, and the 3 duration bodies at counts 1 to 4. Under 5 scopes that makes 190 nodes. The orders below use the published minimum duration, and the right-open body appears only where it is compared.

**Pattern order.** The three classes are unchanged: {globally, after}, {between, after-until} and {before}. The classes have 140, 118 and 117 edges, against the 99, 81 and 80 of the base patterns alone in `docs/dev/psp.md`. The covering edges that touch a new pattern are the same in all three classes, except for one edge into response chain 2-1.

| Covering edge | Classes |
|---|---|
| precedence chain 2-1 ⇒ precedence | all |
| precedence ⇒ precedence chain 1-2 | all |
| response chain 1-2 ⇒ response | all |
| constrained chain ⇒ response chain 1-2 | all |
| absence ⇒ precedence chain 2-1, constrained chain, response chain 2-1 | all |
| absence ⇒ minimum duration 4 (the highest count measured), maximum duration 1 | all |
| minimum duration t+1 ⇒ minimum duration t | all |
| maximum duration t ⇒ maximum duration t+1 | all |
| bounded recurrence 4 (the highest count measured) ⇒ response chain 2-1 | globally, after |
| universality ⇒ response chain 2-1 | before, between, after-until |

Response chain 2-1 is the only new pattern with no edge to or from the pattern it is named after. Response ⇒ response chain 2-1 and its converse both fail in every scope. Under Dwyer's reading, P followed by T asks for *some* later T followed by S. Response guarantees an S after P, but not one after any T. Each duration count chain is strict in every scope: minimum duration strengthens as t grows, and maximum duration weakens.

**Scope order.** The four cells keep their edges, and the new patterns join them as follows.

| Cell | New members |
|---|---|
| invariant | maximum duration |
| existence | none |
| precedence | precedence chain 2-1, precedence chain 1-2 |
| response | response chain 1-2, response chain 2-1, constrained chain, minimum duration |

**Polarity.** Each new pattern has the same polarities at every count from 1 to 4. The `+` marks a monotone field, `−` an antitone one, and `·` a field with no polarity.

| Pattern | globally | before | after | between | after-until |
|---|---|---|---|---|---|
| precedence chain 2-1 | P− S+ T+ | P− S+ T+ R· | P− S+ T+ Q· | P− S+ T+ Q− R· | P− S+ T+ Q− R+ |
| precedence chain 1-2 | P− S+ T− | P− S+ T− R· | P− S+ T− Q· | P− S+ T− Q− R· | P− S+ T− Q− R+ |
| response chain 1-2 | P− S+ T+ | P− S+ T+ R· | P− S+ T+ Q− | P− S+ T+ Q− R· | P− S+ T+ Q− R· |
| response chain 2-1 | P− S+ T· | P− S+ T· R· | P− S+ T· Q− | P− S+ T· Q− R· | P− S+ T· Q− R· |
| constrained chain | P− S+ T+ Z− | P− S+ T+ Z− R· | P− S+ T+ Z− Q− | P− S+ T+ Z− Q− R· | P− S+ T+ Z− Q− R· |
| minimum duration | P· | P· R· | P· Q− | P· Q− R· | P· Q− R· |
| maximum duration | P· | P· R· | P· Q− | P· Q− R· | P· Q− R+ |
| minimum duration, right-open (not adopted) | P· | P· R· | P· Q− | P· Q− R· | P· Q− R+ |

The chains' Q and R columns copy those of the base pattern each refines. T is antitone in precedence chain 1-2, where it sits in the forbidden antecedent, and has no polarity in response chain 2-1, where it sits on both sides of the implication. P has no polarity in either duration pattern, as in bounded existence: a stronger P can create a rising edge or split a stretch.

**Joint steps.** 737 implications change both the pattern and the scope. Each is reached through a single intermediate node, so there are 0 joint steps. With the right-open minimum duration in its place there are 767, again with 0 joint steps. As in `docs/dev/psp.md`, this covers the pattern and scope fields. For the nine current patterns, the `psp_requirement_implies_sweep` suite also checks steps that move a formula field, and finds no missed pair. For the new patterns that check was not run.

## 5. Cost

The engine's PSP code is 5,145 lines (`src/psp/`, `include/psp/`), and the Lean model is 2,082 lines (`proofs/Psp/`, `proofs/PspLowering.lean`, `proofs/PspOrders.lean`). The engine came in as one commit (#282), so no earlier pattern addition gives a measured cost. As a proxy, bounded recurrence, the last pattern added, is named in 19 files across `src/`, `include/`, `test/`, `proofs/`, `scripts/` and `schemas/`. Each new pattern touches the same 19, and so does each of these steps:

- the pattern variant and its count in `include/psp/requirement.hpp`, the body in `src/psp/lowering.cpp`, and the same body in `scripts/psp_field_orders.py`, followed by regenerating `docs/dev/psp-orders.json` and rerunning both Lean check scripts;
- the transcribed tables in `src/psp/implication.cpp`, the file format and `schemas/psp-specification.schema.json`, and the structured English of `psp::Requirement::to_string`;
- the Lean model, where `Pat` gains a constructor and the exactness proof gains a separation lemma per new pattern and class (`sepU_*`, `sepB_*` in `proofs/Psp/Exact.lean`, 9 of each today).

**Duration patterns.** These are the cheaper group. They read one existing field, P, and carry a count, as bounded existence does, so the field set, the mutation arms and crossover need no change. Each duration body is linear in its count, so the count cap of 64 applies unchanged. The Lean exactness proofs at every count need an induction on t for each count chain, as the four bounded patterns have.

**Chain patterns.** These cost more, because T (and Z for the constrained chain) is a new formula field. `psp::RequirementField` grows from 6 fields to 7, or 8 with Z, and the one-field search in `src/psp/implication.cpp` grows from 2^6 = 64 visited-field states to 128 or 256. Every place that iterates over the fields needs the new ones: the `[psp]` mutation arms, which need `p_t` and `p_z` keys in `k_config_keys`, a regenerated config schema and pins in `golden_config()`; crossover; the syntactic similarity; seeding; and the file format. In the Lean model, `lower`, `body` and `Implies` quantify over P, S, Q and R, and each would gain T and Z. Response chain 2-1 adds a pattern with no polarity in T and no order edge to its base pattern, so it costs the same and gives the search less to work with than the other four.

## Against the stated reasons

`docs/dev/psp.md:15-21` gives these reasons for leaving the two groups out. The user may want to correct the ones the measurements contradict.

| Stated reason | Finding |
|---|---|
| The chains "do not factor into one body over a boundary" | Contradicted. All five chains lower as one body over B inside the existing wrappers. 14 of the 25 web rows are equivalent, and the other 11 differ by a typo or by a T or P that the row lets fall on R. |
| "The body-and-wrapper lowering and its orders do not apply to them" | Contradicted. They join the three pattern-order classes and the four scope-order cells without changing them. |
| The duration patterns "exist only in metric temporal logic" | Contradicted as a limit. The MTL templates use discrete time and constant bounds, and their `X`-chain expansions are equivalent to the wikidot rows in all 40 cases. |
| "They read P on its rising edge" | True. The templates define the edge, and it costs P its polarity, as in bounded existence. |
| "No order was measured for them" | Now measured: strict count chains, absence ⇒ each, maximum duration in the invariant cell and minimum duration in the response cell. |
| They "could bring joint steps" | Contradicted for the pattern and scope fields: 0 of 737. |
| The probabilistic patterns need probabilistic model checking | Unchanged, and not examined. |

## Limits of these measurements

- Counts run from 1 to 4, as in the checked-in fixture. The Lean proofs of the current patterns cover every count, and no proof covers the new ones.
- `ltlfilt` decided every query alone. black, the second solver of `scripts/psp_field_orders.py`, was not run, because the worktree has no build that configures it.
- Polarity is measured by uniform substitution (`f & fx` against `f`), as `scripts/psp_field_orders.py` does, so a missing polarity is measured at these counts and not proved.
- The field roles are a choice. They put each chain beside the base pattern it refines. Under Dwyer's letters, precedence chain 1-2 and response chain 2-1 would compare with precedence and response over swapped fields, and the measured edges to them would not apply.
- No public corpus uses either group (`psp-corpora.md:33` in the paper repository), so an evaluation would rely on hand-written or seeded subjects.

What kept the chain patterns out was a set of published rows that break their own scope convention. The duration templates need no such repair, and following them costs minimum duration a smaller scope order.
