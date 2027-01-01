"""Compare native birth candidates, replay, next-day residents and optional disk/reload evidence."""
import argparse
from collections import Counter
import hashlib
import json
import math
from pathlib import Path
from statistics import mean

EXEMPTION_CONTROLS = ('limited', 'mixed', 'exempt')
BUILD_IDENTITIES = {
    '27136843': '64579ad5c1c8759867edeff7bbfc7b482245db71260917c05c938e88fe3cc8b0',
    '27215874': '2817c169ed2ff2e35a87a2ad010d45b0a163fe1bedf3a6b0bb9f4eadb6fef2c5',
    '27561992': '75fd129bd50cb7fc056530032f8846166795baed48b3a0a745fc3e1ddb230428',
    '27388741': 'f6cb94028a1c77fc29d48a0c6a1f5e1fd05dd810638913399e52b387c4f115b9',
}
LAYOUT_METRICS = ('newborn_recovery_candidates', 'distinct_retained_profile_candidates',
                  'retained_target_skill_candidates', 'negative_native_coi_risk',
                  'retained_policy_offspring')


def enhancement_state(document):
    config = document.get('birth_enhancements', {})
    return {
        'prefer_higher_stats': config.get('prefer_higher_stats', False),
        'prefer_target_skills': config.get('prefer_target_skills', False),
        'target_active_ids': sorted(config.get('target_active_ids', [])),
        'target_passive_ids': sorted(config.get('target_passive_ids', [])),
        'protect_parental_target_mutations': config.get('protect_parental_target_mutations', False),
        'target_mutation_ids': {slot: sorted(ids) for slot, ids in config.get('target_mutation_ids', {}).items()},
    }


def index_rows(rows, key, label):
    index = {row[key]: row for row in rows}
    if len(index) != len(rows) or '' in index or None in index:
        raise ValueError(f'Duplicate or missing identity in {label}')
    return index


def genetic_fields(cat):
    parts = index_rows(cat['physical_parts'], 'slot', 'physical parts')
    return {
        **{key: cat[key] for key in ('base_stats', 'sex_code', 'sex_presentation_code',
                                     'active_skill_slots', 'passive_slots', 'disorder_slots')},
        'physical_parts': {slot: part['part_id'] for slot, part in parts.items()},
    }


def parent_ids(row):
    parents = row['parents']
    return [parents['parent_a'], parents['parent_b']]


def differences(wanted, actual):
    return {key: {'expected': value, 'observed': actual[key]}
            for key, value in wanted.items() if value != actual[key]}


def retained_fields(row, disk=False):
    alive = row['dead_flag'] is False if disk else row['alive'] is True and row['stray'] is False
    return {**genetic_fields(row), 'parents': parent_ids(row), 'room_id': row['room_id'],
            'alive': alive}


def compare_persistence(after, current, retained, pruned, disk, disk_sha256, reloaded):
    source = disk.get('source', {})
    if (disk.get('snapshot_kind') != 'saved_house_partial' or source.get('kind') != 'closed_save_file'
            or source.get('sqlite_read_only') is not True or source.get('live_memory') is not False
            or disk['day'] != after['day']):
        raise ValueError('Disk readback must be a read-only save export from the same next day')
    if (not disk_sha256 or disk_sha256 != source.get('sha256')):
        raise ValueError('The saved copy does not match the exported source SHA256')
    stored = index_rows(disk['cats'], 'id', 'saved cats')
    reload_rows = None
    if reloaded is not None:
        if (reloaded.get('snapshot_kind') != 'live_house' or reloaded.get('complete') is not True
                or reloaded['save_id'] != after['save_id'] or reloaded['day'] != after['day']
                or reloaded['game_build_id'] != after['game_build_id']
                or reloaded['source']['executable_sha256'] != after['source']['executable_sha256']
                or not reloaded['source'].get('session_id')
                or reloaded['source']['session_id'] == after['source']['session_id']):
            raise ValueError('Reload must be a new live session for the same save, day and executable')
        reload_rows = index_rows(reloaded['cats'], 'id', 'reloaded cats')

    def compare_layer(rows, saved):
        changes = {}
        for cat_id in sorted(retained):
            if cat_id not in rows:
                changes[cat_id] = {'missing': True}
                continue
            fields = differences(retained_fields(current[cat_id]), retained_fields(rows[cat_id], disk=saved))
            if fields:
                changes[cat_id] = fields
        return changes

    disk_changes = compare_layer(stored, True)
    reload_changes = compare_layer(reload_rows, False) if reload_rows is not None else None
    unexpected_disk = sorted(pruned & stored.keys())
    unexpected_reload = (sorted(i for i in pruned & reload_rows.keys() if reload_rows[i]['alive'] and not reload_rows[i]['stray'])
                         if reload_rows is not None else None)
    return {'save_sha256': disk_sha256, 'retained_count': len(retained),
            'disk_retained_changes': disk_changes, 'pruned_found_in_disk_roster': unexpected_disk,
            'disk_readback_passed': bool(retained) and not disk_changes and not unexpected_disk,
            'reload_retained_changes': reload_changes,
            'pruned_found_as_reloaded_residents': unexpected_reload,
            'reload_readback_passed': (None if reload_changes is None else
                                       bool(retained) and not reload_changes and not unexpected_reload)}


