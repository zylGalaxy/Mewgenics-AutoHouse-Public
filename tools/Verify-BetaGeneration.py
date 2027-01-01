"""Independent readback of observed beta birth inputs and genetic outputs.

This validates one supplied native sample, not birth probabilities. The unlocked
starter pool and reset/COI-generated parts remain separate calibration work.
"""
import argparse
import importlib.util
import json
import math
from collections import Counter
from pathlib import Path

def sibling(module_name, filename):
    spec = importlib.util.spec_from_file_location(module_name, Path(__file__).with_name(filename))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


inputs = sibling('beta_inputs', 'Verify-BetaBreeding.py')
readback = sibling('birth_readback', 'Compare-BirthReadback.py')

POSITIVE_CONTROLS = ('higher-stats', 'target-active', 'target-passive', 'target-mutation')


def active_origins(output, a, b, abilities, observed_starter=None):
    # AC540/966CD0 separate trailing upgrade digits, then retain the base ID.
    inherited = {s.rstrip('0123456789') for s in a + b} | {'None', ''}
    extra = [s for s in output if s not in inherited]
    # AD400 retains BBFB0's one initial Colorless active only when its first
    # inheritance attempt fails. This is an origin bound, not a pool probability.
    possible = (set(observed_starter) if observed_starter is not None else
                {s for s in extra if abilities.get(s, {}).get('class_id') == 'Colorless'})
    return len(extra) <= 1 and all(s in possible for s in extra), extra


def birth_enhancements(document):
    config = document.get('birth_enhancements', {})
    defaults = dict(prefer_higher_stats=False, prefer_target_skills=False, target_active_ids=[],
                    target_passive_ids=[], protect_parental_target_mutations=False, target_mutation_ids={})
    return {key: config.get(key, default) for key, default in defaults.items()}


def valid_skill_replacement(replacement, a, b, config):
    passive = replacement['passive']
    if passive:
        owned = {slot['id'] for parent in (a, b) for slot in parent['passive_slots']} - {'', 'None', 'SkillShare'}
    else:
        owned = {slot.rstrip('0123456789') for parent in (a, b) for slot in parent['active_skill_slots']} - {'', 'None'}
    targets = set(config['target_passive_ids' if passive else 'target_active_ids'])
    choices = owned & targets
    return bool(config['prefer_target_skills'] and choices and replacement['original_id'] not in targets and
                replacement['preferred_id'] == min(choices))


def valid_mutation_replacement(replacement, a, b, output_parts, config):
    slot = replacement['slot']
    prefix = slot.split('_')[0]
    logical = {'fur': 'texture', 'arm': 'arms', 'leg': 'legs', 'eye': 'eyes',
               'brow': 'eyebrows', 'ear': 'ears'}.get(prefix, slot)
    targets = config['target_mutation_ids'].get(logical, [])
    wanted = replacement['preferred_id']
    owned = any(p['part_id'] == wanted and p.get('native_definition_type') and not p['birth_defect'] and
                p.get('native_index_enabled', True) and p['slot'].split('_')[0] == prefix
                for parent in (a, b) for p in parent['physical_parts'])
    output = output_parts[slot]
    return (config['protect_parental_target_mutations'] and wanted in targets and owned and
            replacement['original_id'] != wanted and output['part_id'] == wanted and
            bool(output.get('native_definition_type')) and not output['birth_defect'] and
            output.get('native_index_enabled', True))


def skill_share_copy(parent):
    slots = parent['passive_slots']
    if len(slots) != 2:
        return None
    copied = None
    for index, passive in enumerate(slots):
        other = slots[1 - index]['id']
        if passive['id'] == 'SkillShare' and passive['tier'] == 2 and other not in ('None', ''):
            copied = other
    return copied


