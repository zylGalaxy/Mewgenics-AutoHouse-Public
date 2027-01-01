#pragma once
#include "autohouse/planner.h"

namespace autohouse {
// Offline projections never enter the live action coordinator.
nlohmann::json optimize_furniture(const nlohmann::json& snapshot,const Policy& policy,
    const nlohmann::json& planner,const RuleSet& rules,const nlohmann::json& options);
}
