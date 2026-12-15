# Order proofs

PEREDUR decides implication between requirements by one rule per field, for FRETISH (`Fretish/`) and for PSP (`Psp/`), and moves conjuncts between TLSF sections by a table (`Tlsf/`). Each rule is a table over every pair of the field's values, and these proofs show that each table holds exactly when one requirement's LTL lowering implies the other's, at every tick count. Core Lean 4, no Mathlib.

## FRETISH results

In `Fretish/Rules.lean`. "Exact" means for a condition other than the literal `true`; at `true` the `_sound` theorems give soundness only.

| Theorem | Table |
|---|---|
| `timing_rule_exact`, `timing_rule_sound` | `timingTable`: `le0K`, `leBK`, `leO leBK` or `leO le0K` by scope class |
| `scope_rule_exact`, `scope_rule_sound` | `scopeRule`, from `scopeCell` and `scopeEdge` |
| `cond_rule_exact`, `cond_rule_sound` | `condRule` |
| `until_stop_exact_req`, `before_stop_exact_req` (`Fretish/StopExact.lean`) | The stop polarities under global and after: `until s` implies `until s'` exactly when `s` implies `s'`, and `before` the other way, between whole requirements over every trace |
| `after_response_neither`, `upon_condition_neither`, `condition_not_mono` (`Fretish/PolarityExact.lean`) | The polarities the paper gives as neither: the response under `after n`, under every scope and condition type, and the condition under `upon` outside the cells where `upon` and `whenever` coincide, are neither monotone nor antitone at every tick count; no condition is monotone, so the negative ones are exact |

Further: `reach_sound` (`Fretish/Chain.lean`) proves the chain search that combines the rules sound, and `eval_lowerSyn` (`Fretish/Syntax.lean`) proves the LTL syntax PEREDUR builds means what the model says.

## What is trusted

Only the trace model: `body` (`Fretish/Timing.lean`), `onlyBody` (`Fretish/Only.lean`) and `lower` (`Fretish/Scope.lean`). The tables are what the theorems state. The paper's diagrams draw the tables and no proof depends on them.

## Building and checking

```sh
nix develop '.#proofs' --command sh -c 'cd proofs && lake build'
```

From the repo root, inside the same shell:

| Script | Checks |
|---|---|
| `scripts/lean_rule_diagrams.py` | Each timing table is a preorder on tick counts 0 to 4; prints the covering pairs the paper's figure draws. |
| `scripts/check_lean_lowering.py` | `lowerSyn` against the C++ `ltl` driver, through SPOT, at tick counts 0 to 3. |
| `scripts/check_lean_timing_order.py` | The transcription `timingImplies` against the C++ `timing_implies`. |
| `scripts/check_lean_scope_order.py` | The transcription `scopeImplies` against the C++ `scope_implies`. |

The last three need `cmake --build build --target ltl timing_order_table scope_order_table`. `timingTable_iff`, `scopeRule_iff` and `condRule_iff` prove each table equal to its transcription.

## What is not proved

- `conditionTypeStep` and `Search.reach` are tied to the C++ (`condition_type_step`, `RuleSearch`) by reading only.
- `reach_sound` assumes `formula_implies` answers correctly.
- The chain search is incomplete: an implication needing a field to pass through a third value reads as incomparable.
- `lowerSyn` matches the C++ by the differential check up to tick count 3, and above that by reading.

## PSP results

The PSP rule (`psp::requirement_implies`, described in `docs/dev/psp.md`) has three tables: `pattern_implies`, `scope_implies` and `field_polarity`. The model lowers a requirement as a body per pattern over an optional boundary, inside a wrapper per scope (`Psp/Bodies.lean`, `Psp/Scopes.lean`). P, S, T, Z, Q and R are arbitrary predicates on positions, and counts are natural numbers. The five chain patterns read T, and the constrained chain also reads Z; `Psp/ChainSep.lean` holds the traces that separate them from the other patterns.

| Theorem | Table |
|---|---|
| `pattern_sound` (`Psp/PatternOrder.lean`), `pattern_exact` (`Psp/Exact.lean`) | The pattern order of each scope class: globally and after; between and after-until; before |
| `scope_sound` (`Psp/ScopeOrder.lean`), `scope_exact` (`Psp/ScopeExact.lean`) | The scope order of each pattern cell |
| `pattern_implies_exact`, `scope_implies_exact` (`Psp/Cpp.lean`) | The transcribed C++ `pattern_implies` and `scope_implies` equal the exact orders, at every count the C++ accepts |
| `polarity_sound` (`Psp/Polarity.lean`) | `field_polarity` is sound |
| `polarity_none_exact`, `polarity_exact` (`Psp/PolarityExact.lean`) | Each field that `field_polarity` gives no polarity is neither monotone nor antitone, at every count of at least 1, so a field has a polarity exactly when the table names one |

