#include "autohouse/scheduler.h"
#include "autohouse/runtime_tasks.h"
#include "autohouse/planner.h"
#include "population_fixture.h"
#include "autohouse/beta_target.h"
#include <iostream>
#include <fstream>
#include <stdexcept>
using namespace autohouse;
using nlohmann::json;
namespace {
unsigned checks=0;
void check(bool value,const char* message){++checks;if(!value)throw std::runtime_error(message);}
template<class F>void rejects(F f,const char* message){bool failed=false;try{f();}catch(const std::exception&){failed=true;}check(failed,message);}
Cat resident(std::string id,bool body=false){
    Cat c;c.id=id;c.room_id="R";c.alive=true;c.breeding_eligible=true;c.age=2;c.sex=Sex::male;c.breeding_type=BreedingType::ordinary;
    c.parts[0]={{"head:1",1.}};c.parts[1]={{body?"body:1":"body:2",1.}};return c;
}
void run(){
    House h;h.source_kind="live_house";h.save_id="test03.sav";h.day=10;h.game_build_id="test";h.executable_sha256="sha";
    h.cats={resident("a",true),resident("b"),resident("mate"),resident("historical")};
    for(const auto& c:h.cats)h.pedigree.push_back({c.id,{},{},true});
    h.pedigree.back()={"historical","a","b",false};
    Policy p;p.asset_library_initialized=true;Profile goal;goal.id="p";goal.allowed[0]={"head:1"};goal.allowed[1]={"body:1"};
    goal.minimum_carriers=goal.minimum_breeders=goal.minimum_young=2;p.profiles={goal};
    json empty={{"schema_version",1},{"save_id",h.save_id},{"tasks",json::array()}};
    json route={{"id","chosen"},{"profile_id","p"},{"parent_a","a"},{"parent_b","b"},
        {"steps",json::array({{{"room_id","R"}},{{"room_id","R"},{"partner_id","mate"}},{{"room_id","R"},{"partner_id","a"}}})}};
    auto ledger=start_backcross_task(h,p,empty,route,"task");
    const auto initial_ledger=ledger;
    auto live=h;live.live=true;
    json policy_input={{"asset_library_initialized",true},{"profiles",json::array({profile_to_json(goal)})}};
    json config={{"schema_version",1},{"enabled",true},{"save_id",h.save_id},{"game_build_id",h.game_build_id},
        {"executable_sha256",h.executable_sha256},{"policy",policy_input},{"tasks",ledger}};
    auto state=open_runtime_tasks(config);state=observe_runtime_tasks(live,config,state);
    check(open_runtime_tasks(config,json::parse(state.dump()))==state,"durable task envelope roundtrip preserves actual route and protection");
    check(observe_runtime_tasks(live,config,state)==state,"unchanged same-day runtime observation needs no new ledger write");
    check(task_frontiers(state["tasks"])[0]["pairs"][0]["a"]=="a","registration publishes the founding pair");
    {
        TaskRosterCache cache;
        json published={{"save_id",live.save_id},{"day",live.day},{"complete",true},
                        {"pedigree",json::array()},{"cats",json::array()}};
        for(const auto& cat:live.cats)
            published["cats"].push_back({{"id",cat.id},{"native_id64",cat.native_id64},{"alive",true},{"stray",false},
                {"room_id","R"},{"breeding_eligible",true},{"parents",nullptr},{"active_skill_slots",json::array()},
                {"passive_slots",json::array()},{"physical_parts",json::array()},{"lifecycle",{{"age_days",2}}},
                {"retired",false},{"in_adventure_box",false},{"sex","male"},{"breeding_type","ordinary"},
                {"can_sire",true},{"can_bear",false},{"compatibility",{{"b",1.}}}});
        check(cache.needs_refresh(nullptr,published),"first observation cannot reuse a previous session");
        cache.confirm_published();
        auto transient=published;
        transient["food"]=100;
        check(!cache.needs_refresh(published,transient),"unrelated change can reuse protection");
        transient["cats"][0]["in_adventure_box"]=true;
        transient["cats"][0]["room_id"]="AdventureBox";
        auto trip=live;
        trip.cats[0].in_adventure_box=true;
        trip.cats[0].room_id="AdventureBox";
        auto observed=state;
        if(cache.needs_refresh(published,transient))observed=observe_runtime_tasks(trip,config,observed);
        check(task_frontiers(observed["tasks"])[0]["pairs"].empty(),"intermediate capture temporarily suspends pair");
        if(cache.needs_refresh(published,published))observed=observe_runtime_tasks(live,config,observed);
        check(observed==state,"cancel before publication must restore the same-day task frontier");
        cache.confirm_published();
        check(!cache.needs_refresh(published,published),"stable after cancellation");
        for(const auto* key:{"compatibility","can_bear","breeding_type","attracted_to","age_days"}){
            auto changed=published;
            changed["cats"][0][key]=nullptr;
            check(cache.needs_refresh(published,changed),"stock completion inputs invalidate the cache");
            cache.confirm_published();
        }
        auto lineage=published;
        lineage["pedigree"].push_back({{"id","descendant"}});
        check(cache.needs_refresh(published,lineage),"late pedigree requires a same-day update");
        cache.confirm_published();
        cache.invalidate();
        check(cache.needs_refresh(published,published),"scene exit invalidates even an identical roster");
    }
    auto no_donor=live;no_donor.cats[0]=resident("a");
    auto gap=observe_runtime_tasks(no_donor,config,state);
    const auto blocked=task_frontiers(gap["tasks"])[0];
    check(blocked["status"]=="missing_donor"&&blocked["pairs"].empty()&&
        blocked["donor_gaps"][0]["missing"]==json::array({"slot:body"})&&gap["protected_ids"]==state["protected_ids"],
        "an unavailable target blocks priority but not protection");
    auto changed_config=config;changed_config["policy"]["selection"]["simplify_breeding_types"]=false;
    rejects([&]{open_runtime_tasks(changed_config,state);},"policy changes cannot silently reuse a durable task binding");
    auto lost_state=state;lost_state["tasks"]["tasks"]=json::array();
    rejects([&]{open_runtime_tasks(config,lost_state);},"a dropped persisted route cannot release task protections");
    auto wrong_live=live;wrong_live.live=false;
    rejects([&]{observe_runtime_tasks(wrong_live,config,state);},"archived snapshots cannot advance runtime task state");
    wrong_live=live;wrong_live.save_id="other";
    rejects([&]{observe_runtime_tasks(wrong_live,config,state);},"runtime task state cannot cross save slots");
    check(empty["tasks"].empty(),"registration does not mutate the input ledger");
    check(task_protection(ledger)==std::set<std::string>{"a","b","mate"},"only actual selected route participants are protected");
    check(ledger["tasks"][0]["intermediate_ids"].empty(),"projection creates no child IDs");
    auto changed_today=p;changed_today.profiles[0].skills={"different"};
    rejects([&]{update_tasks(h,changed_today,ledger);},"same-day idempotence does not bypass target identity validation");
    auto invalid=route;invalid["steps"][1]["partner_id"]="predicted-child";
    rejects([&]{start_backcross_task(h,p,empty,invalid,"task");},"unobserved future partner cannot be registered");
    rejects([&]{start_backcross_task(h,p,ledger,route,"task");},"duplicate task ID cannot reset its baseline");
    auto add=[&](std::string id,std::string a,std::string b,bool body=false){auto c=resident(id,body);c.age=1;c.breeding_eligible=false;
        h.cats.push_back(c);h.pedigree.push_back({id,a,b,false});};
    ++h.day;add("first","a","b");add("one-parent","a","unrelated");add("stray","a","b");h.cats.back().stray=true;
    add("dead","a","b");h.cats.back().alive=false;add("unknown-parent","a","b");h.pedigree.back().parent_b.reset();
    add("imported-old","a","b");h.cats.back().age=10;
    ledger["tasks"][0]["observed_ids"]={"forecast"};
    ledger=update_tasks(h,p,ledger);const auto& first=ledger["tasks"][0];
    live=h;live.live=true;state=observe_runtime_tasks(live,config,state);
    check(state["tasks"]["tasks"][0]["intermediate_ids"]==json::array({"first"})&&
        state["protected_ids"].get<std::set<std::string>>().contains("first"),"runtime envelope persists only the actual retained intermediate");
    auto rewound=live;--rewound.day;
    rejects([&]{observe_runtime_tasks(rewound,config,state);},"persisted newer runtime observation rejects a reset save");
    check(first["stage"]=="intermediate","actual useful first generation begins intermediate stage");
    check(first["intermediate_ids"]==json::array({"first"}),"baseline residents, stray, dead, old and incomplete parentage cannot advance automatic tracking");
    check(!task_protection(ledger).contains("forecast")&&task_protection(ledger).contains("first"),"only actual retained intermediate receives protection");
    check(update_tasks(h,p,ledger)==ledger,"same-day observation is idempotent");
    check(task_frontiers(ledger)[0]["pairs"].empty(),"immature branch must wait");
    auto mature=h;
    mature.cats[4].breeding_eligible=true;
    auto ready=update_tasks(mature,p,ledger);
    check(task_frontiers(ready)[0]["pairs"][0]["a"]=="first"&&
        task_frontiers(ready)[0]["pairs"][0]["b"]=="mate","mature intermediate joins verified partner");
    {
        auto trip=mature;
        trip.cats[4].native_id64="native-first";
        auto home=update_tasks(trip,p,ready);
        trip.cats[4].room_id="AdventureBox";trip.cats[4].in_adventure_box=true;
        auto boxed=update_tasks(trip,p,home);
        check(task_frontiers(boxed)[0]["pairs"].empty()&&task_protection(boxed).contains("first")&&
            task_frontiers(boxed)[0]["unavailable"][0]["reason"]=="boxed","box suspends without duplicating founding cross");
        auto absent=trip;absent.cats.erase(absent.cats.begin()+4);++absent.day;
        auto missing=update_tasks(absent,p,boxed);
        check(task_frontiers(missing)[0]["unavailable"][0]["reason"]=="not_observed"&&
            task_protection(missing).contains("first"),"missing participant stays protected across days");
        absent.pedigree.erase(absent.pedigree.begin()+4);
        missing=update_tasks(absent,p,missing);
        check(task_frontiers(missing)[0]["status"]=="waiting_for_pedigree"&&task_protection(missing).contains("first"),
            "a missing known member and pedigree suspend the route without losing identity");
        auto died=trip;died.cats[4].alive=false;
        const auto cleaned=update_tasks(absent,p,update_tasks(died,p,boxed));
        check(!task_protection(cleaned).contains("first")&&task_frontiers(cleaned)[0]["pairs"].size()==1,
            "confirmed death followed by cleanup does not reserve an absent donor forever");
        trip.day=absent.day;trip.cats[4].room_id="R";trip.cats[4].in_adventure_box=false;
        trip.cats[4].native_id64="impostor";
        auto changed=update_tasks(trip,p,missing);
        check(task_frontiers(changed)[0]["status"]=="identity_mismatch"&&task_frontiers(changed)[0]["pairs"].empty()
            &&task_protection(changed).contains("first"),"reused ID cannot take a task");
        trip.cats[4].native_id64="native-first";trip.cats[4].retired=true;
        auto pending=trip;pending.pedigree=absent.pedigree;
        const auto waiting=update_tasks(pending,p,changed);
        check(task_frontiers(waiting)[0]["status"]=="waiting_for_pedigree"&&
            task_frontiers(waiting)[0]["pairs"].empty()&&task_protection(waiting).contains("first"),
            "return before pedigree refresh retains protection and delays pairing");
        auto back=update_tasks(trip,p,waiting);
        check(task_frontiers(back)[0]["pairs"][0]["a"]=="first"&&task_protection(back).contains("first")
            &&task_frontiers(back)[0]["unavailable"].empty(),"confirmed retired donor resumes when breeding eligible");
        auto delayed=back;
        for(const auto* reason:{"pending_delivery","outside","breeding_unknown","breeding_ineligible"}){
            auto& cat=trip.cats[4];
            const std::string why=reason;
            cat.room_id=why=="pending_delivery"?"HousePipe":why=="outside"?"":"R";
            cat.breeding_eligible=why!="breeding_ineligible";
            if(why=="breeding_unknown")cat.breeding_eligible.reset();
            delayed=update_tasks(trip,p,delayed);
            const auto row=task_frontiers(delayed).at(0);
            check(row["unavailable"]==json::array({{{"id","first"},{"reason",why}}})&&
                row["pairs"].empty()&&task_protection(delayed)==task_protection(back),
                "delivery and eligibility changes explain the delay without dropping protection");
            check(row["intermediate_ids"].empty()!=cat.housed()&&update_tasks(trip,p,delayed)==delayed,
                "only a housed descendant counts, and same-day reads are stable");
        }
        trip.cats[4].breeding_eligible=true;
        check(update_tasks(trip,p,delayed)==back,"same-day eligibility restores the original route");
        auto founder=live;founder.cats[0].native_id64="native-a";
        auto bound=start_backcross_task(founder,p,empty,route,"bound");
        founder.cats[0].native_id64="replaced";
        check(task_frontiers(update_tasks(founder,p,bound))[0]["status"]=="identity_mismatch","registration binds native identity");
        founder.cats[0].in_adventure_box=true;
        rejects([&]{start_backcross_task(founder,p,empty,route,"in-box");},"boxed participant cannot start a task");
    }
    auto changed_parent=mature;changed_parent.pedigree[4].parent_a="other";
    rejects([&]{update_tasks(changed_parent,p,ready);},"same-day reload cannot substitute parentage");
    mature.cats[2].alive=false;
    const auto unavailable=update_tasks(mature,p,ready);
    check(task_frontiers(unavailable)[0]["pairs"].empty()&&task_protection(unavailable).contains("first")&&
        !task_protection(unavailable).contains("mate"),"missing partner blocks the next pair without losing live protection");
    mature.cats[4].alive=false;
    auto restart=update_tasks(mature,p,unavailable);
    check(restart["tasks"][0]["stage"]=="donor_cross"&&restart["tasks"][0]["historical_generation"]==1&&
        task_frontiers(restart)[0]["pairs"].size()==1,"lost branch can restart without erasing history");
    auto forged=ledger;forged["tasks"][0]["tracking"]["observed_generations"]["forecast"]=2;
    auto tomorrow=h;++tomorrow.day;
    rejects([&]{update_tasks(tomorrow,p,forged);},"recorded forecast cannot masquerade as a past actual generation");
    ++h.day;add("sibling","b","a");ledger=update_tasks(h,p,ledger);
    check(ledger["tasks"][0]["stage"]=="intermediate","a later first-generation sibling is not a backcross");
    ++h.day;add("wrong-mate","first","a");add("second","mate","first");ledger=update_tasks(h,p,ledger);
    check(ledger["tasks"][0]["stage"]=="backcross"&&ledger["tasks"][0]["tracking"]["observed_generations"]["second"]==2,
        "verified two-parent second generation advances the selected backcross frontier");
    check(!task_protection(ledger).contains("wrong-mate"),"an unrelated task-parent cross does not advance the selected route");
    ++h.day;add("graduate","second","a",true);ledger=update_tasks(h,p,ledger);
    check(ledger["tasks"][0]["stage"]=="expansion","actual graduate remains in expansion while mature stock is missing");
    check(ledger["tasks"][0]["tracking"]["observed_generations"]["graduate"]==3,"third generation is anchored in actual pedigree");
    auto lost=h;lost.cats.back().alive=false;
    check(update_tasks(lost,p,ledger)["tasks"][0]["stage"]=="backcross","lost graduate no longer counts as expansion");
    auto reset=h;reset.day=10;rejects([&]{update_tasks(reset,p,ledger);},"rewound test save cannot use newer task state");
    auto changed=p;changed.profiles[0].skills={"new-target"};++h.day;
    rejects([&]{update_tasks(h,changed,ledger);},"changed target requires explicit route replanning");
    auto other=h;other.executable_sha256="other";rejects([&]{update_tasks(other,p,ledger);},"tracked route cannot cross executable identities");
    auto no_target=p;no_target.profiles[0].allowed={};rejects([&]{start_backcross_task(h,no_target,empty,route,"empty");},"empty target cannot create an unbounded catch-all task");
    // Maturation without any new birth must still be able to complete expansion.
    for(auto& c:h.cats)if(c.id=="graduate"){c.breeding_eligible=true;c.age=2;}
    auto partner=resident("graduate-partner",true);partner.sex=Sex::female;h.cats.push_back(partner);h.pedigree.push_back({partner.id,{},{},true});
    ledger=update_tasks(h,p,ledger);
    check(ledger["tasks"][0]["stage"]=="complete","actual mature disjoint stock completes expansion without a new birth");
    check(task_protection(ledger).empty(),"completed task releases its own protections");
    check(task_frontiers(ledger).empty(),"completed route does not score");
    check(update_tasks(h,p,ledger)==ledger,"same-day completed task remains stable with unchanged stock");
    auto reset_stock=h;reset_stock.cats.pop_back();
    auto boxed_stock=h;boxed_stock.cats.back().room_id="AdventureBox";
    check(task_protection(update_tasks(boxed_stock,p,ledger)).contains("graduate"),
        "boxed unrelated breeder cannot complete in-house quota");
    const auto restored=update_tasks(reset_stock,p,ledger);
    check(restored["tasks"][0]["stage"]=="expansion"&&task_protection(restored).contains("graduate"),
        "same-day reload before quota completion restores protection");
    // If multiple real generations were missed, bounded passes recover them.
    auto skipped=initial_ledger;
    auto late=h;late.day=15;skipped=update_tasks(late,p,skipped);
    check(skipped["tasks"][0]["tracking"]["observed_generations"]["graduate"]==3,"skipped-day observation recovers actual generations in bounded passes");

    RuleSet rules;rules.game_build_id="27561992";rules.executable_sha256=beta_executable_sha256(rules.game_build_id);
    auto fixture=test::population_fixture(rules);
    auto sample=house_from_json(fixture);
    PlannerSettings settings;
    for(auto id:{"A","B"}) {
        PlanningRoom room;room.id=id;room.role="genetics";room.capacity=4;room.pair_capacity=1;
        room.safe=true;room.breeding=true;settings.rooms.push_back(room);
    }
    settings.iterations=0;settings.greedy_passes=0;
    const auto plain=plan_rooms(sample,p,rules,settings);
    settings.task_ids={"A0","A1","B0","B1"};
    const json pairs=json::array({{{"a","A0"},{"b","A1"},{"generation",1}},
                                  {{"a","B1"},{"b","B0"},{"generation",1}}});
    settings.task_frontiers=json::array({{{"id","route"},{"target",profile_to_json(goal)},{"profile_id","p"},{"pairs",pairs}}});
    const auto scored=plan_rooms(sample,p,rules,settings);
    const auto& matches=scored.at("original").at("matched_pairs");
    check(std::count_if(matches.begin(),matches.end(),[](const json& m){return m.contains("task_id");})==1,
        "at most one matched pair per task earns priority");
    check(plain["original"]["score"][0]==scored["original"]["score"][0]&&
        plain["original"]["score"][1]<scored["original"]["score"][1],"priority does not credit quota");
    settings.task_ids.erase("A1");
    rejects([&]{plan_rooms(sample,p,rules,settings);},"cannot boost unprotected task pair");
}
}
static void replay(const json& published,const json& config,const json& saved,const std::string& id) {
    auto state=observe_runtime_tasks(house_from_json(published),config,saved);
    const auto baseline=state;
    const auto protected_ids=task_protection(state.at("tasks"));
    check(protected_ids.contains(id),"replay needs an active task participant");
    TaskRosterCache cache;
    cache.confirm_published();
    auto temporary=published;
    check(!cache.needs_refresh(published,temporary),"archive supports same-roster reuse");
    for(auto& cat:temporary.at("cats"))if(cat.at("id")==id){
        cat["room_id"]="AdventureBox";
        cat["location_kind"]="room";
        cat["in_adventure_box"]=true;
    }
    if(cache.needs_refresh(published,temporary))
        state=observe_runtime_tasks(house_from_json(temporary),config,state);
    check(task_protection(state.at("tasks"))==protected_ids,"temporary boxing lost protection");
    const auto before=task_frontiers(baseline.at("tasks")),during=task_frontiers(state.at("tasks"));
    check(before!=during,"intermediate capture must affect the task frontier");
    for(const auto& route:during)for(const auto& pair:route.at("pairs"))
        check(pair.at("a")!=id&&pair.at("b")!=id,"boxed cat still paired");
    if(cache.needs_refresh(published,published))
        state=observe_runtime_tasks(house_from_json(published),config,state);
    check(state==baseline,"cancelled box must restore the entire task envelope");
    std::cout<<"Offline replay: "<<before.size()<<" routes, "<<protected_ids.size()
             <<" protected, "<<id<<" boxed and cancelled; restored\n";
}
int main(int argc,char** argv)try{
    run();
    if(argc==5)replay(json::parse(std::ifstream(argv[1])),json::parse(std::ifstream(argv[2])),
                      json::parse(std::ifstream(argv[3])),argv[4]);
    else if(argc!=1)throw std::runtime_error("Expected snapshot, tracker configuration, task state and participant ID");
    std::cout<<checks<<" actual task tracking checks passed\n";
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
