import importlib.util
from pathlib import Path
import tempfile
import unittest
import csv
from test_catalog_semantics import write_manifest


def module(name, filename):
    spec = importlib.util.spec_from_file_location(name, Path(__file__).parents[1] / filename)
    result = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(result)
    return result


catalog = module('semantic_catalog', 'Build-Catalog.py')
display = module('set_display', 'Build-SetDisplay.py')


class CatalogTests(unittest.TestCase):
    def test_gon_comments_repeated_effects_expressions_and_arrays(self):
        data = catalog.parse_gon('A { value x+2//comment\n effects { X 1 X 2 } array [1, [2 3] { foo "a//b" }] /* done */ }')
        entry = data.get('A')
        self.assertEqual(entry.get('value'), 'x+2')
        self.assertEqual(entry.get('effects'), [('X', '1'), ('X', '2')])
        self.assertEqual(entry.get('array')[2].get('foo'), 'a//b')
        self.assertEqual(len(catalog.encode(entry)['entries']), 3)

    def test_localization_variant_tiers_sets_and_generated_patch(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            data = root / 'data'
            for name in ('text', 'abilities', 'passives', 'items', 'ability_templates', 'mutations'):
                (data / name).mkdir(parents=True)
            (data / 'text/combined.csv').write_text('KEY,en,zh-cn\nN,English,中文\nD,Description,\n'
                                                    'CAT_CLASS_FIGHTER_NAME,Fighter,战士\n', encoding='utf-8')
            (data / 'abilities/test.gon').write_text('Base {meta {name N desc D}} Child {variant_of Base meta {class Fighter}}')
            (data / 'passives/test.gon').write_text('P {name N desc D 1 {passives {X 1}} 2 {desc N}}')
            (data / 'items/test.gon').write_text('Hat {name N desc D set S}')
            (data / 'item_setbonuses.gon').write_text('S {name N desc D pieces_required 2 shield 3}')
            (data / 'furniture_effects.gon').write_text('Chair {name N Comfort 2 BreedSuppression 1}')
            (data / 'mutations/head.gon').write_text('head {300 {desc D str 1}}')
            (data / 'house.gon').write_text('rooms {R {width 16 height 7}}')
            write_manifest(root)
            result = catalog.build_catalog(root, 'test')
            self.assertEqual(result['class_names']['FIGHTER']['zh-cn'], '战士')
            self.assertEqual(result['categories']['abilities']['Child']['name']['zh-cn'], '中文')
            self.assertEqual(result['categories']['abilities']['Child']['description']['zh-cn'], 'Description')
            self.assertEqual(result['categories']['passives']['P']['tiers']['2']['description']['en'], 'English')
            self.assertEqual(result['categories']['sets']['S']['members'], ['Hat'])
            output = root / 'mod'
            report = display.generate(result, output, root)
            self.assertEqual(report['item_count'], 1)
            patch = (output / 'data/items/test.gon.merge').read_text(encoding='utf-8')
            self.assertIn('AUTOHOUSE_SETDISPLAY_HAT_', patch)
            self.assertNotIn('shield', patch)
            with (output / 'data/text/autohouse_setdisplay.csv').open(encoding='utf-8', newline='') as stream:
                official_reader = csv.DictReader(stream)
                rows = list(official_reader)
                self.assertNotIn('zh', official_reader.fieldnames)
            self.assertIn('Description\n\nSet: English', rows[0]['en'])
            self.assertIn('所需件数: 2', rows[0]['zh-cn'])
            self.assertIn('Shield +3', rows[0]['en'])
            self.assertIn('护盾 +3', rows[0]['zh-cn'])
            with (root / 'mod-loose/data/text/combined.csv').open(encoding='utf-8', newline='') as stream:
                official_reader = csv.DictReader(stream)
                official_rows = list(official_reader)
                self.assertNotIn('zh', official_reader.fieldnames)
                self.assertEqual(official_rows[0]['zh-cn'], '中文')
            loose = (root / 'mod-loose/data/items/test.gon').read_text(encoding='utf-8')
            self.assertIn('set S', loose)
            self.assertIn('AUTOHOUSE_SETDISPLAY_', loose)
            display.generate(result, root / 'alias', root, official_alias=True)
            with (root / 'alias-loose/data/text/combined.csv').open(encoding='utf-8',newline='') as stream:
                aliases=list(csv.DictReader(stream))
            self.assertEqual(len(aliases),len(official_rows))
            self.assertTrue(all(row['zh']==row['zh-cn'] for row in aliases))
            self.assertIn('护盾 +3',aliases[-1]['zh'])
            # Installed community translations use zh rather than zh-cn.
            installed = root / 'installed.csv'
            installed.write_text('KEY,en,zh,notes\nN,English,已有中文,keep\nD,Description,已有描述,\n', encoding='utf-8')
            translated = root / 'translated'
            display.generate(result, translated, root, installed)
            with (root / 'translated-loose/data/text/combined.csv').open(encoding='utf-8', newline='') as stream:
                preserved = list(csv.DictReader(stream))
            self.assertEqual(preserved[0]['zh'], '已有中文')
            self.assertEqual(preserved[0]['notes'], 'keep')
            self.assertIn('已有描述', preserved[-1]['zh'])
            self.assertIn('护盾 +3', preserved[-1]['zh'])
            self.assertEqual(preserved[-1]['notes'], '')

    def test_current_set_tooltip_uses_official_text_and_catalog_effect(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            source = root / 'mixed.csv'
            source.write_text('KEY,en,zh,zh-cn\nD,Description,旧翻译,官方描述\n', encoding='utf-8')
            effect = dict(key='EquipmentSetBonusBonus', value='4')
            groups = dict(items={'Hat': dict(source='data/items/hats.gon', references={'set': 'S'},
                                             description={'key': 'D'})},
                          sets={'S': dict(pieces_required=2, definition={'entries': []})},
                          disorders={'Singleton': dict(definition={'entries': [
                              dict(key='passives', value={'entries': [effect]})]})})
            data = dict(game_build_id='27215874', categories=groups)
            tooltip = display.generate(data, root / 'current', localization=source)['items'][0]['description']
            self.assertIn('官方描述', tooltip['zh-cn'])
            self.assertNotIn('旧翻译', tooltip['zh-cn'])
            for lang in ('en', 'zh-cn'):
                self.assertIn('Singleton', tooltip[lang])
            effect['value'] = '0'
            neutral = display.generate(data, root / 'neutral', localization=source)['items'][0]['description']
            self.assertNotIn('Singleton', neutral['zh-cn'])

    def test_patch_preserves_expressions_nested_descriptions_and_repeated_keys(self):
        source = 'Hat {desc OLD x a+2 effects {desc INNER X 1 X 2}}\nOther {desc KEEP}\nNew {foo 2}'
        patched = display.patch_descriptions(source, {'Hat': 'NEW', 'New': 'ADDED'})
        self.assertIn('effects {desc INNER X 1 X 2}', patched)
        self.assertIn('x a+2', patched)
        self.assertIn('Other {desc KEEP}', patched)
        self.assertEqual(patched.count('"NEW"'), 1)
        self.assertIn('desc "ADDED"', patched)
        with self.assertRaises(ValueError):
            display.patch_descriptions(source, {'Missing': 'X'})


if __name__ == '__main__':
    unittest.main(verbosity=2)
