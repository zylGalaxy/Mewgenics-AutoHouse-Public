"""Regression tests for keeping selection, genetic output and disk evidence distinct."""
from copy import deepcopy
import importlib.util
from pathlib import Path
import unittest


spec = importlib.util.spec_from_file_location(
    'readback', Path(__file__).resolve().parents[1] / 'Compare-BirthReadback.py')
readback = importlib.util.module_from_spec(spec)
spec.loader.exec_module(readback)


def fixture():
    rooms = [{'id': name, 'native_birth_rules': {'remove_kitten_limit': exempt}}
             for name, exempt in (('A', False), ('B', True))]
    before = dict(complete=True, snapshot_kind='live_house', save_id='third.sav',
                  day=545, game_build_id='27136843', state_version=4,
                  source=dict(process_id=101, session_id='101:first', executable_sha256=readback.BUILD_IDENTITIES['27136843']),
                  rooms=rooms, cats=[dict(id=str(index), room_id=room, alive=True, stray=False)
                                     for index, room in enumerate(('A', 'A', 'B', 'B'), start=1)])
    candidates = []
    for n in range(7):
        genes = dict(sex_code=0, sex_presentation_code=0, base_stats=[7] * 7,
                     physical_parts=[dict(slot='fur', part_id=60)], active_skill_slots=['Target'],
                     passive_slots=[dict(id='Passive', tier=1)], disorder_slots=[])
        room = 'B' if n in (2, 5) else 'A'
        parents = dict(parent_a='3', parent_b='4') if room == 'B' else dict(parent_a='1', parent_b='2')
        candidates.append(dict(id=str(n + 10), room_id=room,
                               base_stats=genes['base_stats'], parents=parents, native_genetic_output=genes))
    ids = [c['id'] for c in candidates]
    sample = dict(save_id='third.sav', day=545, game_build_id='27136843', executable_sha256=before['source']['executable_sha256'],
                  process_id=101, complete_candidate_sample=True, candidates=candidates,
                  post_shuffle_ids=ids, native_sorted_ids=ids,
                  rooms=[dict(id='A', exemption='limited'), dict(id='B', exemption='exempt')])
    replay = dict(save_id='third.sav', day=545, game_build_id='27136843', executable_sha256=before['source']['executable_sha256'],
                  state_version='4', source_session_id='101:first',
                  sample_birth_selection=dict(known=True, candidate_count=7, retained_ids=ids[:6]))
    after = deepcopy(before)
    after['day'] = 546
    after['cats'] = [dict(**deepcopy(c['native_genetic_output']), id=c['id'], room_id=c['room_id'],
                          parents=dict(c['parents'], source='live_cat_manager'), alive=True, stray=False)
                     for c in candidates[:6]]
    disk = dict(snapshot_kind='saved_house_partial', day=546, source=dict(kind='closed_save_file',
                sqlite_read_only=True, live_memory=False, sha256='save-digest'), cats=deepcopy(after['cats']))
    for c in disk['cats']:
        c['dead_flag'] = False
        c['parents']['source'] = 'files.pedigree'
    reloaded = deepcopy(after)
    reloaded['source'].update(process_id=102, session_id='102:reload')
    return dict(before=before, sample=sample, replay=replay, after=after,
                disk=disk, disk_sha256='save-digest', reloaded=reloaded)


