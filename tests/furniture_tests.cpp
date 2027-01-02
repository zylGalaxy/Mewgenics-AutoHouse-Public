#include "population_fixture.h"
#include "../src/furniture/packing.h"
#include "autohouse/furniture.h"
#include "autohouse/reviewed_furniture.h"
#include "autohouse/beta_target.h"
#include "autohouse/monte_carlo.h"
#include <cmath>
#include <iostream>

using namespace autohouse;
using nlohmann::json;
namespace {
void check(bool good,const char* what) {if(!good)throw std::runtime_error(what);}
template<class F>void rejects(F f,const char* what) {
    try {f();}catch(const std::exception&){return;}
    throw std::runtime_error(what);
}
json stats(double appeal=0) {
    return {{"Comfort",0},{"Stimulation",0},{"Health",0},{"Mutation",0},{"Evolution",0},
        {"Appeal",appeal},{"FoodStorage",0}};
}
json item(std::string id,std::string room,int dx,double appeal) {
    std::vector<int> cells(576);
    cells[12*24+12+dx]=1;cells[11*24+12+dx]=3;
    json shape={{"grid_width",24},{"grid_height",24},{"anchor",{12,12}},{"code_raw",0},
        {"cell_sample_offset",{.5,.5}},{"collision_cells_raw",cells}};
    return {{"instance_id",id},{"type_id",id},{"room_id",room},{"locked",false},
        {"live_position_xy",{-11-dx,-11}},{"attributes",stats(appeal)},{"placement_rules",shape},
        {"catalog",{{"id",id},{"status","resolved"},{"geometry",shape}}},
        {"special_effects",json::array()},{"special_effect_definitions",{{"entries",json::array()}}},
        {"transform",{{"rotation_raw",0},{"scale",{1,1}}}}};
}
}
int main() try {
    RuleSet rules;rules.game_build_id="27388741";rules.executable_sha256=beta_executable_sha256(rules.game_build_id);
    Policy policy;policy.all7=policy.asset_library_initialized=true;
    auto s=test::population_fixture(rules);
    s["source"]["session_id"]="furniture-fixture";
    s["state_version"]=4;s["global_appeal"]=2;s["food_capacity"]=100;s["food"]=80;
    s["furniture"]=json::array({item("one","A",-1,1),item("two","B",-1,1),item("new","",0,5)});
    json planner={{"seed",42},{"iterations",10},{"search_move_budget",0},{"competition_scoring",true},{"adaptive_rooms",true}};
    for(auto& r:s["rooms"]) {
        r["base_attributes"]=r["effective_attributes"]=stats(1);
        r["geometry"]={{"grid_width",3},{"grid_height",3},{"includes_border",true},
            {"collision_cells_raw",{2,2,2,2,1,2,2,2,2}},
            {"support_grid",{{"width",3},{"height",3},{"cells_raw",{0,0,0,0,1,0,0,0,0}}}}};
        r["furniture_instance_ids"]=json::array({r["id"]=="A"?"one":"two"});
        planner["rooms"].push_back({{"id",r["id"]},{"role","breeding"},{"safe",true},{"breeding",true},
            {"capacity",3},{"pair_capacity",2}});
    }
    json cfg={{"max_changes",2},{"iterations",100},{"seed",15},{"workers",2},{"samples",28},{"days",7},
        {"change_cost",.1},{"cat_cost",.01},{"utility_weight",.1},{"exemption_value",8},
        {"appeal_weight",1},{"appeal_target",10},{"appeal_min",0},{"food_target",100},
        {"food_weight",.2},{"food_min",80},{"weights",{{"default",stats()}}}};
    const auto run=[&]{return optimize_furniture(s,policy,planner,rules,cfg);};
    const auto original=s;
    {
        const auto saved=cfg,prior=planner;
        rules.game_build_id="27561992";rules.executable_sha256=beta_executable_sha256(rules.game_build_id);
        s["game_build_id"]=rules.game_build_id;s["source"]["executable_sha256"]=rules.executable_sha256;
        s["house_type"]="House1";
        for(auto& cat:s["cats"]){
            cat["in_adventure_box"]=false;cat["location_kind"]="room";
        }
        auto& room=s["rooms"][0];
        auto& plan=planner["rooms"][0];
        plan["role"]="mutation";
        room["native_birth_rules"]["breed_suppression"]=true;
        cfg["mutation_10"]=cfg["mutation_50"]=1000;
        cfg["weights"]["default"]["Mutation"]=cfg["weights"]["default"]["Evolution"]=10;
        room["base_attributes"]["Mutation"]=80;
        const auto near=[](double actual,double expected){return std::abs(actual-expected)<1e-8;};
        const auto probe=[&](double e){
            room["base_attributes"]["Evolution"]=room["effective_attributes"]["Evolution"]=e;
            const auto result=run();
            const auto& layout=result.at("search").at("original");
            const auto& r=layout.at("rooms").at("A");
            check(!r.at("breeding_enabled").get<bool>()&&r.at("base").at("Mutation")==80,
                "preserve independent raw attributes and suppression");
            check(near(layout.at("attribute_value"),22.+layout.at("evolution_score").get<double>()),
                "only score Evolution once, without legacy thresholds");
            return r.at("evolution");
        };
        for(const auto& [e,p,q]:std::vector<std::array<double,3>>{
            {-1,0,0},{0,0,0},{10,.1,0},{11,.11,.025},{26,.26,.4},{50,.5,1},{80,.8,1},{120,1,1}}) {
            const auto v=probe(e);
            check(v.at("scored")==true&&v.at("living")==2&&near(v.at("attempt_probability"),p)&&
                  near(v.at("full_pool_given_attempt"),q)&&near(v.at("expected_full_pool_attempts"),2*p*q)&&
                  near(v.at("score"),2*p*(1+2*q)),"target-build conditional pool and population");
        }
        plan["role"]="mutation_fight";plan["safe"]=plan["breeding"]=false;plan["pair_capacity"]=0;
        check(near(probe(26).at("score"),.936),"combined fight role can explore without breeding");
        s["cats"][0]["injured"]=true;
        rejects(run,"evolution cannot override injury protection in a fight room");
        s["cats"][0]["injured"]=false;
        for(const auto* role:{"storage","safe","fight","outcross","breeding","manual"}) {
            plan["role"]=role;plan["safe"]=std::string_view(role)!="fight";
            const auto v=probe(26);
            check(v.at("scored")==false&&v.at("score")==0&&near(v.at("expected_attempts"),.52),
                "other roles retain diagnostic probabilities without an exploration incentive");
        }
        plan["role"]="mutation";
        s["cats"][0]["alive"]=false;
        check(near(probe(26).at("score"),.468),"a dead occupant adds no opportunities");
        s["cats"][1]["alive"]=false;
        check(near(probe(26).at("score"),0.),"no living cats means no attempts");
        s["cats"][0]["alive"]=s["cats"][1]["alive"]=true;
        cfg["evolution"]={{"attempt_value",0.},{"full_pool_bonus",1.}};
        check(near(probe(26).at("score"),.208),"explicit full pool preference");
        cfg["evolution"]["attempt_value"]=-1;
        rejects(run,"negative attempt value");
        cfg=saved;
        // Same footprint, same global attributes. Only the role changes the preferred room.
        room["base_attributes"]["Evolution"]=room["effective_attributes"]["Evolution"]=0;
        s["furniture"][2]["attributes"]=stats(1);
        s["furniture"][2]["attributes"]["Evolution"]=50;
        for(int target:{0,1}){
            planner["rooms"][target]["role"]="mutation";
            planner["rooms"][1-target]["role"]="storage";
            const auto choice=run().at("search").at("greedy");
            check(near(choice.at("evolution_score"),3.)&&
                  choice.at("rooms").at(target?"B":"A").at("base").at("Evolution")==50,
                  "optimization follows role across rooms");
        }
        planner=prior;s=original;
        rules.game_build_id="27388741";rules.executable_sha256=beta_executable_sha256(rules.game_build_id);
    }
    {
        auto targets=policy;
        Profile goal;goal.id="flash";goal.skills.insert("Flash");targets.profiles.push_back(goal);
        auto opt=cfg;opt["adapt_to_donors"]=true;opt["weights"]["default"]["Stimulation"]=.5;
        auto preview=optimize_furniture(s,targets,planner,rules,opt);
        const auto& a=preview.at("donor_bottlenecks").at("A");
        check(a.at("donors")==2&&a.at("emphasis")=="Stimulation"&&a.at("weights")[1]==1.,"donor emphasis");
    }
    {
        using namespace autohouse::packing;
        Grid g(4,4,{2,2,2,2,2,0,0,2,2,0,0,2,2,2,2,2});
        std::vector<Cell> column{{0,0,3},{0,1,2}};
        std::vector<Cell> bridge{{0,0,3},{1,0,3},{0,1,1},{1,1,1}};
        g.place(column,1,0,2);
        check(!g.fits(bridge,1,1),"missing second support");
        g.place(column,2,0,1);
        check(g.fits(bridge,1,1),"two supports");
        g.place(bridge,1,1,0);
        check(!g.fits(bridge,1,1)&&!g.fits(column,-1,0),"overlap or outside");
        g.remove(bridge,1,1,0);
        g.terrain[9]=6;
        check(!g.fits(bridge,1,1),"terrain exclusion");
        g.terrain[9]=5;
        check(!g.fits(bridge,1,1),"poop blocks free packing");
        check(order({{1,2},{3},{3},{}})==std::vector<int>({3,1,2,0}),"multi-level order");
        rejects([]{order({{1},{0}});},"cyclic supports");
        auto saved=cfg;
        cfg["packing_iterations"]=500;
        cfg["set_goals"]={{"retro",{{"distinct_types",2},{"reward",4.}}}};
        auto& grid=s["rooms"][0]["geometry"];
        grid["grid_width"]=4;
        grid["collision_cells_raw"]={2,2,2,2,2,1,0,2,2,2,2,2};
        grid["support_grid"]={{"width",4},{"height",3},{"cells_raw",{0,0,0,0,0,1,1,0,0,0,0,0}}};
        for(auto& f:s["furniture"])f["special_effect_definitions"]["entries"].push_back({{"key","set"},{"value","retro"}});
        s["furniture"][0]["locked"]=s["furniture"][1]["locked"]=true;
        auto single=cfg;
        single["scope"]="single";single["instance_id"]="new";single["start_from_current"]=true;
        single["food_min"]=single["food_target"]=500;single["appeal_min"]=80;
        auto early=optimize_furniture(s,policy,planner,rules,single);
        check(early.at("impact").at("placements")==1&&early.at("impact").at("food_floor")==100&&
            early.at("impact").at("capacity_gap")==400&&early.at("impact").at("stores")==0,"early house single insert");
        single["instance_id"]="unowned";
        rejects([&]{optimize_furniture(s,policy,planner,rules,single);},"unowned furniture");
        single["scope"]="caps";
        check(optimize_furniture(s,policy,planner,rules,single).at("impact").at("placements")==0,"caps only");
        const auto free=run();
        check(free.at("selected")!="original"&&free.at("preview").at("store_first").empty(),"fill empty cell");
        check(free.at("preview").at("place_after_storage").at(0).at("to_xy")==json::array({-10,-11}),"free grid translation");
        check(free.at("search").at("packed").at("set_score")==4 &&
              free.at("search").at("packed").at("appeal")==7,"collection reward separate from native stats");
        s["furniture"][2]["type_id"]=s["furniture"][2]["catalog"]["id"]="one";
        check(run().at("search").at("packed").at("set_score")==0,"same type does not complete collection");
        cfg["population"]={{"trials",4},{"maturity_days",2},{"senior_age",30},{"senior_daily_mortality",0.},
            {"daily_food",100},{"daily_moves",0},{"cooldown_days",1},{"move_cost",.01},{"seed",4},
            {"max_route_kinship",.5},{"replan_after_first",true}};
        cfg["shortlist"]=2;cfg["confirmation_trials"]=8;
        const auto joint=run();
        check(!joint.at("population_trials").empty()&&joint.at("selected")=="original",
            "appeal alone cannot pass dynamic breeding confirmation");
        check(joint.at("attribute_comparison").at("fallback")==true&&
              !joint.at("population_trials").begin().value().at("reasons").empty(),"explain dynamic fallback");
        cfg["population"]["seed"]=cfg.at("seed");
        rejects(run,"shared screening seed");
        s=original;cfg=saved;
    }
    {
        s["source"]["session_id"]="test";
        json store={{"kind","StoreFurniture"},{"subject_id","one"},{"room_id","A"},{"xy",{-10,-11}}};
        const auto before=s;
        const auto expected=review_furniture_step(s,store,{"A"});
        rejects([&]{review_furniture_step(s,store,{"B"});},"manual room rejected");
        rejects([&]{verify_furniture_step(expected,s);},"unapplied operation");
        s["rooms"][0]["geometry"]["collision_cells_raw"][4]=0;
        s["rooms"][0]["base_attributes"]["Appeal"]=0;
        s["global_appeal"]=1;s["furniture"][0]["room_id"]="";
        verify_furniture_step(expected,s);
        store["kind"]="PlaceFurniture";
        const auto placed=review_furniture_step(s,store,{"A"});
        verify_furniture_step(placed,before);
        {
            auto inventory=s;
            auto& piece=inventory["furniture"][0];
            piece["catalog"]["id"]=piece["type_id"]="special_sexed";
            piece["native_effect_multiplier"]=1;
            piece["special_effects"]=json::array({{{"id","PreventIncest"},{"value",1}}});
            auto& birth=inventory["rooms"][0]["native_birth_rules"];
            birth["prevent_kittens"]=birth["breed_suppression"]=false;
            birth["kinship_aversion"]=0;
            birth["kinship_aversion_effect_enum"]=39;
            auto checkbook=review_furniture_step(inventory,store,{"A"});
            auto after=before;
            after["furniture"][0]=piece;
            after["furniture"][0]["room_id"]="A";
            after["rooms"][0]["native_birth_rules"]=birth;
            rejects([&]{verify_furniture_step(checkbook,after);},"missing aversion effect");
            after["rooms"][0]["native_birth_rules"]["kinship_aversion"]=1;
            verify_furniture_step(checkbook,after);
            birth["kinship_aversion"]=1;
            rejects([&]{review_furniture_step(inventory,store,{"A"});},"duplicate aversion");
            birth["kinship_aversion"]=0;
            piece["catalog"]["id"]=piece["type_id"]="special_steven";
            rejects([&]{review_furniture_step(inventory,store,{"A"});},"unauthorized special");
        }
        s["furniture"][1]["room_id"]="";
        rejects([&]{verify_furniture_step(expected,s);},"unrelated change rejected");
        s=original;
        rules.game_build_id="27561992";rules.executable_sha256=beta_executable_sha256(rules.game_build_id);
        s["game_build_id"]=rules.game_build_id;s["source"]["executable_sha256"]=rules.executable_sha256;
        rejects(run,"missing house type");
        s["house_type"]="House1";
        check(run().at("mc").at("birth_selection_model")=="population_limit_shuffle_then_room_exemption","new quota projection");
        s=original;rules.game_build_id="27388741";rules.executable_sha256=beta_executable_sha256(rules.game_build_id);
    }
    const auto r=run();
    check(r==run()&&s==original&&!r.at("execution_eligible").get<bool>(),"deterministic and read only");
    const auto& winner=r.at("candidates").at(r.at("selected").get<std::string>()).at("furniture");
    check(winner.at("appeal")==6&&winner.at("food_capacity")==100&&winner.at("utility")==25.8,"global counted once");
    check(r.at("preview").at("place_after_storage")[0].at("to_xy")==json::array({-11,-11}),"anchor translation");
    check(r["search"]["annealed"]["utility"]>=r["search"]["greedy"]["utility"],"best retained");
    check(r.at("attribute_comparison").at("meets_floor")==true&&
          r.at("attribute_comparison").at("independent_confirmation")==true,"confirmed attribute floor");
    check(r.at("sequence_checks").at("greedy").at("steps").size()==2,"store then place preflight");
    {
        const auto saved=cfg;
        s["food_capacity"]=s["food"]=120;
        s["furniture"][0]["attributes"]["FoodStorage"]=20;
        s["rooms"][0]["base_attributes"]["FoodStorage"]=20;
        s["furniture"][1]["locked"]=true;
        s["furniture"][2]["attributes"]["FoodStorage"]=20;
        check(run()["selected"]=="original","cannot empty full storage to replace it with equal capacity");
        s["food"]=100;
        const auto spare=run();
        check(spare["selected"]!="original"&&spare["sequence_checks"]["greedy"]["minimum_food_capacity"]==100,
              "storage allowed with enough spare capacity");
        s=original;
        s["furniture"][2]["attributes"]["Appeal"]=0;
        s["furniture"][2]["special_effects"]=json::array({{{"id","RemoveKittenLimit"},{"value",1}}});
        const auto tradeoff=run();
        check(tradeoff.at("search").at("greedy").at("utility")>tradeoff.at("search").at("original").at("utility")&&
              tradeoff.at("selected")=="original","exemption bonus cannot conceal attribute loss");
        s=original;cfg=saved;
    }
    cfg["locked_ids"]={"one"};s["furniture"][1]["locked"]=true;
    check(run()["selected"]=="original","locked occupants");
    cfg["locked_ids"]=json::array();planner["rooms"][0]["role"]="manual";
    check(run()["preview"]["store_first"].empty(),"manual exclusion");
    planner["rooms"][0]["role"]="breeding";s=original;
    cfg["max_changes"]=1;
    check(run()["selected"]=="original","both sides count");
    cfg["max_changes"]=2;
    s["furniture"][2]["special_effects"]=json::array({{{"id","RemoveKittenLimit"},{"value",1}}});
    cfg["max_new_exemptions"]=0;
    check(run()["selected"]=="original","exemption budget");
    cfg["max_new_exemptions"]=1;
    check(run()["selected"]!="original","eligible exemption");
    cfg["max_mean_retained"]=0;
    check(run()["selected"]=="original","population limit");
    cfg.erase("max_mean_retained");
    s=original;s["rooms"][0]["geometry"]["collision_cells_raw"][1]=0;
    rejects(run,"missing support");s=original;
    s["rooms"][0]["geometry"]["collision_cells_raw"][4]=2;
    rejects(run,"solid mismatch");s=original;
    s["furniture"][2]["instance_id"]="one";
    rejects(run,"duplicate instance");s=original;
    s["furniture"][2]["placement_rules"]["collision_cells_raw"][12*24+12]=2;
    check(run()["selected"]=="original","different mask");
    s=original;s["furniture"][2]["special_effect_definitions"]["entries"].push_back({{"key","set"}});
    check(run()["selected"]=="original","do not break set membership");
    s=original;s["food"]=101;rejects(run,"stock overflow");s=original;
    // Same cats, different breeding rules must never cancel in the paired statistics.
    json models={{"original",s["rooms"]},{"blocked",s["rooms"]}};
    for(auto& room:models["blocked"])room["native_birth_rules"]["breed_suppression"]=true;
    json layouts={{"original",json::array()},{"blocked",json::array()}};
    auto mc=compare_beta_layouts(s,policy,rules,layouts,28,8,nullptr,{7,0,2},&models);
    check(mc["paired_differences"][0]["second_minus_first_final_metrics"]["window_goal_coverage"]["lower"]["mean"]==1,
        "room-specific projected effects");
    models["blocked"][0]["resident_count"]=3;
    rejects([&]{compare_beta_layouts(s,policy,rules,layouts,28,8,nullptr,{7,0,2},&models);},"population double penalty");
    return 0;
} catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
