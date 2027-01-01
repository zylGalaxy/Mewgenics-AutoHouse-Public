"""Verify target-bound instruction checks and RTTI without starting the game."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys


def audit_box(read, base, target):
    """Build-specific evidence, deliberately separate from enabled management APIs."""
    if str(target['game_build_id']) != '27561992':
        raise ValueError('Recheck ButchBox after a build change')
    table = target['native_vtables']['ButchBox']
    slots = {0x50: 0xB3400, 0x58: 0xB3610, 0xE0: 0xB3750, 0xF8: 0xB3940, 0x100: 0xB45A0}
    for offset, expected in slots.items():
        if struct.unpack('<Q', read(table + offset, 8))[0] != base + expected:
            raise ValueError(f'ButchBox virtual slot changed at +{offset:x}')
    calls = {0xB35B6: 0x2F5B00, 0xB399F: 0xB3840, 0x2F5B5F: 0x2F5BF0, 0x209D66: 0x2F5BF0}
    for site, expected in calls.items():
        opcode, delta = struct.unpack('<Bi', read(site, 5))
        if opcode != 0xe8 or site + 5 + delta != expected:
            raise ValueError(f'ButchBox call changed at {site:x}')
    if target['native_rvas']['expedition_eligible'] != calls[0xB399F]:
        raise ValueError('Unexpected eligibility predicate')
    checks = {
        0xB35B0: '488bd7498bce', 0x2F5B3D: 'ff90f800000084c0', 0x2F5BD7: '4889bee8000000',
        0xB3968: '80b9f000000000', 0xB3BC2: '498b8500010000', 0xB3722: '4883fb04',
        0xB3BD3: '488338007525', 0xB3C05: '48837908007549', 0xB3C5C: '48837810007557',
        0xB3CC6: '4883781800754d', 0xB3D1A: '85ff750732dbe928020000', 0xB3DB0: '498b8d000100004c893cf9',
        0x2F5C03: 'ff900001000084c0', 0x2F5C3C: '49890aff4b6c', 0x209D6F: '4c89a0e8000000',
        0xB45A0: '488b81000100004533c9', 0xB45AF: '4c8908', 0xB45BF: '4c894808',
        0xB45D0: '4c894810', 0xB45E1: '4c894818'}
    for address, encoded in checks.items():
        expected = bytes.fromhex(encoded)
        if read(address, len(expected)) != expected:
            raise ValueError(f'ButchBox instruction changed at {address:x}')
    return dict(virtual_slots=slots, calls=calls, sites=list(checks), slot_count=4,
                live_verified=False, transfer_enabled=False)


def audit_house_card(read, base, target):
    """Check the game's own click and card-switch call sites on the supported build."""
    methods = target['native_rvas']
    tables = target['native_vtables']
    calls = {0x209867: 'house_card_drawer', 0x209A41: 'house_card_target',
             0x209C9F: 'open_house_card', 0xF1011: 'open_house_card'}
    for site, name in calls.items():
        op, delta = struct.unpack('<Bi', read(site, 5))
        if op != 0xe8 or site + 5 + delta != methods[name]:
            raise ValueError(f'Unexpected card call at {site:x}')
    for owner, method in [('HouseCatClickManager', 0x2097E0), ('CatStatsDrawer', 0xF0610)]:
        if struct.unpack('<Q', read(tables[owner] + 0x50, 8))[0] != base + method:
            raise ValueError(f'Unexpected update method for {owner}')
    offset = target['native_offsets']['drawer_card_target']
    if offset != 0x78 or read(0xF112A, 4) != bytes.fromhex('4c897778'):
        raise ValueError('Unexpected selected card field')
    return dict(calls=calls, selected_offset=offset)


