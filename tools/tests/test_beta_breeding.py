"""Regression for the native effect enum/name distinction, using synthetic inputs."""
import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location('beta_breeding', Path(__file__).resolve().parents[1] / 'Verify-BetaBreeding.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class EffectReadbackTests(unittest.TestCase):
    def test_physical_resource_presence_is_not_an_id_range(self):
        definitions = {'legs:1': {}, 'legs:333': {}, 'texture:300': {}}
        part = dict(slot='arm_left', part_id=333, native_index_enabled=True, lookup_part_id=333,
                    native_kind_code=13, native_definition_type=3)
        self.assertTrue(module.physical_resource_evidence(part, definitions))
        part.update(part_id=1, lookup_part_id=1)
        self.assertTrue(module.physical_resource_evidence(part, definitions))
        part.update(native_index_enabled=False, lookup_part_id=0, native_definition_type=0)
        self.assertTrue(module.physical_resource_evidence(part, definitions))
        part['native_definition_type'] = 3
        self.assertFalse(module.physical_resource_evidence(part, definitions))
        part = dict(slot='fur', part_id=300, native_kind_code=10, native_definition_type=3)
        self.assertTrue(module.physical_resource_evidence(part, definitions))
        part['native_kind_code'] = 9
        self.assertFalse(module.physical_resource_evidence(part, definitions))
        part = dict(slot='mouth', part_id=0xfffffffe, native_kind_code=9, native_index_enabled=True,
                    lookup_part_id=0xfffffffe, native_definition_type=3)
        self.assertTrue(module.physical_resource_evidence(part, {'mouth:-2': {}}))

    def fixture(self):
        return {'game_build_id': module.BUILD, 'source': {'executable_sha256': module.SHA256},
                'snapshot_kind': 'live_house', 'complete': True, 'day': 1, 'cats': [], 'pedigree': [],
                'pedigree_pair_coefficients_raw': [],
                'native_breeding_inputs': {'complete': True, 'aversion_probes': [], 'query_elapsed_ms': 0},
                'rooms': [{'id': 'test', 'effects': [{'id': 'PreventIncest', 'value': 1.},
                                                   {'id': 'SpecialStrayChance', 'value': 19.}],
                           'effective_attributes': {'Comfort': 0.},
                           'native_inheritance_rules': {'schema': 1, 'suppress_new_disorder': False,
                               'parameters_at_zero_coi': [.2,.02,.05,.15,.15,.02,1.,1.,0.,1.,1.,0.,1.,1.,0.,0.,0.]},
                           'native_birth_rules': {'kinship_aversion_effect_enum': 0x27, 'kinship_aversion': 1.,
                                                  'comfort_multiplier': 1., 'remove_kitten_limit': False,
                                                  'prevent_kittens': False, 'allow_gay_kittens': False}}]}

    def test_prevent_incest_does_not_read_special_stray_chance(self):
        self.assertTrue(module.verify(self.fixture())['passed'])

    def test_new_build_requires_its_hash_and_room_suppression_flag(self):
        value = self.fixture()
        value['game_build_id'] = '27215874'
        with self.assertRaisesRegex(ValueError, 'exact beta executable'):
            module.verify(value)
        value['source']['executable_sha256'] = module.BUILD_IDENTITIES['27215874']
        room = value['rooms'][0]
        room['effects'].append({'id': 'BreedSuppression', 'value': 1.})
        self.assertFalse(module.verify(value)['passed'])
        room['native_birth_rules']['breed_suppression'] = True
        self.assertTrue(module.verify(value)['passed'])
        with self.assertRaisesRegex(ValueError, 'Catalog must match'):
            module.verify(value, {'game_build_id': module.BUILD})

    def test_wrong_decimal_enum_rejected_even_when_both_effects_are_zero(self):
        value = self.fixture()
        room = value['rooms'][0]
        room['effects'] = []
        room['native_birth_rules']['kinship_aversion'] = 0.
        room['native_birth_rules']['kinship_aversion_effect_enum'] = 27
        with self.assertRaisesRegex(ValueError, '39 decimal'):
            module.verify(value)

    def test_wrong_effect_value_is_a_readback_failure(self):
        value = self.fixture()
        value['rooms'][0]['native_birth_rules']['kinship_aversion'] = 19.
        self.assertFalse(module.verify(value)['passed'])

    def test_aversion_sums_repeated_effects(self):
        value = self.fixture()
        room = value['rooms'][0]
        room['effects'].append({'id': 'PreventIncest', 'value': -.25})
        room['native_birth_rules']['kinship_aversion'] = .75
        self.assertTrue(module.verify(value)['passed'])

    def test_incomplete_pair_readout_is_not_m0_completeness(self):
        value = self.fixture()
        value['native_breeding_inputs']['complete'] = False
        with self.assertRaisesRegex(ValueError, 'basic M0 completeness is separate'):
            module.verify(value)

    def test_presence_based_effects_and_signed_stimulation(self):
        parameters, suppress = module.inheritance_parameters([
            {'id': 'GuaranteeInheritAbility', 'value': 0.},
            {'id': 'NoBirthDefects', 'value': 0.},
            {'id': 'Stimulation', 'value': -2.},
            {'id': 'InheritStatFavorDad', 'value': 4.}])
        self.assertTrue(suppress)
        self.assertAlmostEqual(parameters[0], 1.15)
        self.assertEqual(parameters[5], 0.)
        self.assertEqual(parameters[7], 2.)
        self.assertAlmostEqual(parameters[16], .02)

    def test_changed_inheritance_parameter_fails_readback(self):
        value = self.fixture()
        value['rooms'][0]['native_inheritance_rules']['parameters_at_zero_coi'][6] = 2.
        self.assertFalse(module.verify(value)['passed'])

    def test_population_comfort_is_separate_from_the_deferred_cache(self):
        value = self.fixture()
        room = value['rooms'][0]
        room['resident_count'] = 5
        room['effects'].append({'id': 'Comfort', 'value': 2.})
        rules = room['native_birth_rules']
        rules.update(comfort_multiplier_for_population=1.1, comfort_effect_enum=28,
                     comfort_cache_matches_population=False)
        self.assertTrue(module.verify(value)['passed'])
        rules['comfort_multiplier_for_population'] = 1.
        self.assertFalse(module.verify(value)['passed'])
        rules['comfort_effect_enum'] = 27
        with self.assertRaisesRegex(ValueError, '0x1c'):
            module.verify(value)


if __name__ == '__main__':
    unittest.main()
