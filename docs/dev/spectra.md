# Spectra

PEREDUR reads a *Spectra* file natively into a `tlsf::Specification` under `Mealy,Strict` semantics, which is the Temporal Logic Synthesis Format's (TLSF's) reading of *Generalised Reactivity(1)* (GR(1)). Drivers reach a specification through `tlsf::parse_document` and `tlsf::is_document` (`include/tlsf/document.hpp`), which choose the reader by extension, so every driver accepts a `.spectra` file wherever it accepts a `.tlsf` one. The output is general linear temporal logic (LTL), and a repair may leave the GR(1) fragment. The SYNTECH specifications serve to compare GR(1) tools against PEREDUR. The reader replaces the Python importer of #358, and the reasons below come from that script.

## Mapping

Under Spectra, the system must keep its safety guarantees for as long as the environment has kept its safety assumptions. TLSF's strict semantics says the same: `θe -> (θs & (ψs W !ψe) & ((G ψe & φe) -> φs))`. Each constraint goes in the section its side and kind give it (`section_for` in `src/spectra/reader.cpp`):

| Spectra | assumption (`asm`) | guarantee (`gar`) |
|---|---|---|
| initial (`ini`, or no operator) | INITIALLY | PRESET |
| safety (`G`, `alw`), outer `G` dropped | REQUIRE | ASSERT |
| justice (`GF`, `alwEv`), as `G F phi` | ASSUME | GUARANTEE |
| pattern call, as its LTL | ASSUME | GUARANTEE |

A pattern call goes whole into ASSUME or GUARANTEE, also under `G`, since `G` of a `G`-formula is the formula itself. Spectra instead unrolls a pattern into auxiliary safety and justice constraints, so a violated `pHolds_afterQuntilR` or `pBecomesTrue_betweenQandR` guarantee here does not lose the game before the environment breaks a REQUIRE. A `monitor` is an output whose initial constraints go in PRESET and safety ones in ASSERT. Spectra reads a monitor as a value its constraints fix uniquely, so this is exact when they leave the system no choice.

## Variables and bit-blasting

`env` variables become inputs, and `sys`, `aux` and monitor variables become outputs. Enumerations and bounded integers `Int(a..b)` are *bit-blasted* with a *log encoding*: a value's code is its index in the domain. An atom name is the variable's name in snake_case behind a prefix for its kind (`e_`, `s_`, `a_`, `m_`), plus `__i<k>` for each array index k and `__b<j>` for each code bit j. Every name is therefore lowercase with a known prefix, so it passes the atom screen (`src/runner/atom_names.hpp`) and no two kinds share a name. Two variables of one kind can still meet after snake-casing, so `claim_atoms` (`src/spectra/lowering.cpp`) refuses an atom that two variables claim.

When the domain size n is not a power of two, the codes from n to the top of the code width name no value of their own. Each of them *decodes* as the last value, n-1, so every bit pattern is a value of the domain. An `env` variable's codes are not restricted. A `sys`, `aux` or monitor variable's codes are, by a *domain constraint* `code < n` in ASSERT, which the system can always keep by picking a value's first code. It changes no verdict, but without it `ltlsynt` took 21 s on ConvoyCar_ConvoyCarSpec_85 (SYNTECH17) against 14 s with it. The value n-1 is then the code test `code >= n-1`, which for an enumeration of three values is the top bit alone. Decoding is monotone and keeps every code below n-1, so a comparison with a constant k below n-1 is the comparison of the code with k, and any value above n-1 equals nothing. Two variables are compared by their decoded values. Over one domain size, `x = y` is the bitwise equality of their codes or both codes at least n-1, and `x < y` is `x < y` on the codes with x's code below n-1; over two sizes the comparison splits on whether each code is below its last value (`decoded_compare` in `src/spectra/lowering.cpp`). Comparing raw bits would tell apart two codes of the same value.

Arithmetic and comparisons are evaluated by cases over the operands' decoded values, and a value outside a domain equals nothing, as in Spectra. Division and modulo floor, and addition, subtraction and multiplication are overflow-checked. Integer constant expressions are allowed in `Int` bounds and array dimensions. `define`s and `predicate`s expand by name, and `forall x in T. e` and `exists x in T. e` expand over the values of T.

The caps sit far above any SYNTECH file's, so that codes and atom lists stay small:

