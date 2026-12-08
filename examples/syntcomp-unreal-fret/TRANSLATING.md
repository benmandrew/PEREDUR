# Translating the SYNTCOMP unrealisable corpus to FRETISH

Each of the 413 specifications under `examples/syntcomp-unreal/<name>/spec.tlsf` gets either a FRETISH translation whose lowering is logically equivalent to the TLSF formula, or a record that says why no translation exists. A translation is judged by `scripts/syntcomp_fret_check.py`, which asks BLACK and SPOT whether `orig xor fret` is satisfiable. Nothing here is accepted on argument alone.

## Files per specification

Everything lives in `examples/syntcomp-unreal-fret/<name>/`. Queries and results are large, so they stay untracked under `experiments/syntcomp-unreal-fret/work/`.

- `spec.json` is the FRETISH translation, in the format of `examples/fsm/spec.json`.
- `atoms.json` maps each readable atom name to its TLSF name, as `{"readable": "original"}`. It must be a bijection, cover every declared atom, and keep every atom on its TLSF side (inputs stay inputs).
- `lift.json` is needed only for the lift class below: `{"assume": ..., "g0": ..., "g1": ...}` in the original atom names. TLSF syntax (`&&`, `||`) is fine, since SPOT reads it.
- `unrepresentable.json` replaces the files above when no translation exists: `{"conjunct": "<SECTION> <the TLSF conjunct, verbatim>", "reason": "<why no FRETISH form exists>"}`.
- `notes.md` is optional, one line per rewrite that is not obvious from the source.

## What the TLSF means

`build/ltl <spec.tlsf>` prints the lowering, and its `combined LTL` line is the formula the check compares against. Basic TLSF lowers as `(ASSUME conjuncts) -> (G(ASSERT conjuncts) & GUARANTEE conjuncts)`. Every ASSERT conjunct therefore holds at every step, and every GUARANTEE conjunct holds from tick 0.

## What FRETISH can say

A FRETISH requirement has a *condition* and a *response*, both propositional, and all its temporal structure comes from three fields: the condition type, the timing, and the scope. A specification lowers as `(A1 & ... & An) -> (G1 & ... & Gm)`, or as the guarantees alone when there are no assumptions. Run `build/ltl spec.json` to see each requirement's English rendering and LTL.

For a Global-scope requirement with condition `C`, response `r` and timing body `B(r)`:

| Condition type | Lowering |
|---|---|
| `continual` | `G(C -> B(r))` |
| `trigger` | `G((!C & X C) -> X B(r)) & (C -> B(r))`, that is, on each rising edge of `C` and at tick 0 if `C` holds |
| `trigger` with `C = true` | `true -> B(r)`, which binds tick 0 only. Use it for initial conditions and for formulas not under `G` |

| Timing (`"type"`) | `B(r)` |
|---|---|
| `Immediately` | `r` |
| `NextTimepoint` | `X r` |
| `Eventually` | `F r` |
| `Always` | `G r` |
| `WithinTicks`, `"ticks": n` | `r` at some tick in `[0, n]` |
| `ForTicks`, `"ticks": n` | `r` at every tick in `[0, n]` |
| `AfterTicks`, `"ticks": n` | `!r` at ticks `0..n`, then `r` at tick `n+1` |
| `Until`, `"stop": s` | `r W s` (weak) |
| `Before`, `"stop": s` | `r R !s` |

Scopes (`"scope": {"type": "In", "mode": "m"}` and seven others) add an interval around the requirement. They are documented in `docs/dev/fretish-scopes.md`, and a mode must also be listed in `"modes"`. They are rarely needed here, but they are allowed when the checker confirms the result.

## How to translate

Aim for the most readable FRETISH that is equivalent, keeping one requirement per source conjunct where possible. That way slot *i* of a repair stays comparable with conjunct *i* of the TLSF run. A conjunct may be split into several requirements or rewritten freely, because the check compares whole formulas. Equivalences that often help:

- `G(a -> X b)` with `a` and `b` propositional is `continual a, NextTimepoint b`. `G(X a -> b)` is the contrapositive `G(!b -> X !a)`.
- `G((a & X b) -> X c)` is `G(a -> X(b -> c))`, which is `continual a, NextTimepoint (b -> c)`.
- `G F p` is `continual true, Eventually p`. `!F G (a & X b)` is `G F(!a | !b)`, because `G F` distributes over `|` and `G F X q == G F q`.
- `G(a -> F b)` with `a` an output may still be written as-is: conditions may mention outputs.
- A conjunct that another conjunct already implies may be dropped, and an extra clause may be added if the rest of the formula implies it. The full-arbiter template in `scripts/syntcomp_fret_arbiters.py` uses this: its trigger adds a tick-0 clause that a guarantee already implies.
- A biconditional between propositional formulas is fine inside a response. Simplify the TSL encoding of "exactly one update per cell" into a readable form, such as `(a | b) & !(a & b)`.

