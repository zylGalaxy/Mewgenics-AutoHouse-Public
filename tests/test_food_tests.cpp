#include "autohouse/test_food.h"
#include <iostream>

using namespace autohouse;
using nlohmann::json;
void check(bool ok,const char* why) {if(!ok)throw std::runtime_error(why);}
int main() try {
    json s={{"save_id",test_food_save},{"day",545},{"food",364},{"food_capacity",500.},{"coins",7199},
            {"snapshot_kind","live_house"},{"complete",true},{"management_ready",true},{"house_scene_ready",true},
            {"source",{{"session_id","fixture"},{"live_memory",true}}}};
    TestFood f;
    int writes=0;
    json last;
    const auto run=[&] {
        return f.process(s,[&](std::int64_t day,int before,int target){
            check(last.at("status")=="claimed"&&day==s["day"]&&before==s["food"]&&target==500,"claim or balance");
            ++writes;
        },[&](const json& row){last=row;});
    };
    check(run()&&!writes&&last.is_null(),"disabled by default");
    f.enabled=true;
    s["save_id"]="steamcampaign01.sav";
    check(!run()&&!writes&&last.is_null(),"wrong save");
    s["save_id"]=test_food_save;
    for(auto key:{"complete","management_ready","house_scene_ready"}) {
        s[key]=false;check(!run()&&!writes,"not ready");s[key]=true;
    }
    s["source"]["live_memory"]=false;check(!run()&&!writes,"cached");
    s["source"]["live_memory"]=true;
    check(!run()&&writes==1&&!f.ready(s)&&last["requested_delta"]==136,"must wait for readback");
    auto pending=f;
    s["food"]=500;
    check(run()&&f.ready(s)&&run()&&writes==1&&last["game_writes"]==true,"stable full readback");
    s["day"]=546;
    check(run()&&writes==1&&last["game_writes"]==false,"already full");
    s["day"]=547;s["food"]=0;
    check(!run()&&writes==2,"refill next day");
    s["food"]=499;
    check(!run()&&f.halted&&!run()&&writes==2,"partial result stops retries");
    f=pending;s["food"]=500;
    check(!run()&&f.halted&&writes==2,"different day cannot confirm");
    f=pending;s["day"]=545;s["coins"]=7198;
    check(!run()&&f.halted,"unexpected coin change");
    f=TestFood{};f.enabled=true;
    s["food"]=1;s["food_capacity"]=500.25;
    check(!run()&&f.halted&&writes==2,"fractional capacity rejected");
    f=TestFood{};f.enabled=true;
    s["food_capacity"]=500;s["food"]=501;
    check(!run()&&f.halted&&writes==2,"do not trim overflow");
    f=TestFood{};f.enabled=true;s["food"]=1;
    check(!f.process(s,[](auto...){throw std::runtime_error("inventory changed");},
        [&](const json& row){last=row;})&&last["status"]=="failed"&&!run()&&writes==2,"no retry after error");
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
