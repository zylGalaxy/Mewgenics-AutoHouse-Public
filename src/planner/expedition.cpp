#include "autohouse/expedition.h"
#include "autohouse/all7_routes.h"
#include "autohouse/beta_target.h"
#include "autohouse/beta_inheritance.h"
#include "autohouse/donor_targets.h"
#include <algorithm>

namespace autohouse {
using nlohmann::json;
namespace {
bool all7(const Cat& c) {
    return std::all_of(c.base_stats.begin(),c.base_stats.end(),[](auto v){return v==7;});
}
using IDs=std::set<std::string>;
// Inventory only. A donor can be reserved for another task, and availability
// of all components does not prove that a particular cross will work.
json donor_inventory(const House& house,const Profile& profile,unsigned required,unsigned available) {
    const auto targets=missing_donor_targets(profile,{});
    std::map<std::string,IDs> sources;
    for(const auto& key:targets)sources[key];
    IDs males,females,other;
    for(const auto& c:house.cats) {
        if(!available_donor(c))continue;
        const auto missing=missing_donor_targets(profile,{&c});
        for(const auto& key:targets)if(std::find(missing.begin(),missing.end(),key)==missing.end())
            sources.at(key).insert(c.id);
        if(!missing.empty())continue;
        if(c.breeding_type==BreedingType::ordinary&&c.sex==Sex::male)males.insert(c.id);
        else if(c.breeding_type==BreedingType::ordinary&&c.sex==Sex::female)females.insert(c.id);
        else other.insert(c.id);
    }
    const auto limit=std::min<std::size_t>(required,std::min(males.size(),females.size()));
    return {{"sources",sources},{"ordinary_males",males},{"ordinary_females",females},{"other_breeders",other},
            {"sex_balance_shortfall",required-limit},{"matching_shortfall",limit>available?limit-available:0u}};
}
json bind_parents(const json& plan,const House& h,const json& snapshot,const PlannerSettings& settings,IDs& parents) {
    const auto& session=snapshot.at("source").at("session_id");
    if(!session.is_string()||session.get_ref<const std::string&>().empty()||h.version.empty()||
        plan.at("source_session_id")!=session||plan.at("save_id")!=h.save_id||plan.at("day")!=h.day||
        plan.at("game_build_id")!=h.game_build_id||plan.at("executable_sha256")!=h.executable_sha256||
        plan.at("state_version")!=h.version||plan.at("report_kind")!="offline_m3_room_plan"||
        plan.at("game_writes")!=false||plan.at("status")!="offline_feasible"||
        !plan.contains("final_selection")||!plan.at("final_selection").at("selected_layout").is_string())
        throw std::runtime_error("No matching feasible daily layout. Review rooms and capacity.");
    const auto layout=plan.at("final_selection").at("selected_layout").get<std::string>();
    const auto& selected=plan.at(layout);
    if(selected.at("feasible")!=true||plan.at("final_assignment")!=selected.at("assignment")||
        !selected.at("matched_pairs").is_array()||plan.at("action_preview").at("selected_layout")!=layout)
        throw std::runtime_error("Inconsistent daily assignment");
    std::map<std::string,std::string> assignment;
    for(const auto& row:selected.at("assignment"))
        if(!assignment.emplace(row.at("cat_id"),row.at("room_id")).second)
            throw std::runtime_error("Duplicate daily assignment");
    IDs seen,eligible;
    const auto managed=settings.managed_rooms();
    for(const auto& cat:h.cats)if(cat.alive==true&&!cat.stray&&cat.breeding_eligible==true&&managed.contains(cat.room_id))
        eligible.insert(cat.id);
    for(const auto& pair:selected.at("matched_pairs")) {
        const auto room=pair.at("room_id").get<std::string>();
        for(const auto* key:{"parent_a","parent_b"}) {
            const auto id=pair.at(key).get<std::string>();
            if(!managed.contains(room)||!eligible.contains(id)||!seen.insert(id).second||assignment.at(id)!=room)
                throw std::runtime_error("Invalid parent or mismatched room in daily layout");
        }
    }
    parents.insert(seen.begin(),seen.end());
    return {{"layout",layout},{"session_id",session},{"state_version",h.version},
        {"moves",plan.at("action_preview").at("actions").size()},{"pairs",selected.at("matched_pairs")}};
}
}
json expedition_planning_input(const json& snapshot){
    // The general daily executor cannot assume that boxed cats are away.
    // Only the read-only expedition forecast excludes confirmed occupants.
    IDs boxed;
    for(const auto& c:snapshot.at("cats")){
        if(c.at("in_adventure_box")==false&&c.at("room_id")!="AdventureBox")continue;
        if(c.at("in_adventure_box")!=true||c.at("room_id")!="AdventureBox"||c.at("location_kind")!="room"||
           c.at("native_resident_history")!=true||c.at("alive")!=true||c.at("stray")!=false||
           !boxed.insert(c.at("id").get<std::string>()).second)
            throw std::runtime_error("Unconfirmed expedition occupant");
    }
    bool seen=false;
    for(const auto& aux:snapshot.value("auxiliary_locations",json::array()))if(aux.at("id")=="AdventureBox"){
        if(seen||aux.at("cat_count")!=boxed.size())throw std::runtime_error("Conflicting expedition count");
        seen=true;
    }
    if(!boxed.empty()&&!seen)throw std::runtime_error("Missing expedition count");
    if(snapshot.contains("expedition_box")){
        const auto& box=snapshot.at("expedition_box");
        IDs slots;
        for(const auto& id:box.at("slots"))if(!id.is_null()&&!slots.insert(id.get<std::string>()).second)
            throw std::runtime_error("Duplicate expedition slot");
        if(box.at("consistent")!=true||box.at("slots").size()!=4||slots!=boxed||
           box.at("members").size()!=boxed.size()||box.at("members").get<IDs>()!=boxed)
            throw std::runtime_error("Conflicting expedition occupants");
    }
    auto input=snapshot;
    if(!boxed.empty()){
        auto& cats=input.at("cats");
        cats.erase(std::remove_if(cats.begin(),cats.end(),[&](const auto& c){
            return c.at("in_adventure_box")==true;
        }),cats.end());
        input["expedition_forecast_excluded"]=boxed;
    }
    return input;
}

json expedition_preview(const json& snapshot,const Policy& policy,const PlannerSettings& rooms,
    const RuleSet& rules,const json& options,const json* daily_plan) {
    const bool require_all7=options.value("require_all7",true);
    const bool strict=options.at("reject_disorders").get<bool>();
    if(!policy.asset_library_initialized||snapshot.at("complete")!=true||snapshot.at("snapshot_kind")!="live_house"||
       snapshot.at("game_build_id")!=rules.game_build_id||rules.executable_sha256.empty()||
       rules.executable_sha256!=beta_executable_sha256(rules.game_build_id)||
       snapshot.at("source").at("executable_sha256")!=rules.executable_sha256)
        throw std::runtime_error("Incomplete or mismatched expedition inputs");
    auto house=house_from_json(snapshot);
    apply_rules(house,rules);
    auto locked=rooms.task_ids;
    locked.insert(rooms.safe_ids.begin(),rooms.safe_ids.end());
    const auto tracking=snapshot.value("runtime_task_tracking",json::object());
    if(tracking.value("in_scope",false)) {
        if(!tracking.value("ready",false))throw std::runtime_error("Task protections unavailable");
        for(const auto& id:tracking.at("protected_ids"))locked.insert(id.get<std::string>());
    }
    const auto managed=rooms.managed_rooms();
    std::map<std::string,const json*> raw;
    for(const auto& row:snapshot.at("cats"))
        if(!raw.emplace(row.at("id").get<std::string>(),&row).second)throw std::runtime_error("Duplicate cat");
    json excluded=json::object();
    std::erase_if(house.cats,[&](const Cat& c){
        const auto& row=*raw.at(c.id);
        const char* reason=nullptr;
        if(c.alive!=true)reason=c.alive==false?"dead":"unknown_liveness";
        else if(c.stray)reason="stray";
        else if(c.in_adventure_box||c.room_id=="AdventureBox")reason="boxed";
        else if(c.room_id=="HousePipe")reason="pending_delivery";
        else if(!c.housed()||row.value("location_kind","")!="room")reason="outside";
        else if(!managed.contains(c.room_id))reason="manual_room";
        else if(!row.contains("in_adventure_box")||row.at("in_adventure_box")!=false||
                !row.contains("native_resident_history")||row.at("native_resident_history")!=true||
                c.native_id64.empty())reason="unknown_resident";
        if(reason)excluded[c.id].push_back(reason);
        return reason!=nullptr;
    });
    std::map<std::string,std::pair<IDs,IDs>> held;
    json inheritance=json::object();
    for(const auto& c:house.cats){
        held.emplace(c.id,std::pair{c.displayed_skills,c.displayed_passives});
        if(c.skills_known)inheritance[c.id]["active"]=c.skills;
        if(c.passives_known)inheritance[c.id]["passive"]=c.passives;
    }
    auto assets=analyze_assets(house,policy);
    // Match the expansion requirement: a shared parent cannot fill two pair slots.
    for(auto& row:assets.at("profiles")){
        const auto profile=std::find_if(policy.profiles.begin(),policy.profiles.end(),
            [&](const Profile& p){return row.at("id")==p.id;});
        if(profile==policy.profiles.end())throw std::logic_error("Missing expedition profile");
        const auto required=(profile->minimum_breeders+1)/2;
        const auto available=row.at("maximum_disjoint_ordinary_pairs").get<unsigned>();
        row["ordinary_pair_deficit"]=required>available?required-available:0u;
        const auto inventory=donor_inventory(house,*profile,required,available);
        row["selection_sources"]=inventory.at("sources");
        if(required>available||row.at("carrier_deficit")!=0||row.at("breeder_deficit")!=0||row.at("young_deficit")!=0)
            row["donor_inventory"]=inventory;
    }
    auto blocked=assets.at("protected_cats");
    IDs roster;
    if(policy.protect_all7_routes)
        for(const auto& id:seven_stock(house,snapshot,policy,roster))
            blocked[id].push_back(roster.contains(id)?"all7_squad":"all7_bridge");
    json counts={{"eligible",0},{"all7",0},{"healthy",0},{"strict",0}};
    json pool=json::array(),fallback=json::array();
    const auto free_slots=options.value("strip_free_slots",0u);
    if(free_slots>4)throw std::runtime_error("Invalid expedition capacity");
    const auto bridges=free_slots&&!policy.protect_all7_routes
        ?seven_stock(house,snapshot,policy,roster):IDs{};
    const auto inc=[&](const char* k){counts[k]=counts[k].get<int>()+1;};
    auto parents=options.value("planned_parents",IDs{});
    const auto binding=daily_plan?bind_parents(*daily_plan,house,snapshot,rooms,parents):json(nullptr);
    for(const auto& c:house.cats) {
        const auto& row=*raw.at(c.id);
        const auto reject=[&](const char* reason){excluded[c.id].push_back(reason);};
        const bool unlocked=!c.locked&&row.contains("user_protected")&&row.at("user_protected")==false;
        if(!unlocked)reject(c.locked?"manual_lock":"unknown_lock");
        if(c.expedition_eligible!=true)reject(c.expedition_eligible==false?"not_eligible":"eligibility_unknown");
        const bool eligible=unlocked&&c.expedition_eligible==true;
        if(eligible)inc("eligible");
        const bool perfect=all7(c);
        if(eligible&&perfect)inc("all7");
        if(!perfect&&require_all7)reject("not_all7");
        const bool uninjured=row.contains("injured")&&row.at("injured")==false;
        const bool no_defects=row.contains("birth_defects")&&row.at("birth_defects")==json::array();
        if(!uninjured)reject(row.contains("injured")&&row.at("injured")==true?"injured":"injury_unknown");
        if(!no_defects)reject(row.contains("birth_defects")&&row.at("birth_defects").is_array()?"birth_defect":"defects_unknown");
        if(eligible&&perfect&&uninjured&&no_defects){
            inc("healthy");
            if(c.disorders_known&&c.disorders.empty())inc("strict");
        }
        if(!eligible||(!perfect&&require_all7)||!uninjured||!no_defects)continue;
        if(locked.contains(c.id))blocked[c.id].push_back("task_or_safe");
        if(c.retired||!row.contains("retired")||row.at("retired")!=false)blocked[c.id].push_back("retired_or_unknown");
        if(strict&&!c.disorders.empty())blocked[c.id].push_back("disorder");
        if(row.contains("is_kitten")&&row.at("is_kitten")==true)blocked[c.id].push_back("kitten");
        if(!c.disorders_known||!c.breeding_eligible.has_value()||!c.age||!c.skills_known||!c.passives_known||
           !row.contains("is_kitten")||!row.at("is_kitten").is_boolean())blocked[c.id].push_back("health_or_unknown");
        if(parents.contains(c.id))blocked[c.id].push_back("planned_parent");
        if(blocked.contains(c.id))continue;
        const auto& [skills,passives]=held.at(c.id);
        pool.push_back({{"id",c.id},{"name",c.name},{"native_id64",c.native_id64},{"origin",c.room_id},{"all7",perfect},
            {"skills",skills},{"passives",passives},{"matches",json::array()}});
    }
    // A non-donor may still be the only suitable mate for a target donor.
    // Apply this only to reviewed individual picks, never relax hard exclusions.
    if(free_slots){
        json ordinary=json::array();
        for(auto& row:pool){
            const auto id=row.at("id").get<std::string>();
            const auto loss=asset_removal_blocker(house,policy,id,&assets);
            if(!loss.empty()||bridges.contains(id)){
                row["breeding_risk"]=loss.empty()?"all7_pair":"donor_pair";
                fallback.push_back(std::move(row));
            }else ordinary.push_back(std::move(row));
        }
        pool=std::move(ordinary);
        if(pool.size()<free_slots)
            for(auto& row:fallback)pool.push_back(std::move(row));
        else for(const auto& row:fallback)
            excluded[row.at("id").get<std::string>()].push_back("breeding_reserve");
    }
    for(const auto& [id,row]:raw){
        if(locked.contains(id))excluded[id].push_back(rooms.safe_ids.contains(id)?"safe_list":"task");
        if(parents.contains(id))excluded[id].push_back("planned_parent");
        if(blocked.contains(id))for(const auto& reason:blocked.at(id)){
            if(reason=="task_or_safe"||reason=="planned_parent")continue;
            auto& reasons=excluded[id];
            if(std::find(reasons.begin(),reasons.end(),reason)==reasons.end())reasons.push_back(reason);
        }
    }
    if(policy.sustain_squad){
        counts["reserved_squad"]=roster.size();
        counts["missing_for_four"]=pool.size()>=4?0:4-pool.size();
        if(rooms.stock>=0&&rooms.demand>0){
            counts["food_nights"]=rooms.stock/rooms.demand;
            counts["food_per_night"]=rooms.demand;
        }
    }
    return {{"day",house.day},{"save_id",house.save_id},{"game_build_id",rules.game_build_id},{"excluded",excluded},{"inheritance_inputs",inheritance},
        {"state_version",snapshot.value("state_version",json(nullptr))},{"session_id",snapshot.at("source").value("session_id","")},{"game_writes",false},{"execution_eligible",false},{"counts",counts},{"protected",blocked},
        {"planned_parents",parents},{"daily_plan",binding},{"pool",pool},
        {"tasks_observed",tracking.value("in_scope",false)},{"profiles",assets.at("profiles")},{"donor_stock",assets.at("donor_stock")}};
}
}