| Limit | Value | Constant |
|---|---|---|
| integer domain | below 2^20 values | `k_max_domain` |
| array | 4096 cells | `k_max_cells` |
| quantifier or arithmetic operand | 256 values (256² pairs for a comparison) | `k_case_limit` |
| expression nesting | depth 400 | `k_max_depth` (`parser.cpp`) |
| predicate calls | depth 64 | `k_max_call_depth` |
| `PREV` nesting | depth 4 | `k_max_prev_depth` (`reader.cpp`) |
| formula written out as a tree | 1,000,000 nodes | `k_max_rendered_nodes` (`formulas.cpp`) |

## Locked entries

Domain constraints, monitor constraints and past-operator definitions belong to the encoding. Each carries `SectionEntry::m_locked`, so no repair operator edits it ("Locked TLSF conjuncts", under "Removable guarantees" in `docs/dev/operators.md`). `Reading::m_names` labels them `domain:<var>`, `monitor:<name>` and `past:<atom>`.

Until December 2026 an unused code named no value, and a domain constraint excluded it for every variable, in REQUIRE for an `env` variable and ASSERT otherwise. Under strict semantics the environment could then move to an unused code at step t+1: that broke REQUIRE only at t+1, while a guarantee owed at t, such as `G next(aux) = next(t0)`, still read the code, which equals no value. Specifications that Spectra finds realisable came out unrealisable, for example `roboticarm_Robot_234` (SYNTECH17) with two assumptions edited. With every code decoded as a value, an unused code gives neither player a move it lacked, and the `env` constraint is gone. Two codes of one value differ in nothing a formula reads, since every read goes through the decoded value, so a system that picks either code, a stuttering constraint `next(x) = x`, a `PREV` input and a monitor whose value its constraints fix all behave as over the values alone. Two exact repairs of the old encoding were tried first and dropped because they slowed `ltlsynt`. Restricting the next env code in REQUIRE took SimpleVehicle_VehicleSpec 33, 39 and 52 from about 4 s to over 300 s. Guarding each guarantee that reads an env variable ahead with that variable's domain at that step left Elevator_cmp_Elevator 88 and 94 undecided at 900 s, from 103 s and 214 s.

## PREV and the past operators

A safety constraint holding `PREV` is shifted with `X`. `G phi` becomes `phi@t` in the initial section for each t below the `PREV` depth, and `phi@depth` in the safety section, where `phi@t` reads every variable t steps on. `PREV` at time 0 is false, Spectra's initial value of a `PREV` auxiliary. The parts of one split constraint share a group (`SectionEntry::m_group`), and the vacuity checks in `src/tlsf/filter.cpp` judge a group as one conjunct: it is vacuous only when each live part holds in its own context. A step instance alone can be redundant while the constraint is not. On PCar 888 (SYNTECH15), the step-0 copy of the guarantee at line 85 reads `parkResult = PARALLEL`, which the initial assumption `parkResult = NA` falsifies. Judged alone, that copy made the assumption-vacuity filter reject every candidate that kept it.

Assumptions take two exceptions. First, a prefix part of a safety assumption that reads a system atom is dropped. The Spectra user guide lets an initial assumption read environment variables only, and Spectra was found to skip that instance; kept in INITIALLY, it would let the system win at once by falsifying it. Second, a safety assumption whose shifted body would read a system atom at a later step stays unshifted. Shifted, a system move that breaks it would break REQUIRE one step early and release the ASSERT entries governing that move, which Spectra still checks. Each `PREV(e)` in it reads a fresh input `p_prev<k>` instead, defined by INITIALLY `!p` and REQUIRE `X p <-> e`. The first steps stay exempt through the inputs for `PREV(true)` (`unshifted_assumption`).

`a SINCE b` gets a fresh input `p_since<k>`, read as `PREV(a SINCE b)` and defined by INITIALLY `!p` and REQUIRE `X p <-> (b | (a & p))`. The operator becomes `b | (a & p)`, which reads the current state only. `ONCE`, `HISTORICALLY` and `TRIGGERED` reduce to `SINCE` by their NuSMV duals. `PREV` inside a pattern argument also reads a `p_prev<k>` atom. When its operand reads one step on, as `PREV(next(station) - station = 1)` does in three SYNTECH17 AirportShuttle files, `PREV(e)` becomes `PREV(true) & e'`, where `e'` reads each atom under `next` now and each other atom through its own `p_prev` input (`prev_over_next`). Such an input cannot stand for the whole of `PREV(e)`: its definition would read a system atom one step on.

A past atom is an input because its definition is an assumption. The environment must keep the definition to keep REQUIRE, and always can, since the next value depends on the current state alone.

