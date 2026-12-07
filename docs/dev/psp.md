# PSP

The front end for Dwyer's *Property Specification Patterns* (PSP), the third specification language beside FRETISH and TLSF. A PSP requirement is a pattern under a scope, and its lowering is a body per pattern inside a wrapper per scope. This file describes the language, its lowering and file format, the operators, and the measurements and proofs behind them.

## Language

A requirement has a pattern, a scope, and up to six propositional formula fields (`include/psp/requirement.hpp`). P is the trigger or forbidden proposition, S the target, Q the scope's opener and R its closer. T is a chain's second element, and Z the constrained chain's forbidden proposition. Each field is present exactly where the pattern or the scope reads it. Q and R are formula fields with polarities of their own, not mode atoms as on FRETISH.

The sixteen patterns are Dwyer's absence, universality, existence, precedence and response, Dwyer's bounded existence ("P becomes true at most k times"), Konrad and Cheng's bounded response, bounded invariance and bounded recurrence ("S holds at least every c ticks"), their minimum and maximum duration ("once P becomes true, it holds for at least, or for less than, t time units"), and Dwyer's five chain patterns (see "The chain patterns"). `Pattern` is a `std::variant`, as `timing::Timing` is. Each bounded pattern and each duration pattern carries a count: k stretches of P for bounded existence, t time units for the two durations, and c ticks for the other three. A count is at least 1 and at most 64 (`psp::k_max_count`). The lowering expands a count into an `X` chain, quadratically for bounded response under a boundary, so a larger count is refused at load. Count 0 is refused too, because there distinct patterns coincide (bounded response 0 and bounded invariance 0 both say `G(P -> S)`).

The five scopes are Dwyer's: globally, before R, after Q, between Q and R, and after Q until R (`PspScopeKind`). `psp::Requirement::to_string` prints a requirement in Konrad and Cheng's *structured English* ("After start until stop, it is always the case that if req holds, then grant holds after at most 1 time units.").

A requirement can instead be a `fixed` raw-LTL formula (`m_fixed`). A fixed requirement is never weakenable, and its LTL is its whole lowering. It exists so that the non-pattern lines of an imported SYNTECH17 specification survive the import (see "Corpus"). FRETISH has the same entry (`Requirement::m_fixed`, "Key types" in `docs/dev/algorithm.md`).

### What the language leaves out

The probabilistic patterns of the Autili et al. catalogue are left out. Their semantics needs probabilistic model checking, which no tool in the pipeline does.

### The chain patterns

Dwyer's chain patterns extend precedence and response to a sequence of two events. Each reads a third formula field T, and the constrained chain a fourth, Z. The field roles follow the base pattern each one refines: S is the cause in precedence and P the trigger in response.

| Pattern | Says | Refines |
|---|---|---|
| precedence chain 2-1 (`precedence-chain-21`) | S and then T precede each P | precedence |
| precedence chain 1-2 (`precedence-chain-12`) | S precedes each P that T follows | is implied by precedence |
| response chain 1-2 (`response-chain-12`) | each P is followed by S and then T | response |
| response chain 2-1 (`response-chain-21`) | each T followed by P is followed by S after that P | is implied by response |
| constrained chain (`constrained-chain`) | as response chain 1-2, with no Z from S to T | response chain 1-2 |

Response chain 2-1 swaps Dwyer's roles: T is the first stimulus and P the second, so that P is the field response triggers on. `docs/research/psp-chain-duration.md` measured each body against Dwyer's web rows, and `scripts/psp_chain_duration.py` makes those measurements. 14 of the 25 rows are equivalent to the lowering below, and the other 11 differ by a typo or by letting a proposition fall on R.

## Lowering

`requirement_to_ltl` (`src/psp/lowering.cpp`) lowers a requirement as a body over an optional boundary B, inside a wrapper per scope. Globally and after Q read the body with no boundary. Before R, between Q and R, and after Q until R read it with B = R. The body table, with the unbounded form on the left:

| Pattern | No boundary | Boundary B |
|---|---|---|
| absence | `G !P` | `!P W B` |
| universality | `G S` | `S W B` |
| existence | `F S` | `!B U (S & !B)` |
| precedence | `!P W S` | `!P W (S \| B)` |
| response | `G(P -> F S)` | `(P -> (!B U (S & !B))) W B` |
| bounded response n | `G(P -> F[0,n] S)` | `(P -> !B U[0,n] (S & !B)) W B` |
| bounded invariance n | `G(P -> G[0,n] S)` | `(P -> G[0,n] (S & !B)) W B` |
| bounded existence k | `E_k`, with `E_0 = G !P`, `E_k = !P W (P W E_{k-1})` | `E_k`, with `E_0 = !P W B`, `E_k = !P W (B \| (P W (B \| E_{k-1})))` |
| bounded recurrence c | `G F[0,c] S` | `(F[0,c] (S \| B)) W B` |
| minimum duration t | `G(P \| (!P W G[0,t] P))` | `(P \| (!P W (B \| G[0,t] (P & !B)))) W B` |
| maximum duration t | `G(P \| (!P W (P & F[0,t] !P)))` | `(P \| (!P W (B \| (P & F[0,t] (!P \| B))))) W B` |
| precedence chain 2-1 | `!P W (S & !P & X(!P W T))` | `!P W (B \| (S & !P & X(!P W (T \| B))))` |
| precedence chain 1-2 | `!(P & X F T) W S` | `!(P & !B & X(!B U (T & !B))) W (S \| B)` |
| response chain 1-2 | `G(P -> F(S & X F T))` | `(P -> (!B U (S & !B & X(!B U (T & !B))))) W B` |
| response chain 2-1 | `G((T & X F P) -> X F(P & F S))` | `((T & X(!B U (P & !B))) -> X(!B U (P & !B & (!B U (S & !B))))) W B` |
| constrained chain | `G(P -> F(S & !Z & X(!Z U T)))` | `(P -> (!B U (S & !B & !Z & X((!B & !Z) U (T & !B))))) W B` |

