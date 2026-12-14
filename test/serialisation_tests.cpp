#include <array>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <nlohmann/json.hpp>

#include "requirement.hpp"
#include "serialisation.hpp"
#include "structured_slots.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"

namespace {

constexpr std::string_view k_test_suite = "serialisation";

// out_atom "GF" is the formerly-dangerous case (lexed as G F operators);
// "STATE_FAULT" is a benign uppercase name that used to only warn.
const char* const k_atom_spec_json = R"JSON({
  "assumptions": [],
  "guarantees": [
    {"condition": "c", "response": "GF", "condition-type": "continual",
     "timing": {"type": "Immediately"}},
    {"condition": "c", "response": "STATE_FAULT", "condition-type": "continual",
     "timing": {"type": "Immediately"}}
  ],
  "in_atoms": ["c"],
  "out_atoms": ["GF", "STATE_FAULT"]
})JSON";

TEST(test_timing_immediately) {
    const Timing tim = timing::immediately();
    nlohmann::json jobj;
    timing::to_json(jobj, tim);
    expect(jobj.at("type") == "Immediately",
           "to_json(Timing): Immediately should serialise with type key");
    expect(jobj.get<Timing>() == tim,
           "from_json(Timing): Immediately round-trip should match");
}

TEST(test_timing_next_timepoint) {
    const Timing tim = timing::next_timepoint();
    nlohmann::json jobj;
    timing::to_json(jobj, tim);
    expect(jobj.at("type") == "NextTimepoint",
           "to_json(Timing): NextTimepoint should serialise with type key");
    expect(jobj.get<Timing>() == tim,
           "from_json(Timing): NextTimepoint round-trip should match");
}

TEST(test_timing_within_ticks) {
    const Timing tim = timing::within_ticks(7);
    nlohmann::json jobj;
    timing::to_json(jobj, tim);
    expect(jobj.at("type") == "WithinTicks",
           "to_json(Timing): WithinTicks should serialise with type key");
    expect(jobj.at("ticks") == 7,
           "to_json(Timing): WithinTicks should serialise ticks value");
    expect(jobj.get<Timing>() == tim,
           "from_json(Timing): WithinTicks round-trip should match");
}

TEST(test_timing_for_ticks) {
    const Timing tim = timing::for_ticks(3);
    nlohmann::json jobj;
    timing::to_json(jobj, tim);
    expect(jobj.at("type") == "ForTicks",
           "to_json(Timing): ForTicks should serialise with type key");
    expect(jobj.at("ticks") == 3,
           "to_json(Timing): ForTicks should serialise ticks value");
    expect(jobj.get<Timing>() == tim,
           "from_json(Timing): ForTicks round-trip should match");
}

// `within 0` and `for 0` mean `immediately`, and are read as it, because
// timing_implies would otherwise claim `for 0 => next` and
// `next => within 0`, both false. `after 0` is a timing of its own.
TEST(test_zero_tick_bounds_load_as_immediately) {
    for (const char* type : {"WithinTicks", "ForTicks"}) {
        const nlohmann::json jobj = {{"type", type}, {"ticks", 0}};
        expect(jobj.get<Timing>() == timing::immediately(),
               std::string("from_json(Timing): ") + type +
                   " at 0 ticks should load as Immediately");
    }
    const nlohmann::json after = {{"type", "AfterTicks"}, {"ticks", 0}};
    expect(after.get<Timing>() == timing::after_ticks(0),
           "from_json(Timing): AfterTicks at 0 ticks should load unchanged");
    for (const ScopeKind scope : {ScopeKind::Global, ScopeKind::In,
                                  ScopeKind::OnlyIn, ScopeKind::OnlyBefore}) {
        const Timing for0 =
            nlohmann::json{{"type", "ForTicks"}, {"ticks", 0}}.get<Timing>();
        const Timing within0 =
            nlohmann::json{{"type", "WithinTicks"}, {"ticks", 0}}.get<Timing>();
        const bool only = is_only_scope(scope);
        expect(!timing_implies(only ? timing::next_timepoint() : for0,
                               only ? for0 : timing::next_timepoint(), scope),
               "timing_implies: a loaded `for 0` and `next` are incomparable");
        expect(
            !timing_implies(only ? within0 : timing::next_timepoint(),
                            only ? timing::next_timepoint() : within0, scope),
            "timing_implies: a loaded `within 0` and `next` are "
            "incomparable");
    }
}

TEST(test_timing_after_ticks) {
    const Timing tim = timing::after_ticks(2);
    nlohmann::json jobj;
    timing::to_json(jobj, tim);
    expect(jobj.at("type") == "AfterTicks",
           "to_json(Timing): AfterTicks should serialise with type key");
    expect(jobj.at("ticks") == 2,
           "to_json(Timing): AfterTicks should serialise ticks value");
    expect(jobj.get<Timing>() == tim,
           "from_json(Timing): AfterTicks round-trip should match");
}

