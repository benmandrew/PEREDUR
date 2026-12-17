#!/usr/bin/env python3
"""Generate TOML config files for all experiment sweeps.

Writes one file per (selection scheme, sweep, level) to
experiments/configs/<scheme>/[wkoff/]log/. Safe to re-run — existing files are
overwritten.

The scheme lives in the directory rather than the filename because
run_experiments.py parses (sweep, level) out of the filename, and it reads the
scheme back off the parent directory. Every sweep is generated once per scheme,
which makes selection_scheme a factor of the design rather than a constant.

Usage:
    python scripts/gen_configs.py                       # the standard grid
    python scripts/gen_configs.py --schemes nsga2-apportion  # one scheme only
    python scripts/gen_configs.py --sweeps A C          # specific sweeps
    python scripts/gen_configs.py --sweeps C --levels default,status-only
                                                        # specific levels only
    python scripts/gen_configs.py --generations 40 --population-size 1000 \\
        --out-dir experiments/configs-cj-large          # a larger operating point
    python scripts/gen_configs.py --weakening off       # nest under <scheme>/wkoff/
"""

import argparse
from pathlib import Path

CONFIGS_DIR = Path(__file__).parent.parent / "experiments" / "configs"

# Selection schemes the whole grid is duplicated across. Every generated config
# pins the scheme explicitly rather than relying on the config.hpp default.
# nsga2-truncate is not offered: the binary is retiring it, so a new grid runs
# nsga2-apportion, and weighted stays as the comparison arm.
#
# Each string here is also a config *directory* name: scheme_of() in
# run_experiments.py reads it back into the `selection` column of every results
# CSV, and that column joins KEY_FIELDS in merge_experiments.py -- the natural
# key for resume and merge. config_io.cpp rejects the old spellings "nsga2" and
# "nsga2-replicate" of the two NSGA-II schemes.
SCHEMES: list[str] = ["nsga2-apportion", "weighted"]

# Schemes --schemes accepts beyond the default pair. random is the undirected
# baseline of the FRETISH order-search evaluation: it shuffles parents and
# survivors and reads no objective. It is offered but never emitted by
# default, so a grid generated without --schemes stays byte-identical.
EXTRA_SCHEMES: list[str] = ["random"]

# The weakening directory names a state and sets none: the binary never weakens
# and no config states a key. The directory stays because `weakening` is one of
# merge_experiments.KEY_FIELDS: weakening_of() in run_experiments.py reads it
# back into that column and attributes a flat config to LEGACY_WEAKENING
# ("wkon"). A new campaign therefore passes --weakening off.
WEAKENINGS: dict[str, list[str]] = {
    "off": ["wkoff"],
}

# Every config runs the logarithmic metric, the only one the binary has, and
# nests under a log/ directory. The TOML no longer names it, since the binary
# warns about the retired key. The directory is not decoration: `metric` is
# one of merge_experiments.KEY_FIELDS, metric_of() in run_experiments.py reads
# it back off the path, and a flat config is attributed to LEGACY_METRIC
# ("direct"), which would mislabel every row. METRIC_DIR is the short CSV label.
METRIC_DIR = "log"

# No repair-mode directory is written: monolithic repair is the only mode left,
# and repair_mode_of() reads a config without one as LEGACY_REPAIR ("mono"),
# which is correct.

