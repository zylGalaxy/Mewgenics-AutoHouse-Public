"""Compare furniture-only changes in live or closed-save exports. Never sends actions."""
import argparse
import json
from math import isclose
from pathlib import Path


def check(ok, message):
    if not ok:
        raise ValueError(message)


def index(rows, key):
    result = {item[key]: item for item in rows}
    check(len(result) == len(rows), f'duplicate {key}')
    return result


def layout(snapshot):
    disk = snapshot['snapshot_kind'] == 'saved_house_partial'
    result = {}
    for fid, item in index(snapshot['furniture'], 'instance_id').items():
        room = item['room_id'] or ''
        pos = (item['saved_position'][:2] if disk else item['live_position_xy']) if room else None
        result[fid] = (item['type_id'], room, pos)
    if not disk:
        check(sorted(snapshot['inventory_furniture_instance_ids']) ==
              sorted(k for k, (_, room, _) in result.items() if not room), 'inventory differs')
    return result


def verify(before, observed, report=None, count=None):
    disk = observed['snapshot_kind'] == 'saved_house_partial'
    check(before['snapshot_kind'] == 'live_house' and before['complete'], 'invalid baseline')
    check(before['day'] == observed['day'], 'wrong day')
    if disk:
        food, gold = (observed['properties'][k] for k in ('house_food', 'house_gold'))
    else:
        check(observed['snapshot_kind'] == 'live_house' and observed['complete'], 'not live')
        check(all(before[k] == observed[k] for k in ('game_build_id', 'save_id')), 'wrong save or build')
        food, gold = observed['food'], observed['coins']
    check((food, gold) == (before['food'], before['coins']), 'resources differ')

    def residents(snapshot):
        return {k: v['room_id'] or '' for k, v in index(snapshot['cats'], 'id').items()}

    check(residents(before) == residents(observed), 'resident rooms differ')
    expected = layout(before)
    appeal, capacity = before['global_appeal'], before['food_capacity']
    steps = []
    if report is not None:
        check(all(before[k] == report[k] for k in ('day', 'save_id', 'game_build_id')), 'wrong report')
        selected = report['candidates'][report['selected']]
        sequence = report['sequence_checks'][selected['furniture_strategy']]
        check(sequence['passed'], 'invalid sequence')
        steps = sequence['steps']
    n = len(steps) if count is None else count
    check(0 <= n <= len(steps), 'step out of range')
    for row in steps[:n]:
        action = row['action']
        fid = action['subject_id']
        kind, room, pos = expected[fid]
        target = action['room_id'], action['xy']
        if action['kind'] == 'StoreFurniture':
            check((room, pos) == target, f'{fid} source mismatch')
            expected[fid] = (kind, '', None)
        else:
            check(action['kind'] == 'PlaceFurniture' and not room, f'{fid} not in inventory')
            expected[fid] = (kind, *target)
        appeal, capacity = row['appeal'], row['food_capacity']
    actual = layout(observed)
    changed = sorted(k for k in actual.keys() | expected.keys() if actual.get(k) != expected.get(k))
    check(not changed, f'furniture mismatch {changed}')
    if not disk:
        check(isclose(observed['global_appeal'], appeal) and isclose(observed['food_capacity'], capacity),
              'global totals differ')
        if report is not None and n == len(steps):
            for room in observed['rooms']:
                projected = selected['furniture']['rooms'][room['id']]
                check(projected['exempt'] == room['native_birth_rules']['remove_kitten_limit'], 'exemption')
                for key, value in projected['base'].items():
                    check(isclose(value, room['base_attributes'][key], abs_tol=1e-7), f"{room['id']} {key}")
    return dict(day=before['day'], steps=n, furniture=len(actual), placed=sum(bool(r) for _, r, _ in actual.values()),
                cats=len(before['cats']), food=food, coins=gold, source=observed['snapshot_kind'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('before', type=Path)
    parser.add_argument('observed', type=Path)
    parser.add_argument('--report', type=Path)
    parser.add_argument('--steps', type=int)
    args = parser.parse_args()

    def read(path):
        return json.loads(path.read_text(encoding='utf-8-sig'))

    print(json.dumps(verify(read(args.before), read(args.observed), read(args.report) if args.report else None, args.steps)))
