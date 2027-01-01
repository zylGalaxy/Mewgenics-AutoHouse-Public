"""Compile locally extracted GON/CSV into AutoHouse's static catalog.

This parser is independent project code. Expressions remain strings; ordered
object entries preserve repeated effect keys. It does not execute game effects.
"""
import argparse
import csv
import hashlib
import io
import json
from pathlib import Path, PurePosixPath
import re
import struct


def parse_furniture_geometry(raw):
    """Version-1 furniture_info.data; verified against target reader 2EC250.

    IDs are u64-length ASCII, followed by an uninterpreted u32 and a 24x24
    byte grid. Cell values are preserved; this does not invent placement rules.
    """
    offset = 0

    def read(fmt):
        nonlocal offset
        size = struct.calcsize(fmt)
        if size > len(raw) - offset:
            raise ValueError('Truncated furniture geometry')
        value = struct.unpack_from(fmt, raw, offset)[0]
        offset += size
        return value

    if read('<I') != 1:
        raise ValueError('Unsupported furniture geometry version')
    count = read('<I')
    if count > 100000 or count > (len(raw) - offset) // 588:
        raise ValueError('Invalid furniture geometry count')
    result = {}
    for _ in range(count):
        length = read('<Q')
        if not 0 < length <= 65536 or length > len(raw) - offset:
            raise ValueError('Invalid furniture geometry ID length')
        identifier = raw[offset:offset + length].decode('ascii')
        offset += length
        if any(ord(c) < 32 or ord(c) > 126 for c in identifier) or identifier in result:
            raise ValueError('Invalid or duplicate furniture geometry ID')
        code = read('<I')
        if len(raw) - offset < 576:
            raise ValueError('Truncated furniture geometry grid')
        result[identifier] = {'grid_width': 24, 'grid_height': 24, 'code_raw': code,
                              'anchor': [12, 12], 'cell_sample_offset': [0.5, 0.5],
                              'collision_cells_raw': list(raw[offset:offset + 576])}
        offset += 576
    if offset != len(raw):
        raise ValueError('Unexpected furniture geometry trailing bytes')
    return result


class GonObject(list):
    def get(self, key, default=None):
        return next((v for k, v in reversed(self) if k == key), default)


TOKEN = re.compile(r'\s+|//[^\n]*|/\*[\s\S]*?\*/|"(?:\\.|[^"\\])*"|[{}\[\],]|(?:(?!//|/\*)[^\s{}\[\],"])+')


def parse_gon(text):
    tokens = []
    offset = 0
    while offset < len(text):
        if text.startswith('/*', offset) and text.find('*/', offset + 2) < 0:
            raise ValueError('Unclosed GON comment')
        match = TOKEN.match(text, offset)
        if not match:
            raise ValueError(f'Invalid GON text at offset {offset}')
        token = match.group()
        offset = match.end()
        if not token.isspace() and not token.startswith(('//', '/*')):
            tokens.append(token)
    index = 0

    def atom(token):
        if token.startswith('"'):
            # GON text uses literal backslashes as well as escaped quotes.
            return token[1:-1].replace('\\"', '"').replace('\\\\', '\\')
        return token

    def value():
        nonlocal index
        if index >= len(tokens):
            raise ValueError('Missing GON value')
        token = tokens[index]
        index += 1
        if token == '{':
            return obj('}')
        if token == '[':
            result = []
            while index < len(tokens) and tokens[index] != ']':
                if tokens[index] == ',':
                    index += 1
                else:
                    result.append(value())
            if index == len(tokens):
                raise ValueError('Unclosed GON array')
            index += 1
            return result
        if token in ('}', ']', ','):
            raise ValueError(f'Unexpected GON token {token} at token {index}')
        return atom(token)

    def obj(end=None):
        nonlocal index
        result = GonObject()
        while index < len(tokens) and tokens[index] != end:
            if tokens[index] == ',':
                index += 1
                continue
            key = value()
            if not isinstance(key, str):
                raise ValueError('GON key must be a string')
            result.append((key, value()))
        if end:
            if index == len(tokens):
                raise ValueError('Unclosed GON object')
            index += 1
        return result

    return obj()


def encode(value):
    if isinstance(value, GonObject):
        return {'entries': [{'key': k, 'value': encode(v)} for k, v in value]}
    if isinstance(value, list):
        return [encode(v) for v in value]
    return value