def paired_fixture():
    baseline = fixture()['before']
    baseline['cats'].append(dict(id='5', room_id='A', alive=True, stray=False))
    baseline['furniture'] = []
    for room in baseline['rooms']:
        room.update(resident_count=3 if room['id'] == 'A' else 2, native_inheritance_rules={},
                    base_attributes={}, furniture_instance_ids=[])
        room['native_birth_rules']['comfort_multiplier_for_population'] = 1.0
    policy = {'settings': {}, 'effective_protected_ids': []}
    assignments = {'original': [], 'greedy': [{'cat_id': '5', 'room_id': 'B'}]}
    bounds = {metric: {'lower': {'mean': -1.0, 'monte_carlo_standard_error': 0.05},
                       'upper': {'mean': 0.0, 'monte_carlo_standard_error': 0.05}} for metric in readback.LAYOUT_METRICS}
    bounds['retained_target_skill_candidates']['upper']['mean'] = -.25
    prediction = dict(model='beta_joint_scenario_v1', save_id='third.sav', day=545, game_build_id='27136843',
                      executable_sha256=baseline['source']['executable_sha256'], source_session_id='101:first', source_state_version=4,
                      recovery_candidate_demands={}, layouts={key: {'retained_all7': None} for key in assignments},
                      paired_differences=[dict(first='greedy', second='original', second_minus_first_final_metrics=bounds)])
    plan = dict(outcome_policy=policy, monte_carlo_comparison=prediction,
                **{key: dict(feasible=True, assignment=items) for key, items in assignments.items()})
    trials = []
    for repeat in range(2):
        trial = {}
        for index, name in enumerate(assignments):
            night = {key: value for key, value in fixture().items() if key in ('before', 'sample', 'replay', 'after')}
            night['before'] = deepcopy(baseline)
            pid = 120 + repeat*2 + index
            session = f'{pid}:trial'
            for key in ('before', 'after'):
                night[key]['source'].update(process_id=pid, session_id=session)
            if index:
                night['before']['cats'][4]['room_id'] = 'B'
                for room in night['before']['rooms']:
                    room['resident_count'] = 3 if room['id'] == 'B' else 2
            night['sample']['process_id'] = pid
            replay = night['replay']
            replay.update(source_session_id=session, outcome_policy=policy, observed_sample_metrics={
                'retained_ids': replay['sample_birth_selection']['retained_ids'], 'recovery_candidate_slots': {},
                'metrics': {metric: {'lower': index, 'upper': index} for metric in readback.LAYOUT_METRICS}})
            trial[name] = night
        trials.append(trial)
    return baseline, plan, 'greedy', trials


