"""Independently compare archived beta native query readouts with owning formulas.

This does not simulate a night, execute game code or certify birth-rate calibration.
Native kinship's missing-ancestor fallback is separate from biological evidence.
"""
import argparse
from functools import lru_cache
import json
import math
from pathlib import Path

BUILD = '27136843'
SHA256 = '64579ad5c1c8759867edeff7bbfc7b482245db71260917c05c938e88fe3cc8b0'
BUILD_IDENTITIES = {
    BUILD: SHA256,
    '27215874': '2817c169ed2ff2e35a87a2ad010d45b0a163fe1bedf3a6b0bb9f4eadb6fef2c5',
    '27561992': '75fd129bd50cb7fc056530032f8846166795baed48b3a0a745fc3e1ddb230428',
    '27388741': 'f6cb94028a1c77fc29d48a0c6a1f5e1fd05dd810638913399e52b387c4f115b9',
}


def physical_resource_evidence(part, definitions):
    """74DAB0 resource names and 7D5E30's dictionary/null GON lookup.

    Arms and legs use the same native 'legs' resource category. The exported
    policy's logical arms/legs IDs remain separate; these names are lookup evidence.
    """
    categories = {0: 'body', 1: 'head', 2: 'tail', 3: 'legs', 4: 'legs',
                  6: 'eyes', 7: 'eyebrows', 8: 'ears', 9: 'mouth', 10: 'texture',
                  11: 'legs', 12: 'legs', 13: 'legs', 14: 'legs',
                  15: 'eyes', 16: 'eyes', 17: 'eyebrows', 18: 'eyebrows', 19: 'ears', 20: 'ears'}
    expected_category = {'fur': 'texture', 'body': 'body', 'head': 'head', 'tail': 'tail', 'mouth': 'mouth',
                         'arm_left': 'legs', 'arm_right': 'legs', 'leg_left': 'legs', 'leg_right': 'legs',
                         'eye_left': 'eyes', 'eye_right': 'eyes', 'brow_left': 'eyebrows', 'brow_right': 'eyebrows',
                         'ear_left': 'ears', 'ear_right': 'ears'}[part['slot']]
    lookup = part['part_id'] if part['slot'] == 'fur' else part['part_id'] if part['native_index_enabled'] else 0
    # 7D5E30 passes the upper 32 bits to 51DE0's signed int formatter.
    # Published part_id remains raw u32, as in the saved/live field contract.
    resource_index = lookup if lookup < 0x80000000 else lookup - 0x100000000
    present = f'{expected_category}:{resource_index}' in definitions
    return (categories.get(part['native_kind_code']) == expected_category
            and (part['slot'] == 'fur' or part['lookup_part_id'] == lookup)
            and part['native_definition_type'] == (3 if present else 0))


def inheritance_parameters(effects):
    """Independent 1BADF0 effect-name formula, in native enum order 0..16."""
    p = [.2, .02, .05, .15, .15, .02, 1., 1., 0., 1., 1., 0., 1., 1., 0., 0., 0.]
    terms = {'InheritAbilityChance': [(0, .025)], 'InheritSecondAbilityChance': [(1, .01)],
             'InheritPassiveChance': [(2, .025)], 'InheritDisorderChance': [(3, .025), (4, .025)],
             'InheritStatFavorMom': [(6, .25)], 'InheritStatFavorDad': [(7, .25)],
             'InheritStatFavorBest': [(8, .1)], 'InheritAbilityFavorMom': [(9, .5)],
             'InheritAbilityFavorDad': [(10, .5)], 'InheritAbilityFavorClass': [(11, .05)],
             'InheritPassiveFavorMom': [(12, .5)], 'InheritPassiveFavorDad': [(13, .5)],
             'InheritPassiveFavorClass': [(14, .05)], 'InheritPieceFavorMutation': [(15, .1)],
             'Stimulation': [(0, .025), (1, .005), (2, .01), (8, .01), (11, .01), (14, .01),
                             (15, .01), (16, -.01)]}
    suppress = False
    for e in effects:
        for i, scale in terms.get(e['id'], []):
            p[i] += e['value'] * scale
        if e['id'] == 'GuaranteeInheritAbility':
            p[0] += 1.  # Presence, including a numeric zero, is what native code tests.
        if e['id'] == 'NoBirthDefects':
            p[5] = 0.
            suppress = True
    return p, suppress


