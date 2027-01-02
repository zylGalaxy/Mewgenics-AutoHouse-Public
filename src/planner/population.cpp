#include "night_model.h"
#include "mutation_rooms.h"
#include "autohouse/population.h"
#include "autohouse/food.h"
#include "autohouse/expedition.h"
#include "autohouse/daily_plan.h"
#include "autohouse/beta_target.h"
#include "parallel_trials.h"
#include <algorithm>
#include <cmath>

namespace {
using namespace autohouse;
using nlohmann::json;
using Rooms=std::map<std::string,night::Room>;
using Counts=std::map<std::string,unsigned>;
struct Member {
    Cat cat;
    json raw;
    std::string prototype;
    double self=0.;
    unsigned generation=0;
    int last_move=-100;
    bool juvenile=false,archived_kitten=false,visitor_line=false;
    bool skill_hit=false,clean_hit=false;
    std::set<std::string> parents,definite,possible;
    bool adult() const {return cat.alive==true&&!juvenile&&cat.breeding_eligible==true;}
};
using Population=std::map<std::string,Member>;
unsigned number(const json& in,const char* key,unsigned high) {
    const auto& value=in.at(key);
    if(!value.is_number()||!(value.get<double>()>=0&&value.get<double>()<=high)||
        std::floor(value.get<double>())!=value.get<double>())
        throw std::runtime_error(std::string("Invalid scenario field: ")+key);
    return value.get<unsigned>();
}
struct Scenario {
    unsigned trials,seed,maturity,senior,supply,budget,cooldown;
    double hazard,max_kin,move_cost;
    bool prefer_parent,focus_missing;
    unsigned forecast=0,workers,days=14,limit=0,discard_budget=0,reserve=0;
    double discard_cost=0.;
    bool managed=false,compare_purity=false,prioritize_stage_gaps=false;
    unsigned admissions=0,refill_interval=0,refill=0;
    double hazard_per_health=0.,healing=0.;
    std::string strategy;
    bool mutation_report=false,separate=false;
    std::map<std::string,std::pair<std::string,std::string>> watched;
    // Departure before morning management, return after the last night away.
    std::map<unsigned,Counts> departures;
    json expedition_filters;
    explicit Scenario(const json& in):trials(number(in,"trials",2000)),seed(number(in,"seed",2147483647)),
        maturity(number(in,"maturity_days",30)),senior(number(in,"senior_age",1000)),
        supply(number(in,"daily_food",10000)),budget(number(in,"daily_moves",32)),
        cooldown(number(in,"cooldown_days",14)),hazard(in.at("senior_daily_mortality").get<double>()),
        max_kin(in.at("max_route_kinship").get<double>()),move_cost(in.at("move_cost").get<double>()),
        prefer_parent(in.value("prefer_parent_return",false)),focus_missing(in.value("focus_missing",false)),
        workers(in.contains("workers")?number(in,"workers",32):1) {
        if(in.contains("expedition_interval")){
            refill_interval=number(in,"expedition_interval",1000);
            refill=number(in,"expedition_supply",100000);
            if(!refill_interval)throw std::runtime_error("Invalid expedition refill interval");
        }
        hazard_per_health=in.value("hazard_per_health",0.);
        healing=in.value("daily_recovery_chance",0.);
        if(!(hazard_per_health>=0&&hazard_per_health<=1&&healing>=0&&healing<=1))
            throw std::runtime_error("Invalid mortality or recovery assumption");
        strategy=in.value("strategy","daily");
        separate=in.value("separate_mutations",false);
        mutation_report=in.value("mutation_report",false);
        if(in.contains("watch_pairs")){
            if(!mutation_report||!in.at("watch_pairs").is_object())
                throw std::runtime_error("watch_pairs requires mutation_report and a label-to-pair object");
            for(const auto& [name,pair]:in.at("watch_pairs").items()){
                if(name.empty()||!pair.is_array()||pair.size()!=2||pair[0]==pair[1])throw std::runtime_error("Invalid watched pair");
                const auto a=pair[0].get<std::string>(),b=pair[1].get<std::string>();
                watched.emplace(name,std::minmax(a,b));
            }
        }
        prioritize_stage_gaps=in.value("prioritize_stage_gaps",false);
        if(prioritize_stage_gaps&&strategy!="staged")
            throw std::runtime_error("Stage gap weighting requires the staged strategy");
        compare_purity=in.value("compare_skill_purity",false);
        if(strategy!="daily"&&strategy!="complement"&&strategy!="kinship"&&strategy!="staged")
            throw std::runtime_error("Unknown population strategy");
        if(in.contains("days"))days=number(in,"days",1000);
        if(in.contains("initial_adoptions"))admissions=number(in,"initial_adoptions",512);
        if(days!=14&&days!=30&&days!=60&&days!=100&&days!=300&&days!=1000)
            throw std::runtime_error("Unsupported simulation horizon");
        if(in.contains("expeditions")) {
            const auto& trips=in.at("expeditions");
            if(!trips.is_array()||trips.size()>1000)throw std::runtime_error("Invalid expedition schedule");
            expedition_filters=in.value("expedition_filters",json{{"require_all7",false},{"reject_disorders",false}});
            for(const auto& trip:trips) {
                const auto start=number(trip,"start_night",days),duration=number(trip,"away_nights",1000);
                const auto& ids=trip.at("cat_ids");
                if(!start||!duration||!ids.is_array()||ids.empty()||ids.size()>512)
                    throw std::runtime_error("Invalid expedition dates or membership");
                for(const auto& value:ids) {
                    const auto id=value.get<std::string>();
                    if(id.empty()||!departures[start].emplace(id,start+duration-1).second)
                        throw std::runtime_error("Empty or duplicate expedition ID");
                }
            }
            Counts last;
            for(const auto& [day,group]:departures)for(const auto& [id,end]:group) {
                if(last[id]>=day)throw std::runtime_error("Overlapping expeditions for "+id);
                last[id]=end;
            }
        }
        if(in.contains("control")) {
            const auto& cfg=in.at("control");
            managed=true;
            if(cfg.contains("forecast_nights"))forecast=number(cfg,"forecast_nights",7);
            limit=number(cfg,"max_residents",512);
            discard_budget=number(cfg,"daily_discards",512);
            reserve=number(cfg,"food_reserve",100000);
            discard_cost=cfg.at("discard_cost").get<double>();
            if(!limit||!(discard_cost>=0&&discard_cost<=1))throw std::runtime_error("Invalid population control");
        }
        if(!workers)throw std::runtime_error("Need at least one worker");
        if(!trials||!maturity||senior<=maturity||!(hazard>=0.&&hazard<=1.)||
           !(max_kin>=0.&&max_kin<=1.)||!(move_cost>=0.&&move_cost<=1.))
            throw std::runtime_error("Invalid population scenario");
    }
};
double kin(const Member& a,const Member& b) {
    if(&a==&b)return a.self;
    const double k=a.raw.at("native_pair_kinship").at(b.cat.id);
    if(!(k>=0.&&k<=1.))throw std::runtime_error("Invalid kinship");
    return k;
}
struct World {
    const Policy& policy;
    const RuleSet& rules;
    const Scenario& scene;
    Rooms rooms;
    std::vector<PlanningRoom> selection;
    std::map<std::string,PlanningRoom> planning;
    Population initial;
    std::set<std::string> boxed;
    std::set<std::string> adopted;
    bool prefer_clean=false;
    std::vector<std::string> templates;
    std::set<std::string> locked;
    json assets;
    unsigned food,capacity;
    std::map<std::string,double> health;
    const json* first_moves;
    World(const json& snap,const Policy& p,const RuleSet& r,const Scenario& config,const PlannerSettings& settings,const json* moves)
        :policy(p),rules(r),scene(config),rooms(night::read_rooms(snap,r)),food(number(snap,"food",100000)),
         capacity(number(snap,"food_capacity",100000)),first_moves(moves) {
        if(!capacity||food>capacity||!settings.adaptive_rooms||(policy.profiles.empty()&&!(moves&&policy.all7))||policy.profiles.size()>16)
            throw std::runtime_error("Need food capacity, adaptive rooms and 1..16 profiles");
        if(!beta_initial_active_distribution(snap))throw std::runtime_error("Unknown starter pool");
        // Reuse every MC input guard, including build, native inputs and enhancement state.
        CoverageOptions scope;
        scope.assume_boxed_away=!moves;
        const auto baseline=compare_beta_layouts(snap,p,r,{{"original",json::array()}},2,scene.seed,nullptr,scope);
        boxed=baseline.value("assumed_away_ids",std::set<std::string>{});
        auto h=house_from_json(snap);apply_rules(h,r);
        if(!h.native_pedigree_verified)throw std::runtime_error("Unverified pedigree");
        assets=analyze_assets(h,p);
        for(const auto& [id,room]:rooms)selection.push_back(room.selection);
        for(const auto& room:settings.rooms)planning.emplace(room.id,room);
        for(const auto& room:snap.at("rooms"))
            health[room.at("id").get<std::string>()]=room.value("effective_attributes",json::object()).value("Health",0.);
        locked=p.protected_ids;
        locked.insert(settings.task_ids.begin(),settings.task_ids.end());
        locked.insert(settings.safe_ids.begin(),settings.safe_ids.end());
        const auto tracking=snap.value("runtime_task_tracking",json::object());
        if(tracking.value("in_scope",false)) {
            if(!tracking.value("ready",false))throw std::runtime_error("Missing active task protections");
            for(const auto& id:tracking.at("protected_ids"))locked.insert(id.get<std::string>());
        }
        std::map<std::string,double> self;
        for(const auto& a:h.pedigree)if(a.native_coi)self[a.id]=.5*(1.+*a.native_coi);
        for(size_t i=0;i<h.cats.size();++i) {
            auto& c=h.cats[i];if(c.stray||boxed.contains(c.id))continue;
            const auto& raw=snap.at("cats")[i];
            if(!c.age||*c.age<0||!c.alive||!c.breeding_eligible||!self.contains(c.id)||c.id.starts_with("sim/"))
                throw std::runtime_error("Incomplete life history: "+c.id);
            if(raw.value("in_adventure_box",false)||raw.value("location_kind","room")!="room")locked.insert(c.id);
            auto& m=initial[c.id];m.cat=c;m.raw=raw;m.prototype=c.id;m.self=self.at(c.id);
            m.juvenile=raw.at("is_kitten").get<bool>();
            m.archived_kitten=m.juvenile;
            if(!m.juvenile&&m.adult()&&*c.fertility>0.)templates.push_back(c.id);
            for(const char* key:{"parent_a","parent_b"})if(raw.at("parents").at(key).is_string())
                m.parents.insert(raw.at("parents").at(key).get<std::string>());
        }
        if(!scene.departures.empty()) {
            const auto review=expedition_preview(snap,p,settings,r,scene.expedition_filters);
            std::set<std::string> eligible;
            for(const auto& row:review.at("pool"))eligible.insert(row.at("id").get<std::string>());
            for(const auto& [day,group]:scene.departures)for(const auto& [id,end]:group)
                if(!eligible.contains(id)||!initial.contains(id)||locked.contains(id))
                    throw std::runtime_error("Expedition requires an eligible unprotected resident: "+id);
        }
        if(moves) {
            if(!moves->is_array()||moves->size()>scene.budget)throw std::runtime_error("Invalid initial movement budget");
            Counts count;
            for(const auto& [id,c]:initial)++count[c.cat.room_id];
            std::set<std::string> seen;
            for(const auto& action:*moves) {
                const auto id=action.at("subject_id").get<std::string>();
                const auto& cat=initial.at(id).cat;
                const auto& dest=planning.at(action.at("target_room").get<std::string>());
                const bool protected_cat=cat.needs_care()||assets.at("protected_cats").contains(id)||locked.contains(id);
                if((scene.departures.contains(1)&&scene.departures.at(1).contains(id))||
                   action.at("kind")!="MoveCat"||action.at("source_room")!=cat.room_id||!seen.insert(id).second||
                   cat.alive!=true||cat.locked||p.protected_ids.contains(id)||dest.id==cat.room_id||
                   planning.at(cat.room_id).role=="manual"||dest.role=="manual"||
                   (protected_cat&&!dest.safe)||count[dest.id]>=dest.capacity)
                    throw std::runtime_error("Invalid population preview move");
                --count[cat.room_id];++count[dest.id];
            }
        }
        for(const auto& [name,pair]:scene.watched)
            if(!initial.contains(pair.first)||!initial.contains(pair.second))
                throw std::runtime_error("Missing watched parent: "+name);
        if(templates.empty())throw std::runtime_error("No adult phenotype templates");
    }
    json admit(const json& snap,const PlannerSettings& settings) {
        if(first_moves)throw std::runtime_error("Visitor scenarios cannot drive a live move or furniture decision");
        auto house=house_from_json(snap);
        apply_rules(house,rules);
        const auto chosen=select_stray_adoptions(snap,house,policy,settings,scene.admissions);
        json result=json::array();
        // Admit only actual visitors. Keep the original template pool for both
        // arms so the admitted cat does not change unrelated maturity draws.
        for(const auto& action:chosen){
            const auto id=action.at("subject_id").get<std::string>();
            const auto room=action.at("target_room").get<std::string>();
            const auto found=std::find_if(house.cats.begin(),house.cats.end(),[&](const Cat& cat){return cat.id==id;});
            if(found==house.cats.end())throw std::runtime_error("Unknown visitor: "+id);
            auto& c=*found;
            const auto& raw=snap.at("cats").at(static_cast<size_t>(found-house.cats.begin()));
            const auto ancestor=std::find_if(house.pedigree.begin(),house.pedigree.end(),[&](const Ancestor& a){return a.id==id;});
            if(!c.stray||c.alive!=true||!c.age||!c.breeding_eligible||!c.fertility||!c.sex_code||*c.sex_code>2||
                std::any_of(c.base_stats.begin(),c.base_stats.end(),[](auto n){return !n;})||
                !c.skills_known||!c.passives_known||id.starts_with("sim/")||ancestor==house.pedigree.end()||
                !ancestor->native_coi||raw.at("id")!=id||raw.at("user_protected")!=false||
                raw.at("native_resident_history")!=false||!raw.at("room_id").is_null())
                throw std::runtime_error("Incomplete visitor history: "+id);
            for(const auto& [other,peer]:initial)if(peer.cat.alive==true){
                const auto& k=raw.at("native_pair_kinship").at(other);
                if(!peer.cat.compatibility.contains(id)||!c.compatibility.contains(other)||
                   !k.is_number()||!(k>=0.&&k<=1.)||k!=peer.raw.at("native_pair_kinship").at(id))
                    throw std::runtime_error("Missing or inconsistent visitor pair data: "+id);
            }
            if(initial.contains(id))throw std::runtime_error("Duplicate visitor: "+id);
            c.stray=false;c.room_id=room;
            auto& m=initial[id];m.cat=c;m.raw=raw;m.prototype=id;m.self=.5*(1.+*ancestor->native_coi);
            m.raw["stray"]=false;m.raw["room_id"]=room;m.raw["location_kind"]="room";
            m.juvenile=m.archived_kitten=raw.at("is_kitten").get<bool>();
            for(const char* key:{"parent_a","parent_b"})if(raw.at("parents").at(key).is_string())
                m.parents.insert(raw.at("parents").at(key).get<std::string>());
            m.visitor_line=true;
            adopted.insert(id);
            result.push_back({{"id",id},{"name",c.name},{"room",room}});
        }
        if(!adopted.empty())assets=analyze_assets(house,policy);
        return result;
    }
};
using TraitWeights=std::map<std::string,double>;
using Goals=std::vector<TraitWeights>;
// Share of ordinary inherited slots belonging to this Profile. Count slots
// before drawing. Class weights, starter draws and enhancements stay in night::simulate.
double target_share(const Member& member,const Profile& goal) {
    double sum=0.;
    unsigned channels=0;
    for(bool passive:{false,true}) {
        const auto& wanted=passive?goal.passives:goal.skills;
        if(wanted.empty())continue;
        ++channels;
        unsigned slots=0,hits=0;
        for(const auto& value:member.raw.at(passive?"passive_slots":"active_skill_slots")) {
            const auto id=(value.is_string()?value:value.at("id")).get<std::string>();
            if(id.empty()||id=="None"||(passive&&id=="SkillShare"))continue;
            ++slots;
            hits+=wanted.contains(passive?id:beta_inherited_active_id(id));
        }
        if(slots)sum+=double(hits)/slots;
    }
    return channels?sum/channels:0.;
}
Goals traits(const Cat& c,const Policy& p) {
    Goals out(p.profiles.size());
    for(size_t k=0;k<p.profiles.size();++k) {
        const auto& goal=p.profiles[k];
        for(const auto& id:goal.skills)if(c.skills.contains(id))out[k]["a:"+id]=1.;
        for(const auto& id:goal.passives)if(c.passives.contains(id))out[k]["p:"+id]=1.;
        for(size_t i=0;i<goal.allowed.size();++i)if(!goal.allowed[i].empty()){
            double mass=0.;
            for(const auto& [id,weight]:c.parts[i])if(goal.allowed[i].contains(id))mass+=weight;
            if(mass>0.)out[k][slot_names[i]]=std::min(1.,mass);
        }
    }
    return out;
}
struct Route {
    double gain;
    std::string a,b,room,goal;
    unsigned moves;
    bool parent_return,nursery=false;
};
struct Path {
    const World& w;
    const std::map<unsigned,Counts>& departures;
    Population pop,away;
    Counts due,return_places;
    unsigned trial,stock,completed=0,balanced=0;
    Counts totals,reserved;
    std::vector<Counts> recent_births;
    std::set<std::string> hits,possible;
    json trace=json::array();
    std::string stage,pending;
    std::set<std::string> expansion_targets,split_skills;
    unsigned streak=0;
    std::array<unsigned,7> sevens{};
    void assess() {
        sevens.fill(0);
        std::vector<const Member*> full;
        std::set<std::string> available,required;
        bool missing_part=false,paired=false;
        std::map<std::string,std::vector<const Cat*>> finished;
        expansion_targets.clear();
        split_skills.clear();
        for(const auto& g:w.policy.profiles) {
            if(w.scene.strategy=="staged"&&(!g.skills.empty()||!g.passives.empty()))split_skills.insert(g.id);
            for(const auto& id:g.skills)required.insert("a:"+id);
            for(const auto& id:g.passives)required.insert("p:"+id);
            for(unsigned i=0;i<10;++i)if(!g.allowed[i].empty())required.insert(g.id+"/"+slot_names[i]);
        }
        for(const auto& [id,m]:pop)if(m.adult()&&w.planning.at(m.cat.room_id).role!="manual") {
            bool all=true;
            for(unsigned i=0;i<7;++i)if(m.cat.base_stats[i]==7)++sevens[i];else all=false;
            if(all)full.push_back(&m);
            auto sets=traits(m.cat,w.policy);
            for(size_t k=0;k<sets.size();++k) {
                const auto& g=w.policy.profiles[k];
                bool stable=true;
                for(const auto& [key,mass]:sets[k]){
                    available.insert(key.find(':')==std::string::npos?g.id+"/"+key:key);
                    if(mass<1.-1e-12)stable=false;
                }
                if(split_skills.contains(g.id)&&match_profile(m.cat,g).skills_match)split_skills.erase(g.id);
                if(all&&stable&&sets[k].size()==g.skills.size()+g.passives.size()+
                    std::count_if(g.allowed.begin(),g.allowed.end(),[](const auto& s){return !s.empty();}))
                    finished[g.id].push_back(&m.cat);
            }
        }
        for(const auto& key:required)if(!available.contains(key)&&key.find('/')!=std::string::npos)missing_part=true;
        for(const auto* a:full) {
            for(const auto* b:full)if(a!=b&&a->cat.compatibility.at(b->cat.id)>0&&b->cat.compatibility.at(a->cat.id)>0&&
                breeding_pair_in_policy(a->cat,b->cat,w.policy,w.assets)&&kin(*a,*b)<=std::min(.1,w.scene.max_kin)) {
                paired=true;break;
            }
            if(paired)break;
        }
        const bool complete=finished.size()==w.policy.profiles.size();
        if(complete&&w.scene.strategy=="staged")for(const auto& goal:w.policy.profiles) {
            const auto& breeders=finished.at(goal.id);
            const auto young=std::count_if(breeders.begin(),breeders.end(),[&](const Cat* c){
                return c->age&&*c->age<=static_cast<int>(goal.young_max_age);
            });
            const unsigned pairs=(goal.minimum_breeders+1)/2;
            if(breeders.size()<std::max(goal.minimum_carriers,goal.minimum_breeders)||
               young<goal.minimum_young||maximum_ordinary_pairs(breeders,pairs)<pairs)
                expansion_targets.insert(goal.id);
        }
        const std::string next=full.empty()?"start":full.size()==1?"establish":!paired?"outcross":
            missing_part?"mutation":available.size()<required.size()?"recovery":
            !complete?(!split_skills.empty()?"skills":"merge"):
            !expansion_targets.empty()?"expansion":"production";
        if(next!=pending){pending=next;streak=0;}
        if(++streak>=2||stage.empty()||next=="recovery")stage=next;
        ++totals["stage/"+stage];
    }
    double priority(const Cat& x,const Cat& y,const Profile& goal,double related,double focus) const {
        double stats=0.,noise=0.;
        for(unsigned i=0;i<7;++i) {
            const int copies=(x.base_stats[i]==7)+(y.base_stats[i]==7);
            if(copies)stats+=1.+.5*(copies==2)+1./(1.+sevens[i]);
        }
        for(const auto* c:{&x,&y}) {
            for(const auto& s:c->skills)if(!goal.skills.empty()&&!goal.skills.contains(s))noise+=.25;
            for(const auto& s:c->passives)if(!goal.passives.empty()&&!goal.passives.contains(s))noise+=.5;
            for(unsigned i=0;i<10;++i)if(!goal.allowed[i].empty())
                for(const auto& [id,p]:c->parts[i])if(!goal.allowed[i].contains(id))noise+=p;
        }
        if(w.scene.strategy=="kinship")return (1.+stats+focus)*std::exp(-12.*related);
        if(w.scene.strategy=="complement"||stage=="start"||stage=="establish")return stats+.05*focus;
        if(stage=="outcross")return (1.+stats+focus)*std::exp(-12.*related);
        // Preserve the original production/merge ranking unless the caller
        // explicitly requests the experimental shortfall weighting.
        if(stage=="production"||stage=="expansion"){
            if(w.scene.prioritize_stage_gaps&&stage=="expansion"&&expansion_targets.contains(goal.id))focus*=2.;
            return focus*(1.+stats/7.)*std::exp(-4.*related)/(1.+noise);
        }
        if(w.scene.prioritize_stage_gaps&&stage=="skills"&&split_skills.contains(goal.id))
            return 2.*focus*(1.+stats/12.)/(1.+noise);
        if(stage=="recovery")return focus*(1.+stats/24.)/(1.+noise);
        return focus*(1.+stats/12.)/(1.+noise);
    }
    Path(const World& world,unsigned sample,const std::map<unsigned,Counts>& trips):
        w(world),departures(trips),pop(w.initial),trial(sample),stock(w.food){}
    double draw(unsigned day,const std::string& id,const char* event) const {
        return stable_event_uniform(w.scene.seed,trial*w.scene.days+day-1,id,0,event);
    }
    void activate(Member& c,unsigned day) {
        const auto& choices=w.templates;
        const auto pos=std::min(choices.size()-1,size_t(draw(day,c.cat.id,"phenotype")*choices.size()));
        if(!c.generation) {
            // A real kitten keeps its observed sex. Only its future behaviour is resampled.
            auto it=std::find_if(choices.begin(),choices.end(),[&](const auto& id){
                return w.initial.at(id).cat.sex_code==c.cat.sex_code;
            });
            if(it==choices.end())return;
            c.prototype=*it;
            for(size_t j=0;j<choices.size();++j) {
                const auto& id=choices[(pos+j)%choices.size()];
                if(w.initial.at(id).cat.sex_code==c.cat.sex_code){c.prototype=id;break;}
            }
        }
        const auto& model=w.initial.at(c.prototype).cat;
        c.juvenile=false;c.cat.kitten=false;c.cat.breeding_eligible=!c.raw.value("native_no_breed",false);c.cat.fertility=model.fertility;
        for(auto* group:{&pop,&away})for(auto& [id,other]:*group)if(other.cat.alive==true&&!other.juvenile&&id!=c.cat.id) {
            const auto& peer=w.initial.at(other.prototype).cat;
            c.cat.compatibility[id]=peer.id==model.id?0.:model.compatibility.at(peer.id);
            other.cat.compatibility[c.cat.id]=peer.id==model.id?0.:peer.compatibility.at(model.id);
        }
        ++totals["matured"];
    }
    Counts occupancy() const {
        Counts counts;for(const auto& [id,c]:pop)++counts[c.cat.room_id];return counts;
    }
    unsigned returning_to(const std::string& room)const {
        if(away.empty())return 0;
        const auto it=return_places.find(room);
        return it==return_places.end()?0:it->second;
    }
    // Recompute donors each morning. Only achieved routes consume planning slots.
    std::set<std::string> separate_mutations(unsigned day,const std::map<std::string,Goals>& donors,
            Counts& slots,std::set<std::string>& assigned,std::vector<Route>& selected){
        std::set<std::string> protected_pairs;
        if(!w.scene.separate||nursery::goal_count(w.policy)<2||balanced>=w.scene.budget)return protected_pairs;
        std::vector<Member*> members;
        std::vector<nursery::Room> rooms;
        std::vector<std::string> names;
        std::map<std::string,int> indices,locations;
        for(const auto& [id,r]:w.planning){
            const auto& room=w.rooms.at(id);
            locations[id]=static_cast<int>(names.size());
            names.push_back(id);
            const unsigned forecast=reserved.contains(id)?reserved.at(id):0;
            rooms.push_back({r.capacity-std::min(r.capacity,forecast+returning_to(id)),0,room.observed_population,room.comfort,
                r.breeding&&r.safe&&r.pair_capacity&&!room.prevent,r.role=="manual",r.role=="storage"});
        }
        nursery::Layout layout;
        std::vector<bool> pinned,safe_only;
        for(auto& [id,m]:pop){
            indices[id]=static_cast<int>(members.size());
            members.push_back(&m);
            layout.push_back(locations.at(m.cat.room_id));
            pinned.push_back(!m.adult()||m.cat.locked||w.locked.contains(id)||rooms[layout.back()].manual||
                int(day)-m.last_move<=int(w.scene.cooldown));
            safe_only.push_back(protected_stock(m));
        }
        const auto allowed=[&](int i,int r){
            return r==layout[i]||(!pinned[i]&&!rooms[r].manual&&(!safe_only[i]||w.planning.at(names[r]).safe));
        };
        const auto weight=[&](int r,int i,int j){
            const auto& a=*members[i];const auto& b=*members[j];
            if(i==j||a.juvenile||b.juvenile||a.cat.alive!=true||b.cat.alive!=true)return 0.;
            const double aversion=w.rooms.at(names[r]).aversion;
            return a.cat.compatibility.at(b.cat.id)*(aversion==0.?1.:std::clamp(1.-aversion*
                std::clamp((kin(a,b)-.03)*10.526315789473685,0.,1.),0.,1.));
        };
        std::vector<nursery::Pair> pairs;
        for(size_t k=0;k<w.policy.profiles.size();++k){
            const auto& g=w.policy.profiles[k];
            if(!nursery::mutation_goal(g))continue;
            const size_t required=g.skills.size()+g.passives.size()+
                std::count_if(g.allowed.begin(),g.allowed.end(),[](const auto& ids){return !ids.empty();});
            double best=0.;
            int a=-1,b=-1;
            for(const auto& [i,gi]:donors)if(!gi[k].empty()&&!protected_pairs.contains(i)){
                for(const auto& [j,gj]:donors)if(i<j&&!gj[k].empty()&&!protected_pairs.contains(j)){
                    size_t n=gi[k].size();
                    for(const auto& t:gj[k])n+=!gi[k].contains(t.first);
                    if(n!=required)continue;
                    int u=indices.at(i),v=indices.at(j);
                    const auto& x=pop.at(i);const auto& y=pop.at(j);
                    if(rooms[layout[u]].manual||rooms[layout[v]].manual||kin(x,y)>w.scene.max_kin||
                       !breeding_pair_in_policy(x.cat,y.cat,w.policy,w.assets))continue;
                    const double score=x.cat.compatibility.at(j)*y.cat.compatibility.at(i)*
                        std::min(1.,*x.cat.fertility**y.cat.fertility)/(1.+kin(x,y));
                    if(score<=best)continue;
                    for(int r=0;r<int(names.size());++r)
                        if(rooms[r].breed&&allowed(u,r)&&allowed(v,r)&&
                           beta_room_allows_birth(*x.cat.sex_code,*y.cat.sex_code,w.rooms.at(names[r]).allow_same_sex)){
                            best=score;a=u;b=v;break;
                        }
                }
            }
            if(a<0)continue;
            pairs.push_back({a,b,g.id});
            protected_pairs.insert(members[a]->cat.id);
            protected_pairs.insert(members[b]->cat.id);
        }
        protected_pairs.clear();
        if(pairs.size()<2)return protected_pairs;
        auto result=nursery::separate(rooms,pairs,layout,layout,pinned,w.scene.budget-balanced,weight,allowed,
            [&](const auto& x){
                Counts used;
                for(const auto& pair:pairs)if(x[pair.a]==x[pair.b]&&rooms[x[pair.a]].breed){
                    const auto& room=names[x[pair.a]];
                    if(!beta_room_allows_birth(*members[pair.a]->cat.sex_code,*members[pair.b]->cat.sex_code,
                        w.rooms.at(room).allow_same_sex)||++used[room]>w.planning.at(room).pair_capacity)return false;
                }
                return true;
            });
        std::vector<unsigned> counts(rooms.size());
        for(int r:result)++counts[r];
        for(const auto& p:pairs){
            const int r=result[p.a];
            const auto& id=names[r];
            const auto& a=*members[p.a];
            const auto& b=*members[p.b];
            if(r!=result[p.b]||!rooms[r].breed||slots[id]>=w.planning.at(id).pair_capacity||
                weight(r,p.a,p.b)<=0.||weight(r,p.b,p.a)<=0.||
                !beta_room_allows_birth(*a.cat.sex_code,*b.cat.sex_code,w.rooms.at(id).allow_same_sex)||
                rooms[r].comfort+.1*(double(std::max(4u,rooms[r].observed))-std::max(4u,counts[r]))<=1.e-8)continue;
            ++slots[id];
            assigned.insert(p.goal);
            protected_pairs.insert(a.cat.id);
            protected_pairs.insert(b.cat.id);
            selected.push_back({0.,a.cat.id,b.cat.id,id,p.goal,
                unsigned(layout[p.a]!=r)+unsigned(layout[p.b]!=r),false,true});
        }
        for(size_t i=0;i<layout.size();++i)if(layout[i]!=result[i]){
            auto& member=*members[i];
            member.cat.room_id=names[result[i]];member.last_move=day;
            ++balanced;++totals["moves"];++totals["nursery_moves"];
        }
        return protected_pairs;
    }
    json replan(unsigned day) {
        const bool alternate=w.scene.strategy!="daily";
        if(alternate)assess();
        // Recompute missing components from the surviving, mature stock. A
        // newborn may contribute only after selection and maturation.
        std::map<std::string,Goals> donors;
        std::map<std::string,std::vector<double>> shares;
        Counts carriers;
        auto count=occupancy();
        for(const auto& [id,m]:pop)if(m.adult()) {
            if(w.prefer_clean) {
                auto& row=shares[id];
                for(const auto& goal:w.policy.profiles)row.push_back(target_share(m,goal));
            }
            auto g=traits(m.cat,w.policy);
            for(size_t k=0;k<g.size();++k)if(!g[k].empty())++carriers[w.policy.profiles[k].id];
            if(alternate||std::any_of(g.begin(),g.end(),[](const auto& v){return !v.empty();}))donors.emplace(id,std::move(g));
        }
        Counts slots;
        std::set<std::string> assigned;
        std::vector<Route> selected;
        const auto reserved_pairs=separate_mutations(day,donors,slots,assigned,selected);
        if(!reserved_pairs.empty())count=occupancy();
        std::set<std::string> surviving;
        if(w.scene.days>=30)for(const auto& [id,m]:pop)if(m.cat.alive==true)
            surviving.insert(m.definite.begin(),m.definite.end());
        std::vector<Route> proposals;
        const auto movable=[&](const Member& c,const std::string& dest) {
            return c.cat.room_id==dest||(!c.cat.locked&&!w.locked.contains(c.cat.id)&&
                w.planning.at(c.cat.room_id).role!="manual"&&int(day)-c.last_move>int(w.scene.cooldown));
        };
        for(const auto& [a,targets]:donors)for(const auto& [b,other]:pop) {
            if(a==b||!other.adult()||reserved_pairs.contains(a)||reserved_pairs.contains(b))continue;
            const auto& first=pop.at(a);const auto& x=first.cat;const auto& y=other.cat;
            if(!breeding_pair_in_policy(x,y,w.policy,w.assets))continue;
            const double related=kin(first,other);
            if(related>w.scene.max_kin)continue;
            const double ab=x.compatibility.at(b),ba=y.compatibility.at(a);
            if(ab<=0.||ba<=0.)continue;
            for(size_t k=0;k<targets.size();++k)if(!targets[k].empty()||(alternate&&donors.at(b)[k].empty()&&a<b)) {
                auto combined=targets[k];
                if(donors.contains(b)) {
                    const auto& add=donors.at(b)[k];
                    if(!add.empty()&&a>b)continue;
                    // Same-slot alternatives are one objective. Use the better
                    // parent's support, never add two half matches across cats.
                    for(const auto& [key,mass]:add)combined[key]=std::max(combined[key],mass);
                }
                const auto& goal=w.policy.profiles[k];
                if(w.scene.focus_missing&&!(w.scene.prioritize_stage_gaps&&expansion_targets.contains(goal.id))&&
                   (w.scene.days>=30?surviving:hits).contains(goal.id))continue;
                const bool continuing=first.generation||first.archived_kitten||
                    (donors.contains(b)&&!donors.at(b)[k].empty()&&(other.generation||other.archived_kitten));
                const bool complement=combined.size()>targets[k].size()&&combined.size()>donors.at(b)[k].size();
                double support=0.;
                for(const auto& item:combined)support+=item.second;
                double focus=support*(continuing?1.25:1.)*(complement?2.:1.)/(1.+carriers[goal.id]);
                if(w.scene.focus_missing) {
                    // Proxy for the two native retention rounds. Prefer low kinship
                    // or high expected stat sum, and completing a whole profile.
                    double sum=0.;
                    for(size_t i=0;i<7;++i) {
                        const int l=x.base_stats[i].value(),r=y.base_stats[i].value();
                        sum+=w.rules.prefer_higher_stats?std::max(l,r):.5*(l+r);
                    }
                    const size_t required=goal.skills.size()+goal.passives.size()+
                        std::count_if(goal.allowed.begin(),goal.allowed.end(),[](const auto& ids){return !ids.empty();});
                    focus*=(support==required?1.:.35)*
                        (std::exp(-12.*related)+std::exp(std::min(0.,(sum-49.)*.35)));
                }
                if(alternate) {
                    focus=priority(x,y,goal,related,focus);
                    if(focus<=0.)continue;
                }
                if(w.prefer_clean)focus*=1.+.5*(shares.at(a)[k]+shares.at(b)[k]);
                std::string best;double best_score=0.,stay=0.;unsigned cost=0;
                for(const auto& [id,r]:w.planning) {
                    const auto& room=w.rooms.at(id);
                    if(!r.breeding||!r.safe||slots[id]>=r.pair_capacity||r.role=="manual"||room.prevent||
                       !beta_room_allows_birth(*x.sex_code,*y.sex_code,room.allow_same_sex))continue;
                    const unsigned move=(x.room_id!=id)+(y.room_id!=id);
                    if(move&&(balanced+move>w.scene.budget||count[id]+move+reserved[id]+returning_to(id)>r.capacity))continue;
                    if(!movable(first,id)||!movable(other,id))continue;
                    const double comfort=room.comfort+.1*(std::max(4u,room.observed_population)*1.-std::max(4u,count[id]+move));
                    const double avoid=std::clamp(1.-std::clamp((related-.03)*10.526315789473685,0.,1.)*room.aversion,0.,1.);
                    const double factor=avoid*std::sqrt(std::max(0.,comfort));
                    const auto& params=room.inheritance.parameters;
                    const double effect=1.+(!goal.skills.empty()?params[0]:0.)+(!goal.passives.empty()?params[2]:0.);
                    const double score=focus*effect*std::min(1.,ab*factor)*std::min(1.,ba*factor)*
                        std::clamp(*x.fertility * *y.fertility,0.,2.)/(1.+related);
                    if(!move)stay=score;
                    const auto net=score-move*w.scene.move_cost;
                    if(net>best_score||(net==best_score&&move<cost)) {
                        best_score=net;best=id;cost=move;
                    }
                }
                const bool parent_return=(first.parents.contains(b)&&donors.contains(b)&&!donors.at(b)[k].empty())||
                    other.parents.contains(a);
                if(!best.empty()&&(!cost||best_score>stay+1e-9))
                    proposals.push_back({cost?best_score-stay:best_score,a,b,best,goal.id,cost,parent_return});
            }
        }
        std::stable_sort(proposals.begin(),proposals.end(),[&](const auto& a,const auto& b){
            if(w.scene.prefer_parent&&a.parent_return!=b.parent_return)return a.parent_return;
            return a.gain>b.gain;
        });
        std::set<std::string> used;
        unsigned moves=0;
        for(const auto& route:proposals) {
            const auto& r=w.planning.at(route.room);
            if(used.contains(route.a)||used.contains(route.b)||assigned.contains(route.goal)||
               balanced+moves+route.moves>w.scene.budget||slots[r.id]>=r.pair_capacity||
               (route.moves&&count[r.id]+route.moves+reserved[r.id]+returning_to(r.id)>r.capacity))continue;
            ++slots[r.id];assigned.insert(route.goal);
            for(const auto& id:{route.a,route.b}) {
                used.insert(id);auto& c=pop.at(id);
                if(c.cat.room_id==route.room)continue;
                --count[c.cat.room_id];++count[r.id];c.cat.room_id=r.id;c.last_move=day;++moves;
            }
            selected.push_back(route);
        }
        json events=json::array();
        for(const auto& route:selected) {
            const auto& a=pop.at(route.a);const auto& b=pop.at(route.b);
            const auto k=std::find_if(w.policy.profiles.begin(),w.policy.profiles.end(),
                [&](const Profile& p){return p.id==route.goal;})-w.policy.profiles.begin();
            const auto contributes=[&](const Member& m){
                return donors.contains(m.cat.id)&&!donors.at(m.cat.id)[k].empty();
            };
            const bool archived=(a.archived_kitten&&contributes(a))||(b.archived_kitten&&contributes(b));
            const bool intermediate=(a.generation&&contributes(a))||(b.generation&&contributes(b));
            const bool backcross=a.parents.contains(route.b)||b.parents.contains(route.a);
            totals["archived_kitten_routes"]+=archived;
            totals["intermediate_routes"]+=intermediate;totals["parent_backcross_routes"]+=backcross;
            events.push_back({{"a",route.a},{"b",route.b},{"room",route.room},{"goal",route.goal},
                {"moves",route.moves},{"intermediate",intermediate},{"archived_kitten",archived},
                {"parent_backcross",backcross},{"kinship",kin(a,b)}});
            if(route.nursery)events.back()["nursery"]=true;
            if(w.scene.compare_purity&&!trial)
                events.back()["target_slot_share"]=.5*(target_share(a,w.policy.profiles[k])+target_share(b,w.policy.profiles[k]));
            if(!trial)for(const auto& id:{route.a,route.b})if(donors.contains(id))
                for(const auto& [key,mass]:donors.at(id)[k])if(mass<1.)
                    events.back()["partial_donor_slots"][id][key]=mass;
        }
        totals["moves"]+=moves;
        return events;
    }
    void retain(const night::Child& baby,unsigned day,unsigned serial,json& kept) {
        const auto ids=json::parse(baby.candidate.event_id);
        const auto& a=pop.at(ids[0].get<std::string>());const auto& b=pop.at(ids[1].get<std::string>());
        Member m;
        m.parents={a.cat.id,b.cat.id};m.self=.5*(1.+baby.native_coi);
        m.visitor_line=a.visitor_line||b.visitor_line;
        if(m.visitor_line){
            ++totals["visitor_line_retained"];
            if(w.adopted.contains(a.cat.id)||w.adopted.contains(b.cat.id))++totals["visitor_parent_retained"];
            totals.try_emplace("first/visitor_line",day);
        }
        m.generation=1+std::max(a.generation,b.generation);m.juvenile=true;
        auto& c=m.cat;
        c.id="sim/"+std::to_string(day)+"/"+std::to_string(serial);
        c.room_id=baby.candidate.room_id;c.alive=true;c.age=0;c.breeding_eligible=false;
        const auto& models=w.templates;
        auto index=std::min(models.size()-1,size_t(draw(day,baby.candidate.id,"phenotype")*models.size()));
        m.prototype=models[index];
        const auto& model=w.initial.at(m.prototype).cat;
        c.sex_code=model.sex_code;c.sex=model.sex;c.breeding_type=model.breeding_type;c.fertility=model.fertility;
        for(size_t i=0;i<7;++i)c.base_stats[i]=baby.candidate.base_stats[i];
        c.skills=baby.active;c.passives=baby.passive;
        auto& raw=m.raw;
        raw["active_skill_slots"]=c.skills;
        raw["passive_slots"]=json::array();
        for(const auto& skill:c.passives)raw["passive_slots"].push_back({{"id",skill},{"tier",1}});
        raw["native_has_class_active"]=false;raw["native_has_class_passive"]=false;
        raw["physical_parts"]=json::array();
        totals["resolved_from_one_parent"]+=baby.resolved_from_one_parent;
        // Carry only unique, resolved inherited parts. A missing raw definition
        // must remain missing in descendants, including both sides of a pair.
        static const std::array<std::vector<std::string>,10> names{{{"head"},{"body"},{"tail"},{"mouth"},{"fur"},
            {"arm_left","arm_right"},{"leg_left","leg_right"},{"eye_left","eye_right"},
            {"brow_left","brow_right"},{"ear_left","ear_right"}}};
        for(size_t i=0;i<10;++i) {
            if(baby.unresolved[i]) {++totals["unknown_parts"];continue;}
            c.parts[i][baby.inherited[i]]=1.;
            std::optional<json> definition;bool conflict=false;
            for(const Member* source:{&a,&b})for(const auto& part:source->raw.at("physical_parts")) {
                if(std::find(names[i].begin(),names[i].end(),part.at("slot").get<std::string>())==names[i].end())continue;
                if(std::string(slot_names[i])+":"+std::to_string(part.at("part_id").get<unsigned>())!=baby.inherited[i])continue;
                if(!part.contains("native_definition_type"))continue;
                if(definition&&(definition->at("birth_defect")!=part.at("birth_defect")||
                    definition->at("native_definition_type")!=part.at("native_definition_type")))conflict=true;
                definition=part;
            }
            if(definition&&!conflict) {
                c.defect_known_mass[i]=1.;
                if(definition->at("birth_defect")==true)c.defect_parts[i][baby.inherited[i]]=1.;
                for(const auto& slot:names[i]) {
                    (*definition)["slot"]=slot;raw["physical_parts"].push_back(*definition);
                }
            }
        }
        // Away cats still belong to the pedigree. Update both directions so
        // they can meet kittens born during their absence after returning.
        for(auto* group:{&pop,&away})for(auto& [id,other]:*group)if(other.cat.alive==true) {
            const double f=.5*(kin(a,other)+kin(b,other));
            raw["native_pair_kinship"][id]=f;other.raw["native_pair_kinship"][c.id]=f;
        }
        if(baby.in_policy) {
            if(baby.all7)totals.try_emplace("first/all7",day);
            for(size_t i=0;i<w.policy.profiles.size();++i) {
                const auto& goal=w.policy.profiles[i].id;
                if(baby.lower[i]) {
                    const auto& profile=w.policy.profiles[i];
                    if(w.scene.compare_purity&&(!profile.skills.empty()||!profile.passives.empty())) {
                        m.skill_hit=true;
                        // Check only channels requested by this Profile. An
                        // unrelated passive does not pollute an active-only goal.
                        if((profile.skills.empty()||c.skills==profile.skills)&&
                           (profile.passives.empty()||c.passives==profile.passives))m.clean_hit=true;
                    }
                    m.definite.insert(goal);hits.insert(goal);++totals["hit/"+goal];
                    totals.try_emplace("first/target/"+goal,day);
                    if(baby.all7)totals.try_emplace("first/profile/"+goal,day);
                }
                if(baby.upper[i]){possible.insert(goal);m.possible.insert(goal);}
            }
            if(w.policy.all7&&baby.all7){m.definite.insert("all7");m.possible.insert("all7");hits.insert("all7");possible.insert("all7");}
        }
        if(m.generation>=2)++totals["later_generation_retained"];
        if(m.generation>=3)++totals["third_or_later_retained"];
        if(a.parents.contains(b.cat.id)||b.parents.contains(a.cat.id))++totals["parent_backcross_retained"];
        ++totals["retained"];
        if(w.scene.compare_purity) {
            totals["skill_hits"]+=m.skill_hit;
            totals["clean_skill_hits"]+=m.clean_hit;
            if(m.clean_hit)totals.try_emplace("first/clean_skill",day);
        }
        if(trial==0)kept.push_back({{"id",c.id},{"parents",m.parents},{"generation",m.generation},
            {"room",c.room_id},{"active",c.skills},{"passive",c.passives},{"coi",baby.native_coi}});
        if(!trial&&w.scene.mutation_report)kept.back()["confirmed_profiles"]=m.definite;
        if(!trial&&m.visitor_line)kept.back()["visitor_line"]=true;
        if(!trial)for(const auto& part:raw.at("physical_parts"))if(part.at("slot")=="mouth")kept.back()["mouth"]=part;
        const auto id=c.id;pop.emplace(id,std::move(m));
    }
    // Simulated morning management only. Never generate runtime discard actions.
    bool protected_stock(const Member& m) const {
        const auto& c=m.cat;
        if(c.disposal_blocked||c.retired||c.needs_care()||w.assets.at("protected_cats").contains(c.id)||!w.policy.asset_library_initialized||
            !w.policy.allows_live_discard(c.breeding_type)||m.juvenile||!m.possible.empty()||
            !c.skills_known||!c.passives_known||!c.age)return true;
        if(w.policy.all7&&std::all_of(c.base_stats.begin(),c.base_stats.end(),[](auto v){return !v||*v>=7;}))return true;
        for(const auto& id:c.skills)if(w.policy.valuable_skills.contains(id))return true;
        for(const auto& id:c.passives)if(w.policy.valuable_passives.contains(id))return true;
        for(const auto& g:traits(c,w.policy))if(!g.empty())return true;
        for(size_t i=0;i<c.parts.size();++i) {
            if(c.parts[i].empty()&&(!w.policy.valuable_parts[i].empty()||
                std::any_of(w.policy.profiles.begin(),w.policy.profiles.end(),[&](const Profile& g){return !g.allowed[i].empty();})))return true;
            for(const auto& [part,mass]:c.parts[i])if(mass>0.&&w.policy.valuable_parts[i].contains(part))return true;
        }
        return false;
    }
    json manage(unsigned day) {
        json removed=json::array();
        auto counts=occupancy();
        unsigned living=0;
        std::vector<std::string> dead,eligible,transfer;
        for(const auto& [id,m]:pop) {
            const auto& c=m.cat;
            living+=c.alive==true;
            if(c.locked||w.locked.contains(id)||(day==1&&w.adopted.contains(id))||w.planning.at(c.room_id).role=="manual"||
                (day==1&&w.first_moves&&std::any_of(w.first_moves->begin(),w.first_moves->end(),
                    [&](const auto& a){return a.at("subject_id")==id;})))continue;
            if(c.alive==false) { if(!c.disposal_blocked)dead.push_back(id); }
            else if(!protected_stock(m))eligible.push_back(id);
            else if(!m.juvenile)transfer.push_back(id);
        }
        const auto erase=[&](const std::string& id,const char* reason) {
            --counts[pop.at(id).cat.room_id];
            if(!trial)removed.push_back({{"id",id},{"reason",reason}});
            ++totals[reason];pop.erase(id);
        };
        for(const auto& id:dead)erase(id,"cleaned_dead");
        // Rolling per-room demand uses only previously retained offspring.
        // Reserve places for arrivals, never discard based on a forecast.
        reserved.clear();
        if(w.scene.forecast&&!recent_births.empty())for(const auto& [id,room]:w.planning) {
            if(!room.breeding||room.role=="manual"||w.rooms.at(id).prevent)continue;
            unsigned n=0;
            for(const auto& past:recent_births)if(past.contains(id))n+=past.at(id);
            const auto samples=static_cast<unsigned>(recent_births.size());
            reserved[id]=std::min(room.capacity,(n*w.scene.forecast+samples-1)/samples);
        }
        const auto excess=[&](const std::string& room){return counts[room]>w.planning.at(room).capacity;};
        // Prefer retaining breeding and expedition options. Age alone never selects a cat.
        std::stable_sort(eligible.begin(),eligible.end(),[&](const auto& a,const auto& b){
            const auto& x=pop.at(a);const auto& y=pop.at(b);
            if(x.adult()!=y.adult())return !x.adult();
            if((x.cat.expedition_eligible==true)!=(y.cat.expedition_eligible==true))
                return x.cat.expedition_eligible!=true;
            if(x.self!=y.self)return x.self>y.self;
            return a<b;
        });
        // Both arms share the same capacity relief policy. Leave the initial
        // transfer sequence intact and charge all moves against one daily budget.
        balanced=0;
        if(day>1) {
            transfer.insert(transfer.begin(),eligible.begin(),eligible.end());
            // Resolve present overcrowding before reserving space. A forecast
            // cannot consume the last usable destination of a displaced resident.
            for(bool early:{false,true})for(const auto& id:transfer) {
                if(balanced>=w.scene.budget)break;
                auto& m=pop.at(id);
                auto& from=m.cat.room_id;
                if(early==excess(from)|| (early&&!w.scene.forecast))continue;
                if((early&&counts[from]+reserved[from]<=w.planning.at(from).capacity)||
                    int(day)-m.last_move<=int(w.scene.cooldown))continue;
                // Preserve the final two residents. Early moves only
                // target surplus adults and never move protected assets.
                if(early&&(protected_stock(m)||!m.adult()||counts[from]<=2))continue;

                const PlanningRoom* best=nullptr;
                for(const auto& [key,room]:w.planning) {
                    if(room.role=="manual"||counts[key]+returning_to(key)+(early?reserved[key]:0u)>=room.capacity||(!room.safe&&protected_stock(m)))continue;
                    if(early&&!w.rooms.at(key).prevent)continue;
                    const auto free=[&](const auto& r) {
                        return int(r.capacity)-int(counts[r.id])-int(reserved[r.id])-int(returning_to(r.id));
                    };
                    if(!best||free(room)>free(*best))best=&room;
                }
                if(!best)continue;
                if(early)++totals["preventive_moves"];
                if(!trial)removed.push_back({{"id",id},{"reason","relocate"},{"preventive",early},{"from",from},{"to",best->id}});
                --counts[from];from=best->id;++counts[from];m.last_move=day;++balanced;
            }
            totals["moves"]+=balanced;totals["relocations"]+=balanced;
        }
        unsigned budget=w.scene.discard_budget;
        for(const auto& id:eligible) {
            if(!budget||living<=1)break;
            if(!pop.contains(id))continue;
            if(living+away.size()+w.boxed.size()<=w.scene.limit)break;
            if(!w.policy.profiles.empty()){
                House current;
                for(const auto& [key,m]:pop)if(w.planning.at(m.cat.room_id).role!="manual")
                    current.cats.push_back(m.cat);
                const auto stock_before=donor_stock(current,w.policy);
                std::erase_if(current.cats,[&](const Cat& c){return c.id==id;});
                if(!stock_loss(stock_before,donor_stock(current,w.policy)).empty())continue;
            }
            erase(id,"discarded");--living;--budget;
        }
        unsigned over=0;
        for(const auto& [room,n]:counts)if(excess(room))over+=n-w.planning.at(room).capacity;
        totals["unresolved_room_days"]+=over>0;
        totals["unresolved_limit_days"]+=living+away.size()+w.boxed.size()>w.scene.limit;
        return removed;
    }
    bool advance(unsigned day,bool adaptive,bool follow_up) {
        const unsigned prior_moves=w.scene.mutation_report?totals["moves"]:0;
        json travel;
        if(!departures.empty()) {
            if(departures.contains(day))for(const auto& [id,end]:departures.at(day)) {
                if(!pop.contains(id)||pop.at(id).cat.alive!=true) {
                    ++totals["missed_departures"];
                    if(!trial)travel["missed"].push_back(id);
                    continue;
                }
                const auto& room=pop.at(id).cat.room_id;
                if(!trial)travel["departed"][id]=room;
                ++return_places[room];
                due.emplace(id,end);
                away.insert(pop.extract(id));
                ++totals["departures"];
            }
            if(!trial)travel["away_until"]=due;
        }
        const unsigned refill=w.scene.refill_interval&&day%w.scene.refill_interval==0?w.scene.refill:0;
        stock=std::min(w.capacity,stock+w.scene.supply+refill);
        auto removed=w.scene.managed?manage(day):json::array();
        unsigned living=0,demand=0;
        json exemptions=json::object();
        for(const auto& [id,c]:pop)if(c.cat.alive==true){
            ++living;
            const auto reason=food_exemption(c.raw,w.rules.game_build_id);
            if(reason.empty())++demand;
            else if(!trial)exemptions[id]=reason;
        }
        if(w.scene.managed)totals["reserve_shortfall_days"]+=demand+w.scene.reserve>stock;
        if(stock<demand||(living==0&&away.empty())){++totals[living?"food_stop":"extinction_stop"];return false;}
        if(pop.size()+away.size()>512){++totals["population_budget_stop"];return false;}
        if(!departures.empty())totals["away_cat_nights"]+=static_cast<unsigned>(away.size());
        totals["consumed"]+=demand;
        totals["exempt_cat_nights"]+=living-demand;
        stock-=demand;
        json routes=json::array();
        if(!w.scene.managed)balanced=0;
        if(follow_up&&day>1)routes=replan(day);
        else if(adaptive&&w.first_moves) {
            // Later re-planning, if enabled, uses the same policy in both arms.
            if(day==1)for(const auto& action:*w.first_moves) {
                auto& m=pop.at(action.at("subject_id").get<std::string>());
                m.cat.room_id=action.at("target_room").get<std::string>();
                m.last_move=day;
                ++totals["moves"];
            }
        } else if(adaptive)routes=replan(day);
        std::map<std::string,std::vector<night::Resident>> residents;
        for(const auto& [id,m]:pop)
            residents[m.cat.room_id].push_back({&m.cat,&m.raw,beta_skill_share_passive(m.raw.at("passive_slots")),!m.juvenile});
        const auto competitions=night::prepare(w.rooms,residents);
        const auto result=night::simulate(w.rooms,competitions,w.selection,w.rules,w.policy,w.assets,trial*w.scene.days+day-1,w.scene.seed,true);
        totals["candidates"]+=static_cast<unsigned>(result.children.size());
        if(w.scene.mutation_report){
            std::set<std::string> events;
            for(const auto& child:result.children){
                events.insert(child.candidate.event_id);
                for(size_t i=0;i<w.policy.profiles.size();++i)if(child.in_policy&&child.lower[i]){
                    const auto& id=w.policy.profiles[i].id;
                    ++totals["generated/"+id];
                    totals.try_emplace("first/generated/"+id,day);
                }
            }
            // Follow the reselected parents as well as any fixed watch list.
            std::set<std::string> route_rooms;
            for(const auto& route:routes){
                const auto goal=route.at("goal").get<std::string>();
                route_rooms.insert(route.at("room").get<std::string>());
                ++totals["planned/"+goal];
                auto a=route.at("a").get<std::string>(),b=route.at("b").get<std::string>();
                if(b<a)std::swap(a,b);
                if(events.contains(json::array({a,b}).dump()))++totals["planned_birth_events/"+goal];
            }
            if(route_rooms.size()>1)++totals["multi_room_nights"];
            std::set<std::string> watch_rooms;
            for(const auto& [label,pair]:w.scene.watched){
                const auto& [a,b]=pair;
                if(!pop.contains(a)||!pop.contains(b)||!pop.at(a).adult()||!pop.at(b).adult())continue;
                const auto& room=pop.at(a).cat.room_id;
                if(room!=pop.at(b).cat.room_id)continue;
                ++totals["together/"+label];
                totals["occupancy/"+label]+=static_cast<unsigned>(residents.at(room).size());
                const auto& x=pop.at(a).cat;
                const auto& y=pop.at(b).cat;
                const auto& model=w.rooms.at(room);
                const auto& comp=competitions.at(room);
                const auto index=[&](const Cat& cat){
                    return std::find_if(comp.population.begin(),comp.population.end(),
                        [&](const auto& resident){return resident.cat==&cat;})-comp.population.begin();
                };
                const auto i=index(x),j=index(y);
                if(comp.comfort_factor>0&&!model.prevent&&*x.fertility>0&&*y.fertility>0&&
                    beta_room_allows_birth(*x.sex_code,*y.sex_code,model.allow_same_sex)&&
                    comp.scores.at(i).at(j)>0&&comp.scores.at(j).at(i)>0){
                    ++totals["productive/"+label];watch_rooms.insert(room);
                }
                if(events.contains(json::array({a,b}).dump())){
                    ++totals["birth_events/"+label];
                    totals.try_emplace("first/birth_event/"+label,day);
                }
            }
            if(watch_rooms.size()>1)++totals["separate_nights"];
        }
        json kept=json::array();
        unsigned serial=0;
        Counts arrivals;
        for(const auto& id:result.selected.retained_ids) {
            const auto it=std::find_if(result.children.begin(),result.children.end(),[&](const auto& c){return c.candidate.id==id;});
            if(it==result.children.end())throw std::runtime_error("Unknown retained child");
            const auto parents=json::parse(it->candidate.event_id);
            for(const auto& route:routes)if((route.at("a")==parents[0]&&route.at("b")==parents[1])||
                (route.at("b")==parents[0]&&route.at("a")==parents[1])) {
                ++totals["route_retained"];
                if(route.at("intermediate")==true)++totals["intermediate_route_retained"];
                if(route.at("parent_backcross")==true)++totals["parent_backcross_route_retained"];
            }
            ++arrivals[it->candidate.room_id];
            retain(*it,day,serial++,kept);
        }
        if(w.scene.forecast) {
            recent_births.push_back(std::move(arrivals));
            if(recent_births.size()>w.scene.forecast)recent_births.erase(recent_births.begin());
        }
        json died=json::array(),matured=json::array();
        for(auto& [id,m]:pop)if(m.cat.alive==true) {
            ++*m.cat.age;
            const auto risk=std::clamp(w.scene.hazard-w.scene.hazard_per_health*w.health.at(m.cat.room_id),0.,1.);
            if(m.cat.injured==true&&draw(day,id,"recovery")<w.scene.healing){
                m.cat.injured=false;m.raw["injured"]=false;++totals["assumed_recoveries"];
            }
            if(*m.cat.age>=int(w.scene.senior)&&draw(day,id,"mortality")<risk) {
                m.cat.alive=false;m.cat.breeding_eligible=false;++totals["deaths"];died.push_back(id);
            } else if(m.juvenile&&*m.cat.age>=int(w.scene.maturity)) {
                activate(m,day);if(!m.juvenile)matured.push_back(id);
            }
        }
        if(!away.empty()) {
            auto present=occupancy();
            for(auto it=due.begin();it!=due.end();) {
                if(it->second!=day){++it;continue;}
                const auto& id=it->first;
                const auto& room=away.at(id).cat.room_id;
                --return_places.at(room);
                if(++present[room]>w.planning.at(room).capacity)++totals["crowded_returns"];
                if(!trial)travel["returned"][id]=room;
                pop.insert(away.extract(id));
                ++totals["returns"];
                it=due.erase(it);
            }
        }
        const auto counts=occupancy();
        unsigned overflow=0;
        for(const auto& [id,count]:counts)if(count>w.planning.at(id).capacity)overflow+=count-w.planning.at(id).capacity;
        totals["over_capacity_days"]+=overflow>0;
        if(trial==0)trace.push_back({{"night",day},{"food",stock},{"food_demand",demand},{"food_exemptions",exemptions},{"population",pop.size()},{"routes",routes},
            {"candidates",result.children.size()},{"kept",kept},{"deaths",died},{"matured",matured},
            {"occupancy",counts},{"over_capacity",overflow}});
        if(!trial&&w.scene.mutation_report)trace.back()["daily_moves"]=totals["moves"]-prior_moves;
        if(!trial&&!departures.empty()) {
            travel["fed"]=demand;
            trace.back()["expedition"]=std::move(travel);
        }
        if(!trial&&w.scene.forecast)trace.back()["forecast_places"]=reserved;
        if(!trial&&!stage.empty())trace.back()["stage"]=stage;
        if(!trial&&w.scene.strategy=="staged"&&!stage.empty()){
            trace.back()["stage_signal"]=pending;
            trace.back()["expansion_targets"]=expansion_targets;
            if(pending=="skills")trace.back()["split_skills"]=split_skills;
        }
        if(!trial&&w.scene.managed)trace.back()["morning_actions"]=std::move(removed);
        completed=day;return true;
    }
    Counts summary() const {
        Counts out=totals;
        out["days"]=completed;out["food"]=stock;
        if(w.scene.compare_purity)for(const auto* key:{"skill_hits","clean_skill_hits","skill_alive","clean_skill_alive"})
            out.try_emplace(key,0);
        if(!w.adopted.empty()){
            out["initial_adoptions"]=static_cast<unsigned>(w.adopted.size());
            for(const auto* key:{"visitors_alive","visitor_line_alive","visitor_parent_retained","visitor_line_retained"})
                out.try_emplace(key,0);
        }
        if(!departures.empty()){
            out["still_away"]=static_cast<unsigned>(away.size());
            for(const auto* key:{"departures","returns","missed_departures","crowded_returns","away_cat_nights"})
                out.try_emplace(key,0);
        }
        out["coverage_lower"]=static_cast<unsigned>(hits.size());out["coverage_upper"]=static_cast<unsigned>(possible.size());
        std::set<std::string> low,high;
        for(const auto& [id,c]:pop)if(c.cat.alive==true) {
            if(w.scene.mutation_report)for(const auto& goal:c.definite){
                ++out["alive/"+goal];
                if(c.adult())++out["mature/"+goal];
            }
            low.insert(c.definite.begin(),c.definite.end());
            high.insert(c.possible.begin(),c.possible.end());
            ++out["living"];out["juveniles"]+=c.juvenile;
            if(w.scene.compare_purity){
                out["skill_alive"]+=c.skill_hit;
                out["clean_skill_alive"]+=c.clean_hit;
            }
            if(c.visitor_line)++out[w.adopted.contains(id)?"visitors_alive":"visitor_line_alive"];
        }
        out["surviving_lower"]=unsigned(low.size());out["surviving_upper"]=unsigned(high.size());
        return out;
    }
};
struct Aggregate {
    std::map<std::string,std::vector<unsigned>> first;
    std::map<std::string,double> sums;
    unsigned completed=0;
    void add(const Counts& counts,unsigned horizon) {
        completed+=counts.at("days")==horizon;
        for(const auto& [key,value]:counts) {
            if(key.starts_with("first/"))first[key].push_back(value);
            else sums[key]+=value;
        }
    }
    json report(unsigned trials) const {
        json means=json::object();for(const auto& [key,value]:sums)means[key]=value/trials;
        json milestones=json::object();
        for(auto [key,values]:first) {
            std::sort(values.begin(),values.end());
            const auto percentile=[&](unsigned p) {
                const auto rank=(p*trials+99)/100;
                return rank>values.size()?json(nullptr):json(values[rank-1]);
            };
            milestones[key]={{"reached",values.size()},{"rate",double(values.size())/trials},
                {"p50",percentile(50)},{"p90",percentile(90)}};
        }
        const auto slots=10.*means.value("retained",0.);
        return {{"completed",completed},{"completion_rate",double(completed)/trials},
                {"mean_nights",means.value("days",0.)},{"stops",{{"food",sums.contains("food_stop")?sums.at("food_stop"):0.},
                {"extinction",sums.contains("extinction_stop")?sums.at("extinction_stop"):0.},
                {"population_budget",sums.contains("population_budget_stop")?sums.at("population_budget_stop"):0.}}},
                {"means_through_stop",means},{"milestones",milestones},
                {"unresolved_part_fraction",slots>0.?json(means.value("unknown_parts",0.)/slots):json(nullptr)}};
    }
};
using Endpoints=std::array<std::vector<Counts>,2>;
json run(const World& world,const World* projection,bool follow_up,
         const std::map<unsigned,Counts>& trips,Endpoints* endpoints) {
    json report;
    std::map<unsigned,std::vector<Counts>> baseline;
    std::map<unsigned,std::vector<double>> differences;
    for(bool adaptive:{false,true}) {
        std::map<unsigned,Aggregate> windows;
        json trace;
        // Workers share only the immutable world. Reduce in trial order so
        // worker count cannot change a paired decision or the recorded trace.
        std::vector<std::map<unsigned,Counts>> outcomes(world.scene.trials);
        night::parallel_trials(world.scene.trials,world.scene.workers,[&](unsigned trial) {
            Path path(adaptive&&projection?*projection:world,trial,trips);
            bool running=true;
            for(unsigned day=1;day<=world.scene.days;++day) {
                if(running)running=path.advance(day,adaptive,follow_up);
                if(day==7||day==14||day==30||day==60||day==100||day==300||day==1000)outcomes[trial][day]=path.summary();
            }
            if(!trial)trace=std::move(path.trace);
        });
        for(unsigned trial=0;trial<world.scene.trials;++trial) {
            for(auto& [day,metrics]:outcomes[trial]) {
                windows[day].add(metrics,day);
                if(endpoints&&day==world.scene.days)(*endpoints)[adaptive].push_back(metrics);
                if(!adaptive)baseline[day].push_back(metrics);
                else {
                    auto& prior=baseline.at(day).at(trial);
                    // With no moves both branches share even latent outcomes.
                    const double net=!projection&&metrics["moves"]==prior["moves"]&&metrics["moves"]==metrics["relocations"]?0.:
                        double(metrics["coverage_lower"])-prior["coverage_upper"]
                            +(day>=30?double(metrics["surviving_lower"])-prior["surviving_upper"]:0.)
                            -world.scene.move_cost*(double(metrics["moves"])-prior["moves"])
                            -world.scene.discard_cost*(double(metrics["discarded"])-prior["discarded"]);
                    differences[day].push_back(net);
                }
            }
        }
        auto& branch=report[adaptive?"daily":"fixed"];
        if(world.scene.mutation_report){
            auto& metrics=branch["mutation_trials"]=json::array();
            for(const auto& series:outcomes)metrics.push_back(series.at(world.scene.days));
        }
        branch["first_path"]=std::move(trace);
        for(const auto& [day,window]:windows)branch[std::to_string(day)]=window.report(world.scene.trials);
    }
    for(const auto& [day,values]:differences) {
        double sum=0.,ss=0.;
        for(double value:values){sum+=value;ss+=value*value;}
        const double n=double(values.size()),mean=sum/n;
        const double se=n>1.?std::sqrt(std::max(0.,ss-sum*mean)/(n*(n-1.))):0.;
        const auto key=std::to_string(day);
        const bool complete=report["daily"][key]["completed"]==values.size()&&report["fixed"][key]["completed"]==values.size();
        const auto& ref=report["fixed"][key]["means_through_stop"];
        const auto& alt=report["daily"][key]["means_through_stop"];
        const bool trips_ok=alt.value("missed_departures",0.)==0.&&ref.value("missed_departures",0.)==0.&&
            alt.value("crowded_returns",0.)==0.;
        const bool within=trips_ok&&(!world.scene.managed||(alt.value("unresolved_limit_days",0.)==0.&&
            alt.value("reserve_shortfall_days",0.)==0.&&
            alt.value("unresolved_room_days",0.)<=ref.value("unresolved_room_days",0.)));
        report["comparison"][key]={{"complete",complete},{"resource_guard",within},{"net_lower",mean},
            {"paired_standard_error",n>1.?json(se):json(nullptr)},
            {"robust_coverage_gain",complete&&within&&n>1.&&mean>2.*se}};
    }
    return report;
}
}
namespace autohouse {
void validate_population_scenario(const json& config) { (void)Scenario(config); }
nlohmann::json simulate_population(const nlohmann::json& snapshot,const Policy& policy,
    const PlannerSettings& settings,const RuleSet& rules,const nlohmann::json& config,const json* first_moves,const PopulationProjection* projection) {
    const Scenario scene(config);
    if(scene.separate&&(first_moves||projection))
        throw std::runtime_error("Mutation separation is limited to independent offline population trials");
    if(scene.compare_purity&&(first_moves||projection||std::none_of(policy.profiles.begin(),policy.profiles.end(),
            [](const Profile& p){return !p.skills.empty()||!p.passives.empty();})))
        throw std::runtime_error("Skill purity needs a standalone simulation with an active or passive skill target");
    World world(snapshot,policy,rules,scene,settings,first_moves);
    std::optional<World> without;
    json admitted;
    if(scene.admissions){
        without.emplace(world);
        admitted=world.admit(snapshot,settings);
        if(admitted.empty())without.reset();
    }
    std::optional<World> projected;
    if(projection) {
        if(!first_moves||projection->capacity<world.food||!projection->capacity||projection->capacity>100000)
            throw std::runtime_error("Invalid projected stock or missing movement sequence");
        projected.emplace(world);
        projected->capacity=projection->capacity;
        json view={{"game_build_id",rules.game_build_id},{"rooms",projection->rooms},
            {"native_initial_active_pool",snapshot.at("native_initial_active_pool")}};
        if(snapshot.contains("birth_enhancements"))view["birth_enhancements"]=snapshot.at("birth_enhancements");
        if(snapshot.contains("house_type"))view["house_type"]=snapshot.at("house_type");
        projected->rooms=night::read_rooms(view,rules);
        if(projected->rooms.size()!=world.rooms.size())throw std::runtime_error("Missing projected room");
        projected->selection.clear();
        for(const auto& [id,r]:projected->rooms) {
            if(r.observed_population!=world.rooms.at(id).observed_population)
                throw std::runtime_error("Population applied twice");
            projected->selection.push_back(r.selection);
        }
    }
    const bool compare=!scene.departures.empty()&&config.value("compare_staying_home",false);
    const bool follow=first_moves&&config.value("replan_after_first",false);
    Endpoints outcomes;
    json report={{"model","offline_dynamic_scenario_v1"},{"game_writes",false},{"execution_eligible",false},
        {"calibrated",false},{"scenario",config},{"save_id",snapshot.at("save_id")},{"day",snapshot.at("day")},
        {"archive_source",snapshot.at("source")},{"game_build_id",snapshot.at("game_build_id")},
        {"assumptions",{"Pre-birth living cohort, one unit unless a verified zero multiplier applies. Supply before feeding; stop before shortage.",
        scene.managed?"Morning cleanup and policy-limited simulated removals. Births may exceed capacity.":
            "Dead residents occupy space. Births may exceed planned capacity. No disposal.",
            "From night 30 score cumulative and surviving newborn coverage, less net movement and discard costs.",
        "Maturity and senior mortality are sensitivity inputs. New adult behaviour resampled from archived adult templates.",
        "Complementary donor co-location does not guarantee a pairing. Only retained offspring re-enter the population."}},
        {"branches",run(world,projected?&*projected:nullptr,follow,scene.departures,compare||without||scene.compare_purity?&outcomes:nullptr)}};
    report["uncalibrated_sensitivity"]={{"hazard_per_health",scene.hazard_per_health},
        {"daily_recovery_chance",scene.healing},{"expedition_interval",scene.refill_interval},
        {"expedition_supply",scene.refill},{"daily_supply",scene.supply},{"senior_mortality",scene.hazard}};
    for(const auto& profile:world.policy.profiles)report["tracked_profiles"].push_back(profile.id);
    if(!world.boxed.empty()){
        report["assumed_away_ids"]=world.boxed;
        report["assumptions"].push_back("Already boxed cats stay outside the simulation for its full duration, including controls. No departure, return or adventure outcome inferred.");
    }
    if(!scene.departures.empty())report["assumptions"].push_back(
        "Player-selected departures use the initial pre-staging eligibility. Away cats do not eat, age, die or breed. "
        "They return unchanged to their departure rooms after the last night. No adventure effects or rewards.");
    if(projection)report["food_capacity"]={{"original",world.capacity},{"proposed",projection->capacity}};
    if(first_moves) {
        report["initial_moves"]=*first_moves;
        report["branches"]["proposed"]=std::move(report["branches"]["daily"]);
        report["branches"].erase("daily");
    }
    const auto contrast=[&](const World& baseline,const std::map<unsigned,Counts>& trips,
                            const char* difference,const char* reference,bool alternative=false) {
        Endpoints controls;
        auto control=run(baseline,projected?&*projected:nullptr,follow,trips,&controls);
        if(first_moves) {
            control["proposed"]=std::move(control["daily"]);
            control.erase("daily");
        }
        const auto horizon=std::to_string(scene.days);
        for(unsigned i=0;i<2;++i) {
            const auto* arm=i?(first_moves?"proposed":"daily"):"fixed";
            const auto& travel=report.at("branches").at(arm).at(horizon);
            const auto& stay=control.at(arm).at(horizon);
            auto& delta=report[difference][arm];
            delta["complete"]=travel.at("completed")==scene.trials&&stay.at("completed")==scene.trials;
            delta["pairs"]=scene.trials;
            std::vector<const char*> keys{"consumed","candidates","retained","living","over_capacity_days","moves",
                                 "discarded","coverage_lower","surviving_lower","food_stop","missed_departures"};
            if(scene.compare_purity)keys.insert(keys.end(),{"skill_hits","clean_skill_hits","skill_alive","clean_skill_alive"});
            for(const auto* key:keys) {
                double mean=0.,m2=0.;
                for(unsigned t=0;t<scene.trials;++t) {
                    const double diff=(alternative?-1.:1.)*(double(outcomes[i][t][key])-controls[i][t][key]);
                    const double change=diff-mean;
                    mean+=change/(t+1.);
                    m2+=change*(diff-mean);
                }
                delta[key]=mean;
                delta["paired_standard_error"][key]=scene.trials<2?json(nullptr):
                    json(std::sqrt(std::max(0.,m2)/(scene.trials*(scene.trials-1.))));
            }
        }
        report[reference]=std::move(control);
    };
    if(compare)contrast(world,{},"travel_minus_home","at_home_control");
    if(scene.compare_purity){
        World preferred(world);
        preferred.prefer_clean=true;
        contrast(preferred,scene.departures,"purity_minus_standard","skill_purity",true);
        report["assumptions"].push_back("Skill purity only scales route priority by one plus mean parental target slot share. "
            "Count each policy-eligible retained child once across definite skill Profiles. Clean means no extra skills "
            "in the requested channels of at least one matched Profile. Alive excludes cats still away.");
    }
    if(scene.admissions){
        report["initial_visitors"]=std::move(admitted);
        report["assumptions"].push_back("Only observed strays admitted before day one. No later arrivals. "
            "Matched no-admission control keeps the same departure schedule. Descent does not imply trait inheritance.");
        if(without)contrast(*without,scene.departures,"adoption_minus_none","no_adoption_control");
    }
    return report;
}
}
