#pragma once
#include "autohouse/management.h"

namespace autohouse {
// Construct only after a successful preview of the entire dependency sequence.
struct ReviewedMoveBatch {
    nlohmann::json request;
    bool stopped = false;
    nlohmann::json last_before;
    unsigned settling_reads = 0;
    bool tick(const nlohmann::json& baseline, nlohmann::json& completed,
        nlohmann::json& result, const ManagementRead& read, const ManagementApply& apply);
};
// Runtime supplies ready-game-thread reads and the verified M1 native move
// callback. The external request remains tied to a published session/state.
// This manual scope does not grant automatic planning readiness.
nlohmann::json run_reviewed_move_plan(const nlohmann::json& request,
    const nlohmann::json& published, const ManagementRead& read, const ManagementApply& apply);
// A native move publishes membership before the room's Comfort cache settles.
// Immediate/manual verification accepts only old-or-derived cache values and
// reports cache_settling separately. Strict callers require a fresh cache.
// This never invalidates caches or writes memory.
nlohmann::json verify_reviewed_move_transition(const nlohmann::json& before,
    const nlohmann::json& after, const nlohmann::json& actions, bool allow_cached_comfort = false);
}