The wrappers are those of the research report (`docs/research/psp-suitability.md` in the paper repository, section 3):

| Scope | Wrapper over body b |
|---|---|
| globally | `b(none)` |
| before R | `F R -> b(R)` |
| after Q | `!Q W (Q & b(none))` |
| between Q and R | `G((Q & !R & F R) -> b(R))` |
| after Q until R | `G((Q & !R) -> b(R))` |

Bounded operators are expanded into `X` chains, and every operand of an `X` is parenthesised, which black needs. Atoms are prefixed with `k_atom_prefix` (`iap_`) at load and stripped on output, as on FRETISH.

Three conventions fix the semantics where the literature leaves room.

- **Scopes are closed on the left and open on the right**, as Dwyer defines them. The point where B holds is outside the scope. Every bounded body but one follows this convention, so that the orders keep their edges. The exception is bounded invariance under a boundary, which follows Konrad's thesis (Konrad, PhD thesis, Michigan State University, 2006, Appendix A.5): B cannot cut the invariance short, so S holds and B does not at each of the n + 1 points from P. Universality (`S W B`) therefore does not imply it under a boundary, and the implication rule needs two joint steps through the right-open form (see "Implication rule").
- **After Q opens at the first Q.** The wrapper `!Q W (Q & b(none))` reads the body once, from the first point where Q holds. This follows Dwyer's own definition of the scope and departs from the published precedence-after-Q row (below).
- **Bounded response under a boundary is the strict form**, "S within n and before R" (`!R U[0,n] (S & !R)`), which is Konrad and Cheng's. The research prototype's `F[0,n](S & !B)` let R come between P and S, and so lost `bounded response n => response` at n of 2 or more.

Bounded existence follows the Dwyer web table's alternation of `!P` and `P` stretches, but takes the `Q & !R` guards of the other rows. Bounded recurrence follows "S holds at least every c ticks" ("Bounded recurrence: the body kept" under "Measured orders").

### Against the Dwyer table

`test_psp_lowering_matches_the_dwyer_table` and `test_psp_bounded_existence_matches_the_dwyer_table` (`test/psp/lowering_tests.cpp`) check the lowering against the 30 rows of the Dwyer web table that `docs/dev/psp-orders.json` records under `dwyer`. 29 are equivalent and 1 is pinned as strictly stronger. Of the 25 base rows, 24 are equivalent. The five published bounded-existence rows (k = 2) are each equivalent too, although they keep the old guards (`Q & F R`, or `Q` alone, with no `!R`). The missing `!R` makes no difference, because a body that starts where R holds is true at once.

### Precedence after Q

The published row for precedence after Q is `G(!q) | F(q & (!p W s))`. Its `F(q & ...)` lets *any* Q open the scope, but Dwyer defines after Q as the interval from the first Q. The row is therefore weaker than its own scope definition. The lowering, `!q W (q & (!p W s))`, opens at the first Q, and `ltlfilt` finds it strictly stronger than the row.

The trace `q; p; q; cycle{∅}` separates the two (`counter_trace` in `docs/dev/psp-orders.json`). P occurs after the first Q with no S before it, so the lowering rejects the trace. The row picks the second Q, after which P never occurs, and accepts it. `test_psp_lowering_matches_the_dwyer_table` pins the row as strictly weaker with this counter-trace. For the other four base patterns, reading the body from the first Q or from any Q gives equivalent formulas, so their after-Q rows agree with the lowering.

## File format

A `.psp` file is JSON with the top-level shape of the FRETISH format: `assumptions`, `guarantees`, `in_atoms` and `out_atoms`. `schemas/psp-specification.schema.json` describes it. Each requirement is either a pattern requirement or `{"fixed": "<LTL>"}`. A pattern requirement has these keys:

| Key | Value |
|---|---|
| `pattern` | `absence`, `universality`, `existence`, `precedence`, `response`, `bounded-response`, `bounded-invariance`, `bounded-existence`, `bounded-recurrence`, `min-duration`, `max-duration`, `precedence-chain-21`, `precedence-chain-12`, `response-chain-12`, `response-chain-21` or `constrained-chain` |
| `count` | an integer from 1 to 64, present exactly on the four bounded patterns and the two durations |
| `scope` | `globally` (the default when absent), `before`, `after`, `between` or `afteruntil` |
| `p` | read by absence, precedence, response, bounded response, bounded invariance, bounded existence, the two durations and the five chains |
| `s` | read by every pattern but absence, bounded existence and the two durations |
| `q` | read by after, between and after-until |
| `r` | read by before, between and after-until |
| `t` | read by the five chains |
| `z` | read by the constrained chain |
| `weakenable` | `false` locks the requirement against every edit; absent means `true` |

A formula is propositional, over the declared atoms, with `! & | -> <->` and parentheses. A key that the pattern or scope does not read is an error, as is a missing one that it does. `examples/psp-arbiter/spec.psp` is a small example.

`parse_specification` and `load_specification` (`src/psp/serialisation.cpp`) enforce the schema. They also reject an atom declared in neither list, and screen atom names as every driver does (`src/runner/atom_names.hpp`). `write_specification` writes the format back with the prefix stripped. `SpecFormat<psp::Specification>` and `selects_psp` in `src/spec_format.hpp` route `ltl`, `compare`, `maximal` and `lint-ideals` to it for a `.psp` input. `realize` has its own `.psp` branch. `peredur` reads a `.psp` input by its extension or under `--format psp`, and writes `repair_N.psp` with `repair_N.fitness.json`. `mucs` does not read PSP.

