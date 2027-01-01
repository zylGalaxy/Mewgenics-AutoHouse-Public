"""Generate a local data-mod from the user's game catalog; no bundled assets."""
import argparse
import csv
import json
import re
import hashlib
from pathlib import PurePosixPath
from pathlib import Path


STAT_LABELS = {
    'shield': ('Shield', '护盾'), 'divine_shield': ('Divine Shield', '神圣护盾'),
    'str': ('Strength', '力量'), 'dex': ('Dexterity', '敏捷'), 'con': ('Constitution', '体质'),
    'int': ('Intelligence', '智力'), 'spd': ('Speed', '速度'),
    'cha': ('Charisma', '魅力'), 'lck': ('Luck', '幸运'),
}


def localized(entry, field, lang):
    value = entry.get(field, {})
    text = value.get(lang) or value.get('en') or ''
    return '' if text == value.get('key') else text


def singleton_reduces_requirement(groups):
    definition = groups.get('disorders', {}).get('Singleton', {}).get('definition', {})
    for block in definition.get('entries', []):
        if block['key'] != 'passives' or not isinstance(block['value'], dict):
            continue
        for effect in block['value'].get('entries', []):
            if effect['key'] == 'EquipmentSetBonusBonus' and str(effect['value']).isdecimal():
                return int(effect['value']) > 0
    return False


def patch_descriptions(source, replacements):
    """Edit only direct item desc tokens; preserve all other source bytes/text.

    This is a token-span edit, not a reserialization of gameplay expressions.
    """
    token = re.compile(r'\s+|//[^\n]*|/\*[\s\S]*?\*/|"(?:\\.|[^"\\])*"|[{}\[\],]|(?:(?!//|/\*)[^\s{}\[\],"])+')
    tokens = [m for m in token.finditer(source) if not m.group().isspace() and not m.group().startswith(('//', '/*'))]
    depth, current, changes, found, has_desc = 0, None, [], set(), False
    for i, match in enumerate(tokens):
        word = match.group()
        if depth == 0 and i + 1 < len(tokens) and tokens[i + 1].group() == '{':
            current = word.strip('"')
            has_desc = False
        if word == '{':
            depth += 1
            if depth == 1 and current in replacements:
                found.add(current)
        elif word == '}':
            if depth == 1 and current in replacements and not has_desc:
                changes.append((match.start(), match.start(), '\n    desc ' + json.dumps(replacements[current]) + '\n'))
            depth -= 1
            if depth == 0:
                current = None
        elif depth == 1 and current in replacements and word == 'desc':
            has_desc = True
            value = tokens[i + 1]
            changes.append((value.start(), value.end(), json.dumps(replacements[current])))
    if found != set(replacements):
        raise ValueError(f'Items missing from their declared resource: {set(replacements) - found}')
    for start, end, value in sorted(changes, reverse=True): source = source[:start] + value + source[end:]
    return source


