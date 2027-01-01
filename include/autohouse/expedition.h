#pragma once
#include "autohouse/planner.h"

namespace autohouse {
// Forecast only. Never publish this subset as a complete live observation.
nlohmann::json expedition_planning_input(const nlohmann::json& snapshot);
// Read-only assessment. No adventure-box operations or inferred native eligibility.
nlohmann::json expedition_preview(const nlohmann::json& snapshot,const Policy& policy,
    const PlannerSettings& rooms,const RuleSet& rules,const nlohmann::json& options,
    const nlohmann::json* daily_plan=nullptr);
}
