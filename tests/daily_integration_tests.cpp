#include "population_fixture.h"
#include "autohouse/runtime_schedule.h"
#include "autohouse/beta_target.h"
#include "autohouse/beta_inheritance.h"
#include "autohouse/daily_cleanup.h"
#include "autohouse/daily_plan.h"
#include "autohouse/reviewed_plan.h"
#include <iostream>
using namespace autohouse;
using nlohmann::json;
namespace {
void check(bool ok,const char* message) {if(!ok)throw std::runtime_error(message);}
void members(json& s) {
    for(auto& room:s["rooms"]) {
        auto& ids=room["cat_ids"]=json::array();
        for(const auto& cat:s["cats"])if(cat["room_id"]==room["id"])ids.push_back(cat["id"]);
        room["resident_count"]=ids.size();
    }
}
void run(unsigned mask) {
    RuleSet rules;
    rules.game_build_id="27388741";
    rules.executable_sha256=beta_executable_sha256(rules.game_build_id);
    rules.prefer_higher_stats=mask&1;
    rules.prefer_target_skills=mask&6;
    if(mask&2)rules.target_active_ids={"Flash"};
    if(mask&4)rules.target_passive_ids={"Barbed"};
    if(mask&8){rules.protect_parental_target_mutations=true;rules.target_mutation_ids[1]={1};}
    const auto enhancements=beta_enhancement_settings(rules);
    auto s=test::population_fixture(rules);
    s["birth_enhancements"]=enhancements;
    s["source"]["session_id"]="offline";s["source"]["live_memory"]=true;
    s["save_id"]="fixture.sav";
    s["state_version"]=3;
    s["planning_ready"]=false;
    s["management_ready"]=s["house_scene_ready"]=true;
    s["furniture"]=json::array();
    json planner={{"seed",42},{"iterations",100},{"competition_scoring",true},{"adaptive_rooms",true}};
    for(auto& room:s["rooms"]) {
        room["effective_attributes"]={{"Comfort",0.},{"Stimulation",0.}};
        room["native_birth_rules"]["source"]="fixture";
        room["native_birth_rules"]["comfort_cache_matches_population"]=true;
        planner["rooms"].push_back({{"id",room["id"]},{"role","breeding"},{"safe",true},
            {"breeding",true},{"capacity",3},{"pair_capacity",2}});
    }
    for(auto& cat:s["cats"]) {
        cat["retired"]=false;cat["native_id64"]="native-"+cat.at("id").get<std::string>();
        cat["room_id"]=cat["sex_code"]==0?"A":"B";
        cat["location_kind"]="room";cat["in_adventure_box"]=false;cat["user_protected"]=false;
        cat["passive_slots"].push_back({{"id","Barbed"},{"tier",1}});
    }
    members(s);
    const json policy={{"asset_library_initialized",true},{"selection",{{"all7",true}}}};
    json input={{"schema_version",1},{"samples",56},{"coverage_days",7},{"move_cost",.01},
        {"policy",policy},{"planner",planner},{"max_daily_adoptions",1},{"max_daily_disposals",1},
        {"rules",{{"game_build_id",rules.game_build_id},{"executable_sha256",rules.executable_sha256},
            {"enhancements",enhancements}}}};
    input["population_validation"]={{"trials",4},{"seed",77},{"workers",2},{"maturity_days",2},
        {"senior_age",30},{"daily_food",500},{"daily_moves",3},{"cooldown_days",3},
        {"senior_daily_mortality",0.},{"max_route_kinship",.35},{"move_cost",.01}};
    if(mask==0) {
        auto manual=input;
        manual["auto_plan_once_per_day"]=false;
        check(!daily_plan_config(manual).auto_plan_once_per_day&&daily_plan_config(input).auto_plan_once_per_day,
            "daily automation opt out");
        manual["auto_plan_once_per_day"]="false";
        bool rejected=false;try{daily_plan_config(manual);}catch(const std::runtime_error&){rejected=true;}
        check(rejected,"boolean automation setting");
        RuntimeSchedule cadence;
        check(cadence.should_plan(560,true)&&!cadence.should_plan(560,false),"once per day when enabled");
        cadence.restore({{"schema_version",1},{"day",560},{"save_id","slot"},{"game_build_id","build"}},"slot","build");
        check(!cadence.should_plan(560,true)&&cadence.should_plan(561,true),"restart cannot replay automatic planning");
        check(cadence.input(10,false,false,true,false)&&cadence.should_plan(560,false),"manual preview when disabled");
        cadence.manual=false;
        check(!cadence.input(11,false,false,true,false)&&!cadence.manual,"held key cannot repeat");
        cadence.input(12,false,false,false,false);
        check(!cadence.input(13,false,false,true,true)&&!cadence.manual,"busy requests are not queued");
        auto travel=input;
        travel["population_validation"]["expeditions"]=json::array({
            {{"start_night",1},{"away_nights",3},{"cat_ids",{"A0"}}}});
        bool refused=false;
        try{daily_plan_config(travel);}catch(const std::runtime_error&){refused=true;}
        check(refused,"hypothetical travel cannot drive the daily planner");
        auto visitor=input;
        visitor["population_validation"]["initial_adoptions"]=1;
        refused=false;
        try{daily_plan_config(visitor);}catch(const std::runtime_error&){refused=true;}
        check(refused,"hypothetical adoptions cannot drive the daily planner");
        for(const auto& key:{"workers","seed","move_cost","trials"}) {
            auto invalid=input;
            invalid["population_validation"][key]=std::string_view(key)=="seed"?42:0;
            bool failed=false;
            try{daily_plan_config(invalid);}catch(const std::runtime_error&){failed=true;}
            check(failed,"bad dynamic settings");
        }
    }
    auto config=daily_plan_config(input);
    require_daily_runtime_rules(config.rules,rules.game_build_id,rules.executable_sha256,rules,true);
    const Catalog catalog(json{{"schema_version",1},{"catalog_version","fixture"},
        {"game_build_id",rules.game_build_id},{"categories",json::object()}});
    const auto sha=rules.executable_sha256;
    const DailyCleanupConfig cleanup{"fixture.sav",true,true};
    auto journal=open_daily_cleanup(cleanup,sha,nullptr);
    auto clean=prepare_daily_cleanup(cleanup,journal,s,3,&config);
    const auto noop=[](const json& run) {
        check(run.at("request").at("actions").empty(),"Unexpected population change");
        return json{{"request_id",run.at("request").at("request_id")},{"success",true},
            {"preview_only",false},{"game_writes",false},{"results",json::array()}};
    };
    finish_daily_cleanup(clean,noop(clean),s);
    journal["runs"].push_back(clean);
    check(daily_plan_after_cleanup(s,journal),"cleanup gate");
    for(auto phase:{DailyStockAction::dispose,DailyStockAction::adopt}) {
        auto stock=open_daily_stock(cleanup.save_id,sha,phase,nullptr);
        auto row=prepare_daily_stock(config,stock,s,phase);
        finish_daily_stock(row,noop(row),s);
        stock["runs"].push_back(row);
        check(daily_stock_ready(stock,s),"population gate");
    }
    auto wrong=s;
    wrong["birth_enhancements"]["prefer_higher_stats"]=!rules.prefer_higher_stats;
    bool rejected=false;
    try {build_daily_plan(wrong,config,catalog);}catch(const std::runtime_error&){rejected=true;}
    check(rejected,"stale enhancement observation");
    const auto report=build_daily_plan(s,config,catalog);
    if(mask==0)for(unsigned horizon:{30u,60u}) {
        auto extended=input;
        extended["samples"]=120;
        extended["coverage_days"]=horizon;
        bool short_run=false;
        try{daily_plan_config(extended);}catch(const std::runtime_error&){short_run=true;}
        check(short_run,"cannot confirm long plan with a fortnight");
        extended["population_validation"]["days"]=horizon;
        extended["population_validation"]["replan_after_first"]=true;
        const auto proposal=build_daily_plan(s,daily_plan_config(extended),catalog);
        check(proposal.at("monte_carlo_comparison").at("coverage_days")==horizon,"long daily screening");
        if(!proposal.at("action_preview").at("actions").empty())
            check(proposal.at("population_validation").at("branches").at("comparison")
                  .at(std::to_string(horizon)).at("robust_coverage_gain")==true,"long daily confirmation");
    }
    const auto& context=report.at("daily_context");
    check(context.at("confirmation").at("accepted")==true,"positive holdout");
    const auto& validation=report.at("confirmation_comparison");
    check(validation.at("seed")!=report.at("monte_carlo_comparison").at("seed") &&
        validation.at("birth_enhancements")==enhancements,"independent M4 comparison");
    auto moves=open_daily_moves(cleanup.save_id,sha,nullptr);
    check(prepare_daily_moves(config,moves,s,report).is_null(),"preview only");
    config.execute_moves=true;
    auto missing=report;
    missing["daily_context"].erase("confirmation");
    check(prepare_daily_moves(config,moves,s,missing).is_null(),"unconfirmed action");
    missing=report;
    missing["population_validation"]["initial_moves"]=json::array();
    check(prepare_daily_moves(config,moves,s,missing).is_null(),"unbound population evidence");
    if(mask==0) {
        auto starved=s;
        starved["food"]=4;
        auto limited=config;
        limited.population_validation["daily_food"]=0;
        const auto failed=build_daily_plan(starved,limited,catalog);
        check(failed.at("population_validation").at("branches").at("comparison").at("7").at("complete")==false &&
            failed.at("final_selection").at("selected_layout")=="original" &&
            failed.at("action_preview").at("actions").empty(),"incomplete population comparison falls back");
    }
    auto claim=prepare_daily_moves(config,moves,s,report);
    const auto before=s;
    auto result=run_reviewed_move_plan(claim.at("request"),before,[&]{return s;},[&](const json& action) {
        for(auto& cat:s["cats"])if(cat["id"]==action["subject_id"])cat["room_id"]=action["target_room"];
        members(s);
    });
    if(result.at("success")!=true)throw std::runtime_error(result.dump());
    check(result.at("success")==true && s!=before,"simulated reviewed moves");
    moves["runs"].push_back(claim);
    s["source"]["session_id"]="reloaded";
    moves["runs"].back()=recover_daily_moves(moves,s);
    check(moves["runs"].back().at("status")=="recovered" &&
        prepare_daily_moves(config,moves,s,build_daily_plan(s,config,catalog)).is_null(),"same day replay");
    ++s["day"].get_ref<json::number_integer_t&>();
    check(!daily_plan_after_cleanup(s,journal),"new day requires cleanup");
    config.population_validation=nullptr;
    config.move_cost=10.;
    const auto costly=build_daily_plan(before,config,catalog);
    check(costly.at("action_preview").at("actions").empty(),"expensive plan must stay put");
}
}
int main() try {
    for(unsigned mask=0;mask<16;++mask)run(mask);
    std::cout<<"16 daily enhancement combinations passed\n";
    return 0;
} catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