def compare_scenario(before, sample, comparison, retained):
    expected = {
        'save_id': before['save_id'], 'day': before['day'], 'game_build_id': before['game_build_id'],
        'executable_sha256': before['source']['executable_sha256'],
        'source_session_id': before['source']['session_id'], 'source_state_version': before['state_version'],
    }
    if comparison.get('model') != 'beta_joint_scenario_v1' or any(comparison.get(k) != v for k, v in expected.items()):
        raise ValueError('MC comparison does not match the pre-night observation')
    if sample['process_id'] != before['source']['process_id']:
        raise ValueError('Native candidate sample must come from the pre-night process')
    scenario = dict(comparison)
    if 'birth_enhancements' not in scenario:
        scenario['birth_enhancements'] = {'prefer_higher_stats': comparison.get('prefer_higher_stats', False)}
    if enhancement_state(scenario) != enhancement_state(sample):
        raise ValueError('MC comparison and native candidate sample use different inheritance enhancements')
    original = comparison['layouts']['original']
    rooms = {room['id']: room['native_birth_rules']['remove_kitten_limit'] for room in before['rooms']}
    if set(original['rooms']) != rooms.keys():
        raise ValueError('MC comparison has different rooms')
    at_sort = {room['id']: room['exemption'] for room in sample['rooms']}
    if any(room not in rooms or at_sort[room] != ('exempt' if rooms[room] else 'limited') for room in at_sort):
        raise ValueError('Room exemption changed between pre-night observation and native sort')
    observed = {room: Counter() for room in rooms}
    pairs = Counter()
    for candidate in sample['candidates']:
        room = candidate['room_id']
        parents = candidate.get('parents')
        if room not in at_sort or not parents or not parents.get('parent_a') or not parents.get('parent_b'):
            raise ValueError('Night count comparison requires a known room and both native parents per candidate')
        pairs[(room, *sorted((parents['parent_a'], parents['parent_b'])))] += 1
        observed[room]['potential_births'] += 1
        observed[room]['retained_offspring'] += candidate['id'] in retained
    for (room, _, _), count in pairs.items():
        if count not in (1, 2):
            raise ValueError('Unexpected native litter size')
        observed[room]['birth_events'] += 1
        observed[room]['twin_events'] += count == 2

    def compare_counts(actual, prediction):
        result = {}
        for field in ('potential_births', 'retained_offspring', 'birth_events', 'twin_events'):
            model = prediction[field]
            mean = model['mean']
            spread = model['single_night_standard_deviation']
            if not math.isfinite(mean) or not math.isfinite(spread) or spread < 0:
                raise ValueError('Invalid MC count moments')
            distance = actual[field] - mean
            result[field] = {'observed': actual[field], 'model': model, 'observed_minus_mean': distance,
                             'difference_in_night_sd': distance / spread if spread else None}
        return result

    return {'layout': 'original', 'samples': comparison['samples'], 'seed': comparison['seed'],
            'house': compare_counts(sum(observed.values(), Counter()), original),
            'rooms': {room: compare_counts(counts, original['rooms'][room]) for room, counts in observed.items()},
            'scope': 'One observed night, with deviations scaled by simulated single-night spread. No layout ranking or calibration acceptance.'}