def verify(sample, catalog, before=None, require_positive=(), retention=None, require_retained_positive=()):
    build = sample['game_build_id']
    digest = inputs.BUILD_IDENTITIES.get(build)
    if digest is None or sample['executable_sha256'] != digest:
        raise ValueError('Exact beta identity required')
    if catalog['game_build_id'] != build or sample['complete_candidate_sample'] is not True:
        raise ValueError('Complete build-matched inputs required')
    if (retention is not None and before is None) or (require_retained_positive and retention is None):
        raise ValueError('Retained positive controls require before, replay and after evidence')
    if before is not None:
        source = before.get('source', {})
        if (before.get('snapshot_kind') != 'live_house' or before.get('complete') is not True or
                before['day'] != sample['day'] or before['save_id'] != sample['save_id'] or
                before['game_build_id'] != sample['game_build_id'] or
                source.get('executable_sha256') != sample['executable_sha256'] or
                source.get('process_id') != sample['process_id'] or
                ('session_id' in sample and (not sample['session_id'] or source.get('session_id') != sample['session_id'])) or
                before.get('native_initial_active_pool', {}).get('known') is not True):
            raise ValueError('Starter pool comparison requires a complete snapshot from this night and process')
    rows = sample['candidates']
    ids = [c['id'] for c in rows]
    if len(set(ids)) != len(ids) or Counter(ids) != Counter(sample['post_shuffle_ids']):
        raise ValueError('Candidate/shuffle identities are not bijective')
    observation = sample['generation_input_observation']
    if observation['complete'] is not True or observation['recorded_candidates'] != len(rows):
        raise ValueError('Every candidate needs actual native generation inputs')
    failures, extras = [], []
    checks = Counter()
    config = birth_enhancements(sample)
    enhanced_stats = config['prefer_higher_stats']
    changed_candidates = 0
    skill_changes = mutation_changes = 0
    positive_ids = {control: set() for control in POSITIVE_CONTROLS}

    def check(value, category, identity):
        checks[category] += 1
        if not value:
            failures.append(dict(category=category, identity=identity))

    by_id = {c['id']: c for c in rows}
    _, sort_checks = readback.native_sort_order(sample, by_id)
    for category, matched in sort_checks.items():
        check(matched, category, 'whole_sample')
    if before is not None:
        check(birth_enhancements(before) == config,
              'runtime_birth_configuration', 'whole_sample')
    for c in rows:
        g, out = c['native_generation_inputs'], c['native_genetic_output']
        if g is None:
            raise ValueError('Missing generation inputs')
        a, b = g['parent_a'], g['parent_b']
        check([a['id'], b['id']] == [c['parents']['parent_a'], c['parents']['parent_b']], 'actual_parent_order', c['id'])
        check(out['id'] == c['id'] and out['base_stats'] == c['base_stats'], 'output_identity', c['id'])
        check(out['native_inbreeding_coefficient'] == g['offspring_native_coi'], 'offspring_native_coi', c['id'])
        p, suppress = inputs.inheritance_parameters(g['effects'])
        observed = g['native_inheritance_rules']
        if len(observed['parameters_at_zero_coi']) != 17:
            raise ValueError('Seventeen inheritance parameters required')
        for i, (actual, expected) in enumerate(zip(observed['parameters_at_zero_coi'], p)):
            check(math.isclose(actual, expected, rel_tol=0., abs_tol=1e-12), 'inheritance_parameters', [c['id'], i])
        check(observed['suppress_new_disorder'] == suppress, 'disorder_suppression', c['id'])
        for i, value in enumerate(out['base_stats']):
            check(value in (a['base_stats'][i], b['base_stats'][i]), 'parental_base_stats', [c['id'], i])
        if enhanced_stats:
            stat_readback = g.get('native_stat_inheritance', {})
            original = stat_readback.get('original_base_stats', [])
            check(stat_readback.get('observed_mask') == 0x7f and len(original) == 7,
                  'all_stat_call_sites_observed', c['id'])
            check(all(x in pair for x, pair in zip(original, zip(a['base_stats'], b['base_stats']))),
                  'preserved_native_stat_choices', c['id'])
            check(out['base_stats'] == [max(pair) for pair in zip(a['base_stats'], b['base_stats'])],
                  'max_parent_stats_before_pruning', c['id'])
            changed_candidates += out['base_stats'] != original
            if out['base_stats'] != original:
                positive_ids['higher-stats'].add(c['id'])
        else:
            check('native_stat_inheritance' not in g, 'enhancement_off', c['id'])
        for individual in (a, b, out):
            for part in individual['physical_parts']:
                check(inputs.physical_resource_evidence(part, catalog['categories']['mutations']),
                      'physical_resource_definitions', [c['id'], individual['id'], part['slot']])
        parts = {p['slot']: p for p in out['physical_parts']}
        mutation_replacements = g.get('target_mutation_replacements', [])
        mutation_changes += bool(mutation_replacements)
        for change in mutation_replacements:
            valid = valid_mutation_replacement(change, a, b, parts, config)
            check(valid, 'protected_parental_variant_before_pruning', [c['id'], change])
            if valid:
                positive_ids['target-mutation'].add(c['id'])
        for prefix in ('leg', 'arm', 'eye', 'brow', 'ear'):
            left, right = (parts[prefix + '_' + side] for side in ('left', 'right'))
            check(left['part_id'] == right['part_id'], 'bilateral_copy', [c['id'], prefix])
        starter = g.get('initial_active_observation')
        selected = None
        if starter is not None:
            selected = starter['selected_ids']
            eligible = [s for s in starter['candidate_ids'] if s not in starter['existing_active_slots']]
            check(starter['existing_active_slots'] == ['None'] * 4, 'native_initial_empty_slots', c['id'])
            check(len(selected) == (1 if eligible else 0) and all(s in eligible for s in selected),
                  'initial_active_selection', c['id'])
            if before is not None:
                check(starter['candidate_ids'] == before['native_initial_active_pool']['candidate_ids'],
                      'native_initial_pool_query_vs_birth', c['id'])
        elif before is not None:
            check(False, 'native_initial_pool_query_vs_birth', c['id'])
        ok, foreign = active_origins(out['active_skill_slots'], a['active_skill_slots'], b['active_skill_slots'],
                                     catalog['categories']['abilities'], selected)
        check(ok, 'active_parent_or_single_colorless_starter', c['id'])
        if foreign:
            extras.append(dict(candidate_id=c['id'], active=foreign))
        parent_passives = {v['id'] for parent in (a, b) for v in parent['passive_slots']} | {'None', ''}
        check(all(v['id'] in parent_passives for v in out['passive_slots']), 'passive_parent_origins', c['id'])
        maternal, paternal = (b, a) if a['sex_code'] == 0 else (a, b)
        forced = skill_share_copy(paternal) or skill_share_copy(maternal)
        if forced:
            ordinary_ids = parent_passives - {'None', '', 'SkillShare'}
            allowed = {forced} | (ordinary_ids if p[2] > 0 else set())
            check(any(slot['id'] in allowed and slot['tier'] == 1 for slot in out['passive_slots'][:1]),
                  'skill_share_companion_or_normal_overwrite', c['id'])
        skill_replacements = g.get('target_skill_replacements', [])
        skill_changes += bool(skill_replacements)
        for change in skill_replacements:
            valid = valid_skill_replacement(change, a, b, config)
            check(valid, 'preferred_parental_skill_draw', [c['id'], change])
            final = out['active_skill_slots']
            if change['passive']:
                final = [slot['id'] for slot in out['passive_slots'][:1]]
            check(change['preferred_id'] in final, 'preferred_skill_in_candidate', [c['id'], change])
            if valid and change['preferred_id'] in final:
                control = 'target-passive' if change['passive'] else 'target-active'
                positive_ids[control].add(c['id'])
    if enhanced_stats:
        check(sample.get('stat_enhancement_readback') == {
            'verified_candidates': len(rows), 'changed_candidates': changed_candidates},
            'runtime_enhancement_counts', 'whole_sample')
    if config['prefer_target_skills']:
        check(sample.get('skill_enhancement_readback') == {'candidates_with_replacements': skill_changes},
              'runtime_skill_enhancement_counts', 'whole_sample')
    if config['protect_parental_target_mutations']:
        check(sample.get('mutation_enhancement_readback') == {'candidates_with_replacements': mutation_changes},
              'runtime_mutation_enhancement_counts', 'whole_sample')
    for control in dict.fromkeys(require_positive):
        check(bool(positive_ids[control]), 'required_positive_control', control)
    retained_evidence = {}
    if retention is not None:
        observed = readback.compare(before, sample, retention['replay'], retention['after'])
        check(observed['selection_readback_passed'], 'native_retained_selection', 'whole_sample')
        retained_unchanged = (set(observed['actual_retained_ids']) - set(observed['post_sort_changes'])
                              - set(observed['missing_genetic_output_ids']))
        retained_positive_ids = {control: sorted(ids & retained_unchanged) for control, ids in positive_ids.items()}
        for control in dict.fromkeys(require_retained_positive):
            check(bool(retained_positive_ids[control]), 'required_retained_positive_control', control)
        retained_evidence = {'retained_positive_candidate_ids': retained_positive_ids,
                             'actual_retained_ids': observed['actual_retained_ids'],
                             'post_sort_changes': observed['post_sort_changes']}
    return dict(schema_version=1, passed=not failures, checks=dict(checks), failures=failures,
                game_build_id=build, executable_sha256=digest, save_id=sample.get('save_id'),
                day=sample.get('day'), process_id=sample.get('process_id'),
                session_id=sample.get('session_id'), sample_session_verified=before is not None and 'session_id' in sample,
                candidate_count=len(rows), productive_parent_events=len({c['event_id'] for c in rows}),
                prefer_higher_stats=enhanced_stats, stat_enhancement_changed_candidates=changed_candidates,
                skill_enhancement_changed_candidates=skill_changes, mutation_enhancement_changed_candidates=mutation_changes,
                positive_candidate_ids={control: sorted(ids) for control, ids in positive_ids.items()},
                **retained_evidence,
                sort_branch='population_quota' if build == '27561992' else ('large' if len(rows) > 32 else 'small'),
                nonparental_colorless_active_observations=extras,
                scope=('Observed input/output invariants and queried starter-pool equality at every birth. '
                       if before is not None else 'Observed input/output invariants; Colorless origin alone does not identify the unlocked starter pool. ') +
                      'No claim of reset pools, COI-overwrite probabilities or whole-night calibration.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('sample', 'catalog', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    for name in ('before', 'replay', 'after'):
        parser.add_argument('--' + name, type=Path)
    parser.add_argument('--require-positive', action='append', default=[], choices=POSITIVE_CONTROLS,
                        help='Require a qualifying change in this sample. May be repeated.')
    parser.add_argument('--require-retained-positive', action='append', default=[], choices=POSITIVE_CONTROLS,
                        help='Require a qualifying change in a retained candidate with matching next-day genetic fields.')
    args = parser.parse_args()
    if args.output.exists() or args.output.resolve() in {path.resolve() for path in
            (args.sample, args.catalog, args.before, args.replay, args.after) if path is not None}:
        parser.error('Choose a new output path')
    if bool(args.replay) != bool(args.after) or (args.replay and not args.before):
        parser.error('Use --before, --replay and --after together for retained readback')
    if args.require_retained_positive and not args.after:
        parser.error('--require-retained-positive needs --before, --replay and --after')

    def read(path):
        return json.loads(path.read_text(encoding='utf-8-sig'))

    retention = {'replay': read(args.replay), 'after': read(args.after)} if args.after else None
    report = verify(read(args.sample), read(args.catalog), read(args.before) if args.before else None,
                    args.require_positive, retention, args.require_retained_positive)
    args.output.write_text(json.dumps(report, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(report, ensure_ascii=False, indent=2))
    raise SystemExit(0 if report['passed'] else 1)