TEST(test_timing_eventually) {
    const Timing tim = timing::eventually();
    nlohmann::json jobj;
    timing::to_json(jobj, tim);
    expect(jobj.at("type") == "Eventually",
           "to_json(Timing): Eventually should serialise with type key");
    expect(jobj.get<Timing>() == tim,
           "from_json(Timing): Eventually round-trip should match");
}

TEST(test_timing_always) {
    const Timing tim = timing::always();
    nlohmann::json jobj;
    timing::to_json(jobj, tim);
    expect(jobj.at("type") == "Always",
           "to_json(Timing): Always should serialise with type key");
    expect(jobj.get<Timing>() == tim,
           "from_json(Timing): Always round-trip should match");
}

TEST(test_timing_until_and_before) {
    for (const Timing& tim :
         {timing::until(Formula("s & t")), timing::before(Formula("s"))}) {
        nlohmann::json jobj;
        timing::to_json(jobj, tim);
        const std::string type =
            std::holds_alternative<timing::Until>(tim) ? "Until" : "Before";
        expect(jobj.at("type") == type,
               "to_json(Timing): " + type + " should serialise with type key");
        expect(jobj.at("stop") == timing_stop(tim)->to_string(),
               "to_json(Timing): " + type + " should serialise its stop");
        expect(jobj.get<Timing>() == tim,
               "from_json(Timing): " + type + " round-trip should match");
    }
    expect(!(timing::until(Formula("s")) == timing::until(Formula("t"))),
           "Timing: two untils over different stops must not be equal");
    expect(!(timing::until(Formula("s")) == timing::before(Formula("s"))),
           "Timing: until and before over one stop must not be equal");
    expect(TimingHash()(timing::until(Formula("s"))) !=
               TimingHash()(timing::until(Formula("t"))),
           "TimingHash: the stop must reach the hash");
}

// The stop is tagged with the atom prefix like the condition, and stripped
// again on the way out, or a stop atom named like an operator would mis-lex.
TEST(test_stop_atoms_round_trip_through_the_prefix) {
    const Requirement req(Formula("c"), Formula("r"),
                          timing::until(Formula("Grant")),
                          ConditionType::Continual);
    const Requirement tagged = add_atom_prefix(req);
    expect(!(*timing_stop(tagged.m_timing) == Formula("Grant")),
           "add_atom_prefix: a stop atom must be tagged");
    const nlohmann::json jobj = tagged;
    expect(jobj.at("timing").at("stop") == "Grant",
           "to_json(Requirement): a stop atom must be written untagged");
}

TEST(test_requirement_round_trip) {
    const Requirement req(Formula("(P) & (Q)"), Formula("R"),
                          timing::within_ticks(3), ConditionType::Trigger);
    nlohmann::json jobj;
    to_json(jobj, req);
    const Requirement req2 = serialisation::requirement_from_json(jobj);
    expect(req == req2,
           "requirement_from_json: round-trip should preserve all fields");
}

TEST(test_requirement_json_keys) {
    const Requirement req(Formula("t"), Formula("r"), timing::immediately(),
                          ConditionType::Continual);
    nlohmann::json jobj;
    to_json(jobj, req);
    expect(jobj.contains("condition"),
           "to_json(Requirement): should have condition key");
    expect(jobj.contains("condition-type"),
           "to_json(Requirement): should have condition-type key");
    expect(jobj.at("condition-type") == "continual",
           "to_json(Requirement): condition-type should be continual");
    expect(jobj.contains("response"),
           "to_json(Requirement): should have response key");
    expect(jobj.contains("timing"),
           "to_json(Requirement): should have timing key");
    expect(jobj.at("timing").at("type") == "Immediately",
           "to_json(Requirement): timing type should be embedded");
}

TEST(test_requirement_json_keys_trigger) {
    const Requirement req(Formula("c"), Formula("r"), timing::immediately(),
                          ConditionType::Trigger);
    nlohmann::json jobj;
    to_json(jobj, req);
    expect(jobj.at("condition-type") == "trigger",
           "to_json(Requirement): condition-type should be trigger");
}

TEST(test_requirement_weakenable_omitted_when_true) {
    const Requirement req(Formula("a"), Formula("b"), timing::immediately());
    nlohmann::json jobj;
    to_json(jobj, req);
    expect(!jobj.contains("weakenable"),
           "to_json(Requirement): weakenable key should be omitted for the "
           "default (weakenable) requirement");
}