## Patterns

Five patterns of `DwyerPatterns.spectra` have LTL in the reader (`k_library` in `reader.cpp`), each taken from its doc comment:

| Spectra call | LTL |
|---|---|
| `pRespondsToS(p, s)` | `G(p -> F s)` |
| `pHolds_afterQuntilR(p, q, r)` | `G((q & !r) -> (p W r))` |
| `pBecomesTrue_betweenQandR(p, q, r)` | `G((q & !r & F r) -> (!r U (p & !r)))` |
| `notP_globally(p)` | `G !p` |
| `notP_beforeR(p, r)` | `(!p U r) \| !F r` |

The name `pRespondsToS` reads backwards: s responds to p. The other 46 library patterns raise `spectra::Unsupported`. A local `pattern` is accepted when `same_pattern_shape` matches its body, up to renaming, against a known one. The only known shape is `respondsTo(trigger, response)`, declared verbatim by 14 SYNTECH15 files and three forklift files, and its calls read as `pRespondsToS`. An `import` must end in `DwyerPatterns.spectra`.

## Refused constructs

`counter`, `trig`, `regexp`, an unknown library or local pattern, and any other import each raise `spectra::Unsupported`, whose message starts `unsupported: `. A driver prints it on stderr after the path and exits. Each refusal is deliberate.

## Valid conjuncts

`spectra::drop_valid` removes every entry that is valid on its own. A valid guarantee makes the vacuity filter discard every candidate that keeps it, and a valid assumption constrains nothing. *State abstraction* (`spectra::state_abstraction`) strips an outer `G` and renames `X^k a` to the atom `a__x<k>`, which makes most entries propositional. An entry that cannot be abstracted is asked under `G` in REQUIRE and ASSERT. `parse_document` asks `ltlfilt` with a 300 s limit and keeps an undecided entry. It names each dropped entry on stderr as `<path>: dropped <section>:<name>, valid on its own`, or `<section>:#<pos>` when unnamed.

## Seeded faults

`spectra::seeded_edits` (`include/spectra/seeding.hpp`) seeds faults into a realisable Spectra file for a SYNTECH seeded corpus. The mutants stay `.spectra` files inside GR(1), because the GR(1) repair tools read Spectra. The edits mirror `tlsf::seeded_edits` on the Spectra syntax tree, with the same class names and polarity rules. A slot is a `gar` constraint, and in `seeded_edits` each `asm` gets only `drop-assumption`. `spectra::assumption_edits` also edits an `asm` in place, for the assumption stratum below.

| Relation | Classes |
|---|---|
| stronger, positive position | `drop-disjunct`, `drop-antecedent`, `narrow-literal` (`l` to `l & m`), and at the root of a `GF p` guarantee `justice-to-safety` (to `G p`) |
| stronger, negative position | `drop-conjunct`, `widen-literal` (`l` to `l \| m`) |
| sideways | `flip-literal`, `swap-signal` (same kind and same type), `reverse-implication`, `change-value` (`x = V` to `x = W`, also under `!=`), `drop-next` (`next(e)` to `e`) |

A literal is a Boolean variable or define, possibly negated, or `x = V` or `x != V` with `x` (or `next(x)`) a scalar enumeration or integer variable. A comparison of two variables is flipped as a whole, and a non-Boolean variable in it or in a call is swapped. The pool of an `ini` guarantee is the system side (`sys`, `aux`), and that of a `G` or `GF` guarantee adds `env`. An integer domain of more than 64 values offers `change-value` its bounds and neighbours only, and offers none of its literals as `m`. No class changes a temporal operator other than `justice-to-safety`, and no class adds `next`, so an `ini` or `GF` body stays free of `next` and a `G` body keeps at most one level. Under `<->`, `xor`, a comparison, arithmetic, or the arguments of a predicate or pattern call, a node has no polarity, so a pattern-call guarantee is edited sideways in its arguments alone. Quantifier bodies and array cells are left alone. Monitors, defines, predicate and pattern bodies, and the domain constraints are never edited, so every locked entry of the reading survives.

### Assumption faults