## Measured orders

`scripts/psp_field_orders.py` measures every order below from the lowering and Spot 2.15.1, with black as a second solver, at counts 1 to 4. It writes `docs/dev/psp-orders.json` and exits 1 when a check fails. `src/psp/lowering.cpp` ports the script's lowering, and the `psp_lowering` suite checks the two equivalent at every pattern, scope and count from 1 to 4, reading the `lowering` table of `docs/dev/psp-orders.json` as its fixture; `scripts/test_psp_field_orders.py` checks that table still equals what the script lowers. Dwyer's single proposition is S in universality, existence and bounded recurrence, and P in absence and bounded existence. The two durations read P alone. Each chain cuts its inner eventualities at B, so no element of the chain falls on or after the boundary.

The measured set has 34 patterns (the five unbounded ones, the four bounded and two duration patterns at counts 1 to 4, and the five chains) under 5 scopes, so 170 nodes.

**Pattern order.** The five scopes fall into three classes, each with its own pattern order (`pattern_order_classes`). The JSON lists every edge and the covering edges, which are the moves the pattern mutator makes.

| Class | Scopes | Edges | Covering edges |
|---|---|---|---|
| unbounded | globally, after | 151 | 39 |
| bounded | between, after-until | 125 | 36 |
| before | before | 124 | 35 |

**Scope order.** The 34 patterns fall into four cells, each with its own scope order (`scope_order_cells`). An edge `a => b` means the requirement under scope a implies the same requirement under scope b.

| Cell | Patterns | Edges |
|---|---|---|
| invariant | absence, universality, bounded existence, bounded recurrence, maximum duration | globally ⇒ after ⇒ after-until ⇒ between, after ⇒ between, globally ⇒ before, globally ⇒ after-until, globally ⇒ between |
| existence | existence | after-until ⇒ between |
| precedence | precedence, precedence chain 2-1, precedence chain 1-2 | after-until ⇒ between, globally ⇒ before |
| response | response, bounded response, bounded invariance, minimum duration, response chain 1-2, response chain 2-1, constrained chain | after-until ⇒ between, globally ⇒ after |

**Polarity.** Each formula field is monotone (+, a weaker field gives a weaker requirement), antitone (−) or has no polarity (·) in each pattern and scope (`polarity`). A pattern with a count has the same polarities at every count from 1 to 4.

| Pattern | globally | before | after | between | after-until |
|---|---|---|---|---|---|
| absence | P− | P− R· | P− Q− | P− Q− R· | P− Q− R+ |
| universality | S+ | S+ R· | S+ Q− | S+ Q− R· | S+ Q− R+ |
| existence | S+ | S+ R− | S+ Q· | S+ Q− R· | S+ Q− R· |
| precedence | P− S+ | P− S+ R· | P− S+ Q· | P− S+ Q− R· | P− S+ Q− R+ |
| response | P− S+ | P− S+ R· | P− S+ Q− | P− S+ Q− R· | P− S+ Q− R· |
| bounded response | P− S+ | P− S+ R· | P− S+ Q− | P− S+ Q− R· | P− S+ Q− R· |
| bounded invariance | P− S+ | P− S+ R· | P− S+ Q− | P− S+ Q− R· | P− S+ Q− R· |
| bounded existence | P· | P· R· | P· Q− | P· Q− R· | P· Q− R+ |
| bounded recurrence | S+ | S+ R· | S+ Q− | S+ Q− R· | S+ Q− R+ |
| minimum duration | P· | P· R· | P· Q− | P· Q− R· | P· Q− R· |
| maximum duration | P· | P· R· | P· Q− | P· Q− R· | P· Q− R+ |
| precedence chain 2-1 | P− S+ T+ | P− S+ T+ R· | P− S+ T+ Q· | P− S+ T+ Q− R· | P− S+ T+ Q− R+ |
| precedence chain 1-2 | P− S+ T− | P− S+ T− R· | P− S+ T− Q· | P− S+ T− Q− R· | P− S+ T− Q− R+ |
| response chain 1-2 | P− S+ T+ | P− S+ T+ R· | P− S+ T+ Q− | P− S+ T+ Q− R· | P− S+ T+ Q− R· |
| response chain 2-1 | P· S+ T− | P· S+ T− R· | P· S+ T− Q− | P· S+ T− Q− R· | P· S+ T− Q− R· |
| constrained chain | P− S+ T+ Z− | P− S+ T+ Z− R· | P− S+ T+ Z− Q− | P− S+ T+ Z− Q− R· | P− S+ T+ Z− Q− R· |

**The report reproduced.** With the prototype's bounded bodies (bounded response `F[0,n](S & !B)`, bounded invariance `G[0,n] S | (B R S)`) at counts 1 to 3, the script reproduces section 4 of the report: three pattern-order classes with 41, 36 and 35 edges, four scope-order cells, and 251 implications that change both fields, none of them a joint step.

**What the lowering's bodies change.**

