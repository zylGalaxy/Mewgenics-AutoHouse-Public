"""Compiled CLI boundaries, feasibility and deterministic offline comparison."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

parser = argparse.ArgumentParser()
parser.add_argument("--planner", required=True)
options, remaining = parser.parse_known_args()
PLANNER = str(Path(options.planner).resolve())


class PlanningTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="autohouse-m3-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.snapshot = dict(schema_version=1, snapshot_kind="saved_house_partial",
                             source={"live_memory": False}, save_id="test", state_version=1,
                             game_build_id="test", day=2, complete=False, planning_ready=False,
                             missing_fields=[], rooms=[{"id": "A"}, {"id": "B"}], furniture=[],
                             pedigree=[dict(id=i, confirmed_founder=True) for i in "abcd"],
                             cats=[dict(id=i, alive=True, breeding_eligible=True, age_days=2,
                                        room_id="A" if i in "ab" else "B",
                                        sex="male" if i in "ab" else "female", breeding_type="ordinary",
                                        physical_parts=[dict(slot="head", part_id=1, birth_defect=False)],
                                        base_stats=[7]*7, active_skill_slots=[], passive_slots=[], disorder_slots=[])
                                   for i in "abcd"])
        self.policy = {"asset_library_initialized": True, "profiles": [
            {"id": "p", "allowed": {"head": ["head:1"]}}]}
        self.rules = {"game_build_id": "test", "birth_reset_probability": 0}
        self.planner = dict(seed=42, iterations=300, greedy_passes=2, rooms=[
            dict(id=i, role="breeding", capacity=2, safe=True, breeding=True,
                 pair_capacity=1, exemption="unknown") for i in ("A", "B")])
        self.save_inputs()

    def save_inputs(self):
        for name in ("snapshot", "policy", "rules", "planner"):
            (self.root / f"{name}.json").write_text(json.dumps(getattr(self, name)), encoding="utf-8")

    def run_cli(self, *extra, success=True, output=None):
        command = [PLANNER]
        for name in ("snapshot", "policy", "rules", "planner"):
            command += [f"--{name}", str(self.root / f"{name}.json")]
        command += ["--output", str(output or self.root / "output.json"), *extra]
        result = subprocess.run(command, capture_output=True, encoding="utf-8")
        self.assertEqual(result.returncode, 0 if success else 1, result.stderr)
        if success:
            return json.loads((self.root / "output.json").read_text(encoding="utf-8"))

    def test_comparison_and_input_immutability(self):
        before = {p: p.read_bytes() for p in self.root.glob("*.json")}
        report = self.run_cli()
        self.assertEqual(report["status"], "offline_feasible")
        self.assertEqual(report["original"]["matched_pairs"], [])
        self.assertEqual(len(report["greedy"]["matched_pairs"]), 2)
        self.assertEqual(report["annealed"]["moves"], 2)
        self.assertEqual(report["annealed"]["score"][0], 0)
        self.assertFalse(report["planning_ready"])
        self.assertFalse(report["game_writes"])
        self.assertTrue(report["action_preview"]["preview_only"])
        self.assertFalse(report["action_preview"]["sequence_feasible"])
        self.assertEqual(len(report["action_preview"]["blocked_moves"]), 2)
        self.assertEqual(report["journal"]["runs"], [])
        self.assertIsNone(report["annealed"]["retained_offspring_prediction"])
        again = self.run_cli()
        self.assertEqual(again["annealed"], report["annealed"])
        self.assertEqual(before, {p: p.read_bytes() for p in before})

    def test_capacity_repair_and_failure(self):
        self.planner["rooms"][0]["capacity"] = 1
        self.planner["rooms"][1]["capacity"] = 3
        self.save_inputs()
        report = self.run_cli()
        self.assertFalse(report["original"]["feasible"])
        self.assertTrue(report["greedy"]["feasible"])
        self.planner["rooms"][1]["capacity"] = 2
        self.save_inputs()
        report = self.run_cli()
        self.assertEqual(report["status"], "infeasible")
        self.assertEqual(report["action_preview"]["actions"], [])

    def test_safe_and_task_cats_can_leave_unsafe_rooms_unless_manually_locked(self):
        self.policy["profiles"] = []
        self.planner.update(task_ids=["a"], safe_ids=["b"])
        self.planner["rooms"][0].update(safe=False)
        self.planner["rooms"][1].update(capacity=4)
        self.save_inputs()
        report = self.run_cli()
        self.assertEqual(report["status"], "offline_feasible")
        rooms = {row["cat_id"]: row["room_id"] for row in report["annealed"]["assignment"]}
        self.assertEqual((rooms["a"], rooms["b"]), ("B", "B"))
        self.policy["protected_ids"] = ["a"]
        self.save_inputs()
        self.assertEqual(self.run_cli()["status"], "infeasible")

    def test_whole_house_cleanup_includes_manual_rooms_but_preserves_protected_dead_cats(self):
        self.planner["rooms"][0]["role"] = "manual"
        self.planner["safe_ids"] = ["c"]
        self.planner["task_ids"] = ["d"]
        for cat in self.snapshot["cats"]:
            cat.update(alive=False, user_protected=False)
        self.snapshot["furniture"] = [
            dict(instance_id=i, type_id="poop", room_id=i, locked=False) for i in ("A", "B")]
        self.save_inputs()
        actions = self.run_cli("--cleanup-poop")["cleanup_preview"]["actions"]
        self.assertCountEqual([(a["kind"], a["subject_id"]) for a in actions], [
            ("TrashDeadCat", "a"), ("TrashDeadCat", "b"), ("CleanPoop", "A"), ("CleanPoop", "B")])

    def test_unknown_sex_does_not_gain_forecast_pairs(self):
        for cat in self.snapshot["cats"]:
            cat.pop("sex")
            cat.pop("breeding_type")
        self.save_inputs()
        report = self.run_cli()
        self.assertGreater(report["unknown_pair_room_combinations"], 0)
        self.assertEqual(report["annealed"]["matched_pairs"], [])
        self.assertEqual(report["annealed"]["moves"], 0)

    def test_manual_room_and_locked_cat(self):
        self.snapshot["cats"][0]["user_protected"] = True
        self.planner["rooms"][0]["role"] = "manual"
        self.save_inputs()
        report = self.run_cli()
        assignment = {a["cat_id"]: a["room_id"] for a in report["annealed"]["assignment"]}
        self.assertEqual(assignment["a"], "A")
        self.assertEqual(assignment["b"], "A")
        self.assertEqual(assignment["c"], "B")

    def test_room_scenario_exempt_limited_mixed_unknown(self):
        for states in (("limited", "limited"), ("exempt", "exempt"), ("limited", "exempt"), ("unknown", "unknown")):
            for room, state in zip(self.planner["rooms"], states):
                room.update(exemption=state, evidence="synthetic assumption")
            self.save_inputs()
            report = self.run_cli()
            self.assertEqual([r["exemption"] for r in report["room_scenarios"]], list(states))
            self.assertEqual(report["birth_selection_status"], "unknown_pending_verified_selector")
            self.assertIsNone(report["annealed"]["retained_offspring_prediction"])

    def test_task_protection_and_daily_preview(self):
        task = {"schema_version": 1, "save_id": "test", "tasks": [dict(
            id="cross", profile_id="p", stage="donor_cross", participants=["a", "c"], observed_ids=["forecast"])]}
        path = self.root / "tasks.json"
        path.write_text(json.dumps(task), encoding="utf-8")
        report = self.run_cli("--tasks", str(path))
        self.assertEqual(report["tasks"]["tasks"][0]["stage"], "donor_cross")
        self.assertIn("forecast", report["tasks"]["tasks"][0]["last_rejected_ids"])
        self.assertEqual(json.loads(path.read_text()), task)
        journal = {"schema_version": 1, "save_id": "test", "runs": [{"day": 2, "success": True, "run_id": "past"}]}
        path = self.root / "journal.json"
        path.write_text(json.dumps(journal), encoding="utf-8")
        self.assertFalse(self.run_cli("--journal", str(path))["scheduler"]["may_plan"])
        self.assertTrue(self.run_cli("--journal", str(path), "--manual")["scheduler"]["may_plan"])

    def test_beta_joint_sample_uses_global_mixed_room_ranks(self):
        identity = '64579ad5c1c8759867edeff7bbfc7b482245db71260917c05c938e88fe3cc8b0'
        self.snapshot['game_build_id'] = self.rules['game_build_id'] = '27136843'
        self.snapshot['source']['executable_sha256'] = identity
        self.rules['executable_sha256'] = identity
        for room in self.planner['rooms']:
            room.update(exemption='exempt' if room['id'] == 'B' else 'limited', evidence='synthetic assumption')
        self.save_inputs()
        sample = dict(schema_version=1, complete_candidate_sample=True, game_build_id='27136843',
                      executable_sha256=identity, post_shuffle_ids=[str(i) for i in range(7)],
                      candidates=[dict(id=str(i), room_id='B' if i in (0, 6) else 'A', event_id='twins',
                                       base_stats=[7-i]*7, target_traits={'target': i == 5}) for i in range(7)])
        path = self.root / 'sample.json'
        path.write_text(json.dumps(sample), encoding='utf-8')
        report = self.run_cli('--birth-sample', str(path))
        self.assertEqual(report['sample_birth_selection']['retained_ids'], ['0', '1', '2', '3', '4', '6'])
        self.assertIsNone(report['annealed']['retained_offspring_prediction'])
        self.assertFalse(report['planning_ready'])
        self.assertFalse(report['game_writes'])
        sample['rooms'] = [dict(id=room, exemption='limited', evidence='fixture sort observation')
                           for room in ('A', 'B')]
        path.write_text(json.dumps(sample), encoding='utf-8')
        native_rooms = self.run_cli('--birth-sample', str(path))['sample_birth_selection']
        self.assertEqual(native_rooms['retained_ids'], ['0', '1', '2', '3', '4'])
        self.assertEqual(native_rooms['room_evidence_source'], 'birth_sample')
        sample['complete_candidate_sample'] = False
        path.write_text(json.dumps(sample), encoding='utf-8')
        self.run_cli('--birth-sample', str(path), success=False)

    def test_new_beta_cli_replays_two_pass_birth_sample(self):
        build = '27215874'
        digest = '2817c169ed2ff2e35a87a2ad010d45b0a163fe1bedf3a6b0bb9f4eadb6fef2c5'
        self.snapshot['game_build_id'] = build
        self.snapshot['source']['executable_sha256'] = digest
        self.rules.update(game_build_id=build, executable_sha256=digest)
        self.save_inputs()
        sample = dict(schema_version=1, complete_candidate_sample=True,
                      game_build_id=build, executable_sha256=digest,
                      post_shuffle_ids=[str(i) for i in range(8)],
                      coi_post_shuffle_ids=['7', '4', '6', '3', '5'],
                      rooms=[dict(id='A', exemption='limited', evidence='fixture'),
                             dict(id='B', exemption='exempt', evidence='fixture')],
                      candidates=[dict(id=str(i), room_id='B' if i == 5 else 'A', event_id='twins',
                                       base_stats=[8-i]*7, native_genetic_output={
                                           'native_inbreeding_coefficient': .1 if i in (6, 7) else .2})
                                  for i in range(8)])
        path = self.root / 'sample.json'
        path.write_text(json.dumps(sample), encoding='utf-8')
        report = self.run_cli('--birth-sample', str(path))
        self.assertEqual(report['sample_birth_selection']['retained_ids'], ['0', '1', '2', '7', '6', '5'])
        self.assertFalse(report['planning_ready'])
        self.snapshot['source'].update(process_id=101, session_id='101:first')
        self.save_inputs()
        sample.update(process_id=101, session_id='101:second')
        path.write_text(json.dumps(sample), encoding='utf-8')
        self.run_cli('--birth-sample', str(path), success=False)
        sample['session_id'] = '101:first'
        path.write_text(json.dumps(sample), encoding='utf-8')
        self.run_cli('--birth-sample', str(path))
        sample['coi_post_shuffle_ids'].remove('6')
        path.write_text(json.dumps(sample), encoding='utf-8')
        self.run_cli('--birth-sample', str(path), success=False)

    def test_beta_mc_cli_selects_a_feasible_final_preview_without_native_readiness(self):
        identity = '64579ad5c1c8759867edeff7bbfc7b482245db71260917c05c938e88fe3cc8b0'
        self.snapshot.update(snapshot_kind='live_house', complete=True, food=500, food_capacity=500,
                             global_appeal=0, stray_cat_ids=[], inventory_furniture_instance_ids=[],
                             catalog_annotation={'catalog_version': 1}, native_breeding_inputs={'complete': True})
        self.snapshot['source'].update(live_memory=True, executable_sha256=identity)
        self.snapshot['game_build_id'] = self.rules['game_build_id'] = '27136843'
        self.rules.update(executable_sha256=identity, birth_reset_probability=.2)
        attrs = dict.fromkeys(('Comfort', 'Appeal', 'Health', 'Stimulation', 'Mutation', 'Evolution', 'FoodStorage'), 0)
        for r in self.snapshot['rooms']:
            members = [c['id'] for c in self.snapshot['cats'] if c['room_id'] == r['id']]
            r.update(resident_count=len(members), cat_ids=members, furniture_instance_ids=[],
                     comfort_population_penalty_applied=True, geometry={}, catalog={'status': 'resolved'},
                     base_attributes=attrs, effective_attributes=attrs,
                     native_birth_rules=dict(kinship_aversion_effect_enum=39, kinship_aversion=0,
                                             comfort_multiplier=1., prevent_kittens=False,
                                             allow_gay_kittens=False, remove_kitten_limit=False),
                     native_inheritance_rules=dict(schema=1, suppress_new_disorder=False,
                         parameters_at_zero_coi=[.2, .02, .05, .15, .15, .02, 1., 1., 0., 1., 1., 0., 1., 1., 0., 0., 0.]))
        slots = ('head', 'body', 'tail', 'mouth', 'fur', 'arm_left', 'arm_right', 'leg_left', 'leg_right',
                 'eye_left', 'eye_right', 'brow_left', 'brow_right', 'ear_left', 'ear_right')
        for c in self.snapshot['cats']:
            c.update(name=c['id'], sex_code=0 if c['sex'] == 'male' else 1, sex_presentation_code=0,
                     alive=True, retired=False, is_kitten=False, expedition_eligible=True, user_protected=False,
                     effective_stats=[7]*7, injury_counts=[0]*16, equipment_slots=[], parents={},
                     lifecycle={'age_days': 2}, personality=dict(libido_raw=1., sexuality_raw=0., fertility_raw=1.),
                     relationships=dict(lover_id_raw='-1', love_raw=0., enemy_id_raw='-1', hate_raw=0., aggression_raw=0.),
                     physical_parts=[dict(slot=s, part_id=1, birth_defect=False) for s in slots],
                     native_has_class_active=False, native_has_class_passive=False,
                     compatibility={other['id']: float(c['sex'] != other['sex']) for other in self.snapshot['cats']},
                     native_pair_kinship={other['id']: 0. for other in self.snapshot['cats']})
        self.save_inputs()
        path = self.root / 'mc.json'
        path.write_text(json.dumps(dict(samples=8, seed=17)), encoding='utf-8')
        report = self.run_cli('--mc', str(path))
        mc = report['monte_carlo_comparison']
        self.assertFalse(mc['calibrated'])
        self.assertFalse(mc['execution_eligible'])
        self.assertFalse(mc['changes_search_objective'])
        self.assertEqual(mc['layouts']['original']['potential_births']['mean'], 0.)
        self.assertEqual(mc['layouts']['annealed']['retained_offspring']['mean'], 2.)
        self.assertFalse(report['planning_ready'])
        self.assertEqual(report['final_selection']['selected_layout'], 'original')
        self.assertTrue(report['action_preview']['sequence_feasible'])
        self.assertEqual(report['action_preview']['actions'], [])
        self.assertFalse(report['final_selection']['execution_eligible'])
        starts = self.root / 'starts.json'
        route = dict(id='selected-route', profile_id='p', parent_a='a', parent_b='c',
                     steps=[dict(room_id='A'), dict(room_id='A', partner_id='b')])
        starts.write_text(json.dumps(dict(schema_version=1, routes=[route])), encoding='utf-8')
        started = self.run_cli('--start-tasks', str(starts))
        task = started['tasks']['tasks'][0]
        self.assertEqual(task['stage'], 'donor_cross')
        self.assertEqual(set(task['participants']), {'a', 'b', 'c'})
        self.assertEqual(set(task['tracking']['baseline_resident_ids']), {'a', 'b', 'c', 'd'})
        self.assertEqual(task['intermediate_ids'], [])
        self.assertFalse(started['game_writes'])
        before = starts.read_bytes()
        self.run_cli('--start-tasks', str(starts), output=starts, success=False)
        self.assertEqual(starts.read_bytes(), before)
        route['steps'][1]['partner_id'] = 'forecast'
        starts.write_text(json.dumps(dict(schema_version=1, routes=[route])), encoding='utf-8')
        self.run_cli('--start-tasks', str(starts), success=False)
        for invalid in ([], {'samples': 1}, {'samples': 2.5}, {'seed': -1}, {'samples': 100001}, {'calibrated': True}):
            path.write_text(json.dumps(invalid), encoding='utf-8')
            self.run_cli('--mc', str(path), success=False)

    def test_malformed_constraints_rejected(self):
        for key, value in (("capacity", -1), ("capacity", 1.5), ("role", "guessed"),
                           ("exemption", "unlimited"), ("id", "absent")):
            with self.subTest(key=key, value=value):
                original = self.planner["rooms"][0].copy()
                self.planner["rooms"][0][key] = value
                self.save_inputs()
                self.run_cli(success=False)
                self.planner["rooms"][0] = original

    def test_lookahead_requires_its_catalog_and_protects_inputs(self):
        route = self.root / 'route.json'
        catalog = self.root / 'catalog.json'
        route.write_text('{}', encoding='utf-8')
        catalog.write_text('{}', encoding='utf-8')
        self.run_cli('--lookahead', str(route), success=False)
        self.run_cli('--auto-lookahead', success=False)
        self.run_cli('--auto-lookahead', '--auto-lookahead', '--catalog', str(catalog), success=False)
        self.run_cli('--auto-lookahead', '--lookahead', str(route), '--catalog', str(catalog), success=False)
        self.run_cli('--catalog', str(catalog), success=False)
        before = catalog.read_bytes()
        self.run_cli('--lookahead', str(route), '--catalog', str(catalog), output=catalog, success=False)
        self.assertEqual(catalog.read_bytes(), before)
        self.run_cli('--auto-lookahead', '--catalog', str(catalog), output=catalog, success=False)
        self.assertEqual(catalog.read_bytes(), before)

    def test_build_and_fingerprint_binding(self):
        self.rules["game_build_id"] = "other"
        self.save_inputs()
        self.run_cli(success=False)
        self.rules["game_build_id"] = "test"
        self.snapshot["source"]["executable_sha256"] = "one"
        self.rules["executable_sha256"] = "two"
        self.save_inputs()
        self.run_cli(success=False)

    def test_output_cannot_overwrite_input(self):
        before = (self.root / "snapshot.json").read_bytes()
        self.run_cli(output=self.root / "snapshot.json", success=False)
        self.run_cli(output=Path(str(self.root / "snapshot.json").upper()), success=False)
        alias = self.root / "hardlink.json"
        os.link(self.root / "snapshot.json", alias)
        self.run_cli(output=alias, success=False)
        self.run_cli("--output", str(self.root / "other.json"), success=False)
        self.assertEqual((self.root / "snapshot.json").read_bytes(), before)

    def test_cleanup_check_resident_location_and_default_scope(self):
        for cat in self.snapshot["cats"]:
            cat.update(alive=False, user_protected=False)
        self.snapshot["cats"][1].update(room_id="AdventureBox", in_adventure_box=True)
        self.snapshot["cats"][2].update(room_id=None, stray=True)
        self.snapshot["cats"][3].update(room_id="HousePipe")
        self.snapshot["furniture"] = [dict(instance_id="a", type_id="poop", room_id="A", locked=False)]
        self.save_inputs()
        for flags, kinds in (([], ["TrashDeadCat"]), (["--cleanup-poop"], ["TrashDeadCat", "CleanPoop"])):
            actions = self.run_cli(*flags)["cleanup_preview"]["actions"]
            self.assertEqual([(a["kind"], a["subject_id"], a["source_room"]) for a in actions],
                             [(kind, "a", "A") for kind in kinds])

    def test_cleanup_poop_preview_uses_stable_unlocked_instance(self):
        self.snapshot["furniture"] = [
            {"instance_id": "poop-a", "type_id": "poop", "room_id": "A", "locked": False},
            {"instance_id": "poop-b", "type_id": "poop", "room_id": "B", "locked": True},
            {"instance_id": "poop-c", "type_id": "poop", "room_id": "", "locked": False},
            {"instance_id": "chair", "type_id": "chair", "room_id": "A", "locked": False},
        ]
        self.save_inputs()
        report = self.run_cli("--cleanup-poop")
        actions = report["cleanup_preview"]["actions"]
        self.assertEqual(len(actions), 1)
        self.assertEqual(actions[0]["kind"], "CleanPoop")
        self.assertEqual(actions[0]["subject_id"], "poop-a")
        self.assertEqual(actions[0]["source_room"], "A")
        self.assertTrue(report["cleanup_preview"]["preview_only"])
        self.assertFalse(report["game_writes"])

    def test_cleanup_poop_rejects_duplicate_instance_ids(self):
        self.snapshot["furniture"] = [
            {"instance_id": "poop-a", "type_id": "poop", "room_id": "A", "locked": False},
            {"instance_id": "poop-a", "type_id": "poop", "room_id": "B", "locked": False},
        ]
        self.save_inputs()
        self.run_cli("--cleanup-poop", success=False)


if __name__ == "__main__":
    unittest.main(argv=[__file__, *remaining])
