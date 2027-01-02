#include "population_fixture.h"
#include "autohouse/population.h"
#include "autohouse/food.h"
#include "autohouse/beta_target.h"
#include "autohouse/monte_carlo.h"
#include "../src/planner/night_model.h"
#include <iostream>

using namespace autohouse;
using nlohmann::json;
namespace {
void check(bool ok,const char* what) {if(!ok)throw std::runtime_error(what);}

}
int main() try {
    RuleSet r;r.game_build_id="27388741";r.executable_sha256=beta_executable_sha256(r.game_build_id);
    auto s=test::population_fixture(r);
    Policy p;p.asset_library_initialized=true;Profile g;g.id="skill";g.skills={"Flash"};p.profiles.push_back(g);
    check(kitten_limit_27561992("House1",5,18)==15&&kitten_limit_27561992("House2",30,10)==5&&
        kitten_limit_27561992("House3",40,10)==10&&kitten_limit_27561992("House3",140,30)==5,"dynamic house limits");
    {
        RuleSet latest;latest.game_build_id="27561992";latest.executable_sha256=beta_executable_sha256(latest.game_build_id);
        std::vector<PlanningRoom> rooms(2);
        rooms[0].id="A";rooms[1].id="B";
        rooms[0].exemption="limited";rooms[1].exemption="exempt";
        rooms[0].evidence=rooms[1].evidence="fixture";
        std::vector<BirthCandidate> kittens(4);
        for(int i=0;i<4;++i) {
            kittens[i].id=std::to_string(i);kittens[i].room_id=i==1?"B":"A";kittens[i].base_stats.fill(7-i);
        }
        for(const auto& [type,threshold]:std::map<std::string,unsigned>{{"House1",20},{"House2",30},{"House3",50}}){
            std::vector<BirthCandidate> sample(16);
            std::vector<std::string> order;
            for(unsigned i=0;i<sample.size();++i){
                sample[i].id=std::to_string(i);order.push_back(sample[i].id);sample[i].room_id=i%2?"A":"B";
            }
            for(auto n:{threshold-16,threshold-15,threshold-1,threshold,threshold+1,threshold+100}){
                const auto quota=kitten_limit_27561992(type,n,16);
                for(int mode:{0,1,2}){
                    auto scope=rooms;
                    if(!mode)scope[1].exemption="limited";
                    if(mode==2)scope[0].exemption="exempt";
                    auto kept=select_births_27561992(sample,scope,latest,order,type,n);
                    check(kept.retained_ids.size()==(mode==0?quota:mode==2?16:quota+(16-quota)/2),
                        "shared quota before exemption; no double counting");
                }
            }
        }
        const auto picked=select_births_27561992(kittens,rooms,latest,{"3","2","1","0"},"House1",60);
        check(picked.retained_ids==std::vector<std::string>{"3","2","1"},"random quota plus exemption, no stats ranking");
    }
    PlannerSettings settings;settings.adaptive_rooms=true;
    for(const auto* id:{"A","B"}) {
        PlanningRoom room;room.id=id;room.safe=room.breeding=true;room.role="breeding";room.capacity=4;room.pair_capacity=2;
        settings.rooms.push_back(room);
    }
    json opts={{"trials",2},{"maturity_days",2},{"senior_age",30},{"senior_daily_mortality",0.},
        {"daily_food",500},{"daily_moves",0},{"cooldown_days",1},{"move_cost",0.},{"seed",4},{"max_route_kinship",.5}};
    const auto simulate=[&]{return simulate_population(s,p,settings,r,opts);};
    {
        auto latest=r;latest.game_build_id="27561992";latest.executable_sha256=beta_executable_sha256(latest.game_build_id);
        auto house=test::population_fixture(latest);
        house["house_type"]="House1";house["food"]=2;
        auto& c=house["cats"][0];
        auto& m=c["physical_parts"][3];
        m["native_definition_type"]=3;
        m["native_index_enabled"]=true;m["lookup_part_id"]=m["part_id"]=4294967294ULL;
        check(food_exemption(c,latest.game_build_id)=="mouth:-2","unsigned no mouth");
        check(food_exemption(c,r.game_build_id).empty(),"build scope");
        m["part_id"]=m["lookup_part_id"]=328;
        check(food_exemption(c,latest.game_build_id).empty(),"description key is not a mouth id");
        m["part_id"]=m["lookup_part_id"]=329;
        check(food_exemption(c,latest.game_build_id)=="mouth:329","bandage");
        m["native_index_enabled"]=false;
        check(food_exemption(c,latest.game_build_id).empty(),"disabled mouth");
        m["native_index_enabled"]=true;
        c["disorder_slots"]={"Vegan"};
        house["cats"][1]["disorder_slots"]={{{"id","Vegan"},{"tier",1}}};
        auto o=opts;o["daily_food"]=0;
        const auto report=simulate_population(house,p,settings,latest,o);
        const auto& path=report.at("branches").at("fixed").at("first_path");
        check(path.size()==1&&path[0]["food"]==0&&path[0]["food_demand"]==2&&
              path[0]["food_exemptions"].size()==2,"feed before births and count each exemption once");
    }
    {
        auto house=s;
        for(auto& cat:house["cats"])cat["room_id"]="A";
        house["rooms"][0]["resident_count"]=4;
        house["rooms"][1]["resident_count"]=0;
        auto policy=p;
        auto& goals=policy.profiles;
        goals.resize(2);
        goals[0].id="head";goals[0].skills.clear();goals[0].allowed[0]={"head:1"};
        goals[1].id="body";goals[1].allowed[1]={"body:1"};
        auto o=opts;
        o["daily_moves"]=2;
        o["mutation_report"]=true;
        o["watch_pairs"]={{"one",{"A1","A0"}},{"two",{"B0","B1"}},{"blocked",{"A0","B0"}}};
        const auto run=[&]{return simulate_population(house,policy,settings,r,o).at("branches");};
        const auto standard=run();
        o["separate_mutations"]=true;
        const auto split=run();
        check(split.at("fixed")==standard.at("fixed"),"separation must not change the fixed control");
        const auto& fixed=split.at("fixed").at("mutation_trials")[0];
        check(fixed.at("together/blocked")==14&&!fixed.contains("productive/blocked"),"same room alone cannot produce births");
        const auto& daily=split.at("daily");
        const auto& first=daily.at("first_path")[0];
        check(first.at("routes").size()==2&&first.at("routes")[0].at("nursery")==true&&
              first.at("routes")[0].at("room")!=first.at("routes")[1].at("room"),"two independent mutation rooms");
        unsigned moved=0;
        for(const auto& night:daily.at("first_path")){
            const unsigned moves=night.at("daily_moves");
            check(moves<=2,"combined daily budget");
            moved+=moves;
        }
        check(moved==daily.at("mutation_trials")[0].at("moves"),"daily movement audit");
        for(const auto& t:daily.at("mutation_trials")){
            check(t.at("multi_room_nights")>=1&&t.at("planned_birth_events/head")>=1&&
                  t.at("planned_birth_events/body")>=1,"reselected routes record actual events");
            check(t.at("separate_nights")>=1&&t.at("nursery_moves")>=2&&t.at("moves").get<unsigned>()<=28,
                  "bounded separation budget");
            check(t.at("first/birth_event/one")==1&&t.at("first/birth_event/two")==1,
                  "unordered pair labels and distinct birth events");
        }
        o["workers"]=2;
        check(run()==split,"trial order independent of worker count");
        o["daily_moves"]=1;
        check(!run().at("daily").at("mutation_trials")[0].contains("nursery_moves"),"no half-pair move");
        o["daily_moves"]=2;
        settings.rooms[1].capacity=1;
        check(!run().at("daily").at("mutation_trials")[0].contains("nursery_moves"),"no room for both parents");
        settings.rooms[1].capacity=4;
        settings.rooms[1].role="manual";
        check(!run().at("daily").at("mutation_trials")[0].contains("nursery_moves"),"manual destination excluded");
        settings.rooms[1].role="breeding";
        policy.protected_ids={"A0","B0"};
        check(!run().at("daily").at("mutation_trials")[0].contains("nursery_moves"),"locked parents stay put");
        o["watch_pairs"]["one"]={"missing","A1"};
        bool rejected=false;
        try{run();}catch(const std::runtime_error&){rejected=true;}
        check(rejected,"unknown watched identity");
    }
    const auto a=simulate();
    {
        auto modest=s;
        for(auto& cat:modest["cats"])cat["base_stats"]={1,1,1,1,1,1,1};
        const auto report=simulate_population(modest,p,settings,r,opts);
        const auto& hits=report.at("branches").at("daily").at("7").at("milestones");
        check(report.at("tracked_profiles")==json::array({"skill"})&&hits.at("first/target/skill").at("reached")==2,
              "first retained profile match is independent of all-seven stats");
        check(!hits.contains("first/profile/skill")&&!hits.contains("first/all7"),"no invented perfect hit");
        modest["food"]=4;
        auto limited=opts;limited["daily_food"]=0;
        const auto stopped=simulate_population(modest,p,settings,r,limited).at("branches").at("daily").at("14");
        check(stopped.at("completed")==0&&stopped.at("milestones").at("first/target/skill").at("p90")==1,
              "retained hits before food shortage survive an early stop");
    }
    {
        auto sample=s;
        auto profile=p;
        auto& goal=profile.profiles.front();
        goal.skills.clear();goal.allowed[5]={"arms:9"};
        auto experiment=opts;
        experiment["trials"]=1;
        const auto first=[&]{
            return simulate_population(sample,profile,settings,r,experiment).at("branches").at("daily").at("first_path").at(0);
        };
        check(first().at("routes").empty(),"no invented donor without a matching side");
        const auto set_arm=[&](size_t cat,const char* slot,unsigned part_id){
            for(auto& part:sample["cats"][cat]["physical_parts"])if(part["slot"]==slot)part["part_id"]=part_id;
        };
        set_arm(0,"arm_left",9);
        const auto single=first();
        check(single["routes"].size()==1&&single["routes"][0]["partial_donor_slots"]["A0"]["arms"]==.5,
              "a single matching side remains a potential donor");
        set_arm(1,"arm_right",9);
        experiment["strategy"]="staged";
        const auto partial=first();
        check(partial["stage"]=="merge"&&partial["routes"][0]["partial_donor_slots"].size()==2,
              "two half donors are not stable stock");
        for(size_t i:{2u,3u}){
            set_arm(i,"arm_left",3);set_arm(i,"arm_right",3);
        }
        goal.allowed[5].insert("arms:1");
        const auto either=first();
        check(either["stage"]=="production"&&!either["routes"][0].contains("partial_donor_slots"),
              "two allowed alternatives within a cat fill one slot");
        goal.allowed[5].erase("arms:1");
        experiment["strategy"]="daily";
        set_arm(2,"arm_left",9);set_arm(2,"arm_right",9);
        const auto ranked=first();
        check(ranked["routes"][0]["room"]=="B","a full donor outranks two half matches at equal room scores");
    }
    {
        auto boxed=s;
        auto extra=s["cats"][0];
        extra.update(json{{"id","traveller"},{"room_id","AdventureBox"},{"in_adventure_box",true},
                          {"location_kind","room"},{"native_resident_history",true}});
        boxed["cats"].push_back(extra);
        boxed["auxiliary_locations"]=json::array({{{"id","AdventureBox"},{"cat_count",1}}});
        auto report=simulate_population(boxed,p,settings,r,opts);
        check(report.at("assumed_away_ids")==json::array({"traveller"})&&report.at("branches")==a.at("branches"),
              "boxed resident must not change feeding, inheritance or simulated occupancy");
        const auto failed=[&](const json& snapshot,const json* moves=nullptr){
            try{simulate_population(snapshot,p,settings,r,opts,moves);}catch(const std::runtime_error&){return true;}
            return false;
        };
        const auto moves=json::array();
        check(failed(boxed,&moves),"move validation cannot assume a departure");
        auto bad=boxed;bad["auxiliary_locations"][0]["cat_count"]=0;
        check(failed(bad),"stale box count");
        bad=boxed;bad["cats"].back()["in_adventure_box"]=false;
        check(failed(bad),"contradictory box observation");
        bad=boxed;bad["cats"].back()["native_resident_history"]=false;
        check(failed(bad),"unknown resident in box");
        bad=boxed;bad["cats"].back()["room_id"]=nullptr;
        check(failed(bad),"outdoor staging cannot be an expedition");
    }
    {
        auto mixed=s,experiment=opts;
        experiment["compare_skill_purity"]=true;
        for(auto& cat:mixed["cats"])if(cat["room_id"]=="A")
            cat["active_skill_slots"]={"Flash","Other"};
        const auto report=simulate_population(mixed,p,settings,r,experiment);
        const auto& standard=report.at("branches");
        const auto& preferred=report.at("skill_purity");
        check(standard.at("fixed")==preferred.at("fixed"),"fixed layout is an identical purity control");
        const auto& old_pair=standard.at("daily").at("first_path")[0].at("routes")[0];
        const auto& new_pair=preferred.at("daily").at("first_path")[0].at("routes")[0];
        check(old_pair.at("target_slot_share")==.5&&new_pair.at("target_slot_share")==1.,
              "cleaner pair outranks mixed donors at equal baseline priority");
        check(report.at("purity_minus_standard").at("fixed").at("clean_skill_hits")==0.,
              "no paired change under fixed management");
        const auto& counts=preferred.at("fixed").at("14").at("means_through_stop");
        check(counts.at("clean_skill_hits")==counts.at("retained")&&counts.at("skill_hits")==counts.at("retained"),
              "forced starter Flash matches and has no competing skill");
        auto competing=mixed;
        for(auto& room:competing["rooms"])room["native_inheritance_rules"]["parameters_at_zero_coi"][1]=1.;
        const auto noisy=simulate_population(competing,p,settings,r,experiment);
        const auto& noisy_counts=noisy.at("branches").at("fixed").at("14").at("means_through_stop");
        check(noisy_counts.at("skill_hits")>noisy_counts.at("clean_skill_hits"),
              "a second non-target draw counts as a hit but not a clean hit");
        auto budget=experiment;
        budget["daily_moves"]=2;
        const auto ties=simulate_population(mixed,p,settings,r,budget);
        const auto& tie=ties.at("skill_purity").at("daily").at("first_path")[0].at("routes")[0];
        check(tie.at("room")=="B"&&tie.at("moves")==0&&tie.at("target_slot_share")==1.,
              "equal net room scores preserve the cleaner pair in their current room");
        check(!a.contains("skill_purity")&&!a.contains("purity_minus_standard"),
              "purity comparison is off by default");
        auto repeat=p;
        repeat.profiles.push_back(g);repeat.profiles.back().id="overlap";
        auto overlap=simulate_population(mixed,repeat,settings,r,experiment);
        check(overlap.at("branches").at("fixed").at("14").at("means_through_stop").at("skill_hits")==counts.at("retained"),
              "overlapping targets count each child once");
        experiment["workers"]=2;
        check(simulate_population(mixed,p,settings,r,experiment).at("skill_purity")==preferred,"purity parallel replay");
        auto no_skills=p;
        no_skills.profiles[0].skills.clear();
        bool rejected=false;
        try{simulate_population(mixed,no_skills,settings,r,experiment);}catch(const std::runtime_error&){rejected=true;}
        check(rejected,"skill comparison needs at least one skill target");
    }
    {
        auto visitors=s,scenario=opts;
        auto guest=s.at("cats")[1];
        guest["id"]="guest";guest["stray"]=true;guest["room_id"]=nullptr;
        guest["native_resident_history"]=guest["in_adventure_box"]=guest["user_protected"]=false;
        guest["location_kind"]="outside_or_unassigned";
        for(auto& other:visitors["cats"]){
            const auto id=other.at("id").get<std::string>();
            other["compatibility"]["guest"]=guest["compatibility"][id]=other["sex"]=="male"?1.:0.;
            other["native_pair_kinship"]["guest"]=guest["native_pair_kinship"][id]=0.;
        }
        visitors["cats"].push_back(guest);
        visitors["pedigree"].push_back({{"id","guest"},{"native_inbreeding_coefficient",0.},{"confirmed_founder",true}});
        auto plans=settings;
        const auto run=[&]{return simulate_population(visitors,p,plans,r,scenario);};
        const auto base=run();
        scenario["initial_adoptions"]=1;
        auto report=run();
        check(report.at("initial_visitors").size()==1&&report.at("initial_visitors")[0].at("room")=="A","asset visitor admitted");
        check(report.at("no_adoption_control")==base.at("branches"),"control must preserve original paths");
        check(report.at("adoption_minus_none").at("fixed").at("pairs")==2,"visitor paired trials");
        const auto& metrics=report.at("branches").at("fixed").at("14").at("means_through_stop");
        check(metrics.at("visitors_alive")==1&&metrics.at("visitor_parent_retained")>0&&
              metrics.at("visitor_line_retained")>=metrics.at("visitor_parent_retained"),"visitor ancestry tracked");
        plans.rooms[0].role="manual";plans.rooms[1].capacity=2;
        check(run().at("initial_visitors").empty(),"manual and full rooms not used");
        plans=settings;
        visitors["cats"].back()["user_protected"]=true;
        check(run().at("initial_visitors").empty(),"locked visitor");
        visitors["cats"].back()["user_protected"]=false;
        visitors["cats"].back()["native_pair_kinship"]["A0"]=.1;
        bool failed=false;
        try{run();}catch(const std::exception&){failed=true;}
        check(failed,"inconsistent visitor kinship");
    }
    {
        Cat known,missing;
        known.id="real";missing.id="sim/1/0";
        known.parts[5]={{"arms:4",.5},{"arms:9",.5}};
        json raw={{"physical_parts",json::array({
            {{"slot","arm_left"},{"part_id",4},{"native_definition_type",0},{"birth_defect",false}},
            {{"slot","arm_right"},{"part_id",9},{"native_definition_type",1},{"birth_defect",false}}})}};
        const json absent={{"physical_parts",json::array()}};
        night::Resident x{&known,&raw,{}},y{&missing,&absent,{}};
        BetaInheritance env;
        check(night::certain_part(x,y,5,0.,env,.49,.49)=="arms:4","known maternal left");
        check(night::certain_part(y,x,5,0.,env,.5,.5)=="arms:9","known paternal right");
        check(!night::certain_part(x,y,5,0.,env,.5,.5),"unknown paternal outcome");
        env.parameters[15]=2.;env.parameters[16]=-1.;
        for(int i=0;i<100;++i) {
            const double u=(i+.5)/100.;
            bool maternal=true,paternal=true;
            for(unsigned state=0;state<3;++state) {
                maternal&=u<beta_part_maternal_probability(true,false,state!=0,state==2,.1,env);
                paternal&=u>=beta_part_maternal_probability(state!=0,state==2,true,false,.1,env);
            }
            check(night::certain_part(x,y,5,.1,env,.75,u).has_value()==maternal,"maternal bound");
            check(night::certain_part(y,x,5,.1,env,.75,u).has_value()==paternal,"paternal bound");
        }
        auto enhanced=r;enhanced.protect_parental_target_mutations=true;
        enhanced.target_mutation_ids[5]={9};env.enhancements=&enhanced;
        check(!night::certain_part(x,y,5,0.,env,.1,.001),"unknown enhanced donor");
        env.enhancements=nullptr;missing.id="real-missing";
        check(!night::certain_part(x,y,5,0.,env,.1,.001),"incomplete native data must stay unresolved");
    }
    {
        auto sample=s;
        auto policy=p;policy.profiles[0].skills={"Other"};
        for(auto& c:sample["cats"]) {
            c["location_kind"]="room";c["expedition_eligible"]=true;
            c["native_resident_history"]=true;c["native_id64"]=c["id"];
            c["in_adventure_box"]=c["user_protected"]=c["retired"]=c["injured"]=false;
            c["birth_defects"]=c["disorder_slots"]=json::array();
        }
        auto cfg=opts;
        const json trip={{"start_night",1},{"away_nights",3},{"cat_ids",{"A0"}}};
        cfg["expeditions"]=json::array({trip});
        auto run=[&]{return simulate_population(sample,policy,settings,r,cfg).at("branches");};
        auto reject=[&] {
            try{run();}catch(const std::exception&){return true;}
            return false;
        };
        const auto travel=run();
        for(auto branch:{"fixed","daily"}) {
            const auto& trace=travel.at(branch).at("first_path");
            check(trace.size()==14&&trace[0]["expedition"]["fed"]==3,"one traveler is not fed");
            check(trace[0]["expedition"]["departed"]["A0"]=="A"&&trace[2]["expedition"]["returned"]["A0"]=="A",
                "restore departure room after three full nights");
            check(trace[0]["occupancy"]["A"]==1&&trace[2]["occupancy"]["A"]==2,"return after breeding");
            check(!trace[0]["kept"].empty()&&!trace[1]["matured"].empty(),"kittens mature while parent absent");
            for(int i=0;i<3;++i)for(const auto& child:trace[i]["kept"])
                for(const auto& id:child["parents"])check(id!="A0","away parent bred");
            const auto& means=travel.at(branch).at("14").at("means_through_stop");
            check(means["returns"]==1&&means["still_away"]==0&&means["away_cat_nights"]==3,
                "completed travel counts");
        }
        cfg["workers"]=2;
        check(run()==travel,"parallel trip simulation diverged");
        {
            auto stable=sample;
            for(auto& room:stable["rooms"])room["native_birth_rules"]["breed_suppression"]=true;
            auto compare=cfg;compare["compare_staying_home"]=true;
            const auto result=simulate_population(stable,policy,settings,r,compare);
            const auto control=simulate_population(stable,policy,settings,r,opts);
            check(result.at("at_home_control")==control.at("branches"),"identical control scenario");
            check(result.at("travel_minus_home").at("daily").at("consumed")==-3.&&
                  result.at("travel_minus_home").at("fixed").at("retained")==0.,"absence isolates food effect");
            check(result.at("travel_minus_home").at("daily").at("paired_standard_error").at("consumed")==0.,
                "constant food delta must have zero paired error");
            compare["trials"]=1;
            const auto single=simulate_population(stable,policy,settings,r,compare);
            check(single.at("travel_minus_home").at("daily").at("paired_standard_error").at("consumed").is_null(),
                "one pair cannot estimate uncertainty");
        }
        cfg["expeditions"].push_back(trip);
        cfg["expeditions"][1]["start_night"]=3;
        check(reject(),"overlapping departure accepted");
        cfg["expeditions"][1]["start_night"]=14;
        check(run()["daily"]["14"]["means_through_stop"]["still_away"]==1,"future return not yet due");
        cfg["expeditions"]=json::array({trip});
        settings.task_ids.insert("A0");check(reject(),"task participant left");settings.task_ids.clear();
        sample["cats"][0]["expedition_eligible"]=nullptr;check(reject(),"unknown eligibility accepted");
        sample["cats"][0]["expedition_eligible"]=true;
        cfg["expeditions"][0]["cat_ids"]={"A0","A1","B0","B1"};
        const auto empty=run();
        check(empty["daily"]["first_path"][0]["expedition"]["fed"]==0&&
              empty["daily"]["first_path"][2]["population"]==4,"all away is not extinction");
        cfg["expeditions"][0]["cat_ids"]={"A0"};
        cfg["expeditions"][0]["start_night"]=2;
        cfg["senior_age"]=7;cfg["senior_daily_mortality"]=1.;
        const auto missed=run();
        check(missed["daily"]["14"]["means_through_stop"]["missed_departures"]==1&&
              missed["comparison"]["14"]["resource_guard"]==false,"dead traveler must not reappear");
    }
    {
        auto scenario=opts;
        scenario["strategy"]="staged";scenario["trials"]=1;
        auto stock=s;
        auto targets=p;
        auto first=[&]{
            const auto report=simulate_population(stock,targets,settings,r,scenario);
            return report.at("branches").at("daily").at("first_path").at(0);
        };
        check(first()["stage"]=="production","adequate stock can enter production");
        auto aging=s;
        for(auto& room:aging["rooms"])room["native_birth_rules"]["breed_suppression"]=true;
        const auto ages=simulate_population(aging,p,settings,r,scenario).at("branches").at("daily").at("first_path");
        check(ages[1]["stage"]=="production"&&ages[2]["stage_signal"]=="expansion"&&
              ages[2]["stage"]=="production"&&ages[3]["stage"]=="expansion",
              "aging out of the young quota takes two successive signals to leave production");
        auto loss=aging;
        for(auto& c:loss["cats"])if(c.at("room_id")=="B"){
            c["active_skill_slots"]=json::array({"Other"});
            c["age_days"]=2;
        }
        auto mortality=scenario;
        mortality["senior_age"]=7; mortality["senior_daily_mortality"]=1.;
        const auto lost=simulate_population(loss,p,settings,r,mortality).at("branches").at("daily").at("first_path");
        check(lost[0]["stage"]=="production"&&lost[1]["stage"]=="recovery",
              "loss of all active donors starts recovery immediately");
        targets.profiles[0].minimum_carriers=5;
        check(first()["stage"]=="expansion","one finished carrier is not a production line");
        targets=p;targets.profiles[0].young_max_age=3;
        check(first()["stage"]=="expansion","aging stock lacks replacement breeders");
        targets=p;
        for(auto& c:stock["cats"])if(c.at("sex")=="female")c["active_skill_slots"]=json::array({"Other"});
        auto row=first();
        check(row.at("stage")=="expansion"&&row.at("expansion_targets")==json::array({"skill"}),
              "two male carriers cannot meet ordinary pair quota");
        targets.profiles[0].skills.insert("Other");
        row=first();
        check(row.at("stage")=="skills"&&row.at("split_skills")==json::array({"skill"}),
              "complementary known skill sources need merging");
        scenario["prioritize_stage_gaps"]=true;
        check(first()["stage"]=="skills","experimental weights do not redefine stage requirements");
        scenario["strategy"]="daily";
        bool rejected=false;
        try{first();}catch(const std::runtime_error&){rejected=true;}
        check(rejected,"gap weighting must not silently alter daily strategy");
        scenario["strategy"]="staged";scenario["prioritize_stage_gaps"]=false;
        targets.profiles[0].skills.insert("Unavailable");
        check(first()["stage"]=="recovery","an absent donor is not a merge opportunity");
    }
    for(const auto* mode:{"staged","kinship","complement"}) {
        auto experiment=opts;
        experiment["strategy"]=mode;
        experiment["daily_moves"]=2;
        experiment["days"]=100;
        const auto runs=simulate_population(s,p,settings,r,experiment).at("branches");
        check(runs.at("daily").contains("100"),"long horizon");
        check(runs.at("daily").at("first_path")[0].at("stage")=="production","full stock");
        check(runs.at("daily").at("7").at("milestones").at("first/all7").at("p90")==1,"first retained");
        experiment["workers"]=2;
        check(runs==simulate_population(s,p,settings,r,experiment).at("branches"),"strategy deterministic");
    }
    for(unsigned horizon:{300,1000}) {
        auto experiment=opts;
        experiment["days"]=horizon;
        experiment["daily_food"]=0;
        auto limited=s;limited["food"]=4;
        const auto runs=simulate_population(limited,p,settings,r,experiment).at("branches");
        check(runs.at("daily").at(std::to_string(horizon)).at("completed")==0,"censored trial");
        auto stable=s;
        for(auto& room:stable["rooms"])room["native_birth_rules"]["breed_suppression"]=true;
        experiment["daily_food"]=500;
        experiment["strategy"]="staged";
        const auto long_paths=simulate_population(stable,p,settings,r,experiment).at("branches");
        const auto& window=long_paths.at("daily").at(std::to_string(horizon));
        check(window.at("completed")==2&&window.at("milestones").empty(),"no births never counts as a hit");
    }
    check(a==simulate(),"seed reproducibility");
    const auto no_moves=json::array();
    auto rooms=s.at("rooms");
    for(auto& room:rooms)room["native_birth_rules"]["breed_suppression"]=true;
    const PopulationProjection projected{rooms,600};
    auto scenario=opts;
    scenario["replan_after_first"]=true;
    const auto compare=[&]{return simulate_population(s,p,settings,r,scenario,&no_moves,&projected);};
    const auto result=compare();
    check(result["branches"]["comparison"]["14"]["net_lower"]==-1.,
        "furniture-only change must not cancel despite zero cat moves");
    check(result["branches"]["proposed"]["first_path"][0]["food"]==596 &&
        result["branches"]["fixed"]["first_path"][0]["food"]==496,"branch-specific capacity");
    scenario["workers"]=2;
    check(result["branches"]==compare()["branches"],"paired furniture determinism");
    rooms[0]["resident_count"]=10;
    bool mismatch=false;
    try {compare();}catch(const std::runtime_error&){mismatch=true;}
    check(mismatch,"projection uses original population");
    opts["workers"]=2;
    check(a["branches"]==simulate()["branches"],"parallel path identity");
    opts["focus_missing"]=true;
    opts["daily_moves"]=2;
    const auto focused=simulate();
    check(focused["branches"]["daily"]["first_path"][1]["routes"].empty(),"covered goal stops relocation");
    auto storage=settings;
    storage.rooms[1].safe=storage.rooms[1].breeding=false;
    storage.rooms[1].role="storage";
    auto ordinary=p;
    ordinary.profiles[0].skills={"Other"};
    const json moves=json::array({{{"kind","MoveCat"},{"subject_id","A0"},{"source_room","A"},{"target_room","B"}}});
    {
        auto predicted=s;
        predicted["rooms"][1]["native_birth_rules"]["breed_suppression"]=true;
        auto trial=opts;
        trial["daily_moves"]=2;
        trial["control"]={{"max_residents",100},{"daily_discards",0},{"food_reserve",0},
            {"discard_cost",0.},{"forecast_nights",3}};
        auto policy=ordinary;
        policy.discard_redundant_live=true;
        auto room_config=storage;
        room_config.rooms[0].capacity=5;
        const auto flow=simulate_population(predicted,policy,room_config,r,trial);
        const auto& second=flow.at("branches").at("daily").at("first_path")[1];
        check(second.at("forecast_places").at("A")==3&&second.at("morning_actions").at(0).at("preventive")==true&&
            second.at("morning_actions").at(0).at("to")=="B","reserve space without discarding before crowding");
    }
    const auto preview=simulate_population(s,ordinary,storage,r,opts,&moves);
    check(preview.at("branches").at("proposed").at("14").at("means_through_stop").at("moves")==1.,
        "ordinary resident can use storage once");
    storage.task_ids.insert("A0");
    bool blocked=false;
    try { simulate_population(s,ordinary,storage,r,opts,&moves); } catch(const std::runtime_error&) {blocked=true;}
    check(blocked,"task resident cannot move to unsafe storage");
    opts["daily_moves"]=0;
    opts["focus_missing"]=false;
    const auto& paths=a["branches"];
    check(paths["fixed"]["14"]["completed"]==2&&!a.at("game_writes").get<bool>(),"offline only");
    check(paths["fixed"]["14"]["means_through_stop"]["retained"]==paths["daily"]["14"]["means_through_stop"]["retained"],"no moves control");
    check(paths["comparison"]["14"]["net_lower"]==0.,"identical histories have no net penalty");
    const auto& trace=paths["fixed"]["first_path"];
    check(trace[0]["kept"].size()==2&&trace[0]["matured"].empty(),"newborn cannot immediately breed");
    check(trace[1]["matured"].size()==2&&trace[2]["over_capacity"]>0,"maturation and crowding");
    {
        auto long_run=opts;
        long_run["days"]=60;
        long_run["control"]={{"max_residents",3},{"daily_discards",1},{"food_reserve",0},{"discard_cost",.01}};
        auto limited=ordinary;
        limited.discard_redundant_live=true;
        limited.protected_ids.insert("A0");
        auto rooms_long=settings;
        rooms_long.rooms[1].role="manual";
        rooms_long.rooms[1].breeding=false;
        const auto sim=simulate_population(s,limited,rooms_long,r,long_run);
        const auto& b=sim.at("branches");
        check(b.at("fixed").at("60").at("completed")==2&&b.at("daily").contains("30"),"long checkpoints");
        check(b.at("fixed").at("first_path")[0].at("morning_actions")[0].at("id")=="A1","manual and protected");
        auto guarded=s;
        for(auto& cat:guarded["cats"])if(cat.at("id")=="A1")cat["disposal_blocked"]=true;
        for(bool alive:{true,false}){
            for(auto& cat:guarded["cats"])if(cat.at("id")=="A1")cat["alive"]=alive;
            auto first=simulate_population(guarded,limited,rooms_long,r,long_run)
                .at("branches").at("fixed").at("first_path")[0].at("morning_actions");
            check(first.empty(),"collection survives simulated live discard and corpse cleanup");
        }
        check(b.at("comparison").at("60").at("net_lower")==0.,"matched controls");
        long_run["days"]=30;
        limited.discard_redundant_live=false;
        const auto off=simulate_population(s,limited,rooms_long,r,long_run);
        check(off.at("branches").at("fixed").at("first_path")[0].at("morning_actions").empty()&&
              !off.at("branches").at("fixed").contains("60"),"respect discard policy and horizon");
        check(!off.at("branches").at("comparison").at("30").at("resource_guard").get<bool>(),
            "unresolved population must block recommendation");
        long_run["days"]=31;
        bool invalid=false;try{validate_population_scenario(long_run);}catch(const std::exception&){invalid=true;}
        check(invalid,"reject unsupported horizon");
    }
    opts["daily_food"]=0;s["food"]=4;
    auto stopped=simulate()["branches"]["daily"];
    check(stopped["first_path"].size()==1&&stopped["14"]["completion_rate"]==0.&&
        stopped["14"]["mean_nights"]==1.&&stopped["14"]["stops"]["food"]==2,"stop before starvation");
    opts["expedition_interval"]=2;opts["expedition_supply"]=500;
    check(simulate()["branches"]["daily"]["14"]["mean_nights"]>1.,"periodic supply");
    opts.erase("expedition_interval");opts.erase("expedition_supply");
    s["food"]=500;opts["senior_age"]=7;opts["senior_daily_mortality"]=1.;
    const auto aged=simulate();
    check(aged["branches"]["daily"]["first_path"][0]["deaths"].size()==4,"age threshold");
    check(aged["branches"]["daily"]["first_path"][1]["routes"].empty(),"no dead partners");
    opts["maturity_days"]=0;
    bool rejected=false;try{simulate();}catch(const std::exception&){rejected=true;}
    check(rejected,"invalid maturity");
    // Room A is shared in both layouts. All uncertainty eligible for
    // recovery is shared, while the room B cats swap to a third room.
    s["rooms"].push_back(s["rooms"][1]);s["rooms"][2]["id"]="C";s["rooms"][2]["resident_count"]=0;
    s["rooms"][1]["native_birth_rules"]["prevent_kittens"]=true;
    s["rooms"][2]["native_birth_rules"]["prevent_kittens"]=true;
    p.profiles[0].allowed[1]={"body:99"};
    s["cats"][0]["native_pair_kinship"]["A1"]=.5;s["cats"][1]["native_pair_kinship"]["A0"]=.5;
    const json layouts={{"original",json::array()},{"other",json::array({{{"cat_id","B0"},{"room_id","C"}},{{"cat_id","B1"},{"room_id","C"}}})}};
    const auto mc=compare_beta_layouts(s,p,r,layouts,28,1,nullptr,{14,0.});
    check(mc==compare_beta_layouts(s,p,r,layouts,28,1,nullptr,{14,0.,4}),"parallel MC identity");
    const auto& pair=mc["paired_differences"][0];
    check(pair["shared_outcome_narrowed_trials"]==28,"common latent event");
    check(pair["second_minus_first_final_metrics"]["newborn_recovery_candidates"]["upper"]["mean"]==0.,"no artificial difference");
    check(mc["layouts"]["original"]["newborn_recovery_candidates"]["upper"]["mean"]==1.,"individual uncertainty preserved");
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
