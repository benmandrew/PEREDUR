#pragma once

#include "config/filters.hpp"
#include "config/fitness.hpp"
#include "config/genetic.hpp"
#include "config/mutation.hpp"
#include "config/psp.hpp"
#include "config/report.hpp"
#include "config/runtime.hpp"
#include "config/tlsf.hpp"

/// Every run parameter, one member per TOML section. Code that reads one
/// section takes that section's struct, from its own header under
/// `include/config/`; only code that reads several takes the whole Config.
struct Config {
    GeneticConfig genetic;
    FitnessConfig fitness;
    ModelCountingConfig model_counting;
    FilterConfig filters;
    MutationConfig mutation;
    TlsfConfig tlsf;
    PspConfig psp;
    RuntimeConfig runtime;
    ReportOptions report;
};
