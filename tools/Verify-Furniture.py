"""Read back an offline M5 proposal independently, without a game or native calls."""
import argparse
from collections import Counter
import json
import sys
from math import isclose
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
from house.daily import food_exemption

SLOTS = ('Comfort', 'Stimulation', 'Health', 'Mutation', 'Evolution', 'Appeal', 'FoodStorage')


def require(ok, error):
    if not ok:
        raise ValueError(error)


def mask(item, xy):
    grid = item['placement_rules']
    require(grid['anchor'] == [12, 12] and grid['grid_width'] == grid['grid_height'] == 24
            and len(grid['collision_cells_raw']) == 576, 'invalid grid')
    return {(i % 24 + xy[0], i // 24 + xy[1], z)
            for i, z in enumerate(grid['collision_cells_raw']) if z}


def verify_packing(objects, rooms, managed, cfg, result):
    fields = {key: list(r['geometry']['collision_cells_raw']) for key, r in rooms.items()}
    positions = {key: (f['room_id'], f['live_position_xy']) for key, f in objects.items() if f['room_id']}
    changes = result['changes']
    require(len(changes) <= cfg['max_changes'] and len({c['instance_id'] for c in changes}) == len(changes),
            'free packing exceeds budget or repeats ID')
    require(Counter(result['store_order']) == Counter(c['instance_id'] for c in changes if c['from'])
            and result['place_order'] == [c for c in changes if c['to']], 'assembly membership')
    for c in changes:
        a = objects[c['instance_id']]
        require(a['room_id'] == c['from'] and a['locked'] is False and a['instance_id'] not in cfg.get('locked_ids', []),
                'locked or wrong source')
        require(all(not rid or rid in managed for rid in (c['from'], c['to'])), 'manual room')
        require(all(effect == {'id': 'RemoveKittenLimit', 'value': 1} for effect in a['special_effects']),
                'unmodeled effect')
        require(a['placement_rules']['collision_cells_raw'] == a['catalog']['geometry']['collision_cells_raw']
                and all(z in (1, 2, 3, 4) for _, _, z in mask(a, (0, 0))), 'unsupported shape')

    def cells(fid, rid, xy):
        g = rooms[rid]['geometry']
        for x, y, z in mask(objects[fid], xy):
            require(0 <= x < g['grid_width'] and 0 <= y < g['grid_height'], 'outside room')
            yield y * g['grid_width'] + x, z

    owners, supports = {}, Counter()
    for fid, (rid, xy) in positions.items():
        for j, z in cells(fid, rid, xy):
            if z == 3:
                supports[rid, j] += 1
            if z in (1, 2):
                require((rid, j) not in owners, 'duplicate occupied cell')
                owners[rid, j] = fid
    for fid in result['store_order']:
        rid, xy = positions.pop(fid)
        for j, z in cells(fid, rid, xy):
            if z in (1, 2):
                require(owners.pop((rid, j)) == fid and fields[rid][j] == z and not supports[rid, j],
                        'premature support removal or obstruction')
                fields[rid][j] = 0
            if z == 3:
                supports[rid, j] -= 1
    for c in result['place_order']:
        fid, rid, xy = c['instance_id'], c['to'], c['to_xy']
        require(fid not in positions, 'piece already placed')
        positions[fid] = rid, xy
        for j, z in cells(fid, rid, xy):
            old = fields[rid][j]
            require(0 <= old <= 5 and (z == 4 or (z == 3 and old == 2) or (z in (1, 2) and old == 0)),
                    'collision, terrain or missing support')
            if z in (1, 2):
                fields[rid][j] = z
                owners[rid, j] = fid
            if z == 3:
                supports[rid, j] += 1
    edges = {(owners[rid, j], fid) for fid, (rid, xy) in positions.items()
             for j, z in cells(fid, rid, xy) if z == 3 and (rid, j) in owners}
    require(edges == {tuple(e) for e in result['support_edges']}, 'support graph mismatch')
    total = 0
    for name, rule in cfg.get('set_goals', {}).items():
        groups = {r: set() for r in rooms}
        for fid, (rid, _) in positions.items():
            a = objects[fid]
            if any(e['key'] == 'set' and e.get('value') == name for e in a['special_effect_definitions']['entries']):
                groups[rid].add(a['type_id'])
        best = max(map(len, groups.values()))
        reward = rule['reward'] if best >= rule['distinct_types'] else 0
        goal = result['set_goals'][name]
        require(goal['distinct_types'] == best and goal['reward'] == reward and
                (not best or len(groups[goal['room']]) == best), 'collection score')
        total += reward
    require(isclose(total, result['set_score']), 'set reward mismatch')


def verify_mornings(snapshot, planner, sim, arm):
    opt = sim['scenario']
    control = opt['control']
    rooms = {row['id']: row for row in planner['rooms']}
    pinned = set(planner.get('task_ids', [])) | set(planner.get('safe_ids', []))
    tracking = snapshot.get('runtime_task_tracking', {})
    if tracking.get('in_scope'):
        pinned.update(tracking['protected_ids'])
    present, dead, young, injured = {}, set(), set(), set()
    for cat in snapshot['cats']:
        if cat['stray']:
            continue
        cid = cat['id']
        present[cid] = cat['room_id']
        if not cat['alive']:
            dead.add(cid)
        if cat['is_kitten']:
            young.add(cid)
        if cat.get('injured'):
            injured.add(cid)
        if cat['user_protected'] or cat['in_adventure_box']:
            pinned.add(cid)
    stock = snapshot['food']
    capacity = sim['food_capacity']['original' if arm == 'fixed' else 'proposed']
    diets={c['id']:food_exemption(c,snapshot['game_build_id']) for c in snapshot['cats']}
    for night, row in enumerate(sim['branches'][arm]['first_path'], 1):
        require(row['night'] == night, 'skipped night')
        moves = discards = 0
        for action in row['morning_actions']:
            cid, reason = action['id'], action['reason']
            require(cid in present and cid not in pinned and rooms[present[cid]]['role'] != 'manual',
                    'protected or missing morning subject')
            if reason == 'relocate':
                dest = action['to']
                require(cid not in dead | young and present[cid] == action['from'] and
                        (cid not in injured or rooms[dest]['safe']) and
                        rooms[dest]['role'] != 'manual' and
                        Counter(present.values())[dest] < rooms[dest]['capacity'], 'unsafe relocation')
                present[cid] = dest
                moves += 1
            else:
                require((reason == 'cleaned_dead' and cid in dead) or
                        (reason == 'discarded' and cid not in dead | young | injured), 'invalid removal')
                discards += reason == 'discarded'
                del present[cid]
                dead.discard(cid)
                young.discard(cid)
        exempt={}
        if 'food_demand' in row:
            exempt={i:diets[i] for i in present if i not in dead and diets.get(i)}
            require(row['food_exemptions']==exempt and row['food_demand']==len(present)-len(dead)-len(exempt),
                    'individual food ledger mismatch')
        supply=opt['daily_food']
        if opt.get('expedition_interval') and night%opt['expedition_interval']==0:
            supply+=opt.get('expedition_supply',0)
        stock = min(capacity, stock + supply) - (len(present) - len(dead) - len(exempt))
        require(0 <= stock == row['food'] and discards <= control['daily_discards'], 'food or discard budget')
        if night == 1 and arm == 'proposed':
            for action in sim['initial_moves']:
                cid = action['subject_id']
                require(present[cid] == action['source_room'], 'changed starting room')
                present[cid] = action['target_room']
                moves += 1
        for route in row['routes']:
            for cid in (route['a'], route['b']):
                require(cid not in dead | young and cid in present, 'invalid breeding route')
                moves += present[cid] != route['room']
                present[cid] = route['room']
        require(moves <= opt['daily_moves'], 'daily move budget')
        for child in row['kept']:
            require(child['id'] not in present and all(present[parent] == child['room'] and
                    parent not in dead | young for parent in child['parents']), 'invalid birth')
            young.add(child['id'])
            if 'mouth' in child:
                diets[child['id']]=food_exemption(dict(physical_parts=[child['mouth']]),snapshot['game_build_id'])
            present[child['id']] = child['room']
        dead.update(row['deaths'])
        young.difference_update(row['matured'])
        require(len(present) == row['population'] and Counter(present.values()) == row['occupancy'],
                'population accounting')


def verify_population(report, snapshot, planner):
    cfg = report['settings']
    winner = report['selected']
    runs = list(report['population_trials'].items())
    confirmation = report.get('confirmation') or {}
    if winner != 'original':
        require(report['population_trials'][winner]['accepted'] and confirmation['population']['accepted'],
                'missing population confirmation')
    if 'population' in confirmation:
        runs.append((report['screened'], confirmation['population']))
    for key, run in runs:
        choice = report['candidates'][key]
        sim = run['simulation']
        require(sim['initial_moves'] == choice['cat_moves'] and sim['food_capacity']['proposed'] ==
                choice['furniture']['food_capacity'] and sim['archive_source'] == report['source'], 'projection mismatch')
        opt = cfg['population'].copy()
        if run is confirmation.get('population'):
            opt.update(seed=opt['seed'] ^ 0x35b9ecf1, trials=cfg['confirmation_trials'])
        require(sim['scenario'] == opt, 'scenario mismatch')
        if 'control' in opt:
            for arm in ('fixed', 'proposed'):
                verify_mornings(snapshot, planner, sim, arm)
        for days in ('7', '14', '30', '60'):
            if int(days) > opt.get('days', 14):
                continue
            b = sim['branches']
            ref, alt = (b[k][days]['means_through_stop'] for k in ('fixed', 'proposed'))
            paired = b['comparison'][days]
            delta = alt['coverage_lower'] - ref['coverage_upper'] - opt['move_cost'] * (
                alt.get('moves', 0) - ref.get('moves', 0))
            if int(days) >= 30:
                delta += alt['surviving_lower'] - ref['surviving_upper']
            delta -= opt.get('control', {}).get('discard_cost', 0) * (
                alt.get('discarded', 0) - ref.get('discarded', 0))
            complete = all(b[k][days]['completed'] == opt['trials'] for k in ('fixed', 'proposed'))
            require(isclose(delta, paired['net_lower'], abs_tol=1e-8) and complete == paired['complete'], 'paired net')
            within = 'control' not in opt or (
                alt.get('unresolved_limit_days', 0) == 0 and alt.get('reserve_shortfall_days', 0) == 0 and
                alt.get('unresolved_room_days', 0) <= ref.get('unresolved_room_days', 0))
            if 'control' in opt:
                require(paired['resource_guard'] == within, 'resource decision')
            if int(days) == cfg['days']:
                margin = delta - 2 * paired['paired_standard_error']
                require(isclose(margin, run['net_lower_with_margin'], abs_tol=1e-8) and
                        run['accepted'] == (complete and within and margin > 1e-9 and
                        alt.get('retained', 0) / int(days) <= cfg.get('max_mean_retained', 512)), 'population decision')


def has_evolution_space(cat):
    if (cat['stray'] or not cat['alive'] or cat.get('in_adventure_box', True)
            or cat.get('location_kind') != 'room'):
        return False
    parts = {p['slot']:p for p in cat['physical_parts']}
    groups = [[x] for x in ('head','body','mouth','tail','fur')]
    groups += [[side+'_left', side+'_right'] for side in ('arm','leg','eye','brow','ear')]
    space = False
    for group in groups:
        known = [parts[k] for k in group if k in parts and (k=='fur' or
                 (parts[k].get('native_index_enabled') and parts[k].get('lookup_part_id')==parts[k]['part_id']))
                 and type(parts[k].get('native_definition_type')) is int and type(parts[k].get('birth_defect')) is bool]
        if any(p['birth_defect'] or p['native_definition_type'] for p in known):
            continue
        if len(known)!=len(group) or len({p['part_id'] for p in known})!=1:
            return False
        space=True
    return space


def verify_evolution(cfg, rid, role, row, dead, eligible=None):
    """Recompute probabilities and preferences independently of the C++ report."""
    evo = row['evolution']
    points = row['base']['Evolution']
    living = row['population'] - dead
    active = role in ('mutation', 'mutation_fight')
    require(living >= 0 and evo['role'] == role and evo['scored'] is active and evo['living'] == living,
            'evolution room or population mismatch')
    attempt = max(0., min(1., points * .01))
    pool = 0. if points <= 10 else 1. if points >= 50 else .025 * points - .25
    if eligible is not None:
        require(0 <= eligible <= living and evo['eligible']==eligible, 'invalid available slot count')
    trials = (living if eligible is None else eligible) * attempt
    full = trials * pool
    prefs = cfg.get('evolution', {})
    score = trials * prefs.get('attempt_value', 1) + full * prefs.get('full_pool_bonus', 2) if active else 0.
    for key, value in [('attempt_probability', attempt), ('full_pool_given_attempt', pool),
                       ('expected_attempts', trials), ('expected_full_pool_attempts', full), ('score', score)]:
        require(isclose(evo[key], value, abs_tol=1e-8), f'{rid} evolution {key} mismatch')
    weights = cfg['weights']
    override = weights.get(rid)
    if rid == 'Attic' and override == dict(Comfort=0, Stimulation=0, Health=.1, Mutation=0, Evolution=.2):
        override = None
    if override is None:
        override = cfg.get('role_weights', {}).get(role)
    if override is None:
        override = weights['default'].copy()
        if active or role == 'storage':
            override.update(Comfort=.25 if role == 'mutation' else 0, Stimulation=0)
    return override.copy(), score


def verify_decision(snapshot, planner, report, objects, rooms):
    cfg = report['settings']
    ranking = report['attribute_comparison']
    checks = report['sequence_checks']
    goals = {r['id']: r for r in planner['rooms']}
    require(checks.keys() == report['search'].keys(), 'missing sequence checks')
    dead = Counter(c['room_id'] for c in snapshot['cats'] if not c['stray'] and not c['alive'])
    original_counts = Counter(c['room_id'] for c in snapshot['cats'] if not c['stray'])
    model = report.get('evolution_model')
    by_slot = cfg.get('evolution', {}).get('eligible_only', False)
    eligible = {c['id'] for c in snapshot['cats'] if by_slot and has_evolution_space(c)}
    if model is not None:
        prefs = cfg.get('evolution', {})
        require(model.get('eligible_only',False)==by_slot and model['version'] == 1 and model['field'] == 'Evolution' and
                model['attempt_value'] == prefs.get('attempt_value', 1) >= 0 and
                model['full_pool_bonus'] == prefs.get('full_pool_bonus', 2) >= 0, 'bad evolution model')

    def score(layout, assigned=None):
        slots = Counter((assigned[c['id']] if assigned is not None else c['room_id'])
                        for c in snapshot['cats'] if c['id'] in eligible)
        value = exemptions = evolution = 0.
        require(set(layout['rooms']) == set(rooms), 'missing scored room')
        for rid, row in layout['rooms'].items():
            base = row['base']
            if model is not None:
                weights, bonus = verify_evolution(cfg, rid, goals[rid]['role'], row, dead[rid],
                                                  slots[rid] if by_slot else None)
                evolution += bonus
            else:
                # Read historical reports only under their original score definition.
                require('evolution' not in row and 'evolution_score' not in layout and 'evolution' not in cfg,
                        'missing evolution model')
                weights = cfg['weights'].get(rid, cfg['weights']['default']).copy()
            rules = rooms[rid]['native_birth_rules']
            breeds = goals[rid]['breeding'] and not (rules['breed_suppression'] or rules['prevent_kittens'])
            require(breeds == row['breeding_enabled'], 'breeding status')
            donors = report['donor_bottlenecks'].get(rid)
            if donors and donors['donors']:
                key = 'Comfort' if rules['comfort_multiplier_for_population'] < .5 else 'Stimulation'
                require(cfg['adapt_to_donors'] and donors['emphasis'] == key, 'donor weighting')
                weights[key] *= 2
            effective = base['Comfort'] - max(0, row['population'] - 4)
            require(isclose(effective, row['effective_comfort'], abs_tol=1e-7), 'population adjustment')
            value += weights['Comfort'] * min(10, effective)
            value += weights['Stimulation'] * base['Stimulation'] + weights['Health'] * base['Health']
            if model is None:
                value += sum(weights[k] * base[k] for k in ('Mutation', 'Evolution'))
                if breeds:
                    value += sum(cfg.get(f'mutation_{n}', 0) for n in (10, 50) if base['Mutation'] >= n)
            if breeds and row['exempt'] and row['population'] >= 2:
                headroom = cfg.get('exemption_headroom', 0)
                cramped = headroom and goals[rid]['capacity'] - row['population'] < headroom
                exemptions += cfg['exemption_value'] * (-1 if cramped else 1)
        if model is not None:
            require(isclose(evolution, layout['evolution_score'], abs_tol=1e-8), 'evolution score mismatch')
            value += evolution
        value += cfg['appeal_weight'] * min(layout['appeal'], cfg['appeal_target'])
        value += cfg['food_weight'] * min(layout['food_capacity'], cfg['food_target'])
        cost = len(layout['changes']) * cfg['change_cost']
        require(isclose(value, layout['attribute_value'], abs_tol=1e-7) and
                isclose(exemptions, layout['exemption_score'], abs_tol=1e-7) and
                isclose(cost, layout['change_cost'], abs_tol=1e-7) and
                isclose(value + exemptions + layout['set_score'] - cost, layout['utility'], abs_tol=1e-7),
                'attribute or utility mismatch')
        return value

    for name, layout in report['search'].items():
        require(all(r['population'] == original_counts[rid] for rid, r in layout['rooms'].items()),
                'furniture-only search changed occupancy')
        score(layout)
        check = checks[name]
        if not check['passed']:
            require(check['reason'] and check['failed_step'] > 0, 'unexplained sequence failure')
            continue
        cap = minimum = snapshot['food_capacity']
        appeal = snapshot['global_appeal']
        changes = layout['changes']
        storage = layout.get('store_order', [c['instance_id'] for c in changes if c['from']])
        expected = [('StoreFurniture', fid, objects[fid]['room_id'], objects[fid]['live_position_xy']) for fid in storage]
        expected += [('PlaceFurniture', c['instance_id'], c['to'], c['to_xy']) for c in changes if c['to']]
        require(len(expected) == len(check['steps']), 'incomplete sequence')
        stats = {rid: r['base_attributes'].copy() for rid, r in rooms.items()}
        for step, (kind, fid, rid, xy) in zip(check['steps'], expected):
            require(step['action'] == dict(kind=kind, subject_id=fid, room_id=rid, xy=xy), 'unexpected step')
            item = objects[fid]
            require(goals[rid]['role'] != 'manual' and not item['locked'] and fid not in cfg.get('locked_ids', []),
                    'manual or locked step')
            sign = -1 if kind == 'StoreFurniture' else 1
            for attr in SLOTS:
                stats[rid][attr] += sign * item['attributes'][attr]
            cap += sign * item['attributes']['FoodStorage']
            appeal += sign * item['attributes']['Appeal']
            minimum = min(minimum, cap)
            require(cap >= snapshot['food'] and isclose(cap, step['food_capacity']) and
                    isclose(appeal, step['appeal'], abs_tol=1e-7), 'unsafe intermediate totals')
        require(all(isclose(stats[rid][k], row['base'][k], abs_tol=1e-7)
                    for rid, row in layout['rooms'].items() for k in SLOTS), 'sequence room totals')
        stored = snapshot['food_capacity'] - sum(objects[fid]['attributes']['FoodStorage'] for fid in storage)
        require(isclose(stored, layout['capacity_after_storage']) and isclose(minimum, check['minimum_food_capacity'])
                and isclose(cap, layout['food_capacity']) and isclose(appeal, layout['appeal'], abs_tol=1e-7),
                'sequence final totals')
    original = score(report['search']['original'])
    greedy = score(report['search']['greedy'])
    floor = max(original, greedy) if checks['greedy']['passed'] else original
    seen = set()
    source = {cat['id']: cat['room_id'] for cat in snapshot['cats'] if not cat['stray']}
    for key, candidate in report['candidates'].items():
        layout = candidate['furniture']
        method = candidate['furniture_strategy']
        generated = report['search'][method]
        require(layout['changes'] == generated['changes'] and layout['rooms'].keys() == rooms.keys(),
                'candidate differs from reviewed sequence')
        assigned = source.copy()
        for action in candidate['cat_moves']:
            cid = action['subject_id']
            require(assigned[cid] == action['source_room'], 'wrong candidate move source')
            assigned[cid] = action['target_room']
        counts = Counter(assigned.values())
        for rid, row in layout['rooms'].items():
            initial = generated['rooms'][rid]
            require(row['base'] == initial['base'] and row['exempt'] == initial['exempt'] and
                    row['population'] == counts[rid], 'candidate population or projection')
        positions = tuple(sorted((c['instance_id'], c['to'], tuple(c['to_xy'] or ())) for c in layout['changes']))
        signature = positions, tuple(sorted(assigned.items())), checks[method]['passed']
        require(signature not in seen, 'duplicate joint layout')
        seen.add(signature)
        value = score(layout, assigned)
        if key != 'original':
            screen = candidate['screen']
            require(isclose(screen['attribute_margin'], value - floor, abs_tol=1e-7) and
                    screen['accepted'] == (not screen['reasons']), 'unexplained screening result')
            if screen['accepted']:
                require(value >= floor - 1e-9 and checks[candidate['furniture_strategy']]['passed'], 'unsafe promotion')
    selected = report['selected']
    final = report['candidates'][selected]['furniture']['attribute_value']  # checked above against assigned positions
    require(all(isclose(ranking[k], v, abs_tol=1e-7) for k, v in
                [('original', original), ('greedy', greedy), ('required', floor), ('selected', final)])
            and ranking['fallback'] == (selected == 'original')
            and ranking['meets_floor'] == (final >= floor - 1e-9)
            and ranking['independent_confirmation'] == (selected != 'original')
            and (selected == 'original' or ranking['meets_floor']), 'invalid comparison')


def verify(snapshot, planner, report):
    require(report['game_writes'] is False and report['execution_eligible'] is False
            and report['preview']['native_placement_verified'] is False, 'invalid scope')
    for key in ('source', 'save_id', 'day', 'state_version', 'game_build_id'):
        require(snapshot[key] == report[key], 'stale ' + key)
    require(report.get('planner', planner) == planner, 'planner mismatch')
    objects = {a['instance_id']: a for a in snapshot['furniture']}
    require(len(objects) == len(snapshot['furniture']), 'duplicate inventory')
    rooms = {r['id']: r for r in snapshot['rooms']}
    managed = {r['id']: r for r in planner['rooms'] if r['role'] != 'manual'}
    cfg = report['settings']
    selected = report['candidates'][report['selected']]
    if 'attribute_comparison' in report or 'sequence_checks' in report:
        verify_decision(snapshot, planner, report, objects, rooms)
    if 'population' in cfg:
        verify_population(report, snapshot, planner)
    for arrangement in report['search'].values():
        if arrangement.get('packing') == 'free':
            verify_packing(objects, rooms, managed, cfg, arrangement)
    free = selected['furniture'].get('packing') == 'free'
    if free:
        verify_packing(objects, rooms, managed, cfg, selected['furniture'])
    changes = selected['furniture']['changes']
    require(set(rooms) == set(selected['furniture']['rooms']), 'incomplete room summary')
    require(report['selected'] != 'original' or (not changes and not selected['cat_moves']), 'bad fallback')
    preview = report['preview']
    require(preview['place_after_storage'] == [a for a in changes if a['to']]
            and preview['store_first'] == selected['furniture'].get('store_order', [a['instance_id'] for a in changes if a['from']])
            and preview['cat_moves_after_reobserve'] == selected['cat_moves'], 'preview mismatch')
    require(len(changes) <= cfg['max_changes'], 'too many furniture changes')
    require(len({a['instance_id'] for a in changes}) == len(changes), 'duplicate change')
    vacated = Counter(preview['store_first'])
    require(free or vacated == Counter(a['replaces'] for a in changes if a['to']), 'missing or reused slot')
    stats = {rid: r['base_attributes'].copy() for rid, r in rooms.items()}
    exemptions = Counter()
    for a in changes:
        item = objects[a['instance_id']]
        require(item['locked'] is False and item['instance_id'] not in cfg.get('locked_ids', [])
                and a['from'] == item['room_id'], 'locked or stale item')
        require(free or 'set' not in {e['key'] for e in item['special_effect_definitions']['entries']}, 'set item')
        if a['to'] and not free:
            other = objects[a['replaces']]
            require(other['room_id'] == a['to'] and
                    mask(item, a['to_xy']) == mask(other, other['live_position_xy']), 'mask mismatch')
            g = rooms[a['to']]['geometry']
            for x, y, z in mask(item, a['to_xy']):
                if z == 4:
                    continue
                require(0 <= x < g['grid_width'] and 0 <= y < g['grid_height'], 'outside grid')
                require(g['collision_cells_raw'][y*g['grid_width'] + x] == (2 if z == 3 else z), 'blocked')
        for rid, sign in ((a['from'], -1), (a['to'], 1)):
            if not rid:
                continue
            require(rid in managed, 'manual room')
            for attribute in SLOTS:
                stats[rid][attribute] += sign * item['attributes'][attribute]
            for effect in item['special_effects']:
                require(effect == {'id': 'RemoveKittenLimit', 'value': 1}, 'unmodeled effect')
                exemptions[rid] += sign
    population = Counter(a['room_id'] for a in snapshot['cats'] if not a['stray'])
    cats = {a['id']: a for a in snapshot['cats']}
    moved = set()
    pinned = set(report.get('policy', {}).get('protected_ids', []))
    tracked = snapshot.get('runtime_task_tracking', {})
    safe = set(planner.get('safe_ids', [])) | set(planner.get('task_ids', []))
    safe.update(c['id'] for c in snapshot['cats'] if c.get('injured') or c.get('is_kitten'))
    if tracked.get('in_scope'):
        safe.update(tracked['protected_ids'])
    for action in selected['cat_moves']:
        cat = cats[action['subject_id']]
        src, dst = action['source_room'], action['target_room']
        require(cat['alive'] and not cat['stray'] and not cat['user_protected'] and not cat['in_adventure_box']
                and cat['id'] not in moved and src == cat['room_id'] and src in managed and dst in managed,
                'invalid cat move')
        require(cat['id'] not in pinned and (cat['id'] not in safe or managed[dst]['safe']), 'cat protection')
        moved.add(cat['id'])
        population[src] -= 1
        population[dst] += 1
        require(population[dst] <= managed[dst]['capacity'], 'cat capacity')
    result = selected['furniture']
    for rid, row in result['rooms'].items():
        require(row['population'] == population[rid] and all(isclose(row['base'][k], stats[rid][k])
                for k in SLOTS), 'room totals')
        require(isclose(row['effective_comfort'], stats[rid]['Comfort'] - max(0, population[rid]-4)),
                'comfort penalty')
        require(row['exempt'] == rooms[rid]['native_birth_rules']['remove_kitten_limit'] + exemptions[rid],
                'exemption mismatch')
    require(sum(max(0, n) for n in exemptions.values()) <= cfg.get('max_new_exemptions', 64), 'exemption budget')
    require(isclose(result['appeal'], sum(r['Appeal'] for r in stats.values())) and
            isclose(result['food_capacity'], 100 + sum(r['FoodStorage'] for r in stats.values())), 'global totals')
    require(result['food_capacity'] >= max(cfg['food_min'], snapshot['food'])
            and result['appeal'] >= cfg['appeal_min'], 'global constraints')
    if report['selected'] != 'original':
        require(report['screened'] == report['selected'] and
                report['confirmation']['seed'] != report['mc']['seed'], 'wrong comparison')
        require(report['mc']['uses_projected_rooms'] is True, 'missing room model')
        for row in (selected['screen'], report['confirmation']):
            require(row['accepted'] and row['net'] > 0 and row['stock_lower'] >= -1e-9 and
                    row['coverage_lower'] >= -1e-9 and row['retained_mean_upper'] <= cfg.get('max_mean_retained', 512),
                    'unconfirmed gain')
    metrics = report['mc']['layouts'][report['selected']]
    return dict(day=snapshot['day'], selected=report['selected'], furniture=len(changes), cats=len(moved),
                appeal=result['appeal'], food=result['food_capacity'], exemptions=dict(exemptions),
                retained=metrics['retained_offspring']['mean'], confirmation={k: v for k, v in (report['confirmation'] or {}).items() if k != 'population'})


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ('snapshot', 'planner', 'report'):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    def read(path):
        return json.loads(path.read_text(encoding='utf-8-sig'))
    print(json.dumps(verify(read(args.snapshot), read(args.planner), read(args.report))))
