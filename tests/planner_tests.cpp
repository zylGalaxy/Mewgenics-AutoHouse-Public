#include "autohouse/planner.h"
#include "autohouse/all7_routes.h"
#include "autohouse/scheduler.h"
#include "autohouse/daily_cleanup.h"
#include "autohouse/daily_plan.h"
#include "autohouse/domain.h"
#include "autohouse/monte_carlo.h"
#include "autohouse/beta_inheritance.h"
#include <algorithm>
#include <cmath>
#include <climits>
#include <iostream>
#include <stdexcept>

using namespace autohouse;
using nlohmann::json;
namespace {
unsigned checks=0;
void check(bool value,const char* message) {++checks;if(!value) throw std::runtime_error(message);}
template<class F> void rejects(F f,const char* message) {bool failed=false;try {f();}catch(const std::exception&){failed=true;}check(failed,message);}
Cat cat(std::string id,Sex sex,std::string room) {
    Cat c;c.id=id;c.room_id=room;c.alive=true;c.breeding_eligible=true;c.sex=sex;c.breeding_type=BreedingType::ordinary;c.age=2;
    c.parts[0]={{"head:1",1.}};c.base_stats.fill(7);return c;
}
House house() {
    House h;h.save_id="test-save";h.version="1";h.day=2;h.game_build_id="test";h.executable_sha256="fingerprint";
    h.cats={cat("a",Sex::male,"A"),cat("b",Sex::male,"A"),cat("c",Sex::female,"B"),cat("d",Sex::female,"B")};
    for(const auto& c:h.cats) h.pedigree.push_back({c.id,{},{},true});return h;
}
Policy policy() {Policy p;p.asset_library_initialized=true;Profile target;target.id="p";target.allowed[0]={"head:1"};p.profiles.push_back(target);return p;}
RuleSet rules() {RuleSet r;r.game_build_id="test";r.executable_sha256="fingerprint";r.birth_reset_probability=0;return r;}
PlannerSettings settings() {
    PlannerSettings s;s.iterations=600;s.greedy_passes=2;
    for(const auto* id:{"A","B"}) {PlanningRoom r;r.id=id;r.role="breeding";r.capacity=2;r.pair_capacity=1;r.breeding=true;r.safe=true;s.rooms.push_back(r);}return s;
}
struct Mock final:IGameAdapter {
    House state=house();unsigned calls=0;bool fail=false,bad_transition=false,external=false,unsupported=false,reviewed=false,m1_cleanup=false;
    Mock() {state.live=true;state.planning_ready=true;}
    bool is_house_ready() const override {return true;}
    bool is_game_thread() const override {return true;}
    bool supports(ActionKind kind) const override {return !unsupported||kind!=ActionKind::trash_dead_cat;}
    bool supports_reviewed_moves() const override {return reviewed;}
    bool supports_m1_cleanup() const override {return m1_cleanup;}
    House snapshot() override {if(external&&calls==1) {external=false;state.version="external";}return state;}
    ActionResult validate(const Action&,const House&) const override {return {true,{}};}
    ActionResult execute(const Action& action) override {
        ++calls;if(fail) return {false,"failure"};
        if(action.kind==ActionKind::clean_poop) state.poop_pickups.erase(action.subject_id);
        else for(auto& c:state.cats) if(c.id==action.subject_id) c.room_id=action.target_room;
        state.version=std::to_string(calls+1);return {true,{}};
    }
    ActionResult verify_transition(const Action& action,const House&,const House& after) const override {
        if(bad_transition) return {false,"unexpected furniture change"};
        if(action.kind==ActionKind::clean_poop)
            return {!after.poop_pickups.contains(action.subject_id),"pickup removal check"};
        for(const auto& c:after.cats) if(c.id==action.subject_id&&c.room_id==action.target_room) return {true,{}};
        return {false,"missing move"};
    }
};
ActionPlan action_plan() {
    auto h=house();ActionPlan p{h.save_id,h.version,h.day,false,{}};p.game_build_id=h.game_build_id;p.executable_sha256=h.executable_sha256;
    p.actions={{"1",ActionKind::move_cat,"a","B",{},"A"},{"2",ActionKind::move_cat,"c","A",{"1"},"B"}};return p;
}
void planning() {
    {
        const auto edge=[](const char* id,const char* a,const char* b){
            return json{{"id",id},{"source_room",a},{"target_room",b}};
        };
        const auto moves=json::array({edge("first","A","C"),edge("second","B","C"),edge("third","C","B")});
        const auto order=order_room_moves(moves,{{"A",1},{"B",1},{"C",1}},{{"A",1},{"B",1},{"C",2}});
        check(order && order->at(0)["id"]=="second" && order->at(2)["depends_on"]==json::array({"third"}),
            "Reserve last vacancy for a swap before filling it");
        check(!order_room_moves(moves,{{"A",1},{"B",1},{"C",2}},{{"A",1},{"B",1},{"C",2}}),
            "No actual vacancy cannot be repaired by reordering");
    }
    auto h=house();auto p=policy();auto s=settings();
    {
        const auto prefs=policy_from_json({{"selection",{{"all7",true},{"protect_all7_routes",true},{"plan_all7_routes",true}}}});
        check(prefs.protect_all7_routes&&prefs.plan_all7_routes,"independent opt-ins");
        check(!policy_from_json({{"selection",{{"plan_all7_routes",true}}}}).plan_all7_routes,"no implicit goal");
        auto missing=h.cats[0];missing.base_stats[2].reset();
        check(seven_mask(missing)==-1&&seven_mask(h.cats[0])==127,"unknown never counts as seven");
        check(seven_forecast(-1,127,0,{}).direct==0,"unknown inheritance");
        check(seven_forecast(125,95,0,{}).direct==.25,"complementary sixes");
        check(seven_forecast(125,95,25,{}).direct>.25,"room stimulation");
        check(seven_forecast(7,24,0,{}).direct==0&&
              seven_forecast(7,24,0,{{96,.5}}).progress>seven_forecast(7,24,0,{}).progress,
              "intermediate value for a complementary third parent");
        std::vector<SevenSource> group={{"1",58,0,1,false},{"2",69,1,1,true},{"3",4,0,2,true}};
        const auto held=seven_reserve(group,[](auto&,auto&){return .14;});
        check(held==std::set<std::string>{"1","2"},"reserve both future parents without reusing a mate");
        check(!prefs.outcross_all7&&!policy_from_json({{"selection",{{"all7",true},{"outcross_all7",true}}}}).outcross_all7,
              "outcross is optional and requires both routes");
        auto wash=policy_from_json({{"selection",{{"all7",true},{"protect_all7_routes",true},
            {"plan_all7_routes",true},{"outcross_all7",true}}}});
        check(wash.outcross_all7&&has_seven_founder(h),"post seven phase");
        auto partial=h;
        for(auto& c:partial.cats)c.base_stats[0]=6;
        partial.cats[0].base_stats[0]=7;partial.cats[0].stray=true;
        check(!has_seven_founder(partial),"visitor cannot activate outcross");
        group={{"founder",127,0,2,true},{"close",127,1,2,true},{"external",7,1,2,true}};
        auto kin=[](const std::string& a,const std::string& b){return a=="close"||b=="close"?.25:0.;};
        check(seven_reserve(group,kin).contains("close")&&seven_reserve(group,kin,true).contains("external"),
              "switch from same-line expansion to unrelated donor");
        check(outcross_weight(.124)>outcross_weight(.125)&&outcross_weight(.25)>outcross_weight(.5),
              "low kinship boundary and high-risk fallback");
        check(!wash.dual_all7&&!policy_from_json({{"selection",{{"dual_all7",true}}}}).dual_all7,
              "lineages opt in only");
        json target={{"selection",{{"all7",true},{"protect_all7_routes",true},{"plan_all7_routes",true},
                     {"outcross_all7",true},{"dual_all7",true},{"lineage_target",14}}}};
        check(policy_from_json(target).lineage_target==14&&wash.lineage_target==0,"resource goal is explicit");
        target["selection"]["squad_first"]=true;
        auto staged=policy_from_json(target);
        check(staged.squad_first&&!wash.squad_first,"squad milestone opt-in");
        House history;
        check(!maintain_lines(staged,history),"no unobserved milestone");
        history.squad_seen=true;
        check(maintain_lines(staged,history),"keep maintenance active after team leaves");
        staged.lineage_target=0;
        check(!maintain_lines(staged,history),"no resource target disables maintenance");
        target["selection"]["lineage_target"]=-1;
        rejects([&]{policy_from_json(target);},"invalid resource goal");
        check(lineage_pressure(0,20,0,20)==0&&lineage_pressure(14,14,40,14)==0&&
              lineage_pressure(14,17,100,17)==1&&lineage_pressure(14,19,100,19)==2&&
              lineage_pressure(14,14,13,14)==2,"resource pressure and opt-out");
        group={{"A",127,0,2,true},{"B",127,1,2,true},{"C",126,0,2,true},{"D",126,1,2,true},
               {"E",124,0,2,true},{"F",124,1,2,true}};
        auto related=[](const std::string& a,const std::string& b){
            if(a>="E"||b>="E")return 0.;
            return (a<="B")==(b<="B")?0.:.25;
        };
        auto lines=seven_lines(group,related);
        check(lines.size()==2&&seven_reserve(group,related,true,true)==std::set<std::string>{"A","B","E","F"},
              "prefer unrelated future offspring over related high masks");
        check(seven_lines(group,[](auto&,auto&){return 1.;}).empty(),"missing kinship cannot seed two lines");
        group.clear();
        for(int i=1;i<=5;++i)group.push_back({std::to_string(i),127,0,i,true,true,i==5});
        check(seven_reserve(group,related,true,true)==std::set<std::string>{"1","2","3","5"},
              "prefer low COI when protecting the four-cat squad");
        group={{"A",127,0,2,true},{"B",127,1,2,true},{"C",127,0,3,true},{"D",127,1,3,true},
               {"E",63,0,1,true,true,true},{"F",31,0,1,true,true,true}};
        auto unrelated=[](auto&,auto&){return 0.;};
        const auto old=seven_reserve(group,unrelated,true,true);
        const auto extra=seven_reserve(group,unrelated,true,true,true);
        check(old.size()==4&&extra.size()==5&&extra.contains("E")&&!extra.contains("F"),
              "one low-COI complementary replacement only");
        check(seven_reserve(group,unrelated,true,true,true,14).size()==6,"reserve two replacement candidates after squad");
        check(!seven_reserve(group,[](auto&,auto&){return .125;},true,true,true).contains("E"),
              "no replacement when all potential mates are close");
        std::set<std::string> roster;
        group.push_back({"young",127,1,1,true,true,true});
        group.push_back({"retired",127,0,5,true,false,true});
        group.push_back({"injured",127,0,2,false,true,true});
        auto stock=seven_reserve(group,unrelated,true,true,true,14,&roster);
        check(roster==std::set<std::string>{"A","B","C","D"}&&stock.contains("young"),
              "maturing kitten does not displace a fit adult");
        seven_reserve(group,unrelated,true,true,true,4,&roster);
        check(roster.empty(),"no extra quota in a population emergency");
        target["selection"]["lineage_target"]=14;
        target["selection"]["sustain_squad"]=true;
        const auto continuing=policy_from_json(target);
        check(continuing.sustain_squad,"roster opt in");
        House replacements;
        Cat available;
        available.alive=true;available.managed=true;available.room_id="A";
        replacements.cats.assign(8,available);
        check(need_squad_replacements(replacements,continuing,4),"four adults plus four potential replacements");
        replacements.cats.push_back(available);
        check(!need_squad_replacements(replacements,continuing,4),"no redundant floor above capacity");
        replacements.cats.back().locked=true;
        check(need_squad_replacements(replacements,continuing,4),"locked replacement cannot satisfy floor");
        replacements.cats.resize(20,replacements.cats.back());
        check(!need_squad_replacements(replacements,continuing,4),"do not add replacement pressure in overcrowding");
        target["selection"]["squad_first"]=false;
        check(!policy_from_json(target).sustain_squad,"roster requires squad first");
    }
    auto report=plan_rooms(h,p,rules(),s);
    check(report["status"]=="offline_feasible","feasible full rooms");
    check(report["greedy"]["matched_pairs"].size()==2,"greedy swap finds two pairs");
    check(report["annealed"]["feasible"]==true,"SA hard constraints");
    check(report["action_preview"]["preview_only"]==true,"always offline");
    check(report["action_preview"]["sequence_feasible"]==false,"full-room cycles not directly executable");
    auto again=plan_rooms(h,p,rules(),s);
    check(again["annealed"]==report["annealed"],"fixed-seed repeatability");
    check(report["annealed"]["score"].get<std::array<double,4>>()>=report["greedy"]["score"].get<std::array<double,4>>(),"historical best >= greedy");
    std::set<std::string> used;
    for(const auto& pair:report["annealed"]["matched_pairs"]) {
        check(used.insert(pair["parent_a"]).second,"no duplicate parent a");check(used.insert(pair["parent_b"]).second,"no duplicate parent b");
    }
    // Independent exhaustive oracle: all 16 assignments of two males/two females.
    std::array<double,4> optimum{-1e9,0,0,0};
    for(unsigned mask=0;mask<16;++mask) {
        unsigned males[2]{},females[2]{},moves=0;
        for(unsigned i=0;i<4;++i) {const unsigned room=(mask>>i)&1; (i<2?males[room]:females[room])++;if(room!=(i<2?0u:1u)) ++moves;}
        if(males[0]+females[0]!=2||males[1]+females[1]!=2) continue;
        const unsigned pairs=std::min(males[0],females[0])+std::min(males[1],females[1]);
        const std::array<double,4> score{pairs?0.:-1.,static_cast<double>(pairs),pairs/1.02,static_cast<double>(pairs)-moves};
        if(score>optimum) optimum=score;
    }
    const auto actual=report["annealed"]["score"].get<std::array<double,4>>();
    for(unsigned i=0;i<4;++i) check(std::abs(actual[i]-optimum[i])<1e-9,"tiny exhaustive optimum");
    check(report["annealed"]["score"][0]==0,"tiny optimum has no recovery deficit");
    check(report["annealed"]["moves"]==2,"tiny optimum uses minimal two moves");
    {
        auto residents=h;
        auto weighted=s;
        weighted.iterations=0;
        for(const auto& r:s.rooms) weighted.competition[r.id]={1.,0.,2};
        for(auto& a:residents.cats) {
            a.fertility=1.;
            for(const auto& b:residents.cats) if(a.id!=b.id) {
                a.compatibility[b.id]=a.sex==Sex::male?.5:1.;
                weighted.kinship[a.id][b.id]=0.;
            }
        }
        const auto scored=plan_rooms(residents,p,rules(),weighted);
        check(scored["greedy"]["opportunity_mass"]==1.,"two asymmetric pairs each pass at half weight");
        auto replay=residents;
        for(const auto& assignment:scored["greedy"]["assignment"])
            for(auto& cat:replay.cats) if(cat.id==assignment.at("cat_id").get<std::string>()) cat.room_id=assignment["room_id"];
        const auto fresh=plan_rooms(replay,p,rules(),weighted);
        check(fresh["original"]["matched_pairs"]==scored["greedy"]["matched_pairs"]&&
              fresh["original"]["opportunity_mass"]==scored["greedy"]["opportunity_mass"],
              "same-size swaps must refresh competition just like a fresh search");
        weighted.search_move_budget=1;
        check(plan_rooms(residents,p,rules(),weighted)["greedy"]["moves"]==0,"one move cannot complete a swap");
        weighted.search_move_budget=2;
        check(plan_rooms(residents,p,rules(),weighted)["greedy"]["moves"]==2,"budget permits a two-cat swap");
        {
            // Two independent crosses start in four different rooms. One
            // two-cat proposal can serve only one of the two profiles.
            auto two=weighted;
            auto herd=residents;
            auto goals=policy();
            goals.profiles[0].id="first";
            goals.profiles.push_back(goals.profiles.front());
            goals.profiles[1].id="second";
            for(int i=0;i<2;++i){
                auto& goal=goals.profiles[i];
                goal.allowed[0]={"head:"+std::to_string(i+1)};
                goal.allowed[1]={"body:"+std::to_string(i+1)};
                herd.cats[i].parts[0]={{*goal.allowed[0].begin(),1.}};
                herd.cats[i+2].parts[0]={{"head:9",1.}};
                herd.cats[i+2].parts[1]={{*goal.allowed[1].begin(),1.}};
                herd.cats[i].parts[1]={{"body:9",1.}};
                herd.cats[i].room_id=two.rooms[i].id;
                auto extra=two.rooms[i];
                extra.id=i?"D":"C";
                herd.cats[i+2].room_id=extra.id;
                two.rooms.push_back(extra);
                two.competition[extra.id]={1.,0.,1};
            }
            two.greedy_passes=1;two.adaptive_rooms=true;
            for(int order=0;order<2;++order){
                const auto dual=plan_rooms(herd,goals,rules(),two);
                const auto& plan=dual.at("annealed");
                std::set<std::string> served;
                for(const auto& pair:plan.at("matched_pairs"))if(!pair.at("allocated_profile").is_null()){
                    served.insert(pair.at("allocated_profile").get<std::string>());
                    check(pair.at("allocated_target_lower")>0.,"allocated pair supports its own target");
                }
                check(dual.at("original").at("unfilled_pair_slots")==2&&plan.at("unfilled_pair_slots")==0&&
                    served.size()==2&&plan.at("moves")==2,"independent targets need separate coverage passes");
                std::reverse(goals.profiles.begin(),goals.profiles.end());
            }
            auto crowded=two;
            crowded.greedy_passes=0;
            crowded.rooms[0].capacity=4;
            crowded.rooms[0].pair_capacity=2;
            crowded.separate_mutations=true;
            for(auto& c:herd.cats)c.room_id="A";
            const auto split=plan_rooms(herd,goals,rules(),crowded);
            check(split.at("mutation_rooms").at("after")==2&&split.at("annealed").at("moves")==2&&
                split.at("action_preview").at("sequence_feasible")==true,"manual split honors both targets");
            crowded.search_move_budget=1;
            check(plan_rooms(herd,goals,rules(),crowded).at("mutation_rooms").at("changed")==false,"no half pair");
            for(int i=0;i<4;++i)herd.cats[i].room_id=two.rooms[i].id;
            two.search_move_budget=1;
            check(plan_rooms(herd,goals,rules(),two).at("annealed").at("unfilled_pair_slots")==1,
                "preserve movement cap and report missing pair");
        }
        weighted.competition["B"].comfort=0.;
        check(plan_rooms(residents,p,rules(),weighted)["greedy"]["opportunity_mass"]==.5,
              "no contribution from zero comfort");
        residents.cats.front().compatibility.clear();
        rejects([&]{plan_rooms(residents,p,rules(),weighted);},"missing directional inputs rejected");
    }
    {
        auto care=house();auto rooms=settings();auto unlisted=policy();
        unlisted.profiles.front().allowed[0]={"head:9"};
        rooms.rooms[0].safe=false;rooms.rooms[0].role="fight";rooms.rooms[0].breeding=false;
        care.cats[0].injured=true;care.cats[1].kitten=true;
        auto transfer=plan_rooms(care,unlisted,rules(),rooms);
        for(const auto& row:transfer.at("annealed").at("assignment"))
            if(row.at("cat_id")=="a"||row.at("cat_id")=="b")
                check(row.at("room_id")=="B"&&row.at("protected")==true,"injured and juvenile residents need safe rooms");
        care.cats[2].injured=true;
        check(plan_rooms(care,unlisted,rules(),rooms).at("capacity_diagnostics").at("safe_slot_shortfall")==1,
              "report insufficient recovery capacity");
        care.cats[0].injured=false;
        check(plan_rooms(care,unlisted,rules(),rooms).at("annealed").at("feasible")==true,"healed resident releases slot");
        rooms.rooms[0].role="manual";care.cats[0].injured=true;
        check(plan_rooms(care,unlisted,rules(),rooms).at("annealed").at("moves")==0,"do not relocate manual residents for care");
    }
    auto sa_only=settings();sa_only.greedy_passes=0;auto escaped=plan_rooms(h,p,rules(),sa_only);
    check(escaped["greedy"]["matched_pairs"].empty()&&escaped["annealed"]["matched_pairs"].size()==2,"SA independently improves a separated warm start");
    h.cats[0].locked=true;report=plan_rooms(h,p,rules(),s);
    for(const auto& a:report["annealed"]["assignment"]) if(a["cat_id"]=="a") check(a["room_id"]=="A","manual lock stays");
    s.rooms[0].safe=false;report=plan_rooms(h,p,rules(),s);check(report["status"]=="infeasible","locked protected cat in unsafe room is infeasible");
    const auto& capacity=report.at("capacity_diagnostics");
    check(capacity.at("protected_fixed_in_unsafe_rooms").size()==1 &&
        capacity.at("protected_fixed_in_unsafe_rooms").front().at("cat_id")=="a" &&
        capacity.at("movable_protected_count")==3 && capacity.at("safe_slots_after_fixed_occupancy")==2 &&
        capacity.at("safe_slot_shortfall")==1,"Fixed unsafe cats and movable stock deficits are counted separately");
    s=settings();s.rooms[1].capacity=1;report=plan_rooms(h,p,rules(),s);check(report["status"]=="infeasible","insufficient capacity");
    h=house();for(auto& c:h.cats) {c.sex=Sex::unknown;c.breeding_type=BreedingType::unknown;}
    report=plan_rooms(h,p,rules(),settings());check(report["annealed"]["matched_pairs"].empty(),"unknown sex not paired");
    check(report["annealed"]["moves"]==0,"unknown model preserves layout");
    p.profiles.push_back(p.profiles[0]);p.profiles[1].id="overlap";
    h=house();report=plan_rooms(h,p,rules(),settings());check(report["annealed"]["matched_pairs"].size()==2,"overlapping profiles cannot duplicate pairs");
    p.profiles[0].minimum_breeders=0;report=plan_rooms(h,p,rules(),settings());
    check(report["annealed"]["score"][0]==0,"zero quota cannot consume another Profile recovery slot");
    h.cats.push_back(cat("stray",Sex::female,"A"));h.cats.back().stray=true;
    report=plan_rooms(h,p,rules(),settings());check(report["annealed"]["assignment"].size()==4,"strays excluded from stock assignment");
    h=house();h.cats[0].fertility=0.;report=plan_rooms(h,policy(),rules(),settings());
    for(const auto& pair:report["annealed"]["matched_pairs"]) check(pair["parent_a"]!="a"&&pair["parent_b"]!="a","zero fertility excluded");
    h=house();auto dead=cat("dead",Sex::male,"A");dead.alive=false;h.cats.push_back(dead);
    report=plan_rooms(h,policy(),rules(),settings());check(report["status"]=="infeasible","dead occupancy not pre-freed by cleanup preview");
    check(report.at("capacity_diagnostics").at("safe_slot_shortfall")==1,"Dead occupants consume real safe slots");
    s=settings();s.rooms[1].capacity=3;report=plan_rooms(h,policy(),rules(),s);check(report["greedy"]["population"]["A"]<=2,"fixed dead occupancy included in repair");
    for(unsigned seed=0;seed<12;++seed) {
        s=settings();s.seed=seed;s.iterations=160;
        auto seeded=plan_rooms(house(),policy(),rules(),s);
        check(seeded["annealed"]["feasible"]==true,"hard constraints across seeds");
        check(seeded["annealed"]["score"].get<std::array<double,4>>()>=seeded["greedy"]["score"].get<std::array<double,4>>(),"historical best across seeds");
    }
}
void execution() {
    auto p=action_plan();Mock mock;auto outcome=execute_plan(mock,p,policy());
    check(outcome["success"]==true&&mock.calls==2,"multi-action version advances");
    mock=Mock{};p.preview_only=true;check(execute_plan(mock,p,policy())["success"]==false&&mock.calls==0,"preview never writes");p.preview_only=false;
    mock=Mock{};mock.fail=true;check(execute_plan(mock,p,policy())["success"]==false&&mock.calls==1,"failure stops dependencies");
    mock=Mock{};mock.bad_transition=true;check(execute_plan(mock,p,policy())["success"]==false&&mock.calls==1,"unexpected transition stops");
    mock=Mock{};mock.state.version="stale";check(execute_plan(mock,p,policy())["success"]==false&&mock.calls==0,"stale version rejected");
    mock=Mock{};mock.state.executable_sha256="new";check(execute_plan(mock,p,policy())["success"]==false&&mock.calls==0,"fingerprint rejected");
    mock=Mock{};mock.state.cats[0].room_id="changed";check(execute_plan(mock,p,policy())["success"]==false&&mock.calls==0,"source precondition rejected");
    mock=Mock{};mock.state.cats[2].locked=true;check(execute_plan(mock,p,policy())["success"]==false&&mock.calls==0,"later known protection preflight before first write");
    p.actions[1].subject_id="a";check(validate_action_plan(p)["valid"]==false,"conflicting subjects");p=action_plan();p.actions[0].depends_on={"2"};
    check(validate_action_plan(p)["valid"]==false,"forward dependency rejected");
    p=action_plan();p.actions[1].kind=ActionKind::trash_dead_cat;mock=Mock{};mock.unsupported=true;
    check(execute_plan(mock,p,policy())["success"]==false&&mock.calls==0,"all capabilities preflight");
    check(plan_cleanup(house()).preview_only,"cleanup always preview by default");
    auto mixed=action_plan();
    mixed.actions={{"cat",ActionKind::trash_dead_cat,"1",{},{},"A"},{"pickup",ActionKind::clean_poop,"1",{},{},"A"}};
    check(validate_action_plan(mixed).at("valid")==true,"Cat and furniture ID namespaces are independent");
    mixed.actions.push_back({"again",ActionKind::clean_poop,"1",{},{},"A"});
    check(validate_action_plan(mixed).at("valid")==false,"Duplicate pickup still rejected");
    auto dirty=house();dirty.poop_pickups={{"pickup-1",{"A",false}},{"pickup-locked",{"B",true}},{"pickup-unplaced",{"",false}}};
    auto cleanup=plan_cleanup(dirty,false,{},true);
    check(cleanup.actions.size()==1&&cleanup.actions[0].kind==ActionKind::clean_poop&&
        cleanup.actions[0].subject_id=="pickup-1"&&cleanup.actions[0].source_room=="A","cleanup previews only identified, placed, unlocked poop pickups");
    Mock pickup_mock;pickup_mock.state=dirty;pickup_mock.state.live=true;pickup_mock.state.planning_ready=false;pickup_mock.m1_cleanup=true;
    ActionPlan pickup_plan{dirty.save_id,dirty.version,dirty.day,false,{{"poop:pickup-1",ActionKind::clean_poop,"pickup-1",{}, {},"A"}}};
    pickup_plan.game_build_id=dirty.game_build_id;pickup_plan.executable_sha256=dirty.executable_sha256;
    check(execute_plan(pickup_mock,pickup_plan,policy())["success"]==true&&pickup_mock.calls==1&&
        !pickup_mock.state.poop_pickups.contains("pickup-1"),"coordinator verifies pickup identity removal through a fresh state");
    pickup_mock=Mock{};pickup_mock.state=dirty;pickup_mock.state.live=true;pickup_mock.state.planning_ready=false;pickup_mock.m1_cleanup=true;
    pickup_plan.actions[0].source_room="B";
    check(execute_plan(pickup_mock,pickup_plan,policy())["success"]==false&&pickup_mock.calls==0,
        "coordinator rejects a pickup whose observed room changed");
    pickup_mock=Mock{};pickup_mock.state=dirty;pickup_mock.state.live=true;pickup_mock.state.planning_ready=false;
    pickup_plan.actions[0].source_room="A";
    check(execute_plan(pickup_mock,pickup_plan,policy())["success"]==false&&pickup_mock.calls==0,
        "M1 cleanup capability is opt-in and cannot be inferred from the plan");
    pickup_mock.m1_cleanup=true;
    check(execute_plan(pickup_mock,action_plan(),policy())["success"]==false&&pickup_mock.calls==0,
        "M1 cleanup capability cannot authorize a move");
    pickup_mock.state.cats[0].alive=false;
    auto dead=plan_cleanup(pickup_mock.state);
    check(dead.actions.size()==1&&dead.actions[0].source_room=="A","dead cleanup binds original room");
    dead.preview_only=false;
    pickup_mock.state.cats[0].room_id="B";
    check(execute_plan(pickup_mock,dead,policy())["success"]==false&&pickup_mock.calls==0,
        "dead cat moved to another room after preview");
    json pickup_snapshot={{"day",1},{"cats",json::array()},{"furniture",json::array({
        {{"instance_id","pickup"},{"type_id","poop"},{"room_id","A"},{"locked",false}},
        {{"instance_id","locked"},{"type_id","poop"},{"room_id","A"},{"locked",true}},
        {{"instance_id","unknown-lock"},{"type_id","poop"},{"room_id","A"}},
        {{"instance_id","unplaced"},{"type_id","poop"},{"room_id",""},{"locked",false}}})}};
    auto parsed_pickups=house_from_json(pickup_snapshot);
    check(parsed_pickups.poop_pickups.size()==4&&parsed_pickups.poop_pickups.at("pickup").room_id=="A"&&
        parsed_pickups.poop_pickups.at("unknown-lock").locked,"domain preserves stable pickup identity and treats missing protection as locked");
    pickup_snapshot["furniture"][1]["instance_id"]="pickup";
    rejects([&]{house_from_json(pickup_snapshot);},"duplicate poop pickup IDs rejected");
    p=action_plan();p.manual_reviewed_moves=true;mock=Mock{};mock.state.planning_ready=false;
    check(execute_plan(mock,p,policy())["success"]==false&&!mock.calls,"external manual flag cannot bypass adapter readiness");
    mock.reviewed=true;
    check(execute_plan(mock,p,policy())["success"]==true&&mock.calls==2,"explicit reviewed native capability remains separate from automatic readiness");
}
void tasks() {
    auto h=house();auto p=policy();json ledger={{"schema_version",1},{"save_id",h.save_id},{"tasks",json::array({
        {{"id","t"},{"stage","donor_cross"},{"profile_id","p"},{"participants",{"a","c"}},{"observed_ids",{"missing","b"}}}})}};
    auto result=update_tasks(h,p,ledger);check(result["tasks"][0]["stage"]=="donor_cross","forecast/unrelated residents not task progress");
    h.day=3;h.pedigree[1].parent_a="a";h.pedigree[1].confirmed_founder=false;
    result=update_tasks(h,p,result);check(result["tasks"][0]["stage"]=="complete","actual offspring and stock complete task");
    check(update_tasks(h,p,result)==result,"repeated observation idempotent");
    check(task_protection(ledger).contains("a"),"active donor protected");check(task_protection(result).empty(),"completion releases task protection");
    auto chain=ledger;h=house();p=policy();p.profiles[0].allowed[1]={"body:1"};p.profiles[0].minimum_carriers=10;
    h.pedigree[1].parent_a="a";h.pedigree[1].confirmed_founder=false;
    chain=update_tasks(h,p,chain);check(chain["tasks"][0]["stage"]=="intermediate","partial actual offspring begins intermediate stage");
    check(task_protection(chain).contains("b"),"intermediate protected across days");
    ++h.day;h.pedigree[3].parent_a="b";h.pedigree[3].confirmed_founder=false;chain["tasks"][0]["observed_ids"]={"d"};
    chain=update_tasks(h,p,chain);check(chain["tasks"][0]["stage"]=="backcross","second actual generation advances backcross");
    ++h.day;auto offspring=cat("child",Sex::male,"B");offspring.parts[1]={{"body:1",1.}};h.cats.push_back(offspring);h.pedigree.push_back({"child","d",{},false});
    chain["tasks"][0]["observed_ids"]={"child"};chain=update_tasks(h,p,chain);
    check(chain["tasks"][0]["stage"]=="expansion","graduate offspring starts expansion until stock restored");
    --h.day;rejects([&]{update_tasks(h,p,chain);},"future task observation rejected");h=house();p=policy();
    ledger["save_id"]="other";rejects([&]{update_tasks(h,p,ledger);},"task scope mismatch");
    json journal={{"schema_version",1},{"save_id",h.save_id},{"runs",json::array()}};
    check(scheduler_status(h,journal,false)["may_plan"]==true,"fresh day eligible");
    rejects([&]{record_execution(h,journal,"r",{{"preview_only",true}});},"preview cannot mark daily complete");
    h.live=true;h.planning_ready=true;auto recorded=record_execution(h,journal,"r",{{"preview_only",false},{"success",true},{"results",json::array()}});
    check(scheduler_status(h,recorded,false)["may_plan"]==false,"daily success deduplicated");
    check(scheduler_status(h,recorded,true)["may_plan"]==true,"manual replan allowed");
    check(record_execution(h,recorded,"r",{{"preview_only",false},{"results",json::array()}})==recorded,"run idempotent");
    auto failed=record_execution(h,journal,"failed",{{"preview_only",false},{"success",false},{"results",json::array()}});
    check(scheduler_status(h,failed,false)["may_plan"]==true,"failed day remains retryable");
}
void selection() {
    check(!select_births({},settings().rooms).known,"unknown selector not unlimited");
    std::vector<BirthCandidate> candidates{{"one","A","twins",{},{{"target",true}}},{"two","A","twins",{},{{"target",false}}}};
    auto r=select_births(candidates,settings().rooms,[](const auto& c,const auto& rooms){
        return BirthSelection{c.size()==2&&rooms.size()==2,{"two"},"synthetic scenario only"};
    });check(r.known&&r.retained_ids==std::vector<std::string>{"two"},"selector receives whole joint competitors");
    rejects([&]{select_births(candidates,{},[](const auto&,const auto&){return BirthSelection{true,{"absent"},"test"};});},"selector unknown IDs rejected");
    rejects([&]{select_births(candidates,{},[](const auto&,const auto&){return BirthSelection{true,{"one"},{}};});},"selector evidence required");
    RuleSet beta;
    beta.game_build_id="27136843";
    beta.executable_sha256="64579ad5c1c8759867edeff7bbfc7b482245db71260917c05c938e88fe3cc8b0";
    auto rooms=settings().rooms;
    for(auto& room:rooms) {room.exemption="limited";room.evidence="synthetic known room state";}
    candidates.clear();std::vector<std::string> order;
    for(int i=0;i<7;++i) {
        BirthCandidate candidate{std::to_string(i),i==0||i==6?"B":"A","twins",{},{{"target",i==5}}};
        candidate.base_stats.fill(7-i);order.push_back(candidate.id);candidates.push_back(candidate);
    }
    auto selected=select_births_27136843(candidates,rooms,beta,order);
    check(selected.known&&selected.retained_ids==std::vector<std::string>({"0","1","2","3","4"}),"global best five includes non-target competition");
    rooms[1].exemption="exempt";
    selected=select_births_27136843(candidates,rooms,beta,order);
    check(selected.retained_ids==std::vector<std::string>({"0","1","2","3","4","6"}),"exempt high candidate still occupies global rank; no limited-room backfill");
    rooms[0].exemption="exempt";
    check(select_births_27136843(candidates,rooms,beta,order).retained_ids.size()==7,"all exempt retains complete candidate sample");
    rooms[0].exemption="limited";rooms[1].exemption="unknown";
    check(!select_births_27136843(candidates,rooms,beta,order).known,"unknown tail exemption cannot be unlimited");
    candidates.pop_back();order.pop_back();
    check(select_births_27136843(candidates,rooms,beta,order).known,"unknown room wholly within guaranteed first five does not change selection");
    for(auto& candidate:candidates) candidate.base_stats.fill(7);
    std::reverse(order.begin(),order.end());rooms[1].exemption="limited";
    selected=select_births_27136843(candidates,rooms,beta,order);
    check(selected.retained_ids==std::vector<std::string>({"5","4","3","2","1"}),"equal stats preserve supplied shuffle order; twins take individual slots");
    candidates[0].base_stats.fill(0);candidates[0].base_stats[0]=INT_MAX;candidates[0].base_stats[1]=1;
    check(select_births_27136843(candidates,rooms,beta,order).retained_ids==selected.retained_ids,"native signed wrapping sum is defined without overflow");
    order.back()=order.front();
    rejects([&]{select_births_27136843(candidates,rooms,beta,order);},"tie permutation must be bijective");
    order.pop_back();
    rejects([&]{select_births_27136843(candidates,rooms,beta,order);},"missing joint competitor rejected");
    beta.game_build_id="25143593";
    rejects([&]{select_births_27136843(candidates,rooms,beta,order);},"birth selector cannot relabel an old build");

    beta.game_build_id="27215874";
    rejects([&]{select_births_27215874(candidates,rooms,beta,order,{});},"new selector requires the new executable hash");
    beta.executable_sha256="2817c169ed2ff2e35a87a2ad010d45b0a163fe1bedf3a6b0bb9f4eadb6fef2c5";
    candidates.clear();order.clear();
    for(int i=0;i<9;++i) {
        BirthCandidate candidate{std::to_string(i),i==0||i==5?"B":"A","twins",{},{}};
        candidate.base_stats.fill(9-i);
        if(i>=3) candidate.native_inbreeding_coefficient=i>=6?.125:.25;
        order.push_back(candidate.id);candidates.push_back(candidate);
    }
    const std::vector<std::string> coi_shuffle{"5","7","6","8","4","3"};
    selected=select_births_27215874(candidates,rooms,beta,order,coi_shuffle);
    check(selected.known&&selected.retained_ids==std::vector<std::string>({"0","1","2","7","6"}),
        "new selector reserves three stats places and uses an independent COI tie order for the other two");
    rooms[1].exemption="exempt";
    check(select_births_27215874(candidates,rooms,beta,order,coi_shuffle).retained_ids==
        std::vector<std::string>({"0","1","2","7","6","5"}),"bottlecap applies after both reserved groups");
    rooms[1].exemption="unknown";
    check(!select_births_27215874(candidates,rooms,beta,order,coi_shuffle).known,"unknown unreserved room remains unresolved");
    candidates[5].native_inbreeding_coefficient.reset();
    check(!select_births_27215874(candidates,rooms,beta,order,coi_shuffle).known,"missing native COI cannot participate in second rank");
    auto wrong_shuffle=coi_shuffle;wrong_shuffle.back()="0";
    rejects([&]{select_births_27215874(candidates,rooms,beta,order,wrong_shuffle);},"COI shuffle cannot include a stats winner");
    candidates.resize(3);order.resize(3);
    check(select_births_27215874(candidates,rooms,beta,order,{}).retained_ids==order,
        "three candidates use only the first pass");
}
void joint_mc() {
    RuleSet beta;beta.game_build_id="27136843";beta.executable_sha256="64579ad5c1c8759867edeff7bbfc7b482245db71260917c05c938e88fe3cc8b0";
    json snapshot={{"game_build_id",beta.game_build_id},{"source",{{"executable_sha256",beta.executable_sha256}}},
        {"snapshot_kind","live_house"},{"complete",true},{"save_id","joint.sav"},{"day",1},{"native_breeding_inputs",{{"complete",true}}},
        {"cats",json::array()},{"rooms",json::array()},{"pedigree",json::array()}};
    for(unsigned room=0;room<6;++room) {
        const auto room_id="R"+std::to_string(room);
        snapshot["rooms"].push_back({{"id",room_id},{"resident_count",2},
            {"native_birth_rules",{{"kinship_aversion_effect_enum",0x27},{"kinship_aversion",0.},{"comfort_multiplier",1.},
                {"prevent_kittens",false},{"allow_gay_kittens",false},{"remove_kitten_limit",false}}},
            {"native_inheritance_rules",{{"schema",1},{"suppress_new_disorder",false},
                {"parameters_at_zero_coi",std::array<double,17>{.2,.02,.05,.15,.15,.02,1.,1.,0.,1.,1.,0.,1.,1.,0.,0.,0.}}}}});
        for(unsigned sex=0;sex<2;++sex) {
            const auto id=std::to_string(room*2+sex+1);
            json parts=json::array();
            for(const auto* slot:{"head","body","tail","mouth","fur","arm_left","arm_right","leg_left","leg_right","eye_left","eye_right","brow_left","brow_right","ear_left","ear_right"})
                parts.push_back({{"slot",slot},{"part_id",room==0?1:2},{"birth_defect",false}});
            snapshot["cats"].push_back({{"id",id},{"room_id",room_id},{"alive",true},{"breeding_eligible",true},
                {"sex_code",sex},{"sex",sex==0?"male":"female"},{"breeding_type","ordinary"},
                {"fertility",1.},{"base_stats",std::array<int,7>{room==0?1:7,7,7,7,7,7,7}},
                {"physical_parts",parts},{"active_skill_slots",{"None","None","None","None"}},
                {"passive_slots",json::array({{{"id","None"},{"tier",0}},{{"id","None"},{"tier",0}}})},
                {"native_has_class_active",false},{"native_has_class_passive",false},
                {"compatibility",json::object()},{"native_pair_kinship",json::object()}});
        }
    }
    for(auto& a:snapshot["cats"])for(const auto& b:snapshot["cats"])if(a["id"]!=b["id"]) {
        a["compatibility"][b["id"].get<std::string>()]=1.;a["native_pair_kinship"][b["id"].get<std::string>()]=0.;
    }
    Policy target;target.all7=true;Profile p;p.id="target";p.allowed[0]={"head:1"};target.profiles.push_back(p);
    auto measurement_policy = target;
    measurement_policy.valuable_skills = {"TargetActive"};
    auto native_offspring = snapshot["cats"][0];
    native_offspring["active_skill_slots"][0] = "TargetActive";
    native_offspring["native_inbreeding_coefficient"] = .125;
    auto native_candidates = json::array({{{"id","newborn"}, {"parents",{{"parent_a","1"},{"parent_b","2"}}},
        {"base_stats",native_offspring.at("base_stats")}, {"native_genetic_output",native_offspring}}});
    const auto score = measure_beta_retained_sample(house_from_json(snapshot), measurement_policy,
        native_candidates, {"newborn"});
    const auto& native_metrics = score.at("metrics");
    check(score.at("policy_ids")==json::array({"newborn"})&&score.at("all7_ids").empty()&&
          score.at("profile_ids").at("target").at("lower")==json::array({"newborn"}),
          "retained IDs distinguish profile and stat targets");
    {
        auto side=measurement_policy;
        side.profiles.front().allowed[5]={"arms:1"};
        auto asymmetric=native_candidates;
        for(auto& part:asymmetric[0]["native_genetic_output"]["physical_parts"])
            if(part["slot"]=="arm_right")part["part_id"]=2;
        const auto observed=measure_beta_retained_sample(house_from_json(snapshot),side,asymmetric,{"newborn"});
        const auto& ids=observed.at("profile_ids").at("target");
        check(ids["lower"].empty()&&ids["upper"]==json::array({"newborn"}),"one-sided native hit is possible only");
    }
    check(native_metrics["distinct_retained_profile_candidates"]["lower"]==1. &&
          native_metrics["retained_target_skill_candidates"]["lower"]==1. &&
          native_metrics["negative_native_coi_risk"]["lower"]==-.125 &&
          native_metrics["retained_all7"]["upper"]==0.,
          "Native sort-time measures use the retained cat's parts, skills, COI and base stats");
    native_candidates[0]["native_genetic_output"].erase("active_skill_slots");
    check(measure_beta_retained_sample(house_from_json(snapshot), measurement_policy, native_candidates, {"newborn"}).is_null(),
          "Missing native skill evidence cannot become a zero outcome");
    json layouts={{"original",json::array()},{"same_reversed",json::array()}};
    for(auto it=snapshot["cats"].rbegin();it!=snapshot["cats"].rend();++it)layouts["same_reversed"].push_back({{"cat_id",it->at("id")},{"room_id",it->at("room_id")}});
    auto report=compare_beta_layouts(snapshot,target,beta,layouts,64,19);
    const auto blocks=compare_beta_layouts(snapshot,target,beta,layouts,64,19,nullptr,{14,.01});
    const auto& windows=blocks.at("layouts").at("original").at("coverage");
    check(windows.at("7").at("windows")==9&&windows.at("14").at("windows")==4,
        "only complete non-overlapping weeks and fortnights");
    check(windows.at("14").at("goals")==2&&windows.at("14").at("distinct_goals").at("lower").at("mean")>=1.,
        "all-seven is one window goal even with repeated hits");
    check(blocks.at("paired_differences")[0].at("second_minus_first_final_metrics").at("window_goal_coverage").at("upper").at("mean")==0.,
        "identical layouts cancel uncertain window outcomes");
    rejects([&]{compare_beta_layouts(snapshot,target,beta,layouts,27,19,nullptr,{14,0.});},"at least two windows");
    rejects([&]{compare_beta_layouts(snapshot,target,beta,layouts,64,19,nullptr,{7,-1.});},"nonnegative move cost");
    const auto& baseline=report["layouts"]["original"];
    check(baseline["potential_births"]["mean"]==6.,"all six rooms generate their full joint sample");
    auto enhancement_case=snapshot;
    for (unsigned room=1;room<enhancement_case["rooms"].size();++room)
        enhancement_case["rooms"][room]["native_birth_rules"]["prevent_kittens"]=true;
    enhancement_case["rooms"][0]["native_inheritance_rules"]["parameters_at_zero_coi"][0]=1.;
    enhancement_case["cats"][0]["active_skill_slots"][0]="TargetA2";
    for (auto& part : enhancement_case["cats"][0]["physical_parts"]) if (part["slot"]=="head")
        part["native_definition_type"]=3;
    for (auto& part : enhancement_case["cats"][1]["physical_parts"]) if (part["slot"]=="head") {
        part["part_id"]=2;part["native_definition_type"]=3;
    }
    Policy dual_target=target;dual_target.profiles[0].skills={"TargetA"};
    const auto ordinary=compare_beta_layouts(enhancement_case,dual_target,beta,{{"test",json::array()}},64,19);
    auto enhanced_rules=beta;
    enhanced_rules.prefer_target_skills=true;enhanced_rules.target_active_ids={"TargetA"};
    enhanced_rules.protect_parental_target_mutations=true;enhanced_rules.target_mutation_ids[0]={1};
    enhancement_case["birth_enhancements"]=beta_enhancement_settings(enhanced_rules);
    const auto enhanced_comparison=compare_beta_layouts(enhancement_case,dual_target,enhanced_rules,{{"test",json::array()}},64,19);
    const auto& ordinary_summary=ordinary["layouts"]["test"];
    const auto& enhanced_summary=enhanced_comparison["layouts"]["test"];
    check(enhanced_summary["profiles"]["target"]["retained_lower"]["mean"].get<double>()>
        ordinary_summary["profiles"]["target"]["retained_lower"]["mean"].get<double>(),
        "Independent target enhancements improve the observed compound retained result through MC");
    check(enhanced_summary["retained_offspring"]==ordinary_summary["retained_offspring"],
        "Skill and physical protection retain the same number of offspring with unchanged base statistics");
    auto forced_case=enhancement_case;
    forced_case["cats"][0]["passive_slots"]=json::array({{{"id","None"},{"tier",1}},{{"id","Override"},{"tier",1}}});
    forced_case["cats"][1]["passive_slots"]=json::array({{{"id","Copied"},{"tier",1}},{{"id","SkillShare"},{"tier",2}}});
    forced_case["rooms"][0]["native_inheritance_rules"]["parameters_at_zero_coi"][2]=0.;
    auto passive_rules=beta;passive_rules.prefer_target_skills=true;passive_rules.target_passive_ids={"Override"};
    forced_case["birth_enhancements"]=beta_enhancement_settings(passive_rules);
    Policy passive_policy;Profile copied;copied.id="copied";copied.passives={"Copied"};
    Profile replaced;replaced.id="override";replaced.passives={"Override"};passive_policy.profiles={copied,replaced};
    const auto forced_result=[&]{
        return compare_beta_layouts(forced_case,passive_policy,passive_rules,{{"original",json::array()}},8,19)
            .at("layouts").at("original").at("profiles");
    };
    const auto fallback=forced_result();
    check(fallback["copied"]["retained_lower"]["mean"]==1. && fallback["override"]["retained_upper"]["mean"]==0.,
        "Forced SkillShare survives an absent ordinary attempt even with enhancement enabled");
    forced_case["rooms"][0]["native_inheritance_rules"]["parameters_at_zero_coi"][2]=1.;
    const auto replaced_result=forced_result();
    check(replaced_result["override"]["retained_lower"]["mean"]==1. &&
        replaced_result["copied"]["retained_upper"]["mean"]==0.,
        "An enhanced ordinary draw overwrites the forced passive in the native slot");
    check(baseline["birth_events"]["mean"]==6. && baseline["twin_events"]["mean"]==0.,
        "one-candidate events are counted once per pair");
    auto twins=snapshot;
    twins["cats"][0]["fertility"]=2.;
    const auto twin_comparison=compare_beta_layouts(twins,target,beta,{{"twins",json::array()}},8,19);
    const auto& twin_report=twin_comparison["layouts"]["twins"];
    check(twin_report["potential_births"]["mean"]==7. && twin_report["birth_events"]["mean"]==6. &&
        twin_report["twin_events"]["mean"]==1. && twin_report["rooms"]["R0"]["twin_events"]["mean"]==1.,
        "two candidates from one pair count as one birth event and one twin event");
    check(baseline["retained_offspring"]["mean"]==5.,"native selection applies after generating global competitors");
    check(baseline["profiles"]["target"]["retained_lower"]["mean"]==0.,"high-stat non-target candidates displace the low-stat target");
    auto updated = snapshot;
    auto updated_rules = beta;
    updated_rules.game_build_id = "27215874";
    updated_rules.executable_sha256 = "2817c169ed2ff2e35a87a2ad010d45b0a163fe1bedf3a6b0bb9f4eadb6fef2c5";
    updated["game_build_id"] = updated_rules.game_build_id;
    updated["source"]["executable_sha256"] = updated_rules.executable_sha256;
    rejects([&]{compare_beta_layouts(updated,target,updated_rules,layouts,8,19);},
        "new beta rejects missing suppression evidence");
    for (auto& room : updated["rooms"])
        room["native_birth_rules"]["breed_suppression"] = false;
    for (auto& cat : updated["cats"])
        for (auto& [id, value] : cat["native_pair_kinship"].items())
            value = (cat["id"]=="1"&&id=="2")||(cat["id"]=="2"&&id=="1")?.01:.25;
    const auto updated_report = compare_beta_layouts(updated,target,updated_rules,layouts,8,19);
    const auto& updated_original = updated_report["layouts"]["original"];
    check(updated_original["retained_offspring"]["mean"]==5. &&
        updated_original["rooms"]["R0"]["retained_offspring"]["mean"]==1.,
        "the new beta COI pass retains a low-stat outcross that the earlier cap always prunes");
    check(updated_original==updated_report["layouts"]["same_reversed"],
        "both new-birth passes preserve per-event draws across equivalent layouts");
    updated["rooms"][0]["native_birth_rules"].erase("breed_suppression");
    updated["rooms"][0]["effects"]=json::array({{{"id","BreedSuppression"},{"value",1.}}});
    const auto suppressed=compare_beta_layouts(updated,target,updated_rules,layouts,8,19);
    check(suppressed["layouts"]["original"]["potential_births"]["mean"]==5. &&
        suppressed["layouts"]["original"]["rooms"]["R0"]["potential_births"]["mean"]==0.,
        "the suppressor idol prevents candidate generation independently of the kitten cap");
    check(baseline["retained_all7"]["mean"]==5.,"joint base-stat inheritance follows selection");
    double retained_event_mean=0.;for(const auto& event:baseline["retained_parent_events"])retained_event_mean+=event["retained_offspring"]["mean"].get<double>();
    check(retained_event_mean==5.,"sparse retained parental-event moments include the omitted zero samples");
    json route={{"id","recover"},{"profile_id","target"},{"profile_definition",profile_to_json(p)},
        {"initial_parent_a","1"},{"initial_parent_b","2"},
        {"initial_room_id","R0"},{"initial_native_source_order_fixed",true},
        {"generations",json::array({{{"room_id","R0"},{"native_offspring_coi",0.}},
            {{"target_component_count",1},{"expected_target_component_fraction",{{"lower",1.},{"upper",1.}}}}})}};
    json projection={{"model","beta bounded expected-genotype backcross routes"},{"save_id","joint.sav"},{"day",1},
        {"game_build_id",beta.game_build_id},{"executable_sha256",beta.executable_sha256},
        {"source_state_version",nullptr},{"source_session_id",nullptr},{"routes",json::array({route})}};
    auto coupled=compare_beta_layouts(snapshot,target,beta,{{"limited",json::array()}},8,19,&projection);
    check(coupled["layouts"]["limited"]["conditional_backcross_target_progress"]["upper"]["mean"]==0.,
        "an excellent future route contributes no progress when its first intermediate is pruned");
    auto route_exempt=snapshot;route_exempt["rooms"][0]["native_birth_rules"]["remove_kitten_limit"]=true;
    coupled=compare_beta_layouts(route_exempt,target,beta,{{"exempt",json::array()}},8,19,&projection);
    check(coupled["layouts"]["exempt"]["conditional_backcross_target_progress"]["lower"]["mean"]==1.,
        "a retained exempt intermediate contributes its declared conditional future progress");
    auto duplicate_route=route;duplicate_route["id"]="another-condition";projection["routes"].push_back(duplicate_route);
    coupled=compare_beta_layouts(route_exempt,target,beta,{{"exempt",json::array()}},8,19,&projection);
    check(coupled["layouts"]["exempt"]["conditional_backcross_target_progress"]["upper"]["mean"]==1.,
        "overlapping future routes cannot count one retained intermediate twice");
    auto stale_route=projection;stale_route["save_id"]="another.sav";
    rejects([&]{compare_beta_layouts(snapshot,target,beta,layouts,8,19,&stale_route);},"a route projection cannot cross save identities");
    stale_route=projection;stale_route["source_state_version"]=100;
    rejects([&]{compare_beta_layouts(snapshot,target,beta,layouts,8,19,&stale_route);},"a route projection cannot cross snapshot versions");
    auto changed_target=target;changed_target.profiles[0].allowed[0]={"head:2"};
    rejects([&]{compare_beta_layouts(snapshot,changed_target,beta,layouts,8,19,&projection);},"a route projection cannot cross changed target definitions");
    check(baseline==report["layouts"]["same_reversed"],"reordered assignment preserves stable event draws");
    check(report["paired_differences"][0]["second_minus_first_lower_utility"]["monte_carlo_standard_error"]==0.,"identical CRN layouts have zero paired error");
    check(report["paired_differences"][0]["second_minus_first_final_metrics"]["newborn_recovery_candidates"]["lower"]["mean"]==0.&&
        report["paired_differences"][0]["second_minus_first_final_metrics"]["newborn_recovery_candidates"]["upper"]["mean"]==0.,
        "identical completed assignments cancel shared model uncertainty in final comparisons");
    auto reordered=snapshot;
    std::reverse(reordered["cats"].begin(),reordered["cats"].end());
    std::reverse(reordered["rooms"].begin(),reordered["rooms"].end());
    check(compare_beta_layouts(reordered,target,beta,layouts,64,19)==report,"MC is independent of snapshot traversal order");
    auto no_preference=target;no_preference.all7=false;no_preference.simplify_breeding_types=false;
    auto neutral_policy=compare_beta_layouts(snapshot,no_preference,beta,layouts,64,19);
    check(neutral_policy["layouts"]["original"]["retained_offspring"]==baseline["retained_offspring"],"policy switches do not remove native competitors or change selection");
    check(neutral_policy["layouts"]["original"]["retained_all7"].is_null(),"all7 switch only disables the preference report");
    auto same_sex=snapshot;
    same_sex["cats"][1]["sex_code"]=0;
    same_sex["cats"][1]["sex"]="male";
    same_sex["cats"][1]["breeding_type"]="special";
    same_sex["rooms"][0]["native_birth_rules"]["allow_gay_kittens"]=true;
    for (std::size_t room=1;room<same_sex["rooms"].size();++room)
        same_sex["rooms"][room]["native_birth_rules"]["prevent_kittens"]=true;
    const auto same_sex_run=[&](const Policy& p) {
        return compare_beta_layouts(same_sex,p,beta,{{"original",json::array()}},8,19).at("layouts").at("original");
    };
    Policy simplified; simplified.asset_library_initialized=true;
    const auto excluded=same_sex_run(simplified);
    check(excluded["retained_offspring"]["mean"]==1. && excluded["retained_policy_offspring"]["mean"]==0.,
        "A special pair still generates and retains its native child when outside the simplified policy objective");
    simplified.simplify_breeding_types=false;
    const auto included=same_sex_run(simplified);
    check(included["retained_parent_events"]==excluded["retained_parent_events"] &&
        included["retained_policy_offspring"]["mean"]==1.,
        "The enabled policy counts the same retained child without changing physical retention");
    simplified.simplify_breeding_types=true;
    simplified.protected_ids.insert("2");
    check(same_sex_run(simplified)["retained_policy_offspring"]["mean"]==1.,
        "Explicit protection preserves the special donor exception");
    same_sex["rooms"][0]["native_birth_rules"]["allow_gay_kittens"]=false;
    check(same_sex_run(simplified)["retained_offspring"]["mean"]==0.,
        "Protection and policy cannot override the native same-sex room gate");
    auto starter_snapshot=snapshot;
    for(auto& room:starter_snapshot["rooms"]) {
        room["native_inheritance_rules"]["parameters_at_zero_coi"][0]=0.;
        room["native_inheritance_rules"]["parameters_at_zero_coi"][1]=0.;
    }
    Policy starter_policy;Profile starter_target;starter_target.id="starter";starter_target.skills={"UnobservedColorless"};
    starter_policy.profiles={starter_target};
    auto starter_report=compare_beta_layouts(starter_snapshot,starter_policy,beta,{{"starter",json::array()}},8,19);
    check(starter_report["layouts"]["starter"]["profiles"]["starter"]["retained_lower"]["mean"]==0.&&
        starter_report["layouts"]["starter"]["profiles"]["starter"]["retained_upper"]["mean"]==5.,
        "failed first inheritance retains one unknown initial active rather than certain emptiness");
    starter_policy.profiles[0].skills.insert("AnotherUnknown");
    starter_report=compare_beta_layouts(starter_snapshot,starter_policy,beta,{{"starter",json::array()}},8,19);
    check(starter_report["layouts"]["starter"]["profiles"]["starter"]["retained_upper"]["mean"]==0.,
        "one unknown starter cannot satisfy two missing active targets");
    starter_policy.profiles[0].skills.erase("AnotherUnknown");
    for(auto& room:starter_snapshot["rooms"])room["native_inheritance_rules"]["parameters_at_zero_coi"][0]=1.;
    starter_report=compare_beta_layouts(starter_snapshot,starter_policy,beta,{{"starter",json::array()}},8,19);
    check(starter_report["layouts"]["starter"]["profiles"]["starter"]["retained_upper"]["mean"]==0.,
        "successful first inheritance clears the initial active even when the donor is empty");
    for(auto& room:starter_snapshot["rooms"])room["native_inheritance_rules"]["parameters_at_zero_coi"][0]=0.;
    starter_snapshot["native_initial_active_pool"]={{"schema",1},{"known",true},{"candidate_ids",{"UnobservedColorless"}},
        {"selection","D8820 uniform index after excluding existing active IDs"}};
    starter_report=compare_beta_layouts(starter_snapshot,starter_policy,beta,{{"starter",json::array()}},8,19);
    check(starter_report["layouts"]["starter"]["profiles"]["starter"]["retained_lower"]["mean"]==5.,
        "observed native startup pool supplies the actual initial target distribution");
    Policy overlapping;
    Profile broad;broad.id="broad";broad.minimum_carriers=13;broad.minimum_breeders=broad.minimum_young=0;
    auto duplicate=broad;duplicate.id="duplicate";overlapping.profiles={broad,duplicate};
    auto overlap_report=compare_beta_layouts(snapshot,overlapping,beta,{{"overlap",json::array()}},8,19);
    const auto& overlapped=overlap_report["layouts"]["overlap"];
    check(overlapped["overlapping_retained_profile_matches"]["lower"]["mean"]==10.,"overlapping Profile matches remain a separate statistic");
    check(overlapped["distinct_retained_profile_candidates"]["lower"]["mean"]==5.,"one newborn is counted once among distinct retained target candidates");
    check(overlapped["newborn_recovery_candidates"]["lower"]["mean"]==2.,"five newborns fill at most the two outstanding independent candidate slots");
    overlapping.profiles[0].minimum_carriers=0;
    overlap_report=compare_beta_layouts(snapshot,overlapping,beta,{{"zero",json::array()}},8,19);
    check(overlap_report["layouts"]["zero"]["newborn_recovery_candidates"]["lower"]["mean"]==1.,"zero candidate quota cannot consume another Profile's replacement slot");
    auto constrained=snapshot;
    for(unsigned i=2;i<constrained["rooms"].size();++i)constrained["rooms"][i]["native_birth_rules"]["prevent_kittens"]=true;
    for(unsigned i=0;i<2;++i)constrained["cats"][i]["base_stats"]=std::array<int,7>{7,7,7,7,7,7,7};
    for(unsigned i=2;i<4;++i)constrained["cats"][i]["base_stats"]=std::array<int,7>{6,6,6,6,6,6,6};
    auto narrow=broad;narrow.id="narrow";narrow.allowed[0]={"head:1"};narrow.minimum_carriers=3;
    overlapping.profiles={broad,narrow};
    overlap_report=compare_beta_layouts(constrained,overlapping,beta,{{"augment",json::array()}},256,19);
    check(overlap_report["layouts"]["augment"]["newborn_recovery_candidates"]["lower"]["mean"].get<double>()>1.9,
        "augmenting allocation reserves the restricted candidate for the narrow Profile instead of greedily taking it for a broad Profile");
    check(overlap_report["recovery_candidate_demands"]["narrow"]["candidate_slots"]==1,"candidate demand comes from actual current stock, not simulated births");
    auto oversized=overlapping;
    while(oversized.profiles.size()<65){auto extra=broad;extra.id="budget:"+std::to_string(oversized.profiles.size());oversized.profiles.push_back(extra);}
    rejects([&]{compare_beta_layouts(snapshot,oversized,beta,layouts,2,19);},"MC bounds Profile work as well as residents and samples");
    auto asymmetric=snapshot;
    for(unsigned i=1;i<asymmetric["rooms"].size();++i)asymmetric["rooms"][i]["native_birth_rules"]["prevent_kittens"]=true;
    for(unsigned sex=0;sex<2;++sex)for(auto& part:asymmetric["cats"][sex]["physical_parts"]) {
        part["native_definition_type"]=sex==0?0:3;
        if(part["slot"]=="arm_left")part["part_id"]=sex==0?10:30;
        if(part["slot"]=="arm_right")part["part_id"]=sex==0?20:40;
    }
    asymmetric["rooms"][0]["native_inheritance_rules"]["parameters_at_zero_coi"][15]=2.;
    Policy arm_policy;Profile arms;arms.id="arms";arms.allowed[5]={"arms:10"};arm_policy.profiles.push_back(arms);
    auto physical_mc=compare_beta_layouts(asymmetric,arm_policy,beta,{{"weighted",json::array()}},4096,19);
    const auto& arm_report=physical_mc["layouts"]["weighted"]["profiles"]["arms"];
    const double arm_lower=arm_report["retained_lower"]["mean"],arm_upper=arm_report["retained_upper"]["mean"];
    check(arm_lower>.10&&arm_lower<.145,"biased asymmetric sides use the exact native donor and side mixture");
    check(arm_upper-arm_lower>.01&&arm_upper-arm_lower<.03,"only the unknown reset event widens the complete physical readout");
    for(auto& cat:asymmetric["cats"])for(auto& part:cat["physical_parts"])part.erase("native_definition_type");
    physical_mc=compare_beta_layouts(asymmetric,arm_policy,beta,{{"legacy",json::array()}},8,19);
    check(physical_mc["layouts"]["legacy"]["profiles"]["arms"]["retained_lower"]["mean"]==0.,"legacy missing definitions retain conservative weighted bounds");
    asymmetric["cats"][0]["physical_parts"][0]["native_definition_type"]=-1;
    rejects([&]{compare_beta_layouts(asymmetric,arm_policy,beta,layouts,2,19);},"invalid physical definition type rejected");
    auto stale_comfort=snapshot;
    stale_comfort["rooms"][0]["native_birth_rules"]["comfort_multiplier"]=10.;
    stale_comfort["rooms"][0]["native_birth_rules"]["comfort_multiplier_for_population"]=0.;
    stale_comfort["rooms"][0]["native_birth_rules"]["comfort_effect_enum"]=0x1c;
    auto fresh_comparison=compare_beta_layouts(stale_comfort,target,beta,{{"fresh",json::array()}},8,19);
    check(fresh_comparison["layouts"]["fresh"]["potential_births"]["mean"]==5.,"MC uses native formula for the observed population rather than a stale Comfort cache");
    stale_comfort["rooms"][0]["native_birth_rules"]["comfort_effect_enum"]=27;
    rejects([&]{compare_beta_layouts(stale_comfort,target,beta,layouts,2,19);},"MC rejects wrong native Comfort effect enum");
    auto invalid=snapshot;invalid["rooms"][0]["resident_count"]=3;
    rejects([&]{compare_beta_layouts(invalid,target,beta,layouts,2,19);},"inconsistent native population rejected before simulation");
    invalid=snapshot;invalid["cats"][0]["native_pair_kinship"]["2"]=1.1;
    rejects([&]{compare_beta_layouts(invalid,target,beta,layouts,2,19);},"invalid native kinship rejected");
    invalid=snapshot;invalid["cats"][0]["compatibility"]["2"]=-1.;
    rejects([&]{compare_beta_layouts(invalid,target,beta,layouts,2,19);},"negative native choice weights are not silently clamped");
    invalid=snapshot;invalid["cats"][0]["sex_code"]=3;
    rejects([&]{compare_beta_layouts(invalid,target,beta,layouts,2,19);},"unknown sex code does not become an ordinary parent");
    auto altered=beta;altered.birth_reset_probability=0.;
    rejects([&]{compare_beta_layouts(snapshot,target,altered,layouts,2,19);},"custom reset is not silently ignored");
    altered=beta;altered.prefer_higher_stats=true;
    rejects([&]{compare_beta_layouts(snapshot,target,altered,layouts,2,19);},"off Runtime observation cannot be planned with enhancement on");
    auto enhanced=snapshot;
    enhanced["birth_enhancements"]={{"prefer_higher_stats",true}};
    enhanced["cats"][0]["base_stats"][0]=7;
    rejects([&]{compare_beta_layouts(enhanced,target,beta,layouts,2,19);},"enabled Runtime observation cannot be planned with enhancement off");
    const auto enhanced_report=compare_beta_layouts(enhanced,target,altered,{{"enabled",json::array()}},64,19);
    check(enhanced_report["layouts"]["enabled"]["rooms"]["R0"]["retained_offspring"]["mean"].get<double>()>.65,
        "enhanced stat reaches the birth cap ranking and keeps some previously low-ranked candidates");
    rejects([&]{compare_beta_layouts(snapshot,target,beta,layouts,1,19);},"MC needs variance-capable sample count");
    rejects([&]{compare_beta_layouts(snapshot,target,beta,{{"duplicate",json::array({{{"cat_id","1"},{"room_id","R0"}},{{"cat_id","1"},{"room_id","R1"}}})}},2,19);},"duplicate layout assignments rejected");
    auto sterile_competitor=snapshot;
    auto sterile=sterile_competitor["cats"][0];sterile["id"]="sterile";sterile["sex_code"]=2;
    sterile["sex"]="neutral";sterile["fertility"]=0.;sterile["breeding_eligible"]=false;
    sterile_competitor["cats"].push_back(sterile);sterile_competitor["rooms"][0]["resident_count"]=3;
    for(auto& a:sterile_competitor["cats"])for(const auto& b:sterile_competitor["cats"])if(a["id"]!=b["id"]) {
        a["compatibility"][b["id"].get<std::string>()]=1.;a["native_pair_kinship"][b["id"].get<std::string>()]=0.;
    }
    const auto competition=compare_beta_layouts(sterile_competitor,target,beta,{{"sterile",json::array()}},1024,19);
    const double births=competition["layouts"]["sterile"]["rooms"]["R0"]["potential_births"]["mean"].get<double>();
    check(births>.25&&births<.42,"Accepted infertile residents still compete; only one of three possible pairs can produce a child");
    snapshot["rooms"][0]["native_birth_rules"]["remove_kitten_limit"]=true;
    report=compare_beta_layouts(snapshot,target,beta,{{"exempt",json::array()}},64,19);
    check(report["layouts"]["exempt"]["retained_offspring"]["mean"]==6.,"exempt lower rank is retained without removing high competitors");
    check(report["layouts"]["exempt"]["profiles"]["target"]["retained_lower"]["mean"].get<double>()>.8,"exempt room recovers the actual low-stat target candidate");
    snapshot["rooms"][0]["native_birth_rules"]["remove_kitten_limit"]=false;
    for(auto& c:snapshot["cats"])c["fertility"]=2.;
    report=compare_beta_layouts(snapshot,target,beta,{{"twins",json::array()}},4,19);
    check(report["layouts"]["twins"]["potential_births"]["mean"]==12.,"fertility twins compete as separate global candidates");
    snapshot["rooms"][0]["native_birth_rules"]["prevent_kittens"]=true;
    report=compare_beta_layouts(snapshot,target,beta,{{"blocked",json::array()}},4,19);
    check(report["layouts"]["blocked"]["potential_births"]["mean"]==10.,"native PreventKittens cancels that room's births");
    check(stable_event_uniform(1,2,"a/b",0,"stat:1")!=stable_event_uniform(1,2,"a/b",1,"stat:1"),"twins have independent stable channels");
    snapshot["native_breeding_inputs"]["complete"]=false;
    rejects([&]{compare_beta_layouts(snapshot,target,beta,layouts,2,19);},"M0 completeness cannot grant MC pair completeness");
}

void final_selection() {
    const std::array<const char*,7> metrics{"newborn_recovery_candidates","distinct_retained_profile_candidates",
        "retained_target_skill_candidates","retained_all7","negative_native_coi_risk","negative_new_disorder_attempt_risk","retained_policy_offspring"};
    json base={{"status","offline_feasible"}};
    for(const auto* name:{"original","annealed"})base[name]={{"feasible",true},{"moves",name==std::string("original")?0:2},
        {"assignment",json::array({{{"cat_id","a"},{"room_id",name}}})},
        {"action_preview",{{"sequence_feasible",true},{"blocked_moves",json::array()},{"actions",json::array({name})}}}};
    json bounds=json::object();
    for(const auto* metric:metrics)bounds[metric]={{"lower",{{"mean",0.},{"monte_carlo_standard_error",0.}}},
        {"upper",{{"mean",0.},{"monte_carlo_standard_error",0.}}}};
    json mc={{"schema_version",1},{"model","beta_joint_scenario_v1"},{"layouts",{{"original",{}},{"annealed",{}}}},
        {"paired_differences",json::array({{{"first","original"},{"second","annealed"},{"second_minus_first_final_metrics",bounds}}})}};
    const auto set=[&](json& comparison,unsigned metric,double lo,double hi,double error=0.) {
        auto& value=comparison["paired_differences"][0]["second_minus_first_final_metrics"][metrics[metric]];
        value["lower"]={{"mean",lo},{"monte_carlo_standard_error",error}};
        value["upper"]={{"mean",hi},{"monte_carlo_standard_error",error}};
    };
    auto report=base,comparison=mc;
    {
        auto with_cost=mc;
        with_cost["coverage_days"]=14;
        with_cost["move_cost"]=.1;
        auto& delta=with_cost["paired_differences"][0]["second_minus_first_final_metrics"]["window_goal_coverage"];
        delta={{"lower",{{"mean",.21},{"monte_carlo_standard_error",.01}}},{"upper",{{"mean",.21},{"monte_carlo_standard_error",.01}}}};
        auto result=base;
        finalize_beta_room_plan(result,with_cost,true);
        check(result["final_selection"]["selected_layout"]=="original","sampling margin must clear move cost");
        with_cost["move_cost"]=.08;
        finalize_beta_room_plan(result,with_cost,true);
        check(result["final_selection"]["selected_layout"]=="annealed","robust gain above move cost");
    }
    set(comparison,0,-1.,-1.);set(comparison,1,100.,100.);
    finalize_beta_room_plan(report,comparison,true);
    check(report["final_selection"]["selected_layout"]=="original","lower-priority offspring utility cannot cancel a conservation loss");
    comparison=mc;set(comparison,1,1.,1.);report=base;finalize_beta_room_plan(report,comparison,true);
    check(report["final_selection"]["selected_layout"]=="annealed"&&report["action_preview"]["actions"][0]=="annealed",
        "positive retained target gain selects its own vacancy-ordered preview");
    check(report["final_assignment"]==base["annealed"]["assignment"]&&!report["final_selection"]["execution_eligible"].get<bool>(),
        "final assignment follows the selected candidate without granting native execution");
    comparison=mc;set(comparison,0,-.1,.2);set(comparison,1,100.,100.);report=base;finalize_beta_room_plan(report,comparison,true);
    check(report["final_selection"]["selected_layout"]=="original","uncertain conservation bounds freeze lower-priority comparison");
    comparison=mc;set(comparison,0,.01,.01,.1);report=base;finalize_beta_room_plan(report,comparison,true);
    check(report["final_selection"]["selected_layout"]=="original","a gain smaller than paired MC sampling uncertainty does not trigger moves");
    comparison=mc;set(comparison,3,1.,1.);set(comparison,4,-1.,-1.);report=base;finalize_beta_room_plan(report,comparison,true);
    check(report["final_selection"]["selected_layout"]=="annealed","enabled all7 preference participates at its declared lower priority");
    report=base;finalize_beta_room_plan(report,comparison,false);
    check(report["final_selection"]["selected_layout"]=="original","disabled all7 preference cannot hide a native COI loss");
    comparison=mc;set(comparison,0,10.,10.);report=base;report["annealed"]["action_preview"]["sequence_feasible"]=false;
    finalize_beta_room_plan(report,comparison,true);
    check(report["final_selection"]["selected_layout"]=="original"&&report["final_selection"]["excluded_blocked_previews"]==json::array({"annealed"}),
        "a high-score full-room cycle cannot become the executable preview");
    report=base;finalize_beta_room_plan(report,mc,true);
    check(report["final_selection"]["selected_layout"]=="original","indistinguishable layouts preserve the lower movement cost");
    comparison=mc;comparison["paired_differences"][0]["first"]="annealed";comparison["paired_differences"][0]["second"]="original";
    set(comparison,1,-1.,-1.);report=base;finalize_beta_room_plan(report,comparison,true);
    check(report["final_selection"]["selected_layout"]=="annealed","paired differences are oriented correctly in either key order");
    comparison=mc;comparison["conditional_backcross_routes"]={{"route_count",1}};
    comparison["paired_differences"][0]["second_minus_first_final_metrics"]["conditional_backcross_target_progress"]=
        {{"lower",{{"mean",1.},{"monte_carlo_standard_error",0.}}},{"upper",{{"mean",1.},{"monte_carlo_standard_error",0.}}}};
    set(comparison,3,-1.,-1.);report=base;finalize_beta_room_plan(report,comparison,true);
    check(report["final_selection"]["selected_layout"]=="annealed","retained-intermediate conditional progress participates before lower-layer all7 preference");
    set(comparison,2,-1.,-1.);report=base;finalize_beta_room_plan(report,comparison,true);
    check(report["final_selection"]["selected_layout"]=="original","future conditional progress cannot erase a higher-priority present skill-candidate loss");
}

}
void daily_cleanup() {
    const auto config = daily_cleanup_config({{"schema_version",1},{"save_id","demo.sav"},{"cleanup_dead",true},{"cleanup_poop",true},{"whole_house",true}});
    auto journal = open_daily_cleanup(config,"fingerprint",nullptr);
    json h = {{"save_id","demo.sav"},{"day",44},{"state_version",3},{"source",{{"session_id","a"},{"executable_sha256","fingerprint"}}},
        {"snapshot_kind","live_house"},{"complete",true},{"house_scene_ready",true},{"management_ready",true},
        {"runtime_task_tracking",{{"in_scope",true},{"ready",true},{"protected_ids",json::array()}}},
        {"cats", {{{"id","1"},{"alive",false},{"user_protected",false}},
                  {{"id","2"},{"alive",false},{"user_protected",true}},
                  {{"id","3"},{"alive",true},{"user_protected",false}}}},
        {"furniture", {{{"instance_id","1"},{"type_id","poop"},{"room_id","A"},{"locked",false}},
                       {{"instance_id","2"},{"type_id","poop"},{"room_id","A"},{"locked",true}}}}};
    const auto prepared = prepare_daily_cleanup(config,journal,h,3,{});
    check(prepared.at("request").at("actions").size()==2,"Daily cleanup selects confirmed removals only");
    auto scoped=h;
    scoped["runtime_task_tracking"]["protected_ids"]={"1"};
    const auto task_protected = prepare_daily_cleanup(config,journal,scoped,3);
    check(task_protected.at("request").at("actions").size()==1 &&
        task_protected.at("request").at("actions").front().at("kind")=="CleanPoop",
        "Runtime task protection covers dead participants and does not collide with furniture IDs");
    scoped["runtime_task_tracking"]["in_scope"]=false;
    check(prepare_daily_cleanup(config,journal,scoped,3).at("request").at("actions").size()==2,
        "An unrelated task ledger cannot shadow equal cat IDs on the cleanup save");
    scoped["rooms"]=json::array({{{"id","A"}},{{"id","B"}},{{"id","C"}}});
    scoped["cats"][0]["room_id"]="A";
    for (const auto* id:{"task","safe","locked","manual","omitted"}) {
        auto cat=scoped["cats"][0];cat["id"]=id;
        if (cat["id"]=="manual") cat["room_id"]="B";
        if (cat["id"]=="omitted") cat["room_id"]="C";
        scoped["cats"].push_back(cat);
    }
    scoped["furniture"].push_back({{"instance_id","3"},{"type_id","poop"},{"room_id","B"},{"locked",false}});
    DailyPlanConfig plan{};
    plan.policy.protected_ids={"locked"};
    plan.planner={{"task_ids",{"task"}},{"safe_ids",{"safe"}},{"rooms",json::array({
        {{"id","A"},{"role","safe"}},{{"id","B"},{"role","manual"}}})}};
    auto subjects=[](const json& run){
        std::multiset<std::string> ids;
        for(const auto& action:run.at("request").at("actions"))ids.insert(action.at("subject_id").get<std::string>());
        return ids;
    };
    const std::multiset<std::string> all_cleanable{"1","1","manual","omitted","3"};
    check(subjects(prepare_daily_cleanup(config,journal,scoped,3,&plan))==all_cleanable,
        "Whole-house cleanup includes manual rooms but preserves locked, safe and task IDs");
    auto standalone=config;standalone.whole_house=false;
    check(prepare_daily_cleanup(standalone,journal,scoped,3).is_null(),"no implicit whole house");
    standalone.room_scope=plan.planner;
    check(subjects(prepare_daily_cleanup(standalone,journal,scoped,3,&plan))==
        std::multiset<std::string>{"1","1","manual","3"},"explicit cleanup list excludes undeclared room only");
    plan.planner["rooms"][0]["role"]="manual";
    check(subjects(prepare_daily_cleanup(config,journal,scoped,3,&plan))==all_cleanable,
        "All-manual layout still permits sanitation");
    auto blocked = h;
    blocked["runtime_task_tracking"]["ready"]=false;
    const auto split_cleanup=prepare_daily_cleanup(config,journal,blocked,3);
    check(split_cleanup.at("request").at("actions").size()==1&&split_cleanup.at("request").at("actions")[0]["kind"]=="CleanPoop"&&
        !split_cleanup.at("deferred_dead").empty(),"Unknown task identities defer cats only");
    const auto poop_only=prepare_daily_cleanup({"demo.sav",false,true,json::object(),nullptr,true},journal,blocked,3);
    check(!poop_only.is_null() && poop_only.at("request").at("actions").size()==1 &&
        poop_only.at("request").at("actions").front().at("kind")=="CleanPoop",
        "Furniture-only cleanup has no dependency on cat task tracking");
    auto no_dead=blocked;
    no_dead["cats"].erase(no_dead["cats"].begin());
    check(!prepare_daily_cleanup(config,journal,no_dead,3).is_null(),
        "An unavailable task ledger does not block cleanup when no cat would be removed");
    scoped["runtime_task_tracking"]=blocked.at("runtime_task_tracking");
    check(!prepare_daily_cleanup(config,journal,scoped,3,&plan).is_null(),
        "No action in manual rooms needs a task ledger");
    blocked = h;blocked["save_id"]="other.sav";
    check(prepare_daily_cleanup(config,journal,blocked,3,{}).is_null(),"Other save is outside daily cleanup scope");
    journal.at("runs").push_back(prepared);
    auto resumed = h;resumed["source"]["session_id"]="b";
    check(prepare_daily_cleanup(config,open_daily_cleanup(config,"fingerprint",journal),resumed,2,{}).is_null(),
        "Interrupted claimed day does not replay after restart");
    rejects([&]{open_daily_cleanup(config,"wrong",journal);},"Journal requires the same executable fingerprint");
    auto morning=resumed;morning["day"]=45;
    check(!prepare_daily_cleanup(config,journal,morning,2,{}).is_null(),"Different day is eligible");
    auto removed=h;
    removed["cats"].erase(removed["cats"].begin());
    removed["furniture"].erase(removed["furniture"].begin());
    auto restored=removed;restored["source"]["session_id"]="b";
    auto partial=restored;partial["furniture"]=h["furniture"];
    check(recover_daily_cleanup(journal,removed).is_null() && recover_daily_cleanup(journal,partial).is_null(),
        "Recovery requires a new session and each original cleanup postcondition");
    auto recovered_journal=journal;
    recovered_journal["runs"].back()=recover_daily_cleanup(journal,restored);
    recovered_journal=open_daily_cleanup(config,"fingerprint",recovered_journal);
    const auto& recovered=recovered_journal.at("runs").back();
    check(recovered.at("status")=="recovered" && !recovered.contains("result") &&
          recovered.at("disk_readback_verified")==false && daily_plan_after_cleanup(restored,recovered_journal) &&
          !daily_plan_after_cleanup(resumed,recovered_journal) &&
          prepare_daily_cleanup(config,recovered_journal,restored,2,{}).is_null(),
        "Reload evidence can unlock planning without claiming a native receipt or replaying cleanup");
    json result={{"request_id","daily-cleanup-44"},{"success",true},{"preview_only",false},
        {"game_writes",true},{"results",json::array()}};
    for (const auto& action : prepared.at("request").at("actions"))
        result["results"].push_back({{"success",true},{"action",action}});
    auto run=prepared;
    finish_daily_cleanup(run,result,removed);
    check(run.at("status")=="failed","A native write without a guarded save receipt cannot verify cleanup");
    result["persistence"]={{"status","native_guarded_request_returned"}};
    finish_daily_cleanup(run,result,h);
    check(run.at("status")=="failed","A guarded save receipt cannot replace the gameplay postconditions");
    finish_daily_cleanup(run,result,removed);
    check(run.at("status")=="verified" && run.at("disk_readback_verified")==false,
        "Completed cleanup records the guarded save and live readback separately from independent disk verification");
    check(!daily_plan_after_cleanup(removed,journal),"A claim alone cannot start the planner");
    journal.at("runs").back()=run;
    check(daily_plan_after_cleanup(removed,journal),"Verified cleanup unlocks planning on the current observation");
    check(!daily_plan_after_cleanup(h,journal),"A live observation that still contains the cleanup targets blocks the planner");
    check(!daily_plan_after_cleanup(morning,journal),"A previous-day cleanup cannot unlock next-day planning");
    morning["cats"].erase(morning["cats"].begin());
    morning["furniture"].erase(morning["furniture"].begin());
    auto no_op=prepare_daily_cleanup(config,journal,morning,2,{});
    finish_daily_cleanup(no_op,{{"request_id","daily-cleanup-45"},{"success",true},{"preview_only",false},
        {"game_writes",false},{"results",json::array()}},morning);
    check(no_op.at("status")=="verified","An already clean house completes without a write or a save");
}
int main() {try {planning();execution();tasks();selection();joint_mc();final_selection();daily_cleanup();std::cout<<checks<<" M3 checks passed\n";return 0;}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
