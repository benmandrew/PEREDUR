"""Paired statistics the journal reductions share.

journal_tables.py and closeness_tables.py report a contrast over subjects
the same way: an exact signed-rank p and a Hodges-Lehmann shift with its
interval. Copied from the paper repository's data/stats.py, which every
earlier campaign's tables.py there reads. Stdlib only.
"""
import statistics


def wilcoxon_exact_p(differences):
    """Two-sided exact signed-rank p, enumerated over rank subsets.

    The same computation as analyse_matched.wilcoxon_exact_p in the campaign's
    vendored scripts: zero differences drop, tied magnitudes take the mean
    rank, and the tail is counted over subsets of the doubled ranks.
    """
    nonzero = [d for d in differences if d != 0]
    if not nonzero:
        return 1.0
    ordered = sorted(range(len(nonzero)), key=lambda i: abs(nonzero[i]))
    ranks = [0.0] * len(nonzero)
    i = 0
    while i < len(ordered):
        j = i
        while (j + 1 < len(ordered)
               and abs(nonzero[ordered[j + 1]]) == abs(nonzero[ordered[i]])):
            j += 1
        mean_rank = (i + j + 2) / 2
        for k in range(i, j + 1):
            ranks[ordered[k]] = mean_rank
        i = j + 1
    w_plus = sum(r for r, d in zip(ranks, nonzero) if d > 0)
    doubled = [int(round(2 * r)) for r in ranks]
    total = sum(doubled)
    counts = [0] * (total + 1)
    counts[0] = 1
    for rank in doubled:
        for value in range(total, rank - 1, -1):
            counts[value] += counts[value - rank]
    observed = int(round(2 * w_plus))
    lower = min(observed, total - observed)
    tail = sum(counts[:lower + 1]) + sum(counts[total - lower:])
    return min(1.0, tail / 2 ** len(doubled))


def hodges_lehmann(differences):
    """The Hodges-Lehmann shift and its exact 95% interval, as (est, lo, hi).

    The estimate is the median of the Walsh averages, and the interval is the
    signed-rank test inverted: its bounds are the Walsh averages that many
    places in from either end, where that many is the largest count whose
    lower tail under the untied null is at most 2.5%. Zero differences drop,
    as in wilcoxon_exact_p, so the interval excludes zero exactly when that
    test's p is below 0.05. Tied magnitudes make the untied null an
    approximation, so the duality is asserted rather than assumed.
    """
    nonzero = [d for d in differences if d != 0]
    n = len(nonzero)
    walsh = sorted((nonzero[i] + nonzero[j]) / 2
                   for i in range(n) for j in range(i, n))
    top = n * (n + 1) // 2
    counts = [1] + [0] * top
    for rank in range(1, n + 1):
        for value in range(top, rank - 1, -1):
            counts[value] += counts[value - rank]
    k, tail = 0, counts[0]
    while tail / 2 ** n <= 0.025:
        k += 1
        tail += counts[k]
    est, lo, hi = statistics.median(walsh), walsh[k], walsh[-1 - k]
    assert (lo > 0 or hi < 0) == (wilcoxon_exact_p(differences) < 0.05), \
        (est, lo, hi, wilcoxon_exact_p(differences))
    return est, lo, hi


def hl_str(hl, fmt=lambda v: f"{v:.3f}", unit=""):
    """An HL triple as prose: the estimate, then the interval in brackets.

    The signs go in maths so a negative bound reads with a minus. Each figure
    carries its sign, so an interval that holds zero shows it at a glance.
    """
    def signed(v):
        return ("-" if v < 0 else "+" if v > 0 else "") + fmt(abs(v))
    est, lo, hi = hl
    return f"${signed(est)}${unit} [${signed(lo)}$, ${signed(hi)}${unit}]"

