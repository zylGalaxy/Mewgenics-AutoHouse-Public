"""Build a target-specific MewUI copy without modifying the locked dependency."""
import argparse
import hashlib
import json
from pathlib import Path
import re


def write_changed(path, data):
    if not path.exists() or path.read_bytes() != data:
        path.write_bytes(data)


def prepare(root, output):
    target = json.loads((root / 'config/runtime-target.json').read_text(encoding='utf-8'))
    upstream = root / 'third_party/mewgenics-ui-api'
    for name, digest in target['mewui_upstream_files'].items():
        if hashlib.sha256((upstream / name).read_bytes()).hexdigest() != digest:
            raise ValueError(f'Locked MewUI source changed: {name}')
    header = (upstream / 'src/native/mew_ui_api.h').read_text(encoding='utf-8')
    symbols = set(re.findall(r'^#define\s+(MEW_(?:RVA|OFF|SIZE)_\w+)\s+', header, re.M))
    if symbols != set(target['mewui_values']):
        raise ValueError('Target adapter does not cover every MewUI define')
    for name, value in target['mewui_values'].items():
        if type(value) is not int or value < 0:
            raise ValueError(f'Invalid target value: {name}')
        header, count = re.subn(r'(^#define\s+' + re.escape(name) + r'\s+)(0x[0-9A-Fa-f]+|\d+)',
                                lambda m: m[1] + hex(value), header, flags=re.M)
        if count != 1:
            raise ValueError(f'Ambiguous target define: {name}')
    signatures = json.loads((upstream / 're_tools/mew_ui_api_signatures.json').read_text(encoding='utf-8'))
    for name, override in target['mewui_signature_overrides'].items():
        if name not in symbols:
            raise ValueError(f'Unknown signature override: {name}')
        signatures['symbols'][name].update(override)
    output.mkdir(parents=True, exist_ok=True)
    write_changed(output / 'mew_ui_api.h', header.encode('utf-8'))
    for name in ('mew_ui_api.c', 'mewjector.h'):
        write_changed(output / name, (upstream / 'src/native' / name).read_bytes())
    write_changed(output / 'signatures.json', (json.dumps(signatures, indent=2) + '\n').encode('utf-8'))
    native = '#pragma once\n#include <map>\n#include <vector>\n#include <cstdint>\nnamespace autohouse::target {\n'
    native += f'inline constexpr auto sha256 = "{target["executable_sha256"]}";\n'
    native += f'inline constexpr auto build = "{target["game_build_id"]}";\n'
    for group, namespace in [('native_rvas', 'rva'), ('native_offsets', 'offset'), ('native_vtables', 'vtable')]:
        native += f'namespace {namespace} {{\n'
        for name, value in target[group].items():
            if not re.fullmatch(r'[A-Za-z_][A-Za-z_0-9]*', name) or type(value) is not int or value <= 0:
                raise ValueError(f'Invalid native layout constant: {group}.{name}')
            native += f'inline constexpr std::uintptr_t {name} = {value:#x};\n'
        if group == 'native_rvas':
            native += f'inline constexpr std::uintptr_t director_slot = {target["mewui_values"]["MEW_RVA_MEWDIRECTOR_SINGLETON"]:#x};\n'
        native += '}\n'
    for field in ('native_read_checks', 'native_management_checks', 'native_observation_checks', 'native_save_checks'):
        native += f'inline const std::map<std::uintptr_t, std::vector<std::uint8_t>> {field}' + '{\n'
        for check in target[field]:
            native += '{' + hex(check['rva']) + ', {' + ','.join(hex(b) for b in bytes.fromhex(check['bytes'])) + '}},\n'
        native += '};\n'
    native += '}\n'
    write_changed(output / 'runtime_target.h', native.encode('utf-8'))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    prepare(Path(__file__).resolve().parents[1], args.output)
