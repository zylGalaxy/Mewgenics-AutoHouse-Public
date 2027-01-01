#include "autohouse/scheduler.h"
#include "autohouse/genetics.h"
#include <algorithm>
#include <stdexcept>

namespace autohouse {
using nlohmann::json;
void observe_backcross_task(const House& house,const Profile& profile,json& task);
void validate_backcross_task(const House& house,const Profile& profile,const json& task);
namespace {
void scope(const House& h,const json& record) {
    if(h.save_id.empty()||record.at("save_id").get<std::string>()!=h.save_id) throw std::runtime_error("Task/journal save identity mismatch/missing");
    if(record.value("schema_version",0)!=1) throw std::runtime_error("Unknown task/journal schema");
}
bool active(const json& task) {const auto stage=task.at("stage").get<std::string>();return stage!="complete"&&stage!="cancelled";}
}
std::set<std::string> task_protection(const json& tasks) {
    std::set<std::string> result;
    for(const auto& t:tasks.at("tasks")) if(active(t)) {
        const bool tracked=t.contains("tracking")&&t.at("tracking").at("kind")=="native_retained_descendants_v1";
        for(const auto& id:tracked?t.at("protected_participant_ids"):t.at("participants")) result.insert(id.get<std::string>());
        for(const auto& id:t.value("intermediate_ids",json::array())) result.insert(id.get<std::string>());
        if(tracked)for(const auto& row:t.value("unavailable",json::array()))result.insert(row.at("id").get<std::string>());
    }
    return result;
}
json task_frontiers(const json& ledger) {
    json rows=json::array();
    for(const auto& t:ledger.at("tasks"))if(active(t)&&t.contains("tracking")) {
        rows.push_back({{"id",t.at("id")},{"profile_id",t.at("profile_id")},
            {"stage",t.at("stage")},{"status",t.at("route_status")},{"pairs",t.at("next_pairs")},
            {"intermediate_ids",t.at("intermediate_ids")},{"historical_generation",t.at("historical_generation")},
            {"unavailable",t.value("unavailable",json::array())},
            {"donor_gaps",t.at("donor_gaps")},{"target",t.at("tracking").at("profile_definition")}});
    }
    return rows;
}
json update_tasks(const House& house,const Policy& policy,const json& input) {
    scope(house,input);if(!input.at("tasks").is_array()) throw std::runtime_error("Tasks must be an array");
    json result=input;std::set<std::string> ids;
    const std::set<std::string> stages{"donor_cross","intermediate","backcross","expansion","complete","cancelled"};
    for(auto& t:result.at("tasks")) {
        const auto id=t.at("id").get<std::string>(),stage=t.at("stage").get<std::string>();
        if(id.empty()||!ids.insert(id).second||!stages.contains(stage)) throw std::runtime_error("Duplicate task ID/unknown stage");
        const auto profile_id=t.at("profile_id").get<std::string>();
        const auto profile=std::find_if(policy.profiles.begin(),policy.profiles.end(),[&](const Profile& p){return p.id==profile_id;});
        if(profile==policy.profiles.end()) throw std::runtime_error("Task target Profile is absent");
        const auto participants=t.at("participants").get<std::set<std::string>>();
        if(participants.empty()||participants.contains("")) throw std::runtime_error("Task participants are required");
        const auto last=t.value("last_observed_day",-1ll);
        if(last>house.day) throw std::runtime_error("Task observation is newer than snapshot");
        if(active(t)&&t.contains("tracking"))validate_backcross_task(house,*profile,t);
        // A same-day reload can restore a pre-completion stock. Revalidate
        // before releasing its protections again, without reopening old days.
        if(!active(t)&&!(stage=="complete"&&last==house.day&&t.contains("tracking"))) continue;
        if(t.contains("tracking")) {
            observe_backcross_task(house,*profile,t);
            if(t["stage"]=="expansion"&&t.at("route_status")=="expanding") {
                const auto assets=analyze_assets(house,policy);
                for(const auto& a:assets["profiles"]) if(a["id"]==profile_id&&a["carrier_deficit"]==0&&a["breeder_deficit"]==0&&a["young_deficit"]==0&&
                    a["maximum_disjoint_ordinary_pairs"].get<unsigned>()>=(profile->minimum_breeders+1)/2){
                        t["stage"]="complete";t["route_status"]="complete";
                    }
            }
            continue;
        }
        if(last==house.day)continue;
        const auto observations=t.value("observed_ids",json::array()).get<std::set<std::string>>();
        auto observed=t.value("accepted_observation_ids",std::set<std::string>{});
        auto intermediates=t.value("intermediate_ids",std::set<std::string>{});
        json accepted=json::array(),rejected=json::array();bool graduate=false;
        for(const auto& candidate:observations) {
            if(observed.contains(candidate)) continue;
            const auto cat=std::find_if(house.cats.begin(),house.cats.end(),[&](const Cat& c){return c.id==candidate;});
            const auto ancestry=std::find_if(house.pedigree.begin(),house.pedigree.end(),[&](const Ancestor& a){return a.id==candidate;});
            auto parent=[&](const std::optional<std::string>& p){return p&&(participants.contains(*p)||intermediates.contains(*p));};
            if(cat==house.cats.end()||cat->alive!=true||cat->stray||!cat->housed()||ancestry==house.pedigree.end()||
                (!parent(ancestry->parent_a)&&!parent(ancestry->parent_b))) {rejected.push_back(candidate);continue;}
            if(participants.contains(candidate)) {rejected.push_back(candidate);continue;}
            const auto match=match_profile(*cat,*profile);
            bool skill_donor=false;
            for(const auto& skill:profile->skills) if(cat->skills.contains(skill)) skill_donor=true;
            for(const auto& skill:profile->passives) if(cat->passives.contains(skill)) skill_donor=true;
            if(!match.carries_combination&&match.slot_match<=0.&&!skill_donor) {rejected.push_back(candidate);continue;}
            observed.insert(candidate);intermediates.insert(candidate);accepted.push_back(candidate);
            if(match.stable_combination&&match.skills_match) graduate=true;
        }
        if(!accepted.empty()) {
            if(stage=="donor_cross") t["stage"]=graduate?"expansion":"intermediate";
            else if(stage=="intermediate") t["stage"]=graduate?"expansion":"backcross";
            else if(stage=="backcross"&&graduate) t["stage"]="expansion";
            if(t["stage"]=="expansion") {
                const auto assets=analyze_assets(house,policy);
                for(const auto& a:assets["profiles"]) if(a["id"]==profile_id&&a["carrier_deficit"]==0&&a["breeder_deficit"]==0&&a["young_deficit"]==0&&
                    a["maximum_disjoint_ordinary_pairs"].get<unsigned>()>=(profile->minimum_breeders+1)/2) t["stage"]="complete";
            }
        }
        t["intermediate_ids"]=intermediates;t["accepted_observation_ids"]=observed;
        t["last_observed_day"]=house.day;t["last_accepted_ids"]=accepted;t["last_rejected_ids"]=rejected;
    }
    result["observation_source"]="resident_and_pedigree_only";return result;
}
json scheduler_status(const House& house,const json& journal,bool manual) {
    scope(house,journal);if(!journal.at("runs").is_array()) throw std::runtime_error("Journal runs must be an array");
    bool done=false;
    for(const auto& run:journal.at("runs")) {
        if(run.at("day").get<long long>()>house.day) throw std::runtime_error("Journal is newer than snapshot");
        if(run["day"]==house.day&&run.value("success",false)) done=true;
    }
    return {{"save_id",house.save_id},{"day",house.day},{"manual",manual},{"already_completed",done},
        {"may_plan",manual||!done},{"native_execution_available",false},{"preview_marks_day_complete",false}};
}
json record_execution(const House& house,const json& journal,const std::string& run_id,const json& outcome) {
    scope(house,journal);if(run_id.empty()) throw std::runtime_error("Run ID is required");
    if(!journal.at("runs").is_array()) throw std::runtime_error("Journal runs must be an array");
    for(const auto& run:journal.at("runs")) if(run.at("run_id")==run_id) return journal;
    if(!house.live||!house.planning_ready||outcome.value("preview_only",true)||!outcome.contains("results")||!outcome["results"].is_array())
        throw std::runtime_error("Offline/preview outcome cannot complete a daily run");
    bool success=outcome.value("success",false);
    for(const auto& action:outcome.at("results")) if(!action.value("success",false)||!action.value("verified",false)) success=false;
    auto result=journal;result["runs"].push_back({{"run_id",run_id},{"day",house.day},{"success",success},
        {"state_version",house.version},{"result",outcome}});return result;
}
}
