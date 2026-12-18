#pragma once

/// @file
/// The `[fitness]` and `[model_counting]` sections: the objectives and how they
/// are scored.

#include <cstddef>

#include "config/enums.hpp"

/// Objective weights and status grading (`[fitness]`).
struct FitnessConfig {
    /// Objective weights for the weighted scalar, matching AuRUS's
    /// `Settings.java`: STATUS_FACTOR 0.7, LOST_MODELS_FACTOR and
    /// WON_MODELS_FACTOR 0.1 each (together PEREDUR's one semantic objective),
    /// and SYNTACTIC_FACTOR 0.1. Only the weighted scheme ranks by the scalar.
    double weight_syntactic = 0.1;
    double weight_semantic = 0.2;
    double weight_status = 0.7;
    /// How the status objective grades below realizability (see StatusGrading).
    StatusGrading status_grading = StatusGrading::Mrs;
    /// Which order the MRS walk admits parts in (see MrsAdmissionOrder). Read
    /// only under StatusGrading::Mrs.
    MrsAdmissionOrder mrs_admission_order = MrsAdmissionOrder::Degree;
    /// What separates candidates tied on the status objective (see
    /// StatusTiebreak). Read only under StatusGrading::Mrs, by the
    /// nsga2-apportion scheme.
    StatusTiebreak status_tiebreak = StatusTiebreak::None;
};

/// Bounded model counting (`[model_counting]`).
struct ModelCountingConfig {
    std::size_t default_bound = 20;
};
