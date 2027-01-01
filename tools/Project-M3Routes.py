"""Offline sensitivity of 2-3 generation routes to an explicit inter-birth delay."""
import argparse
import json
import math
from pathlib import Path


def first_hit_rate(moments, samples):
    """Recover empirical P(X>0) for a native parent event with 0, 1 or 2 retained."""
    mean = moments['mean']
    sd = moments['single_night_standard_deviation']
    if samples < 2 or not 0 <= mean <= 2 or not math.isfinite(sd) or sd < 0:
        raise ValueError('Invalid native event moments')
    # X(X-1)/2 is the indicator for twins. MC reports sample SD.
    second = mean ** 2 + sd ** 2 * (samples - 1) / samples
    twins = (second - mean) / 2
    singles = mean - 2 * twins
    counts = [f * samples for f in (singles, twins, 1 - singles - twins)]
    if any(not math.isclose(n, round(n), abs_tol=1e-6, rel_tol=0) or round(n) < 0 for n in counts):
        raise ValueError('Inconsistent 0/1/2 retained-event counts')
    return (round(counts[0]) + round(counts[1])) / samples


def project(report, gaps):
    mc = report['monte_carlo_comparison']
    projection = report['conditional_backcross_lookahead']
    if mc['model'] != 'beta_joint_scenario_v1' or mc['coverage_days'] != 14 or not gaps:
        raise ValueError('Supply a 14-day joint MC report with routes and explicit gap assumptions')
    for field in ('save_id', 'day', 'game_build_id', 'executable_sha256', 'source_session_id',
                  'source_state_version', 'birth_enhancements'):
        if projection[field] != mc[field]:
            raise ValueError('Route and simulation mismatch: ' + field)
    if any(type(g) is not int or g < 1 for g in gaps):
        raise ValueError('Gap must be a positive integer in days')
    routes = {r['id']: r for r in projection['routes']}
    if not routes or len(routes) != len(projection['routes']):
        raise ValueError('Expected distinct routes')
    result = {'game_writes': False, 'execution_eligible': False, 'save_id': mc['save_id'],
              'source_session_id': mc['source_session_id'], 'samples': mc['samples'],
              'selected': report['final_selection']['selected_layout'], 'layouts': {},
              'scope': 'Fixed independent nights until a first retained intermediate. Gaps are scenarios. '
                       'Time eligibility does not imply subsequent survival, mating, birth or retention. '
                       'Genetic bounds are conditional on the specified births. Do not sum overlapping routes.'}
    for name, layout in mc['layouts'].items():
        inputs = layout['conditional_backcross_target_progress']['routes']
        if inputs.keys() != routes.keys():
            raise ValueError('Inconsistent route set')
        rows = result['layouts'][name] = {}
        for key, route in routes.items():
            p = first_hit_rate(inputs[key]['retained_first_intermediates'], mc['samples'])
            generations = route['generations']
            if len(generations) not in (2, 3):
                raise ValueError('Expected 2-3 generations')
            rows[key] = {'first_retained_nightly': p, 'generations': []}
            for i, step in enumerate(generations):
                # For generation g, the first intermediate must have arrived
                # by day H - (g-1)*gap. Never infer maturity from an age code.
                opportunities = {str(g): {str(h): 1 - (1 - p) ** max(0, h - i * g)
                                          for h in (7, 14)} for g in gaps}
                rows[key]['generations'].append({
                    'generation': i + 1, 'first_intermediate_in_time_by_gap': opportunities,
                    'conditional_target': step['complete_profile_probability_given_route_births'],
                    'conditional_all7': step['all7_probability_given_route_births'],
                    'native_coi': step['native_offspring_coi']})
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--report', type=Path, required=True)
    parser.add_argument('--gap-days', nargs='+', type=int, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    result = project(json.loads(args.report.read_text(encoding='utf-8-sig')), args.gap_days)
    with args.output.open('x', encoding='utf-8') as stream:
        json.dump(result, stream, indent=2, allow_nan=False)
