"""Independent synthetic resources only; never copies game content into tests."""
import hashlib
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import struct
import tempfile
import unittest

spec = importlib.util.spec_from_file_location('semantic_catalog', Path(__file__).parents[1] / 'Build-Catalog.py')
catalog = importlib.util.module_from_spec(spec)
spec.loader.exec_module(catalog)


def write_manifest(root):
    resources = []
    for path in sorted((root / 'data').rglob('*')):
        if path.is_file():
            raw = path.read_bytes()
            resources.append({'path': path.relative_to(root).as_posix(), 'size_bytes': len(raw),
                              'sha256': hashlib.sha256(raw).hexdigest()})
    (root / 'manifest.json').write_text(json.dumps({'schema_version': 1, 'index_sha256': '0' * 64,
                                                   'resources': resources}), encoding='utf-8')


class CatalogTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='autohouse_catalog_中文_')
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        for name in ('text', 'abilities', 'passives', 'items', 'ability_templates', 'mutations'):
            (self.root / 'data' / name).mkdir(parents=True)
        self.write('text/combined.csv', 'KEY,en,zh-cn\nN,English,中文\nD,Description,\n')
        self.write('abilities/test.gon', 'Base {meta {name N desc D}} Child {variant_of Base meta {class Fighter}}')
        self.write('passives/test.gon', 'P {name N desc D 1 {passives {X 1 X 2}} 2 {desc N}}')
        self.write('items/test.gon', 'Hat {name N desc D set S}')
        self.write('item_setbonuses.gon', 'S {name N desc D pieces_required 2 shield 3}')
        self.write('furniture_effects.gon', 'Chair {name N Comfort 2 BreedSuppression 1}')
        self.write('mutations/head.gon', 'head {300 {desc D str 1}}')
        self.write('house.gon', 'rooms {R {width 16 height 7 built_in_collision [[0 2]]}}')
        self.write('injuries.gon', 'str {id 0 text N stats {str -1}}')
        write_manifest(self.root)

    def write(self, name, text):
        (self.root / 'data' / name).write_text(text, encoding='utf-8')

    def build(self):
        return catalog.build_catalog(self.root, 'test')

    def test_metadata_effects_geometry_and_deterministic_version(self):
        result = self.build()
        groups = result['categories']
        self.assertEqual(groups['abilities']['Child']['name']['zh-cn'], '中文')
        self.assertEqual(groups['abilities']['Child']['description']['zh-cn'], 'Description')
        self.assertEqual(groups['passives']['P']['tiers']['2']['description']['en'], 'English')
        effects = groups['passives']['P']['tiers']['1']['definition']['entries'][0]['value']['entries']
        self.assertEqual([e['key'] for e in effects], ['X', 'X'])
        self.assertEqual(groups['sets']['S']['members'], ['Hat'])
        self.assertEqual(groups['furniture']['Chair']['declared_attributes'], {'Comfort': '2'})
        self.assertEqual(groups['rooms']['R']['declared_geometry']['built_in_collision'], [['0', '2']])
        self.assertFalse(result['complete'])
        self.assertEqual(groups['injuries']['str']['native_index'], 0)
        self.assertEqual(groups['injuries']['str']['name']['zh-cn'], '中文')
        self.assertEqual(result['catalog_version'], self.build()['catalog_version'])
        self.write('house.gon', 'rooms {R {width 17 height 7}}')
        write_manifest(self.root)
        self.assertNotEqual(result['catalog_version'], self.build()['catalog_version'])

    def test_damaged_and_unlisted_resources_rejected(self):
        self.write('house.gon', 'rooms {R {width 17 height 7}}')
        with self.assertRaisesRegex(ValueError, 'differs from'):
            self.build()
        write_manifest(self.root)
        self.write('abilities/new.gon', 'Unexpected {}')
        with self.assertRaisesRegex(ValueError, 'missing from'):
            self.build()

    def test_binary_furniture_geometry_and_malformed_input(self):
        identifier = b'Chair'
        cells = bytearray(576)
        cells[12 * 24 + 12] = 2
        record = struct.pack('<Q', len(identifier)) + identifier + struct.pack('<I', 0) + cells
        raw = struct.pack('<II', 1, 1) + record
        (self.root / 'data/furniture_info.data').write_bytes(raw)
        write_manifest(self.root)
        shape = self.build()['categories']['furniture']['Chair']['geometry']
        self.assertEqual(shape['anchor'], [12, 12])
        self.assertEqual(shape['collision_cells_raw'][300], 2)
        for invalid in (raw[:-1], raw + b'?', struct.pack('<II', 2, 1) + record,
                        struct.pack('<II', 1, 2) + record * 2):
            with self.subTest(size=len(invalid)), self.assertRaises(ValueError):
                catalog.parse_furniture_geometry(invalid)

    def test_missing_cyclic_and_duplicate_ids_rejected(self):
        for text in ('A {variant_of Missing}', 'A {variant_of B} B {variant_of A}', 'A {} A {}'):
            with self.subTest(text=text):
                self.write('abilities/test.gon', text)
                write_manifest(self.root)
                with self.assertRaises(ValueError):
                    self.build()

    def test_beta_localization_special_effect_and_unassociated_geometry(self):
        self.write('text/dlc.csv', 'KEY,en,zh\nBOTTLE,Bottle,瓶盖\n')
        self.write('furniture_effects.gon', 'Bottle {name BOTTLE RemoveKittenLimit 1}')
        identifier = b'unassociated'
        record = struct.pack('<Q', len(identifier)) + identifier + struct.pack('<I', 0) + bytes(576)
        (self.root / 'data/furniture_info.data').write_bytes(struct.pack('<II', 1, 1) + record)
        write_manifest(self.root)
        result = self.build()
        entry = result['categories']['furniture']['Bottle']
        self.assertEqual(entry['name']['zh-cn'], '瓶盖')
        self.assertEqual(entry['declared_special_effects'], {'RemoveKittenLimit': '1'})
        self.assertFalse(entry['special_effect_semantics_verified'])
        self.assertIn('unassociated', result['unassociated_furniture_geometry'])
        self.assertNotIn('unassociated', result['categories']['furniture'])
        self.write('text/dlc.csv', 'KEY,en,zh-cn\nN,Conflicting,中文\n')
        write_manifest(self.root)
        with self.assertRaisesRegex(ValueError, 'Conflicting localization'):
            self.build()

    def test_malformed_gon_rejected(self):
        for text in ('A {', 'A [1', 'A "unclosed', 'A 1 /* unclosed', 'A }', 'A'):
            with self.subTest(text=text), self.assertRaises(ValueError):
                catalog.parse_gon(text)

    def test_manifest_traversal_rejected(self):
        manifest = json.loads((self.root / 'manifest.json').read_text(encoding='utf-8'))
        manifest['resources'][0]['path'] = 'data/../../outside.gon'
        (self.root / 'manifest.json').write_text(json.dumps(manifest), encoding='utf-8')
        with self.assertRaisesRegex(ValueError, 'Unsafe'):
            self.build()

    def test_missing_manifest_resource_rejected(self):
        (self.root / 'data/abilities/test.gon').unlink()
        with self.assertRaises(FileNotFoundError):
            self.build()

    def test_cli_preserves_existing_output_and_source(self):
        for target in (self.root / 'existing.json', self.root / 'data' / 'new.json'):
            if target.name == 'existing.json':
                target.write_text('preserve', encoding='utf-8')
            result = subprocess.run([sys.executable, str(Path(catalog.__file__)), '--resources', str(self.root),
                                     '--build-id', 'test', '--output', str(target)], capture_output=True)
            self.assertNotEqual(result.returncode, 0)
        self.assertEqual((self.root / 'existing.json').read_text(encoding='utf-8'), 'preserve')
        self.assertFalse((self.root / 'data/new.json').exists())


if __name__ == '__main__':
    unittest.main(verbosity=2)
