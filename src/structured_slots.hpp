#pragma once

/// @file structured_slots.hpp
/// @brief The `.slots.tsv` sidecar of a FRETISH or PSP specification.

#include <cstddef>
#include <string>

// The FRETISH and PSP twin of `tlsf::write_slots`: one row per requirement,
// assumptions (ASSUME) then guarantees (GUARANTEE), each at its index in its
// list, tombstones included and flagged, so a repair's rows pair with the
// original's by (section, index). The formula is the requirement's `m_ltl`,
// the lowering every realizability query conjoins, atom prefix and all: it is
// SPOT syntax, and the prefix keeps an atom from reading as an operator.
template <typename Spec>
std::string write_structured_slots(const Spec& spec) {
    std::string out = "section\tindex\tremoved\tformula\n";
    const auto rows = [&out](const char* section, const auto& requirements) {
        for (std::size_t i = 0; i < requirements.size(); ++i) {
            out += std::string(section) + "\t" + std::to_string(i) + "\t" +
                   (requirements[i].m_removed ? "1" : "0") + "\t" +
                   requirements[i].m_ltl + "\n";
        }
    };
    rows("ASSUME", spec.m_assumptions);
    rows("GUARANTEE", spec.m_guarantees);
    return out;
}
