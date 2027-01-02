#include "autohouse/daily_cleanup.h"
#include "autohouse/daily_plan.h"
#include "autohouse/husbandry.h"
#include "autohouse/management.h"
#include <algorithm>
#include <stdexcept>

namespace autohouse {
using nlohmann::json;

DailyCleanupConfig daily_cleanup_config(const json& input) {
    if (input.at("schema_version") != 1 || input.size() != 4+input.count("donations")+input.count("room_scope")+input.count("whole_house") ||
        !input.at("cleanup_dead").is_boolean() || !input.at("cleanup_poop").is_boolean())
        throw std::runtime_error("Invalid daily cleanup configuration");
    DailyCleanupConfig config{input.at("save_id").get<std::string>(),
        input.at("cleanup_dead").get<bool>(), input.at("cleanup_poop").get<bool>()};
    if (!config.save_id.ends_with(".sav") || config.save_id.size() <= 4 || config.save_id.size() > 100 ||
        config.save_id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") != std::string::npos)
        throw std::runtime_error("Daily cleanup needs an exact save");
    config.donations=input.value("donations",json::object());
    validate_donations(config.donations);
    if(config.donations.value("save_id",config.save_id)!=config.save_id)
        throw std::runtime_error("Donation scope must match daily cleanup");
    config.room_scope=input.value("room_scope",json(nullptr));
    config.whole_house=input.value("whole_house",false);
    if(!config.room_scope.is_null()&&(!config.room_scope.is_object()||config.whole_house||
        !config.room_scope.at("rooms").is_array()))throw std::runtime_error("Choose room scope or whole house");
    return config;
}

json open_daily_cleanup(const DailyCleanupConfig& config, const std::string& exe, const json& stored) {
    if (stored.is_null())
        return {{"schema_version", 1}, {"save_id", config.save_id}, {"executable_sha256", exe}, {"runs", json::array()}};
    if (stored.at("schema_version") != 1 || stored.at("save_id") != config.save_id ||
        stored.at("executable_sha256") != exe || !stored.at("runs").is_array())
        throw std::runtime_error("Daily cleanup journal identity or schema mismatch");
    long long preceding_day = -1;
    for (const auto& run : stored.at("runs")) {
        const auto day = run.at("day").get<long long>();
        const auto& status = run.at("status");
        const auto& request = run.at("request");
        if (day <= preceding_day ||
            (status != "claimed" && status != "verified" && status != "recovered" && status != "failed") ||
            request.at("day") != day || request.at("save_id") != config.save_id ||
            request.at("request_id") != "daily-cleanup-" + std::to_string(day) ||
            request.at("execute") != true || !request.at("actions").is_array())
            throw std::runtime_error("Daily cleanup journal has invalid or duplicate day records");
        preceding_day = day;
    }
    return stored;
}

json prepare_daily_cleanup(const DailyCleanupConfig& config, const json& journal, const json& snapshot,
    std::uint64_t state_version, const DailyPlanConfig* plan) {
    if (snapshot.at("save_id") != config.save_id || snapshot.at("snapshot_kind") != "live_house" ||
        snapshot.at("complete") != true || snapshot.at("house_scene_ready") != true ||
        snapshot.at("management_ready") != true) return nullptr;
    const auto day = snapshot.at("day").get<long long>();
    if (day < 0 || (!journal.at("runs").empty() && journal.at("runs").back().at("day").get<long long>() >= day))
        return nullptr;
    const auto tracking = snapshot.value("runtime_task_tracking", json::object());
    std::set<std::string> protected_ids;
    // A manual room opts out of relocation, not sanitation. Explicit lists still
    // limit cleanup to the declared rooms; do not infer scope from an empty list.
    std::optional<std::set<std::string>> cleanup_rooms;
    if (plan) {
        const auto settings = planner_settings(snapshot, plan->planner);
        protected_ids = settings.with_stock_protection(plan->policy).protected_ids;
        if (!config.whole_house) {
            cleanup_rooms.emplace();
            for(const auto& room:settings.rooms)cleanup_rooms->insert(room.id);
        }
    }
    if(!config.room_scope.is_null()){
        (void)planner_settings(snapshot,config.room_scope);
        cleanup_rooms.emplace();
        for(const auto& room:config.room_scope.at("rooms"))
            cleanup_rooms->insert(room.at("id").get<std::string>());
    }
    if(!cleanup_rooms&&!config.whole_house&&(config.dead||config.poop))return nullptr;
    const bool tracked = tracking.value("in_scope", false);
    if (tracked && tracking.value("ready", false)) {
        const auto tasks = tracking.at("protected_ids").get<std::set<std::string>>();
        protected_ids.insert(tasks.begin(), tasks.end());
    }
    auto preferences=config.donations;
    if(plan&&plan->husbandry.contains("donations")&&snapshot.at("save_id")==plan->husbandry.at("save_id")){
        const auto& selected=plan->husbandry.at("donations");
        if(!preferences.empty()&&preferences!=selected)throw std::runtime_error("Conflicting donation preferences");
        preferences=selected;
    }
    const auto holds=donation_review(snapshot,preferences);
    for(const auto& [id,item]:holds.at("holds").items())protected_ids.insert(id);
    if(snapshot.value("game_build_id","")=="27561992"){
        std::map<std::string,std::string> identities;
        for(const auto& c:snapshot.at("cats")){
            const auto id=c.at("id").get<std::string>();
            const auto native=c.value("native_id64","");
            if(native.empty()||c.value("in_adventure_box",true)||c.value("stray",true)||c.value("location_kind","")!="room")
                protected_ids.insert(id);
            if(!identities.emplace(native,id).second){
                protected_ids.insert(id);
                protected_ids.insert(identities.at(native));
            }
        }
    }
    const bool interrupted=snapshot.contains("expedition_recovery")||snapshot.value("assembling",false);
    auto actions = cleanup_actions(snapshot, config.dead&&!interrupted, config.poop, cleanup_rooms);
    actions.erase(std::remove_if(actions.begin(), actions.end(), [&](const json& action) {
        return action.at("kind") == "TrashDeadCat" && protected_ids.contains(action.at("subject_id").get<std::string>());
    }), actions.end());
    // Record deferred removals; a furniture-only claim never authorizes
    // dependent planning with an incomplete protection ledger.
    json deferred=json::array();
    if(tracked&&!tracking.value("ready",false)){
        for(const auto& a:actions)if(a.at("kind")=="TrashDeadCat")deferred.push_back(a.at("subject_id"));
        actions.erase(std::remove_if(actions.begin(),actions.end(),[](const json& a){
            return a.at("kind")=="TrashDeadCat";
        }),actions.end());
        if(!deferred.empty()&&actions.empty())return nullptr;
    }
    const auto session = snapshot.at("source").at("session_id").get<std::string>();
    if (session.empty() || snapshot.at("source").at("executable_sha256") != journal.at("executable_sha256"))
        throw std::runtime_error("Daily cleanup observation identity mismatch");
    json request = {{"schema_version", 1}, {"request_id", "daily-cleanup-" + std::to_string(day)}, {"execute", true},
        {"save_id", config.save_id}, {"day", day}, {"state_version", state_version}, {"session_id", session},
        {"actions", std::move(actions)}};
    return {{"day", day},{"deferred_dead",deferred}, {"status", "claimed"}, {"request", std::move(request)}, {"disk_readback_verified", false}};
}

void finish_daily_cleanup(json& run, const json& result, const json& final_snapshot) {
    const auto& request = run.at("request");
    const auto& actions = request.at("actions");
    const bool changed = !actions.empty();
    const bool saved = !changed ||
        result.value("persistence", json::object()).value("status", "") == "native_guarded_request_returned";
    const bool matches = !final_snapshot.is_null() && final_snapshot.at("save_id") == request.at("save_id") &&
        final_snapshot.at("day") == request.at("day") && final_snapshot.at("source").at("session_id") == request.at("session_id") &&
        final_snapshot.at("complete") == true && final_snapshot.at("house_scene_ready") == true;
    const auto& steps = result.at("results");
    const bool verified_steps = steps.is_array() && steps.size() == actions.size() &&
        std::equal(steps.begin(), steps.end(), actions.begin(), [](const json& step, const json& action) {
            return step.at("success") == true && step.at("action") == action;
        });
    const bool verified = result.value("success", false) && !result.value("preview_only", true) &&
        request.at("request_id") == result.value("request_id", "") && saved && matches &&
        result.value("game_writes", false) == changed && verified_steps &&
        cleanup_postconditions(final_snapshot, actions);
    run["status"] = verified ? "verified" : "failed";
    run["result"] = result;
    run["gameplay_postconditions_verified"] = verified;
}

bool daily_run_is_current(const json& journal, const json& snapshot) {
    return !journal.is_null() && !journal.at("runs").empty() &&
        snapshot.value("complete", false) && snapshot.value("house_scene_ready", false) &&
        snapshot.at("snapshot_kind") == "live_house" && snapshot.at("save_id") == journal.at("save_id") &&
        snapshot.at("source").at("executable_sha256") == journal.at("executable_sha256") &&
        journal.at("runs").back().at("day") == snapshot.at("day");
}

json recover_daily_claim(const json& journal, const json& snapshot,
    bool (*postconditions)(const json&, const json&)) {
    if (!daily_run_is_current(journal, snapshot)) return nullptr;
    const auto& pending = journal.at("runs").back();
    if (pending.at("status") != "claimed") return nullptr;
    const auto& request = pending.at("request");
    const auto session = snapshot.at("source").at("session_id").get<std::string>();
    if (session.empty() || request.at("session_id") == session ||
        !postconditions(snapshot, request.at("actions"))) return nullptr;
    auto run = pending;
    run["status"] = "recovered";
    run["reload_readback"] = {{"session_id", session}, {"gameplay_postconditions_verified", true}};
    return run;
}

json recover_daily_cleanup(const json& journal, const json& snapshot) {
    return recover_daily_claim(journal, snapshot, cleanup_postconditions);
}
}