# Mirrors the built-in defaults from include/config.hpp. Every entry tracks the
# binary except those enumerated below, and check_config_schema.py enforces
# that: it walks this table against example-config.toml, which is generated
# with the binary's defaults, and fails on any key that is neither mapped to a
# TOML path nor listed there as exempt. A
# key whose C++ default moves is therefore corrected here rather than noticed
# later — which matters most for the VINTAGE_KEYS, since --pin-vintage writes
# *these* values into the generated configs.
#
# The deliberate divergences, and why each one does not follow the binary:
#
#   * weight_syntactic / weight_semantic / weight_status — pinned 0.33 each;
#     config.hpp reads 0.1 / 0.2 / 0.7, AuRUS's weights. These three are emitted
#     *unconditionally* into every config, so every archived config states them
#     and is self-describing about them. Following the binary would change the
#     emitted values and break comparability with every past grid, and would buy
#     nothing, since no archived config was ever silent about them.
#   * ltlsynt_timeout_ms / ltl2tgba_timeout_ms / max_scoring_failure_rate — 0
#     and 0.0 are "do not emit" sentinels read by make_toml, not mirrors of
#     config.hpp's 10000 ms, 60000 ms and 0.15. A campaign that needs a cap sets
#     one; everything else inherits the binary's.
DEFAULTS: dict = {
    "generations": 10,
    "population_size": 200,
    "selection_scheme": "nsga2-apportion",
    "crossover_rate": 0.1,
    "mutation_rate": 1.0,
    # Fraction of the population carried over verbatim, mirroring config.hpp.
    # Emitted into [genetic] only when a sweep overrides it (see make_toml), so
    # every existing grid stays byte-identical; the elitism sweep (R) crosses it
    # because carrying elites over re-injects exact duplicates, which is the
    # mechanism the replicate scheme exists to undo.
    "elitism_rate": 0.1,
    # FRETISH only: the probability crossover picks join, meet or relink from
    # the pair's verdicts, and whether selection demotes a realizable candidate
    # proved strictly weaker than another. Emitted into [genetic] only when a
    # sweep overrides them (see make_toml), so existing grids stay
    # byte-identical.
    "p_order_crossover": 0.0,
    "maximality_demotion": False,
    # With maximality_demotion: remove the flagged candidate at survivor
    # selection instead of demoting it. Emitted only when a sweep overrides it,
    # like maximality_demotion.
    "maximality_removal": False,
    # FRETISH only, under nsga2-apportion: the diversity mechanisms of
    # feat/diversity-mech (front spreading, a novelty objective or the novelty
    # count as a within-front tie-breaker, and a spread first generation). Emitted into [genetic] only when a sweep overrides
    # them (see make_toml).
    "crowding": "objective",
    "novelty": False,
    "novelty_tiebreak": False,
    "spread_init": False,
    "weight_syntactic": 0.33,
    "weight_semantic": 0.33,
    "weight_status": 0.33,
    # FRETISH only: the weights of the one field a mutation rewrites, drawn
    # among the fields the requirement has. A field at 0 is never drawn.
    "p_trigger": 0.5,
    "p_response": 0.5,
    "p_timing": 0.15,
    # FRETISH only: the weights of moving the condition type, and the scope,
    # along its implication order. Emitted into [mutation] only when a sweep
    # overrides them (see make_toml), so the standard grids stay
    # byte-identical; both are in VINTAGE_KEYS.
    "p_condition_type": 0.15,
    "p_scope": 0.15,
    # FRETISH only: the weight of rewriting the stop of an until or before
    # timing, on a requirement that has one. Emitted into [mutation] only when
    # a sweep overrides it.
    "p_stop": 0.15,
    # Probability a mutation appends a new environment (fairness) assumption
    # rather than rewriting an existing requirement/section. Emitted into
    # [mutation] only when a sweep overrides it (see make_toml), so the standard
    # grids stay byte-identical.
    "p_add_assumption": 0.05,
    # The mirror action: delete one guarantee. Emitted into [mutation] only when
    # a sweep overrides it (see make_toml), like p_add_assumption. At 0 it costs
    # no draw, so a run reproduces one from before the operator existed.
    "p_remove_guarantee": 0.05,
    # Aim mutation's slot draw by the parent's status. Emitted into
    # [mutation] only when a sweep overrides it (see make_toml), so an
    # archived config that omits it ran with blame off.
    "blame_targeted_slots": True,
    # Under blame_targeted_slots: narrow a realizable parent too.
    # Emitted into [mutation] only when a sweep overrides it (see make_toml).
    "blame_realizable": True,
    # FRETISH only: gate mutation's direction on the parent's status. Emitted
    # into [mutation] only when a sweep overrides it (see make_toml).
    "direction_gated": False,
    # FRETISH only, under direction_gated: how a realizable parent strengthens
    # ("towards", "free" or "exchange"). Emitted into [mutation] only when a
    # sweep overrides it (see make_toml).
    "gate_realizable": "exchange",
    # FRETISH only: scale the share of large moves by the parent's status, and
    # bisect a realizable parent's timing steps under direction_gated. Emitted
    # into [mutation] only when a sweep overrides them (see make_toml).
    "step_scaling": 0.0,
    "bisect_steps": False,
    # FRETISH only: weight the rewrite slot draw by coverage, and skip (or,
    # with flip_sideways, rewrite sideways) a slot that flipped realizability
    # within the last flip_tabu generations. Emitted into [mutation] only when
    # a sweep overrides them (see make_toml).
    "slot_coverage": False,
    "flip_tabu": 0,
    "flip_sideways": False,
    "default_bound": 20,
    "run_implication": True,
    # What the final implication filter means by one spec implying another,
    # and the per-generation check for guarantees the assumptions alone make
    # true. Emitted into [filters] only when a sweep overrides them (see
    # make_toml).
    "implication_order": "pair",
    "assumption_vacuity": True,
    # FRETISH only: drop proved strengthenings of parents the realizability
    # memo shows unrealizable. Emitted into [filters] only when a sweep
    # overrides it (see make_toml).
    "parent_verdict": False,
    # FRETISH only: climb each gated repair towards the original, under how
    # many step orders. Emitted into [filters] only when a sweep overrides
    # them (see make_toml).
    "climb_output": True,
    "climb_orders": 1,
    # Keys in VINTAGE_KEYS must follow the binary rather than be pinned, because
    # VINTAGE_KEYS sources its written-out values from this table -- a stale
    # entry here is a wrong value written into every config generated with
    # --pin-vintage, by the mechanism that exists to stop a moved default going
    # unrecorded. check_config_schema.py enforces the agreement for every key
    # of this table that is not deliberately exempt.
    "black_timeout_ms": 1000,
    # Mirrors include/config.hpp. Emitted into [fitness] only when a sweep
    # overrides it (see make_toml), so every existing grid stays
    # byte-identical; it is in VINTAGE_KEYS.
    "status_grading": "mrs",
    # Mirrors include/config.hpp. Emitted into [fitness] only when a sweep
    # overrides it (see make_toml), so every existing grid stays
    # byte-identical.
    "mrs_admission_order": "degree",
    # TLSF-only [tlsf.mutation] split (see config.hpp). Emitted only when a sweep
    # overrides one of them (see make_toml), so the FRETISH and A/B TLSF grids
    # stay byte-identical to the pre-factor output. They divide mutation's
    # budget between the environment (assumption) and guarantee sides.
    "p_assumption": 0.3,
    "p_temporal": 0.2,
    # The monotone arm and the clone-an-assumption branch of p_add_assumption
    # (see config.hpp). Each is emitted only when a sweep overrides it (see
    # make_toml), so existing grids stay byte-identical. p_monotone sits under
    # [mutation], is read by both paths, and is in VINTAGE_KEYS.
    "p_monotone": 0.25,
    "p_clone_assumption": 0.25,
    # Per-call ltlsynt timeout in ms; 0 = no timeout, matching config.hpp.
    # Emitted only when positive, so the standard grids stay byte-identical. The
    # heavy TLSF specs set it to cut ltlsynt's multi-minute realizability tail.
    "ltlsynt_timeout_ms": 0,
    # Per-call ltl2tgba (model-counting) timeout in ms; 0 = no timeout, matching
    # config.hpp. Emitted only when positive. The counting-path -D determinization
    # blows up super-exponentially on some deep formulae; the TLSF campaign sets
    # it to cut the multi-GB, hours-long counting tail.
    "ltl2tgba_timeout_ms": 0,
    # 0 = fall back to config.hpp's 0.05. Emitted only when positive, so the
    # standard grids stay byte-identical. The TLSF one-hot encodings mutate into
    # tautological guarantees that SPOT 2.15.1's ltl2tgba rejects (exit 2); the
    # circuit breaker drops them, but at the smallest population the default 0.05
    # tolerance floors to 1 and aborts the run, so the campaign raises it.
    "max_scoring_failure_rate": 0.0,
    # Wall-clock deadline for the whole run in seconds; 0 = no deadline,
    # matching config.hpp. Emitted into [genetic] only when positive (see
    # make_toml), so the standard grids stay byte-identical. A run past the
    # deadline stops itself at the next generation boundary and writes its
    # output normally, which is what separates it from the harness's external
    # timeout_caps kill: a killed run leaves only a stats-only run.json
    # (stopped_by "killed"), no repairs, and is censored. A campaign setting this must still leave the profile's
    # cap well above it, the deadline interrupting neither the filters, the
    # scoring, nor the final realizability gate.
    "max_wall_s": 0,
    # What ends the search. "generations" is config.hpp's default and make_toml's
    # "emit nothing" sentinel, so the standard grids stay byte-identical;
    # "individuals" caps the run at `max_individuals` bred offspring instead,
    # reproducing AuRUS's own stopping rule (GA_MAX_NUM_INDIVIDUALS, 1000 in the
    # drivers behind its published numbers). Only an offspring differing from the
    # parent it was bred from counts, matching AuRUS's !chromosome.equals(mutated).
    # config_io.cpp rejects "individuals" with max_individuals = 0, so the two
    # keys are set together or not at all.
    "termination": "generations",
    # The cap for termination = "individuals". Emitted only when positive.
    # Matching AuRUS means matching its population too: it breeds 1000 offspring
    # at GA_POPULATION_SIZE = 100, so the cap alone at a different population
    # buys a different number of generations for the same number of individuals.
    "max_individuals": 0,
    # The controller store's two gates, mirroring config.hpp: the fewest
    # guarantees a FRETISH realizability query needs before stored
    # controllers are tried on it (0 turns the store off), and how long the
    # startup screen's input query must take, in ms. Emitted into [runtime]
    # only when a sweep overrides them (see make_toml). Sweep F pins the
    # screen gate at 150 ms (see _final_sweep).
    "controller_reuse_min_guarantees": 10,
    "controller_reuse_min_screen_ms": 40,
    # The engine that decides realizability queries, mirroring config.hpp.
    # Emitted into [runtime] only when a sweep overrides it or --pin-vintage
    # writes it (see make_toml); it is in VINTAGE_KEYS.
    "realizability_backend": "escalate",
    # The engine that counts traces for semantic similarity, mirroring
    # config.hpp. Emitted into [runtime] only when a sweep overrides it (see
    # make_toml).
    "trace_counter": "dfa",
    # Scoring thread pool size. 0 is make_toml's "emit nothing" sentinel rather
    # than a mirror of config.hpp, whose default is available_parallelism() and
    # so has no literal to track. Emitted into [runtime] only when positive, so
    # the standard grids stay byte-identical. A config that states it also keeps
    # run_experiments.py's own per-run cap off it -- derive_config there fills in
    # for a config that says nothing and defers to one that does not.
    "parallel": 0,
}