GLASS, JVTS-Repair and AMT13 repair a GR(1) specification only by adding assumptions, so a stratum whose faults lie in assumptions alone is one they can in principle repair. `spectra::assumption_edits(text, slot)` gives the faults of one `asm`: its in-place edits, each node in pre-order, then its `drop-assumption`. An assumption is in negative position in the specification (assumptions imply guarantees), so its body is seeded with the guarantee table above and its root in negative position. At the root, and under any even number of negations and antecedents, the classes offered are `drop-conjunct` and `widen-literal`, which weaken the assumption; in an antecedent of the assumption they are `drop-disjunct`, `drop-antecedent` and `narrow-literal`, which weaken it too. Every sideways class is offered, because a sideways move on an assumption can break realisability as a weakening can. `drop-assumption` completes the set.

The classes that only strengthen an assumption are left out: `drop-disjunct`, `drop-antecedent` and `narrow-literal` at a positive position of the assumption, and `justice-to-safety`. A stronger assumption makes the specification weaker, so it keeps a realisable base realisable, and composed with other faults it adds no conflict. The relation each edit records is that of the mutant specification to its base, as for a guarantee: a weakened assumption is `stronger` and a sideways move `sideways`. It reaches `index.tsv` and the `rule` of `seed.json` with the same meaning as for a guarantee edit.

Each edit keeps the assumption GR(1): it never reads a system variable (`sys` or `aux`) under `next`, and an `ini` assumption reads `env` variables alone. So the `m` of `widen-literal` and `narrow-literal` is a literal over an `env` variable, and `swap-signal` swaps an `env` variable for another of the same type. A system variable in the current state of a `G` or `GF` assumption may be swapped for another of its kind and type. As for a guarantee, no class adds `next`. `apply_seeded_edit` splices an edited `asm` body as it does a `gar`, keeping the label, comments and layout; `SeededEdit::m_assumption` says which side `m_slot` counts.

`sample-mutants --spectra-seeded --assumptions-only --edit-sizes ...` composes assumption faults alone: each step draws an assumption slot uniformly, then a class among that slot's faults (its drop included) and a fault of that class, and makes no separate drop draw. Edits can stack on one slot. A drop removes the `asm` from the text the next step reads, so a dropped slot is out of the draw, and a slot already edited in place loses its drop, so `index.tsv` and `seed.json` never list an edit the mutant no longer holds. Each step is labelled by its assumption's slot in the base, so a drop does not renumber the later steps. The guarantee draw keeps its old labels: a second drop there is labelled by its slot after the first. Without the flag every draw is as before, and `examples/spectra-seeded` is reproduced byte for byte. `scripts/seed_corpus.py --lang spectra --assumptions-only` passes the flag through, writes to `examples/spectra-assumption-seeded` and works in `build-spectra-assumption-seeded` by default (for `--merge` too), skips a base without an `asm` (naming it on stderr, as it does a base outside the guarantee range), and draws with the default seed 20261211, not the guarantee stratum's 20261210, so the two strata are independent. The filters are the same, so the single-guarantee filter still needs two `gar` constraints.

`apply_seeded_edit` writes a mutant by splicing: the parser keeps each constraint's source offsets through the comment stripper, and the edited body, printed with every binary operator parenthesised, replaces the original from its kind word to its `;`. A dropped assumption loses its text from keyword to `;`. Comments, imports and layout elsewhere are kept as written. `sample-mutants --spectra-seeded` writes every single fault, or with `--edit-sizes` composes them as `--tlsf-seeded` does, drawing one guarantee's faults at a time as the PSP draw does. `scripts/seed_corpus.py --lang spectra` filters them, counting `gar` constraints as guarantees and building each single at Spectra level, so the locked entries stay in place.

## Testing

The `spectra_parser` suite lives in `test/spectra/parser_tests.cpp`. The `spectra_seeding` suite (`test/spectra/seeding_tests.cpp`) covers each fault class, the locked entries, the GR(1) shape, and a round trip: every fault of three vendored SYNTECH17 bases, spliced and read again, gives the TLSF of the same edit made on the parsed file. It checks the assumption faults the same way, with their classes, the classes left out, the pool rule, the relation and the splice, and runs the round trip over every assumption fault of the same three bases. The fifth case of the libFuzzer `parser` target (`fuzz/parser_fuzzer.cpp`) runs `spectra::read`, `tlsf::write` and `tlsf::parse` in turn, and checks equality with the locks cleared, since TLSF has no syntax for a lock. The vendored corpus is `examples/spectra-syntech/`: 184 files from the spectra-specs repository at commit aa9ddb4, covering SYNTECH15, SYNTECH17, SYNTECH20, forklift and cimattiAnalyzing, with its `LICENSE`.

Each locked entry and each refusal marks a place where Spectra's reading and TLSF's would otherwise drift apart.
