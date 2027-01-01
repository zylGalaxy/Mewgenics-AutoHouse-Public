import csv
import importlib.util
from pathlib import Path
import tempfile
import unittest

spec = importlib.util.spec_from_file_location('merge_localization', Path(__file__).parents[1] / 'Merge-Localization.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class MergeTests(unittest.TestCase):
    def test_new_english_and_new_keys_survive_legacy_translation(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            old, translation, new = [root / n for n in ('old.csv', 'translation.csv', 'new.csv')]
            old.write_text('KEY,en,zh-cn\nS,Same,旧\nC,Old English,旧\nL,Legacy,旧\n', encoding='utf-8')
            translation.write_text('KEY,en,zh\nS,Same,用户译文\nC,Old English,过时译文\nL,Legacy,旧\n', encoding='utf-8')
            new.write_text('KEY,en,zh-cn,notes\nS,Same,新版,keep\nC,New English,新含义,keep2\nN,New key,新增,keep3\n', encoding='utf-8')
            fields, rows, report = module.merge(old, translation, new)
            self.assertIn('zh', fields)
            self.assertEqual([r['en'] for r in rows], ['Same', 'New English', 'New key'])
            self.assertEqual([r['zh'] for r in rows], ['用户译文', '新含义', '新增'])
            self.assertEqual([r['zh-cn'] for r in rows], ['用户译文', '新含义', '新增'])
            self.assertEqual([r['notes'] for r in rows], ['keep', 'keep2', 'keep3'])
            self.assertEqual(report['source_changed_review_keys'], ['C'])
            self.assertEqual(report['applied_count'], 1)

    def test_conflicting_key_is_not_silently_overwritten(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / 'duplicate.csv'
            source.write_text('KEY,en\nX,First\nX,Second\n', encoding='utf-8')
            with self.assertRaisesRegex(ValueError, 'Conflicting duplicate'):
                module.table(source)


if __name__ == '__main__':
    unittest.main(verbosity=2)