- *Pattern order, on the report's patterns.* There are three classes, as in the report, but with different edges. The strict bounded response keeps `bounded response n => response` under a boundary, which the prototype lost under between and after-until. Bounded invariance loses `universality => bounded invariance n` under every scope with a boundary, as in the prototype, since a B within n points of P breaks it. At counts 1 to 4 the classes have 61, 57 and 56 edges. Before has fewer than between, because there `universality => existence` fails: R at the first point leaves the scope empty.
- *Pattern order, on every pattern.* There are three classes: {globally, after} (119 edges without the chains), {between, after-until} (97) and {before} (96). Bounded invariance and bounded recurrence make the split between the first two. With no boundary, `bounded recurrence c` implies `bounded response n` for n ≥ c, `response` and `existence`. Under a boundary, B discharges the recurrence, so none of these 18 edges holds, and neither do the 4 edges `universality => bounded invariance n`.
- *Scope order.* There are still four cells. Bounded existence and bounded recurrence join the cell of absence and universality. Bounded response and bounded invariance stay with response, as in the report: a B within n points of P breaks bounded invariance under a boundary, so globally implies none of the scopes that R closes.
- *Polarity.* On the report's patterns, 4 cells differ from the report: under after-until, R has no polarity in bounded invariance at counts 1 to 4, where the report has it monotone. More points of R can put one within n points of P and break the requirement, and fewer can lengthen the scope and add obligations. In bounded existence, P has no polarity in any cell, since the count of P stretches is not monotone in P. Its Q and R behave as in absence: Q is antitone wherever it occurs, and R is monotone under after-until and has no polarity under before and between. In bounded recurrence, S is monotone in every cell, and Q and R behave as in bounded existence.
- *Joint steps.* Among the 170 nodes (pattern with count, scope) there are 725 implications that change both fields. 573 of them are reached through a single intermediate node. The other 152 are joint steps, all from bounded invariance under globally or after to bounded response, response, precedence, precedence chain 1-2 or response chain 2-1 under a scope with a boundary. Each passes through the right-open bounded invariance, `(P -> AND_{j<=n} (X^j S | OR_{i<=j} X^i B)) W B`, which the new body implies and which implies the destination: the script checks all 160 such steps and finds that they hold, and that every joint step is one of them. Under after-until, bounded invariance also implies the 32 patterns that it implies there with R weakened, through the same body, although R has no polarity in it. The chains need one more joint step in the implication rule, between fields (see "Implication rule").
- *Count chains.* Under every scope, each pattern with a count is a strict chain in it from 1 to 4: bounded response, bounded existence, bounded recurrence and maximum duration weaken as the count grows, and bounded invariance and minimum duration strengthen. Under every scope, `bounded response n => response`, `absence => bounded existence k`, `universality => bounded recurrence c`, `absence => minimum duration t` and `absence => maximum duration t` hold. `universality => bounded invariance n` and `bounded recurrence c => existence` hold only under globally and after.

**Bounded recurrence: the body kept.** The script also measures a strict body, `(!B U[0,c] (S & !B)) W B`. It keeps the 18 edges under a boundary, so the pattern orders fall back to two classes, and its count chain is also strict. But the strict body forces S at the last point of every scope that B closes: at the point just before B, "S within c and before B" can only be met by S itself. The body in the table under "Lowering" bounds every S-free stretch inside the scope by c, the final stretch included, which is what "S holds at least every c ticks" says. That body therefore stays, and its cost is the third class. The strict body is not lowered anywhere.

**The duration patterns.** Their bodies are Konrad and Cheng's published templates, expanded over a constant count (`docs/research/psp-chain-duration.md`). Both read P on its *rising edge*, a point where P holds after a point where it does not, so P at the first point of a scope starts no stretch. Minimum duration t asks each rising edge to start t + 1 points of P with no B among them. Maximum duration t asks each stretch to end, or to meet B, within t + 1 points. A boundary can therefore cut a minimum-duration stretch short and break the requirement, which places minimum duration in the response cell: globally implies after, and implies none of the scopes that R closes. Maximum duration only gains from an earlier B, and it joins absence in the invariant cell. In both, P has no polarity, since a change to P can create rising edges as well as remove them. Under after-until, R is monotone in maximum duration and has no polarity in minimum duration.

**The chains.** Each chain is a strict edge from or to the base pattern it refines, under every scope: precedence chain 2-1 ⇒ precedence ⇒ precedence chain 1-2, constrained chain ⇒ response chain 1-2 ⇒ response ⇒ response chain 2-1. Absence implies all five, since none of them constrains a trace without P. Universality and bounded invariance imply the two chains that precedence and response imply, bounded response implies response chain 2-1, and bounded recurrence implies it in the unbounded class only. The chains join the precedence and response cells of their base patterns. T is antitone where it is a trigger element (precedence chain 1-2 and response chain 2-1) and monotone elsewhere, and Z is antitone. In response chain 2-1, P has no polarity, because P is both the second stimulus and the point the response follows. Q has no polarity under after for the whole precedence cell, the chains included.

**Second solver.** black agrees with ltlfilt on all 38,448 queries: it proves 472, refutes 35,269, and finds no counter-model up to k = 10 for the other 2,707, which ltlfilt proves. That needs a 120 s time limit per query, the script's default, and a second, deeper pass. At k = 10, black finds no counter-model for 86 implications that ltlfilt refutes. One is globally minimum duration 1 into before bounded existence 4, whose counter-model needs 5 stretches of P of at least 2 points each. The script asks each such query again up to k = 34 with a 600 s limit (`--black-retry-bound`, `--black-retry-timeout`), and black refutes all 86. On the nine patterns before the durations, at the 10 s that `field_orders.py` uses, black left 56 bounded-existence queries at count 4 undecided, and it called two valid ones satisfiable: after-until ⇒ between for bounded existence 4, which holds because the two wrappers differ only by a guard, and the monotone polarity of R there. At 100 s, black finds no counter-model for the first of these.

## Implication rule

