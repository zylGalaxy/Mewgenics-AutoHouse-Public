#include "population_fixture.h"
#include "autohouse/evolution.h"
#include "autohouse/beta_target.h"
#include "autohouse/husbandry.h"
#include "autohouse/management.h"
#include <iostream>
#include <chrono>
using namespace autohouse;
using nlohmann::json;
namespace {
void verify_case(bool ok,const char* msg){if(!ok)throw std::runtime_error(msg);}
template<class F>void rejects(F f){try{f();}catch(const std::exception&){return;}throw std::runtime_error("Expected rejection");}
json part(json& s,int i,int value){
    auto& p=s["cats"][i]["physical_parts"][2];
    p["part_id"]=value;p["lookup_part_id"]=value;p["native_definition_type"]=value>0?3:0;
    return p;
}
}
int main(int argc,char** argv)try{
    DailyPlanConfig cfg{};
    cfg.rules.game_build_id="27561992";cfg.rules.executable_sha256=beta_executable_sha256(cfg.rules.game_build_id);
    cfg.policy.asset_library_initialized=true;
    cfg.husbandry={{"save_id","synthetic.sav"},{"evolution",{{"enabled",true},{"moves",2},{"reserve",1}}}};
    auto s=test::population_fixture(cfg.rules);
    s["save_id"]="synthetic.sav";s["house_scene_ready"]=true;s["state_version"]=1;
    s["house_type"]="House1";s["source"]["session_id"]="session";
    cfg.planner={{"rooms",json::array()}};
    for(auto& r:s["rooms"]){
        bool a=r["id"]=="A";
        cfg.planner["rooms"].push_back({{"id",r["id"]},{"role",a?"safe":"mutation"},{"capacity",6},{"safe",true}});
        r["effects"]=json::array();
        r["base_attributes"]={{"Health",2},{"Comfort",3},{"Evolution",a?0:26}};
        r["native_birth_rules"]["breed_suppression"]=true;
    }
    for(auto& c:s["cats"]){
        c["native_id64"]="key-"+c["id"].get<std::string>();c["injured"]=false;c["in_adventure_box"]=false;
        c["location_kind"]="room";c["user_protected"]=false;c["disorder_slots"]=json::array();
        for(auto& p:c["physical_parts"]){
            p["native_index_enabled"]=true;p["lookup_part_id"]=p["part_id"];
        }
    }
    const auto first=s;
    const auto base=observe_evolution(s,cfg,nullptr);
    verify_case(base["holds"].empty()&&base["events"].empty(),"first observation");
    verify_case(observe_evolution(s,cfg,base)==base,"idempotent");
    auto initial=evolution_review(s,cfg,base);
    verify_case(initial["moves"].size()==2&&initial["moves"][0]["reason"]=="explore","safe admissions");
    auto low=s;low["food"]=0;
    verify_case(evolution_review(low,cfg,base)["moves"].empty(),"shortage");
    auto enemy=s;
    enemy["verified_enemies"]=json::array({{"A0","B1"},{"A1","B1"}});
    verify_case(evolution_review(enemy,cfg,base)["moves"].empty(),"enemies");
    auto broken=s;broken["cats"][0]["native_id64"]="replaced";
    rejects([&]{observe_evolution(broken,cfg,base);});
    broken=first;broken["day"]=9;rejects([&]{observe_evolution(broken,cfg,base);});
    broken=first;broken["save_id"]="other.sav";rejects([&]{observe_evolution(broken,cfg,base);});
    auto parts=s["cats"][0]["physical_parts"];
    parts[5]["native_definition_type"]=3;
    auto slots=evolution_slots(parts);
    verify_case(slots["occupied"]==json::array({"arms"}),"one side blocks paired slot");
    parts[5]["native_definition_type"]=0;parts[5]["native_index_enabled"]=false;
    verify_case(evolution_slots(parts)["unknown"]==json::array({"arms"}),"disabled raw index");
    s=first;s["day"]=11;part(s,2,407);
    auto next=observe_evolution(s,cfg,base);
    verify_case(next["events"].size()==1&&next["events"][0]["cause"]=="overnight"&&
        s["cats"][2]["disposal_blocked"]==true&&house_from_json(s).cats[2].locked,"protected before planning");
    verify_case(observe_evolution(s,cfg,next)==next,"no duplicate receipt");
    const auto a=evolution_review(s,cfg,next);
    verify_case(a.at("moves").at(0).at("id")=="B0"&&a["moves"][0]["reason"]=="safeguard","rescue precedes admission");
    auto full=cfg;full.planner["rooms"][0]["capacity"]=2;
    auto full_report=evolution_review(s,full,next);
    verify_case(full_report["moves"].empty()&&full_report["blocked"].contains("B0"),"full safe destination");
    auto locked=s;locked["cats"][2]["user_protected"]=true;
    verify_case(evolution_review(locked,cfg,next)["blocked"].contains("B0"),"move lock retains hold");
    auto changed=s;changed["cats"][2]["room_id"]="A";
    auto moved=observe_evolution(changed,cfg,next);
    verify_case(moved["holds"]["B0"]["first_outside"]==11&&moved["events"].size()==1,"confirmed manual exit");
    auto release=json{{"reviews",json::array({{{"id","B0"},{"native_id64","key-B0"},{"day",11},
                  {"revision",next["revision"]},{"confirm",true},{"op","release"}}})}};
    rejects([&]{observe_evolution(changed,cfg,moved,release);});
    auto raw=first;raw["day"]=11;part(raw,2,407);
    verify_case(observe_evolution(raw,cfg,next,release)["holds"].empty(),"explicit release");
    auto dead=first;dead["day"]=12;part(dead,2,407);dead["cats"][2]["alive"]=false;
    auto lost=observe_evolution(dead,cfg,next);
    verify_case(lost["holds"]["B0"]["status"]=="lost"&&cleanup_actions(dead,true,false).empty(),"death stays protected");
    auto gap=first;gap["day"]=13;part(gap,2,407);
    verify_case(observe_evolution(gap,cfg,base)["events"][2]["cause"]=="gap","gap unknown");
    auto trip=first;trip["day"]=11;part(trip,2,407);
    json evidence={{"returns",{{"B0",{{"native_id64","key-B0"},{"save_id","synthetic.sav"},{"day",11}}}}}};
    verify_case(observe_evolution(trip,cfg,base,evidence)["events"][0]["cause"]=="adventure_return","return provenance");
    auto batch=first;
    auto policy=cfg;Profile g;g.id="only";g.skills.insert("Flash");policy.policy.profiles.push_back(g);
    batch["cats"][2]["active_skill_slots"]=batch["cats"][3]["active_skill_slots"]=json::array();
    const auto decision=evolution_review(batch,policy,base);
    verify_case(decision["moves"].empty(),"whole combination reserve");
    if(argc==2){
        auto root=std::filesystem::path(argv[1])/std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        auto before=first;persist_evolution(before,cfg,root);
        auto after=first;after["day"]=11;part(after,2,407);persist_evolution(after,cfg,root);
        verify_case(after["evolution"]["holds"].contains("B0"),"persistent observation");
        auto stale=first;persist_evolution(stale,cfg,root);
        verify_case(stale["evolution"]["ready"]==false&&stale["management_ready"]==false&&
             stale["cats"][0]["disposal_blocked"]==true,"fail closed on rollback");
    }
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
