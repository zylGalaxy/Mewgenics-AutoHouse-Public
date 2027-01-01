#include "autohouse/reviewed_plan.h"
#include "autohouse/daily_plan.h"
#include "autohouse/beta_target.h"
#include <algorithm>
#include <iostream>
#include <stdexcept>
using namespace autohouse;
using nlohmann::json;
namespace {
unsigned checks=0;
void check(bool value,const char* text){++checks;if(!value)throw std::runtime_error(text);}
void daily_runtime_rule_tests() {
    constexpr auto build = beta_build_27215874;
    constexpr auto sha = beta_executable_sha256(build);
    const auto native = rules_from_json({{"game_build_id", build}, {"executable_sha256", sha}});
    auto enhanced = native;
    enhanced.prefer_higher_stats = true;
    enhanced.prefer_target_skills = true;
    enhanced.target_active_ids = {"MoveAgain"};
    enhanced.protect_parental_target_mutations = true;
    enhanced.target_mutation_ids[1] = {300};
    require_daily_runtime_rules(native, build, sha, enhanced, false);
    require_daily_runtime_rules(enhanced, build, sha, enhanced, true);

    const auto rejects = [&](const RuleSet& rules, const RuleSet& runtime, bool same_save, std::string_view error) {
        try { require_daily_runtime_rules(rules, build, sha, runtime, same_save); }
        catch (const std::runtime_error& failure) { return std::string_view(failure.what()).find(error) != std::string_view::npos; }
        return false;
    };
    auto stale = enhanced;
    stale.game_build_id = beta_build_27136843;
    check(rejects(stale, enhanced, true, "build and executable SHA256"), "Daily startup rejects an older RuleSet build");
    stale = enhanced;
    stale.executable_sha256 = beta_executable_sha256(beta_build_27136843);
    check(rejects(stale, enhanced, true, "build and executable SHA256"), "Daily startup rejects a different EXE hash");
    check(rejects(enhanced, enhanced, false, "prefer_higher_stats"), "A different save's enhancement cannot authorize daily planning");
    stale = enhanced;
    stale.target_active_ids = {"CoinToss"};
    check(rejects(stale, enhanced, true, "target_active_ids"), "Daily startup rejects different target skill IDs");
    stale = enhanced;
    stale.target_mutation_ids[1] = {301};
    check(rejects(stale, enhanced, true, "target_mutation_ids"), "Daily startup rejects different target mutation IDs");
}
json house() {
    json state={{"snapshot_kind","live_house"},{"complete",true},{"house_scene_ready",true},{"management_ready",true},
        {"planning_ready",false},{"save_id","save"},{"day",1},{"state_version",7},{"game_build_id","test"},
        {"source",{{"live_memory",true},{"session_id","session"},{"executable_sha256","hash"}}},
        {"rooms",json::array()},{"cats",json::array()},{"furniture",json::array()},{"pedigree",json::array()}};
    for(const auto* id:{"a","b","c","d"})state["cats"].push_back({{"id",id},{"alive",true},{"room_id",id[0]<'c'?"A":"B"},
        {"user_protected",false},{"stray",false},{"in_adventure_box",false},{"location_kind","room"}});
    for(const auto* id:{"A","B"}) {
        json ids=json::array();for(const auto& c:state["cats"])if(c["room_id"]==id)ids.push_back(c["id"]);
        state["rooms"].push_back({{"id",id},{"resident_count",2},{"cat_ids",ids},{"effective_attributes",{{"Comfort",0.}}},
            {"native_birth_rules",{{"comfort_multiplier",1.}}}});
    }
    return state;
}
json request() {
    json settings={{"rooms",json::array()}};
    for(const auto* id:{"A","B"})settings["rooms"].push_back({{"id",id},{"role","safe"},{"safe",true},{"capacity",3}});
    return {{"schema_version",1},{"request_id","request"},{"execute",true},{"session_id","session"},{"save_id","save"},{"day",1},{"state_version",7},
        {"planner_context",{{"schema_version",1},{"sequence_feasible",true},{"blocked_moves",json::array()},
            {"settings",settings},{"policy",{{"asset_library_initialized",true}}}}},
        {"actions",json::array({{{"id","one"},{"kind","MoveCat"},{"subject_id","a"},{"source_room","A"},{"target_room","B"},{"depends_on",json::array()}},
            {{"id","two"},{"kind","MoveCat"},{"subject_id","c"},{"source_room","B"},{"target_room","A"},{"depends_on",{"one"}}}})}};
}
void tests() {
    daily_runtime_rule_tests();
    auto state=house();unsigned calls=0;bool unrelated=false,day_change=false,fail=false;
    const auto read=[&]{return state;};
    const auto apply=[&](const json& a) {
        ++calls;if(fail)throw std::runtime_error("native failure");
        for(auto& cat:state["cats"])if(cat["id"]==a["subject_id"])cat["room_id"]=a["target_room"];
        for(auto& room:state["rooms"]) {
            json ids=json::array();for(const auto& cat:state["cats"])if(cat["room_id"]==room["id"])ids.push_back(cat["id"]);
            room["cat_ids"]=ids;room["resident_count"]=ids.size();
        }
        if(unrelated)state["coins"]=99;
        if(day_change)state["day"]=2;
    };
    auto req=request();req["execute"]=false;
    {
        auto baseline=state;
        auto full=req;full["execute"]=true;
        ReviewedMoveBatch batch{full};
        auto completed=json::array();
        json receipt;
        check(!batch.tick(baseline,completed,receipt,read,apply)&&calls==1,"One reviewed move per tick");
        auto interrupted=batch;
        state["coins"]=99;
        bool blocked=false;
        try {interrupted.tick(baseline,completed,receipt,read,apply);}catch(const std::runtime_error&){blocked=true;}
        check(blocked&&calls==1,"External change between move ticks stops batch");
        if(baseline.contains("coins"))state["coins"]=baseline.at("coins");else state.erase("coins");
        check(!batch.tick(baseline,completed,receipt,read,apply)&&calls==2&&completed==full["actions"],
            "Verified dependency prefix resumes next tick");
        check(batch.tick(baseline,completed,receipt,read,apply)&&calls==2,"Final move waits for settled readback");
        state=baseline;calls=0;
    }
    auto result=run_reviewed_move_plan(req,state,read,apply);
    check(result["success"]==true&&result["preview_only"]==true&&calls==0,"Reviewed preview never calls native apply");
    req["execute"]=true;result=run_reviewed_move_plan(req,state,read,apply);
    check(result["success"]==true&&calls==2&&result["execution"]["results"][1]["verified"]==true,"Uncalibrated model supports explicitly reviewed verified native moves");
    check(state["planning_ready"]==false,"Manual coordination does not grant automatic planning readiness");
    state=house();calls=0;req=request();req["planner_context"]["settings"]["rooms"][1]["capacity"]=2;
    check(run_reviewed_move_plan(req,state,read,apply)["success"]==false&&!calls,"Full target rejects entire sequence before first write");
    state=house();req=request();state["cats"][2]["user_protected"]=true;
    check(run_reviewed_move_plan(req,state,read,apply)["success"]==false&&!calls,"Protected later subject stops preflight");
    state=house();req=request();req["actions"][1]["source_room"]="A";
    check(run_reviewed_move_plan(req,state,read,apply)["success"]==false&&!calls,"Wrong later source stops preflight");
    req=request();req["actions"][1]["kind"]="TrashDeadCat";
    check(run_reviewed_move_plan(req,state,read,apply)["success"]==false&&!calls,"Reviewed scope cannot gain cleanup or discard capability");
    req=request();req["planner_context"]["sequence_feasible"]=false;
    check(run_reviewed_move_plan(req,state,read,apply)["success"]==false&&!calls,"Blocked movement protocol rejected");
    req=request();req["session_id"]="old";
    check(run_reviewed_move_plan(req,state,read,apply)["success"]==false&&!calls,"Prior-session request rejected");
    state=house();req=request();unrelated=true;result=run_reviewed_move_plan(req,state,read,apply);
    check(result["success"]==false&&calls==1&&result["game_writes"]==true,"Unrelated native change stops dependency execution");
    state=house();calls=0;unrelated=false;day_change=true;
    check(run_reviewed_move_plan(request(),state,read,apply)["success"]==false&&calls==1,"Cross-day state stops execution");
    state=house();calls=0;day_change=false;fail=true;
    check(run_reviewed_move_plan(request(),state,read,apply)["success"]==false&&calls==1,"Native exception stops execution and is not retried");
    state=house();calls=0;fail=false;
    for(auto& cat:state["cats"])cat["room_id"]="A";
    auto extra=state["cats"][0];extra["id"]="e";state["cats"].push_back(extra);
    extra["id"]="f";extra["room_id"]="B";state["cats"].push_back(extra);
    state["rooms"][0]["cat_ids"]={"a","b","c","d","e"};state["rooms"][0]["resident_count"]=5;
    state["rooms"][1]["cat_ids"]={"f"};state["rooms"][1]["resident_count"]=1;
    state["rooms"][0]["native_birth_rules"]["comfort_multiplier"]=.9;
    state["rooms"][0]["effective_attributes"]["Comfort"]=-1.;
    const auto baseline=state;req=request();req["actions"].erase(req["actions"].begin()+1);
    for(auto& r:req["planner_context"]["settings"]["rooms"])r["capacity"]=10;
    result=run_reviewed_move_plan(req,state,read,apply);
    check(result["success"]==true&&calls==1&&result["requires_settled_transition"]==true,"Native stale derived cache is accepted provisionally without touching it");
    auto validation=verify_reviewed_move_transition(baseline,state,req["actions"]);
    check(validation["success"]==false&&validation["cache_settling"]==true,"Completion waits for the native population cache to settle");
    state["rooms"][0]["native_birth_rules"]["comfort_multiplier"]=1.;state["rooms"][0]["effective_attributes"]["Comfort"]=0.;
    check(verify_reviewed_move_transition(baseline,state,req["actions"])["success"]==true,"Later correct derived cache completes strict validation");
    state["rooms"][0]["native_birth_rules"]["comfort_multiplier"]=3.;state["rooms"][0]["effective_attributes"]["Comfort"]=20.;
    validation=verify_reviewed_move_transition(baseline,state,req["actions"],true);
    check(validation["success"]==false&&validation["cache_settling"]==false,"Arbitrary cache changes are not accepted as settling");
    auto native_baseline=baseline;
    native_baseline["rooms"][0]["native_birth_rules"].update({{"comfort_multiplier_for_population",.9},{"comfort_effect_enum",28},{"comfort_cache_matches_population",true}});
    state["rooms"][0]["native_birth_rules"].update({{"comfort_multiplier",.9},{"comfort_multiplier_for_population",1.},
        {"comfort_effect_enum",28},{"comfort_cache_matches_population",false}});
    state["rooms"][0]["effective_attributes"]["Comfort"]=-1.;
    check(verify_reviewed_move_transition(native_baseline,state,req["actions"],true)["success"]==true,"Fresh native formula and deferred cache are validated separately");
    state["rooms"][0]["native_birth_rules"]["comfort_multiplier_for_population"]=2.;
    check(verify_reviewed_move_transition(native_baseline,state,req["actions"],true)["success"]==false,"Population formula cannot hide unrelated native input changes");

    state=house();calls=0;req=request();
    auto input=json{{"schema_version",1},{"policy",req["planner_context"]["policy"]},{"rules",{{"game_build_id","test"}}},
        {"planner",req["planner_context"]["settings"]},{"samples",128}};
    auto config=daily_plan_config(input);
    const auto journal=open_daily_moves("save","hash",nullptr);
    json report={{"status","offline_feasible"},{"source_session_id","session"},{"save_id","save"},{"day",1},
        {"state_version","7"},{"game_build_id","test"},{"executable_sha256","hash"},
        {"final_selection",{{"selected_layout","annealed"}}},
        {"action_preview",{{"sequence_feasible",true},{"blocked_moves",json::array()},{"actions",req["actions"]}}}};
    check(prepare_daily_moves(config,journal,state,report).is_null(),"Existing daily planning files retain preview-only behavior");
    input["execute_moves"]=true;
    config=daily_plan_config(input);
    auto stale=state;stale["state_version"]=8;
    check(prepare_daily_moves(config,journal,stale,report).is_null(),"Daily moves discard the older report after a state change");
    stale=state;stale["source"]["session_id"]="restarted";
    check(prepare_daily_moves(config,journal,stale,report).is_null(),"Daily moves reject reports from a prior session");
    auto rejected=report;rejected["action_preview"]["actions"][0]["kind"]="DiscardLiveCat";
    check(prepare_daily_moves(config,journal,state,rejected).is_null(),"Daily resident movements cannot invoke live disposal");
    rejected=report;rejected["final_selection"]["selected_layout"]=nullptr;
    check(prepare_daily_moves(config,journal,state,rejected).is_null(),"Daily moves need a selected feasible layout");
    auto run=prepare_daily_moves(config,journal,state,report);
    auto claimed=journal;claimed["runs"].push_back(run);
    check(prepare_daily_moves(config,open_daily_moves("save","hash",claimed),state,report).is_null(),
        "Persisted movement claim prevents a repeated native sequence after a restart");
    const auto before=state;
    result=run_reviewed_move_plan(run.at("request"),state,read,apply);
    check(calls==2 && result["success"]==true,"Daily request uses the same preflight and native adapter as manual moves");
    auto reloaded=state;reloaded["source"]["session_id"]="restarted";
    auto partial=reloaded;partial["cats"][2]["room_id"]="B";
    check(recover_daily_moves(claimed,state).is_null() && recover_daily_moves(claimed,partial).is_null(),
        "Interrupted moves can be recovered only from the intended final rooms in a later process");
    claimed["runs"].back()=recover_daily_moves(claimed,reloaded);
    claimed=open_daily_moves("save","hash",claimed);
    check(claimed["runs"].back()["status"]=="recovered" && !claimed["runs"].back().contains("result") &&
          prepare_daily_moves(config,claimed,reloaded,report).is_null(),
        "A matching reloaded layout records observation without replay or a reconstructed receipt");
    finish_daily_moves(run,result);
    check(run["status"]=="failed","Daily movement needs the guarded-save receipt and final readback");
    result["persistence"]={{"status","native_guarded_request_returned"}};
    result["transition_readback"]=verify_reviewed_move_transition(before,state,req["actions"]);
    finish_daily_moves(run,result);
    check(run["status"]=="verified" && run["disk_readback_verified"]==false,
        "Daily movement completion records native action and guard evidence separately from disk readback");
    result["execution"]["results"][1]["verified"]=false;
    finish_daily_moves(run,result);
    check(run["status"]=="failed","A failed dependency blocks daily movement completion");
    report["action_preview"]["actions"]=json::array();
    run=prepare_daily_moves(config,journal,before,report);
    result=run_reviewed_move_plan(run.at("request"),state,read,apply);
    finish_daily_moves(run,result);
    check(run["status"]=="verified" && calls==2,"An empty current layout finishes without another move or save");
}
}
int main(){try{tests();std::cout<<checks<<" reviewed coordination checks passed\n";return 0;}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