def native_sort_order(sample, candidates):
    digest = BUILD_IDENTITIES.get(sample['game_build_id'])
    if not digest or sample['executable_sha256'] != digest:
        raise ValueError('Birth readback requires the exact executable identity')
    if sample['game_build_id'] == '27561992':
        threshold, maximum, minimum = {'House1': (20,4,2), 'House2': (30,6,3),
                                       'House3': (50,10,5)}[sample['house_type']]
        n = sample['native_residents']
        if type(n) is not int or not 0 <= n <= 100000:
            raise ValueError('Invalid native resident count')
        excess = n + len(candidates) - threshold
        quota = len(candidates) if excess <= 0 else min(len(candidates), max(
            threshold - n, minimum, maximum - excess // 10))
        order = sample['post_shuffle_ids']
        return order, {'native_population_limit': sample['native_kept_prefix'] == quota and
                       sample['uncapped'] == (excess <= 0 or not candidates) and len(order) == len(candidates)
                       and set(order) == set(candidates)}
    def native_sum(cat):
        total = sum(cat['base_stats']) & 0xffffffff
        return total if total < 0x80000000 else total - 0x100000000

    stats_ranked = sorted(sample['post_shuffle_ids'], key=lambda i: -native_sum(candidates[i]))
    checks = {'stable_native_i32_sort': stats_ranked == sample['native_sorted_ids']}
    if sample['game_build_id'] == '27136843':
        return stats_ranked, checks
    coi_shuffle = sample['coi_post_shuffle_ids']
    if len(coi_shuffle) != len(stats_ranked[3:]) or set(coi_shuffle) != set(stats_ranked[3:]):
        raise ValueError('COI shuffle must cover the candidates after the three stats winners')

    def coefficient(cat_id):
        value = candidates[cat_id]['native_genetic_output']['native_inbreeding_coefficient']
        if not isinstance(value, (int, float)) or isinstance(value, bool) or not 0 <= value <= 1:
            raise ValueError('Invalid native inbreeding coefficient')
        return value

    coi_ranked = sorted(coi_shuffle, key=coefficient)
    checks['stable_native_coi_sort'] = coi_ranked == sample['coi_native_sorted_ids']
    return stats_ranked[:3] + coi_ranked, checks


def verified_destinations(early, after, journal):
    """Bind a completed move sequence to two same-session next-day observations."""
    runs = [r for r in journal['runs'] if r['day'] == after['day']]
    if (len(runs) != 1 or journal['save_id'] != after['save_id']
            or journal['executable_sha256'] != after['source']['executable_sha256']):
        raise ValueError('Missing unique same-build daily move record')
    run = runs[0]
    req, result = run['request'], run['result']
    actions, execution = req['actions'], result['execution']
    if (run['status'] != 'verified' or run['gameplay_postconditions_verified'] is not True
            or req['save_id'] != after['save_id'] or req['day'] != after['day']
            or req['session_id'] != after['source']['session_id']
            or req['request_id'] != result['request_id'] or not actions or result['actions'] != actions
            or not early['state_version'] <= req['state_version'] < result['published_state_version'] <= after['state_version']
            or req['execute'] is not True or result['preview_only'] is not False
            or result['game_writes'] is not True or result['success'] is not True
            or result['transition_readback']['success'] is not True
            or result['persistence']['status'] != 'native_guarded_request_returned'
            or execution['success'] is not True or len(execution['results']) != len(actions)):
        raise ValueError('Unverified or stale daily room movement')
    initial = index_rows(early['cats'], 'id', 'pre-management cats')
    final = index_rows(after['cats'], 'id', 'post-management cats')
    destinations = {}
    for action, step in zip(actions, execution['results']):
        cat = action['subject_id']
        if (action['kind'] != 'MoveCat' or cat in destinations or step['action_id'] != action['id']
                or step['success'] is not True or step['verified'] is not True
                or cat not in initial or cat not in final
                or any(row[cat]['alive'] is not True or row[cat]['stray'] is not False for row in (initial, final))
                or initial[cat]['room_id'] != action['source_room']
                or final[cat]['room_id'] != action['target_room']):
            raise ValueError('Daily move does not match both live observations')
        destinations[cat] = action['target_room']
    return destinations


def compare(before, sample, replay, after, disk=None, disk_sha256=None, reloaded=None,
            require_exemption=None, pre_management=None, moves=None):
    if (pre_management is None) != (moves is None):
        raise ValueError('Supply both pre-management observation and daily moves')
    destinations = {}
    if pre_management is not None:
        early = compare(before, sample, replay, pre_management, require_exemption=require_exemption)
        if not early['passed']:
            raise ValueError('Pre-management birth readback failed')
        destinations = verified_destinations(pre_management, after, moves)
    for snapshot in (before, after):
        if snapshot.get('complete') is not True or snapshot.get('snapshot_kind') != 'live_house':
            raise ValueError('Readback requires complete live observations')
    if before['save_id'] != after['save_id'] or before['save_id'] != sample['save_id']:
        raise ValueError('Save identity differs')
    if after['day'] != before['day'] + 1 or sample['day'] != before['day']:
        raise ValueError('Observations must bracket exactly one night')
    if sample.get('complete_candidate_sample') is not True:
        raise ValueError('Incomplete candidate sample')
    source = before['source']
    if (not source.get('session_id') or source['session_id'] != after['source'].get('session_id')
            or ('session_id' in sample and sample['session_id'] != source['session_id'])
            or sample['process_id'] != source.get('process_id') or sample['process_id'] != after['source'].get('process_id')):
        raise ValueError('Before, sort and next-day observation must be from the same game session')
    if any(enhancement_state(s) != enhancement_state(sample) for s in (before, after)):
        raise ValueError('Runtime enhancement configuration changed across the observed night')
    for snapshot in (before, after):
        if snapshot['game_build_id'] != sample['game_build_id'] or snapshot['source']['executable_sha256'] != sample['executable_sha256']:
            raise ValueError('Build/executable identity differs')
    if replay['save_id'] != before['save_id'] or replay['day'] != before['day'] or replay['executable_sha256'] != sample['executable_sha256']:
        raise ValueError('Replay does not belong to this night')
    if (replay['game_build_id'] != before['game_build_id'] or replay['source_session_id'] != source['session_id']
            or str(replay['state_version']) != str(before['state_version'])):
        raise ValueError('Replay does not match the exact pre-night observation')
    candidates = index_rows(sample['candidates'], 'id', 'native candidates')
    if set(candidates) != set(sample['post_shuffle_ids']) or len(candidates) != len(sample['post_shuffle_ids']):
        raise ValueError('Duplicate/incomplete candidate identities')
    pre_night_cats = index_rows(before['cats'], 'id', 'pre-night cats')
    old = pre_night_cats.keys()
    if old & candidates.keys():
        raise ValueError('Candidate already present before night')
    for candidate in candidates.values():
        parents = parent_ids(candidate)
        if parents[0] == parents[1]:
            raise ValueError(f'Candidate {candidate["id"]} has the same parent twice')
        for parent_id in parents:
            parent = pre_night_cats.get(parent_id)
            if (parent is None or parent['alive'] is not True or parent['stray'] is not False
                    or parent['room_id'] != candidate['room_id']):
                raise ValueError(f'Candidate {candidate["id"]} parent {parent_id} was not a pre-night '
                                 f'resident of room {candidate["room_id"]}')
    current = index_rows(after['cats'], 'id', 'next-day cats')
    other_new = current.keys() - old - candidates.keys()
    # A new stray or an older adopted cat is not evidence of a missed birth.
    unobserved_births = sorted(i for i in other_new
                               if current[i]['alive'] and not current[i]['stray']
                               and (current[i].get('lifecycle') or {}).get('birth_day') == before['day']
                               and current[i].get('parents')
                               and all(p in old for p in parent_ids(current[i])))
    actual = {i for i in candidates if i in current and current[i]['alive'] and not current[i]['stray']}
    selection = replay['sample_birth_selection']
    if selection['known'] is not True or selection['candidate_count'] != len(candidates):
        raise ValueError('Replay did not resolve the complete sample')
    predicted = set(selection['retained_ids'])
    if len(predicted) != len(selection['retained_ids']) or not predicted <= set(candidates):
        raise ValueError('Invalid replay retained IDs')
    ranked, native_order_checks = native_sort_order(sample, candidates)
    native_order_matches = all(native_order_checks.values())
    observed_rooms = index_rows(before['rooms'], 'id', 'pre-night rooms')
    sort_rooms = index_rows(sample['rooms'], 'id', 'sort rooms')
    # Only explicit native suppression excludes a room. Idle rooms and old
    # snapshots without suppression data still require a bottlecap.
    suppressed = {room for room, row in observed_rooms.items()
                  if any(row['native_birth_rules'].get(key) is True
                         for key in ('breed_suppression', 'prevent_kittens'))}
    if any(c['room_id'] in suppressed for c in candidates.values()):
        raise ValueError('Birth candidate in a suppressed pre-night room')
    eligible = observed_rooms.keys() - suppressed
    unmatched_rooms = {c['room_id'] for c in candidates.values()} - sort_rooms.keys()
    if unmatched_rooms or any(room not in observed_rooms or
            metadata['exemption'] != ('exempt' if observed_rooms[room]['native_birth_rules']['remove_kitten_limit'] else 'limited')
            for room, metadata in sort_rooms.items()):
        raise ValueError('Sort-time room exemptions disagree with the pre-night observation')
    exemption_by_rank = [sort_rooms[candidates[i]['room_id']]['exemption'] for i in ranked]
    quota = sample['native_kept_prefix'] if sample['game_build_id'] == '27561992' else 5
    if sample['game_build_id'] == '27561992' and before['house_type'] != sample['house_type']:
        raise ValueError('House type changed during observation')
    independently_retained = [i for rank, i in enumerate(ranked)
                              if rank < quota or exemption_by_rank[rank] == 'exempt']
    replay_order_matches = independently_retained == selection['retained_ids']
    changes = {}
    post_sort_physical_context = {}
    genetic_missing = []
    for cat_id in sorted(actual):
        candidate = candidates[cat_id]
        output = candidate.get('native_genetic_output')
        wanted = {'room_id': destinations.get(cat_id, candidate['room_id']), 'base_stats': candidate['base_stats']}
        if output is None:
            genetic_missing.append(cat_id)
        else:
            wanted.update(genetic_fields(output))
            wanted['parents'] = parent_ids(candidate)
        fields = differences(wanted, retained_fields(current[cat_id]) if output is not None else current[cat_id])
        if fields:
            changes[cat_id] = fields
        if 'physical_parts' in fields:
            room = sort_rooms[candidate['room_id']]
            part_ids = fields['physical_parts']
            old_parts, new_parts = part_ids['expected'], part_ids['observed']
            post_sort_physical_context[cat_id] = {
                'room_id': candidate['room_id'],
                'changed_slots': sorted(slot for slot in old_parts.keys() | new_parts.keys()
                                        if old_parts.get(slot) != new_parts.get(slot)),
                'sort_time_evolution_entries': (None if 'effects' not in room else
                                              [effect['value'] for effect in room['effects']
                                               if effect['id'] == 'Evolution']),
            }
    tail = Counter(exemption_by_rank[quota:])
    exempt_rooms = sorted(room for room, row in observed_rooms.items()
                          if row['native_birth_rules']['remove_kitten_limit'])
    control_covered = {
        'limited': eligible.isdisjoint(exempt_rooms) and tail['limited'] > 0,
        'mixed': tail['exempt'] > 0 and tail['limited'] > 0,
        'exempt': eligible.issubset(exempt_rooms) and tail['exempt'] > 0,
    }
    control_passed = require_exemption is None or control_covered[require_exemption]
    selection_passed = native_order_matches and replay_order_matches and actual == predicted and not unobserved_births
    genes_passed = bool(actual) and not genetic_missing and not changes
    result = dict(schema_version=1, save_id=before['save_id'], before_day=before['day'], after_day=after['day'],
                candidate_count=len(candidates), pre_night_parent_assignments_checked=len(candidates) * 2,
                actual_retained_ids=sorted(actual), predicted_retained_ids=sorted(predicted),
                native_order_matches=native_order_matches, replay_selection_matches=replay_order_matches,
                selection_readback_passed=selection_passed, retained_fields_readback_passed=genes_passed,
                exemption_coverage={'candidate_rooms': sorted(sort_rooms), 'modes': sorted(set(exemption_by_rank)),
                                    'pre_night_exempt_rooms': exempt_rooms,
                                    'suppressed_rooms': sorted(suppressed),
                                    'eligible_rooms': sorted(eligible),
                                    'guaranteed_places': quota, 'exempt_beyond_quota': tail['exempt'],
                                    'limited_beyond_quota': tail['limited'],
                                    'exempt_below_top_five': Counter(exemption_by_rank[5:])['exempt'],
                                    'limited_below_top_five': Counter(exemption_by_rank[5:])['limited'],
                                    'required_control': require_exemption,
                                    'required_control_passed': control_passed},
                retained_genetic_candidates_checked=len(actual)-len(genetic_missing),
                missing_genetic_output_ids=genetic_missing, missing_predicted_ids=sorted(predicted - actual),
                unexpected_candidate_ids=sorted(actual - predicted), post_sort_changes=changes,
                post_sort_physical_context=post_sort_physical_context,
                other_new_ids=sorted(other_new), births_missing_from_sample=unobserved_births,
                session_id=source['session_id'], sample_session_verified='session_id' in sample,
                dead_resident_ids=sorted(i for i in current if not current[i]['alive']),
                passed=selection_passed and genes_passed and control_passed,
                scope='Candidate selection and retained fields for the observed night')
    if pre_management is not None:
        if sorted(actual) != early['actual_retained_ids']:
            raise ValueError('Retained population changed during management')
        result['verified_retained_moves'] = {k: destinations[k] for k in sorted(actual & destinations.keys())}
    if disk is not None:
        result['persistence'] = compare_persistence(after, current, actual, candidates.keys() - actual, disk, disk_sha256, reloaded)
        persistence = result['persistence']
        result['passed'] = (result['passed'] and persistence['disk_readback_passed']
                            and persistence['reload_readback_passed'] is not False)
    if 'monte_carlo_comparison' in replay:
        result['scenario_counts'] = compare_scenario(before, sample, replay['monte_carlo_comparison'], actual)
    return result


def compare_paired_layouts(baseline, plan, alternative, trials, *, single_pair=False):
    """Compare predictions from one baseline with repeated controlled native night pairs."""
    prediction = plan['monte_carlo_comparison']
    source = baseline['source']
    identity = {'save_id': baseline['save_id'], 'day': baseline['day'],
                'game_build_id': baseline['game_build_id'], 'executable_sha256': source['executable_sha256']}
    if (baseline['snapshot_kind'] != 'live_house' or baseline['complete'] is not True
            or prediction['model'] != 'beta_joint_scenario_v1'
            or any(prediction[key] != value for key, value in identity.items())
            or prediction['source_session_id'] != source['session_id']
            or prediction['source_state_version'] != baseline['state_version']
            or enhancement_state(prediction) != enhancement_state(baseline)):
        raise ValueError('Baseline and prediction must identify the same complete live observation')
    if type(single_pair) is not bool or (single_pair and len(trials) != 1):
        raise ValueError('single_pair must be boolean and requires exactly one pair when enabled')
    if alternative == 'original' or (not single_pair and len(trials) < 2):
        raise ValueError('Provide a distinct layout and at least two pairs of nights')
    names = ('original', alternative)
    matched = [row for row in prediction['paired_differences'] if {row['first'], row['second']} == set(names)]
    if len(matched) != 1:
        raise ValueError('The prediction must contain exactly one comparison for the requested layouts')
    pair = matched[0]
    bounds = pair['second_minus_first_final_metrics']
    policy = plan['outcome_policy']
    baseline_rooms = index_rows(baseline['rooms'], 'id', 'baseline rooms')

    def assignments(snapshot):
        return {cat_id: row['room_id'] for cat_id, row in index_rows(snapshot['cats'], 'id', 'cats').items()
                if not row['stray']}

    original = assignments(baseline)
    layouts = {}
    for name in names:
        if plan[name]['feasible'] is not True or name not in prediction['layouts']:
            raise ValueError(f'Layout {name} needs a feasible prediction')
        moves = index_rows(plan[name]['assignment'], 'cat_id', f'{name} entries')
        if moves.keys() - original.keys() or any(row['room_id'] not in baseline_rooms for row in moves.values()):
            raise ValueError(f'Layout {name} contains an unknown resident or room')
        layouts[name] = original | {cat_id: row['room_id'] for cat_id, row in moves.items()}
    if layouts['original'] != original or layouts[alternative] == original:
        raise ValueError('Original and alternative must have distinct and valid resident assignments')

    def cat_inputs(snapshot):
        keys = ('alive', 'stray', 'breeding_type', 'breeding_eligible', 'base_stats', 'physical_parts',
                'active_skill_slots', 'passive_slots', 'native_has_class_active', 'native_has_class_passive',
                'sex_code', 'personality', 'compatibility', 'native_pair_kinship', 'lifecycle', 'user_protected',
                'native_resident_history', 'native_no_breed', 'disorder_slots')
        return {cat_id: {key: row.get(key) for key in keys}
                for cat_id, row in index_rows(snapshot['cats'], 'id', 'cats').items()}

    def room_inputs(snapshot):
        rows = index_rows(snapshot['rooms'], 'id', 'rooms')
        inputs = {}
        for room_id, row in rows.items():
            birth = row['native_birth_rules']
            birth_settings = {key: birth.get(key) for key in ('allow_gay_kittens', 'prevent_kittens',
                              'breed_suppression', 'remove_kitten_limit', 'kinship_aversion')}
            inputs[room_id] = (birth_settings, row['native_inheritance_rules'],
                               row['base_attributes'], sorted(row['furniture_instance_ids']))
        return rows, inputs

    initial_cats = cat_inputs(baseline)
    _, initial_rooms = room_inputs(baseline)
    initial_furniture = index_rows(baseline['furniture'], 'instance_id', 'furniture')
    demands = {key: value['candidate_slots'] for key, value in prediction['recovery_candidate_demands'].items()}
    metrics = list(LAYOUT_METRICS)
    if prediction['layouts']['original']['retained_all7'] is not None:
        metrics.append('retained_all7')
    seen_sessions = set()
    observations = []
    for i, trial in enumerate(trials, 1):
        outcomes = {}
        for name in names:
            night = trial[name]
            before = night['before']
            session = before['source']['session_id']
            if session in seen_sessions:
                raise ValueError('Each trial branch requires a separate observed game session')
            seen_sessions.add(session)
            if (any(value != (before['source']['executable_sha256'] if key == 'executable_sha256' else before[key])
                    for key, value in identity.items()) or enhancement_state(before) != enhancement_state(baseline)
                    or assignments(before) != layouts[name] or cat_inputs(before) != initial_cats
                    or index_rows(before['furniture'], 'instance_id', 'furniture') != initial_furniture
                    or any(before.get(key) != baseline.get(key) for key in ('native_initial_active_pool', 'food', 'coins'))):
                raise ValueError(f'Pair {i} {name} differs from its expected pre-night state')
            rooms, inputs = room_inputs(before)
            if inputs != initial_rooms:
                raise ValueError(f'Pair {i} {name} changed room or furniture effects')
            population = Counter(layouts[name].values())
            for room_id, row in rooms.items():
                old_room = baseline_rooms[room_id]
                expected_comfort = (old_room['native_birth_rules']['comfort_multiplier_for_population']
                                    + .1 * (max(0, old_room['resident_count'] - 4) - max(0, population[room_id] - 4)))
                if (row['resident_count'] != population[room_id]
                        or not math.isclose(row['native_birth_rules']['comfort_multiplier_for_population'],
                                            expected_comfort, rel_tol=0, abs_tol=1e-9)):
                    raise ValueError(f'Pair {i} {name} changed Comfort beyond the planned population effect')
            readback = compare(**night)
            replay = night['replay']
            observed = replay.get('observed_sample_metrics')
            if (replay.get('outcome_policy') != policy or not readback['selection_readback_passed'] or not observed
                    or sorted(observed['retained_ids']) != readback['actual_retained_ids']
                    or observed['recovery_candidate_slots'] != demands or observed['metrics'].keys() != set(metrics)):
                raise ValueError(f'Pair {i} {name} lacks verified native selection and matching outcome metrics')
            outcomes[name] = {'session_id': session, 'retained_ids': readback['actual_retained_ids'],
                              'sort_time_metrics': observed['metrics'], 'post_sort_changes': readback['post_sort_changes']}
        observations.append(outcomes)

    def interval(lower, upper):
        if not math.isfinite(lower) or not math.isfinite(upper) or lower > upper:
            raise ValueError('Invalid metric bounds')
        return {'lower': lower, 'upper': upper}

    def direction(limits):
        return 1 if limits['lower'] > 0 else -1 if limits['upper'] < 0 else 0

    results = {}
    for metric in metrics:
        values = [tuple(trial[name]['sort_time_metrics'][metric] for name in names) for trial in observations]
        for pair_values in values:
            for value in pair_values:
                interval(**value)
        actual = interval(mean(b['lower'] - a['upper'] for a, b in values),
                          mean(b['upper'] - a['lower'] for a, b in values))
        lower, upper = (bounds[metric][edge] for edge in ('lower', 'upper'))
        low_error, high_error = (lower['monte_carlo_standard_error'], upper['monte_carlo_standard_error'])
        if not (math.isfinite(low_error) and math.isfinite(high_error) and low_error >= 0 and high_error >= 0):
            raise ValueError('Invalid prediction sampling errors')
        low, high = lower['mean'], upper['mean']
        if pair['first'] != 'original':
            low, high, low_error, high_error = -high, -low, high_error, low_error
        forecast = interval(low, high)
        forecast_with_margin = interval(low - 2*low_error, high + 2*high_error)
        predicted_direction, observed_direction = direction(forecast_with_margin), direction(actual)
        results[metric] = {'predicted_mean_difference': forecast, 'observed_mean_difference': actual,
                           'predicted_difference_with_sampling_margin': forecast_with_margin,
                           'direction': ('inconclusive' if not (predicted_direction and observed_direction)
                                         else 'agrees' if predicted_direction == observed_direction else 'disagrees')}
    return {'schema_version': 1, **identity, 'first_layout': 'original', 'second_layout': alternative,
            'alternative_minus_original': results, 'pairs': observations,
            'single_pair': single_pair, 'observed_pair_count': len(observations),
            'scope': 'Descriptive contrasts of sort-time outcomes. Observed bounds cover bilateral target ambiguity. '
                     'Prediction bounds cover model uncertainty. Neither is a sampling confidence interval.'}


def compare_paired_files(manifest_path, output):
    def read(path):
        path = manifest_path.parent / path
        if output.resolve() == path.resolve() or (output.exists() and output.samefile(path)):
            raise ValueError('Output must differ from all inputs')
        return json.loads(path.read_text(encoding='utf-8-sig'))

    manifest = read(manifest_path.resolve())
    if manifest['schema_version'] != 1:
        raise ValueError('Unrecognized paired-layout manifest version')
    alternative = manifest['alternative']
    trials = [{name: {key: read(trial[name][key]) for key in ('before', 'sample', 'replay', 'after')}
               for name in ('original', alternative)} for trial in manifest['pairs']]
    return compare_paired_layouts(read(manifest['baseline']), read(manifest['plan']), alternative, trials,
                                  single_pair=manifest.get('single_pair', False))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    for key in ('before', 'sample', 'replay', 'after', 'disk', 'save-copy', 'reloaded', 'paired-layouts',
                'pre-management', 'moves'):
        parser.add_argument('--' + key, type=Path)
    parser.add_argument('--require-exemption', choices=EXEMPTION_CONTROLS,
                        help='Require an informative limited, mixed or exempt night.')
    args = {key: path for key, path in vars(parser.parse_args()).items() if path is not None}
    output = args.pop('output')
    if 'paired_layouts' in args:
        if len(args) != 1:
            parser.error('Use --paired-layouts with --output only')
        result = compare_paired_files(args['paired_layouts'], output)
    else:
        if not {'before', 'sample', 'replay', 'after'} <= args.keys():
            parser.error('A single-night readback requires --before, --sample, --replay and --after')
        require_exemption = args.pop('require_exemption', None)
        if ('disk' in args) != ('save_copy' in args) or ('reloaded' in args and 'disk' not in args):
            parser.error('Supply --disk with --save-copy, and optionally --reloaded')
        for path in args.values():
            if output.resolve() == path.resolve() or (output.exists() and output.samefile(path)):
                raise ValueError('Output must differ from all inputs')
        disk_sha256 = None
        if 'save_copy' in args:
            with args.pop('save_copy').open('rb') as stream:
                disk_sha256 = hashlib.file_digest(stream, 'sha256').hexdigest()
        result = compare(disk_sha256=disk_sha256, require_exemption=require_exemption,
                         **{key: json.loads(path.read_text(encoding='utf-8-sig')) for key, path in args.items()})
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(result, ensure_ascii=True))
    raise SystemExit(0 if result.get('passed', True) else 1)