TEST(test_requirement_non_weakenable_round_trip) {
    const Requirement req(Formula("a"), Formula("b"), timing::immediately(),
                          ConditionType::Continual, false);
    nlohmann::json jobj;
    to_json(jobj, req);
    expect(jobj.contains("weakenable") && jobj.at("weakenable") == false,
           "to_json(Requirement): a locked requirement should emit "
           "weakenable=false");
    const Requirement req2 = serialisation::requirement_from_json(jobj);
    expect(!req2.m_weakenable,
           "requirement_from_json: locked status should round-trip");
    expect(req == req2,
           "requirement_from_json: locked round-trip should preserve all "
           "fields");
}

TEST(test_requirement_weakenable_defaults_true_when_absent) {
    const nlohmann::json jobj = {{"condition", "a"},
                                 {"response", "b"},
                                 {"condition-type", "continual"},
                                 {"timing", {{"type", "Immediately"}}}};
    const Requirement req = serialisation::requirement_from_json(jobj);
    expect(req.m_weakenable,
           "requirement_from_json: absent weakenable key should default to "
           "true");
}

// JSON is where a specification stops being search state and becomes a
// document, and a deleted guarantee's meaning there is absence. Marking it
// instead would leave every reader that has never heard of the flag treating a
// requirement the repair removed as one it kept.
TEST(test_specification_omits_removed_requirements) {
    std::vector<Requirement> guarantees = {
        Requirement(Formula("a"), Formula("b"), timing::immediately()),
        Requirement(Formula("c"), Formula("d"), timing::immediately())};
    guarantees[0].m_removed = true;
    const Specification spec({}, guarantees, {"a", "c"}, {"b", "d"});
    nlohmann::json jobj;
    to_json(jobj, spec);
    expect(jobj.at("guarantees").size() == 1,
           "to_json(Specification): a deleted guarantee is not written");
    expect(jobj.at("guarantees")[0].at("condition") == "c",
           "to_json(Specification): the surviving guarantee is the live one");
    for (const auto& req : jobj.at("guarantees")) {
        expect(!req.contains("removed"),
               "to_json(Specification): no removal flag crosses the JSON "
               "boundary");
    }
    Specification parsed;
    from_json(jobj, parsed);
    expect(parsed.m_guarantees.size() == 1 &&
               !parsed.m_guarantees.front().m_removed,
           "from_json(Specification): a written specification reloads with the "
           "deleted guarantee simply absent");
}

TEST(test_removed_flag_is_part_of_requirement_identity) {
    const Requirement live(Formula("a"), Formula("b"), timing::immediately());
    Requirement deleted = live;
    deleted.m_removed = true;
    expect(!(live == deleted),
           "requirement identity: a deleted requirement is not equal to the "
           "live one it replaced");
    expect(std::hash<Requirement>{}(live) != std::hash<Requirement>{}(deleted),
           "requirement identity: the removal flag reaches the hash, so the "
           "fitness cache cannot serve a live score for a deleted guarantee");
    expect((live < deleted) != (deleted < live),
           "requirement identity: the two are strictly ordered");
}

TEST(test_specification_round_trip) {
    const Specification spec(
        {Requirement(Formula("a"), Formula("b"), timing::immediately(),
                     ConditionType::Continual)},
        {Requirement(Formula("t"), Formula("r"), timing::for_ticks(2),
                     ConditionType::Trigger),
         Requirement(Formula("p"), Formula("q"), timing::after_ticks(1),
                     ConditionType::Continual)},
        {"a", "t", "p"}, {"b", "r", "q"});
    nlohmann::json jobj;
    to_json(jobj, spec);
    const Specification spec2 = jobj.get<Specification>();
    expect(spec == spec2,
           "from_json(Specification): round-trip should preserve full spec");
}

TEST(test_specification_json_structure) {
    const Specification spec(
        {}, {Requirement(Formula("t"), Formula("r"), timing::immediately())},
        {"t"}, {"r"});
    nlohmann::json jobj;
    to_json(jobj, spec);
    expect(jobj.contains("assumptions"),
           "to_json(Specification): should have assumptions key");
    expect(jobj.contains("guarantees"),
           "to_json(Specification): should have guarantees key");
    expect(jobj.contains("in_atoms"),
           "to_json(Specification): should have in_atoms key");
    expect(jobj.contains("out_atoms"),
           "to_json(Specification): should have out_atoms key");
    expect(jobj.at("guarantees").size() == 1,
           "to_json(Specification): guarantee count should match");
    expect(!jobj.contains("fitness"),
           "to_json(Specification): should not have fitness key");
}

