#pragma once
#include <nlohmann/json.hpp>
#include <set>
#include <algorithm>
#include "autohouse/beta_inheritance.h"
#include <string>

namespace autohouse {
inline bool valid_injury_counts(const nlohmann::json& counts){
    return counts.is_array()&&counts.size()==16&&std::all_of(counts.begin(),counts.end(),
        [](const auto& n){return n.is_number_integer()&&n>=0&&n<=INT32_MAX;});
}
inline bool confirmed_injuries(const nlohmann::json& cat){
    if(!cat.contains("injury_counts")||!cat.contains("injured")||!cat.at("injured").is_boolean())return false;
    const auto& counts=cat.at("injury_counts");
    return valid_injury_counts(counts)&&cat.at("injured")==std::any_of(counts.begin(),counts.end(),
        [](const auto& n){return n>0;});
}
// Preserve observed possession only. No inheritance or adventure inference.
inline nlohmann::json return_facts(const nlohmann::json& cat) {
    using nlohmann::json;
    auto facts=json::object();
    if(cat.contains("lifecycle")&&cat.at("lifecycle").is_object())
        for(auto key:{"age_days","class_id","level"})
            if(cat.at("lifecycle").contains(key))facts["life"][key]=cat.at("lifecycle").at(key);
    for(auto key:{"retired","breeding_eligible","expedition_eligible"})
        if(cat.contains(key)&&cat.at(key).is_boolean())facts["life"][key]=cat.at(key);
    for(auto field:{"active_skill_slots","passive_slots","disorder_slots"}){
        if(!cat.contains(field)||!cat.at(field).is_array())continue;
        json items=json::object();
        bool valid=true;
        for(const auto& entry:cat.at(field)){
            const auto id=entry.is_string()?entry.get<std::string>():entry.is_object()?entry.value("id",""):"";
            if(id=="None")continue;
            const bool active=std::string_view(field)=="active_skill_slots";
            const auto key=active?beta_inherited_active_id(id):id;
            if(key.empty()||items.contains(key)){valid=false;break;}
            items[key]=active?json(id):entry.is_object()?entry.value("tier",json(nullptr)):json(nullptr);
        }
        if(valid)facts[field]=std::move(items);
    }
    if(cat.contains("physical_parts")&&cat.at("physical_parts").is_array()){
        json parts=json::object(),defects=json::object();
        bool valid=true,known=true;
        for(const auto& part:cat.at("physical_parts")){
            const auto slot=part.at("slot").get<std::string>();
            if(slot.empty()||parts.contains(slot)||!part.at("part_id").is_number_integer()){valid=false;break;}
            parts[slot]=part.at("part_id");
            if(!part.contains("birth_defect")||!part.at("birth_defect").is_boolean())known=false;
            else if(part.at("birth_defect")==true)defects[slot]=part.at("part_id");
        }
        if(valid&&!parts.empty()){
            facts["parts"]=std::move(parts);
            if(known)facts["defects"]=std::move(defects);
        }
    }
    if(confirmed_injuries(cat)){
        json injuries=json::object();
        for(size_t i=0;i<16;++i){
            const auto& count=cat.at("injury_counts")[i];
            if(count>0)injuries[std::to_string(i)]=count;
        }
        facts["injuries"]=std::move(injuries);
    }
    return facts;
}
inline nlohmann::json return_delta(const nlohmann::json& prior,const nlohmann::json& current){
    using nlohmann::json;
    json changes=json::array();
    for(const auto& [group,after]:current.items()){
        if(!prior.contains(group)||!prior.at(group).is_object())continue;
        const auto& before=prior.at(group);
        std::set<std::string> keys;
        for(const auto& item:before.items())keys.insert(item.key());
        for(const auto& item:after.items())keys.insert(item.key());
        for(const auto& key:keys){
            const bool had=before.contains(key),has=after.contains(key);
            const auto a=before.value(key,json(nullptr)),b=after.value(key,json(nullptr));
            if(had&&has&&(a==b||a.is_null()||b.is_null()))continue;
            if((group=="life"||group=="parts")&&(!had||!has))continue;
            if(group=="defects"&&(!prior.at("parts").contains(key)||!current.at("parts").contains(key)))continue;
            changes.push_back({{"group",group},{"key",key},{"from",a},{"to",b},
                {"kind",!had?"added":!has?"lost":"changed"}});
        }
    }
    return changes;
}
}