def generate(catalog, output, resources=None, localization=None, official_alias=False):
    if output.exists():
        raise ValueError('Choose a new output directory; existing generated mods are preserved')
    groups = catalog['categories']
    show_singleton = singleton_reduces_requirement(groups)
    source_csv = localization or (resources / 'data/text/combined.csv' if resources else None)
    fields, original_rows, strings = [], [], {}
    if source_csv:
        with source_csv.open(encoding='utf-8-sig', newline='') as stream:
            reader = csv.DictReader(stream)
            fields, original_rows = reader.fieldnames, list(reader)
        if not fields or 'KEY' not in fields or 'en' not in fields:
            raise ValueError('Localization requires KEY and en columns')
        if official_alias:
            if localization or "zh-cn" not in fields or "zh" in fields:
                raise ValueError("Language compatibility requires original official zh-cn resources")
            fields = [*fields, "zh"]
            for row in original_rows:
                row["zh"] = row["zh-cn"]
        strings = {row['KEY']: row for row in original_rows}
    def translated(entry, field, lang):
        key = entry.get(field, {}).get('key', '')
        row = strings.get(key, {})
        value = row.get('zh') if lang == 'zh-cn' and 'zh-cn' not in fields else row.get(lang)
        return (value if value and value != key else None) or localized(entry, field, lang)
    patches, rows, previews, replacements = {}, [], [], {}
    for identifier, item in groups['items'].items():
        set_ids = item.get('references', {}).get('set', [])
        if isinstance(set_ids, str): set_ids = [set_ids]
        set_ids = [s for s in set_ids if s in groups['sets']]
        if not set_ids:
            continue
        key = 'AUTOHOUSE_SETDISPLAY_' + identifier.upper() + '_' + hashlib.sha256(identifier.encode()).hexdigest()[:8] + '_DESC'
        translations = {}
        for lang in ('en', 'zh-cn'):
            def text(entry, field):
                return translated(entry, field, lang)
            sections = [text(item, 'description')]
            for set_id in set_ids:
                bonus = groups['sets'][set_id]
                # Rebuild membership from item references, including multi-set
                # items and the locally documented all-sets wildcard.
                member_ids = []
                for member_id, member in groups['items'].items():
                    memberships = member.get('references', {}).get('set', [])
                    if isinstance(memberships, str): memberships = [memberships]
                    if set_id in memberships or '*' in memberships: member_ids.append(member_id)
                members = ', '.join(text(groups['items'][i], 'name') for i in member_ids)
                prefix = '套装' if lang == 'zh-cn' else 'Set'
                required = '所需件数' if lang == 'zh-cn' else 'Pieces required'
                stats = []
                for effect in bonus['definition']['entries']:
                    if effect['key'] in STAT_LABELS:
                        label = STAT_LABELS[effect['key']][lang == 'zh-cn']
                        amount = str(effect['value'])
                        stats.append(f"{label} {'+' if not amount.startswith('-') else ''}{amount}")
                effects = '\n'.join(stats + ([text(bonus, 'description')] if text(bonus, 'description') else []))
                sections.append(f"{prefix}: {text(bonus, 'name')}\n{required}: {bonus.get('pieces_required') or '?'}\n{members}\n{effects}")
            if show_singleton:
                sections.append('此处列出套装基础件数；Singleton 等角色效果可减少实际所需件数。'
                                if lang == 'zh-cn' else
                                'Base set requirements are shown; character effects such as Singleton can reduce the actual requirement.')
            translations[lang] = '\n\n'.join(s for s in sections if s)
        row = {'KEY': key, **translations}
        # Official Chinese uses zh-cn. Keep the legacy alias only when an
        # explicitly supplied localization table already requires it.
        if 'zh' in fields:
            row['zh'] = translations['zh-cn']
        rows.append(row)
        source = PurePosixPath(item['source'])
        if source.is_absolute() or '..' in source.parts or not str(source).startswith('data/items/') or '\\' in item['source']:
            raise ValueError('Invalid item resource path')
        patches.setdefault(item['source'] + '.merge', []).append(f'{identifier} {{ desc "{key}" }}\n')
        replacements.setdefault(item['source'], {})[identifier] = key
        previews.append({'item_id': identifier, 'set_ids': set_ids, 'description': translations})
    for relative, blocks in patches.items():
        target = output / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(''.join(blocks), encoding='utf-8')
    # This is a mod-manager patch. For direct loose-file loading, materialize
    # full original resources as well, preserving all unrelated gameplay text.
    text_file = output / 'data/text/autohouse_setdisplay.csv'
    text_file.parent.mkdir(parents=True, exist_ok=True)
    with text_file.open('w', encoding='utf-8', newline='') as stream:
        writer = csv.DictWriter(stream, fieldnames=['KEY', 'en', 'zh-cn'] + (['zh'] if 'zh' in fields else []))
        writer.writeheader()
        writer.writerows(rows)
    (output / 'description.json').write_text(json.dumps({
        'title': 'AutoHouse Set Display', 'version': '0.2.0', 'author': 'AutoHouse',
        'description': 'Equipment set names, required pieces, members and localized effect text.',
        'requirements': []}, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    overrides = []
    if resources:
        loose = output.parent / (output.name + '-loose')
        if loose.exists(): raise ValueError('Loose output already exists')
        for relative, mapping in replacements.items():
            original = resources / relative
            target = loose / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(patch_descriptions(original.read_text(encoding='utf-8-sig'), mapping), encoding='utf-8')
            overrides.append(relative)
        target_csv = loose / 'data/text/combined.csv'
        target_csv.parent.mkdir(parents=True, exist_ok=True)
        with target_csv.open('w', encoding='utf-8', newline='') as stream:
            writer = csv.DictWriter(stream, fieldnames=fields)
            writer.writeheader()
            writer.writerows(original_rows)
            for row in rows:
                writer.writerow({field: row['KEY'] if field == 'KEY' else row.get('zh-cn') if field == 'zh'
                                 else row.get(field, row['en']) if field not in ('notes',) else '' for field in fields})
        overrides.append('data/text/combined.csv')
    report = {'game_build_id': catalog['game_build_id'], 'item_count': len(previews),
              'generated_files': list(patches) + ['data/text/autohouse_setdisplay.csv', 'description.json'],
              'loose_files': overrides,
              'game_tested': False, 'items': previews}
    # Keep review material outside the installable mod root.
    output.with_suffix('.preview.json').write_text(json.dumps(report, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--catalog', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--resources', type=Path, help='Extracted original resources for direct loose-file installation')
    parser.add_argument('--localization', type=Path, help='Existing game combined.csv to preserve installed translations (including zh)')
    parser.add_argument('--official-alias', action='store_true', help='Mirror official zh-cn when a legacy language selector already uses zh')
    args = parser.parse_args()
    report = generate(json.loads(args.catalog.read_text(encoding='utf-8')), args.output, args.resources, args.localization, args.official_alias)
    print(f"Set display generated for {report['item_count']} items; in-game rendering awaits verification.")