TEST(test_scored_specification_without_fitness) {
    const serialisation::ScoredSpecification scored{
        Specification(
            {},
            {Requirement(Formula("t"), Formula("r"), timing::next_timepoint())},
            {"t"}, {"r"}),
        std::nullopt};
    nlohmann::json jobj;
    serialisation::to_json(jobj, scored);
    expect(!jobj.contains("fitness"),
           "ScoredSpecification: absent fitness should not appear in JSON");
    const auto scored2 = jobj.get<serialisation::ScoredSpecification>();
    expect(scored2.spec == scored.spec,
           "ScoredSpecification: spec round-trip should match");
    expect(
        !scored2.fitness.has_value(),
        "ScoredSpecification: fitness should remain absent after round-trip");
}

TEST(test_scored_specification_with_fitness) {
    const serialisation::ScoredSpecification scored{
        Specification(
            {}, {Requirement(Formula("t"), Formula("r"), timing::eventually())},
            {"t"}, {"r"}),
        serialisation::FitnessRecord{
            0.72, {{"syntactic", 0.8, 0.5}, {"semantic", 0.65, 0.5}}}};
    nlohmann::json jobj;
    serialisation::to_json(jobj, scored);
    expect(jobj.contains("fitness"),
           "ScoredSpecification: present fitness should appear in JSON");
    expect(jobj.at("fitness").at("total") == 0.72,
           "ScoredSpecification: total fitness should serialise correctly");
    expect(jobj.at("fitness").at("components").size() == 2,
           "ScoredSpecification: component count should serialise correctly");
    const auto scored2 = jobj.get<serialisation::ScoredSpecification>();
    expect(scored2.spec == scored.spec,
           "ScoredSpecification: spec round-trip with fitness should match");
    if (!scored2.fitness.has_value()) {
        fail("ScoredSpecification: fitness should be present after round-trip");
    }
    const auto& frec = *scored2.fitness;
    expect(frec.total == 0.72,
           "ScoredSpecification: total fitness round-trip should match");
    expect(frec.components.size() == 2,
           "ScoredSpecification: component count round-trip should match");
    expect(frec.components[0].name == "syntactic",
           "ScoredSpecification: component name round-trip should match");
    expect(frec.components[0].score == 0.8,
           "ScoredSpecification: component score round-trip should match");
    expect(frec.components[0].weight == 0.5,
           "ScoredSpecification: component weight round-trip should match");
}

TEST(test_load_serialise_preserves_original_atom_names) {
    const TempDir dir("serialisation");
    const Specification spec = load_specification(
        write_text(dir.path() / "spec.json", k_atom_spec_json).string());
    nlohmann::json jobj;
    to_json(jobj, spec);
    expect(jobj.dump().find("iap_") == std::string::npos,
           "atom-prefix: serialised spec must not leak the internal prefix");
    expect(jobj.at("out_atoms").at(0) == "GF" &&
               jobj.at("out_atoms").at(1) == "STATE_FAULT",
           "atom-prefix: out_atoms should round-trip to original names");
    expect(jobj.at("guarantees").at(0).at("response") == "GF",
           "atom-prefix: response 'GF' should round-trip to original name");
}

// nlohmann reports a number too large for a double as out_of_range, which the
// loader once let escape past its parse_error handler.
TEST(test_load_reports_an_overflowing_number) {
    const TempDir dir("serialisation");
    const std::string path =
        write_text(dir.path() / "spec.json", "777e308777e30").string();
    expect_throws<std::runtime_error>(
        [&path] { load_specification(path); },
        "load_specification: an overflowing number is a clean error",
        "JSON parse error");
}

TEST(test_load_tags_atoms_internally) {
    const TempDir dir("serialisation");
    const Specification spec = load_specification(
        write_text(dir.path() / "spec.json", k_atom_spec_json).string());
    expect(spec.m_in_atoms.size() == 1 && spec.m_in_atoms[0] == "iap_c",
           "atom-prefix: in-memory in_atom should carry the internal prefix");
    expect(spec.m_out_atoms.size() == 2 && spec.m_out_atoms[0] == "iap_GF" &&
               spec.m_out_atoms[1] == "iap_STATE_FAULT",
           "atom-prefix: in-memory out_atoms should carry the internal prefix");
    expect(spec.m_guarantees.size() == 2,
           "atom-prefix: expected two guarantees after load");
    expect(spec.m_guarantees[0].m_response.to_string() == "iap_GF",
           "atom-prefix: in-memory response formula should carry the prefix");
    expect(spec.m_guarantees[0].m_ltl.find("iap_GF") != std::string::npos,
           "atom-prefix: derived LTL should contain the prefixed atom");
}

// --- Scopes and modes ----------------------------------------------------