def _fmt(v: object) -> str:
    if isinstance(v, bool):
        return "true" if v else "false"
    if isinstance(v, float):
        s = f"{v:.6g}"
        return s if "." in s else s + ".0"
    return str(v)


def make_toml(overrides: dict, defaults: dict = DEFAULTS) -> str:
    # Per-level overrides win over `defaults`, so --generations/--population-size
    # shift the operating point of every sweep that leaves those keys alone
    # without flattening sweeps A/B, which vary exactly those keys per level.
    d = {**defaults, **overrides}
    return "\n".join([
        "[genetic]",
        f"generations     = {d['generations']}",
        f"population_size = {d['population_size']}",
        f'selection_scheme = "{d["selection_scheme"]}"',
        f"crossover_rate  = {_fmt(d['crossover_rate'])}",
        f"mutation_rate   = {_fmt(d['mutation_rate'])}",
    ] + ([f"elitism_rate    = {_fmt(d['elitism_rate'])}"]
         if "elitism_rate" in overrides else []) + (
        [f"p_order_crossover = {_fmt(d['p_order_crossover'])}"]
        if "p_order_crossover" in overrides else []) + (
        [f"maximality_demotion = {_fmt(d['maximality_demotion'])}"]
        if "maximality_demotion" in overrides else []) + (
        [f"maximality_removal = {_fmt(d['maximality_removal'])}"]
        if "maximality_removal" in overrides else []) + (
        [f'crowding = "{d["crowding"]}"']
        if "crowding" in overrides else []) + (
        [f"novelty = {_fmt(d['novelty'])}"]
        if "novelty" in overrides else []) + (
        [f"novelty_tiebreak = {_fmt(d['novelty_tiebreak'])}"]
        if "novelty_tiebreak" in overrides else []) + (
        [f"spread_init = {_fmt(d['spread_init'])}"]
        if "spread_init" in overrides else []) + (
        [f"max_wall_s      = {d['max_wall_s']}"]
        if d.get("max_wall_s") else []) + (
        [f'termination     = "{d["termination"]}"']
        if d.get("termination", "generations") != "generations" else []) + (
        [f"max_individuals = {d['max_individuals']}"]
        if d.get("max_individuals") else []) + [
        "",
        "[fitness]",
        f"weight_syntactic = {_fmt(d['weight_syntactic'])}",
        f"weight_semantic  = {_fmt(d['weight_semantic'])}",
        f"weight_status    = {_fmt(d['weight_status'])}",
    ] + ([
        f'status_grading   = "{d["status_grading"]}"',
    ] if "status_grading" in overrides else []) + ([
        f'mrs_admission_order = "{d["mrs_admission_order"]}"',
    ] if "mrs_admission_order" in overrides else []) + [
        "",
        "[mutation]",
        f"p_trigger  = {_fmt(d['p_trigger'])}",
        f"p_response = {_fmt(d['p_response'])}",
        f"p_timing   = {_fmt(d['p_timing'])}",
    ] + ([f"p_condition_type = {_fmt(d['p_condition_type'])}"]
         if "p_condition_type" in overrides else []) + (
        [f"p_scope = {_fmt(d['p_scope'])}"]
        if "p_scope" in overrides else []) + (
        [f"p_stop = {_fmt(d['p_stop'])}"]
        if "p_stop" in overrides else []) + (
        [f"p_monotone = {_fmt(d['p_monotone'])}"]
        if "p_monotone" in overrides else []) + (
        [f"p_add_assumption = {_fmt(d['p_add_assumption'])}"]
        if "p_add_assumption" in overrides else []) + (
        [f"p_remove_guarantee = {_fmt(d['p_remove_guarantee'])}"]
        if "p_remove_guarantee" in overrides else []) + (
        [f"blame_targeted_slots = {_fmt(d['blame_targeted_slots'])}"]
        if "blame_targeted_slots" in overrides else []) + (
        [f"blame_realizable = {_fmt(d['blame_realizable'])}"]
        if "blame_realizable" in overrides else []) + (
        [f"direction_gated = {_fmt(d['direction_gated'])}"]
        if "direction_gated" in overrides else []) + (
        [f'gate_realizable = "{d["gate_realizable"]}"']
        if "gate_realizable" in overrides else []) + (
        [f"step_scaling = {_fmt(d['step_scaling'])}"]
        if "step_scaling" in overrides else []) + (
        [f"bisect_steps = {_fmt(d['bisect_steps'])}"]
        if "bisect_steps" in overrides else []) + (
        [f"slot_coverage = {_fmt(d['slot_coverage'])}"]
        if "slot_coverage" in overrides else []) + (
        [f"flip_tabu = {d['flip_tabu']}"]
        if "flip_tabu" in overrides else []) + (
        [f"flip_sideways = {_fmt(d['flip_sideways'])}"]
        if "flip_sideways" in overrides else []) + [
        "",
        "[model_counting]",
        f"default_bound = {d['default_bound']}",
        "",
        "[filters]",
        f"run_implication = {_fmt(d['run_implication'])}",
    ] + ([f'implication_order = "{d["implication_order"]}"']
         if "implication_order" in overrides else []) + (
        [f"assumption_vacuity = {_fmt(d['assumption_vacuity'])}"]
        if "assumption_vacuity" in overrides else []) + (
        [f"parent_verdict = {_fmt(d['parent_verdict'])}"]
         if "parent_verdict" in overrides else []) + (
        [f"climb_output = {_fmt(d['climb_output'])}"]
        if "climb_output" in overrides else []) + (
        [f"climb_orders = {d['climb_orders']}"]
        if "climb_orders" in overrides else []) + [
        "",
        "[runtime]",
        f"black_timeout_ms = {d['black_timeout_ms']}",
    ] + ([f"parallel = {d['parallel']}"]
         if d.get("parallel") else []) + (
        [f"controller_reuse_min_guarantees = "
         f"{d['controller_reuse_min_guarantees']}"]
        if "controller_reuse_min_guarantees" in overrides else []) + (
        [f"controller_reuse_min_screen_ms = "
         f"{d['controller_reuse_min_screen_ms']}"]
        if "controller_reuse_min_screen_ms" in overrides else []) + (
        [f'realizability_backend = "{d["realizability_backend"]}"']
        if "realizability_backend" in overrides else []) + (
        [f'trace_counter = "{d["trace_counter"]}"']
        if "trace_counter" in overrides else []) + (
        [f"ltlsynt_timeout_ms = {d['ltlsynt_timeout_ms']}"]
        if d.get("ltlsynt_timeout_ms") else []) + (
        [f"ltl2tgba_timeout_ms = {d['ltl2tgba_timeout_ms']}"]
        if d.get("ltl2tgba_timeout_ms") else []) + (
        [f"max_scoring_failure_rate = {_fmt(d['max_scoring_failure_rate'])}"]
        if d.get("max_scoring_failure_rate") else []) + ([
        "",
        "[tlsf.mutation]",
        f"p_assumption = {_fmt(d['p_assumption'])}",
        f"p_temporal   = {_fmt(d['p_temporal'])}",
    ] + ([f"p_clone_assumption = {_fmt(d['p_clone_assumption'])}"]
        if "p_clone_assumption" in overrides else [])
        if overrides.keys() & {"p_assumption", "p_temporal",
                               "p_clone_assumption"}
        else []) + [
        "",
    ])


