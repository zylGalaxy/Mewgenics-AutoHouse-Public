#pragma once
#include "autohouse/management.h"
#include <set>

namespace autohouse {
// For preflighted population requests only. Read-back of action i also supplies
// the complete, current precondition for i+1. Never stores a native handle.
struct ReviewedDiscardBatch {
    nlohmann::json request, expected;
    bool waiting=false, stopped=false;
    bool tick(nlohmann::json& receipt, nlohmann::json current, const ManagementApply& apply);
};
// Display decisions only. An archive never grants access to native actions.
nlohmann::json review_disposition(const nlohmann::json& snapshot,const nlohmann::json& policy,
    const nlohmann::json& tasks,const std::set<std::string>& managed_rooms);
// Advanced live disposition is separate from M1 corpse cleanup. Policy, actual
// assets and current task protection are reevaluated before every native call.
nlohmann::json disposition_preview(const nlohmann::json& snapshot,const nlohmann::json& policy,
    const nlohmann::json& tasks);
nlohmann::json run_disposition_request(const nlohmann::json& request,const nlohmann::json& published,
    const ManagementRead& read,const ManagementApply& apply);
nlohmann::json preview_single_resident(const nlohmann::json& request,const nlohmann::json& published,
    const ManagementRead& read);
}