// Absence means Global, so a specification written before scopes existed reads
// back exactly as it did and writes back byte for byte.
TEST(test_scope_omitted_when_global) {
    const Requirement req(Formula("a"), Formula("b"), timing::immediately());
    nlohmann::json jobj;
    to_json(jobj, req);
    expect(!jobj.contains("scope"),
           "to_json(Requirement): the scope key should be omitted for a global "
           "requirement");
}

TEST(test_scope_round_trip) {
    for (const ScopeKind kind :
         {ScopeKind::In, ScopeKind::NotIn, ScopeKind::Before, ScopeKind::After,
          ScopeKind::OnlyIn, ScopeKind::OnlyBefore, ScopeKind::OnlyAfter}) {
        const Requirement req(Formula("a"), Formula("b"), timing::immediately(),
                              ConditionType::Continual, true, false,
                              Scope{kind, "roll_hold"});
        nlohmann::json jobj;
        to_json(jobj, req);
        expect(jobj.contains("scope"),
               "to_json(Requirement): a non-global scope must be written");
        expect(jobj.at("scope").at("mode") == "roll_hold",
               "to_json(Requirement): the mode must survive serialisation");
        const Requirement back = serialisation::requirement_from_json(jobj);
        expect(back == req, "Requirement: a scope must survive a round trip");
    }
}

TEST(test_scope_defaults_to_global_when_absent) {
    const nlohmann::json jobj = {{"condition", "a"},
                                 {"condition-type", "continual"},
                                 {"response", "b"},
                                 {"timing", {{"type", "Immediately"}}}};
    const Requirement req = serialisation::requirement_from_json(jobj);
    expect(req.m_scope.is_global(),
           "requirement_from_json: an absent scope must read as Global");
}

TEST(test_modes_omitted_when_empty) {
    const Specification spec({}, {}, {"a"}, {"b"});
    nlohmann::json jobj;
    to_json(jobj, spec);
    expect(!jobj.contains("modes"),
           "to_json(Specification): the modes key should be omitted when no "
           "modes are declared");
}

TEST(test_modes_round_trip) {
    const Specification spec({}, {}, {"a"}, {"b"}, {"roll_hold", "nav"});
    nlohmann::json jobj;
    to_json(jobj, spec);
    Specification back;
    from_json(jobj, back);
    const std::vector<std::string> expected = {"roll_hold", "nav"};
    expect(back.m_modes == expected,
           "Specification: the modes list must survive a round trip");
}

// A mode is not an atom of either side, so a scope naming one that was never
// declared would fall through to the output half of ltlsynt's partition, where
// the synthesised system can discharge the scope by never entering the mode.
TEST(test_undeclared_mode_is_rejected) {
    const nlohmann::json jobj = {
        {"assumptions", nlohmann::json::array()},
        {"guarantees",
         {{{"condition", "a"},
           {"condition-type", "continual"},
           {"response", "b"},
           {"timing", {{"type", "Immediately"}}},
           {"scope", {{"type", "In"}, {"mode", "roll_hold"}}}}}},
        {"in_atoms", {"a"}},
        {"out_atoms", {"b"}}};
    const auto err = validate_specification_json(jobj);
    expect(err.has_value(),
           "validate_specification_json: a scope over an undeclared mode must "
           "be rejected");
}

// A count expands into an X chain as long as itself, so past
// timing::k_max_ticks one is refused at load, as TLSF and PSP refuse theirs.
TEST(test_load_rejects_ticks_past_the_cap) {
    const auto spec = [](const char* type, std::size_t ticks) {
        return nlohmann::json{
            {"assumptions", nlohmann::json::array()},
            {"guarantees",
             {{{"condition", "a"},
               {"condition-type", "continual"},
               {"response", "b"},
               {"timing", {{"type", type}, {"ticks", ticks}}}}}},
            {"in_atoms", {"a"}},
            {"out_atoms", {"b"}}};
    };
    for (const char* type : {"WithinTicks", "ForTicks", "AfterTicks"}) {
        expect(!validate_specification_json(spec(type, timing::k_max_ticks))
                    .has_value(),
               std::string("validate_specification_json: ") + type +
                   " at the tick cap must load");
        const auto err =
            validate_specification_json(spec(type, timing::k_max_ticks + 1));
        expect(
            err.has_value() && err->find("must be at most " +
                                         std::to_string(timing::k_max_ticks)) !=
                                   std::string::npos,
            std::string("validate_specification_json: ") + type +
                " past the tick cap must be rejected, got " +
                err.value_or("no error"));
    }
}

