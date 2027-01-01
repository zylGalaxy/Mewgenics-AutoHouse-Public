"""Carry forward Chinese translations only when the English source is unchanged."""
import argparse
import csv
import hashlib
import io
import json
from pathlib import Path


def table(path):
    raw = path.read_bytes()
    reader = csv.DictReader(io.StringIO(raw.decode('utf-8-sig'), newline=''))
    if not reader.fieldnames or 'KEY' not in reader.fieldnames or 'en' not in reader.fieldnames:
        raise ValueError('Localization requires KEY and en columns')
    fields, rows, index = reader.fieldnames, list(reader), {}
    for row in rows:
        key = row['KEY']
        if not key or key.startswith('//'):
            continue
        if key in index and index[key] != row:
            raise ValueError(f'Conflicting duplicate localization key: {key}')
        index[key] = row
    return fields, rows, index, hashlib.sha256(raw).hexdigest()


def merge(old_base, translation, new_base):
    _, _, old, old_hash = table(old_base)
    _, _, translated, translation_hash = table(translation)
    fields, rows, _, new_hash = table(new_base)
    fields = list(fields)
    if 'zh' not in fields:
        fields.append('zh')
    if 'zh-cn' not in fields:
        fields.append('zh-cn')
    applied, review = [], []
    for row in rows:
        key = row['KEY']
        # Alias the new table's Chinese column for the user's existing zh setting.
        current = row.get('zh-cn') or row.get('zh') or ''
        previous = translated.get(key, {})
        custom = previous.get('zh') or previous.get('zh-cn') or ''
        if custom:
            baseline = old.get(key)
            if baseline and baseline['en'] == row['en'] and previous['en'] == baseline['en']:
                current = custom
                applied.append(key)
            else:
                review.append(key)
        row['zh'] = row['zh-cn'] = current
    return fields, rows, {'schema_version': 1, 'old_base_sha256': old_hash,
                         'translation_sha256': translation_hash, 'new_base_sha256': new_hash,
                         'applied_count': len(applied), 'source_changed_review_keys': review,
                         'new_english_preserved': True, 'game_tested': False}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('old-base', 'translation', 'new-base', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    report_path = args.output.with_suffix(args.output.suffix + '.report.json')
    if args.output.exists() or report_path.exists():
        parser.error('Choose a new output path; translations and reports are preserved')
    fields, rows, report = merge(args.old_base, args.translation, args.new_base)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open('w', encoding='utf-8', newline='') as stream:
        writer = csv.DictWriter(stream, fieldnames=fields)
        writer.writeheader()
        writer.writerows(rows)
    report_path.write_text(json.dumps(report, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    print(f"Translations carried: {report['applied_count']}; changed source keys awaiting review: {len(report['source_changed_review_keys'])}")
