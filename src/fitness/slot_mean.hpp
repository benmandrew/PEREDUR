#pragma once

#include <cstddef>
#include <vector>

// The specification-level fold both semantic objectives share, Eq. 8 of the
// paper: the mean of the pair score over every slot of the two specifications.
// @p fixed_sum holds the slots scored without a model count (1 for an unchanged
// slot, 0 for one live on a single side), and @p counted the model-counted rest
// in term order. Summing in that order keeps the whole-candidate score
// bit-identical to the decomposed one. No slots at all scores a perfect match.
inline double slot_mean(double fixed_sum, std::size_t n_slots,
                        const std::vector<double>& counted) {
    if (n_slots == 0) {
        return 1.0;
    }
    double total = fixed_sum;
    for (const double value : counted) {
        total += value;
    }
    return total / static_cast<double>(n_slots);
}
