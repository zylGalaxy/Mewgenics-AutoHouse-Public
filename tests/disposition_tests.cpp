#include "autohouse/disposition.h"
#include "autohouse/recipient.h"
#include "autohouse/runtime_book.h"
#include "autohouse/beta_target.h"
#include "autohouse/edition.h"
#include <chrono>
#include "autohouse/daily_plan.h"
#include "autohouse/husbandry.h"
#include "autohouse/daily_cleanup.h"
#include "autohouse/genetics.h"
#include "autohouse/management.h"
#include <algorithm>
#include <iostream>
#include <fstream>
#include <stdexcept>
using namespace autohouse;
using nlohmann::json;
namespace {
unsigned checks=0;
void check(bool value,const char* message){++checks;if(!value)throw std::runtime_error(message);}
json fixture() {
    json s={{"snapshot_kind","live_house"},{"complete",true},{"house_scene_ready",true},{"management_ready",true},
        {"save_id","test03.sav"},{"day",545},{"state_version",1},{"game_build_id","27136843"},{"scene_cat_count",4},{"coins",100},
        {"source",{{"session_id","session"},{"live_memory",true},{"executable_sha256","64579ad5c1c8759867edeff7bbfc7b482245db71260917c05c938e88fe3cc8b0"}}},
        {"native_breeding_inputs",{{"complete",true},{"pair_count",6},{"aversion_probes",json::array()}}},
        {"cats",json::array()},{"pedigree",json::array()},
        {"rooms",json::array({{{"id","R"},{"cat_ids",{"a","b","c","d"}},{"resident_count",4},
            {"effective_attributes",{{"Comfort",0.}}},{"native_birth_rules",{{"comfort_multiplier",1.},{"comfort_multiplier_for_population",1.},{"comfort_cache_matches_population",true}}}}})}};
    for(const auto* id:{"a","b","c","d"}) {
        const bool special=std::string(id)=="b"||std::string(id)=="d";
        s["cats"].push_back({{"id",id},{"native_id64",std::string("native-")+id},{"is_kitten",false},{"retired",false},
            {"alive",true},{"stray",false},{"room_id","R"},{"location_kind","room"},{"in_adventure_box",false},{"injured",false},
            {"user_protected",false},{"sex_code",0},{"sex","male"},{"breeding_type",special?"special":"ordinary"},{"age_days",2},
            {"breeding_eligible",true},{"fertility",1.},{"physical_parts",json::array({{{"slot","head"},{"part_id",1}}})},
            {"active_skill_slots",json::array()},{"passive_slots",json::array()},{"compatibility",json::object()},{"native_pair_kinship",json::object()}});
        s["pedigree"].push_back({{"id",id},{"confirmed_founder",true}});
    }
    for(auto& c:s["cats"])for(const auto& other:s["cats"])if(c["id"]!=other["id"]) {
        const auto id=other["id"].get<std::string>();c["compatibility"][id]=.5;c["native_pair_kinship"][id]=.25;
    }
    return s;
}
json policy(){return {{"asset_library_initialized",true},{"profiles",json::array()},{"protected_ids",{"a","c"}}};}
json tasks(){return {{"schema_version",1},{"save_id","test03.sav"},{"tasks",json::array()}};}
json request(const json& s,const json& p,const json& t,json ids,bool execute=true) {
    json actions=json::array();for(const auto& id:ids)actions.push_back({{"kind","DiscardLiveCat"},{"subject_id",id}});
    return {{"schema_version",1},{"request_id","test"},{"execute",execute},{"save_id",s["save_id"]},{"day",s["day"]},
        {"state_version",s["state_version"]},{"session_id",s["source"]["session_id"]},{"actions",actions},
        {"selection_context",{{"schema_version",1},{"policy",p},{"tasks",t}}}};
}
void erase_native(json& s,const std::string& id) {
    auto& cats=s["cats"];cats.erase(std::remove_if(cats.begin(),cats.end(),[&](const json& c){return c["id"]==id;}),cats.end());
    for(auto& c:cats){c["compatibility"].erase(id);c["native_pair_kinship"].erase(id);}
    auto& members=s["rooms"][0]["cat_ids"];members.erase(std::find(members.begin(),members.end(),json(id)));
    s["rooms"][0]["resident_count"]=members.size();s["scene_cat_count"]=cats.size();s["native_breeding_inputs"]["pair_count"]=cats.size()*(cats.size()-1)/2;
}
void p0(){
    auto s=fixture();
    {
        auto raw=s.at("cats");
        for(auto& c:raw)c["house_alive_raw"]=true;
        raw[0]["is_kitten"]=true;raw[1]["retired"]=true;raw[2]["alive"]=raw[2]["house_alive_raw"]=false;
        raw[3]["house_alive_raw"]=false;
        for(size_t i=0;i<recipients.size();++i){
            auto& npc=recipients[i];
            auto observed=recipient_observation(npc,{0,1,1},raw);
            check(observed["cats"][raw[i]["id"].get<std::string>()]["eligible"]==true&&
                !observed["cats"].contains("d"),"native recipient requirements");
            check(recipient_observation(npc,{1,1,1},raw)["accepting"]==false&&
                recipient_observation(npc,{0,0,1},raw)["accepting"]==false&&
                recipient_observation(npc,{0,1,2},raw)["accepting"].is_null(),"native gates are tri-state");
        }
    }
    s["game_build_id"]="27561992";
    s["source"]["executable_sha256"]=std::string(beta_executable_sha256("27561992"));
    const auto base=s;
    const auto save=s.at("save_id");
    auto cfg=daily_plan_config({{"schema_version",1},{"rules",{{"game_build_id","27561992"}}},{"policy",policy()},
        {"planner",{{"rooms",json::array({{{"id","R"},{"role","safe"},{"safe",true},{"capacity",160}}})}}},
        {"samples",128},{"max_daily_disposals",10},{"max_daily_adoptions",2}});
    auto& p=cfg.husbandry;
    p={{"save_id",save},{"enabled",false},{"target",120}};
    auto resize=[&](unsigned count){
        s=base;
        while(s.at("cats").size()<count){
            auto cat=base.at("cats")[1];
            const auto id="extra"+std::to_string(s["cats"].size());
            cat["id"]=id;cat["native_id64"]="native-"+id;
            s["cats"].push_back(cat);s["rooms"][0]["cat_ids"].push_back(id);
        }
        s["scene_cat_count"]=s["rooms"][0]["resident_count"]=count;
    };
    resize(136);s["food"]=500;
    check(review_husbandry(s,cfg).at("actions").empty(),"A1 quota is not a target");
    p["food_mode"]="warn";p["food_reserve"]=100;s["food"]=0;
    check(review_husbandry(s,cfg).at("actions").empty()&&adoption_limit(s,cfg)==2,"A1 warning alone");
    p["food_mode"]="pause";
    check(!adoption_limit(s,cfg)&&review_husbandry(s,cfg).at("actions").empty(),"food pause is separate");
    p["food_mode"]="off";
    resize(123);p["enabled"]=true;
    const auto batch=review_husbandry(s,cfg);
    const auto excluded=review_husbandry(s,cfg,json::object(),{{"exclude",{"b"}}});
    check(excluded.at("actions").size()==3&&excluded.at("skipped").at("b")=="excluded"&&excluded.at("actions")!=batch.at("actions"),
        "A2 explicit exclusion recomputes preview");
    check(batch.at("actions").size()==3&&batch.at("after")==120,"A2 clamp");
    check(confirm_husbandry(s,cfg,json::object(),batch,{{"confirmed",false}}).is_null(),"A2 cancelled");
    std::reverse(s["cats"].begin(),s["cats"].end());
    check(batch==review_husbandry(s,cfg),"A3 stable ordering");
    for(auto& cat:s["cats"])if(cat.at("id")!="b")cat["disposal_blocked"]=true;
    check(review_husbandry(s,cfg).at("remaining")==2,"A2 shortfall");
    resize(118);
    for(auto id:{"box1","box2","dead1","dead2","visitor"}){
        auto c=base["cats"][0];
        c["id"]=id;c["native_id64"]=id;
        if(std::string(id).starts_with("box")){c["in_adventure_box"]=true;c["location_kind"]="box";}
        else if(std::string(id)=="visitor"){c["stray"]=true;c["location_kind"]="outside_or_unassigned";}
        else c["alive"]=false;
        s["cats"].push_back(c);
    }
    s["pending_returns"]=json::array({{{"id","away"},{"native_id64","away"},{"room_id","R"}}});
    auto census=resident_census(s);
    check(census.at("population")==121&&census.at("reserved").at("R")==1&&census.at("occupied").at("R")==120&&
        review_husbandry(s,cfg).at("actions").size()==1,"A6 box, returns, visitors and dead");
    s["cats"].erase(s["cats"].begin());
    check(!adoption_limit(s,cfg),"A6 no refill at cap");
    s["pending_returns"][0]["native_id64"]="box1";
    check(resident_census(s).at("ready")==false&&review_husbandry(s,cfg).at("actions").empty(),"A6 identity conflict");
    s=base;p["target"]=2;
    p["young"]=4;
    check(review_husbandry(s,cfg).at("actions").empty(),"A2 prevent reserve deficit");
    p.erase("young");
    json record={{"day",545},{"save_id",save},{"completed",9},{"epoch",1},{"policy_version",1},{"confirmed_target",2}};
    check(review_husbandry(s,cfg,record).at("actions").size()==1,"A4 same-day quota");
    record["completed"]=0;
    auto before=review_husbandry(s,cfg,record);
    auto approve=[&](){return confirm_husbandry(s,cfg,record,before,
        {{"confirmed",true},{"confirmed_save",save},{"confirmed_target",2},{"scope",before.at("scope")},{"actions",before.at("actions")}});};
    const auto dir=std::filesystem::temp_directory_path()/("p0-review-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    check(std::filesystem::create_directory(dir),"new test directory");
    auto init=json{{"schema",1},{"save_id",save},{"identity","campaign"},{"epoch",1},{"day",545},
        {"completed",0},{"pending",false},{"planned",true}};
    for(auto key:{"collection","tasks","movement_locks","manual_rooms","pending_returns"})init[key]=json::array();
    json first;
    for(auto edition:{Edition::user,Edition::developer}){
        EditionSession owner(dir,edition,"test03.sav","campaign",true);
        if(edition==Edition::user)owner.initialize(init);
        auto report=owner.review(s,cfg);
        auto comparison=report;comparison.erase("scope");
        if(edition==Edition::user){first=comparison;continue;}
        check(first==comparison,"H1 identical candidates, reasons and impacts");
        auto approved=owner.claim(s,cfg,report,{{"confirmed",true},{"confirmed_save",save},{"confirmed_target",2},
            {"scope",report.at("scope")},{"actions",report.at("actions")}});
        check(owner.record().at("pending")==true,"H2 durable claim");
        auto simulated=run_disposition_request(approved,base,[&]{return s;},[&](const json& a){erase_native(s,a.at("subject_id"));});
        owner.finish(simulated);
        check(owner.record().at("completed")==2&&owner.record().at("pending")==false,"H2 verified quota");
    }
    {
        EditionSession next(dir,Edition::user,"test03.sav","campaign",true);
        check(next.record().at("completed")==2&&next.record().at("planned")==true,"H2 quota survives switch");
    }
    auto qa=base;
    qa["collection"]={{"ready",true},{"members",json::object()}};
    json bound={{"schema_version",1},{"request_id","ticket"},{"session_id",qa.at("source").at("session_id")},
        {"save_id",save},{"day",545},{"state_version",qa.at("state_version")},{"execute",false},{"actions",json::array()},
        {"population",{{"confirmed_save",save},{"confirmed_target",2}}}};
    {
        RuntimeBook book;
        book.check(dir/"real",Edition::developer,qa);
        book.observe(qa,&cfg,false);
        auto review=book.preview(qa,cfg,bound);
        check(review.at("actions").size()==2,"runtime exact batch preview");
        auto approval=bound;
        approval["execute"]=true;
        approval["request_id"]="ticket2";
        approval["actions"]=review.at("actions");
        approval["population"]["confirmed"]=true;
        approval["population"]["preview_id"]="ticket";
        book.cancel();
        bool refused=false;
        try{book.claim(qa,cfg,approval);}catch(const std::exception&){refused=true;}
        check(refused&&!book.pending(),"runtime cancel consumes confirmation");
        book.start(qa,cfg,bound);
        auto changed=qa;changed["cats"].back()["disposal_blocked"]=true;
        refused=false;
        try{book.collect(changed);}catch(const std::exception&){refused=true;}
        check(refused&&!book.pending()&&!book.computing(),"Reject stale background review");
        book.start(qa,cfg,bound);
        check(book.collect(qa)==review,"Background and foreground preview agree");
        book.start(qa,cfg,approval);
        auto request=book.collect(qa);
        auto old=qa;
        json outcome={{"actions",request.at("actions")},{"request_id",request.at("request_id")},
            {"results",json::array()},{"success",false}};
        auto interrupted=outcome;
        auto test=qa;
        ReviewedDiscardBatch interruption{request,qa};
        unsigned calls=0;
        auto apply=[&](const json& a){++calls;erase_native(test,a.at("subject_id"));};
        check(!interruption.tick(interrupted,test,apply)&&calls==1&&interrupted.at("results").empty(),"Defer readback");
        test["cats"].back()["disposal_blocked"]=true;
        refused=false;try{interruption.tick(interrupted,test,apply);}catch(const std::exception&){refused=true;}
        check(refused&&calls==1&&interruption.stopped,"Interrupt on new protection without second call");
        ReviewedDiscardBatch sequence{request,qa};
        auto act=[&](const json& a){erase_native(qa,a.at("subject_id"));};
        check(!sequence.tick(outcome,qa,act)&&!sequence.tick(outcome,qa,act)&&sequence.tick(outcome,qa,act)&&
            outcome.at("results").size()==2,"Three observations verify two actions");
        outcome["success"]=true;
        outcome["persistence"]={{"status","native_guarded_request_returned"}};
        book.finish(outcome);
        check(book.record()["completed"]==2&&book.ready(),"runtime uses only verified receipts");
        bool rollback=false;
        try{book.check(dir/"real",Edition::developer,old);}catch(const std::exception&){rollback=true;}
        check(rollback,"same-day rollback rejected");
        book.mark_planned(545);
    }
    {
        RuntimeBook second;
        second.check(dir/"real",Edition::user,qa);
        second.observe(qa,nullptr,false);
        check(second.planned()&&second.record()["completed"]==2,"live record survives switch");
        const auto resident=qa["cats"][0]["id"];
        qa["cats"][0].update({{"stray",true},{"room_id",nullptr},{"location_kind","outside_or_unassigned"}});
        second.check(dir/"real",Edition::user,qa);
        second.observe(qa,nullptr,false);
        check(qa["cats"][0]["stray"]==false&&qa.at("pending_returns")[0].at("room_id")=="R"&&
            qa.at("pending_returns")[0].at("id")==resident&&resident_census(qa).at("population")==2,
            "G4 cancelled return retains ownership, population and origin");
    }
    std::filesystem::remove_all(dir);
    s=base;
    auto req=approve();
    unsigned writes=0,reads=0;
    auto result=run_disposition_request(req,base,[&]{
        if(++reads==4)s["cats"].back()["disposal_blocked"]=true;
        return s;
    },[&](const json& a){++writes;erase_native(s,a.at("subject_id"));});
    check(writes==1&&result.at("success")==false,"A4 stop on new collection without replacement");
    s=base;record["epoch"]=2;
    bool stale=false;try{approve();}catch(const std::exception&){stale=true;}
    check(stale,"A5 stale authorization");
    cfg.planner["rooms"][0]["capacity"]=3;
    cfg.planner["rooms"].push_back({{"id","B"},{"role","safe"},{"safe",true},{"capacity",4}});
    s["rooms"].push_back({{"id","B"},{"cat_ids",json::array()},{"resident_count",0}});
    s["cats"][1]["disposal_blocked"]=true;
    p["enabled"]=false;
    const auto move=review_husbandry(s,cfg);
    check(move.at("moves").size()==1&&move.at("projected_occupancy").at("B")==1&&
        move.at("projected_occupancy").at("R")==3&&move.at("actions").empty(),"A3 B3 collection may move");
    s["rooms"][0]["effective_attributes"]={{"Comfort",-12.},{"Health",5.}};
    auto crowded=s;
    for(int i=0;i<34;++i){
        auto cat=s.at("cats")[0];cat["id"]=cat["native_id64"]="crowd"+std::to_string(i);
        cat["injured"]=i<14;crowded["cats"].push_back(cat);
    }
    auto config_rooms=planner_settings(crowded,cfg.planner);
    json relief=json::array();
    for(int i=0;i<3;++i)relief.push_back({{"id","crowd"+std::to_string(i+18)},{"to","B"}});
    const auto check_night=[&](const json& moves){return overnight_review(crowded,house_from_json(crowded),config_rooms,
        resident_census(crowded),moves,{{"routes",json::object()}},p);};
    auto now=check_night(json::array()),later=check_night(relief);
    check(now["rooms"]["R"]["injured"].size()==14&&now["rooms"]["R"]["risks"].size()>=2&&
        later["rooms"]["R"]["comfort"]==-9.&&!later["rooms"]["R"]["risks"].empty()&&!later.contains("food"),
        "C4 risk survives +3 comfort and declared safe");
    auto shortage=crowded;
    shortage["game_build_id"]="27561992";shortage["food"]=0;
    shortage["furniture"].push_back({{"type_id","poop"},{"instance_id","emergency"},{"room_id","R"}});
    const auto baseline_house=house_from_json(crowded);
    const auto check_warning=[&](const std::string& mode){
        return overnight_review(shortage,baseline_house,config_rooms,resident_census(shortage),json::array(),
            {{"routes",json::object()}},{{"food_mode",mode}});
    };
    check(check_warning("pause").at("food").at("emergency_cleanup_review").at("placed_poop")==1,
        "C3 starvation review requires available waste");
    check(!check_warning("warn").at("food").contains("emergency_cleanup_review"),"C3 warning mode does not change cleanup");
    shortage["cats"][0]["alive"]=false;
    shortage["cats"][0]["location_kind"]="room";
    check(check_warning("pause").at("food").at("emergency_cleanup_review").at("bodies_in_rooms")==1,
        "C3 corpse review even without a confirmed food amount");
    shortage["food"]=500;
    check(!check_warning("pause").at("food").contains("emergency_cleanup_review"),"C3 stocked house no cleanup warning");
    shortage["food"]=0;
    shortage["game_build_id"]="other";
    check(!check_warning("pause").at("food").contains("emergency_cleanup_review"),"Unknown build no emergency claim");
    auto& left=crowded["cats"][22];
    auto& right=crowded["cats"][23];
    left["relationships"]={{"enemy_id_raw",right.at("id")},{"hate_raw",.25}};
    check(check_night(json::array())["rooms"]["R"]["mutual_hostility"].empty(),"C4 unilateral field is not reciprocal");
    right["relationships"]={{"enemy_id_raw",left.at("id")},{"hate_raw",.22}};
    check(check_night(json::array())["rooms"]["R"]["mutual_hostility"].size()==1,"C4 deduplicate reciprocal fields");
    check(check_night(json::array({{{"id",right.at("id")},{"to","B"}}}))["rooms"]["R"]["mutual_hostility"].empty(),
        "C4 separate projected rivals");
    cfg.planner["rooms"].erase(1);cfg.planner["rooms"][0]["capacity"]=5;
    s=base;
    json prefs={{"enabled",true},{"selected",json::array()}};
    check(donation_review(s,prefs).at("status")=="no_npc_selected","G1 no default NPC");
    prefs["selected"]={"Tink","Frank"};
    for(auto npc:{"Tink","Frank"}){
        auto& evidence=s["npc_observations"][npc];
        evidence["unlocked"]=true;
        for(const auto& c:s["cats"])evidence["cats"][c.at("id").get<std::string>()]=
            {{"native_id64",c.at("native_id64")},{"eligible",c["id"]=="b"||c["id"]=="d"}};
    }
    check(donation_review(s,prefs).at("holds").size()==2,"G2 unique candidates");
    prefs["save_id"]="other.sav";
    check(donation_review(s,prefs).at("holds").empty(),"G1 save scope");
    prefs.erase("save_id");p["donations"]=prefs;
    cfg.policy_input["profiles"]=json::array({{{"id","route"},{"allowed",{{"tail",{"tail:2"}},{"head",{"head:3"}}}}}});
    cfg.policy=policy_from_json(cfg.policy_input);
    for(auto index:{1,3})s["cats"][index]["physical_parts"].push_back({{"slot","tail"},{"part_id",2}});
    const auto send=review_husbandry(s,cfg,json::object(),{{"send",{{"b","Tink"},{"d","Frank"}}}});
    check(!send.at("donations").at("conflicts").empty(),"G2 two donors cannot both leave");
    s["cats"][3]["breeding_eligible"]=false;
    auto h=house_from_json(s);
    check(!asset_removal_blocker(h,cfg.policy,"b").empty(),"B1 partial last breeder");
    for(auto status:{"box","visitor","unknown","manual"}){
        auto altered=h;
        auto& alt=altered.cats[3];
        alt.breeding_eligible=true;
        if(std::string(status)=="box")alt.in_adventure_box=true;
        if(std::string(status)=="visitor")alt.stray=true;
        if(std::string(status)=="unknown")alt.breeding_eligible.reset();
        if(std::string(status)=="manual")alt.managed=false;
        check(!asset_removal_blocker(altered,cfg.policy,"b").empty(),"B1 unavailable duplicate");
    }
    s["cats"][1]["active_skill_slots"]={"Flash2"};
    s["cats"][1]["passive_slots"]={"SkillShare"};
    h=house_from_json(s);
    check(h.cats[1].skills.contains("Flash")&&h.cats[1].displayed_skills.contains("Flash2")&&
        h.cats[1].passives.empty(),"B2 distinct display and inherited IDs");
    auto skill_policy=cfg.policy;skill_policy.profiles[0].skills={"Flash"};
    auto basic=h;basic.cats[1].displayed_skills={"Flash"};
    check(donor_stock(h,skill_policy)==donor_stock(basic,skill_policy)&&
        !asset_removal_blocker(h,skill_policy,"b").empty(),"B2 upgraded donor retained");
    s=base;
    for(auto& c:s["cats"])c["alive"]=false;
    s["cats"][2]["disposal_blocked"]=true;
    s["furniture"]=json::array({{{"instance_id","poop"},{"type_id","poop"},{"room_id","R"},{"locked",false}}});
    auto& rule=s["npc_observations"]["Organ Grinder"];
    rule["unlocked"]=true;
    for(auto id:{"a","c","d"})rule["cats"][id]={{"native_id64",std::string("native-")+id},{"eligible",std::string(id)=="a"}};
    auto cleanup=daily_cleanup_config({{"schema_version",1},{"save_id",save},{"cleanup_dead",true},{"cleanup_poop",true},{"whole_house",true},
        {"donations",{{"enabled",true},{"selected",{"Organ Grinder"}}}}});
    auto actions=prepare_daily_cleanup(cleanup,open_daily_cleanup(cleanup,s.at("source").at("executable_sha256"),nullptr),s,1).at("request").at("actions");
    check(actions.size()==2&&actions[0].at("subject_id")=="d"&&actions[1].at("kind")=="CleanPoop","G3 unknown and eligible held, no planner");
}
void run() {
    p0();
    auto state=fixture();const auto original=state;auto p=policy();auto t=tasks();
    auto preview=disposition_preview(state,p,t);
    {
        auto archive=state;archive["management_ready"]=false;
        const auto review=review_disposition(archive,p,t,{"R"});
        check(!review.contains("actions")&&review.at("decisions")[1].at("eligible")==true,"archive review emits no actions");
        check(review_disposition(archive,p,t,{}).at("decisions")[1].at("reason")=="manual_room","custom manual room protected");
        for(auto field:{"retired","is_kitten","injured","in_adventure_box","user_protected"}){
            auto changed=state;changed["cats"][1][field]=true;
            check(disposition_preview(changed,p,t).at("actions").size()==1,"protected status");
            changed["cats"][1].erase(field);
            check(disposition_preview(changed,p,t).at("actions").size()==1,"unknown status");
        }
        auto manual=state,ledger=t;
        manual["save_id"]=ledger["save_id"]="steamcampaign03.sav";
        manual["rooms"][0]["id"]="Floor1_Small";
        for(auto& c:manual["cats"])c["room_id"]="Floor1_Small";
        check(disposition_preview(manual,p,ledger).at("actions").empty(),"third slot manual room");
    }
    {
        auto guarded=state;
        guarded["cats"][1]["disposal_blocked"]=true;
        const auto review=disposition_preview(guarded,p,t);
        check(review["actions"].size()==1 && review["decisions"][1]["reason"]=="collection","collection blocks disposal without locking");
        unsigned calls=0;
        const auto denied=run_disposition_request(request(guarded,p,t,{"b"}),guarded,[&]{return guarded;},[&](const json&){++calls;});
        check(!calls && denied["success"]==false,"single collection request blocked");
        guarded["cats"][1]["collection_guard"]="long_term_breeding";
        const auto breed=disposition_preview(guarded,p,t);
        check(breed.at("actions").size()==1&&breed["decisions"][1]["reason"]=="long_term_review","review only");
        auto stock=p;
        stock["valuable_skills"]={"Rare"};
        guarded["cats"][1]["active_skill_slots"]={"Rare"};
        check(disposition_preview(guarded,stock,t)["decisions"][1]["reason"]=="target_skill_donor","long-term sole donor retained");
        guarded["cats"][1]["active_skill_slots"]=json::array();
        check(disposition_preview(guarded,stock,t)["decisions"][1]["reason"]=="long_term_review","lost target requires review");
        guarded["runtime_task_tracking"]={{"in_scope",true},{"ready",true},{"protected_ids",{"b"}}};
        check(disposition_preview(guarded,p,t)["decisions"][1]["reason"]=="runtime_actual_task","long-term hold preserves task protection");
        guarded.erase("runtime_task_tracking");
        guarded["cats"][1]["retired"]=true;
        check(disposition_preview(guarded,p,t)["decisions"][1]["reason"]=="retired","retirement remains protected");
        guarded["cats"][1]["retired"]=false;
        guarded["cats"][1]["breeding_eligible"]=false;
        check(disposition_preview(guarded,p,t)["decisions"][1]["reason"]=="breeding_temporarily_unavailable","no review while unavailable");
        guarded["cats"][1]["breeding_eligible"]=true;
        guarded["cats"][1]["injured"]=true;
        check(disposition_preview(guarded,p,t)["decisions"][1]["reason"]=="injured","health before review");
    }
    check(preview["actions"].size()==2,"default simplified mode only proposes unprotected special residents");
    auto updated=state;updated["game_build_id"]="27215874";
    updated["source"]["executable_sha256"]="2817c169ed2ff2e35a87a2ad010d45b0a163fe1bedf3a6b0bb9f4eadb6fef2c5";
    check(disposition_preview(updated,p,t)["actions"]==preview["actions"],"new build preserves protected disposition preflight");
    updated["source"]["executable_sha256"]=state["source"]["executable_sha256"];
    auto wrong_build=request(updated,p,t,{"b"},false);
    const auto wrong_result=run_disposition_request(wrong_build,updated,[&]{return updated;},[](const json&){
        throw std::runtime_error("Mismatched build ran a disposition");
    });
    check(wrong_result["success"]==false,"new build rejects the old build fingerprint");
    auto kept=p;kept["selection"]["simplify_breeding_types"]=false;
    check(disposition_preview(state,kept,t)["actions"].empty(),"retention mode does not discard merely for special type");
    kept=p;kept["selection"]["discard_nonstandard_breeding"]=false;
    check(disposition_preview(state,kept,t)["actions"].empty(),"advanced special-discard switch is independent");
    kept["selection"]["discard_redundant_live"]=true;
    kept["protected_ids"]={"c"};
    const auto ordinary_only=disposition_preview(state,kept,t).at("actions");
    check(ordinary_only.size()==1 && ordinary_only.front().at("subject_id")=="a",
        "General redundancy must not override disabled special disposal in simplified mode");
    unsigned attempted=0;
    {
        auto hurt=state;
        hurt["cats"][1]["injured"]=true;
        const auto daily=disposition_preview(hurt,p,t).at("actions");
        check(daily.size()==1&&daily.front().at("subject_id")=="d","daily selection skips injured resident");
        const auto rejected=run_disposition_request(request(hurt,p,t,{"d","b"}),hurt,[&]{return hurt;},
            [&](const json&){++attempted;});
        check(rejected.at("success")==false&&attempted==0,"injured second subject prevents partial disposal");
        hurt["cats"][1]["injured"]=nullptr;
        check(review_disposition(hurt,p,t,{"R"}).at("decisions")[1].at("reason")=="unknown_selection_input",
              "unknown injury does not authorize removal");
        hurt["cats"][1]["injured"]=false;
        check(disposition_preview(hurt,p,t)==preview,"healed member is reevaluated without permanent lock");
    }
    const auto denied=run_disposition_request(request(state,kept,t,{"a","b"}),state,[&]{return state;},
        [&](const json&){++attempted;});
    check(denied.at("success")==false && attempted==0,"Reject a disabled special disposal before any removal");
    kept=p;kept["asset_library_initialized"]=false;
    check(disposition_preview(state,kept,t)["actions"].empty(),"uninitialized asset library blocks live discard");
    kept=p;kept["valuable_skills"]={"Rare"};state["cats"][1]["active_skill_slots"]={"Rare"};
    check(disposition_preview(state,kept,t)["actions"].size()==1,"valuable skill protects a special donor");state=original;
    kept=p;kept["selection"]["simplify_breeding_types"]=false;kept["selection"]["discard_redundant_live"]=true;
    check(disposition_preview(state,kept,t)["actions"].size()==2,"retention mode still honors explicitly enabled ordinary redundancy policy");
    auto unknown=state;unknown["cats"][1]["sex_code"]=3;
    check(disposition_preview(unknown,p,t)["actions"].size()==1,"unrecognized native sex cannot be disposed using a neutral label fallback");
    auto runtime=state;runtime["runtime_task_tracking"]={{"in_scope",true},{"ready",true},{"protected_ids",{"b"}}};
    check(disposition_preview(runtime,p,t)["actions"].size()==1,"Runtime actual task protection does not depend on caller-supplied task context");
    runtime["runtime_task_tracking"]["ready"]=false;
    check(disposition_preview(runtime,p,t)["actions"].empty(),"unavailable Runtime task ledger blocks live disposition for its save");
    runtime["runtime_task_tracking"]["in_scope"]=false;
    check(disposition_preview(runtime,p,t)["actions"].size()==2,"task state of another save does not protect coincident numeric IDs");
    kept=p;kept["profiles"]=json::array({{{"id","target"},{"allowed",{{"head",{"head:2"}}}}}});
    state["cats"][0]["physical_parts"][0]["part_id"]=2;state["cats"][1]["native_pair_kinship"]["a"]=0.;
    check(disposition_preview(state,kept,t)["actions"].size()==1,"low-native-kinship donor is preserved for the target stock");state=original;
    kept=p;kept["profiles"]=json::array({{{"id","target"},{"allowed",{{"head",{"head:2"}}}}}});
    t["tasks"].push_back({{"id","active"},{"profile_id","target"},{"stage","donor_cross"},{"participants",{"b"}}});
    check(disposition_preview(state,kept,t)["actions"].size()==1,"active task protects its actual participant");t=tasks();
    unsigned calls=0;auto read=[&]{return state;};auto apply=[&](const json& a){++calls;erase_native(state,a.at("subject_id"));};
    auto req=request(state,p,t,{"b"},false);auto result=run_disposition_request(req,state,read,apply);
    check(result["success"]==true&&!calls&&state==original,"preview invokes no native action");
    auto single=req;
    single["selection_context"]["managed_rooms"]={"R"};
    single["actions"][0]["native_id64"]="native-b";
    single["actions"][0]["source_room"]="R";
    check(run_disposition_request(single,state,read,apply)["success"]==true&&!calls,"bound single preview");
    auto readonly=state;readonly["management_ready"]=false;
    const auto peek=[&]{return preview_single_resident(single,readonly,[&]{return readonly;});};
    check(peek().at("success")==true&&peek().at("game_writes")==false,"read-only resident check");
    single["execute"]=true;check(!peek().at("success").get<bool>(),"read-only endpoint rejects execution");single["execute"]=false;
    single["selection_context"]["managed_rooms"]=json::array();
    check(peek().at("success")==false,"out-of-scope room");single["selection_context"]["managed_rooms"]={"R"};
    for(auto key:{"native_id64","source_room"}){
        auto bad=single;bad["execute"]=true;bad["actions"][0][key]="other";
        check(run_disposition_request(bad,state,read,apply)["success"]==false&&!calls,"changed identity or source");
    }
    single["execute"]=true;single["actions"].push_back({{"kind","DiscardLiveCat"},{"subject_id","d"}});
    check(run_disposition_request(single,state,read,apply)["success"]==false&&!calls,"single confirmation cannot authorize batch");
    auto stale=req;stale["state_version"]=0;result=run_disposition_request(stale,state,read,apply);
    check(result["success"]==false&&!calls,"stale disposition preview is rejected");
    auto invalid=request(state,p,t,{"b","a"});result=run_disposition_request(invalid,state,read,apply);
    check(result["success"]==false&&!calls,"protected later action rejects the whole sequence before the first write");
    result=run_disposition_request(request(state,p,t,{"b","b"}),state,read,apply);
    check(result["success"]==false&&!calls,"duplicate native removal cannot be replayed");
    result=run_management_request(request(state,p,t,{"b"}),state,read,apply);
    check(result["success"]==false&&!calls,"M1 cleanup does not gain live-discard authority");
    result=run_disposition_request(request(state,p,t,{"b","d"}),state,read,apply);
    check(result["success"]==true&&calls==2&&state["cats"].size()==2,"explicit valid sequence revalidates and verifies each native removal");
    state=original;calls=0;auto corrupt=[&](const json& a){apply(a);state["coins"]=99;};
    result=run_disposition_request(request(state,p,t,{"b","d"}),state,read,corrupt);
    check(result["success"]==false&&result["game_writes"]==true&&calls==1,"unrelated postcondition change stops dependent native actions without replay");
    state=original;calls=0;auto lost=[&](const json& a){apply(a);state["source"]["session_id"]="other";};
    result=run_disposition_request(request(state,p,t,{"b"}),state,read,lost);
    check(result["success"]==false&&calls==1,"session loss after native disposition is a partial failure");
    state=original;calls=0;
    state["catalog_annotation"]={{"counts",{{"resolved",4},{"unresolved",4},{"empty",8}}}};
    for(auto& c:state["cats"])c["catalog"]={{"physical_parts",json::array({{{"status","resolved"}}})},
        {"active_skill_slots",json::array({{{"status","empty"}}})},
        {"passive_slots",json::array({{{"status","empty"}}})},{"disorder_slots",json::array({{{"status","unresolved"}}})}};
    auto unresolved=state;
    unresolved["cats"][1]["catalog"]["active_skill_slots"][0]["status"]="unresolved";
    check(disposition_preview(unresolved,p,t)["actions"].size()==1,"unknown active cannot release a resident");
    const auto annotated=state;
    auto annotated_apply=[&](const json& a){apply(a);auto& n=state["catalog_annotation"]["counts"];
        n["resolved"]=n["resolved"].get<unsigned>()-1;n["unresolved"]=n["unresolved"].get<unsigned>()-1;n["empty"]=n["empty"].get<unsigned>()-2;};
    result=run_disposition_request(request(state,p,t,{"b"}),state,read,annotated_apply);
    check(result["success"]==true&&calls==1,"native removal subtracts exactly the removed cat's annotation statuses");
    state=annotated;calls=0;auto bad_counts=[&](const json& a){annotated_apply(a);state["catalog_annotation"]["counts"]["resolved"]=0;};
    result=run_disposition_request(request(state,p,t,{"b"}),state,read,bad_counts);
    check(result["success"]==false&&calls==1,"unexpected annotation counts stop the sequence rather than being ignored");

    state=original;calls=0;
    const auto exe=state["source"]["executable_sha256"].get<std::string>();
    const auto dom=DailyStockAction::dispose, adopt=DailyStockAction::adopt;
    auto settings=json{{"rooms",json::array({{{"id","R"},{"role","safe"},{"safe",true},{"capacity",5}}})},{"task_ids",{"b"}}};
    auto config=daily_plan_config({{"schema_version",1},{"rules",{{"game_build_id","27136843"}}},{"policy",p},
        {"planner",settings},{"samples",128},{"max_daily_disposals",2},{"max_daily_adoptions",2}});
    auto journal=open_daily_stock("test03.sav",exe,dom,nullptr);
    auto run=prepare_daily_stock(config,journal,state,dom);
    check(run.at("request").at("actions").empty(),"legacy quota grants no disposal permission");
    config.husbandry={{"save_id","test03.sav"},{"enabled",true},{"target",3}};
    const json ledger={{"confirmed_target",3},{"policy_version",1},{"day",545},{"save_id","test03.sav"},{"completed",0},{"epoch","session-1"}};
    const auto batch=review_husbandry(state,config,ledger);
    run["request"]=confirm_husbandry(state,config,ledger,batch,
        {{"confirmed",true},{"confirmed_save","test03.sav"},{"confirmed_target",3},{"scope",batch.at("scope")},{"actions",batch.at("actions")}});
    config.husbandry=json::object();
    check(run["request"]["actions"].size()==1 && run["request"]["actions"][0]["subject_id"]=="d",
        "Daily disposition follows the configured native protection and never selects a protected task cat");
    journal["runs"].push_back(run);
    check(!daily_stock_ready(journal,state)&&prepare_daily_stock(config,journal,state,dom).is_null(),
        "A persisted stock claim blocks replay and dependent phases after interrupted execution");
    result=run_disposition_request(run.at("request"),state,read,apply);
    result["persistence"]={{"status","native_guarded_request_returned"}};
    auto reloaded=state;reloaded["source"]["session_id"]="restarted";
    auto restored=original;restored["source"]["session_id"]="restarted";
    check(recover_daily_stock(journal,state).is_null() && recover_daily_stock(journal,restored).is_null(),
        "A matching process or restored disposition target cannot recover the stock claim");
    auto recovered_journal=journal;
    recovered_journal["runs"].back()=recover_daily_stock(journal,reloaded);
    recovered_journal=open_daily_stock("test03.sav",exe,dom,recovered_journal);
    const auto& recovery=recovered_journal["runs"].back();
    check(recovery["status"]=="recovered" && !recovery.contains("result") &&
          daily_stock_ready(recovered_journal,reloaded) && prepare_daily_stock(config,recovered_journal,reloaded,dom).is_null(),
        "A reloaded disposition postcondition advances the stage without replay or a synthetic receipt");
    finish_daily_stock(run,result,state);
    check(run["status"]=="verified"&&calls==1,"Automatic disposition goes through the same native readback path");
    journal["runs"].back()=run;
    auto tomorrow=reloaded;tomorrow["day"]=546;
    check(daily_stock_ready(journal,reloaded) && !daily_stock_ready(journal,tomorrow) &&
          !daily_stock_ready(journal,restored),
        "A verified date is insufficient if the discarded resident reappears or the day changed");

    state=original;
    state["rooms"][0]["native_birth_rules"]["prevent_kittens"]=false;
    auto stray=state["cats"][1];
    stray["stray"]=true;stray["room_id"]=nullptr;stray["location_kind"]="outside_or_unassigned";
    stray["id"]="e";stray["active_skill_slots"]={"Rare"};
    state["cats"].push_back(stray);
    stray["id"]="f";stray["active_skill_slots"]=json::array();
    state["cats"].push_back(stray);
    stray["id"]="g";stray["active_skill_slots"]={"Rare"};
    state["cats"].push_back(stray);
    config.policy.valuable_skills={"Rare"};
    journal=open_daily_stock("test03.sav",exe,adopt,nullptr);
    run=prepare_daily_stock(config,journal,state,adopt);
    check(run["request"]["actions"].size()==1 && run["request"]["actions"][0]["subject_id"]=="e",
        "Adoption retains a special-type valuable donor, rejects a valueless stray and respects vacancy");
    auto ranked=state;
    ranked["cats"][4]["id"]="10";
    ranked["cats"][6]["id"]="2";
    ranked["cats"][0]["active_skill_slots"]={"Rare"};
    ranked["cats"][6]["active_skill_slots"]={"Missing2"};
    auto prioritized=config;
    prioritized.policy.valuable_skills.insert("Missing");
    check(prepare_daily_stock(prioritized,journal,ranked,adopt).at("request").at("actions")[0]["subject_id"]=="2",
        "C1 missing source ahead of duplicate even when lexicographically later");
    auto skill_only=config;
    skill_only.policy.valuable_skills.clear();
    Profile goal;goal.id="skills";goal.skills={"Missing"};goal.passives={"Passive"};
    skill_only.policy.profiles={goal};
    check(prepare_daily_stock(skill_only,journal,state,adopt).at("request").at("actions").empty(),
        "An empty physical target cannot turn an unrelated stray into a skill donor");
    skill_only.policy.profiles[0].allowed[0]={"head:2"};
    skill_only.policy.profiles[0].skills.insert("Rare");
    const auto partial=prepare_daily_stock(skill_only,journal,state,adopt).at("request").at("actions");
    check(partial.size()==1 && partial.front().at("subject_id")=="e",
        "One required skill makes a donor even before the rest of the profile is assembled");
    auto upgraded=state;
    upgraded["cats"][4]["active_skill_slots"]={"Rare2"};
    check(prepare_daily_stock(skill_only,journal,upgraded,adopt).at("request").at("actions")==partial,
        "B2 adoption uses inherited identity");
    const auto adopted=state;
    const auto accept=[&](const json&) {
        state["cats"][4]["stray"]=false;
        state["cats"][4]["room_id"]="R";
        state["cats"][4]["location_kind"]="room";
    };
    result=run_management_request(run.at("request"),adopted,read,accept);
    result["persistence"]={{"status","native_guarded_request_returned"}};
    finish_daily_stock(run,result,adopted);
    check(run["status"]=="failed","A save receipt alone cannot verify accepted stray residency");
    finish_daily_stock(run,result,state);
    check(run["status"]=="verified","A successful adoption requires the current resident at the requested room");
    journal["runs"].push_back(run);
    auto moved=state;moved["cats"][4]["room_id"]="later-room";
    check(daily_stock_ready(journal,moved) && !daily_stock_ready(journal,adopted),
        "Later manual room moves retain adoption evidence but a reverted adoption blocks dependent work");

    state=original;
    auto same_sex_stray=state["cats"][1];
    same_sex_stray.update({{"id","f"},{"stray",true},{"room_id",nullptr},{"location_kind","outside_or_unassigned"}});
    same_sex_stray["native_pair_kinship"]["a"]=.01;
    same_sex_stray["compatibility"]["a"]=.5;
    state["cats"][0]["compatibility"]["f"]=.5;
    state["cats"].push_back(same_sex_stray);
    state["rooms"][0]["native_birth_rules"]["allow_gay_kittens"]=true;
    state["rooms"][0]["native_birth_rules"]["prevent_kittens"]=false;
    config.planner["rooms"][0].update({{"role","outcross"},{"breeding",true}});
    config.policy.valuable_skills.clear();
    journal=open_daily_stock("test03.sav",exe,adopt,nullptr);
    const auto selected=[&] {return prepare_daily_stock(config,journal,state,adopt).at("request").at("actions");};
    check(selected().empty(),"The simplified policy leaves an unprotected same-sex donor outside");
    config.policy.simplify_breeding_types=false;
    check(selected().size()==1 && selected().front()["subject_id"]=="f",
        "The enabled policy accepts a low-kinship same-sex donor into an observed productive room");
    state["rooms"][0]["native_birth_rules"]["allow_gay_kittens"]=false;
    check(selected().empty(),"The same-sex donor requires the actual native room effect");
    state["cats"].back()["sex_code"]=2;
    state["cats"].back()["sex"]="neutral";
    check(selected().size()==1,"A compatible Neutral donor does not need the ordinary same-sex room effect");
    state["rooms"][0]["native_birth_rules"]["prevent_kittens"]=true;
    check(selected().empty(),"An observed room prevention flag blocks all breeding-based stray selection");
}
}
int wmain(int argc,wchar_t** argv)try{
    if(argc==3){
        const auto archive=json::parse(std::ifstream(argv[1]));
        auto req=json::parse(std::ifstream(argv[2]));
        auto read=[&]{return archive;};
        const auto result=preview_single_resident(req,archive,read);
        check(result.at("success")==true&&result.at("preview_only")==true&&result.at("game_writes")==false,
              "Studio single-cat request did not pass independent archive review");
        check(result.at("actions")==req.at("actions"),"reviewed subject changed");
        req["execute"]=true;
        check(preview_single_resident(req,archive,read).at("success")==false,"read-only replay allowed execution");
        req["execute"]=false;
        req["actions"][0]["native_id64"]="different";
        check(preview_single_resident(req,archive,read).at("success")==false,"mismatched ID accepted");
        std::cout<<"Reviewed archive day "<<archive.at("day")<<" subject "
                 <<result.at("actions")[0].at("subject_id")<<", no native calls\n";
        return 0;
    }
    check(argc==1,"expected snapshot and preview");
    run();std::cout<<checks<<" live disposition checks passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
