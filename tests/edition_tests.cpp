#include "autohouse/edition.h"
#include <iostream>
#include <windows.h>

using namespace autohouse;
using nlohmann::json;
namespace fs=std::filesystem;
void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
int main()try{
    const auto u=Edition::user,d=Edition::developer;
    const std::string save="steamcampaign03.sav";
    for(auto e:{u,d}){
        check(permits(e,"population","27561992",save,"House",false),"shared review");
        check(!permits(e,"population_execution","27561992",save,"House",true),"offline only");
        check(!permits(e,"test_food_refill","27561992","steamcampaign01.sav","House",true),"test scope");
        check(permits(e,"test_food_refill","27561992",save,"House",true)==(e==d),"edition gate");
    }
    check(permits(u,"management","27561992","steamcampaign01.sav","House",true),"reviewed player management");
    for(auto feature:{"reviewed_batch","box_transfer","test_food_refill","night_sampling","donate","simulated_return"})
        check(!permits(u,feature,"27561992",save,"House",true),"no experimental player writes");
    auto defaults=edition_defaults(u,save,{{"save_id",save},{"confirmed",true},{"manual_rooms",{"A"}},{"daily_supply",500}});
    check(!defaults.contains("daily_supply")&&defaults.at("manual_rooms")==json::array({"A"})&&
        defaults.at("max_daily_disposals")==0&&defaults.at("review_required")==true,"migration draft");
    const auto root=fs::temp_directory_path()/("autohouse-p0-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
    check(fs::create_directory(root),"unique test directory");
    const json cat={{"id","A"},{"native_id64","100"}};
    json r={{"schema",1},{"save_id",save},{"identity","campaign"},{"pending",false},{"day",4},{"epoch",1},
        {"planned",true},{"completed",2},{"collection",{cat}},{"tasks",{cat}},{"movement_locks",{cat}},
        {"pending_returns",{cat}},{"manual_rooms",{"R"}}};
    json req={{"edition","developer"},{"save_id",save},{"identity","campaign"},{"epoch",1},{"day",4},
        {"feature","test_food_refill"},{"build","27561992"},{"scene","House"}};
    fs::path user;
    {
        EditionSession first(root,u,save,"campaign");
        check(!first.writable(),"missing record");
        first.initialize(r);
        user=first.directory();
        EditionSession other(root,d,save,"campaign");
        check(!other.writable()&&!first.accepts(req),"exclusive user ownership");
    }
    {
        EditionSession second(root,d,save,"campaign");
        check(second.writable()&&user!=second.directory()&&!second.accepts(req),"old request and separate roots");
        req["epoch"]=2;
        check(second.accepts(req),"new developer request");
        EditionSession copy(root,d,save,"campaign",true);
        copy.initialize(r);
        auto changed=r;changed["collection"]=json::array();
        copy.publish(changed);
    }
    {
        EditionSession wrong(root,u,save,"other");
        check(!wrong.writable(),"identity mismatch");
    }
    {
        EditionSession again(root,u,save,"campaign");
        r["epoch"]=3;
        check(again.record()==r&&!again.accepts(req),"shared collection, locks, returns, tasks, quota and once-per-day");
        r["pending"]=true;again.publish(r);
    }
    {
        EditionSession pending(root,d,save,"campaign");
        check(!pending.writable(),"pending batch requires review");
    }
    fs::remove_all(root);
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