class BirthReadbackTests(unittest.TestCase):
    def test_birth_room_and_later_daily_move_are_verified_separately(self):
        data = fixture()
        early = deepcopy(data['after'])
        cat = early['cats'][0]
        target = 'B' if cat['room_id'] == 'A' else 'A'
        for key in ('after', 'disk', 'reloaded'):
            data[key]['cats'][0]['room_id'] = target
        data['after']['state_version'] = 7
        self.assertFalse(readback.compare(**data)['passed'])
        action = dict(id='move:1', kind='MoveCat', subject_id=cat['id'],
                      source_room=cat['room_id'], target_room=target)
        request = dict(request_id='daily-moves-546', save_id=early['save_id'], day=546,
                       state_version=5, execute=True, session_id=early['source']['session_id'], actions=[action])
        step = dict(action_id=action['id'], success=True, verified=True)
        result = dict(request_id=request['request_id'], actions=[action], success=True, game_writes=True,
                      published_state_version=6, preview_only=False, execution=dict(success=True, results=[step]),
                      transition_readback=dict(success=True), persistence=dict(status='native_guarded_request_returned'))
        run = dict(day=546, status='verified', gameplay_postconditions_verified=True, request=request, result=result)
        data.update(pre_management=early, moves=dict(save_id=early['save_id'], runs=[run],
                    executable_sha256=early['source']['executable_sha256']))
        self.assertTrue(readback.compare(**data)['passed'])
        for obj, key, value in [(request, 'session_id', 'wrong'), (run, 'status', 'claimed'),
                                (action, 'target_room', 'other'), (step, 'verified', False),
                                (request, 'state_version', 3), (result, 'published_state_version', 8)]:
            old = obj[key]
            obj[key] = value
            with self.assertRaises(ValueError):
                readback.compare(**data)
            obj[key] = old
        data['after']['cats'][0]['base_stats'][0] -= 1
        self.assertFalse(readback.compare(**data)['passed'])

    def test_pair_reverses_model_orientation_and_preserves_inconclusive_metrics(self):
        result = readback.compare_paired_layouts(*paired_fixture())
        self.assertEqual(len(result['pairs']), 2)
        skills = result['alternative_minus_original']['retained_target_skill_candidates']
        self.assertEqual(skills['predicted_mean_difference'], {'lower': .25, 'upper': 1.})
        self.assertEqual(skills['predicted_difference_with_sampling_margin'], {'lower': .15, 'upper': 1.10})
        self.assertEqual(skills['observed_mean_difference'], {'lower': 1, 'upper': 1})
        self.assertEqual(skills['direction'], 'agrees')
        self.assertEqual(result['alternative_minus_original']['newborn_recovery_candidates']['direction'], 'inconclusive')

    def test_pair_rejects_duplicate_sessions_and_changed_effects(self):
        baseline, plan, name, trials = paired_fixture()
        with self.assertRaisesRegex(ValueError, 'at least two pairs'):
            readback.compare_paired_layouts(baseline, plan, name, trials[:1])
        report = readback.compare_paired_layouts(baseline, plan, name, trials[:1], single_pair=True)
        self.assertTrue(report['single_pair'])
        self.assertEqual(report['observed_pair_count'], 1)
        for subset, flag in [(trials, True), ([], True), (trials[:1], 'true')]:
            with self.assertRaisesRegex(ValueError, 'single_pair'):
                readback.compare_paired_layouts(baseline, plan, name, subset, single_pair=flag)
        with self.assertRaisesRegex(ValueError, 'separate observed game session'):
            readback.compare_paired_layouts(baseline, plan, name, trials[:1]*2)
        trials[0][name]['before']['rooms'][0]['native_birth_rules']['allow_gay_kittens'] = True
        with self.assertRaisesRegex(ValueError, 'changed room or furniture effects'):
            readback.compare_paired_layouts(baseline, plan, name, trials)
        trials[0][name]['before']['rooms'][0]['native_birth_rules'].pop('allow_gay_kittens')
        trials[0][name]['before']['cats'][4]['room_id'] = 'A'
        with self.assertRaisesRegex(ValueError, 'expected pre-night state'):
            readback.compare_paired_layouts(baseline, plan, name, trials)

    def test_pair_rejects_replay_metrics_without_a_verified_retained_set(self):
        baseline, plan, name, trials = paired_fixture()
        trials[0][name]['replay']['observed_sample_metrics']['retained_ids'] = []
        with self.assertRaisesRegex(ValueError, 'matching outcome metrics'):
            readback.compare_paired_layouts(baseline, plan, name, trials)

    def test_pair_rejects_births_captured_before_the_alternative_layout(self):
        baseline, plan, name, trials = paired_fixture()
        plan[name]['assignment'].append({'cat_id': '2', 'room_id': 'B'})
        for trial in trials:
            before = trial[name]['before']
            before['cats'][1]['room_id'] = 'B'
            for room in before['rooms']:
                room['resident_count'] = 4 if room['id'] == 'B' else 1
        with self.assertRaisesRegex(ValueError, 'Candidate 10 parent 2 .* pre-night resident of room A'):
            readback.compare_paired_layouts(baseline, plan, name, trials)

    def test_new_build_checks_both_native_sort_orders(self):
        inputs = fixture()
        digest = '2817c169ed2ff2e35a87a2ad010d45b0a163fe1bedf3a6b0bb9f4eadb6fef2c5'
        for key in ('before', 'after', 'reloaded'):
            inputs[key]['game_build_id'] = '27215874'
            inputs[key]['source']['executable_sha256'] = digest
        for key in ('sample', 'replay'):
            inputs[key].update(game_build_id='27215874', executable_sha256=digest)
        sample = inputs['sample']
        sample['coi_post_shuffle_ids'] = ['16', '15', '14', '13']
        sample['coi_native_sorted_ids'] = ['16', '14', '15', '13']
        for cat, value in zip(sample['candidates'][3:], (.3, .1, .2, .1)):
            cat['native_genetic_output']['native_inbreeding_coefficient'] = value
        for key in ('after', 'reloaded', 'disk'):
            for cat in inputs[key]['cats']:
                if cat['id'] == '13':
                    cat['id'] = '16'
        inputs['replay']['sample_birth_selection']['retained_ids'] = ['10', '11', '12', '16', '14', '15']
        self.assertTrue(readback.compare(**inputs, require_exemption='mixed')['passed'])
        sample['coi_native_sorted_ids'][:2] = ['14', '16']
        self.assertFalse(readback.compare(**inputs)['native_order_matches'])
        sample['coi_post_shuffle_ids'][0] = '12'
        with self.assertRaisesRegex(ValueError, 'after the three stats winners'):
            readback.compare(**inputs)

    def test_mixed_exemption_covers_both_sides_below_top_five(self):
        result = readback.compare(**fixture(), require_exemption='mixed')
        self.assertTrue(result['passed'])
        self.assertEqual(result['pre_night_parent_assignments_checked'], 14)
        self.assertEqual(result['exemption_coverage']['exempt_below_top_five'], 1)
        self.assertEqual(result['exemption_coverage']['limited_below_top_five'], 1)
        self.assertTrue(result['persistence']['disk_readback_passed'])
        self.assertTrue(result['persistence']['reload_readback_passed'])

    def test_pre_night_parent_must_be_a_living_resident_of_the_birth_room(self):
        for changed_fields in ({'room_id': 'B'}, {'stray': True}, {'alive': False}, {'id': 'missing'}):
            with self.subTest(changed_fields=changed_fields):
                inputs = fixture()
                inputs['before']['cats'][0].update(changed_fields)
                with self.assertRaisesRegex(ValueError, 'Candidate 10 parent 1 .* pre-night resident of room A'):
                    readback.compare(**inputs)
        inputs = fixture()
        inputs['sample']['candidates'][0]['parents']['parent_b'] = '1'
        with self.assertRaisesRegex(ValueError, 'Candidate 10 has the same parent twice'):
            readback.compare(**inputs)

    def test_required_exemption_must_match_the_observed_coverage(self):
        inputs = fixture()
        result = readback.compare(**inputs, require_exemption='exempt')
        self.assertTrue(result['selection_readback_passed'])
        self.assertFalse(result['passed'])
        for room in inputs['before']['rooms']:
            room['native_birth_rules']['remove_kitten_limit'] = True
        for room in inputs['sample']['rooms']:
            room['exemption'] = 'exempt'
        seventh = dict(inputs['after']['cats'][0], id='16')
        inputs['after']['cats'].append(seventh)
        inputs['reloaded']['cats'].append(deepcopy(seventh))
        inputs['disk']['cats'].append(dict(deepcopy(seventh), dead_flag=False))
        inputs['replay']['sample_birth_selection']['retained_ids'].append('16')
        self.assertTrue(readback.compare(**inputs, require_exemption='exempt')['passed'])
        self.assertFalse(readback.compare(**inputs, require_exemption='mixed')['passed'])
        rules = dict(remove_kitten_limit=False)
        inputs['before']['rooms'].append(dict(id='unused', native_birth_rules=rules))
        self.assertFalse(readback.compare(**inputs, require_exemption='exempt')['passed'])
        for key in ('breed_suppression', 'prevent_kittens'):
            with self.subTest(key=key):
                rules[key] = True
                result = readback.compare(**inputs, require_exemption='exempt')
                self.assertTrue(result['passed'])
                self.assertEqual(result['exemption_coverage']['suppressed_rooms'], ['unused'])
                rules[key] = False
                self.assertFalse(readback.compare(**inputs, require_exemption='exempt')['passed'])

    def test_suppressed_room_cannot_produce_candidates(self):
        for key in ('breed_suppression', 'prevent_kittens'):
            inputs = fixture()
            inputs['before']['rooms'][0]['native_birth_rules'][key] = True
            with self.assertRaisesRegex(ValueError, 'suppressed pre-night room'):
                readback.compare(**inputs)

    def test_post_sort_change_can_persist_without_proving_genetic_output(self):
        inputs = fixture()
        inputs['sample']['rooms'][0]['effects'] = [
            {'id': 'Mutation', 'value': 40.0}, {'id': 'Evolution', 'value': 1.0}]
        for layer in ('after', 'disk', 'reloaded'):
            inputs[layer]['cats'][0]['physical_parts'][0]['part_id'] = 427
        result = readback.compare(**inputs)
        self.assertFalse(result['passed'])
        self.assertTrue(result['selection_readback_passed'])
        self.assertIn('physical_parts', result['post_sort_changes']['10'])
        self.assertEqual(result['post_sort_physical_context']['10'],
                         {'room_id': 'A', 'changed_slots': ['fur'], 'sort_time_evolution_entries': [1.0]})
        self.assertTrue(result['persistence']['disk_readback_passed'])

    def test_missing_genetic_output_cannot_pass_memory_only_readback(self):
        inputs = fixture()
        for key in ('disk', 'disk_sha256', 'reloaded'):
            del inputs[key]
        del inputs['sample']['candidates'][0]['native_genetic_output']
        result = readback.compare(**inputs)
        self.assertTrue(result['selection_readback_passed'])
        self.assertFalse(result['passed'])
        self.assertEqual(result['missing_genetic_output_ids'], ['10'])

    def test_disk_and_reload_are_independent(self):
        inputs = fixture()
        inputs['disk']['cats'][0]['active_skill_slots'] = ['Wrong']
        result = readback.compare(**inputs)
        self.assertFalse(result['persistence']['disk_readback_passed'])
        self.assertTrue(result['persistence']['reload_readback_passed'])
        inputs['disk_sha256'] = 'different-copy'
        with self.assertRaisesRegex(ValueError, 'SHA256'):
            readback.compare(**inputs)

    def test_missing_birth_does_not_hide_behind_matching_retained_subset(self):
        inputs = fixture()
        extra = dict(deepcopy(inputs['after']['cats'][0]), id='20', lifecycle={'birth_day': 545})
        inputs['after']['cats'].append(extra)
        result = readback.compare(**inputs)
        self.assertFalse(result['selection_readback_passed'])
        self.assertEqual(result['births_missing_from_sample'], ['20'])
        extra['stray'] = True
        self.assertTrue(readback.compare(**inputs)['passed'])

    def test_exact_sort_build_and_process_reuse(self):
        inputs = fixture()
        sample = inputs['sample']
        self.assertFalse(readback.compare(**inputs)['sample_session_verified'])
        sample['session_id'] = '101:later'
        with self.assertRaisesRegex(ValueError, 'same game session'):
            readback.compare(**inputs)
        sample['session_id'] = '101:first'
        self.assertTrue(readback.compare(**inputs)['sample_session_verified'])
        for changes in (dict(game_build_id='unknown'), dict(executable_sha256='wrong')):
            with self.assertRaisesRegex(ValueError, 'exact executable identity'):
                readback.native_sort_order(dict(sample, **changes), {})

    def test_same_ids_cannot_hide_wrong_selection_order_or_session(self):
        inputs = fixture()
        inputs['replay']['sample_birth_selection']['retained_ids'].reverse()
        self.assertFalse(readback.compare(**inputs)['selection_readback_passed'])
        inputs['sample']['process_id'] = 99
        with self.assertRaisesRegex(ValueError, 'same game session'):
            readback.compare(**inputs)

    def test_replay_settings_anchor_to_observed_enhancement_set(self):
        inputs = fixture()
        inputs['sample']['birth_enhancements'] = dict(prefer_target_skills=True, target_active_ids=['Target'])
        with self.assertRaisesRegex(ValueError, 'enhancement configuration'):
            readback.compare(**inputs)


if __name__ == '__main__':
    unittest.main()