## Combinations of requirements

A *combination* replaces one source conjunct with two or more FRETISH requirements that are needed together, such as the After-scope construction below. Combinations are allowed, but each must be strongly justified and minimal (user decision, 2026-12-03). Declare every combination in `<name>/combos.json`:

```json
{"combos": [{"section": "assumptions", "indices": [4, 5],
             "source": "<the TLSF conjunct, verbatim>",
             "justification": "<why the members together equal the source, case by case>"}]}
```

`indices` are positions in that section of `spec.json`. A justification covers every case of the source obligation and names the requirement that discharges each case, as `onecounterguia1/combos.json` does. For each member, `syntcomp_fret_check.py lower` also emits a `drop_<section>_<i>` query, which is the spec with that member removed. All drop queries must come back `different`. A member that can be dropped without changing the meaning makes the spec `not-minimal`, and the report counts that as a failure. Prefer a single requirement whenever one exists, and do not use a combination to split a conjunct for readability alone. Several requirements that each mirror their own source conjunct are not a combination.

The first pass found more identities, each confirmed by the solver on at least one specification:

- `G(d -> X B)`, where `B` is a timing body (`e R !p`, `b W c`), has an exact FRETISH form in two requirements. (1) `continual d, NextTimepoint (d -> <one-step part of B>)` covers runs of consecutive `d`; the one-step part is `!p` for `e R !p` and `b | c` for `b W c`. (2) `scope After d, trigger !d, timing B`: the After scope opens at the first falling edge of `d`, so the trigger's tick-0 clause lands on that edge and every later rising edge of `!d` follows a `d`. `d` must be listed in `"modes"` as well as in its atom list. See `onecounterguia1/` and its `notes.md`.
- `G(c -> X F q)` is `[after c, trigger !c, eventually q]` plus `[continual true, eventually (!c | q)]`. The second member can be dropped when an assumption gives `G F !c`.
- `G(c -> X(p U q))` is `G(c -> X(p W q)) & G(c -> X F q)`: the After-scope pair for the weak part, plus the members above for the eventuality. See `lilydemo01/` (four members) and the prioritized arbiters (three).
- `G(c -> X F[0,n-1] r)`, a response 1 to n ticks later, is `[whenever c, within n ticks r]` plus, with `d = c & r`, `[after d, upon !d, within n-1 ticks r]`. See `lilydemo04-modified/`.
- An exact delay `G(p -> X X X X p)` can sometimes be rewritten using the rest of the formula, for example to `G(p -> X(!p & X(!p & X(!p & X p))))`, which is one `after p, upon !p, after 2 ticks p` requirement. `moddifiedledmatrix4x` uses it, but its check timed out, so it is not in this corpus.
- `G(p -> X F p)` is `G F p | G !p`, which is `scope After p, continual true, Eventually p`.
- `G(p W q)` is `G(p | q)`, so `G((a -> X b) W c)` is `continual (a & !c), NextTimepoint b`. `G(x R y)` is `G y`.
- `G(p -> X(q W p))` is `G(p -> G(q | p))`, which is `continual p, Always (q | p)`.
- When the whole formula is `A -> false` (or `g0 & (A -> false)` in the lift), an assumption with no FRETISH form may move to the guarantees as its negation, since `(A1 & A2) -> false` is `A1 -> !A2`. Write `g1 = false` as a guarantee `trigger true, Immediately false`.
- The TSL rule for a cell with three or four updates is "exactly one of them", written as a disjunction of one-hot terms.

These identities explain most of the first pass's blockers, but none of them is a proof of impossibility: `F(x R y) == F(x & y) | F G y` and `F(p W q) == F q | F G p`, so `G(c -> F(x R y))` is `F G y | G(c -> F(x & y))`, a disjunction with `F G`.

A specification is *unrepresentable* when one conjunct (after any rewrite that uses the rest of the formula) has no FRETISH form. Typical blockers in this corpus:

- a response due exactly `k >= 2` ticks after its condition, such as `X X p`
- a condition that spans two ticks and that no rising edge or contrapositive captures
- a strong until (`U`), or a release (`R`), nested under `X` or under another temporal operator
- `F G p` as a guarantee, or any temporal operator nested more than one level deep, when no identity removes it
- a biconditional or disjunction between temporal formulas, or an obligation that starts at tick 1 (`X G ...`)

Try the rewrites before recording a blocker. Name the blocking conjunct verbatim, and give a reason that someone can check.

## The lift class

