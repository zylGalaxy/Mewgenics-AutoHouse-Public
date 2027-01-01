#pragma once
#include "autohouse/scheduler.h"

namespace autohouse {
// Temporary management and pool reads can advance the task ledger without
// publishing a House. Reuse only after the regular observation catches up.
class TaskRosterCache {
    bool current_=false;
public:
    bool needs_refresh(const nlohmann::json& published,const nlohmann::json& snapshot);
    void confirm_published(){current_=true;}
    void invalidate(){current_=false;}
};

// The Runtime owns the durable envelope; these pure operations never write a
// file or game object and never mark a daily execution successful.
nlohmann::json open_runtime_tasks(const nlohmann::json& config,
    const nlohmann::json& persisted=nullptr);
nlohmann::json observe_runtime_tasks(const House& house,const nlohmann::json& config,
    const nlohmann::json& state);
}
