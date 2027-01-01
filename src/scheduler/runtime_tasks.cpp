#include "autohouse/runtime_tasks.h"
#include <stdexcept>

namespace autohouse {
using nlohmann::json;
namespace {
bool same_task_roster(const json& previous,const json& current) {
    if(!previous.is_object()||!previous.value("complete",false)||previous.at("save_id")!=current.at("save_id")||
       previous.at("day")!=current.at("day"))return false;
    // A returning resident can be visible before its pedigree is refreshed.
    if(!previous.contains("pedigree")||!current.contains("pedigree")||
       previous.at("pedigree")!=current.at("pedigree"))return false;
    const auto& before=previous.at("cats");
    const auto& after=current.at("cats");
    if(before.size()!=after.size())return false;
    for(size_t i=0;i<before.size();++i) {
        for(const auto* key:{"id","native_id64","alive","stray","room_id","breeding_eligible","parents",
                            "active_skill_slots","passive_slots","physical_parts","lifecycle","retired","in_adventure_box",
                            "sex","breeding_type","can_sire","can_bear","compatibility"}) {
            if(!before[i].contains(key)||!after[i].contains(key)||before[i].at(key)!=after[i].at(key))return false;
        }
        for(const auto* key:{"age_days","attracted_to"}) {
            const auto x=before[i].find(key),y=after[i].find(key);
            if((x==before[i].end())!=(y==after[i].end())||(x!=before[i].end()&&*x!=*y))return false;
        }
    }
    return true;
}

json binding(const json& config) {
    if(config.at("schema_version")!=1||config.at("enabled")!=true||
        config.at("save_id").get<std::string>().empty()||config.at("game_build_id").get<std::string>().empty()||
        config.at("executable_sha256").get<std::string>().empty())throw std::runtime_error("Invalid runtime task configuration identity");
    const auto policy=policy_from_json(config.at("policy"));
    if(!policy.asset_library_initialized)throw std::runtime_error("Runtime tasks require an explicit initialized target library");
    const auto& ledger=config.at("tasks");
    if(ledger.at("schema_version")!=1||ledger.at("save_id")!=config.at("save_id")||!ledger.at("tasks").is_array()||ledger.at("tasks").size()>64)
        throw std::runtime_error("Runtime task ledger is out of scope or budget");
    for(const auto& task:ledger.at("tasks"))if(task.at("tracking").at("kind")!="native_retained_descendants_v1")
        throw std::runtime_error("Runtime task registration requires actual retained-descendant provenance");
    return {{"save_id",config.at("save_id")},{"game_build_id",config.at("game_build_id")},
        {"executable_sha256",config.at("executable_sha256")},{"policy",config.at("policy")},{"initial_tasks",ledger}};
}
json route_identity(const json& ledger) {
    json result=json::object();
    for(const auto& task:ledger.at("tasks")) {
        const auto id=task.at("id").get<std::string>();
        if(id.empty()||result.contains(id))throw std::runtime_error("Duplicate/empty runtime task ID");
        auto tracking=task.at("tracking");tracking.erase("observed_generations");
        result[id]={{"profile_id",task.at("profile_id")},{"participants",task.at("participants")},
            {"route_id",task.at("route_id")},{"tracking",tracking}};
    }
    return result;
}
}
bool TaskRosterCache::needs_refresh(const json& published,const json& snapshot) {
    if(current_&&same_task_roster(published,snapshot))return false;
    invalidate();
    return true;
}

json open_runtime_tasks(const json& config,const json& persisted) {
    const auto bound=binding(config);
    if(persisted.is_null())return {{"schema_version",1},{"kind","runtime_actual_task_state"},{"binding",bound},
        {"tasks",config.at("tasks")},{"last_observed_day",-1},{"game_writes",false}};
    if(persisted.at("schema_version")!=1||persisted.at("kind")!="runtime_actual_task_state"||persisted.at("binding")!=bound||
        persisted.at("tasks").at("schema_version")!=1||persisted.at("tasks").at("save_id")!=config.at("save_id")||
        route_identity(persisted.at("tasks"))!=route_identity(config.at("tasks")))
        throw std::runtime_error("Persisted task state differs from its explicit save/target/route binding");
    (void)task_protection(persisted.at("tasks"));
    return persisted;
}
json observe_runtime_tasks(const House& house,const json& config,const json& state) {
    auto result=open_runtime_tasks(config,state);
    if(!house.live||house.source_kind!="live_house"||house.save_id!=config.at("save_id").get<std::string>()||
        house.game_build_id!=config.at("game_build_id").get<std::string>()||house.executable_sha256!=config.at("executable_sha256").get<std::string>()||
        house.day<result.at("last_observed_day").get<long long>())
        throw std::runtime_error("Runtime task observation requires a current matching live house; rewound saves are rejected");
    result["tasks"]=update_tasks(house,policy_from_json(config.at("policy")),result.at("tasks"));
    result["last_observed_day"]=house.day;
    result["protected_ids"]=task_protection(result.at("tasks"));
    return result;
}
}