`psp::requirement_implies` (`src/psp/implication.cpp`) proves one requirement implies another with no solver, as the FRETISH `requirement_implies` does. It moves one of the eight fields (the pattern with its count, the scope, P, S, Q, R, T and Z) at a time, and every order of the steps is tried (256 states). The pattern moves along `pattern_implies` under the current scope's class, the scope along `scope_implies` in the current pattern's cell, and each formula along its polarity in the current cell (`field_polarity`), decided by `formula_implies`. One step moves two fields, the pattern and T together. Precedence chain 2-1 implies precedence chain 1-2 through precedence, and response chain 1-2 and the constrained chain imply response chain 2-1 through response. Neither base pattern reads T, so the two chains' T values are unrelated, and no order of one-field steps reaches an implication between two unrelated T values. The node measurement cannot see this: it fixes each field at one atom, so both chains read the same T. Two further steps go through the right-open bounded invariance, which the body implies (see "What the lowering's bodies change"). One moves the pattern and the scope together, from bounded invariance under globally or after to a pattern that it implies under a scope with a boundary, where the right-open form moves along the invariant cell (`implies_through_open_invariance`). The other moves the pattern and R together under after-until, from bounded invariance to a pattern that it implies there, with R weakened, since R is monotone in the right-open form (`open_invariance_implies`). A field that one side does not read takes the other side's value, so it never needs a step of its own: each measured edge holds over atoms the two sides need not share, and so under any substitution of formulas for them. The rule extends each count relation from the measured counts 1 to 4 to every count, and the Lean proofs show that extension sound (see "Lean proofs").

A fixed raw-LTL requirement implies another only where the two lower identically. `formula_implies` decides only propositional formulas, so it cannot compare two LTL formulas, and an LTL check would launch a process. `spec_implies_by_rule` and `residual_destination` lift the rule slot by slot as on FRETISH: guarantees covariant, assumptions contravariant, an identical lowering anywhere in the pool or the rule on the entry in the same slot, and a tombstone read as `true`. `psp::spec_implies` (`include/psp/filter.hpp`) keeps the exact query and shortens it with `residual_destination`, as the FRETISH `spec_implies` does, so the rule changes its cost and never its verdict. Under the pair order its overload taking an `ImplicationOrder` asks the two side queries instead, after `uncovered_lowerings` drops each requirement the rule covers on its side. `psp::has_guarantee_valid_under_assumptions` is the `assumption-vacuity` row's PSP check. `OrderedLanguage<psp::Specification>` forwards to these functions.

The `psp_implication` suite re-derives each table with `ltlfilt` at counts 1 to 4, non-edges included: the pattern order under every scope (5,610 pairs), the scope order for every pattern (680), and the polarity of each field in each cell, which must also equal `docs/dev/psp-orders.json`. A further test checks the pattern order at counts 5 and 7 under globally, before and between. `psp_pattern_order_table` and `psp_scope_order_table`, built with the tests, print the two orders for the Lean cross-check.

`test_psp_requirement_implies_is_sound` sends a sample of pairs up to two fields apart to SPOT, and fails on any unsound or missed pair. The opt-in suite `peredur_tests psp_requirement_implies_sweep` widens the pools: 28 patterns (the bounded and duration ones at counts 1 to 3, and the five chains), every scope, and four values for each formula field, one of them an unrelated atom. It pairs every 41st requirement with every requirement up to three fields apart, a field that neither side reads not counting. Of 1,023,409 pairs SPOT finds 26,737 implications, and the rule proves all of them and no others: 3,354 of 3,354 at one field apart (16,974 pairs), 8,610 of 8,610 at two (161,882), and 14,773 of 14,773 at three (844,553). The suite asserts no unsound and no missed pair. Before bounded invariance took Konrad's body, and without the pattern-and-T joint step, the same sweep missed 1,322 implications and proved none falsely. The first was globally precedence chain 2-1 into precedence chain 1-2 with T = `t` on one side and `j` on the other, and that joint step recovered all 1,322. The sample test found the pattern-and-R step: without it, it missed 4 implications, one of them bounded invariance 1 under after-until with R = `r` into response under after-until with R = `r | v`. The sample test's T pool holds an unrelated atom so that it catches that loss too. Before the chains, `PEREDUR_PSP_SWEEP_STRIDE=7` widened the sample to 997,675 pairs: SPOT found 35,365 implications, 0 unsound and 0 missed, with 12,754 of 12,754 at two fields apart and 17,106 of 17,106 at three.

The unrelated atoms of Q and R must differ. With one atom `w` for both, `q & !r` never holds, so a between or after-until requirement with Q = R is vacuous, and SPOT finds implications into it from every requirement that no field order reaches. That first run of the sweep missed 6,062 such pairs and found no unsound one. The vacuous requirement is the result of the gutting move (see "Gutting").

## Operators

`OrderedLanguage<psp::Specification>` (`include/psp/ordered_language.hpp`) gives climb, two-way mutation, maximality removal, novelty and blame the same surface they read on FRETISH ("Ordered-language traits" in `docs/dev/operators.md`). A step moves one of eight fields (`psp::RequirementField`: the pattern with its count, the scope, P, S, Q, R, T and Z), and a bisected step crosses the count chain of one bounded pattern. `steps_towards` (`src/psp/order_moves.cpp`) moves a guarantee towards its join with the original's slot and an assumption towards its meet, restores a tombstoned guarantee and drops an appended assumption. The join and meet bound the pattern and the scope along their orders and combine each formula by its polarity (disjunction where the field is monotone and the bound is the join), and the result is kept only where `requirement_implies` proves it.

The per-slot mutator (`psp::mutate_requirement`, `src/psp/mutation.cpp`) has nine arms, each behind a `[psp]` key read before its draw, so an arm at 0 draws nothing: `p_pattern` moves the pattern one covering edge of the order of its scope's class (the bounded patterns at the slot's count and the counts donated from the specification, and the five chains), `p_scope_kind` moves the scope one covering edge in its pattern's cell, `p_count` halves or doubles a count or moves it to a donated one, and `p_p`, `p_s`, `p_q`, `p_r`, `p_t` and `p_z` rewrite a formula field. A pattern move can therefore weaken precedence into precedence chain 1-2 and response into response chain 2-1, and the move takes T from a donated formula. The seeded-corpus generator (`psp::seeded_edits`) leaves the chains out of its pattern universe, so `sample-mutants --psp-seeded` still writes the corpus under `examples/psp-seeded/`. A rewrite follows the field's polarity under `mutation.p_monotone`, through `monotone_rewrite`, and is free (`mutate_formula`) where the field has none or `p_monotone` declines. A field that a pattern or scope move makes the requirement read takes a formula donated from the specification. Crossover (`psp::crossover_specifications`) crosses one field of one slot pair: the pattern with its count, the count alone, the scope, or a formula through the FRETISH subformula graft.

