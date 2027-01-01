#include "autohouse/expedition.h"
#include "autohouse/expedition_pool.h"
#include "autohouse/beta_target.h"
#include "population_fixture.h"
#include <iostream>
#include <fstream>

using namespace autohouse;
using nlohmann::json;
static void check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
static json& resident(json& snapshot,const json& id) {
    for(auto& c:snapshot.at("cats"))if(c.at("id")==id)return c;
    throw std::runtime_error("Missing fixture resident");
}
static void exercise_pool(const json& original,const json& report) {
    const auto n=report.at("pool").size();
    check(n>=1,"test requires candidates");
    // Keep a single mutable replay. Only room and box fields change here.
    auto current=original;
    const auto move=[&](const json& id,const json& room) {
        auto& c=resident(current,id);
        c["room_id"]=room;c["in_adventure_box"]=room=="AdventureBox";
        c["location_kind"]=room.is_null()?"outside_or_unassigned":"room";
    };
    for(size_t k=0;k<=n;++k) {
        auto batch=begin_expedition_pool(current,report);
        std::string pending;
        for(size_t i=0;i<k;++i) {
            const auto step=next_expedition_step(current,batch,false,pending);
            check(step.at("member").at("id")==report.at("pool")[i].at("id"),"candidate order");
            if(!i) {
                bool failed=false;
                try{next_expedition_step(current,batch,false,pending);}catch(const std::runtime_error&){failed=true;}
                check(failed,"no advance without readback");
            }
            move(pending,nullptr);
        }
        if(k==n)check(next_expedition_step(current,batch,false,pending)["member"].is_null(),"all staged");
        // Cancel at each possible step. At the end manually select two cats
        // (one when there are just two) and restore the others in sequence.
        std::set<std::string> chosen;
        if(k==n) {
            chosen.insert(report.at("pool")[0].at("id").get<std::string>());
            if(n>2)chosen.insert(report.at("pool")[n-1].at("id").get<std::string>());
            for(const auto& id:chosen)move(id,"AdventureBox");
        }
        // Request cancellation without discarding the last staging readback.
        size_t returned=0;
        while(true) {
            const auto step=next_expedition_step(current,batch,true,pending);
            if(step.at("member").is_null())break;
            const auto& member=step.at("member");
            check(!chosen.contains(pending)&&++returned<=k,"boxed member or duplicate return");
            move(pending,member.at("origin"));
        }
        check(returned+chosen.size()==k,"exactly the unselected staged members returned");
        for(const auto& item:report.at("pool")) {
            const auto id=item.at("id").get<std::string>();
            if(chosen.contains(id))check(resident(current,id).at("in_adventure_box")==true,"selection was disturbed");
            else check(resident(current,id).at("room_id")==item.at("origin"),"wrong return room");
        }
        check(next_expedition_step(current,batch,true,pending)["member"].is_null(),"return is idempotent");
    }
}
int main(int argc,char** argv) try {
    if(argc==3) {
        const auto snapshot=json::parse(std::ifstream(argv[1]));
        const auto report=json::parse(std::ifstream(argv[2]));
        exercise_pool(snapshot,report);
        std::cout<<snapshot.at("day")<<": "<<report.at("pool").size()<<" simulated candidates\n";
        return 0;
    }
    {
        const auto list=json::array({"1","2","3","4"});
        for(int mask=0;mask<16;++mask){
            auto slots=list,members=json::array(),owners=json::object();
            for(int i=3;i>=0;--i){
                const bool present=(mask&(1<<i))!=0;
                owners[list[i].get<std::string>()]=present;
                if(present)members.push_back(list[i]);else slots[i]=nullptr;
            }
            const auto state=observe_box_membership(slots,members,owners,false);
            check(state.at("free")==4-members.size()&&!state.at("transfer_enabled").get<bool>(),"box occupancy only");
            owners["1"]=!owners.at("1").get<bool>();
            bool refused=false;
            try{observe_box_membership(slots,members,owners,true);}catch(const std::exception&){refused=true;}
            check(refused,"owner mismatch");
        }
        for(const auto& bad:{json::array({"1","1",nullptr,nullptr}),json::array({"1","2","3"}),list}){
            bool refused=false;
            try{observe_box_membership(bad,json::array({"1"}),{{"1",true}},true);}catch(const std::exception&){refused=true;}
            check(refused,"bad membership");
        }
    }
    RuleSet rules;rules.game_build_id="27561992";rules.executable_sha256=beta_executable_sha256(rules.game_build_id);
    auto s=test::population_fixture(rules);
    for(auto& c:s["cats"]) {
        c["native_id64"]="native-"+c.at("id").get<std::string>();
        c["native_resident_history"]=true;
        for(auto key:{"injured","user_protected","retired","in_adventure_box"})c[key]=false;
        c["location_kind"]="room";c["expedition_eligible"]=true;
        c["birth_defects"]=c["disorder_slots"]=json::array();
    }
    PlannerSettings rooms;
    for(auto id:{"A","B"}){PlanningRoom r;r.id=id;r.role="breeding";rooms.rooms.push_back(r);}
    Policy p;p.asset_library_initialized=true;
    json cfg={{"size",2},{"reserve",1},{"max_pair_loss",1},{"reject_disorders",true},{"planned_parents",{"A0"}}};
    auto preview=[&]{return expedition_preview(s,p,rooms,rules,cfg);};
    auto result=preview();
    {
        auto strip=cfg;
        strip["strip_free_slots"]=4;
        const auto short_pool=expedition_preview(s,p,rooms,rules,strip);
        check(short_pool.at("pool").size()==3&&short_pool.at("pool")[0].at("breeding_risk")=="all7_pair",
              "show breeding reserves only after excluding parents");
        auto many=s;
        resident(many,"B1")["breeding_eligible"]=false;
        strip["strip_free_slots"]=1;
        const auto enough=expedition_preview(many,p,rooms,rules,strip);
        check(!enough.at("pool").empty()&&enough.at("pool").size()<3,"one free slot has a safe choice");
        for(const auto& row:enough.at("pool"))check(!row.contains("breeding_risk"),"avoid reserves");
        p.protect_all7_routes=true;
        check(expedition_preview(s,p,rooms,rules,strip).at("pool").empty(),"hard reserves stay protected");
        p.protect_all7_routes=false;
        auto rare=s;
        for(auto& cat:rare["cats"])if(cat.at("id")!="A0")cat["active_skill_slots"]=json::array();
        resident(rare,"B1")["breeding_eligible"]=false;
        Profile goal;goal.id="sole";goal.skills={"Flash"};
        auto policy=p;policy.profiles.push_back(goal);
        strip["strip_free_slots"]=4;
        const auto mates=expedition_preview(rare,policy,rooms,rules,strip);
        const auto& rows=mates.at("pool");
        check(std::any_of(rows.begin(),rows.end(),[](const auto& row){
            return row.at("id")=="A1"&&row.at("breeding_risk")=="donor_pair";
        }),"warn about the only mate of a target skill donor");
    }
    check(result.at("pool").size()==3&&!result.contains("team"),"no fixed team size");
    {
        Profile rare;rare.id="rare";rare.skills={"unavailable"};rare.minimum_breeders=3;
        p.profiles.push_back(rare);
        check(preview()["profiles"][0]["ordinary_pair_deficit"]==2,"odd breeder target needs two pairs");
        p.profiles.front().minimum_breeders=0;
        check(preview()["profiles"][0]["ordinary_pair_deficit"]==0,"no pair quota imposed for zero target");
        p.profiles.front().skills={"Flash"};
        p.profiles.front().minimum_breeders=4;
        const auto compatible=preview().at("profiles").at(0);
        check(compatible.at("selection_sources").at("active:Flash").size()==4,"also expose donors above quota");
        check(compatible.at("ordinary_pair_deficit")==0&&compatible.at("maximum_disjoint_ordinary_pairs")==2,
            "two independent ordinary pairs meet quota");
        auto upgraded=s;
        auto& owner=resident(upgraded,"B0");
        owner["active_skill_slots"]={"Flash2"};
        owner["passive_slots"]=json::array({{{"id","SkillShare"},{"tier",2}}});
        const auto normalized=expedition_preview(upgraded,p,rooms,rules,cfg);
        check(normalized["inheritance_inputs"]["B0"]["active"]==json::array({"Flash"})&&
            normalized["inheritance_inputs"]["B0"]["passive"].empty(),"upgrade and excluded passive");
        owner["in_adventure_box"]=true;owner["room_id"]="AdventureBox";
        const auto boxed=expedition_preview(upgraded,p,rooms,rules,cfg);
        check(boxed.at("profiles")[0]["selection_sources"]["active:Flash"].size()==3,"boxed donor excluded once");
        auto limited=s;
        for(auto& c:limited["cats"])if(c.at("id")=="B1") {
            c["compatibility"]["A0"]=0.;
            c["compatibility"]["B0"]=0.;
        }
        const auto shared=expedition_preview(limited,p,rooms,rules,cfg).at("profiles").at(0);
        check(shared.at("breeder_deficit")==0&&shared.at("ordinary_pairs").size()==2&&
              shared.at("ordinary_pair_deficit")==1,"shared parent leaves one pair missing even with sufficient stock");
        check(shared["donor_inventory"]["sex_balance_shortfall"]==0&&shared["donor_inventory"]["matching_shortfall"]==1,
            "shared parent deficit comes from matching");
        for(auto& c:limited["cats"])if(c.at("sex")=="female")c["active_skill_slots"]=json::array();
        auto stock=[&]{return expedition_preview(limited,p,rooms,rules,cfg).at("profiles").at(0).at("donor_inventory");};
        const auto male_only=stock();
        check(male_only.at("ordinary_males")==json::array({"A0","B0"})&&male_only.at("ordinary_females").empty()&&
              male_only.at("sex_balance_shortfall")==2&&male_only.at("matching_shortfall")==0,"one-sided stock");
        p.profiles.front().passives={"SkillB"};
        limited["cats"][1]["passive_slots"]=json::array({"SkillB"});
        const auto split=stock();
        check(split.at("ordinary_males").empty()&&split.at("ordinary_females").empty()&&
              split["sources"]["active:Flash"]==json::array({"A0","B0"})&&
              split["sources"]["passive:SkillB"]==json::array({"A1"}),"separate skill sources are not full carriers");
        limited["cats"][1]["in_adventure_box"]=true;
        limited["cats"][2]["breeding_eligible"]=false;
        check(stock()["sources"]["passive:SkillB"].empty()&&stock()["sources"]["active:Flash"]==json::array({"A0"}),
              "boxed and ineligible donors excluded from breeding inventory");
        p.profiles.front().passives.clear();
        p.profiles.front().minimum_breeders=0;
        p.profiles.front().minimum_young=10;
        check(preview()["profiles"][0]["donor_inventory"]["matching_shortfall"]==0,"young-only shortage has no pair gap");
        p.profiles.clear();
    }
    cfg["planned_parents"]=json::array();
    cfg["size"]=1;
    check(preview()["pool"].size()==4,"ignore legacy party limit");
    s["cats"][0]["base_stats"][0]=6;
    check(preview()["pool"].size()==3,"full stats filter");
    cfg["require_all7"]=false;
    check(preview()["pool"].size()==4,"allow imperfect cats");
    cfg["planned_parents"]={"A0"};
    s["state_version"]=12;s["source"]["session_id"]="current";
    json assignment=json::array();
    for(const auto& c:s["cats"])assignment.push_back({{"cat_id",c.at("id")},{"room_id",c.at("room_id")}});
    json layout={{"feasible",true},{"assignment",assignment},{"matched_pairs",json::array({
        {{"parent_a","A0"},{"parent_b","A1"},{"room_id","A"}}})}};
    json daily={{"source_session_id","current"},{"day",10},{"save_id","synthetic"},{"state_version","12"},
        {"game_build_id",rules.game_build_id},{"executable_sha256",rules.executable_sha256},
        {"report_kind","offline_m3_room_plan"},{"game_writes",false},{"status","offline_feasible"},
        {"final_assignment",assignment},{"final_selection",{{"selected_layout","original"}}},
        {"original",layout},{"action_preview",{{"selected_layout","original"},{"actions",json::array()}}}};
    auto bound=[&]{return expedition_preview(s,p,rooms,rules,cfg,&daily);};
    auto paired=bound();
    check(paired.at("excluded").size()==2&&paired.at("excluded").at("A1")==json::array({"planned_parent"}),
        "reserved parent explanation");
    {
        auto other=s;
        other["cats"][2]["native_id64"]="changed";
        bool refused=false;try{begin_expedition_pool(other,paired);}catch(const std::exception&){refused=true;}
        check(refused,"preview cannot be rebound to another native identity");
        other=s;
        other["cats"][2]["native_resident_history"]=false;
        other["cats"][3]["injured"]=true;
        const auto reasons=expedition_preview(other,p,rooms,rules,cfg,&daily);
        check(reasons.at("pool").empty()&&reasons.at("excluded").size()==4&&
            reasons["excluded"]["B0"][0]=="unknown_resident"&&reasons["excluded"]["B1"][0]=="injured",
            "every excluded cat receives a reason, including early filters");
    }
    {
        auto live=s;
        auto& c=resident(live,"B0");
        c["room_id"]="AdventureBox";c["in_adventure_box"]=true;
        live["auxiliary_locations"]=json::array({{{"id","AdventureBox"},{"cat_count",1}}});
        live["expedition_box"]=observe_box_membership(json::array({nullptr,"B0",nullptr,nullptr}),
            json::array({"B0"}),{{"B0",true}},true);
        auto forecast=expedition_planning_input(live);
        check(forecast["cats"].size()==3&&live["cats"].size()==4&&
            forecast["expedition_forecast_excluded"]==json::array({"B0"}),"forecast excludes only verified occupants");
        for(int i=0;i<3;++i){
            auto bad=live;
            if(i==0)bad["expedition_box"]["slots"][1]="B1";
            if(i==1)bad["auxiliary_locations"][0]["cat_count"]=0;
            if(i==2)resident(bad,"B0")["native_resident_history"]=false;
            bool denied=false;try{expedition_planning_input(bad);}catch(const std::exception&){denied=true;}
            check(denied,"reject conflicting box forecast");
        }
    }
    exercise_pool(s,paired);
    check(paired["pool"].size()==2&&paired["pool"][0]["id"]=="B0"&&paired["pool"][1]["id"]=="B1","exclude both parents");
    check(paired["pool"][0]["origin"]=="B"&&paired["planned_parents"].size()==2,"record origins and reservations");
    {
        json status={{"phase","preview"},{"preview_only",false},{"journal",nullptr},{"preview_id",1},{"preview",paired}};
        for(auto key:{"save_id","session_id","day","state_version"})status[key]=paired.at(key);
        json req=status;
        req["op"]="stage";req["request_id"]="one";req["expires"]=200u;
        req["selected"]=json::array({paired.at("pool")[1]});
        const auto sub=review_pool_request(status,req,100);
        check(sub.at("pool").size()==1&&sub["pool"][0]["id"]=="B1","selected subset only");
        exercise_pool(s,sub);
        for(int i=0;i<7;++i){
            auto bad=req;
            if(i==0)bad["selected"].clear();
            if(i==1)bad["selected"].push_back(req["selected"][0]);
            if(i==2)bad["selected"][0]["id"]="A0";
            if(i==3)bad["selected"][0]["native_id64"]="other";
            if(i==4)bad["expires"]=99u;
            if(i==5)bad["preview_id"]=2;
            if(i==6)bad["session_id"]="stale";
            bool denied=false;
            try{review_pool_request(status,bad,100);}catch(const std::exception&){denied=true;}
            check(denied,"invalid window request rejected");
        }
        status["journal"]=begin_expedition_pool(s,sub);status["phase"]="choosing";
        req["op"]="return";
        check(review_pool_request(status,req,100).is_null(),"return uses active journal only");
    }
    {
        auto actual=s;
        actual["collection"]={{"ready",true}};
        actual["runtime_task_tracking"]={{"ready",true},{"in_scope",true},{"protected_ids",json::array()}};
        actual["house_scene_ready"]=true;
        auto update=[&](bool first,bool second){
            actual["expedition_box"]=observe_box_membership(
                json::array({nullptr,first?json("B0"):json(nullptr),second?json("B1"):json(nullptr),nullptr}),
                second?json::array({"B0","B1"}):first?json::array({"B0"}):json::array(),
                {{"B0",first},{"B1",second}},true);
            actual["expedition_box"]["transfer_enabled"]=true;
            for(int i=0;i<2;++i){
                bool boxed=i?second:first;
                auto& c=actual["cats"][2+i];
                c["in_adventure_box"]=boxed;
                c["room_id"]=boxed?"AdventureBox":"B";
                c["location_kind"]=boxed?"box":"room";
            }
        };
        update(false,false);
        auto batch=begin_expedition_pool(actual,paired);
        bind_box_batch(batch,actual);
        std::string pending;
        auto advance=[&](bool back=false){return next_box_step(actual,batch,back,pending).at("member");};
        check(advance()["id"]=="B0","first entry");
        auto refuse=[&]{
            bool stopped=false;
            try{advance();}catch(const std::exception&){stopped=true;}
            check(stopped&&!pending.empty(),"unconfirmed move cannot be replayed");
        };
        refuse();
        update(true,true);refuse();
        update(true,false);
        actual["cats"][0]["room_id"]="B";refuse();actual["cats"][0]["room_id"]="A";
        check(advance()["id"]=="B1"&&batch["entered"].size()==1,"confirmed before next entry");
        update(true,true);
        check(advance().is_null()&&batch["remaining"].empty(),"all entries read back");
        auto individual=batch;
        individual["target"]="B1";
        std::string single;
        check(next_box_step(actual,individual,true,single)["member"]["id"]=="B1","recall selected cat only");
        update(true,false);
        check(next_box_step(actual,individual,true,single)["member"].is_null()&&single.empty()&&
              individual.at("box_slots")[1]=="B0","no second recall");
        update(true,true);
        check(advance(true)["id"]=="B0","recall owned cat");
        actual["cats"][2]["room_id"]="B";actual["cats"][2]["in_adventure_box"]=false;
        actual["cats"][2]["location_kind"]="room";
        actual["expedition_box"]=observe_box_membership(json::array({nullptr,nullptr,"B1",nullptr}),
            json::array({"B1"}),{{"B1",true}},true);
        actual["expedition_box"]["transfer_enabled"]=true;
        check(advance(true)["id"]=="B1","second recall");
        update(false,false);
        check(advance(true).is_null()&&batch["recalled"].size()==2,"confirmed recall");
        auto state=json{{"phase","preview"},{"preview_only",false},{"journal",nullptr},{"preview_id",1},{"preview",paired},
            {"box_preview",{{"free",1},{"existing",{{"B0","native-B0"}}}}}};
        for(auto key:{"save_id","session_id","day","state_version"})state[key]=paired.at(key);
        auto req=state;
        req["op"]="box";req["request_id"]="batch";req["expires"]=200u;req["selected"]=paired.at("pool");
        bool refused=false;
        try{review_pool_request(state,req,100);}catch(const std::exception&){refused=true;}
        check(refused,"box opt in required");
        state["box_enabled"]=true;
        check(review_pool_request(state,req,100)["pool"].size()==1,"skip existing occupant");
        state["box_preview"]["free"]=0;
        refused=false;
        try{review_pool_request(state,req,100);}catch(const std::exception&){refused=true;}
        check(refused,"reject full box");
        state["box_preview"]["slots"]=json::array({nullptr,"B0",nullptr,nullptr});
        req["slots"]=state["box_preview"]["slots"];
        req["cat_id"]="B1";req["native_id64"]="native-B1";req["op"]="pick";
        check(review_pool_request(state,req,100)["pool"].at(0)["id"]=="B1","individual selection");
        {
            auto risk=state;
            risk["right_strip"]=true;
            risk["preview"]["pool"][1]["breeding_risk"]="donor_pair";
            auto choice=req;
            for(const auto* label:{"","all7_pair"}){
                choice["confirmed_risk"]=label;
                bool denied=false;
                try{review_pool_request(risk,choice,100);}catch(const std::exception&){denied=true;}
                check(denied,"missing or mismatched warning confirmation");
            }
            choice["confirmed_risk"]="donor_pair";
            check(review_pool_request(risk,choice,100).at("confirmed_risk_id")=="B1","explicit confirmation");
            choice["op"]="inspect";choice.erase("confirmed_risk");
            check(!review_pool_request(risk,choice,100).contains("confirmed_risk_id"),"inspect never confirms");
        }
        req["op"]="unpick";req["cat_id"]="B0";req["native_id64"]="native-B0";
        refused=false;
        try{review_pool_request(state,req,100);}catch(const std::exception&){refused=true;}
        check(refused,"cannot recall pre-existing cat");
        req["cat_id"]="B1";req["native_id64"]="native-B1";
        req["op"]="inspect";
        check(review_pool_request(state,req,100)["pool"][0]["id"]=="B1","open a reviewed individual card");
        req["op"]="verify_card";
        check(review_pool_request(state,req,100)["pool"][0]["id"]=="B1","bind thumbnail to reviewed identity");
        req["native_id64"]="other";
        refused=false;
        try{review_pool_request(state,req,100);}catch(const std::exception&){refused=true;}
        check(refused,"reject wrong thumbnail identity");
        req["op"]="inspect";
        refused=false;
        try{review_pool_request(state,req,100);}catch(const std::exception&){refused=true;}
        check(refused,"reject wrong card identity");
        req["native_id64"]="native-B1";
        state["phase"]="choosing";
        state["journal"]={{"individual",true},{"box_slots",json::array({"B0","B1","A2","A3"})},
            {"members",json::array({{{"id","B1"},{"native_id64","native-B1"},{"claimed",true}}})}};
        state["pending"]=nullptr;
        state["request_id"]="individual-1";
        req["previous_request"]=state["request_id"];
        req["slots"]=state["journal"]["box_slots"];
        check(review_pool_request(state,req,100)["pool"][0]["id"]=="B1","inspect owned cat even when full");
    }
    auto journal=begin_expedition_pool(s,paired);
    {
        auto batch=journal,actual=s;
        std::string awaiting;
        next_expedition_step(actual,batch,false,awaiting);
        check(awaiting=="B0","expected a pending staging transfer");
        const auto staged=batch;
        bool refused=false;
        try{next_expedition_step(actual,batch,true,awaiting);}catch(const std::runtime_error&){refused=true;}
        check(refused&&batch==staged&&awaiting=="B0","cancel cannot accept a stale pre-transfer room");
        auto& c=resident(actual,"B0");
        c["room_id"]=nullptr;c["location_kind"]="outside_or_unassigned";
        const auto request=next_expedition_step(actual,batch,true,awaiting);
        check(request["member"]["id"]=="B0"&&batch["phase"]=="returning","read staging before reversal");
        const auto returning=batch;
        refused=false;
        try{next_expedition_step(actual,batch,true,awaiting);}catch(const std::runtime_error&){refused=true;}
        check(refused&&batch==returning&&awaiting=="B0","repeated finish cannot skip a pending readback");
        c["room_id"]="B";c["location_kind"]="room";
        check(next_expedition_step(actual,batch,true,awaiting)["member"].is_null()&&awaiting.empty(),
              "verified return completes once");
        batch=staged;awaiting="B0";
        c["room_id"]="AdventureBox";c["in_adventure_box"]=true;
        check(next_expedition_step(actual,batch,true,awaiting)["member"].is_null()&&awaiting.empty(),
              "manual boxing during cancellation must not move the selection");
    }
    const auto& before=journal.at("members")[0].at("before_staging");
    check(before.at("injured")==false&&before.at("retired")==false&&before.at("breeding_eligible")==true&&
          before.at("expedition_eligible")==true,"use the pre-staging House rather than boxed eligibility");
    json geometry={{"box",{38.,42.,0.,5.}},{"rooms",{{"B",{18.,34.,1.,8.}}}},
        {"centers",{{"B0",{20.,4.}},{"B1",{21.,3.}}}}};
    locate_expedition_pool(journal,geometry);
    {
        auto large=journal;
        auto narrow=geometry;
        narrow["box"]={37.49748,42.28585,.71386,2.23613};
        narrow["rooms"]["B"]={17.,35.,0.,9.};
        for(int i=2;i<24;++i) {
            auto extra=journal["members"][0];
            const auto id="C"+std::to_string(i);
            extra["id"]=id;
            narrow["centers"][id]={20.,4.};
            large["members"].push_back(extra);
        }
        locate_expedition_pool(large,narrow);
        std::set<std::pair<double,double>> points;
        for(const auto& m:large.at("members")) {
            const auto pt=m.at("stage").get<std::pair<double,double>>();
            check(pt.first>35.&&pt.first<37.&&pt.second>=1.&&pt.second<=6.&&
                  points.insert(pt).second,"distinct targets in observed narrow gap");
        }
    }
    for(const auto& member:journal.at("members"))check(member.at("stage")[0]>34.&&member.at("stage")[0]<38.,"outside box");
    geometry["box"][0]=35.;
    bool blocked_gap=false;try{locate_expedition_pool(journal,geometry);}catch(const std::exception&){blocked_gap=true;}
    check(blocked_gap,"insufficient clearance");
    auto live=s;
    auto inspect=[&]{return inspect_expedition_pool(live,journal);};
    check(inspect()["home"].size()==2,"pool at home before staging");
    for(auto& c:live["cats"]){
        c["location_kind"]="outside_or_unassigned";
        c["room_id"]=nullptr;
    }
    check(inspect()["outside"].empty()&&inspect()["untouched"].size()==2,"unknown outside changes ignored");
    journal["members"][0]["claimed"]=true;
    check(inspect()["outside"]==json({"B0"}),"recover only claimed member after interruption");
    journal["members"][1]["claimed"]=true;
    check(inspect()["outside"].size()==2,"cancellation restores both");
    {
        auto interrupted=journal;
        std::string pending;
        next_expedition_step(live,interrupted,true,pending);
        check(pending=="B0","first return");
        pending.clear();
        next_expedition_step(live,interrupted,true,pending);
        check(pending=="B1","do not repeat an uncertain return");
        pending.clear();
        bool refused=false;
        try{next_expedition_step(live,interrupted,true,pending);}catch(const std::runtime_error&){refused=true;}
        check(refused,"unverified return must not be marked complete");
    }
    auto& selected=live["cats"][2];
    selected["room_id"]="AdventureBox";selected["in_adventure_box"]=true;selected["location_kind"]="room";
    check(inspect()["outside"]==json({"B1"})&&inspect()["selected"]==json({"B0"}),"leave boxed cat alone");
    auto& spare=live["cats"][3];
    spare["stray"]=true;
    check(inspect()["blocked"]==json({"B1"}),"never adopt stray");
    spare["stray"]=false;spare["room_id"]="A";spare["location_kind"]="room";
    check(inspect()["blocked"]==json({"B1"}),"respect new room");
    spare["room_id"]="B";
    check(inspect()["home"]==json({"B1"})&&inspect()["outside"].empty(),"restore verified, no replay");
    spare["native_id64"]="replacement";
    check(inspect()["blocked"]==json({"B1"}),"id reuse");
    live["source"]["session_id"]="another";
    bool stale=false;try{inspect();}catch(const std::exception&){stale=true;}
    check(stale,"stale pool cannot operate");
    for(auto field:{"day","save_id","state_version","source_session_id","executable_sha256","game_build_id","status"}) {
        const auto previous=daily.at(field);daily[field]="stale";
        bool blocked=false;try{bound();}catch(const std::exception&){blocked=true;}
        check(blocked,"stale daily report rejected");daily[field]=previous;
    }
    daily["original"]["matched_pairs"][0]["room_id"]="B";
    bool mismatched=false;try{bound();}catch(const std::exception&){mismatched=true;}
    check(mismatched,"wrong parent room rejected");
    rooms.rooms[1].role="manual";
    s["cats"][1].erase("injured");
    check(preview()["pool"].empty(),"manual and unknown");
    s["cats"][1]["injured"]=false;
    s["cats"][1]["retired"]=true;
    check(preview()["pool"].empty(),"retired");
    s["cats"][1]["retired"]=false;
    s["runtime_task_tracking"]={{"in_scope",true},{"ready",true},{"protected_ids",{"A1"}}};
    check(preview()["pool"].empty(),"tasks");
    const auto excluded=preview().at("excluded");
    check(excluded["A1"]==json::array({"task"})&&excluded["B0"]==json::array({"manual_room"}),
          "task and manual room remain distinct");
    s["runtime_task_tracking"]["ready"]=false;
    bool rejected=false;try{preview();}catch(const std::exception&){rejected=true;}
    check(rejected,"missing task evidence");
    return 0;
} catch(const std::exception& e){std::cerr<<e.what();return 1;}
