#pragma once
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <nlohmann/json.hpp>

namespace autohouse {
// M1 manual operations use complete observations, independently of M2's RuleSet.
// Stable IDs cross this boundary; native pointers never do.
using ManagementRead = std::function<nlohmann::json()>;
using ManagementApply = std::function<void(const nlohmann::json&)>;
using ManagementRunner = nlohmann::json (*)(const nlohmann::json&,const nlohmann::json&,
    const ManagementRead&,const ManagementApply&);
// Resume an already preflighted stock/manual request. No native handles across ticks.
struct ManagementBatch {
    nlohmann::json request, expected;
    ManagementRunner runner;
    bool stopped = false;
    bool tick(nlohmann::json& receipt,const ManagementRead& read,const ManagementApply& apply);
};
// Only placed, exact "poop" records, indexed by stable instance ID.
using PickupRooms = std::map<std::string, std::string>;
struct PickupBatch {
    PickupRooms expected;
    std::map<std::string,std::string> dead_rooms,dead_identities;
    std::size_t submitted = 0;
    bool stopped = false;
    PickupBatch(const nlohmann::json& snapshot, const nlohmann::json& actions);
    bool needs_cats(const nlohmann::json& actions) const;
    bool tick(const PickupRooms& placed, nlohmann::json& result, const ManagementApply& apply,
        const nlohmann::json* current = nullptr);
};
// An omitted deployment scope preserves the regular multi-slot behavior.
bool management_save_allowed(std::string_view scope, const nlohmann::json& save_id);
// Ignore only publication metadata and query timing. Requests bind their
// state_version separately before comparing the actual observation.
bool same_gameplay_observation(const nlohmann::json& a, const nlohmann::json& b);
nlohmann::json cleanup_actions(const nlohmann::json& snapshot, bool dead, bool poop,
    const std::optional<std::set<std::string>>& managed_rooms = std::nullopt);
bool cleanup_postconditions(const nlohmann::json& snapshot, const nlohmann::json& actions);
// Conservative preflight for the verified beta native guarded-save request.
// Does not execute a save, clear a guard, or promise disk persistence.
std::string native_save_blocker(const nlohmann::json& observation);
nlohmann::json run_management_request(const nlohmann::json& request,
    const nlohmann::json& published, const ManagementRead& read, const ManagementApply& apply);
}