def build_catalog(root, build_id):
    if not build_id or not isinstance(build_id, str):
        raise ValueError('A nonempty target build ID is required')
    root = root.resolve()
    manifest = json.loads((root / 'manifest.json').read_text(encoding='utf-8'))
    if manifest.get('schema_version') != 1:
        raise ValueError('Unsupported resource manifest schema')
    resources = {}
    for entry in manifest['resources']:
        name = entry['path']
        path = PurePosixPath(name)
        if (not name.startswith('data/') or path.is_absolute() or '..' in path.parts
                or '\\' in name or ':' in name or name in resources):
            raise ValueError(f'Unsafe or duplicate resource manifest path: {name}')
        resources[name] = entry
    used = {}

    def read_resource_bytes(path):
        name = path.relative_to(root).as_posix()
        if not path.resolve().is_relative_to(root):
            raise ValueError(f'Resource escapes extraction directory: {name}')
        entry = resources.get(name)
        if entry is None:
            raise ValueError(f'Resource missing from extraction manifest: {name}')
        raw = path.read_bytes()
        digest = hashlib.sha256(raw).hexdigest()
        if len(raw) != entry['size_bytes'] or digest != entry['sha256']:
            raise ValueError(f'Resource differs from extraction manifest: {name}')
        used[name] = digest
        return raw

    def read_resource(path):
        return read_resource_bytes(path).decode('utf-8-sig')

    data = root / 'data'
    strings = {}
    # Beta DLC definitions use a separate localization table. Read every
    # manifest-bound table and reject conflicting nonempty translations.
    for name in sorted(n for n in resources if n.startswith('data/text/') and n.endswith('.csv')):
        with io.StringIO(read_resource(root / name), newline='') as stream:
            reader = csv.DictReader(stream)
            if not reader.fieldnames or 'KEY' not in reader.fieldnames:
                continue
            for row in reader:
                key = row.get('KEY', '')
                if not key or key.startswith('//'):
                    continue
                values = strings.setdefault(key, {})
                for lang in ('en', 'zh-cn'):
                    value = row.get(lang) or (row.get('zh') if lang == 'zh-cn' else '') or ''
                    if value and values.get(lang) and values[lang] != value:
                        raise ValueError(f'Conflicting localization for {key}/{lang}: {name}')
                    if value:
                        values[lang] = value

    categories = {name: {} for name in ('mutations', 'abilities', 'passives', 'disorders',
                                       'items', 'sets', 'furniture', 'rooms', 'ability_templates', 'injuries')}
    definitions = {}

    def add(category, identifier, definition, path, **extra):
        if not isinstance(definition, GonObject):
            return
        if identifier in categories[category]:
            raise ValueError(f'Duplicate {category} ID {identifier}: {path}')
        entry = {'id': identifier, 'source': path.relative_to(root).as_posix(),
                 'definition': encode(definition), **extra}
        categories[category][identifier] = entry
        definitions[category, identifier] = definition

    def category_paths(category):
        expected = {root / name for name in resources
                    if PurePosixPath(name).parent == PurePosixPath('data') / category and name.endswith('.gon')}
        return sorted(expected | set((data / category).glob('*.gon')))

    for category in ('abilities', 'passives', 'items', 'ability_templates'):
        for path in category_paths(category):
            for identifier, definition in parse_gon(read_resource(path)):
                target = 'disorders' if path.stem == 'disorders' else category
                add(target, identifier, definition, path)
    for category, filename in (('furniture', 'furniture_effects.gon'), ('sets', 'item_setbonuses.gon')):
        path = data / filename
        for identifier, definition in parse_gon(read_resource(path)):
            add(category, identifier, definition, path)
    for path in category_paths('mutations'):
        for slot, parts in parse_gon(read_resource(path)):
            for part, definition in parts:
                add('mutations', f'{slot}:{part}', definition, path, slot=slot, part_id=part)
    path = data / 'house.gon'
    house = parse_gon(read_resource(path))
    for identifier, definition in house.get('rooms', GonObject()):
        add('rooms', identifier, definition, path)
    if 'data/injuries.gon' in resources:
        path = data / 'injuries.gon'
        for identifier, definition in parse_gon(read_resource(path)):
            add('injuries', identifier, definition, path, native_index=int(definition.get('id', '-1')))

    geometry_name = 'data/furniture_info.data'
    furniture_geometry = (parse_furniture_geometry(read_resource_bytes(root / geometry_name))
                          if geometry_name in resources else {})
    unassociated_geometry = {}
    for identifier, shape in furniture_geometry.items():
        value = {**shape, 'source': geometry_name}
        if identifier not in categories['furniture']:
            unassociated_geometry[identifier] = value
        else:
            categories['furniture'][identifier]['geometry'] = value

    def localized(key):
        values = strings.get(key, {})
        english = values.get('en') or key
        return {'key': key, 'en': english, 'zh-cn': values.get('zh-cn') or english}

    def metadata(category, identifier, chain=()):
        if identifier in chain:
            raise ValueError(f'Cyclic metadata inheritance: {chain + (identifier,)}')
        definition = definitions[category, identifier]
        result = {}
        parent = definition.get('variant_of')
        if parent:
            if (category, parent) not in definitions:
                raise ValueError(f'Missing {category} variant_of target: {parent}')
            result.update(metadata(category, parent, chain + (identifier,)))
        meta = definition.get('meta', GonObject())
        for field in ('name', 'desc', 'class'):
            v = meta.get(field, definition.get(field))
            if isinstance(v, str):
                result[field] = v
        return result

    for category, entries in categories.items():
        for identifier, entry in entries.items():
            definition = definitions[category, identifier]
            meta = metadata(category, identifier)
            entry['name'] = localized(meta.get('name', identifier))
            if category == 'injuries':
                entry['name'] = localized(definition.get('text', identifier))
            entry['description'] = localized(meta.get('desc', ''))
            entry['class_id'] = meta.get('class')
            entry['references'] = {k: definition.get(k) for k in ('template', 'variant_of', 'set') if definition.get(k)}
            if category == 'mutations':
                entry['tags'] = [value for key, value in definition if key == 'tag' and isinstance(value, str)]
                entry['birth_defect'] = 'birth_defect' in entry['tags']
            if category == 'furniture':
                entry['declared_attributes'] = {k: definition.get(k) for k in (
                    'Comfort', 'Appeal', 'Health', 'Stimulation', 'Mutation', 'Evolution', 'FoodStorage')
                    if definition.get(k) is not None}
                entry['declared_special_effects'] = {k: definition.get(k) for k in ('RemoveKittenLimit',)
                                                     if definition.get(k) is not None}
                entry['special_effect_semantics_verified'] = False
            if category == 'rooms':
                entry['saved_room_id'] = definition.get('id', identifier)
                entry['declared_geometry'] = {k: encode(definition.get(k)) for k in (
                    'width', 'height', 'extra_bound_planes', 'built_in_collision') if definition.get(k) is not None}
            if category in ('passives', 'disorders'):
                entry['tiers'] = {k: {'description': localized(v.get('desc', meta.get('desc', ''))),
                                      'definition': encode(v)}
                                  for k, v in definition if k.isdigit() and isinstance(v, GonObject)}
            if category == 'sets':
                entry['pieces_required'] = definition.get('pieces_required')
                def belongs(item_id):
                    memberships = definitions['items', item_id].get('set', [])
                    if isinstance(memberships, str): memberships = [memberships]
                    return identifier in memberships or '*' in memberships
                entry['members'] = [i for i in categories['items'] if belongs(i)]

    # Display-only index from the same hashed text tables. Existing catalog
    # bindings and saved policies do not depend on this convenience lookup.
    class_names = {key[len('CAT_CLASS_'):-len('_NAME')]: localized(key) for key in strings
                   if key.startswith('CAT_CLASS_') and key.endswith('_NAME')}
    content_hash = hashlib.sha256(json.dumps({'resources': used, 'categories': categories},
                                            sort_keys=True, ensure_ascii=False).encode('utf-8')).hexdigest()
    return {'schema_version': 1, 'catalog_version': f'{build_id}:{content_hash}', 'game_build_id': build_id,
            'source_kind': 'local_game_resources', 'categories': categories,
            'class_names': class_names,
            'source': {'index_sha256': manifest['index_sha256'], 'resources_sha256': used,
                       'build_binding': 'caller_supplied_target_not_inferred_from_resources'},
            'counts': {k: len(v) for k, v in categories.items()},
            'unassociated_furniture_geometry': unassociated_geometry,
            'complete': False, 'limitations': ['Raw effects and expressions are preserved, not executed.',
                'Only explicit variant_of metadata is inherited; no simulated engine effect merge.',
                'Normal body parts without effect definitions are not in this export.'] +
                ([] if all('geometry' in e for e in categories['furniture'].values()) else
                 ['Furniture geometry is absent or incomplete in the extracted resources.']) +
                (['Geometry without an effect definition is preserved separately, not treated as owned furniture.']
                 if unassociated_geometry else [])}


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--resources', type=Path, required=True)
    parser.add_argument('--build-id', required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if args.output.exists() or args.output.resolve().is_relative_to(args.resources.resolve()):
        parser.error('Choose a new output file outside the extracted resources')
    catalog = build_catalog(args.resources, args.build_id)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(catalog, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(catalog['counts']))
