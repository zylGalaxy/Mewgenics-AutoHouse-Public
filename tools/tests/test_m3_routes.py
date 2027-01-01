import importlib.util
from pathlib import Path
import statistics
import unittest

spec = importlib.util.spec_from_file_location('routes', Path(__file__).parents[1] / 'Project-M3Routes.py')
routes = importlib.util.module_from_spec(spec)
spec.loader.exec_module(routes)


def moments(xs):
    return dict(mean=statistics.mean(xs), single_night_standard_deviation=statistics.stdev(xs))


class RouteTiming(unittest.TestCase):
    def test_first_hits_count_twins_once(self):
        for xs in ([0, 0], [1, 1], [2, 2], [0, 1, 2, 0, 2, 1, 2]):
            self.assertAlmostEqual(routes.first_hit_rate(moments(xs), len(xs)),
                                   sum(x > 0 for x in xs) / len(xs))
        with self.assertRaises(ValueError):
            routes.first_hit_rate(moments([0, 3]), 2)

    def test_deadlines_and_identity(self):
        identity = dict(save_id='third', day=1, game_build_id='build', executable_sha256='sha',
                        source_session_id='session', source_state_version=1, birth_enhancements={})
        step = dict(complete_profile_probability_given_route_births={'lower': 0., 'upper': .8},
                    all7_probability_given_route_births=None, native_offspring_coi=.1)
        projection = dict(**identity, routes=[dict(id='route', generations=[step]*3)])
        progress = dict(routes={'route': dict(retained_first_intermediates=moments([0, 2]*14))})
        mc = dict(**identity, model='beta_joint_scenario_v1', coverage_days=14, samples=28,
                  layouts={'original': dict(conditional_backcross_target_progress=progress)})
        report = dict(monte_carlo_comparison=mc, conditional_backcross_lookahead=projection,
                      final_selection=dict(selected_layout='original'))
        result = routes.project(report, [3, 5])
        third = result['layouts']['original']['route']['generations'][2]
        times = third['first_intermediate_in_time_by_gap']
        self.assertEqual(times['3']['7'], .5)
        self.assertEqual(times['5']['7'], 0.)
        self.assertEqual(times['5']['14'], 1 - .5**4)
        self.assertFalse(result['execution_eligible'])
        with self.assertRaises(ValueError):
            routes.project(report, [0])
        mc['source_session_id'] = 'other'
        with self.assertRaises(ValueError):
            routes.project(report, [3])


if __name__ == '__main__':
    unittest.main()
