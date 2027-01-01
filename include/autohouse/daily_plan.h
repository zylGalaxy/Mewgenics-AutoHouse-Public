#pragma once
#include "autohouse/catalog.h"
#include "autohouse/planner.h"
#include <string_view>

namespace autohouse {
struct DailyPlanConfig {
    Policy policy;
    RuleSet rules;
    nlohmann::json policy_input;
    nlohmann::json planner;
    unsigned samples;
    unsigned generations;
    bool execute_moves;
    unsigned max_daily_disposals;
    unsigned max_daily_adoptions;
    unsigned coverage_days=0;
    double move_cost=0.;
    nlohmann::json population_validation=nullptr;
    bool auto_plan_once_per_day=true;
    nlohmann::json husbandry=nlohmann::json::object();
};
enum class DailyStockAction { dispose, adopt };
nlohmann::json select_stray_adoptions(const nlohmann::json& snapshot,const House& house,
    const Policy& policy,const PlannerSettings& settings,unsigned limit);
DailyPlanConfig daily_plan_config(const nlohmann::json& input);
void require_daily_runtime_rules(const RuleSet& rules, std::string_view build, std::string_view executable_sha256,
    const RuleSet& enhancements, bool enhancements_apply_to_save);
// Require the recorded same-day cleanup to match the current gameplay readback.
bool daily_plan_after_cleanup(const nlohmann::json& snapshot, const nlohmann::json& cleanup_journal);
// Pure planning from a copied observation and the process-lifetime immutable catalog.
nlohmann::json build_daily_plan(const nlohmann::json& snapshot, const DailyPlanConfig& config, const Catalog& catalog);
nlohmann::json open_daily_moves(const std::string& save_id, const std::string& executable_sha256, const nlohmann::json& stored);
nlohmann::json prepare_daily_moves(const DailyPlanConfig& config, const nlohmann::json& journal,
    const nlohmann::json& snapshot, const nlohmann::json& report);
void finish_daily_moves(nlohmann::json& run, const nlohmann::json& result);
nlohmann::json recover_daily_moves(const nlohmann::json& journal, const nlohmann::json& snapshot);
nlohmann::json open_daily_stock(const std::string& save_id, const std::string& executable_sha256,
    DailyStockAction action, const nlohmann::json& stored);
bool daily_stock_ready(const nlohmann::json& journal, const nlohmann::json& snapshot);
nlohmann::json recover_daily_stock(const nlohmann::json& journal, const nlohmann::json& snapshot);
nlohmann::json prepare_daily_stock(const DailyPlanConfig& config, const nlohmann::json& journal,
    const nlohmann::json& snapshot, DailyStockAction action);
void finish_daily_stock(nlohmann::json& run, const nlohmann::json& result, const nlohmann::json& final_snapshot);
}