Further: `reach_sound` (`Psp/Chain.lean`) proves the eight-field chain search sound, and `eval_lowerSyn` (`Psp/Syntax.lean`) proves the LTL syntax PEREDUR builds means what the model says. Exactness needs counts of at least 1, since at count 0 distinct patterns coincide; the C++ loader rejects count 0. Because the exactness theorems hold at every count, the rule's extension from the measured counts 1 to 4 to every count is proved.

| Script | Checks |
|---|---|
| `scripts/check_lean_psp_lowering.py` | `lowerSyn` against the C++ `ltl` driver on `.psp` files, through SPOT, for 34 patterns (the bounded and duration ones at counts 1 to 4) under 5 scopes. |
| `scripts/check_lean_psp_orders.py` | The transcriptions `patternImplies`, `scopeImplies` and `fieldPolarity` against `psp_pattern_order_table`, `psp_scope_order_table` and the SPOT measurements in `docs/dev/psp-orders.json`. |

Both need `cmake --build build --target ltl psp_pattern_order_table psp_scope_order_table`.

What is not proved for PSP:

- Completeness. The search moves one field at a time, so it misses the implications that need two fields moved at once: SPOT found that 573 of the 725 implications that change both pattern and scope, at counts 1 to 4, pass through one of their two middle requirements, and the other 152 pass through the right-open bounded invariance (`joint_steps` in `docs/dev/psp-orders.json`), which the search does not reach. Chains that imply each other through precedence or response with different T values are missed as well. A miss costs only completeness, since `reach_sound` holds whatever the search misses.
- That a field `field_polarity` calls monotone is not also antitone, or the reverse. The search loses nothing by this, since it moves such a field one way only.
- `Search.reach` is tied to `RuleSearch` by reading only, and `reach_sound` assumes `formula_implies` answers correctly.
- `lowerSyn` matches the C++ by the differential check at counts 1 to 4, and above that by reading.

## TLSF results

These are standalone results about whole-formula implication of the TLSF lowerings. The mechanisms do not use them: the TLSF rule (`tlsf::spec_implies_by_rule`, described under "TLSF implication rule" in `docs/dev/operators.md`) decides the pair order, which compares section by section and relates no two sections. `Tlsf/Sections.lean` models both lowerings of `tlsf::Specification::to_ltl_formula` (standard and strict), each section a predicate on positions and an absent section `true`.

| Theorem | Proves |
|---|---|
| `polarity` (`Tlsf/Sections.lean`) | PRESET, ASSERT and GUARANTEE are monotone in both lowerings, and INITIALLY, REQUIRE and ASSUME antitone |
| `edges_sound` (`Tlsf/Sections.lean`) | Each edge of `edges`, a move with its wrap (none, `G` added, `G` taken off), weakens the specification whatever the other conjuncts are |
| `slotRule_sound` (`Tlsf/Sections.lean`) | A slot rule that compares within a section along its polarity and across sections along an edge, given a sound formula implication |
| `nonEdges_refuted` (`Tlsf/Refute.lean`) | Every pair and wrap in `nonEdges` fails in some context |
| `covers` (`Tlsf/Refute.lean`) | Every ordered pair of distinct same-side sections is an edge, a refuted non-edge, or an edge at another wrap |
| `assume_initially_equiv`, `strict_needs_assert`, `strict_assume_initially_equiv` (`Tlsf/Refute.lean`) | With PRESET empty, INITIALLY θ implies ASSUME θ under standard semantics, so with the edge the two are equivalent; strict semantics also needs ASSERT empty |

`tlsf_section_table_holds_in_spot` (`test/tlsf/implication_tests.cpp`) reads `edges` and the non-edges back from the Lean files and re-derives each edge and each refuted non-edge with `ltlfilt` on real lowerings.

What is not proved for TLSF:

- The formula implication. `slotRule_sound` assumes it; the engine asks Spot's syntactic implication, which is sound by Spot's own account.
- The tie of `RuleProves` (`Repair/Rule.lean`) to `spec_implies_by_rule` is by reading. So is the tie of `SlotProves` (`Repair/SpecOrder.lean`) to the FRETish `spec_implies_by_rule` and `rule_cover` (`src/filter/implication_check.cpp`), and `slotProves_sound` takes the soundness of `requirement_implies` as a hypothesis; `Fretish.reach_sound` proves it for the chain search, in the FRETish trace model. The rule itself is proved sound there given sound oracles, and `tlsf_rule_is_sound_for_the_pair_order` also checks it on samples with `ltlfilt`.
- The model is the lowering by reading: no differential check ties it to `to_ltl_formula` beyond the SPOT re-derivation above.

# Realisability, lowerings and MRS status score proofs

