// Synthetic scenarios only. No session, save, native adapter or action mailbox.
#include "../planner/night_model.h"
#include "autohouse/evolution.h"
#include "autohouse/all7_routes.h"
#include "autohouse/beta_target.h"
#include <iostream>
#include <stdexcept>

namespace {
using namespace autohouse;
using namespace std;
using nlohmann::json;
void require(bool ok){if(!ok)throw runtime_error("Invalid synthetic night");}
Cat member(const string& id,const json& row,json& raw){
    Cat c;
    require(id.starts_with("sim/")&&id.size()<96);
    c.id=id;c.alive=true;c.room_id=row.at("room").get<string>();
    c.age=row.at("age").get<int>();c.kitten=*c.age==1;c.injured=row.value("injury",0)>0;
    c.retired=row.value("retired",false);c.locked=row.value("locked",false);
    c.disposal_blocked=row.value("held",false);
    c.breeding_eligible=*c.age>=2&&!row.value("sterile",false);
    c.expedition_eligible=*c.age>=2&&!c.retired;
    c.fertility=*c.breeding_eligible?row.value("fertility",1.):0.;
    c.sex_code=row.at("sex").get<unsigned>();
    require(*c.sex_code<=2&&*c.age>=1&&*c.fertility>=0&&*c.fertility<=2);
    c.sex=*c.sex_code==0?Sex::male:*c.sex_code==1?Sex::female:Sex::neutral;
    c.breeding_type=*c.sex_code==2?BreedingType::special:BreedingType::ordinary;
    const auto stats=row.at("stats").get<array<int,7>>();
    for(size_t k=0;k<stats.size();++k){require(stats[k]>=3&&stats[k]<=7);c.base_stats[k]=stats[k];}
    c.skills=row.value("active",set<string>{"Starter"});
    c.passives=row.value("passive",set<string>{});
    const auto parts=row.at("parts").get<array<int,10>>();
    for(size_t i=0;i<beta_physical_slots.size();++i){
        const auto k=beta_logical_slots[i];
        // -1 means unknown: do not infer a usable slot after a reset.
        if(parts[k]<0)continue;
        c.physical_parts.push_back({{"slot",beta_physical_slots[i]},{"part_id",parts[k]},
            {"native_definition_type",int(parts[k]!=0)},{"native_index_enabled",true},
            {"lookup_part_id",parts[k]},{"birth_defect",false}});
        c.parts[k][string(slot_names[k])+":"+to_string(parts[k])]=1.;c.defect_known_mass[k]=1.;
    }
    raw={{"active_skill_slots",c.skills},{"passive_slots",c.passives},{"physical_parts",c.physical_parts},
         {"native_has_class_active",c.skills.contains("ClassActive")},{"native_has_class_passive",c.passives.contains("ClassPassive")}};
    return c;
}
json step(const json& scenario,RuleSet rules){
    require(scenario.at("kind")=="synthetic_night"&&!scenario.contains("snapshot_kind"));
    const unsigned seed=scenario.at("seed"),day=scenario.at("day");
    const auto& residents=scenario.at("cats");
    require(day>0&&day<=1000&&residents.is_object()&&residents.size()<=128);
    House h;h.game_build_id=rules.game_build_id;h.day=day;h.source_kind="synthetic";
    PlannerSettings settings;settings.adaptive_rooms=true;
    const bool scripted=scenario.value("scripted",false);
    require(!scripted||(day==1&&residents.size()==2));
    const bool planning=scenario.value("plan",false);
    rules.prefer_higher_stats=scenario.value("higher_stats",false);
    rules.prefer_target_skills=scenario.value("favor_skill",false);
    rules.protect_parental_target_mutations=scenario.value("favor_part",false);
    rules.target_active_ids={"ClassActive"};rules.target_mutation_ids[2]={scenario.value("target_tail",800u)};
    map<string,night::Room> rooms;
    json env={{"rooms",json::object()},{"holds",json::object()},{"entries",json::object()},
              {"enemies",json::array()},{"shortage",scenario.value("shortage",false)}};
    for(const auto& [id,r]:scenario.at("rooms").items()){
        auto& room=rooms[id];
        room.house_type=scenario.at("house").get<string>();
        room.comfort=1.+.1*r.at("comfort").get<double>();
        room.prevent=r.value("prevent",false);
        room.initial_active=map<string,double>{{"Starter",1.}};
        auto& a=room.selection;
        a.id=id;a.role=r.at("role").get<string>();a.safe=r.value("safe",true);
        a.capacity=r.at("capacity").get<unsigned>();a.pair_capacity=a.capacity/2;
        a.breeding=!room.prevent;a.native_allow_same_sex=false;
        a.exemption=r.value("exempt",false)?"exempt":"limited";a.evidence="synthetic scenario";
        a.stimulation=r.at("stim").get<double>();
        const double t=a.stimulation;
        auto& p=room.inheritance.parameters;
        room.inheritance.prefer_higher_stats=rules.prefer_higher_stats;
        room.inheritance.enhancements=&rules;
        p[0]=.20+.025*t;p[1]=.02+.005*t;p[2]=.05+.01*t;
        for(int i:{8,11,14,15})p[i]=.01*t;
        p[16]=-.01*t;
        settings.rooms.push_back(a);
        settings.competition[id]={room.comfort,room.aversion,0};
        env["rooms"][id]={{"base_attributes",{{"Health",r.at("health")},{"Evolution",r.at("evo")},{"Comfort",r.at("comfort")}}},
            {"effects",json::array({{{"id","FightRisk"},{"value",r.value("fight",0.)}}})},
            {"native_birth_rules",{{"breed_suppression",room.prevent}}}};
    }
    require(!rooms.empty()&&rooms.size()<=5);
    map<string,json> raw;map<string,size_t> index;
    for(const auto& [id,row]:residents.items()){
        auto c=member(id,row,raw[id]);require(rooms.contains(c.room_id));
        if(row.value("held",false))settings.discovery_holds.insert(id);
        if(scripted)c.fertility=1.;
        index[id]=h.cats.size();h.cats.push_back(std::move(c));
        if(row.value("held",false))env["holds"][id]={{"since",row.at("since")},{"parts",row.at("discoveries")}};
        env["entries"][id]=row.value("stay",0);
    }
    const double attraction=scenario.at("attraction");
    require(attraction>=0&&attraction<=1);
    for(auto& a:h.cats)for(const auto& b:h.cats)if(a.id!=b.id){
        const double kin=residents.at(a.id).at("kin").value(b.id,0.);
        require(kin>=0.&&kin<=1.&&kin==residents.at(b.id).at("kin").value(a.id,0.));
        raw[a.id]["native_pair_kinship"][b.id]=kin;
        if(a.disposal_blocked)env["kinship"][a.id][b.id]=kin;
        settings.kinship[a.id][b.id]=kin;
        const double u=stable_event_uniform(seed,0,a.id+"|"+b.id,0,"affinity");
        const bool pair=beta_room_allows_birth(*a.sex_code,*b.sex_code,false)&&*a.breeding_eligible&&*b.breeding_eligible;
        a.compatibility[b.id]=pair?(scripted?1.:clamp(attraction+.30*(u-.5),0.,1.)):0.;
    }
    Policy policy;policy.all7=policy.asset_library_initialized=true;policy.simplify_breeding_types=false;
    policy.plan_all7_routes=scenario.value("plan_all7_routes",false);
    policy.outcross_all7=scenario.value("wash",false);
    policy.dual_all7=scenario.value("dual",false);
    policy.lineage_target=scenario.value("lineage_target",0);
    policy.squad_first=scenario.value("squad_first",false);
    policy.sustain_squad=policy.squad_first&&scenario.value("sustain_squad",false);
    h.squad_seen=scenario.value("squad_seen",false);
    settings.residents=int(residents.size());
    settings.stock=scenario.value("stock",-1);
    settings.demand=scenario.value("demand",-1);
    const auto opts=scenario.at("options");
    for(const auto& key:opts.value("targets",set<string>{})){
        const auto slot=key.substr(0,key.find(':'));
        const auto it=find(slot_names.begin(),slot_names.end(),slot);
        require(it!=slot_names.end());
        Profile g;g.id=key;g.allowed[size_t(it-slot_names.begin())].insert(key);
        policy.profiles.push_back(g);
    }
    json report={{"game_writes",false},{"moves",json::array()},{"kept",json::array()},{"blocked",0}};
    const unsigned budget=opts.value("moves",4u);
    require(budget<=32);
    report["planned"]=false;
    const bool preview=scenario.value("review_only",false);
    if(preview||opts.value("mode","observe")!="observe"){
        if(preview)require(!planning&&budget==0&&opts.at("mode")=="observe");
        auto explore=[&](){
            if(!policy.squad_first||settings.discovery_holds.size()<size_t(std::max(1,policy.lineage_target)))
                return exploration_plan(h,policy,settings,env,opts);
            House view=h;
            for(auto& c:view.cats)if(residents.at(c.id).value("disorder",false))c.disorders.insert("synthetic");
            return exploration_plan(view,policy,settings,env,opts);
        };
        const auto plan=explore();
        if(plan.contains("overload_review"))report["overload_review"]=plan.at("overload_review");
        if(preview)return report;
        report["blocked"]=plan.at("blocked").size();
        for(const auto& action:plan.at("moves")){
            auto& c=h.cats.at(index.at(action.at("id").get<string>()));
            require(action.at("from")==c.room_id&&!c.locked);
            c.room_id=action.at("to").get<string>();
            c.locked=true;
            report["moves"].push_back(action);
        }
    }
    if(planning&&rooms.size()>1&&residents.size()>=2&&report.at("moves").size()<budget){
        for(auto& c:h.cats)c.locked=c.locked||c.disposal_blocked;
        settings.seed=seed+day;settings.iterations=scenario.value("iterations",32u);
        require(settings.iterations<=2000);
        settings.greedy_passes=1;
        settings.search_move_budget=budget-static_cast<unsigned>(report.at("moves").size());
        auto propose=[&](){
            if(!policy.dual_all7||!policy.outcross_all7)return plan_rooms(h,policy,rules,settings);
            // Only provide stock health to the planner. The night simulation
            // keeps exactly the same inheritance inputs in every arm.
            House view=h;
            for(auto& c:view.cats){
                const auto& row=residents.at(c.id);
                if(row.value("disorder",false))c.disorders.insert("synthetic");
                if(row.contains("coi"))view.pedigree.push_back({c.id,{},{},false,row.at("coi").get<double>(),{}});
            }
            return plan_rooms(view,policy,rules,settings);
        };
        const auto proposal=propose();
        report["lineage_pressure"]=proposal.at("lineage_pressure");
        require(proposal.at("status")=="offline_feasible"&&proposal.at("action_preview").at("sequence_feasible")==true);
        report["planned"]=true;
        for(const auto& move:proposal.at("action_preview").at("actions")){
            auto& c=h.cats.at(index.at(move.at("subject_id").get<string>()));
            require(!c.locked&&move.at("kind")=="MoveCat"&&move.at("source_room")==c.room_id);
            report["moves"].push_back({{"id",c.id},{"from",c.room_id},{"to",move.at("target_room")},{"reason","plan_rooms"}});
            c.room_id=move.at("target_room").get<string>();
        }
        require(report.at("moves").size()<=budget);
    }
    map<string,vector<night::Resident>> occupants;
    for(const auto& c:h.cats)occupants[c.room_id].push_back({&c,&raw.at(c.id),{},*c.breeding_eligible});
    const auto result=night::simulate(rooms,night::prepare(rooms,occupants),settings.rooms,rules,policy,json::object(),day,seed,true);
    report["candidates"]=result.children.size();
    const auto& kept=result.selected.retained_ids;
    for(const auto& baby:result.children){
        const auto& birth=baby.candidate;
        if(find(kept.begin(),kept.end(),birth.id)==kept.end())continue;
        array<int,10> parts{};
        for(size_t i=0;i<10;++i)parts[i]=baby.unresolved[i]?-1:stoi(baby.inherited[i].substr(baby.inherited[i].find(':')+1));
        report["kept"].push_back({{"room",birth.room_id},{"parents",json::parse(birth.event_id)},{"token",birth.id},
            {"stats",birth.base_stats},{"coi",baby.native_coi},{"active",baby.active},{"passive",baby.passive},
            {"parts",parts},{"disorder",baby.disorder_attempt}});
    }
    return report;
}
}
int main()try{
    string line;
    if(!getline(cin,line))return 1;
    const auto rules=rules_from_json(json::parse(line));
    require(rules.game_build_id==beta_build_27561992&&rules.executable_sha256==beta_executable_sha256(beta_build_27561992)&&
        !rules.prefer_higher_stats&&!rules.protect_parental_target_mutations&&!rules.prefer_target_skills);
    while(getline(cin,line)){
        const auto in=json::parse(line);
        if(in.at("kind")=="synthetic_seven_reserve"){
            const auto& cats=in.at("cats");
            require(cats.size()<=128&&cats.is_object());
            vector<SevenSource> pool;
            const bool wash=in.value("wash",false);
            for(const auto& [id,c]:cats.items()){
                auto mask=c.at("mask").get<int>();
                require(id.starts_with("sim/")&&mask>=0&&mask<=127);
                if((mask||wash)&&c.at("sex")<2)pool.push_back({id,mask,c.at("sex"),c.at("age"),c.at("fit"),c.value("fresh",true),c.value("low",false)});
            }
            set<string> roster;
            const bool protect=in.value("sustain_squad",false);
            auto ids=seven_reserve(pool,[&](const string& a,const string& b){return cats.at(a).at("kin").value(b,0.);},wash,in.value("dual",false),in.value("sustain",false),in.value("renewal_target",0),protect?&roster:nullptr);
            if(wash&&ids.empty())for(const auto& x:pool)if(x.mask==127)ids.insert(x.id);
            cout<<(protect?json{{"stock",ids},{"roster",roster}}:json(ids)).dump()<<endl;
        }else cout<<step(in,rules).dump()<<endl;
    }
    return 0;
}catch(const exception& e){cerr<<e.what()<<'\n';return 1;}
