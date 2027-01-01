#include "autohouse/husbandry.h"
#include "autohouse/food.h"
#include "autohouse/genetics.h"
#include <algorithm>
#include <cmath>

namespace autohouse {
using nlohmann::json;
namespace {
using IDs=std::set<std::string>;
double comfort_after(double initial,int old,int now){
    return std::round((initial+std::max(0,old-4)-std::max(0,now-4))*1000.)/1000.;
}
}
json overnight_review(const json& s,const House& h,const PlannerSettings& settings,
                      const json& census,const json& moves,const json& assets,const json& p){
    json rooms=json::object(),attention=json::object(),outside=json::object();
    std::map<std::string,std::string> placed;
    const auto reserved=census.at("reserved");
    for(const auto& c:h.cats)if(c.housed()&&!c.stray)placed[c.id]=c.room_id;
    for(const auto& m:moves)placed[m.at("id").get<std::string>()]=m.at("to").get<std::string>();
    // Mutual, positive native relationship fields are stronger evidence than
    // a single stale reference. Never infer the actual outcome of a fight.
    std::map<std::string,std::string> rivals;
    for(const auto& c:s.at("cats")){
        if(c.at("alive")!=true||c.value("stray",false)||!c.contains("relationships"))continue;
        const auto& rel=c.at("relationships");
        if(!rel.is_object()||!rel.contains("hate_raw")||!rel.at("hate_raw").is_number()||
           !rel.contains("enemy_id_raw")||!rel.at("enemy_id_raw").is_string())continue;
        const auto hate=rel.at("hate_raw").get<double>();
        if(std::isfinite(hate)&&hate>0)rivals.emplace(c.at("id").get<std::string>(),rel.at("enemy_id_raw").get<std::string>());
    }
    IDs donors;
    for(const auto& [_,targets]:assets.at("routes").items())for(const auto& [key,target]:targets.items())
        for(const auto& id:target.at("holders"))donors.insert(id.get<std::string>());
    for(const auto& room:s.at("rooms")){
        const auto id=room.at("id").get<std::string>();
        auto it=std::ranges::find(settings.rooms,id,&PlanningRoom::id);
        const bool managed=it!=settings.rooms.end()&&it->role!="manual"&&
            !(h.save_id=="steamcampaign03.sav"&&id=="Floor1_Small");
        const bool allowed=managed&&it->safe;
        const auto attr=room.value("effective_attributes",json::object());
        const auto birth=room.value("native_birth_rules",json::object());
        const int observed=census.at("occupied").value(id,0);
        const int count=static_cast<int>(std::ranges::count_if(placed,[&](const auto& x){return x.second==id;}));
        const bool known=attr.contains("Comfort")&&attr.contains("Health");
        const auto comfort=comfort_after(attr.value("Comfort",0.),observed,count);
        bool fight=false;
        for(const auto& effect:room.value("effects",json::array()))
            if(effect.at("id")=="FightRisk"&&effect.at("value").get<double>()>0.)fight=true;
        json enemies=json::array();
        for(const auto& pair:s.value("verified_enemies",json::array())){
            const auto a=pair.at(0).get<std::string>(),b=pair.at(1).get<std::string>();
            if(placed.contains(a)&&placed.contains(b)&&placed.at(a)==id&&placed.at(b)==id)enemies.push_back(pair);
        }
        IDs risks,injured;
        for(const auto& c:h.cats)if(c.alive==true&&c.injured==true&&placed.contains(c.id)&&placed.at(c.id)==id)injured.insert(c.id);
        if(!known)risks.insert("unknown_attributes");
        if(known&&comfort<=-10.)risks.insert("comfort_stops_breeding");
        if(known&&comfort<0.)risks.insert("crowding_fight_risk");
        if(attr.value("Health",0.)<0.)risks.insert("negative_health");
        if(fight)risks.insert("fight_furniture");
        if(!enemies.empty())risks.insert("verified_enemies");
        json mutual=json::array();
        for(const auto& [a,b]:rivals)
            if(a<b&&rivals.contains(b)&&rivals.at(b)==a&&placed.contains(a)&&placed.contains(b)&&
               placed.at(a)==id&&placed.at(b)==id)mutual.push_back({a,b});
        if(!mutual.empty())risks.insert("mutual_hostility");
        bool prevent=birth.value("prevent_kittens",false)||birth.value("breed_suppression",false);
        const int free=managed?std::max(0,int(it->capacity)-count-reserved.value(id,0)):0;
        int usable=0;
        if(allowed&&risks.empty())while(usable<free&&comfort_after(comfort,count,count+usable+1)>=0.)++usable;
        rooms[id]={{"managed",managed},{"allowed_for_protected",allowed},{"observed",observed},{"projected",count},
            {"comfort",known?json(comfort):json(nullptr)},{"health",attr.value("Health",json(nullptr))},
            {"injured",injured},{"risks",risks},{"enemies",enemies},{"mutual_hostility",mutual},{"prevent_breeding",prevent},
            {"breeding_enabled",managed&&it->breeding&&!prevent&&known&&comfort>-10.},
            {"free",free},{"care_places",usable}};
    }
    std::map<std::string,int> space;
    for(const auto& [id,r]:rooms.items())space[id]=r.at("care_places").get<int>();
    for(const auto& c:h.cats){
        if(c.alive!=true)continue;
        if(c.stray||!placed.contains(c.id)){
            outside[c.id]=c.stray?"visitor":c.in_adventure_box||c.room_id=="AdventureBox"?"boxed":
                c.room_id=="HousePipe"?"pending_delivery":"outside_resident";
            continue;
        }
        const auto& id=placed.at(c.id);
        if(!rooms.contains(id))continue;
        const auto& r=rooms.at(id);
        if(!c.needs_care()&&!donors.contains(c.id)&&!c.disposal_blocked)continue;
        if(r.at("risks").empty()&&r.at("allowed_for_protected")==true)continue;
        auto& row=attention[c.id];
        row={{"original",c.room_id},{"room",id},{"care",c.needs_care()},{"donor",donors.contains(c.id)},
            {"manual_or_locked",c.locked||r.at("managed")==false},{"alternatives",json::array()}};
        for(const auto& [other,n]:space)if(n>0&&other!=id)row["alternatives"].push_back(other);
    }
    // Allocate scarce alternatives once, prioritizing care over ordinary donors.
    int shortage=0;
    for(bool urgent:{true,false})for(auto& [id,row]:attention.items()){
        if(row.at("care")!=urgent||row.at("manual_or_locked")==true)continue;
        for(const auto& dest:row.at("alternatives")){
            auto& n=space.at(dest.get<std::string>());
            if(n>0){row["suggested"]=dest;--n;break;}
        }
        if(urgent&&!row.contains("suggested"))++shortage;
    }
    for(const auto& c:s.value("pending_returns",json::array())){
        const auto id=c.at("id").get<std::string>();
        if(!placed.contains(id)&&!outside.contains(id))outside[id]="absent_pending_return";
    }
    json return_options=json::object();
    for(const auto& [id,state]:outside.items()){
        if(state=="visitor"||state=="boxed")continue;
        json option={{"origin",nullptr},{"alternatives",json::array()}};
        for(const auto& row:s.value("pending_returns",json::array()))
            if(row.at("id")==id)option["origin"]=row.at("room_id");
        for(const auto& [rid,n]:space)if(n>0&&option.at("origin")!=rid)option["alternatives"].push_back(rid);
        return_options[id]=std::move(option);
    }
    json report={{"return_options",return_options},{"rooms",rooms},{"outside",outside},{"pending_returns",s.value("pending_returns",json::array())},
        {"attention",attention},{"care_shortage",shortage},{"assumed_moves",moves},{"writes",false}};
    if(p.value("food_mode","off")!="off"){
        const auto stock=s.value("food",0);
        auto estimate=food_estimate(s,census);
        const int consumption=estimate.at("estimated_daily");
        const auto period=p.value("expedition_interval",0u);
        const auto refill=p.value("expedition_supply",0);
        json scenarios=json::object();
        for(const std::string mode:{"none","expedition","daily"}){
            if(mode=="expedition"&&!period)continue;
            int remaining=stock,covered=0;
            for(int day=1;day<=30;++day){
                if(mode=="expedition"&&unsigned(day)%period==0)remaining+=refill;
                if(mode=="daily")remaining+=p.value("daily_supply",0);
                remaining=std::min(remaining,s.value("food_capacity",remaining));
                if(remaining<consumption)break;
                remaining-=consumption;++covered;
            }
            scenarios[mode]={{"nights",covered},{"completed",covered==30},{"stop",covered==30?"horizon":"food_shortfall"}};
        }
        estimate.update(json{{"stock",stock},{"scenarios",scenarios},{"assumption","fixed roster and diets; unknowns budget one unit"}});
        // Observed on build 27561992 on two successive zero-food nights.
        // This is a review prompt only. Do not count either source as rations,
        // lift donor/collection holds or silently change the cleanup policy.
        if(p.value("food_mode","off")=="pause"&&s.value("game_build_id","")=="27561992"&&
           stock>=0&&stock<consumption&&s.contains("food")){
            unsigned waste=0,remains=0;
            if(s.contains("furniture"))for(const auto& item:s.at("furniture"))
                if(item.value("type_id","")=="poop"&&item.contains("room_id")&&item.at("room_id").is_string()&&
                   rooms.contains(item.at("room_id").get<std::string>()))++waste;
            for(const auto& c:s.at("cats"))
                if(c.at("alive")==false&&c.value("location_kind","")=="room"&&c.at("room_id").is_string()&&
                   rooms.contains(c.at("room_id").get<std::string>()))++remains;
            if(waste||remains)estimate["emergency_cleanup_review"]={{"placed_poop",waste},
                {"bodies_in_rooms",remains},{"shortfall",consumption-stock},{"automatic_change",false}};
        }
        report["food"]=std::move(estimate);
    }
    return report;
}
}
