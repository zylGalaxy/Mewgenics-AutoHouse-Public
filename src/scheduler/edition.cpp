#include "autohouse/edition.h"
#include "autohouse/husbandry.h"
#include "autohouse/diagnostics.h"
#include <windows.h>
#include <fstream>
#include <set>
#include <stdexcept>

namespace autohouse {
using nlohmann::json;
namespace fs=std::filesystem;
namespace {
const char* label(Edition e){return e==Edition::user?"user":"developer";}
bool valid_save(const std::string& s){
    return s.ends_with(".sav")&&s.size()>4&&s.size()<=100&&
        s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.")==std::string::npos;
}
bool valid_record(const json& r,const std::string& save,const std::string& identity){
    if(!r.is_object()||(r.size()!=13&&!((r.size()==15||(r.size()==16&&r.contains("last_rooms")&&r.at("last_rooms").is_object()))&&r.contains("identities")&&r.at("identities").is_object()&&r.contains("removed")&&r.at("removed").is_object()))||r.at("schema")!=1||r.at("save_id")!=save||
        r.at("identity")!=identity||!r.at("pending").is_boolean()||!r.at("planned").is_boolean())return false;
    for(auto key:{"day","completed","epoch"})
        if(!r.at(key).is_number_integer()||r.at(key).get<long long>()<0)return false;
    std::map<std::string,std::string> ids,native;
    for(auto key:{"collection","movement_locks","tasks","pending_returns","manual_rooms"}){
        if(!r.at(key).is_array())return false;
        std::set<std::string> seen;
        for(const auto& row:r.at(key)){
            if(std::string_view(key)=="manual_rooms"){
                if(!row.is_string()||row==""||!seen.insert(row.get<std::string>()).second)return false;
                continue;
            }
            const auto id=row.at("id").get<std::string>(),n=row.at("native_id64").get<std::string>();
            if(n.empty()||id.empty()||!seen.insert(id).second||
                (ids.contains(id)&&ids.at(id)!=n)||(native.contains(n)&&native.at(n)!=id))return false;
            ids[id]=n;native[n]=id;
        }
    }
    return true;
}
}
json capabilities(Edition e){
    json list=json::object();
    auto add=[&](const char* name,const char* level,const char* evidence,bool test=false){
        list[name]={{"build","27561992"},{"save",test?"steamcampaign03.sav":"current"},{"scene","House"},
            {"level",test&&e==Edition::user?"off":level},{"depends",{"verified_build","save_identity","complete_observation"}},
            {"evidence",evidence}};
    };
    for(auto key:{"inheritance","donors","population","npc_review","room_risk","action_review"})
        add(key,"read","docs/P0_OFFLINE.md");
#ifdef AUTOHOUSE_QA_RUNTIME
    add("reviewed_batch",e==Edition::developer?"execute":"off","docs/ROADMAP_GAPS.md");
#else
    add("reviewed_batch","off","docs/ROADMAP_GAPS.md");
#endif
    list["reviewed_batch"]["save"]="autohouseqa03.sav";
    list["reviewed_batch"]["depends"].push_back("explicit_batch_opt_in");
    add("donate","off","docs/FEATURE_ROADMAP.md#npc");
    add("population_execution","off","docs/P0_OFFLINE.md");
    add("management","execute","docs/PLAYER.md",e==Edition::developer);
    if(e==Edition::user)list["management"]["depends"].push_back("matching_player_preview");
    add("expedition_probe","read","docs/M6_9_P1.md",true);
    add("box_transfer","execute","docs/M6_9_P2.md",true);
    add("test_food_refill","execute","docs/LIVE_27561992.md",true);
    add("night_sampling","read","docs/LIVE_27561992.md",true);
    add("simulated_return","off","docs/FEATURE_ROADMAP.md",true);
    return {{"schema",1},{"edition",label(e)},{"features",list}};
}
bool permits(Edition e,std::string_view name,std::string_view build,std::string_view save,std::string_view scene,bool write){
    const auto manifest=capabilities(e);
    const auto& list=manifest.at("features");
    if(!list.contains(name)||!valid_save(std::string(save)))return false;
    const auto& item=list.at(name);
    return item.at("build")==std::string(build)&&item.at("scene")==std::string(scene)&&(item.at("save")=="current"||item.at("save")==std::string(save))&&
        (item.at("level")=="execute"||(!write&&item.at("level")=="read"));
}
json edition_defaults(Edition e,const std::string& save,const json& previous){
    if(!valid_save(save))throw std::runtime_error("Invalid save");
    json out={{"edition",label(e)},{"save_id",save},{"enabled",false},{"manual_rooms",json::array()},
        {"protected_ids",json::array()},{"max_daily_disposals",0},{"donations",{{"enabled",false},{"selected",json::array()}}}};
    if(!previous.empty()){
        if(previous.value("save_id","")==save&&previous.value("confirmed",false))
            for(auto key:{"manual_rooms","protected_ids"})if(previous.contains(key))out[key]=previous.at(key);
        out["draft"]=previous;
        out["review_required"]=true;
    }
    return out;
}
EditionSession::EditionSession(const fs::path& root,Edition edition,const std::string& save,
    const std::string& identity,bool replay):edition_(edition),save_(save),identity_(identity),replay_(replay){
    if(!valid_save(save)||identity.empty())throw std::runtime_error("Missing save identity");
    const auto base=replay?root/"replay":root;
    directory_=base/label(edition)/save;
    file_=base/"records"/(save+".json");
    fs::create_directories(base);
    lock_=CreateFileW((base/"owner.lock").c_str(),GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(lock_==INVALID_HANDLE_VALUE){lock_=nullptr;return;}
    try {
        for(auto name:{"config","cache","logs","requests","receipts"})fs::create_directories(directory_/name);
        if(!fs::exists(file_))return;
        std::ifstream in(file_,std::ios::binary);
        auto r=json::parse(in);
        in.close();
        if(!valid_record(r,save,identity)||r.at("pending")==true)return;
        r["epoch"]=r.at("epoch").get<std::uint64_t>()+1;
        write_json(file_,r);
        record_=std::move(r);
        writable_=true;
    }catch(const std::exception&){writable_=false;}
}
EditionSession::~EditionSession(){if(lock_)CloseHandle(lock_);}
void EditionSession::initialize(const json& verified){
    if(!lock_||fs::exists(file_)||!valid_record(verified,save_,identity_)||verified.at("pending")==true)
        throw std::runtime_error("Verify existing ledger before initialization");
    write_json(file_,verified);
    record_=verified;
    writable_=true;
}
void EditionSession::publish(const json& r){
    if(!writable_||!valid_record(r,save_,identity_)||r.at("epoch")!=record_.at("epoch")||
        r.at("day")<record_.at("day")||(r.at("day")==record_.at("day")&&
        (r.at("completed")<record_.at("completed")||(record_.at("planned")==true&&r.at("planned")==false))))
        throw std::runtime_error("Refusing save ledger rollback");
    write_json(file_,r);
    record_=r;
}
namespace {
json guarded_snapshot(json s,const json& record){
    if(s.at("save_id")!=record.at("save_id")||s.at("day")!=record.at("day")||record.at("pending")==true)
        throw std::runtime_error("Check save, day and pending operations");
    if(s.contains("pending_returns")&&s.at("pending_returns")!=record.at("pending_returns"))
        throw std::runtime_error("Return ledger mismatch");
    s["pending_returns"]=record.at("pending_returns");
    for(auto key:{"collection","movement_locks","tasks"})for(const auto& entry:record.at(key)){
        auto& cats=s.at("cats");
        auto it=std::find_if(cats.begin(),cats.end(),[&](const auto& c){return c.at("id")==entry.at("id");});
        if(it==cats.end()||it->at("native_id64")!=entry.at("native_id64"))
            throw std::runtime_error("Review protected identity");
        if(std::string_view(key)=="movement_locks")(*it)["locked"]=true;
        else if(std::string_view(key)=="tasks"){
            auto& tracking=s["runtime_task_tracking"];
            if(tracking.is_null())tracking={{"in_scope",true},{"ready",true},{"protected_ids",json::array()}};
            if(!tracking.value("in_scope",false)||!tracking.value("ready",false))throw std::runtime_error("Task ledger unavailable");
            auto& ids=tracking.at("protected_ids");
            if(std::find(ids.begin(),ids.end(),entry.at("id"))==ids.end())ids.push_back(entry.at("id"));
        }else (*it)["disposal_blocked"]=true;
    }
    return s;
}
DailyPlanConfig guarded_plan(DailyPlanConfig cfg,const json& r){
    for(auto& room:cfg.planner.at("rooms"))
        if(std::find(r.at("manual_rooms").begin(),r.at("manual_rooms").end(),room.at("id"))!=r.at("manual_rooms").end())
            room["role"]="manual";
    return cfg;
}
}
json EditionSession::review(const json& s,const DailyPlanConfig& cfg,const json& choices)const{
    if(!writable_||!permits(edition_,"population",s.at("game_build_id").get<std::string>(),save_,"House",false))
        throw std::runtime_error("Read-only ledger review required");
    auto ledger=record_;
    ledger["edition"]=label(edition_);
    return review_husbandry(guarded_snapshot(s,record_),guarded_plan(cfg,record_),ledger,choices);
}
json EditionSession::claim(const json& s,const DailyPlanConfig& cfg,const json& preview,const json& approval){
    if(!approval.value("confirmed",false))return nullptr;
    if(!writable_||approval.at("confirmed_save")!=save_||approval.at("confirmed_target")!=cfg.husbandry.at("target")||
        preview!=review(s,cfg,preview.at("scope").at("choices")))throw std::runtime_error("Stale or missing target approval");
    const auto& ledger=preview.at("scope").at("ledger");
    auto request=confirm_husbandry(guarded_snapshot(s,record_),guarded_plan(cfg,record_),ledger,preview,approval);
    reserve(request);
    return request;
}
void EditionSession::reserve(const json& request){
    auto pending=record_;pending["pending"]=true;
    publish(pending);
    claimed_=request;
}
json EditionSession::prepare_population(const json& s,const DailyPlanConfig& cfg,const json& ledger,
    const json& request,const json& previous){
    const auto snapshot=guarded_snapshot(s,ledger);
    const auto plan=guarded_plan(cfg,ledger);
    auto approval=request.at("population");
    if(request.at("execute")==false)
        return review_husbandry(snapshot,plan,ledger,approval.value("choices",json::object()));
    const auto& report=previous.at("report");
    approval["scope"]=report.at("scope");
    approval["actions"]=request.at("actions");
    // confirm_husbandry recomputes and compares the entire preview, including ledger and preferences.
    return confirm_husbandry(snapshot,plan,ledger,report,approval);
}
void EditionSession::finish(const json& result){
    if(claimed_.is_null()||result.at("request_id")!=claimed_.at("request_id")||result.at("actions")!=claimed_.at("actions"))
        throw std::runtime_error("Unmatched offline receipt");
    const auto& verified=result.at("results");
    if(!verified.is_array()||verified.size()>claimed_.at("actions").size())throw std::runtime_error("Invalid receipt size");
    for(size_t i=0;i<verified.size();++i)
        if(verified[i].at("verified")!=true||verified[i].at("success")!=true||verified[i].at("action")!=claimed_.at("actions")[i])
            throw std::runtime_error("Unverified action");
    auto next=record_;
    if(next.contains("removed"))for(const auto& step:verified){
        const auto& a=step.at("action");
        next["removed"][a.at("subject_id").get<std::string>()]=a.at("native_id64");
    }
    next["completed"]=record_.at("completed").get<unsigned>()+verified.size();
    next["pending"]=result.at("success")!=true||verified.size()!=claimed_.at("actions").size();
    publish(next);claimed_=nullptr;
}
bool EditionSession::accepts(const json& r)const{
    return !replay_&&writable_&&record_.at("pending")==false&&r.value("edition","")==label(edition_)&&
        r.value("save_id","")==save_&&r.value("identity","")==identity_&&
        record_.at("epoch")==r.value("epoch",json(nullptr))&&record_.at("day")==r.value("day",json(nullptr))&&
        permits(edition_,r.value("feature",""),r.value("build",""),save_,r.value("scene",""),true);
}
}
