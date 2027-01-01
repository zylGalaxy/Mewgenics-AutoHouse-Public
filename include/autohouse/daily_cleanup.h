#pragma once
#include <cstdint>
#include <set>
#include <string>
#include <nlohmann/json.hpp>

namespace autohouse {
struct DailyPlanConfig;
struct DailyCleanupConfig {
    std::string save_id;
    bool dead;
    bool poop;
    nlohmann::json donations=nlohmann::json::object();
    nlohmann::json room_scope=nullptr;
    bool whole_house=false;
};
DailyCleanupConfig daily_cleanup_config(const nlohmann::json& input);
nlohmann::json open_daily_cleanup(const DailyCleanupConfig& config, const std::string& executable_sha256,
    const nlohmann::json& stored);
// A null result means this save/day has nothing to dispatch yet, or was already claimed.
nlohmann::json prepare_daily_cleanup(const DailyCleanupConfig& config, const nlohmann::json& journal,
    const nlohmann::json& snapshot, std::uint64_t state_version, const DailyPlanConfig* plan = nullptr);
void finish_daily_cleanup(nlohmann::json& run, const nlohmann::json& result, const nlohmann::json& final_snapshot);
bool daily_run_is_current(const nlohmann::json& journal, const nlohmann::json& snapshot);
nlohmann::json recover_daily_claim(const nlohmann::json& journal, const nlohmann::json& snapshot,
    bool (*postconditions)(const nlohmann::json&, const nlohmann::json&));
nlohmann::json recover_daily_cleanup(const nlohmann::json& journal, const nlohmann::json& snapshot);
}
