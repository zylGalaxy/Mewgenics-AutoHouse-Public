#include "autohouse/evolution.h"
#include "autohouse/all7_routes.h"
#include "autohouse/food.h"
#include "autohouse/husbandry.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <tuple>

namespace autohouse {
namespace {
using namespace std;
using nlohmann::json;
using IDs=set<string>;
int limit(const json& options,const char* key,int fallback,int maximum=512){
    const auto v=options.value(key,json(fallback));
    if(!v.is_number_integer()||v<0||v>maximum)throw runtime_error(string("Invalid evolution limit: ")+key);
    return v.get<int>();
}
double cost(const json& options,const char* key,double fallback){
    double x=options.value(key,fallback);
    if(!isfinite(x)||x<0||x>10000)throw runtime_error(string("Invalid evolution cost: ")+key);
    return x;
}
struct Room {
    string id,role;
    int capacity=0,count=0,reserved=0;
    double evolution=0,comfort=0,health=0;
    bool fight=false,safe=false,known=false,prevent=false;
    bool explores()const{return role=="mutation"||role=="mutation_fight";}
    double effective(int delta=0)const{return comfort-max(0,count+delta-4);}
    bool safe_at(int delta)const{
        return known&&safe&&!fight&&!explores()&&role!="manual"&&role!="fight"&&
            count+reserved+delta<=capacity&&effective(delta)>=0.&&health>=0.;
    }
};
struct Option {
    string id,room;
    double net=0;
    IDs slots;
};
bool near_relative(const Cat& a,const Cat& b,const json& env,double& k){
    if(!env.contains("kinship")||!env.at("kinship").contains(a.id)||
        !env.at("kinship").at(a.id).contains(b.id))return true;
    k=env.at("kinship").at(a.id).at(b.id);
    return !(k>=0&&k<=.125);
}
}

json exploration_plan(const House& h,const Policy& policy,const PlannerSettings& settings,
                      const json& env,const json& opt){
    const int budget=limit(opt,"moves",5,32),max_new=limit(opt,"admissions",2,32);
    const int tenure=limit(opt,"max_nights",7,365),reserve=limit(opt,"reserve",1);
    const auto mode=opt.value("mode","discover");
    if(mode!="discover"&&mode!="target"&&mode!="extract"&&mode!="observe")throw runtime_error("Unknown exploration mode");
    const bool allow_fights=opt.value("allow_fights",false);
    const auto fight_ids=opt.value("fight_ids",IDs{});
    const auto move=cost(opt,"move_cost",.005),risk_cost=cost(opt,"risk_cost",.2);
    const auto holds=env.value("holds",json::object()),entries=env.value("entries",json::object());
    const auto away=env.value("away",IDs{}),npc=env.value("npc",IDs{});
    const bool paused=env.value("paused",false);
    map<string,Room> rooms;
    for(const auto& r:settings.rooms){
        auto& a=rooms[r.id];a.id=r.id;a.role=r.role;
        if(h.save_id=="steamcampaign03.sav"&&r.id=="Floor1_Small")a.role="manual";
        a.capacity=int(r.capacity);a.safe=r.safe;
        a.reserved=env.value("reserved",json::object()).value(r.id,0);
        const auto& info=env.at("rooms").at(r.id);
        const auto& stats=info.at("base_attributes");
        a.known=stats.contains("Evolution")&&stats.contains("Health")&&stats.contains("Comfort");
        if(a.known){a.evolution=stats.at("Evolution");a.health=stats.at("Health");a.comfort=stats.at("Comfort");}
        for(const auto& effect:info.at("effects"))if(effect.at("id")=="FightRisk"&&effect.at("value")>0)a.fight=true;
        const auto& rules=info.at("native_birth_rules");
        a.prevent=rules.value("breed_suppression",false)||rules.value("prevent_kittens",false);
    }
    map<string,const Cat*> cats;
    map<string,string> placed;
    map<string,IDs> enemies;
    for(const auto& pair:env.at("enemies"))if(pair.size()==2){
        const string a=pair.at(0),b=pair.at(1);enemies[a].insert(b);enemies[b].insert(a);
    }
    const auto hostile=[&](const string& id,const string& room){
        for(const auto& other:enemies[id])if(placed.contains(other)&&placed.at(other)==room)return true;
        return false;
    };
    IDs targets=opt.value("targets",IDs{});
    for(const auto& group:policy.valuable_parts)targets.insert(group.begin(),group.end());
    for(const auto& goal:policy.profiles)for(const auto& group:goal.allowed)targets.insert(group.begin(),group.end());
    map<string,IDs> target_slots;
    for(const auto& key:targets){
        const auto sep=key.find(':');
        if(sep==string::npos||sep+1==key.size()||find(slot_names.begin(),slot_names.end(),key.substr(0,sep))==slot_names.end()||
           key.find_first_not_of("0123456789",sep+1)!=string::npos)throw runtime_error("Use slot:part_id for exploration targets");
        target_slots[key.substr(0,sep)].insert(key);
    }
    if(mode=="target"&&targets.empty())throw runtime_error("Choose at least one mutation target");
    House remaining=h;
    map<string,size_t> indices;
    for(size_t i=0;i<h.cats.size();++i){
        const auto& c=h.cats[i];cats[c.id]=&c;indices[c.id]=i;
        if(!c.stray&&rooms.contains(c.room_id)&&c.housed()){
            placed[c.id]=c.room_id;
            ++rooms.at(c.room_id).count;
        }
        if(away.contains(c.id)||!rooms.contains(c.room_id)||rooms.at(c.room_id).role=="manual")
            remaining.cats[i].managed=false;
    }
    const auto pinned=settings.with_stock_protection(policy).protected_ids;
    const auto stock=donor_stock(remaining,policy);
    IDs donors;
    for(const auto& [group,fields]:stock.at("routes").items())for(const auto& [key,info]:fields.items())
        for(const auto& id:info.at("holders"))donors.insert(id.get<string>());
    json rows=json::object(),moves=json::array(),blocked=json::object(),lineages=json::object();
    map<string,int> supply;
    map<string,IDs> holders;
    for(const auto& [id,c]:cats){
        auto& row=rows[id];row=evolution_slots(c->physical_parts);
        row["name"]=c->name;row["native_id64"]=c->native_id64;row["room"]=c->room_id;
        row["reasons"]=json::array(); row["options"]=json::array();
        if(placed.contains(id)&&c->alive==true)
            for(const auto& [key,unused]:row.at("traits").items()){
                holders[key].insert(id);
                if(available_donor(remaining.cats[indices.at(id)]))++supply[key];
            }
    }
    for(const auto& [id,item]:holds.items()){
        auto& record=lineages[id];
        record={{"status",item.value("status","missing")},{"since",item.at("since")},{"traits",json::object()}};
        if(!placed.contains(id)||cats.at(id)->alive!=true)continue;
        const auto& cat=*cats.at(id);
        const auto& room=rooms.at(placed.at(id));
        const bool safe=room.safe_at(0)&&!hostile(id,room.id);
        record["status"]=!safe?"evacuate":cat.needs_care()?"care":"maintain";
        record["safe_observed"]=safe;
        bool ready=safe&&!cat.needs_care()&&!item.at("parts").empty()&&!item.value("review_unknown",false);
        for(const string key:item.at("parts").get<IDs>()){
            const string slot=key.substr(0,key.find(':'));
            const auto k=size_t(find(slot_names.begin(),slot_names.end(),slot)-slot_names.begin());
            if(k>=slot_names.size())throw runtime_error("Unknown held slot");
            string mate;double best=1.;
            IDs backups,stable;
            for(const auto& other:remaining.cats)if(available_donor(other)){
                if(holders[key].contains(other.id)){
                    if(other.id!=id)backups.insert(other.id);
                    if(other.parts[k].contains(key)&&other.parts[k].at(key)>=1.)stable.insert(other.id);
                }
                if(!available_donor(remaining.cats[indices.at(id)])||other.locked||other.disposal_blocked||
                   pinned.contains(other.id)||npc.contains(other.id)||!cat.compatibility.contains(other.id)||
                   !other.compatibility.contains(id)||ordinary_pair(cat,other,true)!=true||
                   !rows.at(other.id).at("open").get<IDs>().contains(slot))continue;
                double related=1.;
                const auto& destination=rooms.at(other.room_id);
                if(!destination.safe_at(0)||destination.prevent||destination.explores()||hostile(id,other.room_id))continue;
                if(!near_relative(cat,other,env,related)&&related<best){mate=other.id;best=related;}
            }
            bool quota=true;
            for(const auto& g:policy.profiles)if(g.allowed[k].contains(key)){
                const auto& full=stock.at("routes").at(g.id).at("complete");
                for(const auto& [field,floor]:full.at("floors").items())
                    if((field=="pairs"?full.at(field).get<size_t>():full.at(field).size())<floor.get<size_t>())quota=false;
            }
            bool viable_pair=false;
            for(const auto& x:stable)for(const auto& y:stable)if(x!=y&&ordinary_pair(*cats.at(x),*cats.at(y),true)==true&&
                cats.at(x)->compatibility.contains(y)&&cats.at(y)->compatibility.contains(x))viable_pair=true;
            const bool viable=holders[key].contains(id)&&!backups.empty()&&viable_pair&&quota;
            record["traits"][key]={{"other_donors",backups},{"stable",stable},{"quota",quota},{"mate",mate},
                {"mate_coi",mate.empty()?json(nullptr):json(best)},{"backed_up",viable}};
            ready&=viable;
        }
        if(ready)record["status"]="review_release";
        record["same_day_safe"]=safe&&item.at("since")==h.day;
    }
    vector<pair<int,string>> rescue;
    IDs immovable,unsuitable;
    for(const auto& [id,ptr]:cats){
        const auto& c=*ptr;auto& row=rows[id];
        auto& reasons=row["reasons"];
        const bool housed=placed.contains(id);
        if(!housed||c.alive!=true)reasons.push_back("not_living_resident");
        if(c.locked||pinned.contains(id)||!c.managed||!housed||(housed&&rooms.at(c.room_id).role=="manual"))
            reasons.push_back("manual_lock_or_task");
        if(away.contains(id)||npc.contains(id))reasons.push_back("trip_or_npc");
        if(paused)reasons.push_back("observation_unavailable");
        if(!reasons.empty())immovable.insert(id);
        if(!housed||c.alive!=true)continue;
        const auto& room=rooms.at(c.room_id);
        const int age=entries.value(id,0);
        row["nights"]=age;
        const bool held=holds.contains(id);
        if(held)reasons.push_back("discovery_hold");
        if(c.disposal_blocked&&!held)reasons.push_back("collection_or_retention");
        if(!c.disorders.empty())reasons.push_back("disorder");
        if(c.needs_care())reasons.push_back("needs_care");
        if(!c.kitten.has_value()||!c.injured.has_value()||!c.age||!c.skills_known||!c.passives_known||
           !c.disorders_known||!row.at("unknown").empty())reasons.push_back("unknown");
        if(!policy.asset_library_initialized)reasons.push_back("library_unreviewed");
        if(!row.at("asymmetric").empty())reasons.push_back("asymmetric");
        if(!reasons.empty()||donors.contains(id))unsuitable.insert(id);
        if(row.at("open").empty())reasons.push_back("no_open_part");
        bool valued=false;
        for(const auto& [part,names]:row.at("traits").items())if(targets.contains(part)&&supply[part]<=1)valued=true;
        for(const auto& parts:policy.valuable_parts)for(const auto& key:parts)if(row.at("traits").contains(key))valued=true;
        for(const auto& name:c.skills)if(policy.valuable_skills.contains(name))valued=true;
        for(const auto& name:c.passives)if(policy.valuable_passives.contains(name))valued=true;
        if(valued){reasons.push_back("valuable_or_last");unsuitable.insert(id);}
        if(room.explores()){
            const bool dangerous=room.effective()<0||room.health<0||room.fight||hostile(id,room.id);
            const bool veto=room.role=="mutation_fight"&&(!allow_fights||!fight_ids.contains(id));
            if(age>=tenure)reasons.push_back("time_limit");
            if(mode=="target"&&none_of(row.at("open").begin(),row.at("open").end(),
                [&](const auto& s){return target_slots.contains(s.template get<string>());}))reasons.push_back("target_closed");
            if(veto)reasons.push_back("fight_not_approved");
            if(dangerous&&room.role=="mutation")reasons.push_back("unsafe_exploration");
            if(!reasons.empty()||donors.contains(id)||room.evolution<=0){
                int urgency=c.needs_care()?0:held||valued||donors.contains(id)?1:2;
                rescue.emplace_back(urgency,id);
            }
        }else if(held&&(!room.safe_at(0)||hostile(id,room.id)))rescue.emplace_back(1,id);
    }
    auto available=[&](const string& id,const Room& room){
        return placed.at(id)!=room.id&&room.safe_at(1)&&!hostile(id,room.id);
    };
    IDs moved;
    const auto suggest=[&](const string& id,const string& to,const string& why){
        string& from=placed.at(id);
        moves.push_back({{"id",id},{"native_id64",cats.at(id)->native_id64},{"from",from},{"to",to},{"reason",why}});
        --rooms.at(from).count;++rooms.at(to).count;from=to;moved.insert(id);
    };
    const auto preference=[&](const Room& r){
        return r.health+.1*r.effective(1)-2.*r.evolution+(r.prevent?5.:0.)+(r.role=="safe"?3.:0.);
    };
    sort(rescue.begin(),rescue.end());
    if(mode!="observe")for(const auto& [priority,id]:rescue){
        if(immovable.contains(id)){blocked[id]="locked_or_pending";continue;}
        if(int(moves.size())>=budget){blocked[id]="move_budget";continue;}
        string dest;double top=-1e100;
        for(const auto& [key,r]:rooms)if(available(id,r)&&preference(r)>top){top=preference(r);dest=key;}
        // A one-hop vacancy repair may move an ordinary unreserved resident,
        // but neither step can consume a reserved place or rely on a future swap.
        if(dest.empty()&&int(moves.size())+2<=budget)for(const auto& [other,source]:placed){
            if(other==id||unsuitable.contains(other)||moved.contains(other)||!rooms.at(source).safe_at(0)||
               hostile(id,source)||cats.at(other)->alive!=true)continue;
            for(const auto& [key,r]:rooms)if(available(other,r)&&key!=placed.at(id)){
                dest=source;
                suggest(other,key,"vacate");
                break;
            }
            if(!dest.empty())break;
        }
        if(dest.empty()){blocked[id]="no_safe_vacancy";continue;}
        suggest(id,dest,priority==0?"care":priority==1?"safeguard":"rotate");
    }
    // Repeated protection of the same discovery can outrun the available
    // places. Keep every hold and every safety evacuation. Only separate
    // otherwise movable duplicates when there is a genuinely safer vacancy.
    const bool manage=policy.lineage_target>0&&policy.outcross_all7&&has_seven_founder(h);
    IDs duplicate;
    if(manage)for(const auto& [part,ids]:holders){
        IDs copies;
        for(const auto& id:ids)if(holds.contains(id)&&holds.at(id).at("parts").get<IDs>().contains(part))
            copies.insert(id);
        if(copies.size()>=2)duplicate.insert(copies.begin(),copies.end());
    }
    auto contacts=[&](const string& id,const Room& room){
        int risk=0;
        if(!room.prevent)for(const auto& [other,room_id]:placed){
            if(other==id||room_id!=room.id||cats.at(other)->alive!=true)continue;
            if(ordinary_pair(*cats.at(id),*cats.at(other),true)!=false)
                risk+=duplicate.contains(other)?10:1;
        }
        return risk;
    };
    if(mode!="observe"&&mode!="extract"&&blocked.empty())for(const auto& id:duplicate){
        if(immovable.contains(id)||moved.contains(id)||int(moves.size())>=budget||
           holds.at(id).value("review_unknown",false))continue;
        int risk=contacts(id,rooms.at(placed.at(id)));
        string dest;
        for(const auto& [key,room]:rooms)if(available(id,room)){
            const int next=contacts(id,room);
            if(next<risk){dest=key;risk=next;}
        }
        if(!dest.empty())suggest(id,dest,"separate_backups");
    }
    const bool low=env.value("shortage",false);
    if(mode!="observe"&&mode!="extract"&&opt.value("breed_after_safety",true)&&blocked.empty()&&!low)
        for(const auto& [id,status]:lineages.items()){
            if(status.at("status")!="maintain"||immovable.contains(id)||moved.contains(id)||
               holds.at(id).value("review_unknown",false)||int(moves.size())>=budget)continue;
            for(const auto& [part,trait]:status.at("traits").items()){
                if(duplicate.contains(id)&&holders.at(part).size()>=2)continue;
                const string mate=trait.at("mate");
                if(mate.empty()||moved.contains(mate)||trait.at("backed_up")==true||
                   !holders.at(part).contains(id))continue;
                const auto& dest=rooms.at(placed.at(mate));
                if(dest.role!="genetics"&&dest.role!="breeding"&&dest.role!="outcross")continue;
                if(available(id,dest))suggest(id,dest.id,"breed_backup");
                moved.insert(mate);
                break;
            }
        }
    const int cap=limit(opt,"room_limit",512);
    map<string,int> added;
    IDs used;
    if(mode!="observe"&&mode!="extract"&&duplicate.empty())for(int pass=0;pass<max(1,max_new);++pass){
        Option best;
        for(const auto& [id,ptr]:cats){
            auto& row=rows.at(id);auto& reasons=row["reasons"];
            if(moved.contains(id)||!reasons.empty()||!placed.contains(id)||rooms.at(placed.at(id)).explores())continue;
            const auto& from=rooms.at(placed.at(id));
            const auto slots=row.at("open").get<IDs>();
            if(low||!blocked.empty()){reasons.push_back(low?"food_or_population":"withdrawals_pending");continue;}
            if(pass==0){
                auto& c=remaining.cats[indices.at(id)];c.managed=false;
                const auto loss=stock_loss(stock,donor_stock(remaining,policy));c.managed=true;
                if(!loss.empty()){reasons.push_back(loss);continue;}
            }
            int free=0;
            for(const auto& [key,r]:rooms)if(r.safe_at(0))free+=max(0,min(r.capacity-r.reserved-r.count,
                int(floor(r.comfort))+4-r.count));
            if(free+(from.safe_at(0)?1:0)<reserve){reasons.push_back("no_exit_reserve");continue;}
            for(const auto& [key,r]:rooms){
                if(!r.explores()||r.evolution<=0||!r.known||r.count+r.reserved>=min(cap,r.capacity)||
                    added[key]>=limit(opt,"per_room",2,32)||hostile(id,key))continue;
                const bool fight=r.role=="mutation_fight";
                if(fight&&(!allow_fights||!fight_ids.contains(id)||donors.contains(id)))continue;
                if(!fight&&(!r.safe||r.fight||r.effective(1)<0||r.health<0))continue;
                const auto chance=evolution_chance(r.evolution);
                const auto original=evolution_chance(from.evolution);
                double weight=0.;
                IDs useful;
                for(const auto& slot:slots){
                    if(mode=="target"&&!target_slots.contains(slot))continue;
                    double gap=1.;
                    if(target_slots.contains(slot)){
                        gap=0.;
                        for(const auto& part:target_slots.at(slot))gap=max(gap,2./(1+supply[part]));
                    }
                    useful.insert(slot);
                    weight+=gap/(used.contains(slot)?2.:1.);
                }
                if(useful.empty())continue;
                const double risk=fight?risk_cost:0.;
                const double delta=chance.attempt*(1.+2*chance.full)-original.attempt*(1.+2*original.full);
                const double net=delta*weight/double(slots.size())-2.*move-risk-
                    (!r.prevent?cost(opt,"breeding_cost",.01):0.)-(ptr->expedition_eligible==true?cost(opt,"trip_cost",.01):0.);
                if(pass==0)row["options"].push_back({{"room",key},{"net",net},{"slots",useful},
                    {"attempt",chance.attempt},{"full_pool_attempt",chance.attempt*chance.full},{"original_attempt",original.attempt},
                    {"risk_cost",risk},{"target_hit_probability",nullptr}});
                if(net>best.net)best={id,key,net,useful};
            }
            if(pass==0&&row.at("options").empty())reasons.push_back("no_suitable_room_or_slot");
        }
        if(best.id.empty()||!max_new||int(moves.size())>=budget)break;
        auto& c=remaining.cats[indices.at(best.id)];c.managed=false;
        const auto loss=stock_loss(stock,donor_stock(remaining,policy));
        string violation=loss;
        for(const auto& [key,unused]:rows.at(best.id).at("traits").items())if(targets.contains(key)&&supply[key]<=1)
            violation="last_trait:"+key;
        if(!violation.empty()){c.managed=true;rows[best.id]["reasons"].push_back(violation);--pass;continue;}
        if(c.breeding_eligible==true)for(const auto& [key,unused]:rows.at(best.id).at("traits").items())
            supply[key]=max(0,supply[key]-1);
        suggest(best.id,best.room,"explore");
        ++added[best.room];
        used.insert(best.slots.begin(),best.slots.end());
    }
    json result={{"rows",rows},{"moves",moves},{"blocked",blocked},{"lineages",lineages},{"rooms",json::object()},
        {"game_writes",false},{"execution_eligible",false},{"day",h.day},{"mode",mode},{"paused",paused}};
    // Diagnostic only. Removing a discovery hold requires the player's normal
    // per-identity review. No lock change or disposal is emitted here.
    if(policy.squad_first&&!paused&&settings.residents>=policy.lineage_target+5&&
       duplicate.size()>=size_t(policy.lineage_target)){
        json queue=json::array();
        // A larger list is still read-only. Each hold requires separate review.
        const bool urgent=policy.sustain_squad&&settings.residents>=2*policy.lineage_target&&
            settings.stock>=0&&settings.demand>settings.stock;
        const size_t review_limit=urgent?16:8;
        IDs reserved,offered;
        for(const auto& id:duplicate){
            const auto& item=holds.at(id);
            const auto& c=*cats.at(id);
            if(immovable.contains(id)||reserved.contains(id)||item.value("retained",false)||
               item.value("review_unknown",false)||c.needs_care()||!available_donor(c)||
               !rows.at(id).at("asymmetric").empty()||
               item.at("parts").size()!=1)continue;
            const auto key=item.at("parts").front().get<string>();
            const auto& info=lineages.at(id).at("traits").at(key);
            if(info.at("backed_up")!=true||!info.at("stable").get<IDs>().contains(id))continue;
            int count[2]={};
            IDs backups;
            for(const auto& other:info.at("stable").get<IDs>()){
                const auto& b=*cats.at(other);
                if(other==id||!holds.contains(other)||!b.sex_code||*b.sex_code>=2||
                   holds.at(other).value("review_unknown",false)||!b.disorders_known||!b.disorders.empty()||
                   offered.contains(other))continue;
                if(count[*b.sex_code]++<2)backups.insert(other);
            }
            bool compatible=false;
            for(const auto& x:backups)for(const auto& y:backups)
                if(x!=y&&ordinary_pair(*cats.at(x),*cats.at(y),true)==true&&
                   cats.at(x)->compatibility.contains(y)&&cats.at(y)->compatibility.contains(x))compatible=true;
            if(backups.size()!=4||!compatible)continue;
            reserved.insert(backups.begin(),backups.end());
            offered.insert(id);
            queue.push_back({{"id",id},{"trait",key},{"backups",backups},{"other_unknown",rows.at(id).at("unknown")}});
            if(queue.size()>=review_limit)break;
        }
        result["overload_review"]=queue;
    }
    for(const auto& [id,r]:rooms)result["rooms"][id]={{"role",r.role},{"evolution",r.evolution},{"health",r.health},
        {"comfort_after",r.effective()},{"population_after",r.count},{"reserved",r.reserved},{"fight",r.fight},{"safe",r.safe_at(0)}};
    return result;
}

json evolution_review(const json& s,const DailyPlanConfig& cfg,const json& state){
    auto h=house_from_json(s);apply_rules(h,cfg.rules);
    auto settings=planner_settings(s,cfg.planner);
    const auto census=resident_census(s);
    const auto tasks=s.value("runtime_task_tracking",json::object());
    const auto ids=tasks.value("protected_ids",IDs{});
    settings.task_ids.insert(ids.begin(),ids.end());
    const auto& pref=cfg.husbandry;
    const auto opt=pref.value("evolution",json::object());
    const auto npc=donation_review(s,pref.value("donations",json::object()));
    IDs pending;
    for(const auto& [id,unused]:npc.at("holds").items())pending.insert(id);
    for(const auto& c:s.value("pending_returns",json::array()))pending.insert(c.at("id").get<string>());
    json env={{"rooms",json::object()},{"kinship",json::object()},{"entries",state.value("entries",json::object())},
        {"reserved",census.at("reserved")},{"npc",pending},{"enemies",s.value("verified_enemies",json::array())},
        {"away",opt.value("away",IDs{})},{"holds",state.at("holds")},
        {"paused",!census.at("ready").get<bool>()||(tasks.value("in_scope",false)&&!tasks.value("ready",false))||
            !s.value("collection",json::object()).value("ready",true)||!s.value("evolution",json::object()).value("ready",true)},
        {"shortage",s.value("food",-1)<food_estimate(s,census).at("estimated_daily").get<int>()+limit(pref,"food_reserve",0,100000)||
            (pref.value("enabled",false)&&census.at("population")>pref.at("target"))}};
    for(const auto& r:s.at("rooms"))env["rooms"][r.at("id").get<string>()]={{"base_attributes",r.at("base_attributes")},
        {"effects",r.at("effects")},{"native_birth_rules",r.at("native_birth_rules")}};
    for(size_t i=0;i<h.cats.size();++i){
        auto& cat=h.cats[i];const auto& raw=s.at("cats")[i];
        cat.locked=raw.value("locked",false)||raw.value("user_protected",true);
        if(state.at("holds").contains(cat.id))env["kinship"][cat.id]=raw.value("native_pair_kinship",json::object());
        if(state.contains("members")&&state.at("members").contains(cat.id)){
            int since=state.at("members").at(cat.id).value("entered",-1);
            if(since>=0)env["entries"][cat.id]=h.day-since;
        }
    }
    auto result=exploration_plan(h,cfg.policy,settings,env,opt);
    if(cfg.policy.lineage_target>0&&has_seven_founder(h)){
        const int demand=food_estimate(s,census).at("estimated_daily");
        const int population=census.at("population");
        const int stock=s.value("food",-1);
        result["resource_review"]={{"target",cfg.policy.lineage_target},{"population",population},
            {"stock",stock},{"demand",demand},{"holds",state.at("holds").size()},
            {"required",!census.at("ready").get<bool>()||stock<0||stock<2LL*demand||
                population>=cfg.policy.lineage_target+3||state.at("holds").size()>=size_t(cfg.policy.lineage_target)}};
    }
    result["scope"]={{"day",h.day},{"save_id",h.save_id},{"state_version",s.at("state_version")},
        {"session_id",s.at("source").at("session_id")},{"revision",state.at("revision")}};
    result["recent"]=s.value("evolution",json::object()).value("recent",json::array());
    return result;
}
}