def audit(executable, root, furniture=False):
    sys.path.insert(0, str(root / 'third_party/mewgenics-ui-api/re_tools'))
    from update_mew_ui_api_offsets import PeImage
    name = 'furniture-27561992.json' if furniture else 'runtime-target.json'
    target = json.loads((root / 'config' / name).read_text(encoding='utf-8'))
    image = PeImage(executable)
    digest = hashlib.sha256(image.data).hexdigest()
    if digest != target['executable_sha256']:
        raise ValueError('Executable does not match the target adapter')
    def read(rva, length):
        offset, section = image.rva_to_file_offset(rva)
        if offset + length > section.raw_pointer + section.raw_size:
            raise ValueError('Target check has no complete file-backed bytes')
        return image.data[offset:offset + length]
    checks = []
    for group in ('native_read_checks', 'native_management_checks', 'native_observation_checks', 'native_save_checks'):
        for entry in target[group]:
            expected = bytes.fromhex(entry['bytes'])
            if not expected or read(entry['rva'], len(expected)) != expected:
                raise ValueError(f'{group}: instruction mismatch at {entry["rva"]:x}')
            checks.append({'kind': group, 'rva': entry['rva'], 'matches': True})
    nt = struct.unpack_from('<I', image.data, 0x3c)[0]
    base = struct.unpack_from('<Q', image.data, nt + 24 + 24)[0]
    vtables = target['native_vtables']
    for name, rva in vtables.items():
        col = struct.unpack('<Q', read(rva - 8, 8))[0] - base
        signature, offset, _, descriptor = struct.unpack('<IIII', read(col, 16))
        expected = ('.?AV' + name + '@glaiel@@\0').encode('ascii')
        if (signature != 1 or offset != 0 or struct.unpack('<I', read(col + 20, 4))[0] != col
                or read(descriptor + 16, len(expected)) != expected):
            raise ValueError(f'RTTI identity mismatch: {name}')
        first = struct.unpack('<Q', read(rva, 8))[0] - base
        if image.rva_to_file_offset(first)[1].name != '.text':
            raise ValueError(f'RTTI virtual table does not begin with game code: {name}')
    effect_slot = vtables['FurnitureGrid'] + target['native_offsets']['room_effects_vtable_slot']
    effect_query = struct.unpack('<Q', read(effect_slot, 8))[0] - base
    if effect_query != target['native_rvas']['refresh_room_effects']:
        raise ValueError('FurnitureGrid effects virtual slot differs from the build-bound query')
    checked_entries = {entry['rva'] for entry in checks}
    for name, rva in target['native_rvas'].items():
        if not name.endswith('_slot') and rva not in checked_entries:
            raise ValueError(f'Native callable has no entry signature: {name}')
    if furniture:
        for site, expected in target['calls']:
            opcode, delta = struct.unpack('<Bi', read(site, 5))
            if opcode != 0xe8 or site + 5 + delta != expected:
                raise ValueError(f'Changed furniture call at {site:x}')
        if 0x2faf57 + struct.unpack('<i', read(0x2faf53, 4))[0] != target['native_rvas']['inventory_slot']:
            raise ValueError('Inventory lookup changed')
        if struct.unpack('<d', read(0x1330c58, 8))[0] != 12 or struct.unpack('<d', read(0x1174a50, 8))[0] != .5:
            raise ValueError('Furniture anchor changed')
    return {'schema_version': 1, 'game_build_id': target['game_build_id'],
            'expedition_box': None if furniture else audit_box(read, base, target),
            'house_card': None if furniture else audit_house_card(read, base, target),
            'scope': 'furniture_only' if furniture else 'runtime', 'checked_calls': target.get('calls', []),
            'executable_sha256': digest, 'instruction_checks': checks, 'rtti_vtables': vtables,
            'furniture_grid_effects_vtable_slot': {'rva': effect_slot, 'target_rva': effect_query},
            'static_checks_passed': True, 'live_semantics_verified': False}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--exe', type=Path, required=True)
    parser.add_argument('--furniture-only', action='store_true', help='Audit isolated M5 binding only')
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    if args.output and args.output.exists():
        parser.error('Choose a new report path')
    result = audit(args.exe, Path(__file__).resolve().parents[1], args.furniture_only)
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    if result["expedition_box"]:
        box = result["expedition_box"]
        print(f"ButchBox static checks: {len(box['sites'])} sites, {len(box['virtual_slots'])} virtual slots, "
              f"{len(box['calls'])} direct calls, transfers disabled")
    print(f"{result['scope']} static checks: {len(result['instruction_checks'])} sites, {len(result['rtti_vtables'])} RTTI identities, {len(result['checked_calls'])} calls, live semantics pending")
