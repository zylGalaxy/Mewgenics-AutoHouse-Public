#pragma once
#include "autohouse/catalog.h"
#include "autohouse/domain.h"

namespace autohouse {
// Bounded, conditional genetic projections of explicit 2..3-generation routes.
// Future mating, survival and whole-house birth selection are not presumed.
// The result cannot advance tasks or authorize runtime actions.
nlohmann::json analyze_beta_backcrosses(const nlohmann::json& snapshot,const Policy& policy,
    const RuleSet& rules,const Catalog& catalog,const nlohmann::json& input);
// Propose a small, reviewable set of routes from hard-feasible candidate room
// layouts. Actual residents only; future source roles stay unknown.
nlohmann::json propose_beta_backcrosses(const nlohmann::json& snapshot,const Policy& policy,
    const nlohmann::json& planning_report,unsigned generations=3,unsigned maximum_routes=16,
    const nlohmann::json* joint_comparison=nullptr);
}