# ── Sweep definitions ────────────────────────────────────────────────────────

# Every sweep holds the other parameters at DEFAULTS, so exactly one level per
# sweep is byte-identical to the A/gen10 baseline. run_experiments.py aliases
# those onto the baseline run rather than executing them again, which is why
# each grid below includes its own default value as a level.

# Sweep A: vary generations (population_size fixed at 200)
SWEEP_A: list[tuple[str, dict]] = [
    ("gen5",  {"generations": 5}),
    ("gen10", {"generations": 10}),   # baseline
    ("gen15", {"generations": 15}),
    ("gen20", {"generations": 20}),
    ("gen30", {"generations": 30}),
    ("gen40", {"generations": 40}),
    ("gen60", {"generations": 60}),
    ("gen80", {"generations": 80}),
]

# Sweep B: vary population size (generations fixed at 10)
SWEEP_B: list[tuple[str, dict]] = [
    ("pop50",   {"population_size": 50}),
    ("pop75",   {"population_size": 75}),
    ("pop100",  {"population_size": 100}),
    ("pop150",  {"population_size": 150}),
    ("pop200",  {"population_size": 200}),   # baseline
    ("pop300",  {"population_size": 300}),
    ("pop500",  {"population_size": 500}),
    ("pop750",  {"population_size": 750}),
    ("pop1000", {"population_size": 1000}),
    ("pop1500", {"population_size": 1500}),
]

