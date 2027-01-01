#pragma once
#include "autohouse/planner.h"
namespace autohouse {
// Both arms start from the same real residents, day and food stock.
struct PopulationProjection {
    const nlohmann::json& rooms;
    unsigned capacity;
};
void validate_population_scenario(const nlohmann::json& config);
// Simulation only. Simulated descendants never become live snapshots or executor plans.
nlohmann::json simulate_population(const nlohmann::json& snapshot,const Policy& policy,
    const PlannerSettings& settings,const RuleSet& rules,const nlohmann::json& config,
    const nlohmann::json* first_moves=nullptr,const PopulationProjection* projection=nullptr);
}