The structural actions (add an assumption, tombstone a guarantee) and the whole-specification mutation, with two-way mutation in every `gate_realizable` mode and blame narrowing, are one template (`mutate_specification_impl` in `src/genetic/mutation.cpp`) that FRETISH and PSP both instantiate. An added PSP assumption is a globally response over the inputs.

The objectives are those of FRETISH over the lowering: syntactic similarity is the mean of the keyword token similarity and the formula similarity of each field that either side reads, semantic similarity is a mean over every slot of either side (Eq. 8 of the paper, as on FRETISH and TLSF), where an unchanged slot scores 1, a surplus slot or one removed on one side alone scores 0, and a changed live pair scores the mean of the model-count similarity of the two lowerings and `keyword_similarity` (pattern and scope downset Jaccard), and status is the MRS walk over the live guarantees, each subset checked by `ltlsynt` over `to_ltl()` with the well-separation test.

### Gutting

A rewrite of Q or R can empty a scope, after which the requirement holds vacuously. This is the *gutting move* of the research report (section 5). `psp::empties_scope` (`src/psp/order_moves.cpp`) detects four cases: R valid under before, Q unsatisfiable under after, and Q implying R under between and after-until. A gutted guarantee asks nothing of the system, so a search that may weaken freely can reach realisability by gutting every conflicting guarantee.

The search does not forbid the move, because emptying a scope is a weakening like any other and a repair may need it. It flags the move instead, as FRETISH flags its output modes. `repair_N.fitness.json` carries `gutted`, the guarantee slots that the repair emptied and the original did not (`gutted_guarantees`). The run prints a warning naming them, and `run.json` counts the gutted repairs under `psp.gutted_repairs`. `psp_empty_scope_is_detected` and `psp_gutted_repair_is_flagged_not_refused` (`test/psp/operators_tests.cpp`) cover both halves. The seeded corpus leaves out every fault that empties a scope (see "Corpus").

## Mechanisms on PSP

Each arm of sweep F (`base`, `full` and every `no-<f>`, with blame on in every arm and two-way mutation in exchange mode) ran to completion on `examples/psp-arbiter` with seed 7 on a release build, in 50 s to 75 s. The table lists the `run.json` counter that shows each mechanism acting, and its value in `full` and in the arm that turns the mechanism off.

| Mechanism | Counter in `run.json` | `full` | Arm without it |
| --- | --- | --- | --- |
| climb | `climb.steps_accepted` (of `climb.steps_tried`) | 14 (of 39) | 0 in `no-climb` |
| two-way mutation (exchange) | `direction_gate.steps`, `direction_gate.forbidden` | 108, 25 | 0, 0 in `no-gate` |
| maximality removal | `n_maximality_removals` | 175 | 0 in `no-remove` |
| novelty | `novelty.implied`, `novelty.covered` | 299, 2699 | 0, 0 in `no-novelty` |
| blame narrowing | `n_targeted_mutations` | 607 | not ablated (1092 in `base`) |

The `psp` block counts the PSP arms: in `full`, 112 pattern moves, 93 scope moves, 109 count moves, 303 monotone and 959 free rewrites, and 176 crossovers that changed a parent. No repair in any arm is gutted. `donated_fields` is 0 in every arm, because on this example the pattern and scope moves stay among patterns and scopes that read the same fields; `psp_mutator_donates_the_fields_a_move_newly_reads` covers donation. Climb runs on the output, so `no-climb` searches exactly as `full` does and differs only in the repairs climbed afterwards.

