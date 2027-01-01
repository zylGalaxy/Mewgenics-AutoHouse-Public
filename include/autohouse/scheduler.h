#pragma once
#include "autohouse/actions.h"

namespace autohouse {
nlohmann::json update_tasks(const House& house,const Policy& policy,const nlohmann::json& tasks);
// Register an explicitly selected 2..3-generation route. Only actual resident
// IDs enter protection; subsequent progress comes from retained residents and
// their two verified parents, never predicted children or elapsed days.
nlohmann::json start_backcross_task(const House& house,const Policy& policy,const nlohmann::json& tasks,
    const nlohmann::json& route,const std::string& task_id);
std::set<std::string> task_protection(const nlohmann::json& tasks);
nlohmann::json task_frontiers(const nlohmann::json& ledger);
nlohmann::json scheduler_status(const House& house,const nlohmann::json& journal,bool manual);
nlohmann::json record_execution(const House& house,const nlohmann::json& journal,
    const std::string& run_id,const nlohmann::json& result);
}
