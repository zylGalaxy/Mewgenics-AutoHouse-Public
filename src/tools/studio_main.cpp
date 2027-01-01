#include "autohouse/beta_target.h"
#include "autohouse/catalog.h"
#include "autohouse/evolution.h"
#include "autohouse/diagnostics.h"
#include "autohouse/disposition.h"
#include "autohouse/planner.h"
#include "autohouse/snapshot.h"
#include <algorithm>
#include <fstream>
#include <iostream>
#include <regex>

namespace {
using namespace autohouse;
using nlohmann::json;
using std::string;

json read(const std::filesystem::path& path) {
    if(std::filesystem::file_size(path)>64000000)throw std::runtime_error("Oversized configuration");
    std::ifstream in(path);
    return json::parse(in);
}
string text(const json& entry,const char* key) {
    const auto& value=entry.at(key);
    auto result=value.at("zh-cn").get<string>();
    if(result.empty())result=value.at("en");
    return result;
}
bool legal_skill(const Catalog& catalog,const string& kind,const string& id) {
    if(id.empty()||id=="None"||id.find("PLACEHOLDER")!=string::npos||
       (kind=="passives"&&id=="SkillShare")||
       (kind=="abilities"&&beta_inherited_active_id(id)!=id))return false;
    const auto* entry=catalog.find(kind,id);
    if(!entry)return false;
    const auto name=text(*entry,"name");
    if(name.empty()||name.find_first_not_of("? ")==string::npos||name=="？？？")return false;
    for(const auto& kv:entry->at("definition").at("entries"))
        if(kv.at("key")=="variant_of"||(kv.at("key")=="template"&&kv.at("value")=="placeholder"))return false;
    return true;
}
json model(const json& snap,const Catalog& catalog,const House& h) {
    json library=json::array(),cats=json::array(),rooms=json::array();
    std::map<std::pair<string,string>,unsigned> owned;
    for(const auto& cat:h.cats) {
        auto p=profile_from_cat(cat,"cat:"+cat.id);
        const bool resident=cat.alive==true&&!cat.stray&&cat.housed()&&!cat.in_adventure_box;
        p.skills=cat.skills;p.passives=cat.passives;
        const auto filter=[&](auto& ids,const string& kind){
            std::erase_if(ids,[&](const string& id){return !resident||!legal_skill(catalog,kind,id);});
            for(const auto& id:ids)++owned[{kind,id}];
        };
        filter(p.skills,"abilities");
        filter(p.passives,"passives");
        const auto traits=resident?evolution_slots(cat.physical_parts).at("traits"):json::object();
        for(auto& ids:p.allowed){
            std::erase_if(ids,[&](const string& id){return !traits.contains(id);});
            for(const auto& id:ids)++owned[{"mutations",id}];
        }
        cats.push_back({{"id",cat.id},{"name",cat.name},{"room",cat.room_id},{"alive",cat.alive==true},
            {"resident",resident},{"stray",cat.stray},{"locked",cat.locked},{"profile",profile_to_json(p)}});
    }
    for(const auto& [key,count]:owned){
        const auto& [kind,id]=key;
        const auto* v=catalog.find(kind,id);
        string description=v?text(*v,"description"):"Observed part · no catalog entry";
        if(v&&kind=="mutations"&&description.empty())description=v->at("definition").at("entries").dump();
        library.push_back({{"kind",kind},{"id",id},{"holders",count},
            {"slot",kind=="mutations"?id.substr(0,id.find(':')):""},
            {"name",v?text(*v,"name"):id},{"description",description}});
    }
    unsigned population=0;
    for(const auto& r:snap.at("rooms")) {
        const auto& rules=r.at("native_birth_rules");
        population+=r.at("resident_count").get<unsigned>();
        rooms.push_back({{"id",r.at("id")},{"count",r.at("resident_count")},
            {"stimulation",r.at("base_attributes").at("Stimulation")},
            {"comfort",rules.at("comfort_multiplier_for_population")},
            {"exempt",rules.contains("remove_kitten_limit")?rules.at("remove_kitten_limit"):json(nullptr)},
            {"blocked",rules.at("breed_suppression")==true||rules.at("prevent_kittens")==true}});
    }
    json limits=json::array();
    for(unsigned n:{5u,10u,20u,40u})limits.push_back({{"candidates",n},
        {"prefix",kitten_limit_27561992(snap.at("house_type").get<string>(),population,n)}});
    return {{"schema_version",1},{"save_id",h.save_id},{"day",h.day},{"game_build_id",h.game_build_id},
        {"catalog_version",catalog.data().at("catalog_version")},{"state_version",snap.at("state_version")},
        {"food",snap.at("food")},{"coins",snap.at("coins")},{"house_type",snap.at("house_type")},
        {"tracking",snap.value("runtime_task_tracking",json::object())},
        {"class_names",catalog.data().value("class_names",json::object())},
        {"selection",snap.value("expedition_selection",json(nullptr))},
        {"recovery",snap.value("expedition_recovery",json::array())},
        {"furniture_count",snap.at("furniture").size()},{"cats",std::move(cats)},{"rooms",std::move(rooms)},
        {"resident_library",true},{"session_id",snap.at("source").value("session_id","")},{"library",std::move(library)},{"limits",limits},{"game_writes",false}};
}

json compile_settings(const json& snap,const Catalog& catalog,const House& h,json rules,const json& cfg) {
    if(cfg.at("schema_version")!=1||cfg.at("save_id")!=h.save_id||cfg.at("game_build_id")!=h.game_build_id||
       cfg.at("catalog_version")!=catalog.data().at("catalog_version"))
        throw std::runtime_error("Save, build or catalog changed. Review targets first.");
    const auto& policy=cfg.at("policy");
    const auto p=policy_from_json(policy);
    const auto planner=planner_settings(snap,cfg.at("planner"));
    for(const auto& r:planner.rooms) {
        if(r.id=="Floor1_Small"&&r.role!="manual")throw std::runtime_error("Floor1_Small is manual");
        if(r.role!="manual"&&!r.capacity)throw std::runtime_error("Managed room has no capacity");
        if(r.exemption!="unknown")throw std::runtime_error("Exemptions must come from the game");
    }
    auto active=p.valuable_skills,passive=p.valuable_passives;
    auto parts=p.valuable_parts;
    for(const auto& goal:p.profiles) {
        active.insert(goal.skills.begin(),goal.skills.end());
        passive.insert(goal.passives.begin(),goal.passives.end());
        for(size_t i=0;i<parts.size();++i)parts[i].insert(goal.allowed[i].begin(),goal.allowed[i].end());
    }
    for(const auto& id:active)if(!legal_skill(catalog,"abilities",id))throw std::runtime_error("Invalid base skill: "+id);
    for(const auto& id:passive)if(!legal_skill(catalog,"passives",id))throw std::runtime_error("Invalid passive: "+id);
    json changes=json::object();
    for(const char* key:{"prefer_higher_stats","protect_parental_target_mutations","prefer_target_skills"})
        changes[key]=cfg.at("enhancements").at(key).get<bool>();
    json mutations=json::object();
    for(size_t i=0;i<parts.size();++i)for(const auto& id:parts[i]) {
        const auto* entry=catalog.find("mutations",id);
        if(entry&&entry->at("slot")!=slot_names[i])throw std::runtime_error("Mismatched target slot: "+id);
        if(!entry&&!std::any_of(h.cats.begin(),h.cats.end(),[&](const Cat& c){return c.parts[i].contains(id);}))
            throw std::runtime_error("Unresolved target part: "+id);
        if(entry&&changes.at("protect_parental_target_mutations")==true)
            mutations[slot_names[i]].push_back(entry->at("part_id"));
    }
    changes["target_mutation_ids"]=mutations;
    if(changes.at("prefer_target_skills")==true) {
        changes["target_active_ids"]=active;changes["target_passive_ids"]=passive;
    }
    rules["enhancements"]=changes;
    (void)rules_from_json(rules);
    changes["save_id"]=h.save_id;changes["schema_version"]=1;
    json cleanup={{"schema_version",1},{"save_id",h.save_id},{"cleanup_dead",cfg.at("cleanup_dead").get<bool>()},
        {"cleanup_poop",cfg.at("cleanup_poop").get<bool>()},{"room_scope",cfg.at("planner")}};
    json daily={{"schema_version",1},{"policy",policy},{"planner",cfg.at("planner")},{"rules",rules},
        {"samples",64},{"execute_moves",false},{"max_daily_disposals",0},{"max_daily_adoptions",0}};
    if(cfg.contains("evolution"))daily["husbandry"]={{"save_id",h.save_id},{"evolution",cfg.at("evolution")}};
    return {{"save_id",h.save_id},{"game_writes",false},{"daily",daily},{"cleanup",cleanup},{"enhancements",changes}};
}
}
int wmain(int argc,wchar_t** argv) try {
    const bool review=argc==7&&std::wstring_view(argv[6])==L"--review-disposition";
    if(argc!=5&&argc!=6&&!review)throw std::runtime_error("AutoHouseStudio snapshot catalog rules new-output [settings [--review-disposition]]");
    if(std::filesystem::exists(argv[4]))throw std::runtime_error("Output already exists");
    const auto snap=load_house_snapshot(argv[1]);
    const auto rules=read(argv[3]);
    auto h=house_from_json(snap);
    apply_rules(h,rules_from_json(rules));
    const auto cat=Catalog::load(argv[2]);
    if(h.game_build_id!=beta_build_27561992||h.executable_sha256!=beta_executable_sha256(h.game_build_id)||
        snap.at("complete")!=true||h.source_kind!="live_house"||cat.data().at("game_build_id")!=h.game_build_id||
        snap.at("catalog_annotation").at("catalog_version")!=cat.data().at("catalog_version")||
        !std::regex_match(h.save_id,std::regex("[A-Za-z0-9_-]{1,96}\\.sav")))
        throw std::runtime_error("Need complete build-matched live archive and catalog");
    if(review){
        const auto cfg=read(argv[5]);
        const auto daily=compile_settings(snap,cat,h,rules,cfg).at("daily");
        const auto planner=planner_settings(snap,daily.at("planner"));
        auto policy=daily.at("policy");
        policy["protected_ids"]=planner.with_stock_protection(policy_from_json(policy)).protected_ids;
        const json tasks={{"schema_version",1},{"save_id",h.save_id},{"tasks",json::array()}};
        write_json(argv[4],review_disposition(snap,policy,tasks,planner.managed_rooms()));
    }else write_json(argv[4],argc==5?model(snap,cat,h):compile_settings(snap,cat,h,rules,read(argv[5])));
    return 0;
} catch(const std::exception& e){std::cerr<<"AutoHouseStudio: "<<e.what()<<'\n';return 1;}