# Sweep C: vary fitness weight presets (generations=10, population_size=200)
SWEEP_C: list[tuple[str, dict]] = [
    ("default",         {}),
    ("syntactic-heavy", {"weight_syntactic": 0.8, "weight_semantic": 0.2}),
    ("semantic-heavy",  {"weight_syntactic": 0.2, "weight_semantic": 0.8}),
    ("status-only",     {"weight_syntactic": 0.0, "weight_semantic": 0.0,
                         "weight_status": 1.0}),
]

# Sweep R: vary elitism. Elitism carries the top fraction over verbatim, which
# re-injects exact duplicates into the pool -- the mechanism nsga2-replicate
# deduplicates away. Crossing the two states separates "replicate helps" from
# "replicate helps only where nothing else re-injects duplicates".
SWEEP_R: list[tuple[str, dict]] = [
    ("elit0",   {"elitism_rate": 0.0}),
    ("elit0.1", {"elitism_rate": 0.1}),   # config.hpp default
]

# Sweep O: the FRETISH order-directed search of 2026-10-31, one feature per
# arm. "base" has every feature off and "full" every feature on; "no-<f>" is
# full without feature f and "only-<f>" is base with f alone, so the sweep
# ablates in both directions. The gate arm carries bisect_steps, which acts
# only under direction_gated. The "on" values are the ones the 3-seed
# measurements in docs/dev/operators.md used. FRETISH only.
ORDER_FEATURES: list[tuple[str, dict]] = [
    ("xover",   {"p_order_crossover": 0.3}),
    ("climb",   {"climb_output": True}),
    ("demote",  {"maximality_demotion": True}),
    ("blame",   {"blame_targeted_slots": True}),
    ("gate",    {"direction_gated": True, "bisect_steps": True}),
    ("scale",   {"step_scaling": 1.0}),
    ("verdict", {"parent_verdict": True}),
]

# The pairs the 2026-11-16 pair arms remove together. The single-feature
# ablation points to overlap between these, through a shared step set
# (climb, gate), shared gutted targets (climb, demote) and one mutation call
# (blame, scale).
ORDER_PAIRS: list[tuple[str, str]] = [
    ("climb", "gate"),
    ("climb", "demote"),
    ("blame", "scale"),
]


# A feature key's value with the feature off, where the binary's default has
# since moved to on. The ablation sweeps read "off" from here before DEFAULTS,
# so a moved default cannot turn a feature on in a base or no-<f> arm.
FEATURE_OFF: dict = {
    "climb_output": False,          # default on since 2026-12-07
    "blame_targeted_slots": False,  # default on since 2026-12-08
}


def _off(key: str):
    return FEATURE_OFF.get(key, DEFAULTS[key])


def _order_sweep() -> list[tuple[str, dict]]:
    full: dict = {}
    for _, on in ORDER_FEATURES:
        full.update(on)
    # Every key is written in every arm, off as well as on, so no arm inherits
    # a default that a later commit may move.
    base = {k: _off(k) for k in full}
    levels: list[tuple[str, dict]] = [("base", dict(base)), ("full", dict(full))]
    for name, on in ORDER_FEATURES:
        levels.append((f"no-{name}", {**full, **{k: base[k] for k in on}}))
    for name, on in ORDER_FEATURES:
        levels.append((f"only-{name}", {**base, **on}))
    # full without a pair: an interaction between the two shows as the pair's
    # removal effect differing from the sum of its members' removal effects.
    features = dict(ORDER_FEATURES)
    for a, b in ORDER_PAIRS:
        off = {k: base[k] for k in {**features[a], **features[b]}}
        levels.append((f"no-{a}-{b}", {**full, **off}))
    return levels


SWEEP_O: list[tuple[str, dict]] = _order_sweep()


def _pruned_sweep() -> list[tuple[str, dict]]:
    """Two pruned defaults the seeded corpus (2026-11-13) pointed to.

    "lean" is full without demote, scale, xover and verdict, which showed no
    strength effect there; "climb-gate" is base with only climb and gate.
    "full-rerun" and "base-rerun" repeat full and base so that wall times
    compare under the same machine load as the pruned arms.
    """
    levels = dict(SWEEP_O)
    feats = dict(ORDER_FEATURES)
    base = levels["base"]
    lean = {**levels["full"]}
    for name in ("demote", "scale", "xover", "verdict"):
        lean.update({k: base[k] for k in feats[name]})
    return [("lean", lean),
            ("climb-gate", {**base, **feats["climb"], **feats["gate"]}),
            ("full-rerun", dict(levels["full"])),
            ("base-rerun", dict(base))]


