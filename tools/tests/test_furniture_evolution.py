"""Offline cross-checks for the furniture report, independent of the C++ tests."""
from copy import deepcopy
import json
from pathlib import Path
import runpy
import unittest


ROOT = Path(__file__).resolve().parents[2]
verify = runpy.run_path(str(ROOT / 'tools/Verify-Furniture.py'))['verify_evolution']


class EvolutionChecks(unittest.TestCase):
    def setUp(self):
        self.cfg = json.loads((ROOT / 'config/m6-furniture-example.json').read_text(encoding='utf-8'))
        self.row = dict(population=25, base=dict(Evolution=26, Mutation=80),
                        evolution=dict(role='mutation', scored=True, living=24, attempt_probability=.26,
                                       full_pool_given_attempt=.4, expected_attempts=6.24,
                                       expected_full_pool_attempts=2.496, score=11.232))

    def test_curve_and_tampering(self):
        for rid in ('Floor1_Large', 'Attic'):
            weights, score = verify(self.cfg, rid, 'mutation', self.row, 1)
            self.assertAlmostEqual(score, 11.232)
            self.assertEqual(weights, self.cfg['role_weights']['mutation'])
        for field, incorrect in dict(role='storage', living=25, scored=False,
                                    attempt_probability=.80, full_pool_given_attempt=.26,
                                    expected_attempts=6.5, expected_full_pool_attempts=9.6,
                                    score=5.2).items():
            row = deepcopy(self.row)
            row['evolution'][field] = incorrect
            with self.subTest(field=field), self.assertRaises(ValueError):
                verify(self.cfg, 'Attic', 'mutation', row, 1)

    def test_legacy_attic_and_role_override(self):
        self.cfg['weights']['Attic'] = dict(Comfort=0, Stimulation=0, Health=.1, Evolution=.2, Mutation=0)
        self.cfg.update(mutation_10=100, mutation_50=200)
        for role in ('storage', 'breeding', 'mutation_fight'):
            actual = 11.232 if role == 'mutation_fight' else 0.
            self.row['evolution'].update(role=role, scored=actual > 0, score=actual)
            weights, score = verify(self.cfg, 'Attic', role, self.row, 1)
            self.assertAlmostEqual(score, actual)
            self.assertEqual(weights, self.cfg['role_weights'].get(role, self.cfg['weights']['default']))

    def test_examples_share_policy(self):
        for name in ('m5-long', 'm5-multigeneration', 'm5-furniture-example', 'm5-forecast'):
            cfg = json.loads((ROOT / 'config' / (name + '.json')).read_text(encoding='utf-8'))
            for key in ('evolution', 'role_weights', 'weights'):
                self.assertEqual(cfg[key], self.cfg[key])
            self.assertFalse({'mutation_10', 'mutation_50'} & cfg.keys())


if __name__ == '__main__':
    unittest.main()