def verify(snapshot, catalog=None):
    build = snapshot.get('game_build_id')
    sha256 = BUILD_IDENTITIES.get(build)
    if (sha256 is None or snapshot['source'].get('executable_sha256') != sha256
            or snapshot.get('snapshot_kind') != 'live_house' or snapshot.get('complete') is not True):
        raise ValueError('Requires a complete archived native observation for the exact beta executable')
    if catalog is not None and catalog.get('game_build_id') != build:
        raise ValueError('Catalog must match the archived beta build')
    cats = {c['id']: c for c in snapshot['cats']}
    if snapshot.get('native_breeding_inputs', {}).get('complete') is False:
        raise ValueError('Native pair inputs are incomplete; basic M0 completeness is separate')
    if len(cats) != len(snapshot['cats']):
        raise ValueError('Duplicate cat IDs')
    nodes = {int(n['id']): n for n in snapshot['pedigree']}
    if len(nodes) != len(snapshot['pedigree']):
        raise ValueError('Duplicate pedigree nodes')
    for key, node in nodes.items():
        for parent in ('parent_a', 'parent_b'):
            if node[parent] is not None and int(node[parent]) >= key:
                raise ValueError('Native chronological pedigree assumption is unsupported')

    @lru_cache(None)
    def kinship(a, b):
        if a == -1 or b == -1:
            return 0.
        if a == b:
            return .5 * (1. + nodes[a]['stored_coefficient_raw']) if a in nodes else .5
        if a not in nodes or b not in nodes:
            return 0.
        a, b = sorted((a, b))
        node = nodes[b]
        return .5 * (kinship(a, int(node['parent_a'] or -1)) + kinship(a, int(node['parent_b'] or -1)))

    checks = {'node_coefficients': 0, 'cached_pair_coefficients': 0, 'native_pair_kinship': 0,
              'directional_scores': 0, 'aversion_probes': 0, 'classification_labels': 0, 'rooms': 0,
              'inheritance_parameters': 0, 'skill_donor_classification': 0, 'population_comfort': 0,
              'physical_resource_definitions': 0}
    failures = []
    maximum_error = 0.

    def compare(actual, expected, scope, identity):
        nonlocal maximum_error
        if not math.isfinite(actual) or not math.isfinite(expected):
            raise ValueError('Nonfinite verification input')
        maximum_error = max(maximum_error, abs(actual - expected))
        checks[scope] += 1
        if not math.isclose(actual, expected, rel_tol=1e-10, abs_tol=1e-10) and len(failures) < 30:
            failures.append({'scope': scope, 'identity': identity, 'actual': actual, 'expected': expected})

    for key, node in nodes.items():
        compare(node['stored_coefficient_raw'], kinship(int(node['parent_a'] or -1), int(node['parent_b'] or -1)),
                'node_coefficients', str(key))
    for entry in snapshot['pedigree_pair_coefficients_raw']:
        a, b = int(entry['cat_a_id_raw']), int(entry['cat_b_id_raw'])
        compare(entry['stored_coefficient_raw'], kinship(a, b), 'cached_pair_coefficients', [a, b])

    def score(a, b, aversion):
        # D7600, including its asymmetric target-kitten guard and presentation sex.
        if a['id'] == b['id'] or b['is_kitten'] or a['native_no_breed'] or b['native_no_breed']:
            return 0.
        angle = a['personality']['sexuality_raw'] * (math.pi / 2.)
        libido = a['personality']['libido_raw']
        same, opposite = math.sin(angle) * libido, math.cos(angle) * libido
        sex_a, sex_b = a['sex_presentation_code'], b['sex_presentation_code']
        attraction = math.hypot(same, opposite) if 2 in (sex_a, sex_b) else same if sex_a == sex_b else opposite
        relationship = a['relationships']
        lover, love = relationship['lover_id_raw'], relationship['love_raw']
        bond = 1. if lover == '-1' else 1. + love if lover == b['id'] else 1. - love
        penalty = min(1., max(0., (kinship(int(a['id']), int(b['id'])) - .03) * 10.526315789473685))
        factor = min(1., max(0., 1. - penalty * aversion))
        return b['effective_stats'][5] * attraction * .15 * bond * factor

    for a in cats.values():
        if catalog is not None:
            for part in a.get('physical_parts', []):
                if 'native_definition_type' in part:
                    checks['physical_resource_definitions'] += 1
                    if not physical_resource_evidence(part, catalog['categories']['mutations']):
                        failures.append({'scope': 'physical_resource_definitions', 'identity': [a['id'], part['slot']]})
            for category, slots, field in (('abilities', 'active_skill_slots', 'native_has_class_active'),
                                           ('passives', 'passive_slots', 'native_has_class_passive')):
                ids = [v if isinstance(v, str) else v['id'] for v in a[slots]]
                definitions = catalog['categories'][category]
                if any(i not in ('', 'None') and i not in definitions for i in ids):
                    raise ValueError('Referenced skill metadata is missing; cannot verify class donor flag')
                expected = any((definitions.get(i, {}).get('class_id') or 'Colorless') != 'Colorless' for i in ids)
                checks['skill_donor_classification'] += 1
                if a[field] != expected:
                    failures.append({'scope': 'skill_donor_classification', 'identity': [a['id'], field]})
        if set(a['compatibility']) != set(cats) or set(a['native_pair_kinship']) != set(cats) - {a['id']}:
            raise ValueError('Incomplete native pair matrix')
        for b in cats.values():
            compare(a['compatibility'][b['id']], score(a, b, 0.), 'directional_scores', [a['id'], b['id']])
            if a['id'] != b['id']:
                compare(a['native_pair_kinship'][b['id']], kinship(int(a['id']), int(b['id'])),
                        'native_pair_kinship', [a['id'], b['id']])
        sexuality = a['personality']['sexuality_raw']
        label = 'straight' if sexuality < .1 else 'gay' if sexuality > .9 else 'bi'
        ordinary = a['sex_code'] != 2 and label == 'straight'
        if a['sexuality_label'] != label or a['breeding_type'] != ('ordinary' if ordinary else 'special'):
            failures.append({'scope': 'classification_labels', 'identity': a['id']})
        checks['classification_labels'] += 1
    for probe in snapshot['native_breeding_inputs']['aversion_probes']:
        a, b = cats[probe['parent_a']], cats[probe['parent_b']]
        for first, second, field in ((a, b, 'a_to_b'), (b, a, 'b_to_a')):
            compare(probe[field], score(first, second, probe['kinship_aversion']),
                    'aversion_probes', [first['id'], second['id']])
    for room in snapshot['rooms']:
        rules = room['native_birth_rules']
        if rules.get('kinship_aversion_effect_enum') != 0x27:
            raise ValueError('PreventIncest must use native effect enum 0x27 (39 decimal)')
        compare(rules['kinship_aversion'], sum(e['value'] for e in room['effects'] if e['id'] == 'PreventIncest'),
                'rooms', [room['id'], 'PreventIncest'])
        flags = [('remove_kitten_limit', 'RemoveKittenLimit'), ('prevent_kittens', 'PreventKittens'),
                 ('allow_gay_kittens', 'AllowGayKittens')]
        if build in ('27215874', '27388741', '27561992') or 'breed_suppression' in rules:
            flags.append(('breed_suppression', 'BreedSuppression'))
        for field, native in flags:
            value = next((e['value'] for e in room['effects'] if e['id'] == native), 0.)
            if type(rules.get(field)) is not bool or rules[field] != (value != 0.):
                failures.append({'scope': 'room_rule', 'room': room['id'], 'field': field})
        compare(rules['comfort_multiplier'], 1. + room['effective_attributes']['Comfort'] / 10., 'rooms', room['id'])
        if 'comfort_multiplier_for_population' in rules:
            if rules.get('comfort_effect_enum') != 0x1c:
                raise ValueError('Population Comfort requires native effect enum 0x1c')
            expected_comfort = 1. - .1 * max(room['resident_count'] - 4, 0) + .1 * sum(e['value'] for e in room['effects'] if e['id'] == 'Comfort')
            compare(rules['comfort_multiplier_for_population'], expected_comfort, 'population_comfort', room['id'])
            if rules['comfort_cache_matches_population'] != math.isclose(rules['comfort_multiplier'], expected_comfort, rel_tol=0., abs_tol=1e-10):
                failures.append({'scope': 'population_comfort', 'room': room['id'], 'field': 'cache_matches_population'})
        inheritance = room['native_inheritance_rules']
        expected, suppress = inheritance_parameters(room['effects'])
        if inheritance['schema'] != 1 or len(inheritance['parameters_at_zero_coi']) != 17:
            raise ValueError('Unsupported native inheritance readout schema')
        for enum, (actual, wanted) in enumerate(zip(inheritance['parameters_at_zero_coi'], expected)):
            compare(actual, wanted, 'inheritance_parameters', [room['id'], enum])
        if inheritance['suppress_new_disorder'] != suppress:
            failures.append({'scope': 'inheritance_parameters', 'identity': [room['id'], 'NoBirthDefects']})
    return {'passed': not failures, 'game_build_id': build, 'executable_sha256': sha256, 'day': snapshot['day'],
            'checks': checks, 'maximum_numeric_error': maximum_error, 'failures': failures,
            'native_pair_query_elapsed_ms': snapshot['native_breeding_inputs']['query_elapsed_ms'],
            'scope': 'Native inputs and formula readback; night generation/competition calibration remains separate'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--snapshot', type=Path, required=True)
    parser.add_argument('--output', type=Path)
    parser.add_argument('--catalog', type=Path, help='Build-matched static class metadata for independent donor checks')
    args = parser.parse_args()
    if args.output and args.output.exists():
        parser.error('Choose a new report path')
    catalog = json.loads(args.catalog.read_text(encoding='utf-8-sig')) if args.catalog else None
    report = verify(json.loads(args.snapshot.read_text(encoding='utf-8-sig')), catalog)
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(report, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(report, ensure_ascii=False, indent=2))
    raise SystemExit(0 if report['passed'] else 1)
