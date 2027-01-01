#include "autohouse/husbandry.h"
#include "autohouse/food.h"
#include "autohouse/disposition.h"
#include "autohouse/genetics.h"
#include <algorithm>
#include <stdexcept>
#include <tuple>

namespace autohouse {
using nlohmann::json;
namespace {
using IDs=std::set<std::string>;
void require(bool ok,const char* reason){if(!ok)throw std::runtime_error(reason);}
unsigned number(const json& p,const char* key,unsigned max=1000000){
    const auto n=p.value(key,json(0));
    require(n.is_number_integer()&&n.get<std::uint64_t>()<=max,"Invalid husbandry limit");
    return n.get<unsigned>();
}
unsigned difference(unsigned a,unsigned b){return a>b?a-b:0;}
bool scoped(const json& s,const json& p){return p.empty()||s.at("save_id")==p.value("save_id","");}
}
void validate_donations(const json& p){
    require(p.is_object()&&p.value("enabled",json(false)).is_boolean()&&
        p.value("selected",json::array()).is_array(),"Invalid donation preferences");
    for(const auto& npc:p.value("selected",IDs{}))
        require(npc=="Tink"||npc=="Frank"||npc=="Organ Grinder","Unknown NPC");
}
json donation_review(const json& s,const json& p){
    validate_donations(p);
    json out={{"holds",json::object()},{"counts",json::object()},{"progress",json::object()},
        {"status","disabled"},{"game_writes",false}};
    if(!scoped(s,p)&&p.contains("save_id")){out["status"]="different_save";return out;}
    if(!p.value("enabled",false))return out;
    const auto selected=p.value("selected",IDs{});
    out["status"]=selected.empty()?"no_npc_selected":"review";
    const auto evidence=s.value("npc_observations",json::object());
    for(const auto& npc:selected){
        const auto rule=evidence.value(npc,json::object());
        out["counts"][npc]=0;
        const auto open=rule.value("accepting",rule.value("unlocked",json(nullptr)));
        out["accepting"][npc]=open;
        if(open==false)continue;
        out["progress"][npc]=rule.value("progress",json(nullptr));
        const auto entries=rule.value("cats",json::object());
        for(const auto& c:s.at("cats")){
            if(c.value("stray",false))continue;
            if(npc=="Organ Grinder"&&c.value("alive",json(nullptr))==true)continue;
            const auto id=c.at("id").get<std::string>();
            const auto entry=entries.value(id,json::object());
            const bool known=open==true&&
                !c.value("native_id64","").empty()&&c.at("native_id64")==entry.value("native_id64","")&&
                entry.value("eligible",json(nullptr)).is_boolean();
            if(known&&!entry.at("eligible").get<bool>())continue;
            out["holds"][id][npc]=known?"eligible":"unknown";
            if(known)out["counts"][npc]=out["counts"][npc].get<unsigned>()+1;
        }
    }
    return out;
}
json husbandry_settings(const json& p){
    require(p.is_object(),"Invalid husbandry settings");
    if(p.empty())return p;
    require(!p.value("save_id","").empty()&&p.value("enabled",json(false)).is_boolean(),"Missing save or population switch");
    const auto target=number(p,"target",10000);
    require(!p.value("enabled",false)||target>0,"Population control needs a positive target");
    require(!target||number(p,"minimum")<=target,"Minimum exceeds population target");
    const auto food=p.value("food_mode","off");
    require(food=="off"||food=="warn"||food=="pause","Unknown food mode");
    for(auto key:{"minimum","food_reserve","daily_supply","expedition_interval","expedition_supply","healthy_all7","pairs","young","expedition","young_max_age"})number(p,key);
    const auto donations=p.value("donations",json::object());
    if(p.contains("evolution")){
        const auto& e=p.at("evolution");
        require(e.is_object()&&e.value("enabled",json(false)).is_boolean(),"Invalid exploration switch");
        const auto mode=e.value("mode","discover");
        require(mode=="observe"||mode=="extract"||mode=="discover"||mode=="target","Unknown exploration mode");
        number(e,"moves",32);number(e,"admissions",32);number(e,"max_nights",365);
        number(e,"reserve",512);number(e,"room_limit",512);number(e,"per_room",32);
    }
    validate_donations(donations);
    require(donations.value("save_id",p.at("save_id"))==p.at("save_id"),"Donation scope must match husbandry");
    return p;
}

json resident_census(const json& s){
    std::map<std::string,std::string> identities,natives;
    std::map<std::string,unsigned> occupied,reserved;
    IDs members,located;
    bool ready=s.value("complete",false);
    auto identify=[&](const json& c){
        const auto id=c.value("id",""),native=c.value("native_id64","");
        if(id.empty()||native.empty()||(identities.contains(id)&&identities.at(id)!=native)||
            (natives.contains(native)&&natives.at(native)!=id))ready=false;
        identities[id]=native;natives[native]=id;
        return id;
    };
    std::map<std::string,json> observed;
    for(const auto& c:s.at("cats")){
        const auto id=identify(c);
        if(observed.contains(id)){
            if(observed.at(id)!=c)ready=false;
            continue;
        }
        observed[id]=c;
        if(!c.value("alive",json(nullptr)).is_boolean()||!c.value("stray",json(nullptr)).is_boolean()){
            ready=false;continue;
        }
        if(c.at("alive")==true&&c.at("stray")==false)members.insert(id);
        if(c.value("location_kind","")=="room"&&!c.value("in_adventure_box",false)&&c.at("room_id").is_string()){
            located.insert(id);
            ++occupied[c.at("room_id").get<std::string>()];
        }
    }
    std::map<std::string,std::string> returns;
    for(const auto& c:s.value("pending_returns",json::array())){
        const auto id=identify(c),room=c.value("room_id","");
        if((observed.contains(id)&&!members.contains(id))||
            (returns.contains(id)&&returns.at(id)!=room)||room.empty())ready=false;
        if(!located.contains(id)&&!returns.contains(id))++reserved[room];
        returns[id]=room;
        members.insert(id);
    }
    return {{"ready",ready},{"population",members.size()},{"members",members},{"occupied",occupied},{"reserved",reserved}};
}
unsigned adoption_limit(const json& s,const DailyPlanConfig& config){
    const auto& p=config.husbandry;
    if(p.empty())return config.max_daily_adoptions;
    if(!scoped(s,p))return 0;
    const auto census=resident_census(s);
    if(census.at("ready")!=true)return 0;
    if(p.value("food_mode","off")=="pause"&&s.value("food",-1)<int(number(p,"food_reserve")))return 0;
    if(!p.value("enabled",false))return config.max_daily_adoptions;
    return std::min(config.max_daily_adoptions,difference(number(p,"target"),census.at("population").get<unsigned>()));
}

namespace {
json reserves(const House& house,const json& p,const IDs& defect_free,const Cat* omitted=nullptr){
    unsigned healthy=0,young=0,expedition=0;
    std::vector<const Cat*> breeders;
    for(const auto& c:house.cats){
        if(&c==omitted||c.alive!=true||c.stray||!c.housed()||!c.managed||c.needs_care())continue;
        if(c.expedition_eligible==true)++expedition;
        if(defect_free.contains(c.id)&&c.disorders_known&&c.disorders.empty()&&c.injured==false&&
            std::ranges::all_of(c.base_stats,[](auto n){return n&&*n>=7;}))++healthy;
        if(!available_donor(c))continue;
        breeders.push_back(&c);
        if(c.age&&*c.age<=p.value("young_max_age",7))++young;
    }
    return {{"healthy_all7",healthy},{"young",young},{"expedition",expedition},
        {"pairs",maximum_ordinary_pairs(breeders,breeders.size()/2)}};
}
std::string reserve_loss(const json& before,const json& after,const json& p){
    for(auto key:{"healthy_all7","pairs","young","expedition"})
        if(after.at(key).get<unsigned>()<std::min(number(p,key),before.at(key).get<unsigned>()))return std::string("reserve:")+key;
    return {};
}
void remove(House& h,const std::string& id){
    std::erase_if(h.cats,[&](const Cat& c){return c.id==id;});
}
}

json review_husbandry(const json& s,const DailyPlanConfig& cfg,const json& ledger,const json& choices){
    const auto p=husbandry_settings(cfg.husbandry);
    const auto census=resident_census(s);
    const auto n=census.at("population").get<unsigned>();
    const auto enabled=scoped(s,p)&&p.value("enabled",false);
    const auto excess=enabled?difference(n,number(p,"target")):0;
    const auto mode=p.value("food_mode","off");
    const auto npc=donation_review(s,scoped(s,p)?p.value("donations",json::object()):json::object());
    json scope={{"schema",1},{"save_id",s.at("save_id")},{"day",s.at("day")},{"session_id",s.at("source").at("session_id")},
        {"state_version",s.at("state_version")},{"preferences",p},{"policy",cfg.policy_input},{"planner",cfg.planner},
        {"daily_limit",cfg.max_daily_disposals},{"ledger",ledger},{"choices",choices}};
    json out={{"scope",scope},{"census",census},{"before",n},{"after",n},{"remaining",excess},
        {"reason",enabled?"population_target":"population_disabled"},{"game_writes",false},
        {"actions",json::array()},{"skipped",json::object()},{"donations",npc},{"moves",json::array()},
        {"food",{{"mode",mode},{"stock",s.value("food",json(nullptr))},{"estimated_consumption",n},
            {"assumed_supply",number(p,"daily_supply")},{"low",mode!="off"&&s.value("food",-1)<int(number(p,"food_reserve"))}}}};
    const auto estimate=food_estimate(s,census);
    out["food"].update(estimate);
    out["food"]["estimated_consumption"]=estimate.at("estimated_daily");
    if(!scoped(s,p)||!census.at("ready").get<bool>()){
        out["reason"]="verify_save_and_identities";return out;
    }
    const auto settings=planner_settings(s,cfg.planner);
    auto rooms=settings.managed_rooms();
    if(s.at("save_id")=="steamcampaign03.sav")rooms.erase("Floor1_Small");
    auto policy=cfg.policy_input;
    const auto effective=settings.with_stock_protection(cfg.policy);
    policy["protected_ids"]=effective.protected_ids;
    const json tasks={{"schema_version",1},{"save_id",s.at("save_id")},{"tasks",json::array()}};
    auto h=house_from_json(s);
    // Preserve unknowns in the observation. Only confirmed healthy cats
    // contribute to the optional all-seven reserve.
    IDs defect_free;
    for(const auto& raw:s.at("cats"))
        if(raw.value("birth_defects",json(nullptr))==json::array())
            defect_free.insert(raw.at("id").get<std::string>());
    std::ranges::sort(h.cats,{},&Cat::id);
    for(auto& c:h.cats)c.managed=c.managed&&rooms.contains(c.room_id);
    auto& skips=out["skipped"];
    auto occupied=census.at("occupied").get<std::map<std::string,unsigned>>();
    const auto reserved=census.at("reserved");
    const auto tracking=s.value("runtime_task_tracking",json::object());
    const auto protected_ids=tracking.value("protected_ids",IDs{});
    const bool paused=tracking.value("in_scope",false)&&!tracking.value("ready",false);
    IDs moved;
    for(const auto& from:settings.rooms)if(rooms.contains(from.id)&&from.capacity)
        for(const auto& c:h.cats){
            if(occupied[from.id]+reserved.value(from.id,0u)<=from.capacity)break;
            if(c.room_id!=from.id||!c.managed||!c.housed()||c.stray||c.alive!=true||c.locked||paused||
                effective.protected_ids.contains(c.id)||protected_ids.contains(c.id))continue;
            for(const auto& to:settings.rooms)if(to.safe&&rooms.contains(to.id)&&to.id!=from.id&&
                occupied[to.id]+reserved.value(to.id,0u)<to.capacity){
                out["moves"].push_back({{"id",c.id},{"from",from.id},{"to",to.id}});
                --occupied[from.id];++occupied[to.id];moved.insert(c.id);break;
            }
        }
    out["projected_occupancy"]=occupied;
    const auto stock=donor_stock(h,effective),base=reserves(h,p,defect_free);
    out["overnight"]=overnight_review(s,h,settings,census,out.at("moves"),stock,p);
    out["donors_before"]=out["donors_after"]=stock;
    out["reserves_before"]=out["reserves_after"]=base;
    const auto selected=choices.value("send",json::object());
    if(!npc.at("holds").empty()){
        // The discard preference does not decide whether a player may donate.
        // Preserve all other hard blockers, including lineage and task status.
        const auto reviewed=review_disposition(s,policy,tasks,rooms);
        for(const auto& d:reviewed.at("decisions")){
            const auto id=d.at("cat_id").get<std::string>();
            if(npc.at("holds").contains(id)&&d.at("eligible")==false&&d.at("reason")!="advanced_discard_policy_disabled")
                out["donations"]["protected"][id]=d.at("reason");
        }
    }
    require(selected.is_object(),"Choose at most one NPC per identity");
    auto group=h;
    auto& donation=out["donations"];
    donation["selected"]=selected;
    donation["conflicts"]=json::object();
    bool pending=false;
    unsigned sent=0;
    for(const auto& [id,route]:selected.items())
        if(!route.is_string()||!npc.at("holds").contains(id)||
            npc.at("holds").at(id).value(route.get<std::string>(),"")!="eligible")
            donation["conflicts"][id]="unverified_destination";
    for(const auto& c:h.cats)if(npc.at("holds").contains(c.id)){
        pending|=c.alive==true;
        skips[c.id]="npc_hold";
        if(c.disposal_blocked||c.locked||!c.managed||!c.housed()||c.needs_care()||c.retired||paused||
            effective.protected_ids.contains(c.id)||protected_ids.contains(c.id)||
            (c.alive==true&&(!c.injured||!c.kitten||!c.skills_known||!c.passives_known||!effective.asset_library_initialized)))
            donation["protected"][c.id]="protected_or_unknown";
        if(!selected.contains(c.id))continue;
        if(donation.contains("protected")&&donation.at("protected").contains(c.id))
            donation["conflicts"][c.id]="protected_or_unknown";
        if(c.alive==true){
            if(auto reason=asset_removal_blocker(group,effective,c.id);!reason.empty())donation["conflicts"][c.id]=reason;
            ++sent;
        }
        remove(group,c.id);
    }
    donation["after"]=n-sent;
    donation["donors_after"]=donor_stock(group,effective);
    donation["reserves_after"]=reserves(group,p,defect_free);
    if(auto loss=reserve_loss(base,donation.at("reserves_after"),p);!loss.empty())donation["conflicts"]["group"]=loss;
    if(sent&&n-sent<number(p,"minimum"))donation["conflicts"]["population"]="minimum";
    if(!excess)return out;
    if(!donation.at("conflicts").empty()){out["reason"]="donation_conflict";return out;}
    if(pending&&(!choices.value("skip_donation",false)||!selected.empty())){
        out["reason"]="resolve_donations";return out;
    }
    if(!ledger.empty()&&(ledger.at("save_id")!=s.at("save_id")||ledger.at("day")!=s.at("day")||
        ledger.value("pending",false)||ledger.value("review_required",false))){
        out["reason"]="verify_ledger";return out;
    }
    const auto budget=difference(cfg.max_daily_disposals,number(ledger,"completed"));
    const auto limit=std::min({budget,excess,difference(n,number(p,"minimum"))});
    const auto excluded=choices.value("exclude",IDs{});
    auto state=s;
    for(unsigned i=0;i<limit;++i){
        const auto review=review_disposition(state,policy,tasks,rooms);
        std::map<std::string,std::string> reasons;
        for(const auto& d:review.at("decisions"))reasons[d.at("cat_id").get<std::string>()]=d.at("reason");
        using Rank=std::tuple<unsigned,unsigned,unsigned,std::string>;
        std::optional<Rank> best;
        for(const auto& c:h.cats){
            if(!reasons.contains(c.id)||npc.at("holds").contains(c.id))continue;
            auto reason=reasons.at(c.id);
            if(excluded.contains(c.id))reason="excluded";
            if(moved.contains(c.id))reason="relocate_first";
            if(!reason.empty()){skips[c.id]=reason;continue;}
            const auto after=reserves(h,p,defect_free,&c);
            if(auto loss=reserve_loss(base,after,p);!loss.empty()){skips[c.id]=loss;continue;}
            unsigned opportunities=0;
            if(c.breeding_eligible==true)for(const auto& mate:h.cats)
                if(available_donor(mate)&&ordinary_pair(c,mate,true)==true)++opportunities;
            Rank rank{opportunities,difference(base.at("pairs").get<unsigned>(),after.at("pairs").get<unsigned>()),
                unsigned(c.expedition_eligible!=false),c.id};
            if(!best||rank<*best)best=rank;
        }
        if(!best)break;
        const auto& id=std::get<3>(*best);
        const auto& c=*std::ranges::find(h.cats,id,&Cat::id);
        out["actions"].push_back({{"kind","DiscardLiveCat"},{"subject_id",id},{"native_id64",c.native_id64},{"source_room",c.room_id}});
        remove(h,id);
        auto& cats=state.at("cats");
        cats.erase(std::remove_if(cats.begin(),cats.end(),[&](const json& x){return x.at("id")==id;}),cats.end());
    }
    const auto count=static_cast<unsigned>(out.at("actions").size());
    out["after"]=n-count;out["remaining"]=excess-count;
    out["donors_after"]=donor_stock(h,effective);out["reserves_after"]=reserves(h,p,defect_free);
    if(count<excess)out["shortfall_reason"]=count==budget?"daily_limit":"no_safe_candidate";
    out["selection_context"]={{"schema_version",1},{"policy",policy},{"tasks",tasks},{"batch_rooms",rooms}};
    return out;
}

json confirm_husbandry(const json& s,const DailyPlanConfig& cfg,const json& ledger,const json& preview,const json& confirmation){
    if(!confirmation.value("confirmed",false))return nullptr;
    const auto& scope=preview.at("scope");
    require(!s.at("source").at("session_id").get<std::string>().empty()&&
        s.at("source").value("live_memory",false)&&s.at("management_ready")==true,"Offline preview has no native authority");
    require(!ledger.empty()&&ledger.contains("completed")&&ledger.contains("epoch")&&!ledger.at("epoch").is_null()&&
        ledger.at("save_id")==s.at("save_id")&&ledger.at("day")==s.at("day")&&
        confirmation.at("confirmed_target")==cfg.husbandry.at("target")&&confirmation.at("confirmed_save")==s.at("save_id")&&scope.at("schema")==1&&
        !preview.at("actions").empty()&&confirmation.at("scope")==scope&&confirmation.at("actions")==preview.at("actions")&&
        review_husbandry(s,cfg,ledger,scope.at("choices"))==preview,"Missing or stale population consent");
    return {{"schema_version",1},{"request_id","daily-disposal-"+s.at("day").dump()},{"execute",true},
        {"save_id",s.at("save_id")},{"session_id",scope.at("session_id")},{"state_version",s.at("state_version")},
        {"day",s.at("day")},{"actions",preview.at("actions")},{"selection_context",preview.at("selection_context")}};
}
}