TEST(test_stop_timing_without_stop_is_rejected) {
    for (const char* type : {"Until", "Before"}) {
        const nlohmann::json jobj = {{"assumptions", nlohmann::json::array()},
                                     {"guarantees",
                                      {{{"condition", "a"},
                                        {"condition-type", "continual"},
                                        {"response", "b"},
                                        {"timing", {{"type", type}}}}}},
                                     {"in_atoms", {"a"}},
                                     {"out_atoms", {"b"}}};
        expect(validate_specification_json(jobj).has_value(),
               std::string("validate_specification_json: ") + type +
                   " with no stop must be rejected");
    }
}

// Formula's constructor asserts on a string it cannot read, so the loader
// screens every formula field. parser_fuzzer found the condition and response
// unscreened, the mode alone being checked.
TEST(test_malformed_formula_fields_are_rejected) {
    const auto spec = [](const std::string& condition,
                         const std::string& response, const std::string& stop) {
        return nlohmann::json{
            {"assumptions", nlohmann::json::array()},
            {"guarantees",
             {{{"condition", condition},
               {"condition-type", "continual"},
               {"response", response},
               {"timing", {{"type", "Until"}, {"stop", stop}}}}}},
            {"in_atoms", {"a", "c"}},
            {"out_atoms", {"b"}}};
    };
    expect(!validate_specification_json(spec("a", "b", "c")).has_value(),
           "validate_specification_json: well-formed formula fields must be "
           "accepted");
    for (const auto& [condition, response, stop, field] :
         std::vector<std::array<std::string, 4>>{{"a &", "b", "c", "condition"},
                                                 {std::string("\0"
                                                              "2$",
                                                              3),
                                                  "b", "c", "condition"},
                                                 {"a", "(b", "c", "response"},
                                                 {"a", "b", "c |", "stop"}}) {
        const auto err =
            validate_specification_json(spec(condition, response, stop));
        expect(err.has_value() && err->find("." + field + ": not a formula") !=
                                      std::string::npos,
               "validate_specification_json: a malformed " + field +
                   " must be rejected naming the field, got " +
                   err.value_or("no error"));
    }
}

// requirement_to_ltl asserts that the condition, response and stop are
// propositional, so a temporal one is rejected at load. parser_fuzzer found a
// temporal response that reached the assert.
TEST(test_temporal_formula_fields_are_rejected) {
    const auto spec = [](const std::string& condition,
                         const std::string& response, const std::string& stop) {
        return nlohmann::json{
            {"assumptions", nlohmann::json::array()},
            {"guarantees",
             {{{"condition", condition},
               {"condition-type", "continual"},
               {"response", response},
               {"timing", {{"type", "Until"}, {"stop", stop}}}}}},
            {"in_atoms", {"a", "c"}},
            {"out_atoms", {"b"}}};
    };
    for (const auto& [condition, response, stop, field] :
         std::vector<std::array<std::string, 4>>{
             {"X a", "b", "c", "condition"},
             {"a", "b | X(b)", "c", "response"},
             {"a", "b", "G c", "stop"}}) {
        const auto err =
            validate_specification_json(spec(condition, response, stop));
        expect(err.has_value() &&
                   err->find("." + field + ": not a propositional formula") !=
                       std::string::npos,
               "validate_specification_json: a temporal " + field +
                   " must be rejected naming the field, got " +
                   err.value_or("no error"));
    }
}

// FRET's `never r` loads as `always !r`, so it validates like any timing and
// reaches the engine as a kind the grammar already has.
TEST(test_never_loads_as_always_over_a_negated_response) {
    const nlohmann::json req_json = {{"condition", "a"},
                                     {"condition-type", "continual"},
                                     {"response", "b & c"},
                                     {"timing", {{"type", "Never"}}}};
    const Requirement req = serialisation::requirement_from_json(req_json);
    expect(std::holds_alternative<timing::Always>(req.m_timing),
           "requirement_from_json: never should load as always");
    expect(req.m_response ==
               Formula::make_unary(Formula::Kind::Not, Formula("b & c")),
           "requirement_from_json: never should negate the response");
    const nlohmann::json jobj = {{"assumptions", nlohmann::json::array()},
                                 {"guarantees", {req_json}},
                                 {"in_atoms", {"a"}},
                                 {"out_atoms", {"b", "c"}}};
    expect(!validate_specification_json(jobj).has_value(),
           "validate_specification_json: a Never timing must be accepted");
}

TEST(test_mode_shared_with_an_atom_is_accepted) {
    for (const char* side : {"in_atoms", "out_atoms"}) {
        nlohmann::json jobj = {{"assumptions", nlohmann::json::array()},
                               {"guarantees", nlohmann::json::array()},
                               {"in_atoms", {"a"}},
                               {"out_atoms", {"b"}},
                               {"modes", {"roll_hold"}}};
        jobj[side].push_back("roll_hold");
        expect(!validate_specification_json(jobj).has_value(),
               std::string("validate_specification_json: a mode also "
                           "declared in ") +
                   side + " must be accepted");
    }
}

