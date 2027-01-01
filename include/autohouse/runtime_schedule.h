#pragma once
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace autohouse {
// Limits apply to the current planning job, including nested trial loops.
inline thread_local unsigned trial_limit=2;

struct RuntimeSchedule {
    using Tick=std::uint64_t;
    Tick mailbox=0,heartbeat=0,probe=0,settle=0;
    bool edit_seen=false,left_down=false,refresh_down=false,plan_down=false,manual=false;
    std::int64_t last_auto=-1;

    static bool due(Tick now,Tick& next,Tick interval){
        if(now<next)return false;
        next=now+interval;
        return true;
    }
    bool input(Tick now,bool left,bool refresh,bool plan,bool busy){
        bool force=refresh&&!refresh_down;
        if(plan&&!plan_down&&!busy&&!manual){manual=true;force=true;}
        if(left_down&&!left)settle=now+350;
        left_down=left;refresh_down=refresh;plan_down=plan;
        return force;
    }
    bool should_plan(std::int64_t day,bool enabled) const {
        return day>=0&&(manual||(enabled&&day>last_auto));
    }
    void restore(const nlohmann::json& record,const std::string& save,const std::string& build){
        if(record.at("schema_version")!=1||record.at("save_id")!=save||
           record.at("game_build_id")!=build||!record.at("day").is_number_integer()||record.at("day")<0)
            throw std::runtime_error("Invalid daily planning record");
        last_auto=record.at("day").get<std::int64_t>();
    }
};
}
