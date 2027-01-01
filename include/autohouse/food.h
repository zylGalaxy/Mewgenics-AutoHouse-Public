#pragma once
#include "autohouse/beta_target.h"
#include <nlohmann/json.hpp>
#include <set>
#include <string>

namespace autohouse {
// Only zero multipliers present in the audited 27561992 resource set.
// Missing evidence retains the conservative one-unit estimate.
inline std::string food_exemption(const nlohmann::json& cat,std::string_view build) {
    if(build!=beta_build_27561992)return {};
    if(auto it=cat.find("disorder_slots");it!=cat.end()&&it->is_array())
        for(const auto& d:*it)if(d=="Vegan"||(d.is_object()&&d.contains("id")&&d.at("id")=="Vegan"))return "Vegan";
    const auto parts=cat.find("physical_parts");
    if(parts==cat.end()||!parts->is_array())return {};
    const nlohmann::json* mouth=nullptr;
    for(const auto& p:*parts)if(p.is_object()&&p.contains("slot")&&p.at("slot")=="mouth"){
        if(mouth)return {};
        mouth=&p;
    }
    if(!mouth||!mouth->contains("part_id")||!mouth->at("part_id").is_number_integer()||
       !mouth->contains("native_index_enabled")||mouth->at("native_index_enabled")!=true||
       !mouth->contains("native_definition_type")||!mouth->at("native_definition_type").is_number_integer()||
       mouth->at("native_definition_type")<=0||!mouth->contains("lookup_part_id")||
       mouth->at("lookup_part_id")!=mouth->at("part_id"))return {};
    const auto& id=mouth->at("part_id");
    if(id==329)return "mouth:329";
    if(id==-2||id==4294967294ULL)return "mouth:-2";
    return {};
}
inline nlohmann::json food_estimate(const nlohmann::json& s,const nlohmann::json& census){
    const int base=census.at("population");
    const auto build=s.value("game_build_id","");
    auto exemptions=nlohmann::json::object();
    if(census.at("ready")==true)for(const auto& c:s.at("cats")){
        if(c.at("alive")!=true||c.at("stray")!=false||c.value("location_kind","")!="room"||c.value("in_adventure_box",false))continue;
        const auto why=food_exemption(c,build);
        if(!why.empty())exemptions[c.at("id").get<std::string>()]=why;
    }
    // A caller-supplied verified *total* takes precedence; do not apply it twice.
    const int delta=s.value("verified_daily_food_adjustment",-int(exemptions.size()));
    return {{"one_per_resident",base},{"exemptions",exemptions},{"confirmed_adjustment",delta},
            {"estimated_daily",std::max(0,base+delta)},{"adjustment_source",s.contains("verified_daily_food_adjustment")?"external_total":"diet"}};
}
}
