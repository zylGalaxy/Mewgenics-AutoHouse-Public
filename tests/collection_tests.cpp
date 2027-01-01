#include "autohouse/collection.h"
#include "autohouse/management.h"
#include "autohouse/daily_cleanup.h"
#include "autohouse/diagnostics.h"
#include <chrono>
#include <iostream>
#include <fstream>
using namespace autohouse;
using nlohmann::json;
namespace fs=std::filesystem;
void expect(bool ok,const char* label) {if(!ok)throw std::runtime_error(label);}

int main(int argc,char** argv) try {
    const auto dir=fs::temp_directory_path()/("AutoHouse-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    expect(fs::create_directory(dir),"temp");
    json base={{"snapshot_kind","live_house"},{"complete",true},{"house_scene_ready",true},{"management_ready",true},
        {"save_id","steamcampaign03.sav"},{"day",560},{"source",{{"session_id","one"},{"live_memory",true}}},
        {"furniture",{{{"instance_id","p"},{"type_id","poop"},{"room_id","A"},{"locked",false}}}},
        {"cats",json::array()}};
    for(auto id:{"1","2","3"})base["cats"].push_back({{"id",id},{"native_id64",std::string("900")+id},
        {"name","同名"},{"room_id","A"},{"alive",false},{"user_protected",false}});
    auto observe=[&](json s) {
        observe_collection(s,dir/"db",dir,100);
        return s;
    };
    auto submit=[&](const json& s,std::string id,const char* op,bool lock=false,bool confirm=false){
        write_json(dir/"collection-request.json",{{"request_id","test"},{"op",op},{"id",id},{"native_id64","900"+id},
            {"note","纪念"},{"move_lock",lock},{"confirmed",confirm},{"day",s.at("day")},{"expires",200},
            {"session_id",s.at("source").at("session_id")},{"save_id",s.at("save_id")},{"revision",s.at("collection").at("revision")}});
    };
    base["cats"][0]["alive"]=true;
    {
        auto alternative=base;
        alternative["save_id"]="whatever01.sav";
        alternative["campaign_identity"]="campaign-a";
        const auto ready=observe(alternative);
        expect(ready.at("collection").at("ready")==true,"alternate save prefix");
        submit(ready,"1","save");
        expect(observe(alternative).at("collection").at("members").contains("1"),"alternate collection");
        alternative["campaign_identity"]="campaign-b";
        expect(observe(alternative).at("collection").at("ready")==false,"same name new campaign refused");
        alternative["save_id"]="../whatever01.sav";
        expect(observe(alternative).at("collection").at("ready")==false,"path rejected");
    }
    {
        auto trial=base;trial["save_id"]="steamcampaign02.sav";
        for(auto& cat:trial["cats"]){cat["stray"]=false;cat["alive"]=true;}
        trial["runtime_task_tracking"]={{"in_scope",true},{"ready",true},{"protected_ids",{"1"}}};
        auto observed=observe(trial);
        auto issue=[&](json req){
            req.update({{"session_id","one"},{"save_id",trial["save_id"]},{"day",trial["day"]},{"expires",200},
                {"request_id","hold"},{"revision",observed["collection"]["revision"]}});
            write_json(dir/"collection-request.json",req);observed=observe(trial);
        };
        submit(observed,"1","save");observed=observe(trial);
        for(const auto& c:trial.at("cats")){
            const auto& id=c.at("id");
            issue({{"op","retain"},{"id",id},{"native_id64",c.at("native_id64")},{"defend",true},
                {"breeding",id=="1"},{"after",id=="1"?"release":id=="2"?"breed":"decide"}});
        }
        const auto batch=observed.at("collection").at("holds").at("1").at("batch");
        trial["day"]=575;
        const json end={{"op","end_defense"},{"confirmed",true},{"batch",batch},
            {"affected",{{"1","9001"},{"2","9002"},{"3","9003"}}}};
        auto wrong=end;wrong["affected"].erase("3");issue(wrong);
        expect(observed["collection"]["holds"]["1"]["batch"]==batch,"reject partial confirmation");
        issue(end);
        expect(observed["cats"][0]["collection_guard"]=="collection"&&observed["cats"][0]["retention"]["breeding"]==true&&
               observed["cats"][1]["collection_guard"]=="long_term_breeding"&&observed["cats"][2]["collection_guard"]=="post_defense","independent holds");
        expect(observed.at("runtime_task_tracking")==trial.at("runtime_task_tracking"),"defense completion preserves active tasks");
        auto saved=observed;issue(end);expect(saved==observed,"duplicate confirmation");
        issue({{"op","resume"},{"confirmed",true},{"id","1"},{"native_id64","9001"}});
        expect(!observed["cats"][0].contains("retention")&&observed["cats"][0]["collection_guard"]=="collection","preserve favorite");
    }
    auto s=observe(base);
    submit(s,"1","save");
    const auto pending=dir/"collection-request.json",processing=dir/"collection-processing.json";
    fs::rename(pending,processing);
    expect(observe(base)==s&&!fs::exists(processing),"uncommitted edit is never replayed");
    submit(s,"1","save");
    const auto request=json::parse(std::ifstream(pending));
    s=observe(base);
    write_json(processing,request);
    submit(s,"1","remove",false,true);
    expect(observe(base)==s&&fs::exists(pending),"process committed orphan before new request");
    const auto ack=json::parse(std::ifstream(dir/"collection-result.json"));
    expect(ack.at("success")==true&&ack.at("recovered")==true&&ack.at("revision")==1,"commit recovered exactly once");
    fs::remove(pending);
    expect(s["cats"][0]["disposal_blocked"]==true && s["cats"][0]["user_protected"]==false,"unlocked favorite");
    expect(!s["cats"][1].contains("disposal_blocked"),"names");
    submit(s,"1","save",true);
    s=observe(base);
    expect(s["cats"][0]["user_protected"]==true,"movement lock");
    auto other=base;other["save_id"]="steamcampaign01.sav";
    expect(observe(other)["collection"]["members"].empty(),"slot");
    other=base;other["cats"][0]["native_id64"]="77";other["cats"][0]["alive"]=false;
    auto conflict=observe(other);
    expect(conflict["collection"]["status"]["1"]=="conflict" && conflict["collection"]["unread_count"]==0 &&
        conflict["cats"][0]["disposal_blocked"]==true,"reused ID");
    other=base;other["cats"][0]["in_adventure_box"]=true;
    expect(observe(other)["collection"]["unread_count"]==0,"box");
    other["cats"].clear();
    expect(observe(other)["collection"]["status"]["1"]=="missing","absence");
    base["day"]=561;base["source"]["session_id"]="two";
    base["cats"][0].update(json{{"name","改名"},{"room_id","B"},{"alive",false}});
    other=base;other["complete"]=false;
    expect(!observe(other).contains("collection"),"partial");
    s=observe(base);
    expect(s["collection"]["unread_count"]==1 && s["collection"]["members"]["1"]["name"]=="改名","death");
    expect(observe(base)==s,"deduplication");
    auto actions=cleanup_actions(s,true,true);
    expect(actions.size()==3 && actions[0]["subject_id"]=="2" && actions[2]["kind"]=="CleanPoop","cleanup without planner");
    const DailyCleanupConfig config{"steamcampaign03.sav",true,true,json::object(),nullptr,true};
    s["source"]["executable_sha256"]="test";
    const auto daily=prepare_daily_cleanup(config,open_daily_cleanup(config,"test",nullptr),s,1);
    expect(daily.at("request").at("actions")==actions,"daily cleanup with no room plan");
    PickupBatch batch(s,actions);
    json result={{"actions",actions},{"results",json::array()}};
    int calls=0;
    auto apply=[&](const json&){++calls;};
    batch.tick({{"p","A"}},result,apply,&s);
    base["cats"].erase(base["cats"].begin()+1);
    submit(s,"3","save");
    s=observe(base);
    expect(s["collection"]["members"]["3"]["unread"]==false,"already dead");
    bool failed=false;
    try {batch.tick({{"p","A"}},result,apply,&s);}catch(const std::exception&){failed=true;}
    expect(failed && calls==1,"queued cat blocked");
    submit(s,"1","read");
    s=observe(base);
    base["day"]=562;
    other=base;other["cats"].clear();
    s=observe(other);
    expect(s["collection"]["status"]["1"]=="unlocated" && s["collection"]["unread_count"]==0,"acknowledged memorial");
    other=base;other["day"]=560;
    expect(observe(other)["collection"]["ready"]==false,"rollback");
    s=observe(base);
    submit(s,"3","remove");
    expect(observe(base)==s,"confirmation");
    submit(s,"3","remove",false,true);
    auto removed=observe(base);
    expect(cleanup_actions(removed,true,true).size()==2 && calls==1,"remove only");
    submit(s,"3","save");
    expect(observe(base)==removed,"stale edit");
    auto file=dir/"db"/"steamcampaign03.sav"/"ledger.json";
    write_json(file,json::object());
    expect(cleanup_actions(observe(base),true,true).size()==1,"corrupt ledger");
    fs::remove(file);
    expect(cleanup_actions(observe(base),true,true).size()==1,"missing ledger");
    if(argc==3) {
        std::ifstream input(argv[1]);auto archive=json::parse(input);
        observe_collection(archive,dir/"replay",dir,100);
        expect(archive.at("collection").at("ready")==true,"archive");
        write_json(argv[2],archive);
    }
    fs::remove_all(dir);
    std::cout<<"Collection checks passed\n";
    return 0;
} catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
