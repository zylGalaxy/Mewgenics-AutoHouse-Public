#pragma once
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <nlohmann/json.hpp>

namespace autohouse {
inline constexpr char test_food_save[]="steamcampaign03.sav";
struct TestFood {
    using json=nlohmann::json;
    bool enabled=false;
    bool halted=false;
    std::int64_t day=-1;
    int target=0;
    json record;

    bool ready(const json& s) const {
        return enabled&&!halted&&day>=0&&s.is_object()&&s.value("save_id","")==test_food_save&&
            s.value("management_ready",false)&&s.at("day")==day&&s.at("food")==target&&
            s.at("food_capacity")==target&&record.at("status")=="verified";
    }

    // Called only for stable observations. Claim before applying any change.
    // A changed inventory must be observed again on a later stable tick.
    template<class Apply,class Log>
    bool process(const json& s,Apply apply,Log log) {
        if(!enabled)return true;
        if(halted||s.value("save_id","")!=test_food_save||!s.value("management_ready",false)||
           !s.value("complete",false)||!s.value("house_scene_ready",false)||s.value("snapshot_kind","")!="live_house"||
           !s.at("source").value("live_memory",false))return false;
        try {
            const auto current=s.at("day").get<std::int64_t>();
            if(current<0||current<day)throw std::runtime_error("Unexpected test day");
            if(day>=0&&record.at("status")=="awaiting_readback") {
                if(current!=day||s.at("food")!=target||s.at("food_capacity")!=target||
                   s.at("coins")!=record.at("coins_before"))
                    throw std::runtime_error("Test refill readback mismatch");
                record["status"]="verified";
                record["food_after"]=target;
                log(record);
                return true;
            }
            if(current==day) {
                if(!ready(s))throw std::runtime_error("Same-day food or capacity changed");
                return true;
            }
            day=current;
            record={{"session_id",s.at("source").at("session_id")},{"save_id",test_food_save},{"day",day},
                {"food_before",s.at("food")},{"coins_before",s.at("coins")},{"capacity",s.at("food_capacity")},
                {"status","claimed"},{"game_writes",false},{"disk_readback_verified",false}};
            const double cap=s.at("food_capacity").get<double>();
            const auto stock=s.at("food").get<std::int64_t>();
            if(!s.at("food").is_number_integer()||!std::isfinite(cap)||cap<1||cap>std::numeric_limits<int>::max()||
               std::floor(cap)!=cap||stock<0||stock>cap)throw std::runtime_error("Invalid test food inventory");
            target=static_cast<int>(cap);
            record["requested_delta"]=target-stock;
            if(stock==target) {
                record["status"]="verified";
                record["food_after"]=stock;
                log(record);
                return true;
            }
            log(record);
            apply(day,static_cast<int>(stock),target);
            record["game_writes"]=true;
            record["status"]="awaiting_readback";
            log(record);
        } catch(const std::exception& e) {
            halted=true;
            record["status"]="failed";
            record["error"]=e.what();
            log(record);
        }
        return false;
    }
};
}
