#include "autohouse/disposition.h"
#include "autohouse/all7_routes.h"
#include "autohouse/beta_target.h"
#include "autohouse/genetics.h"
#include "autohouse/scheduler.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace autohouse {
using nlohmann::json;
namespace {
void require(bool value,const char* reason){if(!value)throw std::runtime_error(reason);}
void native_scope(const json& s,bool require_management=true) {
    require(s.at("snapshot_kind")=="live_house"&&s.at("complete")==true&&s.at("house_scene_ready")==true&&(!require_management||s.at("management_ready")==true),
        "Live disposition requires complete ready native management");
    const auto sha=beta_executable_sha256(s.at("game_build_id").get_ref<const std::string&>());
    require(!sha.empty()&&s.at("source").at("executable_sha256").get_ref<const std::string&>()==sha&&
        s.at("native_breeding_inputs").at("complete")==true,
        "Live disposition requires verified beta identity and native pair inputs");
}
const json& row(const json& s,const char* key,const std::string& id) {
    for(const auto& r:s.at(key))if(r.at("id")==id)return r;
    throw std::runtime_error("Disposition references an absent native object");
}
bool lineage_donor(const House& house,const Cat& candidate,const json& raw,const Policy& policy) {
    // This protects game-native low-kinship donors; a native missing-ancestor
    // fallback is never described as proof of biological unrelatedness.
    for(const auto& p:policy.profiles)for(const auto& mate:house.cats) {
        if(mate.id==candidate.id||mate.alive!=true||mate.stray||mate.breeding_eligible!=true)continue;
        const auto match=match_profile(mate,p);
        if(!match.carries_combination||!match.skills_match)continue;
        const auto& kin=raw.at("native_pair_kinship");
        if(!kin.contains(mate.id)||!kin.at(mate.id).is_number())return true;
        const double k=kin.at(mate.id).get<double>();
        if(!std::isfinite(k)||k<0.||k>1.||k<.03)return true;
    }
    return false;
}
void remove_predicted(json& s,const std::string& id) {
    if(s.contains("npc_observations"))for(auto& npc:s["npc_observations"])
        if(npc.contains("cats"))npc["cats"].erase(id);
    auto& cats=s.at("cats");
    cats.erase(std::remove_if(cats.begin(),cats.end(),[&](const json& c){return c.at("id")==id;}),cats.end());
    for(auto& c:cats)for(const auto* key:{"compatibility","native_pair_kinship"})if(c.contains(key))c[key].erase(id);
}
void verify_removal(json before,const json& actual,const std::string& id) {
    native_scope(actual);
    const auto& after=actual;
    const auto source=row(before,"cats",id).at("room_id").get<std::string>();
    require(before.at("save_id")==after.at("save_id")&&before.at("day")==after.at("day"),"Disposition save/day changed");
    require(after.at("cats").size()+1==before.at("cats").size(),"Disposition did not remove exactly one resident");
    if(before.contains("catalog_annotation")) {
        // Annotation totals count each of the removed cat's physical/skill
        // references once. Subtract those exact statuses; all remaining
        // metadata and totals must still match the ordinary whole-state check.
        auto& counts=before.at("catalog_annotation").at("counts");
        const auto& catalog=row(before,"cats",id).at("catalog");
        for(const auto* field:{"physical_parts","active_skill_slots","passive_slots","disorder_slots"})
            for(const auto& reference:catalog.at(field)) {
                const auto status=reference.at("status").get<std::string>();
                require((status=="resolved"||status=="unresolved"||status=="empty")&&counts.contains(status)&&counts.at(status).get<unsigned>()>0,
                    "Disposition annotation count is inconsistent");
                counts[status]=counts.at(status).get<unsigned>()-1;
            }
    }
    remove_predicted(before,id);
    before["scene_cat_count"]=before.at("scene_cat_count").get<unsigned>()-1;
    for(auto& r:before.at("rooms"))if(r.at("id")==source) {
        const auto& observed=row(after,"rooms",source);auto members=r.at("cat_ids").get<std::set<std::string>>();
        require(members.erase(id)==1,"Disposition source membership is inconsistent");
        require(observed.at("cat_ids").get<std::set<std::string>>()==members&&observed.at("resident_count")==members.size(),
            "Disposition changed unexpected room members");
        const auto& rules=r.at("native_birth_rules");const auto& now=observed.at("native_birth_rules");
        const auto penalty=[](unsigned n){return double(n>4?n-4:0);};
        const double old=rules.at("comfort_multiplier").get<double>();
        const double expected=rules.value("comfort_multiplier_for_population",old)+
            .1*(penalty(r.at("resident_count").get<unsigned>())-penalty(static_cast<unsigned>(members.size())));
        const double current=now.at("comfort_multiplier").get<double>();
        require(std::isfinite(current)&&(std::abs(current-old)<1e-10||std::abs(current-expected)<1e-10),"Disposition Comfort differs from native population formula");
        if(now.contains("comfort_multiplier_for_population"))require(std::abs(now.at("comfort_multiplier_for_population").get<double>()-expected)<1e-10,
            "Disposition population-consistent Comfort differs");
        require(std::abs(observed.at("effective_attributes").at("Comfort").get<double>()-(current-1.)*10.)<1e-9,
            "Disposition effective Comfort differs");
        r["cat_ids"]=observed.at("cat_ids");r["resident_count"]=observed.at("resident_count");
        r["effective_attributes"]["Comfort"]=observed.at("effective_attributes").at("Comfort");
        r["native_birth_rules"]["comfort_multiplier"]=current;
        for(const auto* key:{"comfort_multiplier_for_population","comfort_cache_matches_population"})if(now.contains(key))r["native_birth_rules"][key]=now.at(key);
    }
    // Remaining directional and kinship matrices are compared exactly below.
    // Only the bounded diagnostic probe subset changes when its population does.
    const auto count=after.at("cats").size();const auto& meta=after.at("native_breeding_inputs");
    require(meta.at("pair_count")==count*(count-1)/2,"Disposition native pair count differs");
    for(const auto& p:meta.at("aversion_probes")) {
        const auto a=p.at("parent_a").get<std::string>(),b=p.at("parent_b").get<std::string>();
        const auto& ca=row(after,"cats",a);const auto& cb=row(after,"cats",b);
        const double k=ca.at("native_pair_kinship").at(b).get<double>(),aversion=p.at("kinship_aversion").get<double>();
        const double factor=std::clamp(1.-std::clamp((k-.03)*10.526315789473685,0.,1.)*aversion,0.,1.);
        require(std::abs(p.at("a_to_b").get<double>()-ca.at("compatibility").at(b).get<double>()*factor)<1e-10&&
            std::abs(p.at("b_to_a").get<double>()-cb.at("compatibility").at(a).get<double>()*factor)<1e-10,"Disposition native aversion probe differs");
    }
    before["native_breeding_inputs"]["pair_count"]=meta.at("pair_count");
    before["native_breeding_inputs"]["aversion_probes"]=meta.at("aversion_probes");
    require(same_gameplay_observation(before,after),"Unrelated gameplay state changed during live disposition");
}
json evaluate(const json& snapshot,const json& policy_input,const json& task_input,const std::set<std::string>* managed,const std::string* subject=nullptr) {
    auto house=house_from_json(snapshot);
    if(managed)for(auto& c:house.cats)c.managed=c.managed&&managed->contains(c.room_id);
    const auto policy=policy_from_json(policy_input);
    std::set<std::string> roster;
    const auto bridges=policy.protect_all7_routes?seven_stock(house,snapshot,policy,roster):std::set<std::string>{};
    const bool need_backups=need_squad_replacements(house,policy,roster.size());
    const auto tasks=update_tasks(house,policy,task_input);const auto protected_tasks=task_protection(tasks);
    const auto tracker=snapshot.value("runtime_task_tracking",json::object());
    const bool runtime_scoped=tracker.value("in_scope",false);
    const auto runtime_ids=tracker.value("protected_ids",std::set<std::string>{});
    const auto assets=analyze_assets(house,policy);json actions=json::array(),decisions=json::array();
    for(const auto& c:house.cats) {
        if((subject&&c.id!=*subject)||c.alive!=true||c.stray)continue;
        const auto& raw=row(snapshot,"cats",c.id);std::string reason;
        if((snapshot.at("save_id")=="steamcampaign03.sav"&&c.room_id=="Floor1_Small")||
            (managed&&!managed->contains(c.room_id)))reason="manual_room";
        else if(raw.value("in_adventure_box",true)||raw.value("location_kind","")!="room"||
            std::none_of(snapshot.at("rooms").begin(),snapshot.at("rooms").end(),[&](const json& r){return r.at("id")==c.room_id;}))
            reason="auxiliary_or_adventure_location";
        else if(raw.contains("evolution_hold"))reason="evolution_review";
        else if(roster.contains(c.id))reason="all7_squad";
        else if(bridges.contains(c.id))reason="all7_bridge";
        else if(c.disposal_blocked&&raw.value("collection_guard","")!="long_term_breeding")reason=raw.value("collection_guard","collection");
        else if(runtime_scoped&&!tracker.value("ready",false))reason="runtime_task_protection_unavailable";
        else if(runtime_scoped&&runtime_ids.contains(c.id))reason="runtime_actual_task";
        else if(!policy.asset_library_initialized)reason="asset_library_not_initialized";
        else if(c.locked||policy.protected_ids.contains(c.id))reason="manual_protection";
        else if(protected_tasks.contains(c.id))reason="active_task";
        else if(c.retired)reason="retired";
        else if(c.kitten==true)reason="kitten";
        else if(c.injured==true)reason="injured";
        else if(!raw.contains("retired")||!c.kitten.has_value()||!c.injured.has_value()||!raw.contains("user_protected")||
            !raw.contains("stray")||!raw.contains("native_id64")||!raw.at("native_id64").is_string()||
            raw.at("native_id64")=="")reason="unknown_selection_input";
        else if(const auto blocker=asset_removal_blocker(house,policy,c.id,&assets);!blocker.empty())reason=blocker;
        else if(c.breeding_type==BreedingType::unknown||c.sex==Sex::unknown||!c.sex_code||*c.sex_code>2||!c.age||!c.breeding_eligible.has_value()||!c.fertility||
            !c.skills_known||!c.passives_known)reason="unknown_selection_input";
        else if(c.disposal_blocked&&c.breeding_eligible!=true)reason="breeding_temporarily_unavailable";
        else if(lineage_donor(house,c,raw,policy))reason="native_low_kinship_donor";
        else if(need_backups)reason="squad_replacement";
        else if(!policy.allows_live_discard(c.breeding_type))reason="advanced_discard_policy_disabled";
        if(reason.empty()&&c.disposal_blocked)reason="long_term_review";
        decisions.push_back({{"cat_id",c.id},{"eligible",reason.empty()},{"reason",reason}});
        if(managed){
            auto& item=decisions.back();
            item["name"]=c.name;item["room"]=c.room_id;item["native_id64"]=raw.value("native_id64","");
            item["age"]=c.age?json(*c.age):json(nullptr);
            item["special"]=c.breeding_type==BreedingType::special&&policy.simplify_breeding_types;
            item["skills"]=c.displayed_skills;item["passives"]=c.displayed_passives;
            item["inherited_skills"]=c.skills;item["inherited_passives"]=c.passives;
        }
        if(reason.empty())actions.push_back({{"kind","DiscardLiveCat"},{"subject_id",c.id}});
    }
    return {{"actions",actions},{"decisions",decisions},{"tasks",tasks},{"preview_only",true},{"game_writes",false}};
}
}
bool ReviewedDiscardBatch::tick(json& receipt,json current,const ManagementApply& apply){
    require(!stopped,"Disposition already stopped");
    stopped=true; // Fail closed even when a native callback throws.
    native_scope(current);
    require(request.at("execute")==true&&request.at("day")==current.at("day")&&
        request.at("save_id")==current.at("save_id")&&request.at("session_id")==current.at("source").at("session_id")&&
        request.at("request_id")==receipt.at("request_id")&&request.at("actions")==receipt.at("actions"),
        "Changed disposition binding");
    auto& steps=receipt.at("results");
    const auto& actions=request.at("actions");
    if(waiting){
        const auto& prior=actions.at(steps.size());
        verify_removal(std::move(expected),current,prior.at("subject_id").get<std::string>());
        steps.push_back({{"action",prior},{"success",true},{"verified",true}});
        waiting=false;
        if(steps.size()==actions.size())return true;
    }else require(steps.empty()&&same_gameplay_observation(current,expected),"Stale disposition baseline");
    const auto& a=actions.at(steps.size());
    const auto& id=a.at("subject_id").get_ref<const std::string&>();
    const auto& cat=row(current,"cats",id);
    const auto& context=request.at("selection_context");
    const auto rooms=context.at("batch_rooms").get<std::set<std::string>>();
    require(a.at("kind")=="DiscardLiveCat"&&cat.at("native_id64")==a.at("native_id64")&&
            cat.at("room_id")==a.at("source_room"),"Changed disposition target");
    const auto review=evaluate(current,context.at("policy"),context.at("tasks"),&rooms,&id);
    require(review.at("actions").size()==1&&review.at("actions").front().at("subject_id")==id,
        "Current resident is protected or ineligible");
    expected=std::move(current);
    receipt["called_index"]=steps.size();
    receipt["game_writes"]=true;
    apply(a);
    waiting=true;
    stopped=false;
    return false;
}
json review_disposition(const json& snapshot,const json& policy,const json& tasks,const std::set<std::string>& rooms) {
    native_scope(snapshot,false);
    auto report=evaluate(snapshot,policy,tasks,&rooms);
    report.erase("actions");
    for(auto key:{"save_id","day","state_version"})report[key]=snapshot.at(key);
    report["session_id"]=snapshot.at("source").at("session_id");
    report["managed_rooms"]=rooms;
    report["policy"]=policy;
    return report;
}
json disposition_preview(const json& snapshot,const json& policy_input,const json& task_input) {
    native_scope(snapshot);
    return evaluate(snapshot,policy_input,task_input,nullptr);
}
static json process_disposition(const json& request,const json& published,const ManagementRead& read,const ManagementApply* apply) {
    json result={{"schema_version",1},{"request_id",request.value("request_id","")},{"success",false},{"game_writes",false},{"results",json::array()}};
    try {
        if(!apply)require(request.at("execute")==false&&request.at("actions").size()==1&&
            request.at("selection_context").contains("managed_rooms")&&!request.value("save_house",false)&&
            !request.contains("planner_context")&&!request.contains("furniture_context"),"Only read-only single-cat review is available");
        native_scope(published,apply!=nullptr);
        require(request.at("schema_version")==1&&!request.at("request_id").get<std::string>().empty(),"Invalid disposition request identity");
        require(request.at("session_id")==published.at("source").at("session_id")&&request.at("save_id")==published.at("save_id")&&
            request.at("day")==published.at("day")&&request.at("state_version")==published.at("state_version"),"Stale disposition preview");
        const auto& context=request.at("selection_context");
        require(context.at("schema_version")==1,"Unknown selection context schema");
        auto current=read();native_scope(current,apply!=nullptr);
        require(current.at("source").at("session_id")==request.at("session_id"),"Disposition session changed before review");
        require(same_gameplay_observation(current,published),"House changed since disposition preview");
        const auto& actions=request.at("actions");require(actions.is_array()&&actions.size()<=512,"Invalid disposition action list");
        std::set<std::string> seen;auto predicted=current;
        const auto eligible=[&](const json& s,const json& action) {
            require(action.at("kind")=="DiscardLiveCat","Disposition supports live discard only");
            if(context.contains("managed_rooms")){
                require(actions.size()==1,"Studio review covers one resident only");
                const auto& c=row(s,"cats",action.at("subject_id").get<std::string>());
                require(c.at("native_id64")==action.at("native_id64")&&c.at("room_id")==action.at("source_room")&&
                    context.at("managed_rooms").get<std::set<std::string>>().contains(c.at("room_id").get<std::string>()),
                    "Reviewed cat identity or managed room changed");
            }
            const auto rooms=context.value("batch_rooms",context.value("managed_rooms",std::set<std::string>{}));
            const bool scoped=context.contains("batch_rooms")||context.contains("managed_rooms");
            if(context.contains("batch_rooms")){
                const auto& c=row(s,"cats",action.at("subject_id").get<std::string>());
                require(c.at("native_id64")==action.at("native_id64")&&c.at("room_id")==action.at("source_room"),
                    "Batch identity or room changed");
            }
            const auto& subject=action.at("subject_id").get_ref<const std::string&>();
            const auto preview=evaluate(s,context.at("policy"),context.at("tasks"),scoped?&rooms:nullptr,&subject);
            require(std::any_of(preview.at("actions").begin(),preview.at("actions").end(),[&](const json& a){return a.at("subject_id")==action.at("subject_id");}),
                "Cat has protected/unknown value or the live-discard policy is disabled");
        };
        for(const auto& a:actions) {
            require(seen.insert(a.at("subject_id").get<std::string>()).second,"Duplicate disposition subject");
            eligible(predicted,a);remove_predicted(predicted,a.at("subject_id"));
        }
        const bool execute=request.at("execute").get<bool>();result["preview_only"]=!execute;result["actions"]=actions;
        if(apply&&execute)for(const auto& a:actions) {
            const auto next=read();native_scope(next);
            require(same_gameplay_observation(next,current),"House changed between disposition actions");
            eligible(next,a);result["called_index"]=result.at("results").size();result["game_writes"]=true;(*apply)(a);
            auto after=read();verify_removal(next,after,a.at("subject_id"));
            require(after.at("source").at("session_id")==request.at("session_id"),"Disposition session changed after action");
            result["results"].push_back({{"action",a},{"success",true},{"verified",true}});current=std::move(after);
        }
        result["success"]=true;
    }catch(const std::exception& e){result["error"]=e.what();}
    return result;
}
json run_disposition_request(const json& request,const json& published,const ManagementRead& read,const ManagementApply& apply) {
    return process_disposition(request,published,read,&apply);
}
json preview_single_resident(const json& request,const json& published,const ManagementRead& read) {
    return process_disposition(request,published,read,nullptr);
}
}
