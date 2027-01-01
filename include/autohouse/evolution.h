#pragma once
#include "autohouse/daily_plan.h"
#include <algorithm>
#include <filesystem>

namespace autohouse {
// The observer is the only writer. A review produces ordered suggestions, never a dispatch request.
struct EvolutionChance {
    double attempt, full;
};
inline EvolutionChance evolution_chance(double points) {
    return {std::clamp(points/100.,0.,1.),std::clamp((points-10.)/40.,0.,1.)};
}
nlohmann::json evolution_slots(const nlohmann::json& parts);
nlohmann::json observe_evolution(nlohmann::json& snapshot,const DailyPlanConfig& config,
    const nlohmann::json& previous,const nlohmann::json& evidence=nlohmann::json::object());
void persist_evolution(nlohmann::json& snapshot,const DailyPlanConfig& config,
    const std::filesystem::path& directory);
nlohmann::json evolution_review(const nlohmann::json& snapshot,const DailyPlanConfig& config,
    const nlohmann::json& state);
// Shared decision kernel also used by the isolated scenario runner.
nlohmann::json exploration_plan(const House& house,const Policy& policy,const PlannerSettings& settings,
    const nlohmann::json& environment,const nlohmann::json& options);
}
