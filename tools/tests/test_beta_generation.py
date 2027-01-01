"""Regression for the initial Colorless active origin stage."""
from copy import deepcopy
import importlib.util
from pathlib import Path
import unittest
from test_birth_readback import fixture as retention_fixture

spec = importlib.util.spec_from_file_location('generation', Path(__file__).resolve().parents[1] / 'Verify-BetaGeneration.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


def complete_sample(build='27215874'):
    evidence = retention_fixture()
    before, sample, after, replay = (evidence[key] for key in ('before', 'sample', 'after', 'replay'))
    sha256 = module.inputs.BUILD_IDENTITIES[build]
    for doc in (sample, replay):
        doc.update(game_build_id=build, executable_sha256=sha256)
    for doc in (before, after):
        doc['game_build_id'] = build
        doc['source']['executable_sha256'] = sha256
    before['native_initial_active_pool'] = dict(known=True, candidate_ids=['Target'])
    config = dict(prefer_higher_stats=True, prefer_target_skills=True, target_active_ids=['Target'],
                  target_passive_ids=['Passive'], protect_parental_target_mutations=True,
                  target_mutation_ids={'head': [60]})
    for doc in (before, sample, after):
        doc['birth_enhancements'] = config
    nonzero = ['body', 'head', 'tail', 'mouth', 'fur', 'arm_left', 'arm_right', 'leg_left', 'leg_right',
               'eye_left', 'eye_right', 'brow_left', 'brow_right', 'ear_left', 'ear_right']
    codes = (0, 1, 2, 9, 10, 13, 14, 11, 12, 15, 16, 17, 18, 19, 20)
    parts = [dict(slot=slot, native_kind_code=code, part_id=60, native_index_enabled=True,
                  lookup_part_id=60, native_definition_type=3, birth_defect=False)
             for slot, code in zip(nonzero, codes)]
    catalog = {'game_build_id': build, 'categories': {'abilities': {}, 'mutations': {
        f'{category}:60': {} for category in ('body', 'head', 'tail', 'mouth', 'texture', 'legs', 'eyes', 'eyebrows', 'ears')}}}
    sample['generation_input_observation'] = dict(complete=True, recorded_candidates=len(sample['candidates']))
    a, b = ({'base_stats': [stat] * 7, 'sex_code': sex, 'active_skill_slots': ['Target'],
             'passive_slots': [{'id': 'Passive', 'tier': 1}], 'physical_parts': parts}
            for sex, stat in ((0, 6), (1, 7)))
    actual = {row['id']: row for row in after['cats']}
    params, suppress = module.inputs.inheritance_parameters([])
    for c in sample['candidates']:
        parent_a, parent_b = module.readback.parent_ids(c)
        c['event_id'] = f'{parent_a}:{parent_b}'
        c['native_genetic_output'].update(id=c['id'], physical_parts=parts, native_inbreeding_coefficient=.25)
        if c['id'] in actual:
            actual[c['id']]['physical_parts'] = deepcopy(parts)
        changed = c['id'] == '10'
        g = dict(parent_a=dict(a, id=parent_a), parent_b=dict(b, id=parent_b), offspring_native_coi=.25, effects=[],
                 native_inheritance_rules=dict(parameters_at_zero_coi=params, suppress_new_disorder=suppress),
                 native_stat_inheritance=dict(observed_mask=127, original_base_stats=[6 if changed else 7] * 7),
                 initial_active_observation=dict(candidate_ids=['Target'], existing_active_slots=['None'] * 4,
                                                 selected_ids=['Target']))
        if changed:
            g['target_skill_replacements'] = [dict(passive=passive, original_id='None', preferred_id=skill)
                                              for passive, skill in ((False, 'Target'), (True, 'Passive'))]
            g['target_mutation_replacements'] = [dict(slot='head', original_id=1, preferred_id=60)]
        c['native_generation_inputs'] = g
    sample['stat_enhancement_readback'] = dict(verified_candidates=7, changed_candidates=1)
    sample['skill_enhancement_readback'] = dict(candidates_with_replacements=1)
    sample['mutation_enhancement_readback'] = dict(candidates_with_replacements=1)
    if build == '27561992':
        sample.update(house_type='House3', native_residents=150, native_kept_prefix=5, uncapped=False)
        sample.pop('native_sorted_ids', None)
        before['house_type']='House3'
    if build in ('27215874', '27388741'):
        sample['coi_post_shuffle_ids'] = sample['post_shuffle_ids'][3:]
        sample['coi_native_sorted_ids'] = sample['coi_post_shuffle_ids'][:]
    return sample, catalog, before, dict(replay=replay, after=after)


class InitialActiveTests(unittest.TestCase):
    def test_same_pid_different_session_rejected(self):
        sample, catalog, before, _ = complete_sample()
        sample['session_id'] = '101:other'
        with self.assertRaisesRegex(ValueError, 'night and process'):
            module.verify(sample, catalog, before)

    def test_single_colorless_starter_is_possible(self):
        self.assertEqual(module.active_origins(['Starter', 'A'], ['A'], [], {'Starter': {'class_id': 'Colorless'}}),
                         (True, ['Starter']))

    def test_nonparental_class_active_is_rejected(self):
        self.assertFalse(module.active_origins(['ClassSkill'], [], [], {'ClassSkill': {'class_id': 'Fighter'}})[0])

    def test_two_nonparental_starters_are_rejected(self):
        catalog = {s: {'class_id': 'Colorless'} for s in ('A', 'B')}
        self.assertFalse(module.active_origins(['A', 'B'], [], [], catalog)[0])

    def test_known_parent_skills_need_no_starter_claim(self):
        self.assertEqual(module.active_origins(['A', 'None'], ['A'], [], {}), (True, []))

    def test_upgraded_active_inherits_its_native_base_id(self):
        self.assertEqual(module.active_origins(['BatteryNuke', 'None'], ['BatteryNuke2'], [], {}), (True, []))

    def test_exact_observed_starter_beats_a_catalog_class_guess(self):
        self.assertTrue(module.active_origins(['Magnet'], [], [], {}, ['Magnet'])[0])
        self.assertFalse(module.active_origins(['Wrong'], [], [], {'Wrong': {'class_id': 'Colorless'}}, ['Magnet'])[0])

    def test_starter_pool_rejects_a_different_process(self):
        sample = dict(game_build_id=module.inputs.BUILD, executable_sha256=module.inputs.SHA256,
                      complete_candidate_sample=True, day=545, save_id='third.sav', process_id=101)
        before = dict(sample, snapshot_kind='live_house', complete=True,
                      source=dict(executable_sha256=sample['executable_sha256'], process_id=102),
                      native_initial_active_pool=dict(known=True))
        with self.assertRaisesRegex(ValueError, 'this night and process'):
            module.verify(sample, {'game_build_id': sample['game_build_id']}, before)

    def test_target_active_replacement_requires_owned_normalized_id(self):
        config = dict(prefer_target_skills=True, target_active_ids=['A', 'B'])
        parent = dict(active_skill_slots=['B2', 'A4'])
        change = dict(passive=False, original_id='None', preferred_id='A')
        self.assertTrue(module.valid_skill_replacement(change, parent, parent, config))
        self.assertFalse(module.valid_skill_replacement(dict(change, preferred_id='B'), parent, parent, config))
        self.assertFalse(module.valid_skill_replacement(dict(change, original_id='B'), parent, parent, config))

    def test_mutation_readback_requires_an_enabled_parent_and_the_actual_output(self):
        config = dict(protect_parental_target_mutations=True, target_mutation_ids={'arms': [17]})
        part = dict(slot='arm_left', part_id=17, native_definition_type=3, birth_defect=False)
        parent = dict(physical_parts=[part])
        output = dict(arm_right=dict(part, slot='arm_right'))
        change = dict(slot='arm_right', original_id=1, preferred_id=17)
        self.assertTrue(module.valid_mutation_replacement(change, parent, parent, output, config))
        changed_parent = dict(physical_parts=[dict(part, native_index_enabled=False)])
        self.assertFalse(module.valid_mutation_replacement(change, changed_parent, changed_parent, output, config))
        self.assertFalse(module.valid_mutation_replacement(change, parent, parent, {'arm_right': dict(part, part_id=2)}, config))
        unknown_definition = dict(physical_parts=[dict(part, native_definition_type=None)])
        self.assertFalse(module.valid_mutation_replacement(change, unknown_definition, unknown_definition, output, config))

    def test_dynamic_quota_boundaries(self):
        sample, catalog, before, _ = complete_sample("27561992")
        sample.update(house_type="House1",native_residents=15,native_kept_prefix=5)
        self.assertTrue(module.verify(sample,catalog,before)["passed"])
        sample.update(native_residents=13,native_kept_prefix=7,uncapped=True)
        self.assertTrue(module.verify(sample,catalog,before)["passed"])
        sample["native_kept_prefix"]=5
        self.assertFalse(module.verify(sample,catalog,before)["passed"])

    def test_exact_build_specific_generation_sorts(self):
        for build in module.inputs.BUILD_IDENTITIES:
            sample, catalog, before, _ = complete_sample(build)
            report = module.verify(sample, catalog, before, module.POSITIVE_CONTROLS)
            self.assertTrue(report['passed'], report['failures'])
            self.assertEqual('stable_native_coi_sort' in report['checks'], build in ('27215874', '27388741'))
        sample, catalog, before, _ = complete_sample()
        sample['coi_native_sorted_ids'].reverse()
        report = module.verify(sample, catalog, before)
        self.assertIn({'category': 'stable_native_coi_sort', 'identity': 'whole_sample'}, report['failures'])
        sample['coi_post_shuffle_ids'][0] = '10'
        with self.assertRaisesRegex(ValueError, 'after the three stats winners'):
            module.verify(sample, catalog, before)
        sample['executable_sha256'] = module.inputs.SHA256
        with self.assertRaisesRegex(ValueError, 'Exact beta identity'):
            module.verify(sample, catalog, before)

    def test_positive_controls_require_retention_and_same_genetic_fields(self):
        sample, catalog, before, retention = complete_sample()
        report = module.verify(sample, catalog, before, retention=retention,
                               require_retained_positive=module.POSITIVE_CONTROLS)
        self.assertTrue(report['passed'], report['failures'])
        self.assertEqual(report['retained_positive_candidate_ids'], {key: ['10'] for key in module.POSITIVE_CONTROLS})
        retention['after']['cats'][0]['physical_parts'][1]['part_id'] = 61
        report = module.verify(sample, catalog, before, retention=retention,
                               require_retained_positive=('target-mutation',))
        self.assertEqual(report['positive_candidate_ids']['target-mutation'], ['10'])
        self.assertEqual(report['retained_positive_candidate_ids']['target-mutation'], [])
        self.assertFalse(report['passed'])


if __name__ == '__main__':
    unittest.main()
