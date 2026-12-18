#!/usr/bin/env python3
"""Tests for breach_report.py, and for the campaign's draw of mutants."""
import contextlib
import csv
import io
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import breach_report as B  # noqa: E402
import run_experiments as rx  # noqa: E402


def row(spec, seed, search, tiebreak, recovered, **over):
    base = {"language": "tlsf", "cluster": spec[0], "spec": spec,
            "seed": str(seed), "search": search, "tiebreak": tiebreak,
            "outcome": "exited", "wall_s": "10", "found": "1",
            "first_gen": "2", "first_s": "1.5", "recovered": str(recovered),
            "recovery_gen": "3" if recovered else "",
            "recovery_s": "2.5" if recovered else "", "n_accumulated": "4"}
    return {**base, **over}


class Pairing(unittest.TestCase):
    def test_pairs_one_key_and_counts_what_it_leaves_out(self):
        rows = [row("a1", 0, "base", "off", 0),
                row("a1", 0, "base", "breach", 1),
                row("a2", 0, "base", "off", 0),        # no partner
                row("a3", 0, "base", "off", 0),
                row("a3", 0, "base", "breach", "")]    # not compared
        diffs, left_out = B.pairs(rows, B.measures(600)["recovered"])
        self.assertEqual(diffs, {("a1", "0", "base"): 1.0})
        self.assertEqual(left_out, 2)

    def test_a_tooling_error_is_not_a_failure_to_recover(self):
        rows = [row("a1", 0, "base", "off", 1),
                row("a1", 0, "base", "breach", 0, outcome="tooling-error")]
        self.assertEqual(B.pairs(rows, B.measures(600)["recovered"]), ({}, 1))

    def test_restricted_means_count_a_miss_at_the_bound(self):
        m = B.measures(600)
        miss = row("a1", 0, "base", "off", 0)
        self.assertEqual(m["recovery_gen"](miss), B.MAX_GEN)
        self.assertEqual(m["recovery_s"](miss), 600)
        self.assertEqual(m["recovery_s"](row("a1", 0, "base", "off", 1)), 2.5)


class Statistics(unittest.TestCase):
    def test_effect_finds_a_shared_sign_and_no_effect_in_a_balance(self):
        clusters = {f"m{i}": f"c{i}" for i in range(12)}
        up = B.effect({m: 0.5 for m in clusters}, clusters)
        self.assertAlmostEqual(up["estimate"], 0.5)
        self.assertLess(up["p"], 0.01)
        self.assertGreater(up["lo"], 0)
        even = B.effect({m: (-1) ** i for i, m in enumerate(clusters)},
                        clusters)
        self.assertGreater(even["p"], 0.5)
        self.assertLess(even["lo"], 0)
        self.assertGreater(even["hi"], 0)

    def test_one_cluster_is_one_unit_however_many_mutants_it_holds(self):
        clusters = {f"m{i}": "c" for i in range(12)}
        self.assertGreater(B.effect({m: 1.0 for m in clusters},
                                    clusters)["p"], 0.9)

    def test_no_difference_at_all_has_p_one(self):
        self.assertEqual(B.effect({"a": 0.0, "b": 0.0},
                                  {"a": "a", "b": "b"})["p"], 1.0)

    def test_variance_splits_seed_noise_from_mutants(self):
        seeds = {("a", s, "base"): v for s, v in enumerate((1.0, -1.0))}
        seeds |= {("b", s, "base"): v for s, v in enumerate((1.0, -1.0))}
        v = B.variance(seeds)
        self.assertEqual((v["seed_variance"], v["mutant_variance"]), (2, 0))
        apart = {("a", 0, "base"): 1.0, ("a", 1, "base"): 1.0,
                 ("b", 0, "base"): -1.0, ("b", 1, "base"): -1.0}
        v = B.variance(apart)
        self.assertEqual((v["seed_variance"], v["mutant_variance"]), (0, 2))


    def test_predicted_error_falls_with_seeds_and_with_free_mutants(self):
        v = {"mutant_variance": 1.0, "seed_variance": 1.0}
        self.assertAlmostEqual(B.predicted_se([1] * 4, 1, v, 0.5),
                               (1 / 4 + 1 / 4) ** 0.5)
        self.assertLess(B.predicted_se([1] * 4, 4, v, 0.5),
                        B.predicted_se([1] * 4, 2, v, 0.5))
        # At correlation 1 a cluster's second mutant saves seed noise alone.
        self.assertAlmostEqual(B.predicted_se([2] * 4, 1, v, 1.0),
                               (1 / 4 + 1 / 8) ** 0.5)


class Report(unittest.TestCase):
    def test_writes_every_measure_and_the_interaction(self):
        rows = [row(f"{c}{i}", s, search, t, int(t == "breach"))
                for c in "abc" for i in (1, 2) for s in (0, 1)
                for search in ("base", "full") for t in ("off", "breach")]
        with tempfile.TemporaryDirectory() as tmp:
            runs = Path(tmp) / "runs.csv"
            with open(runs, "w", newline="") as handle:
                w = csv.DictWriter(handle, list(rows[0]))
                w.writeheader()
                w.writerows(rows)
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(B.main(["report", "--cap", "600", "--out",
                                         tmp, str(runs)]), 0)
            with open(Path(tmp) / "effects.csv", newline="") as handle:
                table = {(r["measure"], r["subset"]): r
                         for r in csv.DictReader(handle)}
        self.assertEqual(float(table["recovered", "all"]["estimate"]), 1)
        self.assertEqual(float(table["recovered", "interaction"]["estimate"]),
                         0)
        self.assertEqual({m for m, _ in table}, set(B.measures(600)))


class Draw(unittest.TestCase):
    def test_smoke_takes_one_mutant_from_each_of_twenty_clusters(self):
        specs = rx.PROFILES["breach-smoke"]["specs"]
        clusters = rx.seeded_clusters()
        for lang in rx.JOURNAL_LANGUAGES:
            mine = [s for s in specs
                    if s in set(rx.registry_role("seeded-mutant", (lang,)))]
            self.assertEqual(len(mine), 20)
            self.assertEqual(len({clusters[s] for s in mine}), 20)

    def test_campaign_takes_at_most_two_mutants_of_a_cluster(self):
        specs = rx.PROFILES["breach-tiebreak"]["specs"]
        clusters = rx.seeded_clusters()
        self.assertEqual((len(specs), len(set(specs))), (222, 222))
        for lang in rx.JOURNAL_LANGUAGES:
            pool = set(rx.registry_role("seeded-mutant", (lang,)))
            mine = [clusters[s] for s in specs if s in pool]
            self.assertEqual(set(mine), {clusters[s] for s in pool})
            self.assertLessEqual(max(map(mine.count, mine)), 2)

    def test_run_directory_names_parse(self):
        for arm in rx.BREACH_ARMS:
            m = B.RUN_DIR.match(f"sweep_B_{arm}_nsga2-apportion_wkoff_log_"
                                "ts-x__m1_seed02")
            self.assertEqual(m["search"], arm.removesuffix("-breach"))
            self.assertEqual(bool(m["breach"]), arm.endswith("-breach"))
            self.assertEqual((m["spec"], m["seed"]), ("ts-x__m1", "02"))


if __name__ == "__main__":
    unittest.main()