SWEEP_P: list[tuple[str, dict]] = _pruned_sweep()


def _climb_orders_sweep() -> list[tuple[str, dict]]:
    """The paper's full at one and four climb orders, and six screen arms.

    The paper's full is peredur's remove-exchange of sweep D at e117a76
    (experiments/2026-11-18-fretish-exchange-rerun): sweep P's lean with
    maximality demotion and removal on, blame-targeted slots on, and the
    gate's exchange mode for realisable parents. Blame stays on as an engine
    optimisation (user, 19 Nov), so the arm is not remove-no-blame-exchange. "full-k1" climbs each repair in slot
    order alone, as that run did; "full-k4" also climbs it under three
    pseudo-random step orders. The other seven arms are full-k1 plus one
    diversity mechanism each: six from experiments/2026-11-19-diversity-screen-blame
    and novelty-tiebreak (experiments/2026-11-20-diversity-tiebreak).
    Every arm states climb_orders, maximality_removal and gate_realizable, so
    none inherits a default.
    """
    feats = dict(ORDER_FEATURES)
    full = {**dict(SWEEP_P)["lean"],
            "maximality_demotion": True,
            "maximality_removal": True,
            **feats["blame"],
            "gate_realizable": "exchange"}
    k1 = {**full, "climb_orders": 1}
    # The diversity screen (experiments/2026-11-19-diversity-screen-blame):
    # full-k1 plus one mechanism of feat/diversity-mech each.
    screen = [
        ("crowd-spec", {"crowding": "specification"}),
        ("novelty", {"novelty": True}),
        ("slot-coverage", {"slot_coverage": True}),
        ("spread-init", {"spread_init": True}),
        ("flip-tabu", {"flip_tabu": 5}),
        ("flip-sideways", {"flip_tabu": 5, "flip_sideways": True}),
    ]
    # The novelty count as a within-front tie-breaker in place of crowding,
    # keeping three objectives (experiments/2026-11-20-diversity-tiebreak).
    screen.append(("novelty-tiebreak", {"novelty_tiebreak": True}))
    return [("full-k1", k1), ("full-k4", {**full, "climb_orders": 4})] + [
        (name, {**k1, **on}) for name, on in screen]


SWEEP_K: list[tuple[str, dict]] = _climb_orders_sweep()

# Sweep F: the final engine of the FRETISH order-directed search (user, 20
# Nov), ablated over its four features. "full" is sweep K's full-k1 plus the
# novelty objective; "base" has the four off. The gate runs in exchange mode
# and remove is maximality removal under demotion, as in full-k1.
FINAL_FEATURES: list[tuple[str, dict]] = [
    ("climb",   {"climb_output": True}),
    ("gate",    {"direction_gated": True, "bisect_steps": True}),
    ("remove",  {"maximality_demotion": True, "maximality_removal": True}),
    ("novelty", {"novelty": True}),
]


def _final_sweep() -> list[tuple[str, dict]]:
    """The final engine's arms: base, full, every no-<f> and every only-<f>.

    Every arm states every mechanism key, on or off, so none inherits a
    default a later commit may move. Blame-targeted slots are on in every
    arm, as an engine optimisation the ablation does not vary. The controller
    store's screen gate is 150 ms in every arm, against the default 40: its
    gate reads the startup screen's ltlsynt time, which in
    experiments/2026-11-18-fretish-exchange-rerun was 441-942 ms on
    lift-plus-cruise-full (store on in every run, 69% of tries answered) and
    at most 47 ms on every other subject, so at 150 ms host load moves no
    subject across the gate. The random selection scheme runs base (random)
    and only-climb (random+climb) of this sweep.
    """
    feats = dict(FINAL_FEATURES)
    k1 = dict(SWEEP_K)["full-k1"]
    full = {**k1, **feats["novelty"]}
    # The mechanisms the ablation does not vary, stated at their values in
    # full-k1 or, where full-k1 is silent, at DEFAULTS.
    fixed = {k: DEFAULTS[k] for k in (
        "crowding", "novelty_tiebreak", "spread_init", "slot_coverage",
        "flip_tabu", "flip_sideways", "blame_realizable", "elitism_rate",
        "p_stop", "p_add_assumption", "p_remove_guarantee")}
    fixed.update({"blame_targeted_slots": True,
                  "controller_reuse_min_guarantees":
                      DEFAULTS["controller_reuse_min_guarantees"],
                  "controller_reuse_min_screen_ms": 150})
    full = {**fixed, **full, **fixed}
    on = {k: v for f in feats.values() for k, v in f.items()}
    base = {**full, **{k: _off(k) for k in on}}
    levels: list[tuple[str, dict]] = [("base", dict(base)), ("full", dict(full))]
    for name, keys in FINAL_FEATURES:
        levels.append((f"no-{name}", {**full, **{k: base[k] for k in keys}}))
    for name, keys in FINAL_FEATURES:
        levels.append((f"only-{name}", {**base, **keys}))
    return levels


SWEEP_F: list[tuple[str, dict]] = _final_sweep()