TEST(test_global_scope_with_a_mode_is_rejected) {
    const nlohmann::json jobj = {
        {"assumptions", nlohmann::json::array()},
        {"guarantees",
         {{{"condition", "a"},
           {"condition-type", "continual"},
           {"response", "b"},
           {"timing", {{"type", "Immediately"}}},
           {"scope", {{"type", "Global"}, {"mode", "roll_hold"}}}}}},
        {"in_atoms", {"a"}},
        {"out_atoms", {"b"}},
        {"modes", {"roll_hold"}}};
    const auto err = validate_specification_json(jobj);
    expect(err.has_value(),
           "validate_specification_json: a Global scope naming a mode must be "
           "rejected rather than silently dropping it");
}

TEST(test_scoped_requirement_needs_a_mode) {
    const nlohmann::json jobj = {{"assumptions", nlohmann::json::array()},
                                 {"guarantees",
                                  {{{"condition", "a"},
                                    {"condition-type", "continual"},
                                    {"response", "b"},
                                    {"timing", {{"type", "Immediately"}}},
                                    {"scope", {{"type", "In"}}}}}},
                                 {"in_atoms", {"a"}},
                                 {"out_atoms", {"b"}}};
    const auto err = validate_specification_json(jobj);
    expect(err.has_value(),
           "validate_specification_json: a non-Global scope with no mode must "
           "be rejected");
}

nlohmann::json formula_mode_spec(const std::string& mode,
                                 const std::vector<std::string>& modes) {
    return {{"assumptions", nlohmann::json::array()},
            {"guarantees",
             {{{"condition", "a"},
               {"condition-type", "continual"},
               {"response", "b"},
               {"timing", {{"type", "Immediately"}}},
               {"scope", {{"type", "In"}, {"mode", mode}}}}}},
            {"in_atoms", {"a", "p"}},
            {"out_atoms", {"b", "q"}},
            {"modes", modes}};
}

TEST(test_formula_mode_atoms_must_be_declared) {
    expect(!validate_specification_json(formula_mode_spec("p | q & !m", {"m"}))
                .has_value(),
           "validate_specification_json: a formula mode over an input, an "
           "output and a declared mode must be accepted");
    const auto err =
        validate_specification_json(formula_mode_spec("p | z", {}));
    expect(err.has_value() && err->find("'z'") != std::string::npos,
           "validate_specification_json: a formula mode over an undeclared "
           "atom must be rejected, naming it");
    expect(validate_specification_json(formula_mode_spec("p | F q", {}))
               .has_value(),
           "validate_specification_json: a temporal formula mode must be "
           "rejected");
    expect(
        validate_specification_json(formula_mode_spec("p |", {})).has_value(),
        "validate_specification_json: a malformed formula mode must be "
        "rejected");
}

// A padded or parenthesised name loads as the bare name, which must then be in
// modes; checking the raw spelling as a formula over in_atoms let the first
// load accept what the reload of its own output rejected.
TEST(test_padded_mode_is_checked_as_a_bare_name) {
    for (const std::string mode : {"p  ", " p", "(p)", "((p))"}) {
        const auto err =
            validate_specification_json(formula_mode_spec(mode, {}));
        expect(err.has_value() && err->find("'p' is not declared in modes") !=
                                      std::string::npos,
               "validate_specification_json: the mode '" + mode +
                   "' loads as the bare name p, which must be declared in "
                   "modes");
    }
    const nlohmann::json jobj = formula_mode_spec(" p ", {"p"});
    expect(!validate_specification_json(jobj).has_value(),
           "validate_specification_json: a padded name declared in modes must "
           "be accepted");
    const nlohmann::json written = jobj.get<Specification>();
    expect(!validate_specification_json(written).has_value(),
           "validate_specification_json: the written form of a padded mode "
           "must reload");
}

TEST(test_formula_mode_loads_in_one_spelling) {
    const Specification spec =
        formula_mode_spec("((p | q))", {}).get<Specification>();
    expect(spec.m_guarantees.at(0).m_scope.m_mode == "(p) | (q)",
           "from_json(Scope): a formula mode must load in Formula::to_string "
           "spelling, got " +
               spec.m_guarantees.at(0).m_scope.m_mode);
    const nlohmann::json written = spec;
    expect(written.at("guarantees").at(0).at("scope").at("mode") == "(p) | (q)",
           "to_json(Scope): a formula mode must be written without the atom "
           "prefix");
    expect(written.get<Specification>() == spec,
           "a formula mode must round-trip");
}

// --- Fixed requirements ------------------------------------------------