The library `Repair` proves Proposition `prop:closure` for every lowering in the sense of Definition `def:lowering`, that Eq. (1) and both TLSF lowerings are such lowerings, that the TLSF pair-order rule is sound, and the properties of the *maximal realisable subset* (MRS) status score, `f_rws`, that the paper states for it. The model follows `status_score_mrs` (`src/fitness/status.cpp`). `lake build` builds both libraries.

## Results

| Theorem | File | Claim |
|---|---|---|
| `Realisable.mono` | `Repair/Semantics.lean` | Realisability is closed under weakening. |
| `WellSeparated.mono` | `Repair/Semantics.lean` | Well-separation survives weaker assumptions. |
| `WsReal.satisfiable` | `Repair/Semantics.lean` | A well-separated realisable specification has a trace satisfying the assumptions and the specification. |
| `Lowering.realisable_closed`, `Lowering.wellSeparated_closed`, `Lowering.wsreal_satisfiable` | `Repair/Closure.lean` | Proposition `prop:closure` for any `Lowering`, a lowering with its pair order and properties (L1) and (L2); part 3 concludes that `⋀(A ∪ G)` is satisfiable. |
| `Lowering.plain`, `Lowering.standard`, `Lowering.strict` | `Repair/Closure.lean` | Eq. (1) over plain pairs and both TLSF lowerings over the section-wise pair order have (L1) and (L2) (`Tlsf.standard_l1`, `Tlsf.strict_l1`, `Tlsf.standard_l2`, `Tlsf.strict_l2`). |
| `Lowering.refused_closed` | `Repair/Closure.lean` | No specification stronger than a step the climb refused as unrealisable is realisable. |
| `rule_sound`, `rule_standard`, `rule_strict` | `Repair/Rule.lean` | The TLSF pair-order rule, section by section by key, by one entry or by the whole conjunction, proves the pair order and so the implication of either lowering, given sound oracles for Spot's syntactic implication. |
| `slotProves_sound`, `slotProves_implies` | `Repair/SpecOrder.lean` | Lemma `lem:spec-order` for slotted specifications such as FRETish: if every live assumption of `S'` and every live guarantee of `S''` is covered, by an equal lowering in any slot or by a sound rule against the same slot, then `S'` precedes `S''` in the pair order of plain pairs and implies it under Eq. (1). The TLSF case is `rule_sound`. |
| `eq1_anti`, `Tlsf.standard_anti`, `Tlsf.strict_anti` | `Repair/Lowering.lean` | Removing guarantees weakens a specification, under Eq. (1) and both TLSF lowerings. |
| `Family.mono` | `Repair/Mrs.lean` | The sets of parts the walk accepts are closed downwards. |
| `walk_maximal` | `Repair/Mrs.lean` | If the specification with no parts is well-separated and realisable, the walk's kept set is accepted and adding any part it rejected is not. |
| `score_one_iff` | `Repair/Mrs.lean` | With one part or more, the score is 1 exactly when the specification is well-separated and realisable. |
| `score_zero_of_not_ws` | `Repair/Mrs.lean` | With one part or more, a specification that is not well-separated scores 0. |
| `score_nil` | `Repair/Mrs.lean` | With no parts, the score is 1 whatever the assumptions. |
| `Family.sound_screen`, `paperScore_one_iff`, `paperScore_zero_of_not_ws` | `Repair/Mrs.lean` | The paper's one screen, `⋀(A' ∪ G')` unsatisfiable, meets `Sound` by (L2), so Lemma `lem:mrs` parts 3 and 4 hold of Eq. (status) with no further hypothesis. |

The first three need no determinacy, and `WsReal.satisfiable` and the lowering theorems use no axioms. The walk theorems use classical choice to decide the oracle.

## What is trusted

The game model in `Repair/Semantics.lean`: Mealy system strategies, environment strategies, `play`, `Realisable` and `WellSeparated`. A formula is modelled by its meaning, a predicate on a trace and a position, so the results hold for every LTL formula and need no LTL syntax. A TLSF section in the pair order is compared by `Entails`, implication at every position of every trace, which for LTL formulae is implication, since every suffix of a trace is a trace. The lowerings `Tlsf.standard` and `Tlsf.strict` transcribe Eqs. (tlsf-standard) and (tlsf-strict), and `score` transcribes the engine's four cases. These are tied to the C++ by reading.

## What is not proved

- The model reads every query as decided. The engine reads an undecided component query as unsatisfiable and an undecided realisability query as unrealisable, so under a timeout it can score below what the theorems give.
- The engine's two satisfiability screens enter `score_one_iff` as hypotheses (`Sound`): each fails only when the assumptions and the whole specification have no trace in common. The paper's whole-specification screen meets this (`Family.sound_screen`); the engine's component screen, which the paper does not describe, meets it when each component is a conjunct of one of the two.
- The engine keeps the accepted parts sorted and the model keeps them in admission order. Under `Mono` the oracle reads membership only (`Mono.congr`), so the two walks accept the same parts.
