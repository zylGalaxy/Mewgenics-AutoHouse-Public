#include "autohouse/lookahead.h"
#include "autohouse/beta_inheritance.h"
#include "autohouse/planner.h"
#include <cmath>
#include <iostream>
#include <stdexcept>
using namespace autohouse;
using nlohmann::json;
namespace {
unsigned checks=0;
void check(bool value,const char* message){++checks;if(!value)throw std::runtime_error(message);}
void near(double a,double b,const char* message){check(std::abs(a-b)<1e-10,message);}
template<class F>void rejects(F f,const char* message){bool failed=false;try{f();}catch(const std::exception&){failed=true;}check(failed,message);}
json entry(const std::string& id){return {{"id",id},{"source","synthetic"},{"name",{{"key",""},{"en",""},{"zh-cn",""}}},
    {"description",{{"key",""},{"en",""},{"zh-cn",""}}},{"class_id",nullptr},{"birth_defect",false}};}
void run(){
    RuleSet rules;rules.game_build_id="27136843";rules.executable_sha256="64579ad5c1c8759867edeff7bbfc7b482245db71260917c05c938e88fe3cc8b0";
    json catalog={{"schema_version",1},{"catalog_version","synthetic"},{"game_build_id",rules.game_build_id},
        {"categories",{{"mutations",json::object()},{"abilities",{{"A",entry("A")}}},{"passives",json::object()}}}};
    for(const auto* slot:{"texture","body","head","tail","legs","eyes","eyebrows","ears","mouth"})
        for(unsigned id=1;id<=2;++id){const auto key=std::string(slot)+":"+std::to_string(id);catalog["categories"]["mutations"][key]=entry(key);}
    json snapshot={{"snapshot_kind","live_house"},{"complete",true},{"save_id","test.sav"},{"day",1},{"game_build_id",rules.game_build_id},
        {"source",{{"executable_sha256",rules.executable_sha256}}},{"native_breeding_inputs",{{"complete",true}}},
        {"pedigree_metadata",{{"coefficient_semantics_verified",true}}},{"pedigree",json::array()},
        {"rooms",json::array()},
        {"cats",json::array()}};
    json room={{"id","R"},{"native_birth_rules",{{"prevent_kittens",false},{"allow_gay_kittens",false}}}};
    room["native_inheritance_rules"]={{"schema",1},{"suppress_new_disorder",false},
        {"parameters_at_zero_coi",std::array<double,17>{.2,.02,.05,.15,.15,.02,1.,1.,0.,1.,1.,0.,1.,1.,0.,0.,0.}}};
    snapshot["rooms"].push_back(room);
    for(unsigned i=1;i<=4;++i){
        const auto id=std::to_string(i);json parts=json::array();
        for(const auto* name:{"fur","body","head","tail","leg_left","leg_right","arm_left","arm_right","eye_left","eye_right","brow_left","brow_right","ear_left","ear_right","mouth"})
            parts.push_back({{"slot",name},{"part_id",i==2?2:1},{"native_definition_type",3},{"birth_defect",false}});
        snapshot["cats"].push_back({{"id",id},{"alive",true},{"sex_code",i==1||i==4?1:0},{"fertility",1.},
            {"physical_parts",parts},{"base_stats",std::array<int,7>{7,7,7,7,7,7,7}},
            {"breeding_eligible",true},{"room_id","R"},
            {"active_skill_slots",i==2?json::array({"None"}):json::array({"A"})},
            {"passive_slots",json::array()},{"native_has_class_active",false},{"native_has_class_passive",false},
            {"native_pair_kinship",json::object()},{"compatibility",json::object()}});
        snapshot["pedigree"].push_back({{"id",id},{"confirmed_founder",true},{"own_coi",0.},{"native_inbreeding_coefficient",0.}});
    }
    for(auto& a:snapshot["cats"])for(const auto& b:snapshot["cats"])if(a["id"]!=b["id"]) {
        a["native_pair_kinship"][b["id"].get<std::string>()]=0.;a["compatibility"][b["id"].get<std::string>()]=1.;
    }
    Policy policy;policy.all7=true;Profile p;p.id="target";p.allowed[0]={"head:1"};p.skills={"A"};policy.profiles={p};
    json input={{"schema_version",1},{"routes",json::array({{{"id","wash"},{"profile_id","target"},{"parent_a","1"},{"parent_b","2"},
        {"steps",json::array({{{"room_id","R"}},{{"room_id","R"},{"partner_id","3"},{"intermediate_source","maternal"}},
            {{"room_id","R"},{"partner_id","2"},{"intermediate_source","maternal"}}})}}})}};
    const auto original=snapshot;
    auto report=analyze_beta_backcrosses(snapshot,policy,rules,Catalog(catalog),input);
    const auto& g=report["routes"][0]["generations"];
    const double keep=1.-.2/11.;
    near(g[0]["native_offspring_coi"],0.,"unrelated initial cross has zero native COI");
    near(g[1]["native_offspring_coi"],0.,"second unrelated partner keeps zero native COI");
    near(g[2]["native_offspring_coi"],.125,"third-generation grandparent backcross uses its future kinship, not intermediate own COI");
    near(g[2]["pedigree_supported_offspring_coi"],.125,"supported founder pedigree agrees with native route kinship");
    near(g[0]["profile_body_probability_given_route_births"]["lower"],.5*keep,"first generation inherits the target with native reset loss");
    near(g[1]["profile_body_probability_given_route_births"]["lower"],.5*(.5*keep+1.)*keep,"backcross restores expected target frequency without cloning a full graduate");
    near(g[0]["active_targets_probability_given_route_births"]["lower"],.101,"known active branches preserve empty-parent and duplicate consumption");
    near(g[0]["active_targets_probability_given_route_births"]["upper"],.901,"first failed attempt retains an unknown native starter ability");
    near(g[1]["active_targets_probability_given_route_births"]["lower"],.030199,"known joint skill mass propagates without renormalizing unknown starters");
    near(g[1]["active_targets_probability_given_route_births"]["upper"],.990199,"unknown starter mass remains explicit in later generations");
    near(g[0]["all7_probability_given_route_births"]["lower"],1.,"certain base-stat targets remain certain");
    near(g[0]["expected_target_component_fraction"]["lower"],(.5*keep+.101)/2.,
        "conditional progress counts required physical slots and skill groups without calling it a graduate");
    near(g[2]["retained_complete_profile_probability"]["lower"],0.,"unmodeled future birth selection cannot claim retained graduates");
    check(!report["execution_eligible"].get<bool>()&&!report["advances_tasks"].get<bool>(),"projections cannot grant runtime capability or advance tasks");
    check(snapshot==original,"projection leaves all actual source data unchanged");
    auto updated=snapshot,updated_catalog=catalog;
    auto updated_rules=rules;
    updated_rules.game_build_id="27215874";
    updated_rules.executable_sha256="2817c169ed2ff2e35a87a2ad010d45b0a163fe1bedf3a6b0bb9f4eadb6fef2c5";
    updated["game_build_id"]=updated_catalog["game_build_id"]=updated_rules.game_build_id;
    updated["source"]["executable_sha256"]=updated_rules.executable_sha256;
    updated["rooms"][0]["native_birth_rules"]["breed_suppression"]=false;
    check(analyze_beta_backcrosses(updated,policy,updated_rules,Catalog(updated_catalog),input)["routes"]==
        report["routes"],"the new build uses the same conditional inheritance, independently of first-generation selection");
    updated["rooms"][0]["native_birth_rules"]["breed_suppression"]=true;
    rejects([&]{analyze_beta_backcrosses(updated,policy,updated_rules,Catalog(updated_catalog),input);},
        "room suppression blocks a route on the new build");
    auto certain_first=snapshot;certain_first["rooms"][0]["native_inheritance_rules"]["parameters_at_zero_coi"][0]=1.;
    auto certain_report=analyze_beta_backcrosses(certain_first,policy,rules,Catalog(catalog),input);
    near(certain_report["routes"][0]["generations"][0]["active_targets_probability_given_route_births"]["lower"],.505,
        "guaranteed first attempt restores exact inherited-skill projection");
    near(certain_report["routes"][0]["generations"][1]["active_targets_probability_given_route_births"]["lower"],.754975,
        "exact joint skill sets propagate when no starter branch is unknown");
    certain_first["rooms"][0]["native_inheritance_rules"]["parameters_at_zero_coi"][1]=.18;
    const auto rounded = analyze_beta_backcrosses(certain_first,policy,rules,Catalog(catalog),input);
    const auto& active = rounded["routes"][0]["generations"][0]["active_targets_probability_given_route_births"];
    near(active["lower"],.545,"Two attempts give the expected joint active target probability");
    check(active["upper"].get<double>() >= active["lower"].get<double>(),
          "Known skill mass never rounds the upper bound below its lower bound");
    auto known_starter=snapshot;auto starter_catalog=catalog;
    starter_catalog["categories"]["abilities"]["A"]["class_id"]="Colorless";
    known_starter["native_initial_active_pool"]={{"schema",1},{"known",true},{"candidate_ids",{"A"}},
        {"selection","D8820 uniform index after excluding existing active IDs"}};
    auto starter_report=analyze_beta_backcrosses(known_starter,policy,rules,Catalog(starter_catalog),input);
    near(starter_report["routes"][0]["generations"][0]["active_targets_probability_given_route_births"]["lower"],.901,
        "known starter target survives failed first attempts");
    near(starter_report["routes"][0]["generations"][0]["active_targets_probability_given_route_births"]["upper"],.901,
        "native starter evidence removes the active probability interval");
    near(starter_report["routes"][0]["generations"][1]["active_targets_probability_given_route_births"]["lower"],.990199,
        "joint inherited and initial target sets propagate exactly");
    auto reordered=snapshot;std::reverse(reordered["cats"].begin(),reordered["cats"].end());
    check(analyze_beta_backcrosses(reordered,policy,rules,Catalog(catalog),input)==report,"expected projection is independent of resident traversal order");
    auto missing=snapshot;missing["pedigree"][0].erase("confirmed_founder");missing["pedigree"][0].erase("own_coi");
    report=analyze_beta_backcrosses(missing,policy,rules,Catalog(catalog),input);
    check(report["routes"][0]["generations"][2]["pedigree_supported_offspring_coi"].is_null(),"unknown biological ancestry does not become a confirmed founder");
    auto invalid=input;invalid["routes"][0]["steps"].push_back(invalid["routes"][0]["steps"][1]);
    rejects([&]{analyze_beta_backcrosses(snapshot,policy,rules,Catalog(catalog),invalid);},"route expansion is bounded to three generations");
    invalid=input;invalid["routes"][0]["steps"][1]["intermediate_source"]="neutral";
    rejects([&]{analyze_beta_backcrosses(snapshot,policy,rules,Catalog(catalog),invalid);},"conditional native source side must be explicit");
    invalid=input;invalid["routes"][0]["parent_b"]="1";
    rejects([&]{analyze_beta_backcrosses(snapshot,policy,rules,Catalog(catalog),invalid);},"self-pair projection rejected");
    auto bad_rules=rules;bad_rules.prefer_target_skills=true;
    rejects([&]{analyze_beta_backcrosses(snapshot,policy,bad_rules,Catalog(catalog),input);},"requested enhancement must match the observation");
    auto enhanced=certain_first;
    auto enhanced_rules=rules;
    enhanced_rules.prefer_target_skills=true;enhanced_rules.target_active_ids={"A"};
    enhanced_rules.protect_parental_target_mutations=true;enhanced_rules.target_mutation_ids[0]={1};
    enhanced["birth_enhancements"]=beta_enhancement_settings(enhanced_rules);
    const auto protection=analyze_beta_backcrosses(enhanced,policy,enhanced_rules,Catalog(catalog),input);
    near(protection["routes"][0]["generations"][0]["active_targets_probability_given_route_births"]["lower"],1.,
        "Successful native attempt has the same parental target replacement as the live enhancement");
    near(protection["routes"][0]["generations"][0]["profile_body_probability_given_route_births"]["lower"],keep,
        "Protected variant reaches all known eligible offspring without guessing reset outcomes");
    auto bad_snapshot=snapshot;bad_snapshot["rooms"][0]["native_birth_rules"]["prevent_kittens"]=true;
    rejects([&]{analyze_beta_backcrosses(bad_snapshot,policy,rules,Catalog(catalog),input);},"known impossible room does not produce conditional births");
    bad_snapshot=snapshot;bad_snapshot["cats"][1]["sex_code"]=1;
    rejects([&]{analyze_beta_backcrosses(bad_snapshot,policy,rules,Catalog(catalog),input);},"same-sex actual source pair needs productive room evidence");
    bad_snapshot=snapshot;bad_snapshot["cats"][0]["physical_parts"][0].erase("native_definition_type");
    rejects([&]{analyze_beta_backcrosses(bad_snapshot,policy,rules,Catalog(catalog),input);},"legacy missing bias metadata is not an exact multi-generation source");
    bad_snapshot=snapshot;bad_snapshot["cats"][1]["compatibility"]["1"]=0.;
    rejects([&]{analyze_beta_backcrosses(bad_snapshot,policy,rules,Catalog(catalog),input);},"a zero reverse native score cannot become a productive source cross");
    auto two=input;two["routes"][0]["steps"].erase(2);auto inactive=policy;inactive.all7=false;
    report=analyze_beta_backcrosses(snapshot,inactive,rules,Catalog(catalog),two);
    check(report["routes"][0]["generations"].size()==2&&report["routes"][0]["generations"][0]["all7_probability_given_route_births"].is_null(),"two-generation and all7 preference switches remain independent");
    auto stale_catalog=catalog;stale_catalog["categories"]["mutations"].erase("head:1");
    rejects([&]{analyze_beta_backcrosses(snapshot,policy,rules,Catalog(stale_catalog),input);},"same-build catalog must still match exported native definition evidence");
    auto asymmetric=snapshot;asymmetric["cats"][1]["base_stats"]=std::array<int,7>{5,5,5,5,5,5,5};
    asymmetric["rooms"][0]["native_inheritance_rules"]["parameters_at_zero_coi"][6]=3.;
    report=analyze_beta_backcrosses(asymmetric,policy,rules,Catalog(catalog),input);
    near(report["routes"][0]["generations"][0]["all7_probability_given_route_births"]["upper"],.75,"asymmetric source weights apply to original actual sexes");
    auto unknown_input=input;unknown_input["routes"][0]["steps"][1]["intermediate_source"]="unknown";
    report=analyze_beta_backcrosses(asymmetric,policy,rules,Catalog(catalog),unknown_input);
    near(report["routes"][0]["generations"][1]["all7_probability_given_route_births"]["upper"],.9375,
        "unknown future role covers both source-dependent stat projections");
    check(report["routes"][0]["generations"][1]["intermediate_maternal_source_probability_given_condition"].is_null(),
        "unknown future role is not assigned an invented one-half sex probability");
    asymmetric["cats"][1]["sex_code"]=1;asymmetric["rooms"][0]["native_birth_rules"]["allow_gay_kittens"]=true;
    report=analyze_beta_backcrosses(asymmetric,policy,rules,Catalog(catalog),input);
    near(report["routes"][0]["generations"][0]["all7_probability_given_route_births"]["upper"],.5,"same-sex native randomized parent ordering mixes both source assignments");
    auto forced=snapshot;auto passive_catalog=catalog;
    passive_catalog["categories"]["passives"]["SkillShare"]=entry("SkillShare");
    for(const auto* id:{"Copied","Override"})passive_catalog["categories"]["passives"][id]=entry(id);
    forced["cats"][0]["passive_slots"]=json::array({{{"id","SkillShare"},{"tier",2}},{{"id","Copied"},{"tier",1}}});
    forced["cats"][1]["passive_slots"]=json::array({{{"id","Override"},{"tier",1}}});
    auto passive_policy=policy;passive_policy.profiles[0].passives={"Copied"};
    report=analyze_beta_backcrosses(forced,passive_policy,rules,Catalog(passive_catalog),input);
    const auto& passive=report["routes"][0]["generations"][0]["passive_targets_probability_given_route_births"];
    near(passive["lower"],.975,"SkillShare supplies the companion unless the other parent wins the .05 ordinary draw");
    near(passive["upper"],.975,"the forced-passive fallback has no unknown mass");
    check(report["routes"][0]["generations"][1]["passive_targets_probability_given_route_births"]["lower"].get<double>()<.06,
        "A copied passive is not itself a new tier-two SkillShare");
    passive_policy.profiles[0].passives={"Override"};
    auto skill_rules=rules;skill_rules.prefer_target_skills=true;skill_rules.target_passive_ids={"Override"};
    forced["birth_enhancements"]=beta_enhancement_settings(skill_rules);
    report=analyze_beta_backcrosses(forced,passive_policy,skill_rules,Catalog(passive_catalog),input);
    near(report["routes"][0]["generations"][0]["passive_targets_probability_given_route_births"]["lower"],.05,
        "Target-skill enhancement replaces the forced passive only after a successful ordinary attempt");
    forced["cats"][1]["passive_slots"].push_back({{"id","SkillShare"},{"tier",2}});
    forced["rooms"][0]["native_inheritance_rules"]["parameters_at_zero_coi"][2]=0.;
    report=analyze_beta_backcrosses(forced,passive_policy,skill_rules,Catalog(passive_catalog),input);
    near(report["routes"][0]["generations"][0]["passive_targets_probability_given_route_births"]["lower"],1.,
        "The paternal SkillShare writes later and works with SkillShare in either parent slot");
    auto planning_snapshot=snapshot;
    planning_snapshot["state_version"]=1;
    const auto settings=planner_settings(planning_snapshot,{{"iterations",0},{"greedy_passes",0},{"rooms",json::array({
        {{"id","R"},{"role","breeding"},{"capacity",10},{"pair_capacity",2},{"safe",true},{"breeding",true}}})}});
    const auto unknown=plan_rooms(house_from_json(planning_snapshot),policy,rules,settings);
    check(propose_beta_backcrosses(planning_snapshot,policy,unknown)["input"]["routes"].empty(),
        "A simplified automatic proposal does not infer an ordinary breeding type from native sex alone");
    for (auto& cat : planning_snapshot["cats"]) cat["breeding_type"]="ordinary";
    const auto plan=plan_rooms(house_from_json(planning_snapshot),policy,rules,settings);
    const auto proposals=propose_beta_backcrosses(planning_snapshot,policy,plan,3,2);
    check(!proposals["input"]["routes"].empty()&&proposals["input"]["routes"].size()<=2,
        "automatic route proposals are bounded and use feasible candidate room populations");
    const auto projected=analyze_beta_backcrosses(planning_snapshot,policy,rules,Catalog(catalog),proposals["input"]);
    auto multi=policy;
    multi.profiles.push_back(p);
    multi.profiles.back().id="second";
    const auto batch=propose_beta_backcrosses(planning_snapshot,multi,plan);
    const auto& group=batch.at("joint_start");
    check(group.at("route_ids").size()==2&&group.at("layout")=="original"&&group.at("execution_eligible")==false,
        "Distinct starts share a feasible original layout");
    std::set<std::string> donors;
    for(const auto& row:batch.at("input").at("routes"))for(const auto& id:group.at("route_ids"))
        if(id==row.at("id"))for(const auto* key:{"parent_a","parent_b"})donors.insert(row.at(key).get<std::string>());
    check(donors.size()==4,"Concurrent starts do not double-book a donor");
    auto capped=plan;
    capped["room_scenarios"][0]["pair_capacity"]=1;
    const auto limited=propose_beta_backcrosses(planning_snapshot,multi,capped).at("joint_start");
    check(limited.at("route_ids").size()==1&&limited.at("deferred_profiles").size()==1,
        "First-generation pair budget limits parallel branches");
    capped["room_scenarios"][0]["pair_capacity"]=0;
    check(propose_beta_backcrosses(planning_snapshot,multi,capped).at("input").at("routes").empty(),
        "A zero pair budget cannot host a proposed start");
    auto partial=policy;
    partial.profiles[0].allowed[0].clear();
    partial.profiles[0].skills={"A","B"};
    const auto incomplete=propose_beta_backcrosses(planning_snapshot,partial,plan);
    check(!incomplete.at("input").at("routes").empty()&&incomplete.at("joint_start").at("route_ids").empty()
        &&incomplete.at("joint_start").at("donor_gaps").at("proposed:target:0")==json::array({"active:B"}),
        "Partial skill donors can be reviewed but the missing target prevents a joint recommendation");
    auto complementary=planning_snapshot;
    complementary["cats"][1]["active_skill_slots"]=json::array({"B"});
    const auto complete=propose_beta_backcrosses(complementary,partial,plan);
    check(complete.at("joint_start").at("route_ids").size()==1&&complete.at("joint_start").at("donor_gaps").empty(),
        "Complementary active skills supplied by separate donors allow a complete route");
    check(projected["routes"].size()==proposals["input"]["routes"].size(),"proposed routes pass the full inheritance and catalog contract");
    for(const auto& route:proposals["input"]["routes"])for(unsigned s=1;s<route["steps"].size();++s)
        check(route["steps"][s]["intermediate_source"]=="unknown","automatic future source roles do not invent a sex probability");
    auto stale_plan=plan;stale_plan["day"]=2;
    rejects([&]{propose_beta_backcrosses(planning_snapshot,policy,stale_plan);},"automatic route proposals reject a different-day plan");
    auto manual_plan=plan;manual_plan["room_scenarios"][0]["role"]="manual";
    check(propose_beta_backcrosses(planning_snapshot,policy,manual_plan)["input"]["routes"].empty(),"manual rooms cannot supply automatic planned starts");
    json retention={{"model","beta_joint_scenario_v1"},{"save_id",planning_snapshot["save_id"]},{"day",1},
        {"executable_sha256",rules.executable_sha256},{"source_state_version",1},{"source_session_id",nullptr},
        {"layouts",{{"original",{{"retained_parent_events",json::array({{{"parent_a","1"},{"parent_b","3"},{"room_id","R"},
            {"retained_offspring",{{"mean",.25}}}}})}}}}}};
    const auto retained_proposals=propose_beta_backcrosses(planning_snapshot,policy,plan,3,2,&retention);
    const auto contested=propose_beta_backcrosses(planning_snapshot,multi,plan,3,16,&retention);
    check(contested.at("joint_start").at("route_ids").size()==1,
        "Two Profiles cannot schedule the only retained pair twice");
    check(retained_proposals["input"]["routes"].size()==1&&retained_proposals["input"]["routes"][0]["parent_a"]=="1"&&
        retained_proposals["input"]["routes"][0]["parent_b"]=="3","automatic starts use first-generation retention evidence rather than only low-COI birth potential");
}
}
int main(){try{run();std::cout<<checks<<" conditional backcross checks passed\n";return 0;}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