# Keys whose built-in default has changed at least once since campaigns began
# being archived. A generated config states a key only where a sweep overrides
# it, so everything else is inherited from the binary at run time — which means
# changing a C++ default silently changes what every archived config *means*.
# --pin-vintage writes these explicitly so a campaign archived today still
# describes the run it was, whatever the defaults do afterwards. Add a key here
# when its default moves; the cost of a spurious entry is one redundant line
# per config, and the cost of a missing one is an archive that cannot be
# reproduced.
VINTAGE_KEYS: tuple[str, ...] = (
    "status_grading", "mrs_admission_order",
    "p_condition_type", "p_scope", "p_monotone", "gate_realizable",
    "realizability_backend",
)


SWEEPS: list[tuple[str, list]] = [
    ("A", SWEEP_A),
    ("B", SWEEP_B),
    ("C", SWEEP_C),
    ("R", SWEEP_R),
    ("O", SWEEP_O),
    ("P", SWEEP_P),
    ("K", SWEEP_K),
    ("F", SWEEP_F),
]

# Sweeps emitted when --sweeps is omitted. O, P, K and F are held back, so a grid
# generated without --sweeps stays byte-identical to the one before they
# existed.
DEFAULT_SWEEPS: list[str] = ["A", "B", "C", "R"]

def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--generations", type=int, default=DEFAULTS["generations"],
                        metavar="N",
                        help=f"Baseline generations (default: "
                             f"{DEFAULTS['generations']}); sweep A overrides it "
                             f"per level")
    parser.add_argument("--population-size", type=int,
                        default=DEFAULTS["population_size"], metavar="N",
                        help=f"Baseline population size (default: "
                             f"{DEFAULTS['population_size']}); sweep B overrides "
                             f"it per level")
    parser.add_argument("--weights", nargs=3, type=float, default=None,
                        metavar=("SYNTACTIC", "SEMANTIC", "STATUS"),
                        help=f"Baseline aggregate-fitness weights, in the order "
                             f"syntactic semantic status (default: "
                             f"{DEFAULTS['weight_syntactic']} "
                             f"{DEFAULTS['weight_semantic']} "
                             f"{DEFAULTS['weight_status']}). Sweep C overrides "
                             f"them per level, exactly as sweeps A and B "
                             f"override --generations and --population-size. "
                             f"Omit to keep the pinned 0.33 triple every past "
                             f"grid was generated under")
    parser.add_argument("--schemes", nargs="+",
                        choices=SCHEMES + EXTRA_SCHEMES, default=SCHEMES,
                        metavar="SCHEME",
                        help=f"Selection schemes to emit (default: "
                             f"{' '.join(SCHEMES)})")
    parser.add_argument("--sweeps", nargs="+",
                        choices=[n for n, _ in SWEEPS],
                        default=DEFAULT_SWEEPS, metavar="SWEEP",
                        help="Sweeps to emit (default: "
                             f"{' '.join(DEFAULT_SWEEPS)}; the FRETISH order sweep O is "
                             "emitted only when named)")
    parser.add_argument("--levels", default=None, metavar="NAMES",
                        help="Comma-separated level names; each selected sweep "
                             "emits only its matching levels (e.g. --levels "
                             "default,status-only restricts sweep C to that "
                             "pair). A name matching no level of the "
                             "selected sweeps is an error — a typo would "
                             "otherwise silently shrink the grid. Omit to emit "
                             "every level")
    parser.add_argument("--weakening", choices=list(WEAKENINGS), default=None,
                        metavar="STATE",
                        help="Nest configs under <scheme>/wkoff/ so the "
                             "results' weakening column reads wkoff. Names the "
                             "directory only: the weakening filter no longer "
                             "exists and no key is written (choices: "
                             f"{', '.join(WEAKENINGS)}). Omit to leave the "
                             "directory out, which run_experiments.py "
                             "attributes to the legacy wkon")
    parser.add_argument("--out-dir", type=Path, default=CONFIGS_DIR, metavar="PATH",
                        help=f"Directory to write <scheme>/ dirs into (default: "
                             f"{CONFIGS_DIR})")
    parser.add_argument("--pin-vintage", action="store_true",
                        help="Write every key whose built-in default has moved "
                             f"({', '.join(VINTAGE_KEYS)}) into each config "
                             "explicitly, at its current default, so the "
                             "archive states them instead of inheriting them "
                             "from a future binary. A sweep that varies one of "
                             "these still wins. Recommended for any campaign "
                             "meant to be reproducible")
    parser.add_argument("--max-wall-s", type=int, default=None, metavar="S",
                        help="Per-run wall-clock deadline in seconds "
                             "(genetic.max_wall_s). 0 = no deadline; the key is "
                             "omitted from the emitted TOML when 0, keeping the "
                             "standard grids byte-identical. Unlike the "
                             "harness's own timeout_caps this stops the search "
                             "from inside, so the run still writes a finished "
                             "run.json and its repairs instead of being "
                             "censored -- set the "
                             "profile's cap well above it, since the deadline "
                             "does not interrupt filters, scoring or the final "
                             "realizability gate")
    parser.add_argument("--termination", choices=("generations", "individuals"),
                        default=None,
                        help="What ends the search (genetic.termination). "
                             "\"generations\" is the default and is omitted "
                             "from the emitted TOML, keeping the standard grids "
                             "byte-identical; \"individuals\" stops at "
                             "--max-individuals bred offspring instead, which "
                             "is AuRUS's own rule and the only way to give the "
                             "two tools the same search budget. Requires "
                             "--max-individuals, the binary rejecting the mode "
                             "at a cap of 0")
    parser.add_argument("--max-individuals", type=int, default=None, metavar="N",
                        help="Offspring budget for --termination individuals "
                             "(genetic.max_individuals). Only an offspring "
                             "differing from its parent counts. AuRUS's "
                             "published runs use 1000, at population 100 -- "
                             "pass --population-size 100 with it, or the same "
                             "cap buys a different number of generations")
    parser.add_argument("--parallel", type=int, default=None, metavar="N",
                        help="Scoring thread pool size (runtime.parallel). 0 = "
                             "omit the key and take the binary's hardware "
                             "concurrency, keeping the standard grids "
                             "byte-identical. A stated value also stops "
                             "run_experiments.py deriving its own per-run cap "
                             "over it, so pass 1 for a campaign whose runs are "
                             "meant to be single-threaded")
    parser.add_argument("--ltlsynt-timeout", type=int, default=None,
                        metavar="MS",
                        help="Per-call ltlsynt timeout in ms "
                             "(runtime.ltlsynt_timeout_ms). 0 = no timeout; the "
                             "key is omitted from the emitted TOML when 0. "
                             "ltlsynt has no internal timeout and the heavy TLSF "
                             "specs occasionally generate multi-minute synthesis "
                             "queries")
    parser.add_argument("--ltl2tgba-timeout", type=int, default=None,
                        metavar="MS",
                        help="Per-call ltl2tgba model-counting timeout in ms "
                             "(runtime.ltl2tgba_timeout_ms). 0 = no timeout; the "
                             "key is omitted from the emitted TOML when 0. The "
                             "counting-path -D determinization blows up on some "
                             "deep formulae (multi-GB, hours)")
    parser.add_argument("--max-scoring-failure-rate", type=float, default=None,
                        metavar="RATE",
                        help="Fraction of a population allowed to fail scoring "
                             "before the run aborts "
                             "(runtime.max_scoring_failure_rate). 0 = fall back "
                             "to the built-in 0.05; the key is omitted from the "
                             "emitted TOML when 0, keeping the standard grids "
                             "byte-identical. The TLSF one-hot encodings produce "
                             "tautologies that ltl2tgba rejects, so a TLSF grid "
                             "may need a higher rate")
    args = parser.parse_args()
    # The binary rejects the mode at a cap of 0, so refuse it here rather than
    # emitting a grid of configs that every run exits 1 on.
    if args.termination == "individuals" and not args.max_individuals:
        parser.error("--termination individuals requires --max-individuals")
    return args


