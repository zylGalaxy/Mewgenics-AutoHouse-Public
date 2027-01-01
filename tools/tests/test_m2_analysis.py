"""Exercise the compiled M2 CLI with synthetic snapshot/config boundaries."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

parser = argparse.ArgumentParser()
parser.add_argument("--analyzer", required=True)
options, remaining = parser.parse_known_args()
ANALYZER = str(Path(options.analyzer).resolve())


class AnalysisTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="autohouse-m2-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.snapshot = {
            "schema_version": 1, "snapshot_kind": "saved_house_partial",
            "source": {"live_memory": False}, "save_id": "synthetic",
            "state_version": 1, "game_build_id": "test", "day": 1,
            "complete": False, "planning_ready": False, "missing_fields": [],
            "rooms": [{"id": "R"}], "furniture": [],
            "pedigree": [{"id": i, "confirmed_founder": True} for i in ("a", "b")],
            "cats": [dict(id=i, name=i, alive=True, breeding_eligible=True,
                          sex=sex, breeding_type="ordinary", room_id="R",
                          base_stats=[7] * 7, user_protected=(i == "a"),
                          physical_parts=[dict(slot="head", part_id=1, birth_defect=False)],
                          active_skill_slots=["X", "None"])
                     for i, sex in (("a", "male"), ("b", "female"))],
        }
        self.policy = {"selection": {"all7": True}, "profiles": [
            {"id": "p", "allowed": {"head": ["head:1"]}, "skills": ["X"]}]}
        self.rules = {"game_build_id": "test", "birth_reset_probability": 0}
        self.save_inputs()

    def save_inputs(self):
        for name, value in (("snapshot", self.snapshot), ("policy", self.policy), ("rules", self.rules)):
            (self.root / f"{name}.json").write_text(json.dumps(value), encoding="utf-8")

    def run_cli(self, *extra, success=True):
        result = subprocess.run([ANALYZER, "--snapshot", str(self.root / "snapshot.json"),
                                 "--policy", str(self.root / "policy.json"),
                                 "--rules", str(self.root / "rules.json"),
                                 "--output", str(self.root / "output.json"), *extra],
                                capture_output=True, encoding="utf-8")
        self.assertEqual(result.returncode, 0 if success else 1, result.stderr)
        return result

    def report(self):
        return json.loads((self.root / "output.json").read_text(encoding="utf-8"))

    def test_complete_conditional_prediction_and_read_only_report(self):
        before = (self.root / "snapshot.json").read_bytes()
        self.run_cli("--stimulation", "0")
        r = self.report()
        self.assertFalse(r["game_writes"])
        self.assertFalse(r["planning_ready"])
        self.assertNotIn("cleanup_preview", r)
        self.assertIn("manual_lock", r["assets"]["protected_cats"]["a"])
        pair = r["breeding"]["candidates"][0]
        self.assertTrue(pair["confirmed_compatible"])
        self.assertEqual(pair["offspring_coi"], 0)
        self.assertAlmostEqual(pair["profile_with_skills_probabilities_given_birth"]["p"]["value"], .216)
        self.assertEqual((self.root / "snapshot.json").read_bytes(), before)

    def test_unavailable_parent_does_not_replace_housed_stock(self):
        for room, boxed, stray in (("AdventureBox", True, False), ("HousePipe", False, False),
                                   (None, False, False), ("R", True, False), (None, False, True)):
            with self.subTest(room=room, boxed=boxed, stray=stray):
                self.snapshot["cats"][1].update(room_id=room, in_adventure_box=boxed, stray=stray)
                self.save_inputs()
                self.run_cli()
                report = self.report()
                stock = report["assets"]["profiles"][0]
                self.assertEqual(stock["carriers"], 1)
                self.assertEqual(stock["maximum_disjoint_ordinary_pairs"], 0)
                self.assertEqual(stock["stray_candidate_ids"], ["b"] if stray else [])
                self.assertEqual(report["breeding"]["candidate_count"], 0)
                self.assertEqual(report["breeding"]["all7_natural_selection"], [])

    def test_import_profile_retains_logical_catalog_ids(self):
        self.run_cli("--import-profile", "a")
        r = self.report()
        self.assertEqual(r["imported_profile"]["allowed"], {"head": ["head:1"]})
        self.assertEqual(r["assets"]["profiles"][1]["id"], "cat:a")

    def test_missing_import_cat_rejected(self):
        self.run_cli("--import-profile", "absent", success=False)

    def test_disposition_requires_verified_live_contract(self):
        self.run_cli("--disposition-preview", success=False)
        self.assertFalse((self.root / "output.json").exists())

    def test_tasks_require_disposition_mode(self):
        self.run_cli("--tasks", str(self.root / "policy.json"), success=False)

    def test_disposition_cannot_implicitly_change_the_target_library(self):
        self.run_cli("--disposition-preview", "--import-profile", "a", success=False)

    def test_wrong_build_rejected(self):
        self.rules["game_build_id"] = "other"
        self.save_inputs()
        self.run_cli(success=False)

    def test_missing_build_not_inferred_from_saved_format(self):
        self.snapshot.pop("game_build_id")
        self.save_inputs()
        self.run_cli(success=False)

    def test_fingerprint_mismatch_rejected(self):
        self.snapshot["source"]["executable_sha256"] = "one"
        self.rules["executable_sha256"] = "two"
        self.save_inputs()
        self.run_cli(success=False)

    def test_inputs_cannot_be_overwritten(self):
        before = (self.root / "snapshot.json").read_bytes()
        self.run_cli("--output", str(self.root / "snapshot.json"), success=False)
        self.assertEqual((self.root / "snapshot.json").read_bytes(), before)

    def test_invalid_stimulation_rejected(self):
        for value in ("2junk", "nan", "inf"):
            with self.subTest(value=value):
                self.run_cli("--stimulation", value, success=False)

    def test_unknown_option_rejected(self):
        self.run_cli("--unknown", "x", success=False)

    def test_unknown_sex_and_missing_pedigree_stay_unknown(self):
        self.snapshot["pedigree"] = None
        for cat in self.snapshot["cats"]:
            cat.pop("sex")
            cat.pop("breeding_type")
        self.save_inputs()
        self.run_cli()
        pair = self.report()["breeding"]["candidates"][0]
        self.assertIsNone(pair["confirmed_compatible"])
        self.assertIsNone(pair["offspring_coi"])
        self.assertIsNone(pair["native_offspring_coi"])
        self.assertEqual(self.report()["breeding"]["all7_natural_selection"], [])

    def test_missing_skill_and_disorder_fields_do_not_mean_empty(self):
        self.snapshot["cats"][0].pop("active_skill_slots")
        self.save_inputs()
        self.run_cli()
        pair = self.report()["breeding"]["candidates"][0]
        self.assertIsNone(pair["active_skill_probabilities"])
        self.assertIsNone(pair["disorders"]["inherited_probabilities"])
        self.assertEqual(pair["profile_with_skills_probabilities_given_birth"]["p"],
                         {"lower": 0, "upper": 1, "value": None})


if __name__ == "__main__":
    unittest.main(argv=[__file__, *remaining])
