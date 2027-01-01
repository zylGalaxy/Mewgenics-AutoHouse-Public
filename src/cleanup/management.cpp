#include "autohouse/management.h"
#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>
#include <string>

namespace autohouse {
bool management_save_allowed(std::string_view scope, const nlohmann::json& save_id) {
    return scope.empty() || (save_id.is_string() && save_id.get_ref<const std::string&>() == scope);
}

std::string native_save_blocker(const nlohmann::json& observation) {
    if (observation.value("schema_version", 0) != 1 || !observation.contains("scenes") || !observation["scenes"].is_array())
        return "Incomplete native save observation";
    std::set<std::string> required{"House", "Tutorial", "TransitionScene"};
    for (const auto& scene : observation.at("scenes")) {
        const auto name = scene.at("name").get<std::string>();
        if (name == "Battle" || name == "Event" || name == "Shop" || name == "CutScene" || name == "ClassChooser" || name == "Map")
            return "Conflicting native scene: " + name;
        if (scene.at("native_skip_component_scan").get<bool>()) continue;
        for (const auto& component : scene.at("components")) {
            const auto type = component.at("type").get<std::string>();
            required.erase(type);
            if (type == "AutoSaveOnQuitPreventer" || type == "InventoryScreen2" || type == "Shop")
                return "Native save blocker: " + type;
            if (type == "Tutorial" && component.at("native_quit_guard_c8_nonzero").get<bool>())
                return "Native tutorial save guard is active";
            if (type == "TransitionScene" && component.at("native_quit_guard_38_nonzero").get<bool>())
                return "Native transition save guard is active";
        }
    }
    if (!required.empty()) return "Required native save context is absent: " + *required.begin();
    return {};
}
using nlohmann::json;
bool same_gameplay_observation(const json& a, const json& b) {
    // Compare large cat matrices and pedigree arrays in place. Only the root
    // and two small metadata objects need field-level exclusions.
    const auto compare = [](auto& self, const json& left, const json& right, std::string_view section) -> bool {
        if (!left.is_object() || !right.is_object()) return left == right;
        const auto skip = [section](std::string_view key) {
            if (section == "source") return key == "freshness_schema";
            if (section == "native_breeding_inputs") return key == "query_elapsed_ms";
            return key == "state_version" || key == "observed_uptime_ms" || key == "producer" || key == "game_writes";
        };
        auto x=left.begin(), y=right.begin();
        for (;;) {
            while (x!=left.end() && skip(x.key())) ++x;
            while (y!=right.end() && skip(y.key())) ++y;
            if (x==left.end() || y==right.end()) return x==left.end() && y==right.end();
            if (x.key()!=y.key()) return false;
            if (section.empty() && (x.key()=="source" || x.key()=="native_breeding_inputs")) {
                if (!self(self,*x,*y,x.key())) return false;
            } else if (*x!=*y) return false;
            ++x;
            ++y;
        }
    };
    return compare(compare,a,b,{});
}
namespace {
const json* find(const json& snapshot, const char* collection, const char* key, const json& id) {
    for (const auto& item : snapshot.at(collection)) if (item.at(key) == id) return &item;
    return nullptr;
}
void require(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}
void validate_observation(const json& state, const json& published) {
    require(state.at("snapshot_kind") == "live_house" && state.at("complete") == true &&
        state.at("house_scene_ready") == true, "Complete ready live observation required");
    require(state.at("save_id") == published.at("save_id") && state.at("day") == published.at("day") &&
        state.at("source").at("session_id") == published.at("source").at("session_id"),
        "Session/save/day changed during execution");
}
void validate(const json& state, const json& action) {
    const auto kind = action.at("kind").get<std::string>();
    const auto& id = action.at("subject_id");
    require(id.is_string() && !id.get_ref<const std::string&>().empty(), "Missing stable subject ID");
    if (kind == "CleanPoop") {
        const auto* item = find(state, "furniture", "instance_id", id);
        require(item && item->at("type_id") == "poop" && !item->value("room_id", "").empty(), "Not a placed poop pickup");
        require(item->contains("locked") && item->at("locked") == false, "Pickup is locked or protection is unknown");
        return;
    }
    require(kind == "TrashDeadCat" || kind == "MoveCat" || kind == "AcceptStray", "Unsupported M1 action; live discard is unavailable");
    const auto* cat = find(state, "cats", "id", id);
    require(cat != nullptr, "Cat no longer exists");
    require(cat->contains("user_protected") && cat->at("user_protected") == false, "Cat is protected or protection is unknown");
    if (kind == "TrashDeadCat") {
        require(!cat->value("disposal_blocked",false), "Collection protection blocks disposal");
        if(state.value("game_build_id","")=="27561992"){
            require(!cat->value("native_id64","").empty()&&!cat->value("stray",true)&&
                cat->value("location_kind","")=="room"&&!cat->value("in_adventure_box",true),
                "Verify resident identity and location before corpse removal");
            const auto tracker=state.value("runtime_task_tracking",json::object());
            if(tracker.value("in_scope",false))require(tracker.value("ready",false)&&
                !tracker.at("protected_ids").get<std::set<std::string>>().contains(id.get<std::string>()),
                "Task protection prevents corpse removal");
        }
        require(cat->contains("alive") && cat->at("alive") == false, "Cat is not confirmed dead");
        return;
    }
    require(cat->contains("alive") && cat->at("alive") == true, "Only confirmed living cats can move");
    require(cat->value("location_kind", "") != "pending_delivery", "Cat is still in delivery");
    const auto& target = action.at("target_room");
    require(target.is_string() && find(state, "rooms", "id", target), "Target is not an unlocked ordinary room");
    require(cat->value("stray", false) == (kind == "AcceptStray"), "Resident/stray action mismatch");
    require(cat->value("in_adventure_box", false) == false, "Adventure selection must be changed manually");
}
void simulate(json& state, const json& action) {
    const auto kind = action.at("kind").get<std::string>();
    const auto& id = action.at("subject_id");
    if (kind == "TrashDeadCat") {
        auto& cats = state.at("cats");
        cats.erase(std::remove_if(cats.begin(), cats.end(), [&](const json& c) { return c.at("id") == id; }), cats.end());
    } else if (kind == "CleanPoop") {
        for (auto& item : state.at("furniture")) if (item.at("instance_id") == id) item["room_id"] = "";
    } else {
        for (auto& cat : state.at("cats")) if (cat.at("id") == id) {
            cat["room_id"] = action.at("target_room"); cat["stray"] = false; cat["location_kind"] = "room";
        }
    }
}
bool committed(const json& state, const json& action) {
    const auto kind = action.at("kind").get<std::string>();
    if (kind == "CleanPoop") {
        const auto* item = find(state, "furniture", "instance_id", action.at("subject_id"));
        return !item || item->at("room_id") == "";
    }
    const auto* cat = find(state, "cats", "id", action.at("subject_id"));
    if (kind == "TrashDeadCat") return !cat;
    return cat && cat->at("room_id") == action.at("target_room") && cat->at("stray") == false;
}
}
json cleanup_actions(const json& snapshot, bool dead, bool poop,
    const std::optional<std::set<std::string>>& managed_rooms) {
    auto actions = json::array();
    const auto in_scope = [&](const json& row) {
        if (!managed_rooms) return true;
        const auto room = row.find("room_id");
        return room != row.end() && room->is_string() && managed_rooms->contains(room->get_ref<const std::string&>());
    };
    if (dead) for (const auto& cat : snapshot.at("cats")) {
        if (in_scope(cat) && !cat.value("disposal_blocked",false) && cat.contains("alive") && cat.at("alive") == false && cat.value("user_protected", true) == false)
            actions.push_back({{"kind", "TrashDeadCat"}, {"subject_id", cat.at("id")}});
    }
    if (poop) for (const auto& item : snapshot.at("furniture")) {
        if (in_scope(item) && item.at("type_id") == "poop" && item.contains("room_id") && item.at("room_id").is_string() &&
            !item.at("room_id").get_ref<const std::string&>().empty() && item.value("locked", true) == false)
            actions.push_back({{"kind", "CleanPoop"}, {"subject_id", item.at("instance_id")}});
    }
    return actions;
}
bool cleanup_postconditions(const json& snapshot, const json& actions) {
    return std::all_of(actions.begin(), actions.end(), [&](const json& action) {
        const auto& kind = action.at("kind");
        return (kind == "TrashDeadCat" || kind == "CleanPoop") && committed(snapshot, action);
    });
}
bool ManagementBatch::tick(json& receipt,const ManagementRead& read,const ManagementApply& apply) {
    require(!stopped,"Management batch stopped");
    stopped=true;
    auto current=read();
    validate_observation(current,expected);
    // Immediately after removal, House can publish the new population with
    // the previous comfort multiplier. Only accept its exact observed target
    // on the next tick, and only for the last verified removal's source.
    auto& completed=receipt.at("results");
    if(!completed.empty()&&completed.back().value("verified",false)){
        const auto& prior=completed.back().at("action");
        if(prior.at("kind")=="DiscardLiveCat"&&prior.contains("source_room")){
            for(auto& room:expected.at("rooms"))if(room.at("id")==prior.at("source_room")){
                auto& rules=room.at("native_birth_rules");
                if(rules.value("comfort_cache_matches_population",true))break;
                const auto* observed=find(current,"rooms","id",prior.at("source_room"));
                require(observed,"Missing source room");
                const auto& settled=observed->at("native_birth_rules");
                const double target=rules.at("comfort_multiplier_for_population").get<double>();
                const auto close=[](double a,double b){return std::isfinite(a)&&std::isfinite(b)&&std::abs(a-b)<1e-9;};
                if(settled.at("comfort_cache_matches_population")==true&&
                    close(settled.at("comfort_multiplier").get<double>(),target)&&
                    close(settled.at("comfort_multiplier_for_population").get<double>(),target)&&
                    close(observed->at("effective_attributes").at("Comfort").get<double>(),(target-1.)*10.)){
                    rules["comfort_multiplier"]=settled.at("comfort_multiplier");
                    rules["comfort_multiplier_for_population"]=settled.at("comfort_multiplier_for_population");
                    rules["comfort_cache_matches_population"]=true;
                    room["effective_attributes"]["Comfort"]=observed->at("effective_attributes").at("Comfort");
                    receipt["settled_comfort"].push_back(prior.at("source_room"));
                }
            }
        }
    }
    if(!same_gameplay_observation(current,expected)){
        for(const auto& [key,value]:expected.items())
            if(key!="source"&&key!="observed_uptime_ms"&&key!="state_version"&&key!="native_breeding_inputs"&&
               (!current.contains(key)||current.at(key)!=value))receipt["changed_fields"].push_back(key);
        throw std::runtime_error("House changed between management ticks");
    }
    current["state_version"]=request.at("state_version");
    auto& steps=receipt.at("results");
    const auto& actions=request.at("actions");
    auto one=request;
    one["actions"]=json::array({actions.at(steps.size())});
    bool called=false;
    const auto result=runner(one,current,[&] {
        if(!called) return current;
        expected=read();
        return expected;
    },[&](const json& action) {
        require(!called,"Unexpected repeated management call");
        called=true;
        receipt["called_index"]=steps.size();
        receipt["game_writes"]=true;
        apply(action);
    });
    if(!called || result.at("success")!=true || result.at("results").size()!=1)
        throw std::runtime_error(result.value("error","Missing management step receipt"));
    steps.push_back(result.at("results").front());
    stopped=steps.size()==actions.size();
    return stopped;
}

PickupBatch::PickupBatch(const json& snapshot, const json& actions) {
    for (const auto& item : snapshot.at("furniture")) {
        if (item.at("type_id") != "poop" || item.at("room_id") == "") continue;
        require(expected.emplace(item.at("instance_id").get<std::string>(),
            item.at("room_id").get<std::string>()).second, "Duplicate pickup");
    }
    std::set<std::string> ids;
    for (const auto& action : actions) {
        const auto kind = action.at("kind").get<std::string>();
        require(kind == "CleanPoop" || kind == "TrashDeadCat", "Expected cleanup batch");
        validate(snapshot, action);
        const auto id = action.at("subject_id").get<std::string>();
        require(ids.insert(kind + ":" + id).second, "Duplicate cleanup request");
        if (kind == "TrashDeadCat"){
            const auto& c=*find(snapshot,"cats","id",id);
            dead_rooms.emplace(id,c.at("room_id").get<std::string>());
            dead_identities.emplace(id,c.value("native_id64",""));
        }
    }
}

bool PickupBatch::needs_cats(const json& actions) const {
    return (submitted && actions.at(submitted-1).at("kind") == "TrashDeadCat") ||
        (submitted < actions.size() && actions.at(submitted).at("kind") == "TrashDeadCat");
}

bool PickupBatch::tick(const PickupRooms& placed, json& result, const ManagementApply& apply, const json* current) {
    require(!stopped, "Pickup batch already stopped");
    stopped = true; // Exceptions, including a partially completed call, never retry.
    require(placed == expected, "Pickup locations changed or previous pickup not removed");
    const auto& actions = result.at("actions");
    if (needs_cats(actions)) require(current && current->at("complete")==true &&
        current->at("management_ready")==true, "Missing ready cat readback");
    if (submitted && actions.at(submitted-1).at("kind") == "TrashDeadCat")
        require(committed(*current,actions.at(submitted-1)), "Previous removal not confirmed");
    if (submitted) result.at("results").push_back({{"action",actions.at(submitted-1)},{"success",true},{"verified",true}});
    if (submitted == actions.size()) return true;
    const auto& next = actions.at(submitted);
    const auto id = next.at("subject_id").get<std::string>();
    if (next.at("kind") == "TrashDeadCat") {
        validate(*current,next);
        const auto& observed=*find(*current,"cats","id",id);
        require(observed.at("room_id")==dead_rooms.at(id)&&observed.value("native_id64","")==dead_identities.at(id),
            "Dead cat moved or identity changed");
    } else require(expected.erase(id) == 1, "Missing pickup");
    result["called_index"]=submitted;
    result["game_writes"] = true;
    apply(next);
    ++submitted;
    stopped = false;
    return false;
}

json run_management_request(const json& request, const json& published,
    const ManagementRead& read, const ManagementApply& apply) {
    json result = {{"schema_version", 1}, {"request_id", request.value("request_id", "")},
        {"success", false}, {"game_writes", false}, {"results", json::array()}};
    try {
        require(request.at("schema_version") == 1, "Unsupported management request schema");
        require(!request.at("request_id").get<std::string>().empty(), "Missing request ID");
        const bool execute = request.at("execute").get<bool>();
        require(published.at("snapshot_kind") == "live_house" && published.at("complete") == true &&
            published.at("house_scene_ready") == true, "Complete ready live observation required");
        require(request.at("session_id") == published.at("source").at("session_id") &&
            request.at("save_id") == published.at("save_id") && request.at("day") == published.at("day") &&
            request.at("state_version") == published.at("state_version"), "Request belongs to a different session/save/day/state");
        auto state = read();
        validate_observation(state, published);
        require(same_gameplay_observation(state,published), "House changed since the published observation; refresh preview");
        const auto& actions = request.at("actions");
        require(actions.is_array() && actions.size() <= 1000, "Invalid action list");
        // Reject an invalid later action before making an earlier change.
        if (actions.size()==1) validate(state,actions.front());
        else if (!actions.empty()) {
            auto predicted = state;
            for (const auto& action : actions) { validate(predicted, action); simulate(predicted, action); }
        }
        result["preview_only"] = !execute;
        result["actions"] = actions;
        if (execute) for (const auto& action : actions) {
            const auto current = read(); // adapter also checks House readiness and game-thread identity
            validate_observation(current, published);
            require(same_gameplay_observation(current,state), "House changed between actions; remaining actions stopped");
            validate(current, action);
            result["called_index"]=result.at("results").size();
            result["game_writes"] = true; // a failed native call can have partial effects
            apply(action);
            state = read();
            validate_observation(state, published);
            require(committed(state, action), "Native postcondition failed; remaining actions stopped");
            result["results"].push_back({{"action", action}, {"success", true},{"verified",true}});
        }
        result["success"] = true;
    } catch (const std::exception& error) { result["error"] = error.what(); }
    return result;
}
}