def main() -> None:
    args = parse_args()
    defaults = {**DEFAULTS,
                "generations": args.generations,
                "population_size": args.population_size}
    # The three weights are the one part of DEFAULTS that is deliberately not
    # the binary's (0.33 each against config.hpp's 0.2 / 0.5 / 0.5), pinned so
    # every archived grid states the same triple and stays comparable. --weights
    # moves the baseline for one campaign without touching that pin, so a grid
    # generated without the flag is byte-identical to what it always was. A
    # sweep C level still wins over it, make_toml merging overrides last.
    if args.weights is not None:
        defaults["weight_syntactic"], defaults["weight_semantic"], \
            defaults["weight_status"] = args.weights
    defaults["max_wall_s"] = args.max_wall_s or 0
    defaults["termination"] = args.termination or "generations"
    defaults["max_individuals"] = args.max_individuals or 0
    defaults["parallel"] = args.parallel or 0
    defaults["ltlsynt_timeout_ms"] = args.ltlsynt_timeout or 0
    defaults["ltl2tgba_timeout_ms"] = args.ltl2tgba_timeout or 0
    defaults["max_scoring_failure_rate"] = args.max_scoring_failure_rate or 0.0
    wanted = set(args.sweeps)
    sweeps = [(name, levels) for name, levels in SWEEPS if name in wanted]
    # --levels restricts every selected sweep to the named levels (a sweep left
    # with none is dropped). Unknown names abort rather than warn: the flag
    # exists to keep a grid's cell count exact, so a typo silently emitting a
    # smaller grid is precisely the failure mode to prevent.
    if args.levels is not None:
        wanted_levels = set(args.levels.split(","))
        sweeps = [(name, [lv for lv in levels if lv[0] in wanted_levels])
                  for name, levels in sweeps]
        sweeps = [(name, levels) for name, levels in sweeps if levels]
        found = {name for _, levels in sweeps for name, _ in levels}
        missing = wanted_levels - found
        if missing:
            raise SystemExit(f"--levels: no such level(s) in the selected "
                             f"sweeps: {', '.join(sorted(missing))}")
    # (subdirectory, override). The weakening directory writes no key; see
    # WEAKENINGS.
    weakenings: list[tuple[str | None, dict]] = (
        [(d, {}) for d in WEAKENINGS[args.weakening]]
        if args.weakening else [(None, {})]
    )

    # Keys whose C++ default has moved at least once, written out explicitly so
    # the archive states them rather than inheriting whatever the binary means
    # by them next year. Merged first, so a sweep varying one of these on
    # purpose still wins.
    pinned = {k: defaults[k] for k in VINTAGE_KEYS} if args.pin_vintage else {}

    count = 0
    for scheme in args.schemes:
        for wk_dir, wk_override in weakenings:
            segments = [p for p in (scheme, wk_dir, METRIC_DIR) if p is not None]
            out = args.out_dir.joinpath(*segments)
            out.mkdir(parents=True, exist_ok=True)
            for sweep_name, levels in sweeps:
                for level_name, overrides in levels:
                    path = out / f"sweep_{sweep_name}_{level_name}.toml"
                    path.write_text(make_toml(
                        {**pinned, **overrides, "selection_scheme": scheme,
                         **wk_override},
                        defaults))
                    count += 1
            print(f"  {'/'.join(segments):24} "
                  f"{len(list(out.glob('sweep_*.toml'))):3} configs")
    print(f"\nGenerated {count} config files in {args.out_dir}")


if __name__ == "__main__":
    main()
