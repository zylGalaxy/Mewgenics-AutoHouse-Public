#pragma once
#include "autohouse/daily_plan.h"

namespace autohouse {
nlohmann::json overnight_review(const nlohmann::json& snapshot,const House& house,const PlannerSettings& settings,
    const nlohmann::json& census,const nlohmann::json& moves,const nlohmann::json& assets,const nlohmann::json& preferences);
void validate_donations(const nlohmann::json& preferences);
nlohmann::json donation_review(const nlohmann::json& snapshot,const nlohmann::json& preferences);
nlohmann::json husbandry_settings(const nlohmann::json& preferences);
nlohmann::json resident_census(const nlohmann::json& snapshot);
unsigned adoption_limit(const nlohmann::json& snapshot,const DailyPlanConfig& config);
// The ledger is supplied by the save owner. Preferences and preview choices
// contain no execution permissions.
nlohmann::json review_husbandry(const nlohmann::json& snapshot,const DailyPlanConfig& config,
    const nlohmann::json& ledger=nlohmann::json::object(),
    const nlohmann::json& choices=nlohmann::json::object());
nlohmann::json confirm_husbandry(const nlohmann::json& snapshot,const DailyPlanConfig& config,
    const nlohmann::json& ledger,const nlohmann::json& preview,const nlohmann::json& confirmation);
}
