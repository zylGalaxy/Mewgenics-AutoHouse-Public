#pragma once
#include "autohouse/planner.h"

namespace autohouse {
struct CoverageOptions {
    unsigned days=0;
    double move_cost=0.;
    unsigned workers=1;
    // Standalone forecasts only. Daily and furniture decisions require a settled roster.
    bool assume_boxed_away=false;
};
// Offline beta scenario only. Every actual resident participates in room
// competition, including cats excluded from the policy's target donor pool.
// Layouts are arrays of {cat_id, room_id}; omitted residents stay in place.
nlohmann::json compare_beta_layouts(const nlohmann::json& snapshot, const Policy& policy,
    const RuleSet& rules, const nlohmann::json& layouts, unsigned samples, unsigned seed,
    const nlohmann::json* conditional_routes=nullptr, CoverageOptions coverage={},
    const nlohmann::json* projected_rooms=nullptr);
// Measure the retained native sample at sort time using the layout scoring policy.
nlohmann::json measure_beta_retained_sample(const House& house, const Policy& policy,
    const nlohmann::json& candidates, const std::vector<std::string>& retained_ids);
// Final offline candidate choice after joint MC. Preserves hard-feasible
// candidates and their vacancy-ordered previews; never grants native readiness.
void finalize_beta_room_plan(nlohmann::json& report,const nlohmann::json& comparison,bool all7);
double stable_event_uniform(unsigned seed, unsigned sample, const std::string& event,
    unsigned child, const std::string& channel);
}
