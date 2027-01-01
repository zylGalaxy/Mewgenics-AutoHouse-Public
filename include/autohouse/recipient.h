#pragma once
#include <array>
#include <cstdint>
#include <nlohmann/json.hpp>

namespace autohouse {
// Build 27561992. These three branches use only predicates already sampled
// by the live adapter. Never run the recipient chooser or award callbacks.
struct Recipient {
    const char* name;
    unsigned index;
    const char* condition;
};
inline constexpr std::array<Recipient,3> recipients{{
    {"Tink",2,"is_kitten"},{"Frank",3,"retired"},{"Organ Grinder",6,"dead"}
}};
using RecipientGates=std::array<std::uint8_t,3>;
inline nlohmann::json recipient_observation(const Recipient& recipient,RecipientGates gate,
                                           const nlohmann::json& cats){
    using nlohmann::json;
    json out={{"source","27561992:282710"},{"condition",recipient.condition},{"gates",gate},
        {"accepting",nullptr},{"progress",nullptr},{"cats",json::object()}};
    if(gate[0]>1||gate[1]>1||gate[2]>1)return out;
    const bool open=gate[0]==0&&gate[1]!=0&&gate[2]!=0;
    out["accepting"]=open;
    if(!open)return out;
    for(const auto& c:cats){
        const auto id=c.at("id").get<std::string>();
        if(c.value("stray",true)||!c.at("alive").is_boolean()||c.value("house_alive_raw",json(nullptr))!=c.at("alive")||
           !c.value("native_id64",json(nullptr)).is_string()||c.at("native_id64")=="")continue;
        const bool alive=c.at("alive").get<bool>();
        if(alive&&recipient.index!=6&&!c.value(recipient.condition,json(nullptr)).is_boolean())continue;
        const bool eligible=recipient.index==6?!alive:alive&&c.at(recipient.condition)==true;
        out["cats"][id]={{"native_id64",c.at("native_id64")},{"eligible",eligible}};
    }
    return out;
}
}