const char* const k_fixed_spec_json = R"JSON({
  "assumptions": [
    {"fixed": "G(F(req))", "weakenable": false}
  ],
  "guarantees": [
    {"condition": "req", "response": "grant", "condition-type": "continual",
     "timing": {"type": "Immediately"}},
    {"fixed": "G(req -> X(grant)) & (grant W req)"}
  ],
  "in_atoms": ["req"],
  "out_atoms": ["grant"]
})JSON";

// A fixed requirement loads as its formula, never weakenable, with its atoms
// tagged like every other atom of the specification, and writes back as the
// bare `fixed` entry it was read from.
TEST(test_fixed_requirement_loads_and_round_trips) {
    const Specification spec = parse_specification_json(k_fixed_spec_json);
    const Requirement& assumption = spec.m_assumptions.at(0);
    const Requirement& guarantee = spec.m_guarantees.at(1);
    expect(assumption.is_fixed() && guarantee.is_fixed() &&
               !spec.m_guarantees.at(0).is_fixed(),
           "fixed: the fixed entries load as fixed, the sentence does not");
    expect(!assumption.m_weakenable && !guarantee.m_weakenable,
           "fixed: a fixed requirement is never weakenable");
    expect(
        assumption.m_ltl == "G(F(iap_req))",
        "fixed: the formula's atoms carry the prefix, got " + assumption.m_ltl);
    expect(
        guarantee.m_ltl ==
            "(G((iap_req) -> (X(iap_grant)))) & ((iap_grant) W (iap_req))",
        "fixed: a temporal formula lowers to itself, got " + guarantee.m_ltl);
    const nlohmann::json written = spec;
    expect(written.at("assumptions").at(0) ==
               nlohmann::json{{"fixed", "G(F(req))"}},
           "fixed: written as the bare formula, got " +
               written.at("assumptions").at(0).dump());
    expect(written.dump().find("iap_") == std::string::npos,
           "fixed: the written form carries no prefix");
    expect(!validate_specification_json(written).has_value() &&
               parse_specification_json(written.dump()) == spec,
           "fixed: the written specification reloads equal");
}

TEST(test_fixed_requirement_is_validated) {
    const auto with_guarantee = [](const nlohmann::json& guarantee) {
        return nlohmann::json{{"assumptions", nlohmann::json::array()},
                              {"guarantees", {guarantee}},
                              {"in_atoms", {"a"}},
                              {"out_atoms", nlohmann::json::array()}};
    };
    const std::vector<std::pair<nlohmann::json, std::string>> cases = {
        {{{"fixed", "G(a)"}, {"condition", "a"}},
         "guarantees[0].condition: a fixed requirement takes no other field"},
        {{{"fixed", "G(a)"}, {"weakenable", true}},
         "guarantees[0].weakenable: a fixed requirement is never weakenable"},
        {{{"fixed", "G(a)"}, {"weakenable", "no"}},
         "guarantees[0].weakenable: must be a boolean"},
        {{{"fixed", 3}}, "guarantees[0].fixed: must be a string"},
        {{{"fixed", "G(a"}}, "guarantees[0].fixed: not a formula"},
    };
    for (const auto& [guarantee, message] : cases) {
        const std::optional<std::string> err =
            validate_specification_json(with_guarantee(guarantee));
        expect(err.has_value() && err->rfind(message, 0) == 0,
               "fixed: " + guarantee.dump() + " is refused with '" + message +
                   "', got '" + err.value_or("nothing") + "'");
    }
    expect(!validate_specification_json(
                with_guarantee({{"fixed", "G(a)"}, {"weakenable", false}}))
                .has_value(),
           "fixed: `weakenable: false` is accepted");
}

// One row per requirement, assumptions then guarantees, each at its index, a
// removed one kept and flagged, and the formula the lowering realizability
// checks, atom prefix included.
TEST(test_write_structured_slots) {
    Specification spec = parse_specification_json(k_fixed_spec_json);
    spec.m_guarantees.at(0).m_removed = true;
    std::string expected = "section\tindex\tremoved\tformula\n";
    expected += "ASSUME\t0\t0\tG(F(iap_req))\n";
    expected += "GUARANTEE\t0\t1\t" + spec.m_guarantees.at(0).m_ltl + "\n";
    expected +=
        "GUARANTEE\t1\t0\t"
        "(G((iap_req) -> (X(iap_grant)))) & ((iap_grant) W (iap_req))\n";
    expect(write_structured_slots(spec) == expected,
           "slots: every requirement by list and index, got:\n" +
               write_structured_slots(spec));
    expect(write_structured_slots(Specification{}) ==
               "section\tindex\tremoved\tformula\n",
           "slots: a specification with no requirements is the header alone");
}

}  // namespace