The 101 TSL-converted specifications put everything in GUARANTEE, as `G0 & (A -> G1)`. `G0` is usually the TSL rule that each cell takes exactly one update per step. FRETISH can only write `A -> (G0 & G1)`, which is strictly weaker, so the strict check fails. For these, write `A`'s conjuncts as assumptions and `G0`'s and `G1`'s conjuncts as guarantees, then add `lift.json` with `assume = A`, `g0 = G0` and `g1 = G1`, copied from the TLSF. The checker then confirms three equivalences: `orig == g0 & (assume -> g1)`, the FRETISH assumptions `== assume`, and the FRETISH guarantees `== g0 & g1`. If all three hold, the class is `equivalent-after-lift`. When the GUARANTEE section has several unconditional conjuncts, put all of them in `g0`. When a conjunct such as `F x -> F y` is itself the implication, `A` is `F x` (see `underapproxdemo2/`, a worked example that passes). If an implication's antecedent cannot be written as FRETISH assumptions, the specification is unrepresentable.

## By parts

When the whole check of an arbiter instance times out, `<name>/parts.json` may split it. The TLSF formula is `A -> (G(asserts) & guarantees)`, and `G` distributes over `&`, so the formula is a conjunction under the assumptions. Each part pairs one TLSF conjunct `t` with the requirements `f` that translate it, and is checked as `(ctx -> t) == (ctx -> f)`. The checker refuses a `parts.json` unless:

- the conjuncts it reads from `ltl` rebuild the combined LTL exactly;
- every conjunct and every requirement is in exactly one part;
- each context names only earlier parts or ASSUME conjuncts, and an assumption part uses only ASSUME conjuncts.

A lift query that times out may be split the same way, under the key `lift_assume` or `lift_guarantee`. Both sides of a lift query are conjunctions, so a part pairs source conjuncts (by index into the split that `split_conjuncts` makes: flattening `&` and distributing `G` over `&`) with requirements, with contexts drawn from earlier parts. Contexts must be acyclic. With circular contexts, `p` and `true` pass as two parts under each other's context, yet they differ. When every part is equivalent and every drop query is `different`, the translation is right, but it is classed `unverified` and gets `unverified.json`, which leaves it out of every corpus (user decision, 2026-12-08; it was `equivalent-by-parts` from 2026-12-03). Repair asks whole-specification implication queries, so a specification whose whole equivalence query neither solver settles is a poor subject. `scripts/syntcomp_fret_parts.py` writes the arbiters' parts, and its docstring lists the three contexts it uses.

## Atom names

Use lower_snake_case for every atom. ltlsynt never matches an input with an uppercase letter, and an uppercase `F`, `G` or `X` followed by a letter is read as an operator. Make names readable by decoding the TSL mangling:

- `p0` opens a predicate and `u0` an update `[cell <- term]`
- `2` stands for a space or hyphen in a name
- `29` is `.`
- `0f1d` opens a function application and `1b` closes it

For example, `u02roomlight29light0f1d2roomlight29turn2on1b` is `[roomlight.light <- roomlight.turnOn()]` and becomes `light_turn_on`. `u0counter0counter` is the self-update `[counter <- counter]` and becomes `counter_keep`. A predicate such as `p0p0in2range0f1dinc0counter1b` becomes `in_range_inc_counter`. Every name must be unique, and keep names consistent within a family.

## Checking

Never run a solver on this machine. Lowering is cheap and runs here, while solving runs on a lab host:

```sh
W=experiments/syntcomp-unreal-fret/work
python3 scripts/syntcomp_fret_check.py lower examples/syntcomp-unreal examples/syntcomp-unreal-fret $W/<batch>.json --only <name>[,<name>...]
scripts/syntcomp_fret_remote.sh run $W/<batch>.json av2 4 300
python3 scripts/syntcomp_fret_check.py report examples/syntcomp-unreal examples/syntcomp-unreal-fret $W/<batch>.json $W/<batch>.results.jsonl $W/<batch>.csv
```

Use at most 4 jobs per call. `syntcomp_fret_remote.sh run` waits for the result, so start it with `run_in_background` and wait for the notification. A query counts as equivalent when either tool proves it and neither refutes it; `different` from either tool means the translation is wrong. BLACK often times out on equivalence proofs that SPOT settles, which is expected. When BLACK refutes a query, it has found a trace that tells the two formulas apart, and that trace is the place to start looking. When both tools time out at 300 s, leave the translation for the final run, which allows 900 s, and mention it in your report. A query that still times out at 900 s is final: the report classes the spec `timed-out`, with no confirmed translation. `scripts/syntcomp_fret_split.py` spreads a large queries file over several hosts, and it reuses every decisive verdict and 900 s timeout already in a results file beside it.