These runs predate the maximal-output screen (#274), which changes which repairs a run writes, so the counts here are from that earlier build. There, `full` wrote 68 repairs. `compare` against `fixes/grant-follows-request.psp` finds `repair_1.psp` strictly stronger than the known repair and none equivalent, so the known repair is found in the sense of the evaluation (some repair implies it), not as an exact output.

## Corpus

The PSP subjects come from three sources, and `scripts/run_experiments.py` registers each in its own table: `PSP_SPECS` (hand-written), `PSP_SYNTECH_SPECS` (SYNTECH17) and `PSP_SEEDED_SPECS` (seeded). All three join `SPECS`. The 5 hand-written, 9 SYNTECH17 and 122 seeded subjects make 136 unrealisable subjects. `PSP_SYNTECH_EVAL` holds the SYNTECH17 imports with 2 or more weakenable guarantee slots (the `eval_candidate` column of `manifest.csv`), all 9 since the import lifts state constraints. An *event-delimited* slot below is one under before, after, between or after-until, the scopes FRETISH lacks.

### Hand-written subjects

Five specifications under `examples/psp-*`, each unrealisable with a known repair under `fixes/`. The four after `psp-arbiter` come from the case studies of the PSP literature (`docs/research/psp/psp-corpora.md` in the paper repository), and they use the event-delimited scopes on purpose.

| Subject | Subject matter | Event-delimited guarantees | Known repair |
|---|---|---|---|
| `psp-arbiter` | two bounded responses that conflict under one scope | 2 of 2 | `grant-follows-request.psp` |
| `psp-cruise` | automotive cruise control (Konrad and Cheng) | 3 of 4 | `close-on-fault.psp`: the scope closes on `brake \| fault` |
| `psp-crossing` | railway level crossing | 3 of 4 | `exclusion-before-fault.psp`: the exclusion holds only before the fault |
| `psp-patrol` | robot mission (Menghi et al.) | 2 of 4 | `base-until-next-mission.psp`: the base stay also ends at the next start |
| `psp-minepump` | mine pump | 2 of 3 | `respond-before-methane.psp`: the response holds only before methane |

`compare` finds the cruise, crossing and patrol specifications strictly stronger than their fixes. The arbiter's and the minepump's fixes are incomparable with the specification, so `lint-ideals` fails their weakening column by design.

### SYNTECH17

`scripts/import_spectra.py` converts the Spectra specifications of SYNTECH17 (`SpectraSynthesizer/spectra-specs`, read at commit `aa9ddb4`) into `.psp` files under `examples/psp-syntech/specs/`, with one row per file in `examples/psp-syntech/manifest.csv`. Its docstring gives the Spectra subset it reads. The essentials:

- SYNTECH17 calls three of the Dwyer library's patterns, and each becomes a weakenable PSP requirement: `pRespondsToS(p, s)` a globally response, `pHolds_afterQuntilR(p, q, r)` an after-until universality, and `pBecomesTrue_betweenQandR(p, q, r)` a between existence. A pattern call whose arguments use `next` becomes a fixed entry.
- A safety line `G phi` or a justice line `G F phi` whose body reads only the current state (no `next`, no `PREV`) is lifted to the pattern it equals, and is weakenable: universality globally with S = phi, or response globally with P = true and S = phi. Every other `asm` and `gar` line (an initial constraint, or a body with `next` or `PREV`) becomes a fixed entry, and so do the domain and monitor entries.
- An assumption or guarantee that is valid on its own is dropped, and the manifest's `dropped_valid` column names it. A valid guarantee would make the vacuity filter (`psp::specification_is_vacuous`) discard every candidate that keeps it, so the run would score only its input. `ltlfilt --equivalent-to=1` decides validity, on a Boolean abstraction where the formula reads only the current and next states. Lifting and dropping leave each specification equivalent to its earlier import.
- Enumerations and bounded integers are bit-blasted with a log encoding, and a fixed entry restricts a code whose domain is not a power of two. `env` variables are inputs. `sys`, `aux` and monitor variables are outputs, and a monitor's constraints become fixed guarantees.
- Validation lowers each specification to `(A) -> (G)` and asks `ltlsynt --realizability --decompose=no` with a 300 s limit. `--decompose=no` avoids Spot issue #651, which answers unrealisable for some realisable specifications with a `G F` assumption. A specification is kept only when its verdict matches the Spectra folder it came from (`all_realizable` or `all_unrealizable`).

Of 149 files (123 realisable, 26 unrealisable), 60 are imported: 51 realisable and 9 unrealisable. The other 89 are excluded, and the manifest gives each reason.

| Reason | Files |
|---|---|
| `ltlsynt` timed out at 300 s | 78 |
| verdict differs from Spectra | 6 |
| uses `SINCE` | 4 |
| unknown predicate | 1 |

Of the 6 mismatches, 5 are unrealisable in Spectra and realisable here. Four of those have an assumption that reads a monitor (`monitor_in_assumptions`), so the system can break the monitor's guarantees and falsify the assumption. The fifth, a SimpleVehicle, has no reason found. The sixth, a realisable Elevator, comes out unrealisable, because its monitor constraints contradict each other between floors.

Lifting makes 531 of the 1,460 slots of the 60 imports weakenable (36%), and 100 of the 250 slots of the 9 unrealisable imports (40%). Before lifting the shares were 5% and 7%, so on `SimpleVehicle_VehicleSpec_31` the conflict lay in a fixed guarantee that no weakening could reach. All 9 unrealisable imports now have 2 or more weakenable guarantee slots (`eval_candidate` in the manifest); before, only `SimpleVehicle_VehicleSpec_31` had. None has an event-delimited slot, and none has a known repair. The seeded corpus therefore carries the evaluation of the scopes, and the realisable imports serve as its bases.

The validity screen drops guarantees from 6 imports (`eyesOnTheRoad` and `useYourRearviewMirror` from SimpleVehicle 22, 24 and 31, and a monitor constraint of `stopAtNearestStation` from AirportShuttle 144, 145 and 153) and assumptions from 6 (three unnamed ones from each of ConvoyCar 86 and 121, V2 296 and v1 294, and `returnToOBringsUsToFloor0` from Elevator 88). The excluded files hold more, listed in the manifest. Lifting and dropping keep each specification equivalent, so the verdicts were reused (`--reuse-verdicts`), and `realize` confirmed all 60 on 22 Nov.

`--fretish-dir` also writes each import as FRETISH, to `<dir>/<name>/spec.json`, the layout of the FRETISH subjects, from the same intermediate specification, so both languages share every atom name and every fixed entry (`fretish_requirement`). Universality globally becomes `condition true, continual, immediately`, response globally `condition P, continual, eventually`, and after-until universality `condition (Q) & !(R), continual, until R`, each with S as the response; `--check` asks `ltlfilt --equivalent-to` that each lowers to its PSP. Existence between Q and R has no FRETISH form, since FRETISH has no event-delimited scope, so it becomes a FRETISH `fixed` entry and stops being weakenable; the manifest's `fretish_assumptions_weakenable`, `fretish_guarantees_weakenable` and `fretish_eval_candidate` columns count what is left. Converted from the tracked `.psp` files on 7 Dec, the 60 imports keep 528 of their 531 weakenable slots, and `realize` gives the FRETISH and PSP forms of 8 of them (4 realisable, 4 unrealisable) the same verdict. No FRETISH corpus is tracked yet: writing one needs a spectra-specs checkout, and the manifest's new columns need the same rerun.

### Seeded corpus

`psp::seeded_edits` (`src/psp/seeding.cpp`) lists the single-slot faults of a realisable specification, and `sample-mutants --psp-seeded` writes them. A fault is a step up the pattern, scope or count order, a literal added to a formula field against its polarity, or a sideways move: an incomparable pattern or scope, swapped delimiters, a flipped literal or a swapped signal. Edits that make a requirement vacuous are left out: an emptied scope, a donated delimiter that shares an atom with P or S, and a literal over a delimiter's atom. With these exclusions, SPOT finds 2 of the 116 guarantee faults on the cruise fix equivalent to their slot or weaker. Without them it found 34 of 176. Each live assumption also gives a `drop-assumption` fault, which tombstones it, as in TLSF and the FRETISH sideways corpus. `sample-mutants --edit-sizes 2,3,4 --max N` composes the faults as the FRETISH sideways corpus does, for both PSP and TLSF: each candidate takes a size drawn uniformly from the list, and each step drops an assumption with odds 0.1 when there is one, or else draws a slot uniformly among those with a fault, then a fault class, then a fault. Each step reads the specification as the earlier steps left it, so edits can stack on one slot. A guarantee of a SYNTECH17 import can have thousands of faults (guarantee 7 of `roboticarm_Robot_74` has 6,762 of its 12,386), and listing every slot's at every step took over an hour for that base, so the PSP draw builds only the drawn guarantee's faults (`psp::guarantee_edits`), discarding a guarantee without one and drawing again. The odds match the TLSF draw, which lists every fault, but the two consume the random source differently.

`scripts/seed_corpus.py --lang psp` filters the faults as the FRETISH sideways corpus does and writes `examples/psp-seeded/`, which is tracked because `experiments/` keeps no data. A mutant is kept when `compare` finds it strictly stronger than its base or incomparable with it under the pair order, it is unrealisable, each of its live guarantees is realisable alone, and the conjunction of its requirements is satisfiable. The base is then a known repair. The bases are the five hand-written fixes and the 26 lifted realisable SYNTECH17 imports that `realize` decides in at most 1 s and that have a weakenable guarantee (`examples/psp-seeded/bases.tsv`, ids `syntech-lift-<import>`). A base is seeded when it has 3 to 20 live guarantees, as in the FRETISH corpus: 22 of the 31, each giving 75 candidates.

`mutants.csv.gz` gives the stage at which each of the 1,650 candidates stopped. 464 pass the filters, from 19 of the 22 bases. `scripts/probe_seeded.py` then estimates each one's trivial-reversion probabilities p1 and p2 under the FRETISH probe's `base` arm: 2 have p1 or p2 at 0.01 or above and are trivial, 1 ran out of its 3,600 s budget, and 461 are headline. `selected.txt` holds 120 headline subjects, taken as the FRETISH `choose.py` takes them (at most 40 a cluster, round-robin over each cluster's bases, the clusters taking turns), and the 2 trivial ones as controls. `examples/psp-seeded/subjects/` holds the selected subjects, each with its base under `fixes/` and the edits, stratum, p1 and p2 in `seed.json`. `examples/psp-seeded/README.md` gives the tables.

The single-fault corpus this replaced (1,377 candidates, 320 kept, 94 selected under per-base caps) had no probe; its history is in the git log of `examples/psp-seeded/`.

## Lean proofs

`proofs/Psp/` (13 files, 3,719 lines) models the lowering and proves the tables, in core Lean 4 with no Mathlib. The PSP section of `proofs/README.md` lists every theorem, and `scripts/check_lean_psp_lowering.py` and `scripts/check_lean_psp_orders.py` tie the Lean transcriptions to the C++ and to `docs/dev/psp-orders.json`, each with a control that must fail.

What is proved, with P, S, T, Z, Q and R arbitrary predicates on positions:

- The pattern order of each scope class and the scope order of each cell are exact at every count from 1 up (`pattern_exact`, `scope_exact`), and the C++ `pattern_implies` and `scope_implies` equal them (`pattern_implies_exact`, `scope_implies_exact`). The rule's extension of the count relations past 4 is therefore proved, not assumed.
- `field_polarity` is sound at every count (`polarity_sound`), and each field it gives no polarity is neither monotone nor antitone (`polarity_none_exact`).
- The eight-field chain search is sound, its three joint steps included, given correct answers from `formula_implies` (`reach_sound`, `joint_sound`, `open_sound`, `openR_sound`).
- The lowering built as LTL syntax means what the model says (`eval_lowerSyn`), and `check_lean_psp_lowering.py` finds it equivalent to `ltl` on all 170 requirements at counts 1 to 4.

What is not proved:

- *No other joint step.* The search moves one field at a time apart from the three joint steps, and that rests on the measurement of 725 cross implications at counts 1 to 4 and on the sweep. A missing joint step would cost only completeness, since `reach_sound` holds whatever the search misses.
- The tie of `lowerSyn` to the C++ above count 4, which rests on the two expanding bounded operators with the same recursion.

## Out of scope

- The probabilistic patterns ("What the language leaves out").
- Temporal formulas in P, S, Q, R, T and Z. The fields are propositional, and a SYNTECH17 pattern call that uses `next` becomes a fixed entry.
- Weakening a fixed entry, and comparing two fixed entries other than by identical lowering.
- `mucs` on a `.psp` input.
- The Spectra constructs the importer refuses (`SINCE`, `TRIGGERED`, `ONCE`, `HISTORICALLY`, counters, `trig`, `regexp`, local patterns and other library patterns), and SYNTECH17 specifications that `ltlsynt` does not decide in 300 s.
- A proof that no joint step exists.
